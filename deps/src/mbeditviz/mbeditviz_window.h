// ============================================================================
//  mbeditviz_window.h -- the ONE entry point of the geographic swath bathymetry editor and patch
//  test tool (MB-System's own mbeditviz-qt) for the rest of the viewer.
//
//  deps/src/mbeditviz/ holds MB-System's src/mbeditviz-qt (mbeditviz_qt_*), the engine it builds from
//  (src/mbeditviz: mbeditviz.h, mbeditviz_core.c, mbeditviz_prog.c), and in mbview/ src/mbview-qt
//  with the parts of src/mbview it builds from -- the map and the 3D soundings are mbview's, drawn
//  with its legacy OpenGL backend. igmt.patch lists the changes made to them and says how to update.
//  mbio/ holds the MB-System headers they include; MBIO itself is the library the swath editor loads
//  at run time, reached through mbevq_mbio.cpp (mbevq_names.h is force-included into every source).
//  mb3dsoundings_window / _cloud are the viewer's own: the VTK 3D soundings pane of a swath cloud.
// ============================================================================

#ifndef MBEDITVIZ_WINDOW_H_
#define MBEDITVIZ_WINDOW_H_

#include <QString>

#include "../mbedit/mbedit_window.h"

class QWidget;

struct MbEditVizHost {
	MbEditHost base;
};

// Open the tool, or raise it if it is already open (one per process, as the program: the engine's
// state is global). With a `file` (a swath file, or a datalist with format -1) it is read into the
// file list, as `mbeditviz -I file -F format`. `outputMode`: 0 edit, 1 browse. `replace`: the list is
// emptied first, as a fresh `mbeditviz -I file` holds only what it was given (mbgrdviz's "Open
// Selected Nav").
bool mbeditvizOpenWindow(QWidget *parent, const MbEditVizHost &host, const QString &file = QString(), int format = 0,
                         int outputMode = 0, bool replace = false);

// The host's C API and tests. All are no-ops without the tool.
//   state: [open, numfiles, numloaded, gridstatus, nx, ny]
int mbeditvizState(int *out, int n);
bool mbeditvizClose();                           // Quit: the edits are written, files unlocked

#endif // MBEDITVIZ_WINDOW_H_
