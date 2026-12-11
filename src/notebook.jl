# Tools > Notebook > Jupyter (deps/src/86_notebook.cpp) and Tools > Notebook > Basic
# (deps/src/86_notebook_basic.cpp): what a notebook cell needs on the Julia side.
#
# A GMT.jl figure (`coast(...; show=true)`, `grdimage(...; show=true)`, ...) finished while a notebook cell
# runs is shown INSIDE the notebook, as a picture -- under its cell in the Jupyter notebook, in the Figures
# pane of the Basic one -- never in the system viewer and never in the PostScript viewer (GSview). iGMT
# calls (`iview`, `viz`, ...) open their iGMT windows as always; only GMT.jl's own figures come here.
# GMT.jl's `showfig` hands the finished file to `GMT.SHOW_HOOK[]` when one is set; the notebook sets it for
# the length of ONE cell (`_nb_begin` / `_nb_end`, called by BOTH notebooks around each cell) and puts back
# whatever was there, so the REPL, the console and every other caller keep GMT.jl's own behaviour.

const _NB_PREV_HOOK = Ref{Any}(nothing)
const _NB_ACTIVE    = Ref(false)
const _NB_FIGS      = String[]          # the figures the running cell made, in order (PNG / JPEG files)

# The finished figure `out`, queued for the notebook as a PNG / JPEG file of its own (`_nb_figure_png`).
# Only a figure that cannot be made into a picture (no PostScript behind a PDF) goes where GMT.jl sends it
# without a hook.
function _nb_show_figure(out::AbstractString)
	png = _nb_figure_png(String(out))
	isempty(png) ? GMT.display_file(out) : push!(_NB_FIGS, png)
	return nothing
end

# The picture the notebook shows for the finished figure `out`, as a NEW temporary file (GMT.jl writes every
# figure of a session to the same name, so the notebook never keeps that one), or "" when there is none.
# PNG / JPEG: a copy of `out`, as GMT.jl made it. PS / EPS, or a PDF converted from a classic figure: its
# PostScript (`_nb_figure_ps`) rendered to PNG by GMT's psconvert, cropped to its marks -- the same
# conversion GSview's "Save as" uses (`_gsv_save`). Another raster (TIFF, BMP): read and written as PNG.
const _NB_FIG_DPI = 150
function _nb_figure_png(out::String)::String
	isfile(out) || return ""
	ext = lowercase(splitext(out)[2])
	if ext in (".png", ".jpg", ".jpeg")
		dst = tempname() * ext
		cp(out, dst; force = true)
		return dst
	end
	ps = _nb_figure_ps(out)
	if !isempty(ps)
		dst = tempname() * ".png"
		_gsv_save(ps, dst, _NB_FIG_DPI)
		return isfile(dst) ? dst : ""
	end
	if ext in (".tif", ".tiff", ".bmp")
		I = _gmtread(out)
		I isa GMTimage || return ""
		dst = tempname() * ".png"
		_gmtwrite(dst, I)
		return isfile(dst) ? dst : ""
	end
	return ""
end

# The PostScript behind the finished figure `out`, or "". A PS/EPS `out` is its own. A raster or PDF made by
# a classic figure was converted (psconvert) from GMT.jl's session PostScript, `GMT.PSname[]`, which
# showfig closed just before and leaves in place; it counts only when written in the same moment as `out`
# (a stale one from an earlier figure, or a modern-mode figure that never used it, does not).
function _nb_figure_ps(out::String)::String
	isfile(out) || return ""
	lowercase(splitext(out)[2]) in (".ps", ".eps") && return out
	ps = GMT.PSname[]
	(isempty(ps) || !isfile(ps)) && return ""
	dt = mtime(out) - mtime(ps)
	return (-2.0 <= dt <= 60.0) ? ps : ""
end

function _nb_begin()
	empty!(_NB_FIGS)
	isdefined(GMT, :SHOW_HOOK) || return nothing        # a GMT.jl without the hook: its own viewer
	_NB_ACTIVE[] && return nothing
	_NB_PREV_HOOK[] = GMT.SHOW_HOOK[]
	GMT.SHOW_HOOK[] = _nb_show_figure
	_NB_ACTIVE[] = true
	return nothing
end

# Puts the hook back and PRINTS the cell's figure files, one per line: that is how the notebook gets them.
function _nb_end()
	if _NB_ACTIVE[]
		GMT.SHOW_HOOK[] = _NB_PREV_HOOK[]
		_NB_PREV_HOOK[] = nothing
		_NB_ACTIVE[] = false
	end
	isempty(_NB_FIGS) || print(join(_NB_FIGS, '\n'))
	empty!(_NB_FIGS)
	return nothing
end

# Double-click on a figure in the notebook: it opens in a new iGMT image window. `path` is a file the
# notebook wrote for this call; it is removed once read.
function _nb_open_figure(path::AbstractString)
	try
		I = _gmtread(path)
		I isa GMTimage && _view_image(I; title = "Notebook figure")
	finally
		rm(path; force = true)
	end
	return nothing
end

# The Julia version a saved .ipynb names as its kernel.
_nb_kernel() = (print(string(VERSION.major, '.', VERSION.minor, '.', VERSION.patch)); nothing)
