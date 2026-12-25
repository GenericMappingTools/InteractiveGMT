# sphmodel_dialog.jl: Geophysics > Seismology > "Earth models (SphModel)…": maps, cubes and vertical sections of a
# SphModel Earth model (sphglltools.jl). One more tool of the Remote sensing dialog family (RemoteSDialog,
# 70_window.cpp, over deps/ui/remotes_sphmodel.ui): same wire protocol, same busy notice.
#
# A volume goes into the window through the door every Earth model uses (`_push_volume`, volume.jl). A map or a stack of
# maps goes through the doors of every computed grid (`_add_grid_to_scene`) and cube (`_open_ram_cube!`), and `_adopt_derived!`. A section is distance x depth, not lon/lat, so it never lands
# beside a map: it opens in its own window (`_view_grid`).

# The last model opened, folder and parameter: the next dialog opens on it, in this session or another (iGMT.ini). Kept
# as soon as a folder with a model is chosen. A test run has an entry of its own: it never touches the user's.
_sphmodel_key(k::String) = (_TEST_MODE[] ? "sphmodel_test/" : "sphmodel/") * k

function _sphmodel_setting(key::String)::String
	buf = Vector{UInt8}(undef, 4096)
	n = ccall(_fn(:gmtvtk_setting_get), Cint, (Cstring, Ptr{UInt8}, Cint), _sphmodel_key(key), buf, Cint(length(buf)))
	return n > 0 ? String(buf[1:n]) : ""
end

function _sphmodel_remember(dir::String, prm::String)
	for (k, v) in (("dir", dir), ("prm", prm))
		_sphmodel_setting(k) == v || ccall(_fn(:gmtvtk_setting_set), Cvoid, (Cstring, Cstring), _sphmodel_key(k), v)
	end
end

# The model folder for what is in the box: the folder itself, or its parent when one of the inner ones was chosen
function _sphmodel_dir(s::String)::String
	isempty(s) && return ""
	p = rstrip(s, ['/', '\\'])
	return basename(p) in ("mantle", "crust", "1D_mean") ? dirname(p) : String(p)
end

# Parameters with the three mantle zones that a model needs
function _sphmodel_prms(dir::String)::Vector{String}
	m = joinpath(dir, "mantle")
	isdir(m) || return String[]
	fs = Set(readdir(m))
	prms = String[f[8:end-4] for f in fs if startswith(f, "mns_Z2_") && endswith(f, ".dat")]
	return sort!(filter(p -> "mns_Z3_$p.dat" in fs && "mns_Z4_$p.dat" in fs, prms))
end

function _sphmodel_num(d::Dict{String,String}, k::String, what::String)::Float64
	v = tryparse(Float64, _rs_get(d, k))
	(v === nothing || !isfinite(v)) && error("$what must be a number (got \"$(_rs_get(d, k))\").")
	return v
end

function _sphmodel_depths(d::Dict{String,String})::Vector{Float64}
	z0, z1, dz = _sphmodel_num(d, "p_z0", "The first depth"), _sphmodel_num(d, "p_z1", "The last depth"),
	             _sphmodel_num(d, "p_dz", "The step between depths")
	(z1 > z0 && 0 < dz <= z1 - z0) || error("The depths must go down, with a step that fits between them (got $z0 to $z1 every $dz km).")
	(z1 - z0) / dz < 20000 || error("Too many depths: use a larger step.")
	return collect(z0:dz:z1)
end

# The dialog as it must look for the folder and result chosen: parameters, enabled boxes, status
function _sphmodel_refresh!(io::IOBuffer, d::Dict{String,String})::Bool
	dir  = _sphmodel_dir(_rs_get(d, "p_dir"))
	prms = _sphmodel_prms(dir)
	k    = something(findfirst(==(_rs_get(d, "p_prm")), prms), findfirst(==("vs"), prms), findfirst(==("vsv"), prms), 1)
	_rs_items(io, "p_prm", prms)
	isempty(prms) || (_rs_set(io, "p_prm", k - 1);  _sphmodel_remember(dir, prms[k]))

	section, map = _rs_on(d, "p_section"), _rs_on(d, "p_map")
	_rs_enable(io, "p_depth", map)
	foreach(w -> _rs_enable(io, w, !map), ("p_z0", "p_z1", "p_dz"))
	foreach(w -> _rs_enable(io, w, !section), ("p_rg_w", "p_rg_e", "p_rg_s", "p_rg_n", "p_inc", "run_global"))
	foreach(w -> _rs_enable(io, w, section), ("lbl_a", "p_lon1", "p_lat1", "lbl_b", "p_lon2", "p_lat2"))

	mean = !isempty(prms) && isfile(joinpath(dir, "1D_mean", prms[k] * ".dat"))
	_rs_enable(io, "p_val", mean || isempty(prms))
	(mean || isempty(prms)) || _rs_set(io, "p_val", 1)
	_rs_status(io, isempty(dir)  ? "Choose the folder of the model, or download one below." :
	               !isdir(dir)   ? "There is no folder $dir" :
	               isempty(prms) ? "No model here: the folder needs a folder \"mantle\" with the files mns_Z2_*.dat, mns_Z3_*.dat and mns_Z4_*.dat." :
	               mean          ? "$(length(prms)) parameter(s) found." :
	                               "$(prms[k]) has no mean model (1D_mean/$(prms[k]).dat): absolute values only.")
	return true
end

# pickline_line: the first and last points of the line clicked, drawn or imported, in lon/lat
function _sphmodel_line!(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	nm = _rs_get(d, "picked")
	Ds = _poly_layer(scene, nm)
	isempty(Ds) && (Ds = _overlay_layer(scene, nm))
	isempty(Ds) && error("The line \"$nm\" is no longer in the window.")
	M = Matrix{Float64}(Ds[1].data[[1, end], 1:2])
	srs = _window_srs(scene)
	(isempty(srs) || _project_is_geog(srs)) || (M = _vector_xy_project(M, srs, _LONLAT))
	(all(abs.(M[:, 1]) .<= 360) && all(abs.(M[:, 2]) .<= 90)) || error("The line \"$nm\" is not in longitude and latitude.")
	M[1, :] == M[2, :] && error("\"$nm\" is closed: a section needs an open line.")
	d["p_volume"] = d["p_map"] = d["p_cube"] = "0";  d["p_section"] = "1"
	_sphmodel_refresh!(io, d)
	_rs_set(io, "p_section", 1)
	foreach((w, v) -> _rs_set(io, w, round(v; digits=4)), ("p_lon1", "p_lat1", "p_lon2", "p_lat2"), permutedims(M))
	_rs_status(io, "The section goes from the first to the last point of \"$nm\".")
	return true
end

# ── "Get a model": GLAD-M25 from its repository ─────────────────────────────────────────────────────────────

# One version of the repository, and its files with their size and git checksum: what arrives is known to be whole
const _GLAD_URL = "https://raw.githubusercontent.com/caiociardelli/gladm25/2d10913239f53c8a86c706e51b58f4724c5f1474/"
const _GLAD_FILES = [
	("crust/vsv.tar.xz", 47401368, "5dcd0e7853802b1bffddb492ebffb84148f612db"),
	("crust/vpv.tar.xz", 46419300, "c9c74218cf573650de4b0bdcfbeea2485064f19b"),
	("crust/vsh.tar.xz", 45842032, "d63d9f19f0a145ecf93497579f72f99b49b6281e"),
	("crust/vph.tar.xz", 43130556, "c743de97fe2d45968a2fe50df2d38344f788227d"),
	("crust/rho.tar.xz", 40680064, "5999fc2664e3fd7edc1f6c200c7ed227edd1b60b"),
	("crust/eta.tar.xz", 29396928, "13105f365050ad4d9b17545651717ac30d89dca0"),
	("mantle/mns_Z2_vsv.dat", 4849531, "db6ed1bcbce3c76f4a80943901f661641877ac9b"),
	("mantle/mns_Z4_rho.dat", 4302259, "6726a79331c7d69f27280528cefac4933a3ae5cb"),
	("mantle/mns_Z4_vph.dat", 4302259, "ed7ff11c426f8c23e706f67f8d80836162e8cc78"),
	("mantle/mns_Z4_vpv.dat", 4302259, "bc8f459c99fe73824eb2e68696d6730fb862e208"),
	("mantle/mns_Z4_vsh.dat", 4302259, "db977347d307688229a74f7f0f819e1f922fdb1a"),
	("mantle/mns_Z4_vsv.dat", 4302259, "299f2c424eaa7ac1859040196e474affcda49fd4"),
	("mantle/mns_Z2_vpv.dat", 3689251, "63c5d081e8becf660c357966f5f488412d33d785"),
	("mantle/mns_Z2_vsh.dat", 3689251, "f096cef4e8c67bc3cb79f7d782279c0d97074530"),
	("mantle/mns_Z3_vsv.dat", 3493165, "5800f97fe7ee97032ed9e8d58bc083c24680a679"),
	("mantle/mns_Z2_vph.dat", 2922991, "7392df6bf7cf30faedd96bf9f01be2cb2102437d"),
	("mantle/mns_Z3_vsh.dat", 2853295, "85310e46d20e4c640a5a9339c167370c0d9f8e26"),
	("mantle/mns_Z3_vpv.dat", 2640445, "4a687ce52f4f0ac1016ded04a4b0c42c6db7947c"),
	("mantle/mns_Z2_rho.dat", 2461651, "6746c48d9bfddc6d2b987c4b177e88c67599a8e9"),
	("mantle/mns_Z3_vph.dat", 2051395, "b3f174ed7bb01b5d5fbf5c83e550e9d331ecb058"),
	("mantle/mns_Z2_eta.dat", 1843890, "f290caf0215c7e916802f24403fbf3f07b14d02b"),
	("mantle/mns_Z3_rho.dat", 1699945, "e54174b5cc44fead82b3822a730bb0b2871231f6"),
	("mantle/mns_Z3_eta.dat", 1536594, "9d75d46aa411c85a817d77e72982cb88f543c220"),
	("1D_mean/rho.dat", 156513, "62cbf125f00cac85889f9ed6ada3676b2aa25ec6"),
	("1D_mean/vph.dat", 156509, "c87193b6ce9a4c160d0a813e50ede8499504b167"),
	("1D_mean/vpv.dat", 156509, "df5b4b3b09f49b0be3f28162b8deaebc8b024fbf"),
	("1D_mean/vsh.dat", 156509, "065cd230becd1ebf419be21a0f04d2e333e06392"),
	("1D_mean/vsv.dat", 156509, "807ea0eff6f1f5ff933d7664dc875d8128c1c521"),
	("1D_mean/eta.dat", 156505, "8e4a885545c29208fdb472c2dc8ce9983d3a0609"),
	("LICENSE", 35147, "94a9ed024d3859793618152ea559a168bbcbb5e2"),
	("README.md", 3701, "817a6071625f8961c44ff0efd5a716602e593805"),
	("mantle/mns_Z4_eta.dat", 1038, "8045eb81be58dced8646e4f52f24f7cc0964733c"),
	("mantle/knots_Z4.dat", 206, "32ceb61b657fa7a5f576dc6feef8f51624fb7a52"),
	("mantle/knots_Z2.dat", 157, "475fc2fe2e99ad9c4c51e92949d5164ff41dbb5b"),
	("mantle/knots_Z3.dat", 151, "4027dfcd0a0c04bc6e5c8b4f55ecbfa47394509e"),
]

# Is `path` the file with git checksum `sha`? `text`: also when git wrote it with Windows line ends (a clone)
function _glad_same(path::String, sha::String)::Bool
	bytes2hex(Pkg.GitTools.blob_hash(path)) == sha && return true
	endswith(path, ".xz") && return false
	return mktemp() do tmp, io
		write(io, replace(read(path, String), "\r\n" => "\n"));  close(io)
		bytes2hex(Pkg.GitTools.blob_hash(tmp)) == sha
	end
end

# Download `files` of `url` into `dest`, four at a time. A file already there and right is kept; one that is there and is
# something else is never overwritten. Each file is checked before it takes its name.
function _glad_download(scene::Ptr{Cvoid}, dest::String; url::String=_GLAD_URL, files=_GLAD_FILES,
                        stopped=() -> ccall(_fn(:gmtvtk_progress_stopped), Cint, ()) == 1)
	todo = filter(files) do (f, _, sha)
		p = joinpath(dest, f)
		ispath(p) || return true
		(isfile(p) && _glad_same(p, sha)) || error("$p is there and is not the file of GLAD-M25. It was not touched: choose another folder.")
		return false
	end
	isempty(todo) && return 0
	total = sum(f -> f[2], todo)
	foreach(f -> mkpath(dirname(joinpath(dest, f[1]))), todo)
	diskstat(dest).available > 1.05 * total || error("There is not enough free space in $dest: $(round(Int, total / 1e6)) MB are needed.")

	got = zeros(Int, length(todo));  nextk = Ref(0);  err = Ref{Any}(nothing)
	stop() = err[] === nothing || error("stopped")
	function fetch_file(k::Int)
		f, _, sha = todo[k]
		p = joinpath(dest, f);  part = p * ".part"
		for try_ in 1:3
			try
				GMT.Downloads.download(url * f, part; timeout=1800, progress=(_, now) -> (stop(); got[k] = Int(now)))
				_glad_same(part, sha) || error("$f did not arrive whole.")
				mv(part, p)
				return
			catch e
				rm(part; force=true)
				(err[] === nothing && try_ < 3) || rethrow()
				sleep(1)
			end
		end
	end
	function worker()
		while err[] === nothing && (k = (nextk[] += 1)) <= length(todo)
			try fetch_file(k) catch e; err[] === nothing && (err[] = e) end
		end
	end
	mb(n) = round(Int, n / 1e6)
	_rs_prog_show("Downloading GLAD-M25…")
	try
		tasks = [@async(worker()) for _ in 1:min(4, length(todo))]
		while !all(istaskdone, tasks)
			# The window closed: stop, and touch the progress dialog no more (an update shows it again)
			if scene != C_NULL && ccall(_fn(:gmtvtk_is_alive), Cint, (Ptr{Cvoid},), scene) != 1
				err[] = ErrorException("The window was closed: the download was stopped.")
				break
			end
			if stopped()
				err[] = ErrorException("You stopped it.")		# the transfers under way end at their next bytes
				break
			end
			n = sum(got)
			_rs_prog(min(99, round(Int, 100 * n / total)), "Downloading GLAD-M25: $(mb(n)) of $(mb(total)) MB\nClose this window to stop.")
			sleep(0.2)
		end
		timedwait(() -> all(istaskdone, tasks), 5.0)
	finally
		_rs_prog_close()
	end
	err[] === nothing || error("GLAD-M25 was not downloaded: $(sprint(showerror, err[]))  What did arrive is kept: press Download again to go on.")
	return length(todo)
end

# run_download: the model goes to <folder>/gladm25 and becomes the dialog's model, remembered
function _sphmodel_download!(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer; kw...)::Bool
	dir = String(rstrip(_rs_get(d, "p_dldir"), ['/', '\\']))
	if isempty(dir)
		println(io, "askdir:p_dldir=download\tgladm25")		# asks for the folder, and comes back here
		return true
	end
	isabspath(dir) || error("Give the whole path of the folder (got \"$dir\").")
	dest = lowercase(basename(dir)) == "gladm25" ? dir : joinpath(dir, "gladm25")
	n = _glad_download(scene, dest; kw...)
	d["p_dir"], d["p_prm"] = dest, ""
	_rs_set(io, "p_dir", dest)
	_sphmodel_refresh!(io, d)
	_rs_status(io, (n == 0 ? "GLAD-M25 was already in $dest." : "GLAD-M25 is in $dest.") * " It is now the model of this dialog. Press Show to see it.")
	return true
end

function _rs_sphmodel(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	if what == "init" && isempty(_rs_get(d, "p_dir"))
		last = _sphmodel_setting("dir")
		if !isempty(last) && isdir(last)
			d["p_dir"], d["p_prm"] = last, _sphmodel_setting("prm")
			_rs_set(io, "p_dir", last)
		end
	end
	what in ("init", "refresh") && return _sphmodel_refresh!(io, d)
	what == "rgrect" && return _rs_rgrect_lonlat!(scene, d, io)
	what == "line"   && return _sphmodel_line!(scene, d, io)
	what == "download" && return _sphmodel_download!(scene, d, io)
	if what == "global"
		_rs_set_region!(io, (-180.0, 180.0, -90.0, 90.0))
		return true
	end
	what == "show" || error("unknown request: $what")

	dir = _sphmodel_dir(_rs_get(d, "p_dir"))
	isempty(dir) && error("Choose the folder of the model first.")
	prm = _rs_get(d, "p_prm")
	isempty(prm) && error("There is no model in $dir: it needs a folder \"mantle\" with the files mns_Z2_*.dat, mns_Z3_*.dat and mns_Z4_*.dat.")
	pert = _rs_idx(d, "p_val") == 0
	ns   = _rs_get(d, "p_nmax")
	nmax = isempty(ns) || ns == "all" ? nothing : tryparse(Int, ns)
	(isempty(ns) || ns == "all" || (nmax !== nothing && nmax >= 0)) || error("Max degree must be a whole number, or empty for all (got \"$ns\").")

	m = SphModel(dir, prm)
	try
		_sphmodel_remember(dir, prm)
		return _rs_on(d, "p_section") ? _sphmodel_section(m, d, io, nmax, pert) : _sphmodel_grid(scene, m, d, io, nmax, pert)
	finally
		close(m)
	end
end

_sphmodel_novalues(m) = error("The model has no values there: it covers $(round(m.info.depth_min; digits=1)) to " *
	"$(round(m.info.depth_max; digits=1)) km" * (m.info.has_crust != 0 ? "." : ", and this one has no crust folder, so nothing above 80 km."))

function _sphmodel_section(m::SphModel, d::Dict{String,String}, io::IOBuffer, nmax, pert::Bool)::Bool
	z = _sphmodel_depths(d)
	a = (_sphmodel_num(d, "p_lon1", "The first longitude"), _sphmodel_num(d, "p_lat1", "The first latitude"))
	b = (_sphmodel_num(d, "p_lon2", "The second longitude"), _sphmodel_num(d, "p_lat2", "The second latitude"))
	(abs(a[2]) <= 90 && abs(b[2]) <= 90) || error("Latitudes go from -90 to 90.")
	len = try SphGLLTools.greatcircle(a, b, 2).dist[end] catch; 0.0 end		# it refuses ends with no single great circle
	len > 0.01 || error("The two ends of the section are the same point, or opposite points of the Earth: choose others.")
	s = section(m, a, b, z; inc=min(0.5, len / 200), nmax, pert)
	all(isnan, s.z) && _sphmodel_novalues(m)
	G = iview_recipe(s)
	name = "$(_sphgll_title(s.name)) from ($(a[1]), $(a[2])) to ($(b[1]), $(b[2]))"
	fig = _view_grid(G; title=name, geographic=false)
	_shade_model!(_fig_handle(fig); alone=true)
	_rs_status(io, "Section of $(round(Int, G.range[2])) km, in a window of its own.")
	return true
end

function _sphmodel_grid(scene::Ptr{Cvoid}, m::SphModel, d::Dict{String,String}, io::IOBuffer, nmax, pert::Bool)::Bool
	W, E = _sphmodel_num(d, "p_rg_w", "West"),  _sphmodel_num(d, "p_rg_e", "East")
	S, N = _sphmodel_num(d, "p_rg_s", "South"), _sphmodel_num(d, "p_rg_n", "North")
	inc  = _sphmodel_num(d, "p_inc", "The grid step")
	(-360 <= W < E <= 360 && E - W <= 360 && -90 <= S < N <= 90) || error("The region must have W < E and S < N, in degrees (got $W/$E/$S/$N).")
	0 < inc <= min(E - W, N - S) || error("The grid step must be larger than 0 and fit in the region (got $inc).")
	cube = !_rs_on(d, "p_map")							# many depths: a volume or a stack of maps
	z = cube ? _sphmodel_depths(d) : [_sphmodel_num(d, "p_depth", "The depth")]
	(!cube || length(z) > 1) || error("A volume needs at least two depths.")
	need = 12 * ((E - W) / inc + 1) * ((N - S) / inc + 1) * length(z)		# the Float64 model, and the Float32 one shown
	need < 0.7 * Sys.free_memory() || error("This needs $(round(need / 1e9; digits=1)) GB of memory, more than is free: use a larger step or fewer depths.")

	kw = (; inc, region=(W, E, S, N), nmax, pert)
	g  = cube ? depthcube(m, z; kw...) : depthslice(m, z[1]; kw...)
	all(isnan, g.z) && _sphmodel_novalues(m)
	if cube && !_rs_on(d, "p_cube")
		name = _bands_free_name(scene, "$(_sphgll_title(g.name)) $(z[1])-$(z[end]) km volume")
		_push_volume(scene, g, name)
		_rs_status(io, "\"$name\": move its planes with the Volume slices dialog.")
		return true
	end
	G = iview_recipe(g)
	isbase = _rs_empty(scene)
	t = _sphgll_title(g.name)
	if cube
		name = _bands_free_name(scene, "$t $(z[1])-$(z[end]) km")
		_open_ram_cube!(scene, G, name, isbase)
		if !isbase
			_adopt_derived!(scene, name, _cube_layer_view(G, 1))
			GC.@preserve name _on_cube_slider(scene, Base.unsafe_convert(Cstring, name))		# as its "Cube layers…" menu
		end
		_shade_model!(scene; alone=isbase)
		_rs_status(io, "\"$name\": $(length(z)) depths, one per layer.")
	else
		name = _bands_free_name(scene, "$t at $(z[1]) km")
		_add_grid_to_scene(scene, G, name; promote=isbase, geographic=true)
		_adopt_derived!(scene, name, G)
		_shade_model!(scene; alone=isbase)
		lo, hi = _finite_extrema(G.z)
		_rs_status(io, "\"$name\": $(round(lo; digits=3)) to $(round(hi; digits=3)).")
	end
	return true
end
