# mbnavadjust.jl — EXPERIMENTAL (switched by its include line in InteractiveGMT.jl) — the navigation
# adjustment tool: MB-System's own mbnavadjust-qt (deps/src/mbnavadjust/: its Qt windows and the GUI-free
# core they build from). This file opens it, and is the host for what upstream does outside its own code:
#
#   RUN   upstream runs MB-System programs through system(): "cd <dir> ; mbdatalist ...",
#         "cd <dir> ; mbprocess -C4", "cd <dir> ; ./mbgrid_adj.cmd" (a script of mbgrid lines it wrote)
#         and "chmod +x <script>". Each program is run here IN THIS PROCESS, as the MB-System GMT module of
#         the same name, in the project's folder, through the ONE MB module runner (mbprocess.jl's
#         _mbp_module); chmod has nothing to do on a file the runner reads.

export mbnavadjust

# --- RUN ------------------------------------------------------------------------------------------
# One script line or command: the program and its arguments
function _mbna_program(line::AbstractString)::Int
	s = strip(line)
	(isempty(s) || startswith(s, '#')) && return 0
	prog, args = let i = findfirst(isspace, s)
		i === nothing ? (String(s), "") : (String(s[1:prevind(s, i)]), String(strip(s[i:end])))
	end
	prog == "chmod" && return 0                     # the script is read here, never executed by a shell
	if startswith(prog, "./") || startswith(prog, ".\\")
		script = prog[3:end]
		isfile(script) || error("No such script: $(joinpath(pwd(), script))")
		# a script upstream wrote: lines continued with a backslash, one program per line
		text = replace(read(script, String), r"\\\r?\n" => " ")
		st = 0
		for l in split(text, '\n')
			st = _mbna_program(l)
			st != 0 && return st
		end
		return st
	end
	# upstream's programs parse their options with getopt, which takes "-I file"; a GMT module wants
	# "-Ifile": a lone option letter takes the token after it as its value
	toks = split(args)
	opts = String[]
	i = 1
	while i <= length(toks)
		t = String(toks[i])
		if length(t) == 2 && t[1] == '-' && isletter(t[2]) && i < length(toks) && !startswith(toks[i + 1], '-')
			t *= toks[i + 1]
			i += 1
		end
		push!(opts, t)
		i += 1
	end
	println("MBnavadjust: ", prog, " ", join(opts, ' '))
	st, txt = _mbp_module(prog, opts)
	isempty(txt) || println(txt)
	return st
end

# upstream's system(command): "cd <dir> ; <program> ...", or a lone program
function _mbna_run(command::String)::Int
	parts = strip.(split(command, ';'))
	dir = ""
	if !isempty(parts) && startswith(parts[1], "cd ")
		dir = String(strip(parts[1][4:end]))
		parts = parts[2:end]
	end
	run1() = (st = 0; for p in parts; st = _mbna_program(p); st != 0 && break; end; st)
	return isempty(dir) ? run1() : cd(run1, dir)
end

# THE C ENTRY POINTS NEVER THROW (an exception through the Qt pump stops the window's event loop).
function _on_mbna_run(cmd::Cstring)::Cint
	try
		return Cint(_mbna_run(unsafe_string(cmd)))
	catch e
		@tool_error "MBnavadjust: $(sprint(showerror, e))"
		return Cint(-1)
	end
end

# NOTHING OF THIS TOOL RUNS AT START-UP: the menu entry fires warmupTool("mbnavadjust") and waits for the
# callbacks; mbnavadjust() wires them itself. The warm_register entry is a Dict insertion only.
const _MBNA_WIRED = Ref(false)
function _register_mbnavadjust()
	_MBNA_WIRED[] && return
	haskey(_LIB_FNS, :gmtvtk_set_mbnavadjust_callbacks) || return   # a DLL built without this tool
	run = @cfunction(c -> Base.invokelatest(_on_mbna_run, c)::Cint, Cint, (Cstring,))
	ccall(_fn(:gmtvtk_set_mbnavadjust_callbacks), Cvoid, (Ptr{Cvoid}, Ptr{Cvoid}), run, C_NULL)
	_MBNA_WIRED[] = true
	return
end
warm_register("mbnavadjust", _register_mbnavadjust)

"""
	mbnavadjust(project=""; fig=nothing) -> Bool

Open the navigation adjustment tool, MB-System's own `mbnavadjust` (its Qt version, mbnavadjust-qt): the bathymetry of overlapping
and crossing swath lines is made to agree by adjusting their navigation. The files of a project are cut
into sections; where two sections overlap they form a crossing, at which an offset — a tie — is set by
hand (dragging one section's contours over the other's) or by correlation (Auto-Pick). An inversion turns
the ties into a smooth navigation adjustment for every file, which mbprocess then applies.

- `project`: an mbnavadjust project (`.nvh`) to open, as `mbnavadjust -I project`; empty: File > New or
  File > Open in the tool.
- `fig`: the viewer window the tool belongs to (it parks in its Scene Objects when closed or minimised).

The project's programs (mbdatalist, mbprocess, mbgrid) run as MB-System's GMT modules, in this process;
It is also on Geophysics > MB-System, as "MBnavadjust". The swath files are read through MB-System's MBIO
library, the same one the swath editor (`mbedit`) uses and found the same way.

Returns `true` when the tool is open (and the project, when one is given).

```julia
mbnavadjust("C:/surveys/adjust/Project.nvh")
```
"""
function mbnavadjust(project::String = ""; fig = nothing)
	isdefined(@__MODULE__, :_push_mbio_hint) && _push_mbio_hint()   # the MBIO GMT loads (mbedit.jl)
	_register_mbnavadjust()
	h = fig === nothing ? C_NULL : fig.h
	ok = ccall(_fn(:gmtvtk_mbnavadjust_open), Cint, (Ptr{Cvoid}, Cstring), h, project)
	_start_pump()
	return ok == 1
end

# --- for tests ------------------------------------------------------------------------------------
# (open, project_open, num_ties, inversion_status, busy)
function _mbnavadjust_state()
	v = zeros(Cint, 5)
	ccall(_fn(:gmtvtk_mbnavadjust_state), Cint, (Ptr{Cint}, Cint), v, Cint(5))
	return (open = v[1] == 1, project_open = v[2] == 1, num_ties = Int(v[3]), inversion_status = Int(v[4]),
	        busy = v[5] == 1)
end

_mbnavadjust_close()::Bool = ccall(_fn(:gmtvtk_mbnavadjust_close), Cint, ()) == 1