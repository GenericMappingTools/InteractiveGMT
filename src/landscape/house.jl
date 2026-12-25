# house.jl — a house as a coloured mesh in metres, centred on (0,0), its ground floor at z = 0.
# The long side lies along x and the door is in the y < 0 side. Plain Julia, no GMT and no viewer.

const wall_rgb    = (232, 222, 202)
const base_rgb    = (150, 144, 134)
const roof_rgb    = (168, 84, 60)
const flat_rgb    = (130, 128, 124)
const frame_rgb   = (246, 244, 238)
const glass_rgb   = (70, 98, 122)
const door_rgb    = (104, 66, 40)
const chimney_rgb = (150, 88, 70)

# A box from corner a to corner b (six faces)
function add_box!(m::tri_mesh, a::vec3, b::vec3, rgb::NTuple{3,Int})
	c = shade(rgb, 1.0);  x0, y0, z0 = a;  x1, y1, z1 = b
	add_face!(m, ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)), c)
	add_face!(m, ((x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1)), c)
	add_face!(m, ((x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1)), c)
	add_face!(m, ((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)), c)
	add_face!(m, ((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)), c)
	add_face!(m, ((x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0)), c)
	return
end

# A roof slope: the polygon `p` (its upper face, counter-clockwise from above) and a slab `t` thick under it
function add_slab!(m::tri_mesh, p::NTuple{N,vec3}, t::Float64, rgb::NTuple{3,Int}) where {N}
	low = map(q -> (q[1], q[2], q[3] - t), p)
	add_face!(m, p, shade(rgb, 1.0))
	add_face!(m, reverse(low), shade(rgb, 0.7))
	for i in 1:N
		j = i % N + 1
		add_face!(m, (low[i], low[j], p[j], p[i]), shade(rgb, 0.85))
	end
	return
end

# A window or door of width w and height h, centred at x0 along the wall, its sill at z. `side` = -1 for the
# front wall (y = -W/2), 1 for the back one. It stands proud of the wall, so it never flickers against it.
function add_opening!(m::tri_mesh, x0::Float64, wall::Float64, side::Int, z::Float64, w::Float64, h::Float64,
                      rgb::NTuple{3,Int})
	box(dx, z0, z1, depth, c) = add_box!(m, (x0 - dx, min(wall, wall + side * depth), z0),
	                                        (x0 + dx, max(wall, wall + side * depth), z1), c)
	box(w / 2 + 0.1, z - 0.1, z + h + 0.1, 0.06, frame_rgb)
	box(w / 2, z, z + h, 0.12, rgb)
	return
end

"""
    synth_house(; length = 12, width = 8, floors = 1, roof = "gable", pitch = 30, chimney = true) -> tri_mesh

A house in metres, centred on (0,0) with its ground floor at z = 0. `roof`: "gable", "hip", "shed" (one
slope) or "flat". `pitch`: roof slope in degrees. The door is in the y < 0 side.
"""
function synth_house(; length::Real = 12, width::Real = 8, floors::Integer = 1, roof::String = "gable",
                     pitch::Real = 30, chimney::Bool = true)::tri_mesh
	(3 <= length <= 200 && 3 <= width <= 200) || error("the house's length and width must be between 3 and 200 m")
	(1 <= floors <= 20) || error("the number of floors must be between 1 and 20")
	(5 <= pitch <= 65) || error("the roof pitch must be between 5 and 65 degrees")
	roof in ("gable", "hip", "shed", "flat") || error("unknown roof \"$roof\": use gable, hip, shed or flat")
	l = length / 2.0;  w = width / 2.0;  floor_h = 2.8;  h = floors * floor_h
	over = 0.5;  t = 0.18;  tg = tand(Float64(pitch))
	m = tri_mesh();  c = shade(wall_rgb, 1.0)
	add_box!(m, (-l - 0.08, -w - 0.08, -1.5), (l + 0.08, w + 0.08, 0.15), base_rgb)   # footing, into the ground
	hb = roof == "shed" ? h + 2w * tg : h                                # the back wall of a shed roof is higher
	add_face!(m, ((-l, -w, 0.0), (l, -w, 0.0), (l, -w, h), (-l, -w, h)), c)
	add_face!(m, ((l, w, 0.0), (-l, w, 0.0), (-l, w, hb), (l, w, hb)), c)
	add_face!(m, ((-l, w, 0.0), (-l, -w, 0.0), (-l, -w, h), (-l, w, hb)), c)
	add_face!(m, ((l, -w, 0.0), (l, w, 0.0), (l, w, hb), (l, -w, h)), c)
	top = h;  lo = h - over * tg + t;  xo = l + over;  yo = w + over     # lo: the roof's upper face at the eaves
	if roof == "gable"
		top = h + w * tg
		add_face!(m, ((-l, w, h), (-l, -w, h), (-l, 0.0, top)), c)
		add_face!(m, ((l, -w, h), (l, w, h), (l, 0.0, top)), c)
		zr = top + t
		add_slab!(m, ((-xo, -yo, lo), (xo, -yo, lo), (xo, 0.0, zr), (-xo, 0.0, zr)), t, roof_rgb)
		add_slab!(m, ((xo, yo, lo), (-xo, yo, lo), (-xo, 0.0, zr), (xo, 0.0, zr)), t, roof_rgb)
	elseif roof == "hip"
		s = min(l, w);  top = h + s * tg;  zr = top + t                  # ridge along the longer side
		rx = l - s;  ry = w - s
		a, b, e, f = (-xo, -yo, lo), (xo, -yo, lo), (xo, yo, lo), (-xo, yo, lo)
		if l >= w
			p, q = (-rx, 0.0, zr), (rx, 0.0, zr)
			add_slab!(m, (a, b, q, p), t, roof_rgb);  add_slab!(m, (e, f, p, q), t, roof_rgb)
			add_slab!(m, (b, e, q), t, roof_rgb);     add_slab!(m, (f, a, p), t, roof_rgb)
		else
			p, q = (0.0, -ry, zr), (0.0, ry, zr)
			add_slab!(m, (b, e, q, p), t, roof_rgb);  add_slab!(m, (f, a, p, q), t, roof_rgb)
			add_slab!(m, (a, b, p), t, roof_rgb);     add_slab!(m, (e, f, q), t, roof_rgb)
		end
	elseif roof == "shed"
		top = hb;  hi = hb + over * tg + t
		add_slab!(m, ((-xo, -yo, lo), (xo, -yo, lo), (xo, yo, hi), (-xo, yo, hi)), t, roof_rgb)
	else
		add_box!(m, (-l - 0.15, -w - 0.15, h), (l + 0.15, w + 0.15, h + 0.25), flat_rgb)
	end
	if chimney
		zc = roof == "flat" ? h + 1.4 : top + 0.8
		cx = roof == "hip" ? 0.0 : 0.5l;  cy = roof == "shed" ? 0.6w : 0.25w
		add_box!(m, (cx - 0.35, cy - 0.35, h - 0.5), (cx + 0.35, cy + 0.35, zc), chimney_rgb)
		add_box!(m, (cx - 0.45, cy - 0.45, zc), (cx + 0.45, cy + 0.45, zc + 0.12), base_rgb)
	end
	# door in the middle of the front, windows every ~3 m along both long sides
	add_opening!(m, 0.0, -w, -1, 0.15, 1.0, 2.05, door_rgb)
	add_box!(m, (-0.9, -w - 1.0, -0.6), (0.9, -w - 0.08, 0.12), base_rgb)             # doorstep
	n = max(2, floor(Int, 2l / 3.0));  n = isodd(n) ? n : n + 1;  step = 2l / n
	for fl in 0:floors-1, k in 1:n, side in (-1, 1)
		x = -l + (k - 0.5) * step
		(side == -1 && fl == 0 && abs(x) < 1.3) && continue
		add_opening!(m, x, side * w, side, fl * floor_h + 0.95, min(1.2, 0.55step), 1.25, glass_rgb)
	end
	return m
end
