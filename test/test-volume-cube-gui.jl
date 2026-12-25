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
		ccall(_test_fn(:gmtvtk_volume_ve_test), Cint, (Ptr{Cvoid}, Cdouble), e.h, 1.0e-6);  pump()   # the gizmo at its floor: the horizontal layer flat, to check where it stands
		@test ccall(IG._fn(:gmtvtk_volume_slice_at_h), Cint, (Ptr{Cvoid}, Cstring, Cint), e.h, "synthetic dvs", 2) == nz - 1   # a volume opens with its depth slice at the top
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 2 * 100000 + nz ÷ 2, zeros(24));  pump()   # the depth slice opens at the top: this check stands it in the middle
		o = cube(e.h, 5)                                    # planes: x, y and z slices
		@test o[1] == 0
		@test o[3] == 74 && o[4] == 47                      # 20+24+30 points, 12+15+20 quads
		# cube mode on: the vertical axis is the live one, begin is checked, begin/end are shown
		o = cube(e.h, 1)
		@test o[1] == 1 && o[2] == 2
		@test o[11] == 4 && o[14] == 4                      # only the z slider live, only z checked
		@test o[12] == 1 && o[13] == 0                      # begin / end visible, begin checked
		@test o[3] == 148 && o[4] == 94                     # it starts at the TOPMOST layer, wherever the slider was: the whole block
		@test o[9] == -120 && abs(o[10]) < 1e-9
		@test ccall(IG._fn(:gmtvtk_volume_slice_at_h), Cint, (Ptr{Cvoid}, Cstring, Cint), e.h, "synthetic dvs", 2) == nz - 1
		o = cube(e.h, 4, 2 * 100000 + 2)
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
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 2 * 100000 + nz ÷ 2, zeros(24));  pump()   # the depth slice opens at the top: this check stands it in the middle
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
		@test o[15] == o[3] == 148                          # the whole block: the cube starts at the topmost layer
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
		ccall(_test_fn(:gmtvtk_volume_ve_test), Cint, (Ptr{Cvoid}, Cdouble), e.h, 1.0e-6);  pump()   # the gizmo at its floor: the horizontal layer flat, to check where it stands
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 2 * 100000 + nz ÷ 2, zeros(24));  pump()   # the depth slice opens at the top: this check stands it in the middle
		flat = cube(e.h, 5)
		@test flat[10] == 0 && flat[9] == -2800             # flat view: z is the depth times the cube height factor (4)
		@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), e.h, 2) == 1
		pump()
		g = cube(e.h, 5)
		@test g[18] ≈ R rtol = 1e-3                         # the surface: the horizontal slice, and the tops of the sections
		@test g[17] ≈ R * (1 - 700 / 6371) rtol = 1e-3      # 700 km down at the Earth's true scale: the cube's height does not enter
		@test ccall(_test_fn(:gmtvtk_volume_height_test), Cint, (Ptr{Cvoid}, Cdouble), e.h, 2.0) == 1;  pump()
		@test cube(e.h, 5)[17] ≈ g[17] rtol = 1e-6
		@test ccall(_test_fn(:gmtvtk_volume_height_test), Cint, (Ptr{Cvoid}, Cdouble), e.h, 4.0) == 1;  pump()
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
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 2 * 100000 + nz ÷ 2, zeros(24));  pump()   # the depth slice opens at the top: this check stands it in the middle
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
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 2 * 100000 + nz ÷ 2, zeros(24));  pump()   # the depth slice opens at the top: this check stands it in the middle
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

@testitem "volume slices: in the flat views the horizontal slice stands at its own height times the cube height factor" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-18: a cube's horizontal slice was left out of the cube-height stretch, so with layers 50..350 and the
	# default factor 4 the box spanned 200..1400 and the mid slice (z = 200) sat on the bottom of it.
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
	height(h, hk) = (ok = ccall(_test_fn(:gmtvtk_volume_height_test), Cint, (Ptr{Cvoid}, Cdouble), h, hk); pump(); @test ok == 1)
	function hover(h, x, y)
		buf = zeros(UInt8, 256)
		n = ccall(_test_fn(:gmtvtk_hover_readout_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Ptr{UInt8}, Cint), h, x, y, buf, 256)
		return String(buf[1:min(n, 255)])
	end
	nx, ny, nz = 9, 6, 7
	zc = collect(50.0:50.0:350.0)                          # a non-depth axis (a cube's own layers), drawn up
	M = (x = collect(1.0:nx), y = collect(1.0:ny), depth = -zc, depth_units = "",
	     v = Float32[i + j + 10k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "c", var = "layer", units = "", long_name = "")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "cvol"; zaxis = ("Layer", "", false));  pump()
		ccall(_test_fn(:gmtvtk_volume_ve_test), Cint, (Ptr{Cvoid}, Cdouble), e.h, 1.0e-6);  pump()   # the gizmo at its floor: the horizontal layer flat, to check where it stands
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 2 * 100000 + nz ÷ 2, zeros(24));  pump()   # the depth slice opens at the top: this check stands it in the middle
		all3 = cube(e.h, 5)
		@test all3[9] ≈ 4 * 50 && all3[10] ≈ 4 * 350         # the sections: the box is 200..1400
		cube(e.h, 2, 0);  cube(e.h, 2, 1)                    # Longitude and Latitude slices off: the horizontal one alone
		h = cube(e.h, 5)
		@test h[9] ≈ 4 * 200 && h[10] ≈ 4 * 200              # the middle layer (200) stands in the MIDDLE of that box, at 800
		height(e.h, 2.0)                                     # the height handle's drag
		h2 = cube(e.h, 5)
		@test h2[9] ≈ 2 * 200 && h2[10] ≈ 2 * 200
		cube(e.h, 2, 0);  cube(e.h, 2, 1)                    # Longitude and Latitude back on
		a2 = cube(e.h, 5)
		@test a2[9] ≈ 2 * 50 && a2[10] ≈ 2 * 350
		cube(e.h, 2, 0);  cube(e.h, 2, 1)                    # horizontal alone again, to read it
		msg = hover(e.h, 4.5, 3.0)                           # the cursor ray meets the slice: its depth is its own (200), not times the factor
		m = match(r"Layer = (-?[0-9.]+)", msg)
		@test m !== nothing && abs(parse(Float64, m.captures[1]) - 200) < 1
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
	# an Earth model in the flat view: depth 700..0 km, the horizontal slice at index 4 = 300 km down
	nx, ny, nz = 13, 7, 8
	E = (x = collect(range(-180.0, 180.0; length = nx)), y = collect(range(-90.0, 90.0; length = ny)),
	     depth = collect(range(700.0, 0.0; length = nz)), depth_units = "km",
	     v = Float32[sind(3i) * cosd(8j) + 0.1k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "g", var = "dvs",
	     units = "%", long_name = "g")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, E, "evol");  pump()
		ccall(_test_fn(:gmtvtk_volume_ve_test), Cint, (Ptr{Cvoid}, Cdouble), e.h, 1.0e-6);  pump()   # the gizmo at its floor: the horizontal layer flat, to check where it stands
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 2 * 100000 + nz ÷ 2, zeros(24));  pump()   # the depth slice opens at the top: this check stands it in the middle
		cube(e.h, 2, 0);  cube(e.h, 2, 1)
		h = cube(e.h, 5)
		@test h[9] ≈ -4 * 300 && h[10] ≈ -4 * 300           # 300 km down at the cube height factor, as the sections beside it
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices: the z-positive-down tick turns the cube, its Z axis and its readout over" tags=[:gui] setup=[GmtvtkTest] begin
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
	function hover(h, x, y)
		buf = zeros(UInt8, 256)
		n = ccall(_test_fn(:gmtvtk_hover_readout_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Ptr{UInt8}, Cint), h, x, y, buf, 256)
		return String(buf[1:min(n, 255)])
	end
	nx, ny, nz = 9, 6, 7
	zc = collect(50.0:50.0:350.0)
	M = (x = collect(1.0:nx), y = collect(1.0:ny), depth = -zc, depth_units = "",
	     v = Float32[i + j + 10k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "c", var = "layer", units = "", long_name = "")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "cvol"; zaxis = ("Layer", "", false));  pump()
		ccall(_test_fn(:gmtvtk_volume_ve_test), Cint, (Ptr{Cvoid}, Cdouble), e.h, 1.0e-6);  pump()   # the gizmo at its floor: the horizontal layer flat, to check where it stands
		ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 2 * 100000 + nz ÷ 2, zeros(24));  pump()   # the depth slice opens at the top: this check stands it in the middle
		up = cube(e.h, 5)
		@test up[23] == 0                                     # a cube's own layers: positive up
		@test up[9] ≈ 4 * 50 && up[10] ≈ 4 * 350
		frame() = (o = zeros(24); ok = ccall(_test_fn(:gmtvtk_volume_frame_test), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), e.h, o); pump(); @test ok == 1; o)
		f0 = frame()
		@test f0[1:6] ≈ f0[7:12] rtol = 1e-6                  # the axes box IS the volume's box
		@test f0[18] < f0[19]                                  # positive up: the smallest Z number stands lower than the largest
		dn = cube(e.h, 11)                                    # tick "z positive down"
		@test dn[23] == 1
		@test dn[9] ≈ -4 * 350 && dn[10] ≈ -4 * 50           # the same cube, drawn the other way up
		f1 = frame()
		@test f1[1:6] ≈ f1[7:12] rtol = 1e-6                  # the axes box followed it: the slices are INSIDE the axes
		@test f1[5] < 0 && f1[6] < 0
		@test f1[16] > 0                                       # the Z numbers are depths (positive) ...
		@test f1[18] > f1[19]                                  # ... growing DOWNWARDS: the smallest stands higher than the largest
		tc = cube(e.h, 1)                                     # turned over, the topmost layer is the FIRST node: the cube starts there, whole
		@test tc[9] ≈ -4 * 350 && tc[10] ≈ -4 * 50 && tc[3] > 2 * nx * ny
		@test ccall(IG._fn(:gmtvtk_volume_slice_at_h), Cint, (Ptr{Cvoid}, Cstring, Cint), e.h, "cvol", 2) == 0
		cube(e.h, 1);  cube(e.h, 4, 2 * 100000 + nz ÷ 2)
		cube(e.h, 2, 0);  cube(e.h, 2, 1)                     # the horizontal slice alone
		@test cube(e.h, 5)[9] ≈ -4 * 200                      # the middle layer, 200, now 800 below the top of the box
		ccall(IG._fn(:gmtvtk_set_view_azel_h), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble, Cdouble, Cdouble),
		      e.h, 0.0, 90.0, 0.0, -1.0, Cint(0), 0.0, 0.0, 0.0);  pump()      # straight down: the cursor's ray meets the horizontal slice, not a vertical one in front of it
		m = match(r"Layer = (-?[0-9.]+)", hover(e.h, 4.5, 3.0))
		@test m !== nothing && parse(Float64, m.captures[1]) ≈ 200   # the readout still says 200, not -200
		cube(e.h, 2, 0);  cube(e.h, 2, 1)
		back = cube(e.h, 11)                                  # untick: positive up again
		@test back[23] == 0 && back[9] ≈ 4 * 50 && back[10] ≈ 4 * 350
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices: a tomography cube opens z positive down, any other cube positive up" tags=[:unit] begin
	IG = InteractiveGMT
	@test IG._vol_is_tomography("Zhao et al. P-wave tomography of the Alps", "")
	@test IG._vol_is_tomography("dVp", "P-wave velocity perturbation")
	@test IG._vol_is_tomography("x", "y"; unit3 = "km")
	@test !IG._vol_is_tomography("Sea surface temperature", "daily"; unit3 = "days")
	@test !IG._vol_is_tomography("Rainfall", "")
end

@testitem "volume slices: Volume slices… on a tomography cube in memory opens z positive down" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:8; IG._pump_once(); end
	function report(h)
		o = zeros(24)
		ok = ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), h, 5, 0, o)
		pump()
		@test ok == 1
		return o
	end
	A = Float32[x + y + 10z for y in 1:6, x in 1:9, z in 1:7]
	# (title, z_unit, expected): the third is the El-Sharkawy MeRE2020 cube as GMT.jl reads it -- a title that names no
	# method, and the nodes' own quantity only in z_unit
	for (title, zu, down) in (("P-wave tomography of the Alps", "", true), ("Daily rainfall", "", false),
	                          ("The Slab Puzzle of the Alpine-Mediterranean Region", "Shear wave velocity [km.s-1]", true))
		C = GMT.mat2grid(A, x = collect(1.0:9), y = collect(1.0:6), v = collect(range(50.0, 350.0; length = 7)))
		C.title = title * "\0"^8                              # a header title is a NUL-padded buffer
		C.z_unit = zu
		f = iview(C);  pump()
		try
			IG._on_cube_volume(f.h, title);  pump()
			az = zeros(3);  ccall(IG._fn(:gmtvtk_get_view_azel_h), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), f.h, az)
			# From bearing 200, south-south-west: north is away from the user. gmtvtk_get_view_azel_h counts from the SOUTH
			# towards east (0 = from the south, 180 = from the north), so bearing 200 reads 180 - 200 = 340 there.
			@test mod(az[1], 360.0) ≈ 340.0 atol = 0.5
			@test az[2] < 85.0                                 # ... and is a 3-D view, not the top-down map
			fr = zeros(24);  ccall(_test_fn(:gmtvtk_volume_frame_test), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), f.h, fr)
			@test fr[20] == 0                                  # the dialog opened on screen, not parked
			ccall(_test_fn(:gmtvtk_volume_ve_test), Cint, (Ptr{Cvoid}, Cdouble), f.h, 1.0e-6);  pump()   # the gizmo at its floor: the horizontal layer flat, to check where it stands
			o = report(f.h)
			@test o[23] == (down ? 1 : 0)                     # the tick as the volume opened
			@test (o[10] < 0) == down                         # down: the box lies below zero
			@test o[9] ≈ (down ? -4 * 350 : 4 * 50) && o[10] ≈ (down ? -4 * 50 : 4 * 350)
			@test o[24] == (down ? 1 : 0)                     # the Surface row: an Earth-scale depth (unit km, here taken for GMT.jl's unset "v") is an Earth model, a layer axis is not
		finally
			ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
		end
	end
end

@testitem "volume slices: the gizmo exaggerates the horizontal layer as a grid's relief, in every mode" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-25: the gizmo did nothing in cube mode, nothing below 1, and a small part of a grid's relief above it.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:5; IG._pump_once(); end
	function cube(h, action, arg = 0)
		o = zeros(24)
		@test ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), h, action, arg, o) == 1
		pump()
		return o
	end
	ve(h, v) = (@test ccall(_test_fn(:gmtvtk_volume_ve_test), Cint, (Ptr{Cvoid}, Cdouble), h, v) == 1; pump(); cube(h, 5))
	nx, ny, nz = 13, 7, 8
	M = (x = collect(range(-60.0, 60.0; length = nx)), y = collect(range(-30.0, 30.0; length = ny)),
	     depth = collect(range(700.0, 0.0; length = nz)), depth_units = "km",
	     v = Float32[sind(30i) * cosd(20j) for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "g", var = "dvs",
	     units = "%", long_name = "g")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "gvol");  pump()
		born = cube(e.h, 5)
		for (enter, leave) in ((5, 5), (1, 1), (6, 6))         # the planes, the cube, the cut-away
			enter == 5 || cube(e.h, enter)
			flat, half, one, two = ve(e.h, 1.0e-6), ve(e.h, 0.5), ve(e.h, 1.0), ve(e.h, 2.0)
			@test abs(flat[10]) < 1e-6
			# VE 1 is a grid's: a tenth of the width. The depth span times its own scale is a tenth of the width too, so 700.
			@test one[10] ≈ 700 rtol = 0.05
			@test half[10] ≈ one[10] / 2 rtol = 1e-3
			@test two[10] ≈ 2 * one[10] rtol = 1e-3
			@test flat[9] == half[9] == one[9] == two[9] == (enter == 6 ? 0 : -2800)         # the cube's own height is the cone's, not the gizmo's
			leave == 5 || cube(e.h, leave)
		end
		one = ve(e.h, 1.0)[10]
		@test born[10] ≈ 0.1one rtol = 1e-3                     # a volume opens LOW (user order, 2026-12-25)
		@test ccall(_test_fn(:gmtvtk_volume_height_test), Cint, (Ptr{Cvoid}, Cdouble), e.h, 2.0) == 1;  pump()
		o = cube(e.h, 5)
		@test o[9] == -1400 && o[10] ≈ one                 # and the cone does not touch the layer's relief
		# on the globe: a grid's relief there, 2 % of the radius at VE 1
		@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), e.h, 2) == 1;  pump()
		R = 180 / pi
		@test ve(e.h, 1.0)[18] ≈ 1.02R rtol = 2e-3
		@test ve(e.h, 3.0)[18] ≈ 1.06R rtol = 4e-3
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices: ambient occlusion and cast shadows act on every plane, with methods 1 and 7" tags=[:gui] setup=[GmtvtkTest] begin
	# 2026-12-25: neither did anything on a volume: the bake skipped its planes, method 1's switches were never read there,
	# and the occlusion radius was the empty launcher's.
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:5; IG._pump_once(); end
	kv(h, s) = (ccall(IG._fn(:gmtvtk_apply_scene_state), Cvoid, (Ptr{Cvoid}, Cstring), h, ";" * s * ";"); pump())
	function shade(h)
		o = zeros(5)
		@test ccall(_test_fn(:gmtvtk_volume_shade_test), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), h, o) == 1
		return o
	end
	nx, ny, nz = 61, 31, 21
	M = (x = collect(range(-60.0, 60.0; length = nx)), y = collect(range(-30.0, 30.0; length = ny)),
	     depth = collect(range(700.0, 0.0; length = nz)), depth_units = "km",
	     v = Float32[sind(24i) * cosd(24j) * cosd(36k) for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "g", var = "dvs",
	     units = "%", long_name = "g")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "gvol");  pump()
		@test shade(e.h)[3 + 1] == 0                            # a model alone in its window opens without occlusion
		b = zeros(UInt8, 2000)
		ccall(IG._fn(:gmtvtk_layer_pbr), Cint, (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Cint), e.h, "gvol", b, 2000)
		R = parse(Float64, match(r"ssaor=([^;]+)", unsafe_string(pointer(b)))[1])
		@test 10 < R < 20                                       # a tenth of the drawn diagonal, not of the 1x1 launcher
		for (method, ao, sh) in ((7, "bakeao", "bakeshadows"), (1, "ssao", "shadows"))
			method == 1 && kv(e.h, join(["lk_$t=1,0,60,45,2,0.3,1,0,0" for t in 1:4], ";"))
			kv(e.h, "sunel=20")
			for mode in (0, 1, 6)                               # the planes, the cube, the cut-away
				mode == 0 || (@test ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, mode, 0, zeros(24)) == 1; pump())
				# the cut-away opens with its floor at the top: take it down, so the hole has walls
				mode == 6 && (@test ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, 4, 200008, zeros(24)) == 1; pump())
				kv(e.h, "$ao=0;$sh=0");  none = shade(e.h)
				kv(e.h, "$ao=1;$sh=0");  occ  = shade(e.h)
				kv(e.h, "$ao=0;$sh=1");  shad = shade(e.h)
				kv(e.h, "$ao=0;$sh=0");  back = shade(e.h)
				@test occ[1] < none[1] - 3 && occ[3] < none[3] - 3       # darker, on the horizontal layer and on the walls
				@test shad[1] < none[1] - 3 && shad[3] < none[3] - 3
				@test back[1] == none[1] && back[3] == none[3]           # and off is off
				mode == 0 || (ccall(_test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), e.h, mode, 0, zeros(24)); pump())
			end
		end
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "volume slices: coastlines stay on the layer when a second model is opened" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:5; IG._pump_once(); end
	model(depth, f) = (x = collect(range(-5.0, 0.0; length = 6)), y = collect(range(40.0, 44.0; length = 5)), depth = depth, depth_units = "km",
	            v = Float32[f * (sin(i) + cos(j) + k) for i in 1:6, j in 1:5, k in 1:4][:], title = "t", var = "dvs", units = "%", long_name = "dvs")
	level(h, nm) = (o = zeros(2); @test ccall(_test_fn(:gmtvtk_volume_level_test), Cint, (Ptr{Cvoid}, Cstring, Ptr{Cdouble}), h, nm, o) == 1; o)
	function line(h)
		b = zeros(UInt8, 2048)
		n = ccall(_test_fn(:gmtvtk_overlay_probe_test), Cint, (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Cint), h, "Coastlines", b, 2048)
		d = Dict(split(p, '=')[1] => parse(Float64, split(p, '=')[2]) for p in split(String(b[1:n]), ';'))
		return [d["bz0"], d["bz1"]]
	end
	flat(h) = (ccall(_test_fn(:gmtvtk_volume_ve_test), Cint, (Ptr{Cvoid}, Cdouble), h, 1.0e-6); pump())
	A, B = model([400.0, 300.0, 200.0, 100.0], 1), model([600.0, 400.0, 200.0, 50.0], 0.01)
	alone = iview();  e = iview()
	try
		pump();  IG._push_volume(alone.h, B, "B");  pump()
		IG._push_volume(e.h, A, "A");  pump()
		IG._add_geo_overlay(e.h, IG.GMT.mat2ds([-4.5 40.5; -2.0 42.0; -0.5 43.5]); name = "Coastlines");  pump()
		flat(e.h)
		@test line(e.h) ≈ fill(level(e.h, "A")[2], 2)
		ccall(_test_fn(:gmtvtk_volume_height_test), Cint, (Ptr{Cvoid}, Cdouble), e.h, 1.5);  pump()		# the first model's own height
		zA = level(e.h, "A")
		@test line(e.h) ≈ fill(zA[2], 2)
		IG._push_volume(e.h, B, "B");  pump()
		@test level(e.h, "B") ≈ level(alone.h, "B")			# a second model is drawn as it is when alone
		lo, hi = line(e.h)									# on its relief
		@test level(e.h, "B")[1] < lo <= hi <= level(e.h, "B")[2] + 1e-9
		flat(e.h)
		@test line(e.h) ≈ fill(level(e.h, "B")[2], 2)
		IG._adopt_new_element(e.h, "A", IG.GMT.mat2ds([-5.0 40.0 -400.0; 0.0 44.0 -100.0]));  pump()		# the first one again
		@test level(e.h, "A") ≈ zA && line(e.h) ≈ fill(zA[2], 2)
	finally
		foreach(f -> ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h), (alone, e))
	end
end
