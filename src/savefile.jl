# savefile.jl — File > Save Grid / Save Image / Save Screenshot GeoTIFF  +  per-object "Save…" in
# the Scene Objects panel.
# The C++ side opens the format-picker dialog (SaveFormatDialog, 30_app.cpp) and hands
# "<kind>;<fmt>;<path>;<name>" to `_on_save`. We write a scene object — converting to the on-disk
# format the user picked:
#   grids  : netCDF (.nc/.grd) + Surfer 6 (.grd) via GMT.gmtwrite;
#            GeoTIFF / JPEG2000 / Erdas Imagine / ENVI via GMT.gdalwrite (driver from extension)
#   images : ALL formats via GMT.gdalwrite (GeoTIFF/JP2/Erdas/ENVI + generic jpg/png/tif/bmp)
#
# Save Screenshot GeoTIFF is a separate callback (`_on_save_geotiff`, gmtvtk_set_save_geotiff_callback):
# the C++ side hands over the captured RGB pixels directly in memory (no temp file) and we wrap them
# straight into a GMTimage via mat2img before the GDAL write.
#
# WHICH object is saved: every grid/image added to a window is remembered here (`_remember_object!`)
# keyed by the window's Scene* — primary surfaces (view_grid/view_image) AND extras (drops, basemap,
# tiles, iview_image_obj). `name` (the Scene Objects label) selects the exact object; an empty name
# (the File menu "save the window's grid/image") picks the first object of that kind = the primary.
# Falls back to the `_FIGREG` primary figure if the store has no match.
#
# As with the other menu callbacks, the @cfunction + its registration are RUNTIME values (created
# lazily on first window open via eventloop.jl `_ensure_callbacks`), never at module top level.

# Per-window store of saveable objects: scene (Scene*) -> [(kind, name, data), …] in add order
# (primary first). `data` is the live GMTgrid / GMTimage. Keyed by the opaque handle, and purged
# when the window is destroyed — see `_forget_window!` below for why that is not optional.
const _SCENE_OBJS = Dict{Ptr{Cvoid}, Vector{Tuple{Symbol,String,Any}}}()

# GMT's grid/image header keeps title, remark and command in FIXED fields of 80, 160 and 320 bytes, and
# GMT.jl lays a string into them with `repeat("\0", N - length(s))` (gmt_main.jl). A longer string makes
# every GMT call on that object fail — "can't repeat a string -41 times" was a 361-character one, met by
# Illumination on an NDVI grid — and a non-ASCII one comes out the wrong size (length counts characters,
# the field holds bytes). So the three fields are made what GMT can hold: ASCII, at most N-1 bytes (the
# C terminator), a cut one ending in "...". Applied at the door every window object passes
# (`_remember_object!`) and by `_grid_command!`, so no object iGMT hands to GMT can carry one.
function _gmt_header_safe!(D)
	for (f, n) in ((:title, 80), (:remark, 160), (:command, 320))
		hasproperty(D, f) || continue
		s = getproperty(D, f)
		s isa AbstractString || continue
		t = map(c -> isascii(c) ? c : '?', String(s))
		ncodeunits(t) > n - 1 && (t = first(t, n - 4) * "...")
		t == s || setproperty!(D, f, t)
	end
	return D
end

# Remember a grid/image just added to `scene` so File>Save / the Scene Objects "Save…" can write it.
# Returns `data` so it can be used inline. name="" is fine for an unnamed primary (lookup falls back
# to first-of-kind). Idempotent enough: a re-added (kind,name,data) just appends a duplicate — callers
# REPLACING a same-named object (e.g. recomputing "North component") must `_forget_object!` first.
function _remember_object!(scene::Ptr{Cvoid}, kind::Symbol, name, data)
	scene == C_NULL && return data
	_gmt_header_safe!(data)                       # every object a window holds can be handed to GMT
	v = get!(() -> Tuple{Symbol,String,Any}[], _SCENE_OBJS, scene)
	push!(v, (kind, name === nothing ? "" : String(name), data))
	return data
end

# A name no object of `scene` carries yet: `name` itself, else "name 2", "name 3", ... A raster's NAME is
# its handle's key everywhere -- the Scene Objects row, its own axes set (axesForName), the re-frame
# `_adopt_derived!` aims, Save -- so two rasters under one name share every lookup. Found 2026-12-02: two
# crops of one Base Map were both "<map> (cropped)"; the second's re-frame landed on the FIRST's axes set,
# and removing the first took the axes framed to the second while the other set stayed on screen.
function _unique_object_name(scene::Ptr{Cvoid}, name::AbstractString)::String
	have = Set(t[2] for t in get(_SCENE_OBJS, scene, Tuple{Symbol,String,Any}[]))
	n = String(name)
	n in have || return n
	k = 2
	while "$(n) $(k)" in have
		k += 1
	end
	return "$(n) $(k)"
end

# Drop any remembered (kind,name) entries for `scene` — the Julia-side half of "replace, don't pile
# up" for a re-run under the same name (e.g. RTP3D recomputing "North component"): the C++ actor is
# removed via `gmtvtk_remove_grid_h`, and THIS drops the stale GMTgrid/GMTimage reference so nothing
# of the old result lingers in memory or in Save/"selected" lookups. No-op if nothing matches.
function _forget_object!(scene::Ptr{Cvoid}, kind::Symbol, name::AbstractString)
	v = get(_SCENE_OBJS, scene, nothing)
	v === nothing && return
	filter!(t -> !(t[1] === kind && t[2] == name), v)
	return
end

# A raster RENAMED in Scene Objects (double-click on its name, 50_scene.cpp rasterRenamePrompt, which
# has already moved every C-side key). The name is the handle's key on this side too, so every
# registry that is keyed by it follows — or a tool, Save, Save Session or the band list would look the
# layer up under a name that no longer exists.
function _rename_object!(scene::Ptr{Cvoid}, old::AbstractString, new::AbstractString)
	o = String(old);  n = String(new)
	v = get(_SCENE_OBJS, scene, nothing)
	v === nothing || for i in eachindex(v)
		v[i][2] == o && (v[i] = (v[i][1], n, v[i][3]))
	end
	for r in get(_SESSION_LOG, scene, ElementRecipe[])
		r.name == o && (r.name = n)
	end
	haskey(_SRC_BANDS, (scene, o)) && (_SRC_BANDS[(scene, n)] = pop!(_SRC_BANDS, (scene, o)))
	haskey(_SRC_TABLES, (scene, o)) && (_SRC_TABLES[(scene, n)] = pop!(_SRC_TABLES, (scene, o)))
	for (k, e) in _OPEN_FILES
		(e[1] == scene && o in e[2]) && (delete!(e[2], o); push!(e[2], n))
	end
	b = get(_BANDS_SHOWN, scene, nothing)
	b === nothing || for i in eachindex(b)
		b[i][2] == o && (b[i] = (b[i][1], n))
	end
	# A renamed cube is the same cube: its own state (whose `info.name` every layer switch addresses its
	# element by) and its picture series follow the new name.
	c = get(_CUBES, scene, nothing)
	if c !== nothing && haskey(c, o)
		st = pop!(c, o)
		st.info = merge(st.info, (name = n,))
		c[n] = st
	end
	haskey(_CUBE_IMAGES, (scene, o)) && (_CUBE_IMAGES[(scene, n)] = pop!(_CUBE_IMAGES, (scene, o)))
	get(_CUBE_ACTIVE, scene, "") == o && (_CUBE_ACTIVE[scene] = n)
	return nothing
end

# Resolve the object to save: exact (kind,name) match first; else the first object of `kind` (the
# primary); else the _FIGREG primary figure. Returns the GMTgrid/GMTimage or nothing.
# Same lookup as `_find_object`, but also returns the MATCHED name — needed by any derived-variable
# feature that must know what to hide (SACRED_LAW.md "derived-variable display law": the new result
# is checked by default, the SOURCE it was derived from is unchecked). name="" means the source is
# the window's primary/base object (hide via `gmtvtk_hide_surface`, never `gmtvtk_set_object_visible`
# with an empty name); a non-empty name is a Scene Objects extra (hide via `gmtvtk_set_object_visible`).
function _find_object_named(scene::Ptr{Cvoid}, kind::Symbol)
	v = get(_SCENE_OBJS, scene, nothing)
	if v !== nothing
		for i in eachindex(v)
			v[i][1] === kind && return v[i][2], _display_entry!(scene, v, i)
		end
	end
	fig = get(_FIGREG, scene, nothing)
	kind === :grid  && fig isa QtFigure && return "", fig.G
	kind === :image && fig isa QtImage  && return "", fig.I
	return "", nothing
end

# THE grid a Grid Tool works on: the layer ON DISPLAY — the C++ side's activeGridName (the resolver the
# colour bar, the Z axis and the hover readout go through), "" = the base surface. A NAMED layer
# resolves exactly or not at all: falling back to the base would run the tool on a grid that is not on
# screen (contours traced the bathymetry under a travel-time layer — SACRED_LAW.md). Never ask
# `_find_object(scene, :grid, "")` for "the window's grid" in a tool: that is the BASE, not this.
_active_grid_name(scene::Ptr{Cvoid}) =
	unsafe_string(ccall(_fn(:gmtvtk_active_grid_name_h), Cstring, (Ptr{Cvoid},), scene))
# `name`: a layer resolved EARLIER through this same function (a tool re-reading the grid it ran on).
function _active_grid(scene::Ptr{Cvoid}, name::AbstractString = _active_grid_name(scene))
	return isempty(name) ? _find_object(scene, :grid, "") : _find_object_exact(scene, :grid, name)
end

function _find_object(scene::Ptr{Cvoid}, kind::Symbol, name::AbstractString; shown::Bool=true)
	v = get(_SCENE_OBJS, scene, nothing)
	if v !== nothing
		if !isempty(name)
			for i in eachindex(v)
				(v[i][1] === kind && v[i][2] == name) && return _display_entry!(scene, v, i, shown)
			end
			b = _find_base_named(scene, kind, name; shown=shown)      # the base under ITS OWN name (see below)
			b === nothing || return b
		end
		for i in eachindex(v)
			v[i][1] === kind && return _display_entry!(scene, v, i, shown)   # first of kind = the primary
		end
	end
	fig = get(_FIGREG, scene, nothing)                   # fallback: the window's primary figure
	kind === :grid  && fig isa QtFigure && return fig.G
	kind === :image && fig isa QtImage  && return fig.I
	return nothing
end

# STRICT name lookup: returns the object only on an EXACT (kind,name) match, `nothing` otherwise —
# unlike _find_object above, this NEVER falls back to "the first/primary object of that kind". A
# caller resolving a SPECIFIC name (e.g. NSWING's Source/Nest fields, nswing.jl _nswing_grid_ref)
# needs that: a name that doesn't match a live scene grid must be treated as "not a scene grid" (so
# it falls through to being read as a raw file path), never silently swapped for an unrelated grid —
# _find_object's fallback picked the window's PRIMARY (bathymetry) grid for a Source/Nest miss, so a
# name typo/mismatch silently wrote the bathymetry into source.grd/layerN.grd instead of erroring.
function _find_object_exact(scene::Ptr{Cvoid}, kind::Symbol, name::AbstractString; shown::Bool=true)
	isempty(name) && return nothing
	v = get(_SCENE_OBJS, scene, nothing)
	v === nothing && return nothing
	for i in eachindex(v)
		(v[i][1] === kind && v[i][2] == name) && return _display_entry!(scene, v, i, shown)
	end
	return _find_base_named(scene, kind, name; shown=shown)
end

# The BASE surface, when `name` is the name the window itself knows it by. The base is registered in
# `_SCENE_OBJS` under "" whenever it was opened by `_view_grid`/`_view_image` and RELABELLED afterwards
# (`gmtvtk_set_surface_name_h`) — Load Session into a fresh window and "Move to new window" both do
# exactly that — so the registry key and the Scene Objects label disagree, and every lookup that
# starts from a name the USER picked in a menu misses. Live repro (2026-09-06): reload a tsunami
# session, "Transplant 2nd grid…" on layer1, choose the bathymetry offered as "layer0.grd" — the name
# resolved to no scene grid, fell through to being read as a FILE, and died with "Cannot find file
# layer0.grd". One resolver for both name lookups, so a caller cannot see the base under one door and
# not the other. The surfName is read from the LIVE scene, never cached: it is the panel's own label.
function _find_base_named(scene::Ptr{Cvoid}, kind::Symbol, name::AbstractString; shown::Bool=true)
	(scene == C_NULL || isempty(name)) && return nothing
	v = get(_SCENE_OBJS, scene, nothing)
	v === nothing && return nothing
	surf = try String(get(_scene_state(scene), "surf_name", "")) catch; "" end
	surf == name || return nothing
	for i in eachindex(v)
		(v[i][1] === kind && isempty(v[i][2])) && return _display_entry!(scene, v, i, shown)   # the base: registered unnamed
	end
	return nothing
end

# ONE COPY OF AN IMAGE (user's order, 2026-11-30: "strip the memory wastes"). An image wider than 8
# bits (a 16-bit Landsat band, an Int16/Float raster) is DRAWN from an 8-bit stretch of it, and the
# window used to keep that 8-bit copy as the row's object for its whole life, beside the original
# (`_IMG_ORIG`, also pinned by the viewer for the readout): 58 MB per Landsat band for a picture nobody
# had asked for. The row's object is now the ORIGINAL itself, and the 8-bit copy a tool works on is made
# HERE, the first time one asks, and then kept in its place — a tool may edit it in place (Flip, Auto
# histogram stretch, PhotoCraft), and that edit must stay. A Bool mask is never stretched (`_grey_texture`
# draws it from its own bytes). Every reader that wants the picture AS SHOWN goes through the lookups
# above, which all land here; a reader that wants full precision takes `_IMG_ORIG` (the same object)
# and asks with `shown=false`, so it never makes a copy it is about to throw away (the Workspace).
_wants_u8_copy(d) = d isa GMTimage && !(eltype(d.image) === UInt8 || eltype(d.image) === Bool)
function _display_entry!(scene::Ptr{Cvoid}, v::Vector{Tuple{Symbol,String,Any}}, i::Int, shown::Bool=true)
	k, n, d = v[i]
	(shown && k === :image && _wants_u8_copy(d)) || return d
	J = _gmt_header_safe!(_stretch_to_u8(d))         # exactly the picture `_add_image_to_scene` drew
	v[i] = (k, n, J)
	fig = get(_FIGREG, scene, nothing)                # the figure's own object follows its registry row
	(fig isa QtImage && fig.I === d) && (_FIGREG[scene] = QtImage(fig.h, J))
	return J
end

# Canonical on-disk extension for each format code (kept in sync with the C++ dialog filters).
const _GRID_EXT = Dict("nc"=>".nc", "surfer"=>".grd", "gtiff"=>".tiff",
					   "jp2"=>".jp2", "erdas"=>".img", "envi"=>".hdr")
const _IMG_EXT  = Dict("gtiff"=>".tiff", "jp2"=>".jp2", "erdas"=>".img", "envi"=>".hdr",
					   "jpg"=>".jpg", "png"=>".png", "tif"=>".tiff", "bmp"=>".bmp")

# Append the format's canonical extension ONLY when the chosen name has NO extension at all (a bare
# name typed in the box). A name that already has one — an existing file picked in the dialog above
# all — is written exactly as given. Matching against a list of "known" extensions instead turned a
# picked `x.tiff` (not in the list) into `x.tiff.tif`.
function _ensure_ext(path::String, want::String, known)
	isempty(splitext(basename(path))[2]) ? String(path) * want : String(path)
end

# THE GeoTIFF creation options — every GeoTIFF iGMT writes through GDAL takes these, never a bare
# gdalwrite (which writes the raster UNCOMPRESSED: a three-band Landsat composite came out at its full
# raw size). DEFLATE, tiled, with the predictor that suits the data: horizontal differencing (2) for
# integer pixels, floating-point (3) for float grids. Any other format gets nothing (its driver has
# its own defaults).
function _gtiff_opts(path::AbstractString, T::Type)::Vector{String}
	lowercase(splitext(path)[2]) in (".tif", ".tiff") || return String[]
	return ["-co", "COMPRESS=DEFLATE", "-co", "PREDICTOR=$(T <: AbstractFloat ? 3 : 2)",
	        "-co", "TILED=YES", "-co", "BIGTIFF=IF_SAFER"]
end
_gtiff_opts(path::AbstractString, X::GMTgrid)  = _gtiff_opts(path, eltype(X.z))
_gtiff_opts(path::AbstractString, X::GMTimage) = _gtiff_opts(path, eltype(X.image))

# Write a grid: netCDF/Surfer via gmtwrite, everything else via GDAL (driver inferred from the ext).
function _save_grid(G, fmt::AbstractString, path::String)
	if (fmt == "nc")
		_gmtwrite(path, G)                 # netCDF (GMT's default grid format)
	elseif (fmt == "surfer")
		_gmtwrite(path * "=sf", G)         # Surfer 6 binary grid (GMT grid-format code =sf)
	else
		GMT.gdalwrite(path, G, _gtiff_opts(path, G))   # GeoTIFF / JPEG2000 / Erdas(HFA) / ENVI — driver by ext
	end
end

# Images always go through GDAL (GeoTIFF/JP2/Erdas/ENVI + generic jpg/png/tif/bmp; driver by ext).
#
# The buffer is written in the row order it REALLY has, decided by `_north_first` (drape.jl) — the
# SAME rule the display reads it with. gmtread's disk reader returns a row-major image top row first
# but labels it 'B' (bottom-first), and gdalwrite trusts the label: every dropped band, and every RGB
# composed from them, was saved upside down while the window showed it the right way up. The label
# is corrected for the write only (no copy of the pixels) and put back.
function _save_image(I, ::String, path::String)
	J   = _to_band_planar(I)                  # a pixel-interleaved image is de-interleaved first
	lay = J.layout
	rowmajor = length(lay) >= 2 && lay[2] == 'R'
	wrong = !isempty(lay) && (lay[1] == 'B') == _north_first(lay, rowmajor)
	wrong || return GMT.gdalwrite(path, J, _gtiff_opts(path, J))
	J.layout = string(lay[1] == 'B' ? 'T' : 'B', lay[2:end])
	try
		return GMT.gdalwrite(path, J, _gtiff_opts(path, J))
	finally
		J.layout = lay
	end
end

# An image in a VTK format (.vti, legacy .vtk): the image ITSELF at full resolution — never the viewer's
# screen texture, which is capped at kImageTexMax (10_geometry.cpp) and carries no georeference. Pixels
# go over in VTK's own order (row 0 = south, x fastest): a one-band image (grey, a Bool mask as 0/1) as
# one byte per pixel, anything else as RGB(A) through `_drape_buf`, the same packer the display uses.
# Points sit on the pixel centres of the image's own range.
function _save_image_vtk(I::GMTimage, fmt::AbstractString, path::String)
	one = ndims(I.image) == 2 || size(I.image, 3) == 1
	# the same test the display makes (`_grey_texture`, drape.jl): a Bool mask first — it carries a grey
	# palette, so the indexed check alone sent it to RGBA — and an index that IS its grey (a plain ramp)
	if one && (eltype(I.image) === Bool || !_img_is_indexed(I) || _grey_ramp_palette(I))
		S = I.image;  lay = I.layout
		rowmajor = length(lay) >= 2 && lay[2] == 'R'
		w, h = rowmajor ? (size(S, 1), size(S, 2)) : (size(S, 2), size(S, 1))
		pix = _pixaccess(S, lay, false, 1, rowmajor, w, h)
		nf  = _north_first(lay, rowmajor)
		buf = Vector{UInt8}(undef, w * h)
		Threads.@threads for r in 0:h-1                 # output row 0 = SOUTH
			lat = nf ? h - r : r + 1
			@inbounds for lon in 1:w
				buf[r * w + lon] = UInt8(clamp(pix(lat, lon, 1), 0, 255))
			end
		end
		nb = 1
	else
		buf, w, h, nb = _drape_buf(I)
	end
	pixreg = I.registration == 1
	dx = (I.range[2] - I.range[1]) / (pixreg ? w : max(w - 1, 1))
	dy = (I.range[4] - I.range[3]) / (pixreg ? h : max(h - 1, 1))
	ox = I.range[1] + (pixreg ? dx / 2 : 0.0)
	oy = I.range[3] + (pixreg ? dy / 2 : 0.0)
	ok = ccall(_fn(:gmtvtk_write_vtk_image), Cint,
	           (Cstring, Cstring, Ptr{UInt8}, Cint, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble),
	           path, String(fmt), buf, w, h, nb, ox, oy, dx, dy)
	ok == 1 || error("the VTK writer could not write $path")
	return path
end

# File > Save Image on a window showing a GRID: the picture that grid displays (`gmtvtk_grid_picture_h`
# — the viewer's own bake, CPT + shading, one pixel per node, first row north) as an RGB GMTimage on
# the grid's OWN geometry: its x/y vectors carry the registration, so the image lands on exactly the
# grid's nodes, with the grid's CRS.
function _grid_picture(scene::Ptr{Cvoid}, name::String, G)
	buf = Ref{Ptr{UInt8}}(C_NULL);  w = Ref{Cint}(0);  h = Ref{Cint}(0)
	ok = ccall(_fn(:gmtvtk_grid_picture_h), Cint, (Ptr{Cvoid}, Cstring, Ptr{Ptr{UInt8}}, Ptr{Cint}, Ptr{Cint}),
	           scene, name, buf, w, h)
	ok == 1 || error("This grid has no displayed picture to save")
	mat = try
		permutedims(unsafe_wrap(Array, buf[], (3, Int(w[]), Int(h[]))), (3, 2, 1))   # (row, col, band), owned
	finally
		ccall(_fn(:gmtvtk_free_rgb), Cvoid, (Ptr{UInt8},), buf[])
	end
	nx, ny = GMT.getsize(G)
	(size(mat, 2) == nx && size(mat, 1) == ny) ||
		error("Displayed picture is $(size(mat,2))x$(size(mat,1)), the grid is $(nx)x$(ny)")
	I = mat2img(mat; x=G.x, y=G.y, proj4=G.proj4, wkt=G.wkt)
	I.epsg = G.epsg
	return I
end

# C callback: req = "<kind>;<fmt>;<path>;<name>" (name optional/empty) for kind grid/image. Resolve
# the named scene object (or the primary), write it in the chosen format. Errors are reported in the
# Errors console.
function _on_save(scene::Ptr{Cvoid}, req::Cstring)::Cvoid
	kind = ""
	path = ""
	try
		s = unsafe_string(req)
		parts = split(s, ';', limit=4)
		length(parts) >= 3 || error("Save: malformed request '$s'")
		kind = strip(parts[1])
		fmt = String(strip(parts[2])); path = String(strip(parts[3]))
		name = length(parts) >= 4 ? String(strip(parts[4])) : ""
		isempty(path) && return
		if (kind == "grid")
			G = _find_object(scene, :grid, name)
			G === nothing && error("No grid to save in this window")
			path = _ensure_ext(path, get(_GRID_EXT, fmt, ".nc"), _GRID_EXT)
			_save_grid(G, fmt, path)
		elseif (kind == "image")
			I = _find_object(scene, :image, name)
			I === nothing && error("No image to save in this window")
			if startswith(fmt, "vtk_")                  # VTK ImageData / legacy: full resolution, georeferenced
				path = _ensure_ext(path, fmt == "vtk_vti" ? ".vti" : ".vtk", nothing)
				_save_image_vtk(I, fmt, path)
			else
				path = _ensure_ext(path, get(_IMG_EXT, fmt, ".tiff"), _IMG_EXT)
				_save_image(I, fmt, path)
			end
		elseif (kind == "gridimage")
			G = _find_object(scene, :grid, name)
			G === nothing && error("No grid to save in this window")
			path = _ensure_ext(path, get(_IMG_EXT, fmt, ".tiff"), _IMG_EXT)
			_save_image(_grid_picture(scene, name, G), fmt, path)
		elseif (kind == "mesh")
			# only the GLB comes here: the VTK mesh formats are written by the viewer itself
			fmt == "glb" || error("Save mesh: unknown format '$fmt'")
			fv = _find_object(scene, :mesh, name)
			fv === nothing && error("This mesh is not held by iGMT, so it cannot be written as GLB (save it as .vtp)")
			lowercase(splitext(path)[2]) == ".glb" || (path *= ".glb")
			_save_mesh_glb(fv, path)
		else
			error("Save: unknown kind '$kind'")
		end
		_viewer_log_info(scene, "Saved $kind -> $path")
	catch e
		_tool_failed(scene, "Save $kind", e)
	end
	return
end

# Build the C-callable pointer + register it. Lazy (first window) via _ensure_callbacks — the
# @cfunction is a thin invokelatest trampoline so it drags no GMT into compile.
function _register_save()
	fptr = @cfunction((s,c)->Base.invokelatest(_on_save,s,c), Cvoid, (Ptr{Cvoid}, Cstring))
	ccall(_fn(:gmtvtk_set_save_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# C callback for File > Save Screenshot GeoTIFF: `rgb` is a packed row-major RGB buffer (top row
# first, w*h*3 bytes) straight out of VTK's frame grab — no temp file, no PNG encode/decode. Valid
# only for the duration of this call, so wrap-then-copy immediately (`permutedims` below both
# reorders VTK's (band,col,row) memory layout into the (row,col,band) `mat2img` expects AND makes
# the owned copy). Builds the GMTimage in memory and writes the real GeoTIFF via GDAL.
function _on_save_geotiff(scene::Ptr{Cvoid}, rgb::Ptr{UInt8}, w::Cint, h::Cint, path::Cstring,
						  x0::Cdouble, x1::Cdouble, y0::Cdouble, y1::Cdouble,
						  proj4::Cstring, wkt::Cstring)::Cvoid
	outpath = ""
	try
		outpath = unsafe_string(path)
		view = unsafe_wrap(Array, rgb, (3, Int(w), Int(h)))   # (band, col, row), C memory, borrowed
		mat = permutedims(view, (3, 2, 1))                    # (row, col, band), owned copy
		Iout = mat2img(mat; x=[x0, x1], y=[y0, y1], proj4=unsafe_string(proj4), wkt=unsafe_string(wkt))
		GMT.gdalwrite(outpath, Iout, _gtiff_opts(outpath, Iout))
		_viewer_log_info(scene, "Saved geotiff -> $outpath")
	catch e
		_tool_failed(scene, "Save geotiff", e)
	end
	return
end

# Build the C-callable pointer + register it. Lazy (first window) via _ensure_callbacks — the
# @cfunction is a thin invokelatest trampoline so it drags no GMT into compile.
function _register_save_geotiff()
	fptr = @cfunction((sc,rgb,w,h,p,x0,x1,y0,y1,pj,wk)->Base.invokelatest(_on_save_geotiff,sc,rgb,w,h,p,x0,x1,y0,y1,pj,wk),
					   Cvoid, (Ptr{Cvoid}, Ptr{UInt8}, Cint, Cint, Cstring, Cdouble, Cdouble, Cdouble, Cdouble, Cstring, Cstring))
	ccall(_fn(:gmtvtk_set_save_geotiff_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# C callback: req = "<kind>;<name>" (kind = "grid" or "image"). Resolve the live scene object (same
# lookup as Save) and re-open it in a NEW iGMT window. Return 1 on success so the C++ side then
# removes it from the source window (= a MOVE); 0 on any failure leaves the source untouched.
function _on_move(scene::Ptr{Cvoid}, req::Cstring)::Cint
	kind = ""
	try
		parts = split(unsafe_string(req), ';', limit=2)
		kind = strip(parts[1])
		name = length(parts) >= 2 ? String(strip(parts[2])) : ""
		# A CUBE moves WHOLE: its row's grid is only the layer on show, so re-opening that grid moved one
		# frame. The new window opens the cube's own source through the open-a-file door every cube
		# takes (`_open_spec_into` -> `_on_3d_cube_dropped`): every layer, its slider, its range.
		cubes = get(_CUBES, scene, nothing)
		if kind == "grid" && cubes !== nothing && haskey(cubes, name)
			info = cubes[name].info
			h = ccall(_fn(:gmtvtk_open_empty), Ptr{Cvoid}, (Cstring,), name)
			h == C_NULL && error("could not open the window")
			_load_dialog_begin("Moving $(name)…")    # the open door's own busy notice
			try
				_open_spec_into(h, info.path, name, true; recent = "")
			finally
				_load_dialog_end()
			end
			_start_pump()
			return Cint(1)
		end
		if kind == "grid"
			G = _find_object(scene, :grid, name)
			G === nothing && error("No grid to move in this window")
			fig = _view_grid(G; title = isempty(name) ? "i'GMT" : name)
			# Carry the grid's NAME to the new window's base surface, so it keeps every name-driven
			# per-row option (a "layerN" blank grid keeps "Transplant 2nd grid…"). view_grid
			# opens the base unnamed ("Surface"); this relabels it without re-registering under the
			# name (base stays registered as "" — _on_nested_transplant's base/extra branch relies on that).
			isempty(name) || ccall(_fn(:gmtvtk_set_surface_name_h), Cvoid,
								   (Ptr{Cvoid}, Cstring), _fig_handle(fig), name)
		elseif kind == "image"
			# Same move, for an image row: the live GMTimage opens in a fresh window (iview keeps its
			# georeferencing), and its name rides along to the new window's image handle so every
			# name-driven per-row option follows it — exactly as the grid branch above does.
			I = _find_object(scene, :image, name)
			I === nothing && error("No image to move in this window")
			# iview_image_obj (NOT iview/view_image): it lands the image as a real ExtraObj with its
			# own Scene Objects row and properties menu, over a framed scaffold — an imageOnly surface
			# would arrive with no row at all. `name` IS the row label, so it rides along by itself.
			iview_image_obj(I, isempty(name) ? "Image" : name;
			                title = isempty(name) ? "i'GMT" : name)
		else
			error("Move: unknown kind '$kind'")
		end
		return Cint(1)
	catch e
		_tool_failed(scene, "Move to new window", e)
		return Cint(0)
	end
end

# C callback: a Scene Objects row was REMOVED (sceneRemoveExtraAt / sceneRemoveSurface, 50_scene.cpp).
# Drop the live GMTgrid/GMTimage held for it, so a deleted row can never be handed back by a later
# lookup. Without this the registry kept every deleted object alive and `_find_object`'s
# first-of-kind fallback happily returned one — e.g. the Adjust Contrast dialog histogramming the
# ORIGINAL image after the user had deleted its handle.
function _on_forget(scene::Ptr{Cvoid}, ckind::Cstring, cname::Cstring)::Cvoid
	try
		kind = Symbol(unsafe_string(ckind))
		if kind === :window
			_forget_window!(scene)
		else
			name = unsafe_string(cname)
			_release_removed!(scene, kind, name)	# BEFORE the row's data leaves _SCENE_OBJS
			_forget_object!(scene, kind, name)
			# a Base Map tile removed from the window may be added again
			haskey(_BASEMAP_LOADED, scene) && delete!(_BASEMAP_LOADED[scene], name)
			# ... and the open-once filter: with this row gone the file it came from may no longer be
			# displayed at all, and a file that is not displayed must be re-openable (dispatch.jl).
			_forget_file_element!(scene, name)
		end
	catch
	end
	return
end

# A ROW REMOVED FROM SCENE OBJECTS GIVES ITS MEMORY BACK. `_forget_object!` drops the row's own
# object, but a raster lives in more places than that, and each kept the whole thing alive after the
# user had deleted it (seen: VRT -> RGB -> Adjust Contrast -> remove every row, julia still 2.8 GB):
#   * `_IMG_ORIG`: the full-precision original of a >8-bit image (a 16-bit RGB is 6 bytes a pixel —
#     three times the 8-bit copy on screen);
#   * `_FIGREG`: a window's PRIMARY figure (QtFigure/QtImage) holds the base grid/image, so removing
#     the base row left it there; the window is now an empty launcher, and is registered as one;
#   * the Adjust Contrast / Binarize dialog states (`_ENHSTATE`/`_BINSTATE`): each holds its source at
#     full precision (Binarize also a grey copy, the mask and its undo) for as long as the dialog
#     lives — parked included. With the source gone the state has nothing to work on; dropping it
#     makes the dialog say so instead of operating on a deleted image;
#   * `_BANDS_MEM`: bands taken from images already in the window are references to those images.
# Only PURE JULIA copies are dropped here — never a buffer a ccall still points at (grid buffers are
# pinned separately by `_on_grid_pin`, and released by their own GridZ handle).
# Then ONE full collection, deferred to the event loop (never inside the C++ teardown that called
# us) and coalesced, so "remove twenty rows" is one GC, not twenty: without it the freed gigabytes
# stay in Julia's heap until some later allocation happens to trigger a collection.
const _RELEASE_GC_PENDING = Ref(false)

# GMT.jl's gdaltranslate/gdalwarp (and gdalread through them) write their result to GDAL's in-memory
# file "/vsimem/tmp" and never unlink it: the LAST raster read — a whole 16-bit band, 121 MB on a
# Landsat scene — stays inside GDAL for the life of the process (measured: GDAL's block cache 0, no
# dataset open, and only GDALDestroyDriverManager gave the memory back). The result was already copied
# into a Julia array, so the file is dead weight. Unlinking an in-memory file someone still has open is
# safe: /vsimem/ content lives until its last handle closes. Only GMT.jl's default name and its
# sidecars ("tmp.IMD", "tmp.aux.xml", ...) are touched — every /vsimem/ file iGMT itself creates has a
# name of its own (emodnet.jl, bandslist.jl, gmtscript.jl).
function _vsimem_tmp_purge()
	try
		p = ccall((:VSIReadDir, GMT.libgdal), Ptr{Ptr{UInt8}}, (Cstring,), "/vsimem/")
		p == C_NULL && return
		names = String[]
		i = 1
		while (q = unsafe_load(p, i)) != C_NULL
			push!(names, unsafe_string(q));  i += 1
		end
		ccall((:CSLDestroy, GMT.libgdal), Cvoid, (Ptr{Ptr{UInt8}},), p)
		for nm in names
			(nm == "tmp" || startswith(nm, "tmp.")) || continue
			ccall((:VSIUnlink, GMT.libgdal), Cint, (Cstring,), "/vsimem/" * nm)
		end
	catch e
		@debug "could not purge /vsimem/tmp" exception = (e,)
	end
	return
end
function _release_removed!(scene::Ptr{Cvoid}, kind::Symbol, name::AbstractString)
	(kind === :image || kind === :grid || kind === :mesh) || return
	gone = Any[]
	v = get(_SCENE_OBJS, scene, nothing)
	v !== nothing && for t in v
		(t[1] === kind && t[2] == name) && push!(gone, t[3])
	end
	if kind === :image
		d = get(_IMG_ORIG, scene, nothing)
		if d !== nothing
			o = pop!(d, String(name), nothing)
			o !== nothing && push!(gone, o)
			isempty(d) && delete!(_IMG_ORIG, scene)
		end
	end
	# The primary: an unnamed base, the row the viewer calls its base, or the figure's own object
	# among the row's data.
	isbase = isempty(name) ||
	         name == unsafe_string(ccall(_fn(:gmtvtk_base_name_h), Cstring, (Ptr{Cvoid},), scene))
	fig = get(_FIGREG, scene, nothing)
	if (fig isa QtFigure || fig isa QtImage) && fig.h == scene
		figdata = fig isa QtFigure ? fig.G : fig.I
		isbase = isbase || any(x -> x === figdata, gone)
		isbase && (_FIGREG[scene] = QtEmpty(scene))
	end
	# Dialog states are keyed by DIALOG pointer (see _forget_window!): select by the scene and source
	# they record, never by key.
	for reg in (_ENHSTATE, _BINSTATE)
		for (dlg, st) in collect(reg)
			st.scene == scene || continue
			(st.srcname == name || (isempty(st.srcname) && isbase) || any(x -> x === st.I, gone)) &&
				delete!(reg, dlg)
		end
	end
	M = get(_BANDS_MEM, scene, nothing)
	if M !== nothing && any(I -> any(x -> x === I, gone), M)
		delete!(_BANDS_MEM, scene)
		info = get(_BANDS_INFO, scene, nothing)
		(info !== nothing && isempty(info.path)) && delete!(_BANDS_INFO, scene)
	end
	_vsimem_tmp_purge()
	if !_RELEASE_GC_PENDING[]
		_RELEASE_GC_PENDING[] = true
		@async begin
			sleep(0.2)
			_RELEASE_GC_PENDING[] = false
			GC.gc(true)
		end
	end
	return
end

# The window itself is gone (kind "window" on the same callback, fired from the QMainWindow's
# `destroyed` handler in 70_window.cpp): drop EVERY per-window registry entry keyed on that Scene*.
#
# This is not housekeeping, it is correctness. The allocator hands the SAME address to the next
# window opened, so a stale entry is not a leak — it is a GHOST the new window inherits: with the
# old rows still in `_SCENE_OBJS`, `_find_object`'s first-of-kind fallback answered "this window's
# grid" with a grid from a window the user closed long ago (seen live: a reprojection warped the
# ghost instead of the grid on screen).
#
# ONLY dictionaries keyed by the Scene* belong here. A dictionary keyed by a DIALOG pointer
# (_BINSTATE, _ENHSTATE) or by a gmtedit window (_GE_REG/_GE_HDR/_GE_VARS/_GE_PARENT) must never be
# added: pointer reuse cuts both ways, and a scene address can equal a live dialog's address —
# purging those here would delete the state of a dialog that is still open.
#
# …and only dictionaries whose values are PURE JULIA DATA — which is why this list is FOUR entries
# and not every per-window registry in the package. A window's death is not a licence to free
# everything keyed on it: several of these registries hold buffers that were handed to VTK/Qt
# WITHOUT a copy (`_CURTAIN_IMG`'s curtain-texture bytes are the clearest case), and dropping
# Julia's last reference lets the GC reclaim memory the C++ side still points at. That does not
# fault where it happens — it faults later, somewhere unrelated: bisected 2026-08-08 to an
# EXCEPTION_ACCESS_VIOLATION several GUI test items after the window closed. Those buffers belong to
# the actor that took them and are released with it, never on a blanket purge.
#
# The KEYSPACE has to be exclusively Scene*, too. `_FIGREG` is the counter-example: it is keyed by
# WINDOW HANDLE and an X,Y plot window is in there under its own XYPlot*, so purging it by a dead
# viewer's address deletes whatever now lives at that address — seen live as an X,Y plot losing its
# host-side mirror mid-test, which then re-registered empty and lost its series.
#
# So: before adding a dictionary here, ask what its VALUES are and what its KEYS are. Anything a
# ccall has taken a pointer into stays out; anything keyed by something other than a Scene* stays
# out. The three below are the ones that actually caused ghosts — `_SCENE_OBJS` above all, where a
# reprojection warped a closed window's grid — and they hold nothing C++ can reach.
function _forget_window!(scene::Ptr{Cvoid})
	scene == C_NULL && return
	# _MECA_TABLE: pure Julia matrices built by _focal_plot, never handed to a ccall — safe to purge
	# by the rule stated above (Scene*-keyed, no buffer C++ still points at).
	for d in (_SCENE_OBJS, _IMG_ORIG, _SESSION_LOG, _MECA_TABLE, _AQUA_XWIN, _BM1_LEVELS, _HYDRO_RIVERS,
	          _BAND_DERIVED)                 # names only: nothing C++ points into
		delete!(d, scene)
	end
	delete!(_BM1_SCENES, scene)          # a Set, not a Dict -- same purge, its own call
	# THE CUBES. Left behind, the next window opened at the same address held a closed window's cubes as
	# its own — the point series, the grid calculator and the slider saw ghost cubes beside the real ones
	# (each cube its own, never another window's). A cube's layer views ALIAS its RAM cube with no copy
	# and the viewer may still hold a pin on one while this window is torn down, so the cubes are RETIRED
	# here (kept referenced) and only let go at the NEXT window's death, when this window is long gone.
	empty!(_CUBES_RETIRED)
	reg = pop!(_CUBES, scene, nothing)
	reg === nothing || append!(_CUBES_RETIRED, values(reg))
	for k in collect(keys(_CUBE_IMAGES))
		k[1] == scene && push!(_CUBES_RETIRED, pop!(_CUBE_IMAGES, k))
	end
	delete!(_CUBE_ACTIVE, scene)
	# THE CLOSED VIEWER'S OWN FIGURE in `_FIGREG` -- and ONLY that: a viewer figure whose own handle is
	# this window. The keyspace rule above still holds (an X,Y plot is registered under its own XYPlot*
	# and is never touched here), and this callback runs while the dying window still owns its address,
	# so nothing new can live there yet. Left in, the figure kept its grid alive for the rest of the
	# session: a closed Landsat-size temperature window held 231 MB (measured 2026-11-13). Its buffers
	# are not the C++ side's: every grid is copied there (gridCopyToCM), never pointed into.
	fig = get(_FIGREG, scene, nothing)
	(fig isa Union{QtFigure,QtPoints,QtFV,QtImage,QtEmpty} && getfield(fig, :h) == scene) && delete!(_FIGREG, scene)
	# THE BASE MAP TILES ALREADY ON THE WINDOW (basemap.jl's "already here -> ignore"). Pure Julia
	# strings. Left behind, the next window opened at the same address took a closed window's tiles for
	# its own and silently refused to add them (test-scene-gui.jl "basemap on populated window", after
	# "basemap on empty launcher" closed its window).
	delete!(_BASEMAP_LOADED, scene)
	# THE TSUNAMI STATE. Pure Julia data (every buffer it hands the viewer is copied there:
	# gmtvtk_aqua_set_bathy_h -> gridCopyToCM, the layer pushes likewise). Left behind, a new window
	# opened at the same address — the off-screen staging windows above all — was taken for that dead
	# tank: `_on_hillshade` saw `haskey(_AQUA, scene)` and lit the staging window's grids with the
	# closed file's state.
	delete!(_AQUA, scene)
	# THE TWO WINDOWS AQUAMOTO HOLDS BY POINTER. The off-screen staging window goes with the last real
	# window (70_window.cpp), and the "Water side"/"Land side" popup goes whenever the user closes it —
	# either way the Ref here would keep pointing at a freed Scene, and the next build would hand that
	# address to `gmtvtk_close`. The window's own death is what clears it, so there is no stale handle
	# to guess about. The staging window's caches describe what STOOD IN IT, so they go with it.
	scene == _AQUA_STAGE_WIN[] && _aqua_stage_forget!()
	scene == _AQUA_POPUP_WIN[] && (_AQUA_POPUP_WIN[] = C_NULL)
	# …and the SEA-BED staging window, which was never cleared: the next render would have handed a
	# freed Scene to `_on_hillshade`. Its caches describe what stood in it, so they go with it.
	if scene == _AQUA_BATHY_WIN[]
		_AQUA_BATHY_WIN[] = C_NULL;  _AQUA_BATHY_LOADED[] = nothing;  _AQUA_BATHY_SHOT[] = nothing
	end
	return
end

function _register_forget()
	fptr = @cfunction((s, k, n) -> Base.invokelatest(_on_forget, s, k, n), Cvoid,
	                  (Ptr{Cvoid}, Cstring, Cstring))
	ccall(_fn(:gmtvtk_set_forget_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# Build the C-callable pointer + register it. Lazy (first window) via _ensure_callbacks — the
# @cfunction is a thin invokelatest trampoline so it drags no GMT into compile.
function _register_move()
	fptr = @cfunction((s,c)->Base.invokelatest(_on_move,s,c), Cint, (Ptr{Cvoid}, Cstring))
	ccall(_fn(:gmtvtk_set_move_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# ── "Auto histogram stretch" image handle -> new percentile-stretched 8-bit image ────────────────
# A non-8-bit dropped image (e.g. a 16-bit satellite band) is shown as a fast linear MIN-MAX 8-bit
# copy (drop.jl `_stretch_to_u8`). Its full-precision original is stashed here, per window/name, so
# the row's "Auto histogram stretch" handle can build a NEW image with GMT's percentile histogram
# stretch (`mat2img(I; stretch=true)` -> find_histo_limits), which usually gives much better contrast
# than a full-range min-max map. Only populated for images that actually needed conversion.
const _IMG_ORIG = Dict{Ptr{Cvoid}, Dict{String, GMTimage}}()

# Stashing one also TELLS the viewer, because "Auto histogram stretch (new image)" is offered only by
# an image that has a wider source to re-derive from — the handle menu asks the scene, not Julia.
function _remember_img_orig!(scene::Ptr{Cvoid}, name::String, I::GMTimage)
	scene == C_NULL && return I
	get!(() -> Dict{String,GMTimage}(), _IMG_ORIG, scene)[name] = I
	ccall(_fn(:gmtvtk_image_set_has_orig_h), Cvoid, (Ptr{Cvoid}, Cstring, Cint), scene, name, Cint(1))
	return I
end

# C callback: req = "image;<name>". Look up the stashed full-precision source (fall back to the live
# scene image if none), histogram-stretch it to 8-bit, and REPLACE the displayed image with it, in
# place, under the same name (user order, 2026-11-12: no new row). The stashed original is left
# alone, so a second stretch starts from full precision again. Errors go to the Errors console.
function _on_img_stretch(scene::Ptr{Cvoid}, req::Cstring)::Cvoid
	name = ""
	try
		parts = split(unsafe_string(req), ';', limit=2)
		name = length(parts) >= 2 ? String(strip(parts[2])) : ""
		# The object on screen (8-bit display copy); "" = the window's primary image, under its own name.
		key, Idisp = isempty(name) ? _displayed_image(scene) : (name, _find_object(scene, :image, name))
		(Idisp isa GMTimage) || error("No image named '$name' to stretch")
		d = get(_IMG_ORIG, scene, nothing)
		Isrc = (d === nothing) ? nothing : get(d, key, nothing)
		(Isrc === nothing) && (Isrc = Idisp)              # no wider original: the image itself
		_img_stretch_replace!(Idisp, Isrc)
		_update_image_pixels!(scene, name, Idisp) || error("the viewer has no image named '$name' to redraw")
		_viewer_log_info(scene, "Histogram-stretched image '$name'")
	catch e
		_tool_failed(scene, "Stretch image", e)
	end
	return
end

# THE auto histogram stretch, in place: stretch `Isrc` to 8-bit and write the result into `Idisp` (the
# displayed object — the viewer's registry, Save… and Save Session all hold that very object, so they
# see the stretch without being told, as Image Flip does). Only the pixels and their layout change;
# the georef is untouched. `Isrc` may be `Idisp` itself (an 8-bit image with no wider original).
# TWO sources, ONE entry: `mat2img(; stretch=true)` is a UInt16-only path (it returns an 8-bit image
# untouched), so an 8-bit image gets the SAME auto contrast stretch the Adjust Contrast dialog's
# "Contrast Stretch" applies — `_enh_auto_stretch`, the ported stretchlim + imadjust.
function _img_stretch_replace!(Idisp::GMTimage, Isrc::GMTimage)
	Istr = eltype(Isrc.image) == UInt16 ?
	       GMT.mat2img(Isrc; stretch=true) :                 # percentile histogram stretch -> 8-bit
	       _enh_auto_stretch(_to_band_planar(Isrc))          # 8-bit: Mirone's 1% stretchlim + imadjust
	(eltype(Istr.image) == eltype(Idisp.image) && ndims(Istr.image) == ndims(Idisp.image)) ||
		error("stretch gave a $(typeof(Istr.image)) for a $(typeof(Idisp.image)) image")
	Idisp.image  = Istr.image
	Idisp.layout = Istr.layout
	return Idisp
end

# Land a DERIVED image (any "compute X from Y" image result — contrast/decorrelation stretch, auto
# histogram stretch, …) in the window it came from, obeying SACRED_LAW.md's derived-variable display
# law in ONE place: a new row under a descriptive name, CHECKED, every other image UNCHECKED, Scene
# Objects unfolded. Re-running under the same name replaces the earlier result instead of piling up.
function _commit_derived_image!(scene::Ptr{Cvoid}, Iout::GMTimage, name::String)
	ccall(_fn(:gmtvtk_remove_image_h), Cint, (Ptr{Cvoid}, Cstring), scene, name)
	_forget_object!(scene, :image, name)
	_add_image_to_scene(scene, Iout, name; promote=false)
	_adopt_derived!(scene, name, Iout)     # the ONE derived-variable transition (grid.jl)
	return
end

# A MASK IS A BOOLEAN IMAGE: every pixel 0 or 1, element type Bool. Every tool that produces one
# (Grid calculator logical expression, Binarize, Flood fill, Classification "as mask", a Bool grid put
# into a window from the Workspace) lands it HERE, never as a 0/255 picture. `_bool_mask` turns a
# tool's 0/non-0 image into one (same buffer order, same georef: `mat2img(mat, M)` copies M's layout).
_bool_mask(M::GMTimage{Bool})::GMTimage{Bool} = M
_bool_mask(M::GMTimage)::GMTimage{Bool} = GMT.mat2img(map(!=(zero(eltype(M.image))), M.image), M)

# THE door for a mask: the derived-image door above (or, in a window with nothing in it yet, the same
# add + transition with the window promoted), then the row's object put back to the Bool mask. The
# image add draws anything wider than 8 bits from an 8-bit copy and registers THAT copy as the row's
# object, keeping the original aside as a source to re-stretch -- right for a 16-bit band, wrong for a
# mask: Save, the Workspace, the Grid calculator and every image tool would get 0/255 bytes, and true/
# false has no histogram to stretch. The readout gets the 0/1 values from the add itself.
function _commit_mask!(scene::Ptr{Cvoid}, M::GMTimage, name::String)::Cint
	I = _bool_mask(M)
	if ccall(_fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), scene) != 0
		_commit_derived_image!(scene, I, name)
	else
		_add_image_to_scene(scene, I, name; promote=true) ||
			(_viewer_log_error(scene, "$name: window closed, mask not added"); return Cint(0))
		_adopt_derived!(scene, name, I)
	end
	_forget_object!(scene, :image, name)
	_remember_object!(scene, :image, name, I)
	origs = get(_IMG_ORIG, scene, nothing)
	origs === nothing || delete!(origs, name)
	ccall(_fn(:gmtvtk_image_set_has_orig_h), Cvoid, (Ptr{Cvoid}, Cstring, Cint), scene, name, Cint(0))
	return Cint(1)
end

function _register_img_stretch()
	fptr = @cfunction((s,c)->Base.invokelatest(_on_img_stretch,s,c), Cvoid, (Ptr{Cvoid}, Cstring))
	ccall(_fn(:gmtvtk_set_img_stretch_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end
