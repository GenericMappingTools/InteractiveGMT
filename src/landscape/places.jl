# places.jl — trees that are where the user says: a table of places, with the species when it is known, read
# from a file or taken from memory and brought into the terrain's coordinates; and the terrain cut round them.

# One entry per tree. name "" = not given, height NaN = not given; srs "" = not said.
struct tree_list
	x::Vector{Float64};  y::Vector{Float64}
	name::Vector{String}
	height::Vector{Float64}
	srs::String
end

# Column names understood, whatever the case and the accents
const column_names = (
	x = ("x", "lon", "long", "longitude", "east", "easting", "este", "xcoord", "coordx"),
	y = ("y", "lat", "latitude", "north", "northing", "norte", "ycoord", "coordy"),
	name = ("species", "specie", "especie", "tree", "treespecies", "arvore", "name", "nome", "type", "tipo", "genus", "genero"),
	height = ("height", "heightm", "treeheight", "h", "altura", "alturam"))

plain(s::AbstractString)::String = lowercase(Base.Unicode.normalize(String(s); stripmark = true))
column_key(s::AbstractString)::String = replace(plain(s), r"[^a-z0-9]" => "")
function find_column(names::Vector{String}, which::Symbol)::Int
	keys_ = column_key.(names)
	for want in getfield(column_names, which)          # the first name of the list wins, not the first column
		k = findfirst(==(want), keys_)
		k === nothing || return k
	end
	return 0
end

# What people call the trees -> the nearest of the shapes in tree.jl. Any word of the name may match.
const tree_words = Dict{String,String}(w => k for (k, ws) in (
	"oak"     => "oak quercus carvalho sobreiro sobro azinheira azinho cork holm beech fagus faia maple acer bordo chestnut castanea castanheiro lime linden tilia plane platanus platano ash fraxinus freixo elm ulmus ulmeiro walnut juglans nogueira olive olea oliveira carob ceratonia alfarrobeira",
	"birch"   => "birch betula betulaceae bidoeiro vidoeiro alder alnus amieiro willow salix salgueiro eucalyptus eucalypt eucalipto",
	"poplar"  => "poplar populus choupo alamo aspen",
	"fir"     => "fir abies abeto spruce picea douglas pseudotsuga larch larix cedar cedrus cedro conifer",
	"pine"    => "pine pinus pinheiro",
	"cypress" => "cypress cupressus cipreste thuja tuia juniper juniperus zimbro yew taxus teixo",
	"palm"    => "palm palmeira phoenix washingtonia cocos chamaerops",
	"bush"    => "bush shrub arbusto mato hedge arbutus medronheiro cistus esteva pistacia nerium loendro") for w in split(ws))

function species_of(name::String)::String
	for w in split(plain(name), r"[^a-z]+"; keepempty = false)
		haskey(tree_words, w) && return tree_words[w]
	end
	return ""
end

number(s::AbstractString)::Float64 = something(tryparse(Float64, strip(s)), NaN)

# The system named in a comment line: "# EPSG:3763" or "# +proj=utm +zone=29 +datum=WGS84"
function srs_in(line::AbstractString)::String
	m = match(r"\+proj=[^\"]*", line)
	m === nothing || return String(strip(m.match))
	m = match(r"epsg:+(\d+)"i, line)
	return m === nothing ? "" : ig._try_str(() -> GMT.epsg2proj(parse(Int, m.captures[1])))
end

"""
    read_places(text) -> tree_list

A text table of trees, one a line, columns split by comma, semicolon, tab or blanks. With a first line of column
names the columns may be in any order (x/lon/easting, y/lat/northing, species, height) and others are ignored;
without one they are x, y and, optionally, the species (numbers in between are ignored). Lines starting with
# or > are comments; one of them may name the coordinate system ("# EPSG:3763").
"""
function read_places(text::String)::tree_list
	x = Float64[];  y = Float64[];  name = String[];  height = Float64[];  srs = ""
	cx, cy, cn, ch = 1, 2, -1, 0                          # -1: the first column that is not a number
	first_row = true;  sep = ' '
	for (k, raw) in enumerate(split(text, r"\r\n|\n|\r"))
		line = strip(raw)
		isempty(line) && continue
		if line[1] in ('#', '>')
			isempty(srs) && (srs = srs_in(line))
			continue
		end
		if first_row
			sep = something(findfirst(c -> occursin(c, line), ['\t', ';', ',']), 0) |> i -> i == 0 ? ' ' : ('\t', ';', ',')[i]
		end
		f = sep == ' ' ? split(line) : split(line, sep)
		f = String[strip(strip(q), ['"', '\'']) for q in f]
		if sep in ('\t', ';')                             # there a comma is a decimal one
			f = String[occursin(r"^\s*[-+]?\d+,\d+\s*$", q) ? replace(q, ',' => '.') : q for q in f]
		end
		if first_row
			first_row = false
			if isnan(number(f[1])) || length(f) < 2 || isnan(number(f[2]))
				cx, cy, cn, ch = (find_column(f, q) for q in (:x, :y, :name, :height))
				(cx > 0 && cy > 0) || error("line $k of the tree list: no columns named x and y (or lon and lat, easting and northing)")
				continue
			end
		end
		length(f) >= max(cx, cy) || error("line $k of the tree list: \"$line\" has no x and y")
		a, b = number(f[cx]), number(f[cy])
		(isfinite(a) && isfinite(b)) || error("line $k of the tree list: \"$line\" does not have numbers for x and y")
		c = cn == -1 ? something(findfirst(q -> isnan(number(q)) && !isempty(q), @view f[3:end]), 0) : 0
		push!(x, a);  push!(y, b)
		push!(name, c > 0 ? (sep == ' ' ? join(f[c+2:end], ' ') : f[c+2]) : 0 < cn <= length(f) ? f[cn] : "")
		push!(height, 0 < ch <= length(f) ? number(f[ch]) : NaN)
	end
	return tree_list(x, y, name, height, srs)
end

const text_files = (".csv", ".txt", ".dat", ".tsv", ".xy", ".xyz", ".asc", "")

# A file of trees: text, or any point layer GDAL reads (shapefile, GeoPackage, GeoJSON, KML)
function places_of(file::String)::tree_list
	isfile(file) || error("the tree list \"$file\" does not exist")
	ext = lowercase(splitext(file)[2])
	ext == ".gmt" && return places_of(ig._gmtread(file))
	ext in text_files || return places_of(ig._gmtread(file; ogr = true))    # the type is stated: a short Windows name loses it
	raw = read(file)
	s = String(copy(raw))
	isvalid(s) || (s = String(map(Char, raw)))           # not UTF-8: taken as Latin-1
	return read_places(String(chopprefix(s, "\ufeff")))
end
places_of(D::GMT.GMTdataset)::tree_list = places_of([D])
function places_of(Ds::AbstractVector{<:GMT.GMTdataset})::tree_list
	x = Float64[];  y = Float64[];  name = String[];  height = Float64[]
	for D in Ds
		n = size(D.data, 1)
		(n > 1 && Int(D.geom) % 1000 in (2, 3, 5, 6)) && error("the tree list holds lines or polygons: it must be points")
		size(D.data, 2) >= 2 || error("the tree list has no x and y")
		append!(x, @view D.data[:, 1]);  append!(y, @view D.data[:, 2])
		ks = collect(String, keys(D.attrib));  cn = find_column(ks, :name);  ch = find_column(ks, :height)
		at(c, i) = (v = D.attrib[ks[c]];  v isa Vector ? (i <= length(v) ? v[i] : "") : v)
		col = find_column(String.(D.colnames), :height)
		for i in 1:n
			push!(name, cn > 0 ? at(cn, i) : i <= length(D.text) ? String(strip(D.text[i])) : "")
			push!(height, ch > 0 ? number(at(ch, i)) : 0 < col <= size(D.data, 2) ? Float64(D.data[i, col]) : NaN)
		end
	end
	srs = isempty(Ds) ? "" : !isempty(Ds[1].proj4) ? Ds[1].proj4 : Ds[1].wkt
	return tree_list(x, y, name, height, srs)
end
places_of(M::AbstractMatrix{<:Real})::tree_list =
	tree_list(Float64.(M[:, 1]), Float64.(M[:, 2]), fill("", size(M, 1)), fill(NaN, size(M, 1)), "")
places_of(t::tree_list)::tree_list = t

# The trees in the coordinates of the terrain, whose system is `srs` ("" = unknown). A list that does not name its
# system is in the terrain's, unless its numbers can only be longitudes and latitudes on a projected terrain.
function into_terrain(t::tree_list, G::GMT.GMTgrid, srs::String, geog::Bool)::tree_list
	isempty(t.x) && error("the tree list is empty")
	from = t.srs;  W, E, S, N = G.range[1:4]
	degrees = all(v -> abs(v) <= 360, t.x) && all(v -> abs(v) <= 90, t.y)
	inside = any(i -> W <= t.x[i] <= E && S <= t.y[i] <= N, eachindex(t.x))
	if isempty(from) && !inside
		(geog && !degrees) && error("the trees are in metres and the terrain in longitude and latitude: name the system of the tree list in its first line, as \"# EPSG:3763\"")
		(!geog && degrees && !isempty(srs)) && (from = ig._LONLAT)
	end
	x, y = t.x, t.y
	if !isempty(from) && !isempty(srs) && !ig._same_srs(from, srs)
		M = ig._srs_xy([x y], from, srs);  x, y = M[:, 1], M[:, 2]
	end
	geog && (x = [v < W && v + 360 <= E ? v + 360 : v > E && v - 360 >= W ? v - 360 : v for v in x])
	return tree_list(x, y, t.name, t.height, srs)
end

# The terrain within `margin` metres of the trees. The same grid when that is all of it.
function cut_round(G::GMT.GMTgrid, t::tree_list, margin::Float64, geog::Bool)::GMT.GMTgrid
	W, E, S, N = G.range[1:4]
	k = [i for i in eachindex(t.x) if W <= t.x[i] <= E && S <= t.y[i] <= N]
	isempty(k) && return G                                # said, with the numbers, where the trees are planted
	g = ground_of(G, geog)
	mx = max(margin * g.sx, 2g.dx);  my = max(margin * g.sy, 2g.dy)
	x0, x1 = extrema(@view t.x[k]);  y0, y1 = extrema(@view t.y[k])
	w = max(W, W + floor((x0 - mx - W) / G.inc[1]) * G.inc[1]);  e = min(E, W + ceil((x1 + mx - W) / G.inc[1]) * G.inc[1])
	s = max(S, S + floor((y0 - my - S) / G.inc[2]) * G.inc[2]);  n = min(N, S + ceil((y1 + my - S) / G.inc[2]) * G.inc[2])
	(w <= W && e >= E && s <= S && n >= N) && return G
	return ig._roi_crop_grid(ig._heal_trb!(G), w, e, s, n)
end

const no_places = (; at = NTuple{2,Float64}[], kind = String[], height = Float64[], outside = 0, in_house = 0, unknown = String[])

# The trees of the list that can be planted, in metres from the terrain's corner: those on it and not where the
# house is (`avoid`). With what was left out and the names that are no known tree.
function placed_trees(g::ground, t::tree_list, avoid::NTuple{3,Float64})
	w, h = size_m(g);  at = NTuple{2,Float64}[];  kind = String[];  height = Float64[]
	unknown = String[];  outside = 0;  in_house = 0;  tol = 1e-6 * max(w, h)
	for i in eachindex(t.x)
		e = (t.x[i] - g.x0) / g.sx;  n = (t.y[i] - g.y0) / g.sy
		if !(-tol <= e <= w + tol && -tol <= n <= h + tol && isfinite(height_at(g, e, n)))
			outside += 1
		elseif hypot(e - avoid[1], n - avoid[2]) < avoid[3]
			in_house += 1
		else
			k = species_of(t.name[i])
			(isempty(k) && !isempty(t.name[i]) && !(t.name[i] in unknown)) && push!(unknown, t.name[i])
			(isnan(t.height[i]) || 0.1 <= t.height[i] <= 130) || error("a tree $(t.height[i]) m tall: the height column is the height of the tree, in metres")
			push!(at, (e, n));  push!(kind, k);  push!(height, t.height[i])
		end
	end
	if isempty(at) && in_house == 0
		span(v) = join(string.(round.(extrema(v); sigdigits = 8)), " to ")
		error("no tree is on the terrain. Trees: x $(span(t.x)), y $(span(t.y)). Terrain: x $(span((g.x0, g.x0 + w * g.sx))), y $(span((g.y0, g.y0 + h * g.sy))). If they are in different systems, name the one of the tree list in its first line, as \"# EPSG:3763\"")
	end
	length(at) <= max_trees || error("$(length(at)) trees on this terrain are too many (the limit is $max_trees)")
	return (; at, kind, height, outside, in_house, unknown)
end
