# :gui scenarios for Geophysics > Seismology > Earth models (SphModel) (src/sphmodel_dialog.jl,
# deps/ui/remotes_sphmodel.ui), with a small model whose values are known: v = 5 + sin(lat).

@testmodule SphModelFix begin
function model(dir::String; prm="vs", mean=true)
	mkpath(joinpath(dir, "mantle"));  mkpath(joinpath(dir, "1D_mean"))
	a00, a01 = 5 * sqrt(4pi), sqrt(4pi / 3)
	for (z, r1, r2) in ((2, 0.9356458, 0.9874431), (3, 0.8979751, 0.9356458), (4, 0.5462085, 0.8979751))
		write(joinpath(dir, "mantle", "knots_Z$z.dat"), "#header\n2\n1\n$r1\n$r2\n")
		open(joinpath(dir, "mantle", "mns_Z$(z)_$prm.dat"), "w") do io
			println(io, "#coefficients  Nmax = 1  NS = 2")
			for s in 0:1, (n, m, a) in ((0, 0, a00), (1, 0, a01), (1, 1, 0.0))
				println(io, " (A^$(m)_$n)_$s = $a\n (B^$(m)_$n)_$s = 0.0")
			end
		end
	end
	mean && write(joinpath(dir, "1D_mean", "$prm.dat"), "#ndep: 2\n#header\n-5 5 5\n2891 5 5\n")
	return dir
end
# The last model opened, in the entry of the test runs: the user's own is never touched
saved(IG) = (IG._sphmodel_setting("dir"), IG._sphmodel_setting("prm"))
kv(dir, what, more...) = ["tool=sphmodel", "what=$what", "p_dir=$dir", "p_prm=vs", "p_val_idx=0", "p_nmax=", "p_depth=300", "p_z0=100",
	"p_z1=2800", "p_dz=100", "p_rg_w=-180", "p_rg_e=180", "p_rg_s=-90", "p_rg_n=90", "p_inc=10", "p_lon1=0", "p_lat1=0", "p_lon2=0",
	"p_lat2=90", more...]
end

@testitem "sphmodel: the Seismology entry builds its dialog, and its buttons work" tags=[:gui, :sphmodel] setup=[RemoteSGui, GmtvtkTest, SphModelFix] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	f = viz(IG.GMT.peaks())
	dir = SphModelFix.model(mktempdir())
	old = SphModelFix.saved(IG)
	real = IG._RS_TOOLS["sphmodel"]
	asked = Dict{String,String}[]
	SphModelFix.model(dir; prm="rho")
	IG._sphmodel_remember(dir, "rho")				# the last model opened, not the default parameter
	IG._RS_TOOLS["sphmodel"] = (s, d, io) -> (push!(asked, copy(d)); real(s, d, io))
	title = "Earth models (SphModel)"
	press(b) = ccall(_test_fn(:gmtvtk_dialog_button_test), Cint, (Cstring, Cstring, Cint, Ptr{UInt8}, Cint), title, b, 1, C_NULL, 0)
	try
		@test ccall(_test_fn(:gmtvtk_menu_trigger_test), Cint, (Ptr{Cvoid}, Cstring), f.h, "Seismology/$title") == 2
		t0 = time()				# The page opens the menu again, and the dialog waits for it to close
		while isempty(asked) && time() - t0 < 4
			IG._pump_once();  sleep(0.02)
		end
		@test !isempty(asked) && asked[1]["what"] == "init"
		@test ccall(_test_fn(:gmtvtk_window_owned_test), Cint, (Cstring,), "RemoteSSphmodel") == 1
		@test press("p_section") == 1
		@test asked[end]["p_section"] == "1" && asked[end]["p_dir"] == dir && asked[end]["p_prm"] == "rho"		# filled in by init
		@test asked[1]["p_volume"] == "1"			# 3-D is what the dialog opens on
		@test press("p_map") == 1 && press("run_show") == 1
		@test asked[end]["what"] == "show"
		@test ccall(IG._fn(:gmtvtk_has_element_h), Cint, (Ptr{Cvoid}, Cstring), f.h, "drho [%] at 100.0 km") == 1 ||
		      any(o -> o[2] == "drho [%] at 100.0 km", get(IG._SCENE_OBJS, f.h, []))
		shot = get(ENV, "SPHMODEL_SHOT", "")
		isempty(shot) || ccall(_test_fn(:gmtvtk_pt_picker_shot_test), Cint, (Cstring, Cstring), title, shot)
	finally
		IG._RS_TOOLS["sphmodel"] = real
		IG._sphmodel_remember(old...)
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "sphmodel: map, cube and section" tags=[:gui, :sphmodel] setup=[RemoteSGui, SphModelFix] begin
	IG = InteractiveGMT
	kv = SphModelFix.kv
	dir = SphModelFix.model(mktempdir())
	old = SphModelFix.saved(IG)
	h = RemoteSGui.open_empty("sphmodel")
	objs(s) = Dict(o[2] => o[3] for o in get(IG._SCENE_OBJS, s, []))
	try
		# into an empty window, then beside what is there
		ok, r = RemoteSGui.rs(h, kv(dir, "show", "p_map=1"))
		@test ok == 1 && occursin("\"dvs [%] at 300.0 km\"", r)
		@test SphModelFix.saved(IG) == (dir, "vs")			# remembered, in iGMT.ini
		@test ccall(IG._fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), h) == 1 && haskey(IG._LIB_FNS, :gmtvtk_shade_pbr_h)
		G = objs(h)["dvs [%] at 300.0 km"]
		@test G.z[end, 1] ≈ 100 * log(6 / 5) && G.range[1:4] == [-180, 180, -90, 90]
		ok, r = RemoteSGui.rs(h, kv(dir, "show", "p_map=1", "p_val_idx=1", "p_rg_w=0", "p_rg_e=40", "p_rg_s=0", "p_rg_n=30"))
		@test ok == 1
		G = objs(h)["vs [km/s] at 300.0 km"]
		@test G.range[1:4] == [0, 40, 0, 30] && G.z[end, 1] ≈ 5.5
		ok, r = RemoteSGui.rs(h, kv(dir, "show", "p_map=1"))		# the same again: a second element
		@test ok == 1 && occursin("at 300.0 km (2)\"", r)
		ok, r = RemoteSGui.rs(h, kv(dir, "show", "p_cube=1"))
		@test ok == 1 && occursin("28 depths", r)
		@test size(IG._CUBES[h]["dvs [%] 100.0-2800.0 km"].ram.z) == (19, 37, 28)

		# the volume: longitude fastest, then latitude, then depth from the deepest; z = -depth
		ok, r = RemoteSGui.rs(h, kv(dir, "show", "p_volume=1", "p_rg_w=0", "p_rg_e=40"))
		@test ok == 1 && occursin("\"dvs [%] 100.0-2800.0 km volume\"", r)
		V = objs(h)["dvs [%] 100.0-2800.0 km volume"]
		@test size(V.z) == (19, 5, 28) && V.v[1] == -2800 && V.v[end] == -100 && V.v_unit == "km"
		v = reshape(vec(V.z), 5, 19, 28)
		@test all(j -> all(≈(100 * log((5 + sind(-100 + 10j)) / 5); atol=1e-3), @view v[:, j, :]), 1:19)
		@test ccall(IG._fn(:gmtvtk_volume_slice_at_h), Cint, (Ptr{Cvoid}, Cstring, Cint), h, "dvs [%] 100.0-2800.0 km volume", 2) == 27
		f = iview(depthcube(SphModel(dir, "vs"), [100, 500, 2000]; inc=30))		# and from Julia
		@test size(objs(f.h)["vs [km/s]"].z) == (7, 13, 3)
		RemoteSGui.close_win(f.h)

		# the section opens in another window
		delete!(IG._FIGREG, f.h)			# closed above: a new window may get the same address
		before = Set(keys(IG._FIGREG))
		ok, r = RemoteSGui.rs(h, kv(dir, "show", "p_section=1"))
		@test ok == 1 && occursin("Section of 10008 km", r)
		new = setdiff(Set(keys(IG._FIGREG)), before)
		@test length(new) == 1
		foreach(RemoteSGui.close_win, new)

		# what the user gets wrong is said
		for (more, msg) in ((["p_map=1", "p_depth=abc"], "must be a number"), (["p_map=1", "p_depth=20"], "no crust folder"), (["p_rg_e=-190"], "W < E"),
		                    (["p_inc=0"], "grid step"), (["p_nmax=x"], "whole number"), (["p_prm="], "There is no model"),
		                    (["p_section=1", "p_lat2=0"], "same point"), (["p_section=1", "p_lon2=180", "p_lat2=0"], "opposite points"), (["p_cube=1", "p_z1=50"], "go down"))
			ok, r = RemoteSGui.rs(h, kv(dir, "show", more...))
			@test ok == 0 && occursin(msg, r)
		end
		IG._take_tool_errors!()
	finally
		IG._sphmodel_remember(old...)
		RemoteSGui.close_win(h)
	end
end

@testitem "sphmodel: a model is downloaded and becomes the default one" tags=[:gui, :sphmodel] setup=[RemoteSGui, SphModelFix] begin
	IG = InteractiveGMT
	src, to = SphModelFix.model(mktempdir()), mktempdir()
	sha(p) = bytes2hex(IG.Pkg.GitTools.blob_hash(p))
	files = [(replace(relpath(joinpath(r, f), src), '\\' => '/'), filesize(joinpath(r, f)), sha(joinpath(r, f))) for (r, _, fs) in walkdir(src) for f in fs]
	url = "file:///" * lstrip(replace(src, '\\' => '/'), '/') * "/"
	old = SphModelFix.saved(IG)
	h = RemoteSGui.open_empty("sphmodel download")
	function get(dir; files=files, kw...)
		io = IOBuffer()
		IG._sphmodel_download!(h, Dict("p_dldir" => dir, "p_dir" => ""), io; url, files, kw...)
		return String(take!(io))
	end
	dest = joinpath(to, "gladm25")
	try
		@test get("") == "askdir:p_dldir=download\tgladm25\n"				# no folder: it is asked for
		r = get(to)
		@test occursin("set:p_dir=$dest\n", r) && occursin("items:p_prm=vs\n", r) && occursin("GLAD-M25 is in", r)
		@test all(f -> read(joinpath(dest, f[1])) == read(joinpath(src, f[1])), files)
		@test SphModelFix.saved(IG) == (dest, "vs")
		knots = joinpath(dest, "mantle", "knots_Z2.dat")
		write(knots, replace(read(knots, String), "\n" => "\r\n"))			# as git writes it on Windows
		@test occursin("already in", get(dest))
		rm(knots)
		@test occursin("GLAD-M25 is in", get(to)) && isfile(knots)			# goes on with what is missing
		write(knots, "mine")
		@test_throws "not touched" get(to)
		@test read(knots, String) == "mine"
		bad = mktempdir()
		@test_throws "did not arrive whole" get(bad; files=[(files[1][1], files[1][2], "0"^40)])
		@test !any(f -> endswith(f, ".part") || endswith(f, ".dat"), [f for (_, _, fs) in walkdir(bad) for f in fs])
		@test_throws "You stopped it" get(mktempdir(); stopped=() -> true)
		@test ccall(IG._fn(:gmtvtk_progress_stopped), Cint, ()) == 0
		@test_throws "whole path" get("somewhere")
		# the list of the real model has all that the reader needs
		names = first.(IG._GLAD_FILES)
		@test all(p -> all(f -> f in names, ("crust/$p.tar.xz", "1D_mean/$p.dat", ("mantle/mns_Z$(z)_$p.dat" for z in 2:4)...)), ("vsv", "vsh", "vpv", "vph", "eta", "rho"))
	finally
		IG._sphmodel_remember(old...)
		RemoteSGui.close_win(h)
	end
end

@testitem "sphmodel: the dialog follows the folder and the line picked" tags=[:gui, :sphmodel] setup=[RemoteSGui, SphModelFix] begin
	IG = InteractiveGMT
	kv = SphModelFix.kv
	dir = SphModelFix.model(mktempdir())
	SphModelFix.model(dir; prm="rho", mean=false)
	h = RemoteSGui.open_empty("sphmodel line")
	try
		ok, r = RemoteSGui.rs(h, kv(dir, "refresh", "p_volume=0", "p_map=1"))
		@test SphModelFix.saved(IG) == (dir, "vs") && IG._sphmodel_key("dir") == "sphmodel_test/dir"		# remembered when chosen, without Show
		@test ok == 1 && occursin("items:p_prm=rho\tvs\n", r) && occursin("set:p_prm=1\n", r)
		@test occursin("enable:p_depth=1", r) && occursin("enable:p_lon1=0", r) && occursin("enable:p_val=1", r)
		ok, r = RemoteSGui.rs(h, kv(joinpath(dir, "mantle"), "refresh", "p_section=1", "p_prm=rho"))		# an inner folder, no mean
		@test ok == 1 && occursin("set:p_prm=0\n", r) && occursin("enable:p_val=0", r) && occursin("enable:p_lon1=1", r)
		ok, r = RemoteSGui.rs(h, kv(mktempdir(), "refresh"))
		@test ok == 1 && occursin("No model here", r)

		D = IG.GMT.mat2ds([10.0 20.0; 15.0 0.0; 30.0 -40.0])
		IG._drop_into(h, D, "track"; promote=true)
		ok, r = RemoteSGui.rs(h, kv(dir, "line", "p_map=1", "picked=track"))
		@test ok == 1 && occursin("set:p_section=1", r) && occursin("set:p_lon1=10.0\n", r) && occursin("set:p_lat1=20.0\n", r)
		@test occursin("set:p_lon2=30.0\n", r) && occursin("set:p_lat2=-40.0\n", r)
		ok, r = RemoteSGui.rs(h, kv(dir, "line", "picked=nothing"))
		@test ok == 0 && occursin("no longer in the window", r)
		IG._take_tool_errors!()
	finally
		RemoteSGui.close_win(h)
	end
end
