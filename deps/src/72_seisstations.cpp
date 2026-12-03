// 72_seisstations.cpp -- Geophysics > Seismology > "Seismic stations & waveforms...".
//
// A dialog over GMT.jl's FDSN client (GMT.fdsn_stations / GMT.fdsn_waveforms, a port of MathWorks'
// "MATLAB Tools for EarthScope"), run by the host: src/seisstations.jl. "Find stations" asks a data
// centre for the channels matching the codes, the time window and the region; the host plots the
// stations on the window (one symbol layer, one Scene Objects row) and the channels are listed here.
// "Fetch waveforms" downloads the selected channels' samples into the X,Y plot tool.
//
// Every request goes through ONE door, `ask`: a newline-separated "key=value" block in, text out, the
// busy notice raised around it and a failure popped up in front of the user. The callback returns the
// reply's full length (negative = failure); a reply longer than the buffer is fetched again whole with
// "what=again" (the two-phase protocol of 72_mbprocess.cpp).

// The footprint of the raster on display (90_c_api.cpp, #included after this fragment): the SAME
// answer the host cuts every plotted point with (crs.jl `_xform_ctx`), so the region asked for and the
// stations drawn can never disagree.
#if defined(_WIN32)
extern "C" __declspec(dllexport) int gmtvtk_get_display_bounds_h(void *handle, double *out4, int *outGeog);
#else
extern "C" int gmtvtk_get_display_bounds_h(void *handle, double *out4, int *outGeog);
#endif

typedef int (*JuliaSeisStationsFn)(void *scene, const char *params, char *out, int cap);
static JuliaSeisStationsFn g_juliaSeisStations = nullptr;

struct SeisStationsDialog {
	QDialog *dlg = nullptr;
	Scene *scn = nullptr;
	QComboBox *service = nullptr, *format = nullptr;
	QLineEdit *net = nullptr, *sta = nullptr, *loc = nullptr, *cha = nullptr, *t0 = nullptr, *t1 = nullptr;
	QLineEdit *w = nullptr, *e = nullptr, *s = nullptr, *n = nullptr;
	QPushButton *fromView = nullptr, *search = nullptr, *fetch = nullptr, *close = nullptr;
	QLabel *count = nullptr;
	QTableWidget *table = nullptr;
	QCheckBox *save = nullptr;
	QPlainTextEdit *log = nullptr;
	bool parked = false;
	bool reallyClose = false;                // the parked row's Delete: the one close that is not a park

	// PARKED LIKE EVERY TOOL WINDOW: close, minimise and Esc hide it into the Scene Objects of the
	// window it was opened from (the shared parkTool / parkOnMinimise, 50_scene.cpp).
	void unpark() {
		if (!dlg) return;
		parked = false;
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

	// Every way out (X, Minimise, Esc) lands here; idempotent so parking twice leaves one row. False
	// when there is no window to park in: the close then really closes.
	bool parkNow() {
		if (reallyClose || !dlg || !scn || !sceneAlive(scn)) return false;
		if (parked) {
			dlg->hide();
			return true;
		}
		parked = true;
		dlg->hide();
		parkTool(scn, dlg, dlg->windowTitle(), IC_Rect,
		         "Closed " + dlg->windowTitle() + " — double-click to bring it back, click for Show / Delete",
		         [this]() { unpark(); }, parkedMenu());
		return true;
	}

	void say(const QString &txt) {
		if (txt.isEmpty()) return;
		log->appendPlainText(txt.endsWith('\n') ? txt.left(txt.size() - 1) : txt);
		log->verticalScrollBar()->setValue(log->verticalScrollBar()->maximum());
	}

	void fail(const QString &txt) {
		say(txt);
		QMessageBox::warning(dlg, dlg->windowTitle(), txt);
	}

	// THE door. `busy` names what the user is waiting for (the no-dead-time law).
	QString ask(const QString &kv, const char *busy, bool *ok) {
		*ok = false;
		if (!g_juliaSeisStations) return QStringLiteral("Seismic stations: the Julia side is not wired.");
		showBusyDialog(busy);
		std::vector<char> buf(1 << 16);
		buf[0] = '\0';
		int r = g_juliaSeisStations(scn, kv.toUtf8().constData(), buf.data(), (int)buf.size());
		int nb = r < 0 ? -r : r;
		if (nb >= (int)buf.size()) {
			buf.assign((size_t)nb + 1, '\0');
			r = g_juliaSeisStations(scn, "what=again\n", buf.data(), (int)buf.size());
			nb = r < 0 ? -r : r;
		}
		closeBusyDialog();
		*ok = r >= 0;
		return QString::fromUtf8(buf.data(), std::min(nb, (int)buf.size() - 1));
	}

	// The part of the MAP on screen, in lon/lat: the view, cut to the raster's own footprint. The view
	// alone is wider than the map whenever the map does not fill the window, and a station found out
	// there would be listed yet never drawn — nothing is drawn outside the display area. Nothing on an
	// empty window (its frame is a placeholder).
	bool regionFromView() {
		if (!sceneAlive(scn) || !scn->surf || scn->emptyStart) return false;
		double W, E, S, N;
		if (!sceneVisibleRegion(scn, W, E, S, N)) return false;
		double fb[4];
		if (!scn->globe && gmtvtk_get_display_bounds_h(scn, fb, nullptr)) {   // globe: the view is already lon/lat on the sphere
			W = std::max(W, fb[0]);
			E = std::min(E, fb[1]);
			S = std::max(S, fb[2]);
			N = std::min(N, fb[3]);
			if (!(W < E && S < N)) return false;
		}
		sceneToLonLat(scn, W, E, S, N);
		if (E - W >= 360.0) {
			W = -180.0;
			E = 180.0;
		}
		W = std::max(W, -180.0);
		E = std::min(E, 180.0);
		S = std::max(S, -90.0);
		N = std::min(N, 90.0);
		if (!(W < E && S < N)) return false;
		w->setText(QString::number(W, 'f', 4));
		e->setText(QString::number(E, 'f', 4));
		s->setText(QString::number(S, 'f', 4));
		n->setText(QString::number(N, 'f', 4));
		return true;
	}

	QString common() const {
		return "service=" + service->currentText().trimmed() + "\nstart=" + t0->text().trimmed() +
		       "\nend=" + t1->text().trimmed() + "\n";
	}

	void doSearch() {
		const QString lims[4] = {w->text().trimmed(), e->text().trimmed(), s->text().trimmed(), n->text().trimmed()};
		int nfilled = 0;
		for (const QString &l : lims) nfilled += l.isEmpty() ? 0 : 1;
		if (nfilled != 0 && nfilled != 4) {
			fail("Fill all four region limits (W, E, S, N), or none of them to search the whole world.");
			return;
		}
		QString kv = "what=stations\n" + common();
		kv += "net=" + net->text().trimmed() + "\nsta=" + sta->text().trimmed() + "\nloc=" + loc->text().trimmed() +
		      "\ncha=" + cha->text().trimmed() + "\n";
		if (nfilled == 4) kv += "region=" + lims[0] + "/" + lims[1] + "/" + lims[2] + "/" + lims[3] + "\n";
		bool ok = false;
		const QString ans = ask(kv, "Searching the data centre for stations...", &ok);
		if (sceneAlive(scn) && scn->widget && scn->widget->renderWindow()) scn->widget->renderWindow()->Render();
		if (!ok) {
			fail(ans.trimmed());
			return;
		}
		const QStringList rows = ans.split('\n', Qt::SkipEmptyParts);
		table->setRowCount(0);
		table->setRowCount((int)rows.size());
		QSet<QString> stas;
		for (int r = 0; r < (int)rows.size(); r++) {
			const QStringList f = rows[r].split('\t');
			for (int c = 0; c < 9; c++)
				table->setItem(r, c, new QTableWidgetItem(c < (int)f.size() ? f[c] : QString()));
			if (f.size() >= 2) stas.insert(f[0] + "." + f[1]);
		}
		table->resizeColumnsToContents();
		count->setText(QString("%1 station(s), %2 channel epoch(s)").arg(stas.size()).arg(rows.size()));
		say(QString("Found %1 station(s), %2 channel epoch(s).").arg(stas.size()).arg(rows.size()));
	}

	void doFetch() {
		QStringList ids;
		for (const QModelIndex &ix : table->selectionModel()->selectedRows()) {
			const int r = ix.row();
			QStringList p;
			for (int c = 0; c < 4; c++) p << (table->item(r, c) ? table->item(r, c)->text().trimmed() : QString());
			const QString id = p.join('.');
			if (!ids.contains(id)) ids << id;
		}
		if (ids.isEmpty()) {
			fail("Select one or more channels in the list first (Find stations fills it).");
			return;
		}
		QString dir;
		if (save->isChecked()) {
			dir = QFileDialog::getExistingDirectory(dlg, "Folder for the downloaded files", prefStartDir());
			if (dir.isEmpty()) return;
			rememberStartDir(QDir(dir).filePath("x"));
		}
		QString kv = "what=fetch\n" + common();
		kv += "format=" + QString(format->currentIndex() == 1 ? "sac" : "miniseed") + "\nids=" + ids.join(',') + "\n";
		if (!dir.isEmpty()) kv += "savedir=" + QDir::toNativeSeparators(dir) + "\n";
		bool ok = false;
		const QString ans = ask(kv, ids.size() == 1 ? "Downloading the waveform..." : "Downloading the waveforms...", &ok);
		if (!ok) {
			fail(ans.trimmed());
			return;
		}
		say(ans);
	}
};

static SeisStationsDialog *g_seisStations = nullptr;

// Open (or raise) the dialog, parked in / framed by the window it was opened from.
static bool seisStationsOpen(QWidget *parent, Scene *scene) {
	if (g_seisStations) {
		SeisStationsDialog *m = g_seisStations;
		m->unpark();                         // parked or not: ONE way back in (drops its row, if any)
		m->scn = scene;                      // it parks in, and searches round, the window it was last opened from
		return true;
	}
	QFile uif(QDir(gmtvtkUiDir()).filePath("seisstations.ui"));
	QUiLoader loader;
	QDialog *dlg = uif.open(QIODevice::ReadOnly) ? qobject_cast<QDialog *>(loader.load(&uif, nullptr)) : nullptr;
	uif.close();
	if (!dlg) {
		QMessageBox::warning(parent, "Seismic stations", "Cannot load " + uif.fileName());
		return false;
	}
	auto *m = new SeisStationsDialog;
	m->dlg = dlg;
	m->scn = scene;
	m->service  = dlg->findChild<QComboBox *>("comboService");
	m->format   = dlg->findChild<QComboBox *>("comboFormat");
	m->net      = dlg->findChild<QLineEdit *>("editNet");
	m->sta      = dlg->findChild<QLineEdit *>("editSta");
	m->loc      = dlg->findChild<QLineEdit *>("editLoc");
	m->cha      = dlg->findChild<QLineEdit *>("editCha");
	m->t0       = dlg->findChild<QLineEdit *>("editStart");
	m->t1       = dlg->findChild<QLineEdit *>("editEnd");
	m->w        = dlg->findChild<QLineEdit *>("editW");
	m->e        = dlg->findChild<QLineEdit *>("editE");
	m->s        = dlg->findChild<QLineEdit *>("editS");
	m->n        = dlg->findChild<QLineEdit *>("editN");
	m->fromView = dlg->findChild<QPushButton *>("btnRegionView");
	m->search   = dlg->findChild<QPushButton *>("btnSearch");
	m->fetch    = dlg->findChild<QPushButton *>("btnFetch");
	m->close    = dlg->findChild<QPushButton *>("btnClose");
	m->count    = dlg->findChild<QLabel *>("lblCount");
	m->table    = dlg->findChild<QTableWidget *>("tableChannels");
	m->save     = dlg->findChild<QCheckBox *>("chkSave");
	m->log      = dlg->findChild<QPlainTextEdit *>("textLog");
	if (!(m->service && m->format && m->net && m->sta && m->loc && m->cha && m->t0 && m->t1 && m->w && m->e &&
	      m->s && m->n && m->fromView && m->search && m->fetch && m->close && m->count && m->table && m->save && m->log)) {
		QMessageBox::warning(parent, "Seismic stations",
		                     "seisstations.ui does not carry this tool's controls (a renamed or removed widget).");
		delete dlg;
		delete m;
		return false;
	}
	g_seisStations = m;
	dlg->setWindowIcon(appIcon());
	dlg->setWindowFlags(Qt::Window | Qt::WindowCloseButtonHint | Qt::WindowMinimizeButtonHint);
	// NOT WA_DeleteOnClose: a close parks, and the parked dialog must survive to come back.
	struct CloseParks : QObject {
		SeisStationsDialog *mp;
		CloseParks(QObject *p, SeisStationsDialog *m) : QObject(p), mp(m) {}
		bool eventFilter(QObject *o, QEvent *ev) override {
			if (ev->type() == QEvent::Close) {
				if (mp->parkNow()) {
					ev->ignore();
					return true;
				}
				mp->dlg->deleteLater();
			}
			return QObject::eventFilter(o, ev);
		}
	};
	dlg->installEventFilter(new CloseParks(dlg, m));
	parkOnMinimise(dlg, [m]() { m->parkNow(); });    // the shared handler (50_scene.cpp)
	QObject::connect(dlg, &QDialog::rejected, dlg, [m]() {   // Esc
		if (!m->parkNow()) m->dlg->deleteLater();
	});
	// Enter in an edit box must never press an action button.
	for (QPushButton *b : dlg->findChildren<QPushButton *>()) {
		b->setAutoDefault(false);
		b->setDefault(false);
	}
	QObject::connect(dlg, &QObject::destroyed, [m]() {
		unparkTool(m->scn, m->dlg);          // never leave a row pointing at a dead window (no-op if none)
		if (g_seisStations == m) g_seisStations = nullptr;
		delete m;
	});
	if (parent) QObject::connect(parent, &QObject::destroyed, dlg, [m]() {
		m->reallyClose = true;
		m->dlg->deleteLater();
	});

	m->table->setColumnCount(9);
	m->table->setHorizontalHeaderLabels({"Network", "Station", "Location", "Channel", "Lon", "Lat", "Rate (Hz)",
	                                     "Start", "End"});
	m->table->setSelectionBehavior(QAbstractItemView::SelectRows);
	m->table->setSelectionMode(QAbstractItemView::ExtendedSelection);
	m->table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	m->table->verticalHeader()->setVisible(false);
	m->table->verticalHeader()->setDefaultSectionSize(20);
	{
		QFont mono("Consolas");
		mono.setStyleHint(QFont::Monospace);
		m->log->setFont(mono);
	}
	// A short window yesterday: every station of a working network has data there, and it is small.
	const QString day = QDateTime::currentDateTimeUtc().date().addDays(-1).toString("yyyy-MM-dd");
	m->t0->setText(day + " 00:00:00");
	m->t1->setText(day + " 00:10:00");
	m->regionFromView();

	QObject::connect(m->fromView, &QPushButton::clicked, dlg, [m]() {
		if (!m->regionFromView()) m->fail("This window shows no map yet: type the region, or leave it empty for the whole world.");
	});
	QObject::connect(m->search, &QPushButton::clicked, dlg, [m]() { m->doSearch(); });
	QObject::connect(m->fetch, &QPushButton::clicked, dlg, [m]() { m->doFetch(); });
	QObject::connect(m->close, &QPushButton::clicked, dlg, [dlg]() { dlg->close(); });

	wireDocButtons(dlg);                     // ? = help page (84-seisstations), Tutorial = the worked example
	wrapTooltips(dlg);
	dlg->show();
	dlg->raise();
	dlg->activateWindow();
	return true;
}
