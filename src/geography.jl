# geography.jl — the Geography menu's "Plot coastline" path (GSHHG shorelines for the view).
#
# The C++ Geography menu (70_window.cpp) computes the CURRENT visible region (W/E/S/N at the
# present zoom) and hands "<kind>/<res>/W/E/S/N" to `_on_geography`. We run GMT.coast over that
# region at the chosen resolution (M=true -> dump the shoreline as a GMTdataset, no plotting) and
# add it to the SAME window as a black line overlay (drawn at z=0 -> sea level on the flat map).
#
# As with the console / drop / basemap callbacks, the @cfunction and its registration are RUNTIME
# values, created in __init__ (a precompiled @cfunction is invalid), never at module top level.

# GSHHG line features: "coast", "borders:<class>" (GMT coast -N: 1 national, 2 state, a all) and
# "rivers:<class>" (coast -I: 1,2,3,5,6,7, a, r, i), each named for its Geography menu entry.
const _GEO_LINE_NAMES = Dict{String,String}(
	"coast" => "Coastlines",
	"borders:1" => "National boundaries", "borders:2" => "State boundaries (US)", "borders:a" => "All boundaries",
	"rivers:1" => "Permanent major rivers", "rivers:2" => "Additional major rivers", "rivers:3" => "Additional rivers",
	"rivers:5" => "Intermittent rivers - major", "rivers:6" => "Intermittent rivers - additional",
	"rivers:7" => "Intermittent rivers - minor", "rivers:a" => "All rivers and canals",
	"rivers:r" => "All permanent rivers", "rivers:i" => "All intermittent rivers")

# GSHHG dataset for a (kind, resolution, region), TRIMMED to the region: the menu sends the active
# axes' limits, and nothing may be drawn outside them. `coast -M` clips shorelines at -R itself, but
# hands back every border and river segment that merely crosses it WHOLE, so all three go through
# the same rectangle clip (GMT.clipbyrect, GDAL). `res` is :l/:i/:h/:f/:a.
function _geo_dataset(kind::AbstractString, res::Symbol, W, E, S, N)
	R = (W, E, S, N)
	base, cls = occursin(':', kind) ? split(kind, ':'; limit = 2) : (kind, "")
	# `coast -M` dumps longitudes in -180..180 whatever -R says; GMT's FORMAT_GEO_OUT picks the range
	# (+D = 0..360, D = -180..180) so a 0..360 view does not lose everything west of Greenwich.
	par = (FORMAT_GEO_OUT = E > 180 ? "+D" : "D",)
	D = base == "coast"   ? GMT.coast(R = R, D = res, M = true, par = par) :
	    base == "borders" ? GMT.coast(R = R, D = res, N = String(cls), M = true, par = par) :
	    base == "rivers"  ? GMT.coast(R = R, D = res, I = String(cls), M = true, par = par) : nothing
	D === nothing && (@warn "geography: unknown feature kind '$kind'"; return nothing)
	(D isa GMTdataset || (D isa Vector && !isempty(D))) || return nothing
	# Segments that hold points only (a class with no feature in the region comes back as one empty
	# dataset, which clipbyrect cannot take); it takes the segment vector only.
	segs = filter(s -> s.data !== nothing && size(s.data, 1) > 0, D isa GMTdataset ? [D] : D)
	isempty(segs) && return nothing
	C = GMT.clipbyrect(segs, Float64[W, E, S, N])
	return (C === nothing || isempty(C)) ? nothing : C
end

# Generic reader for a Mirone/NOAA point dataset overlaid by the Geography menu (volcanoes,
# meteorites, tide gauges, hydrothermal vents, …). ONE GMT call: GMT.gmtselect(path, R=region, f=:g)
# reads the data file AND clips it to the visible view, with GMT doing the region test INCLUDING
# longitude periodicity and always returning .data as geographic [lon lat]. Most of these files are
# lon,lat already (meteoritos.dat, hydrothermal_vents.dat); volcanoes.dat is the odd one stored
# lat,lon (Mirone legacy format), so its caller passes `latlon=true` -> `-:i` tells GMT the INPUT
# columns are (lat,lon) and swaps them on read, so the region test and .data below see (lon,lat)
# like every other file (never hand-swap the columns ourselves post-hoc — GMT's own periodic-lon
# region test needs the swap BEFORE it runs, not after). We normalize each kept lon into the map's
# [W,E] frame with one mod (map and data may differ: -180..180 vs 0..360, either direction).
# `datafile` is a bare name under data/. Returns (xs, ys, texts): xs/ys lon/lat in view, texts[k]
# the row's trailing text (Latin-1-fixed: the files have accented names / "±"); each caller turns
# texts into its own tooltip.
function _geo_points(datafile::AbstractString, W, E, S, N; latlon::Bool=false)
	Sel, xs = _geo_select(datafile, W, E, S, N; latlon=latlon)
	Sel === nothing && return (Float64[], Float64[], String[])
	txt = Sel.text
	texts = Vector{String}(undef, length(xs))
	for k in eachindex(xs)
		rest = (txt !== nothing && k <= length(txt)) ? txt[k] : ""
		isvalid(rest) || (rest = String(Char.(codeunits(rest))))   # Latin-1 bytes -> chars (valid UTF-8)
		texts[k] = rest
	end
	return xs, Sel.data[:, 2], texts
end

# The READ + REGION CLIP the datasets above share, handing back the WHOLE dataset instead of just
# lon/lat/text. `_geo_points` is this plus "the trailing text is all I need"; a catalog that carries
# real numeric columns (the NOAA tsunami events, tsunamicatalog.jl) takes `Sel.data` itself. One
# gmtselect call, one lon normalization, one not-found warning — never a second copy of them beside
# this. Returns `(nothing, Float64[])` when the file is missing or nothing survives the clip.
function _geo_select(datafile::AbstractString, W, E, S, N; latlon::Bool=false)
	path = joinpath(_PKGROOT, "data", datafile)
	# A missing data file is an ERROR, and it goes where every other error goes (the sink the tests
	# assert on) instead of a @warn nobody reads. There is no window handle here — this helper is
	# below the tools — so it records directly; the caller still gets (nothing, []) and reports its
	# own failure to the user in its own window.
	isfile(path) || (_record_tool_error("geography: data file not found: $path"); return (nothing, Float64[]))
	Sr = latlon ? GMT.gmtselect(_gmt_safe_path(path), R=(W, E, S, N), f=:g, yx="i") :
	              GMT.gmtselect(_gmt_safe_path(path), R=(W, E, S, N), f=:g)         # read + region/lon-periodic clip in ONE call
	(Sr === nothing || isempty(Sr)) && return (nothing, Float64[])
	Sel = Sr isa AbstractVector ? Sr[1] : Sr
	(Sel.data === nothing || isempty(Sel.data)) && return (nothing, Float64[])
	n = size(Sel.data, 1)
	xs = Vector{Float64}(undef, n)
	for k in 1:n
		xs[k] = mod(Sel.data[k, 1] - W, 360.0) + W            # lon -> normalize into the map's [W,E] frame
	end
	return Sel, xs
end

# Tooltip blocks for the "N positional fields" datasets: split each trailing text into
# length(labels) whitespace tokens and label them (underscores -> spaces, missing token -> blank).
function _labeled_infos(texts, labels)
	infos = Vector{String}(undef, length(texts))
	for k in eachindex(texts)
		flds = split(texts[k])
		lines = String[]
		for i in eachindex(labels)
			val = i <= length(flds) ? replace(String(flds[i]), '_' => ' ') : ""
			push!(lines, string(labels[i], ": ", val))
		end
		infos[k] = join(lines, '\n')
	end
	return infos
end

# Volcanoes: trailing text is "<name> <country> <type> <age>", 4 whitespace tokens (multi-word
# values underscore-joined). File is stored lat,lon (not lon,lat like the others) -> latlon=true.
function _volcano_data(W, E, S, N)
	xs, ys, texts = _geo_points("volcanoes.dat", W, E, S, N; latlon=true)
	return xs, ys, _labeled_infos(texts, ("Name", "Country", "Type", "Age"))
end

# Hydrothermal vents (NOAA PMEL): trailing text is 5 tokens "<name> <site_activity>
# <tectonic_setting> <spreading_rate> <depth>" (multi-word underscore-joined, empty="-").
function _hydro_data(W, E, S, N)
	xs, ys, texts = _geo_points("hydrothermal_vents.dat", W, E, S, N)
	return xs, ys, _labeled_infos(texts, ("Name", "Site activity", "Tectonic setting", "Spreading rate", "Depth"))
end

# Meteorite-impact craters: trailing text is "<name> <diameter(km)> <age> <exposed> <type>", 5
# whitespace tokens. Like _labeled_infos but with the exposed Y/N decoded to Yes/No and type "-" ->
# "unknown", so it spells out its own loop.
function _meteorite_data(W, E, S, N)
	xs, ys, texts = _geo_points("meteoritos.dat", W, E, S, N)
	labels = ("Name", "Diameter (km)", "Age", "Exposed", "Type")
	infos = Vector{String}(undef, length(texts))
	for k in eachindex(texts)
		flds = split(texts[k])
		lines = String[]
		for i in 1:5
			raw = i <= length(flds) ? String(flds[i]) : ""
			if i == 4
				val = raw == "Y" ? "Yes" : raw == "N" ? "No" : raw
			elseif i == 5
				val = raw == "-" ? "unknown" : replace(raw, '_' => ' ')
			else
				val = replace(raw, '_' => ' ')
			end
			push!(lines, string(labels[i], ": ", val))
		end
		infos[k] = join(lines, '\n')
	end
	return xs, ys, infos
end

# World cities (Mirone wcity_major.dat / wcity.dat): 3 cols lon lat name, name underscore-joined
# for multi-word ("San_Francisco"). Single token -> no _labeled_infos split, just de-underscore.
function _city_data(datafile::AbstractString, W, E, S, N)
	xs, ys, texts = _geo_points(datafile, W, E, S, N)
	names = [replace(strip(t), '_' => ' ') for t in texts]
	return xs, ys, names
end

# Name labels next to each city star. SACRED_LAW.md "Text-label law": ALWAYS the billboard kind,
# EXACTLY like Focal mechanisms / Seismology's event-date labels — non-empty `groupName` ->
# vtkBillboardTextActor3D, constant on-screen size, Arial black. NEVER the plain/ungrouped
# vtkTextActor3D kind again: it world-scales off surfGetBounds extent (textApplyProps,
# 85_polygon.cpp) and renders huge/distorted. `eventIdx` (0-based, matching each point's index in
# the SAME-named SymbolLayer) is what wires TextLabel::mecaEvent so dragging a star (per-point
# symbol drag, mirrors mecaDragTo carrying a ball's date label) carries its name label along too —
# SAME mechanism as Focal mechanisms, not a fork. One batch `gmtvtk_add_texts_h` call (one
# Scene-Objects rebuild + render). Offset large enough that the label clears the star glyph
# (10px-ish on-screen at typical zoom) instead of overlapping it.
# `xs`/`ys` are lon/lat: they cross into the window's system through `_to_window` (crs.jl), the SAME
# crossing `_add_symbols!` gives the stars, so label k still sits by star k (event index = position in
# the surviving set, in both). The offset is a fraction of the window's own extent, in its own units.
function _add_city_labels!(scene::Ptr{Cvoid}, xs, ys, names, W, E, S, N, groupName::AbstractString)
	xs, ys, keep = _to_window(scene, _LONLAT, xs, ys)
	if keep !== nothing
		names = names[keep]
		f = _seis_display_frame(scene)
		f === nothing || ((W, E, S, N) = f)
	end
	n = length(xs)
	n == 0 && return
	dx = (E - W) * 0.0022
	dy = (N - S) * 0.0015
	xy = Vector{Float64}(undef, 2n)
	@inbounds for k in 1:n
		xy[2k-1] = xs[k] + dx
		xy[2k]   = ys[k] + dy
	end
	blob = join(names, '\x1e')
	evid = Cint.(0:n-1)
	GC.@preserve xy blob evid ccall(_fn(:gmtvtk_add_texts_h), Cint,
		(Ptr{Cvoid}, Ptr{Cdouble}, Cstring, Cint, Cdouble, Cdouble, Cdouble, Cint,
		 Cstring, Cint, Cint, Cstring, Ptr{Cint}),
		scene, xy, blob, Cint(n), 0.0, 0.0, 0.0, 9,
		"Arial", Cint(1), Cint(0), groupName, evid)
	return
end

# Tide-prediction stations (harmonic-constituent database, data/xtide.mat = MATLAB v7.3/HDF5). Read
# straight through GDAL's HDF5 driver (GMT.gdalread on a "HDF5:\"path\"://xharm/<field>" subdataset
# path) -- no HDF5.jl dependency needed, same as gdalinfo/gdalread everywhere else in this codebase.
# `xharm/station` is a fixed-width (79-char) space-padded UInt16 array, one row per station; decode
# with Char.() + strip. Same view-region clip + lon-periodicity mod-normalize as every other point
# dataset here (_geo_points), just hand-rolled since GMT.gmtselect can't read an HDF5 subdataset.
function _tidestations_data(W, E, S, N)
	path = joinpath(_PKGROOT, "data", "xtide.mat")
	isfile(path) || (@tool_error "geography: tide-stations data file not found" path; return (Float64[], Float64[], String[]))
	lon  = vec(GMT.gdalread("HDF5:\"$path\"://xharm/longitude"))
	lat  = vec(GMT.gdalread("HDF5:\"$path\"://xharm/latitude"))
	stat = GMT.gdalread("HDF5:\"$path\"://xharm/station")
	n = length(lon)
	xs = Float64[]; ys = Float64[]; names = String[]
	for k in 1:n
		# The struct array carries ~1536 unused slots (blank name, lon=lat=0) plus one genuinely bad
		# source record ("Davis Point, California Current", real name but 0,0 coords) -- drop both:
		# blank name, or a null-island coord, is never a real station.
		(lon[k] == 0.0 && lat[k] == 0.0) && continue
		nm = String(strip(String(Char.(view(stat, k, :)))))
		isempty(nm) && continue
		x = mod(lon[k] - W, 360.0) + W
		(x < W || x > E || lat[k] < S || lat[k] > N) && continue
		push!(xs, x); push!(ys, lat[k]); push!(names, nm)
	end
	return xs, ys, names
end

# Tide-gauge stations: trailing text is "<name> Code: <code> Country: <country>" (name/country
# underscore-joined). The label tokens "Code:"/"Country:" end in ':' -> drop colon-tokens and the 3
# values left are name/code/country (no regex needed).
function _tides_data(W, E, S, N)
	xs, ys, texts = _geo_points("mareg_online.dat", W, E, S, N)
	infos = Vector{String}(undef, length(texts))
	for k in eachindex(texts)
		vals = [replace(String(t), '_' => ' ') for t in split(texts[k]) if !endswith(t, ':')]
		infos[k] = string("Name: ", get(vals, 1, ""), "\nCode: ", get(vals, 2, ""), "\nCountry: ", get(vals, 3, ""))
	end
	return xs, ys, infos
end

# The Scene Objects layer name a geography `kind` produces (source-identity naming). Used both when
# adding the layer and when recording its session recipe, so Save Session can find the live overlay.
function _geo_layer_name(kind::AbstractString)::String
	haskey(_GEO_LINE_NAMES, kind) ? _GEO_LINE_NAMES[kind] :
	kind == "borders"   ? "Boundaries"          :
	kind == "rivers"    ? "Rivers"              :
	kind == "volcano"   ? "Volcanoes"           :
	kind == "city_major" ? "Major Cities"       :
	kind == "city"      ? "Cities"              :
	kind == "meteorite" ? "Meteorite Impacts"   :
	kind == "tides"     ? "Tide Stations"       :
	kind == "tidestations" ? "Tide Prediction Stations" :
	kind == "hydro"     ? "Hydrothermal Vents"  :
	kind == "noaa_tsunami" ? "NOAA Historical Tsunamis" :
	kind == "plateboundaries" ? _PB_GROUP       :
	kind == "isochrons_gplates" ? _ISOC_GPLATES_NAME :
	uppercasefirst(String(kind))
end

# Push a GMTdataset (single or multi-segment) onto `scene` as a line overlay at z=0. Direct ccall
# (not _add_overlay!) because the callback only has the raw Scene*, not a QtFigure with a grid to
# sample z from — coastlines sit at sea level anyway, and the C overlay polygon-offsets them toward
# the camera so they don't z-fight the map.
# THE pen of every geographic boundary line — coastlines, political borders, rivers, and the DCW
# outline the Earth regions dialog draws. In POINTS, the unit GMT states a pen in, so the same number
# means the same thickness here and in a GMT script. One value, one place (SACRED_LAW: same quantity,
# one source); a caller that wants a different line (grdfill's hole outlines, grdrotater's rotated
# frame) is not a boundary and says its own width.
const _GEO_LINE_PT = 0.75

# `srs` = the referencing system the lines are IN: lon/lat for every geographic source (the default);
# "" for lines already in the window's own units (grdfill's hole outlines). Lines in any other system
# than the window's are brought across by `_lines_to_window` (crs.jl) — cut to the window's footprint
# and reprojected — before they are drawn; per-segment `info` follows each piece.
# A geographic polyline cut wherever it JUMPS: across the date line (longitude changing by more than 180 in one
# step -- the -180/180 seam of a global coastline) and along a pole (both ends at +-90, a degenerate run that
# is a whole row of longitudes standing on one point). Left joined, the globe draws those steps as a straight
# lon/lat chord across the planet -- the stray horizontal lines. Returns the pieces (a vector of matrices).
function _break_geo_jumps(M::AbstractMatrix)
	n = size(M, 1)
	n < 2 && return [Matrix{Float64}(M)]
	pieces = Matrix{Float64}[];  start = 1
	@inbounds for i in 1:n-1
		dlon = abs(M[i+1, 1] - M[i, 1])
		pole = abs(M[i, 2]) > 89.999 && abs(M[i+1, 2]) > 89.999
		if isnan(M[i, 1]) || isnan(M[i+1, 1]) || dlon > 180.0 || (pole && dlon > 1e-9)
			i > start && push!(pieces, Matrix{Float64}(M[start:i, :]))
			start = i + 1
		end
	end
	n > start && push!(pieces, Matrix{Float64}(M[start:n, :]))
	return pieces
end

function _add_geo_overlay(scene::Ptr{Cvoid}, D; color=(0.0, 0.0, 0.0), linewidth=_GEO_LINE_PT,
                          name::AbstractString="", noConvertToPoints::Bool=false,
                          group::AbstractString="", info::Vector{String}=String[],
                          srs::AbstractString=_LONLAT)
	segs0 = D isa GMTdataset ? [D] : collect(D)
	mats = [seg isa GMTdataset ? seg.data : seg for seg in segs0]
	# geographic lines are cut where they jump the date line or run along a pole (see _break_geo_jumps); each
	# piece remembers the segment it came from, so per-segment `info` still follows
	from = Int[]
	if srs == _LONLAT
		cut = Matrix{Float64}[]
		for (i, m) in enumerate(mats)
			ps = size(m, 2) >= 2 ? _break_geo_jumps(m) : [Matrix{Float64}(m)]
			append!(cut, ps);  append!(from, fill(i, length(ps)))
		end
		mats = cut
	else
		from = collect(1:length(mats))
	end
	# ON THE GLOBE (or the cube) the whole planet is drawn: the model's own footprint is not a frame to cut the
	# coastlines to (a regional volume showed only the part of them over it), and the longitude turn is not
	# re-centred on it either (that put the seam through the middle of a continent). The globe is geographic by
	# construction, so the lines go in as they are.
	globe = srs == _LONLAT && ccall(_fn(:gmtvtk_get_view_mode_h), Cint, (Ptr{Cvoid},), scene) >= 2
	segs, owner = globe ? (mats, collect(1:length(mats))) : _lines_to_window(scene, srs, mats)[1:2]
	length(info) == length(segs0) && (info = info[from[owner]])
	# CLAMPED TO THE GROUND — but NOT here. A boundary line laid at z = 0 is right on a flat map and
	# wrong the moment the view is 3-D: it hangs at sea level while the relief rises through it. So it
	# gets draped — through `gmtvtk_line_clamp_h` after the add, which is the SAME one clamp the
	# element's own "Clamp to ground" handle drives (SACRED_LAW: same operation, same function).
	#
	# This used to sample the grid right here and hand over draped vertices. Two costs, both real:
	# a second implementation of the drape (`_sample_grid` beside the viewer's `sampleActiveZ`), and —
	# worse — it destroyed the line's SOURCE z on the way in. z = 0 IS a coastline's source z, and
	# releasing the clamp has to give exactly that back; a viewer handed pre-draped vertices has no
	# way to know they were ever anything else. Hand over the raw x,y and let the clamp be a clamp.
	# Nothing extra is needed against z-fighting: addOverlay already pulls overlays toward the camera
	# with a coincident-topology offset, which is the case this was for.
	xyz = Float64[]
	segoff = Cint[0]
	off = 0
	for seg in segs
		m = seg isa GMTdataset ? seg.data : seg
		n = size(m, 1)
		for k in 1:n
			push!(xyz, Float64(m[k, 1]), Float64(m[k, 2]), 0.0)
		end
		off += n
		push!(segoff, Cint(off))
	end
	off == 0 && return false
	cr, cg, cb = color
	# gmtvtk_add_overlay_ex4_h, not the plain add: it is the one that takes the width in POINTS and
	# converts to pixels by the window's own DPI, which is what every other overlay in this app gets.
	# The plain add takes PIXELS, so a boundary line drawn through it stayed one physical pixel wide
	# on a high-DPI screen while everything beside it scaled — that is the "stupidly thin" line.
	# It is also the add that carries `noConvertToPoints`: a coastline or a border is a LINE, and
	# "Convert to points" on it is an offer to turn a boundary into a dot cloud.
	ok = ccall(_fn(:gmtvtk_add_overlay_ex4_h), Cint,
		  (Ptr{Cvoid}, Ptr{Cdouble}, Cint, Ptr{Cint}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble,
		   Cstring, Cstring, Cstring, Cint, Cint, Cint, Cstring),
		  scene, xyz, Cint(off), segoff, Cint(length(segs)), Cint(1), cr, cg, cb, Float64(linewidth), 0.0,
		  name, group, (length(info) == length(segs) ? join(info, '\x1e') : ""),
		  Cint(noConvertToPoints), Cint(0), Cint(0), "")
	ok == 0 && return false
	# …and NOW drape it, through the one clamp. A window with no grid has no ground to clamp to and
	# the call is a no-op there, which leaves the line flat — exactly what a bare map wants.
	ccall(_fn(:gmtvtk_line_clamp_h), Cint, (Ptr{Cvoid}, Cstring, Cint), scene, name, Cint(1))
	return true
end

# C callback: creq = "<kind>/<res>/W/E/S/N". Fetch the feature for the visible region + add it.
_on_geography(scene::Ptr{Cvoid}, creq::Cstring)::Cvoid = _on_geography(scene, unsafe_string(creq))

# The request string IS the full reproduction recipe (feature kind, resolution, region), so Save
# Session stores it verbatim as a :menu recipe (no data bytes) and Load replays it by re-dispatching
# here into the rebuilt window. Same entry point drives coast/borders/rivers AND the point layers.
function _on_geography(scene::Ptr{Cvoid}, req::String)::Cvoid
	try
		p = split(req, '/')
		length(p) >= 6 || return
		kind = String(p[1])
		res  = Symbol(strip(p[2]))
		W, E, S, N = parse.(Float64, p[3:6])
		# Preferences "Coastlines color" (Black|White): the colour for coast/borders/rivers lines.
		# Only black or white here — any other colour is set per-object via Line properties.
		coastrgb = (length(p) >= 7 && lowercase(strip(p[7])) == "white") ? (1.0, 1.0, 1.0) : (0.0, 0.0, 0.0)
		if kind == "volcano"
			# Mirone style: yellow filled triangles with a thin black edge, constant on-screen size.
			# Each symbol carries its 4-field metadata, shown as a tooltip when the mouse hovers it.
			xs, ys, infos = _volcano_data(W, E, S, N)
			isempty(xs) && return
			_add_symbols!(scene, xs, ys; symbol=:triangle, size=12, fill=:yellow, edge=:black, edgewidth=1.0,
			             name="Volcanoes", info=infos, srs=_LONLAT)
		elseif kind == "city_major" || kind == "city"
			# World cities (Mirone wcity_major.dat/wcity.dat): 7pt filled stars, constant on-screen
			# size, PLUS a 9pt name label next to each star — SAME billboard text kind as Focal
			# mechanisms' event dates (see _add_city_labels! SACRED_LAW comment: never the plain/
			# world-scaled text again).
			datafile = kind == "city_major" ? "wcity_major.dat" : "wcity.dat"
			xs, ys, names = _city_data(datafile, W, E, S, N)
			isempty(xs) && return
			nm = kind == "city_major" ? "Major Cities" : "Cities"
			_add_symbols!(scene, xs, ys; symbol=:star, size=7, sizeunit=:pt, fill=:blue, edge=:black,
			             edgewidth=1.0, name=nm, info=names, srs=_LONLAT)
			_add_city_labels!(scene, xs, ys, names, W, E, S, N, nm)
		elseif kind == "meteorite"
			# Mirone style: red filled diamonds with a thin black edge, constant on-screen size.
			# Each carries its 5-field metadata (name/diameter/age/exposed/type) as a hover tooltip.
			xs, ys, infos = _meteorite_data(W, E, S, N)
			isempty(xs) && return
			_add_symbols!(scene, xs, ys; symbol=:diamond, size=11, fill=:red, edge=:black, edgewidth=1.0,
			             name="Meteorite Impacts", info=infos, srs=_LONLAT)
		elseif kind == "tidestations"
			# Tide-prediction stations (xtide.mat harmonic database): yellow filled triangles, thin
			# black edge, constant on-screen size. Hover shows the station name.
			xs, ys, names = _tidestations_data(W, E, S, N)
			isempty(xs) && return
			_add_symbols!(scene, xs, ys; symbol=:triangle, size=8, sizeunit=:pt, fill=:yellow, edge=:black,
			             edgewidth=1.0, name=_geo_layer_name(kind), info=names, srs=_LONLAT)
		elseif kind == "tides"
			# Mirone's tide-gauge stations: red stars with a thin black edge, constant on-screen size.
			# Each carries its Name/Code/Country as a hover tooltip. Right-click a star for the
			# "Download Mareg (2 days)" / "(Calendar)" entries -> _on_tides_download.
			xs, ys, infos = _tides_data(W, E, S, N)
			isempty(xs) && return
			_add_symbols!(scene, xs, ys; symbol=:star, size=8, sizeunit=:pt, fill=:red, edge=:black, edgewidth=1.0,
			             name="Tide Stations", info=infos, srs=_LONLAT)
		elseif kind == "hydro"
			# NOAA PMEL hydrothermal vents: orange filled circles with a thin black edge, screen-constant.
			# Each carries its 5-field metadata (name/site activity/tectonic/spreading rate/depth) as a tooltip.
			xs, ys, infos = _hydro_data(W, E, S, N)
			isempty(xs) && return
			_add_symbols!(scene, xs, ys; symbol=:circle, size=9, fill=:orange, edge=:black, edgewidth=1.0,
			             name="Hydrothermal Vents", info=infos, srs=_LONLAT)
		elseif kind == "noaa_tsunami"
			# NOAA/NCEI historical tsunami events (Geophysics > Tsunamis). A point dataset over the view
			# like every branch above, so it comes through this same door; its own columns, tooltip and
			# magnitude-scaled circle live in tsunamicatalog.jl. Bail (no session record) if the view
			# holds none.
			_plot_noaa_tsunami(scene, W, E, S, N) || return
		elseif kind == "plateboundaries"
			# Whole-earth static dataset (a few hundred segments total) -- no view-region clip, unlike
			# coast/borders/rivers. Loads all 7 boundary-type files, grouped in Scene Objects (see
			# plateboundaries.jl). Bail (no session record) if nothing was added.
			_load_plate_boundaries(scene) || return
		elseif startswith(kind, "koppen:")
			# Köppen-Geiger climate classes (koppen.jl): a RASTER, added like any image — its own axes,
			# and saved in a session as the image itself, so no :geography request is recorded for it.
			_kg_plot(scene, kind[length("koppen:")+1:end], W, E, S, N)
			return
		elseif kind == "isochrons_gplates"
			# Whole-earth static dataset (Sutton_isocs.sqlite), same no-region-clip convention as
			# plateboundaries above (see magneticisochrons.jl). Bail (no session record) if nothing added.
			_load_magnetic_isochrons_gplates(scene) || return
		else
			D = _geo_dataset(kind, res, W, E, S, N)
			(D === nothing || isempty(D)) && return
			# Source-identity naming: the line layer is named for the GMT feature it came from, so the
			# Scene Objects list reads "Coastlines"/"Boundaries"/"Rivers" instead of an anonymous "Line N".
			# A session may carry saved pen edits (param.pen_*) to re-apply after the default-pen add.
			src = _geo_layer_name(kind)
			# noConvertToPoints: a coastline, a border, a river IS a line -- "Convert to points" on one
			# offers to turn a shoreline into a dot cloud, and the user has ruled it out. Every other geo
			# add already passed this flag (earthregions.jl, gadm.jl); this one, the coast/borders/rivers
			# add where it matters most, was the one that did not.
			added = _add_geo_overlay(scene, D; color=coastrgb, name=src, noConvertToPoints = true)
			# A coastline remembers its resolution: its menu's Mask > Land/Ocean (coastmask.jl) runs
			# grdlandmask on the same shoreline it shows.
			(added && kind == "coast") &&
				ccall(_fn(:gmtvtk_overlay_set_coastres_h), Cint, (Ptr{Cvoid}, Cstring, Cstring), scene, src, String(res))
		end
		# Reached only when a layer was actually added (empty branches return early above): remember the
		# exact request so Save Session can reproduce this feature. :menu -> no data stored.
		_session_record!(scene, :geography, :menu; name=_geo_layer_name(kind),
		                 params=Dict{String,Any}("req" => req))
	catch e
		_tool_failed(scene, "Geography", e)
	end
	return
end

# Build the C-callable pointer + register it. Called once from __init__.
function _register_geography()
	fptr = @cfunction((s,c)->Base.invokelatest(_on_geography,s,c), Cvoid, (Ptr{Cvoid}, Cstring))
	ccall(_fn(:gmtvtk_set_geography_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# Turn a [start,end] ISO8601 range (from the C++ calendar dialog) into the (starttime, days) pair
# GMT.maregrams wants. Rejects any instant in the future — the IOC feed has no future data — and a
# non-positive span. UTC throughout (the dialog and the Profile time axis are both UTC). Pure (no
# network), so the test suite can exercise the future-date guard without a download. GMT re-exports
# DateTime/now; format/UTC come fully-qualified from GMT.Dates (Dates isn't a direct dep here).
function _tide_range(start_iso::AbstractString, end_iso::AbstractString,
                     nowt::GMT.Dates.DateTime = GMT.Dates.now(GMT.Dates.UTC))
	t0 = GMT.Dates.DateTime(start_iso)
	t1 = GMT.Dates.DateTime(end_iso)
	(t0 > nowt || t1 > nowt) && error("tides: date/time cannot be in the future")
	t1 > t0 || error("tides: end date/time must be after the start")
	days = (t1 - t0).value / 86_400_000          # milliseconds -> days (decimal accepted)
	return GMT.Dates.format(t0, "yyyy-mm-ddTHH:MM:SS"), days
end

# Tide failures MUST be visible: sceneLogError (Errors tab) alone is silently dropped/missed on
# fold — same trap that hit Focal mechanisms 3x (see _focal_fail, focal.jl) — so also pop a modal.
_tides_fail(scene, msg) = _viewer_log_error(scene, msg)

# C callback for the two "Download Mareg …" entries on a Tide Stations star's right-click menu.
# `mode` is "2days" | "calendar"; `station` is the clicked star's "Name:/Code:/Country:" hover block,
# from which we pull the station code. The actual download + parse is GMT.jl's `maregrams` (same IOC
# Sea Level Monitoring service Mirone's mareg_online used) — we do NOT re-implement it. `maregrams`
# returns a GMTdataset: col 1 = time (epoch seconds), col 2 = sea level (prs/rad, m); attribs carry
# the station name/country. We open it in a fresh standalone X,Y plot window (x = time, y = sea
# level) rather than the shared 3-D Profile panel, so each download stands alone with its own
# Object Manager / Analysis / save. `mode` is "2days" for the quick entry, or
# "calendar/<startISO>/<endISO>" from the C++ calendar dialog (two date/time editors, UTC, capped
# at "now").
function _on_tides_download(scene::Ptr{Cvoid}, cmode::Cstring, cstation::Cstring)::Cvoid
	try
		station = unsafe_string(cstation)
		mode    = unsafe_string(cmode)
		m    = match(r"Code:\s*(\S+)", station)
		code = m === nothing ? "" : String(m.captures[1])
		if isempty(code)
			_tides_fail(scene, "no station code found in '$station'")
			@warn "tides: no station code found" station; return
		end
		# "calendar/<startISO>/<endISO>" -> a user-picked range; anything else -> the last 2 days.
		if startswith(mode, "calendar/")
			parts = split(mode, '/')
			if length(parts) < 3
				_tides_fail(scene, "malformed calendar request '$mode'")
				@warn "tides: malformed calendar request" mode; return
			end
			starttime, days = _tide_range(parts[2], parts[3])
			D = GMT.maregrams(code = code, starttime = starttime, days = days)
		else
			D = GMT.maregrams(code = code, days = 2)    # last 2 days; GMT.jl does the IOC download
		end
		if D === nothing || size(D.data, 1) < 2
			_tides_fail(scene, "station '$code' returned no data (IOC feed has none for this station/range)")
			@warn "tides: nothing to plot" code; return
		end
		# Drop NaN sea-level samples (gaps) so the panel's min/max stay finite.
		t  = Float64.(view(D.data, :, 1)); v = Float64.(view(D.data, :, 2))
		ok = isfinite.(t) .& isfinite.(v)
		x  = t[ok]; y = v[ok]
		if length(x) < 2
			_tides_fail(scene, "station '$code' data all NaN/gaps, nothing to plot")
			@warn "tides: no finite samples" code; return
		end
		nm    = get(D.attrib, "ST_name", "")
		title = isempty(nm) ? code : "$nm ($code)"
		ylab  = (length(D.colnames) >= 2) ? D.colnames[2] : "Sea level (m)"
		# Open the series in its OWN standalone X,Y plot window (Object Manager + Analysis + save)
		# instead of overwriting the 3-D viewer's shared bottom-dock Profile panel. X is epoch
		# seconds -> xtime=:date paints date/time labels (matches the old isDate=1 path).
		_xyplot(x, y; name=title, title=title, xlabel="Time (UTC)", ylabel=ylab, xtime=:date)
	catch e
		_tides_fail(scene, sprint(showerror, e))
		@tool_error "tides: download callback failed" exception=(e,)
	end
	return
end

# Build the C-callable pointer + register it. Called once from __init__.
function _register_tides()
	fptr = @cfunction((s,a,b)->Base.invokelatest(_on_tides_download,s,a,b), Cvoid, (Ptr{Cvoid}, Cstring, Cstring))
	ccall(_fn(:gmtvtk_set_tides_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# xtide.mat (harmonic-constituent database, GMT.read_xtidemat) loaded once and cached -- 3316
# stations' A/kappa sparse matrices are cheap to hold, expensive to re-read from disk per click.
const _XTIDE_MAT = joinpath(_PKGROOT, "data", "xtide.mat")
const _XTIDE_CACHE = Ref{Any}(nothing)
function _xtide_data()
	_XTIDE_CACHE[] === nothing && (_XTIDE_CACHE[] = GMT.read_xtidemat(_XTIDE_MAT))
	return _XTIDE_CACHE[]
end

# 12-hour clock + "UTC" suffix, matching a standard tide-table look ("11:22 PM UTC"). Base `Dates`
# has no AM/PM format token, so spelled out by hand.
function _fmt_ampm_utc(dt)
	h = GMT.Dates.hour(dt); m = GMT.Dates.minute(dt)
	ap = h < 12 ? "AM" : "PM"
	h12 = h % 12; h12 == 0 && (h12 = 12)
	return string(lpad(h12, 2, '0'), ":", lpad(m, 2, '0'), " ", ap, " UTC")
end

# C callback for the "Plot tides (now)"/"Plot tides (calendar)" entries on a Tide Prediction
# Stations triangle's right-click menu. `cmode` is "now" or "calendar/<startISO>/<endISO>";
# `cstation` is the clicked triangle's hover text = the exact station name from _tidestations_data
# (same strings as xharm.station, no parsing needed, unlike the mareg "Name:/Code:/Country:" block
# above). Predicts over the requested window at 10-minute resolution via GMT.xtide_predict (harmonic
# synthesis, station-timezone-corrected -- see t_xtide.jl's "Timezone" docstring section) and opens
# it in its own standalone X,Y plot window, same convention as `_on_tides_download`.
#
# Next High / Next Low + a "Time now" marker on the curve (rich-text header strip via `xyinfo!`,
# cross via `xynowcross!`) aren't just cosmetic -- they're the intended way to SEE whether the
# station-timezone correction is right: wrong sign/offset shows up immediately as event clock times
# that don't match a real tide table (this is how the correction itself was verified, against NOAA
# CO-OPS predictions for Boston). Marker colour encodes current phase: blue = rising (flood, next
# event is a High), green = falling (ebb, next event is a Low) -- same convention as common tide
# apps. Everything is shown in UTC (never the station's nor this computer's local zone) -- one
# unambiguous reference, matching how `_on_tides_download`'s calendar dialog already works.
#
# "now" mode centres the plotted window on the current instant (always shows the cross + info).
# "calendar" mode plots exactly the user-picked [start,end] -- a harmonic MODEL, unlike the mareg
# download, so past AND future ranges are both valid, no clamping. If "now" doesn't fall inside
# that window there's nothing to anchor a "current phase" reading to, so the cross and the Next
# High/Next Low/Time now strip are skipped entirely (plain curve only).
function _on_tidemodel(scene::Ptr{Cvoid}, cmode::Cstring, cstation::Cstring)::Cvoid
	try
		mode = unsafe_string(cmode)
		station = unsafe_string(cstation)
		xtide, xharm = _xtide_data()
		ista = findfirst(==(station), xharm.station)
		ista === nothing && (@tool_error "tide model: station not found" station; return)

		nowutc = GMT.Dates.now(GMT.Dates.UTC)
		local t0, t1, showNow
		if mode == "now"
			t0 = nowutc - GMT.Dates.Minute(5040)          # now - 3.5 days: "now" sits centered
			t1 = nowutc + GMT.Dates.Minute(5040)          # in a 7-day window
			showNow = true
		elseif startswith(mode, "calendar/")
			parts = split(mode, '/')
			length(parts) >= 3 || (@warn "tide model: malformed calendar request" mode; return)
			t0 = GMT.Dates.DateTime(parts[2]); t1 = GMT.Dates.DateTime(parts[3])
			t1 > t0 || (@warn "tide model: end must be after start" mode; return)
			showNow = (t0 <= nowutc <= t1)
		else
			@warn "tide model: unknown mode" mode
			return
		end

		# 10-minute steps, capped at 6000 samples (a very long calendar range coarsens instead of
		# building an unbounded array).
		span_min = GMT.Dates.value(t1 - t0) / 60_000
		nsteps = clamp(round(Int, span_min / 10), 1, 6000)
		step_min = span_min / nsteps
		tim = [t0 + GMT.Dates.Millisecond(round(Int64, k * step_min * 60_000)) for k in 0:nsteps]
		pred = GMT.xtide_predict(xtide, xharm, ista, tim)

		unit = xharm.units[ista]
		epoch0u = GMT.Dates.DateTime(1970, 1, 1)
		x = [GMT.Dates.value(t - epoch0u) / 1000.0 for t in tim]        # epoch seconds
		title = xharm.station[ista]
		p = _xyplot(x, pred; name=title, title="Tide prediction — $title",
		           xlabel="Time (UTC)", ylabel="$unit (datum $(xharm.datum[ista]))", xtime=:date)

		if showNow
			# 1-min-resolution hi/lo search over the same window, then keep only events at/after
			# "now". The very first future event (either type) also gives the CURRENT phase: rising
			# toward a High, or falling toward a Low.
			htim, hval, htyp = GMT.xtide_hilo(xtide, xharm, ista, tim)
			epoch0 = GMT.Dates.DateTime(0, 1, 1)
			hdt = [epoch0 + GMT.Dates.Millisecond(round(Int64, (t - 1.0) * 86400000)) for t in htim]
			fut = findall(d -> d >= nowutc, hdt)
			if !isempty(fut)
				rising = htyp[fut[1]] == 1
				iNextHigh = findfirst(k -> htyp[k] == 1, fut)
				iNextLow  = findfirst(k -> htyp[k] == 0, fut)
				predNow = GMT.xtide_predict(xtide, xharm, ista, [nowutc])[1]

				lines = String[]
				if iNextHigh !== nothing
					k = fut[iNextHigh]
					push!(lines, "<b>Next High Tide</b> &nbsp;$(_fmt_ampm_utc(hdt[k])) &nbsp; $(round(hval[k], digits=2)) $unit")
				end
				push!(lines, "<b>Time now</b> &nbsp;$(_fmt_ampm_utc(nowutc)) &nbsp; $(round(predNow, digits=2)) $unit " *
				             "&nbsp; ($(rising ? "rising" : "falling"))")
				if iNextLow !== nothing
					k = fut[iNextLow]
					push!(lines, "<b>Next Low Tide</b> &nbsp;$(_fmt_ampm_utc(hdt[k])) &nbsp; $(round(hval[k], digits=2)) $unit")
				end

				nowx = GMT.Dates.value(nowutc - epoch0u) / 1000.0
				xynowcross!(p, nowx, predNow; name="Now", color=(rising ? :blue : (0.0, 0.6, 0.0)))
				xyinfo!(p, join(lines, "<br>"))
			end
		end
	catch e
		_tool_failed(scene, "Plot tides", e)
	end
	return
end

# Build the C-callable pointer + register it. Called once from __init__.
function _register_tidemodel()
	fptr = @cfunction((s,a,b)->Base.invokelatest(_on_tidemodel,s,a,b), Cvoid, (Ptr{Cvoid}, Cstring, Cstring))
	ccall(_fn(:gmtvtk_set_tidemodel_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# Earth tides (solid-Earth tidal displacement) via GMT.jl's `earthtide` — NOT re-implemented here.
# The C++ "Earth Tides" dialog (70_window.cpp) hands
# "<mode>/<startISO>/<endISO>/<lon>/<lat>/<comp>/<W>/<E>/<S>/<N>":
#   mode = "series" | "grid";  comp = subset of "VEN" (Vertical/East/North).
# `earthtide` maps components to GMT's -C letters x=East, y=North, z=Vertical.
const _ET_COMP = Dict('V' => ("z", "Vertical", "vert"), 'E' => ("x", "East", "east"),
                      'N' => ("y", "North", "north"))

# Time-series mode: GMT.earthtide(L=(lon,lat), T="start/stop/inc") returns a GMTdataset whose
# columns are Time/East/North/Vertical (Time = Unix epoch seconds). Plot each checked component in a
# standalone X,Y window with a date/time X axis (xtime=:date matches the epoch-seconds column).
function _earthtide_series(scene, start, stop, lon, lat, comp)
	t0 = GMT.Dates.DateTime(start); t1 = GMT.Dates.DateTime(stop)
	t1 > t0 || error("earthtide: end date/time must be after the start")
	span_min = (t1 - t0).value / 60_000                  # ms -> minutes
	inc = max(1, round(Int, span_min / 2000))            # aim ~2000 samples; never finer than 1 min
	D = GMT.earthtide(L=(lon, lat), T="$start/$stop/$(inc)m")
	(D === nothing || size(D.data, 1) < 2) && (@warn "earthtide: empty time series"; return)
	t = Float64.(view(D.data, :, 1))
	colidx = Dict("East" => 2, "North" => 3, "Vertical" => 4)
	pl = nothing
	for ch in comp
		haskey(_ET_COMP, ch) || continue
		label = _ET_COMP[ch][2]
		y = Float64.(view(D.data, :, colidx[label]))
		if pl === nothing
			pl = _xyplot(t, y; name=label, title="Earth tides @ ($lon, $lat)",
			            xlabel="Time (UTC)", ylabel="Displacement (m)", xtime=:date)
		else
			_xyadd!(pl, t, y; name=label)
		end
	end
	return
end

# Grid mode: GMT.earthtide(R=global, I=1°, T=startISO, C=<letter>) returns a GMTgrid of the chosen
# component's displacement at one instant. Grids are ALWAYS global (a solid-Earth tide is a whole-
# planet field). Only the first checked component is gridded (one grid). Added to the SAME window
# (promote if empty launcher, else extra surface) — same convention as `_on_igrf_grid`/`_on_rtp3d`,
# never a new iGMT instance. SACRED_LAW.md derived-variable display law: new named handle
# ("earth tide <vert|east|north>"), starts CHECKED, every other grid already in the window UNCHECKED
# (the sub-metre tidal signal would otherwise render invisible flat under existing relief), Scene
# Objects unfolds.
function _earthtide_grid(scene, start, comp, inc=0.5)
	letter, _, short = _ET_COMP[first(comp)]
	G = GMT.earthtide(R=(-180.0, 180.0, -90.0, 90.0), I=inc, T=start, C=letter)
	(G === nothing) && error("earthtide: grid not produced")
	_grid_command!(G, "GMT.earthtide(R=(-180.0,180.0,-90.0,90.0), I=$inc, T=\"$start\", C=\"$letter\")")
	title = "earth tide $short"
	z, nx, ny, zlay = _grid_zbuf(G)   # buffer as it lies + layout code -- NO transposition
	r = G.range
	geog = _isgeographic(G)           # THE grid geographic test (cpt.jl) -- the one the window uses
	cz, crgb, ncolor = _cpt_nodes(G, :turbo)
	ccall(_fn(:gmtvtk_remove_grid_h), Cint, (Ptr{Cvoid}, Cstring), scene, title)
	_forget_object!(scene, :grid, title)
	has_surface = ccall(_fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), scene)
	promote = (has_surface == 0)
	fn = promote ? :gmtvtk_promote_surface_h : :gmtvtk_add_surface_h
	ok = ccall(_fn(fn), Cint,
		  (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint,
		   Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{Cuchar}, Cint, Cint, Cint, Cint, Cstring, Cint),
		  scene, z, nx, ny, r[1], r[2], r[3], r[4], Cint(geog),
		  cz, crgb, Cint(ncolor), C_NULL, Cint(0), Cint(0), Cint(0), Cint(0), String(title), zlay)
	if ok == 0
		_viewer_log_error(scene, "Earth Tides: window closed, grid not added")
		return
	end
	_set_cpt_name!(scene, promote ? "" : title, -1, :turbo)   # its palette's name, for the Color Bar menu
	_remember_object!(scene, :grid, title, G)
	_adopt_derived!(scene, title, G)      # the ONE derived-variable transition (grid.jl)
	return
end

# C callback for the Earth Tides dialog. Parses the request and runs the chosen mode.
function _on_earthtide(scene::Ptr{Cvoid}, creq::Cstring)::Cvoid
	try
		p = split(unsafe_string(creq), '/')
		length(p) >= 6 || return
		mode = String(p[1]); start = String(p[2]); stop = String(p[3])
		lon = parse(Float64, p[4]); lat = parse(Float64, p[5])
		comp = String(p[6]); isempty(comp) && (comp = "V")
		if mode == "grid"
			inc = (length(p) >= 7 && !isempty(p[7])) ? parse(Float64, p[7]) : 0.5
			_earthtide_grid(scene, start, comp, inc)     # always global; ignores the region fields
		else
			_earthtide_series(scene, start, stop, lon, lat, comp)
		end
	catch e
		_tool_failed(scene, "Earth Tides", e)
	end
	return
end

# Build the C-callable pointer + register it. Called once from __init__.
function _register_earthtide()
	fptr = @cfunction((s,c)->Base.invokelatest(_on_earthtide,s,c), Cvoid, (Ptr{Cvoid}, Cstring))
	ccall(_fn(:gmtvtk_set_earthtide_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end
