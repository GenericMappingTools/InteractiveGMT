# volume.jl — 3-D Earth models (EarthScope EMC tomography: lon/lat/depth netCDF) as a VOLUME layer.
#
# An EMC model is ONE 3-D variable (dvs, vp, vs, rho, …) on three coordinate variables named
# longitude, latitude and depth, in whatever dimension order its author wrote. GMT's cube reader
# copes with some of them and not others (PNW10-S stores them as (depth, longitude, latitude): "Grid x
# increment <= 0"), so the model is read with GDAL's multidimensional API, which addresses a variable
# by its NAMED dimensions — the same API gmtedit.jl/shapenc.jl already use, through their helpers.
#
# The read is told where each value goes (GDALMDArrayRead's buffer strides), so the ONE buffer it
# fills is already in the order VTK walks a rectilinear grid: longitude fastest, then latitude, then
# depth. Each axis is read in INCREASING order (a north-first latitude, a deepest-last depth are read
# with a negative step), because a vtkRectilinearGrid wants increasing coordinates. Nothing is copied
# or transposed afterwards: that buffer is what the viewer pins and renders.
#
# Depth goes to the viewer as z = -depth (km): up is positive, like every other layer of the window.

const _EMC_LON   = ("longitude", "lon", "long")
const _EMC_LAT   = ("latitude", "lat")
const _EMC_DEPTH = ("depth", "dep")

# Which axis a dimension name is: 1 lon, 2 lat, 3 depth, 0 none.
function _emc_axis_of(name::AbstractString)::Int
	n = lowercase(String(name))
	n in _EMC_LON   && return 1
	n in _EMC_LAT   && return 2
	n in _EMC_DEPTH && return 3
	return 0
end

# The dimensions of an MDArray: (name, size) per dimension, in the array's own order.
function _emc_dims(arr)::Vector{Tuple{String,Int}}
	nref = Ref{Csize_t}(0)
	d = ccall((:GDALMDArrayGetDimensions, GMT.libgdal), Ptr{Ptr{Cvoid}}, (Ptr{Cvoid}, Ref{Csize_t}), arr, nref)
	out = Tuple{String,Int}[]
	d == C_NULL && return out
	try
		for k in 1:Int(nref[])
			h  = unsafe_load(d, k)
			np = ccall((:GDALDimensionGetName, GMT.libgdal), Cstring, (Ptr{Cvoid},), h)
			sz = ccall((:GDALDimensionGetSize, GMT.libgdal), UInt64, (Ptr{Cvoid},), h)
			push!(out, (np == C_NULL ? "" : unsafe_string(np), Int(sz)))
		end
	finally
		ccall((:GDALReleaseDimensions, GMT.libgdal), Cvoid, (Ptr{Ptr{Cvoid}}, Csize_t), d, nref[])
	end
	return out
end

# The file's 3-D model variables: every array whose three dimensions are lon, lat and depth (any order).
function _emc_vars(root)::Vector{String}
	out = String[]
	for v in _ge_nc_varnames(root)
		arr = _ge_nc_array(root, v)
		arr == C_NULL && continue
		dims = _emc_dims(arr)
		_shnc_release_array(arr)
		length(dims) == 3 || continue
		sort([_emc_axis_of(d[1]) for d in dims]) == [1, 2, 3] && push!(out, v)
	end
	return out
end

# "file.nc?var" -> ("file.nc", "var"); a plain path -> (path, "").
function _emc_split_spec(spec::AbstractString)::Tuple{String,String}
	m = match(r"^(.*\.nc)\?([^?]+)$"i, String(spec))
	return m === nothing ? (String(spec), "") : (String(m.captures[1]), String(m.captures[2]))
end

# Is `spec` a lon/lat/depth Earth model? Returns its variable names ([] when it is not one). Only .nc
# files are opened; anything else costs nothing.
function _emc_probe(spec::AbstractString)::Vector{String}
	path, var = _emc_split_spec(spec)
	(endswith(lowercase(path), ".nc") && isfile(path)) || return String[]
	ds = try
		_ge_nc_open(path, false)
	catch
		return String[]
	end
	root = ccall((:GDALDatasetGetRootGroup, GMT.libgdal), Ptr{Cvoid}, (Ptr{Cvoid},), ds)
	try
		root == C_NULL && return String[]
		vars = _emc_vars(root)
		isempty(var) && return vars
		return var in vars ? [var] : String[]
	finally
		_ge_nc_close(ds, root)
	end
end

# Read one 1-D coordinate variable.
_emc_coord(root, name::String)::Vector{Float64} = _ge_nc_read_raw(root, name)

# THE read of a 3-D volume, for an Earth model (emcread) and for any cube's "Volume slices…"
# (_cube_volume_read) alike. `dims` are the MDArray's own dimensions (name, size), in its own order;
# `ax[k]` is the ROLE of native dimension k (1 x, 2 y, 3 the third axis) and `fl[a]` says role `a` is
# read backwards. Everything lands in ONE Float32 buffer, x fastest, then y, then the third axis -- the
# order a vtkRectilinearGrid walks -- by GDALMDArrayRead's own buffer strides: nothing is transposed
# afterwards. `missing_value`/`_FillValue` become NaN, `scale_factor`/`add_offset` are applied.
# Returns the buffer, or nothing when GDAL refused the read.
function _vol_mdread(arr, dims::Vector{Tuple{String,Int}}, ax::Vector{Int}, fl::NTuple{3,Bool})::Union{Vector{Float32},Nothing}
	flr = fl                                           # a backwards read (step -1) is ~1000x slower in GDAL:
	fl  = (false, false, false)                        # read in the file's own order, reverse in memory below
	n = zeros(Int, 3)
	for (k, d) in enumerate(dims)
		n[ax[k]] = d[2]
	end
	nx, ny, nz = n
	bstride = (1, nx, nx * ny)                         # buffer position of +1 along x, y, the third axis
	start = UInt64[]; count = UInt64[]; step = Int64[]; stride = Int64[]
	for (k, d) in enumerate(dims)
		a = ax[k]
		push!(start, fl[a] ? UInt64(d[2] - 1) : UInt64(0))
		push!(count, UInt64(d[2]))
		push!(step,  fl[a] ? Int64(-1) : Int64(1))
		push!(stride, Int64(bstride[a]))
	end
	miss  = _ge_nc_attr(arr, "missing_value")
	fill  = _ge_nc_attr(arr, "_FillValue")
	scale = _ge_nc_attr(arr, "scale_factor")
	off   = _ge_nc_attr(arr, "add_offset")
	if fill === nothing                                # a raster's no-data (GDALDatasetAsMDArray carries no attribute)
		ok = Ref{Cint}(0)
		nd = ccall((:GDALMDArrayGetNoDataValueAsDouble, GMT.libgdal), Cdouble, (Ptr{Cvoid}, Ref{Cint}), arr, ok)
		ok[] != 0 && (fill = nd)
	end
	v   = Vector{Float32}(undef, nx * ny * nz)
	edt = _shnc_edt_f32()
	r = ccall((:GDALMDArrayRead, GMT.libgdal), Cint,
	          (Ptr{Cvoid}, Ptr{UInt64}, Ptr{UInt64}, Ptr{Int64}, Ptr{Int64}, Ptr{Cvoid}, Ptr{Cvoid}, Ptr{Cvoid}, Csize_t),
	          arr, start, count, step, stride, edt, v, C_NULL, 0)
	_shnc_release_edt(edt)
	r == 0 && return nothing
	for a in 1:3
		flr[a] && reverse!(reshape(v, nx, ny, nz); dims = a)
	end
	@inbounds for i in eachindex(v)
		x = v[i]
		((miss !== nothing && x == Float32(miss)) || (fill !== nothing && x == Float32(fill))) && (v[i] = NaN32)
	end
	(scale !== nothing && scale != 1.0) && (v .*= Float32(scale))
	(off   !== nothing && off   != 0.0) && (v .+= Float32(off))
	return v
end

"""
	emcread(path::AbstractString; var::AbstractString="")

Read a 3-D Earth model (an EarthScope EMC netCDF: one variable on `longitude`, `latitude` and `depth`,
in any dimension order) as a volume. `var` picks the variable when the file holds several (vp, vs, …);
by default the first one. Returns a NamedTuple with

- `x`, `y` — node longitudes and latitudes, increasing
- `depth` — node depths, DECREASING (deepest first, so `-depth` runs upwards), in the file's units
- `v` — a `Vector{Float32}` of `length(x)*length(y)*length(depth)` values, longitude fastest, then
  latitude, then depth; `missing_value`/`_FillValue` are `NaN`, `scale_factor`/`add_offset` applied
- `var`, `long_name`, `units`, `depth_units`, `title` — the variable's and the model's own labels
"""
function emcread(path::AbstractString; var::AbstractString="")
	ds   = _ge_nc_open(String(path), false)
	root = ccall((:GDALDatasetGetRootGroup, GMT.libgdal), Ptr{Cvoid}, (Ptr{Cvoid},), ds)
	try
		root == C_NULL && error("emcread: \"$path\" has no netCDF root group")
		vars = _emc_vars(root)
		isempty(vars) && error("emcread: \"$path\" holds no variable on longitude, latitude and depth")
		vn = isempty(var) ? vars[1] : String(var)
		vn in vars || error("emcread: \"$path\" has no model variable \"$vn\" (it has: $(join(vars, ", ")))")
		arr = _ge_nc_array(root, vn)
		dims = _emc_dims(arr)
		# Per native dimension: which axis it is, its coordinates, and whether they run decreasing.
		ax   = [_emc_axis_of(d[1]) for d in dims]
		crd  = Vector{Vector{Float64}}(undef, 3)
		for (k, d) in enumerate(dims)
			c = _emc_coord(root, d[1])
			length(c) == d[2] || (c = collect(Float64, 0:d[2]-1))   # no coordinate variable: node index
			crd[ax[k]] = c
		end
		# Wanted order: lon and lat increasing, depth DECREASING (deepest first), so z = -depth increases.
		flip(a) = length(crd[a]) > 1 && (a == 3 ? crd[a][end] > crd[a][1] : crd[a][end] < crd[a][1])
		fl = (flip(1), flip(2), flip(3))
		for a in 1:3                                   # the coordinates in the order the read delivers
			fl[a] && reverse!(crd[a])
		end
		lname = _ge_nc_attr_str(arr, "long_name")
		units = _ge_nc_attr_str(arr, "units")
		v = _vol_mdread(arr, dims, ax, fl)
		_shnc_release_array(arr)
		v === nothing && error("emcread: failed reading \"$vn\" from \"$path\"")
		depth_units = let a = _ge_nc_array(root, dims[findfirst(==(3), ax)][1])
			s = a == C_NULL ? "" : _ge_nc_attr_str(a, "units")
			a == C_NULL || _shnc_release_array(a)
			s
		end
		g = _ge_nc_global_attrs(root)
		title = get(g, "id", get(g, "title", splitext(basename(String(path)))[1]))
		return (x = crd[1], y = crd[2], depth = crd[3], v = v, var = vn, long_name = lname,
		        units = units, depth_units = depth_units, title = String(strip(title)))
	finally
		_ge_nc_close(ds, root)
	end
end

# Depth to the viewer's z: kilometres stay kilometres, metres are turned into kilometres, so a model's
# vertical axis always reads in km (negative down). Same order as `depth` (deepest first: z increases).
function _volume_z(depth::Vector{Float64}, units::AbstractString)::Vector{Float64}
	u = lowercase(strip(units))
	f = (u in ("m", "meter", "meters", "metre", "metres")) ? 1e-3 : 1.0
	return -f .* depth
end

# The volume's colour nodes, in the viewer's default palette ("turbo", as every grid), EXCEPT a seismic
# velocity (_volume_slow_red): there the palette runs the other way, red = slow, the convention of every
# tomography figure. An ANOMALY (a "%" unit, or a variable named d…: dvs, dvp, dlnvs) gets a range
# symmetric about 0; an absolute quantity (vs in km/s, …) gets its own range.
# The range is the 1st..99th percentile, not min..max: a handful of extreme nodes at a model's edge
# (NA07 reaches -18.8 % where almost all of it lies within +-3 %) would otherwise wash every slice out
# to the palette's middle colour.
_volume_slow_red(units::AbstractString, texts::AbstractString...) =
	occursin(r"k?m[./ ]?s-?1|k?m/s", lowercase(units)) ||
	occursin(r"\bd?(ln)?v[ps][vh]?\b|velocit|wave ?speed", lowercase(join(texts, " ")))

function _volume_cpt(M)
	finite = filter(isfinite, M.v)
	isempty(finite) && return (Float64[], Float64[], 0)
	pct(x, p) = Float64(partialsort!(x, clamp(round(Int, p * length(x)), 1, length(x))))
	lo, hi = pct(finite, 0.01), pct(finite, 0.99)
	if _volume_is_anomaly(M)
		a = pct(abs.(finite), 0.99)
		a > 0 || (a = 1.0)
		lo, hi = -a, a
	end
	hi > lo || (hi = lo + 1)
	cz, crgb, n = _cpt_nodes_range(lo, hi, :turbo)
	if n > 0 && _volume_slow_red(M.units, M.var, M.long_name)
		crgb = vec(reshape(crgb, 3, n)[:, end:-1:1])      # red = slow: the same colours, run the other way
	end
	return (cz, crgb, n)
end

"""
	volume!(fig, path::AbstractString; var::AbstractString="", name::AbstractString="")

Add the 3-D Earth model in `path` (an EarthScope EMC netCDF, see [`emcread`](@ref)) to the window `fig`
(any viewer window, an empty `viz()` one included) as a volume layer: three slice planes (longitude,
latitude, depth) coloured by the model, moved with the "Volume slices" dialog that opens with it.
Depth is drawn downwards, in km. Opening such a file (File > Open, drag and drop) does the same.
Returns `fig`.
"""
function volume!(fig::Union{QtFigure,QtFV,QtImage,QtEmpty}, path::AbstractString; var::AbstractString="",
                     name::AbstractString="")
	h  = getfield(fig, :h)
	nm = _add_volume(h, String(path), String(var), String(name))
	ccall(_fn(:gmtvtk_volume_slices_h), Cint, (Ptr{Cvoid}, Cstring), h, nm)   # shown, also when the window's dialog was parked
	return fig
end

# Is the model an ANOMALY already (a "%" unit, or a variable named d…: dvs, dvp, dlnvs)? Same test the
# palette uses (_volume_cpt).
_volume_is_anomaly(M) = occursin('%', M.units) || startswith(lowercase(M.var), "d")

# The one door: read the model, hand it to the viewer. ONE file opened = ONE volume, nothing invented.
function _add_volume(scene::Ptr{Cvoid}, path::String, var::String, name::String)
	return _push_volume(scene, emcread(path; var = var), name)
end

# Hand ONE model's buffer over (pinned, read where it lies), adopt it, open the slices on it.
# `src`: the grid whose referencing the volume has (a cube's own layer, for "Volume slices…" on a cube);
# nothing = an Earth model, on lon/lat WGS84. `vunit`: the unit of the third axis.
# `zaxis`: (name, unit, isdepth) of the third axis for the slices dialog; nothing = an Earth model's depth.
function _push_volume(scene::Ptr{Cvoid}, M, name::String; src::Union{GMTgrid,Nothing}=nothing, vunit::String="km",
                      zaxis::Union{Nothing,Tuple{String,String,Bool}}=nothing)
	nx, ny, nz = length(M.x), length(M.y), length(M.depth)
	(nx >= 2 && ny >= 2 && nz >= 2) || error("volume!: the model is $(nx)x$(ny)x$(nz); a volume needs 2 nodes per axis")
	zc = _volume_z(M.depth, M.depth_units)              # buffer order, increasing up
	cz, crgb, nc = _volume_cpt(M)
	nm = isempty(name) ? (isempty(M.title) ? M.var : "$(M.title) $(M.var)") : name
	lbl = isempty(M.units) ? M.var : "$(M.var) ($(M.units))"
	geog = src === nothing ? true : _isgeographic(src)
	v = _zoffer!(M.v)                                   # offered: the viewer pins it, never copies it
	ok = GC.@preserve v cz crgb ccall(_fn(:gmtvtk_add_volume_h), Cint,
		(Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cint, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cdouble},
		 Ptr{Cdouble}, Ptr{Cdouble}, Cint, Cint, Cstring, Cstring),
		scene, v, Cint(nx), Cint(ny), Cint(nz), M.x, M.y, zc,
		nc > 0 ? cz : C_NULL, nc > 0 ? crgb : C_NULL, Cint(nc), Cint(geog), nm, lbl)
	ok == 0 && error("volume!: the volume was not added (window closed?)")
	bb = GMT.mat2ds([M.x[1] M.y[1] minimum(zc); M.x[end] M.y[end] maximum(zc)])
	# An Earth model is on longitude/latitude (the reader takes no other axes), so it is REFERENCED: lon/lat
	# WGS84, like any plain geographic grid (crs_from geographic=true). A cube's volume is referenced as
	# the cube is (`src`). A window that has no system yet takes it from here -- without it every
	# Geography leaf (coastlines first) refuses the window as "no known referencing system". A window
	# already referenced keeps its own.
	wc = _window_crs(scene)
	if isempty(wc.proj4) && isempty(wc.wkt) && wc.epsg == 0
		crs = src === nothing ? crs_from(bb; geographic=true) : crs_from(src; geographic=geog)
		crs === NO_CRS || _apply_crs!(scene, crs)
	end
	# The model IS a grid cube, and is registered as one under its handle's name: grdinfo, Save and every
	# tool that looks a layer up by name (_find_object :grid) find it like any grid. Built ON the same
	# buffer the viewer pinned -- x fastest, south first, bottom layer first = "BRB" with GMT.jl's (ny,nx)
	# Julia dims -- so it is the one copy, read where it lies (SACRED_LAW.md, grid memory layout).
	G = src === nothing ?
		GMT.mat2grid(reshape(M.v, ny, nx, nz); x = M.x, y = M.y, v = zc, layout = "BRB", geog = 1, proj4 = GMT.prj4WGS84,
		             title = M.title, rem = M.long_name, z_unit = M.units, v_unit = vunit) :
		GMT.mat2grid(reshape(M.v, ny, nx, nz); x = M.x, y = M.y, v = zc, layout = "BRB", geog = geog ? 1 : 0,
		             proj4 = src.proj4, wkt = src.wkt, epsg = Int(src.epsg),
		             title = M.title, rem = M.long_name, z_unit = M.units, v_unit = vunit)
	_remember_object!(scene, :grid, nm, G)
	_adopt_new_element(scene, nm, bb)
	zaxis === nothing || ccall(_fn(:gmtvtk_volume_zaxis_h), Cint, (Ptr{Cvoid}, Cstring, Cstring, Cstring, Cint),
	                           scene, nm, zaxis[1], zaxis[2], Cint(zaxis[3]))
	src === nothing && _shade_model!(scene)             # an Earth model, not a cube turned into a volume
	ccall(_fn(:gmtvtk_volume_slices_h), Cint, (Ptr{Cvoid}, Cstring), scene, nm)
	return nm
end

# An Earth model is born with illumination method 7 (user order, 2026-12-24) on the layer just adopted. Its relief is
# that of the VALUES, smooth and steep, so the material is matte: with the terrain settings it came out as glossy plastic.
# The sun stands on the side of the gizmo's own light (azimuth 56), which is the stronger of the two: from the north-west
# the two lights filled each other's shadows and the relief was washed out (contrast 0.17 against 0.27).
# `alone`: the window has nothing else, so its ambient occlusion, which blackens the lows, starts off (the viewer finds that
# out by itself for a volume). The box in the Illumination dialog turns it on.
function _shade_model!(scene::Ptr{Cvoid}; alone::Bool=false)
	haskey(_LIB_FNS, :gmtvtk_shade_pbr_h) || return nothing		# an older library
	ccall(_fn(:gmtvtk_shade_pbr_h), Cvoid, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble, Cint),
	      scene, 60.0, 45.0, 1.0, 0.0, alone ? 0 : -1)
	return nothing
end

# ---------------------------------------------------------------------------------------------------
# "Volume slices…" ON ANY CUBE (a cube's Scene Objects menu, 50_scene.cpp). An Earth model opens as a
# volume by itself (it says it is lon/lat/depth); any other cube opens as a stack of layers, and THIS
# puts the same three slice planes through it on request, as a volume layer of its own, "<cube> volume".
#
# The third axis is whatever the cube's is (time, level, band, depth). It is drawn UP as it increases,
# except a depth (named so, or `positive="down"`), which is drawn down, as an Earth model's.
#
# ONE COPY (SACRED_LAW.md): the buffer the volume reads, x fastest / south first / bottom first
# ("BRB"), is also made the cube's in-RAM copy (`c.ram`), which the layer slider slices zero-copy
# (`_cube_layer_view` reads any layout by its label). The one case it cannot be is a third axis read
# backwards (the volume wants it increasing): the slider's layer k would then be the file's layer n-k+1.

# A TOMOGRAPHY model (velocity / slowness perturbations, or any cube whose third axis is in km) has its vertical axis as
# a depth that grows DOWNWARDS: that is how its files are written, so it opens with "z positive down" ticked. Anything
# else (a time, a level, a band) opens positive up. The slices dialog's tick turns it either way.
function _vol_is_tomography(texts::AbstractString...; unit3::AbstractString="")::Bool
	lowercase(strip(unit3)) in ("km", "kilometer", "kilometers", "kilometre", "kilometres") && return true
	occursin(r"tomograph|velocit|slowness|\bd?v[ps]\b|\bd?v[ps]_|p-?wave|s-?wave|wave ?speed|seismic", lowercase(join(texts, " ")))
end

# Role of a dimension by name: 1 x, 2 y, 0 neither.
function _vol_xy_role(name::AbstractString)::Int
	n = lowercase(String(name))
	a = _emc_axis_of(n)
	(a == 1 || n in ("x", "easting")) && return 1
	(a == 2 || n in ("y", "northing")) && return 2
	return 0
end

# The cube's whole data as a volume: the NamedTuple `_push_volume` takes, plus whether the third axis was
# read in the file's own order (`inorder`) and the layer coordinates in that order (`coords`). `G1` is a
# layer of the cube: its header gives the x/y nodes the slider shows.
function _cube_volume_read(c::_CubeState, G1::GMTgrid)
	info = c.info
	nx, ny = _grid_dims(G1)
	h  = G1.registration == 1 ? 0.5 : 0.0
	xs = [G1.range[1] + (i - 1 + h) * G1.inc[1] for i in 1:nx]
	ys = [G1.range[3] + (j - 1 + h) * G1.inc[2] for j in 1:ny]
	if isempty(info.path) && c.ram isa GMTgrid         # a cube that lives only in memory (viz(C)): no file to reopen
		C  = c.ram
		nz = size(C.z, 3)
		c3 = length(C.v) == nz ? Float64.(C.v) : collect(1.0:nz)
		u3 = String(strip(C.v_unit));  u3 == "v" && (u3 = "")     # "v" is GMT.jl's placeholder for a vertical unit nobody set
		depth = _vol_is_tomography(String(C.title), String(C.z_unit), String(c.info.name); unit3 = u3)   # z_unit names WHAT the nodes are ("Shear wave velocity [km.s-1]")
		depth && isempty(u3) && _isgeographic(G1) && (u3 = "km")  # an Earth-scale depth with no unit: km, as every such model is
		f3 = nz > 1 && (depth ? c3[end] > c3[1] : c3[end] < c3[1])   # the volume wants z = -depth (or z) increasing
		v  = Vector{Float32}(undef, nx * ny * nz)
		for k in 1:nz
			M = _zmat(_cube_layer_view(C, k))          # (ny,nx), south first, whatever the cube's layout
			copyto!(reshape(view(v, (k - 1) * nx * ny + 1:k * nx * ny), nx, ny), PermutedDimsArray(M, (2, 1)))
		end
		f3 && (v = vec(reverse(reshape(v, nx * ny, nz), dims = 2)))
		z3 = f3 ? reverse(c3) : copy(c3)
		return (M = (x = xs, y = ys, depth = depth ? z3 : -z3, v = v, var = "layer", long_name = "", units = "",
		             depth_units = depth ? u3 : "", title = info.name),
		        inorder = false, coords = c3, name3 = depth ? "depth" : "layer", unit3 = u3, depth = depth)
	end
	if _cube_is_netcdf(info.path)
		parts = split(info.path, '?')
		base  = String(parts[1])
		ds    = _ge_nc_open(base, false)
		root  = ccall((:GDALDatasetGetRootGroup, GMT.libgdal), Ptr{Cvoid}, (Ptr{Cvoid},), ds)
		try
			root == C_NULL && error("\"$base\" has no netCDF root group")
			vn = length(parts) > 1 ? String(parts[2]) : something(_cube_var(base), "")
			if isempty(vn)                                 # a single-variable file: its one 3-D variable
				for v in _ge_nc_varnames(root)
					a = _ge_nc_array(root, v)
					a == C_NULL && continue
					d = _emc_dims(a)
					_shnc_release_array(a)
					length(d) == 3 && (vn = v; break)
				end
			end
			isempty(vn) && error("\"$base\" holds no 3-D variable")
			arr = _ge_nc_array(root, vn)
			arr == C_NULL && error("\"$base\" has no variable \"$vn\"")
			dims = _emc_dims(arr)
			length(dims) == 3 || (_shnc_release_array(arr); error("\"$vn\" is not 3-D"))
			# x and y by name when the file names them, else netCDF's own order (third, y, x).
			ax = [_vol_xy_role(d[1]) for d in dims]
			if count(==(1), ax) == 1 && count(==(2), ax) == 1
				ax[findfirst(==(0), ax)] = 3
			else
				ax = [3, 2, 1]
			end
			n = zeros(Int, 3)
			for (k, d) in enumerate(dims) n[ax[k]] = d[2] end
			(n[1] == nx && n[2] == ny) || (_shnc_release_array(arr);
				error("\"$vn\" is $(n[1])x$(n[2]) per layer, its layers read $(nx)x$(ny)"))
			# x and y run as the file has them; the buffer wants them increasing (as the layers' x/y are).
			dname(a) = dims[findfirst(==(a), ax)][1]
			decr(c) = length(c) > 1 && c[end] < c[1]
			cx = _emc_coord(root, dname(1));  cy = _emc_coord(root, dname(2))
			fx = length(cx) == nx && decr(cx);  fy = length(cy) == ny && decr(cy)
			# The third axis: its coordinates, unit, and whether it is a depth (drawn down).
			d3 = dname(3)
			c3 = _emc_coord(root, d3)
			length(c3) == n[3] || (c3 = collect(1.0:n[3]))
			u3, pos = let a = _ge_nc_array(root, d3)
				r = a == C_NULL ? ("", "") : (_ge_nc_attr_str(a, "units"), _ge_nc_attr_str(a, "positive"))
				a == C_NULL || _shnc_release_array(a)
				r
			end
			lname = _ge_nc_attr_str(arr, "long_name")
			units = _ge_nc_attr_str(arr, "units")
			depth = _emc_axis_of(d3) == 3 || lowercase(strip(pos)) == "down" ||
			        _vol_is_tomography(vn, lname, String(info.name); unit3 = u3)
			depth && isempty(strip(u3)) && _isgeographic(G1) && (u3 = "km")   # an Earth-scale depth with no unit: km
			# z increasing: a depth is read deepest first (z = -depth), anything else smallest first.
			f3 = length(c3) > 1 && (depth ? c3[end] > c3[1] : c3[end] < c3[1])
			v = _vol_mdread(arr, dims, ax, (fx, fy, f3))
			_shnc_release_array(arr)
			v === nothing && error("GDAL could not read \"$vn\" from \"$base\"")
			z3 = f3 ? reverse(c3) : copy(c3)
			return (M = (x = xs, y = ys, depth = depth ? z3 : -z3, v = v, var = vn, long_name = lname, units = units,
			             depth_units = depth ? u3 : "", title = info.name),
			        inorder = !f3, coords = c3, name3 = d3, unit3 = u3, depth = depth)
		finally
			_ge_nc_close(ds, root)
		end
	end
	# A BAND STACK (a .vrt, a multi-band GeoTIFF): GDAL's own view of the raster as a 3-D array, (band, y, x),
	# rows north first. Its third axis is the band number.
	ccall((:GDALAllRegister, GMT.libgdal), Cvoid, ())
	src = _is_band_cube(info.path) ? _emp_vsi(info.path) : info.path
	ds = ccall((:GDALOpenEx, GMT.libgdal), Ptr{Cvoid}, (Cstring, UInt32, Ptr{Cvoid}, Ptr{Cvoid}, Ptr{Cvoid}),
	           src, UInt32(0x02 | 0x40), C_NULL, C_NULL, C_NULL)            # RASTER | VERBOSE_ERROR
	ds == C_NULL && error("GDAL could not open \"$(info.path)\"")
	try
		arr = ccall((:GDALDatasetAsMDArray, GMT.libgdal), Ptr{Cvoid}, (Ptr{Cvoid}, Ptr{Cvoid}), ds, C_NULL)
		arr == C_NULL && error("GDAL could not see \"$(info.path)\" as a 3-D array")
		dims = _emc_dims(arr)
		(length(dims) == 3 && dims[2][2] == ny && dims[3][2] == nx) || (_shnc_release_array(arr);
			error("\"$(info.path)\" is not $(nx)x$(ny) per band"))
		nb = dims[1][2]
		v = _vol_mdread(arr, dims, [3, 2, 1], (false, true, false))
		_shnc_release_array(arr)
		v === nothing && error("GDAL could not read \"$(info.path)\"")
		c3 = collect(1.0:nb)
		return (M = (x = xs, y = ys, depth = -c3, v = v, var = "band", long_name = "", units = "",
		             depth_units = "", title = info.name),
		        inorder = true, coords = c3, name3 = "band", unit3 = "", depth = false)
	finally
		ccall((:GDALClose, GMT.libgdal), Cint, (Ptr{Cvoid},), ds)
	end
end

# Scene Objects > "Volume slices…" on the cube called `name`. Puts the cube's volume in the window (or
# brings back the slices dialog of the one already there). Errors pop up.
function _on_cube_volume(scene::Ptr{Cvoid}, name::AbstractString)::Nothing
	vname = "$(name) volume"
	try
		ccall(_fn(:gmtvtk_volume_slices_h), Cint, (Ptr{Cvoid}, Cstring), scene, vname) == 1 && return nothing
		c = _cube_named(scene, name)
		c === nothing && error("This window has no cube named \"$name\".")
		_cube_images(scene, c.info) === nothing || error("\"$name\" is a series of pictures, not of values.")
		cur = c.cur
		G1 = (cur !== nothing && cur.G isa GMTgrid) ? cur.G : _read_cube_layer(c.info.path, 1)
		G1 === nothing && error("Could not read a layer of \"$name\".")
		nx, ny = _grid_dims(G1)
		c.ram === nothing && !_cube_fits_ram(nx * ny * sizeof(Float32), c.info.n_layers) &&
			error("\"$name\" does not fit in the free memory.")
		_TEST_MODE[] || ccall(_fn(:gmtvtk_busy_show), Cvoid, (Cstring,), "Reading the cube as a volume…")
		R = try
			_cube_volume_read(c, G1)
		finally
			_TEST_MODE[] || ccall(_fn(:gmtvtk_busy_close), Cvoid, ())
		end
		M = R.M
		vunit = R.depth ? (lowercase(strip(R.unit3)) in ("m", "meter", "meters", "metre", "metres") ? "km" : R.unit3) : R.unit3
		_push_volume(scene, M, vname; src = G1, vunit = vunit,
		             zaxis = (uppercasefirst(R.name3), vunit, R.depth))
		R.inorder && _cube_ram_from_volume!(scene, c, G1, M.v, R.coords)
	catch e
		msg = sprint(showerror, e)
		_TEST_MODE[] ? rethrow() :
			ccall(_fn(:gmtvtk_error_box), Cvoid, (Ptr{Cvoid}, Cstring, Cstring), scene, "Volume slices", msg)
	end
	return nothing
end

# The PLOT SCRIPT of one vertical slice of a volume, for the window's "Plot with GMT.jl" editor. The slice is
# drawn on screen by the POLAR PANEL of the Volume slices dialog (88_volume.cpp: a panel of its own on the right
# of the volume's window, built from the volume's own values); this is the same slice as GMT.jl code, so the
# figure can be made, edited and saved: for an Earth model GMT's own polar projection (a wedge of the globe, the
# surface on the outer arc, the core-mantle boundary on the inner one -- the way seismic-tomography cross sections
# are published), for any other volume an ordinary distance / vertical-axis section. `axis` 0 = the slice of
# constant x (longitude), 1 = of constant y (latitude), `at1` its node (1-based). The section is cut out of the
# volume's own registered 3-D grid (`_push_volume` registers it under its name).
const _EARTH_R_KM = 6371.0

# Is this volume an Earth model (a wedge makes sense): geographic, and its vertical axis a depth in km.
_volume_is_earth(G::GMTgrid) = G.geog != 0 && lowercase(strip(G.v_unit)) in ("km", "kilometer", "kilometers") &&
                                 maximum(G.v) <= 0.0

# THE section of the volume `name` at node `at1` (1-based) of `axis` (0 = constant x / longitude, 1 = constant
# y / latitude), as a 2-D grid. `polar`: x = the arc in degrees along the section (centred on 0, the way a
# polar projection wants it), y = the radius in km (R - depth); else x = the coordinate along the section and
# y = the volume's own vertical axis. Cut out of the volume's registered 3-D grid, where it lies.
# The node range (1-based, inclusive) along a section that the open polar panel draws: the display limits the markers set,
# or the whole axis when no panel is open (or there are no limits).
function _polar_range(scene::Ptr{Cvoid}, nh::Integer)
	a = Ref{Cint}(0);  b = Ref{Cint}(0)
	ccall(_fn(:gmtvtk_volume_polar_range_h), Cint, (Ptr{Cvoid}, Ptr{Cint}, Ptr{Cint}), scene, a, b) == 1 || return (1, Int(nh))
	return (clamp(Int(a[]) + 1, 1, nh), clamp(Int(b[]) + 1, 1, nh))
end

function _volume_section_grid(scene::Ptr{Cvoid}, name::AbstractString, axis::Integer, at1::Integer, polar::Bool;
                              shade::Bool = false)
	G = _find_object(scene, :grid, name)
	(G isa GMTgrid && length(G.v) > 1) || error("\"$name\" is not a volume.")
	nx, ny = length(G.x), length(G.y)                      # a 3-D grid: the coordinate vectors, not _grid_dims (which is 2-D)
	nz = length(G.v)
	z = vec(G.z)
	length(z) == nx * ny * nz || error("\"$name\": the volume's buffer does not match its axes.")
	(1 <= at1 <= (axis == 0 ? nx : ny)) || error("Slice $at1 is outside the volume.")
	h, nh = axis == 0 ? (G.y, ny) : (G.x, nx)
	j0, j1 = polar ? _polar_range(scene, nh) : (1, nh)       # the display limits (polar panel's range)
	nhs = j1 - j0 + 1
	S = Matrix{Float32}(undef, nz, nhs)                    # rows = the vertical axis (bottom first), columns = along the section
	@inbounds for k in 1:nz, jj in 1:nhs
		j = j0 + jj - 1
		ix, iy = axis == 0 ? (at1, j) : (j, at1)
		S[k, jj] = z[((k - 1) * ny + (iy - 1)) * nx + ix]
	end
	if shade     # not the values but the LIGHT the open polar panel puts on them: a GMT intensity per node (grdimage -I)
		pnh = Ref{Cint}(0);  pnz = Ref{Cint}(0)
		ccall(_fn(:gmtvtk_volume_polar_shade_h), Cint, (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Ptr{Cint}, Ptr{Cint}),
		      scene, C_NULL, Cint(0), pnh, pnz) == 1 || error("The polar section wears no light.")
		(Int(pnh[]) == nhs && Int(pnz[]) == nz) || error("The polar section's light does not match its section.")
		ib = Vector{Float32}(undef, nhs * nz)
		ccall(_fn(:gmtvtk_volume_polar_shade_h), Cint, (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Ptr{Cint}, Ptr{Cint}),
		      scene, ib, Cint(length(ib)), pnh, pnz)
		S = Matrix{Float32}(permutedims(reshape(ib, nhs, nz)))      # rows = depth (bottom first), columns = along the section
	end
	hx = collect(Float64, h[j0:j1])
	S, vz = _section_uniform_z(S, collect(Float64, G.v))   # a grid is evenly spaced: uneven depth layers are resampled onto one
	fixed = axis == 0 ? G.x[at1] : G.y[at1]
	what = G.geog != 0 ? (axis == 0 ? "lon" : "lat") : (axis == 0 ? "x" : "y")
	T = "$name - $what = $(round(fixed, digits = 3))"       # GMT keeps a grid's title as 8-bit characters:
	T = replace(T, r"[^\x01-\x7f]" => "?")                  # nothing outside ASCII may reach it (a model's own name might)
	if polar
		hx .-= 0.5 * (hx[1] + hx[end])
		axis == 1 && (hx .*= cosd(fixed))                  # along a parallel: the arc is shorter by cos(latitude)
		return GMT.mat2grid(S; x = hx, y = _EARTH_R_KM .+ vz, layout = "BCB",
		                    title = T, rem = G.remark, z_unit = G.z_unit)
	end
	return GMT.mat2grid(S; x = hx, y = vz, layout = "BCB", title = T, rem = G.remark, z_unit = G.z_unit)
end

# THE SURFACE MAP of the polar panel, as a picture in the POLAR frame of the exported figure (x = the angle along the
# section in degrees, y = the radius in km), so GMT's polar projection draws it exactly where the panel draws it: the same
# base map the panel wears (the Base Map tool's etopo4 crop of the volume's region, as `_on_volume_basemap` makes it), seen
# in the panel's one-point perspective -- the row at depth fraction f sits at radius RS + STT (1 - k) / (1 - kF) and is
# scaled toward the section's centre line by k = 1 / (1 + A f). Each pixel is mapped BACK through that to the longitude /
# latitude it shows (the section's own coordinate along it, `fixed` +- BEHIND f HW across it) and takes the nearest pixel of
# the base map. GMT's polar projection cannot carry an RGB image (it comes out scrambled), so the picture goes as what the
# wedge goes as: a GRID (one colour INDEX per pixel, 4 bits per channel = 4096 colours) with a palette that gives each index
# its colour, NaN (= transparent, `Q = true`) outside the patch. Returns (grid, palette file). `geo`: (STT, BEHIND, HW, A).
function _volume_polar_map_grid(scene::Ptr{Cvoid}, name::AbstractString, axis::Integer, at1::Integer, MID::Real, KC::Real,
                                RS::Real, geo::NTuple{4,Float64}, thrange::NTuple{2,Float64}; nth::Integer = 900, nr::Integer = 320)
	G = _find_object(scene, :grid, name)
	(G isa GMTgrid && length(G.v) > 1) || error("\"$name\" is not a volume.")
	STT, BEHIND, HW, A = geo
	W, E = Float64(minimum(G.x)), Float64(maximum(G.x))
	S, N = Float64(minimum(G.y)), Float64(maximum(G.y))
	if E > 180.0 + 1e-6                                   # a [0 360] model: the same Pacific-centred picture the panel wears
		I, _, _, S2, N2 = _crop_etopo4(-180.0, 180.0, S, N)
		_roll_lon_to_360!(I)
		dW, dE, S, N = 0.0, 360.0, S2, N2
	else
		I, cW, cE, S, N = _crop_etopo4(max(W, -180.0), min(E, 180.0), S, N)
		dW, dE = cW, cE
	end
	_georef_image!(I, dW, dE, S, N)
	buf, pw, ph, comps = _drape_buf(I)                    # row 0 = south, west -> east
	wrap360 = dE > 180.0 + 1e-6
	fixed = axis == 0 ? Float64(G.x[at1]) : Float64(G.y[at1])
	kF = 1.0 / (1.0 + A)
	th = collect(range(thrange[1], thrange[2]; length = nth))
	rr = collect(range(Float64(RS), Float64(RS) + STT; length = nr))
	Z = fill(NaN32, nr, nth)                              # row 1 = the NEAR edge (bottom first), NaN = nothing there
	for (ri, r) in enumerate(rr)
		rho = r - RS
		k = 1.0 - rho * (1.0 - kF) / STT
		k > 0.0 || continue
		f = clamp((1.0 / k - 1.0) / A, 0.0, 1.0)
		for (ci, t) in enumerate(th)
			tt = t / k                                    # the angle the patch's near edge has at this point
			(thrange[1] <= tt <= thrange[2]) || continue
			h = MID + tt / KC
			across = fixed + BEHIND * f * HW
			lon, lat = axis == 0 ? (across, h) : (h, across)
			wrap360 && (lon = mod(lon, 360.0))
			u = (lon - dW) / (dE - dW);  v = (lat - S) / (N - S)
			(0.0 <= u <= 1.0 && 0.0 <= v <= 1.0) || continue
			pc = clamp(floor(Int, u * pw) + 1, 1, pw);  pr = clamp(floor(Int, v * ph) + 1, 1, ph)
			o = ((pr - 1) * pw + (pc - 1)) * comps
			Z[ri, ci] = Float32((Int(buf[o+1]) >> 4) * 256 + (Int(buf[o+2]) >> 4) * 16 + (Int(buf[o+3]) >> 4))   # the colour's index
		end
	end
	cpt = joinpath(tempdir(), "igmt_polar_map_$(getpid()).cpt")        # index i -> the colour of its 4-bit cell's centre
	open(cpt, "w") do io
		for i in 0:4095
			r, g, b = (i >> 8) * 17, ((i >> 4) & 15) * 17, (i & 15) * 17
			println(io, i - 0.5, " ", r, "/", g, "/", b, " ", i + 0.5, " ", r, "/", g, "/", b)
		end
		println(io, "B 255/255/255\nF 255/255/255\nN 255/255/255")
	end
	return GMT.mat2grid(Z; x = th, y = rr, layout = "BCB"), cpt
end

# A section's vertical axis, made EVENLY spaced (a GMT grid has one increment): an Earth model's depth layers
# are uneven, so the section is resampled linearly onto the smallest layer spacing. Even layers pass through.
function _section_uniform_z(S::Matrix{Float32}, v::Vector{Float64})
	nz = length(v)
	nz < 3 && return S, v
	dv = diff(v)
	maximum(abs, dv .- dv[1]) <= 1e-6 * abs(v[end] - v[1]) && return S, v
	n = clamp(round(Int, (v[end] - v[1]) / minimum(dv)) + 1, nz, 4000)
	vn = collect(range(v[1], v[end]; length = n))
	T = Matrix{Float32}(undef, n, size(S, 2))
	k = 1
	for i in 1:n
		while k < nz - 1 && vn[i] > v[k + 1]
			k += 1
		end
		t = clamp((vn[i] - v[k]) / (v[k + 1] - v[k]), 0.0, 1.0)
		@views T[i, :] .= S[k, :] .* Float32(1 - t) .+ S[k + 1, :] .* Float32(t)
	end
	return T, vn
end

# A round tick step giving about `want` ticks over `span` (1, 2, 5 times a power of ten).
function _nice_step(span::Real, want::Integer)
	span > 0 || return 1.0
	raw = span / want
	p = 10.0^floor(log10(raw))
	f = raw / p
	return p * (f < 1.5 ? 1.0 : f < 3.5 ? 2.0 : f < 7.5 ? 5.0 : 10.0)
end

# The plot script of a section, as GMT.jl code for the window's editor (Run / Save…). It fetches the section from
# the LIVE volume window (the same `:live` rung as every in-memory layer of "Plot with GMT.jl"), so it runs while
# that window is open; everything below the fetch is plain GMT.jl, knobs first.
#
# For an Earth model it reproduces the POLAR PANEL, and nothing the panel does not show: the same palette over the
# same range (`cmin`, `cmax`, read from the panel), the same light (`shade`: the panel's own lighting as a GMT
# intensity grid, `grdimage -I`), the same radial scale (`kr`), the same annotations (the arc annotated every
# `astep` degrees, the depth labelled every `dstep` km, as the panel does). Only the colour bar is added: a figure
# needs one, the 3-D view carries it in the window.
function _volume_section_script(scene::Ptr{Cvoid}, name::AbstractString, axis::Integer, at1::Integer, kr::Real = 1.0;
                                cmin::Real = NaN, cmax::Real = NaN, dstep::Real = 0.0, astep::Real = 0.0,
                                shade::Bool = false, map = nothing)::String
	G = _find_object(scene, :grid, name)
	earth = _volume_is_earth(G)
	S = _volume_section_grid(scene, name, axis, at1, earth)
	vals = filter(isfinite, vec(S.z))
	isempty(vals) && error("The section holds no data.")
	lo, hi = (isfinite(cmin) && isfinite(cmax) && cmax > cmin) ? (Float64(cmin), Float64(cmax)) :
	         (Float64(minimum(vals)), Float64(maximum(vals)))
	sym = abs(lo + hi) <= 1e-6 * max(abs(lo), abs(hi))            # symmetric about 0: an anomaly, red = slow (the volume's own rule)
	r4(x) = round(x; sigdigits = 4)
	x0, x1 = S.range[1], S.range[2]
	lbl = isempty(G.z_unit) ? "value" : G.z_unit
	io = IOBuffer()
	println(io, "# Vertical section of the volume \"", name, "\": ", S.title)
	println(io, "# Generated by InteractiveGMT. Edit the knobs, press Run.")
	println(io)
	println(io, "using GMT")
	println(io, "using InteractiveGMT   # the section is fetched from the live volume window")
	println(io)
	println(io, "# the section: ", earth ? "x = arc along it (degrees, centred), y = radius (km), the depth at its true size" :
	                                        "x = coordinate along it, y = the volume's vertical axis")
	println(io, "S0 = InteractiveGMT._volume_section_grid(Ptr{Nothing}(UInt(", UInt(scene), ")), ", repr(String(name)), ", ",
	        axis, ", ", at1, ", ", earth, ")")
	earth && shade && println(io, "I0 = InteractiveGMT._volume_section_grid(Ptr{Nothing}(UInt(", UInt(scene), ")), ", repr(String(name)),
	                           ", ", axis, ", ", at1, ", true; shade = true)    # the panel's light, per node, as a GMT intensity")
	println(io)
	if earth
		println(io, "const KR = ", r4(Float64(kr)), "     # RADIAL SCALE (the wedge's thickness): the depth drawn KR times its true size, 1 = true")
		println(io, "const RS = ", _EARTH_R_KM, "    # the surface's radius, km")
		println(io, "S = GMT.mat2grid(S0.z; x = S0.x, y = RS .+ KR .* (S0.y .- RS), layout = \"BCB\", title = S0.title, z_unit = S0.z_unit)")
		shade && println(io, "I = GMT.mat2grid(I0.z; x = I0.x, y = RS .+ KR .* (I0.y .- RS), layout = \"BCB\")")
		println(io, "const UP = 6     # the model's nodes are coarse: interpolate (bicubic) so the plot is smooth, as in the viewer, not blocks")
		println(io, "S = GMT.grdsample(S, inc = (S.inc[1] / UP, S.inc[2] / UP))")
		shade && println(io, "I = GMT.grdsample(I, inc = (I.inc[1] / UP, I.inc[2] / UP))")
	else
		println(io, "S = S0")
	end
	println(io)
	println(io, "const REG     = (S.range[1], S.range[2], S.range[3], S.range[4])    # xmin, xmax, ymin, ymax")
	println(io, "const FIGSIZE = 15                                   # width in cm")
	println(io, "const RANGE   = ", (r4(lo), r4(hi)), "    # colour range")
	slow_red = _volume_slow_red(String(G.z_unit), String(G.rem), String(G.title))
	println(io, slow_red ? "C = makecpt(cmap = :turbo, range = RANGE, inverse = :c, D = true)    # red = slow (seismic velocity)" :
	                       "C = makecpt(cmap = :turbo, range = RANGE, D = true)    # the viewer's default palette")
	println(io)
	if earth
		dtop = max(0.0, -maximum(G.v));  dbot = -minimum(G.v)
		ds = dstep > 0 ? Float64(dstep) : _nice_step(dbot - dtop, 5)
		as = astep > 0 ? Float64(astep) : _nice_step(x1 - x0, 6)
		depths = collect(ceil(dtop / ds) * ds:ds:dbot + 1e-9)
		println(io, "# a wedge of the globe: the surface on the outer arc, the core-mantle boundary on the inner one; the arc is annotated")
		println(io, "# in degrees by the frame, the DEPTH (km) by the labels below, at their true depth on the stretched radius")
		println(io, "const PROJ = \"P\" * string(FIGSIZE) * \"c+a\"")
		hh = axis == 0 ? G.y : G.x
		jr0, jr1 = _polar_range(scene, length(hh))
		hh = hh[jr0:jr1]
		hlo, hhi = Float64(minimum(hh)), Float64(maximum(hh))
		mid = 0.5 * (hlo + hhi)
		kc = axis == 1 ? cosd(Float64(G.y[at1])) : 1.0
		arcv = collect(ceil(hlo / as) * as:as:hhi + 1e-9)
		println(io, "const MID = ", r4(mid), "; const KC = ", r4(kc), "    # the section's mid coordinate and its arc factor (cos latitude along a parallel)")
		hasmap = map !== nothing
		if hasmap     # the SURFACE MAP of the panel: a picture in the polar frame, in the panel's perspective, with the arc annotated ABOVE its far edge
			println(io, "const STT = ", r4(map[2]), "; const BEHIND = ", r4(map[3]), "; const HW = ", r4(map[4]), "; const A = ", r4(map[5]),
			        "    # the surface map: how far it reaches behind the section (km), which side, its width across (deg), its perspective")
			println(io, "const RM = REG[4]    # the wedge's outer arc (the model's top layer): the map starts ON it")
			println(io, "const REG2 = (REG[1], REG[2], REG[3], RM + STT)    # the frame takes in the map above the section")
		end
		println(io, "grdimage(S, ", shade ? "shade = I, " : "", "region = ", hasmap ? "REG2" : "REG", ", proj = PROJ, cmap = C", hasmap ? ", frame = :none" : ", frame = \"0\"",
		        ")    # ", hasmap ? "no frame here: it is drawn below round the DATA only (the plot is scaled to take the map in)" : "the frame only: the arc is labelled below, in the section's own coordinate")
		if hasmap
			println(io, "IM, CIM = InteractiveGMT._volume_polar_map_grid(Ptr{Nothing}(UInt(", UInt(scene), ")), ", repr(String(name)), ", ", axis, ", ", at1,
			        ", MID, KC, RM, (STT, BEHIND, HW, A), (REG[1], REG[2]))    # the base map of the volume's region, seen in perspective: a colour-index grid + its palette")
			println(io, "grdimage!(IM, region = REG2, proj = PROJ, cmap = CIM, Q = true, n = \"n\")    # Q: nothing outside the patch; n: NEAREST pixel, never a blend of two colour INDICES")
			println(io, "# THE FRAME ENCLOSES THE DATA ONLY (the wedge), never the map: its two arcs and its two radial edges")
			println(io, "const EPS = 1e-6    # a line lying EXACTLY on the region's edge is dropped by GMT, depending on rounding: stand a hair inside")
			println(io, "ARCTH = collect(range(REG[1] + EPS, REG[2] - EPS; length = 200))")
			println(io, "for r in (REG[3], REG[4]); GMT.plot!(GMT.mat2ds([ARCTH fill(r, length(ARCTH))]), lw = 1.5, lc = :black, noclip = true); end")
			println(io, "for t in (REG[1] + EPS, REG[2] - EPS); GMT.plot!(GMT.mat2ds([t REG[3]; t REG[4]]), lw = 1.5, lc = :black, noclip = true); end")
		end
		println(io, "const ARC = ", [r4(v) for v in arcv], "    # arc annotations, in the section's own coordinate")
		println(io, "TH = (ARC .- MID) .* KC")
		if hasmap
			println(io, "const KF = 1 / (1 + A)    # the far edge is narrower by this factor: the annotation stands on it")
			println(io, "const RT = RM + STT       # the far edge's radius")
			println(io, "THF = TH .* KF")
			println(io, "for t in THF; GMT.plot!(GMT.mat2ds([t RT; t RT + 0.02 * RS]), lw = 1, lc = :black, noclip = true); end")
			println(io, "text!(GMT.mat2ds([THF fill(RT + 0.045 * RS, length(TH))]; text = replace.(string.(ARC), r\"\\.0\$\" =>\"\") .* \"\\\\260\"), justify = :BC, noclip = true, font = (10, \"Helvetica\"))")
		else
			println(io, "for t in TH; GMT.plot!(GMT.mat2ds([t RS; t RS + 0.02 * RS]), lw = 1, lc = :black, noclip = true); end")
			println(io, "text!(GMT.mat2ds([TH fill(RS + 0.045 * RS, length(TH))]; text = replace.(string.(ARC), r\"\\.0\$\" =>\"\") .* \"\\\\260\"), justify = :BC, noclip = true, font = (10, \"Helvetica\"))")
		end
		println(io, "const DEPTHS = ", [round(Int, d) for d in depths], "    # depth labels, km")
		println(io, "RD = RS .- KR .* DEPTHS    # the radius of each depth label")
		println(io, "DT = rad2deg.(0.02 * RS ./ RD)    # the tick: 2% of the radius, off the left edge and along it (an angle at that radius)")
		println(io, "DL = rad2deg.(0.055 * RS ./ RD)   # the label: beyond the tick, OUTSIDE the wedge")
		println(io, "for i in eachindex(RD); GMT.plot!(GMT.mat2ds([REG[1] + 1e-6 RD[i]; REG[1] - DT[i] RD[i]]), lw = 1, lc = :black, noclip = true); end")
		println(io, "text!(GMT.mat2ds([REG[1] .- DL RD]; text = string.(DEPTHS)), justify = :MR, noclip = true, font = (10, \"Helvetica\"))")
	else
		println(io, "grdimage(S, region = REG, proj = \"X\" * string(FIGSIZE) * \"c/", r4(7.5), "c\", cmap = C, frame = (annot = :auto, axes = :WSen))")
	end
	println(io, "colorbar!(position = (outside = true, anchor = :BC, offset = (0, 1.2)), frame = (annot = :auto, ylabel = ",
	        repr(String(lbl)), "), cmap = C)")
	println(io)
	println(io, "showfig()")
	return String(take!(io))
end

# The script of the polar section this window is SHOWING, or nothing when its polar panel is not open: the panel's
# volume, slice, slice position, radial scale, palette range, annotation steps and light, read from the window.
# File > Plot with GMT.jl calls this first (`_script_open_editor`), so a window with a polar section exports that
# section instead of stopping at "no exportable layer" (a volume is not one of the raster layers the generic export
# rebuilds), and the figure is the panel's.
function _volume_polar_window_script(scene::Ptr{Cvoid})::Union{Nothing,String}
	buf = Vector{UInt8}(undef, 1024)
	axis = Ref{Cint}(0);  kr = Ref{Cdouble}(1.0)
	cmin = Ref{Cdouble}(NaN);  cmax = Ref{Cdouble}(NaN);  dstep = Ref{Cdouble}(0.0);  astep = Ref{Cdouble}(0.0)
	ok = ccall(_fn(:gmtvtk_volume_polar_state_h), Cint,
	           (Ptr{Cvoid}, Ptr{UInt8}, Cint, Ptr{Cint}, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cdouble}),
	           scene, buf, Cint(length(buf)), axis, kr, cmin, cmax, dstep, astep)
	ok == 1 || return nothing
	name = unsafe_string(pointer(buf))
	at = ccall(_fn(:gmtvtk_volume_slice_at_h), Cint, (Ptr{Cvoid}, Cstring, Cint), scene, name, axis[])
	at < 0 && return nothing
	pnh = Ref{Cint}(0);  pnz = Ref{Cint}(0)
	lit = ccall(_fn(:gmtvtk_volume_polar_shade_h), Cint, (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Ptr{Cint}, Ptr{Cint}),
	            scene, C_NULL, Cint(0), pnh, pnz) == 1
	mg = Vector{Cdouble}(undef, 8)                      # the surface map the panel shows, when it shows one
	mapgeo = ccall(_fn(:gmtvtk_volume_polar_map_state_h), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), scene, mg) == 1 ? Tuple(mg) : nothing
	return _volume_section_script(scene, name, Int(axis[]), Int(at) + 1, kr[];
	                              cmin = cmin[], cmax = cmax[], dstep = dstep[], astep = astep[], shade = lit, map = mapgeo)
end

# The polar button's right-click "Plot with GMT.jl…" (the panel is open on that slice by then): this window's
# editor gets the script of the section the panel shows.
function _on_volume_section_script(scene::Ptr{Cvoid}, name::AbstractString, axis::Integer, kr::Real = 1.0)::Nothing
	try
		txt = _volume_polar_window_script(scene)
		txt === nothing && error("Open the polar section first.")
		ccall(_fn(:gmtvtk_script_editor_show_h), Cint, (Ptr{Cvoid}, Cstring), scene, txt)    # THIS window's Plot with GMT.jl editor
	catch e
		_TEST_MODE[] ? rethrow() :
			ccall(_fn(:gmtvtk_error_box), Cvoid, (Ptr{Cvoid}, Cstring, Cstring), scene, "Volume section", sprint(showerror, e))
	end
	return nothing
end

# The volume's buffer becomes the cube's in-RAM copy: ONE copy of the data, the layer slider slicing it in
# place. A layer on screen that was a view into the OLD copy is mounted again from the new one before the
# old is let go -- the viewer holds that view, not the copy it points into.
function _cube_ram_from_volume!(scene::Ptr{Cvoid}, c::_CubeState, G1::GMTgrid, v::Vector{Float32}, coords::Vector{Float64})
	nx, ny = _grid_dims(G1)
	nz = length(coords)
	z3 = reshape(v, ny, nx, nz)                        # GMT.jl's (ny,nx) dims, x fastest in memory: "BRB"
	lo, hi = _finite_extrema(z3)
	dv = nz > 1 ? (coords[end] - coords[1]) / (nz - 1) : 1.0
	C = GMT.GMTgrid(; proj4=G1.proj4, wkt=G1.wkt, epsg=G1.epsg, geog=G1.geog,
		range=Float64[G1.range[1], G1.range[2], G1.range[3], G1.range[4], lo, hi, coords[1], coords[end]],
		inc=Float64[G1.inc[1], G1.inc[2], dv], registration=G1.registration, nodata=G1.nodata,
		x=G1.x, y=G1.y, v=copy(coords), z=z3, layout="BRB")
	old = c.ram
	GC.@preserve old begin
		c.ram = C
		cur = c.cur
		if old !== nothing && cur !== nothing && c.loaded
			c.cur = nothing                                # re-fetch: the slab now comes from the new copy
			_cube_show_layer!(scene, c.info.name, Cint(cur.layer - 1), Cint(cur.useglob ? 1 : 0))
		end
	end
	_cube_dock_inram!(scene, c)
	return nothing
end

# THE BASE MAP BEHIND A VOLUME (the Volume slices dialog's Opacity slider on the Cartesian display): the Base Map tool's
# own picture (etopo4 cropped to the region, `_crop_etopo4`) of the volume's longitude/latitude range, added once as an
# image layer called "Base map (<volume>)". It is a backdrop: it does NOT take the window over (no `_adopt_new_element`,
# which would hide the volume); the C side sets its opacity and shows/hides it.
function _on_volume_basemap(scene::Ptr{Cvoid}, name::AbstractString)::Cvoid
	G = _find_object(scene, :grid, name)
	(G isa GMTgrid && length(G.v) > 1) || error("\"$name\" is not a volume.")
	W, E = Float64(minimum(G.x)), Float64(maximum(G.x))
	S, N = Float64(minimum(G.y)), Float64(maximum(G.y))
	nm = "Base map ($name)"
	if E > 180.0 + 1e-6                                   # a [0 360] model: the Pacific-centred Earth, as the Base Map tool's wrap view
		I, _, _, S2, N2 = _crop_etopo4(-180.0, 180.0, S, N)
		_roll_lon_to_360!(I)
		dW, dE, S, N = 0.0, 360.0, S2, N2
	else
		I, cW, cE, S, N = _crop_etopo4(max(W, -180.0), min(E, 180.0), S, N)
		dW, dE = cW, cE
	end
	_georef_image!(I, dW, dE, S, N)
	I.proj4 = "+proj=longlat +datum=WGS84 +no_defs"
	I.epsg  = 4326
	_add_image_to_scene(scene, I, nm; promote = false, record = false)
	return
end
