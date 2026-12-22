# Grid Tools ask "does this window hold a grid?" with `sceneHasGrid` — the base relief OR any grid
# layer. They used to test only the base surface, so an image window holding a COMPUTED grid (a
# calculator result over Landsat bands) answered "Load a grid into this window first".
@testitem "Grid tools open on a computed grid in an image window" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump(n) = for _ in 1:n  IG._pump_once()  end
	nx, ny = 60, 40
	I = IG.GMT.mat2img(rand(UInt8(10):UInt8(200), ny, nx); x = [0.0, Float64(nx)], y = [0.0, Float64(ny)], noconv = true)
	fig = IG.iview_image_obj(I, "band")
	h = getfield(fig, :h)
	try
		pump(20)
		G = IG.GMT.mat2grid(rand(Float32, ny, nx); x = collect(range(0.5, nx - 0.5, length = nx)),
		                    y = collect(range(0.5, ny - 0.5, length = ny)))
		IG._drop_into(h, G, "computed"; promote = false)
		pump(10)
		trig(p) = ccall(_test_fn(:gmtvtk_menu_trigger_test), Cint, (Ptr{Cvoid}, Cstring), h, p)
		@test trig("Clip Grid") >= 1
		pump(10)
		# The Clip Grid DIALOG is up (its own edit box exists) — not a "Load a grid" refusal box.
		@test ccall(_test_fn(:gmtvtk_toplevel_widget_test), Cint, (Cstring, Cstring, Cint, Cstring),
		            "Clip Grid", "belowLineEdit", Cint(0), "") == 1
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), h)
		pump(5)
	end
end
