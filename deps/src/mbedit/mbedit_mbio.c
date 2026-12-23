/*======================================================================================
 * mbedit_mbio.c -- the ONE loader of MB-System's MBIO library, used by every MB-System tool of the
 * viewer (see mbedit_mbio.h). Plain C.
 *====================================================================================*/

#ifdef _WIN32
#	ifndef WIN32_LEAN_AND_MEAN
#		define WIN32_LEAN_AND_MEAN
#	endif
#	include <windows.h>
#else
#	include <dlfcn.h>
#endif

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "mbedit_mbio.h"

#ifndef MB_ERROR_NO_DATA_LOADED
#	define MB_ERROR_NO_DATA_LOADED -13   /* mb_status.h */
#endif

/* The MBIO entry points, filled by mbedit_mbio_open (see mbedit_mbio.h). */
struct mbedit_mbio_table mbedit_mbio;
static bool mbedit_mbio_ok = false;
static void *mbedit_mbio_handle = NULL;
static char mbedit_mbio_vstring[MB_PATH_MAXLINE] = "";

#ifdef _WIN32
static void *mbedit_dlopen(const char *path, char *msg, int msglen) {
	wchar_t wpath[MB_PATH_MAXLINE];
	if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, MB_PATH_MAXLINE) == 0) {
		snprintf(msg, msglen, "Library path is too long: %s", path);
		return NULL;
	}
	/* A path, not a bare name: let Windows look for MBIO's own dependencies (mbgsf, mbbsio,
	   mbsapi, mb_xdr_win32, ...) in the folder the library sits in. */
	bool is_path = false;
	for (wchar_t *c = wpath; *c; c++) {
		if (*c == L'/')
			*c = L'\\';
		if (*c == L'\\')
			is_path = true;
	}
	HMODULE h = LoadLibraryExW(wpath, NULL, is_path ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
	if (h == NULL)
		snprintf(msg, msglen, "Cannot load %s (Windows error %lu: the library or one of the libraries it needs is missing)",
		         path, (unsigned long)GetLastError());
	return (void *)h;
}
static void *mbedit_dlsym(void *h, const char *name) {
	return (void *)GetProcAddress((HMODULE)h, name);
}
static void mbedit_dlclose(void *h) {
	FreeLibrary((HMODULE)h);
}
#else
static void *mbedit_dlopen(const char *path, char *msg, int msglen) {
	void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (h == NULL)
		snprintf(msg, msglen, "Cannot load %s: %s", path, dlerror());
	return h;
}
static void *mbedit_dlsym(void *h, const char *name) {
	return dlsym(h, name);
}
static void mbedit_dlclose(void *h) {
	dlclose(h);
}
#endif

/* ---- the edit save file always sits beside its swath file --------------------------------
 * MBIO takes the edit save file's path from the swath file's .par (EDITSAVEFILE). Parameter files
 * written by older Windows builds hold paths such as "C:name.esf" or "/../name.esf", which the system
 * resolves against the CURRENT folder -- the one iGMT was started from -- so edits, their .stream and
 * their mbhistory folder were written there. Every tool reaches mb_esf_check and mb_esf_load
 * through this loader, so the two are replaced here, once: a path outside the swath file's folder
 * becomes <swath file>.esf. The tools then record that name in the .par when they save. */
static int (*mbio_esf_check)(int verbose, char *swathfile, char *esffile, int *found, int *error) = NULL;
static int (*mbio_esf_open)(int verbose, const char *program_name, char *esffile, bool load, int output,
                            struct mb_esf_struct *esf, int *error) = NULL;
static int (*mbio_esf_load)(int verbose, const char *program_name, char *swathfile, bool load, int output, char *esffile,
                            struct mb_esf_struct *esf, int *error) = NULL;

static bool file_there(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && (st.st_mode & S_IFMT) != S_IFDIR;
}

/* the absolute folder of `path`, with '/' separators and no trailing one */
static bool folder_of(const char *path, char *dir, size_t size) {
	char tmp[2 * MB_PATH_MAXLINE];
#ifdef _WIN32
	if (_fullpath(tmp, path, sizeof(tmp)) == NULL)
		return false;
	for (char *c = tmp; *c; c++)
		*c = *c == '\\' ? '/' : (char)tolower((unsigned char)*c);
#else
	if (strlen(path) >= sizeof(tmp))
		return false;
	strcpy(tmp, path);
#endif
	char *slash = strrchr(tmp, '/');
	if (slash != NULL)
		*slash = '\0';
	else
		strcpy(tmp, ".");
#ifndef _WIN32
	char *real = realpath(tmp[0] ? tmp : "/", NULL);   /* the folder must exist: a swath file's does */
	if (real == NULL)
		return false;
	const bool fits = strlen(real) < size;
	if (fits)
		strcpy(dir, real);
	free(real);
	return fits;
#else
	if (strlen(tmp) >= size)
		return false;
	strcpy(dir, tmp);
	return true;
#endif
}

static bool copy_file(const char *from, const char *to) {
	FILE *in = fopen(from, "rb");
	if (in == NULL)
		return false;
	FILE *out = fopen(to, "wb");
	bool ok = out != NULL;
	char buf[8192];
	size_t n;
	while (ok && (n = fread(buf, 1, sizeof(buf), in)) > 0)
		ok = fwrite(buf, 1, n, out) == n;
	ok = ok && !ferror(in);
	fclose(in);
	if (out != NULL && fclose(out) != 0)
		ok = false;
	if (!ok && out != NULL)
		remove(to);
	return ok;
}

static int beside_esf_check(int verbose, char *swathfile, char *esffile, int *found, int *error) {
	const int status = mbio_esf_check(verbose, swathfile, esffile, found, error);
	char swathdir[2 * MB_PATH_MAXLINE], esfdir[2 * MB_PATH_MAXLINE];
	if (!folder_of(swathfile, swathdir, sizeof(swathdir)))
		return status;
	if (esffile[0] != '\0' && folder_of(esffile, esfdir, sizeof(esfdir)) && strcmp(swathdir, esfdir) == 0)
		return status;

	char beside[MB_PATH_MAXLINE];
	if (snprintf(beside, sizeof(beside), "%s.esf", swathfile) >= (int)sizeof(beside))
		return status;
	/* edits saved at the other place are brought along, unless there are some here already */
	if (esffile[0] != '\0' && file_there(esffile)) {
		if (file_there(beside))
			fprintf(stderr, "Edit save file %s is used; the one named in the parameter file, %s, is not\n", beside, esffile);
		else if (!copy_file(esffile, beside))
			fprintf(stderr, "Unable to copy the edit save file %s to %s\n", esffile, beside);
	}
	strcpy(esffile, beside);
	*found = file_there(beside);
	return status;
}

static int beside_esf_load(int verbose, const char *program_name, char *swathfile, bool load, int output, char *esffile,
                           struct mb_esf_struct *esf, int *error) {
	char theirs[MB_PATH_MAXLINE] = "", ours[MB_PATH_MAXLINE] = "";
	int found = 0, check_error = MB_ERROR_NO_ERROR;
	mbio_esf_check(verbose, swathfile, theirs, &found, &check_error);
	beside_esf_check(verbose, swathfile, ours, &found, &check_error);
	if (strcmp(theirs, ours) == 0)
		return mbio_esf_load(verbose, program_name, swathfile, load, output, esffile, esf, error);

	/* mb_esf_load on the path beside the swath file */
	memset(esf, 0, sizeof(*esf));
	strcpy(esffile, ours);
	if ((load && found) || output != MBP_ESF_NOWRITE)
		return mbio_esf_open(verbose, program_name, esffile, load, output, esf, error);
	*error = MB_ERROR_NO_DATA_LOADED;
	return MB_FAILURE;
}

int mbedit_mbio_open(const char *path, char *msg, int msglen) {
	if (msg && msglen > 0)
		msg[0] = '\0';
	if (mbedit_mbio_ok)
		return 1;
	if (path == NULL || path[0] == '\0') {
		snprintf(msg, msglen, "No MB-System MBIO library was given");
		return 0;
	}
	void *h = mbedit_dlopen(path, msg, msglen);
	if (h == NULL)
		return 0;

	struct mbedit_mbio_table t;
	memset(&t, 0, sizeof(t));
	struct {
		void **slot;
		const char *name;
	} syms[] = {
		{(void **)&t.version, "mb_version"},
		{(void **)&t.defaults, "mb_defaults"},
		{(void **)&t.uselockfiles, "mb_uselockfiles"},
		{(void **)&t.read_init, "mb_read_init"},
		{(void **)&t.close, "mb_close"},
		{(void **)&t.get_all, "mb_get_all"},
		{(void **)&t.get_format, "mb_get_format"},
		{(void **)&t.register_array, "mb_register_array"},
		{(void **)&t.memory_list, "mb_memory_list"},
		{(void **)&t.error, "mb_error"},
		{(void **)&t.get_time, "mb_get_time"},
		{(void **)&t.extract_nav, "mb_extract_nav"},
		{(void **)&t.sensorhead, "mb_sensorhead"},
		{(void **)&t.detects, "mb_detects"},
		{(void **)&t.pulses, "mb_pulses"},
		{(void **)&t.double_compare, "mb_double_compare"},
		{(void **)&t.pr_lockswathfile, "mb_pr_lockswathfile"},
		{(void **)&t.pr_unlockswathfile, "mb_pr_unlockswathfile"},
		{(void **)&t.pr_lockinfo, "mb_pr_lockinfo"},
		{(void **)&t.pr_update_format, "mb_pr_update_format"},
		{(void **)&t.pr_update_edit, "mb_pr_update_edit"},
		{(void **)&t.esf_load, "mb_esf_load"},
		{(void **)&t.esf_apply, "mb_esf_apply"},
		{(void **)&t.esf_save, "mb_esf_save"},
		{(void **)&t.ess_save, "mb_ess_save"},
		{(void **)&t.esf_close, "mb_esf_close"},
		{(void **)&t.datalist_open, "mb_datalist_open"},
		{(void **)&t.datalist_read2, "mb_datalist_read2"},
		{(void **)&t.datalist_close, "mb_datalist_close"},
	};
	for (size_t i = 0; i < sizeof(syms) / sizeof(syms[0]); i++) {
		*syms[i].slot = mbedit_dlsym(h, syms[i].name);
		if (*syms[i].slot == NULL) {
			snprintf(msg, msglen, "%s is not a usable MB-System 5.8 MBIO library: it does not export %s", path, syms[i].name);
			mbedit_dlclose(h);
			return 0;
		}
	}

	/* struct mb_esf_struct is filled BY the library, and the function signatures above are
	   called as declared, so the library must be of the series the headers mbedit_mbio.h was
	   copied from: 5.8.x. Every MB tool loads MBIO through here. */
	char vstring[MB_PATH_MAXLINE] = "";
	int vid = 0, vmajor = 0, vminor = 0, varchive = 0, verror = MB_ERROR_NO_ERROR;
	t.version(0, vstring, &vid, &vmajor, &vminor, &varchive, &verror);
	if (vmajor != 5 || vminor != 8) {
		snprintf(msg, msglen, "%s is MB-System %s; MB-System 5.8.x is needed", path, vstring);
		mbedit_dlclose(h);
		return 0;
	}

	*(void **)&mbio_esf_check = mbedit_dlsym(h, "mb_esf_check");
	*(void **)&mbio_esf_open = mbedit_dlsym(h, "mb_esf_open");
	if (mbio_esf_check == NULL || mbio_esf_open == NULL) {
		snprintf(msg, msglen, "%s is not a usable MB-System 5.8 MBIO library: it does not export mb_esf_check and mb_esf_open", path);
		mbedit_dlclose(h);
		return 0;
	}
	mbio_esf_load = t.esf_load;
	t.esf_load = beside_esf_load;

	mbedit_mbio = t;
	mbedit_mbio_handle = h;
	snprintf(mbedit_mbio_vstring, sizeof(mbedit_mbio_vstring), "%s", vstring);
	mbedit_mbio_ok = true;
	return 1;
}

int mbedit_mbio_loaded(void) {
	return mbedit_mbio_ok ? 1 : 0;
}

const char *mbedit_mbio_version(void) {
	return mbedit_mbio_vstring;
}

void *mbedit_mbio_symbol(const char *name) {
	if (mbedit_mbio_handle != NULL && strcmp(name, "mb_esf_check") == 0)
		return (void *)beside_esf_check;
	if (mbedit_mbio_handle != NULL && strcmp(name, "mb_esf_load") == 0)
		return (void *)beside_esf_load;
	return mbedit_mbio_handle ? mbedit_dlsym(mbedit_mbio_handle, name) : NULL;
}

/* mbedit_callbacks.c do_parse_datalist, for the tools that take a datalist */
void mbedit_parse_datalist(char *file, int form, void (*add)(void *ctx, const char *path, int format), void *ctx) {
	int format = 0;

	/* try to resolve format if necessary */
	if (form == 0)
	{
		char fileroot[MB_PATH_MAXLINE] = "";
		int gerror = MB_ERROR_NO_ERROR;
		mb_get_format(0, file, fileroot, &format, &gerror);
	}
	else
		format = form;

	/* read in a single file */
	if (format > 0) {
		add(ctx, file, format);
	} else if (format == -1) {
		/* read in datalist if forma = -1 */
		const int verbose = 0;
		void *datalist;
		int error = MB_ERROR_NO_ERROR;
		const int datalist_status = mb_datalist_open(verbose, &datalist, file, MB_DATALIST_LOOK_NO, &error);
		if (datalist_status == MB_SUCCESS) {
			bool done = false;
			double weight;
			int filestatus;
			int fileformat;
			char fileraw[MB_PATH_MAXLINE];
			char fileprocessed[MB_PATH_MAXLINE];
			char dfile[MB_PATH_MAXLINE];
			while (!done) {
				if ((/* datalist_status = */ mb_datalist_read2(verbose, datalist, &filestatus, fileraw, fileprocessed, dfile,
				                                         &fileformat, &weight, &error)) == MB_SUCCESS) {
					add(ctx, fileraw, fileformat);
				} else {
					/* datalist_status = */ mb_datalist_close(verbose, &datalist, &error);
					done = true;
				}
			}
		}
	}
}
