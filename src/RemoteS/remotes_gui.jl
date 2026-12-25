# remotes_gui.jl — the Satellite > Remote sensing dialogs, over InteractiveGMT.RemoteS.
#
# ONE callback for all of them (RemoteSDialog, 70_window.cpp; typedef JuliaRemoteSFn in 30_app.cpp).
# The C++ side is generic: it sends every `p_*` widget of the tool's .ui as key=value and applies the
# directives this file answers with. So each tool's behaviour lives HERE, in one function per tool,
# and its .ui is only its face. Wire format, newline-separated both ways:
#
#   request:  tool=<indices|truecolor|calibration|classify|cutcube|modisl2|modisscenes|swot (swot.jl)|s1 (s1products.jl)|s2 (s2products.jl)|landsat (landsat.jl)|s1orbits (s1orbits.jl)>
#             what=init|refresh|<the run_ button's suffix>
#             <p_widget>=<value>        (combos also send <p_widget>_idx=<0-based index>)
#   answer:   items:<widget>=a\tb\tc    (fill a combo / list)
#             set:<widget>=<value>      (combo: index; check/radio: 0|1; text/plain-text: the text, tabs = new lines;
#                                        rich text (QTextBrowser): HTML, links open in the browser)
#             label:<widget>=<text>     enable:<widget>=0|1
#             status=<one line for the dialog's status label>
#
# Everything computed comes back into the SAME window through the one derived-variable transition
# (`_adopt_derived!`, SACRED_LAW.md); scene footprints are a vector overlay and never reframe.

const RS = RemoteS

# --- small plumbing -----------------------------------------------------------------------------

_rs_get(d::Dict{String,String}, k::String, dflt::String = "")::String = strip(get(d, k, dflt))
_rs_idx(d::Dict{String,String}, k::String)::Int = something(tryparse(Int, _rs_get(d, k * "_idx", "0")), 0)
_rs_on(d::Dict{String,String}, k::String)::Bool = _rs_get(d, k) == "1"
function _rs_num(d::Dict{String,String}, k::String, dflt::Float64)::Float64
	v = tryparse(Float64, _rs_get(d, k))
	return v === nothing ? dflt : v
end

# The file the window is showing, when it came from one: a multi-band open (bandslist.jl) or a cube.
function _rs_window_file(scene::Ptr{Cvoid})::String
	haskey(_BANDS_INFO, scene) && return String(_BANDS_INFO[scene].path)
	c = _active_cube(scene)
	c === nothing || return String(c.info.path)
	return ""
end

# One label per band of a raster file: its description; where it has none, the band's own name as
# the multiband open names it (`_bands_probe`: Band_* metadata, a VRT's source files), cut to the part
# that tells the bands apart ("LC08_..._T1_B2" -> "B2"); "Layer k" only when nothing names it.
function _rs_bands(file::String)::Vector{String}
	(isempty(file) || !isfile(file)) && return String[]
	desc = String.(RS._band_descriptions(file))
	if any(s -> isempty(strip(s)), desc)
		pn = try
			_bands_probe(file)[2]
		catch
			String[]
		end
		if length(pn) == length(desc)
			short = _rs_short_names(pn)
			roles = _rs_band_roles(file, pn)
			desc = String[!isempty(strip(s)) ? s : isempty(roles[k]) ? short[k] : "$(short[k]) ($(roles[k]))"
			              for (k, s) in enumerate(desc)]
		end
	end
	return String[isempty(strip(s)) ? "Layer $k" : s for (k, s) in enumerate(desc)]
end

# What each band of a known sensor IS, by its band number, in the role names the indices ask for
# (`_RS_INDICES`). Landsat 8/9 OLI-TIRS renumbered the bands, so TM/ETM+ has its own table. HLS S30
# takes B8A as its NIR (hls.jl), plain Sentinel-2 the broad B08.
const _RS_SENSOR_ROLES = Dict{Symbol,Dict{String,String}}(
	:oli => Dict("1" => "coastal", "2" => "blue", "3" => "green", "4" => "red", "5" => "nir",
	             "6" => "swir1", "7" => "swir2", "8" => "pan", "9" => "cirrus", "10" => "tir1", "11" => "tir2"),
	:tm  => Dict("1" => "blue", "2" => "green", "3" => "red", "4" => "nir", "5" => "swir1",
	             "6" => "tir", "7" => "swir2", "8" => "pan"),
	:s2  => Dict("1" => "coastal", "2" => "blue", "3" => "green", "4" => "red", "5" => "redEdge1",
	             "6" => "redEdge2", "7" => "redEdge3", "8" => "nir", "8A" => "nir08", "9" => "vapour",
	             "10" => "cirrus", "11" => "swir1", "12" => "swir2"),
	:s30 => Dict("1" => "coastal", "2" => "blue", "3" => "green", "4" => "red", "5" => "redEdge1",
	             "6" => "redEdge2", "7" => "redEdge3", "8" => "nirBroad", "8A" => "nir", "9" => "vapour",
	             "10" => "cirrus", "11" => "swir1", "12" => "swir2"),
)

# The sensor a band stack comes from, read off its product names (the file and its bands' names):
# Landsat "LC08_/LC09_" (OLI) or "LT04/LT05/LE07_" (TM/ETM+), Sentinel-2 "S2A_.._MSIL2A" or a tile
# "T29SNC_..._B04", HLS "HLS.L30/S30". `nothing` when none of them.
function _rs_sensor(text::String)::Union{Symbol,Nothing}
	occursin(r"HLS\.S30"i, text) && return :s30
	occursin(r"HLS\.L30"i, text) && return :oli
	occursin(r"L[COT]0[89]_"i, text) && return :oli
	occursin(r"L[TE]0[4-7]_"i, text) && return :tm
	occursin(r"S2[A-D]_|MSIL[12]|(^|[\\/_])T\d\d[A-Z]{3}_|_B8A"i, text) && return :s2
	return nothing
end

# One role per band ("" where unknown): the band number from each name's "B<n>" tail ("_B4",
# "_B04_10m", "_B6_VCID_1", "B8A"), looked up in its sensor's table.
function _rs_band_roles(file::String, names::Vector{String})::Vector{String}
	roles = fill("", length(names))
	sensor = _rs_sensor(basename(file) * "\n" * join(names, "\n"))
	sensor === nothing && return roles
	tbl = _RS_SENSOR_ROLES[sensor]
	for (k, s) in enumerate(names)
		m = match(r"(?:^|[_.\-])B(\d{1,2}|8A)(?:_VCID_\d|_\d+m)?$"i, s)
		m === nothing && continue
		b = uppercase(String(m.captures[1]))
		b = b == "8A" ? b : string(parse(Int, b))          # "04" -> "4"
		roles[k] = get(tbl, b, "")
	end
	return roles
end

# Drop the prefix every name shares, cut back to a separator so a band number stays whole.
function _rs_short_names(v::Vector{String})::Vector{String}
	length(v) < 2 && return v
	p = v[1]
	for s in v
		n = 0
		for (a, b) in zip(p, s)
			a == b || break
			n += 1
		end
		p = first(p, n)
	end
	k = findlast(c -> c in "_-. ", p)
	k === nothing && return v
	cut = length(p[1:k])
	out = String[s[nextind(s, 0, cut + 1):end] for s in v]
	return any(isempty, out) ? v : out
end

# 0-based index of the band whose role is exactly `want` ("B4 (red)" for "red" — never "B5 (redEdge1)"),
# else the first whose name contains it (case-insensitive), else `dflt`.
# The spectral window (nm) of each band role an index or a composite asks for. A band is recognised by
# the wavelength its description states, never by a word: "nir" is written "near infrared", the red
# edge "red edge 705 nm", SWIR 1 "SWIR 1610 nm" / "SWIR 1.61 um", and "red" is inside "infrared" and
# "red edge" — a substring match picked B3 green for NIR and the wrong red edge for red.
const _RS_ROLE_NM = Dict{String,Tuple{Float64,Float64}}(
	"blue" => (450, 520), "green" => (520, 600), "red" => (620, 690),
	"rededge1" => (695, 715), "rededge2" => (730, 750), "rededge3" => (770, 790),
	"nir" => (800, 900), "swir1" => (1550, 1750), "swir2" => (2050, 2350))

# Centre wavelength (nm) a band description states: "665 nm", "1.61 um", or RemoteS's "[0.64-0.67]" /
# "[0.665]" (micrometres). NaN when it states none.
function _rs_band_nm(s::AbstractString)::Float64
	t = lowercase(s)
	m = match(r"(\d+(?:\.\d+)?)\s*nm", t)
	m === nothing || return parse(Float64, m.captures[1])
	m = match(r"(\d+(?:\.\d+)?)\s*(?:um|µm|μm)", t)
	m === nothing || return 1000 * parse(Float64, m.captures[1])
	m = match(r"\[(\d*\.\d+)(?:\s*-\s*(\d*\.\d+))?\]", t)
	m === nothing && return NaN
	a = parse(Float64, m.captures[1])
	b = m.captures[2] === nothing ? a : parse(Float64, m.captures[2])
	return 500 * (a + b)
end

function _rs_match(names::Vector{String}, want::String, dflt::Int)::Int
	w = lowercase(want)
	k = findfirst(s -> endswith(lowercase(s), "($(w))"), names)
	if k === nothing && haskey(_RS_ROLE_NM, w)
		lo, hi = _RS_ROLE_NM[w];  c = 0.5 * (lo + hi);  best = Inf
		for (j, s) in enumerate(names)
			nm = _rs_band_nm(s)
			(lo <= nm <= hi && abs(nm - c) < best) && (best = abs(nm - c); k = j)
		end
	end
	k === nothing && (k = findfirst(s -> occursin(Regex("\\b" * w * "\\b", "i"), s), names))
	return k === nothing ? dflt : k - 1
end

_rs_items(io::IOBuffer, w::String, v::Vector{String}) = println(io, "items:", w, "=", join(v, '\t'))
_rs_set(io::IOBuffer, w::String, v) = println(io, "set:", w, "=", string(v))
_rs_label(io::IOBuffer, w::String, v::String) = println(io, "label:", w, "=", v)
_rs_enable(io::IOBuffer, w::String, on::Bool) = println(io, "enable:", w, "=", on ? 1 : 0)
_rs_status(io::IOBuffer, v::String) = println(io, "status=", replace(v, '\n' => "  "))

# The source file box: prefilled from the window on `init`, and it must name a file that exists.
function _rs_file!(io::IOBuffer, d::Dict{String,String}, scene::Ptr{Cvoid}, w::String = "p_file")::String
	f = _rs_get(d, w)
	# Opened from an image's own Scene Objects handle (obj=<its name>): THAT image's file, whatever the
	# box held. An image with no file of its own (a band taken out of a stack) falls back to the window's.
	obj = haskey(d, "obj") && w == "p_file"
	if obj || (isempty(f) && _rs_get(d, "what") == "init")
		g = obj ? _image_source_file(scene, _rs_get(d, "obj")) : ""
		isempty(g) && (g = _rs_window_file(scene))
		if !isempty(g)
			f = g
			_rs_set(io, w, f)
		end
	end
	return f
end

# The file an image of this window was read from ("" = the primary image), from the window's own
# provenance log — the record Save Session reads. "" when it came from no file.
function _image_source_file(scene::Ptr{Cvoid}, name::AbstractString)::String
	for r in get(_SESSION_LOG, scene, ElementRecipe[])
		r.origin === :file && r.kind in (:image, :dropimage) || continue
		(r.name == name || (isempty(name) && r.kind === :image)) && return String(r.source)
	end
	return ""
end

function _rs_need_file(f::String, what::String)::String
	isempty(f) && error("Choose the $what first.")
	isfile(f) || error("No such file: $f")
	return f
end

# --- delivery: into the SAME window ------------------------------------------------------------

_rs_empty(scene::Ptr{Cvoid})::Bool = ccall(_fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), scene) == 0

# A grid: the canonical grid tail (replace a same-named result, promote an empty window, adopt).
# `flat = true`: a product computed from Landsat / Sentinel bands (UInt16 DN arrays) — radiance,
# reflectance, temperature, an index, a SAR amplitude — is a picture of a measured quantity, not a
# relief, so it is NOT shaded at birth (`_unshade_grid!`). The user can still light it.
function _rs_deliver(scene::Ptr{Cvoid}, G::GMTgrid, name::String, recipe::String; flat::Bool = false)::Bool
	_gm3d_deliver(scene, G, name, "", false, recipe) != 0 || return false
	flat && _unshade_grid!(scene, name)
	# A band product: what the Grid calculator computes from it is born unshaded too (gridcalc.jl).
	flat && _mark_band_derived!(scene, name)
	return true
end

# NO light on the grid called `name`: the Illumination tool's own "Remove illumination" act on that
# grid (`_hs_push_named`, empty reflectance, model -1 -> its `noShade`: unlit, plain CPT colour).
# Relief look "none" alone is NOT this: it only drops the baked hillshade/PBR, and the 3-D surface
# stays lit by the scene's lights — still shaded to the eye.
_unshade_grid!(scene::Ptr{Cvoid}, name::AbstractString) =
	_hs_push_named(scene, name, Matrix{Float32}(undef, 0, 0), 0.0, 0.0, 0.0, 0.0, -1)

# An image: replace a same-named result, add, then the one derived-variable transition.
# (`flat` is accepted so a caller whose result may be a grid OR an image passes it either way: an
# image is never relief-shaded.)
function _rs_deliver(scene::Ptr{Cvoid}, I::GMTimage, name::String, recipe::String; flat::Bool = false)::Bool
	ccall(_fn(:gmtvtk_remove_image_h), Cint, (Ptr{Cvoid}, Cstring), scene, name)
	_forget_object!(scene, :image, name)
	_add_image_to_scene(scene, I, name; promote = _rs_empty(scene))
	_adopt_derived!(scene, name, I)
	return true
end

# --- Spectral indices --------------------------------------------------------------------------

# name, what it measures, the bands it takes (in the order its RemoteS function takes them)
const _RS_INDICES = Tuple{String,String,Vector{String}}[
	("NDVI",   "Normalized difference vegetation",       ["red", "nir"]),
	("EVI",    "Enhanced vegetation",                     ["blue", "red", "nir"]),
	("EVI2",   "Two-band enhanced vegetation",            ["red", "nir"]),
	("SAVI",   "Soil adjusted vegetation",                ["red", "nir"]),
	("MSAVI",  "Modified soil adjusted vegetation",       ["red", "nir"]),
	("SATVI",  "Soil adjusted total vegetation",          ["red", "swir1", "swir2"]),
	("SLAVI",  "Specific leaf area vegetation",           ["red", "nir", "swir2"]),
	("GNDVI",  "Green normalized difference vegetation",  ["green", "nir"]),
	("GLI",    "Green leaf",                              ["red", "green", "blue"]),
	("TGI",    "Triangular greenness",                    ["red", "green", "blue"]),
	("VARI",   "Visible atmospherically resistant",       ["red", "green", "blue"]),
	("CLG",    "Green chlorophyll",                       ["green", "redEdge3"]),
	("CLRE",   "Red-edge chlorophyll",                    ["redEdge1", "redEdge3"]),
	("MTCI",   "MERIS terrestrial chlorophyll",           ["red", "redEdge1", "redEdge2"]),
	("MCARI",  "Modified chlorophyll absorption ratio",   ["green", "red", "redEdge1"]),
	("NDREI1", "Normalized difference red edge",          ["redEdge1", "redEdge2"]),
	("NDREI2", "Normalized difference red edge 2",        ["redEdge1", "redEdge3"]),
	("NDWI",   "Normalized difference water (McFeeters)", ["green", "nir"]),
	("NDWI2",  "Normalized difference water (Gao)",       ["nir", "swir2"]),
	("MNDWI",  "Modified normalized difference water",    ["green", "swir1"]),   # Xu 2006: MIR = TM band 5, 1.55-1.75 um
	("NBRI",   "Normalized burn ratio",                   ["nir", "swir2"]),
	("NDMI",   "Normalized difference moisture",          ["nir", "swir1"]),
	# Not indices: colour composites, the bands in CHANNEL order (red, green, blue of the picture).
	("True color",  "RGB image: red, green, blue",              ["red", "green", "blue"]),
	("False color", "RGB image: NIR in red, red in green, green in blue", ["nir", "red", "green"]),
]
# The Index entries that are colour composites: an RGB image (RS.truecolor, the True color tool's own
# function) instead of an index grid, so no Output mode, threshold or reflectance applies.
_rs_is_composite(ix::AbstractString)::Bool = ix in ("True color", "False color")

# The (file, index) the Spectral indices dialog last picked bands for, per window.
const _RS_IDX_LAST = Dict{Ptr{Cvoid},Tuple{String,Int}}()

# Top-of-atmosphere reflectance of LAYER k of `file`, when its MTL is at hand — `nothing` when it is not.
# Two ways a stack carries one: a .vrt of Landsat band files, each with its …_MTL.txt beside it (each
# band calibrated from its own file); a Band cube (cutcube), whose metadata holds the MTL and whose
# band descriptions ("Band4 - Red …") give each layer's band number. Both go through RS.dn2reflectance,
# the Calibration tool's reflectance (a Level-2 SR band comes out as its surface reflectance).
function _rs_toa_reader(file::String)
	(isempty(file) || !isfile(file)) && return nothing
	if lowercase(splitext(file)[2]) == ".vrt"
		src = try filter(isfile, _vrt_source_files(file)) catch; String[] end
		length(src) >= 2 || return nothing
		all(f -> RS.read_mtl_lines(f) !== nothing, src) || return nothing
		return k::Int -> RS.dn2reflectance(src[k])
	end
	att = try _emp_att(file) catch; return nothing end
	any(s -> startswith(s, "MTL="), att.meta) || return nothing
	desc = String.(RS._band_descriptions(file))
	nums = [(m = match(r"^Band\s*(\d+)", s)) === nothing ? 0 : parse(Int, m.captures[1]) for s in desc]
	# A layer that is no spectral band (QA_PIXEL, …) has no reflectance; it must not take it away from
	# the bands beside it.
	all(==(0), nums) && return nothing
	return k::Int -> (nums[k] == 0 ? error("Layer $(k) ($(desc[k])) is not a spectral band: it has no reflectance.") :
	                  RS.dn2reflectance(file; band = nums[k]))
end

# Is the stack a LEVEL-2 product? Then the reflectance `_rs_toa_reader` gives is SURFACE reflectance (the
# atmosphere is gone from those bands), and the dialog, the layer name and the script must say so --
# never "top of atmosphere". Same test as Landsat calibration (`_rs_cal_level2`): a .vrt by its first
# band file, a cube by the MTL it carries.
function _rs_stack_level2(file::String)::Bool
	(isempty(file) || !isfile(file)) && return false
	if lowercase(splitext(file)[2]) == ".vrt"
		src = try filter(isfile, _vrt_source_files(file)) catch; String[] end
		return !isempty(src) && _rs_cal_level2(src[1], "")
	end
	return _rs_cal_level2(file, "")
end
# What the calibration box computes, for that stack: (checkbox label, short tag, words).
_rs_refl_words(l2::Bool) = l2 ? ("Surface reflectance (from the MTL)", "SR", "surface reflectance") :
                                ("Top of atmosphere reflectance (from the MTL)", "TOA", "TOA reflectance")

function _rs_indices(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	file = _rs_file!(io, d, scene)
	k = clamp(_rs_idx(d, "p_index") + 1, 1, length(_RS_INDICES))
	ix, _, want = _RS_INDICES[k]
	if what == "init"
		_rs_items(io, "p_index", String["$(n) — $(t)" for (n, t, _) in _RS_INDICES])
		_rs_set(io, "p_index", 0)
	end
	if what == "init" || what == "refresh"
		# Threshold / Class separators are live only for the outputs that use them.
		mode = _rs_get(d, "p_output")
		comp = _rs_is_composite(ix)
		_rs_enable(io, "p_output", !comp)
		_rs_enable(io, "p_threshold", !comp && (startswith(mode, "Threshold") || startswith(mode, "Mask")))
		_rs_enable(io, "p_classes", !comp && startswith(mode, "Classes"))
		# Reflectance only where the MTL is at hand; checked by default for each NEW file that has it.
		# A Level-2 stack's box says SURFACE reflectance: that is what its bands calibrate to.
		hasmtl = _rs_toa_reader(file) !== nothing
		rlab, _, rwords = _rs_refl_words(hasmtl && _rs_stack_level2(file))
		_rs_label(io, "p_toa", rlab)
		_rs_enable(io, "p_toa", hasmtl && !comp)
		newfile = get(_RS_IDX_LAST, scene, ("", 0))[1] != file
		(newfile || !hasmtl) && _rs_set(io, "p_toa", hasmtl ? 1 : 0)
		# The bands are re-picked only for a new file or a new index: a change of Output must not
		# throw away bands the user chose by hand.
		key = (file, k)
		(what == "refresh" && get(_RS_IDX_LAST, scene, ("", 0)) == key) && return true
		_RS_IDX_LAST[scene] = key
		names = _rs_bands(file)
		for j in 1:3
			w = "p_b$j"
			on = j <= length(want)
			_rs_label(io, "lbl_b$j", on ? want[j] : "—")
			_rs_enable(io, w, on && !isempty(names))
			_rs_items(io, w, names)
			on && !isempty(names) && _rs_set(io, w, _rs_match(names, want[j], min(j, length(names)) - 1))
		end
		_rs_status(io, isempty(names) ? "Choose a multi-band file (a cube made by Band cube, or any band stack)." :
		           comp ? "$(length(names)) bands. $(ix): $(join(want, ", ")) in the red, green, blue channels." :
		                  "$(length(names)) bands. $(ix) takes: $(join(want, ", "))." *
		                  (hasmtl ? " MTL found: $(rwords) available." : ""))
		return true
	end
	what == "compute" || error("unknown request: $what")
	_rs_need_file(file, "multi-band file")
	layers = Int[_rs_idx(d, "p_b$j") + 1 for j in 1:length(want)]
	if _rs_is_composite(ix)
		# The SAME composite the True color tool makes (automatic histogram stretch); only the bands differ.
		I = RS.truecolor(file; layers = layers, stretch = true)
		I isa GMTimage || error("truecolor returned a $(typeof(I)), not an image")
		name = "$(ix) $(layers) — $(splitext(basename(file))[1])"
		_rs_deliver(scene, I, name, "RemoteS.truecolor(\"$(basename(file))\", layers=$(layers))")
		_rs_status(io, "$(name) added.")
		return true
	end
	mode = _rs_get(d, "p_output")
	kw = Pair{Symbol,Any}[]
	if !startswith(mode, "Index")
		if startswith(mode, "Classes")
			cls = Float64[parse(Float64, s) for s in split(_rs_get(d, "p_classes"), ',') if !isempty(strip(s))]
			isempty(cls) && error("Give the class separators, e.g. 0.2, 0.4, 0.6")
			push!(kw, :classes => cls)
		else
			thr = tryparse(Float64, _rs_get(d, "p_threshold"))
			thr === nothing && error("Give a threshold value.")
			push!(kw, :threshold => thr)
			startswith(mode, "Mask (≥") && push!(kw, :mask => 1)
			startswith(mode, "Mask (<") && push!(kw, :mask => -1)
		end
	end
	toa = _rs_get(d, "p_toa") == "1" ? _rs_toa_reader(file) : nothing
	rlab, rtag, rwords = _rs_refl_words(_rs_stack_level2(file))
	(_rs_get(d, "p_toa") == "1" && toa === nothing) && error("No MTL found for $(basename(file)): untick $(rlab).")
	if toa !== nothing
		R = [toa(l) for l in layers]                      # each chosen band as reflectance (Float32, NaN = no data)
		O = RS.sp_indices(R[1], R[2], length(R) == 3 ? R[3] : nothing; index = ix, kw...)
		nodata = k -> any(r -> isnan(r.z[k]), R)
	else
		sc = RS.subcube(file; layers = layers)
		b3 = length(layers) == 3 ? view(sc, :, :, 3) : nothing
		O = RS.sp_indices(view(sc, :, :, 1), view(sc, :, :, 2), b3; index = ix, kw...)
		# PIXEL bands (Byte/UInt16) mark no data with DN 0 (RemoteS's own rule, utils.jl _DNZero); DATA
		# bands (a grid stack) with NaN — a 0 there can be a real value.
		A = sc isa GMTimage ? sc.image : sc.z
		np = size(A, 1) * size(A, 2)
		isdn = sc isa GMTimage
		nodata = k -> any(j -> (v = A[k + (j - 1) * np]; isdn ? v == 0 : isnan(v)), 1:size(A, 3))
	end
	# A pixel where any band it takes has no data (outside a satellite scene's swath: a third of a
	# Landsat frame) has no index: NaN in an index grid — never the 0 the formula's guard writes, which
	# painted the whole fill around a scene as "NDVI 0". A mask/class image keeps its 0 there.
	if O isa GMTgrid
		z = O.z
		@inbounds for k in eachindex(z)
			nodata(k) && (z[k] = NaN32)
		end
		O.nodata = NaN
		GMT.setgrdminmax!(O)
		_rs_on_file_geometry!(O, file)                 # the bands' own geometry, so it joins them
	end
	# Each output kind is its own result: a mask must never replace the index grid it came from.
	what_out = isempty(kw) ? "" : haskey(Dict(kw), :classes) ? " classes" :
	           haskey(Dict(kw), :mask) ? " mask $(Dict(kw)[:mask] > 0 ? "≥" : "<") $(Dict(kw)[:threshold])" :
	                                     " ≥ $(Dict(kw)[:threshold])"
	name = "$(ix)$(toa === nothing ? "" : " " * rtag)$(what_out) — $(splitext(basename(file))[1])"
	_rs_deliver(scene, O, name, "RemoteS.$(lowercase(ix))(\"$(basename(file))\", layers=$(layers)" *
	            (toa === nothing ? "" : ", $(rwords) from the MTL") * ")"; flat = true)
	_rs_status(io, "$(name) added.")
	return true
end

# --- True color ----------------------------------------------------------------------------------

function _rs_truecolor(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	file = _rs_file!(io, d, scene)
	if what == "init" || what == "refresh"
		names = _rs_bands(file)
		for (j, (w, c)) in enumerate((("p_r", "red"), ("p_g", "green"), ("p_bl", "blue")))
			_rs_items(io, w, names)
			isempty(names) || _rs_set(io, w, _rs_match(names, c, min(j, length(names)) - 1))
		end
		_rs_status(io, isempty(names) ? "Choose a multi-band file." : "$(length(names)) bands.")
		return true
	end
	what == "compute" || error("unknown request: $what")
	_rs_need_file(file, "multi-band file")
	layers = Int[_rs_idx(d, w) + 1 for w in ("p_r", "p_g", "p_bl")]
	I = RS.truecolor(file; layers = layers, stretch = _rs_on(d, "p_stretch"))
	I isa GMTimage || error("truecolor returned a $(typeof(I)), not an image")
	name = "True color $(layers) — $(splitext(basename(file))[1])"
	_rs_deliver(scene, I, name, "RemoteS.truecolor(\"$(basename(file))\", layers=$(layers))")
	_rs_status(io, "$(name) added.")
	return true
end

# --- Landsat calibration -----------------------------------------------------------------------

# The Quantity list. A LEVEL-2 product's bands are already surface reflectance (SR, scaled UInt16) and
# surface temperature (ST): the top-of-atmosphere quantities cannot be made from them (the atmosphere
# is gone), and the COST model is a correction of LEVEL-1 counts. So a Level-2 file is offered exactly
# what it holds. Same order of decision as RemoteS' parse_mtl: the MTL's LEVEL2 group, else the name.
const _RS_CAL_L1 = ["Radiance at top of atmosphere", "Reflectance at top of atmosphere",
                    "Surface reflectance (COST model)", "Brightness temperature (bands 10, 11)"]
# "Radiance at the surface" = rho_SR * sin(sun elevation) * RADIANCE_MULT / Level-1 REFLECTANCE_MULT, the
# last ratio being Esun/(pi d^2) of the band (what dn2radiance computes on a Level-2 band): a Lambertian
# surface under the full top-of-atmosphere sun, no downward attenuation or sky light.
const _RS_CAL_L2 = ["Surface reflectance", "Radiance at the surface", "Surface temperature (band 10)"]

function _rs_cal_level2(file::String, mtl::String)::Bool
	isempty(file) && return false
	lines = try RS.read_mtl_lines(file, mtl) catch; nothing end
	# A Band cube carries the whole MTL in its own GDAL metadata (`MTL=GROUP = …`, RemoteS'
	# parse_lsat8_file reads it the same way); its file name says nothing about the level.
	lines === nothing && isempty(mtl) && (lines = _rs_cube_mtl_lines(file))
	lines === nothing || return any(l -> strip(l) == "GROUP = LEVEL2_SURFACE_REFLECTANCE_PARAMETERS", lines)
	return occursin(r"_L2S[PR]_|_(SR|ST)_B\d"i, basename(file))
end

# The MTL a cube keeps in its metadata, as lines; `nothing` when the file has none.
function _rs_cube_mtl_lines(file::String)::Union{Nothing,Vector{String}}
	isfile(file) || return nothing
	meta = try
		ds = GMT.Gdal.unsafe_read(file)
		m = GMT.Gdal.GDALGetMetadata(ds.ptr, C_NULL)
		GMT.Gdal.GDALClose(ds.ptr)
		m
	catch
		return nothing
	end
	i = findfirst(s -> startswith(s, "MTL=GROUP ="), meta)
	return i === nothing ? nothing : String.(split(meta[i][5:end], '\n'))
end

function _rs_calibration(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	file = _rs_file!(io, d, scene)
	if what == "init" || what == "refresh"
		l2 = _rs_cal_level2(file, _rs_get(d, "p_mtl"))
		qs = l2 ? _RS_CAL_L2 : _RS_CAL_L1
		cur = _rs_get(d, "p_quantity")
		_rs_items(io, "p_quantity", qs)
		_rs_set(io, "p_quantity", something(findfirst(==(cur), qs), 1) - 1)
		names = _rs_bands(file)
		if length(names) > 1
			_rs_items(io, "p_band", names)
			_rs_enable(io, "p_band", true)
			_rs_status(io, "A cube: pick the band. Its MTL is read from the cube's own metadata.")
		else
			_rs_items(io, "p_band", String["(the band this file holds)"])
			_rs_enable(io, "p_band", false)
			_rs_status(io, isempty(names) ? "Choose a Landsat 8/9 band file (…_B5.TIF) or a Band cube." :
			                                "A single Landsat band: its number and MTL come from the file name.")
		end
		return true
	end
	what == "compute" || error("unknown request: $what")
	_rs_need_file(file, "Landsat band or cube")
	names = _rs_bands(file)
	band = 0
	if length(names) > 1
		lab = names[clamp(_rs_idx(d, "p_band") + 1, 1, length(names))]
		m = match(r"Band\s*(\d+)|^B(\d+)\b", lab)
		m === nothing && error("Band \"$lab\" has no Landsat band number in its description.")
		band = parse(Int, something(m.captures[1], m.captures[2]))
	end
	mtl = _rs_get(d, "p_mtl")
	q = _rs_get(d, "p_quantity")
	if _rs_cal_level2(file, mtl)
		# Level-2: the SR band's own scaling IS the surface reflectance (dn2reflectance applies the Level-2
		# pair, no sun division); an ST band's IS the surface temperature (dn2temperature).
		q in _RS_CAL_L2 || error("A Level-2 band holds surface reflectance and surface temperature only: choose one of those.")
		G, tag = q == _RS_CAL_L2[1] ? (RS.dn2reflectance(file; band = band, mtl = mtl), "Surface reflectance") :
		         q == _RS_CAL_L2[2] ? (RS.dn2radiance(file; band = band, mtl = mtl), "Radiance at the surface") :
		                              (RS.dn2temperature(file; band = band, mtl = mtl), "Surface temperature")
	else
		G, tag = startswith(q, "Radiance")    ? (RS.dn2radiance(file; band = band, mtl = mtl), "Radiance TOA") :
		         startswith(q, "Reflectance") ? (RS.dn2reflectance(file; band = band, mtl = mtl), "Reflectance TOA") :
		         startswith(q, "Surface")     ? (RS.reflectance_surf(file; band = band, mtl = mtl), "Surface reflectance (COST)") :
		                                        (RS.dn2temperature(file; band = band, mtl = mtl), "Brightness temperature")
	end
	G isa GMTgrid || error("got a $(typeof(G)), not a grid")
	_rs_on_file_geometry!(G, file)                     # the band's own geometry, so it joins the band
	name = "$(tag)$(band > 0 ? " B$(band)" : "") — $(splitext(basename(file))[1])"
	_rs_deliver(scene, G, name, "RemoteS $(tag) of \"$(basename(file))\""; flat = true)
	_rs_status(io, "$(name) added.")
	return true
end

# --- Supervised classification ----------------------------------------------------------------

function _rs_classify(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	file = _rs_file!(io, d, scene)
	if what == "init" || what == "refresh"
		n = length(_rs_bands(file))
		_rs_status(io, n == 0 ? "Choose the band cube to classify." :
		           "$(n) bands. Training polygons need a \"class\" attribute (e.g. > Attrib(class=water)).")
		return true
	end
	what == "compute" || error("unknown request: $what")
	_rs_need_file(file, "band cube")
	train = _rs_need_file(_rs_get(d, "p_train"), "training polygons file")
	cube = InteractiveGMT._gmtread(file)
	cube isa GMT.GItype && ndims(cube) == 3 || error("$(basename(file)) is not a multi-band cube")
	depth = round(Int, _rs_num(d, "p_depth", 3.0))
	dens = _rs_num(d, "p_density", 0.1)
	model, classes = RS.train_raster(cube, train; density = dens, max_depth = depth)
	I = RS.classify(cube, model; class_names = classes)
	name = "Classes — $(splitext(basename(file))[1])"
	_rs_deliver(scene, I, name, "RemoteS.classify(\"$(basename(file))\", \"$(basename(train))\")")
	_rs_status(io, "$(name): $(classes).")
	return true
end

# --- Band cube (cut) -----------------------------------------------------------------------------

# The band files, one per line in the dialog (sent ';'-joined).
_rs_cut_names(d::Dict{String,String})::Vector{String} =
	String[String(strip(s)) for s in split(_rs_get(d, "p_names"), ';') if !isempty(strip(s))]

# The reference file whose extent was last put into the Region, per window: a refresh that is not a
# NEW reference file must never overwrite limits the user typed.
const _RS_CUT_REF = Dict{Ptr{Cvoid},String}()

# A box in system `from` as limits in the band files' system (the first band's), when both are known
# and differ; otherwise as it is.
function _rs_cut_in_bands(names::Vector{String}, from::String, b::NTuple{4,Float64})::NTuple{4,Float64}
	isempty(names) && return b
	to = try GMT.getproj(names[1]) catch; "" end
	(isempty(from) || isempty(to) || _same_srs(from, to)) && return b
	return _box_to(from, to, b...)
end

# The four Region boxes, as plain numbers: UTM northings must read 4187985, not 4.187985e6.
function _rs_cut_set_region!(io::IOBuffer, b::NTuple{4,Float64})
	for (w, v) in zip(("p_rg_w", "p_rg_e", "p_rg_s", "p_rg_n"), b)
		r = round(v, digits = 5)
		_rs_set(io, w, r == round(r) && abs(r) < 1e15 ? string(Int64(r)) : string(r))
	end
end

# A raster file's own extent (header only) and system.
# A grid COMPUTED FROM a band file (calibration, a spectral index) comes back on THAT FILE'S geometry --
# its registration, x/y, limits and increments, to the last decimal (SACRED_LAW, derived-from-a-grid
# geometry). RemoteS hands back the same nodes as a GRIDLINE grid at the cell centres (a Landsat band is
# pixel-registered): a different geometry for the same pixels, so the Grid calculator, which joins only
# arrays of one geometry, never offered the product beside the band it came from. The node count is
# checked, never assumed: a disagreement is an error, never a resample.
function _rs_on_file_geometry!(G::GMTgrid, f::String)::GMTgrid
	a = _emp_att(f)
	h = a.hdr                                          # the raster's EDGES (GDAL extent); h[7] is not its registration
	nx, ny = _grid_dims(G)
	(nx, ny) == (a.nx, a.ny) || error("The result is $(nx)x$(ny) but $(basename(f)) is $(a.nx)x$(a.ny): " *
	                                  "it must land on the band's own pixels.")
	# As GMT reads the file itself: PIXEL registration on the extent's edges -- measured on a Landsat C2
	# band, which even declares AREA_OR_POINT=Point and is still read reg=1 on its edges. The band shown
	# in the window carries exactly this geometry, so the product lands on it.
	dx = (h[2] - h[1]) / nx;  dy = (h[4] - h[3]) / ny
	G.x = collect(range(h[1], h[2], length = nx + 1))
	G.y = collect(range(h[3], h[4], length = ny + 1))
	G.range[1:4] = h[1:4]
	G.inc = Float64[dx, dy]
	G.registration = 1
	return G
end

function _rs_file_box(f::String)::Tuple{NTuple{4,Float64},String}
	isfile(f) || error("File not found: $f")
	h = _emp_att(f).hdr
	h[2] > h[1] && h[4] > h[3] || error("Could not read the extent of $(basename(f)).")
	return (h[1], h[2], h[3], h[4]), (try GMT.getproj(f) catch; "" end)
end

# The band files already loaded in this session, in load order, each once: every raster any open
# window read from a file (the provenance log Save Session reads), a .vrt standing for its band files.
# A band file is one whose name ends in a band number ("…_B4", "…_B04_10m", "….B8A") -- the same tail
# `_rs_band_roles` reads; a DEM or a cube loaded beside the bands is not one of them.
function _rs_session_bands()::Vector{String}
	out = String[]
	isband(f::String) = occursin(r"(?:^|[_.\-])B(\d{1,2}|8A)(?:_VCID_\d|_\d+m)?$"i, splitext(basename(f))[1])
	function take(f::String)
		f = String(first(split(f, '?')))
		(isempty(f) || !isfile(f)) && return
		if lowercase(splitext(f)[2]) == ".vrt"
			for s in (try filter(isfile, _vrt_source_files(f)) catch; String[] end)
				isband(s) && !(abspath(s) in abspath.(out)) && push!(out, s)
			end
		elseif isband(f) && !(abspath(f) in abspath.(out))
			push!(out, f)
		end
	end
	for (_, recs) in _SESSION_LOG, r in recs
		r.origin === :file && r.kind in (:basegrid, :dropgrid, :image, :dropimage) && take(r.source)
	end
	for (_, b) in _BANDS_INFO
		take(String(b.path))
	end
	return out
end

# The cube keeps the MTL of its FIRST band file (RS.cutcube reads it there). Landsat bands whose MTL
# cannot be found make a cube that Spectral indices (TOA) and Landsat calibration cannot calibrate: say
# so before the cube is built, and again after. "" when there is nothing to warn about.
function _rs_cut_mtl_warning(names::Vector{String})::String
	any(f -> occursin(r"^L[COTE]0\d_"i, basename(f)), names) || return ""
	RS.read_mtl_lines(names[1]) === nothing || return ""
	return " WARNING: no MTL file (…_MTL.txt) found beside $(basename(names[1])) (the first band): the cube " *
	       "will not carry it, so Landsat calibration and TOA reflectance will not be available on it."
end

function _rs_cut_status(io::IOBuffer, names::Vector{String}, first_open::Bool = false)
	n = length(names)
	hint = first_open ? " Drop band files from Explorer onto the list; right-click it to remove files or add the bands loaded in this session." : ""
	_rs_status(io, (n == 0 ? "Choose the band files of one scene." : "$(n) band file(s).") * hint *
	               (n == 0 ? "" : _rs_cut_mtl_warning(names)))
end

# The box of the drawn rectangle called `name` (the newest one of that name: after a delete, a new
# rectangle can carry an old one's number). Same record `_rs_drawn_rect` reads (gmtvtk_serialize_polys).
function _rs_named_rect(scene::Ptr{Cvoid}, name::String)::NTuple{4,Float64}
	box = nothing
	for line in split(_serialize_polys_raw(scene), '\n'; keepempty = false)
		p = split(line, ';'; limit = 13)
		(length(p) == 13 && p[2] == "1" && p[12] == name) || continue
		xy = [parse.(Float64, split(v, ',')[1:2]) for v in split(p[13], '|'; keepempty = false)]
		isempty(xy) && continue
		xs, ys = first.(xy), last.(xy)
		box = (minimum(xs), maximum(xs), minimum(ys), maximum(ys))
	end
	box === nothing && error("The rectangle \"$name\" is no longer in the window.")
	return box
end

function _rs_cutcube(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	names = _rs_cut_names(d)
	if what == "init"
		# Opened over a .vrt: its band files, all checked, ready to be ticked out. Otherwise, when this
		# session already holds band files, the USER is asked whether to use them or pick files (ask:,
		# the dialog's Load-Bands-style question; "use" comes back as what=session) -- never taken silently.
		wf = String(first(split(_rs_window_file(scene), '?')))
		src = (lowercase(splitext(wf)[2]) == ".vrt" && isfile(wf)) ? filter(isfile, _vrt_source_files(wf)) : String[]
		if !isempty(src)
			_rs_items(io, "p_names", src)
			names = src
		else
			nses = length(_rs_session_bands())
			nses > 0 && println(io, "ask:p_names=", nses)
		end
	end
	if what == "session"
		# The list's right-click "Add the bands loaded in this session": APPENDED (a file already listed
		# stays as it is, checked or not), never a replace of what the user gathered.
		new = filter(f -> !(abspath(f) in abspath.(names)), _rs_session_bands())
		isempty(new) && (_rs_status(io, "No band files loaded in this session that are not already listed."); return true)
		println(io, "add:p_names=", join(new, '\t'))
		_rs_cut_status(io, vcat(names, new))
		return true
	end
	if what == "init" || what == "refresh"
		ref = _rs_get(d, "p_reffile")
		if what == "refresh" && !isempty(ref) && get(_RS_CUT_REF, scene, "") != ref
			b, srs = _rs_file_box(ref)
			_rs_cut_set_region!(io, _rs_cut_in_bands(names, srs, b))
			_RS_CUT_REF[scene] = ref
		end
		_rs_cut_status(io, names, what == "init")
		return true
	end
	if what == "rgrect"
		# picked=<name>: the rectangle "Draw rectangle" just had drawn; else the last one drawn.
		_rs_need_map(scene)
		picked = _rs_get(d, "picked")
		box = isempty(picked) ? _rs_drawn_rect(scene) : _rs_named_rect(scene, picked)
		_rs_cut_set_region!(io, _rs_cut_in_bands(names, _window_srs(scene), box))
		_rs_status(io, "Region set to " * (isempty(picked) ? "the last drawn rectangle." : "$(picked)."))
		return true
	end
	if what == "rgband"
		isempty(names) && error("Choose the band files first.")
		_rs_cut_set_region!(io, _rs_file_box(names[1])[1])
		_rs_status(io, "Region set to the extent of $(basename(names[1])).")
		return true
	end
	what == "compute" || error("unknown request: $what")
	isempty(names) && error("Choose the band files of one scene.")
	save = _rs_get(d, "p_save")
	isempty(save) && error("Choose the output file.")
	# A cube is a GeoTIFF and its name says so: anything not ending in .tif gets .tiff. A name without
	# a folder is NEVER written relative to the session's current folder (that put "cubo3" into the
	# program's own folder): the user is asked WHERE (askdir:), and Build cube runs again from there.
	lowercase(splitext(save)[2]) in (".tif", ".tiff") || (save *= ".tiff")
	if !isabspath(save)
		println(io, "askdir:p_save=compute\t", save)
		_rs_status(io, "Choose the folder where $(save) is saved.")
		return true
	end
	isdir(dirname(save)) || error("The folder $(dirname(save)) does not exist.")
	lim = [_rs_get(d, w) for w in ("p_rg_w", "p_rg_e", "p_rg_s", "p_rg_n")]
	reg = if all(isempty, lim)
		nothing
	else
		v = tryparse.(Float64, lim)
		any(isnothing, v) && error("Give all four Region limits (W, E, S, N), or leave all four empty for the whole scene.")
		(v[2] > v[1] && v[4] > v[3]) || error("The Region must have W < E and S < N.")
		Float64.(v)
	end
	s2 = _rs_get(d, "p_sentinel")
	sent = startswith(s2, "10") ? 10 : startswith(s2, "20") ? 20 : startswith(s2, "60") ? 60 : 0
	RS.cutcube(names = names, region = reg, sentinel2 = sent, save = save)
	isfile(save) || error("cutcube wrote nothing to $save")
	_on_drop(scene, save)			# the ONE open-a-file-into-a-window path
	_rs_set(io, "p_save", save)
	_rs_status(io, "$(save) written ($(length(names)) bands) and opened." * _rs_cut_mtl_warning(names))
	return true
end

# --- MODIS L2 swath to grid ---------------------------------------------------------------------

# Is `path` a Level-2 swath (what "MODIS L2 swath to grid" grids)? By CONTENT, not name: an OB.DAAC
# L2 file says so itself (global processing_level = L2) and carries the swath's navigation_data
# longitude/latitude arrays. A plain netCDF grid, a Level-3 map or an Aquamoto file answers false.
# The variable picked in the netCDF picker for a dropped L2 swath (drop.jl), keyed by the file's
# abspath; the tool's next init/refresh on that file selects it in p_var and forgets it.
const _RS_L2_PICKED = Dict{String,String}()

function _rs_is_l2_swath(path::String)::Bool
	lowercase(splitext(path)[2]) in (".nc", ".nc4", ".h5", ".hdf", ".he5") || return false
	isfile(path) || return false
	s = try GMT.gdalinfo(path) catch; return false end
	s isa AbstractString || return false
	return occursin(r"NC_GLOBAL#processing_level=L2\b", s) &&
	       occursin("navigation_data/longitude", s) && occursin("navigation_data/latitude", s)
end

function _rs_modisl2(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	file = _rs_get(d, "p_file")
	if what == "init" || what == "refresh"
		# A new file fills the arrays AND the increment + region "Grid it" would use on its own
		# (RS.sensor_limits: grid_at_sensor's own estimate). Nothing is gridded until "Grid it".
		vars = (isempty(file) || !isfile(file)) ? String[] : RS.sds_names(file)
		_rs_items(io, "p_var", vars)
		if isempty(vars)
			_rs_status(io, "Choose a MODIS (or other swath) L2 netCDF file.")
			return true
		end
		picked = isempty(file) ? nothing : pop!(_RS_L2_PICKED, abspath(file), nothing)
		k = something((picked === nothing ? nothing : findfirst(==(picked), vars)),
		              findfirst(v -> v in ("sst", "chlor_a"), vars), 1)
		_rs_set(io, "p_var", k - 1)
		note = try
			# ONE increment for x and y, 0.02 degrees as the first choice (the swath's own spacing gives
			# unequal dx/dy); the region is rounded on it, as grid_at_sensor rounds on the increment.
			inc, (W, E, S, N) = RS.sensor_limits(file, vars[k]; quality = _rs_idx(d, "p_quality"), inc = [0.02, 0.02])
			_rs_set(io, "p_inc", string(inc[1]))
			for (w, v) in (("p_rg_w", W), ("p_rg_e", E), ("p_rg_s", S), ("p_rg_n", N))
				_rs_set(io, w, string(round(v, sigdigits = 10)))   # W + n*inc: no -0.21999999999999886 in a box
			end
			" Increment and region are those of the swath of \"$(vars[k])\"; edit them, then press Grid it."
		catch e
			" (Could not estimate the increment and region: $(sprint(showerror, e)))"
		end
		_rs_status(io, "$(length(vars)) arrays in the file." * note)
		return true
	end
	what == "compute" || error("unknown request: $what")
	_rs_need_file(file, "L2 file")
	var = _rs_get(d, "p_var")
	isempty(var) && error("Pick the array to grid.")
	kw = Pair{Symbol,Any}[]
	inc = _rs_get(d, "p_inc")
	isempty(inc) || push!(kw, :inc => RS._inc_arg(String(inc)))
	lims = [_rs_get(d, w) for w in ("p_rg_w", "p_rg_e", "p_rg_s", "p_rg_n")]
	if all(!isempty, lims)
		W, E, S, N = (parse(Float64, x) for x in lims)
		(W < E && S < N) || error("The region must have W < E and S < N.")
		push!(kw, :region => join(lims, '/'))
	elseif any(!isempty, lims)
		error("Give all four limits of the region, or none (then the swath's extent is used).")
	end
	G = RS.grid_at_sensor(file, var; quality = _rs_idx(d, "p_quality"), kw...)
	G isa GMTgrid || error("got a $(typeof(G)), not a grid")
	name = "$(var) — $(splitext(basename(file))[1])"
	_rs_deliver(scene, G, name, "RemoteS.grid_at_sensor(\"$(basename(file))\", \"$(var)\")")
	_rs_status(io, "$(name) gridded and added.")
	return true
end

# --- MODIS scenes (Terra / Aqua) ---------------------------------------------------------------
# The RemoteS gallery's last example, for any date: the MODIS scene footprints a satellite paints in a
# time window, and the scenes that cover a point. The orbit is iGMT's own SGP4 (RS.sat_tracks).

const _RS_NORAD = Dict{String,String}("AQUA" => "27424", "TERRA" => "25994")
# Celestrak's Earth-resources group: checked to carry both TERRA and AQUA (the same URL the Satellite
# orbits dialog lists as "Earth observation — all").
const _RS_CELESTRAK = "https://celestrak.org/NORAD/elements/gp.php?GROUP=resource&FORMAT=tle"

_rs_norad(t::TLE)::String = strip(t.line1[3:7])

# The epoch (JD) as line 1 writes it: cols 19-20 the year (57-99 = 19xx), 21-32 the day of the year
# with its fraction. Read off the text — a satellite's whole history can be thousands of sets.
function _rs_tle_epoch(t::TLE)::Float64
	yy = parse(Int, t.line1[19:20])
	return jd(DateTime(yy < 57 ? 2000 + yy : 1900 + yy)) + parse(Float64, t.line1[21:32]) - 1
end

# --- Space-Track history: the element sets of past dates ----------------------------------------
# Celestrak serves only the CURRENT elements; Space-Track keeps every set ever published (class
# gp_history). Asked by calendar MONTH, one satellite at a time, and every answer is KEPT: one file per
# satellite (<NORAD>.tle, all its sets) plus the months already complete (<NORAD>.months). A month on
# disk is never asked again — Space-Track limits automated use and asks that history be fetched once.
# The current month is not complete: it is asked again at most every 2 h.

const _RS_ST = "www.space-track.org"
const _RS_ST_LOGIN = "https://www.space-track.org/ajaxauth/login"
const _RS_ST_RECENT = Dict{String,Float64}()          # "<NORAD> yyyy-mm" of an incomplete month => time asked

_rs_st_dir()::String = get(ENV, "IGMT_TLE_HISTORY", joinpath(homedir(), ".gmt", "iGMT", "tle_history"))

# application/x-www-form-urlencoded value.
_rs_form(s::String)::String = join((isletter(Char(b)) && b < 0x80) || isdigit(Char(b)) || b in UInt8.(('-', '_', '.', '~')) ?
                                   string(Char(b)) : "%" * uppercase(string(b, base = 16, pad = 2)) for b in codeunits(s))

# Space-Track's session: log in (POST identity/password -> a session cookie), ask, log out. The
# one-request login+query form is deprecated ("Single command deprecated. See API help for cookie use").
function _rs_st_login(user::String, pass::String)::String
	out = IOBuffer()
	r = Downloads.request(_RS_ST_LOGIN; method = "POST", output = out,
	                      input = IOBuffer("identity=$(_rs_form(user))&password=$(_rs_form(pass))"),
	                      headers = ["Content-Type" => "application/x-www-form-urlencoded"])
	txt = String(take!(out))
	(r.status != 200 || occursin("\"Login\":\"Failed\"", txt)) &&
		error("Space-Track refused the login (HTTP $(r.status)): check it in the Accounts tab.")
	ck = String[first(split(v, ';')) for (k, v) in r.headers if lowercase(k) == "set-cookie"]
	isempty(ck) && error("Space-Track accepted the login but gave no session cookie.")
	return join(ck, "; ")
end

function _rs_st_get(url::String, cookie::String)::Tuple{Int,String}
	out = IOBuffer()
	r = Downloads.request(url; output = out, headers = ["Cookie" => cookie])
	return r.status, String(take!(out))
end

# The gp_history sets of `norad` with epochs in each [d0, d1] of `spans`, as TLE text, in ONE session.
function _rs_st_query(norad::String, spans::Vector{Tuple{GMT.Dates.Date,GMT.Dates.Date}},
                      user::String, pass::String)::Vector{String}
	cookie = _rs_st_login(user, pass)
	try
		out = String[]
		for (d0, d1) in spans
			q = "https://www.space-track.org/basicspacedata/query/class/gp_history/NORAD_CAT_ID/$(norad)/EPOCH/" *
			    "$(d0)--$(d1 + GMT.Dates.Day(1))/orderby/EPOCH%20asc/format/tle"
			st, txt = _rs_st_get(q, cookie)
			st == 200 || error("Space-Track answered HTTP $(st): " * first(strip(txt), 200))
			(isempty(strip(txt)) || occursin(r"(?m)^1 ", txt)) ||
				error("Space-Track answered something that is not TLE: " * first(strip(txt), 200))
			push!(out, txt)
		end
		return out
	finally
		try _rs_st_get("https://www.space-track.org/ajaxauth/logout", cookie) catch end
	end
end

# (line1, line2) pairs of a TLE text (2- or 3-line sets).
function _rs_tle_pairs(txt::String)::Vector{Tuple{String,String}}
	ls = [rstrip(l) for l in split(txt, '\n')]
	out = Tuple{String,String}[]
	for i in 1:length(ls) - 1
		startswith(ls[i], "1 ") && startswith(ls[i + 1], "2 ") && push!(out, (String(ls[i]), String(ls[i + 1])))
	end
	return out
end

# Every set on disk for `norad`, after making sure the months around `when` (±3 days) are there.
_rs_st_history(norad::String, when::DateTime, user::String, pass::String)::String =
	_rs_st_history(norad, when - GMT.Dates.Day(3), when + GMT.Dates.Day(3), user, pass)

# ...and for a whole period: the months covering [t0, t1].
function _rs_st_history(norad::String, t0::DateTime, t1::DateTime, user::String, pass::String)::String
	dir = _rs_st_dir();  mkpath(dir)
	ftle, fmon = joinpath(dir, "$(norad).tle"), joinpath(dir, "$(norad).months")
	done = isfile(fmon) ? Set(String.(split(read(fmon, String)))) : Set{String}()
	have = isfile(ftle) ? _rs_tle_pairs(read(ftle, String)) : Tuple{String,String}[]
	seen = Set(p[1] for p in have)
	today = GMT.Dates.Date(RS.now(RS.UTC))
	# The months of [t0, t1] still to ask for: not complete on disk, not in the future, and (the
	# current month) not asked in the last 2 h.
	need = Tuple{GMT.Dates.Date,GMT.Dates.Date}[]
	d = GMT.Dates.firstdayofmonth(GMT.Dates.Date(t0))
	while d <= GMT.Dates.Date(t1)
		d1 = GMT.Dates.lastdayofmonth(d)
		key = GMT.Dates.format(d, "yyyy-mm")
		!(key in done) && d <= today && time() - get(_RS_ST_RECENT, "$(norad) $(key)", -Inf) > 7200.0 &&
			push!(need, (d, d1))
		d = d1 + GMT.Dates.Day(1)
	end
	if !isempty(need)
		(isempty(user) || isempty(pass)) &&
			error("Space-Track history needs your Space-Track login: save it in the Accounts tab.")
		for ((d0, d1), txt) in zip(need, _rs_st_query(norad, need, user, pass))
			for p in _rs_tle_pairs(txt)
				p[1] in seen || (push!(have, p); push!(seen, p[1]))
			end
			key = GMT.Dates.format(d0, "yyyy-mm")
			# Complete = the month ended more than a day ago (late sets of its last day are in).
			d1 < today - GMT.Dates.Day(1) ? push!(done, key) : (_RS_ST_RECENT["$(norad) $(key)"] = time())
		end
		sort!(have, by = p -> _rs_tle_epoch(TLE("", p[1], p[2])))     # by epoch (TERRA's history starts in 1999)
		write(ftle, join(("$(a)\n$(b)" for (a, b) in have), "\n") * "\n")
		write(fmon, join(sort!(collect(done)), "\n") * "\n")
	end
	return isfile(ftle) ? read(ftle, String) : ""
end

# The TLE for `sat` nearest to `when` (JD), from the chosen source, and its epoch.
function _rs_modis_tle(d::Dict{String,String}, sat::String, when::Float64)::Tuple{TLE, Float64}
	t = datetime(when)
	tles, eps = _rs_tle_sets(d, sat, t - GMT.Dates.Day(3), t + GMT.Dates.Day(3))
	k = argmin(abs.(eps .- when))
	return tles[k], eps[k]
end

# Every element set of `sat` the chosen source has for [t0, t1], and their epochs (JD).
function _rs_tle_sets(d::Dict{String,String}, sat::String, t0::DateTime, t1::DateTime)::Tuple{Vector{TLE},Vector{Float64}}
	src = _rs_get(d, "p_tlesrc")
	txt = if startswith(src, "TLE file")
		_rs_need_file(_rs_get(d, "p_tlefile"), "TLE file")
	elseif startswith(src, "Space-Track")
		u, p = _rs_netrc_get(_rs_netrc_path(), _RS_ST)
		_rs_st_history(_RS_NORAD[sat], t0, t1, u, p)
	else
		_tle_fetch(_RS_CELESTRAK)
	end
	tles = filter(t -> _rs_norad(t) == _RS_NORAD[sat], read_tle(txt))
	isempty(tles) && error("No $(sat) (NORAD $(_RS_NORAD[sat])) element set in that source.")
	return tles, Float64[_rs_tle_epoch(t) for t in tles]
end

# The scene files as clickable download links: OB.DAAC's getfile + the file name, the address its own
# Level-2 listing links every file to.
const _RS_OBDAAC = "https://oceandata.sci.gsfc.nasa.gov/getfile/"
# OB.DAAC's file search: the files matching a name pattern, one per line ("No Results Found" when
# none). Asked per granule — a few seconds each for a recent date — where a day's directory page takes
# ~11 s just to be generated. Answers are kept 10 min: a granule not yet processed may appear later.
const _RS_FILESEARCH = "https://oceandata.sci.gsfc.nasa.gov/api/file_search"
const _RS_FOUND = Dict{String,Tuple{Float64,Vector{String}}}()     # search pattern => (time asked, names)
const _RS_FOUND_SECS = 600.0

function _rs_file_search(pattern::String, sensor::String)::Vector{String}
	c = get(_RS_FOUND, pattern, nothing)
	(c !== nothing && time() - c[1] < _RS_FOUND_SECS) && return c[2]
	io = IOBuffer()
	Downloads.download("$(_RS_FILESEARCH)?search=$(pattern)&dtype=L2&sensor=$(sensor)&results_as_file=1", io)
	names = String[strip(l) for l in split(String(take!(io)), '\n') if endswith(strip(l), ".nc")]
	_RS_FOUND[pattern] = (time(), names)
	return names
end

# A computed name -> the name OB.DAAC really gave that granule. The minute is the orbit's; the seconds
# (:00 or :01, the time of the first scan) and NRT vs refined are only known from OB.DAAC itself.
# The refined file is preferred when both exist. Returns (name, how): how = :found, :missing (OB.DAAC
# answered and has no such granule) or :unread (it could not be asked; the name is a guess).
function _rs_resolve_scene(n::String)::Tuple{String,Symbol}
	m = match(r"^(AQUA|TERRA)_MODIS\.(\d{8})T(\d{4})\d\d\.L2\.([A-Z0-9]+)\.", n)
	m === nothing && return n, :unread
	sat, ymd, hm, prod = m[1], m[2], m[3], m[4]
	got = try
		_rs_file_search("$(sat)_MODIS.$(ymd)T$(hm)*.L2.$(prod).*", lowercase(sat))
	catch
		return n, :unread
	end
	hits = filter(h -> occursin(Regex("^$(sat)_MODIS\\.$(ymd)T$(hm)\\d\\d\\.L2\\.$(prod)\\.(NRT\\.)?nc\$"), h), got)
	isempty(hits) && return n, :missing
	k = findfirst(h -> !occursin(".NRT.", h), hits)
	return hits[k === nothing ? 1 : k], :found
end

# The MODIS scenes runs' progress: the app's determinate progress dialog (message in its body, not in
# its title bar), 0..100. It replaces the dialog's generic busy notice as soon as Julia has the call.
_rs_prog_show(label::String) = ccall(_fn(:gmtvtk_progress_show_async), Cint, (Cint, Cstring), Cint(100), label)
_rs_prog(v::Int, label::String) = ccall(_fn(:gmtvtk_progress_status), Cvoid, (Cint, Cstring), Cint(v), label)
_rs_prog_close() = ccall(_fn(:gmtvtk_progress_close), Cvoid, ())

# The found panel, right-justified: a link per granule OB.DAAC has; one it lacks is left out (counted
# for the status line). An unchecked guess (OB.DAAC unreachable) is shown, marked. `p0` = the progress
# already spent; the answers fill the rest of the bar, one step per granule, with the seconds waited
# ticking in the message so a slow answer never looks like a hang.
function _rs_scene_links(names::Vector{String}, p0::Int = -1)::Tuple{String,Int,Int}
	rows = String[];  nmiss = 0;  nunread = 0
	n = length(names);  done = Ref(0);  t0 = time()
	msg() = "Asking OB.DAAC for the file names: $(done[]) of $(n) answered ($(round(Int, time() - t0)) s)"
	one(x) = (r = _rs_resolve_scene(x); done[] += 1; r)
	# All granules asked at once: the wait is the slowest answer, not the sum of them. The bar is moved
	# by THIS task only (the one inside the dialog's button handler), polling the count: a progress call
	# runs Qt's event loop, and from the request tasks or an @async ticker it entered that loop on other
	# task stacks while this one sat suspended inside Qt's dispatch (see _hls_pmap, RemoteS/hls.jl).
	jobs = @async asyncmap(one, names; ntasks = 8)
	if p0 >= 0 && n > 0
		while !istaskdone(jobs)
			_rs_prog(p0 + round(Int, (100 - p0) * done[] / n), msg())
			sleep(0.25)
		end
	end
	res = try
		fetch(jobs)
	catch e
		e isa TaskFailedException ? throw(e.task.exception) : rethrow()
	end
	for (r, how) in res
		if how === :found
			push!(rows, "<a href=\"$(_RS_OBDAAC)$(r)\">$(_RS_OBDAAC)$(r)</a>")
		elseif how === :missing
			nmiss += 1
		else
			nunread += 1;  push!(rows, "(unchecked) <a href=\"$(_RS_OBDAAC)$(r)\">$(_RS_OBDAAC)$(r)</a>")
		end
	end
	return isempty(rows) ? "" : "<div align=\"right\">" * join(rows, "<br>") * "</div>", nmiss, nunread
end

# --- Region tab: every scene over a rectangle in a period, as a download script ------------------
# NASA's CMR granule search does the spatial and day/night selection on its side, from each file's own
# footprint: only the region's files come back (a month of Terra SST over Iberia: 0.7 s), exact names,
# no orbit and no orbital elements involved. OB.DAAC files each product in two collections, the
# reprocessed one and the near-real-time one; both are asked and the reprocessed file wins.

const _RS_CMR = "https://cmr.earthdata.nasa.gov/search/granules.json"
# The Region tab's sensors — those of the Oceancolor dialog — as (Satellite combo text, CMR collection
# stem, products). Collection = stem * "_" * product [* "_NRT"]; verified in CMR 2026-09-28. OLCI has
# no thermal bands (no SST) and is taken at its reduced resolution (ERR, 1.2 km), as Oceancolor does.
const _RS_CMR_SENSORS = Tuple{String,String,Vector{String}}[
	("Aqua (MODIS)",       "MODISA_L2",       ["SST", "OC"]),
	("Terra (MODIS)",      "MODIST_L2",       ["SST", "OC"]),
	("Suomi-NPP (VIIRS)",  "VIIRSN_L2",       ["SST", "OC"]),
	("NOAA-20 (VIIRS)",    "VIIRSJ1_L2",      ["SST", "OC"]),
	("Sentinel-3A (OLCI)", "OLCIS3A_L2_ERR",  ["OC"]),
	("Sentinel-3B (OLCI)", "OLCIS3B_L2_ERR",  ["OC"]),
]
_rs_cmr_collection(stem::String, prod::String, nrt::Bool)::String = stem * "_" * prod * (nrt ? "_NRT" : "")

# Every granule name of `coll` over the box in [t0, t1], paged 2000 at a time (CMR-Search-After).
function _rs_cmr_names(coll::String, W::Float64, E::Float64, S::Float64, N::Float64,
                       t0::String, t1::String, dn::String)::Vector{String}
	url = "$(_RS_CMR)?short_name=$(coll)&bounding_box=$(W),$(S),$(E),$(N)&temporal=$(t0),$(t1)&page_size=2000" *
	      (isempty(dn) ? "" : "&day_night_flag=$(dn)")
	names = String[];  after = ""
	while true
		out = IOBuffer()
		r = Downloads.request(url; output = out, headers = isempty(after) ? Pair{String,String}[] : ["CMR-Search-After" => after])
		r.status == 200 || error("NASA's CMR answered HTTP $(r.status) for $(coll).")
		page = String[m.captures[1] for m in eachmatch(r"\"producer_granule_id\":\"([^\"]+)\"", String(take!(out)))]
		append!(names, page)
		nxt = [v for (k, v) in r.headers if lowercase(k) == "cmr-search-after"]
		(length(page) < 2000 || isempty(nxt)) && break
		after = nxt[1]
	end
	return names
end

# One OB.DAAC file to `path`, logged in with the Earthdata entry of .netrc: getfile redirects to
# urs.earthdata.nasa.gov, and curl answers it from the netrc there (what wget --auth-no-challenge
# does in the scripts), with the session cookie kept along the redirect chain. Written to a ".part"
# file and checked to be netCDF/HDF5 before it takes the name: a refused login sends back a web page.
# `kind = :zip` (SWOT's river and lake shapefiles, swot.jl) checks for a zip archive instead.
# `machine`/`who`: the .netrc entry the server's login is read from (AVISO+ for SWOT L3, swot.jl); curl
# answers any host's HTTP Basic challenge from its own entry.
function _rs_download(url::String, path::String; kind::Symbol = :netcdf, machine::String = _RS_URS,
                      who::String = "Earthdata")::Nothing
	nrc = _rs_netrc_path()
	u, p = _rs_netrc_get(nrc, machine)
	(isempty(u) || isempty(p)) && error("Downloading needs your $(who) login: save it in the Accounts tab.")
	C = Downloads.Curl
	dl = Downloads.Downloader()
	dl.easy_hook = (easy, info) -> begin
		C.setopt(easy, C.CURLOPT_NETRC, C.CURL_NETRC_OPTIONAL)
		C.setopt(easy, C.CURLOPT_NETRC_FILE, nrc)
		C.setopt(easy, C.CURLOPT_COOKIEFILE, "")
		C.setopt(easy, C.CURLOPT_UNRESTRICTED_AUTH, 1)
	end
	part = path * ".part";  tl = Ref(0.0)
	prog(total, now) = (time() - tl[] > 0.25 && total > 0) &&
		(tl[] = time(); _rs_prog(round(Int, 100 * now / total),
		                         "Downloading $(basename(path)): $(round(now / 2^20, digits = 1)) of $(round(total / 2^20, digits = 1)) MB"))
	try
		Downloads.download(url, part; downloader = dl, progress = prog)
		head = open(io -> read(io, 4), part)
		if kind === :zip
			head == UInt8[0x50, 0x4b, 0x03, 0x04] ||
				error("The server did not send a zip file (a refused Earthdata login sends a web page): check the login in the Accounts tab.")
		else
			(head == UInt8[0x89, 0x48, 0x44, 0x46] || head[1:3] == UInt8[0x43, 0x44, 0x46]) ||
				error("OB.DAAC did not send a netCDF file (a refused Earthdata login sends a web page): check the login in the Accounts tab.")
		end
		mv(part, path; force = true)
	finally
		isfile(part) && rm(part; force = true)
	end
	return nothing
end

# The script's download line, in the form of the user's own geta.bat.
function _rs_wget_line(name::String, user::String, pass::String)::String
	if Sys.iswindows()
		q(s) = "\"" * replace(s, "%" => "%%") * "\""
		return "wget -nc --waitretry=5 --retry-on-http-error=429 --user=$(q(user)) --password=$(q(pass)) --auth-no-challenge=on $(_RS_OBDAAC)$(name)"
	end
	sq(s) = "'" * replace(s, "'" => "'\\''") * "'"
	return "wget -nc --waitretry=5 --retry-on-http-error=429 --user=$(sq(user)) --password=$(sq(pass)) --auth-no-challenge=on $(_RS_OBDAAC)$(name)"
end

function _rs_region_run(d::Dict{String,String}, io::IOBuffer)::Bool
	W, E, S, N = (_rs_num(d, k, NaN) for k in ("p_rg_w", "p_rg_e", "p_rg_s", "p_rg_n"))
	any(isnan, (W, E, S, N)) && error("Give the four limits of the region.")
	(W < E && S < N) || error("The region must have W < E and S < N.")
	day0 = GMT.Dates.Date(DateTime(_rs_get(d, "p_rg_from")))
	day1 = GMT.Dates.Date(DateTime(_rs_get(d, "p_rg_to")))
	day0 <= day1 || error("The period ends before it starts.")
	script = _rs_get(d, "p_rg_script")          # empty: the script opens in a text window instead
	eu, ep = _rs_netrc_get(_rs_netrc_path(), _RS_URS)
	(isempty(eu) || isempty(ep)) && error("The script needs your Earthdata login: save it in the Accounts tab.")
	prod = startswith(_rs_get(d, "p_rg_product"), "Chlor") ? "OC" : "SST"
	lab = _rs_get(d, "p_rg_sat", "Aqua (MODIS)")
	k = findfirst(t -> t[1] == lab, _RS_CMR_SENSORS)
	k === nothing && error("Unknown satellite \"$(lab)\".")
	sat, stem, prods = _RS_CMR_SENSORS[k]
	prod in prods || error("$(sat) has no $(prod) product (OLCI has no thermal bands): choose Chlorophyll-a.")
	w = _rs_get(d, "p_rg_daynight")
	dn = startswith(w, "Day") ? "day" : startswith(w, "Night") ? "night" : ""
	t0, t1 = "$(day0)T00:00:00Z", "$(day1)T23:59:59Z"

	_rs_prog(20, "Asking NASA's CMR for the $(sat) $(prod) scenes over the region…")
	got = asyncmap(nrt -> _rs_cmr_names(_rs_cmr_collection(stem, prod, nrt), W, E, S, N, t0, t1, dn), (false, true))
	_rs_prog(90, "Writing the script…")
	# One file per scene: the reprocessed one when both exist (the NRT name is the same with ".NRT").
	byscene = Dict{String,String}()
	for n in Iterators.flatten(got)
		key = replace(n, ".NRT.nc" => ".nc")
		old = get(byscene, key, "")
		(isempty(old) || (occursin(".NRT.", old) && !occursin(".NRT.", n))) && (byscene[key] = n)
	end
	names = sort!(collect(values(byscene)), rev = true)

	head = Sys.iswindows() ? "@echo off" : "#!/bin/sh"
	lines = vcat(head, String[_rs_wget_line(n, eu, ep) for n in names])
	if isempty(script)
		# No file named: the whole script in a text window (tabs = new lines on the wire), saved from there.
		println(io, "editor:", Sys.iswindows() ? "getmodis.bat" : "getmodis.sh", "=", join(lines, '\t'))
		where = "shown in the text window: save it from there"
	else
		eol = Sys.iswindows() ? "\r\n" : "\n"
		write(script, join(lines, eol) * eol)
		Sys.iswindows() || chmod(script, 0o755)
		where = "written to $(script)"
	end
	_rs_status(io, "$(length(names)) $(sat) $(prod) scene(s) over $(W)/$(E)/$(S)/$(N), $(day0) to $(day1), $(where).")
	return true
end


function _rs_links_note(nmiss::Int, nunread::Int)::String
	s = nmiss > 0 ? " $(nmiss) not (yet) at OB.DAAC: not processed yet, or no ocean in it." : ""
	nunread > 0 && (s *= " $(nunread) unchecked: OB.DAAC could not be reached, so their seconds (:00/:01) are a guess.")
	return s
end

function _rs_modis_when(d::Dict{String,String})::DateTime
	s = _rs_get(d, "p_start")
	isempty(s) && return RS.now(RS.UTC)
	return DateTime(s)
end

# --- the NASA Earthdata account (OB.DAAC downloads) ---------------------------------------------
# Kept where curl, wget and GDAL look for it: the "machine urs.earthdata.nasa.gov" entry of ~/.netrc
# ($NETRC names another file). Every other entry of the file is kept as it is.

const _RS_URS = "urs.earthdata.nasa.gov"

_rs_netrc_path()::String = get(ENV, "NETRC", joinpath(homedir(), ".netrc"))

# The file as entries: (machine, [key => value, ...]); "default" is the machine name of a default entry.
function _rs_netrc_read(path::String)::Vector{Tuple{String, Vector{Pair{String,String}}}}
	out = Tuple{String, Vector{Pair{String,String}}}[]
	isfile(path) || return out
	tok = split(read(path, String))
	i = 1
	while i <= length(tok)
		t = tok[i]
		if t == "macdef"
			error("$(path) holds a macdef, which this dialog cannot rewrite safely; edit the file by hand.")
		elseif t == "machine" && i < length(tok)
			push!(out, (String(tok[i + 1]), Pair{String,String}[]));  i += 2
		elseif t == "default"
			push!(out, ("default", Pair{String,String}[]));  i += 1
		elseif !isempty(out) && i < length(tok)
			push!(out[end][2], String(t) => String(tok[i + 1]));  i += 2
		else
			i += 1
		end
	end
	return out
end

function _rs_netrc_get(path::String, machine::String)::Tuple{String,String}
	for (m, kv) in _rs_netrc_read(path)
		m == machine || continue
		d = Dict{String,String}(kv)
		return get(d, "login", ""), get(d, "password", "")
	end
	return "", ""
end

function _rs_netrc_set!(path::String, machine::String, login::String, pass::String)
	(isempty(login) || isempty(pass)) && error("Give both the login and the password.")
	any(isspace, login * pass) && error("A .netrc login or password cannot contain spaces.")
	ents = _rs_netrc_read(path)
	k = findfirst(e -> e[1] == machine, ents)
	if k === nothing
		# Before a "default" entry: it matches any machine, so one after it would never be reached.
		kd = findfirst(e -> e[1] == "default", ents)
		insert!(ents, kd === nothing ? length(ents) + 1 : kd, (machine, Pair{String,String}[]))
		k = kd === nothing ? length(ents) : kd
	end
	kv = filter(p -> !(p.first in ("login", "password")), ents[k][2])
	ents[k] = (machine, vcat(["login" => login, "password" => pass], kv))
	io = IOBuffer()
	for (m, kv) in ents
		println(io, m == "default" ? "default" : "machine $m")
		for (a, b) in kv
			println(io, "    ", a, " ", b)
		end
	end
	write(path, take!(io))
	Sys.iswindows() || chmod(path, 0o600)      # curl refuses a netrc others can read
	return nothing
end

function _rs_modisscenes(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	sat = uppercase(_rs_get(d, "p_sat", "AQUA"))
	haskey(_RS_NORAD, sat) || (sat = "AQUA")
	src = _rs_get(d, "p_tlesrc")
	byfile = startswith(src, "TLE file")
	# The two accounts of the Accounts tab, each one entry of ~/.netrc: (widget prefix, machine, name).
	accts = (("p_ed", "lbl_ed_where", _RS_URS, "Earthdata"), ("p_st", "lbl_st_where", _RS_ST, "Space-Track"))
	if what == "savelogin" || what == "savest"
		pre, _, mach, nm = accts[what == "savelogin" ? 1 : 2]
		f = _rs_netrc_path()
		_rs_netrc_set!(f, mach, _rs_get(d, pre * "_user"), _rs_get(d, pre * "_pass"))
		_rs_status(io, "$(nm) login saved in $(f) (machine $(mach)).")
		return true
	end
	if what == "download"
		url, path = _rs_get(d, "dl_url"), _rs_get(d, "dl_path")
		(isempty(url) || isempty(path)) && error("No file to download.")
		_rs_prog_show("Downloading $(basename(path))…")
		try
			_rs_download(url, path)
		finally
			_rs_prog_close()
		end
		_rs_status(io, "Downloaded $(path) ($(round(filesize(path) / 2^20, digits = 1)) MB).")
		return true
	end
	if what == "rgwindow" || (what == "init" && !_rs_empty(scene))
		what == "rgwindow" && _rs_need_map(scene)		# an empty window's frame is a placeholder, not a region
		st = _scene_state(scene)
		if haskey(st, "x0") && st["x1"] > st["x0"] && st["y1"] > st["y0"]
			for (w, k) in (("p_rg_w", "x0"), ("p_rg_e", "x1"), ("p_rg_s", "y0"), ("p_rg_n", "y1"))
				_rs_set(io, w, string(round(Float64(st[k]), digits = 4)))
			end
		elseif what == "rgwindow"
			error("The window shows nothing yet: type the limits.")
		end
		what == "rgwindow" && return true
	end
	if what == "init"
		# The Region tab opens on the last complete month. Its script box stays as the .ui has it: empty
		# means "show the script in a text window".
		m1 = GMT.Dates.firstdayofmonth(GMT.Dates.Date(RS.now(RS.UTC))) - GMT.Dates.Day(1)
		_rs_set(io, "p_rg_from", "$(GMT.Dates.firstdayofmonth(m1))T00:00:00")
		_rs_set(io, "p_rg_to", "$(m1)T00:00:00")
		f = _rs_netrc_path()
		for (pre, lbl, mach, _) in accts
			u, p, why = try
				(_rs_netrc_get(f, mach)..., isfile(f) ? "" : "  (the file does not exist yet)")
			catch e
				("", "", "  — cannot read it: " * sprint(showerror, e))
			end
			_rs_set(io, pre * "_user", u);  _rs_set(io, pre * "_pass", p)
			_rs_label(io, lbl, "Saved in $(f) as machine $(mach)$(why)")
		end
	end
	if what == "init" || what == "refresh"
		_rs_enable(io, "p_tlefile", byfile);  _rs_enable(io, "browse_p_tlefile", byfile)
		what == "init" && _rs_set(io, "p_start", GMT.Dates.format(floor(RS.now(RS.UTC), Minute(5)), "yyyy-mm-ddTHH:MM:SS"))
		what == "init" && _rs_status(io, "Elements are good for a few days around their epoch: for a past date use \"Space-Track history\" (login in the Accounts tab) or a TLE file; the set nearest the date is taken.")
		return true
	end
	what == "region" || what == "scenes" || what == "find" || error("unknown request: $what")
	_rs_prog_show(what == "region" ? "Asking NASA's CMR for the scenes over the region…" :
	              byfile ? "Reading the TLE file…" : startswith(src, "Space-Track") ?
	              "Reading the $(sat) element history (Space-Track, or the copy already on disk)…" :
	              "Reading the orbital elements from Celestrak…")
	try
		return _rs_modis_run(scene, d, io, what, sat)
	finally
		_rs_prog_close()
	end
end

# "scenes" and "find", under the progress dialog _rs_modisscenes put up: elements 0-10, orbit 10-30,
# the OB.DAAC names 30-100.
function _rs_modis_run(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer, what::String, sat::String)::Bool
	what == "region" && return _rs_region_run(d, io)   # its own Satellite list
	when = _rs_modis_when(d)
	tle, ep = _rs_modis_tle(d, sat, jd(when))
	_rs_prog(10, "Propagating the $(sat) orbit…")
	age = round(abs(jd(when) - ep), digits = 1)
	agemsg = "TLE epoch $(GMT.Dates.format(datetime(ep), "yyyy-mm-dd HH:MM")) UTC, $(age) days from the requested time" *
	         (age > 15 ? " — too far: positions may be off by tens of km." : ".")
	if what == "scenes"
		mins = _rs_num(d, "p_minutes", 10.0)
		mins < 5 && error("The window must be at least 5 minutes (one MODIS scene).")
		D = RS.sat_tracks(tle_obj = tle, start = when, stop = when + Minute(round(Int, mins)), tiles = true, sat = sat)
		isempty(D) && error("No complete scene in that time window.")
		# An empty window gets a map to draw on: a blank canvas over the scenes, and its coastline
		# through the Geography menu's own door. A window with content keeps its frame (vector law).
		if _rs_empty(scene)
			W, E = minimum(minimum(view(s.data, :, 1)) for s in D), maximum(maximum(view(s.data, :, 1)) for s in D)
			S, N = minimum(minimum(view(s.data, :, 2)) for s in D), maximum(maximum(view(s.data, :, 2)) for s in D)
			W, E, S, N = max(W - 5, -180.0), min(E + 5, 180.0), max(S - 5, -90.0), min(N + 5, 90.0)
			_blank_canvas(scene, W, E, S, N, true, "$(sat) MODIS scenes")
			_on_geography(scene, "coast/i/$W/$E/$S/$N")
		end
		nm = "$(sat) scenes $(GMT.Dates.format(when, "yyyy-mm-dd HH:MM"))+$(round(Int, mins))m"
		_add_dataset_to_scene(scene, D, nm; noConvertToPoints = true, forceMode = :lines)
		html, nmiss, nunread = _rs_scene_links(String[s.header for s in D], 30)
		_rs_set(io, "p_found", html)
		_rs_status(io, "$(length(D)) scene(s) drawn.$(_rs_links_note(nmiss, nunread)) $(agemsg)")
		return true
	end
	what == "find" || error("unknown request: $what")
	lon, lat = _rs_num(d, "p_lon", NaN), _rs_num(d, "p_lat", NaN)
	(isnan(lon) || isnan(lat)) && error("Give the point's longitude and latitude.")
	days = round(Int, _rs_num(d, "p_days", -2.0))
	dn = _rs_get(d, "p_daynight")
	kw = Pair{Symbol,Any}[]
	startswith(dn, "Day") && push!(kw, :day => true)
	startswith(dn, "Night") && push!(kw, :night => true)
	push!(kw, startswith(_rs_get(d, "p_product"), "Chlor") ? (:oc => true) : (:sst => true))
	_rs_prog(10, "Propagating the $(sat) orbit over $(abs(days)) day(s) and finding the passes over the point…")
	sc = RS.findscenes(lon, lat; start = when, sat = sat, duration = days, tle = tle, kw...)
	names = sc === nothing ? String[] : sc
	html, nmiss, nunread = _rs_scene_links(names, 30)
	_rs_set(io, "p_found", html)
	_rs_status(io, isempty(names) ? "No $(sat) scene covers ($(lon), $(lat)) in that period. $(agemsg)" :
	                                "$(length(names)) scene(s) cover ($(lon), $(lat)).$(_rs_links_note(nmiss, nunread)) $(agemsg)")
	return true
end

# --- HLS time series (Harmonized Landsat Sentinel-2) -------------------------------------------
# RS.hls_series (or RS.s2_series, Sentinel-2 at 10 m from Earth Search) over a lon/lat box and a
# period: every clear date's index grid, read box-only from the COGs. HLS needs the Earthdata login
# of the Account tab; Earth Search needs none.

# The index list, in this order; the text of each is the Spectral indices dialog's own.
const _RS_HLS_INDICES = ["NDVI", "EVI", "SAVI", "MSAVI", "NDMI", "NDWI", "MNDWI", "NBRI", "NDREI1", "NDREI2", "RGB",
                         "NIR", "SWIR", "TEMPERATURE"]
# The one-band entries' text (not indices: the band itself, per date).
const _RS_HLS_BAND_TEXT = Dict{String,String}(
	"NIR"         => "NIR — Near-infrared reflectance (L30 band 5, S30 band 8A)",
	"SWIR"        => "SWIR — Short-wave infrared 1 reflectance, 1.61 µm (L30 band 6, S30 band 11)",
	"TEMPERATURE" => "Temperature — Brightness temperature, °C (Landsat TIRS band 10: L30 dates only)")
const _RS_HLS_PRODUCTS = [["L30", "S30"], ["L30"], ["S30"], ["S2"]]      # p_products, by index; "S2" = Earth Search
_rs_hls_s2(d::Dict{String,String})::Bool = _rs_idx(d, "p_products") == 3

function _rs_index_text(ix::String)::String
	k = findfirst(e -> e[1] == ix, _RS_INDICES)
	return k === nothing ? ix : _RS_INDICES[k][2]
end

# A box in the window's own units -> lon/lat (HLS is searched and cut in degrees). An unreferenced
# window is taken to be in degrees already, and must look like it.
function _rs_lonlat_box(scene::Ptr{Cvoid}, W::Float64, E::Float64, S::Float64, N::Float64)::NTuple{4,Float64}
	src = _window_srs(scene)
	(isempty(src) || _project_is_geog(src)) || return _box_to(src, _LONLAT, W, E, S, N)
	(-360 <= W < E <= 360 && -90 <= S < N <= 90) ||
		error("The window has no coordinate system and its limits ($W/$E/$S/$N) are not longitudes/latitudes.")
	return (W, E, S, N)
end

# The last rectangle drawn in the window (Draw > Rectangle), as W/E/S/N in the window's units.
function _rs_drawn_rect(scene::Ptr{Cvoid})::NTuple{4,Float64}
	box = nothing
	for line in split(_serialize_polys_raw(scene), '\n'; keepempty = false)
		p = split(line, ';'; limit = 13)
		(length(p) == 13 && p[2] == "1") || continue
		xy = [parse.(Float64, split(v, ',')[1:2]) for v in split(p[13], '|'; keepempty = false)]
		isempty(xy) && continue
		xs, ys = first.(xy), last.(xy)
		box = (minimum(xs), maximum(xs), minimum(ys), maximum(ys))
	end
	box === nothing && error("The window has no drawn rectangle: draw one (Draw > Rectangle) over the area first.")
	return box
end

function _rs_set_region!(io::IOBuffer, b::NTuple{4,Float64})
	for (w, v) in zip(("p_rg_w", "p_rg_e", "p_rg_s", "p_rg_n"), b)
		_rs_set(io, w, string(round(v, digits = 5)))
	end
end

# what=geocode, any tool: the place typed in p_place -> its box in p_rg_w/e/s/n (the shared setter
# above), and the name the service matched in the status line, so a wrong match is seen at once.
function _rs_geocode!(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	g = _geocode_place(_rs_get(d, "p_place"))
	_GEOCODE_LAST[scene] = (g.name, g.box)
	_rs_set_region!(io, g.box)
	W, E, S, N = g.box
	_rs_status(io, "$(g.name): $(round(W, digits = 4))/$(round(E, digits = 4))/$(round(S, digits = 4))/$(round(N, digits = 4))")
	return true
end

# Tools > Geocoder: the dialog of its own. what=geocode is answered by the router; what=geoplot draws
# the region (named for the place found, when the boxes still hold its box) on a map.
function _rs_geocoder(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	what in ("init", "refresh") && return true
	what == "geoplot" || error("unknown request: $what")
	W, E, S, N = _s1_box(d)
	nm, b = get(_GEOCODE_LAST, scene, ("", (NaN, NaN, NaN, NaN)))
	same = !isempty(nm) && all(abs.((W, E, S, N) .- b) .< 1e-4)
	name = same ? nm : "Region $(W)/$(E)/$(S)/$(N)"
	_geocode_plot_box!(scene, W, E, S, N, name)
	return true
end

# One small function per request: Julia compiles a whole method on its first call, so with every
# request in one function, OPENING the dialog paid the JIT of all of them.
function _rs_hls(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	what = _rs_get(d, "what")
	what == "init"      && return _rs_hls_init(scene, d, io)
	what == "refresh"   && return _rs_hls_refresh(scene, d, io)
	what == "rgwindow"  && return _rs_hls_rgwindow(scene, io)
	what == "rgrect"    && return _rs_hls_rgrect(scene, io)
	what == "rgpoly"    && return _rs_hls_rgpoly(scene, d, io)
	what == "savelogin" && return _rs_hls_savelogin(d, io)
	# Behind an inference barrier: a plain call made inference walk into hls_series and the GDAL reads
	# while compiling THIS function, i.e. on the dialog's first init (~2.5 s of it).
	what == "compute"   && return Base.inferencebarrier(_rs_hls_compute)(scene, d, io)::Bool
	error("unknown request: $what")
end

_rs_hls_index(d::Dict{String,String})::String = _RS_HLS_INDICES[clamp(_rs_idx(d, "p_index") + 1, 1, length(_RS_HLS_INDICES))]

# The window's box, when it shows something: (W, E, S, N) in its own units, else nothing.
function _rs_window_box(scene::Ptr{Cvoid})
	st = _scene_state(scene)
	(haskey(st, "x0") && st["x1"] > st["x0"] && st["y1"] > st["y0"]) || return nothing
	return (Float64(st["x0"]), Float64(st["x1"]), Float64(st["y0"]), Float64(st["y1"]))
end

function _rs_hls_init(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	_rs_items(io, "p_index", String[n == "RGB" ? "RGB — True color image (automatic histogram stretch)" :
	                                haskey(_RS_HLS_BAND_TEXT, n) ? _RS_HLS_BAND_TEXT[n] : "$(n) — $(_rs_index_text(n))"
	                                for n in _RS_HLS_INDICES])
	_rs_set(io, "p_index", 0)
	f = _rs_netrc_path()
	u, p, why = try
		(_rs_netrc_get(f, _RS_URS)..., isfile(f) ? "" : "  (the file does not exist yet)")
	catch e
		("", "", "  — cannot read it: " * sprint(showerror, e))
	end
	_rs_set(io, "p_ed_user", u);  _rs_set(io, "p_ed_pass", p)
	_rs_label(io, "lbl_ed_where", "Saved in $(f) as machine $(_RS_URS)$(why)")
	today = GMT.Dates.Date(RS.now(RS.UTC))
	_rs_set(io, "p_from", "$(today - GMT.Dates.Day(90))T00:00:00")
	_rs_set(io, "p_to", "$(today)T00:00:00")
	if !_rs_empty(scene)
		b = _rs_window_box(scene)
		b === nothing || try _rs_set_region!(io, _rs_lonlat_box(scene, b...)) catch end
	else
		# No map to take a region from: the one this tool last ran on.
		b = _rs_hls_last_region()
		b === nothing || _rs_set_region!(io, b)
	end
	return _rs_hls_status(d, io)
end

# THE DEFAULT REGION the dialog opens on over an empty window, kept in ~/.gmt/iGMT.ini (gmtvtk_setting_get/_set, the file every
# iGMT preference lives in) as "W/E/S/N" in degrees. Read at open; NEVER written by a run (the default
# area is the user's own setting).
const _RS_HLS_REGION_KEY = "remotes/hls_region"

function _rs_hls_last_region()::Union{NTuple{4,Float64},Nothing}
	buf = Vector{UInt8}(undef, 256)
	n = ccall(_fn(:gmtvtk_setting_get), Cint, (Cstring, Ptr{UInt8}, Cint), _RS_HLS_REGION_KEY, buf, Cint(length(buf)))
	n <= 0 && return nothing
	v = tryparse.(Float64, split(String(buf[1:n]), '/'))
	(length(v) == 4 && !any(isnothing, v)) || return nothing
	W, E, S, N = Float64.(v)
	(W < E && S < N) || return nothing
	return (W, E, S, N)
end


function _rs_hls_status(d::Dict{String,String}, io::IOBuffer; pre::String = "")::Bool
	ix = _rs_hls_index(d)
	u, p = _rs_netrc_get(_rs_netrc_path(), _RS_URS)
	roles = RS._HLS_INDEX[ix]
	if _rs_hls_s2(d)
		if !all(r -> haskey(RS._ES_BANDS20, r), roles)
			_rs_status(io, pre * "Sentinel-2 has no thermal band: Temperature needs HLS (L30 + S30, or L30).")
			return true
		end
		res = all(r -> haskey(RS._ES_BANDS10, r), roles) ? "10 m" : "20 m"
		_rs_status(io, pre * "$(ix) takes $(join(roles, ", ")): Sentinel-2 L2A at $(res), from Earth Search (no login needed).")
		return true
	end
	s2only = !all(r -> haskey(RS._HLS_BANDS["L30"], r), roles)
	l30only = !all(r -> haskey(RS._HLS_BANDS["S30"], r), roles)
	msg = "$(ix) takes $(join(roles, ", "))." *
	      (s2only ? " Landsat has no red-edge bands: only the Sentinel-2 (S30) dates are used." : "") *
	      (l30only ? " Sentinel-2 has no thermal band: only the Landsat (L30) dates are used." : "")
	(isempty(u) || isempty(p)) &&
		(msg *= " Reading HLS needs your NASA Earthdata login: save it in the Account tab.")
	_rs_status(io, pre * msg)
	return true
end

# An empty window has no limits of its own: its frame is a placeholder (0/1/0/1), never a region.
_rs_need_map(scene::Ptr{Cvoid}) = _rs_empty(scene) &&
	error("The window has no map yet: open one first (File > Base Map…, or a grid or image of the area), or type the limits.")

function _rs_hls_rgwindow(scene::Ptr{Cvoid}, io::IOBuffer)::Bool
	_rs_need_map(scene)
	b = _rs_window_box(scene)
	b === nothing && error("The window shows nothing yet: type the limits, or draw a rectangle over a map.")
	_rs_set_region!(io, _rs_lonlat_box(scene, b...))
	_rs_set(io, "p_poly", "")					# a box chosen: the field polygon is no longer the working area
	_rs_status(io, "Region set to the window's limits.")
	return true
end

# what=rgrect for a scene-search dialog searched in degrees (Landsat, Sentinel-2): the rectangle a
# "Draw rectangle" button (drawrect_rgrect) just had drawn on the window — over its base map, a Tiles
# Tool mosaic, a grid — or else the last one drawn, as a lon/lat Region whatever the window's CRS.
function _rs_rgrect_lonlat!(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	_rs_need_map(scene)
	picked = _rs_get(d, "picked")
	box = isempty(picked) ? _rs_drawn_rect(scene) : _rs_named_rect(scene, picked)
	_rs_set_region!(io, _rs_lonlat_box(scene, box...))
	_rs_status(io, "Region set to " * (isempty(picked) ? "the last drawn rectangle." : "$(picked)."))
	return true
end

function _rs_hls_rgrect(scene::Ptr{Cvoid}, io::IOBuffer)::Bool
	_rs_need_map(scene)
	_rs_set_region!(io, _rs_lonlat_box(scene, _rs_drawn_rect(scene)...))
	_rs_set(io, "p_poly", "")
	_rs_status(io, "Region set to the drawn rectangle.")
	return true
end

# --- the field polygon: the working area when the Field polygon box is not empty -------------------
# The box holds a polygon FILE (GeoJSON, shapefile, GMT table…) or the Scene Objects NAME of a closed
# polygon already in the window — a drawn one (Draw > Polygon / Rectangle / Circle) or an imported
# one. "Pick in window" (pickline_rgpoly) writes the name of the one clicked; the ... button a file.
# Answers the polygons as closed lon/lat rings (RS._hls_rings) and a few words naming them.
function _rs_hls_poly(scene::Ptr{Cvoid}, src::String)::Tuple{Vector{Matrix{Float64}},String}
	if isfile(src)
		# A KMZ is a zipped KML: GDAL's KML driver opens only the KML inside it, through /vsizip/
		# (the plain name comes back as an EMPTY dataset, not an error).
		D = _gmtread(lowercase(splitext(src)[2]) == ".kmz" ? "/vsizip/" * src : src)
		(D isa GMTdataset || D isa Vector{<:GMTdataset}) ||
			error("\"$(basename(src))\" is not a vector file: the field polygon must be a polygon (GeoJSON, shapefile, GMT table…).")
		rings = RS._hls_rings(D)
		# An EMPTY window gets the polygon on screen: the same door a vector file opened into an empty
		# window goes through (File > Open, a drop) -- framed on its own box, with its Scene Objects row.
		if _rs_empty(scene)
			_drop_into(scene, D, basename(src); promote = true, source = src)
			# A polygon whose CRS is known stands on a bare window: its menu offers "Get me a background"
			# (the Tiles Tool on its lon/lat box, the covering tiles selected, the anchor on its centre).
			d1 = D isa GMTdataset ? D : D[1]
			if !isempty(d1.proj4) || !isempty(d1.wkt)
				b = RS._hls_work_region(Float64[], rings)
				ccall(_fn(:gmtvtk_overlay_set_background_box_h), Cint,
				      (Ptr{Cvoid}, Cstring, Cdouble, Cdouble, Cdouble, Cdouble), scene, basename(src), b[1], b[2], b[3], b[4])
			end
		end
		return rings, "\"$(basename(src))\"" * (length(rings) > 1 ? " ($(length(rings)) polygons)" : "")
	end
	# A name in the window. Drawn polygons first, then imported vectors: the order the click pick
	# (vectorPickFire) resolves a name in.
	Ds = _poly_layer(scene, src)
	isempty(Ds) && (Ds = _overlay_layer(scene, src))
	isempty(Ds) && error("No polygon file and no polygon in the window called \"$src\".")
	wsrs = _window_srs(scene)
	rings = Matrix{Float64}[]
	for D in Ds
		M = Matrix{Float64}(D.data[:, 1:2])
		(size(M, 1) >= 4 && M[1, :] == M[end, :]) ||
			error("\"$src\" is a line, not a closed polygon: pick a polygon (Draw > Polygon, or an imported polygon).")
		(isempty(wsrs) || _project_is_geog(wsrs)) || (M = _vector_xy_project(M, wsrs, _LONLAT))
		push!(rings, M)
	end
	return RS._hls_rings(rings), "\"$src\" of the window"
end

# The polygon's box into the four limits, and a line saying which polygon is the working area.
function _rs_hls_poly_show!(io::IOBuffer, rings::Vector{Matrix{Float64}}, what::String)::String
	b = RS._hls_work_region(Float64[], rings)
	_rs_set_region!(io, (b[1], b[2], b[3], b[4]))
	return "Working area: the field polygon $(what); the limits are its bounding box."
end

# The pickline_rgpoly answer: picked=<the Scene Objects name of the line clicked>.
function _rs_hls_rgpoly(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	nm = _rs_get(d, "picked")
	rings, what = _rs_hls_poly(scene, nm)
	_rs_set(io, "p_poly", nm)
	_rs_status(io, _rs_hls_poly_show!(io, rings, what))
	return true
end

# A change of a `refresh` widget: the index's bands, and the field polygon when one is named.
function _rs_hls_refresh(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	src = strip(_rs_get(d, "p_poly"))
	isempty(src) && return _rs_hls_status(d, io)
	rings, what = _rs_hls_poly(scene, String(src))
	return _rs_hls_status(d, io; pre = _rs_hls_poly_show!(io, rings, what) * " ")
end

function _rs_hls_savelogin(d::Dict{String,String}, io::IOBuffer)::Bool		# the .netrc entry MODIS scenes and SWOT save too
	f = _rs_netrc_path()
	_rs_netrc_set!(f, _RS_URS, _rs_get(d, "p_ed_user"), _rs_get(d, "p_ed_pass"))
	_rs_status(io, "Earthdata login saved in $(f) (machine $(_RS_URS)).")
	return true
end

# Requests already delivered: request key -> (window, dataset name). See the repeat check below.
const _RS_HLS_DONE = Dict{Tuple,Tuple{Ptr{Cvoid},String}}()

# "Get the series".
function _rs_hls_compute(scene::Ptr{Cvoid}, d::Dict{String,String}, io::IOBuffer)::Bool
	ix = _rs_hls_index(d)
	prods = _RS_HLS_PRODUCTS[clamp(_rs_idx(d, "p_products") + 1, 1, length(_RS_HLS_PRODUCTS))]
	# The field polygon, when named, IS the working area: the limits become its box, whatever they read.
	psrc = String(strip(_rs_get(d, "p_poly")))
	rings = Matrix{Float64}[]
	if !isempty(psrc)
		rings, pwhat = _rs_hls_poly(scene, psrc)
		_rs_hls_poly_show!(io, rings, pwhat)
		b = RS._hls_work_region(Float64[], rings)
		d["p_rg_w"], d["p_rg_e"], d["p_rg_s"], d["p_rg_n"] = string.(b)
	end
	W, E, S, N = (_rs_num(d, w, NaN) for w in ("p_rg_w", "p_rg_e", "p_rg_s", "p_rg_n"))
	any(isnan, (W, E, S, N)) && error("Give the four limits of the region (degrees).")
	(W < E && S < N) || error("The region must have W < E and S < N.")
	(-180 <= W && E <= 180 && -90 <= S && N <= 90) || error("The region must be in longitudes -180..180 and latitudes -90..90.")
	# The default region in iGMT.ini is the USER'S and never written by a run (user's order, 2026-12-09:
	# a polygon run overwrote it with the polygon's box, over and over).
	from, to = first(_rs_get(d, "p_from"), 10), first(_rs_get(d, "p_to"), 10)
	# Empty: the cube and the series stay in memory. A folder: cube.nc + series.csv in it. A file name: the
	# cube (.nc when no extension) + <name>_series.csv. A name without a folder is NEVER written relative to
	# the session's current folder: the user is asked WHERE (askdir:), and the series runs again from there.
	save = String(strip(_rs_get(d, "p_save")))
	if !isempty(save) && !isabspath(save)
		println(io, "askdir:p_save=compute\t", save)
		_rs_status(io, "Choose the folder where $(save) is saved.")
		return true
	end
	cubef, csvf = RS._hls_save_paths(save)
	s2 = _rs_hls_s2(d)
	# A REPEATED REQUEST IS NEVER DOWNLOADED AGAIN (user's order, 2026-12-10). The same request (same
	# source, index, products, area, dates, cloud and clear limits, polygon) as one whose dataset is still
	# on screen in an open window is refused, naming that dataset. Where it is saved does not make it a
	# different dataset.
	rkey = (s2, ix, s2 ? "" : string(prods), W, E, S, N, from, to, _rs_get(d, "p_maxcloud"), _rs_get(d, "p_minclear"), psrc)
	have = get(_RS_HLS_DONE, rkey, nothing)
	if have !== nothing
		hs, hn = have
		if any(o -> o[2] == hn, get(_SCENE_OBJS, hs, ()))
			error("Dataset already present: \"$(hn)\"$(hs == scene ? "" : " (in another window)"). The request was not repeated.")
		end
		delete!(_RS_HLS_DONE, rkey)				# that dataset was removed / its window closed
	end
	src = s2 ? "Sentinel-2" : "HLS"				# names the grids, the cube and the recipe
	fn  = s2 ? "s2_series" : "hls_series"
	_rs_prog_show("Searching for $(src) $(ix) dates over the region…")
	r = try
		mc, mn = _rs_num(d, "p_maxcloud", 80.0), _rs_num(d, "p_minclear", 80.0) / 100
		pr = (pc, m) -> _rs_prog(pc, m)
		pg = isempty(rings) ? nothing : rings
		s2 ? RS.s2_series([W, E, S, N]; from = from, to = to, index = ix, maxcloud = mc, minclear = mn, polygon = pg,
		                  save = save, progress = pr) :
		     RS.hls_series([W, E, S, N]; from = from, to = to, index = ix, products = prods, maxcloud = mc,
		                   minclear = mn, polygon = pg, save = save, progress = pr)
	catch e
		_rs_prog_close()
		# A COG GDAL could not open: the diagnosis window (the whole call, two live tests, how to repeat it
		# by hand) before the dialog's own error box — "GDAL could not open …" alone left nothing to go on.
		ge = _gdal_open_error(e)
		ge === nothing || _gdal_open_report!(scene, ge)
		rethrow()
	end
	# The bar stays up until the last date is in the window (SACRED_LAW.md, No-dead-time law): adding 73
	# grids takes tens of seconds, and a window frozen with no notice after the bar closed looks dead.
	try
		# The series as text: one line per date (tabs = new lines on the wire).
		rgb = (ix == "RGB")							# true colour: one image per date, no index mean
		rows = [rgb ? "date        product  clear" : "date        product  mean $(ix)  clear"]
		for (t, p, m, c) in zip(r.time, r.product, r.mean, r.clear)
			push!(rows, rgb ? "$(GMT.Dates.Date(t))  $(p)      $(round(Int, 100 * c)) %" :
			      "$(GMT.Dates.Date(t))  $(p)      $(lpad(rpad(string(round(m, digits = 4)), m < 0 ? 7 : 6, '0'), 8))  $(round(Int, 100 * c)) %")
		end
		_rs_set(io, "p_series", join(rows, '\t'))
		series = "$(ix) $(src) $(r.tile) $(GMT.Dates.Date(first(r.time)))…$(GMT.Dates.Date(last(r.time)))"
		# Another request that came back with THE SAME DATASET (same index, tile and dates — a different cloud
		# limit, say) is that dataset again: never a second element under its name, which would also take
		# over the first one's cube state.
		any(o -> o[2] == series, get(_SCENE_OBJS, scene, ())) &&
			error("Dataset already present: \"$(series)\". It was not added again" *
			      (isempty(csvf) ? "." : "; $(rgb ? csvf : cubef) was written."))
		_RS_HLS_DONE[rkey] = (scene, series)		# a repeat of this request is refused while it is on screen
		where = isempty(csvf) ? "kept in memory" :
		        rgb ? "series written to $(csvf)" : "written to $(cubef), series to $(csvf)"
		if rgb
			# THE DATES AS ONE ELEMENT stepped by the cube layer slider, like an index cube: one image (the
			# first date) on screen, each slider step uploads the next date's pixels into it in place
			# (`_open_ram_image_series!`). The same slider is Make movie's layer source, so the series can be
			# saved as a movie. Its handle offers "Cube layers…" to reopen the slider.
			ng = length(r.grids)
			imgs = GMTimage[G for G in r.grids]
			labels = ["$(GMT.Dates.Date(t)) $(p)" for (t, p) in zip(r.time, r.product)]
			_rs_prog(99, "Opening the series ($(ng) dates)…")
			pcall = isempty(rings) ? "" : isfile(psrc) ? ", polygon=gmtread(\"$(psrc)\")" : ", polygon=<the window's polygon \"$(psrc)\">"
			_rs_deliver(scene, imgs[1], series, "RemoteS.$(fn)([$W, $E, $S, $N]; from=\"$from\", to=\"$to\", index=\"$ix\"$(pcall))")
			_open_ram_image_series!(scene, imgs, labels, series)
			GC.@preserve series _on_cube_slider(scene, Base.unsafe_convert(Cstring, series))
			# …and its series (the clear share per date) travels with it, as with an index cube
			ts, pv, mv, cv = r.time, r.product, r.mean, r.clear
			_set_src_table!(scene, series, _SrcTable("Time series ($(ng) dates)", r.series,
			                Float64.(GMT.Dates.datetime2unix.(ts)), [2],
			                path -> RS._hls_write_series_csv(path, ts, pv, mv, cv, "RGB")))
			_rs_status(io, "$(ng) clear date(s) on tile $(r.tile) in \"$(series)\", one date per layer of its slider; $(where).")		else
			nl = size(r.cube.z, 3)
			_rs_prog(99, "Opening the cube ($(nl) dates)…")
			# THE CUBE, one layer per date, straight from memory (nothing is read back from a file): into an
			# empty window as its base, else an extra cube element made what the window shows. Its slider
			# opens now — the cube was made to be stepped through.
			if _rs_empty(scene)
				_open_ram_cube!(scene, r.cube, series, true)
				_unshade_grid!(scene, "")				# "" = the window's base: the cube just opened
			else
				_open_ram_cube!(scene, r.cube, series, false)
				_adopt_derived!(scene, series, _cube_layer_view(r.cube, 1))
				_unshade_grid!(scene, series)
				# Through the cube's own "Cube layers…" door (`_on_cube_slider`), as its Scene Objects menu.
				GC.@preserve series _on_cube_slider(scene, Base.unsafe_convert(Cstring, series))
			end
			# THE SERIES TRAVELS WITH THE CUBE: a row of its own under the cube's group in Scene Objects, held in
			# memory (Show table / Plot in the X,Y tool / Save as) — the only copy when nothing went to disk.
			ts, pv, mv, cv = r.time, r.product, r.mean, r.clear
			_set_src_table!(scene, series, _SrcTable("Time series ($(nl) dates)", r.series, Float64.(GMT.Dates.datetime2unix.(ts)), [2, 3],
			                path -> RS._hls_write_series_csv(path, ts, pv, mv, cv, String(ix))))
			_rs_status(io, "$(nl) clear date(s) on tile $(r.tile) in the cube \"$(series)\", $(where); the cube is open.")
		end
	finally
		_rs_prog_close()						# the ONE close: the bar stayed up while the dates were added
	end
	return true
end

# --- the callback ------------------------------------------------------------------------------

const _RS_TOOLS = Dict{String,Function}(
	"indices" => _rs_indices, "truecolor" => _rs_truecolor, "calibration" => _rs_calibration,
	"classify" => _rs_classify, "cutcube" => _rs_cutcube, "modisl2" => _rs_modisl2,
	"modisscenes" => _rs_modisscenes, "hls" => _rs_hls, "swot" => _rs_swot, "s1" => _rs_s1, "s2" => _rs_s2, "landsat" => _rs_landsat,
	"s1orbits" => _rs_s1orbits, "mbmesh" => _rs_mbmesh, "sphmodel" => _rs_sphmodel, "geocoder" => _rs_geocoder)

function _on_remotes(scene::Ptr{Cvoid}, params::Cstring, out::Ptr{UInt8}, cap::Cint)::Cint
	tool = ""
	try
		d = _sat_kv(unsafe_string(params))
		tool = _rs_get(d, "tool")
		f = get(_RS_TOOLS, tool, nothing)
		f === nothing && error("unknown Remote sensing tool: \"$tool\"")
		_rs_get(d, "what") in ("init", "refresh") || warm_wait("remotes")
		io = IOBuffer()
		# what=geocode is answered HERE, once, for every tool: a dialog with p_place + run_geocode gets
		# its region from a place name without a line of its own (geocode.jl).
		_rs_get(d, "what") == "geocode" ? _rs_geocode!(scene, d, io) : f(scene, d, io)
		ans = String(take!(io))
		# Never a silently cut answer (a download script missing its last lines looks complete).
		sizeof(ans) < cap || error("The answer ($(sizeof(ans)) bytes) does not fit the dialog's $(cap)-byte buffer.")
		_sat_reply(out, cap, ans)
		return Cint(1)
	catch e
		try; _tool_failed(scene, "Remote sensing" * (isempty(tool) ? "" : " ($tool)"), e); catch; end
		_sat_reply(out, cap, sprint(showerror, e))
		return Cint(0)
	end
end

# JIT warm-up while a dialog is being filled in: the index engine, the tree and the orbit path.
function _remotes_warm()
	a = rand(Float32, 8, 8);  b = rand(Float32, 8, 8)
	RS.ndvi(a, b);  RS.evi(a, b, a)
	RS.predict(RS.fit_tree([0.1 0.2; 0.8 0.9], UInt8[1, 2]), [0.5 0.5])
	precompile(_on_remotes, (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Cint))
	return nothing
end

function _register_remotes()
	fptr = @cfunction((s, p, o, n) -> Base.invokelatest(_on_remotes, s, p, o, n)::Cint,
	                  Cint, (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Cint))
	ccall(_fn(:gmtvtk_set_remotes_callback), Cvoid, (Ptr{Cvoid},), fptr)
	warm_register("remotes", _remotes_warm)
end
