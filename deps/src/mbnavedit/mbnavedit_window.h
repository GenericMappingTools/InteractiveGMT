// ============================================================================
//  mbnavedit_window.h -- the ONE entry point of the interactive navigation editor (MB-System's own
//  mbnavedit-qt) for the rest of the viewer.
//
//  deps/src/mbnavedit/ holds MB-System's src/mbnavedit-qt (mbne_*), unchanged; mbnavedit_window.cpp
//  is the viewer's own: what mbnavedit-qt.cc's main does, with the window parked in Scene Objects.
//  It reads swath files through the swath editor's MBIO loader (deps/src/mbedit/), its MBIO calls
//  renamed onto the forwarders of deps/src/mbview/mbevq_mbio.cpp.
// ============================================================================

#ifndef MBNAVEDIT_WINDOW_H_
#define MBNAVEDIT_WINDOW_H_

#include <QString>
#include <QStringList>

#include <vector>

#include "../mbedit/mbedit_window.h"

class QWidget;

// Open the editor, or raise it if it is already open (one per process, as the program). `files`
// (each a swath file or a datalist, `formats` their format ids, 0 = guessed from the name, -1 = a
// datalist) are mbnavedit's -F/-I pairs: they join the file list, and the first is loaded when the
// editor has none loaded. `browse` is mbnavedit's -D (nothing is written), `runMbprocess` its -X;
// -1 leaves one as it is. Returns false when the editor could not be opened.
bool mbnaveditOpenWindow(QWidget *parent, const MbEditHost &host, const QStringList &files = QStringList(),
                         const std::vector<int> &formats = std::vector<int>(), int browse = -1, int runMbprocess = -1);

// [open, file open, records in memory, busy (a read or write running)]: the C API's and the tests' view of it
int mbnaveditState(int *out, int n);
bool mbnaveditClose();                           // Quit: finish the file being edited, close

#endif // MBNAVEDIT_WINDOW_H_
