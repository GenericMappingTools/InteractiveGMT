# A colour bar's FONTS — its labels' and its annotations' (tick numbers) family / size / bold / italic /
# colour — set the user's two ways: the Scene Objects "Color Bar" row > "Fonts…", and a right-click on
# the bar's own numbers in the 3-D view. Checked on the text actors actually drawn, not on stored state.

@testitem "colour bar fonts: row Fonts… and right-click on the bar, drawn, kept by the layer" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	# Looked up straight in the loaded test library: TestItemRunner may hand this item the GmtvtkTest
	# module of the stale package copy under deps/build/installer_depot, whose symbol list predates
	# these two hooks (the library it opens is this checkout's own deps/build one either way).
	tf(sym) = (GmtvtkTest._load_test_library(); Base.Libc.Libdl.dlsym(GmtvtkTest._TEST_DLL[], sym))
	function shown(h; land = 0)
		n = ccall(tf(:gmtvtk_colorbar_fonts_test), Cint, (Ptr{Cvoid}, Cint, Ptr{UInt8}, Cint), h, land, C_NULL, 0)
		n <= 0 && return Dict{String,String}()
		b = zeros(UInt8, n + 1)
		ccall(tf(:gmtvtk_colorbar_fonts_test), Cint, (Ptr{Cvoid}, Cint, Ptr{UInt8}, Cint), h, land, b, n + 1)
		return Dict(String(k) => String(v) for (k, v) in (split(kv, '='; limit = 2) for kv in split(unsafe_string(pointer(b)), ';')))
	end
	set(h, route, lab, ann) = ccall(tf(:gmtvtk_colorbar_fonts_set_test), Cint,
	                                (Ptr{Cvoid}, Cint, Cint, Cstring, Cstring), h, route, 0, lab, ann)
	labels(h) = (n = ccall(IG._fn(:gmtvtk_colorbar_labels_h), Cint, (Ptr{Cvoid}, Ptr{UInt8}, Cint), h, C_NULL, 0);
		n <= 0 ? "" : (b = zeros(UInt8, n + 1);
			ccall(IG._fn(:gmtvtk_colorbar_labels_h), Cint, (Ptr{Cvoid}, Ptr{UInt8}, Cint), h, b, n + 1);
			unsafe_string(pointer(b))))
	G = IG.GMT.peaks()
	fig = IG.viz(G)
	try
		IG._pump_once()
		@test IG._scene_state(fig.h)["bar"] == 1
		f = shown(fig.h)
		@test f["ann"] == "Arial,10,0,0,#e6e6e6"                     # the look the bar always had
		@test f["annsame"] == "1"
		@test f["lab"] == "Arial,12,0,0,#e6e6e6"

		# door 1: the Color Bar row's "Fonts…"
		@test set(fig.h, 0, "Times,16,1,0,#ff0000", "Courier,13,0,1,#00ff00") == 1
		IG._pump_once()
		f = shown(fig.h)
		@test f["lab"] == "Times,16,1,0,#ff0000"
		@test f["ann"] == "Courier,13,0,1,#00ff00"
		@test f["annsame"] == "1"                                    # every tick number, not just one
		@test labels(fig.h) == ""                                    # fonts alone set no label text

		# the fonts belong to the layer: re-drawing the bar (a colormap change) keeps them
		IG._recolor_grid(fig.h, "turbo", Float64(minimum(G.z)), Float64(maximum(G.z)), -1)
		IG._pump_once()
		f = shown(fig.h)
		@test f["lab"] == "Times,16,1,0,#ff0000"
		@test f["ann"] == "Courier,13,0,1,#00ff00"

		# door 2: a right-click on the bar's own numbers, annotations only
		@test set(fig.h, 1, "", "Arial,9,1,1,#0000ff") == 1
		IG._pump_once()
		f = shown(fig.h)
		@test f["ann"] == "Arial,9,1,1,#0000ff"
		@test f["annsame"] == "1"
		@test f["lab"] == "Times,16,1,0,#ff0000"                     # the untouched block stays
		@test IG._scene_state(fig.h)["bar"] == 1
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), fig.h)
		IG._pump_once()
	end
end
