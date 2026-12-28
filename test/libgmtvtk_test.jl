# libgmtvtk_test.jl -- loads deps/build/gmtvtk_test.dll, the test-only twin of gmtvtk.dll (built
# from the SAME source with GMTVTK_TEST_API defined, see deps/CMakeLists.txt's gmtvtk_test
# target). Holds the gmtvtk_*_test hooks (headless fault/meca/symbol GUI-test harness) that
# production code and the shipped gmtvtk.dll never see or export.
#
# A TestItemRunner @testsetup so every @testitem that needs these hooks opts in with
# `setup=[GmtvtkTest]` -- isolated from InteractiveGMT itself, per "tests are a separate
# department".
#
# Scene* handles created by the PRODUCTION gmtvtk.dll (windows opened the normal way, through
# IG._fn) are safe to pass into gmtvtk_test.dll's functions: both DLLs compile the identical
# source with the identical compiler, so the Scene struct layout matches byte-for-byte and a
# Scene* is just an address. The one thing that does NOT cross the DLL boundary is file-static
# globals -- each DLL holds its OWN copy of e.g. `g_juliaFaultGeom` -- so a callback registered via
# IG._register_faultgeom() (which calls into gmtvtk.dll) is invisible to code running inside
# gmtvtk_test.dll. _register_faultgeom_test() below mirrors that one registration into the test
# dll's own global, since gmtvtk_fault_apply_test's geog=1 path depends on it.
@testmodule GmtvtkTest begin

using InteractiveGMT

# The test twin's file name is the platform's, not Windows'. Hardcoding "gmtvtk_test.dll" made every
# test-API item on Linux and macOS die as "not found" even when the library was right there beside it.
const _TEST_LIB_NAME = Sys.iswindows() ? "gmtvtk_test.dll" :
                       Sys.isapple()   ? "libgmtvtk_test.dylib" : "libgmtvtk_test.so"
# ...and it is looked for in BOTH places its production twin is (libgmtvtk.jl's _LOCAL_LIB /
# _shared_lib()): the package's own deps/build on a machine that built the repo, and the depot's
# gmtvtk_runtime where a downloaded rolling archive extracts. Looking only in the package is why
# this failed on every CI runner — nothing builds the library there, it is fetched, and a fetched
# one never lands in the checkout.
const _TEST_LOCAL      = joinpath(InteractiveGMT._PKGROOT, "deps", "build", _TEST_LIB_NAME)
const _TEST_SHARED     = joinpath(first(Base.DEPOT_PATH), "gmtvtk_runtime", "deps", "build", _TEST_LIB_NAME)
const _TEST_CANDIDATES = filter(isfile, unique([_TEST_LOCAL, _TEST_SHARED]))
const _TEST_LIB        = isempty(_TEST_CANDIDATES) ? _TEST_SHARED : first(_TEST_CANDIDATES)
const _TEST_DLL = Ref{Ptr{Cvoid}}(C_NULL)
const _TEST_FNS = Dict{Symbol,Ptr{Cvoid}}()

const _TEST_SYMBOLS = (
	:gmtvtk_fault_demo_test, :gmtvtk_set_fault_demo_callback,
	:gmtvtk_magfield_test, :gmtvtk_magfield_test_n, :gmtvtk_set_magfield_callback,
	:gmtvtk_fault_add_test, :gmtvtk_fault_apply_test, :gmtvtk_fault_plane_test, :gmtvtk_poly_edit_add_test,
	:gmtvtk_settings_format_test, :gmtvtk_axesprops_open_test, :gmtvtk_axesprops_tabmask_test, :gmtvtk_axesprops_apply_test, :gmtvtk_axesprops_counts_test, :gmtvtk_toplevel_grab_test, :gmtvtk_workspace_fold_test, :gmtvtk_toplevel_widget_test, :gmtvtk_window_widths_test, :gmtvtk_paint_count_test, :gmtvtk_table_plot_test, :gmtvtk_toplevel_width_test,
	:gmtvtk_set_flat2d_test, :gmtvtk_objrows_test, :gmtvtk_objtree_test, :gmtvtk_xyplot_mark_test, :gmtvtk_profile_marker_test, :gmtvtk_xyplot_linedot_test,
	:gmtvtk_fft_dialog_test, :gmtvtk_fft_close_test, :gmtvtk_interp_options_roundtrip_test, :gmtvtk_profile_begin_test, :gmtvtk_profile_drag_test, :gmtvtk_objects_rebuild_test, :gmtvtk_transplant_cands_test, :gmtvtk_active_grid_name_test, :gmtvtk_fft_sizes_test, :gmtvtk_fft_park_test, :gmtvtk_scene_adopt_test,
	:gmtvtk_ecmwf_dialog_test,
	:gmtvtk_illum_ui_test, :gmtvtk_recent_menu_test, :gmtvtk_illum_dialog_test, :gmtvtk_volume_cube_test, :gmtvtk_volume_height_test, :gmtvtk_volume_ve_test, :gmtvtk_volume_level_test, :gmtvtk_volume_shade_test, :gmtvtk_volume_frame_test, :gmtvtk_volume_solid_test,          # Volume slices dialog, cube mode: clicks its widgets, reports the drawn block
	:gmtvtk_set_fftstuff_callback,
	:gmtvtk_fault_open_dialog_test, :gmtvtk_fault_close_dialog_test, :gmtvtk_trace_zbounds_test,
	:gmtvtk_meca_drag_test,
	:gmtvtk_symbol_add_test, :gmtvtk_symbol_drag_test,
	:gmtvtk_symbol_get_pos_test, :gmtvtk_symbol_ui_drag_test, :gmtvtk_sym_debug_test, :gmtvtk_dblclick_test, :gmtvtk_view_key_test, :gmtvtk_draw_tool_test, :gmtvtk_draw_preview_layer_test, :gmtvtk_wrong_thread_trace_test, :gmtvtk_poly_shape_test, :gmtvtk_poly_vertex_test, :gmtvtk_arrow_style_test, :gmtvtk_xyplot_arrow_style_test,
	:gmtvtk_symbol_click_jitter_test, :gmtvtk_symbol_layer_test, :gmtvtk_symbol_remove_test, :gmtvtk_seismicity_send_test, :gmtvtk_active_axes_test, :gmtvtk_symbol_table_test, :gmtvtk_symbol_toplayer_test, :gmtvtk_pixel_count_test, :gmtvtk_symbol_hover_test,
	:gmtvtk_send_ctrlc_test, :gmtvtk_clipboard_get_test, :gmtvtk_camera_get_test,
	:gmtvtk_vector_ground_gap_test, :gmtvtk_clamp_drape_gap_test, :gmtvtk_overlay_probe_test,
	:gmtvtk_nswing_enter_test, :gmtvtk_nswing_level0_test, :gmtvtk_nest_rules_view_test,
	:gmtvtk_visible_region_test,
	:gmtvtk_swipe_btn_enabled_test, :gmtvtk_swipe_set_mode_test,
	:gmtvtk_link_toggle_test, :gmtvtk_link_peek_test, :gmtvtk_link_state_test,
	:gmtvtk_swipe_click_test, :gmtvtk_right_click_test, :gmtvtk_right_button_test,
	:gmtvtk_euler_open_dialog_test, :gmtvtk_euler_close_dialog_test, :gmtvtk_euler_targets_test,
	:gmtvtk_euler_arm_pick_test, :gmtvtk_euler_pick_deliver_test,
	:gmtvtk_euler_parked_test, :gmtvtk_euler_delete_dialog_test,
	:gmtvtk_oc_open_dialog_test, :gmtvtk_oc_close_dialog_test, :gmtvtk_oc_delete_dialog_test,
	:gmtvtk_oc_parked_test, :gmtvtk_oc_state_test, :gmtvtk_oc_select_test,
	:gmtvtk_ceuler_open_dialog_test, :gmtvtk_ceuler_set_test, :gmtvtk_ceuler_read_test,
	:gmtvtk_ceuler_compute_test, :gmtvtk_ceuler_stop_test, :gmtvtk_ceuler_delete_dialog_test,
	:gmtvtk_ceuler_adopt_test, :gmtvtk_menu_trigger_test, :gmtvtk_menu_dump_test,
	:gmtvtk_window_menu_trigger_test, :gmtvtk_window_exists_test, :gmtvtk_pt_picker_shot_test,
	:gmtvtk_earthregions_list_test, :gmtvtk_earthregions_pick_test, :gmtvtk_earthregions_code_test,
	:gmtvtk_earthregions_region_test, :gmtvtk_earthregions_type_test,
	:gmtvtk_compute_euler_progress,
	:gmtvtk_aqua_side_rgb_test,       # per-side mean RGB off the live tsunami texture
	:gmtvtk_aqua_hold_arrow_test,     # hold the slice slider's < / > down for real, report the travel
	:gmtvtk_aqua_arrow_press_test,    # press / release an arrow, no pumping (the app's pump drives it)
	:gmtvtk_aqua_slider_value_test,   # the slice slider's value, no pumping
	:gmtvtk_render_count_test,        # renders that reached the screen since the last reset
	:gmtvtk_paint_log_test,           # slider value at every paint of the 3-D view
	:gmtvtk_axes_sets_test,           # EVERY axes set: name|shown|onscreen|zlock|z0|z1 per line
	:gmtvtk_image_tex_hash_test,      # hash + dims of an image extra's texture bytes
	:gmtvtk_aqua_arrow_screen_test,   # screen pos of an arrow, for REAL OS mouse input
	:gmtvtk_aqua_arrow_under_cursor_test,   # is that arrow the widget under the OS cursor (Qt's answer)
	:gmtvtk_view_fixed_size_test,     # pin the 3-D view widget size (comparable captures)
	:gmtvtk_objtree_checks_test,      # Scene Objects tree with each row's checkbox state
	:gmtvtk_objrow_click_test,        # click a row's checkbox by label path, as the user does
	:gmtvtk_objrow_menu_pick_test,    # press a row by its label and pick an item of the menu it opens
	:gmtvtk_line_menu_trace_test,     # what the last line-menu click saw, and why it gave up
	:gmtvtk_aqua_edit_tip_test,       # type into a dialog line edit, finish the edit, read its hover text
	:gmtvtk_aqua_check_test,          # tick a dialog checkbox by name, its handler runs
	:gmtvtk_aqua_eta_curve_test,      # the eta(x) figure's live curve: point count + sum of y
	:gmtvtk_aqua_show_eta_test,       # put the eta(x) figure up through the Cinema tab's own box
	:gmtvtk_aqua_set_prof_range_test, # the Cinema profile x0/length boxes (the span the host is asked for)
	:gmtvtk_widget_enabled_test,      # is a named widget enabled? (the benchmark lock, on the widget)
	:gmtvtk_window_active_test,       # is a named top-level window the active (front) one?
	:gmtvtk_hide_windows_test,        # park the run's windows off the user's screen (runtests.jl)
	:gmtvtk_press_return_test,        # press Return in a named widget of a named window
	:gmtvtk_window_owned_test,        # is a named top-level window OWNED (can never go behind its owner)?
	:gmtvtk_crs_select_test, :gmtvtk_project_crs_test, :gmtvtk_crs_chip_test, :gmtvtk_crs_chip_pick_test, :gmtvtk_set_crs_select_callback,   # the CRS selector, driven like a user

	:gmtvtk_platecalc_open_dialog_test, :gmtvtk_platecalc_close_dialog_test,
	:gmtvtk_platecalc_delete_dialog_test, :gmtvtk_platecalc_parked_test,
	:gmtvtk_platecalc_select_test, :gmtvtk_platecalc_calc_test,
	# Make movie: opened through this dll's OWN hook, which inserts the production-made Scene* into
	# this dll's live-scene set first -- see the file-static note above.
	:gmtvtk_movie_open_dialog_test, :gmtvtk_movie_close_dialog_test,
	:gmtvtk_movie_parked_test, :gmtvtk_movie_delete_dialog_test,
	:gmtvtk_landmask_open_dialog_test, :gmtvtk_landmask_leave_dialog_test,
	:gmtvtk_landmask_parked_test, :gmtvtk_landmask_delete_dialog_test,
	:gmtvtk_overlay_seg_colors_test, :gmtvtk_line_save_offers3d_test, :gmtvtk_hydro_open_dialog_test, :gmtvtk_hydro_leave_dialog_test, :gmtvtk_hydro_parked_test, :gmtvtk_hydro_delete_dialog_test,
	:gmtvtk_ttt_open_dialog_test, :gmtvtk_ttt_leave_dialog_test, :gmtvtk_ttt_parked_test, :gmtvtk_ttt_delete_dialog_test, :gmtvtk_ttt_place_source_test, :gmtvtk_ttt_src_fill_test,
	:gmtvtk_synthterrain_open_dialog_test, :gmtvtk_gridcalc_open_dialog_test, :gmtvtk_gridcalc_leave_dialog_test, :gmtvtk_gridcalc_parked_test,
	:gmtvtk_gridcalc_delete_dialog_test, :gmtvtk_gridcalc_compute_test, :gmtvtk_gridcalc_close_button_test, :gmtvtk_gridcalc_type_test, :gmtvtk_objicon_test, :gmtvtk_objicon_png_test, :gmtvtk_set_menu_seg_test, :gmtvtk_overlay_nseg_test,
	:gmtvtk_set_gridcalc_callback,    # NOT test-only -- mirrored: this dll's Grid calculator Compute calls Julia too
	:gmtvtk_hover_readout_test,       # the status-bar readout after a genuine mouse move over (x,y)
	:gmtvtk_grdblend_open_dialog_test, :gmtvtk_grdblend_leave_dialog_test, :gmtvtk_grdblend_parked_test,
	:gmtvtk_grdblend_delete_dialog_test, :gmtvtk_grdblend_feed_test, :gmtvtk_grdblend_pick_test,
	:gmtvtk_grdblend_region_test, :gmtvtk_grdblend_scan_test, :gmtvtk_grdblend_key_test,
	:gmtvtk_set_grdblend_callbacks,   # NOT test-only -- mirrored here so the map can read headers
	:gmtvtk_dgt_open_dialog_test, :gmtvtk_dgt_leave_dialog_test, :gmtvtk_dgt_parked_test,
	:gmtvtk_dgt_use_region_test, :gmtvtk_dgt_delete_dialog_test,
	:gmtvtk_scene_borrowed_test,      # does the test dll still count a (borrowed) window as alive?
	:gmtvtk_platecalc_read_test, :gmtvtk_platecalc_map_click_test, :gmtvtk_platecalc_map_test,
	:gmtvtk_set_faultgeom_callback,   # NOT test-only -- dlsym'd here too so we can mirror the
	                                  # callback registration into this dll's own global.
	:gmtvtk_set_euler_callback, :gmtvtk_euler_result,   # same, for the Plates dialogs.
	:gmtvtk_set_julia_eval,           # same, for the console-eval bridge (the measure engine the profile uses)
	:gmtvtk_set_julia_complete,       # ...and the console's "is the input complete?" test (continuation lines)
	:gmtvtk_console_history_test,     # the Julia console driven with real key presses
	:gmtvtk_set_ui_dir,               # ditto: the .ui directory is a file-static override per dll.
	:gmtvtk_tile_mesh_test,           # the grid mesh's NaN contract, counted off makeGridTile's output
	:gmtvtk_lod_stats_test,           # the base tile pyramid as it stands: tiles, stand-ins, points, bytes, bounds
	:gmtvtk_set_grid_pin_callbacks,   # NOT test-only -- mirrored: a grid handle released inside this dll unpins too
	:gmtvtk_cloud_select_box_test,    # a Shift+left-drag box over a point cloud (rbAreaPick), as the mouse ends one
	:gmtvtk_line_menu_click_test,     # a line's right-click menu, its item clicked with the mouse (under the menu's grab)
	:gmtvtk_rect_add_test,            # a finished rectangle, through the draw tool's own constructor (polyFinalize)
	:gmtvtk_set_lonlat_box_callback,  # NOT test-only -- mirrored: a projected window's region -> lon/lat (sceneToLonLat)
	:gmtvtk_toplevel_edit_text_test,  # a dialog line edit's text, by window title + objectName
	:gmtvtk_combo_index_test,         # a dialog combo's current index
	:gmtvtk_widget_screen_test, :gmtvtk_objrow_screen_test, :gmtvtk_popup_item_screen_test, :gmtvtk_active_window_test, :gmtvtk_popup_autoclick_os_test, :gmtvtk_autoclick_trace_test, :gmtvtk_overlay_point_screen_test,  # screen positions + a real click inside a menu, for REAL-mouse tests
	:gmtvtk_scene_remove_surface_test, # the base row's Remove (sceneRemoveSurface)
	:gmtvtk_dock_probe_test,          # a dock's geometry ("x,y,w,h,floating,area")
	:gmtvtk_xyplot_click_test, :gmtvtk_xyplot_type_test, :gmtvtk_xyplot_rclick_test, :gmtvtk_xyplot_gallery_menu_test,  # X,Y bar code tools: a click,
	:gmtvtk_xyplot_magbar_dblclick_test, :gmtvtk_xyplot_mag_state_test,               # typing, menus, the bar strip, state
	:gmtvtk_xyplot_misc_state_test,   # what the X,Y Misc menu shows (log X/Y, time mode)
	:gmtvtk_xyplot_drag_test, :gmtvtk_xyplot_sg_state_test,   # a left-drag on the chart; the kept S&G lines
	:gmtvtk_xyplot_legend_test,       # the legend dragged by the mouse; its corner and placement
	:gmtvtk_xyplot_sg_on_test,        # the S&G tool on/off without its unit question
	:gmtvtk_xyplot_menu_test,         # an X,Y menu item chosen
	:gmtvtk_xyplot_objmgr_test,       # an X,Y Object Manager row: click its label, check / uncheck it
	:gmtvtk_dialog_button_test,       # a dialog's push button by objectName: its text, and a click
	:gmtvtk_view_press_test,          # a left click on the view at a true point (an armed pick takes it)
	:gmtvtk_view_click_test, :gmtvtk_sheet_slider_set_test, :gmtvtk_sheet_knob_drag_test, :gmtvtk_toplevel_combo_text_test,          # a plain left click (Qt press + release) on the view, through GLView
	:gmtvtk_xyplot_annot_props_test,  # an X,Y annotation's properties dialog, one control clicked
	:gmtvtk_dialog_tab_test,          # a dialog tab brought to the front, as a click on it does
	:gmtvtk_nodegraph_test,           # the script graph: its box count, a field double-clicked and edited
	:gmtvtk_nodegraph_step_test,      # the script graph: a step added (Add step menu, a box's menu, a drop) or removed
	:gmtvtk_set_remotes_callback,     # NOT test-only -- mirrored: this dll's Remote sensing dialogs call Julia too
	:gmtvtk_colorbar_labels_test,     # a Color Bar row clicked, "Labels…" picked, its dialog filled
	:gmtvtk_colorbar_menu_head_test,  # a Color Bar row clicked: its menu's first row (the CPT in use) + ticked entry
	:gmtvtk_colorbar_fonts_test,      # the fonts the bar on screen is drawn with, off its own text actors
	:gmtvtk_colorbar_fonts_set_test,  # the bar's fonts set through its row's "Fonts…" or a right-click on it
	:gmtvtk_remotes_close_test,       # a Remote sensing dialog's X: parked or deleted
	:gmtvtk_cursor_at_test,            # the real cursor on a true point, for 'c'
	:gmtvtk_play_test,                 # the status bar's Play button of an animated model
	:gmtvtk_splat_sort_test,           # who sorted the Gaussian splats: the card or the processor
)

function _load_test_library()
	_TEST_DLL[] == C_NULL || return
	isfile(_TEST_LIB) || error("$_TEST_LIB_NAME not found at $_TEST_LIB - build it " *
	                           "(Windows: deps/build.bat, Linux: deps/build.sh)")
	InteractiveGMT._load_library()             # ensures VTK/Qt toolchain dirs are already on PATH
	_TEST_DLL[] = Base.Libc.Libdl.dlopen(_TEST_LIB)
	for s in _TEST_SYMBOLS
		_TEST_FNS[s] = Base.Libc.Libdl.dlsym(_TEST_DLL[], s)
	end
	# Mirror the .ui directory into THIS dll, for the same reason the callbacks above are mirrored:
	# the override is a file-static, so the one InteractiveGMT._load_library() pushed reached the
	# production library only. Left unset, this dll falls back to the path compiled into it — the
	# BUILD machine's deps/ui, which does not exist anywhere else — and every dialog it opens through
	# QUiLoader silently fails to load, which reads as "the hook returned 0".
	let uidir = joinpath(InteractiveGMT._PKGROOT, "deps", "ui")
		isdir(uidir) && ccall(_TEST_FNS[:gmtvtk_set_ui_dir], Cvoid, (Cstring,), uidir)
	end
	# The grid pin/unpin pair is a file-static too: a grid handle that dies inside THIS dll (a test hook
	# removing a layer) must release its host pin like one dying in the production library.
	InteractiveGMT._register_grid_pin(s -> _TEST_FNS[s])
	return
end

function _test_fn(sym::Symbol)::Ptr{Cvoid}
	_load_test_library()
	p = get(_TEST_FNS, sym, C_NULL)
	p == C_NULL && error("$_TEST_LIB_NAME missing symbol :$sym")
	return p
end

# Pump the Qt loop until `cond()` is true or `timeout` seconds pass; returns the final `cond()`.
# A GUI effect (a window closing, a dialog going away) lands on the NEXT event-loop turns, and how
# many turns that takes depends on the machine's load: six shards run side by side in the parallel
# run, so ONE pump followed by an assert passes alone and fails there. Assert on this, never on a
# fixed pump count or sleep.
function wait_until(cond::Function; timeout::Real = 20, step::Real = 0.05)
	t0 = time()
	while true
		InteractiveGMT._pump_once()
		cond() && return true
		time() - t0 > timeout && return false
		sleep(step)
	end
end

# Mesh a grid with the real makeGridTile (one tile, whole grid) and count what it built. `Z` is
# indexed Z[i, j] with i along x and j along y (south first), i.e. exactly the BCB memory the builder
# reads. Returns a NamedTuple of the counters gmtvtk_tile_mesh_test documents.
function tile_mesh_stats(Z::Matrix{Float32}; step::Int = 1, holeRim::Bool = false, pixelCells::Bool = false)
	nx, ny = size(Z)
	zb = vec(permutedims(Z))                    # z[i*ny + j]: j fastest
	out = zeros(Float64, 6)
	ok = ccall(_test_fn(:gmtvtk_tile_mesh_test), Cint,
	           (Ptr{Cfloat}, Cint, Cint, Cint, Cint, Cint, Ptr{Cdouble}),
	           zb, nx, ny, step, holeRim, pixelCells, out)
	ok == 1 || error("gmtvtk_tile_mesh_test refused the input")
	return (cells = Int(out[1]), points = Int(out[2]), nan_cells = Int(out[3]),
	        on_nan = Int(out[4]), invented = Int(out[5]), missed = Int(out[6]))
end

# The FFT tool (Mag/Grav > FFT tool, Image > FFT Spectrum) asks Julia for everything it does, so a
# dialog built inside gmtvtk_test.dll needs THIS dll's own g_juliaFFTStuff set.
function register_fftstuff_test()
	fptr = @cfunction((s, c, t, n) -> Base.invokelatest(InteractiveGMT._on_fftstuff, s, c, t, n)::Cint,
	                  Cint, (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Cint))
	ccall(_test_fn(:gmtvtk_set_fftstuff_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# The CRS selector asks Julia for its catalogue, so a dialog built inside gmtvtk_test.dll needs THIS
# dll's own g_juliaCrs set.
function register_crs_select_test()
	fptr = @cfunction((q, o, c) -> Base.invokelatest(InteractiveGMT._on_crs, q, o, c)::Cint,
	                  Cint, (Cstring, Ptr{UInt8}, Cint))
	ccall(_test_fn(:gmtvtk_set_crs_select_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# Open the FFT dialog on `scene` (1 = it is up). `png` non-empty also grabs it, for a layout check.
fft_open(scene::Ptr{Cvoid}, png::AbstractString = "") =
	ccall(_test_fn(:gmtvtk_fft_dialog_test), Cint, (Ptr{Cvoid}, Cstring, Cstring), scene, "", String(png))

# CLICK one of its buttons by objectName -- the real handler runs, exactly as a user click would.
fft_click(scene::Ptr{Cvoid}, button::AbstractString) =
	ccall(_test_fn(:gmtvtk_fft_dialog_test), Cint, (Ptr{Cvoid}, Cstring, Cstring), scene, String(button), "")

# What the two padding boxes ended up holding: (rows, cols).
function fft_sizes(scene::Ptr{Cvoid})
	out = zeros(Cint, 2)
	ccall(_test_fn(:gmtvtk_fft_sizes_test), Cint, (Ptr{Cvoid}, Ptr{Cint}), scene, out)
	return (Int(out[1]), Int(out[2]))
end

# Let THIS dll consider `scene` alive -- `sceneAlive`'s set is a file-static per dll, so anything
# gated on it (parkTool, and every other refuse-to-touch-a-dead-scene path) would otherwise no-op
# on a window the production dll opened. Same mirroring the callback registrations above do.
scene_adopt(scene::Ptr{Cvoid}) =
	ccall(_test_fn(:gmtvtk_scene_adopt_test), Cint, (Ptr{Cvoid},), scene)

# Minimise the FFT dialog (parking it in Scene Objects) or bring it back: 1 = parked, 0 = showing.
# Close the FFT tool this dll opened on `scene` (it is not the production window's to close). 1 = gone.
fft_close(scene::Ptr{Cvoid}) = ccall(_test_fn(:gmtvtk_fft_close_test), Cint, (Ptr{Cvoid},), scene)

fft_park(scene::Ptr{Cvoid}, park::Bool) =
	ccall(_test_fn(:gmtvtk_fft_park_test), Cint, (Ptr{Cvoid}, Cint), scene, park ? Cint(1) : Cint(0))

# The Scene Objects panel as text -- the only proof a result was really PUT IN THE WINDOW.
objrows(scene::Ptr{Cvoid}) =
	unsafe_string(ccall(_test_fn(:gmtvtk_objrows_test), Cstring, (Ptr{Cvoid},), scene))

# grdblend's dialog reads grid headers through its own dll's callback: point THIS dll's copy at Julia.
function _register_grdblend_test()
	h = @cfunction((c) -> Base.invokelatest(InteractiveGMT._on_grdblend_headers, c), Cstring, (Cstring,))
	r = @cfunction((s, c) -> Base.invokelatest(InteractiveGMT._on_grdblend, s, c)::Cint, Cint, (Ptr{Cvoid}, Cstring))
	ccall(_test_fn(:gmtvtk_set_grdblend_callbacks), Cvoid, (Ptr{Cvoid}, Ptr{Cvoid}), h, r)
	return
end

# The console-eval bridge, mirrored into this dll (on = true) or taken back out (on = false). Code
# running INSIDE the test dll — a Ctrl-drag profile driven by gmtvtk_profile_drag_test — measures its
# track through it; without it that code falls back to its no-Julia formula and is not what the app does.
function _register_console_eval_test(on::Bool = true)
	fptr = on ? @cfunction((s, c, b, n) -> Base.invokelatest(InteractiveGMT._console_eval, s, c, b, n),
	                       Cint, (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Cint)) : C_NULL
	ccall(_test_fn(:gmtvtk_set_julia_eval), Cvoid, (Ptr{Cvoid},), fptr)
	cptr = on ? @cfunction(c -> Base.invokelatest(InteractiveGMT._console_complete, c), Cint, (Cstring,)) : C_NULL
	ccall(_test_fn(:gmtvtk_set_julia_complete), Cvoid, (Ptr{Cvoid},), cptr)
	return
end

# The Grid calculator's Compute calls Julia through its dll's own g_juliaGridCalc: a dialog built
# inside gmtvtk_test.dll needs THIS dll's copy set (its list refill also needs the console-eval bridge).
function _register_gridcalc_test()
	fptr = @cfunction((s, c) -> Base.invokelatest(InteractiveGMT._on_gridcalc, s, c)::Cint, Cint, (Ptr{Cvoid}, Cstring))
	ccall(_test_fn(:gmtvtk_set_gridcalc_callback), Cvoid, (Ptr{Cvoid},), fptr)
	_register_console_eval_test(true)
	return
end

function _register_faultgeom_test()
	fptr = @cfunction((a, b, c, d) -> Base.invokelatest(InteractiveGMT._on_faultgeom, a, b, c, d),
	                  Cstring, (Cdouble, Cdouble, Cdouble, Cdouble))
	ccall(_test_fn(:gmtvtk_set_faultgeom_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# The Plates dialogs (Euler rotations, Plate calculator) ASK Julia for their content, so a dialog
# built inside gmtvtk_test.dll needs that dll's own g_juliaEuler set. Julia's answer travels the
# other way through gmtvtk.dll's gmtvtk_euler_result (IG._fn resolves in the production dll), which
# this dll cannot see -- so the wrapper mirrors Julia's own record of the answer
# (InteractiveGMT._euler_last_result) into THIS dll's copy right after the call returns.
function _euler_test_cb(scene::Ptr{Cvoid}, params::Cstring)::Cint
	r = Base.invokelatest(InteractiveGMT._on_euler, scene, params)
	ccall(_test_fn(:gmtvtk_euler_result), Cvoid, (Cstring,), InteractiveGMT._euler_last_result[])
	return r
end

function _register_euler_test()
	fptr = @cfunction(_euler_test_cb, Cint, (Ptr{Cvoid}, Cstring))
	ccall(_test_fn(:gmtvtk_set_euler_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end

# Compute Euler pole: same story as above, plus the run's PROGRESS. Its search reports back through
# gmtvtk_compute_euler_progress on a Julia Timer, and again that lands in the production dll -- so the
# extra sink InteractiveGMT keeps for exactly this is pointed at this dll's copy of the export.
function _register_ceuler_test()
	_register_euler_test()
	InteractiveGMT._CE_EXTRA_PUSH[] = (cur, mx, txt) ->
		ccall(_test_fn(:gmtvtk_compute_euler_progress), Cvoid, (Cint, Cint, Cstring),
		      Cint(cur), Cint(mx), txt)
	return
end

export _test_fn, register_fftstuff_test, register_crs_select_test, fft_open, fft_click, fft_sizes, fft_park, fft_close, scene_adopt, objrows,
	_register_faultgeom_test, _register_euler_test, _register_ceuler_test, _register_console_eval_test

end
