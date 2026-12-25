// landscape.cpp — Grid Tools > "Synthetic landscape": the menu, the dialogs (deps/ui/landscape*.ui) and what keeps
// a house or a forest standing on its terrain. The maths is Julia's (src/landscape/).
//
// SELF-CONTAINED: a fragment of gmtvtk.cpp included only if this file exists. Outside this folder there is the
// #include in gmtvtk.cpp and the one call of landscapeMenu in 70_window.cpp, both under __has_include. The menu
// is not shown when deps/ui/landscape.ui is missing, so the tool can also be unplugged without a build.

typedef int (*JuliaLandscapeFn)(void *scene, const char *params);     // "key=value" lines -> 1 ok / 0 failed
typedef void (*JuliaLandscapeTextFn)(char *buf, int cap);             // the text of the last run
static JuliaLandscapeFn g_juliaLandscape = nullptr;
static JuliaLandscapeTextFn g_juliaLandscapeText = nullptr;

GMTVTK_API void gmtvtk_set_landscape_callback(JuliaLandscapeFn fn, JuliaLandscapeTextFn text) {
	g_juliaLandscape = fn;
	g_juliaLandscapeText = text;
}

// Which layer is the grid `name`: an extra's tag, kAxesOwnerBase for the base relief ("" = the base), or -2.
static int landscapeGridTag(Scene *s, const std::string &name) {
	for (auto &ex : s->extras)
		if (!ex.isImage && !ex.isMesh && !name.empty() && ex.name == name) return ex.tag;
	return (surfProp(s) && (name.empty() || s->surfName == name)) ? kAxesOwnerBase : -2;
}

// A mesh standing on a terrain has the terrain's drawn vertical scale, whatever the user does to it: checked
// before every frame. The layers are named by tag, so a removed one is simply no longer found.
class LandscapeStand : public vtkCommand {
public:
	static LandscapeStand *New() { return new LandscapeStand; }
	Scene *s = nullptr;
	int terrain = -2, mesh = -2;
	void Execute(vtkObject *, unsigned long, void *) override { sync(); }
	void sync() {
		if (!sceneAlive(s) || s->globe) return;
		bool there = (terrain == kAxesOwnerBase);
		for (auto &ex : s->extras) there = there || ex.tag == terrain;
		if (!there) return;
		for (auto &ex : s->extras) {
			if (ex.tag != mesh || !ex.actor) continue;
			const double want = layerZScale(s, terrain);
			if (!(want > 0.0) || !std::isfinite(want)) return;
			ex.ve = want / sceneZRefForExtra(s, ex);
			double k[3];
			ex.actor->GetScale(k);
			if (k[0] != s->xfac || k[2] != want) ex.actor->SetScale(s->xfac, 1.0, want);
			return;
		}
	}
};

// With a `mesh`: show that mesh layer standing on the grid `terrain`, in the terrain's own axes (a body put on a
// display never re-frames it) and following its vertical scale from now on. Without one: give `terrain` the
// drawn vertical scale `scale`, in map units per metre of height (1 for a grid in metres = true scale); 0 = as it is.
GMTVTK_API int gmtvtk_landscape_stand_h(void *handle, const char *terrain, const char *mesh, double scale) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !terrain || !mesh) return 0;
	const int tag = landscapeGridTag(s, terrain);
	if (tag == -2) return 0;
	if (!mesh[0]) {
		const double ref = zfacOfOwner(s, tag);
		if (scale > 0.0 && ref > 0.0) {
			if (tag == kAxesOwnerBase) s->ve = scale / ref;
			for (auto &ex : s->extras) if (ex.tag == tag) ex.ve = scale / ref;
			applyVE(s);
			gizmoSyncVE(s);
			s->ren->ResetCameraClippingRange();
		}
		if (s->flat2d) sceneSetFlat2D(s, false);          // trees seen from straight above are blobs
		return 1;
	}
	for (auto &ex : s->extras) {
		if (!ex.isMesh || ex.name != mesh) continue;
		vtkNew<LandscapeStand> st;
		st->s = s;  st->terrain = tag;  st->mesh = ex.tag;
		s->ren->AddObserver(vtkCommand::StartEvent, st);
		rasterLayerSetVisible(s, ex, true);
		ex.ax.shown = false;
		axesHideAll(ex.ax);
		st->sync();
		applyVE(s);                                       // the globe and the axes re-read the scene
		s->ren->ResetCameraClippingRange();
		refreshGridColorbar(s);
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	return 0;
}

// ---- the dialogs: one of each per window, parked like every tool window ---------------------------------
class LandscapeDialog;
static std::map<std::pair<Scene *, QString>, LandscapeDialog *> g_landscapeDlgs;      // by window and form

class LandscapeDialog {
public:
	QDialog *dlg = nullptr;
	Scene *scn = nullptr;
	bool reallyClose = false;          // set by the parked row's "Delete": let the next close through
	QString title;

	void unpark() {
		if (!dlg) return;
		unparkTool(scn, dlg);
		dlg->setWindowState(dlg->windowState() & ~Qt::WindowMinimized);
		dlg->showNormal();
		dlg->raise();
		dlg->activateWindow();
	}

	std::function<void(const QPoint &)> parkedMenu() {
		return [this](const QPoint &g) {
			QMenu m;
			QAction *aShow = m.addAction("Show");
			m.addSeparator();
			QAction *aDel = m.addAction("Delete");
			QAction *pick = m.exec(g);
			if (pick == aShow) unpark();
			else if (pick == aDel) {
				reallyClose = true;
				unparkTool(scn, dlg);
				dlg->deleteLater();
			}
		};
	}

	void park() {
		if (!dlg || reallyClose || !sceneAlive(scn)) return;
		dlg->hide();
		parkTool(scn, dlg, title.toUtf8().constData(), IC_Surface,
		         "Parked landscape tool — double-click to bring it back, click for Show / Delete",
		         [this]() { unpark(); }, parkedMenu());
	}

	~LandscapeDialog() {
		for (auto it = g_landscapeDlgs.begin(); it != g_landscapeDlgs.end(); )
			it = (it->second == this) ? g_landscapeDlgs.erase(it) : std::next(it);
	}

	LandscapeDialog(QWidget *parent, Scene *scene, const QString &form) : scn(scene) {
		QUiLoader loader;
		QFile f(gmtvtkUiDir() + "/" + form);
		if (!f.open(QFile::ReadOnly)) return;
		dlg = qobject_cast<QDialog *>(loader.load(&f, parent));
		f.close();
		if (!dlg) return;
		dlg->setWindowFlags(Qt::Window | Qt::WindowCloseButtonHint | Qt::WindowMinimizeButtonHint);
		dlg->setWindowModality(Qt::NonModal);
		title = dlg->windowTitle();
		g_landscapeDlgs[{scn, form}] = this;
		QDialog *d = dlg;

		struct CloseParks : QObject {
			LandscapeDialog *ld;
			CloseParks(QObject *p, LandscapeDialog *c) : QObject(p), ld(c) {}
			bool eventFilter(QObject *o, QEvent *e) override {
				const bool live = !ld->reallyClose && sceneAlive(ld->scn);
				if (e->type() == QEvent::Close) {
					if (live) {
						e->ignore();
						ld->park();
						return true;
					}
					ld->dlg->deleteLater();
				}
				if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape) {
					if (live) ld->park();
					else ld->dlg->close();
					return true;
				}
				return QObject::eventFilter(o, e);
			}
		};
		d->installEventFilter(new CloseParks(d, this));
		parkOnMinimise(d, [this]() { park(); });

		for (QPushButton *b : d->findChildren<QPushButton *>()) { b->setAutoDefault(false); b->setDefault(false); }
		if (auto *b = d->findChild<QPushButton *>("push_newseed"))
			QObject::connect(b, &QPushButton::clicked, d, [d]() {
				if (auto *e = d->findChild<QSpinBox *>("seed"))
					e->setValue((int)(QDateTime::currentMSecsSinceEpoch() % 999983 + 1));
			});
		if (auto *b = d->findChild<QPushButton *>("push_compute"))
			QObject::connect(b, &QPushButton::clicked, d, [this]() { run(); });
		if (auto *b = d->findChild<QPushButton *>("push_close"))
			QObject::connect(b, &QPushButton::clicked, d, [d]() { d->close(); });
		auto browse = [d](const char *button, const char *edit, const char *what, const char *filter) {
			auto *b = d->findChild<QPushButton *>(button);
			auto *e = d->findChild<QLineEdit *>(edit);
			if (!b || !e) return;
			QObject::connect(b, &QPushButton::clicked, d, [d, e, what, filter]() {
				const QString f = QFileDialog::getOpenFileName(d, what, prefStartDir(), filter);
				if (f.isEmpty()) return;
				rememberStartDir(f);
				e->setText(f);
			});
			fileBoxDoubleClick(e, b);
		};
		// what a choice makes meaningless is greyed out
		auto follow = [d](const char *sw, const char *group, bool when) {
			auto *b = d->findChild<QAbstractButton *>(sw);
			auto *g = d->findChild<QWidget *>(group);
			if (!b || !g) return;
			g->setEnabled(b->isChecked() == when);
			QObject::connect(b, &QAbstractButton::toggled, g, [g, when](bool on) { g->setEnabled(on == when); });
		};
		follow("window_grid", "box_new", false);
		follow("grid_file", "box_file", true);
		follow("grid_file", "natural", true);
		follow("house", "box_house", true);
		follow("trees", "box_trees", true);
		browse("push_terrain_file", "terrain_file", "The terrain model", "Grids (*.tif *.tiff *.nc *.grd *.asc *.img *.vrt *.hgt *.dem);;All files (*)");
		browse("push_places_file", "places_file", "The places of the trees",
		       "Lists and point layers (*.csv *.txt *.dat *.tsv *.xy *.xyz *.shp *.gpkg *.geojson *.json *.kml *.gmt);;All files (*)");
		wireDocButtons(d);
		wrapTooltips(d);
		QObject::connect(d, &QObject::destroyed, d, [this]() {
			unparkTool(scn, dlg);
			delete this;
		});
	}

	// Every control goes to Julia under its own object name, as typed; Julia checks the values.
	void run() {
		QStringList kv;
		if (dlg->findChild<QLineEdit *>("places_file")) kv << "what=places";
		for (QLineEdit *e : dlg->findChildren<QLineEdit *>())
			if (!e->objectName().startsWith("qt_")) kv << e->objectName() + "=" + e->text().trimmed();
		for (QSpinBox *b : dlg->findChildren<QSpinBox *>())      kv << b->objectName() + "=" + QString::number(b->value());
		for (QCheckBox *b : dlg->findChildren<QCheckBox *>())    kv << b->objectName() + (b->isChecked() ? "=1" : "=0");
		for (QRadioButton *b : dlg->findChildren<QRadioButton *>()) kv << b->objectName() + (b->isChecked() ? "=1" : "=0");
		if (auto *c = dlg->findChild<QComboBox *>("roof"))       kv << "roof=" + c->currentText().toLower();
		if (auto *c = dlg->findChild<QComboBox *>("detail"))     kv << "detail=" + QString::number(c->currentIndex());
		showBusyDialog("Making the landscape…");
		const int ok = g_juliaLandscape(scn, kv.join("\n").toUtf8().constData());
		closeBusyDialog();
		char txt[1024] = "";
		if (g_juliaLandscapeText) g_juliaLandscapeText(txt, (int)sizeof(txt));
		if (!ok) QMessageBox::warning(dlg, "Synthetic landscape", QString::fromUtf8(txt));
		else if (auto *l = dlg->findChild<QLabel *>("status")) {
			l->setText(QString::fromUtf8(txt));
			l->setToolTip(l->text());
		}
	}
};

static void landscapeOpen(QWidget *win, Scene *s, const QString &form) {
	auto it = g_landscapeDlgs.find({s, form});
	if (it != g_landscapeDlgs.end() && it->second->dlg) { it->second->unpark(); return; }
	auto *w = new LandscapeDialog(win, s, form);
	if (w->dlg) { w->dlg->show(); return; }
	delete w;
	QMessageBox::warning(win, "Synthetic landscape", "Could not open the dialog (deps/ui/" + form + ").");
}

// Grid Tools > Synthetic landscape. Julia's side is wired on first use (warm_register "landscape"), so every
// entry waits for it, with the wait cursor, and then runs.
static void landscapeMenu(QMenu *parent, QWidget *win, Scene *s) {
	if (!QFile::exists(gmtvtkUiDir() + "/landscape.ui")) return;
	auto whenReady = [win, s](std::function<void()> go) {
		if (g_juliaLandscape) { go(); return; }
		warmupTool("landscape");
		QApplication::setOverrideCursor(Qt::WaitCursor);
		auto tries = std::make_shared<int>(0);
		auto *timer = new QTimer(win);
		QObject::connect(timer, &QTimer::timeout, win, [win, s, tries, timer, go]() {
			if (!g_juliaLandscape && ++*tries < 200) return;
			timer->stop();
			timer->deleteLater();
			QApplication::restoreOverrideCursor();
			if (!sceneAlive(s)) return;
			if (g_juliaLandscape) go();
			else QMessageBox::warning(win, "Synthetic landscape", "The tool's Julia side (src/landscape/) did not answer.");
		});
		timer->start(50);
	};
	auto run = [win, s, whenReady](const QString &params, const char *busy) {
		whenReady([win, s, params, busy]() {
			showBusyDialog(busy);
			const int ok = g_juliaLandscape(s, params.toUtf8().constData());
			closeBusyDialog();
			char txt[1024] = "";
			if (!ok && g_juliaLandscapeText) g_juliaLandscapeText(txt, (int)sizeof(txt));
			if (!ok) QMessageBox::warning(win, "Synthetic landscape", QString::fromUtf8(txt));
		});
	};
	QMenu *m = parent->addMenu("Synthetic landscape");
	m->addAction("auto", [run]() { run("auto=1", "Making the landscape…"); });
	m->addAction("params…", [win, s, whenReady]() { whenReady([win, s]() { landscapeOpen(win, s, "landscape.ui"); }); });
	if (QFile::exists(gmtvtkUiDir() + "/landscape_places.ui"))
		m->addAction("real terrain, known trees…", [win, s, whenReady]() {
			whenReady([win, s]() { landscapeOpen(win, s, "landscape_places.ui"); });
		});
	m->addSeparator();
	QMenu *mt = m->addMenu("One tree");
	const std::pair<const char *, const char *> trees[] = {
		{"Oak", "oak"}, {"Birch", "birch"}, {"Poplar", "poplar"}, {"Fir", "fir"}, {"Stone pine", "pine"},
		{"Cypress", "cypress"}, {"Palm", "palm"}, {"Bush", "bush"}};
	for (const auto &t : trees) {
		const QString params = QString("what=tree\nname=%1").arg(t.second);
		mt->addAction(t.first, [run, params]() { run(params, "Growing the tree…"); });
	}
	m->addAction("One house", [run]() { run("what=house", "Building the house…"); });
}
