# Image > Load Bands (src/bandslist.jl): every Load ADDS a gray or colour composition to the window,
# beside the ones loaded before -- it never replaces one from a previous call (user's order, 2026-12-03).

@testitem "Load Bands: each Load adds a composition, none replaces an earlier one" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	pump(n) = for _ in 1:n  IG._pump_once()  end
	nx, ny = 120, 80
	mk(k) = IG.GMT.mat2img(UInt8[clamp(round(Int, 60 + 40k + 20randn()), 0, 255) for _ in 1:ny, _ in 1:nx];
	                       x = [0.0, Float64(nx)], y = [0.0, Float64(ny)], noconv = true)
	fig = IG.iview_image_obj(mk(0), "band1")
	h = getfield(fig, :h)
	# The dialog's own request, through the ONE callback it calls.
	function load(req::String)
		buf = zeros(UInt8, 4096)
		r = GC.@preserve buf req IG._on_bands(h, Base.unsafe_convert(Cstring, req), pointer(buf), Cint(length(buf)))
		pump(5)
		return r
	end
	images() = String[t[2] for t in IG._SCENE_OBJS[h] if t[1] === :image]
	try
		pump(20)
		IG._drop_into(h, mk(1), "band2"; promote = false);  pump(5)
		IG._drop_into(h, mk(2), "band3"; promote = false);  pump(5)
		@test IG._bands_from_loaded!(h) == 3                  # the three images become the band source

		@test load("rgb;1;2;3") == 1
		@test load("rgb;3;2;1") == 1
		@test load("rgb;1;2;3") == 1                          # the same composition again: a NEW element
		@test load("gray;2") == 1
		@test load("gray;2") == 1
		im = images()
		@test "RGB composition (band1, band2, band3)" in im
		@test "RGB composition (band3, band2, band1)" in im
		@test "RGB composition (band1, band2, band3) (2)" in im
		@test "band2 (2)" in im && "band2 (3)" in im
		@test all(n -> n in im, ("band1", "band2", "band3"))   # the source images are untouched
		@test length(IG._BANDS_SHOWN[h]) == 5
		# What Load put up is never offered back as a band source.
		@test sort(first.(IG._bands_loaded_candidates(h))) == ["band1", "band2", "band3"]
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), h)
		pump(5)
		delete!(IG._BANDS_SHOWN, h)
	end
end
