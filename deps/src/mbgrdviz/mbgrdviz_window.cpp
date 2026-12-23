// ============================================================================
//  mbgrdviz_window.cpp -- MB-System's mbgrdviz-qt in the viewer (see mbgrdviz_window.h). What
//  mbgrdviz_qt_main.cc does there, plus what the viewer adds: MBIO and MBaux loaded at run time, the
//  window parked in Scene Objects like every MB-System tool, the tools it launches being the viewer's
//  own, and a process that does not end with it.
// ============================================================================

#include "mbgrdviz_window.h"

#include <QApplication>
#include <QFile>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QTimer>

#include "mbgrdviz_qt_controller.h"
#include "mbgrdviz_qt_window.h"
#include "mbvq.h"

extern "C" {
#include "mb_define.h"
#include "mb_status.h"
#include "mbv_xtypes.h"
#include "mbview.h"
#include "mbgrdviz_core.h"

/* mbgrdviz_state.h is for C only */
extern int mbgrdviz_verbose;
extern bool mbgrdviz_mbview_id[MBV_MAX_WINDOWS];
}

extern "C" int mbevq_mbio_check(char *msg, int msglen);
extern "C" int mbevq_mbaux_check(char *msg, int msglen);

namespace {
QPointer<MbgrdvizWindow> g_win;
MbParking *g_park = nullptr;
MbGrdVizHost g_host;

// mbgrdviz_core.c's launch: tool, then -F<format> / -I<file> pairs (and mbeditviz's -R), as a command line
bool openTool(const QString &tool, const QStringList &args) {
	static const char *const kTools[4] = {"mbedit", "mbeditviz", "mbnavedit", "mbvelocitytool"};
	int which = -1;
	for (int i = 0; i < 4; ++i)
		if (tool == kTools[i])
			which = i;
	if (which < 0)
		return false;
	QStringList files;
	std::vector<int> formats;
	int format = 0;
	for (const QString &a : args) {
		if (a.startsWith("-F"))
			format = a.mid(2).toInt();
		else if (a.startsWith("-I")) {
			files << a.mid(2);
			formats.push_back(format);
		}
	}
	if (files.isEmpty())
		return false;
	mbRunNavEditor(g_host, g_win, which, files, formats);
	return true;
}
}

bool mbgrdvizOpenWindow(QWidget *parent, const MbGrdVizHost &host, const QString &file) {
	if (!mbeditLoadMbio(parent, host.base))
		return false;
	char msg[512] = "";
	if (!mbevq_mbio_check(msg, int(sizeof(msg))) || !mbevq_mbaux_check(msg, int(sizeof(msg)))) {
		QMessageBox::warning(parent, "MBgrdviz", QString::fromUtf8(msg));
		return false;
	}
	g_host = host;
	if (!g_win) {
		mbvq::set_backend(mbvq::Backend::LegacyGL);
		mbvq::set_axes_default(true);
		auto *w = new MbgrdvizWindow;
		g_win = w;
		mbgvq::Controller *c = w->controller();
		c->setToolOpener(openTool);
		mbvq::set_failure_parent(w);
		// Quit is the end of it (the maps closed): gone at once, deleted on the next turn of the loop --
		// the viewer's pump runs timers, never posted deferred deletes
		QObject::connect(w, &MbgrdvizWindow::closed, [w] {
			g_win = nullptr;
			QTimer::singleShot(0, [w] { delete w; });
		});
		// File > Quit ends the tool; the title bar's X parks it (mbParkable)
		QObject::disconnect(c, &mbgvq::Controller::closeRequested, w, nullptr);
		g_park = mbParkable(w, host.base, "MBgrdviz");
		QObject::connect(c, &mbgvq::Controller::closeRequested, w, [] { mbParkQuit(g_park); });
		if (host.base.windowOpened)
			host.base.windowOpened();             // a top-level the Julia pump must keep alive
		QObject::connect(w, &QObject::destroyed, [closed = host.base.windowClosed] {
			g_park = nullptr;
			if (closed)
				closed();
		});
		w->show();
		mbPlaceRight(w, parent);
		QApplication::processEvents();
		mbgrdviz_verbose = 0;
		mbvq::start(0);
		for (int i = 0; i < MBV_MAX_WINDOWS; i++)
			mbgrdviz_mbview_id[i] = false;
		do_mbgrdviz_sensitivity();
	}
	else {
		mbParkShow(g_park);
		if (host.base.parkScene)
			mbParkRebind(g_park, host.base.parkScene);
	}
	if (!file.isEmpty())
		g_win->controller()->openPrimary(file);
	return true;
}

int mbgrdvizState(int *out, int n) {
	int maps = 0;
	if (g_win)
		for (int i = 0; i < MBV_MAX_WINDOWS; i++)
			maps += mbgrdviz_mbview_id[i] ? 1 : 0;
	const int st[2] = {g_win ? 1 : 0, maps};
	for (int i = 0; i < n && i < 2; ++i)
		out[i] = st[i];
	return g_win ? 1 : 0;
}

bool mbgrdvizClose() {
	if (!g_win)
		return false;
	mbParkQuit(g_park);
	return true;
}

// do_mbgrdviz_open_mbedit / _mbeditviz / _mbnavedit / _mbvelocitytool, on these files
void mbRunNavEditor(const MbGrdVizHost &host, QWidget *parent, int which, const QStringList &files,
                    const std::vector<int> &formats) {
	if (files.isEmpty() || int(formats.size()) != files.size())
		return;
	if (which == 2 && host.openMbnavedit) {   // mbnavedit, ported: every selected file joins its file list
		host.openMbnavedit(parent, files, formats);
		return;
	}
	if (which == 2) {   // mbnavedit not built in: started as the program, as mbgrdviz does
		QStringList args;
		for (int i = 0; i < files.size(); i++)
			args << QString("-F%1").arg(formats[i]) << "-I" + files[i];
		if (!QProcess::startDetached("mbnavedit", args))
			QMessageBox::warning(parent, "MBgrdviz", "Unable to start mbnavedit (MB-System's navigation editor is not "
			                                         "part of InteractiveGMT, and was not found on the PATH).");
		return;
	}
	if (which == 3) {   // mbvelocitytool reads one swath file
		if (host.openMbvelocity)
			host.openMbvelocity(parent, files[0], formats[0]);
		return;
	}
	for (int i = 0; i < files.size(); i++) {
		if (which == 0 && host.openMbedit)
			host.openMbedit(parent, files[i], formats[i]);
		else if (which == 1 && host.openMbeditviz)
			host.openMbeditviz(parent, files[i], formats[i], i == 0);   // mbeditviz holds the selection, nothing else
	}
}
