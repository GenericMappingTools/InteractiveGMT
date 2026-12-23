// ============================================================================
//  mbnavadjust_window.h -- the ONE entry point of the navigation adjustment tool (MB-System's own
//  mbnavadjust-qt) for the rest of the viewer.
//
//  deps/src/mbnavadjust/ holds MB-System's src/mbnavadjust-qt (mbnaq_*, NavAdjustWindow.*, x11/) and
//  the GUI-free core it builds from (src/mbnavadjust: mbnavadjust_io/_autopick/_invertnav.c, and
//  mbnavadjust_prog.c, which mbnaq_prog.c compiles); its map is libmbview's (deps/src/mbview/).
//  igmt.patch lists the changes made to them. mbnavadjust_window.cpp is the viewer's own.
// ============================================================================

#ifndef MBNAVADJUST_WINDOW_H_
#define MBNAVADJUST_WINDOW_H_

#include <QString>

#include "../mbedit/mbedit_window.h"

class QWidget;

// Open the tool, or raise it if it is already open (one per process, as the program). With a
// `project` (.nvh) it is opened at once, as `mbnavadjust -I project` does. Returns false when the
// tool could not be opened.
bool mbnavadjustOpenWindow(QWidget *parent, const MbEditHost &host, const QString &project = QString());

// [open, project open, ties, inversion status, busy]: the C API's and the tests' view of it
int mbnavadjustState(int *out, int n);
bool mbnavadjustClose();                         // Quit: close the project, close

#endif // MBNAVADJUST_WINDOW_H_
