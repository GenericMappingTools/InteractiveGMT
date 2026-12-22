# Geophysics > GMTSAR > Sentinel-1 orbits (src/s1orbits.jl): the scene names, the choice of an orbit
# file from a month listing, the folder scan, the dialog's init/refresh/scan answers, and (tag :net)
# one live listing + download from ESA's archive.

@testitem "Sentinel-1 orbits: a scene's satellite and time span from its name" tags=[:unit, :s1orbits] begin
	IG = InteractiveGMT
	D = IG.GMT.Dates
	safe = "S1A_IW_SLC__1SDV_20240302T182502_20240302T182529_052789_06637E_8C3B.SAFE"
	for p in (joinpath("d", safe), joinpath("d", safe, "manifest.safe"), joinpath("d", safe) * "/")
		sc = IG._s1orb_scene(p)
		@test sc !== nothing
		@test (sc.sat, sc.name) == ("S1A", safe)
		@test sc.t0 == D.DateTime(2024, 3, 2, 18, 25, 2) && sc.t1 == D.DateTime(2024, 3, 2, 18, 25, 29)
	end
	sc = IG._s1orb_scene("S1C_IW_SLC__1SDV_20261120T061020_20261120T061047_005000_00A000_ABCD.zip")
	@test sc.sat == "S1C" && sc.t0 == D.DateTime(2026, 11, 20, 6, 10, 20)
	# A measurement file of GMTSAR's raw/ folder (lower case, '-' separated).
	sc = IG._s1orb_scene("raw/s1a-iw1-slc-vv-20240302t182503-20240302t182528-052789-06637e-004.tiff")
	@test sc.sat == "S1A" && sc.t0 == D.DateTime(2024, 3, 2, 18, 25, 3) && sc.t1 == D.DateTime(2024, 3, 2, 18, 25, 28)
	@test IG._s1orb_scene("foo.zip") === nothing
	@test IG._s1orb_scene("S2A_MSIL2A_20240302T110000_N0510_R094_T29SNC_20240302T150000.SAFE") === nothing
end

@testitem "Sentinel-1 orbits: the orbit file chosen from a month listing" tags=[:unit, :s1orbits] begin
	IG = InteractiveGMT
	D = IG.GMT.Dates
	t(s) = IG._s1orb_t(s)
	of(made, v0, v1, k = "POEORB") = IG.S1OrbFile("S1A_OPER_AUX_$(k)_OPOD_$(made)_V$(v0)_$(v1).EOF.zip", t(made), t(v0), t(v1))
	sc = IG._s1orb_scene("S1A_IW_SLC__1SDV_20240302T182502_20240302T182529_052789_06637E_8C3B.zip")
	feb = "$(IG._S1ORB_URL)/POEORB/S1A/2024/02/"
	mar = "$(IG._S1ORB_URL)/POEORB/S1A/2024/03/"
	good  = of("20240322T070745", "20240301T225942", "20240303T005942")     # the day around the scene
	early = of("20240321T070745", "20240229T225942", "20240302T005942")     # ends before the scene
	late  = of("20240323T070745", "20240302T225942", "20240304T005942")     # starts after it
	cache = Dict(feb => [early], mar => [late, good])
	u, f = IG._s1orb_find(sc, "POEORB", cache)
	@test f === good
	@test u == mar * good.name
	# A file reaching beyond the scene by less than the margin (50 min) is not taken.
	tight = of("20240322T070745", "20240302T180000", "20240302T190000")
	@test IG._s1orb_find(sc, "POEORB", Dict(feb => IG.S1OrbFile[], mar => [tight])) === nothing
	# Two that qualify: the one with more to spare on its shorter side; on a tie, the newer production.
	centred = of("20240322T000000", "20240302T060000", "20240303T060000")
	@test IG._s1orb_find(sc, "POEORB", Dict(feb => IG.S1OrbFile[], mar => [good, centred]))[2] === centred
	newer = of("20240401T000000", "20240301T225942", "20240303T005942")
	@test IG._s1orb_find(sc, "POEORB", Dict(feb => IG.S1OrbFile[], mar => [good, newer]))[2] === newer
	# A scene on the 1st: its orbit is filed under the PREVIOUS month (validity starts on the 28/29th).
	sc1 = IG._s1orb_scene("S1A_IW_SLC__1SDV_20240301T061000_20240301T061027_052770_066300_0000.zip")
	feb1 = of("20240320T070745", "20240229T225942", "20240302T005942")
	r = IG._s1orb_find(sc1, "POEORB", Dict(feb => [feb1], mar => [good]))
	@test r !== nothing && r[2] === feb1 && r[1] == feb * feb1.name
end

@testitem "Sentinel-1 orbits: the dialog's init, refresh and folder scan" tags=[:unit, :s1orbits] begin
	IG = InteractiveGMT
	ask(d) = (io = IOBuffer(); @test IG._rs_s1orbits(C_NULL, d, io); String(take!(io)))
	r = ask(Dict("tool" => "s1orbits", "what" => "init", "p_names" => ""))
	@test occursin("items:p_kind=Precise (POEORB), else restituted (RESORB)\tPrecise only (POEORB)\tRestituted only (RESORB)", r)
	@test occursin("set:p_kind=0", r)
	dir = mktempdir()
	safe = "S1A_IW_SLC__1SDV_20240302T182502_20240302T182529_052789_06637E_8C3B.SAFE"
	zip  = "S1A_IW_SLC__1SDV_20240314T182502_20240314T182529_052964_066999_1A2B.zip"
	names = join([joinpath(dir, safe, "manifest.safe"), joinpath(dir, zip), joinpath(dir, "foo.zip")], ';')
	r = ask(Dict("what" => "refresh", "p_names" => names, "p_outdir" => ""))
	@test occursin("set:p_log=S1A 2024-03-02 18:25:02   $(safe)\tS1A 2024-03-14 18:25:02   $(zip)\t(not a Sentinel-1 scene name)   foo.zip", r)
	@test occursin("set:p_outdir=$(dir)", r)                     # empty Save in = the first scene's folder
	@test occursin("status=2 scene(s), S1A, 2024-03-02 to 2024-03-14.", r)
	@test !occursin("set:p_outdir", ask(Dict("what" => "refresh", "p_names" => names, "p_outdir" => "x")))
	# Scan: products first; only when there are none, the measurement files of a raw/ folder.
	mkpath(joinpath(dir, safe));  touch(joinpath(dir, zip));  touch(joinpath(dir, "readme.txt"))
	touch(joinpath(dir, "s1a-iw1-slc-vv-20240302t182503-20240302t182528-052789-06637e-004.tiff"))
	@test sort(basename.(IG._s1orb_scan(dir))) == sort([safe, zip])
	raw = mktempdir()
	touch(joinpath(raw, "s1a-iw1-slc-vv-20240302t182503-20240302t182528-052789-06637e-004.tiff"))
	touch(joinpath(raw, "s1a-iw1-slc-vv-20240302t182503-20240302t182528-052789-06637e-004.xml"))
	touch(joinpath(raw, "notes.xml"))
	@test length(IG._s1orb_scan(raw)) == 2
	r = ask(Dict("what" => "scan", "p_scandir" => dir, "p_names" => joinpath(dir, zip), "p_outdir" => ""))
	m = match(r"items:p_names=([^\n]*)", r)
	@test m !== nothing && length(split(m[1], '\t')) == 2         # the zip already listed is not added twice
	@test occursin("set:p_outdir=$(dir)", r)
	e = try IG._rs_s1orbits(C_NULL, Dict("what" => "scan", "p_scandir" => mktempdir()), IOBuffer()); "" catch x; sprint(showerror, x) end
	@test occursin("No Sentinel-1 scene in", e)
	e = try IG._rs_s1orbits(C_NULL, Dict("what" => "download", "p_names" => "foo.zip"), IOBuffer()); "" catch x; sprint(showerror, x) end
	@test occursin("No Sentinel-1 scene in the list", e)
end

@testitem "Sentinel-1 orbits: a precise and a restituted orbit from ESA's archive (live)" tags=[:net, :s1orbits] begin
	IG = InteractiveGMT
	dir = mktempdir()
	cache = Dict{String,Vector{IG.S1OrbFile}}()
	sc = IG._s1orb_scene("S1A_IW_SLC__1SDV_20240302T182502_20240302T182529_052789_06637E_8C3B.zip")
	u, f = IG._s1orb_find(sc, "POEORB", cache)
	@test f.name == "S1A_OPER_AUX_POEORB_OPOD_20240322T070745_V20240301T225942_20240303T005942.EOF.zip"
	eof, isnew = IG._s1orb_fetch(u, f, dir)
	@test isnew && isfile(eof) && !isfile(eof * ".zip.part")
	@test occursin("<Earth_Explorer_File>", read(eof, String)[1:200])
	@test IG._s1orb_fetch(u, f, dir) == (eof, false)                # already there: not downloaded again
	@test IG._s1orb_find(sc, "RESORB", cache) !== nothing           # restituted ones exist for old scenes too
	# A month with nothing in it yet (the future) is an empty listing, not an error.
	fut = IG._s1orb_scene("S1A_IW_SLC__1SDV_20990302T182502_20990302T182529_052789_06637E_8C3B.zip")
	@test IG._s1orb_find(fut, "POEORB", cache) === nothing
end
