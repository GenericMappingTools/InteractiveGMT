# hls.jl — NASA HLS (Harmonized Landsat Sentinel-2) time series over an area of interest.
#
# HLS v2.0 is two collections on ONE 30 m grid, the Sentinel-2 MGRS tiling: HLSL30 (Landsat 8/9 OLI)
# and HLSS30 (Sentinel-2 MSI), atmospherically corrected, BRDF-normalised and band-adjusted so the two
# mix in one series. Files are Cloud-Optimized GeoTIFFs, one per band, served by LP DAAC behind NASA
# Earthdata Login.
#
# What this does, in order:
#   1. search CMR-STAC (no login) for the items over the box and period, both products;
#   2. keep ONE MGRS tile (the one covering most of the area; most items breaks a tie) so every date
#      lands on the same pixel grid;
#   3. read the Fmask of each item over the box ONLY (a COG window through /vsicurl/) and drop the
#      dates whose box is not clear enough — a tile's cloud cover says little about one field;
#   4. read the bands the index needs, box only, as reflectance (DN * 0.0001, -9999 = NaN);
#   5. compute the index with THE RemoteS engine (`sp_indices`), never a formula of its own.
#
# The Earthdata login is the one the Satellite dialogs already keep: the urs.earthdata.nasa.gov entry of
# the .netrc file (`_rs_netrc_path`, remotes_gui.jl). GDAL's /vsicurl/ follows LP DAAC's redirect to URS
# and answers it from that file; the URS session cookie is kept in ~/.urs_cookies, the file NASA's own
# wget/curl instructions use.
#
# Collection IDs are the CMR-STAC ones since Sept 2024 ("HLSL30_2.0"; the old "HLSL30.v2.0" form is
# retired).

const _HLS_STAC = "https://cmr.earthdata.nasa.gov/stac/LPCLOUD/search"
const _HLS_COLL = Dict{String,String}("L30" => "HLSL30_2.0", "S30" => "HLSS30_2.0")

# Band role -> file band name, per product. The same band NUMBER is not the same band in L30 and S30
# (NIR is B05 in L30, B8A in S30), so callers ask by role, never by number.
const _HLS_BANDS = Dict{String,Dict{String,String}}(
	"L30" => Dict("blue" => "B02", "green" => "B03", "red" => "B04", "nir" => "B05",
	              "swir1" => "B06", "swir2" => "B07",
	              # TIRS 1 brightness temperature, °C: the COG's own scale (0.01) is applied by the reader.
	              "tir1" => "B10"),
	"S30" => Dict("blue" => "B02", "green" => "B03", "red" => "B04", "redEdge1" => "B05",
	              "redEdge2" => "B06", "redEdge3" => "B07", "nir" => "B8A", "swir1" => "B11",
	              "swir2" => "B12"),
)

# Index -> the band roles it takes, in the order its RemoteS method takes them (spectral_indices.jl).
const _HLS_INDEX = Dict{String,Vector{String}}(
	"NDVI"   => ["red", "nir"],
	"EVI"    => ["blue", "red", "nir"],
	"SAVI"   => ["red", "nir"],
	"MSAVI"  => ["red", "nir"],
	"NDWI"   => ["green", "nir"],
	"MNDWI"  => ["green", "swir1"],     # Xu 2006: MIR = TM band 5, 1.55-1.75 um
	"NBRI"   => ["nir", "swir2"],
	"NDMI"   => ["nir", "swir1"],
	"NDREI1" => ["redEdge1", "redEdge2"],      # S30 only: Landsat has no red-edge bands
	"NDREI2" => ["redEdge1", "redEdge3"],      # S30 only
	"RGB"    => ["red", "green", "blue"],      # not an index: each date's TRUE COLOUR image (`_rgb_image`)
	# Not indices: ONE band per date, as it is read (masked like any index; mean over the region).
	"NIR"         => ["nir"],                  # NIR reflectance (L30 B05, S30 B8A)
	"SWIR"        => ["swir1"],                # SWIR 1 reflectance, 1.61 um (L30 B06, S30 B11)
	"TEMPERATURE" => ["tir1"],                 # brightness temperature, °C (L30 B10): Sentinel-2 has no thermal band
)

# Fmask bits that make a pixel unusable: 0 cirrus, 1 cloud, 2 adjacent to cloud/shadow, 3 cloud shadow,
# 4 snow/ice. Bit 5 (water) and 6-7 (aerosol level) do not.
const _HLS_FMASK_BAD = 0x1f

# One scene of either source: an HLS granule or a Sentinel-2 L2A scene of Earth Search (s2_search).
struct HLSItem
	id::String
	product::String          # "L30" or "S30" (HLS), "S2A"/"S2B"/"S2C" (Sentinel-2 L2A)
	tile::String             # MGRS tile, e.g. "T29SNB"
	time::DateTime
	cloud::Float64           # whole-tile cloud cover, %
	assets::Dict{String,String}    # band name ("B04", "Fmask", "red", "scl", ...) -> https URL
	scale::Float64           # reflectance = DN * scale + offset
	offset::Float64
	fill::Float32            # the DN of a pixel with no data
end

# --- Sentinel-2 L2A at its own 10 m, from Element84's Earth Search (AWS): COGs, no login ----------
const _ES_STAC = "https://earth-search.aws.element84.com/v1/search"
const _ES_COLL = "sentinel-2-l2a"
# Role -> Earth Search asset. B02/B03/B04/B08 are 10 m; red-edge, B8A and SWIR are 20 m. An index on
# 10 m bands only is made at 10 m with NIR = B08; any other is made at 20 m with NIR = B8A (as in S30).
const _ES_BANDS10 = Dict("blue" => "blue", "green" => "green", "red" => "red", "nir" => "nir")
const _ES_BANDS20 = Dict("blue" => "blue", "green" => "green", "red" => "red", "nir" => "nir08",
                         "redEdge1" => "rededge1", "redEdge2" => "rededge2", "redEdge3" => "rededge3",
                         "swir1" => "swir16", "swir2" => "swir22")
# Scene classification (SCL) classes that make a pixel unusable: 0 no data, 1 saturated/defective,
# 3 cloud shadow, 8 cloud (medium), 9 cloud (high), 10 thin cirrus, 11 snow/ice.
const _ES_SCL_BAD = (0, 1, 3, 8, 9, 10, 11)

"""
    items = hls_search(region; from, to, products=["L30","S30"], maxcloud=100)

Search NASA's CMR-STAC for HLS v2.0 items over `region = [W, E, S, N]` (degrees) between the dates
`from` and `to` (`"yyyy-mm-dd"` or a `DateTime`). `maxcloud` drops items whose WHOLE-TILE cloud cover
(%) is above it. No login is needed to search. Returns a `Vector{HLSItem}` sorted by time.
"""
function hls_search(region::Vector{Float64}; from::Union{String,DateTime}, to::Union{String,DateTime},
                    products::Vector{String}=["L30", "S30"], maxcloud::Float64=100.0)::Vector{HLSItem}
	colls = String[]
	for p in products
		haskey(_HLS_COLL, p) || error("unknown HLS product \"$p\": use \"L30\" and/or \"S30\"")
		push!(colls, _HLS_COLL[p])
	end
	# limit=50: a FULL page of 100 got a 502 every time (2026-11-11)
	return _stac_search(_HLS_STAC, join(colls, ','), region, from, to, 50, _hls_item, maxcloud)
end

"""
    items = s2_search(region; from, to, maxcloud=100)

Search Element84's Earth Search for Sentinel-2 L2A scenes (collection `sentinel-2-l2a`, Cloud-Optimized
GeoTIFFs on AWS) over `region = [W, E, S, N]` (degrees) between the dates `from` and `to`. No account
is needed, neither to search nor to read. `maxcloud` drops scenes whose WHOLE-TILE cloud cover (%) is
above it. A scene reprocessed by ESA is listed once, its latest processing. Returns a `Vector{HLSItem}`
sorted by time, `product` = "S2A"/"S2B"/"S2C".
"""
function s2_search(region::Vector{Float64}; from::Union{String,DateTime}, to::Union{String,DateTime},
                   maxcloud::Float64=100.0)::Vector{HLSItem}
	items = _stac_search(_ES_STAC, _ES_COLL, region, from, to, 100, _es_item, maxcloud)
	# The same take (satellite, tile, time) can be listed twice, "_0" and a later "_1" processing: keep
	# the latest, so a date is never counted (and read) twice.
	best = Dict{Tuple{String,String,DateTime},HLSItem}()
	for it in items
		k = (it.product, it.tile, it.time)
		(!haskey(best, k) || _es_seq(it.id) > _es_seq(best[k].id)) && (best[k] = it)
	end
	return sort!(collect(values(best)), by = it -> it.time)
end

_es_seq(id::String)::Int = (m = match(r"_(\d+)_L2A$", id); m === nothing ? 0 : parse(Int, m[1]))

# Both catalogues are STAC: one GET per page, the next page's address in links[rel=next]. `item`
# turns a feature into an HLSItem (or nothing).
function _stac_search(stac::String, colls::String, region::Vector{Float64}, from::Union{String,DateTime},
                      to::Union{String,DateTime}, limit::Int, item::F, maxcloud::Float64)::Vector{HLSItem} where {F}
	length(region) == 4 || error("region must be [W, E, S, N]")
	W, E, S, N = region
	(W < E && S < N) || error("region must have W < E and S < N")
	t0 = isa(from, DateTime) ? from : DateTime(from)
	t1 = isa(to, DateTime) ? to : DateTime(to) + Day(1) - Second(1)
	t0 <= t1 || error("the period ends before it starts")
	url = "$(stac)?collections=$(colls)&bbox=$(W),$(S),$(E),$(N)" *
	      "&datetime=$(_shub_esc(string(t0, "Z/", t1, "Z")))&limit=$(limit)"
	items = HLSItem[]
	while !isempty(url)
		js = _shub_json(_hls_get(url))
		for f in get(js, "features", Any[])
			it = item(f)
			(it !== nothing && it.cloud <= maxcloud) && push!(items, it)
		end
		url = ""
		for l in get(js, "links", Any[])
			(isa(l, Dict) && get(l, "rel", "") == "next") && (url = _shub_str(l, "href"); break)
		end
	end
	return sort!(items, by = it -> it.time)
end

# One page of the search. CMR-STAC answers an occasional 502/503 on a page that works a second later
# (seen on a year-long search, page 2): such an answer is asked again, twice, before it is an error.
function _hls_get(url::String)::String
	for k in 1:3
		try
			return _shub_http_get(url; timeout = 120)
		catch e
			(k < 3 && occursin(r"answered 5\d\d", sprint(showerror, e))) || rethrow()
			sleep(2.0 * k)
		end
	end
	return ""
end

# One STAC feature -> HLSItem, or nothing when it is not an HLS granule this file understands.
function _hls_item(f)::Union{HLSItem,Nothing}
	isa(f, Dict) || return nothing
	id = _shub_str(f, "id")
	m = match(r"^HLS\.(L30|S30)\.(T\w{5})\.", id)
	m === nothing && return nothing
	props = get(f, "properties", Dict{String,Any}())
	ts = _shub_str(props, "datetime")
	isempty(ts) && return nothing
	t = DateTime(first(replace(ts, "Z" => ""), 23))
	cc = get(props, "eo:cloud_cover", nothing)
	assets = Dict{String,String}()
	for (k, a) in get(f, "assets", Dict{String,Any}())
		href = _shub_str(a, "href")
		startswith(href, "https://") && endswith(href, ".tif") && (assets[k] = href)
	end
	# Scale 1, offset 0: an HLS COG is Int16 with its OWN scale (0.0001) and fill (-9999) in its
	# metadata, and the reader (GMT.gd2gmt) already applies both, so a band arrives as reflectance with
	# NaN holes. Scaling it again here sent red 0.117 to 0.0000117: the normalized differences cancel
	# the scale and looked right, SAVI/MSAVI/EVI (which add constants) collapsed to ~0.
	return HLSItem(id, String(m[1]), String(m[2]), t, isa(cc, Real) ? Float64(cc) : NaN, assets, 1.0, 0.0, -9999f0)
end

# One Earth Search feature ("S2B_29SNC_20261030_0_L2A") -> HLSItem. The scale is the scene's own
# (raster:bands of its red band). The OFFSET is not taken from there blindly: since processing baseline
# 04.00 (2022) L2A DNs carry a +1000 shift, and Earth Search removes it from the pixels itself when it
# says `earthsearch:boa_offset_applied = true` — while raster:bands still lists offset -0.1. Applying it
# again sent red to -0.02 and NDVI to 1.18 on a field where HLS S30 of the same take gives 0.525; with
# offset 0 Sentinel-2 gives 0.520 (Faro, 2024-04-13). So: flag true -> 0, else raster:bands.
function _es_item(f)::Union{HLSItem,Nothing}
	isa(f, Dict) || return nothing
	id = _shub_str(f, "id")
	m = match(r"^(S2[A-D])_(\d{1,2}[A-Z]{3})_\d{8}_\d+_L2A$", id)
	m === nothing && return nothing
	props = get(f, "properties", Dict{String,Any}())
	ts = _shub_str(props, "datetime")
	isempty(ts) && return nothing
	t = DateTime(first(replace(ts, "Z" => ""), 23))
	cc = get(props, "eo:cloud_cover", nothing)
	assets = Dict{String,String}()
	scale, offset = 0.0001, 0.0
	for (k, a) in get(f, "assets", Dict{String,Any}())
		href = _shub_str(a, "href")
		(startswith(href, "https://") && endswith(href, ".tif")) || continue
		assets[k] = href
		if k == "red"
			rb = get(a, "raster:bands", nothing)
			if isa(rb, Vector) && !isempty(rb) && isa(rb[1], Dict)
				s = get(rb[1], "scale", nothing);   isa(s, Real) && (scale = Float64(s))
				o = get(rb[1], "offset", nothing);  isa(o, Real) && (offset = Float64(o))
			end
		end
	end
	get(props, "earthsearch:boa_offset_applied", false) === true && (offset = 0.0)
	tile = "T" * lpad(String(m[2]), 5, '0')
	return HLSItem(id, String(m[1]), tile, t, isa(cc, Real) ? Float64(cc) : NaN, assets, scale, offset, 0f0)
end

# The GDAL settings an Earthdata COG read needs. The .netrc and cookie paths go through
# `_gmt_safe_path` (the 8.3 short form when the real one has non-ASCII characters or spaces): GDAL hands
# them to its curl, which on Windows opens a file by its ANSI name, so C:\Users\João\.netrc is a file it
# never finds — no login is sent and every open fails, while Julia (wide-character paths) reads the same
# file fine. `gdaldiag.jl` reports the path exactly as handed over.
#
# GDAL's curl does not read every .netrc the way Julia's does: a password that STARTS with '#' is a comment
# to it (empty password -> URS answers 401, "Authentication problem" in the GDAL log), while Julia's curl
# keeps it (verified 2026-12-17 with a local server echoing the Basic header). So the URS login is made
# here, with the credentials `_rs_netrc_get` parsed, and the session cookie goes into the file GDAL reads:
# GDAL's request to URS then carries the session and the .netrc is never needed.
const _HLS_URS_PROBE = "https://data.lpdaac.earthdatacloud.nasa.gov/lp-prod-protected/HLSL30.020/probe.tif"
const _HLS_URS_LOCK = ReentrantLock()
const _HLS_URS_T = Ref(0.0)
function _hls_prime_urs(ck::String)
	lock(_HLS_URS_LOCK) do
		time() - _HLS_URS_T[] < 3600 && return
		u, p = InteractiveGMT._rs_netrc_get(InteractiveGMT._rs_netrc_path(), InteractiveGMT._RS_URS)
		(isempty(u) || isempty(p)) && return
		try
			D = InteractiveGMT.Downloads;  C = D.Curl
			req(url, auth) = (dl = D.Downloader();
				dl.easy_hook = (easy, info) -> (C.setopt(easy, C.CURLOPT_COOKIEFILE, ck); C.setopt(easy, C.CURLOPT_COOKIEJAR, ck);
				                                C.setopt(easy, C.CURLOPT_FOLLOWLOCATION, 0);
				                                auth && (C.setopt(easy, C.CURLOPT_HTTPAUTH, Clong(~(1 << 2))); C.setopt(easy, C.CURLOPT_USERPWD, u * ":" * p)));
				D.request(url; output = devnull, timeout = 30, throw = false, downloader = dl))
			r = req(_HLS_URS_PROBE, false)               # LP DAAC answers with the URS login address (state included)
			k = findfirst(h -> lowercase(h.first) == "location" && startswith(h.second, "https://urs.earthdata.nasa.gov/"), r.headers)
			k === nothing && return
			r = req(r.headers[k].second, true)           # the login, with the credentials as parsed HERE
			r.status in (302, 303) && (_HLS_URS_T[] = time())
		catch
		end
	end
	return
end

function _hls_gdal_opts()::Vector{Pair{String,String}}
	_hls_prime_urs(joinpath(homedir(), ".urs_cookies"))
	ck = InteractiveGMT._gmt_safe_path(joinpath(homedir(), ".urs_cookies"); quoted = false)
	return ["GDAL_HTTP_NETRC" => "YES",
	        "GDAL_HTTP_NETRC_FILE" => InteractiveGMT._gmt_safe_path(InteractiveGMT._rs_netrc_path(); quoted = false),
	        "GDAL_HTTP_COOKIEFILE" => ck,
	        "GDAL_HTTP_COOKIEJAR" => ck,
	        "GDAL_DISABLE_READDIR_ON_OPEN" => "EMPTY_DIR",
	        "GDAL_HTTP_MAX_RETRY" => "3", "GDAL_HTTP_RETRY_DELAY" => "2"]
end

# Run `f(opts)` with those settings, set on THIS thread only so no other /vsicurl/ user of the session
# (EMODnet's zips, IPMA's radar) is touched.
_hls_with_gdal(f::F) where {F} = (opts = _hls_gdal_opts(); InteractiveGMT._gdal_with_config(() -> f(opts), opts))

# THE open of an HLS / Earth Search COG: a failure is a `GdalOpenError` carrying the whole call and GDAL's
# own reason, which the dialog turns into its diagnosis window (gdaldiag.jl).
_hls_open(href::String, opts::Vector{Pair{String,String}})::Ptr{Cvoid} = InteractiveGMT._gdal_open_remote("/vsicurl/" * href, opts)

# One band of one item over the box, as Float32 (raw DNs; scaling is the caller's). The reads run in
# parallel, so this is NOT GMT.gdaltranslate (whose wrapper shares a /vsimem/ destination and global
# state between calls) but the GDAL calls under it, as emodnet.jl makes them on a worker thread:
# GDALOpenEx + GDALTranslate into an in-memory (MEM) dataset + gd2gmt.
function _hls_read(href::String, W::Float64, E::Float64, S::Float64, N::Float64)::GMTgrid
	opts = ["-of", "MEM", "-projwin", string(W), string(N), string(E), string(S),
	        "-projwin_srs", "EPSG:4326", "-ot", "Float32"]
	return _hls_translate(href, opts)
end

# The same band read on the pixels of `R` (an earlier read of the same tile): its window in the tile's
# own coordinates and its size, so a 20 m band (or the 20 m SCL) lands cell for cell on a 10 m grid.
function _hls_read_on(href::String, R::GMTgrid)::GMTgrid
	h = R.registration == 0 ? 0.5 : 0.0
	x0, x1 = R.range[1] - h * R.inc[1], R.range[2] + h * R.inc[1]
	y0, y1 = R.range[3] - h * R.inc[2], R.range[4] + h * R.inc[2]
	nx, ny = round(Int, (x1 - x0) / R.inc[1]), round(Int, (y1 - y0) / R.inc[2])
	opts = ["-of", "MEM", "-projwin", string(x0), string(y1), string(x1), string(y0),
	        "-outsize", string(nx), string(ny), "-r", "nearest", "-ot", "Float32"]
	return _hls_translate(href, opts)
end

# The tile's whole raster extent (x0, x1, y0, y1) in its own CRS: the header only, no pixel read.
function _hls_extent(href::String)::NTuple{4,Float64}
	G = GMT.Gdal
	return _hls_with_gdal() do opts
		ds = _hls_open(href, opts)
		try
			gt = zeros(Float64, 6)
			ccall((:GDALGetGeoTransform, GMT.libgdal), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), ds, gt)
			nx = Int(ccall((:GDALGetRasterXSize, GMT.libgdal), Cint, (Ptr{Cvoid},), ds))
			ny = Int(ccall((:GDALGetRasterYSize, GMT.libgdal), Cint, (Ptr{Cvoid},), ds))
			xa, xb = gt[1], gt[1] + nx * gt[2]
			ya, yb = gt[4], gt[4] + ny * gt[6]
			return (min(xa, xb), max(xa, xb), min(ya, yb), max(ya, yb))
		finally
			G.GDALClose(ds)
		end
	end
end

# How many pixels of the working area (the pixels of `R` not `outside` the field) have their centre
# inside the tile's raster extent `ext`. A field across a tile edge is only partly on that tile: the rest
# is no data on EVERY date, which no clear-sky threshold can ever pass.
function _hls_covered(R::GMTgrid, outside::BitArray, ext::NTuple{4,Float64})::Int
	K = deepcopy(R)
	fill!(K.z, 0f0)
	Z = InteractiveGMT._zmat(K)
	nx, ny = InteractiveGMT._grid_dims(K)
	h = R.registration == 1 ? 0.5 : 0.0
	x0, y0 = R.range[1] + h * R.inc[1], R.range[3] + h * R.inc[2]
	for ix in 1:nx, iy in 1:ny
		x, y = x0 + (ix - 1) * R.inc[1], y0 + (iy - 1) * R.inc[2]
		(ext[1] <= x <= ext[2] && ext[3] <= y <= ext[4]) && (Z[iy, ix] = 1f0)
	end
	return count(j -> !outside[j] && K.z[j] != 0f0, eachindex(K.z))
end

function _hls_translate(href::String, opts::Vector{String})::GMTgrid
	G = GMT.Gdal
	return _hls_with_gdal() do cfg
		ds = _hls_open(href, cfg)
		try
			o = G.GDALTranslateOptionsNew(opts, C_NULL)
			r = G.GDALTranslate("", ds, o, Ref{Cint}(0))
			G.GDALTranslateOptionsFree(o)
			r == C_NULL && error("gdal_translate failed on $href")
			try
				return GMT.gd2gmt(G.Dataset(r))
			finally
				G.GDALClose(r)
			end
		finally
			G.GDALClose(ds)
		end
	end
end

# Most of a read's time is waiting on the network (the URS redirect, then the ranges), so the reads run
# concurrently: one Julia thread task each, at most this many at once. Serial on a 1-thread session.
# `tick()` runs after each read IN THE CALLING TASK, and only there. In the viewer that task is the one
# inside the dialog's button handler, and `tick` reports progress, which runs Qt's event loop. Ticking
# from asyncmap's own tasks (as this did) had up to eight tasks entering Qt's event loop on their own
# stacks while the button handler's task sat suspended in the middle of Qt's dispatch: the nested-loop
# crash `gmtvtk_process_events` guards against, through a door it does not guard (a Qt abort, "Cannot
# make QOpenGLContext current in a different thread", seen on the year-long series of the HLS tutorial).
const _HLS_NTASKS = 8
function _hls_pmap(f::F, xs::Vector{String}, tick::T = () -> nothing) where {F,T}
	Threads.nthreads() == 1 && return [(r = f(x); tick(); r) for x in xs]
	sem = Base.Semaphore(_HLS_NTASKS)
	tasks = [Threads.@spawn(Base.acquire(() -> f(x), sem)) for x in xs]
	return map(t -> (r = fetch(t); tick(); r), tasks)
end

"""
    S = hls_series(region; from, to, index="NDVI", products=["L30","S30"], maxcloud=80,
                   minclear=0.8, tile="", save="", polygon=nothing)
    S = hls_series(; polygon, from, to, ...)

Time series of a spectral index from NASA HLS v2.0 over `region = [W, E, S, N]` (degrees), between the
dates `from` and `to`. Only the region's pixels are read (COG windows), never whole tiles.

- `polygon`: a FIELD as the working area — a GMTdataset (or a vector of them, e.g. what `gmtread` gives
  for a GeoJSON or shapefile; a projected one is converted with its own CRS), or a Mx2 matrix (or a
  vector of them) of longitude/latitude vertices. The region becomes the polygon's bounding box, every
  pixel whose centre is outside the polygon is NaN, and the clear share and the mean are taken over
  the pixels inside it only. Several polygons: their union (a ring inside another is not a hole).

- `index`: one of NDVI, EVI, SAVI, MSAVI, NDWI, MNDWI, NBRI, NDMI (both products), NDREI1, NDREI2
  (Sentinel-2 only: Landsat has no red-edge bands, so L30 items are skipped for those); or ONE band per
  date, as read: NIR (NIR reflectance), SWIR (SWIR 1 reflectance, 1.61 um), TEMPERATURE (brightness
  temperature in °C, Landsat TIRS band 10: L30 only, S30 items are skipped); or RGB (true colour).
- `maxcloud`: drop items whose whole-tile cloud cover (%) is above this, before reading anything.
- `minclear`: keep a date only if at least this fraction of the region's pixels is clear in its Fmask
  (not cirrus, cloud, cloud-adjacent, shadow or snow).
- `tile`: MGRS tile to use (e.g. "T29SNB"). Empty: the tile that covers most of the region (the most items breaks a tie), so every
  date is on the same pixel grid.
- `save`: where the results go. The series is ONE cube (one layer per date) and never one file per date.
  - empty (default): nothing is written; the cube and the series are returned in memory.
  - a folder: the cube is written there as `cube.nc` and the series as `series.csv`.
  - a file name: the cube is written under that name (`.nc` when it has no extension) and the series
    beside it as `<name>_series.csv`.
- `progress`: a function `(percent::Int, message::String)` called as the work advances.

Needs a NASA Earthdata login in the .netrc file (`urs.earthdata.nasa.gov` entry), the one the Account
tab of the HLS time series dialog (and of MODIS scenes) saves.

Returns a NamedTuple `(time, product, cube, grids, mean, clear, tile, series)`: the dates, "L30"/"S30" of
each, the index cube (a 3-D `GMTgrid`, one layer per date, masked pixels NaN, `v` = the dates in decimal
years, `names` = index, product and date of each layer), `grids` (empty: the dates are the cube's
layers), the region mean of each date, the clear fraction of each, the MGRS tile, and the series as a
`GMTdataset` (decimal year, mean, clear fraction; the product as text).
"""
function hls_series(region::Vector{Float64}=Float64[]; from::Union{String,DateTime}, to::Union{String,DateTime},
                    index::String="NDVI", products::Vector{String}=["L30", "S30"], maxcloud::Float64=80.0,
                    minclear::Float64=0.8, tile::String="", save::String="",
                    polygon = nothing, progress = (p, m) -> nothing)
	rings = _hls_rings(polygon)
	region = _hls_work_region(region, rings)
	idx = uppercase(index)
	haskey(_HLS_INDEX, idx) || error("unknown index \"$index\": use one of $(join(sort!(collect(keys(_HLS_INDEX))), ", "))")
	roles = _HLS_INDEX[idx]
	prods = filter(p -> all(r -> haskey(_HLS_BANDS[p], r), roles), products)
	isempty(prods) && error("$idx needs bands ($(join(roles, ", "))) that $(join(products, "/")) does not have")
	u, p = InteractiveGMT._rs_netrc_get(InteractiveGMT._rs_netrc_path(), InteractiveGMT._RS_URS)
	(isempty(u) || isempty(p)) &&
		error("HLS data need a NASA Earthdata login: save it in the Account tab of the HLS time series dialog " *
		      "(or add a 'machine urs.earthdata.nasa.gov' entry to $(InteractiveGMT._rs_netrc_path())).")
	files = _hls_save_paths(save)
	progress(2, "Searching NASA's CMR-STAC for HLS $(join(prods, " + ")) items over the region…")
	items = hls_search(region; from = from, to = to, products = prods, maxcloud = maxcloud)
	isempty(items) && error("no HLS item over that region and period (with whole-tile cloud <= $(maxcloud) %)")
	key(it::HLSItem, r::String)::String = _HLS_BANDS[it.product][r]
	return _index_series(items, region, rings, idx, roles, key, "Fmask", _fmask_bad, minclear, tile, files, progress)
end

"""
    S = s2_series(region; from, to, index="NDVI", maxcloud=80, minclear=0.8, tile="", save="",
                  polygon=nothing, progress)

The same time series as `hls_series`, from Sentinel-2 L2A at its own resolution (Element84's Earth
Search, AWS, no account): **10 m** for the indices made of blue, green, red and NIR (NDVI, EVI, SAVI,
MSAVI, NDWI; NIR = B08), **20 m** for those that need a red-edge or SWIR band (NDMI, MNDWI, NBRI,
NDREI1, NDREI2; NIR = B8A). Clouds come from the scene classification (SCL: no data, saturated, cloud
shadow, cloud, cirrus and snow are masked). Landsat is not mixed in: its grid and bands differ.

`polygon` and `save`: exactly as in `hls_series` (one cube, in memory or written; never one file per date).

Returns the same NamedTuple as `hls_series`; `product` is "S2A", "S2B" or "S2C".
"""
function s2_series(region::Vector{Float64}=Float64[]; from::Union{String,DateTime}, to::Union{String,DateTime},
                   index::String="NDVI", maxcloud::Float64=80.0, minclear::Float64=0.8, tile::String="",
                   save::String="", polygon = nothing, progress = (p, m) -> nothing)
	rings = _hls_rings(polygon)
	region = _hls_work_region(region, rings)
	idx = uppercase(index)
	haskey(_HLS_INDEX, idx) || error("unknown index \"$index\": use one of $(join(sort!(collect(keys(_HLS_INDEX))), ", "))")
	roles = _HLS_INDEX[idx]
	all(r -> haskey(_ES_BANDS20, r), roles) ||
		error("Sentinel-2 has no thermal band: $(idx) comes from Landsat only (HLS L30).")
	bands = all(r -> haskey(_ES_BANDS10, r), roles) ? _ES_BANDS10 : _ES_BANDS20
	files = _hls_save_paths(save)
	progress(2, "Searching Earth Search for Sentinel-2 L2A scenes over the region…")
	items = s2_search(region; from = from, to = to, maxcloud = maxcloud)
	isempty(items) && error("no Sentinel-2 scene over that region and period (with whole-tile cloud <= $(maxcloud) %)")
	key(it::HLSItem, r::String)::String = bands[r]
	return _index_series(items, region, rings, idx, roles, key, "scl", _scl_bad, minclear, tile, files, progress)
end

# `save` -> (cube file, series file); ("", "") = everything stays in memory. A folder (an existing one,
# or a name ending in a separator) gets `cube.nc` + `series.csv`; a file name is the cube's (.nc when it
# has no extension) and the series goes beside it as `<name>_series.csv`. Checked BEFORE anything is
# downloaded: a folder that does not exist is said at once, not after minutes of reads.
function _hls_save_paths(save::String)::Tuple{String,String}
	s = strip(save)
	isempty(s) && return ("", "")
	s = String(s)
	if isdir(s) || endswith(s, '/') || endswith(s, '\\')
		isdir(s) || error("the folder \"$s\" does not exist")
		return (joinpath(s, "cube.nc"), joinpath(s, "series.csv"))
	end
	stem, ext = splitext(s)
	isempty(ext) && (s *= ".nc")
	d = dirname(abspath(s))
	isdir(d) || error("the folder \"$d\" does not exist")
	return (s, joinpath(dirname(s), basename(stem) * "_series.csv"))
end

# --- the field polygon ---------------------------------------------------------------------------
# `polygon=` as closed lon/lat rings (Mx2, first vertex repeated at the end), whatever it came as.
_hls_rings(::Nothing)::Vector{Matrix{Float64}} = Matrix{Float64}[]
_hls_rings(M::Matrix{Float64})::Vector{Matrix{Float64}} = _hls_rings([M])
_hls_rings(D::GMTdataset)::Vector{Matrix{Float64}} = _hls_rings([D])
_hls_rings(v::Vector{Matrix{Float64}})::Vector{Matrix{Float64}} = Matrix{Float64}[_hls_ring(M) for M in v]
function _hls_rings(Ds::Vector{<:GMTdataset})::Vector{Matrix{Float64}}
	out = Matrix{Float64}[]
	InteractiveGMT._header_crs!(Ds)			# a plain gmtread leaves a `> "+proj=…"` header as text
	for D in Ds
		isempty(D.data) && continue			# a geometry-less entry of an OGR read (or a failed read): no ring
		M = Matrix{Float64}(D.data[:, 1:2])
		crs = isempty(D.proj4) ? D.wkt : D.proj4
		(isempty(crs) || InteractiveGMT._project_is_geog(crs)) ||
			(M = InteractiveGMT._vector_xy_project(M, crs, InteractiveGMT._LONLAT))
		push!(out, _hls_ring(M))
	end
	isempty(out) && error("the polygon file holds no vertices (empty, or a format that was not read)")
	return out
end

function _hls_ring(M::Matrix{Float64})::Matrix{Float64}
	size(M, 2) >= 2 || error("a polygon needs two columns (longitude, latitude)")
	P = M[:, 1:2]
	(size(P, 1) >= 1 && P[1, :] != P[end, :]) && (P = vcat(P, P[1:1, :]))
	size(P, 1) >= 4 || error("a polygon needs at least three vertices (it has $(size(P, 1) - 1))")
	all(isfinite, P) || error("a polygon has a vertex that is not a number")
	(all(x -> -360 <= x <= 360, P[:, 1]) && all(y -> -90 <= y <= 90, P[:, 2])) ||
		error("the polygon's vertices are not longitudes/latitudes")
	return P
end

# The region the work is done over: the polygons' bounding box when there are polygons, else `region`.
function _hls_work_region(region::Vector{Float64}, rings::Vector{Matrix{Float64}})::Vector{Float64}
	isempty(rings) || return [minimum(minimum(view(P, :, 1)) for P in rings), maximum(maximum(view(P, :, 1)) for P in rings),
	                          minimum(minimum(view(P, :, 2)) for P in rings), maximum(maximum(view(P, :, 2)) for P in rings)]
	length(region) == 4 || error("give the region [W, E, S, N], or a polygon")
	return region
end

# Which pixels of `R` (a read of the tile, in its own UTM) have their CENTRE outside every ring: true =
# outside. In R's own memory order — the order its z, the cloud masks and the bands all lie in — through
# `_zmat`, the one (iy, ix) accessor, on a copy of R used as the mask's carrier.
function _hls_outside(R::GMTgrid, rings::Vector{Matrix{Float64}})::BitArray
	srs = isempty(R.proj4) ? R.wkt : R.proj4
	isempty(srs) && error("the tile's grid carries no coordinate system: the polygon cannot be placed on it")
	P = Matrix{Float64}[InteractiveGMT._vector_xy_project(r, "", srs) for r in rings]
	box = [(minimum(view(p, :, 1)), maximum(view(p, :, 1)), minimum(view(p, :, 2)), maximum(view(p, :, 2))) for p in P]
	K = deepcopy(R)
	fill!(K.z, 1f0)
	Z = InteractiveGMT._zmat(K)
	nx, ny = InteractiveGMT._grid_dims(K)
	h = R.registration == 1 ? 0.5 : 0.0
	x0, y0 = R.range[1] + h * R.inc[1], R.range[3] + h * R.inc[2]
	for ix in 1:nx, iy in 1:ny
		x, y = x0 + (ix - 1) * R.inc[1], y0 + (iy - 1) * R.inc[2]
		for (p, b) in zip(P, box)
			(b[1] <= x <= b[2] && b[3] <= y <= b[4]) || continue
			if GMT.inpolygon(x, y, p) >= 0
				Z[iy, ix] = 0f0
				break
			end
		end
	end
	return K.z .!= 0f0
end

# The two cloud masks, as "is this pixel unusable": HLS Fmask bits, Sentinel-2 SCL classes.
_fmask_bad(v::Float32)::Bool = !(v >= 0 && v <= 255) || (UInt8(v) & _HLS_FMASK_BAD) != 0
_scl_bad(v::Float32)::Bool = !(v >= 0 && v <= 255) || (round(Int, v) in _ES_SCL_BAD)

# THE series, whatever the source: one MGRS tile, every date's cloud mask over the region first (pass 1),
# then the bands of the dates clear enough (pass 2), all on ONE pixel grid (the first date's first
# band), scaled to reflectance, masked, and the index made by the RemoteS engine. `key(item, role)` is
# the asset holding that band role; `maskkey` the mask asset; `isbad` reads a mask value.
function _index_series(items::Vector{HLSItem}, region::Vector{Float64}, rings::Vector{Matrix{Float64}},
                       idx::String, roles::Vector{String},
                       key::FK, maskkey::String, isbad::FB, minclear::Float64, tile::String,
                       files::Tuple{String,String}, progress) where {FK,FB}
	filter!(it -> haskey(it.assets, maskkey) && all(r -> haskey(it.assets, key(it, r)), roles), items)
	isempty(items) && error("no scene over that region has the bands $(join(roles, ", "))")
	isempty(tile) || filter!(it -> it.tile == tile, items)
	isempty(items) && error("no scene on tile $tile has the bands $(join(roles, ", "))")

	W, E, S, N = region
	rgb = (idx == "RGB")                       # true colour: one IMAGE per date, no index, no mean
	times = DateTime[];  prodv = String[];  grids = Union{GMTgrid,GMTimage}[];  means = Float64[];  clears = Float64[]
	# THE TILE: the one that COVERS the working area, never just the one with the most dates. Neighbouring
	# MGRS tiles overlap, and a field near a tile edge is often whole on one and cut on the other; on the
	# cut one its missing part is no data on every date, so no date could ever be clear enough. Each
	# candidate is scored by how many of the area's pixels lie inside its raster extent; the most dates
	# only break a tie.
	# The pixel grid every read lands on: the region's window of the chosen tile's first date's first band.
	tiles = unique(it.tile for it in items)
	best = (-1, -1);  Rb = nothing;  outside = falses(0, 0)
	for (i, t) in enumerate(tiles)
		progress(3 + i, "Tile $(t): setting up the pixel grid…")
		it1 = items[findfirst(it -> it.tile == t, items)]
		href = it1.assets[key(it1, roles[1])]
		Rt = _hls_read(href, W, E, S, N)
		ot = isempty(rings) ? falses(size(Rt.z)) : _hls_outside(Rt, rings)
		cov = length(tiles) == 1 ? 0 : _hls_covered(Rt, ot, _hls_extent(href))
		score = (cov, count(it -> it.tile == t, items))
		score > best && ((best, tile, Rb, outside) = (score, t, Rt, ot))
	end
	R::GMTgrid = Rb
	filter!(it -> it.tile == tile, items)
	rd(h::String) = _hls_read_on(h, R)
	# THE FIELD, when a polygon is the working area: a pixel outside it is masked exactly like a cloud,
	# and the clear share is counted over the field's own pixels, never the box's.
	nout = count(outside)
	nout == length(outside) && error("the polygon covers no pixel centre of tile $(tile)'s grid: it is smaller than a pixel")

	# Pass 1: every item's mask over the box, all at once; keep the dates clear enough.
	n1 = length(items);  d1 = Ref(0)
	progress(5, "Tile $(tile): reading the cloud masks of $(n1) dates…")
	fms = _hls_pmap(rd, String[it.assets[maskkey] for it in items],
	                () -> (d1[] += 1; progress(5 + 30 * d1[] ÷ n1, "Tile $(tile): cloud mask $(d1[]) of $(n1) read")))
	keep = Int[];  bads = BitMatrix[];  clr = Float64[];  clearest = 0.0
	for (k, Fm) in enumerate(fms)
		fm = Fm.z
		size(fm) == size(outside) || error("$(items[k].id): its cloud mask window differs in size from the grid's")
		bad = falses(size(fm))
		@inbounds for j in eachindex(fm)
			bad[j] = outside[j] || isbad(fm[j])
		end
		clear = 1.0 - (count(bad) - nout) / (length(bad) - nout)
		clearest = max(clearest, clear)
		clear < minclear && continue
		push!(keep, k);  push!(bads, bad);  push!(clr, clear)
	end

	# Pass 2: the bands of the kept dates, every (date, band) window at once.
	nb = length(roles)
	hrefs = String[items[k].assets[key(items[k], r)] for k in keep for r in roles]
	n2 = length(hrefs);  d2 = Ref(0)
	isempty(keep) || progress(35, "$(length(keep)) of $(n1) dates clear enough: reading their $(join(roles, ", ")) bands…")
	bandv = _hls_pmap(rd, hrefs,
	                  () -> (d2[] += 1; progress(35 + 60 * d2[] ÷ n2, "Band $(d2[]) of $(n2) read ($(length(keep)) dates)")))
	# THE CUBE, one layer per date, filled in place as each date's index is made: the dates are never
	# separate grids (nor separate files). Trimmed at the end only if a date came out all NaN.
	z3 = rgb ? Array{Float32,3}(undef, 0, 0, 0) : Array{Float32,3}(undef, size(R.z)..., length(keep))
	g1 = nothing;  lnames = String[];  nl = 0
	for (i, k) in enumerate(keep)
		it, bad, clear = items[k], bads[i], clr[i]
		bands = GMTgrid[bandv[(i - 1) * nb + j] for j in 1:nb]
		sc, of, fv = Float32(it.scale), Float32(it.offset), it.fill
		scaled = (sc != 1 || of != 0)          # false for HLS: its reader already scaled it
		for (j, B) in enumerate(bands)
			size(B.z) == size(bad) || error("$(it.id): band $(roles[j]) and mask windows differ in size")
			z = B.z
			if scaled
				@inbounds for q in eachindex(z)
					z[q] = (z[q] == fv || bad[q]) ? NaN32 : z[q] * sc + of
				end
			else
				@inbounds for q in eachindex(z)
					bad[q] && (z[q] = NaN32)
				end
			end
		end
		if rgb
			push!(times, it.time);  push!(prodv, it.product);  push!(grids, _rgb_image(bands...))
			push!(means, NaN);  push!(clears, clear)
			continue
		end
		# One band (NIR, SWIR, Temperature) is its own value: no index to make.
		v = nb == 1 ? bands[1].z :
		    nb == 3 ? sp_indices(bands[1].z, bands[2].z, bands[3].z; index = idx) :
		              sp_indices(bands[1].z, bands[2].z; index = idx)
		# The engine writes 0 where it clips; the masked pixels go back to NaN.
		G = bands[1]
		z = G.z
		@inbounds for q in eachindex(z)
			z[q] = isnan(z[q]) ? NaN32 : v[q]
		end
		for b in bands[2:end]
			@inbounds for q in eachindex(z)  isnan(b.z[q]) && (z[q] = NaN32)  end
		end
		s = 0.0;  c = 0
		@inbounds for q in eachindex(z)
			isnan(z[q]) || (s += z[q];  c += 1)
		end
		c == 0 && continue
		nl += 1
		copyto!(view(z3, :, :, nl), z)
		g1 === nothing && (g1 = G)
		push!(lnames, "$idx $(it.product) $(Date(it.time))")
		push!(times, it.time);  push!(prodv, it.product)
		push!(means, s / c);  push!(clears, clear)
	end
	(rgb ? isempty(grids) : nl == 0) && error("no date over that region (tile $(tile), $(length(items)) dates) is at least " *
	      "$(round(Int, 100 * minclear)) % clear: the clearest is $(round(Int, 100 * clearest)) %")

	cube = nothing
	dy = Float64[GMT.yeardecimal(t) for t in times]
	if !rgb
		nl < size(z3, 3) && (z3 = z3[:, :, 1:nl])
		# THE in-RAM cube builder (drop.jl): it carries the layout and the CRS the slabs were read with.
		cube = InteractiveGMT._cube_from_slabs(z3, g1)
		lo, hi = InteractiveGMT._finite_extrema(z3)
		cube.v = dy;  cube.names = lnames;  cube.z_unit = "Decimal year"
		cube.range[5], cube.range[6] = lo, hi
		length(cube.range) >= 8 && ((cube.range[7], cube.range[8]) = (dy[1], dy[end]))
		# The layer step GMT checks the dates against (they are not evenly spaced; `v` holds each one).
		length(cube.inc) >= 3 && nl > 1 && (cube.inc[3] = (dy[end] - dy[1]) / (nl - 1))
	end
	series = rgb ? GMT.mat2ds(hcat(dy, clears); colnames = ["time", "clear_fraction"], text = prodv) :
	               GMT.mat2ds(hcat(dy, means, clears); colnames = ["time", "$(lowercase(idx))_mean", "clear_fraction"], text = prodv)

	cubef, csvf = files
	if !isempty(csvf)
		progress(96, rgb ? "Writing the series to $(csvf)…" : "Writing the cube to $(cubef) and the series to $(csvf)…")
		# THE cube writer (drop.jl `_write_cube_nc`), the dates as the time coordinate (not evenly spaced).
		rgb || InteractiveGMT._write_cube_nc(cubef, cube, cube.v; dim_name = "time", dim_units = "Decimal year")
		_hls_write_series_csv(csvf, times, prodv, means, clears, idx)
	end
	return (time = times, product = prodv, cube = cube, grids = grids, mean = means, clear = clears, tile = tile,
	        series = series)
end

# THE series writer: one line per date (date, the index's mean, clear fraction, product). The run's own
# save and Scene Objects' "Save as" on the in-memory series (drop.jl `_on_table_row`) both write with it.
# `idx` "RGB" has no mean column.
function _hls_write_series_csv(path::String, times, prodv, means, clears, idx::String)::String
	rgb = idx == "RGB"
	open(path, "w") do io
		println(io, rgb ? "date,clear_fraction,product" : "date,$(lowercase(idx))_mean,clear_fraction,product")
		for (t, p, m, c) in zip(times, prodv, means, clears)
			rgb ? println(io, Date(t), ",", @sprintf("%.3f", c), ",", p) :
			      println(io, Date(t), ",", @sprintf("%.4f", m), ",", @sprintf("%.3f", c), ",", p)
		end
	end
	return path
end
# One date's TRUE COLOUR image from its red, green and blue reflectance grids (masked pixels NaN):
# reflectance back to the 16-bit numbers the product stores (x 10000; NaN and negatives 0), then the
# AUTOMATIC HISTOGRAM STRETCH iGMT already gives a 16-bit image — `GMT.mat2img(I; stretch=true)`, the
# call behind an image handle's "Auto histogram stretch" (savefile.jl `_img_stretch_replace!`). The
# buffer keeps the bands' own memory order and their layout travels with it (`mat2img(img, G)`).
function _rgb_image(R::GMTgrid, G::GMTgrid, B::GMTgrid)::GMTimage
	n = length(R.z)
	img = Array{UInt16}(undef, size(R.z)..., 3)
	nodata = falses(n)                         # a pixel NaN in any band (cloud mask, fill)
	for (b, X) in enumerate((R, G, B))
		z = X.z
		size(z) == size(R.z) || error("the red, green and blue windows differ in size")
		off = (b - 1) * n
		@inbounds for q in 1:n
			v = z[q]
			isnan(v) && (nodata[q] = true)
			img[off + q] = (isnan(v) || v <= 0) ? 0x0000 : UInt16(min(round(Float64(v) * 10000), 65535.0))
		end
	end
	I = GMT.mat2img(GMT.mat2img(img, R); stretch = true)
	# NODATA WEARS THE PREFERENCES NaN COLOUR (SACRED_LAW.md, preference-application law): the one value
	# every grid's LUT gets from makeGridCTF, asked of the viewer through the one host accessor.
	nan = InteractiveGMT._aqua_nan_rgb()
	@inbounds for q in 1:n
		nodata[q] || continue
		for b in 1:3  I.image[(b - 1) * n + q] = nan[b]  end
	end
	return I
end
