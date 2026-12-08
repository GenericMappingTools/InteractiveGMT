# s1products.jl — Satellite > Copernicus > "Sentinel-1 SAR products…": the Sentinel-1 product FILES
# (the .SAFE archives ESA distributes: GRD, SLC, OCN, RAW) found in the Copernicus Data Space catalogue
# over a region and a period, downloaded, and — for a GRD — shown in the window as a grid. One more
# tool of the Remote sensing dialog family (RemoteSDialog, 70_window.cpp, over deps/ui/remotes_s1.ui):
# same wire protocol, same .netrc account (`_rs_netrc_*`), same progress dialog (`_rs_prog_*`), same
# delivery (`_rs_deliver`), same "map for an empty window" (`_swot_map_if_empty`).
#
# Not "Sentinel Hub imagery" (sentinelhub.jl): that one asks the Process API for a picture RESAMPLED
# to a region, with an OAuth CLIENT (client_credentials). The product files are a different door with
# a different login, both checked live 2026-11-05:
#   * search: the OData catalogue, no login at all;
#   * download: download.dataspace.copernicus.eu, Bearer token from the SAME Keycloak endpoint as
#     Sentinel Hub (`_SHUB_OAUTH_CDSE`) but with the USER's e-mail and password (client_id cdse-public,
#     grant_type password, plus `totp` on an account with two-factor login). Without a token it is a 401.
#     (zipper.dataspace… answers 401 as well; catalogue…/$value is a 301 to download…, which would lose
#     the Authorization header on the way — so download… is asked directly.)
#
# The filters were checked against the live catalogue: `contains(Name, …)` selects mode and product
# (a name is S1C_IW_GRDH_1SDV_…, a COG GRD ends in _COG.SAFE and its productType is "IW_GRDH_1S-COG"),
# and the orbit direction / relative orbit are the StringAttribute "orbitDirection" and the
# IntegerAttribute "relativeOrbitNumber".

const _S1_ODATA    = "https://catalogue.dataspace.copernicus.eu/odata/v1/Products"
const _S1_DOWNLOAD = "https://download.dataspace.copernicus.eu/odata/v1/Products"
const _S1_MACHINE  = "identity.dataspace.copernicus.eu"     # the .netrc entry of the CDSE login
const _S1_TOP      = 1000                                    # the catalogue's largest page

# The Product combo: (text, the piece of the name after the mode, kind).
const _S1_PRODUCTS = Tuple{String,String,Symbol}[
	("GRD: ground range, detected (Level-1)",              "GRD",  :grd),
	("GRD COG: the same as cloud-optimised GeoTIFFs",      "GRD",  :cog),
	("SLC: single look complex (Level-1, for InSAR)",      "SLC_", :slc),
	("OCN: ocean wind, waves and currents (Level-2)",      "OCN_", :ocn),
	("RAW: the raw signal (Level-0)",                      "RAW_", :raw),
]
const _S1_MODES = ["IW", "EW", "SM", "WV"]
const _S1_POLS  = ["VV", "VH", "HH", "HV"]

struct S1Product
	id::String                       # the catalogue's product id (the download address)
	name::String                     # S1C_IW_GRDH_1SDV_…_35DA.SAFE
	t0::DateTime
	bytes::Float64
	orbit::String                    # "ASCENDING" | "DESCENDING" ("" when the catalogue says nothing)
	track::Int                       # relative orbit number (0 when unknown)
	rings::Vector{Matrix{Float64}}   # the footprint, lon lat, one matrix per ring
end

const _S1_FOUND  = Dict{Ptr{Cvoid},Vector{S1Product}}()           # window -> its last search
const _S1_FRAMES = Dict{Ptr{Cvoid},Dict{String,Vector{Int}}}()    # window -> footprint label -> products
const _S1_GROUP  = Dict{Ptr{Cvoid},String}()                      # window -> group tag of its footprints
const _S1_PENS   = Dict{Ptr{Cvoid},Dict{String,Vector{Float64}}}() # window -> footprint label -> its own pen
const _S1_LIT    = Dict{Ptr{Cvoid},String}()                      # window -> the highlighted footprint

_s1_dir()::String = get(ENV, "IGMT_S1_DIR", joinpath(homedir(), "Downloads", "Sentinel-1"))
_s1_file(p::S1Product, dir::String)::String = joinpath(dir, replace(p.name, r"\.SAFE$" => "") * ".zip")
_s1_kind(p::S1Product)::Symbol =
	occursin("_GRD", p.name) ? (occursin("_COG", p.name) ? :cog : :grd) :
	occursin("_SLC_", p.name) ? :slc : occursin("_OCN_", p.name) ? :ocn : :raw

# --- the search ------------------------------------------------------------------------------------

function _s1_filter(prod::Int, mode::String, W::Float64, E::Float64, S::Float64, N::Float64,
                    d0::GMT.Dates.Date, d1::GMT.Dates.Date, orbit::String, track::Int)::String
	f = ["Collection/Name eq 'SENTINEL-1'",
	     "OData.CSC.Intersects(area=geography'SRID=4326;POLYGON(($W $S,$E $S,$E $N,$W $N,$W $S))')",
	     "ContentDate/Start ge $(d0)T00:00:00.000Z",
	     "ContentDate/Start le $(d1)T23:59:59.999Z",
	     "contains(Name,'_$(mode)_$(_S1_PRODUCTS[prod][2])')"]
	kind = _S1_PRODUCTS[prod][3]
	kind === :cog && push!(f, "contains(Name,'_COG')")
	kind === :grd && push!(f, "not contains(Name,'_COG')")
	isempty(orbit) || push!(f, "Attributes/OData.CSC.StringAttribute/any(att:att/Name eq 'orbitDirection' and " *
	                           "att/OData.CSC.StringAttribute/Value eq '$(orbit)')")
	track > 0 && push!(f, "Attributes/OData.CSC.IntegerAttribute/any(att:att/Name eq 'relativeOrbitNumber' and " *
	                      "att/OData.CSC.IntegerAttribute/Value eq $(track))")
	return join(f, " and ")
end

# The footprint of one catalogue entry: GeoJSON Polygon or MultiPolygon (a scene over the antimeridian).
function _s1_rings(g)::Vector{Matrix{Float64}}
	out = Matrix{Float64}[]
	isa(g, Dict) || return out
	t = _shub_str(g, "type");  c = get(g, "coordinates", nothing)
	isa(c, Vector) || return out
	polys = t == "MultiPolygon" ? c : t == "Polygon" ? Any[c] : Any[]
	for P in polys
		(isa(P, Vector) && !isempty(P) && isa(P[1], Vector)) || continue
		ring = P[1]
		M = Matrix{Float64}(undef, length(ring), 2)
		for (k, v) in enumerate(ring)
			M[k, 1] = Float64(v[1]);  M[k, 2] = Float64(v[2])
		end
		push!(out, M)
	end
	return out
end

function _s1_attr(o, name::String)
	a = get(o, "Attributes", nothing)
	isa(a, Vector) || return nothing
	for x in a
		isa(x, Dict) && _shub_str(x, "Name") == name && return get(x, "Value", nothing)
	end
	return nothing
end

function _s1_parse(o)::Union{S1Product,Nothing}
	isa(o, Dict) || return nothing
	id, name = _shub_str(o, "Id"), _shub_str(o, "Name")
	(isempty(id) || isempty(name)) && return nothing
	cd = get(o, "ContentDate", nothing)
	ts = isa(cd, Dict) ? _shub_str(cd, "Start") : ""
	length(ts) >= 19 || return nothing
	bytes = get(o, "ContentLength", 0.0)
	orb = _s1_attr(o, "orbitDirection")
	trk = _s1_attr(o, "relativeOrbitNumber")
	return S1Product(id, name, DateTime(ts[1:19]), isa(bytes, Real) ? Float64(bytes) : 0.0,
	                 isa(orb, String) ? orb : "", isa(trk, Real) ? round(Int, trk) : 0,
	                 _s1_rings(get(o, "GeoFootprint", nothing)))
end

# Every product over the box in the period, newest first, and how many the catalogue counted.
function _s1_search(prod::Int, mode::String, W::Float64, E::Float64, S::Float64, N::Float64,
                    d0::GMT.Dates.Date, d1::GMT.Dates.Date, orbit::String, track::Int)::Tuple{Vector{S1Product},Int}
	url = _shub_url(_S1_ODATA, ["\$filter" => _s1_filter(prod, mode, W, E, S, N, d0, d1, orbit, track),
	                            "\$top" => string(_S1_TOP), "\$orderby" => "ContentDate/Start desc",
	                            "\$expand" => "Attributes", "\$count" => "True"])
	js = _shub_json(_shub_http_get(url; timeout = 180))
	isa(js, Dict) || error("The Copernicus catalogue did not answer with a product list.")
	v = get(js, "value", Any[])
	found = S1Product[]
	for o in (isa(v, Vector) ? v : Any[])
		p = _s1_parse(o)
		p === nothing || push!(found, p)
	end
	n = get(js, "@odata.count", length(found))
	return found, isa(n, Real) ? round(Int, n) : length(found)
end

# --- the login -------------------------------------------------------------------------------------
# One token per session, refreshed with its refresh token while that lives (so a two-factor account is
# not asked for a new code at every download), and a new password login after that.
const _S1_TOK    = Ref{String}("")
const _S1_TOKEXP = Ref{Float64}(0.0)
const _S1_REF    = Ref{String}("")
const _S1_REFEXP = Ref{Float64}(0.0)
const _S1_TOKWHO = Ref{String}("")          # the user the token belongs to

function _s1_login(d::Dict{String,String})::Tuple{String,String}
	u, p = _rs_get(d, "p_cd_user"), _rs_get(d, "p_cd_pass")
	(isempty(u) || isempty(p)) && ((u, p) = _rs_netrc_get(_rs_netrc_path(), _S1_MACHINE))
	(isempty(u) || isempty(p)) &&
		error("Downloading needs your Copernicus Data Space login (e-mail and password): give it in the Account tab.")
	return u, p
end

function _s1_token_from(form::String)::String
	js = _shub_json(_shub_http_post(_SHUB_OAUTH_CDSE, form))
	tok = _shub_str(js, "access_token")
	isempty(tok) && error("The Copernicus Data Space returned no access token.")
	num(k, dflt) = (isa(js, Dict) && isa(get(js, k, nothing), Real)) ? Float64(js[k]) : dflt
	_S1_TOK[] = tok;  _S1_TOKEXP[] = time() + num("expires_in", 600.0)
	_S1_REF[] = _shub_str(js, "refresh_token");  _S1_REFEXP[] = time() + num("refresh_expires_in", 0.0)
	return tok
end

function _s1_token(d::Dict{String,String})::String
	u, p = _s1_login(d)
	u == _S1_TOKWHO[] && time() < _S1_TOKEXP[] - 60 && return _S1_TOK[]
	if u == _S1_TOKWHO[] && !isempty(_S1_REF[]) && time() < _S1_REFEXP[] - 60
		tok = try
			_s1_token_from("grant_type=refresh_token&client_id=cdse-public&refresh_token=$(_shub_esc(_S1_REF[]))")
		catch
			""
		end
		isempty(tok) || return tok
	end
	totp = _rs_get(d, "p_cd_totp")
	form = "grant_type=password&client_id=cdse-public&username=$(_shub_esc(u))&password=$(_shub_esc(p))" *
	       (isempty(totp) ? "" : "&totp=$(_shub_esc(totp))")
	tok = try
		_s1_token_from(form)
	catch e
		msg = sprint(showerror, e)
		occursin("invalid_grant", msg) &&
			error("The Copernicus Data Space refused the login: check the e-mail and password in the Account tab" *
			      (isempty(totp) ? " (an account with two-factor login also needs the code of the moment)." : " and the two-factor code."))
		rethrow()
	end
	_S1_TOKWHO[] = u
	return tok
end

# --- the download ----------------------------------------------------------------------------------
# One product to `<folder>/<name>.zip`, through a ".part" file checked to be a zip before it takes the
# name (a refused token sends JSON). A file already there is not downloaded again.
function _s1_fetch(p::S1Product, dir::String, d::Dict{String,String})::String
	f = _s1_file(p, dir)
	isfile(f) && filesize(f) > 0 && return f
	mkpath(dir)
	tok = _s1_token(d)
	part = f * ".part";  tl = Ref(0.0)
	# Downloads.request calls it with (dl_total, dl_now, ul_total, ul_now).
	prog(total, now, _...) = (time() - tl[] > 0.25 && total > 0) &&
		(tl[] = time(); _rs_prog(round(Int, 100 * now / total),
		                         "Downloading $(basename(f)): $(round(now / 2^20, digits = 1)) of $(round(total / 2^20, digits = 1)) MB"))
	_rs_prog_show("Downloading $(basename(f))…")
	try
		r = open(part, "w") do io
			Downloads.request("$(_S1_DOWNLOAD)($(p.id))/\$value"; output = io, progress = prog, throw = false,
			                  headers = ["Authorization" => "Bearer " * tok])
		end
		isa(r, Downloads.Response) || throw(r)
		if !(200 <= r.status < 300)
			txt = try first(read(part, String), 400) catch; "" end
			error("The Copernicus Data Space answered $(r.status) for $(p.name)\n\n$(txt)")
		end
		head = open(io -> read(io, 4), part)
		head == UInt8[0x50, 0x4b, 0x03, 0x04] ||
			error("The Copernicus Data Space did not send a zip file for $(p.name): $(first(read(part, String), 300))")
		mv(part, f; force = true)
	finally
		_rs_prog_close()
		isfile(part) && rm(part; force = true)
	end
	return f
end

# --- showing a GRD ---------------------------------------------------------------------------------
# GDAL's SAFE driver reads the product inside its zip and gives the geolocation grid as GCPs; the
# calibrated subdatasets (SENTINEL1_CALIB:SIGMA0:…, GDAL >= 3.4) carry sigma nought. The warp to
# longitude/latitude follows the GCPs with a thin-plate spline, averaging the 10 m pixels into the
# spacing asked for.

function _s1_manifest(f::String, p::S1Product)::String
	base = replace(p.name, r"\.SAFE$" => "")
	for c in ("/vsizip/$(f)/$(base).SAFE/manifest.safe", "/vsizip/$(f)/$(base)/manifest.safe", "/vsizip/$(f)/manifest.safe")
		ok = try
			s = GMT.gdalinfo(c);  s isa AbstractString && occursin("SUBDATASET", s)
		catch
			false
		end
		ok && return c
	end
	error("GDAL could not open the Sentinel-1 product inside $(f).")
end

_s1_subdatasets(man::String)::Vector{String} =
	[String(m[1]) for m in eachmatch(r"SUBDATASET_\d+_NAME=([^\r\n]+)", string(GMT.gdalinfo(man)))]

# (subdataset, dB factor): 10 for an intensity, 20 for an amplitude, 0 = raw DN, no logarithm.
function _s1_pick_sds(sds::Vector{String}, pol::String, sigma::Bool)::Tuple{String,Float64}
	has(s) = occursin(Regex(":[A-Z0-9]+_$(pol)(:|\$)"), s)
	if sigma
		c = filter(s -> occursin("SENTINEL1_CALIB:SIGMA0:", s) && has(s), sds)
		k = findfirst(s -> endswith(s, ":INTENSITY"), c)
		k !== nothing && return (c[k], 10.0)
		k = findfirst(s -> endswith(s, ":AMPLITUDE"), c)
		k !== nothing && return (c[k], 20.0)
		isempty(c) || return (c[1], 10.0)
	end
	c = filter(s -> (occursin("SENTINEL1_CALIB:UNCALIB:", s) || occursin("SENTINEL1_DS:", s)) && has(s), sds)
	isempty(c) && error("This product has no $(pol) band. It has: " *
	                    join(unique(String(m[1]) for s in sds for m in eachmatch(r":[A-Z0-9]+_([VH][VH])(?::|$)", s)), ", "))
	k = findfirst(s -> endswith(s, ":AMPLITUDE"), c)
	return (c[k === nothing ? 1 : k], 0.0)
end

# The pixel window (col0, line0, ncols, nlines) whose geolocation points reach the lon/lat box: every
# cell of the GCP mesh whose corners' bounding box meets the box contributes its whole pixel span.
function _s1_size(sds::String, info::String = string(GMT.gdalinfo(sds)))::NTuple{2,Int}
	m = match(r"Size is (\d+),\s*(\d+)", info)
	m === nothing && error("GDAL gives no size for $(sds).")
	return parse(Int, m[1]), parse(Int, m[2])
end

function _s1_srcwin(sds::String, box::NTuple{4,Float64})::NTuple{4,Int}
	info = string(GMT.gdalinfo(sds))
	nc, nl = _s1_size(sds, info)
	gcp = Dict{Tuple{Int,Int},Tuple{Float64,Float64}}()
	for g in eachmatch(r"\(([\d.]+),([\d.]+)\)\s*->\s*\(([-\d.eE+]+),([-\d.eE+]+)", info)
		gcp[(round(Int, parse(Float64, g[1])), round(Int, parse(Float64, g[2])))] = (parse(Float64, g[3]), parse(Float64, g[4]))
	end
	isempty(gcp) && error("The product has no geolocation points: it cannot be cut to a region.")
	ps = sort!(unique(first.(keys(gcp))));  ls = sort!(unique(last.(keys(gcp))))
	W, E, S, N = box
	c0, c1, l0, l1 = typemax(Int), -1, typemax(Int), -1
	for j in 1:length(ls)-1, i in 1:length(ps)-1
		q = [get(gcp, (ps[a], ls[b]), (NaN, NaN)) for a in (i, i + 1), b in (j, j + 1)]
		lo, la = first.(q), last.(q)
		any(isnan, lo) && continue
		(maximum(lo) < W || minimum(lo) > E || maximum(la) < S || minimum(la) > N) && continue
		c0 = min(c0, ps[i]);  c1 = max(c1, ps[i+1]);  l0 = min(l0, ls[j]);  l1 = max(l1, ls[j+1])
	end
	c1 < 0 && error("This scene does not reach the region.")
	c0 = clamp(c0, 0, nc - 1);  c1 = clamp(c1, 0, nc - 1);  l0 = clamp(l0, 0, nl - 1);  l1 = clamp(l1, 0, nl - 1)
	return c0, l0, c1 - c0 + 1, l1 - l0 + 1
end

# Refuse, BEFORE reading, a grid of `nodes` that would not fit in the memory still free: one Float32
# per node. Name the spacing over the lon/lat extent `ext` that would fit. inc = 0: the scene as stored.
function _s1_mem_check(nodes::Int, ext::NTuple{4,Float64}, inc::Float64)
	bpn = 4
	GC.gc()
	avail = _mem_available()
	need = nodes * bpn
	need <= avail && return nothing
	gb(b) = round(b / 2^30; digits = 1)
	fit = avail ÷ bpn
	w, e, s, n = ext
	ok = fit <= 0 ? NaN : inc > 0 ? inc * sqrt(nodes / fit) : isfinite(w) ? sqrt((e - w) * (n - s) / fit) : NaN
	isfinite(ok) && (ok = _s1_ceil2(ok))
	what = inc > 0 ? "Resampling at $(_s1_deg_str(inc)) deg gives $(nodes) nodes" :
	                 "The scene as stored is $(nodes) pixels"
	advice = !isfinite(ok) ? "Close other programs, or cut to a smaller region." :
	         inc > 0 ? "Set \"Lon/lat at\" to $(_s1_deg_str(ok)) deg or more, or cut to a smaller region." :
	                   "Tick \"Lon/lat at\" with $(_s1_deg_str(ok)) deg or more, or cut to a smaller region."
	error("Not enough free memory to show it. $(what): about $(gb(need)) GB, and $(gb(avail)) GB are free. $(advice)")
end

# Rounded UP to two significant digits: a spacing is never made finer than asked.
_s1_ceil2(v::Float64)::Float64 = (q = 10.0^(floor(log10(v)) - 1); ceil(v / q * (1 - 1e-12)) * q)

_s1_deg_str(v::Float64)::String = rstrip(rstrip(GMT.@sprintf("%.6f", v), '0'), '.')

# warp = true: resampled to lon/lat at inc (thin-plate spline through the GCPs). warp = false: the
# stored pixels, no resampling, x = pixel column and y = minus the line (row 0 stays on top).
function _s1_grd_grid(f::String, p::S1Product, pol::String, sigma::Bool, inc::Float64,
                      box::Union{Nothing,NTuple{4,Float64}}, warp::Bool)::Tuple{GMTgrid,Bool}
	sds, fac = _s1_pick_sds(_s1_subdatasets(_s1_manifest(f, p)), pol, sigma)
	# The lon/lat extent shown: the footprint's bounding box, cut to the region when asked.
	fw = minimum(minimum(view(M, :, 1)) for M in p.rings; init = Inf)
	fe = maximum(maximum(view(M, :, 1)) for M in p.rings; init = -Inf)
	fs = minimum(minimum(view(M, :, 2)) for M in p.rings; init = Inf)
	fn = maximum(maximum(view(M, :, 2)) for M in p.rings; init = -Inf)
	w, e, s, n = box === nothing ? (fw, fe, fs, fn) :
	             isfinite(fw) ? (max(box[1], fw), min(box[2], fe), max(box[3], fs), min(box[4], fn)) : box
	box !== nothing && !(w < e && s < n) && error("This scene does not reach the region.")
	if warp
		# inc is the LATITUDE step; the longitude step spans the same metres at the scene's middle
		# latitude, so neither axis is finer than the data (an equal degree step in x would be).
		incx = isfinite(s) ? _s1_ceil2(inc / cosd((s + n) / 2)) : inc
		isfinite(w) && _s1_mem_check(ceil(Int, (e - w) / incx) * ceil(Int, (n - s) / inc), (w, e, s, n), inc)
		opts = ["-t_srs", "EPSG:4326", "-tr", _s1_deg_str(incx), string(inc), "-r", "average", "-tps",
		        "-ot", "Float32", "-srcnodata", "0", "-dstnodata", "nan"]
		box === nothing || append!(opts, ["-te", string(w), string(s), string(e), string(n)])
		G = GMT.gdalwarp(sds, opts)
	else
		c0, l0, nc, nl = box === nothing ? (0, 0, _s1_size(sds)...) : _s1_srcwin(sds, box)
		_s1_mem_check(nc * nl, (w, e, s, n), 0.0)
		G = GMT.gdaltranslate(sds, box === nothing ? ["-ot", "Float32"] :
		                      ["-srcwin", string(c0), string(l0), string(nc), string(nl), "-ot", "Float32"])
	end
	G isa GMTgrid || error("GDAL did not return a grid for $(sds).")
	@inbounds for k in eachindex(G.z)          # 0 is the products' no-data
		v = G.z[k]
		G.z[k] = v > 0 ? (fac > 0 ? Float32(fac * log10(v)) : v) : NaN32
	end
	any(!isnan, G.z) || error("The scene has no $(pol) value inside the region.")
	if !warp                                   # GDAL numbers the cut 1..n: give it the scene's own pixels
		nx, ny = length(G.x), length(G.y)
		G.x = collect(Float64, c0:c0+nx-1);  G.y = collect(Float64, -(l0+ny-1):-l0)
		G.range[1:4] = [G.x[1], G.x[end], G.y[1], G.y[end]]
	end
	G.range[5] = GMT.minimum_nan(G.z);  G.range[6] = GMT.maximum_nan(G.z)
	warp && isempty(G.proj4) && (G.proj4 = GMT.prj4WGS84)
	return G, fac > 0
end

# --- the dialog ------------------------------------------------------------------------------------

function _s1_box(d::Dict{String,String})::NTuple{4,Float64}
	W, E, S, N = (_rs_num(d, k, NaN) for k in ("p_rg_w", "p_rg_e", "p_rg_s", "p_rg_n"))
	any(isnan, (W, E, S, N)) && error("Give the four limits of the region.")
	(W < E && S < N) || error("The region must have W < E and S < N.")
	(-180 <= W && E <= 180 && -90 <= S && N <= 90) || error("The region must lie within -180/180/-90/90.")
	return W, E, S, N
end

# The window's limits as a lon/lat box W, E, S, N: as they are on a geographic window (referenced, or an
# unreferenced one whose numbers are longitudes and latitudes), converted on a window in a known
# projected CRS. `nothing` when the window shows nothing, or is in a system nobody can name — there
# its limits are not longitudes and latitudes, and "Use the window's limits" is locked.
function _s1_window_box(scene::Ptr{Cvoid})::Union{Nothing,NTuple{4,Float64}}
	_rs_empty(scene) && return nothing
	st = _scene_state(scene)
	(haskey(st, "x0") && st["x1"] > st["x0"] && st["y1"] > st["y0"]) || return nothing
	x0, x1, y0, y1 = Float64(st["x0"]), Float64(st["x1"]), Float64(st["y0"]), Float64(st["y1"])
	srs = _window_srs(scene)
	isempty(srs) && return _lop_isgeog(scene, [x0 y0; x1 y1]) ? (x0, x1, y0, y1) : nothing
	_project_is_geog(srs) && return (x0, x1, y0, y1)
	return try _box_to(srs, _LONLAT, x0, x1, y0, y1) catch; nothing end
end

# "Use the window's limits" only where they can be turned into longitudes and latitudes.
_s1_lock_rgwindow(io::IOBuffer, scene::Ptr{Cvoid}) = _rs_enable(io, "run_rgwindow", _s1_window_box(scene) !== nothing)

function _s1_folder(d::Dict{String,String})::String
	dir = _rs_get(d, "p_folder")
	return isempty(dir) ? _s1_dir() : dir
end

_s1_sat(p::S1Product)::String = first(p.name, 3)
_s1_orb(p::S1Product)::String = p.orbit == "ASCENDING" ? "asc" : p.orbit == "DESCENDING" ? "desc" : "?"

function _s1_label(p::S1Product, dir::String)::String
	sz = p.bytes >= 2^30 ? "$(round(p.bytes / 2^30, digits = 1)) GB" : "$(round(Int, p.bytes / 2^20)) MB"
	have = isfile(_s1_file(p, dir)) ? "  (on disk)" : ""
	return "$(GMT.Dates.format(p.t0, "yyyy-mm-dd HH:MM"))  $(_s1_sat(p))  $(_s1_orb(p))  track $(p.track)  $(sz)$(have)"
end

function _s1_selected(scene::Ptr{Cvoid}, d::Dict{String,String})::S1Product
	found = get(_S1_FOUND, scene, S1Product[])
	isempty(found) && error("Find the scenes first.")
	k = _rs_idx(d, "p_granule") + 1
	(1 <= k <= length(found)) || error("Choose a scene in the list.")
	return found[k]
end

# The footprints of the scenes found: ONE line element per FRAME (the same piece of the same track,
# whatever the date — a period of weeks repeats each frame every 6 or 12 days), all under one group
# named for the search. Each is a guide line of this dialog: its menu's "Choose this scene (Sentinel-1)"
# selects the newest scene of that frame in the list. A new search replaces the previous footprints.
function _s1_plot_footprints!(scene::Ptr{Cvoid}, found::Vector{S1Product},
                              W::Float64, E::Float64, S::Float64, N::Float64)::Int
	old = pop!(_S1_GROUP, scene, "")
	isempty(old) || ccall(_fn(:gmtvtk_remove_overlay_group_h), Cint, (Ptr{Cvoid}, Cstring), scene, old)
	delete!(_S1_FRAMES, scene);  delete!(_S1_PENS, scene);  delete!(_S1_LIT, scene)
	ccall(_fn(:gmtvtk_set_click_tool_h), Cint, (Ptr{Cvoid}, Cstring, Cstring), scene, "s1", "")
	isempty(found) && return 0
	# Frames: same track, same direction, footprint centres less than half a degree apart in latitude.
	# (the closing vertex repeats the first one and is not counted twice)
	cen(p) = isempty(p.rings) ? NaN : (M = p.rings[1]; n = size(M, 1) - (size(M, 1) > 1 && M[1, :] == M[end, :]);
	                                   sum(view(M, 1:n, 2)) / n)
	frames = Tuple{Int,String,Float64,Vector{Int}}[]
	for (k, p) in enumerate(found)
		isempty(p.rings) && continue
		c = cen(p)
		j = findfirst(f -> f[1] == p.track && f[2] == p.orbit && abs(f[3] - c) < 0.5, frames)
		j === nothing ? push!(frames, (p.track, p.orbit, c, [k])) : push!(frames[j][4], k)
	end
	isempty(frames) && return 0
	_swot_map_if_empty(scene, W, E, S, N, "Sentinel-1 scenes")
	t0 = minimum(p.t0 for p in found);  t1 = maximum(p.t0 for p in found)
	nm = "Sentinel-1 scenes $(GMT.Dates.format(t0, "yyyy-mm-dd")) to $(GMT.Dates.format(t1, "yyyy-mm-dd"))"
	labels = Dict{String,Vector{Int}}()
	pens = Dict{String,Vector{Float64}}()
	for (trk, orb, c, ks) in frames
		p = found[ks[1]]
		lab = "Track $(trk) $(_s1_orb(p)) at $(round(abs(c), digits = 1))$(c < 0 ? "S" : "N") ($(length(ks)) scene$(length(ks) > 1 ? "s" : ""))"
		haskey(labels, lab) && (lab *= " #$(length(labels) + 1)")
		D = Vector{GMTdataset{Float64,2}}()
		for M in p.rings
			L = copy(M)
			for i in 2:size(L, 1)                       # continuous longitudes across the antimeridian
				while L[i, 1] - L[i-1, 1] > 180  L[i, 1] -= 360  end
				while L[i, 1] - L[i-1, 1] < -180 L[i, 1] += 360  end
			end
			Dk = GMT.mat2ds(L; hdr = lab)
			Dk.proj4 = GMT.prj4WGS84
			push!(D, Dk)
		end
		_add_dataset_to_scene(scene, D, lab; groupName = nm, noConvertToPoints = true, forceMode = :lines, clip = false) || continue
		ccall(_fn(:gmtvtk_overlay_set_tool_pick_h), Cint, (Ptr{Cvoid}, Cstring, Cstring, Cstring, Cstring),
		      scene, lab, "s1", "pickscene", "Choose this scene (Sentinel-1)")
		labels[lab] = ks
		pen = zeros(6)
		ccall(_fn(:gmtvtk_overlay_style_h), Cint, (Ptr{Cvoid}, Cstring, Ptr{Cdouble}), scene, lab, pen) != 0 &&
			(pens[lab] = pen)
	end
	_S1_GROUP[scene] = nm
	_S1_FRAMES[scene] = labels
	_S1_PENS[scene] = pens
	# A plain click inside a footprint chooses its scene too (GLView::mouseReleaseEvent -> "clickscene"),
	# beside the "Pick a scene" button.
	ccall(_fn(:gmtvtk_set_click_tool_h), Cint, (Ptr{Cvoid}, Cstring, Cstring), scene, "s1", "clickscene")
	return length(labels)
end

# The footprint (frame) that holds scene `k` of the last search.
function _s1_frame_of(scene::Ptr{Cvoid}, k::Int)::String
	for (lab, ks) in get(_S1_FRAMES, scene, Dict{String,Vector{Int}}())
		k in ks && return lab
	end
	return ""
end

# Highlight the footprint of the chosen scene (red, 3 px) and give the one lit before back its own pen.
function _s1_highlight!(scene::Ptr{Cvoid}, k::Int)
	_rs_light_footprint!(scene, _S1_LIT, get(_S1_PENS, scene, Dict{String,Vector{Float64}}()), _s1_frame_of(scene, k))
	return nothing
end

# THE chosen-scene highlight of every scene tool (Sentinel-1, Sentinel-2, Landsat): the footprint `lab`
# drawn in a thick red pen ON TOP of the vector pile (other footprints, the region box, the coastline
# would otherwise cover it), the one lit before given back its own pen. `lit` = the tool's window ->
# lit label, `pens` = label -> its own pen (6 numbers from gmtvtk_overlay_style_h).
const _RS_LIT_PEN = (1.0, 0.0, 0.0, 6.0)          # r, g, b, width px

# ── THE quicklook stack of every scene tool (Sentinel-2, Landsat) ────────────────────────────────────
# Every scene's quicklook laid FLAT on the ground it covers, ONE LEVEL PER PASS (the tiles/rows of one
# acquisition side by side), oldest at the bottom, in a 3-D view of the window; a level slider on the
# upper-left corner of the map hides the levels above its knob; a plain click on a picture chooses its
# scene (the sheet is named for the scene's footprint, so it is the same pickscene request); the chosen
# scene's picture gets a thin red outline. The tools only say WHAT each picture is and WHERE it lies.
struct RsSheet
	name::String                 # the scene's footprint label (its own name)
	t0::DateTime
	pass::String                 # the key of its pass: same key = same level
	label::String                # the pass, as the slider shows it
	epsg::Int                    # the picture's ground box, in its own UTM system
	x0::Float64
	x1::Float64
	y0::Float64
	y1::Float64
	file::String                 # the picture on disk
end

# A picture as RGBA, row 0 = its BOTTOM, at most `maxpx` on its longer side (a 1024 px Landsat preview is
# thinned by taking every k-th pixel), its NO-DATA see-through (alpha 0): the picture's own alpha when it
# has one (a PNG preview), else the black CONNECTED TO ITS EDGE, flood-filled from the border (dark pixels
# inside the picture -- deep sea, shadow -- stay opaque, or a click on dark water would fall through).
_rs_picture_rgba(f::String; maxpx::Int=512)::Tuple{Vector{UInt8},Int,Int} =
	_rs_rgba_of(GMT.gdalread(f), maxpx)                 # (x, y, band), y = 1 the TOP row
# A function barrier: gdalread's result type is only known at run time, and the pixel loops below run
# over every pixel -- left inside the caller they dispatched dynamically on each one (1.7 s for 38
# quicklooks, measured; this way, milliseconds).
function _rs_rgba_of(A, maxpx::Int)::Tuple{Vector{UInt8},Int,Int}
	W, H = size(A, 1), size(A, 2)
	nb = ndims(A) == 3 ? size(A, 3) : 1
	k = max(1, cld(max(W, H), maxpx))
	xs = 1:k:W;  ys = 1:k:H
	w, h = length(xs), length(ys)
	px(i, j, b) = A[xs[i], ys[j], min(b, nb)]
	nod = falses(w, h)
	if nb >= 4
		for j in 1:h, i in 1:w;  nod[i, j] = px(i, j, 4) == 0;  end
	else
		dark(i, j) = max(px(i, j, 1), px(i, j, 2), px(i, j, 3)) <= 0x0c
		stack = Tuple{Int,Int}[]
		for i in 1:w, j in (1, h);  dark(i, j) && !nod[i, j] && (nod[i, j] = true; push!(stack, (i, j)));  end
		for j in 1:h, i in (1, w);  dark(i, j) && !nod[i, j] && (nod[i, j] = true; push!(stack, (i, j)));  end
		while !isempty(stack)
			i, j = pop!(stack)
			for (u, v) in ((i - 1, j), (i + 1, j), (i, j - 1), (i, j + 1))
				(1 <= u <= w && 1 <= v <= h && !nod[u, v] && dark(u, v)) || continue
				nod[u, v] = true
				push!(stack, (u, v))
			end
		end
	end
	out = Vector{UInt8}(undef, 4 * w * h)
	p = 1
	for j in h:-1:1, i in 1:w                           # bottom row first
		out[p] = px(i, j, 1);  out[p+1] = px(i, j, 2);  out[p+2] = px(i, j, 3)
		out[p+3] = nod[i, j] ? 0x00 : 0xff
		p += 4
	end
	return out, w, h
end

# The view a window had before its stack put it in 3-D: (view mode, az, el, width). Removing the stack
# puts that view back, so the 3-D is a thing the stack brings and takes away, never a state it leaves.
const _RS_STACK_VIEW = Dict{Ptr{Cvoid},NTuple{4,Float64}}()

# Remove the stack of `scene` (if any) and give the window back the view it had before the stack.
# Returns how many pictures went (0 = there was none on screen, e.g. Removed from Scene Objects).
# THE end of a scene tool's search mode (Sentinel-1, Sentinel-2, Landsat): once the tool has put DATA in
# the window, a plain click is the user's again. While armed ("clickscene", set by Find the scenes) every
# click inside a footprint chose a scene -- a network listing, the spinning cursor and "Chose ..." -- and a
# second click stepped to the next scene, so the delivered image could not be clicked at all. The next
# Find the scenes arms it again; the "Pick a scene" button and the footprints' own menu still work.
_rs_release_clicks!(scene::Ptr{Cvoid}, tool::String) =
	ccall(_fn(:gmtvtk_set_click_tool_h), Cint, (Ptr{Cvoid}, Cstring, Cstring), scene, tool, "")

function _rs_remove_stack!(scene::Ptr{Cvoid}, stacks::Dict{Ptr{Cvoid},String})::Int
	g = pop!(stacks, scene, "")
	v = pop!(_RS_STACK_VIEW, scene, nothing)
	isempty(g) && return 0
	n = Int(ccall(_fn(:gmtvtk_remove_image_sheets_h), Cint, (Ptr{Cvoid}, Cstring), scene, g))
	if n > 0 && v !== nothing
		mode = round(Int, v[1])
		ccall(_fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), scene, mode)
		mode == 0 && ccall(_fn(:gmtvtk_set_view_azel_h), Cint,
		                   (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble, Cdouble, Cdouble),
		                   scene, v[2], v[3], v[4], -1.0, 0, 0.0, 0.0, 0.0)
	end
	return n
end

# The stack button: a stack on screen is taken away (true); none (never made, or already Removed from
# Scene Objects) -> false, and the caller builds it.
_rs_toggle_stack!(scene::Ptr{Cvoid}, stacks::Dict{Ptr{Cvoid},String})::Bool =
	haskey(stacks, scene) && _rs_remove_stack!(scene, stacks) > 0

# Lay `sheets` as the stack `g` of `tool`'s dialog in window `scene`; `lit` = the footprint label already
# chosen (outlined), "" none. Returns how many pictures went in. Runs under the caller's progress dialog
# (_rs_prog_show), which it keeps telling which picture it is on.
function _rs_plot_stack!(scene::Ptr{Cvoid}, stacks::Dict{Ptr{Cvoid},String}, sheets::Vector{RsSheet}, g::String,
                         tool::String, lit::String)::Int
	_rs_remove_stack!(scene, stacks)
	isempty(sheets) && return 0
	azel = zeros(3)                                    # the view to give back when the stack goes
	ccall(_fn(:gmtvtk_get_view_azel_h), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), scene, azel)
	_RS_STACK_VIEW[scene] = (Float64(ccall(_fn(:gmtvtk_get_view_mode_h), Cint, (Ptr{Cvoid},), scene)),
	                         azel[1], azel[2], azel[3])
	order = sortperm([s.t0 for s in sheets])            # oldest first = lowest level
	passes = unique(sheets[k].pass for k in order)       # ONE level per pass, in time order
	level = Dict(p => i for (i, p) in enumerate(passes))
	plabel = Dict(sheets[k].pass => sheets[k].label for k in order)
	dst = _window_srs(scene);  isempty(dst) && (dst = _LONLAT)
	# ONE transform per source system (all the tiles of a UTM zone at once): each _srs_xy call sets a
	# projection up, ~20 ms, so one per picture was most of the stack's time once the pictures were cached.
	cs = Vector{Matrix{Float64}}(undef, length(sheets))
	for e in unique(s.epsg for s in sheets)
		ks = [k for k in eachindex(sheets) if sheets[k].epsg == e]
		C = reduce(vcat, ([s.x0 s.y0; s.x1 s.y0; s.x1 s.y1; s.x0 s.y1] for s in sheets[ks]))
		Q = _srs_xy(C, "EPSG:$(e)", dst)
		for (j, k) in enumerate(ks)
			cs[k] = Q[4j-3:4j, 1:2]
		end
	end
	allx = reduce(vcat, (c[:, 1] for c in cs));  ally = reduce(vcat, (c[:, 2] for c in cs))
	span = max(maximum(allx) - minimum(allx), maximum(ally) - minimum(ally))
	dz = span / max(length(passes), 1)                 # the stack about as tall as the area is wide
	n = 0
	# The Scene Objects tree held still while the pictures go in, rebuilt ONCE at the thaw: one rebuild
	# per picture was a whole panel rebuild per quicklook.
	ccall(_fn(:gmtvtk_freeze_scene_objects_h), Cint, (Ptr{Cvoid}, Cint), scene, 1)
	try
		for (i, k) in enumerate(order)
			s = sheets[k]
			_rs_prog(round(Int, 100 * (i - 1) / length(order)), "Laying picture $(i) of $(length(order)) in the 3-D stack…")
			isempty(s.file) && continue
			img, w, h = try _rs_picture_rgba(s.file) catch; (UInt8[], 0, 0) end
			isempty(img) && continue
			c = cs[k]
			xy = Float64[c[1, 1], c[1, 2], c[2, 1], c[2, 2], c[3, 1], c[3, 2], c[4, 1], c[4, 2]]
			nm = s.name * " (quicklook)"
			ccall(_fn(:gmtvtk_set_group_master_h), Cint, (Ptr{Cvoid}, Cstring, Cstring), scene, nm, g)
			n += ccall(_fn(:gmtvtk_add_image_sheet_h), Cint,
			           (Ptr{Cvoid}, Cstring, Cstring, Ptr{Cdouble}, Cdouble, Ptr{UInt8}, Cint, Cint, Cint, Cstring, Cstring),
			           scene, nm, g, xy, level[s.pass] * dz, img, w, h, 4, tool, "pickscene")
		end
	finally
		ccall(_fn(:gmtvtk_freeze_scene_objects_h), Cint, (Ptr{Cvoid}, Cint), scene, 0)
	end
	stacks[scene] = g
	fr = _seis_display_frame(scene)
	fr === nothing && (fr = (minimum(allx), maximum(allx), minimum(ally), maximum(ally)))
	ccall(_fn(:gmtvtk_sheet_slider_h), Cint,
	      (Ptr{Cvoid}, Cstring, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cstring),
	      scene, g, fr[1], fr[4], 0.0, dz, length(passes), join((plabel[p] for p in passes), '\t'))
	isempty(lit) || ccall(_fn(:gmtvtk_sheet_select_h), Cint, (Ptr{Cvoid}, Cstring), scene, lit * " (quicklook)")
	ccall(_fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), scene, 0)    # the stack is a 3-D thing
	# Seen from azimuth 200 (south-south-west), 30 degrees up, looking at the middle of the stack: an
	# ABSOLUTE placement. Never straight from the south: a pure south-north view lines the levels up with
	# the meridians and misleads (user's order, 2026-12-02). gmtvtk_set_view_azel_h counts its angle from
	# the south towards +x (0 = from bearing 180, 90 = from bearing 90), so bearing 200 is 180 - 200 = -20.
	# (gmtvtk_orbit is a RELATIVE nudge -- tilting an already tilted camera 60 more degrees turned the
	# view over the top, upside down.)
	ccall(_fn(:gmtvtk_set_view_azel_h), Cint,
	      (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble, Cdouble, Cdouble),
	      scene, 180.0 - 200.0, 30.0, -1.0, -1.0, 1, 0.5 * (fr[1] + fr[2]), 0.5 * (fr[3] + fr[4]), 0.5 * length(passes) * dz)
	ccall(_fn(:gmtvtk_fit_camera_for_orbit_h), Cint, (Ptr{Cvoid}, Cdouble), scene, length(passes) * dz)
	return n
end

function _rs_light_footprint!(scene::Ptr{Cvoid}, lit::Dict{Ptr{Cvoid},String}, pens::Dict{String,Vector{Float64}},
                              lab::String)
	old = get(lit, scene, "")
	old == lab && return nothing
	if !isempty(old) && haskey(pens, old)
		p = pens[old]
		ccall(_fn(:gmtvtk_set_overlay_style_h), Cint,
		      (Ptr{Cvoid}, Cstring, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble),
		      scene, old, p[1], p[2], p[3], p[4], round(Int, p[5]), p[6])
	end
	delete!(lit, scene)
	(isempty(lab) || !haskey(pens, lab)) && return nothing
	ccall(_fn(:gmtvtk_set_overlay_style_h), Cint,
	      (Ptr{Cvoid}, Cstring, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble),
	      scene, lab, _RS_LIT_PEN[1], _RS_LIT_PEN[2], _RS_LIT_PEN[3], _RS_LIT_PEN[4], 0, 1.0)
	ccall(_fn(:gmtvtk_overlay_to_front_h), Cint, (Ptr{Cvoid}, Cstring), scene, lab)
	lit[scene] = lab
	return nothing
end

# A GRD's pixel spacing in metres (ESA's product table): full resolution 10, high 10 (EW 25),
# medium 40 (WV 25).
function _s1_pixel_m(p::S1Product)::Float64
	m = match(r"^S1[A-D]_([A-Z0-9]{2})_GRD([FHM])", p.name)
	m === nothing && return 10.0
	m[2] == "F" && return 10.0
	m[2] == "H" && return m[1] == "EW" ? 25.0 : 10.0
	return m[1] == "WV" ? 25.0 : 40.0
end

# Choose scene `k` in the list and light its footprint. A GRD also sets the lon/lat spacing to its own
# pixel size in degrees of latitude, the spacing closest to the data's.
function _s1_choose!(io::IOBuffer, scene::Ptr{Cvoid}, k::Int)
	_rs_set(io, "p_granule", k - 1)
	_s1_highlight!(scene, k)
	found = get(_S1_FOUND, scene, S1Product[])
	if 1 <= k <= length(found) && _s1_kind(found[k]) in (:grd, :cog)
		_rs_set(io, "p_res", _s1_deg_str(_s1_ceil2(_s1_pixel_m(found[k]) / 111320)))
	end
	return nothing
end

# The scenes whose footprint covers the point (lon, lat), in list order (newest first).
function _s1_covering(found::Vector{S1Product}, lon::Float64, lat::Float64)::Vector{Int}
	out = Int[]
	for (k, p) in enumerate(found)
		for M in p.rings
			L = copy(M)
			for i in 2:size(L, 1)                       # the same continuous longitudes the footprints use
				while L[i, 1] - L[i-1, 1] > 180  L[i, 1] -= 360  end
				while L[i, 1] - L[i-1, 1] < -180 L[i, 1] += 360  end
			end
			if any(GMT.inpolygon(lon + t, lat, L) >= 0 for t in (-360.0, 0.0, 360.0))
				push!(out, k)
				break
			end
		end
	end
	return out
end

function _rs_s1(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	prod = clamp(_rs_idx(d, "p_product") + 1, 1, length(_S1_PRODUCTS))
	if what == "savelogin"
		f = _rs_netrc_path()
		_rs_netrc_set!(f, _S1_MACHINE, _rs_get(d, "p_cd_user"), _rs_get(d, "p_cd_pass"))
		_rs_label(io, "lbl_cd_where", "Saved in $(f) as machine $(_S1_MACHINE)")
		_rs_status(io, "Copernicus Data Space login saved in $(f) (machine $(_S1_MACHINE)).")
		return true
	end
	if what == "rgwindow" || (what == "init" && !_rs_empty(scene))
		b = _s1_window_box(scene)
		if b !== nothing
			for (w, v) in zip(("p_rg_w", "p_rg_e", "p_rg_s", "p_rg_n"), b)
				_rs_set(io, w, string(round(v, digits = 4)))
			end
		elseif what == "rgwindow"
			error(_rs_empty(scene) ? "The window shows nothing yet: type the limits." :
			      "The window is neither geographic nor in a known coordinate system: type the limits.")
		end
		what == "rgwindow" && return true
	end
	if what == "init"
		_rs_items(io, "p_product", String[p[1] for p in _S1_PRODUCTS])
		_rs_set(io, "p_product", 0)
		_rs_enable(io, "gb_show", true)                 # the first product is a GRD
		_s1_lock_rgwindow(io, scene)
		today = GMT.Dates.Date(RS.now(RS.UTC))
		_rs_set(io, "p_from", "$(today - GMT.Dates.Day(30))T00:00:00")
		_rs_set(io, "p_to", "$(today)T00:00:00")
		_rs_set(io, "p_folder", _s1_dir())
		f = _rs_netrc_path()
		u, p, why = try
			(_rs_netrc_get(f, _S1_MACHINE)..., isfile(f) ? "" : "  (the file does not exist yet)")
		catch e
			("", "", "  — cannot read it: " * sprint(showerror, e))
		end
		_rs_set(io, "p_cd_user", u);  _rs_set(io, "p_cd_pass", p)
		_rs_label(io, "lbl_cd_where", "Saved in $(f) as machine $(_S1_MACHINE)$(why)")
		found = get(_S1_FOUND, scene, S1Product[])
		_rs_items(io, "p_granule", String[_s1_label(x, _s1_dir()) for x in found])
		isempty(found) || _s1_choose!(io, scene, 1)
		_rs_status(io, isempty(u) ? "Searching needs no account; downloading needs your Copernicus Data Space login (Account tab)." :
		                            "Give the region and the period, then Find the scenes.")
		return true
	end
	if what == "refresh"
		_rs_enable(io, "gb_show", _S1_PRODUCTS[prod][3] in (:grd, :cog))
		_s1_lock_rgwindow(io, scene)
		isempty(get(_S1_FOUND, scene, S1Product[])) || _s1_highlight!(scene, _rs_idx(d, "p_granule") + 1)
		return true
	end
	if what == "search"
		W, E, S, N = _s1_box(d)
		d0 = GMT.Dates.Date(DateTime(_rs_get(d, "p_from")))
		d1 = GMT.Dates.Date(DateTime(_rs_get(d, "p_to")))
		d0 <= d1 || error("The period ends before it starts.")
		mode = _S1_MODES[clamp(_rs_idx(d, "p_mode") + 1, 1, length(_S1_MODES))]
		orbit = ("", "ASCENDING", "DESCENDING")[clamp(_rs_idx(d, "p_orbit") + 1, 1, 3)]
		ts = _rs_get(d, "p_track")
		track = isempty(ts) ? 0 : something(tryparse(Int, ts), -1)
		(0 <= track <= 175) || error("The track (relative orbit) is a number from 1 to 175, or empty for any.")
		_rs_prog_show("Asking the Copernicus catalogue for the Sentinel-1 scenes over the region…")
		found, total = try
			_s1_search(prod, mode, W, E, S, N, d0, d1, orbit, track)
		finally
			_rs_prog_close()
		end
		_S1_FOUND[scene] = found
		dir = _s1_folder(d)
		_rs_items(io, "p_granule", String[_s1_label(x, dir) for x in found])
		nfr = _s1_plot_footprints!(scene, found, W, E, S, N)
		_s1_lock_rgwindow(io, scene)                   # the search may have made a map in an empty window
		isempty(found) || _s1_choose!(io, scene, 1)
		_rs_status(io, isempty(found) ? "No $(mode) $(_S1_PRODUCTS[prod][1]) scene over the region in that period." :
		               "$(length(found)) scene(s) in $(nfr) frame(s), newest first." *
		               (total > length(found) ? " The catalogue has $(total): shorten the period to see the rest." : "") *
		               " Choose one in the list, or click inside its footprint in the view (or Pick a scene).")
		return true
	end
	# "pickscene" with a point: the armed "Pick a scene" button. "clickscene": a plain click in the view
	# (GLView), where a click outside every footprint is an ordinary click and is answered with nothing.
	if (what == "pickscene" || what == "clickscene") && !isempty(_rs_get(d, "px"))
		quiet = what == "clickscene"
		found = get(_S1_FOUND, scene, S1Product[])
		if isempty(found)
			quiet && return true
			error("Find the scenes first, then click inside one of the footprints it draws.")
		end
		x, y = _rs_num(d, "px", NaN), _rs_num(d, "py", NaN)
		src = _window_srs(scene)
		if !isempty(src) && !_project_is_geog(src)
			Q = _srs_xy([x y], src, _LONLAT);  x, y = Q[1, 1], Q[1, 2]
		end
		ks = _s1_covering(found, x, y)
		if isempty(ks)
			quiet && return true
			error("No scene found covers $(round(x, digits = 3)), $(round(y, digits = 3)): click inside a footprint.")
		end
		# Clicking the same place again steps to the next scene that covers it.
		cur = _rs_idx(d, "p_granule") + 1
		j = findfirst(==(cur), ks)
		k = ks[j === nothing ? 1 : mod1(j + 1, length(ks))]
		_s1_choose!(io, scene, k)
		p = found[k]
		_rs_status(io, "Chose $(GMT.Dates.format(p.t0, "yyyy-mm-dd HH:MM")) track $(p.track) $(_s1_orb(p))" *
		               (length(ks) > 1 ? ": $(length(ks)) scenes cover that point, click it again for the next." : "."))
		return true
	end
	if what == "pickscene"
		line = _rs_get(d, "picked")
		ks = get(get(_S1_FRAMES, scene, Dict{String,Vector{Int}}()), line, Int[])
		isempty(ks) && error("\"$(line)\" is not a Sentinel-1 footprint: Find the scenes, then click one of the footprints it draws.")
		found = _S1_FOUND[scene]
		_s1_choose!(io, scene, ks[1])
		p = found[ks[1]]
		_rs_status(io, "$(line): chose the newest, $(GMT.Dates.format(p.t0, "yyyy-mm-dd HH:MM"))" *
		               (length(ks) > 1 ? " (the list has the other $(length(ks) - 1))." : "."))
		return true
	end
	what == "download" || what == "open" || error("unknown request: $what")
	p = _s1_selected(scene, d)
	dir = _s1_folder(d)
	f = _s1_fetch(p, dir, d)
	found = _S1_FOUND[scene]
	_rs_items(io, "p_granule", String[_s1_label(x, dir) for x in found])
	_s1_choose!(io, scene, findfirst(==(p), found))
	if what == "download"
		_rs_status(io, "$(f) ($(round(filesize(f) / 2^20, digits = 1)) MB).")
		return true
	end
	_s1_kind(p) in (:grd, :cog) ||
		error("Only a GRD can be shown here (an SLC, OCN or RAW product is downloaded, not displayed): $(f)")
	pol = _S1_POLS[clamp(_rs_idx(d, "p_pol") + 1, 1, length(_S1_POLS))]
	sigma = _rs_idx(d, "p_scale") == 0
	inc = _rs_num(d, "p_res", 0.001)
	inc > 0 || error("The spacing must be positive.")
	box = _rs_on(d, "p_cut") ? _s1_box(d) : nothing
	warp = _rs_on(d, "p_warp")
	_rs_prog_show(warp ? "Resampling the $(pol) band of $(p.name) to longitude/latitude…" :
	                     "Reading the $(pol) band of $(p.name)…")
	G, db = try
		_s1_grd_grid(f, p, pol, sigma, inc, box, warp)
	finally
		_rs_prog_close()
	end
	# Only a SIGMA0 subdataset is calibrated (and gets the dB factor); anything else is the stored DN.
	what_ = db ? "sigma0 $(pol) (dB)" : "amplitude $(pol) (DN)"
	name = "$(what_) — $(_s1_sat(p)) $(GMT.Dates.format(p.t0, "yyyy-mm-dd HH:MM")) track $(p.track) $(_s1_orb(p))"
	recipe = "Sentinel-1 $(basename(f)): $(what_) " * (warp ? "warped to $(inc) deg (gdalwarp -tps -r average)" :
	                                                          "in its radar geometry, pixels as stored")
	_rs_deliver(scene, G, name, recipe; flat = true)
	_rs_release_clicks!(scene, "s1")
	_rs_status(io, "$(name) added." * (sigma && !db ?
	           " GDAL offers no calibrated (SIGMA0) band for this product: these are the uncalibrated values." : ""))
	return true
end
