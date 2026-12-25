# tree.jl — a 3-D tree from a table of numbers, after
#
#   Weber, J. & Penn, J. (1995). Creation and rendering of realistic trees. SIGGRAPH '95, 119-128.
#
# A tree is a trunk that carries branches that carry twigs that carry leaves; each level has its own
# length, angle, curvature and taper, and the crown's outline is a "shape" that scales the first-level
# branches with height. A species is ONE `tree_species` below. The numbers are iGMT's own.
#
# Plain Julia, no GMT and no viewer: this file (with mesh.jl) runs on its own.

Base.@kwdef struct tree_species
	label::String
	height::Float64                                      # m
	shape::Int                       = 1                 # crown outline (shape_ratio)
	base_size::Float64               = 0.25              # bare fraction of the trunk
	ratio::Float64                   = 0.018             # trunk radius / height
	ratio_power::Float64             = 1.3               # how fast radius drops with branch length
	flare::Float64                   = 0.5               # widening at the foot of the trunk
	levels::Int                      = 3                 # 2: trunk + branches, 3: + twigs
	# one value per level: trunk, branch, twig
	branches::NTuple{3,Int}          = (0, 30, 12)       # how many a parent carries
	len::NTuple{3,Float64}           = (1.0, 0.4, 0.4)   # fraction of the parent's length
	len_v::NTuple{3,Float64}         = (0.0, 0.05, 0.05)
	down::NTuple{3,Float64}          = (0.0, 55.0, 45.0) # angle away from the parent, degrees
	down_v::NTuple{3,Float64}        = (0.0, -20.0, 10.0) # < 0: opens from the top down
	rot::NTuple{3,Float64}           = (0.0, 140.0, 140.0) # turn from one child to the next
	rot_v::NTuple{3,Float64}         = (0.0, 15.0, 20.0)
	curve::NTuple{3,Float64}         = (0.0, -20.0, 0.0) # bend along the stem (> 0 away from the parent)
	curve_v::NTuple{3,Float64}       = (20.0, 50.0, 60.0)
	res::NTuple{3,Int}               = (7, 5, 2)         # segments per stem
	taper::NTuple{3,Float64}         = (0.95, 0.95, 0.95)
	seg_splits::NTuple{3,Float64}    = (0.0, 0.0, 0.0)   # forks per segment
	split_angle::NTuple{3,Float64}   = (25.0, 25.0, 0.0)
	base_splits::Int                 = 0                 # forks at the end of the first segment
	attraction::Float64              = 0.3               # branches turn up (> 0) or droop (< 0)
	leaves::Int                      = 7                 # per stem of the last level
	leaf_len::Float64                = 0.5               # m; a "leaf" is a tuft of real leaves
	leaf_width::Float64              = 0.35
	leaf_flat::Bool                  = false             # two flat rows (palm frond, fir spray)
	leaf_down::Float64               = 50.0
	bark::NTuple{3,Int}              = (96, 74, 54)
	leaf::NTuple{3,Int}              = (74, 116, 44)
	leaf_var::Float64                = 0.18              # brightness spread from leaf to leaf
end

const species = Dict{String,tree_species}(
	"oak"      => tree_species(label = "Oak", height = 14.0, shape = 1, base_size = 0.2, ratio = 0.026,
	                           branches = (0, 32, 13), len = (1.0, 0.55, 0.42), down = (0.0, 62.0, 45.0),
	                           curve_v = (30.0, 70.0, 70.0), base_splits = 1, seg_splits = (0.12, 0.05, 0.0),
	                           split_angle = (28.0, 25.0, 0.0), leaves = 8, leaf_len = 0.75, leaf_width = 0.55),
	"birch"    => tree_species(label = "Birch", height = 15.0, shape = 4, base_size = 0.22, ratio = 0.012,
	                           branches = (0, 34, 12), len = (1.0, 0.32, 0.4), down = (0.0, 48.0, 40.0),
	                           curve = (0.0, 25.0, 30.0), attraction = -0.4, leaves = 8, leaf_len = 0.5,
	                           leaf_width = 0.32, bark = (216, 212, 200), leaf = (120, 158, 62)),
	"poplar"   => tree_species(label = "Poplar", height = 20.0, shape = 7, base_size = 0.08, ratio = 0.013,
	                           branches = (0, 60, 8), len = (1.0, 0.2, 0.35), down = (0.0, 26.0, 28.0),
	                           down_v = (0.0, -6.0, 8.0), curve = (0.0, -20.0, 0.0), attraction = 0.3,
	                           curve_v = (8.0, 25.0, 30.0), leaves = 7, leaf_len = 0.6, leaf_width = 0.42,
	                           bark = (120, 112, 94), leaf = (98, 142, 56)),
	"fir"      => tree_species(label = "Fir", height = 18.0, shape = 0, base_size = 0.08, ratio = 0.014,
	                           branches = (0, 78, 9), len = (1.0, 0.3, 0.32), down = (0.0, 78.0, 55.0),
	                           down_v = (0.0, -22.0, 8.0), rot = (0.0, 140.0, 180.0), rot_v = (0.0, 12.0, 12.0),
	                           curve = (0.0, -14.0, 0.0), curve_v = (2.0, 10.0, 10.0), res = (8, 4, 1),
	                           attraction = 0.0, leaves = 6, leaf_len = 0.62, leaf_width = 0.32, leaf_flat = true,
	                           leaf_down = 40.0, bark = (88, 66, 50), leaf = (40, 82, 48)),
	"pine"     => tree_species(label = "Stone pine", height = 13.0, shape = 2, base_size = 0.72, ratio = 0.022,
	                           branches = (0, 30, 14), len = (1.0, 0.46, 0.42), down = (0.0, 64.0, 48.0),
	                           down_v = (0.0, 9.0, 10.0), curve = (0.0, -8.0, -10.0), attraction = 0.12,
	                           curve_v = (14.0, 25.0, 40.0), leaves = 7, leaf_len = 0.7, leaf_width = 0.42,
	                           bark = (134, 92, 64), leaf = (62, 104, 50)),
	"cypress"  => tree_species(label = "Cypress", height = 14.0, shape = 5, base_size = 0.03, ratio = 0.014,
	                           branches = (0, 90, 6), len = (1.0, 0.125, 0.4), down = (0.0, 36.0, 28.0),
	                           down_v = (0.0, 6.0, 8.0), curve = (0.0, -20.0, 0.0), curve_v = (3.0, 15.0, 20.0),
	                           res = (7, 2, 1), attraction = 0.2, leaves = 7, leaf_len = 0.5, leaf_width = 0.3,
	                           bark = (100, 78, 60), leaf = (36, 70, 40)),
	"palm"     => tree_species(label = "Palm", height = 11.0, shape = 3, base_size = 0.965, ratio = 0.019,
	                           ratio_power = 2.2, flare = 0.4, levels = 2, branches = (0, 30, 0),
	                           len = (1.0, 0.32, 0.0), len_v = (0.0, 0.03, 0.0), down = (0.0, 62.0, 0.0),
	                           down_v = (0.0, 48.0, 0.0), curve = (8.0, 75.0, 0.0), curve_v = (14.0, 15.0, 0.0),
	                           res = (9, 7, 1), taper = (0.25, 0.95, 0.95), attraction = 0.0, leaves = 56,
	                           leaf_len = 0.8, leaf_width = 0.13, leaf_flat = true, leaf_down = 55.0,
	                           bark = (128, 106, 80), leaf = (88, 132, 52)),
	"bush"     => tree_species(label = "Bush", height = 2.2, shape = 2, base_size = 0.05, ratio = 0.018,
	                           branches = (0, 26, 8), len = (1.0, 0.65, 0.45), down = (0.0, 55.0, 45.0),
	                           curve_v = (30.0, 60.0, 60.0), base_splits = 2, split_angle = (35.0, 25.0, 0.0),
	                           res = (4, 3, 1), leaves = 6, leaf_len = 0.26, leaf_width = 0.18,
	                           leaf = (92, 124, 58)))

# The crown outline: how long a first-level branch is, by its place between the tip (0) and the
# lowest branch (1) of the crown.
function shape_ratio(shape::Int, r::Float64)::Float64
	shape == 0 && return 0.2 + 0.8r                          # conical
	shape == 1 && return 0.2 + 0.8sin(pi * r)                # spherical
	shape == 2 && return 0.2 + 0.8sin(0.5pi * r)             # hemispherical
	shape == 3 && return 1.0                                 # cylindrical
	shape == 4 && return 0.5 + 0.5r                          # tapered cylinder
	shape == 5 && return r <= 0.7 ? r / 0.7 : (1 - r) / 0.3  # flame
	shape == 6 && return 1.0 - 0.8r                          # inverse cone
	return 0.5 + 0.5 * (r <= 0.7 ? r / 0.7 : (1 - r) / 0.3)  # tending to a flame
end

# What one tree is grown with: the species' own numbers thinned to a level of detail.
struct tree_build
	m::tri_mesh
	r::rng_state
	sp::tree_species
	last::Int                 # the level that carries the leaves
	nb::NTuple{3,Float64}     # children per parent, after thinning
	nleaf::Float64
	leaf_scale::Float64       # fewer leaves are drawn larger, so the crown keeps its area
	sides::NTuple{3,Int}      # sides of a stem's tube
	height::Float64
end

# detail 3 = everything, 2 = middle, 1 = coarse, 0 = trunk and a few large leaves (a forest of many thousands)
function tree_build(m::tri_mesh, r::rng_state, sp::tree_species, height::Float64, detail::Int)::tree_build
	b1, b2, lv = Float64(sp.branches[2]), Float64(sp.branches[3]), Float64(sp.leaves)
	full = (sp.levels == 3 ? b1 * b2 : b1) * lv
	if detail == 0                                        # no branch is drawn (tubes of 0 sides)
		b1 = 14.0;  lv = 5.0
		return tree_build(m, r, sp, 1, (0.0, b1, 0.0), lv, min(sqrt(full / (b1 * lv)), 4.5), (3, 0, 0), height)
	end
	if sp.levels == 2
		detail == 2 && (lv *= 0.5)
		detail == 1 && (lv = 10.0; b1 *= 0.6)
		s = min(full / (b1 * lv), 5.0)                     # a frond's leaflets only get wider: see leaf!
		return tree_build(m, r, sp, 1, (0.0, b1, 0.0), lv, s, detail == 3 ? (8, 4, 3) : (5, 3, 3), height)
	end
	if detail == 1
		b1 *= 0.65;  lv = 9.0
		return tree_build(m, r, sp, 1, (0.0, b1, 0.0), lv, min(sqrt(full / (b1 * lv)), 3.2), (4, 3, 3), height)
	end
	detail == 2 && (b1 *= 0.8;  b2 *= 0.5;  lv *= 0.6)
	s = min(sqrt(full / (b1 * b2 * lv)), 2.2)
	return tree_build(m, r, sp, 2, (0.0, b1, b2), lv, s, detail == 3 ? (8, 5, 3) : (6, 3, 3), height)
end

"""
    synth_tree(name = "oak"; height = 0, seed = 1, detail = 3) -> tri_mesh

One tree standing on (0,0,0), in metres, z up. `name`: "oak", "birch", "poplar", "fir", "pine" (stone pine),
"cypress", "palm" or "bush". `height` = 0 takes the species' own. The same `seed` gives the same tree.
`detail`: from 3 (close view) down to 0 (for many thousands of them).
"""
function synth_tree(name::String = "oak"; height::Real = 0, seed::Integer = 1, detail::Integer = 3)::tri_mesh
	sp = get(species, lowercase(name), nothing)
	sp === nothing && error("unknown tree \"$name\": use one of $(join(sort(collect(keys(species))), ", "))")
	(0 <= detail <= 3) || error("detail must be between 0 and 3")
	h = height > 0 ? Float64(height) : sp.height
	m = tri_mesh()
	b = tree_build(m, rng_state(seed), sp, h, Int(detail))
	len = h * sp.len[1]
	grow!(b, 0, (0.0, 0.0, 0.0), (0.0, 0.0, 1.0), (1.0, 0.0, 0.0), len, len * sp.ratio, 0.0, 1, 1.0)
	return m
end

# One stem from segment k0 to its end. `h` its heading, `u` a unit vector across it. `parent` = the parent's
# length (0 for the trunk). `dens` thins the children of a fork, so a forked tree is not twice as leafy.
function grow!(b::tree_build, lev::Int, pos::vec3, h::vec3, u::vec3, len::Float64, rad::Float64, parent::Float64,
               k0::Int, dens::Float64)
	sp = b.sp;  r = b.r;  i = lev + 1
	res = lev == b.last && lev > 0 && b.sides[2] == 3 ? max(1, sp.res[i] ÷ 2) : sp.res[i]
	seg = len / res
	base = lev == 0 ? sp.base_size : 0.05
	nchild = lev < b.last ? b.nb[i + 1] * dens : b.nleaf * dens
	if lev > 0 && lev < b.last                             # a short branch carries fewer twigs
		nchild *= 0.3 + 0.7 * clamp(len / (parent * sp.len[i]), 0.0, 1.0)
	end
	turn = 360 * rnd(r);  done = 0;  fork_err = 0.0
	ns = b.sides[i]
	ring = tube_ring!(b.m, pos, h, u, stem_radius(sp, lev, rad, (k0 - 1) / res), ns, bark_color(b))
	for k in k0:res
		if k > 1
			u = unit(rotate(u, h, 0.0))
			h = rotate(h, u, sp.curve[i] / res + rndv(r, sp.curve_v[i]) / res)
			v = cross3(h, u)
			a = rndv(r, sp.curve_v[i]) / res
			h = unit(rotate(h, v, a));  u = unit(cross3(v, h))
		end
		if lev > 0 && sp.attraction != 0                   # towards the light, or drooping
			ax = cross3(h, (0.0, 0.0, 1.0));  n = norm3(ax)
			if n > 1e-3
				a = sp.attraction * acosd(clamp(h[3], -1.0, 1.0)) / res
				ax = scale3(ax, 1 / n)
				h = unit(rotate(h, ax, a));  u = unit(rotate(u, ax, a))
			end
		end
		p1 = add3(pos, scale3(h, seg))
		next = tube_ring!(b.m, p1, h, u, stem_radius(sp, lev, rad, k / res), ns, bark_color(b))
		join_rings!(b.m, ring, next, ns)
		# the children whose place falls on this segment (a fork's clone starts further up)
		while done < nchild
			f = base + (1 - base) * (done + 0.5) / nchild
			f > k / res && break
			done += 1
			f < (k - 1) / res && continue
			at = add3(pos, scale3(h, (f * res - (k - 1)) * seg))
			lev == b.last ? (turn = leaf!(b, at, h, u, turn, f)) :
			                (turn = child!(b, lev, at, h, u, turn, f, len, stem_radius(sp, lev, rad, f)))
		end
		# forks: clones that carry on with the rest of this stem
		if k < res
			nf = (lev == 0 && k == 1) ? sp.base_splits : 0
			if nf == 0 && sp.seg_splits[i] > 0
				fork_err += sp.seg_splits[i] + rndv(r, sp.seg_splits[i])
				nf = floor(Int, fork_err);  fork_err -= nf
			end
			if nf > 0
				dens /= (nf + 1) * 0.75;  rad *= 0.85
				a0 = 360 * rnd(r);  h0 = h
				for c in 1:nf
					ax = rotate(u, h0, a0 + 360c / (nf + 1))
					hc = unit(rotate(h0, ax, sp.split_angle[i] * (0.8 + 0.4rnd(r))))
					grow!(b, lev, p1, hc, across(hc), len, rad, parent, k + 1, dens)
				end
				ax = rotate(u, h0, a0)
				h = unit(rotate(h0, ax, sp.split_angle[i] * (0.8 + 0.4rnd(r))));  u = across(h)
				nchild *= 1 / ((nf + 1) * 0.75);  done = count_below(nchild, base, k / res)
			end
		end
		pos = p1;  ring = next
	end
	return
end

# How many of `n` children evenly spread over [base, 1] stand below `f`.
count_below(n::Float64, base::Float64, f::Float64)::Int = f <= base ? 0 : max(0, floor(Int, (f - base) / (1 - base) * n + 0.5))

function stem_radius(sp::tree_species, lev::Int, rad::Float64, z::Float64)::Float64
	q = rad * (1 - sp.taper[lev + 1] * z)
	lev == 0 && (q *= 1 + sp.flare * (100.0^max(0.0, 1 - 8z) - 1) / 100)
	return max(q, 0.004)
end

bark_color(b::tree_build) = shade(b.sp.bark, 1 + rndv(b.r, 0.08))

# A branch or twig at the place `f` (0..1) along its parent. Returns the turn for the next one.
function child!(b::tree_build, lev::Int, at::vec3, h::vec3, u::vec3, turn::Float64, f::Float64, plen::Float64, prad::Float64)
	sp = b.sp;  r = b.r;  j = lev + 2                      # j: the child's place in the per-level tuples
	turn += sp.rot[j] + rndv(r, sp.rot_v[j])
	down = sp.down[j];  dv = sp.down_v[j]
	below_tip = lev == 0 ? (1 - f) / (1 - sp.base_size) : 1 - f
	down += dv >= 0 ? rndv(r, dv) : dv * (1 - 2 * shape_ratio(0, below_tip))
	ax = unit(rotate(u, h, turn))
	hc = unit(rotate(h, ax, down))
	lmax = sp.len[j] + rndv(r, sp.len_v[j])
	len = lev == 0 ? plen * lmax * shape_ratio(sp.shape, below_tip) : lmax * (plen - 0.6 * f * plen)
	len < 0.05 && return turn
	full = b.height * sp.ratio * (lev == 0 ? 1.0 : 0.5)
	rad = min(prad * 0.9, full * (len / plen)^sp.ratio_power)
	grow!(b, lev + 1, at, hc, ax, len, rad, plen, 1, 1.0)
	return turn
end

# One leaf (a kite of four corners) on the stem heading `h`.
function leaf!(b::tree_build, at::vec3, h::vec3, u::vec3, turn::Float64, f::Float64)
	sp = b.sp;  r = b.r
	turn += sp.leaf_flat ? 180.0 : 140 + rndv(r, 30.0)
	ax = sp.leaf_flat ? side_axis(h, iseven(floor(Int, turn / 180)) ? 1.0 : -1.0) : unit(rotate(u, h, turn))
	d = unit(rotate(h, ax, sp.leaf_down + rndv(r, 12.0)))
	# the blade looks up and outwards, with some disorder
	n = (rndv(r, 0.7), rndv(r, 0.7), 0.8 + rndv(r, 0.5))
	w = cross3(d, n);  q = norm3(w)
	w = q > 1e-3 ? scale3(w, 1 / q) : across(d)
	k = b.height / sp.height
	palm = sp.levels == 2
	ll = sp.leaf_len * k * (0.85 + 0.3rnd(r)) * (palm ? 0.35 + 0.65sin(pi * clamp(0.12 + 0.88f, 0.0, 1.0)) : b.leaf_scale)
	lw = sp.leaf_width * k * b.leaf_scale * 0.5
	c = shade(sp.leaf, 1 + rndv(r, sp.leaf_var))
	mid = add3(at, scale3(d, 0.45ll))
	add_face!(b.m, (at, add3(mid, scale3(w, lw)), add3(at, scale3(d, ll)), add3(mid, scale3(w, -lw))), c)
	return turn
end

# The axis that lays a leaf to the left (s = 1) or right (-1) of a frond, in the plane through the frond
# and the horizontal.
function side_axis(h::vec3, s::Float64)::vec3
	w = cross3(h, (0.0, 0.0, 1.0))
	norm3(w) < 1e-3 && (w = across(h))
	return scale3(unit(cross3(h, unit(w))), s)
end
