# forest.jl — where things stand on the ground: the flattest place for the house, the levelled pad under
# it, and trees scattered with a minimum spacing and kept off steep ground, off chosen heights and off
# the house. Works on a plain matrix of heights; no viewer.

# The ground: heights z[iy, ix] (row 1 = south), the place of node (1,1), the node spacing, and how many
# map units a metre is along x and y (1, 1 for a grid in metres; degrees per metre for a lon/lat one).
struct ground{M<:AbstractMatrix}
	z::M
	x0::Float64;  y0::Float64
	dx::Float64;  dy::Float64
	sx::Float64;  sy::Float64
end
size_m(g::ground) = ((size(g.z, 2) - 1) * g.dx / g.sx, (size(g.z, 1) - 1) * g.dy / g.sy)   # (east, north), metres

# Height at (e, n) metres from the south-west node, bilinear
function height_at(g::ground, e::Float64, n::Float64)::Float64
	ny, nx = size(g.z)
	fx = clamp(e * g.sx / g.dx, 0.0, nx - 1.0);  fy = clamp(n * g.sy / g.dy, 0.0, ny - 1.0)
	i = min(floor(Int, fx), nx - 2);  j = min(floor(Int, fy), ny - 2)
	a = fx - i;  b = fy - j
	@inbounds return (1 - b) * ((1 - a) * g.z[j+1, i+1] + a * g.z[j+1, i+2]) + b * ((1 - a) * g.z[j+2, i+1] + a * g.z[j+2, i+2])
end

# A cell is drawn as two flat triangles: how far they can be under the bilinear height, at most (felt on coarse grids)
function fold_at(g::ground, e::Float64, n::Float64)::Float64
	ny, nx = size(g.z)
	i = clamp(floor(Int, e * g.sx / g.dx), 0, nx - 2);  j = clamp(floor(Int, n * g.sy / g.dy), 0, ny - 2)
	t = abs(g.z[j+1, i+1] + g.z[j+2, i+2] - g.z[j+1, i+2] - g.z[j+2, i+1]) / 4
	return isfinite(t) ? Float64(t) : 0.0
end

# Slope in degrees at (e, n), over a couple of metres or one node, whichever is larger
function slope_at(g::ground, e::Float64, n::Float64)::Float64
	d = max(1.0, g.dx / g.sx, g.dy / g.sy)
	gx = (height_at(g, e + d, n) - height_at(g, e - d, n)) / 2d
	gy = (height_at(g, e, n + d) - height_at(g, e, n - d)) / 2d
	return atand(hypot(gx, gy))
end

# The flattest place for a pad of radius `rad`, looked for in the middle 60 % of the ground, off the `trees` that are
# already somewhere if there is such a place
function flattest_place(g::ground, rad::Float64, trees::Vector{NTuple{2,Float64}} = NTuple{2,Float64}[])::NTuple{2,Float64}
	w, h = size_m(g);  best = (0.5w, 0.5h);  low = Inf
	for a in 0.2:0.02:0.8, b in 0.2:0.02:0.8
		e = a * w;  n = b * h;  lo = Inf;  hi = -Inf
		any(t -> hypot(t[1] - e, t[2] - n) < rad + 1, trees) && continue
		for k in 0:7, q in (0.5, 1.0)
			s, c = sincospi(k / 4)
			z = height_at(g, e + q * rad * c, n + q * rad * s)
			lo = min(lo, z);  hi = max(hi, z)
		end
		if hi - lo < low
			low = hi - lo;  best = (e, n)
		end
	end
	return best
end

# Level the ground to its mean height within `rad` of (e, n), blending back to the relief over the next `fade` metres.
# Writes into z and returns the level.
function level_pad!(g::ground, e::Float64, n::Float64, rad::Float64, fade::Float64)::Float64
	ny, nx = size(g.z);  z = g.z
	dist(ix, iy) = hypot((ix - 1) * g.dx / g.sx - e, (iy - 1) * g.dy / g.sy - n)
	ex = (rad + fade) * g.sx / g.dx;  ey = (rad + fade) * g.sy / g.dy
	ci = e * g.sx / g.dx + 1;  cj = n * g.sy / g.dy + 1
	is = max(1, floor(Int, ci - ex)):min(nx, ceil(Int, ci + ex));  js = max(1, floor(Int, cj - ey)):min(ny, ceil(Int, cj + ey))
	s = 0.0;  k = 0
	for ix in is, iy in js
		(dist(ix, iy) <= rad && isfinite(z[iy, ix])) && (s += z[iy, ix]; k += 1)
	end
	lev = k > 0 ? s / k : height_at(g, e, n)
	for ix in is, iy in js
		t = clamp((dist(ix, iy) - rad) / fade, 0.0, 1.0)
		t < 1 && (t = t * t * (3 - 2t); z[iy, ix] = lev + t * (z[iy, ix] - lev))
	end
	return lev
end

"""
    scatter_trees(g; per_ha, spacing, max_slope, zband, clump, avoid, seed) -> Vector of (e, n)

Tree places in metres from the ground's south-west corner: `per_ha` trees per hectare of suitable ground, never
closer than `spacing` m, on slopes under `max_slope` degrees and within the `zband` = (lo, hi) fractions of
the height range. `clump` (0..1) gathers them in groves. `avoid` = (e, n, radius) is kept clear.
"""
function scatter_trees(g::ground; per_ha::Float64, spacing::Float64, max_slope::Float64, zband::NTuple{2,Float64},
                       clump::Float64, avoid::NTuple{3,Float64}, seed::Int)::Vector{NTuple{2,Float64}}
	w, h = size_m(g);  r = rng_state(seed + 7919)
	lo, hi = extrema(v for v in g.z if isfinite(v))
	z0 = lo + zband[1] * (hi - lo);  z1 = lo + zband[2] * (hi - lo)
	edge = min(2.0, 0.05w, 0.05h);  grove = max(25.0, 0.12 * min(w, h));  ns = UInt64(abs(seed)) + 0x51ED27
	function suits(e, n)
		hypot(e - avoid[1], n - avoid[2]) < avoid[3] && return false
		z = height_at(g, e, n)
		(isfinite(z) && z0 <= z <= z1 && slope_at(g, e, n) <= max_slope) || return false
		clump <= 0 && return true
		return 0.5 + 0.8 * ig._st_noise(e / grove, n / grove, ns) > 0.75clump
	end
	place() = (edge + rnd(r) * (w - 2edge), edge + rnd(r) * (h - 2edge))
	good = count(_ -> suits(place()...), 1:4000) / 4000
	want = round(Int, per_ha * w * h / 1e4 * good)
	want <= max_trees || error("$want trees is too many (the limit is $max_trees): lower the density")
	out = NTuple{2,Float64}[]
	cell = max(spacing, 0.05) / sqrt(2)                   # at most one tree per cell
	taken = Dict{Tuple{Int,Int},NTuple{2,Float64}}()
	for _ in 1:40want
		length(out) >= want && break
		e, n = place()
		suits(e, n) || continue
		i = floor(Int, e / cell);  j = floor(Int, n / cell)
		free = true
		for a in -2:2, b in -2:2
			q = get(taken, (i + a, j + b), nothing)
			(q !== nothing && hypot(q[1] - e, q[2] - n) < spacing) && (free = false; break)
		end
		free || continue
		taken[(i, j)] = (e, n);  push!(out, (e, n))
	end
	return out
end

const max_trees = 30_000
const max_faces = 1_500_000        # the whole forest: the level of detail is chosen to stay under it

"""
    plant_forest(g, places, mix; kind, tall, detail, height, seed) -> tri_mesh

The trees at `places`, all in one mesh, in the ground's own coordinates. `mix` (species name => share) says what grows
there, except where `kind[i]` names the species of tree i; `tall[i]`, when not NaN, is its height in metres.
Three different trees of each species are grown and reused, each time turned and sized differently.
`detail` = 0 picks the finest level the number of trees allows. `height` multiplies every height not given.
"""
function plant_forest(g::ground, places::Vector{NTuple{2,Float64}}, mix::Vector{Pair{String,Float64}}; kind::Vector{String} = String[],
                      tall::Vector{Float64} = Float64[], detail::Int = 0, height::Float64 = 1.0, seed::Int = 1)::tri_mesh
	m = tri_mesh();  r = rng_state(seed + 104729);  nvar = 3
	total = sum(last, mix; init = 0.0)
	names = unique(vcat(first.(mix), filter(!isempty, kind)))
	named(i) = isempty(kind) ? "" : kind[i]
	what = zeros(Int, length(places));  turn = zeros(length(places), 4)
	for i in eachindex(places)
		pick = rnd(r) * total;  k = 1
		while k < length(mix) && pick >= mix[k][2]
			pick -= mix[k][2];  k += 1
		end
		isempty(named(i)) || (k = findfirst(==(named(i)), names))
		what[i] = k
		for q in 1:4;  turn[i, q] = rnd(r);  end
	end
	grown = Vector{tri_mesh}[]
	for d in (detail == 0 ? (3, 2, 1, 0) : (detail,))
		grown = [[synth_tree(name; height = height * species[name].height, seed = 1000seed + 10k + v, detail = d) for v in 1:nvar]
		         for (k, name) in enumerate(names)]
		faces = sum(sum(n_faces, grown[k]) / nvar for k in what)
		(faces <= max_faces || d == 0) && break             # at the lightest level max_trees trees are ~3 million
		detail > 0 && error("$(length(places)) trees at this detail are $(round(faces / 1e6, digits = 1)) million faces: choose a lower detail, Auto, or fewer trees")
	end
	for (i, (e, n)) in enumerate(places)
		k = what[i];  src = grown[k][1 + floor(Int, nvar * turn[i, 1])]
		size_ = (isempty(tall) || isnan(tall[i])) ? 0.75 + 0.5turn[i, 3] : tall[i] / (height * species[names[k]].height)
		z = height_at(g, e, n) - 0.1 - fold_at(g, e, n)    # the foot a little into the ground
		append_mesh!(m, src, g.x0 + e * g.sx, g.y0 + n * g.sy, z, 360 * turn[i, 2], size_, g.sx, g.sy, 0.88 + 0.24turn[i, 4])
	end
	return m
end
