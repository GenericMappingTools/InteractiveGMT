// ============================================================================
//  mbnavedit_window.cpp -- MB-System's mbnavedit-qt in the viewer (see mbnavedit_window.h). What
//  mbnavedit-qt.cc's main does there, plus what the viewer adds: MBIO loaded at run time, the window
//  parked in Scene Objects like every MB-System tool, and a process that does not end with it.
// ============================================================================

#include "mbnavedit_window.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QMessageBox>
#include <QPointer>
#include <QTimer>

#include "mbne_window.h"

extern "C" int mbevq_mbio_check(char *msg, int msglen);
extern "C" int mbevq_mbnavedit_check(char *msg, int msglen);

namespace {
MbParking *g_park = nullptr;

// the program's window (mbne_window.cc's closeEvent, with the close it defers until the file is finished
// being a Quit again, not a title-bar X the parking filter would take). A close it accepts is the end of
// it: deleted on the next turn of the loop -- the viewer's pump runs timers, never posted deferred deletes.
struct NavEditWindow : mbne::NavEditWindow {
	void closeEvent(QCloseEvent *event) override {
		if (editor()->prepareToClose([] { mbParkQuit(g_park); })) {
			event->accept();
			QTimer::singleShot(0, [w = QPointer<NavEditWindow>(this)] { delete w.data(); });
		}
		else
			event->ignore();
	}
};
QPointer<NavEditWindow> g_win;
}

bool mbnaveditOpenWindow(QWidget *parent, const MbEditHost &host, const QStringList &files,
                         const std::vector<int> &formats, int browse, int runMbprocess) {
	if (!mbeditLoadMbio(parent, host))
		return false;
	char msg[512] = "";
	if (!mbevq_mbio_check(msg, int(sizeof(msg))) || !mbevq_mbnavedit_check(msg, int(sizeof(msg)))) {
		QMessageBox::warning(parent, "MBnavedit", QString::fromUtf8(msg));
		return false;
	}
	const bool fresh = !g_win;
	if (fresh) {
		auto *w = new NavEditWindow;
		g_win = w;
		// the editor's own Quit (and its GUI-mode end) closes for good; File > Quit is the window's close
		QObject::connect(w->editor(), &mbne::NavEditWidget::closeRequested, w, [] { mbParkQuit(g_park); });
		QObject::disconnect(w->editor(), &mbne::NavEditWidget::closeRequested, w, &QWidget::close);
		for (QAction *a : w->findChildren<QAction *>())
			if (a->menuRole() == QAction::QuitRole) {   // File > Quit ends the tool; the title bar's X parks it
				QObject::disconnect(a, &QAction::triggered, w, nullptr);
				QObject::connect(a, &QAction::triggered, w, [] { mbParkQuit(g_park); });
			}
		g_park = mbParkable(w, host, "MBnavedit");
		if (host.windowOpened)
			host.windowOpened();                  // a top-level the Julia pump must keep alive
		QObject::connect(w, &QObject::destroyed, [closed = host.windowClosed] {
			g_park = nullptr;
			g_win = nullptr;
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
	mbne::NavEditWidget *e = g_win->editor();
	if (browse >= 0)
		e->setBrowse(browse != 0);
	if (runMbprocess >= 0)
		e->setRunMbprocess(runMbprocess != 0);
	for (int i = 0; i < files.size(); ++i)
		e->addInput(files[i].toStdString(), i < int(formats.size()) ? formats[size_t(i)] : 0);
	if (!files.isEmpty() && !e->session().isOpen() && !e->busy())
		QTimer::singleShot(0, e, [e] { e->loadFirstFile(); });
	return true;
}

int mbnaveditState(int *out, int n) {
	mbne::NavEditWidget *e = g_win ? g_win->editor() : nullptr;
	const int st[4] = {g_win ? 1 : 0, e && e->session().isOpen() ? 1 : 0, e ? e->session().nbuff() : 0,
	                   e && e->busy() ? 1 : 0};
	for (int i = 0; i < n && i < 4; ++i)
		out[i] = st[i];
	return g_win ? 1 : 0;
}

bool mbnaveditClose() {
	if (!g_win)
		return false;
	mbParkQuit(g_park);
	return true;
}
