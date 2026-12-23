# mbnavedit.jl — EXPERIMENTAL (switched by its include line in InteractiveGMT.jl) — the interactive navigation
# editor: MB-System's own mbnavedit-qt (deps/src/mbnavedit/). Everything happens on the C side; this file only
# opens it, as `mbnavedit -F format -I file [-D] [-X]` would, and reads it back for tests.

export mbnavedit

"""
	mbnavedit(files...; format=0, browse=false, run_mbprocess=false) -> Bool

Open the navigation editor, MB-System's own `mbnavedit` (its Qt version, mbnavedit-qt): the
navigation of a swath file shown as time series — time between fixes, longitude, latitude,
speed, heading and sonar depth — where bad fixes are selected with the mouse and repaired by
interpolation, by the speed or course made good, or by a navigation model (Gaussian mean, dead
reckoning, smooth inversion).

- `files`: swath files or datalists (`-I`). Every file joins the editor's file list and the first
  one is loaded; **Done** moves on to the next.
- `format`: their MB-System format id (`-F`), one for all or a vector, one per file; `0` guesses it
  from the file name, `-1` reads a datalist.
- `browse`: look only, nothing is written (`-D`). Otherwise the edited navigation goes to
  `<file>.nve` and is set in the file's mbprocess parameter file.
- `run_mbprocess`: run mbprocess on a file when it is finished (`-X`).

It is also on Geophysics > MB-System, as "MBnavedit", and on MBgrdviz's Action menu. The files are
read through MB-System's MBIO library, the same one the swath editor (`mbedit`) uses and found the
same way (`ENV["INTERACTIVEGMT_MBIO"]`, iGMT.ini, the PATH, or asked), and its navigation model
with the MBaux library beside it.

Returns `true` when the editor is open.

```julia
mbnavedit("TN136HS.309.snipped.mb57")
mbnavedit("survey.mb-1"; format=-1, run_mbprocess=true)
```
"""
function mbnavedit(files::String...; format::Union{Int,Vector{Int}}=0, browse::Bool=false, run_mbprocess::Bool=false)
	isdefined(@__MODULE__, :_push_mbio_hint) && _push_mbio_hint()   # the MBIO GMT loads (mbedit.jl)
	forms = Cint[format isa Int ? format : format[min(i, length(format))] for i in eachindex(files)]
	ok = ccall(_fn(:gmtvtk_mbnavedit_open), Cint, (Cstring, Ptr{Cint}, Cint, Cint, Cint),
	           join(files, '\n'), forms, Cint(length(forms)), Cint(browse), Cint(run_mbprocess))
	_start_pump()
	return ok == 1
end

# The editor's state, for tests: (open, file_open, nbuff, busy)
function _mbnavedit_state()
	v = zeros(Cint, 4)
	ccall(_fn(:gmtvtk_mbnavedit_state), Cint, (Ptr{Cint}, Cint), v, Cint(4))
	return (open = v[1] == 1, file_open = v[2] == 1, nbuff = Int(v[3]), busy = v[4] == 1)
end

_mbnavedit_close() = ccall(_fn(:gmtvtk_mbnavedit_close), Cint, ()) == 1
