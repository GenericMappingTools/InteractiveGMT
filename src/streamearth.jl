# streamearth.jl — Google Earth, replaced (GE_REPLACEMENT_PLAN.md): the globe (or the flat map) fills with
# imagery as you zoom and turn it with the mouse.
#
#   view (C++, gmtvtk_stream_view_h) -> globe_select_tiles (globestream.jl) -> the tiles wanted
#   -> what is on disk shows at once; what is not is queued, fetched, then shown -> C++ patches
#   (gmtvtk_stream_tile_put_h) on the sphere / flat map.
#
# One Timer polls the view a few times a second. A view that stopped moving (or has moved for a while)
# gets its wanted list recomputed; wanted tiles not yet loaded are covered by their nearest loaded
# ANCESTOR, so the picture is never torn and only sharpens. Coarse stand-ins are taken off only when the
# tiles that replace them are on.
#
# SOURCES
#   :esri  Esri World Imagery, the newest Wayback release (wayback.jl's service and release list), Web
#          Mercator tiling. Cache: <root>/stream/esri_<release>/<L>/<row>_<col>.jpg
#   :ge    Google Earth, Google's plate-carree tiling, with a capture DATE (gehistory.jl: packets, XOR key,
#          the per-tile "latest <= date" rule). EVERY request goes through gehistory.jl's governor
#          (_ge_fetch): paced, budgeted, and stopped for good the moment Google refuses (HTTP 403).
#          Cache: gehistory.jl's own (<root>/ge_tm/_tiles).
#
# What is NOT here yet: a menu entry (call `stream_earth()`), tilt, terrain, KML — see the plan.

const _SE_MAX_TILES     = 160          # tiles wanted at once (one patch each)
const _SE_PUT_BUDGET   = 0.030        # seconds of patch adds per poll (a JPEG decode each): the view keeps moving
const _SE_POLL          = 0.05         # seconds between view polls: a batch still to put keeps loading at this pace
const _SE_FRESH_DAYS    = 30           # Google satellite: a cached tile older than this is fetched again
const _SE_ANCESTOR      = 3            # also fetch the ancestor this many levels up: coarse first, then sharp

mutable struct _se_state
	scene::Ptr{Cvoid}
	provider::Symbol                    # :esri | :ge
	date::Int                           # :ge — packed capture date, 0 = the newest
	root::String                        # the tile cache root (gehistory.jl / wayback.jl's)
	rel::Int                            # :esri — the Wayback release the tiles come from
	files::Dict{String, String}         # key -> picture file, ready to show
	dead::Set{String}                   # keys that do not exist (no imagery / no such tile): never asked twice
	pending::Set{String}                # in flight
	probed::Set{String}                 # looked for on disk and not there: never looked for again (the fetch fills `files`)
	queue::Vector{NTuple{3, Int}}       # (level, row, col), nearest first
	shown::Dict{String, NTuple{3, Int}} # keys on the C++ side right now
	wanted::Vector{NamedTuple{(:level, :row, :col, :dist), Tuple{Int, Int, Int, Float64}}}
	sig::NTuple{8, Float64}             # the view the wanted list was made for
	cur::NTuple{8, Float64}             # the view seen at the last poll
	since::Int                          # polls since the view last changed
	last_calc::Int                      # polls since the wanted list was last made
	mode::Int                           # 0 unsupported view, 1 globe, 2 flat map
	running::Int                        # fetches in flight
	dirty::Bool                         # something finished: recompute what is shown
	timer::Union{Nothing, Timer}
	status::String
	told::String                        # the last problem already shown in a box
	deferred::Dict{String, Float64}     # key -> when it may be asked again (Google refused it)
	refresh::Set{String}                # Google satellite: shown from an OLD cache file, being downloaded again
	reput::Set{String}                  # shown keys whose file was just replaced: put on the view again
end

const _SE_STATES = Dict{Ptr{Cvoid}, _se_state}()

_se_key(L::Int, row::Int, col::Int) = string(L, "/", row, "/", col)
const _SE_LAYER = "Streaming Earth"        # the stream's own element (Scene Objects): its layer IS the tiles
# Where the pictures come from. Google "Latest" (:ge, no date) = GOOGLE SATELLITE, mt1.google.com/vt/lyrs=s: Google's
# default imagery, what Google Earth shows, in Web Mercator — the SAME source, cache (<root>/gs/s/<zz>/<quadkey>.jpg)
# and fetch (GMT.jl's netFetchTile) as the Tiles Tool's Google provider (GMT.mosaic), so every tile the Tiles Tool
# ever got is shown here at once from disk (14169 on the user's disk, 2026-12-15) and new ones come from the
# server the Tiles Tool has always used. A DATE picks Google Earth history (gehistory.jl), which only it has.
_se_src(st::_se_state) = st.provider === :ge ? (st.date == 0 ? :gsat : :gehist) : st.provider
_se_scheme(st::_se_state) = _se_src(st) === :gehist ? :plate : :mercator
_se_maxlevel(st::_se_state) = _se_src(st) === :gehist ? 20 : _se_src(st) === :gsat ? 22 : 19
_se_workers(st::_se_state) = _se_src(st) in (:gehist, :osm) ? 2 : 8     # OSM's tile policy: 2 connections at most

# Google satellite, Bing aerial, OpenStreetMap: the tiles GMT.mosaic fetches (imgtiles.jl getprovider), in GMT.mosaic's own
# cache files (completeCacheName, named by quadkey), so the stream, the Tiles Tool and Crop Image share ONE set of files.
_se_gmt(st::_se_state) = _se_src(st) in (:gsat, :bing, :osm)
_se_gmt_code(st::_se_state) = _se_src(st) === :gsat ? ("gs", "s", "jpg") : _se_src(st) === :bing ? ("bing", "a", "jpg") : ("osm", "", "png")
function _se_gmt_file(st::_se_state, L::Int, row::Int, col::Int)
	code, v, ext = _se_gmt_code(st)
	c, supp = GMT.completeCacheName(st.root, L, code; variant = v)
	return joinpath(c * supp, GMT.XY2quadtree(col, row, L) * "." * ext)
end
_se_gmt_url(st::_se_state, L::Int, row::Int, col::Int) =
	_se_src(st) === :gsat ? "https://mt1.google.com/vt/lyrs=s&x=$col&y=$row&z=$L" :
	_se_src(st) === :bing ? "http://a0.ortho.tiles.virtualearth.net/tiles/a" * GMT.XY2quadtree(col, row, L) * "?g=244" :
	                        "https://tile.openstreetmap.org/$L/$col/$row.png"

# The picture file of tile (L, row, col) — downloaded when it is not on disk. "" = there is none.
# Throws _ge_refused while Google's block runs (the caller stops asking).
function _se_tile_file(st::_se_state, L::Int, row::Int, col::Int)::String
	if _se_gmt(st)
f = _se_gmt_file(st, L, row, col)
k = _se_key(L, row, col)
q = GMT.XY2quadtree(col, row, L)
ext = _se_gmt_code(st)[3]
if isfile(f) && k in st.refresh
	# Download the CURRENT picture beside the old one and swap it in only when it came: a failed download
	# leaves the old tile, never a hole and never a half-written file in the Tiles Tool's cache.
	tmp = mktempdir()
	try
		GMT.netFetchTile(_se_gmt_url(st, L, row, col), tmp, q, ext, 0)
		nf = joinpath(tmp, q * "." * ext)
		isfile(nf) && mv(nf, f; force = true)
	finally
		rm(tmp; recursive = true, force = true)
	end
	return f
end
isfile(f) && return f
GMT.netFetchTile(_se_gmt_url(st, L, row, col), dirname(f), q, ext, 0)
		return isfile(f) ? f : ""
	end
	if st.provider === :esri
		f = _se_esri_file(st, L, row, col)
		isfile(f) && return f
		mkpath(dirname(f))
		return _wb_fetch("$_WB_SVC/tile/$(st.rel)/$L/$row/$col", f) ? f : ""
	end
	if st.provider === :ge
		p = _ge_path(row, col, L)
		dir = joinpath(st.root, "ge_tm", "_tiles", string(L), p)
		# CACHE FIRST, no network and no packet lookup: Google's default imagery of a tile (what "Latest" shows)
		# has a fixed file name, so a tile already on disk is shown even while Google blocks us.
		if st.date == 0
			fc = joinpath(dir, "current_0.jpg")
			isfile(fc) && return fc
		end
		# A tile shows ONLY the picture `_ge_pick` chose for it. Never "whatever capture of it is on disk": that is
		# another day and season, a square of another tone among its neighbours (2026-12-15). Blocked, the tile
		# simply waits (deferred) and its nearest loaded ancestor stands in.
		n = _ge_node(st.root, p)
		n === nothing && return ""
		d = _ge_pick(n, st.date)
		d === nothing && return ""
		return _ge_tile!(st.root, p, n, d)
	end
	return ""
end

# The Tiles Tool's own Wayback file of the tile (`_wb_dirs`' VIEW dir, named by quadkey, as GMT.mosaic reads it): the
# stream and a mosaic (Crop Image, the Tiles Tool) share ONE set of files, never two copies of a tile.
_se_esri_file(st::_se_state, L::Int, row::Int, col::Int) =
	joinpath(_wb_dirs(st.root, L, st.rel)[1], GMT.XY2quadtree(col, row, L) * ".jpg")

# ---- DISK FIRST: a tile already on disk is shown at once, never queued behind the network ----------------
# The fetch queue is paced for the NETWORK (2 at a time for Google, one start per poll), so a cached tile sent
# through it waited exactly like a download: a fully cached view took 20 s or more to fill. These look ONLY at
# the disk and at packets already read — they never send a request, so they are safe to call for every wanted
# tile on every plan. Only a tile they cannot settle offline goes to the queue.

# Packet `path.epoch` when it is in memory or on disk (then `_ge_packet` reads it without any request);
# `missing` when only the network could tell.
function _se_ge_packet_offline(root::String, path::String, epoch::Int)
	k = "$path.$epoch"
	(haskey(_GE_PACKETS, k) || isfile(joinpath(root, "ge_tm", "_packets", "$k.bin"))) || return missing
	return _ge_packet(root, path, epoch)
end

# `_ge_node`'s walk down the packet chain, offline: the node, `nothing` (the packets say Google has none here),
# or `missing` (a packet on the way is not on disk yet).
function _se_ge_node_offline(root::String, p::String)
	pk = _se_ge_packet_offline(root, "0", _GE_QVER[])
	(pk === missing || pk === nothing) && return pk
	for e in 4:4:length(p)-1
		pre = p[1:e]
		n = get(pk, _ge_subindex(pre), nothing)
		(n === nothing || n.child == 0) && return nothing
		pk = _se_ge_packet_offline(root, pre, n.child)
		(pk === missing || pk === nothing) && return pk
	end
	return get(pk, _ge_subindex(p), nothing)
end

# The picture of tile (L, row, col) if it is ON DISK: its file; `nothing` = known to have no picture (so it is
# never asked for); "" = not on disk, or not knowable without the network (the queue fetches it).
function _se_cached(st::_se_state, L::Int, row::Int, col::Int)::Union{Nothing, String}
	if _se_gmt(st)
		f = _se_gmt_file(st, L, row, col)
		return isfile(f) ? f : ""
	end
	if st.provider === :esri
		f = _se_esri_file(st, L, row, col)
		return isfile(f) ? f : ""
	end
	p = _ge_path(row, col, L)
	dir = joinpath(st.root, "ge_tm", "_tiles", string(L), p)
	if st.date == 0
		fc = joinpath(dir, "current_0.jpg")
		isfile(fc) && return fc
	end
	n = try
		_se_ge_node_offline(st.root, p)
	catch
		missing                                       # an unreadable packet: the queue's fetch reports it
	end
	n === missing && return ""
	n === nothing && return nothing
	d = _ge_pick(n, st.date)
	d === nothing && return nothing
	f = joinpath(dir, "$(_ge_ymd(d.date))_$(d.prov).jpg")   # the name _ge_tile! stores it under
	return isfile(f) ? f : ""
end

# Probing has a TIME BUDGET per poll: reading a cached Google packet the first time costs ~40 ms (measured,
# 141 packets: 6.0 s), and a new view can need tens of them. A tile not probed when the budget runs out is
# neither shown nor queued this poll (`_SE_PROBE_CUT` keeps the plan dirty): the next poll carries on, so the
# window never freezes and a cached tile is never sent to the network for want of a look.
const _SE_PROBE_BUDGET = 0.040
const _SE_PROBE_UNTIL  = Ref(0.0)
const _SE_PROBE_CUT    = Ref(false)

# Is tile `t`'s picture ready to show? Settles it from the disk when it can (once per tile).
function _se_have!(st::_se_state, t::NTuple{3, Int})::Bool
	k = _se_key(t...)
	haskey(st.files, k) && return true
	(k in st.dead || k in st.probed || k in st.pending) && return false
	if time() > _SE_PROBE_UNTIL[]
		_SE_PROBE_CUT[] = true
		return false
	end
	r = _se_cached(st, t...)
	if r === nothing
		push!(st.dead, k)
		return false
	elseif isempty(r)
		push!(st.probed, k)
		return false
	end
	st.files[k] = r
	# Google satellite tiles CHANGE: Google replaces its imagery, and a cache spanning 2023-2026 put a 2024 photo
	# beside one fetched today — a square of another season (2026-12-15). A cached tile older than _SE_FRESH_DAYS
	# shows at once and is fetched again; the current picture replaces it when it comes.
	(_se_src(st) === :gsat && time() - mtime(r) > _SE_FRESH_DAYS * 86400) && push!(st.refresh, k)
	return true
end

# A problem must be SEEN: shown once in an error box on the window (Google's refusal above all), and kept in
# stream_status. The same text is not shown twice.
function _se_tell!(st::_se_state)
	# NO dialog, ever (user order: a refusal must never pop up). A problem is only kept in `st.status`, read by
	# stream_status(scene).
	return
end

function _se_fetch_one!(st::_se_state, L::Int, row::Int, col::Int)
	key = _se_key(L, row, col)
	try
		f = _se_tile_file(st, L, row, col)
		if isempty(f)
			push!(st.dead, key)
		else
			st.files[key] = f
			if key in st.refresh                     # the file was replaced: the view shows the new one
				delete!(st.refresh, key)
				push!(st.reput, key)
			end
		end
	catch e
		if e isa _ge_refused
			st.deferred[key] = time() + 30.0           # not dead, not asked again for 30 s; the OTHER tiles carry on
			st.status = sprint(showerror, e)
		else
			st.status = "tile $key: " * first(sprint(showerror, e), 200)
		end
	finally
		delete!(st.pending, key)
		st.running -= 1
		st.dirty = true
	end
	get(_SE_STATES, st.scene, nothing) === st && _se_start!(st)   # the freed slot takes the next tile now (never after a stop)
	_se_tell!(st)
	return
end

# Start fetches while there is room and work. The queue is nearest-first.
function _se_start!(st::_se_state)
	while st.running < _se_workers(st) && !isempty(st.queue)
		L, row, col = popfirst!(st.queue)
		push!(st.pending, _se_key(L, row, col))
		st.running += 1
		@async _se_fetch_one!(st, L, row, col)
	end
	return
end

# The parent of a tile, in either scheme (both are plain quadtrees).
_se_parent(t::NTuple{3, Int}) = (t[1] - 1, t[2] >> 1, t[3] >> 1)

# From the wanted list: what to SHOW (the tile if ready, else its nearest ready ancestor) and what to
# FETCH (the missing tiles, plus a coarser ancestor of each, so something sharper than the base appears first).
function _se_plan!(st::_se_state)::Dict{String, NTuple{3, Int}}
	show = Dict{String, NTuple{3, Int}}()
	fetch = NTuple{3, Int}[]
	seen = Set{String}()
	_SE_PROBE_UNTIL[] = time() + _SE_PROBE_BUDGET
	_SE_PROBE_CUT[] = false
	want = function (t::NTuple{3, Int})
		k = _se_key(t...)
		((_se_have!(st, t) && !(k in st.refresh)) || k in st.dead || k in st.pending || k in seen) && return   # pending = in flight
		(k in st.probed || k in st.refresh) || return                # not looked for on disk yet (probe budget spent): next poll, never the network
		get(st.deferred, k, 0.0) > time() && return
		push!(seen, k);  push!(fetch, t)
	end
	for w in st.wanted
		t = (w.level, w.row, w.col)
		k = _se_key(t...)
		if _se_have!(st, t)                     # in memory, or found on disk just now: shown, never queued
			show[k] = t
			k in st.refresh && want(t)          # ...unless it is an old Google tile: fetched again
			continue
		end
		# Finer tiles ALREADY ON DISK show too (one level down, drawn on top of the stand-in below): a view that
		# wants level 16 where the Tiles Tool left 17s shows them, instead of only the blurrier level above.
		if t[1] < _se_maxlevel(st)
			for dr in 0:1, dc in 0:1
				c = (t[1] + 1, 2t[2] + dr, 2t[3] + dc)
				_se_have!(st, c) && (show[_se_key(c...)] = c)
			end
		end
		a = t
		while a[1] > 0
			a = _se_parent(a)
			ka = _se_key(a...)
			if _se_have!(st, a)
				show[ka] = a
				break
			end
		end
		if !(k in st.dead)
			up = max(1, w.level - _SE_ANCESTOR)
			c = t
			while c[1] > up
				c = _se_parent(c)
			end
			up < w.level && want(c)
			want(t)
		end
	end
	# COARSE FIRST (stable, so nearest-first holds within a level): the whole view shows something at once and
	# then sharpens, instead of one corner being sharp while the rest is still the base.
	sort!(fetch; by = t -> t[1], alg = MergeSort)
	st.queue = fetch            # REPLACED, never appended to: what the view has since left is cancelled
	return show
end

# Make the C++ side show exactly `show`: add what is missing (a few per poll), then — only when every add
# is done, so a parent never leaves before its children arrive — take off the rest.
function _se_apply!(st::_se_state, show::Dict{String, NTuple{3, Int}})
	added = 0
	complete = true
	merc = _se_scheme(st) === :mercator ? 1 : 0
	t0 = time()
	# COARSE FIRST: when the budget cuts a batch short, the whole view has its stand-ins before any corner sharpens.
	for (k, t) in sort!(collect(show); by = kv -> kv[2][1])
		(haskey(st.shown, k) && !(k in st.reput)) && continue     # reput: its file was replaced, put again
		if added > 0 && time() - t0 >= _SE_PUT_BUDGET
			complete = false
			continue
		end
		W, E, S, N = _gs_bounds(_se_scheme(st), t...)
		wesn = Float64[W, E, S, N]
		f = _gmt_safe_path(st.files[k]; quoted = false)
		ok = ccall(_fn(:gmtvtk_stream_tile_put_h), Cint,
		           (Ptr{Cvoid}, Cstring, Ptr{Cdouble}, Cstring, Cint, Cint), st.scene, k, wesn, f, Cint(merc), Cint(t[1]))
		if ok == 1
			st.shown[k] = t
			delete!(st.reput, k)
		else
			delete!(st.files, k);  push!(st.dead, k)   # unreadable picture: never shown, never asked again
		end
		added += 1
	end
	changed = added > 0
	if complete
		for k in collect(keys(st.shown))
			haskey(show, k) && continue
			ccall(_fn(:gmtvtk_stream_tile_remove_h), Cint, (Ptr{Cvoid}, Cstring), st.scene, k)
			delete!(st.shown, k)
			changed = true
		end
	end
	st.dirty = !complete
	changed && ccall(_fn(:gmtvtk_stream_sync_h), Cint, (Ptr{Cvoid},), st.scene)
	return
end

# One look at the view. Returns false when the window is gone (the timer then stops).
function _se_poll!(st::_se_state)::Bool
	v = zeros(Float64, 9)
	ccall(_fn(:gmtvtk_stream_view_h), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), st.scene, v) == 0 && return false
	mode = Int(v[1])
	if mode != st.mode
		st.mode = mode
		ccall(_fn(:gmtvtk_stream_sync_h), Cint, (Ptr{Cvoid},), st.scene)   # globe <-> flat map: re-seat every patch
		st.sig = ntuple(_ -> 0.0, 8)
	end
	mode == 0 && (empty!(st.queue); return true)    # nothing to stream (layer hidden, unsupported view): no new downloads
	cur = (round(v[2]; digits = 5), round(v[3]; digits = 5), round(v[4]; digits = 4), v[5], v[6], v[7],
	       round(v[8]; digits = 3), round(v[9]; digits = 3))
	if cur == st.cur
		st.since += 1
	else
		st.cur = cur;  st.since = 0
	end
	st.last_calc += 1
	# A view at rest (a quarter second) gets its tiles; one that keeps moving gets them every 20th poll (about a second).
	if cur != st.sig && (st.since >= 5 || st.last_calc >= 20)
		st.sig = cur;  st.last_calc = 0
		st.wanted = globe_select_tiles(cur[1], cur[2], cur[3], cur[4], cur[5];
		                               scheme = _se_scheme(st), maxlevel = _se_maxlevel(st),
		                               maxtiles = _SE_MAX_TILES, minlevel = 1,
		                               flat_xfac = mode == 2 ? cur[6] : 0.0, north = (cur[7], cur[8]))
		st.dirty = true
	end
	if st.dirty
		_se_apply!(st, _se_plan!(st))
		_SE_PROBE_CUT[] && (st.dirty = true)     # the probe budget ran out: the plan carries on next poll
	end
	_se_start!(st)
	return true
end

function _se_timer_cb(st::_se_state)
	alive = try
		_se_poll!(st)
	catch e
		st.status = "streaming: " * first(sprint(showerror, e), 300)
		true
	end
	if !alive
		stream_stop(st.scene)
	end
	return
end

"""
    stream_earth!(scene; provider = :esri, date = 0) -> scene

Make window `scene` stream imagery: as the view is zoomed, turned or panned (globe or flat 2-D map), the
tiles it needs are fetched and drawn. `provider` is `:esri` (Esri World Imagery, newest release) or `:ge`
(Google Earth, with capture `date` packed as `(year << 9) | (month << 5) | day`, 0 = the newest). Calling it
again on the same window switches provider/date. Stop with `stream_stop(scene)`.
"""
function stream_earth!(scene::Ptr{Cvoid}; provider::Symbol = :esri, date::Int = 0, rel::Int = 0)
	provider in (:ge, :esri, :bing, :osm) || error("stream_earth!: provider must be :ge, :esri, :bing or :osm")
	if haskey(_SE_STATES, scene)
		_SE_STATES[scene].provider === provider || _se_dates_drop!(scene)   # another provider: its dates are not these
		stream_stop(scene)
	end
	root = _wb_cache_root("gmt")
	if provider === :esri
		rel > 0 || (rel = _wb_releases(root)[1].num)   # 0 = the newest release
	else
		rel = 0
		(provider === :ge && date != 0) && _ge_dbroot!(root)   # Latest = Google satellite: no Google Earth index needed
	end
	WANT = NamedTuple{(:level, :row, :col, :dist), Tuple{Int, Int, Int, Float64}}
	st = _se_state(scene, provider, date, root, rel, Dict{String, String}(), Set{String}(), Set{String}(), Set{String}(),
	               NTuple{3, Int}[], Dict{String, NTuple{3, Int}}(), WANT[],
	               ntuple(_ -> 0.0, 8), ntuple(_ -> 0.0, 8), 0, 0, -1, 0, false, nothing, "", "", Dict{String, Float64}(), Set{String}(), Set{String}())
	_SE_STATES[scene] = st
	# The streamed tiles ARE the picture now: any image already in the window (the base map, the world
	# image `_stream_base!` laid in an empty window) rides a plane ABOVE the globe's skin and would hide
	# them, so those images are unchecked (still in Scene Objects, one click to bring back).
	ccall(_fn(:gmtvtk_hide_other_images), Cvoid, (Ptr{Cvoid}, Cstring), scene, _SE_LAYER)   # its own layer (the tiles) stays
	# double click zooms to the point; 2 = the imagery is DATED (Google, Esri): its group offers "Capture dates"
	ccall(_fn(:gmtvtk_stream_active_h), Cint, (Ptr{Cvoid}, Cint), scene, Cint(provider in (:ge, :esri) ? 2 : 1))
	st.timer =Timer(_ -> _se_timer_cb(st), _SE_POLL; interval = _SE_POLL)
	return scene
end

"""
    stream_stop(scene)

Stop streaming into `scene` and take its tiles off the view.
"""
function stream_stop(scene::Ptr{Cvoid})
	st = pop!(_SE_STATES, scene, nothing)
	st === nothing && return
	st.timer === nothing || close(st.timer)
	try ccall(_fn(:gmtvtk_stream_active_h), Cint, (Ptr{Cvoid}, Cint), scene, Cint(0)) catch end
	try
		ccall(_fn(:gmtvtk_stream_clear_h), Cint, (Ptr{Cvoid},), scene)
		ccall(_fn(:gmtvtk_stream_sync_h), Cint, (Ptr{Cvoid},), scene)
	catch
	end
	return
end

# The streamer of `scene` when its imagery is ON SCREEN (the window streams and its layer is not hidden), else
# `nothing`. THE test every tool asks before treating the streamed tiles as what the window displays.
function _se_on_screen(scene::Ptr{Cvoid})
	st = get(_SE_STATES, scene, nothing)
	st === nothing && return nothing
	v = zeros(9)
	ccall(_fn(:gmtvtk_stream_view_h), Cint, (Ptr{Cvoid}, Ptr{Cdouble}), scene, v)
	return v[1] == 0 ? nothing : st
end

# Info ("i") on a streaming window: what the streamed imagery IS — source, tiling, levels on screen, tiles, cache.
function _se_info(st::_se_state)::String
	src = _se_src(st)
	lv = isempty(st.shown) ? "none yet" : (l = extrema(t[1] for t in values(st.shown)); l[1] == l[2] ? string(l[1]) : "$(l[1])–$(l[2])")
	what = src === :gsat ? "Google satellite (newest imagery)" : src === :gehist ? "Google Earth history, capture date " * _ge_datestr(st.date) :
	       src === :esri ? "Esri World Imagery, Wayback release $(st.rel)" : src === :bing ? "Bing aerial" : "OpenStreetMap"
	return join(["Streaming Earth", "Source:  " * what,
	             "Tiling:  " * (_se_scheme(st) === :mercator ? "Web Mercator (EPSG:3857) quadtree" : "Google Earth plate carrée quadtree"),
	             "Levels on screen:  $lv  (finest available: $(_se_maxlevel(st)))",
	             "Tiles:  " * stream_status(st.scene), "Cache:  " * st.root], "\n")
end

"""
    stream_status(scene) -> String

What the streamer of `scene` is doing: tiles shown / loaded / waiting / failed, and the last problem
(a Google refusal reads here, with the minutes left).
"""
function stream_status(scene::Ptr{Cvoid})::String
	st = get(_SE_STATES, scene, nothing)
	st === nothing && return "not streaming"
	return string(st.provider, ": ", length(st.shown), " shown, ", length(st.files), " loaded, ",
	              length(st.queue) + st.running, " waiting, ", length(st.dead), " none",
	              isempty(st.status) ? "" : "  — " * st.status)
end

"""
    stream_earth(; provider = :esri, date = 0, globe = true) -> scene

Open a window on the whole Earth and let it stream imagery as you zoom with the mouse wheel and turn it
with the left button. `globe = false` starts on the flat map. The window holds only a small hidden world
image as its geographic frame; the streamed tiles are the picture.
"""
function stream_earth(; provider::Symbol = :ge, date::Int = 0, globe::Bool = true)
	scene = viz().h
	_stream_base!(scene)                          # the SAME scaffold the Tools menu lays in an empty window
	if globe && ccall(_fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), scene, Cint(2)) != 1
		@warn "stream_earth: the window would not enter Globe mode; streaming into the flat 2-D map instead"
	end
	return stream_earth!(scene; provider = provider, date = date)
end

# Tools > Streaming Earth (70_window.cpp): `provider` is :ge, :esri, :bing, :osm or :stop, always the newest imagery
# (older dates: the group's "Capture dates"). An EMPTY window gets a new Earth window; a window that shows something streams into itself, in
# Globe if it will go there, else the flat 2-D map. Returns "ok" or throws (the menu shows the error).
function _stream_base!(scene::Ptr{Cvoid})
	# A scaffold only (frame, geography, globe mode): the tiles are the picture, so 360x180, never the 5400x2700 base map
	I = _georef_image!(GMT.gdaltranslate(_etopo4_path(), "-outsize 360 180"), -180.0, 180.0, -90.0, 90.0)
	I.proj4 = "+proj=longlat +datum=WGS84 +no_defs"
	I.epsg  = 4326
	_place_image_in_window(scene, I, _SE_LAYER; geographic = true)
	ccall(_fn(:gmtvtk_set_stream_base_flag_h), Cvoid, (Ptr{Cvoid}, Cstring, Cint), scene, _SE_LAYER, Cint(1))   # no Image row, no image tools, a Projection row
	return
end

function _stream_menu(scene::Ptr{Cvoid}, provider::Symbol)
	if provider === :stop
		stream_stop(scene)
		return "stopped"
	end
	if ccall(_fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), scene) == 0
		_stream_base!(scene)                      # an EMPTY window gets the world image IN ITSELF, never a new window
	end
	# The Google Earth view IS the globe (orthographic): always enter Globe, whatever the window was in (the
	# 2D/3D button still switches to the flat map, which streams too). Only a window that will not go there stays as it is.
	if ccall(_fn(:gmtvtk_get_view_mode_h), Cint, (Ptr{Cvoid},), scene) != 2
		ccall(_fn(:gmtvtk_set_view_mode_h), Cint, (Ptr{Cvoid}, Cint), scene, Cint(2)) == 1 ||
			@warn "Streaming Earth: this window would not enter Globe mode; streaming into its flat map"
	end
	stream_earth!(scene; provider = provider)       # the newest imagery; older dates from the group's "Capture dates"
	return "ok"
end

# ---- CAPTURE DATES: the dated imagery's dates as LAYERS of the one layer slider ---------------------------------
# Google: Google Earth history's capture dates under the view, then "Latest" (Google satellite); Esri: every Wayback
# release. Oldest first. They go through the SAME doors an image series does (_cube_load_common!, the layer dock,
# _cube_show_layer!, Make movie's layer source): what differs is only what a layer IS — a date the stream switches to.
const _SE_DATES = Dict{Tuple{Ptr{Cvoid}, String}, NamedTuple{(:vals, :labels), Tuple{Vector{Int}, Vector{String}}}}()
const _SE_DOCK_OPENING = Set{Ptr{Cvoid}}()     # the dock shows layer 1 as it opens: that is no date the user picked

# Open the date slider on the stream of `scene` (element `name`). false when the window does not stream dated imagery.
function _se_dates_open!(scene::Ptr{Cvoid}, name::String)::Bool
	st = get(_SE_STATES, scene, nothing)
	(name == _SE_LAYER && st !== nothing && st.provider in (:ge, :esri)) || return false
	if st.provider === :esri
		rels = reverse(_wb_releases(st.root))
		vals = [r.num for r in rels];  labels = ["Esri Wayback release " * r.date for r in rels]
		cur = something(findfirst(==(st.rel), vals), length(vals))
	else
		isempty(st.wanted) && error("Streaming Earth: no view yet to read capture dates for")
		b = [_gs_bounds(:mercator, w.level, w.row, w.col) for w in st.wanted]
		W = minimum(x[1] for x in b);  E = maximum(x[2] for x in b);  S = minimum(x[3] for x in b);  N = maximum(x[4] for x in b)
		ds = sort(_ge_dates(W, E, S, N, min(20, maximum(w.level for w in st.wanted)), "gmt"); by = d -> d.date)
		vals = push!([d.date for d in ds], 0)
		labels = push!(["Google Earth " * _ge_datestr(d.date) * "  ($(d.count) of $(d.total) tiles)" for d in ds], "Google latest")
		cur = st.date == 0 ? length(vals) : something(findfirst(==(st.date), vals), length(vals))
	end
	n = length(vals)
	_SE_DATES[(scene, name)] = (vals = vals, labels = labels)
	c = _cube_load_common!(scene, "", name, false, false, n, 0.0, 1.0, false)
	c.loaded = true
	c.cur = (layer = cur, G = nothing, cmap = "", loc = nothing, glob = nothing, flat = true, useglob = false)
	_finish_cube_element!(scene, name, n)
	_CUBE_ACTIVE[scene] = name
	push!(_SE_DOCK_OPENING, scene)
	try
		ccall(_fn(:gmtvtk_show_cube_layer_dialog), Cvoid, (Ptr{Cvoid}, Cstring, Cint), scene, name, Cint(n))
	finally
		delete!(_SE_DOCK_OPENING, scene)
	end
	ccall(_fn(:gmtvtk_cube_dock_images_h), Cvoid, (Ptr{Cvoid}, Cint), scene, Cint(1))   # no palette / netCDF save
	ccall(_fn(:gmtvtk_cube_dock_retarget_h), Cvoid, (Ptr{Cvoid}, Cstring, Cint, Cint, Cint), scene, name, Cint(n), Cint(cur), Cint(0))
	_mark_cube(scene, Cint(cur - 1), Cint(0))
	_cube_dock_labels!(scene, name)                # the exact dates, listed beside the slider
	ccall(_fn(:gmtvtk_set_title_extra_h), Cvoid, (Ptr{Cvoid}, Cstring), scene, labels[cur])
	return true
end

# Layer `k` of the date slider: the stream switches to that date (release). The one layer door, _cube_show_layer!, sends it.
function _se_dates_layer!(scene::Ptr{Cvoid}, c, k::Int, layer_index::Cint)::Nothing
	scene in _SE_DOCK_OPENING && return nothing
	d = _SE_DATES[(scene, c.info.name)]
	st = get(_SE_STATES, scene, nothing)
	(st === nothing || !(1 <= k <= length(d.vals))) && return nothing
	v = d.vals[k]
	(st.provider === :esri ? st.rel == v : st.date == v) ||
		stream_earth!(scene; provider = st.provider, date = st.provider === :ge ? v : 0, rel = st.provider === :esri ? v : 0)
	c.cur = (layer = k, G = nothing, cmap = "", loc = nothing, glob = nothing, flat = true, useglob = false)
	if _cube_driven(scene, c)
		_mark_cube(scene, layer_index, Cint(0))
		ccall(_fn(:gmtvtk_set_title_extra_h), Cvoid, (Ptr{Cvoid}, Cstring), scene, d.labels[k])
	end
	return nothing
end

# Another provider: the dates of the old one go, and so does its layer registration (the slider no longer drives it).
function _se_dates_drop!(scene::Ptr{Cvoid})
	delete!(_SE_DATES, (scene, _SE_LAYER))
	reg = get(_CUBES, scene, nothing)
	reg === nothing || delete!(reg, _SE_LAYER)
	ccall(_fn(:gmtvtk_mark_element_cube), Cvoid, (Ptr{Cvoid}, Cstring, Cint), scene, _SE_LAYER, Cint(0))
	return
end
