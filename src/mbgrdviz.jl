# mbgrdviz.jl — EXPERIMENTAL (switched by its include line in InteractiveGMT.jl) — the survey planning and display
# tool: MB-System's own mbgrdviz-qt (deps/src/mbgrdviz/), its maps libmbview's windows. Everything happens on the C
# side; this file only opens it, as `mbgrdviz -I grid` would, and reads it back for tests.

export mbgrdviz

"""
	mbgrdviz(file=""; fig=nothing) -> Bool

Open the survey planning and display tool, MB-System's own `mbgrdviz` (its Qt version, mbgrdviz-qt).
Each grid opens in a map window of its own (libmbview's), where sites, routes, vectors, navigation
and swath files are loaded, drawn and saved in mbgrdviz's own formats, survey lines are generated
and a region is opened as a new map. Its Action menus open the selected navigation in
InteractiveGMT's MB-System editors (MBedit, MBeditviz, MBnavedit, MBvelocitytool).

- `file`: a grid to open, as `mbgrdviz -I` does.
- `fig`: the window whose Scene Objects the tool is parked in when its window is closed.

It reads swath files with MB-System's MBIO library, found as the swath editor finds it
(`ENV["INTERACTIVEGMT_MBIO"]`, iGMT.ini, the PATH, or asked), and grids with the MBaux library beside
it. It is also on the Geophysics > MB-System menu of every window, as "MBgrdviz".

```julia
mbgrdviz("bathy.grd")
```
"""
function mbgrdviz(file::String=""; fig=nothing)
	h = fig === nothing ? C_NULL : fig.h
	isdefined(@__MODULE__, :_push_mbio_hint) && _push_mbio_hint()   # the MBIO GMT loads (mbedit.jl)
	ok = ccall(_fn(:gmtvtk_mbgrdviz_open), Cint, (Ptr{Cvoid}, Cstring), h, file)
	_start_pump()
	return ok == 1
end

# The tool's state, for tests: (open, maps)
function _mbgrdviz_state()
	v = zeros(Cint, 2)
	ccall(_fn(:gmtvtk_mbgrdviz_state), Cint, (Ptr{Cint}, Cint), v, Cint(2))
	return (open = v[1] == 1, maps = Int(v[2]))
end

_mbgrdviz_close() = ccall(_fn(:gmtvtk_mbgrdviz_close), Cint, ()) == 1
