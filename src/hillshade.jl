# hillshade.jl — View > "Illumination (Hillshade)…": port of Mirone's src_figs/shading_params.m,
# the little window with the astrolabe azimuth dial + the elevation quarter-circle that picks the
# GMT illumination model and its light vector.
#
# The C++ dialog is HillshadeDialog (70_window.cpp); it is hand-built (not a .ui) because its two
# main controls are CUSTOM PAINTED, DRAGGABLE widgets — the astrolabe dial (one red hand for a plain
# azimuth, three R/G/B hands for the false-colour model) and the quarter-circle elevation hand —
# exactly Mirone's axes1/axes2 lines.
#
# Mirone's 3 (Peucker), 5 (Manip Raster) and 6 (ESRI hillshade) are DROPPED by request. The models
# that remain are RENUMBERED CONTINUOUSLY — Mirone's numbering had holes once those entries went, and
# a toolbar that reads 1 2 4 7 8 is nonsense. This program's OWN looks (1, 5, 6, 7) are numbered into
# the same sequence. Mirone's own number is noted only where one exists, so the two programs can still
# be compared:
#
#   1  VTK (PBR)                   a C++ look (VTK render path) — NEVER REACHES JULIA  -> C++ look
#   2  GMT grdgradient classic     -A<azim> -Nt  (+ -M when the grid is geographic)   -> intensity  (Mirone 1)
#   3  GMT grdgradient Lambertian  -Es<azim>/<elev>  (GMT's own module, not a port)   -> intensity  (Mirone 2)
#   4  Lambertian with lighting    -E<azim>/<elev>+a<amb>+d<diff>+p<spec>+s<shine>    -> intensity  (Mirone 4)
#   5  Hillshade (grdimage)        a C++ look — NEVER REACHES JULIA                   -> C++ look
#   6  Hillshade (Lambert)         a C++ look — NEVER REACHES JULIA                   -> C++ look
#   7  Shade (PBR)                 a C++ look — NEVER REACHES JULIA                   -> C++ look
#   8  False colour                three azimuths -> R,G,B                            -> new IMAGE  (Mirone 7)
#   9  Dynamic Range Compression   GMT.kovesi (ppdrc) -> new GRID, then illuminated as 2 (Mirone 8)
#  10  Remove illumination                                                            -> clear      (Mirone 9)
#
# 1, 5, 6 AND 7 ARE NOT PORTS. They are the looks the Shading dock offers, whose reflectance is
# computed in C++ from the surface itself (`applyReliefShade` / `applyPBRShade`, 40_shading.cpp) or by
# VTK's own render path, rather than as a GMT grid. The dialog applies them by calling
# `sceneSetReliefLook` — the very function the dock's checkboxes call — so each look has ONE
# implementation reachable from both (SACRED_LAW.md), and the dock may lose its boxes later without
# the methods going with them. Nothing for those four arrives here.
#
# 1 and 7 are the dock's SINGLE "Shade (PBR)" box split into the two things it actually is: VTK's own
# PBR render path on a 3-D surface (1), and the CPU Cook-Torrance bake that imitates it per flat-image
# pixel (7). They share the flag `litBake`; the GEOMETRY is what tells them apart, so each method sets
# that too, through the one `sceneSetShadedImage2D` the dock's "Shaded image (2-D)" box calls.
#
# WHERE THE INTENSITY GOES. Models 2/3/4/9 produce a per-node REFLECTANCE grid, exactly what
# Mirone hands to mex_illuminate. mex_illuminate IS GMT_illuminate, which iGMT already owns as
# `gmtIlluminate` (40_shading.cpp) — the one HSV modulator every shade in this program ends in. So
# the grid is pushed down (gmtvtk_set_shade_intensity_h) and the shade engine uses it INSTEAD of the
# intensity it would derive from the surface normal; the modulation itself is untouched, shared, one
# function (SACRED_LAW: same operation, same function).
#
# Models 8 and 9 do not modulate — they make a new variable, so they follow the derived-variable
# display law: a new, descriptively named handle in the SAME window, checked, source unchecked.
#
# The false colour keeps BOTH of Mirone's algorithms (its two radio buttons): the grdgradient one and
# the "Old algorithm", which is `shade_manip_raster` (mirone.m) — the same maths dropped method 5 was
# built on, but it stays HERE because it is the false colour's own second flavour, and with it stay
# its two inputs, the elevation and the Amp factor.

# ---------------------------------------------------------------------------------------------
# GMT grdgradient classic: the directional derivative, atan-normalized (-Nt), which is the intensity
# grdimage's -I wants. Mirone adds -M whenever the grid is geographic (mirone.m ImageIllum), which is
# GMT6's f=:g. Shared by model 2, by each of the false colour's three azimuths, and by model 9 (DRC).
function _hs_classic(G::GMTgrid, azim::Float64)
	kw = Dict{Symbol,Any}(:A => azim, :N => "t")
	_isgeographic(G) && (kw[:f] = :g)
	return GMT.grdgradient(_hs_lend(G); kw...)
end

# HAND A GMT MODULE A GRID IT MAY SCRIBBLE ON, NEVER THE CALLER'S OWN.
# `GMT.grdgradient(G)` writes back into G.z: the buffer comes out REORDERED while `G.layout` still
# says what it said before, so the grid silently stops matching its own label. Measured on
# @earth_relief_30m read "TRB": after one grdgradient the same `_zmat(G)` differs from itself by
# 10370.5, and model 3 — which reads through `_zmat`, correctly — then computes a reflectance that is
# off by 1.89 on a quantity that lives in (-1, 1). So running model 2 CORRUPTED THE GRID and model 3
# (and the false-colour path, and anything else reading the grid afterwards) was the victim.
# It is the grid memory-layout law's own failure mode — a buffer and its layout code parting company —
# arriving from outside, so it is caught at the one door every module call in this file goes through.
_hs_lend(G::GMTgrid) = deepcopy(G)

# ---------------------------------------------------------------------------------------------
# Push a per-node reflectance to the viewer. Layout is the grid's own: column-major R[ix*ny + iy],
# the same the surface z uses (see view_grid), so no transposition happens anywhere.
#
# `side` names WHICH surface the reflectance was computed from, because an Aquamoto tsunami layer has
# two of them: 0 = the window's only surface, and in Aquamoto the WATER (the live stage); 1 = the
# Aquamoto LAND (the static bathymetry). A window that shows one grid only ever uses side 0.
function _hs_push(scene::Ptr{Cvoid}, R::Matrix{Float32}, x0::Float64, x1::Float64,
                  y0::Float64, y1::Float64, model::Int, side::Int=0)
	ny, nx = size(R)
	ccall(_fn(:gmtvtk_set_shade_intensity_h), Cvoid,
	      (Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cint),
	      scene, R, Cint(nx), Cint(ny), x0, x1, y0, y1, Cint(model), Cint(side))
	return nothing
end

# …the same push AIMED BY NAME: the reflectance of the grid called `name` lands in THAT grid's own
# slot (an extra's own, or the base's), and nowhere else. The Illumination tool's plain-grid path uses
# it, because it knows which grid it lit — resolving "the active layer" at the instant of the push let
# a light meant for one grid land on the tsunami tank. An empty `R` clears that grid's light.
function _hs_push_named(scene::Ptr{Cvoid}, name::AbstractString, R::Matrix{Float32}, x0::Float64,
                        x1::Float64, y0::Float64, y1::Float64, model::Int)
	ny, nx = size(R)
	GC.@preserve R ccall(_fn(:gmtvtk_set_shade_intensity_named_h), Cvoid,
	      (Ptr{Cvoid}, Cstring, Ptr{Cfloat}, Cint, Cint, Cdouble, Cdouble, Cdouble, Cdouble, Cint),
	      scene, String(name), isempty(R) ? C_NULL : pointer(R), Cint(nx), Cint(ny), x0, x1, y0, y1, Cint(model))
	return nothing
end

# THE reflectance: one illumination model + its dialog parameters -> a per-node intensity for the
# grid handed in. EVERY illuminated surface comes through here -- a plain grid, and EACH of an
# Aquamoto layer's two surfaces (the live stage the water stands on, the static bathymetry the land
# stands on). That is what keeps a tsunami's wet and dry halves lit by their own relief instead of
# by one of them twice; see `_aqua_illuminate!` (aquamoto.jl). Models 8 (false colour) and 9 (ppdrc)
# are NOT reflectances -- they build a new variable and are handled by the caller; 9 then arrives
# here with its derived grid and is illuminated as model 2, exactly as Mirone does it.
_hs_reflectance(G::GMTgrid, model::Int, d::Dict{String,String})::Matrix{Float32} =
	_hs_reflectance_rng(G, model, d)[1]

# …and the same thing WITH the box the reflectance actually covers (see `_hs_reframe`). Every caller
# that hands the array on to the viewer must use this one: the array and its range are one answer.
function _hs_reflectance_rng(G::GMTgrid, model::Int,
                             d::Dict{String,String})::Tuple{Matrix{Float32},NTuple{4,Float64}}
	num(key, dflt) = (v = _get(d, key); isempty(v) ? dflt : parse(Float64, v))
	azim = mod(num("azim", 0.0), 360.0)        # mirone.m: luz.azim = rem(luz.azim, 360)
	elev = num("elev", 30.0)
	if model == 2 || model == 9
		g = _hs_classic(G, azim)
		return _hs_reframe(G, _hs_f32(g), g), (G.range[1], G.range[2], G.range[3], G.range[4])
	elseif model == 3
		# GMT's OWN simple Lambertian, `-Es<azim>/<elev>` — what the model is advertised to be, and
		# what it now runs. It was a hand-written port that skipped GMT's final [-0.95, 0.95] rescale;
		# without that rescale the raw cosine deviation is tiny (std 0.027 against method 1's 0.33), so
		# the model barely illuminated at all, and with the port's replacement normalisation — a
		# deviation-over-sigma atan, which IS grdgradient's -Nt — it came out as a copy of method 1.
		# GMT owns this algorithm; call it.
		g = GMT.grdgradient(_hs_lend(G); E = "s$(azim)/$(elev)")
		return _hs_reframe(G, _hs_f32(g), g), (G.range[1], G.range[2], G.range[3], G.range[4])
	elseif model == 4
		# GMT's FULL Lambertian takes the angle as a ZENITH, not an elevation: grdgradient.c does
		# `if (Ctrl->E.mode == 3) Ctrl->E.elevation = 90 - Ctrl->E.elevation;` before building the
		# light vector, so what reaches the sun is the complement of what is typed. Measured on a
		# plane tilted 30 deg: the reflectance peaked at elev 30 when a real sun peaks at 90-30 = 60.
		# Pre-complementing here cancels GMT's own flip and the dialog's number means elevation again.
		g = GMT.grdgradient(_hs_lend(G); E = "$(azim)/$(90.0 - elev)+a$(num("ambient", 0.55))" *
		                                     "+d$(num("diffuse", 0.6))+p$(num("specular", 0.4))" *
		                                     "+s$(num("shine", 10.0))")
		return _hs_reframe(G, _hs_f32(g), g), (G.range[1], G.range[2], G.range[3], G.range[4])
	end
	error("unknown illumination model: $model")
end

# One grid, one side, pushed. The bbox is the grid's OWN range (the viewer samples the reflectance by
# world position), so a caller never has to know how the two sides line up.
# THE method declaration that follows a model push. A pushed reflectance is data; the look that
# consumes it is a choice, and choices are made in exactly one place (`sceneSetReliefLook`, reached
# through this export). RL_HillGrdimage = 3 is the shade a GMT-computed intensity is consumed by;
# `keepModel = 1` so declaring it does not discard the model just handed over.
# `side` aims the declaration at ONE Aquamoto surface (0 water, 1 land); -1, the default, is the whole
# window. Same act either way, so it is the same export with the side spelled out — never a second
# setter for the tsunami case.
_hs_declare_look(scene::Ptr{Cvoid}, side::Int = -1) =
	ccall(_fn(:gmtvtk_set_relief_look_side_h), Cvoid, (Ptr{Cvoid}, Cint, Cint, Cint),
	      scene, Cint(3), Cint(1), Cint(side))

# ---------------------------------------------------------------------------------------------
# ILLUMINATION METHODS 2/3/4 ON A VOLUME (an Earth model, a cube's volume). The window shows a STACK OF
# MAPS: each slice plane, and each face of a cube block, is a map of the model's values. A map is lit from
# its own relief -- so GMT's reflectance (the SAME `_hs_reflectance_rng` a plain grid goes through, never a
# second implementation) is computed for EVERY node plane of the model, one per fixed axis, and the viewer
# lights each slice from the plane it stands on. The value field is the relief, in the plane's own node
# steps and scaled by the model's value span, exactly as the viewer's own slice normals read it
# (88_volume.cpp volumeSliceNormals), so every method sees the same slope on a slice that the Shading dock's
# light does. Handing GMT the 3-D model itself is what failed ("matrix is empty": grdgradient takes a map).
_hs_is_volume(G) = G isa GMTgrid && ndims(G.z) == 3

function _hs_volume_shade!(scene::Ptr{Cvoid}, name::AbstractString, G::GMTgrid, model::Int, d::Dict{String,String})
	nx, ny, nz = length(G.x), length(G.y), size(G.z, 3)
	(startswith(G.layout, "BR") && length(G.z) == nx * ny * nz) ||
		error("Illumination of a volume needs its nodes x-fastest, south first; this one is laid out \"$(G.layout)\"")
	V = reshape(vec(G.z), nx, ny, nz)
	fin = Float64[x for x in view(V, 1:max(1, length(V) ÷ 50000):length(V)) if isfinite(x)]
	isempty(fin) && error("Illumination of a volume: the model has no finite values")
	sort!(fin)
	span = fin[clamp(round(Int, 0.99 * length(fin)), 1, length(fin))] - fin[clamp(round(Int, 0.01 * length(fin)), 1, length(fin))]
	span > 0 || (span = 1.0)
	# one plane, lit: `P[iw, iu]` is the value field over the plane, in node steps (u, w = its free axes)
	function lit(P::AbstractMatrix)
		nw, nu = size(P)
		Gp = GMT.mat2grid(Float32.(P) .* Float32(0.25 * max(nu, nw) / span); x = collect(1.0:nu), y = collect(1.0:nw))
		R, _ = _hs_reflectance_rng(Gp, model, d)
		size(R) == (nw, nu) || error("Illumination of a volume: a $(nu)x$(nw) slice came back as $(size(R))")
		return R
	end
	out = [zeros(Float32, nx, ny, nz) for _ in 1:3]      # one reflectance cube per fixed axis, x fastest
	for k in 1:nz; out[3][:, :, k] = permutedims(lit(permutedims(V[:, :, k]))); end
	for j in 1:ny; out[2][:, j, :] = permutedims(lit(permutedims(V[:, j, :]))); end
	for i in 1:nx; out[1][i, :, :] = permutedims(lit(permutedims(V[i, :, :]))); end
	for a in 0:2
		ok = GC.@preserve out ccall(_fn(:gmtvtk_volume_shade_h), Cint, (Ptr{Cvoid}, Cstring, Cint, Ptr{Cfloat}, Cint, Cint),
		                            scene, name, Cint(a), out[a+1], Cint(length(out[a+1])), Cint(model))
		ok == 1 || error("Illumination of a volume: the viewer refused the reflectance of the $("xyz"[a+1]) planes")
	end
	_hs_declare_look(scene)
	return nothing
end

function _hs_push_grid(scene::Ptr{Cvoid}, G::GMTgrid, model::Int, d::Dict{String,String}, side::Int)
	R, (x0, x1, y0, y1) = _hs_reflectance_rng(G, model, d)
	_hs_push(scene, R, x0, x1, y0, y1, model, side)
	return nothing
end

_hs_f32(R::GMTgrid) = eltype(R.z) === Float32 ? R.z : Float32.(R.z)

# A GMT MODULE CAN HAND THE REFLECTANCE BACK IN A DIFFERENT LONGITUDE WINDOW, and it does:
# `grdgradient` RE-WRAPS a global geographic grid — give it @earth_relief_30m at -180..180 and the
# result comes back at 0..360, same size, columns rolled by half the world. Pushed under the source's
# range, that lands every model going through a GMT module (2, 3, 4, 9 and the false colour's three
# azimuths) exactly 180 degrees out of register with the image it is lighting: a -180/180 picture
# wearing a 0/360 illumination.
#
# It is put right HERE, by rolling the columns back, and not by teaching the viewer's sampler to try
# the other window: that sampler serves EVERY model, the false colour's own image included, so a
# wrap-around retry there would move things that were never in the wrong frame. Fix the reflectance
# that moved, at the one door it comes back through; leave the sampler alone.
#
# Only ever rolls when the source really is a 360-wide geographic grid and the shift is a whole
# number of columns. Anything else is returned untouched, so a projected or regional grid cannot be
# rotated by a rounding accident.
function _hs_reframe(Gsrc::GMTgrid, R::Matrix{Float32}, Gout::GMTgrid)::Matrix{Float32}
	dlon = Gout.range[1] - Gsrc.range[1]
	(abs(dlon) < 1e-9 || Gsrc.inc[1] <= 0.0) && return R          # same window already: nothing to do
	isapprox(Gsrc.range[2] - Gsrc.range[1], 360.0; atol = 1e-6) || return R   # not a whole-world grid: not ours to roll
	k = round(Int, dlon / Gsrc.inc[1])
	isapprox(k * Gsrc.inc[1], dlon; atol = 1e-6 * Gsrc.inc[1]) || return R
	nx = size(R, 2)
	# A gridline-registered whole-world grid repeats its first meridian as its last column: roll the
	# UNIQUE columns and re-append the duplicate, or the seam ends up one cell wide in the wrong place.
	dup = (Gsrc.registration == 0) && nx > 1
	Rc  = dup ? R[:, 1:nx-1] : R
	Rr  = circshift(Rc, (0, mod(k, size(Rc, 2))))
	return dup ? hcat(Rr, Rr[:, 1:1]) : Rr
end

# ---------------------------------------------------------------------------------------------
# The false colour's "Old algorithm" — a PORT of `shade_manip_raster` (mirone.m), the Manip Raster
# shading, verbatim quirks and all:
#
#   u = (sin(az)cos(el), -cos(az)cos(el), sin(el))          az, el in RADIANS
#   dZdr, dZdc: forward differences on the four edges, CENTRED inside — and every one of them
#               divided by `size_amp` ALONE (never by 2, and never by the cell size: this shading is
#               index-based, `size_amp` is its only scale = the dialog's "Amp factor")
#   img = (dZdr*u1 + dZdc*u2 + 2*u3) / sqrt(dZdr^2 + dZdc^2 + 4),  clipped to [0,1]
#
# z is (ny, nx) with row = y, so `dZdr` is the row (y) derivative and `dZdc` the column (x) one, the
# same meaning they have in Mirone (its grids are GMT-ordered too, row 1 = south).
# The caller passes the azimuth already turned into Mirone's convention ((azim-90) in degrees).
function _hs_manip_raster(z::AbstractMatrix, azim::Float64, elev::Float64, size_amp::Float64)
	ny, nx = size(z)
	az = azim * pi / 180;  el = elev * pi / 180
	u1 = sin(az) * cos(el);  u2 = -cos(az) * cos(el);  u3 = sin(el)
	out = Matrix{Float32}(undef, ny, nx)
	@inbounds for i in 1:nx
		ic0 = i == 1 ? 1 : i - 1                       # forward difference on the left/right edges,
		ic1 = i == nx ? nx : i + 1                     # centred (still /size_amp, not /2) inside
		for j in 1:ny
			jr0 = j == 1 ? 1 : j - 1
			jr1 = j == ny ? ny : j + 1
			dZdr = (Float64(z[jr1, i]) - Float64(z[jr0, i])) / size_amp
			dZdc = (Float64(z[j, ic1]) - Float64(z[j, ic0])) / size_amp
			v = (dZdr * u1 + dZdc * u2 + 2 * u3) / sqrt(dZdr * dZdr + dZdc * dZdc + 4)
			out[j, i] = Float32(v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v))
		end
	end
	return out
end

# ---------------------------------------------------------------------------------------------
# False colour (Mirone's ImageIllumFalseColor): illuminate the grid from three directions and make
# the three reflectances the R, G and B of one image. Both of Mirone's algorithms are here, its two
# radio buttons: `oldalgo=false` is the grdgradient one (mercedes_type 1), `oldalgo=true` is
# shade_manip_raster (mercedes_type 0), which is the only branch that reads `elev` and `amp`.
# Either way the scaling is Mirone's: cvlib CvtScale(R, 254, 1) into a uint8, so negatives saturate
# to 0 — for the old algorithm that clamp never bites, its output is already in [0,1].
function _hs_false_color(G::GMTgrid, azR::Float64, azG::Float64, azB::Float64;
                         oldalgo::Bool=false, elev::Float64=30.0, amp::Float64=125.0)
	Z = _zmat(G)            # (ny,nx), row 1 = south, for ANY layout the grid was read in
	ny, nx = size(Z)
	rgb = Array{UInt8,3}(undef, ny, nx, 3)
	for (b, az) in enumerate((azR, azG, azB))
		# mirone.m calls it as shade_manip_raster((azim-90)*D2R, elev*D2R, Z, size_amp)
		# The grdgradient branch is read through `_zmat` too, like Z: (ny,nx), row 1 = south, whatever
		# layout the module handed back — never by raw linear index into its buffer.
		R = oldalgo ? _hs_manip_raster(Z, az - 90.0, elev, amp) : _zmat(_hs_classic(G, az))
		@inbounds for i in 1:nx, j in 1:ny
			v = 254.0f0 * Float32(R[j, i]) + 1.0f0
			rgb[j, i, b] = isnan(v) ? UInt8(0) : (v <= 0.0f0 ? UInt8(0) : (v >= 255.0f0 ? UInt8(255) : round(UInt8, v)))
		end
	end
	I = GMT.mat2img(rgb, G)
	# `mat2img(mat, G)` stamps the SOURCE grid's layout on the image ("TRB" -> "TRBa"), but `rgb` was
	# built here: column-major, row 1 = south. A "TRBa" label makes the drape read it row-major, i.e.
	# TRANSPOSED. Label the buffer that actually exists.
	I.layout = "BCBa"
	return I
end

# ---------------------------------------------------------------------------------------------
# C callback (the dialog's OK button). `cparams` is the newline-separated "key=value" block built by
# HillshadeDialog (see JuliaHillshadeFn, 30_app.cpp). Returns Cint 1 on success, 0 on failure.
# The two derived products this tool can put on screen. Named ONCE, here, because "Remove
# illumination" has to un-display exactly what the models displayed — a second spelling of either
# string at the call site is a silent way for Remove to stop finding them.
const _HS_FALSECOLOR = "False colour illumination"
const _HS_PPDRC      = "Dynamic range compressed"

# THE GRID a product was made FROM, per window. While a product is on screen the source is hidden, so
# the dialog's "displayed layer" is the product (or, for the false-colour IMAGE, no grid at all) — and
# the next method must go back to the grid the product came from, which is not necessarily the window's
# first grid (a travel-time grid is an extra over its bathymetry).
const _HS_SOURCE = Dict{Ptr{Cvoid},String}()
_hs_source(scene::Ptr{Cvoid}, gname::AbstractString) =
	(isempty(gname) || gname == _HS_FALSECOLOR || gname == _HS_PPDRC) ?
		get(_HS_SOURCE, scene, "") : String(gname)

# Model 10 (Mirone's 9) IS `ImageResetOrigImg_CB` — RESTORE THE ORIGINAL IMAGE, not merely "drop the
# reflectance". That distinction is the whole bug: models 8 and 9 do not modulate anything, they put
# a NEW picture (false colour) or a NEW grid (ppdrc) on screen and UNCHECK the source, per the
# derived-variable display law. Killing the light on those leaves the derived variable still
# displayed — the screen does not change, so the ✕ "does nothing". So Remove also puts the source
# back: this tool's derived products are unchecked, the original grid is re-checked, and the axes are
# re-framed to IT (derived-variable axes law, run in reverse).
function _hs_restore_original(scene::Ptr{Cvoid}, srcname::AbstractString = "")
	had = false
	for nm in (_HS_FALSECOLOR, _HS_PPDRC)      # returns 0 when that product was never made
		had |= ccall(_fn(:gmtvtk_set_object_visible), Cint, (Ptr{Cvoid}, Cstring, Cint),
		             scene, nm, Cint(0)) != 0
	end
	# Models 1-7 only modulate: the light is already off by here and NOTHING was ever swapped on
	# screen, so leave the camera and the axes exactly where the user put them. Re-framing (below)
	# re-fits the view, and doing that on a plain "remove the shade" would yank the 3-D camera to a
	# top-down snap for no reason.
	had || return
	# The grid to put back is the one the tool was aimed at — the DISPLAYED layer the caller resolved
	# (`srcname`), not "the window's first grid", which in a multi-grid window is a different layer.
	# Only when that name is not on record does it fall back to the primary ("" = the base surface).
	name, G = "", nothing
	if !isempty(srcname)
		G = _find_object_exact(scene, :grid, srcname)
		G !== nothing && (name = String(srcname))
	end
	G === nothing && ((name, G) = _find_object_named(scene, :grid))
	# Putting the ORIGINAL back on display is the SAME operation as putting a derived result on it —
	# same one function (`_adopt_derived!`, grid.jl), just aimed at the source: it is re-checked, the
	# products are unchecked, and the axes+camera go back to ITS own limits (derived-variable axes law,
	# run in reverse). `G` non-grid (nothing on record) -> show/hide only, no re-frame.
	_adopt_derived!(scene, name, G isa GMTgrid ? G : nothing)
	return
end

_on_hillshade(scene::Ptr{Cvoid}, cparams::Cstring)::Cint = _on_hillshade(scene, unsafe_string(cparams))

# Save Session: the dialog's request block, verbatim, as the window's ONE :illum recipe (a second run
# replaces the first -- the models are alternatives, never a pipeline, so a window is lit by exactly
# one of them). Newlines are escaped to RS because a manifest value is one line, the same way the
# :focal recipe carries its catalog request.
#
# ONE PER SIDE on an Aquamoto layer (`side` 0 water / 1 land; -1 = the whole window). The two sides
# are lit independently, so each keeps its own recipe and a run aimed at one replaces only that one —
# `name` carries the side, and the forget below matches on it. A window-wide run replaces ALL of them:
# it IS the whole window's light, and leaving a side recipe behind would re-apply an older per-side
# model on top of it at load.
_session_illum_name(side::Int) = side < 0 ? "" : (side == 1 ? "land" : "water")

function _session_forget_illum!(scene::Ptr{Cvoid}, side::Int)
	scene == C_NULL && return nothing
	side < 0 && return _session_forget!(scene, :illum)      # the whole window: every side recipe goes
	rs = get(_SESSION_LOG, scene, nothing)
	rs === nothing || filter!(r -> !(r.kind === :illum && r.name == _session_illum_name(side)), rs)
	return nothing
end

function _session_record_illum!(scene::Ptr{Cvoid}, raw::String, side::Int = -1)
	_session_forget_illum!(scene, side)
	# A side recipe must not survive under a window-wide one either — the window-wide forget above
	# already took them; here only this side's older entry is gone.
	return _session_record!(scene, :illum, :menu; name = _session_illum_name(side),
	                        params = Dict{String,Any}("cparams" => replace(raw, '\n' => '\x1e')))
end

# The dialog's request block reproduces the illumination exactly, so Save Session stores it verbatim
# as an :illum recipe (no data: a reflectance is derived, never a document) and Load re-dispatches
# HERE -- the same door the dialog knocks on, never a session-only re-derivation of the light.
function _on_hillshade(scene::Ptr{Cvoid}, raw::String)::Cint
	try
		# If the dialog's warm-up (see _hs_warm) is still compiling, let it finish before we start:
		# the two would otherwise be inside GMT at the same time. Returns at once in the normal case,
		# where the user spent longer than the compile picking a model.
		warm_wait("illumination")
		# What the DIALOG actually sent, on the console, verbatim. The only way to tell a wrong model
		# number leaving the dialog apart from a wrong dispatch after it.
		println("Illumination <- ", replace(raw, "\n" => " | "))
		d = _nswing_parse(raw)
		# The dialog's first act on every method: put the source back if a product of this tool is what
		# is on screen. Its C++ looks (1/5/6/7) light the DISPLAYED grid, and with the false-colour image
		# up there is none. Only when the displayed layer IS a product (or no grid is displayed at all):
		# with the source already on screen there is nothing to put back, and re-framing to it on every
		# click would yank the camera.
		if _get(d, "restore") == "1"
			g = _get(d, "grid")
			(isempty(g) || g == _HS_FALSECOLOR || g == _HS_PPDRC) &&
				_hs_restore_original(scene, _hs_source(scene, g))
			return Cint(1)
		end
		model = parse(Int, _get(d, "model"))
		num(key, dflt) = (v = _get(d, key); isempty(v) ? dflt : parse(Float64, v))
		# WHICH SIDE the dialog was aimed at: -1 (absent) = the whole window, which is every ordinary
		# window and the toolbar button; 0 = an Aquamoto layer's WATER, 1 = its LAND. The two palette
		# buttons beside Shade Water / Shade Land send it, so the method lands on that side alone.
		side = (v = _get(d, "side"); isempty(v) ? -1 : parse(Int, v))

		# WHICH GRID: the one the window is CURRENTLY SHOWING. The dialog resolves it C++-side through
		# the same `resolveActiveGrid` the colour bar, the Z axis and the hover readout use, and sends
		# its Scene Objects name — so illumination lands on the layer the user is looking at, never on
		# "the first grid this window ever had" (which is what an empty name resolves to, and which was
		# a different layer the moment a second grid was dropped/downloaded into the window).
		gname = _get(d, "grid")
		# ... unless what is on screen is one of THIS TOOL's own derived products from a previous run.
		# Those are not a source to illuminate: the models are alternatives, never a pipeline, so the
		# name is swapped for the grid that product was made from (`_hs_source`).
		gname = _hs_source(scene, gname)
		# IS THIS AIMED AT THE TSUNAMI TANK? In an Aquamoto window the tank is one layer among others: a
		# grid dropped in beside it (layer0.grd) is lit as the plain grid it is. Every Aquamoto branch
		# below used to fire on the WINDOW (`haskey(_AQUA, scene)`), so a request aimed at that grid lit
		# the tank instead, forgot the tank's light, or cleared it — and the grid's own light never came.
		# The tank is aimed at by a side (0 water / 1 land), by its own name (file or variable), or by none.
		st_ = get(_AQUA, scene, nothing)
		aimsTank = st_ !== nothing && (side in (0, 1) || isempty(gname) ||
		                               gname == basename(st_.path) || gname == st_.varname)

		# THE C++ LOOKS (1 VTK/PBR, 5 Hillshade grdimage, 6 Hillshade Lambert, 7 Shade PBR). This file's
		# header says they "never reach Julia" — but the dialog sends every method here, so they DID,
		# and fell through to `_hs_reflectance`, which knows only 2/3/4 and threw
		# "unknown illumination model: 1". Picking VTK (PBR) in the dialog therefore errored and the
		# window kept whatever method it had. They are looks, not reflectances: set the look, through
		# the ONE setter that may change a method (sceneSetReliefLook, via gmtvtk_set_relief_look_h),
		# and stop. RL_: 0 none, 1 PBR, 2 Hillshade-Lambert, 3 Hillshade-grdimage.
		# ON A TSUNAMI the side setter decides: it bakes 5/6/7 per side and RENDERS 1 per side (VTK's own
		# render of each side's surface). Setting RL_PBR here instead made 1 the CPU bake, i.e. method 7.
		if model in (1, 5, 6, 7) && aimsTank
			_aqua_illuminate!(scene, model, d, side)
			_session_record_illum!(scene, raw, side)
			return Cint(1)
		end
		if model in (1, 5, 6, 7)
			# NOTE: the C++ side already applied this look when the method button was pressed (the dialog
			# calls the look setter itself for 1/5/6/7). This branch exists for the session-replay door,
			# which arrives with the same request block and no dialog behind it — and it must honour the
			# side the block carries, exactly as the dialog does.
			rl = (model == 6) ? 2 : (model == 5) ? 3 : 1      # 1 and 7 are both the PBR look
			ccall(_fn(:gmtvtk_set_relief_look_side_h), Cvoid, (Ptr{Cvoid}, Cint, Cint, Cint),
			      scene, Cint(rl), Cint(0), Cint(side))
			# A look REPLACES a loaded model, so an Aquamoto layer must stop re-lighting itself from one
			# — on the side this look was aimed at, and on that side only.
			aimsTank && _aqua_forget_illum!(st_, side)
			_session_record_illum!(scene, raw, side)
			return Cint(1)
		end

		# "Remove illumination" (Mirone's ImageResetOrigImg_CB): EVERY light off, not just this tool's
		# reflectance — model -1 is the viewer's code for that, and it leaves the grid in plain CPT
		# colour. (model 0, used below, is the quieter clear: the model painted its own picture, so the
		# reflectance goes but the Shading dock keeps its look.)
		if model == 10
			# AIMED AT ONE SIDE, the ✕ takes that side's light off and leaves the other's standing — the
			# window-wide removal drops both on purpose, so it is not what a side-aimed ✕ means.
			if side >= 0
				ccall(_fn(:gmtvtk_clear_shade_side_h), Cvoid, (Ptr{Cvoid}, Cint), scene, Cint(side))
			else
				# the tank: both its sides; any other grid: THAT layer's light only (side 2 = the active layer)
				aimsTank ? _hs_push(scene, Matrix{Float32}(undef, 0, 0), 0.0, 0.0, 0.0, 0.0, -1) :
				           _hs_push_named(scene, gname, Matrix{Float32}(undef, 0, 0), 0.0, 0.0, 0.0, 0.0, -1)
				ccall(_fn(:gmtvtk_volume_shade_h), Cint, (Ptr{Cvoid}, Cstring, Cint, Ptr{Cfloat}, Cint, Cint),
				      scene, gname, Cint(-1), C_NULL, Cint(0), Cint(-1))      # a volume's planes: every light off
			end
			# Removal undoes what the models did: an Aquamoto layer also stops re-lighting itself at
			# every new timestep (the loaded model is what makes _aquamoto_slice do that).
			aimsTank && _aqua_forget_illum!(st_, side)
			# ...and the session forgets the light too: a saved window whose illumination was removed
			# must reload unlit, not re-run the model the user just took off. That side's recipe only.
			_session_forget_illum!(scene, side)
			_hs_restore_original(scene, gname)
			return Cint(1)
		end

		# EVERY model starts from the window's SOURCE grid and from a clean screen — the models are
		# alternatives, never a pipeline. Models 8/9 leave a derived product displayed with the source
		# unchecked; without this, picking 1 next computed its reflectance from the source (below) while
		# the ppdrc field was still the thing on screen, so 9 "contaminated" 2. Same restore function the
		# ✕ uses, so there is ONE way to put the original back. No-op when no product is showing.
		_hs_restore_original(scene, gname)

		# AQUAMOTO. What this window shows is not one grid but a COMPOSITE of two: water standing on
		# the live stage and land standing on the static bathymetry, each already lit by its own light
		# (bakeAquaShade, 40_shading.cpp). One reflectance cannot describe both surfaces -- illuminating
		# "the window's grid" resolved to the bathymetry and then smeared its relief over the sea too.
		# So each side is illuminated FROM ITS OWN SURFACE, through the same _hs_reflectance, and the
		# water is re-lit again at every timestep because its surface is a different one each time.
		# Models 8/9 make a NEW variable rather than modulating, so they fall through to the plain path.
		# …unless the window is showing the layer as TWO SURFACES. Then each side is a plain grid with
		# its own name, and the tool lights it exactly as it lights any grid — no composite, no side
		# codes, and every method (VTK PBR included) means on a tsunami what it means everywhere else.
		if aimsTank && !st_.twosurf && model in (2, 3, 4)
			_aqua_illuminate!(scene, model, d, side)
			_session_record_illum!(scene, raw, side)
			return Cint(1)
		end

		G = _find_object(scene, :grid, gname)
		(G isa GMTgrid) || error("Illumination works on the grid this window is showing, and this window is showing none")
		# A VOLUME is lit plane by plane (`_hs_volume_shade!`): GMT lights a map, never the 3-D model.
		if model in (2, 3, 4) && _hs_is_volume(G)
			_hs_volume_shade!(scene, gname, G, model, d)
			_session_record_illum!(scene, raw, side)
			return Cint(1)
		end

		elev = num("elev", 30.0)                   # the false colour's own input; the reflectance models
		                                           # read azim/elev inside `_hs_reflectance`

		model in (8, 9) && (_HS_SOURCE[scene] = gname)    # the grid the product is made from

		if model == 8                              # false colour -> a NEW IMAGE, not a modulation
			I = _hs_false_color(G, mod(num("azimR", 0.0), 360.0), mod(num("azimG", 120.0), 360.0),
			                    mod(num("azimB", 240.0), 360.0);
			                    oldalgo = _get(d, "oldalgo") == "1", elev = elev, amp = num("amp", 125.0))
			_hs_push_named(scene, gname, Matrix{Float32}(undef, 0, 0), 0.0, 0.0, 0.0, 0.0, 0)   # its colours ARE the shade
			name = _HS_FALSECOLOR
			_add_image_to_scene(scene, I, name; promote=false) ||
				error("could not add the false-colour image to the window")
			# SACRED_LAW.md derived-variable display law, in the ONE shared transition (`_adopt_derived!`,
			# grid.jl): the new variable is CHECKED, everything it was derived from is UNCHECKED — the
			# source GRID included, which is why this no longer needs a separate cross-kind hide call —
			# and Scene Objects unfolds to reveal it.
			_adopt_derived!(scene, name, I)
			return Cint(1)
		end

		if model == 9                              # PPDRC: a new derived GRID, then illuminated as 1
			# GMT.kovesi is a plain GMT.jl function (src/kovesi.jl): its FFTs go through GMT's own
			# fft2d (GMT_FFT_2D), so there is no FFTW dependency to load and no stub to guard against.
			wl = _get(d, "wavelength")
			P = isempty(wl) ? GMT.kovesi(_hs_lend(G)) : GMT.kovesi(_hs_lend(G); wavelength = parse(Float64, wl))
			_gm3d_deliver(scene, P, _HS_PPDRC, "", false, "kovesi ppdrc") == 0 &&
				error("could not add the compressed grid to the window")
			G = P                                  # illuminate the ppdrc field, as Mirone does
		end

		# ONE reflectance function for every surface this tool lights (see `_hs_reflectance`): the plain
		# grid here, and each Aquamoto side above. `side = 0` is "the window's surface".
		R, (rx0, rx1, ry0, ry1) = _hs_reflectance_rng(G, model, d)
		_hs_push_named(scene, model == 9 ? _HS_PPDRC : gname, R, rx0, rx1, ry0, ry1, model)   # THIS grid's own slot, by name
		# …and DECLARE the method, once, here. The push carries data only — it may not set the window's
		# look (that is how a re-lit slice used to overwrite the user's chosen method). A GMT-computed
		# reflectance is consumed by the grdimage-style shade, so that is the look this act chooses;
		# `keepModel` because the model it consumes is the one just pushed.
		_hs_declare_look(scene)
		# Models 2/3/4 only MODULATE the grid already in the window, so the request block is the whole
		# record of them (below). 9 is excluded on purpose: it also DELIVERS a derived grid, which has
		# its own :generated recipe, and re-running the model on load would add that grid a second time.
		model in (2, 3, 4) && _session_record_illum!(scene, raw, side)
		return Cint(1)
	catch e
		_tool_failed(scene, "Illumination", e)
		return Cint(0)
	end
end

# ---------------------------------------------------------------------------------------------
# JIT WARM-UP (warmup.jl). Opening the dialog starts this; pressing OK waits for it. Everything here
# runs on a 32x32 throw-away grid — the point is to COMPILE the code, and a method compiles once
# whatever the data size, so the actual arithmetic is over before it starts.
#
# The scene-mutating half of the tool (_hs_push, _hs_restore_original, _gm3d_deliver,
# _add_image_to_scene) must NOT be executed here: a window is on screen and running those would
# change what the user is looking at. `precompile` infers and generates their code without running
# them, which is all we need.
#
# `yield()` between steps matters when Julia has a single thread (the launcher's default): it lets
# the Qt pump timer fire, so the dialog keeps painting while this works. With -t 2 or more the task
# is on another thread and the yields cost nothing.
function _hs_warm()
	G = GMT.mat2grid(rand(Float32, 32, 32))
	_hs_f32(_hs_classic(G, 315.0))                        # model 2, and the false colour's 3 azimuths
	yield()
	GMT.grdgradient(G; E = "s315.0/30.0")                 # model 3
	yield()
	_hs_f32(GMT.grdgradient(G; E = "315.0/30.0+a0.55+d0.6+p0.4+s10.0"))   # model 4
	yield()
	_hs_manip_raster(G.z, 225.0, 30.0, 125.0)             # model 8, "Old algorithm" branch
	_hs_false_color(G, 0.0, 120.0, 240.0)                 # model 8, grdgradient branch (-> mat2img)
	yield()
	GMT.kovesi(G; wavelength = 16.0)                      # model 9 (ppdrc: filtergrid + 4 FFTs)
	yield()
	precompile(_on_hillshade,       (Ptr{Cvoid}, Cstring))
	precompile(_on_hillshade,       (Ptr{Cvoid}, String))     # the session-replay door (:illum recipe)
	precompile(_hs_push,            (Ptr{Cvoid}, Matrix{Float32}, Float64, Float64, Float64, Float64, Int, Int))
	precompile(_hs_reflectance,     (GMTgrid{Float32,2}, Int, Dict{String,String}))
	precompile(_hs_push_grid,       (Ptr{Cvoid}, GMTgrid{Float32,2}, Int, Dict{String,String}, Int))
	precompile(_aqua_illuminate!,   (Ptr{Cvoid}, Int, Dict{String,String}))
	precompile(_hs_restore_original,(Ptr{Cvoid},))
	return nothing
end

function _register_hillshade()
	fptr = @cfunction((s, c) -> Base.invokelatest(_on_hillshade, s, c)::Cint, Cint, (Ptr{Cvoid}, Cstring))
	ccall(_fn(:gmtvtk_set_hillshade_callback), Cvoid, (Ptr{Cvoid},), fptr)
	warm_register("illumination", _hs_warm)   # C++ fires this when the dialog opens (70_window.cpp)
	return
end
