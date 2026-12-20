# libgmtvtk.jl -- load the self-contained Qt6 + VTK viewer DLL and resolve its C API.
#
# The viewer is a shared library (deps/build/gmtvtk.dll, built by deps/build.bat) with a tiny
# C API. Loading happens in the module `__init__` (NOT at top level / precompile time): the
# dlopen handle and the dlsym function pointers are RUNTIME values and cannot be baked into a
# precompiled image. Every ccall fetches its pointer with `_fn(:gmtvtk_...)`.
#
# NOTE: a dlopen'd DLL stays loaded for the life of the Julia session. After rebuilding
# gmtvtk.dll you must start a FRESH Julia session to pick up the changes (an old session also
# keeps the .dll file locked against the linker).

const _PKGROOT = normpath(joinpath(@__DIR__, ".."))

# Libdl without adding it to [deps]: the stdlib module is re-exposed inside Base.
const Libdl = Base.Libc.Libdl

# Where's gmtvtk.dll? Checked in order:
#   1. A LOCAL dev build (deps/build/gmtvtk.dll next to this checkout, from deps/build.bat) --
#      always wins first, so a developer actively rebuilding the DLL never picks up a stale
#      cached copy.
#   2. SHARED_LIB: the depot-wide runtime cache deps/build.jl fetches into
#      (~/.julia/gmtvtk_runtime/deps/build/gmtvtk.dll) -- this is the Pkg.add/Pkg.develop path.
#      It's keyed off the Julia DEPOT itself, not off this package's own (possibly
#      content-hashed, possibly-different-every-update) folder, so the SAME ~200 MB VTK/Qt/TBB
#      runtime is reused across every future update instead of being re-fetched into a new
#      folder each time.
#
# "Wins first" is a PREFERENCE, not a commitment. A local copy that cannot actually be loaded --
# stale (missing a newer export, so dlsym throws and no symbol resolves at all), or left behind by
# an older deps/build.jl that extracted releases straight into this folder, where none of the
# VTK/Qt DLLs sit beside it -- used to end the story: Pkg.build refreshed the SHARED cache that
# the loader then never looked at, so no amount of re-publishing could fix that machine. Both
# candidates are now tried in order and the first one that fully loads wins.
const _LIB_SUBDIR = "build"
const _LIB_NAME = Sys.iswindows() ? "gmtvtk.dll" : Sys.isapple() ? "libgmtvtk.dylib" : "libgmtvtk.so"
# The "what this library needs from the bundle beside it" manifest. ONE name per platform, and it
# must agree with deps/build.jl's REQUIRES_MANIFEST -- this file used to hardcode ".dll_requires",
# so on Linux the check below silently found no manifest and reported nothing, which is precisely
# the population the check exists for.
const _REQUIRES_MANIFEST = Sys.iswindows() ? ".dll_requires" : Sys.isapple() ? ".dylib_requires" : ".so_requires"
const _LOCAL_LIB  = joinpath(_PKGROOT, "deps", _LIB_SUBDIR, _LIB_NAME)
# Everything below that looks at the DISK or the ENVIRONMENT is a FUNCTION, never a const: a const
# is computed when the package is PRECOMPILED and frozen into the cache. These used to be consts,
# so a precompile that ran while deps/build/gmtvtk.dll was briefly absent (renamed aside during a
# relink) baked "only the shared runtime exists" into the cache, and every later `using` loaded
# that old copy -- or nothing -- with the local build sitting right there. Julia does not
# re-precompile when a DLL appears, so the bad answer outlived the condition that produced it.
_shared_lib() = joinpath(first(Base.DEPOT_PATH), "gmtvtk_runtime", "deps", _LIB_SUBDIR, _LIB_NAME)
_lib_candidates() = filter(isfile, unique([_LOCAL_LIB, _shared_lib()]))
# Which one actually loaded -- set by _load_library, since that is only known at runtime.
const _LIB_USED = Ref{String}("")
# Where the binaries are: the folder of the library that LOADED, or before any load, of the one
# that would be tried first.
function _bin_dir()::String
	isempty(_LIB_USED[]) || return dirname(_LIB_USED[])
	c = _lib_candidates()
	return dirname(isempty(c) ? _shared_lib() : first(c))
end
# The ordered-teardown atexit hook is registered once per session (see the end of _load_library).
const _ATEXIT_DONE = Ref{Bool}(false)

# Toolchain runtime DLL dirs (this machine). Dependent DLLs (Qt6*, vtk*) resolve from PATH at
# load time. Override any of these via the matching ENV var BEFORE `using InteractiveGMT`.
#
# A GMTVTK_PACKAGE=ON build (see deps/CMakeLists.txt) drops every VTK/Qt/TBB runtime DLL plus the
# Qt platform plugins (platforms/qwindows.dll, via windeployqt) into deps/build/ next to
# gmtvtk.dll itself -- that's the NSIS-installed / shared-runtime-cache layout, with no VTK/Qt
# toolchain on the destination machine at all. Detect that bundle and point straight at it;
# otherwise fall back to this dev machine's hard-coded toolchain paths (ENV overrides always
# win either way). Read at LOAD time, for the library being loaded (ENV included: a const here read
# the ENV of the precompiling process, so an override set before `using` was silently ignored).
# Returns (vtk_bin, qt_bin, qt_platforms).
function _toolchain_dirs(bin::String)::NTuple{3,String}
	bund = isdir(joinpath(bin, "platforms"))
	vtk  = get(ENV, "INTERACTIVEGMT_VTK_BIN", bund ? bin : raw"C:\programs\compa_libs\VTK-9.6.2\compileds\bin")
	qt   = get(ENV, "INTERACTIVEGMT_QT_BIN",  bund ? bin : raw"C:\programs\Qt6\6.11.1\msvc2022_64\bin")
	plat = get(ENV, "INTERACTIVEGMT_QT_PLAT", bund ? joinpath(bin, "platforms") : raw"C:\programs\Qt6\6.11.1\msvc2022_64\plugins\platforms")
	return (vtk, qt, plat)
end

const _DLL     = Ref{Ptr{Cvoid}}(C_NULL)
const _LIB_FNS = Dict{Symbol,Ptr{Cvoid}}()

# ABI generation this source requires from the library (see gmtvtk_abi_version, 90_c_api.cpp).
# BUMP BOTH TOGETHER whenever a host-facing export's signature changes. Generation 2 = every grid
# buffer is handed over with its layout code; a generation-1 library reads such a buffer transposed
# and shows vertical stripes, with no error anywhere — hence the check.
# Generation 4 = gmtvtk_serialize_texts takes an `includeGroups` flag and emits the group tag as its
# own field; a generation-3 library reads the flag as garbage and its lines are one field short.
# Generation 5 = the vector snapshots Save Session grew onto: overlays carry their group tag, symbols
# their oneShot/hasScale/hasRGB flags + per-point size/colour, and rulers have a serializer of their
# own. Field counts changed, so a generation-4 library's lines parse as garbage here.
# Generation 6 = gmtvtk_add_poly_full takes a trailing `groupName`, so a tool that paints several
# polygons in one action (Geography > Sun and terminators) can fold them under one Scene Objects row.
# A generation-5 library is handed one argument too many and reads the fill values shifted.
# Generation 7 = gmtvtk_set_shade_intensity_h takes a trailing `side`, because an Aquamoto tsunami
# layer has TWO surfaces (water on the live stage, land on the static bathymetry) and one reflectance
# cannot describe both. A generation-6 library reads that argument as garbage.
# Generation 8 = gmtvtk_set_cube_warp exists and gmtvtk_set_view_mode_h accepts mode 3 (the QSC cube
# body). A generation-7 library has no cube: the warp push finds no symbol and mode 3 falls through
# its view-mode switch, leaving the window in whatever mode it was already in.
# Generation 9 = gmtvtk_set_cube_axes_zrange takes the cube element's NAME as its second argument: the
# Z pin belongs to the axes set that cube's layers own, not to the window (it used to be honoured for
# the base surface only, so an extra-mounted cube's box jumped on every layer). A generation-8 library
# reads the name pointer as zmin and pins garbage.
# Generation 10 = the mesh doors take a per-VERTEX RGB array. `gmtvtk_view_fv` and
# `gmtvtk_promote_fv_h` gained `vertrgb` right after `facergb`, and `gmtvtk_add_mesh_h` gained both
# (it took no colours at all, so the same mesh arrived coloured when it promoted an empty launcher
# and height-shaded when it landed as an extra). A mesh file's own colours are per VERTEX -- PLY
# red/green/blue, glTF COLOR_0 -- and there was nowhere to put them. Every argument after the
# insertion point shifts, so a generation-9 library reads `facez` as the vertex colours.
# Generation 11/12 = gmtvtk_aqua_set_eta_curves_h exists: the Aquamoto η(x) figure takes its curves
# from the HOST — a reference curve (a benchmark's analytic solution) and, for a model that is not one
# grid (benchmark 1 stitches three nesting levels), the model curve itself. Earlier libraries have no
# such export, so the push finds no symbol.
# Generation 13 = the magfield texture CALLBACK takes `which` and `date` ahead of its buffer. Its
# setter's signature did not change, so a mismatched pair looks perfectly linked and then dies on the
# first call — the callback's own signature is host-facing ABI like any export (90_c_api.cpp).
# Generation 14 = gmtvtk_symbol_set_world_size_h, a NEW export the Satellite tool calls on every plot
# (the spacecraft body is world-sized, not screen-constant). A generation-13 library has no such
# symbol, so the call finds nothing.
# Generation 15 = gmtvtk_fit_camera_for_orbit_h, called on every orbit plot so a high orbit (a
# geostationary satellite is 6.6 Earth radii out) is not drawn outside the camera's field.
# Generation 16 = gmtvtk_capture_view_rgb -> gmtvtk_capture_view_rgba: the globe/cube whole-view
# capture the script export plots now returns FOUR bands, with the window background transparent.
# Generation 18 = gmtvtk_add_mesh_h takes `geog` and `zscale` before `name`: an extra mesh layer's own
# lon/lat flag and vertical scale (its layer VE). Without them a lon/lat mesh added beside another was
# drawn at VE 1, metres tall on degrees. A generation-17 library reads `geog` as the name pointer.
const _ABI_REQUIRED = 18
# What the library that ACTUALLY loaded reports (1 = the export is absent, i.e. it predates the grid
# layout code). Read by `_grid_zbuf` (drop.jl): a library that cannot be told a buffer's layout is
# never handed a row-major one.
const _LIB_ABI = Ref{Int}(0)
_lib_abi() = _LIB_ABI[]

# Every exported C-API symbol resolved at load time.
const _LIB_SYMBOLS = (
	:gmtvtk_view_grid, :gmtvtk_view_demo, :gmtvtk_process_events,
	:gmtvtk_add_overlay, :gmtvtk_add_overlay_h, :gmtvtk_add_overlay_ex_h, :gmtvtk_add_overlay_ex2_h, :gmtvtk_add_overlay_ex3_h, :gmtvtk_add_overlay_ex4_h, :gmtvtk_ask_two_choices_h, :gmtvtk_ask_save_path_h, :gmtvtk_write_vtk_image, :gmtvtk_add_overlay_bounded_h, :gmtvtk_get_display_bounds_h,
	:gmtvtk_overlay_points_h, :gmtvtk_remove_overlay_group_h, :gmtvtk_remove_symbols_h,
	:gmtvtk_remove_polys_h, :gmtvtk_label_width_world_h, :gmtvtk_set_group_master_h, :gmtvtk_set_grid_group_h,
	:gmtvtk_add_overlay_gapped_h, :gmtvtk_world_per_pixel_h, :gmtvtk_dblclick_test,
	:gmtvtk_add_symbols_h, :gmtvtk_add_symbols_ex_h, :gmtvtk_symbol_set_table_h, :gmtvtk_is_alive,
	:gmtvtk_add_arrows_h, :gmtvtk_arrows_set_rgb_h, :gmtvtk_arrows_get_uv_h, :gmtvtk_arrows_set_style_h,
	:gmtvtk_arrow_style_get_h, :gmtvtk_arrow_style_set_h,
	:gmtvtk_symbol_set_world_size_h, :gmtvtk_fit_camera_for_orbit_h,
	:gmtvtk_add_curtain_h, :gmtvtk_add_curtain_file_h,
	:gmtvtk_view_points, :gmtvtk_promote_points_h, :gmtvtk_selection_count, :gmtvtk_get_selection,
	:gmtvtk_get_selection_xyz, :gmtvtk_set_cloud_selection_callback,   # a cloud selection reaches the REPL (points.jl)
	:gmtvtk_set_object_visible, :gmtvtk_set_grid_frame_h, :gmtvtk_set_axes_shown_h, :gmtvtk_set_extra_owner_h, :gmtvtk_restack_grid_h, :gmtvtk_raster_layers_h, :gmtvtk_refit_view_h,
	:gmtvtk_view_fv, :gmtvtk_promote_fv_h, :gmtvtk_set_julia_eval, :gmtvtk_set_julia_complete, :gmtvtk_set_console_history_path,:gmtvtk_set_table, :gmtvtk_set_matrix_table, :gmtvtk_set_text_table,:gmtvtk_log_error, :gmtvtk_log_info,
	:gmtvtk_error_box, :gmtvtk_get_xfac,
	:gmtvtk_take_messages, :gmtvtk_shutdown, :gmtvtk_set_headless,   # Qt's own warnings -> the failure sink; ordered teardown
	:gmtvtk_save_png, :gmtvtk_orbit, :gmtvtk_set_stereo,
	:gmtvtk_set_view_azel_h, :gmtvtk_get_view_azel_h, :gmtvtk_grid_row_h, :gmtvtk_set_title_extra_h,
	:gmtvtk_layer_is_image_h, :gmtvtk_has_extern_shade_h, :gmtvtk_set_relief_look_h,
	:gmtvtk_set_relief_look_side_h, :gmtvtk_clear_shade_side_h, :gmtvtk_has_extern_shade_side_h,
	:gmtvtk_show_illumination_h,
	:gmtvtk_open_empty, :gmtvtk_open_empty_offscreen,
	:gmtvtk_busy_show, :gmtvtk_busy_close, :gmtvtk_busy_text,      # the app's ONE busy notice (no-dead-time law)
	:gmtvtk_set_drop_callback, :gmtvtk_set_paste_callback, :gmtvtk_add_surface_h,
	:gmtvtk_promote_surface_h, :gmtvtk_replace_base_grid_h, :gmtvtk_show_layer_image_h, :gmtvtk_show_layer_rgba_h,
	:gmtvtk_aqua_set_land_cpt_h, :gmtvtk_aqua_set_bathy_h, :gmtvtk_aqua_set_var_label_h,
	:gmtvtk_aqua_set_ram_loaded_h,
	:gmtvtk_aqua_queue_open,
	:gmtvtk_aqua_set_eta_curves_h,
	:gmtvtk_aqua_set_benchmark_h,
	:gmtvtk_remove_grid_h, :gmtvtk_remove_image_h, :gmtvtk_set_transplant_undo, :gmtvtk_unfold_scene_objects_h,
	:gmtvtk_open_vtk_h, :gmtvtk_add_mesh_h, :gmtvtk_add_isosurface_h, :gmtvtk_isosurface_count, :gmtvtk_isosurface_take, :gmtvtk_add_volume_h, :gmtvtk_volume_slices_h, :gmtvtk_volume_shade_h, :gmtvtk_volume_zaxis_h, :gmtvtk_volume_slice_at_h, :gmtvtk_volume_polar_h, :gmtvtk_volume_polar_map_h, :gmtvtk_volume_polar_map_depth_h, :gmtvtk_volume_polar_map_state_h,:gmtvtk_volume_limit_h, :gmtvtk_volume_dialog_opacity_h, :gmtvtk_volume_basemap_h, :gmtvtk_volume_polar_scale_h, :gmtvtk_volume_polar_state_h, :gmtvtk_volume_polar_range_h, :gmtvtk_volume_polar_shade_h, :gmtvtk_show_new_element_h, :gmtvtk_reframe_z_h,
	:gmtvtk_grow_z_frame_h,
	:gmtvtk_reframe_named_h,
	:gmtvtk_swipe_select_mode_h,
	:gmtvtk_has_surface, :gmtvtk_has_element_h, :gmtvtk_active_grid_name_h, :gmtvtk_base_name_h, :gmtvtk_close, :gmtvtk_add_recent,
	:gmtvtk_set_cpt, :gmtvtk_set_cpt_grid, :gmtvtk_set_cpt_name_h, :gmtvtk_active_grid_tag_h, :gmtvtk_stretch_cpt_h,:gmtvtk_grid_rgb_at, :gmtvtk_raise, :gmtvtk_set_crs,
	:gmtvtk_set_palette_callback, :gmtvtk_set_bands_callback,
	:gmtvtk_set_title_h, :gmtvtk_set_surface_name_h,
	:gmtvtk_set_basemap_callback, :gmtvtk_set_basemap_logo, :gmtvtk_set_basemap_icon, :gmtvtk_set_about_info,
	:gmtvtk_set_tiles_callback, :gmtvtk_set_tiles_world, :gmtvtk_tiles_set_bg, :gmtvtk_tiles_log,
	:gmtvtk_tiles_set_footprints, :gmtvtk_tiles_set_releases, :gmtvtk_tiles_test,
	:gmtvtk_set_lidar_callback, :gmtvtk_set_lidar_image, :gmtvtk_lidar_set_tiles, :gmtvtk_lidar_status,
	:gmtvtk_set_oceancolor_callback, :gmtvtk_oc_set_tile, :gmtvtk_oc_status, :gmtvtk_oc_cache_info,
	:gmtvtk_oc_ask_login, :gmtvtk_oc_message, :gmtvtk_oc_set_products,
	:gmtvtk_oc_attach_grid_button_h,
	:gmtvtk_oc_progress_begin, :gmtvtk_oc_progress_set, :gmtvtk_oc_progress_end, :gmtvtk_oc_queue_place,
	:gmtvtk_set_bgregion_callback, :gmtvtk_set_newwindow_callback, :gmtvtk_set_save_callback,
	:gmtvtk_set_save_geotiff_callback, :gmtvtk_set_move_callback, :gmtvtk_set_img_stretch_callback,
	:gmtvtk_set_geography_callback, :gmtvtk_set_lonlat_box_callback, :gmtvtk_set_srs_xy_callback, :gmtvtk_overlay_to_front_h, :gmtvtk_add_image_sheet_h, :gmtvtk_remove_image_sheets_h, :gmtvtk_sheet_slider_h, :gmtvtk_sheet_select_h, :gmtvtk_set_tides_callback, :gmtvtk_set_tidemodel_callback, :gmtvtk_set_earthtide_callback,
	:gmtvtk_set_solar_callback, :gmtvtk_solar_report,
	:gmtvtk_set_solid_callback, :gmtvtk_set_grdsample_callback, :gmtvtk_set_gridmeta_callback,
	:gmtvtk_set_dimfun_callback, :gmtvtk_set_nswing_callback,
	:gmtvtk_set_save_session_callback, :gmtvtk_set_load_session_callback, :gmtvtk_load_session_h,
	:gmtvtk_set_save_portable_session_callback,
	:gmtvtk_serialize_overlays, :gmtvtk_serialize_symbols, :gmtvtk_layer_display, :gmtvtk_layer_pbr,
	:gmtvtk_symbol_set_flags_h,         # session rebuild: a symbol layer's oneShot + tideGauge flags
	:gmtvtk_window_screenshot,
	:gmtvtk_scene_state_full, :gmtvtk_apply_scene_state, :gmtvtk_serialize_texts,
	# View mode (0 = 3-D, 1 = flat 2-D map, 2 = globe / geographic orthographic). The globe is refused
	# for non-geographic data, which is why the setter answers with the mode it actually landed in.
	:gmtvtk_set_view_mode_h, :gmtvtk_get_view_mode_h, :gmtvtk_set_cube_warp,
	# Clamp a vector element (or a whole tagged group) onto the surface below it. The importer of an
	# x,y dataset calls this instead of draping the vertices itself — one clamp, and the source z survives.
	:gmtvtk_line_clamp_h,
	# Tag a GSHHG coastline overlay with its resolution: its menu then offers Mask > Land/Ocean.
	:gmtvtk_overlay_set_coastres_h,
	:gmtvtk_serialize_polys, :gmtvtk_add_poly_full, :gmtvtk_serialize_faults, :gmtvtk_add_nested_rect,
	:gmtvtk_serialize_rulers, :gmtvtk_add_ruler_h, :gmtvtk_set_vector_visible_h,
	:gmtvtk_serialize_vector_h, :gmtvtk_vector_info_h, :gmtvtk_set_euler_callback, :gmtvtk_euler_result,
	:gmtvtk_set_lineops_callback, :gmtvtk_lineops_result, :gmtvtk_vector_names_h, :gmtvtk_remove_vector_h,
	:gmtvtk_compute_euler_progress,
	:gmtvtk_refresh_fault_planes, :gmtvtk_overlay_style_h, :gmtvtk_set_overlay_style_h,
	:gmtvtk_set_igrf_point_callback, :gmtvtk_set_igrf_grid_callback, :gmtvtk_set_igrf_file_callback,
	:gmtvtk_set_rtp3d_callback,
	:gmtvtk_set_ttt_callback,           # Tsunamis > Tsunami travel times (src/tsunamittt.jl)
	:gmtvtk_set_ecmwf_callback,         # Copernicus > ERA5 / ECMWF download (src/ecmwf.jl)
	:gmtvtk_set_ecv_callback,           # Copernicus > Essential Climate Variables (src/ecv.jl)
	:gmtvtk_set_fftstuff_callback,
	:gmtvtk_set_gravmag3d_callback, :gmtvtk_set_grdgravmag3d_callback, :gmtvtk_set_grdredpol_callback, :gmtvtk_set_manual_callback, :gmtvtk_set_grdgradient_callback, :gmtvtk_set_grdseamount_callback,
	:gmtvtk_set_hillshade_callback, :gmtvtk_set_shade_intensity_h, :gmtvtk_set_warmup_callback,
	:gmtvtk_set_daynight_h,             # day/night terminator, as a colour factor (src/solar.jl)
	:gmtvtk_set_import_gmt_callback,
	:gmtvtk_set_binarize_callback, :gmtvtk_binarize_set_histogram, :gmtvtk_binarize_set_preview, :gmtvtk_binarize_set_data_range,
	:gmtvtk_set_vectorwizard_callback, :gmtvtk_vectorwizard_set_preview, :gmtvtk_vectorwizard_set_text,
	:gmtvtk_overlay_set_filled_h, :gmtvtk_overlay_set_vwkey_h, :gmtvtk_grid_share_zscale_h,
	:gmtvtk_overlay_set_tool_pick_h,     # a tool's guide line its dialog can be pointed at (src/swot.jl)
	:gmtvtk_overlay_set_tiles_box_h,     # a line standing for a lon/lat box: its menu opens the Tiles Tool (geocode.jl)
	:gmtvtk_overlay_set_background_box_h,  # a field polygon on a bare window: "Get me a background" (RemoteS HLS)
	:gmtvtk_set_click_tool_h,            # a plain click in the view goes to a scene dialog (s2products.jl, landsat.jl)
	:gmtvtk_set_image_histo_callback, :gmtvtk_set_grid_histo_callback, :gmtvtk_histo_set_counts, :gmtvtk_histo_set_bands, :gmtvtk_histo_offer_display8,
	:gmtvtk_set_image_enhance_callback, :gmtvtk_enhance_set_band, :gmtvtk_enhance_set_auto_limits, :gmtvtk_enhance_set_data_range,
	:gmtvtk_set_rgb_scatter_callback, :gmtvtk_set_forget_callback,
	:gmtvtk_set_grid_pin_callbacks,   # the viewer keeps grid buffers in place; Julia pins them (drop.jl _ZPINS)
	:gmtvtk_set_image_resize_callback, :gmtvtk_resize_set_size, :gmtvtk_set_floodfill_callback,
	:gmtvtk_set_classify_callback, :gmtvtk_classify_set_classes,
	:gmtvtk_image_set_palette_h, :gmtvtk_image_set_ramp_h, :gmtvtk_image_apply_cpt_h, :gmtvtk_image_set_class_names_h, :gmtvtk_image_set_has_orig_h, :gmtvtk_image_set_dn_h, :gmtvtk_image_set_dn_view_h, :gmtvtk_active_element_h, :gmtvtk_displayed_at_h,
	:gmtvtk_set_image_flip_callback, :gmtvtk_image_set_pixels_h, :gmtvtk_image_set_alpha_mask_h, :gmtvtk_set_shade_intensity_named_h, :gmtvtk_set_grid_categorical_h, :gmtvtk_overlay_set_river_net_h, :gmtvtk_overlay_seg_colors_h,
	:gmtvtk_set_rgbexplore_callback, :gmtvtk_rgbexp_set_thumbs, :gmtvtk_image_set_rgb_h,
	:gmtvtk_set_mask_flag_h, :gmtvtk_set_stream_base_flag_h, :gmtvtk_set_source_files_h, :gmtvtk_set_source_bands_h, :gmtvtk_set_spectral_cube_h, :gmtvtk_set_band_row_callback, :gmtvtk_set_source_tables_h, :gmtvtk_set_table_row_callback, :gmtvtk_xyplot_page_id, :gmtvtk_xyplot_show_page_id, :gmtvtk_replace_extra_grid_h, :gmtvtk_image_probe_h, :gmtvtk_scene_row_click_h, :gmtvtk_scene_child_row_click_h, :gmtvtk_layer_opacity_h,
	:gmtvtk_set_clipgrid_callback, :gmtvtk_set_empilhador_callback, :gmtvtk_set_gridcalc_callback, :gmtvtk_set_synthterrain_callback, :gmtvtk_set_grdtrend_callback, :gmtvtk_set_grdlandmask_callback, :gmtvtk_set_grdblend_callbacks, :gmtvtk_set_grdfilter_callback, :gmtvtk_set_grdfft_callback, :gmtvtk_set_grdhisteq_callback, :gmtvtk_set_xyz2grd_callback, :gmtvtk_set_grdfill_callback, :gmtvtk_set_trend2d_callback, :gmtvtk_set_cptbuild_callback,
	:gmtvtk_set_gravfft_callback, :gmtvtk_set_grdrotater_callback, :gmtvtk_set_talwani2d_callback,
	:gmtvtk_set_talwani3d_callback, :gmtvtk_set_greenspline_callback,
	:gmtvtk_set_gmtflexure_callback, :gmtvtk_set_grdflexure_callback,
	:gmtvtk_set_grdvolume_callback, :gmtvtk_set_gravprisms_callback,
	:gmtvtk_set_grdvector_callback, :gmtvtk_set_earthregions_callback,
	:gmtvtk_earthregions_set_listing, :gmtvtk_earthregions_set_region, :gmtvtk_earthregions_set_plot,
	:gmtvtk_set_dgt_callback, :gmtvtk_dgt_log, :gmtvtk_set_emodnet_callback, :gmtvtk_emodnet_log, :gmtvtk_emodnet_set_tiles, :gmtvtk_lidar_set_bg,
	:gmtvtk_set_ipma_callback, :gmtvtk_ipma_add_frame, :gmtvtk_ipma_set_bg, :gmtvtk_ipma_grab_frame, :gmtvtk_ipma_test,
	:gmtvtk_set_gadm_callback, :gmtvtk_gadm_set_listing, :gmtvtk_gadm_set_countries, :gmtvtk_set_interpolate_callback, :gmtvtk_set_cubemeta_callback,:gmtvtk_set_project_callback, :gmtvtk_set_ui_dir,
	:gmtvtk_overlay_set_table_h,
	:gmtvtk_vector_points_count_h, :gmtvtk_vector_points_get_h, :gmtvtk_vector_points_set_h,
	:gmtvtk_vector_unmapped_h,
	:gmtvtk_set_seismicity_callback,
	:gmtvtk_set_faultgeom_callback,
	:gmtvtk_set_elastic_callback, :gmtvtk_set_importfault_callback, :gmtvtk_add_fault_h,
	:gmtvtk_add_fault_geom_h, :gmtvtk_set_modelslip_callback, :gmtvtk_add_slip_patches_h,
	:gmtvtk_set_fault_demo_callback,
	:gmtvtk_set_magfield_callback,
	:gmtvtk_set_magfield_poles_callback,
	:gmtvtk_set_magfield_coast_callback,
	:gmtvtk_set_magfield_mask_callback,
	:gmtvtk_set_okada_inset_callback,
	:gmtvtk_set_workspace_callback, :gmtvtk_workspace_show_h,
	:gmtvtk_daylength_test, :gmtvtk_set_daylength_callback,
	:gmtvtk_set_whereami_callback,
	:gmtvtk_set_crs_select_callback, :gmtvtk_crs_select,
	:gmtvtk_set_focal_callback, :gmtvtk_add_meca_h, :gmtvtk_set_meca_infos_h, :gmtvtk_add_text_h, :gmtvtk_add_texts_h, :gmtvtk_add_texts_ex_h,
	:gmtvtk_set_meca_props_callback, :gmtvtk_remove_meca_group_h,
	:gmtvtk_set_cube_layer_callback, :gmtvtk_set_cube_loadall_callback, :gmtvtk_set_cube_axes_zrange, :gmtvtk_show_cube_layer_dialog,
	:gmtvtk_cube_flat_mode, :gmtvtk_mark_cube, :gmtvtk_pick_netcdf_var,
	:gmtvtk_set_cube_slider_callback, :gmtvtk_mark_element_cube, :gmtvtk_set_cube_save_callback, :gmtvtk_set_cube_cpt_callback, :gmtvtk_cube_dock_saveable_h, :gmtvtk_cube_dock_images_h, :gmtvtk_cube_dock_inram_h, :gmtvtk_cube_dock_labels_h, :gmtvtk_set_cube_follow_callback, :gmtvtk_cube_dock_retarget_h,
	:gmtvtk_scene_state, :gmtvtk_colorbar_labels_h,
	:gmtvtk_frame_for_image_h, :gmtvtk_fit2d, :gmtvtk_hide_surface,
	:gmtvtk_hide_other_grids, :gmtvtk_hide_other_images,
	:gmtvtk_capture_rect_rgb, :gmtvtk_capture_rect_databaked, :gmtvtk_free_rgb, :gmtvtk_get_crs, :gmtvtk_reframe_h,
	:gmtvtk_lod_settle_h,          # drive the tile pyramid to convergence before grabbing its pixels
	:gmtvtk_pref_nan_color, :gmtvtk_setting_get, :gmtvtk_setting_set,        # THE Preferences NaN fill colour, for a host that paints NaNs itself
	:gmtvtk_set_capture_scale_h,   # magnification gmtvtk_capture_rect_rgb photographs a window at
	:gmtvtk_set_render_size_h,     # size a window's GL surface, for a window that exists to be photographed
	:gmtvtk_make_photo_window_h,   # …and take it off the screen + strip its chrome: a render target, never seen
	:gmtvtk_aquamoto_open_h,       # the Geophysics > Tsunamis > Aquamoto menu act, reachable from the host
	:gmtvtk_pbr_render_offscreen,  # method 1: VTK's PBR render into an offscreen buffer — no window at all
	:gmtvtk_pbr_render_offscreen_tex,  # …the same render with the albedo as a TEXTURE (Aquamoto "Sat img")
	:gmtvtk_aqua_layer_rgb_h,      # the tsunami layer picture (aquaBakeNodes): Rendered image, Water/Land side
	:gmtvtk_grid_picture_h,        # the picture a grid layer displays: File > Save Image on a grid
	:gmtvtk_vector_shown_h,        # is the vector element X on screen (GMT.jl script skips unchecked rows)
	:gmtvtk_line_pen_h,            # the on-screen pen of a named polygon / ruler track (GMT.jl script)
	:gmtvtk_aqua_set_side_rgb_h,   # method 1 on a tsunami side: VTK's render of its surface, pushed
	:gmtvtk_aqua_side_light_h,     # a tsunami side's own sun + material, for that render
	:gmtvtk_aqua_side_method_h,    # the method a tsunami side carries, as the viewer holds it
	:gmtvtk_aqua_set_land_plain_h, # "Sat img": the land side shows the photograph unlit
	:gmtvtk_image_set_draped_h,    # drape an image extra on the grid (its "Drape" menu item)
	:gmtvtk_show_profile_xy,
	:gmtvtk_xyplot_open, :gmtvtk_xyplot_add_series, :gmtvtk_xyplot_clear,
	:gmtvtk_xyplot_is_alive, :gmtvtk_xyplot_close, :gmtvtk_xyplot_raise, :gmtvtk_xyplot_bring_front,:gmtvtk_xyplot_set_owner,
	:gmtvtk_xyplot_set_callback, :gmtvtk_xyplot_set_labels, :gmtvtk_xyplot_set_info,
	:gmtvtk_xyplot_add_now_cross, :gmtvtk_xyplot_add_bars,
	:gmtvtk_xyplot_set_analysis_callback, :gmtvtk_open_profile_in_xyplot,
	:gmtvtk_xyplot_set_seed_callback, :gmtvtk_xyplot_set_xtime, :gmtvtk_xyplot_set_logscale,
	:gmtvtk_xyplot_set_plot_type, :gmtvtk_xyplot_set_page_look, :gmtvtk_xyplot_add_label, :gmtvtk_xyplot_label_bold, :gmtvtk_xyplot_label_owner,
	:gmtvtk_xyplot_set_series_kind, :gmtvtk_xyplot_set_series_legend, :gmtvtk_xyplot_set_series_columns, :gmtvtk_xyplot_set_point_values,   # per-point: error bars, bubble sizes
	:gmtvtk_xyplot_set_biplot, :gmtvtk_xyplot_clear_labels,      # the biplot side panel (xyanalysis.jl)
	:gmtvtk_xyplot_set_gmtjl, :gmtvtk_xyplot_set_series_fill_alpha,    # a GMT.jl function's page, opaque fills
	:gmtvtk_xyplot_save_png,                                     # the current page's chart to a PNG
	:gmtvtk_xyplot_export,                                       # ...as .pdf/.ps/.svg/.png/.jpg (File > Export figure)
	:gmtvtk_xyplot_set_window_size,                              # the X,Y window's size (documentation figures)
	:gmtvtk_xyplot_specgrant, :gmtvtk_xyplot_set_new_callback, :gmtvtk_open_xyplot_from_host,
	:gmtvtk_xyplot_log, :gmtvtk_xyplot_run_analysis,
	:gmtvtk_xyplot_add_page, :gmtvtk_xyplot_series_count, :gmtvtk_xyplot_series_npoints,
	:gmtvtk_xyplot_get_series, :gmtvtk_xyplot_series_name, :gmtvtk_xyplot_get_xtime,
	:gmtvtk_xyplot_request_failed,                               # a failed request -> message box (xyRequest)
	:gmtvtk_xyplot_mag_set_bar, :gmtvtk_xyplot_mag_set_synth,    # magnetic modelling (xymag.jl)
	:gmtvtk_xyplot_mag_set_fit, :gmtvtk_xyplot_mag_ageline,
	:gmtvtk_xyplot_session_state, :gmtvtk_xyplot_session_apply,  # File > Session (xysession.jl)
	:gmtvtk_xyplot_page_count, :gmtvtk_xyplot_page_series_npoints, :gmtvtk_xyplot_page_get_series,
	:gmtvtk_xyplot_series_track, :gmtvtk_xyplot_set_track,      # a series' lon/lat track (xymag.jl)
	:gmtvtk_xyplot_link_line,                                    # an extracted profile's marker on its line (measure.jl)
	:gmtvtk_xyplot_plot_width, :gmtvtk_xyplot_axis_ticks,        # sizes and ticks (xyscript.jl)
	:gmtvtk_xyplot_legend_box,                                   # the legend's place (xyscript.jl)
	:gmtvtk_xyplot_owner,                                        # the viewer it belongs to (S&G band-pass)
	:gmtvtk_xyplot_sg_set_fit,                                   # the S&G fit from GMT trend1d
	:gmtvtk_gmtedit_open, :gmtvtk_gmtedit_is_alive, :gmtvtk_gmtedit_close, :gmtvtk_gmtedit_raise,
	:gmtvtk_set_gmtedit_callback, :gmtvtk_gmtedit_set_title, :gmtvtk_gmtedit_set_varlist,
	:gmtvtk_gmtedit_set_parent,
	:gmtvtk_gmtedit_set_x, :gmtvtk_gmtedit_set_channel, :gmtvtk_gmtedit_set_flags,
	:gmtvtk_gmtedit_get_flags, :gmtvtk_gmtedit_get_channel, :gmtvtk_gmtedit_npoints,
	:gmtvtk_gmtedit_set_point, :gmtvtk_gmtedit_add_overlay, :gmtvtk_gmtedit_set_mark,
	:gmtvtk_gmtedit_set_autop, :gmtvtk_gmtedit_set_navfound, :gmtvtk_gmtedit_log,
	:gmtvtk_gmtedit_message,
	:gmtvtk_gsview_set_lib, :gmtvtk_gsview_open, :gmtvtk_gsview_set_ps,       # GSview (gsview.jl)
	:gmtvtk_gsview_is_alive, :gmtvtk_gsview_close, :gmtvtk_gsview_raise, :gmtvtk_gsview_set_title,
	:gmtvtk_progress_show, :gmtvtk_progress_show_async, :gmtvtk_progress_update,
	:gmtvtk_progress_status, :gmtvtk_progress_close,
	:gmtvtk_script_editor_show_h, :gmtvtk_script_editor_text_h,   # File > Plot with GMT.jl editor text
	:gmtvtk_script_editor_set_text_h, :gmtvtk_nodegraph_show_h,   # ...and its Graph… window (nodescript.jl)
	:gmtvtk_nodegraph_preview_h,                                   # ...with the figure after each step
	:gmtvtk_axes_props_h,                                          # ...and a raster's Axes properties
	# MBGRID (deps/src/mbgrid.c, a second C translation unit inside the SAME DLL — see
	# GMTVTK_SRC in deps/CMakeLists.txt). Resolved here with everything else: there is ONE
	# symbol resolver for this library, and a build too old to carry these is stale for the
	# same reason it would be stale missing any other export.
	:mbgrid_dims, :mbgrid_work_dims, :mbgrid_work_origin, :mbgrid_bin, :mbgrid_zgrid,
	:mbgrid_nodes, :mbgrid_fill, :mbgrid_extract, :mbgrid_run, :mbgrid_strerror,
)

# OPTIONAL exports: resolved when the library has them, SKIPPED without complaint when it does not.
#
# `_LIB_SYMBOLS` above is a hard contract — a library missing any of it is refused as stale, which is
# right for the exports the app cannot run without. It is the WRONG rule for an export a feature
# branch has just added: the DLL is a build artefact shared by every branch in the working tree, so
# putting a brand-new symbol in the hard list means checking that branch out refuses to load the DLL
# built from any other one, and every branch switch costs a full rebuild. That is the trade this
# tier exists to avoid: the branch's own feature is unavailable until its DLL is built, and NOTHING
# ELSE is affected.
#
# A symbol graduates from here into `_LIB_SYMBOLS` once its C side is on master — at that point every
# build really does have it, and a library without it really is stale.
const _LIB_OPTIONAL = (
	:gmtvtk_capture_layer_rect_rgba, # GMT.jl export: ONE raster layer's displayed pixels + coverage alpha (gmtscript.jl)
	:gmtvtk_set_plugin_state,    # a GMT plugin: 0 install / 1 installed / 2 update available (gmtplugin.jl)
	:gmtvtk_set_plugin_offered,  # is that plugin offered here (Windows: only with GMT_jll) (gmtplugin.jl)
	:gmtvtk_set_craft_state,     # Plot with GMT.jl: VectorCraft / PhotoCraft install / edit / update (craftapps.jl)
	:gmtvtk_set_mbprocess_callback, :gmtvtk_mbprocess_open, :gmtvtk_mbprocess_test,   # MB-System > mbprocess (mbprocess.jl)
	:gmtvtk_mbprocess_set_par, :gmtvtk_mbprocess_open_h, :gmtvtk_mbprocess_parked_test,
	:gmtvtk_notebook_open_h, :gmtvtk_notebook_test, :gmtvtk_notebook_parked_test,   # Tools > Notebook > Jupyter (86_notebook.cpp)
	:gmtvtk_notebook_basic_open_h, :gmtvtk_notebook_basic_test, :gmtvtk_notebook_basic_parked_test,   # Tools > Notebook > Basic
	:gmtvtk_set_seisstations_callback, :gmtvtk_seisstations_open_h,   # Seismology > Seismic stations (seisstations.jl)
	:gmtvtk_seisstations_parked_test, :gmtvtk_seisstations_test,
	:gmtvtk_manual_url_test,          # tests: where a manual button (? / Tutorial) leads, no browser
	:gmtvtk_save_png_h,        # movie tool: render ONE window to PNG (gmtvtk_save_png is the app-wide one)
	:gmtvtk_render_size_h,     # movie tool: force the render size, so every frame comes out identical
	:gmtvtk_anno_add_h,        # movie tool: create a frame label (-L) / progress indicator (-P)
	:gmtvtk_anno_set_h,        # movie tool: push one frame's text + progress fraction
	:gmtvtk_anno_remove_h,     # movie tool: drop one annotation and its actors
	:gmtvtk_anno_count_h,      # movie tool: how many the window carries (-1 = window gone)
	:gmtvtk_set_movie_callback,# movie tool: Tools > Make movie -> _on_movie
	:gmtvtk_open_movie_dialog_h,# movie tool: open that dialog on one window
	:gmtvtk_movie_aborted_h,    # movie tool: has the Cinema tab's "Stop" been pressed?
	:gmtvtk_capture_view_rgba, # GMT.jl script export: the whole viewport (RGBA, transparent background)
	:gmtvtk_copy_view_clipboard_h,  # the displayed view -> system clipboard (PNG, background transparent)
	:gmtvtk_set_meca_sdr_h,    # focal mechanisms: attach each event's strike/dip/rake to its ball
	:gmtvtk_set_sentinelhub_callback, # Copernicus > Sentinel Hub imagery (src/sentinelhub.jl)
	:gmtvtk_set_satellite_callback,   # Satellite > Satellite orbits (src/satellite.jl)
	:gmtvtk_set_remotes_callback,     # Satellite > Remote sensing (src/RemoteS/remotes_gui.jl)
	:gmtvtk_sunsync_test,             # T & L > Sun-synchronous orbit: drive/read the demo (74_sunsync.cpp; tests)
	:gmtvtk_ephem_test,               # T & L > Solar system / Sky viewer: the shared ephemeris (74_ephem.cpp; tests)
	:gmtvtk_solarsys_test,            # T & L > Solar system: drive/read the demo (74_solarsys.cpp; tests)
	:gmtvtk_sky_test,                 # T & L > Sky viewer: drive/read the viewer (74_skyview.cpp; tests)
	:gmtvtk_eclipse_search_test,      # T & L > Earth-Moon system: the eclipse search (74_eclipse.cpp; tests)
	:gmtvtk_eclipse_test,             # T & L > Earth-Moon system: drive/read the demo (74_eclipse.cpp; tests)
	:gmtvtk_app_init,                 # create the Qt application without a window (the test run's window filter)
	:gmtvtk_remotes_queue_open,       # a dropped L2 swath opens "MODIS L2 swath to grid" with it (drop.jl)
	# SGP4/SDP4 satellite propagation (deps/src/satellite.cpp over the vendored
	# deps/src/sat_code/, a second translation unit of this DLL exactly like mbgrid.c).
	# OPTIONAL rather than in _LIB_SYMBOLS above only because the C side is new: it
	# graduates once it is on master, per this tier's own rule.
	:sat_create, :sat_create_ex, :sat_destroy,
	:sat_epoch_jd, :sat_norad_number, :sat_model, :sat_mean_motion,
	:sat_inclination, :sat_eccentricity, :sat_intl_desig,
	:sat_model_name, :sat_strerror,
	:sat_propagate, :sat_propagate_tsince, :sat_propagate_ecef, :sat_groundtrack,
	:sat_gmst, :sat_teme_to_ecef, :sat_ecef_to_geodetic,
	:sat_cal_to_jd, :sat_jd_to_cal,
	:gmtvtk_overlay_tube_h,           # draw an orbit as a tube + lift its globe clip (satellite.jl)
	:gmtvtk_remove_overlay_named_h,   # replace ONE track on re-plot, not the whole group (satellite.jl)
	:gmtvtk_stream_view_h, :gmtvtk_stream_tile_put_h, :gmtvtk_stream_tile_remove_h,   # streaming Earth: view + tile patches
	:gmtvtk_stream_clear_h, :gmtvtk_stream_count_h, :gmtvtk_stream_sync_h,            #   (89_tilestream.cpp; streamearth.jl)
	:gmtvtk_stream_test_mouse_h,        # test hook: one synthetic mouse event to a window (scratch drivers)
	:gmtvtk_stream_active_h,          # streaming window: double click zooms to the point, middle click recenters
	:gmtvtk_globe_spin_to_h,          # turn the globe about its own axis to a meridian (the animation)
	:gmtvtk_freeze_scene_objects_h,   # hold the Scene Objects tree still while a run adds many elements
	:gmtvtk_poly_globe_probe_h,       # probe: is a polygon really hooked onto the globe?
	:gmtvtk_set_aqua_window_h,           # mark a tsunami window: its grid meshes keep the NaN-hole rim (aquamoto.jl)
	:gmtvtk_nswing_run,                  # iGMT's nswing, the fixed copy of GMT's (deps/src/nswing/; nswing.jl)
	# CUBE gridder (deps/src/cube/mb_cube.c, MB-System's engine copied verbatim; src/cube.jl).
	# OPTIONAL only because the C side is new: it graduates once it is on master.
	:mb_cube_params_default, :mb_cube_params_initialize, :mb_cube_params_read,
	:mb_cube_iho_limits, :mb_cube_iho_thu_limits, :mb_cube_iho_from_name,
	:mb_cube_method_from_name, :mb_cube_variance_from_name, :mb_cube_strerror,
	:mb_cube_grid_new, :mb_cube_grid_insert, :mb_cube_grid_flush, :mb_cube_grid_get_values,
	:mb_cube_grid_free,
	# EXPERIMENTAL swath editor (deps/src/mbedit/, built only with IGMT_WITH_MBEDIT in CMakeLists.txt)
	:gmtvtk_mbedit_open, :gmtvtk_mbedit_state, :gmtvtk_mbedit_key, :gmtvtk_mbedit_click,
	:gmtvtk_mbedit_save_png, :gmtvtk_mbedit_close,
	:gmtvtk_mbedit_set_mbio_hint,     # the MBIO beside GMT_CUSTOM_LIBS's MB-System supplement (mbedit.jl)
	# EXPERIMENTAL sound velocity tool (deps/src/mbvelocitytool/, IGMT_WITH_MBVELOCITYTOOL)
	:gmtvtk_mbvelocity_open, :gmtvtk_mbvelocity_state, :gmtvtk_mbvelocity_mouse, :gmtvtk_mbvelocity_edit_node,
	:gmtvtk_mbvelocity_reprocess, :gmtvtk_mbvelocity_save_swath_svp, :gmtvtk_mbvelocity_save_residuals,
	:gmtvtk_mbvelocity_save_png, :gmtvtk_mbvelocity_close,
	# EXPERIMENTAL navigation editor (deps/src/mbnavedit/, IGMT_WITH_MBNAVEDIT)
	:gmtvtk_mbnavedit_open, :gmtvtk_mbnavedit_state, :gmtvtk_mbnavedit_record, :gmtvtk_mbnavedit_plot_box,
	:gmtvtk_mbnavedit_record_xy, :gmtvtk_mbnavedit_mouse, :gmtvtk_mbnavedit_key, :gmtvtk_mbnavedit_press,
	:gmtvtk_mbnavedit_save_png, :gmtvtk_mbnavedit_close,
	# EXPERIMENTAL navigation adjustment tool (deps/src/mbnavadjust/, IGMT_WITH_MBNAVADJUST)
	:gmtvtk_set_mbnavadjust_callbacks, :gmtvtk_mbnavadjust_open, :gmtvtk_mbnavadjust_state,
	:gmtvtk_mbnavadjust_press, :gmtvtk_mbnavadjust_file_select, :gmtvtk_mbnavadjust_list_select,
	:gmtvtk_mbnavadjust_list_item, :gmtvtk_mbnavadjust_mouse, :gmtvtk_mbnavadjust_save_png,
	:gmtvtk_mbnavadjust_messages, :gmtvtk_mbnavadjust_close,
	# EXPERIMENTAL mbeditviz (deps/src/mbeditviz/, IGMT_WITH_MBEDITVIZ)
	:gmtvtk_mbeditviz_open, :gmtvtk_mbeditviz_state, :gmtvtk_mbeditviz_view_all, :gmtvtk_mbeditviz_select,
	:gmtvtk_mbeditviz_select_box, :gmtvtk_mbeditviz_editor_key, :gmtvtk_mbeditviz_editor_mode,
	:gmtvtk_mbeditviz_editor_click, :gmtvtk_mbeditviz_editor_save_png, :gmtvtk_mbeditviz_close_editor,
	:gmtvtk_mbeditviz_close_map, :gmtvtk_mbeditviz_close,
	:gmtvtk_mb_cloud_pane_h,          # the 3D Soundings pane of a swath point cloud (drop.jl)
	:gmtvtk_mb_cloud_nav_h,           # that pane's ship navigation lines (drop.jl)
	:gmtvtk_mb_cloud_good_h,          # that pane's good soundings, CUBE's input (interpolate.jl)
	:gmtvtk_mb_cloud_flag_h,          # CUBE flagging into that pane (interpolate.jl)
	:gmtvtk_mb_esf_flag,              # CUBE flagging straight into swath files' .esf (drop.jl)
	:gmtvtk_mb_tag_cloud_grid_h,      # a grid made from the pane's cloud: line areas offer "Show point-cloud"
	:gmtvtk_mb_area_cloud_h, :gmtvtk_mb_area_finish_h,   # that area view from coordinates; its Accept/Discard
	:gmtvtk_mb_file_cloud_h,          # the same view for a navigation track: the soundings of its swath file
	:gmtvtk_mb_cloud_gridded_h,       # the pane's cloud was gridded: its Residues button shows (interpolate.jl)
	:gmtvtk_mb_residue_cloud_h,       # the pane's Residues view: good soundings minus that surface (interpolate.jl)
	:gmtvtk_mb_pane_scene,            # the window the open pane is docked in (a residue / area view's own)
	:gmtvtk_mb_residue_autoflag,      # the residue pane's Auto flag slider, moved as the user moves it
	:gmtvtk_mb_pane_buttons,          # which of the open pane's CUBE / Gridding / Discard / Residues buttons are shown
	:gmtvtk_mb_soundings_counts, :gmtvtk_mb_soundings_show_flagged,   # 3D Soundings: drawn/good/flagged; Show flagged
	# EXPERIMENTAL mbgrdviz (deps/src/mbgrdviz/, IGMT_WITH_MBGRDVIZ)
	:gmtvtk_mbgrdviz_open, :gmtvtk_mbgrdviz_state, :gmtvtk_mbgrdviz_open_file, :gmtvtk_mbgrdviz_save,
	:gmtvtk_mbgrdviz_select_route, :gmtvtk_mbgrdviz_set_area, :gmtvtk_mbgrdviz_set_region,
	:gmtvtk_mbgrdviz_generate_survey, :gmtvtk_mbgrdviz_survey_dismiss, :gmtvtk_mbgrdviz_open_region,
	:gmtvtk_mbgrdviz_select_nav, :gmtvtk_mbgrdviz_close,
	:gmtvtk_mbgrdviz_nav_index, :gmtvtk_mbgrdviz_nav_selected, :gmtvtk_mbgrdviz_pick_nav,
	:gmtvtk_mbgrdviz_track_menu_test, :gmtvtk_mbgrdviz_nav_editor,
	# EXPERIMENTAL pointCloudEditor (deps/src/pointcloudeditor/, IGMT_WITH_PCE)
	:gmtvtk_pce_open, :gmtvtk_pce_state, :gmtvtk_pce_set_edit_mode, :gmtvtk_pce_set_vertical_exagg,
	:gmtvtk_pce_rubber_band, :gmtvtk_pce_set_elev_profile, :gmtvtk_pce_canvas_size, :gmtvtk_pce_save_png,
	:gmtvtk_pce_close,
	# EXPERIMENTAL water column viewer (deps/src/wcdviewer/, IGMT_WITH_WCDVIEWER)
	:gmtvtk_set_wcd_callbacks, :gmtvtk_wcd_open, :gmtvtk_wcd_state, :gmtvtk_wcd_set_ping, :gmtvtk_wcd_pick_at,
	:gmtvtk_wcd_save_png, :gmtvtk_wcd_grab_window, :gmtvtk_wcd_close,
	# crash reports on users' machines (deps/src/crashreport.cpp, src/crashreport.jl). OPTIONAL: an
	# install that pulled this source but still has an older gmtvtk.dll must start as before.
	:gmtvtk_crash_install, :gmtvtk_crash_trail, :gmtvtk_crash_eventlog, :gmtvtk_crash_report_dialog,
	:gmtvtk_show_text_h,              # a long report in the read-only text popup (gdaldiag.jl)
)

# Why the library failed to load, kept so the FIRST viewer call can repeat it. __init__ is
# deliberately tolerant (a missing DLL must not break `using`), so its @warn scrolls away long
# before the user calls a viewer function -- and the error they then hit named a missing SYMBOL,
# which is a lie whenever the real cause was a dependency Windows could not resolve.
const _LOAD_ERROR = Ref{String}("")

# Which of gmtvtk.dll's dependencies are absent (B, see deps/build.jl). `.dll_requires` is written
# beside gmtvtk.dll at package time (deps/CMakeLists.txt) and lists every non-system DLL the
# viewer imports, transitively. A dependency missing HERE is the one failure mode dlopen reports
# with the useless "The specified module could not be found" -- naming no module. Returns the
# missing names, or empty when there is no manifest to check against (a dev build).
function _missing_runtime_modules(bin::String = _bin_dir())::Vector{String}
	man = joinpath(bin, _REQUIRES_MANIFEST)
	isfile(man) || return String[]
	miss = String[]
	for ln in eachline(man)
		n = strip(ln)
		(isempty(n) || startswith(n, '#')) && continue
		isfile(joinpath(bin, n)) || push!(miss, n)
	end
	return miss
end

# Resolve a loaded C-API function pointer. Errors clearly if the library never loaded.
@inline function _fn(sym::Symbol)::Ptr{Cvoid}
	p = get(_LIB_FNS, sym, C_NULL)
	if p == C_NULL
		# An OPTIONAL export that this library does not carry is not a load failure — the library
		# loaded fine, it is simply older than the feature asking for it. Say that, or the message
		# sends the reader after a viewer that is plainly working.
		if sym in _LIB_OPTIONAL && _DLL[] != C_NULL
			error("InteractiveGMT: this feature needs the viewer export :$sym, which " *
			      "$(_LIB_USED[]) does not have — it was built before the feature existed. " *
			      "Rebuild with deps/build.bat and restart Julia. Everything else works meanwhile.")
		end
		why = _LOAD_ERROR[]
		error("InteractiveGMT viewer library not loaded (symbol :$sym)." *
		      (isempty(why) ? " Build deps/build.bat and restart Julia." : "\n" * why))
	end
	return p
end

# Turn the two Linux dlopen failures that are NOT our bug into instructions. Both report a library
# by name and nothing else, which sends people looking inside the bundle where the answer never is:
#
#  * "version `CXXABI_1.3.15' not found (required by .../libvtkCommonCore-9.6.so.1)" -- Julia's own
#    private libstdc++ (lib/julia) is older than the viewer's Qt/VTK need, and it is already loaded
#    under the SONAME libstdc++.so.6 before we get here, so the newer copy beside libgmtvtk.so can
#    never win. deps/build.jl installs the newer one into Julia's lib dir; that has either not run
#    yet or was undone by a Julia upgrade (juliaup installs a fresh, unpatched lib/julia).
#  * "libEGL.so.1: cannot open shared object file" -- a GLVND library, deliberately NOT bundled
#    (it is the entry point to the host GPU driver, see deps/cmake/linux_bundle.cmake.in). The
#    .host_requires manifest shipped with the bundle lists them and the package to install.
function _linux_load_hint(bin::String, msg::String)::String
	if occursin(r"CXXABI_|GLIBCXX_", msg)
		return "\n  Julia's private libstdc++ ($(joinpath(Sys.BINDIR, Base.PRIVATE_LIBDIR))) is older" *
		       " than the viewer needs.\n  Fix with:  using Pkg; Pkg.build(\"InteractiveGMT\")   then restart Julia."
	end
	man = joinpath(bin, ".host_requires")
	isfile(man) || return ""
	want = [strip(l) for l in eachline(man) if !isempty(strip(l)) && !startswith(strip(l), '#')]
	miss = filter(n -> occursin(n, msg), want)
	isempty(miss) && return ""
	return "\n  Missing from the HOST system (not shipped on purpose -- they load your GPU driver): " *
	       join(miss, ", ") * "\n  Fix with:  sudo apt install libgl1 libglx0 libegl1 libopengl0"
end

# One candidate: put ITS OWN toolchain dirs on PATH, dlopen it, resolve EVERY symbol. Returns the
# failure reason, or nothing on success. A partial success is treated as failure and unloaded: a
# stale dll that opens fine but lacks one newer export would otherwise leave _LIB_FNS half-filled,
# and the first viewer call blames a random symbol for a problem that is really "wrong file".
function _try_load(lib::String)::Union{Nothing,String}
	bin  = dirname(lib)
	if !Sys.iswindows()
		ENV["QT_PLUGIN_PATH"] = joinpath(bin, "plugins")
		ENV["QT_QPA_PLATFORM_PLUGIN_PATH"] = joinpath(bin, "plugins", "platforms")
	end
	vtk, qt, plat = _toolchain_dirs(bin)
	if Sys.iswindows()
		ENV["PATH"] = vtk * ";" * qt * ";" * get(ENV, "PATH", "")
		ENV["QT_QPA_PLATFORM_PLUGIN_PATH"] = plat
	end
	h = C_NULL
	try
		h = Libdl.dlopen(lib)
	catch e
		# dlopen names only gmtvtk.dll, never the dependency Windows could not find, so say it.
		miss = _missing_runtime_modules(bin)
		isempty(miss) || return "$lib: missing VTK/Qt modules beside it -- $(join(miss, ", "))"
		msg = sprint(showerror, e)
		return "$lib: could not be loaded ($msg)" *
		       (Sys.islinux() ? _linux_load_hint(bin, msg) : "")   # both hints are Linux-only conditions
	end
	for s in _LIB_OPTIONAL          # present -> usable; absent -> only that feature is, see _LIB_OPTIONAL
		p = Libdl.dlsym(h, s; throw_error=false)
		p === nothing || (_LIB_FNS[s] = p)
	end
	for s in _LIB_SYMBOLS
		p = Libdl.dlsym(h, s; throw_error=false)
		if p === nothing
			Libdl.dlclose(h)
			empty!(_LIB_FNS)
			return "$lib: stale build -- export :$s is missing"
		end
		_LIB_FNS[s] = p
	end
	# ABI GENERATION. A missing export is caught above; a CHANGED SIGNATURE is not — the call still
	# links and still returns, it just reads the data wrong. That is how a library built before the
	# grid layout code (`zlayout`) existed painted vertical stripes: it took a row-major "TRB" buffer
	# and read it column-major, silently. So the generation is checked here, and a library older than
	# this source expects is REFUSED like any other stale build (the loader then falls through to the
	# next candidate, which is what makes a dev build win over an outdated shared runtime).
	abi = let p = Libdl.dlsym(h, :gmtvtk_abi_version; throw_error=false)
		p === nothing ? 1 : ccall(p, Cint, ())
	end
	_LIB_ABI[] = Int(abi)
	if abi < _ABI_REQUIRED
		Libdl.dlclose(h); empty!(_LIB_FNS)
		return "$lib: stale build -- ABI generation $abi, this version needs $(_ABI_REQUIRED) " *
		       "(grid buffers carry a layout code; an older library reads them transposed)"
	end
	_DLL[] = h
	_LIB_USED[] = lib
	return nothing
end

# The Help > About lines on the host side: GMT's version, where that GMT comes from (GMT_jll or a
# system-wide install, with the library path) and GMT.jl's own version.
function _about_info()
	src = GMT.isJLL ? "GMT_jll" : "system-wide, " * string(GMT.libgmt)
	# Which julia this is: the desktop launcher takes the first one on PATH, so a version switch
	# changes it — the About box is where the user checks.
	jl = joinpath(Sys.BINDIR, Sys.iswindows() ? "julia.exe" : "julia")
	return "Julia " * string(VERSION) * " (" * jl * ")\nGMT " * string(GMT.GMTver) * " (" * src * ")\nGMT.jl " * string(pkgversion(GMT))
end

# THE FAST GPU on a two-GPU laptop (Intel/AMD built-in + NVIDIA/AMD discrete, "Optimus"). Windows hands
# a program the POWER-SAVING chip unless told otherwise, and julia.exe exports no NvOptimusEnablement (that
# export only counts in the .exe, never in a DLL such as gmtvtk.dll), so every iGMT window rendered on the
# built-in chip. The per-program choice Windows itself offers (Settings > Display > Graphics > High
# performance) is a value under HKCU\Software\Microsoft\DirectX\UserGpuPreferences: name = the program's full
# path, data "GpuPreference=2;". This writes exactly that, for THIS julia.exe, and nothing else.
#
# Safe on every machine by construction:
#  - Windows only; never while precompiling.
#  - NEVER overwrites: a value already there for this julia.exe (the user's own choice, "power saving"
#    included, or an earlier run's) is left exactly as it is. To undo, pick any option for julia.exe in
#    Windows' Graphics settings: that value is then the user's and is never touched again.
#  - Current user only (HKCU): no administrator rights, no other program, no other user.
#  - One GPU only (any desktop, VM, remote session): Windows has nothing to choose between and ignores it.
#  - Any failure (registry locked by policy, odd path) is swallowed: iGMT starts exactly as before.
# Windows reads it when the program starts its graphics, so it takes effect from the next Julia session
# at the latest.
function _prefer_fast_gpu()
	Sys.iswindows() || return
	ccall(:jl_generating_output, Cint, ()) == 1 && return
	try
		exe = normpath(abspath(joinpath(Sys.BINDIR, "julia.exe")))
		isfile(exe) || return
		wz(s) = push!(transcode(UInt16, s), UInt16(0))
		# HKEY_CURRENT_USER = (HKEY)(LONG)0x80000001, sign-extended to the pointer width.
		hkcu = Ptr{Cvoid}(reinterpret(UInt, Int(reinterpret(Int32, 0x80000001))))
		sub = wz("Software\\Microsoft\\DirectX\\UserGpuPreferences")
		name = wz(exe)
		RRF_RT_ANY = UInt32(0x0000ffff)
		r = ccall((:RegGetValueW, "advapi32"), stdcall, Clong,
		          (Ptr{Cvoid}, Ptr{UInt16}, Ptr{UInt16}, UInt32, Ptr{UInt32}, Ptr{Cvoid}, Ptr{UInt32}),
		          hkcu, sub, name, RRF_RT_ANY, C_NULL, C_NULL, C_NULL)
		r == 2 || return                       # 0 = already set (left alone); anything else = cannot tell, touch nothing
		data = wz("GpuPreference=2;")
		REG_SZ = UInt32(1)
		ccall((:RegSetKeyValueW, "advapi32"), stdcall, Clong,
		      (Ptr{Cvoid}, Ptr{UInt16}, Ptr{UInt16}, UInt32, Ptr{UInt16}, UInt32),
		      hkcu, sub, name, REG_SZ, data, UInt32(2 * length(data)))
	catch
	end
	return
end

# Load the viewer: try each candidate in preference order, first one that FULLY loads wins.
# Idempotent.
function _load_library()
	_DLL[] == C_NULL || return                       # already loaded
	cands = _lib_candidates()
	isempty(cands) && error("$_LIB_NAME not found (looked in $(dirname(_LOCAL_LIB)) and $(dirname(_shared_lib()))) -- build it with " *
	                        (Sys.iswindows() ? "deps/build.bat" : Sys.isapple() ? "cmake -S deps -B deps/build" : "deps/build.sh"))
	why = String[]
	for lib in cands
		r = _try_load(lib)
		r === nothing && break
		push!(why, r)
	end
	if _DLL[] == C_NULL
		_LOAD_ERROR[] = join(why, "\n") *
			"\nFix with:  using Pkg; Pkg.build(\"InteractiveGMT\")   then restart Julia."
		@error "InteractiveGMT: could not load the viewer library.\n" * _LOAD_ERROR[]
		error(_LOAD_ERROR[])
	end
	isempty(why) || @warn "InteractiveGMT: fell back to $(_LIB_USED[])" skipped=join(why, "; ")
	# Tell the viewer where OUR .ui files are. It cannot work this out on its own: it derives the
	# path from where the DLL itself sits, and for a non-dev install that is the depot runtime cache
	# (~/.julia/gmtvtk_runtime/deps/build), whose sibling deps/ui may not exist or may hold an older
	# set than this package -- every dialog whose .ui is missing there then silently fails to open.
	# The .ui ship with the package (they are in git), so _PKGROOT/deps/ui is always the right answer.
	let uidir = joinpath(_PKGROOT, "deps", "ui")
		isdir(uidir) && ccall(_fn(:gmtvtk_set_ui_dir), Cvoid, (Cstring,), uidir)
	end
	# ONE COPY OF A GRID: the viewer keeps the buffers it is handed and asks us to pin them (drop.jl
	# `_ZPINS`). Wired here, at load, so even the first grid of the first window is read in place.
	_register_grid_pin()
	# Help > About: which GMT this session runs on. GMT.jl knows it (GMTver, and isJLL for
	# GMT_jll vs a system-wide install), the viewer does not.
	try
		ccall(_fn(:gmtvtk_set_about_info), Cvoid, (Cstring,), _about_info())
	catch e
		@debug "InteractiveGMT: could not push the About info" exception=(e,)
	end
	# Tear Qt down IN ORDER when this process ends. Without it the QApplication (deliberately never
	# deleted while running) was still registered as owning the main thread when the C runtime ran
	# Qt's static destructors, and every session ended with three
	#     QThreadStorage: entry N destroyed before end of thread 0x...
	# lines — Qt reporting a real teardown-order defect, on stderr, where nothing looked. Registered
	# once, at load, and it no-ops if no window was ever opened.
	if !_ATEXIT_DONE[]
		_ATEXIT_DONE[] = true
		atexit() do
			try
				ccall(_fn(:gmtvtk_shutdown), Cvoid, ())
			catch
			end
		end
	end
	return
end
