// ============================================================================
//  mbvelocity_window.cpp -- the window of the water sound velocity profile editor around
//  MB-System's own Qt tool (mbvelocitytool-qt), and its door for the rest of the viewer.
//
//  mbvt_core / mbvt_plots / mbvt_widget are MB-System's src/mbvelocitytool-qt with the changes in
//  igmt.patch (it says how to update them). This file does what mbvt_window.cc and
//  mbvelocitytool-qt.cc do there, plus what the viewer adds:
//    - MBIO is the swath editor's (mbeditLoadMbio): found, or asked for, once for all the tools.
//    - Parking in Scene Objects, the busy notice, the file dialogs' folder (MbEditHost).
//    - Profiles handed over and read back in memory, and the Levitus profile from GMT's mblevitus.
//    - Jobs run in the window's own thread (VelocityWidget::setJobRunner says why).
// ============================================================================

#include "mbvelocity_window.h"
#include "mbvt_mbio.h"
#include "mbvt_widget.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPixmap>
#include <QProgressBar>
#include <QStatusBar>
#include <QToolBar>

#include <algorithm>
#include <string>
#include <vector>

namespace {

struct ToolWindow : QMainWindow {
	MbEditHost host;
	mbvt::VelocityWidget *editor = nullptr;
	MbParking *parking = nullptr;
	bool discard = false;                // closed by the host's C API: ask nothing
	bool swathOk = false;                // how the last openSwath ended

protected:
	void closeEvent(QCloseEvent *e) override {
		if (discard || editor->prepareToClose())
			e->accept();
		else
			e->ignore();
	}
};
ToolWindow *g_win = nullptr;
MbLevitusFn g_levitus = nullptr;

bool levitusFromHost(double lon, double lat, mbvt::Profile &p, std::string &error) {
	if (!g_levitus) {
		error = "No Levitus profile: GMT's mblevitus is not available";
		return false;
	}
	const int cap = 256;                 // mblevitus gives at most 46 depths
	char msg[512] = "";
	p.depth.resize(cap);
	p.velocity.resize(cap);
	const int n = std::min(g_levitus(lon, lat, p.depth.data(), p.velocity.data(), cap, msg, int(sizeof(msg))), cap);
	if (n <= 0) {
		error = std::string("No Levitus profile: ") + (msg[0] ? msg : "mblevitus gave none at this position");
		return false;
	}
	p.depth.resize(n);
	p.velocity.resize(n);
	return true;
}

ToolWindow *buildWindow(const MbEditHost &host) {
	const int begin[7] = {1962, 2, 21, 10, 30, 0, 0}, end[7] = {2062, 2, 21, 10, 30, 0, 0};
	auto *w = new ToolWindow;
	w->host = host;
	w->setAttribute(Qt::WA_DeleteOnClose);
	if (!host.icon.isNull())
		w->setWindowIcon(host.icon);

	auto *ed = w->editor = new mbvt::VelocityWidget(0, 0, MBP_ANGLES_OK, begin, end, false);
	w->setCentralWidget(ed);
	mbvt::set_levitus_source(levitusFromHost);
	ed->setJobRunner([w](const QString &message, const std::function<void()> &work) {
		if (w->host.busyText)
			w->host.busyText(message.toUtf8().constData());
		work();
		if (w->host.busyOff)
			w->host.busyOff();
	});
	ed->setFolder([w]() { return w->host.startDir ? w->host.startDir() : QString(); },
	              [w](const QString &path) {
		              if (w->host.rememberDir)
			              w->host.rememberDir(path);
	              });
	QObject::connect(ed, &mbvt::VelocityWidget::swathOpened, w, [w]() { w->swathOk = true; });

	for (QMenu *menu : ed->menus())
		w->menuBar()->addMenu(menu);
	QMenu *file = ed->menus().front();
	file->addSeparator();
	file->addAction("&Quit", w, [w]() { mbParkQuit(w->parking); })->setShortcut(QKeySequence::Quit);
	QToolBar *tools = w->addToolBar("Main");
	tools->setMovable(false);
	tools->setToolButtonStyle(Qt::ToolButtonTextOnly);
	ed->addToolActions(tools);
	w->statusBar()->addWidget(ed->pointerLabel(), 1);
	w->statusBar()->addPermanentWidget(ed->resultLabel());
	w->statusBar()->addPermanentWidget(ed->progressBar());

	w->setWindowTitle(ed->title());
	QObject::connect(ed, &mbvt::VelocityWidget::titleChanged, w, &QWidget::setWindowTitle);
	QObject::connect(ed, &mbvt::VelocityWidget::unsavedChanged, w, &QWidget::setWindowModified);
	QObject::connect(ed, &mbvt::VelocityWidget::statusMessage, w->statusBar(), &QStatusBar::showMessage);
	w->resize(mbvt::VelocityWidget::initialSize());
	w->parking = mbParkable(w, host, "mbvelocitytool");
	return w;
}

} // namespace

bool mbvelocityOpenWindow(QWidget *parent, const MbEditHost &host, const QString &swathFile, int format, const QString &editSvp,
                          const QString &displaySvp) {
	if (!g_win) {
		if (!mbeditLoadMbio(parent, host))
			return false;
		char msg[2048] = "";
		if (!mbvt_mbio_open(msg, int(sizeof(msg)))) {
			QMessageBox::warning(parent, "MBvelocitytool", QString::fromUtf8(msg));
			return false;
		}
		ToolWindow *w = g_win = buildWindow(host);
		if (host.windowOpened)
			host.windowOpened();
		QObject::connect(w, &QObject::destroyed, [closed = host.windowClosed]() {
			g_win = nullptr;
			if (closed)
				closed();
		});
		w->show();
		mbPlaceRight(w, parent);
	}
	ToolWindow *w = g_win;
	mbParkRebind(w->parking, host.parkScene);
	mbParkShow(w->parking);              // a parked one comes back off its handle

	// the swath file, then the editable SVP, then the display SVP, as mbvelocitytool loads them
	bool ok = true;
	if (!swathFile.isEmpty()) {
		w->swathOk = false;
		w->editor->openSwath(QDir::fromNativeSeparators(swathFile), format);
		ok = w->swathOk;
	}
	if (!editSvp.isEmpty())
		ok = w->editor->openEditProfile(QDir::fromNativeSeparators(editSvp)) && ok;
	if (!displaySvp.isEmpty())
		ok = w->editor->openDisplayProfile(QDir::fromNativeSeparators(displaySvp)) && ok;
	return ok;
}

void mbvelocitySetLevitus(MbLevitusFn fn) {
	g_levitus = fn;
}

bool mbvelocitySetSvp(bool edit, const QString &name, const double *depth, const double *velocity, int n) {
	if (!g_win || !depth || !velocity || n < 1)
		return false;
	mbvt::Profile p;
	p.name = name.toStdString();
	p.depth.assign(depth, depth + n);
	p.velocity.assign(velocity, velocity + n);
	return edit ? g_win->editor->setEditProfile(std::move(p)) : g_win->editor->addDisplayProfile(std::move(p));
}

int mbvelocityGetSvp(double *depth, double *velocity, int cap) {
	if (!g_win || !g_win->editor->hasEditProfile())
		return 0;
	const mbvt::Profile &p = g_win->editor->editProfile();
	const int k = std::min(p.size(), cap);
	if (depth && velocity)
		for (int i = 0; i < k; i++) {
			depth[i] = p.depth[i];
			velocity[i] = p.velocity[i];
		}
	return p.size();
}

int mbvelocityState(int *out, int n) {
	int v[12] = {};
	if (g_win) {
		mbvt::VelocityWidget *ed = g_win->editor;
		const mbvt::Residuals &r = ed->residuals();
		const QRectF box = ed->velocityPlot()->axes().area;
		v[0] = 1;
		v[1] = ed->hasEditProfile() ? 1 : 0;
		v[2] = v[1] ? ed->editProfile().size() : 0;
		v[3] = int(ed->displayProfiles().size());
		v[4] = ed->pingCount();
		v[5] = int(std::count_if(r.count.begin(), r.count.end(), [](int c) { return c > 0; }));
		v[6] = ed->velocityPlot()->width();
		v[7] = ed->velocityPlot()->height();
		v[8] = int(box.left());
		v[9] = int(box.right());
		v[10] = int(box.top());
		v[11] = int(box.bottom());
	}
	const int k = std::min(n, 12);
	std::copy(v, v + k, out);
	return k;
}

bool mbvelocityMouse(int button, int x0, int y0, int x1, int y1) {
	if (!g_win)
		return false;
	mbvt::VelocityPlot *plot = g_win->editor->velocityPlot();
	// the right button opens a menu, which would wait for the user: do what its Delete Node does
	if (button == 3)
		return plot->deleteNode(plot->nodeAt(QPointF(x0, y0)));
	auto send = [plot](QEvent::Type type, Qt::MouseButton b, Qt::MouseButtons held, int x, int y) {
		const QPointF pos(x, y);
		QMouseEvent ev(type, pos, plot->mapToGlobal(pos), b, held, Qt::NoModifier);
		QApplication::sendEvent(plot, &ev);
	};
	const Qt::MouseButton b = button == 1 ? Qt::LeftButton : Qt::MiddleButton;
	send(QEvent::MouseButtonPress, b, b, x0, y0);
	if (button == 1)
		send(QEvent::MouseMove, Qt::NoButton, b, x1, y1);
	send(QEvent::MouseButtonRelease, b, Qt::NoButton, button == 1 ? x1 : x0, button == 1 ? y1 : y0);
	return true;
}

bool mbvelocityReprocess() {
	if (!g_win)
		return false;
	g_win->editor->reprocess();
	return !g_win->editor->residualsOutOfDate();
}

bool mbvelocitySaveSwathSvp() {
	return g_win && g_win->editor->saveSwathSvp();
}

bool mbvelocitySaveResiduals() {
	return g_win && g_win->editor->saveResidualsAsOffsets();
}

bool mbvelocitySavePng(const QString &path) {
	return g_win && g_win->grab().save(path, "PNG");
}

bool mbvelocityClose() {
	if (!g_win)
		return false;
	g_win->discard = true;
	mbParkQuit(g_win->parking);
	return true;
}
