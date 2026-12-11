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
# `src`: the grid whose referencing the volume has (a cube's own layer, for "Volume slices…" on a cube);
# nothing = an Earth model, on lon/lat WGS84. `vunit`: the unit of the third axis.
# `zaxis`: (name, unit, isdepth) of the third axis for the slices dialog; nothing = an Earth model's depth.
function _push_volume(scene::Ptr{Cvoid}, M, name::String; src::Union{GMTgrid,Nothing}=nothing, vunit::String="km",
                      zaxis::Union{Nothing,Tuple{String,String,Bool}}=nothing)
	nx, ny, nz = length(M.x), length(M.y), length(M.depth)
	(nx >= 2 && ny >= 2 && nz >= 2) || error("add_volume!: the model is $(nx)x$(ny)x$(nz); a volume needs 2 nodes per axis")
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
	ok == 0 && error("add_volume!: the volume was not added (window closed?)")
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
	ccall(_fn(:gmtvtk_volume_slices_h), Cint, (Ptr{Cvoid}, Cstring), scene, nm)
	return nm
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
			depth = _emc_axis_of(d3) == 3 || lowercase(strip(pos)) == "down"
			# z increasing: a depth is read deepest first (z = -depth), anything else smallest first.
			f3 = length(c3) > 1 && (depth ? c3[end] > c3[1] : c3[end] < c3[1])
			lname = _ge_nc_attr_str(arr, "long_name")
			units = _ge_nc_attr_str(arr, "units")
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
