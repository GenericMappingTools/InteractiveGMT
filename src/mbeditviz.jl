# mbeditviz.jl — EXPERIMENTAL (switched by its include line in InteractiveGMT.jl) — the geographic bathymetry editor and
# patch test tool: MB-System's own mbeditviz-qt in the viewer (deps/src/mbeditviz/: its file list window, the engine,
# and libmbview's map and 3D soundings, drawn with OpenGL). Everything happens on the C side; this file only opens
# it, as `mbeditviz -I file -F format` would, and reads its state back for tests.

export mbeditviz

"""
	mbeditviz(file=""; format=0, browse=false) -> Bool

Open the bathymetry editor and patch test tool, MB-System's `mbeditviz` (its Qt version,
mbeditviz-qt). Swath files are listed, loaded and gridded together; the grid and every file's
navigation are shown on its survey map; the soundings of a region, an area or picked navigation
open in its 3D soundings view, where they are flagged and unflagged and where roll, pitch,
heading, time lag and sound speed corrections are tried (patch test) and optimized. Edits go to
each file's edit save file (`file.esf`) and its mbprocess parameter file, as mbeditviz does.

- `file`: a swath file, or a datalist with `format=-1`. Each file needs its `.inf` (mbinfo) file.
- `format`: the MB-System format id; `0` guesses it from the file name.
- `browse`: look only (mbeditviz's Browse Only mode): nothing is written.

mbeditviz needs MB-System's MBIO library, found as the swath editor finds it
(`ENV["INTERACTIVEGMT_MBIO"]`, iGMT.ini, the PATH, or asked). It is also on the Tools menu, as
"Bathymetry editor and patch test (mbeditviz)".

```julia
mbeditviz("survey.mb-1"; format=-1)
```
"""
function mbeditviz(file::String=""; format::Int=0, browse::Bool=false)
	isdefined(@__MODULE__, :_push_mbio_hint) && _push_mbio_hint()   # the MBIO GMT loads (mbedit.jl)
	ok = ccall(_fn(:gmtvtk_mbeditviz_open), Cint, (Cstring, Cint, Cint), file, Cint(format), Cint(browse ? 1 : 0))
	_start_pump()
	return ok == 1
end

# The tool's state, for tests: (open, numfiles, numloaded, gridstatus, nx, ny)
# gridstatus: MB-System's MBEV_GRID_NONE 0, _NOTVIEWED 1, _VIEWED 2.
function _mbeditviz_state()
	v = zeros(Cint, 6)
	ccall(_fn(:gmtvtk_mbeditviz_state), Cint, (Ptr{Cint}, Cint), v, Cint(6))
	return (open = v[1] == 1, numfiles = Int(v[2]), numloaded = Int(v[3]), gridstatus = Int(v[4]), nx = Int(v[5]),
	        ny = Int(v[6]))
end

_mbeditviz_close() = ccall(_fn(:gmtvtk_mbeditviz_close), Cint, ()) == 1

# the viewer's 3D Soundings pane of a swath cloud: an edit mode (0 toggle .. 5 info), a click on sounding i
_mbeditviz_editor_mode(mode::Int) = ccall(_fn(:gmtvtk_mbeditviz_editor_mode), Cint, (Cint,), mode) == 1
_mbeditviz_editor_click(i::Int) = ccall(_fn(:gmtvtk_mbeditviz_editor_click), Cint, (Cint,), i) == 1
