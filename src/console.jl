# In-window Julia console. The viewer runs IN-PROCESS in this Julia session, so the console
# dock hands a typed command straight back here to eval in `Main`. `scene` is the window's C
# handle: we bind `fig` to that window's figure object before eval, so `add!(fig, D)` etc. just
# work. stdout and stderr produced by the command are captured and returned alongside the value's repr.
#
# The @cfunction pointer and its registration are RUNTIME values, so they are created in the
# module __init__ via _register_console_eval (NOT at top level — a precompiled @cfunction is
# invalid).

# Copy `s` into the C result buffer (cap-1 bytes max, NUL room); return bytes written.
function _console_write(buf::Ptr{UInt8}, cap::Cint, s::AbstractString)::Cint
	str = String(s)
	n = min(sizeof(str), Int(cap) - 1)
	n > 0 && GC.@preserve str unsafe_copyto!(buf, pointer(str), n)
	return Cint(n)
end

# THE C ENTRY POINT NEVER THROWS. It is called from the Qt pump's callback, so an exception that
# escapes it does not land on a user's `try` — it lands in the pump's `Timer`, which then DIES and
# takes the whole window's event pumping with it ("Error in Timer: SystemError: dup: Bad file
# descriptor", seen on every headless CI runner: see `_console_capture` below). A failure here is a
# message in the console like any other, reported through the negative-byte-count convention.
function _console_eval(scene::Ptr{Cvoid}, cmd::Cstring, buf::Ptr{UInt8}, cap::Cint)::Cint
	_QT_CB_DEPTH[] += 1          # the capture below yields: the pump Timer must not re-enter Qt meanwhile
	try
		return _console_eval_run(scene, cmd, buf, cap)
	catch e
		n = _console_write(buf, cap, sprint(showerror, e))
		return Cint(-n)
	finally
		_QT_CB_DEPTH[] -= 1
	end
end

# Is file descriptor 1 something this process can still redirect through? `stat` on it fails with
# EBADF when it is closed, which is the one question worth asking BEFORE touching redirect_stdout.
#
# ASKED FIRST BECAUSE THE FAILURE IS NOT CATCHABLE ON EVERY PLATFORM. With fd 1 closed, Windows
# throws out of `redirect_stdout()` (SystemError: dup), which a try/catch handles — but Linux does
# NOT throw: dup2 onto a closed descriptor succeeds, the pipe is created, and the process dies later
# inside libuv when the reader task touches it:
#     signal 6 (-6): Aborted ... uv__epoll_ctl_flush ... wait_readnb ... read(rd, String)
# (seen on the ubuntu runner, 2026-09-12). There is no handler for an abort. So the capture is not
# attempted at all unless the descriptor is known good.
function _stdout_capturable()
	try
		stat(RawFD(1))
		return true
	catch
		return false
	end
end

# Start capturing this process's stdout, and say whether it worked. Capturing output is a
# convenience; running the command the user typed is the job, so a process with no usable stdout
# runs it uncaptured and says so in the console.
# WHEN THERE IS NO fd 1, MAKE ONE. iGMT normally runs as a GUI process (the desktop launcher, no
# console attached), where fd 1 is closed and the pipe capture above cannot start — the console then
# showed "[this process has no stdout to capture]" and nothing else. That note is not an answer: the
# whole output of `grdinfo`, `gmtinfo` and every other GMT module that REPORTS instead of returning
# is written with C-level printf, so a console that cannot read fd 1 can never show it.
#
# A temporary file dup'd onto fd 1 captures both sides — C printf and Julia's own prints — and is
# undone the moment the command ends. `Base.Libc.dup(src, target)` is dup2; fd 1 being closed is
# exactly the case dup2 is for.
# `fd(::IOStream)` is an Int on some Julia versions and a RawFD on others; dup wants a RawFD.
_rawfd(x) = x isa RawFD ? x : RawFD(x)
# ...and the plain number a C call wants (`Int(::RawFD)` has no method: on Julia 1.14 it threw inside
# _ucrt_capture_begin's try, so ucrt's descriptor was never bound and MB-System's report escaped).
_fdnum(x)::Int = x isa RawFD ? Int(reinterpret(Cint, x)) : Int(x)   # (1.14's RawFD has no `fd` field)

# `target` is the descriptor: 1 (stdout) or 2 (stderr). STDERR TOO: GMT writes its usage text, its
# warnings and its errors (GMT_Message, GMT_Report) to stderr, so a console that read only fd 1 showed
# `gmt("mblist")` as a bare "GMT error number = 72" with the help text it had just printed missing.
#
# TWO C RUNTIMES ON WINDOWS, TWO DESCRIPTOR TABLES. Julia's `dup` is msvcrt's; GMT, MB-System and
# every MSVC-built library write through ucrt (ucrtbase.dll), whose fd 1/2 are separate entries that
# merely START on the same OS handle. msvcrt's dup2 CLOSES that shared handle and opens the capture
# file in its place, and ucrt only "followed" because Windows usually hands the new handle the SAME
# number. When another thread opened a handle in between, ucrt's writes went to someone else's handle
# and the report was lost (the mbprocess dialog's "nothing reported", test-mbprocess-gui.jl, only in a
# full run). So the capture binds ucrt's own descriptor too, and the shared original handle is made
# unclosable the first time, so neither runtime can close it under the other.
const _UCRT = "ucrtbase"
const _STD_PROTECTED = falses(2)

_ucrt_osf(target::Int) = ccall((:_get_osfhandle, _UCRT), Int, (Cint,), Cint(target))

# Called BEFORE msvcrt's dup2, which is what would close the shared original.
function _std_protect(target::Int)
	(Sys.iswindows() && !_STD_PROTECTED[target]) || return
	try
		hm = ccall((:_get_osfhandle, "msvcrt"), Int, (Cint,), Cint(target))
		hu = _ucrt_osf(target)
		if hu != -1 && hu == hm                              # still the shared original: never close it
			ccall((:SetHandleInformation, "kernel32"), Cint, (Int, UInt32, UInt32), hu, 0x2, 0x2)
		end
		_STD_PROTECTED[target] = true
	catch
	end
end

function _ucrt_capture_begin(target::Int, io::IOStream)::Cint
	Sys.iswindows() || return Cint(-1)
	try
		usaved = ccall((:_dup, _UCRT), Cint, (Cint,), Cint(target))      # -1 when ucrt has none
		hf = ccall((:_get_osfhandle, "msvcrt"), Int, (Cint,), Cint(_fdnum(fd(io))))
		proc = ccall((:GetCurrentProcess, "kernel32"), Int, ())
		hdup = Ref{Int}(0)
		ccall((:DuplicateHandle, "kernel32"), Cint, (Int, Int, Int, Ref{Int}, UInt32, Cint, UInt32),
		      proc, hf, proc, hdup, 0, 0, 0x2) == 0 && return usaved
		ufd = ccall((:_open_osfhandle, _UCRT), Cint, (Int, Cint), hdup[], Cint(0x0001))   # _O_WRONLY
		ufd < 0 && (ccall((:CloseHandle, "kernel32"), Cint, (Int,), hdup[]); return usaved)
		ccall((:_dup2, _UCRT), Cint, (Cint, Cint), ufd, Cint(target))
		ccall((:_close, _UCRT), Cint, (Cint,), ufd)
		return usaved
	catch
		return Cint(-1)
	end
end

function _ucrt_capture_end(target::Int, usaved::Cint)
	Sys.iswindows() || return
	try
		ccall((:fflush, _UCRT), Cint, (Ptr{Cvoid},), C_NULL)          # ucrt's buffers, before the file is read
		usaved < 0 && return
		ccall((:_dup2, _UCRT), Cint, (Cint, Cint), usaved, Cint(target))
		ccall((:_close, _UCRT), Cint, (Cint,), usaved)
	catch
	end
end

function _console_capture_file(target::Int = 1)
	name = target == 1 ? "stdout" : "stderr"
	path = tempname()
	local io
	try
		io = open(path, "w")
	catch e
		return nothing, "[this process has no $name to capture: " * sprint(showerror, e) * "]\n"
	end
	_std_protect(target)
	saved = try Base.Libc.dup(RawFD(target)) catch; nothing end     # nothing when the fd really is closed
	try
		Base.Libc.dup(_rawfd(fd(io)), RawFD(target))
	catch e
		close(io); rm(path; force = true)
		return nothing, "[this process has no $name to capture: " * sprint(showerror, e) * "]\n"
	end
	usaved = _ucrt_capture_begin(target, io)                  # ...ucrt's descriptor too (see above)
	old = target == 1 ? stdout : stderr
	try target == 1 ? redirect_stdout(io) : redirect_stderr(io) catch end   # ...and Julia's own prints as well
	return (path = path, io = io, saved = saved, old = old, target = target, usaved = usaved), ""
end

# Undo it and hand back what the command printed.
function _console_capture_file_end(st)
	st === nothing && return ""
	try st.target == 1 ? redirect_stdout(st.old) : redirect_stderr(st.old) catch end
	ccall(:fflush, Cint, (Ptr{Cvoid},), C_NULL)                # C stdio buffers, before the file is read
	_ucrt_capture_end(st.target, st.usaved)
	if st.saved !== nothing
		try Base.Libc.dup(st.saved, RawFD(st.target)) catch end
		# The saved fd came from Julia's `dup`, msvcrt's on Windows. A bare `ccall(:close)` never
		# resolves there, and on some machines Julia's own "could not load symbol" message then reads
		# address 0 and kills the process (crash reports 2026-12-01, Windows 10 19045).
		try
			Sys.iswindows() ? ccall((:_close, "msvcrt"), Cint, (Cint,), Cint(_fdnum(st.saved))) :
			                  ccall(:close, Cint, (Cint,), Cint(_fdnum(st.saved)))
		catch
		end
	else
		# There was no fd 1 to put back (the GUI case this exists for). Point it at the null device
		# rather than at a temp file that is about to be deleted, so the next command starts from a
		# clean, valid descriptor instead of writing into a hole.
		try
			devnull_io = open(Sys.iswindows() ? "NUL" : "/dev/null", "w")
			Base.Libc.dup(_rawfd(fd(devnull_io)), RawFD(st.target))
		catch
		end
	end
	try close(st.io) catch end
	txt = try read(st.path, String) catch; "" end
	try rm(st.path; force = true) catch end
	return txt
end

function _console_capture()
	_stdout_capturable() || return nothing, nothing, nothing, ""   # the file route takes over
	try
		rd, wr = redirect_stdout()
		# PARENTHESISED: `@async f(x), ""` would hand the macro the whole tuple and return three
		# elements instead of four.
		return rd, wr, (@async read(rd, String)), ""
	catch e
		# Said out loud in the console itself (not to stderr, where nobody is looking, and not into
		# the failure sink, which would turn a headless run into a suite failure).
		return nothing, nothing, nothing, "[this process has no stdout to capture: " *
		                                  sprint(showerror, e) * "]\n"
	end
end

# The Julia REPL puts InteractiveUtils (versioninfo, @which, @edit, subtypes, ...) into Main when it
# starts. A session with no REPL -- the desktop launcher -- never gets it, and the console answered
# `versioninfo()` with "UndefVarError: `versioninfo` not defined in `Main`". So the console does what
# the REPL does, with the REPL's own call, before its first command.
const _CONSOLE_IUTILS = Ref(false)

# A call a TOOL makes through this door (every Aquamoto slice, every dialog request) is spelled
# `InteractiveGMT.<function>(...)`. Those run exactly as they always did; the REPL-only extras below
# (InteractiveUtils, `ans`) are for what the user TYPES -- a slice call must not overwrite `ans`.
_console_typed(code::String)::Bool = !startswith(lstrip(code), "InteractiveGMT.")

function _console_eval_run(scene::Ptr{Cvoid}, cmd::Cstring, buf::Ptr{UInt8}, cap::Cint)::Cint
	code = unsafe_string(cmd)
	typed = _console_typed(code)
	if typed && !_CONSOLE_IUTILS[]
		try Base.load_InteractiveUtils(Main) catch end
		_CONSOLE_IUTILS[] = true
	end
	fig  = get(_FIGREG, scene, nothing)
	fig !== nothing && Core.eval(Main, :(fig = $fig))   # console's `fig` = this window
	# Capture the command's stdout through a real pipe (redirect_stdout rejects an IOBuffer);
	# an async reader drains it so a chatty command can't deadlock on a full pipe buffer.
	old = stdout
	rd, wr, reader, note = _console_capture()
	# No usable fd 1 (a GUI process): capture through a temp file dup'd onto it instead, so GMT's own
	# printf output reaches the console like everything else.
	fst = nothing
	if reader === nothing
		fst, note = _console_capture_file()
	end
	# stderr always through the file route: GMT's usage text, warnings and errors are written there.
	est, enote = _console_capture_file(2)
	val = nothing;  err = nothing
	# a TYPED command's `iview` lands in THIS window when it can (dispatch.jl _into_console_window)
	prev_scene = _CONSOLE_SCENE[]
	_CONSOLE_SCENE[] = typed ? scene : C_NULL
	try
		val = Core.eval(Main, Meta.parseall(code))
		# `ans` = the last result, as the REPL keeps it (another REPL-only thing a session with no
		# REPL never has). Only on success: a failed command leaves the previous `ans` alone, as
		# there. QuoteNode so a Symbol or Expr result is stored, not evaluated.
		typed && Core.eval(Main, Expr(:(=), :ans, QuoteNode(val)))
		# GMT.jl's own types (a grid or cube IS an AbstractArray) show through GMT.jl's `show` -- the metadata,
		# never every node -- and it writes to stdout, so it must run here, inside the capture.
		parentmodule(typeof(val)) === GMT && (show(val); val = nothing)
	catch e
		err = e
	finally
		_CONSOLE_SCENE[] = prev_scene
		if wr !== nothing
			try redirect_stdout(old) catch end
			close(wr)
		end
	end
	etxt = est !== nothing ? _console_capture_file_end(est) : enote
	txt = reader !== nothing ? fetch(reader) : (fst !== nothing ? _console_capture_file_end(fst) : note)
	rd === nothing || close(rd)
	# What went to stderr comes first: a module's messages (and its usage text) precede its result.
	if !isempty(etxt)
		(!endswith(etxt, "\n") && !isempty(txt)) && (etxt *= "\n")
		txt = etxt * txt
	end
	if err !== nothing
		(!isempty(txt) && !endswith(txt, "\n")) && (txt *= "\n")
		txt *= sprint(showerror, err)
	elseif val !== nothing
		(!isempty(txt) && !endswith(txt, "\n")) && (txt *= "\n")
		txt *= sprint(show, MIME("text/plain"), val)
	end
	# Byte count back to C; NEGATIVE flags an error so the caller (e.g. the X,Y tool's collapsed
	# Console) can pop open / highlight it. Callers that ignore the sign just read |n| bytes.
	n = _console_write(buf, cap, txt)
	return err === nothing ? n : Cint(-n)
end

# Push one execution-error line into a 3-D viewer window's read-only "Errors" tab (gmtvtk_log_error).
# `scene` is the window's C handle. The X,Y tool has its own twin (_xy_log -> gmtvtk_xyplot_log).
# Best-effort + NEVER throws, so a catch block can call it without masking the original error.
function _viewer_log_error(scene::Ptr{Cvoid}, msg::AbstractString)
	_record_tool_error(msg)        # so the test suite fails on anything no test claimed
	# Loud the instant it happens for a user; under the test suite the verdict testsets print every
	# unclaimed one at the end instead, so a run does not bury the terminal in expected refusals.
	_TEST_MODE[] ? (@debug msg) : (@error msg)
	# ...and so does the window that was asked to do the work. gmtvtk_log_error, NOT the info twin:
	# the two write the same line into the same log, and what separates them is the RED DOT on the
	# status corner's bubble. A failure raises it; a notice does not.
	try
		ccall(_fn(:gmtvtk_log_error), Cvoid, (Ptr{Cvoid}, Cstring), scene, String(msg))
	catch
	end
	return
end

# The SAME line in the SAME window console, for a message that is NOT a failure: "Saved session ->
# …", "Pasted 412 points", "grdseamount: wrote the time-step grids to …", "already in this window;
# nothing was downloaded". They travelled through _viewer_log_error only because it was the only way
# to put a line in that console — and the day the failures started being RECORDED, every one of these
# notices became a phantom error in the sink (`earthregions` reporting success and "logging an error"
# was the first one to trip `_errored`). Display is shared, intent is not: this one does not record,
# and on the C side it goes to gmtvtk_log_info, which writes the line WITHOUT lighting the status
# corner's red dot — a dot raised by "nothing was downloaded" is a dot nobody reads twice.
function _viewer_log_info(scene::Ptr{Cvoid}, msg::AbstractString)
	try
		ccall(_fn(:gmtvtk_log_info), Cvoid, (Ptr{Cvoid}, Cstring), scene, String(msg))
	catch
	end
	return
end


# Is `cmd` a complete input? 1 = run it, 0 = an open block / bracket / string, so the console's Enter
# adds a continuation line instead (the Julia REPL's own test: the parse ends in an `:incomplete`).
# A syntax ERROR is complete -- running it is how the user gets to see the message. Never throws.
function _console_complete(cmd::Cstring)::Cint
	try
		ex = Meta.parseall(unsafe_string(cmd))
		return any(a -> a isa Expr && a.head === :incomplete, ex.args) ? Cint(0) : Cint(1)
	catch
		return Cint(1)
	end
end

# Build the C-callable pointers and install them in the DLL. Called once from __init__, after the
# library loads. One @cfunction each for the whole session.
function _register_console_eval()
	fptr = @cfunction((s,c,b,n)->Base.invokelatest(_console_eval,s,c,b,n), Cint, (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Cint))
	ccall(_fn(:gmtvtk_set_julia_eval), Cvoid, (Ptr{Cvoid},), fptr)
	cptr = @cfunction(c->Base.invokelatest(_console_complete,c), Cint, (Cstring,))
	ccall(_fn(:gmtvtk_set_julia_complete), Cvoid, (Ptr{Cvoid},), cptr)
	ccall(_fn(:gmtvtk_set_console_history_path), Cvoid, (Cstring,), _repl_history_file())
	return
end

# The Julia REPL's own history file, found the way REPL.find_hist_file finds it ($JULIA_HISTORY, else
# <first depot>/logs/repl_history.jl), without loading REPL. The console saves and recalls there, so
# it and the terminal REPL share one history.
function _repl_history_file()
	f = get(ENV, "JULIA_HISTORY", "")
	isempty(f) || return f
	return isempty(DEPOT_PATH) ? "" : joinpath(first(DEPOT_PATH), "logs", "repl_history.jl")
end
