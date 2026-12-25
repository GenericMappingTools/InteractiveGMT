# mesh.jl — what the tree and house generators build: a coloured polygon mesh in metres, z up, and the
# few vector and random-number helpers they share. Plain Julia, no GMT and no viewer.

const vec3 = NTuple{3,Float64}

add3(a::vec3, b::vec3)::vec3 = (a[1] + b[1], a[2] + b[2], a[3] + b[3])
scale3(a::vec3, k::Float64)::vec3 = (a[1] * k, a[2] * k, a[3] * k)
dot3(a::vec3, b::vec3)::Float64 = a[1] * b[1] + a[2] * b[2] + a[3] * b[3]
cross3(a::vec3, b::vec3)::vec3 = (a[2] * b[3] - a[3] * b[2], a[3] * b[1] - a[1] * b[3], a[1] * b[2] - a[2] * b[1])
norm3(a::vec3)::Float64 = sqrt(dot3(a, a))
unit(a::vec3)::vec3 = scale3(a, 1 / max(norm3(a), 1e-300))
# some unit vector at right angles to `h`
across(h::vec3)::vec3 = unit(cross3(h, abs(h[3]) < 0.9 ? (0.0, 0.0, 1.0) : (1.0, 0.0, 0.0)))
# `a` turned by `deg` degrees about the unit vector `k` (Rodrigues)
function rotate(a::vec3, k::vec3, deg::Float64)::vec3
	s, c = sincosd(deg)
	return add3(add3(scale3(a, c), scale3(cross3(k, a), s)), scale3(k, dot3(k, a) * (1 - c)))
end

# Random numbers of our own (splitmix64), so a seed gives the same landscape on every machine and with
# every Julia version.
mutable struct rng_state
	s::UInt64
end
rng_state(seed::Integer) = rng_state(UInt64(abs(seed)) * 0x9E3779B97F4A7C15 + 0x2545F4914F6CDD1D)
function rnd(r::rng_state)::Float64                      # in [0, 1)
	r.s += 0x9E3779B97F4A7C15
	z = r.s
	z = (z ⊻ (z >> 30)) * 0xbf58476d1ce4e5b9
	z = (z ⊻ (z >> 27)) * 0x94d049bb133111eb
	return ((z ⊻ (z >> 31)) >> 11) * 2.0^-53
end
rndv(r::rng_state, v::Float64)::Float64 = v * (2rnd(r) - 1)   # in [-v, v)

# Vertices x,y,z,x,y,z...; corners of each face; 0-based vertex numbers of the faces; r,g,b per vertex.
# The very arrays the viewer's mesh door takes.
struct tri_mesh
	xyz::Vector{Float64}
	sides::Vector{Cint}
	indices::Vector{Cint}
	rgb::Vector{UInt8}
end
tri_mesh() = tri_mesh(Float64[], Cint[], Cint[], UInt8[])
n_vertices(m::tri_mesh)::Int = length(m.xyz) ÷ 3
n_faces(m::tri_mesh)::Int = length(m.sides)

const rgb8 = NTuple{3,UInt8}
shade(c::NTuple{3,Int}, f::Float64)::rgb8 = map(v -> round(UInt8, clamp(v * f, 0.0, 255.0)), c)

function add_vertex!(m::tri_mesh, p::vec3, c::rgb8)::Cint
	push!(m.xyz, p[1], p[2], p[3]);  push!(m.rgb, c[1], c[2], c[3])
	return Cint(n_vertices(m) - 1)
end

# A face with corners of its own (flat colour, sharp edges)
function add_face!(m::tri_mesh, p::NTuple{N,vec3}, c::rgb8) where {N}
	for q in p
		push!(m.indices, add_vertex!(m, q, c))
	end
	push!(m.sides, Cint(N))
	return
end

# A ring of `ns` vertices of radius `rad` round `p`, across the heading `h`. Returns its first vertex.
function tube_ring!(m::tri_mesh, p::vec3, h::vec3, u::vec3, rad::Float64, ns::Int, c::rgb8)::Cint
	v = cross3(h, u);  first = Cint(n_vertices(m))
	for k in 0:ns-1
		s, q = sincospi(2k / ns)
		add_vertex!(m, add3(p, add3(scale3(u, rad * q), scale3(v, rad * s))), c)
	end
	return first
end

function join_rings!(m::tri_mesh, a::Cint, b::Cint, ns::Int)
	for k in 0:ns-1
		n = (k + 1) % ns
		push!(m.indices, a + k, a + n, b + n, b + k);  push!(m.sides, Cint(4))
	end
	return
end

# `src` turned by `deg` about z, scaled by `k`, its x,y in metres multiplied by (sx, sy) (map units per metre)
# and moved to (x, y, z), appended to `m`.
function append_mesh!(m::tri_mesh, src::tri_mesh, x::Float64, y::Float64, z::Float64, deg::Float64, k::Float64,
                      sx::Float64, sy::Float64, tint::Float64 = 1.0)
	s, c = sincosd(deg);  v0 = Cint(n_vertices(m))
	a, b, q = length(m.xyz), length(m.indices), length(m.rgb)
	resize!(m.xyz, a + length(src.xyz));  resize!(m.indices, b + length(src.indices));  resize!(m.rgb, q + length(src.rgb))
	@inbounds for i in 1:n_vertices(src)
		px = src.xyz[3i-2] * k;  py = src.xyz[3i-1] * k
		m.xyz[a+3i-2] = x + (px * c - py * s) * sx
		m.xyz[a+3i-1] = y + (px * s + py * c) * sy
		m.xyz[a+3i]   = z + src.xyz[3i] * k
	end
	append!(m.sides, src.sides)
	lut = UInt8[round(UInt8, clamp(v * tint, 0.0, 255.0)) for v in 0:255]
	@inbounds for i in eachindex(src.indices)
		m.indices[b+i] = src.indices[i] + v0
	end
	@inbounds for i in eachindex(src.rgb)
		m.rgb[q+i] = lut[src.rgb[i]+1]
	end
	return m
end

# (xmin, xmax, ymin, ymax, zmin, zmax)
function mesh_bbox(m::tri_mesh)::NTuple{6,Float64}
	isempty(m.xyz) && return (0.0, 1.0, 0.0, 1.0, 0.0, 1.0)
	x = extrema(@view m.xyz[1:3:end]);  y = extrema(@view m.xyz[2:3:end]);  z = extrema(@view m.xyz[3:3:end])
	return (x[1], x[2], y[1], y[2], z[1], z[2])
end
