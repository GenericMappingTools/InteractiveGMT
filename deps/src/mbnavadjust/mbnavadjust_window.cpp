// ============================================================================
//  mbnavadjust_window.cpp -- MB-System's mbnavadjust-qt in the viewer (see mbnavadjust_window.h).
//  What mbnavadjust-qt.cc's main does there for the program with its windows, plus what the viewer
//  adds: MBIO and MBaux loaded at run time, the window parked in Scene Objects like every MB-System
//  tool, and a process that does not end with it. The program's output capture (OutputCapture) is
//  not started: it would take this process's standard output, which is the host's.
// ============================================================================

#include "mbnavadjust_window.h"

#include <QAction>
#include <QApplication>
#include <QMessageBox>
#include <QPointer>
#include <QTimer>

#include "NavAdjustWindow.h"
#include "mbnaq_controller.h"
#include "mbvq.h"

extern "C" int mbevq_mbio_check(char *msg, int msglen);
extern "C" int mbevq_mbnavadjust_check(char *msg, int msglen);

using namespace mbnaq;

namespace {
QPointer<NavAdjustWindow> g_win;
NavAdjustWindow *g_dying = nullptr;       // closed, its deletion queued
ProjectController *g_ctl = nullptr;
MbParking *g_park = nullptr;

// the window, then its controller (the program's one Session goes with it)
void finishDying() {
	if (!g_dying)
		return;
	delete g_dying;
	g_dying = nullptr;
	delete g_ctl;
	g_ctl = nullptr;
}
}

bool mbnavadjustOpenWindow(QWidget *parent, const MbEditHost &host, const QString &project) {
	if (!mbeditLoadMbio(parent, host))
		return false;
	char msg[512] = "";
	if (!mbevq_mbio_check(msg, int(sizeof(msg))) || !mbevq_mbnavadjust_check(msg, int(sizeof(msg)))) {
		QMessageBox::warning(parent, "MBnavadjust", QString::fromUtf8(msg));
		return false;
	}
	if (!g_win) {
		finishDying();   // a Quit whose deletion is still queued: done now, before the next Session
		mbvq::set_backend(mbvq::Backend::LegacyGL);
		mbvq::set_axes_default(true);
		mbvq::start(0);
		g_ctl = ProjectController::create();
		g_ctl->session().setVerbose(0);
		auto *w = new NavAdjustWindow(*g_ctl);
		g_win = w;
		mbvq::set_failure_parent(w);
		// the close it accepts (Quit, the project closed) is the end of it: the window, then its controller,
		// deleted on the next turn of the loop -- the viewer's pump runs timers, never posted deferred deletes
		QObject::connect(w, &NavAdjustWindow::windowClosed, [w] {
			g_win = nullptr;
			g_dying = w;
			QTimer::singleShot(0, [] { finishDying(); });
		});
		for (QAction *a : w->findChildren<QAction *>())
			if (a->text() == "Quit") {   // File > Quit ends the tool; the title bar's X parks it
				QObject::disconnect(a, &QAction::triggered, w, nullptr);
				QObject::connect(a, &QAction::triggered, w, [] { mbParkQuit(g_park); });
			}
		g_park = mbParkable(w, host, "MBnavadjust");
		if (host.windowOpened)
			host.windowOpened();                  // a top-level the Julia pump must keep alive
		QObject::connect(w, &QObject::destroyed, [closed = host.windowClosed] {
			g_park = nullptr;
			if (closed)
				closed();
		});
		w->show();
		mbPlaceRight(w, parent);
		QApplication::processEvents();
	}
	else {
		mbParkShow(g_park);
		if (host.parkScene)
			mbParkRebind(g_park, host.parkScene);
	}
	if (!project.isEmpty())
		g_ctl->openProject(project);
	return true;
}

int mbnavadjustState(int *out, int n) {
	int st[5] = {g_win ? 1 : 0, 0, 0, 0, 0};
	if (g_win && g_ctl) {
		const auto &sel = g_ctl->session().selection();
		st[1] = sel.projectIsOpen ? 1 : 0;
		st[2] = sel.numTies;
		st[3] = sel.inversionStatus;
		st[4] = g_ctl->busy() ? 1 : 0;
	}
	for (int i = 0; i < n && i < 5; ++i)
		out[i] = st[i];
	return g_win ? 1 : 0;
}

bool mbnavadjustClose() {
	if (!g_win)
		return false;
	mbParkQuit(g_park);
	return true;
}
