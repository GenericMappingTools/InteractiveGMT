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
		nx, ny, nz = length(crd[1]), length(crd[2]), length(crd[3])
		bstride = (1, nx, nx * ny)                     # buffer position of +1 along lon, lat, depth
		start = UInt64[]; count = UInt64[]; step = Int64[]; stride = Int64[]
		# Wanted order: lon and lat increasing, depth DECREASING (deepest first), so z = -depth increases.
		flip(a) = length(crd[a]) > 1 && (a == 3 ? crd[a][end] > crd[a][1] : crd[a][end] < crd[a][1])
		for (k, d) in enumerate(dims)
			a = ax[k]
			f = flip(a)
			push!(start, f ? UInt64(d[2] - 1) : UInt64(0))
			push!(count, UInt64(d[2]))
			push!(step,  f ? Int64(-1) : Int64(1))
			push!(stride, Int64(bstride[a]))
		end
		for a in 1:3                                   # the coordinates in the order the read delivers
			flip(a) && reverse!(crd[a])
		end
		miss  = _ge_nc_attr(arr, "missing_value")
		fill  = _ge_nc_attr(arr, "_FillValue")
		scale = _ge_nc_attr(arr, "scale_factor")
		off   = _ge_nc_attr(arr, "add_offset")
		lname = _ge_nc_attr_str(arr, "long_name")
		units = _ge_nc_attr_str(arr, "units")
		v   = Vector{Float32}(undef, nx * ny * nz)
		edt = _shnc_edt_f32()
		r = ccall((:GDALMDArrayRead, GMT.libgdal), Cint,
		          (Ptr{Cvoid}, Ptr{UInt64}, Ptr{UInt64}, Ptr{Int64}, Ptr{Int64}, Ptr{Cvoid}, Ptr{Cvoid}, Ptr{Cvoid}, Csize_t),
		          arr, start, count, step, stride, edt, v, C_NULL, 0)
		_shnc_release_edt(edt)
		_shnc_release_array(arr)
		r == 0 && error("emcread: failed reading \"$vn\" from \"$path\"")
		@inbounds for i in eachindex(v)
			x = v[i]
			((miss !== nothing && x == Float32(miss)) || (fill !== nothing && x == Float32(fill))) && (v[i] = NaN32)
		end
		(scale !== nothing && scale != 1.0) && (v .*= Float32(scale))
		(off   !== nothing && off   != 0.0) && (v .+= Float32(off))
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

# The volume's colour nodes. An ANOMALY (a "%" unit, or a variable named d…: dvs, dvp, dlnvs) gets a
# palette symmetric about 0 with slow = red, the convention of every tomography figure; an absolute
# quantity (vs in km/s, …) gets "seis" over its own range, slow = red too.
# The range is the 1st..99th percentile, not min..max: a handful of extreme nodes at a model's edge
# (NA07 reaches -18.8 % where almost all of it lies within +-3 %) would otherwise wash every slice out
# to the palette's middle colour.
function _volume_cpt(M)
	finite = filter(isfinite, M.v)
	isempty(finite) && return (Float64[], Float64[], 0)
	pct(x, p) = Float64(partialsort!(x, clamp(round(Int, p * length(x)), 1, length(x))))
	lo, hi = pct(finite, 0.01), pct(finite, 0.99)
	anomaly = _volume_is_anomaly(M)
	if anomaly
		a = pct(abs.(finite), 0.99)
		a > 0 || (a = 1.0)
		cz, crgb, n = _cpt_nodes_range(-a, a, :polar)
		# polar runs blue -> white -> red, low -> high; slow (negative) must be red: flip the colours.
		if n > 0
			c3 = reshape(crgb, 3, n)
			crgb = vec(c3[:, end:-1:1])
		end
		return (cz, crgb, n)
	end
	hi > lo || (hi = lo + 1)
	return _cpt_nodes_range(lo, hi, :seis)
end

"""
	add_volume!(fig, path::AbstractString; var::AbstractString="", name::AbstractString="")

Add the 3-D Earth model in `path` (an EarthScope EMC netCDF, see [`emcread`](@ref)) to the window `fig`
(any viewer window, an empty `viz()` one included) as a volume layer: three slice planes (longitude,
latitude, depth) coloured by the model, moved with the "Volume slices" dialog that opens with it.
Depth is drawn downwards, in km. Opening such a file (File > Open, drag and drop) does the same.
Returns `fig`.
"""
function add_volume!(fig::Union{QtFigure,QtFV,QtImage,QtEmpty}, path::AbstractString; var::AbstractString="",
                     name::AbstractString="")
	_add_volume(getfield(fig, :h), String(path), String(var), String(name))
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
function _push_volume(scene::Ptr{Cvoid}, M, name::String)
	nx, ny, nz = length(M.x), length(M.y), length(M.depth)
	(nx >= 2 && ny >= 2 && nz >= 2) || error("add_volume!: the model is $(nx)x$(ny)x$(nz); a volume needs 2 nodes per axis")
	zc = _volume_z(M.depth, M.depth_units)              # buffer order, increasing up
	cz, crgb, nc = _volume_cpt(M)
	nm = isempty(name) ? (isempty(M.title) ? M.var : "$(M.title) $(M.var)") : name
	lbl = isempty(M.units) ? M.var : "$(M.var) ($(M.units))"
	v = _zoffer!(M.v)                                   # offered: the viewer pins it, never copies it
	ok = GC.@preserve v cz crgb ccall(_fn(:gmtvtk_add_volume_h), Cint,
		(Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cint, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cdouble},
		 Ptr{Cdouble}, Ptr{Cdouble}, Cint, Cint, Cstring, Cstring),
		scene, v, Cint(nx), Cint(ny), Cint(nz), M.x, M.y, zc,
		nc > 0 ? cz : C_NULL, nc > 0 ? crgb : C_NULL, Cint(nc), Cint(1), nm, lbl)
	ok == 0 && error("add_volume!: the volume was not added (window closed?)")
	bb = GMT.mat2ds([M.x[1] M.y[1] minimum(zc); M.x[end] M.y[end] maximum(zc)])
	# The model is on longitude/latitude (the reader takes no other axes), so it is REFERENCED: lon/lat
	# WGS84, like any plain geographic grid (crs_from geographic=true). A window that has no system yet
	# takes it from here -- without it every Geography leaf (coastlines first) refuses the window as
	# "no known referencing system". A window already referenced keeps its own.
	wc = _window_crs(scene)
	(isempty(wc.proj4) && isempty(wc.wkt) && wc.epsg == 0) && _apply_crs!(scene, crs_from(bb; geographic=true))
	# The model IS a grid cube, and is registered as one under its handle's name: grdinfo, Save and every
	# tool that looks a layer up by name (_find_object :grid) find it like any grid. Built ON the same
	# buffer the viewer pinned -- x fastest, south first, bottom layer first = "BRB" with GMT.jl's (ny,nx)
	# Julia dims -- so it is the one copy, read where it lies (SACRED_LAW.md, grid memory layout).
	G = GMT.mat2grid(reshape(M.v, ny, nx, nz); x = M.x, y = M.y, v = zc, layout = "BRB", geog = 1, proj4 = GMT.prj4WGS84,
	                 title = M.title, rem = M.long_name, z_unit = M.units, v_unit = "km")
	_remember_object!(scene, :grid, nm, G)
	_adopt_new_element(scene, nm, bb)
	ccall(_fn(:gmtvtk_volume_slices_h), Cint, (Ptr{Cvoid}, Cstring), scene, nm)
	return nm
end
