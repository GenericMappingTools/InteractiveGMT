# Based on SphGLLTools/SphModel by Caio Ciardelli, University of Sao Paulo.
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# SphModel Earth models, in Julia: a block crust, and a mantle made of B-splines (radius) times spherical harmonics.
# Translated from the C library of the sphglltools fork (lib/sphglltools.c), which is itself based on the bkmns2*
# programs, and checked against it. Differences from those programs:
#   - Legendre functions come from the fully normalized recursion in degree, so no degree overflows.
#   - B-splines are evaluated at the radius asked, not at the closest of 100001 tabulated ones.
#   - A radius on the boundary of two zones belongs to the upper one. The programs add both.
#   - The mean model is interpolated between the two nodes that enclose the radius.

import Pkg									# Only for the 7z that comes with Julia

export SphModel, ModelGrid, ModelSection, depthcube, depthslice, section, columns, profile, points, meanmodel,
       greatcircle, powerspectrum

const EARTH_R  = 6371.0
const CMB_R    = 0.54622508				# Same limits as in sphmodel/setup/constants.h
const MOHO_R   = 0.98744310
const TOP_R    = 1.00078481
const NO_VALUE = 1e-15					# Blocks below this have no data
const ZONE_GAP = 1e-4					# Rounding gaps between zones up to this (0.6 km) are closed
const K_NONE, K_CRUST = 0, -1			# Where a depth is. > 0 is the number of the zone
const NBLOCK   = 16						# Places evaluated together, the unit of work of a thread

_radius(depth) = 1.0 - depth / EARTH_R
_depth(r) = (1.0 - r) * EARTH_R
_n2i(n, m) = n * (n + 1) ÷ 2 + m + 1	# Position of degree n, order m
_ncoef(N) = (N + 1) * (N + 2) ÷ 2

# ------------------------------------------------------------------------------------------ model
struct Zone
	rmin::Float64
	rmax::Float64
	dg::Int								# Degree of the splines
	T::Vector{Float64}					# Knots
	N::Int								# Largest degree of the harmonics
	A::Matrix{Float64}					# Coefficients [_n2i(n, m), spline], cosines
	B::Matrix{Float64}					# and sines
end

struct ModelInfo
	has_crust::Bool
	has_mean::Bool
	zone_nmax::NTuple{3,Int}
	zone_nsplines::NTuple{3,Int}
	zone_top::NTuple{3,Float64}
	zone_bottom::NTuple{3,Float64}
	depth_min::Float64
	depth_max::Float64
end

"""
	SphModel(dir, prm)

Open parameter `prm` ("vs", "vp", "rho", "vsv", ...) of the model in directory `dir`. The crust and the mean
model files may be missing: then the crust is NaN and `pert=true` is an error. The crust is read from
`crust/<prm>.bin`, or directly from the archive the models are distributed in, `<prm>.tar.xz` or `<prm>.xz`: nothing
is unpacked to the disk.
"""
mutable struct SphModel
	const dir::String
	const prm::String
	const info::ModelInfo
	zones::Vector{Zone}					# Empty once closed
	crust::Array{Float32,3}				# [radius, colatitude, longitude], empty if there is none
	mr::Vector{Float64}					# Mean model, radius increasing. Empty if there is none
	vam::Vector{Float64}
	vgm::Vector{Float64}
end

function SphModel(dir::AbstractString, prm::Union{AbstractString,Symbol})
	p = String(prm)
	(isempty(p) || any(in(p), ('/', '\\', ':'))) && throw(ArgumentError("invalid parameter name \"$p\""))
	zones = [_read_zone(joinpath(dir, "mantle", "knots_Z$k.dat"), joinpath(dir, "mantle", "mns_Z$(k)_$p.dat")) for k in 2:4]
	fm, fc = joinpath(dir, "1D_mean", "$p.dat"), _crust_file(String(dir), p)				# These two may be missing, but not wrong
	mr, vam, vgm = isfile(fm) ? _read_mean(fm) : (Float64[], Float64[], Float64[])
	crust = !isempty(fc) ? _read_crust(fc) : Array{Float32,3}(undef, 0, 0, 0)
	return _model(String(dir), p, zones, crust, mr, vam, vgm)
end

function _model(dir::String, prm::String, zones, crust, mr, vam, vgm)
	three(f) = ntuple(k -> f(zones[k]), 3)
	top, bottom = three(z -> _depth(z.rmax)), three(z -> _depth(z.rmin))
	info = ModelInfo(!isempty(crust), !isempty(mr), three(z -> z.N), three(z -> size(z.A, 2)), top, bottom,
	                 isempty(crust) ? top[1] : _depth(TOP_R), _depth(max(zones[3].rmin, CMB_R)))
	return SphModel(dir, prm, info, zones, crust, mr, vam, vgm)
end

"Forget the data of the model, for who does not want to wait for the garbage collector."
function Base.close(m::SphModel)
	m.zones, m.crust = Zone[], Array{Float32,3}(undef, 0, 0, 0)
	m.mr, m.vam, m.vgm = Float64[], Float64[], Float64[]
	return nothing
end
Base.isopen(m::SphModel) = !isempty(m.zones)
_check(m::SphModel) = isopen(m) ? m : error("SphGLLTools: the model is closed")

function Base.show(io::IO, m::SphModel)
	i = m.info
	print(io, "SphModel \"", m.prm, "\" in ", m.dir, isopen(m) ? "" : " (closed)", ": ", round(i.depth_min; digits=1), " to ",
	      round(i.depth_max; digits=1), " km, degrees ", join(i.zone_nmax, "/"),
	      i.has_crust ? "" : ", no crust", i.has_mean ? "" : ", no mean model")
end

# ------------------------------------------------------------------------------------------ files
_bad(path) = error("SphGLLTools: file does not have the expected contents: $path")
_text(path) = isfile(path) ? read(path, String) : error("SphGLLTools: cannot open or read file: $path")

function _number(::Type{T}, s, path)::T where T
	v = tryparse(T, s)
	(v === nothing || !isfinite(v)) && _bad(path)
	return v
end

function _read_zone(fknots::String, fcoef::String)
	s = _text(fknots)
	w = split(SubString(s, something(findfirst('\n', s), lastindex(s))))		# After the header
	length(w) >= 4 || _bad(fknots)
	nn, dg = _number(Int, w[1], fknots), _number(Int, w[2], fknots)
	rmin, rmax = _number(Float64, w[3], fknots), _number(Float64, w[4], fknots)
	(2 <= nn <= 10000 && 0 <= dg <= 10 && rmin < rmax && length(w) >= nn + 2) || _bad(fknots)
	T = [fill(rmin, dg + 1); [_number(Float64, w[k], fknots) for k in 5:nn+2]; fill(rmax, dg + 1)]
	issorted(T) || _bad(fknots)
	ns = nn + dg - 1

	s = _text(fcoef)
	p = something(findfirst('\n', s), 0)
	h = match(r"Nmax =\s*(\d+).*NS =\s*(\d+)", SubString(s, 1, p))				# Header ends in: Nmax = 25  NS = 6
	h === nothing && _bad(fcoef)
	N = _number(Int, h[1], fcoef)
	(N <= 2000 && _number(Int, h[2], fcoef) == ns) || _bad(fcoef)
	A, B = Matrix{Float64}(undef, _ncoef(N), ns), Matrix{Float64}(undef, _ncoef(N), ns)
	for i in eachindex(A)														# (A^m_n)_s = value, then the same for B
		A[i], p = _next_value(s, p, fcoef)
		B[i], p = _next_value(s, p, fcoef)
	end
	return Zone(rmin, rmax, dg, T, N, A, B)
end

# The number after the first = that follows position p, and where it ends
function _next_value(s::String, p::Int, path::String)
	c = codeunits(s);  n = length(c)
	a = something(findnext(==(UInt8('=')), c, p + 1), n) + 1
	while a <= n && c[a] in (0x20, 0x09)  a += 1  end
	b = a
	while b <= n && c[b] > 0x20  b += 1  end
	return _number(Float64, SubString(s, a, prevind(s, b)), path), b - 1
end

function _read_mean(path::String)
	L = split(_text(path), '\n')
	h = match(r":\s*(\d+)", L[1])												# #ndep: 2897
	h === nothing && _bad(path)
	n = _number(Int, h[1], path)
	(n >= 2 && length(L) >= n + 2) || _bad(path)
	r, a, g = (Vector{Float64}(undef, n) for _ in 1:3)
	for i in 1:n																# Depth increases in the file
		w = split(L[i + 2])
		length(w) >= 3 || _bad(path)
		k = n + 1 - i
		r[k] = _radius(_number(Float64, w[1], path))
		a[k], g[k] = _number(Float64, w[2], path), _number(Float64, w[3], path)
	end
	issorted(r; lt=<=) || _bad(path)
	return r, a, g
end

# The file with the crust of a parameter: the plain one, or the archive as downloaded. "" if there is none
function _crust_file(dir::String, prm::String)::String
	for ext in (".bin", ".tar.xz", ".xz")
		f = joinpath(dir, "crust", prm * ext)
		isfile(f) && return f
	end
	return ""
end

function _read_crust(path::String)
	endswith(path, ".xz") || return open(io -> _read_crust(io, filesize(io), path), path)
	# The 7z that comes with Julia unpacks to a pipe, and the blocks go from it to the array they stay in
	p = open(pipeline(`$(Pkg.PlatformEngines.exe7z()) x -so -txz $path`; stderr=devnull))
	try
		n = _tar_member!(p, path)
		B = _read_crust(p, n, path)
		read(p)																			# The padding of the tar
		success(p) || _bad(path)														# 7z checks the sums of the archive
		return B
	catch e
		e isa EOFError ? _bad(path) : rethrow()											# Truncated or not an archive
	finally
		process_running(p) && kill(p)
		close(p)
	end
end

# Stop at the start of the data of the first ordinary file of a tar, and return its size
function _tar_member!(io::IO, path::String)::Int
	while true
		h = read(io, 512)
		(length(h) == 512 && h[258:262] == b"ustar") || _bad(path)
		n = tryparse(Int, strip(String(h[125:136]), [' ', '\0']); base=8)
		(n === nothing || n < 0) && _bad(path)
		h[157] in (0x00, UInt8('0')) && return n
		read(io, 512 * cld(n, 512))														# A folder, or notes about the next one
	end
end

function _read_crust(io::IO, nbytes::Integer, path::String)
	nbytes > 13 || _bad(path)
	order = read(io, UInt8)
	order in (UInt8('<'), UInt8('>')) || _bad(path)
	fix = order == UInt8('<') ? ltoh : ntoh
	np, nt, nr = (Int(fix(read(io, UInt32))) for _ in 1:3)
	(all(in(2:100000), (np, nt, nr)) && nbytes - 13 >= Int128(4) * np * nt * nr) || _bad(path)
	B = read!(io, Array{Float32,3}(undef, nr, nt, np))
	fix(0x00000001) == 0x00000001 || (B .= fix.(B))
	return B
end

# ------------------------------------------------------------------------------------------ evaluation at one place
function _spline(x::Float64, dg::Int, T::Vector{Float64}, i::Int)::Float64
	dg == 0 && return T[i] <= x < T[i+1] ? 1.0 : 0.0
	a, b, v = T[i+dg] - T[i], T[i+dg+1] - T[i+1], 0.0
	a > 0 && (v += (x - T[i]) / a * _spline(x, dg - 1, T, i))
	b > 0 && (v += (T[i+dg+1] - x) / b * _spline(x, dg - 1, T, i + 1))
	return v
end

# Coefficients of the spherical harmonics up to degree N at radius r: the columns are cosines and sines
function _collapse!(C::AbstractMatrix{Float64}, z::Zone, r::Float64, N::Int)
	fill!(C, 0.0)
	r, ns = clamp(r, z.rmin, z.rmax), size(z.A, 2)
	for s in 1:ns
		w = r == z.rmax ? Float64(s == ns) : _spline(r, z.dg, z.T, s)			# The last interval is closed
		w == 0 && continue
		@inbounds @simd for i in 1:_ncoef(N)
			C[i, 1] += w * z.A[i, s]
			C[i, 2] += w * z.B[i, s]
		end
	end
	return C
end

# Trilinear interpolation of the blocks. The missing ones take the mean of the others
function _crust_value(B::Array{Float32,3}, r::Float64, lat::Float64, lon::Float64)::Float64
	nr, nt, np = size(B)
	function node(u, n)
		u = clamp(u, 0.0, n - 1.0)
		i = unsafe_trunc(Int, u)
		return i + 1, min(i + 2, n), u - i
	end
	i0, i1, wi = node((r - MOHO_R) / (TOP_R - MOHO_R) * (nr - 1), nr)
	j0, j1, wj = node((90 - lat) / 180 * (nt - 1), nt)
	k0, k1, wk = node((lon + 180) / 360 * (np - 1), np)
	total, wsum, v, n = 0.0, 0.0, 0.0, 0
	@inbounds for (k, a) in ((k0, 1 - wk), (k1, wk)), (j, b) in ((j0, 1 - wj), (j1, wj)), (i, c) in ((i0, 1 - wi), (i1, wi))
		f = Float64(B[i, j, k])
		f >= NO_VALUE || continue
		w = a * b * c
		total += f;  n += 1
		v += f * w;  wsum += w
	end
	return n == 0 ? NaN : n == 8 ? v : v + total / n * (1 - wsum)
end

function _mean_value(r::Vector{Float64}, v::Vector{Float64}, x::Float64)::Float64
	x <= r[1] && return v[1]
	x >= r[end] && return v[end]
	k = min(searchsortedlast(r, x), length(r) - 1)
	return v[k] + (v[k+1] - v[k]) * (x - r[k]) / (r[k+1] - r[k])
end

function _locate(m::SphModel, r::Float64, use_crust::Bool)::Int
	(r <= TOP_R + 1e-12 && r >= CMB_R - ZONE_GAP) || return K_NONE				# Also catches NaN
	r >= MOHO_R && use_crust && return K_CRUST
	best, dmin = K_NONE, ZONE_GAP
	for (k, z) in enumerate(m.zones)
		z.rmin <= r <= z.rmax && return k
		gap = r < z.rmin ? z.rmin - r : r - z.rmax
		gap < dmin && ((best, dmin) = (k, gap))
	end
	return best
end

# ------------------------------------------------------------------------------------------ evaluation at many places
# Everything that depends only on the depth
struct Layer
	kind::Int							# K_NONE, K_CRUST or the zone
	r::Float64
	N::Int								# Degree of the harmonics, -1 if this is not the mantle
	C::Matrix{Float64}					# Their coefficients
	mean::Float64						# Of the perturbation. NaN: absolute values
end

function _layers(m::SphModel, depths, nmax, pert::Bool)::Vector{Layer}
	_check(m)
	nmax === nothing || nmax >= 0 || throw(ArgumentError("nmax must not be negative"))
	pert && isempty(m.mr) && error("SphGLLTools: the model has no mean model (1D_mean), needed to compute perturbations")
	return map(depths) do depth
		r = _radius(depth)
		k = _locate(m, r, !isempty(m.crust))
		N = k <= 0 ? -1 : nmax === nothing ? m.zones[k].N : min(Int(nmax), m.zones[k].N)
		C = Matrix{Float64}(undef, _ncoef(N), 2)
		k > 0 && _collapse!(C, m.zones[k], r, N)
		Layer(k, r, N, C, pert ? _mean_value(m.mr, m.vgm, r) : NaN)
	end
end

_absolute(v::Float64, mean::Float64) = v
_percent(v::Float64, mean::Float64) = v > 0 && mean > 0 ? 100 * log(v / mean) : NaN

# Orthonormal real Legendre functions with the Condon-Shortley phase: P[place, _n2i(n, m)]
function _legendre!(P::Matrix{Float64}, lat::AbstractVector{Float64}, N::Int)
	x, s, np = sind.(lat), cosd.(lat), length(lat)								# cos and sin of the colatitude
	P[:, 1] .= sqrt(1 / 4pi)
	@inbounds for n in 1:N
		n2, k2 = Float64(n)^2, Float64(n - 1)^2
		for m in 0:n-2
			i, i1, i2 = _n2i(n, m), _n2i(n - 1, m), _n2i(n - 2, m)
			a = sqrt((4n2 - 1) / (n2 - m^2))
			b = a * sqrt((k2 - m^2) / (4k2 - 1))
			@simd for p in 1:np  P[p, i] = a * x[p] * P[p, i1] - b * P[p, i2]  end
		end
		i, i1 = _n2i(n, n), _n2i(n - 1, n - 1)
		a, b = sqrt(2n + 1), -sqrt(n == 1 ? 3.0 : (2n + 1) / 2n)
		@simd for p in 1:np
			P[p, i-1] = a * x[p] * P[p, i1]
			P[p, i]   = b * s[p] * P[p, i1]
		end
	end
	return P
end

# Sum over the degrees: G[place, 2m + 1] multiplies cos(m lon) and G[place, 2m + 2] multiplies sin(m lon)
function _sum_degrees!(G::Matrix{Float64}, P::Matrix{Float64}, C::Matrix{Float64}, N::Int, np::Int)
	fill!(G, 0.0)
	@inbounds for n in 0:N, m in 0:n
		i = _n2i(n, m)
		a, b = C[i, 1], C[i, 2]
		@simd for p in 1:np
			G[p, 2m+1] += a * P[p, i]
			G[p, 2m+2] += b * P[p, i]
		end
	end
	return G
end

# f(places) for blocks of the places 1:n, shared by the threads
function _blocks(f::F, n::Int) where F
	Threads.@threads for b in 1:cld(n, NBLOCK)
		f((b - 1) * NBLOCK + 1 : min(b * NBLOCK, n))
	end
end

_vec(x) = collect(Float64, x)
_name(m::SphModel, pert::Bool) = pert ? "d" * m.prm : m.prm
_wrap(lon::Float64) = -180 <= lon <= 180 ? lon : rem(lon, 360.0, RoundNearest)	# Both ends included
_check_lat(lat) = all(y -> -90 <= y <= 90, lat) || throw(ArgumentError("invalid latitude: they go from -90 to 90"))
_check_lon(lon) = all(isfinite, lon) || throw(ArgumentError("invalid longitude"))

# cos(m lon) and sin(m lon), [2m + 1, longitude] and [2m + 2, longitude]
function _azimuthal(lon::Vector{Float64}, N::Int)
	cs = Matrix{Float64}(undef, 2N + 2, length(lon))
	for j in eachindex(lon), m in 0:N
		cs[2m+2, j], cs[2m+1, j] = sincosd(m * lon[j])
	end
	return cs
end

# z[lat, lon, layer]. Each thread writes in the final array
function _grid!(z::Array{Float64,3}, m::SphModel, L::Vector{Layer}, lon::Vector{Float64}, lat::Vector{Float64}, pert::Bool)
	N, crust, value = maximum(l -> l.N, L), m.crust, pert ? _percent : _absolute
	cs = _azimuthal(lon, N)
	_blocks(length(lat)) do I
		np, i0 = length(I), first(I) - 1
		P, G = Matrix{Float64}(undef, np, _ncoef(N)), Matrix{Float64}(undef, np, 2N + 2)
		N >= 0 && _legendre!(P, @view(lat[I]), N)
		for (d, l) in enumerate(L)
			l.kind > 0 && _sum_degrees!(G, P, l.C, l.N, np)
			@inbounds for j in eachindex(lon)
				if l.kind > 0
					@simd for p in 1:np  z[i0+p, j, d] = 0.0  end
					for k in 1:2:2l.N+1
						a, b = cs[k, j], cs[k+1, j]
						@simd for p in 1:np  z[i0+p, j, d] += a * G[p, k] + b * G[p, k+1]  end
					end
				else
					for i in I  z[i, j, d] = l.kind == K_CRUST ? _crust_value(crust, l.r, lat[i], lon[j]) : NaN  end
				end
				for i in I  z[i, j, d] = value(z[i, j, d], l.mean)  end
			end
		end
	end
	return z
end

# z[layer, place]
function _columns!(z::Matrix{Float64}, m::SphModel, L::Vector{Layer}, lon::Vector{Float64}, lat::Vector{Float64}, pert::Bool)
	N, crust, value = maximum(l -> l.N, L), m.crust, pert ? _percent : _absolute
	_blocks(length(lat)) do I
		np, cs = length(I), _azimuthal(lon[I], N)
		P, G = Matrix{Float64}(undef, np, _ncoef(N)), Matrix{Float64}(undef, np, 2N + 2)
		N >= 0 && _legendre!(P, @view(lat[I]), N)
		for (d, l) in enumerate(L)
			l.kind > 0 && _sum_degrees!(G, P, l.C, l.N, np)
			for (p, i) in enumerate(I)
				v = l.kind == K_CRUST ? _crust_value(crust, l.r, lat[i], lon[i]) : l.kind == K_NONE ? NaN : 0.0
				l.kind > 0 && for k in 1:2l.N+2  v += cs[k, p] * G[p, k]  end
				z[d, i] = value(v, l.mean)
			end
		end
	end
	return z
end

# ------------------------------------------------------------------------------------------ results
"Values in `z[lat, lon, depth]`. `name` is the parameter, starting with a d if it is a perturbation (%)."
struct ModelGrid{N}
	z::Array{Float64,N}
	lon::Vector{Float64}
	lat::Vector{Float64}
	depth::Vector{Float64}
	name::String
end

"A vertical cross section, `z[depth, distance]`. `dist` is in degrees along the great circle."
struct ModelSection
	z::Matrix{Float64}
	dist::Vector{Float64}
	depth::Vector{Float64}
	lon::Vector{Float64}
	lat::Vector{Float64}
	name::String
end

"""
	depthcube(m, depths; inc=1, region=(-180, 180, -90, 90), nmax=nothing, pert=false) -> ModelGrid
	depthcube(m, lon, lat, depths; nmax=nothing, pert=false)

The model in a lon/lat/depth grid.
"""
function depthcube(m::SphModel, lon, lat, depths; nmax=nothing, pert::Bool=false)
	x, y, d = _vec(lon), _vec(lat), _vec(depths)
	(isempty(x) || isempty(y) || isempty(d)) && throw(ArgumentError("invalid grid: it has no nodes"))
	_check_lon(x);  _check_lat(y)
	L = _layers(m, d, nmax, pert)
	z = _grid!(Array{Float64,3}(undef, length(y), length(x), length(d)), m, L, _wrap.(x), y, pert)
	return ModelGrid(z, x, y, d, _name(m, pert))
end

function depthcube(m::SphModel, depths; inc::Real=1, region=(-180, 180, -90, 90), kw...)
	inc > 0 || throw(ArgumentError("inc must be positive"))
	w, e, s, n = region
	return depthcube(m, range(w, e; length=round(Int, (e - w) / inc) + 1), range(s, n; length=round(Int, (n - s) / inc) + 1), depths; kw...)
end

"The model at one depth: `depthcube` with a single layer, `z[lat, lon]`. Same keywords."
function depthslice(m::SphModel, depth::Real; kw...)
	c = depthcube(m, (depth,); kw...)
	return ModelGrid(dropdims(c.z; dims=3), c.lon, c.lat, c.depth, c.name)
end

"Vertical columns under scattered points: a matrix `[depth, point]`."
function columns(m::SphModel, lon, lat, depths; nmax=nothing, pert::Bool=false)
	x, y, d = _vec(lon), _vec(lat), _vec(depths)
	length(x) == length(y) || throw(DimensionMismatch("lon and lat must have the same length"))
	(isempty(x) || isempty(d)) && throw(ArgumentError("invalid columns: no points or no depths"))
	_check_lon(x);  _check_lat(y)
	return _columns!(Matrix{Float64}(undef, length(d), length(x)), m, _layers(m, d, nmax, pert), _wrap.(x), y, pert)
end

"Values at scattered points, each one with its own depth."
function points(m::SphModel, lon, lat, depth; nmax=nothing, pert::Bool=false)
	x, y, d = _vec(lon), _vec(lat), _vec(depth)
	length(x) == length(y) == length(d) || throw(DimensionMismatch("lon, lat and depth must have the same length"))
	return Float64[columns(m, x[i:i], y[i:i], d[i:i]; nmax, pert)[1] for i in eachindex(x)]
end

"The vertical profile at (lon, lat): a vector, one value per depth."
profile(m::SphModel, lon::Real, lat::Real, depths; kw...) = vec(columns(m, (lon,), (lat,), depths; kw...))

"`n` points equally spaced along the great circle between two (lon, lat) points: `(lon, lat, dist)`, dist in degrees."
function greatcircle(p1, p2, n::Integer)
	n >= 2 || throw(ArgumentError("a great circle needs at least 2 points"))
	_check_lon((p1[1], p2[1]));  _check_lat((p1[2], p2[2]))
	unit(p) = (cosd(p[2]) * cosd(p[1]), cosd(p[2]) * sind(p[1]), sind(p[2]))
	cross(u, v) = (u[2] * v[3] - u[3] * v[2], u[3] * v[1] - u[1] * v[3], u[1] * v[2] - u[2] * v[1])
	a, b = unit(p1), unit(p2)
	c = cross(a, b)
	s = hypot(c...)
	s < 1e-12 && throw(ArgumentError("invalid ends: the same or opposite points do not define a great circle"))
	t = cross(c, a) ./ s								# Unit vector along the path at the first point
	dist = collect(range(0, atand(s, sum(a .* b)); length=n))
	q = [a .* cosd(w) .+ t .* sind(w) for w in dist]
	return (; lon=[atand(v[2], v[1]) for v in q], lat=[atand(v[3], hypot(v[1], v[2])) for v in q], dist)
end

"""
	section(m, p1, p2, depths; inc=0.5, nmax=nothing, pert=false) -> ModelSection

Vertical cross section along the great circle from `p1` to `p2`, both (lon, lat), with about `inc` degrees between columns.
"""
function section(m::SphModel, p1, p2, depths; inc::Real=0.5, pert::Bool=false, kw...)
	inc > 0 || throw(ArgumentError("inc must be positive"))
	len = greatcircle(p1, p2, 2).dist[end]
	g = greatcircle(p1, p2, max(2, round(Int, len / inc) + 1))
	return ModelSection(columns(m, g.lon, g.lat, depths; pert, kw...), g.dist, _vec(depths), g.lon, g.lat, _name(m, pert))
end

"The mean model at the given depths: `(arithmetic, geometric)`."
function meanmodel(m::SphModel, depths)
	isempty(_check(m).mr) && error("SphGLLTools: the model has no mean model (1D_mean)")
	r = _radius.(_vec(depths))
	return (; arithmetic=_mean_value.(Ref(m.mr), Ref(m.vam), r), geometric=_mean_value.(Ref(m.mr), Ref(m.vgm), r))
end

"""
	powerspectrum(m, nmax)          # whole mantle, degrees 0:nmax
	powerspectrum(m, nmax, depths)  # matrix [degree + 1, depth]

Power per degree of the mantle expansion.
"""
function powerspectrum(m::SphModel, nmax::Integer)
	nmax >= 0 || throw(ArgumentError("nmax must not be negative"))
	out = zeros(nmax + 1)
	for z in _check(m).zones, i in 1:length(z.T)-1		# Simpson's rule between knots
		z.T[i+1] > z.T[i] || continue
		R = range(z.T[i], z.T[i+1]; length=101)
		for (q, r) in enumerate(R)
			w = q in (1, 101) ? 1 : iseven(q) ? 4 : 2
			_add_power!(out, z, r, w * step(R) / 3 * r^2)
		end
	end
	return out
end

function powerspectrum(m::SphModel, nmax::Integer, depths)
	nmax >= 0 || throw(ArgumentError("nmax must not be negative"))
	r = _radius.(_vec(depths))
	out = zeros(nmax + 1, length(r))
	for (d, o) in enumerate(eachcol(out))
		k = _locate(_check(m), r[d], false)
		k > 0 ? _add_power!(o, m.zones[k], r[d], 1.0) : fill!(o, NaN)
	end
	return out
end

# Add w * power of each degree at radius r
function _add_power!(out::AbstractVector{Float64}, z::Zone, r::Float64, w::Float64)
	N = min(length(out) - 1, z.N)
	C = _collapse!(Matrix{Float64}(undef, _ncoef(N), 2), z, r, N)
	for n in 0:N
		out[n+1] += w * sum(abs2, @view C[_n2i(n, 0):_n2i(n, n), :]) / (2n + 1)
	end
	return out
end
