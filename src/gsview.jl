# gsview.jl — GSview: PostScript shown the way Ghostscript's own `gs` / `gswin64` shows it, in a PostScript
# viewer window of its own, independent of every iGMT window. The interpreter runs in this
# process (87_gsview.cpp), from the Ghostscript library GMT.jl ships (GMT.gslib), with its `display` device
# drawing straight into the viewer's memory. What crosses from here is the PostScript program itself: no
# raster file, no picture handed back.

"A GSview viewer (`gsview`): `isalive(v)`, `close(v)`."
struct QtGsView
	h::Ptr{Cvoid}
end
isalive(v::QtGsView)::Bool = _gsv_alive(v.h)
Base.close(v::QtGsView) = (isalive(v) && ccall(_fn(:gmtvtk_gsview_close), Cvoid, (Ptr{Cvoid},), v.h); nothing)
Base.show(io::IO, v::QtGsView) = print(io, isalive(v) ? "PostScript viewer" : "PostScript viewer (closed)")

# Viewers that follow a file as it grows: handle => the Timer polling it.
const _GSV_WATCH = Dict{Ptr{Cvoid},Timer}()

# A new viewer, in a window of its own.
function _gsv_open(title::String)::Ptr{Cvoid}
	ccall(_fn(:gmtvtk_gsview_set_lib), Cvoid, (Cstring,), String(GMT.gslib))
	h = ccall(_fn(:gmtvtk_gsview_open), Ptr{Cvoid}, (Cstring,), title)
	h == C_NULL && error("gsview: the viewer could not be opened")
	_gsv_pump()
	return h
end

# The Qt pump for a process that has shown NOTHING but PostScript so far (`iGMT file.ps`): the viewer needs
# only the console callback (its "Save as…" converts through Julia), not the ~60 menu/tool registrations
# `_start_pump` makes for an iGMT window — measured 1.0 s of the first open. Once an iGMT window is made,
# its own `_start_pump` -> `_ensure_callbacks` still wires everything (`_CB_DONE` is untouched here).
function _gsv_pump()
	_PUMP[] === nothing || return
	_CB_DONE[] && return _start_pump()
	_register_console_eval()
	_PUMP[] = Timer(0.0; interval=0.02) do t
		n = ccall(_fn(:gmtvtk_process_events), Cint, ())
		if n <= 0
			close(t); _PUMP[] = nothing
		end
	end
	return
end

# Hand the whole program over (replaces what the viewer had) and render it.
function _gsv_set!(h::Ptr{Cvoid}, ps::Vector{UInt8})::Bool
	GC.@preserve ps begin
		r = ccall(_fn(:gmtvtk_gsview_set_ps), Cint, (Ptr{Cvoid}, Ptr{UInt8}, Clonglong, Cint),
		          h, ps, Clonglong(length(ps)), Cint(0))
	end
	return r != 0
end

_gsv_alive(h::Ptr{Cvoid})::Bool = ccall(_fn(:gmtvtk_gsview_is_alive), Cint, (Ptr{Cvoid},), h) != 0

function _gsv_unwatch!(h::Ptr{Cvoid})
	t = pop!(_GSV_WATCH, h, nothing)
	t === nothing || close(t)
	return nothing
end

# Follow `file`: every time it changes (a GMT.jl classic figure grows by one module), show it again.
# Stops by itself when the viewer is closed.
function _gsv_watch!(h::Ptr{Cvoid}, file::String)
	last = (mtime(file), filesize(file))
	_GSV_WATCH[h] = Timer(0.5; interval=0.5) do t
		if !_gsv_alive(h)
			close(t)
			delete!(_GSV_WATCH, h)
			return
		end
		isfile(file) || return
		now = (mtime(file), filesize(file))
		now == last && return
		last = now
		_gsv_set!(h, read(file))
	end
	return nothing
end

"""
	gsview(ps=GMT.PSname[]; title="", live=nothing) -> QtGsView

Show PostScript the way Ghostscript's `gs` / `gswin64` display it — Ghostscript's interpreter drawing the
page in-process — in a viewer window of its own, independent of every iGMT window. Each call opens a new
viewer.

The page is cropped to its marks and is vector all the way: zooming (Ctrl+wheel, `+`/`-`, Fit, 100%)
renders it again at the new resolution. Multi-page documents get Page Up / Page Down. Ghostscript's own
text output (errors included) is under Messages.

`ps` is one of
- a `.ps` / `.eps` file name;
- PostScript text (a `String` starting with `%!`);
- a `GMTps` — e.g. the figure being built in the GMT session, `GMT.fish_PS_inGMT()`.

With no argument it shows the current GMT.jl classic-mode figure, unfinished or not, and follows it:
every new module that draws on it shows up (`live=false` to take a single look). `live=true` follows any
file the same way.

```julia
coast(region=:global, land=:tan, proj=:Robinson, frame=:a)
gsview()                    # the figure so far; GMT.plot!/coast! on it show up live
gsview("fig.ps")
```
"""
function gsview(ps::String=GMT.PSname[]; title::String="", live::Union{Bool,Nothing}=nothing)
	if !startswith(lstrip(ps), "%!") && ncodeunits(ps) < 4096 && isfile(ps)
		file = abspath(ps)
		h = _gsv_open(isempty(title) ? basename(file) : title)
		_gsv_set!(h, read(file))
		follow = live === nothing ? (ps == GMT.PSname[]) : live
		follow && _gsv_watch!(h, file)
		return QtGsView(h)
	end
	if startswith(lstrip(ps), "%!")
		h = _gsv_open(isempty(title) ? "PostScript" : title)
		_gsv_set!(h, Vector{UInt8}(ps))
		return QtGsView(h)
	end
	ps == GMT.PSname[] && error("gsview: there is no GMT.jl figure yet")
	error("gsview: \"$ps\" is neither a PostScript file nor PostScript text")
end

gsview(P::GMT.GMTps; title::String="") = gsview(P.postscript; title=title)

# GSview > "Save as…" (gsvSaveAs, 87_gsview.cpp): the PostScript program in file `src` written to `out`,
# in the format its extension names, by GMT's own psconvert, cropped to the figure's marks (-A); `dpi`
# for the raster formats. `.ps` is the program itself, copied. psconvert names its output from -F inside
# -D, so it writes a plain temporary name next to `out` (no space or accent can break the command) and
# that file is moved onto `out`.
const _GSV_SAVE_FMT = Dict(".pdf" => ("f", ".pdf"), ".png" => ("g", ".png"), ".jpg" => ("j", ".jpg"),
                           ".jpeg" => ("j", ".jpg"), ".tif" => ("t", ".tif"), ".tiff" => ("t", ".tif"),
                           ".eps" => ("e", ".eps"), ".bmp" => ("b", ".bmp"))
function _gsv_save(src::String, out::String, dpi::Int)
	ext = lowercase(splitext(out)[2])
	if ext == ".ps"
		cp(src, out; force = true)
		return out
	end
	fmt = get(_GSV_SAVE_FMT, ext, nothing)
	fmt === nothing && error("\"$ext\" is not a format the figure can be saved in (pdf, png, jpg, tiff, eps, bmp, ps).")
	dir  = dirname(out)
	tmpb = "gsv_out_$(getpid())"
	made = joinpath(dir, tmpb * fmt[2])
	GMT.psconvert(_gmt_safe_path(src); T = fmt[1], E = dpi, A = true, D = _gmt_safe_path(dir), F = tmpb)
	isfile(made) || error("psconvert wrote no file.")
	mv(made, out; force = true)
	return out
end
