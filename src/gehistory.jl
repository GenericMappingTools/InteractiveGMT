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

# Bytes read WHERE THEY LIE: a contiguous view into the buffer the file/download was read into. Every nested
# protobuf message, the XOR key and the dbRoot body are such views — never copies.
const _ge_view = SubArray{UInt8, 1, Vector{UInt8}, Tuple{UnitRange{Int}}, true}
const _ge_bytes = Union{Vector{UInt8}, _ge_view}
_ge_view(b::Vector{UInt8}) = view(b, 1:length(b))

const _GE_KEY       = Ref{_ge_view}(_ge_view(UInt8[]))   # a view into the dbRoot buffer (kept alive by it)
const _GE_QVER      = Ref(0)
const _GE_ROOT      = Ref("")              # the cache root the dbRoot above was read for
const _GE_PROVIDERS = Dict{Int, String}()  # provider id -> copyright line
const _GE_PACKETS   = Dict{String, Dict{Int, _ge_node_t}}()   # "<path>.<epoch>" -> subindex -> node

# THE REQUEST GOVERNOR. Google refuses an address for a while after bursts (HTTP 403 "automated queries"),
# and a view-driven viewer asks far more than one GO does. Every request to Google goes through _ge_fetch:
#  - at most 2 at a time, one starting every _GE_GAP seconds, and at most _GE_PER_MIN in any minute (a task
#    over budget SLEEPS until a slot frees: the UI keeps pumping, nothing is dropped);
#  - the first 403/429 starts a BLOCK of _GE_BLOCK_SECS: nothing more is sent (more requests only prolong
#    it), every caller gets _ge_refused at once, and the block is kept in <root>/ge_tm/blocked_until.txt so
#    a restart does not walk straight back into it;
#  - a request that failed any other way is not repeated for _GE_MISS_SECS (no hammering a missing tile).
# ONE block for kh.google.com and khmdb.google.com alike: Google refuses the ADDRESS, and both servers were
# seen answering the same "Sorry..." page at once (checked live 2026-12-15).
const _GE_GAP        = 0.6
const _GE_PER_MIN    = 60
const _GE_BLOCK_SECS = 900.0
const _GE_MISS_SECS  = 300.0
const _GE_GOV_LOCK   = ReentrantLock()
const _GE_SEM        = Base.Semaphore(2)
const _GE_LAST       = Ref(0.0)                 # start time of the latest request
const _GE_STAMPS     = Float64[]                # start times within the last minute
const _GE_BLOCK_AT   = Ref(0.0)                 # block end (epoch s); 0 = file not read yet, -1 = no block
const _GE_MISS       = Dict{String, Float64}()  # url -> when it failed
const _GE_BLOCK_LEFT = Ref(900.0)               # length of the block just started (the message says it)
const _GE_PROBE_SECS = 60.0                     # during a block, ONE request may go out this often to see if it is over
const _GE_PROBE_AT   = Ref(0.0)                 # when the last such probe went out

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

# A protobuf message, READ WHERE IT LIES: the buffer and the index range of the message in it. Nothing is
# parsed until asked and nothing is copied: iterating it walks its fields as (field, wire, varint, lo, hi) —
# `varint` for wire 0, `lo:hi` the bytes of a length-delimited field / fixed field / group body for the others.
# A nested message is the SAME buffer with a narrower range. Only what these messages use.
struct _ge_msg
	b::Vector{UInt8}
	lo::Int
	hi::Int
end
_ge_pb(b::Vector{UInt8}) = _ge_msg(b, 1, length(b))
_ge_pb(v::_ge_view) = (r = parentindices(v)[1]; _ge_msg(parent(v), first(r), last(r)))

Base.IteratorSize(::Type{_ge_msg}) = Base.SizeUnknown()
Base.eltype(::Type{_ge_msg}) = Tuple{Int, Int, UInt64, Int, Int}
function Base.iterate(m::_ge_msg, i::Int = m.lo)
	i > m.hi && return nothing
	b = m.b
	k, i = _ge_varint(b, i)
	f = Int(k >> 3);  w = Int(k & 7)
	if w == 0
		v, i = _ge_varint(b, i)
		return (f, w, v, 0, -1), i
	elseif w == 1
		return (f, w, UInt64(0), i, i + 7), i + 8
	elseif w == 2
		n, i = _ge_varint(b, i)
		return (f, w, UInt64(0), i, i + Int(n) - 1), i + Int(n)
	elseif w == 5
		return (f, w, UInt64(0), i, i + 3), i + 4
	elseif w == 3                      # a group: its body runs to the matching end tag
		st = i;  depth = 1
		while true
			k2, j = _ge_varint(b, i)
			w2 = Int(k2 & 7)
			if w2 == 4
				depth -= 1
				depth == 0 && return (f, 3, UInt64(0), st, i - 1), j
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
	end
	error("Google Earth: unreadable packet (wire type $w)")
end

# Every bytes field `f` of `m`, as views into its buffer (lazy: nothing is collected).
_ge_get(m::_ge_msg, f::Int) = (view(m.b, lo:hi) for (ff, w, _, lo, hi) in m if ff == f && w != 0)
# The first bytes field `f` (a view), or `nothing`.
function _ge_first(m::_ge_msg, f::Int)::Union{Nothing, _ge_view}
	for (ff, w, _, lo, hi) in m
		(ff == f && w != 0) && return view(m.b, lo:hi)
	end
	return nothing
end
# The first varint field `f`, as Google's int32, or `def`.
function _ge_int(m::_ge_msg, f::Int, def::Int = 0)::Int
	for (ff, w, v, _, _) in m
		(ff == f && w == 0) && return Int(v % Int32)
	end
	return def
end

# Google Earth's XOR cipher (packets, tiles and the dbRoot body), in place.
function _ge_xor!(d::_ge_bytes, key::_ge_bytes)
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
function _ge_inflate(p::_ge_bytes)::Vector{UInt8}
	length(p) > 8 || error("Google Earth: empty packet")
	u32le(i) = UInt32(p[i]) | UInt32(p[i+1]) << 8 | UInt32(p[i+2]) << 16 | UInt32(p[i+3]) << 24
	magic = u32le(1);  n = u32le(5)
	magic == 0xadde6874 && (n = bswap(n))
	(magic == 0x7468dead || magic == 0xadde6874) || error("Google Earth: not a packet")
	out = Vector{UInt8}(undef, n);  len = Ref{Culong}(n)
	r = GC.@preserve p ccall(_ge_libz(), Cint, (Ptr{UInt8}, Ref{Culong}, Ptr{UInt8}, Culong), out, len, pointer(p, 9), length(p) - 8)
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
		# A refusal (Google's block) with an index already on disk: that index serves until the block clears.
		ok = try _ge_fetch(root, u, f) catch e
			(e isa _ge_refused && isfile(f)) || rethrow()
			false
		end
		(ok || isfile(f)) || error("Google Earth: the imagery index (dbRoot) could not be downloaded")
	end
	enc = _ge_pb(read(f))
	key = something(_ge_first(enc, 2))
	# Deciphered IN PLACE: the buffer was read for this alone, and the key lies in another field of it.
	db  = _ge_pb(_ge_inflate(_ge_xor!(something(_ge_first(enc, 3)), key)))
	_GE_QVER[] = _ge_int(_ge_pb(something(_ge_first(db, 13))), 1)
	empty!(_GE_PROVIDERS)
	for p in _ge_get(db, 3)
		pp = _ge_pb(p)
		cs = _ge_first(pp, 2)
		v  = cs === nothing ? nothing : _ge_first(_ge_pb(cs), 2)
		# The dict keeps a String: making one from the bytes is the one copy there is no way around.
		(v === nothing || isempty(v)) || (_GE_PROVIDERS[_ge_int(pp, 1)] = String(v))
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
		_ge_fetch(root, url, enc) || return nothing    # Google's block throws; a missing packet is "no imagery here"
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
		nb = _ge_pb(something(_ge_first(gb, 4)))
		img = 0;  dates = _ge_date_t[]
		for L in _ge_get(nb, 3)
			l = _ge_pb(L)
			t = _ge_int(l, 1)
			if t == 0
				img = _ge_int(l, 2)
			elseif t == 3 && (l4 = _ge_first(l, 4)) !== nothing
				for d in _ge_get(_ge_pb(l4), 1)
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
struct _ge_refused <: Exception
	left::Float64                      # seconds the block still has to run
end
_ge_refused() = _ge_refused(_GE_BLOCK_SECS)
Base.showerror(io::IO, e::_ge_refused) = print(io,
	"Google refused the requests (HTTP 403: \"your computer or network may be sending automated queries\"). " *
	"iGMT sends nothing more for about ", max(1, ceil(Int, e.left / 60)), " minute(s) so the block can clear; " *
	"then try again. What was already downloaded stays in the cache.")

# Seconds the block still runs (<= 0: none). The block file is read once per session.
function _ge_blocked_left(root::String)::Float64
	if _GE_BLOCK_AT[] == 0.0
		f = joinpath(root, "ge_tm", "blocked_until.txt")
		_GE_BLOCK_AT[] = isfile(f) ? something(tryparse(Float64, strip(read(f, String))), -1.0) : -1.0
	end
	return _GE_BLOCK_AT[] - time()
end

# A refusal starts a block; a refusal that comes soon after the previous block ended (Google is still angry)
# doubles the wait: 15, 30, 60 ... up to 240 minutes. Each retry sent into a block only prolongs it, so the
# second and later waits must be longer, not the same. A request that works again resets the count.
function _ge_block_set!(root::String)
	cf = joinpath(root, "ge_tm", "blocked_count.txt")
	n = 0
	try
		if isfile(cf)
			p = split(strip(read(cf, String)))
			(time() - parse(Float64, p[2]) < 6 * 3600) && (n = parse(Int, p[1]))
		end
	catch
	end
	n += 1
	secs = _GE_BLOCK_SECS            # one fixed wait: no escalation (nothing shows it shortens a block)
	_GE_BLOCK_AT[] = time() + secs
	_GE_BLOCK_LEFT[] = secs
	try
		mkpath(joinpath(root, "ge_tm"))
		write(joinpath(root, "ge_tm", "blocked_until.txt"), string(_GE_BLOCK_AT[]))
		write(cf, string(n, " ", time()))
	catch
	end
	return
end

# Wait for this request's turn: spacing, then the per-minute budget. Sleeps (yields), never spins.
function _ge_pace!()
	while true
		wait_s = 0.0
		lock(_GE_GOV_LOCK) do
			t = time()
			filter!(s -> t - s < 60, _GE_STAMPS)
			if length(_GE_STAMPS) >= _GE_PER_MIN
				wait_s = 60 - (t - _GE_STAMPS[1]) + 0.01
			elseif t - _GE_LAST[] < _GE_GAP
				wait_s = _GE_GAP - (t - _GE_LAST[])
			else
				_GE_LAST[] = t;  push!(_GE_STAMPS, t)
			end
		end
		wait_s == 0.0 && return
		sleep(wait_s)
	end
end

# THE ONE DOOR to Google: download `url` to `dest` (temp name + mv). true = saved; false = Google has no
# such thing (or the network failed); throws _ge_refused while Google's block runs.
function _ge_fetch(root::String, url::String, dest::String)::Bool
	# A BLOCK IS NOT FOREVER, and iGMT cannot see it end: Google lifts it on its own clock, and a new address (the
	# user changed IP, 2026-12-15) ends it at once while the 15 minutes written on disk ran on and NOTHING was
	# asked. So during a block one request a minute goes out as a probe: answered, the block is cleared and every
	# request flows again; refused, the block restarts as before.
	probe = false
	left = _ge_blocked_left(root)
	if left > 0
		lock(_GE_GOV_LOCK) do
			if time() - _GE_PROBE_AT[] >= _GE_PROBE_SECS
				_GE_PROBE_AT[] = time()
				probe = true
			end
		end
		probe || throw(_ge_refused(left))
	end
	t0 = lock(() -> get(_GE_MISS, url, 0.0), _GE_GOV_LOCK)
	time() - t0 < _GE_MISS_SECS && return false
	Base.acquire(_GE_SEM)
	try
		_ge_pace!()
		left = _ge_blocked_left(root)              # another task may have met the block while this one waited
		(left > 0 && !probe) && throw(_ge_refused(left))
		tmp = string(dest, ".", time_ns(), ".part")
		try
			r = Downloads.request(url; output = tmp, throw = false, timeout = 60)
			st = r isa Downloads.Response ? r.status : 0
			if st == 403 || st == 429
				_ge_block_set!(root)
				throw(_ge_refused(_GE_BLOCK_LEFT[]))
			end
			if 200 <= st < 300 && filesize(tmp) >= 100
				mv(tmp, dest; force = true)
				rm(joinpath(root, "ge_tm", "blocked_count.txt"); force = true)     # it works: the next refusal starts at 15 min again
				if _GE_BLOCK_AT[] > time()                 # a probe got through: the block is over
					_GE_BLOCK_AT[] = -1.0
					rm(joinpath(root, "ge_tm", "blocked_until.txt"); force = true)
				end
				return true
			end
		catch e
			e isa _ge_refused && rethrow()
		finally
			rm(tmp; force = true)
		end
		lock(() -> (_GE_MISS[url] = time()), _GE_GOV_LOCK)
		return false
	finally
		Base.release(_GE_SEM)
	end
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
# "Latest" (T = 0) is ONLY the picture Google itself shows by default: one blended layer, no seams. A node
# without one answers `nothing`, and the caller covers the tile with its nearest ancestor's default picture
# (the mosaic's ancestor walk, the streamer's stand-ins) — as Google Earth does. Never a dated capture: that
# comes from another day and season tile by tile, the patchwork of differently toned squares (2026-12-15).
function _ge_pick(n::_ge_node_t, T::Int)::Union{Nothing, _ge_date_t}
	T == 0 && return n.img > 0 ? (date = 0, epoch = n.img, prov = 0) : nothing
	ds = sort!([d for d in n.dates if d.date > _GE_MIN_DATE]; by = d -> d.date)
	if isempty(ds)
		return n.img > 0 ? (date = 0, epoch = n.img, prov = 0) : nothing
	end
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
	_ge_fetch(root, url, enc) || return ""         # Google's block throws; a missing tile is "not served"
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
looked at carry it (out of `total`). A large view is sampled on a 3x3 grid of its tiles (each sample is a
chain of packets, every one a request to Google: few samples, so few requests).
"""
function _ge_dates(W, E, S, N, L::Int, cache::String)
	root = _wb_cache_root(cache)
	_ge_dbroot!(root)
	r0, r1, c0, c1 = _ge_span(W, E, S, N, L)
	rows = r1 - r0 + 1 <= 3 ? (r0:r1) : unique(round.(Int, range(r0, r1; length = 3)))
	cols = c1 - c0 + 1 <= 3 ? (c0:c1) : unique(round.(Int, range(c0, c1; length = 3)))
	cnt = Dict{Int, Int}();  total = 0;  refused = nothing
	for r in rows, c in cols
		p = _ge_path(r, c, L)
		# The index ALREADY ON DISK first (no request for what is known); Google only for what is not. A refusal
		# leaves that place out, never the whole answer: the dates of every place that is known still come back.
		n = _se_ge_node_offline(root, p)
		if n === missing
			n = try _ge_node(root, p) catch e
				e isa _ge_refused || rethrow()
				refused = e;  nothing
			end
		end
		n === nothing && continue
		total += 1
		for d in unique(d.date for d in n.dates if d.date > _GE_MIN_DATE)
			cnt[d] = get(cnt, d, 0) + 1
		end
	end
	(total == 0 && refused !== nothing) && throw(refused)      # nothing known at all: the refusal IS the answer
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
	length(src) > 600 && error("Google Earth history: $(length(src)) pictures at level $L — pick a smaller area or zoom out " *
	                           "(Google blocks an address that asks for too much)")
	_tiles_log(dlg, "Google Earth history: $(length(src)) picture(s) for $ntile tile(s) at level $L")
	files = Dict{String, String}()
	n_new = Threads.Atomic{Int}(0)
	# Two at a time: Google blocks an address that sends it bursts. Once it refuses, nothing more is asked.
	refused = Ref{Union{Nothing, _ge_refused}}(nothing)
	asyncmap(collect(keys(src)); ntasks = 2) do q
		refused[] === nothing || return nothing
		n, d = src[q]
		had = isfile(joinpath(root, "ge_tm", "_tiles", string(length(q) - 1), q, "$(_ge_ymd(d.date))_$(d.prov).jpg"))
		f = try
			_ge_tile!(root, q, n, d)
		catch e
			e isa _ge_refused || rethrow()
			refused[] = e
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
	refused[] === nothing || throw(refused[])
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

# The level the picker's BACKGROUND is fetched at: the asked one, coarsened until it is at most `maxtiles`
# tiles — a background must never cost hundreds of requests to Google on every pan or zoom.
function _ge_bg_level(W, E, S, N, L::Int, maxtiles::Int = 16)::Int
	while L > 1
		r0, r1, c0, c1 = _ge_span(W, E, S, N, L)
		(r1 - r0 + 1) * (c1 - c0 + 1) <= maxtiles && break
		L -= 1
	end
	return max(1, L)
end

# "GEHist:<packed date>" -> the date (0 = latest); -1 when `prov` is not a Google Earth history request.
_ge_req(prov::AbstractString)::Int = startswith(prov, "GEHist:") ? something(tryparse(Int, prov[8:end]), 0) : -1
