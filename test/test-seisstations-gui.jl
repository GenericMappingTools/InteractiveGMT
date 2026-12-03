# :gui scenario for Geophysics > Seismology > "Seismic stations & waveforms" (deps/src/72_seisstations.cpp,
# src/seisstations.jl): GMT.jl's FDSN client (fdsn_stations / fdsn_waveforms) behind a dialog.
# The parking item needs no network; the request item asks EarthScope for real data and is :net as well.
# Opt in with INTERACTIVEGMT_TEST_GUI=1 (and INTERACTIVEGMT_TEST_NET=1 for the second).

@testitem "Seismic stations: the dialog parks in its window and comes back" tags=[:gui] begin
	IG = InteractiveGMT
	if !haskey(IG._LIB_FNS, :gmtvtk_seisstations_open_h)
		@test_skip "this library was built without the seismic stations dialog"
	else
		pump() = for _ in 1:10; sleep(0.05); end
		G = IG.GMT.mat2grid(Float32[i + j for j in 1:20, i in 1:20], x = collect(-10.0:9.0), y = collect(30.0:49.0))
		fig = IG.viz(G; title = "seismic stations parking")
		pump()
		try
			@test seisstations_dialog(fig)
			pump()
			@test IG._seisstations_parked(fig) == 0
			IG._seisstations_do(6)                 # the X: parks, not closes
			pump()
			@test IG._seisstations_parked(fig) == 1
			@test seisstations_dialog(fig)         # the menu again: back, and its row gone
			pump()
			@test IG._seisstations_parked(fig) == 0
			IG._seisstations_do(6)
			pump()
			@test IG._seisstations_parked(fig) == 1
		finally
			IG._seisstations_do(5)                 # Delete: gone for good, row and all
			pump()
		end
		@test IG._seisstations_parked(fig) == -1
	end
end

@testitem "Seismic stations: find stations on a window, fetch waveforms into the X,Y plot" tags=[:gui, :net] begin
	IG = InteractiveGMT
	if !haskey(IG._LIB_FNS, :gmtvtk_set_seisstations_callback)
		@test_skip "this library was built without the seismic stations dialog"
	else
		pump() = for _ in 1:10; sleep(0.05); end
		G = IG.GMT.mat2grid(Float32[i + j for j in 1:41, i in 1:41], x = collect(-108.0:0.1:-104.0), y = collect(33.0:0.1:37.0))
		fig = IG.viz(G; title = "seismic stations")
		pump()
		IG._register_seisstations()
		win = "2025-07-29T23:20:00"
		d = Dict("what" => "stations", "service" => "earthscope", "net" => "IU", "sta" => "ANMO", "loc" => "00",
		         "cha" => "BH?", "start" => win, "end" => "2025-07-29T23:30:00", "region" => "-108/-104/33/37")
		rows = split(IG._ss_request(fig.h, d), '\n')
		@test length(rows) == 3                          # BH1, BH2, BHZ
		@test all(startswith(r, "IU\tANMO\t00\tBH") for r in rows)
		L = IG._symbol_layer(fig.h, "Seismic stations (earthscope)")   # ONE station symbol, at ANMO
		@test sum(size(D.data, 1) for D in L) == 1
		@test isapprox(L[1].data[1, 1], -106.457; atol = 0.01) && isapprox(L[1].data[1, 2], 34.946; atol = 0.01)

		d2 = Dict("what" => "fetch", "service" => "earthscope", "start" => win, "end" => "2025-07-29T23:30:00",
		          "format" => "miniseed", "ids" => "IU.ANMO.00.BHZ,IU.ANMO.00.BH1")
		msg = IG._ss_request(fig.h, d2)
		pump()
		@test occursin("2 trace(s) from 2 channel(s)", msg)
		p = IG._FIGREG[IG._XY_CURRENT[]]
		@test ccall(IG._fn(:gmtvtk_xyplot_series_count), Cint, (Ptr{Cvoid},), p.h) >= 2

		# A channel with no data is an error the dialog pops up, never a silent empty plot
		d2["ids"] = "IU.ANMO.00.XYZ"
		@test_throws Exception IG._ss_request(fig.h, d2)
	end
end

# NOTHING IS DRAWN OUTSIDE THE DISPLAY AREA (2026-12-02, the tutorial's map showed three stations east
# of the relief). Two halves: the dialog asks only for the MAP's part of the view (not the empty margin
# around it), and a lon/lat point on a lon/lat window is still cut to the map — the same-system pair
# used to skip the cut in THE crossing (crs.jl `_xform_ctx`), for every symbol, line and area alike.
@testitem "Seismic stations: region = the map's part of the view; nothing drawn off the map" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	pump() = for _ in 1:10; sleep(0.05); IG._pump_once(); end
	G = IG.GMT.mat2grid(Float32[i + j for j in 1:20, i in 1:20], x = collect(-10.0:9.0), y = collect(30.0:49.0),
	                    proj4 = "+proj=longlat +datum=WGS84 +no_defs")
	fig = IG.viz(G; title = "ZZstations off the map")
	function box(obj)
		buf = zeros(UInt8, 64)
		ccall(_test_fn(:gmtvtk_toplevel_edit_text_test), Cint, (Cstring, Cstring, Ptr{UInt8}, Cint),
		      "Seismic stations & waveforms", obj, buf, 64) == 1 || return NaN
		return something(tryparse(Float64, unsafe_string(pointer(buf))), NaN)
	end
	try
		pump()
		@test seisstations_dialog(fig)
		pump()
		W, E, S, N = box("editW"), box("editE"), box("editS"), box("editN")
		@test all(isfinite, (W, E, S, N))
		@test -10.0 - 1e-4 <= W < E <= 9.0 + 1e-4          # inside the map, never the margin around it
		@test 30.0 - 1e-4 <= S < N <= 49.0 + 1e-4
		# a station east of the map is not drawn; the one on it is
		@test IG._add_symbols!(fig.h, [-5.0, 15.0], [40.0, 40.0]; symbol = :itriangle, name = "ZZoff",
		                       srs = IG._LONLAT, info = ["on", "off"])
		L = IG._symbol_layer(fig.h, "ZZoff")
		@test sum(size(D.data, 1) for D in L) == 1
		@test isapprox(L[1].data[1, 1], -5.0; atol = 1e-9)
		# a line leaving the map ends ON its edge
		pieces, _, _ = IG._lines_to_window(fig.h, IG._LONLAT, [[-5.0 40.0; 15.0 40.0]])
		@test length(pieces) == 1 && isapprox(maximum(pieces[1][:, 1]), 9.0; atol = 1e-9)
	finally
		IG._seisstations_do(5)
		pump()
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), fig.h)
	end
end

@testitem "Seismic stations: ? opens the help page, Tutorial the tutorial" tags=[:gui] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	if !haskey(IG._LIB_FNS, :gmtvtk_manual_url_test)
		@test_skip "this library was built without gmtvtk_manual_url_test"
	else
		pump() = for _ in 1:10; sleep(0.05); IG._pump_once(); end
		G = IG.GMT.mat2grid(Float32[i + j for j in 1:20, i in 1:20], x = collect(-10.0:9.0), y = collect(30.0:49.0))
		fig = IG.viz(G; title = "doc buttons")
		W(obj) = ccall(_test_fn(:gmtvtk_toplevel_widget_test), Cint, (Cstring, Cstring, Cint, Cstring),
		               "Seismic stations & waveforms", obj, Cint(1), "")
		function url()
			buf = zeros(UInt8, 512)
			ccall(IG._fn(:gmtvtk_manual_url_test), Cint, (Cint, Ptr{UInt8}, Cint), -1, buf, 512)
			return unsafe_string(pointer(buf))
		end
		ccall(IG._fn(:gmtvtk_manual_url_test), Cint, (Cint, Ptr{UInt8}, Cint), 1, C_NULL, 0)
		try
			@test seisstations_dialog(fig)
			pump()
			@test W("tutorial") == 1
			@test url() == "https://www.generic-mapping-tools.org/InteractiveGMT/dev/84-seisstations/"
			@test W("link_tutorial") == 1
			@test url() == "https://www.generic-mapping-tools.org/InteractiveGMT/dev/84b-seisstations-tutorial/"
		finally
			ccall(IG._fn(:gmtvtk_manual_url_test), Cint, (Cint, Ptr{UInt8}, Cint), 0, C_NULL, 0)
			IG._seisstations_do(5)
			pump()
		end
	end
end
