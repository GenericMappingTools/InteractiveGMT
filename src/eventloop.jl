# Qt event-loop pump (keeps the REPL alive while a window is open) + window utilities.
#
# NON-BLOCKING: the viewer calls return immediately and this Julia Timer pumps the Qt loop, so
# the REPL stays usable. The window lives IN-PROCESS (the DLL is dlopen'd into this session), so
# killing the REPL tears down the process and the window with it — that is shared-process
# lifetime, not a bug.

const _PUMP = Ref{Union{Timer,Nothing}}(nothing)
# > 0 while a Qt->Julia call that YIELDS is on some task's stack (the console door, console.jl). The
# pump Timer runs on another task: re-entering Qt then would finish two signal emissions into the same
# receiver out of order and leave it a dead Sender (Linux CI segfault in the fault demo's ~QObject).
const _QT_CB_DEPTH = Ref(0)

# ---------------------------------------------------------------------------------------------
# Debug log for C-invoked callbacks (_on_geography / _on_drop / console / basemap …). Their
# stdout is the Julia process stdout, which is LOST under the detached .vbs/.bat launcher, so a
# print there vanishes. `_dbg` appends to a file instead. OFF by default (zero I/O): set the env
# var INTERACTIVEGMT_DEBUG to enable — "1" -> %TEMP%/igmt.log, any other value -> that path.
# Toggle live at the REPL: `ENV["INTERACTIVEGMT_DEBUG"]="1"` (no rebuild/restart). Usage:
#   _dbg("volc", "W=$W E=$E S=$S N=$N", "n=", length(xs))   # one line, append + flush per call
# Tail it from another shell:  Get-Content $env:TEMP\igmt.log -Wait -Tail 20
_dbg_path() = (v = get(ENV, "INTERACTIVEGMT_DEBUG", ""); isempty(v) ? "" : v == "1" ? joinpath(tempdir(), "igmt.log") : v)
function _dbg(args...)
	path = _dbg_path()
	isempty(path) && return                          # disabled -> no file touch, no allocation cost
	try
		open(path, "a") do io                        # append-only + closed each call: survives a REPL crash
			println(io, round(time(); digits=3), "  ", join(string.(args), "  "))
		end
	catch                                            # logging must never break a callback
	end
	return
end

# Lazy, one-shot registration of every host callback (console, drop, menu actions). RUNTIME ONLY —
# each registration runs `@cfunction` whose inference reaches deep into GMT, so doing it in `__init__`
# made `using InteractiveGMT` pay that cost up front for every feature. Instead we defer to the first
# window open (every opener calls `_start_pump`): no window => no menus => no need for the callbacks.
# Guarded by `_CB_DONE`; idempotent. The `@cfunction`s themselves are thin `invokelatest` trampolines
# (see each `_register_*`) so this stays cheap and never drags GMT into a precompiled image.
const _CB_DONE = Ref(false)
# Regression instrumentation for the busy-cursor bug (see the pump call inside the loop below):
# `_CB_PUMPS` counts the pumps this block performed, `_CB_MAXGAP` is the LONGEST stretch it left the
# window unpumped. test/test-startup-pump.jl asserts on both — a pump moved out of the loop drops the
# count to 0 and blows the gap up to the whole block, which is exactly the freeze that must not return.
const _CB_PUMPS  = Ref(0)
const _CB_MAXGAP = Ref(0.0)
function _ensure_callbacks()
	_CB_DONE[] && return
	_dbg("startup", "_ensure_callbacks enter")
	_CB_DONE[] = true                                # set first: a failing reg must not retry forever
	_CB_PUMPS[] = 0;  _CB_MAXGAP[] = 0.0
	_cb_last = time()
	for (name, fn) in (("qsc-warp",    _push_qsc_warp),   # Cube view mode's +proj=qsc table (qsccube.jl)
	                    ("warmup",      _register_warmup),
	                    ("console",     _register_console_eval),
	                    ("drop",        _register_drop_callback),
	                    ("paste",       _register_paste_callback),
	                    ("cube-layer",  _register_cube_callback),
	                    ("xy",          _register_xy_callback),
	                    ("xy-analysis", _register_xy_analysis),
	                    ("xy-seed",     _register_xy_seed),
	                    ("xy-new",      _register_xy_new),
	                    ("basemap",     _register_basemap),
	                    ("tiles",       _register_tiles),
	                    ("lidarpt",     _register_lidar),
	                    ("dgt",         _register_dgt),
	                    ("bgregion",    _register_bgregion),
	                    ("new-window",  _register_new_window),
	                    ("save",        _register_save),
	                    ("save-geotiff",_register_save_geotiff),
	                    ("session",     _register_session),
	                    ("move",        _register_move),
	                    ("img-stretch", _register_img_stretch),
	                    ("geography",   _register_geography),
                    ("lonlat-box",  _register_lonlat_box),
	                    ("gadm",        _register_gadm),
	                    ("solid",       _register_solid),
	                    ("tides",       _register_tides),
	                    ("tidemodel",   _register_tidemodel),
	                    ("earthtide",   _register_earthtide),
	                    ("solar",       _register_solar),
	                    ("grdsample",   _register_grdsample),
	                    ("gridmeta",    _register_gridmeta),
	                    ("dimfun",      _register_dimfun),
	                    ("nswing",      _register_nswing),
	                    ("igrf-point",  _register_igrf_point),
	                    ("igrf-grid",   _register_igrf_grid),
	                    ("igrf-file",   _register_igrf_file),
	                    ("rtp3d",       _register_rtp3d),
	                    ("ttt",         _register_ttt),
	                    ("ecmwf",       _register_ecmwf),
	                    ("ecv",         _register_ecv),
	                    ("sentinelhub", _register_sentinelhub),
	                    ("satellite",   _register_satellite),   # Satellite > Satellite orbits (satellite.jl)
	                    ("remotes",     _register_remotes),     # Satellite > Remote sensing (RemoteS/remotes_gui.jl)
	                    ("fftstuff",    _register_fftstuff),
	                    ("gravmag3d",   _register_gravmag3d),
	                    ("grdgravmag3d",_register_grdgravmag3d),
	                    ("grdredpol",   _register_grdredpol),
	                    ("grdgradient", _register_grdgradient),
	                    ("hillshade",   _register_hillshade),
	                    ("movie",       _register_movie_dialog),
	                    ("grdseamount", _register_grdseamount),
	                    ("manual",      _register_manual),
	                    ("import-gmt",  _register_import_gmt),
	                    ("gmtedit",     _register_gmtedit),
	                    ("clipgrid",    _register_clipgrid),
	                    ("binarize",    _register_binarize),
	                    ("vectorwizard", _register_vectorwizard),
	                    ("forget",      _register_forget),
	                    ("aquamoto",    _register_aquamoto),
	                    ("imagehisto",  _register_image_histo),
	                    ("gridhisto",   _register_grid_histo),
	                    ("imageenhance", _register_image_enhance),
	                    ("imageresize", _register_image_resize),
	                    ("floodfill",   _register_floodfill),
	                    ("classify",    _register_classify),
	                    ("imageflip",   _register_image_flip),
	                    ("rgbexplore",  _register_rgbexplore),
	                    ("empilhador",  _register_empilhador),
	                    ("oceancolor",  _register_oceancolor),
	                    ("gridcalc",    _register_gridcalc),
	                    ("grdtrend",    _register_grdtrend),
	                    ("grdlandmask", _register_grdlandmask),
	                    ("grdfilter",   _register_grdfilter),
	                    ("grdfft",      _register_grdfft),
	                    ("grdhisteq",   _register_grdhisteq),
	                    ("xyz2grd",     _register_xyz2grd),
	                    ("grdfill",     _register_grdfill),
	                    ("trend2d",     _register_trend2d),
	                    ("cptbuild",    _register_cptbuild),
	                    ("gravfft",     _register_gravfft),
	                    ("grdrotater",  _register_grdrotater),
	                    ("talwani2d",   _register_talwani2d),
	                    ("talwani3d",   _register_talwani3d),
	                    ("greenspline", _register_greenspline),
	                    ("gmtflexure",  _register_gmtflexure),
	                    ("grdflexure",  _register_grdflexure),
	                    ("grdvolume",   _register_grdvolume),
	                    ("gravprisms",  _register_gravprisms),
	                    ("grdvector",   _register_grdvector),
	                    ("earthregions", _register_earthregions),
	                    ("interpolate", _register_interpolate),
	                    ("cubemeta",    _register_cubemeta),
	                    ("project",     _register_project),
	                    ("euler",       _register_euler),
	                    ("lineops",     _register_lineops),
	                    ("seismicity",  _register_seismicity),
	                    ("faultgeom",   _register_faultgeom),
	                    ("elastic",     _register_elastic),
	                    ("importfault", _register_importfault),
	                    ("modelslip",   _register_modelslip),
	                    ("palette",     _register_palette),
	                    ("bands",       _register_bands),
	                    ("focal",       _register_focal),
	                    ("fault-demo",  _register_fault_demo),
	                    ("magfield",    _register_magfield),
	                    ("magfield-poles", _register_magfield_poles),
	                    ("okada-inset", _register_okada_inset),
	                    ("workspace",   _register_workspace),     # View > Workspace Panel (workspace.jl)
	                    ("meca-props",  _register_meca_props),
	                    ("cloud-select", _register_cloud_select),   # a cloud selection reaches the REPL (points.jl)
	                    # the MBIO beside GMT_CUSTOM_LIBS's MB-System supplement (mbedit.jl, included only when present)
	                    ("mbio-hint",   () -> isdefined(@__MODULE__, :_push_mbio_hint) &&
	                                          Base.invokelatest(getfield(@__MODULE__, :_push_mbio_hint))),
	                    # the sound velocity editor's Levitus profile (mbvelocitytool.jl, included only when present)
	                    ("mbvelocity-levitus", () -> isdefined(@__MODULE__, :_register_mbvelocity) &&
	                                          Base.invokelatest(getfield(@__MODULE__, :_register_mbvelocity))))
		try
			fn()
		catch e
			@tool_error "InteractiveGMT: registration '$name' failed; that feature will be \"not wired\" in the viewer. Rebuild the DLL (deps/build.bat) and restart Julia if the export is missing." exception=(e,)
		end
		# PUMP BETWEEN REGISTRATIONS. This whole block runs AFTER the window is already on screen
		# (every opener calls `_start_pump` once the window exists) and BEFORE the pump Timer's first
		# tick, so without this the window sits frozen — visible but unpumped — for the length of the
		# loop, which Windows shows as a busy cursor for about a second. One `@cfunction` costs a few
		# ms; a pump between them keeps the window painting and responsive throughout. Returns 0 with
		# no window open (registration can precede the first window), which is harmless.
		# DO NOT move this out of the loop — that IS the bug. test/test-startup-pump.jl guards it.
		now = time()
		_CB_MAXGAP[] = max(_CB_MAXGAP[], now - _cb_last)
		_cb_last = now
		try
			_CB_PUMPS[] += 1        # counted HERE, next to the pump, so the guard cannot drift from it
			ccall(_fn(:gmtvtk_process_events), Cint, ())
		catch
		end
	end
	_dbg("startup", "_ensure_callbacks exit")
	return
end

function _start_pump()
	_ensure_callbacks()                              # wire menu/console/drop callbacks once, lazily
	_PUMP[] === nothing || return                    # already pumping
	_dbg("startup", "first pump tick")
	_PUMP[] = Timer(0.0; interval=0.02) do t         # ~50 Hz
		_QT_CB_DEPTH[] > 0 && return                  # a Qt callback is suspended mid-yield: not now
		n = ccall(_fn(:gmtvtk_process_events), Cint, ())
		if n <= 0                                     # all windows closed
			close(t); _PUMP[] = nothing
		end
	end
	_gmtcli_schedule()                               # the window is up: write the `gmtjl` launcher (gmtcli.jl)
	return
end

"""
	save_png(path) -> Bool

Save a PNG of the most-recently-opened viewer window to `path`. Returns `true` on success.
"""
function save_png(path::AbstractString)
	ok = ccall(_fn(:gmtvtk_save_png), Cint, (Cstring,), String(path))
	return ok != 0
end

"""
	save_png(fig, path; scale=1) -> Bool

Save the VTK render surface belonging to `fig` to `path`. Unlike `save_png(path)`, this
variant is figure-specific and therefore safe when several InteractiveGMT windows are open.
`scale` is an integer VTK capture magnification (1 keeps the window's current pixel size).
"""
# An X,Y plot window: the current page's chart as it is on screen.
save_png(p::QtXYPlot, path::AbstractString) =
	ccall(_fn(:gmtvtk_xyplot_save_png), Cint, (Ptr{Cvoid}, Cstring), p.h, String(path)) != 0

function save_png(fig::Union{QtFigure,QtPoints,QtFV,QtImage,QtEmpty}, path::AbstractString; scale::Integer=1)
	scale >= 1 || throw(ArgumentError("save_png: `scale` must be >= 1"))
	h = _fig_handle(fig)
	ok = ccall(_fn(:gmtvtk_save_png_h), Cint,
	           (Ptr{Cvoid}, Cstring, Cint), h, String(path), Cint(scale))
	return ok != 0
end

"""
	stereo!(fig, on=-1) -> Bool

Toggle red/cyan **anaglyph** stereo on a viewer window (use cheap red/cyan 3-D glasses to see
real depth on the relief). `on=true` enables, `on=false` disables, default `-1` flips the
current state. Sets the stereo type to anaglyph so it actually renders on a normal monitor.
Returns the new state (`true` = on). `fig` is any viewer handle (`QtFigure`/`QtPoints`/`QtFV`).
"""
function stereo!(fig, on::Union{Bool,Integer}=-1)
	r = ccall(_fn(:gmtvtk_set_stereo), Cint, (Ptr{Cvoid}, Cint), fig.h, Cint(Int(on)))
	r < 0 && error("stereo!: the viewer window is closed")
	return r != 0
end

"""
	_gmtwrite_line(tmp, out, ispoly) -> nothing

Save a line/polygon the C++ viewer wrote as a temp multisegment text file (`tmp`) into `out`,
in whatever vector format the **extension** implies (`.gpkg`/`.shp`/`.kml`/… via `GMT.gmtwrite`).
`ispoly` tags the geometry as polygon (else line). Invoked from the viewer's "Save line/polygon…"
when an OGR extension is chosen (C++ `g_juliaEval` → here). Deletes `tmp` when done.
"""
function _gmtwrite_line(tmp::AbstractString, out::AbstractString, ispoly::Bool)
	try
		D = _gmtread(String(tmp))
		geom = ispoly ? 3 : 2                         # wkbPolygon : wkbLineString
		if D isa AbstractVector
			for d in D
				hasproperty(d, :geom) && (d.geom = geom)
			end
		elseif hasproperty(D, :geom)
			D.geom = geom
		end
		_gmtwrite(String(out), D)
	catch err
		@tool_error "gmtwrite failed to save the line/polygon" out exception=err
	finally
		try; rm(String(tmp); force=true); catch; end
	end
	return nothing
end

"""
	wait_windows()

Block (yielding, so the Qt pump keeps running) until every viewer window is closed. Useful at
the tail of a `julia script.jl` run, where there is no REPL to keep the process alive.
"""
function wait_windows()
	while _PUMP[] !== nothing
		sleep(0.05)
	end
	return
end
