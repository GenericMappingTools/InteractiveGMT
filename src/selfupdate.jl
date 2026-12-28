# selfupdate.jl — update!() pulls the latest InteractiveGMT source in place and rebuilds the
# binaries, for a `] dev`-installed checkout ONLY.
#
# Why this exists: `] dev https://github.com/GenericMappingTools/InteractiveGMT` clones ONCE to
# a fixed, permanent directory (~/.julia/dev/InteractiveGMT by default) that never moves again --
# unlike a plain `Pkg.add`, which re-checks-out into a brand NEW content-hashed folder on every
# single `Pkg.update`. A fixed directory means a Desktop shortcut never goes stale. The one thing
# `dev` doesn't give you for free is an update mechanism: Pkg.update() deliberately skips dev'd
# packages (you're expected to manage their git state yourself). update!() is that missing piece
# — using Julia's BUNDLED LibGit2, not a system `git.exe`, so end users never need git installed.

using LibGit2
# (no `import Pkg`: the binary sync runs deps/build.jl directly, see below. Pkg appears in this
# file only as advice in the error text for a non-dev install.)

# What one update did, for Help > Check for Updates (`_update_gui`): the progress lines update!()
# prints are for a REPL user; the window shows only this. Reset at each update!().
mutable struct _UpdOutcome
	changed::Bool              # source files or binaries were replaced
	notes::Vector{String}      # did not fail, but the user must know (source kept: local changes)
	failed::Vector{String}     # a step that failed
end
const _UPD = _UpdOutcome(false, String[], String[])

# A failed step, recorded for the window's summary; returns `msg` for the @tool_error log line a REPL
# user has always had: `@tool_error _upd_failed("...") exception=(e,)`.
_upd_failed(msg::String)::String = (push!(_UPD.failed, msg); msg)

# (name, size, mtime) of every file in `dir`: compared before/after a step that may replace them.
_dir_sig(dir::String) =
	isdir(dir) ? sort([(f, filesize(joinpath(dir, f)), mtime(joinpath(dir, f))) for f in readdir(dir)]) : Tuple{String,Int,Float64}[]

"""
    InteractiveGMT.update!()

Pull the latest InteractiveGMT source in place (fast-forward only) and rebuild the binaries.
Only works for a `] dev`-installed checkout — a plain `Pkg.add` install should use
`Pkg.update("InteractiveGMT")` instead.
"""
function update!()
	_UPD.changed = false;  empty!(_UPD.notes);  empty!(_UPD.failed)
	if !isdir(joinpath(_PKGROOT, ".git"))
		# A plain `Pkg.add` install lives in the depot's content-hashed packages folder: Pkg owns it.
		_is_pkg_add_install(_PKGROOT) && error(
			"InteractiveGMT at $_PKGROOT is a `Pkg.add` install -- update it with " *
			"Pkg.update(\"InteractiveGMT\").")
		# Anything else is an unpacked iGMT-win64-full bundle: no git, its OWN src/ deps/ui data/ and
		# its OWN deps/build binaries (which libgmtvtk.jl loads before the depot copy). Check for
		# Updates used to stop right here with an error, so such an install never got ANYTHING new --
		# students computed reflectance with September code (2026-12-03). It now refreshes all of it.
		_update_bundle!(_PKGROOT)
		return nothing
	end

	# A source pull that cannot fast-forward MUST NOT stop the binary sync. These are two
	# independent things: the .jl source comes from git, gmtvtk.dll + its VTK/Qt runtime come from
	# release assets. Letting a dirty working tree throw here used to skip Pkg.build entirely, so
	# "Check for updates" silently did NOTHING on exactly the machines that most needed the new
	# binaries -- the failure looked like the download being broken when it had never been tried.
	repo = LibGit2.GitRepo(_PKGROOT)
	try
		println("InteractiveGMT: fetching latest changes... ($_PKGROOT)")
		LibGit2.fetch(repo)
		before = LibGit2.head_oid(repo)
		if LibGit2.merge!(repo; fastforward=true)
			after = LibGit2.head_oid(repo)
			println(before == after ? "InteractiveGMT: source already up to date." :
			        "InteractiveGMT: source updated $(string(before)[1:8]) -> $(string(after)[1:8]).")
			before == after || (_UPD.changed = true)
		else
			push!(_UPD.notes, "The source was not updated: this checkout has local changes or a diverged history.")
			@warn "InteractiveGMT: couldn't fast-forward the source (local changes or diverged " *
			      "history) at $_PKGROOT -- keeping the current source and syncing the binaries anyway."
		end
	catch e
		@tool_error _upd_failed("InteractiveGMT: source update failed -- syncing the binaries anyway.") exception=(e,)
	finally
		close(repo)
	end

	# gmtvtk.dll is a separately-rolling release asset (dll-latest, re-uploaded in place on its own
	# cadence) -- it can be newer than the last source commit, so its refresh is NOT gated behind
	# a source-diff check above. deps/build.jl always re-fetches it unconditionally; run it every
	# time update! runs, source-changed or not.
	#
	# RUN THE SCRIPT DIRECTLY, not through Pkg.build. Measured 2026-09-01: deps/build.jl does its
	# whole job (two GitHub API calls, and a ~1.3 MB download only when the asset actually changed)
	# in 1.4 s, while Pkg.build("InteractiveGMT") took 258 s for the same result -- it resolves the
	# environment and then AUTO-PRECOMPILES every package in it. That precompile is not work saved:
	# Julia invalidates the caches the git pull above just touched and rebuilds them at the next
	# `using` regardless, which is what the "restart Julia" line below already asks for -- and only
	# for what changed, instead of the whole environment.
	#
	# A subprocess rather than include(): build.jl is a script full of top-level consts (SHARED_ROOT,
	# LIB_NAME, main, ...) and include() evaluates at MODULE scope, so pulling it in here would
	# scatter those names through InteractiveGMT. It needs no environment resolution -- Downloads and
	# tar only -- so a bare julia is enough.
	println("InteractiveGMT: syncing gmtvtk binaries...")
	let script = joinpath(_PKGROOT, "deps", "build.jl")
		if isfile(script)
			# build.jl reports nothing back: what it replaced is read off the two folders it may write.
			bins = (_bin_dir(), dirname(_shared_lib()))
			sig0 = map(_dir_sig, bins)
			try
				run(`$(Base.julia_cmd()) --startup-file=no --color=no $script`)
				map(_dir_sig, bins) == sig0 || (_UPD.changed = true)
			catch e
				@tool_error _upd_failed("InteractiveGMT: the binary sync failed -- the source is updated, \
				       the binaries are unchanged.") exception=(e,)
			end
		else
			@tool_error _upd_failed("InteractiveGMT: deps/build.jl not found at $script -- binaries not synced.")
		end
	end
	println("InteractiveGMT: update complete. Restart i'GMT to use the new version.")
	return nothing
end

# ------------------------------------------------------------ update of an unpacked bundle (no git)
# An unpacked iGMT full bundle carries the source tree's src/ data/ deps/ui (deps/CMakeLists.txt,
# COMPONENT full) and its OWN deps/build binaries, which libgmtvtk.jl loads before the depot copy.
# Its update fetches ONLY what changed:
#   * source: one GitHub API call lists master's files with their git blob hashes; a file is
#     downloaded only when the local copy hashes differently;
#   * gmtvtk.dll: the dll-only zip, only when that release asset is newer than the one installed;
#   * the VTK/Qt runtime bundle: only when deps/RUNTIME_VERSION moved, or a module the dll needs is
#     missing. NEVER because a .jl or .ui file changed.
const _GH_REPO = "GenericMappingTools/InteractiveGMT"
const _BUNDLE_SOURCE_DIRS  = ("src/", "data/", "deps/ui/")
const _BUNDLE_SOURCE_FILES = ("deps/RUNTIME_VERSION", "Project.toml", "iview_app.jl")
const _BUNDLE_ARCH       = Sys.ARCH === :aarch64 ? "arm64" : "x86_64"
const _BUNDLE_LIB_ASSET  = Sys.iswindows() ? "gmtvtk-win64.zip" :
                           Sys.isapple()   ? "gmtvtk-macos-$_BUNDLE_ARCH.tar.gz" : "gmtvtk-linux-x86_64.tar.gz"
const _BUNDLE_FULL_ASSET = Sys.iswindows() ? "iGMT-win64-full.zip" :
                           Sys.isapple()   ? "iGMT-macos-$_BUNDLE_ARCH-full.tar.gz" : "iGMT-linux-x86_64-full.tar.gz"
const _BUNDLE_REQUIRES   = Sys.iswindows() ? ".dll_requires" : Sys.isapple() ? ".dylib_requires" : ".so_requires"
const _PKG_ID = Base.PkgId(Base.UUID("44cfe95a-1eb2-52ea-b672-e2afdf69b78f"), "Pkg")

_is_pkg_add_install(root::String)::Bool =
	any(d -> startswith(lowercase(abspath(root)), lowercase(abspath(joinpath(d, "packages")))), DEPOT_PATH)

function _gh_get(url::String)::String
	io = IOBuffer()
	h = ["User-Agent" => "InteractiveGMT.jl", "Accept" => "application/vnd.github+json"]
	isempty(get(ENV, "GITHUB_TOKEN", "")) || push!(h, "Authorization" => "Bearer " * ENV["GITHUB_TOKEN"])
	GMT.Downloads.download(url, io; headers = h)
	return String(take!(io))
end

# A path for a raw.githubusercontent.com URL: each segment percent-encoded (spaces, accents).
_url_path(p::String)::String = join([join(Char(b) in ('-', '.', '_', '~') || isletter(Char(b)) && b < 0x80 ||
                                          isdigit(Char(b)) ? string(Char(b)) : "%" * uppercase(string(b; base = 16, pad = 2))
                                          for b in codeunits(s)) for s in split(p, '/')], '/')

# The JSON string escapes GitHub puts in a path: \" \\ \/ and \uXXXX.
function _json_unescape(s::AbstractString)::String
	s = replace(s, r"\\u([0-9a-fA-F]{4})" => m -> string(Char(parse(UInt16, m[3:6]; base = 16))))
	return replace(s, "\\\"" => "\"", "\\/" => "/", "\\\\" => "\\")
end

# (commit, [(path, blob sha)]) of master, for the paths a bundle carries.
function _bundle_source_list()
	ref = match(r"\"sha\"\s*:\s*\"([0-9a-f]{40})\"", _gh_get("https://api.github.com/repos/$_GH_REPO/git/ref/heads/master"))
	ref === nothing && error("GitHub did not report the master commit")
	commit = ref[1]
	tree = _gh_get("https://api.github.com/repos/$_GH_REPO/git/trees/$commit?recursive=1")
	occursin(r"\"truncated\"\s*:\s*true", tree) && error("GitHub truncated the file list of $commit")
	list = Tuple{String,String}[]
	for m in eachmatch(r"\{[^{}]*?\"path\"\s*:\s*\"((?:[^\"\\]|\\.)*)\"[^{}]*?\"type\"\s*:\s*\"blob\"[^{}]*?\"sha\"\s*:\s*\"([0-9a-f]{40})\"[^{}]*\}", tree)
		p = _json_unescape(m[1])
		(any(d -> startswith(p, d), _BUNDLE_SOURCE_DIRS) || p in _BUNDLE_SOURCE_FILES) && push!(list, (p, m[2]))
	end
	isempty(list) && error("no source files in GitHub's list of $commit")
	return commit, list
end

# Julia code, dialogs (.ui) and data of master onto the bundle at `root`: only the files whose git
# blob hash differs from the local copy are downloaded.
function _update_bundle_source!(root::String, stamp::String)
	try
		println("InteractiveGMT: comparing the source with GitHub master...")
		pkg = Base.require(_PKG_ID)
		commit, list = _bundle_source_list()
		blob(f) = bytes2hex(Base.invokelatest(pkg.GitTools.blob_hash, f))
		todo = [(p, sha) for (p, sha) in list if !(isfile(joinpath(root, p)) && blob(joinpath(root, p)) == sha)]
		isempty(todo) && (println("InteractiveGMT: source already up to date."); return nothing)
		println("InteractiveGMT: downloading $(length(todo)) changed file(s) of master $(commit[1:8])...")
		asyncmap(todo; ntasks = 8) do (p, sha)
			f = joinpath(root, p)
			mkpath(dirname(f))
			for k in 1:3                  # a file can arrive damaged: only the one GitHub listed goes in
				GMT.Downloads.download("https://raw.githubusercontent.com/$_GH_REPO/$commit/$(_url_path(p))", f * ".new-$stamp")
				blob(f * ".new-$stamp") == sha && break
				k == 3 && (rm(f * ".new-$stamp"); error("$p arrived damaged three times"))
			end
			mv(f * ".new-$stamp", f; force = true)
		end
		println("InteractiveGMT: source updated, $(length(todo)) file(s) replaced in $root.")
		_UPD.changed = true
	catch e
		@tool_error _upd_failed("InteractiveGMT: source update failed -- syncing the binaries anyway.") exception=(e,)
	end
	return nothing
end

# updated_at of one release asset (its freshness signature), nothing if GitHub cannot be asked.
function _asset_updated_at(tag::String, asset::String)
	body = try _gh_get("https://api.github.com/repos/$_GH_REPO/releases/tags/$tag") catch; return nothing end
	m = match(Regex("\"name\"\\s*:\\s*\"" * asset * "\".*?\"updated_at\"\\s*:\\s*\"([^\"]+)\"", "s"), body)
	return m === nothing ? nothing : String(m[1])
end

# Download one release archive and extract its deps/build into the bundle. A DLL this process has
# mapped cannot be overwritten but can be renamed: those are moved aside first (swept next time).
function _bundle_fetch!(root::String, tag::String, asset::String, stamp::String)
	println("InteractiveGMT: downloading $asset ($tag)...")
	_UPD.changed = true
	arch = ".igmt-update-$stamp-" * asset          # inside root: bsdtar is handed a relative name
	GMT.Downloads.download("https://github.com/$_GH_REPO/releases/download/$tag/$asset", joinpath(root, arch))
	try
		cd(root) do
			for n in readlines(`$(_craft_tar()) -tf $arch`)
				f = joinpath(root, strip(n))
				(Sys.iswindows() && endswith(lowercase(f), ".dll") && isfile(f)) || continue
				try rm(f; force = true) catch; mv(f, f * ".old-$stamp"; force = true) end
			end
			run(`$(_craft_tar()) -xf $arch deps/build`)
		end
	finally
		rm(joinpath(root, arch); force = true)
	end
	return nothing
end

function _bundle_missing_modules(bdir::String)::Vector{String}
	man = joinpath(bdir, _BUNDLE_REQUIRES)
	isfile(man) || return String[]
	return filter(n -> !isempty(n) && !startswith(n, "#") && !isfile(joinpath(bdir, n)), String.(strip.(readlines(man))))
end

function _sweep_old_files(dir::String)
	isdir(dir) || return nothing
	for f in readdir(dir; join = true)
		occursin(".old-", basename(f)) || continue
		try rm(f; force = true) catch e
			@warn "InteractiveGMT: couldn't remove a leftover of an earlier update" file=f exception=e
		end
	end
	return nothing
end

_read_pin(f::String)::String = isfile(f) ? String(strip(read(f, String))) : ""

function _update_bundle!(root::String)
	stamp = "$(getpid())-$(round(Int, time()))"
	bdir  = joinpath(root, "deps", "build")
	_sweep_old_files(bdir)
	# The runtime the bundle HAS: its marker, else the pin it shipped with, else unknown (= whatever
	# the source update brings: assumed current, and the module check below repairs it if not).
	marker = joinpath(bdir, ".full_runtime_installed")
	oldpin = _read_pin(marker)
	isempty(oldpin) && (oldpin = _read_pin(joinpath(root, "deps", "RUNTIME_VERSION")))
	_update_bundle_source!(root, stamp)
	_update_bundle_binaries!(root, stamp, oldpin)
	println("InteractiveGMT: update complete. Restart i'GMT to use the new version.")
	return nothing
end

# The bundle's own deps/build: the runtime bundle only when the pin moved from `oldpin` (or modules
# are missing), the dll-only zip only when its release asset is newer than the one installed.
function _update_bundle_binaries!(root::String, stamp::String, oldpin::String)
	bdir   = joinpath(root, "deps", "build")
	marker = joinpath(bdir, ".full_runtime_installed")
	newpin = _read_pin(joinpath(root, "deps", "RUNTIME_VERSION"))
	isempty(oldpin) && (oldpin = newpin)
	mkpath(bdir)
	try
		if !isempty(newpin) && newpin != oldpin
			println("InteractiveGMT: the VTK/Qt runtime moved ($oldpin -> $newpin).")
			_bundle_fetch!(root, newpin, _BUNDLE_FULL_ASSET, stamp)
			rm(joinpath(bdir, ".dll_release_sig"); force = true)
		end
		isempty(newpin) || write(marker, newpin)
		sigf = joinpath(bdir, ".dll_release_sig")
		sig  = _asset_updated_at("dll-latest", _BUNDLE_LIB_ASSET)
		if sig === nothing || _read_pin(sigf) != sig
			_bundle_fetch!(root, "dll-latest", _BUNDLE_LIB_ASSET, stamp)
			sig === nothing || write(sigf, sig)
		else
			println("InteractiveGMT: gmtvtk binaries already up to date.")
		end
		miss = _bundle_missing_modules(bdir)
		if !isempty(miss) && !isempty(newpin)
			@warn "InteractiveGMT: modules the viewer needs are missing -- fetching the runtime bundle." missing=join(miss, ", ")
			_bundle_fetch!(root, newpin, _BUNDLE_FULL_ASSET, stamp)
			_bundle_fetch!(root, "dll-latest", _BUNDLE_LIB_ASSET, stamp)   # the bundle's own dll is older
		end
	catch e
		@tool_error _upd_failed("InteractiveGMT: the binary update failed.") exception=(e,)
	end
	return nothing
end

# ------------------------------------------------------------ Help > Check for Updates, the window
# The window shows the END RESULT only, never update!()'s progress lines (those stay for a REPL user):
# first line a code the viewer reads -- 0 up to date, 1 updated, 2 failed -- then the text to show.
function _update_gui()::String
	err = ""
	try
		Base.CoreLogging.with_logger(Base.CoreLogging.NullLogger()) do
			redirect_stderr(() -> redirect_stdout(update!, devnull), devnull)
		end
	catch e
		err = sprint(showerror, e)
	end
	clean(m) = replace(m, r"^InteractiveGMT: " => "")
	if !isempty(err) || !isempty(_UPD.failed)
		lines = isempty(err) ? clean.(_UPD.failed) : [clean(err)]
		_UPD.changed && pushfirst!(lines, "Part of the update was installed.")
		return "2\nThe update did not complete.\n\n" * join(lines, "\n")
	end
	notes = isempty(_UPD.notes) ? "" : "\n\n" * join(_UPD.notes, "\n")
	_UPD.changed && return "1\ni'GMT was updated. The new version is used from the next start of i'GMT." * notes
	return "0\ni'GMT is up to date." * notes
end

# The launcher that started this session, "" when it was not started by one (a REPL session, which
# cannot be restarted from a window). iview_app.jl is the script the launcher runs (launcher.c); an
# installer bundle keeps igmt.exe beside igmt_bundle.ini, anything else in _bin_dir().
function _restart_launcher()::String
	basename(PROGRAM_FILE) == "iview_app.jl" || return ""
	haskey(ENV, "IGMT_APP") && return ENV["IGMT_APP"]      # iGMT.app out of the macOS DMG (launcher.c)
	exe = Sys.iswindows() ? "igmt.exe" : "igmt"
	r = Sys.iswindows() ? _julia_update_root() : ""
	for d in (r, _bin_dir())
		isempty(d) || !isfile(joinpath(d, exe)) || return joinpath(d, exe)
	end
	return ""
end

_can_restart()::Int = isempty(_restart_launcher()) ? 0 : 1

# Arm the restart: the launcher is started when this Julia EXITS, which it does once the viewer closes
# its last window (iview_app.jl's wait_windows returns). Started then, not now, so the new session
# never overlaps this one. Detached: it outlives this process.
function _arm_restart()::Int
	exe = _restart_launcher()
	isempty(exe) && return 0
	atexit(() -> try run(detach(Cmd([exe])); wait = false) catch end)
	return 1
end

# ------------------------------------------------------------ Help > Update GMT.jl: is there one?
# The item is shown only when a newer GMT.jl exists. Asked of GitHub in a background TASK the first
# time the Help menu opens (the viewer polls `_gmtjl_update_available` while the menu is up), so
# opening the menu never waits on the network. -1 = not known yet, 0 = none, 1 = there is one.
const _GMTJL_REPO  = "GenericMappingTools/GMT.jl"
const _GMTJL_NEWER = Ref{Int}(-1)
const _GMTJL_CHECK = Ref{Union{Nothing,Task}}(nothing)

function _gmtjl_update_available()::Int
	if _GMTJL_CHECK[] === nothing
		_GMTJL_CHECK[] = @async (_GMTJL_NEWER[] = try _gmtjl_newer() ? 1 : 0 catch; 0 end)
	end
	return _GMTJL_NEWER[]
end

function _gmtjl_newer()::Bool
	marker = joinpath(first(DEPOT_PATH), _GMTJL_MARKER)
	if isfile(marker)                        # an iGMT Windows install: its own GMT.jl clone
		dir = String(strip(read(marker, String)))
		isdir(joinpath(dir, ".git")) || return false
		repo = LibGit2.GitRepo(dir)
		local head, branch
		try
			head   = string(LibGit2.head_oid(repo))
			branch = LibGit2.headname(repo)
		finally
			close(repo)
		end
		m = match(r"\"sha\"\s*:\s*\"([0-9a-f]{40})\"", _gh_get("https://api.github.com/repos/$_GMTJL_REPO/git/ref/heads/$branch"))
		return m !== nothing && m[1] != head
	end
	# Anywhere else update_gmtjl! is Pkg.update("GMT"): only a registry install, never a `] dev` one.
	f = Base.locate_package(Base.PkgId(Base.UUID("5752ebe1-31b9-557e-87aa-f909b540aa54"), "GMT"))
	(f === nothing || !_is_pkg_add_install(dirname(dirname(f)))) && return false
	v = pkgversion(GMT)
	v === nothing && return false
	m = match(r"\"tag_name\"\s*:\s*\"v?([^\"]+)\"", _gh_get("https://api.github.com/repos/$_GMTJL_REPO/releases/latest"))
	m === nothing && return false
	latest = tryparse(VersionNumber, m[1])
	return latest !== nothing && latest > v
end

"""
    InteractiveGMT.update_gmtjl!()

Update GMT.jl (Help > Update GMT.jl). Two cases:

  * an iGMT Windows install (its depot holds the installer's marker, gmtjl_strip.jl): fast-forward
    the install's GMT.jl clone and take the JLLs its bundled GMT replaces out of it again;
  * anywhere else: `Pkg.update("GMT")` -- the registry GMT.jl, exactly as any Julia user updates it.
    A `] dev` GMT.jl checkout is the user's own and is not touched.
"""
function update_gmtjl!()
	if isfile(joinpath(first(DEPOT_PATH), _GMTJL_MARKER))
		_update_gmtjl()
	else
		f = Base.locate_package(Base.PkgId(Base.UUID("5752ebe1-31b9-557e-87aa-f909b540aa54"), "GMT"))
		f === nothing && (println("GMT.jl: not installed in this environment."); return nothing)
		dir = dirname(dirname(f))
		if !any(d -> startswith(lowercase(abspath(dir)), lowercase(abspath(joinpath(d, "packages")))), DEPOT_PATH)
			println("GMT.jl at $dir is a `] dev` checkout -- update it with git, not from here.")
			return nothing
		end
		println("GMT.jl: Pkg.update(\"GMT\")...")
		buf = IOBuffer()
		try
			run(pipeline(`$(Base.julia_cmd()) --startup-file=no --color=no -e "import Pkg; Pkg.update(\"GMT\")"`;
			             stdout=buf, stderr=buf))
			print(String(take!(buf)))
		catch e
			print(String(take!(buf)))
			@tool_error "GMT.jl: Pkg.update failed." exception=(e,)
			return nothing
		end
	end
	_GMTJL_NEWER[] = 0      # this session has done it: the menu item goes until the next start
	println("Restart i'GMT to use an updated GMT.jl.")
	return nothing
end

# ---------------------------------------------------------------------------- Help > Update Julia
# The Julia of an iGMT Windows install (deps\installer), replaced without a reinstall. LOCKED until a
# version is set here: "" = no Julia update is offered and the menu item stays greyed out. Set it to
# e.g. "1.15.0" once that Julia is known to work with iGMT; installs get it with Check for Updates.
const _JULIA_UPDATE_TO = ""

# <INSTDIR> of an iGMT Windows install (this julia is <INSTDIR>\julia\bin\julia.exe, beside
# igmt_bundle.ini, on a depot that holds the installer's marker), "" anywhere else.
function _julia_update_root()::String
	r = dirname(dirname(Sys.BINDIR))
	(isfile(joinpath(r, "igmt_bundle.ini")) && isfile(joinpath(first(DEPOT_PATH), _GMTJL_MARKER))) || return ""
	return r
end

# The Julia version Help > Update Julia installs, "" when there is none: locked, not an iGMT Windows
# install, or this Julia is already that one or newer. The viewer greys the item out on "".
function _julia_update_target()::String
	(Sys.iswindows() && !isempty(_JULIA_UPDATE_TO)) || return ""
	isempty(_julia_update_root()) && return ""
	VersionNumber(_JULIA_UPDATE_TO) > VERSION || return ""
	return _JULIA_UPDATE_TO
end

# For the viewer's Help menu: "" = not an iGMT Windows install, the item is NOT SHOWN; "-" = shown
# greyed out (no update); else the version it updates to.
function _julia_update_state()::String
	(Sys.iswindows() && !isempty(_julia_update_root())) || return ""
	v = _julia_update_target()
	return isempty(v) ? "-" : v
end

"""
    InteractiveGMT.update_julia!()

Help > Update Julia, iGMT Windows install only. Downloads the official portable Julia
`_JULIA_UPDATE_TO` into `<INSTDIR>\\julia-new`, gives it a copy of this environment and has IT resolve
and precompile the packages into the same depot (the caches are per Julia version: this Julia's are
not touched). The running Julia cannot be replaced, so `igmt.exe` swaps it at the next start of
i'GMT: `julia` -> `julia-old`, `julia-new` -> `julia` (launcher.c, julia_swap). When that start
brings the window up, `julia-old` is deleted; when it fails, `julia-old` is put back. Any failure
here removes what it made; nothing else changes.
"""
function update_julia!()
	v = _julia_update_target()
	isempty(v) && (println("No Julia update is available (this is Julia $VERSION)."); return nothing)
	root   = _julia_update_root()
	new    = joinpath(root, "julia-new")
	ver    = VersionNumber(v)
	url    = "https://julialang-s3.julialang.org/bin/winnt/x64/$(ver.major).$(ver.minor)/julia-$v-win64.zip"
	envold = joinpath(first(DEPOT_PATH), "environments", "v$(VERSION.major).$(VERSION.minor)")
	envnew = joinpath(first(DEPOT_PATH), "environments", "v$(ver.major).$(ver.minor)")
	tmp    = mktempdir()
	try
		ispath(new) && rm(new; recursive = true, force = true)
		println("Julia $v: downloading $url ...")
		zip = GMT.Downloads.download(url, joinpath(tmp, "julia.zip"))
		cd(() -> run(`$(_craft_tar()) -xf $zip`), tmp)
		src = joinpath(tmp, "julia-$v")
		isfile(joinpath(src, "bin", "julia.exe")) || error("the download has no julia-$v\\bin\\julia.exe")
		mv(src, new)
		if envnew != envold        # the dev paths in it are relative (../../dev/...): valid as they are
			mkpath(envnew)
			for f in ("Project.toml", "Manifest.toml")
				cp(joinpath(envold, f), joinpath(envnew, f); force = true)
			end
		end
		# WITH the depot's startup.jl (setup.jl): GMT's plugins find their DLLs while GMT.jl precompiles
		println("Julia $v: resolving and precompiling the packages (several minutes)...")
		jl = joinpath(new, "bin", "julia.exe")
		run(`$jl --color=no -e "import Pkg; Pkg.resolve(); Pkg.precompile()"`)
		write(joinpath(new, "igmt_ready"), v * "\n")
		println("Julia $v is ready. It replaces Julia $VERSION at the next start of i'GMT -- close every ",
		        "i'GMT window first. Julia $VERSION is deleted once Julia $v has started i'GMT; if that ",
		        "first start fails, Julia $VERSION is put back.")
	catch e
		rm(new; recursive = true, force = true)
		envnew != envold && rm(envnew; recursive = true, force = true)
		@tool_error "Julia $v: the update failed -- nothing was changed." exception=(e,)
	finally
		rm(tmp; recursive = true, force = true)
	end
	return nothing
end

# GMT.jl of an iGMT Windows install (gmtjl_strip.jl): only in a depot that holds the installer's
# marker. A registry GMT.jl or a user's own `] dev` GMT.jl is never touched.
function _update_gmtjl()
	marker = joinpath(first(DEPOT_PATH), _GMTJL_MARKER)
	isfile(marker) || return nothing
	dir = strip(read(marker, String))
	pf  = joinpath(dir, "Project.toml")
	(isdir(joinpath(dir, ".git")) && isfile(pf)) ||
		(@tool_error "GMT.jl: $dir (named in $marker) is not a git checkout -- not updated."; return nothing)

	olddeps = Set(_gmtjl_project_deps(pf))
	repo = LibGit2.GitRepo(dir)
	before = after = LibGit2.head_oid(repo)
	try
		# The stripped Project.toml is a local edit: back to git's own, or the pull cannot fast-forward
		write(pf, LibGit2.rawcontent(LibGit2.GitBlob(repo, "HEAD:Project.toml")))
		println("GMT.jl: fetching latest changes... ($dir)")
		LibGit2.fetch(repo)
		if LibGit2.merge!(repo; fastforward=true)
			after = LibGit2.head_oid(repo)
			println(before == after ? "GMT.jl: already up to date." :
			        "GMT.jl: updated $(string(before)[1:8]) -> $(string(after)[1:8]).")
		else
			@warn "GMT.jl: couldn't fast-forward at $dir -- keeping the current version."
		end
	catch e
		@tool_error "GMT.jl: update failed -- keeping the current version." exception=(e,)
	finally
		close(repo)
		_strip_gmtjl_project!(pf)      # always, a failed pull included: the JLLs never stay in
	end
	before == after && return nothing

	# deps\deps.jl again, with the new build.jl, from the same GMT the old one names. build.jl runs
	# the first `gmt` on PATH, so that GMT's bin dir goes first -- for that process only.
	depsjl = joinpath(dir, "deps", "deps.jl")
	try
		m = Module()
		Base.include(m, depsjl)
		gmtbin = dirname(replace(Base.invokelatest(getproperty, m, :_libgmt), '/' => '\\'))
		bf = joinpath(dir, "deps", "build.jl")
		withenv("PATH" => gmtbin * ";" * get(ENV, "PATH", "")) do
			cd(() -> run(`$(Base.julia_cmd()) --startup-file=no --color=no $bf`), dirname(bf))
		end
		_backslash_depsjl!(depsjl)
	catch e
		@tool_error "GMT.jl: rebuilding deps.jl failed." exception=(e,)
	end

	# New dependencies in the new GMT.jl: the environment's Manifest must get them (the JLLs stay out,
	# they are no longer in GMT.jl's Project.toml).
	if Set(_gmtjl_project_deps(pf)) != olddeps
		println("GMT.jl: its dependencies changed, resolving the environment...")
		try
			run(`$(Base.julia_cmd()) --startup-file=no --color=no -e "import Pkg; Pkg.resolve()"`)
		catch e
			@tool_error "GMT.jl: resolving the environment failed." exception=(e,)
		end
	end
	return nothing
end
