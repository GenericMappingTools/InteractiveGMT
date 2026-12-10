// 86_notebook.cpp — the NOTEBOOK window (Tools > Notebook).
//
// A notebook is a plain Julia file cut into CELLS by marker lines: `# %%` (the VS Code / Jupytext /
// Literate convention) or Pluto's own `# ╔═╡`. The file stays a valid `.jl`, so `include` runs it
// whole and any editor reads it.
//
// GRAPHICAL ELEMENT: one window per 3-D viewer window, opened from its Tools menu —
//  - top: the editor (line numbers, a rule above every cell, a ▶ in the margin of each cell's first
//    line, Julia colouring);
//  - bottom: a Julia console — THE ReplConsole (30_app.cpp), the same widget as the Panels tab and
//    the X,Y tool, never a second implementation. Running a cell puts its code in that console's input
//    and submits it, exactly as if it had been typed, so the code runs in Main through g_juliaEval
//    with `fig` bound to the window the notebook was opened from, and its text output lands under it.
//    Graphics go where they go from the console: iGMT calls open/update iGMT windows.
// Keys in the editor: Shift+Enter runs the cell under the cursor and moves to the next one,
// Ctrl+Enter runs it and stays, Ctrl+Shift+Enter runs every cell, top to bottom. Clicking a ▶ runs
// that cell.
// Closing / minimising PARKS the window in the Scene Objects of its viewer window (the shared
// parkTool / parkOnMinimise, 50_scene.cpp), text and console intact.

#include <QSyntaxHighlighter>
#include <QSplitter>

// Is `t` a cell marker line?
static bool nbIsMarker(const QString &t) {
	const QString s = t.trimmed();
	if (!s.startsWith('#')) return false;
	const QString r = s.mid(1).trimmed();
	return r.startsWith("%%") || r.startsWith(QString::fromUtf8("╔═╡"));
}

// The cell holding block `bn`, as the block numbers of its CODE lines [first, last] (its marker line
// excluded; last < first for an empty cell). The text above the first marker is a cell of its own.
static void nbCellRange(QTextDocument *d, int bn, int &first, int &last) {
	int a = bn;
	while (a > 0 && !nbIsMarker(d->findBlockByNumber(a).text())) --a;
	first = nbIsMarker(d->findBlockByNumber(a).text()) ? a + 1 : a;
	int z = first;
	const int nb = d->blockCount();
	while (z < nb && !nbIsMarker(d->findBlockByNumber(z).text())) ++z;
	last = z - 1;
}

static QString nbCellText(QTextDocument *d, int first, int last) {
	QStringList l;
	for (int i = first; i <= last; ++i) l << d->findBlockByNumber(i).text();
	return l.join('\n');
}

// Julia colouring: keywords, numbers, symbols, macros, strings ("..." and """...""" across lines),
// comments (# and #= =# across lines), and the cell markers. Block state: 0 code, 1 inside #= =#,
// 2 inside """.
struct NbHighlighter : QSyntaxHighlighter {
	struct Rule { QRegularExpression re; QTextCharFormat fmt; };
	std::vector<Rule> rules;
	QTextCharFormat fComment, fString, fMarker;

	NbHighlighter(QTextDocument *d) : QSyntaxHighlighter(d) {
		QTextCharFormat kw;
		kw.setForeground(QColor(150, 0, 150));
		kw.setFontWeight(QFont::Bold);
		rules.push_back({QRegularExpression("\\b(function|end|if|elseif|else|for|while|do|begin|let|return|"
		                                    "using|import|export|module|baremodule|struct|mutable|const|global|"
		                                    "local|try|catch|finally|break|continue|macro|quote|abstract|"
		                                    "primitive|type|in|isa|where|true|false|nothing|missing)\\b"), kw});
		QTextCharFormat num;
		num.setForeground(QColor(0, 110, 140));
		rules.push_back({QRegularExpression("\\b[0-9][0-9_]*(\\.[0-9_]*)?([eE][-+]?[0-9]+)?\\b"), num});
		QTextCharFormat sym;
		sym.setForeground(QColor(160, 90, 0));
		rules.push_back({QRegularExpression("(?<![\\w:\\)\\]]):[A-Za-z_][A-Za-z0-9_!]*"), sym});
		QTextCharFormat mac;
		mac.setForeground(QColor(0, 120, 0));
		rules.push_back({QRegularExpression("@[A-Za-z_][A-Za-z0-9_!.]*"), mac});
		fString.setForeground(QColor(180, 30, 30));
		fComment.setForeground(QColor(120, 120, 120));
		fComment.setFontItalic(true);
		fMarker.setForeground(QColor(0, 90, 200));
		fMarker.setFontWeight(QFont::Bold);
	}

protected:
	void highlightBlock(const QString &t) override {
		int st = previousBlockState() < 0 ? 0 : previousBlockState();
		if (st == 0 && nbIsMarker(t)) {
			setFormat(0, t.size(), fMarker);
			setCurrentBlockState(0);
			return;
		}
		for (auto &r : rules) {
			auto it = r.re.globalMatch(t);
			while (it.hasNext()) {
				const auto m = it.next();
				setFormat(m.capturedStart(), m.capturedLength(), r.fmt);
			}
		}
		// Strings and comments override whatever a rule painted inside them.
		const int n = t.size();
		int i = 0;
		while (i < n) {
			if (st == 1 || st == 2) {
				const QString close = st == 1 ? QString("=#") : QString("\"\"\"");
				const int e = t.indexOf(close, i);
				const int end = e < 0 ? n : e + close.size();
				setFormat(i, end - i, st == 1 ? fComment : fString);
				if (e < 0) break;
				i = end;
				st = 0;
				continue;
			}
			const QChar c = t[i];
			if (c == '#') {
				if (i + 1 < n && t[i + 1] == '=') {
					setFormat(i, 2, fComment);
					i += 2;
					st = 1;
					continue;
				}
				setFormat(i, n - i, fComment);
				break;
			}
			if (c == '"') {
				if (t.mid(i, 3) == "\"\"\"") {
					setFormat(i, 3, fString);
					i += 3;
					st = 2;
					continue;
				}
				int j = i + 1;
				while (j < n && t[j] != '"') j += (t[j] == '\\') ? 2 : 1;
				const int end = qMin(j + 1, n);
				setFormat(i, end - i, fString);
				i = end;
				continue;
			}
			if (c == '\'') {            // a Char literal, unless it is the transpose operator
				const QChar p = i > 0 ? t[i - 1] : QChar(' ');
				const bool transpose = p.isLetterOrNumber() || p == '_' || p == ')' || p == ']' || p == '\'' || p == '.';
				if (!transpose) {
					int j = i + 1;
					if (j < n && t[j] == '\\') j += 2;
					else ++j;
					const int e = t.indexOf('\'', j);
					if (e >= 0 && e - i <= 10) {
						setFormat(i, e + 1 - i, fString);
						i = e + 1;
						continue;
					}
				}
			}
			++i;
		}
		setCurrentBlockState(st);
	}
};

struct NbEditor;

// The left margin: line numbers, and a ▶ on the first line of every cell (click it to run the cell).
struct NbGutter : QWidget {
	NbEditor *ed;
	explicit NbGutter(NbEditor *e);
protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
};

struct NbEditor : QPlainTextEdit {
	NbGutter *gutter = nullptr;
	std::function<void(int)> runCell;   // block number -> run the cell holding it
	std::function<void()>    runAll;

	explicit NbEditor(QWidget *parent = nullptr) : QPlainTextEdit(parent) {
		QFont f("Consolas", 10);
		f.setStyleHint(QFont::Monospace);
		setFont(f);
		setLineWrapMode(QPlainTextEdit::NoWrap);
		setTabStopDistance(4 * fontMetrics().horizontalAdvance(' '));
		gutter = new NbGutter(this);
		connect(this, &QPlainTextEdit::blockCountChanged, this, [this](int) { updateMargin(); });
		connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &r, int dy) {
			if (dy) gutter->scroll(0, dy);
			else    gutter->update(0, r.y(), gutter->width(), r.height());
			if (r.contains(viewport()->rect())) updateMargin();
		});
		updateMargin();
	}

	int gutterWidth() const {
		const int digits = qMax(3, (int)QString::number(qMax(1, blockCount())).size());
		return 22 + fontMetrics().horizontalAdvance('9') * digits;
	}
	void updateMargin() {
		setViewportMargins(gutterWidth(), 0, 0, 0);
	}
	// Does block `b` start a cell (its marker line, or the top of the file when that is code)?
	static bool startsCell(const QTextBlock &b) {
		if (nbIsMarker(b.text())) return true;
		return b.blockNumber() == 0;
	}

	void paintGutter(QPaintEvent *e) {
		QPainter p(gutter);
		p.fillRect(e->rect(), QColor(240, 240, 240));
		p.setFont(font());
		const int w = gutter->width();
		for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
			const QRectF g = blockBoundingGeometry(b).translated(contentOffset());
			if (g.top() > e->rect().bottom()) break;
			if (!b.isVisible() || g.bottom() < e->rect().top()) continue;
			const int h = fontMetrics().height();
			p.setPen(QColor(140, 140, 140));
			p.drawText(QRect(0, (int)g.top(), w - 4, h), Qt::AlignRight | Qt::AlignVCenter,
			           QString::number(b.blockNumber() + 1));
			if (startsCell(b)) {
				p.setPen(QColor(0, 140, 0));
				p.drawText(QRect(2, (int)g.top(), 14, h), Qt::AlignCenter, QString::fromUtf8("▶"));
			}
		}
	}

	void gutterClick(QMouseEvent *e) {
		if (e->position().x() > 18) return;
		const QTextBlock b = cursorForPosition(QPoint(0, (int)e->position().y())).block();
		if (b.isValid() && startsCell(b) && runCell) runCell(b.blockNumber());
	}

protected:
	void resizeEvent(QResizeEvent *e) override {
		QPlainTextEdit::resizeEvent(e);
		const QRect cr = contentsRect();
		gutter->setGeometry(cr.left(), cr.top(), gutterWidth(), cr.height());
	}

	// The rule above every marker line: where one cell ends and the next begins.
	void paintEvent(QPaintEvent *e) override {
		QPlainTextEdit::paintEvent(e);
		QPainter p(viewport());
		p.setPen(QPen(QColor(0, 90, 200, 120), 1));
		for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
			const QRectF g = blockBoundingGeometry(b).translated(contentOffset());
			if (g.top() > viewport()->height()) break;
			if (nbIsMarker(b.text()))
				p.drawLine(QPointF(0, g.top() + 0.5), QPointF(viewport()->width(), g.top() + 0.5));
		}
	}

	void keyPressEvent(QKeyEvent *e) override {
		const int  k    = e->key();
		const auto mods = e->modifiers();
		if (k == Qt::Key_Return || k == Qt::Key_Enter) {
			const bool shift = mods & Qt::ShiftModifier, ctrl = mods & Qt::ControlModifier;
			if (ctrl && shift) {
				if (runAll) runAll();
				return;
			}
			if (shift || ctrl) {
				const int bn = textCursor().blockNumber();
				int first, last;
				nbCellRange(document(), bn, first, last);
				if (runCell) runCell(bn);
				if (shift) {                       // on to the next cell's first code line
					QTextBlock nb = document()->findBlockByNumber(last + 2);
					QTextCursor c(document());
					if (nb.isValid()) c.setPosition(nb.position());
					else c.movePosition(QTextCursor::End);
					setTextCursor(c);
					ensureCursorVisible();
				}
				return;
			}
			// Plain Enter keeps the current line's indentation.
			const QString line = textCursor().block().text();
			int ind = 0;
			while (ind < line.size() && (line[ind] == ' ' || line[ind] == '\t')) ++ind;
			QPlainTextEdit::keyPressEvent(e);
			if (ind) insertPlainText(line.left(ind));
			return;
		}
		if (k == Qt::Key_Tab && !(mods & ~Qt::KeypadModifier)) {
			insertPlainText("    ");
			return;
		}
		QPlainTextEdit::keyPressEvent(e);
	}
};

NbGutter::NbGutter(NbEditor *e) : QWidget(e), ed(e) {}
void NbGutter::paintEvent(QPaintEvent *e) { ed->paintGutter(e); }
void NbGutter::mousePressEvent(QMouseEvent *e) { ed->gutterClick(e); }

static const char *kNbTemplate =
	"# Notebook: cells are separated by `# %%` lines.\n"
	"# Shift+Enter runs the cell under the cursor, Ctrl+Shift+Enter runs them all.\n"
	"# `fig` is the window this notebook was opened from.\n"
	"\n"
	"# %%\n"
	"G = peaks()\n"
	"\n"
	"# %%\n"
	"iview(G)\n"
	"\n"
	"# %%\n"
	"coast(region=:global, proj=:Robinson, land=:tan, show=true)\n";

struct NotebookWin : QMainWindow {
	Scene       *scn = nullptr;
	NbEditor    *ed  = nullptr;
	ReplConsole *con = nullptr;
	QString      path;
	bool parked = false;
	bool reallyClose = false;                // the parked row's Delete: the one close that is not a park

	NotebookWin(Scene *s) : QMainWindow(nullptr), scn(s) {
		setWindowIcon(appIcon());
		ed = new NbEditor;
		new NbHighlighter(ed->document());
		con = new ReplConsole(s, "Notebook console. `fig` is the window this notebook was opened from.", 10);
		auto *sp = new QSplitter(Qt::Vertical);
		sp->addWidget(ed);
		sp->addWidget(con);
		sp->setStretchFactor(0, 3);
		sp->setStretchFactor(1, 1);
		setCentralWidget(sp);

		QToolBar *tb = addToolBar("Notebook");
		tb->setMovable(false);
		QAction *aNew  = tb->addAction("New",      [this]() { newFile(); });
		QAction *aOpen = tb->addAction("Open...",  [this]() { openFile(); });
		QAction *aSave = tb->addAction("Save",     [this]() { save(); });
		tb->addAction("Save As...", [this]() { saveAs(); });
		tb->addSeparator();
		QAction *aRun = tb->addAction(QString::fromUtf8("▶ Run cell"), [this]() {
			ed->runCell(ed->textCursor().blockNumber());
		});
		tb->addAction(QString::fromUtf8("▶▶ Run all"), [this]() { runAll(); });
		tb->addAction("+ Cell", [this]() { insertCell(); });
		aNew->setShortcut(QKeySequence::New);
		aOpen->setShortcut(QKeySequence::Open);
		aSave->setShortcut(QKeySequence::Save);
		aNew->setToolTip("New notebook (Ctrl+N)");
		aOpen->setToolTip("Open a .jl notebook (Ctrl+O)");
		aSave->setToolTip("Save (Ctrl+S)");
		aRun->setToolTip("Run the cell under the cursor (Shift+Enter: run and go to the next cell, Ctrl+Enter: run and stay)");

		ed->runCell = [this](int bn) { runCellAt(bn); };
		ed->runAll  = [this]() { runAll(); };
		connect(ed->document(), &QTextDocument::modificationChanged, this, [this](bool m) { setWindowModified(m); });

		ed->setPlainText(kNbTemplate);
		ed->document()->setModified(false);
		updateTitle();
		resize(860, 720);
	}

	void updateTitle() {
		setWindowTitle("Notebook - " + (path.isEmpty() ? QString("untitled.jl") : QFileInfo(path).fileName()) + "[*]");
		setWindowModified(ed->document()->isModified());
	}

	// Give back the keys to the editor after the console's takeKeysBack (queued after its own).
	void focusEditor() {
		QTimer::singleShot(0, this, [this]() {
			activateWindow();
			ed->setFocus(Qt::OtherFocusReason);
		});
	}

	// Run one cell: its code goes into the console's input and is submitted as if typed.
	// False when the cell had nothing to run.
	bool runCellAt(int bn) {
		if (!con || con->busy) return false;
		int first, last;
		nbCellRange(ed->document(), bn, first, last);
		const QString code = nbCellText(ed->document(), first, last);
		// Nothing to run: blank, or comments only (a header above the first marker, Pluto's
		// "Cell order" footer).
		bool any = false;
		for (const QString &l : code.split('\n')) {
			const QString t = l.trimmed();
			if (!t.isEmpty() && !t.startsWith('#')) { any = true; break; }
		}
		if (!any) return false;
		con->setInput(code);
		hostCall("InteractiveGMT._nb_begin()");   // a classic GMT.jl figure -> an iGMT window (notebook.jl)
		con->submit(code);
		hostCall("InteractiveGMT._nb_end()");
		lastFailed = consoleShowsError();
		focusEditor();
		return true;
	}

	// A tool call to the host through the console's door (spelled InteractiveGMT.<fn>, so it is not a
	// typed command: no `ans`, no history). Its output is not shown.
	void hostCall(const char *cmd) {
		if (!g_juliaEval) return;
		char buf[1024];
		g_juliaEval(scn, cmd, buf, (int)sizeof(buf));
	}

	// Did the command just run print in the console's error format? That is how the console itself
	// reports a failure (negative byte count -> fmtErr): read off what it SHOWS rather than asked of
	// it, so the console is used as it is. Its output lies between the new prompt (the last block) and
	// the prompt the command was typed at, walked backwards (positions are no use: the pane trims its
	// top).
	bool lastFailed = false;
	bool consoleShowsError() const {
		const QColor errc = con->fmtErr.foreground().color();
		const QColor prc  = con->fmtPrompt.foreground().color();
		QTextBlock b = con->document()->lastBlock();
		for (b = b.previous(); b.isValid(); b = b.previous()) {
			auto it = b.begin();
			if (!it.atEnd() && it.fragment().isValid() && it.fragment().charFormat().foreground().color() == prc
			    && b.text().startsWith(ReplConsole::kPrompt))
				break;                               // the prompt the command was typed at
			for (; !it.atEnd(); ++it)
				if (it.fragment().isValid() && it.fragment().charFormat().foreground().color() == errc)
					return true;
		}
		return false;
	}

	// Every cell, top to bottom; stops at the first one that fails, the cursor on it.
	void runAll() {
		QTextDocument *d = ed->document();
		int bn = 0;
		while (bn < d->blockCount()) {
			int first, last;
			nbCellRange(d, bn, first, last);
			if (runCellAt(bn) && lastFailed) {
				QTextCursor c(d->findBlockByNumber(qMin(first, d->blockCount() - 1)));
				ed->setTextCursor(c);
				ed->ensureCursorVisible();
				statusBar()->showMessage(QString("Run all stopped: the cell at line %1 failed").arg(first + 1), 6000);
				break;
			}
			bn = qMax(last + 2, bn + 1);          // skip the next marker line
		}
		focusEditor();
	}

	// A new `# %%` line under the current cell, the cursor on the line after it.
	void insertCell() {
		int first, last;
		nbCellRange(ed->document(), ed->textCursor().blockNumber(), first, last);
		QTextBlock b = ed->document()->findBlockByNumber(qMax(last, 0));
		QTextCursor c(b);
		c.movePosition(QTextCursor::EndOfBlock);
		c.insertText("\n\n# %%\n");
		ed->setTextCursor(c);
		ed->ensureCursorVisible();
		ed->setFocus();
	}

	// Save / Don't Save / Cancel when the text has changes. True = go ahead.
	bool maybeSave() {
		if (!ed->document()->isModified()) return true;
		const auto r = QMessageBox::question(this, "Notebook",
		                                     "Save the changes to " + (path.isEmpty() ? QString("untitled.jl") : QFileInfo(path).fileName()) + "?",
		                                     QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
		if (r == QMessageBox::Save) return save();
		return r == QMessageBox::Discard;
	}

	void newFile() {
		if (!maybeSave()) return;
		path.clear();
		ed->setPlainText("# %%\n");
		ed->document()->setModified(false);
		updateTitle();
	}

	bool loadFile(const QString &fn) {
		QFile f(fn);
		if (!f.open(QIODevice::ReadOnly)) {
			QMessageBox::warning(this, "Notebook", "Cannot read " + QDir::toNativeSeparators(fn));
			return false;
		}
		QString t = QString::fromUtf8(f.readAll());
		t.replace("\r\n", "\n");
		ed->setPlainText(t);
		ed->document()->setModified(false);
		path = fn;
		updateTitle();
		return true;
	}

	void openFile() {
		if (!maybeSave()) return;
		const QString fn = QFileDialog::getOpenFileName(this, "Open notebook", prefStartDir(),
		                                                "Julia notebooks (*.jl);;All files (*)");
		if (fn.isEmpty()) return;
		rememberStartDir(fn);
		loadFile(fn);
	}

	bool writeTo(const QString &fn) {
		QFile f(fn);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			QMessageBox::warning(this, "Notebook", "Cannot write " + QDir::toNativeSeparators(fn));
			return false;
		}
		f.write(ed->toPlainText().toUtf8());
		f.close();
		path = fn;
		ed->document()->setModified(false);
		updateTitle();
		statusBar()->showMessage("Saved " + QDir::toNativeSeparators(fn), 4000);
		return true;
	}

	bool save() {
		return path.isEmpty() ? saveAs() : writeTo(path);
	}

	bool saveAs() {
		QString fn = QFileDialog::getSaveFileName(this, "Save notebook",
		                                          path.isEmpty() ? prefStartDir("notebook.jl") : path,
		                                          "Julia notebooks (*.jl)");
		if (fn.isEmpty()) return false;
		if (QFileInfo(fn).suffix().isEmpty()) fn += ".jl";
		rememberStartDir(fn);
		return writeTo(fn);
	}

	// PARKED LIKE EVERY TOOL WINDOW (see 72_mbprocess.cpp, the model).
	void unpark() {
		parked = false;
		unparkTool(scn, this);
		setWindowState(windowState() & ~Qt::WindowMinimized);
		showNormal();
		raise();
		activateWindow();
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
				if (!maybeSave()) return;
				reallyClose = true;
				unparkTool(scn, this);
				deleteLater();
			}
		};
	}

	// Every way out (X, Minimise) lands here; idempotent. False when there is no window to park in.
	bool parkNow() {
		if (reallyClose || !scn || !sceneAlive(scn)) return false;
		hide();
		if (parked) return true;
		parked = true;
		parkTool(scn, this, windowTitle().remove("[*]"), IC_Text,
		         "Closed notebook — double-click to bring it back, click for Show / Delete",
		         [this]() { unpark(); }, parkedMenu());
		return true;
	}

protected:
	void closeEvent(QCloseEvent *e) override {
		if (parkNow()) {
			e->ignore();
			return;
		}
		if (!reallyClose && !maybeSave()) {
			e->ignore();
			return;
		}
		e->accept();
		deleteLater();
	}
};

static std::map<Scene *, NotebookWin *> g_notebooks;

// Tools > Notebook: this window's notebook — the SAME one when it exists (parked or not).
static void notebookOpen(Scene *s) {
	auto it = g_notebooks.find(s);
	if (it != g_notebooks.end()) {
		it->second->unpark();
		return;
	}
	auto *nb = new NotebookWin(s);
	g_notebooks[s] = nb;
	parkOnMinimise(nb, [nb]() { nb->parkNow(); });   // the shared handler (50_scene.cpp)
	QObject::connect(nb, &QObject::destroyed, [s, nb]() {
		unparkTool(s, nb);                   // never leave a row pointing at a dead window (no-op if none)
		auto i = g_notebooks.find(s);
		if (i != g_notebooks.end() && i->second == nb) g_notebooks.erase(i);
	});
	if (s && s->win) QObject::connect(s->win, &QObject::destroyed, nb, [nb]() {
		nb->reallyClose = true;
		nb->deleteLater();
	});
	nb->show();
	nb->ed->setFocus();
}
