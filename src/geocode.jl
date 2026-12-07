# geocode.jl — a place name -> its lon/lat box, through GMT.jl's `geocoder` (GDAL/OGR geocoding, OSM Nominatim).
#
# THE ONE DOOR for "where is this place": every tool that asks the user for a region (Landsat scenes,
# Sentinel-1/2 products, a future Mosaic, ...) gets it from `_geocode_place`, never from its own call to
# `GMT.geocoder`. A Remote sensing dialog gets it with NO code of its own: a `p_place` line edit and a
# `run_geocode` button in its .ui, and the router (`_on_remotes`, remotes_gui.jl) answers what=geocode by
# writing the found box into the dialog's p_rg_w/e/s/n -- the same four boxes "Use the window's limits" fills.
#
# Options travel as GDAL CONFIG options (OGR_GEOCODE_<KEY>), never through `geocoder(...; options=)`:
# GMT.jl hands that Vector{String} to GDAL as a char** list with no NULL terminator, which GDAL's CSL
# readers walk past the end of. The config route reaches the same parameters (GDAL's OGRGeocodeGetParameter
# falls back to them) and needs nothing changed in GMT.jl.
#
# The cache: GDAL's default is "ogr_geocode_cache.sqlite" RELATIVE TO THE CURRENT DIRECTORY -- a file
# dropped wherever Julia happens to stand. It is kept in ~/.gmt/iGMT/geocode instead.

_geocode_dir()::String = get(ENV, "IGMT_GEOCODE_DIR", joinpath(homedir(), ".gmt", "iGMT", "geocode"))

const _GEOCODE_READY = Ref(false)

function _geocode_setup!()
	_GEOCODE_READY[] && return nothing
	dir = mkpath(_geocode_dir())
	GMT.Gdal.CPLSetConfigOption("OGR_GEOCODE_CACHE_FILE", joinpath(dir, "ogr_geocode_cache.sqlite"))
	# Nominatim's usage policy asks every client to name itself in the User-Agent.
	GMT.Gdal.CPLSetConfigOption("OGR_GEOCODE_APPLICATION", "InteractiveGMT")
	_GEOCODE_READY[] = true
	return nothing
end

"""
    g = _geocode_place(place::AbstractString)

Ask the geocoder (OpenStreetMap Nominatim, through `GMT.geocoder`) where `place` is. Returns a NamedTuple

- `name` -- the full name the service matched (`display_name`), to show the user WHAT was found;
- `lon`, `lat` -- the place's point;
- `box` -- `(W, E, S, N)`, the place's own bounding box in degrees: large for a country or a region,
  tiny for a street address.

Errors (never a silent empty answer) when nothing matches or the service cannot be reached. Only the
first, best match is returned (that is what `GMT.geocoder` gives).
"""
function _geocode_place(place::AbstractString)
	q = strip(place)
	isempty(q) && error("Type the name of a place first (a city, a region, a country, an address...).")
	_geocode_setup!()
	# `geocoder` only @warns on failure and returns an empty dataset; the error raised below is the message.
	D = try
		Base.CoreLogging.with_logger(Base.CoreLogging.NullLogger()) do
			GMT.geocoder(String(q))
		end
	catch e
		error("The geocoding service gave no usable answer for \"$q\": " * sprint(showerror, e))
	end
	(D isa GMT.GMTdataset && !isempty(D.data) && length(D.ds_bbox) >= 4) ||
		error("No place found named \"$q\" (or the geocoding service, OpenStreetMap Nominatim, could not be reached).")
	W, E, S, N = Float64.(D.ds_bbox[1:4])
	(W <= E && S <= N) || error("The geocoder returned an invalid box for \"$q\": $W/$E/$S/$N.")
	name = get(D.attrib, "display_name", String(q))
	return (name = name, lon = Float64(D.data[1, 1]), lat = Float64(D.data[1, 2]), box = (W, E, S, N))
end

const _GEOCODE_LAST = Dict{Ptr{Cvoid},Tuple{String,NTuple{4,Float64}}}()   # window -> last place found, its box

"""
    _geocode_plot_box!(scene, W, E, S, N, name) -> the window it was drawn in

Draw the lon/lat box W/E/S/N as a rectangle named `name`:
- on an EMPTY window: first a geographic map of the box (a margin around it) with its coastline,
  through the Geography menu's own door;
- on a window that shows something: on its map, reprojected to its system. A window whose limits
  cannot be turned into longitudes and latitudes (no known coordinate system) is refused.

The rectangle is a Scene Objects element like any line, and its menu offers "Tiles Tool on this area…"
(gmtvtk_overlay_set_tiles_box_h). Its edges are densified, so on a projected map they follow the
parallels and meridians they really are.
"""
function _geocode_plot_box!(scene::Ptr{Cvoid}, W::Float64, E::Float64, S::Float64, N::Float64, name::String)::Ptr{Cvoid}
	(W < E && S < N) || error("The region must have W < E and S < N.")
	if _rs_empty(scene)
		mx = max(0.25 * (E - W), 0.02);  my = max(0.25 * (N - S), 0.02)
		w, e = max(W - mx, -180.0), min(E + mx, 180.0)
		s, n = max(S - my, -90.0), min(N + my, 90.0)
		span = max(e - w, n - s)
		res = span < 2 ? "f" : span < 10 ? "h" : span < 40 ? "i" : "l"
		scene = _blank_canvas(scene, w, e, s, n, true, name)
		_on_geography(scene, "coast/$(res)/$(w)/$(e)/$(s)/$(n)")
	else
		_s1_window_box(scene) === nothing &&
			error("This window's map has no known coordinate system: the region cannot be placed on it.")
	end
	k = 20                                                  # points per edge
	xs = collect(range(W, E, length = k));  ys = collect(range(S, N, length = k))
	M = vcat(hcat(xs, fill(S, k)), hcat(fill(E, k - 1), ys[2:end]),
	         hcat(reverse(xs)[2:end], fill(N, k - 1)), hcat(fill(W, k - 1), reverse(ys)[2:end]))
	D = GMT.mat2ds(M; hdr = name)
	D.proj4 = GMT.prj4WGS84
	_add_dataset_to_scene(scene, D, name; noConvertToPoints = true, forceMode = :lines) ||
		error("The region does not reach this window's map.")
	ccall(_fn(:gmtvtk_set_overlay_style_h), Cint, (Ptr{Cvoid}, Cstring, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble),
	      scene, name, 0.0, 0.45, 1.0, 3.0, 0, 1.0)
	ccall(_fn(:gmtvtk_overlay_set_tiles_box_h), Cint, (Ptr{Cvoid}, Cstring, Cdouble, Cdouble, Cdouble, Cdouble),
	      scene, name, W, E, S, N)
	return scene
end
