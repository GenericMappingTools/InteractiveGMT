# File drag-and-drop. The C side calls `_on_drop` with the receiving window's Scene* handle and
# each dropped file's path; we read it (GMT.gmtread, which auto-detects a large range of formats)
# and add it INTO that window — a new surface/image actor or a line/point overlay, listed in the
# window's "Scene Objects" panel.
#
# The @cfunction pointer + its registration are RUNTIME values, created in __init__ (NOT at top
# level — a precompiled @cfunction is invalid), exactly like the in-window console callback.

# Called on the UI thread from inside the Qt pump when a file is dropped on a viewer window.
# An EMPTY launcher window (no primary surface) is PROMOTED IN PLACE: the SAME window is
# reconfigured into a full viewer (real scales + axes + colorbar + 3-D view + Scene Objects panel)
# — the window is reused, NOT replaced. A populated window gets the file ADDED into it (extra
# surface/image/overlay). `promote` is true exactly when the receiving window is the bare launcher.
# The String method is the ONE open-a-file-into-a-window path: window drop, File > Open,
# File > Recent Files (all via the Cstring wrapper) AND the desktop-icon drop (iview_app.jl,
# which opens an empty launcher and routes the file here) — never a second build path.
_on_drop(scene::Ptr{Cvoid}, cpath::Cstring)::Cvoid = _on_drop(scene, unsafe_string(cpath))
function _on_drop(scene::Ptr{Cvoid}, path::AbstractString)::Cvoid
	# File > Open xy(z) enters through this SAME file-open callback. The tagged envelope is
	# "igmtxy:<mode>|<needsBase 0/1>|<path>": the requested rendering, whether the window is still a
	# bare launcher (sceneNeedsBase, the one predicate sceneEnsureBase also asks), and the file.
	# No region travels here: _on_import_xy clips through _clip_to_display, which reads the display
	# bounds itself — one reader, not a copy shipped alongside it.
	if startswith(path, "igmtxy:")
		f = split(path[8:end], '|')
		length(f) >= 3 || return
		mode  = Symbol(f[1])
		empty = strip(String(f[2])) == "1"                  # sceneNeedsBase, asked C-side (70_window.cpp)
		file  = String(join(f[3:end], '|'))                 # a path may legitimately contain '|'
		_on_import_xy(scene, file, mode, empty)
		return
	end
	# A dropped file is the other way a first grid arrives, and it pays the same compile + read wait,
	# so it puts up the same dialog. Re-entrant with view_grid's own pair, and a no-op once the first
	# open of the session has been paid for.
	_load_dialog_begin("Opening $(basename(String(path)))…")
	try
		# A .igmtz is a SAVED SESSION, not a data file -- route through the SAME loader File > Load
		# Session uses (_on_load_session), never gmtread. Same operation, same function (SACRED_LAW.md).
		if lowercase(splitext(path)[2]) == ".igmtz"
			# A .igmtz is a SAVED SESSION, not a data file. Route through gmtvtk_load_session_h, the
			# EXACT SAME C++ path (loadSessionIntoWindow, 70_window.cpp) File > Load Session uses --
			# including its priming progress-dialog warm-up, which a brand-new just-created window
			# (desktop-icon drop -> iview()) needs to avoid garbling the Scene Objects tree. One
			# session-load path, never a second Julia-side re-derivation (SACRED_LAW.md).
			ccall(_fn(:gmtvtk_load_session_h), Cvoid, (Ptr{Cvoid}, Cstring), scene, String(path))
			return
		end
		# PostScript is a PAGE to look at, not data for this window: it opens in a PostScript viewer window
		# of its own (GSview, gsview.jl), independent of this one.
		if lowercase(splitext(path)[2]) in (".ps", ".eps")
			gsview(String(path))
			return
		end
		# An MGD77 cruise (legacy *.gmt binary or MGD77+ netCDF) is TRACK data to be EDITED, not a
		# grid to be displayed: route it to the track editor, the SAME window Geophysics > Magnetics
		# > gmtedit opens (SACRED_LAW.md -- one operation, one function). Recognised by CONTENT, so a
		# plain netCDF grid or an ASCII table that merely wears a .gmt extension is untouched. Without
		# this a dropped MGD77+ file hit the multi-variable picker and tried to load lon/lat/mtf1 as
		# grids, which is meaningless for a cruise.
		if _ge_is_mgd77(String(path))
			_ge_open_dropped(scene, String(path))
			return
		end
		# Already shown in a live window -> raise that window and ignore the duplicate drop.
		_open_window_for(path) != C_NULL && return
		empty = ccall(_fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), scene) == 0

		# A netCDF file can carry SEVERAL named variables (2-D grids and 3-D cubes). When it does,
		# pop the modal picker so the user chooses which variable to load (or all of them). A plain
		# single-variable grid returns an empty list and loads straight through.
		vars = _netcdf_subdatasets(path)
		# The Scene Objects element names this open creates. The open-once filter is keyed on them one
		# by one: when the last of them is removed the file counts as closed and can be opened again
		# (`_mark_file_open` / `_forget_file_element!`, dispatch.jl).
		made = String[]
		# NSWING's own tsunami netCDF (a static 2-D "bathymetry" grid + at least one time-varying 3-D
		# quantity) is ONE dataset, not a pile of variables to choose between, and the only thing that
		# can display it is the Aquamoto viewer -- so it lands there directly, never in the generic
		# multi-variable picker. The viewer opens the file ITSELF, through the exact same
		# AquamotoWindow::openFor + openPath the Geophysics > Tsunamis > Aquamoto viewer menu entry and
		# its Browse button go through (SACRED_LAW.md -- one open path, not a second one wired from
		# here); `gmtvtk_aqua_queue_open` only defers that to the next event-loop turn, so THIS callback
		# (already running inside a Qt event) returns before the viewer calls back into Julia.
		if _is_aquamoto_file(vars)
			ccall(_fn(:gmtvtk_aqua_queue_open), Cvoid, (Ptr{Cvoid}, Cstring), scene, String(path))
			push!(made, basename(String(path)))   # Aquamoto names its layer after the file (aquamoto.jl)
			try
				ccall(_fn(:gmtvtk_add_recent), Cvoid, (Cstring, Cint), abspath(String(path)), Cint(0))
			catch
			end
		elseif length(vars) > 1
			rows = join(("$(v.name)\t$(_dims_str(v.dims))\t$(v.typ)" for v in vars), '\n')
			sel  = Vector{Cint}(undef, length(vars))           # picker fills 0-based indices of ticked vars
			pre  = Ref{Cint}(0)                                 # "compute per-layer min/max" checkbox state
			# The busy spinner must NOT be up while a modal dialog waits for an answer: it paints over
			# the picker, so the open looks like it hung forever when it is really waiting for a click
			# on a window the user cannot see. Down before the question — the read that follows is fast
			# (0.6 s for a 4 km global L3m grid), so it does not need a spinner of its own.
			_load_dialog_end()
			nsel = ccall(_fn(:gmtvtk_pick_netcdf_var), Cint,
			             (Ptr{Cvoid}, Cstring, Cstring, Ptr{Cint}, Cint, Ptr{Cint}),
			             scene, basename(path), rows, sel, Cint(length(vars)), pre)
			nsel <= 0 && return                                # cancelled / nothing ticked -> nothing loaded
			chosen  = [vars[sel[i] + 1] for i in 1:nsel]
			prescan = pre[] != 0
			# A Level-2 SWATH (OB.DAAC MODIS/VIIRS/OLCI L2: arrays at the sensor, with their own lon/lat
			# arrays) holds no regular grid, so the picked variable cannot be loaded as one: it goes to
			# Satellite > Remote sensing > "MODIS L2 swath to grid", opened with this file and the picked
			# variable selected; nothing is gridded until its Grid it is pressed. Deferred to the next
			# event-loop turn, like Aquamoto's.
			if _rs_is_l2_swath(String(path))
				_RS_L2_PICKED[abspath(String(path))] = String(split(chosen[1].name, '/')[end])
				ccall(_fn(:gmtvtk_remotes_queue_open), Cvoid, (Ptr{Cvoid}, Cstring, Cstring), scene, "modisl2", String(path))
				try
					ccall(_fn(:gmtvtk_add_recent), Cvoid, (Cstring, Cint), abspath(String(path)), Cint(0))
				catch
				end
				return
			end
			# A 3-D variable is tagged " (3D)" in the Scene Objects panel so it reads as a cube, not a
			# plain grid (`_var_dispname`).
			if length(chosen) == 1                             # single variable -> full cube slider if 3-D
				v = chosen[1]
				_open_spec_into(scene, "$(path)?$(v.name)", _var_dispname(v), empty; recent=path, prescan=prescan)
				push!(made, _var_dispname(v))
			else                                               # a subset -> each variable its own surface
				for (i, v) in enumerate(chosen)
					spec = "$(path)?$(v.name)"; dn = _var_dispname(v)
					push!(made, dn)
					isbase = empty && i == 1                    # first var promotes the launcher (if empty)
					if length(v.dims) >= 3                      # a CUBE: read it FULLY (all layers), not one slice
						if isbase
							n, zmn, zmx = _cube_probe(spec)
							_on_3d_cube_dropped(scene, spec, dn, true, n, zmn, zmx; prescan=prescan)  # base + slider
						else
							_load_cube_element(scene, spec, dn, prescan)                 # extra; slider via its menu
						end
					else                                        # a plain 2-D grid
						_drop_into(scene, _gmtread_trb(spec), dn; promote=isbase, source=spec)
					end
					# Only the FIRST loaded variable stays active/visible (whether or not it promoted the
					# launcher -- a drop into an already-populated window never promotes, but i==1 is
					# still the one meant to be active); every other one loads but starts UNCHECKED in
					# Scene Objects (same "add hidden" convention aquamoto.jl uses for its own extras).
					i == 1 || ccall(_fn(:gmtvtk_set_object_visible), Cint, (Ptr{Cvoid}, Cstring, Cint), scene, dn, Cint(0))
				end
				# Remember the file (not the "?var" specs) in File > Recent Files.
				try
					ccall(_fn(:gmtvtk_add_recent), Cvoid, (Cstring, Cint), abspath(String(path)), Cint(0))
				catch
				end
			end
		else
			# Cube files (3-D netCDF/grd) are NEVER read whole here -- a header-only probe decides the
			# layer count, then the slider dialog pulls one slice at a time (see _on_3d_cube_dropped).
			_open_spec_into(scene, path, basename(path), empty; recent=path)
			push!(made, basename(String(path)))
		end
		# Promoting the empty launcher makes this file the window's primary content -> retitle it.
		# A drop into an already-populated window just adds an extra layer, so its title is left alone.
		empty && ccall(_fn(:gmtvtk_set_title_h), Cvoid, (Ptr{Cvoid}, Cstring), scene, "i'GMT -- $(basename(path))")
		_mark_file_open(path, scene, made)     # a re-drop is ignored while these elements are on screen
	catch e
		_tool_failed(scene, "Open '$(basename(path))'", e)
	finally
		_load_dialog_end()             # comes down whether the open succeeded or blew up
	end
	return
end

# ---- THE swath-sounding reader: MB-System's mbgetdata -----------------------------------------------
# Every swath read in iGMT (opening a .mbXX / .mb-1, CUBE gridding) goes through here. mbgetdata (the GMT
# module of MB-System's supplement) reads the raw beams: lon, lat, z (up), each nping x nbeam, NaN where a
# ping has no such beam; -A-1000000 moves every FLAGGED beam (the file's flags and its .esf edits) a
# million metres away (up, as mbgetdata applies a negative -A). The path goes in as Windows writes it:
# MB-System's datalist reader takes the "C:/..." entries of a datalist given as "C:/dir/list" for
# relative paths and finds no file. One read per file (until it changes).
const _MB_SOUNDINGS_CACHE = Ref{Tuple{String,Float64,Any}}(("", 0.0, nothing))
function _mb_soundings(path::String)
	isfile(path) || error("swath file not found: $path")
	(cp, ct, cd) = _MB_SOUNDINGS_CACHE[]
	(cp == path && ct == mtime(path) && cd !== nothing) && return cd
	S = GMT.gmt("mbgetdata -I" * _gmt_quote_path(replace(path, '/' => '\\')) * " -A-1000000")
	(S isa AbstractVector && length(S) >= 3 && !isempty(S[1].data)) ||
		error("mbgetdata gave no soundings for $(basename(path))")
	r = (Float64.(S[1].data), Float64.(S[2].data), Float64.(S[3].data))
	_MB_SOUNDINGS_CACHE[] = (path, mtime(path), r)
	return r
end

# Every ping's time, ship position and file, in mbgetdata's ping order: MB-System's mblist -OM_X_Y.F (one
# GMT record per ping: the time, the sensor navigation lon/lat, the file name as its text).
# -> (times, file index per ping (0-based), files, navlon, navlat)
function _mb_pings(path::String)
	P = GMT.gmt("mblist -I" * _gmt_quote_path(replace(path, '/' => '\\')) * " -OM_X_Y.F")
	(P isa GMTdataset && !isempty(P.data)) || error("mblist gave no pings for $(basename(path))")
	times = Float64.(P.data[:, 1])
	files = String[]
	idx = Vector{Cint}(undef, length(times))
	for (k, f) in enumerate(P.text)
		(isempty(files) || files[end] != f) && push!(files, f)
		idx[k] = Cint(length(files) - 1)
	end
	return times, idx, files, Float64.(P.data[:, 2]), Float64.(P.data[:, 3])
end

# The GOOD soundings of a swath file / datalist as an x,y,z point table (lon, lat, elevation).
# Which beams of mbgetdata's ping x beam arrays are GOOD soundings: present, and not shifted away as
# flagged by -A-1000000. One mask for every reader of "the good soundings".
_mb_good_mask(lon::Matrix{Float64}, lat::Matrix{Float64}, z::Matrix{Float64}) =
	.!isnan.(z) .& .!isnan.(lon) .& .!isnan.(lat) .& (abs.(z) .< 500000.0)

function _mb_good_dataset(path::String)::GMTdataset
	lon, lat, z = _mb_soundings(path)
	good = _mb_good_mask(lon, lat, z)
	any(good) || error("no good sounding in $(basename(path))")
	D = GMT.mat2ds([lon[good] lat[good] z[good]]; geom = GMT.wkbPoint)
	D.proj4 = "+proj=longlat +datum=WGS84"
	return D
end

# Flag, in each swath file's .esf, the good soundings of `path` (a swath file or datalist) where
# `flagged` is true -- `flagged` in _mb_good_dataset's order (column-major over mbgetdata's ping x beam
# arrays). Each one is keyed by its ping time and beam, as MB-System's edit save files are, and saved as
# a FILTER flag by the same routine the 3D Soundings pane's Save uses (gmtvtk_mb_esf_flag).
function _mb_flag_to_esf(path::String, flagged::Vector{Bool})
	lon, lat, z = _mb_soundings(path)
	idx = findall(vec(_mb_good_mask(lon, lat, z)))
	length(idx) == length(flagged) ||
		error("$(length(flagged)) flags for $(length(idx)) good soundings in $(basename(path))")
	ptime, pfile, files = _mb_pings(path)
	nping = size(z, 1)
	length(ptime) == nping || error("mblist lists $(length(ptime)) pings, mbgetdata $nping")
	sel = idx[flagged]
	ping = Cint[(k - 1) % nping for k in sel]
	beam = Cint[(k - 1) ÷ nping for k in sel]
	isempty(ping) && return 0
	n = ccall(_fn(:gmtvtk_mb_esf_flag), Cint, (Cstring, Ptr{Cdouble}, Ptr{Cint}, Cint, Ptr{Cint}, Ptr{Cint}, Cint),
	          join(files, '\n'), ptime, pfile, Cint(nping), ping, beam, Cint(length(ping)))
	n < 0 && error("the edits could not be written to the .esf of $(basename(path))")
	return Int(n)
end

# The GOOD soundings of window `scene`'s 3D Soundings pane as they stand -- the pane's edits included --
# as the same x,y,z point table `_mb_good_dataset` makes (lon, lat, elevation): what its CUBE gridding grids.
function _mb_cloud_dataset(scene::Ptr{Cvoid})::GMTdataset
	n = Int(ccall(_fn(:gmtvtk_mb_cloud_good_h), Cint, (Ptr{Cvoid}, Ptr{Cdouble}, Cint), scene, C_NULL, 0))
	n < 0 && error("this window has no swath point cloud (3D Soundings pane)")
	n == 0 && error("the point cloud has no good sounding")
	xyz = Vector{Float64}(undef, 3 * n)
	ccall(_fn(:gmtvtk_mb_cloud_good_h), Cint, (Ptr{Cvoid}, Ptr{Cdouble}, Cint), scene, xyz, Cint(n))
	D = GMT.mat2ds(permutedims(reshape(xyz, 3, n)); geom = GMT.wkbPoint)
	D.proj4 = "+proj=longlat +datum=WGS84"
	return D
end

# Open ONE grid/image source (`spec`, a plain path or a "file.nc?var" subdataset) into the window.
# Header-probes for cube-ness first: a multi-layer 3-D cube goes to the slider dialog (lazy per-slice
# reads); anything else is read whole and dispatched by type. `recent` is the path recorded in File >
# Recent Files (the plain file, never the "?var" spec, so a re-open re-shows the variable picker).
function _open_spec_into(scene::Ptr{Cvoid}, spec::AbstractString, name::AbstractString, empty::Bool;
                         recent::AbstractString=spec, prescan::Bool=false)
	# A SHAPENC .nc (written by `shapenc`, shapenc.jl) is vector data (point/polygon/polyline
	# ensembles) wearing a netCDF extension, not a grid -- `GMT.gmtread`/the cube probe below would
	# either fail on it or misread it. Recognized by its own "SHAPENC_type" global attribute, then
	# fed into the SAME Vector{<:GMTdataset} overlay path any other multi-segment file already uses
	# (`_drop_into`), never a separate display path (SACRED_LAW.md).
	if _shnc_is_shapenc(String(spec))
		_add_shapenc_bounded(scene, String(spec), name, empty, recent) && return
		D = _shnc_read(String(spec))
		isempty(recent) || _record_recent(recent, D)
		_drop_into(scene, D, name; promote=empty, source=String(spec))
		return
	end
	# A 3-D EARTH MODEL (an EarthScope EMC netCDF: a variable on longitude, latitude and depth) is a
	# VOLUME, not a stack of maps: it becomes a volume layer with its slice planes (volume.jl). Checked
	# before the cube probe, which would otherwise take it as depth layers (or fail on it outright).
	let ev = _emc_probe(String(spec))
		if !isempty(ev)
			path, var = _emc_split_spec(String(spec))
			# Named as the caller names it: that name is what the open-once filter is keyed on.
			_add_volume(scene, path, isempty(var) ? ev[1] : var, String(name))
			isempty(recent) || try
				ccall(_fn(:gmtvtk_add_recent), Cvoid, (Cstring, Cint), abspath(String(recent)), Cint(0))
			catch
			end
			return
		end
	end
	# VTK's OWN formats (.vtp/.vti/.vtr/.vts/.vtu/.vtm/.vtk/.vtkhdf + the .pvt* parallel forms) and the
	# 3-D mesh-exchange ones (.ply/.obj/.stl/.off/.g/.gltf/.glb) are what neither GMT nor GDAL can
	# parse -- `gmtread` just errors on them. VTK reads them
	# natively, so they are caught HERE and handed to the DLL (gmtvtk_open_vtk_h -> 87_vtkio.cpp),
	# which classifies the dataset and feeds it to the SAME grid / mesh / overlay builders every other
	# source uses. `.hdf` / `.h5` are deliberately NOT in this list: plain HDF5 rasters stay on GDAL.
	# (File > Recent Files is stamped C++-side, where the dataset kind the file turned out to hold --
	# grid vs mesh/vector -- is actually known.)
	# A Draco-compressed glTF (mbmesh's mesh.glb, Save mesh… > glTF binary) is beyond vtkGLTFReader:
	# MB-System reads it, the reader the mbmesh dialog uses, and it goes in through the same mesh door.
	if _gltf_needs_draco(String(spec))
		fv = _mbmesh_glb_geodetic(String(spec))
		isempty(recent) || _record_recent(recent, fv)
		_mbmesh_show(scene, fv, _mbmesh_free_name(scene, String(name)))
		return
	end
	if _is_vtk_file(String(spec))
		_open_vtk_into(scene, String(spec), name, empty)
		return
	end
	# A MULTIBAND raster (.vrt and friends) is a stack, not one raster, and GMT's own reader cannot
	# even TYPE a .vrt ("Must select the input data type") — so it has to be recognised BEFORE the
	# plain read, or the file simply fails to open. `_bands_open_first!` registers it for
	# Image > Load Bands and puts its FIRST band on screen, which is Mirone's multiband open. Returns
	# false for everything else (an RGB photo included), and then the ordinary path below runs.
	let shown = _bands_open_first!(scene, String(spec), String(name), empty, String(recent))
		if !isempty(shown)
			_list_parts!(scene, String(spec), shown)
			return
		end
	end
	# An MB-System swath file (.mbXX / .mbXXX, XX = the MBIO format number) or datalist (.mb-1, a list of
	# swath files) is read with MB-System's own mbgetdata (its GMT module), ONCE: every beam's lon/lat/z,
	# ping x beam, every FLAGGED beam (the file's flags and its .esf edits) shifted by -1000000 by -A. The
	# good soundings are the point cloud -- EXACTLY a .laz from there: the same promotion / overlay path
	# below -- and all of them, flagged too, go to the window's 3D Soundings pane. The path as Windows
	# writes it: MB-System's datalist reader takes the "C:/..." entries of a datalist given as
	# "C:/dir/list" for relative paths and finds no file.
	if occursin(r"^\.mb(\d{2,3}|-1)$", lowercase(splitext(String(spec))[2]))
		lon, lat, z = _mb_soundings(String(spec))
		data = _mb_good_dataset(String(spec))
		isempty(recent) || _record_recent(recent, data)
		_drop_into(scene, data, name; promote=empty, source=String(spec))
		_load_dialog_end()
		if haskey(_LIB_FNS, :gmtvtk_mb_cloud_pane_h)
			# every ping's time and file (MB-System's mblist -OM.F, the same ping order as mbgetdata):
			# what the pane saves its edits by, in each file's .esf
			ptime, pfile, files, navlon, navlat = _mb_pings(String(spec))
			length(ptime) == size(z, 1) ||
				error("mblist lists $(length(ptime)) pings, mbgetdata $(size(z, 1)): the edits could not be saved")
			ccall(_fn(:gmtvtk_mb_cloud_pane_h), Cint,
			      (Ptr{Cvoid}, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cdouble}, Cint, Cint, Cstring, Ptr{Cdouble}, Ptr{Cint}, Cstring),
			      scene, lon, lat, z, Cint(size(z, 1)), Cint(size(z, 2)), basename(String(spec)),
			      ptime, pfile, join(files, '\n'))
			# the ship's navigation lines, one per file, under one master group (the pane's Navigation toggle)
			# each file's MBIO format, as MB-System names its files: <name>.mbNN (its "MB-System" menu)
			fmts = Cint[(m = match(r"\.mb(\d+)$"i, f)) === nothing ? 0 : parse(Cint, m.captures[1]) for f in files]
			haskey(_LIB_FNS, :gmtvtk_mb_cloud_nav_h) &&
				ccall(_fn(:gmtvtk_mb_cloud_nav_h), Cint,
				      (Ptr{Cvoid}, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cint}, Cint, Cstring, Ptr{Cint}, Cint, Cstring),
				      scene, navlon, navlat, pfile, Cint(length(navlon)), join(files, '\n'),
				      fmts, Cint(length(fmts)), "Navigation - " * basename(String(spec)))
		end
		return
	end
	n_layers, zmin, zmax = _cube_probe(spec)
	if n_layers > 1
		# A header that carries no global z-range (a band stack has none) MUST be scanned: the range is
		# what the "global min/max" colour option and the axis pin are made of, and zeros are not it.
		_on_3d_cube_dropped(scene, String(spec), name, empty, n_layers, zmin, zmax;
		                    prescan = prescan || !(zmax > zmin))
		_list_parts!(scene, String(spec), String(name))
	else
		data = _gmtread_trb(String(spec))
		isempty(recent) || _record_recent(recent, data)
		ok = _drop_into(scene, data, name; promote=empty, source=String(spec))
		# SACRED_LAW.md raster-own-axes law: EACH raster creates ITS OWN axes, UNCONDITIONALLY --
		# primary or extra, no exceptions. It NEVER reuses/inherits whatever axes are already showing.
		# Never called for a GMTdataset/Vector{GMTdataset} (a vector overlay never touches axes at all
		# — the separate Vector-import-onto-existing-display law).
		is_table = data isa GMTdataset || data isa AbstractVector{<:GMTdataset}
		(ok === false || is_table) || _adopt_new_element(scene, name, data)   # not all _drop_into methods return Bool
		# A MULTIBAND raster (a .vrt, an n1/n14-17, any GDAL file with more than one band) is
		# registered so Image > Load Bands can pull its other bands into this window later — Mirone's
		# `toBandsList` (aux_funs.m), same moment, same purpose. Best-effort: a probe that fails just
		# leaves the tool saying the window has no bands.
		is_table || try; _bands_register!(scene, String(spec)); catch; end
		is_table || _list_parts!(scene, String(spec), String(name))
	end
	return
end

# A .vrt's SOURCE FILES, as full paths, in the order the VRT names them, each once. A
# relativeToVRT="1" name is resolved against the VRT's own folder.
function _vrt_source_files(vrt::String)::Vector{String}
	xml = read(vrt, String)
	out = String[]
	for m in eachmatch(r"<SourceFilename([^>]*)>([^<]+)</SourceFilename>", xml)
		f = String(strip(m.captures[2]))
		f = replace(f, "&lt;" => "<", "&gt;" => ">", "&quot;" => "\"", "&apos;" => "'", "&amp;" => "&")
		occursin(r"relativeToVRT\s*=\s*\"1\"", m.captures[1]) && (f = joinpath(dirname(vrt), f))
		startswith(f, "/vsi") || (f = normpath(f))
		f in out || push!(out, f)
	end
	return out
end

# Scene Objects: what a just-opened multi-part raster is made of, listed under its handle `handle`.
#   a .vrt on disk  -> its source FILES, each with "Load file" (gmtvtk_set_source_files_h);
#   any other multi-band raster (a cube: a Band cube GeoTIFF, a band stack) -> its BANDS, each with
#                      "Load band" (gmtvtk_set_source_bands_h -> _on_band_row), labelled as the
#                      Remote sensing band pickers label them (`_rs_bands`: "B4 (red)", a description).
# A netCDF/GMT grid cube is left alone: its layers are walked with the layer slider.
const _SRC_BANDS = Dict{Tuple{Ptr{Cvoid},String},Tuple{String,Vector{String}}}()   # (scene, handle) -> (file, labels)

# Is this band stack Landsat or Sentinel-2? Either every band carries the description Band cube gives
# those bands (RemoteS' Lsat8_desc / Sentinel2_*_desc: "Band4 - Red [0.64-0.67]"), or the product names
# say so (`_rs_sensor`: LC08_/LT05_/S2A_/T29SNC_…/HLS).
function _is_spectral_cube(file::String, labels::Vector{String})::Bool
	known = union(values(RemoteS.Lsat8_desc), values(RemoteS.Sentinel2_10m_desc), values(RemoteS.Sentinel2_20m_desc))
	all(l -> l in known, labels) && return true
	return _rs_sensor(basename(file) * "\n" * join(labels, "\n")) !== nothing
end

function _list_parts!(scene::Ptr{Cvoid}, spec::String, handle::String)::Nothing
	base = String(first(split(spec, '?')))
	isfile(base) || return nothing
	ext = lowercase(splitext(base)[2])
	if ext == ".vrt"
		files = try
			_vrt_source_files(base)
		catch e
			@warn "Could not read the source files of $base" exception = e
			String[]
		end
		isempty(files) || ccall(_fn(:gmtvtk_set_source_files_h), Cvoid, (Ptr{Cvoid}, Cstring, Cstring),
		                        scene, handle, join(files, '\n'))
		return nothing
	end
	(occursin('?', spec) || ext in (".nc", ".grd", ".cpt")) && return nothing
	labels = try _rs_bands(base) catch; String[] end
	length(labels) > 1 || return nothing
	_SRC_BANDS[(scene, handle)] = (base, labels)
	# The cube's members are its BANDS, nothing else: the cube's own file is NEVER listed as a member of
	# itself (it used to be, as a "source file" row -- user, 2026-11-26: "a cube cannot have as a member
	# a reference to itself"). Only a .vrt has source files, and those are other files (branch above).
	ccall(_fn(:gmtvtk_set_source_bands_h), Cvoid, (Ptr{Cvoid}, Cstring, Cstring),
	      scene, handle, join(labels, '\n'))
	# A cube of Landsat or Sentinel-2 bands: its handle offers "Spectral indices…" on this file.
	_is_spectral_cube(base, labels) &&
		ccall(_fn(:gmtvtk_set_spectral_cube_h), Cvoid, (Ptr{Cvoid}, Cstring, Cint), scene, handle, Cint(1))
	return nothing
end

# C callback, a band row's "Load band": band `k` of the cube behind handle `owner`, added to the window
# as an element of its own, through the same two steps a newly opened file takes (_drop_into, then
# _adopt_new_element: its own handle, its own axes, what the window shows).
function _on_band_row(scene::Ptr{Cvoid}, cowner::Cstring, k::Cint)::Cvoid
	try
		owner = unsafe_string(cowner)
		src = get(_SRC_BANDS, (scene, owner), nothing)
		src === nothing && error("no band list for \"$owner\"")
		file, labels = src
		(1 <= k <= length(labels)) || error("band $k out of range (1..$(length(labels)))")
		B = _bands_read(file, Int(k))
		name = string(splitext(basename(file))[1], " — ", labels[k])
		empty = ccall(_fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), scene) == 0
		_drop_into(scene, B, name; promote = empty, source = file)
		_adopt_new_element(scene, name, B)
	catch e
		@tool_error "Load band failed" exception = (e, catch_backtrace())
	end
	return nothing
end

# A TABLE an element carries with it, kept IN MEMORY: an HLS cube's time series (date, mean, clear
# fraction per layer) when nothing was written to disk. Scene Objects lists it under the element's group
# (gmtvtk_set_source_tables_h), and its row offers Show table / Plot in the X,Y tool / Save as
# (_on_table_row). `x` is the time axis the plot uses (epoch seconds, shown as dates), `cols` the plotted columns,
# `write` writes the table to a path (the same writer the run's own save uses).
struct _SrcTable
	label::String
	D::GMTdataset
	x::Vector{Float64}                                 # the plot's X: each row's time, Unix epoch seconds
	cols::Vector{Int}
	write::Function
	plotted::Base.RefValue{Tuple{Ptr{Cvoid},Int64}}   # (X,Y window, page id) it was last plotted on
end
_SrcTable(label::String, D::GMTdataset, x::Vector{Float64}, cols::Vector{Int}, write::Function) =
	_SrcTable(label, D, x, cols, write, Ref((C_NULL, Int64(0))))
const _SRC_TABLES = Dict{Tuple{Ptr{Cvoid},String},Vector{_SrcTable}}()   # (scene, element) -> its tables

function _set_src_table!(scene::Ptr{Cvoid}, owner::String, t::_SrcTable)::Nothing
	v = get!(_SRC_TABLES, (scene, owner), _SrcTable[])
	filter!(x -> x.label != t.label, v)
	push!(v, t)
	ccall(_fn(:gmtvtk_set_source_tables_h), Cvoid, (Ptr{Cvoid}, Cstring, Cstring),
	      scene, owner, join((x.label for x in v), '\n'))
	return nothing
end

# C callback, a table row's menu: 1 = Show table (the Data Viewer), 2 = Plot in the X,Y tool (each
# column against the time, one series each), 3 = Save as (asks where).
function _on_table_row(scene::Ptr{Cvoid}, cowner::Cstring, k::Cint, action::Cint)::Cvoid
	try
		owner = unsafe_string(cowner)
		v = get(_SRC_TABLES, (scene, owner), nothing)
		(v === nothing || !(1 <= k <= length(v))) && error("no table $k for \"$owner\"")
		t = v[k]
		if action == 1
			show_table(scene, t.D; name = t.label)
		elseif action == 2
			# PLOTTED ONCE: a second Plot brings back the page it was drawn on, never a duplicate. Only when
			# that page is gone (closed, or its window) is it drawn again.
			ph, pid = t.plotted[]
			if ph != C_NULL && ccall(_fn(:gmtvtk_xyplot_is_alive), Cint, (Ptr{Cvoid},), ph) != 0 &&
			   ccall(_fn(:gmtvtk_xyplot_show_page_id), Cint, (Ptr{Cvoid}, Int64), ph, pid) == 1
				ccall(_fn(:gmtvtk_xyplot_bring_front), Cvoid, (Ptr{Cvoid},), ph)
				return nothing
			end
			cn = t.D.colnames
			x = t.x                                       # epoch seconds: the X axis reads as dates
			p = nothing
			for c in t.cols
				y = Float64.(t.D.data[:, c])
				nm = c <= length(cn) ? cn[c] : "column $c"
				p === nothing ? (p = _xyplot(x, y; name = nm, title = t.label, xlabel = "Date", ylabel = nm, xtime = :date)) :
				                _xyadd!(p, x, y; name = nm)
			end
			if p !== nothing
				t.plotted[] = (p.h, ccall(_fn(:gmtvtk_xyplot_page_id), Int64, (Ptr{Cvoid},), p.h))
				ccall(_fn(:gmtvtk_xyplot_bring_front), Cvoid, (Ptr{Cvoid},), p.h)
			end
		elseif action == 3
			buf = Vector{UInt8}(undef, 32768)
			n = ccall(_fn(:gmtvtk_ask_save_path_h), Cint, (Ptr{Cvoid}, Cstring, Cstring, Cstring, Ptr{UInt8}, Cint),
			          scene, "Save $(t.label)", "series.csv", "CSV table (*.csv)", buf, length(buf))
			n > 0 || return nothing
			path = String(buf[1:n])
			isempty(splitext(path)[2]) && (path *= ".csv")
			t.write(path)
			_viewer_log_info(scene, "$(t.label) written to $(path)")
		end
	catch e
		@tool_error "Table row failed" exception = (e, catch_backtrace())
	end
	return nothing
end
# A newly OPENED FILE is what the window shows: it is made visible, everything previously displayed
# is hidden (its Scene Objects rows go unchecked with it), and the axes cube + camera re-frame onto
# THIS element's own X/Y/Z extent -- a new file is a new quantity in its own units and never wears
# the previous layer's frame. One C-side function does all of it (gmtvtk_show_new_element_h), so
# every load path behaves identically. Called only from the FILE-open path: an in-window computation
# (a cube layer switch, a nested transplant) manages its own layers and must not be swept up in this.
function _adopt_new_element(scene::Ptr{Cvoid}, name::AbstractString, data)::Nothing
	bb = _element_bbox(data)
	# Images keep a margin so their axis tick labels stay on screen; grids fill edge-to-edge (the
	# existing grid convention -- see gmtvtk_reframe_h's own `keepMargin` note).
	margin = data isa GMTimage ? 1 : 0
	ccall(_fn(:gmtvtk_show_new_element_h), Cvoid,
	      (Ptr{Cvoid}, Cstring, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cint),
	      scene, String(name), bb[1], bb[2], bb[3], bb[4], bb[5], bb[6],
	      Cint(bb === _NO_BBOX ? 0 : 1), Cint(margin))
	return nothing
end

const _NO_BBOX = (0.0, 1.0, 0.0, 1.0, 0.0, 1.0)

# (xmin,xmax,ymin,ymax,zmin,zmax) of a dropped object, in its own coordinates. Grids and images carry
# a 6-element `range`; a dataset carries `bbox`. `_NO_BBOX` (returned identically for anything with no
# usable extent) tells `_adopt_new_element` to skip the re-frame and only do the show/hide half.
function _element_bbox(data)::NTuple{6,Float64}
	r = data isa GMTgrid || data isa GMTimage ? data.range :
	    data isa GMTfv ? _fv_bbox(data) :
	    data isa GMTdataset ? data.bbox :
	    (data isa AbstractVector{<:GMTdataset} && !isempty(data)) ? data[1].ds_bbox : Float64[]
	length(r) < 4 && return _NO_BBOX
	# An IMAGE is flat: its range[5:6] holds its PIXEL values (a tile mosaic 0..253, a Base Map tile
	# 31..238), never a height — taken as Z they made a 253-unit-tall frame over a 1-degree map and
	# crushed every 3-D thing on it (the Landsat Quicklook 3-D stack collapsed to a dot).
	data isa GMTimage && return (Float64(r[1]), Float64(r[2]), Float64(r[3]), Float64(r[4]), 0.0, 0.0)
	z0, z1 = length(r) >= 6 ? (Float64(r[5]), Float64(r[6])) : (0.0, 1.0)
	return (Float64(r[1]), Float64(r[2]), Float64(r[3]), Float64(r[4]), z0, z1)
end

# ── VTK's own formats ─────────────────────────────────────────────────────────────────────────
# The extensions VTK reads natively and neither GMT nor GDAL can. `.hdf` / `.h5` are deliberately
# ABSENT: a plain HDF5 raster is GDAL's, and only VTK's own `.vtkhdf` belongs here.
#
# Second group: the 3-D MESH-EXCHANGE formats. Same door, same reason — VTK has a reader, GMT and
# GDAL do not — and they need nothing new on either side of it: each one hands back polydata, which
# is what `vtkioFromPolyData` already turns into a mesh / line / point-cloud layer. BYU's own `.g`
# is deliberately absent — it is BRL-CAD's extension too, and claiming it would swallow files VTK
# cannot read; `.byu` is unambiguous. Mirrored by `vtkioIsVtkPath` (87_vtkio.cpp); the two lists
# gain an extension together or a file routes here that the C side will not read.
const _VTK_EXTS = Set{String}([".vtk", ".vti", ".vtr", ".vts", ".vtp", ".vtu", ".vtm", ".vtmb",
                               ".pvti", ".pvtr", ".pvts", ".pvtp", ".pvtu", ".vtkhdf",
                               ".ply", ".obj", ".stl", ".off", ".byu", ".gltf", ".glb", ".splat", ".spz"])

# Is this path (or "file?var" spec) a VTK-format file? Splits on '?' first for the same reason
# `_cube_probe` does: splitext of "…nc?var" yields ".nc?var", never ".nc".
_is_vtk_file(path::AbstractString) =
	lowercase(splitext(String(first(split(String(path), '?'))))[2]) in _VTK_EXTS

# Does this .glb/.gltf require KHR_draco_mesh_compression? Reads only the JSON (a .glb's first chunk).
function _gltf_needs_draco(path::String)::Bool
	ext = lowercase(splitext(path)[2])
	(ext == ".glb" || ext == ".gltf") && isfile(path) || return false
	json = try
		open(path) do io
			if ext == ".glb"
				read(io, UInt32) == 0x46546c67 || return ""        # "glTF"
				skip(io, 8)
				len = Int(read(io, UInt32))
				read(io, UInt32) == 0x4e4f534a || return ""        # "JSON"
				String(read(io, len))
			else
				String(read(io))
			end
		end
	catch
		""
	end
	m = match(r"\"extensionsRequired\"\s*:\s*\[([^\]]*)\]", json)
	return m !== nothing && occursin("KHR_draco_mesh_compression", m.captures[1])
end

# Hand a VTK file to the DLL, which reads it (87_vtkio.cpp) and routes the dataset into this window
# through the ordinary grid / mesh / overlay builders. `promote` means the window is a bare launcher.
# Returns true if anything was displayed; a failure is reported in the window's Errors console with
# the reason VTK gave, exactly like any other failed open.
function _open_vtk_into(scene::Ptr{Cvoid}, path::String, name::AbstractString, promote::Bool)::Bool
	err = Vector{UInt8}(undef, 512)
	rc = ccall(_fn(:gmtvtk_open_vtk_h), Cint,
	           (Ptr{Cvoid}, Cstring, Cstring, Cint, Ptr{UInt8}, Cint),
	           scene, path, String(name), Cint(promote ? 1 : 0), err, Cint(length(err)))
	rc != 0 && return true
	msg = String(err[1:something(findfirst(==(0x00), err), length(err) + 1) - 1])
	_viewer_log_error(scene, "Open '$(basename(path))' FAILED: $(isempty(msg) ? "unreadable VTK file" : msg)")
	return false
end

# SHAPENC "bounded ensembles" (shapenc.jl's `_shnc_read_bounded`): an OUTER boundary polygon
# (+ optional INNER holes) wrapping a point swarm. Mirone's own display convention -- plot ONLY the
# OUT/IN boundary, keep the swarm hidden until the user picks "Plot interior points" in the OUT
# polygon's Scene Objects menu (55_lineprops.cpp; gmtvtk_add_overlay_bounded_h stashes the swarm on
# the C++ side, no second Julia round-trip). Returns `false` (does nothing) when the file has no
# bounded ensemble at all, so the caller falls back to the plain `_shnc_read` + `_drop_into` path
# unchanged (e.g. CARTA604_IH.nc, a bare point cloud with no OUT/IN polygons).
function _add_shapenc_bounded(scene::Ptr{Cvoid}, path::String, name::AbstractString, promote::Bool,
                               recent::AbstractString)::Bool
	ents = _shnc_read_bounded(path)
	isempty(ents) && return false
	any(e -> e.outp !== nothing, ents) || return false
	isempty(recent) || _record_recent(recent, ents[1].ds)

	if promote
		shown = GMT.GMTdataset[]
		for e in ents
			m = e.outp !== nothing ? e.outp : e.ds.data[:, 1:2]
			push!(shown, GMT.mat2ds(m; proj4=e.ds.proj4, geom=GMT.wkbPolygon))
		end
		W, E, S, N = _dataset_bbox(shown)
		dx = E - W; dy = N - S
		px = dx == 0 ? 1.0 : 0.05dx; py = dy == 0 ? 1.0 : 0.05dy
		W -= px; E += px; S -= py; N += py
		d1 = ents[1].ds
		geog = _isgeog(d1) == 1
		zblank = zeros(Float32, 2, 2)
		ccall(_fn(:gmtvtk_promote_surface_h), Cint,
		      (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
		       Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{Cuchar}, Cint, Cint, Cint, Cint, Cstring, Cint),
		      scene, zblank, Cint(2), Cint(2), W, E, S, N, Cint(geog ? 1 : 0),
		      C_NULL, C_NULL, Cint(0), C_NULL, Cint(0), Cint(0), Cint(0), Cint(1), "", Cint(0))
		ccall(_fn(:gmtvtk_hide_surface), Cvoid, (Ptr{Cvoid},), scene)
		if geog
			crs = crs_from(d1; geographic=true)
			hascrs(crs) && ccall(_fn(:gmtvtk_set_crs), Cvoid, (Ptr{Cvoid}, Cstring, Cstring, Cint),
			                     scene, crs.proj4, crs.wkt, Cint(crs.epsg))
		end
	end

	base = String(name)
	# Every handle this file produces (every OUT boundary, every IN hole, and later every "Plot
	# interior points" points overlay -- 55_lineprops.cpp propagates the SAME groupName) folds under
	# ONE master Scene Objects row named for the FILE, with hide-all/Remove-all for free from the
	# existing groupName mechanism (Geography > Plate boundaries already proved it) -- never a
	# separate ungrouped row per handle. SACRED_LAW.md: "each file creates its own master handle."
	gname = isempty(base) ? splitext(basename(path))[1] : base
	for e in ents
		if e.outp === nothing            # no boundary for this ensemble -- plain point/line, unchanged
			_add_dataset_to_scene(scene, e.ds, "ensemble $(e.kk)"; groupName=gname)
			continue
		end
		# Boundary and swarm in the file's own system -> the window's, by THE crossing (crs.jl).
		outds = _dataset_to_window(scene, GMT.mat2ds(e.outp; proj4=e.ds.proj4, geom=GMT.wkbPolygon); kind = :lines)
		outds === nothing && continue                  # this ensemble lies off the window
		xyzOut, segoffOut, nsegOut, nOut = _pack_dataset_flat(outds)
		cr, cg, cb = _ovl_color(nothing, :lines)

		sw = _dataset_to_window(scene, e.ds; kind = :points)
		swarm = sw === nothing ? zeros(0, 3) : sw isa GMTdataset ? sw.data : reduce(vcat, [s.data for s in sw])
		nInterior = size(swarm, 1)
		xyzInterior = Vector{Float64}(undef, 3 * nInterior)
		@inbounds for k in 1:nInterior
			xyzInterior[3k-2] = swarm[k, 1]
			xyzInterior[3k-1] = swarm[k, 2]
			xyzInterior[3k]   = size(swarm, 2) >= 3 ? swarm[k, 3] : 0.0
		end

		nm_out = "boundary $(e.kk)"
		ccall(_fn(:gmtvtk_add_overlay_bounded_h), Cint,
		      (Ptr{Cvoid}, Ptr{Cdouble}, Cint, Ptr{Cint}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble,
		       Cstring, Cstring, Ptr{Cdouble}, Cint, Cint),
		      scene, xyzOut, Cint(nOut), segoffOut, Cint(nsegOut), Cint(1), cr, cg, cb, 0.0, 0.0,
		      nm_out, gname, xyzInterior, Cint(nInterior), Cint(1))

		# IN holes: same bounded API, no interior payload of their own -- also tagged
		# isShapencBoundary so their own context menu drops Length/Azimuth/Convert-to-points too.
		for (j, m) in enumerate(e.ins)
			inds = _dataset_to_window(scene, GMT.mat2ds(m; proj4=e.ds.proj4, geom=GMT.wkbPolygon); kind = :lines)
			inds === nothing && continue
			xyzIn, segoffIn, nsegIn, nIn = _pack_dataset_flat(inds)
			ccall(_fn(:gmtvtk_add_overlay_bounded_h), Cint,
			      (Ptr{Cvoid}, Ptr{Cdouble}, Cint, Ptr{Cint}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble,
			       Cstring, Cstring, Ptr{Cdouble}, Cint, Cint),
			      scene, xyzIn, Cint(nIn), segoffIn, Cint(nsegIn), Cint(1), cr, cg, cb, 0.0, 0.0,
			      "$nm_out hole $j", gname, C_NULL, Cint(0), Cint(1))
		end
	end
	true
end

# C++ bridge target for the "Point cloud view" menu item on a SHAPENC interior-points overlay
# (55_lineprops.cpp, Overlay::isShapencInteriorPoints): pulls that overlay's raw x,y,z directly into
# a Julia-owned buffer via gmtvtk_overlay_points_h (ALL in-process -- no temp file, project rule: never
# write one) and opens it in the REAL 3-D point-cloud viewer (`_view_points`: Z axis, colour-by-height,
# rubber-band select) instead of the flat overlay display. `scene`/`actor` are the raw pointers the
# C++ click handler embedded in the eval command (same idiom nestCreateBlankGrid already uses for the
# scene handle); `geog` comes straight from the C++ window's own CRS state (`s->hasCRS()`).
function _on_pointcloud_view(scene::Ptr{Cvoid}, actor::Ptr{Cvoid}, n::Integer, geog::Bool)
	n <= 0 && return nothing
	buf = Vector{Float64}(undef, 3n)
	ok = ccall(_fn(:gmtvtk_overlay_points_h), Cint,
	           (Ptr{Cvoid}, Ptr{Cvoid}, Ptr{Cdouble}, Cint), scene, actor, buf, Cint(n))
	if ok == 0
		@tool_error "Point cloud view: could not read the overlay's points"
		return nothing
	end
	# `buf` is column-major (x-block, y-block, z-block -- gmtvtk_overlay_points_h fills it that way
	# on purpose) so this reshape is a real Julia Array sharing `buf`'s own memory, zero copy.
	xyz = reshape(buf, Int(n), 3)
	_view_points(GMT.mat2ds(xyz); geographic=geog)
	return nothing
end

# THE gdalinfo door of this package. `GMT.gdalinfo(fname)` opens the file with `Gdal.unsafe_read` and
# never closes the dataset, so on Windows the FILE HANDLE lives for the rest of the session and the
# file can no longer be deleted or overwritten: a second Benchmark 1 run died on
# `unlink("…/benchmark1.nc"): resource busy or locked (EBUSY)` because merely LISTING the cube's
# variables had pinned it. Verified with a probe (copy the file, run the call, try to delete it):
# `gmtread("file.nc?var[0]")` leaves it deletable, `GMT.gdalinfo(path)` does not, and opening +
# `GDALClose` here does. A dataset object handed in by a caller is not ours to close, so it goes
# straight through.
function _gdalinfo(src)::String
	!(src isa AbstractString) && return String(GMT.gdalinfo(src))
	ds = GMT.Gdal.unsafe_read(String(src))
	(ds == C_NULL) && error("GDAL could not open '$src'")
	try
		return String(GMT.Gdal.gdalinfo(ds))
	finally
		GMT.Gdal.GDALClose(ds.ptr)
	end
end

# Enumerate the named variables of a multi-variable netCDF file via GDAL's Subdatasets report.
# Returns a Vector of (name, dims, typ) -- EMPTY for a plain single-variable grid (no Subdatasets
# block) or a non-netCDF file, in which case the caller loads the file directly (no picker). `dims`
# is the variable's shape as GDAL reports it ([4,11,21] for a 3-D cube); `typ` is a friendly
# element-type name. Reading a chosen variable back uses GMT's native "file.nc?var" syntax.
function _netcdf_subdatasets(path::AbstractString)::Vector{@NamedTuple{name::String, dims::Vector{Int}, typ::String}}
	out = @NamedTuple{name::String, dims::Vector{Int}, typ::String}[]
	ext = lowercase(splitext(String(path))[2])
	(ext != ".nc" && ext != ".grd") && return out
	local txt
	try
		txt = _gdalinfo(String(path))
	catch
		return out
	end
	(txt isa AbstractString && occursin("SUBDATASET_", txt)) || return out
	# Pair up SUBDATASET_k_NAME (the variable) with SUBDATASET_k_DESC (its shape + type).
	names = Dict{Int,String}(); descs = Dict{Int,String}()
	for line in split(txt, '\n')
		m = match(r"SUBDATASET_(\d+)_NAME=(.*)", line)
		if m !== nothing
			names[parse(Int, m.captures[1])] = strip(String(m.captures[2]))
			continue
		end
		m = match(r"SUBDATASET_(\d+)_DESC=(.*)", line)
		m !== nothing && (descs[parse(Int, m.captures[1])] = strip(String(m.captures[2])))
	end
	for k in sort(collect(keys(names)))
		nm = _subds_varname(names[k])
		nm == "" && continue
		dims, typ = _subds_shape_type(get(descs, k, ""))
		push!(out, (name=nm, dims=dims, typ=typ))
	end
	return out
end

# Variable name from a GDAL subdataset NAME token: NETCDF:"c:/path/file.nc":varname -> "varname".
# The path itself can contain ':' (a drive letter), so take everything AFTER the closing quote.
function _subds_varname(s::AbstractString)::String
	i = findlast('"', s)
	tail = i === nothing ? String(s) : s[nextind(s, i):end]
	return String(strip(lstrip(String(tail), ':')))
end

# Parse a GDAL subdataset DESC: "[4x11x21] temp (32-bit floating-point)" -> ([4,11,21], "Float32").
function _subds_shape_type(desc::AbstractString)
	dims = Int[]
	md = match(r"\[([0-9x]+)\]", desc)
	md !== nothing && (dims = [parse(Int, t) for t in split(md.captures[1], 'x')])
	typ = "?"
	mt = match(r"\(([^)]+)\)\s*$", desc)
	mt !== nothing && (typ = _gdal_typename(String(mt.captures[1])))
	return dims, typ
end

const _GDAL_TYPES = Dict(
	"8-bit unsigned integer" => "UInt8",  "8-bit integer" => "Int8",
	"16-bit unsigned integer" => "UInt16", "16-bit integer" => "Int16",
	"32-bit unsigned integer" => "UInt32", "32-bit integer" => "Int32",
	"32-bit floating-point" => "Float32",  "64-bit floating-point" => "Float64")
_gdal_typename(s::AbstractString) = get(_GDAL_TYPES, String(strip(s)), String(strip(s)))

# Human-readable shape for the picker ("4×11×21").
_dims_str(dims::Vector{Int}) = isempty(dims) ? "?" : join(string.(dims), "×")

# Scene Objects display name for a picked netCDF variable: a 3-D variable (a cube) gets a " (3D)"
# suffix so the panel distinguishes it from a plain 2-D grid.
_var_dispname(v) = length(v.dims) >= 3 ? "$(v.name) (3D)" : String(v.name)

# Dispatch the dropped object by type into the window `scene`. `promote` reuses the empty launcher.
# `source` is the on-disk file path (threaded to Save Session so the layer is stored as a file ref,
# not serialized data); empty for non-file callers.
_drop_into(scene::Ptr{Cvoid}, G::GMTgrid,  name; promote=false, source="") = _add_grid_to_scene(scene, G, name; promote, source)

# ── 3D cube support: one layer on disk at a time, never the whole cube in memory ──────────────
# A dropped cube is NEVER read with a plain `GMT.gmtread(path)` (that would materialize every
# layer). Instead `_cube_probe` reads the file HEADER ONLY (GMT.grdinfo -Q, GMT's own native
# cube reader -- no data) for the layer count and the whole cube's z-range, and the slider dialog
# pulls exactly ONE 2-D slice per move straight off disk via `GMT.gmtread(path, layer=k)`.
# Each cube's own `_CubeState` remembers the probe (path/name/promote/source/z-range); its `loaded`
# tracks whether a slice is already showing so later slider moves REPLACE it in place
# (`_apply_host_grid!`, the same in-place swap transplant.jl uses) instead of stacking a new grid
# per step.
#
# `_cube_probe` used to detect cube-ness via a GDAL raster-band count (`Gdal.nraster`) instead of
# `grdinfo -Q`, specifically to avoid a try/catch on every dropped .nc/.grd file. PROVEN WRONG:
# GDAL opened on the bare filename (no `NETCDF:"file":varname` subdataset selector) only ever
# reports the file's FIRST 2-D slice as "Band 1" for a genuine multi-layer COARDS cube -- verified
# live (`Gdal.nraster` returned 1 on a real 6-layer test cube). `grdinfo -Q` uses GMT's own native
# cube reader, not GDAL, and is the mechanism GMT.jl's cube support is actually built on --
# correctness comes first; the try/catch this needs is a one-time cost per dropped file, not a
# hot loop, so it was never a real problem to begin with.
# EVERY CUBE IS ITS OWN (SACRED_LAW.md). A window may hold SEVERAL cubes (an NDVI series, an EVI series,
# an RGB date series, a netCDF cube…), each a separate element. Each has ONE state record of its own,
# keyed by its Scene Objects name, and every cube operation is HANDED the cube it acts on — the C++ dock
# names it on every callback. There is NO per-window "active cube" slot that one cube's data is copied
# into and out of: that copy (the old _CUBE_INFO/_CUBE_CUR/_CUBE_RAM/_CUBE_CPT per-window dicts plus a
# snapshot/activate dance) is how a second cube's layer, palette, RAM cache and range landed on the first
# (user, 2026-12-10). `_CUBE_ACTIVE` only NAMES the cube the window's one layer slider drives.
#   info   : (path, name, promote, isbase, source, zmin, zmax, n_layers); `isbase` = the window's base
#            surface (slides in place), else an extra grid (also in place, its own LUT)
#   loaded : its first layer is mounted
#   cur    : the slice on show (layer, G, cmap, loc, glob, flat, useglob), or nothing. Lets the "global
#            min/max" checkbox rescale the colour in place when the layer is unchanged
#   ram    : the whole cube in RAM ("Load all in RAM", the prescan, a computed cube), or nothing; layer
#            switches then slice it (zero-copy `_cube_layer_view`)
#   lmm    : per-layer (min, max) from the prescan
#   cpt    : the palette applied to THIS cube (worn by every layer of it, of no other), or nothing
const _CubeInfo = @NamedTuple{path::String, name::String, promote::Bool, isbase::Bool, source::String, zmin::Float64, zmax::Float64, n_layers::Int}
mutable struct _CubeState
	info::_CubeInfo
	loaded::Bool
	cur::Any
	ram::Union{GMTgrid,Nothing}
	lmm::Vector{Tuple{Float64,Float64}}
	cpt::Union{Nothing,Tuple{Vector{Float64},Vector{Float64},Int}}
end
const _CUBES = Dict{Ptr{Cvoid}, Dict{String,_CubeState}}()
const _CUBE_ACTIVE = Dict{Ptr{Cvoid}, String}()
const _CUBES_RETIRED = Any[]          # a closed window's cubes, held until the next window closes (_forget_window!)

# The cube called `name` in this window, or nothing. "" names the window's BASE cube (the C++ side's
# empty surface name) and nothing else — never a fallback onto some other cube.
function _cube_named(scene::Ptr{Cvoid}, name::AbstractString)::Union{_CubeState,Nothing}
	reg = get(_CUBES, scene, nothing)
	reg === nothing && return nothing
	c = get(reg, String(name), nothing)
	(c !== nothing || !isempty(name)) && return c
	for (_, c) in reg
		c.info.isbase && return c
	end
	return nothing
end
# The cube the window's layer slider drives (Make movie's layer source), or nothing.
_active_cube(scene::Ptr{Cvoid}) = (nm = get(_CUBE_ACTIVE, scene, nothing); nm === nothing ? nothing : _cube_named(scene, nm))

# Header-only probe: (n_layers, zmin, zmax) for a netCDF/grd cube -- n_layers=0 if not a cube (or
# the header can't be read as one). ONE `grdinfo -Q` call gives both the layer count and the
# whole cube's z-range together (no data read either way).
function _cube_probe(path::String)::Tuple{Int,Float64,Float64}
	# A subdataset spec ("file.nc?var") carries the variable after '?'; the ext check must look at
	# the file part, not the whole spec (splitext of "…nc?var" yields ".nc?var", never ".nc").
	base = first(split(path, '?'))
	ext = lowercase(splitext(base)[2])
	(ext != ".nc" && ext != ".grd") && return _multiband_probe(path)
	local info
	try
		info = GMT.grdinfo(_gmt_safe_path(path), C=true, Q=true)
	catch
		return (0, 0.0, 0.0)   # not a cube (or unreadable) -- falls through to the plain-grid path
	end
	inl = findfirst(==("n_layers"), info.colnames)
	iz1 = findfirst(==("z_min"), info.colnames)
	iz2 = findfirst(==("z_max"), info.colnames)
	(inl === nothing || iz1 === nothing || iz2 === nothing) && return (0, 0.0, 0.0)
	n = Int(info.data[inl])
	return n > 1 ? (n, Float64(info.data[iz1]), Float64(info.data[iz2])) : (0, 0.0, 0.0)
end

# A MULTIBAND DATA RASTER IS A CUBE. A .vrt (what a Copernicus archive is unpacked into), a
# multiband elevation/anomaly tif — its bands are layers of one quantity, so they are navigated with
# the SAME layer slider a netCDF cube uses, are held in RAM by the same button, and are saved as a
# 3-D netCDF by the same one. Nothing here forks the cube machinery: the only thing a band stack
# needs of its own is how a layer is READ (`_bands_read`) and where its layer NAMES come from.
# PIXEL stacks (Byte/UInt16 — a photograph, a reflectance stack) are NOT this: they keep Mirone's
# multiband open and Image > Load Bands (`_bands_open_first!`, bandslist.jl).
#
# The band names, per path, for the window title. Filled here because this is the one probe every
# open goes through, and read by `_cube_band_name` when the slider moves.
const _CUBE_BAND_NAMES = Dict{String,Vector{String}}()

function _multiband_probe(path::String)::Tuple{Int,Float64,Float64}
	occursin('?', path) && return (0, 0.0, 0.0)          # a subdataset spec is not a band stack
	base = first(split(path, '?'))
	(isfile(base) || startswith(base, "/vsi")) || return (0, 0.0, 0.0)
	# Only files the band probe has ALREADY seen (every raster the open path offered to Load Bands,
	# moments earlier -- `_bands_open_first!` runs first and caches its answer) or one of the
	# multiband extensions by name. A dropped table or .cpt is not put through a gdalinfo to be told
	# it is not a raster.
	(haskey(_BANDS_PROBE, path) || lowercase(splitext(base)[2]) in _BANDS_EXT) || return (0, 0.0, 0.0)
	n, names, _, isdata = try
		_bands_probe(path)
	catch
		return (0, 0.0, 0.0)
	end
	(n > 1 && isdata) || return (0, 0.0, 0.0)
	_CUBE_BAND_NAMES[path] = names
	# No global z-range in a band-stack header: zmax == zmin is what tells the open path to prescan
	# (it computes the true global min/max, and caches the cube while it is at it).
	return (n, 0.0, 0.0)
end

_is_band_cube(path::String)::Bool = haskey(_CUBE_BAND_NAMES, path)

# The k-th band's name (the VRT's k-th source file, a band Description, else "Band_k").
function _cube_band_name(path::String, k::Int)::String
	ns = get(_CUBE_BAND_NAMES, path, nothing)
	(ns === nothing || k < 1 || k > length(ns)) && return ""
	return ns[k]
end

# Read one 2-D slice (1-based `k`) of a cube on disk. A plain single-variable cube uses GMT's
# `layer=` kwarg (GDAL cube reader). A SUBDATASET spec ("file.nc?var") must instead use GMT's own
# native COARDS layer syntax "file.nc?var[i]" (0-based) -- the GDAL `layer=` path errors on a "?"
# spec ("does not contain cube data").
# Read in "TRB" like every other grid (both spellings honour it); the layer grid then carries its own
# layout code to the viewer through `_grid_zbuf` / `_show_cube_layer_image!`. NOTE the whole-cube read
# below is different: it asks for NO layout, so GMT hands the 3-D cube back column-major and that path
# stays "BCB", its slab views inheriting `C.layout`. Do not "tidy" it into a TRB read without also
# teaching `_cube_layer_view` to slice row-major memory — the label is what every consumer reads.
_read_cube_layer(path::String, k::Int)::Union{GMTgrid,Nothing} = begin
	if _is_band_cube(path)
		g = try _bands_read(path, k) catch; nothing end
		return g isa GMTgrid ? g : nothing
	elseif occursin('?', path)
		_gmtread_trb("$(path)[$(k-1)]")
	else
		# THE VARIABLE IS NAMED BEFORE THE READ, not after a failure. A netCDF that carries MORE THAN
		# ONE VARIABLE (every nswing cube does: `z` + `bathymetry`) reaches GDAL as SUBDATASETS, not
		# as bands, so `gmtread(path, layer=k)` finds no raster at all — it returns nothing and
		# PRINTS "does not contain cube data (more than one layer)", which is the "only one layer"
		# every caller and every user ends up reading, whatever `grdinfo -Q` counted. When the file
		# has a 3-D variable, address it by name and none of that happens. The name comes from the
		# SAME `_netcdf_subdatasets` enumeration the multi-variable picker uses — never a hard-coded
		# "z".
		v = _cube_var(path)
		v !== nothing ? _gmtread_trb("$(path)?$(v)[$(k-1)]") :
		                (try _gmtread(path, layer=k, layout="TRB") catch; nothing end)
	end
end

# The name of the 3-D variable in a netCDF cube, or nothing when the file is not that shape. Cached:
# every layer read of the same file would otherwise pay for a gdalinfo.
const _CUBE_VAR = Dict{String,Union{String,Nothing}}()

function _cube_var(path::String)::Union{String,Nothing}
	get!(_CUBE_VAR, path) do
		for s in _netcdf_subdatasets(path)
			length(s.dims) == 3 && return s.name
		end
		return nothing
	end
end

# Read a whole cube into a 3-D GMTgrid for the "Load all in RAM" cache. A plain single-var cube uses
# GMT's layers=:all; a SUBDATASET spec stacks its native "?var[i]" slices into a (ny,nx,nlayers)
# array -- the same slab layout _cube_layer_view slices in place.
function _read_whole_cube(path::String, n::Int)::Union{GMTgrid,Nothing}
	# A band stack reads band by band, through the same `_read_cube_layer` the slider uses.
	_is_band_cube(path) && return _stack_cube_layers(path, n)
	if !occursin('?', path)
		# Same rule as `_read_cube_layer`: when the file has a 3-D variable, address it by name —
		# GDAL's band-count route sees a multi-variable netCDF as subdatasets and answers "not a cube".
		v = _cube_var(path)
		v !== nothing && return _read_whole_cube("$(path)?$(v)", n)
		C = try _gmtread(path, layers=:all) catch; nothing end
		return (C isa GMTgrid && ndims(C.z) == 3) ? C : nothing
	end
	# Same reader as `_read_cube_layer` above — one operation, one function. The stack then carries the
	# layout those slabs really have (`_cube_from_slabs`), because `_cube_layer_view` copies that label
	# onto every layer view it hands out.
	return _stack_cube_layers(path, n)
end

# Every layer of `path`, read one at a time and stacked into a 3-D grid. ONE function for both
# sources that have no whole-cube reader of their own (a "?var" subdataset spec and a band stack):
# each layer comes from `_read_cube_layer`, so the stack is built out of exactly the slices the
# slider shows. `nothing` when a layer cannot be read, or when the layers are not all the same size
# — a stack of differently-shaped layers is not a cube, and saying so beats a `cat` error.
function _stack_cube_layers(path::String, n::Int)::Union{GMTgrid,Nothing}
	slabs = GMTgrid[]
	for k in 1:n
		g = _read_cube_layer(path, k)
		g === nothing && return nothing
		(isempty(slabs) || size(g.z) == size(slabs[1].z)) || return nothing
		push!(slabs, g)
	end
	isempty(slabs) && return nothing
	z3 = cat((eltype(s.z) === Float32 ? s.z : Float32.(s.z) for s in slabs)...; dims=3)
	return _cube_from_slabs(z3, slabs[1])
end

# THE builder for an in-RAM cube stacked out of per-layer reads. `mat2grid` cannot know how the slabs
# were read, so it labels its result column-major — and a stack of ROW-major slabs wearing that label
# is read transposed by every consumer downstream (`_cube_layer_view` copies the label onto each layer
# view), which is vertical striping with no error anywhere. The layout a buffer really has travels
# with it: it comes from the layer that was actually read. Both cube stackers go through here
# (`_read_whole_cube` above, `_cube_prescan` below) so neither can forget it.
function _cube_from_slabs(z3::Array{Float32,3}, g1::GMTgrid)::GMTgrid
	# A ONE-LAYER CUBE IS BUILT HERE, not by `mat2grid`: that one replaces any `v` of length <= 1 with
	# `linspace(hdr[5], hdr[6], size(mat,3))` — for a single layer, `linspace(zmin, zmax, 1)`, which
	# throws ("endpoints differ") — and then reads `v[2] - v[1]` for the layer increment, which a
	# single layer does not have either. So a one-step cube could not be held in RAM at all. The
	# fields are the ones `_cube_layer_view` reads back out.
	#
	# The SECOND case that cannot go through `mat2grid` is a slab whose Julia dims are (nx, ny) rather
	# than (ny, nx) -- which is what a band read hands over (`gdaltranslate`, a .vrt band: 1440x721 for
	# a 1440-column, 721-row grid, x fastest and SAID SO in its layout). `mat2grid` checks
	# `length(x) == size(mat, 2)` and rejects it. Nothing here transposes anything (the grid-layout
	# law): the buffer is kept where it lies and the fields `_cube_layer_view` reads are filled by
	# hand, exactly as for the one-layer cube.
	dims_swapped = (size(z3, 1) != length(g1.y) || size(z3, 2) != length(g1.x))
	if size(z3, 3) == 1 || dims_swapped
		lo, hi = _finite_extrema(z3)
		nl = size(z3, 3)
		return GMT.GMTgrid(; proj4=g1.proj4, wkt=g1.wkt, epsg=g1.epsg, geog=g1.geog,
			range=Float64[g1.range[1], g1.range[2], g1.range[3], g1.range[4], lo, hi, 1.0, Float64(nl)],
			inc=Float64[g1.inc[1], g1.inc[2], 1.0], registration=g1.registration, nodata=g1.nodata,
			x=g1.x, y=g1.y, v=collect(1.0:nl), z=z3, layout=(isempty(g1.layout) ? "BCB" : g1.layout))
	end
	C = GMT.mat2grid(z3; x = g1.x, y = g1.y, v = collect(1.0:size(z3, 3)))
	isempty(g1.layout) || (C.layout = g1.layout)
	# …AND THE LAYERS' REFERENCING SYSTEM: `mat2grid` knows nothing of it, so a stacked cube came out
	# unreferenced and its window showed EPSG:000 for a UTM 29N cube whose every layer says so.
	C.proj4 = g1.proj4;  C.wkt = g1.wkt;  C.epsg = g1.epsg;  C.geog = g1.geog
	return C
end

# Handle a dropped cube file: remember (path, n_layers, global z-range), show the non-modal
# slider dialog. No grid is read here -- the first slice is pulled lazily once the dialog fires
# its initial layer.
function _on_3d_cube_dropped(scene::Ptr{Cvoid}, path::String, name::AbstractString, promote::Bool, n_layers::Int, zmin::Float64, zmax::Float64; prescan::Bool=false)
	c = _cube_load_common!(scene, path, String(name), true, promote, n_layers, zmin, zmax, prescan)
	_CUBE_ACTIVE[scene] = String(name)           # the dock opens on it
	# (The axes Z pin is applied by `_cube_write_surface!`, after each layer is mounted — it belongs to
	# the axes set that layer owns, and an extra cube's set is rebuilt on every switch.)
	ccall(_fn(:gmtvtk_show_cube_layer_dialog), Cvoid,
		(Ptr{Cvoid}, Cstring, Cint), scene, name, n_layers)   # fires layer 1 on the base surface + opens the dock
	_cube_dock_saveable!(scene, path)
	_cube_dock_inram!(scene, c)
	_finish_cube_element!(scene, String(name), n_layers)
end

# Is the cube's source ALREADY a 3-D netCDF? Then the dock's "Save as 3-D netCDF…" has nothing to do
# and is not offered; it is for what is not one yet (a band stack .vrt, a multi-band GeoTIFF).
# `path` may carry a "?variable" subdataset suffix.
_cube_is_netcdf(path::AbstractString)::Bool =
	lowercase(splitext(first(split(String(path), '?')))[2]) in (".nc", ".nc4", ".cdf", ".netcdf", ".grd")

_cube_dock_saveable!(scene::Ptr{Cvoid}, path::AbstractString) =
	ccall(_fn(:gmtvtk_cube_dock_saveable_h), Cvoid, (Ptr{Cvoid}, Cint), scene, Cint(!_cube_is_netcdf(path)))

# Load an EXTRA cube (one of several selected variables that is 3-D): read it fully (prescan into RAM),
# mount its first layer as an extra surface, and register it -- but do NOT auto-open the slider (the
# user opens it from the element's "Cube layers…" menu). `empty` is unused for extras (they never
# promote); kept for signature symmetry with the base path.
function _load_cube_element(scene::Ptr{Cvoid}, spec::String, name::String, prescan::Bool)
	n, zmn, zmx = _cube_probe(spec)
	n <= 1 && return false
	# Loading an extra does NOT touch the cube an open slider drives: the extra has its own state, and
	# gets the slider only when the user picks its "Cube layers…".
	_cube_load_common!(scene, spec, name, false, false, n, zmn, zmx, prescan)
	_cube_show_layer!(scene, name, Cint(0), Cint(0))          # mount layer 1 as an extra surface (no dialog)
	_finish_cube_element!(scene, name, n)
	return true
end

# A cube that exists ONLY IN MEMORY (a computed one: the HLS / Sentinel-2 index series with no file
# asked for). It goes through the same doors a cube FILE does — `_cube_load_common!`, the slider dock,
# `_cube_show_layer!`, `_finish_cube_element!` — with no path: the cube itself is the RAM cache every
# layer is sliced from (`_cube_layer_view`), and its per-layer range is scanned here as the prescan would.
# `isbase`: an empty window (the cube becomes its base and the slider opens), else an extra element.
function _open_ram_cube!(scene::Ptr{Cvoid}, C::GMTgrid, name::String, isbase::Bool)
	n = size(C.z, 3)
	mins = fill(Inf, n);  maxs = fill(-Inf, n)
	Threads.@threads for k in 1:n
		mins[k], maxs[k] = _finite_extrema(@view C.z[:, :, k])
	end
	c = _cube_load_common!(scene, "", name, isbase, isbase, n, minimum(mins), maximum(maxs), false)
	c.ram = C
	c.lmm = collect(zip(mins, maxs))
	if isbase
		_CUBE_ACTIVE[scene] = name             # the dock opens on it
		ccall(_fn(:gmtvtk_show_cube_layer_dialog), Cvoid, (Ptr{Cvoid}, Cstring, Cint), scene, name, n)
		_cube_dock_saveable!(scene, "")            # not a netCDF yet: "Save as 3-D netCDF…" is offered
		_cube_dock_inram!(scene, c)                # it IS in memory: there is nothing to load
	else
		_cube_show_layer!(scene, name, Cint(0), Cint(0))
	end
	_finish_cube_element!(scene, name, n)
	return
end

# A SERIES OF IMAGES as ONE layered element (an HLS true-colour time series: one picture per date). It
# goes through the SAME doors a grid cube does -- `_cube_load_common!`, the one layer slider ("Cube
# layers…" on its handle), `_on_load_cube_layer`, and therefore Make movie's layer source (`set_layer!`
# drives that callback). What differs is only what a layer IS: a picture, so a layer switch uploads its
# pixels into the SAME image in place (gmtvtk_image_set_pixels_h, the upload Image > Flip uses) -- the
# element, its row, its visibility, its axes and its place in the pile never change. `name` must already
# be on screen showing `imgs[1]`; `labels[k]` names layer k (its date) in the window title.
const _CUBE_IMAGES = Dict{Tuple{Ptr{Cvoid},String},NamedTuple{(:images, :labels),Tuple{Vector{GMTimage},Vector{String}}}}()
_cube_images(scene::Ptr{Cvoid}, info) = get(_CUBE_IMAGES, (scene, info.name), nothing)   # nothing = a grid cube

function _open_ram_image_series!(scene::Ptr{Cvoid}, imgs::Vector{<:GMTimage}, labels::Vector{String}, name::String)
	n = length(imgs)
	n == length(labels) || error("image series: $n images but $(length(labels)) labels")
	c = _cube_load_common!(scene, "", name, false, false, n, 0.0, 1.0, false)
	_CUBE_IMAGES[(scene, name)] = (images = Vector{GMTimage}(imgs), labels = labels)
	c.loaded = true
	_finish_cube_element!(scene, name, n)
	_cube_show_image_layer!(scene, c, 1, Cint(0), Cint(0))
	return nothing
end

# Layer `k` of the image series `c` on screen: its pixels into the series' image, IN PLACE.
function _cube_show_image_layer!(scene::Ptr{Cvoid}, c::_CubeState, k::Int, layer_index::Cint, use_global::Cint)::Nothing
	info = c.info
	ser  = _CUBE_IMAGES[(scene, info.name)]
	imgs = ser.images
	(1 <= k <= length(imgs)) || error("image series: layer $k out of range (1..$(length(imgs)))")
	I  = imgs[k]
	ir = I.range
	# The texture picked EXACTLY as the image add picks it (`_add_image_to_scene`): a one-band grey picture
	# or a Bool mask at one byte per pixel (`_grey_texture`), anything else as RGBA. A layer switch drawing
	# through another builder than the first upload made a series of masks come out black (true = 1).
	gt = _grey_texture(I)
	img, iw, ih, ibands = gt !== nothing ? gt : _drape_to_bbox(I, ir[1], ir[2], ir[3], ir[4]; outside = :transparent)
	ok = ccall(_fn(:gmtvtk_image_set_pixels_h), Cint, (Ptr{Cvoid}, Cstring, Ptr{Cuchar}, Cint, Cint, Cint),
	           scene, info.name, img, Cint(iw), Cint(ih), Cint(ibands))
	ok == 0 && error("image series: the window has no image named \"$(info.name)\"")
	eltype(I.image) == Bool && _push_image_dn(scene, info.name, I)   # a mask's readout: THIS layer's 0/1
	v = get(_SCENE_OBJS, scene, nothing)                 # Save / the readout hand out the picture on screen
	v === nothing || for i in eachindex(v)
		(v[i][1] === :image && v[i][2] == info.name) && (v[i] = (:image, v[i][2], I); break)
	end
	c.cur = (layer = k, G = nothing, cmap = "", loc = nothing, glob = nothing, flat = true,
	         useglob = (use_global != 0))
	if _cube_driven(scene, c)
		_mark_cube(scene, layer_index, use_global)
		ccall(_fn(:gmtvtk_set_title_extra_h), Cvoid, (Ptr{Cvoid}, Cstring), scene,
		      "layer $k/$(length(imgs)): $(ser.labels[k])")
	end
	return nothing
end

# Shared setup for a cube (base or extra): its OWN state record, registered under its name, then
# optionally prescanned (every layer once for the true per-layer + global min/max -- fixes the axis pin
# + "global min/max" for cubes whose header omits the z-range, e.g. subdataset "?var" specs). A cube
# re-opened under the same name starts afresh (not in RAM, its default colormap); no OTHER cube's record
# is touched, and the cube the slider drives stays the one it drives.
function _cube_load_common!(scene::Ptr{Cvoid}, path::String, name::String, isbase::Bool, promote::Bool,
                            n_layers::Int, zmin::Float64, zmax::Float64, prescan::Bool)::_CubeState
	info = (path=path, name=name, promote=promote, isbase=isbase, source=path,
	        zmin=zmin, zmax=zmax, n_layers=n_layers)
	c = _CubeState(info, false, nothing, nothing, Tuple{Float64,Float64}[], nothing)
	get!(() -> Dict{String,_CubeState}(), _CUBES, scene)[name] = c
	prescan && _cube_prescan(c)
	return c
end

# After a cube's first layer is showing: flag its Scene Objects element so its menu offers
# "Cube layers…". The first cube of a window is the one its slider (and Make movie) drives until
# the user points the slider elsewhere.
function _finish_cube_element!(scene::Ptr{Cvoid}, name::String, n_layers::Int)
	ccall(_fn(:gmtvtk_mark_element_cube), Cvoid, (Ptr{Cvoid}, Cstring, Cint), scene, name, Cint(n_layers))
	_active_cube(scene) === nothing && (_CUBE_ACTIVE[scene] = name)
	return
end

# C callback: the "Cube layers…" item on a cube element's Scene Objects menu. Retarget the single
# slider dock to THAT cube (re-pin the axis, reopen/re-point the dock).
# THE LAYER SLIDER FOLLOWS THE ACTIVE LAYERED ELEMENT (cubeSliderFollow, 70_window.cpp): the user turned
# `name` on in Scene Objects (or turned off the one the slider drove), so the open slider now drives it --
# named as the slider's cube (so Make movie's layer source follows too), and the slider set to ITS current
# layer and colour choice, with its own controls (a picture series has no palette). Nothing is re-read:
# the element is already showing that layer, and no cube's state is copied anywhere.
function _on_cube_follow(scene::Ptr{Cvoid}, cname::Cstring)::Cvoid
	try
		name = unsafe_string(cname)
		c = _cube_named(scene, name)
		c === nothing && return
		_CUBE_ACTIVE[scene] = c.info.name
		cur  = c.cur
		k    = cur === nothing ? 1 : Int(cur.layer)
		ug   = cur === nothing ? false : Bool(cur.useglob)
		ccall(_fn(:gmtvtk_cube_dock_retarget_h), Cvoid, (Ptr{Cvoid}, Cstring, Cint, Cint, Cint),
		      scene, c.info.name, Cint(c.info.n_layers), Cint(k), Cint(ug))
		_mark_cube(scene, Cint(k - 1), Cint(ug))
		isimg = _cube_images(scene, c.info) !== nothing
		ccall(_fn(:gmtvtk_cube_dock_images_h), Cvoid, (Ptr{Cvoid}, Cint), scene, Cint(isimg))
		isimg || _cube_dock_saveable!(scene, c.info.path)
		_cube_dock_inram!(scene, c)
		_cube_dock_labels!(scene, c.info.name)
	catch e
		@error "Layer slider: could not follow the active element" exception=(e, catch_backtrace())
	end
	return
end
function _on_cube_slider(scene::Ptr{Cvoid}, cname::Cstring)::Cvoid
	try
		name = unsafe_string(cname)
		_se_dates_open!(scene, name) && return     # a stream's capture dates: read for the view NOW, then the slider
		c = _cube_named(scene, name)
		c === nothing && (@warn "Cube layers: no cube named $name"; return)
		_CUBE_ACTIVE[scene] = c.info.name      # BEFORE the dock fires its first layer at it
		ccall(_fn(:gmtvtk_show_cube_layer_dialog), Cvoid,
			(Ptr{Cvoid}, Cstring, Cint), scene, c.info.name, c.info.n_layers)
		# an image series is not a netCDF cube: its dock offers no "Save as 3-D netCDF"
		isimg = _cube_images(scene, c.info) !== nothing
		ccall(_fn(:gmtvtk_cube_dock_images_h), Cvoid, (Ptr{Cvoid}, Cint), scene, Cint(isimg))
		isimg || _cube_dock_saveable!(scene, c.info.path)
		_cube_dock_inram!(scene, c)
		_cube_dock_labels!(scene, c.info.name)
	catch e
		# The user clicked for it: the failure is put IN FRONT of them (a Google refusal of the capture dates above all)
		_tool_failed(scene, "Layer slider", e)
		ccall(_fn(:gmtvtk_oc_message), Cvoid, (Ptr{Cvoid}, Cstring, Cstring), scene, "Layer slider", sprint(showerror, e))
	end
	return
end

# The dock's "Load all in RAM" button tells the truth about THE CUBE IT DRIVES: "In RAM ✓" for a cube
# that is (an HLS cube, a prescanned one), "Load all in RAM" for one that is not. Pointed at another cube,
# the button kept the previous cube's answer.
# The layer dialog shows the LAYERS' OWN NAMES when they have them: a stream's capture dates, an image series' dates.
function _cube_dock_labels!(scene::Ptr{Cvoid}, name::AbstractString)
	d = get(_SE_DATES, (scene, String(name)), nothing)
	ser = get(_CUBE_IMAGES, (scene, String(name)), nothing)
	noun, labels = d !== nothing ? ("Date", d.labels) : ser !== nothing ? ("Image", ser.labels) : ("", String[])
	ccall(_fn(:gmtvtk_cube_dock_labels_h), Cvoid, (Ptr{Cvoid}, Cstring, Cstring), scene, noun, join(labels, '\n'))
end

_cube_dock_inram!(scene::Ptr{Cvoid}, c::_CubeState) =
	ccall(_fn(:gmtvtk_cube_dock_inram_h), Cvoid, (Ptr{Cvoid}, Cint), scene, Cint(c.ram !== nothing))

# Does a whole cube fit in free RAM? THE test, with the 20% headroom (transient read buffers +
# working set) every RAM-load path uses: the cube dock's "Load all in RAM" button, the prescan's
# keep-in-RAM decision and Aquamoto's own button all ask it here, so they can never end up with
# three slightly different ideas of what fits (SACRED_LAW.md).
_cube_fits_ram(nbytes_layer::Int, n::Int)::Bool =
	Float64(nbytes_layer) * n * 1.2 < Float64(Sys.free_memory())

# Min/max of a numeric array IGNORING NaN (GMT grids carry NaN for nodata). Returns (Inf, -Inf) for
# an all-NaN slice so it contributes nothing to the global range.
function _finite_extrema(A)::Tuple{Float64,Float64}
	lo = Inf; hi = -Inf
	@inbounds for v in A
		f = Float64(v)
		isnan(f) && continue
		f < lo && (lo = f)
		f > hi && (hi = f)
	end
	return lo, hi
end

# Mirone-style prescan of cube `c`: compute every layer's (min, max) once and store it, then set its
# zmin/zmax to the true global range. If the whole cube fits in free RAM it is read once (and KEPT in
# the cube's own `ram`, so later layer switches are instant) and the per-layer extrema are computed IN PARALLEL
# over the in-memory slabs (GMT's gmtread is NOT thread-safe -- a shared libgmt session -- so the disk
# read stays single-threaded; only the pure-Julia array scan is threaded). If it does not fit, fall
# back to a sequential layer-by-layer disk scan (bounded memory, one slice held at a time).
function _cube_prescan(c::_CubeState)
	info = c.info
	n = info.n_layers; n < 1 && return
	mins = fill(Inf, n); maxs = fill(-Inf, n)
	# Read the first slice up front: it decides whether the whole cube fits in free RAM (20% headroom)
	# and doubles as layer 1 of the scan (no re-read).
	g1 = nothing; keepram = false
	try
		g1 = _read_cube_layer(info.path, 1)
		if g1 !== nothing
			keepram = _cube_fits_ram(length(g1.z) * sizeof(eltype(g1.z)), n)
		end
	catch e
		@tool_error "cube prescan: first-layer read failed" exception=(e,)
	end
	# Determinate progress dialog over the n layers -- the read is the slow part (GMT gmtread is serial
	# and NOT thread-safe). If the cube fits RAM, keep every slice so the per-layer extrema (the fast
	# part) can run IN PARALLEL afterwards over the in-memory slabs, and cache the cube for instant
	# layer switching; otherwise scan each slice's extrema inline and drop it (bounded memory).
	ccall(_fn(:gmtvtk_progress_show), Cint, (Cint, Cstring), Cint(n), "Scanning cube layers…")
	try
		slabs = keepram ? Vector{Matrix{Float32}}(undef, n) : nothing
		for k in 1:n
			g = (k == 1 && g1 !== nothing) ? g1 : _read_cube_layer(info.path, k)
			if g !== nothing
				if keepram
					slabs[k] = eltype(g.z) === Float32 ? g.z : Float32.(g.z)
				else
					mins[k], maxs[k] = _finite_extrema(g.z)
				end
			end
			ccall(_fn(:gmtvtk_progress_status), Cvoid, (Cint, Cstring), Cint(k), "Layer $k / $n")
		end
		if keepram && g1 !== nothing
			z3 = cat(slabs...; dims=3)
			C  = _cube_from_slabs(z3, g1)     # carries the layout the slabs were REALLY read in
			c.ram = C
			Threads.@threads for k in 1:n
				mins[k], maxs[k] = _finite_extrema(@view C.z[:, :, k])
			end
		end
	finally
		ccall(_fn(:gmtvtk_progress_close), Cvoid, ())
	end
	c.lmm = collect(zip(mins, maxs))
	gmin = minimum(mins); gmax = maximum(maxs)
	isfinite(gmin) && isfinite(gmax) && gmax > gmin &&
		(c.info = merge(info, (zmin=gmin, zmax=gmax)))
	return
end

# Callback: the slider/spinbox moved to `layer_index` (0-based), or the "global min/max" checkbox
# was toggled (`use_global` != 0). Two very different costs:
#   * checkbox toggle (SAME layer already shown) -> rescale the COLOUR in place via gmtvtk_set_cpt:
#     no disk read, no surface rebuild, one Render. This is what made the checkbox feel instant
#     instead of the old full re-read + geometry rebuild, and it actually moves the colorbar (the
#     old path let gmtvtk_replace_base_grid recompute the colorbar range from the slice's own data,
#     so "global" silently did nothing).
#   * layer change (or first load) -> read that ONE slice off disk, add/replace the surface, cache
#     it, then apply the colour scaling.
# Draw cube layer `G` onto the cube's OWN surface named `name`, in ITS OWN colours `chosen`. The BASE
# cube uses the fast in-place paths (flat shaded image OR gmtvtk_replace_base_grid) and its colours go
# on the base LUT; an EXTRA cube is updated in place too (gmtvtk_replace_extra_grid_h) with `chosen` on
# ITS OWN LUT. Never the base LUT for an extra: `gmtvtk_set_cpt` recolours `s->surfLut`, so a second
# cube's palette / global range used to land on the first cube's surface and colour bar (2026-12-10).
# Extras never use the flat image path (base-only) and are not re-recorded in the session on every step.
function _cube_write_surface!(scene::Ptr{Cvoid}, info, name::String, G::GMTgrid, chosen, zr, flat::Bool, first::Bool, haspal::Bool)
	if info.isbase
		if flat
			_show_cube_layer_image!(scene, G, name, chosen; first=first, source=info.source)
		elseif first
			_add_grid_to_scene(scene, G, name; promote=info.promote, source=info.source, zrange=zr)
		else
			_apply_host_grid!(scene, G, name; zrange=zr)
		end
		_cube_push_cpt(scene, chosen)                 # the BASE's LUT: this cube is the base
	else
		# A layer switch is NEW HEIGHTS ON THE SAME GRID, base or extra alike: in place, like the base's
		# `_apply_host_grid!` above. Removing and re-adding the grid made the removal undo the adopt (the
		# raster the cube had replaced came back on) and the new grid was born hidden (SACRED_LAW.md).
		if first || !_apply_host_extra_grid!(scene, G, name; zrange=zr, nodes=chosen)
			first || ccall(_fn(:gmtvtk_remove_grid_h), Cint, (Ptr{Cvoid}, Cstring), scene, name)
			_add_grid_to_scene(scene, G, name; promote=false, source=info.source, zrange=zr, record=first)
			# born in the default colours: a cube that wears a palette of its own wears it from layer 1
			haspal && _apply_host_extra_grid!(scene, G, name; zrange=zr, nodes=chosen)
		end
	end
	# Pin THIS cube's axes to the WHOLE cube's z-range, so the box + Z labels stay put as the user
	# switches layers (each layer's own min/max differs). Applied HERE, after every layer is mounted,
	# because the pin lives on the axes set the layer owns. One call, base and extra alike, by name.
	ccall(_fn(:gmtvtk_set_cube_axes_zrange), Cvoid, (Ptr{Cvoid}, Cstring, Cdouble, Cdouble),
	      scene, name, info.zmin, info.zmax)
	return
end

# Is `c` the cube the window's layer slider drives (or does the window have no slider cube yet)? Only
# that cube may write the window-wide slider bookkeeping (the Shading dock's "current layer", the
# window title's "layer k/n"): mounting layer 1 of another cube must not relabel what the slider shows.
function _cube_driven(scene::Ptr{Cvoid}, c::_CubeState)::Bool
	a = get(_CUBE_ACTIVE, scene, nothing)
	return a === nothing || a == c.info.name || _active_cube(scene) === nothing
end

# C callback: the slider/spinbox moved to `layer_index` (0-based), or the "global min/max" checkbox was
# toggled, ON THE CUBE THE DOCK NAMES (`cname`: the dock's own target, 70_window.cpp). Nothing here
# guesses which cube is meant.
function _on_load_cube_layer(scene::Ptr{Cvoid}, cname::Cstring, layer_index::Cint, use_global::Cint)::Cvoid
	try
		name = cname == C_NULL ? "" : unsafe_string(cname)
		_cube_show_layer!(scene, name, layer_index, use_global)
	catch e
		@error "Failed to load cube layer" exception=(e, catch_backtrace())
	end
	return
end

# Show layer `layer_index` (0-based) of THE CUBE CALLED `name`, with its own colour choice. Every layer
# switch — the slider, Make movie's `set_layer!`, the first mount of an extra cube — comes here, and
# reads and writes THAT cube's own state only.
function _cube_show_layer!(scene::Ptr{Cvoid}, name::AbstractString, layer_index::Cint, use_global::Cint)::Nothing
	c = _cube_named(scene, name)
	c === nothing && (@warn "Cube layer: this window has no cube named \"$name\""; return nothing)
	info = c.info
	# A series of IMAGES: a layer is a picture, uploaded into the same image (_cube_show_image_layer!).
	_cube_images(scene, info) === nothing || return _cube_show_image_layer!(scene, c, Int(layer_index) + 1, layer_index, use_global)
	# A stream's CAPTURE DATES: a layer is a date the stream switches to (_se_dates_layer!, streamearth.jl).
	haskey(_SE_DATES, (scene, info.name)) && return _se_dates_layer!(scene, c, Int(layer_index) + 1, layer_index)

	layer_i = Int(layer_index) + 1                     # 0-based (C/UI) -> 1-based (Julia)
	layer_name = info.name                             # stable name so the grid updates in place
	cur = c.cur
	# The Shading dock picks the algorithm: flat shaded image (fast) OR a real 3-D surface with a
	# surface look (Cast shadows / Hillshade). Read the selection and render accordingly.
	flat = ccall(_fn(:gmtvtk_cube_flat_mode), Cint, (Ptr{Cvoid},), scene) != 0
	pal  = c.cpt                                       # a palette applied to THIS cube outranks both

	# Same layer already resident -> reuse the cached slice (no re-read) for a colour toggle OR an
	# algorithm switch (flat image <-> surface); only the render path differs.
	if cur !== nothing && cur.layer == layer_i && c.loaded
		chosen = pal !== nothing ? pal : (use_global != 0 ? cur.glob : cur.loc)
		zr     = use_global != 0 ? (info.zmin, info.zmax) : nothing
		_cube_write_surface!(scene, info, layer_name, cur.G, chosen, zr, flat, false, pal !== nothing)
		c.cur = (layer=layer_i, G=cur.G, cmap=cur.cmap, loc=cur.loc, glob=cur.glob, flat=flat,
		         useglob=(use_global != 0))
		if _cube_driven(scene, c)
			_mark_cube(scene, layer_index, use_global)
			_cube_set_title(scene, c, cur.G, layer_i)
		end
		return nothing
	end

	# Fetch the slice: a zero-copy RAM slab ("Load all in RAM") or a lazy one-layer disk read.
	ram = c.ram
	Gk  = ram !== nothing ? _cube_layer_view(ram, layer_i) : _read_cube_layer(info.path, layer_i)
	Gk === nothing && (@tool_error "Failed to read cube layer $layer_i from $(info.path)"; return nothing)
	cmap = _default_cmap(Gk)
	# Precompute BOTH CPTs for this slice (the only makecpt cost, paid once per layer read): its own
	# [zmin,zmax] and the whole cube's global range. Toggling the checkbox then swaps between them.
	loc    = _cpt_nodes(Gk, cmap)
	glob   = _cpt_nodes_range(info.zmin, info.zmax, cmap)
	# A CONSTANT (or all-NaN/fill) slice collapses _cpt_nodes to <2 control points; the flat-image
	# base build then rejects it and the surface never appears. Fall back to the whole-cube range,
	# or a tiny band around the constant value, so a degenerate layer still renders.
	if loc[3] < 2
		lo, _ = _finite_extrema(Gk.z)
		v   = isfinite(lo) ? lo : 0.0                      # constant value (or 0 for an all-NaN slice)
		loc = info.zmax > info.zmin ? glob : _cpt_nodes_range(v - 0.5, v + 0.5, cmap)
	end
	glob[3] < 2 && (glob = loc)
	# The cube's own palette, when it has been given one, is what every layer wears — both the
	# "this layer's range" and the "global min/max" choice then mean the same colours.
	if pal !== nothing
		loc = pal;  glob = pal
	end
	chosen = use_global != 0 ? glob : loc
	first  = !c.loaded
	zr     = use_global != 0 ? (info.zmin, info.zmax) : nothing
	_cube_write_surface!(scene, info, layer_name, Gk, chosen, zr, flat, first, pal !== nothing)
	if first
		c.loaded = true
		# A FILE THAT WAS OPENED IS RECENT, full stop. This used to be gated on `ram === nothing`
		# ("only when the layer came off disk"), so any cube held in memory — every prescanned one,
		# which is EVERY band stack (a .vrt has no z-range in its header, so it is always scanned)
		# — opened without ever reaching File > Recent Files. Whether the bytes are cached is not a
		# property of the file the user opened.
		# A cube held only in memory (`_open_ram_cube!`) has no file: nothing to recall.
		info.isbase && !isempty(info.path) && _record_recent(info.path, Gk)
	end
	# `useglob` records WHICH of the two CPTs this render used -- the dialog's "global min/max"
	# checkbox. It is remembered for the same reason `_AquaState` remembers its display options: a
	# programmatic layer change (movie.jl's `set_layer!`) has to reproduce the look that is on
	# screen, and the checkbox state otherwise exists only inside the C++ dialog.
	c.cur = (layer=layer_i, G=Gk, cmap=cmap, loc=loc, glob=glob, flat=flat, useglob=(use_global != 0))
	# The default palette's name, for THIS cube's Color Bar menu ("" = the base surface). A palette
	# applied to the cube keeps the name it was applied with (the colormap menu / the Color Palettes
	# editor set it then).
	pal === nothing && _set_cpt_name!(scene, info.isbase ? "" : layer_name, -1, cmap)
	if _cube_driven(scene, c)
		_mark_cube(scene, layer_index, use_global)
		_cube_set_title(scene, c, Gk, layer_i)
	end
	return nothing
end

# The window title follows the layer the slider is on. `gmtvtk_set_title_extra_h` is THE title-suffix
# call — the same one Aquamoto's time step uses (`_aqua_set_title_time`), never a second title path.
# The layer's own name is used when the cube carries one (netCDF band names), then its `v` coordinate
# (a depth, a pressure level, a date), and only failing both the bare index.
function _cube_layer_title(c::_CubeState, Gk, k::Int)::String
	info = c.info
	# The WHOLE cube is what carries the per-layer names and the third coordinate; a one-layer read
	# does not (its `v` comes back as a single 0.0). So THIS cube in RAM is asked first, and the slice
	# only as a fallback for the cubes that are never fully read.
	# A band stack's layer names are the bands' own (the VRT's source files, a band Description) and
	# they are known from the probe, before anything is read — so they are asked for first.
	nm = _cube_band_name(get(info, :path, ""), k)
	isempty(nm) && (nm = _cube_layer_label(c.ram, k))
	# The slice can still carry a band NAME, but never a usable `v`: a one-layer read reports 0.0 for
	# it, and a title saying "0.0" for every layer is worse than one saying nothing.
	isempty(nm) && (nm = _cube_layer_label(Gk, 1; names_only=true))
	n = get(info, :n_layers, 0)
	head = n > 0 ? "layer $k/$n" : "layer $k"
	return isempty(nm) ? head : "$head: $nm"
end

# `names[k]` (a netCDF band description) if the cube has one, else its `v[k]` (a depth, a pressure
# level, a date) — whichever this cube actually carries.
function _cube_layer_label(C, k::Int; names_only::Bool=false)::String
	C === nothing && return ""
	try
		ns = C.names
		if (ns isa AbstractVector && length(ns) >= k)
			s = strip(String(ns[k]))
			!isempty(s) && return s
		end
	catch
	end
	names_only && return ""
	try
		v = C.v
		(v isa AbstractVector && length(v) >= k) && return string(v[k])
	catch
	end
	return ""
end

_cube_set_title(scene::Ptr{Cvoid}, c::_CubeState, Gk, k::Int) =
	ccall(_fn(:gmtvtk_set_title_extra_h), Cvoid, (Ptr{Cvoid}, Cstring), scene,
	      _cube_layer_title(c, Gk, k))

# Tell the viewer this window is showing cube layer `layer_index` (0-based) with the given colour-range
# choice, so the Shading dock can re-render THIS layer when the user switches shading algorithm.
_mark_cube(scene::Ptr{Cvoid}, layer_index::Cint, use_global::Cint) =
	ccall(_fn(:gmtvtk_mark_cube), Cvoid, (Ptr{Cvoid}, Cint, Cint), scene, layer_index, use_global)

# Render a cube layer as a fast ILLUMINATED IMAGE (flat quad + hillshade texture) instead of a
# warped 3-D surface (gmtvtk_show_layer_image_h). Keeps the full-res z in the viewer for the
# coordinate readout and keeps the colorbar. `nodes` = (cz, crgb, ncolor) is the CPT to bake with
# (its range drives the colorbar too). On the first layer it also does the Save / Session / CRS
# bookkeeping that `_add_grid_to_scene` would. Returns true on success.
function _show_cube_layer_image!(scene::Ptr{Cvoid}, G::GMTgrid, name::String, nodes;
                                 first::Bool=false, source::String="")
	cz, crgb, ncolor = nodes
	z, nx, ny, zlay = _grid_zbuf(G)   # buffer as it lies + layout code -- NO transposition
	r = G.range
	geog = _isgeographic(G)
	ok = ccall(_fn(:gmtvtk_show_layer_image_h), Cint,
		(Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
		 Ptr{Cdouble}, Ptr{Cdouble}, Cint, Cstring, Cint),
		scene, z, nx, ny, r[1], r[2], r[3], r[4], Cint(geog),
		cz, crgb, Cint(ncolor), name, zlay)
	ok == 0 && (@warn "cube layer image: the viewer rejected the update (window closed?)"; return false)
	if first
		_remember_object!(scene, :grid, name, G)                       # File>Save / Scene Objects "Save…"
		_session_record!(scene, :basegrid, isempty(source) ? :generated : :file, source; name=name)
		crs = crs_from(G; geographic=geog)
		hascrs(crs) && ccall(_fn(:gmtvtk_set_crs), Cvoid, (Ptr{Cvoid}, Cstring, Cstring, Cint),
		                     scene, crs.proj4, crs.wkt, Cint(crs.epsg))   # reveal the Geography menu if referenced
		_register_fig!(QtFigure(scene, G))                             # re-register the promoted launcher as a grid fig
	end
	return true
end

# Push a precomputed CPT (cz, crgb, n) IN PLACE onto the shared colour transfer function the
# surface/tiles/colorbar all share -- one ccall + Render, no geometry touched. gmtvtk_set_cpt also
# retargets the colorbar legend to this CPT's range (the whole point of the global-min/max option).
function _cube_push_cpt(scene::Ptr{Cvoid}, nodes)
	cz, crgb, n = nodes
	n < 2 && return
	ccall(_fn(:gmtvtk_set_cpt), Cvoid, (Ptr{Cvoid}, Ptr{Float64}, Ptr{Float64}, Cint),
	      scene, cz, crgb, Cint(n))
	return
end

# Zero-copy 2-D slice of a whole-cube GMTgrid held in RAM: the k-th slab is contiguous (last
# dimension), so `unsafe_wrap` hands back a real `Matrix{Float32}` that ALIASES the cube's memory
# -- no data copy. The parent cube stays rooted in its `_CubeState.ram`, so the aliased buffer is valid
# for as long as this scene keeps the cube. The z-range is left [0,0] here; `_cpt_nodes` rescans the
# slice for the colour range, and `_apply_host_grid!` only uses the x/y range.
function _cube_layer_view(C::GMTgrid, k::Int)::GMTgrid
	nrows, ncols = size(C.z, 1), size(C.z, 2)
	off = (k - 1) * nrows * ncols + 1
	zk  = unsafe_wrap(Array, pointer(C.z, off), (nrows, ncols))   # aliases cube memory, no copy
	inc2 = length(C.inc) >= 2 ? C.inc[1:2] : copy(C.inc)
	return GMT.GMTgrid(; proj4=C.proj4, wkt=C.wkt, epsg=C.epsg, geog=C.geog,
		range=Float64[C.range[1], C.range[2], C.range[3], C.range[4], 0.0, 0.0],
		inc=inc2, registration=C.registration, nodata=C.nodata,
		x=C.x, y=C.y, z=zk, layout=C.layout, cpt=C.cpt)
end

# "Load all in RAM" button callback, for THE CUBE THE DOCK NAMES. Read the WHOLE cube into memory so
# later layer switches slice it in place (see `_cube_layer_view`) instead of reading each slab off disk.
# Refuses (return 1) if it would not fit in free RAM. Returns: 0 = loaded, 1 = not enough RAM, 2 = error.
function _on_cube_load_all(scene::Ptr{Cvoid}, cname::Cstring)::Cint
	try
		c = _cube_named(scene, cname == C_NULL ? "" : unsafe_string(cname))
		c === nothing && return Cint(2)
		info = c.info
		_cube_images(scene, info) === nothing || return Cint(0)   # an image series lives in memory already
		c.ram === nothing || return Cint(0)                 # already resident

		# Bytes per layer from the currently shown slice (already in hand) or a one-layer probe.
		cur = c.cur
		nbytes_layer = if cur !== nothing && cur.G isa GMTgrid
			length(cur.G.z) * sizeof(eltype(cur.G.z))
		else
			g1 = _read_cube_layer(info.path, 1)
			g1 === nothing && return Cint(2)
			length(g1.z) * sizeof(eltype(g1.z))
		end
		_cube_fits_ram(nbytes_layer, info.n_layers) || return Cint(1)

		C = _read_whole_cube(info.path, info.n_layers)
		(C isa GMTgrid && ndims(C.z) == 3) || return Cint(2)
		c.ram = C
		return Cint(0)
	catch e
		@error "Cube load-all failed" exception=(e, catch_backtrace())
		return Cint(2)
	end
end

# THE palette of a cube. Set from C when one is applied to a cube's grid (Color Palettes, the Scene
# Objects colormap chooser — every road goes through `gmtvtk_set_cpt_grid`), which NAMES the grid it
# recoloured, and used for EVERY layer OF THAT CUBE from then on, in place of the per-layer default
# colormap. A cube is one quantity: its colour scale cannot change under the user because the slider
# moved — and a palette given to one cube is never worn by another.
function _on_cube_cpt(scene::Ptr{Cvoid}, cname::Cstring, cz::Ptr{Float64}, crgb::Ptr{Float64}, n::Cint)::Cvoid
	try
		k = Int(n)
		(k < 2 || cz == C_NULL || crgb == C_NULL) && return
		c = _cube_named(scene, cname == C_NULL ? "" : unsafe_string(cname))
		c === nothing && return
		c.cpt = (copy(unsafe_wrap(Array, cz, k)), copy(unsafe_wrap(Array, crgb, 3k)), k)
	catch e
		@debug "cube palette: could not be remembered" exception=(e,)
	end
	return
end

# THE cube writer: a 3-D GMTgrid to netCDF through GDAL's multidimensional writer, each layer at its own
# coordinate `v` (dates are not evenly spaced). Every cube save goes through it -- the cube dock's "Save as
# 3-D netCDF…" and HLS's own save. NEVER `gmtwrite` for a cube: on a row-major (TRB) cube GMT.jl flips and
# relabels the buffer IN PLACE -- the cube the window is showing -- writes the layers wrong, and writes the
# layer coordinate as an even step, losing the dates (measured 2026-12-09 on an HLS cube kept in memory:
# gmtwrite = cube on screen corrupted, wrong data, dates lost; this = exact data, exact dates, cube untouched).
function _write_cube_nc(path::AbstractString, C::GMTgrid, v::AbstractVector{<:Real} = C.v;
                        dim_name::String = "time", dim_units::String = "")
	length(v) == size(C.z, 3) || error("cube: $(size(C.z, 3)) layers but $(length(v)) layer coordinates")
	GMT.gdalwrite(C, _gmt_safe_path(path; quoted = false), Float64.(v); dim_name, dim_units)
	return nothing
end

# "Save as 3-D netCDF…" button callback: write the WHOLE cube — every layer, in order — as one 3-D
# netCDF. The cube in RAM is used when it is there ("Load all in RAM" already paid for the reads);
# otherwise every layer is read once, through the same `_read_cube_layer` the slider uses.
#
# THE ONE CONDITION: every layer must have the same dimensions. A band stack whose bands differ in
# size is not a cube and cannot become one — `_stack_cube_layers` returns nothing for it, and this
# says so (return 1) instead of writing a file that is wrong.
#   0 = written, 1 = the layers are not all the same size, 2 = failed (the console carries the error)
function _on_cube_save(scene::Ptr{Cvoid}, cname::Cstring, cpath::Cstring)::Cint
	try
		c = _cube_named(scene, cname == C_NULL ? "" : unsafe_string(cname))   # THE CUBE THE DOCK NAMES
		c === nothing && return Cint(2)
		info = c.info
		_cube_images(scene, info) === nothing || return Cint(2)   # an image series is not a netCDF cube
		path = String(unsafe_string(cpath))
		isempty(path) && return Cint(2)
		C = c.ram
		if !(C isa GMTgrid && ndims(C.z) == 3)
			C = _read_whole_cube(info.path, info.n_layers)
			# `nothing` here is either an unreadable layer or layers of different sizes. The size check
			# is the one `_stack_cube_layers` makes; a re-read of layer 1 tells the two apart cheaply.
			(C isa GMTgrid && ndims(C.z) == 3) || return Cint(_read_cube_layer(info.path, 1) === nothing ? 2 : 1)
			c.ram = C                       # it is in memory now: the slider may as well use it
		end
		# THE cube writer (_write_cube_nc), each layer at its real coordinate (a date, a depth): the one
		# the source file's header carries, else the cube's own.
		_write_cube_nc(path, C, _cube_layer_coords(info.path, C, size(C.z, 3)))
		isfile(path) || return Cint(2)
		return Cint(0)
	catch e
		@error "Saving the cube failed" exception=(e, catch_backtrace())
		return Cint(2)
	end
end

# The coordinate of each of a cube's `n` layers (a date, a depth, a level) — what the file route's
# grdinterpolate puts in its first column, so the RAM route gives the SAME series. From the netCDF
# HEADER (GDAL's NETCDF_DIM_<dim>_VALUES, no data read), because a cube stacked layer by layer into RAM
# (`_cube_from_slabs`) carries only 1..n. Falls back to the cube's own `v`, then to 1..n.
function _cube_layer_coords(path::String, C::GMTgrid, n::Int)::Vector{Float64}
	if _cube_is_netcdf(path)
		try
			for l in split(GMT.gdalinfo(_gmt_safe_path(path; quoted = false)), '\n')
				m = match(r"NETCDF_DIM_\w+_VALUES=\{([^}]*)\}", l)
				m === nothing && continue
				v = tryparse.(Float64, split(m.captures[1], ','))
				(length(v) == n && !any(isnothing, v)) && return Float64.(v)
			end
		catch
		end
	end
	(C.v isa AbstractVector && length(C.v) == n) && return Float64.(C.v)
	return collect(1.0:n)
end

# "3D interpolation" on a symbol (its properties menu, 50_scene.cpp): the cube's value at each symbol
# in EVERY layer — GMT's own `grdinterpolate -S x/y`, never an interpolation of ours — shown in the
# X,Y plot tool, one series per symbol, the layer coordinate (a date, a depth, a level) along x.
# `pts` = "x y;x y;…" in the window's data coordinates. The cube is the window's ACTIVE one when the
# symbol is over it, else the first other cube that has data there. The cube in RAM is used when it is
# there. NOTHING IS READ WHOLE for one point: a 3-D netCDF goes to GMT by its file name, and GMT.jl
# limits the read of every layer to a few cells around the point (-R); a band stack (a .vrt, a
# multi-band GeoTIFF) is interpolated by GDAL at the point (GDALRasterInterpolateAtPoint), which reads
# only the blocks under it in each band.
function _cube_point_series(scene::Ptr{Cvoid}, pts::String, symname::String)
	reg = get(_CUBES, scene, nothing)
	(reg === nothing || isempty(reg)) && error("This window holds no 3-D cube.")
	act = get(_CUBE_ACTIVE, scene, "")
	# an image series (true-colour dates) holds pictures, not values: nothing to interpolate
	names = sort!(filter(k -> !haskey(_CUBE_IMAGES, (scene, k)), collect(keys(reg))), by = k -> k == act ? 0 : 1)
	isempty(names) && error("This window holds no 3-D cube of values.")
	xy = NTuple{2,Float64}[]
	for p in split(pts, ';'; keepempty = false)
		v = tryparse.(Float64, split(p))
		(length(v) == 2 && !any(isnothing, v)) && push!(xy, (v[1], v[2]))
	end
	isempty(xy) && error("No symbol location to interpolate at.")
	# Each cube's source, opened once: (kind, object, x/y box). The box says whether the symbol is over
	# it — GMT.jl's grdinterpolate builds an inverted -R for a point outside a file and errors.
	src = Dict{String,Any}()
	cubesrc(nm) = get!(src, nm) do
		info = reg[nm].info
		# THE CUBE IN RAM, WHEN IT IS LOADED: nothing is read. It is NOT handed to GMT.jl's in-memory
		# grdinterpolate — that slices with `slicecube`, which assumes Julia dims (ny, nx), while a cube
		# stacked from row-major layers keeps (nx, ny) (`_cube_from_slabs`), and it dies on a BoundsError.
		# Each layer is taken through `_cube_layer_view`, the one layout-aware slicer (see `ramseries`).
		ram = reg[nm].ram
		(ram isa GMTgrid && ndims(ram.z) == 3) && return (:ram, ram, Float64.(ram.range[1:4]))
		if _cube_is_netcdf(info.path)
			f = _gmt_safe_path(info.path)
			return (:file, f, Float64.(GMT.gmt_grdinfo_C(f)[1:4]))
		end
		ds = GMT.Gdal.read(_is_band_cube(info.path) ? _emp_vsi(info.path) : info.path)
		x0, x1, y0, y1 = GMT.Gdal.gdal_get_limits(ds)[1:4]
		return (:gdal, ds, [x0, x1, y0, y1])
	end
	# RAM cube: per layer, the 8x8 nodes around the point, read through `_zmat` of the layer's view (no
	# copy of the layer), become a tiny grid, and GMT's own `grdtrack` interpolates it at the point —
	# the same interpolator, the same default, as the file route's grdinterpolate.
	function ramseries(C::GMTgrid, path::String, x, y)
		G1 = _cube_layer_view(C, 1)
		nx, ny = _grid_dims(G1)
		dx, dy = Float64(C.inc[1]), Float64(C.inc[2])
		h  = C.registration == 1 ? 0.5 : 0.0
		x1, y1 = C.range[1] + h * dx, C.range[3] + h * dy          # first node, south-west
		i = clamp(floor(Int, (x - x1) / dx) + 1, 1, nx);  j = clamp(floor(Int, (y - y1) / dy) + 1, 1, ny)
		ia, ib = max(1, i - 3), min(nx, i + 4);  ja, jb = max(1, j - 3), min(ny, j + 4)
		xs = [x1 + (k - 1) * dx for k in ia:ib];  ys = [y1 + (k - 1) * dy for k in ja:jb]
		nl = size(C.z, 3)
		v  = Vector{Float64}(undef, nl)
		for k in 1:nl
			Z = _zmat(_cube_layer_view(C, k))                       # z[iy, ix], row 1 = south, a view
			W = Float32[Z[jj, ii] for jj in ja:jb, ii in ia:ib]
			D = GMT.grdtrack(GMT.mat2grid(W; x = xs, y = ys), [x y])
			v[k] = (D isa GMTdataset && size(D.data, 2) >= 3) ? Float64(D.data[1, 3]) : NaN
		end
		return (_cube_layer_coords(path, C, nl), v)
	end
	function series(nm, x, y)
		kind, obj, _ = cubesrc(nm)
		kind === :ram && return ramseries(obj, reg[nm].info.path, x, y)
		if kind === :gdal
			# GDAL's pixel/line from the geotransform (pixel EDGES, line counted from the top). Not
			# GMT.jl's `gdalrasterinterpolate(file, points)`: it places the point half a pixel off.
			gt = GMT.Gdal.getgeotransform(obj)
			r  = GMT.Gdal.gdalrasterinterpolate(obj, [(x - gt[1]) / gt[2] (y - gt[4]) / gt[6]];
			                                    method = GMT.Gdal.GRIORA_Bilinear)
			v = Float64.(vec(r))
			return (collect(1.0:length(v)), v)
		end
		D = GMT.grdinterpolate(obj; S = (x, y))
		D isa Vector && (D = isempty(D) ? nothing : D[1])
		(D isa GMTdataset && size(D.data, 1) > 0 && size(D.data, 2) >= 2) || return nothing
		return (Float64.(D.data[:, 1]), Float64.(D.data[:, end]))
	end
	p = nothing
	nfound = 0
	for (k, (x, y)) in enumerate(xy)
		got = nothing
		for nm in names
			b = cubesrc(nm)[3]
			(b[1] <= x <= b[2] && b[3] <= y <= b[4]) || continue
			zs = series(nm, x, y)
			(zs === nothing || !any(isfinite, zs[2])) && continue   # no data there: try the next cube
			got = (nm, zs[1], zs[2]);  break
		end
		got === nothing && continue
		nm, z, v = got
		lbl = length(xy) == 1 ? "Point" : "Point $(k)"             # a legend is a SHORT text: no coordinates
		if p === nothing
			p = _xyplot(z, v; name = lbl, title = "3D interpolation — $(nm)", xlabel = "Layer", ylabel = nm)
		else
			_xyadd!(p, z, v; name = lbl)
		end
		nfound += 1
	end
	nfound == 0 && error("No cube in this window has data at the symbol location.")
	# THE X,Y WINDOW COMES TO THE FRONT, every time (user order): a new page on a window hidden behind the
	# map, or parked in Scene Objects, would look as if nothing had happened.
	ccall(_fn(:gmtvtk_xyplot_bring_front), Cvoid, (Ptr{Cvoid},), p.h)
	# …and again once the caller's busy notice has closed: closing it hands the focus back to the map.
	let h = p.h
		Timer(_ -> (ccall(_fn(:gmtvtk_xyplot_is_alive), Cint, (Ptr{Cvoid},), h) != 0 &&
		            ccall(_fn(:gmtvtk_xyplot_bring_front), Cvoid, (Ptr{Cvoid},), h)), 0.3)
	end
	return "3D interpolation: $(nfound) series"
end

# Register the cube layer callbacks (lazy registration): the per-layer slider callback, the
# "Load all in RAM" and the "Save as 3-D netCDF" button callbacks.
function _register_cube_callback()
	# Every cube callback NAMES the cube it is about (the dock's own target, or the grid a palette was
	# applied to): one cube's slider, RAM button, save or palette can never act on another cube.
	ccall(_fn(:gmtvtk_set_cube_layer_callback), Cvoid,
		(Ptr{Cvoid},), @cfunction((s,c,a,b)->Base.invokelatest(_on_load_cube_layer,s,c,a,b), Cvoid, (Ptr{Cvoid}, Cstring, Cint, Cint)))
	ccall(_fn(:gmtvtk_set_cube_loadall_callback), Cvoid,
		(Ptr{Cvoid},), @cfunction((s,c)->Base.invokelatest(_on_cube_load_all,s,c), Cint, (Ptr{Cvoid}, Cstring)))
	ccall(_fn(:gmtvtk_set_cube_cpt_callback), Cvoid,
		(Ptr{Cvoid},), @cfunction((s,c,a,b,n)->Base.invokelatest(_on_cube_cpt,s,c,a,b,n), Cvoid,
		                          (Ptr{Cvoid}, Cstring, Ptr{Float64}, Ptr{Float64}, Cint)))
	ccall(_fn(:gmtvtk_set_cube_save_callback), Cvoid,
		(Ptr{Cvoid},), @cfunction((s,c,p)->Base.invokelatest(_on_cube_save,s,c,p), Cint, (Ptr{Cvoid}, Cstring, Cstring)))
	ccall(_fn(:gmtvtk_set_cube_slider_callback), Cvoid,
		(Ptr{Cvoid},), @cfunction((s,c)->Base.invokelatest(_on_cube_slider,s,c), Cvoid, (Ptr{Cvoid}, Cstring)))
	ccall(_fn(:gmtvtk_set_cube_follow_callback), Cvoid,
		(Ptr{Cvoid},), @cfunction((s,c)->Base.invokelatest(_on_cube_follow,s,c), Cvoid, (Ptr{Cvoid}, Cstring)))
end
_drop_into(scene::Ptr{Cvoid}, I::GMTimage, name; promote=false, source="") = _add_image_to_scene(scene, I, name; promote, source)
function _drop_into(scene::Ptr{Cvoid}, D::GMTdataset, name; promote=false, source="")
	promote && return _promote_dataset(scene, D, name)
	Dc = _clip_to_display(scene, D)
	Dc === nothing ? false : _add_dataset_to_scene(scene, Dc, name)
end
function _drop_into(scene::Ptr{Cvoid}, D::Vector{<:GMTdataset}, name; promote=false, source="")
	promote && return _promote_dataset(scene, D, name)
	if _is_feature_set(D)
		Dc = _clip_features_to_display(scene, D)
		return Dc === nothing ? false : _add_features_to_scene(scene, Dc, name)
	end
	Dc = _clip_to_display(scene, D)
	Dc === nothing ? false : _add_dataset_to_scene(scene, Dc, name)
end
_drop_into(scene::Ptr{Cvoid}, x, name; promote=false, source="") = @warn "drop: unsupported data type" type=typeof(x)

# Clip a dropped table to the window's CURRENTLY DISPLAYED raster (grid/image) footprint before
# overlaying it -- "on top of the image" means BOUNDED by it, never sprawling past its edges (e.g. a
# whole-earth station catalog dropped on a regional grid). Falls back to the data UNCLIPPED when the
# window has no real bounds yet (an unbuilt empty launcher -- never reached here anyway since this is
# only called on the promote=false, already-populated-window path). Geographic-ness comes from the
# WINDOW (gmtvtk_get_display_bounds_h's own geog flag, activeGridGeog C++-side) — NOT from the
# dropped table's own proj metadata: a plain ASCII x,y file carries no proj4/wkt of its own, so
# asking the TABLE "are you geographic?" answered false even while dropped onto a geographic image,
# silently skipping GMT's periodic-longitude clip (`f=:g`) for any table crossing the 180°/0°
# meridian. `f=:g` is the SAME convention `_geo_points` (geography.jl) already uses. Returns
# `nothing` (caller adds nothing, same as any other empty-result drop) when nothing survives the clip.
#
# A table in another referencing system than the window's (a lon/lat file dropped on a PT-TM06 LIDAR
# mosaic, a UTM table on a geographic grid) is brought into the window's system FIRST, by THE crossing
# `_dataset_to_window` (crs.jl): clipping lon/lat rows against a frame in metres kept nothing at all.
# `kind` = how the caller will draw the rows (:points/:lines); default, the overlay classifier.
function _clip_to_display(scene::Ptr{Cvoid}, D; kind::Union{Nothing,Symbol}=nothing)
	D = _dataset_to_window(scene, D; kind = kind)
	D === nothing && return nothing
	b = Vector{Cdouble}(undef, 4)
	geog = Ref{Cint}(0)
	ok = ccall(_fn(:gmtvtk_get_display_bounds_h), Cint, (Ptr{Cvoid}, Ptr{Cdouble}, Ptr{Cint}), scene, b, geog)
	ok == 0 && return D
	W, E, S, N = b[1], b[2], b[3], b[4]
	Sel = geog[] != 0 ? GMT.gmtselect(D, R=(W, E, S, N), f=:g) : GMT.gmtselect(D, R=(W, E, S, N))
	return (Sel === nothing || isempty(Sel)) ? nothing : Sel
end

# Promote the bare launcher IN PLACE into a framed map over the dataset's extent, then add the
# vector as an overlay — the imported line / polyline / points / polygon lands in THIS iGMT window,
# never spawns the standalone X,Y plot tool or a second window. Same proven empty-launcher pattern
# basemap.jl / iview_image_obj use: promote a HIDDEN imageOnly scaffold (real framed axes + coord
# readout + flat-2-D view, no Scene Objects row, no colorbar), then hang the real object on top.
function _promote_dataset(scene::Ptr{Cvoid}, D, name)
	# A 3-D POINT CLOUD (a .laz/.las, or any x,y,z swarm) is NOT overlay material: it needs the real
	# point-cloud display -- CPT colouring by z, its own colour bar, Z axis, VE gizmo, LOD interaction,
	# rubber-band selection. That is exactly what `_view_points` builds, so this window is promoted
	# through the SAME C++ builder (gmtvtk_promote_points_h -> buildSceneContent(pointCloud=true) +
	# configurePointCloud), in place, instead of opening a second window (SACRED_LAW.md: one
	# operation, one function; and an empty launcher is always reused, never replaced).
	_promote_point_cloud(scene, D, name) && return true
	_promote_for_vector(scene, D)
	if _is_feature_set(D)
		_add_features_to_scene(scene, D, name)                      # one sub-handle per geometry
	else
		_add_dataset_to_scene(scene, D, name)                      # overlay -> stays in this window
	end
	return true
end

# THE empty-launcher promotion for VECTOR data: frame the window on the data's own padded bbox.
# Every vector that lands in a bare launcher goes through here — a dropped table (_promote_dataset,
# above) and File > Open xy(z)'s imports alike — so the extent is derived ONCE, by one function
# (SACRED_LAW.md). `backdrop` picks only what FILLS that frame: a blank scaffold for a plain drop,
# or the Base Map operation itself cropped to the SAME bbox for an import that wants a map under its
# vectors. Cropping matters: the whole-world frame a global base map brings would collapse a
# regional arrow field into subpixel strokes.
function _promote_for_vector(scene::Ptr{Cvoid}, D; backdrop::Bool=false)
	W, E, S, N = _padded_bbox(_dataset_bbox(D)...)
	d1 = D isa AbstractVector ? D[1] : D
	# "Is this geographic?" for a TABLE has ONE answer in this codebase: its own CRS when it has one,
	# else GMT.guessgeog's range test — `_measure_isgeog` (measure.jl), the same rule the measure menu
	# and the grids use. NOT `_isgeog`/GMT.isgeog: that reads CRS METADATA only, and a plain ASCII x,y
	# file has none, so it answers "cartesian" for a world city list and the map vanishes from under it.
	geog = _measure_isgeog(d1, (try String(d1.proj4) catch; "" end))
	# The 5% pad is measured in the data's own units, so on a whole-world table it walks straight off
	# the ends of the Earth (a global city list pads to about -198..198). A base map cannot be built
	# for a region that does not exist: clamp to the domain, in the longitude convention the data
	# itself uses. Latitude has only one convention.
	if geog
		if (W >= 0.0 && E > 180.0)     # data in 0..360
			W = clamp(W, 0.0, 360.0);      E = clamp(E, 0.0, 360.0)
		else
			W = clamp(W, -180.0, 180.0);   E = clamp(E, -180.0, 180.0)
		end
		S = clamp(S, -90.0, 90.0);         N = clamp(N, -90.0, 90.0)
	end
	# A backdrop only means anything under GEOGRAPHIC data: the Base Map is the Earth, so putting one
	# under a cartesian table (an arrow field over x -2..2) would drop it in the Gulf of Guinea and
	# claim those numbers are degrees. Cartesian data keeps the blank scaffold.
	if (backdrop && geog)
		_on_basemap(scene, "$(W)/$(E)/$(S)/$(N)/0/region")
	else
		_promote_blank_scaffold(scene, W, E, S, N, geog; crsobj=d1)
	end
	return true
end

# Promote THIS window into the 3-D point-cloud viewer over `D`. Returns false (nothing done) when
# `D` is not a point cloud, or when the C side declines because the window already holds data.
# The CPT nodes, point size and pick colour are `_view_points`'s own defaults, read from the same
# helpers, so a dropped cloud and `_view_points(D)` produce the identical display.
function _promote_point_cloud(scene::Ptr{Cvoid}, D, name)::Bool
	_drop_overlay_kind(D) === :points || return false
	d1 = D isa AbstractVector ? D[1] : D
	A  = d1.data
	size(A, 2) >= 3 || return false
	xyz = Vector{Float64}(undef, 3 * size(A, 1))
	@inbounds for i in 1:size(A, 1)
		xyz[3i-2] = Float64(A[i, 1]); xyz[3i-1] = Float64(A[i, 2]); xyz[3i] = Float64(A[i, 3])
	end
	xmn, xmx = extrema(@view A[:, 1]);  ymn, ymx = extrema(@view A[:, 2])
	zmn, zmx = extrema(@view A[:, 3])
	geog = _isgeog(d1) == 1
	cz, crgb, ncolor = _cpt_nodes_range(Float64(zmn), Float64(zmx), :turbo)
	pr, pg, pb = _ovl_color((0.83, 0.83, 0.83), :points)
	ok = ccall(_fn(:gmtvtk_promote_points_h), Cint,
	           (Ptr{Cvoid}, Ptr{Cdouble}, Cint, Ptr{Cdouble}, Ptr{Cdouble}, Cint,
	            Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble,
	            Cdouble, Cdouble, Cdouble, Cstring),
	           scene, xyz, Cint(size(A, 1)), cz, crgb, Cint(ncolor),
	           Float64(xmn), Float64(xmx), Float64(ymn), Float64(ymx), Cint(geog), 4.0,
	           pr, pg, pb, String(name === nothing ? "" : name))
	ok == 0 && return false
	_apply_crs!(scene, crs_from(d1; geographic=geog))
	return true
end

# THE golden rule for ANY vector-only import (line/points/polygon, no grid/image of its own)
# reaching an EMPTY launcher: give it a background before adding data with nothing to frame it
# against, geographic or not — a blank scaffold framed to (W,E,S,N) [+5% pad, caller's job], a
# HIDDEN imageOnly surface (real axes + coord readout + flat-2-D view, no Scene Objects row, no
# colorbar). Non-geographic data gets the exact SAME scaffold (gmtvtk_promote_surface_h with
# geog=0 -- a plain Cartesian frame), never a separate "Background region" call; that dialog is
# just this same primitive's manual menu front-end. `crsobj` (any GMT object, or `nothing`) is
# read for a real proj4/wkt/epsg via `crs_from`; passing `nothing` still resolves to WGS84 when
# `geog` is true (crs_from's own plain-lon/lat fallback). ONE function -- `_promote_dataset`
# (single-dataset drop) and any multi-file importer (e.g. mgd77tracks.jl, cruise tracks) that
# needs to frame a COMBINED bbox before adding several separately-named overlays both call this,
# never re-derive the gmtvtk_promote_surface_h/_hide_surface/_set_crs sequence themselves
# (SACRED_LAW.md).
function _promote_blank_scaffold(scene::Ptr{Cvoid}, W::Float64, E::Float64, S::Float64, N::Float64, geog::Bool; crsobj=nothing)
	zblank = zeros(Float32, 2, 2)
	ccall(_fn(:gmtvtk_promote_surface_h), Cint,
	      (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
	       Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{Cuchar}, Cint, Cint, Cint, Cint, Cstring, Cint),
	      scene, zblank, Cint(2), Cint(2), W, E, S, N, Cint(geog ? 1 : 0),
	      C_NULL, C_NULL, Cint(0), C_NULL, Cint(0), Cint(0), Cint(0), Cint(1), "", Cint(0))
	ccall(_fn(:gmtvtk_hide_surface), Cvoid, (Ptr{Cvoid},), scene)   # scaffold plane only
	if geog
		crs = crs_from(crsobj; geographic=true)
		hascrs(crs) && ccall(_fn(:gmtvtk_set_crs), Cvoid, (Ptr{Cvoid}, Cstring, Cstring, Cint),
		                     scene, crs.proj4, crs.wkt, Cint(crs.epsg))   # reveals Geography menu
	end
	return
end

# (W, E, S, N) extent + 5% pad (1.0 for a degenerate axis) -- the shared padding convention every
# empty-launcher promote uses (`_promote_dataset` and any multi-file caller of
# `_promote_blank_scaffold` alike).
function _padded_bbox(W::Float64, E::Float64, S::Float64, N::Float64)
	dx = E - W; dy = N - S
	px = dx == 0 ? 1.0 : 0.05dx; py = dy == 0 ? 1.0 : 0.05dy
	return W - px, E + px, S - py, N + py
end

# (W, E, S, N) extent of a GMTdataset (single or multi-segment) from its x/y columns.
function _dataset_bbox(D)
	segs = (D isa GMTdataset || D isa AbstractMatrix) ? (D,) : collect(D)
	W = Inf; E = -Inf; S = Inf; N = -Inf
	for seg in segs
		m = seg isa GMTdataset ? seg.data : seg
		x = @view m[:, 1]; y = @view m[:, 2]
		W = min(W, minimum(x)); E = max(E, maximum(x))
		S = min(S, minimum(y)); N = max(N, maximum(y))
	end
	return Float64(W), Float64(E), Float64(S), Float64(N)
end

# THE file reader. GRIDS ARE READ IN "TRB" — row-major, north first — which is the layout the viewer
# consumes with no transposition at all (see `_grid_zbuf` below and GridLay, 10_geometry.cpp), and
# the layout everything GDAL-produced already arrives in, so a projected/warped grid needs no
# conversion either.
#
# GRIDS ONLY. `layout=` is honoured by GMT.jl for images too (gmtreadwrite.jl's -Ti branch), and there
# it changes the INTERLEAVE as well: the same .tif comes back "BRPa" (pixel-interleaved) from the
# normal reader and "TRBa" (band-planar) when TRB is forced. drape.jl's texture packing — `_north_first`
# and the de-interleave — is written around what the normal reader hands over, quirks and all, so an
# image must keep coming from that reader. The layout law is about grids; images are not part of it.
# `guess_T_from_ext` is GMT's own type probe (extension, plus a header-only gdalinfo for an ambiguous
# .tif/.jp2) — no data is read to decide. A "file?var" subdataset spec is a grid to it, which is what
# the cube / Aquamoto readers need.
function _gmtread_trb(spec::AbstractString)
	s = String(spec)
	isgrid = try strip(GMT.guess_T_from_ext(s)) == "-Tg" catch; false end
	isgrid || return _gmtread(s)
	o = _gmtread(s; layout = "TRB")
	# The probe goes by extension: a netCDF that actually holds an IMAGE would land here anyway. Put it
	# back on the normal reader rather than leaving it wearing a layout its packing does not expect.
	return o isa GMTimage ? _gmtread(s) : _heal_trb!(o)    # _heal_trb! on a TR grid = record it as TR
end

# A FILE NAME GMT CAN OPEN. GMT.jl hands a file name to GMT inside a COMMAND STRING ("read <file> -Tg"),
# which GMT splits on spaces, and GMT's C side opens files through the ANSI code page. So a full file
# name with a SPACE ("C:\v\a b\grelha.grd") or with ANY non-ASCII character (ç, ã, é, ...) fails to open
# or to write. THE one remedy, for every GMT door of this package (`_gmtread`, `_gmtwrite`,
# `_gmt_quote_path`, every `grdinfo` of a path):
#   1. a name that is plain ASCII with no space goes through untouched;
#   2. else, on Windows, the file's 8.3 SHORT name (GetShortPathNameW: ASCII, no spaces) — fixes both the
#      space and the ç, and is also what GMT.jl's own direct opens inside gmtread need. A file about to
#      be WRITTEN does not exist yet, so its DIRECTORY is shortened and its own name kept;
#   3. else (no short name on that volume) the name DOUBLE-QUOTED, which GMT_Create_Options keeps whole
#      across the split. That fixes a space; nothing on our side can fix a non-ASCII name there.
# Suffixes ride along: "<file>?var[k]", "<file>=sf" are not files, so they take branch 2's directory route.
_gmt_path_ok(s::AbstractString) = all(c -> isascii(c) && c != ' ', s)

function _win_short_path(p::String)::String
	w = push!(transcode(UInt16, p), 0x0000)
	n = ccall((:GetShortPathNameW, "kernel32"), stdcall, UInt32, (Ptr{UInt16}, Ptr{UInt16}, UInt32), w, C_NULL, 0)
	n == 0 && return ""
	buf = Vector{UInt16}(undef, n)
	m = ccall((:GetShortPathNameW, "kernel32"), stdcall, UInt32, (Ptr{UInt16}, Ptr{UInt16}, UInt32), w, buf, n)
	(m == 0 || m >= n) && return ""
	return transcode(String, buf[1:m])
end

# `quoted = false` for a name that travels as its OWN argv word (never split, so quotes would stay in it):
# branches 1 and 2 only, the name as it is when neither applies.
function _gmt_safe_path(path::AbstractString; quoted::Bool = true)::String
	s = String(path)
	(isempty(s) || _gmt_path_ok(s) || s[1] == '"') && return s
	if Sys.iswindows() && !startswith(s, "http") && !startswith(s, "/vsi")
		if ispath(s)
			sh = _win_short_path(s)
			_gmt_path_ok(sh) && return sh
		end
		d, b = dirname(s), basename(s)
		if !isempty(d) && _gmt_path_ok(b) && isdir(d)
			sd = _win_short_path(d)
			_gmt_path_ok(sd) && return joinpath(sd, b)
		end
	end
	return quoted ? '"' * s * '"' : s
end
_gmt_safe_path(x; quoted::Bool = true) = x                 # an in-memory object (GMTgrid, ...) is not a name: as it is

# THE file read of iGMT: GMT.gmtread on `_gmt_safe_path(path)`. When that had to fall back to quotes,
# GMT.jl can no longer guess the type off the name's extension (it would see the closing quote), so the
# type is stated for it; types GMT.jl opens itself, not through a command string (OGR, .obj, .las,
# Geosoft), keep the plain name.
const _GMTREAD_TYPE_KEYS = (:grd, :grid, :img, :image, :data, :dataset, :table, :cpt, :cmap, :ps, :ogr)
_gmtread(path::AbstractString; kw...) = _header_crs!(_gmtread_path(path; kw...))

# A GMT table may carry its CRS only as a segment header, `> "+proj=…"` (what iGMT's own table save
# writes): GMT keeps that as text, so it is made the CRS of every segment that has none.
function _header_crs!(o)
	Ds = o isa GMTdataset ? [o] : o isa AbstractVector{<:GMTdataset} ? o : return o
	k = findfirst(d -> occursin("+proj=", d.header), Ds)
	k === nothing && return o
	p = String(strip(match(r"\+proj=[^\"]*", Ds[k].header).match))
	for d in Ds
		(isempty(d.proj4) && isempty(d.wkt)) && (d.proj4 = p)
	end
	return o
end

function _gmtread_path(path::AbstractString; kw...)
	s = _gmt_safe_path(path)
	(isempty(s) || s[1] != '"') && return GMT.gmtread(s; kw...)
	any(k -> haskey(kw, k), _GMTREAD_TYPE_KEYS) && return GMT.gmtread(s; kw...)
	T = try strip(GMT.guess_T_from_ext(String(path))) catch; "" end
	T == "-Tg" && return GMT.gmtread(s; grd = true, kw...)
	T == "-Ti" && return GMT.gmtread(s; img = true, kw...)
	T == "-Td" && return GMT.gmtread(s; data = true, kw...)
	T == "-Tc" && return GMT.gmtread(s; cpt = true, kw...)
	return GMT.gmtread(String(path); kw...)
end
_gmtread(x; kw...) = GMT.gmtread(x; kw...)

# NO TRANSPOSITIONS. A grid is handed to the viewer EXACTLY as it lies in memory, together with the
# code that says how to read it — never permutedims'd, never reversed, never copied into a second
# matrix. Grids are READ in "TRB" (`gmtread(..., layout="TRB")`, `_gridread`) and that is also what
# everything GDAL-produced (gdalwarp/gdaltranslate/gdaldem) already gives; GMT's own modules return
# "BCB". Both go straight through.
#
# `_grid_layout_code` is the 2-bit code the C side's GridLay (10_geometry.cpp) resolves — the same
# meaning as the GMT layout string's first two characters:
#   bit 0 — set: ROW-major ('?R?'), clear: COLUMN-major ('?C?')
#   bit 1 — set: row 0 = NORTH ('T??'), clear: row 0 = SOUTH ('B??')
# so "BCB" -> 0, "TRB" -> 3. An absent/short layout means GMT's own "BCB".
function _grid_layout_code(G::GMTgrid)::Cint
	_heal_trb!(G)
	lay = G.layout
	length(lay) < 2 && return Cint(0)
	return Cint((lay[2] == 'R' ? 1 : 0) | (lay[1] == 'T' ? 2 : 0))
end

# GUARD AGAINST A GMT.jl THAT RELABELS / MODIFIES ITS INPUT GRIDS (GMT/TRB_GRID_INIT_FLIP.md).
# GMT.jl's grid_init (gmt_main.jl, before the fix) renames every TR grid handed to ANY GMT module to
# "BR…" while its memory stays north-first — so one Info (grdinfo) click on a window grid made the next
# NSWING run come out upside down — and gmtwrite flips a TR grid's memory in place. The installer ships
# a fixed GMT.jl; a dev/registered GMT.jl may not have it yet.
#
# THE GUARD ACTS ONLY WHEN THE LOADED GMT.jl ACTUALLY DOES IT. `_gmtjl_tr_unsafe()` asks once, on the
# main thread, by running the two offending calls on a 3x2 TRB grid, and caches the answer. A fixed
# GMT.jl answers false and then nothing below ever runs: a fixed GMT.jl can carry a GENUINE "BR" grid,
# and "healing" that would be this bug put back. Never replace the probe with a version check.
const _GMTJL_TR_UNSAFE = Ref{Int8}(-1)        # -1 not asked yet, 0 GMT.jl leaves TR grids alone, 1 it does not

function _gmtjl_tr_unsafe()::Bool
	v = _GMTJL_TR_UNSAFE[]
	v >= 0 && return v == 1
	# NEVER IN THE INSTALLER VERSION (user's order): an iGMT Windows install ships the fixed GMT.jl, so
	# the guard is off there before anything runs -- no probe, no relabel, no write copy. The install is
	# recognised by the same marker Help > Update GMT.jl goes by (selfupdate.jl, `_GMTJL_MARKER`).
	if isfile(joinpath(first(DEPOT_PATH), _GMTJL_MARKER))
		_GMTJL_TR_UNSAFE[] = 0
		return false
	end
	# GMT is not to be called off the main thread (one session). Unknown there: guard on, which is safe
	# with an unfixed GMT.jl and harmless with a fixed one until the main thread asks.
	Threads.threadid() == 1 || return true
	bad = try
		G = GMT.mat2grid(Float32[1 2 3; 4 5 6], x = [0.0, 1, 2], y = [0.0, 1])
		H = deepcopy(G)                           # the same grid in TRB: rows north-first, x fastest
		H.z = reshape(Float32[4, 5, 6, 1, 2, 3], 2, 3);  H.layout = "TRB";  z0 = copy(H.z)
		GMT.grdinfo(H)
		renamed = H.layout != "TRB"
		H.layout = "TRB"
		f = tempname() * ".nc"
		GMT.gmtwrite(f, H)
		rm(f; force = true)
		renamed || H.layout != "TRB" || H.z != z0
	catch
		true                                       # could not tell: protect
	end
	_GMTJL_TR_UNSAFE[] = bad ? 1 : 0
	return bad
end

# Undo GMT.jl's rename — and ONLY GMT.jl's. A "BR…" label is NOT proof of a rename: iGMT holds genuine
# BR grids too (RemoteS flips a sensor grid's N/S by relabelling TRB -> BRB, never by reversing the
# buffer). So a grid is put back to TR only when iGMT ITSELF last saw it as TR, on the very same buffer:
# `_TR_SEEN` records that, at THE TRB reader (`_gmtread_trb`) and at every pass through here (the
# layout resolver, the viewer handover). A grid relabelled on purpose is never in it, or no longer has
# the buffer it was recorded with. RULE for future code: relabelling a grid iGMT already read/showed as
# TR, on the same buffer, must `delete!(_TR_SEEN, G)` first.
const _TR_SEEN = WeakKeyDict{GMTgrid,UInt}()   # grid -> data pointer it had when iGMT knew it was TR

function _heal_trb!(G::GMTgrid)
	lay = G.layout
	length(lay) >= 2 && lay[2] == 'R' || return G
	_gmtjl_tr_unsafe() || return G
	p = UInt(pointer(G.z))
	if lay[1] == 'T'
		_TR_SEEN[G] = p
	elseif lay[1] == 'B' && get(_TR_SEEN, G, UInt(0)) == p
		G.layout = "TR" * lay[3:end]
	end
	return G
end
_heal_trb!(x) = x

# THE grid write of iGMT: GMT.gmtwrite, but while the loaded GMT.jl would flip/relabel a row-major grid
# it is given (`_gmtjl_tr_unsafe`), it gets a COPY in TR order instead: a TR grid as it is, a genuine BR
# grid with its rows put north-first (that GMT.jl reads every row-major buffer as TR, so it would write
# a BR grid upside down). Everything else goes straight through.
function _gmtwrite(path::AbstractString, obj; kw...)
	if obj isa GMTgrid && _gmtjl_tr_unsafe()
		_heal_trb!(obj)
		lay = obj.layout
		if length(lay) >= 2 && lay[2] == 'R' && ndims(obj.z) == 2
			H = deepcopy(obj)
			if lay[1] == 'B'                       # rows south-first -> north-first
				nx, ny = _grid_dims(obj)
				H.z = reshape(vec(reverse(reshape(vec(obj.z), nx, ny), dims = 2)), size(obj.z))
				H.layout = "TR" * lay[3:end]
			end
			obj = H
		end
	end
	return GMT.gmtwrite(_gmt_safe_path(path), obj; kw...)
end

# THE viewer boundary for a grid's z: the buffer as it lies + its dims + its layout code.
# `nx`/`ny` come from the COORDINATE VECTORS, not from `size(z)`: a row-major grid keeps GMT.jl's
# (ny,nx) Julia dims while its memory runs x-fastest, so `size` describes it only by accident (it is
# right only for a square grid). Column-major grids keep using `size(z)`, which is exact for them.
function _grid_zbuf(G::GMTgrid)
	z = eltype(G.z) === Float32 ? G.z : Float32.(G.z)   # no copy when it is already Float32
	_zoffer!(z)                                         # the viewer may keep THIS buffer (no copy): see _ZPINS
	nx, ny = _grid_dims(G)
	code = _grid_layout_code(G)
	# SAFETY NET, and the only place a grid is ever re-ordered. A viewer library that predates the
	# layout code (ABI generation 1) has no argument to be told what it is being handed: it assumes
	# column-major, so a row-major buffer comes out sheared into vertical stripes with no error
	# anywhere. When such a library is what loaded, hand it the layout it can actually read.
	# Generation 2+ (the normal case) takes the buffer as it lies and this branch never runs.
	if code != 0 && _lib_abi() != 0 && _lib_abi() < 2
		zc = Matrix{Float32}(_zmat(G))
		return zc, Cint(size(zc, 2)), Cint(size(zc, 1)), Cint(0)
	end
	return z, Cint(nx), Cint(ny), code
end

# ONE COPY OF A GRID, NOT TWO. The viewer keeps the very buffer `_grid_zbuf` hands it and reads it in
# place, in the layout it has (C++ GridZ, 10_geometry.cpp) -- it used to copy every grid into a vector
# of its own, so each grid cost twice its size (user's order, 2026-11-13). For that, Julia must keep the
# array alive as long as C++ holds it:
#   * `_grid_zbuf` OFFERS the buffer (a WEAK reference keyed by its data pointer -- an offer the viewer
#     never takes costs nothing and keeps nothing alive);
#   * while the ccall that hands it over runs (the array is rooted by the ccall), C++ asks
#     `_on_grid_pin(ptr)`; the offer becomes a PIN (a strong reference under a fresh id) and the id is
#     C++'s to hold. A pointer nobody offered answers 0, and C++ keeps a copy of its own as before;
#   * C++ calls `_on_grid_unpin(id)` when the last handle holding that buffer goes (layer removed,
#     window closed, z replaced). A buffer under several pins is held until the last one goes.
const _ZOFFER   = Dict{UInt,WeakRef}()            # data pointer -> offered array (weak)
const _ZPINS    = Dict{UInt64,Tuple{UInt,Any}}()   # pin id -> (data pointer, array)  (strong)
const _ZBYPTR   = Dict{UInt,Any}()                 # data pointer -> array, while any pin holds it
const _ZPIN_SEQ = Ref{UInt64}(0)

function _zoffer!(z::Array{<:Union{Float32,UInt8,UInt16,Bool}})
	length(_ZOFFER) > 64 && filter!(kv -> kv.second.value !== nothing, _ZOFFER)   # drop dead offers
	_ZOFFER[UInt(pointer(z))] = WeakRef(z)
	return z
end
_zoffer!(z) = z          # not a dense array of a type the viewer reads: nothing to lend, it copies

function _on_grid_pin(ptr::Ptr{Cvoid})::UInt64
	p = UInt(ptr)
	a = get(_ZBYPTR, p, nothing)                   # already pinned (a second handle on the same buffer)
	if a === nothing
		w = get(_ZOFFER, p, nothing)
		a = w === nothing ? nothing : w.value
		a === nothing && return UInt64(0)          # not ours to lend: the viewer copies it
	end
	id = (_ZPIN_SEQ[] += 1)
	_ZPINS[id] = (p, a)
	_ZBYPTR[p] = a
	return id
end

function _on_grid_unpin(id::UInt64)::Cvoid
	t = pop!(_ZPINS, id, nothing)
	t === nothing && return
	p = t[1]
	any(v -> v[1] == p, values(_ZPINS)) || delete!(_ZBYPTR, p)
	return
end

# Registered at library load (libgmtvtk.jl `_load_library`), before any grid can be handed over.
function _register_grid_pin(sym::Function = _fn)
	pin   = @cfunction(p -> Base.invokelatest(_on_grid_pin, p)::UInt64, UInt64, (Ptr{Cvoid},))
	unpin = @cfunction(i -> (Base.invokelatest(_on_grid_unpin, i); nothing), Cvoid, (UInt64,))
	ccall(sym(:gmtvtk_set_grid_pin_callbacks), Cvoid, (Ptr{Cvoid}, Ptr{Cvoid}), pin, unpin)
	return
end

# A grid's z as a Julia (ny, nx) matrix, row 1 = SOUTH — for Julia-side maths that indexes z[iy,ix].
# For a row-major grid this is a LAZY VIEW (reshape + PermutedDimsArray + a reversed row index): index
# arithmetic only, no matrix copy, same law as above.
function _zmat(G::GMTgrid)
	code = _grid_layout_code(G)
	code == 0 && return G.z                    # "BCB" already IS (ny,nx) south-first
	nx, ny = _grid_dims(G)
	M = (code & 1) != 0 ? PermutedDimsArray(reshape(vec(G.z), nx, ny), (2, 1)) :
	                      reshape(vec(G.z), ny, nx)
	return (code & 2) != 0 ? view(M, ny:-1:1, :) : view(M, :, :)
end

# A grid's z laid out the way ANOTHER grid's is, so the two can be combined ELEMENT-WISE. Returns
# `G.z` itself when they already agree — the normal case, since everything read through
# `_gmtread_trb` lies the same way. When they genuinely do not (a disk grid read "TRB" against a
# window grid a GMT module produced in "BCB"), broadcasting the raw buffers would pair up points
# that are not the same point, so this is where the odd one out is re-ordered — the ONE such place
# on the Julia side, and never on a path where both operands already agree. The result carries
# GMT.jl's usual (ny,nx) dims over `ref`'s OWN memory order, so a grid built from it inherits
# `ref.layout` truthfully.
function _z_as(G::GMTgrid, ref::GMTgrid)
	code = _grid_layout_code(ref)
	_grid_layout_code(G) == code && return G.z
	nx, ny = _grid_dims(ref)
	(nx, ny) == _grid_dims(G) || error("grids of different sizes cannot be combined element-wise")
	src = _zmat(G)                             # (ny,nx) south-first view of G, whatever it is
	d = Vector{eltype(G.z)}(undef, nx * ny)
	rowmaj, north = (code & 1) != 0, (code & 2) != 0
	@inbounds for iy = 1:ny
		j = north ? ny + 1 - iy : iy           # the row index `ref` itself would store this row at
		for ix = 1:nx
			d[rowmaj ? (j - 1) * nx + ix : (ix - 1) * ny + j] = src[iy, ix]
		end
	end
	return reshape(d, ny, nx)
end

# (nx, ny) for a grid: GMT.jl's own `getsize`, which reads the width and height off the coordinate
# vectors minus the registration, whatever the memory layout. Shared by `_grid_zbuf` and `_zmat` so
# the two can never disagree. This used to count `length(x) × length(y)` itself, which forgot that a
# pixel-registered grid carries nx+1 cell edges, then fell back to `size(z)` read as (ny, nx) — but a
# row-major grid from gd2gmt (a DGT LIDAR mosaic) is (nx, ny) there, so nx and ny came out SWAPPED
# and every row was drawn at the wrong length: the whole grid sheared into diagonal streaks.
function _grid_dims(G::GMTgrid)
	nx, ny = GMT.getsize(G)
	nx * ny == length(G.z) ||
		error("grid dims $(nx)x$(ny) do not match its z buffer ($(length(G.z)) elements, layout $(G.layout))")
	return (nx, ny)
end

# Add a dropped grid as a CPT-coloured surface in the window. On the empty launcher `promote`
# reconfigures THAT window in place (gmtvtk_promote_surface_h); otherwise it is added as an extra.
#
# `drape` (a GMTimage over the grid's box) is painted ON this grid's own surface, through the image
# arguments `gmtvtk_add_surface_h` has always had. `nothing` = the call it always was.
#
# `classes` (a function class::Int -> (r,g,b) in 0..1) says the grid holds CLASSES, not a quantity
# (basin numbers, LDD codes): one flat colour per class (`_class_nodes`, step nodes instead of a ramp)
# and the layer drawn as classes (gmtvtk_set_grid_categorical_h: each node its own square, no light).
# `nothing` = a plain grid, the call it always was.
function _add_grid_to_scene(scene::Ptr{Cvoid}, G::GMTgrid, name; cmap=:auto, color=nothing, promote=false, source="", record=true, zrange=nothing, geographic=nothing, drape::Union{Nothing,GMTimage}=nothing, classes::Union{Nothing,Function}=nothing)
	# A cube must never reach here (the cube-detection probe in _on_drop is supposed to intercept it
	# first); fail loudly if it ever does, instead of silently rendering wrong/truncated data.
	ndims(G.z) == 3 && error("_add_grid_to_scene got a 3-D cube grid ($(size(G.z))) -- cube detection missed it upstream")
	cmap === :auto && (cmap = _default_cmap(G))   # geo only for topo/bathymetry grids, else turbo
	z, nx, ny, zlay = _grid_zbuf(G)   # buffer as it lies + its layout code -- NO transposition
	r = G.range
	# `color` (r,g,b in 0..1) forces a SOLID-colour 2-node CPT (used by the flat zero nested grids, whose
	# all-equal z would otherwise collapse _cpt_nodes to the viewer's blue ramp). `zrange` (zmn,zmx)
	# overrides the CPT's own autoscale (used by the cube layer slider's "global min/max" checkbox
	# to scale every slice off the whole cube's range instead of each slice's own narrower one).
	cz, crgb, ncolor = classes !== nothing ? _class_nodes(G, classes) :
		color !== nothing ? ([-1.0, 1.0], Float64[color[1], color[2], color[3], color[1], color[2], color[3]], 2) :
		zrange !== nothing ? _cpt_nodes_range(zrange[1], zrange[2], cmap) : _cpt_nodes(G, cmap)
	# guessgeog (not isgeog): a plain lon/lat grid with no embedded proj still reads geographic via
	# the [-180 360 -90 90] range heuristic, so the Geography menu can be activated (see _apply_crs! below).
	# `geographic` OVERRIDES that guess, and must be passed whenever the caller KNOWS the answer: a
	# gravmag3d anomaly computed with the dialog's "Geographic" unchecked has x,y in METRES, but a body
	# defined over a small coordinate span still falls inside guessgeog's lon/lat window, so the guess
	# would label the axes "lon"/"lat". A known truth always beats a heuristic.
	geog = geographic === nothing ? _isgeographic(G) : geographic::Bool
	fn = promote ? :gmtvtk_promote_surface_h : :gmtvtk_add_surface_h
	# The drape texture: row 0 = south, west->east (`_drape_buf`, THE packer). Passed as the array so
	# ccall roots it for the duration of the call.
	dbuf, dw, dh, db = drape === nothing ? (UInt8[], 0, 0, 0) : _drape_buf(drape)
	ok = promote ?
		ccall(_fn(fn), Cint,
		  (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
		   Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{Cuchar}, Cint, Cint, Cint, Cint, Cstring, Cint),
		  scene, z, nx, ny, r[1], r[2], r[3], r[4], Cint(geog),
		  cz, crgb, Cint(ncolor), dbuf, Cint(dw), Cint(dh), Cint(db), Cint(0), String(name), zlay) :
		ccall(_fn(fn), Cint,
		  (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
		   Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{Cuchar}, Cint, Cint, Cint, Cint, Cstring, Cint),
		  scene, z, nx, ny, r[1], r[2], r[3], r[4], Cint(geog),
		  cz, crgb, Cint(ncolor), dbuf, Cint(dw), Cint(dh), Cint(db), Cint(0), String(name), zlay)
	ok == 0 && @warn "drop: window is closed; grid not added"
	(ok != 0 && classes !== nothing) &&
		ccall(_fn(:gmtvtk_set_grid_categorical_h), Cint, (Ptr{Cvoid}, Cstring), scene, String(name))
	ok != 0 && _remember_object!(scene, :grid, name, G)   # Scene Objects "Save…" / File>Save can write it
	# The palette's NAME, for the Color Bar menu. Class colours and a solid colour are not a named CPT.
	ok != 0 && _set_cpt_name!(scene, promote ? "" : String(name), -1,
	                          (classes !== nothing || color !== nothing) ? "" : cmap)
	# Save Session: known file path -> store a file ref (:file); no path -> serialize the grid (:generated).
	# `record=false` suppresses this when a higher-level tool logs its own (menu) recipe (e.g. basemap).
	# The colormap NAME rides in the params: the C side keeps only resolved LUT nodes, so this is the
	# one record of which CPT the layer wears (needed by the GMT.jl script export's `cmap=`).
	(ok != 0 && record) && _session_record!(scene, promote ? :basegrid : :dropgrid,
	                            isempty(source) ? :generated : :file, source; name=String(name),
	                            params=Dict{String,Any}("cmap" => _cmap_tag(cmap)))
	# Store the CRS + reveal the Geography menu if referenced (incl. guessed lon/lat -> WGS84).
	if ok != 0
		crs = crs_from(G; geographic=geog)
		hascrs(crs) && ccall(_fn(:gmtvtk_set_crs), Cvoid, (Ptr{Cvoid}, Cstring, Cstring, Cint),
		                     scene, crs.proj4, crs.wkt, Cint(crs.epsg))
	end
	# A promoted launcher reuses the SAME handle but its _FIGREG entry is still the QtEmpty launcher.
	# Re-register it as a grid figure so `fig` (console / colorbar _recolor) carries the grid + works.
	promote && ok != 0 && _register_fig!(QtFigure(scene, G))
	# The same quantity as the window's own grid — both name the same real z unit — stands on its
	# vertical scale (ExtraObj::zShareBase). Grids that name no unit ("z", "") never do this by
	# themselves: the grid menu's "Same vertical scale as …" is where the user says so.
	if ok != 0 && !promote
		base = _find_object(scene, :grid, "")
		u(g) = lowercase(strip(replace(String(g.z_unit), '\0' => "")))
		if base isa GMTgrid && base !== G && !(u(G) in ("", "z")) && u(G) == u(base)
			ccall(_fn(:gmtvtk_grid_share_zscale_h), Cint, (Ptr{Cvoid}, Cstring, Cint), scene, String(name), Cint(1))
		end
	end
	return ok != 0
end

# Linear min-max stretch of a non-8-bit GMTimage (e.g. a 16-bit satellite band) into a UInt8 grey
# image, keeping every georef field (mat2img(mat, I) copies proj4/wkt/epsg/range/inc/x/y/layout).
# Hand-rolled on purpose: GMT.mat2img's own UInt16 scaler boxes per pixel (~17 s / 8 GiB on a
# 60-Mpx Landsat band); this SIMD loop is ~0.1 s on the same image.
function _stretch_to_u8(I::GMTimage)
	m = I.image
	lo, hi = I.range[5], I.range[6]            # data min/max already carried on the image
	rng = hi > lo ? Float32(hi - lo) : 1.0f0
	out = Array{UInt8}(undef, size(m))         # Array, not Matrix: a multi-band image is 3-D
	@inbounds @simd for k in eachindex(m)
		out[k] = round(UInt8, (Float32(Float64(m[k]) - lo) / rng) * 255.0f0)
	end
	J = GMT.mat2img(out, I)
	# A ONE-BAND result is a grey QUANTITY (a 16-bit satellite band, a thermal channel), and a quantity
	# must say what its shades mean: give it the 256-level GREY palette, which `_push_image_palette`
	# turns into a GREYSCALE colour bar — the same treatment every other single-band derived image gets
	# (`_img_gray_palette!`, drape.jl). Multi-band output is RGB pixels, which no palette describes:
	# drop whatever colormap `mat2img` copied over with the georef.
	return ndims(out) == 2 ? _img_gray_palette!(J) : _img_drop_palette!(J)
end

# REPAINT AN IMAGE HANDLE THAT IS ALREADY IN THE WINDOW — same row, same plane, new pixels.
#
# For a picture that is REMADE over and over under one name (Aquamoto's "Rendered image", rebuilt at
# every slice). Removing and re-adding it rebuilds the WHOLE Scene Objects tree three times — the
# remove, the add and the show each call `rebuildSceneObjects` — which is the group visibly blinking.
# Nothing about the row changes here, so nothing is rebuilt: only the texture's bytes are sent.
#
# Packed by `_drape_to_bbox`, the same packer `_add_image_to_scene` uses, so the two paths cannot
# hand the viewer differently-shaped pixels. Returns false when the window has no handle by that
# name (then the caller adds it the ordinary way).
function _update_image_pixels!(scene::Ptr{Cvoid}, name, I::GMTimage)::Bool
	(eltype(I.image) == UInt8) || return false        # the texture path is UInt8-only, as on the add
	ir = I.range
	img, iw, ih, ibands = _drape_to_bbox(I, ir[1], ir[2], ir[3], ir[4];
	                                     outside = :transparent, fill = (UInt8(200), UInt8(200), UInt8(200)))
	ok = ccall(_fn(:gmtvtk_image_set_pixels_h), Cint,
	           (Ptr{Cvoid}, Cstring, Ptr{Cuchar}, Cint, Cint, Cint),
	           scene, String(name), img, Cint(iw), Cint(ih), Cint(ibands))
	return ok != 0
end

# THE PIXEL VALUES UNDER THE CURSOR. An image wider than 8 bits (a 16-bit Landsat band, a Bool mask) is
# DRAWN from an 8-bit copy, so the colour on screen is not its value: the hover readout must print its
# DN, which only the original holds. The viewer is handed those values once, when the image enters the
# window, in the TEXTURE'S own order (row 0 = south, west -> east, bands fastest) over the image's own
# range -- read through `_pixaccess`, THE accessor that knows every layout quirk, so the C++ side
# indexes it exactly like the texture and never has to know a layout. The viewer keeps them on the
# image's own object, so removing the image frees them.
function _push_image_dn(scene::Ptr{Cvoid}, name::String, I::GMTimage)
	haskey(_LIB_FNS, :gmtvtk_image_set_dn_h) || return
	eltype(I.image) <: Union{UInt8,UInt16,Bool} || return     # (a 32-bit image: rgb readout as before)
	S   = I.image
	d3  = ndims(S) == 3
	nb  = d3 ? size(S, 3) : 1
	lay = I.layout
	rowmajor = length(lay) >= 2 && lay[2] == 'R'
	nlon, nlat = rowmajor ? (size(S, 1), size(S, 2)) : (size(S, 2), size(S, 1))
	ir = I.range
	# READ WHERE IT LIES: the viewer keeps THIS array (pinned, `_ZPINS`) and reads it through strides,
	# instead of a 2-byte copy of every value (a Landsat band: 121 MB, user's order 2026-11-14). The
	# strides say exactly what `_pixaccess` says: value (ix from the west, iy from the SOUTH, band b) is
	# element off + ix*sx + iy*sy + b*sb, for every layout -- 2-D or banded, row- or column-major,
	# band-planar or pixel-interleaved ('P'), north- or south-first.
	if S isa Array && haskey(_LIB_FNS, :gmtvtk_image_set_dn_view_h)
		pixinter = d3 && length(lay) >= 3 && lay[3] == 'P'
		slon, slat, sb = pixinter ? (rowmajor ? (nb, nb * nlon, 1) : (nb * nlat, nb, 1)) :
		                 d3       ? (rowmajor ? (1, nlon, nlon * nlat) : (nlat, 1, nlat * nlon)) :
		                            (rowmajor ? (1, nlon, 0) : (nlat, 1, 0))
		nf  = _north_first(lay, rowmajor)
		off = nf ? (nlat - 1) * slat : 0
		sy  = nf ? -slat : slat
		_zoffer!(S)
		GC.@preserve S ccall(_fn(:gmtvtk_image_set_dn_view_h), Cvoid,
		      (Ptr{Cvoid}, Cstring, Ptr{Cvoid}, Cint, Cint, Cint, Cint, Clonglong, Clonglong, Clonglong, Clonglong,
		       Cdouble, Cdouble, Cdouble, Cdouble),
		      scene, name, pointer(S), Cint(sizeof(eltype(S))), Cint(nlon), Cint(nlat), Cint(nb),
		      off, slon, sy, sb, ir[1], ir[2], ir[3], ir[4])
		return
	end
	pix = _pixaccess(S, lay, d3, nb, rowmajor, nlon, nlat)
	buf = Vector{UInt16}(undef, nlon * nlat * nb)
	_dn_fill!(buf, pix, nlon, nlat, nb, _north_first(lay, rowmajor))
	ccall(_fn(:gmtvtk_image_set_dn_h), Cvoid,
	      (Ptr{Cvoid}, Cstring, Ptr{UInt16}, Cint, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble),
	      scene, name, buf, Cint(nlon), Cint(nlat), Cint(nb), ir[1], ir[2], ir[3], ir[4])
	return
end

# Function barrier (same reason as `_db_fill!`, drape.jl): `pix`'s concrete type is only known here.
function _dn_fill!(buf, pix, nlon, nlat, nb, north_first)
	k = 1
	@inbounds for orow in 0:nlat-1                 # row 0 = SOUTH, as the texture
		lat = north_first ? (nlat - orow) : (orow + 1)
		for lon in 1:nlon, b in 1:nb
			buf[k] = UInt16(pix(lat, lon, b))
			k += 1
		end
	end
	return nothing
end

# Add a dropped image as a flat textured plane in the window (promote = reuse the empty launcher).
function _add_image_to_scene(scene::Ptr{Cvoid}, I::GMTimage, name; promote=false, source="", record=true)
	Iorig = I                                      # the values, before any 8-bit display copy replaces I
	# A non-8-bit raster (e.g. a 16-bit Landsat/Sentinel surface-reflectance band) reads as a
	# UInt16 GMTimage; the drape/texture path is UInt8-only and would trunc-error on any pixel
	# > 255 (`InexactError: trunc(UInt8, …)`). Contrast-stretch it to an 8-bit grey image first.
	# NOT GMT.mat2img(I; stretch=true): that path is ~17 s / 8 GiB on a 60-Mpx band (per-pixel
	# boxing); `_stretch_to_u8` does the same linear min-max stretch in ~0.1 s, keeping the georef.
	# The min-max display copy REPLACES I, but the original (higher-bit) image is stashed in
	# _IMG_ORIG so the row's "Auto histogram stretch" handle can re-derive a percentile-stretched
	# 8-bit image from full precision (see savefile.jl `_on_img_stretch`).
	# A Bool MASK is the exception: true/false has no histogram to stretch, and its texture is made
	# straight from its own bytes (`_grey_texture`), so it enters with NO 8-bit copy (user's order,
	# 2026-11-17: the copy cost a whole extra mask of RAM for nothing).
	ismask = eltype(I.image) == Bool
	if eltype(I.image) != UInt8 && !ismask
		_remember_img_orig!(scene, String(name), I)
		I = _stretch_to_u8(I)
	end
	ir = I.range
	z = zeros(Float32, 2, 2)
	fillu = (UInt8(200), UInt8(200), UInt8(200))
	# A one-band grey picture goes over at ONE byte per pixel (`_grey_texture`); anything else as RGBA.
	gt = _grey_texture(I)
	img, iw, ih, ibands = gt !== nothing ? gt :
		_drape_to_bbox(I, ir[1], ir[2], ir[3], ir[4]; outside=:transparent, fill=fillu)
	# guessgeog (not isgeog): a plain lon/lat image with no embedded proj still reads geographic via
	# the lon/lat-range heuristic, so geographic axes + the Geography menu activate (set_crs below).
	geog = _isgeographic(I)
	fn = promote ? :gmtvtk_promote_surface_h : :gmtvtk_add_surface_h
	ok = promote ?
		ccall(_fn(fn), Cint,
		  (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
		   Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{Cuchar}, Cint, Cint, Cint, Cint, Cstring, Cint),
		  scene, z, Cint(2), Cint(2), ir[1], ir[2], ir[3], ir[4], Cint(geog),
		  C_NULL, C_NULL, Cint(0), img, Cint(iw), Cint(ih), Cint(ibands), Cint(1), String(name), Cint(0)) :
		ccall(_fn(fn), Cint,
		  (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
		   Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{Cuchar}, Cint, Cint, Cint, Cint, Cstring, Cint),
		  scene, z, Cint(2), Cint(2), ir[1], ir[2], ir[3], ir[4], Cint(geog),
		  C_NULL, C_NULL, Cint(0), img, Cint(iw), Cint(ih), Cint(ibands), Cint(1), String(name), Cint(0))
	ok == 0 && @warn "drop: window is closed; image not added"
	# Scene Objects "Save…" / File>Save can write it. The ORIGINAL is registered, never the 8-bit copy the
	# texture was just made from: that copy dies here, and a tool that wants it gets it rebuilt on demand
	# (`_display_entry!`, savefile.jl) -- one copy of a 16-bit band in memory, not two.
	ok != 0 && _remember_object!(scene, :image, name, Iorig)
	# drawn from an 8-bit copy -> the readout gets the real values (DN), see `_push_image_dn`
	(ok != 0 && (Iorig !== I || ismask)) && _push_image_dn(scene, String(name), Iorig)   # a mask reads 0/1
	# An INDEXED image's colormap IS its legend: hand the used entries over so the image's group gets a
	# discrete Color Bar row (one block per pixel value). The pixels stay indices — only the texture
	# was expanded, inside `_pixaccess_img` above.
	(ok != 0) && _push_image_palette(scene, I, String(name))
	(ok != 0) && _push_grey_ramp(scene, I, String(name))
	# "Explore RGB" splits an image into its colour components, so it is offered only for one that HAS
	# them. The viewer sees every image as an RGBA texture (grey and indexed ones expanded on the way),
	# so only this side can tell — say it here, once, for every image that enters a window.
	(ok != 0) && ccall(_fn(:gmtvtk_image_set_rgb_h), Cvoid, (Ptr{Cvoid}, Cstring, Cint),
	                   scene, String(name), Cint(_rgbx_is_rgb(I)))
	# "Digitize whites" traces the boundary between a MASK's two states, so it is offered only for a
	# handle that IS a mask. Same shape as the RGB flag above: only this side can tell (the viewer sees
	# every image as an RGBA texture), so it says so once, here, for every image entering a window.
	(ok != 0) && ccall(_fn(:gmtvtk_set_mask_flag_h), Cvoid, (Ptr{Cvoid}, Cstring, Cint),
	                   scene, String(name), Cint(_is_mask_image(I)))
	# Save Session: known file path -> file ref (:file); no path -> serialize the image (:generated).
	# `record=false` suppresses this when a higher-level tool logs its own (menu) recipe (e.g. basemap).
	(ok != 0 && record) && _session_record!(scene, promote ? :image : :dropimage,
	                            isempty(source) ? :generated : :file, source; name=String(name))
	# Store the CRS + reveal the Geography menu if referenced (incl. guessed lon/lat -> WGS84).
	if ok != 0
		crs = crs_from(I; geographic=geog)
		hascrs(crs) && ccall(_fn(:gmtvtk_set_crs), Cvoid, (Ptr{Cvoid}, Cstring, Cstring, Cint),
		                     scene, crs.proj4, crs.wkt, Cint(crs.epsg))
	end
	# As for grids: re-register the promoted launcher so `fig` is the actual image figure.
	promote && ok != 0 && _register_fig!(QtImage(scene, Iorig))   # the registered object (see above)
	return ok != 0
end

# Open a NEW window showing a bare image as an **ExtraObj** (so it carries the Scene Objects
# properties / drape / stack / delete menu) instead of as an imageOnly surface. Mirrors the proven
# Base Map empty-launcher pattern: open an empty launcher, PROMOTE a HIDDEN blank base over the
# image bbox (lays down the framed axes + coord grid + coord readout + centred 2-D view), then add
# the image on top as an ExtraObj. Use this for tool-generated images (e.g. the Tiles Tool mosaic)
# that must be manageable in the Scene Objects panel — `_view_image`/`iview(I)` makes an imageOnly
# surface with NO properties row and leaves the bare backing plane visible (a red panel under the
# tile). Returns the QtImage handle.
function iview_image_obj(I::GMTimage, name::AbstractString; title::String="i'GMT")
	h = ccall(_fn(:gmtvtk_open_empty), Ptr{Cvoid}, (Cstring,), title)
	h == C_NULL && error("iview_image_obj: could not open the window")
	ir   = I.range
	geog = _isgeographic(I)
	zblank = zeros(Float32, 2, 2)
	# Hidden scaffold: image_only=1 (last Cint) so rebuildSceneObjects skips a row for it; img=NULL.
	ccall(_fn(:gmtvtk_promote_surface_h), Cint,
	      (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
	       Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{Cuchar}, Cint, Cint, Cint, Cint, Cstring, Cint),
	      h, zblank, Cint(2), Cint(2), ir[1], ir[2], ir[3], ir[4], Cint(geog),
	      C_NULL, C_NULL, Cint(0), C_NULL, Cint(0), Cint(0), Cint(0), Cint(1), "", Cint(0))
	ccall(_fn(:gmtvtk_hide_surface), Cvoid, (Ptr{Cvoid},), h)   # plane is scaffold only
	_add_image_to_scene(h, I, name; promote=false)              # ExtraObj image -> has properties menu
	# Referenced image -> store the CRS (reveals the Geography menu + geographic axes).
	# crs_from resolves all three forms (EPSG code included) — never push the raw fields.
	crs = crs_from(I; geographic=(geog != 0))
	hascrs(crs) && ccall(_fn(:gmtvtk_set_crs), Cvoid, (Ptr{Cvoid}, Cstring, Cstring, Cint),
	                     h, crs.proj4, crs.wkt, Cint(crs.epsg))
	fig = _register_fig!(QtImage(h, I))
	_start_pump()
	return fig
end

# Add a referenced image INTO an existing window, framing it: an EMPTY launcher gets a hidden
# scaffold plane over the image bbox (real framed axes + coord readout + flat-2-D view), a POPULATED
# window grows its frame to include the image; then the image is added on top as a managed ExtraObj
# image (properties / drape / stack / save menu). The image CRS is pushed so the axes read lon/lat
# and the Geography menu reveals. Mirrors basemap.jl's in-place path; used by the Tiles Tool to drop
# its mosaic into the calling window. `geographic` toggles geographic vs linear (e.g. mercator) axes.
function _place_image_in_window(scene::Ptr{Cvoid}, I::GMTimage, name; geographic::Bool=true)
	ir = I.range
	if ccall(_fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), scene) == 0
		zblank = zeros(Float32, 2, 2)
		ccall(_fn(:gmtvtk_promote_surface_h), Cint,
		      (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
		       Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{Cuchar}, Cint, Cint, Cint, Cint, Cstring, Cint),
		      scene, zblank, Cint(2), Cint(2), Float64(ir[1]), Float64(ir[2]), Float64(ir[3]), Float64(ir[4]),
		      Cint(geographic ? 1 : 0), C_NULL, C_NULL, Cint(0), C_NULL, Cint(0), Cint(0), Cint(0), Cint(1), "", Cint(0))
		ccall(_fn(:gmtvtk_hide_surface), Cvoid, (Ptr{Cvoid},), scene)   # scaffold only
	end
	_add_image_to_scene(scene, I, name; promote=false)             # ExtraObj image -> properties menu
	# SACRED_LAW.md raster-own-axes law: EACH raster creates ITS OWN axes, UNCONDITIONALLY -- primary
	# or extra, no exceptions, never reuses/inherits axes already showing.
	_adopt_new_element(scene, name, I)
	crs = crs_from(I; geographic=geographic)
	hascrs(crs) && ccall(_fn(:gmtvtk_set_crs), Cvoid, (Ptr{Cvoid}, Cstring, Cstring, Cint),
	                     scene, crs.proj4, crs.wkt, Cint(crs.epsg))   # referenced -> reveals Geography menu
	return
end

# Best-effort geographic flag for a dropped grid/image (lon/lat axis titles + cos-lat aspect).
function _isgeog(G)
	try
		return GMT.isgeog(G) ? 1 : 0
	catch
		return 0
	end
end

# Add a dropped dataset as a line/point overlay in the window. z comes from column 3 if present,
# else 0 (there is no host grid to drape on for an arbitrary dropped-on window).
#
# A dropped x,y table draws as a LINE / polyline by default — only data whose stored geometry is
# EXPLICITLY point (WKB point code), or which `_drop_overlay_kind` recognises as a 3-D point cloud,
# starts as points. A plain x,y table (`gmtread` leaves geom unknown) is a line; the user flips it to
# a scatter via the overlay's "Convert to points" menu item.
# `color` (nothing -> per-mode default, same as `_ovl_color`'s own convention elsewhere e.g.
# `_add_grid_to_scene`), `noConvertToPoints`/`noDataTable` (both default false, preserving every
# existing caller's behaviour exactly) opt an overlay OUT of "Convert to points…"/"Show data
# table…" for sources where those make no sense (e.g. mgd77tracks.jl's cruise tracks: thousands of
# raw nav fixes). Routed through gmtvtk_add_overlay_ex4_h unconditionally — a strict superset of the
# plain add (every extra field null/false by default) — never a per-feature fork.
# :points / :lines for a dropped or opened vector table — the ONE classifier every in-window overlay
# add goes through.
#
#  - stored WKB geometry wins whenever the source actually carries one (point -> :points).
#  - unknown geometry (what `gmtread` leaves on a plain table, ASCII or LAS/LAZ) with a THIRD
#    column and a single segment is a 3-D POINT CLOUD -> :points. A .laz is millions of x,y,z rows
#    with no geometry code; wiring them into one polyline produced a black scribble that also froze
#    the window. A scattered "x y z name" catalog (station list, event catalog) is the SAME shape --
#    unordered rows, a third numeric column, one segment -- and reads as :points too, exactly like a
#    .laz; a text column does NOT change this (still no ordering/connectivity implied, so still no
#    business being drawn as a connected line). The front door (`iview(file)` -> `_ds_kind` ->
#    `_view_points`) always read that same data as a cloud — one operation, one answer, whichever
#    door it came through (SACRED_LAW.md). Its per-row text still rides along as hover info /
#    "Show point labels" — that mechanism is orthogonal to line-vs-points, not a reason to force one.
#  - everything else (2-column x,y table, or several segments = real polylines) stays :lines, which
#    is the drop default a3158a2 deliberately established; the overlay's "Convert to points…" menu
#    item still flips it.
function _drop_overlay_kind(D)::Symbol
	d1 = D isa AbstractVector ? first(D) : D
	k  = _geom_kind(Int(d1.geom))
	k === :points && return :points
	k === :unknown || return :lines
	nseg = D isa AbstractVector ? length(D) : 1
	return (nseg == 1 && size(d1.data, 2) >= 3) ? :points : :lines
end

# The "> …" header of every segment, or an empty vector when NONE of them has one (the usual case:
# a plain x,y table). Only called on the add path, so a header-less source pays nothing.
function _ds_segment_headers(D)::Vector{String}
	segs = D isa AbstractVector ? D : [D]
	h = String[]
	any_txt = false
	for s in segs
		t = try String(s.header) catch; "" end
		isempty(strip(t)) || (any_txt = true)
		push!(h, t)
	end
	return any_txt ? h : String[]
end

function _add_dataset_to_scene(scene::Ptr{Cvoid}, D, name; groupName::AbstractString="",
                                color=nothing, noConvertToPoints::Bool=false, noDataTable::Bool=false,
                                forceMode::Union{Nothing,Symbol}=nothing, clip::Bool=true)
	mode = forceMode === nothing ? _drop_overlay_kind(D) : forceMode
	mode in (:points, :lines) || error("invalid overlay mode: $mode")
	# EVERY table drawn on a window is in the window's system by the time it is packed: THE crossing
	# (crs.jl), from the table's own system. A no-op when they already agree — including a table that
	# came through `_clip_to_display`, which stamps it with the window's system. `clip = false`: lines
	# drawn whole even past the map (a scene footprint larger than the base map, user's order 2026-12-08).
	D = _dataset_to_window(scene, D; kind = mode, clip = clip)
	D === nothing && return false
	xyz, segoff, nseg, npts = _pack_dataset_flat(D)
	modei = mode === :lines ? Cint(1) : Cint(0)
	cr, cg, cb = _ovl_color(color, mode)
	lw = 0.0   # <=0 -> C++ addOverlay falls back to Preferences "Default line thickness" (50_scene.cpp)
	ps = mode === :points ? 6.0 : 0.0
	nm = String(name === nothing ? "" : name)
	# A multisegment table's own segment headers are kept as the overlay's per-segment info (the
	# hover text). For a Mirone isochron that header IS its data — "> 5 EURASIA/NORTH AMERICA
	# FIN"…" STG0"…"" carries the line's Euler poles, which Plates > Euler rotations' Poles selector
	# reads back (_euler_header_poles). '\x1e'-packed, the same convention magneticisochrons.jl uses.
	hdrs = _ds_segment_headers(D)
	packed = isempty(hdrs) ? "" : join(hdrs, '\x1e')
	# A plain "x y text" table's own gmtread .text column (one string per ROW, e.g. a waypoint name)
	# becomes each point's hover info AND the source for the line's "Show point labels" property
	# (55_lineprops.cpp) — the per-VERTEX twin of the segment headers above, never a second overlay
	# kind. '\x1e'-packed the same way.
	vtexts = _ds_vertex_texts(D)
	vpacked = isempty(vtexts) ? "" : join(vtexts, '\x1e')
	# ex4_h is a strict superset of the plain add (groupName/info/vertexInfo/flags all default to
	# null/false) — one call handles every case, never a per-feature fork (SACRED_LAW.md).
	# NEVER INVENT A Z. `_pack_dataset_flat` writes z=0 for a 2-column table because the renderer needs
	# three numbers per point — that zero is geometry, not data, and the flag says so, so "Show data
	# table…" shows #/X/Y and no Z column (Overlay::zIsPlaceholder).
	zfill = Cint(_ds_ncols(D) < 3 ? 1 : 0)
	ok = ccall(_fn(:gmtvtk_add_overlay_ex4_h), Cint,
	  (Ptr{Cvoid}, Ptr{Cdouble}, Cint, Ptr{Cint}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble,
	   Cstring, Cstring, Cstring, Cint, Cint, Cint, Cstring),
	  scene, xyz, Cint(npts), segoff, Cint(nseg), modei, cr, cg, cb, lw, ps, nm, String(groupName), packed,
	  Cint(noConvertToPoints), zfill, Cint(noDataTable), vpacked)
	ok == 0 && @warn "drop: window is closed; dataset not added"
	# ...and never HIDE one either: the table this overlay was built from goes with it, so its data
	# table shows every column the source really has, under its own names — the three plotted
	# coordinates are what the renderer needed, not what the data is.
	ok != 0 && _attach_source_table(scene, nm, D, npts)
	return ok != 0
end

# A vector FILE read through OGR (.gpkg/.shp/.kml/.geojson …) comes back one GMTdataset per GEOMETRY,
# each carrying its feature's attribute record (`.attrib`). Its geometries are drawn ONE OVERLAY PER
# CATEGORY (`_feature_category_key`), every category a sub-handle under ONE master handle named for the
# file (SACRED_LAW.md, Scene Objects registration law). Never one handle per geometry: an OSM extract is
# thousands of ways, and a row each buries the panel and slows every rebuild of it. A plain multisegment
# table (no attribute records) keeps the single-overlay path: its segments are not features.
_is_feature_set(D) = D isa AbstractVector{<:GMTdataset} && length(D) > 1 && any(s -> !isempty(s.attrib), D)

# `_clip_to_display` for a feature set, with each geometry's attribute record kept. GMT's gmtselect
# returns one segment per input segment but drops `.attrib`; the segment HEADER survives, so each
# geometry is tagged with its index for the trip and its own header and record are put back after.
const _FEATURE_TAG = "\x01iGMTfeature="
function _clip_features_to_display(scene::Ptr{Cvoid}, D::Vector{<:GMTdataset})
	hdr = String[String(s.header) for s in D]
	for (i, s) in enumerate(D)
		s.header = _FEATURE_TAG * string(i)
	end
	Dc = try
		_clip_to_display(scene, D)
	finally
		for (i, s) in enumerate(D)
			s.header = hdr[i]
		end
	end
	Dc === nothing && return nothing
	segs = Dc isa GMTdataset ? [Dc] : Dc
	for s in segs
		h = String(s.header)
		startswith(h, _FEATURE_TAG) || continue
		i = tryparse(Int, h[length(_FEATURE_TAG)+1:end])
		(i === nothing || !(1 <= i <= length(D))) && continue
		s.header = hdr[i]
		s.attrib = D[i].attrib
	end
	return segs
end

# The attribute a feature set is split into categories by: OSM's `highway` (the road class) when the
# records carry one, else the attribute with the FEWEST distinct values between 2 and 50 — a class
# column, never a name or an id. `nothing` when no attribute qualifies (the file stays one overlay).
_feature_attr(s, k::AbstractString)::String = (v = get(s.attrib, k, ""); v isa AbstractString ? String(strip(v)) : "")
function _feature_category_key(D)::Union{Nothing,String}
	any(s -> !isempty(_feature_attr(s, "highway")), D) && return "highway"
	best, nbest = nothing, typemax(Int)
	for k in sort!(collect(keys(D[1].attrib)))
		u = Set{String}()
		for s in D
			v = _feature_attr(s, k)
			isempty(v) || push!(u, v)
			length(u) > 50 && break
		end
		(2 <= length(u) <= 50 && length(u) < nbest) && (best = k; nbest = length(u))
	end
	return best
end

# A geometry's own name, from its record ("" when it has none): the hover text and what the category
# row's "Show names" plots, carried as the segment header (`_ds_segment_headers` makes it the info).
const _FEATURE_NAME_KEYS = ("name", "NAME", "Name")
function _feature_name(s)::String
	for k in _FEATURE_NAME_KEYS
		v = _feature_attr(s, k)
		isempty(v) || return v
	end
	return ""
end

# More categories than this and the USER decides: every category is a handle, and a file with many
# distinct values would flood the panel and slow every rebuild of it. Split, or keep the whole file as
# ONE handle (the default answer). `_FEATURE_SPLIT_ANSWER` lets a test answer without a modal box.
const _FEATURE_SPLIT_ASK = 10
const _FEATURE_SPLIT_ANSWER = Ref{Union{Nothing,Bool}}(nothing)
function _ask_feature_split(scene::Ptr{Cvoid}, gname::String, key::String, n::Int)::Bool
	_FEATURE_SPLIT_ANSWER[] === nothing || return _FEATURE_SPLIT_ANSWER[]
	_load_dialog_end()                   # never a busy spinner over a modal question (see the netCDF picker)
	r = ccall(_fn(:gmtvtk_ask_two_choices_h), Cint, (Ptr{Cvoid}, Cstring, Cstring, Cstring, Cstring), scene,
	          "Open $gname",
	          "'$gname' has $n different values of '$key'.\n\n" *
	          "Split it into one handle per $key value ($n handles), or keep it all in a single handle?",
	          "Split into $n handles", "Single handle")
	return r == 0
end

# Add a feature set: one overlay per category, each named for its category and tagged with the file's
# name, so they fold under its master handle. Each goes through `_add_dataset_to_scene` — the SAME add
# every dropped table uses (classifier, CRS crossing, packing, colours).
function _add_features_to_scene(scene::Ptr{Cvoid}, D, name)::Bool
	segs = D isa GMTdataset ? [D] : D
	gname = String(name === nothing ? "" : name)
	key = _feature_category_key(segs)
	key === nothing && return _add_dataset_to_scene(scene, segs, gname)
	mode = _drop_overlay_kind(segs)
	cats = Dict{String,Vector{eltype(segs)}}()
	for s in segs
		nm = _feature_name(s)
		isempty(nm) || (s.header = nm)
		c = _feature_attr(s, key)
		push!(get!(cats, isempty(c) ? "(no $key)" : c, eltype(segs)[]), s)
	end
	(length(cats) > _FEATURE_SPLIT_ASK && !_ask_feature_split(scene, gname, key, length(cats))) &&
		return _add_dataset_to_scene(scene, segs, gname; forceMode = mode)
	ok = false
	for c in sort!(collect(keys(cats)))
		ok |= _add_dataset_to_scene(scene, cats[c], c; groupName = gname, forceMode = mode)
	end
	return ok
end

# How many numeric columns the source table has (the widest segment; a ragged multisegment table is
# described by its widest row set, never by its narrowest).
function _ds_ncols(D)::Int
	segs = D isa AbstractVector ? D : [D]
	n = 0
	for s in segs
		n = max(n, size(s.data, 2))
	end
	return n
end

# Hand the overlay its OWN source table (gmtvtk_overlay_set_table_h): every numeric column plus the
# per-row text one, under the dataset's own column names, one record per plotted vertex and in the
# SAME order `_pack_dataset_flat` wrote the points. Skipped when there is nothing to add beyond the
# plotted x/y/z, and for tables too big to be worth a string per cell (a .laz cloud is millions of
# rows; nobody reads that in a table widget, and the coordinates fall back in).
function _attach_source_table(scene::Ptr{Cvoid}, name::AbstractString, D, npts::Int)::Bool
	segs = D isa AbstractVector ? D : [D]
	isempty(segs) && return false
	nc = _ds_ncols(D)
	hastxt = any(s -> isdefined(s, :text) && !isempty(s.text), segs)
	(nc > 3 || hastxt) || return false            # x,y,z alone is what the fallback already shows
	(npts > 0 && npts <= 200_000) || return false
	cols = String[]
	cn = try String.(segs[1].colnames) catch; String[] end
	for k in 1:nc
		push!(cols, k <= length(cn) && !isempty(cn[k]) ? cn[k] : "col$k")
	end
	hastxt && push!(cols, (length(cn) > nc && !isempty(cn[nc+1])) ? cn[nc+1] : "text")
	rows = Vector{String}(undef, 0)
	sizehint!(rows, npts)
	fmt(v) = isnan(v) ? "NaN" : string(round(v; sigdigits = 10))
	for s in segs
		m = s.data
		txt = (isdefined(s, :text) && !isempty(s.text)) ? s.text : String[]
		for i in 1:size(m, 1)
			f = String[fmt(Float64(m[i, k])) for k in 1:min(nc, size(m, 2))]
			while length(f) < nc                   # a narrower segment of a ragged table
				push!(f, "")
			end
			hastxt && push!(f, i <= length(txt) ? String(txt[i]) : "")
			push!(rows, join(f, '\x1f'))
		end
	end
	length(rows) == npts || return false           # not aligned with the points -> show nothing invented
	return ccall(_fn(:gmtvtk_overlay_set_table_h), Cint, (Ptr{Cvoid}, Cstring, Cstring, Cstring),
	             scene, String(name), join(cols, '\x1f'), join(rows, '\x1e')) != 0
end

# Per-ROW trailing text (GMT.gmtread's own `.text` field, e.g. a "x y placename" table) — the
# per-VERTEX twin of `_ds_segment_headers` above. Aligned 1:1 with `_pack_dataset_flat`'s own
# iteration order (segments in order, each segment's rows in order), so Overlay::vertexInfo
# (10_geometry.cpp) can index straight off the point index pickOverlayAt already resolves. Empty
# (no vertex info at all) unless at least one row actually carries text — so a plain numeric table
# pays nothing extra.
function _ds_vertex_texts(D::GMTdataset)::Vector{String}
	return _ds_vertex_texts(GMTdataset[D])
end

# `_add_dataset_to_scene` accepts raw matrices too — `_pack_dataset_flat` handles `AbstractMatrix`
# and vectors of them, and `_ds_segment_headers` takes anything — so this must as well or that
# contract breaks on one of the three helpers of a single call. A matrix carries no text column:
# nothing to report, which is exactly what the no-text case returns anyway.
_ds_vertex_texts(::AbstractMatrix)::Vector{String} = String[]
_ds_vertex_texts(::AbstractVector{<:AbstractMatrix})::Vector{String} = String[]

function _ds_vertex_texts(D::Vector{GMTdataset})::Vector{String}
	out = String[]
	any_txt = false
	for s in D
		txt = try s.text catch; nothing end
		n = size(s.data, 1)
		for k in 1:n
			t = (txt !== nothing && k <= length(txt)) ? String(txt[k]) : ""
			isempty(strip(t)) || (any_txt = true)
			push!(out, t)
		end
	end
	return any_txt ? out : String[]
end

# Pack a GMTdataset (single or multi-segment) into the C overlay layout, taking z from column 3
# when present else 0 (no host grid to sample). Mirrors grid.jl `_pack_dataset` but grid-free.
function _pack_dataset_flat(D)
	segs = (D isa GMTdataset || D isa AbstractMatrix) ? (D,) : collect(D)
	xyz = Float64[]; segoff = Cint[0]; off = 0
	for seg in segs
		m = seg isa GMTdataset ? seg.data : seg
		n, ncol = size(m, 1), size(m, 2)
		for k in 1:n
			x = Float64(m[k, 1]); y = Float64(m[k, 2])
			z = ncol >= 3 ? Float64(m[k, 3]) : 0.0
			push!(xyz, x, y, z)
		end
		off += n; push!(segoff, Cint(off))
	end
	return xyz, segoff, length(segs), off
end

# Build the C-callable pointer and install it in the DLL. Called once from __init__.
function _register_drop_callback()
	fptr = @cfunction((s,c)->Base.invokelatest(_on_drop,s,c), Cvoid, (Ptr{Cvoid}, Cstring))
	ccall(_fn(:gmtvtk_set_drop_callback), Cvoid, (Ptr{Cvoid},), fptr)
	# the "Load band" of a cube's band rows (_list_parts!) -- same door, a band instead of a file
	bptr = @cfunction((s, o, k) -> Base.invokelatest(_on_band_row, s, o, k), Cvoid, (Ptr{Cvoid}, Cstring, Cint))
	ccall(_fn(:gmtvtk_set_band_row_callback), Cvoid, (Ptr{Cvoid},), bptr)
	# Show table / Plot / Save as of a table an element carries (_set_src_table!)
	tptr = @cfunction((s, o, k, a) -> Base.invokelatest(_on_table_row, s, o, k, a), Cvoid, (Ptr{Cvoid}, Cstring, Cint, Cint))
	ccall(_fn(:gmtvtk_set_table_row_callback), Cvoid, (Ptr{Cvoid},), tptr)
	return
end

"""
	iview() -> QtEmpty

Open an empty viewer window that acts as a drag-and-drop launcher: drop a grid, image, or table
file (anything `GMT.gmtread` understands) onto it — or onto any open viewer window — and it is
added to that window and listed in its "Scene Objects" panel. Returns a `QtEmpty` handle.
"""
function viz()
	_dbg("startup", "iview() enter")
	h = ccall(_fn(:gmtvtk_open_empty), Ptr{Cvoid}, (Cstring,), "i'GMT")
	h == C_NULL && error("viz: could not open the empty window")
	_dbg("startup", "gmtvtk_open_empty returned")
	fig = _register_fig!(QtEmpty(h))
	_start_pump()
	_dbg("startup", "iview() exit")
	return fig
end

# C callback for File > New Window. `scene` = the window the menu was clicked in (unused for now;
# kept for a future "open near / inherit from" behaviour). Opens a fresh empty launcher, tracked in
# _FIGREG — the registry that the planned inter-window data exchange will address windows through.
function _on_new_window(::Ptr{Cvoid})::Cvoid
	try
		iview()
	catch e
		@tool_error "New Window: could not open a window" exception=(e,)
	end
	return
end

# Build the C-callable pointer + register it. Called once from __init__ (via _ensure_callbacks).
function _register_new_window()
	fptr = @cfunction((s)->Base.invokelatest(_on_new_window, s), Cvoid, (Ptr{Cvoid},))
	ccall(_fn(:gmtvtk_set_newwindow_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end
