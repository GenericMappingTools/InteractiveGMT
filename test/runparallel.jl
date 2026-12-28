# runparallel.jl — the FULL suite (GUI tier included), split across several Julia processes.
#
#     julia test/runparallel.jl            (INTERACTIVEGMT_TEST_JOBS=n picks the shard count, default 6)
#
# Each shard is an ordinary `julia test/runtests.jl gui` run, restricted to a set of WHOLE test files
# (INTERACTIVEGMT_TEST_FILES) — never split inside a file, because some GUI items only behave with the
# rest of their file ahead of them. Files are dealt out by their duration in the previous run
# (longest first, each to the least loaded shard), read off the time stamps in test/last_run.log.
# Every shard writes its own run log (test/last_run_shard<k>.log) and runs in its own scratch
# directory, so GMT's gmt.history / gmt.conf never collide. It also draws into its own PostScript
# file: GMT.jl's classic-mode figure is ONE file per user in tempdir() (GMTjl_<user>.ps) unless
# JULIA_GMT_MULTIFILE is set, and six shards drawing into the same file read back each other's plots.
#
# The files that press the REAL mouse run ALONE, after the shards: another process raising a window
# while the OS cursor is held down would take the press. So does the fault demo, whose 'c' key reads
# the REAL cursor it has just placed over the model: a window another shard puts under that point
# took the pick and the focal point never moved (failed in the parallel run 2026-11-05, passed alone).
#
# Progress is printed as it happens ("[done/total] s<k> elapsed  item", plus every FAIL/ERROR line),
# and the merged result goes to test/last_run.log, ending in the same "FAILED ITEMS" / "NO FAILED
# ITEMS" verdict a single-process run writes. Exit code 1 when anything failed or a shard died.

const TESTDIR = @__DIR__
const SERIAL  = ["test-aquamoto-transport-gui.jl",          # real OS mouse input: run alone
                 "test-fault-demo.jl",                      # real OS cursor position
                 "test-splat-pick-gui.jl"]                  # the same
# Files that talk to outside servers, or size their work by the machine's free memory: run in their own
# chunk after the shards, in ONE process, so neither six processes' requests nor their memory can fail them.
const QUIET   = ["test-gmtplugin-unit.jl", "test-hls-unit.jl", "test-hydrology-gui.jl", "test-landsat-unit.jl",
                 "test-oceancolor-unit.jl", "test-remotes-gui.jl", "test-s2products-unit.jl",
                 "test-seisstations-gui.jl", "test-selfupdate-bundle-unit.jl", "test-swot-gui.jl",
                 "test-swot-unit.jl", "test-contours-unit.jl", "test-ttt-unit.jl", "test-ttt-gui.jl"]
const NJOBS   = max(1, parse(Int, strip(get(ENV, "INTERACTIVEGMT_TEST_JOBS", "6"))))
const T0      = time()

stamp(t) = (s = round(Int, t); string(s ÷ 60, "m", lpad(s % 60, 2, '0'), "s"))
secs(m)  = parse(Int, m[1]) * 60 + parse(Int, m[2])

# Per-file seconds from a run log: an item's start stamp to the next stamp (item or END) in the same
# process. A stamp that goes BACKWARDS is the next shard's log starting over, never a duration.
function file_times(path)
	d = Dict{String,Float64}()
	isfile(path) || return d
	file = ""; prev = nothing
	for ln in eachline(path)
		if (m = match(r"^── END (\d+)m(\d+)s", ln)) !== nothing
			t = secs(m)
			prev !== nothing && t >= prev[2] && (d[prev[1]] = get(d, prev[1], 0.0) + t - prev[2])
			prev = nothing
		elseif (m = match(r"^── (test-[^ ]+\.jl)", ln)) !== nothing
			file = m[1]
		elseif (m = match(r"^\[\d+/\d+\] (\d+)m(\d+)s", ln)) !== nothing
			t = secs(m)
			prev !== nothing && t >= prev[2] && (d[prev[1]] = get(d, prev[1], 0.0) + t - prev[2])
			prev = (file, t)
		end
	end
	return d
end

files = sort(filter(f -> startswith(f, "test-") && endswith(f, ".jl") && !occursin("pngquant", f), readdir(TESTDIR)))
times = file_times(joinpath(TESTDIR, "last_run.log"))
par   = filter(f -> !(f in SERIAL) && !(f in QUIET), files)
ser   = filter(f -> f in SERIAL, files)
qui   = filter(f -> f in QUIET, files)

# Longest first, each to the least loaded shard. A file with no recorded time counts 10 s.
shards = [String[] for _ in 1:min(NJOBS, length(par))]
load   = zeros(length(shards))
for f in sort(par, by = f -> -get(times, f, 10.0))
	k = argmin(load)
	push!(shards[k], f); load[k] += get(times, f, 10.0)
end

println("Parallel test run: ", length(shards), " shards + ", length(ser), " file(s) alone + ", length(qui),
        " network/memory file(s) in one chunk afterwards")
for (k, s) in enumerate(shards)
	println("  s", k, "  ~", stamp(load[k]), "  ", length(s), " files")
end
flush(stdout)

mutable struct Shard
	id::String
	files::Vector{String}
	log::String
	out::String
	proc::Any
	pos::Int          # bytes of the run log already read
	done::Int         # items started
	total::Int        # items this shard runs (0 until its first progress line)
end

function launch(id, fs)
	log = joinpath(TESTDIR, "last_run_shard$(id).log")
	out = joinpath(TESTDIR, "last_run_shard$(id).stdout.log")
	rm(log; force = true)
	env = copy(ENV)
	env["INTERACTIVEGMT_TEST_GUI"]   = "1"
	env["INTERACTIVEGMT_TEST_FILES"] = join(fs, ';')
	env["INTERACTIVEGMT_TEST_LOG"]   = log
	env["JULIA_GMT_MULTIFILE"]       = "1"     # GMTjl_<user>_<pid>.ps: this shard's own figure file
	# ...and its own GMT SESSION. GMT names a modern-mode session after the PARENT pid unless
	# GMT_SESSION_NAME says otherwise, and every shard has the same parent: this process. A modern figure
	# in one shard (gmtbegin, subplot, inset) creates ~/.gmt/sessions/gmt_session.<ppid>, and while it
	# exists EVERY shard's classic calls run in modern mode ("Option -O not allowed for modern GMT mode"):
	# an overlay drawn in that window fails. That was the nodescript "same pictures as a full run" flake
	# (shard 3 only, never reproducible alone). Read when GMT's session is created, so set it here.
	env["GMT_SESSION_NAME"]          = "igmt_shard$(id)_$(getpid())"
	cmd = setenv(`$(Base.julia_cmd()) $(joinpath(TESTDIR, "runtests.jl")) gui`, env; dir = mktempdir())
	p = run(pipeline(cmd; stdout = out, stderr = out); wait = false)
	return Shard(id, fs, log, out, p, 0, 0, 0)
end

# New lines of each shard's run log -> the terminal. Progress lines are renumbered over the whole run.
function pump(shards)
	for s in shards
		isfile(s.log) || continue
		open(s.log) do io
			seek(io, s.pos)
			while !eof(io)
				ln = readline(io; keep = true)
				endswith(ln, '\n') || break            # half-written line: read it whole next time
				s.pos = position(io)
				ln = chomp(ln)
				if (m = match(r"^\[(\d+)/(\d+)\] \S+  (.*)$", ln)) !== nothing
					s.done = parse(Int, m[1]); s.total = parse(Int, m[2])
					tot = all(x -> x.total > 0, shards) ? string(sum(x -> x.total, shards)) : "?"
					println("[", sum(x -> x.done, shards), "/", tot, "] s", s.id, " ", stamp(time() - T0), "  ", m[3])
				elseif startswith(ln, "!!! ") || startswith(ln, "Test Failed") || startswith(ln, "Error")
					println("s", s.id, " ", ln)
				end
			end
		end
	end
	flush(stdout)
end

function run_all(shards)
	while any(s -> process_running(s.proc), shards)
		pump(shards); sleep(1)
	end
	pump(shards)
end

running = [launch(string(k), s) for (k, s) in enumerate(shards)]
run_all(running)
if !isempty(ser)
	println("── alone: ", join(ser, ", ")); flush(stdout)
	alone = launch("A", ser)
	run_all([alone])
	push!(running, alone)
end
if !isempty(qui)
	println("── network/memory chunk: ", join(qui, ", ")); flush(stdout)
	quiet = launch("N", qui)
	run_all([quiet])
	push!(running, quiet)
end

# The merged log: each shard's own log in turn (its per-shard verdict line dropped), then ONE verdict.
failed = String[]
open(joinpath(TESTDIR, "last_run.log"), "w") do io
	println(io, "InteractiveGMT test run  ", Libc.strftime("%Y-%m-%d %H:%M:%S", T0), "  gui=true  PARALLEL ",
	        length(shards), " shards, wall ", stamp(time() - T0))
	for s in running
		println(io, "\n=== shard ", s.id, " (exit ", s.proc.exitcode, "): ", join(s.files, ", "))
		lines = isfile(s.log) ? readlines(s.log) : String[]
		infail = false
		for ln in lines
			if startswith(ln, "FAILED ITEMS")
				infail = true; continue
			elseif ln == "NO FAILED ITEMS"
				continue
			end
			if infail
				(m = match(r"^  (.*)$", ln)) !== nothing ? push!(failed, m[1]) : (infail = false; println(io, ln))
			else
				println(io, ln)
			end
		end
		# A shard that died before writing its verdict is a failure of everything it was given.
		if s.proc.exitcode != 0 && !any(l -> startswith(l, "FAILED ITEMS"), lines)
			push!(failed, "SHARD $(s.id) DIED (exit $(s.proc.exitcode)) — see $(basename(s.out))")
		end
	end
	if isempty(failed)
		println(io, "\nNO FAILED ITEMS")
	else
		println(io, "\nFAILED ITEMS (", length(failed), "):")
		foreach(f -> println(io, "  ", f), failed)
	end
end

println("\nWall time ", stamp(time() - T0), ", ", sum(s -> s.done, running), " items.")
if isempty(failed)
	println("NO FAILED ITEMS")
else
	println("FAILED ITEMS (", length(failed), "):")
	foreach(f -> println("  ", f), failed)
end
exit(isempty(failed) ? 0 : 1)
