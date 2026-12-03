# A colour bar's X / Y labels (its Scene Objects "Color Bar" row > "Labels…"): drawn on the bar, and
# handed to the GMT.jl script's colorbar call.

@testitem "colour bar labels: set from the Color Bar row, drawn, and in the GMT.jl script" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; tf = GmtvtkTest._test_fn
	labels(h) = (n = ccall(IG._fn(:gmtvtk_colorbar_labels_h), Cint, (Ptr{Cvoid}, Ptr{UInt8}, Cint), h, C_NULL, 0);
		n <= 0 ? "" : (b = zeros(UInt8, n + 1);
			ccall(IG._fn(:gmtvtk_colorbar_labels_h), Cint, (Ptr{Cvoid}, Ptr{UInt8}, Cint), h, b, n + 1);
			unsafe_string(pointer(b))))
	set(h, x, y) = ccall(tf(:gmtvtk_colorbar_labels_test), Cint, (Ptr{Cvoid}, Cstring, Cstring, Cstring), h, "", x, y)
	G = IG.GMT.peaks()
	fig = IG.viz(G)
	try
		IG._pump_once()
		@test IG._scene_state(fig.h)["bar"] == 1
		@test labels(fig.h) == ""                                       # none until asked for
		@test set(fig.h, "Elevation", "m") == 1                         # the row's own menu and dialog
		IG._pump_once()
		@test labels(fig.h) == "Elevation\x1fm"                         # the bar on screen wears them
		@test IG._scene_state(fig.h)["bar"] == 1
		txt = IG.gmtscript(fig)
		@test occursin("xlabel = \"Elevation\"", txt) || occursin("xlabel=\"Elevation\"", txt)
		@test occursin("ylabel = \"m\"", txt) || occursin("ylabel=\"m\"", txt)
		# the labels belong to the layer: re-drawing the bar (a colormap change) keeps them
		IG._recolor_grid(fig.h, "turbo", Float64(minimum(G.z)), Float64(maximum(G.z)), -1)
		IG._pump_once()
		@test labels(fig.h) == "Elevation\x1fm"
		# emptied again: the bar and the script carry none
		@test set(fig.h, "", "") == 1
		IG._pump_once()
		@test labels(fig.h) == ""
		@test !occursin("xlabel", IG.gmtscript(fig))
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), fig.h)
		IG._pump_once()
	end
end

# The Color Bar row's colormap menu says, on its FIRST ROW, the name of the CPT the layer wears — and
# ticks it in the quick list. Each grid answers for its own palette (base and extras alike), the name
# follows a recolour, and a palette with no name says so instead of naming the wrong one.
@testitem "colour bar menu: the first row names the CPT in use, per grid" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; tf = GmtvtkTest._test_fn
	function head(h, group)
		b = zeros(UInt8, 256)
		r = ccall(tf(:gmtvtk_colorbar_menu_head_test), Cint, (Ptr{Cvoid}, Cstring, Cstring, Ptr{UInt8}, Cint),
		          h, group, "Color Bar", b, 256)
		return r == 1 ? unsafe_string(pointer(b)) : "no menu ($r)"
	end
	G = IG.GMT.peaks()                                          # not topography -> turbo
	fig = IG.viz(G)
	try
		IG._pump_once()
		@test head(fig.h, "") == "In use: turbo|turbo"
		IG._recolor_grid(fig.h, "haxby", Float64(minimum(G.z)), Float64(maximum(G.z)), -1)
		IG._pump_once()
		@test head(fig.h, "") == "In use: haxby|haxby"         # the name follows the recolour
		# a second grid wears its own palette, and its own row says so; the base keeps its own
		G2 = IG.GMT.mat2grid(Float32[i * j for j in 1:30, i in 1:30]; x = [100.0, 129.0], y = [100.0, 129.0])
		@test IG._add_grid_to_scene(fig.h, G2, "ZZsecond"; cmap = :jet)
		IG._pump_once()
		@test head(fig.h, "ZZsecond") == "In use: jet|jet"
		# a palette OBJECT (no name GMT could look up again) is said to be a custom one
		C = IG.GMT.makecpt(cmap = :polar, range = (0, 900))
		@test IG._add_grid_to_scene(fig.h, G2, "ZZthird"; cmap = C)
		IG._pump_once()
		@test head(fig.h, "ZZthird") == "In use: custom palette|"
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), fig.h)
		IG._pump_once()
	end
end

# Clip Grid's "Stretch histogram" stretches the grid ON DISPLAY, and only it: its OWN palette re-ranged
# onto [Below, Above], palette and name kept. It used to rebuild the default palette and push it onto
# the BASE whatever was on screen (2026-12-03).
@testitem "stretch histogram: the displayed grid only, its own palette re-ranged" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; tf = GmtvtkTest._test_fn
	function head(h, group)
		b = zeros(UInt8, 256)
		r = ccall(tf(:gmtvtk_colorbar_menu_head_test), Cint, (Ptr{Cvoid}, Cstring, Cstring, Ptr{UInt8}, Cint),
		          h, group, "Color Bar", b, 256)
		return r == 1 ? unsafe_string(pointer(b)) : "no menu ($r)"
	end
	clip(h, req) = GC.@preserve req IG._on_clipgrid(h, Base.unsafe_convert(Cstring, req))
	G = IG.GMT.peaks()
	fig = IG.viz(G)
	try
		IG._pump_once()
		G2 = IG.GMT.mat2grid(Float32[i + j for j in 1:30, i in 1:30]; x = [100.0, 129.0], y = [100.0, 129.0])
		@test IG._add_grid_to_scene(fig.h, G2, "ZZsecond"; cmap = :jet)
		IG._adopt_derived!(fig.h, "ZZsecond", G2)          # it is the grid on display now
		IG._pump_once()
		tag = ccall(IG._fn(:gmtvtk_active_grid_tag_h), Cint, (Ptr{Cvoid},), fig.h)
		@test tag >= 0
		base_before = IG._grid_rgb_at(fig.h, -1, 0.0)
		lo_before   = IG._grid_rgb_at(fig.h, tag, 20.0)
		@test clip(fig.h, "20;40;;;0;1") == 1               # below=20 above=40, stretch on
		IG._pump_once()
		@test IG._grid_rgb_at(fig.h, -1, 0.0) == base_before                  # the base is untouched
		lo = IG._grid_rgb_at(fig.h, tag, 20.0);  hi = IG._grid_rgb_at(fig.h, tag, 40.0)
		jet = IG._cpt_nodes_range(0.0, 1.0, :jet)
		@test all(isapprox.(lo, Tuple(jet[2][1:3]); atol = 0.02))           # jet's first colour at Below
		@test all(isapprox.(hi, Tuple(jet[2][end-2:end]); atol = 0.02))     # jet's last colour at Above
		@test lo != lo_before
		@test head(fig.h, "ZZsecond") == "In use: jet|jet"                  # palette and name kept
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), fig.h)
		IG._pump_once()
	end
end

# A 16-bit single-band image (a Landsat band) is a grey QUANTITY, not classes: its Color Bar row offers
# the colormaps, names the one in use, and a pick recolours it (2026-12-03: it offered Labels/Fonts only).
@testitem "colour bar menu: a 16-bit grey band takes a colormap like a grid" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; tf = GmtvtkTest._test_fn
	function head(h)
		b = zeros(UInt8, 256)
		r = ccall(tf(:gmtvtk_colorbar_menu_head_test), Cint, (Ptr{Cvoid}, Cstring, Cstring, Ptr{UInt8}, Cint),
		          h, "", "Color Bar", b, 256)
		return r == 1 ? unsafe_string(pointer(b)) : "no menu ($r)"
	end
	I = IG.GMT.mat2img(UInt16[400 * (i + j) for j in 1:40, i in 1:40]; x = [0.0, 39.0], y = [0.0, 39.0],
	                     noconv = true)                        # keep it 16-bit, as a Landsat band is read
	h = ccall(IG._fn(:gmtvtk_open_empty), Ptr{Cvoid}, (Cstring,), "ZZband")
	try
		IG._start_pump();  IG._pump_once()
		IG._drop_into(h, I, "ZZband"; promote = true)
		IG._adopt_new_element(h, "ZZband", I)
		IG._pump_once()
		@test head(h) == "In use: gray|gray"
		IG._recolor_image(h, "ZZband", "turbo");  IG._pump_once()
		@test head(h) == "In use: turbo|turbo"
		IG._recolor_image(h, "ZZband", "gray");  IG._pump_once()
		@test head(h) == "In use: gray|gray"
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), h)
		IG._pump_once()
	end
end

# The iview / viz door takes a 16-bit band like the drop door: no `InexactError`, the same grey-ramp
# Color Bar with its colormaps; and a plain 8-bit one-band grey picture (no palette) gets that row too.
@testitem "16-bit band through iview, and an 8-bit grey picture: both get the colormap Color Bar" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT; tf = GmtvtkTest._test_fn
	function head(h)
		b = zeros(UInt8, 256)
		r = ccall(tf(:gmtvtk_colorbar_menu_head_test), Cint, (Ptr{Cvoid}, Cstring, Cstring, Ptr{UInt8}, Cint),
		          h, "", "Color Bar", b, 256)
		return r == 1 ? unsafe_string(pointer(b)) : "no menu ($r)"
	end
	I16 = IG.GMT.mat2img(UInt16[400 * (i + j) for j in 1:40, i in 1:40]; x = [0.0, 39.0], y = [0.0, 39.0],
	                     noconv = true)
	f = IG.viz(I16)                                          # used to throw InexactError
	try
		IG._pump_once()
		@test head(f.h) == "In use: gray|gray"
		IG._recolor_image(f.h, "", "turbo");  IG._pump_once()
		@test head(f.h) == "In use: turbo|turbo"
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h);  IG._pump_once()
	end
	I8 = IG.GMT.mat2img(UInt8[(i + j) % 256 for j in 1:40, i in 1:40]; x = [0.0, 39.0], y = [0.0, 39.0])
	@test !IG._img_is_indexed(I8)                            # the premise: a grey picture with no palette
	h = ccall(IG._fn(:gmtvtk_open_empty), Ptr{Cvoid}, (Cstring,), "ZZgrey8")
	try
		IG._start_pump();  IG._pump_once()
		IG._drop_into(h, I8, "ZZgrey8"; promote = true)
		IG._adopt_new_element(h, "ZZgrey8", I8)
		IG._pump_once()
		@test head(h) == "In use: gray|gray"
		@test !IG._img_is_indexed(I8)                        # the user's image was not given a palette
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), h);  IG._pump_once()
	end
end
