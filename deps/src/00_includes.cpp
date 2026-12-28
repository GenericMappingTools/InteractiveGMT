// gmtvtk — self-contained Qt6 + VTK 9.6 3-D viewer for GMT data (native QMenu UI +
// VTK 3-D; see ../QTVTK_PLAN.md). No dependency on f3d.
//
// Builds as a shared library (C API `gmtvtk_view_grid` / `gmtvtk_view_demo`, ccall'd from
// Julia). A grid surface is a vtkPolyData (points + quad cells + a z scalar) wrapped in the
// polished chrome: native menubar, right-click context menu, cube axes, scalar bar, gradient
// background, live coordinate readout, an interaction gizmo, and vertical exaggeration.

#include <QApplication>
#include <QClipboard>
#include <QMainWindow>
#include <QMenuBar>
#include <QMenu>
#include <QStatusBar>
#include <QAction>
#include <QInputDialog>
#include <QFileDialog>
#include <QMessageBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPointer>
#include <QProgressBar>
#include <QProgressDialog>
#include <QComboBox>
#include <QStandardItemModel>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QPushButton>
#include <QSurfaceFormat>
#include <QWindow>
#include <QString>
#include <QRegularExpression>
#include <QBuffer>
#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QDockWidget>
#include <QWidget>
#include <QScrollArea>
#include <QFormLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QDoubleValidator>
#include <QIntValidator>
#include <algorithm>
#include <string>
#include <cstring>
#include <cmath>
#include <cstdlib>			// std::getenv -- the non-Windows envFlag() in 70_window.cpp
#if !defined(_WIN32)
#include <dlfcn.h>
#define __declspec(x)
#define __stdcall
#endif
#if !defined(_WIN32)
#include <dlfcn.h>
#define __declspec(x)
#define __stdcall
#endif
#if !defined(_WIN32)
#include <dlfcn.h>
#endif
#include <QSlider>
#include <QScrollBar>
#include <QStyleFactory>
#include <QScreen>
#include <QLabel>
#include <QCheckBox>
#include <QFrame>
#include <QGroupBox>
#include <QRadioButton>
#include <QButtonGroup>
#include <QActionGroup>
#include <QWidgetAction>
#include <QShortcut>
#include <functional>
#include <algorithm>
#include <map>
#include <QToolTip>
#include <QColorDialog>
#include <QTimer>
#include <QPoint>
#include <QCursor>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QResizeEvent>
#include <QFontMetrics>
#include <functional>
#include <QFile>
#include <QUiLoader>
#include <QTextStream>
#include <QPlainTextEdit>
#include <QTextBlock>
#include <QTextCursor>
#include <QLineEdit>
#include <QFont>
#include <QTabWidget>
#include <QTabBar>
#include <QTableWidget>
#include <QAbstractTableModel>
#include <QTableView>
#include <QListWidget>
#include <QHeaderView>
#include <QAbstractItemView>
#include <QToolButton>
#include <QToolBar>
#include <QStyle>
#include <QPixmap>
#include <QIcon>
#include <QPolygonF>
#include <QElapsedTimer>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QThread>
#include <QStandardPaths>        // finding ffmpeg for the pole-track MP4 (69_magfield.cpp)
#include <QProcess>
#include <QTemporaryDir>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QCalendarWidget>       // the Ocean Color date box's popup — its clicked/activated IS the commit
#include <QStackedWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QStringList>
#include <QSettings>
#include <QMimeData>
#include <QImage>
#include <QColorSpace>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QContextMenuEvent>
#include <QUrl>
#include <QDesktopServices>
#include <QTextBrowser>

#include <QVTKOpenGLNativeWidget.h>

#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRenderer.h>
#include <vtkActor.h>
#include <vtkLODActor.h>
#include <vtkProperty.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkActor2D.h>
#include <vtkPolyDataMapper2D.h>
#include <vtkProperty2D.h>
#include <vtkCoordinate.h>
#include <vtkPoints.h>
#include <vtkCellArray.h>
#include <vtkGlyph3D.h>
#include <vtkGlyph3DMapper.h>
#include <vtkIdList.h>
#include <vtkFloatArray.h>
#include <vtkUnsignedCharArray.h>
#include <vtkPointData.h>
#include <vtkCellData.h>
#include <vtkLookupTable.h>
#include <vtkScalarBarActor.h>
#include <vtkTextActor.h>
#include <vtkCubeAxesActor.h>
#include <vtkCamera.h>
#include <vtkPlane.h>              // Swipe tool: the camera-aligned cut plane (57_swipe.cpp)
#include <vtkTubeFilter.h>         // vector overlays drawn as tubes (satellite orbits; see Overlay::tubeFlt)
#include <vtkPlaneCollection.h>    // ... and the mapper's plane list, to stamp it idempotently
#include <vtkCellPicker.h>
#include <vtkPointPicker.h>
#include <vtkCellLocator.h>
#include <vtkPropPicker.h>
#include <vtkPropCollection.h>
#include <vtkCallbackCommand.h>
#include <vtkCommand.h>
#include <vtkTextProperty.h>
#include <vtkWindowToImageFilter.h>
#include <vtkPNGWriter.h>
#include <vtkJPEGWriter.h>
#include <vtkPDFExporter.h>                 // the X,Y plot's vector exports (xyExportFigure)
#include <vtkPDFContextDevice2D.h>
#include <vtk_libharu.h>
#include <vtk_zlib.h>
#include <QLibrary>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QPointer>
#include <vtkContextActor.h>
#include <vtkRendererCollection.h>
#include <vtkSVGExporter.h>
#include <vtkSVGContextDevice2D.h>
#include <vtkXMLDataElement.h>
#include <vtkGL2PSExporter.h>
#include <vtkNamedColors.h>
#include <vtkSmartPointer.h>
#include <vtkWeakPointer.h>
#include <vtkNew.h>

// --- VTK's own file formats (87_vtkio.cpp) -----------------------------------
// The generic readers sniff the concrete dataset type themselves, so ONE reader covers the whole
// XML family and one the whole legacy family — no per-extension reader table to keep in sync.
#include <vtkDataObject.h>
#include <vtkDataSet.h>
#include <vtkImageData.h>
#include <vtkRectilinearGrid.h>
#include <vtkRectilinearGridGeometryFilter.h>   // 88_volume.cpp: a volume's slice planes
#include <vtkCutter.h>               // 88_volume.cpp: cut-mode slices (a .vts/.vtu volume)
#include <vtkGradientFilter.h>       // 88_volume.cpp: a cut slice's relief normals
#include <vtkCellTypes.h>            // 87_vtkio.cpp: is a cell 3-D (a solid mesh = a volume)
#include <vtkCellDataToPointData.h>  // 87_vtkio.cpp: a volume carrying its values per cell
#include <vtkContourFilter.h>        // gmtvtk_add_isosurface_h
#include <vtkStructuredGrid.h>
#include <vtkUnstructuredGrid.h>
#include <vtkMultiBlockDataSet.h>
#include <vtkCompositeDataSet.h>
#include <vtkCompositeDataIterator.h>
#include <vtkDataArray.h>
#include <vtkDoubleArray.h>
#include <vtkXMLGenericDataObjectReader.h>
#include <vtkGenericDataObjectReader.h>
#include <vtkXMLMultiBlockDataReader.h>
#include <vtkHDFReader.h>
// The 3-D mesh-exchange formats 87_vtkio.cpp also claims (.ply/.obj/.stl/.off/.byu/.gltf/.glb).
// vtkPLYReader alone lives in VTK's IOPLY module; the rest are IOGeometry -- both added to the
// find_package COMPONENTS in deps/CMakeLists.txt.
#include <vtkPLYReader.h>
#include <vtkOBJReader.h>
#include <vtkSTLReader.h>
#include <vtkArrowSource.h>
#include <vtkAxesActor.h>
#include <vtkOrientationMarkerWidget.h>
#include <vtkCameraOrientationWidget.h>
#include <vtkCameraOrientationRepresentation.h>
#include <vtkOFFReader.h>
#include <vtkBYUReader.h>
#include <vtkGLTFReader.h>
#include <vtkGLTFTexture.h>
#include <atomic>
#include <mutex>
#include <vtkAssemblyPath.h>
#include <vtkOpenGLIndexBufferObject.h>
#include <vtkOpenGLPointGaussianMapper.h>         // .splat (87_vtkio.cpp)
#include <vtkOpenGLPointGaussianMapperHelper.h>
#include <vtksys/SystemTools.hxx>
#include <vtkXMLImageDataWriter.h>
#include <vtkXMLPolyDataWriter.h>
#include <vtkXMLStructuredGridWriter.h>
#include <vtkDataSetWriter.h>
#include <vtkPolyDataWriter.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkClipDataSet.h>        // 88_volume.cpp: cube mode on a non-lattice volume
#include <vtkSmartVolumeMapper.h>  // 88_volume.cpp: the true volume view
#include <vtkGPUVolumeRayCastMapper.h>
#include <vtkUniforms.h>
#include <vtkVolume.h>
#include <vtkVolumeCollection.h>
#include <vtkVolumeProperty.h>
#include <vtkPiecewiseFunction.h>
#include <vtkBoundingBox.h>
#include <vtkCellArrayIterator.h>
#include <vtkTriangleFilter.h>

// --- gizmo (Fledermaus-style scale/tilt/azimuth handle) ----------------------
#include <vtkConeSource.h>
#include <vtkCylinderSource.h>
#include <vtkSphereSource.h>
#include <vtkCubeSource.h>
#include <vtkPlaneSource.h>       // the flat unlit NaN-hole backdrop (nanPlaneUpdate)
#include <vtkLineSource.h>
#include <vtkBillboardTextActor3D.h>
#include <vtkFollower.h>          // camera-facing 3-D text: the inset axes' z annotations
#include <vtkVectorText.h>        // ...the SAME glyph source vtkAxisActor uses for its own labels
#include <vtkTextActor3D.h>
#include <vtkTransform.h>
#include <vtkTransformPolyDataFilter.h>
// Globe (geographic orthographic) view mode: lon/lat/z -> a real sphere, seen through the parallel
// camera. vtkGeneralTransform is the only VTK transform that can concatenate a NON-LINEAR one, and
// vtkSphericalTransform is the (r,phi,theta) -> (x,y,z) half. See sceneGlobeTransform (10_geometry).
#include <vtkGeneralTransform.h>
#include <vtkSphericalTransform.h>
// …and the CUBE body of that same mode (PROJ's +proj=qsc). vtkWarpTransform is VTK's base for a
// non-linear transform written in C++ — it supplies the point/normal/vector plumbing every
// vtkTransformPolyDataFilter needs, leaving only the forward/inverse point maps to fill in.
#include <vtkWarpTransform.h>
#include <vtkLight.h>
#include <vtkMath.h>
// vtkSMPTools pulls in TBB's profiling.h, whose `void emit()` method collides with Qt's `emit`
// keyword macro (-> `void ()` -> syntax error). Undef around the include, then restore Qt's macro.
#pragma push_macro("emit")
#undef emit
#include <vtkSMPTools.h>            // parallel-for (TBB backend) for the hillshade / PBR bakes
#include <vtkShaderProperty.h>      // the flat-2-D index quad's palette lookup (gridPicture block, 70_window.cpp)
#pragma pop_macro("emit")
#include <vtkMatrix4x4.h>
#include <vtkPolyDataAlgorithm.h>
#include <vtkAlgorithmOutput.h>
#include <vtkPolyDataNormals.h>
#include <vtkTriangleFilter.h>
#include <vtkContourTriangulator.h>
#include "third_party/earcut/earcut.hpp"   // mapbox earcut (ISC): polygon-with-holes triangulation (overlayBuildFill)
#include "cube/mb_cube.h"                   // CUBE's IHO limits: the CUBE options' TVU/THU prefill (70_window.cpp)
#ifdef GMTVTK_MBEDIT                        // EXPERIMENTAL swath editor, switched in CMakeLists.txt (IGMT_WITH_MBEDIT)
#include "mbedit/mbedit_window.h"
#endif
#ifdef GMTVTK_MBVELOCITY                    // EXPERIMENTAL sound velocity tool (IGMT_WITH_MBVELOCITYTOOL)
#include "mbvelocitytool/mbvelocity_window.h"
#endif
#ifdef GMTVTK_MBNAVEDIT                     // EXPERIMENTAL navigation editor (IGMT_WITH_MBNAVEDIT)
#include "mbnavedit/mbnavedit_window.h"
#endif
#ifdef GMTVTK_MBEDITVIZ                     // EXPERIMENTAL mbeditviz (IGMT_WITH_MBEDITVIZ)
#include "mbeditviz/mbeditviz_window.h"
#include "mbeditviz/mb3dsoundings_cloud.h"
#include "mbeditviz/mb3dsoundings_window.h"
#endif
#ifdef GMTVTK_MBGRDVIZ                      // EXPERIMENTAL mbgrdviz (IGMT_WITH_MBGRDVIZ)
#include "mbgrdviz/mbgrdviz_window.h"
#endif
#ifdef GMTVTK_MBNAVADJUST                   // EXPERIMENTAL mbnavadjust (IGMT_WITH_MBNAVADJUST)
#include "mbnavadjust/mbnavadjust_window.h"
// Geophysics > MB-System > MBnavadjust (70_window.cpp): opens the tool once its Julia side answers
// (defined with its host in 90_c_api.cpp)
struct Scene;
static void mbnavadjustMenuOpen(QWidget *win, Scene *s);
#endif
#ifdef GMTVTK_PCE                           // EXPERIMENTAL pointCloudEditor (IGMT_WITH_PCE)
#include "pointcloudeditor/pce_window.h"
#endif
#ifdef GMTVTK_WCDVIEWER                     // EXPERIMENTAL water column viewer (IGMT_WITH_WCDVIEWER)
#include "wcdviewer/wcd_window.h"
#endif
#include <vtkAppendPolyData.h>
#include <vtkColorTransferFunction.h>
#include <vtkDiscretizableColorTransferFunction.h>
#include <vtkScalarsToColors.h>
#include <vtkImageData.h>
#include <vtkAssembly.h>
#include <vtkProp3D.h>
#include <vtkTexture.h>
#include <vtkImageReader2.h>
#include <vtkImageReader2Factory.h>
#include <vtkImageFlip.h>
#include <vtkRenderWindow.h>
#include <vtkInteractorStyleTrackballCamera.h>

// --- 2-D charts (the X,Y plot tool, 65_xyplot.cpp) ---------------------------
#include <vtkContextView.h>
#include <vtkContextScene.h>
#include <vtkChart.h>
#include <vtkChartXY.h>
#include <vtkChartLegend.h>
#include <vtkPlot.h>
#include <vtkPlotPoints.h>
#include <vtkPlotLine.h>
#include <vtkPoints2D.h>
#include <vtkPlotBar.h>
#include <vtkContext2D.h>
#include <vtkTransform2D.h>
#include <vtkMatrix3x3.h>
#include <vtkAxis.h>
#include <vtkTable.h>
#include <vtkPen.h>
#include <vtkBrush.h>
#include <vtkStringArray.h>
#include <vtkTooltipItem.h>
#include <vtkContextMouseEvent.h>
#include <vtkObjectFactory.h>
#include <vtkOpenGLTexture.h>        // GreyTexture (10_geometry.cpp): 1-byte pictures as 1-channel GPU textures
#include <vtkOpenGLRenderWindow.h>
#include <vtkTextureObject.h>

// --- F3D-style shading (Tier 1: light rig + post passes, no assets) ----------
#include <vtkLightKit.h>
#include <vtkRenderStepsPass.h>
#include <vtkProbeFilter.h>
#include <vtkSSAOPass.h>
#include <vtkToneMappingPass.h>
#include <vtkOpenGLFXAAPass.h>
#include <vtkRenderPass.h>
// Cast-shadow pass chain (sun self-shadowing on terrain).
#include <vtkShadowMapPass.h>
#include <vtkShadowMapBakerPass.h>
#include <vtkSequencePass.h>
#include <vtkCameraPass.h>
#include <vtkLightsPass.h>
#include <vtkOpaquePass.h>
#include <vtkTranslucentPass.h>
#include <vtkVolumetricPass.h>
#include <vtkOverlayPass.h>
#include <vtkRenderPassCollection.h>
#include <vtkLightCollection.h>
#include <vtkVersion.h>
#include <vtkBillboardTextActor3D.h>
#include <vtkTextProperty.h>
#include <vtkTextRenderer.h>          // pixel extent of a string in the billboards' own text engine
#include <vtkDoubleArray.h>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <vector>
#include <array>
#include <set>
#include <unordered_set>


// Earth metrics for geographic grids. Lives HERE, above every fragment, because the VERTICAL
// NORMALISER (sceneZRefFor, 10_geometry.cpp) is derived from the HORIZONTAL scale -- degrees of
// latitude per metre for geographic data -- and so needs this constant before 90_c_api.cpp, which
// used to own it, is reached.
static const double kMetersPerDegLat = 111111.0;
