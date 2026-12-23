# :gui scenario for Geophysics > MB-System > "MBgrdviz" (deps/src/mbgrdviz/: MB-System's own mbgrdviz-qt, its maps
# libmbview's). Opens the REAL tool on a grid written to a GMT file, as `mbgrdviz -I grid` does: the grid is read with
# MBaux's mb_read_gmt_grd (the run-time MBaux beside MBIO) into a map of its own. Then quits and opens again.
#
# Needs MB-System's MBIO library (ENV["INTERACTIVEGMT_MBIO"], e.g. the take2 build's lib/mbio.dll, with mbaux beside
# it). Without it the item is skipped, visibly: CI has none. Opt in with INTERACTIVEGMT_TEST_GUI=1.

@testitem "mbgrdviz: MB-System's mbgrdviz-qt opens a grid in a map, quits and opens again" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	using InteractiveGMT.GMT
	mbio = get(ENV, "INTERACTIVEGMT_MBIO", "")
	if !isdefined(IG, :mbgrdviz) || !haskey(IG._LIB_FNS, :gmtvtk_mbgrdviz_open)
		@test_skip "the experimental mbgrdviz is not built into this library / package"
	elseif isempty(mbio) || !isfile(mbio)
		@test_skip "MB-System MBIO library (INTERACTIVEGMT_MBIO) not available"
	else
		pump(n=10) = for _ in 1:n; sleep(0.05); end
		x = collect(range(-124.51, -124.49, length=101))
		y = collect(range(40.83, 40.85, length=101))
		z = Float32[-600.0 - 2000.0 * (xi + 124.51) - 1000.0 * (yj - 40.83) for yj in y, xi in x]
		mktempdir() do d
			grd = joinpath(d, "mbgrdviz_test.grd")
			gmtwrite(grd, mat2grid(z, x=x, y=y))
			@test isfile(grd)
			@test IG.mbgrdviz(grd)
			pump(20)
			st = IG._mbgrdviz_state()
			@test st.open
			@test st.maps == 1
			@test IG._mbgrdviz_close()
			pump(20)
			@test !IG._mbgrdviz_state().open
			@test IG.mbgrdviz(grd)
			pump(20)
			st = IG._mbgrdviz_state()
			@test st.open && st.maps == 1
			IG._mbgrdviz_close()
			pump(20)
		end
	end
end
