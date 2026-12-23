// ============================================================================
//  mbgrdviz_window.h -- the ONE entry point of the survey planning and display tool (MB-System's own
//  mbgrdviz-qt) for the rest of the viewer.
//
//  deps/src/mbgrdviz/ holds MB-System's src/mbgrdviz-qt (mbgrdviz_qt_*) and the program logic it
//  builds from (src/mbgrdviz: mbgrdviz_core.*, mbgrdviz_state.h); its maps are libmbview's
//  (deps/src/mbview/, shared with mbeditviz), drawn with the legacy OpenGL backend. igmt.patch lists
//  the changes made to them. MBIO and MBaux are the libraries the swath editor loads at run time.
//  The tools its Action menus launch are the viewer's own (mbRunNavEditor), never other programs.
// ============================================================================

#ifndef MBGRDVIZ_WINDOW_H_
#define MBGRDVIZ_WINDOW_H_

#include <QString>
#include <QStringList>

#include <functional>
#include <string>
#include <vector>

#include "../mbedit/mbedit_window.h"

class QWidget;

struct MbGrdVizHost {
	MbEditHost base;
	// a viewer window (mbnavadjust's doors, which take these from here)
	bool (*alive)(void *win) = nullptr;
	QWidget *(*window)(void *win) = nullptr;
	void (*render)(void *win) = nullptr;
	// arm the window's "point at a line" pick: each click on a line answers with the navigation track's
	// name (Overlay::mbNav, "" = not a track); a null `cb` disarms
	bool (*pickNav)(void *win, std::function<void(const std::string &)> cb) = nullptr;
	// the viewer's navigation editors, on swath files
	bool (*openMbedit)(QWidget *parent, const QString &file, int format) = nullptr;
	bool (*openMbeditviz)(QWidget *parent, const QString &file, int format, bool replace) = nullptr;
	bool (*openMbvelocity)(QWidget *parent, const QString &file, int format) = nullptr;
	// on ALL the files at once (mbnavedit -I ... -I ...); null when it is not built in
	bool (*openMbnavedit)(QWidget *parent, const QStringList &files, const std::vector<int> &formats) = nullptr;
};

// Open the tool, or raise it if it is open (one per process, as the program). With a grid `file`
// it is opened as `mbgrdviz -I file` opens one: a map of its own.
bool mbgrdvizOpenWindow(QWidget *parent, const MbGrdVizHost &host, const QString &file = QString());

// [open, maps open]: the C API's and the tests' view of it
int mbgrdvizState(int *out, int n);
bool mbgrdvizClose();                                    // Quit, as its File > Quit

// the editor `which` (0 MBedit, 1 MBeditviz, 2 MBnavedit, 3 MBvelocitytool) on these swath files, each
// with its MBIO format: what mbgrdviz-qt's Action menu and every track's "MB-System" menu run
void mbRunNavEditor(const MbGrdVizHost &host, QWidget *parent, int which, const QStringList &files,
                    const std::vector<int> &formats);

#endif // MBGRDVIZ_WINDOW_H_
