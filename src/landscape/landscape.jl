# landscape.jl — Grid Tools > "Synthetic landscape": a terrain with a house and a forest on it.
#
# SELF-CONTAINED: everything of this tool is in src/landscape/, deps/src/landscape/ and
# deps/ui/landscape.ui. TO UNPLUG IT delete (or rename) this folder and the .ui: the include in
# InteractiveGMT.jl is guarded by isfile, the menu hides itself when the .ui is not there, and a later build
# of the DLL without deps/src/landscape/ leaves the C++ side out too (__has_include).
#
#   mesh.jl       coloured polygon mesh, vectors, seeded random numbers
#   tree.jl       one tree, after Weber & Penn (1995)
#   house.jl      one house
#   forest.jl     where things stand: flattest place, levelled pad, scattered trees
#   places.jl     trees at given places: the list, its species names and coordinate system
#   this file     the landscape put together, shown in a window, and the dialog's callback
#
# Trees and house are ONE mesh layer each, through the viewer's mesh door (gmtvtk_add_mesh_h).
module landscape

import GMT
import ..InteractiveGMT as ig

include("mesh.jl")
include("tree.jl")
include("house.jl")
include("forest.jl")
include("places.jl")

const metres_per_degree = 111_195.0

# The ground as the generators see it: the surface the viewer draws, which spreads the nodes evenly over the grid's
# whole range, pixel-registered or not. A lon/lat grid is measured in metres at its middle latitude.
function ground_of(G::GMT.GMTgrid, geog::Bool)
	sy = geog ? 1 / metres_per_degree : 1.0
	sx = geog ? sy / max(cosd((G.range[3] + G.range[4]) / 2), 1e-3) : 1.0
	z = ig._zmat(G);  ny, nx = size(z)
	dx, dy = (G.range[2] - G.range[1]) / (nx - 1), (G.range[4] - G.range[3]) / (ny - 1)
	return ground(z, Float64(G.range[1]), Float64(G.range[3]), dx, dy, sx, sy)
end

# Natural ground colours, one per node: grass in patches, drier upwards, rock where it is steep, bare earth
# round the house. As the image a grid is draped with.
function ground_picture(G::GMT.GMTgrid, g::ground, yard::NTuple{3,Float64}, seed::Int)::GMT.GMTimage
	ny, nx = size(g.z);  out = Array{UInt8,3}(undef, ny, nx, 3)
	lo, hi = extrema(v for v in g.z if isfinite(v));  ns = UInt64(abs(seed)) + 0x2F0B
	grass, dry, rock, earth = (104.0, 132.0, 66.0), (158.0, 150.0, 92.0), (138.0, 130.0, 118.0), (164.0, 142.0, 108.0)
	mix(a, b, t) = map((p, q) -> p + (q - p) * t, a, b)
	r = rng_state(seed + 31)
	for ix in 1:nx, iy in 1:ny
		e = (ix - 1) * g.dx / g.sx;  n = (iy - 1) * g.dy / g.sy
		patch = ig._st_noise(e / 38, n / 38, ns) + 0.5 * ig._st_noise(e / 9, n / 9, ns + 1)
		up = (g.z[iy, ix] - lo) / max(hi - lo, 1e-9)
		c = mix(grass, dry, clamp(0.25 + 0.55patch + 0.35 * (up - 0.5), 0.0, 1.0))
		c = mix(c, rock, clamp((slope_at(g, e, n) - 30) / 12, 0.0, 1.0))
		c = mix(c, earth, clamp(1.5 - hypot(e - yard[1], n - yard[2]) / max(yard[3], 1e-9), 0.0, 1.0))
		k = 0.95 + 0.1rnd(r)
		for b in 1:3
			out[iy, ix, b] = isfinite(c[b]) ? round(UInt8, clamp(c[b] * k, 0.0, 255.0)) : 0xff
		end
	end
	I = GMT.mat2img(out; x = [Float64(G.range[1]), Float64(G.range[2])], y = [Float64(G.range[3]), Float64(G.range[4])])
	I.layout = "BCBa"                                      # row 1 = south, column-major, one band after another
	return I
end

"""
    make_landscape(G = nothing; kwargs...) -> (; terrain, picture, house, trees, n_trees, new_terrain, left_out)

Everything but the display. `G` = a grid to build on; without it a new terrain is made (`synth_terrain`).

- terrain: `size` = (300, 300) m, `inc` = 1 m, `relief` = 25 m, `natural` (ground colours) = true on a new terrain,
  false on `G`
- house: `house` = true, `house_at` = (x, y) in the grid's coordinates (`nothing` = the flattest place),
  `house_turn` = 0 degrees, `length`, `width`, `floors`, `roof`, `pitch`, `chimney` (see `synth_house`)
- trees: `trees` = ["oak" => 40, "birch" => 20, "pine" => 25, "bush" => 15] (shares; `Pair{String,Int}[]` = none),
  `per_ha` = 60, `spacing` = 5 m, `max_slope` = 35 degrees, `zband` = (0, 1) of the height range, `clump` = 0.4,
  `clearing` = 15 m round the house, `tree_height` = 1 (multiplies every height), `detail` = 0 (auto) or 1..3
- `tree_places` = `nothing`, or trees at known places instead of scattered ones: the name of a text file or point
  layer (see `read_places`), a GMTdataset, or a matrix with x and y in its columns. Species and heights are taken from
  it when it has them; a tree with no species, or one not known here, is drawn from the shares in `trees`. The scatter
  settings and `clearing` do not apply. `left_out` tells how many were outside the terrain or where the house is, and
  the names not known
- `margin` = `nothing`, or the metres of terrain to keep round the `tree_places`: the rest of `G` is cut away
- `srs` = the coordinate system of `G` when `G` itself does not name it
- `seed` = 1

The ground under the house is levelled, always in a new grid: `G` itself is never changed.
"""
function make_landscape(G::Union{Nothing,GMT.GMTgrid} = nothing; size = (300, 300), inc::Real = 1, relief::Real = 25,
                        natural::Bool = G === nothing, house::Bool = true, house_at = nothing, house_turn::Real = 0,
                        length::Real = 12, width::Real = 8, floors::Integer = 1, roof::String = "gable", pitch::Real = 30,
                        chimney::Bool = true, trees = ["oak" => 40, "birch" => 20, "pine" => 25, "bush" => 15],
                        per_ha::Real = 60, spacing::Real = 5, max_slope::Real = 35, zband = (0, 1), clump::Real = 0.4,
                        clearing::Real = 15, tree_height::Real = 1, detail::Integer = 0, seed::Integer = 1,
                        tree_places = nothing, margin::Union{Nothing,Real} = nothing, srs::String = "")
	fresh = G === nothing
	if fresh
		(size[1] >= 20 && size[2] >= 20) || error("the terrain must be at least 20 x 20 m")
		(inc > 0 && relief > 0) || error("the spacing and the relief must be positive")
		nx = max(3, round(Int, size[1] / inc) + 1);  ny = max(3, round(Int, size[2] / inc) + 1)
		G = ig.synth_terrain((0, (nx - 1) * inc, 0, (ny - 1) * inc), (inc, inc); zrange = (0, relief), feature = 0.6,
		                     hillslope = 1.0, lowlands = 0.0, seed = seed, geog = false)
	end
	(per_ha >= 0 && spacing >= 0 && clearing >= 0) || error("density, spacing and clearing cannot be negative")
	(0.05 <= tree_height <= 10) || error("the tree height factor must be between 0.05 and 10")
	(0 <= clump <= 1) || error("the grouping must be between 0 and 1")
	(0 <= zband[1] < zband[2] <= 1) || error("the height band must be two fractions of the relief, the lower one first")
	0 <= detail <= 3 || error("detail must be 0 (auto), 1, 2 or 3")
	geog = !fresh && ig._isgeographic(G);  whole = G
	if tree_places !== nothing
		crs = ig.crs_from(G; geographic = geog)
		isempty(srs) && (srs = isempty(crs.proj4) ? crs.wkt : crs.proj4)
		list = into_terrain(places_of(tree_places), G, srs, geog)
		if margin !== nothing
			margin >= 0 || error("the margin round the trees cannot be negative")
			G = cut_round(G, list, Float64(margin), geog)
		end
	end
	cut = G !== whole
	g = ground_of(G, geog);  w, h = size_m(g)
	max(w, h) <= 20_000 || error("this grid is $(round(Int, max(w, h) / 1000)) km across: a tree or a house on it would be too small to see. Crop a piece of a few kilometres at most, or give the places of the trees and cut the terrain round them")

	made = tri_mesh();  yard = (-1e9, -1e9, 0.0);  leveled = false
	if house
		pad = hypot(length, width) / 2 + 2
		2pad < min(w, h) || error("the house does not fit on this terrain")
		known = tree_places === nothing ? NTuple{2,Float64}[] : placed_trees(g, list, (0.0, 0.0, 0.0)).at
		e, n = house_at === nothing ? flattest_place(g, pad, known) :
		       ((house_at[1] - g.x0) / g.sx, (house_at[2] - g.y0) / g.sy)
		(0 <= e <= w && 0 <= n <= h) || error("the house's place is outside the terrain")
		isfinite(height_at(g, e, n)) || error("there is no ground at the house's place")
		if !fresh && !cut
			G = deepcopy(G);  g = ground_of(G, geog)
		end
		z = level_pad!(g, e, n, pad + hypot(g.dx / g.sx, g.dy / g.sy), pad)   # + a cell: every cell the house touches is flat
		lo, hi = extrema(v for v in g.z if isfinite(v))
		G.range[5] = lo;  G.range[6] = hi;  leveled = true
		append_mesh!(made, synth_house(; length, width, floors, roof, pitch, chimney), g.x0 + e * g.sx, g.y0 + n * g.sy, z,
		             Float64(house_turn), 1.0, g.sx, g.sy)
		yard = (e, n, pad)
	end

	mix = Pair{String,Float64}[lowercase(String(k)) => Float64(v) for (k, v) in trees if v > 0]
	for (k, _) in mix
		haskey(species, k) || error("unknown tree \"$k\": use one of $(join(sort(collect(keys(species))), ", "))")
	end
	forest = tri_mesh();  places = NTuple{2,Float64}[]
	left_out = no_places
	if tree_places !== nothing
		left_out = placed_trees(g, list, (yard[1], yard[2], house ? yard[3] - 1 : 0.0));  places = left_out.at
		(isempty(mix) && any(isempty, left_out.kind)) && error("some trees have no known species: give at least one species a share, to draw them from")
		forest = plant_forest(g, places, mix; kind = left_out.kind, tall = left_out.height, detail = Int(detail),
		                      height = Float64(tree_height), seed = Int(seed))
	elseif !isempty(mix) && per_ha > 0
		places = scatter_trees(g; per_ha = Float64(per_ha), spacing = Float64(spacing), max_slope = Float64(max_slope),
		                       zband = (Float64(zband[1]), Float64(zband[2])), clump = Float64(clump),
		                       avoid = (yard[1], yard[2], house ? yard[3] + clearing : 0.0), seed = Int(seed))
		isempty(places) && error("no tree fits: raise the density or the maximum slope, or widen the height band")
		forest = plant_forest(g, places, mix; detail = Int(detail), height = Float64(tree_height), seed = Int(seed))
	end
	picture = natural ? ground_picture(G, g, yard, Int(seed)) : nothing
	return (; terrain = G, picture, house = made, trees = forest, n_trees = Base.length(places), new_terrain = fresh || cut || leveled || natural,
	          left_out)
end

# ---- into a window ----------------------------------------------------------------------------

has_element(scene::Ptr{Cvoid}, n::String)::Bool =
	ccall(ig._fn(:gmtvtk_has_element_h), Cint, (Ptr{Cvoid}, Cstring), scene, n) != 0
function free_name(scene::Ptr{Cvoid}, base::String)::String
	k = 1;  n = base
	while has_element(scene, n);  k += 1;  n = "$base $k";  end
	return n
end

function add_mesh(scene::Ptr{Cvoid}, m::tri_mesh, name::String, geog::Bool)
	ok = GC.@preserve m ccall(ig._fn(:gmtvtk_add_mesh_h), Cint,
		(Ptr{Cvoid}, Ptr{Cdouble}, Cint, Ptr{Cint}, Cint, Ptr{Cint}, Ptr{Cuchar}, Ptr{Cuchar}, Ptr{Cdouble}, Ptr{Cdouble},
		 Cint, Cint, Cdouble, Cstring),
		scene, m.xyz, n_vertices(m), m.sides, n_faces(m), m.indices, C_NULL, m.rgb, C_NULL, C_NULL, 0, geog, 1.0, name)
	ok == 1 || error("\"$name\" could not be added to the window")
	return
end

# What this tool stood on each terrain, so a new run on the same grid replaces it instead of piling up.
const standing = Dict{Tuple{Ptr{Cvoid},String},Vector{String}}()

terrain_from(G::GMT.GMTgrid) = G
function terrain_from(file::String)
	G = ig._gmtread_trb(file)
	(G isa GMT.GMTgrid && ndims(G.z) == 2) || error("\"$(basename(file))\" is not a grid of heights")
	return G
end

# Make a landscape and show it in `scene`. `terrain` = a grid or the name of its file; without it the grid on display
# or a new terrain. Returns what `make_landscape` does.
function show_landscape(scene::Ptr{Cvoid}, on_window_grid::Bool; true_scale::Bool = true, terrain = nothing, srs::String = "", kw...)
	host = "";  G = terrain === nothing ? nothing : terrain_from(terrain)
	given = G !== nothing
	if on_window_grid
		host = ig._active_grid_name(scene);  G = ig._active_grid(scene, host)
		G isa GMT.GMTgrid || error("there is no grid on display: load one, or choose a new terrain")
		crs = isempty(G.proj4) && isempty(G.wkt) && G.epsg == 0 ? ig._window_crs(scene) : ig.NO_CRS
		isempty(srs) && (srs = isempty(crs.proj4) ? crs.wkt : crs.proj4)
	end
	L = make_landscape(G; srs, kw...)
	T = L.terrain;  geog = G !== nothing && ig._isgeographic(T)
	scale = true_scale ? (geog ? 1 / metres_per_degree : 1.0) : 0.0
	if L.new_terrain || given
		host = free_name(scene, terrain isa String ? first(splitext(basename(terrain))) : G === nothing ? "Synthetic landscape" :
		                        n_faces(L.house) > 0 ? "Terrain with house" : "Terrain with trees")
		first_one = ccall(ig._fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), scene) == 0
		ig._add_grid_to_scene(scene, T, host; promote = first_one, geographic = geog, drape = L.picture) ||
			error("the terrain could not be added to the window")
		stand(scene, host, "", scale)                      # its vertical scale first, then the frame that fits it
		ig._adopt_derived!(scene, host, T)
	else
		for old in get(standing, (scene, host), String[])
			ccall(ig._fn(:gmtvtk_remove_grid_h), Cint, (Ptr{Cvoid}, Cstring), scene, old)
		end
		stand(scene, host, "", scale)
	end
	mine = String[]
	for (m, base) in ((L.house, "House"), (L.trees, "Trees ($(L.n_trees))"))
		n_faces(m) == 0 && continue
		name = free_name(scene, base)
		add_mesh(scene, m, name, geog)
		stand(scene, host, name, 0.0)
		push!(mine, name)
	end
	standing[(scene, host)] = mine
	return L
end

# deps/src/landscape/landscape.cpp: with a `mesh`, show it standing on the grid `terrain`, following its vertical
# scale from now on; without one, give `terrain` the vertical scale `scale` (map units per metre of height; 0 = as it is).
stand(scene::Ptr{Cvoid}, terrain::String, mesh::String, scale::Float64) =
	ccall(ig._fn(:gmtvtk_landscape_stand_h), Cint, (Ptr{Cvoid}, Cstring, Cstring, Cdouble), scene, terrain, mesh, scale) == 1 ||
		error("\"$(isempty(mesh) ? terrain : mesh)\" is not in the window")

# One tree or one house on its own, as what the window shows.
function show_single(scene::Ptr{Cvoid}, m::tri_mesh, base::String)
	name = free_name(scene, base);  b = mesh_bbox(m)
	if ig._rs_empty(scene)
		GC.@preserve m ccall(ig._fn(:gmtvtk_promote_fv_h), Cint,
			(Ptr{Cvoid}, Ptr{Cdouble}, Cint, Ptr{Cint}, Cint, Ptr{Cint}, Ptr{Cuchar}, Ptr{Cuchar}, Ptr{Cdouble}, Ptr{Cdouble},
			 Ptr{Cdouble}, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble, Cint, Cstring),
			scene, m.xyz, n_vertices(m), m.sides, n_faces(m), m.indices, C_NULL, m.rgb, C_NULL, C_NULL, C_NULL, 0,
			b[1], b[2], b[3], b[4], b[5], b[6], 0, 1.0, 0, name) == 1 && return
	end
	add_mesh(scene, m, name, false)
	ccall(ig._fn(:gmtvtk_show_new_element_h), Cvoid,
	      (Ptr{Cvoid}, Cstring, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cint), scene, name,
	      b[1], b[2], b[3], b[4], b[5], b[6], 1, 0)
	return
end

"""
    synth_landscape([fig]; on_window_grid = false, terrain = nothing, true_scale = true, kwargs...) -> fig

Show a landscape with a house and trees, in the window `fig` or in a new one. `on_window_grid` = true builds on the
grid `fig` displays; `terrain` = a grid, or the name of its file, on that one. `true_scale` draws heights and distances alike. The other keywords are `make_landscape`'s.

    InteractiveGMT.landscape.synth_landscape(size = (400, 300), relief = 40, trees = ["fir" => 80, "birch" => 20])
    InteractiveGMT.landscape.synth_landscape(terrain = "dem.tif", tree_places = "trees.csv", margin = 50, house = false)
"""
function synth_landscape(fig = ig.iview(); on_window_grid::Bool = false, true_scale::Bool = true, terrain = nothing, kw...)
	(on_window_grid && terrain !== nothing) && error("give a terrain or use the grid on display, not both")
	show_landscape(ig._fig_handle(fig), on_window_grid; true_scale, terrain, kw...)
	return fig
end

# ---- the dialog and the menu ------------------------------------------------------------------

const last_text = Ref("")            # the status line of the last run, read by the dialog

# C callback. `cparams`: "key=value" lines. what=landscape (the dialog, or "auto=1" alone: the defaults and a new
# seed), what=places (the dialog of real terrains and known trees), what=tree with name=..., what=house. 1 = shown, 0 = failed (the reason is in the Errors console).
function on_landscape(scene::Ptr{Cvoid}, cparams::Cstring)::Cint
	try
		ig.warm_wait("landscape")
		d = ig._nswing_parse(unsafe_string(cparams))
		num(k) = (v = tryparse(Float64, get(d, k, ""));  v === nothing ? error("\"$(get(d, k, ""))\" is not a number ($k)") : v)
		on(k) = get(d, k, "0") == "1"
		what = get(d, "what", "landscape");  t0 = time()
		if what == "tree"
			show_single(scene, synth_tree(d["name"]; seed = rand(1:999983)), species[d["name"]].label)
			return Cint(1)
		elseif what == "house"
			show_single(scene, synth_house(), "House")
			return Cint(1)
		end
		shares() = [k => num("tree_$k") for k in sort(collect(keys(species)))]
		function common()                                  # what the two dialogs share
			hx, hy = strip(get(d, "house_x", "")), strip(get(d, "house_y", ""))
			isempty(hx) == isempty(hy) || error("give both x and y of the house, or neither (the flattest place)")
			return (; house = on("house"), house_at = isempty(hx) ? nothing : (num("house_x"), num("house_y")),
				house_turn = num("house_turn"), length = num("length"), width = num("width"), floors = round(Int, num("floors")),
				roof = d["roof"], pitch = num("pitch"), chimney = on("chimney"), tree_height = num("tree_height") / 100,
				detail = round(Int, num("detail")), seed = round(Int, num("seed")))
		end
		L = if on("auto")
			show_landscape(scene, false; seed = rand(1:999983))
		elseif what == "places"
			file, list = get(d, "terrain_file", ""), get(d, "places_file", "")
			on("window_grid") || !isempty(file) || error("choose the terrain file, or use the grid on display")
			isempty(list) && error("choose the file with the places of the trees")
			show_landscape(scene, on("window_grid"); true_scale = on("true_scale"), terrain = on("window_grid") ? nothing : file,
				natural = on("natural") && !on("window_grid"), tree_places = list, trees = shares(),
				margin = on("cut") ? num("margin") : nothing, common()...)
		else
			show_landscape(scene, on("window_grid"); true_scale = on("true_scale"),
				size = (num("size_x"), num("size_y")), inc = num("inc"), relief = num("relief"),
				natural = on("natural") && !on("window_grid"), trees = on("trees") ? shares() : Pair{String,Float64}[],
				per_ha = num("per_ha"), spacing = num("spacing"), max_slope = num("max_slope"),
				zband = (num("z_lo") / 100, num("z_hi") / 100), clump = num("clump") / 100, clearing = num("clearing"), common()...)
		end
		faces = round(Int, (n_faces(L.trees) + n_faces(L.house)) / 1000)
		last_text[] = "$(L.n_trees) trees, $faces thousand faces, $(round(time() - t0, digits = 1)) s"
		o = L.left_out
		o.outside > 0 && (last_text[] *= "\nLeft out, not on the terrain: $(o.outside)")
		o.in_house > 0 && (last_text[] *= "\nLeft out, where the house is: $(o.in_house)")
		isempty(o.unknown) || (last_text[] *= "\nSpecies not known, drawn from the shares: " * join(first(o.unknown, 6), ", ") *
		                       (Base.length(o.unknown) > 6 ? "…" : ""))
		return Cint(1)
	catch e
		last_text[] = sprint(showerror, e)
		ig._tool_failed(scene, "Synthetic landscape", e)
		return Cint(0)
	end
end

# The text of the last run, into the dialog's buffer
function on_text(buf::Ptr{UInt8}, cap::Cint)::Cvoid
	s = codeunits(last_text[]);  n = min(Base.length(s), Int(cap) - 1)
	n < 0 && return
	GC.@preserve s unsafe_copyto!(buf, pointer(s), n)
	unsafe_store!(buf, 0x00, n + 1)
	return
end

# Nothing of this runs at start-up: the menu fires warmupTool("landscape") and waits for the callback; the same
# warm-up then compiles the maths on a small landscape while the dialog is being filled in.
const wired = Ref(false)
function register()
	if !wired[] && haskey(ig._LIB_FNS, :gmtvtk_set_landscape_callback)
		f = @cfunction((s, c) -> Base.invokelatest(on_landscape, s, c)::Cint, Cint, (Ptr{Cvoid}, Cstring))
		t = @cfunction((b, n) -> Base.invokelatest(on_text, b, n)::Cvoid, Cvoid, (Ptr{UInt8}, Cint))
		ccall(ig._fn(:gmtvtk_set_landscape_callback), Cvoid, (Ptr{Cvoid}, Ptr{Cvoid}), f, t)
		wired[] = true
	end
	make_landscape(; size = (60, 60), inc = 2, relief = 5)
	return
end
ig.warm_register("landscape", register)

end
