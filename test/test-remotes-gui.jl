# :gui scenarios for Satellite > Remote sensing (src/RemoteS/remotes_gui.jl). A REAL window through the
# built gmtvtk.dll, and the ONE callback driven with exactly the key=value block RemoteSDialog sends,
# so the whole path runs: parameters -> InteractiveGMT.RemoteS -> delivery into the same window.
# Self-contained: the band cube is synthetic and written to a temporary directory, the TLE is inline.

@testmodule RemoteSGui begin

using InteractiveGMT
const IG = InteractiveGMT

# Drive the callback; returns (ok, answer text).
function rs(h::Ptr{Cvoid}, kv::Vector{String})
	buf = zeros(UInt8, 1 << 18)
	s = join(kv, "\n")
	ok = GC.@preserve buf s IG._on_remotes(h, Base.unsafe_convert(Cstring, Base.cconvert(Cstring, s)),
	                                        pointer(buf), Cint(length(buf)))
	return ok, unsafe_string(pointer(buf))
end

# The AQUA elements of September 2021 the RemoteS gallery uses, as a TLE file (the dialog's "TLE file"
# source), with a TERRA set beside it so the NORAD filter is exercised too.
function tle_kv(dir::String)::Vector{String}
	f = joinpath(dir, "aqua_2021.tle")
	write(f, """
	AQUA
	1 27424U 02022A   21245.83760660  .00000135  00000-0  39999-4 0  9997
	2 27424  98.2123 186.0654 0002229  67.6025 313.3829 14.57107527 28342
	TERRA
	1 25994U 99068A   26250.50000000  .00000521  00000+0  11826-3 0  9993
	2 25994  98.1234 250.1234 0001234  90.0000 270.0000 14.57109999999999
	""")
	return ["p_tlesrc=TLE file (the set nearest the date)", "p_tlefile=$f"]
end

# OB.DAAC's file-search answers for the gallery's granules, as they really are (asked 2026-09-28), put
# in the answer cache so the name resolution runs offline. Note T125500 vs T134001: the seconds differ.
function obdaac_pages()
	IG._RS_FOUND["AQUA_MODIS.20210902T1330*.L2.SST.*"] = (time(), ["AQUA_MODIS.20210902T133001.L2.SST.NRT.nc",
		"AQUA_MODIS.20210902T133001.L2.SST.nc"])
	IG._RS_FOUND["AQUA_MODIS.20210902T1335*.L2.SST.*"] = (time(), ["AQUA_MODIS.20210902T133501.L2.SST.NRT.nc",
		"AQUA_MODIS.20210902T133501.L2.SST.nc"])
	IG._RS_FOUND["AQUA_MODIS.20210906T1310*.L2.OC.*"] = (time(), ["AQUA_MODIS.20210906T131001.L2.OC.nc"])
	IG._RS_FOUND["AQUA_MODIS.20210907T1350*.L2.OC.*"] = (time(), ["AQUA_MODIS.20210907T135001.L2.OC.nc"])
	IG._RS_FOUND["AQUA_MODIS.20210908T1255*.L2.OC.*"] = (time(), ["AQUA_MODIS.20210908T125500.L2.OC.nc"])
	# Not a real query: an answer with no granule, for the "not at OB.DAAC" branch.
	IG._RS_FOUND["AQUA_MODIS.20210909T0000*.L2.OC.*"] = (time(), String[])
	return nothing
end

open_empty(title::String) = (h = ccall(IG._fn(:gmtvtk_open_empty), Ptr{Cvoid}, (Cstring,), title);
                             IG._register_fig!(IG.QtEmpty(h)); IG._start_pump(); IG._ensure_callbacks(); h)
close_win(h::Ptr{Cvoid}) = ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), h)

# A 7-band UInt16 "Landsat" cube with the band descriptions cutcube gives a Landsat scene.
function cube_file(dir::String)::String
	names = [IG.RemoteS.Lsat8_desc[k] for k = 1:7]
	A = rand(UInt16, 60, 50, 7) .÷ UInt16(4) .+ UInt16(2000)
	A[1:30, :, 5] .+= UInt16(9000)                  # a "vegetated" half: high NIR
	I = IG.GMT.mat2img(A, names = names, noconv = 1)
	f = joinpath(dir, "cube.tif")
	IG.GMT.gdaltranslate(I, dest = f)
	return f
end

extras(h::Ptr{Cvoid}) = (IG._pump_once(); [t[2] for t in IG._scene_state(h)["extras"]])

end # @testmodule

@testitem "Remote sensing: every submenu entry builds its dialog" tags=[:gui, :remotes] setup=[RemoteSGui, GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	f = viz(IG.GMT.peaks())
	try
		trig(p) = ccall(_test_fn(:gmtvtk_menu_trigger_test), Cint, (Ptr{Cvoid}, Cstring), f.h, p)
		# Firing an entry BUILDS its dialog from deps/ui/remotes_<tool>.ui, so a missing or broken .ui
		# fails here and not on the user's screen.
		for entry in ("Spectral indices", "True color", "Landsat calibration", "Supervised classification",
		              "Band cube (cut)", "MODIS L2 swath to grid", "HLS time series", "MODIS scenes (Terra")
			@test trig(entry) == 1
			IG._pump_once()
		end
		# A dialog comes up IN FRONT of the iGMT window, never behind it: the last one opened is active...
		@test ccall(_test_fn(:gmtvtk_window_active_test), Cint, (Cstring,), "RemoteSModisScenes") == 1
		# ...and every one is OWNED by the iGMT window, so Windows can never put it behind that window.
		for nm in ("RemoteSIndices", "RemoteSTruecolor", "RemoteSCalibration", "RemoteSClassify",
		           "RemoteSCutcube", "RemoteSModisL2", "RemoteSHls", "RemoteSModisScenes")
			@test ccall(_test_fn(:gmtvtk_window_owned_test), Cint, (Cstring,), nm) == 1
		end
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "Remote sensing: the X deletes True color and Landsat calibration, parks the others" tags=[:gui, :remotes] setup=[RemoteSGui, GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	f = viz(IG.GMT.peaks())
	try
		trig(p) = ccall(_test_fn(:gmtvtk_menu_trigger_test), Cint, (Ptr{Cvoid}, Cstring), f.h, p)
		xclose(t) = ccall(_test_fn(:gmtvtk_remotes_close_test), Cint, (Ptr{Cvoid}, Cstring), f.h, t)
		onscreen(t) = ccall(_test_fn(:gmtvtk_window_owned_test), Cint, (Cstring,), t) != -1
		# The menu opens the dialog a moment later (after the menu has closed): wait until it is up.
		function open_tool(entry, obj)
			trig(entry) == 1 || return false
			for _ in 1:100
				IG._pump_once()
				onscreen(obj) && return true
				sleep(0.02)
			end
			return false
		end
		# 1 = deleted, 2 = parked (hidden, with its row in Scene Objects)
		for (entry, obj, want) in (("True color", "RemoteSTruecolor", 1), ("Landsat calibration", "RemoteSCalibration", 1),
		                           ("Spectral indices", "RemoteSIndices", 2))
			@test open_tool(entry, obj)
			@test xclose(obj) == want
		end
		# Deleted, not parked: the menu builds a fresh one, and its X deletes that one too.
		@test open_tool("True color", "RemoteSTruecolor")
		@test xclose("RemoteSTruecolor") == 1
		@test xclose("RemoteSTruecolor") == -1              # nothing left behind
	finally
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "Remote sensing: Enter in a text box never runs the tool (MODIS L2 swath to grid)" tags=[:gui, :remotes] setup=[RemoteSGui, GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	f = viz(IG.GMT.peaks())
	real = IG._RS_TOOLS["modisl2"]
	asked = String[]
	IG._RS_TOOLS["modisl2"] = (s, d, io) -> (push!(asked, get(d, "what", "")); true)
	try
		@test ccall(_test_fn(:gmtvtk_menu_trigger_test), Cint, (Ptr{Cvoid}, Cstring), f.h, "MODIS L2 swath to grid") == 1
		for _ in 1:5; IG._pump_once(); end
		@test "init" in asked                                   # the dialog is up and talking
		for w in ("p_file", "p_inc", "p_rg_w", "p_rg_n")
			@test ccall(_test_fn(:gmtvtk_press_return_test), Cint, (Cstring, Cstring), "RemoteSModisL2", w) == 1
			IG._pump_once()
		end
		@test !("compute" in asked)                             # only the Grid it button grids
	finally
		IG._RS_TOOLS["modisl2"] = real
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "Remote sensing: MODIS scene footprints reproduce the RemoteS gallery" tags=[:gui, :remotes] setup=[RemoteSGui] begin
	IG = InteractiveGMT
	h = RemoteSGui.open_empty("remotes footprints")
	dir = mktempdir()
	try
		RemoteSGui.obdaac_pages()
		ok, r = RemoteSGui.rs(h, vcat(["tool=modisscenes", "what=scenes", "p_sat=AQUA",
		                               "p_start=2021-09-02T13:30:00", "p_minutes=10"], RemoteSGui.tle_kv(dir)))
		@test ok == 1
		# The two scenes the gallery prints (Dsc[1].header, Dsc[2].header), as OB.DAAC names them now:
		# the refined file wins over the NRT one, and SST4 is not SST. Clickable, one per scene.
		u = "https://oceandata.sci.gsfc.nasa.gov/getfile/"
		@test occursin("set:p_found=<div align=\"right\"><a href=\"$(u)AQUA_MODIS.20210902T133001.L2.SST.nc\">", r)
		@test occursin("<br><a href=\"$(u)AQUA_MODIS.20210902T133501.L2.SST.nc\">", r)
		IG._pump_once()
		st = IG._scene_state(h)
		# An empty window got a geographic map framed round the scenes, plus coastline + footprints.
		@test st["has_surface"] == 1 && st["flat2d"] == 1 && st["crs"] == 1
		@test st["n_overlays"] == 2
		@test st["x0"] < -15 && st["x1"] > 5 && st["y0"] < 20 && st["y1"] > 50
	finally
		RemoteSGui.close_win(h)
		try rm(dir; recursive = true, force = true) catch end
	end
end

@testitem "Remote sensing: find the scenes over a point (the gallery's answer)" tags=[:gui, :remotes] setup=[RemoteSGui] begin
	IG = InteractiveGMT
	h = RemoteSGui.open_empty("remotes find")
	dir = mktempdir()
	try
		RemoteSGui.obdaac_pages()
		ok, r = RemoteSGui.rs(h, vcat(["tool=modisscenes", "what=find", "p_sat=AQUA", "p_start=2021-09-07T17:00:00",
		                               "p_lon=-8", "p_lat=36", "p_days=-2", "p_daynight=Day passes",
		                               "p_product=Chlorophyll-a (L2 OC)"], RemoteSGui.tle_kv(dir)))
		@test ok == 1
		u = "https://oceandata.sci.gsfc.nasa.gov/getfile/"
		n1, n2 = "AQUA_MODIS.20210906T131001.L2.OC.nc", "AQUA_MODIS.20210907T135001.L2.OC.nc"
		@test occursin("set:p_found=<div align=\"right\"><a href=\"$(u)$(n1)\">$(u)$(n1)</a><br><a href=\"$(u)$(n2)\">", r)
		# OB.DAAC's :00 wins over the computed :01.
		@test IG._rs_resolve_scene("AQUA_MODIS.20210908T125501.L2.OC.NRT.nc") == ("AQUA_MODIS.20210908T125500.L2.OC.nc", :found)
		# OB.DAAC answered, without the granule: left out of the panel, only counted in the status.
		@test IG._rs_scene_links(["AQUA_MODIS.20210909T000001.L2.OC.NRT.nc"]) == ("", 1, 0)
		@test occursin("1 not (yet) at OB.DAAC", IG._rs_links_note(1, 0))
	finally
		RemoteSGui.close_win(h)
		try rm(dir; recursive = true, force = true) catch end
	end
end

@testitem "Remote sensing: the Earthdata login goes to .netrc and comes back" tags=[:gui, :remotes] setup=[RemoteSGui] begin
	h = RemoteSGui.open_empty("remotes netrc")
	dir = mktempdir()
	old = get(ENV, "NETRC", nothing)
	try
		f = joinpath(dir, ".netrc")
		write(f, "machine example.org\n    login other\n    password keepme\n")
		ENV["NETRC"] = f
		ok, r = RemoteSGui.rs(h, ["tool=modisscenes", "what=savelogin", "p_ed_user=someone", "p_ed_pass=s3cret"])
		@test ok == 1
		txt = read(f, String)
		@test occursin("machine example.org\n    login other\n    password keepme", txt)       # kept
		@test occursin("machine urs.earthdata.nasa.gov\n    login someone\n    password s3cret", txt)
		# Saving again replaces the entry; it does not add a second one.
		@test RemoteSGui.rs(h, ["tool=modisscenes", "what=savelogin", "p_ed_user=someone", "p_ed_pass=n3w"])[1] == 1
		@test count("urs.earthdata.nasa.gov", read(f, String)) == 1 && occursin("password n3w", read(f, String))
		ok, r = RemoteSGui.rs(h, ["tool=modisscenes", "what=init"])
		@test ok == 1 && occursin("set:p_ed_user=someone", r) && occursin("set:p_ed_pass=n3w", r)
		ok, r = RemoteSGui.rs(h, ["tool=modisscenes", "what=savelogin", "p_ed_user=someone", "p_ed_pass="])
		@test InteractiveGMT._errored(ok, "Remote sensing") == 0 && occursin("Give both the login and the password", r)
		@test occursin("password n3w", read(f, String))                               # left untouched
	finally
		old === nothing ? delete!(ENV, "NETRC") : (ENV["NETRC"] = old)
		RemoteSGui.close_win(h)
		try rm(dir; recursive = true, force = true) catch end
	end
end

@testitem "Remote sensing: indices, true color and classification into the window" tags=[:gui, :remotes] setup=[RemoteSGui] begin
	IG = InteractiveGMT
	dir = mktempdir()
	h = RemoteSGui.open_empty("remotes cube")
	try
		F = RemoteSGui.cube_file(dir)
		# The file's band descriptions become the pickers, preselected by name.
		ok, r = RemoteSGui.rs(h, ["tool=indices", "what=refresh", "p_file=$F", "p_index_idx=0"])
		@test ok == 1
		@test occursin("label:lbl_b1=red", r) && occursin("set:p_b1=3", r) && occursin("set:p_b2=4", r)
		call(extra) = RemoteSGui.rs(h, vcat(["tool=indices", "what=compute", "p_file=$F", "p_index_idx=0",
		                                     "p_b1_idx=3", "p_b2_idx=4"], extra))
		@test call(["p_output=Index values (grid)"])[1] == 1
		@test call(["p_output=Mask (≥ threshold)", "p_threshold=0.3"])[1] == 1
		@test call(["p_output=Classes (up to 3 separators)", "p_classes=0, 0.2, 0.4"])[1] == 1
		G = IG._find_object(h, :grid, "NDVI — cube")
		@test G !== nothing && maximum(filter(isfinite, G.z)) > 0.3      # the high-NIR half
		@test IG._find_object(h, :image, "NDVI mask ≥ 0.3 — cube") !== nothing
		@test IG._find_object(h, :image, "NDVI classes — cube") !== nothing

		ok, r = RemoteSGui.rs(h, ["tool=truecolor", "what=compute", "p_file=$F", "p_r_idx=3", "p_g_idx=2",
		                          "p_bl_idx=1", "p_stretch=1"])
		@test ok == 1
		I = IG._find_object(h, :image, "True color [4, 3, 2] — cube")
		@test I !== nothing && size(I, 3) == 3

		# The Index list's two colour composites: the True color tool's image, bands in channel order.
		kt = findfirst(e -> e[1] == "True color", IG._RS_INDICES) - 1
		kf = findfirst(e -> e[1] == "False color", IG._RS_INDICES) - 1
		ok, r = RemoteSGui.rs(h, ["tool=indices", "what=refresh", "p_file=$F", "p_index_idx=$kf"])
		@test ok == 1
		@test occursin("label:lbl_b1=nir", r) && occursin("label:lbl_b2=red", r) && occursin("label:lbl_b3=green", r)
		@test occursin("set:p_b1=4", r) && occursin("set:p_b2=3", r) && occursin("set:p_b3=2", r)
		@test occursin("enable:p_output=0", r) && occursin("enable:p_toa=0", r)
		ok, r = RemoteSGui.rs(h, ["tool=indices", "what=compute", "p_file=$F", "p_index_idx=$kf",
		                          "p_b1_idx=4", "p_b2_idx=3", "p_b3_idx=2", "p_output=Index values (grid)"])
		@test ok == 1
		FC = IG._find_object(h, :image, "False color [5, 4, 3] — cube")
		@test FC !== nothing && size(FC, 3) == 3
		ok, r = RemoteSGui.rs(h, ["tool=indices", "what=compute", "p_file=$F", "p_index_idx=$kt",
		                          "p_b1_idx=3", "p_b2_idx=2", "p_b3_idx=1", "p_output=Index values (grid)"])
		@test ok == 1
		TC = IG._find_object(h, :image, "True color [4, 3, 2] — cube")
		@test TC !== nothing && TC.image == I.image                  # the True color tool's very image

		# Supervised classification: two classes, one polygon each, over the two halves of the cube.
		C = IG.GMT.gmtread(F); x0, x1, y0, y1 = C.range[1:4]; xm = (x0 + x1) / 2
		tr = joinpath(dir, "train.txt")
		open(tr, "w") do io
			for (cl, a, b) in (("veg", x0, xm), ("bare", xm, x1))
				println(io, "> Attrib(class=$cl)")
				for (x, y) in ((a + 1, y0 + 1), (b - 1, y0 + 1), (b - 1, y1 - 1), (a + 1, y1 - 1), (a + 1, y0 + 1))
					println(io, x, " ", y)
				end
			end
		end
		ok, r = RemoteSGui.rs(h, ["tool=classify", "what=compute", "p_file=$F", "p_train=$tr", "p_depth=3",
		                          "p_density=0.5"])
		@test ok == 1 && occursin("veg,bare", r)
		@test IG._find_object(h, :image, "Classes — cube") !== nothing
	finally
		RemoteSGui.close_win(h)
		# GMT.jl's gmtread keeps a GeoTIFF open on Windows (docs/GMTJL_GRID_ISSUES.md, issue 6), so the
		# cube may still be locked here; the temporary directory then goes with the OS's temp cleanup.
		try rm(dir; recursive = true, force = true) catch end
	end
end

@testitem "HLS time series: ONE cube, in memory, into an empty window and beside a cube; a folder gets cube.nc + series.csv" tags=[:gui, :net, :remotes] setup=[RemoteSGui] begin
	IG = InteractiveGMT
	u, p = IG._rs_netrc_get(IG._rs_netrc_path(), IG._RS_URS)
	if isempty(u) || isempty(p)
		@info "HLS: no urs.earthdata.nasa.gov entry in .netrc, skipped"
	else
		# Every run stores its region as the dialog's next default (iGMT.ini remotes/hls_region): the user's
		# own value is put back afterwards, byte for byte. Two dates per run, a 3x2 km box: small reads.
		buf = Vector{UInt8}(undef, 256)
		nk = ccall(IG._fn(:gmtvtk_setting_get), Cint, (Cstring, Ptr{UInt8}, Cint), IG._RS_HLS_REGION_KEY, buf, Cint(256))
		prev = nk > 0 ? String(buf[1:nk]) : ""
		h = RemoteSGui.open_empty("hls cube")
		dir = mktempdir()
		try
			run(from, to, save; mc = 80) = RemoteSGui.rs(h, ["tool=hls", "what=compute", "p_index_idx=0", "p_products_idx=0",
				"p_rg_w=-7.98", "p_rg_e=-7.95", "p_rg_s=37.08", "p_rg_n=37.10", "p_from=$from", "p_to=$to",
				"p_maxcloud=$mc", "p_minclear=80", "p_poly=", "p_save=$save"])
			# Empty Save: nothing written, the cube is the window's base, held in memory.
			ok, r = run("2024-04-13", "2024-04-16", "")
			@test ok == 1 && occursin("kept in memory", r)
			reg = IG._CUBES[h]
			@test length(reg) == 1
			n1 = only(keys(reg));  e1 = reg[n1]
			@test e1.info.isbase && isempty(e1.info.path) && e1.info.n_layers == 2
			@test e1.ram isa IG.GMTgrid && size(e1.ram.z, 3) == 2 && length(e1.ram.v) == 2
			@test e1.info.zmin < e1.info.zmax
			@test isempty(readdir(dir))
			# A second series in the same window: an extra cube element, its own name, also in memory.
			ok, r = run("2024-04-23", "2024-04-24", "")
			@test ok == 1
			@test length(IG._CUBES[h]) == 2
			n2 = only(setdiff(keys(IG._CUBES[h]), [n1]));  e2 = IG._CUBES[h][n2]
			@test !e2.info.isbase && isempty(e2.info.path) && e2.ram isa IG.GMTgrid
			@test IG._CUBE_ACTIVE[h] == n2
			# THE SAME REQUEST AGAIN is never downloaded again (user's order, 2026-12-10), wherever it would be
			# saved: refused, naming the dataset already present, nothing written, no third cube.
			ok, r = run("2024-04-13", "2024-04-16", dir)
			@test ok == 0 && occursin("Dataset already present", r) && occursin(n1, r)
			@test isempty(readdir(dir)) && length(IG._CUBES[h]) == 2
			@test any(e -> occursin("Dataset already present", e), IG._take_tool_errors!())   # the refusal, claimed
			# A folder: cube.nc + series.csv, nothing per date (a request of its own: another cloud limit). It
			# brings back the SAME dataset (same tile and dates): written, but not added to the window again.
			ok, r = run("2024-04-13", "2024-04-16", dir; mc = 79)
			@test ok == 0 && occursin("Dataset already present", r) && occursin(n1, r)
			@test length(IG._CUBES[h]) == 2
			@test sort(readdir(dir)) == ["cube.nc", "series.csv"]
			@test any(e -> occursin("Dataset already present", e), IG._take_tool_errors!())   # the refusal, claimed
			# A relative name is never written in the current folder: the dialog is told to ask where.
			ok, r = run("2024-04-13", "2024-04-16", "faro")
			@test ok == 1 && occursin("askdir:p_save=compute\tfaro", r)
		finally
			RemoteSGui.close_win(h)
			ccall(IG._fn(:gmtvtk_setting_set), Cvoid, (Cstring, Cstring), IG._RS_HLS_REGION_KEY, prev)
		end
	end
end

@testitem "HLS: the in-memory series is a row under its cube (Show table / Plot / Save as; follows a rename)" tags=[:gui, :remotes] setup=[RemoteSGui, GmtvtkTest] begin
	IG = InteractiveGMT
	GMT = IG.GMT
	_test_fn = GmtvtkTest._test_fn
	h = RemoteSGui.open_empty("hls series row")
	try
		G = GMT.mat2grid(rand(Float32, 12, 15))
		z3 = Array{Float32,3}(undef, size(G.z)..., 3)
		for k in 1:3; z3[:, :, k] .= G.z .+ k; end
		C = IG._cube_from_slabs(z3, G)
		C.v = [2025.1, 2025.2, 2025.3]
		nm = "NDVI S30 row test"
		IG._open_ram_cube!(h, C, nm, true)
		ts = [GMT.Dates.DateTime(2025, 2, 1), GMT.Dates.DateTime(2025, 3, 15), GMT.Dates.DateTime(2025, 4, 20)]
		pv = ["S30", "L30", "S30"];  mv = [0.2, 0.4, 0.6];  cv = [0.9, 0.85, 1.0]
		D = GMT.mat2ds(hcat(C.v, mv, cv); colnames = ["time", "ndvi_mean", "clear_fraction"], text = pv)
		IG._set_src_table!(h, nm, IG._SrcTable("Time series (3 dates)", D, Float64.(GMT.Dates.datetime2unix.(ts)), [2, 3],
		                   path -> IG.RemoteS._hls_write_series_csv(path, ts, pv, mv, cv, "NDVI")))
		tree() = (for _ in 1:10; IG._pump_once(); sleep(0.02); end;
		          unsafe_string(ccall(_test_fn(:gmtvtk_objtree_test), Cstring, (Ptr{Cvoid},), h)))
		t = tree()
		@test occursin("Time series (3 dates)", t)
		# under the cube's own group, not a loose top-level row
		@test any(l -> startswith(l, "  ") && strip(l) == "Time series (3 dates)", split(t, '\n'))
		GC.@preserve nm IG._on_table_row(h, Base.unsafe_convert(Cstring, nm), Cint(1), Cint(2))   # Plot
		p = IG._XY_CURRENT[]
		@test p != C_NULL && ccall(IG._fn(:gmtvtk_xyplot_series_count), Cint, (Ptr{Cvoid},), p) == 2
		@test ccall(IG._fn(:gmtvtk_xyplot_get_xtime), Cint, (Ptr{Cvoid},), p) == 1            # X reads as dates
		xs = zeros(3);  ys = zeros(3)
		@test ccall(IG._fn(:gmtvtk_xyplot_get_series), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}, Ptr{Cdouble}, Cint), p, 0, xs, ys, 3) == 3
		@test xs == Float64.(GMT.Dates.datetime2unix.(ts))                                   # each date, exactly
		# Plotted ONCE: a second Plot, even from another page, comes back to that page -- no duplicate
		npg = ccall(IG._fn(:gmtvtk_xyplot_page_count), Cint, (Ptr{Cvoid},), p)
		pid = ccall(IG._fn(:gmtvtk_xyplot_page_id), Int64, (Ptr{Cvoid},), p)
		ccall(IG._fn(:gmtvtk_xyplot_add_page), Cint, (Ptr{Cvoid}, Cstring), p, "other")
		@test ccall(IG._fn(:gmtvtk_xyplot_page_id), Int64, (Ptr{Cvoid},), p) != pid
		GC.@preserve nm IG._on_table_row(h, Base.unsafe_convert(Cstring, nm), Cint(1), Cint(2))
		@test ccall(IG._fn(:gmtvtk_xyplot_page_count), Cint, (Ptr{Cvoid},), p) == npg + 1     # only "other" was added
		@test ccall(IG._fn(:gmtvtk_xyplot_page_id), Int64, (Ptr{Cvoid},), p) == pid
		@test ccall(IG._fn(:gmtvtk_xyplot_series_count), Cint, (Ptr{Cvoid},), p) == 2
		f = joinpath(mktempdir(), "s.csv")
		IG._SRC_TABLES[(h, nm)][1].write(f)
		@test readlines(f) == ["date,ndvi_mean,clear_fraction,product", "2025-02-01,0.2000,0.900,S30",
		                       "2025-03-15,0.4000,0.850,L30", "2025-04-20,0.6000,1.000,S30"]
		IG._rename_object!(h, nm, "renamed cube")
		@test haskey(IG._SRC_TABLES, (h, "renamed cube")) && !haskey(IG._SRC_TABLES, (h, nm))
	finally
		# The X,Y window "Plot" opened is THE X,Y window of the session (one window, new page): left open, the
		# next test's xyplot()/feather() lands as a page in it, behind this test's series.
		# (Read from _XY_CURRENT, not from `p`: a testitem body is top-level code, so `p` assigned inside
		# `try` is a local of that block and is not visible here.)
		q = IG._XY_CURRENT[]
		if q != C_NULL
			ccall(IG._fn(:gmtvtk_xyplot_close), Cvoid, (Ptr{Cvoid},), q)
			IG._XY_CURRENT[] = C_NULL
		end
		RemoteSGui.close_win(h)
	end
end

@testitem "HLS: an index cube opened over RGB dates stays on screen through every layer (extra cube = in-place layer switch)" tags=[:gui, :remotes] setup=[RemoteSGui, GmtvtkTest] begin
	IG = InteractiveGMT
	GMT = IG.GMT
	_test_fn = GmtvtkTest._test_fn
	h = RemoteSGui.open_empty("rgb then index")
	try
		G = GMT.mat2grid(rand(Float32, 12, 15); x = [0.0, 14.0], y = [0.0, 11.0])
		for k in 1:2                                   # the RGB run: one image per date under one master
			A = zeros(UInt8, 12, 15, 3);  A[:, :, 1] .= 255
			Im = GMT.mat2img(A; x = [0.0, 14.0], y = [0.0, 11.0])
			nm = "RGB date $k"
			ccall(IG._fn(:gmtvtk_set_grid_group_h), Cint, (Ptr{Cvoid}, Cstring, Cstring), h, nm, "RGB series")
			IG._rs_deliver(h, Im, nm, "test")
		end
		z3 = Array{Float32,3}(undef, size(G.z)..., 3)
		for k in 1:3; z3[:, :, k] .= G.z .* k; end
		C = IG._cube_from_slabs(z3, G)
		C.v = [2025.1, 2025.2, 2025.3]
		series = "NDVI cube over RGB"
		IG._open_ram_cube!(h, C, series, false)        # the GUI's non-empty branch, verbatim
		IG._adopt_derived!(h, series, IG._cube_layer_view(C, 1))
		IG._unshade_grid!(h, series)
		GC.@preserve series IG._on_cube_slider(h, Base.unsafe_convert(Cstring, series))
		checks() = (for _ in 1:10; IG._pump_once(); sleep(0.02); end;
		            unsafe_string(ccall(_test_fn(:gmtvtk_objtree_checks_test), Cstring, (Ptr{Cvoid},), h)))
		function cube_on_rgb_off(t)
			L = split(t, '\n')
			i = findfirst(l -> strip(l) == "[x] $series", L)
			i === nothing && return false
			surf = findnext(l -> occursin("Surface", l), L, i)
			surf !== nothing && occursin("[x]", L[surf]) && !any(l -> occursin("[x] RGB date", l), L)
		end
		@test cube_on_rgb_off(checks())
		for k in (1, 2, 0)                             # the slider: layers 2, 3, back to 1
			nm = IG._CUBE_ACTIVE[h]                    # the cube the dock names
			GC.@preserve nm IG._on_load_cube_layer(h, Base.unsafe_convert(Cstring, nm), Cint(k), Cint(0))
			@test cube_on_rgb_off(checks())
			@test IG._active_cube(h).cur.layer == k + 1
		end
	finally
		RemoteSGui.close_win(h)
	end
end

@testitem "HLS true colour: the dates are ONE element stepped by the cube layer slider and by Make movie's set_layer!" tags=[:gui, :remotes] setup=[RemoteSGui, GmtvtkTest] begin
	IG = InteractiveGMT
	GMT = IG.GMT
	h = RemoteSGui.open_empty("rgb series")
	try
		cols = [(255, 0, 0), (0, 255, 0), (0, 0, 255)]
		imgs = GMT.GMTimage[]
		for c in cols
			A = zeros(UInt8, 20, 30, 3)
			for b in 1:3; A[:, :, b] .= c[b]; end
			push!(imgs, GMT.mat2img(A; x = [0.0, 29.0], y = [0.0, 19.0]))
		end
		name = "RGB series test"
		IG._rs_deliver(h, imgs[1], name, "test")
		IG._open_ram_image_series!(h, imgs, ["2025-01-01 S30", "2025-01-11 L30", "2025-01-21 S30"], name)
		GC.@preserve name IG._on_cube_slider(h, Base.unsafe_convert(Cstring, name))
		fig = IG._FIGREG[h]
		dir = mktempdir()
		function centre(k)
			for _ in 1:10; IG._pump_once(); sleep(0.02); end
			f = joinpath(dir, "c$k.png");  IG.save_png(fig, f)
			img = GMT.gdalread(f);  A = img isa AbstractArray ? img : img.image
			A3 = reshape(A, size(A, 1), size(A, 2), :)
			Tuple(Int.(A3[size(A3, 1) ÷ 2, size(A3, 2) ÷ 2, 1:3]))
		end
		@test centre(0) == cols[1]
		GC.@preserve name IG._on_load_cube_layer(h, Base.unsafe_convert(Cstring, name), Cint(1), Cint(0))   # the slider, layer 2
		@test centre(1) == cols[2]
		@test IG.nlayers(fig) == 3                             # Make movie's layer source sees the series
		IG.set_layer!(fig, 3)
		@test centre(2) == cols[3]
		@test IG._CUBES[h][name].cur.layer == 3
		# ONE element: no per-date rows, the series' own image is still the one in the registry
		objs = [o[2] for o in IG._SCENE_OBJS[h] if o[1] === :image]
		@test objs == [name]
		@test only(o[3] for o in IG._SCENE_OBJS[h] if o[1] === :image) === imgs[3]
		# Pictures have no palette and no value range: the slider offers neither (nor RAM / netCDF save) ...
		Libdl = IG.Libdl
		GmtvtkTest._load_test_library(); tl = GmtvtkTest._TEST_DLL[]
		w(f, nm) = ccall(Libdl.dlsym(tl, f), Cint, (Cstring,), nm)
		for nm in ("globalScaleCheck", "paletteBtn", "loadRamBtn", "saveCubeBtn")
			@test w(:gmtvtk_widget_hidden_test, nm) == 1
		end
		# ... and it carries "Make movie…", which opens Tools > Make movie on its LAYERS source.
		@test w(:gmtvtk_widget_hidden_test, "movieBtn") == 0
		@test w(:gmtvtk_widget_click_test, "movieBtn") == 1
		for _ in 1:10; IG._pump_once(); sleep(0.02); end
		@test w(:gmtvtk_widget_checked_test, "rbLayers") == 1	finally
		RemoteSGui.close_win(h)
	end
end

@testitem "HLS: RGB dates + an index cube -- the layer slider follows the element turned on in Scene Objects" tags=[:gui, :remotes] setup=[RemoteSGui, GmtvtkTest] begin
	IG = InteractiveGMT
	GMT = IG.GMT
	Libdl = IG.Libdl
	GmtvtkTest._load_test_library(); tl = GmtvtkTest._TEST_DLL[]
	w(f, nm) = ccall(Libdl.dlsym(tl, f), Cint, (Cstring,), nm)
	pump() = for _ in 1:15; IG._pump_once(); sleep(0.02); end
	# the user's click on a Scene Objects box (QCheckBox::click): returns the box's state after it
	click(path) = (r = ccall(Libdl.dlsym(tl, :gmtvtk_objrow_click_test), Cint, (Ptr{Cvoid}, Cstring), h, path); pump(); r)
	step(k) = (ccall(Libdl.dlsym(tl, :gmtvtk_widget_set_value_test), Cint, (Cstring, Cint), "layerSpin", Cint(k)); pump())
	h = RemoteSGui.open_empty("rgb + ndvi follow")
	try
		# the RGB run: ONE image element, 3 dates on the slider; left on its date 2
		imgs = GMT.GMTimage[]
		for c in ((255, 0, 0), (0, 255, 0), (0, 0, 255))
			A = zeros(UInt8, 12, 15, 3);  for b in 1:3; A[:, :, b] .= c[b]; end
			push!(imgs, GMT.mat2img(A; x = [0.0, 14.0], y = [0.0, 11.0]))
		end
		rgb = "RGB S30 test"
		IG._rs_deliver(h, imgs[1], rgb, "test")
		IG._open_ram_image_series!(h, imgs, ["d1", "d2", "d3"], rgb)
		GC.@preserve rgb IG._on_cube_slider(h, Base.unsafe_convert(Cstring, rgb))
		step(2)
		# the NDVI run over it: the GUI's non-empty branch, verbatim; left on its layer 3
		G = GMT.mat2grid(rand(Float32, 12, 15); x = [0.0, 14.0], y = [0.0, 11.0])
		z3 = Array{Float32,3}(undef, size(G.z)..., 4)
		for k in 1:4; z3[:, :, k] .= G.z .* k; end
		C = IG._cube_from_slabs(z3, G);  C.v = [2025.1, 2025.2, 2025.3, 2025.4]
		ndvi = "NDVI S30 test"
		IG._open_ram_cube!(h, C, ndvi, false)
		IG._adopt_derived!(h, ndvi, IG._cube_layer_view(C, 1))
		IG._unshade_grid!(h, ndvi)
		GC.@preserve ndvi IG._on_cube_slider(h, Base.unsafe_convert(Cstring, ndvi))
		step(3)
		@test IG._CUBE_ACTIVE[h] == ndvi && w(:gmtvtk_widget_value_test, "layerSpin") == 3
		@test w(:gmtvtk_widget_hidden_test, "globalScaleCheck") == 0
		# the user turns the RGB dates on: the slider drives THEM, on their own date 2, picture controls
		@test click(rgb) == 1
		@test IG._CUBE_ACTIVE[h] == rgb
		@test w(:gmtvtk_widget_value_test, "layerSpin") == 2
		@test w(:gmtvtk_widget_hidden_test, "globalScaleCheck") == 1
		step(3)                                                         # a slider step lands on the RGB
		@test only(o[3] for o in IG._SCENE_OBJS[h] if o[1] === :image && o[2] == rgb) === imgs[3]
		@test IG._CUBES[h][ndvi].cur.layer == 3                         # the NDVI kept its own layer
		# both on screen; the NDVI turned off and on again: the slider drives it, on its layer 3, value controls
		@test click(ndvi) == 0
		@test IG._CUBE_ACTIVE[h] == rgb
		@test click(ndvi) == 1
		@test IG._CUBE_ACTIVE[h] == ndvi && w(:gmtvtk_widget_value_test, "layerSpin") == 3
		@test w(:gmtvtk_widget_hidden_test, "globalScaleCheck") == 0
		# the RGB off, then the NDVI off: the slider stays on the NDVI (nothing else on screen) ...
		@test click(rgb) == 0
		@test IG._CUBE_ACTIVE[h] == ndvi
		# ... the RGB on again: back to it, on its date 3
		@test click(rgb) == 1
		@test IG._CUBE_ACTIVE[h] == rgb && w(:gmtvtk_widget_value_test, "layerSpin") == 3
		# and the slider driving the RGB while the NDVI goes off leaves it there
		@test click(ndvi) == 0
		@test IG._CUBE_ACTIVE[h] == rgb
	finally
		RemoteSGui.close_win(h)
	end
end

@testitem "Two cubes in one window: EACH CUBE IS ITS OWN -- its slider, layer, palette, colours, RAM, save never touch the other (SACRED_LAW)" tags=[:gui, :remotes] setup=[RemoteSGui, GmtvtkTest] begin
	IG = InteractiveGMT
	GMT = IG.GMT
	Libdl = IG.Libdl
	GmtvtkTest._load_test_library(); tl = GmtvtkTest._TEST_DLL[]
	w(f, nm) = ccall(Libdl.dlsym(tl, f), Cint, (Cstring,), nm)
	pump() = for _ in 1:15; IG._pump_once(); sleep(0.02); end
	step(k) = (ccall(Libdl.dlsym(tl, :gmtvtk_widget_set_value_test), Cint, (Cstring, Cint), "layerSpin", Cint(k)); pump())
	cube(G, scale, n) = (z3 = Array{Float32,3}(undef, size(G.z)..., n);
	                     for k in 1:n; z3[:, :, k] .= G.z .* scale .* k; end;
	                     C = IG._cube_from_slabs(z3, G); C.v = collect(2025.0 .+ (1:n) ./ 10); C)
	h = RemoteSGui.open_empty("two cubes")
	try
		G = GMT.mat2grid(0.1f0 .+ rand(Float32, 12, 15); x = [0.0, 14.0], y = [0.0, 11.0])
		# cube A (NDVI-like, values ~0..2): the window's base, its slider on layer 2
		A = cube(G, 1f0, 4);  na = "NDVI cube A"
		IG._open_ram_cube!(h, A, na, true)
		pump();  step(2)
		@test IG._CUBE_ACTIVE[h] == na && IG._CUBES[h][na].cur.layer == 2
		rgbA = IG._grid_rgb_at(h, -1, 0.5)                  # cube A's own colours (the base LUT)
		@test rgbA !== nothing
		# cube B (values ~100..800), an EXTRA, the HLS non-empty branch verbatim
		B = cube(G, 100f0, 3);  nb = "EVI cube B"
		IG._open_ram_cube!(h, B, nb, false)
		IG._adopt_derived!(h, nb, IG._cube_layer_view(B, 1))
		IG._unshade_grid!(h, nb)
		pump()
		@test IG._CUBES[h][na].cur.layer == 2               # mounting B left A where it was
		GC.@preserve nb IG._on_cube_slider(h, Base.unsafe_convert(Cstring, nb))
		pump()
		# pointing the slider at B must not fire a layer load at A (the old setValue(1) reset A to 1)
		@test IG._CUBE_ACTIVE[h] == nb && IG._CUBES[h][na].cur.layer == 2
		@test w(:gmtvtk_widget_enabled_test, "loadRamBtn") == 0   # B is in RAM: the button says so
		tagB = ccall(IG._fn(:gmtvtk_active_grid_tag_h), Cint, (Ptr{Cvoid},), h)
		@test tagB >= 0
		# B's slider + "global min/max": B's own LUT goes to B's whole range, A's LUT is untouched
		step(3)
		GC.@preserve nb IG._on_load_cube_layer(h, Base.unsafe_convert(Cstring, nb), Cint(2), Cint(1))
		pump()
		@test IG._CUBES[h][nb].cur.layer == 3 && IG._CUBES[h][na].cur.layer == 2
		@test IG._grid_rgb_at(h, -1, 0.5) == rgbA           # B's colours never land on A
		lo, hi = IG._CUBES[h][nb].info.zmin, IG._CUBES[h][nb].info.zmax
		@test IG._grid_rgb_at(h, tagB, lo) != IG._grid_rgb_at(h, tagB, hi)
		# a palette applied to B (the real road: gmtvtk_set_cpt_grid names the grid) is B's, not A's
		cz, crgb, n = IG._cpt_nodes_range(lo, hi, :gray)
		ccall(IG._fn(:gmtvtk_set_cpt_grid), Cvoid, (Ptr{Cvoid}, Cint, Ptr{Float64}, Ptr{Float64}, Cint),
		      h, tagB, cz, crgb, Cint(n))
		@test IG._CUBES[h][nb].cpt !== nothing && IG._CUBES[h][na].cpt === nothing
		@test IG._grid_rgb_at(h, -1, 0.5) == rgbA
		# B's next layer wears B's palette (grey), on B's own LUT
		step(1)
		g = IG._grid_rgb_at(h, tagB, (lo + hi) / 2)
		@test g !== nothing && g[1] ≈ g[2] ≈ g[3]
		@test IG._grid_rgb_at(h, -1, 0.5) == rgbA
		# back to A: A's own layer and state, B keeps its own
		GC.@preserve na IG._on_cube_slider(h, Base.unsafe_convert(Cstring, na))
		pump()
		@test IG._CUBE_ACTIVE[h] == na
		@test IG._CUBES[h][nb].cur.layer == 1 && IG._CUBES[h][nb].cpt !== nothing
		@test IG._CUBES[h][na].cpt === nothing
		# the dock's Save writes THE CUBE IT NAMES: A's layers, not B's
		p = joinpath(mktempdir(), "a.nc")
		@test GC.@preserve p na IG._on_cube_save(h, Base.unsafe_convert(Cstring, na), Base.unsafe_convert(Cstring, p)) == 0
		@test IG._cube_probe(p)[1] == 4
		@test isequal(collect(IG._zmat(IG._read_cube_layer(p, 2))), collect(IG._zmat(IG._cube_layer_view(A, 2))))
	finally
		RemoteSGui.close_win(h)
	end
end

@testitem "Cube dock 'Save as 3-D netCDF': a row-major cube kept in memory is written exact, dates kept, and left untouched" tags=[:gui, :remotes] setup=[RemoteSGui] begin
	IG = InteractiveGMT
	GMT = IG.GMT
	h = RemoteSGui.open_empty("cube save")
	try
		# row-major (TRB), uneven dates: what an HLS cube kept in memory is
		nx, ny, n = 15, 12, 3
		z = Float32.(reshape(1:nx*ny*n, nx, ny, n))          # x fastest, rows from the north
		G = GMT.mat2grid(rand(Float32, ny, nx); x = [0.0, 14.0], y = [0.0, 11.0])
		C = IG._cube_from_slabs(Array{Float32,3}(undef, ny, nx, n), G)
		C.z = z;  C.layout = "TRB";  C.v = [2025.10, 2025.13, 2025.40]
		ref = [copy(collect(IG._zmat(IG._cube_layer_view(C, k)))) for k in 1:n]
		z0 = copy(C.z)
		name = "row-major cube"
		IG._open_ram_cube!(h, C, name, true)
		GC.@preserve name IG._on_cube_slider(h, Base.unsafe_convert(Cstring, name))
		p = joinpath(mktempdir(), "saved.nc")
		@test GC.@preserve p name IG._on_cube_save(h, Base.unsafe_convert(Cstring, name), Base.unsafe_convert(Cstring, p)) == 0
		@test isequal(C.z, z0) && C.layout == "TRB"              # the cube on screen is untouched
		@test IG._cube_probe(p)[1] == n
		for k in 1:n
			@test isequal(collect(IG._zmat(IG._read_cube_layer(p, k))), ref[k])
		end
		@test IG._cube_layer_coords(p, IG._read_cube_layer(p, 1), n) ≈ C.v      # the real dates, not 1..n
	finally
		RemoteSGui.close_win(h)
	end
end
