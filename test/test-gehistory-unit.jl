# Tiles Tool provider "Google Earth history" (src/gehistory.jl): the quadtree path, node numbering,
# date packing and cipher, offline; and one live mosaic, tagged :net.

@testitem "gehistory: quadtree path, packet node numbering, dates, cipher" begin
	IG = InteractiveGMT
	# Faro at level 17: the path the live server answered for (verified 2026-12-10)
	L = 17
	p = IG._ge_path(IG._ge_rowcol(37.0194, L), IG._ge_rowcol(-7.9304, L), L)
	@test p == "031122020020211330"
	@test IG._ge_tile_of(p) == (IG._ge_rowcol(37.0194, L), IG._ge_rowcol(-7.9304, L), L)
	# digits: 0 SW, 1 SE, 2 NE, 3 NW of the parent
	@test IG._ge_path(0, 0, 1) == "00"
	@test IG._ge_path(0, 1, 1) == "01"
	@test IG._ge_path(1, 1, 1) == "02"
	@test IG._ge_path(1, 0, 1) == "03"
	# node numbers: the root packet top-down (0; 1..4; 5..20; 21..84), the others 85 per top child
	@test IG._ge_subindex("0") == 0
	@test IG._ge_subindex("01") == 2
	@test IG._ge_subindex("000") == 5
	@test IG._ge_subindex("0333") == 84
	@test IG._ge_subindex("03112") == 1 + 2 * 85
	@test IG._ge_subindex("031122") == 1 + 2 * 85 + 3
	# packed dates
	@test IG._ge_pack(2007, 6, 22) == 1027798            # 0xfaed6, the hex in its tile URL
	@test IG._ge_datestr(1027798) == "2007-06-22"
	@test IG._ge_datestr(545) == "current"
	# the cipher is its own inverse
	key = UInt8.(rand(0:255, 1016));  d = UInt8.(rand(0:255, 5000))
	@test IG._ge_xor!(IG._ge_xor!(copy(d), key), key) == d
	# date choice: latest on or before the date, else the oldest, 0 = newest; no dates -> default picture
	ds = [(date = IG._ge_pack(y, 1, 1), epoch = 1, prov = 9) for y in (2005, 2010, 2020)]
	n = (child = 0, img = 7, dates = ds)
	# "Latest" = Google's default picture only; a node without one has none (its ancestor stands in)
	@test IG._ge_pick(n, 0) == (date = 0, epoch = 7, prov = 0)
	@test IG._ge_pick((child = 0, img = 0, dates = ds), 0) === nothing
	@test IG._ge_pick(n, IG._ge_pack(2015, 6, 1)).date == IG._ge_pack(2010, 1, 1)
	@test IG._ge_pick(n, IG._ge_pack(2001, 1, 1)).date == IG._ge_pack(2005, 1, 1)
	@test IG._ge_pick((child = 0, img = 7, dates = typeof(ds)()), 0) == (date = 0, epoch = 7, prov = 0)
	@test IG._ge_pick((child = 0, img = 0, dates = typeof(ds)()), 0) === nothing
	@test IG._ge_req("GEHist:0") == 0
	@test IG._ge_req("GEHist:1027798") == 1027798
	@test IG._ge_req("Wayback:123") == -1
	# Google's block is reported as such, never as "no imagery"
	@test occursin("HTTP 403", sprint(showerror, IG._ge_refused()))
	@test occursin("automated queries", sprint(showerror, IG._ge_refused()))
end

@testitem "gehistory: a dated mosaic over Faro, live" tags=[:net] begin
	IG = InteractiveGMT
	W, E, S, N = -7.935, -7.930, 37.015, 37.018
	ds = IG._ge_dates(W, E, S, N, 18, "gmt")
	@test !isempty(ds)
	@test any(d -> IG._ge_datestr(d.date) == "2007-06-22", ds)
	I, used = IG._ge_mosaic(C_NULL, W, E, S, N, 18, IG._ge_pack(2007, 12, 31), "gmt")
	@test I isa IG.GMT.GMTimage
	@test isapprox(I.range[1], W; atol = 1e-4) && isapprox(I.range[2], E; atol = 1e-4)
	@test isapprox(I.range[3], S; atol = 1e-4) && isapprox(I.range[4], N; atol = 1e-4)
	@test collect(keys(used)) == [(IG._ge_pack(2007, 6, 22), 20)]   # every tile: Aerodata's 2007 picture
	@test maximum(I.image) > 0
end
