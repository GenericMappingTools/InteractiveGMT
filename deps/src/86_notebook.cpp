// 86_notebook.cpp — the NOTEBOOK window (Tools > Notebook > Jupyter): a Jupyter-style notebook.
//
// A notebook is a STACK OF CELLS, each its own box: a CODE cell (Julia) with its OUTPUT right under it
// — what the cell printed, its value or its error, and every GMT.jl figure it made (`show=true`) as a
// picture — or a TEXT cell (markdown), shown rendered until it is double-clicked for editing.
// "In [n]:" beside a code cell counts the runs, as in Jupyter ("In [*]:" while it runs).
//
// FILES. Two formats, chosen by the extension:
//  - `.ipynb` — Jupyter's own (nbformat 4.5, Julia kernel). Text, code AND outputs (text, errors,
//    figures as PNG/JPEG) are kept, so a saved notebook opens with its results, here or in Jupyter.
//  - `.jl` — a plain Julia file cut into cells by marker lines: `# %%` code, `# %% [markdown]` text
//    (its lines prefixed with `# `), the VS Code / Jupytext percent format; Pluto's `# ╔═╡` markers are
//    read as code cells. The file stays valid Julia (`include` runs it whole). No outputs: a .jl file
//    has nowhere to keep them.
//
// RUNNING. A cell runs in Main through g_juliaEval — the ONE door the Julia console uses — with `fig`
// bound to the window the notebook was opened from, so `iview` & co. act on iGMT windows exactly as
// typed in the console. Around each cell, notebook.jl's `_nb_begin` / `_nb_end` route a classic GMT.jl
// figure (`show=true`) to the cell's output instead of the system viewer; double-clicking a figure
// opens it in an iGMT image window. A cell whose last line ends in `;` shows no value (Jupyter's rule).
// Keys in a cell: Shift+Enter runs it and moves on (a new cell after the last), Ctrl+Enter runs it and
// stays, Alt+Enter runs it and inserts a cell below, Ctrl+Shift+Enter runs every cell; Up/Down at the
// first/last line go to the cell above/below. On a TEXT cell, Shift+Enter (or Esc) renders it.
// Run all stops at the first cell that fails.
//
// Closing / minimising PARKS the window in the Scene Objects of its viewer window (the shared
// parkTool / parkOnMinimise, 50_scene.cpp), cells and outputs intact.

#include <QSyntaxHighlighter>
#include <QTextLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QTemporaryFile>
#include <QSet>

// Is `t` a cell marker line of a .jl notebook?
static bool nbIsMarker(const QString &t) {
	const QString s = t.trimmed();
	if (!s.startsWith('#')) return false;
	const QString r = s.mid(1).trimmed();
	return r.startsWith("%%") || r.startsWith(QString::fromUtf8("╔═╡"));
}

// Is `t` the marker of a TEXT cell? `# %% [markdown]` (percent format; `[md]` too).
static bool nbIsTextMarker(const QString &t) {
	if (!nbIsMarker(t)) return false;
	const QString s = t.toLower();
	return s.contains("[markdown]") || s.contains("[md]");
}

// The visible top-level windows now: what a notebook notes before it runs cells (popups, tooltips aside).
static QSet<QWidget *> nbTopWindows() {
	QSet<QWidget *> s;
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w->isVisible() && w->windowType() != Qt::Popup && w->windowType() != Qt::ToolTip)
			s.insert(w);
	return s;
}

// Did the cells just run put another window in front of the notebook `self` -- one they opened (iview,
// gsview(), an image) or brought forward? Then the notebook must NOT take the front back: activating
// itself buries that window, and the cell's result vanishes behind the notebook.
static bool nbCellsShowedWindow(QWidget *self, const QSet<QWidget *> &before) {
	QWidget *a = QApplication::activeWindow();
	if (a && a != self)
		return true;
	for (QWidget *w : nbTopWindows())
		if (w != self && !before.contains(w))
			return true;
	return false;
}

// Anything to run? Blank or comments only is not.
static bool nbHasCode(const QString &code) {
	for (const QString &l : code.split('\n')) {
		const QString t = l.trimmed();
		if (!t.isEmpty() && !t.startsWith('#')) return true;
	}
	return false;
}

// Does the cell's last code line end in `;`? Then its value is not shown (Jupyter / REPL rule).
static bool nbQuiet(const QString &code) {
	const QStringList ls = code.split('\n');
	for (int i = ls.size() - 1; i >= 0; --i) {
		const QString t = ls[i].trimmed();
		if (t.isEmpty() || t.startsWith('#')) continue;
		return t.endsWith(';');
	}
	return false;
}

static QString nbNewId() {
	return QString::number(QRandomGenerator::global()->generate64(), 16).right(8);
}

// Julia colouring: keywords, numbers, symbols, macros, strings ("..." and """...""" across lines),
// comments (# and #= =# across lines). Block state: 0 code, 1 inside #= =#, 2 inside """.
struct NbHighlighter : QSyntaxHighlighter {
	struct Rule { QRegularExpression re; QTextCharFormat fmt; };
	std::vector<Rule> rules;
	QTextCharFormat fComment, fString;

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
	}

protected:
	void highlightBlock(const QString &t) override {
		int st = previousBlockState() < 0 ? 0 : previousBlockState();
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

// Number of laid-out lines of a plain-text document (a wrapped paragraph counts each of its lines).
static int nbLineCount(QTextDocument *d) {
	int n = 0;
	for (QTextBlock b = d->begin(); b.isValid(); b = b.next())
		n += qMax(1, b.layout() ? b.layout()->lineCount() : 1);
	return qMax(1, n);
}

// Is the cursor of `ed` on its first (up) / last (down) visual line?
static bool nbAtEdge(QPlainTextEdit *ed, bool up) {
	const QTextCursor c = ed->textCursor();
	const QTextBlock b = c.block();
	const QTextLayout *l = b.layout();
	int line = 0, nl = 1;
	if (l && l->lineCount() > 0) {
		line = l->lineForTextPosition(c.positionInBlock()).lineNumber();
		nl = l->lineCount();
	}
	return up ? (b.blockNumber() == 0 && line <= 0) : (!b.next().isValid() && line >= nl - 1);
}

struct NbEdit;

// A code cell's left margin: its line numbers (Julia's errors quote them).
struct NbGutter : QWidget {
	NbEdit *ed;
	explicit NbGutter(NbEdit *e);
protected:
	void paintEvent(QPaintEvent *e) override;
};

// The editor of ONE cell: as tall as its text (the notebook scrolls, never a cell).
struct NbEdit : QPlainTextEdit {
	NbGutter *gutter = nullptr;                    // code cells only
	std::function<bool(QKeyEvent *)> keyHook;      // the notebook's cell keys; true = taken
	std::function<void()> focused;

	explicit NbEdit(bool code, QWidget *parent = nullptr) : QPlainTextEdit(parent) {
		QFont f(code ? "Consolas" : "Segoe UI", 10);
		if (code) f.setStyleHint(QFont::Monospace);
		setFont(f);
		setLineWrapMode(code ? QPlainTextEdit::NoWrap : QPlainTextEdit::WidgetWidth);
		setTabStopDistance(4 * fontMetrics().horizontalAdvance(' '));
		setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		if (code) {
			new NbHighlighter(document());
			gutter = new NbGutter(this);
			connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &, int) { gutter->update(); });
		}
		connect(this, &QPlainTextEdit::blockCountChanged, this, [this](int) { updateMargin(); fitHeight(); });
		connect(document(), &QTextDocument::contentsChanged, this, [this]() { fitHeight(); });
		connect(horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int) { fitHeight(); });
		updateMargin();
		fitHeight();
	}

	int gutterWidth() const {
		if (!gutter) return 0;
		const int digits = qMax(2, (int)QString::number(qMax(1, blockCount())).size());
		return 8 + fontMetrics().horizontalAdvance('9') * digits;
	}
	void updateMargin() {
		setViewportMargins(gutterWidth(), 0, 0, 0);
	}
	void fitHeight() {
		const int h = nbLineCount(document()) * fontMetrics().lineSpacing() + 2 * (int)document()->documentMargin()
		              + 2 * frameWidth() + 2 + (horizontalScrollBar()->maximum() > 0 ? horizontalScrollBar()->sizeHint().height() : 0);
		if (h != height()) setFixedHeight(h);
	}

	void paintGutter(QPaintEvent *e) {
		QPainter p(gutter);
		p.fillRect(e->rect(), QColor(245, 245, 245));
		p.setFont(font());
		p.setPen(QColor(150, 150, 150));
		const int w = gutter->width(), h = fontMetrics().height();
		for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
			const QRectF g = blockBoundingGeometry(b).translated(contentOffset());
			if (g.top() > e->rect().bottom()) break;
			if (!b.isVisible() || g.bottom() < e->rect().top()) continue;
			p.drawText(QRect(0, (int)g.top(), w - 4, h), Qt::AlignRight | Qt::AlignVCenter, QString::number(b.blockNumber() + 1));
		}
	}

protected:
	void resizeEvent(QResizeEvent *e) override {
		QPlainTextEdit::resizeEvent(e);
		if (gutter) {
			const QRect cr = contentsRect();
			gutter->setGeometry(cr.left(), cr.top(), gutterWidth(), cr.height());
		}
		if (!gutter) QTimer::singleShot(0, this, [this]() { fitHeight(); });   // a wrapped text re-flows
	}
	void focusInEvent(QFocusEvent *e) override {
		QPlainTextEdit::focusInEvent(e);
		if (focused) focused();
	}
	void wheelEvent(QWheelEvent *e) override {
		if (e->angleDelta().y() != 0) {          // the notebook scrolls
			e->ignore();
			return;
		}
		QPlainTextEdit::wheelEvent(e);
	}
	void keyPressEvent(QKeyEvent *e) override {
		if (keyHook && keyHook(e)) return;
		const int  k    = e->key();
		const auto mods = e->modifiers() & ~Qt::KeypadModifier;
		if ((k == Qt::Key_Return || k == Qt::Key_Enter) && mods == Qt::NoModifier && gutter) {
			const QString line = textCursor().block().text();   // keep the line's indentation
			int ind = 0;
			while (ind < line.size() && (line[ind] == ' ' || line[ind] == '\t')) ++ind;
			QPlainTextEdit::keyPressEvent(e);
			if (ind) insertPlainText(line.left(ind));
			return;
		}
		if (k == Qt::Key_Tab && mods == Qt::NoModifier && gutter) {
			insertPlainText("    ");
			return;
		}
		QPlainTextEdit::keyPressEvent(e);
	}
};

NbGutter::NbGutter(NbEdit *e) : QWidget(e), ed(e) {}
void NbGutter::paintEvent(QPaintEvent *e) { ed->paintGutter(e); }

// A text cell, rendered (Qt's own markdown: headings, emphasis, lists, tables, code, links, images).
struct NbMdView : QTextBrowser {
	std::function<void()> dbl, pressed;
	NbMdView() {
		setOpenExternalLinks(true);
		setFrameShape(QFrame::NoFrame);
		setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setFont(QFont("Segoe UI", 10));
		setStyleSheet("QTextBrowser { background: transparent; }");
	}
	void fit() {
		document()->setTextWidth(viewport()->width());
		const int h = qMax(24, (int)std::ceil(document()->size().height()) + 4);
		if (h != height()) setFixedHeight(h);
	}
protected:
	void resizeEvent(QResizeEvent *e) override {
		QTextBrowser::resizeEvent(e);
		fit();
	}
	void mouseDoubleClickEvent(QMouseEvent *) override { if (dbl) dbl(); }
	void mousePressEvent(QMouseEvent *e) override {
		QTextBrowser::mousePressEvent(e);
		if (pressed) pressed();
	}
	void wheelEvent(QWheelEvent *e) override { e->ignore(); }
};

// A cell's text output: as tall as its text up to a cap, then it scrolls (long outputs, as Jupyter).
struct NbOutText : QPlainTextEdit {
	NbOutText(const QString &t, bool err) {
		setReadOnly(true);
		setFont(QFont("Consolas", 9));
		setLineWrapMode(QPlainTextEdit::NoWrap);
		setFrameShape(QFrame::NoFrame);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		QPalette p = palette();
		p.setColor(QPalette::Base, err ? QColor(255, 236, 236) : QColor(250, 250, 250));
		p.setColor(QPalette::Text, err ? QColor(170, 0, 0) : QColor(20, 20, 20));
		setPalette(p);
		setPlainText(t);
		connect(horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int) { fit(); });
		fit();
	}
	void fit() {
		const int full = nbLineCount(document()) * fontMetrics().lineSpacing() + 2 * (int)document()->documentMargin() + 2
		                 + (horizontalScrollBar()->maximum() > 0 ? horizontalScrollBar()->sizeHint().height() : 0);
		const int h = qMin(full, 400);
		if (h != height()) setFixedHeight(h);
	}
protected:
	void wheelEvent(QWheelEvent *e) override {
		if (verticalScrollBar()->maximum() == 0 && e->angleDelta().y() != 0) {
			e->ignore();
			return;
		}
		QPlainTextEdit::wheelEvent(e);
	}
};

struct NbImage { QByteArray data; QString mime; };   // a figure: its file's bytes, image/png or image/jpeg

// A figure under its cell; double-click opens it in an iGMT window.
struct NbFig : QLabel {
	std::function<void()> dbl;
	NbFig(const NbImage &img) {
		QPixmap pm;
		pm.loadFromData(img.data);
		if (pm.width() > 820) pm = pm.scaledToWidth(820, Qt::SmoothTransformation);
		setPixmap(pm);
		setAlignment(Qt::AlignLeft | Qt::AlignTop);
		setToolTip("Double-click to open this figure in an iGMT window");
	}
protected:
	void mouseDoubleClickEvent(QMouseEvent *) override { if (dbl) dbl(); }
};

// The figures a cell made: `figList` is what notebook.jl's `_nb_end` printed, one PNG / JPEG file per
// line. Each file is read and removed (the figure lives in the notebook now). Both notebooks (Jupyter and
// Basic) take their figures through here.
static std::vector<NbImage> nbReadFigures(const QString &figList) {
	std::vector<NbImage> figs;
	for (const QString &p : figList.split('\n', Qt::SkipEmptyParts)) {
		QFile f(p.trimmed());
		if (!f.open(QIODevice::ReadOnly)) continue;
		const QString ext = QFileInfo(p.trimmed()).suffix().toLower();
		figs.push_back({f.readAll(), (ext == "jpg" || ext == "jpeg") ? QString("image/jpeg") : QString("image/png")});
		f.close();
		QFile::remove(p.trimmed());
	}
	return figs;
}

// A notebook figure into an iGMT image window (its double-click, in both notebooks): its bytes to a file
// the host reads (and removes), notebook.jl's `_nb_open_figure`.
static void nbOpenFigure(Scene *s, const NbImage &img) {
	if (!g_juliaEval) return;
	QTemporaryFile tf(QDir::tempPath() + "/igmt_nb_figure_XXXXXX" + (img.mime == "image/jpeg" ? ".jpg" : ".png"));
	tf.setAutoRemove(false);
	if (!tf.open()) return;
	tf.write(img.data);
	tf.close();
	QString p = QDir::fromNativeSeparators(tf.fileName());
	p.replace("\\", "\\\\").replace("\"", "\\\"").replace("$", "\\$");
	const QByteArray cmd = ("InteractiveGMT._nb_open_figure(\"" + p + "\")").toUtf8();
	char buf[1024];
	QApplication::setOverrideCursor(Qt::WaitCursor);
	g_juliaEval(s, cmd.constData(), buf, (int)sizeof(buf));
	QApplication::restoreOverrideCursor();
}

struct NotebookWin;

// ONE cell: [In [n]: ▶] [editor | rendered text, outputs under it] [▲ ▼ ✕]
struct NbCell : QFrame {
	NotebookWin *nb;
	bool    md;
	bool    noMarker = false;   // .jl: the text above the first marker (written back without a marker)
	QString marker;             // .jl: a code cell's own marker line (`# %% title`, Pluto's), kept on save
	QString id;                 // .ipynb cell id, kept on save
	int     execCount = 0;      // 0 = not run
	QString outText;
	bool    outErr = false;
	std::vector<NbImage> figs;
	bool    editing = true;     // a text cell: raw markdown on show (else rendered)

	QLabel      *prompt = nullptr;
	QToolButton *bRun = nullptr, *bUp = nullptr, *bDown = nullptr, *bDel = nullptr;
	NbEdit      *ed = nullptr;
	NbMdView    *view = nullptr;
	QWidget     *outBox = nullptr;
	QVBoxLayout *outLay = nullptr;

	NbCell(NotebookWin *w, bool markdown, const QString &src) : nb(w), md(markdown) {
		setObjectName("nbcell");
		setFocusPolicy(Qt::ClickFocus);          // a rendered text cell takes the keys (Enter edits it)
		id = nbNewId();
		auto *h = new QHBoxLayout(this);
		h->setContentsMargins(4, 4, 2, 4);
		h->setSpacing(4);
		auto *left = new QVBoxLayout;
		left->setSpacing(0);
		prompt = new QLabel;
		prompt->setFont(QFont("Consolas", 9));
		prompt->setFixedWidth(62);
		prompt->setAlignment(Qt::AlignRight | Qt::AlignTop);
		prompt->setStyleSheet("color: rgb(48,63,159);");
		left->addWidget(prompt);
		bRun = new QToolButton;
		bRun->setText(QString::fromUtf8("▶"));
		bRun->setAutoRaise(true);
		bRun->setToolTip("Run this cell (Ctrl+Enter; Shift+Enter runs it and moves on)");
		bRun->setVisible(!md);
		left->addWidget(bRun, 0, Qt::AlignRight);
		left->addStretch();
		h->addLayout(left);
		auto *mid = new QVBoxLayout;
		mid->setSpacing(4);
		ed = new NbEdit(!md);
		ed->setPlainText(src);
		mid->addWidget(ed);
		if (md) {
			view = new NbMdView;
			mid->addWidget(view);
		}
		outBox = new QWidget;
		outLay = new QVBoxLayout(outBox);
		outLay->setContentsMargins(0, 0, 0, 0);
		outLay->setSpacing(4);
		outBox->hide();
		mid->addWidget(outBox);
		h->addLayout(mid, 1);
		auto *right = new QVBoxLayout;
		right->setSpacing(0);
		auto tb = [&](const char *t, const char *tip) {
			auto *b = new QToolButton;
			b->setText(QString::fromUtf8(t));
			b->setAutoRaise(true);
			b->setToolTip(tip);
			right->addWidget(b);
			return b;
		};
		bUp   = tb("▲", "Move this cell up");
		bDown = tb("▼", "Move this cell down");
		bDel  = tb("✕", "Delete this cell");
		right->addStretch();
		h->addLayout(right);
		editing = !md || src.trimmed().isEmpty();
		setPrompt();
		setSelected(false);
	}

	void setPrompt(bool running = false) {
		if (md) {
			prompt->clear();
			return;
		}
		prompt->setText(running ? QString("In [*]:") : execCount > 0 ? QString("In [%1]:").arg(execCount) : QString("In [ ]:"));
	}
	void setSelected(bool on) {
		setStyleSheet(on ? "QFrame#nbcell { border-left: 4px solid rgb(66,133,244); background: rgb(246,249,255); }"
		                 : "QFrame#nbcell { border-left: 4px solid transparent; }");
	}

	// A text cell: raw (editing) or rendered. `searchDir`: where its relative image paths resolve.
	void setEditing(bool e, const QString &searchDir) {
		editing = e || !md;
		if (!md) return;
		if (!editing) {
			view->setSearchPaths(searchDir.isEmpty() ? QStringList() : QStringList{searchDir});
			const QString src = ed->toPlainText();
			if (src.trimmed().isEmpty()) view->setHtml("<i style='color:gray'>Empty text cell: double-click to edit</i>");
			else view->setMarkdown(src);
			view->fit();
		}
		ed->setVisible(editing);
		view->setVisible(!editing);
		if (!editing) QTimer::singleShot(0, view, [v = view]() { v->fit(); });
	}

	void clearOutput() {
		outText.clear();
		outErr = false;
		figs.clear();
		showOutput();
	}
	void showOutput();

protected:
	void keyPressEvent(QKeyEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
};

static const char *kNbTemplateMd =
	"# Notebook\n"
	"A **text** cell (this one): double-click it to edit its markdown, Shift+Enter shows it rendered again.\n\n"
	"A **code** cell runs in Julia, and what it prints, returns or draws appears under it:\n"
	"- **Shift+Enter** runs it and moves on, **Ctrl+Enter** runs it and stays, **Alt+Enter** runs it and adds a cell below\n"
	"- **Ctrl+Shift+Enter** runs every cell, top to bottom\n\n"
	"`fig` is the window this notebook was opened from. A GMT.jl figure made with `show=true` appears under "
	"its cell: double-click it to open it in an iGMT window. A line ending in `;` shows no value.\n\n"
	"Save as **.ipynb** to keep the outputs (Jupyter opens it too), or as **.jl** for a plain Julia file.";

struct NotebookWin : QMainWindow {
	Scene       *scn = nullptr;
	QScrollArea *area = nullptr;
	QWidget     *page = nullptr;
	QVBoxLayout *col = nullptr;
	QComboBox   *cboType = nullptr;
	std::vector<NbCell *> cells;
	int     cur = -1;
	int     execCount = 0;             // Jupyter's counter: every run of any cell takes the next number
	QString path;
	QJsonObject nbMeta;                // an opened .ipynb's notebook metadata, kept on save
	bool dirty = false;
	bool running = false;
	bool lastFailed = false;
	bool parked = false;
	bool reallyClose = false;          // the parked row's Delete: the one close that is not a park

	NotebookWin(Scene *s) : QMainWindow(nullptr), scn(s) {
		setWindowIcon(appIcon());
		page = new QWidget;
		page->setAutoFillBackground(true);
		QPalette pp = page->palette();
		pp.setColor(QPalette::Window, Qt::white);
		page->setPalette(pp);
		col = new QVBoxLayout(page);
		col->setContentsMargins(6, 6, 10, 6);
		col->setSpacing(2);
		col->addStretch(1);
		area = new QScrollArea;
		area->setWidgetResizable(true);
		area->setWidget(page);
		setCentralWidget(area);

		QToolBar *tb = addToolBar("Notebook");
		tb->setMovable(false);
		QAction *aNew  = tb->addAction("New",      [this]() { newFile(); });
		QAction *aOpen = tb->addAction("Open...",  [this]() { openFile(); });
		QAction *aSave = tb->addAction("Save",     [this]() { save(); });
		tb->addAction("Save As...", [this]() { saveAs(); });
		tb->addSeparator();
		QAction *aRun = tb->addAction(QString::fromUtf8("▶ Run"), [this]() { runAdvance(cur, 0); });
		QAction *aAll = tb->addAction(QString::fromUtf8("▶▶ Run all"), [this]() { runAll(); });
		QAction *aClr = tb->addAction("Clear outputs", [this]() { clearOutputs(); });
		tb->addSeparator();
		QAction *aCode = tb->addAction("+ Code", [this]() { addBelow(false); });
		QAction *aText = tb->addAction("+ Text", [this]() { addBelow(true); });
		cboType = new QComboBox;
		cboType->addItems({"Code", "Markdown"});
		cboType->setToolTip("The selected cell's type: Julia code, or markdown text");
		tb->addWidget(cboType);
		connect(cboType, QOverload<int>::of(&QComboBox::activated), this, [this](int i) { setType(cur, i == 1); });
		aNew->setShortcut(QKeySequence::New);
		aOpen->setShortcut(QKeySequence::Open);
		aSave->setShortcut(QKeySequence::Save);
		aNew->setToolTip("New notebook (Ctrl+N)");
		aOpen->setToolTip("Open a notebook: Jupyter .ipynb or a .jl cut into # %% cells (Ctrl+O)");
		aSave->setToolTip("Save (Ctrl+S)");
		aRun->setToolTip("Run the selected cell and move to the next (Shift+Enter)");
		aAll->setToolTip("Run every cell, top to bottom; stops at the first that fails (Ctrl+Shift+Enter)");
		aClr->setToolTip("Remove every cell's output");
		aCode->setToolTip("Insert a code cell below the selected one");
		aText->setToolTip("Insert a text (markdown) cell below the selected one");

		statusBar();
		setTemplate();
		resize(900, 760);
	}

	int indexOf(NbCell *c) const {
		auto it = std::find(cells.begin(), cells.end(), c);
		return it == cells.end() ? -1 : (int)(it - cells.begin());
	}
	QString searchDir() const { return path.isEmpty() ? QString() : QFileInfo(path).absolutePath(); }

	void updateTitle() {
		setWindowTitle("Notebook - " + (path.isEmpty() ? QString("untitled.ipynb") : QFileInfo(path).fileName()) + "[*]");
		setWindowModified(dirty);
	}
	void markDirty() {
		if (dirty) return;
		dirty = true;
		setWindowModified(true);
	}
	void setClean() {
		dirty = false;
		setWindowModified(false);
	}

	// A new cell at `at`, wired to this window.
	NbCell *makeCell(int at, bool md, const QString &src) {
		auto *c = new NbCell(this, md, src);
		c->ed->focused = [this, c]() { select(indexOf(c)); };
		c->ed->keyHook = [this, c](QKeyEvent *e) { return cellKey(c, e); };
		if (c->view) {
			c->view->dbl = [this, c]() {
				c->setEditing(true, searchDir());
				focusCell(indexOf(c), false);
			};
			c->view->pressed = [this, c]() {
				select(indexOf(c));
				c->setFocus();
			};
		}
		connect(c->bRun,  &QToolButton::clicked, this, [this, c]() { runAdvance(indexOf(c), 1); });
		connect(c->bUp,   &QToolButton::clicked, this, [this, c]() { moveCell(indexOf(c), -1); });
		connect(c->bDown, &QToolButton::clicked, this, [this, c]() { moveCell(indexOf(c), +1); });
		connect(c->bDel,  &QToolButton::clicked, this, [this, c]() { removeCell(indexOf(c)); });
		connect(c->ed->document(), &QTextDocument::contentsChanged, this, [this]() { markDirty(); });
		at = qBound(0, at, (int)cells.size());
		col->insertWidget(at, c);
		cells.insert(cells.begin() + at, c);
		c->setEditing(c->editing, searchDir());
		if (cur >= at && cur >= 0 && (int)cells.size() > 1) ++cur;   // the selection stays on its cell
		return c;
	}

	void clearCells() {
		for (NbCell *c : cells) {
			col->removeWidget(c);
			delete c;
		}
		cells.clear();
		cur = -1;
	}

	void select(int i) {
		if (i < 0 || i >= (int)cells.size()) return;
		if (cur >= 0 && cur < (int)cells.size() && cur != i) cells[cur]->setSelected(false);
		cur = i;
		cells[i]->setSelected(true);
		QSignalBlocker b(cboType);
		cboType->setCurrentIndex(cells[i]->md ? 1 : 0);
	}

	// Put the keys in cell `i` (cursor at its start, or its end), scrolled into view.
	void focusCell(int i, bool atEnd) {
		if (i < 0 || i >= (int)cells.size()) return;
		select(i);
		NbCell *c = cells[i];
		area->ensureWidgetVisible(c, 0, 30);
		if (c->md && !c->editing) {
			c->setFocus(Qt::OtherFocusReason);
			return;
		}
		c->ed->setFocus(Qt::OtherFocusReason);
		QTextCursor t = c->ed->textCursor();
		t.movePosition(atEnd ? QTextCursor::End : QTextCursor::Start);
		c->ed->setTextCursor(t);
	}
	// The same, after whatever a cell's code did to the focus (a window it opened) has settled. When the
	// cells showed a window of their own (nbCellsShowedWindow) the notebook stays behind it: the cell is
	// selected, but the window is not activated.
	QSet<QWidget *> winsBefore;                // the top-level windows when the user ran the cell(s)
	void noteWindows() { winsBefore = nbTopWindows(); }
	void focusCellLater(int i) {
		QTimer::singleShot(0, this, [this, i]() {
			if (!nbCellsShowedWindow(this, winsBefore))
				activateWindow();
			focusCell(i, false);
		});
	}

	// The notebook's cell keys, asked first by every cell editor (and a rendered text cell).
	bool cellKey(NbCell *c, QKeyEvent *e) {
		const int  i = indexOf(c);
		const int  k = e->key();
		const auto m = e->modifiers() & ~Qt::KeypadModifier;
		if (k == Qt::Key_Return || k == Qt::Key_Enter) {
			if (m == (Qt::ControlModifier | Qt::ShiftModifier)) { runAll(); return true; }
			if (m == Qt::ShiftModifier)   { runAdvance(i, 0); return true; }
			if (m == Qt::ControlModifier) { runAdvance(i, 1); return true; }
			if (m == Qt::AltModifier)     { runAdvance(i, 2); return true; }
			return false;
		}
		if (m == Qt::NoModifier && (k == Qt::Key_Up || k == Qt::Key_Down)) {
			const bool up = k == Qt::Key_Up;
			const bool rendered = c->md && !c->editing;
			if ((rendered || nbAtEdge(c->ed, up)) && i + (up ? -1 : 1) >= 0 && i + (up ? -1 : 1) < (int)cells.size()) {
				focusCell(i + (up ? -1 : 1), up);
				return true;
			}
			return false;
		}
		if (k == Qt::Key_Escape && c->md && c->editing) {
			c->setEditing(false, searchDir());
			c->setFocus(Qt::OtherFocusReason);
			return true;
		}
		return false;
	}

	void addBelow(bool md) {
		const int at = cur < 0 ? (int)cells.size() : cur + 1;
		makeCell(at, md, "");
		markDirty();
		focusCell(at, false);
	}

	void removeCell(int i) {
		if (i < 0 || i >= (int)cells.size()) return;
		NbCell *c = cells[i];
		cells.erase(cells.begin() + i);
		col->removeWidget(c);
		c->deleteLater();
		cur = -1;
		if (cells.empty()) makeCell(0, false, "");
		markDirty();
		focusCell(qMin(i, (int)cells.size() - 1), false);
	}

	void moveCell(int i, int d) {
		const int j = i + d;
		if (i < 0 || j < 0 || j >= (int)cells.size()) return;
		NbCell *c = cells[i];
		col->removeWidget(c);
		col->insertWidget(j, c);
		std::swap(cells[i], cells[j]);
		cur = j;
		select(j);
		area->ensureWidgetVisible(c, 0, 30);
		markDirty();
	}

	// Code <-> markdown: the cell is rebuilt with the same text (its output goes, as in Jupyter).
	void setType(int i, bool md) {
		if (i < 0 || i >= (int)cells.size() || cells[i]->md == md) return;
		const QString src = cells[i]->ed->toPlainText();
		NbCell *old = cells[i];
		cells.erase(cells.begin() + i);
		col->removeWidget(old);
		old->deleteLater();
		cur = -1;
		NbCell *c = makeCell(i, md, src);
		if (md) c->setEditing(false, searchDir());
		markDirty();
		focusCell(i, false);
	}

	// A host call through the console's door (spelled InteractiveGMT.<fn>, so it is not a typed command:
	// no `ans`, no history). Returns what it printed.
	QString hostCall(const QString &cmd) {
		if (!g_juliaEval) return QString();
		static std::vector<char> buf(1 << 16);
		const QByteArray c = cmd.toUtf8();
		const int n = g_juliaEval(scn, c.constData(), buf.data(), (int)buf.size());
		const int len = qMin(n < 0 ? -n : n, (int)buf.size() - 1);
		return len > 0 ? QString::fromUtf8(buf.data(), len) : QString();
	}

	// Run cell `i`: a code cell's code goes to Julia, its output replaces the old one; a text cell is
	// rendered. False when nothing ran (text cell, nothing but comments, or a cell already running).
	bool runCell(int i) {
		if (i < 0 || i >= (int)cells.size()) return false;
		NbCell *c = cells[i];
		if (c->md) {
			c->setEditing(false, searchDir());
			return false;
		}
		const QString code = c->ed->toPlainText();
		if (!nbHasCode(code) || running || !g_juliaEval) return false;
		running = true;
		c->clearOutput();
		c->setPrompt(true);
		c->prompt->repaint();                     // "In [*]:" on screen before the UI thread is Julia's
		QApplication::setOverrideCursor(Qt::WaitCursor);
		hostCall("InteractiveGMT._nb_begin()");  // a GMT.jl figure -> this cell's output (notebook.jl)
		const QByteArray run = (nbQuiet(code) ? code + "\nnothing" : code).toUtf8();
		static std::vector<char> buf(1 << 20);   // 1 MB: a cell may print a lot
		// _console_eval returns the byte count; NEGATIVE flags a Julia error (still |n| bytes of text).
		const int n = g_juliaEval(scn, run.constData(), buf.data(), (int)buf.size());
		const QString figList = hostCall("InteractiveGMT._nb_end()");
		QApplication::restoreOverrideCursor();
		running = false;
		const int len = qMin(n < 0 ? -n : n, (int)buf.size() - 1);
		QString out = len > 0 ? QString::fromUtf8(buf.data(), len) : QString();
		while (out.endsWith('\n')) out.chop(1);
		std::vector<NbImage> figs = nbReadFigures(figList);   // the figures' copies live in the cell now
		c->execCount = ++execCount;
		c->outText = out;
		c->outErr = n < 0;
		c->figs = std::move(figs);
		c->setPrompt();
		c->showOutput();
		lastFailed = n < 0;
		markDirty();
		return true;
	}

	// `mode`: 0 run and go to the next cell (a new one after the last), 1 run and stay, 2 run and insert
	// a cell below.
	void runAdvance(int i, int mode) {
		if (i < 0 || i >= (int)cells.size() || running) return;
		noteWindows();
		runCell(i);
		if (indexOf(cells[i]) < 0) return;
		if (mode == 1) {
			focusCellLater(i);
			return;
		}
		if (mode == 2 || i + 1 >= (int)cells.size()) makeCell(i + 1, false, "");
		focusCellLater(i + 1);
	}

	// Every cell, top to bottom; stops at the first that fails, selected.
	void runAll() {
		if (running) return;
		noteWindows();
		const int n = (int)cells.size();
		for (int i = 0; i < n && i < (int)cells.size(); ++i) {
			statusBar()->showMessage(QString("Running cell %1 of %2...").arg(i + 1).arg(n));
			statusBar()->repaint();
			select(i);
			area->ensureWidgetVisible(cells[i], 0, 30);
			if (runCell(i) && lastFailed) {
				statusBar()->showMessage(QString("Run all stopped: cell %1 failed").arg(i + 1), 8000);
				focusCellLater(i);
				return;
			}
		}
		statusBar()->showMessage("Ran every cell", 4000);
		if (!cells.empty()) focusCellLater((int)cells.size() - 1);
	}

	void clearOutputs() {
		for (NbCell *c : cells) {
			c->clearOutput();
			c->execCount = 0;
			c->setPrompt();
		}
		markDirty();
	}

	// A figure into an iGMT image window: its bytes to a file the host reads (and removes).
	void openFigure(const NbImage &img) { nbOpenFigure(scn, img); }

	// ---------- files ----------

	void setTemplate() {
		clearCells();
		makeCell(0, true, kNbTemplateMd);
		makeCell(1, false, "G = peaks();");
		makeCell(2, false, "iview(G)");
		makeCell(3, false, "coast(region=:global, proj=:Robinson, land=:tan, show=true)");
		nbMeta = QJsonObject();
		path.clear();
		setClean();
		updateTitle();
		focusCell(1, false);
	}

	// A .jl cut into cells by its marker lines.
	void fromJl(const QString &text) {
		clearCells();
		QStringList cur;
		bool md = false, started = false;
		QString marker;
		auto flush = [&]() {
			while (!cur.isEmpty() && cur.last().trimmed().isEmpty()) cur.removeLast();
			while (!cur.isEmpty() && cur.first().trimmed().isEmpty()) cur.removeFirst();
			if (!started && cur.isEmpty()) return;   // nothing above the first marker
			QStringList src;
			for (const QString &l : cur) {
				if (!md) { src << l; continue; }
				QString t = l;                       // `# text` -> `text`, `#` -> ``
				int p = 0;
				while (p < t.size() && t[p].isSpace()) ++p;
				if (p < t.size() && t[p] == '#') {
					t = t.mid(p + 1);
					if (t.startsWith(' ')) t = t.mid(1);
				}
				src << t;
			}
			NbCell *c = makeCell((int)cells.size(), md, src.join('\n'));
			c->noMarker = !started;
			c->marker = marker;
		};
		for (const QString &l : text.split('\n')) {
			if (nbIsMarker(l)) {
				flush();
				cur.clear();
				started = true;
				md = nbIsTextMarker(l);
				marker = md ? QString() : l.trimmed();
				continue;
			}
			cur << l;
		}
		flush();
		if (cells.empty()) makeCell(0, false, "");
	}

	QString toJl() const {
		QStringList parts;
		for (const NbCell *c : cells) {
			const QString src = c->ed->toPlainText();
			QString s;
			if (c->md) {
				s = "# %% [markdown]\n";
				for (const QString &l : src.split('\n')) s += l.isEmpty() ? QString("#\n") : "# " + l + "\n";
			}
			else if (c->noMarker && c == cells.front())
				s = src + "\n";
			else
				s = (c->marker.isEmpty() ? QString("# %%") : c->marker) + "\n" + src + "\n";
			parts << s;
		}
		return parts.join("\n");
	}

	static QString jsonText(const QJsonValue &v) {   // nbformat's multiline string: a string or a list of lines
		if (v.isString()) return v.toString();
		QString s;
		for (const QJsonValue &x : v.toArray()) s += x.toString();
		return s;
	}
	static QJsonArray jsonLines(const QString &t) {
		QJsonArray a;
		const QStringList ls = t.split('\n');
		for (int i = 0; i < ls.size(); ++i) {
			if (i == ls.size() - 1 && ls[i].isEmpty()) break;
			a.append(i < ls.size() - 1 ? ls[i] + "\n" : ls[i]);
		}
		return a;
	}

	bool fromIpynb(const QByteArray &bytes, QString &err) {
		QJsonParseError pe;
		const QJsonDocument doc = QJsonDocument::fromJson(bytes, &pe);
		if (doc.isNull() || !doc.isObject()) {
			err = "not a Jupyter notebook (" + pe.errorString() + ")";
			return false;
		}
		const QJsonObject nb = doc.object();
		if (!nb.contains("cells")) {
			err = "not a Jupyter notebook (no cells; nbformat 4 is read)";
			return false;
		}
		clearCells();
		nbMeta = nb.value("metadata").toObject();
		static const QRegularExpression ansi("\x1b\\[[0-9;]*[A-Za-z]");
		for (const QJsonValue &cv : nb.value("cells").toArray()) {
			const QJsonObject co = cv.toObject();
			const QString type = co.value("cell_type").toString();
			NbCell *c = makeCell((int)cells.size(), type != "code", jsonText(co.value("source")));
			if (co.contains("id")) c->id = co.value("id").toString();
			if (type != "code") continue;
			c->execCount = co.value("execution_count").toInt(0);
			execCount = qMax(execCount, c->execCount);
			QStringList txt;
			for (const QJsonValue &ov : co.value("outputs").toArray()) {
				const QJsonObject o = ov.toObject();
				const QString ot = o.value("output_type").toString();
				if (ot == "stream") txt << jsonText(o.value("text"));
				else if (ot == "error") {
					c->outErr = true;
					QStringList tb;
					for (const QJsonValue &x : o.value("traceback").toArray()) tb << x.toString();
					QString e = tb.isEmpty() ? o.value("ename").toString() + ": " + o.value("evalue").toString() : tb.join('\n');
					txt << e.remove(ansi);
				}
				else if (ot == "execute_result" || ot == "display_data") {
					const QJsonObject d = o.value("data").toObject();
					if (d.contains("image/png"))
						c->figs.push_back({QByteArray::fromBase64(jsonText(d.value("image/png")).toLatin1()), "image/png"});
					else if (d.contains("image/jpeg"))
						c->figs.push_back({QByteArray::fromBase64(jsonText(d.value("image/jpeg")).toLatin1()), "image/jpeg"});
					else if (d.contains("text/plain"))
						txt << jsonText(d.value("text/plain"));
				}
			}
			for (QString &t : txt) while (t.endsWith('\n')) t.chop(1);
			c->outText = txt.join('\n');
			c->setPrompt();
			c->showOutput();
		}
		if (cells.empty()) makeCell(0, false, "");
		const QString lang = nbMeta.value("kernelspec").toObject().value("language").toString();
		if (!lang.isEmpty() && lang.toLower() != "julia")
			statusBar()->showMessage("This notebook was written for " + lang + ": its cells run here as Julia", 10000);
		return true;
	}

	QByteArray toIpynb() {
		QString ver = hostCall("InteractiveGMT._nb_kernel()").trimmed();   // "1.14.0"
		if (ver.isEmpty()) ver = "1";
		const QString mm = ver.section('.', 0, 1);
		QJsonObject meta = nbMeta;
		meta["kernelspec"] = QJsonObject{{"display_name", "Julia " + mm}, {"language", "julia"}, {"name", "julia-" + mm}};
		meta["language_info"] = QJsonObject{{"name", "julia"}, {"version", ver}, {"file_extension", ".jl"},
		                                    {"mimetype", "application/julia"}};
		QJsonArray ca;
		for (const NbCell *c : cells) {
			QJsonObject co;
			co["id"] = c->id;
			co["cell_type"] = c->md ? "markdown" : "code";
			co["metadata"] = QJsonObject();
			co["source"] = jsonLines(c->ed->toPlainText());
			if (!c->md) {
				co["execution_count"] = c->execCount > 0 ? QJsonValue(c->execCount) : QJsonValue();
				QJsonArray outs;
				if (!c->outText.isEmpty()) {
					if (c->outErr) {
						const QString first = c->outText.section('\n', 0, 0);
						const int colon = first.indexOf(':');
						QJsonArray tb;
						for (const QString &l : c->outText.split('\n')) tb.append(l);
						outs.append(QJsonObject{{"output_type", "error"},
						                        {"ename", colon > 0 ? first.left(colon).trimmed() : QString("Error")},
						                        {"evalue", colon > 0 ? first.mid(colon + 1).trimmed() : first},
						                        {"traceback", tb}});
					}
					else
						outs.append(QJsonObject{{"output_type", "stream"}, {"name", "stdout"},
						                        {"text", jsonLines(c->outText + "\n")}});
				}
				for (const NbImage &im : c->figs)
					outs.append(QJsonObject{{"output_type", "display_data"}, {"metadata", QJsonObject()},
					                        {"data", QJsonObject{{im.mime, QString::fromLatin1(im.data.toBase64())},
					                                             {"text/plain", "<figure>"}}}});
				co["outputs"] = outs;
			}
			ca.append(co);
		}
		QJsonObject nb{{"cells", ca}, {"metadata", meta}, {"nbformat", 4}, {"nbformat_minor", 5}};
		return QJsonDocument(nb).toJson(QJsonDocument::Indented);
	}

	static bool isIpynb(const QString &fn) { return QFileInfo(fn).suffix().toLower() == "ipynb"; }

	// Save / Don't Save / Cancel when there are changes. True = go ahead.
	bool maybeSave() {
		if (!dirty) return true;
		const auto r = QMessageBox::question(this, "Notebook",
		                                     "Save the changes to " + (path.isEmpty() ? QString("untitled.ipynb") : QFileInfo(path).fileName()) + "?",
		                                     QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
		if (r == QMessageBox::Save) return save();
		return r == QMessageBox::Discard;
	}

	void newFile() {
		if (!maybeSave()) return;
		clearCells();
		nbMeta = QJsonObject();
		path.clear();
		makeCell(0, false, "");
		setClean();
		updateTitle();
		focusCell(0, false);
	}

	bool loadFile(const QString &fn, bool quiet = false) {
		QFile f(fn);
		if (!f.open(QIODevice::ReadOnly)) {
			if (!quiet) QMessageBox::warning(this, "Notebook", "Cannot read " + QDir::toNativeSeparators(fn));
			return false;
		}
		const QByteArray bytes = f.readAll();
		f.close();
		const QString keep = path;
		path = fn;                                   // text cells resolve their images next to the file
		if (isIpynb(fn)) {
			QString err;
			if (!fromIpynb(bytes, err)) {
				path = keep;
				if (!quiet) QMessageBox::warning(this, "Notebook", QDir::toNativeSeparators(fn) + ": " + err);
				return false;
			}
		}
		else {
			QString t = QString::fromUtf8(bytes);
			t.replace("\r\n", "\n");
			nbMeta = QJsonObject();
			fromJl(t);
		}
		setClean();
		updateTitle();
		focusCell(0, false);
		return true;
	}

	void openFile() {
		if (!maybeSave()) return;
		const QString fn = QFileDialog::getOpenFileName(this, "Open notebook", prefStartDir(),
		                                                "Notebooks (*.ipynb *.jl);;Jupyter notebooks (*.ipynb);;"
		                                                "Julia notebooks (*.jl);;All files (*)");
		if (fn.isEmpty()) return;
		rememberStartDir(fn);
		loadFile(fn);
	}

	bool writeTo(const QString &fn, bool quiet = false) {
		const QByteArray bytes = isIpynb(fn) ? toIpynb() : toJl().toUtf8();
		QFile f(fn);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			if (!quiet) QMessageBox::warning(this, "Notebook", "Cannot write " + QDir::toNativeSeparators(fn));
			return false;
		}
		f.write(bytes);
		f.close();
		path = fn;
		setClean();
		updateTitle();
		bool outs = false;
		for (const NbCell *c : cells) if (!c->outText.isEmpty() || !c->figs.empty()) outs = true;
		statusBar()->showMessage("Saved " + QDir::toNativeSeparators(fn) +
		                         (!isIpynb(fn) && outs ? "  (a .jl keeps no outputs: save as .ipynb to keep them)" : ""), 8000);
		return true;
	}

	bool save() {
		return path.isEmpty() ? saveAs() : writeTo(path);
	}

	bool saveAs() {
		QString sel = (!path.isEmpty() && !isIpynb(path)) ? QString("Julia notebooks (*.jl)") : QString("Jupyter notebooks (*.ipynb)");
		QString fn = QFileDialog::getSaveFileName(this, "Save notebook",
		                                          path.isEmpty() ? prefStartDir("notebook.ipynb") : path,
		                                          "Jupyter notebooks (*.ipynb);;Julia notebooks (*.jl)", &sel);
		if (fn.isEmpty()) return false;
		if (QFileInfo(fn).suffix().isEmpty()) fn += sel.contains(".jl") ? ".jl" : ".ipynb";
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

void NbCell::showOutput() {
	while (QLayoutItem *it = outLay->takeAt(0)) {
		if (it->widget()) it->widget()->deleteLater();
		delete it;
	}
	if (!outText.isEmpty()) outLay->addWidget(new NbOutText(outText, outErr));
	for (const NbImage &im : figs) {
		auto *f = new NbFig(im);
		NbImage copy = im;
		f->dbl = [w = nb, copy]() { w->openFigure(copy); };
		outLay->addWidget(f);
	}
	outBox->setVisible(!outText.isEmpty() || !figs.empty());
}

void NbCell::keyPressEvent(QKeyEvent *e) {
	if (nb->cellKey(this, e)) return;
	const int k = e->key();
	if (md && !editing && (k == Qt::Key_Return || k == Qt::Key_Enter)) {   // Enter on a rendered text cell edits it
		setEditing(true, nb->searchDir());
		nb->focusCell(nb->indexOf(this), false);
		return;
	}
	QFrame::keyPressEvent(e);
}

void NbCell::mousePressEvent(QMouseEvent *e) {
	nb->select(nb->indexOf(this));
	if (md && !editing) setFocus(Qt::MouseFocusReason);
	QFrame::mousePressEvent(e);
}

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
	nb->focusCell(nb->cur < 0 ? 0 : nb->cur, false);
}
