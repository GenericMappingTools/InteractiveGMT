cmake_minimum_required(VERSION 3.21)  # 3.21+ for install(... RUNTIME_DEPENDENCIES ...)

# macOS DEPLOYMENT FLOOR. Set here, BEFORE project(): after it CMake has already run its compiler
# checks and the variable no longer reaches them. CMAKE_HOST_APPLE, not APPLE -- APPLE itself is
# only defined BY project().
#
# Nothing set this at all, so a bundle silently inherited the BUILD machine's OS as its floor. The
# CI runners are macos-15 and macos-15-intel (MacBinaries.yml), so the published tarballs carried a
# 15.x floor and would not load on 13 or 14 either -- and nothing at build time said so; it fails
# on the user's machine, as a dyld error naming nothing useful.
#
# 14.0 is not a preference, it is where two floors meet. Qt's own documented runtime floor for Qt
# 6.11 is macOS 13 ("macOS 13 or higher"), and Qt warns that going BELOW its default crashes at
# runtime instead of failing to build -- so 13 is the lowest Qt permits. The bundle cannot reach it:
# the staged Homebrew VTK/Qt/TBB dylibs carry the floor of the release their bottle was poured for,
# and macos-14 is the oldest standard runner image GitHub still offers (macos-13 retired December
# 2025). 14.0 is therefore the lowest floor the shipped arm64 bundle actually honours, so it is the
# number we declare rather than a 13 we could not keep.
#
# The x86_64 bundle is staged from conda-forge, whose dylibs are built for macOS 11, so there this
# number is the real floor. See the header of .github/workflows/MacBinaries.yml.
#
# Reaching further back -- a Big Sur 11.x machine -- is NOT a flag change: it needs Qt 6.5 LTS plus
# VTK built from source, Homebrew having poured no bottles for Big Sur since Sonoma. So this floor
# moves when the Qt or the runner image moves, and not otherwise. Overridable from the command line
# (-DCMAKE_OSX_DEPLOYMENT_TARGET=...) for anyone deliberately building against a different Qt.
if(CMAKE_HOST_APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
	set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0 CACHE STRING "Minimum macOS version the binaries run on")
endif()

# C as well as CXX: src/mbgrid.c (the MBGRID gridder) is a real C translation unit, not one of the
# NN_*.cpp fragments — see the GMTVTK_SRC comment below. Without C in this list CMake has no C
# compiler configured and refuses the file outright.
project(gmtvtk VERSION 0.1.0 LANGUAGES C CXX)

# Silence the two "Could NOT find WrapVulkanHeaders (missing: Vulkan_INCLUDE_DIR)" lines. They are
# STATUS messages, not errors -- Qt6Gui lists WrapVulkanHeaders as an OPTIONAL third-party dependency
# (Qt6GuiDependencies.cmake) and links it through $<TARGET_NAME_IF_EXISTS:...>, which expands to
# nothing when it is absent. Verified on the built library: dumpbin /dependents gmtvtk.dll shows no
# vulkan-1.dll; rendering goes through OpenGL. They print twice because Qt6Gui's dependency block is
# resolved twice, once for our find_package(Qt6) and once via VTK's GUISupportQt. Nothing is missing
# and nothing needs installing -- but the wording reads like a failure and has repeatedly been taken
# for one, so stop the probe instead of explaining it again. Remove this if the viewer ever wants a
# Vulkan backend.
set(CMAKE_DISABLE_FIND_PACKAGE_WrapVulkanHeaders TRUE)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Declared up here (used below to gate the dev-only test binaries) — see the big comment near the bottom of
# this file for what it turns on.
option(GMTVTK_PACKAGE "Bundle all runtime DLLs and enable CPack packaging" OFF)

option(GMTVTK_LINUX_BUNDLE Stage_a_self-contained_Linux_Conda_runtime OFF)

option(GMTVTK_MACOS_BUNDLE Stage_a_self-contained_macOS_Homebrew_runtime OFF)

# Toolchain locations (this machine, verified 2026-06-11). Override on the cmake command line
# (-DVTK_DIR=... etc.) for a different box.
if(WIN32 AND NOT VTK_DIR)
  set(VTK_DIR "C:/programs/compa_libs/VTK-9.6.2/compileds/lib/cmake/vtk")
endif()
if(WIN32 AND NOT Qt6_DIR)
  set(Qt6_DIR "C:/programs/Qt6/6.11.1/msvc2022_64/lib/cmake/Qt6")
endif()
if(WIN32 AND NOT TBB_DIR)
  set(TBB_DIR "C:/programs/compa_libs/oneTBB/compileds/VC14_64/lib/cmake/TBB")
endif()

# WSL/Linux dependency root. Prefer the activated environment, with this machine's base Conda as
# the fallback. An explicit -DCMAKE_PREFIX_PATH always wins.
if(UNIX AND NOT APPLE AND NOT CMAKE_PREFIX_PATH)
  if(DEFINED ENV{CONDA_PREFIX})
    list(PREPEND CMAKE_PREFIX_PATH $ENV{CONDA_PREFIX})
  elseif(EXISTS /home/j/anaconda3)
    list(PREPEND CMAKE_PREFIX_PATH /home/j/anaconda3)
  endif()
endif()

# macOS: the dependencies are ASSUMED PRESENT, installed by Homebrew — nothing here builds,
# fetches or vendors VTK/Qt/TBB. `brew --prefix` (not a hard-coded /opt/homebrew) is the only
# honest way to find them: it is /opt/homebrew on Apple Silicon and /usr/local on Intel, and a
# user may have relocated it. The per-formula opt/ paths are prepended as well because Homebrew
# can keep a formula keg-only (unlinked from the top-level prefix), in which case only
# <prefix>/opt/<formula> resolves. An explicit -DCMAKE_PREFIX_PATH still wins over all of it.
if(APPLE AND NOT CMAKE_PREFIX_PATH)
  find_program(GMTVTK_BREW_EXE brew)
  if(GMTVTK_BREW_EXE)
    execute_process(COMMAND "${GMTVTK_BREW_EXE}" --prefix
      OUTPUT_VARIABLE _brew_prefix OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET RESULT_VARIABLE _brew_rc)
    if(_brew_rc EQUAL 0 AND IS_DIRECTORY "${_brew_prefix}")
      list(PREPEND CMAKE_PREFIX_PATH
        "${_brew_prefix}"
        "${_brew_prefix}/opt/vtk" "${_brew_prefix}/opt/qtbase"
        "${_brew_prefix}/opt/qttools" "${_brew_prefix}/opt/tbb")
    endif()
  endif()
endif()

# ...and the test that errors if they are NOT installed. find_package(REQUIRED) below does abort
# on its own, but its message names a CMake package ("Could not find a package configuration file
# provided by Qt6"), which tells a macOS user nothing about what to type. QUIET probes first, then
# one FATAL_ERROR naming the missing FORMULAE. The VTK probe asks for GUISupportQt specifically:
# a VTK built WITHOUT Qt is found as a package but fails the component, so this also catches a
# hand-built/conda VTK that cannot host a QVTK widget — the failure that would otherwise surface
# as a wall of link errors.
if(APPLE)
  set(_igmt_missing "")
  find_package(Qt6 QUIET COMPONENTS Widgets UiTools)
  if(NOT Qt6_FOUND)
    list(APPEND _igmt_missing qtbase qttools)
  endif()
  find_package(TBB QUIET CONFIG)
  if(NOT TBB_FOUND)
    list(APPEND _igmt_missing tbb)
  endif()
  find_package(VTK QUIET COMPONENTS GUISupportQt RenderingOpenGL2)
  if(NOT VTK_FOUND)
    list(APPEND _igmt_missing vtk)
  endif()
  if(_igmt_missing)
    list(REMOVE_DUPLICATES _igmt_missing)
    string(JOIN " " _igmt_brew_line ${_igmt_missing})
    message(FATAL_ERROR
      "iGMT needs VTK 9.6+ (built WITH Qt6), Qt6 Widgets + UiTools, and oneTBB. "
      "Missing or unusable: ${_igmt_brew_line}\n"
      "Install them with Homebrew:\n"
      "    brew install ${_igmt_brew_line}\n"
      "(`vtk` already enables Qt6 — the old `--with-qt` option no longer exists. `qttools` "
      "provides Qt6::UiTools, which the vtk formula does not pull in.)\n"
      "Searched: ${CMAKE_PREFIX_PATH}\n"
      "Override with -DCMAKE_PREFIX_PATH=... or -DVTK_DIR=/-DQt6_DIR=/-DTBB_DIR=.")
  endif()
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets UiTools)
find_package(TBB REQUIRED CONFIG)
find_package(VTK REQUIRED COMPONENTS
  CommonCore CommonDataModel CommonColor CommonTransforms
  FiltersSources FiltersGeneral
  # 87_vtkio.cpp reads/writes the formats VTK handles natively — nothing else in the project links a
  # VTK IO module (all grid/image I/O goes through GMT.jl + GDAL on the Julia side). IOXML covers the
  # XML family (.vti/.vtr/.vts/.vtp/.vtu + the .pvt* parallel forms + .vtm), IOLegacy the old .vtk,
  # IOHDF the modern .vtkhdf. IOGeometry adds the 3-D mesh-exchange readers (.obj/.stl/.off/.g and
  # vtkGLTFReader for .gltf/.glb) and IOPLY the .ply one, which is a module of its own.
  # FiltersGeometry gives vtkDataSetSurfaceFilter, which is how a structured/unstructured dataset
  # becomes the polydata every iGMT display path already speaks.
  #
  # NOTE for packaging: IOGeometry + IOPLY put NEW DLLs in gmtvtk.dll's import closure. Diff that
  # closure against the published full bundle (check_dll_deps.ps1) before uploading a dll-only zip —
  # a module missing from the runtime the user already has is a load failure naming nothing useful.
  IOXML IOXMLParser IOLegacy IOHDF IOGeometry IOPLY
  # The X,Y plot's File > Export figure: vector PDF (IOExportPDF), SVG (IOExport), PostScript
  # (IOExportGL2PS + RenderingGL2PSOpenGL2). They put 10 DLLs in the import closure that the runtime
  # bundle did not have (dumpbin closure vs gmtvtk_runtime, 2026-10-28): vtkIOExport, vtkIOExportPDF,
  # vtkIOExportGL2PS, vtkRenderingGL2PSOpenGL2, vtkgl2ps, vtklibharu, vtkRenderingVtkJS,
  # vtkRenderingSceneGraph, vtkDomainsChemistry, vtkjsoncpp.
  IOExport IOExportPDF IOExportGL2PS RenderingGL2PSOpenGL2 libharu
  zlib   # 87_vtkio.cpp: the gzip inside a .spz
  FiltersGeometry FiltersCore
  RenderingCore RenderingOpenGL2 RenderingAnnotation RenderingFreeType RenderingLOD
  RenderingContext2D RenderingContextOpenGL2
  RenderingVolume RenderingVolumeOpenGL2   # 88_volume.cpp: the true volume view (ray casting)
  ChartsCore ViewsContext2D
  InteractionStyle InteractionWidgets
  GUISupportQt)

# The whole viewer is ONE translation unit: src/gmtvtk.cpp #includes the src/NN_*.cpp fragments
# (00_includes, 10_geometry, ... 90_c_api). Only gmtvtk.cpp is in this source list; the fragments
# are #included textually (NOT compiled separately — do not add them here, or their file-static
# helpers would multiply-define), keeping internal linkage just as in the old main.cpp.
# mbgrid.c is NOT one of those fragments and must NOT be #included into gmtvtk.cpp: it is plain
# C99 + libm, shares no file-static helper with the viewer, includes none of its headers, and has
# to stay compilable and testable on its own (the test_mbgrid target below). So it is a real second
# translation unit in this list. Its gmtvtk-facing exports are listed in src/libgmtvtk.jl's
# _LIB_SYMBOLS like every other export of this DLL.
# src/satellite.cpp (the SGP4/SDP4 C API) and the ten src/sat_code/*.cpp it wraps are second
# translation units for exactly the same reasons as mbgrid.c: libc-only numerics, no Qt, no VTK,
# no file-static shared with the viewer, and testable on their own (test_satellite below). The
# sat_code tree is Bill Gray's, MIT, vendored VERBATIM — see src/sat_code/PROVENANCE.md; never
# edit it, and never #include any of it into gmtvtk.cpp.
set(SAT_CODE_SRC
  src/sat_code/sgp.cpp    src/sat_code/sgp4.cpp   src/sat_code/sgp8.cpp
  src/sat_code/sdp4.cpp   src/sat_code/sdp8.cpp   src/sat_code/deep.cpp
  src/sat_code/basics.cpp src/sat_code/common.cpp src/sat_code/get_el.cpp
  src/sat_code/tle_out.cpp)

# EXPERIMENTAL -- the swath bathymetry editor (MB-System's mbedit, ported), in src/mbedit/.
# ON/OFF with this ONE line: comment it out and the editor is not built at all (no sources, no
# Tools menu entry, no gmtvtk_mbedit_* exports -- every hook in the viewer sits behind
# #ifdef GMTVTK_MBEDIT). A plain variable on purpose, not option(): an option is CACHED, so
# commenting it out would leave it on. It also switches itself off when src/mbedit/ is absent.
set(IGMT_WITH_MBEDIT ON)

# src/mbedit/ keeps the editor apart from the viewer's code: mbe_core/_canvas/_panels/_editor are
# MB-System's own mbedit-qt with igmt.patch applied, mbedit_window.cpp the window around them; the
# viewer reaches the editor only through mbedit_window.h. MB-System's MBIO library is NOT linked:
# mbedit_mbio.c loads it at run time for every MB-System tool, so nothing here needs MB-System to build.
set(MBEDIT_SRC)
if(IGMT_WITH_MBEDIT AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/mbedit/mbe_editor.cc")
  set(MBE_SRC src/mbedit/mbe_core.cc src/mbedit/mbe_canvas.cc src/mbedit/mbe_panels.cc src/mbedit/mbe_editor.cc)
  # moc runs only on the headers of MB-System's own Qt tools, the ones with Q_OBJECT classes
  qt_wrap_cpp(MBE_MOC src/mbedit/mbe_canvas.h src/mbedit/mbe_panels.h src/mbedit/mbe_editor.h)
  set(MBEDIT_SRC src/mbedit/mbedit_mbio.c ${MBE_SRC} ${MBE_MOC} src/mbedit/mbe_mbio.cpp src/mbedit/mbedit_window.cpp)
  # MB-System's mb_*.h names, answered by the run-time MBIO table
  set_source_files_properties(${MBE_SRC} ${MBE_MOC} src/mbedit/mbedit_window.cpp PROPERTIES
                              INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/src/mbedit/mbio_shim")
  add_compile_definitions(GMTVTK_MBEDIT)
  if(MSVC)
    set_source_files_properties(${MBE_SRC} src/mbedit/mbe_mbio.cpp src/mbedit/mbedit_mbio.c src/mbedit/mbedit_window.cpp
                                PROPERTIES COMPILE_DEFINITIONS "_CRT_SECURE_NO_WARNINGS;_USE_MATH_DEFINES;NOMINMAX")
  endif()
  message(STATUS "gmtvtk: building the EXPERIMENTAL swath editor (src/mbedit/)")
endif()

# EXPERIMENTAL -- the water sound velocity profile editor (MB-System's own mbvelocitytool-qt), in
# src/mbvelocitytool/ (mbvt_core/_plots/_widget are MB-System's files with igmt.patch applied). ON/OFF with this ONE line, like the swath editor above (Tools menu entry and
# gmtvtk_mbvelocity_* exports sit behind #ifdef GMTVTK_MBVELOCITY). It reads swath files through
# the swath editor's run-time MBIO loader, so it is built only when the editor is.
set(IGMT_WITH_MBVELOCITYTOOL ON)

set(MBVELOCITY_SRC)
if(IGMT_WITH_MBVELOCITYTOOL AND MBEDIT_SRC AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/mbvelocitytool/mbvt_widget.cc")
  set(MBVT_SRC src/mbvelocitytool/mbvt_core.cc src/mbvelocitytool/mbvt_plots.cc src/mbvelocitytool/mbvt_widget.cc)
  # moc: these two headers only
  qt_wrap_cpp(MBVT_MOC src/mbvelocitytool/mbvt_plots.h src/mbvelocitytool/mbvt_widget.h)
  set(MBVELOCITY_SRC ${MBVT_SRC} ${MBVT_MOC} src/mbvelocitytool/mbvt_mbio.cpp src/mbvelocitytool/mbvelocity_window.cpp)
  # MB-System's mb_*.h names, answered by the run-time MBIO table
  set_source_files_properties(${MBVT_SRC} PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/src/mbvelocitytool/mbio_shim")
  add_compile_definitions(GMTVTK_MBVELOCITY)
  if(MSVC)
    set_source_files_properties(${MBVT_SRC} src/mbvelocitytool/mbvt_mbio.cpp PROPERTIES
                                COMPILE_DEFINITIONS "_CRT_SECURE_NO_WARNINGS;_USE_MATH_DEFINES;NOMINMAX")
  endif()
  message(STATUS "gmtvtk: building the EXPERIMENTAL sound velocity tool (src/mbvelocitytool/)")
endif()

# EXPERIMENTAL -- the geographic bathymetry editor and patch test tool (MB-System's own mbeditviz-qt),
# in src/mbeditviz/. ON/OFF with this ONE line (Tools menu entry and gmtvtk_mbeditviz_* exports sit
# behind #ifdef GMTVTK_MBEDITVIZ). Like the sound velocity tool it reads swath files through the swath
# editor's run-time MBIO loader, so it is built only when the editor is.
set(IGMT_WITH_MBEDITVIZ ON)

# src/mbview/ is MB-System's src/mbview-qt with the parts of src/mbview it builds from (its legacy OpenGL
# drawing), shared by mbeditviz and mbgrdviz; its mbio/ the MB-System headers they include. Both tools'
# folders hold MB-System's own sources (src/mbeditviz-qt + src/mbeditviz, src/mbgrdviz-qt + src/mbgrdviz),
# each folder with an igmt.patch of what was changed. mbevq_names.h is force-included into all of them: it
# turns their MBIO and MBaux calls into the forwarders of mbevq_mbio.cpp (the libraries are loaded at run
# time). mbeditviz's mb3dsoundings_window/_cloud are the viewer's own (the VTK 3D soundings pane of a swath
# cloud), on the same engine.
set(MBEDITVIZ_SRC)
if(IGMT_WITH_MBEDITVIZ AND MBEDIT_SRC AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/mbeditviz/mbeditviz_prog.c")
  set(_mbv src/mbview)
  set(_mbev src/mbeditviz)
  set(MBVQ_C ${_mbv}/mbview_plot.c ${_mbv}/mbview_process.c ${_mbv}/mbview_primary.c ${_mbv}/mbview_secondary.c
      ${_mbv}/mbview_pick.c ${_mbv}/mbview_nav.c ${_mbv}/mbview_route.c ${_mbv}/mbview_site.c ${_mbv}/mbview_vector.c
      ${_mbv}/mbview_gispoint.c ${_mbv}/mbview_polygon.c ${_mbv}/mbview_polyline.c ${_mbv}/mbview_profile.c
      ${_mbv}/mbv_core.c ${_mbv}/mbv_lists_core.c ${_mbv}/mbv_gislist_core.c ${_mbv}/mbv_soundings_core.c
      ${_mbv}/mbv_globals.c ${_mbv}/mbv_render.c ${_mbv}/mbv_camera.c ${_mbv}/mbv_marks.c ${_mbv}/mbv_draw.c
      ${_mbv}/mbvq_core.c ${_mbv}/mbvq_pick_cpu.c ${_mbv}/mbvq_render_core.c
      ${_mbev}/mbeditviz_core.c ${_mbev}/mbeditviz_prog.c ${_mbev}/mbeditviz_qt_ui.c)
  set(MBVQ_CXX ${_mbv}/mbvq_choice.cc ${_mbv}/mbvq_axes.cc ${_mbv}/mbvq_dialogs.cc ${_mbv}/mbvq_backend_null.cc
      ${_mbv}/mbvq_backend_gl.cc ${_mbv}/mbvq_input.cc ${_mbv}/mbvq_lists.cc ${_mbv}/mbvq_profile.cc
      ${_mbv}/mbvq_soundings.cc ${_mbv}/mbvq_ui.cc ${_mbv}/mbvq_window.cc ${_mbv}/mbevq_mbio.cpp
      ${_mbev}/mbeditviz_qt_controller.cc ${_mbev}/mbeditviz_qt_dialogs.cc ${_mbev}/mbeditviz_qt_filelist.cc
      ${_mbev}/mbeditviz_qt_window.cc ${_mbev}/mbeditviz_window.cpp ${_mbev}/mb3dsoundings_window.cpp
      ${_mbev}/mb3dsoundings_cloud.cpp)
  qt_wrap_cpp(MBVQ_MOC ${_mbev}/mbeditviz_qt_controller.h ${_mbev}/mbeditviz_qt_window.h
              ${_mbv}/mbvq_soundings.h ${_mbv}/mbvq_window.h)
  set(MBEDITVIZ_SRC ${MBVQ_C} ${MBVQ_CXX} ${MBVQ_MOC})
  set(MBV_INC "${CMAKE_CURRENT_SOURCE_DIR}/${_mbv};${CMAKE_CURRENT_SOURCE_DIR}/${_mbv}/mbio")
  set(MBV_DEF "MBVIEW_NO_MOTIF;MBVQ_HAVE_GL;CMAKE_BUILD_SYSTEM;_USE_MATH_DEFINES")
  if(MSVC)
    list(APPEND MBV_DEF _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS NOMINMAX)
    list(APPEND MBV_INC "${CMAKE_CURRENT_SOURCE_DIR}/${_mbv}/win32")   # getopt.h
    set(MBV_FI "/FI${CMAKE_CURRENT_SOURCE_DIR}/${_mbv}/mbevq_names.h")
  else()
    set(MBV_FI "-include;${CMAKE_CURRENT_SOURCE_DIR}/${_mbv}/mbevq_names.h")
  endif()
  if(APPLE)
    list(APPEND MBV_DEF GL_SILENCE_DEPRECATION)
  endif()
  set_source_files_properties(${MBEDITVIZ_SRC} PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/${_mbev};${MBV_INC}"
                              COMPILE_DEFINITIONS "${MBV_DEF}" COMPILE_OPTIONS "${MBV_FI}")
  set_source_files_properties(${MBVQ_CXX} ${MBVQ_MOC} PROPERTIES CXX_STANDARD 17)
  find_package(Qt6 REQUIRED COMPONENTS OpenGL OpenGLWidgets)
  find_package(OpenGL REQUIRED)
  if(APPLE)
    set(MBEDITVIZ_LIBS Qt6::OpenGL Qt6::OpenGLWidgets ${OPENGL_LIBRARIES})
  else()
    set(MBEDITVIZ_LIBS Qt6::OpenGL Qt6::OpenGLWidgets OpenGL::GL OpenGL::GLU)
  endif()
  add_compile_definitions(GMTVTK_MBEDITVIZ)
  message(STATUS "gmtvtk: building the EXPERIMENTAL mbeditviz (src/mbeditviz/, MB-System's mbeditviz-qt)")
endif()

# EXPERIMENTAL -- the survey planning and display tool (MB-System's own mbgrdviz-qt), in src/mbgrdviz/, on
# the libmbview of src/mbview/. ON/OFF with this ONE line (Tools menu entry and gmtvtk_mbgrdviz_* exports
# sit behind #ifdef GMTVTK_MBGRDVIZ). It reads swath files through the swath editor's run-time MBIO loader
# and launches the viewer's editors, so it is built only with mbedit, mbeditviz and mbvelocitytool.
set(IGMT_WITH_MBGRDVIZ ON)

set(MBGRDVIZ_SRC)
if(IGMT_WITH_MBGRDVIZ AND MBEDIT_SRC AND MBEDITVIZ_SRC AND MBVELOCITY_SRC AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/mbgrdviz/mbgrdviz_core.c")
  set(_mbgv src/mbgrdviz)
  set(MBGV_CXX ${_mbgv}/mbgrdviz_qt_controller.cc ${_mbgv}/mbgrdviz_qt_dialogs.cc ${_mbgv}/mbgrdviz_qt_window.cc
      ${_mbgv}/mbgrdviz_window.cpp)
  qt_wrap_cpp(MBGV_MOC ${_mbgv}/mbgrdviz_qt_controller.h ${_mbgv}/mbgrdviz_qt_window.h)
  set(MBGRDVIZ_SRC ${_mbgv}/mbgrdviz_core.c ${_mbgv}/mbgrdviz_qt_ui.c ${MBGV_CXX} ${MBGV_MOC})
  set_source_files_properties(${MBGRDVIZ_SRC} PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/${_mbgv};${MBV_INC}"
                              COMPILE_DEFINITIONS "${MBV_DEF}" COMPILE_OPTIONS "${MBV_FI}")
  set_source_files_properties(${MBGV_CXX} ${MBGV_MOC} PROPERTIES CXX_STANDARD 17)
  add_compile_definitions(GMTVTK_MBGRDVIZ)
  message(STATUS "gmtvtk: building the EXPERIMENTAL mbgrdviz (src/mbgrdviz/, MB-System's mbgrdviz-qt)")
endif()

# EXPERIMENTAL -- the interactive navigation editor (MB-System's own mbnavedit-qt), in src/mbnavedit/.
# ON/OFF with this ONE line (Geophysics > MB-System entry and gmtvtk_mbnavedit_* exports sit behind
# #ifdef GMTVTK_MBNAVEDIT). It reads swath files through the swath editor's run-time MBIO loader, its MBIO
# calls renamed onto the forwarders of src/mbview/mbevq_mbio.cpp, so it is built only with mbeditviz.
set(IGMT_WITH_MBNAVEDIT ON)

set(MBNAVEDIT_SRC)
if(IGMT_WITH_MBNAVEDIT AND MBEDITVIZ_SRC AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/mbnavedit/mbne_core.cc")
  set(_mbne src/mbnavedit)
  set(MBNE_CXX ${_mbne}/mbne_core.cc ${_mbne}/mbne_canvas.cc ${_mbne}/mbne_panels.cc ${_mbne}/mbne_widget.cc
      ${_mbne}/mbne_window.cc ${_mbne}/mbnavedit_window.cpp)
  qt_wrap_cpp(MBNE_MOC ${_mbne}/mbne_canvas.h ${_mbne}/mbne_panels.h ${_mbne}/mbne_widget.h ${_mbne}/mbne_window.h)
  set(MBNAVEDIT_SRC ${MBNE_CXX} ${MBNE_MOC})
  set_source_files_properties(${MBNAVEDIT_SRC} PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/${_mbne};${MBV_INC}"
                              COMPILE_DEFINITIONS "${MBV_DEF}" COMPILE_OPTIONS "${MBV_FI}" CXX_STANDARD 17)
  add_compile_definitions(GMTVTK_MBNAVEDIT)
  message(STATUS "gmtvtk: building the EXPERIMENTAL navigation editor (src/mbnavedit/, MB-System's mbnavedit-qt)")
endif()

# EXPERIMENTAL -- the point cloud editor (MB-System's pointCloudEditor, ported into a window of its own), in
# src/pointcloudeditor/. ON/OFF with this ONE line (Tools menu entry and gmtvtk_pce_* exports sit behind
# #ifdef GMTVTK_PCE). It grids swath files with the mbeditviz engine and projects through mbgrdviz's MBIO
# glue, so it is built only with both.
# OFF since 2026-10-03 (user): not good enough yet -- left out of iGMT, code kept for a future revisit.
set(IGMT_WITH_PCE OFF)

set(PCE_SRC)
if(IGMT_WITH_PCE AND MBEDITVIZ_SRC AND MBGRDVIZ_SRC AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/pointcloudeditor/pce_window.cpp")
  set(PCE_SRC src/pointcloudeditor/pce_window.cpp)
  add_compile_definitions(GMTVTK_PCE)
  message(STATUS "gmtvtk: building the EXPERIMENTAL pointCloudEditor (src/pointcloudeditor/)")
endif()

# EXPERIMENTAL -- the water column viewer (a port of kmwcd_viewer.py, MARUM / MB-System: Kongsberg .kmwcd /
# .kmall water column), in src/wcdviewer/. ON/OFF with this ONE line (Geophysics > MB-System entry and
# gmtvtk_wcd_* exports sit behind #ifdef GMTVTK_WCDVIEWER). Its data side is Julia (src/wcdviewer.jl); it
# needs no MBIO, only the swath editor's host for its parking and busy notice.
set(IGMT_WITH_WCDVIEWER ON)

set(WCDVIEWER_SRC)
if(IGMT_WITH_WCDVIEWER AND MBEDIT_SRC AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/wcdviewer/wcd_window.cpp")
  set(WCDVIEWER_SRC src/wcdviewer/wcd_window.cpp)
  add_compile_definitions(GMTVTK_WCDVIEWER)
  message(STATUS "gmtvtk: building the EXPERIMENTAL water column viewer (src/wcdviewer/)")
endif()

# src/cube/mb_cube.c — CUBE (Combined Uncertainty and Bathymetry Estimator), a verbatim copy of
# MB-System's src/mbaux/mb_cube.c (see src/cube/PROVENANCE.md). Another second C translation unit,
# libc-only, exactly like mbgrid.c. MB_CUBE_BUILD_DLL turns its header's MB_CUBE_API into an export.
set(CUBE_SRC src/cube/mb_cube.c)
set_source_files_properties(${CUBE_SRC} PROPERTIES COMPILE_DEFINITIONS MB_CUBE_BUILD_DLL)

# src/nswing/nswing.c — iGMT's copy of GMT's nswing supplement (the tsunami solver) carrying the
# nested-grid start-up fix GMT_jll has not shipped yet; src/nswing/nswing_igmt.h says why it exists
# and when it goes. Another second C translation unit: it links neither GMT nor netCDF — grids come
# from the host in memory and nc_* is resolved at run time from the netCDF GMT already loaded — so no
# MinGW library ever links into this MSVC one. Hidden visibility on ELF/Mach-O: its plain globals
# (mass, update, deform, ...) share their names with GMT's own nswing in the same process and must
# never interpose; gmtvtk_nswing_run is the only export (NSWING_IGMT_API). OpenMP is optional: the
# solver's row loops run in parallel where the compiler has it (MSVC, GCC) and serially elsewhere.
set(NSWING_SRC src/nswing/nswing.c)
find_package(OpenMP COMPONENTS C)
set(_nswing_opts)
if(OpenMP_C_FOUND)
  list(APPEND _nswing_opts ${OpenMP_C_FLAGS})
endif()
if(MSVC)
  set_source_files_properties(${NSWING_SRC} PROPERTIES COMPILE_DEFINITIONS "_CRT_SECURE_NO_WARNINGS")
else()
  list(APPEND _nswing_opts -fvisibility=hidden)
endif()
set_source_files_properties(${NSWING_SRC} PROPERTIES COMPILE_OPTIONS "${_nswing_opts}")
set(NSWING_LIBS)
if(OpenMP_C_FOUND AND NOT MSVC)
  set(NSWING_LIBS ${OpenMP_C_LIBRARIES})   # MSVC's /openmp pulls in vcomp by itself
endif()

# EXPERIMENTAL -- the navigation adjustment tool (MB-System's own mbnavadjust-qt), in src/mbnavadjust/, on
# the libmbview of src/mbview/. ON/OFF with this ONE line (Geophysics > MB-System entry and
# gmtvtk_mbnavadjust_* exports sit behind #ifdef GMTVTK_MBNAVADJUST). Its MBIO and MBaux calls are renamed
# onto the forwarders of src/mbview/mbevq_mbio.cpp, and the system() of mbnavadjust_invertnav.c onto the
# host's run callback (mbevq_system, 90_c_api.cpp), so it is built only with mbeditviz. x11/ is
# mbnavadjust-qt's own X11/Intrinsic.h stand-in, for mbnavadjust_prog.c (compiled by mbnaq_prog.c).
set(IGMT_WITH_MBNAVADJUST ON)

set(MBNAVADJUST_SRC)
if(IGMT_WITH_MBNAVADJUST AND MBEDITVIZ_SRC AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/mbnavadjust/mbnaq_core.cc")
  set(_mbna src/mbnavadjust)
  set(MBNA_C ${_mbna}/mbnavadjust_io.c ${_mbna}/mbnavadjust_autopick.c ${_mbna}/mbnavadjust_invertnav.c
      ${_mbna}/mbnaq_prog.c)
  set(MBNA_CXX ${_mbna}/mbnaq_bridge.cc ${_mbna}/mbnaq_core.cc ${_mbna}/mbnaq_plots.cc ${_mbna}/mbnaq_views.cc
      ${_mbna}/mbnaq_controller.cc ${_mbna}/mbnaq_terminal.cc ${_mbna}/mbnaq_widgets.cc ${_mbna}/NavAdjustWindow.cc
      ${_mbna}/mbnavadjust_window.cpp)
  qt_wrap_cpp(MBNA_MOC ${_mbna}/mbnaq_plots.h ${_mbna}/mbnaq_controller.h
              ${_mbna}/mbnaq_terminal.h ${_mbna}/mbnaq_widgets.h ${_mbna}/NavAdjustWindow.h)
  set(MBNAVADJUST_SRC ${MBNA_C} ${MBNA_CXX} ${MBNA_MOC})
  set_source_files_properties(${MBNAVADJUST_SRC} PROPERTIES
                              INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/${_mbna}/x11;${CMAKE_CURRENT_SOURCE_DIR}/${_mbna};${MBV_INC}"
                              COMPILE_DEFINITIONS "${MBV_DEF};MBNAVADJUST_STATIC" COMPILE_OPTIONS "${MBV_FI}")
  set_source_files_properties(${_mbna}/mbnavadjust_invertnav.c PROPERTIES COMPILE_DEFINITIONS "${MBV_DEF};MBNAVADJUST_STATIC;system=mbevq_system")
  set_source_files_properties(${MBNA_CXX} ${MBNA_MOC} PROPERTIES CXX_STANDARD 17)
  add_compile_definitions(GMTVTK_MBNAVADJUST)
  message(STATUS "gmtvtk: building the EXPERIMENTAL navigation adjustment tool (src/mbnavadjust/, MB-System's mbnavadjust-qt)")
endif()

set(GMTVTK_SRC src/gmtvtk.cpp src/crashreport.cpp src/mbgrid.c ${CUBE_SRC} ${NSWING_SRC} src/satellite.cpp ${SAT_CODE_SRC} ${MBEDIT_SRC} ${MBVELOCITY_SRC} ${MBNAVEDIT_SRC} ${MBEDITVIZ_SRC} ${MBGRDVIZ_SRC} ${PCE_SRC} ${WCDVIEWER_SRC} ${MBNAVADJUST_SRC})

# deps/ui/*.ui are loaded at RUNTIME (QUiLoader, see FocalMechanismsDialog in 70_window.cpp) for
# dialogs where the .ui must stay the single source of truth — no hand-ported C++ to fall out of
# sync with. GMTVTK_UI_DIR points at the source tree's ui/ dir (dev-only unregistered package,
# same pragmatic hard-coded-path style as VTK_DIR/Qt6_DIR/TBB_DIR above).
add_compile_definitions(GMTVTK_UI_DIR="${CMAKE_CURRENT_SOURCE_DIR}/ui")
add_compile_definitions(GMTVTK_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../data")

# The viewer is ONE translation unit (gmtvtk.cpp #includes every NN_*.cpp fragment), so its object
# file long ago passed the 65279-section COFF limit that /bigobj lifts — the test build, which adds
# the GMTVTK_TEST_API hooks on top, hit it first ("fatal error C1128"). All three targets compile the
# same TU, so all three need the flag.
if(MSVC)
  add_compile_options(/bigobj)
  # Ship a PDB even for the optimised build. Costs nothing at run time (the file sits beside the DLL
  # and is never loaded unless something asks), and without it a crash address is unreadable: an
  # intermittent access violation could only be chased through raw disassembly.
  add_compile_options(/Zi)
  add_link_options(/DEBUG /OPT:REF /OPT:ICF)
endif()

# Shared library — the Julia/host bridge (C API: gmtvtk_view_grid / gmtvtk_view_demo / ...).
add_library(gmtvtk SHARED ${GMTVTK_SRC})
target_link_libraries(gmtvtk PRIVATE Qt6::Widgets Qt6::UiTools TBB::tbb ${VTK_LIBRARIES} ${CMAKE_DL_LIBS} ${NSWING_LIBS} ${MBEDITVIZ_LIBS})
vtk_module_autoinit(TARGETS gmtvtk MODULES ${VTK_LIBRARIES})
if(MSVC)
  # Loaded from a NETWORK share (a lab installs the depot on the students' roaming profile), an image is
  # paged straight off the share, and a page Windows dropped from memory must be read from there again:
  # if the share does not answer, the process dies of EXCEPTION_IN_PAGE_ERROR (crash report
  # 2026-12-10, Qt6Core.dll on \\si-vdiprofiles...). /SWAPRUN:NET has the loader copy this DLL whole into
  # the page file at load when it lies on the network, so its pages never need the share again — which is
  # also what lets crashreport.cpp's IN_PAGE_ERROR handler (code in THIS DLL) run while the share is gone.
  target_link_options(gmtvtk PRIVATE /SWAPRUN:NET)
endif()

# Dev-only numerics regressions, skipped for a package build.
if(NOT GMTVTK_PACKAGE)
  # Numerics regression for mbgrid.c — pure C, links nothing but libm, runs in well under a second.
  # Built by the default `all` target; run deps/build/test_mbgrid.
  add_executable(test_mbgrid src/mbgrid.c src/test_mbgrid.c)
  if(NOT MSVC)
    target_link_libraries(test_mbgrid PRIVATE m)
  endif()

  # Numerics regression for satellite.cpp — same shape as test_mbgrid: pure C/C++, libm only,
  # no Qt, no VTK, well under a second. It checks the propagator against Bill Gray's OWN
  # published state vectors (src/sat_code/test2_reference.txt), so a bad vendoring or a broken
  # model dispatch fails here rather than as a wrong ground track much later.
  add_executable(test_satellite src/satellite.cpp ${SAT_CODE_SRC} src/test_satellite.c)
  target_compile_definitions(test_satellite PRIVATE
    SAT_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/sat_code")
  if(NOT MSVC)
    target_link_libraries(test_satellite PRIVATE m)
  endif()
endif()

# The desktop launcher — deps/src/launcher.c, a tiny standalone executable that has NOTHING to do
# with gmtvtk.dll: it starts julia + iview_app.jl, shows the splash, and creates the desktop icon.
# It must run on a machine where Qt/VTK are missing or broken (that is exactly when the user needs
# a readable error), so it links only OS libraries — never Qt, VTK, TBB or gmtvtk itself.
#
# One binary per OS, replacing the Windows-only iview_app.vbs + make_desktop_shortcut.vbs +
# iview_splash.hta, which had no equivalent on Linux/macOS (so those platforms had no icon at all).
# On macOS it compiles as Objective-C: the splash is Cocoa, and ObjC is a superset of C, so the one
# source file serves all three platforms without a second implementation.
add_executable(igmt src/launcher.c)
if(WIN32)
  set_target_properties(igmt PROPERTIES WIN32_EXECUTABLE TRUE)  # no console flash on double-click
  # shell32/ole32/uuid: IShellLink (the .lnk) + SHGetKnownFolderPath. oleaut32: OleLoadPicture,
  # which is what decodes the splash JPEG without pulling in an image library.
  # msimg32: AlphaBlend, for compositing the splash's corner icon over the nebula with real alpha
  # (the area-averaged bitmap icon_scaled_bitmap builds -- see launcher.c).
  target_link_libraries(igmt PRIVATE shell32 ole32 oleaut32 uuid shlwapi user32 gdi32 msimg32)
elseif(APPLE)
  # OBJC is NOT in project(... LANGUAGES C CXX) — only this one file needs it, and asking for it
  # unconditionally would demand an Objective-C compiler on Windows and Linux, which have none.
  # Without this, setting LANGUAGE OBJC below fails the GENERATE step outright: "The language OBJC
  # was requested for compilation but was not enabled" (broke MacBinaries.yml on 8fcd733).
  enable_language(OBJC)
  set_source_files_properties(src/launcher.c PROPERTIES LANGUAGE OBJC)
  target_link_libraries(igmt PRIVATE "-framework Cocoa" "-framework QuartzCore")
else()
  find_package(X11 REQUIRED)
  target_include_directories(igmt PRIVATE ${X11_INCLUDE_DIR})
  target_link_libraries(igmt PRIVATE ${X11_LIBRARIES})
endif()

# Test-only shared library — SAME source, built a second time with GMTVTK_TEST_API defined so
# the gmtvtk_*_test hooks in 90_c_api.cpp (guarded by #ifdef GMTVTK_TEST_API) compile in. The
# production `gmtvtk` target above gets no such define, so those symbols never enter its export
# table. Needed as a second full compile (not a separate .cpp) because the test hooks call
# static-linkage internals (faultApplyGeom, mecaDragTo, addSymbols, ...) that only exist inside
# this one TU. Built automatically by `deps/build.bat`'s plain `cmake --build build` (Ninja's
# default target is "all") — no build.bat edit needed.
add_library(gmtvtk_test SHARED ${GMTVTK_SRC})
target_compile_definitions(gmtvtk_test PRIVATE GMTVTK_TEST_API)
if(WIN32)
  # a native crash in the GUI tier prints its whole stack (own TU: it needs <windows.h>)
  target_sources(gmtvtk_test PRIVATE src/test_crashstack.cpp)
endif()
target_link_libraries(gmtvtk_test PRIVATE Qt6::Widgets Qt6::UiTools TBB::tbb ${VTK_LIBRARIES} ${CMAKE_DL_LIBS} ${NSWING_LIBS} ${MBEDITVIZ_LIBS})
vtk_module_autoinit(TARGETS gmtvtk_test MODULES ${VTK_LIBRARIES})

# ELF ONLY, and it is what makes this library usable at all on Linux.
#
# The twin is the SAME source compiled twice, so both libraries define the same global symbols. On
# Windows that is harmless — a DLL is self-contained and each keeps its own copy. On ELF, global
# symbols are INTERPOSABLE: a call inside libgmtvtk_test.so to any non-static function they share
# binds to whichever library the loader saw FIRST, which is libgmtvtk.so (Julia dlopens it before
# the tests ask for the twin). The test hooks then run against the production library's state
# instead of their own, and read back nonsense — "\b" for a combo's text, unparseable bytes for a
# number, 0 for a hook that plainly succeeded.
#
# -Bsymbolic binds this library's own references to its own definitions at link time, restoring the
# per-library isolation the Windows build gets for free. macOS needs nothing: Mach-O's two-level
# namespace already records which library each symbol came from.
if(UNIX AND NOT APPLE)
  target_link_options(gmtvtk_test PRIVATE "-Wl,-Bsymbolic")
endif()

# Linux runtime staging is independent of the Windows packaging block below.
if(GMTVTK_LINUX_BUNDLE)
  if(NOT UNIX OR APPLE)
    message(FATAL_ERROR GMTVTK_LINUX_BUNDLE_is_Linux-only)
  endif()
  if(NOT CMAKE_PREFIX_PATH)
    message(FATAL_ERROR GMTVTK_LINUX_BUNDLE_needs_CMAKE_PREFIX_PATH)
  endif()
  set_target_properties(gmtvtk PROPERTIES INSTALL_RPATH $ORIGIN)
  install(TARGETS gmtvtk LIBRARY DESTINATION .)
  install(TARGETS igmt RUNTIME DESTINATION .)   # the desktop launcher — see add_executable(igmt)
  list(GET CMAKE_PREFIX_PATH 0 GMTVTK_LINUX_CONDA_PREFIX)
  configure_file(cmake/linux_bundle.cmake.in linux_bundle.cmake @ONLY)
  install(SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/linux_bundle.cmake)
endif()

# macOS runtime staging -- same job as GMTVTK_LINUX_BUNDLE, same division of labour (this stages,
# deps/build_mac.sh rewrites install names + codesigns), different loader vocabulary: @loader_path
# where Linux says $ORIGIN. Turned on by deps/build_mac.sh and by .github/workflows/MacBinaries.yml;
# a plain dev build on a Mac wants none of it (it links straight against Homebrew's own dylibs).
if(GMTVTK_MACOS_BUNDLE)
  if(NOT APPLE)
    message(FATAL_ERROR GMTVTK_MACOS_BUNDLE_is_macOS-only)
  endif()
  if(NOT CMAKE_PREFIX_PATH)
    message(FATAL_ERROR GMTVTK_MACOS_BUNDLE_needs_CMAKE_PREFIX_PATH)
  endif()
  # INSTALL_NAME_DIR, not INSTALL_RPATH: a dylib's own LC_ID_DYLIB is what every OTHER file in the
  # bundle records as the path to it, so leaving it at the build-tree default would bake an absolute
  # path into the plugins. @loader_path here means "beside whoever loaded me", which is exactly the
  # flat bundle layout. build_mac.sh re-asserts it after its rewrite pass, since install_name_tool
  # is what has the last word.
  set_target_properties(gmtvtk PROPERTIES INSTALL_NAME_DIR "@loader_path" BUILD_WITH_INSTALL_NAME_DIR ON)
  install(TARGETS gmtvtk LIBRARY DESTINATION .)
  install(TARGETS igmt RUNTIME DESTINATION .)   # the desktop launcher — see add_executable(igmt)
  list(GET CMAKE_PREFIX_PATH 0 GMTVTK_MACOS_PREFIX)
  configure_file(cmake/macos_bundle.cmake.in macos_bundle.cmake @ONLY)
  install(SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/macos_bundle.cmake)
endif()

# ============================================================================
# Optional redistributable package — gmtvtk.dll + EVERY runtime DLL it needs
# (VTK, Qt, TBB) + the Qt platform plugins, so the package runs on a box
# WITHOUT VTK/Qt installed — PLUS the Julia bridge (src/, Project.toml,
# deps/ui, data/) and an NSIS installer that drops a Desktop + Start Menu icon
# launching the real Julia-driven app (iview_app.jl). The dev-only test binaries are skipped
# entirely above when this is ON — it is never built or shipped in the
# package. OFF by default (a normal dev build wants none of this).
#
#   cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGMTVTK_PACKAGE=ON
#   cmake --build build
#   cmake --build build --target package      # -> iGMT-0.1.0-win64.{zip,exe}
#
# How the DLLs are gathered:
#   * VTK + TBB + Qt6 core DLLs: install(... RUNTIME_DEPENDENCIES ...) scans the
#     built binaries for their imports and resolves them from the toolchain bins.
#   * Qt *plugins* (platforms/qwindows.dll, styles, imageformats) are loaded at
#     RUNTIME, not import-linked, so the scanner cannot see them -> windeployqt
#     (pointed at gmtvtk.dll itself — windeployqt accepts a dll, not just an exe).
#
# Installed layout mirrors the dev tree exactly (deps/build/gmtvtk.dll + its
# runtime DLLs beside it, deps/ui/*.ui, src/, Project.toml, data/) so
# src/libgmtvtk.jl's _PKGROOT-relative paths and gmtvtk.dll's own runtime
# self-location (gmtvtkUiDir(), 30_app.cpp) resolve unchanged on the
# destination machine. The installed launcher (deps/build/igmt.exe, given the
# install root as --root) assumes Julia + this package's deps (GMT.jl, ...) are already
# installed/instantiated on the destination machine — this does not bundle or
# bootstrap Julia itself.
# ============================================================================

if(GMTVTK_PACKAGE AND NOT WIN32)
  message(FATAL_ERROR GMTVTK_PACKAGE_is_currently_Windows-only)
endif()

if(GMTVTK_PACKAGE AND WIN32)
  # Derive the toolchain runtime-DLL dirs from the *_DIR cmake-config locations
  # (each is <root>/lib/cmake/<pkg>, so the bin dir is three levels up + /bin).
  get_filename_component(_VTK_ROOT "${VTK_DIR}/../../.." ABSOLUTE)
  get_filename_component(_QT_ROOT  "${Qt6_DIR}/../../.." ABSOLUTE)
  get_filename_component(_TBB_ROOT "${TBB_DIR}/../../.." ABSOLUTE)
  set(_VTK_BIN "${_VTK_ROOT}/bin")
  set(_QT_BIN  "${_QT_ROOT}/bin")
  set(_TBB_BIN "${_TBB_ROOT}/bin")

  # Install gmtvtk.dll into the SAME relative dir the dev build already uses
  # (deps/build), and have CMake resolve + install its dependent DLLs there
  # too. System/Windows DLLs are excluded. COMPONENT full: this goes into the
  # big runtime bundle (see the two-zip split below).
  install(TARGETS gmtvtk
    RUNTIME_DEPENDENCY_SET gmtvtk_deps
    RUNTIME DESTINATION deps/build COMPONENT full
    LIBRARY DESTINATION deps/build COMPONENT full
    ARCHIVE DESTINATION deps/build COMPONENT full)

  # A SECOND, independent copy of just gmtvtk.dll under its own component —
  # this is what makes the small "dll-only" zip below. Same file, different
  # component staging dir; no conflict with the COMPONENT full install above.
  install(FILES "$<TARGET_FILE:gmtvtk>" DESTINATION deps/build COMPONENT dll)

  # The launcher rides in the small zip TOO. It is not a VTK module (see the note below about
  # never smuggling those in here) — it links no bundled library at all, so it cannot desync from
  # the pinned runtime. It has to be here because a machine that already has the full runtime only
  # ever fetches this zip: leaving igmt.exe out of it would mean no desktop icon until the next
  # RUNTIME_VERSION bump.
  install(FILES "$<TARGET_FILE:igmt>" DESTINATION deps/build COMPONENT dll)

  # The TEST TWIN rides in the small zip as well, and ONLY in the small zip: it is the sole home of
  # the gmtvtk_*_test API, and a machine that did not build this repo cannot produce it (that needs
  # the Qt/VTK SDK, not the runtime bundle). Without it every test asserting through that API fails
  # as "not found" on any CI runner, which is why the GUI tier could never be run there. Deliberately
  # NOT in COMPONENT full — the runtime bundle is what a user installs, and the test API has no
  # business on a user's machine.
  install(FILES "$<TARGET_FILE:gmtvtk_test>" DESTINATION deps/build COMPONENT dll)

  # ...and NOTHING ELSE: the dll-only zip is gmtvtk.dll, the launcher and the test twin.
  #
  # It used to carry a `_GMTVTK_DLL_EXTRA_MODULES` list as well — any VTK module the PINNED full
  # bundle predated. That existed because the two zips move at different speeds (deps/build.jl):
  # link one module the published iGMT-win64-full.zip does not contain and every existing install
  # gets a DLL that LoadLibrary cannot load at all, reported by Julia as a missing gmtvtk_* symbol
  # naming nothing useful. Found 2026-07-29 — vtkHDFReader pulled in vtkIOHDF + vtkhdf5 +
  # vtkhdf5_hl + vtkFiltersTemporal, none of them in runtime-0.1.
  #
  # Dropped 2026-08-26: deps/RUNTIME_VERSION now pins runtime-0.2, whose bundle carries all four,
  # and .full_runtime_installed stores the installed TAG so a pin bump actually re-fetches on
  # machines that already have a runtime. The entries were duplicates of files the target machine
  # already has, exactly the condition this block's own note said to remove it under. Verified by
  # deps/check_dll_deps.ps1 against the published runtime-0.2 bundle with NO dll zip in the
  # baseline: 81 modules walked, remainder empty.
  #
  # If the C++ ever links a module a published bundle lacks, the fix is a new full bundle + a
  # RUNTIME_VERSION bump, not a module smuggled into this component. Run check_dll_deps.ps1 before
  # every upload — that is what tells the two apart.

  # `.dll_requires` — the contract between the two zips. Lists every non-system DLL gmtvtk.dll
  # imports, transitively, computed at package time by the same resolver install(RUNTIME_DEPENDENCY_SET)
  # uses. deps/build.jl checks it after extracting and src/libgmtvtk.jl repeats it when dlopen
  # fails, so "a module is missing" is reported AS THAT, instead of as a missing gmtvtk_* symbol.
  # Shipped in BOTH components: the full bundle should always satisfy its own manifest, and the
  # dll-only zip is the one that can outrun the installed bundle.
  install(CODE "
    file(GET_RUNTIME_DEPENDENCIES
      LIBRARIES \"$<TARGET_FILE:gmtvtk>\"
      RESOLVED_DEPENDENCIES_VAR _res
      UNRESOLVED_DEPENDENCIES_VAR _unres
      DIRECTORIES \"${_VTK_BIN}\" \"${_QT_BIN}\" \"${_TBB_BIN}\"
      PRE_EXCLUDE_REGEXES \"api-ms-.*\" \"ext-ms-.*\"
      POST_EXCLUDE_REGEXES \".*[\\\\/][Ss]ystem32[\\\\/].*\\\\.dll$\" \".*[\\\\/]WINDOWS[\\\\/].*\")
    set(_lines \"# gmtvtk.dll runtime dependencies, generated at package time. One filename per line.\\n\")
    foreach(_dep IN LISTS _res)
      get_filename_component(_n \"\${_dep}\" NAME)
      string(APPEND _lines \"\${_n}\\n\")
    endforeach()
    file(WRITE \"\${CMAKE_INSTALL_PREFIX}/deps/build/.dll_requires\" \"\${_lines}\")
    if(_unres)
      message(WARNING \"gmtvtk.dll has UNRESOLVED dependencies: \${_unres}\")
    endif()
  " COMPONENT dll)
  install(CODE "
    file(GET_RUNTIME_DEPENDENCIES
      LIBRARIES \"$<TARGET_FILE:gmtvtk>\"
      RESOLVED_DEPENDENCIES_VAR _res
      UNRESOLVED_DEPENDENCIES_VAR _unres
      DIRECTORIES \"${_VTK_BIN}\" \"${_QT_BIN}\" \"${_TBB_BIN}\"
      PRE_EXCLUDE_REGEXES \"api-ms-.*\" \"ext-ms-.*\"
      POST_EXCLUDE_REGEXES \".*[\\\\/][Ss]ystem32[\\\\/].*\\\\.dll$\" \".*[\\\\/]WINDOWS[\\\\/].*\")
    set(_lines \"# gmtvtk.dll runtime dependencies, generated at package time. One filename per line.\\n\")
    foreach(_dep IN LISTS _res)
      get_filename_component(_n \"\${_dep}\" NAME)
      string(APPEND _lines \"\${_n}\\n\")
    endforeach()
    file(WRITE \"\${CMAKE_INSTALL_PREFIX}/deps/build/.dll_requires\" \"\${_lines}\")
  " COMPONENT full)

  install(RUNTIME_DEPENDENCY_SET gmtvtk_deps
    PRE_EXCLUDE_REGEXES
      "api-ms-.*" "ext-ms-.*" "^hvsifiletrust.dll$" "^pdmutilities.dll$"
    POST_EXCLUDE_REGEXES
      ".*[\\/][Ss]ystem32[\\/].*\\.dll$" ".*[\\/]WINDOWS[\\/].*"
    DIRECTORIES "${_VTK_BIN}" "${_QT_BIN}" "${_TBB_BIN}"
    DESTINATION deps/build
    COMPONENT full)

  # Qt runtime plugins (not import-linked) — let windeployqt drop them next to
  # the installed gmtvtk.dll. Runs at `cmake --install` / package time.
  # COMPONENT full only — the dll-only zip ships no Qt plugins.
  find_program(WINDEPLOYQT_EXE windeployqt HINTS "${_QT_BIN}")
  if(WINDEPLOYQT_EXE)
    install(CODE "
      message(STATUS \"windeployqt: staging Qt plugins into deps/build\")
      execute_process(COMMAND \"${WINDEPLOYQT_EXE}\"
        --release --no-translations --no-compiler-runtime
        --dir \"\${CMAKE_INSTALL_PREFIX}/deps/build\"
        \"\${CMAKE_INSTALL_PREFIX}/deps/build/gmtvtk.dll\")
    " COMPONENT full)
  else()
    message(WARNING "windeployqt not found in ${_QT_BIN}; Qt platform plugins will be MISSING from the package")
  endif()

  # The Julia bridge — same relative layout as the dev checkout, trailing
  # slashes so CONTENTS land at DESTINATION (not nested one level deeper).
  # Only these ship: they're the ONLY .ui files loaded at RUNTIME (QUiLoader — grep
  # `gmtvtkUiDir() +` across deps/src to check the list is complete; a missing one
  # means that dialog simply refuses to open on an installed copy). Every other
  # deps/ui/*.ui is a hand-ported design reference the running app never reads, not
  # needed on the destination machine. COMPONENT full only — the dll-only zip is just
  # the DLL, the .jl side is already on disk from the git clone.
  install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../src/"  DESTINATION src COMPONENT full PATTERN ".claude" EXCLUDE)
  # EVERY .ui, by directory. A hand-kept list of file names went stale the moment a dialog was added
  # without being added here too: 39 of the 68 .ui files were listed, so 29 dialogs -- ecmwf_dialog,
  # sentinelhub_dialog, nswing, ecv_dialog among them -- shipped in no bundle at all and could only
  # ever open from a source tree. A directory install cannot forget a file. (" - Copy" scratch files
  # are not part of the app.)
  install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/ui/" DESTINATION deps/ui COMPONENT full
          FILES_MATCHING PATTERN "*.ui" PATTERN "*Copy*" EXCLUDE)
  install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../data/" DESTINATION data COMPONENT full)
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../Project.toml"        DESTINATION . COMPONENT full)
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../iview_app.jl"        DESTINATION . COMPONENT full)
  # Splash background, both encodings: the .jpg is what Win32/Cocoa decode, the .bmp is what the
  # X11 splash reads (Xlib decodes no image format). Shipped together so one installed tree serves
  # whichever platform's launcher is looking, and so a git checkout and an installed tree behave
  # the same — splash_image_path() looks here first, then in deps/assets.
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/crystalball.jpg" DESTINATION . COMPONENT full)
  # …and the .bmp ONLY WHERE IT IS READ. Win32 decodes the .jpg through WIC and Cocoa through
  # NSImage (launcher.c's splash_win32/splash_cocoa); only the X11 path reads a .bmp, because Xlib
  # decodes no image format at all. An uncompressed 24-bit BMP is 3 bytes per pixel -- shipping it
  # to Windows and macOS added ~800 kB to those bundles for a file their launchers never open.
  # `igmt_splash.bmp` (the icon overlay that same X11 path blits) was never installed at all, so an
  # installed tree silently lost the icon on the splash; it travels with the background now.
  if(UNIX AND NOT APPLE)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/crystalball.bmp" DESTINATION . COMPONENT full)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/igmt_splash.bmp" DESTINATION . COMPONENT full)
  endif()
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/igmt.ico"        DESTINATION . COMPONENT full)
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/app_icon.png"    DESTINATION . COMPONENT full)  # Linux .desktop icon
  # The launcher itself, beside gmtvtk.dll. `igmt --install-shortcut` then makes the desktop icon
  # on whatever OS this tree was installed on; the NSIS shortcuts below point straight at it.
  install(TARGETS igmt RUNTIME DESTINATION deps/build COMPONENT full)

  # CPack — TWO zips (full runtime bundle + dll-only) plus an NSIS installer
  # (Desktop + Start Menu icon, always the full bundle — see below).
  #
  # CPACK_ARCHIVE_COMPONENT_INSTALL + COMPONENTS_GROUPING IGNORE make the ZIP
  # generator emit ONE ARCHIVE PER COMPONENT instead of one archive with
  # everything: component "full" -> CPACK_ARCHIVE_FULL_FILE_NAME.zip (rarely
  # changes — VTK/Qt/TBB runtime, pinned by deps/RUNTIME_VERSION on the Julia
  # side), component "dll" -> CPACK_ARCHIVE_DLL_FILE_NAME.zip (just gmtvtk.dll,
  # re-uploaded to the fixed "dll-latest" release tag on every rebuild — see
  # deps/build.jl). This does NOT affect NSIS: CPACK_NSIS_COMPONENT_INSTALL is
  # left OFF (default), so the .exe installer stays monolithic and always
  # contains the full set regardless of component tags.
  #
  # CPACK_COMPONENTS_ALL is deliberately NOT set here — CPack auto-fills it
  # from the COMPONENT tags on the install() calls above. A hardcoded
  # set(CPACK_COMPONENTS_ALL "full;dll") here would silently overwrite any
  # `cpack -D CPACK_COMPONENTS_ALL=dll` passed on the command line: CPack runs
  # this whole file as a cmake script on every `cpack` invocation, and a plain
  # set() always wins over a pre-existing -D value. Leaving it unset is what
  # makes single-component builds (below) actually work.
  set(CPACK_GENERATOR "ZIP;NSIS")
  set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
  set(CPACK_COMPONENTS_GROUPING IGNORE)
  set(CPACK_ARCHIVE_FULL_FILE_NAME "iGMT-win64-full")
  set(CPACK_ARCHIVE_DLL_FILE_NAME  "gmtvtk-win64")
  set(CPACK_PACKAGE_NAME "iGMT")
  set(CPACK_PACKAGE_VENDOR "InteractiveGMT")
  set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
  set(CPACK_SYSTEM_NAME "win64")
  set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-${CPACK_SYSTEM_NAME}")
  set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Self-contained Qt6 + VTK 3-D viewer for GMT.jl (bundled runtime)")
  set(CPACK_PACKAGE_INSTALL_DIRECTORY "iGMT")

  # NSIS: Desktop + Start Menu shortcuts to the installed launcher, using the
  # iGMT icon (deps/assets/igmt.ico, same PNG source as the in-app QIcon, see
  # deps/src/_app_icon.h). Raw NSIS script (CPACK_NSIS_EXTRA_*_COMMANDS) rather
  # than CPACK_PACKAGE_EXECUTABLES/CPACK_NSIS_MENU_LINKS so the shortcut can name
  # the icon file explicitly.
  #
  # include(CPack) DUMPS every CPACK_* variable verbatim into a GENERATED
  # CPackConfig.cmake as set(VAR "..."), which `cpack.exe` then RE-PARSES as
  # CMake — so this value gets CMake-string-parsed TWICE. A literal `"` here
  # closes that second parse's string early and corrupts the .nsi it writes
  # (verified: produced `CreateShortCut ;$DESKTOP/...` — the `"` vanished and
  # NSIS then read stray text as a comment, "expects 2-9 parameters, got 0").
  # `\"` (one literal backslash + quote, i.e. `\\\"` in THIS file's source)
  # survives the first parse as an escaped quote the second parse then turns
  # into a real `"` — the double-escaping CPack's own docs call out for
  # CPACK_NSIS_EXTRA_INSTALL_COMMANDS. Forward slashes throughout (NSIS's file
  # functions accept "/" fine on Windows; sidesteps a THIRD escaping layer).
  set(CPACK_NSIS_MUI_ICON    "${CMAKE_CURRENT_SOURCE_DIR}/assets/igmt.ico")
  set(CPACK_NSIS_MUI_UNIICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/igmt.ico")
  set(CPACK_NSIS_DISPLAY_NAME "iGMT")
  set(CPACK_NSIS_PACKAGE_NAME "iGMT")
  set(CPACK_NSIS_EXTRA_INSTALL_COMMANDS "
    CreateShortCut \\\"$DESKTOP/iGMT.lnk\\\" \\\"$INSTDIR/deps/build/igmt.exe\\\" '--root=\\\"$INSTDIR\\\"' \\\"$INSTDIR/igmt.ico\\\"
    CreateDirectory \\\"$SMPROGRAMS/iGMT\\\"
    CreateShortCut \\\"$SMPROGRAMS/iGMT/iGMT.lnk\\\" \\\"$INSTDIR/deps/build/igmt.exe\\\" '--root=\\\"$INSTDIR\\\"' \\\"$INSTDIR/igmt.ico\\\"
  ")
  set(CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS "
    Delete \\\"$DESKTOP/iGMT.lnk\\\"
    Delete \\\"$SMPROGRAMS/iGMT/iGMT.lnk\\\"
    RMDir \\\"$SMPROGRAMS/iGMT\\\"
  ")
  include(CPack)
endif()
