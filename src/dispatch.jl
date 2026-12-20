# iview front-door dispatcher — single entry over the qtvtk viewers (mirrors GMTF3D iview,
# minus the f3d-only view_lines / view_image, which the self-contained viewer has no standalone
# window for) — plus the built-in synthetic demo.

const _POLY2FV_KW = (:cmap, :zscale, :vfrac, :vexag, :isgeog, :ncolor, :triangulate)
_merge_points(D) = (length(D) == 1) ? D[1] : GMT.mat2ds(reduce(vcat, (d.data for d in D)))

# A plain X,Y curve table: exactly 2 columns, NOT geographic, not a closed polygon. Such a dataset
# has no natural home on the 3-D map (a 2-col line even errors there), so the front door sends it to
# the standalone X,Y plot tool. 3-col / geographic data keeps the 3-D map path.
function _is_xy_table(D::GMTdataset)
	size(D.data, 2) == 2 || return false
	_isgeog(D) == 0      || return false       # _isgeog (drop.jl): 1 = geographic
	return _ds_kind(D) !== :polys
end

# WKB geometry code -> kind (strip 25D flag bit + fold Z/ZM thousands). 1/4=point, 2/5=line, 3/6=poly.
_geom_kind(g::Integer) = (c = (g & 0x7fffffff) % 1000;
	c in (1, 4) ? :points : c in (2, 5) ? :lines : c in (3, 6) ? :polys : :unknown)

# Resolve a dataset to :points / :lines / :polys (prefer stored geometry; else closure heuristic).
function _ds_kind(D::GMTdataset)
	k = _geom_kind(Int(D.geom))
	(k === :unknown) || return k
	(size(D.data, 1) >= 4 && @views D.data[1, 1:2] == D.data[end, 1:2]) ? :polys : :points
end

# ── iview typed in a window's own Julia Console lands IN THAT WINDOW ─────────────────────────────
# A grid or image `iview`ed from the console of an iGMT window goes into that window, not a new one,
# when the window is EMPTY or already shows data in the SAME referencing system (user's order,
# 2026-12-02, met in the Seismic stations tutorial: `iview(G)` in a launcher's console opened a second
# window). It enters through the door a dropped file uses -- `_drop_into` + `_adopt_new_element` -- so
# it is promoted into an empty window, or becomes a new layer with its OWN axes (SACRED_LAW.md
# raster-own-axes law). Another system, or keyword options (which only the window builders take), and
# it opens its own window as before. `_CONSOLE_SCENE` is set by the console for a TYPED command only
# (console.jl), so code a tool runs through the console never lands anywhere new.
const _CONSOLE_SCENE = Ref{Ptr{Cvoid}}(C_NULL)

# A raster's own system: its proj4/WKT/EPSG; lon/lat when it says it is geographic; else "" (nobody's).
function _raster_srs(X)::String
	s = !isempty(X.proj4) ? X.proj4 : !isempty(X.wkt) ? X.wkt : X.epsg != 0 ? "EPSG:$(X.epsg)" : ""
	!isempty(s) && return s
	return (hasproperty(X, :geog) && X.geog > 0) ? _LONLAT : ""
end

function _into_console_window(X, kwargs)
	scene = _CONSOLE_SCENE[]
	(scene == C_NULL || !isempty(kwargs)) && return nothing
	ccall(_fn(:gmtvtk_is_alive), Cint, (Ptr{Cvoid},), scene) == 0 && return nothing
	fig = something(get(_FIGREG, scene, nothing), QtEmpty(scene))   # the window's own handle, as viz() gave it
	empty = _rs_empty(scene)
	empty || _same_srs(_window_srs(scene), _raster_srs(X)) || return nothing
	t = strip(String(X.title))
	name = _unique_object_name(scene, isempty(t) ? (X isa GMTgrid ? "Grid" : "Image") : t)
	_drop_into(scene, X, name; promote = empty) === false && return nothing
	_adopt_new_element(scene, name, X)
	return fig
end

"""
	viz(x; kwargs...)   # alias: iview

GMT.jl's `viz`, shown in iGMT's interactive Qt + VTK viewer (a live window, not a static figure).
`x` may be:
- a `GMTgrid`           -> a 3-D surface (keywords `cmap`, `drape`, `outside`, `vcurtain`, `title`, `geographic`, ...)
- a `GMTimage`          -> a flat plane, top-down map
- a `GMTfv`             -> a solid / mesh (faceted z-colour + matching colorbar; `color=:explicit` for baked colours)
- a `GMTdataset` / `Vector{GMTdataset}` -> points -> a point cloud; polygons -> a mesh (`poly2fv`); a plain
  2-column table -> the X,Y plot ([`plot`](@ref))
- a matrix              -> a grid (`GMT.mat2grid`)
- a `String`            -> `"grid"`/`"peaks"` demo or a data file; else a named solid from SOLIDS
- any type with an [`iview_recipe`](@ref)

A GMT.jl keyword the viewer cannot honour (`shade`, `coast`, ...) is an error that names it; use
`GMT.viz` for a static figure. With **no argument**, `viz()` opens an empty drag-and-drop launcher
window: drop a grid / image / table file (anything `GMT.gmtread` reads) onto it — or onto any open
viewer window — to open it in a new window.

E.g. `viz("torus")`, `viz(GMT.peaks())`, `viz(poly_dataset)`, `viz(torus(R=6))`, `viz()`.
Line geometry has no standalone window here — overlay it on a grid with [`add!`](@ref) instead.
"""
function viz(G::GMTgrid; kwargs...)
	ndims(G.z) == 3 && return _view_cube(G; kwargs...)     # a cube: its own door, the one a computed (RAM) cube uses
	f = _into_console_window(G, kwargs)                    # typed in a window's console: that window
	f === nothing || return f
	_kwcheck(:viz, _view_grid, Tuple{GMTgrid}, kwargs)
	return _view_grid(G; kwargs...)
end

# A 3-D cube held in memory (a GMTgrid with ndims(z) == 3): the SAME door a computed cube goes through
# (`_open_ram_cube!`, as the HLS tool does) -- one layer per z-level and the layer slider. It becomes the
# base of an empty window: the console's own when it is empty, else a new one. `title` names it.
function _view_cube(G::GMTgrid; title::AbstractString="", kwargs...)
	isempty(kwargs) || error("viz: a 3-D cube takes only `title` (got $(join(keys(kwargs), ", ")))")
	size(G.z, 3) > 1 || error("viz: the cube has a single layer; give a 2-D grid")
	scene = _CONSOLE_SCENE[]
	(scene != C_NULL && ccall(_fn(:gmtvtk_is_alive), Cint, (Ptr{Cvoid},), scene) != 0 && _rs_empty(scene)) ||
		(scene = getfield(viz(), :h))                      # no empty console window: a new launcher
	t = strip(first(split(!isempty(title) ? String(title) : String(G.title), '\0'; keepempty=true)))   # header title = fixed buffer, NUL-padded
	name = _unique_object_name(scene, isempty(t) ? "Cube" : t)
	_open_ram_cube!(scene, G, name, true)
	_unshade_grid!(scene, "")                              # "" = the window's base: the cube just opened
	return something(get(_FIGREG, scene, nothing), QtEmpty(scene))
end

viz(fv::GMTfv; kwargs...) =(_kwcheck(:viz, _view_fv, Tuple{GMTfv}, kwargs); _view_fv(fv; kwargs...))   # color=true -> faceted z + matching bar

function viz(I::GMTimage; kwargs...)                     # bare image -> flat top-down map
	f = _into_console_window(I, kwargs)                    # typed in a window's console: that window
	f === nothing || return f
	_kwcheck(:viz, _view_image, Tuple{GMTimage}, kwargs)
	return _view_image(I; kwargs...)
end

# `xy` forces the routing: xy=true -> X,Y tool, xy=false -> the 3-D map path; the default (nothing)
# auto-routes a plain 2-col non-geographic table to the X,Y tool (see _is_xy_table).
function viz(D::GMTdataset; xy=nothing, kwargs...)
	(xy === true || (xy === nothing && _is_xy_table(D))) && return plot(D; kwargs...)
	k = _ds_kind(D)
	(k === :points) && return (_kwcheck(:viz, _view_points, Tuple{GMTdataset}, kwargs); _view_points(D; kwargs...))
	(k === :lines)  && error("viz: standalone line viewing is not available in the Qt+VTK viewer; overlay lines on a grid with add!(fig, D), or open it in the X,Y plot tool with plot(D)")
	pk = filter(p -> p.first in _POLY2FV_KW, kwargs)        # polys -> mesh
	vk = filter(p -> !(p.first in _POLY2FV_KW), kwargs)
	_kwcheck(:viz, _view_fv, Tuple{GMTfv}, vk)
	return _view_fv(poly2fv([D]; pk...); vk...)
end

function viz(D::Vector{<:GMTdataset}; xy=nothing, kwargs...)
	isempty(D) && error("empty GMTdataset vector")
	(xy === true || (xy === nothing && _is_xy_table(D[1]))) && return plot(D; kwargs...)
	k = _ds_kind(D[1])
	(k === :points) && return (_kwcheck(:viz, _view_points, Tuple{GMTdataset}, kwargs); _view_points(_merge_points(D); kwargs...))
	(k === :lines)  && error("viz: standalone line viewing is not available in the Qt+VTK viewer; overlay lines on a grid with add!(fig, D), or open it in the X,Y plot tool with plot(D)")
	pk = filter(p -> p.first in _POLY2FV_KW, kwargs)
	vk = filter(p -> !(p.first in _POLY2FV_KW), kwargs)
	_kwcheck(:viz, _view_fv, Tuple{GMTfv}, vk)
	return _view_fv(poly2fv(D; pk...); vk...)
end

# A matrix is a grid (GMT.mat2grid), unless its type has an iview_recipe (recipes.jl): a foreign
# matrix-like type (a package's 2-D array with coordinates of its own) would otherwise never reach it.
# mat2grid takes a real Array only, so a view / transpose / foreign matrix is copied to one first.
viz(M::AbstractMatrix{<:Real}; kwargs...) =
	_has_recipe(M) ? _iview_recipe(iview_recipe(M), values(kwargs), typeof(M)) :
	                 _view_grid(GMT.mat2grid(M isa Array ? M : Matrix(M)); kwargs...)

function viz(name::AbstractString; kwargs...)
	lname = lowercase(String(name))
	(lname in ("grid", "peaks")) && return _view_grid(GMT.peaks(); kwargs...)
	# A real file -> read it (gmtread auto-detects format), record it in the Recent Files list,
	# and dispatch by the returned type (grid -> view_grid, image -> view_image, dataset -> points/fv).
	if isfile(name)
		# PostScript is a page, shown by Ghostscript in GSview (gsview.jl), not data for a 3-D window.
		lowercase(splitext(name)[2]) in (".ps", ".eps") && return gsview(String(name))
		# Never open the same file twice: if it is already shown in a live window, raise that
		# window and silently ignore this (and every later) request for the same path.
		_open_window_for(name) != C_NULL && return nothing
		# The dialog goes up BEFORE gmtread: on the first open that read is itself a big slice of the
		# wait (Julia compiles the whole read path). view_grid's own begin/end nests inside this one.
		_load_dialog_begin("Opening $(basename(name))…")
		data = try _gmtread_trb(name) catch e; _load_dialog_end(); rethrow(e) end   # grids come in "TRB" -- no transposition anywhere
		_record_recent(name, data)
		# Titlebar shows which file is loaded, unless the caller already asked for a specific title.
		kw = merge((; title="i'GMT -- $(basename(name))"), NamedTuple(kwargs))
		fig = try viz(data; kw...) finally _load_dialog_end() end
		# The open-once dedup is keyed on the 3-D Scene* alive/raise C API; an X,Y plot window uses a
		# different handle type, so don't register it there (a repeat open just makes a 2nd window).
		# The element name is "" here: iview's view_grid/view_image build the window's PRIMARY surface,
		# which carries no Scene Objects label of its own (`_remember_object!(h, :grid, "", G)`, grid.jl)
		# — and "" is exactly what the forget callback reports when that row is removed.
		fig isa QtXYPlot || _mark_file_open(name, _fig_handle(fig), "")
		return fig
	end
	return _view_fv(name; kwargs...)        # named solid -> the SOLIDS dispatch above
end

# Files currently shown in a live viewer window: abspath => (the window's C handle, the Scene Objects
# element names that open created). Used to refuse opening the same file twice (raise the existing
# window instead).
#
# An entry stands only while the window is alive AND at least one of its elements is still there. The
# names are what makes the second half possible: removing a row fires the forget callback
# (`_on_forget` -> `_forget_file_element!`), which strikes that name off and drops the entry when the
# last one goes. Without them the filter asked only "is the window alive?", so deleting a grid through
# its own handle and re-opening its file was SILENTLY IGNORED — the window was still there, the check
# passed, and the user got nothing back.
const _OPEN_FILES = Dict{String,Tuple{Ptr{Cvoid},Set{String}}}()

_filekey(path::AbstractString) = try abspath(String(path)) catch; String(path) end

# If `path` is already shown in a live window, raise that window and return its handle; else C_NULL
# (pruning a stale entry whose window has since closed).
function _open_window_for(path::AbstractString)::Ptr{Cvoid}
	key = _filekey(path)
	e = get(_OPEN_FILES, key, nothing)
	e === nothing && return C_NULL
	if ccall(_fn(:gmtvtk_is_alive), Cint, (Ptr{Cvoid},), e[1]) != 0
		# The window is alive — but that is only half the question. What must be true to refuse a
		# re-open is that the FILE IS STILL DISPLAYED, so ask the viewer whether any element this open
		# created is still there (ground truth off the live scene, not a Julia-side registry that only
		# knows what it remembers being added). Deleting a grid through its own handle and loading its
		# file again used to be silently ignored for exactly this reason.
		if any(n -> ccall(_fn(:gmtvtk_has_element_h), Cint, (Ptr{Cvoid}, Cstring), e[1], n) != 0, e[2])
			ccall(_fn(:gmtvtk_raise), Cvoid, (Ptr{Cvoid},), e[1])
			return e[1]
		end
	end
	delete!(_OPEN_FILES, key)
	return C_NULL
end

# Remember that `path` is now shown in window `handle` as the Scene Objects element(s) `names` (so a
# repeat open is ignored for as long as they are on screen).
_mark_file_open(path::AbstractString, handle::Ptr{Cvoid}, name::String) =
	_mark_file_open(path, handle, [name])
function _mark_file_open(path::AbstractString, handle::Ptr{Cvoid}, names::Vector{String})
	# No names offered means nothing could ever strike the entry off — the old window-alive-only filter,
	# back again for that one file. Fall back to the name every open path gives an element it did not
	# name otherwise: the file's own basename.
	nm = isempty(names) ? [basename(String(path))] : names
	_OPEN_FILES[_filekey(path)] = (handle, Set{String}(nm))
	return nothing
end

# A Scene Objects row was removed (the forget callback, savefile.jl): strike it off every open-file
# entry belonging to that window, and drop the entry once its last element is gone — the file is no
# longer displayed, so opening it again must WORK, not be swallowed by the duplicate filter.
function _forget_file_element!(handle::Ptr{Cvoid}, name::String)
	for k in collect(keys(_OPEN_FILES))          # copy: the loop deletes
		e = _OPEN_FILES[k]
		e[1] === handle || continue
		delete!(e[2], name)
		isempty(e[2]) && delete!(_OPEN_FILES, k)
	end
	return nothing
end

# Reverse lookup: the source file path a live window was opened from (empty if it wasn't opened
# from a file, e.g. a computed/Okada grid, or a demo). Used by NSWING to default its output Name
# stem beside the bathymetry grid's own file.
function _path_for_handle(h::Ptr{Cvoid})::String
	for (k, v) in _OPEN_FILES
		v[1] === h && return k
	end
	return ""
end

# Push a just-opened file onto the viewer's persistent Recent Files list (File > Recent Files),
# tagged by category (0 = grid, 1 = image, 2 = dataset/fv) so the menu can group it. Best-effort:
# a missing DLL symbol or bad path never blocks the open.
function _record_recent(path::AbstractString, data)
	cat = data isa GMTgrid  ? 0 :
	      data isa GMTimage ? 1 :
	      (data isa GMTdataset || data isa AbstractVector{<:GMTdataset} || data isa GMTfv) ? 2 : -1
	cat < 0 && return nothing
	try
		ccall(_fn(:gmtvtk_add_recent), Cvoid, (Cstring, Cint), abspath(String(path)), cat)
	catch
	end
	return nothing
end

"Show the built-in synthetic demo surface (no grid needed)."
function view_demo()
	ccall(_fn(:gmtvtk_view_demo), Cvoid, ())
	_start_pump()
	return nothing
end
