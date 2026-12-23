# mbvelocitytool.jl — EXPERIMENTAL (switched by its include line in InteractiveGMT.jl) — the water sound velocity profile
# editor: MB-System's own Qt tool, mbvelocitytool-qt, inside the viewer (deps/src/mbvelocitytool/). This
# file opens it, as `mbvelocitytool -I swath -F format -W editsvp -S displaysvp` would, hands it profiles
# held in memory and reads the edited one back, and gives it the Levitus profile from GMT's mblevitus.

export mbvelocitytool, mbvelocity_svp

"""
	mbvelocitytool(swath=""; format=0, edit_svp="", display_svp="") -> Bool

Open the sound velocity profile editor, MB-System's `mbvelocitytool`: water sound
velocity profiles (SVPs) drawn as depth against velocity, an editable profile whose nodes are
dragged (left button), added (double click or middle button) and deleted (right button menu) with
the mouse, and the pings of a swath file raytraced through it. The right button menu on a display
profile makes it the editable one, hides, removes or saves it. The tool shows the rays of the first ping and the mean bathymetry
residual of every beam: a profile that is right leaves the residuals flat.

- `swath`: a swath sonar file (`-I`). Its pings are raytraced through the editable profile; if none
  is loaded yet, the default one is made for it. The Levitus annual mean profile at the file's first
  position (GMT's `mblevitus`), the profiles stored in the file, and any `<swath>_NNN.svp` written
  by mbsvplist, are added as display profiles.
- `format`: its MB-System format id (`-F`); `0` guesses it from the file name.
- `edit_svp`: a profile to edit (`-W`): a file of `depth velocity` lines (`#` lines are comments), or
  the profile itself, a matrix or `GMTdataset` whose first two columns are depth (m, positive down)
  and velocity (m/s).
- `display_svp`: a profile to show for comparison (`-S`), as a file or in memory; or a vector of them.

[`mbvelocity_svp`](@ref) returns the editable profile as it is at any moment, with no file written.

The File menu saves the edited profile, `<swath>.svp` and the beam residuals as static offsets
(`<swath>.sbo`, `.sbao`), and sets them in the swath file's mbprocess parameter file, exactly as
mbvelocitytool does. It is also on the Tools menu, as "Sound velocity editor (mbvelocitytool)".

The swath file is read through MB-System's MBIO library, the same one the swath editor (`mbedit`)
uses and found the same way (`ENV["INTERACTIVEGMT_MBIO"]`, iGMT.ini, the PATH, or asked).

Returns `true` when the tool is open with every given file loaded.

```julia
mbvelocitytool("TN136HS.309.snipped.mb11")
mbvelocitytool("survey.mb58"; edit_svp="ctd_cast.svp")
mbvelocitytool("survey.mb58"; edit_svp=[0 1520; 100 1505; 1000 1482; 4000 1525])
```
"""
function mbvelocitytool(swath::String=""; format::Int=0, edit_svp=nothing, display_svp=nothing)
	# everything is checked before a window opens
	edit = _svp_arg(edit_svp, "edit_svp")
	disp = display_svp isa AbstractVector && !(display_svp isa GMTdataset) && !(eltype(display_svp) <: Real) ?
	       [_svp_arg(p, "display_svp") for p in display_svp] : [_svp_arg(display_svp, "display_svp")]
	isdefined(@__MODULE__, :_push_mbio_hint) && _push_mbio_hint()   # the MBIO GMT loads (mbedit.jl)
	_register_mbvelocity()
	ok = _mbvelocity_open(swath, format, "", "")
	if _mbvelocity_state().open
		ok &= _mbvelocity_give(edit, true)
		for p in disp
			ok &= _mbvelocity_give(p, false)
		end
	end
	_start_pump()
	return ok
end

"""
	mbvelocity_svp() -> GMTdataset or nothing

The editable profile of the open sound velocity editor ([`mbvelocitytool`](@ref)) as it is now: depth
(m, positive down) and velocity (m/s), one row per node. `nothing` when the tool is not open or has
no editable profile.
"""
function mbvelocity_svp()
	n = Int(ccall(_fn(:gmtvtk_mbvelocity_get_svp), Cint, (Ptr{Cdouble}, Ptr{Cdouble}, Cint), C_NULL, C_NULL, Cint(0)))
	n < 1 && return nothing
	z, v = zeros(n), zeros(n)
	ccall(_fn(:gmtvtk_mbvelocity_get_svp), Cint, (Ptr{Cdouble}, Ptr{Cdouble}, Cint), z, v, Cint(n))
	return GMT.mat2ds([z v]; colnames = ["Depth", "Velocity"])
end

_mbvelocity_open(swath::String, format::Int, edit::String, disp::String)::Bool =
	ccall(_fn(:gmtvtk_mbvelocity_open), Cint, (Cstring, Cint, Cstring, Cstring), swath, Cint(format), edit, disp) == 1

# A profile argument: "" = none, a file name as it is, anything else as (name, depth, velocity)
_svp_arg(::Nothing, ::String) = ""
_svp_arg(f::AbstractString, ::String) = String(f)
function _svp_arg(p, what::String)
	(p isa AbstractVector{<:GMTdataset} && length(p) == 1) && (p = p[1])
	(p isa AbstractMatrix{<:Real} && size(p, 2) >= 2 && size(p, 1) >= 2) ||
		throw(ArgumentError("mbvelocitytool: $what must be a file name, or a matrix / GMTdataset with depth and velocity in its first two columns and two rows at least"))
	z, v = Float64.(p[:, 1]), Float64.(p[:, 2])
	(all(isfinite, z) && all(isfinite, v)) || throw(ArgumentError("mbvelocitytool: $what has NaN or Inf values"))
	issorted(z) || throw(ArgumentError("mbvelocitytool: the depths of $what must increase downwards, from the surface"))
	return (what, z, v)
end

function _mbvelocity_give(p, edit::Bool)::Bool
	p isa String && return isempty(p) || (edit ? _mbvelocity_open("", 0, p, "") : _mbvelocity_open("", 0, "", p))
	name, z, v = p
	return ccall(_fn(:gmtvtk_mbvelocity_set_svp), Cint, (Cint, Cstring, Ptr{Cdouble}, Ptr{Cdouble}, Cint),
	             edit, name, z, v, length(z)) == 1
end

# ---- the Levitus profile: GMT's mblevitus, run in this process, its table taken straight from memory
# The database is looked for by the module in GMT's share/mbsystem; one that sits with MB-System itself
# (its install tree, or its source tree when MBIO is a build's) is named to it. INTERACTIVEGMT_LEVITUS overrides.
function _levitus_file()::String
	f = get(ENV, "INTERACTIVEGMT_LEVITUS", "")
	isfile(f) && return f
	lib = isdefined(@__MODULE__, :_mbio_from_gmt) ? _mbio_from_gmt() : ""
	for start in unique([isfile(lib) ? realpath(lib) : "", lib])
		d = dirname(start)
		for _ in 1:4
			(isempty(d) || dirname(d) == d) && break
			d = dirname(d)
			for sub in (joinpath("share", "mbsystem"), joinpath("src", "share"))
				isfile(joinpath(d, sub, "LevitusAnnual82.dat")) && return joinpath(d, sub, "LevitusAnnual82.dat")
			end
		end
	end
	return ""
end

function _levitus_svp(lon::Float64, lat::Float64)::Matrix{Float64}
	f = _levitus_file()
	D = GMT.gmt("mblevitus -R$lon/$lat" * (isempty(f) ? "" : " -I" * _gmt_quote_path(f)))
	(D isa AbstractVector{<:GMTdataset} && !isempty(D)) && (D = D[1])
	(D isa GMTdataset && size(D, 2) >= 2) || error("mblevitus gave no profile at $lon/$lat")
	return Matrix{Float64}(D[:, 1:2])
end

function _on_mbvelocity_levitus(lon::Cdouble, lat::Cdouble, depth::Ptr{Cdouble}, vel::Ptr{Cdouble}, cap::Cint,
                                msg::Ptr{UInt8}, msglen::Cint)::Cint
	try
		M = _levitus_svp(lon, lat)
		n = min(size(M, 1), Int(cap))
		for i in 1:n
			unsafe_store!(depth, M[i, 1], i)
			unsafe_store!(vel, M[i, 2], i)
		end
		return Cint(n)
	catch e
		s = codeunits(first(sprint(showerror, e), 120))
		n = min(length(s), Int(msglen) - 1)
		GC.@preserve s unsafe_copyto!(msg, pointer(s), n)
		unsafe_store!(msg, 0x00, n + 1)
		return Cint(0)
	end
end

# Registered with the first window (eventloop.jl), as the menu opens the tool without this file
const _MBVEL_WIRED = Ref(false)
function _register_mbvelocity()
	_MBVEL_WIRED[] && return nothing
	haskey(_LIB_FNS, :gmtvtk_set_mbvelocity_levitus) || return nothing   # a viewer built without the tool
	f = @cfunction((a, b, z, v, c, m, n) -> Base.invokelatest(_on_mbvelocity_levitus, a, b, z, v, c, m, n)::Cint,
	               Cint, (Cdouble, Cdouble, Ptr{Cdouble}, Ptr{Cdouble}, Cint, Ptr{UInt8}, Cint))
	ccall(_fn(:gmtvtk_set_mbvelocity_levitus), Cvoid, (Ptr{Cvoid},), f)
	_MBVEL_WIRED[] = true
	return nothing
end

# The tool's state, for tests: (open, edit, nedit, ndisplay, nbuffer, nbeams, width, height, box) — nbeams
# counts the beams that have a residual; width x height is the velocity plot and box its axes in it
# (left, right, top, bottom), in pixels.
function _mbvelocity_state()
	v = zeros(Cint, 12)
	ccall(_fn(:gmtvtk_mbvelocity_state), Cint, (Ptr{Cint}, Cint), v, Cint(12))
	return (open = v[1] == 1, edit = v[2] == 1, nedit = Int(v[3]), ndisplay = Int(v[4]), nbuffer = Int(v[5]),
	        nbeams = Int(v[6]), width = Int(v[7]), height = Int(v[8]), box = Tuple(Int.(v[9:12])))
end

_mbvelocity_mouse(button::Int, x0::Int, y0::Int, x1::Int=x0, y1::Int=y0) =
	ccall(_fn(:gmtvtk_mbvelocity_mouse), Cint, (Cint, Cint, Cint, Cint, Cint), button, x0, y0, x1, y1) == 1
_mbvelocity_reprocess() = ccall(_fn(:gmtvtk_mbvelocity_reprocess), Cint, ()) == 1
_mbvelocity_save_swath_svp() = ccall(_fn(:gmtvtk_mbvelocity_save_swath_svp), Cint, ()) == 1
_mbvelocity_save_residuals() = ccall(_fn(:gmtvtk_mbvelocity_save_residuals), Cint, ()) == 1
_mbvelocity_save_png(path::String) = ccall(_fn(:gmtvtk_mbvelocity_save_png), Cint, (Cstring,), path) == 1
_mbvelocity_close() = ccall(_fn(:gmtvtk_mbvelocity_close), Cint, ()) == 1
