// 87_gsview.cpp — GSview: a PostScript viewer window, the way Ghostscript's own `gs` / `gswin64`
// display window works, inside iGMT.
//
// The Ghostscript interpreter runs IN THIS PROCESS, from the same Ghostscript library GMT.jl ships
// (GMT.gslib — the host hands its path over with gmtvtk_gsview_set_lib). It draws with Ghostscript's
// `display` device straight into a memory buffer of its own; this window paints that buffer while the
// page is being drawn (progressive, as gswin64 shows it) and keeps a copy of every finished page.
// The PostScript arrives as bytes (gmtvtk_gsview_set_ps): a .ps/.eps file, a GMT.jl figure, a GMTps
// fished out of the GMT session. No raster file is ever written.
//
// The interpreter blocks while it interprets, so it runs on a worker thread, one per window (as
// gswin64 runs it on a thread of its own). Two passes per render: Ghostscript's `bbox` device finds the
// marks (GMT.jl's classic pages are 32767 pt square — never rasterised whole), then the `display` device
// draws the page cropped to them at the window's zoom. Zoom = render again at the new resolution: a
// PostScript page is vector, so it is always sharp.
//
// API used: gsapi_* (gs-stalone psi/iapi.h) and the display device's callback table (gs-stalone
// devices/gdevdsp.h, display_callback_s, version 3.0, fetched through gsapi_register_callout with
// DISPLAY_CALLOUT_GET_CALLBACK). Both are declared here, not #included, so the viewer needs no
// Ghostscript headers at build time and no Ghostscript at all until a GSview window is opened.

#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <QLibrary>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QSplitter>
#include <QFontDatabase>
#include <QWheelEvent>
#include <QToolBar>
#include <QStatusBar>
#include <QTimer>
#include <QLabel>

// ---------------------------------------------------------------------------
//  Ghostscript API, resolved at run time
// ---------------------------------------------------------------------------

// gdevdsp.h: struct display_callback_s, version 3.0 — copied field for field (layout must match).
struct GsDisplayCallback {
	int size;
	int version_major;
	int version_minor;
	int (*display_open)(void *handle, void *device);
	int (*display_preclose)(void *handle, void *device);
	int (*display_close)(void *handle, void *device);
	int (*display_presize)(void *handle, void *device, int width, int height, int raster, unsigned int format);
	int (*display_size)(void *handle, void *device, int width, int height, int raster, unsigned int format,
	                    unsigned char *pimage);
	int (*display_sync)(void *handle, void *device);
	int (*display_page)(void *handle, void *device, int copies, int flush);
	int (*display_update)(void *handle, void *device, int x, int y, int w, int h);
	void *(*display_memalloc)(void *handle, void *device, size_t size);
	int (*display_memfree)(void *handle, void *device, void *mem);
	int (*display_separation)(void *handle, void *device, int component, const char *component_name,
	                          unsigned short c, unsigned short m, unsigned short y, unsigned short k);
	int (*display_adjust_band_height)(void *handle, void *device, int bandheight);
	int (*display_rectangle_request)(void *handle, void *device, void **memory, int *ox, int *oy,
	                                 int *raster, int *plane_raster, int *x, int *y, int *w, int *h);
};

// gdevdsp.h: gs_display_get_callback_t, the data block of the DISPLAY_CALLOUT_GET_CALLBACK (0) callout.
struct GsDisplayGetCallback {
	GsDisplayCallback *callback;
	void *caller_handle;
};

// gdevdsp.h format bits: RGB, 8 bits a component, one unused byte LAST, little-endian (blue first), top
// row first — bytes B,G,R,x = QImage::Format_RGB32 on every little-endian machine iGMT runs on.
static const unsigned int GSV_FORMAT = (1u << 2) | (1u << 7) | (1u << 11) | (1u << 16);

typedef int (*GsCalloutFn)(void *instance, void *handle, const char *device, int id, int size, void *data);
typedef int (*GsStdioFn)(void *handle, const char *str, int len);
typedef int (*GsStdinFn)(void *handle, char *buf, int len);
typedef int (*GsPollFn)(void *handle);

struct GsApi {
	bool tried = false;
	bool ok    = false;
	std::string err;
	QLibrary *lib = nullptr;
	int  (*new_instance)(void **pinstance, void *caller_handle) = nullptr;
	void (*delete_instance)(void *instance) = nullptr;
	int  (*set_arg_encoding)(void *instance, int encoding) = nullptr;
	int  (*set_stdio_with_handle)(void *instance, GsStdinFn in, GsStdioFn out, GsStdioFn err, void *handle) = nullptr;
	int  (*set_poll_with_handle)(void *instance, GsPollFn poll, void *handle) = nullptr;
	int  (*register_callout)(void *instance, GsCalloutFn callout, void *handle) = nullptr;
	int  (*init_with_args)(void *instance, int argc, char **argv) = nullptr;
	int  (*run_string_begin)(void *instance, int user_errors, int *pexit_code) = nullptr;
	int  (*run_string_continue)(void *instance, const char *str, unsigned int length, int user_errors,
	                            int *pexit_code) = nullptr;
	int  (*run_string_end)(void *instance, int user_errors, int *pexit_code) = nullptr;
	int  (*run_string_with_length)(void *instance, const char *str, unsigned int length, int user_errors,
	                               int *pexit_code) = nullptr;
	int  (*exit)(void *instance) = nullptr;
};

static GsApi       g_gs;
static std::string g_gsLibPath;     // set by the host (gmtvtk_gsview_set_lib) = GMT.gslib
static std::mutex  g_gsLoadMutex;   // the library is loaded once, by whichever worker gets there first

// Load the Ghostscript library and resolve every gsapi_* the viewer calls. Worker thread; once.
static bool gsLoad() {
	std::lock_guard<std::mutex> lk(g_gsLoadMutex);
	if (g_gs.tried)
		return g_gs.ok;
	g_gs.tried = true;
	if (g_gsLibPath.empty()) {
		g_gs.err = "the Ghostscript library path was not given (GMT.gslib)";
		return false;
	}
	g_gs.lib = new QLibrary(QString::fromStdString(g_gsLibPath));
	if (!g_gs.lib->load()) {
		g_gs.err = "cannot load " + g_gsLibPath + ": " + g_gs.lib->errorString().toStdString();
		return false;
	}
	struct { const char *name; void **slot; } fns[] = {
		{"gsapi_new_instance",           (void **)&g_gs.new_instance},
		{"gsapi_delete_instance",        (void **)&g_gs.delete_instance},
		{"gsapi_set_arg_encoding",       (void **)&g_gs.set_arg_encoding},
		{"gsapi_set_stdio_with_handle",  (void **)&g_gs.set_stdio_with_handle},
		{"gsapi_set_poll_with_handle",   (void **)&g_gs.set_poll_with_handle},
		{"gsapi_register_callout",       (void **)&g_gs.register_callout},
		{"gsapi_init_with_args",         (void **)&g_gs.init_with_args},
		{"gsapi_run_string_begin",       (void **)&g_gs.run_string_begin},
		{"gsapi_run_string_continue",    (void **)&g_gs.run_string_continue},
		{"gsapi_run_string_end",         (void **)&g_gs.run_string_end},
		{"gsapi_run_string_with_length", (void **)&g_gs.run_string_with_length},
		{"gsapi_exit",                   (void **)&g_gs.exit},
	};
	for (auto &f : fns) {
		*f.slot = (void *)g_gs.lib->resolve(f.name);
		if (!*f.slot) {
			g_gs.err = std::string(f.name) + " not found in " + g_gsLibPath;
			return false;
		}
	}
	g_gs.ok = true;
	return true;
}

// ---------------------------------------------------------------------------
//  The viewer
// ---------------------------------------------------------------------------

struct GsView {
	// --- UI thread only ---
	QWidget        *root     = nullptr;   // its own top-level window (never docked in an iGMT window)
	QWidget        *panel    = nullptr;   // the viewer itself: toolbar, page, messages, status line
	QLabel         *status   = nullptr;   // what is on screen (size, resolution) / "Rendering…"
	QAction        *msgAct   = nullptr;   // shows / hides the messages pane
	QScrollArea    *scroll   = nullptr;
	QWidget        *page     = nullptr;   // paints the live buffer / the finished page
	QPlainTextEdit *msgs     = nullptr;   // Ghostscript's own stdout/stderr (gswin64's text window)

	QProgressBar   *busy     = nullptr;
	QLabel         *pageLbl  = nullptr;
	QTimer         *tick     = nullptr;   // repaints the page while Ghostscript draws it
	QTimer         *refit    = nullptr;   // debounces "fit to window" re-renders on resize
	QObject        *ctx      = nullptr;   // receiver of the worker's posts; deleted after the worker joins
	std::vector<QImage> pages;            // the finished pages of the last complete render
	int    cur      = 0;                  // page on screen
	bool   fit      = true;               // zoom follows the window size
	double zoom     = 1.0;                // 1.0 = 72 dpi * device pixel ratio (100 %)
	double shownZoom = 1.0;               // the zoom of the picture on screen (fit mode computes its own)

	// --- shared with the worker, under mu ---
	std::mutex mu;
	std::condition_variable cv;
	std::string ps;                       // the whole PostScript program
	int    reqGen   = 0;                  // render requests made
	bool   quit     = false;
	double reqZoom  = 1.0;
	bool   reqFit   = true;
	int    viewW    = 800, viewH = 600;   // viewport, device pixels
	double dpr      = 1.0;
	bool   rendering = false;
	unsigned char *live = nullptr;        // Ghostscript's buffer while the display device is open
	int    lw = 0, lh = 0, lraster = 0;
	std::vector<QImage> jobPages;         // pages finished by the running render
	std::atomic<bool> abort{false};       // a newer request or a close: stop interpreting now

	// --- worker only ---
	std::string jobLog;                   // Ghostscript's text output of the running pass
	std::thread th;
};

static std::set<GsView*> g_gsviews;

static bool gsvAlive(GsView *v) { return v && g_gsviews.count(v); }

// --- display device callbacks (worker thread; handle = the GsView) ---
static int gsvOpen(void *, void *) { return 0; }
static int gsvClose(void *, void *) { return 0; }
static int gsvPresize(void *, void *, int, int, int, unsigned int) { return 0; }
static int gsvSync(void *, void *) { return 0; }
static int gsvUpdate(void *h, void *) { return static_cast<GsView*>(h)->abort ? -1 : 0; }
static int gsvUpdateRect(void *h, void *, int, int, int, int) { return gsvUpdate(h, nullptr); }

static int gsvPreclose(void *h, void *) {
	GsView *v = static_cast<GsView*>(h);
	std::lock_guard<std::mutex> lk(v->mu);
	v->live = nullptr;                    // the buffer is about to be freed by Ghostscript
	return 0;
}

static int gsvSize(void *h, void *, int width, int height, int raster, unsigned int format, unsigned char *pimage) {
	GsView *v = static_cast<GsView*>(h);
	std::lock_guard<std::mutex> lk(v->mu);
	v->live = (format == GSV_FORMAT) ? pimage : nullptr;
	v->lw = width;  v->lh = height;  v->lraster = raster;
	return 0;
}

// showpage: keep a copy of the finished page (the buffer is cleared for the next one).
static int gsvPage(void *h, void *, int, int) {
	GsView *v = static_cast<GsView*>(h);
	std::lock_guard<std::mutex> lk(v->mu);
	if (v->live && v->lw > 0 && v->lh > 0)
		v->jobPages.push_back(QImage(v->live, v->lw, v->lh, v->lraster, QImage::Format_RGB32).copy());
	return 0;
}

static GsDisplayCallback g_gsvCallback = {
	(int)sizeof(GsDisplayCallback), 3, 0,
	gsvOpen, gsvPreclose, gsvClose, gsvPresize, gsvSize, gsvSync, gsvPage, gsvUpdateRect,
	nullptr, nullptr, nullptr, nullptr, nullptr
};

// The display device asks for its callback table through the callout (gdevdsp.h, modern method).
static int gsvCallout(void *, void *handle, const char *device, int id, int size, void *data) {
	if (!device || strcmp(device, "display") != 0 || id != 0 || size < (int)sizeof(GsDisplayGetCallback))
		return -1;                        // gs_error_unknownerror = unclaimed
	GsDisplayGetCallback *cb = static_cast<GsDisplayGetCallback*>(data);
	cb->callback      = &g_gsvCallback;
	cb->caller_handle = handle;
	return 0;
}

static int gsvStdin(void *, char *, int) { return 0; }   // no keyboard input: EOF
static int gsvStdout(void *h, const char *str, int len) {
	static_cast<GsView*>(h)->jobLog.append(str, (size_t)len);
	return len;
}
static int gsvPoll(void *h) { return static_cast<GsView*>(h)->abort ? -1 : 0; }

// One Ghostscript run of `ps` with `args` (argv[0] included). Returns gsapi's code (<0 = failed).
// `prologue` runs first; `showpageIfNone` ends a program that never called showpage (a GMT.jl classic
// figure still open with -K) so the marks drawn so far are shown. The bbox device reports only at
// showpage and cannot tell whether one came, so `bboxPass` always ends with one: after a program that
// had its own, that extra page is empty and reports a zero box, which the caller skips.
static int gsvRun(GsView *v, std::vector<std::string> &args, const std::string &prologue, const std::string &ps,
                  bool showpageIfNone, bool bboxPass) {
	void *inst = nullptr;
	int code = g_gs.new_instance(&inst, v);
	if (code < 0)
		return code;
	g_gs.set_arg_encoding(inst, 1);                                   // GS_ARG_ENCODING_UTF8
	g_gs.set_stdio_with_handle(inst, gsvStdin, gsvStdout, gsvStdout, v);
	g_gs.set_poll_with_handle(inst, gsvPoll, v);
	g_gs.register_callout(inst, gsvCallout, v);
	std::vector<char *> argv;
	for (auto &a : args)
		argv.push_back(&a[0]);
	int exitCode = 0;
	code = g_gs.init_with_args(inst, (int)argv.size(), argv.data());
	if (code >= 0 && !prologue.empty())
		code = g_gs.run_string_with_length(inst, prologue.data(), (unsigned)prologue.size(), 0, &exitCode);
	if (code >= 0) {
		code = g_gs.run_string_begin(inst, 0, &exitCode);
		const size_t CHUNK = 65536;                                   // gsapi_run_string_continue's limit
		for (size_t off = 0; off < ps.size() && !v->abort; off += CHUNK) {
			size_t n = std::min(CHUNK, ps.size() - off);
			code = g_gs.run_string_continue(inst, ps.data() + off, (unsigned)n, 0, &exitCode);
			if (code < 0 && code != -106)                             // gs_error_NeedInput = more, please
				break;
		}
		if (code >= 0 || code == -106)
			code = g_gs.run_string_end(inst, 0, &exitCode);
	}
	if (code >= 0 && showpageIfNone && !v->abort) {
		bool none;
		{ std::lock_guard<std::mutex> lk(v->mu); none = v->jobPages.empty(); }
		if (none || bboxPass)
			code = g_gs.run_string_with_length(inst, "showpage\n", 9, 0, &exitCode);
	}
	int ce = g_gs.exit(inst);
	g_gs.delete_instance(inst);
	if (code == -101)                                                 // gs_error_Quit: the program said quit
		code = 0;
	return (code < 0) ? code : ce;
}

// Worker: wait for a request, render it, post the result. Runs until the window closes.
static void gsvWorker(GsView *v) {
	int done = 0;
	for (;;) {
		std::string ps;
		int gen;
		bool fit;
		double zoom, dpr;
		int vw, vh;
		{
			std::unique_lock<std::mutex> lk(v->mu);
			v->cv.wait(lk, [v, done]() { return v->quit || v->reqGen != done; });
			if (v->quit)
				return;
			gen = v->reqGen;  ps = v->ps;  fit = v->reqFit;  zoom = v->reqZoom;  dpr = v->dpr;
			vw = v->viewW;  vh = v->viewH;
			v->abort = false;
			v->rendering = true;
			v->jobPages.clear();
		}
		std::string log, status;
		bool failed = false;
		double shown = 0.0;               // zoom of this render, 0 = none made
		if (!gsLoad()) {
			log = "GSview: " + g_gs.err + "\n";
			failed = true;
		}
		else if (ps.empty()) {
			status = "No PostScript";
		}
		else {
			// Pass 1 — where are the marks? (-dPSL_no_pagefill: GMT's PSL would otherwise paint the whole
			// page white, and the bounding box would be the page.)
			std::vector<std::string> a1 = {"gsview", "-dQUIET", "-dNOPAUSE", "-dPSL_no_pagefill", "-sDEVICE=bbox"};
			v->jobLog.clear();
			int c1 = gsvRun(v, a1, "", ps, true, true);
			std::string bblog = v->jobLog;
			double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
			for (size_t p = bblog.find("%%HiResBoundingBox:"); p != std::string::npos;
			     p = bblog.find("%%HiResBoundingBox:", p + 1)) {
				double a, b, c, d;
				if (sscanf(bblog.c_str() + p + 19, "%lf %lf %lf %lf", &a, &b, &c, &d) == 4 && c > a && d > b) {
					x0 = std::min(x0, a);  y0 = std::min(y0, b);  x1 = std::max(x1, c);  y1 = std::max(y1, d);
				}
			}
			if (v->abort) {
				// superseded: the next request starts at once
			}
			else if (!(x1 > x0 && y1 > y0)) {
				log = bblog;
				status = (c1 < 0) ? "PostScript error (see Messages)" : "Nothing drawn";
				failed = c1 < 0;
			}
			else {
				// Pass 2 — draw it. The page is the bounding box plus a 4 pt rim; BeginPage moves the
				// marks onto it and survives the program's own setpagedevice (same crop as GMT.jl's
				// ps2image, _gs_crop).
				x0 = std::floor(x0) - 4;  y0 = std::floor(y0) - 4;
				x1 = std::ceil(x1) + 4;   y1 = std::ceil(y1) + 4;
				double wpt = x1 - x0, hpt = y1 - y0;
				double res = fit ? 72.0 * std::min(vw / wpt, vh / hpt) : 72.0 * zoom * dpr;
				const double maxPx = 16000.0;                             // a 1 GB page at most
				res = std::min(res, 72.0 * maxPx / std::max(wpt, hpt));
				res = std::max(res, 4.0);
				char r[64], dw[64], dh[64], fmt[64];
				snprintf(r,   sizeof r,   "-r%.4f", res);
				snprintf(dw,  sizeof dw,  "-dDEVICEWIDTHPOINTS=%d",  (int)wpt);
				snprintf(dh,  sizeof dh,  "-dDEVICEHEIGHTPOINTS=%d", (int)hpt);
				snprintf(fmt, sizeof fmt, "-dDisplayFormat=%u", GSV_FORMAT);
				std::vector<std::string> a2 = {"gsview", "-dQUIET", "-dNOPAUSE", "-sDEVICE=display", fmt, r,
				                               "-dFIXEDMEDIA", dw, dh, "-dGraphicsAlphaBits=4", "-dTextAlphaBits=4"};
				char pro[160];
				snprintf(pro, sizeof pro, "<</BeginPage {pop %g %g translate}>> setpagedevice\n", -x0, -y0);
				v->jobLog.clear();
				int c2 = gsvRun(v, a2, pro, ps, true, false);
				log = v->jobLog;
				failed = c2 < 0 && !v->abort;
				char st[160];
				snprintf(st, sizeof st, "%.0f x %.0f pt   %.0f dpi", wpt, hpt, res / dpr);
				status = st;
				shown = res / (72.0 * dpr);
				if (failed)
					status += "   PostScript error (see Messages)";
			}
		}
		done = gen;
		std::vector<QImage> pages;
		bool superseded;
		{
			std::lock_guard<std::mutex> lk(v->mu);
			pages.swap(v->jobPages);
			v->rendering = false;
			superseded = v->abort || v->reqGen != done;
		}
		if (superseded)
			continue;                     // a newer request is waiting; its result is the one to show
		for (auto &im : pages)
			im.setDevicePixelRatio(dpr);
		QMetaObject::invokeMethod(v->ctx, [v, pages, log, status, failed, shown]() {
			if (!gsvAlive(v))
				return;
			v->tick->stop();
			if (shown > 0.0)
				v->shownZoom = shown;
			if (!pages.empty()) {         // an empty result (error before any page) keeps the old picture
				v->pages = pages;
				if (v->cur >= (int)v->pages.size())
					v->cur = (int)v->pages.size() - 1;
			}
			v->busy->setVisible(false);
			if (!log.empty())
				v->msgs->appendPlainText(QString::fromUtf8(log.data(), (int)log.size()).trimmed());
			if (failed)
				v->msgAct->setChecked(true);   // gswin64 shows its text window when something goes wrong
			v->pageLbl->setText(QString(" %1 / %2 ").arg(v->pages.empty() ? 0 : v->cur + 1).arg(v->pages.size()));
			v->status->setText(QString::fromStdString(status));
			if (!v->pages.empty()) {
				const QImage &im = v->pages[v->cur];
				v->page->setFixedSize(qRound(im.width() / im.devicePixelRatio()),
				                      qRound(im.height() / im.devicePixelRatio()));
			}
			v->page->update();
		}, Qt::QueuedConnection);
	}
}

// Ask for a new render with the window's current zoom (UI thread).
static void gsvRequest(GsView *v) {
	QWidget *vp = v->scroll->viewport();
	double dpr = v->panel->devicePixelRatioF();
	{
		std::lock_guard<std::mutex> lk(v->mu);
		v->reqFit  = v->fit;
		v->reqZoom = v->zoom;
		v->dpr     = dpr;
		v->viewW   = std::max(16, (int)((vp->width()  - 4) * dpr));
		v->viewH   = std::max(16, (int)((vp->height() - 4) * dpr));
		v->reqGen++;
		v->abort = true;                  // stop a render in progress: this one replaces it
	}
	v->cv.notify_all();
	v->busy->setVisible(true);
	v->status->setText("Rendering…");
	v->tick->start();
}


// Zoom by `factor`, or back to fit-to-window (UI thread).
static void gsvZoom(GsView *v, double factor, bool toFit) {
	if (toFit) {
		v->fit = true;
	}
	else {
		double base = v->fit ? v->shownZoom : v->zoom;   // leaving fit mode starts from what is on screen
		v->fit  = false;
		v->zoom = std::min(64.0, std::max(0.02, base * factor));
	}
	gsvRequest(v);
}

// Show page `k` of the last render (UI thread).
static void gsvShowPage(GsView *v, int k) {
	if (v->pages.empty())
		return;
	v->cur = std::max(0, std::min(k, (int)v->pages.size() - 1));
	const QImage &im = v->pages[v->cur];
	v->page->setFixedSize(qRound(im.width() / im.devicePixelRatio()), qRound(im.height() / im.devicePixelRatio()));
	v->pageLbl->setText(QString(" %1 / %2 ").arg(v->cur + 1).arg(v->pages.size()));
	v->page->update();
}

// The page: paints Ghostscript's buffer while it draws, the finished page afterwards.
struct GsvPage : public QWidget {
	GsView *v;
	explicit GsvPage(GsView *view) : QWidget(), v(view) {}
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.fillRect(rect(), Qt::white);
		std::lock_guard<std::mutex> lk(v->mu);   // the buffer cannot be freed while it is painted
		if (v->rendering && v->live && v->lw > 0 && v->lh > 0) {
			QImage im(v->live, v->lw, v->lh, v->lraster, QImage::Format_RGB32);
			im.setDevicePixelRatio(v->dpr);
			p.drawImage(0, 0, im);
		}
		else if (v->cur < (int)v->pages.size()) {
			p.drawImage(0, 0, v->pages[v->cur]);
		}
	}
};

// The viewport's events: a resize re-fits (fit mode), Ctrl+wheel zooms.
struct GsvFilter : public QObject {
	GsView *v;
	explicit GsvFilter(GsView *view, QObject *parent) : QObject(parent), v(view) {}
	bool eventFilter(QObject *o, QEvent *e) override {
		if (e->type() == QEvent::Resize && v->fit) {
			v->refit->start();
		}
		else if (e->type() == QEvent::Wheel && (static_cast<QWheelEvent*>(e)->modifiers() & Qt::ControlModifier)) {
			int d = static_cast<QWheelEvent*>(e)->angleDelta().y();
			if (d != 0)
				gsvZoom(v, d > 0 ? 1.25 : 0.8, false);
			return true;
		}
		return QObject::eventFilter(o, e);
	}
};

// SAVE AS: the PostScript on show, written to PDF / PNG / JPEG / TIFF / EPS / BMP by GMT's own psconvert
// (host InteractiveGMT._gsv_save, gsview.jl), cropped to the figure's marks; .ps keeps the program as it
// is. Rasters ask for their resolution (300 dpi offered). The program crosses as a FILE, never through
// the eval string: it is written next to the output, converted, and deleted.
static void gsvSaveAs(GsView *v) {
	std::string ps;
	{ std::lock_guard<std::mutex> lk(v->mu); ps = v->ps; }
	if (ps.empty()) { QMessageBox::information(v->panel, "Save as", "There is no figure to save."); return; }
	if (!g_juliaEval) { QMessageBox::warning(v->panel, "Save as", "The Julia bridge is not registered."); return; }
	static QString lastDir;
	const QString base = QFileInfo(v->root->windowTitle()).completeBaseName();
	QString filt, start = QDir(lastDir.isEmpty() ? QDir::homePath() : lastDir).filePath(base.isEmpty() ? "figure" : base);
	const QString filters = "PDF (*.pdf);;PNG (*.png);;JPEG (*.jpg);;TIFF (*.tiff);;EPS (*.eps);;BMP (*.bmp);;PostScript (*.ps)";
	QString out = QFileDialog::getSaveFileName(v->panel, "Save the figure as", start, filters, &filt);
	if (out.isEmpty()) return;
	const QRegularExpression extRx("\\*(\\.\\w+)");
	QString ext = QFileInfo(out).suffix().toLower();
	if (ext.isEmpty()) {                                     // no extension typed: the chosen type's
		const QRegularExpressionMatch m = extRx.match(filt);
		out += m.hasMatch() ? m.captured(1) : QString(".pdf");
		ext = QFileInfo(out).suffix().toLower();
	}
	lastDir = QFileInfo(out).absolutePath();
	int dpi = 300;
	if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "tif" || ext == "tiff" || ext == "bmp") {
		bool ok = false;
		dpi = QInputDialog::getInt(v->panel, "Save as", "Resolution (dots per inch):", 300, 30, 2400, 50, &ok);
		if (!ok) return;
	}
	const QString tmp = QDir(lastDir).filePath(QString(".gsv_save_%1.ps").arg(QCoreApplication::applicationPid()));
	{
		QFile f(tmp);
		if (!f.open(QIODevice::WriteOnly)) {
			QMessageBox::warning(v->panel, "Save as", "Could not write in " + lastDir);
			return;
		}
		f.write(ps.data(), (qint64)ps.size());
	}
	const QString cmd = QString("InteractiveGMT._gsv_save(raw\"%1\",raw\"%2\",%3)")
		.arg(QDir::toNativeSeparators(tmp)).arg(QDir::toNativeSeparators(out)).arg(dpi);
	std::vector<char> buf(1 << 13);
	showBusyDialog("Converting the figure…");
	const int n = g_juliaEval(nullptr, cmd.toUtf8().constData(), buf.data(), (int)buf.size());
	closeBusyDialog();
	QFile::remove(tmp);
	if (n < 0 || !QFileInfo::exists(out)) {
		QMessageBox::warning(v->panel, "Save as", "The figure was not saved.\n\n" + QString::fromUtf8(buf.data(), n < 0 ? -n : n));
		return;
	}
	v->status->setText("Saved " + QDir::toNativeSeparators(out));
}

// Build a viewer, in a window of its own: independent of every iGMT window, never docked in one.
static GsView *buildGsView(const char *title) {
	ensureApp();
	GsView *v = new GsView();
	v->ctx = new QObject();
	const QString ttl = title && title[0] ? QString::fromUtf8(title) : QString("PostScript");

	// The viewer panel: toolbar on top, the page (and the messages pane) in the middle, a status line.
	v->panel = new QWidget();
	QVBoxLayout *lay = new QVBoxLayout(v->panel);
	lay->setContentsMargins(0, 0, 0, 0);
	lay->setSpacing(0);

	// Viewer toolbar: zoom (fit / in / out / 100 %), page navigation, messages toggle. Its shortcuts work
	// only while the focus is in the viewer, so they never fight the iGMT window's own.
	QToolBar *tb = new QToolBar(v->panel);
	tb->setIconSize(QSize(16, 16));
	lay->addWidget(tb);
	auto local = [v](QAction *a) { a->setShortcutContext(Qt::WidgetWithChildrenShortcut); v->panel->addAction(a); };
	QAction *aSave = tb->addAction("Save as…");           // PDF / PNG / JPEG / TIFF / EPS / BMP / PS (gsvSaveAs)
	aSave->setToolTip("Save or convert the figure: PDF, PNG, JPEG, TIFF, EPS, BMP or PostScript (Ctrl+S)");
	aSave->setShortcut(QKeySequence("Ctrl+S"));
	tb->addSeparator();
	QAction *aFit = tb->addAction("Fit");                 // zoom follows the viewer's size
	aFit->setToolTip("Fit the page to the viewer (Ctrl+0)");
	aFit->setShortcut(QKeySequence("Ctrl+0"));
	QAction *aIn = tb->addAction("+");                    // render at 1.25x the current zoom
	aIn->setToolTip("Zoom in (Ctrl++, Ctrl+wheel)");
	aIn->setShortcuts({QKeySequence("Ctrl++"), QKeySequence("Ctrl+=")});
	QAction *aOut = tb->addAction("−");              // render at 0.8x the current zoom
	aOut->setToolTip("Zoom out (Ctrl+-, Ctrl+wheel)");
	aOut->setShortcut(QKeySequence("Ctrl+-"));
	QAction *a100 = tb->addAction("100%");                // 72 dpi on the screen: the page's real size
	a100->setToolTip("Actual size (Ctrl+1)");
	a100->setShortcut(QKeySequence("Ctrl+1"));
	tb->addSeparator();
	QAction *aPrev = tb->addAction("◀");             // previous page
	aPrev->setToolTip("Previous page (Page Up)");
	aPrev->setShortcut(QKeySequence(Qt::Key_PageUp));
	v->pageLbl = new QLabel(" 0 / 0 ");                   // page n of N
	tb->addWidget(v->pageLbl);
	QAction *aNext = tb->addAction("▶");             // next page
	aNext->setToolTip("Next page (Page Down)");
	aNext->setShortcut(QKeySequence(Qt::Key_PageDown));
	tb->addSeparator();
	v->msgAct = tb->addAction("Messages");                // shows/hides Ghostscript's text output pane
	v->msgAct->setToolTip("Ghostscript's text output");
	v->msgAct->setCheckable(true);
	for (QAction *a : {aSave, aFit, aIn, aOut, a100, aPrev, aNext})
		local(a);

	// Middle: the page in a scroll area on a grey desk (like gswin64's window); under it, hidden until
	// asked for or an error, Ghostscript's own text output.
	QSplitter *sp = new QSplitter(Qt::Vertical, v->panel);
	v->scroll = new QScrollArea(sp);
	v->scroll->setAlignment(Qt::AlignCenter);
	v->scroll->viewport()->setObjectName("gsvDesk");
	v->scroll->viewport()->setStyleSheet("#gsvDesk { background: #7f7f7f; }");   // grey desk round the page
	v->page = new GsvPage(v);
	v->page->setFixedSize(10, 10);
	v->scroll->setWidget(v->page);
	v->scroll->viewport()->installEventFilter(new GsvFilter(v, v->scroll));
	v->msgs = new QPlainTextEdit(sp);                     // Ghostscript messages (errors included)
	v->msgs->setReadOnly(true);
	v->msgs->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	v->msgs->setVisible(false);
	sp->setStretchFactor(0, 4);
	sp->setStretchFactor(1, 1);
	lay->addWidget(sp, 1);
	QObject::connect(v->msgAct, &QAction::toggled, v->msgs, [v](bool on) { v->msgs->setVisible(on); });

	// Status line: what is on screen, and an indeterminate bar while Ghostscript works (no dead time).
	QHBoxLayout *st = new QHBoxLayout();
	st->setContentsMargins(6, 2, 6, 2);
	v->status = new QLabel();                             // page size and resolution / "Rendering…"
	st->addWidget(v->status, 1);
	v->busy = new QProgressBar();                         // busy while Ghostscript draws
	v->busy->setRange(0, 0);
	v->busy->setMaximumWidth(120);
	v->busy->setMaximumHeight(12);
	v->busy->setVisible(false);
	st->addWidget(v->busy);
	lay->addLayout(st);

	QObject::connect(aSave, &QAction::triggered, v->panel, [v]() { gsvSaveAs(v); });
	QObject::connect(aFit,  &QAction::triggered, v->panel, [v]() { gsvZoom(v, 1.0, true); });
	QObject::connect(aIn,   &QAction::triggered, v->panel, [v]() { gsvZoom(v, 1.25, false); });
	QObject::connect(aOut,  &QAction::triggered, v->panel, [v]() { gsvZoom(v, 0.8, false); });
	QObject::connect(a100,  &QAction::triggered, v->panel, [v]() { v->fit = false; v->zoom = 1.0; gsvRequest(v); });
	QObject::connect(aPrev, &QAction::triggered, v->panel, [v]() { gsvShowPage(v, v->cur - 1); });
	QObject::connect(aNext, &QAction::triggered, v->panel, [v]() { gsvShowPage(v, v->cur + 1); });

	// Repaints the page about ten times a second while Ghostscript draws it (progressive display).
	v->tick = new QTimer(v->panel);
	v->tick->setInterval(100);
	QObject::connect(v->tick, &QTimer::timeout, v->panel, [v]() {
		int w = 0, h = 0;
		double dpr = 1.0;
		{
			std::lock_guard<std::mutex> lk(v->mu);
			if (v->rendering && v->live) { w = v->lw;  h = v->lh;  dpr = v->dpr; }
		}
		if (w > 0 && h > 0)
			v->page->setFixedSize(qRound(w / dpr), qRound(h / dpr));
		v->page->update();
	});
	// Fit mode: re-render a moment after the viewer stops being resized.
	v->refit = new QTimer(v->panel);
	v->refit->setSingleShot(true);
	v->refit->setInterval(250);
	QObject::connect(v->refit, &QTimer::timeout, v->panel, [v]() {
		bool have;
		{ std::lock_guard<std::mutex> lk(v->mu); have = !v->ps.empty(); }
		if (v->fit && have)
			gsvRequest(v);
	});

	// Its own top-level window.
	QMainWindow *w = new QMainWindow();
	w->setAttribute(Qt::WA_DeleteOnClose, true);
	w->setWindowTitle(ttl);
	w->setWindowIcon(appIcon());
	w->setCentralWidget(v->panel);
	fitWindowToScreen(w, 900, 1000);
	v->root = w;
	g_openWindows++;                                      // or the Julia pump would stop driving it

	v->th = std::thread(gsvWorker, v);
	g_gsviews.insert(v);
	QObject::connect(v->root, &QObject::destroyed, [v]() {
		if (g_openWindows > 0) g_openWindows--;
		g_gsviews.erase(v);
		{
			std::lock_guard<std::mutex> lk(v->mu);
			v->quit  = true;
			v->abort = true;              // the poll callback stops the interpreter
		}
		v->cv.notify_all();
		if (v->th.joinable())
			v->th.join();
		delete v->ctx;                    // drops any result the worker posted after the viewer went
		delete v;
	});
	v->root->show();
	splashDropOnShow();   // `iGMT file.ps`: this window IS the launch, so the launcher's splash goes with it
	return v;
}

// Bring the viewer's window into view: un-minimised, raised and activated.
static void gsvRaise(GsView *v) {
	v->root->show();
	v->root->raise();
	if (v->root->isMinimized())
		v->root->showNormal();
	v->root->activateWindow();
}

// Replace (append = false) or extend (append = true) the PostScript program and render it.
static void gsvSetPS(GsView *v, const char *buf, long long len, bool append) {
	{
		std::lock_guard<std::mutex> lk(v->mu);
		if (!append)
			v->ps.clear();
		if (buf && len > 0)
			v->ps.append(buf, (size_t)len);
	}
	gsvRequest(v);
}
