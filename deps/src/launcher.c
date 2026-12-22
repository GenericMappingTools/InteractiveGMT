/* iGMT desktop launcher — ONE program, three operating systems.
 *
 * Replaces the Windows-only script trio (iview_app.vbs + installer/make_desktop_shortcut.vbs +
 * iview_splash.hta): those could never exist on Linux/macOS, so those two platforms had no
 * desktop icon at all. Everything they did lives here, in portable C with three thin
 * platform blocks.
 *
 * Two modes:
 *
 *   igmt [--julia=PATH] [--root=PATH] [files...]
 *       Launch. Resolves the InteractiveGMT package root and julia's executable, spawns
 *       `julia -t auto [--project=root] <root>/iview_app.jl <files...>` DETACHED, and (Windows)
 *       shows the splash until the viewer window signals it is up.
 *
 *   igmt --install-shortcut [--julia=PATH] [--root=PATH]
 *       Create/refresh the desktop entry: a .lnk on Windows, a .desktop on Linux, an .app
 *       bundle on macOS. Run by _ensure_desktop_shortcut() (src/InteractiveGMT.jl) at
 *       precompile time, which knows both paths for certain and passes them as hints.
 *
 *   igmt --shortcut --name=NAME --target=PATH [--icon=PATH] [--comment=TEXT]
 *       A desktop entry for a program iGMT installed -- VectorCraft, PhotoCraft, see
 *       src/craftapps.jl -- so it also starts outside iGMT. See shortcut_mode.
 *
 * WHERE THE BINARY LIVES: the PACKAGE ROOT, beside iview_app.jl and igmt.ico — that is what the
 * desktop entry points at. A release zip unpacks it into <depot>/gmtvtk_runtime/deps/build, so
 * --install-shortcut copies it up into the package root from there. <home>/.gmt is for SETTINGS
 * (iGMT.ini) and receives nothing but igmt_launcher.ini: never a binary, never an icon copy.
 * The ini records only the julia, shared by every iGMT on the machine -- each launcher finds its
 * own package root from where it sits. Every --install-shortcut run, that is every precompile,
 * rewrites it. A launch takes the first julia on PATH and uses the ini's julia only when PATH has none
 * (see find_julia); if that is stale too it falls back to a live search, the old .vbs's search.
 *
 * Pure C, no Qt, no VTK, no dependency on gmtvtk.dll: this must run BEFORE Julia exists in the
 * process, and must still put a readable error on screen on a machine where nothing works.
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>   /* CommandLineToArgvW */
#include <objidl.h>
#include <olectl.h>
#include <ocidl.h>
#define PATHSEP '\\'
#define PATHSEPS "\\"
#define ENVSEP ';'
#define EXESUF ".exe"
#else
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <time.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#else
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#endif
#define PATHSEP '/'
#define PATHSEPS "/"
#define ENVSEP ':'
#define EXESUF ""
#endif

#define MAXP 4096

/* ------------------------------------------------------------------ small path/file helpers */

static void joinp(char *out, size_t n, const char *a, const char *b)
{
	size_t la = strlen(a);
	if (la && (a[la - 1] == '/' || a[la - 1] == '\\'))
		snprintf(out, n, "%s%s", a, b);
	else
		snprintf(out, n, "%s%c%s", a, PATHSEP, b);
}

static void parent_of(char *p)
{
	char *s = p + strlen(p);
	while (s > p && *s != '/' && *s != '\\') s--;
	*s = 0;
}

#ifdef _WIN32
static wchar_t *wide(const char *s)
{
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
			MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
	return w;
}

static char *utf8(const wchar_t *w)
{
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	char *s = (char *)malloc((size_t)n);
	WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
	return s;
}
#endif

static int file_exists(const char *p)
{
#ifdef _WIN32
	wchar_t *w = wide(p);
	DWORD a = GetFileAttributesW(w);
	free(w);
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
#else
	struct stat st;
	return stat(p, &st) == 0 && !S_ISDIR(st.st_mode);
#endif
}

static void delete_file(const char *p)
{
#ifdef _WIN32
	wchar_t *w = wide(p);
	DeleteFileW(w);
	free(w);
#else
	unlink(p);
#endif
}

static int dir_exists(const char *p)
{
#ifdef _WIN32
	wchar_t *w = wide(p);
	DWORD a = GetFileAttributesW(w);
	free(w);
	return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static void make_dir(const char *p)
{
#ifdef _WIN32
	wchar_t *w = wide(p);
	CreateDirectoryW(w, NULL);
	free(w);
#else
	mkdir(p, 0755);
#endif
}

/* mkdir -p, so an .app's Contents/MacOS lands in one call. */
static void make_dirs(const char *p)
{
	char buf[MAXP];
	size_t i;
	snprintf(buf, sizeof(buf), "%s", p);
	for (i = 1; buf[i]; i++) {
		if (buf[i] == '/' || buf[i] == '\\') {
			char c = buf[i];
			buf[i] = 0;
			make_dir(buf);
			buf[i] = c;
		}
	}
	make_dir(buf);
}

static int copy_file(const char *src, const char *dst, int executable)
{
#ifdef _WIN32
	wchar_t *ws = wide(src), *wd = wide(dst);
	BOOL ok = CopyFileW(ws, wd, FALSE);
	free(ws); free(wd);
	(void)executable;
	return ok ? 0 : -1;
#else
	int in, out, rc = 0;
	char buf[65536];
	ssize_t k;
	if ((in = open(src, O_RDONLY)) < 0) return -1;
	if ((out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, executable ? 0755 : 0644)) < 0) {
		close(in);
		return -1;
	}
	while ((k = read(in, buf, sizeof(buf))) > 0)
		if (write(out, buf, (size_t)k) != k) { rc = -1; break; }
	if (k < 0) rc = -1;
	close(in);
	close(out);
	if (rc == 0 && executable) chmod(dst, 0755);
	return rc;
#endif
}

/* Are these two files byte-for-byte the same? Used before the launcher copies itself into the
 * package root: --install-shortcut runs on EVERY precompile, and copying an unchanged binary over
 * itself is not free — on Windows the existing igmt.exe has to be moved aside first (igmt.old.exe),
 * so an untouched launcher left a fresh .old.exe in the package root after every `] dev`, every
 * Pkg.update and every precompile. Same bytes, nothing to do. */
static int files_identical(const char *a, const char *b)
{
	FILE *fa, *fb;
	char ba[65536], bb[65536];
	size_t ka, kb;
	int same = 1;
	if ((fa = fopen(a, "rb")) == NULL) return 0;
	if ((fb = fopen(b, "rb")) == NULL) { fclose(fa); return 0; }
	if (fseek(fa, 0, SEEK_END) == 0 && fseek(fb, 0, SEEK_END) == 0 && ftell(fa) != ftell(fb))
		same = 0;
	rewind(fa);
	rewind(fb);
	while (same) {
		ka = fread(ba, 1, sizeof(ba), fa);
		kb = fread(bb, 1, sizeof(bb), fb);
		if (ka != kb || memcmp(ba, bb, ka) != 0) { same = 0; break; }
		if (ka == 0) break;                      /* both hit EOF together */
	}
	fclose(fa);
	fclose(fb);
	return same;
}

static const char *home_dir(void)
{
	static char h[MAXP];
	if (h[0]) return h;
#ifdef _WIN32
	{
		const char *up = getenv("USERPROFILE");
		if (up && *up) snprintf(h, sizeof(h), "%s", up);
		else snprintf(h, sizeof(h), "C:\\Users\\Default");
	}
#else
	{
		const char *up = getenv("HOME");
		snprintf(h, sizeof(h), "%s", (up && *up) ? up : "/tmp");
	}
#endif
	return h;
}

/* <home>/.gmt — the same directory iGMT already keeps its settings ini in. */
static const char *gmt_dir(void)
{
	static char d[MAXP];
	if (!d[0]) {
		joinp(d, sizeof(d), home_dir(), ".gmt");
		make_dirs(d);
	}
	return d;
}

static void self_path(char *out, size_t n)
{
#if defined(_WIN32)
	wchar_t w[MAXP];
	char *s;
	GetModuleFileNameW(NULL, w, MAXP);
	s = utf8(w);
	snprintf(out, n, "%s", s);
	free(s);
#elif defined(__APPLE__)
	uint32_t sz = (uint32_t)n;
	if (_NSGetExecutablePath(out, &sz) != 0) snprintf(out, n, "igmt");
#else
	ssize_t k = readlink("/proc/self/exe", out, n - 1);
	if (k < 0) k = 0;
	out[k] = 0;
#endif
}

#ifdef _WIN32
/* Every message this launcher shows goes through here: a box whose text can be SELECTED and
 * COPIED (a read-only multi-line EDIT, plus a Copy button that takes all of it). MessageBoxW
 * draws its text as a label nobody can select, so a user could not hand over an error message. */
#define COPYBOX_TEXT 101
#define COPYBOX_COPY 102

static LRESULT CALLBACK copybox_proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
	switch (m) {
	case WM_COMMAND:
		if (LOWORD(wp) == COPYBOX_COPY) {
			HWND e = GetDlgItem(h, COPYBOX_TEXT);
			SendMessageW(e, EM_SETSEL, 0, -1);
			SendMessageW(e, WM_COPY, 0, 0);
			return 0;
		}
		if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) { DestroyWindow(h); return 0; }
		break;
	case WM_CLOSE:
		DestroyWindow(h);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(h, m, wp, lp);
}

static void copy_box(const char *title, const char *text, int is_error)
{
	static const wchar_t *cls = L"iGMTCopyBox";
	HINSTANCE inst = GetModuleHandleW(NULL);
	WNDCLASSW wc;
	HWND h, e, bc, bo;
	HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
	RECT rc;
	MSG msg;
	int W = 680, H = 420, x, y;
	size_t i, k = 0, l = strlen(text);
	char *crlf = (char *)malloc(2 * l + 1);   /* an EDIT control breaks lines only on \r\n */
	wchar_t *wt, *wx;

	/* The splash loop ends on WM_QUIT too; one still queued would close this box the moment it opens. */
	while (PeekMessageW(&msg, NULL, WM_QUIT, WM_QUIT, PM_REMOVE)) {}
	for (i = 0; i < l; i++) {
		if (text[i] == '\n' && (i == 0 || text[i - 1] != '\r')) crlf[k++] = '\r';
		crlf[k++] = text[i];
	}
	crlf[k] = 0;
	wt = wide(title);
	wx = wide(crlf);
	free(crlf);

	memset(&wc, 0, sizeof(wc));
	wc.lpfnWndProc = copybox_proc;
	wc.hInstance = inst;
	wc.lpszClassName = cls;
	wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
	wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	wc.hIcon = LoadIconW(NULL, (LPCWSTR)(is_error ? IDI_ERROR : IDI_WARNING));
	RegisterClassW(&wc);                      /* fails harmlessly when already registered */

	x = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
	y = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;
	h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, cls, wt,
	                    WS_CAPTION | WS_SYSMENU | WS_VISIBLE, x, y, W, H, NULL, NULL, inst, NULL);
	if (!h) {                                 /* no window at all: the plain box is still better than nothing */
		MessageBoxW(NULL, wx, wt, (is_error ? MB_ICONERROR : MB_ICONEXCLAMATION) | MB_OK | MB_TOPMOST);
		free(wt); free(wx);
		return;
	}
	GetClientRect(h, &rc);
	e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wx,
	                    WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
	                    10, 10, rc.right - 20, rc.bottom - 58, h, (HMENU)(INT_PTR)COPYBOX_TEXT, inst, NULL);
	bc = CreateWindowExW(0, L"BUTTON", L"&Copy", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
	                     rc.right - 210, rc.bottom - 40, 95, 28, h, (HMENU)(INT_PTR)COPYBOX_COPY, inst, NULL);
	bo = CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
	                     rc.right - 105, rc.bottom - 40, 95, 28, h, (HMENU)(INT_PTR)IDOK, inst, NULL);
	SendMessageW(e, WM_SETFONT, (WPARAM)font, TRUE);
	SendMessageW(bc, WM_SETFONT, (WPARAM)font, TRUE);
	SendMessageW(bo, WM_SETFONT, (WPARAM)font, TRUE);
	SetForegroundWindow(h);
	SetFocus(bo);
	free(wt); free(wx);

	while (GetMessageW(&msg, NULL, 0, 0) > 0) {
		if (!IsDialogMessageW(h, &msg)) {       /* Tab / Enter / Esc, like a real dialog */
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}
}
#endif

static void message_box(const char *title, const char *text)
{
#ifdef _WIN32
	copy_box(title, text, 0);
#else
	fprintf(stderr, "%s: %s\n", title, text);
#endif
}

/* ------------------------------------------------------------------------------ the ini file */

static void ini_path(char *out, size_t n) { joinp(out, n, gmt_dir(), "igmt_launcher.ini"); }

static int ini_get(const char *key, char *out, size_t n)
{
	char path[MAXP], line[MAXP];
	FILE *f;
	size_t kl = strlen(key);
	int got = 0;
	ini_path(path, sizeof(path));
	if (!(f = fopen(path, "r"))) return 0;
	while (fgets(line, sizeof(line), f)) {
		size_t l = strlen(line);
		while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
		if (strncmp(line, key, kl) == 0 && line[kl] == '=') {
			snprintf(out, n, "%s", line + kl + 1);
			got = out[0] != 0;
		}
	}
	fclose(f);
	return got;
}

/* Only the julia: this file is shared by every iGMT on the machine (dev checkout, `] add`,
 * installer bundle), so it may only hold what they can share. The package root is NOT here --
 * each launcher finds its own from where it sits (find_root); a root= in this file made every
 * launcher run whichever iGMT last precompiled. */
static void ini_write(const char *julia)
{
	char path[MAXP];
	FILE *f;
	ini_path(path, sizeof(path));
	if (!(f = fopen(path, "w"))) return;
	fprintf(f, "# Written by `igmt --install-shortcut`. Rewritten on every precompile of\n");
	fprintf(f, "# InteractiveGMT; the launcher searches for itself if these ever go stale.\n");
	fprintf(f, "julia=%s\n", julia ? julia : "");
	fclose(f);
}

/* ------------------------------------------------------------- the installer's bundle file */

/* igmt_bundle.ini, written by the Windows installer (deps/installer/setup.jl) BESIDE this binary:
 * the bundle's own julia, its package root, and the environment its private depot and GMT need.
 * Absent on a dev or `] add` install, which then behaves exactly as before. Lines:
 *   julia=PATH   root=PATH   path=DIR (prepended to PATH)   env.NAME=VALUE
 * Set in THIS process, so the julia spawned below inherits it. */
static void set_env(const char *name, const char *val)
{
#ifdef _WIN32
	wchar_t *wn = wide(name), *wv = wide(val);
	_wputenv_s(wn, wv);                 /* the CRT copy getenv() reads (depot_root, path_julia) */
	SetEnvironmentVariableW(wn, wv);    /* the block CreateProcessW hands the child */
	free(wn); free(wv);
#else
	setenv(name, val, 1);
#endif
}

#ifdef _WIN32
/* Help > Update Julia (InteractiveGMT.update_julia!, src/selfupdate.jl) leaves the new Julia, its
 * packages already compiled, in <bundle>\julia-new, marked by julia-new\igmt_ready. It cannot replace
 * <bundle>\julia while that one runs, so it is swapped in HERE, before any julia starts:
 * julia -> julia-old (an earlier julia-old is deleted first), julia-new -> julia. A step that fails
 * (another i'GMT still running, ...) leaves everything as it was, and the next start tries again. */
static void rm_tree(const char *d)
{
	wchar_t *w = wide(d);
	size_t k = wcslen(w);
	wchar_t *z = (wchar_t *)calloc(k + 2, sizeof(wchar_t));   /* SHFileOperation: a double-NUL list */
	SHFILEOPSTRUCTW op;
	memcpy(z, w, k * sizeof(wchar_t));
	memset(&op, 0, sizeof(op));
	op.wFunc  = FO_DELETE;
	op.pFrom  = z;
	op.fFlags = FOF_NO_UI;
	SHFileOperationW(&op);
	free(z);
	free(w);
}

static void julia_swap(const char *dir)
{
	char jl[MAXP], jnew[MAXP], jold[MAXP], ready[MAXP];
	wchar_t *wjl, *wnew, *wold;
	joinp(jnew, sizeof(jnew), dir, "julia-new");
	joinp(ready, sizeof(ready), jnew, "igmt_ready");
	if (!file_exists(ready)) return;
	joinp(jl, sizeof(jl), dir, "julia");
	joinp(jold, sizeof(jold), dir, "julia-old");
	if (dir_exists(jold)) rm_tree(jold);
	wjl = wide(jl); wnew = wide(jnew); wold = wide(jold);
	if (MoveFileW(wjl, wold)) {
		if (MoveFileW(wnew, wjl)) {
			joinp(ready, sizeof(ready), jl, "igmt_ready");
			delete_file(ready);
		}
		else
			MoveFileW(wold, wjl);       /* the new one did not move: the old one goes back */
	}
	free(wjl); free(wnew); free(wold);
}

/* The bundle folder bundle_load found igmt_bundle.ini in, "" outside an installer bundle */
static char g_bundle[MAXP];
static HANDLE g_child;         /* defined with the splash below: the julia spawned */

/* julia-old exists only between a swap and the first start that brings the viewer window up. That
 * start proves the new Julia works: julia-old is deleted (and a julia-failed a rollback left). */
static void julia_old_remove(void)
{
	char d[MAXP];
	if (!g_bundle[0]) return;
	joinp(d, sizeof(d), g_bundle, "julia-old");
	if (dir_exists(d)) rm_tree(d);
	joinp(d, sizeof(d), g_bundle, "julia-failed");
	if (dir_exists(d)) rm_tree(d);
}

/* The first start after a swap failed: the new Julia goes to julia-failed and julia-old comes back,
 * so the next start runs the Julia that worked. Nothing happens without a julia-old. */
static void julia_rollback(void)
{
	char jl[MAXP], jold[MAXP], jbad[MAXP];
	wchar_t *wjl, *wold, *wbad;
	if (!g_bundle[0]) return;
	joinp(jold, sizeof(jold), g_bundle, "julia-old");
	if (!dir_exists(jold)) return;
	joinp(jl, sizeof(jl), g_bundle, "julia");
	joinp(jbad, sizeof(jbad), g_bundle, "julia-failed");
	if (g_child && WaitForSingleObject(g_child, 0) == WAIT_TIMEOUT) {   /* it holds julia\ open */
		TerminateProcess(g_child, 1);
		WaitForSingleObject(g_child, 10000);
	}
	if (dir_exists(jbad)) rm_tree(jbad);
	wjl = wide(jl); wold = wide(jold); wbad = wide(jbad);
	if (MoveFileW(wjl, wbad) && !MoveFileW(wold, wjl))
		MoveFileW(wbad, wjl);           /* julia-old did not move back: keep what there was */
	free(wjl); free(wold); free(wbad);
}
#endif

static void bundle_load(char *julia, char *root, size_t n) {
	char dir[MAXP], path[MAXP], line[MAXP * 4];
	FILE *f;
	julia[0] = root[0] = 0;
	int up;
#ifdef __APPLE__
	/* iGMT.app out of the DMG (deps/installer/mac): julia and the first-run iview_app.jl are in its
	 * Resources, everything iGMT writes goes to ~/Library/iGMT. */
	self_path(path, sizeof(path));
	snprintf(dir, sizeof(dir), "%s", path);
	parent_of(dir);
	parent_of(dir);                       /* .../iGMT.app/Contents */
	snprintf(julia, n, "%s/Resources/julia/bin/julia", dir);
	if (file_exists(julia)) {
		snprintf(root, n, "%s/Resources/setup", dir);
		set_env("IGMT_APP", path);
		snprintf(path, sizeof(path), "%s/Library/iGMT/depot:", home_dir());   /* ':' = then julia's own depots */
		set_env("JULIA_DEPOT_PATH", path);
		return;
	}
	julia[0] = 0;
#endif
	self_path(dir, sizeof(dir));
	parent_of(dir);
	/* Beside this binary, or in a folder above it: a launcher copy inside the bundle's depot
	 * (<INSTDIR>\depot\gmtvtk_runtime\deps\build, <INSTDIR>\depot\dev\InteractiveGMT) belongs to
	 * that bundle too. Outside an installer bundle no such file exists and nothing changes. */
	for (up = 0, f = NULL; up < 6 && dir[0]; up++, parent_of(dir)) {
		joinp(path, sizeof(path), dir, "igmt_bundle.ini");
		if ((f = fopen(path, "r")) != NULL) break;
	}
	if (!f) return;
#ifdef _WIN32
	snprintf(g_bundle, sizeof(g_bundle), "%s", dir);
	julia_swap(dir);
#endif
	while (fgets(line, sizeof(line), f)) {
		size_t l = strlen(line);
		char *eq, *val;
		while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
		if (!line[0] || line[0] == '#' || (eq = strchr(line, '=')) == NULL) continue;
		*eq = 0;
		val = eq + 1;
		if (strcmp(line, "julia") == 0)      snprintf(julia, n, "%s", val);
		else if (strcmp(line, "root") == 0)  snprintf(root, n, "%s", val);
		else if (strcmp(line, "path") == 0) {
			const char *old = getenv("PATH");
			size_t k = strlen(val) + (old ? strlen(old) : 0) + 2;
			char *p = (char *)malloc(k);
			snprintf(p, k, "%s%c%s", val, ENVSEP, old ? old : "");
			set_env("PATH", p);
			free(p);
		}
		else if (strncmp(line, "env.", 4) == 0 && line[4]) set_env(line + 4, val);
	}
	fclose(f);
}

/* ------------------------------------------------------------- locating the package + julia */

static int is_pkg_root(const char *d)
{
	char p[MAXP];
	joinp(p, sizeof(p), d, "iview_app.jl");
	return file_exists(p);
}

/* First entry of JULIA_DEPOT_PATH, else <home>/.julia — exactly what Julia itself resolves. */
static void depot_root(char *out, size_t n)
{
	const char *e = getenv("JULIA_DEPOT_PATH");
	if (e && *e) {
		const char *sep = strchr(e, ENVSEP);
		size_t len = sep ? (size_t)(sep - e) : strlen(e);
		if (len >= n) len = n - 1;
		memcpy(out, e, len);
		out[len] = 0;
		if (out[0]) return;
	}
	joinp(out, n, home_dir(), ".julia");
}

/* Newest-modified <depot>/packages/InteractiveGMT/<hash> that actually holds the package —
 * a `] add` install re-hashes that folder name on every update, so "newest" is the live one. */
static int newest_pkg_dir(const char *parent, char *out, size_t n)
{
	int found = 0;
#ifdef _WIN32
	char pat[MAXP];
	WIN32_FIND_DATAW fd;
	HANDLE h;
	wchar_t *wp;
	ULONGLONG best = 0;
	snprintf(pat, sizeof(pat), "%s\\*", parent);
	wp = wide(pat);
	h = FindFirstFileW(wp, &fd);
	free(wp);
	if (h == INVALID_HANDLE_VALUE) return 0;
	do {
		char *nm, cand[MAXP];
		ULONGLONG t;
		if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
		if (fd.cFileName[0] == L'.') continue;
		nm = utf8(fd.cFileName);
		joinp(cand, sizeof(cand), parent, nm);
		free(nm);
		if (!is_pkg_root(cand)) continue;
		t = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
		if (t >= best) { best = t; snprintf(out, n, "%s", cand); found = 1; }
	} while (FindNextFileW(h, &fd));
	FindClose(h);
#else
	DIR *d = opendir(parent);
	struct dirent *e;
	time_t best = 0;
	if (!d) return 0;
	while ((e = readdir(d))) {
		char cand[MAXP];
		struct stat st;
		if (e->d_name[0] == '.') continue;
		joinp(cand, sizeof(cand), parent, e->d_name);
		if (stat(cand, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
		if (!is_pkg_root(cand)) continue;
		if (st.st_mtime >= best) { best = st.st_mtime; snprintf(out, n, "%s", cand); found = 1; }
	}
	closedir(d);
#endif
	return found;
}

/* Resolution order, cheapest first. Every step is validated (is_pkg_root), so a stale hint
 * silently falls through to the live search instead of failing the launch. */
static int find_root(char *out, size_t n, const char *hint)
{
	char buf[MAXP], depot[MAXP];

	/* Never ~/.gmt/igmt_launcher.ini: that file is shared by every iGMT on the machine, so a root
	 * there belongs to whichever one wrote it last. This launcher's iGMT is the one it sits in. */
	if (hint && *hint && is_pkg_root(hint)) { snprintf(out, n, "%s", hint); return 1; }

	/* Running in place from <root>/deps/build/igmt — two levels up is the package. */
	self_path(buf, sizeof(buf));
	parent_of(buf);                       /* .../deps/build   */
	{
		char here[MAXP];
		snprintf(here, sizeof(here), "%s", buf);
		if (is_pkg_root(here)) { snprintf(out, n, "%s", here); return 1; }
	}
	parent_of(buf);                       /* .../deps         */
	parent_of(buf);                       /* .../<root>       */
	if (is_pkg_root(buf)) { snprintf(out, n, "%s", buf); return 1; }

	depot_root(depot, sizeof(depot));
	joinp(buf, sizeof(buf), depot, "dev" PATHSEPS "InteractiveGMT");
	if (is_pkg_root(buf)) { snprintf(out, n, "%s", buf); return 1; }

	joinp(buf, sizeof(buf), depot, "packages" PATHSEPS "InteractiveGMT");
	if (dir_exists(buf) && newest_pkg_dir(buf, out, n)) return 1;

	return 0;
}

static int julia_ok(const char *p) { return p && *p && file_exists(p); }

#ifdef _WIN32
/* "1.10.4" -> 1010004 so 1.10 outranks 1.9 (a string compare gets that backwards). */
static long version_key(const char *v)
{
	long a = 0, b = 0, c = 0;
	sscanf(v, "%ld.%ld.%ld", &a, &b, &c);
	return a * 1000000 + b * 1000 + c;
}

/* Scan the usual install roots. A julia that ALREADY has InteractiveGMT precompiled in this
 * depot beats a newer one that does not: picking the newest blindly can hand the launcher a
 * julia that must precompile the whole dependency tree before the window appears. */
static int scan_julia_roots(char *out, size_t n)
{
	const char *roots[4];
	char lap[MAXP], depot[MAXP];
	int i, found = 0, best_warm = -1;
	long best_ver = -1;
	const char *la = getenv("LOCALAPPDATA");

	snprintf(lap, sizeof(lap), "%s\\Programs", la ? la : "");
	depot_root(depot, sizeof(depot));
	roots[0] = "C:\\programs";
	roots[1] = "C:\\";
	roots[2] = la ? lap : NULL;
	roots[3] = NULL;

	for (i = 0; i < 3; i++) {
		char pat[MAXP];
		WIN32_FIND_DATAW fd;
		HANDLE h;
		wchar_t *wp;
		if (!roots[i]) continue;
		snprintf(pat, sizeof(pat), "%s\\julia-*", roots[i]);
		wp = wide(pat);
		h = FindFirstFileW(wp, &fd);
		free(wp);
		if (h == INVALID_HANDLE_VALUE) continue;
		do {
			char *nm, cand[MAXP], warmdir[MAXP];
			long ver;
			int warm;
			long maj = 0, min = 0;
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
			nm = utf8(fd.cFileName);
			snprintf(cand, sizeof(cand), "%s\\%s\\bin\\julia.exe", roots[i], nm);
			if (!file_exists(cand)) { free(nm); continue; }
			ver = version_key(nm + 6);
			sscanf(nm + 6, "%ld.%ld", &maj, &min);
			free(nm);
			snprintf(warmdir, sizeof(warmdir), "%s\\compiled\\v%ld.%ld\\InteractiveGMT", depot, maj, min);
			warm = dir_exists(warmdir) ? 1 : 0;
			if (warm > best_warm || (warm == best_warm && ver > best_ver)) {
				best_warm = warm;
				best_ver = ver;
				snprintf(out, n, "%s", cand);
				found = 1;
			}
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	return found;
}
#endif

/* Whatever a terminal `julia` would run: the first julia on PATH. */
static int path_julia(char *out, size_t n)
{
	const char *p = getenv("PATH");
	if (!p) return 0;
	while (*p) {
		const char *sep = strchr(p, ENVSEP);
		size_t len = sep ? (size_t)(sep - p) : strlen(p);
		if (len && len < MAXP - 32) {
			char dir[MAXP], cand[MAXP];
			memcpy(dir, p, len);
			dir[len] = 0;
			joinp(cand, sizeof(cand), dir, "julia" EXESUF);
			if (file_exists(cand)) { snprintf(out, n, "%s", cand); return 1; }
		}
		if (!sep) break;
		p = sep + 1;
	}
	return 0;
}

/* The julia on PATH comes BEFORE the one the ini saved: the ini records whichever julia last
 * precompiled the package, so a test precompile on another version (or the user changing version)
 * silently re-pointed every launch at it. The ini is only the fallback for a PATH with no julia. */
/* Where find_julia took its answer from, for the startup-failure box: a julia that cannot load
 * InteractiveGMT must be named WITH the reason it was picked, or the user cannot tell what to fix. */
static const char *g_julia_from = "";

static int find_julia(char *out, size_t n, const char *hint)
{
	char buf[MAXP];
	const char *env;

	if (julia_ok(hint)) { g_julia_from = "given with --julia="; snprintf(out, n, "%s", hint); return 1; }
	if (path_julia(out, n)) { g_julia_from = "the first julia on PATH"; return 1; }
	g_julia_from = "saved in ~/.gmt/igmt_launcher.ini (no julia on PATH)";
	if (ini_get("julia", buf, sizeof(buf)) && julia_ok(buf)) { snprintf(out, n, "%s", buf); return 1; }

	g_julia_from = "from $JULIA_EXE (no julia on PATH)";
	env = getenv("JULIA_EXE");
	if (julia_ok(env)) { snprintf(out, n, "%s", env); return 1; }

	g_julia_from = "found by searching the usual install folders (no julia on PATH)";
	/* juliaup's shim. */
#ifdef _WIN32
	{
		char depot[MAXP];
		depot_root(depot, sizeof(depot));
		joinp(buf, sizeof(buf), depot, "juliaup" PATHSEPS "bin" PATHSEPS "julia.exe");
		if (file_exists(buf)) { snprintf(out, n, "%s", buf); return 1; }
	}
	if (scan_julia_roots(out, n)) return 1;
#else
	{
		static const char *cands[] = {
			"/.juliaup/bin/julia", "/.local/bin/julia", NULL
		};
		static const char *abs_cands[] = {
			"/usr/local/bin/julia", "/opt/homebrew/bin/julia", "/usr/bin/julia",
			"/opt/julia/bin/julia", NULL
		};
		int i;
		for (i = 0; cands[i]; i++) {
			snprintf(buf, sizeof(buf), "%s%s", home_dir(), cands[i]);
			if (file_exists(buf)) { snprintf(out, n, "%s", buf); return 1; }
		}
		for (i = 0; abs_cands[i]; i++)
			if (file_exists(abs_cands[i])) { snprintf(out, n, "%s", abs_cands[i]); return 1; }
	}
#endif
	return 0;
}

/* ----------------------------------------------------------------------------------- splash
 *
 * THE SAME SPLASH ON ALL THREE SYSTEMS: the same picture, the same size relative to the screen,
 * the same caption, closing on the same event. Only the drawing API differs — Win32/GDI,
 * X11, Cocoa — because there is no portable one and linking Qt here is impossible (this runs
 * before Julia, before gmtvtk.dll, before Qt is on any search path).
 *
 * Shown AFTER julia is already spawned, so the click gets instant feedback while Julia + package
 * load — the variable, unpredictable part — happens in the background. It closes on the real
 * event, not a timer: iview_app.jl writes a ready-flag once the viewer window is up and the
 * splash polls for it, with a long timeout as the only backstop.
 *
 * Image source differs by platform for one reason: Cocoa (NSImage) and Win32 (OleLoadPicture)
 * decode JPEG themselves, X11 decodes nothing at all. Rather than drag libjpeg/libpng into a
 * launcher that must work on a machine where nothing else does, the same picture also ships as
 * an uncompressed .bmp, which is ~40 lines of parsing and no dependency.
 */

/* Must match iview_app.jl's joinpath(tempdir(), "igmt_ready.flag") — Julia's tempdir() is
 * %TEMP% on Windows and $TMPDIR (per-user, /var/folders/... on macOS) else /tmp on Unix. */
static void temp_file_path(const char *leaf, char *out, size_t n) {
#ifdef _WIN32
	const char *t = getenv("TEMP");
	joinp(out, n, (t && *t) ? t : ".", leaf);
#else
	const char *t = getenv("TMPDIR");
	char dir[MAXP];
	size_t l;
	snprintf(dir, sizeof(dir), "%s", (t && *t) ? t : "/tmp");
	l = strlen(dir);
	while (l > 1 && dir[l - 1] == '/') dir[--l] = 0;
	joinp(out, n, dir, leaf);
#endif
}

/* Three files share that directory and all three are one handshake: the ready flag (the viewer
 * window is up), the status line (what the wait is FOR) and the failure flag. */
static void ready_flag_path(char *out, size_t n) { temp_file_path("igmt_ready.flag", out, n); }

static char g_flag[MAXP];      /* written by the viewer the moment its window is visible */
static char g_status[MAXP];    /* one line of caption, rewritten by iview_app.jl as it goes */
static char g_fail[MAXP];      /* startup died: LOG: <path> plus this run's error text */
static int  g_failed;          /* set by whichever splash loop saw it, read back in run() */
#ifdef _WIN32
static HANDLE g_child;         /* the julia we spawned - kept so its death is a signal */
static char   g_julia_log[MAXP];   /* julia's stdout+stderr (spawn_julia): where a crash trace lands */
#endif

/* THE CAPTION IS NOT FIXED. Precompiling GMT.jl and precompiling InteractiveGMT are minutes-long
 * waits behind a HIDDEN console: with a fixed caption the user stares at an animated bar with no
 * way to tell a compile from a hang. iview_app.jl names the phase (with a clock) in this file and
 * the splash shows whatever is in it; missing or empty gives the generic caption every run had
 * before. ASCII ONLY, by agreement with the writer: the X11 path draws it through a core font,
 * which is Latin-1, and this file has a history with non-ASCII literals recorded below. */
static int status_read(char *out, size_t n) {
	FILE *f = fopen(g_status, "r");
	size_t l;
	out[0] = 0;
	if (!f) return 0;
	if (!fgets(out, (int)n, f)) { fclose(f); return 0; }
	fclose(f);
	l = strlen(out);
	while (l && (out[l - 1] == '\n' || out[l - 1] == '\r')) out[--l] = 0;
	return out[0] != 0;
}

/* Startup died - close the splash AT ONCE and let run() put the error on screen. Two signals,
 * because they catch different failures: the flag file is written by iview_app.jl's own catch (a
 * Julia-level error, the common case), and on Windows - where the child handle survives the
 * spawn - a julia that exited without ever signalling its window, which covers every failure too
 * early or too hard for that catch to run (no package, broken depot, a crash in the DLL). */
static int launch_failed(void) {
	if (file_exists(g_fail)) return 1;
#ifdef _WIN32
	if (g_child && WaitForSingleObject(g_child, 0) == WAIT_OBJECT_0 && !file_exists(g_flag))
		return 1;
#endif
	return 0;
}

/* The picture, wherever this copy of the package keeps it: beside iview_app.jl in an installed
 * tree, under deps/assets in a git checkout. */
static int splash_image_path(const char *root, const char *leaf, char *out, size_t n) {
	joinp(out, n, root, leaf);
	if (file_exists(out)) return 1;
	snprintf(out, n, "%s%cdeps%cassets%c%s", root, PATHSEP, PATHSEP, PATHSEP, leaf);
	return file_exists(out);
}

/* Same geometry rule everywhere: 30% of screen width, 520 px floor, 0.68 aspect, centered. */
static void splash_geometry(int screen_w, int screen_h, int *x, int *y, int *w, int *h) {
	*w = (int)(screen_w * 0.30);
	if (*w < 520) *w = 520;
	*h = (int)(*w * 0.68);
	*x = (screen_w - *w) / 2;
	*y = (screen_h - *h) / 2;
}

/* LAYOUT, ported element for element from iview_splash.hta so the splash keeps the look it has
 * always had. Three things over the nebula background:
 *   - the iGMT icon, 120 px, in the UPPER-LEFT corner (the .hta's `img { position:absolute;
 *     top:0; left:0; width:120px }`) — it is the app's identity and is never dropped;
 *   - the caption, centred, with a dark halo because the nebula's middle is bright;
 *   - an indeterminate progress bar: a dark track with a lighter chunk sweeping across it.
 * Same three elements, same proportions, on Windows, Linux and macOS. */
#define SPLASH_ICON_PX  75        /* the .hta asked for 120, which reads far too heavy at this size */
#define SPLASH_CYCLE_MS 1100      /* one sweep of the chunk — the .hta's `slide 1.1s linear` */

/* Track geometry in window coordinates, y measured from the TOP on every platform (Cocoa's
 * bottom-left origin is flipped once, at the call site). #bar was 60% of the width, #chunk 18%. */
static void splash_bar_rect(int w, int h, int *bx, int *by, int *bw, int *bh, int *cw) {
	*bw = (int)(w * 0.60);
	*bh = (int)(h * 0.030);
	if (*bh < 5) *bh = 5;
	*bx = (w - *bw) / 2;
	*by = h - h / 5;
	*cw = (int)(w * 0.18);
}

/* Close button, LOWER-RIGHT corner. The splash normally leaves on its own the instant the viewer
 * window appears, so this is the manual way out for the case where that never happens — a Julia
 * that dies before any window, a load that hangs. Without it the only exits are the 3-minute
 * safety timeout and the task manager. Same box, same corner, on all three systems; y measured
 * from the TOP everywhere, like splash_bar_rect. */
static void splash_close_rect(int w, int h, int *cx, int *cy, int *cw, int *ch) {
	int m = h / 22;                       /* margin off both edges */
	*cw = w / 7;   if (*cw < 74) *cw = 74;
	*ch = h / 11;  if (*ch < 26) *ch = 26;
	*cx = w - *cw - m;
	*cy = h - *ch - m;
}

static int splash_pt_in_close(int w, int h, int px, int py) {
	int cx, cy, cw, ch;
	splash_close_rect(w, h, &cx, &cy, &cw, &ch);
	return px >= cx && px < cx + cw && py >= cy && py < cy + ch;
}

/* Left edge of the chunk at time t: from fully off the track's left to fully off its right,
 * which is what the .hta's `from left:-18vw to left:78vw` describes. */
static int splash_chunk_x(int bx, int bw, int cw, unsigned long ms) {
	double t = (double)(ms % SPLASH_CYCLE_MS) / (double)SPLASH_CYCLE_MS;
	return bx - cw + (int)((bw + cw) * t);
}

static unsigned long now_ms(void) {
#ifdef _WIN32
	return (unsigned long)GetTickCount();
#else
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (unsigned long)ts.tv_sec * 1000UL + (unsigned long)(ts.tv_nsec / 1000000L);
#endif
}

#ifdef _WIN32
static IPicture *g_pic;
static HICON g_icon;
static HBITMAP g_iconBmp;      /* the icon, area-averaged down to g_iconPx, premultiplied */
static int g_iconPx = SPLASH_ICON_PX;   /* SPLASH_ICON_PX at 96 dpi, scaled to the real dpi */

/* The splash runs PER-MONITOR DPI AWARE. A DPI-unaware window on a 125%/150% display is drawn at
 * 96 dpi and then BITMAP-STRETCHED by Windows -- every glyph resampled, which is why the caption
 * looked soft next to macOS, where Cocoa draws at the panel's native resolution. Set on THIS
 * THREAD only (Win10 1607+), around the splash's own window, so no other window the launcher
 * opens changes behaviour. Loaded by name so an older Windows simply keeps the old path.
 * Returns the previous context to restore, or NULL when nothing was changed. */
typedef HANDLE(WINAPI *SetThreadDpiCtxFn)(HANDLE);
static HANDLE splash_dpi_aware(HANDLE ctx) {
	HMODULE u = GetModuleHandleW(L"user32.dll");
	SetThreadDpiCtxFn fn = u ? (SetThreadDpiCtxFn)GetProcAddress(u, "SetThreadDpiAwarenessContext") : NULL;
	return fn ? fn(ctx) : NULL;
}

/* Shrink an icon to `dst` px square with a BOX FILTER (every source pixel in the block contributes),
 * and hand back a 32-bit premultiplied DIB ready for AlphaBlend. GDI's own scaling of an icon is a
 * nearest-neighbour stretch of one .ico frame, which at these sizes is plainly ugly; averaging the
 * 256 px frame down is what makes the corner icon look like the artwork instead of like a resized
 * thumbnail.
 *
 * Colour is averaged WEIGHTED BY ALPHA and alpha averaged on its own, so the transparent
 * surroundings (whose RGB is arbitrary) cannot bleed a dark halo into the edge pixels. Returns NULL
 * on any failure, which simply leaves the caller with no bitmap and the old DrawIconEx path. */
static HBITMAP icon_scaled_bitmap(HICON ic, int src, int dst) {
	ICONINFO ii;
	BITMAPINFO bi;
	HDC dc;
	unsigned char *sp = NULL, *dp = NULL;
	HBITMAP out = NULL;
	int x, y;

	if (!ic || src <= 0 || dst <= 0 || dst > src)
		return NULL;
	if (!GetIconInfo(ic, &ii))
		return NULL;
	dc = CreateCompatibleDC(NULL);
	if (!dc) { DeleteObject(ii.hbmColor); DeleteObject(ii.hbmMask); return NULL; }

	ZeroMemory(&bi, sizeof(bi));
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = src;
	bi.bmiHeader.biHeight = -src;                 /* top-down, so row 0 is the top */
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	sp = (unsigned char *)malloc((size_t)src * src * 4);
	if (sp && ii.hbmColor && GetDIBits(dc, ii.hbmColor, 0, src, sp, &bi, DIB_RGB_COLORS)) {
		/* An old-style icon has no alpha channel: every byte is 0 and the image would vanish. The
		 * AND mask is what carries transparency there, so fill alpha from it. */
		int opaque = 0;
		for (y = 0; y < src * src && !opaque; ++y)
			if (sp[y * 4 + 3]) opaque = 1;
		if (!opaque && ii.hbmMask) {
			unsigned char *mk = (unsigned char *)malloc((size_t)src * src * 4);
			if (mk && GetDIBits(dc, ii.hbmMask, 0, src, mk, &bi, DIB_RGB_COLORS))
				for (y = 0; y < src * src; ++y)
					sp[y * 4 + 3] = mk[y * 4] ? 0 : 255;     /* mask set = transparent */
			free(mk);
		}

		bi.bmiHeader.biWidth = dst;
		bi.bmiHeader.biHeight = -dst;
		out = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&dp, NULL, 0);
		if (out && dp) {
			for (y = 0; y < dst; ++y) {
				int y0 = y * src / dst, y1 = (y + 1) * src / dst;
				if (y1 <= y0) y1 = y0 + 1;
				for (x = 0; x < dst; ++x) {
					int x0 = x * src / dst, x1 = (x + 1) * src / dst, ix, iy;
					unsigned long b = 0, g = 0, r = 0, a = 0, n = 0;
					if (x1 <= x0) x1 = x0 + 1;
					for (iy = y0; iy < y1; ++iy) {
						const unsigned char *row = sp + (size_t)iy * src * 4;
						for (ix = x0; ix < x1; ++ix) {
							unsigned al = row[ix * 4 + 3];
							b += row[ix * 4 + 0] * al;      /* colour weighted by alpha... */
							g += row[ix * 4 + 1] * al;
							r += row[ix * 4 + 2] * al;
							a += al;                        /* ...alpha averaged on its own */
							++n;
						}
					}
					dp[(y * dst + x) * 4 + 3] = (unsigned char)(a / n);
					/* b,g,r are already sum(colour*alpha); dividing by n gives the PREMULTIPLIED
					 * value AlphaBlend wants, with no second multiply and no rounding drift. */
					dp[(y * dst + x) * 4 + 0] = (unsigned char)(b / 255 / n);
					dp[(y * dst + x) * 4 + 1] = (unsigned char)(g / 255 / n);
					dp[(y * dst + x) * 4 + 2] = (unsigned char)(r / 255 / n);
				}
			}
		}
	}
	free(sp);
	DeleteDC(dc);
	if (ii.hbmColor) DeleteObject(ii.hbmColor);
	if (ii.hbmMask)  DeleteObject(ii.hbmMask);
	return out;
}


/* GDI+ text, through its flat C API loaded by name (gdiplus.h is C++ only; gdiplus.dll ships with
 * every Windows). GDI's own greyscale antialiasing snaps every stem to the pixel grid and drops
 * colour quality on a picture; GDI+'s TextRenderingHintAntiAlias draws UNHINTED, area-coverage
 * glyphs -- the same kind of rendering CoreText gives the macOS splash. Any failure leaves
 * g_gp.ok at 0 and the paint code falls back to its GDI path. */
typedef struct { float X, Y, Width, Height; } GpRectF;
typedef struct { unsigned int ver; void *cb; BOOL noThread; BOOL noCodecs; } GpStartIn;
static struct {
	int ok;
	ULONG_PTR token;
	int (WINAPI *startup)(ULONG_PTR *, const GpStartIn *, void *);
	void (WINAPI *shutdown)(ULONG_PTR);
	int (WINAPI *fromHDC)(HDC, void **);
	int (WINAPI *delGraphics)(void *);
	int (WINAPI *setTextHint)(void *, int);
	int (WINAPI *famFromName)(const WCHAR *, void *, void **);
	int (WINAPI *delFam)(void *);
	int (WINAPI *mkFont)(void *, float, int, int, void **);
	int (WINAPI *delFont)(void *);
	int (WINAPI *mkFill)(unsigned int, void **);
	int (WINAPI *setFill)(void *, unsigned int);
	int (WINAPI *delBrush)(void *);
	int (WINAPI *mkFmt)(int, LANGID, void **);
	int (WINAPI *fmtAlign)(void *, int);
	int (WINAPI *fmtLineAlign)(void *, int);
	int (WINAPI *delFmt)(void *);
	int (WINAPI *drawStr)(void *, const WCHAR *, int, void *, const GpRectF *, void *, void *);
	int (WINAPI *measure)(void *, const WCHAR *, int, void *, const GpRectF *, void *, GpRectF *, int *, int *);
} g_gp;

static void splash_gdip_start(void) {
	HMODULE m = LoadLibraryW(L"gdiplus.dll");
	GpStartIn in = { 1, NULL, FALSE, FALSE };
	if (!m) return;
#define GPF(f, n) *(FARPROC *)&g_gp.f = GetProcAddress(m, n); if (!g_gp.f) return;
	GPF(startup, "GdiplusStartup")                 GPF(shutdown, "GdiplusShutdown")
	GPF(fromHDC, "GdipCreateFromHDC")              GPF(delGraphics, "GdipDeleteGraphics")
	GPF(setTextHint, "GdipSetTextRenderingHint")   GPF(famFromName, "GdipCreateFontFamilyFromName")
	GPF(delFam, "GdipDeleteFontFamily")            GPF(mkFont, "GdipCreateFont")
	GPF(delFont, "GdipDeleteFont")                 GPF(mkFill, "GdipCreateSolidFill")
	GPF(setFill, "GdipSetSolidFillColor")          GPF(delBrush, "GdipDeleteBrush")
	GPF(mkFmt, "GdipCreateStringFormat")           GPF(fmtAlign, "GdipSetStringFormatAlign")
	GPF(fmtLineAlign, "GdipSetStringFormatLineAlign") GPF(delFmt, "GdipDeleteStringFormat")
	GPF(drawStr, "GdipDrawString")                 GPF(measure, "GdipMeasureString")
#undef GPF
	if (g_gp.startup(&g_gp.token, &in, NULL) == 0) g_gp.ok = 1;
}

static void splash_gdip_stop(void) {
	if (g_gp.ok) g_gp.shutdown(g_gp.token);
	g_gp.ok = 0;
}

/* Centred text in `r`, `px` pixels tall, colour 0xRRGGBB. `shadow` adds the dark halo the macOS
 * splash gets from NSShadow (blur 3, offset 1,2 down): the black glyphs stamped at every integer
 * offset inside a radius-3 disk at low alpha, which builds a soft Gaussian-like falloff instead of
 * the hard 1-px duplicate that made every glyph look doubled. Returns 0 if GDI+ cannot draw it. */
static int splash_text(HDC dc, const wchar_t *txt, const RECT *r, int px, unsigned int rgb, int shadow) {
	void *g = NULL, *fam = NULL, *font = NULL, *br = NULL, *fmt = NULL;
	GpRectF rf;
	int ok = 0, style = 0;
	if (!g_gp.ok || g_gp.fromHDC(dc, &g) != 0) return 0;
	/* "Segoe UI Semibold" is its own family on Win 8+; plain Segoe UI Bold where it is missing. */
	if (g_gp.famFromName(L"Segoe UI Semibold", NULL, &fam) != 0) {
		fam = NULL;
		style = 1;   /* Bold */
		if (g_gp.famFromName(L"Segoe UI", NULL, &fam) != 0) fam = NULL;
	}
	if (fam) g_gp.mkFont(fam, (float)px, style, 2 /* UnitPixel */, &font);
	if (font && g_gp.mkFill(0xFF000000u, &br) == 0 && g_gp.mkFmt(0, LANG_NEUTRAL, &fmt) == 0) {
		float avail = 0.92f * (float)(r->right - r->left);
		g_gp.setTextHint(g, 4 /* TextRenderingHintAntiAlias */);
		g_gp.fmtAlign(fmt, 1 /* Center */);
		g_gp.fmtLineAlign(fmt, 1);
		/* A long phase line must not run off the window and must not shrink either: it WRAPS
		 * (GDI+'s default) inside a box 92% of the window wide. */
		{
			int inset = (int)(((float)(r->right - r->left) - avail) / 2.f);
			static RECT nr;
			nr = *r;
			nr.left += inset;
			nr.right -= inset;
			r = &nr;
		}
		if (shadow) {
			int dx, dy;
			g_gp.setFill(br, 0x16000000u);
			for (dy = -3; dy <= 3; dy++)
				for (dx = -3; dx <= 3; dx++) {
					if (dx * dx + dy * dy > 9) continue;
					rf.X = (float)(r->left + 1 + dx);  rf.Y = (float)(r->top + 2 + dy);
					rf.Width = (float)(r->right - r->left);  rf.Height = (float)(r->bottom - r->top);
					g_gp.drawStr(g, txt, -1, font, &rf, fmt, br);
				}
		}
		g_gp.setFill(br, 0xFF000000u | (rgb & 0xFFFFFFu));
		rf.X = (float)r->left;  rf.Y = (float)r->top;
		rf.Width = (float)(r->right - r->left);  rf.Height = (float)(r->bottom - r->top);
		ok = g_gp.drawStr(g, txt, -1, font, &rf, fmt, br) == 0;
	}
	if (fmt)  g_gp.delFmt(fmt);
	if (br)   g_gp.delBrush(br);
	if (font) g_gp.delFont(font);
	if (fam)  g_gp.delFam(fam);
	g_gp.delGraphics(g);
	return ok;
}

/* Every frame is composed OFF SCREEN (g_buf) and copied to the window in one BitBlt. Drawn straight
 * on the window, a caption repaint showed the bare picture for an instant before its new text landed
 * on it -- the blink at each phase change. The picture itself is scaled ONCE (g_bg): re-rendering
 * the JPEG for every 40 ms frame of the bar was the heaviest thing a frame did. */
static HBITMAP g_bg, g_buf;
static int g_bgW, g_bgH;

static void splash_free_buffers(void) {
	if (g_bg)  DeleteObject(g_bg);
	if (g_buf) DeleteObject(g_buf);
	g_bg = g_buf = NULL;
	g_bgW = g_bgH = 0;
}

static void splash_make_buffers(HDC wdc, const RECT *rc) {
	HDC bdc;
	HGDIOBJ ob;
	if (g_bg && g_bgW == rc->right && g_bgH == rc->bottom) return;
	splash_free_buffers();
	g_bg  = CreateCompatibleBitmap(wdc, rc->right, rc->bottom);
	g_buf = CreateCompatibleBitmap(wdc, rc->right, rc->bottom);
	g_bgW = rc->right;
	g_bgH = rc->bottom;
	bdc = CreateCompatibleDC(wdc);
	ob = SelectObject(bdc, g_bg);
	if (g_pic) {
		OLE_XSIZE_HIMETRIC iw = 0;
		OLE_YSIZE_HIMETRIC ih = 0;
		g_pic->lpVtbl->get_Width(g_pic, &iw);
		g_pic->lpVtbl->get_Height(g_pic, &ih);
		if (iw > 0 && ih > 0) {
			/* background-size: cover — crop the source to the window's aspect, then stretch. */
			double wa = (double)(rc->right) / (double)(rc->bottom);
			double ia = (double)iw / (double)ih;
			long sx = 0, sy = 0, sw = iw, sh = ih;
			if (ia > wa) { sw = (long)(ih * wa); sx = (iw - sw) / 2; }
			else         { sh = (long)(iw / wa); sy = (ih - sh) / 2; }
			g_pic->lpVtbl->Render(g_pic, bdc, 0, 0, rc->right, rc->bottom,
			                      sx, ih - sy, sw, -sh, NULL);
		}
	}
	else {
		HBRUSH b = CreateSolidBrush(RGB(10, 13, 24));
		FillRect(bdc, rc, b);
		DeleteObject(b);
	}
	SelectObject(bdc, ob);
	DeleteDC(bdc);
}

static void splash_paint(HWND hw) {
	PAINTSTRUCT ps;
	HDC wdc = BeginPaint(hw, &ps);
	HDC dc, bgdc;
	HGDIOBJ obuf, obg;
	RECT rc;
	GetClientRect(hw, &rc);
	splash_make_buffers(wdc, &rc);
	dc   = CreateCompatibleDC(wdc);
	obuf = SelectObject(dc, g_buf);
	bgdc = CreateCompatibleDC(wdc);
	obg  = SelectObject(bgdc, g_bg);
	BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left,
	       ps.rcPaint.bottom - ps.rcPaint.top, bgdc, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
	SelectObject(bgdc, obg);
	DeleteDC(bgdc);
	/* The icon, upper-left corner — the .hta's `img { top:0; left:0; width:120px }`. The
	 * area-averaged bitmap when we managed to build one (see icon_scaled_bitmap), else GDI's own
	 * stretch of the icon, which is what this always used to do. */
	if (g_iconBmp) {
		HDC mdc = CreateCompatibleDC(dc);
		if (mdc) {
			BLENDFUNCTION bf;
			HGDIOBJ ob = SelectObject(mdc, g_iconBmp);
			bf.BlendOp = AC_SRC_OVER;  bf.BlendFlags = 0;
			bf.SourceConstantAlpha = 255;  bf.AlphaFormat = AC_SRC_ALPHA;
			AlphaBlend(dc, 0, 0, g_iconPx, g_iconPx, mdc, 0, 0, g_iconPx, g_iconPx, bf);
			SelectObject(mdc, ob);
			DeleteDC(mdc);
		}
	}
	else if (g_icon) {
		DrawIconEx(dc, 0, 0, g_icon, g_iconPx, g_iconPx, 0, NULL, DI_NORMAL);
	}

	/* The bar's 25 Hz repaint touches only the bar's own rows: skip the caption there, its
	 * 30-pass GDI+ shadow made every frame late by a different amount -- the jerky bar. */
	if (ps.rcPaint.top < rc.bottom / 2 + rc.bottom / 8 + 2 && ps.rcPaint.bottom > rc.bottom / 2 - rc.bottom / 8 - 2)
	{
		/* \x2026 is the ellipsis, written as a code point on purpose: MSVC reads this file with
		 * the system codepage unless told otherwise, so a literal UTF-8 "…" in a wide string
		 * came out as mojibake ("startingâ€¦"). Escapes cannot be misread. */
		const wchar_t *cap = L"Starting i'GMT\x2026";
		wchar_t capbuf[512];
		char st[512];
		if (status_read(st, sizeof(st))) {   /* the phase line, when iview_app.jl wrote one */
			MultiByteToWideChar(CP_UTF8, 0, st, -1, capbuf, 512);
			cap = capbuf;
		}
		/* ONE size for every caption, sized for the longest phase line: picking it from the text's
		 * length made the font jump at every phase change. */
		/* ANTIALIASED_QUALITY, not CLEARTYPE_QUALITY: ClearType needs an opaque background to
		 * blend its subpixels against, and GDI silently drops to ALIASED glyphs when it is asked
		 * to draw with a TRANSPARENT background over an image — which is what made the caption
		 * look low-resolution. Greyscale antialiasing has no such requirement. */
		HFONT f, old;
		RECT tr = rc, sh2 = rc;
		if (splash_text(dc, cap, &rc, rc.bottom / 13, 0xF0F3FAu, 1))
			goto caption_done;
		f = CreateFontW(-(rc.bottom / 13), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
		                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
		                DEFAULT_PITCH, L"Segoe UI");
		old = (HFONT)SelectObject(dc, f);
		SetBkMode(dc, TRANSPARENT);
		/* One soft drop shadow, not a ring of eight: the ring thickened every glyph and read as
		 * a blur. This is only there so the caption survives the nebula's bright middle. */
		OffsetRect(&sh2, 1, 2);
		SetTextColor(dc, RGB(0, 0, 0));
		DrawTextW(dc, cap, -1, &sh2, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		SetTextColor(dc, RGB(240, 243, 250));
		DrawTextW(dc, cap, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		SelectObject(dc, old);
		DeleteObject(f);
caption_done:;
	}

	{	/* Indeterminate progress bar — dark track, lighter chunk sweeping across it. */
		int bx, by, bw, bh, cw, cx;
		RECT r;
		HBRUSH track = CreateSolidBrush(RGB(51, 51, 51));
		HBRUSH chunk = CreateSolidBrush(RGB(91, 155, 213));
		splash_bar_rect(rc.right, rc.bottom, &bx, &by, &bw, &bh, &cw);
		cx = splash_chunk_x(bx, bw, cw, now_ms());
		SetRect(&r, bx, by, bx + bw, by + bh);
		FillRect(dc, &r, track);
		IntersectClipRect(dc, bx, by, bx + bw, by + bh);   /* the chunk is clipped by the track */
		SetRect(&r, cx, by, cx + cw, by + bh);
		FillRect(dc, &r, chunk);
		SelectClipRgn(dc, NULL);
		DeleteObject(track);
		DeleteObject(chunk);
	}

	{	/* Close button, lower-right — see splash_close_rect. Skipped, like the caption, when the
		 * repaint is only the bar's rows. */
		RECT cr, tmp;
		int a, b2, c, d;
		splash_close_rect(rc.right, rc.bottom, &a, &b2, &c, &d);
		SetRect(&cr, a, b2, a + c, b2 + d);
		if (!IntersectRect(&tmp, &cr, &ps.rcPaint)) goto close_done;
	}
	{
		int cx, cy, cbw, cbh;
		RECT r;
		HBRUSH bg = CreateSolidBrush(RGB(24, 28, 40));
		HBRUSH fr = CreateSolidBrush(RGB(150, 156, 170));
		HFONT f, old;
		splash_close_rect(rc.right, rc.bottom, &cx, &cy, &cbw, &cbh);
		SetRect(&r, cx, cy, cx + cbw, cy + cbh);
		FillRect(dc, &r, bg);
		FrameRect(dc, &r, fr);
		if (splash_text(dc, L"Close", &r, cbh * 55 / 100, 0xEBEEF5u, 0)) {
			DeleteObject(bg);
			DeleteObject(fr);
			goto close_done;
		}
		f = CreateFontW(-(cbh * 55 / 100), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
		                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
		                DEFAULT_PITCH, L"Segoe UI");
		old = (HFONT)SelectObject(dc, f);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, RGB(235, 238, 245));
		DrawTextW(dc, L"Close", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		SelectObject(dc, old);
		DeleteObject(f);
		DeleteObject(bg);
		DeleteObject(fr);
close_done:;
	}

	{	/* The .hta's 1px #444 frame. */
		HBRUSH b = CreateSolidBrush(RGB(68, 68, 68));
		FrameRect(dc, &rc, b);
		DeleteObject(b);
	}
	/* The finished frame, in one copy: the window never shows a half-drawn state. */
	BitBlt(wdc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left,
	       ps.rcPaint.bottom - ps.rcPaint.top, dc, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
	SelectObject(dc, obuf);
	DeleteDC(dc);
	EndPaint(hw, &ps);
}

static LRESULT CALLBACK splash_proc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
	switch (msg) {
	case WM_PAINT:
		splash_paint(hw);
		return 0;
	case WM_ERASEBKGND:
		return 1;               /* splash_paint covers every pixel: never erase first */
	case WM_TIMER:
		/* iview_app.jl writes the flag once its window is up — the same handshake
		 * iview_splash.hta used, so the splash closes on the real event, not a fixed timer.
		 * wp == 2 is the safety timeout: never leave a splash on screen forever. */
		if (wp == 2 || file_exists(g_flag)) {
			DestroyWindow(hw);
			return 0;
		}
		if (launch_failed()) {      /* startup died: leave now, run() shows the error */
			g_failed = 1;
			DestroyWindow(hw);
			return 0;
		}
		{	/* The phase text changed: repaint the caption band only - invalidating the whole
			 * window would flicker the picture at 25 Hz. */
			static char last[512];
			char now[512];
			status_read(now, sizeof(now));
			if (strcmp(now, last) != 0) {
				RECT rc, r;
				snprintf(last, sizeof(last), "%s", now);
				GetClientRect(hw, &rc);
				SetRect(&r, 0, rc.bottom / 2 - rc.bottom / 8, rc.right, rc.bottom / 2 + rc.bottom / 8);
				InvalidateRect(hw, &r, FALSE);
			}
		}
		{	/* Animate the progress chunk: only the track needs repainting. */
			RECT rc, r;
			int bx, by, bw, bh, cw;
			GetClientRect(hw, &rc);
			splash_bar_rect(rc.right, rc.bottom, &bx, &by, &bw, &bh, &cw);
			SetRect(&r, bx, by, bx + bw, by + bh);
			InvalidateRect(hw, &r, FALSE);
		}
		return 0;
	case WM_LBUTTONUP:
		{	/* The Close button: the manual way out when the viewer never comes up. */
			RECT rc;
			GetClientRect(hw, &rc);
			if (splash_pt_in_close(rc.right, rc.bottom, (short)LOWORD(lp), (short)HIWORD(lp)))
				DestroyWindow(hw);
		}
		return 0;
	case WM_SETCURSOR:
		{	/* Hand cursor over the button, arrow everywhere else. */
			POINT p;
			RECT rc;
			GetCursorPos(&p);
			ScreenToClient(hw, &p);
			GetClientRect(hw, &rc);
			SetCursor(LoadCursor(NULL, splash_pt_in_close(rc.right, rc.bottom, p.x, p.y)
			                           ? IDC_HAND : IDC_ARROW));
		}
		return 1;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(hw, msg, wp, lp);
}

static void splash_load(const char *root) {
	char img[MAXP];
	wchar_t *w;
	IStream *st = NULL;
	if (!splash_image_path(root, "crystalball.jpg", img, sizeof(img))) return;
	w = wide(img);
	if (SUCCEEDED(SHCreateStreamOnFileEx(w, STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, NULL, &st))) {
		OleLoadPicture(st, 0, FALSE, &IID_IPicture, (void **)&g_pic);
		st->lpVtbl->Release(st);
	}
	free(w);

	/* The iGMT icon for the corner. NOT LoadImage at the display size: igmt.ico carries 256, 128,
	 * 64, 48, 32 and 16 px frames, so asking for anything else (88 before, 75 now) makes GDI take
	 * the nearest frame -- 64 -- and STRETCH it with no smoothing at all, which is why the corner
	 * icon looked degraded. Ask for the 256 frame, which exists exactly, and shrink it here with a
	 * proper area average. */
	if (splash_image_path(root, "igmt.ico", img, sizeof(img))) {
		w = wide(img);
		g_icon = (HICON)LoadImageW(NULL, w, IMAGE_ICON, 256, 256, LR_LOADFROMFILE);
		free(w);
		g_iconBmp = icon_scaled_bitmap(g_icon, 256, g_iconPx);
	}
}

static void splash_run(const char *root)
{
	WNDCLASSEXW wc;
	HWND hw;
	MSG msg;
	/* ((HANDLE)-4) = DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2. Must precede every metric read
	 * below: under it GetSystemMetrics and LOGPIXELSX report PHYSICAL pixels and the real dpi. */
	HANDLE oldCtx = splash_dpi_aware((HANDLE)-4);
	int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
	int x, y, w, h;
	{	/* The corner icon keeps its 96-dpi size in physical terms, as Cocoa's points do. */
		HDC sdc = GetDC(NULL);
		int dpi = sdc ? GetDeviceCaps(sdc, LOGPIXELSX) : 96;
		if (sdc) ReleaseDC(NULL, sdc);
		g_iconPx = MulDiv(SPLASH_ICON_PX, dpi > 0 ? dpi : 96, 96);
		if (g_iconPx > 256) g_iconPx = 256;    /* icon_scaled_bitmap only shrinks the 256 frame */
	}
	splash_geometry(sw, sh, &x, &y, &w, &h);

	OleInitialize(NULL);
	splash_gdip_start();
	splash_load(root);

	memset(&wc, 0, sizeof(wc));
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = splash_proc;
	wc.hInstance = GetModuleHandleW(NULL);
	wc.hCursor = LoadCursor(NULL, IDC_ARROW);
	wc.lpszClassName = L"iGMTSplash";
	RegisterClassExW(&wc);

	hw = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"iGMTSplash", L"iGMT", WS_POPUP,
	                     x, y, w, h, NULL, NULL, wc.hInstance, NULL);
	if (oldCtx) splash_dpi_aware(oldCtx);   /* the window keeps the context it was created under */
	if (!hw) return;
	ShowWindow(hw, SW_SHOWNOACTIVATE);
	UpdateWindow(hw);
	SetTimer(hw, 1, 40, NULL);          /* 25 Hz: animates the bar AND polls the ready-flag */
	SetTimer(hw, 2, 180000, NULL);
	while (GetMessageW(&msg, NULL, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (g_icon) DestroyIcon(g_icon);
	if (g_pic) g_pic->lpVtbl->Release(g_pic);
	splash_free_buffers();
	splash_gdip_stop();
	OleUninitialize();
}

#elif defined(__APPLE__)

/* Cocoa. A borderless NSWindow at status level with the picture as the content layer's
 * contents; kCAGravityResizeAspectFill is Core Animation's name for the same "cover" crop the
 * Win32 and X11 paths compute by hand. The event loop is pumped by hand instead of [NSApp run]
 * so the exit condition stays the shared one — the ready-flag — and not a delegate callback. */
static void splash_run(const char *root)
{
	char img[MAXP];
	int have = splash_image_path(root, "crystalball.jpg", img, sizeof(img));

	@autoreleasepool {
		NSApplication *app = [NSApplication sharedApplication];
		NSRect scr;
		int x, y, w, h;
		NSWindow *win;
		NSView *v, *track, *chunk;
		NSTextField *lab;
		int barw = 0, chunkw = 0;
		time_t t0;

		[app setActivationPolicy:NSApplicationActivationPolicyAccessory];
		scr = [[NSScreen mainScreen] frame];
		splash_geometry((int)scr.size.width, (int)scr.size.height, &x, &y, &w, &h);

		/* Cocoa's origin is bottom-left; splash_geometry hands out a top-left y like every
		 * other platform here, so flip it once rather than special-casing the shared rule. */
		win = [[NSWindow alloc]
		        initWithContentRect:NSMakeRect(scr.origin.x + x,
		                                       scr.origin.y + scr.size.height - y - h, w, h)
		                  styleMask:NSWindowStyleMaskBorderless
		                    backing:NSBackingStoreBuffered
		                      defer:NO];
		[win setLevel:NSStatusWindowLevel];
		[win setOpaque:YES];
		[win setBackgroundColor:[NSColor colorWithCalibratedRed:0.039 green:0.051 blue:0.094 alpha:1.0]];

		v = [win contentView];
		[v setWantsLayer:YES];
		if (have) {
			NSImage *im = [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:img]];
			if (im) {
				v.layer.contents = im;
				v.layer.contentsGravity = kCAGravityResizeAspectFill;
				v.layer.masksToBounds = YES;
			}
		}

		/* The iGMT icon, upper-left corner. Cocoa's origin is bottom-left, so "top" is h - size. */
		{
			char ip[MAXP];
			NSImage *icon = nil;
			if (splash_image_path(root, "igmt.icns", ip, sizeof(ip)) ||
			    splash_image_path(root, "app_icon.png", ip, sizeof(ip)))
				icon = [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:ip]];
			if (icon) {
				NSImageView *iv = [[NSImageView alloc]
				    initWithFrame:NSMakeRect(0, h - SPLASH_ICON_PX, SPLASH_ICON_PX, SPLASH_ICON_PX)];
				[iv setImage:icon];
				[iv setImageScaling:NSImageScaleProportionallyUpOrDown];
				[v addSubview:iv];
			}
		}

		lab = [[NSTextField alloc] initWithFrame:NSMakeRect(0, h / 2.0 - h / 18.0, w, h / 9.0)];
		/* Written as UTF-8 bytes, not a literal "…", so the string cannot depend on how the
		 * compiler decodes this source file — the mistake that produced "startingâ€¦" on Windows. */
		[lab setStringValue:[NSString stringWithUTF8String:"Starting iGMT\xe2\x80\xa6"]];
		[lab setBezeled:NO];
		[lab setDrawsBackground:NO];
		[lab setEditable:NO];
		[lab setSelectable:NO];
		[lab setAlignment:NSTextAlignmentCenter];
		[lab setTextColor:[NSColor colorWithCalibratedRed:0.91 green:0.925 blue:0.96 alpha:1.0]];
		[lab setFont:[NSFont systemFontOfSize:h / 14.0 weight:NSFontWeightSemibold]];
		{	/* The dark halo the .hta got from text-shadow — the nebula's middle is bright. */
			NSShadow *sh2 = [[NSShadow alloc] init];
			[sh2 setShadowColor:[NSColor blackColor]];
			[sh2 setShadowBlurRadius:3.0];
			[sh2 setShadowOffset:NSMakeSize(1, -2)];
			[lab setWantsLayer:YES];
			[lab setShadow:sh2];
		}
		[v addSubview:lab];

		/* Indeterminate progress bar, built from two plain layer-backed views so it animates
		 * exactly like the Win32 and X11 ones instead of looking like an Aqua spinner. */
		{
			int bx, by, bw, bh, cw;
			splash_bar_rect(w, h, &bx, &by, &bw, &bh, &cw);
			track = [[NSView alloc] initWithFrame:NSMakeRect(bx, h - by - bh, bw, bh)];
			[track setWantsLayer:YES];
			track.layer.backgroundColor = [[NSColor colorWithCalibratedWhite:0.2 alpha:1.0] CGColor];
			track.layer.masksToBounds = YES;      /* clips the chunk at the track's ends */
			chunk = [[NSView alloc] initWithFrame:NSMakeRect(-cw, 0, cw, bh)];
			[chunk setWantsLayer:YES];
			chunk.layer.backgroundColor =
			    [[NSColor colorWithCalibratedRed:0.357 green:0.608 blue:0.835 alpha:1.0] CGColor];
			[track addSubview:chunk];
			[v addSubview:track];
			barw = bw;
			chunkw = cw;
		}

		/* Close button, lower-right. Drawn as a plain layer-backed view with a label rather than
		 * an NSButton so it matches the Win32/X11 box exactly; the click is picked up in the
		 * event loop below, which keeps the exit conditions all in one place. */
		{
			int cx, cy, cbw, cbh;
			NSView *btn;
			NSTextField *bl;
			splash_close_rect(w, h, &cx, &cy, &cbw, &cbh);
			btn = [[NSView alloc] initWithFrame:NSMakeRect(cx, h - cy - cbh, cbw, cbh)];
			[btn setWantsLayer:YES];
			btn.layer.backgroundColor =
			    [[NSColor colorWithCalibratedRed:0.094 green:0.110 blue:0.157 alpha:1.0] CGColor];
			btn.layer.borderWidth = 1.0;
			btn.layer.borderColor =
			    [[NSColor colorWithCalibratedRed:0.588 green:0.612 blue:0.667 alpha:1.0] CGColor];
			bl = [[NSTextField alloc] initWithFrame:NSMakeRect(0, cbh / 2.0 - cbh * 0.32, cbw, cbh * 0.64)];
			[bl setStringValue:@"Close"];
			[bl setBezeled:NO];
			[bl setDrawsBackground:NO];
			[bl setEditable:NO];
			[bl setSelectable:NO];
			[bl setAlignment:NSTextAlignmentCenter];
			[bl setTextColor:[NSColor colorWithCalibratedRed:0.92 green:0.933 blue:0.961 alpha:1.0]];
			[bl setFont:[NSFont systemFontOfSize:cbh * 0.45 weight:NSFontWeightSemibold]];
			[btn addSubview:bl];
			[v addSubview:btn];
		}

		[win orderFrontRegardless];

		t0 = time(NULL);
		while (!file_exists(g_flag) && time(NULL) - t0 < 180) {
			NSEvent *e;
			int closed = 0;
			char st[512];
			static char last[512];
			if (launch_failed()) { g_failed = 1; break; }
			if (status_read(st, sizeof(st)) && strcmp(st, last) != 0) {
				snprintf(last, sizeof(last), "%s", st);
				[lab setStringValue:[NSString stringWithUTF8String:st]];
				t0 = time(NULL);      /* a caption that moves is a first run at work: not a time to give up */
			}
			/* Chunk position from the shared clock, in the track's own coordinates. */
			[chunk setFrameOrigin:NSMakePoint(splash_chunk_x(0, barw, chunkw, now_ms()), 0)];
			while ((e = [app nextEventMatchingMask:NSEventMaskAny
			                             untilDate:[NSDate dateWithTimeIntervalSinceNow:0.04]
			                                inMode:NSDefaultRunLoopMode
			                               dequeue:YES])) {
				if ([e type] == NSEventTypeLeftMouseUp && [e window] == win) {
					NSPoint p = [e locationInWindow];   /* bottom-left origin: flip to top-down */
					if (splash_pt_in_close(w, h, (int)p.x, (int)(h - p.y))) closed = 1;
				}
				[app sendEvent:e];
			}
			if (closed) break;
		}
		[win close];
	}
}

#else

/* X11. Xlib decodes no image format at all, so the splash picture also ships as an
 * uncompressed 24-bit .bmp — parsed here in a few dozen lines, which is a far better trade than
 * making the launcher depend on libjpeg/libpng being present and loadable. */
static unsigned char *load_bmp(const char *path, int *ow, int *oh)
{
	FILE *f = fopen(path, "rb");
	unsigned char hdr[54], *row, *out;
	unsigned int offbits, bpp, comp;
	int w, h, flip, stride, yy, xx;

	if (!f) return NULL;
	if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) || hdr[0] != 'B' || hdr[1] != 'M') {
		fclose(f);
		return NULL;
	}
	offbits = (unsigned)hdr[10] | ((unsigned)hdr[11] << 8) | ((unsigned)hdr[12] << 16) | ((unsigned)hdr[13] << 24);
	w = (int)((unsigned)hdr[18] | ((unsigned)hdr[19] << 8) | ((unsigned)hdr[20] << 16) | ((unsigned)hdr[21] << 24));
	h = (int)((unsigned)hdr[22] | ((unsigned)hdr[23] << 8) | ((unsigned)hdr[24] << 16) | ((unsigned)hdr[25] << 24));
	bpp = (unsigned)hdr[28] | ((unsigned)hdr[29] << 8);
	comp = (unsigned)hdr[30] | ((unsigned)hdr[31] << 8);
	flip = 1;                       /* BMP rows run bottom-up unless height is negative */
	if (h < 0) { h = -h; flip = 0; }
	if (comp != 0 || (bpp != 24 && bpp != 32) || w <= 0 || h <= 0 || w > 20000 || h > 20000) {
		fclose(f);
		return NULL;
	}

	stride = ((w * (int)bpp / 8) + 3) & ~3;
	row = (unsigned char *)malloc((size_t)stride);
	out = (unsigned char *)malloc((size_t)w * (size_t)h * 4);
	if (!row || !out) { free(row); free(out); fclose(f); return NULL; }
	fseek(f, (long)offbits, SEEK_SET);
	for (yy = 0; yy < h; yy++) {
		int dy = flip ? (h - 1 - yy) : yy;
		unsigned char *d = out + (size_t)dy * (size_t)w * 4;
		if (fread(row, 1, (size_t)stride, f) != (size_t)stride) break;
		for (xx = 0; xx < w; xx++) {
			const unsigned char *s = row + (size_t)xx * (bpp / 8);
			d[xx * 4 + 0] = s[2];   /* BMP stores BGR(A) */
			d[xx * 4 + 1] = s[1];
			d[xx * 4 + 2] = s[0];
			d[xx * 4 + 3] = (bpp == 32) ? s[3] : 255;   /* the icon needs its alpha kept */
		}
	}
	free(row);
	fclose(f);
	*ow = w;
	*oh = h;
	return out;
}

/* "cover": crop the source to the window's aspect ratio, then nearest-neighbour scale it to
 * fill — the same framing the Win32 Render call and Cocoa's ResizeAspectFill produce. */
static unsigned int *cover_scale(const unsigned char *src, int sw, int sh, int dw, int dh)
{
	unsigned int *dst = (unsigned int *)malloc((size_t)dw * (size_t)dh * 4);
	double wa = (double)dw / (double)dh, ia = (double)sw / (double)sh;
	int cx = 0, cy = 0, cw = sw, ch = sh, y, x;
	if (!dst) return NULL;
	if (ia > wa) { cw = (int)(sh * wa); cx = (sw - cw) / 2; }
	else         { ch = (int)(sw / wa); cy = (sh - ch) / 2; }
	for (y = 0; y < dh; y++) {
		int sy = cy + (int)((double)y * ch / dh);
		for (x = 0; x < dw; x++) {
			int sx = cx + (int)((double)x * cw / dw);
			const unsigned char *p = src + ((size_t)sy * sw + sx) * 4;
			dst[(size_t)y * dw + x] = ((unsigned)p[0] << 16) | ((unsigned)p[1] << 8) | p[2];
		}
	}
	return dst;
}

/* The iGMT icon, alpha-composited into the already-scaled background at the upper-left corner.
 * It ships as a 32-bit BGRA .bmp at exactly SPLASH_ICON_PX so there is no resampling to do here
 * — and no way for the icon to be silently dropped, which is what this whole path exists for. */
static void blit_icon(unsigned int *dst, int dw, int dh, const unsigned char *icon, int iw, int ih)
{
	int y, x;
	for (y = 0; y < ih && y < dh; y++) {
		for (x = 0; x < iw && x < dw; x++) {
			const unsigned char *s = icon + ((size_t)y * iw + x) * 4;
			unsigned int b = dst[(size_t)y * dw + x];
			unsigned a = s[3];
			unsigned br = (b >> 16) & 0xff, bg = (b >> 8) & 0xff, bb = b & 0xff;
			unsigned r = (s[0] * a + br * (255 - a)) / 255;
			unsigned g = (s[1] * a + bg * (255 - a)) / 255;
			unsigned bl = (s[2] * a + bb * (255 - a)) / 255;
			dst[(size_t)y * dw + x] = (r << 16) | (g << 8) | bl;
		}
	}
}

static void splash_run(const char *root)
{
	char img[MAXP];
	Display *dpy;
	Window win;
	GC gc;
	XImage *xi = NULL;
	XSetWindowAttributes swa;
	XFontStruct *font = NULL;
	unsigned int *px = NULL;
	unsigned char *bmp = NULL;
	int scr, x, y, w, h, bw = 0, bh = 0, depth;
	int bx = 0, by = 0, bw2 = 0, bh2 = 0, cw = 0;
	time_t t0;
	static const char *fonts[] = {
		"-*-helvetica-bold-r-*--24-*", "-*-dejavu sans-bold-r-*--24-*", "9x15bold", "fixed", NULL
	};
	/* X11 core fonts are Latin-1: no U+2026 - which is also why the phase line iview_app.jl
	 * writes is ASCII. Not const: it is replaced as the phase changes. */
	char caption[512] = "Starting iGMT...";
	int i, tw = 0;

	if (!(dpy = XOpenDisplay(NULL))) return;      /* no display (ssh, headless): no splash, no error */
	scr = DefaultScreen(dpy);
	depth = DefaultDepth(dpy, scr);
	splash_geometry(DisplayWidth(dpy, scr), DisplayHeight(dpy, scr), &x, &y, &w, &h);

	if (splash_image_path(root, "crystalball.bmp", img, sizeof(img)))
		bmp = load_bmp(img, &bw, &bh);
	if (bmp && depth >= 24) {
		px = cover_scale(bmp, bw, bh, w, h);
		/* The iGMT icon goes into the SAME buffer, so it is part of every redraw and cannot be
		 * lost to a missed expose. */
		if (px && splash_image_path(root, "igmt_splash.bmp", img, sizeof(img))) {
			int iw = 0, ih = 0;
			unsigned char *ic = load_bmp(img, &iw, &ih);
			if (ic) blit_icon(px, w, h, ic, iw, ih);
			free(ic);
		}
		if (px)
			xi = XCreateImage(dpy, DefaultVisual(dpy, scr), (unsigned)depth, ZPixmap, 0,
			                  (char *)px, (unsigned)w, (unsigned)h, 32, 0);
	}
	free(bmp);

	/* override_redirect: no title bar, no window-manager decoration or placement — a splash,
	 * not a window the user has to deal with. */
	memset(&swa, 0, sizeof(swa));
	swa.override_redirect = True;
	swa.background_pixel = 0x0a0d18;
	swa.event_mask = ExposureMask | ButtonPressMask;   /* ButtonPress: the Close button */
	win = XCreateWindow(dpy, RootWindow(dpy, scr), x, y, (unsigned)w, (unsigned)h, 0,
	                    CopyFromParent, InputOutput, CopyFromParent,
	                    CWOverrideRedirect | CWBackPixel | CWEventMask, &swa);
	XStoreName(dpy, win, "iGMT");
	XMapRaised(dpy, win);

	gc = XCreateGC(dpy, win, 0, NULL);
	for (i = 0; fonts[i] && !font; i++) font = XLoadQueryFont(dpy, fonts[i]);
	if (font) {
		XSetFont(dpy, gc, font->fid);
		tw = XTextWidth(font, caption, (int)strlen(caption));
	}

	splash_bar_rect(w, h, &bx, &by, &bw2, &bh2, &cw);

	t0 = time(NULL);
	for (;;) {
		int redraw = 0, closed = 0;
		while (XPending(dpy)) {
			XEvent ev;
			XNextEvent(dpy, &ev);
			if (ev.type == Expose) redraw = 1;
			else if (ev.type == ButtonPress &&
			         splash_pt_in_close(w, h, ev.xbutton.x, ev.xbutton.y)) closed = 1;
		}
		{	/* The phase line. A change re-measures the caption and forces a FULL repaint, which
			 * is what puts the picture back over the old text. */
			char st[512];
			if (status_read(st, sizeof(st)) && strcmp(st, caption) != 0) {
				snprintf(caption, sizeof(caption), "%s", st);
				if (font) tw = XTextWidth(font, caption, (int)strlen(caption));
				redraw = 1;
			}
		}
		if (redraw) {
			/* Background + icon in one blit (they share the buffer), then the caption with the
			 * halo the .hta drew with text-shadow, then the 1px frame. */
			if (xi) XPutImage(dpy, win, gc, xi, 0, 0, 0, 0, (unsigned)w, (unsigned)h);
			if (font) {
				/* One soft drop shadow, same as the Win32 path — a ring of eight only thickened
				 * the glyphs and read as a blur. */
				int tx = (w - tw) / 2, ty = h / 2 + font->ascent / 2;
				XSetForeground(dpy, gc, 0x000000);
				XDrawString(dpy, win, gc, tx + 1, ty + 2, caption, (int)strlen(caption));
				XSetForeground(dpy, gc, 0xf0f3fa);
				XDrawString(dpy, win, gc, tx, ty, caption, (int)strlen(caption));
			}
			XSetForeground(dpy, gc, 0x444444);
			XDrawRectangle(dpy, win, gc, 0, 0, (unsigned)(w - 1), (unsigned)(h - 1));
		}

		/* Progress bar, repainted every frame: dark track, lighter chunk sweeping across it,
		 * clipped to the track exactly as the .hta's `overflow:hidden` did. */
		{
			int cx = splash_chunk_x(bx, bw2, cw, now_ms());
			int cl = cx < bx ? bx : cx;
			int cr = (cx + cw) > (bx + bw2) ? (bx + bw2) : (cx + cw);
			XSetForeground(dpy, gc, 0x333333);
			XFillRectangle(dpy, win, gc, bx, by, (unsigned)bw2, (unsigned)bh2);
			if (cr > cl) {
				XSetForeground(dpy, gc, 0x5b9bd5);
				XFillRectangle(dpy, win, gc, cl, by, (unsigned)(cr - cl), (unsigned)bh2);
			}
		}
		{	/* Close button, lower-right — repainted every frame, like the bar, so it survives
			 * a missed expose. */
			int cx, cy, cbw, cbh;
			splash_close_rect(w, h, &cx, &cy, &cbw, &cbh);
			XSetForeground(dpy, gc, 0x181c28);
			XFillRectangle(dpy, win, gc, cx, cy, (unsigned)cbw, (unsigned)cbh);
			XSetForeground(dpy, gc, 0x969caa);
			XDrawRectangle(dpy, win, gc, cx, cy, (unsigned)(cbw - 1), (unsigned)(cbh - 1));
			if (font) {
				int lw = XTextWidth(font, "Close", 5);
				XSetForeground(dpy, gc, 0xebeef5);
				XDrawString(dpy, win, gc, cx + (cbw - lw) / 2,
				            cy + cbh / 2 + font->ascent / 2, "Close", 5);
			}
		}
		XFlush(dpy);

		if (launch_failed()) { g_failed = 1; break; }
		if (closed || file_exists(g_flag) || time(NULL) - t0 >= 180) break;
		usleep(40000);
	}

	if (xi) XDestroyImage(xi);            /* frees px too */
	else free(px);
	if (font) XFreeFont(dpy, font);
	XFreeGC(dpy, gc);
	XDestroyWindow(dpy, win);
	XCloseDisplay(dpy);
}
#endif

/* ------------------------------------------------------------------ startup failure report
 *
 * The user asked for exactly this: when startup dies, the launcher goes away AT ONCE and the log
 * is put on screen. Without it a failed launch is completely silent - the console is hidden, the
 * splash sits out its 180 s timeout, and iview_app.log is a file nobody knows exists.
 */

/* The last n-1 bytes of a file, trimmed forward to a line start so the box never opens mid-line. */
static void read_tail(const char *path, char *out, size_t n)
{
	FILE *f = fopen(path, "rb");
	long sz;
	size_t k;
	char *nl;
	out[0] = 0;
	if (!f) return;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	if (sz > (long)(n - 1)) fseek(f, sz - (long)(n - 1), SEEK_SET);
	else                    fseek(f, 0, SEEK_SET);
	k = fread(out, 1, n - 1, f);
	out[k] = 0;
	fclose(f);
	if (sz > (long)(n - 1) && (nl = strchr(out, '\n')) != NULL)
		memmove(out, nl + 1, strlen(nl + 1) + 1);
}

/* An error box, not message_box(): that one prints to stderr off Windows, which is /dev/null for
 * a process started from a desktop icon - the very case this has to reach. */
static void error_popup(const char *title, const char *text)
{
#if defined(_WIN32)
	copy_box(title, text, 1);
#elif defined(__APPLE__)
	@autoreleasepool {
		NSAlert *a = [[NSAlert alloc] init];
		[a setAlertStyle:NSAlertStyleCritical];
		[a setMessageText:[NSString stringWithUTF8String:title]];
		[a setInformativeText:[NSString stringWithUTF8String:text]];
		[[NSApplication sharedApplication] setActivationPolicy:NSApplicationActivationPolicyRegular];
		[NSApp activateIgnoringOtherApps:YES];
		[a runModal];
	}
#else
	/* zenity if the desktop has it, xmessage as the fallback that is on every X install. */
	pid_t p = fork();
	if (p == 0) {
		execlp("zenity", "zenity", "--error", "--no-wrap", "--title", title, "--text", text, (char *)NULL);
		execlp("xmessage", "xmessage", "-center", text, (char *)NULL);
		_exit(127);
	}
	if (p > 0) { int st; waitpid(p, &st, 0); }
	fprintf(stderr, "%s: %s\n", title, text);
#endif
}

/* Called by run() when a splash loop reported a failure. `julia` is the executable that was
 * started; the box names it and why it was chosen (g_julia_from). */
static void report_startup_failure(const char *root, const char *julia)
{
	char txt[4096], log[MAXP], msg[6000], line[MAXP];
	FILE *f;
	size_t k;

#ifdef _WIN32
	/* Autokill: a julia still up after the error is unreachable with its console hidden. */
	if (g_child && WaitForSingleObject(g_child, 0) == WAIT_TIMEOUT) TerminateProcess(g_child, 1);
#endif

	txt[0] = 0;
	log[0] = 0;
	/* iview_app.jl's flag: first line "LOG: <path>", the rest is THIS run's error - not the whole
	 * appended history of iview_app.log, which is what a plain dump of the file would show. */
	if ((f = fopen(g_fail, "rb")) != NULL) {
		if (fgets(line, sizeof(line), f)) {
			if (strncmp(line, "LOG: ", 5) == 0) {
				size_t l;
				snprintf(log, sizeof(log), "%s", line + 5);
				l = strlen(log);
				while (l && (log[l - 1] == '\n' || log[l - 1] == '\r')) log[--l] = 0;
			}
			else snprintf(txt, sizeof(txt), "%s", line);
		}
		k = strlen(txt);
		k += fread(txt + k, 1, sizeof(txt) - k - 1, f);
		txt[k] = 0;
		fclose(f);
	}
	if (!log[0]) joinp(log, sizeof(log), root, "iview_app.log");
	/* Nothing from Julia: it died before its own catch could run (which is how the child-handle
	 * signal gets here). The tail of the log is then the best evidence there is. */
#ifdef _WIN32
	/* ... and julia's own stderr comes before it: a crash during startup put its trace THERE. */
	if (!txt[0] && g_julia_log[0]) {
		read_tail(g_julia_log, txt, sizeof(txt));
		if (txt[0]) snprintf(log, sizeof(log), "%s", g_julia_log);
	}
#endif
	if (!txt[0]) read_tail(log, txt, sizeof(txt));
	if (!txt[0])
		snprintf(txt, sizeof(txt),
				 "julia exited before the viewer window appeared, and wrote nothing to the log.");

	snprintf(msg, sizeof(msg), "iGMT could not start.\n\n%s\n\nJulia used: %s\n(%s)\n\nFull log: %s",
	         txt, julia, g_julia_from, log);
	error_popup("iGMT", msg);
	delete_file(g_fail);
}

#ifdef _WIN32
/* THE WINDOW IS UP: stay with julia until it exits, and if it did not exit cleanly, SHOW WHY.
 *
 * Nothing may take iGMT down without a stack trace (user's order, 2026-11-15). A crash in native
 * code — GMT's grdimage, VTK, the viewer — is not catchable from Julia: its signal handler prints
 * the trace to stderr and the process ends, the window vanishing with it. spawn_julia() pointed that
 * stderr at g_julia_log, so the trace is on disk; this puts it in the scrollable Copy/OK box.
 * Exit code 0 = the user closed iGMT: the log is deleted and nothing is shown. Any other code: the
 * tail of the log from Julia's crash banner on ("Please submit a bug report..." / "Exception:" /
 * "signal (" / "ERROR:"), or the plain tail when no banner is there. The log is kept as evidence. */
/* The native stack crashreport.cpp wrote for julia process `pid` (session_<pid>\stack.txt in
 * %USERPROFILE%\.gmt\igmt_crashes, see src/crashreport.jl): the exception line and the faulting thread's
 * frames, module+offset, without the module list after them. A fault in native code on a thread Julia
 * does not own (Qt, VTK, TBB, GDAL workers) never reaches Julia's crash banner, so julia's log can hold
 * nothing at all - then this is the only trace there is, and the box must show it. */
static void read_native_stack(DWORD pid, char *out, size_t n)
{
	wchar_t path[MAX_PATH + 80];
	const wchar_t *home = _wgetenv(L"USERPROFILE");
	char line[600];
	size_t k = 0, l;
	FILE *f;

	out[0] = 0;
	if (!home || !*home) return;
	_snwprintf(path, sizeof(path) / sizeof(path[0]), L"%ls\\.gmt\\igmt_crashes\\session_%lu\\stack.txt",
	           home, (unsigned long)pid);
	path[sizeof(path) / sizeof(path[0]) - 1] = 0;
	if ((f = _wfopen(path, L"rb")) == NULL) return;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "modules", 7) == 0) break;          /* the frames are over */
		l = strlen(line);
		if (k + l + 1 >= n) break;
		memcpy(out + k, line, l + 1);
		k += l;
	}
	fclose(f);
	while (k && (out[k - 1] == '\n' || out[k - 1] == '\r')) out[--k] = 0;
}

static void watch_julia(const char *julia)
{
	static char buf[24000], stack[6000];
	static char msg[32000];
	DWORD code = 0, pid;
	const char *start, *p;
	static const char *marks[] = { "Please submit a bug report", "Exception:", "signal (", "ERROR:" };
	size_t i;
	int banner = 0;

	if (!g_child) return;
	pid = GetProcessId(g_child);
	WaitForSingleObject(g_child, INFINITE);
	if (!GetExitCodeProcess(g_child, &code)) code = 1;
	CloseHandle(g_child);
	g_child = NULL;
	if (code == 0) {
		if (g_julia_log[0]) delete_file(g_julia_log);
		return;
	}
	buf[0] = 0;
	if (g_julia_log[0]) read_tail(g_julia_log, buf, sizeof(buf));
	start = buf;
	for (i = 0; i < sizeof(marks) / sizeof(marks[0]); i++) {
		const char *last = NULL;
		for (p = strstr(buf, marks[i]); p; p = strstr(p + 1, marks[i])) last = p;
		if (last) {
			while (last > buf && last[-1] != '\n') last--;   /* from the start of that line */
			start = last;
			banner = 1;
			break;
		}
	}
	/* No crash banner from Julia: the fault was in native code Julia never saw. The native stack, when
	 * there is one, goes in the box FIRST (it is the trace); the log's tail follows as context. */
	read_native_stack(pid, stack, sizeof(stack));
	if (!start[0]) start = "Julia wrote nothing before it died.";
	if (!banner && stack[0])
		snprintf(msg, sizeof(msg),
		         "iGMT crashed (julia exit code 0x%08lX).\n\nNative stack:\n%s\n\nEnd of julia's log:\n%s\n\n"
		         "Julia used: %s\nFull log: %s\nA crash report is offered at the next start of iGMT.",
		         (unsigned long)code, stack, start, julia, g_julia_log[0] ? g_julia_log : "(none)");
	else
		snprintf(msg, sizeof(msg),
		         "iGMT crashed (julia exit code 0x%08lX).\n\n%s\n\nJulia used: %s\nFull log: %s\n"
		         "A crash report is offered at the next start of iGMT.",
		         (unsigned long)code, start, julia, g_julia_log[0] ? g_julia_log : "(none)");
	error_popup("iGMT crashed", msg);
}
#endif

/* --------------------------------------------------------------------------------- spawning */

/* --project=<root> ONLY when <root> has its OWN Manifest.toml (a `] dev`-instantiated checkout).
 * A `] add` copy in the depot has no Manifest of its own — its resolved dependency graph lives
 * in the DEFAULT environment where `] add` put it. Pointing --project at a Manifest-less package
 * folder forces Julia to re-resolve and precompile the whole tree from scratch, which fails. */
static int wants_project(const char *root)
{
	char p[MAXP];
	joinp(p, sizeof(p), root, "Manifest.toml");
	return file_exists(p);
}

static int ps_only(int n, char **files);   /* defined above run() */
#ifdef _WIN32
static void cmd_add(char *cmd, size_t n, const char *arg)
{
	size_t l = strlen(cmd);
	snprintf(cmd + l, n - l, "%s\"%s\"", l ? " " : "", arg);
}

static int spawn_julia(const char *julia, const char *root, int nfiles, char **files)
{
	char cmd[32768], script[MAXP], proj[MAXP];
	STARTUPINFOW si;
	PROCESS_INFORMATION pi;
	wchar_t *wcmd, *wdir;
	HANDLE hlog = INVALID_HANDLE_VALUE, hnul = INVALID_HANDLE_VALUE;
	int i;
	BOOL ok;

	cmd[0] = 0;
	cmd_add(cmd, sizeof(cmd), julia);
	strncat(cmd, " -t auto", sizeof(cmd) - strlen(cmd) - 1);
	if (wants_project(root)) {
		snprintf(proj, sizeof(proj), "--project=%s", root);
		cmd_add(cmd, sizeof(cmd), proj);
	}
	joinp(script, sizeof(script), root, "iview_app.jl");
	cmd_add(cmd, sizeof(cmd), script);
	for (i = 0; i < nfiles; i++) cmd_add(cmd, sizeof(cmd), files[i]);

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	/* PostScript only has no console to take the "minimized" start state below, so it would fall on the
	 * viewer window itself: no show-window instruction at all for it. */
	si.dwFlags = ps_only(nfiles, files) ? 0 : STARTF_USESHOWWINDOW;
	/* MINIMIZED, never hidden: SW_HIDE in STARTUPINFO is inherited by the Qt window, which then
	 * never appears. iview_app.jl hides its own console on startup, so only the viewer remains. */
	si.wShowWindow = SW_SHOWMINNOACTIVE;

	/* JULIA'S STDOUT + STDERR GO TO A FILE, not to the console iview_app.jl hides. A hard crash (an
	 * access violation in GMT, VTK, the viewer) is reported by Julia's own signal handler, which
	 * prints the stack trace to stderr and dies: into a hidden console that was the trace thrown
	 * away with the window. In this file it survives, and watch_julia() puts it on screen. One file
	 * per launch (named for this launcher's pid), so a second iGMT never truncates the first's. */
	{
		SECURITY_ATTRIBUTES sa;
		wchar_t *wlog;
		sa.nLength = sizeof(sa);
		sa.lpSecurityDescriptor = NULL;
		sa.bInheritHandle = TRUE;
		snprintf(proj, sizeof(proj), "igmt_julia_%lu.log", (unsigned long)GetCurrentProcessId());
		temp_file_path(proj, g_julia_log, sizeof(g_julia_log));
		wlog = wide(g_julia_log);
		hlog = CreateFileW(wlog, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa,
		                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		free(wlog);
		hnul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
		if (hlog != INVALID_HANDLE_VALUE && hnul != INVALID_HANDLE_VALUE) {
			si.dwFlags |= STARTF_USESTDHANDLES;
			si.hStdInput  = hnul;
			si.hStdOutput = hlog;
			si.hStdError  = hlog;
		}
		else g_julia_log[0] = 0;              /* no log: the old console behaviour, nothing worse */
	}

	wcmd = wide(cmd);
	wdir = wide(root);
	/* PostScript only: no console at all, so not even the minimized julia.exe taskbar button that
	 * iview_app.jl otherwise hides a second later (it guards GetConsoleWindow == NULL). */
	ok = CreateProcessW(NULL, wcmd, NULL, NULL, (si.dwFlags & STARTF_USESTDHANDLES) ? TRUE : FALSE,
	                    ps_only(nfiles, files) ? CREATE_NO_WINDOW : CREATE_NEW_CONSOLE, NULL, wdir, &si, &pi);
	free(wcmd);
	free(wdir);
	if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);   /* the child holds its own copies */
	if (hnul != INVALID_HANDLE_VALUE) CloseHandle(hnul);
	if (!ok) return -1;
	CloseHandle(pi.hThread);
	g_child = pi.hProcess;      /* NOT closed: its exit is how a too-early death is noticed */
	return 0;
}
#else
static int spawn_julia(const char *julia, const char *root, int nfiles, char **files)
{
	char script[MAXP], proj[MAXP];
	char **argv;
	int n = 0, i;
	pid_t pid;

	joinp(script, sizeof(script), root, "iview_app.jl");
	argv = (char **)calloc((size_t)nfiles + 8, sizeof(char *));
	argv[n++] = (char *)julia;
	argv[n++] = (char *)"-t";
	argv[n++] = (char *)"auto";
	if (wants_project(root)) {
		snprintf(proj, sizeof(proj), "--project=%s", root);
		argv[n++] = proj;
	}
	argv[n++] = script;
	for (i = 0; i < nfiles; i++) argv[n++] = files[i];
	argv[n] = NULL;

	pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		/* Detach fully: a new session, no controlling terminal, stdio to /dev/null, so the
		 * viewer outlives the launcher (and the Files/Finder process that started it). */
		int devnull;
		setsid();
		if (fork() != 0) _exit(0);
		devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, 0);
			dup2(devnull, 1);
			dup2(devnull, 2);
			if (devnull > 2) close(devnull);
		}
		if (chdir(root) != 0) { /* keep going: cwd is a convenience, not a requirement */ }
		execv(julia, argv);
		_exit(127);
	}
	{
		int status;
		waitpid(pid, &status, 0);   /* reap the short-lived intermediate, not the viewer */
	}
	free(argv);
	return 0;
}
#endif

/* -------------------------------------------------------------------- desktop entry creation */

/* Where the desktop entry points. The launcher LIVES IN THE PACKAGE ROOT, beside iview_app.jl and
 * igmt.ico — so this copies itself there from wherever it was built or unpacked (a release zip
 * extracts into <depot>/gmtvtk_runtime/deps/build) and returns that path.
 *
 * NOTHING is written to <home>/.gmt except the ini: that directory is for settings (iGMT.ini), not
 * for binaries or icon copies.
 *
 * If the copy cannot be made — an installed package tree may be read-only — the entry points at the
 * binary where it already is. Both locations are stable across a Pkg.update: gmtvtk_runtime is a
 * fixed path, and a dev checkout does not move. */
static const char *install_stable_copy(const char *root)
{
	static char dst[MAXP];
	char self[MAXP];
	self_path(self, sizeof(self));
	joinp(dst, sizeof(dst), root, "igmt" EXESUF);
	if (strcmp(self, dst) == 0) return dst;
	/* Already the same binary: leave it alone. --install-shortcut runs on every precompile, and the
	 * Windows branch below has to displace the existing copy before overwriting it — so a launcher
	 * that had not changed still left a new igmt.old.exe in the package root every single time. */
	if (file_exists(dst) && files_identical(self, dst)) return dst;
#ifdef _WIN32
	{
		/* A previous copy may be running (the user's own splash), which would fail the overwrite
		 * with a share violation. Move it aside first; Windows drops it on the next boot. */
		char old[MAXP];
		joinp(old, sizeof(old), root, "igmt.old.exe");
		if (file_exists(dst)) {
			wchar_t *wd = wide(dst), *wo = wide(old);
			DeleteFileW(wo);
			if (MoveFileExW(wd, wo, MOVEFILE_REPLACE_EXISTING))
				MoveFileExW(wo, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
			free(wd); free(wo);
		}
	}
#endif
	if (copy_file(self, dst, 1) != 0) {
		snprintf(dst, sizeof(dst), "%s", self);   /* read-only tree: run it where it lies */
	}
	return dst;
}

/* The icon, used STRAIGHT FROM THE PACKAGE — never copied anywhere. igmt.ico already sits in the
 * package root, and deps/assets carries the .icns and the PNG. */
static int install_icon(const char *root, const char *leaf, char *out, size_t n)
{
	joinp(out, n, root, leaf);
	if (file_exists(out)) return 1;
	snprintf(out, n, "%s%cdeps%cassets%c%s", root, PATHSEP, PATHSEP, PATHSEP, leaf);
	if (file_exists(out)) return 1;
	snprintf(out, n, "%s%cdeps%cassets%capp_icon.png", root, PATHSEP, PATHSEP, PATHSEP);
	return file_exists(out);
}

#ifdef _WIN32
/* The ACTUAL desktop as the shell resolves it for this user. A hardcoded %USERPROFILE%\Desktop
 * is wrong: with Desktop redirected (OneDrive does exactly this), that folder exists but is not
 * the one displayed, so the icon lands where nobody can see it. */
static int desktop_dir(char *out, size_t n)
{
	wchar_t *p = NULL;
	if (FAILED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &p))) return 0;
	{
		char *s = utf8(p);
		snprintf(out, n, "%s", s);
		free(s);
	}
	CoTaskMemFree(p);
	return 1;
}

static void delete_at(const char *dir, const char *leaf)
{
	char p[MAXP];
	wchar_t *w;
	joinp(p, sizeof(p), dir, leaf);
	w = wide(p);
	DeleteFileW(w);
	free(w);
}

static int install_shortcut(const char *root, const char *julia)
{
	char desk[MAXP], lnk[MAXP], icon[MAXP];
	const char *target = install_stable_copy(root);
	IShellLinkW *sl = NULL;
	IPersistFile *pf = NULL;
	HRESULT hr;
	wchar_t *w;

	ini_write(julia);
	if (!install_icon(root, "igmt.ico", icon, sizeof(icon))) icon[0] = 0;
	if (!desktop_dir(desk, sizeof(desk))) return -1;

	/* Housekeeping from the retired .vbs era: stray copies it once dropped here, and the old
	 * pre-rename icon name, so a refresh never leaves two icons or loose files behind. */
	delete_at(desk, "iview_app.vbs");
	delete_at(desk, "igmt.ico");
	delete_at(desk, "iGMT.lnk");

	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl);
	if (FAILED(hr)) { CoUninitialize(); return -1; }

	w = wide(target);   sl->lpVtbl->SetPath(sl, w);              free(w);
	w = wide(root);     sl->lpVtbl->SetWorkingDirectory(sl, w);  free(w);
	sl->lpVtbl->SetArguments(sl, L"");   /* reset: Explorer writes a dropped path in here */
	sl->lpVtbl->SetDescription(sl, L"iGMT — interactive GMT viewer");
	sl->lpVtbl->SetShowCmd(sl, SW_SHOWMINNOACTIVE);
	if (icon[0]) { w = wide(icon); sl->lpVtbl->SetIconLocation(sl, w, 0); free(w); }

	hr = sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void **)&pf);
	if (SUCCEEDED(hr)) {
		joinp(lnk, sizeof(lnk), desk, "i'GMT.lnk");
		w = wide(lnk);
		hr = pf->lpVtbl->Save(pf, w, TRUE);
		free(w);
		pf->lpVtbl->Release(pf);
	}
	sl->lpVtbl->Release(sl);
	CoUninitialize();
	return SUCCEEDED(hr) ? 0 : -1;
}

#elif defined(__APPLE__)
/* A .app bundle is just a directory with a plist and an executable inside — no Xcode, no
 * signing needed for a locally-created one. Lives in ~/Applications (per-user, no sudo) with a
 * symlink on the Desktop so it shows as an icon there too. */
static int install_shortcut(const char *root, const char *julia)
{
	char app[MAXP], macos[MAXP], res[MAXP], plist[MAXP], exe[MAXP], icon[MAXP], desk[MAXP];
	const char *stable = install_stable_copy(root);
	FILE *f;
	int have_icns;

	ini_write(julia);
	snprintf(app, sizeof(app), "%s/Applications/iGMT.app", home_dir());
	snprintf(macos, sizeof(macos), "%s/Contents/MacOS", app);
	snprintf(res, sizeof(res), "%s/Contents/Resources", app);
	make_dirs(macos);
	make_dirs(res);

	snprintf(exe, sizeof(exe), "%s/igmt", macos);
	if (copy_file(stable, exe, 1) != 0) return -1;

	have_icns = install_icon(root, "igmt.icns", icon, sizeof(icon));
	if (have_icns && strstr(icon, ".icns")) {
		char dst[MAXP];
		snprintf(dst, sizeof(dst), "%s/igmt.icns", res);
		copy_file(icon, dst, 0);
	}
	else {
		have_icns = 0;
	}

	snprintf(plist, sizeof(plist), "%s/Contents/Info.plist", app);
	if (!(f = fopen(plist, "w"))) return -1;
	fprintf(f,
	        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
	        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
	        "<plist version=\"1.0\"><dict>\n"
	        "  <key>CFBundleName</key><string>iGMT</string>\n"
	        "  <key>CFBundleDisplayName</key><string>iGMT</string>\n"
	        "  <key>CFBundleIdentifier</key><string>org.generic-mapping-tools.igmt</string>\n"
	        "  <key>CFBundleVersion</key><string>0.1.0</string>\n"
	        "  <key>CFBundleShortVersionString</key><string>0.1.0</string>\n"
	        "  <key>CFBundlePackageType</key><string>APPL</string>\n"
	        "  <key>CFBundleExecutable</key><string>igmt</string>\n"
	        "%s"
	        "  <key>NSHighResolutionCapable</key><true/>\n"
	        "</dict></plist>\n",
	        have_icns ? "  <key>CFBundleIconFile</key><string>igmt.icns</string>\n" : "");
	fclose(f);

	/* Freshly written bundles are not re-read until LaunchServices notices; the symlink is what
	 * puts it on the Desktop. Both are best-effort — the app in ~/Applications is the real thing. */
	snprintf(desk, sizeof(desk), "%s/Desktop/iGMT.app", home_dir());
	unlink(desk);
	if (symlink(app, desk) != 0) { /* no Desktop folder — not an error */ }
	return 0;
}

#else
/* Linux: a .desktop file in the per-user applications dir (so it appears in the menu/launcher)
 * plus a copy on the Desktop itself, marked executable — GNOME/KDE both require that bit before
 * they will run a desktop file dropped there. */
static int write_desktop_file(const char *path, const char *exe, const char *icon)
{
	FILE *f = fopen(path, "w");
	if (!f) return -1;
	fprintf(f,
	        "[Desktop Entry]\n"
	        "Type=Application\n"
	        "Version=1.0\n"
	        "Name=iGMT\n"
	        "GenericName=Interactive GMT viewer\n"
	        "Comment=3-D viewer for GMT grids, images, tables and meshes\n"
	        "Exec=\"%s\" %%F\n"
	        "Icon=%s\n"
	        "Terminal=false\n"
	        "StartupNotify=true\n"
	        "Categories=Science;Geoscience;Education;\n"
	        "MimeType=application/x-netcdf;image/tiff;text/plain;\n",
	        exe, icon);
	fclose(f);
	chmod(path, 0755);
	return 0;
}

static int install_shortcut(const char *root, const char *julia)
{
	char apps[MAXP], entry[MAXP], icon[MAXP], desk[MAXP];
	const char *stable = install_stable_copy(root);

	ini_write(julia);
	if (!install_icon(root, "igmt.png", icon, sizeof(icon))) snprintf(icon, sizeof(icon), "applications-science");

	snprintf(apps, sizeof(apps), "%s/.local/share/applications", home_dir());
	make_dirs(apps);
	snprintf(entry, sizeof(entry), "%s/iGMT.desktop", apps);
	if (write_desktop_file(entry, stable, icon) != 0) return -1;

	snprintf(desk, sizeof(desk), "%s/Desktop", home_dir());
	if (dir_exists(desk)) {
		char d2[MAXP];
		snprintf(d2, sizeof(d2), "%s/iGMT.desktop", desk);
		write_desktop_file(d2, stable, icon);
	}
	return 0;
}
#endif

/* ------------------------------------------------------ desktop entry for ANOTHER program */

/* igmt --shortcut --name=NAME --target=PATH [--icon=PATH] [--comment=TEXT]
 *
 * A desktop entry for a program iGMT installed for the user (src/craftapps.jl: VectorCraft,
 * PhotoCraft), so it can be started outside iGMT too. Same places, same mechanisms as iGMT's own
 * entry (install_shortcut above): the shell's real Desktop on Windows, the per-user applications
 * dir plus ~/Desktop on Linux, a symlink on ~/Desktop on macOS. Needs no package root and no julia,
 * and puts nothing on screen: the caller reports the exit status. */
#ifdef _WIN32
static int install_app_shortcut(const char *name, const char *target, const char *icon, const char *comment)
{
	char desk[MAXP], lnk[MAXP], dir[MAXP], leaf[MAXP];
	IShellLinkW *sl = NULL;
	IPersistFile *pf = NULL;
	HRESULT hr;
	wchar_t *w;

	if (!file_exists(target) || !desktop_dir(desk, sizeof(desk))) return -1;
	snprintf(dir, sizeof(dir), "%s", target);
	parent_of(dir);

	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl);
	if (FAILED(hr)) { CoUninitialize(); return -1; }

	w = wide(target);   sl->lpVtbl->SetPath(sl, w);              free(w);
	w = wide(dir);      sl->lpVtbl->SetWorkingDirectory(sl, w);  free(w);
	sl->lpVtbl->SetArguments(sl, L"");
	if (comment && *comment) { w = wide(comment); sl->lpVtbl->SetDescription(sl, w); free(w); }
	/* No icon given: the shortcut shows the program's own (the one built into its .exe). */
	if (icon && *icon) { w = wide(icon); sl->lpVtbl->SetIconLocation(sl, w, 0); free(w); }

	hr = sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void **)&pf);
	if (SUCCEEDED(hr)) {
		snprintf(leaf, sizeof(leaf), "%s.lnk", name);
		joinp(lnk, sizeof(lnk), desk, leaf);
		w = wide(lnk);
		hr = pf->lpVtbl->Save(pf, w, TRUE);
		free(w);
		pf->lpVtbl->Release(pf);
	}
	sl->lpVtbl->Release(sl);
	CoUninitialize();
	return SUCCEEDED(hr) ? 0 : -1;
}

#elif defined(__APPLE__)
/* The target is an .app bundle, which carries its own name and icon: a symlink on the Desktop. */
static int install_app_shortcut(const char *name, const char *target, const char *icon, const char *comment)
{
	char desk[MAXP];
	(void)icon; (void)comment;
	if (!dir_exists(target) && !file_exists(target)) return -1;
	snprintf(desk, sizeof(desk), "%s/Desktop/%s.app", home_dir(), name);
	unlink(desk);
	return symlink(target, desk) == 0 ? 0 : -1;
}

#else
static int write_app_desktop_file(const char *path, const char *name, const char *comment, const char *exe,
                                  const char *icon)
{
	FILE *f = fopen(path, "w");
	if (!f) return -1;
	fprintf(f,
	        "[Desktop Entry]\n"
	        "Type=Application\n"
	        "Version=1.0\n"
	        "Name=%s\n"
	        "Comment=%s\n"
	        "Exec=\"%s\" %%F\n"
	        "Icon=%s\n"
	        "Terminal=false\n"
	        "StartupNotify=true\n"
	        "Categories=Graphics;\n",
	        name, comment ? comment : "", exe, (icon && *icon) ? icon : "applications-graphics");
	fclose(f);
	chmod(path, 0755);
	return 0;
}

static int install_app_shortcut(const char *name, const char *target, const char *icon, const char *comment)
{
	char apps[MAXP], entry[MAXP], desk[MAXP];
	if (!file_exists(target)) return -1;
	snprintf(apps, sizeof(apps), "%s/.local/share/applications", home_dir());
	make_dirs(apps);
	snprintf(entry, sizeof(entry), "%s/%s.desktop", apps, name);
	if (write_app_desktop_file(entry, name, comment, target, icon) != 0) return -1;

	snprintf(desk, sizeof(desk), "%s/Desktop", home_dir());
	if (dir_exists(desk)) {
		char d2[MAXP];
		snprintf(d2, sizeof(d2), "%s/%s.desktop", desk, name);
		write_app_desktop_file(d2, name, comment, target, icon);
	}
	return 0;
}
#endif

/* The --shortcut mode: 0 = made, 1 = failed, 2 = bad command line. */
static int shortcut_mode(int argc, char **argv)
{
	const char *name = NULL, *target = NULL, *icon = NULL, *comment = NULL;
	int i;
	for (i = 2; i < argc; i++) {
		if (strncmp(argv[i], "--name=", 7) == 0)           name = argv[i] + 7;
		else if (strncmp(argv[i], "--target=", 9) == 0)    target = argv[i] + 9;
		else if (strncmp(argv[i], "--icon=", 7) == 0)      icon = argv[i] + 7;
		else if (strncmp(argv[i], "--comment=", 10) == 0)  comment = argv[i] + 10;
	}
	if (!name || !*name || !target || !*target) return 2;
	return install_app_shortcut(name, target, icon, comment) == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------------------------- main */

/* Is every file given PostScript (.ps / .eps)? Such a launch opens the PostScript viewer and nothing
 * else: no iGMT window comes, so no iGMT splash either. */
static int ps_only(int n, char **files)
{
	int i;
	if (n < 1) return 0;
	for (i = 0; i < n; i++) {
		const char *e = strrchr(files[i], '.');
		if (!e) return 0;
#ifdef _WIN32
		if (_stricmp(e, ".ps") != 0 && _stricmp(e, ".eps") != 0) return 0;
#else
		if (strcasecmp(e, ".ps") != 0 && strcasecmp(e, ".eps") != 0) return 0;
#endif
	}
	return 1;
}

/* What splash_run does without the picture: return when the viewer's window is up, or when startup
 * died (g_failed, so run() reports it), or after the splash's own 180 s. */
static void wait_quiet(void)
{
	int i;
	for (i = 0; i < 3600; i++) {
		if (file_exists(g_flag)) return;
		if (launch_failed()) { g_failed = 1; return; }
#ifdef _WIN32
		Sleep(50);
#else
		usleep(50000);
#endif
	}
}

static int run(int argc, char **argv)
{
	char root[MAXP], julia[MAXP], bundle_root[MAXP], bundle_julia[MAXP];
	const char *hint_root = NULL, *hint_julia = NULL;
	char **files;
	int nfiles = 0, install = 0, i;

	if (argc > 1 && strcmp(argv[1], "--shortcut") == 0) return shortcut_mode(argc, argv);

	files = (char **)calloc((size_t)argc + 1, sizeof(char *));
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--install-shortcut") == 0)        install = 1;
		else if (strncmp(argv[i], "--root=", 7) == 0)          hint_root = argv[i] + 7;
		else if (strncmp(argv[i], "--julia=", 8) == 0)         hint_julia = argv[i] + 8;
		else                                                   files[nfiles++] = argv[i];
	}

	/* An installer bundle names its own julia and root: they come before ~/.gmt's ini and PATH,
	 * which belong to whatever other Julia setup the machine has. */
	bundle_load(bundle_julia, bundle_root, sizeof(bundle_julia));
	if (!hint_root && bundle_root[0])   hint_root = bundle_root;
	if (!hint_julia && bundle_julia[0]) hint_julia = bundle_julia;

	if (!find_root(root, sizeof(root), hint_root)) {
		message_box("iGMT",
		            "Could not locate InteractiveGMT.\n\n"
		            "Checked the hint passed on the command line, this "
		            "program's own folder, <depot>/dev/InteractiveGMT and "
		            "<depot>/packages/InteractiveGMT/*.\n\n"
		            "Is it added ('] add https://github.com/GenericMappingTools/InteractiveGMT') "
		            "or dev'd in Julia's default environment?");
		return 1;
	}

	if (install) {
		int rc;
		if (!find_julia(julia, sizeof(julia), hint_julia)) julia[0] = 0;
		rc = install_shortcut(root, julia);
		if (rc != 0) message_box("iGMT", "Could not create the desktop shortcut.");
		return rc == 0 ? 0 : 1;
	}

	if (!find_julia(julia, sizeof(julia), hint_julia)) {
		message_box("iGMT",
		            "Could not find julia.\n\n"
		            "Checked ~/.gmt/igmt_launcher.ini, $JULIA_EXE, every directory on PATH, the "
		            "juliaup shim and the usual install roots.\n\n"
		            "Install Julia, put its bin folder on PATH, or set JULIA_EXE to the full path "
		            "of the julia executable.");
		return 1;
	}

	/* Clear the three handshake files BEFORE launching. A stale ready-flag would close the new
	 * splash instantly; a stale status line would caption this run with the last one's phase; and
	 * a stale failure flag would kill this run with the last one's error. */
	ready_flag_path(g_flag, sizeof(g_flag));
	temp_file_path("igmt_status.txt", g_status, sizeof(g_status));
	temp_file_path("igmt_fail.flag", g_fail, sizeof(g_fail));
	delete_file(g_flag);
	delete_file(g_status);
	delete_file(g_fail);

	if (spawn_julia(julia, root, nfiles, files) != 0) {
		message_box("iGMT", "Could not start julia.");
		return 1;
	}

	if (ps_only(nfiles, files)) wait_quiet();   /* PostScript: the viewer alone, no iGMT splash */
	else splash_run(root);   /* returns when the window is up - or when startup died */
	free(files);
	if (g_failed || launch_failed()) {
#ifdef _WIN32
		julia_rollback();       /* the first start on an updated Julia: back to the old one */
#endif
		report_startup_failure(root, julia);
		return 1;
	}
#ifdef _WIN32
	julia_old_remove();         /* the window is up: an updated Julia works, the old one goes */
	watch_julia(julia);         /* ... and stay with it: a crash puts its stack trace on screen */
#endif
	return 0;
}

#ifdef _WIN32
/* WIN32 subsystem: no console window flashes on a double-click. argv comes from the wide
 * command line, converted to UTF-8 so the rest of this file stays platform-neutral. */
int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
	int argc = 0, i, rc;
	LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
	char **argv = (char **)calloc((size_t)argc + 1, sizeof(char *));
	(void)inst; (void)prev; (void)cmdline; (void)show;
	for (i = 0; i < argc; i++) argv[i] = utf8(wargv[i]);
	LocalFree(wargv);
	rc = run(argc, argv);
	return rc;
}
#else
int main(int argc, char **argv) { return run(argc, argv); }
#endif
