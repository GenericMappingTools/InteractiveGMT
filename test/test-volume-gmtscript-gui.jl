# File > Plot with GMT.jl on a window that shows a 3-D model (`_volume_cube_script`, volume.jl). It used to stop with
# "gmtscript: this window has no exportable layer yet".

@testitem "gmtscript: a 3-D model is exported in 3-D, with its light, relief and palette" tags=[:gui, :gmtscript] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	pump() = for _ in 1:5; IG._pump_once(); end
	cube(h, action, arg = 0) = (ccall(GmtvtkTest._test_fn(:gmtvtk_volume_cube_test), Cint, (Ptr{Cvoid}, Cint, Cint, Ptr{Cdouble}),
	                                  h, action, arg, zeros(24)); pump())
	nx, ny, nz = 21, 17, 4
	M = (x = collect(range(-5.0, 0.0; length = nx)), y = collect(range(40.0, 44.0; length = ny)),
	     depth = [30.0, 20.0, 10.0, 0.0], depth_units = "km",
	     v = Float32[sin(i / 3) + cos(j / 3) + 0.5k for i in 1:nx, j in 1:ny, k in 1:nz][:], title = "synthetic", var = "dvs",
	     units = "%", long_name = "synthetic cube")
	nm = "synthetic dvs"
	e = iview()
	dir = mktempdir()
	try
		pump()
		IG._push_volume(e.h, M, nm);  pump()
		@test ccall(IG._fn(:gmtvtk_set_view_azel_h), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble, Cdouble, Cdouble),
		            e.h, 160.0, 35.0, 0.0, 0.0, 0, 0.0, 0.0, 0.0) == 1
		pump()
		cube(e.h, 4, 2 * 100000 + 2)                               # the depth slice inside the model: walls stand in front of it
		st = IG._volume_view_state(e.h)
		@test st.name == nm && st.mode == 0 && st.at[3] == 3 && all(st.on)

		R = IG._volume_drawn(e.h, nm)                              # node, axis, rise, lit colour
		@test size(R, 2) == nx * ny + nx * nz + ny * nz
		@test all(0 .<= R[6:8, :] .<= 255)                         # a model is born lit
		flat = R[4, :] .!= 2
		@test maximum(R[5, :]) > 0 && maximum(abs, R[5, flat]) < maximum(R[5, :]) + 1e-3
		z = zeros(1)
		@test !IG._volume_ground!(e.h, nm, "no such line", [-2.5; 42.0;;], z)
		@test -10.001 <= z[1] <= -10 + maximum(R[5, :]) + 1e-3     # the surface of the slice at 10 km

		function draw(txt, file)
			png = joinpath(dir, file)
			m = Module();  Core.eval(m, :(using InteractiveGMT))
			Base.include_string(m, replace(txt, "showfig()" => "showfig(savefig = $(repr(png)), show = false)"))
			return isfile(png) && filesize(png) > 10_000
		end
		txt = IG._volume_window_script(e.h)
		@test occursin("cubeplot(W[1]", txt) && occursin("grdview!(W[", txt) && occursin("_volume_walls!(W[", txt)
		@test count("cubeplot(", txt) == 1                         # a second one draws its frame over the model
		@test draw(txt, "planes.png")
		cube(e.h, 1)                                               # the cube block
		txt = IG._volume_window_script(e.h)
		@test IG._volume_view_state(e.h).mode == 1 && occursin("the cube", txt)
		@test draw(txt, "cube.png")

		# the palette: a colour change in the window reaches the script
		P = [0.0 0.5 1.0; 1 1 0; 0 1 0; 0 1 1]
		@test startswith(IG._volume_cpt_text(P, 0.0, 1.0, "TURBO", false), "makecpt(cmap = \"255/0/0,255/255/255,0/0/255\"")
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), e.h)
	end
end

@testitem "gmtscript: the walls of a volume are painted from far to near" tags=[:unit, :fast, :gmtscript] begin
	IG = InteractiveGMT
	P = IG._VolPatch
	x, y, z = P(((3, 3), (1, 5), (1, 4))), P(((1, 6), (2, 2), (1, 4))), P(((1, 6), (1, 5), (3, 3)))
	out = IG._volume_paint_order([x, y, z], (1, -1, 1))
	@test length(out) == 12                                        # three planes that cross: each one in four
	area(p) = prod(r[2] - r[1] for r in p if r[1] != r[2])
	@test sum(area, out) == area(x) + area(y) + area(z)
	horizontal = findall(p -> IG._patch_axis(p) == 3, out)
	below = findall(p -> IG._patch_axis(p) != 3 && p[3][2] <= 3, out)
	@test maximum(below) < minimum(horizontal)                     # what is under the layer is painted before it
	@test out[end][1][1] >= 3 && out[end][2][2] <= 2               # the last piece is on the viewer's side
end
