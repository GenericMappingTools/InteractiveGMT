# 'c' in a window with Gaussian splats: the view turns around the blob under the pointer. The key reads the
# REAL cursor, so the window is on screen for the presses and this file runs alone (runparallel.jl).
@testitem "splat: c puts the rotation centre on the blob under the pointer" tags=[:gui, :mesh] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	include(joinpath(@__DIR__, "ve_helpers.jl"))
	T = GmtvtkTest._test_fn
	focal(h) = (o = zeros(6); ccall(T(:gmtvtk_camera_get_test), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), h, o); o[4:6])
	function press_c(h, p)
		@test ccall(T(:gmtvtk_cursor_at_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble), h, p[1], p[2], p[3]) == 1
		ccall(T(:gmtvtk_view_key_test), Cint, (Ptr{Cvoid}, Cint), h, Int('C'));  ve_pump(5)
		return focal(h)
	end
	hide = T(:gmtvtk_hide_windows_test)
	was = ccall(hide, Cint, (Cint,), 0)
	mktempdir() do dir
		path = joinpath(dir, "walls.splat")                         # two walls, x-y (y DOWN) at z = -1 and 1
		open(path, "w") do io
			for z in (-1, 1), x in -1:0.1:1, y in -1:0.1:1
				write(io, Float32[x, y, z, 0.06, 0.06, 0.06], UInt8[200, 90, 0, 255], UInt8[255, 128, 128, 128])
			end
		end
		try
			for open_window in (() -> iview(), () -> iview(IG.GMT.peaks()))
				f = open_window()
				try
					ve_pump();  IG._on_drop(f.h, path);  ve_pump()
					for (az, wall) in ((0.0, -1.0), (180.0, 1.0))        # the wall seen, whichever side
						ccall(IG._fn(:gmtvtk_set_view_azel_h), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble, Cdouble, Cdouble),
						      f.h, az, 5.0, 4.0, 0.0, 1, 0.0, 0.0, 0.0);  ve_pump()
						c = press_c(f.h, (0.5, wall, 0.4))
						@test isapprox(c, [0.5, wall, 0.4]; atol = 0.12)
						@test isapprox(press_c(f.h, (0.5, wall, 3.0)), c; atol = 1e-6)   # over nothing: it stays
					end
				finally
					ve_close(f.h)
				end
			end
		finally
			was == 1 && ccall(hide, Cint, (Cint,), 1)
		end
	end
end
