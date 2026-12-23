// ============================================================================
//  mbedit_window.cpp -- the window of the swath bathymetry editor around MB-System's own Qt tool
//  (mbedit-qt), its door for the rest of the viewer, and what every MB-System tool window shares:
//  finding the MBIO library, first placement and parking.
//
//  mbe_core / mbe_canvas / mbe_panels / mbe_editor are MB-System's src/mbedit-qt with the changes in
//  igmt.patch (it says how to update them). This file does what mbe_window.cc and mbedit-qt.cc do
//  there, plus what the viewer adds:
//    - MBIO is loaded at run time: found, or asked for, once for all the tools.
//    - Parking in Scene Objects, the busy notice, the file dialogs' folder (MbEditHost).
//    - mbclean, mbhistory and mbprocess run as GMT modules, grids are read by GMT, and mbeditviz and
//      the water column viewer are the viewer's own.
//    - Jobs run in the window's own thread (EditorWidget::setJobRunner says why).
// ============================================================================

#include "mbedit_window.h"
#include "mbe_mbio.h"
#include "mbe_editor.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QStatusBar>
#include <QTimer>

#ifdef _WIN32
#	ifndef WIN32_LEAN_AND_MEAN
#		define WIN32_LEAN_AND_MEAN
#	endif
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <windows.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <set>
#include <string>

namespace {

const char *const kMbioSettingKey = "mbedit/mbio_path";

// ---- finding the MBIO library --------------------------------------------------------------
QString meDefaultMbioName() {
#if defined(_WIN32)
	return "mbio.dll";
#elif defined(__APPLE__)
	return "libmbio.dylib";
#else
	return "libmbio.so";
#endif
}

QString g_meMbioHint;   // the MBIO GMT itself loaded with its MB-System supplement (mbeditSetMbioHint)

// INTERACTIVEGMT_MBIO, then the path remembered in iGMT.ini, then the MBIO GMT loaded with the
// MB-System supplement it is configured with (GMT_CUSTOM_LIBS). No library is looked up by a
// name of our own: GMT is what finds MB-System. When none works, ask where it is (and remember).
bool meLoadMbio(QWidget *parent, const MbEditHost &host) {
	if (mbedit_mbio_loaded())
		return true;
	char msg[2048] = "";
	QStringList tried;
	QStringList candidates;
	// The PROCESS environment, not the C runtime's copy: a variable set from Julia (ENV[...] = ...)
	// after start-up reaches only the former on Windows.
#ifdef _WIN32
	wchar_t wenv[2048];
	const DWORD nenv = GetEnvironmentVariableW(L"INTERACTIVEGMT_MBIO", wenv, 2048);
	if (nenv > 0 && nenv < 2048)
		candidates << QString::fromWCharArray(wenv, int(nenv));
#else
	const char *env = std::getenv("INTERACTIVEGMT_MBIO");
	if (env && env[0])
		candidates << QString::fromLocal8Bit(env);
#endif
	const QString saved = host.setting ? host.setting(kMbioSettingKey) : QString();
	if (!saved.isEmpty())
		candidates << saved;
	if (!g_meMbioHint.isEmpty())
		candidates << g_meMbioHint;
	for (const QString &c : candidates) {
		if (mbedit_mbio_open(c.toUtf8().constData(), msg, int(sizeof(msg))))
			return true;
		tried << QString::fromUtf8(msg);
	}
	for (;;) {
		const auto ans = QMessageBox::question(parent, "MBedit",
			"The swath editor reads swath files with MB-System's MBIO library (5.8.x), "
			"which was not found:\n\n" + tried.join("\n") +
			"\n\nLocate the library (" + meDefaultMbioName() + ") now?",
			QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
		if (ans != QMessageBox::Yes)
			return false;
		const QString fn = QFileDialog::getOpenFileName(parent, "MB-System MBIO library", QString(),
#if defined(_WIN32)
		                                                "MBIO library (mbio*.dll);;All Files (*)");
#else
		                                                "MBIO library (libmbio*);;All Files (*)");
#endif
		if (fn.isEmpty())
			return false;
		const QString path = QDir::toNativeSeparators(fn);
		if (mbedit_mbio_open(path.toUtf8().constData(), msg, int(sizeof(msg)))) {
			if (host.setSetting)
				host.setSetting(kMbioSettingKey, path);
			return true;
		}
		tried = QStringList{QString::fromUtf8(msg)};
	}
}

// ---- the window ----------------------------------------------------------------------------
struct EditWindow : QMainWindow {
	MbEditHost host;
	mbe::EditorWidget *editor = nullptr;
	MbParking *parking = nullptr;

	// Quit once this event is over: a close asked for from inside a close event is ignored by Qt
	void quitLater() {
		QTimer::singleShot(0, this, [this]() { mbParkQuit(parking); });
	}

protected:
	void closeEvent(QCloseEvent *e) override {
		if (editor->prepareToClose([this]() { quitLater(); }))
			e->accept();
		else
			e->ignore();
	}
};
EditWindow *g_win = nullptr;

EditWindow *buildWindow(const MbEditHost &host) {
	auto *w = new EditWindow;
	w->host = host;
	w->setAttribute(Qt::WA_DeleteOnClose);
	if (!host.icon.isNull())
		w->setWindowIcon(host.icon);

	auto *ed = w->editor = new mbe::EditorWidget;
	w->setCentralWidget(ed);
	ed->setDisplayName("MBedit");
	ed->setJobRunner([w](const QString &message, const std::function<void()> &work) {
		if (w->host.busyText)
			w->host.busyText(message.toUtf8().constData());
		work();
		if (w->host.busyOff)
			w->host.busyOff();
	});
	ed->setModuleRunner([w](const QString &module, const QStringList &args, QString &output) {
		if (!w->host.runModule) {
			output = module + " is not available.";
			return false;
		}
		if (w->host.busyText)
			w->host.busyText(QString("Running %1...").arg(module).toUtf8().constData());
		const bool ok = w->host.runModule(module, args, output);
		if (w->host.busyOff)
			w->host.busyOff();
		return ok;
	});
	ed->setFolder([w]() { return w->host.startDir ? w->host.startDir() : QString(); },
	              [w](const QString &path) {
		              if (w->host.rememberDir)
			              w->host.rememberDir(path);
	              });
	if (host.openTool)
		ed->setToolOpener([w](const QString &tool, const QString &path, int format, long ping) {
			return w->host.openTool(w, w->host.parkScene, tool, path, format, ping);
		});
	mbe_set_grid_reader(host.readGrid);

	for (QMenu *menu : ed->menus())
		w->menuBar()->addMenu(menu);
	QMenu *file = ed->menus().front();
	file->addSeparator();
	QAction *quit = file->addAction("Quit", w, [w]() { mbParkQuit(w->parking); });
	quit->setShortcut(QKeySequence::Quit);
	quit->setMenuRole(QAction::QuitRole);

	w->setWindowTitle(ed->title());
	QObject::connect(ed, &mbe::EditorWidget::titleChanged, w, &QWidget::setWindowTitle);
	QObject::connect(ed, &mbe::EditorWidget::unsavedChanged, w, &QWidget::setWindowModified);
	QObject::connect(ed, &mbe::EditorWidget::statusMessage, w->statusBar(), &QStatusBar::showMessage);
	QObject::connect(ed, &mbe::EditorWidget::busyChanged, w, [w](bool busy) { w->menuBar()->setEnabled(!busy); });
	QObject::connect(ed, &mbe::EditorWidget::closeRequested, w, [w]() { w->quitLater(); });

	w->statusBar()->showMessage("Ready");
	w->resize(1400, 900);
	w->parking = mbParkable(w, host, "mbedit");
	return w;
}

} // namespace

// ---- entry point ---------------------------------------------------------------------------
bool mbeditOpenWindow(QWidget *parent, const MbEditHost &host, const QString &file, int format, int useEsf) {
	if (!g_win) {
		if (!mbeditLoadMbio(parent, host))
			return false;
		char msg[2048] = "";
		if (!mbe_mbio_open(msg, int(sizeof(msg)))) {
			QMessageBox::warning(parent, "MBedit", QString::fromUtf8(msg));
			return false;
		}
		EditWindow *w = g_win = buildWindow(host);
		if (host.windowOpened)
			host.windowOpened();
		QObject::connect(w, &QObject::destroyed, [closed = host.windowClosed]() {
			g_win = nullptr;
			if (closed)
				closed();
		});
		w->show();
		mbPlaceRight(w, parent);
		// the canvas gets its size once the window is laid out
		QApplication::processEvents();
		// no file given: offer File > Open straight away
		if (file.isEmpty())
			QTimer::singleShot(0, w, [w]() {
				for (QAction *a : w->editor->menus().front()->actions())
					if (a->text() == "Open...")
						a->trigger();
			});
	}
	EditWindow *w = g_win;
	if (host.parkScene)
		w->host.parkScene = host.parkScene;
	mbParkRebind(w->parking, host.parkScene);
	mbParkShow(w->parking);              // a parked one comes back off its handle
	if (file.isEmpty())
		return true;
	const QString path = QDir::fromNativeSeparators(file);
	const auto edits = useEsf < 0 ? mbe::SavedEdits::Ask : useEsf ? mbe::SavedEdits::Apply : mbe::SavedEdits::Ignore;
	return w->editor->openFile(path, format, edits) && w->editor->session().isOpen();
}

void mbeditSetMbioHint(const QString &path) {
	g_meMbioHint = path;
}

bool mbeditLoadMbio(QWidget *parent, const MbEditHost &host) {
	return meLoadMbio(parent, host);
}

int mbeditState(int *out, int n) {
	int v[9] = {0, 0, -1, 0, 0, 0, 0, 0, 0};
	if (g_win) {
		mbe::EditorWidget *ed = g_win->editor;
		const mbe::Session &s = ed->session();
		int nflagged = 0, nunflagged = 0;
		for (const mbe::Ping &p : s.pings())
			for (char flag : p.beamflag) {
				if (mb_beam_ok(flag))
					nunflagged++;
				else if (!mb_beam_check_flag_unusable2(flag))
					nflagged++;
			}
		const int now[9] = {1, ed->fileCount(), ed->currentFile(), s.nbuff(), s.nbuff(), s.current(), s.nplot(),
		                    nflagged, nunflagged};
		std::copy(now, now + 9, v);
	}
	const int k = std::min(n, 9);
	std::copy(v, v + k, out);
	return k;
}

bool mbeditKey(int ch) {
	if (!g_win)
		return false;
	const QString t = QString(QChar(char16_t(ch)));
	for (QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
		QKeyEvent ev(type, 0, Qt::NoModifier, t);
		QApplication::sendEvent(g_win->editor->canvas(), &ev);
	}
	return true;
}

bool mbeditClick(int x, int y) {
	if (!g_win)
		return false;
	QWidget *c = g_win->editor->canvas();
	const QPointF pos(x, y);
	for (QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
		QMouseEvent ev(type, pos, c->mapToGlobal(pos), Qt::LeftButton,
		               type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(c, &ev);
	}
	return true;
}

int mbeditReference(const QString &path) {
	if (!g_win)
		return 0;
	g_win->editor->loadReference(path);
	return g_win->editor->session().hasReference() ? 1 : 0;
}

QString mbeditMbclean(const QString &options, bool accept) {
	if (!g_win)
		return QString();
	auto *args = g_win->editor->findChild<QLineEdit *>("mbclean_options");
	auto *run = g_win->editor->findChild<QPushButton *>("mbclean_run");
	auto *take = g_win->editor->findChild<QPushButton *>("mbclean_accept");
	auto *status = g_win->editor->findChild<QLabel *>("mbclean_status");
	if (!args || !run || !take || !status)
		return QString();
	args->setText(options);
	run->click();
	const QString text = status->text();
	if (accept)
		take->click();
	return text;
}

bool mbeditSavePng(const QString &path) {
	return g_win && g_win->grab().save(path, "PNG");
}

bool mbeditClose() {
	if (!g_win)
		return false;
	mbe::EditorWidget *ed = g_win->editor;
	if (ed->session().isOpen() && ed->session().unsaved() && !ed->save())
		return false;
	mbParkQuit(g_win->parking);
	return true;
}

// ---- first placement: the ONE every MB-System tool window uses (mbedit_window.h) -------------
void mbPlaceRight(QWidget *tool, QWidget *viewer) {
	if (!tool || !viewer)
		return;
	QWidget *vw = viewer->window();
	if (!vw || vw == tool)
		return;
	const QRect v = vw->frameGeometry();
	const QRect t = tool->frameGeometry();
	int x = v.x() + v.width() - t.width();
	int y = v.y() + (v.height() - t.height()) / 2;
	QScreen *scr = vw->screen();
	if (scr) {
		const QRect a = scr->availableGeometry();
		x = std::max(a.left(), std::min(x, a.x() + a.width() - t.width()));
		y = std::max(a.top(), std::min(y, a.y() + a.height() - t.height()));
	}
	tool->move(x, y);   // a top-level's move() places its frame
}

// ---- parking: the ONE implementation every MB-System tool window uses (mbedit_window.h) ------
struct MbParking : QObject {
	QWidget *win;
	MbEditHost host;
	QString label;
	std::function<void *()> where;
	void *parkedIn = nullptr;            // the viewer window whose Scene Objects holds the handle
	bool reallyClose = false;            // Quit / the handle's Delete

	MbParking(QWidget *w, const MbEditHost &h, const QString &l, std::function<void *()> wh)
		: QObject(w), win(w), host(h), label(l), where(std::move(wh)) {
		watch(host.parkScene);
	}
	~MbParking() override { unparkNow(); }   // no handle may outlive the window it brings back

	// The tool BELONGS to the viewer window it was opened from and to the one it parks in: when that
	// window goes, the tool goes with it, as every iGMT tool window does -- never left open with no
	// window behind it, never parked as a handle nobody can reach. Queued: the quit runs after the
	// viewer window's destruction has finished, not inside it.
	void watch(void *scene) {
		QWidget *sw = (scene && host.sceneWindow) ? host.sceneWindow(scene) : nullptr;
		if (!sw || watched.count(sw))
			return;
		watched.insert(sw);
		QObject::connect(sw, &QObject::destroyed, this, [this, sw]() {
			watched.erase(sw);
			if (parkedIn && host.sceneWindow && !host.sceneWindow(parkedIn))
				parkedIn = nullptr;          // its handle went with that window
			mbParkQuit(this);
		}, Qt::QueuedConnection);
	}
	std::set<QWidget *> watched;
	void unparkNow() {
		if (parkedIn && host.unpark)
			host.unpark(parkedIn, win);      // the host checks the viewer window is still alive
		parkedIn = nullptr;
	}
	// hide and leave a handle; false when there is no viewer window to hold one
	bool park() {
		void *pref = where ? where() : nullptr;
		void *into = host.parkWhere ? host.parkWhere(pref ? pref : host.parkScene) : nullptr;
		if (!into || !host.park)
			return false;
		unparkNow();                         // re-parked elsewhere: never two handles
		// the tool's OWN dialogs (Grid Parameters, Open...) are windows of their own: hiding the tool
		// leaves them up, ghosts with nothing behind them. They go away with it.
		for (QWidget *c : win->findChildren<QWidget *>())
			if (c->isWindow() && c->isVisible())
				c->hide();
		win->hide();
		parkedIn = into;
		watch(into);
		const QByteArray l = label.toUtf8();
		host.park(into, win, l.constData(), [this]() { mbParkShow(this); }, [this]() { mbParkQuit(this); });
		return true;
	}
	bool eventFilter(QObject *o, QEvent *e) override {
		if (o == win && e->type() == QEvent::Close && !reallyClose && park()) {
			e->ignore();
			return true;                     // the tool's own close filter (its quit) never sees it
		}
		return QObject::eventFilter(o, e);
	}
};

MbParking *mbParkable(QWidget *win, const MbEditHost &host, const QString &label, std::function<void *()> where) {
	if (!win)
		return nullptr;
	auto *p = new MbParking(win, host, label, std::move(where));
	win->installEventFilter(p);
	// minimise means park: the viewer's shared handler (it hides first; with nowhere to park, back it comes)
	if (host.parkOnMinimise)
		host.parkOnMinimise(win, [p]() {
			if (!p->park())
				p->win->show();
		});
	return p;
}

void mbParkShow(MbParking *p) {
	if (!p)
		return;
	p->unparkNow();
	p->win->setWindowState(p->win->windowState() & ~Qt::WindowMinimized);
	p->win->showNormal();
	p->win->raise();
	p->win->activateWindow();
}

void mbParkRebind(MbParking *p, void *scene) {
	if (p && scene) {
		p->host.parkScene = scene;
		p->watch(scene);
	}
}

void mbParkQuit(MbParking *p) {
	if (!p)
		return;
	p->reallyClose = true;
	p->unparkNow();
	if (!p->win->close())
		p->reallyClose = false;              // the tool kept itself open: its X parks again
}
