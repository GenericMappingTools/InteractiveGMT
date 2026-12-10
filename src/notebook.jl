# Tools > Notebook (deps/src/86_notebook.cpp): what a notebook cell needs on the Julia side.
#
# A classic GMT.jl figure (`coast(...; show=true)`, `grdimage(...; show=true)`, ...) finished while a
# notebook cell runs is shown in an iGMT window instead of the system viewer. GMT.jl's `showfig` hands
# the finished file to `GMT.SHOW_HOOK[]` when one is set; the notebook sets it for the length of ONE
# cell (`_nb_begin` / `_nb_end`, called by the notebook around each cell's submit) and puts back
# whatever was there, so the REPL, the console and every other caller keep GMT.jl's own behaviour.

const _NB_PREV_HOOK = Ref{Any}(nothing)
const _NB_ACTIVE    = Ref(false)

# The finished figure `out`: a raster format opens in a new iGMT image window (its own window, never
# dropped into the window the notebook belongs to -- a figure is not a layer of that map); anything
# else (PDF, PS, EPS) goes where GMT.jl sends it without a hook.
function _nb_show_figure(out::AbstractString)
	ext = lowercase(splitext(out)[2])
	if ext in (".png", ".jpg", ".jpeg", ".tif", ".tiff", ".bmp")
		I = _gmtread(out)
		I isa GMTimage && return (_view_image(I; title = basename(out)); nothing)
	end
	GMT.display_file(out)
	return nothing
end

function _nb_begin()
	isdefined(GMT, :SHOW_HOOK) || return nothing        # a GMT.jl without the hook: its own viewer
	_NB_ACTIVE[] && return nothing
	_NB_PREV_HOOK[] = GMT.SHOW_HOOK[]
	GMT.SHOW_HOOK[] = _nb_show_figure
	_NB_ACTIVE[] = true
	return nothing
end

function _nb_end()
	_NB_ACTIVE[] || return nothing
	GMT.SHOW_HOOK[] = _NB_PREV_HOOK[]
	_NB_PREV_HOOK[] = nothing
	_NB_ACTIVE[] = false
	return nothing
end
