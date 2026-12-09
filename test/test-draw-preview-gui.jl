# THE DRAW PREVIEW STAYS ON TOP OF A RASTER PILE (2026-12-08): in a window holding several rasters (an
# HLS series window, one grid per date) a polyline being drawn showed NOTHING until its last vertex made
# it a finished shape. The yellow preview (polyRebuildPreview, 85_polygon.cpp) lived in the 3-D layer
# on a fixed -66000 depth offset, and applyStacking's raster ramp is 20000 per rank, so a few rasters
# above the base buried it under the picture. It is now drawn on the depth-cleared overlay layer, like
# the finished line it becomes (draw_aid_layer). Real gesture: the toolbar tool, real presses, no
# double-click.

@testitem "draw tool: the half-drawn preview is on top of a pile of rasters" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	mk(k) = GMT.mat2grid(Float32[k + ix + iy for iy in 0:20, ix in 0:20]; x=[0.0, 20.0], y=[0.0, 20.0])
	f = viz(mk(0))
	try
		IG._pump_once()
		ccall(_test_fn(:gmtvtk_scene_adopt_test), Cint, (Ptr{Cvoid},), f.h)
		for k in 1:6                                                # six rasters above the base: ramp 120000
			IG._drop_into(f.h, mk(k), "g$k")
			IG._pump_once()
		end
		pts = [4.0, 5.0, 10.0, 9.0, 14.0, 20.0, 15.0, 3.0, 10.0]      # three vertices, no double-click
		for tool in ("Polyline", "Polygon")
			r = ccall(_test_fn(:gmtvtk_draw_preview_layer_test), Cint,
			          (Ptr{Cvoid}, Cstring, Ptr{Cdouble}, Cint), f.h, tool, pts, 3)
			@test r == 1                                            # drawn on the overlay layer
		end
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end
