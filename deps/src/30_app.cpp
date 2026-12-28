// (Julia) pumps the loop via gmtvtk_process_events so the REPL stays interactive.
#include "_app_icon.h"               // embedded iGMT icon bytes (kAppIconPng / kAppIconPngLen)
static QApplication *g_app = nullptr;
static int           g_openWindows = 0;
static vtkRenderWindow *g_lastRW = nullptr;   // most-recent window, for gmtvtk_save_png
static Scene *g_lastScene = nullptr;   // most-recent scene, for gmtvtk_add_overlay
static QProgressDialog *g_progress = nullptr;  // progress dialog for long operations (Okada multi-patch)
// A SECOND DISPLAY of that same progress, never a second source of it: a bar living inside a tool
// (the Aquamoto Benchs tab) that wants the run's advance shown in place. Every gmtvtk_progress_*
// entry point updates it alongside g_progress, so the two can never disagree; a tool registers its
// bar for the length of its run and clears it afterwards. QPointer: the tool may be destroyed first.
static QPointer<QProgressBar> g_progressMirror;

// The ONE place that constructs this app's persistent settings store (prefs/dirMRU, Recent Files):
// ~/.gmt/iGMT.ini — the SAME ~/.gmt directory GMT.jl already reads/writes. NEVER the Windows registry
// (QSettings(organization, application), the 2-arg convenience constructor, is hardcoded to
// QSettings::NativeFormat — registry on Windows — so it must never be used anywhere in this codebase;
// always go through this explicit-fileName constructor instead).
static QSettings igmtSettings() {
	const QString dir = QDir::homePath() + "/.gmt";
	QDir().mkpath(dir);
	return QSettings(dir + "/iGMT.ini", QSettings::IniFormat);
}

// ============================================================================================
// Default directory (Preferences > Default directory). Every file-open / file-save dialog starts
// here, so a session keeps working out of the user's chosen folder. The value is the head of an
// MRU list (prefs/dirMRU in QSettings) so recently used directories persist and are offered in the
// Preferences combo. prefStartDir() seeds a dialog's start path; rememberStartDir() pushes the
// directory of a just-chosen file to the front of the MRU after a successful pick.
// ============================================================================================
// A path in a temp/scratch directory has no business being REMEMBERED — not in Recent Files, not as
// the default directory. It is gone (or meaningless) by the next session, and it evicts real entries
// from the MRU it lands in. Anything under the OS temp dir, %TMP%/%TEMP%, or a path segment named
// tmp / temp / scratchpad (C:\TMP\…, /tmp/…, a session scratchpad) counts. ONE test, used by every
// place that persists a path — `prefPushDir` here and `addRecentFile`/`loadRecent` (70_window.cpp).
static bool isTransientPath(const QString &p) {
	const QString n = QDir::fromNativeSeparators(QFileInfo(p).absoluteFilePath()).toLower();
	auto under = [&n](QString dir) {
		if (dir.isEmpty()) return false;
		dir = QDir::fromNativeSeparators(QDir::cleanPath(dir)).toLower();
		return !dir.isEmpty() && n.startsWith(dir + '/');
	};
	if (under(QDir::tempPath()) || under(qEnvironmentVariable("TMP")) || under(qEnvironmentVariable("TEMP")))
		return true;
	for (const QString &seg : n.split('/'))
		if (seg == "tmp" || seg == "temp" || seg == "scratchpad") return true;
	return false;
}

static QStringList prefDirMRU() {
	QSettings st = igmtSettings();
	QStringList l = st.value("prefs/dirMRU").toStringList();
	if (l.isEmpty()) {                                   // migrate the single-value default dir
		QString d = st.value("prefs/defaultDir").toString().trimmed();
		if (!d.isEmpty()) l << d;
	}
	return l;
}
// Push `dir` to the front of the directory MRU (dedup, capped). Keep prefs/defaultDir in sync with
// the head so the two views of "the default directory" never diverge.
static void prefPushDir(const QString &dir) {
	if (dir.isEmpty() || isTransientPath(dir)) return;   // a scratch dir must never become the default
	QSettings st = igmtSettings();
	QStringList l = st.value("prefs/dirMRU").toStringList();
	l.removeAll(dir);
	l.prepend(dir);
	while (l.size() > 12) l.removeLast();
	st.setValue("prefs/dirMRU", l);
	st.setValue("prefs/defaultDir", dir);
}
// Start path for a file dialog. Prefer an explicit per-call seed (e.g. a default file name); when
// that is empty, fall back to the saved default directory. `seedName`, if given, is appended so a
// Save dialog opens with a suggested file name inside the default directory.
static QString prefStartDir(const QString &seedName = QString()) {
	QStringList l = prefDirMRU();
	QString dir = l.isEmpty() ? QString() : l.first();
	if (dir.isEmpty()) return seedName;            // nothing saved -> let Qt pick (cwd)
	if (seedName.isEmpty()) return dir;
	return QDir(dir).filePath(seedName);           // dir + "/" + suggested name
}
// After a dialog returns `path`, remember its directory as the new default (front of the MRU).
static void rememberStartDir(const QString &path) {
	if (path.isEmpty()) return;
	prefPushDir(QFileInfo(path).absolutePath());
}

// STANDING RULE: a list of short values (degrees, sizes, counts) must show its rows TIGHT — one line
// of text and nothing more — the way Mirone's listboxes do. Qt's default row height is far taller
// than the text, and setSpacing(0) alone does NOT fix it: the padding lives in each item's own
// sizeHint, so it has to be overridden per item. A stylesheet is the WRONG tool here — applying one
// switches Qt's style engine to a path that pads rows MORE, not less (learned the hard way on the
// RTP dialog's lists), which is why this is done through sizeHint and the widget font only.
// Call it after populating (and after every repopulate).
static void tightenListRows(QListWidget *lw) {
	if (!lw) return;
	lw->setSpacing(0);
	lw->setIconSize(QSize(0, 0));                  // no reserved icon column
	lw->setUniformItemSizes(true);                 // lets the view trust one height for every row
	const int h = QFontMetrics(lw->font()).height();
	for (int i = 0; i < lw->count(); ++i)
		lw->item(i)->setSizeHint(QSize(0, h));     // 0 width = keep the view's own width
}

// STANDING RULE for every dialog in this app (existing and future): a QLineEdit that expects a FILE
// must also bring up the system file chooser on a DOUBLE-CLICK inside it, not only through its "..."
// button. Implemented once, here, and by CLICKING THAT BUTTON — the button's own handler already
// knows the box's caption, filter and rememberStartDir bookkeeping, so a box keeps exactly ONE
// file-picking code path (same operation, same function) and the two entry points can never drift.
// A disabled button (a grayed-out option) means the double-click does nothing, as it should.
static void fileBoxDoubleClick(QLineEdit *edit, QAbstractButton *browseBtn) {
	if (!edit || !browseBtn) return;
	struct DblClickOpensChooser : QObject {
		QAbstractButton *btn;
		DblClickOpensChooser(QObject *parent, QAbstractButton *b) : QObject(parent), btn(b) {}
		bool eventFilter(QObject *o, QEvent *e) override {
			if (e->type() == QEvent::MouseButtonDblClick && btn && btn->isEnabled()) {
				btn->click();
				return true;
			}
			return QObject::eventFilter(o, e);
		}
	};
	edit->installEventFilter(new DblClickOpensChooser(edit, browseBtn));
}

// ---- Preferences scalar settings (File > Preferences). Defined here (early) so every fragment can
//      read them; the editor dialog lives in 70_window.cpp. Defaults match the combos' first item.
static QString prefMeasureUnits()  { return igmtSettings().value("prefs/measureUnits",  "meters").toString(); }
static QString prefDistAzimType()  { return igmtSettings().value("prefs/distAzimType",  "Ellipsoidal").toString(); }
static QString prefAzimDir()       { return igmtSettings().value("prefs/azimDir",       "Forward").toString(); }
static QString prefLineThickness() { return igmtSettings().value("prefs/lineThickness", "2 pt").toString(); }
static QString prefLineColor()     { return igmtSettings().value("prefs/lineColor",     "Orange").toString(); }
static QString prefCoastColor()    { return igmtSettings().value("prefs/coastColor",    "Black").toString(); }
// "NaN fill colour": the solid colour grid NaN cells are painted (default white). Stored as a
// #rrggbb hex string so any colour is selectable via QColorDialog in Preferences.
static QString prefNanColor()      { return igmtSettings().value("prefs/nanColor",      "#ffffff").toString(); }
static void prefNanColorRGB(double &r, double &g, double &b) {
	QColor c(prefNanColor().trimmed());
	if (!c.isValid()) c = QColor(Qt::white);
	r = c.redF(); g = c.greenF(); b = c.blueF();
}

// "Background color": solid override for the 3-D scene's render background. Empty string (default)
// keeps the program's built-in dark-slate/steel-blue gradient; any #rrggbb hex picked in
// Preferences replaces it with a SOLID colour. ONE function applies it — scene creation
// (buildAndShow, 70_window.cpp) and the Preferences OK handler both call this, never inline
// SetBackground/GradientBackgroundOn elsewhere (SACRED_LAW: one operation, one function).
static QString prefBackgroundColor() { return igmtSettings().value("prefs/backgroundColor", "").toString(); }
static void applyBackgroundPref(vtkRenderer *ren) {
	QColor c(prefBackgroundColor().trimmed());
	if (!c.isValid()) {
		ren->GradientBackgroundOn();
		ren->SetBackground(0.16, 0.18, 0.22);    // bottom (dark slate)
		ren->SetBackground2(0.36, 0.42, 0.52);   // top
	} else {
		ren->GradientBackgroundOff();
		ren->SetBackground(c.redF(), c.greenF(), c.blueF());
	}
}

// Map the "Default line color" name to RGB (0..1). "Orange" (1.0,0.55,0.0) is the program's original
// unnamed default line colour, kept FIRST in the combo so the familiar look stays the default. Any
// unknown name falls back to that same orange (never a surprise black). Other colours are still
// freely settable per-line via Line Properties — the combo only seeds NEW lines/polygons.
static void prefLineColorRGB(double &r, double &g, double &b) {
	const QString c = prefLineColor().trimmed().toLower();
	if      (c == "black")   { r = 0.0; g = 0.0; b = 0.0; }
	else if (c == "red")     { r = 1.0; g = 0.0; b = 0.0; }
	else if (c == "magenta") { r = 1.0; g = 0.0; b = 1.0; }
	else if (c == "cyan")    { r = 0.0; g = 1.0; b = 1.0; }
	else if (c == "white")   { r = 1.0; g = 1.0; b = 1.0; }
	else if (c == "green")   { r = 0.0; g = 1.0; b = 0.0; }
	else if (c == "blue")    { r = 0.0; g = 0.0; b = 1.0; }
	else if (c == "yellow")  { r = 1.0; g = 1.0; b = 0.0; }
	else                     { r = 1.0; g = 0.55; b = 0.0; }   // "Orange" / unknown -> the original default
}
// "Default line thickness" combo ("N pt") -> VTK line width in px, using the SAME real-DPI pt<->px
// conversion every other line-width consumer already uses (55_lineprops.cpp's Width(px)/Width(points)
// two-way sync; gmtvtk_add_overlay_ex_h/_ex2_h's linewidth-in-points conversion) -- NOT a second,
// independently-guessed factor (SACRED_LAW.md: one quantity, one function). A stale fixed 1.25 px/pt
// (a 90 dpi assumption) here made a "1 pt" default round-trip back as "0.56 pt" in the Line
// Properties dialog on a real ~161 dpi screen -- confirmed live 2026-07-24, fixed at this ONE source.
static double prefLineWidthPx(Scene *s) {
	double dpi = 72.0;
	if (s && s->widget && s->widget->renderWindow() && s->widget->renderWindow()->GetDPI() > 0)
		dpi = s->widget->renderWindow()->GetDPI();
	const double pxPerPt = dpi / 72.0;
	bool ok = false;
	const int pt = prefLineThickness().section(' ', 0, 0).toInt(&ok);
	return (ok && pt > 0) ? pt * pxPerPt : 2.0 * pxPerPt;
}

// Julia console callback. The viewer lives IN-PROCESS in the Julia session, so a console
// dock can hand a typed command straight back to Julia to eval in Main. `scene` is the
// window's own Scene* (so the callback can bind `fig` to it); `cmd` is the line typed;
// the result text is written into `outbuf` (capacity `outcap`); returns its length (or -1
// if no callback registered). Set from Julia via gmtvtk_set_julia_eval.
typedef int (*JuliaEvalFn)(void *scene, const char *cmd, char *outbuf, int outcap);
static JuliaEvalFn g_juliaEval = nullptr;
// Is `cmd` a COMPLETE Julia input? 1 = yes (run it), 0 = an open block / bracket / string (the
// console keeps reading lines). Same test the Julia REPL makes. Set via gmtvtk_set_julia_complete;
// with none registered every input counts as complete.
typedef int (*JuliaCompleteFn)(const char *cmd);
static JuliaCompleteFn g_juliaComplete = nullptr;

// The Julia console's command history, KEPT ACROSS SESSIONS, in THE JULIA REPL'S OWN HISTORY FILE
// (repl_history.jl; the host hands its path over, see gmtvtk_set_console_history_path), so the
// console and the terminal REPL recall each other's commands. Its format: a "# time:" / "# mode:"
// header, then each line of the command tab-indented, so a multi-line command comes back as one
// entry; "julia", "pkg" and "help" mode entries are recalled (not shell). ONE list for the whole
// process: every console (each 3-D window's, each X,Y tool's) reads and adds to it. Each command is
// APPENDED the moment it runs, so a crash loses nothing. The file is the REPL's: it is NEVER
// rewritten or trimmed here; only the newest kConsoleHistMax entries are kept in memory.
static constexpr size_t kConsoleHistMax = 1000;
static QString              g_consoleHistPath;    // "" = no saved history; set by gmtvtk_set_console_history_path
static std::vector<QString> g_consoleHist;        // the one list (oldest first)
static bool                 g_consoleHistLoaded = false;

// In memory a Pkg-mode command carries a leading ']' and a help-mode one a leading '?' (ReplConsole
// recalls each into its own prompt by it -- neither can start Julia code); on disk each is the REPL's
// own "# mode: pkg" / "# mode: help" entry, without the mark.
static void consoleHistoryWriteEntry(QTextStream &ts, const QString &cmd) {
	const QDateTime now = QDateTime::currentDateTime();
	const bool pkg = cmd.startsWith(']'), help = cmd.startsWith('?');
	ts << "# time: " << now.toString("yyyy-MM-dd HH:mm:ss") << ' ' << now.timeZoneAbbreviation()
	   << (pkg ? "\n# mode: pkg\n" : help ? "\n# mode: help\n" : "\n# mode: julia\n");
	for (const QString &ln : (pkg || help ? cmd.mid(1) : cmd).split('\n'))
		ts << '\t' << ln << '\n';
}

static std::vector<QString> &consoleHistory() {
	std::vector<QString> &hist = g_consoleHist;
	if (g_consoleHistLoaded) return hist;
	g_consoleHistLoaded = true;
	hist.clear();
	if (g_consoleHistPath.isEmpty()) return hist;
	QFile f(g_consoleHistPath);
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return hist;
	QTextStream in(&f);
	in.setEncoding(QStringConverter::Utf8);
	QString cur;
	bool inEntry = false, isJulia = true, isPkg = false, isHelp = false;
	auto flush = [&]() {
		if (isPkg) cur.prepend(']');
		if (isHelp) cur.prepend('?');
		if (inEntry && (isJulia || isPkg || isHelp) && !cur.trimmed().isEmpty() && (hist.empty() || hist.back() != cur))
			hist.push_back(cur);
		cur.clear();
		inEntry = false;
		isJulia = true;
		isPkg = isHelp = false;
	};
	while (!in.atEnd()) {
		const QString ln = in.readLine();
		if (ln.startsWith("# time:")) { flush(); continue; }
		if (ln.startsWith("# mode:")) {
			const QString m = ln.mid(7).trimmed();
			isJulia = m == "julia";
			isPkg = m == "pkg";
			isHelp = m == "help";
			continue;
		}
		if (ln.startsWith('\t')) {
			if (inEntry) cur += '\n';
			cur += ln.mid(1);
			inEntry = true;
		}
	}
	flush();
	f.close();
	if (hist.size() > kConsoleHistMax)           // memory only: the REPL's file is never cut
		hist.erase(hist.begin(), hist.end() - (std::ptrdiff_t)kConsoleHistMax);
	return hist;
}

static void consoleHistoryAppend(const QString &cmd) {
	if (g_consoleHistPath.isEmpty()) return;
	QDir().mkpath(QFileInfo(g_consoleHistPath).absolutePath());
	QFile f(g_consoleHistPath);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Append)) return;   // no Text: the REPL's file is LF, never CRLF
	QTextStream ts(&f);
	ts.setEncoding(QStringConverter::Utf8);
	consoleHistoryWriteEntry(ts, cmd);
}

// GRAPHICAL ELEMENT: the in-window Julia console -- ONE text pane, the way a terminal REPL is: the
// "julia> " prompt, what was typed and what it printed all sit in the same flow. It used to be a
// read-only output pane over a separate input line, and any click in the output (to scroll, to copy)
// took the keys away from the line, so typing went nowhere.
//  - Everything above the current prompt is read-only. Clicking/selecting/copying there works; a
//    printable key or a paste there first moves the cursor to the end of the input.
//  - Enter runs the input when it is a complete expression (g_juliaComplete); an open `for`, `begin`,
//    bracket or string gets a continuation line instead. Shift/Alt+Enter always add a line.
//  - Up/Down on the first/last input line walk the history (Julia REPL behaviour: back through what
//    ran, forward again, and past the newest the half-typed draft comes back). The history is the
//    process-wide, saved one (consoleHistory), so it holds the previous sessions' commands too.
//  - Esc clears the input, Ctrl+L clears the pane.
//  - ']' on an empty input switches to the Pkg prompt ("pkg> "), '?' to the help prompt ("help?> "),
//    Backspace on an empty one goes back to "julia> ", as in the REPL. A "pkg> " command runs through
//    Pkg.REPLMode.pkgstr, a "help?> " one through REPL.helpmode (the REPL's own help lookup). "]add X"
//    or "?sin" typed or pasted at "julia> " runs the same way. History recalls each into its prompt.
//  - After a command the keys come back here, whatever the command did to the focus meanwhile.
// One widget for BOTH consoles -- the 3-D viewer's Panels tab (70_window.cpp) and the X,Y plot tool's
// Julia tab (65_xyplot.cpp) -- never a second implementation (SACRED_LAW: same operation, same
// function). `owner` is what g_juliaEval gets as its first argument (the window whose `fig` it binds).
// (No Q_OBJECT: this TU has no moc; we override virtuals only.)
struct ReplConsole : QPlainTextEdit {
	static constexpr const char *kPrompt = "julia> ";
	static constexpr int kPromptLen = 7;
	static constexpr int kContState = 1;         // block user state: a continuation line we indented
	enum Mode { MJulia = 0, MPkg = 1, MHelp = 2 };   // the REPL's prompts; MPkg/MHelp mark history ']'/'?'
	void   *owner = nullptr;
	int     inStart = 0;                         // document position where the current input begins
	bool    busy = false;                        // a command is running (re-entrancy guard)
	Mode    mode = MJulia;                       // which prompt is showing (']' / '?' on an empty input)
	std::vector<QString> &hist = consoleHistory();   // oldest first, as run; shared and saved
	int     pos = -1;                           // history index being shown; -1 = editing a fresh input
	QString draft;                               // the fresh input, stashed while walking the history
	Mode    draftMode = MJulia;                  // ...and the mode it was typed in
	QTextCharFormat fmtPlain, fmtPrompt, fmtPkgPrompt, fmtHelpPrompt, fmtErr, fmtNote;

	ReplConsole(void *own, const QString &banner, int pointSize, QWidget *parent = nullptr)
		: QPlainTextEdit(parent), owner(own) {
		setFont(QFont("Consolas", pointSize));
		setUndoRedoEnabled(false);
		setLineWrapMode(QPlainTextEdit::WidgetWidth);
		setFocusPolicy(Qt::StrongFocus);
		fmtPrompt.setForeground(QColor(0, 140, 0));
		fmtPrompt.setFontWeight(QFont::Bold);
		fmtPkgPrompt.setForeground(QColor(0, 90, 200));   // the REPL's blue
		fmtPkgPrompt.setFontWeight(QFont::Bold);
		fmtHelpPrompt.setForeground(QColor(190, 140, 0));  // the REPL's yellow
		fmtHelpPrompt.setFontWeight(QFont::Bold);
		fmtErr.setForeground(QColor(200, 0, 0));
		fmtNote.setForeground(QColor(120, 120, 120));
		if (!banner.isEmpty()) {
			QTextCursor c(document());
			c.insertText(banner, fmtNote);
		}
		newPrompt();
	}

	// Record a command that was just run -- never a line the user abandoned.
	void pushHistory(const QString &cmd) {
		const QString c = cmd.trimmed();
		if (c.isEmpty()) return;
		if (hist.empty() || hist.back() != c) {     // no run of identical repeats
			hist.push_back(c);
			consoleHistoryAppend(c);                 // on disk now: the next session recalls it
		}
		if (hist.size() > kConsoleHistMax) hist.erase(hist.begin());   // bounded, like HISTSIZE
		pos = -1;
		draft.clear();
	}

	// The current input, prompt and continuation indents taken off, lines joined by '\n'.
	QString input() const {
		QString out;
		for (QTextBlock b = document()->findBlock(inStart); b.isValid(); b = b.next()) {
			QString t = b.text();
			if (b.contains(inStart))
				t = t.mid(inStart - b.position());
			else {
				out += '\n';
				if (b.userState() == kContState && t.startsWith(QString(kPromptLen, ' ')))
					t = t.mid(kPromptLen);
			}
			out += t;
		}
		return out;
	}

	// Replace the current input with `t` (multi-line allowed), cursor at its end.
	void setInput(const QString &t) {
		QTextCursor c(document());
		c.setPosition(inStart);
		c.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
		c.removeSelectedText();
		const QStringList lines = t.split('\n');
		for (int i = 0; i < lines.size(); ++i) {
			if (i > 0) contLine(c);
			c.insertText(lines[i], fmtPlain);
		}
		setTextCursor(c);
		ensureCursorVisible();
	}

	// Run the input in Julia and show what it printed under it, then a fresh prompt. `m`: MPkg -> `cmd`
	// is a Pkg REPL command ("add X", "st"), MHelp -> a help query ("sin", "GMT.coast"), each run as the
	// REPL's own prompt for it runs it.
	void submit(const QString &cmd, Mode m = MJulia) {
		pushHistory(m == MPkg ? "]" + cmd.trimmed() : m == MHelp ? "?" + cmd.trimmed() : cmd);
		QTextCursor c(document());
		c.movePosition(QTextCursor::End);
		int n = 0;
		static std::vector<char> buf(1 << 16);       // 64 KB result buffer (shared, reused)
		if (!g_juliaEval) {
			c.insertBlock();
			c.insertText("(no Julia eval callback registered)", fmtErr);
		}
		else {
			QString code = cmd;
			if (m != MJulia) {                       // a Julia string literal of the command
				QString lit = cmd.trimmed();
				lit.replace("\\", "\\\\").replace("\"", "\\\"").replace("$", "\\$");
				// stdlibs by UUID: an environment without @stdlib on LOAD_PATH (Pkg.test) refuses `import REPL`
				code = m == MPkg ? "begin local P = Base.require(Base.PkgId(Base.UUID(\"44cfe95a-1eb2-52ea-b672-e2afdf69b78f\"), \"Pkg\")); Base.invokelatest(() -> P.REPLMode.pkgstr(\"" + lit + "\")); nothing end"
				                 : "begin local R = Base.require(Base.PkgId(Base.UUID(\"3fa0cd96-eef1-5676-8a61-b3b8758bbffb\"), \"REPL\")); Core.eval(Main, Base.invokelatest(() -> R.helpmode(\"" + lit + "\"))) end";
			}
			const std::string s = code.toStdString();
			busy = true;
			QApplication::setOverrideCursor(Qt::WaitCursor);   // the UI thread is Julia's until it returns
			// _console_eval returns the byte count; NEGATIVE flags a Julia error (still |n| bytes of text).
			n = g_juliaEval(owner, s.c_str(), buf.data(), (int)buf.size());
			QApplication::restoreOverrideCursor();
			busy = false;
			const int len = n < 0 ? -n : n;
			c.movePosition(QTextCursor::End);
			if (len > 0) {
				QString out = QString::fromUtf8(buf.data(), len);
				while (out.endsWith('\n')) out.chop(1);
				c.insertBlock();
				c.insertText(out, n < 0 ? fmtErr : fmtPlain);
			}
		}
		trimHistoryPane();
		newPrompt();
		takeKeysBack();
	}

protected:
	void keyPressEvent(QKeyEvent *e) override {
		if (busy) return;                            // a command is running; its output is still to come
		const int  k    = e->key();
		const auto mods = e->modifiers();
		QTextCursor c = textCursor();

		if (e->matches(QKeySequence::Copy) || e->matches(QKeySequence::SelectAll)) {
			QPlainTextEdit::keyPressEvent(e);
			return;
		}
		if (e->matches(QKeySequence::Cut)) {         // cut out of the history is a copy
			if (c.selectionStart() < inStart) { copy(); return; }
			QPlainTextEdit::keyPressEvent(e);
			return;
		}
		if (k == Qt::Key_L && (mods & Qt::ControlModifier)) {   // clear the pane, keep the input
			const QString keep = input();
			clear();
			newPrompt();
			setInput(keep);
			return;
		}
		if (k == Qt::Key_Escape) {
			pos = -1;
			setInput(QString());
			return;
		}
		if (k == Qt::Key_Return || k == Qt::Key_Enter) {
			if (mods & (Qt::ShiftModifier | Qt::AltModifier)) {
				toInput(c);
				contLine(c);
				setTextCursor(c);
				return;
			}
			const QString cmd = input();
			if (cmd.trimmed().isEmpty()) {           // empty Enter: just a new prompt, as a REPL does
				newPrompt();
				return;
			}
			if (mode != MJulia) { submit(cmd, mode); return; }
			if (cmd.trimmed().startsWith(']')) { submit(cmd.trimmed().mid(1), MPkg); return; }    // "]add X"
			if (cmd.trimmed().startsWith('?')) { submit(cmd.trimmed().mid(1), MHelp); return; }   // "?sin"
			const std::string s = cmd.toStdString();
			if (g_juliaComplete && g_juliaComplete(s.c_str()) == 0) {   // open block: read on
				c.movePosition(QTextCursor::End);
				contLine(c);
				setTextCursor(c);
				ensureCursorVisible();
				return;
			}
			submit(cmd);
			return;
		}
		if ((k == Qt::Key_Up || k == Qt::Key_Down) && !(mods & Qt::ShiftModifier) && c.position() >= inStart) {
			const QTextBlock first = document()->findBlock(inStart);
			const QTextBlock last  = document()->lastBlock();
			const bool atEdge = (k == Qt::Key_Up) ? c.block() == first : c.block() == last;
			if (atEdge && !hist.empty()) {
				if (pos >= (int)hist.size()) pos = (int)hist.size() - 1;   // shared list: another console may have trimmed it
				if (k == Qt::Key_Up) {
					if (pos == -1) { draft = input(); draftMode = mode; pos = (int)hist.size() - 1; }   // start the walk
					else if (pos > 0) --pos;
					recall(hist[(size_t)pos]);
					return;
				}
				if (pos != -1) {
					if (pos + 1 < (int)hist.size()) recall(hist[(size_t)++pos]);
					else { pos = -1; setMode(draftMode); setInput(draft); }    // past the newest: the draft
					return;
				}
			}
			QPlainTextEdit::keyPressEvent(e);
			return;
		}
		if (k == Qt::Key_Home && !(mods & Qt::ControlModifier) && c.position() >= inStart
		    && c.block().contains(inStart)) {        // Home stops after the prompt, not before it
			c.setPosition(inStart, (mods & Qt::ShiftModifier) ? QTextCursor::KeepAnchor : QTextCursor::MoveAnchor);
			setTextCursor(c);
			return;
		}
		if (k == Qt::Key_Backspace || k == Qt::Key_Delete) {
			if (k == Qt::Key_Backspace && mode != MJulia && !c.hasSelection() && input().isEmpty()) {
				setMode(MJulia);                     // Backspace on an empty "pkg> "/"help?> " -> "julia> "
				return;
			}
			if (c.hasSelection()) {
				if (c.selectionStart() < inStart) {  // never delete into the history
					if (c.selectionEnd() <= inStart) { toInput(c); setTextCursor(c); return; }
					const int end = c.selectionEnd();
					c.setPosition(inStart);
					c.setPosition(end, QTextCursor::KeepAnchor);
					setTextCursor(c);
				}
				QPlainTextEdit::keyPressEvent(e);
				return;
			}
			if (c.position() < inStart || (k == Qt::Key_Backspace && c.position() == inStart)) {
				if (c.position() < inStart) { toInput(c); setTextCursor(c); }
				return;
			}
			// Backspace at the start of a continuation line's text takes the indent AND the line break.
			if (k == Qt::Key_Backspace && c.block().userState() == kContState
			    && c.position() - c.block().position() == kPromptLen) {
				c.setPosition(c.block().position() - 1, QTextCursor::KeepAnchor);
				c.removeSelectedText();
				setTextCursor(c);
				return;
			}
			if (k == Qt::Key_Backspace && (mods & Qt::ControlModifier)) {   // word delete, stopped at the prompt
				c.movePosition(QTextCursor::PreviousWord, QTextCursor::KeepAnchor);
				if (c.position() < inStart) c.setPosition(inStart, QTextCursor::KeepAnchor);
				c.removeSelectedText();
				setTextCursor(c);
				return;
			}
			QPlainTextEdit::keyPressEvent(e);
			return;
		}
		if (k == Qt::Key_Tab) {                      // no completion yet: an indent, in the input
			toInputIfBefore(c);
			c.insertText("    ", fmtPlain);
			setTextCursor(c);
			return;
		}
		if (mode == MJulia && input().isEmpty() && (e->text() == QLatin1String("]") || e->text() == QLatin1String("?"))) {
			setMode(e->text() == QLatin1String("]") ? MPkg : MHelp);   // on an empty "julia> ", as the REPL
			return;
		}
		// Anything else that edits (typing, Ctrl+K, ...): into the input, never into the history.
		const bool nav = k == Qt::Key_Left || k == Qt::Key_Right || k == Qt::Key_Up || k == Qt::Key_Down
		              || k == Qt::Key_Home || k == Qt::Key_End || k == Qt::Key_PageUp || k == Qt::Key_PageDown
		              || k == Qt::Key_Shift || k == Qt::Key_Control || k == Qt::Key_Alt || k == Qt::Key_Meta;
		if (!nav) {
			toInputIfBefore(c);
			setCurrentCharFormat(fmtPlain);
		}
		QPlainTextEdit::keyPressEvent(e);
	}

	// Paste (Ctrl+V, the context menu, a drop): plain text, into the input, continuation-indented.
	void insertFromMimeData(const QMimeData *src) override {
		if (busy || !src || !src->hasText()) return;
		QTextCursor c = textCursor();
		if (c.selectionStart() < inStart) toInput(c);
		c.removeSelectedText();
		QString t = src->text();
		t.replace("\r\n", "\n");
		t.replace('\r', '\n');
		const QStringList lines = t.split('\n');
		for (int i = 0; i < lines.size(); ++i) {
			if (i > 0) contLine(c);
			c.insertText(lines[i], fmtPlain);
		}
		setTextCursor(c);
		ensureCursorVisible();
	}

private:
	// The cursor, put at the end of the input (no selection).
	void toInput(QTextCursor &c) {
		c.clearSelection();
		c.movePosition(QTextCursor::End);
	}
	void toInputIfBefore(QTextCursor &c) {
		if (c.selectionStart() >= inStart) return;
		toInput(c);
		setTextCursor(c);
	}
	// A new input line, indented under the prompt and marked so input() strips that indent again.
	void contLine(QTextCursor &c) {
		c.insertBlock();
		c.block().setUserState(kContState);
		c.insertText(QString(kPromptLen, ' '), fmtPlain);
	}
	void newPrompt() {
		QTextCursor c(document());
		c.movePosition(QTextCursor::End);
		if (!document()->isEmpty()) c.insertBlock();
		c.block().setUserState(-1);
		insertPrompt(c);
		c.setCharFormat(fmtPlain);
		inStart = c.position();
		setTextCursor(c);
		setCurrentCharFormat(fmtPlain);
		ensureCursorVisible();
	}
	// The current mode's prompt, in its colour, at `c`.
	void insertPrompt(QTextCursor &c) {
		if (mode == MPkg)       c.insertText("pkg> ", fmtPkgPrompt);
		else if (mode == MHelp) c.insertText("help?> ", fmtHelpPrompt);
		else                    c.insertText(kPrompt, fmtPrompt);
	}
	// Switch prompts in place: the current prompt is rewritten, the input kept.
	void setMode(Mode m) {
		if (mode == m) return;
		const QString keep = input();
		mode = m;
		QTextCursor c(document());
		c.setPosition(document()->findBlock(inStart).position());
		c.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
		c.removeSelectedText();
		insertPrompt(c);
		c.setCharFormat(fmtPlain);
		inStart = c.position();
		setTextCursor(c);
		setCurrentCharFormat(fmtPlain);
		if (!keep.isEmpty()) setInput(keep);
	}
	// A history entry into the input, in the mode it was run in (marked ']' Pkg, '?' help).
	void recall(const QString &h) {
		const Mode m = h.startsWith(']') ? MPkg : h.startsWith('?') ? MHelp : MJulia;
		setMode(m);
		setInput(m == MJulia ? h : h.mid(1));
	}
	// Bounded scrollback. Trimmed by hand, between commands, rather than with setMaximumBlockCount:
	// that drops blocks under a typed input and would move it out from under `inStart`.
	void trimHistoryPane() {
		const int over = document()->blockCount() - 5000;
		if (over <= 0) return;
		QTextCursor c(document());
		c.movePosition(QTextCursor::Start);
		c.movePosition(QTextCursor::NextBlock, QTextCursor::KeepAnchor, over);
		c.removeSelectedText();
	}
	// A command may open windows, rebuild panels or move the focus anywhere. When this window is still
	// the active one, the keys come back to the console -- now, and once more after anything the
	// command queued for the next event-loop turn.
	void takeKeysBack() {
		auto grab = [this]() {
			if (window()->isActiveWindow() || QApplication::activeWindow() == nullptr)
				setFocus(Qt::OtherFocusReason);
		};
		grab();
		QTimer::singleShot(0, this, grab);           // `this` as context: dropped if the console dies first
	}
};

// The GMT plugins iGMT installs (src/gmtplugin.jl), by the index the host uses for them: their
// Geophysics page offers "Install as plugin" (70_window.cpp, pluginEntry).
enum { GMTVTK_PLUGIN_MBSYSTEM = 0, GMTVTK_PLUGIN_GMTSAR = 1, GMTVTK_PLUGIN_COUNT };
// Each one's state (via gmtvtk_set_plugin_state): 0 = not installed ("Install as plugin"), 1 = installed,
// loaded and tested, 2 = installed, and a newer one is on the release ("Update the plugin"), 3 = not
// offered here, but the GMT in use already has its modules ("<name> modules installed with GMT").
static int g_pluginState[GMTVTK_PLUGIN_COUNT] = {0, 0};
// Is it offered on this system at all (gmtvtk_set_plugin_offered)? Linux and macOS always; Windows only
// when the host's GMT is GMT_jll's (the archives are built against it).
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
static bool g_pluginOffered[GMTVTK_PLUGIN_COUNT] = {true, true};
#else
static bool g_pluginOffered[GMTVTK_PLUGIN_COUNT] = {false, false};
#endif

// The external editors the Plot with GMT.jl dialog hands its figure to (src/craftapps.jl), by the
// index the host uses for them. Each one's state (via gmtvtk_set_craft_state): 0 = not installed
// ("Install <App>…"), 1 = installed ("Edit in <App>…"), 2 = installed and a newer release exists
// ("Update <App>…", which still edits when the update is declined), 3 = no download for this system
// and none found (no button).
enum { GMTVTK_CRAFT_VECTORCRAFT = 0, GMTVTK_CRAFT_PHOTOCRAFT = 1, GMTVTK_CRAFT_COUNT };
static int g_craftState[GMTVTK_CRAFT_COUNT] = {0, 0};

// File drag-and-drop: a window receives a dropped file and hands its local path to Julia
// (g_juliaDrop), which reads it (gmtread) and views it in a NEW window. Set via
// gmtvtk_set_drop_callback. nullptr -> drops ignored.
typedef void (*JuliaDropFn)(void *scene, const char *path);
static JuliaDropFn g_juliaDrop = nullptr;

// Ctrl+V clipboard paste — the paste twin of the file drop above. What lands on the clipboard is
// handed to Julia (g_juliaPaste -> paste.jl `_on_paste`), which routes it through the SAME builders
// a dropped file goes through (SACRED_LAW.md: one operation, one function): an image becomes a
// GMTimage fed to `_drop_into`, a numeric table becomes a line/polygon overlay (or X,Y series).
// Exactly one of `text` / `rgb` carries the payload; `rgb` is w*h*nbands row-major bytes, top row
// first, valid only for the duration of the call. Set via gmtvtk_set_paste_callback.
typedef void (*JuliaPasteFn)(void *scene, const char *text, const unsigned char *rgb,
                             int w, int h, int nbands);
static JuliaPasteFn g_juliaPaste = nullptr;

// Host-side versions for Help > About (GMT, GMT.jl, system-wide or GMT_jll), pushed from Julia at
// __init__ via gmtvtk_set_about_info. Empty when the host never pushed it.
static QString g_aboutHostInfo;

// World Topo Tiles basemap picker (port of Mirone's bg_map.m). The "Base Map" menubar button opens
// a tile picker; a clicked tile's geographic region ("W/E/S/N/wrap") is handed to Julia (g_juliaBaseMap),
// which crops data/etopo4.jpg and adds it as a referenced flat image. g_basemapLogo is the path to
// the world logo image painted in the picker, pushed from Julia via gmtvtk_set_basemap_logo.
typedef void (*JuliaBaseMapFn)(void *scene, const char *region);
static JuliaBaseMapFn g_juliaBaseMap = nullptr;
static QString        g_basemapLogo;
static QString        g_basemapIcon;   // path to the Base Map toolbar-button icon (data/basemap_icon.png)

// Tiles Tool (Tools menu, port of Mirone's tiles_tool.m MINUS the url2image download/mosaic, which is
// replaced by GMT.jl's `mosaic`). The interactive picker hands "op;..." requests to Julia (g_juliaTiles):
// op "go" builds the final mosaic for the bracketed bbox (GMT.mosaic, two zoom levels coarser) and opens
// it in a new viewer; op "bg" (Phase 2) fetches a coarser mosaic for the current view and pushes it back.
// `dlg` is the picker (TilesPicker*) so Julia can call back into it. g_tilesWorld is the path to the
// equirectangular world image (data/etopo4.jpg) the picker crops/zooms as its base, pushed from Julia.
typedef void (*JuliaTilesFn)(void *scene, void *dlg, const char *params);
static JuliaTilesFn g_juliaTiles = nullptr;
static QString      g_tilesWorld;

// Ocean Color Data Browser (Satellite menu). The dialog (OceanColorDialog, 70_window.cpp, loads
// deps/ui/oceancolor_browser.ui) hands a newline-separated "key=value" block to Julia
// (_on_oceancolor, src/oceancolor.jl), which knows the OB.DAAC catalogue and talks to the server:
//   req=latest   -- the two newest browse images that exist for inst/prod/period
//   req=step     -- the pair one composite EARLIER (dir=-1) or LATER (dir=1) than start=yyyymmdd
//   req=at       -- the pair ending at date=yyyymmdd
//   req=open     -- download the browse image url=<png url> and put it into `scene` georeferenced
//                   (the Extract button, and a double-click on a tile)
//   inst=1..4  prod=1..2  period=1..4      (1-based combo indices, order fixed by the .ui)
// The reply is not a return value: Julia pushes it back into the dialog with gmtvtk_oc_set_tile /
// gmtvtk_oc_status while the call is still on the stack, so `dlg` is always the live dialog that
// asked. Returns 1 when the request was served, 0 on failure. nullptr to detach.
typedef int (*JuliaOceanColorFn)(void *scene, void *dlg, const char *params);
static JuliaOceanColorFn g_juliaOceanColor = nullptr;

// LIDAR2011 PT (Tools menu, port of Mirone's cartas_militares.m in its "nikles" = LIDAR mosaic mode).
// The picker paints data/PTimg_lidar.jpg (mainland Portugal in the ETRS89/PT-TM06-ish metric frame the
// survey uses) under the survey's 1600x1000 m tile matrix, and hands "op;..." requests to Julia
// (g_juliaLidar): op "init" asks for the tile table (read with gmtread from data/lidarPT.dat and pushed
// back via gmtvtk_lidar_set_tiles), op "go" builds the mosaic of the selected cells' bounding box.
// `dlg` is the picker (LidarPicker*) so Julia can call back into it. g_lidarImg is the background
// image's path, pushed from Julia at __init__ via gmtvtk_set_lidar_image.
typedef void (*JuliaLidarFn)(void *scene, void *dlg, const char *params);
static JuliaLidarFn g_juliaLidar = nullptr;
static QString      g_lidarImg;

// Background region (File > Background region, port of Mirone's empty-figure-with-limits). A small
// dialog asks for W/E/S/N + "Is Geographic?"; the result "W/E/S/N/geographic" is handed to Julia
// (g_juliaBgRegion), which opens a fresh window framed to those limits as a blank white 2-D map
// (axes only, ready for coastlines/overlays). Set via gmtvtk_set_bgregion_callback; nullptr -> the
// menu entry reports "callback not registered".
typedef void (*JuliaBgRegionFn)(void *scene, const char *region);
static JuliaBgRegionFn g_juliaBgRegion = nullptr;

// New Window (File > New Window). Opens a fresh empty iGMT launcher. Routed through Julia
// (g_juliaNewWindow) rather than calling gmtvtk_open_empty directly so the new window is tracked
// in the Julia figure registry — the basis for the (future) inter-window data exchange. nullptr ->
// the menu entry reports "callback not registered". `scene` is the window the menu was clicked in.
typedef void (*JuliaNewWindowFn)(void *scene);
static JuliaNewWindowFn g_juliaNewWindow = nullptr;

// Geography menu (Plot coastline / political boundaries / rivers). A leaf action computes the
// CURRENT visible geographic region (i.e. honouring the zoom level) and hands the request
// "<kind>/<res>/W/E/S/N" to Julia (g_juliaGeo), which runs GMT.coast and adds the resulting
// GMTdataset as a line overlay. kind = "coast" (others reserved); res = l/i/h/f. Set via
// gmtvtk_set_geography_callback. nullptr -> the leaf falls back to a "not implemented" status.
typedef void (*JuliaGeoFn)(void *scene, const char *req);
static JuliaGeoFn g_juliaGeo = nullptr;

// A region in THIS WINDOW'S OWN UNITS -> the lon/lat box that covers it. `box` = W,E,S,N in, the
// lon/lat box out; returns 1 when the window is PROJECTED and the box was converted, 0 otherwise (a
// geographic or unreferenced window: the box is already what a query wants, left untouched). The
// viewer has no PROJ of its own, so the host does it (_on_lonlat_box, crs.jl). Set via
// gmtvtk_set_lonlat_box_callback.
typedef int (*JuliaLonLatBoxFn)(void *scene, double *box);
static JuliaLonLatBoxFn g_juliaLonLatBox = nullptr;
// n points (x,y pairs in `xy`) from system `from` to system `to`, in place — THE host transform
// (crs.jl _srs_xy). 1 = transformed, 0 = same system (untouched), -1 = failed. Set via
// gmtvtk_set_srs_xy_callback; what sceneRecrossVectors moves a window's vector elements with.
typedef int (*JuliaSrsXYFn)(const char *from, const char *to, double *xy, int n);
static JuliaSrsXYFn g_juliaSrsXY = nullptr;

// THE crossing from "a region of this window" to "a region of the Earth". Every request that leaves
// the window for a GEOGRAPHIC source (GSHHG, a quake catalog, a tide model, the sun) goes through it:
// a LIDAR2011 mosaic hands out PT-TM06 metres, and those numbers given to GMT as -R were "Geography
// FAILED … GMT error number = 74". A geographic window passes through unchanged.
static void sceneToLonLat(Scene *s, double &W, double &E, double &S, double &N) {
	if (!s || !g_juliaLonLatBox || !s->hasCRS()) return;
	double b[4] = { W, E, S, N };
	if (g_juliaLonLatBox(s, b)) { W = b[0];  E = b[1];  S = b[2];  N = b[3]; }
}

// 3-D Bodies toolbar flyout. Each entry hands a GMT solid NAME ("cube"/"sphere"/"torus"/"cylinder"/
// "tetrahedron"/… — the SOLIDS catalogue keys in fv.jl) to Julia (g_juliaSolid), which builds the
// named GMTfv and opens it with view_fv. Set via gmtvtk_set_solid_callback; nullptr -> the buttons
// silently do nothing (feature reads as "not wired" until the DLL is rebuilt + Julia restarted).
typedef void (*JuliaSolidFn)(void *scene, const char *name);
static JuliaSolidFn g_juliaSolid = nullptr;

// grdsample tool (GMT menu). Hands "input;output;I;R;n;r;T" to Julia:
// input=input grid, output=output filename, I=inc, R=W/E/S/N, n=interp (+c for clipping),
// r=registration (g/p), T=toggle (1/0). Julia runs GMT.grdsample and views the result.
typedef void (*JuliaGrdsampleFn)(void *scene, const char *params);
static JuliaGrdsampleFn g_juliaGrdsample = nullptr;

// NSWING tsunami modelling tool (Geophysics menu). Port of Mirone's swan_options.m driving the nswing
// executable. The dialog (NswingDialog, 70_window.cpp) hands a newline-separated "key=value" block to
// Julia (g_juliaNswing), which assembles the nswing command line (-G/-Z/-A/-n, -M, -X, -N, -t, …) and
// launches it. nullptr -> the RUN button reports "callback not registered".
typedef void (*JuliaNswingFn)(void *scene, const char *params);
static JuliaNswingFn g_juliaNswing = nullptr;

// Save / Load Session (File menu). g_juliaSaveSession(scene, path) writes THIS window's state to a
// `.igmtz` (session.jl _on_save_session); g_juliaLoadSession(path) rebuilds a window from one
// (_on_load_session, opens its own window, so no scene arg). nullptr -> "callback not registered".
typedef void (*JuliaSaveSessionFn)(void *scene, const char *path);
typedef void (*JuliaLoadSessionFn)(void *scene, const char *path);
static JuliaSaveSessionFn g_juliaSaveSession = nullptr;
static JuliaLoadSessionFn g_juliaLoadSession = nullptr;
// File > Save Session (portable): the same save, with every file a layer reads written INSIDE the
// .igmtz, so it opens on another computer (session.jl _on_save_session, portable=true).
static JuliaSaveSessionFn g_juliaSavePortableSession = nullptr;

// Color Palettes (Image > Color Palettes, port of Mirone's color_palettes.m). ONE callback serves
// the whole dialog; `req` says what is wanted and the two buffers carry the payload both ways:
//   "list;<ML|GMT|CET|CAR|GIMP|T>"        -> txt = the family's palette names, one per line
//   "pal;<fam>;<name>"                    -> rgb = the palette rows (0..1), txt = "zlo zhi hinge log"
//   "readcpt;<master|zlevels>;<path>"     -> same as "pal", from a .cpt file on disk
//   "savecpt;<mode>;<path>;<zmin>;<zmax>" -> CONSUMES the rgb rows handed in, writes the file
//   "cie76;<w1w2w3>"                      -> CONSUMES the rgb rows, opens the ΔE* X,Y plot
// `nrows` is the rgb buffer's CAPACITY for the producing requests and the ROW COUNT present for the
// consuming ones. Returns the number of rows written (>=0), or a NEGATIVE count of error bytes left
// in `txt`. Julia side: src/palettes.jl `_on_palette`.
typedef int (*JuliaPaletteFn)(void *scene, const char *req, double *rgb, int nrows,
                              char *txt, int txtCap);
static JuliaPaletteFn g_juliaPalette = nullptr;

// Load Bands (Image > Load Bands, port of Mirone's bands_list.m). One callback, `req` says what:
//   "probe"           -> txt = "<n>\n<name1>\n<name2>…" for the multiband file this window came
//                        from; returns n, or 0 when the window has no such file (the menu entry
//                        greys itself out on that answer)
//   "gray;<k>"        -> load band k into the window (a Byte band as a picture, anything else as a
//                        grid — Mirone's own rule)
//   "rgb;<r>;<g>;<b>" -> load the three bands as one RGB picture
//   "pca"             -> compute the principal components and make THEM the band list
// Negative return = error, |ret| bytes of message in txt. Julia side: src/bandslist.jl `_on_bands`.
typedef int (*JuliaBandsFn)(void *scene, const char *req, char *txt, int txtCap);
static JuliaBandsFn g_juliaBands = nullptr;

// IGRF Calculator (Geophysics > Magnetics). Port of Mirone's igrf_options.m, using GMT.jl's magref
// (mgd77magref) instead of the igrf_m MEX. Two callbacks:
//   g_juliaIgrfPoint(state): state = "lon/lat/elev_m/date_dec" -> "F/H/X/Y/Z/D/I" (nT x5, deg x2),
//     or "" on failure. Same Julia-owned-buffer convention as JuliaGridMetaFn/JuliaDimFunFn — C++
//     copies immediately, never frees. Driven by every Lat/Lon/Elev/Date edit + the map click.
//   g_juliaIgrfGrid(scene, params): params = "W/E/S/N/xinc/yinc/elev_m/date_dec/fieldcode"
//     (fieldcode one of T|H|X|Y|Z|D|I). Always opens a NEW viewer window (there is no existing
//     grid being resampled here, unlike grdsample). nullptr -> the Compute buttons report
//     "callback not registered".
typedef const char* (*JuliaIgrfPointFn)(const char *state);
static JuliaIgrfPointFn g_juliaIgrfPoint = nullptr;
typedef void (*JuliaIgrfGridFn)(void *scene, const char *params);
static JuliaIgrfGridFn g_juliaIgrfGrid = nullptr;
// Input Mag File "Compute" button: params = "infile;outfile;nHeaders;elev_m;date_dec". MVP scope
// (matches the dialog's own help text, which states 2 columns lon/lat is the MINIMUM it needs):
// reads the first two whitespace-separated numeric columns of every non-header line, computes
// Total Field for all of them at the shared Elevation/Date box values, and writes
// "lon\tlat\tfield" to outfile. Mirone's fuller version (per-row elevation/date columns via an
// interactive column selector, optional anomaly column) is NOT ported — see docs/GRDSAMPLE_TODO.md
// for the project's convention of flagging scoped-down ports instead of overclaiming.
typedef void (*JuliaIgrfFileFn)(void *scene, const char *params);
static JuliaIgrfFileFn g_juliaIgrfFile = nullptr;

// Reduction to the Pole / Total field to Components (Geophysics > Magnetics), port of Mirone's
// parker_stuff.m ('redPole'/'component' cases) + utils/mboard.m (FFT padding), via GMT.jl's own
// 1-D FFT (src/rtp3d.jl). ONE dialog (Rtp3DDialog) and ONE callback serve both menu entries; scene
// is the receiving window (promoted if empty, else the result is added as an extra surface).
// params = "fieldFile;fieldDip;fieldDec;magDip;magDec;component;newRows;newCols;mirror"
// (component: 0=RTP forced by the dialog regardless of its radio group, 1/2/3=North/East/Vert;
// newRows/newCols>grid size triggers Mirone-style FFT-edge padding; mirror "1"/"0"). nullptr to detach.
// Returns 1 on success, 0 on failure (parse error / grid-add rejected / exception) — unlike most of
// the fire-and-forget callbacks here, Rtp3DDialog needs a REAL yes/no to tell the user something
// happened, since the alternative feedback (scene's own Errors console) lives in a DIFFERENT window
// the user may not be looking at (see the "Compute does nothing, no error" investigation, 2026-07-20).
typedef int (*JuliaRtp3DFn)(void *scene, const char *params);
static JuliaRtp3DFn g_juliaRtp3D = nullptr;

// Tsunami travel times (Geophysics > Tsunamis) — GMT.jl's own travel-time API through
// src/tsunamittt.jl: `ttt` (Wessel's Huygens/Dijkstra wavefront) or `wave_travel_time` (the faster
// Mirone expansion) for the GRID, and `tttimes` for the arrival times at stations. ONE dialog
// (TttDialog, 70_window.cpp, loads deps/ui/ttt_dialog.ui) and ONE callback serve both, the way
// Rtp3DDialog's single callback serves RTP and the components; `what` says which is being asked for.
// NEWLINE-separated "key=value" block:
//   what=grid|eta, grid=<Scene Objects label of the layer to read>, lon=, lat=, srcfile=,
//   method=ttt|mirone, nodes=, search=0|1, radius=, srcdepth=, mindepth=, bias=0|1, fillvoids=0|1,
//   stations=, origin=, utc=0|1, outfile=
// (every key optional bar `what`; an absent key means "use the API's own default").
// `what=grid` adds the travel-time grid to `scene` as a new derived variable; `what=eta` opens the
// shared table window with the arrival times. Returns 1 on success, 0 on failure — the real yes/no
// contract, since the dialog is what the user is looking at, not the parent's Errors console.
typedef int (*JuliaTttFn)(void *scene, const char *params);
static JuliaTttFn g_juliaTtt = nullptr;

// Copernicus / ECMWF download (Satellite > Copernicus) — GMT.jl's `ecmwf` through src/ecmwf.jl:
// the Climate Data Store (ERA5 reanalysis) and the ECMWF open-data forecasts, the two halves of the
// SAME GMT.jl function, so ONE dialog (EcmwfDialog, 70_window.cpp, loads deps/ui/ecmwf_dialog.ui)
// and ONE callback serve both — `what` says what is being asked for.
// NEWLINE-separated "key=value" block:
//   what=download|dryrun|listvars, mode=era5|fc, source=era5|fc (listvars only),
//   dataset=, vars=, pressure=0|1, levels=, dates=<one, a list, or first:last>, hour=,
//   params=<JSON, one line>,
//   clipboard=0|1, fcvars=, fclevels=, steps=, date=, time=, model=, stream=, type=, cube=0|1,
//   region=, format=netcdf|grib, out=, load=0|1
// (every key optional bar `what`; an absent key means "use GMT.jl's own default").
// `out`/`cap` carry the answer back as text: the variable catalogue ("id\tname\tunits" lines) for
// `listvars`, the request the dry run would post, or the list of files that were downloaded — and
// the error text when the call fails. Returns 1 on success, 0 on failure: the dialog is what the
// user is looking at, so it needs a real yes/no, not only the window's Errors console.
typedef int (*JuliaEcmwfFn)(void *scene, const char *params, char *out, int cap);
static JuliaEcmwfFn g_juliaEcmwf = nullptr;

// Copernicus / Essential Climate Variables (Satellite > Copernicus) -- the CDS collection
// `ecv-for-climate-change` through src/ecv.jl. A SECOND dialog (EcvDialog, 70_window.cpp, loads
// deps/ui/ecv_dialog.ui) and not a dataset of the one above, because this collection's request has
// four inputs the ERA5 request shape has not got (origin, product_type, climate_reference_period,
// time_aggregation) and no area at all; offering it in the ERA5 combo would build the request in
// ERA5's shape and the server would answer "invalid request". Everything AFTER the JSON body -- the
// naming, the job, the polling, the file door -- is the ECMWF tool's own, called as it stands.
// NEWLINE-separated "key=value" block:
//   what=catalog|dryrun|download|poll|finish,
//   vars=<comma-separated>, origin=, product=, refperiod=, timeagg=,
//   years=<one, a list, or first:last>, months=<same, empty = all twelve>,
//   format=netcdf4|grib, out=, load=0|1
// (every key optional bar `what`). `out`/`cap` carry the answer back as text: the per-input value
// lists ("input\tv1,v2,..." lines) for `catalog`, the JSON body for `dryrun`, the poll state, or the
// files that landed -- and the error text when the call fails. 1 on success, 0 on failure.
typedef int (*JuliaEcvFn)(void *scene, const char *params, char *out, int cap);
static JuliaEcvFn g_juliaEcv = nullptr;

// Sentinel Hub imagery (Satellite > Copernicus) — a port of the QGIS SentinelHub plugin through
// src/sentinelhub.jl. ONE callback for the whole dialog (SentinelHubDialog, 70_window.cpp, loads
// deps/ui/sentinelhub_dialog.ui), `what` says what is being asked for.
// NEWLINE-separated "key=value" block:
//   what=login|configs|layers|getimage|download,
//   url=<service base URL>, id=, secret=, savecred=0|1,
//   config=<instance id>, layer=<layer id>, crs=, priority=, maxcc=, size=,
//   t0=, t1=, exact=0|1, x0=, x1=, y0=, y1=,
//   fmt=PNG|JPEG|TIFF, resx=, resy=, folder=, logo=0|1, load=0|1
// (every key optional bar `what`). `out`/`cap` carry the answer back as text: the login report, an
// "id\tname"-per-line catalogue for the two combos, the path of the image that landed — and the
// error text when the call fails. Returns 1 on success, 0 on failure, for the same reason the
// ECMWF one does: the dialog needs a yes/no, not only the window's Errors console.
typedef int (*JuliaSentinelHubFn)(void *scene, const char *params, char *out, int cap);
static JuliaSentinelHubFn g_juliaSentinelHub = nullptr;

// Satellite ground tracks (the Satellite menu) — SGP4/SDP4 through src/satellite.jl, over the C in
// deps/src/satellite.cpp. ONE callback for the whole dialog (SatelliteDialog, 70_window.cpp, loads
// deps/ui/satellite.ui), same shape as the Sentinel Hub one above; `what` says what is being asked.
// NEWLINE-separated "key=value" block:
//   what=list|plot
//   src=file|url,  path=<TLE file>,  url=<any URL returning TLE text>
//   sel=<comma-separated 0-based indices into the list the `list` call returned>
//   start=epoch|now,  span=<number>,  spanmode=revs|minutes|hours,  step=<seconds>
// `out`/`cap` carry the answer back as text: for `list`, one satellite name per line, in the order
// `sel` indexes; for `plot`, a one-line report for the dialog's status label. On failure it is the
// error text. Returns 1 on success, 0 on failure — the dialog needs a yes/no, not just the console.
typedef int (*JuliaSatelliteFn)(void *scene, const char *params, char *out, int cap);
static JuliaSatelliteFn g_juliaSatellite = nullptr;

// Satellite > Remote sensing (src/RemoteS/remotes_gui.jl over InteractiveGMT.RemoteS). ONE callback
// for every dialog of that submenu (RemoteSDialog, 70_window.cpp), same shape as the Satellite one.
// The dialog is GENERIC: it knows no tool. Request, NEWLINE-separated "key=value":
//   tool=<name of the .ui: remotes_<tool>.ui>,  what=init|refresh|<suffix of the run_ button>
//   <p_widget>=<value> for every widget named p_* (combos add <p_widget>_idx=<0-based index>)
// Answer, one directive per line, applied to the dialog as they come:
//   items:<w>=a<TAB>b  set:<w>=<v>  label:<w>=<text>  enable:<w>=0|1  status=<text>
// Returns 1 on success, 0 on failure (then `out` is the error text).
typedef int (*JuliaRemoteSFn)(void *scene, const char *params, char *out, int cap);
static JuliaRemoteSFn g_juliaRemoteS = nullptr;

// The FFT tool (Mag/Grav > FFT tool, Image > FFT Spectrum, Grid Tools > Spectrum). One request
// string does every operation: "op;grid1;grid2;newRows;newCols;coords;detrend;value" -- see
// _on_fftstuff (src/fftstuff.jl) for what each field means. Returns 1 on success, 0 on failure.
// `out`/`cap` carry a text answer back: the "size" request replies "<rows> <cols>" — the size of
// the raster the window is REALLY showing, which the host cannot know for an image (its scene
// grid layer is the flat placeholder the texture rides on, not the picture's pixel count).
typedef int (*JuliaFFTStuffFn)(void *scene, const char *params, char *out, int cap);
static JuliaFFTStuffFn g_juliaFFTStuff = nullptr;

// Gravity/Magnetic anomaly of a 3-D body (Geophysics > Magnetics > gmtgravmag3d) — GMT's gmtgravmag3d
// (Okabe 1979) through GMT.jl's `gravmag3d` (src/gravmag3d.jl). The dialog (GravMag3DDialog,
// 70_window.cpp, loads deps/ui/gravmag3d_dialog.ui) hands a NEWLINE-separated "key=value" block:
//   bodykind=geom|file|memfv, bodies=shape,params|shape,params (geom), file=+filekind=raw|index|stl,
//   onebased, noswap, mode=grav|mag, density= or magparams=f_dec/f_dip/m_int/m_dec/m_dip,
//   region=w/e/s/n, inc=xinc[/yinc], geog, zobs, level, thickness, radius, track, outfile
// (every key but bodykind/mode optional — an absent key means "don't pass that option to GMT").
// The result grid is added to `scene` as a new derived variable; a `track` run produces a table
// window instead. Returns 1 on success, 0 on failure — same real yes/no contract as g_juliaRtp3D,
// since the dialog, not the parent viewer's Errors console, is what the user is looking at.
// nullptr to detach.
typedef int (*JuliaGravMag3DFn)(void *scene, const char *params);
static JuliaGravMag3DFn g_juliaGravMag3D = nullptr;

// Same anomaly, body described by GRIDS instead of triangles (Geophysics > Magnetics >
// grdgravmag3d) — GMT's grdgravmag3d through GMT.jl (src/grdgravmag3d.jl). The dialog
// (GrdGravMag3DDialog, 70_window.cpp, loads deps/ui/grdgravmag3d_dialog.ui) hands a NEWLINE-separated
// "key=value" block: top=path|selected, bottom=path (two-grid mode), mode=grav|mag, density= or
// magparams=f_dec/f_dip/m_int/m_dec/m_dip (+ component=t|x|y|z|h, igrf=+i|+n, maggrid=path — GMT
// takes several -H, Julia assembles them), zlevel=bottom|top, region=w/e/s/n, inc=xinc[/yinc], geog,
// thickness, pad, zobs, radius, threads, track, outfile. Absent key = don't pass that option.
// Returns 1 on success, 0 on failure, same contract as g_juliaGravMag3D. nullptr to detach.
typedef int (*JuliaGrdGravMag3DFn)(void *scene, const char *params);
static JuliaGrdGravMag3DFn g_juliaGrdGravMag3D = nullptr;

// Continuous Reduction To the Pole / differential RTP (Geophysics > Magnetics > grdredpol) — GMT's
// grdredpol supplement, driven by src/grdredpol.jl in MONOLITHIC mode (GMT.jl has no verbose wrapper
// for it). The dialog (GrdRedPolDialog, 70_window.cpp, loads deps/ui/grdredpol_dialog.ui) hands a
// NEWLINE-separated "key=value" block: input=path|selected, year= (IGRF mode) or constdec=/constdip=
// (constant mode), incgrid=/decgrid= (Ei/Ed, either mode), filter=m/n, window=, boundary=m|r,
// notaylor=1, region=w/e/s/n, outfile=, filterfile=. Absent key = don't pass that option.
// Returns 1 on success, 0 on failure, same contract as the two gravmag callbacks. nullptr to detach.
typedef int (*JuliaGrdRedPolFn)(void *scene, const char *params);
static JuliaGrdRedPolFn g_juliaGrdRedPol = nullptr;

// "Open full manual page" — the little green ? disk every module dialog carries in its lower-left
// corner (addManualButton, 70_window.cpp). `name` is the GMT module name; Julia opens that module's
// page under https://www.generic-mapping-tools.org/GMTjl_doc/. Returns 1 if the page was opened.
// nullptr to detach.
typedef int (*JuliaOpenManualFn)(const char *name);
static JuliaOpenManualFn g_juliaOpenManual = nullptr;

// A band row's "Load band" (Scene Objects, under a cube's group): add band `band` (1-based) of the
// element named `owner` to this window as an element of its own. Host: drop.jl `_on_band_row`.
typedef void (*JuliaBandRowFn)(void *scene, const char *owner, int band);
static JuliaBandRowFn g_juliaBandRow = nullptr;

// A table row's menu (Scene Objects, under the group of the element that carries it): `action` 1 = Show
// table, 2 = Plot in the X,Y tool, 3 = Save as, on table `table` (1-based) of element `owner`.
// Host: drop.jl `_on_table_row`.
typedef void (*JuliaTableRowFn)(void *scene, const char *owner, int table, int action);
static JuliaTableRowFn g_juliaTableRow = nullptr;
// The layer slider follows the layered element made active (cubeSliderFollow): Julia retargets the slider
// to the cube/image series named, keeping that element's own current layer. Same signature as the slider's.
static void (*g_juliaCubeFollow)(void *scene, const char *name) = nullptr;

// grdgradient (GMT menu) — directional derivative / slope / aspect of the window's grid, via GMT.jl's
// `grdgradient` (src/grdgradient.jl). The dialog (GrdGradientDialog, 70_window.cpp, loads
// deps/ui/grdgradient_dialog.ui) hands a NEWLINE-separated "key=value" block: azim=/azim2= (plain
// directional derivative) or finddir=<flags>[+slope=1] (slope/aspect mode), boundary=g|p|n,
// norm=linear|laplace|cauchy with amp=/sigma=/offset=. Absent key = don't pass that option. The
// result is added to `scene` as a new derived grid, named for what was computed. Returns 1 on
// success, 0 on failure. nullptr to detach.
typedef int (*JuliaGrdGradientFn)(void *scene, const char *params);
static JuliaGrdGradientFn g_juliaGrdGradient = nullptr;

// Illumination / Hillshade (View menu) — the port of Mirone's shading_params.m: pick a GMT
// illumination model and its light vector, get back a per-node REFLECTANCE which Julia pushes down
// with gmtvtk_set_shade_intensity_h (src/hillshade.jl). The dialog (HillshadeDialog, 70_window.cpp)
// hands a NEWLINE-separated "key=value" block: model=1..10 (1 VTK (PBR), 2 grdgradient classic,
// 3 grdgradient Lambertian, 4 Lambertian with lighting, 5 Hillshade grdimage, 6 Hillshade Lambert,
// 7 Shade (PBR), 8 false colour, 9 dynamic range compression, 10 remove), azim=, elev=,
// ambient=/diffuse=/specular=/shine= (model 4), azimR=/azimG=/azimB= + oldalgo=0|1 + amp= (model 8),
// wavelength= (model 9). Models 1 and 5-7 are the relief looks, applied in C++, so they never come
// through here. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaHillshadeFn)(void *scene, const char *params);
static JuliaHillshadeFn g_juliaHillshade = nullptr;

// Movie tool (Tools > Make movie; MovieDialog in 70_window.cpp loads deps/ui/movie_dialog.ui).
// The dialog hands a NEWLINE-separated "key=value" block to src/moviedlg.jl, which turns it into the
// one `movie(...)` call the scripted API uses -- the dialog never renders a frame or writes a file
// itself, so a movie made from the menu and one made from the console go through the same scheduler.
// Keys: source=orbit|layers|grids, then per source (orbit) frames=, az=, el=; (layers) from=, to=,
// step=; (grids) grid=<path> repeated once per frame. Common: name=, format=, rate=, clean=,
// label=<GMT -L spec>, progress=<GMT -P spec>. Returns 1 on success, 0 on failure.
//
// "op=nlayers" is the one QUERY it answers: the number of layers in whatever cube the window holds,
// or 0 for none. The dialog asks through this SAME channel rather than being handed a copy to keep in
// the Scene -- a second copy of a count that already exists on the host is a value with two sources,
// and it goes stale the moment a cube is loaded or swapped behind the dialog's back.
typedef int (*JuliaMovieFn)(void *scene, const char *params);
static JuliaMovieFn g_juliaMovie = nullptr;

// JIT WARM-UP (src/warmup.jl). Julia compiles a tool's code the first time it RUNS, so the first
// press of a dialog's action button pays several seconds that have nothing to do with the maths.
// The fix is to start that compilation when the DIALOG OPENS, in a background task: the seconds the
// user spends picking a model and a light direction are seconds the compiler is already working.
// warmupTool() is the one call a menu action makes; everything else (which functions, and whether a
// second thread is available) is decided in Julia. It returns IMMEDIATELY — it only spawns a task —
// so it is safe to call straight from a menu handler, and it is a no-op when Julia has not
// registered a warm-up for that tool name, or has already run it once this session.
typedef void (*JuliaWarmupFn)(const char *tool);
static JuliaWarmupFn g_juliaWarmup = nullptr;
static void warmupTool(const char *tool) { if (g_juliaWarmup) g_juliaWarmup(tool); }

// grdseamount (GMT menu) — synthetic seamounts from a table of parameters, via GMT.jl's
// `grdseamount` (src/grdseamount.jl). The dialog (GrdSeamountDialog, 70_window.cpp, loads
// deps/ui/grdseamount_dialog.ui) hands a NEWLINE-separated "key=value" block: table=path or
// record=lon/lat/[azimuth/semimajor/semiminor|radius]/height, region, inc, shape, elliptical,
// flattening or flatcol, unit, level, levelnan, normalize, mask+maskout/maskin/maskscale,
// liststats, time+buildmode+list, densities+densify/denspower/densitygrid/densityout, outgrid.
// Absent key = don't pass that option. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGrdSeamountFn)(void *scene, const char *params);
static JuliaGrdSeamountFn g_juliaGrdSeamount = nullptr;

// Import *.gmt/*.nc cruise track file(s) (Geophysics > Magnetics), port of Mirone's
// GeophysicsImportGmtFile_CB (mirone.m) — plots the navigation (lon/lat) of MGD77+ netCDF cruise
// files. `path` is either the single file picked, or a list-file (one path per line, "#"-prefixed
// lines are comments) when `isList` is nonzero. Julia resolves each file, reads it via GMT.jl's own
// mgd77list, and adds it as a line overlay; a list producing more than one track groups them under
// one master handle named for the list file (SACRED_LAW master-handle-per-file). nullptr -> the menu
// entries report "callback not registered".
typedef void (*JuliaImportGmtFn)(void *scene, const char *path, int isList);
static JuliaImportGmtFn g_juliaImportGmt = nullptr;

// Clip Grid (Grid Tools), port of Mirone's src_figs/ml_clip.m. The dialog (ClipGridDialog,
// 70_window.cpp, loads deps/ui/clipp_grid.ui) hands "below;above;belowVal;aboveVal;inBetween;stretch"
// to Julia (_on_clipgrid, src/clipgrid.jl): grid nodes < below get belowVal, > above get aboveVal
// (empty value = that side not clipped, "NaN" is a valid replacement); inBetween replaces the
// [below,above] band by belowVal instead; stretch contrast-clamps both sides to [below,above]. The
// clipped result is added to `scene` as a NEW derived grid. Returns 1 on success, 0 on failure
// (same real yes/no contract as g_juliaRtp3D — the dialog reports it, the parent's Errors console
// may be on a window the user isn't looking at). nullptr to detach.
typedef int (*JuliaClipGridFn)(void *scene, const char *params);
static JuliaClipGridFn g_juliaClipGrid = nullptr;

// Binarize (Image menu), port of Mirone's src_figs/thresholdit.m. The dialog (BinarizeDialog,
// 70_window.cpp, loads deps/ui/binarize.ui) hands "op;arg;arg" to Julia (_on_binarize,
// src/binarize.jl), which owns the grey image, the current mask and its one-level undo:
//   init                       grab this window's image, push back the histogram + first mask
//   method;<name>;<revert>     otsu|maxent|mince|isodata|triangle -> level, mask (level pushed back)
//   level;<level>;<revert>     single-line threshold (the histogram line was dragged)
//   window;<lo>;<hi>;<revert>  in-window band threshold (the histogram box was dragged/resized)
//   revert;<0|1>               complement the CURRENT mask (Mirone check_revert_CB)
//   dust;<size>   fill   label;<n>   undo
//   ok;<applyOrig>;<useAlpha>  commit: new mask element, or mask the source image (alpha or bg fill)
// `dlg` is the dialog (BinarizeDialog*) so Julia can push the histogram/preview back into it
// (gmtvtk_binarize_set_histogram / gmtvtk_binarize_set_preview), same shape as g_juliaLidar.
// Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaBinarizeFn)(void *scene, void *dlg, const char *params);
static JuliaBinarizeFn g_juliaBinarize = nullptr;

// Tools > Vector Wizard (potrace, src/potrace + src/vectorwizard.jl). The dialog (VectorWizardDialog,
// 70_window.cpp, deps/ui/vector_wizard.ui) hands Julia (_on_vectorwizard) three '\n'-separated lines,
// "op \n arg \n key=value,key=value…":
//   init    <image name|"">   pick the source (the image on display, else the picture a grid is
//                             drawn as), push back its description + the first preview
//   preview                   push back the pixels each layer will be traced from
//   trace                     trace, add the layers to this window as filled overlays
//   save    <path>            trace, write SVG / EPS / GMT by the path's extension
// Julia pushes the preview (gmtvtk_vectorwizard_set_preview) and the status lines
// (gmtvtk_vectorwizard_set_text) back into `dlg`. Returns 1 on success, 0 on failure.
typedef int (*JuliaVectorWizardFn)(void *scene, void *dlg, const char *params);
static JuliaVectorWizardFn g_juliaVectorWizard = nullptr;

// "Image -> Show Histogram" (port of Mirone's src_figs/image_histo.m). The dialog (ImageHistoDialog,
// 70_window.cpp, deps/ui/image_histo.ui) extracts the pixels the window is DISPLAYING — the only
// part that must happen in C++, since a grid's rendered colours live in VTK — and hands them here.
// Julia counts them with `GMT.histogray`, the SAME single histogram function the Binarize dialog
// uses (SACRED_LAW: one quantity, one function — no C++ re-implementation), and pushes the 256 bins
// per band straight back with gmtvtk_histo_set_counts.
//   `px`   pixel-interleaved bytes, `nb` components each, `npix` pixels
//   `dlg`  the ImageHistoDialog* to push the counts into
//   `name` the Scene Objects name of the displayed image, so Julia can count the IMAGE's own data
//          instead (a 16-bit band is DISPLAYED as an 8-bit copy, a one-band picture as RGBA) and set
//          the band count and X-axis data range with gmtvtk_histo_set_bands
//   `displayed` 0 = the image's own data (a 16-bit band: its DNs; Julia then reveals the dialog's
//          "Show it in 0-255" button with gmtvtk_histo_offer_display8); 1 = that button's window: the
//          8-bit copy the window actually DISPLAYS
// Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaImageHistoFn)(void *scene, void *dlg, const unsigned char *px, int npix, int nb,
                                 const char *name, int displayed);
static JuliaImageHistoFn g_juliaImageHisto = nullptr;

// "Image -> Show Histogram -> Grid": on a window showing a GRID, the histogram of that grid's own z
// values (the "Image" entry beside it is the histogram of its rendered colours). fn(scene, nbins): the host
// resolves the displayed grid itself (savefile.jl `_active_grid`) and plots it in the X,Y tool.
typedef void (*JuliaGridHistoFn)(void *scene, int nbins);
static JuliaGridHistoFn g_juliaGridHisto = nullptr;

// "Image -> Image Enhance -> 1 - Indexed and RGB" (port of Mirone src_figs/image_enhance.m). The
// dialog (ImageEnhanceDialog, 70_window.cpp, deps/ui/image_enhance.ui) owns the contrast WINDOW (a
// display state) and sends every PIXEL operation here as "op;args":
//   init;<name>                     load the image, histogram each band, hand back its data range
//                                   and its auto-stretch limits
//   contrast;lo;hi;lo;hi;lo;hi      imadjust with each band's window -> a new stretched image
//   decorr                          decorrelation stretch (2% outliers) -> a new image
//   scatter                         the 3-band scatter plot (push_scaterPlot_CB)
//   close                           the dialog went away; drop its state
// `dlg` is the ImageEnhanceDialog* so Julia can push the histograms (gmtvtk_enhance_set_band) and
// the auto-stretch limits (gmtvtk_enhance_set_auto_limits) back into it. Returns 1/0. nullptr to detach.
typedef int (*JuliaImageEnhanceFn)(void *scene, void *dlg, const char *params);
static JuliaImageEnhanceFn g_juliaImageEnhance = nullptr;

// "Image > Image resize" (port of Mirone src_figs/imageresize.m). params = "op;args":
//   "init;<name>"                    -> Julia answers with gmtvtk_resize_set_size(dlg, w, h)
//   "resize;<name>;<w>;<h>;<method>" -> gdalwarp -ts w h -r <method> into a new image row
// method is a gdalwarp -r name (near|bilinear|cubic|average), so the four entries of Mirone's
// popup_resampMethod arrive as what GDAL is going to be asked for, decided in ONE place (the dialog).
typedef int (*JuliaImageResizeFn)(void *scene, void *dlg, const char *params);
static JuliaImageResizeFn g_juliaImageResize = nullptr;

// "Image > Shape detector" (port of Mirone src_figs/floodfill.m — the magic wand). params =
//   "<op>;<name>;<tol>;<conn>;<dilate>;<mahal>;<mode>;<minpts>;<bg>;x1,y1[;x2,y2…]"
// op = "seed" (one point) | "multi"; mode = 0 digitize / 1 colour segmentation / 2 mask. The seeds
// are WORLD coordinates: the viewer picks the point, Julia (src/floodfill.jl) owns every pixel.
typedef int (*JuliaFloodFillFn)(void *scene, const char *params);
static JuliaFloodFillFn g_juliaFloodFill = nullptr;

// "Image > K-means classification" (port of Mirone src_figs/classificationfig.m). params = "op;args":
//   "compute;<name>;<supervised>;<nClasses>;<nNeighbors>;x1,y1[;x2,y2…]"
//        supervised = 1: the seeds ARE the initial centres (click-define); their colour is the mean
//        over an nNeighbors-wide window. supervised = 0: nClasses random centres. Julia answers with
//        gmtvtk_classify_set_classes(dlg, k) so the listbox can offer the classes it found.
//   "isolate;<name>;<asMask>;<r>,<g>,<b>;<c1>[,<c2>…]"      push_getClass_CB
// `dlg` is the ClassificationDialog* for that answer. Returns 1/0. nullptr to detach.
typedef int (*JuliaClassifyFn)(void *scene, void *dlg, const char *params);
static JuliaClassifyFn g_juliaClassify = nullptr;

// The Adjust Contrast dialog's ScaterPlot (push_scaterPlot_CB). It plots the bands the user is
// LOOKING AT — after a Decorrelation Stretch that is the decorrelated image — so the pixels come
// from sceneDisplayedRGB, the SAME "what is on screen" reader "Image -> Show Histogram" uses, and
// NOT from anything the dialog remembered. `px` is pixel-interleaved, `nb` components per pixel.
typedef int (*JuliaRgbScatterFn)(void *scene, const unsigned char *px, int npix, int nb,
                                 const char *label);
static JuliaRgbScatterFn g_juliaRgbScatter = nullptr;

// Empilhador (Tools), port of Mirone's src_figs/empilhador.m. The dialog (EmpilhadorDialog,
// 70_window.cpp, loads deps/ui/empilhador.ui) hands a newline-separated "key=value" block to Julia
// (_on_empilhador, src/empilhador.jl), which calls GMT.jl's `empilhador`:
//   list=<the list file, or a wildcard request>      | file<i>=<path>   (files picked one by one)
//   order<i>=<list-file column 1>  (only after the user drag-reordered a list file's rows)
//   out=<output file>            fmt=netcdf|vtk|tiff|vrt
//   region=<w/e/s/n>             (absent when "Use sub-region?" is off)
//   l2=0|1   config=0|1   quality=<-2..2>   bitflags=0|1   inc=<cell size>   ncells=<n>
// Returns 1 on success, 0 on failure -- same yes/no contract as g_juliaClipGrid, and for the same
// reason: the dialog has to report it, the parent's Errors console may be on another window.
// nullptr to detach.
typedef int (*JuliaEmpilhadorFn)(void *scene, const char *params);
static JuliaEmpilhadorFn g_juliaEmpilhador = nullptr;

// Grid calculator (Grid Tools), port of Mirone's src_figs/grid_calculator.m. The dialog
// (GridCalculatorDialog, 70_window.cpp, loads deps/ui/grid_calculator.ui) hands a newline-separated
// "key=value" block to Julia (_on_gridcalc, src/gridcalc.jl):
//   expr=<the expression, grid names written &name or &{name with blanks}>
//   base=<Scene Objects label of the window's base grid, so &thatname resolves>
//   file<i>=<path>       (one per grid added with "Load Grid"; matched by file NAME in the expr)
// The result is added to `scene` as a NEW derived grid (SACRED_LAW derived-variable display law).
// Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGridCalcFn)(void *scene, const char *params);
static JuliaGridCalcFn g_juliaGridCalc = nullptr;

// Synthetic terrain (Grid Tools). SynthTerrainDialog (70_window.cpp, loads deps/ui/synth_terrain.ui)
// hands a newline-separated "key=value" block to Julia (_on_synthterrain, src/synthterrain.jl):
// x0 x1 y0 y1 dx dy (output lattice), z0 z1 (height span), feature (% of the larger side), lowlands,
// hillslope, concavity, seed — or "auto=1" alone (Julia's defaults, a new seed). Returns 1/0.
// Registered lazily (warm_register "synthterrain"), never at start-up.
typedef int (*JuliaSynthTerrainFn)(void *scene, const char *params);
static JuliaSynthTerrainFn g_juliaSynthTerrain = nullptr;

// grdtrend (GMT menu), dialog laid out after Mirone's src_figs/grdtrend_mir.m. GrdTrendDialog
// (70_window.cpp, loads deps/ui/grdtrend_dialog.ui) hands a newline-separated "key=value" block to
// Julia (_on_grdtrend, src/grdtrend.jl): what=trend|diff|weights, model=<n>, robust, protectnans,
// axis=|x|y, region, wfile (+ sigma), outfile, grid (the DISPLAYED layer's label). The result is
// added to `scene` as a NEW derived grid. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGrdTrendFn)(void *scene, const char *params);
static JuliaGrdTrendFn g_juliaGrdTrend = nullptr;

// grdfft (GMT menu), the 2-D FFT of the window's grid. GrdFFTDialog (70_window.cpp, loads
// deps/ui/grdfft_dialog.ui) hands a newline-separated "key=value" block to Julia (_on_grdfft,
// src/grdfft.jl). `mode` is the outcome the dialog's two radios pick:
//   grid      azim (-A), upward (-C), dfdz + dfdz_val (-D), integrate + integrate_val (-I),
//             noop (-Q), scale (-S) and filter (the whole -F string, shape + wavelengths)
//   spectrum  espec (the whole -E string) and an optional grid2 -> the 17-column cross-spectrum
// plus the shared -N block (fftdim, detrend, extend, taper, fftverbose), mgal45 (-M), geog (-fg),
// outfile and grid (the DISPLAYED layer's label). A grid result is added to `scene` as a NEW derived
// grid; a spectrum goes to the Data Viewer and the X,Y plot tool. Returns 1 on success, 0 on
// failure. nullptr to detach.
typedef int (*JuliaGrdFFTFn)(void *scene, const char *params);
static JuliaGrdFFTFn g_juliaGrdFFT = nullptr;

// trend2d (GMT menu), the TABLE twin of grdtrend: fit a [weighted] [robust] polynomial z = f(x,y)
// to scattered x,y,z points. Trend2DDialog (70_window.cpp, loads deps/ui/trend2d_dialog.ui) hands a
// newline-separated "key=value" block to Julia (_on_trend2d, src/trend2d.jl): infile, headers and
// toggle (the file's own reading, as in Interpolate), model + robust (-N n[+r]), iterate +
// confidence (-I), condition (-C), weights (-W, "plain"|"+s"|"+w"), then either params=1 (-Fp, the
// model parameters) or one col_<letter>=1 per ticked output column (-Fxyzmrw) with plotpts, plus
// outfile. The result goes to the window's Data Viewer (and optionally onto the map as points).
// Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaTrend2DFn)(void *scene, const char *params);
static JuliaTrend2DFn g_juliaTrend2D = nullptr;

// Make CPT (GMT menu), ONE dialog over makecpt AND grd2cpt. CptBuildDialog (70_window.cpp, loads
// deps/ui/cpt_build_dialog.ui) hands a newline-separated "key=value" block to Julia (_on_cptbuild,
// src/cptbuild.jl): mode=make|grd (where the z range comes from — the boxes, or the window's grid),
// master (a GMT master name or a .cpt path), then either tmin/tmax/tinc/tmod (-T) or
// nlevels/cdf/lmin/lmax/symmetric (-E, -L, -S), plus the options both modules share — continuous
// (-Z), log (-Q), invert (-I), colormodel (-F), glo/ghi (-G), alpha + alphaall (-A), bfn (-D/-M/-N),
// categorical + wrap (-W) — and finally what to DO with the palette: apply (recolour the layer named
// by grid, addressed by gridsel over zmin..zmax) and/or outfile. Returns 1 on success, 0 on failure.
// nullptr to detach.
typedef int (*JuliaCptBuildFn)(void *scene, const char *params);
static JuliaCptBuildFn g_juliaCptBuild = nullptr;

// grdhisteq (GMT menu), histogram equalization of the window's grid. GrdHistEqDialog
// (70_window.cpp, loads deps/ui/grdhisteq_dialog.ui) hands a newline-separated "key=value" block to
// Julia (_on_grdhisteq, src/grdhisteq.jl): mode=grid|table (the module's own two outputs, one of
// which it requires), flavour=cells|gaussian (equal-area cell indices with ncells + quadratic, or
// normal scores with an optional norm — which GMT refuses to mix with the other two), region, and
// grid (the DISPLAYED layer's label), plus outfile. A grid result is added to `scene` as a NEW
// derived grid; the level table goes to the Data Viewer. Returns 1 on success, 0 on failure.
// nullptr to detach.
typedef int (*JuliaGrdHistEqFn)(void *scene, const char *params);
static JuliaGrdHistEqFn g_juliaGrdHistEq = nullptr;

// xyz2grd (GMT menu), a TABLE whose points already sit on the nodes -> a grid. Xyz2GrdDialog
// (70_window.cpp, loads deps/ui/xyz2grd_dialog.ui) hands a newline-separated "key=value" block to
// Julia (_on_xyz2grd, src/xyz2grd.jl): infile plus how to READ it (headers, incols, toggle, and the
// one-column zflags = the module's -Z), the geometry it is sampled on (region, inc, pixel, geog),
// amode (-A: what to do when several records land on one node) and the grid header fields
// (dxname/dyname/dzname/dtitle/dremark -> -D), plus outfile. The new grid is added to `scene` as a
// derived grid. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaXyz2GrdFn)(void *scene, const char *params);
static JuliaXyz2GrdFn g_juliaXyz2Grd = nullptr;

// grdfill (GMT menu), filling the holes in the window's grid. GrdFillDialog (70_window.cpp, loads
// deps/ui/grdfill_dialog.ui) hands a newline-separated "key=value" block to Julia (_on_grdfill,
// src/grdfill.jl): mode=fill|list (the module's own two outcomes), and for a fill the algorithm
// (algo=c|n|s|g with its own value/radius/tension/gridfile -> -A), or for a list polygons + draw
// (-L / -Lp, the polygons optionally drawn on the map as their own line layer), plus nodata (-N:
// what counts as a hole, NaN by default), region, outfile and grid (the DISPLAYED layer's label).
// A filled grid is added to `scene` as a NEW derived grid; a hole list goes to the Data Viewer.
// Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGrdFillFn)(void *scene, const char *params);
static JuliaGrdFillFn g_juliaGrdFill = nullptr;

// gravfft (GMT menu), the spectral potential-field tool. GravFFTDialog (70_window.cpp, loads
// deps/ui/gravfft_dialog.ui) hands a newline-separated "key=value" block to Julia (_on_gravfft,
// src/gravfft.jl). The tab in front is `mode`:
//   surface  density (a value or a grid) -> the geopotential of the window's surface
//   flexure  te/rhol/rhom/rhow/rhoi + zm/zl -> the isostatic response; moho (+m), flextopo (Q) and
//            subplate (S) pick WHICH result
//   admitt   grid2 (the gravity|geoid grid) + iflags (the -I letters) -> the admittance|coherence
//   theo     cn/clambda/cdepth/cmodel/cwave -> the theoretical curve alone, no grid read at all
// plus the shared field (the -F argument), terms, level, geog, the -N block (fftdim, detrend,
// extend, taper, fftverbose), outfile and grid (the DISPLAYED layer's label). A grid result is added
// to `scene` as a NEW derived grid; a spectrum goes to the Data Viewer and the X,Y plot tool.
// Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGravFFTFn)(void *scene, const char *params);
static JuliaGravFFTFn g_juliaGravFFT = nullptr;

// grdrotater (GMT menu), reconstructing the window's geographic grid by an Euler rotation (the
// spotter supplement). GrdRotaterDialog (70_window.cpp, loads deps/ui/grdrotater_dialog.ui) hands a
// newline-separated "key=value" block to Julia (_on_grdrotater, src/grdrotater.jl):
// emode=pole|file|plates with elon/elat/eangle, efile or eplates (the three forms of -E) plus
// invert (+i); polyfile (-F, rotate only what is inside it), time (-T, one reconstruction time),
// outlineonly (-S), outline (-D) and drawoutline (put that outline on the map), region (-A),
// outfile, outoutline and grid (the DISPLAYED layer's label). The rotated grid is added to `scene`
// as a NEW derived grid. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGrdRotaterFn)(void *scene, const char *params);
static JuliaGrdRotaterFn g_juliaGrdRotater = nullptr;

// talwani2d (GMT menu), geopotential anomalies over 2-D bodies given as cross-section polygons.
// Talwani2DDialog (70_window.cpp, loads deps/ui/talwani2d_dialog.ui) hands a newline-separated
// "key=value" block to Julia (_on_talwani2d, src/talwani2d.jl): infile (the model), field=f|n|v with
// lat (-F), density (-D), zup (-A), hkm/vkm (-M), mode=lattice|track with tmin/tmax/tinc/tnum (-T)
// or trackfile (-N), level plus y25min/y25max (-Z, the last two being the 2.5-D strike extent),
// outfile and plot. The modelled profile goes to the Data Viewer and, when asked, to the X,Y plot
// tool. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaTalwani2DFn)(void *scene, const char *params);
static JuliaTalwani2DFn g_juliaTalwani2D = nullptr;

// talwani3d (GMT menu), geopotential anomalies over 3-D bodies given as stacked horizontal
// contours. Talwani3DDialog (70_window.cpp, loads deps/ui/talwani3d_dialog.ui) hands a
// newline-separated "key=value" block to Julia (_on_talwani3d, src/talwani3d.jl): infile (the
// model), field=f|n|v with lat (-F), density (-D), zup (-A), hkm/vkm (-M), geog (-fg),
// mode=grid|track|obsgrid with region/inc/pixel (-R -I -r), trackfile (-N) and plotpts, or zgrid
// (-Z<grid>), level (-Z<constant>) and outfile. A grid run adds a NEW derived grid to `scene`; a
// track run fills the Data Viewer. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaTalwani3DFn)(void *scene, const char *params);
static JuliaTalwani3DFn g_juliaTalwani3D = nullptr;

// greenspline (GMT menu), gridding (or evaluation) of scattered data with the Green's function of
// one of six splines, in 1, 2 or 3 dimensions. GreensplineDialog (70_window.cpp, loads
// deps/ui/greenspline_dialog.ui) hands a newline-separated "key=value" block to Julia
// (_on_greenspline, src/greenspline.jl): infile with headers and toggle (the table row every dialog
// of this family shares); dmode (-D), spline and tension (-S); what=grid|nodes with nodefile (-N),
// or region/inc/pixel (-R -I -r) or maskgrid (-T); approx with ckind/cvalue/cfile (-C); gradfile and
// gradformat (-A); deriv with derivdir (-Q); misfit with misfitfile and reportfile (-E); notrend and
// norestore (-L); uncert and isweight (-W); verbose; plotpts and outfile. A grid run adds a NEW
// derived grid to `scene`; a nodes run fills the Data Viewer. Returns 1 on success, 0 on failure.
// nullptr to detach.
typedef int (*JuliaGreensplineFn)(void *scene, const char *params);
static JuliaGreensplineFn g_juliaGreenspline = nullptr;

// gmtflexure (GMT menu), the flexure of a 2-D (profile) plate under a load. GmtFlexureDialog
// (70_window.cpp, loads deps/ui/gmtflexure_dialog.ui) hands a newline-separated "key=value" block to
// Julia (_on_gmtflexure, src/gmtflexure.jl): qmode=t|q|n with loadfile or qmin/qmax/qinc (-Q), te
// (-E), rhom/rhol/rhoi/rhow (-D), lbc/largs and rbc/rargs (-A), poisson and young (-Cp, -Cy), force
// (-F), water (-W), zobs (-Z), wfile (-T), varrestore (-L), curvature (-S), hkm/vkm (-M), outfile
// and plot. The profile fills the Data Viewer and, when asked, the X,Y plot tool. Returns 1 on
// success, 0 on failure. nullptr to detach.
typedef int (*JuliaGmtFlexureFn)(void *scene, const char *params);
static JuliaGmtFlexureFn g_juliaGmtFlexure = nullptr;

// grdflexure (GMT menu), the 3-D twin: flexure of a surface under a topographic load, in the
// wavenumber domain. GrdFlexureDialog (70_window.cpp, loads deps/ui/grdflexure_dialog.ui) hands a
// newline-separated "key=value" block to Julia (_on_grdflexure, src/grdflexure.jl): loadgrid with
// loadkm (+uk) and rhogrid (-H); rhom/rhol/rhoi/rhow/rhoroot (-D), beta (-S), water (-W), zobs (-Z),
// geog (-fg); te and te2 (-E), nua/ha/num (-F), maxwell (-M), nx/ny/nxy (-A), poisson and young
// (-Cp, -Cy); t0/t1/dt/tlog or tfile (-T), outfile (-G), the fftdim/detrend/extend/taper/fftverbose
// set (-N, the same keys grdfft sends), and transfer (-Q). Without times the flexure grid is added
// to `scene` as a NEW derived grid; with times the module writes one grid per time and the last one
// is loaded. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGrdFlexureFn)(void *scene, const char *params);
static JuliaGrdFlexureFn g_juliaGrdFlexure = nullptr;

// grdvolume (GMT menu), the area/volume/mean height of the window's grid against contour levels.
// GrdVolumeDialog (70_window.cpp, loads deps/ui/grdvolume_dialog.ui) hands a newline-separated
// "key=value" block to Julia (_on_grdvolume, src/grdvolume.jl): cmode=all|above|range|below|between
// (the five shapes of -C) with cval or clow/chigh/cdelta, slices (-D, a range only), base (-L),
// unit (-S), tmax (-T h|c), zfact/zshift (-Z), region, plot (draw the curves when a range produced
// several rows), outfile and grid (the DISPLAYED layer's label). The result table goes to the Data
// Viewer, and to the X,Y plot tool when asked. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGrdVolumeFn)(void *scene, const char *params);
static JuliaGrdVolumeFn g_juliaGrdVolume = nullptr;

// gravprisms (GMT menu), the geopotential field of vertically oriented rectangular prisms — read
// from a table or created here to approximate a seamount or a layer. GravPrismsDialog (70_window.cpp,
// loads deps/ui/gravprisms_dialog.ui) hands a newline-separated "key=value" block to Julia
// (_on_gravprisms, src/gravprisms.jl): source=table|create with infile and dxdy (-E), or shape (-S),
// base (-L), top (-T), dz (+z), saveprisms (+w) and quit (+q); density and contrast (-D[+c]),
// radial with href/rholo/rhohi/boost/densify/power (-H) and avedens (-W); field=f|n|v with lat (-F),
// zup (-A), hkm/vkm (-M), geog (-fg); mode=grid|track|obsgrid with region/inc/pixel (-R -I -r),
// trackfile (-N) and plotpts, or zgrid (-Z<grid>); level (-Z<constant>) and outfile. A grid run adds
// a NEW derived grid to `scene`; a track run — and a +q run, whose answer IS the prisms — fills the
// Data Viewer. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGravPrismsFn)(void *scene, const char *params);
static JuliaGravPrismsFn g_juliaGravPrisms = nullptr;

// grdvector (GMT menu), the vector field of two grids drawn over the window's map. GrdVectorDialog
// (70_window.cpp, loads deps/ui/grdvector_dialog.ui) hands a newline-separated "key=value" block to
// Julia (_on_grdvector, src/grdvector.jl): usescene with grid1, and grid2 (the two component grids,
// each a file or the name of a layer in this window); polar (-A), azimuth (-Z) and geog; incmode
// with incx/incy (-I); scalemode with scale (-S); heads with headlen/headang/norm (-Q); color, bymag
// with nclass (-C), drape, table, name; xmin/xmax/ymin/ymax (-R); outfile; and grid, the DISPLAYED
// layer's label. The arrows are added to `scene` as a line overlay (the module itself only makes
// PostScript, so the geometry is built Julia-side). Returns 1 on success, 0 on failure. nullptr to
// detach.
typedef int (*JuliaGrdVectorFn)(void *scene, const char *params);
static JuliaGrdVectorFn g_juliaGrdVector = nullptr;

// Earth regions (Tools menu), GMT.jl's `earthregions`: a named geographic region out of its
// collections, brought back as data or as boundaries. EarthRegionsDialog (70_window.cpp, loads
// deps/ui/earthregions_dialog.ui) hands a newline-separated "key=value" block to Julia
// (_on_earthregions, src/earthregions.jl): mode=list with collection (print that collection's
// codes and names to the window's message pane), or mode=raster|region with code, exact, round,
// country and name — plus, for a raster, dataset, res and registration. A raster is added to
// `scene` as a new layer (grid or image); mode=region downloads nothing and reports the W/E/S/N,
// drawing the DCW border lines when asked. Returns 1 on success, 0 on failure. nullptr to detach.
// `dlg` is the EarthRegionsDialog that asked, so a listing can be handed straight back to IT (via
// gmtvtk_earthregions_set_listing) instead of being shouted into the window at large — the same
// dialog-pointer shape the image-histogram callback uses.
typedef int (*JuliaEarthRegionsFn)(void *scene, void *dlg, const char *params);
static JuliaEarthRegionsFn g_juliaEarthRegions = nullptr;

// GADM (Geography menu), GMT.jl's `gadm`: the administrative units of a country, from the gadm.org
// database. GadmDialog (70_window.cpp, loads deps/ui/gadm_dialog.ui) hands a newline-separated
// "key=value" block to Julia (_on_gadm, src/gadm.jl): mode=names (print the children of what is
// asked for, back into the dialog through gmtvtk_gadm_set_listing) or mode=plot (add the boundaries
// to `scene` as a line overlay). Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGadmFn)(void *scene, void *dlg, const char *params);
static JuliaGadmFn g_juliaGadm = nullptr;

// DGT LIDAR (Tools menu), GMT.jl's `dgt_lidar` / `dgt_mosaic`: Portugal's national LIDAR survey,
// downloaded from the DGT CDD portal and optionally mosaicked. DgtLidarDialog (70_window.cpp, loads
// deps/ui/dgt_lidar_dialog.ui) hands a newline-separated "key=value" block to Julia (_on_dgt,
// src/dgtlidar.jl): mode=download (the region, collection, output_dir, compress, delay, latest, dry
// and the account, plus the mosaic keys when the Mosaic box is ticked) or mode=mosaic (the same
// region/collection over tiles ALREADY on disk -- no download, no account). A mosaic that comes back
// as a grid is added to `scene` as a new layer. Returns 1 on success, 0 on failure. nullptr detaches.
// `dlg` is the DgtLidarDialog that asked, so progress lines go back into ITS log pane
// (gmtvtk_dgt_log) instead of the window at large -- the same dialog-pointer shape the Tiles Tool uses.
typedef int (*JuliaDgtFn)(void *scene, void *dlg, const char *params);
static JuliaDgtFn g_juliaDgt = nullptr;

// EMODNET (Tools menu): the EMODnet Bathymetry DTM over a region drawn on the map. EmodnetDialog
// (70_window.cpp) hands a newline-separated "key=value" block to Julia (_on_emodnet, src/emodnet.jl):
// mode=tiles (push the DTM's tile table back through gmtvtk_emodnet_set_tiles) or mode=download
// (region=W/E/S/N, optional outfile=: GDAL reads the tiles' pieces and mosaics them; the grid is added
// to `scene`). `dlg` is the EmodnetDialog that asked; progress goes back to it (gmtvtk_emodnet_log).
// Registered lazily (warm_register "emodnet"). Returns 1 on success, 0 on failure.
typedef int (*JuliaEmodnetFn)(void *scene, void *dlg, const char *params);
static JuliaEmodnetFn g_juliaEmodnet = nullptr;

// IPMA radar rain (Tools > PT Tools): IPMA's radar rain-rate frames of mainland Portugal, one every 5
// minutes. IpmaRadarDialog (70_window.cpp) hands a newline-separated "key=value" block to Julia
// (_on_ipma, src/ipmaradar.jl): mode=latest (the newest frame IPMA lists), mode=fetch start= end= (the
// frames come back one by one through gmtvtk_ipma_add_frame) or mode=save frames= file= (one netCDF
// cube). Times are "yyyy-MM-dd HH:mm". `out`/`cap` carry the answer text back, or the error text.
// Registered lazily (warm_register "ipma"). Returns 1 on success, 0 on failure.
typedef int (*JuliaIpmaFn)(void *scene, void *dlg, const char *params, char *out, int cap);
static JuliaIpmaFn g_juliaIpma = nullptr;

// grdlandmask (GMT menu), dialog laid out after Mirone's grdlandmask window. GrdLandmaskDialog
// (70_window.cpp, loads deps/ui/grdlandmask_dialog.ui) hands a newline-separated "key=value" block to
// Julia (_on_grdlandmask, src/grdlandmask.jl): region, inc, res, area, maskvalues, border, pixel,
// verbose, clip (mask the window's own grid instead of making a bare mask), outfile, grid. The result
// is added to `scene` as a NEW derived grid. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGrdLandmaskFn)(void *scene, const char *params);
static JuliaGrdLandmaskFn g_juliaGrdLandmask = nullptr;

// grdblend (GMT menu). GrdBlendDialog (70_window.cpp, loads deps/ui/grdblend_dialog.ui) asks Julia
// (src/grdblend.jl) two things:
//   headers(paths): `paths` newline-separated; returns one line per path, in order,
//                   "w e s n dx dy nx ny reg geog" (blank-separated), or an EMPTY line for a path
//                   that is not a readable grid. Julia owns the buffer until the next call.
//   run(scene, params): the newline-separated "key=value" block: files (TAB-separated paths, in
//                   the list's order), blendfile, region, inc, pixel, mode (f|l|o|u, empty = blend),
//                   sign (n|p, empty = all), weights (empty | w | z), scale, nodata, interp, geog,
//                   verbose, outfile. The result is added to `scene` as a NEW derived grid.
//                   Returns 1 on success, 0 on failure.
// Registered lazily (warm_register "grdblend"); grdblendWired() says whether both are set.
typedef const char *(*JuliaGrdBlendHeadersFn)(const char *paths);
typedef int (*JuliaGrdBlendFn)(void *scene, const char *params);
static JuliaGrdBlendHeadersFn g_juliaGrdBlendHeaders = nullptr;
static JuliaGrdBlendFn g_juliaGrdBlend = nullptr;
static bool grdblendWired() { return g_juliaGrdBlendHeaders && g_juliaGrdBlend; }

// grdfilter (GMT menu), dialog laid out after Mirone's Grdfilter window. GrdFilterDialog
// (70_window.cpp, loads deps/ui/grdfilter_dialog.ui) hands a newline-separated "key=value" block to
// Julia (_on_grdfilter, src/grdfilter.jl): filter (the whole -F string, code + width + modifiers),
// distance, region, inc, nans, toggle, outfile, grid (the DISPLAYED layer's label). The filtered grid
// is added to `scene` as a NEW derived grid. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaGrdFilterFn)(void *scene, const char *params);
static JuliaGrdFilterFn g_juliaGrdFilter = nullptr;

// Project (Tools menu), port of Mirone's "Projections > GDAL project" (src_figs/gdal_project.m) —
// the GDAL dropped from the name, but it IS an interface to gdalwarp. ProjectDialog (70_window.cpp,
// loads deps/ui/project_dialog.ui) hands a newline-separated "key=value" block to Julia
// (_on_project, src/project.jl):
//   s_srs=<source PROJ4/WKT/EPSG, empty = let GDAL read it off the data>
//   t_srs=<target, REQUIRED>          resample=near|bilinear|cubic|cubicspline
//   rows= cols=                       (gdalwarp -ts, used only when BOTH are given)
//   xinc= yinc=                       (gdalwarp -tr; resolution takes precedence over rows/cols)
//   projname=<the combo's label, for the Scene Objects name>
//   grid=<the DISPLAYED layer's label; empty for the base surface / an image-only window>
// The warped raster is added to `scene` as a NEW derived grid (or image), and the window's CRS is
// re-stamped to the target. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaProjectFn)(void *scene, const char *params);
static JuliaProjectFn g_juliaProject = nullptr;

// Interpolation / griding (GMT menu), dialog laid out after Mirone's Surface window
// (src_figs/griding_mir.m). InterpolationDialog (70_window.cpp, loads deps/ui/interpolation_dialog.ui)
// hands a newline-separated "key=value" block to Julia (_on_interpolate, src/interpolate.jl):
// method (surface|nearneighbor|triangulate|blockmean|blockmedian|blockmode|greenspline|sphinterpolate),
// infile, headers, region, inc, pixel, toggle, coords, radius (nearneighbor's -S, unit appended),
// verbose, plotpts, outfile, plus one "opt_<kwarg>=<value>" line per row of the method's own Options
// window. The gridded result is added to `scene` as a NEW derived grid. Returns 1 on success, 0 on
// failure. nullptr to detach.
typedef int (*JuliaInterpolateFn)(void *scene, const char *params);
static JuliaInterpolateFn g_juliaInterpolate = nullptr;
// The geometry CUBE grids its input on when Region/Spacing are left empty (src/cube.jl's own rule):
// fn(scene, path, forGrid) -> "w/e/s/n/dx/dy/nx/ny", of the swath file / datalist `path`, or of `scene`'s
// swath point cloud for "" (the 3D Soundings pane). forGrid != 0: the geometry to GRID those soundings on
// (the pane's Gridding: spacing from their density), else CUBE's. "" on failure. Julia-owned buffer, as
// JuliaGridMetaFn.
typedef const char *(*JuliaCubeMetaFn)(void *scene, const char *path, int forGrid);
static JuliaCubeMetaFn g_juliaCubeMeta = nullptr;

// Euler rotations (Plates menu). Port of Mirone's src_figs/euler_stuff.m, re-based on GMT's own
// spotter supplement (which did not exist when the Mirone code was written): every rotation and every
// bit of pole algebra is a GMT call — backtracker for the line rotations and flow lines, rotconverter
// for adding / converting / interpolating poles, mapproject -Ng for the geodetic-latitude option.
// EulerDialog (70_window.cpp, loads deps/ui/euler_stuff.ui) hands a newline-separated "key=value"
// block to Julia (_on_euler, src/plates.jl); `op` says which of the dialog's three tabs asked:
//   op=rotate  target<i>=<Scene Objects label>, one per selected line   polesfile=<GMT rotation file>
//              ages=<comma list>  agelabels=<comma list>  revert=0|1  geodetic=0|1
//              usepole=0|1  polelon= polelat= poleang=   showcmd=0|1 (report the command, run nothing)
//   op=add     p1lon= p1lat= p1ang=  p2lon= p2lat= p2ang=
//   op=interp  polesfile=<finite poles file>  poles=<inline "lon lat ang age;…" from the catalogue>
//              ages=<comma list>  outfile=<path or empty>
//   op=headerpoles  target1=<label>   — the Euler poles that line carries in its OWN header (a Mirone
//              isochron's FIN"…"/STG0"…"), answered as catalogue lines for the Poles selector
//   op=stages  poles=<inline list>  half=0|1  inverse=0|1  side=1|-1|0  geodetic=0|1  — finite poles
//              to a stage-pole FILE (rotconverter -Fs [-M0.5] [-N|-S]); answers "<path>\n<table>"
// The SAME channel carries the Plate calculator (PlateCalcDialog, Mirone's src_figs/plate_calculator.m
// — one Plates menu, one Julia door):
//   op=plates    model=<Nuvel1A|MORVEL|PB|GEODVEL|NNR|DEOS2K|REVEL>  — answers one "AB<tab>Name" line
//              per plate of that model's poles table (data/plates/<model>_poles.dat)
//   op=platepole model= fix=<abbrev> mov=<abbrev>  — the Euler pole of `mov` relative to `fix`, as
//              "lon lat rate"; empty when the two plates are the same (no motion)
//   op=platevel  polelon= polelat= polerate= lon= lat=  — the plate velocity at that point, as
//              "speed azimuth" (mm/yr and degrees cw from N, gmtpmodeler)
// …and Compute Euler pole (ComputeEulerDialog, Mirone's src_figs/compute_euler.m), same door again:
//   op=ceuler  line1= line2=<Scene Objects label or file path>  polelon= polelat= poleang=
//              lonrange= latrange= angrange=  nlon= nlat= nang=   — the search box around the pole
//              hellinger=0|1  dptol=<km>  showstats=0|1 ellipse=0|1 forcepole=0|1 colorseg=0|1
//              plotres=0|1   — signed residues of the starting pole only, no pole computed
//              residfile=<path> residfmt=nc|vtk showcube=0|1   — the (lat, lon, angle) residues cube
//              loop=0|1      — restart from the pole just found until it stops improving
//   op=ceuler_stop   — ask the running search to stop; it reports its best so far
// The brute-force search does NOT block: op=ceuler returns as soon as the worker task is running and
// the answer arrives through gmtvtk_compute_euler_progress (90_c_api.cpp). The Hellinger and
// "plot residues only" branches are synchronous and answer through gmtvtk_euler_result as usual.
// The rotated lines land in `scene` as ONE new Scene Objects group of named lines (the source line
// stays visible — a rotation is a comparison); `add`/`interp` answer through gmtvtk_euler_result.
// Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaEulerFn)(void *scene, const char *params);
static JuliaEulerFn g_juliaEuler = nullptr;

// Vector Operations (Tools menu). Port of Mirone's src_figs/line_operations.m — a command line over
// the window's line elements, with Mirone's own command language kept verbatim. LineOpsDialog
// (70_window.cpp, loads deps/ui/line_operations.ui) hands a newline-separated "key=value" block to
// Julia (_on_lineops, src/lineops.jl):
//   cmd=<the whole command, e.g. "buffer 10K NPTS=24 SIDE=left">
//   target<i>=<Scene Objects label>, one per selected line (absent for the ops that need no pick:
//             pline, scale, GMT_DB, self-crossings, delete)
// Results land in `scene` as new named elements (the additive ops) and/or replace what they consumed
// (delete, group, line2patch, stitch) — Mirone's own placement, op by op. The tool's report comes
// back through gmtvtk_lineops_result while the callback is still running (synchronous, UI thread).
// Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaLineOpsFn)(void *scene, const char *params);
static JuliaLineOpsFn g_juliaLineOps = nullptr;
static std::string g_lineOpsResult;
// Julia's answer for the tabs that have one (the summed pole, the interpolated pole table, the GMT
// command "Show GMT command" asked for). Written from Julia through gmtvtk_euler_result while the
// callback is still running — the call is synchronous on the UI thread, so the dialog simply clears
// this before calling and reads it straight after.
static std::string g_eulerResult;

// Plot seismicity (Geophysics > Seismology). Port of Mirone's earthquakes.m. The dialog
// (PlotSeismicityDialog, 70_window.cpp) hands a newline-separated "key=value" block to Julia
// (g_juliaSeismicity), which reads the catalog (USGS web query / ISF / plain-column layouts /
// Posit), filters by date/magnitude/depth/visible region and stamps the events as screen-constant
// symbol layers. nullptr -> the menu entry reports "callback not registered".
typedef void (*JuliaSeismicityFn)(void *scene, const char *params);
static JuliaSeismicityFn g_juliaSeismicity = nullptr;

// Vertical elastic deformation (Geophysics menu). Port of Mirone's Okada (1985) surface-deformation
// tool. The dialog (ElasticDialog, 70_window.cpp) hands a semicolon-separated parameter string
//   "action;coord;len;wid;strike;dip;depth;depthTop;rake;slip;hide;scc;N;q;mu;R;I"
// to Julia (g_juliaElastic) on Compute / Save fault. The compute side is not implemented yet;
// nullptr -> the menu reports "callback not registered".
typedef void (*JuliaElasticFn)(void *scene, const char *params);
static JuliaElasticFn g_juliaElastic = nullptr;

// Fault-trace endpoint recompute (Vertical elastic deformation dialog). Port of Mirone's
// edit_FaultStrike_CB / edit_FaultLength_CB (deform_mansinha.m): when the user edits the Strike or
// Length box, the fault line's end vertex must move so the drawn trace matches the typed geometry.
// Mirone solves this with vreckon (direct geodesic); we hand the fixed start point + strike + length
// (km) to Julia, which calls GMT.geod and returns "lon2/lat2" (Julia-owned buffer, copied at once).
// Geographic faults only — cartesian faults move the endpoint with plain trig C++-side, no round
// trip. Set via gmtvtk_set_faultgeom_callback; nullptr -> geographic edits leave the trace unchanged.
typedef const char* (*JuliaFaultGeomFn)(double lon1, double lat1, double strike, double len_km);
static JuliaFaultGeomFn g_juliaFaultGeom = nullptr;

// Import Trace Fault (Geophysics > Seismology > Elastic deformation). Port of Mirone's
// fault_models.m `subfault`: read a sub-fault-format file and lay its surface fault traces into the
// scene as Draw-Fault lines (isFault polylines that carry the Vertical elastic deformation dialog).
// The host menu opens a QFileDialog and hands the chosen path to Julia (g_juliaImportFault), which
// parses the file, rebuilds each downdip row's up-dip trace with GMT.geod and calls
// gmtvtk_add_fault_h back per trace. nullptr -> the menu reports "callback not registered".
typedef void (*JuliaImportFaultFn)(void *scene, const char *path);
static JuliaImportFaultFn g_juliaImportFault = nullptr;

// Import Model Slip (Geophysics > Seismology > Elastic deformation). Port of Mirone's
// fault_models.m `subfault`, full slip model: read a sub-fault-format file and lay EVERY sub-fault
// patch into the scene as a filled polygon coloured by its slip (the surface projection of each
// patch — NOT the dipping 3-D planes). The host menu opens a QFileDialog and hands the chosen path
// to Julia (g_juliaModelSlip), which parses the file, builds each patch's surface-projection quad
// with the ported circ_geo spherical forward step and calls gmtvtk_add_slip_patches_h with the whole
// batch. nullptr -> the menu reports "callback not registered".
typedef void (*JuliaModelSlipFn)(void *scene, const char *path);
static JuliaModelSlipFn g_juliaModelSlip = nullptr;

// Focal mechanisms (Geophysics > Seismology). Port of Mirone's focal_meca.m. The dialog
// (FocalMechanismsDialog, 70_window.cpp) hands a newline-separated "key=value" block to Julia
// (g_juliaFocal), which reads the chosen catalog (ISF / Aki & Richards / Harvard CMT / CMT
// .ndk), filters by magnitude/depth, computes each event's compressive/dilatational "beachball"
// patches (patch_meca.m's equal-area nodal-plane projection) and adds them via
// gmtvtk_add_meca_h. nullptr -> the menu entry reports "callback not registered".
typedef void (*JuliaFocalFn)(void *scene, const char *params);
static JuliaFocalFn g_juliaFocal = nullptr;

// Focal-mechanism GROUP properties (Scene Objects group row, left-click -> mecaGroupPropsDialog,
// 50_scene.cpp): (scene, groupName, "key=value\n…") for compcolor/dilatcolor/rimcolor/rimwidth.
// Julia removes the old batch (gmtvtk_remove_meca_group_h) and re-plots it from the ORIGINAL
// catalog params (stashed at the first plot) with these overrides merged in.
typedef void (*JuliaMecaPropsFn)(void *scene, const char *groupName, const char *params);
static JuliaMecaPropsFn g_juliaMecaProps = nullptr;

// grdsample "OR Ref grid" picker (and grid-metadata prefill). Given a grid/image path, Julia
// gmtreads its header and returns "W/E/S/N/xinc/yinc/nx/ny" (empty string on failure) so the
// dialog can fill the Griding Line Geometry boxes. The returned pointer is owned by Julia (a
// module-global buffer rooted until the next call); C++ copies it immediately, never frees it.
typedef const char* (*JuliaGridMetaFn)(const char *path);
static JuliaGridMetaFn g_juliaGridMeta = nullptr;

// grdsample Region box cross-field recompute (port of Mirone's dim_funs.m, implemented in Julia).
// Called as fn(which, state) when one of the 8 geometry boxes is edited:
//   which = "xMin|xMax|yMin|yMax|xInc|yInc|nCols|nRows"
//   state = "xMin/xMax/yMin/yMax/xInc/yInc/nCols/nRows/oneOrZero/xMinOr/xMaxOr/yMinOr/yMaxOr/dms"
// Returns the 8 recomputed fields "xMin/xMax/yMin/yMax/xInc/yInc/nCols/nRows" (same Julia-owned
// buffer convention as JuliaGridMetaFn — C++ copies immediately, never frees).
typedef const char* (*JuliaDimFunFn)(const char *which, const char *state);
static JuliaDimFunFn g_juliaDimFun = nullptr;

// 3D Cube layer selector dialog callback. Called when the user selects a layer from a 3D cube, or
// toggles the "Scale color to global min/max" checkbox (useGlobalScale != 0 -> colour by the
// whole cube's z-range instead of this slice's own). The dialog is non-modal, so the user can
// switch between layers while keeping the dialog open.
// `name` = THE CUBE the slider drives (s->cubeTarget): every cube callback names its cube, so one
// cube's slider, RAM button, save or palette can never act on another cube in the same window.
typedef void (*JuliaCubeLayerFn)(void *scene, const char *name, int layerIndex, int useGlobalScale);
static JuliaCubeLayerFn g_juliaCubeLayer = nullptr;

// "Load all in RAM" button in the cube layer dock: load the whole cube into memory so subsequent
// layer switches are instant (memory slice) instead of a per-layer disk read. Returns a status:
// 0 = loaded OK, 1 = not enough free RAM (nothing loaded), 2 = error. Julia does the RAM check.
typedef int (*JuliaCubeLoadAllFn)(void *scene, const char *name);
static JuliaCubeLoadAllFn g_juliaCubeLoadAll = nullptr;

// "Save as 3-D netCDF…" button in the same dock: write every layer of the cube, in order, as one
// 3-D netCDF at `path`. Returns 0 = written, 1 = the layers are not all the same size (not a cube,
// nothing written), 2 = failed. Julia reads whatever is not already in RAM.
typedef int (*JuliaCubeSaveFn)(void *scene, const char *name, const char *path);
static JuliaCubeSaveFn g_juliaCubeSave = nullptr;

// A palette was applied to a CUBE's base grid (Color Palettes, the Scene Objects colormap chooser —
// any road into gmtvtk_set_cpt_grid). The colour belongs to the CUBE, not to the layer that happened
// to be on screen, so Julia is handed the nodes and colours every later layer with them instead of
// the default colormap. `cz` is n values, `crgb` 3n (r,g,b in 0..1).
typedef void (*JuliaCubeCptFn)(void *scene, const char *name, const double *cz, const double *crgb, int n);
static JuliaCubeCptFn g_juliaCubeCpt = nullptr;

// "Cube layers…" item in a cube element's Scene Objects menu. A window can hold several cubes (each a
// separate surface); this asks Julia to make the NAMED cube the active one and (re)open the slider
// dock bound to it. The single per-Scene dock is retargeted, not duplicated.
typedef void (*JuliaCubeSliderFn)(void *scene, const char *name);
static JuliaCubeSliderFn g_juliaCubeSlider = nullptr;

// The Aquamoto control window (75_aquamoto.cpp) closes to HIDDEN, never destroyed; its viewer scene's
// surface handle offers "Aquamoto viewer…" to re-show it. surfaceObjectMenu (50_scene.cpp) is compiled
// before 75_aquamoto.cpp, so it reaches the window through these hooks, which 75 installs at load.
// `has` reports whether `scene` owns an Aquamoto window (gates the menu entry); `reopen` re-shows it.
struct Scene;
static bool (*g_aquamotoHasWindow)(Scene *scene) = nullptr;
static void (*g_aquamotoReopen)(Scene *scene) = nullptr;
static void (*g_aquamotoSetVisible)(Scene *scene, int on) = nullptr;   // Scene Objects handle checkbox: show/hide the window
static bool (*g_aquamotoIsVisible)(Scene *scene) = nullptr;            // current window visibility (checkbox initial state)
static void (*g_aquamotoDestroy)(Scene *scene) = nullptr;             // destroy the window (lifetime-tied to its nc cube surface)
static void (*g_aquamotoSetCmap)(Scene *scene, int side, const char *cmap) = nullptr;   // side 0=water,1=land; re-renders the current slice
// …and the same side given an ARBITRARY palette (the Color Bar row's "Color Palettes…" editor, which
// a grid's row has always offered): the palette rows + the z each sits at, straight to the host that
// paints the composite. Same act as above, said with a palette instead of a name.
static void (*g_aquamotoSetCPT)(Scene *scene, int side, const double *cz, const double *crgb, int n) = nullptr;
// Show the window with its "Benchs" tab in front, WITHOUT opening any file: what a benchmark's menu
// entry calls first, so the dialog the user is about to work in is up before any model is built.
static int (*g_aquamotoShowBenchs)(Scene *scene) = nullptr;   // returns 1 if it loaded an existing run

// Same idea for the Binarize dialog (Image menu, 70_window.cpp): closing it only HIDES it, so the
// image's Scene Objects handle offers "Binarize Image…" to bring it back with its mask and undo
// intact. imageObjectMenu (50_scene.cpp) is compiled before 70_window.cpp, so it reaches the dialog
// through these hooks, which 70 installs at load. `has` reports whether the scene owns one (unused
// for gating today — the entry also OPENS one when there is none); `reopen` shows/creates it.
// `name` is the Scene Objects name of the image to threshold ("" = the window's primary image), so
// the dialog works on the image whose handle was clicked, never on "whichever image is first".
static bool (*g_binarizeHasDialog)(Scene *scene) = nullptr;
static void (*g_binarizeReopen)(Scene *scene, const char *name) = nullptr;
// Same for the "Adjust Contrast" dialog (Image > Image Enhance > 1 - Indexed and RGB): closing it
// only HIDES it, so the image's Scene Objects handle is where it lives while "minimized" and where
// it comes back from, with its per-band contrast windows intact.
static void (*g_enhanceReopen)(Scene *scene, const char *name) = nullptr;
// Satellite > Remote sensing > "Landsat calibration…" (radiance / reflectance TOA, …) opened on the
// FILE of the image whose Scene Objects handle was clicked ("" = the window's primary image).
static void (*g_rsCalibrateImage)(Scene *scene, const char *name) = nullptr;
// Satellite > Remote sensing > "Spectral indices…" opened on the FILE of the Landsat / Sentinel-2 cube
// whose Scene Objects handle was clicked (Scene::specCubeNames).
static void (*g_rsIndicesImage)(Scene *scene, const char *name) = nullptr;
// "Image > Show Histogram", reachable from an image's own Scene Objects handle as well as from the
// menu bar. ONE function draws it (70_window.cpp `showImageHistogram`); this hook is only how the
// earlier fragment reaches it. `name` names the image whose handle was clicked ("" = the primary).
static void (*g_showImageHisto)(Scene *scene, const char *name) = nullptr;
// Same, for "Image > Image resize": the image's own handle opens it on THAT image.
static void (*g_showImageResize)(Scene *scene, const char *name) = nullptr;
// Same, for "Image > Shape detector".
static void (*g_showFloodFill)(Scene *scene, const char *name) = nullptr;
// Same, for "Image > K-means classification".
static void (*g_showClassification)(Scene *scene, const char *name) = nullptr;

// "Image > Flip > Up-Down / Left-Right" (Mirone mirone.m `Transfer_CB` 'flipUD'/'flipLR'). Calls
// fn(scene, "ud;<name>" | "lr;<name>") — name = the Scene Objects name of the image to flip ("" =
// the window's primary image). Julia flips THE PIXELS of that image (its stored GMTimage as well as
// the texture the viewer shows) and leaves the georeference alone: a flip re-orders pixels inside
// the same ground extent, so a referenced image keeps its coordinates exactly. Set via
// gmtvtk_set_image_flip_callback; nullptr -> a status-bar notice.
typedef void (*JuliaImageFlipFn)(void *scene, const char *req);
static JuliaImageFlipFn g_juliaImageFlip = nullptr;

// "Image > Explore RGB" (Mirone mirone.m `Transfer_CB` 'RGBexp' + utils/montage.m). fn(scene, dlg,
// params) with params = "op;args":
//   "init;<name>"      -> Julia answers with gmtvtk_rgbexp_set_thumbs(dlg, rgba, w, h, 13): the 13
//                         colour components of the image, as thumbnails, in Mirone's order
//   "pick;<name>;<k>"  -> component k (1..13) at FULL resolution, added to this window's image list
// `name` = the Scene Objects name of the image ("" = the window's primary one). Returns 1/0. Set via
// gmtvtk_set_rgbexplore_callback; nullptr -> the menu entry says so and opens nothing.
typedef int (*JuliaRgbExploreFn)(void *scene, void *dlg, const char *params);
static JuliaRgbExploreFn g_juliaRgbExplore = nullptr;

// File > Save Grid / Save Image. The host File menu opens a QFileDialog (format picked via the
// filter) and hands "<kind>;<fmt>;<path>" to Julia (g_juliaSave): kind = "grid" | "image"; fmt a
// short format code (nc/surfer/gtiff/jp2/erdas/envi for grids; those + jpg/png/tif/bmp for images);
// path = the chosen file. Julia writes the window's primary GMTgrid/GMTimage via GMT.gmtwrite
// (netCDF/Surfer) or GMT.gdalwrite (the rest). Set via gmtvtk_set_save_callback; nullptr -> the menu
// entry reports "callback not registered".
typedef void (*JuliaSaveFn)(void *scene, const char *req);
static JuliaSaveFn g_juliaSave = nullptr;

// File > Save Screenshot GeoTIFF. Passes the captured RGB pixels straight to Julia in memory (no
// temp file, no PNG encode/decode/re-read) — `rgb` is a packed row-major buffer (top row first,
// like a standard image file), w*h*3 bytes, owned by the caller and only valid for the duration of
// this call. Julia wraps it directly into a GMTimage (mat2img) and writes the real GeoTIFF via
// GDAL. Set via gmtvtk_set_save_geotiff_callback; nullptr -> the menu entry reports "callback not
// registered".
typedef void (*JuliaSaveGeoTiffFn)(void *scene, const unsigned char *rgb, int w, int h,
                                    const char *path, double x0, double x1, double y0, double y1,
                                    const char *proj4, const char *wkt);
static JuliaSaveGeoTiffFn g_juliaSaveGeoTiff = nullptr;

// A Scene Objects row was REMOVED: drop the live GMTgrid/GMTimage Julia keeps behind it
// (_SCENE_OBJS, savefile.jl). Called from sceneRemoveExtraAt / sceneRemoveSurface — the one pair of
// removal points — so a deleted row can never leave its data alive and still resolvable by a tool
// that looks an object up by kind. `kind` is "grid" / "image" / "mesh", `name` the row's label
// ("" = the window's primary object). nullptr to detach.
typedef void (*JuliaForgetFn)(void *scene, const char *kind, const char *name);
static JuliaForgetFn g_juliaForget = nullptr;

// Scene Objects > "Move to new window" (grid rows). The row menu calls fn(scene, "<kind>;<name>")
// (kind = "grid"); Julia looks up the live GMTgrid and opens it in a NEW iGMT window via view_grid,
// returning 1 on success. The source window then removes the grid (= a MOVE, not a copy). Set via
// gmtvtk_set_move_callback; nullptr -> a status-bar notice and the grid stays put.
typedef int (*JuliaMoveFn)(void *scene, const char *req);
static JuliaMoveFn g_juliaMove = nullptr;

// Scene Objects image row > "Auto histogram stretch". Calls fn(scene, "image;<name>"); Julia looks up
// the image's full-precision source (a 16-bit satellite band shown as a fast min-max 8-bit preview),
// runs GMT's percentile histogram stretch, and adds the result as a NEW image row in this window.
// Set via gmtvtk_set_img_stretch_callback; nullptr -> a status-bar notice.
typedef void (*JuliaImgStretchFn)(void *scene, const char *req);
static JuliaImgStretchFn g_juliaImgStretch = nullptr;

// THE save-name rule: a file name gets the default extension ONLY when it has NO extension at all (a
// bare name typed in). A name that already has one — above all an existing file picked in the
// dialog — is used exactly as given, never `x.zip.igmtz`. Every save path goes through this; the
// Julia twin is `_ensure_ext` (savefile.jl).
static QString withExtIfNone(const QString &fn, const char *ext) {
	return QFileInfo(fn).suffix().isEmpty() ? fn + QString::fromLatin1(ext) : fn;
}

// One selectable output format for the Save dialog: a human label, the short code handed to Julia,
// the QFileDialog filter, and the canonical extension (used to seed/auto-suffix the file name).
struct SaveFmt { const char *label; const char *code; const char *filter; const char *ext; };
// Grids: netCDF + Surfer 6 go through GMT.gmtwrite; the rest through GMT.gdalwrite (driver by ext).
// The three `vtk_*` codes are the exception — GMT and GDAL cannot write VTK, so saveObjectDialog
// keeps those in-process and hands them to vtkioSaveObject (87_vtkio.cpp) instead of Julia.
static const SaveFmt kGridFmts[] = {
	{ "netCDF grid",       "nc",         "netCDF grid (*.nc *.grd)",      ".nc"  },
	{ "GeoTIFF",           "gtiff",      "GeoTIFF (*.tiff *.tif)",        ".tiff" },
	{ "JPEG2000",          "jp2",        "JPEG2000 (*.jp2)",              ".jp2" },
	{ "Erdas Imagine",     "erdas",      "Erdas Imagine (*.img)",         ".img" },
	{ "Surfer 6 grid",     "surfer",     "Surfer 6 grid (*.grd)",         ".grd" },
	{ "ENVI",              "envi",       "ENVI (*.hdr)",                  ".hdr" },
	{ "VTK XML ImageData", "vtk_vti",    "VTK XML ImageData (*.vti)",     ".vti" },
	{ "VTK XML PolyData",  "vtk_vtp",    "VTK XML PolyData (*.vtp)",      ".vtp" },
	{ "VTK legacy",        "vtk_legacy", "VTK legacy (*.vtk)",            ".vtk" },
};
// Images always go to Julia: GMT.gdalwrite (driver by extension), and the two VTK entries through
// gmtvtk_write_vtk_image (87_vtkio.cpp) — from the full-resolution image Julia holds, never from the
// layer's screen texture (capped at kImageTexMax and without georeference).
static const SaveFmt kImageFmts[] = {
	{ "GeoTIFF",           "gtiff",      "GeoTIFF (*.tiff *.tif)",        ".tiff" },
	{ "JPEG2000",          "jp2",        "JPEG2000 (*.jp2)",              ".jp2" },
	{ "Erdas Imagine",     "erdas",      "Erdas Imagine (*.img)",         ".img" },
	{ "ENVI",              "envi",       "ENVI (*.hdr)",                  ".hdr" },
	{ "JPEG",              "jpg",        "JPEG (*.jpg *.jpeg)",           ".jpg" },
	{ "PNG",               "png",        "PNG (*.png)",                   ".png" },
	{ "TIFF",              "tif",        "TIFF (*.tiff *.tif)",            ".tiff" },
	{ "BMP",               "bmp",        "BMP (*.bmp)",                   ".bmp" },
	{ "VTK XML ImageData", "vtk_vti",    "VTK XML ImageData (*.vti)",     ".vti" },
	{ "VTK legacy",        "vtk_legacy", "VTK legacy (*.vtk)",            ".vtk" },
};

// A MESH (a GMTfv solid, a VTK surface, an mbmesh reconstruction) is triangles, not a raster: the grid and
// image writers cannot take it. Its list: GLB, written by MB-System's writer through Julia (savefile.jl, kind "mesh"),
// and the VTK writers (87_vtkio.cpp, vtkioSaveObject).
static const SaveFmt kMeshFmts[] = {
	{ "glTF binary",       "glb",        "glTF binary (*.glb)",           ".glb" },   // MB-System's writer, through Julia
	{ "VTK XML PolyData",  "vtk_vtp",    "VTK XML PolyData (*.vtp)",      ".vtp" },
	{ "VTK legacy",        "vtk_legacy", "VTK legacy (*.vtk)",            ".vtk" },
};

// The "little window" the user asked for: pick an output format from a combo, then a file (Browse
// runs the native save dialog filtered to that format; changing the format re-suffixes the path).
// On accept, `code` + `path` carry the choice. isGrid selects the grid vs image format list.

struct SaveFormatDialog : QDialog {
	const SaveFmt *fmts; int nfmt;
	QComboBox *combo; QLineEdit *pathEdit; QPushButton *okBtn;
	QString code, path;

	static QString sanitize(const QString &n) {                 // object label -> safe file stem
		QString r; for (QChar c : n) r += (c.isLetterOrNumber() || c == '_' || c == '-') ? c : QChar('_');
		return r;
	}
	void swapExt() {                                            // keep the path's extension == the format
		QString p = pathEdit->text().trimmed();
		if (p.isEmpty()) return;
		int dot = p.lastIndexOf('.');
		int sep = std::max(p.lastIndexOf('/'), p.lastIndexOf('\\'));
		if (dot > sep) p = p.left(dot);
		pathEdit->setText(p + fmts[combo->currentIndex()].ext);
	}
	SaveFormatDialog(QWidget *parent, bool isGrid, const QString &objName, bool isMesh = false) : QDialog(parent) {
		fmts = isMesh ? kMeshFmts : isGrid ? kGridFmts : kImageFmts;
		nfmt = isMesh ? (int)(sizeof(kMeshFmts) / sizeof(kMeshFmts[0]))
		     : isGrid ? (int)(sizeof(kGridFmts) / sizeof(kGridFmts[0]))
		              : (int)(sizeof(kImageFmts) / sizeof(kImageFmts[0]));
		setWindowTitle(isMesh ? "Save mesh" : isGrid ? "Save grid" : "Save image");
		QVBoxLayout *v = new QVBoxLayout(this);
		if (!objName.isEmpty()) v->addWidget(new QLabel("Object:  " + objName, this));

		QHBoxLayout *fr = new QHBoxLayout();
		fr->addWidget(new QLabel("Format:", this));
		combo = new QComboBox(this);
		for (int i = 0; i < nfmt; ++i) combo->addItem(fmts[i].label);
		fr->addWidget(combo, 1);
		v->addLayout(fr);

		QHBoxLayout *pr = new QHBoxLayout();
		pr->addWidget(new QLabel("File:", this));
		pathEdit = new QLineEdit(this); pathEdit->setMinimumWidth(300);
		pr->addWidget(pathEdit, 1);
		QPushButton *browse = new QPushButton("Browse…", this);
		pr->addWidget(browse, 0);
		v->addLayout(pr);

		// No Cancel (Esc still closes): Save takes its place at the right end of the row. "Copy to
		// Clipboard" is NOT here — it is an entry of the image handle's own menu, right after
		// "Save image…" (copyViewToClipboardUI, 50_scene.cpp); this dialog is about writing a file.
		QHBoxLayout *br = new QHBoxLayout();
		br->addStretch(1);
		okBtn = new QPushButton("Save", this);
		okBtn->setDefault(true);
		okBtn->setEnabled(false);
		br->addWidget(okBtn, 0);
		v->addLayout(br);

		const QString seed = objName.isEmpty() ? QString() : sanitize(objName);
		QObject::connect(browse, &QPushButton::clicked, this, [this, seed]() {
			const SaveFmt &f = fmts[combo->currentIndex()];
			QString start = pathEdit->text().trimmed();
			if (start.isEmpty()) start = prefStartDir(seed.isEmpty() ? QString() : seed + f.ext);
			QString fn = QFileDialog::getSaveFileName(this, "Save as", start, f.filter);
			if (!fn.isEmpty()) { pathEdit->setText(fn); rememberStartDir(fn); }
		});
		QObject::connect(pathEdit, &QLineEdit::textChanged, this,
		                 [this](const QString &t) { okBtn->setEnabled(!t.trimmed().isEmpty()); });
		QObject::connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
		                 [this](int) { swapExt(); });
		QObject::connect(okBtn, &QPushButton::clicked, this, [this]() {
			code = fmts[combo->currentIndex()].code;
			path = pathEdit->text().trimmed();
			accept();
		});
	}
};

// VTK's own formats, written in-process by 87_vtkio.cpp (GMT/GDAL cannot write them, so these never
// reach g_juliaSave). Forward-declared: 87_vtkio.cpp is #included after this fragment.
static bool vtkioIsVtkSaveCode(const QString &code);
static bool vtkioSaveObject(Scene *s, const std::string &name, const std::string &code,
                            const std::string &path, std::string &err);

// Open the Save dialog for a scene object and hand the choice to Julia (g_juliaSave) as
// "<kind>;<fmt>;<path>;<name>". kind = "grid" | "image"; name identifies which object (empty for the
// File-menu "save the window's grid/image"). nullptr callback -> a status-bar notice.
static void saveObjectDialog(Scene *s, const char *kind, const QString &name) {
	const bool isGrid = (QString(kind) == QLatin1String("grid"));
	const bool isMesh = (QString(kind) == QLatin1String("mesh"));   // only VTK writers: all written here
	// The VTK entries are written HERE, so the dialog must still open when Julia's save callback is
	// missing; only the GMT/GDAL formats need it. The check therefore moves below the format choice.
	SaveFormatDialog dlg(s ? s->win : nullptr, isGrid, name, isMesh);
	if (dlg.exec() != QDialog::Accepted || dlg.path.isEmpty()) return;
	// An IMAGE in a VTK format goes to Julia like every other image format: Julia holds the image at
	// full resolution with its georeference, while what the viewer holds is only its screen texture
	// (capped at kImageTexMax, 10_geometry.cpp). Julia writes it through gmtvtk_write_vtk_image.
	const bool isImage = (QString(kind) == QLatin1String("image"));
	if (vtkioIsVtkSaveCode(dlg.code) && !isImage) {
		std::string err;
		if (vtkioSaveObject(s, name.toStdString(), dlg.code.toStdString(), dlg.path.toStdString(), err)) {
			if (s && s->win) s->win->statusBar()->showMessage("Saved " + dlg.path, 4000);
		}
		else if (s && s->win) {
			QMessageBox::warning(s->win, "Save failed",
			                     "Could not write " + dlg.path + "\n\n" + QString::fromStdString(err));
		}
		return;
	}
	if (!g_juliaSave) {
		if (s && s->win) s->win->statusBar()->showMessage("Save: callback not registered", 3000);
		return;
	}
	const QString req = QString("%1;%2;%3;%4").arg(QString(kind)).arg(dlg.code).arg(dlg.path).arg(name);
	g_juliaSave(s, req.toUtf8().constData());
}

// Ask Julia to open the named scene grid in a NEW window (g_juliaMove, req = "<kind>;<name>").
// Returns true ONLY if Julia reported success — the caller then removes the grid from this window
// (= a move). A nullptr callback or a Julia failure leaves the source window untouched.
static bool moveObjectToNewWindow(Scene *s, const char *kind, const QString &name) {
	if (!g_juliaMove) {
		if (s && s->win) s->win->statusBar()->showMessage("Move to new window: callback not registered", 3000);
		return false;
	}
	const QString req = QString("%1;%2").arg(QString(kind)).arg(name);
	return g_juliaMove(s, req.toUtf8().constData()) != 0;
}

// Ask Julia to histogram-stretch the named image IN PLACE, under the same name (g_juliaImgStretch,
// req = "image;<name>"). A nullptr callback just posts a status-bar notice.
static void stretchImageObject(Scene *s, const QString &name) {
	if (!g_juliaImgStretch) {
		if (s && s->win) s->win->statusBar()->showMessage("Histogram stretch: callback not registered", 3000);
		return;
	}
	const QString req = QString("image;%1").arg(name);
	g_juliaImgStretch(s, req.toUtf8().constData());
}

// Ask Julia to flip the named image up-down / left-right IN PLACE (g_juliaImageFlip, req =
// "ud;<name>" | "lr;<name>"). ONE function for both directions and for every caller (menu bar
// today) — the direction is data, never a second code path. A nullptr callback posts a notice.
static void flipImageObject(Scene *s, const QString &name, bool updown) {
	if (!g_juliaImageFlip) {
		if (s && s->win) s->win->statusBar()->showMessage("Flip image: callback not registered", 3000);
		return;
	}
	const QString req = QString("%1;%2").arg(updown ? "ud" : "lr").arg(name);
	g_juliaImageFlip(s, req.toUtf8().constData());
}

// Does the window hold a saveable grid / image? Used to enable/disable the File>Save entries and to
// decide which per-object "Save…" to show. A grid = the primary relief surface (not a bare image,
// not the empty launcher) or any non-image extra. An image = the bare primary image or any image
// extra (drops / basemap / tiles / iview_image_obj).
static bool sceneHasGrid(Scene *s) {
	if (!s) return false;
	if (s->surf && !s->emptyStart && !s->imageOnly) return true;
	for (auto &ex : s->extras) if (!ex.isImage) return true;
	return false;
}
static bool sceneHasImage(Scene *s) {
	if (!s) return false;
	if (s->drape && s->imageOnly) return true;            // bare image opened by view_image
	for (auto &ex : s->extras) if (ex.isImage) return true;
	return false;
}

// Tide-station download menu. A right-click on a "Tide Stations" star adds two entries —
// "Download Mareg (2 days)" / "Download Mareg (Calendar)" — that hand (mode, station) to Julia,
// which opens the Mareg download window. mode = "2days" | "calendar"; station = the clicked star's
// "Name:/Code:/Country:" hover block. Set via gmtvtk_set_tides_callback; nullptr -> entries hidden.
typedef void (*JuliaTidesFn)(void *scene, const char *mode, const char *station);
static JuliaTidesFn g_juliaTides = nullptr;

// Tide-prediction menu. A right-click on a "Tide Prediction Stations" triangle adds "Plot tides
// (now)" / "Plot tides (calendar)", which hand (mode, station) to Julia -- mode is "now" or
// "calendar/<startISO>/<endISO>"; station is the clicked triangle's hover text (= the exact
// xtide.mat station name, no parsing needed). Julia harmonic-synthesizes the prediction
// (GMT.xtide_predict) over the requested window and opens it in a standalone X,Y window. Set via
// gmtvtk_set_tidemodel_callback; nullptr -> hidden.
typedef void (*JuliaTideModelFn)(void *scene, const char *mode, const char *station);
static JuliaTideModelFn g_juliaTideModel = nullptr;

// Earth-tides dialog (Geography > Earth Tides, port of Mirone's earth_tides). The dialog hands
// "<mode>/<startISO>/<endISO>/<lon>/<lat>/<comp>/<W>/<E>/<S>/<N>" to Julia (g_juliaEarthTide):
// mode = "series" | "grid"; comp = subset of "VEN" (Vertical/East/North). Julia runs
// GMT.earthtide and either opens an X,Y window (time series) or adds a grid to the scene. Set via
// gmtvtk_set_earthtide_callback; nullptr -> the menu entry reports "callback not registered".
typedef void (*JuliaEarthTideFn)(void *scene, const char *req);
static JuliaEarthTideFn g_juliaEarthTide = nullptr;

// solar (Geography > "Sun and terminators"), GMT's own solar/pssolar. SolarDialog (70_window.cpp,
// loads deps/ui/solar_dialog.ui) hands a newline-separated "key=value" block to Julia (_on_solar,
// src/solar.jl):
//   terms=<subset of dcna>   which terminators to draw (-T): day/night, civil, nautical, astronomical
//   date=<ISO 8601>          absent = the module's own "now" (+d)
//   tz=<offset from UTC>     e.g. -03:00 (+z)
//   width=<line width>       for the drawn terminator lines, in POINTS
//   fill=<subset of dcna>    which of those terminators also PAINT their night side (pssolar's -G)
//   fillrgb=<r/g/b>          the paint colour, 0-255 each
//   filltr=<0..100>          its transparency in percent, the same number pssolar's @<transp> takes
//   sun=0|1                  report the sun's position (-I, read back through g_solarReport)
//   marksun=0|1              put a star at the sub-solar point
//   lon=, lat=               optional observer position: adds sunrise/noon/sunset/day length
//   outfile=                 optional table to also write the drawn polygons to (-M dump)
//   mapw=<western edge>      this window's longitude frame, so the small circle lands inside it
// Each terminator becomes (or REPLACES) its own line-overlay layer in `scene`, and a painted one a
// filled-polygon layer beside it. Returns 1 on success, 0 on failure. nullptr to detach.
typedef int (*JuliaSolarFn)(void *scene, const char *params);
static JuliaSolarFn g_juliaSolar = nullptr;

// What the sun report has to SAY, on its way back to the dialog's read-only box: Julia writes it
// from inside the callback (gmtvtk_solar_report), the dialog reads it once the call returns. Same
// write-only text channel as g_eulerResult — one pattern for "the module answered in words".
static std::string g_solarReport;

// Live scenes, keyed by the Scene *returned to the host as an opaque figure handle.
// A handle is valid only while its window is open; the window-destroyed lambda erases
// it here so a stale handle from a closed figure is rejected instead of dereferenced.
static std::unordered_set<Scene*> g_scenes;
// "Alive" means SAFE TO TOUCH, not merely "still in the registry": a window that has begun its
// destruction is already unusable (its widgets are gone before Qt even emits destroyed()), so it
// answers false here — the one place every caller asks, rather than a teardown check bolted onto
// each of them (SACRED_LAW.md: fix the shared source).
// MEMBERSHIP FIRST, THEN THE STRUCT. The whole point of this guard is that the handle may be
// garbage (a stale pointer from a closed window, or — in the host's unit tests — an invented one),
// so the registry lookup, which only compares pointer VALUES, has to come before any dereference.
// Reading `s->tearingDown` first made every call with a bogus handle an access violation instead of
// a clean `false` (`gmtvtk_log_error` on a fake scene: EXCEPTION_ACCESS_VIOLATION, test-gmtmodules).
static bool sceneAlive(Scene *s) { return s && g_scenes.count(s) != 0 && !s->tearingDown; }

// Two kernel32 calls, hand-declared instead of #include <windows.h>: that header unconditionally
// drags in wingdi.h (WIN32_LEAN_AND_MEAN does NOT gate it — tried, reverted), whose GDI
// `Polygon()` function collides with this codebase's own `Polygon` struct (10_geometry.cpp)
// since it's all one translation unit — `Polygon &pg` then binds to the wrong (function)
// declaration and fails to parse. This sidesteps the whole header instead of chasing every bare
// `Polygon` usage into an elaborated `struct Polygon`.
extern "C" {
	__declspec(dllimport) int __stdcall GetModuleHandleExA(unsigned long dwFlags, const char *lpModuleName, void **phModule);
	__declspec(dllimport) unsigned long __stdcall GetModuleFileNameA(void *hModule, char *lpFilename, unsigned long nSize);
}


// Absolute path to the directory gmtvtk.dll itself was loaded from (deps/build for both a dev
// build and an NSIS-installed tree — see deps/CMakeLists.txt). Resolved via the module handle of
// an address inside this DLL, NOT argv[0]/applicationDirPath() — when hosted by Julia, argv[0] is
// a fabricated dummy (see ensureApp) and the real process exe is julia.exe, nowhere near this
// DLL. Returns empty string if the lookup fails (should not happen for a loaded DLL).
static QString gmtvtkModuleDir() {
#if defined(_WIN32)
	const unsigned long GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS = 0x4;
	const unsigned long GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT = 0x2;
	void *hm = nullptr;
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<const char *>(&gmtvtkModuleDir), &hm);
	char buf[260];
	unsigned long n = hm ? GetModuleFileNameA(hm, buf, sizeof(buf)) : 0;
	if (n == 0) return QString();
	return QFileInfo(QString::fromLocal8Bit(buf, (int)n)).absolutePath();
#else
	Dl_info info{};
	if (dladdr(reinterpret_cast<const void *>(&gmtvtkModuleDir), &info) == 0 || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
#endif
}

// Where the runtime-loaded .ui files are. THE HOST DECIDES, because only it knows: the .ui ship
// with the Julia package (they are in git next to src/), while the DLL may well be loaded from
// somewhere else entirely — the depot-wide runtime cache ~/.julia/gmtvtk_runtime/deps/build. In that
// (normal, non-dev) install <module dir>/../ui is a directory that need not exist, or that holds an
// OLDER set of .ui than the package: every dialog whose .ui is missing there then refuses to open
// with "cannot open …". So Julia calls gmtvtk_set_ui_dir(<pkgroot>/deps/ui) at load time and that
// wins whenever it really exists. The two old rules stay as fallbacks, in their old order, for any
// host that never sets it (the standalone demo exe, an NSIS tree).
static QString g_uiDirOverride;

static QString gmtvtkUiDir() {
	if (!g_uiDirOverride.isEmpty() && QDir(g_uiDirOverride).exists()) return g_uiDirOverride;
	QString modDir = gmtvtkModuleDir();
	if (modDir.isEmpty()) return QString(GMTVTK_UI_DIR);
	QDir dir(modDir);
	dir.cdUp();                     // deps/build -> deps
	return dir.filePath("ui");      // deps/ui
}

// Absolute path to the package's data/ dir (data files like Cande_Kent_95.dat, shared with the
// Julia side's data/ — see hydrothermal_vents.dat, meteoritos.dat). NOT deps/assets: that was an
// earlier, wrong copy of Cande_Kent_95.dat (stale M-sequence ages); the real one lives here.
static QString gmtvtkDataDir() {
	// SAME PROBLEM AS THE .ui FILES, SAME ANSWER. data/ ships with the Julia package; the DLL may be
	// loaded from the depot runtime cache (~/.julia/gmtvtk_runtime/deps/build), whose ../../data does
	// not exist — and then the Plate calculator's map came up EMPTY (data/plates/<model>_polyg.dat
	// unreadable, "a missing file leaves a blank map"), on CI and on every ordinary Pkg.add install
	// alike. The host already tells us where the package is, through gmtvtk_set_ui_dir
	// (<pkgroot>/deps/ui), so the package's data/ is that path's grandparent + /data. One override,
	// two directories: nothing new for the host to call, and no way for the two to disagree.
	if (!g_uiDirOverride.isEmpty()) {
		QDir ui(g_uiDirOverride);
		ui.cdUp();                  // deps/ui -> deps
		ui.cdUp();                  // deps    -> package root
		const QString d = ui.filePath("data");
		if (QDir(d).exists()) return d;
	}
	QString modDir = gmtvtkModuleDir();
	if (modDir.isEmpty()) return QString(GMTVTK_DATA_DIR);
	QDir dir(modDir);
	dir.cdUp();                     // deps/build -> deps
	dir.cdUp();                     // deps -> package root
	return dir.filePath("data");    // <package root>/data
}

// iGMT application/window icon, decoded once from the embedded PNG (see _app_icon.h).
static QIcon appIcon() {
	// The embedded PNG carries an sRGB chunk, so the decoded image gets a QColorSpace, and on macOS
	// QImage::toCGImage (QGuiApplication::setWindowIcon -> NSImage) then builds a CoreGraphics colour
	// space for it. That object came back already dead on macOS 26.7: CGImageCreate ->
	// CGColorSpaceGetType -> EXC_BAD_ACCESS inside ensureApp(), before any window existed (user's
	// crash report, 2026-11-17). The icon is plain sRGB pixels anyway, so its colour space is
	// cleared and Qt takes its default path.
	static QIcon ic = []{
		QImage img;
		img.loadFromData(kAppIconPng, kAppIconPngLen, "PNG");
		img.setColorSpace(QColorSpace());
		return QIcon(QPixmap::fromImage(img));
	}();
	return ic;
}

// Headless (test) mode: no modal dialog may stop a run or cover the screen — see the QMessageBox
// branch in EnterDefocusFilter below. Set by the host through gmtvtk_set_headless.
static bool g_headless = false;
// Both live further down (the Qt message capture); declared here because the filter uses them.
static void gmtvtkRecordMessage(const QString &line);

// App-wide rule: pressing Enter/Return in ANY QLineEdit drops keyboard focus, which commits the edit
// through the normal editingFinished path (so live-update callbacks fire). Installed once on the
// QApplication so every box in every dialog behaves the same — no per-widget wiring. The event is not
// consumed, so returnPressed / default-button handlers still run after the defocus.
class EnterDefocusFilter : public QObject {
public:
	using QObject::QObject;
	bool eventFilter(QObject *obj, QEvent *ev) override {
		if (ev->type() == QEvent::KeyPress) {
			const int key = static_cast<QKeyEvent*>(ev)->key();
			if (key == Qt::Key_Return || key == Qt::Key_Enter)
				if (auto *le = qobject_cast<QLineEdit*>(obj)) le->clearFocus();
		}
		// HEADLESS: a test run must not be answered with dialogs. There are ~290 QMessageBox call
		// sites; every one of them BLOCKS on exec() and puts a box on the screen, which during a
		// suite run means a wall of modals a human has to click through — and a message the test
		// itself never sees. Caught HERE, in the one app-wide filter, the instant the box is shown:
		// its text is recorded like any other diagnostic (so the host drains it into the failure sink
		// and the run FAILS on it) and the dialog is dismissed so the code under test carries on.
		// Nothing is suppressed — it moves from a window nobody can assert on to the error stream
		// everything else already goes through. Off by default: interactive users get their dialogs.
		if (ev->type() == QEvent::Show) {
			if (auto *mb = qobject_cast<QMessageBox*>(obj)) {
				// A modal is a failure REPORT with legs: it stops the program until a human clicks it,
				// and a test can neither see it nor answer it. It is recorded here, always, exactly
				// like any other error — so the run FAILS on it and names the box — and it is left to
				// behave normally: the fix belongs in whatever made the box necessary, not here.
				gmtvtkRecordMessage("modal dialog \"" + mb->windowTitle() + "\": " + mb->text());
				if (g_headless) QMetaObject::invokeMethod(mb, "reject", Qt::QueuedConnection);
			}
		}
		return QObject::eventFilter(obj, ev);
	}
};

// App-wide rule: A TOOLTIP STAYS UP WHILE THE POINTER IS STILL ON THE THING IT DESCRIBES. Qt's own
// tooltip self-destructs after a few seconds (a duration it computes from the text length), which on
// the explanatory tooltips this app writes means the sentence vanishes mid-read. Shown here through
// QToolTip::showText with an explicit LONG duration and the widget's own rect: Qt then hides it when
// the pointer leaves that rect — i.e. when the mouse moves on, which is the only thing that should
// end it. Installed once on the QApplication (like EnterDefocusFilter), so every tooltip in every
// dialog behaves the same and no dialog has to remember anything.
// THE tooltip paragraph: a long plain tooltip as rich text in a table ~`cols` tooltip-font characters
// wide, so Qt word-wraps it ONCE (see wrapTooltips below for why never hand-inserted breaks). Short
// tooltips and ones that already carry markup come back unchanged.
static QString wrappedTooltip(const QString &t, int cols = 64) {
	if (t.isEmpty() || t.size() <= cols) return t;
	if (t.startsWith("<") || t.contains("<br", Qt::CaseInsensitive)) return t;   // already rich
	const int px = QFontMetrics(QToolTip::font()).averageCharWidth() * cols;
	return QString("<table width=\"%1\"><tr><td>%2</td></tr></table>").arg(px).arg(t.simplified().toHtmlEscaped());
}

class StickyTooltipFilter : public QObject {
public:
	using QObject::QObject;
	bool eventFilter(QObject *obj, QEvent *ev) override {
		if (ev->type() == QEvent::ToolTip) {
			QWidget *w = qobject_cast<QWidget *>(obj);
			if (w && !w->toolTip().isEmpty()) {
				auto *he = static_cast<QHelpEvent *>(ev);
				// One hour: long enough to be "until the mouse moves", finite so a tooltip can never
				// outlive the widget it belongs to.
				// Wrapped HERE, where every tooltip of the application is shown, so no dialog — present
				// or future — can show one as a ribbon by forgetting to call wrapTooltips.
				QToolTip::showText(he->globalPos(), wrappedTooltip(w->toolTip()), w, w->rect(), 60 * 60 * 1000);
				return true;                       // ours now: Qt must not show its own short-lived one
			}
		}
		return QObject::eventFilter(obj, ev);
	}
};

// ---------------------------------------------------------------------------------------------
// THE CRASH TRAIL: what the user did last, for the crash report (crashreport.cpp keeps it in a
// memory-mapped ring that survives any death of the process). Every click, menu pick, Enter/Escape and
// window shown, named as the user saw it: "click 'Compute' [Grid Calculator]". Installed on the
// application, so no dialog — present or future — can be left out. Type tests only on every other event.
extern "C" void igmt_trail_add(const char *text);

class CrashTrailFilter : public QObject {
public:
	using QObject::QObject;
protected:
	bool eventFilter(QObject *obj, QEvent *ev) override {
		const QEvent::Type t = ev->type();
		if (t != QEvent::MouseButtonRelease && t != QEvent::KeyPress && t != QEvent::Show) return false;
		QWidget *w = qobject_cast<QWidget *>(obj);
		if (!w) return false;
		if (t == QEvent::Show) {
			if (!w->isWindow() || w->windowType() == Qt::ToolTip || w->windowType() == Qt::Popup) return false;
			QString s = "show " + QString(w->metaObject()->className()) + " '" + w->windowTitle() + "'";
			if (auto *mb = qobject_cast<QMessageBox *>(w)) s += ": " + mb->text().left(140);
			igmt_trail_add(s.toUtf8().constData());
			return false;
		}
		// a mouse/key event the widget ignores is re-sent to its parent as the SAME event: record it once
		static const QEvent *last = nullptr;
		static ulong lastTs = 0;
		const ulong ts = static_cast<QInputEvent *>(ev)->timestamp();
		if (ev == last && ts == lastTs) return false;
		last = ev;
		lastTs = ts;
		QString what;
		if (t == QEvent::KeyPress) {
			const int k = static_cast<QKeyEvent *>(ev)->key();
			if (k != Qt::Key_Return && k != Qt::Key_Enter && k != Qt::Key_Escape && k != Qt::Key_Delete) return false;
			what = QString("key ") + (k == Qt::Key_Escape ? "Esc" : k == Qt::Key_Delete ? "Del" : "Enter") + " in " +
			       w->metaObject()->className();
		}
		else if (auto *m = qobject_cast<QMenu *>(w)) {
			QAction *a = m->actionAt(static_cast<QMouseEvent *>(ev)->position().toPoint());
			if (!a) return false;
			what = "menu '" + m->title() + "' > '" + a->text() + "'";
		}
		else if (auto *b = qobject_cast<QAbstractButton *>(w)) {
			QString txt = b->text().isEmpty() ? b->toolTip().left(60) : b->text();
			what = "click " + QString(b->metaObject()->className()) + " '" + txt + "'";
			if (b->isCheckable()) what += b->isChecked() ? " (on->off)" : " (off->on)";
		}
		else
			what = "click " + QString(w->metaObject()->className()) + (w->objectName().isEmpty() ? "" : " #" + w->objectName());
		what.remove('&');
		const QString title = w->window() ? w->window()->windowTitle() : QString();
		if (!title.isEmpty()) what += " [" + title + "]";
		igmt_trail_add(what.toUtf8().constData());
		return false;                              // only watching
	}
};

// ---------------------------------------------------------------------------------------------
// QT'S OWN DIAGNOSTICS ARE ERRORS. Not warnings — errors.
//
// "QThreadStorage: entry 2 destroyed before end of thread", "QLayout: Attempting to add QLayout to X
// which already has a layout", "QObject::connect: No such slot" — every one of them says something in
// this code is WRONG. Qt's severity name for the first level is "warning", which is why they scrolled
// past in green test runs for so long; the message content is a defect report every time. They went
// to stderr, where nothing was looking.
//
// So they are CAPTURED here, in the one place Qt routes every message through, and the host drains
// them (gmtvtk_take_messages) into the same failure sink `_viewer_log_error` feeds — which
// runtests.jl asserts is empty at the end of the run. Qt's own default handler still runs, so the
// text keeps appearing on stderr exactly as before; this only stops it being invisible to the tests.
//
// Debug/info are dropped: they are chatter (VTK/Qt trace), not defects. Warning, critical and fatal
// are kept, bounded, oldest-first.
static std::vector<std::string> g_qtMessages;
static QtMessageHandler         g_prevMsgHandler = nullptr;

// One place anything joins that stream, whoever produced it (Qt itself, or a modal we intercepted).
static void gmtvtkRecordMessage(const QString &line) {
	if (g_qtMessages.size() >= 200) g_qtMessages.erase(g_qtMessages.begin());
	g_qtMessages.push_back(("Qt ERROR: " + line).toStdString());
}
static const size_t             GMTVTK_MAX_QT_MESSAGES = 200;

static void gmtvtkMessageHandler(QtMsgType t, const QMessageLogContext &ctx, const QString &msg) {
	if (t != QtDebugMsg && t != QtInfoMsg) {
		// Qt calls the first level "warning". It is not one: every message that reaches here says
		// this code did something wrong — a teardown in the wrong order, a widget given two layouts,
		// a connect to a slot that does not exist. Nothing degrades gracefully afterwards; the defect
		// is simply not fatal on the spot. Reported as what it is, so nobody reads "warning" and
		// scrolls on.
		std::string line = std::string("Qt ERROR: ") + msg.toStdString();
		if (ctx.file && ctx.file[0]) line += std::string(" (") + ctx.file + ":" + std::to_string(ctx.line) + ")";
		if (g_qtMessages.size() >= GMTVTK_MAX_QT_MESSAGES) g_qtMessages.erase(g_qtMessages.begin());
		g_qtMessages.push_back(line);
		igmt_trail_add(line.c_str());              // and into the crash trail
	}
	if (g_prevMsgHandler) g_prevMsgHandler(t, ctx, msg);   // stderr keeps working, unchanged
}

static void ensureApp() {
	if (g_app) return;
	if (!g_prevMsgHandler) g_prevMsgHandler = qInstallMessageHandler(gmtvtkMessageHandler);
	// QApplication needs argc/argv that outlive it; there is none when driven from
	// a host, so fabricate a persistent dummy argv.
	static int   s_argc = 1;
	static char  s_arg0[] = "gmtvtk";
	static char *s_argv[] = { s_arg0, nullptr };
	// Qt hunts its platform plugin (platforms/qwindows.dll) relative to argv[0]'s directory at
	// QApplication construction time. argv[0] above is a fabricated dummy, so the real lookup
	// would land next to the HOST exe (julia.exe) — nowhere near the windeployqt-staged plugins
	// beside gmtvtk.dll (deps/build, see deps/CMakeLists.txt GMTVTK_PACKAGE) on a box without a
	// Qt install. Must run BEFORE the QApplication ctor below.
	QString modDir = gmtvtkModuleDir();
	if (!modDir.isEmpty()) QCoreApplication::addLibraryPath(modDir);
	QSurfaceFormat gl = QVTKOpenGLNativeWidget::defaultFormat();
	gl.setVersion(4, 3);                       // the card sorts Gaussian splats with it; Qt gives the best there is below it
	QSurfaceFormat::setDefaultFormat(gl);
	g_app = new QApplication(s_argc, s_argv);
#ifdef Q_OS_MACOS
	// macOS: the Dock icon is set by COCOA, never through QGuiApplication::setWindowIcon.
	// Qt's route (QCocoaIntegration::setApplicationIcon -> [NSImage imageFromQImage:] ->
	// QImage::toCGImage) carries QTBUG-147602 in Qt 6.11: qt_mac_cgImageFormatForImage releases the
	// CGColorSpace it creates BEFORE CGImageCreate uses it, so CGColorSpaceGetType reads freed memory
	// (user's crash reports 2026-11-17 and 2026-11-20, both inside ensureApp). Clearing the icon's colour
	// space (appIcon()) did not avoid it — the default sRGB branch has the same use-after-free. Here
	// NSImage decodes the embedded PNG itself: no QImage, no toCGImage, no Qt colour space at all.
	// Per-window setWindowIcon calls are safe on macOS: QCocoaWindow::setWindowIcon converts nothing
	// unless the window has a document file path, and no iGMT window sets one.
	// Plain Objective-C runtime calls looked up with dlsym: libobjc and AppKit are already in the process
	// (Qt's cocoa plugin loads them), and this single C++ translation unit cannot include AppKit headers.
	{
		using objc_obj        = void *;
		using sel_t       = void *;
		using class_fn    = objc_obj(*)(const char *);
		using sel_fn      = sel_t(*)(const char *);
		using push_fn     = void *(*)();
		using pop_fn      = void(*)(void *);
		using send0_fn    = objc_obj(*)(objc_obj, sel_t);
		using send1_fn    = objc_obj(*)(objc_obj, sel_t, objc_obj);
		using sendbuf_fn  = objc_obj(*)(objc_obj, sel_t, const void *, unsigned long);
		auto get_class = reinterpret_cast<class_fn>(dlsym(RTLD_DEFAULT, "objc_getClass"));
		auto sel       = reinterpret_cast<sel_fn>(dlsym(RTLD_DEFAULT, "sel_registerName"));
		auto pool_push = reinterpret_cast<push_fn>(dlsym(RTLD_DEFAULT, "objc_autoreleasePoolPush"));
		auto pool_pop  = reinterpret_cast<pop_fn>(dlsym(RTLD_DEFAULT, "objc_autoreleasePoolPop"));
		void *msg      = dlsym(RTLD_DEFAULT, "objc_msgSend");
		if (get_class && sel && pool_push && pool_pop && msg) {
			auto send0      = reinterpret_cast<send0_fn>(msg);
			auto send1      = reinterpret_cast<send1_fn>(msg);
			auto send_bytes = reinterpret_cast<sendbuf_fn>(msg);
			void *pool = pool_push();
			objc_obj ns_data  = get_class("NSData");
			objc_obj ns_image = get_class("NSImage");
			objc_obj ns_app   = get_class("NSApplication");
			if (ns_data && ns_image && ns_app) {
				objc_obj data = send_bytes(ns_data, sel("dataWithBytes:length:"), kAppIconPng, (unsigned long)kAppIconPngLen);
				objc_obj img  = data ? send1(send0(ns_image, sel("alloc")), sel("initWithData:"), data) : nullptr;
				if (img) {
					send1(send0(ns_app, sel("sharedApplication")), sel("setApplicationIconImage:"), img);
					send0(img, sel("release"));   // NSApp holds its own reference
				}
			}
			pool_pop(pool);
		}
	}
#else
	g_app->setWindowIcon(appIcon());   // taskbar / app-wide default icon
#endif
	// A PUSHED BUTTON MUST LOOK PUSHED. Windows' default style moves a button's face by a hair and
	// nothing else, which on a dialog full of buttons reads as "did that click even land?". One
	// app-wide rule (never per-dialog, so no button can be left out): pressed = a clearly darker
	// face with a sunken border, and a checked toggle holds that same look for as long as it is on.
	// Set on the QApplication, so it also covers buttons inside .ui files loaded at runtime.
	g_app->setStyleSheet(
		"QPushButton:pressed, QToolButton:pressed {"
		"  background-color: #9fb6cd; border: 2px inset #4a6c8a; padding-top: 2px; padding-left: 2px; }"
		"QPushButton:checked, QToolButton:checked {"
		"  background-color: #b9cbe0; border: 2px inset #4a6c8a; }"
		// EVERY message box's text can be selected and copied (user's standing order: an error the user
		// cannot copy is an error that cannot be reported). Here, once, on the application: it reaches
		// all ~560 QMessageBox sites, the static warning()/critical()/information() calls included, which
		// a per-site setTextInteractionFlags never could. 7 = selectable by mouse (1) and keyboard (2),
		// links still clickable (4).
		"QMessageBox { messagebox-text-interaction-flags: 7; }");
	g_app->installEventFilter(new EnterDefocusFilter(g_app));   // Enter defocuses any QLineEdit (app-wide)
	g_app->installEventFilter(new StickyTooltipFilter(g_app));  // tooltips stay up until the mouse moves on
	g_app->installEventFilter(new CrashTrailFilter(g_app));     // last user actions, for a crash report
}

// THE SHUTDOWN THE PROCESS NEVER HAD, and the reason every session ended with
//
//     QThreadStorage: entry 2 destroyed before end of thread 0x...
//     QThreadStorage: entry 1 destroyed before end of thread 0x...
//     QThreadStorage: entry 0 destroyed before end of thread 0x...
//
// The QApplication was deliberately leaked (`g_app` is never deleted), so nothing tore Qt down while
// the process was still a going concern. At exit the C runtime then ran Qt's own STATIC destructors,
// which free the per-thread storage of a thread — the main one — that Qt still has registered as
// alive. Qt says so, in those three lines, and it is right: the order is wrong. Nothing "fails", and
// that is exactly what made it easy to keep ignoring.
//
// Called from the host (gmtvtk_shutdown, via Julia's atexit) while the main thread is still the main
// thread: close every window, let the DeferredDelete events that closing posts actually run, then
// destroy the QApplication. After this Qt has no live thread data left to complain about, and the
// static destructors have nothing to do.
static void appShutdown() {
	if (!g_app) return;
	std::vector<Scene*> live(g_scenes.begin(), g_scenes.end());   // closing mutates g_scenes
	for (Scene *s : live)
		if (s && !s->tearingDown && s->win) s->win->close();      // WA_DeleteOnClose -> real destruction
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	g_app->processEvents(QEventLoop::ExcludeUserInputEvents);
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	delete g_app;
	g_app = nullptr;
	g_openWindows = 0;
	if (g_prevMsgHandler) { qInstallMessageHandler(g_prevMsgHandler); g_prevMsgHandler = nullptr; }
}

// Middle button, done by hand (not the default trackball, which the gizmo's left-drag
// observer + Qt make unreliable here):
//   - DRAG  -> pan: translate camera position + focal point so the world point under the
//              cursor (at the focal-plane depth) stays under the cursor.
//   - CLICK -> recenter: pick the SURFACE point (never the gizmo) and make it the new
//              centre of rotation, keeping the view direction + distance. The gizmo,
//              pinned to the focal point by PlaceCB, follows on the next render.
// Observed at priority 10; sets the abort flag per-event (so a plain mouse-move with the
// middle button up still reaches the coordinate readout + gizmo hover).
void MiddleCB(vtkObject *caller, unsigned long eid, void *clientData, void*) {
	Scene *s = static_cast<Scene*>(clientData);
	vtkRenderWindowInteractor *rwi = vtkRenderWindowInteractor::SafeDownCast(caller);
	if (!s || !rwi) return;
	vtkRenderer *ren = s->ren;
	vtkCamera *cam = (ren && ren->GetActiveCamera()) ? ren->GetActiveCamera() : nullptr;
	if (!ren || !cam) return;
	bool handled = false;

	if (eid == vtkCommand::MiddleButtonPressEvent) {
		fprintf(stderr, "[mid] PRESS @ %d,%d\n", rwi->GetEventPosition()[0], rwi->GetEventPosition()[1]); fflush(stderr);
		s->midDown = true; s->midMoved = false;
		s->midX = rwi->GetEventPosition()[0];
		s->midY = rwi->GetEventPosition()[1];
		vtkNew<vtkCellPicker> pk;
		pk->SetTolerance(0.0005);
		pk->PickFromListOn(); pk->AddPickList(surfProp(s));   // recenter target = surface only
		s->midPicked = (pk->Pick(s->midX, s->midY, 0.0, ren) != 0);
		if (s->midPicked) pk->GetPickPosition(s->midPick);
		handled = true;
	}
	else if (eid == vtkCommand::MouseMoveEvent && s->midDown) {
		const int x = rwi->GetEventPosition()[0], y = rwi->GetEventPosition()[1];
		fprintf(stderr, "[mid] DRAG -> %d,%d\n", x, y); fflush(stderr);
		if (std::abs(x - s->midX) > 2 || std::abs(y - s->midY) > 2) s->midMoved = true;
		// Project the focal point to display to get its depth, then unproject the old and
		// new cursor positions at that depth; the difference is the world-space pan.
		double fp[3]; cam->GetFocalPoint(fp);
		ren->SetWorldPoint(fp[0], fp[1], fp[2], 1.0); ren->WorldToDisplay();
		const double depth = ren->GetDisplayPoint()[2];
		ren->SetDisplayPoint((double)x, (double)y, depth);            ren->DisplayToWorld();
		double np[4]; for (int i=0;i<4;++i) np[i]=ren->GetWorldPoint()[i];
		ren->SetDisplayPoint((double)s->midX, (double)s->midY, depth); ren->DisplayToWorld();
		double op[4]; for (int i=0;i<4;++i) op[i]=ren->GetWorldPoint()[i];
		if (np[3]!=0.0) { np[0]/=np[3]; np[1]/=np[3]; np[2]/=np[3]; }
		if (op[3]!=0.0) { op[0]/=op[3]; op[1]/=op[3]; op[2]/=op[3]; }
		const double mot[3] = { op[0]-np[0], op[1]-np[1], op[2]-np[2] };
		double pos[3]; cam->GetPosition(pos);
		cam->SetFocalPoint(fp[0]+mot[0], fp[1]+mot[1], fp[2]+mot[2]);
		cam->SetPosition (pos[0]+mot[0], pos[1]+mot[1], pos[2]+mot[2]);
		ren->ResetCameraClippingRange();
		s->midX = x; s->midY = y;
		rwi->Render();
		handled = true;
	}
	else if (eid == vtkCommand::MiddleButtonReleaseEvent) {
		if (s->midDown && !s->midMoved && s->midPicked) {  // click, no drag -> recenter
			double pos[3], fpc[3]; cam->GetPosition(pos); cam->GetFocalPoint(fpc);
			const double dir[3] = { pos[0]-fpc[0], pos[1]-fpc[1], pos[2]-fpc[2] };
			cam->SetFocalPoint(s->midPick);
			cam->SetPosition(s->midPick[0]+dir[0], s->midPick[1]+dir[1], s->midPick[2]+dir[2]);
			ren->ResetCameraClippingRange();
			rwi->Render();
		}
		s->midDown = false;
		handled = true;
	}

	if (s->midCmd) s->midCmd->SetAbortFlagOnExecute(handled ? 1 : 0);
}

// Middle button reaches the Qt widget (left/right do) but the VTK interactor adapter was
// NOT delivering MiddleButton events to our observers ([mid] PRESS never fired). So drive
// middle-button PAN (drag) and RECENTER (click, no drag) straight from a Qt event filter
// installed on the widget — the same event path left-drag/right-click already use.
class MidPanFilter : public QObject {
public:
	Scene *s = nullptr;
	bool   down = false, moved = false;
	double lastX = 0, lastY = 0, pressX = 0, pressY = 0;
	explicit MidPanFilter(Scene *sc, QObject *parent) : QObject(parent), s(sc) {}
protected:
	// VTK display coords are bottom-up device pixels; Qt gives top-down logical pixels.
	void devPos(QMouseEvent *me, double &dx, double &dy) {
		const double r = s->widget->devicePixelRatioF();
		const int    H = s->widget->renderWindow()->GetSize()[1];
		dx = me->position().x() * r;
		dy = H - me->position().y() * r;
	}
	void panTo(double ox, double oy, double nx, double ny) {
		vtkRenderer *ren = s->ren; vtkCamera *cam = ren->GetActiveCamera(); if (!cam) return;
		double fp[3]; cam->GetFocalPoint(fp);
		ren->SetWorldPoint(fp[0], fp[1], fp[2], 1.0); ren->WorldToDisplay();
		const double depth = ren->GetDisplayPoint()[2];
		ren->SetDisplayPoint(nx, ny, depth); ren->DisplayToWorld();
		double np[4]; for (int i=0;i<4;++i) np[i]=ren->GetWorldPoint()[i];
		ren->SetDisplayPoint(ox, oy, depth); ren->DisplayToWorld();
		double op[4]; for (int i=0;i<4;++i) op[i]=ren->GetWorldPoint()[i];
		if (np[3]!=0.0){ np[0]/=np[3]; np[1]/=np[3]; np[2]/=np[3]; }
		if (op[3]!=0.0){ op[0]/=op[3]; op[1]/=op[3]; op[2]/=op[3]; }
		const double m[3] = { op[0]-np[0], op[1]-np[1], op[2]-np[2] };
		double pos[3]; cam->GetPosition(pos);
		cam->SetFocalPoint(fp[0]+m[0], fp[1]+m[1], fp[2]+m[2]);
		cam->SetPosition (pos[0]+m[0], pos[1]+m[1], pos[2]+m[2]);
		ren->ResetCameraClippingRange();
		s->widget->renderWindow()->Render();
	}
	void recenter(double x, double y) {
		vtkRenderer *ren = s->ren; vtkCamera *cam = ren->GetActiveCamera(); if (!cam) return;
		vtkNew<vtkCellPicker> pk; pk->SetTolerance(0.0005);
		pk->PickFromListOn(); pk->AddPickList(surfProp(s));
		if (pk->Pick(x, y, 0.0, ren)) {
			double pick[3]; pk->GetPickPosition(pick);
			double pos[3], fp[3]; cam->GetPosition(pos); cam->GetFocalPoint(fp);
			const double d[3] = { pos[0]-fp[0], pos[1]-fp[1], pos[2]-fp[2] };
			cam->SetFocalPoint(pick);
			cam->SetPosition(pick[0]+d[0], pick[1]+d[1], pick[2]+d[2]);
			ren->ResetCameraClippingRange();
			s->widget->renderWindow()->Render();
		}
	}
	bool eventFilter(QObject *obj, QEvent *ev) override {
		if (!s || !s->ren) return QObject::eventFilter(obj, ev);
		const QEvent::Type t = ev->type();
		if (t == QEvent::MouseButtonPress) {
			QMouseEvent *me = static_cast<QMouseEvent*>(ev);
			if (me->button() == Qt::MiddleButton) {
				fprintf(stderr, "[mid] PRESS (qt filter)\n"); fflush(stderr);
				down = true; moved = false;
				devPos(me, pressX, pressY); lastX = pressX; lastY = pressY;
				return true;
			}
		}
		else if (t == QEvent::MouseMove && down) {
			QMouseEvent *me = static_cast<QMouseEvent*>(ev);
			double x, y; devPos(me, x, y);
			if (std::abs(x - pressX) > 2 || std::abs(y - pressY) > 2) moved = true;
			panTo(lastX, lastY, x, y);
			lastX = x; lastY = y;
			return true;
		}
		else if (t == QEvent::MouseButtonRelease && down) {
			QMouseEvent *me = static_cast<QMouseEvent*>(ev);
			if (me->button() == Qt::MiddleButton) {
				if (!moved) {
					double x, y; devPos(me, x, y);
					// A plain middle-click (no drag) ON a symbol opens ITS properties — the only
					// trigger for symbolLayerMenu now (left-click stays free for double-click-drag,
					// see 20_gizmo.cpp; right-click still opens it too, via the generic context menu).
					if (vtkActor *sym = pickSymbolAt(s, (int)x, (int)y))
						symbolLayerMenu(s, sym, s->widget->mapToGlobal(me->position().toPoint()));
					else
						recenter(x, y);
				}
				down = false;
				return true;
			}
		}
		return QObject::eventFilter(obj, ev);
	}
};

// THE first size and place of a top-level window: the size it wants, CAPPED to the usable area of
// the screen it opens on (the one under the mouse), and, when capped, centred there. A plain
// resize(w, h) opened taller than a small screen -- 1366x768, or 1920x1080 at 150 % (~680 logical px
// usable) -- with the bottom (status bar, Scene Objects' last rows) cut off below the taskbar. Large screens get exactly
// the wanted size and place, as before. Called before show(); a size the window restores later wins.
static void fitWindowToScreen(QWidget *w, int wantW, int wantH) {
	QScreen *sc = QGuiApplication::screenAt(QCursor::pos());
	if (!sc) sc = QGuiApplication::primaryScreen();
	if (!sc) { w->resize(wantW, wantH); return; }
	const QRect av = sc->availableGeometry();
	const int frameH = 40, frameW = 16, gap = 20;          // title bar + borders sit outside resize()
	const int ww = std::max(200, std::min(wantW, av.width()  - frameW - gap));
	const int hh = std::max(200, std::min(wantH, av.height() - frameH - gap));
	w->resize(ww, hh);
	// Only a capped window is placed: the system's own cascade could start it low enough to push its
	// bottom off screen again. One that fits keeps the system's placement, as before -- so several
	// windows still cascade instead of all landing on the same spot.
	if (ww < wantW || hh < wantH)
		w->move(av.x() + std::max(0, (av.width()  - ww - frameW) / 2),
		        av.y() + std::max(0, (av.height() - hh - frameH) / 2));
}

// Accept dropped files on a window: on a URL drop, hand each LOCAL file path + THIS window's
// A modal "busy" dialog with an indeterminate bar, for an operation that blocks the UI thread.
// Lives HERE, not in 70_window.cpp, because the file-open path below has to raise it before it hands
// control to Julia — and 30_app.cpp comes first in the translation unit.
static void showBusyDialog(const char *title) {
	ensureApp();                          // the FIRST open happens before any window, hence before any
	if (!QApplication::instance()) return; // QApplication: create one rather than skip the dialog
	if (g_progress) delete g_progress;
	g_progress = new QProgressDialog();
	g_progress->setWindowTitle(title);
	g_progress->setRange(0, 0);
	g_progress->setCancelButton(nullptr);
	g_progress->setWindowModality(Qt::ApplicationModal);
	g_progress->show();
	g_progress->raise();
	QApplication::processEvents();        // paint it NOW: what follows never returns to the event loop
}
static void closeBusyDialog() {
	if (g_progress) { g_progress->close(); delete g_progress; g_progress = nullptr; }
	QApplication::processEvents();
}

#ifdef GMTVTK_MBEDIT
// EXPERIMENTAL (IGMT_WITH_MBEDIT in CMakeLists.txt). What the swath editor (deps/src/mbedit/, its
// own translation unit) needs from the viewer, handed over because it cannot call these statics by
// name. The ONE place it is built: every MB-System tool's host starts from it.
// Parking (defined in 90_c_api.cpp, after the parked-tool list they drive).
static void mbHostPark(void *win, QWidget *tool, const char *label, std::function<void()> show,
                       std::function<void()> remove);
static void mbHostUnpark(void *win, QWidget *tool);
static void *mbHostParkWhere(void *preferred);
static void mbHostParkOnMinimise(QWidget *tool, std::function<void()> park);
// The viewer's own 3-D view for a tool window (defined in 90_c_api.cpp, after GLView and the gizmo).
static void *mbView3dMake(QWidget *parent, std::function<bool()> armed, std::function<void(int, int, int)> tool,
                          std::function<void(QKeyEvent *, bool)> key, QWidget **widget, vtkRenderer **ren);
static void mbView3dSetBounds(void *view, const double b[6]);
static double mbView3dVE(void *view);
static void mbView3dSetVE(void *view, double ve);
static void mbView3dFrame(void *view);
// ...and on an existing viewer window (the 3D Soundings pane; defined in 90_c_api.cpp)
static void *mbView3dAttach(void *scene, std::function<bool()> armed, std::function<void(int, int, int)> tool,
                            std::function<void(QKeyEvent *, bool)> key, QWidget **widget, vtkRenderer **ren);
static void mbView3dDetach(void *view);
static vtkActor *mbAttachCloudActor(void *view);
static void mbAttachFrame(void *view);
static void mbAttachZRange(void *view, double zmin, double zmax);
static QWidget *mbAddPane(void *scene, QWidget *content, const char *title, std::function<void()> closed);
static void mbOpenCubeOnCloud(void *scene, const char *name, bool filter);   // 70_window.cpp
static void mbOpenGridOnCloud(void *scene, const char *name);                 // 70_window.cpp
static void mbResiduesOnCloud(void *scene);                                     // 70_window.cpp
// MB-System's GMT modules, grids and the viewer's other tools, for the swath editor (90_c_api.cpp)
static bool mbHostRunModule(const QString &module, const QStringList &args, QString &output);
static bool mbHostOpenTool(QWidget *parent, void *scene, const QString &tool, const QString &path, int format, long ping);
static void mbeditWarmup();
static MbEditHost mbeditViewerHost() {
	MbEditHost h;
	h.uiDir = gmtvtkUiDir();
	h.icon = appIcon();
	h.busyText = [](const char *text) {           // the app's ONE busy notice, re-labelled as it goes
		if (!g_progress)
			showBusyDialog("MBedit");
		if (g_progress) {
			g_progress->setLabelText(QString::fromUtf8(text));
			QApplication::processEvents();
		}
	};
	h.busyOff = []() { closeBusyDialog(); };
	h.windowOpened = []() { g_openWindows++; };   // a top-level the Julia pump must keep alive
	h.windowClosed = []() { if (g_openWindows > 0) g_openWindows--; };
	h.startDir = []() { return prefStartDir(); };
	h.rememberDir = [](const QString &path) { rememberStartDir(path); };
	h.setting = [](const char *key) { return igmtSettings().value(key).toString(); };
	h.setSetting = [](const char *key, const QString &value) { igmtSettings().setValue(key, value); };
	h.parkWhere = mbHostParkWhere;
	h.park = mbHostPark;
	h.unpark = mbHostUnpark;
	h.parkOnMinimise = mbHostParkOnMinimise;
	h.sceneWindow = [](void *scene) -> QWidget * {
		Scene *s = static_cast<Scene *>(scene);
		return sceneAlive(s) ? s->win : nullptr;
	};
	h.view3dMake = mbView3dMake;
	h.view3dSetBounds = mbView3dSetBounds;
	h.view3dVE = mbView3dVE;
	h.view3dSetVE = mbView3dSetVE;
	h.view3dFrame = mbView3dFrame;
	h.view3dAttach = mbView3dAttach;
	h.view3dDetach = mbView3dDetach;
	h.attachCloudActor = mbAttachCloudActor;
	h.attachFrame = mbAttachFrame;
	h.attachZRange = mbAttachZRange;
	h.addPane = mbAddPane;
	h.openCubeOnCloud = mbOpenCubeOnCloud;
	h.openGridOnCloud = mbOpenGridOnCloud;
	h.residuesOnCloud = mbResiduesOnCloud;
	h.runModule = mbHostRunModule;
	h.openTool = mbHostOpenTool;
	h.cloudSelection = [](void *scene, int *ids, int cap) -> int {
		Scene *s = static_cast<Scene *>(scene);
		if (!sceneAlive(s))
			return 0;
		int k = 0;
		for (vtkIdType id : s->rbSel) {
			if (ids && k < cap)
				ids[k] = int(id);
			k++;
		}
		return ids ? std::min(k, cap) : k;
	};
	return h;
}
#endif // GMTVTK_MBEDIT

#ifdef GMTVTK_MBVELOCITY
// EXPERIMENTAL (IGMT_WITH_MBVELOCITYTOOL). The sound velocity tool (deps/src/mbvelocitytool/) is
// handed the swath editor's host, verbatim: only the busy notice it raises carries its own name.
static MbEditHost mbvelocityViewerHost() {
	MbEditHost h = mbeditViewerHost();
	h.busyText = [](const char *text) {
		if (!g_progress)
			showBusyDialog("MBvelocitytool");
		if (g_progress) {
			g_progress->setLabelText(QString::fromUtf8(text));
			QApplication::processEvents();
		}
	};
	return h;
}
#endif // GMTVTK_MBVELOCITY

#ifdef GMTVTK_MBNAVEDIT
// EXPERIMENTAL (IGMT_WITH_MBNAVEDIT). The navigation editor (deps/src/mbnavedit/) is handed the swath
// editor's host, verbatim: only the busy notice it raises carries its own name.
static MbEditHost mbnaveditViewerHost() {
	MbEditHost h = mbeditViewerHost();
	h.busyText = [](const char *text) {
		if (!g_progress)
			showBusyDialog("MBnavedit");
		if (g_progress) {
			g_progress->setLabelText(QString::fromUtf8(text));
			QApplication::processEvents();
		}
	};
	return h;
}
#endif // GMTVTK_MBNAVEDIT

#ifdef GMTVTK_MBEDITVIZ
// EXPERIMENTAL (IGMT_WITH_MBEDITVIZ). What mbeditviz (deps/src/mbeditviz/) needs from the viewer: the
// swath editor's host plus the survey map, an ordinary window of this viewer driven through the C
// API's own grid/overlay calls. Defined in 90_c_api.cpp, next to the calls it wraps.
static MbEditVizHost mbeditvizViewerHost();
#endif // GMTVTK_MBEDITVIZ

#ifdef GMTVTK_MBGRDVIZ
// EXPERIMENTAL (IGMT_WITH_MBGRDVIZ). What mbgrdviz (deps/src/mbgrdviz/) needs from the viewer: its
// windows' grids and elements, read and added through the viewer's own builders. Defined in
// 90_c_api.cpp, next to the calls it wraps.
static MbGrdVizHost mbgrdvizViewerHost();
#endif // GMTVTK_MBGRDVIZ

#ifdef GMTVTK_PCE
// EXPERIMENTAL (IGMT_WITH_PCE). The point cloud editor gets the swath editor's host plus mbgrdviz's
// window doors (a window's grid, the file door). Defined in 90_c_api.cpp.
static PceHost pceViewerHost();
#endif // GMTVTK_PCE

#ifdef GMTVTK_WCDVIEWER
// EXPERIMENTAL (IGMT_WITH_WCDVIEWER). The water column viewer: the swath editor's host plus the Julia
// side's callbacks (src/wcdviewer.jl). Defined in 90_c_api.cpp.
static WcdHost wcdViewerHost();
static bool wcdWired();                    // has Julia handed over its callbacks yet
#endif // GMTVTK_WCDVIEWER

// EVERY route that opens a data file goes through here: drag-and-drop, File > Open, Recent Files,
// the desktop-icon launch. The point is WHERE the dialog is raised — on this side of the call, before
// Julia is entered. Julia cannot do it for itself on the first open: its own `_load_dialog_begin` sits
// inside a method that Julia is still COMPILING, so the dialog only appeared once compilation had
// finished, i.e. at the same moment as the grid. Here it is on screen before any of that starts.
static void juliaOpenFile(Scene *s, const char *path) {
	if (!g_juliaDrop) return;
	const QString base = QFileInfo(QString::fromUtf8(path)).fileName();
	showBusyDialog(base.isEmpty() ? "Opening…" : QString("Opening %1…").arg(base).toUtf8().constData());
	g_juliaDrop(s, path);
	closeBusyDialog();
}

// Scene *to Julia (g_juliaDrop), which reads the file and adds it INTO this window. One filter
// per window so it knows which Scene received the drop.
struct DropFilter : QObject {
	Scene *s = nullptr;
	explicit DropFilter(Scene *sc) : s(sc) {}
protected:
	bool eventFilter(QObject *obj, QEvent *ev) override {
		const QEvent::Type t = ev->type();
		if (t == QEvent::DragEnter || t == QEvent::DragMove) {
			auto *de = static_cast<QDragMoveEvent*>(ev);
			if (de->mimeData() && de->mimeData()->hasUrls()) { de->acceptProposedAction(); return true; }
		} else if (t == QEvent::Drop) {
			auto *de = static_cast<QDropEvent*>(ev);
			if (de->mimeData() && de->mimeData()->hasUrls()) {
				for (const QUrl &u : de->mimeData()->urls()) {
					const QString f = u.toLocalFile();
					if (!f.isEmpty()) {
						const QByteArray utf8 = f.toUtf8();        // keep the buffer alive across the call
						juliaOpenFile(s, utf8.constData());        // busy dialog up before Julia is entered
					}
				}
				de->acceptProposedAction();
				return true;
			}
		}
		return QObject::eventFilter(obj, ev);
	}
};

// Wire file drag-and-drop into a window (called for EVERY viewer window). The widget must
// accept drops AND have the filter installed so QEvent::Drop is delivered + intercepted.
static void enableFileDrops(QMainWindow *win, QWidget *widget, Scene *s) {
	DropFilter *filt = new DropFilter(s);   // one per window (carries its Scene*); freed with the window
	filt->setParent(win);                   // parented to the window -> destroyed with it
	win->setAcceptDrops(true);
	widget->setAcceptDrops(true);
	win->installEventFilter(filt);
	widget->installEventFilter(filt);
}

// ============================================================================================
// Ctrl+V — paste the clipboard INTO a window
// ============================================================================================
// Ctrl+V keeps its ORDINARY meaning inside any text entry (the in-window Julia console, a dialog's
// edit box, an editable combo): a window-scoped shortcut fires BEFORE the focus widget sees the
// key, so the handler first offers the paste to the focused widget when that widget has a paste()
// slot. Returns true when it did — the caller then does nothing else. Probing the metaobject (not
// a qobject_cast list of every text class) keeps it quiet and covers widgets we never enumerated.
static bool pasteIntoFocusedTextEntry() {
	QWidget *f = QApplication::focusWidget();
	if (!f || f->metaObject()->indexOfMethod("paste()") < 0) return false;
	return QMetaObject::invokeMethod(f, "paste");
}

// Read the clipboard and hand it to `s`'s Julia paste callback. Returns false when the clipboard
// holds nothing usable (the caller says so in its status bar).
//  - copied FILES (Explorer's Copy puts file: URLs on the clipboard) go through juliaOpenFile, i.e.
//    the drop path verbatim — pasting a copied file is opening that file.
//  - an IMAGE is flattened to packed RGB and handed over as bytes (no temp file, same buffer layout
//    as the GeoTIFF screenshot path: (band, col, row) once wrapped in Julia).
//  - TEXT goes over as-is; Julia owns the number parsing.
static bool scenePasteClipboard(Scene *s) {
	const QMimeData *md = QApplication::clipboard()->mimeData();
	if (!md) return false;
	if (md->hasUrls()) {
		bool any = false;
		for (const QUrl &u : md->urls()) {
			const QString f = u.toLocalFile();
			if (f.isEmpty()) continue;
			const QByteArray utf8 = f.toUtf8();      // keep the buffer alive across the call
			juliaOpenFile(s, utf8.constData());      // busy dialog up before Julia is entered
			any = true;
		}
		if (any) return true;
	}
	if (!g_juliaPaste) return false;
	if (md->hasImage()) {
		QImage im = qvariant_cast<QImage>(md->imageData());
		if (!im.isNull()) {
			if (im.hasAlphaChannel()) {              // flatten onto white: the image path here is RGB
				QImage flat(im.size(), QImage::Format_RGB888);
				flat.fill(Qt::white);
				QPainter p(&flat);
				p.drawImage(0, 0, im);
				p.end();
				im = flat;
			}
			else {
				im = im.convertToFormat(QImage::Format_RGB888);
			}
			const int w = im.width(), h = im.height();
			// Copy row by row: a QImage scanline is padded to a 4-byte boundary, the buffer Julia
			// wraps must be tightly packed w*3.
			std::vector<unsigned char> buf((size_t)w * (size_t)h * 3);
			for (int r = 0; r < h; ++r)
				memcpy(buf.data() + (size_t)r * (size_t)w * 3, im.constScanLine(r), (size_t)w * 3);
			showBusyDialog("Pasting image…");        // up before Julia is entered, as for a drop
			g_juliaPaste(s, "", buf.data(), w, h, 3);
			closeBusyDialog();
			return true;
		}
	}
	if (md->hasText() && !md->text().trimmed().isEmpty()) {
		const QByteArray utf8 = md->text().toUtf8();
		g_juliaPaste(s, utf8.constData(), nullptr, 0, 0, 0);
		return true;
	}
	return false;
}

// ONE Ctrl+V mechanism for every window kind (3-D viewer, X,Y tool, …): builds the shared "Paste"
// action with the standard shortcut and the text-entry hand-back above. The CALLER adds it to its
// own File menu (that is what activates the shortcut window-wide) and supplies what a paste does
// there. Never a second key handler per window type.
static QAction *makePasteAction(QWidget *win, std::function<void()> onPaste) {
	QAction *a = new QAction("&Paste", win);
	a->setShortcut(QKeySequence::Paste);
	a->setShortcutContext(Qt::WindowShortcut);
	a->setToolTip("Paste the clipboard (image, numeric table, or a copied file) into this window");
	QObject::connect(a, &QAction::triggered, win, [onPaste]() {
		if (pasteIntoFocusedTextEntry()) return;    // console / edit box keeps the normal Ctrl+V
		onPaste();
	});
	return a;
}

// ============================================================================================
// "Open full manual page" — a small green disk with a white question mark, sitting in the LOWER-LEFT
// corner of a module dialog's button row. STANDING RULE: every module dialog carries one. ONE helper
// for all of them; the icon is painted here, not shipped as an asset, so it scales to whatever size
// a caller asks for and can never go missing from an install.
//
// Clicking it hands the MODULE NAME to Julia (g_juliaOpenManual -> _on_open_manual, src/manual.jl),
// which opens that module's page under https://www.generic-mapping-tools.org/GMTjl_doc/.
// Lives in this fragment (not 70_window.cpp) so the dialogs defined EARLIER there can use it too.
// ============================================================================================
static QIcon makeHelpDiskIcon(int px) {
	QPixmap pm(px, px);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(46, 160, 67));                     // green disk
	p.drawEllipse(0, 0, px - 1, px - 1);
	QFont fnt = p.font();
	fnt.setBold(true);
	fnt.setPixelSize(int(px * 0.72));
	p.setFont(fnt);
	p.setPen(Qt::white);                                 // white question mark
	p.drawText(QRect(0, 0, px, px), Qt::AlignCenter, "?");
	p.end();
	return QIcon(pm);
}

// THE door to the iGMT manual in the browser. `page` = a docs/src page name without .md ("84-seisstations");
// empty = the manual's front page. A plain openUrl, so it works when the Julia bridge is not up. Every
// "?", "Tutorial" and Help-menu entry that opens an iGMT manual page goes through here — never its own URL.
// (The GMT module pages the dialogs' addManualButton disks open are another site, reached through Julia.)
static bool g_manualUrlRecord = false;   // tests (gmtvtk_manual_url_test): record the URL, open no browser
static QString g_manualUrlLast;
static void openManualPage(QWidget *parent, const QString &page = QString()) {
	const QString base = "https://www.generic-mapping-tools.org/InteractiveGMT";
	const QUrl u(page.isEmpty() ? base : base + "/dev/" + page + "/");
	if (g_manualUrlRecord) {
		g_manualUrlLast = u.toString();
		return;
	}
	if (!QDesktopServices::openUrl(u))
		QMessageBox::warning(parent, parent ? parent->windowTitle() : QString("Manual"),
		                     QString("Could not open a browser for\n\n%1").arg(u.toString()));
}

// THE look of the green ? disk: no frame (the disk IS the button), a hand cursor, never the focus (it must
// not steal Enter/Tab from the real controls). Every help button of the app is styled here.
static void styleHelpDisk(QToolButton *b, int px = 18) {
	if (!b) return;
	b->setIcon(makeHelpDiskIcon(px));
	b->setIconSize(QSize(px, px));
	b->setAutoRaise(true);
	b->setText(QString());
	b->setCursor(Qt::PointingHandCursor);
	b->setFocusPolicy(Qt::NoFocus);
}

// The documentation buttons of a .ui dialog, by object name: "tutorial" (a QToolButton, becomes the green
// ? disk and opens the HELP page named by its `page` property) and every "link_<anything>" button (keeps
// its own text, "Tutorial", and opens the page named by its `page`: the other page of a tool that has a
// help page and a tutorial). A button with no `page` is left alone.
static void wireDocButtons(QDialog *d) {
	if (!d) return;
	if (auto *tb = d->findChild<QToolButton *>("tutorial")) {
		const QString page = tb->property("page").toString();
		if (!page.isEmpty()) {
			styleHelpDisk(tb);
			if (tb->toolTip().isEmpty()) tb->setToolTip("Open the help page: every control of this dialog explained.");
			QObject::connect(tb, &QToolButton::clicked, d, [d, page]() { openManualPage(d, page); });
		}
	}
	for (QAbstractButton *lb : d->findChildren<QAbstractButton *>()) {
		const QString page = lb->property("page").toString();
		if (!lb->objectName().startsWith("link_") || page.isEmpty()) continue;
		lb->setCursor(Qt::PointingHandCursor);
		lb->setFocusPolicy(Qt::NoFocus);
		QObject::connect(lb, &QAbstractButton::clicked, d, [d, page]() { openManualPage(d, page); });
	}
}

// Insert the button at the FRONT of `row` — the dialogs' bottom row starts with a stretch, so index 0
// puts it hard against the lower-left corner, opposite Compute/Close. This overload is for dialogs
// built in C++ (their button row has no object name to look up).
// `moduleOf` is asked for the page name AT CLICK TIME, so a dialog that drives several modules (the
// interpolation dialog: surface / nearneighbor / triangulate / block* / greenspline) opens the page
// of whatever method is selected right then. The fixed-name overloads below feed it a constant —
// one implementation of the button, never a second copy for the varying case.
static void addManualButton(QDialog *dlg, QBoxLayout *row, std::function<QString()> moduleOf) {
	if (!dlg || !row) return;
	auto *btn = new QToolButton(dlg);
	styleHelpDisk(btn);
	btn->setToolTip("Open full manual page");
	QObject::connect(btn, &QToolButton::clicked, dlg, [dlg, moduleOf]() {
		if (!g_juliaOpenManual) {
			QMessageBox::warning(dlg, "Manual", "Manual: callback not registered (rebuild/restart needed?).");
			return;
		}
		const QString moduleName = moduleOf();
		if (!g_juliaOpenManual(moduleName.toUtf8().constData()))
			QMessageBox::warning(dlg, "Manual",
				QString("Could not open the manual page for %1.").arg(moduleName));
	});
	row->insertWidget(0, btn);
}

static void addManualButton(QDialog *dlg, QBoxLayout *row, const QString &moduleName) {
	addManualButton(dlg, row, [moduleName]() { return moduleName; });
}

// Reflow every tooltip in a dialog into a readable PARAGRAPH. Qt lays a plain-text tooltip out on one
// line however long it is, which on a sentence of explanation gives a ribbon stretching past the
// screen edge and is unreadable. A RICH-text tooltip is word-wrapped by Qt itself, so each long one is
// turned into rich text held in a table of a fixed width — about `cols` characters of the tooltip
// font — and Qt breaks it ONCE, at word boundaries, to fit that width.
// NO hand-inserted line breaks: they used to be put in at `cols` characters, and Qt then wrapped each
// of those lines AGAIN at its own tooltip width, which is narrower on a large font — every line lost
// its last word to a line of its own ("automatically," / "good" / "a"). One wrap, done by the layout
// engine, cannot do that. Tooltips that already carry markup are left alone, and so are short ones.
// One function, applied where every .ui dialog finishes, so no dialog has to remember to do it.
static void wrapTooltips(QWidget *root, int cols = 64) {
	if (!root) return;
	QList<QWidget *> all = root->findChildren<QWidget *>();
	all.prepend(root);
	for (QWidget *w : all) {
		const QString t = w->toolTip();
		const QString r = wrappedTooltip(t, cols);
		if (r != t) w->setToolTip(r);
	}
}

// Same thing for a dialog loaded from a .ui, where the bottom row is the one named
// "horizontalLayout_buttons" by convention. This is also where a .ui dialog FINISHES being built —
// every one of them calls it as its last construction step — so the tooltip reflow above rides
// along here rather than being remembered separately in twenty constructors.
static void addManualButton(QDialog *dlg, const QString &moduleName) {
	if (!dlg) return;
	addManualButton(dlg, dlg->findChild<QHBoxLayout *>("horizontalLayout_buttons"), moduleName);
	wrapTooltips(dlg);
}

static void addManualButton(QDialog *dlg, std::function<QString()> moduleOf) {
	if (!dlg) return;
	addManualButton(dlg, dlg->findChild<QHBoxLayout *>("horizontalLayout_buttons"), std::move(moduleOf));
	wrapTooltips(dlg);
}

// STANDING RULE: wherever a dialog shows a Region (xmin/xmax/ymin/ymax), an "OR Ref grid" row goes
// DIRECTLY BELOW it — pick a grid and its own region fills the boxes, exactly as the grdsample
// dialog's GeoGridGeometry does. Same helper for every such group so the row always looks and
// behaves the same; `regionGrid` must be a layout holding ONLY the region, so appending lands the
// row immediately under it. Pass the increment boxes too when the dialog has them: a reference grid
// then supplies its spacing as well (the meta string carries w/e/s/n/dx/dy/nx/ny).
//
// The grid is read ONLY by the "..." button (or a double-click in the box, which clicks it) — never
// from an edit box's own signal: see only-action-button-executes-dialog.
// Companion to addRefGridRow, one row below it: the grids ALREADY LOADED in the window the dialog was
// opened from. Same Region boxes, same "somebody else's geometry fills these in" job — the difference
// is only where the geometry comes from, a file on disk or a layer on screen, so the two rows sit
// together and behave alike. Picking one also reports its COORDINATE KIND through `onPick`
// (non-zero = lon/lat), so the tool computes in the reference system of the grid it was aimed at
// instead of assuming one.
// One candidate for either grid-source row: a grid that can hand its own geometry to a Region.
struct RegionGridCand { QString name; double x0, x1, y0, y1, dx, dy; int geog; };

// THE behaviour of the "OR Window grid" row, given a combo box that already exists. A dialog whose
// .ui declares the row (fault_plane_demo.ui) calls this directly; addWindowGridRow() below creates
// the standard row and then calls this very function. SACRED_LAW: one operation, ONE function — a
// .ui-declared row must never grow a second copy of this logic, and a fix here fixes both.
static void wireWindowGridRow(QDialog *dlg, QComboBox *combo, Scene *s,
                              QLineEdit *xmin, QLineEdit *xmax, QLineEdit *ymin, QLineEdit *ymax,
                              QLineEdit *xinc = nullptr, QLineEdit *yinc = nullptr,
                              std::function<void(int)> onPick = nullptr) {
	if (!dlg || !combo || !s || !xmin || !xmax || !ymin || !ymax) return;
	std::vector<RegionGridCand> cands;
	if (s->gnx > 1 && s->gny > 1)                     // the base surface, when it is a grid at all
		cands.push_back({ QString::fromStdString(s->surfName.empty() ? std::string("Surface") : s->surfName),
		                  s->gx0, s->gx1, s->gy0, s->gy1, s->gdx, s->gdy, s->baseGeog });
	for (auto &ex : s->extras) {                      // every dropped / computed grid layer
		if (ex.isImage || ex.isMesh || ex.gnx < 2 || ex.gny < 2) continue;
		cands.push_back({ QString::fromStdString(ex.name), ex.gx0, ex.gx1, ex.gy0, ex.gy1,
		                  (ex.gx1 - ex.gx0)/(ex.gnx - 1), (ex.gy1 - ex.gy0)/(ex.gny - 1), ex.geog });
	}
	combo->setToolTip("<html>A grid already loaded in the iGMT window this dialog belongs<br>"
	                  "to: its region, spacing and coordinate kind fill in above.</html>");
	combo->clear();
	combo->addItem(cands.empty() ? "(no grid in the window)" : "(pick a grid)");
	for (const RegionGridCand &c : cands) combo->addItem(c.name);
	combo->setEnabled(!cands.empty());
	QObject::connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), dlg,
		[cands, xmin, xmax, ymin, ymax, xinc, yinc, onPick](int i) {
			if (i <= 0 || i > int(cands.size())) return;
			const RegionGridCand &c = cands[size_t(i - 1)];
			xmin->setText(QString::number(c.x0, 'g', 12));  xmax->setText(QString::number(c.x1, 'g', 12));
			ymin->setText(QString::number(c.y0, 'g', 12));  ymax->setText(QString::number(c.y1, 'g', 12));
			if (xinc && c.dx > 0) xinc->setText(QString::number(c.dx, 'g', 12));
			if (yinc && c.dy > 0) yinc->setText(QString::number(c.dy, 'g', 12));
			if (onPick) onPick(c.geog);
		});
}

static void addWindowGridRow(QDialog *dlg, QGridLayout *regionGrid, Scene *s,
                             QLineEdit *xmin, QLineEdit *xmax, QLineEdit *ymin, QLineEdit *ymax,
                             QLineEdit *xinc = nullptr, QLineEdit *yinc = nullptr,
                             std::function<void(int)> onPick = nullptr) {
	if (!dlg || !regionGrid || !s) return;
	const int row = regionGrid->rowCount();
	auto *lbl   = new QLabel("OR Window grid", dlg);
	auto *combo = new QComboBox(dlg);
	combo->setMaximumWidth(280);   // spans 4 shared columns — must not blow their width up (own region law)
	regionGrid->addWidget(lbl,   row, 0);
	regionGrid->addWidget(combo, row, 1, 1, 4);
	wireWindowGridRow(dlg, combo, s, xmin, xmax, ymin, ymax, xinc, yinc, std::move(onPick));
}

// THE behaviour of the "OR Ref grid" row, given a box and a browse button that already exist — same
// split as wireWindowGridRow above, same reason.
static void wireRefGridRow(QDialog *dlg, QLineEdit *edit, QAbstractButton *btn,
                           QLineEdit *xmin, QLineEdit *xmax, QLineEdit *ymin, QLineEdit *ymax,
                           QLineEdit *xinc = nullptr, QLineEdit *yinc = nullptr) {
	if (!dlg || !edit || !btn || !xmin || !xmax || !ymin || !ymax) return;
	edit->setToolTip("Pick a grid/image; its own region fills the boxes above.");
	QObject::connect(btn, &QAbstractButton::clicked, dlg, [dlg, edit, xmin, xmax, ymin, ymax, xinc, yinc]() {
		QString f = QFileDialog::getOpenFileName(dlg, "Select reference grid", prefStartDir(),
		                                         "Grid/Image files (*.nc *.grd *.tif *.tiff);;All files (*)");
		if (f.isEmpty()) return;
		rememberStartDir(f);
		edit->setText(f);
		if (!g_juliaGridMeta) return;
		const char *m = g_juliaGridMeta(f.toUtf8().constData());
		if (!m) return;
		const QStringList meta = QString::fromUtf8(m).split('/');   // copy at once (Julia-owned buffer)
		if (meta.size() < 4) return;
		xmin->setText(meta[0]);  xmax->setText(meta[1]);
		ymin->setText(meta[2]);  ymax->setText(meta[3]);
		if (meta.size() >= 6) {
			if (xinc) xinc->setText(meta[4]);
			if (yinc) yinc->setText(meta[5]);
		}
	});
	fileBoxDoubleClick(edit, btn);
}

static void addRefGridRow(QDialog *dlg, QGridLayout *regionGrid,
                          QLineEdit *xmin, QLineEdit *xmax, QLineEdit *ymin, QLineEdit *ymax,
                          QLineEdit *xinc = nullptr, QLineEdit *yinc = nullptr) {
	if (!dlg || !regionGrid) return;
	const int row = regionGrid->rowCount();
	auto *lbl = new QLabel("OR Ref grid", dlg);
	auto *edit = new QLineEdit(dlg);
	edit->setMaximumWidth(240);   // spans 3 shared columns — must not blow their width up (own region law)
	auto *btn = new QToolButton(dlg);
	btn->setText("...");
	regionGrid->addWidget(lbl,  row, 0);
	regionGrid->addWidget(edit, row, 1, 1, 3);
	regionGrid->addWidget(btn,  row, 4);
	wireRefGridRow(dlg, edit, btn, xmin, xmax, ymin, ymax, xinc, yinc);
}

// Procedural HDR environment for image-based lighting. A flat azimuthal gradient
// looks dull (no directional light), so this bakes a studio-ish equirectangular
// sky: cool bright zenith -> warm horizon -> darker ground, PLUS a soft bright
// "sun" disk that gives PBR its directional specular pop. Values >1 are HDR.
