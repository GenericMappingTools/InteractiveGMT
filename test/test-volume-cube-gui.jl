# Volume slices dialog, CUBE MODE: the cube button, the one live axis (checkboxes as radio buttons),
# begin / end, and the block drawn with ALL its faces. Counts are for a 6x5x4 lattice volume.

@testitem "volume slices: cube mode draws a solid block, one live axis, begin / end" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:5; IG._pump_once(); end
	function cube(h, action, arg = 0)
		o = zeros(24)
		ok = ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), h, action, arg, o)
		pump()
		@test ok == 1
		return o
	end
	nx, ny, nz = 6, 5, 4
	M = (x = collect(range(-5.0, 0.0; length = nx)), y = collect(range(40.0, 44.0; length = ny)),
	     depth = [30.0, 20.0, 10.0, 0.0], depth_units = "km",
	     v = Float32[sin(i) + cos(j) + k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "synthetic", var = "dvs",
	     units = "%", long_name = "synthetic cube")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "synthetic dvs");  pump()
		o = cube(e.h, 5)                                    # planes: x, y and z slices
		@test o[1] == 0
		@test o[3] == 74 && o[4] == 47                      # 20+24+30 points, 12+15+20 quads
		# cube mode on: the vertical axis is the live one, begin is checked, begin/end are shown
		o = cube(e.h, 1)
		@test o[1] == 1 && o[2] == 2
		@test o[11] == 4 && o[14] == 4                      # only the z slider live, only z checked
		@test o[12] == 1 && o[13] == 0                      # begin / end visible, begin checked
		@test o[3] == 126 && o[4] == 76                     # all six faces of z-nodes 0..2
		@test o[9] == -120 && o[10] == -40                  # z-nodes 0..2 (-30..-10) at the cube height factor 4
		# the live axis cannot be unchecked
		o = cube(e.h, 2, 2)
		@test o[14] == 4 && o[1] == 1
		# end: from the slider to the end of the volume
		o = cube(e.h, 3, 1)
		@test o[13] == 1 && o[3] == 104 && o[4] == 58
		@test o[9] == -40 && abs(o[10]) < 1e-9
		o = cube(e.h, 3, 0)                                 # begin again
		@test o[13] == 0 && o[3] == 126
		# slider at the first node: a one-node block is one filled face, not nothing
		o = cube(e.h, 4, 2 * 100000 + 0)
		@test o[3] == 30 && o[4] == 20 && o[9] == o[10]
		o = cube(e.h, 4, 2 * 100000 + 2)
		# another axis: Longitude takes over, the z slider goes dead
		o = cube(e.h, 2, 0)
		@test o[2] == 0 && o[11] == 1 && o[14] == 1
		@test o[3] == 112 && o[4] == 66                     # x-nodes 0..3
		o = cube(e.h, 3, 1)
		@test o[3] == 94 && o[4] == 52                      # x-nodes 3..5
		# cube mode off: the three planes are back
		o = cube(e.h, 1)
		@test o[1] == 0 && o[3] == 74 && o[4] == 47
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices: illumination methods 2, 3 and 4 light every slice from its own plane" tags=[:gui] setup=[GmtvtkTest] begin
	# Reported 2026-12-11: methods 2/3/4 on a volume died with "matrix is empty" / "no grid" -- GMT's
	# grdgradient was handed the 3-D model. Each node plane is now lit as the map it is.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:5; IG._pump_once(); end
	report(h) = (o = zeros(24); ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), h, 5, 0, o); o)
	nx, ny, nz = 6, 5, 4
	M = (x = collect(range(-5.0, 0.0; length = nx)), y = collect(range(40.0, 44.0; length = ny)),
	     depth = [30.0, 20.0, 10.0, 0.0], depth_units = "km",
	     v = Float32[sin(2i) * cos(j) + 0.5k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "synthetic", var = "dvs",
	     units = "%", long_name = "synthetic cube")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "synthetic dvs");  pump()
		@test report(e.h)[15] == 0                           # no illum model yet
		for model in (2, 3, 4)
			r = IG._on_hillshade(e.h, "model=$model\ngrid=synthetic dvs\nazim=315\nelev=45")
			pump()
			@test r == 1
			o = report(e.h)
			@test o[15] == o[3] == 74                        # every point of the three planes carries its reflectance
			@test o[16] > 0                                  # ...and it is not flat
		end
		# the cube's faces take the reflectance of the plane they stand on too
		o = zeros(24)
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 1, 0, o);  pump()
		o = report(e.h)
		@test o[15] == o[3] == 126
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 1, 0, o);  pump()
		# Remove illumination: every plane's light is off again
		@test IG._on_hillshade(e.h, "model=10\ngrid=synthetic dvs") == 1
		pump()
		@test report(e.h)[15] == 0
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "illumination dialog: the X closes it for good, the next one comes back as it was" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-11: the X used to PARK the dialog as a handle in Scene Objects. It goes away now, and what it
	# showed (method, azimuth, ...) is what the next one opens on.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:5; IG._pump_once(); end
	function illum(h, action, text = "")
		o = zeros(3)
		ok = ccall(_test_fn(:gmtvtk_illum_dialog_test), Cint, (Ptr{Cvoid}, Cint, Cstring, Ptr{Cdouble}), h, action, text, o)
		pump()
		@test ok == 1
		return o
	end
	e = iview()
	try
		pump()
		o = illum(e.h, 1)
		@test o[1] == 1 && o[2] == 0
		illum(e.h, 2, "123")
		o = illum(e.h, 3)                                    # the X
		@test o[1] == 0                                      # gone, not hidden
		@test o[2] == 0                                      # ...and not parked
		o = illum(e.h, 1)                                    # recalled
		@test o[1] == 1 && o[3] == 123                       # remembers where the light was aimed
		illum(e.h, 3)
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices: the globe shows the horizontal slice on the surface, the vertical ones beneath it" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-11: a volume in Globe (orthographic) mode drew nothing (its depth in km was taken for a
	# radius of the 57-unit globe, and the camera framed the empty placeholder). Now the active horizontal
	# slice IS the map, and the Longitude / Latitude slices are sections from the surface down at the
	# Earth's own scale.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:8; IG._pump_once(); end
	function cube(h, action, arg = 0)
		o = zeros(24)
		ok = ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), h, action, arg, o)
		pump()
		@test ok == 1
		return o
	end
	nx, ny, nz = 13, 7, 8
	M = (x = collect(range(-180.0, 180.0; length = nx)), y = collect(range(-90.0, 90.0; length = ny)),
	     depth = collect(range(700.0, 0.0; length = nz)), depth_units = "km",
	     v = Float32[sind(3i) * cosd(8j) + 0.1k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "g", var = "dvs",
	     units = "%", long_name = "g")
	R = 180 / pi                                            # the globe's radius: one Earth radius
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "gvol");  pump()
		flat = cube(e.h, 5)
		@test flat[10] == 0 && flat[9] == -2800             # flat view: z is the depth times the cube height factor (4)
		@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), e.h, 2) == 1
		pump()
		g = cube(e.h, 5)
		@test g[18] ≈ R rtol = 1e-3                         # the surface: the horizontal slice, and the tops of the sections
		@test g[17] ≈ R * (1 - 4 * 700 / 6371) rtol = 1e-3  # 700 km down at the Earth's scale, times the layer's own VE (4 by default)
		# only the horizontal slice: a shell of nothing but the map, ON the surface
		cube(e.h, 2, 0);  cube(e.h, 2, 1)                   # Longitude and Latitude slices off
		h = cube(e.h, 5)
		@test h[17] ≈ R * (1 - 300 / 6371) rtol = 1e-3     # the horizontal slice stands at ITS OWN depth (300 km), not on the surface
		@test h[18] ≈ R * (1 - 300 / 6371) rtol = 1e-3
		# the vertical ones alone: sections, no map
		cube(e.h, 2, 2);  cube(e.h, 2, 0)                   # horizontal off, Longitude on
		v = cube(e.h, 5)
		@test v[17] < 0.95R
		@test v[18] ≈ R rtol = 1e-3
		# back to the flat view: the planes carry their own depth again
		@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), e.h, 0) == 1
		pump()
		back = cube(e.h, 5)
		@test back[9] == -2800
		@test back[10] <= 0
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "File > Recent Files never outgrows the screen" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-11: forty stored files make a list taller than the screen; the menu shows the newest that fit.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	e = iview()
	try
		for _ in 1:5; IG._pump_once(); end
		for n in (3, 40)
			o = zeros(3)
			@test ccall(_test_fn(:gmtvtk_recent_menu_test), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}), e.h, n, o) == 1
			@test o[1] <= o[2]                              # the menu fits under the icons row, above the screen's bottom
			n == 3 && @test o[3] == 3                       # a short list is shown whole
			n == 40 && @test 1 <= o[3] <= 40
		end
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices: cut-away takes a box out and draws what it exposes" tags=[:gui] setup=[GmtvtkTest] begin
	# The figure of a globe with a wedge removed: three faces of the hole + the top map around it.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:8; IG._pump_once(); end
	function cube(h, action, arg = 0)
		o = zeros(24)
		ok = ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), h, action, arg, o)
		pump()
		@test ok == 1
		return o
	end
	nx, ny, nz = 6, 5, 4
	M = (x = collect(range(-5.0, 0.0; length = nx)), y = collect(range(40.0, 44.0; length = ny)),
	     depth = [30.0, 20.0, 10.0, 0.0], depth_units = "km",
	     v = Float32[sin(i) + cos(j) + k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "synthetic", var = "dvs",
	     units = "%", long_name = "synthetic cube")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "synthetic dvs");  pump()
		o = cube(e.h, 6)                                    # cut-away on: sliders at x=3, y=2, z=2, the end sides removed
		@test o[19] == 1 && o[1] == 0
		@test o[11] == 7                                    # all three sliders live
		@test o[3] == 50 && o[4] == 24                      # 3 walls + the top map around the footprint
		o = cube(e.h, 3, 0)                                 # begin on the live axis (z) : the part BELOW the slider goes instead
		@test o[3] > 0
		o = cube(e.h, 1)                                    # the cube button takes over: cut-away off
		@test o[19] == 0 && o[1] == 1
		o = cube(e.h, 1)                                    # ...and back to the planes
		@test o[1] == 0 && o[3] == 74 && o[4] == 47
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices on the globe keep their baked illumination (not white, not lost)" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-11: on the globe every method that bakes colours (all but method 1) lost them: the refill of
	# the planes replaced the mapper input while the globe's filter was still wearing the old planes, so the
	# bake went into polydata nobody drew and the mapper asked for a colour array that was not there.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:8; IG._pump_once(); end
	function report(h)
		o = zeros(24)
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), h, 5, 0, o)
		return o
	end
	nx, ny, nz = 13, 7, 8
	M = (x = collect(range(-180.0, 180.0; length = nx)), y = collect(range(-90.0, 90.0; length = ny)),
	     depth = collect(range(700.0, 0.0; length = nz)), depth_units = "km",
	     v = Float32[sind(3i) * cosd(8j) + 0.1k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "g", var = "dvs",
	     units = "%", long_name = "g")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "gvol");  pump()
		@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), e.h, 2) == 1
		pump()
		for model in (2, 3, 4, 5, 7, 6)                     # ends on 6, a look that bakes (7 here is the PBR render)
			IG._on_hillshade(e.h, "model=$model\ngrid=gvol\nazim=315\nelev=45")
			pump()
			model == 7 || @test report(e.h)[20] == 1        # the baked colours are what the mapper draws
		end
		# a slider move re-fills the planes: the colours must follow
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 2 * 100000 + 3, zeros(24))
		pump()
		@test report(e.h)[20] == 1
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices: the Opacity slider drives the Earth picture; no solid shell covers it" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-11 the globe carried a translucent shell tinted by the dialog's Opacity slider. 2026-12-14: the slider now sets the opacity
	# of the BASE MAP (the Earth's picture) on the Cartesian display and on the globe alike; the solid blue shell it used to tint covered
	# that picture completely at high opacity, so it is never drawn. The slider's value is still the window's (Scene::earthOpacity).
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:8; IG._pump_once(); end
	function cube(h, action, arg = 0)
		o = zeros(24)
		ok = ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), h, action, arg, o)
		pump()
		@test ok == 1
		return o
	end
	nx, ny, nz = 13, 7, 8
	M = (x = collect(range(-180.0, 180.0; length = nx)), y = collect(range(-90.0, 90.0; length = ny)),
	     depth = collect(range(700.0, 0.0; length = nz)), depth_units = "km",
	     v = Float32[sind(3i) * cosd(8j) + 0.1k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "g", var = "dvs",
	     units = "%", long_name = "g")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "gvol");  pump()
		@test cube(e.h, 5)[21] == 0                         # flat view: no shell
		@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), e.h, 2) == 1
		pump()
		o = cube(e.h, 5)
		@test o[21] == 0                                    # on the globe: still no shell -- the Earth picture is the Base map
		# the slider at 99 % through the dialog's own widget (the production call, not the cube hook: moving the slider adds the Base
		# map picture to the window, which reallocates the layer list the hook holds a pointer into): nothing solid hides the picture
		@test ccall(IG._fn(:gmtvtk_volume_dialog_opacity_h), Cint, (Ptr{Cvoid}, Cint), e.h, 99) == 1
		pump()
		o = cube(e.h, 5)
		@test o[21] == 0
		o = cube(e.h, 7)                                    # the sphere button toggles nothing visible
		@test o[21] == 0
		@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), e.h, 0) == 1
		pump()
		@test cube(e.h, 5)[21] == 0                         # back to the flat view: none either
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices: the readout gives geographic coordinates, depth and the model's VALUE, never a colour" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-11: hovering a volume read "rgb = r g b" (the pixel's colour). It now reads lon, lat, depth and the value.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:8; IG._pump_once(); end
	nx, ny, nz = 13, 7, 8
	M = (x = collect(range(-180.0, 180.0; length = nx)), y = collect(range(-90.0, 90.0; length = ny)),
	     depth = collect(range(700.0, 0.0; length = nz)), depth_units = "km",
	     v = Float32[sind(3i) * cosd(8j) + 0.1k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "g", var = "dvs",
	     units = "%", long_name = "g")
	function hover(h, x, y)
		buf = zeros(UInt8, 256)
		n = ccall(_test_fn(:gmtvtk_hover_readout_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Ptr{UInt8}, Cint), h, x, y, buf, 256)
		return String(buf[1:min(n, 255)])
	end
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "gvol");  pump()
		@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), e.h, 2) == 1
		pump()
		i, j = 8, 5                                          # lon 30, lat 30
		msg = hover(e.h, M.x[i], M.y[j])
		@test !occursin("rgb", msg)
		lon = parse(Float64, match(r"x = (-?[0-9.]+)", msg).captures[1])      # the picker is good to a fraction of a degree
		lat = parse(Float64, match(r"y = (-?[0-9.]+)", msg).captures[1])
		@test abs(lon - 30) < 4 && abs(lat - 30) < 4        # the slice stands 300 km down, so the cursor ray meets it a little off the surface point
		dep = parse(Float64, match(r"Depth = (-?[0-9.]+)", msg).captures[1])
		@test abs(dep - 300) < 2                             # the horizontal slice's own depth (the slider)
		ii = argmin(abs.(M.x .- lon));  jj = argmin(abs.(M.y .- lat))
		want = sind(3ii) * cosd(8jj) + 0.1 * 5               # the model at the node the cursor is on, at that depth
		got = parse(Float64, match(r"dvs \(%\) = (-?[0-9.]+)", msg).captures[1])
		@test got ≈ want atol = 1e-3
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end
