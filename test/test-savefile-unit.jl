# Unit tests for savefile.jl writers that need no window.

# An image saved in a VTK format is the image ITSELF at full resolution, on its own pixel centres —
# never the viewer's screen texture (capped at kImageTexMax = 4096 px, 10_geometry.cpp, without
# georeference). 5000 px wide is over that cap, so a texture-sourced save would come out smaller.
@testitem "save: an image in VTK format is written at full resolution, georeferenced" tags=[:unit, :fast] begin
	IG = InteractiveGMT; GMT = IG.GMT
	if get(IG._LIB_FNS, :gmtvtk_write_vtk_image, C_NULL) == C_NULL
		@test_skip "viewer library not built"
	else
		nx, ny = 5000, 300
		A = zeros(UInt8, ny, nx, 3)
		A[:, 1:nx÷2, 1] .= 0xff;  A[:, nx÷2+1:end, 3] .= 0xff
		A[ny - 29:end, :, :] .= 0xff                        # white strip on the SOUTH 30 rows
		Img = GMT.mat2img(A; x = [0.0, 50.0], y = [0.0, 3.0])
		d = mktempdir()
		p = IG._save_image_vtk(Img, "vtk_legacy", joinpath(d, "rgb.vtk"))
		raw = read(p);  s = String(copy(raw[1:min(end, 1000)]))
		@test occursin("DIMENSIONS 5000 300 1", s)
		@test occursin("SPACING 0.01 0.01 1", s) && occursin("ORIGIN 0.005 0.005 0", s)
		off = last(findfirst("COLOR_SCALARS image 3\n", s))
		px(ix, iy) = Int.(raw[off + 3 * ((iy - 1) * nx + (ix - 1)) .+ (1:3)])   # iy from the south
		@test px(1, 1) == [255, 255, 255]                     # south strip
		@test px(2500, 100) == [255, 0, 0] && px(2501, 100) == [0, 0, 255]   # the edge, to the pixel
		@test px(10, 30) == [255, 255, 255] && px(10, 31) == [255, 0, 0]

		# a Bool mask: one byte per pixel, 0/1
		M = falses(ny, nx);  M[:, 1:100] .= true
		Mi = GMT.mat2img(collect(M); x = [0.0, 50.0], y = [0.0, 3.0])
		q = IG._save_image_vtk(Mi, "vtk_legacy", joinpath(d, "mask.vtk"))
		rq = read(q);  sq = String(copy(rq[1:min(end, 1000)]))
		k = findfirst(r"(COLOR_)?SCALARS image[^\n]*\n(LOOKUP_TABLE default\n)?", sq)
		@test k !== nothing && occursin("DIMENSIONS 5000 300 1", sq)
		o = last(k)
		@test filesize(q) - o - 1 == nx * ny                  # one byte per pixel (+ the writer's closing '\n')
		@test rq[o + 100] != rq[o + 101]                      # x = 100 | 101: true | false

		v = IG._save_image_vtk(Img, "vtk_vti", joinpath(d, "rgb.vti"))
		hv = String(read(v, 2000))
		@test occursin("WholeExtent=\"0 4999 0 299 0 0\"", hv) && occursin("Spacing=\"0.01 0.01 1\"", hv)
	end
end

# GMT keeps title / remark / command in fixed 80 / 160 / 320-byte header fields and GMT.jl fills them
# with repeat("\0", N - length(s)): a longer or non-ASCII string broke every GMT call on the object
# ("Illumination FAILED: can't repeat a string -41 times" on an NDVI grid). An object that enters a
# window (_remember_object!) or gets a command stamped (_grid_command!) must be GMT-safe.
@testitem "save: a window grid's header strings always fit GMT's fields" tags=[:unit, :fast] begin
	IG = InteractiveGMT; GMT = IG.GMT
	mk() = (G = GMT.mat2grid(Float32[1 2 3; 4 5 6; 7 8 9]; x = [0.0, 1, 2], y = [0.0, 1, 2]);
	        G.title = "NDVI — "^20;  G.remark = "r"^300;  G.command = "c ≤ "^100;  G)
	G = mk()
	@test_throws ArgumentError GMT.grdgradient(G; E = "s315/45")       # the defect, as GMT.jl meets it
	IG._remember_object!(Ptr{Cvoid}(UInt(1)), :grid, "ndvi", G)
	for (f, n) in ((:title, 80), (:remark, 160), (:command, 320))
		s = getproperty(G, f)
		@test isascii(s) && ncodeunits(s) <= n - 1
	end
	@test endswith(G.remark, "...") && startswith(G.title, "NDVI ? ")
	@test GMT.grdgradient(G; E = "s315/45") isa GMT.GMTgrid               # now GMT takes it
	H = IG._grid_command!(mk(), "x"^400)
	@test ncodeunits(H.command) == 319 && endswith(H.command, "...")
	delete!(IG._SCENE_OBJS, Ptr{Cvoid}(UInt(1)))
end

# Double-click on a raster's name in Scene Objects renames it; the host keeps every record of that
# object under its name, so all of them must follow or the renamed raster loses its data / bands.
@testitem "rename: a window object's records all follow its new name" tags=[:unit, :fast] begin
	IG = InteractiveGMT; GMT = IG.GMT
	h = Ptr{Cvoid}(UInt(7))
	G = GMT.mat2grid(Float32[1 2; 3 4]; x = [0.0, 1], y = [0.0, 1])
	IG._remember_object!(h, :grid, "old", G)
	IG._SRC_BANDS[(h, "old")] = ("f.tif", ["b1"])
	IG._BANDS_SHOWN[h] = [(:grid, "old")]
	try
		IG._rename_object!(h, "old", "new")
		@test any(e -> e[2] == "new" && e[3] === G, IG._SCENE_OBJS[h])
		@test !any(e -> e[2] == "old", IG._SCENE_OBJS[h])
		@test haskey(IG._SRC_BANDS, (h, "new")) && !haskey(IG._SRC_BANDS, (h, "old"))
		@test IG._BANDS_SHOWN[h] == [(:grid, "new")]
	finally
		delete!(IG._SCENE_OBJS, h);  delete!(IG._SRC_BANDS, (h, "new"));  delete!(IG._BANDS_SHOWN, h)
	end
end

# iGMT's own CPTs (data/cpt/*.cpt, e.g. "ndvi") are offered by name beside GMT's masters.
@testitem "cpt: an iGMT palette is found by name" tags=[:unit, :fast] begin
	IG = InteractiveGMT
	a = IG._cmap_arg("ndvi")
	@test a isa String && endswith(replace(a, "\\" => "/"), "data/cpt/ndvi.cpt")
	@test IG._cmap_arg(:jet) === :jet                                   # a GMT master passes through
	x, c, n = IG._cpt_nodes_range(0.0, 1.0, "ndvi")
	@test n > 0 && all(isfinite, c)
end
