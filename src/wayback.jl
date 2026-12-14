# wayback.jl — Esri World Imagery Wayback in the Tiles Tool: dated satellite imagery, every version Esri
# has published since 2014 (~200 "releases"), as ordinary XYZ Web Mercator tiles. GMT.mosaic stays the
# ONE thing that assembles and warps tiles; this file only decides WHICH image each tile is and puts it
# where mosaic will find it.
#
# THE CACHE. A release does not re-image the world: most of its tiles are byte-identical copies of an
# older release's. Esri says which, per tile — `tilemap/<R>/<z>/<y>/<x>` answers `"select":[S]` when
# release R serves release S's image there (no `select` = R's own). So each distinct image is stored
# ONCE, under the release it really comes from, and every release that shows it gets a hard link:
#
#   <root>/wayback/releases.json                   release list (number, date, metadata service)
#   <root>/wayback/_tiles/<zz>/<quadkey>/<S>.jpg   STORE — one file per distinct image
#   <root>/wayback/<R>/<zz>/<quadkey>.jpg          VIEW of release R — hard link into the STORE; the
#                                                  path GMT.mosaic reads for provider "wayback", variant R
#
# <root> is the SAME cache root GMT.mosaic resolves (~/.gmt/cache_tileserver for cache="gmt"), and the
# VIEW path is built by GMT's own `completeCacheName`, so the two can never disagree. When every VIEW
# file is in place, mosaic downloads nothing. The real capture date (and sensor) of what a release
# shows comes from that release's metadata service, queried once per GO.
#
# Google Earth's historical imagery (later) has the same shape — per-tile versions, one STORE file per
# real capture date — and will sit beside this one under its own provider directory.

const _WB_SVC    = "https://wayback.maptiles.arcgis.com/arcgis/rest/services/World_Imagery/WMTS/1.0.0/default028mm/MapServer"
const _WB_CONFIG = "https://s3-us-west-2.amazonaws.com/config.maptiles.arcgis.com/waybackconfig.json"
const _WB_BLOCK  = 64                      # tilemap block side: 64x64 comes back whole, 128x128 does not

const _wb_rel_t = NamedTuple{(:num, :date, :meta), Tuple{Int, String, String}}
const _WB_RELEASES = Ref{Vector{_wb_rel_t}}(_wb_rel_t[])

# The cache root GMT.mosaic itself resolves from its `cache` argument (imgtiles.jl, "Check for user
# cache location"): "gmt" -> ~/.gmt/cache_tileserver, "" -> the dir GMT last recorded in
# tiles_cache_dir.txt, else GMT's per-process TMP dir; anything else is the directory itself.
function _wb_cache_root(cache::AbstractString)::String
	c = String(cache)
	if c == ""
		f = joinpath(GMT.GMTuserdir[1], "tiles_cache_dir.txt")
		isfile(f) && (c = readline(f))
		length(c) < 3 && (c = joinpath(GMT.TMPDIR_USR.dir, "cache_" * GMT.TMPDIR_USR.username * GMT.TMPDIR_USR.pid_suffix))
	elseif c == "gmt"
		c = joinpath(GMT.GMTuserdir[1], "cache_tileserver")
	end
	return c
end

# (VIEW dir of release `rel` at zoom `z`, STORE dir at zoom `z`, the provider dir) — the VIEW dir by
# GMT's own completeCacheName, exactly as mosaic builds it for code "wayback/<rel>".
function _wb_dirs(root::String, z::Int, rel::Int)
	croot, supp = GMT.completeCacheName(root, z, "wayback" * Base.Filesystem.path_separator * string(rel))
	zz = basename(supp)
	return croot * supp, joinpath(croot, "wayback", "_tiles", zz), joinpath(croot, "wayback")
end

"""
    _wb_releases(root::String) -> Vector{(num, date, meta)}

The Wayback releases, NEWEST FIRST: release number, publication date ("yyyy-mm-dd") and the URL of
its metadata service. Read from `<root>/wayback/releases.json`, re-fetched from Esri when that copy
is a day old (or missing); a failed fetch falls back on the stale copy.
"""
function _wb_releases(root::String)::Vector{_wb_rel_t}
	isempty(_WB_RELEASES[]) || return _WB_RELEASES[]
	f = isempty(root) ? "" : joinpath(_wb_dirs(root, 0, 0)[3], "releases.json")
	txt = (!isempty(f) && isfile(f) && time() - mtime(f) < 86400) ? read(f, String) : ""
	if isempty(txt)
		try
			txt = _shub_http_get(_WB_CONFIG; timeout = 60)
			isempty(f) || (mkpath(dirname(f)); write(f, txt))
		catch e
			(isempty(f) || !isfile(f)) && rethrow()
			txt = read(f, String)
		end
	end
	v = _wb_rel_t[]
	for (k, d) in _shub_json(txt)
		m = match(r"\d{4}-\d{2}-\d{2}", string(get(d, "itemTitle", "")))
		n = tryparse(Int, k)
		(m === nothing || n === nothing) && continue
		push!(v, (num = n, date = String(m.match), meta = string(get(d, "metadataLayerUrl", ""))))
	end
	sort!(v; by = r -> r.date, rev = true)
	_WB_RELEASES[] = v
	return v
end

# The GMT.mosaic provider for release `rel`: a TileProviders-shaped object (url + options), which
# mosaic takes as it is (imgtiles.jl `getprovider(arg, zoom)`), caching under "wayback/<rel>". The
# `//` keeps mosaic's "0/0/0" trim off the release number: a release ending in 0 ("10/0/0/0") would
# otherwise lose its last digit. The server takes the double slash and the ".jpg" mosaic appends.
_wb_provider(rel::Int) = (url = _WB_SVC * "/tile/{release}//{z}/{y}/{x}",
                          options = Dict{Symbol,Any}(:name => "wayback", :variant => string(rel),
                                                     :release => string(rel), :format => "jpg", :max_zoom => 23))

# The release a mosaic keyword set asks for, or 0 when it is not a Wayback request.
function _wb_rel(kw::Dict{Symbol,Any})::Int
	p = get(kw, :provider, nothing)
	(p isa NamedTuple && hasproperty(p, :options) && get(p.options, :name, "") == "wayback") || return 0
	return parse(Int, p.options[:release])
end

# Download `url` to `dest` through a private temporary name, so two tasks fetching the same tile
# (a prefill and a GO) never write into one file, and a half-written tile is never left as `dest`.
# NEVER throws: a missing tile (404), a refused one or a dropped connection is "no tile" (false), not
# an error that takes the whole mosaic down with a stack trace. Callers decide what replaces it.
function _wb_fetch(url::String, dest::String)::Bool
	tmp = string(dest, ".", time_ns(), ".part")
	try
		r = Downloads.request(url; output = tmp, throw = false, timeout = 60)
		(r isa Downloads.Response && 200 <= r.status < 300) || return false
		filesize(tmp) < 100 && return false            # an empty answer is no tile
		mv(tmp, dest; force = true)
		return true
	catch
		return false
	finally
		rm(tmp; force = true)
	end
end

# Put STORE file `src` at VIEW path `dst`: a hard link (no second copy on disk), a copy where the
# file system has no hard links (FAT, some network shares).
function _wb_link(src::String, dst::String)
	isfile(dst) && return
	mkpath(dirname(dst))
	try
		hardlink(src, dst)
	catch
		cp(src, dst; force = true)
	end
	return
end

"""
    _wb_prepare!(dlg, quads, z, rel, cache) -> (n_new, n_shared)

Make every tile of `quads` (the quadkeys GMT.mosaic will read, from its own `quadonly` pass) present
in the VIEW of release `rel` at zoom `z`: ask Esri which release each tile's image really belongs to,
download into the STORE only what is not there yet, and link it into the VIEW. Returns how many
images were downloaded and how many were already in the STORE (shared with a release seen before).
"""
function _wb_prepare!(dlg::Ptr{Cvoid}, quads::AbstractArray{<:AbstractString}, z::Int, rel::Int, cache::String)
	root = _wb_cache_root(cache)
	vdir, sdir, _ = _wb_dirs(root, z, rel)
	need = [String(q) for q in quads if !isfile(joinpath(vdir, q * ".jpg"))]
	isempty(need) && return (0, 0)
	qk = ['0' '1'; '2' '3']
	xy = Dict(q => GMT.getQuadLims(q, qk, 1)[1] for q in need)      # [x, y], y counted from the top
	xs = [v[1] for v in values(xy)];  ys = [v[2] for v in values(xy)]
	# Which release each tile really is, a 64x64 block per request. 0 = no imagery at this zoom.
	src = Dict{Tuple{Int,Int},Int}()
	for by in minimum(ys):_WB_BLOCK:maximum(ys), bx in minimum(xs):_WB_BLOCK:maximum(xs)
		h = min(_WB_BLOCK, maximum(ys) - by + 1);  w = min(_WB_BLOCK, maximum(xs) - bx + 1)
		merge!(src, _wb_tilemap(rel, z, bx, by, w, h))
	end
	# A block answer may cover LESS than was asked (Esri clips it): those tiles are asked one by one,
	# never assumed to exist — assuming is what sent a missing tile to a 404.
	for q in need
		x, y = xy[q]
		haskey(src, (x, y)) || merge!(src, _wb_tilemap(rel, z, x, y, 1, 1))
	end
	n_new = Threads.Atomic{Int}(0);  n_shared = Threads.Atomic{Int}(0)
	asyncmap(need; ntasks = 8) do q
		x, y = xy[q]
		view = joinpath(vdir, q * ".jpg")
		try
			s = get(src, (x, y), 0)
			if s == 0
				# No imagery for this release at this zoom (2014's Lisbon stops at zoom 18): the tile is
				# made from the nearest coarser one that has it, as Esri's own Wayback viewer shows it.
				_wb_overzoom!(dlg, q, x, y, z, rel, root, view, n_new, n_shared)
				return nothing
			end
			store = joinpath(sdir, q, "$s.jpg")
			if isfile(store)
				Threads.atomic_add!(n_shared, 1)
			else
				mkpath(dirname(store))
				_tiles_log(dlg, "Downloading Wayback tile $z/$y/$x (release $s)")
				if !_wb_fetch("$_WB_SVC/tile/$s/$z/$y/$x", store)
					# Listed but not served: the same as no imagery at this zoom.
					_wb_overzoom!(dlg, q, x, y, z, rel, root, view, n_new, n_shared)
					return nothing
				end
				Threads.atomic_add!(n_new, 1)
			end
			_wb_link(store, view)
		catch e
			# One tile is never the whole mosaic: it is reported and left to mosaic's grey tile.
			_tiles_log(dlg, "Wayback tile $z/$y/$x: $(sprint(showerror, e))")
		end
		return nothing
	end
	return (n_new[], n_shared[])
end

# Ask Esri which release each tile of a w x h block (top-left x, y at zoom z) really is, as seen from
# release `rel`. Returns (x, y) => source release, 0 where the release has no imagery at this zoom.
# Only the tiles the answer covers are returned (its `location` may be smaller than the request).
function _wb_tilemap(rel::Int, z::Int, x::Int, y::Int, w::Int, h::Int)::Dict{Tuple{Int,Int},Int}
	js  = _shub_json(_shub_http_get("$_WB_SVC/tilemap/$rel/$z/$y/$x/$w/$h"; timeout = 60))
	out = Dict{Tuple{Int,Int},Int}()
	loc = get(js, "location", nothing)
	loc === nothing && return out
	lw = Int(loc["width"]);  lh = Int(loc["height"]);  lx = Int(loc["left"]);  ly = Int(loc["top"])
	data = get(js, "data", Any[]);  sel = get(js, "select", nothing)
	for r in 0:lh-1, c in 0:lw-1
		k = r * lw + c + 1
		k > length(data) && continue
		out[(lx + c, ly + r)] = Int(data[k]) == 0 ? 0 : (sel === nothing || k > length(sel)) ? rel : Int(sel[k])
	end
	return out
end

# Tile (x, y, z) of release `rel` has no imagery: make it from the nearest coarser zoom that has — the
# ancestor tile's quarter (eighth, ...) under it, enlarged to 256x256. The ancestor is a STORE file like
# any other; the enlargement is stored too, as `<src>_z<zoom it came from>.jpg` beside the real tiles,
# so every release that shows the same enlargement shares one file, exactly like a real tile.
function _wb_overzoom!(dlg::Ptr{Cvoid}, q::String, x::Int, y::Int, z::Int, rel::Int, root::String,
                       view::String, n_new, n_shared)
	for d in 1:min(8, z)                                  # 8 levels up = one ancestor pixel per tile
		zp = z - d;  xp = x >> d;  yp = y >> d
		s = get(_wb_tilemap(rel, zp, xp, yp, 1, 1), (xp, yp), 0)
		s == 0 && continue
		_, sdir, _ = _wb_dirs(root, z, rel)
		big = joinpath(sdir, q, "$(s)_z$(zp).jpg")
		if isfile(big)
			Threads.atomic_add!(n_shared, 1)
		else
			n  = max(1, 256 >> d)                         # the part of the ancestor under this tile
			k  = 256 ÷ n                                  # its enlargement factor
			ox = (x - (xp << d)) * n;  oy = (y - (yp << d)) * n
			# Enlarged WITH a margin of real pixels around it, then cut to the tile: the resampling sees
			# across the tile's edges, so neighbouring enlarged tiles meet without a seam. Enlarging the
			# bare n x n piece clamps the kernel at its border — a step at every tile edge. Where the
			# margin runs off the ancestor it is taken from the ANCESTOR'S NEIGHBOUR, so the borders
			# between ancestors are seamless too; only a neighbour with no imagery leaves a clamped edge.
			m   = 4
			anc = _wb_ancestors!(dlg, rel, zp, xp, yp, z, root, n_new,
			                     ox - m < 0, ox + n + m > 256, oy - m < 0, oy + n + m > 256)
			haskey(anc, (0, 0)) || return
			has(dx, dy) = haskey(anc, (dx, dy))
			# The window, in the 768x768 frame of the 3x3 ancestors (the ancestor itself at 256..511),
			# reaching into a neighbour only where that neighbour (and the corner between) exists.
			lo_x = has(-1, 0) && (oy - m >= 0 || has(-1, -1)) && (oy + n + m <= 256 || has(-1, 1))
			hi_x = has(1, 0)  && (oy - m >= 0 || has(1, -1))  && (oy + n + m <= 256 || has(1, 1))
			lo_y = has(0, -1) && (ox - m >= 0 || has(-1, -1)) && (ox + n + m <= 256 || has(1, -1))
			hi_y = has(0, 1)  && (ox - m >= 0 || has(-1, 1))  && (ox + n + m <= 256 || has(1, 1))
			cx = 256 + ox;  cy = 256 + oy
			x0 = max(cx - m, lo_x ? 0 : 256);  x1 = min(cx + n + m, hi_x ? 768 : 512)
			y0 = max(cy - m, lo_y ? 0 : 256);  y1 = min(cy + n + m, hi_y ? 768 : 512)
			vrt = joinpath(tempdir(), "igmt_wb_$(time_ns()).vrt")
			write(vrt, _wb_vrt(anc))
			mkpath(dirname(big))
			win = "/vsimem/igmt_wb_window.tif"
			tmp = "/vsimem/igmt_wb_overzoom.tif"
			try
				lock(_TILE_LOCK) do                       # GDAL/GMT: one call at a time (tilestool.jl)
					# THREE steps, not two: a VRT resamples each of its source tiles ON ITS OWN, clamped at
					# that tile's border, so enlarging straight out of it puts the seam right back at every
					# ancestor boundary (measured: a 5.3 step there vs 0.1-0.8 elsewhere). The window is
					# first copied out at native size into ONE picture, and only that is enlarged.
					GMT.gdaltranslate(_gmt_safe_path(vrt; quoted = false), ["-srcwin", string(x0), string(y0),
					                  string(x1 - x0), string(y1 - y0), "-of", "GTiff"]; dest = win)
					GMT.gdaltranslate(win, ["-outsize", string((x1 - x0) * k), string((y1 - y0) * k),
					                        "-r", "cubic", "-of", "GTiff"]; dest = tmp)
					GMT.gdaltranslate(tmp, ["-srcwin", string((cx - x0) * k), string((cy - y0) * k), "256", "256",
					                        "-of", "JPEG"]; dest = _gmt_safe_path(big; quoted = false))
				end
			finally
				rm(vrt; force = true)
			end
			isfile(big) || return
		end
		_wb_link(big, view)
		return
	end
	return                                                # nothing at any zoom: mosaic's grey tile
end

# The STORE files of ancestor (xp, yp) at zoom zp of release `rel` and of those of its 8 neighbours an
# enlargement's margin reaches into (`l`/`r`/`u`/`b`: it runs off that side). Each is the image the
# release really shows there (tilemap), downloaded into the STORE when missing. Returns
# (dx, dy) => file for every one that exists; (0, 0) is the ancestor itself.
function _wb_ancestors!(dlg::Ptr{Cvoid}, rel::Int, zp::Int, xp::Int, yp::Int, z::Int, root::String,
                        n_new, l::Bool, r::Bool, u::Bool, b::Bool)::Dict{Tuple{Int,Int},String}
	nmax = (1 << zp) - 1
	xs = (l ? -1 : 0):(r ? 1 : 0);  ys = (u ? -1 : 0):(b ? 1 : 0)
	src = _wb_tilemap(rel, zp, max(0, xp + first(xs)), max(0, yp + first(ys)), length(xs), length(ys))
	_, sdir_p, _ = _wb_dirs(root, zp, rel)
	out = Dict{Tuple{Int,Int},String}()
	for dy in ys, dx in xs
		ax = xp + dx;  ay = yp + dy
		(0 <= ax <= nmax && 0 <= ay <= nmax) || continue
		s = get(src, (ax, ay), 0)
		s == 0 && continue
		f = joinpath(sdir_p, GMT.XY2quadtree(ax, ay, zp), "$s.jpg")
		if !isfile(f)
			mkpath(dirname(f))
			_tiles_log(dlg, "Downloading Wayback tile $zp/$ay/$ax (release $s), for zoom $z")
			_wb_fetch("$_WB_SVC/tile/$s/$zp/$ay/$ax", f) || continue
			Threads.atomic_add!(n_new, 1)
		end
		out[(dx, dy)] = f
	end
	return out
end

# A GDAL VRT that lays the ancestor tiles of `anc` ((dx, dy) => file) out as one 768x768 RGB picture,
# the ancestor at its centre. Absent neighbours are simply not drawn: the window never reads them.
function _wb_vrt(anc::Dict{Tuple{Int,Int},String})::String
	io = IOBuffer()
	print(io, "<VRTDataset rasterXSize=\"768\" rasterYSize=\"768\">\n")
	for band in 1:3
		print(io, "  <VRTRasterBand dataType=\"Byte\" band=\"$band\">\n")
		for ((dx, dy), f) in anc
			print(io, "    <SimpleSource><SourceFilename relativeToVRT=\"0\">", replace(_gmt_safe_path(f; quoted = false), "&" => "&amp;", "<" => "&lt;"),
			      "</SourceFilename><SourceBand>$band</SourceBand>",
			      "<SrcRect xOff=\"0\" yOff=\"0\" xSize=\"256\" ySize=\"256\"/>",
			      "<DstRect xOff=\"$((dx + 1) * 256)\" yOff=\"$((dy + 1) * 256)\" xSize=\"256\" ySize=\"256\"/></SimpleSource>\n")
		end
		print(io, "  </VRTRasterBand>\n")
	end
	print(io, "</VRTDataset>\n")
	return String(take!(io))
end

"""
    _wb_capture_info(rel, z, W, E, S, N) -> Vector{String}

What release `rel` really shows over W/E/S/N at zoom `z`: one line per distinct source — capture
date, sensor, provider, resolution — from the release's own metadata service (its layers go by
resolution: layer 0 = 1.9 cm ... 13 = 150 m, so zoom z reads layer 23 - z).
"""
function _wb_capture_info(rel::Int, z::Int, W, E, S, N)::Vector{String}
	r = findfirst(x -> x.num == rel, _WB_RELEASES[])
	(r === nothing || isempty(_WB_RELEASES[][r].meta)) && return String[]
	layer = clamp(23 - z, 0, 13)
	q = _WB_RELEASES[][r].meta * "/$layer/query?geometry=$W,$S,$E,$N&geometryType=esriGeometryEnvelope" *
	    "&inSR=4326&spatialRel=esriSpatialRelIntersects&outFields=SRC_DATE,SRC_DESC,NICE_DESC,SRC_RES" *
	    "&returnGeometry=false&f=json"
	js = _shub_json(_shub_http_get(q; timeout = 60))
	out = String[]
	for f in get(js, "features", Any[])
		a = f["attributes"]
		d = string(round(Int, something(get(a, "SRC_DATE", 0), 0)))
		date = length(d) == 8 ? d[1:4] * "-" * d[5:6] * "-" * d[7:8] : "unknown date"
		res = get(a, "SRC_RES", nothing)
		line = string(date, "  ", something(get(a, "NICE_DESC", ""), ""), " ", something(get(a, "SRC_DESC", ""), ""),
		              res isa Real ? string("  ", round(res; digits = 2), " m") : "")
		line in out || push!(out, line)
	end
	return sort!(out; rev = true)
end
