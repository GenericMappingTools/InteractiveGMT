# cptgallery.jl — GMT menu > "CPT gallery": every GMT master colour palette as a clickable strip, the
# way https://docs.generic-mapping-tools.org/dev/reference/cpts.html shows them. The C++ dialog is
# CptGalleryDialog (70_window.cpp); it reaches Julia through the console door (`InteractiveGMT.<fn>`),
# so there is no callback to register.
#
# The palette is applied to the window's grid by the SAME road the Color Bar's own chooser takes
# (`_recolor_grid`, cpt.jl) — reversed or not, the layer is addressed by its tag and coloured over its
# own z range. Only the reversed case builds its CPT here, because `_recolor_grid` takes a NAME and a
# reversed palette has none GMT can look up again.


# THE STRIPS COME FROM THE CPT FILES THEMSELVES (share/cpt, wherever the loaded GMT keeps it), read
# slice by slice with BOTH colours of every slice. GMT.jl's GMTcpt keeps one colour per z node, so a
# palette with a jump between two slices (geo: pale sea blue | dark land green at z = 0) loses it, and
# every sampling of that object comes out fuzzy. The file is the ground truth the GMT docs page draws.

# Tab order; any other sub-folder follows, so a CPT GMT adds is never left out.
const _CPTGAL_FOLDERS = ["gmt", "SCM", "cmocean", "matplotlib", "matlab", "google", "panoply", "cpt-city",
	"geological"]

# The two palettes GMT's reference page (figure CPTs c) draws as separate boxes rather than as a bar. The SCM
# "S" files are keyed too, but they are 100-step versions of continuous maps and stay bars.
const _CPTGAL_BOXES = ["gmt/categorical", "gmt/paired"]

const _CPTGAL_CACHE = Ref{String}("")

# The colour names GMT's own CPTs use (gmt_colornames.h / gmt_color_rgb.h).
const _CPTGAL_COLOR_NAMES = Dict{String,NTuple{3,Float64}}(
	"black" => (0, 0, 0), "blue" => (0, 0, 255), "burlywood" => (222, 184, 135), "cyan" => (0, 255, 255),
	"darkorange1" => (255, 127, 0), "darkorange3" => (205, 102, 0), "gray" => (190, 190, 190),
	"grey" => (190, 190, 190), "gray80" => (204, 204, 204), "gray90" => (229, 229, 229),
	"gray95" => (242, 242, 242), "green" => (0, 255, 0), "ivory2" => (238, 238, 224),
	"magenta" => (255, 0, 255), "mediumaquamarine" => (102, 205, 170), "mediumseagreen" => (60, 179, 113),
	"red" => (255, 0, 0), "saddlebrown" => (139, 69, 19), "snow" => (255, 250, 250),
	"white" => (255, 255, 255), "yellow" => (255, 255, 0), "bisque2" => (238, 213, 183))

# Where the loaded GMT keeps its master CPTs: <API_SHAREDIR>/cpt.
function _cptgal_dir()::String
	GMT.makecpt(cmap = "gray")                      # makes sure GMT's session exists
	buf = zeros(UInt8, 4096)
	GMT.GMT_Get_Default(GMT.G_API[], "API_SHAREDIR", buf)
	return joinpath(unsafe_string(pointer(buf)), "cpt")
end

function _cptgal_rgb2hsv(c::NTuple{3,Float64})
	r, g, b = c ./ 255
	mx = max(r, g, b);  mn = min(r, g, b);  d = mx - mn
	h = d == 0 ? 0.0 : mx == r ? 60 * mod((g - b) / d, 6) : mx == g ? 60 * ((b - r) / d + 2) : 60 * ((r - g) / d + 4)
	return (h, mx == 0 ? 0.0 : d / mx, mx)
end
function _cptgal_hsv2rgb(c::NTuple{3,Float64})
	h, s, v = c
	h = mod(h, 360);  ch = v * s;  x = ch * (1 - abs(mod(h / 60, 2) - 1));  m = v - ch
	r, g, b = h < 60 ? (ch, x, 0.0) : h < 120 ? (x, ch, 0.0) : h < 180 ? (0.0, ch, x) :
	          h < 240 ? (0.0, x, ch) : h < 300 ? (x, 0.0, ch) : (ch, 0.0, x)
	return ((r + m) * 255, (g + m) * 255, (b + m) * 255)
end

# One CPT fill -> a colour in the FILE's colour model (rgb 0-255, or h-s-v when the file is HSV), or
# nothing when it cannot be read. Forms: r/g/b, r-g-b, h-s-v, #rrggbb, a gray level, a colour name.
function _cptgal_fill(s::AbstractString, hsv::Bool)
	s = String(strip(s))
	rgb = nothing
	if haskey(_CPTGAL_COLOR_NAMES, lowercase(s))
		rgb = _CPTGAL_COLOR_NAMES[lowercase(s)]
	elseif length(s) == 7 && s[1] == '#'
		v = tryparse.(Int, (s[2:3], s[4:5], s[6:7]); base = 16)
		any(isnothing, v) && return nothing
		rgb = (Float64(v[1]), Float64(v[2]), Float64(v[3]))
	else
		n = tryparse.(Float64, split(s, ['/', '-']))
		any(isnothing, n) && return nothing
		length(n) == 1 && (rgb = (n[1], n[1], n[1]))
		length(n) == 3 && return (n[1], n[2], n[3])      # already in the file's own model
		rgb === nothing && return nothing
	end
	return hsv ? _cptgal_rgb2hsv(rgb) : rgb
end

# A CPT file -> (z0, z1, c0, c1, hsv): the slices, ascending, each with the colour at its two ends.
# A hinged master (HARD/SOFT_HINGE) with a RANGE line is stored normalised (-1..1 around zero) and
# drawn by GMT over that RANGE, each side of the hinge scaled on its own — done here the same way.
function _cptgal_read(path::AbstractString)
	hsv = false;  keyed = false;  hinge = false;  hard = false;  rlo = nothing;  rhi = nothing
	z0 = Float64[];  z1 = Float64[];  c0 = NTuple{3,Float64}[];  c1 = NTuple{3,Float64}[]
	for ln in eachline(path)
		t0 = strip(ln)
		isempty(t0) && continue
		if t0[1] == '#'
			occursin(r"COLOR_MODEL\s*=\s*\+?hsv"i, t0) && (hsv = true)
			occursin("HINGE", t0) && (hinge = true;  hard = occursin("HARD_HINGE", t0))
			m = match(r"RANGE\s*=\s*(-?[0-9.eE+]+)/(-?[0-9.eE+]+)", t0)
			m === nothing || ((rlo, rhi) = (parse(Float64, m[1]), parse(Float64, m[2])))
			continue
		end
		t = split(first(split(t0, ';')))
		(isempty(t) || t[1] in ("B", "F", "N")) && continue
		a = tryparse(Float64, t[1]);  a === nothing && continue
		if length(t) >= 8 && all(!isnothing, tryparse.(Float64, t[[2, 3, 4, 5, 6, 7, 8]]))
			f = tryparse.(Float64, t[2:8])
			ca = (f[1], f[2], f[3]);  cb = (f[5], f[6], f[7]);  b = f[4]
		elseif length(t) >= 4
			b = tryparse(Float64, t[3]);  b === nothing && return nothing
			ca = _cptgal_fill(t[2], hsv);  cb = _cptgal_fill(t[4], hsv)
			(ca === nothing || cb === nothing) && return nothing
		elseif length(t) == 2                              # categorical: "key fill"
			b = a + 1;  keyed = true
			ca = _cptgal_fill(t[2], hsv);  ca === nothing && return nothing
			cb = ca
		else
			continue
		end
		push!(z0, a);  push!(z1, b);  push!(c0, ca);  push!(c1, cb)
	end
	isempty(z0) && return nothing
	if hinge && rlo !== nothing && rhi !== nothing
		sneg = z0[1] < 0 ? rlo / z0[1] : 1.0
		spos = z1[end] > 0 ? rhi / z1[end] : 1.0
		sc(z) = z < 0 ? z * sneg : z * spos
		z0 = sc.(z0);  z1 = sc.(z1)
	end
	return (z0 = z0, z1 = z1, c0 = c0, c1 = c1, hsv = hsv, keyed = keyed, hinge = hinge ? (hard ? "h" : "s") : "",
	        range = rlo === nothing ? "" : string(rlo == round(rlo) ? Int(rlo) : rlo, "/", rhi == round(rhi) ? Int(rhi) : rhi))
end

_cptgal_hex(c::NTuple{3,Float64}) =
	join((lpad(string(round(Int, clamp(v, 0, 255)), base = 16), 2, '0') for v in c))

# `m` "rrggbb" samples along z: a jump between slices stays a jump, a gradient inside a slice stays one.
function _cptgal_sample(P, m::Int; flat::Bool = false)
	torgb(c) = P.hsv ? _cptgal_hsv2rgb(c) : c
	flat && return [_cptgal_hex(torgb(P.c0[i])) for i in 1:min(m, length(P.c0))]
	n = length(P.z0);  lo = P.z0[1];  hi = P.z1[end]
	out = String[]
	for k in 1:m
		z = lo + (k - 0.5) / m * (hi - lo)
		j = clamp(searchsortedlast(P.z0, z), 1, n)
		t = P.z1[j] > P.z0[j] ? clamp((z - P.z0[j]) / (P.z1[j] - P.z0[j]), 0.0, 1.0) : 0.0
		push!(out, _cptgal_hex(torgb(P.c0[j] .+ t .* (P.c1[j] .- P.c0[j]))))
	end
	return out
end


# Every palette this GMT ships as (tab, "folder/name"): one tab per sub-folder of share/cpt, each folder
# holding ALL of its palettes.
function _cptgal_entries(dir::AbstractString)
	folders = filter(d -> isdir(joinpath(dir, d)), readdir(dir))
	ordered = vcat(filter(in(folders), _CPTGAL_FOLDERS), sort(setdiff(folders, _CPTGAL_FOLDERS); by = lowercase))
	out = Tuple{String,String}[]
	for f in ordered
		for fn in sort(filter(endswith(".cpt"), readdir(joinpath(dir, f))); by = lowercase)
			full = f * "/" * fn[1:end-4]
			push!(out, (f, full))
		end
	end
	return out
end

# Printed to stdout (the console door hands it back to C++): one line per palette,
# "tab;folder/name;rrggbb,rrggbb,…". Built once and kept — it is the same for every window.
function _cptgal_list()
	if isempty(_CPTGAL_CACHE[])
		dir = _cptgal_dir()
		io = IOBuffer()
		for (tab, full) in _cptgal_entries(dir)
			P = _cptgal_read(joinpath(dir, full * ".cpt"))
			P === nothing && continue
			# A categorical palette (one "key colour" line per class) is drawn as GMT's reference does: its first
			# 12 colours as separate boxes, never as a bar.
			boxes = P.keyed && full in _CPTGAL_BOXES
			st = boxes ? _cptgal_sample(P, min(12, length(P.z0)); flat = true) : _cptgal_sample(P, max(192, length(P.z0)))
			# GMT's own reference marks a hard hinge with a black triangle under the bar and a soft one with a
			# white triangle, at the hinge (z = 0): "h:fraction" / "s:fraction" of the way along the strip.
			hg = isempty(P.hinge) ? "" : P.hinge * ":" * string((0 - P.z0[1]) / (P.z1[end] - P.z0[1]))
			length(st) >= 2 && println(io, tab, ";", full, ";", join(st, ","), ";", hg, ";", P.range, ";", boxes ? "k" : "")   # tab;name;colours;hinge;range;boxes
		end
		_CPTGAL_CACHE[] = String(take!(io))
	end
	print(_CPTGAL_CACHE[])
	return nothing
end

# Put palette `name` on one grid layer. `rev` flips the colours (makecpt -Ic). Not reversed, this IS
# `_recolor_grid`; reversed, the nodes come from the reversed CPT through the very same node
# builder and ccall.
function _cptgal_apply(h::Ptr{Cvoid}, name::AbstractString, rev::Bool, zmin, zmax, gridSel)
	inc = (zmax - zmin) / 255
	# GMT cannot find the geological/ palettes by name; the file the gallery listed it from is read instead.
	cm_arg = startswith(name, "geological/") ? _gmt_safe_path(joinpath(_cptgal_dir(), String(name) * ".cpt"); quoted = false) :
	         isfile(name) ? _gmt_safe_path(String(name); quoted = false) : _cmap_arg(String(name))   # a .cpt file typed or picked on the Custom tab
	C = rev ? GMT.makecpt(cmap = cm_arg, range = (zmin, zmax, inc), continuous = true, inverse = "c") :
	          GMT.makecpt(cmap = cm_arg, range = (zmin, zmax, inc), continuous = true)
	if size(C.range, 1) < 200
		# A DISCRETE palette (categorical, mag, …): makecpt kept its own slices instead of 255 interpolated
		# ones. Flat blocks, never a ramp: each slice keeps its colour from its lower to (just under) its
		# upper boundary.
		cm = Float64.(C.colormap);  rg = Float64.(C.range);  k = size(rg, 1)
		(k < 1 || size(cm, 1) < k) && return "colormap '$name' failed (makecpt)"
		maximum(cm) > 1.0 && (cm = cm ./ 255)
		eps_ = (zmax - zmin) * 1e-6
		cz = Float64[];  crgb = Float64[]
		for i in 1:k
			push!(cz, rg[i, 1], rg[i, 2] - eps_)
			append!(crgb, cm[i, 1:3], cm[i, 1:3])
		end
		ccall(_fn(:gmtvtk_set_cpt_grid), Cvoid, (Ptr{Cvoid}, Cint, Ptr{Float64}, Ptr{Float64}, Cint),
		      h, Cint(gridSel), cz, crgb, Cint(2k))
		_set_cpt_name!(h, "", gridSel, rev ? name * " (reversed)" : name)
		return "colormap: $name"
	end
	(rev || isfile(name)) || return _recolor_grid(h, String(name), zmin, zmax, gridSel)
	cz, crgb, n = _cpt_nodes_range(zmin, zmax, C)
	n < 2 && return "colormap '$name' failed (makecpt)"
	ccall(_fn(:gmtvtk_set_cpt_grid), Cvoid, (Ptr{Cvoid}, Cint, Ptr{Float64}, Ptr{Float64}, Cint),
	      h, Cint(gridSel), cz, crgb, Cint(n))
	_set_cpt_name!(h, "", gridSel, name * " (reversed)")
	return "colormap: $name (reversed)"
end
