# Scenario regression tests: open REAL Qt+VTK windows through the built gmtvtk.dll, drive the
# add-paths that keep breaking each other (empty launcher, grid promote, basemap on empty vs
# populated window, file drop, PNG output) and assert the scene state with gmtvtk_scene_state.
# These need a display (or QT_QPA_PLATFORM=offscreen) + the built DLL, so they are tagged :gui and
# only run when INTERACTIVEGMT_TEST_GUI=1. Each test closes its window in a finally block.

@testitem "empty launcher: no surface, no coordinate grid" tags=[:gui] begin
	IG = InteractiveGMT
	e = iview()
	try
		IG._pump_once()
		st = IG._scene_state(e.h)
		@test st["alive"] == 1
		@test st["has_surface"] == 0      # bare launcher, only a hidden placeholder
		@test st["emptyStart"] == 1
		@test st["axes"] == 0             # no coordinate grid yet
		@test st["n_extras"] == 0
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "view_grid: full framed window with coordinate grid" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	try
		IG._pump_once()
		st = IG._scene_state(f.h)
		@test st["has_surface"] == 1
		@test st["emptyStart"] == 0
		@test st["axes"] == 1             # coordinate grid present
		@test st["imageOnly"] == 0
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# THE regression this whole episode was about: a basemap tile dropped on an EMPTY launcher must come
# up as an ExtraObj IMAGE (so it carries the properties menu) AND keep the coordinate grid, the
# coordinate readout (referenced CRS) and a centred flat-2-D view.
@testitem "basemap on empty launcher: ExtraObj image + coords + flat-2D" tags=[:gui, :basemap] begin
	IG = InteractiveGMT
	if !isfile(IG._etopo4_path())
		@test_skip "data/etopo4.jpg not present"
	else
		e = iview()
		try
			s = "-180/180/-90/90/0/global"
			GC.@preserve s IG._on_basemap(e.h, Base.unsafe_convert(Cstring, s))
			IG._pump_once()
			st = IG._scene_state(e.h)
			@test st["has_surface"] == 1                 # blank flat base promoted -> framed
			@test st["axes"] == 1                        # coordinate grid present (the regression)
			@test st["imageOnly"] == 1
			@test st["flat2d"] == 1                      # centred top-down map
			@test st["crs"] == 1                         # referenced -> coord readout + Geography menu
			@test st["n_extras"] == 1
			@test st["extras"][1][1] == "image"          # the tile is an ExtraObj image (properties menu)
			@test occursin("Base image", st["extras"][1][2])
			@test st["x0"] ≈ -180 && st["x1"] ≈ 180
			@test st["y0"] ≈ -90  && st["y1"] ≈ 90
		finally
			ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
		end
	end
end

@testitem "basemap on populated window: added on top, snaps to flat-2D" tags=[:gui, :basemap] begin
	IG = InteractiveGMT; GMT = IG.GMT
	if !isfile(IG._etopo4_path())
		@test_skip "data/etopo4.jpg not present"
	else
		G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[-10.0, 10.0], y=[-10.0, 10.0])
		f = viz(G)
		try
			before = IG._scene_state(f.h)
			s = "-180/180/-90/90/0/global"
			GC.@preserve s IG._on_basemap(f.h, Base.unsafe_convert(Cstring, s))
			IG._pump_once()
			st = IG._scene_state(f.h)
			@test st["has_surface"] == 1
			@test st["n_extras"] == before["n_extras"] + 1
			@test st["extras"][end][1] == "image"
			@test st["flat2d"] == 1                      # a basemap grows the frame -> snaps to the top-down flat-2D map
		finally
			ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
		end
	end
end

@testitem "drop a grid onto a launcher promotes it in place" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	path = joinpath(tempdir(), "interactivegmt_drop_$(getpid()).nc")
	GMT.gmtwrite(path, G)
	e = iview()
	try
		GC.@preserve path IG._on_drop(e.h, Base.unsafe_convert(Cstring, path))
		IG._pump_once()
		st = IG._scene_state(e.h)
		@test st["has_surface"] == 1      # the launcher was promoted, not a new window
		@test st["emptyStart"] == 0
		@test st["axes"] == 1
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
		# The drop path's netCDF subdataset probe (_netcdf_subdatasets, drop.jl) runs GMT.gdalinfo on
		# every .nc/.grd it sees — and GDAL's dataset cache keeps the file handle open afterward with
		# no Julia-visible reference to release (confirmed live: a bare `GMT.gdalinfo(path)` alone, no
		# window/drop involved, leaves the SAME file EBUSY to unlink; GC.gc(), a sleep, and GMT.jl's
		# own session teardown all failed to clear it). Windows enforces the lock strictly (no
		# delete-while-open); a few short retries is the standard, safe way to ride out a transient
		# GDAL/OS file lock without reaching into GDAL's global driver-manager cache from a test.
		for _ in 1:20
			try
				rm(path; force=true)
				break
			catch e2
				e2 isa Base.IOError || rethrow()
				sleep(0.1)
			end
		end
	end
end

# The Vertical-elastic-deformation fault plane: a fault + the dialog's plane build must create the
# buried 3-D dipping plane (hidden in flat-2D, shown in 3-D) AND a "<fault> — plane" Scene Objects
# handle row. This is the regression for the "no 3-D plane / no handle" episode.
@testitem "fault plane: buried 3-D plane + Scene Objects handle" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[100*sin(ix/3)+50*cos(iy/4) for iy in 0:40, ix in 0:40]; x=[0.0, 40.0], y=[0.0, 40.0])
	f = viz(G)
	try
		IG._pump_once()
		ccall(_test_fn(:gmtvtk_fault_add_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble),
		      f.h, 5.0, 8.0, 35.0, 30.0)
		out = zeros(Cdouble, 6)
		ex = ccall(_test_fn(:gmtvtk_fault_plane_test), Cint,
		           (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cint, Ptr{Cdouble}), f.h, 20.0, 30.0, 50.0, 0, out)
		@test ex == 1              # 3-D plane actor exists
		@test out[2] == 4          # quad: 4 corners
		@test out[4] > out[5]      # top above bottom (dips down)
		@test out[6] == 1          # gray surface patch visible

		# view_grid opens flat-2D -> 3-D plane hidden; switching to 3-D reveals it.
		@test out[3] == 0          # hidden in flat-2D
		ccall(_test_fn(:gmtvtk_set_flat2d_test), Cvoid, (Ptr{Cvoid}, Cint), f.h, 0)
		IG._pump_once()
		ccall(_test_fn(:gmtvtk_fault_plane_test), Cint,
		      (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cint, Ptr{Cdouble}), f.h, 20.0, 30.0, 50.0, 0, out)
		@test out[3] == 1          # visible in 3-D

		rows = unsafe_string(ccall(_test_fn(:gmtvtk_objrows_test), Cstring, (Ptr{Cvoid},), f.h))
		@test occursin("plane", rows)   # the "<fault> — plane" handle row exists

		# THE bug: the plane was a dialog-time preview, wiped when the dialog closed. Drive the REAL
		# dialog lifecycle and assert the plane + handle SURVIVE the close.
		@test ccall(_test_fn(:gmtvtk_fault_open_dialog_test), Cint, (Ptr{Cvoid},), f.h) == 1
		IG._pump_once()
		ccall(_test_fn(:gmtvtk_fault_plane_test), Cint,
		      (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cint, Ptr{Cdouble}), f.h, 20.0, 30.0, 50.0, 0, out)
		ccall(_test_fn(:gmtvtk_fault_close_dialog_test), Cvoid, (Ptr{Cvoid},), f.h)
		IG._pump_once()
		@test ccall(_test_fn(:gmtvtk_fault_plane_test), Cint,
		            (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cint, Ptr{Cdouble}), f.h, 20.0, 30.0, 50.0, 0, out) == 1
		@test occursin("plane", unsafe_string(ccall(_test_fn(:gmtvtk_objrows_test), Cstring, (Ptr{Cvoid},), f.h)))
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# A symbol layer that asked for spheres (a seismicity catalog) must draw CIRCLES on a flat-2-D map —
# a sphere is a 3-D body and a top-down map has no third dimension to show it in — and must honour its
# PER-POINT sizes in BOTH pipelines. Both halves were broken: the layer stayed a sphere in 2-D, and the
# GPU-instanced sphere mapper ignored the size factors, drawing every event at the layer's base size.
@testitem "symbol layer: sphere -> circle in flat-2D, per-point sizes in both" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)                      # view_grid opens flat-2D
	try
		IG._pump_once()
		IG._add_symbols!(f.h, [2.0, 4.0, 6.0], [2.0, 4.0, 6.0]; z=[-1.0, -2.0, -3.0],
		                symbol=:sphere, size=[4.0, 8.0, 12.0], fill=:red, name="Seismicity")
		IG._pump_once()
		out = zeros(Cdouble, 5)
		@test ccall(_test_fn(:gmtvtk_symbol_layer_test), Cint,
		            (Ptr{Cvoid}, Cint, Ptr{Cdouble}), f.h, 0, out) == 1
		@test out[2] == 1                 # wantSolid: it asked for spheres …
		@test out[1] == 0                 # … but on a flat-2-D map it draws the flat counterpart
		@test out[3] == 1                 # and it scales by the per-point factors
		@test out[4] == 3                 # 3 points

		# … and on a flat map it draws OVER the raster: a marker seen straight down must show
		# whatever its depth (the depth-cleared overlay layer).
		toplayer(i) = ccall(_test_fn(:gmtvtk_symbol_toplayer_test), Cint, (Ptr{Cvoid}, Cint), f.h, i)
		@test toplayer(0) == 1

		ccall(_test_fn(:gmtvtk_set_flat2d_test), Cvoid, (Ptr{Cvoid}, Cint), f.h, 0)   # tilt to 3-D
		IG._pump_once()
		ccall(_test_fn(:gmtvtk_symbol_layer_test), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}), f.h, 0, out)
		@test out[1] == 1                 # real spheres again …
		@test out[3] == 1                 # … still scaled per point (the vtkGlyph3DMapper bug)
		# THE 3-D rule: a buried hypocentre is a real body — it goes back to the MAIN renderer and
		# loses the depth test to the surface above it. Left on the overlay layer (the kind switch
		# used not to restack) the events were drawn straight THROUGH the grid.
		@test toplayer(0) == 0

		ccall(_test_fn(:gmtvtk_set_flat2d_test), Cvoid, (Ptr{Cvoid}, Cint), f.h, 1)   # and back
		IG._pump_once()
		ccall(_test_fn(:gmtvtk_symbol_layer_test), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}), f.h, 0, out)
		@test out[1] == 0 && out[3] == 1
		@test toplayer(0) == 1

		# A layer that asked for a FLAT glyph is left alone by the mode switch.
		IG._add_symbols!(f.h, [1.0], [1.0]; symbol=:triangle, size=6.0, name="Flat")
		IG._pump_once()
		ccall(_test_fn(:gmtvtk_symbol_layer_test), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}), f.h, 1, out)
		@test out[1] == 0 && out[2] == 0 && out[3] == 0
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# Hover asks "is the terrain BETWEEN the camera and this event", never "is this event below the
# ground". The two differ the moment the camera is not looking straight down, and answering the
# second one killed the tooltip for every event with a real depth: only depth-0 events (which sit
# ABOVE the surface) ever answered. Depth by itself must never disable hover.
# A DRAW TOOL NEVER REFUSES A CLICK (user's order, 2026-12-09): every click is a vertex. Found on an
# HLS NDVI cube shown flat: only clicks where NDVI < 0 were accepted. Clicks on the grid, beside it, and
# on a layer added in another CRS's numbers, for Polyline, Polygon and Line: one vertex per click.
@testitem "draw tools: every click is a vertex, on the surface or off it" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[0.05 + 0.8 * ((ix * 7 + iy * 3) % 10) / 10 for iy in 0:40, ix in 0:40]; x=[0.0, 40.0], y=[0.0, 40.0])
	f = viz(G)
	try
		for _ in 1:5; IG._pump_once(); end
		ccall(_test_fn(:gmtvtk_scene_adopt_test), Cint, (Ptr{Cvoid},), f.h)
		IG._unshade_grid!(f.h, "")                                # the flat 2-D image look HLS layers are born in
		for _ in 1:5; IG._pump_once(); end
		ccall(_test_fn(:gmtvtk_scene_adopt_test), Cint, (Ptr{Cvoid},), f.h)
		pts = Float64[5, 5, 0.6,  20, 30, 0.6,  35, 10, 0.6,  -10, 20, 0.0,  50, 50, 0.0]   # last two: off the grid
		sh = zeros(Cdouble, 5); o = zeros(Cdouble, 3)
		for (k, tool) in enumerate(("Polyline", "Polygon"))
			n = ccall(_test_fn(:gmtvtk_draw_tool_test), Cint, (Ptr{Cvoid}, Cstring, Ptr{Cdouble}, Cint), f.h, tool, pts, 5)
			@test n == k
			@test ccall(_test_fn(:gmtvtk_poly_shape_test), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}), f.h, k - 1, sh) == 1
			@test sh[1] >= 5                                      # 5 clicks -> 5 vertices (a polygon closes its ring)
			ccall(_test_fn(:gmtvtk_poly_vertex_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), f.h, k - 1, 1, o)
			@test isapprox(o[1], 20.0; atol = 1.0) && isapprox(o[2], 30.0; atol = 1.0)   # where clicked
		end
		n = ccall(_test_fn(:gmtvtk_draw_tool_test), Cint, (Ptr{Cvoid}, Cstring, Ptr{Cdouble}, Cint), f.h, "Line", pts[10:15], 2)
		@test n == 3                                              # a line whose both ends are off the grid
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "draw tools: the Arrow entry draws a thin arrow that edits like a line" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:20, ix in 0:20]; x=[0.0, 20.0], y=[0.0, 20.0])
	f = viz(G)
	try
		IG._pump_once()
		ccall(_test_fn(:gmtvtk_scene_adopt_test), Cint, (Ptr{Cvoid},), f.h)   # the test dll must see it alive
		pts = [4.0, 5.0, 9.0, 14.0, 11.0, 25.0]                  # on the surface: z = x + y
		n = ccall(_test_fn(:gmtvtk_draw_tool_test), Cint, (Ptr{Cvoid}, Cstring, Ptr{Cdouble}, Cint), f.h, "Arrow", pts, 2)
		@test n == 1                                             # the tool exists and made ONE drawn shape
		IG._pump_once()
		sh = zeros(Cdouble, 5)
		@test ccall(_test_fn(:gmtvtk_poly_shape_test), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}), f.h, 0, sh) == 1
		@test sh[1] == 2 && sh[3] == 1                           # a two-vertex line flagged as an arrow…
		@test sh[2] == 1                                         # …one shaft…
		@test sh[5] >= 1                                         # …and a filled head (a triangle), shown
		@test 11.4 <= sh[4] <= 4 * 124.1                         # THE arrow's head: (3*max(2.5, width)+4)*HiDPI px
		# GMT vector attributes: two filled heads (+b +e); an open head is pen strokes, no fill (+eA)
		style(spec) = (ccall(_test_fn(:gmtvtk_arrow_style_test), Cint, (Ptr{Cvoid}, Cint, Cstring), f.h, 0, spec);
		               ccall(_test_fn(:gmtvtk_poly_shape_test), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}), f.h, 0, sh); copy(sh))
		s2 = style("b=1;e=1");  @test s2[5] >= 2 && s2[2] == 1
		s3 = style("b=0;e=2");  @test s3[5] == 0 && s3[2] >= 2
		s4 = style("e=1;len=30"); @test s4[4] > sh[4] - 1e-9 && s4[5] >= 1
		style("e=1;len=0")                                       # back to the default for what follows
		# leaving the viewer: THE text (session, script) carries the attributes, and the script draws a
		# GMT vector with them (not the line the arrow is drawn on)
		st = IG._map_arrow_style(f.h, 1, "arrow 1")
		@test length(split(st)) == 19
		@test occursin("arrow 1\t" * st, IG._serialize_arrow_styles(f.h))
		steps, _ = IG._script_emit(f.h)
		av = filter(s -> occursin("drawn arrow", s.comment), steps)
		@test length(av) == 1 && any(kv -> kv[1] === :S && occursin("+e", kv[2]) && endswith(kv[2], "+s"), av[1].kw)
		# double-click on it: vertex editing, as a line gets
		e2 = zeros(Cint, 2)
		ccall(_test_fn(:gmtvtk_dblclick_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Ptr{Cint}), f.h, 9.0, 8.0, 17.0, e2)
		@test e2[1] == 0                                         # polyEdit = this shape
		# its properties: line ones, and no data table
		# a wrong answer prints what the hook saw (every menu shown, and which condition was false when it gave up)
		function menuclick(item, want)
			r = ccall(_test_fn(:gmtvtk_line_menu_click_test), Cint, (Ptr{Cvoid}, Cstring, Cstring), f.h, "arrow 1", item)
			if r != want
				b = zeros(UInt8, 1 << 14)
				ccall(_test_fn(:gmtvtk_line_menu_trace_test), Cint, (Ptr{UInt8}, Cint), b, length(b))
				println("LINE MENU TRACE for \"$(item)\" (got $(r), wanted $(want)):\n", unsafe_string(pointer(b)))
			end
			return r
		end
		@test menuclick("Copy to Clipboard", 1) == 1
		@test menuclick("Show data table…", 0) == 0
		x = Ref{Cint}(0); y = Ref{Cint}(0)
		@test ccall(_test_fn(:gmtvtk_objrow_screen_test), Cint, (Ptr{Cvoid}, Cstring, Ref{Cint}, Ref{Cint}),
		            f.h, "arrow 1", x, y) == 1                   # listed in Scene Objects
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "draw tools: X,Y feathers are THE arrow, with its GMT vector attributes" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	IG._XY_CURRENT[] = C_NULL      # a window of its own: an earlier item's plot may be parked (owned), still alive
	t = collect(0.0:0.5:6.0)
	f = IG.feather(t, [cos.(t) sin.(t)]; lc=:black)
	try
		IG._pump_once()
		k = findfirst(s -> s[3] == "sticks", f.series) - 1
		kb = findfirst(s -> s[3] == "baseline", f.series) - 1
		set(i, spec) = ccall(_test_fn(:gmtvtk_xyplot_arrow_style_test), Cint, (Ptr{Cvoid}, Cint, Cstring), f.h, i, spec)
		@test set(k, "b=5;e=2;shape=1") == 1                     # the sticks are an arrow series: styled
		@test set(kb, "e=2") == 0                                # the baseline is a line, not an arrow
		IG._pump_once()
		# the window's state (session, Plot with GMT.jl) carries the series' attributes ...
		@test occursin(r"\narrow=5 2 0 ", IG._xy_session_state(f.h))
		# ... and the script draws its vectors with them: a circle at the tail, an open head at the tip
		steps, _ = IG._xy_script_emit(f.h)
		sym = [kv[2] for s in steps for kv in s.kw if kv[1] === :symbol && occursin("+s", string(kv[2]))]
		@test !isempty(sym) && occursin("+bc", sym[1]) && occursin("+eA", sym[1]) && occursin("+h1.0", sym[1])
		@test isalive(f)
	finally
		close(f)
	end
end

@testitem "hover: a buried hypocentre still answers; the terrain only hides its pixels" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	# REAL RELIEF, and depths of the same order as it — the same fixture rule the pixel test below
	# spells out. A flat z=0 grid has NO Z span, so the camera that has to frame a symbol 100 km down
	# zooms until the whole 20x20 footprint is a handful of pixels, and every event projects on top of
	# every other: the picker (nearest symbol within its own size in px) then answers with whichever
	# one is marginally closer. That is not the law failing, it is a fixture with no scale — it passed
	# on a big desktop window and returned "OUTSIDE" for the buried event on CI's Xvfb screen.
	G = GMT.mat2grid(Float32[500 + 300*sin(ix/3.0) for iy in 0:20, ix in 0:20]; x=[0.0, 20.0], y=[0.0, 20.0])
	f = viz(G)
	buf = Vector{UInt8}(undef, 1024)
	hover(x, y, z) = (n = ccall(_test_fn(:gmtvtk_symbol_hover_test), Cint,
	                            (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Ptr{UInt8}, Cint),
	                            f.h, x, y, z, buf, length(buf));
	                  n <= 0 ? "" : String(buf[1:n]))
	flat2d(on) = (ccall(_test_fn(:gmtvtk_set_flat2d_test), Cvoid, (Ptr{Cvoid}, Cint), f.h, on);
	              IG._pump_once())
	try
		IG._pump_once()
		# under the ground · above it · deep but OUTSIDE the grid, so nothing is in the way
		IG._add_symbols!(f.h, [10.0, 5.0, 30.0], [5.0, 15.0, 10.0];
		                z=[-500.0, 2000.0, -500.0], symbol=:sphere, size=40.0,
		                fill=(1.0, 0.0, 1.0), name="evts", info=["BURIED", "ABOVE", "OUTSIDE"])
		IG._pump_once()
		@test hover(10.0, 5.0, -500.0) == "BURIED"         # flat map: depth is not in play at all

		flat2d(0)                                           # tilt into 3-D
		# PICKING IS NOT RENDERING (10_geometry.cpp, above pickSymbolAt). Every one of these still
		# answers: burial is a fact about the ground, visibility a fact about the camera, and a
		# tooltip is information, not paint. Two gates that made buried events go silent were
		# deliberately removed — they left a 3-D view where only events shallow enough to stick out
		# above the ground could be interrogated at all — and the source says in as many words not to
		# add a third. What the terrain DOES hide is the pixels, and that law has its own test below
		# ("a surface hides what is buried under it"), asserted on the framebuffer.
		@test hover(10.0, 5.0, -500.0)  == "BURIED"        # under the ground, and still interrogable
		@test hover(5.0, 15.0, 2000.0)  == "ABOVE"
		@test hover(30.0, 10.0, -500.0) == "OUTSIDE"

		# What DOES change between the two views is where the layer is parked: in 3-D it sits in the
		# main renderer so the real depth test can hide it, and in flat-2-D it is promoted to the
		# depth-cleared overlay layer so a map marker shows whatever its depth.
		toplayer() = ccall(_test_fn(:gmtvtk_symbol_toplayer_test), Cint, (Ptr{Cvoid}, Cint), f.h, Cint(0))
		@test toplayer() == 0
		flat2d(1)
		@test toplayer() == 1
		@test hover(10.0, 5.0, -500.0) == "BURIED"
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# THE LAW, asserted on the RENDERED PIXELS, not on the scene graph: in 3-D, anything below a surface
# is not visible through that surface. Every earlier test of this checked a proxy — which glyph the
# layer drew, which renderer held it — and a proxy is exactly what let "events drawn through the
# grid" ship twice. This one reads the framebuffer: a magenta sphere 100 km under an opaque grid must
# contribute ZERO pixels. The two other legs stop it passing for the wrong reason: the same sphere
# IS counted in the flat-2-D map view (a marker shows whatever its depth), and a symbol ABOVE the
# surface IS counted in the very same 3-D view (so "0" can never mean "symbols never render here").
@testitem "3-D: a surface hides what is buried under it (pixels, not proxies)" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	# REAL RELIEF, and depths of the same order as it. A flat z=0 grid has no Z span at all, so a
	# symbol at ±100 km lands far outside the picture and counts 0 pixels for the wrong reason —
	# "off-frame" would read exactly like "occluded". The buried one also sits well INSIDE the
	# footprint (not near the front edge): a surface has no skirt, so from a low oblique angle you
	# genuinely can see under its edge, and that is not a bug. The two symbols are at different
	# (x,y) — on one spot the later-drawn covers the other and this would measure paint order.
	G = GMT.mat2grid(Float32[500 + 300*sin(ix/3.0) for iy in 0:20, ix in 0:20]; x=[0.0, 20.0], y=[0.0, 20.0])
	f = viz(G)
	px(r, g, b) = ccall(_test_fn(:gmtvtk_pixel_count_test), Cint,
	                    (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble), f.h, r, g, b, 0.25)
	flat2d(on) = (ccall(_test_fn(:gmtvtk_set_flat2d_test), Cvoid, (Ptr{Cvoid}, Cint), f.h, on);
	              IG._pump_once())
	try
		IG._pump_once()
		magenta0 = px(1.0, 0.0, 1.0)
		yellow0  = px(1.0, 1.0, 0.0)              # baselines: whatever the grid itself paints

		# A hypocentre UNDER the surface, well inside the grid's footprint.
		IG._add_symbols!(f.h, [10.0], [14.0]; z=[-500.0], symbol=:sphere, size=30.0,
		                fill=(1.0, 0.0, 1.0), name="Deep")
		IG._pump_once()
		@test px(1.0, 0.0, 1.0) > magenta0 + 100   # flat-2-D map: the marker shows

		flat2d(0)                                  # tilt into 3-D
		@test px(1.0, 0.0, 1.0) == magenta0        # …and the surface above it hides it completely

		# Same view, same layer kind, a symbol ABOVE the surface: still drawn. Without this leg a
		# regression that stopped drawing symbols in 3-D altogether would pass the test above.
		IG._add_symbols!(f.h, [6.0], [6.0]; z=[2500.0], symbol=:sphere, size=30.0,
		                fill=(1.0, 1.0, 0.0), name="High")
		IG._pump_once()
		@test px(1.0, 1.0, 0.0) > yellow0 + 100

		flat2d(1)                                  # back to the map: depth stops mattering again
		@test px(1.0, 0.0, 1.0) > magenta0 + 100
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# "Show data table" shows THE DATA — a catalog's own lon/lat/depth/magnitude/date, handed over by
# whoever plotted it. Never a graphical property: how big a circle is drawn is a fact about the
# picture, not about the earthquake, and has no business in a data table.
@testitem "symbol layer data table carries the catalog, not graphics" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	buf = Vector{UInt8}(undef, 4096)
	table(h, i) = (n = ccall(_test_fn(:gmtvtk_symbol_table_test), Cint,
	                         (Ptr{Cvoid}, Cint, Ptr{UInt8}, Cint), h, i, buf, length(buf));
	               n <= 0 ? "" : String(buf[1:n]))
	try
		IG._pump_once()
		IG._add_symbols!(f.h, [2.0, 4.0], [3.0, 5.0]; symbol=:sphere, size=[6.0, 12.0], name="Cat",
		                datanames=["Lon", "Lat", "Mag"],
		                datarows=[["2.0", "3.0", "5.1"], ["4.0", "5.0", "6.2"]])
		IG._pump_once()
		t = split(table(f.h, 0), ';')
		@test t[1] == "3" && t[2] == "2"          # 3 columns, one row per point
		@test t[3] == "Lon,Lat,Mag"               # the catalog's own columns …
		@test t[4] == "2.0,3.0,5.1"
		@test !occursin("Size", t[3])             # … and nothing about how it is drawn

		# A layer with no data of its own carries no table (the viewer then shows its coordinates).
		IG._add_symbols!(f.h, [1.0], [1.0]; symbol=:circle, size=6.0, name="Plain")
		IG._pump_once()
		@test startswith(table(f.h, 1), "0;0;")
		# A table that does not align 1:1 with the points is refused, never shown half-filled.
		IG._add_symbols!(f.h, [1.0, 2.0], [1.0, 2.0]; symbol=:circle, size=6.0, name="Bad",
		                datanames=["A"], datarows=[["1"]])
		IG._pump_once()
		@test startswith(table(f.h, 2), "0;0;")
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# A depth-bearing overlay (a seismicity catalog) may grow the Z FRAME of a GRID — that is what puts
# its hypocentres inside the axes cube. It may NOT grow the frame of an IMAGE window: an image has no
# Z, and the blank scaffold plane such a window carries has a synthetic 0..1 Z that is not data.
# Stretching that to -600 km rebuilt the window's bounds hundreds of km tall and everything in the
# main renderer fell outside the camera's clipping range — a blank canvas with the axes still drawn
# and every row still checked in Scene Objects ("the second plot deletes the basemap and shows no
# circles"). One rule: no grid on display -> nothing to grow.
@testitem "Z frame grows for a grid, never for an image window" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	ax = zeros(Cdouble, 7)
	frame(h) = (ccall(_test_fn(:gmtvtk_active_axes_test), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), h, ax); copy(ax))
	G = GMT.mat2grid(Float32[100*sin(ix/3) for iy in 0:20, ix in 0:20]; x=[-10.0, 10.0], y=[-10.0, 10.0])
	f = viz(G)
	try
		IG._pump_once()
		before = frame(f.h)
		@test before[1] == 1                           # the grid's own set owns the display
		ccall(IG._fn(:gmtvtk_grow_z_frame_h), Cvoid, (Ptr{Cvoid}, Cdouble, Cdouble), f.h, -600000.0, 0.0)
		IG._pump_once()
		after = frame(f.h)
		@test after[6] < before[6]                     # a grid's Z frame DOES follow the catalog down
		@test after[2] == before[2] && after[3] == before[3]   # …and X/Y are never touched by an overlay
		@test after[4] == before[4] && after[5] == before[5]
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
	if !isfile(IG._etopo4_path())
		@test_skip "data/etopo4.jpg not present"
	else
		e = iview()
		try
			s = "-110/-55/-5/33/0/region"
			GC.@preserve s IG._on_basemap(e.h, Base.unsafe_convert(Cstring, s))
			IG._pump_once()
			before = frame(e.h)
			ccall(IG._fn(:gmtvtk_grow_z_frame_h), Cvoid, (Ptr{Cvoid}, Cdouble, Cdouble), e.h, -600000.0, 0.0)
			IG._pump_once()
			@test frame(e.h) == before                  # an image window's frame is untouched, Z included
			@test IG._scene_state(e.h)["extravis0"] == 1   # …and the picture is still on screen
		finally
			ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
		end
	end
end

# Output correctness: a rendered window saves a real, non-empty PNG (valid 8-byte signature).
@testitem "save_png writes a valid PNG" tags=[:gui, :output] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	path = joinpath(tempdir(), "interactivegmt_png_$(getpid()).png")
	try
		IG._pump_once()
		isfile(path) && rm(path; force=true)
		@test save_png(path) == true
		IG._pump_once()
		@test isfile(path)
		@test filesize(path) > 0
		sig = open(io -> read(io, 8), path, "r")
		@test sig == UInt8[0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A]
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
		rm(path; force=true)
	end
end

# Per-grid colorbar isolation: recolouring ONE grid's Color Bar must change ONLY that grid's colours,
# never another grid's (the regression the per-grid lut refactor is meant to guarantee).
@testitem "colorbar recolour is isolated per grid" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G1 = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	G2 = GMT.mat2grid(Float32[2(ix + iy) for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G1)                                  # base relief grid = tag -1
	try
		@test IG._add_grid_to_scene(f.h, G2, "g2")     # first dropped grid = tag 1
		IG._pump_once()
		st = IG._scene_state(f.h)
		@test st["n_extras"] == 1

		z = 9.0
		base0  = IG._grid_rgb_at(f.h, -1, z)           # base relief, tag -1
		extra0 = IG._grid_rgb_at(f.h,  1, z)           # dropped grid, tag 1
		@test base0  !== nothing
		@test extra0 !== nothing

		# Recolour ONLY the dropped grid (tag 1) to a clearly different map.
		IG._recolor_grid(f, "gray", G2.range[5], G2.range[6], 1)
		IG._pump_once()
		base1  = IG._grid_rgb_at(f.h, -1, z)
		extra1 = IG._grid_rgb_at(f.h,  1, z)
		@test base1  == base0        # base grid untouched
		@test extra1 != extra0       # tagged grid changed

		# Recolour ONLY the base grid (tag -1); the dropped grid must stay as just set.
		IG._recolor_grid(f, "jet", G1.range[5], G1.range[6], -1)
		IG._pump_once()
		@test IG._grid_rgb_at(f.h, -1, z) != base1   # base changed
		@test IG._grid_rgb_at(f.h,  1, z) == extra1  # tagged grid untouched
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# Fault trace = a 2-point OPEN line flagged isFault. The Scene Objects icon logic (50_scene.cpp) is
# `pg.isFault ? IC_Line` — ALWAYS the LINE icon, never the polygon icon. Lock the flags that drive it.
@testitem "fault trace is isFault + open (drives the LINE icon)" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	try
		@test ccall(_test_fn(:gmtvtk_fault_add_test), Cint,
			(Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble), f.h, 2.0, 2.0, 7.0, 7.0) == 1
		IG._pump_once()
		buf = zeros(UInt8, 4096)
		n = ccall(IG._fn(:gmtvtk_scene_state), Cint, (Ptr{Cvoid}, Ptr{UInt8}, Cint), f.h, buf, length(buf))
		st = String(buf[1:n])
		poly0 = only(filter(kv -> startswith(kv, "poly0="), split(st, ';')))
		flags = split(split(poly0, ':')[1], '=')[2]      # "isFault,closed,nestKind"
		@test flags == "1,0,0"                            # isFault=1 (LINE icon), open, not a nest rect
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "Plot with GMT.jl: an unchecked fault trace is not in the script" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	try
		xy = [2.0, 2.0, 7.0, 7.0]                          # the door Load Session rebuilds a fault through
		@test ccall(IG._fn(:gmtvtk_add_fault_geom_h), Cint,
			(Ptr{Cvoid}, Ptr{Cdouble}, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cint),
			f.h, xy, Cint(2), 1.0, 90.0, 45.0, 30.0, 2.0, 0.5, Cint(0)) == 1
		IG._pump_once()
		txt = IG.gmtscript(f)
		m = match(r"# ── (.+?)  \(fault trace\)", txt)
		@test m !== nothing                                # checked: the trace is in the figure
		name = String(m.captures[1])
		# the user's click on the fault's own Scene Objects checkbox
		@test ccall(_test_fn(:gmtvtk_objrow_click_test), Cint, (Ptr{Cvoid}, Cstring), f.h, name) == 0
		IG._pump_once()
		@test !occursin("(fault trace)", IG.gmtscript(f))  # unchecked: not on screen, not in the script
		@test ccall(_test_fn(:gmtvtk_objrow_click_test), Cint, (Ptr{Cvoid}, Cstring), f.h, name) == 1
		IG._pump_once()
		@test occursin("(fault trace)", IG.gmtscript(f))
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "Plot with GMT.jl: every visible element plotted, no hidden one" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	click(path) = ccall(_test_fn(:gmtvtk_objrow_click_test), Cint, (Ptr{Cvoid}, Cstring), f.h, path)
	tree() = unsafe_string(ccall(_test_fn(:gmtvtk_objtree_checks_test), Cstring, (Ptr{Cvoid},), f.h))
	try
		@test ccall(IG._fn(:gmtvtk_add_text_h), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cstring, Cdouble, Cdouble, Cdouble, Cint),
			f.h, 4.0, 4.0, "BlaBla", 0.0, 0.0, 0.0, Cint(14)) == 1
		@test ccall(IG._fn(:gmtvtk_add_ruler_h), Cint, (Ptr{Cvoid}, Ptr{Cdouble}, Cint),
			f.h, [1.0, 1.0, 0.0, 6.0, 2.0, 0.0], Cint(2)) == 1
		@test ccall(IG._fn(:gmtvtk_add_nested_rect), Cint, (Ptr{Cvoid}, Ptr{Cdouble}, Cint, Cdouble, Cdouble, Cint, Cstring),
			f.h, [2.0, 2.0, 5.0, 2.0, 5.0, 5.0, 2.0, 5.0], Cint(4), 0.5, 0.5, Cint(0), "Nest A") >= 0
		IG.curtain!(f, [1.0 8.0; 8.0 1.0]; image=GMT.mat2img(rand(UInt8, 20, 30, 3); x=[0.0, 1.0], y=[0.0, 1.0]),
		                zrange=(0.0, 18.0))
		IG._pump_once()
		t = tree()
		txt = IG.gmtscript(f)
		@test occursin("BlaBla", txt) || occursin("text labels", txt)   # visible label: plotted
		@test occursin("(ruler track)", txt)                            # visible ruler: plotted
		@test occursin("(nested grid rectangle)", txt)                  # visible nest: plotted
		@test occursin("curtain ", txt)                                 # visible curtain: plotted
		@test !occursin(r"frame\s*=\s*:none", txt)
		# uncheck each, the user's click on its own row
		rows = split(t, '\n')
		lab(k) = (i = findfirst(l -> occursin(k, l), rows); i === nothing ? "" : strip(rows[i][5:end]))
		@test click(lab("Text")) == 0
		@test click(lab("Ruler")) == 0
		@test click(lab("Nest A")) == 0
		@test click("Surface/Axes") == 0
		@test click("Curtain 1") == 0
		IG._pump_once()
		txt = IG.gmtscript(f)
		@test !occursin("curtain ", txt)
		@test !occursin("text labels", txt)
		@test !occursin("(ruler track)", txt)
		@test !occursin("(nested grid rectangle)", txt)
		@test occursin(r"frame\s*=\s*:none", txt)                     # Axes unchecked: no frame
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# ---- coverage for the previously-untested scene elements -----------------------------------------

@testitem "add! puts a line overlay on the window" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	try
		add!(f, [1.0 1.0; 5.0 5.0; 8.0 2.0]; mode=:lines)
		IG._pump_once()
		st = IG._scene_state(f.h)
		@test st["n_overlays"] == 1
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "curtain! hangs a vertical curtain" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	if !isfile(IG._etopo4_logo())
		@test_skip "data/etopo4_logo.jpg not present"
	else
		G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
		f = viz(G)
		try
			curtain!(f, [0.0 0.0; 9.0 9.0]; image=IG._etopo4_logo(), zrange=(-100.0, 0.0))
			IG._pump_once()
			st = IG._scene_state(f.h)
			@test st["n_curtains"] == 1
		finally
			ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
		end
	end
end

@testitem "view_grid with a drape image carries a drape actor" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	if !isfile(IG._etopo4_path())
		@test_skip "data/etopo4.jpg not present"
	else
		G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[-10.0, 10.0], y=[-10.0, 10.0])
		# _crop_etopo4 hands back the crop AND the extent its pixels really cover (the request is
		# rounded and clamped to the image): georeference it with THAT, never with what was asked for.
		I, W, E, S, N = IG._crop_etopo4(-10.0, 10.0, -10.0, 10.0)
		I.range = [W, E, S, N, 0.0, 255.0]
		f = viz(G; drape=I)
		try
			IG._pump_once()
			st = IG._scene_state(f.h)
			@test st["has_surface"] == 1
			@test st["drape"] == 1
		finally
			# gmtvtk_close is async: pump so this window is really gone before the next test item runs,
			# instead of leaving its destruction (and the host callbacks it fires) to land in the middle
			# of an unrelated one — the same ordering hazard the X,Y items below guard against.
			ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
			IG._pump_once()
		end
	end
end

@testitem "view_fv shows a solid/mesh surface" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	sq(x0, y0, z) = [x0 y0 z; x0+1 y0 z; x0+1 y0+1 z; x0 y0+1 z; x0 y0 z]
	fv = poly2fv([GMT.mat2ds(sq(0, 0, 0.0)), GMT.mat2ds(sq(2, 0, 1.0))])
	f = viz(fv)
	try
		IG._pump_once()
		st = IG._scene_state(f.h)
		@test st["alive"] == 1
		@test st["has_surface"] == 1
		@test st["imageOnly"] == 0
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "a point cloud opens; empty selection is nothing; empty selection is nothing" tags=[:gui] begin
	IG = InteractiveGMT
	A = Float64[(j == 1 ? mod(i, 7) : j == 2 ? mod(2i, 5) : i / 3) for i in 1:60, j in 1:3]
	f = IG._view_points(A)
	try
		IG._pump_once()
		st = IG._scene_state(f.h)
		@test st["alive"] == 1
		@test st["has_surface"] == 1       # the cloud actor counts as the surface
		@test size(selection(f), 1) == 0    # nothing picked yet -- selection() always returns a Matrix (points.jl docstring)
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "show_table fills the Data Viewer rows" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	try
		show_table(f, [1.0 2.0; 3.0 4.0; 5.0 6.0])
		IG._pump_once()
		st = IG._scene_state(f.h)
		@test st["n_table"] == 3
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# ---- X,Y plot tool (the standalone 2-D plotter) --------------------------------------------------

@testitem "xyplot opens, adds series, analysis grows it, saves a PNG" tags=[:gui, :xyplot] begin
	IG = InteractiveGMT
	IG._XY_CURRENT[] = C_NULL      # a window of its own: an earlier item's plot may be parked (owned), still alive
	t = collect(range(0, 2π; length=128))
	p = plot(t, sin.(t); legend="sin", title="xy test", xlabel="x", ylabel="y")
	path = joinpath(tempdir(), "interactivegmt_xy_$(getpid()).png")
	try
		IG._pump_once()
		@test isalive(p)
		@test length(p.series) == 1
		plot!(p, t, cos.(t); legend="cos")
		@test length(p.series) == 2
		# a same-domain analysis op (compute + add, the path the Analysis menu drives)
		nx, ny, _ = IG._xy_compute("remove_mean", p.series[1][1], p.series[1][2])
		plot!(p, nx, ny; legend="sin − mean")
		@test length(p.series) == 3
		xtime!(p, :date); xtime!(p, :linear)          # mode switch must not throw / crash
		logscale!(p; y=true); logscale!(p; y=false)   # log toggle must not throw / crash
		IG._pump_once()
		isfile(path) && rm(path; force=true)
		@test save_png(path) == true
		IG._pump_once()
		@test isfile(path) && filesize(path) > 0
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
		rm(path; force=true)
	end
end

@testitem "X,Y curve marker: click places it, drag slides it, double-click removes it" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	t = collect(range(0, 2π; length=200))
	IG._XY_CURRENT[] = C_NULL   # the previous item's window close is async and unpumped -- don't reuse it
	p = plot(t, sin.(t); legend="sin")
	mark(x, y, g) = (o = fill(NaN, 3); r = ccall(GmtvtkTest._test_fn(:gmtvtk_xyplot_mark_test), Cint,
	                 (Ptr{Cvoid}, Cdouble, Cdouble, Cint, Ptr{Cdouble}), p.h, x, y, g, o); (r, o))
	try
		IG._pump_once()
		r, o = mark(1.0, sin(1.0), 0)                       # click ON the curve
		@test r == 0
		@test isapprox(o[1], 1.0; atol=0.05) && isapprox(o[2], sin(o[1]); atol=0.01)
		@test o[3] == 1                                     # and it is DRAWN (label box on screen)
		r, o = mark(4.0, sin(4.0), 2)                       # drag it along the curve
		@test r == 0
		@test isapprox(o[1], 4.0; atol=0.05) && isapprox(o[2], sin(o[1]); atol=0.01)
		r, o = mark(o[1], o[2], 1)                          # double-click ON the marker
		@test r == -1 && isnan(o[1]) && o[3] == 0
		r, o = mark(2.0, sin(2.0), 1)                       # double-click on the curve places it
		@test r == 0 && isapprox(o[1], 2.0; atol=0.05)
		r, o = mark(2.0, 3.0, 0)                            # a click OFF any curve leaves it alone
		@test r == 0 && isapprox(o[1], 2.0; atol=0.05)
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
	end
end

@testitem "X,Y curve marker: a profile opened in the X,Y tool shares the panel's marker" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	q = nothing
	pmark(x) = ccall(GmtvtkTest._test_fn(:gmtvtk_profile_marker_test), Cdouble, (Ptr{Cvoid}, Cdouble), f.h, x)
	xmark(x, y, g) = (o = fill(NaN, 3); r = ccall(GmtvtkTest._test_fn(:gmtvtk_xyplot_mark_test), Cint,
	                  (Ptr{Cvoid}, Cdouble, Cdouble, Cint, Ptr{Cdouble}), q.h, x, y, g, o); (r, o))
	try
		x = collect(0.0:0.5:10.0); y = sin.(x)
		ccall(IG._fn(:gmtvtk_show_profile_xy), Cint,
			(Ptr{Cvoid}, Ptr{Float64}, Ptr{Float64}, Cint, Cstring, Cstring, Cstring, Cint),
			f.h, x, y, length(x), "", "Distance", "Elevation", 0)
		IG._pump_once()
		@test pmark(3.0) == 3.0                             # a marker on the panel BEFORE the window opens
		global q = profile_to_xyplot(f)
		IG._pump_once()
		r, o = xmark(0.0, 0.0, -1)                          # …is already in the new window, at the same x
		@test r == 0 && isapprox(o[1], 3.0; atol=1e-6) && o[3] == 1
		pmark(5.0)                                          # the panel moves it -> the window follows
		r, o = xmark(0.0, 0.0, -1)
		@test isapprox(o[1], 5.0; atol=1e-6)
		r, o = xmark(7.0, sin(7.0), 2)                      # dragged in the window -> the panel follows
		@test isapprox(o[1], 7.0; atol=0.1)
		@test isapprox(pmark(NaN), o[1]; atol=1e-9)
		r, o = xmark(o[1], o[2], 1)                         # double-click it away in the window
		@test r == -1 && isnan(pmark(NaN))                  # -> gone from the panel too
	finally
		q === nothing || ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), q.h)
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "X,Y curve marker: a drawn line's Extract profile shows the marker on that line" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	GmtvtkTest._register_console_eval_test(true)            # the menu item runs Julia through the test dll
	# Cartesian beyond doubt (a 0..9 square would be guessed lon/lat and measured in km): z = (x-K)+(y-K).
	K = 1000.0
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[K, K + 9], y=[K, K + 9])
	f = viz(G)
	IG._XY_CURRENT[] = C_NULL                               # a fresh X,Y window, not a page on an old one
	q = C_NULL
	xmark(x, y, g) = (o = fill(NaN, 3); r = ccall(GmtvtkTest._test_fn(:gmtvtk_xyplot_mark_test), Cint,
	                  (Ptr{Cvoid}, Cdouble, Cdouble, Cint, Ptr{Cdouble}), q, x, y, g, o); (r, o))
	dot() = (o = fill(NaN, 3); r = ccall(GmtvtkTest._test_fn(:gmtvtk_xyplot_linedot_test), Cint,
	         (Ptr{Cvoid}, Ptr{Cdouble}), q, o); (r, o))
	try
		IG._pump_once()
		# A polyline (1,1) -> (8,1) -> (8,8), drawn at the grid's own z, then its menu's "Extract profile…"
		# clicked as the user clicks it.
		v = Float64[K + 1, K + 1, 2,  K + 8, K + 1, 9,  K + 8, K + 8, 16]
		ccall(GmtvtkTest._test_fn(:gmtvtk_poly_edit_add_test), Cint, (Ptr{Cvoid}, Ptr{Float64}, Cint, Cint), f.h, v, 3, 0)
		@test ccall(GmtvtkTest._test_fn(:gmtvtk_line_menu_click_test), Cint, (Ptr{Cvoid}, Cstring, Cstring),
		            f.h, "test poly", "Extract profile…") == 1
		IG._pump_once()
		global q = IG._XY_CURRENT[]                         # global: the helpers above read this binding
		@test q != C_NULL
		r, o = dot()
		@test r == 0                                        # linked, no marker yet -> no dot
		r, o = xmark(3.0, 5.0, 1)                           # double-click the curve at distance 3
		@test r == 0
		r, d = dot()
		@test r == 1                                        # the dot is on screen…
		@test isapprox(d[1], K + 1 + o[1]; atol=0.05) && isapprox(d[2], K + 1; atol=1e-6)   # …ON the line, at that distance
		@test isapprox(d[3], (d[1] - K) + (d[2] - K); atol=0.05)   # …at the line's own z
		r, o = xmark(10.0, 12.0, 2)                         # dragged onto the second leg -> the dot follows
		r, d = dot()
		@test r == 1 && isapprox(d[1], K + 8; atol=1e-6) && isapprox(d[2], K + 1 + (o[1] - 7); atol=0.05)
		r, o = xmark(o[1], o[2], 1)                         # double-click it away -> the dot goes
		@test r == -1
		@test dot()[1] == 0
	finally
		q == C_NULL || ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), q)
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "iview routes a 2-col table to the X,Y tool; 3-col stays a cloud" tags=[:gui, :xyplot] begin
	IG = InteractiveGMT; GMT = IG.GMT
	# "X,Y tool: one window, new page" (xyplot.jl _XY_CURRENT) is deliberate: a live X,Y window means
	# the NEXT xyplot() call adds a page to it rather than opening a fresh one. A sibling test item's
	# window may still be closing (gmtvtk_xyplot_close is async, same as gmtvtk_close) and so still
	# reads as alive here -- force a genuinely FRESH window for this test regardless of ordering/timing.
	IG._XY_CURRENT[] = C_NULL
	D2 = GMT.mat2ds([0.0 0.0; 1.0 1.0; 2.0 0.5; 3.0 2.0; 4.0 1.5])      # plain x,y table
	p = iview(D2)                                   # auto-route -> X,Y tool
	try
		@test p isa QtXYPlot
		@test isalive(p)
		@test length(p.series) == 1
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
	end

	ii = collect(1:30)
	D3 = GMT.mat2ds(hcat(Float64.(mod.(ii, 7)), Float64.(mod.(2 .* ii, 5)), Float64.(ii) ./ 3))  # x y z -> cloud
	q = iview(D3)                                   # default 3-col -> 3-D cloud (unchanged behaviour)
	try
		@test q isa QtPoints
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), q.h)
	end

	IG._XY_CURRENT[] = C_NULL   # p's window close (line 394) is async and unpumped -- same reuse risk as above
	r = iview(D3; xy=true, multicol=true)           # force the X,Y tool: cols 2,3 become two series (multicol, as GMT.jl)
	try
		@test r isa QtXYPlot
		@test length(r.series) == 2
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), r.h)
	end
end

@testitem "Spector-Grant fit recovers depth on a live spectrum" tags=[:gui, :xyplot] begin
	IG = InteractiveGMT
	h = 500.0
	k = collect(0.0002:0.0002:0.02)
	P = 1000.0 .* exp.(-4π * h .* k)                 # synthetic mag power spectrum, depth 500 m
	p = plot(k, P; legend="PSD")
	try
		IG._pump_once()
		# the C fit the interactive drag tool uses, over the whole band, unit 1/m
		d = ccall(IG._fn(:gmtvtk_xyplot_specgrant), Cdouble,
			(Ptr{Cvoid}, Cint, Cdouble, Cdouble, Cdouble), p.h, Cint(0), 0.0, 1.0, 1.0)
		@test isapprox(d, 500.0; rtol=1e-3)
		# bad series -> NaN
		@test isnan(ccall(IG._fn(:gmtvtk_xyplot_specgrant), Cdouble,
			(Ptr{Cvoid}, Cint, Cdouble, Cdouble, Cdouble), p.h, Cint(9), 0.0, 1.0, 1.0))
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
	end
end

@testitem "the toolbar's X,Y plot button opens a mirror-registered blank window" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; tf = GmtvtkTest._test_fn
	IG._XY_CURRENT[] = C_NULL
	f = viz(IG.GMT.peaks())
	h = C_NULL
	try
		IG._pump_once()
		# it left the Tools menu: the button before the Info flyout is the only door
		buf = Vector{UInt8}(undef, 1 << 16)
		ccall(tf(:gmtvtk_menu_dump_test), Cint, (Ptr{Cvoid}, Ptr{UInt8}, Cint), f.h, buf, length(buf))
		@test !occursin("X,Y plot", unsafe_string(pointer(buf)))
		@test ccall(tf(:gmtvtk_menu_trigger_test), Cint, (Ptr{Cvoid}, Cstring), f.h, "X,Y plot") == 1
		IG._pump_once()
		h = IG._XY_CURRENT[]
		@test h != C_NULL
		p = get(IG._FIGREG, h, nothing)
		@test p isa QtXYPlot                              # the new-window callback registered a mirror
		@test isalive(p)
		@test length(p.series) == 0                       # blank
	finally
		h == C_NULL || ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), h)
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "clear! empties an X,Y plot" tags=[:gui, :xyplot] begin
	IG = InteractiveGMT
	t = collect(range(0, 1; length=32))
	p = plot(t, t; legend="a")
	try
		plot!(p, t, t .^ 2; legend="b")
		@test length(p.series) == 2
		clear!(p)
		@test length(p.series) == 0
		@test isalive(p)
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
	end
end

# The 3-D Profile -> X,Y tool bridge: a populated Profile panel handed to the X,Y tool must spawn a
# window whose Julia mirror carries the series (so Save / Analysis work on it — the seed callback).
@testitem "profile_to_xyplot seeds a mirror with the panel series" tags=[:gui, :xyplot] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G)
	q = nothing
	try
		x = collect(0.0:0.5:10.0); y = sin.(x)
		ccall(IG._fn(:gmtvtk_show_profile_xy), Cint,
			(Ptr{Cvoid}, Ptr{Float64}, Ptr{Float64}, Cint, Cstring, Cstring, Cstring, Cint),
			f.h, x, y, length(x), "", "Distance", "Elevation", 0)
		IG._pump_once()
		global q = profile_to_xyplot(f)   # `q` is the item's own global (the finally block reads it)
		@test isalive(q)
		@test length(q.series) == 1                   # seed callback populated the Julia mirror
	finally
		q === nothing || ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), q.h)
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# The FOURTH view mode: the QSC cube. It is the globe's twin — same flags, same engine, only the
# transform inside the scene's one mapping differs — so what is asserted here is that the four-state
# really is a four-state: every transition lands where it was told, including globe <-> cube, which
# swaps the body INSIDE a mapping object that every already-attached transform filter is holding a
# pointer to. (What the cube's geometry then IS gets checked against PROJ in the unit item below;
# the visible-region hook that would show it end-to-end returns nothing under the test runner's
# offscreen window — for the globe just as much as for the cube — so it is no use here.)
@testitem "view modes: 3-D / flat-2D / globe / QSC cube all round-trip" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[100sind(2lat) + 50cosd(3lon) for lat in -60.0:2.0:60.0, lon in -180.0:2.0:178.0];
	                 x=collect(-180.0:2.0:178.0), y=collect(-60.0:2.0:60.0))
	G.proj4 = "+proj=longlat +datum=WGS84 +no_defs"
	f = viz(G)
	try
		setmode(m) = ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), f.h, Cint(m))
		getmode()  = ccall(IG._fn(:gmtvtk_get_view_mode_h), Cint, (Ptr{Cvoid},), f.h)
		@test IG._QSC_DONE[]                          # the +proj=qsc table reached the library
		for m in (3, 2, 3, 1, 3, 0, 3)                # every transition, cube <-> each of the others
			@test setmode(m) == 1
			IG._pump_once()
			@test getmode() == m
		end
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# A VECTOR CLAMPED TO THE GROUND MUST STAY ON THE GROUND — on the globe and on the cube alike.
#
# The bug this exists to stop, verbatim: every vector element on a body wore ONE shared transform
# whose radial lift raised it to the window's raster CEILING (base zmax / extra zmax / an image plane's
# zpos). That ceiling is right for a bare lon/lat line lying at z = 0, which must not be buried by a
# raster — and catastrophic for a line that has just been DRAPED onto the terrain, because it lifts it
# by the whole (zTop - z) of the window: over deep water, kilometres of drawn height. On a cube it is
# worse still (the lift is a scale about the centre, and a cube point's radius runs from globeR at a
# face centre to globeR*sqrt(3) at a corner), which is how it was found: a coastline hanging in the sky
# over the sea floor of a cubified grid.
#
# The measurement is radial and scale-free (gmtvtk_vector_ground_gap_test): for each vertex, the radius
# the RENDERER draws it at versus the radius of the ground point under it, both through the scene's own
# body mapping. A hair (kGlobeVectorLift = 0.003) is what a grounded vector may have; the ceiling is a
# large fraction of the radius on any window with relief, so the two cannot be confused.
#
# BOTH halves are asserted, and that is the point: clamped rides the ground, released still clears the
# rasters. A "fix" that deletes the ceiling passes the first half and fails the second.
@testitem "body vectors: a clamped line rides the ground, a released one still clears the rasters" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	# Relief with a deep floor AND high ground, so the window's ceiling is far above the terrain the
	# line is draped on — without that spread the bug has nothing to show.
	lon = collect(-180.0:2.0:180.0);  lat = collect(-80.0:2.0:80.0)
	Z = Float32[3000 * sind(2lo) * cosd(la) - 2000 for la in lat, lo in lon]
	G = GMT.mat2grid(Z; x=lon, y=lat)
	G.proj4 = "+proj=longlat +datum=WGS84 +no_defs"
	f = IG.viz(G)
	try
		# VE 8, deliberately: the ceiling lift is proportional to the DRAWN relief, so at the default
		# exaggeration on a synthetic grid it is itself only a hair and the two cases would be
		# indistinguishable — an assertion that cannot separate them proves nothing. Exaggerated once
		# here, "on the ground" and "at the ceiling" are an order of magnitude apart.
		ccall(IG._fn(:gmtvtk_apply_scene_state), Cvoid, (Ptr{Cvoid}, Cstring), f.h, "ve=8")
		# The importer's own path: an x,y dataset added and then draped through gmtvtk_line_clamp_h —
		# the same two steps the Geography menu's coastline takes (geography.jl `_add_geo_overlay`).
		D = GMT.mat2ds(hcat(collect(-150.0:5.0:150.0), fill(20.0, length(-150.0:5.0:150.0))))
		@test IG._add_geo_overlay(f.h, D; name="gndline", group="gndline")
		setclamp(on) = ccall(IG._fn(:gmtvtk_line_clamp_h), Cint,
		                     (Ptr{Cvoid}, Cstring, Cint), f.h, "gndline", Cint(on))
		function gap()                      # (nvertices, max gap fraction, mean, the hair constant)
			out = zeros(Float64, 3)
			n = ccall(_test_fn(:gmtvtk_vector_ground_gap_test), Cint,
			          (Ptr{Cvoid}, Cstring, Ptr{Cdouble}), f.h, "gndline", out)
			(Int(n), out[1], out[2], out[3])
		end
		settle() = (for _ in 1:6; IG._pump_once(); end)
		for mode in (2, 3)                  # 2 = globe, 3 = cube: ONE rule, both bodies
			@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint,
			            (Ptr{Cvoid}, Cint), f.h, Cint(mode)) == 1
			settle()
			n, worst, _, hair = gap()
			@test n > 0                     # the element is on the body and was measured
			@test worst <= 2 * hair         # …and it is standing ON the ground, not above it
			# Released: no ground of its own any more, so the ceiling must take it clear of the rasters.
			setclamp(0);  settle()
			nr, worstRel, _, _ = gap()
			@test nr > 0
			@test worstRel > 4 * hair
			# …and clamping it again puts it straight back down, with the body already up (the toggle has
			# to reach the transform of an actor that is ALREADY hooked).
			setclamp(1);  settle()
			_, worstBack, _, _ = gap()
			@test worstBack <= 2 * hair
		end
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# A CLAMPED LINE LIES ON THE SURFACE AS DRAWN — at any zscale, on the flat 3-D view and on the globe.
#
# The bug: clamping gave a line the grid's height at its OWN vertices only. The surface on screen is the
# LOD pyramid's tiles — a subsample of the grid at any zoom short of full resolution — and a segment is
# straight between two vertices whatever the terrain does under it, so at a high zscale a coastline on
# a "Global (orthographic)" view floated over the mesh in one place and dived under it in the next.
# The line is now drawn from a drape (Overlay::drapePD) cut at every cell edge and diagonal, its heights
# read off the tiles on screen. Measured at every segment MIDPOINT against the tile there
# (gmtvtk_clamp_drape_gap_test): the drape must sit on it, and the line's own vertices alone must NOT —
# without that second half the terrain would not be rough enough to show the bug, and the test would
# prove nothing.
@testitem "clamped line: drawn on the surface as tiled, at a high zscale, 3-D and globe" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	lon = collect(-180.0:0.2:180.0);  lat = collect(-80.0:0.2:80.0)
	Z = Float32[3000 * sind(7lo) * cosd(5la) + 1200 * sind(31lo + 17la) for la in lat, lo in lon]
	G = GMT.mat2grid(Z; x=lon, y=lat)
	G.proj4 = "+proj=longlat +datum=WGS84 +no_defs"
	f = IG.viz(G)
	try
		ccall(IG._fn(:gmtvtk_apply_scene_state), Cvoid, (Ptr{Cvoid}, Cstring), f.h, "ve=20")
		# long segments, a handful of vertices: the coarse-coastline case
		D = GMT.mat2ds(hcat(collect(-170.0:7.0:170.0), [25.0 + 20sind(3x) for x in -170.0:7.0:170.0]))
		@test IG._add_geo_overlay(f.h, D; name="drapeline", group="drapeline")
		settle() = (for _ in 1:8; IG._pump_once(); end)
		zr = Float64(maximum(Z) - minimum(Z))
		for mode in (0, 2)                  # 0 = 3-D, 2 = globe: one drape, both views
			@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), f.h, Cint(mode)) == 1
			settle()
			out = zeros(Float64, 4)
			@test ccall(_test_fn(:gmtvtk_clamp_drape_gap_test), Cint,
			            (Ptr{Cvoid}, Cstring, Ptr{Cdouble}), f.h, "drapeline", out) == 1
			drape, own, ndrape, nown = out
			@test ndrape > 10 * nown        # the drape really is cut at the cell edges
			@test drape <= 1e-3 * zr        # …and lies on the tiles
			@test own > 0.05 * zr           # the vertices alone would not (the terrain shows the bug)
		end
		# Released: drawn from its own vertices again (no drape left behind).
		ccall(IG._fn(:gmtvtk_line_clamp_h), Cint, (Ptr{Cvoid}, Cstring, Cint), f.h, "drapeline", Cint(0))
		settle()
		out = zeros(Float64, 4)
		@test ccall(_test_fn(:gmtvtk_clamp_drape_gap_test), Cint,
		            (Ptr{Cvoid}, Cstring, Ptr{Cdouble}), f.h, "drapeline", out) == -1
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# The Cube mode's PROJECTION, checked against PROJ itself rather than against a stored expectation:
# the viewer's cube is only as good as the table qsccube.jl samples out of `+proj=qsc`, so what has
# to hold is that a fold-and-interpolate lookup of that table reproduces GDAL/PROJ over the whole
# face. This is also the guard on the OCTANT FOLD: QSC is C0 but not C1 across the face diagonals,
# and a table sampled on a plain (a,b) square instead of on (a, b/a) is ~80x worse right there —
# well outside the tolerance below, so a regression to the naive layout fails this outright.
@testitem "QSC cube: the sampled warp reproduces PROJ over a whole face" tags=[:unit] begin
	IG = InteractiveGMT; GMT = IG.GMT
	n = IG._QSC_N
	fwd, back = IG._qsc_warp_tables()
	# The same fold + bilinear lookup the viewer does (cubeWarpApply, 10_geometry.cpp).
	function look(tab::Vector{Float64}, p::Float64, q::Float64)
		sp = p < 0 ? -1.0 : 1.0;  sq = q < 0 ? -1.0 : 1.0
		A = abs(p);  B = abs(q);  swapped = false
		if B > A;  A, B = B, A;  swapped = true;  end
		s  = A > 0 ? B / A : 0.0
		gx = clamp(A, 0, 1) * (n - 1);  gy = clamp(s, 0, 1) * (n - 1)
		i0 = min(floor(Int, gx), n - 2);  j0 = min(floor(Int, gy), n - 2)
		fx = gx - i0;  fy = gy - j0
		at(i, j, c) = tab[(j * n + i) * 2 + c]
		o = ntuple(2) do c
			(1-fx)*(1-fy)*at(i0,j0,c) + fx*(1-fy)*at(i0+1,j0,c) +
			(1-fx)*fy*at(i0,j0+1,c)   + fx*fy*at(i0+1,j0+1,c)
		end
		u, v = swapped ? (o[2], o[1]) : (o[1], o[2])
		return (sp * u, sq * v)
	end
	# A deterministic sweep of the whole front face, deliberately OFF the table's own nodes (the
	# irrational offsets) so every sample is interpolated, and dense enough that plenty of them land
	# in the cells the two face diagonals cut through — which is the only place this can go wrong.
	m  = 41
	ab = reduce(vcat, [[(-1 + 2*(i - 0.5 + 0.113)/m)  (-1 + 2*(j - 0.5 + 0.371)/m)]
	                   for j in 1:m for i in 1:m])
	np = size(ab, 1)
	ll = reduce(vcat, [begin a = ab[k,1]; b = ab[k,2]
	                         [atand(a, 1.0)  asind(b / sqrt(1 + a*a + b*b))]
	                   end for k in 1:np])
	ref = GMT.lonlat2xy(ll, t_srs=IG._QSC_SRS) ./ IG._QSC_R
	ef  = maximum(abs(look(fwd, ab[k,1], ab[k,2])[c] - ref[k,c]) for k in 1:np, c in 1:2)
	@test ef < 1e-5                                   # measured 2.8e-6 = 1.6e-4 deg of arc, ~18 m
	# …and the inverse table lands back on the point the forward one came from.
	rt = maximum(begin u, v = look(fwd, ab[k,1], ab[k,2])
	                   a2, b2 = look(back, u, v)
	                   max(abs(a2 - ab[k,1]), abs(b2 - ab[k,2]))
	             end for k in 1:np)
	@test rt < 1e-4
	# The three symmetries the fold rests on, straight from PROJ: they are what lets ONE octant of one
	# face carry the whole cube. Broken here = the fold above silently projects to the wrong place.
	W(a, b) = vec(GMT.lonlat2xy([atand(a, 1.0)  asind(b / sqrt(1 + a*a + b*b))],
	                            t_srs=IG._QSC_SRS) ./ IG._QSC_R)
	for (a, b) in ((0.4, 0.7), (0.9, 0.15), (0.25, 0.25))
		u, v = W(a, b)
		@test isapprox(W(-a,  b), [-u,  v]; atol=1e-12)
		@test isapprox(W( a, -b), [ u, -v]; atol=1e-12)
		@test isapprox(W( b,  a), [ v,  u]; atol=1e-12)
	end
end

# Ctrl+left-drag profiles a SURFACE; a point cloud is none, so its window refuses the track -- the grid
# window, the same gesture's control, starts one.
@testitem "Ctrl+left-drag profile: a grid starts one, a point cloud refuses it" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:49, ix in 0:49]; x=[0.0, 49.0], y=[0.0, 49.0])
	f = viz(G)
	xyz = [Float64(i % 50) for i in 0:2499] .|> identity
	D = GMT.mat2ds(hcat(xyz, [Float64(i ÷ 50) for i in 0:2499], [Float64(i % 7) for i in 0:2499]))
	c = viz(D)
	try
		for _ in 1:10; IG._pump_once(); sleep(0.05); end
		begin_at(h) = ccall(GmtvtkTest._test_fn(:gmtvtk_profile_begin_test), Cint, (Ptr{Cvoid},), h)
		@test begin_at(f.h) == 1
		@test begin_at(c.h) == 0
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), c.h)
	end
end

# Transplant 2nd grid with several grids in the window: it works on the ACTIVE grid; the window's other
# grids whose box meets the active one's are offered as the implant (beside "External file…"), a grid
# elsewhere is not; and a window grid picked as the implant is used as it is, never read as a file.
@testitem "Transplant 2nd grid: in-window sources are the grids meeting the active one" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	mk(x0, n) = GMT.mat2grid(Float32[x + y for y in x0:x0+n, x in x0:x0+n];
	                         x = collect(Float64, x0:x0+n), y = collect(Float64, x0:x0+n))
	A = mk(0, 10);  B = mk(5, 10);  C = mk(40, 10)
	f = viz(A; title = "A")
	try
		for _ in 1:10; IG._pump_once(); sleep(0.05); end
		IG._add_grid_to_scene(f.h, C, "C")
		IG._add_grid_to_scene(f.h, B, "B")
		for _ in 1:10; IG._pump_once(); sleep(0.05); end
		act = unsafe_string(ccall(GmtvtkTest._test_fn(:gmtvtk_active_grid_name_test), Cstring, (Ptr{Cvoid},), f.h))
		cands = split(unsafe_string(ccall(GmtvtkTest._test_fn(:gmtvtk_transplant_cands_test), Cstring,
		                                  (Ptr{Cvoid},), f.h)), '\n'; keepempty = false)
		host = isempty(act) ? "A" : act
		@test host in ("A", "B", "C")
		@test !(host in cands)                      # never the host itself
		@test !("C" in cands) || host == "C"        # C meets neither A nor B
		host == "A" && @test "B" in cands           # A and B meet
		host == "B" && @test "A" in cands
		Az = copy(A.z)
		IG._on_transplant(f.h, "B", 1, "", "")      # a window grid as the implant, by its label, into the base A
		for _ in 1:5; IG._pump_once(); sleep(0.05); end
		@test any(t -> t[1] === :grid && t[2] == "A + B (transplant, host res)", IG._SCENE_OBJS[f.h])
		@test A.z == Az                             # the host is never written
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

# 2026-10-08: unchecking the profile track's row deleted the ROW with the line — its row (and its place in
# the vector pile) was gated on the line being VISIBLE, unlike every other vector element. Unchecked, the
# row must stay, unchecked; checked again, the track is back.
@testitem "Ctrl+left-drag profile: unchecking its row hides the track, the row stays" tags=[:gui, :law] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:49, ix in 0:49]; x=[0.0, 49.0], y=[0.0, 49.0])
	f = viz(G)
	try
		for _ in 1:10; IG._pump_once(); sleep(0.05); end
		np = ccall(GmtvtkTest._test_fn(:gmtvtk_profile_drag_test), Cint,
		           (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble), f.h, 0.4, 0.4, 0.6, 0.6)
		@test np >= 2
		tree() = unsafe_string(ccall(GmtvtkTest._test_fn(:gmtvtk_objtree_checks_test), Cstring, (Ptr{Cvoid},), f.h))
		click(p) = ccall(GmtvtkTest._test_fn(:gmtvtk_objrow_click_test), Cint, (Ptr{Cvoid}, Cstring), f.h, p)
		@test occursin("[x] Profile", tree())
		@test click("Profile") == 0                      # unchecked …
		ccall(GmtvtkTest._test_fn(:gmtvtk_objects_rebuild_test), Cint, (Ptr{Cvoid},), f.h)  # … any later rebuild …
		for _ in 1:5; IG._pump_once(); sleep(0.05); end
		@test occursin("[ ] Profile", tree())            # … and the row is STILL there
		@test click("Profile") == 1                      # checked again: the track is back
		@test occursin("[x] Profile", tree())
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "X,Y geomagnetic bar code: bar, synthetic RTP, isochron fit, picks, session" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	tf = GmtvtkTest._test_fn
	IG._XY_CURRENT[] = C_NULL   # a sibling item's window close is async -- open a fresh one
	s, _, _ = IG._magbar_bricks(0, 10)
	x = collect(0.0:1.0:200.0)
	ys = IG._magmodel(s[1], x, fill(2.5, length(x)), 0, 90, 4.0, 0, 0, 0.0, 1.0)[1]
	ym = vcat(fill(ys[1], 5), ys[1:end-5])                # the "measured" profile: the model, 5 km later
	p = plot(x, ym; legend="mag anomaly")
	q = nothing
	path = joinpath(tempdir(), "igmt_xymag_$(getpid()).igmtz")
	st(h) = (o = fill(NaN, 22); ccall(tf(:gmtvtk_xyplot_mag_state_test), Cint, (Ptr{Cvoid}, Ptr{Float64}, Cint), h, o, 22); o)
	click(n) = ccall(tf(:gmtvtk_xyplot_click_test), Cint, (Ptr{Cvoid}, Cstring), p.h, n)
	typ(n, t) = ccall(tf(:gmtvtk_xyplot_type_test), Cint, (Ptr{Cvoid}, Cstring, Cstring), p.h, n, t)
	rclick(x, y, it) = ccall(tf(:gmtvtk_xyplot_rclick_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cstring), p.h, x, y, it)
	try
		IG._pump_once()
		# Analysis > Synthetic geomag anomalies shows the control strip
		@test ccall(tf(:gmtvtk_xyplot_menu_test), Cint, (Ptr{Cvoid}, Cstring), p.h, "xyMagTool") == 1
		@test st(p.h)[11] == 1
		@test typ("xyMagStart", "0") == 1 && typ("xyMagEnd", "10") == 1
		@test click("xyMagCreateBar") == 1
		o = st(p.h)
		@test o[1] == 1 && o[2] == length(s) && o[3] == 0 && o[12] == 1   # bar on, measured = series 0
		@test click("xyMagSynthetic") == 1
		o = st(p.h)
		@test o[4] >= 0 && o[17] ≈ 4.0 && o[19] == length(x)              # synthetic, rate from the profile
		@test o[14] == 1 && o[16] == 1                                    # Fit + the age box now showing
		@test typ("xyMagAge", "4.2") == 1
		@test st(p.h)[6] == 84                                            # star on the synthetic at 4.2 Ma
		@test click("xyMagFit") == 1
		o = st(p.h)
		@test o[5] >= 0 && o[8] ≈ 89.0                                     # the fit finds the 5 km delay
		@test rclick(89.0, 0.0, "Pin-point me") == 1
		o = st(p.h)
		@test o[9] == 1 && isnan(o[8])
		@test rclick(84.0, ys[85], "Guide me") == 1
		mk = fill(NaN, 3)
		ccall(tf(:gmtvtk_xyplot_mark_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cint, Ptr{Cdouble}), p.h, 95.0, ym[96], 0, mk)
		@test st(p.h)[7] == 95                                            # the first guess, on the measured curve
		@test ccall(tf(:gmtvtk_xyplot_magbar_dblclick_test), Cint, (Ptr{Cvoid}, Cdouble), p.h, 3.3) == 1
		# File > Session: save, reopen through the one session loader, same state
		IG._xy_save_session(p.h, path)
		q = IG._on_load_session(C_NULL, path)
		IG._pump_once()
		@test q isa QtXYPlot
		strip_title(t) = replace(t, r"title=.*\n" => "")
		@test strip_title(IG._xy_session_state(q.h)) == strip_title(IG._xy_session_state(p.h))
		@test IG._xy_get_series(q.h, 0) == IG._xy_get_series(p.h, 0)
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
		q === nothing || ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), q.h)
		rm(path; force=true)
	end
end

@testitem "X,Y Misc menu shows the page's log / time state, however it was set" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	IG._XY_CURRENT[] = C_NULL
	t = collect(1.0:100.0)
	p = plot(t, t .^ 2; legend="sq", proj=:logy)
	ms() = (o = fill(Cint(-9), 3); ccall(GmtvtkTest._test_fn(:gmtvtk_xyplot_misc_state_test), Cint, (Ptr{Cvoid}, Ptr{Cint}), p.h, o); o)
	try
		IG._pump_once()
		@test ms() == [0, 1, 0]                     # yscale=:log from Julia ticks "Log Y axis"
		plot!(p, t, t .^ 3; legend="cube")             # a later add! keeps it
		@test ms() == [0, 1, 0]
		xtime!(p, :decyear)
		@test ms()[3] == 4                          # xtime! from Julia ticks its Time-axis item
		logscale!(p; x=true, y=false)
		@test ms() == [1, 0, 4]
		ccall(IG._fn(:gmtvtk_xyplot_add_page), Cint, (Ptr{Cvoid}, Cstring), p.h, "fresh")
		@test ms() == [0, 0, 0]                     # a new page shows ITS state, not the last page's
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
	end
end

@testitem "X,Y legend: the mouse drags it, it stays there, a session puts it back" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	IG._XY_CURRENT[] = C_NULL
	t = collect(range(0, 2π; length=200))
	p = plot(t, sin.(t); legend="sin")
	plot!(p, t, cos.(t); legend="cos")
	lg(h, dx=0.0, dy=0.0) = (o = fill(NaN, 4); ccall(GmtvtkTest._test_fn(:gmtvtk_xyplot_legend_test), Cint,
	                         (Ptr{Cvoid}, Cdouble, Cdouble, Ptr{Cdouble}, Cint), h, dx, dy, o, 4); o)
	path = joinpath(tempdir(), "igmt_xylegend_$(getpid()).igmtz"); q = nothing
	try
		IG._pump_once()
		a = lg(p.h)
		@test a[3] == 0 && a[4] == 1                # in its corner; the press point is on it
		b = lg(p.h, -200.0, -120.0)                 # dragged by the mouse
		@test b[3] == 1
		@test isapprox(b[1] - a[1], -200; atol=1) && isapprox(b[2] - a[2], -120; atol=1)
		IG._pump_once()
		@test isapprox(lg(p.h)[1:2], b[1:2]; atol=0.5)   # a repaint leaves it where it was dropped
		IG._xy_save_session(p.h, path)
		@test occursin(r"legendpos=", IG._xy_session_state(p.h))
		q = IG._on_load_session(C_NULL, path)
		for _ in 1:5; IG._pump_once(); end
		c = lg(q.h)
		@test c[3] == 1
		@test isapprox(c[1], b[1]; atol=1) && isapprox(c[2], b[2]; atol=1)
		strip_title(s) = replace(s, r"title=.*\n" => "")
		@test strip_title(IG._xy_session_state(q.h)) == strip_title(IG._xy_session_state(p.h))
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
		q === nothing || ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), q.h)
		rm(path; force=true)
	end
end

@testitem "X,Y magnetic model reads the 3-D profile's track; a redrawn track re-runs it" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT; tf = GmtvtkTest._test_fn
	IG._XY_CURRENT[] = C_NULL
	G = GMT.mat2grid(Float32[100 * sind(30x) * cosd(10y) for y in -2:0.02:2, x in -3:0.02:3]; x=[-3.0, 3.0], y=[-2.0, 2.0], proj4="+proj=longlat")
	B = GMT.mat2grid(Float32[-3000 - 200x for y in -2:0.02:2, x in -3:0.02:3]; x=[-3.0, 3.0], y=[-2.0, 2.0], proj4="+proj=longlat")
	batf = joinpath(tempdir(), "igmt_bat_$(getpid()).grd"); GMT.gmtwrite(batf, B)
	f = viz(G); q = nothing
	drag(a, b, c, d) = ccall(tf(:gmtvtk_profile_drag_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble), f.h, a, b, c, d)
	st() = (o = fill(NaN, 22); ccall(tf(:gmtvtk_xyplot_mag_state_test), Cint, (Ptr{Cvoid}, Ptr{Float64}, Cint), q.h, o, 22); o)
	GmtvtkTest._register_console_eval_test(true)   # the dragged profile measures as the app does
	try
		IG._pump_once()
		@test drag(0.25, 0.5, 0.75, 0.5) > 2
		global q = profile_to_xyplot(f); IG._pump_once()
		tr = IG._xy_series_track(q.h, 0)
		@test tr !== nothing && tr[3] && length(tr[1]) == length(IG._xy_get_series(q.h, 0)[1])
		@test isapprox(IG._mag_track_azimuth(tr...), 90; atol=0.5)            # an E-W track
		# the panel's distance axis is a REAL distance (the measure engine, Preferences unit) — it used
		# to be degrees times a vertical normaliser (a ~565 km track read 1692)
		km = IG._mag_track_dist(tr[1], tr[2], true)[end]
		ratio = IG._xy_get_series(q.h, 0)[1][end] / km
		@test any(u -> isapprox(ratio, u; rtol=0.01), (1000.0, 1.0, 1 / 1.852, 1 / 1.609344))
		click(n) = ccall(tf(:gmtvtk_xyplot_click_test), Cint, (Ptr{Cvoid}, Cstring), q.h, n)
		typ(n, t) = ccall(tf(:gmtvtk_xyplot_type_test), Cint, (Ptr{Cvoid}, Cstring, Cstring), q.h, n, t)
		ccall(tf(:gmtvtk_xyplot_menu_test), Cint, (Ptr{Cvoid}, Cstring), q.h, "xyMagTool"); typ("xyMagStart", "0"); typ("xyMagEnd", "10"); click("xyMagCreateBar")
		@test click("xyMagSynthetic") == 1
		# rate from the track's length measured EXACTLY as the panel measures it (Preferences type): the
		# panel's last distance, in whichever Preferences unit, gives the same km to the last digits
		panelkm(q) = (dpan = IG._xy_get_series(q.h, 0)[1][end];
		              [dpan / u for u in (1000.0, 1.0, 1 / 1.852, 1 / 1.609344)])
		@test any(k -> isapprox(st()[17], 2 * k / 10 * 0.1; rtol=1e-6), panelkm(q))
		# the bathymetry grid along the track changes the synthetic
		d = Dict("aS"=>"0", "aE"=>"10", "x0"=>"0", "rev"=>"0", "unit"=>"1", "speed"=>"", "pdir"=>"", "sdir"=>"",
		         "depth"=>"2.5", "dec"=>"0", "inc"=>"90", "contam"=>"1", "bat"=>"")
		IG._xy_magsynth(q.h, d, 0); y1 = IG._xy_get_series(q.h, 1)[2]
		d["bat"] = replace(batf, ":" => "%3A"); IG._xy_magsynth(q.h, d, 0); y2 = IG._xy_get_series(q.h, 1)[2]
		@test maximum(abs.(y1 .- y2)) > 1
		# redraw the 3-D profile: the X,Y copy takes the new track and the synthetic is computed again
		@test drag(0.3, 0.3, 0.7, 0.7) > 2
		for _ in 1:40; IG._pump_once(); sleep(0.025); end
		tr2 = IG._xy_series_track(q.h, 0)
		@test !isapprox(IG._mag_track_azimuth(tr2...), 90; atol=5)
		@test any(k -> isapprox(st()[17], 2 * k / 10 * 0.1; rtol=1e-6), panelkm(q))
	finally
		GmtvtkTest._register_console_eval_test(false)
		q === nothing || ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), q.h)
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
		rm(batf; force=true)
	end
end

@testitem "X,Y Spector-Grant fit lines: kept, end-edited, recomputed, deleted, band-passed, saved" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT; tf = GmtvtkTest._test_fn
	IG._XY_CURRENT[] = C_NULL
	G = GMT.mat2grid(Float32[sind(30x) for y in -2:0.02:2, x in -3:0.02:3]; x=[-3.0, 3.0], y=[-2.0, 2.0], proj4="+proj=longlat")
	f = viz(G)
	k = collect(0.02:0.02:2.0); P = 1000 .* exp.(-4π * 0.5 .* k)          # depth 500 m, k in 1/km
	h = ccall(IG._fn(:gmtvtk_open_xyplot_from_host), Ptr{Cvoid}, ())    # owned by the viewer
	p = IG._FIGREG[h]
	sg() = (o = fill(NaN, 30); n = ccall(tf(:gmtvtk_xyplot_sg_state_test), Cint, (Ptr{Cvoid}, Ptr{Float64}, Cint), h, o, 30); o[1:n])
	dragc(a, b, c, d) = ccall(tf(:gmtvtk_xyplot_drag_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble), h, a, b, c, d)
	rclick(x, y, it) = ccall(tf(:gmtvtk_xyplot_rclick_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cstring), h, x, y, it)
	path = joinpath(tempdir(), "igmt_sg_$(getpid()).igmtz"); p2 = nothing
	try
		Pk = copy(P); Pk[40] *= 50                                            # one spike inside the band
		plot!(p, k, Pk; legend="spiky")
		# the fit is GMT trend1d's ROBUST one (ecran's -N2r): the spike does not move the depth
		@test isapprox(ccall(IG._fn(:gmtvtk_xyplot_specgrant), Cdouble, (Ptr{Cvoid}, Cint, Cdouble, Cdouble, Cdouble),
		                     h, 0, 0.4, 1.2, 1000.0), 500; rtol=1e-3)
		ccall(IG._fn(:gmtvtk_xyplot_clear), Cvoid, (Ptr{Cvoid},), h)
		plot!(p, k, P; legend="PSD"); logscale!(p; y=true); IG._pump_once()
		ccall(tf(:gmtvtk_xyplot_sg_on_test), Cint, (Ptr{Cvoid}, Cint, Cdouble), h, 0, 1000.0)
		dragc(0.4, P[20], 1.2, P[60])
		s1 = sg()
		@test s1[1] == 1 && isapprox(s1[8], 500; rtol=1e-3)                  # kept, depth 500 m
		dragc(s1[4], s1[5], s1[4], s1[5] * 10)                                # its right end, dragged up
		s2 = sg()
		@test isapprox(s2[5], s1[5] * 10; rtol=0.05) && s2[8] == s1[8]        # moved; not refitted yet
		@test rclick((s2[2] + s2[4]) / 2, sqrt(s2[3] * s2[5]), "Recomp Slope/Intercept") == 1
		s3 = sg()
		@test isapprox(s3[6], log(s2[5] / s2[3]) / (s2[4] - s2[2]); rtol=1e-6)
		@test isapprox(s3[8], abs(s3[6]) / 4π * 1000; rtol=1e-6)
		# the band on the viewer's grid -> a new derived grid there
		IG._xy_sg_bandpass(h, Dict("flo" => "1e-6", "fhi" => "1e-5")); IG._pump_once()
		@test any(n -> startswith(n, "Bandpass filtered"), [n for (k_, n, _) in IG._SCENE_OBJS[f.h]])
		# saved and reopened, the line comes back
		IG._xy_save_session(h, path); p2 = IG._on_load_session(C_NULL, path); IG._pump_once()
		ln(t) = match(r"sglines=(.*)", t).captures[1]
		@test ln(IG._xy_session_state(p2.h)) == ln(IG._xy_session_state(h))
		@test rclick((s3[2] + s3[4]) / 2, sqrt(s3[3] * s3[5]), "Delete this line") == 1
		@test sg()[1] == 0
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), h)
		p2 === nothing || ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p2.h)
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
		rm(path; force=true)
	end
end

@testitem "Grid Tools work on the grid ON DISPLAY, never the base under it" tags=[:gui, :law] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G1 = GMT.mat2grid(Float32[x + y for y in 0:20, x in 0:30]; x=[0.0, 30.0], y=[0.0, 20.0])
	G2 = GMT.mat2grid(Float32[1000 + x * y for y in 0:10, x in 0:15]; x=[5.0, 20.0], y=[5.0, 15.0])
	f = viz(G1)
	try
		IG._pump_once()
		IG._add_grid_to_scene(f.h, G2, "second"; promote=false)
		IG._adopt_derived!(f.h, "second", G2); IG._pump_once()
		@test IG._active_grid_name(f.h) == "second"
		# every "selected" door resolves the displayed layer (they took the base grid, 2026-10-21)
		@test size(IG._fft_grid_arg(f.h, "selected").z) == size(G2.z)          # FFT tool
		@test size(IG._grdgm3d_grid(f.h, "selected").z) == size(G2.z)          # grdgravmag3d
		tmp, io = mktemp()
		redirect_stdout(() -> IG._clip_stats_str(f.h, "50;;"), io)              # Clip Grid's stats
		close(io)
		lo, hi = parse.(Float64, split(read(tmp, String), '/'))
		rm(tmp; force=true)
		@test lo >= 1000 && hi <= 1150                                         # G2's values, not G1's
		req = "azim=45"
		GC.@preserve req IG._on_grdgradient(f.h, Base.unsafe_convert(Cstring, req))   # grdgradient
		IG._pump_once()
		Gg = last([d for (k, n, d) in IG._SCENE_OBJS[f.h] if k === :grid])
		@test size(Gg.z) == size(G2.z)
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "X,Y File > Plot with GMT.jl: the viewer's editor, a script that redraws the page, Standalone" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	IG._XY_CURRENT[] = C_NULL
	t = collect(1.0:50)
	p = plot(t, t .^ 2; legend="squares", xlabel="distance", ylabel="value", proj=:logy)
	plot!(p, t, t .^ 1.5; legend="pow 1.5", lc=:red, ls=:dash, marker=:circle)
	zipf = joinpath(tempdir(), "igmt_xyscript_$(getpid()).zip")
	png = joinpath(tempdir(), "igmt_xyscript_$(getpid()).png")
	try
		IG._pump_once()
		@test ccall(GmtvtkTest._test_fn(:gmtvtk_xyplot_menu_test), Cint, (Ptr{Cvoid}, Cstring), p.h, "xyPlotWithGMT") == 1
		IG._pump_once()
		txt = IG._script_editor_text(p.h)                     # the SAME editor the 3-D viewer opens
		@test occursin("plot(D1", txt) && occursin("plot!(D2", txt)
		@test occursin(r"const PROJ    = \"X15\.0/[0-9.]+l\"", txt)   # the log Y axis (height: the plot's shape)
		@test occursin("xlabel=\"distance\"", txt)
		# the legend is GMT's legend module, one entry per curve, never a per-call legend=
		@test occursin("legend!(", txt) && occursin(" pow 1.5\"", txt) && occursin(" squares\"", txt) &&
		      !occursin("legend=\"", txt)
		@test occursin("dashed", txt) && occursin("marker=:circle", txt)
		# the script really draws: run it (to a PNG instead of a viewer)
		src = replace(txt, "showfig()" => "showfig(savefig=$(repr(png)), show=false)")
		M = Module(:XYScriptTest); Core.eval(M, :(using InteractiveGMT)); include_string(M, src)
		@test isfile(png) && filesize(png) > 10_000
		# Standalone: the curves travel in the zip, the script no longer needs InteractiveGMT
		IG._script_save_standalone(p.h, zipf)
		e = IG._zip_read(zipf)
		@test haskey(e, "data/squares.txt") && haskey(e, "data/pow_1.5.txt")
		js = String(copy(e[splitext(basename(zipf))[1] * ".jl"]))
		@test !occursin("InteractiveGMT.", js) && !occursin("using InteractiveGMT", js)
		@test occursin("gmtread(joinpath(@__DIR__, \"data\", \"squares.txt\"))", js)
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
		rm(zipf; force=true); rm(png; force=true)
	end
end

@testitem "X,Y Reference a curve to another: alternate picks, Reference me, a new page" tags=[:gui, :xyplot] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; tf = GmtvtkTest._test_fn
	IG._XY_CURRENT[] = C_NULL
	xr = collect(0.0:1.0:100.0); y = sin.(xr ./ 8)
	xd = [x <= 40 ? 10 + x / 2 : 30 + (x - 40) * 2 for x in xr]     # the same record, distorted x
	p = plot(xd, y; legend="distorted")                               # the Object Manager's current curve
	plot!(p, xr, y; legend="reference")
	click(x, yy) = (o = fill(NaN, 3); ccall(tf(:gmtvtk_xyplot_mark_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cint, Ptr{Cdouble}), p.h, x, yy, 0, o))
	rclick(x, yy, it) = ccall(tf(:gmtvtk_xyplot_rclick_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cstring), p.h, x, yy, it)
	st() = (o = fill(NaN, 22); ccall(tf(:gmtvtk_xyplot_mag_state_test), Cint, (Ptr{Cvoid}, Ptr{Float64}, Cint), p.h, o, 22); o)
	try
		IG._pump_once()
		@test ccall(tf(:gmtvtk_xyplot_menu_test), Cint, (Ptr{Cvoid}, Cstring), p.h, "xyReference") == 1
		# alternately: distorted (red) then its partner on the reference (green), three pairs
		for (i_d, i_r) in ((11, 11), (41, 41), (101, 101))
			click(xd[i_d], y[i_d]); click(xr[i_r], y[i_r])
		end
		rclick(50.0, 0.0, "")                                          # right-click ends the picking
		@test rclick(xd[41], y[41], "Reference me") == 1
		IG._pump_once()
		o = st()
		@test o[21] == 1 && o[22] == 2                                 # a new page, the window's second
		xo, yo = IG._xy_get_series(p.h, 0)
		@test isapprox(xo[11:end], xr[11:end]; atol=1e-6) && yo ≈ Float32.(y)   # from the first pick on
	finally
		ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), p.h)
	end
end

# Grids and images are ONE stack pile: the raster higher in the stack order is the one seen, whatever
# its kind. Before, images stood outside the pile at one common z, so a LOWER grid's polygon offset
# covered an image above it (sess2.igmtz: the NDVI grid hid the "ifelse" image). Each raster added
# lands on top of the pile. Measured as the red image's pixels on screen: the grids are gray (and a
# re-shown grid brings its colour bar, so whole frames are not compared).
@testitem "stack order: grids and images share one pile, the higher one is seen" tags=[:gui] begin
	IG = InteractiveGMT; GMT = IG.GMT
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:9, ix in 0:9]; x=[0.0, 9.0], y=[0.0, 9.0])
	f = viz(G; cmap=:gray)
	d = mktempdir()
	pump() = for _ in 1:10; IG._pump_once(); end
	function nred()                                                      # pure-red pixels in the frame
		p = joinpath(d, "f.png");  IG.save_png(f, p);  pump()
		I = GMT.gmtread(p);  v = vec(I.image);  nb = size(I.image, 3);  np = length(v) ÷ nb
		px(i, b) = Int(I.layout[3] == 'P' ? v[(i - 1) * nb + b] : v[(b - 1) * np + i])
		return count(i -> px(i, 1) > 200 && px(i, 2) < 60 && px(i, 3) < 60, 1:np)
	end
	try
		A = zeros(UInt8, 10, 10, 3);  A[:, :, 1] .= 0xff               # solid red, over the grid's extent
		IG._place_image_in_window(f.h, GMT.mat2img(A; x=[0.0, 9.0], y=[0.0, 9.0]), "red"; geographic=false)
		pump()
		add!(f, G; name="top", cmap=:gray)                              # a grid added AFTER the image
		pump()
		setvisible!(f, "top", false);  setvisible!(f, "Surface", false);  setvisible!(f, "red", true);  pump()
		n = nred()
		@test n > 1000                                                  # the image alone: on screen
		setvisible!(f, "Surface", true);  pump()                        # the base grid, LOWER in the pile
		@test nred() >= 0.99 * n                                        # never covers the image
		setvisible!(f, "Surface", false);  setvisible!(f, "top", true);  pump()   # "top", HIGHER in the pile
		@test nred() <= 0.01 * n                                        # covers the image
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "two crops of one image: each its own name and axes; removing one never re-frames the other" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-02: two crops of one Base Map were both "<map> (cropped)", and removing ANY layer released the
	# view pin, so the surviving crop fell back to the base's bounds. Removing the first left the second
	# boxed on the whole map; each survivor must keep its own frame.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	act(h) = (o = zeros(7); ccall(_test_fn(:gmtvtk_active_axes_test), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), h, o); o[2:5])
	click(h, p) = ccall(_test_fn(:gmtvtk_objrow_click_test), Cint, (Ptr{Cvoid}, Cstring), h, p)
	pump() = for _ in 1:5; IG._pump_once(); end
	remove(h, nm) = (r = ccall(IG._fn(:gmtvtk_remove_image_h), Cint, (Ptr{Cvoid}, Cstring), h, nm); pump(); r)
	# a window with an image and two crops of it (the source re-checked between them, as the user does)
	function two_crops()
		I = IG.GMT.mat2img(rand(UInt8, 200, 200, 3); x = [-10.0, 10.0], y = [30.0, 50.0], proj4 = IG.GMT.prj4WGS84)
		h = viz(I).h;  pump()
		IG._on_roi_crop(h, "image_coords", "-8/-2/32/38");  pump()
		click(h, "Image");  pump()
		IG._on_roi_crop(h, "image_coords", "2/8/42/48");  pump()
		return h
	end
	h = two_crops()
	try
		names = [t[2] for t in IG._SCENE_OBJS[h] if t[1] === :image]
		@test names[end-1:end] == ["Image (cropped)", "Image (cropped) 2"]   # never two under one name
		@test act(h) == [2.0, 8.0, 42.0, 48.0]
		@test remove(h, "Image (cropped)") == 1                  # NOT the frame's owner
		@test act(h) == [2.0, 8.0, 42.0, 48.0]                   # the survivor keeps ITS OWN frame
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), h)
	end
	h = two_crops()
	try
		@test click(h, "Image (cropped)") == 1;  pump()          # the first on screen...
		@test click(h, "Image (cropped) 2") == 0;  pump()        # ...the frame's owner off
		@test remove(h, "Image (cropped) 2") == 1                # the frame's OWNER removed
		@test act(h) == [-8.0, -2.0, 32.0, 38.0]                 # the one on screen gets its own frame
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), h)
	end
end

@testitem "swipe: the readout speaks for the half the cursor is in" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	K = 1000.0
	G1 = GMT.mat2grid(fill(Float32(111), 50, 50); x=[K, K + 49], y=[K, K + 49])
	G2 = GMT.mat2grid(fill(Float32(222), 50, 50); x=[K, K + 49], y=[K, K + 49])
	f = viz(G1)
	try
		IG._pump_once()
		IG.add!(f, G2);  IG._pump_once()
		GmtvtkTest.scene_adopt(f.h)
		rd(x, y) = (b = zeros(UInt8, 1024);
		            ccall(GmtvtkTest._test_fn(:gmtvtk_hover_readout_test), Cint,
		                  (Ptr{Cvoid}, Cdouble, Cdouble, Ptr{UInt8}, Cint), f.h, x, y, b, 1024);
		            unsafe_string(pointer(b)))
		zof(m) = (r = match(r"z = (-?[0-9.]+)", m); r === nothing ? NaN : parse(Float64, r[1]))
		@test ccall(GmtvtkTest._test_fn(:gmtvtk_swipe_click_test), Cint, (Ptr{Cvoid},), f.h) == 1
		IG._pump_once()
		zl, zr = zof(rd(K + 10, K + 25)), zof(rd(K + 40, K + 25))
		@test Set([zl, zr]) == Set([111.0, 222.0])        # each half reads ITS layer, not one for both
		@test ccall(GmtvtkTest._test_fn(:gmtvtk_swipe_click_test), Cint, (Ptr{Cvoid},), f.h) == 0
		IG._pump_once()
		@test zof(rd(K + 10, K + 25)) == zof(rd(K + 40, K + 25))   # swipe off: one layer again, all over
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end
