# :gui scenario for Tools > "Sound velocity editor (mbvelocitytool)" (deps/src/mbvelocitytool/:
# MB-System's mbvelocitytool-qt). Opens the REAL tool on a copy of MB-System's own test file,
# edits the profile with the mouse the way a user does, raytraces, writes the mbprocess files, quits,
# and reopens the saved profile: the tool, the MBIO glue (the swath editor's run-time loader plus
# this tool's own entry points, MB-System 5.8), GMT's mblevitus and the window on one path.
# Then the profiles held in memory: in, edited, and back out with no file.
#
# Needs MB-System's MBIO library (mbio.dll on the PATH, or ENV["INTERACTIVEGMT_MBIO"])
# and the test swath file (MB-System's test/utilities/testdata/mb11, or
# ENV["INTERACTIVEGMT_MBEDIT_TESTFILE"]). Without either the item is skipped, visibly: CI has neither.
# Opt in with INTERACTIVEGMT_TEST_GUI=1 (or `Pkg.test(test_args=["gui"])`).

@testitem "mbvelocitytool: raytrace a swath file, edit the profile, save for mbprocess, reopen" tags=[:gui] begin
	IG = InteractiveGMT
	Libdl = Base.Libc.Libdl
	# a format WITH travel times: without them mbvelocitytool raises its "travel times estimated"
	# warning dialog, and a test must never wait on a dialog
	src = get(ENV, "INTERACTIVEGMT_MBVELOCITY_TESTFILE",
	          raw"C:\progs_cygw\MB-System_take2\test\utilities\testdata\mb58\0008_20111219_210356_METEOR_EM122.snipped.all")
	# ...and one whose travel times are all NaN (its records hold no surface sound speed)
	nansrc = raw"C:\progs_cygw\MB-System_take2\test\utilities\testdata\mb57\TN136HS.309.snipped.mb57"
	# The same places the tool looks, checked HERE first: with no library the tool would ask for
	# one in a modal dialog, and a test must never wait on a dialog.
	mbio = get(ENV, "INTERACTIVEGMT_MBIO", "")
	isempty(mbio) && (mbio = Libdl.find_library(["mbio", "libmbio"]))
	# EXPERIMENTAL: the tool is switched in and out (IGMT_WITH_MBVELOCITYTOOL in deps/CMakeLists.txt,
	# the include line in InteractiveGMT.jl); with either half off there is nothing to test.
	if !isdefined(IG, :mbvelocitytool) || !haskey(IG._LIB_FNS, :gmtvtk_mbvelocity_open)
		@test_skip "the experimental sound velocity tool is not built into this library / package"
	elseif isempty(mbio) || !isfile(src)
		@test_skip "MB-System MBIO library or the mb11 test file not available"
	else
		pump() = for _ in 1:10; sleep(0.05); end
		mktempdir() do d
			f = joinpath(d, basename(src))
			cp(src, f)
			try
				# open: the pings raytraced through the default editable profile (6 nodes)
				@test mbvelocitytool(f)
				pump()
				s = IG._mbvelocity_state()
				@test s.open && s.nbuffer > 0
				@test s.edit && s.nedit == 6
				@test s.nbeams > 0                      # residuals were computed
				@test s.ndisplay >= 1                   # the Levitus profile at the first fix (GMT's mblevitus)
				png = joinpath(d, "view.png")
				@test IG._mbvelocity_save_png(png) && filesize(png) > 2000

				# middle button inside the profile box: a node is added there
				x0, x1, y0, y1 = s.box
				cx, cy = (x0 + x1) ÷ 2, (y0 + y1) ÷ 2
				@test IG._mbvelocity_mouse(2, cx, cy)
				@test IG._mbvelocity_state().nedit == 7
				# find it: the node whose depth lies between its neighbours' at the box middle
				edited() = (D = mbvelocity_svp(); [(D[i, 1], D[i, 2]) for i in 1:size(D, 1)])
				nodes = edited()
				@test length(nodes) == 7 && issorted(first.(nodes))
				# left button drag 20 px to the right: that node is faster afterwards
				before = nodes
				@test IG._mbvelocity_mouse(1, cx, cy, cx + 20, cy)
				after = edited()
				moved = findall(i -> after[i] != before[i], 1:7)
				@test length(moved) == 1 && last(after[moved[1]]) > last(before[moved[1]])
				# right button on it: deleted again
				@test IG._mbvelocity_mouse(3, cx + 20, cy)
				@test IG._mbvelocity_state().nedit == 6

				@test IG._mbvelocity_reprocess()
				@test IG._mbvelocity_state().nbeams > 0

				# the files mbprocess reads
				@test IG._mbvelocity_save_swath_svp()
				@test isfile(f * ".svp")
				@test IG._mbvelocity_save_residuals()
				@test isfile(f * ".sbo") && isfile(f * ".sbao")
				@test isfile(f * ".par")
				par = read(f * ".par", String)
				@test occursin("SVPFILE", par) && occursin("STATICFILE", par)

				@test IG._mbvelocity_close()
				pump()
				@test !IG._mbvelocity_state().open

				# reopen with the saved profile as the editable one (mbvelocitytool -W)
				@test mbvelocitytool(; edit_svp=f * ".svp")
				pump()
				s = IG._mbvelocity_state()
				@test s.open && s.edit && s.nedit == 6

				# profiles in memory: an editable one, two to compare, no swath file needed
				@test IG._mbvelocity_close()
				pump()
				@test mbvelocity_svp() === nothing
				svp = [0.0 1520; 100 1505; 1000 1482; 4000 1525]
				ds = InteractiveGMT.GMT.mat2ds(svp .+ [0 5])
				@test mbvelocitytool(; edit_svp=svp, display_svp=[ds, f * ".svp"])
				pump()
				s = IG._mbvelocity_state()
				@test s.nedit == 4 && s.ndisplay == 2 && s.nbuffer == 0
				@test mbvelocity_svp()[:, 1:2] == svp
				@test IG._mbvelocity_mouse(2, (s.box[1] + s.box[2]) ÷ 2, (s.box[3] + s.box[4]) ÷ 2)
				@test size(mbvelocity_svp(), 1) == 5     # the edit comes back
				@test size(svp, 1) == 4                   # the caller's matrix was copied, not edited
				# a bad profile is refused before anything changes
				@test_throws ArgumentError mbvelocitytool(; edit_svp=reverse(svp; dims=1))
				@test_throws ArgumentError mbvelocitytool(; edit_svp=[0 NaN; 10 1500])
				@test_throws ArgumentError mbvelocitytool(; display_svp=[1, 2, 3])
				@test size(mbvelocity_svp(), 1) == 5
				# then a swath file: the profile from memory stays the editable one and is raytraced
				@test mbvelocitytool(f)
				s = IG._mbvelocity_state()
				@test s.nedit == 5 && s.nbeams > 0
				# NaN travel times: MBIO's ray tracer never returned from them with a profile like this one,
				# which has a velocity minimum. Those rays fail; the file still opens
				if isfile(nansrc)
					g = joinpath(d, basename(nansrc))
					cp(nansrc, g)
					@test mbvelocitytool(g)
					s = IG._mbvelocity_state()
					@test s.nbuffer > 0 && s.nbeams == 0
				end
			finally
				IG._mbvelocity_close()
				pump()
			end
		end
	end
end
