# Volume slices dialog, TRUE VOLUME: the whole volume ray cast, on the flat view and on the globe.

@testitem "true volume: drawn on the flat view and on the globe, slices back when it is off" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:8; IG._pump_once(); end
	function solid(h, action = 0, arg = 0)
		o = zeros(9)
		ok = ccall(_test_fn(:gmtvtk_volume_solid_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}), h, action, arg, o)
		pump()
		@test ok == 1
		return o
	end
	mode(h, m) = (@test ccall(IG._fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), h, m) == 1; pump())
	nx, ny, nz = 37, 19, 8
	# the first layer is the DEEPEST one, as in many Earth models
	M = (x = collect(range(-180.0, 180.0; length = nx)), y = collect(range(-90.0, 90.0; length = ny)),
	     depth = collect(range(700.0, 50.0; length = nz)), depth_units = "km",
	     v = Float32[sind(3i) * cosd(8j) + 0.1k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "g", var = "dvs",
	     units = "%", long_name = "g")
	e = iview()
	try
		pump()
		IG._push_volume(e.h, M, "tvol");  pump()
		@test solid(e.h)[1] == 0 && solid(e.h)[2] == 0      # opens as slices, nothing ray cast
		solid(e.h, 1)
		o = solid(e.h)
		@test o[1] == 1 && o[2] == 1 && o[4] == 0
		@test o[3] > 500                                    # it IS on screen
		@test minimum(M.v) <= o[6] < o[7] <= maximum(M.v)   # the starting range comes from the data
		@test o[8] ≈ o[9]                                   # clamped lines stand on the TOP layer, not on the first one
		# The table VTK makes out of the opacity curve is as wide as its closest pair of points asks for: too close,
		# and it warns in a window of its own (2026-12-26). Wherever the sliders stand.
		for (lo, hi) in ((0, 0), (0, 1), (500, 500), (1000, 0), (1000, 1000), (0, 1000))
			solid(e.h, 2, lo);  solid(e.h, 3, hi)
			@test solid(e.h)[5] >= 63.9
		end
		solid(e.h, 4, 90)
		@test solid(e.h)[3] > 500
		# the globe: another mapper, same volume
		mode(e.h, 2)
		g = solid(e.h)
		@test g[1] == 1 && g[2] == 1 && g[4] == 1
		@test g[3] > 500
		@test g[8] ≈ g[9]
		mode(e.h, 0)                                        # and back
		b = solid(e.h)
		@test b[1] == 1 && b[2] == 1 && b[4] == 0 && b[3] > 500
		solid(e.h, 1)                                       # off: the slices again
		o = solid(e.h)
		@test o[1] == 0 && o[2] == 0
		@test o[3] > 500
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end
