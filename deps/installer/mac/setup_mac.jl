# setup_mac.jl -- run once by iGMT.app's iview_app.jl, with the app's own julia:
#
#   julia --startup-file=no setup_mac.jl <file to write when done>
#
# JULIA_DEPOT_PATH points at ~/Library/iGMT/depot (set by the launcher). A new install unpacks
# depot.tar.xz, beside this file, there: GMT.jl with its JLLs, the InteractiveGMT clone, the viewer
# library and its VTK/Qt. Nothing is downloaded, only GMT.jl and iGMT are compiled.
#
# make_dmg.jl runs this same script, without a depot.tar.xz, to make the depot that goes in there. That
# way, also taken when a newer iGMT.app brings another Julia to an installed iGMT, downloads what is
# missing: GMT.jl from the registry, the viewer library from the GitHub releases (deps/build.jl).
# The "==> " lines are the splash's captions: ASCII, short.

using Pkg, LibGit2

const DONE = abspath(ARGS[1])
const DEPOT = first(DEPOT_PATH)
const ROOT = joinpath(DEPOT, "dev", "InteractiveGMT")
const ARCHIVE = joinpath(@__DIR__, "depot.tar.xz")
const IGMT_URL = "https://github.com/GenericMappingTools/InteractiveGMT"

step(msg) = (println("\n==> ", msg); flush(stdout))

ENV["JULIA_PKG_PRECOMPILE_AUTO"] = "0"         # one precompile, at the end

# DONE is there when a newer iGMT.app brought another Julia: that depot is good, and stays. Without it
# an earlier setup was cut short, and the depot may be incomplete.
if isfile(ARCHIVE) && !isfile(DONE)
	step("First run: unpacking iGMT")
	Base.Filesystem.prepare_for_deletion(DEPOT)      # packages and artifacts are read-only folders
	rm(DEPOT; force=true, recursive=true)
	mkpath(DEPOT)
	# Through a pipe: given the file, macOS's tar copies its quarantine mark to all it unpacks, and
	# macOS then refuses to load the libraries.
	open(io -> write(io, open(ARCHIVE)), `/usr/bin/tar -xJf - -C $DEPOT`, "w")
else
	step("Downloading GMT")
	Pkg.add("GMT")

	step("Downloading iGMT")
	mkpath(dirname(ROOT))
	isdir(ROOT) || LibGit2.clone(IGMT_URL, ROOT)
	# A relative path: the depot is made in one place and used in another
	cd(() -> Pkg.develop(path=joinpath("..", "..", "dev", "InteractiveGMT")), mkpath(dirname(Base.active_project())))
	Pkg.build("InteractiveGMT"; verbose=true)
end

step("First run: compiling, several minutes")
Pkg.precompile()

step("First run: loading iGMT")
run(`$(Base.julia_cmd()) --startup-file=no -t auto -e "using InteractiveGMT; InteractiveGMT._DLL[] == C_NULL && error(\"the viewer library did not load\")"`)

write(DONE, string(VERSION))
println("\niGMT installed: ", ROOT)
