# THE DELETE KEY IN EDIT MODE (2026-11-30): a vector element a double-click put in edit mode is deleted
# by the Delete key — through the SAME delete its own right-click menu runs (polyEditDeleteSelected,
# 85_polygon.cpp). Real gestures: the double-click goes through polygonHandleDblClick, the key is a real
# QKeyEvent on the view widget (GLView::keyPressEvent). With nothing in edit mode the key deletes nothing.

@testitem "edit mode: Delete removes the element being edited, and nothing else" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; GMT = IG.GMT
	KEY_DELETE = Cint(0x01000007)                                   # Qt::Key_Delete
	G = GMT.mat2grid(Float32[ix + iy for iy in 0:20, ix in 0:20]; x=[0.0, 20.0], y=[0.0, 20.0])
	f = viz(G)
	try
		IG._pump_once()
		ccall(_test_fn(:gmtvtk_scene_adopt_test), Cint, (Ptr{Cvoid},), f.h)
		key(k) = (ccall(_test_fn(:gmtvtk_view_key_test), Cint, (Ptr{Cvoid}, Cint), f.h, k) == 1 || error("no key"); IG._pump_once())
		dbl(x, y) = (e = zeros(Cint, 2);
		             ccall(_test_fn(:gmtvtk_dblclick_test), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Ptr{Cint}),
		                   f.h, x, y, x + y, e); IG._pump_once(); e)
		npolys() = (sh = zeros(Cdouble, 5); n = 0;
		            while ccall(_test_fn(:gmtvtk_poly_shape_test), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}), f.h, n, sh) == 1; n += 1; end; n)

		# a drawn line: the real Line tool
		pts = [4.0, 5.0, 9.0, 14.0, 11.0, 25.0]
		@test ccall(_test_fn(:gmtvtk_draw_tool_test), Cint, (Ptr{Cvoid}, Cstring, Ptr{Cdouble}, Cint), f.h, "Line", pts, 2) == 1
		# a double-click TOGGLES edit mode on the line; toggle until it is OFF, so nothing is being edited
		e = dbl(9.0, 8.0)
		e[1] == 0 && (e = dbl(9.0, 8.0))
		@test e[1] == -1 && e[2] == -1
		key(KEY_DELETE)
		@test npolys() == 1                                         # not in edit mode -> the key deletes nothing
		e = dbl(9.0, 8.0)
		@test e[1] == 0                                             # the line is in edit mode
		key(KEY_DELETE)
		@test npolys() == 0                                         # …and Delete took it

		# an overlay line (a dropped x,y track), edited where it lies
		D = GMT.mat2ds([2.0 16.0; 18.0 16.0])
		IG._drop_into(f.h, D, "track")
		IG._pump_once()
		@test ccall(_test_fn(:gmtvtk_overlay_nseg_test), Cint, (Ptr{Cvoid}, Cstring), f.h, "track") >= 1
		e = dbl(10.0, 16.0)
		@test e[2] >= 0                                             # the track is in edit mode
		key(KEY_DELETE)
		@test ccall(_test_fn(:gmtvtk_overlay_nseg_test), Cint, (Ptr{Cvoid}, Cstring), f.h, "track") == -1
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end
