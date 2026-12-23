// ============================================================================
//  mbvt_mbio.cpp -- the MBIO entry points the sound velocity tool adds to the swath editor's
//  run-time table (see mbvt_mbio.h). MB-System 5.8 or later.
// ============================================================================

/* Dl_info / dladdr are GNU extensions: _GNU_SOURCE must precede the FIRST system header */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#	define _GNU_SOURCE
#endif

#include <cmath>
#include <cstdio>

#ifdef _WIN32
#	ifndef WIN32_LEAN_AND_MEAN
#		define WIN32_LEAN_AND_MEAN
#	endif
#	ifndef NOMINMAX
#		define NOMINMAX
#	endif
#	include <windows.h>
#else
#	include <dlfcn.h>
#endif

#include "mbvt_mbio.h"

extern "C" int mbedit_mbio_loaded(void);

mbvt_mbio_table mbvt_mbio;
static bool s_open = false;

// The library that holds the swath editor's table (it is loaded: this only hands back its handle)
static void *mbioModule() {
#ifdef _WIN32
	HMODULE h = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                        reinterpret_cast<LPCWSTR>(mbedit_mbio.get_all), &h))
		return nullptr;
	return h;
#else
	Dl_info info;
	if (dladdr(reinterpret_cast<void *>(mbedit_mbio.get_all), &info) == 0 || !info.dli_fname)
		return nullptr;
	return dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD);
#endif
}

static void *mbioSymbol(void *h, const char *name) {
#ifdef _WIN32
	return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(h), name));
#else
	return dlsym(h, name);
#endif
}

bool mbvt_mbio_open(char *msg, int msglen) {
	if (s_open)
		return true;
	void *h = mbedit_mbio_loaded() ? mbioModule() : nullptr;
	if (!h) {
		snprintf(msg, msglen, "The MB-System MBIO library is not loaded");
		return false;
	}
	mbvt_mbio_table t{};
	struct {
		void **slot;
		const char *name;
	} syms[] = {
		{(void **)&t.format_source, "mb_format_source"},
		{(void **)&t.extract_svp, "mb_extract_svp"},
		{(void **)&t.get_date, "mb_get_date"},
		{(void **)&t.ttimes, "mb_ttimes"},
		{(void **)&t.xyz_to_takeoff, "mb_xyz_to_takeoff"},
		{(void **)&t.rt_init, "mb_rt_init"},
		{(void **)&t.rt_deall, "mb_rt_deall"},
		{(void **)&t.pr_get_svp, "mb_pr_get_svp"},
		{(void **)&t.pr_update_svp, "mb_pr_update_svp"},
		{(void **)&t.pr_get_static, "mb_pr_get_static"},
		{(void **)&t.pr_update_static, "mb_pr_update_static"},
		{(void **)&t.user_host_date, "mb_user_host_date"},
		{(void **)&t.format_flags, "mb_format_flags"},
		{(void **)&t.rt, "mb_rt"},
	};
	for (auto &s : syms) {
		*s.slot = mbioSymbol(h, s.name);
		if (!*s.slot) {
			snprintf(msg, msglen, "The MB-System MBIO library does not export %s, which mbvelocitytool needs", s.name);
			return false;
		}
	}
	mbvt_mbio = t;
	s_open = true;
	return true;
}

int mbvt_rt(int verbose, void *modelptr, double source_depth, double source_angle, double end_time, int ssv_mode,
            double surface_vel, double null_angle, int nplot_max, int *nplot, double *xplot, double *zplot, double *tplot,
            double *x, double *z, double *travel_time, int *ray_stat, int *error) {
	// mb_rt() never returns for a NaN travel time (its end test is tt_left <= 0) unless the ray leaves the
	// profile, and some files have them, as formats that need a surface sound speed the file lacks. A
	// ray that cannot be traced is a failed one, which the tool counts.
	if (!std::isfinite(source_depth) || !std::isfinite(source_angle) || !std::isfinite(end_time)) {
		*error = MB_ERROR_BAD_PARAMETER;
		return MB_FAILURE;
	}
	return mbvt_mbio.rt(verbose, modelptr, source_depth, source_angle, end_time, ssv_mode, surface_vel, null_angle, nplot_max,
	                    nplot, xplot, zplot, tplot, x, z, travel_time, ray_stat, error);
}
