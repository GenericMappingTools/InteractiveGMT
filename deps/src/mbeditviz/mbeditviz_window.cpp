// ============================================================================
//  mbeditviz_window.cpp -- MB-System's mbeditviz-qt in the viewer (see mbeditviz_window.h). What
//  mbeditviz_qt_main.cc does there, plus what the viewer adds: MBIO loaded at run time, the window
//  parked in Scene Objects like every MB-System tool, and a process that does not end with it.
// ============================================================================

#include "mbeditviz_window.h"

#include <QApplication>
#include <QMessageBox>
#include <QPointer>
#include <QTimer>

extern "C" {   // as mbeditviz_qt_controller.cc: the engine's globals are C
#include "mb_define.h"
#include "mb_status.h"
#include "mbv_xtypes.h"
#include "mbview.h"
#include "mbeditviz.h"
}
#include "mbeditviz_qt_controller.h"
#include "mbeditviz_qt_window.h"
#include "mbvq.h"

extern "C" int mbevq_mbio_check(char *msg, int msglen);

namespace {
QPointer<MbeditvizWindow> g_win;
MbParking *g_park = nullptr;
}

bool mbeditvizOpenWindow(QWidget *parent, const MbEditVizHost &host, const QString &file, int format, int outputMode,
                         bool replace) {
	if (!mbeditLoadMbio(parent, host.base))
		return false;
	char msg[512] = "";
	if (!mbevq_mbio_check(msg, int(sizeof(msg)))) {
		QMessageBox::warning(parent, "MBeditviz", QString::fromUtf8(msg));
		return false;
	}
	if (!g_win) {
		// the legacy OpenGL drawing: the views ask for their own format, the viewer's QApplication
		// already exists (mbvq_backend_gl.cc)
		mbvq::set_backend(mbvq::Backend::LegacyGL);
		mbvq::set_axes_default(true);
		auto *w = new MbeditvizWindow;
		g_win = w;
		// Quit is the end of it (files unloaded): gone at once, deleted on the next turn of the loop --
		// the viewer's pump runs timers, never posted deferred deletes
		QObject::connect(w, &MbeditvizWindow::closed, [w] {
			g_win = nullptr;
			QTimer::singleShot(0, [w] { delete w; });
		});
		mbevq::SwathController *c = w->controller();
		mbvq::set_failure_parent(w);
		mbvq::set_soundings_dock_host([c] { return c->mapWindow(); });
		// File > Quit ends the tool; the title bar's X parks it (mbParkable)
		QObject::disconnect(c, &mbevq::SwathController::closeRequested, w, nullptr);
		g_park = mbParkable(w, host.base, "MBeditviz");
		QObject::connect(c, &mbevq::SwathController::closeRequested, w, [] { mbParkQuit(g_park); });
		if (host.base.windowOpened)
			host.base.windowOpened();             // a top-level the Julia pump must keep alive
		QObject::connect(w, &QObject::destroyed, [closed = host.base.windowClosed] {
			g_park = nullptr;
			if (closed)
				closed();
		});
		w->show();
		mbPlaceRight(w, parent);
		QApplication::processEvents();   // shown before the input is read, as do_wait_until_viewed
		c->init();
	}
	else {
		mbParkShow(g_park);
		if (host.base.parkScene)
			mbParkRebind(g_park, host.base.parkScene);
	}
	mbevq::SwathController *c = g_win->controller();
	mbev_mode_output = outputMode == 1 ? MBEV_OUTPUT_MODE_BROWSE : MBEV_OUTPUT_MODE_EDIT;
	if (replace && !c->files().isEmpty()) {
		QList<int> all;
		for (int i = 0; i < c->files().size(); ++i)
			all << i;
		c->setSelectedRows(all);
		c->removeSelected();
	}
	if (!file.isEmpty())
		c->openFile(file, format);
	return true;
}

int mbeditvizState(int *out, int n) {
	const int st[6] = {g_win ? 1 : 0, mbev_num_files, mbev_num_files_loaded, mbev_grid.status, mbev_grid.n_columns,
	                   mbev_grid.n_rows};
	for (int i = 0; i < n && i < 6; ++i)
		out[i] = st[i];
	return g_win ? 1 : 0;
}

bool mbeditvizClose() {
	if (!g_win)
		return false;
	mbParkQuit(g_park);
	return true;
}
