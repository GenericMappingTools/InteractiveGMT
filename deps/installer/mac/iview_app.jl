# iview_app.jl of iGMT.app (the macOS DMG, make_dmg.jl). The launcher (deps/src/launcher.c, bundle_load)
# starts this one, with the app's own julia and JULIA_DEPOT_PATH = ~/Library/iGMT/depot, instead of the
# package's. First run: it installs iGMT into that depot (setup_mac.jl), with the splash telling what is
# going on. Every run: it hands over to the package's own iview_app.jl.
#
# Nothing is ever written inside iGMT.app: that would break its signature. Check for Updates works on
# the clone in ~/Library/iGMT/depot/dev/InteractiveGMT.
# No space in that path on purpose ("Application Support" has one, and GMT does not like it).

module FirstRun

using FileWatching.Pidfile: trymkpidlock

const IGMT_HOME = joinpath(homedir(), "Library", "iGMT")
const ROOT      = joinpath(first(DEPOT_PATH), "dev", "InteractiveGMT")
const DONE      = joinpath(IGMT_HOME, "setup_ok.txt")    # the Julia version setup_mac.jl finished with
const LOG       = joinpath(IGMT_HOME, "setup.log")

installed() = isfile(DONE) && strip(read(DONE, String)) == string(VERSION) && isfile(joinpath(ROOT, "iview_app.jl"))

# The two files the launcher's splash polls (launcher.c: status_read, launch_failed). ASCII only.
status(txt::String) = write(joinpath(tempdir(), "igmt_status.txt"), txt)

function fail(txt::String)
	write(joinpath(tempdir(), "igmt_fail.flag"), string("LOG: ", LOG, "\n", txt))
	exit(1)
end

function clock(t0::Float64)
	s = round(Int, time() - t0)
	return string(div(s, 60), "m", lpad(rem(s, 60), 2, '0'), "s")
end

function setup()
	# Started from the mounted DMG, or from the random read-only folder macOS runs an app from until it
	# is moved: the app must sit in its final place.
	(startswith(Sys.BINDIR, "/Volumes/") || occursin("/AppTranslocation/", Sys.BINDIR)) &&
		fail("Drag iGMT to the Applications folder first, and start it from there.")
	mkpath(IGMT_HOME)
	lock = trymkpidlock(joinpath(IGMT_HOME, "setup.pid"); stale_age = 60)
	lock === false && fail("iGMT is still being installed. Its window opens by itself when that ends.")
	try
		t0 = time()
		julia = joinpath(Sys.BINDIR, "julia")
		script = joinpath(@__DIR__, "setup_mac.jl")
		ok = open(LOG, "w") do io
			p = run(pipeline(`$julia --startup-file=no --history-file=no $script $DONE`; stdin = devnull, stdout = io, stderr = io); wait = false)
			while process_running(p)
				steps = filter(startswith("==> "), readlines(LOG))
				status(string(isempty(steps) ? "Installing iGMT" : steps[end][5:end], "   (", clock(t0), ")"))
				sleep(2)
			end
			success(p)
		end
		ok || fail("The installation of iGMT failed. It needs an internet connection; start iGMT again to retry.\n\n" *
		           last(read(LOG, String), 1500))
	finally
		close(lock)
	end
end

installed() || setup()

end # module FirstRun

cd(FirstRun.ROOT)
include(joinpath(FirstRun.ROOT, "iview_app.jl"))
