# :gui scenario for Tools > "Swath editor (mbedit)" (deps/src/mbedit/: MB-System's own mbedit-qt).
# Opens the REAL editor on a copy of MB-System's own test file, edits it through the same key
# macros a user types, quits, and reopens it from the edit save file: the engine, the MBIO glue
# (run-time loaded, MB-System 5.8), the ESF round trip and the window all on one path.
#
# Needs MB-System's MBIO library (mbio.dll on the PATH, or ENV["INTERACTIVEGMT_MBIO"])
# and the test swath file (MB-System's test/utilities/testdata/mb11, or
# ENV["INTERACTIVEGMT_MBEDIT_TESTFILE"]). Without either the item is skipped, visibly: CI has neither.
# Opt in with INTERACTIVEGMT_TEST_GUI=1 (or `Pkg.test(test_args=["gui"])`).

@testitem "mbedit: open a swath file, flag the view, quit, reopen from the edit save file" tags=[:gui] begin
	IG = InteractiveGMT
	Libdl = Base.Libc.Libdl
	src = get(ENV, "INTERACTIVEGMT_MBEDIT_TESTFILE",
	          raw"C:\progs_cygw\MB-System_take2\test\utilities\testdata\mb11\TN136HS.309.snipped.mb11")
	# The same places the editor looks, checked HERE first: with no library the editor would ask
	# for one in a modal dialog, and a test must never wait on a dialog.
	mbio = get(ENV, "INTERACTIVEGMT_MBIO", "")
	isempty(mbio) && (mbio = Libdl.find_library(["mbio", "libmbio"]))
	# EXPERIMENTAL: the editor is switched in and out (IGMT_WITH_MBEDIT in deps/CMakeLists.txt, the
	# include line in InteractiveGMT.jl); with either half off there is nothing to test.
	if !isdefined(IG, :mbedit) || !haskey(IG._LIB_FNS, :gmtvtk_mbedit_open)
		@test_skip "the experimental swath editor is not built into this library / package"
	elseif isempty(mbio) || !isfile(src)
		@test_skip "MB-System MBIO library or the mb11 test file not available"
	else
		pump() = for _ in 1:10; sleep(0.05); end
		mktempdir() do d
			f = joinpath(d, basename(src))
			cp(src, f)
			try
				# open: the file's 2 pings x 16 beams, nothing flagged
				@test mbedit(f; format=11, esf=false)
				pump()
				s = IG._mbedit_state()
				@test s.open && s.numfiles == 1 && s.currentfile == 0
				@test s.nbuffer == 2 && s.nplot == 2
				@test s.nflagged == 0 && s.nunflagged == 32
				# the canvas really was drawn (not left white)
				png = joinpath(d, "view.png")
				@test IG._mbedit_save_png(png) && filesize(png) > 2000

				# 'x' = Flag View (mbedit's key macro): every sounding on view flagged
				@test IG._mbedit_key('x')
				s = IG._mbedit_state()
				@test s.nflagged == 32 && s.nunflagged == 0
				# 'f' = Forward by "Pings to step"
				@test IG._mbedit_key('f')
				@test IG._mbedit_state().icurrent == 1

				# Quit saves: the edit save file and the mbprocess parameter file are written
				@test IG._mbedit_close()
				# the editor closes on the next event-loop turns; under the parallel run's load that is
				# more than a fixed half-second of sleeping, so wait for the state, not for the clock
				t0 = time()
				while IG._mbedit_state().open && time() - t0 < 20
					IG._pump_once(); sleep(0.05)
				end
				@test !IG._mbedit_state().open
				@test isfile(f * ".esf")
				@test isfile(f * ".par")

				# reopen applying the saved edits (mbedit -S): the flags are back
				@test mbedit(f; format=11, esf=true)
				pump()
				s = IG._mbedit_state()
				@test s.nflagged == 32 && s.nunflagged == 0
				# 'c' = Unflag View
				@test IG._mbedit_key('c')
				@test IG._mbedit_state().nflagged == 0

				# mbclean runs as a GMT module, on a scratch copy: what the mbclean program flags in
				# this file with these options (4 soundings), and Accept makes that edits of this file
				msg = IG._mbedit_mbclean("-X2"; accept=true)
				@test occursin("would flag 4", msg)
				@test IG._mbedit_state().nflagged == 4

				# a reference surface, read by GMT: the soundings are drawn as differences from it
				g = joinpath(d, "ref.grd")
				gmtwrite(g, mat2grid(fill(462f0, 11, 11); x=collect(-125:0.1:-124.0), y=collect(40.0:0.1:41.0)))
				@test IG._mbedit_reference(g)
				@test IG._mbedit_save_png(joinpath(d, "ref.png"))
			finally
				IG._mbedit_close()
				pump()
			end
		end
	end
end

# Parameter files of older Windows builds name the edit save file by a path the system resolves against the
# current folder. Whatever the .par says, the edits go beside the swath file, and nothing into the folder
# iGMT runs from.
@testitem "mbedit: a bad edit save path in the .par never sends the edits to the current folder" tags=[:gui] begin
	IG = InteractiveGMT
	src = get(ENV, "INTERACTIVEGMT_MBEDIT_TESTFILE",
	          raw"C:\progs_cygw\MB-System_take2\test\utilities\testdata\mb11\TN136HS.309.snipped.mb11")
	mbio = get(ENV, "INTERACTIVEGMT_MBIO", "")
	if !isdefined(IG, :mbedit) || !haskey(IG._LIB_FNS, :gmtvtk_mbedit_open)
		@test_skip "the experimental swath editor is not built into this library / package"
	elseif isempty(mbio) || !isfile(src)
		@test_skip "MB-System MBIO library (INTERACTIVEGMT_MBIO) or the mb11 test file not available"
	else
		name = basename(src)
		drive = first(splitdrive(pwd()))
		mktempdir() do top
			run_dir = mkpath(joinpath(top, "run"))            # the folder iGMT "runs from"
			for (k, bad) in enumerate((drive * name * ".esf", "/../" * name * ".esf",
			                           replace(joinpath(run_dir, name * ".esf"), '\\' => '/')))
				d = mkpath(joinpath(top, "a", "data$k"))
				f = joinpath(d, name)
				cp(src, f)
				write(f * ".par", "EXPLICIT\nFORMAT 11\nINFILE $name\nEDITSAVEMODE 1\nEDITSAVEFILE $bad\n")
				cd(run_dir) do
					@test mbedit(f; format=11, esf=false)
					for _ in 1:10; sleep(0.05); end
					@test IG._mbedit_key('x')
					@test IG._mbedit_close()
					t0 = time()
					while IG._mbedit_state().open && time() - t0 < 20
						IG._pump_once(); sleep(0.05)
					end
				end
				@test isfile(f * ".esf") && filesize(f * ".esf") > 1024
				@test IG._mbp_read_par(f * ".par")["EDITSAVEFILE"] == name * ".esf"
				@test isempty(readdir(run_dir))
			end
		end
	end
end
