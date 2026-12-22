# setup_mac.jl -- run once by iGMT.app's iview_app.jl, with the app's own julia:
#
#   julia --startup-file=no setup_mac.jl <file to write when done>
#
# JULIA_DEPOT_PATH points at ~/Library/iGMT/depot (set by the launcher). Installs GMT.jl (registered,
# with its JLLs) and an InteractiveGMT clone there, the way iGMTinstall() does on any Mac: the viewer
# library and its VTK/Qt come from the GitHub releases (deps/build.jl). The "==> " lines are the
# splash's captions: ASCII, short.

using Pkg

const DONE = abspath(ARGS[1])
const ROOT = joinpath(first(DEPOT_PATH), "dev", "InteractiveGMT")
const IGMT_URL = "https://github.com/GenericMappingTools/InteractiveGMT"

step(msg) = (println("\n==> ", msg); flush(stdout))

ENV["JULIA_PKG_DEVDIR"] = dirname(ROOT)
ENV["JULIA_PKG_PRECOMPILE_AUTO"] = "0"         # one precompile, at the end

step("First run: downloading GMT")
Pkg.add("GMT")

step("First run: downloading iGMT")
# DONE is there when a newer iGMT.app brought another Julia: that clone is good, and stays. Without it
# an earlier setup was cut short, and its clone may be incomplete.
isfile(DONE) || rm(ROOT; force=true, recursive=true)
isdir(ROOT) ? Pkg.develop(path=ROOT) : Pkg.develop(url=IGMT_URL)
Pkg.build("InteractiveGMT"; verbose=true)

step("First run: compiling, several minutes")
Pkg.precompile()

step("First run: loading iGMT")
run(`$(Base.julia_cmd()) --startup-file=no -t auto -e "using InteractiveGMT; InteractiveGMT._DLL[] == C_NULL && error(\"the viewer library did not load\")"`)

write(DONE, string(VERSION))
println("\niGMT installed: ", ROOT)
