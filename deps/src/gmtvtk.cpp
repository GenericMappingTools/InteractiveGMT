// gmtvtk.cpp — umbrella translation unit for the Qt6 + VTK 3-D viewer (InteractiveGMT).
//
// The viewer source is split for readability into the NN_*.cpp fragments #included below, in
// order. They are NOT independent translation units: CMake compiles ONLY this gmtvtk.cpp (the
// fragments are #included textually, not in the source list), so every `static` helper and shared
// struct keeps internal linkage exactly as when it all lived in one main.cpp. They carry the .cpp
// extension purely so IDEs give them C++ language support; never add them to the CMake sources.
// Edit a fragment, rebuild this one TU (deps/build.bat).
//
//   00_includes    Qt/VTK headers + file banner
//   10_geometry    Overlay/Curtain/Scene structs, grid/cloud/fv builders, axis labels, VE, picking
//   20_gizmo       Fledermaus-style scale/tilt/azimuth handle
//   30_app         QApplication globals, ensureApp, middle-button pan/recenter
//   40_shading     sky env + applyShading (light rig, SSAO/tone/FXAA)
//   50_scene       Scene Objects panel, overlays, curtains, line styles, context menus
//   55_lineprops   shared Line Properties dialog + unified line right-click menu
//   56_axesprops   Axes Properties dialog (deps/ui/axes_props.ui): one raster's own AxesSet, GMT-named fields
//   57_swipe       Swipe tool: two rasters split by a draggable camera-aligned cut plane
//   60_profile     ProfilePanel (2D s,z) + profile sampling + GLView
//   65_xyplot      standalone X,Y plot tool (vtkChartXY + Object Manager + Data Viewer)
//   67_gmtedit     standalone MGD77 track editor (3 stacked vtkChartXY panels; gmtedit.m)
//   75_aquamoto    Aquamoto viewer (tsunami dry/wet netCDF viewer, port of Mirone aquamoto.m) --
//                  included BEFORE 70_window.cpp, whose Geophysics menu constructs it by name
//   72_mbprocess   MB-System > Process swath data: mbset + mbprocess over the host (src/mbprocess.jl);
//                  included BEFORE 70_window.cpp for the same reason
//   72_seisstations Seismology > Seismic stations & waveforms: GMT.jl FDSN client over the host (src/seisstations.jl);
//                  included BEFORE 70_window.cpp for the same reason
//   73_crsselect   Coordinate Reference System selector (modal picker, PROJ catalogue via src/crsselect.jl)
//   74_daylength   T & L > Day length & axial tilt: Earth round the Sun in VTK + day-length chart (after 69_magfield, whose globe it uses)
//   74_daylength_gmt  T & L > Day length & axial tilt: GMT.jl base picture + per-day overlay list (src/daylength.jl)
//   74_sunsync     T & L > Sun-synchronous orbit: J2 nodal precession vs the Sun's year (after 74_daylength, whose Sun/globe/view it uses)
//   74_ephem       the ephemeris of the two below: JPL planet elements, Meeus Moon, BSC5 stars (data/bsc5*), after astroterm
//   74_apophis     asteroid 99942 Apophis: Horizons osculating-element table 1900-2100 (after 74_ephem, whose Kepler it uses)
//   74_halley      comet 1P/Halley: Horizons osculating-element table 1900-2100, read by 74_apophis' table reader
//   74_solarsys    T & L > Solar system: the planets round the Sun at any instant (after 69_magfield, whose globe it uses)
//   74_skyview     T & L > Sky viewer: stars, figures, Sun, Moon and planets from a place on the Earth
//   74_eclipse     T & L > Earth-Moon system: both bodies to scale, day/night, shadows, eclipse list 1900-2100
//   70_window     buildAndShow — the Qt main window
//   77_workspace  status-corner Workspace button: the Julia session's variables (MATLAB's workspace), via src/workspace.jl
//   69_magfield    Magnetic field lines (3-D): IGRF streamlines traced round a textured globe
//   76_hydrology   Grid Tools > Drainage analysis: basins, rivers, flow accumulation, TWI (src/hydrology.jl)
//   80_rubberband  Ctrl+right-drag point-cloud selection
//   85_polygon     toolbar polygon draw/edit tool (3-D vertices draped on the relief)
//   87_gsview      GSview: PostScript viewer window, Ghostscript's display device in-process (gs / gswin64)
//   87_vtkio       VTK's own file formats (.vtp/.vti/.vtu/... ) read + written natively by VTK
//   88_volume      3-D volume layer (EMC Earth models): slice planes + their dialog
//   90_c_api       extern "C" gmtvtk_ *exports (the host C API) + demo main()
#include "00_includes.cpp"
#include "10_geometry.cpp"
#include "20_gizmo.cpp"
#include "30_app.cpp"
#include "40_shading.cpp"
static void axesPropsOpen(Scene *s, AxesSet *A);   // 56_axesprops.cpp (the Axes row opens it)
#include "50_scene.cpp"
#include "55_lineprops.cpp"
#include "56_axesprops.cpp"
#include "57_swipe.cpp"
#include "58_movieanno.cpp"
#include "60_profile.cpp"
#include "65_xyplot.cpp"
#include "67_gmtedit.cpp"
#include "75_aquamoto.cpp"
#include "72_mbprocess.cpp"
#include "72_seisstations.cpp"
#include "73_crsselect.cpp"
static QDialog *faultDemoOpen(QWidget *parent, Scene *scene);
static QDialog *magFieldOpen(QWidget *parent, Scene *scene);
static bool hydroOpen(QWidget *parent, Scene *scene);   // 76_hydrology.cpp (Grid Tools > Drainage analysis)
static bool dayLengthOpen(QWidget *parent, Scene *scene);
static bool dayLengthPicOpen(QWidget *parent, Scene *scene);
static bool dayLengthPicWired();
static bool sunSyncOpen(QWidget *parent, Scene *scene);
static bool solarSysOpen(QWidget *parent, Scene *scene);
static bool skyViewOpen(QWidget *parent, Scene *scene);
static bool eclipseOpen(QWidget *parent, Scene *scene);
static void workspaceShow(Scene *s);   // 77_workspace.cpp (status-corner Workspace button)
static void workspaceToggle(Scene *s); // 77_workspace.cpp (that button: show <-> hide)
static void notebookOpen(Scene *s);    // 86_notebook.cpp (Tools > Notebook > Jupyter)
static void notebookBasicOpen(Scene *s);   // 86_notebook_basic.cpp (Tools > Notebook > Basic)
#if __has_include("landscape/landscape.cpp")
static void landscapeMenu(QMenu *parent, QWidget *win, Scene *s);   // Grid Tools > Synthetic landscape
#endif
#include "70_window.cpp"
#include "71_nodegraph.cpp"
#include "77_workspace.cpp"
#include "68_faultdemo.cpp"
#include "69_magfield.cpp"
#include "76_hydrology.cpp"
#include "74_daylength.cpp"
#include "74_daylength_gmt.cpp"
#include "74_sunsync.cpp"
#include "74_ephem.cpp"
#include "74_apophis.cpp"
#include "74_halley.cpp"
#include "74_solarsys.cpp"
#include "74_skyview.cpp"
#include "74_eclipse.cpp"
#include "80_rubberband.cpp"
#include "85_polygon.cpp"
#include "86_notebook.cpp"
#include "86_notebook_basic.cpp"
#include "87_gsview.cpp"
#include "87_vtkio.cpp"
#include "88_volume.cpp"
#include "89_tilestream.cpp"
#include "90_c_api.cpp"
#if __has_include("landscape/landscape.cpp")       // a self-contained tool: delete the folder to unplug it
#  include "landscape/landscape.cpp"
#endif
