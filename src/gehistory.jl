# gehistory.jl — Google Earth historical imagery ("time machine") in the Tiles Tool: dated aerial and
# satellite pictures, back to the 1990s/2000s in many places, as Google Earth Pro's History slider
# shows them. Provider "Google Earth history" in the picker, a capture date in the box beside it.
#
# THE PROTOCOL (verified live 2026-12-10; the open-source GEHistoricalImagery implements the same):
#  - `khmdb.google.com/dbRoot.v5?db=tm` — a protobuf holding the XOR KEY every packet and tile is
#    encrypted with, the quadtree version (the root packet's epoch) and the providers' copyright lines.
#  - Quadtree PACKETS `flatfile?db=tm&qp-<path>-q.<epoch>`, one per 4 levels (XOR + zlib): per node, the
#    dated tiles that exist there (date, epoch, provider) and the epoch of the child packet.
#  - TILES `flatfile?db=tm&f1-<path>-i.<epoch>-<hexdate>` (XOR): a 256x256 JPEG. Provider 0 means the
#    picture is the one Google shows by default today: `kh.google.com/flatfile?f1-<path>-i.<epoch>`.
#  - Tiling is NOT Web Mercator: a plate carrée quadtree whose root "0" spans -180..180 in BOTH lon and
#    lat (the part beyond ±90 is empty), path digits 0 SW, 1 SE, 2 NE, 3 NW. Level L has 2^L tiles across,
#    so it is as fine in longitude as Web Mercator zoom L, and the tiles are already in lon/lat: no warp.
#
# GMT.mosaic does not know this tiling, so the mosaic is assembled HERE, by GDAL: a VRT laying the tile
# files out in lon/lat, cut to the box. A date asks, per tile, for the LATEST capture on or before it
# (Google Earth's own History rule); a tile with nothing that old takes the oldest it has. A tile with
# no imagery at the asked level at all is covered by its nearest coarser ancestor, enlarged under it.
#
# THE CACHE, under the SAME root GMT.mosaic and Wayback use (_wb_cache_root):
#   <root>/ge_tm/dbroot.bin                                  dbRoot as served (re-read once a day)
#   <root>/ge_tm/_packets/<path>.<epoch>.bin                 decoded packet; an epoch never changes
#   <root>/ge_tm/_tiles/<L>/<path>/<yyyymmdd>_<prov>.jpg     decoded tile — one file per real picture,
#                                                            shared by every date that shows it
# Downloads go through Wayback's `_wb_fetch` (temp name + mv, never throws): same operation, same function.
#
# Google's terms do not provide for this use, and the protocol can change without notice.

const _GE_HOST = "https://khmdb.google.com"
const _GE_KH   = "https://kh.google.com"
const _GE_MIN_DATE = 545                   # packed 0001-01-01: "no real date" (skipped, as Google Earth does)

const _ge_date_t = NamedTuple{(:date, :epoch, :prov), Tuple{Int, Int, Int}}
const _ge_node_t = NamedTuple{(:child, :img, :dates), Tuple{Int, Int, Vector{_ge_date_t}}}

const _GE_KEY       = Ref{Vector{UInt8}}(UInt8[])
const _GE_QVER      = Ref(0)
const _GE_ROOT      = Ref("")              # the cache root the dbRoot above was read for
const _GE_PROVIDERS = Dict{Int, String}()  # provider id -> copyright line
const _GE_PACKETS   = Dict{String, Dict{Int, _ge_node_t}}()   # "<path>.<epoch>" -> subindex -> node

# ---------- the wire formats ----------

function _ge_varint(b::Vector{UInt8}, i::Int)
	v = UInt64(0);  s = 0
	while true
		x = b[i];  i += 1
		v |= UInt64(x & 0x7f) << s
		x < 0x80 && return v, i
		s += 7
	end
end

# A protobuf message as (field, wire, value): value is a UInt64 (varint), or the bytes of a
# length-delimited field / group body. Only what these messages use.
function _ge_pb(b::Vector{UInt8})::Vector{Tuple{Int, Int, Any}}
	out = Tuple{Int, Int, Any}[]
	i = 1
	while i <= length(b)
		k, i = _ge_varint(b, i)
		f = Int(k >> 3);  w = Int(k & 7)
		if w == 0
			v, i = _ge_varint(b, i);  push!(out, (f, w, v))
		elseif w == 1
			push!(out, (f, w, b[i:i+7]));  i += 8
		elseif w == 2
			n, i = _ge_varint(b, i);  push!(out, (f, w, b[i:i+Int(n)-1]));  i += Int(n)
		elseif w == 5
			push!(out, (f, w, b[i:i+3]));  i += 4
		elseif w == 3                      # a group: its body runs to the matching end tag
			st = i;  depth = 1
			while true
				k2, j = _ge_varint(b, i)
				w2 = Int(k2 & 7)
				if w2 == 4
					depth -= 1
					if depth == 0
						push!(out, (f, 3, b[st:i-1]));  i = j
						break
					end
					i = j
				elseif w2 == 3
					depth += 1;  i = j
				elseif w2 == 0
					_, i = _ge_varint(b, j)
				elseif w2 == 1
					i = j + 8
				elseif w2 == 5
					i = j + 4
				else
					n, j = _ge_varint(b, j);  i = j + Int(n)
				end
			end
		else
			error("Google Earth: unreadable packet (wire type $w)")
		end
	end
	return out
end
_ge_get(m, f) = [v for (ff, _, v) in m if ff == f]
_ge_int(m, f, def = 0) = (v = _ge_get(m, f); isempty(v) ? def : Int(v[1] % Int32))

# Google Earth's XOR cipher (packets, tiles and the dbRoot body), in place.
function _ge_xor!(d::Vector{UInt8}, key::Vector{UInt8})
	off = 16
	@inbounds for j in eachindex(d)
		d[j] ⊻= key[off+1];  off += 1
		(off & 7) == 0 && (off += 16)
		off >= length(key) && (off = (off + 8) % 24)
	end
	return d
end

# zlib, from the library Julia itself ships (no package needed).
function _ge_libz()
	for c in ("libz", "libz.so.1", "libz.1.dylib", joinpath(Sys.BINDIR, Base.LIBDIR, "julia", "libz.so.1"))
		h = Libdl.dlopen_e(c)
		h == C_NULL || return Libdl.dlsym(h, :uncompress)
	end
	error("Google Earth: no zlib library found")
end

# A packet's body: 4-byte magic 0x7468dead, the decompressed size, then a zlib stream.
function _ge_inflate(p::Vector{UInt8})::Vector{UInt8}
	length(p) > 8 || error("Google Earth: empty packet")
	magic = reinterpret(UInt32, p[1:4])[1];  n = reinterpret(UInt32, p[5:8])[1]
	magic == 0xadde6874 && (n = bswap(n))
	(magic == 0x7468dead || magic == 0xadde6874) || error("Google Earth: not a packet")
	out = Vector{UInt8}(undef, n);  len = Ref{Culong}(n)
	r = ccall(_ge_libz(), Cint, (Ptr{UInt8}, Ref{Culong}, Ptr{UInt8}, Culong), out, len, pointer(p, 9), length(p) - 8)
	r == 0 || error("Google Earth: packet does not decompress (zlib $r)")
	return out
end

# ---------- tiles and paths ----------

# The quadtree path of tile (row, col) at level L; rows count from the SOUTH.
function _ge_path(row::Int, col::Int, L::Int)::String
	ch = Vector{Char}(undef, L + 1)
	for i in L+1:-1:1
		rb = row & 1;  cb = col & 1;  row >>= 1;  col >>= 1
		ch[i] = Char(0x30 | (rb << 1) | (rb ⊻ cb))
	end
	return String(ch)
end
_ge_rowcol(v::Real, L::Int) = clamp(floor(Int, (v + 180) / 360 * (1 << L)), 0, (1 << L) - 1)
# The tile (row, col, level) of a path.
function _ge_tile_of(p::String)
	r = 0;  c = 0
	for ch in p[2:end]
		cell = (ch - '0') & 3;  rb = cell >> 1;  cb = rb ⊻ (cell & 1)
		r = (r << 1) | rb;  c = (c << 1) | cb
	end
	return r, c, length(p) - 1
end

# A node's number inside its packet: the root packet numbers its 4 levels top-down (root 0, children
# 1..4, ...); every other packet numbers its 4 levels below the packet's own node, 85 per top child.
function _ge_rootsub(p::AbstractString)::Int
	s = 0
	for c in p[2:end]
		s = s * 4 + (c - '0') + 1
	end
	return s
end
function _ge_subindex(p::String)::Int
	n = length(p)
	n <= 4 && return _ge_rootsub(p)
	s = p[((n - 1) ÷ 4) * 4 + 1:end]
	return _ge_rootsub(s) + (s[1] - '0') * 85 + 1
end

_ge_pack(y::Int, m::Int, d::Int) = (y << 9) | (m << 5) | d
_ge_datestr(v::Int) = v <= _GE_MIN_DATE ? "current" :
	string(v >> 9, "-", lpad((v >> 5) & 15, 2, '0'), "-", lpad(v & 31, 2, '0'))
_ge_ymd(v::Int) = v <= _GE_MIN_DATE ? "current" : replace(_ge_datestr(v), "-" => "")

# ---------- dbRoot and packets ----------

# The key, the quadtree version and the provider names, read once per session (per cache root).
function _ge_dbroot!(root::String)
	(!isempty(_GE_KEY[]) && _GE_ROOT[] == root) && return
	dir = joinpath(root, "ge_tm");  mkpath(dir)
	f = joinpath(dir, "dbroot.bin")
	if !(isfile(f) && time() - mtime(f) < 86400)
		u = "$_GE_HOST/dbRoot.v5?db=tm&hl=en&gl=us&output=proto"
		ok = _wb_fetch(u, f)
		(ok || isfile(f)) || _ge_check_refused(u)
		(ok || isfile(f)) || error("Google Earth: the imagery index (dbRoot) could not be downloaded")
	end
	enc = _ge_pb(read(f))
	key = _ge_get(enc, 2)[1]
	db  = _ge_pb(_ge_inflate(_ge_xor!(copy(_ge_get(enc, 3)[1]), key)))
	_GE_QVER[] = _ge_int(_ge_pb(_ge_get(db, 13)[1]), 1)
	empty!(_GE_PROVIDERS)
	for p in _ge_get(db, 3)
		pp = _ge_pb(p)
		cs = _ge_get(pp, 2)
		v  = isempty(cs) ? UInt8[] : (x = _ge_get(_ge_pb(cs[1]), 2); isempty(x) ? UInt8[] : x[1])
		isempty(v) || (_GE_PROVIDERS[_ge_int(pp, 1)] = String(copy(v)))
	end
	_GE_KEY[] = key
	_GE_ROOT[] = root
	return
end

# Packet `path` at `epoch`, decoded: subindex -> (child packet epoch, default imagery epoch, dates).
# From memory, else from the cache, else downloaded. `nothing` when Google has no such packet.
function _ge_packet(root::String, path::String, epoch::Int)::Union{Nothing, Dict{Int, _ge_node_t}}
	k = "$path.$epoch"
	haskey(_GE_PACKETS, k) && return _GE_PACKETS[k]
	f = joinpath(root, "ge_tm", "_packets", "$k.bin")
	if !isfile(f)
		mkpath(dirname(f))
		enc = f * ".enc"
		url = "$_GE_HOST/flatfile?db=tm&qp-$path-q.$epoch"
		if !_wb_fetch(url, enc)
			_ge_check_refused(url)                 # Google's block is an error, never "no imagery here"
			return nothing
		end
		try
			tmp = string(f, ".", time_ns(), ".part")
			write(tmp, _ge_inflate(_ge_xor!(read(enc), _GE_KEY[])))
			mv(tmp, f; force = true)
		finally
			rm(enc; force = true)
		end
	end
	nodes = Dict{Int, _ge_node_t}()
	for g in _ge_get(_ge_pb(read(f)), 2)
		gb = _ge_pb(g)
		nb = _ge_pb(_ge_get(gb, 4)[1])
		img = 0;  dates = _ge_date_t[]
		for L in _ge_get(nb, 3)
			l = _ge_pb(L)
			t = _ge_int(l, 1)
			if t == 0
				img = _ge_int(l, 2)
			elseif t == 3 && !isempty(_ge_get(l, 4))
				for d in _ge_get(_ge_pb(_ge_get(l, 4)[1]), 1)
					dd = _ge_pb(d)
					push!(dates, (date = _ge_int(dd, 1), epoch = _ge_int(dd, 2), prov = _ge_int(dd, 3)))
				end
			end
		end
		nodes[_ge_int(gb, 3)] = (child = _ge_int(nb, 2), img = img, dates = dates)
	end
	_GE_PACKETS[k] = nodes
	return nodes
end

# GOOGLE'S BLOCK. After a burst of requests Google refuses an address for a while: HTTP 403 with its
# "your computer or network may be sending automated queries" page, for every packet and tile. A failed
# fetch is therefore asked ONCE more for its status (only on failure, so it costs nothing while Google
# answers) and, refused, ends the whole request with an error saying so: no more requests thrown at the
# block (which only prolongs it), and no "no imagery here" that is not true.
struct _ge_refused <: Exception end
Base.showerror(io::IO, ::_ge_refused) = print(io,
	"Google refused the requests (HTTP 403: \"your computer or network may be sending automated queries\"). " *
	"Google blocks an address for a while after many requests: wait some minutes and try again. " *
	"What was already downloaded stays in the cache.")
function _ge_check_refused(url::String)
	st = try
		r = Downloads.request(url; output = IOBuffer(), throw = false, timeout = 30)
		r isa Downloads.Response ? r.status : 0
	catch
		0
	end
	(st == 403 || st == 429) && throw(_ge_refused())
	return
end

# The node of tile `p`, through the chain of packets above it; `nothing` where Google has none.
function _ge_node(root::String, p::String)::Union{Nothing, _ge_node_t}
	pk = _ge_packet(root, "0", _GE_QVER[])
	pk === nothing && return nothing
	for e in 4:4:length(p)-1
		pre = p[1:e]
		n = get(pk, _ge_subindex(pre), nothing)
		(n === nothing || n.child == 0) && return nothing
		pk = _ge_packet(root, pre, n.child)
		pk === nothing && return nothing
	end
	return get(pk, _ge_subindex(p), nothing)
end

# Which picture of node `n` a request for date `T` (packed; 0 = the newest) shows: the latest capture on
# or before T, else the oldest one there is; a node with no dated pictures shows its default one.
function _ge_pick(n::_ge_node_t, T::Int)::Union{Nothing, _ge_date_t}
	ds = sort!([d for d in n.dates if d.date > _GE_MIN_DATE]; by = d -> d.date)
	if isempty(ds)
		return n.img > 0 ? (date = 0, epoch = n.img, prov = 0) : nothing
	end
	T == 0 && return ds[end]
	k = findlast(d -> d.date <= T, ds)
	return k === nothing ? ds[1] : ds[k]
end

# The decoded tile file of picture `d` of node `n` at `p`, downloaded into the STORE when missing.
# "" when Google does not serve it.
function _ge_tile!(root::String, p::String, n::_ge_node_t, d::_ge_date_t)::String
	L = length(p) - 1
	f = joinpath(root, "ge_tm", "_tiles", string(L), p, "$(_ge_ymd(d.date))_$(d.prov).jpg")
	isfile(f) && return f
	mkpath(dirname(f))
	url = d.prov != 0 ? "$_GE_HOST/flatfile?db=tm&f1-$p-i.$(d.epoch)-$(string(d.date, base = 16))" :
	      "$_GE_KH/flatfile?f1-$p-i.$(n.img)"
	enc = f * ".enc"
	if !_wb_fetch(url, enc)
		_ge_check_refused(url)                     # Google's block: an error, not a missing tile
		return ""
	end
	try
		b = _ge_xor!(read(enc), _GE_KEY[])
		(length(b) > 3 && b[1] == 0xff && b[2] == 0xd8) || return ""     # not a JPEG: no picture
		tmp = string(f, ".", time_ns(), ".part")
		write(tmp, b)
		mv(tmp, f; force = true)
	finally
		rm(enc; force = true)
	end
	return f
end

# ---------- what the picker and GO ask ----------

# The tiles (row, col) of level L covering W/E/S/N.
function _ge_span(W, E, S, N, L::Int)
	n = 1 << L;  d = 360 / n
	c0 = _ge_rowcol(W, L);  c1 = clamp(ceil(Int, (E + 180) / d) - 1, c0, n - 1)
	r0 = _ge_rowcol(S, L);  r1 = clamp(ceil(Int, (N + 180) / d) - 1, r0, n - 1)
	return r0, r1, c0, c1
end

"""
    _ge_dates(W, E, S, N, L, cache) -> Vector{(date, count, total)}

The capture dates Google has over W/E/S/N at level `L`, newest first, each with how many of the tiles
looked at carry it (out of `total`). A large view is sampled on a 5x5 grid of its tiles (each sample is a
chain of packets, read on the UI thread).
"""
function _ge_dates(W, E, S, N, L::Int, cache::String)
	root = _wb_cache_root(cache)
	_ge_dbroot!(root)
	r0, r1, c0, c1 = _ge_span(W, E, S, N, L)
	rows = r1 - r0 + 1 <= 5 ? (r0:r1) : unique(round.(Int, range(r0, r1; length = 5)))
	cols = c1 - c0 + 1 <= 5 ? (c0:c1) : unique(round.(Int, range(c0, c1; length = 5)))
	cnt = Dict{Int, Int}();  total = 0
	for r in rows, c in cols
		n = _ge_node(root, _ge_path(r, c, L))
		n === nothing && continue
		total += 1
		for d in unique(d.date for d in n.dates if d.date > _GE_MIN_DATE)
			cnt[d] = get(cnt, d, 0) + 1
		end
	end
	return [(date = d, count = cnt[d], total = total) for d in sort!(collect(keys(cnt)); rev = true)]
end

"""
    _ge_mosaic(dlg, W, E, S, N, L, T, cache) -> (GMTimage, Dict{(date, prov) => ntiles})

The mosaic of Google Earth's historical imagery over W/E/S/N at level `L`, showing per tile the picture
of date `T` (packed `(y<<9)|(m<<5)|d`, 0 = the newest), in geographic coordinates. Also returns how many
tiles each real picture (capture date, provider) fills — what the picker's Downloads info reports.
"""
function _ge_mosaic(dlg::Ptr{Cvoid}, W, E, S, N, L::Int, T::Int, cache::String)
	root = _wb_cache_root(cache)
	_ge_dbroot!(root)
	r0, r1, c0, c1 = _ge_span(W, E, S, N, L)
	ntile = (r1 - r0 + 1) * (c1 - c0 + 1)
	ntile > 4096 && error("Google Earth history: $ntile tiles at level $L — pick a smaller area or zoom out")
	# Which picture covers each tile: its own, else its nearest coarser ancestor's (up to 8 levels up).
	src = Dict{String, Tuple{_ge_node_t, _ge_date_t}}()       # path -> (node, picture), ancestors once
	used = Dict{Tuple{Int, Int}, Int}()
	for r in r0:r1, c in c0:c1
		p = _ge_path(r, c, L)
		for up in 0:min(8, L)
			q = p[1:end-up]
			if haskey(src, q)                     # an ancestor already covering a neighbour: shared
				k = (src[q][2].date, src[q][2].prov);  used[k] = get(used, k, 0) + 1
				break
			end
			n = _ge_node(root, q)
			n === nothing && continue
			d = _ge_pick(n, T)
			d === nothing && continue
			src[q] = (n, d)
			k = (d.date, d.prov);  used[k] = get(used, k, 0) + 1
			break
		end
	end
	isempty(src) && error("Google Earth history: no imagery over this area")
	_tiles_log(dlg, "Google Earth history: $(length(src)) picture(s) for $ntile tile(s) at level $L")
	files = Dict{String, String}()
	n_new = Threads.Atomic{Int}(0)
	# Two at a time: Google blocks an address that sends it bursts. Once it refuses, nothing more is asked.
	refused = Ref(false)
	asyncmap(collect(keys(src)); ntasks = 2) do q
		refused[] && return nothing
		n, d = src[q]
		had = isfile(joinpath(root, "ge_tm", "_tiles", string(length(q) - 1), q, "$(_ge_ymd(d.date))_$(d.prov).jpg"))
		f = try
			_ge_tile!(root, q, n, d)
		catch e
			e isa _ge_refused || rethrow()
			refused[] = true
			return nothing
		end
		isempty(f) && return _tiles_log(dlg, "Google Earth history: tile $q ($(_ge_datestr(d.date))) not served")
		had || Threads.atomic_add!(n_new, 1)
		lock(_TILE_LOCK) do
			files[q] = f
		end
		return nothing
	end
	_tiles_log(dlg, "Google Earth history: $(n_new[]) picture(s) downloaded, $(length(files) - n_new[]) from the cache")
	refused[] && throw(_ge_refused())
	isempty(files) && error("Google Earth history: Google served none of the pictures")
	# The VRT: level-L pixels (d/256 degrees), coarse ancestors first so the real tiles lie on top.
	d  = 360 / (1 << L)
	px = d / 256
	x0 = c0 * d - 180;  ytop = (r1 + 1) * d - 180
	nx = (c1 - c0 + 1) * 256;  ny = (r1 - r0 + 1) * 256
	io = IOBuffer()
	print(io, "<VRTDataset rasterXSize=\"$nx\" rasterYSize=\"$ny\">\n  <SRS>EPSG:4326</SRS>\n",
	      "  <GeoTransform>$(repr(x0)), $(repr(px)), 0, $(repr(ytop)), 0, $(repr(-px))</GeoTransform>\n")
	order = sort!(collect(keys(files)); by = length)
	for band in 1:3
		print(io, "  <VRTRasterBand dataType=\"Byte\" band=\"$band\">\n")
		for q in order
			r, c, Lq = _ge_tile_of(q)
			dq = 360 / (1 << Lq)
			sz = 256 * (1 << (L - Lq))
			ox = round(Int, ((c * dq - 180) - x0) / px)
			oy = round(Int, (ytop - ((r + 1) * dq - 180)) / px)
			rs = Lq < L ? " resampling=\"cubic\"" : ""
			fn = replace(_gmt_safe_path(files[q]; quoted = false), "&" => "&amp;", "<" => "&lt;")
			print(io, "    <SimpleSource$rs><SourceFilename relativeToVRT=\"0\">", fn,
			      "</SourceFilename><SourceBand>$band</SourceBand>",
			      "<SrcRect xOff=\"0\" yOff=\"0\" xSize=\"256\" ySize=\"256\"/>",
			      "<DstRect xOff=\"$ox\" yOff=\"$oy\" xSize=\"$sz\" ySize=\"$sz\"/></SimpleSource>\n")
		end
		print(io, "  </VRTRasterBand>\n")
	end
	print(io, "</VRTDataset>\n")
	vrt = joinpath(tempdir(), "igmt_ge_$(time_ns()).vrt")
	write(vrt, String(take!(io)))
	I = try
		lock(_TILE_LOCK) do                       # GDAL/GMT: one call at a time (tilestool.jl)
			GMT.gdaltranslate(_gmt_safe_path(vrt; quoted = false),
			                  ["-projwin", string(W), string(N), string(E), string(S), "-of", "GTiff"])
		end
	finally
		rm(vrt; force = true)
	end
	return I, used
end

# Downloads-info lines for what a mosaic shows: capture date, how many tiles, provider's copyright.
function _ge_used_lines(used::Dict{Tuple{Int, Int}, Int})::Vector{String}
	out = String[]
	for ((d, p), k) in sort!(collect(used); by = x -> x[1][1], rev = true)
		who = p == 0 ? "Google's current imagery" : get(_GE_PROVIDERS, p, "provider $p")
		push!(out, string(_ge_datestr(d), "  ", k, " tile(s)  ", isempty(who) ? "provider $p" : who))
	end
	return out
end

# The picker's date box for the view: "0|Latest" then "packed|yyyy-mm-dd  (k of n tiles)" newest first.
# ALWAYS answers: a box left empty says nothing. When the dates cannot be had, the box says why in a line
# of its own (picking it is the same as Latest) and Downloads info has the whole message.
function _ge_push_dates(dlg::Ptr{Cvoid}, W, E, S, N, L::Int, cache::String)
	lines = ["0|Latest"]
	try
		ds = _ge_dates(W, E, S, N, L, cache)
		for d in ds
			push!(lines, string(d.date, "|", _ge_datestr(d.date), "  (", d.count, " of ", d.total, " tiles)"))
		end
		isempty(ds) && push!(lines, "0|(no dated imagery under this view)")
	catch e
		push!(lines, e isa _ge_refused ? "0|(no dates: Google refused, see Downloads info)" :
		                                 "0|(no dates: see Downloads info)")
		_tiles_log(dlg, "Google Earth history: dates unavailable: $(sprint(showerror, e))")
	end
	ccall(_fn(:gmtvtk_tiles_set_releases), Cvoid, (Ptr{Cvoid}, Cstring), dlg, join(lines, '\n'))
	return
end

# "GEHist:<packed date>" -> the date (0 = latest); -1 when `prov` is not a Google Earth history request.
_ge_req(prov::AbstractString)::Int = startswith(prov, "GEHist:") ? something(tryparse(Int, prov[8:end]), 0) : -1
