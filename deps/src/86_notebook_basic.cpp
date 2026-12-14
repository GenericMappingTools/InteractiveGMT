// 86_notebook_basic.cpp — the NOTEBOOK BASIC window (Tools > Notebook > Basic).
// (The original notebook, kept as it was beside the Jupyter-style one in 86_notebook.cpp. Its
// identifiers carry an Nbb / nbb / Basic prefix only so the two windows can live in the one TU.)
//
// A notebook is a plain Julia file cut into CELLS by marker lines: `# %%` (the VS Code / Jupytext /
// Literate convention) or Pluto's own `# ╔═╡`. The file stays a valid `.jl`, so `include` runs it
// whole and any editor reads it. Two kinds of cell: CODE (`# %%`) and TEXT (`# %% [markdown]`, its
// lines are markdown prefixed with `# `). A text cell shows rendered (headings, bold, italic, code)
// on a tinted band until the cursor enters it, then shows its raw markdown; it is never run.
//
// GRAPHICAL ELEMENT: one window per 3-D viewer window, opened from its Tools menu —
//  - top: the editor (line numbers, a rule above every cell, a ▶ in the margin of each cell's first
//    line, Julia colouring);
//  - bottom: a Julia console — THE ReplConsole (30_app.cpp), the same widget as the Panels tab and
//    the X,Y tool, never a second implementation. Running a cell puts its code in that console's input
//    and submits it, exactly as if it had been typed, so the code runs in Main through g_juliaEval
//    with `fig` bound to the window the notebook was opened from, and its text output lands under it.
//    iGMT calls open/update iGMT windows, as from the console;
//  - between them, shown only when there is something in it: FIGURES, the GMT.jl figures (`show=true`)
//    the last run made, as pictures (notebook.jl's `_nb_begin` / `_nb_end`, the same hook the Jupyter
//    notebook uses); double-clicking one opens it in an iGMT image window.
// Keys in the editor: Shift+Enter runs the cell under the cursor and moves to the next one,
// Ctrl+Enter runs it and stays, Ctrl+Shift+Enter runs every cell, top to bottom. Clicking a ▶ runs
// that cell.
// Closing / minimising PARKS the window in the Scene Objects of its viewer window (the shared
// parkTool / parkOnMinimise, 50_scene.cpp), text and console intact.

#include <QSyntaxHighlighter>
#include <QSplitter>

// Is `t` a cell marker line?
static bool nbbIsMarker(const QString &t) {
	const QString s = t.trimmed();
	if (!s.startsWith('#')) return false;
	const QString r = s.mid(1).trimmed();
	return r.startsWith("%%") || r.startsWith(QString::fromUtf8("╔═╡"));
}

// Is `t` the marker of a TEXT cell? `# %% [markdown]` (VS Code / Jupytext percent format; `[md]` too).
// A text cell is markdown written as `# `-prefixed lines, so the file stays a valid .jl and the cell
// is never code: it is not run, and it shows rendered until the cursor goes into it.
static bool nbbIsTextMarker(const QString &t) {
	if (!nbbIsMarker(t)) return false;
	const QString s = t.toLower();
	return s.contains("[markdown]") || s.contains("[md]");
}

// Does block `bn` belong to a text cell (its marker line included)?
static bool nbbCellIsText(QTextDocument *d, int bn) {
	int a = bn;
	while (a > 0 && !nbbIsMarker(d->findBlockByNumber(a).text())) --a;
	return nbbIsTextMarker(d->findBlockByNumber(a).text());
}

// The cell holding block `bn`, as the block numbers of its CODE lines [first, last] (its marker line
// excluded; last < first for an empty cell). The text above the first marker is a cell of its own.
static void nbbCellRange(QTextDocument *d, int bn, int &first, int &last) {
	int a = bn;
	while (a > 0 && !nbbIsMarker(d->findBlockByNumber(a).text())) --a;
	first = nbbIsMarker(d->findBlockByNumber(a).text()) ? a + 1 : a;
	int z = first;
	const int nb = d->blockCount();
	while (z < nb && !nbbIsMarker(d->findBlockByNumber(z).text())) ++z;
	last = z - 1;
}

static QString nbbCellText(QTextDocument *d, int first, int last) {
	QStringList l;
	for (int i = first; i <= last; ++i) l << d->findBlockByNumber(i).text();
	return l.join('\n');
}

// Julia colouring: keywords, numbers, symbols, macros, strings ("..." and """...""" across lines),
// comments (# and #= =# across lines), and the cell markers. Block state: 0 code, 1 inside #= =#,
// 2 inside """.
struct NbbHighlighter : QSyntaxHighlighter {
	struct Rule { QRegularExpression re; QTextCharFormat fmt; };
	std::vector<Rule> rules;
	QTextCharFormat fComment, fString, fMarker;

	NbbHighlighter(QTextDocument *d) : QSyntaxHighlighter(d) {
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

	// The text cell being edited shows its raw markdown; every other one shows rendered. Block numbers.
	int editFirst = -1, editLast = -1;

protected:
	// One line of a text cell. Rendered: the `# ` prefix and the markdown marks are squeezed to nothing
	// (1 pt, transparent) and what they mark is drawn big / bold / italic / code. Raw: the prefix and
	// marks stay, in the editor's own font.
	void renderText(const QString &t) {
		const int bn = currentBlock().blockNumber();
		const bool raw = bn >= editFirst && bn <= editLast;
		QTextCharFormat base;
		base.setForeground(QColor(30, 30, 30));
		if (raw) {
			setFormat(0, t.size(), base);
			int p = 0;
			while (p < t.size() && t[p].isSpace()) ++p;
			if (p < t.size() && t[p] == '#') {
				QTextCharFormat pf;
				pf.setForeground(QColor(150, 150, 150));
				setFormat(p, 1, pf);
			}
			return;
		}
		base.setFontFamilies(QStringList() << "Segoe UI" << "Arial");
		base.setFontPointSize(11);
		setFormat(0, t.size(), base);
		int p = 0;
		while (p < t.size() && t[p].isSpace()) ++p;
		if (p >= t.size() || t[p] != '#') return;
		int pre = p + 1;
		if (pre < t.size() && t[pre] == ' ') ++pre;
		const QString body = t.mid(pre);
		QTextCharFormat hide;
		hide.setForeground(Qt::transparent);
		hide.setFontPointSize(body.trimmed().isEmpty() ? 11 : 1);   // a blank line keeps its height
		setFormat(0, pre, hide);
		if (body.trimmed().isEmpty()) return;
		auto hideAt = [&](int from, int len) {
			QTextCharFormat h;
			h.setForeground(Qt::transparent);
			h.setFontPointSize(1);
			setFormat(pre + from, len, h);
		};
		// Heading: leading #'s.
		static const QRegularExpression reHead("^(#{1,6})\\s+");
		const auto mh = reHead.match(body);
		int bodyFrom = 0;
		if (mh.hasMatch()) {
			const int lvl = mh.captured(1).size();
			static const double sz[] = {0, 20, 16, 14, 13, 12, 12};
			QTextCharFormat hf;
			hf.setFontPointSize(sz[lvl]);
			hf.setFontWeight(QFont::Bold);
			hf.setForeground(QColor(0, 70, 150));
			setFormat(pre, body.size(), hf);
			hideAt(0, mh.capturedLength());
			bodyFrom = mh.capturedLength();
		}
		else {
			static const QRegularExpression reBullet("^(\\s*)([-*+]|\\d+\\.)\\s");
			const auto mb = reBullet.match(body);
			if (mb.hasMatch()) {
				QTextCharFormat bf;
				bf.setForeground(QColor(0, 70, 150));
				bf.setFontWeight(QFont::Bold);
				setFormat(pre + mb.capturedStart(2), mb.capturedLength(2), bf);
			}
		}
		struct Inl { const char *re; int mark; int kind; };   // kind 0 bold, 1 italic, 2 code
		static const Inl inl[] = {
			{"\\*\\*([^*]+)\\*\\*", 2, 0},
			{"(?<![\\*\\w])\\*([^*\\s][^*]*)\\*(?![\\*\\w])", 1, 1},
			{"(?<![\\w])_([^_\\s][^_]*)_(?![\\w])", 1, 1},
			{"`([^`]+)`", 1, 2},
		};
		for (const Inl &r : inl) {
			const QRegularExpression re(r.re);
			auto it = re.globalMatch(body, bodyFrom);
			while (it.hasNext()) {
				const auto m = it.next();
				QTextCharFormat f;
				if (r.kind == 0) f.setFontWeight(QFont::Bold);
				else if (r.kind == 1) f.setFontItalic(true);
				else {
					f.setFontFamilies(QStringList() << "Consolas");
					f.setBackground(QColor(225, 228, 235));
					f.setForeground(QColor(150, 40, 40));
				}
				setFormat(pre + m.capturedStart(1), m.capturedLength(1), f);
				hideAt(m.capturedStart(0), r.mark);
				hideAt(m.capturedEnd(0) - r.mark, r.mark);
			}
		}
	}

	void highlightBlock(const QString &t) override {
		int st = previousBlockState() < 0 ? 0 : previousBlockState();
		// State 3: inside a text cell (its marker line, then its lines).
		if ((st == 0 || st == 3) && nbbIsMarker(t)) {
			setFormat(0, t.size(), fMarker);
			setCurrentBlockState(nbbIsTextMarker(t) ? 3 : 0);
			return;
		}
		if (st == 3) {
			renderText(t);
			setCurrentBlockState(3);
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

struct NbbEditor;

// The left margin: line numbers, and a ▶ on the first line of every cell (click it to run the cell).
struct NbbGutter : QWidget {
	NbbEditor *ed;
	explicit NbbGutter(NbbEditor *e);
protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
};

struct NbbEditor : QPlainTextEdit {
	NbbGutter *gutter = nullptr;
	std::function<void(int)> runCell;   // block number -> run the cell holding it
	std::function<void()>    runAll;
	NbbHighlighter *hl = nullptr;       // set by the window; knows which text cell is shown raw

	// Text cells: a tinted band behind every line (extra selections are drawn under the text), and the
	// cell the cursor is in is shown raw while the others are rendered.
	void updateCells() {
		QTextDocument *d = document();
		QList<QTextEdit::ExtraSelection> sel;
		QTextCharFormat tint;
		tint.setBackground(QColor(238, 243, 252));
		tint.setProperty(QTextFormat::FullWidthSelection, true);
		bool inText = false;
		for (QTextBlock b = d->begin(); b.isValid(); b = b.next()) {
			if (nbbIsMarker(b.text())) inText = nbbIsTextMarker(b.text());
			if (!inText) continue;
			QTextEdit::ExtraSelection s;
			s.format = tint;
			s.cursor = QTextCursor(b);
			sel << s;
		}
		setExtraSelections(sel);
		if (!hl) return;
		const int bn = textCursor().blockNumber();
		int f = -1, l = -1;
		if (nbbCellIsText(d, bn)) {
			int a = bn;
			while (a > 0 && !nbbIsMarker(d->findBlockByNumber(a).text())) --a;
			int first, last;
			nbbCellRange(d, bn, first, last);
			f = a;
			l = last;
		}
		if (f == hl->editFirst && l == hl->editLast) return;
		const int of = hl->editFirst, ol = hl->editLast;
		hl->editFirst = f;
		hl->editLast = l;
		for (int i = of; i >= 0 && i <= ol; ++i) {
			const QTextBlock b = d->findBlockByNumber(i);
			if (b.isValid()) hl->rehighlightBlock(b);
		}
		for (int i = f; i >= 0 && i <= l; ++i) {
			const QTextBlock b = d->findBlockByNumber(i);
			if (b.isValid()) hl->rehighlightBlock(b);
		}
	}

	explicit NbbEditor(QWidget *parent = nullptr) : QPlainTextEdit(parent) {
		connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this]() { updateCells(); });
		connect(this, &QPlainTextEdit::textChanged, this, [this]() { updateCells(); });
		QFont f("Consolas", 10);
		f.setStyleHint(QFont::Monospace);
		setFont(f);
		setLineWrapMode(QPlainTextEdit::NoWrap);
		setTabStopDistance(4 * fontMetrics().horizontalAdvance(' '));
		gutter = new NbbGutter(this);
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
		if (nbbIsMarker(b.text())) return true;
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
			if (nbbIsTextMarker(b.text())) {         // a text cell: nothing to run
				p.setPen(QColor(0, 70, 150));
				p.drawText(QRect(2, (int)g.top(), 14, h), Qt::AlignCenter, QString::fromUtf8("¶"));
			}
			else if (startsCell(b)) {
				p.setPen(QColor(0, 140, 0));
				p.drawText(QRect(2, (int)g.top(), 14, h), Qt::AlignCenter, QString::fromUtf8("▶"));
			}
		}
	}

	void gutterClick(QMouseEvent *e) {
		if (e->position().x() > 18) return;
		const QTextBlock b = cursorForPosition(QPoint(0, (int)e->position().y())).block();
		if (b.isValid() && startsCell(b) && !nbbIsTextMarker(b.text()) && runCell) runCell(b.blockNumber());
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
			if (nbbIsMarker(b.text()))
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
				nbbCellRange(document(), bn, first, last);
				if (runCell && !nbbCellIsText(document(), bn)) runCell(bn);   // a text cell is only passed over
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
			const bool inText = nbbCellIsText(document(), textCursor().blockNumber());
			QPlainTextEdit::keyPressEvent(e);
			if (inText) insertPlainText("# ");              // the new line stays part of the text cell
			else if (ind) insertPlainText(line.left(ind));
			return;
		}
		if (k == Qt::Key_Tab && !(mods & ~Qt::KeypadModifier)) {
			insertPlainText("    ");
			return;
		}
		QPlainTextEdit::keyPressEvent(e);
	}
};

NbbGutter::NbbGutter(NbbEditor *e) : QWidget(e), ed(e) {}
void NbbGutter::paintEvent(QPaintEvent *e) { ed->paintGutter(e); }
void NbbGutter::mousePressEvent(QMouseEvent *e) { ed->gutterClick(e); }

static const char *kNbbTemplate =
	"# %% [markdown]\n"
	"# # Notebook\n"
	"# A **text** cell (this one) starts with `# %% [markdown]`; it is shown rendered and never runs.\n"
	"# Click into it to edit its markdown. A **code** cell starts with `# %%`.\n"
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

struct NotebookBasicWin : QMainWindow {
	Scene       *scn = nullptr;
	NbbEditor   *ed  = nullptr;
	ReplConsole *con = nullptr;
	QString      path;
	bool parked = false;
	bool reallyClose = false;                // the parked row's Delete: the one close that is not a park
	QScrollArea *figArea = nullptr;          // FIGURES: the last run's GMT.jl figures (hidden when none)
	QVBoxLayout *figLay  = nullptr;
	std::vector<NbImage> figs;               // ...what it shows

	NotebookBasicWin(Scene *s) : QMainWindow(nullptr), scn(s) {
		setWindowIcon(appIcon());
		ed = new NbbEditor;
		ed->hl = new NbbHighlighter(ed->document());
		con = new ReplConsole(s, "Notebook console. `fig` is the window this notebook was opened from.", 10);
		auto *figBox = new QWidget;
		figLay = new QVBoxLayout(figBox);
		figLay->setContentsMargins(6, 6, 6, 6);
		figLay->setSpacing(8);
		figArea = new QScrollArea;
		figArea->setWidget(figBox);
		figArea->setWidgetResizable(true);
		figArea->setToolTip("The figures of the last run. Double-click one to open it in an iGMT window.");
		figArea->setVisible(false);
		auto *sp = new QSplitter(Qt::Vertical);
		sp->addWidget(ed);
		sp->addWidget(figArea);
		sp->addWidget(con);
		sp->setStretchFactor(0, 3);
		sp->setStretchFactor(1, 3);
		sp->setStretchFactor(2, 1);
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
		tb->addAction("+ Code", [this]() { insertCell(false); });
		tb->addAction("+ Text", [this]() { insertCell(true); });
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

		ed->setPlainText(kNbbTemplate);
		ed->document()->setModified(false);
		updateTitle();
		resize(860, 720);
	}

	void updateTitle() {
		setWindowTitle("Notebook basic - " + (path.isEmpty() ? QString("untitled.jl") : QFileInfo(path).fileName()) + "[*]");
		setWindowModified(ed->document()->isModified());
	}

	// Give back the keys to the editor after the console's takeKeysBack (queued after its own).
	// When the cells showed a window of their own (an iview, a gsview: nbCellsShowedWindow,
	// 86_notebook.cpp) the notebook stays behind it, never buries it.
	void focusEditor() {
		QTimer::singleShot(0, this, [this]() {
			if (!nbCellsShowedWindow(this, winsBefore))
				activateWindow();
			ed->setFocus(Qt::OtherFocusReason);
		});
	}
	QSet<QWidget *> winsBefore;                // the top-level windows when the cell(s) started
	bool inRunAll = false;

	// Run one cell: its code goes into the console's input and is submitted as if typed.
	// False when the cell had nothing to run.
	bool runCellAt(int bn) {
		if (!con || con->busy) return false;
		if (nbbCellIsText(ed->document(), bn)) return false;     // text: nothing to run
		int first, last;
		nbbCellRange(ed->document(), bn, first, last);
		const QString code = nbbCellText(ed->document(), first, last);
		// Nothing to run: blank, or comments only (a header above the first marker, Pluto's
		// "Cell order" footer).
		bool any = false;
		for (const QString &l : code.split('\n')) {
			const QString t = l.trimmed();
			if (!t.isEmpty() && !t.startsWith('#')) { any = true; break; }
		}
		if (!any) return false;
		if (!inRunAll) winsBefore = nbTopWindows();
		con->setInput(code);
		hostCall("InteractiveGMT._nb_begin()");   // a GMT.jl figure -> the Figures pane (notebook.jl)
		con->submit(code);
		addFigures(nbReadFigures(hostCall("InteractiveGMT._nb_end()")));
		lastFailed = consoleShowsError();
		focusEditor();
		return true;
	}

	// A tool call to the host through the console's door (spelled InteractiveGMT.<fn>, so it is not a
	// typed command: no `ans`, no history). Returns what it printed; nothing of it goes to the console.
	QString hostCall(const char *cmd) {
		if (!g_juliaEval) return QString();
		static std::vector<char> buf(1 << 16);
		const int n = g_juliaEval(scn, cmd, buf.data(), (int)buf.size());
		const int len = qMin(n < 0 ? -n : n, (int)buf.size() - 1);
		return len > 0 ? QString::fromUtf8(buf.data(), len) : QString();
	}

	// The figures a cell just made go to the Figures pane: they REPLACE what it showed, except during Run
	// all, where every cell's figures are kept, in order (the pane is emptied when Run all starts). A cell
	// that made none leaves the pane as it was.
	void addFigures(std::vector<NbImage> add) {
		if (add.empty()) return;
		if (!inRunAll) figs.clear();
		for (NbImage &im : add) figs.push_back(std::move(im));
		showFigures();
	}
	void showFigures() {
		while (QLayoutItem *it = figLay->takeAt(0)) {
			if (it->widget()) it->widget()->deleteLater();
			delete it;
		}
		for (const NbImage &im : figs) {
			auto *f = new NbFig(im);
			f->dbl = [s = scn, im]() { nbOpenFigure(s, im); };
			figLay->addWidget(f);
		}
		figLay->addStretch(1);
		figArea->setVisible(!figs.empty());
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
		winsBefore = nbTopWindows();
		inRunAll = true;
		figs.clear();                             // Run all starts with an empty Figures pane
		showFigures();
		while (bn < d->blockCount()) {
			int first, last;
			nbbCellRange(d, bn, first, last);
			if (runCellAt(bn) && lastFailed) {
				QTextCursor c(d->findBlockByNumber(qMin(first, d->blockCount() - 1)));
				ed->setTextCursor(c);
				ed->ensureCursorVisible();
				statusBar()->showMessage(QString("Run all stopped: the cell at line %1 failed").arg(first + 1), 6000);
				break;
			}
			bn = qMax(last + 2, bn + 1);          // skip the next marker line
		}
		inRunAll = false;
		focusEditor();
	}

	// A new cell under the current one: a `# %%` line (code) or `# %% [markdown]` + `# ` (text), the
	// cursor on the line after it.
	void insertCell(bool text) {
		int first, last;
		nbbCellRange(ed->document(), ed->textCursor().blockNumber(), first, last);
		QTextBlock b = ed->document()->findBlockByNumber(qMax(last, 0));
		QTextCursor c(b);
		c.movePosition(QTextCursor::EndOfBlock);
		c.insertText(text ? "\n\n# %% [markdown]\n# " : "\n\n# %%\n");
		ed->setTextCursor(c);
		ed->ensureCursorVisible();
		ed->setFocus();
	}

	// Save / Don't Save / Cancel when the text has changes. True = go ahead.
	bool maybeSave() {
		if (!ed->document()->isModified()) return true;
		const auto r = QMessageBox::question(this, "Notebook basic",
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
			QMessageBox::warning(this, "Notebook basic", "Cannot read " + QDir::toNativeSeparators(fn));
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
			QMessageBox::warning(this, "Notebook basic", "Cannot write " + QDir::toNativeSeparators(fn));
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

static std::map<Scene *, NotebookBasicWin *> g_notebooksBasic;

// Tools > Notebook basic: this window's basic notebook — the SAME one when it exists (parked or not).
static void notebookBasicOpen(Scene *s) {
	auto it = g_notebooksBasic.find(s);
	if (it != g_notebooksBasic.end()) {
		it->second->unpark();
		return;
	}
	auto *nb = new NotebookBasicWin(s);
	g_notebooksBasic[s] = nb;
	parkOnMinimise(nb, [nb]() { nb->parkNow(); });   // the shared handler (50_scene.cpp)
	QObject::connect(nb, &QObject::destroyed, [s, nb]() {
		unparkTool(s, nb);                   // never leave a row pointing at a dead window (no-op if none)
		auto i = g_notebooksBasic.find(s);
		if (i != g_notebooksBasic.end() && i->second == nb) g_notebooksBasic.erase(i);
	});
	if (s && s->win) QObject::connect(s->win, &QObject::destroyed, nb, [nb]() {
		nb->reallyClose = true;
		nb->deleteLater();
	});
	nb->show();
	nb->ed->setFocus();
}
