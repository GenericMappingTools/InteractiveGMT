// ============================================================================
//  mbevq_mbio.cpp -- the MBIO and MBaux functions libmbview, mbeditviz-qt and mbgrdviz-qt call (renamed in
//  mbevq_names.h), each forwarded to the library loaded at run time: MBIO as the swath editor loaded it
//  (mbedit_mbio.c), MBaux from beside it. The prototypes are MB-System's own headers' (mbio/), so a forwarder
//  that does not match one does not compile.
// ============================================================================

#include <cstdio>
#include <string>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN   /* winsock.h would clash with the winsock2.h mb_define.h brings */
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include "mb_define.h"
#include "mb_status.h"
#include "mb_process.h"
#include "mb_aux.h"
extern "C" {   // a C header with no linkage block of its own
#include "mbsys_singlebeam.h"
}
extern "C" void *mbedit_mbio_symbol(const char *name);

namespace {
template <class F> F sym(F &slot, const char *name) {
	if (!slot)
		slot = reinterpret_cast<F>(mbedit_mbio_symbol(name));
	return slot;
}

// MBaux: the MBIO library's own file name with "mbio" made "mbaux" (mbio.dll, libmbio.so.0, libmbio.dylib), in
// its folder -- where every MB-System build puts it. Loaded once, the first time it is asked for.
void *auxHandle() {
	static void *h = nullptr;
	static bool tried = false;
	if (tried)
		return h;
	void *anchor = mbedit_mbio_symbol("mb_read_init");
	if (!anchor)
		return nullptr;   // MBIO not loaded yet: ask again later
	tried = true;
#ifdef _WIN32
	HMODULE m = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                        static_cast<LPCWSTR>(anchor), &m))
		return nullptr;
	wchar_t buf[32768];
	const DWORD n = GetModuleFileNameW(m, buf, DWORD(sizeof(buf) / sizeof(buf[0])));
	if (n == 0 || n >= sizeof(buf) / sizeof(buf[0]))
		return nullptr;
	std::wstring path(buf, n);
	const size_t slash = path.find_last_of(L"\\/");
	const size_t at = path.rfind(L"mbio");
	if (at == std::wstring::npos || (slash != std::wstring::npos && at < slash))
		return nullptr;
	path.replace(at, 4, L"mbaux");
	h = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
#else
	Dl_info info;
	if (!dladdr(anchor, &info) || !info.dli_fname)
		return nullptr;
	std::string path = info.dli_fname;
	const size_t slash = path.find_last_of('/');
	const size_t at = path.rfind("mbio");
	if (at == std::string::npos || (slash != std::string::npos && at < slash))
		return nullptr;
	path.replace(at, 4, "mbaux");
	h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
	return h;
}

void *auxSymbol(const char *name) {
	void *h = auxHandle();
	if (!h)
		return nullptr;
#ifdef _WIN32
	return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(h), name));
#else
	return dlsym(h, name);
#endif
}

template <class F> F auxsym(F &slot, const char *name) {
	if (!slot)
		slot = reinterpret_cast<F>(auxSymbol(name));
	return slot;
}
}

// the MBIO entry points only mbnavedit calls; false with the first missing one named in msg
extern "C" int mbevq_mbnavedit_check(char *msg, int msglen) {
	static const char *const io[] = {"mb_format_source", "mb_pr_update_format", "mb_pr_update_nav", "mb_user_host_date"};
	for (const char *n : io)
		if (!mbedit_mbio_symbol(n)) {
			snprintf(msg, msglen, "The MB-System MBIO library does not export %s, which mbnavedit needs", n);
			return 0;
		}
	for (const char *n : {"lsqup", "chebyu", "lspeig"})
		if (!auxSymbol(n)) {
			snprintf(msg, msglen, "The MB-System MBaux library (mbaux, beside the MBIO library) could not be loaded "
			                      "or does not export %s, which mbnavedit's navigation model needs", n);
			return 0;
		}
	return 1;
}

// the MBIO and MBaux entry points only mbnavadjust calls; false with the first missing one named in msg
extern "C" int mbevq_mbnavadjust_check(char *msg, int msglen) {
	static const char *const io[] = {"mb_user_host_date"};
	for (const char *n : io)
		if (!mbedit_mbio_symbol(n)) {
			snprintf(msg, msglen, "The MB-System MBIO library does not export %s, which mbnavadjust needs", n);
			return 0;
		}
	if (!auxHandle()) {
		snprintf(msg, msglen, "The MB-System MBaux library (mbaux, beside the MBIO library) could not be loaded; "
		                      "mbnavadjust needs it");
		return 0;
	}
	return 1;
}

// mbgrdviz's MBaux entry points, and the MBIO ones only it calls; false with the first missing one named in msg
extern "C" int mbevq_mbaux_check(char *msg, int msglen) {
	static const char *const io[] = {"mb_user_host_date", "mb_datalist_read3", "mb_get_fnv", "mb_segynumber",
	                                 "mb_day_name", "mb_month_name"};
	static const char *const aux[] = {"mb_read_gmt_grd", "mb_gis_init", "mb_gis_deall", "mb_gis_addlayer",
	                                  "mb_gis_addfeature", "mb_gis_read", "mb_gis_write", "mb_gis_shapefile_type",
	                                  "mb_gis_import_shapefile", "mb_gis_export_shapefile"};
	for (const char *n : io)
		if (!mbedit_mbio_symbol(n)) {
			snprintf(msg, msglen, "The MB-System MBIO library does not export %s, which mbgrdviz needs", n);
			return 0;
		}
	if (!auxHandle()) {
		snprintf(msg, msglen, "The MB-System MBaux library (mbaux, beside the MBIO library) could not be loaded; "
		                      "mbgrdviz needs it to read grids");
		return 0;
	}
	for (const char *n : aux)
		if (!auxSymbol(n)) {
			snprintf(msg, msglen, "The MB-System MBaux library does not export %s, which mbgrdviz needs", n);
			return 0;
		}
	return 1;
}

// every entry point, looked up once; false with the first missing one named in msg
extern "C" int mbevq_mbio_check(char *msg, int msglen) {
	static const char *const names[] = {"mb_close", "mb_coor_scale", "mb_datalist_close", "mb_datalist_open", "mb_datalist_read2", "mb_defaults", "mb_error", "mb_esf_apply", "mb_esf_close", "mb_esf_load", "mb_esf_open", "mb_esf_save", "mb_ess_save", "mb_extract_nav", "mb_freed", "mb_get_all", "mb_get_binary_double", "mb_get_binary_float", "mb_get_date", "mb_get_fbt", "mb_get_format", "mb_get_info", "mb_get_shortest_path", "mb_linear_interp", "mb_linear_interp_heading", "mb_lonflip", "mb_mallocd", "mb_mbview_defaults", "mb_memory_clear", "mb_platform_math_attitude_offset_corrected_by_nav", "mb_platform_math_attitude_rotate_beam", "mb_pr_lockinfo", "mb_pr_lockswathfile", "mb_pr_readpar", "mb_pr_update_edit", "mb_pr_unlockswathfile", "mb_pr_writepar", "mb_proj_forward", "mb_proj_free", "mb_proj_init", "mb_proj_inverse", "mb_read_init", "mb_reallocd", "mb_register_array", "mb_sensorhead", "mb_sonartype", "mb_swathbounds", "mb_uselockfiles", "mb_beamwidths", "mbsys_singlebeam_swathbounds", };
	for (const char *n : names)
		if (!mbedit_mbio_symbol(n)) {
			snprintf(msg, msglen, "The MB-System MBIO library does not export %s, which mbeditviz needs", n);
			return 0;
		}
	return 1;
}

extern "C" {
int mbevq_close(int verbose, void **mbio_ptr, int *error) {
	static decltype(&mbevq_close) f = nullptr;
	return sym(f, "mb_close")(verbose, mbio_ptr, error);
}
int mbevq_coor_scale(int verbose, double latitude, double *mtodeglon, double *mtodeglat) {
	static decltype(&mbevq_coor_scale) f = nullptr;
	return sym(f, "mb_coor_scale")(verbose, latitude, mtodeglon, mtodeglat);
}
int mbevq_datalist_close(int verbose, void **datalist_ptr, int *error) {
	static decltype(&mbevq_datalist_close) f = nullptr;
	return sym(f, "mb_datalist_close")(verbose, datalist_ptr, error);
}
int mbevq_datalist_open(int verbose, void **datalist_ptr, char *path, int look_processed, int *error) {
	static decltype(&mbevq_datalist_open) f = nullptr;
	return sym(f, "mb_datalist_open")(verbose, datalist_ptr, path, look_processed, error);
}
int mbevq_datalist_read2(int verbose, void *datalist_ptr, int *pstatus, char *path, char *ppath, char *dpath, int *format, double *weight, int *error) {
	static decltype(&mbevq_datalist_read2) f = nullptr;
	return sym(f, "mb_datalist_read2")(verbose, datalist_ptr, pstatus, path, ppath, dpath, format, weight, error);
}
int mbevq_defaults(int verbose, int *format, int *pings, int *lonflip, double bounds[4], int *btime_i, int *etime_i, double *speedmin, double *timegap) {
	static decltype(&mbevq_defaults) f = nullptr;
	return sym(f, "mb_defaults")(verbose, format, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap);
}
int mbevq_error(int verbose, int error, char **message) {
	static decltype(&mbevq_error) f = nullptr;
	return sym(f, "mb_error")(verbose, error, message);
}
int mbevq_esf_apply(int verbose, struct mb_esf_struct *esf, double time_d, int pingmultiplicity, int nbath, char *beamflag, int *error) {
	static decltype(&mbevq_esf_apply) f = nullptr;
	return sym(f, "mb_esf_apply")(verbose, esf, time_d, pingmultiplicity, nbath, beamflag, error);
}
int mbevq_esf_close(int verbose, struct mb_esf_struct *esf, int *error) {
	static decltype(&mbevq_esf_close) f = nullptr;
	return sym(f, "mb_esf_close")(verbose, esf, error);
}
int mbevq_esf_load(int verbose, const char *program_name, char *swathfile, bool load, int output, char *esffile, struct mb_esf_struct *esf, int *error) {
	static decltype(&mbevq_esf_load) f = nullptr;
	return sym(f, "mb_esf_load")(verbose, program_name, swathfile, load, output, esffile, esf, error);
}
int mbevq_esf_open(int verbose, const char *program_name, char *esffile, bool load, int output, struct mb_esf_struct *esf, int *error) {
	static decltype(&mbevq_esf_open) f = nullptr;
	return sym(f, "mb_esf_open")(verbose, program_name, esffile, load, output, esf, error);
}
int mbevq_esf_save(int verbose, struct mb_esf_struct *esf, double time_d, int beam, int action, int *error) {
	static decltype(&mbevq_esf_save) f = nullptr;
	return sym(f, "mb_esf_save")(verbose, esf, time_d, beam, action, error);
}
int mbevq_ess_save(int verbose, struct mb_esf_struct *esf, double time_d, int beam, int action, int *error) {
	static decltype(&mbevq_ess_save) f = nullptr;
	return sym(f, "mb_ess_save")(verbose, esf, time_d, beam, action, error);
}
int mbevq_extract_nav(int verbose, void *mbio_ptr, void *store_ptr, int *kind, int time_i[7], double *time_d, double *navlon, double *navlat, double *speed, double *heading, double *draft, double *roll, double *pitch, double *heave, int *error) {
	static decltype(&mbevq_extract_nav) f = nullptr;
	return sym(f, "mb_extract_nav")(verbose, mbio_ptr, store_ptr, kind, time_i, time_d, navlon, navlat, speed, heading, draft, roll, pitch, heave, error);
}
int mbevq_freed(int verbose, const char *sourcefile, int sourceline, void **ptr, int *error) {
	static decltype(&mbevq_freed) f = nullptr;
	return sym(f, "mb_freed")(verbose, sourcefile, sourceline, ptr, error);
}
int mbevq_get_all(int verbose, void *mbio_ptr, void **store_ptr, int *kind, int time_i[7], double *time_d, double *navlon, double *navlat, double *speed, double *heading, double *distance, double *altitude, double *sensordepth, int *nbath, int *namp, int *nss, char *beamflag, double *bath, double *amp, double *bathacrosstrack, double *bathalongtrack, double *ss, double *ssacrosstrack, double *ssalongtrack, char *comment, int *error) {
	static decltype(&mbevq_get_all) f = nullptr;
	return sym(f, "mb_get_all")(verbose, mbio_ptr, store_ptr, kind, time_i, time_d, navlon, navlat, speed, heading, distance, altitude, sensordepth, nbath, namp, nss, beamflag, bath, amp, bathacrosstrack, bathalongtrack, ss, ssacrosstrack, ssalongtrack, comment, error);
}
int mbevq_get_binary_double(bool swapped, void *buffer, const void *ptr) {
	static decltype(&mbevq_get_binary_double) f = nullptr;
	return sym(f, "mb_get_binary_double")(swapped, buffer, ptr);
}
int mbevq_get_binary_float(bool swapped, void *buffer, const void *ptr) {
	static decltype(&mbevq_get_binary_float) f = nullptr;
	return sym(f, "mb_get_binary_float")(swapped, buffer, ptr);
}
int mbevq_get_date(int verbose, double time_d, int time_i[7]) {
	static decltype(&mbevq_get_date) f = nullptr;
	return sym(f, "mb_get_date")(verbose, time_d, time_i);
}
int mbevq_get_fbt(int verbose, char *file, int *format, int *error) {
	static decltype(&mbevq_get_fbt) f = nullptr;
	return sym(f, "mb_get_fbt")(verbose, file, format, error);
}
int mbevq_get_format(int verbose, char *filename, char *fileroot, int *format, int *error) {
	static decltype(&mbevq_get_format) f = nullptr;
	return sym(f, "mb_get_format")(verbose, filename, fileroot, format, error);
}
int mbevq_get_info(int verbose, char *file, struct mb_info_struct *mb_info, int lonflip, int *error) {
	static decltype(&mbevq_get_info) f = nullptr;
	return sym(f, "mb_get_info")(verbose, file, mb_info, lonflip, error);
}
int mbevq_get_shortest_path(int verbose, char *path, int *error) {
	static decltype(&mbevq_get_shortest_path) f = nullptr;
	return sym(f, "mb_get_shortest_path")(verbose, path, error);
}
int mbevq_linear_interp(int verbose, const double *xa, const double *ya, int n, double x, double *y, int *i, int *error) {
	static decltype(&mbevq_linear_interp) f = nullptr;
	return sym(f, "mb_linear_interp")(verbose, xa, ya, n, x, y, i, error);
}
int mbevq_linear_interp_heading(int verbose, const double *xa, const double *ya, int n, double x, double *y, int *i, int *error) {
	static decltype(&mbevq_linear_interp_heading) f = nullptr;
	return sym(f, "mb_linear_interp_heading")(verbose, xa, ya, n, x, y, i, error);
}
int mbevq_lonflip(int verbose, int *lonflip) {
	static decltype(&mbevq_lonflip) f = nullptr;
	return sym(f, "mb_lonflip")(verbose, lonflip);
}
int mbevq_mallocd(int verbose, const char *sourcefile, int sourceline, size_t size, void **ptr, int *error) {
	static decltype(&mbevq_mallocd) f = nullptr;
	return sym(f, "mb_mallocd")(verbose, sourcefile, sourceline, size, ptr, error);
}
int mbevq_mbview_defaults(int verbose, int *primary_colortable, int *primary_colortable_mode, int *primary_shade_mode, int *slope_colortable, int *slope_colortable_mode, int *secondary_colortable, int *secondary_colortable_mode, double *illuminate_magnitude, double *illuminate_elevation, double *illuminate_azimuth, double *slope_magnitude) {
	static decltype(&mbevq_mbview_defaults) f = nullptr;
	return sym(f, "mb_mbview_defaults")(verbose, primary_colortable, primary_colortable_mode, primary_shade_mode, slope_colortable, slope_colortable_mode, secondary_colortable, secondary_colortable_mode, illuminate_magnitude, illuminate_elevation, illuminate_azimuth, slope_magnitude);
}
int mbevq_memory_clear(int verbose, int *error) {
	static decltype(&mbevq_memory_clear) f = nullptr;
	return sym(f, "mb_memory_clear")(verbose, error);
}
int mbevq_platform_math_attitude_offset_corrected_by_nav(int verbose, double prev_attitude_roll, double prev_attitude_pitch, double prev_attitude_heading, double target_offset_to_source_roll, double target_offset_to_source_pitch, double target_offset_to_source_heading, double new_attitude_roll, double new_attitude_pitch, double new_attitude_heading, double *corrected_offset_roll, double *corrected_offset_pitch, double *corrected_offset_heading, int *error) {
	static decltype(&mbevq_platform_math_attitude_offset_corrected_by_nav) f = nullptr;
	return sym(f, "mb_platform_math_attitude_offset_corrected_by_nav")(verbose, prev_attitude_roll, prev_attitude_pitch, prev_attitude_heading, target_offset_to_source_roll, target_offset_to_source_pitch, target_offset_to_source_heading, new_attitude_roll, new_attitude_pitch, new_attitude_heading, corrected_offset_roll, corrected_offset_pitch, corrected_offset_heading, error);
}
int mbevq_platform_math_attitude_rotate_beam(int verbose, double beam_acrosstrack, double beam_alongtrack, double beam_bath, double attitude_roll, double attitude_pitch, double attitude_heading, double *newbeam_easting, double *newbeam_northing, double *newbeam_bath, int *error) {
	static decltype(&mbevq_platform_math_attitude_rotate_beam) f = nullptr;
	return sym(f, "mb_platform_math_attitude_rotate_beam")(verbose, beam_acrosstrack, beam_alongtrack, beam_bath, attitude_roll, attitude_pitch, attitude_heading, newbeam_easting, newbeam_northing, newbeam_bath, error);
}
int mbevq_pr_lockinfo(int verbose, const char *file, bool *locked, int *purpose, char *program, char *user, char *cpu, char *date, int *error) {
	static decltype(&mbevq_pr_lockinfo) f = nullptr;
	return sym(f, "mb_pr_lockinfo")(verbose, file, locked, purpose, program, user, cpu, date, error);
}
int mbevq_pr_lockswathfile(int verbose, const char *file, int purpose, const char *program_name, int *error) {
	static decltype(&mbevq_pr_lockswathfile) f = nullptr;
	return sym(f, "mb_pr_lockswathfile")(verbose, file, purpose, program_name, error);
}
int mbevq_pr_readpar(int verbose, char *file, int lookforfiles, struct mb_process_struct *process, int *error) {
	static decltype(&mbevq_pr_readpar) f = nullptr;
	return sym(f, "mb_pr_readpar")(verbose, file, lookforfiles, process, error);
}
int mbevq_pr_update_edit(int verbose, char *file, int mbp_edit_mode, char *mbp_editfile, int *error) {
	static decltype(&mbevq_pr_update_edit) f = nullptr;
	return sym(f, "mb_pr_update_edit")(verbose, file, mbp_edit_mode, mbp_editfile, error);
}
int mbevq_pr_unlockswathfile(int verbose, const char *file, int purpose, const char *program_name, int *error) {
	static decltype(&mbevq_pr_unlockswathfile) f = nullptr;
	return sym(f, "mb_pr_unlockswathfile")(verbose, file, purpose, program_name, error);
}
int mbevq_pr_writepar(int verbose, char *file, struct mb_process_struct *process, int *error) {
	static decltype(&mbevq_pr_writepar) f = nullptr;
	return sym(f, "mb_pr_writepar")(verbose, file, process, error);
}
int mbevq_proj_forward(int verbose, void *pjptr, double lon, double lat, double *easting, double *northing, int *error) {
	static decltype(&mbevq_proj_forward) f = nullptr;
	return sym(f, "mb_proj_forward")(verbose, pjptr, lon, lat, easting, northing, error);
}
int mbevq_proj_free(int verbose, void **pjptr, int *error) {
	static decltype(&mbevq_proj_free) f = nullptr;
	return sym(f, "mb_proj_free")(verbose, pjptr, error);
}
int mbevq_proj_init(int verbose, char *projection, void **pjptr, int *error) {
	static decltype(&mbevq_proj_init) f = nullptr;
	return sym(f, "mb_proj_init")(verbose, projection, pjptr, error);
}
int mbevq_proj_inverse(int verbose, void *pjptr, double easting, double northing, double *lon, double *lat, int *error) {
	static decltype(&mbevq_proj_inverse) f = nullptr;
	return sym(f, "mb_proj_inverse")(verbose, pjptr, easting, northing, lon, lat, error);
}
int mbevq_read_init(int verbose, char *file, int format, int pings, int lonflip, double bounds[4], int btime_i[7], int etime_i[7], double speedmin, double timegap, void **mbio_ptr, double *btime_d, double *etime_d, int *beams_bath, int *beams_amp, int *pixels_ss, int *error) {
	static decltype(&mbevq_read_init) f = nullptr;
	return sym(f, "mb_read_init")(verbose, file, format, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap, mbio_ptr, btime_d, etime_d, beams_bath, beams_amp, pixels_ss, error);
}
int mbevq_reallocd(int verbose, const char *sourcefile, int sourceline, size_t size, void **ptr, int *error) {
	static decltype(&mbevq_reallocd) f = nullptr;
	return sym(f, "mb_reallocd")(verbose, sourcefile, sourceline, size, ptr, error);
}
int mbevq_register_array(int verbose, void *mbio_ptr, int type, size_t size, void **handle, int *error) {
	static decltype(&mbevq_register_array) f = nullptr;
	return sym(f, "mb_register_array")(verbose, mbio_ptr, type, size, handle, error);
}
int mbevq_sensorhead(int verbose, void *mbio_ptr, void *store_ptr, int *sensorhead, int *error) {
	static decltype(&mbevq_sensorhead) f = nullptr;
	return sym(f, "mb_sensorhead")(verbose, mbio_ptr, store_ptr, sensorhead, error);
}
int mbevq_sonartype(int verbose, void *mbio_ptr, void *store_ptr, int *sonartype, int *error) {
	static decltype(&mbevq_sonartype) f = nullptr;
	return sym(f, "mb_sonartype")(verbose, mbio_ptr, store_ptr, sonartype, error);
}
int mbevq_swathbounds(int verbose, int checkgood, int nbath, int nss, char *beamflag, double *bathacrosstrack, double *ss, double *ssacrosstrack, int *ibeamport, int *ibeamcntr, int *ibeamstbd, int *ipixelport, int *ipixelcntr, int *ipixelstbd, int *error) {
	static decltype(&mbevq_swathbounds) f = nullptr;
	return sym(f, "mb_swathbounds")(verbose, checkgood, nbath, nss, beamflag, bathacrosstrack, ss, ssacrosstrack, ibeamport, ibeamcntr, ibeamstbd, ipixelport, ipixelcntr, ipixelstbd, error);
}
int mbevq_uselockfiles(int verbose, bool *uselockfiles) {
	static decltype(&mbevq_uselockfiles) f = nullptr;
	return sym(f, "mb_uselockfiles")(verbose, uselockfiles);
}
int mbevq_beamwidths(int verbose, void *mbio_ptr, double *beamwidth_xtrack, double *beamwidth_ltrack, int *error) {
	static decltype(&mbevq_beamwidths) f = nullptr;
	return sym(f, "mb_beamwidths")(verbose, mbio_ptr, beamwidth_xtrack, beamwidth_ltrack, error);
}
int mbevq_sys_singlebeam_swathbounds(int verbose, void *mbio_ptr, void *store_ptr, int *kind, double *portlon, double *portlat, double *stbdlon, double *stbdlat, int *error) {
	static decltype(&mbevq_sys_singlebeam_swathbounds) f = nullptr;
	return sym(f, "mbsys_singlebeam_swathbounds")(verbose, mbio_ptr, store_ptr, kind, portlon, portlat, stbdlon, stbdlat, error);
}

/* mbnavedit: MBIO */
int mbevq_format_source(int verbose, int *format, int *platform_source, int *nav_source, int *sensordepth_source,
                        int *heading_source, int *attitude_source, int *svp_source, int *error) {
	static decltype(&mbevq_format_source) f = nullptr;
	return sym(f, "mb_format_source")(verbose, format, platform_source, nav_source, sensordepth_source, heading_source,
	                                  attitude_source, svp_source, error);
}
int mbevq_pr_update_format(int verbose, char *file, int mbp_format_specified, int mbp_format, int *error) {
	static decltype(&mbevq_pr_update_format) f = nullptr;
	return sym(f, "mb_pr_update_format")(verbose, file, mbp_format_specified, mbp_format, error);
}
int mbevq_pr_update_nav(int verbose, char *file, int mbp_nav_mode, char *mbp_navfile, int mbp_nav_format,
                        int mbp_nav_heading, int mbp_nav_speed, int mbp_nav_draft, int mbp_nav_attitude,
                        int mbp_nav_algorithm, double mbp_nav_timeshift, int *error) {
	static decltype(&mbevq_pr_update_nav) f = nullptr;
	return sym(f, "mb_pr_update_nav")(verbose, file, mbp_nav_mode, mbp_navfile, mbp_nav_format, mbp_nav_heading,
	                                  mbp_nav_speed, mbp_nav_draft, mbp_nav_attitude, mbp_nav_algorithm,
	                                  mbp_nav_timeshift, error);
}

/* mbnavedit: MBaux (the navigation model's least squares) */
void mbevq_lsqup(const double *a, const int *ia, const int *nia, int nnz, int nc, int nr, double *x, double *dx,
                 const double *d, int nfix, const int *ifix, const double *fix, int ncycle, const double *sigma) {
	static decltype(&mbevq_lsqup) f = nullptr;
	auxsym(f, "lsqup")(a, ia, nia, nnz, nc, nr, x, dx, d, nfix, ifix, fix, ncycle, sigma);
}
void mbevq_chebyu(double *sigma, int ncycle, double shi, double slo, double *work) {
	static decltype(&mbevq_chebyu) f = nullptr;
	auxsym(f, "chebyu")(sigma, ncycle, shi, slo, work);
}
void mbevq_lspeig(const double *a, const int *ia, const int *nia, int nnz, int nc, int nr, int ncyc, int *nsig,
                  double *x, double *dx, double *sigma, double *w, double *smax, double *err, double *sup) {
	static decltype(&mbevq_lspeig) f = nullptr;
	auxsym(f, "lspeig")(a, ia, nia, nnz, nc, nr, ncyc, nsig, x, dx, sigma, w, smax, err, sup);
}

/* mbnavadjust: MBIO and MBaux */
int mbevq_catfiles(int verbose, const char *src1, const char *src2, const char *dst, int *error) {
	static decltype(&mbevq_catfiles) f = nullptr;
	return sym(f, "mb_catfiles")(verbose, src1, src2, dst, error);
}
int mbevq_check_gmt_grd(int verbose, char *grdfile, int *grid_projection_mode, char *grid_projection_id, float *nodatavalue, int *nxy, int *n_columns, int *n_rows, double *min, double *max, double *xmin, double *xmax, double *ymin, double *ymax, double *dx, double *dy, int *error) {
	static decltype(&mbevq_check_gmt_grd) f = nullptr;
	return auxsym(f, "mb_check_gmt_grd")(verbose, grdfile, grid_projection_mode, grid_projection_id, nodatavalue, nxy, n_columns, n_rows, min, max, xmin, xmax, ymin, ymax, dx, dy, error);
}
int mbevq_contour(int verbose, struct swath *data, int *error) {
	static decltype(&mbevq_contour) f = nullptr;
	return auxsym(f, "mb_contour")(verbose, data, error);
}
int mbevq_contour_deall(int verbose, struct swath *data, int *error) {
	static decltype(&mbevq_contour_deall) f = nullptr;
	return auxsym(f, "mb_contour_deall")(verbose, data, error);
}
int mbevq_contour_init(int verbose, struct swath **data, int npings_max, int beams_bath, int contour_algorithm, int plot_contours, int plot_triangles, int plot_track, int plot_name, int plot_pingnumber, double contour_int, double color_int, double tick_int, double label_int, double tick_len, double label_hgt, double label_spacing, int ncolor, int nlevel, double *level_list, int *label_list, int *tick_list, double time_tick_int, double time_annot_int, double date_annot_int, double time_tick_len, double name_hgt, int pingnumber_tick_int, int pingnumber_annot_int, double pingnumber_tick_len, void (*contour_plot)(double, double, int), void (*contour_newpen)(int), void (*contour_setline)(int), void (*contour_justify_string)(double, char *, double *), void (*contour_plot_string)(double, double, double, double, char *), int *error) {
	static decltype(&mbevq_contour_init) f = nullptr;
	return auxsym(f, "mb_contour_init")(verbose, data, npings_max, beams_bath, contour_algorithm, plot_contours, plot_triangles, plot_track, plot_name, plot_pingnumber, contour_int, color_int, tick_int, label_int, tick_len, label_hgt, label_spacing, ncolor, nlevel, level_list, label_list, tick_list, time_tick_int, time_annot_int, date_annot_int, time_tick_len, name_hgt, pingnumber_tick_int, pingnumber_annot_int, pingnumber_tick_len, contour_plot, contour_newpen, contour_setline, contour_justify_string, contour_plot_string, error);
}
int mbevq_copyfile(int verbose, const char *src, const char *dst, int *error) {
	static decltype(&mbevq_copyfile) f = nullptr;
	return sym(f, "mb_copyfile")(verbose, src, dst, error);
}
int mbevq_datalist_read(int verbose, void *datalist_ptr, char *path, char *dpath, int *format, double *weight, int *error) {
	static decltype(&mbevq_datalist_read) f = nullptr;
	return sym(f, "mb_datalist_read")(verbose, datalist_ptr, path, dpath, format, weight, error);
}
int mbevq_delaun(int verbose, int npts, double *p1, double *p2, int *ed, int *ntri, int *iv1, int *iv2, int *iv3, int *ct1, int *ct2, int *ct3, int *cs1, int *cs2, int *cs3, double *v1, double *v2, double *v3, int *istack, int *kv1, int *kv2, int *error) {
	static decltype(&mbevq_delaun) f = nullptr;
	return auxsym(f, "mb_delaun")(verbose, npts, p1, p2, ed, ntri, iv1, iv2, iv3, ct1, ct2, ct3, cs1, cs2, cs3, v1, v2, v3, istack, kv1, kv2, error);
}
int mbevq_double_compare(const void *a, const void *b) {
	static decltype(&mbevq_double_compare) f = nullptr;
	return sym(f, "mb_double_compare")(a, b);
}
int mbevq_get_relative_path(int verbose, char *path, char *pwd, int *error) {
	static decltype(&mbevq_get_relative_path) f = nullptr;
	return sym(f, "mb_get_relative_path")(verbose, path, pwd, error);
}
int mbevq_get_store(int verbose, void *mbio_ptr, void **store_ptr, int *error) {
	static decltype(&mbevq_get_store) f = nullptr;
	return sym(f, "mb_get_store")(verbose, mbio_ptr, store_ptr, error);
}
int mbevq_make_info(int verbose, bool force, char *file, int format, int *error) {
	static decltype(&mbevq_make_info) f = nullptr;
	return sym(f, "mb_make_info")(verbose, force, file, format, error);
}
int mbevq_mergesort(void *base, size_t nmemb, size_t size, int (*cmp)(const void *, const void *)) {
	static decltype(&mbevq_mergesort) f = nullptr;
	return sym(f, "mb_mergesort")(base, nmemb, size, cmp);
}
int mbevq_pr_get_heading(int verbose, char *file, int *mbp_heading_mode, double *mbp_headingbias, int *error) {
	static decltype(&mbevq_pr_get_heading) f = nullptr;
	return sym(f, "mb_pr_get_heading")(verbose, file, mbp_heading_mode, mbp_headingbias, error);
}
int mbevq_pr_get_ofile(int verbose, char *file, int *mbp_ofile_specified, char *mbp_ofile, int *error) {
	static decltype(&mbevq_pr_get_ofile) f = nullptr;
	return sym(f, "mb_pr_get_ofile")(verbose, file, mbp_ofile_specified, mbp_ofile, error);
}
int mbevq_pr_get_output(int verbose, int *format, char *ifile, char *ofile, int *error) {
	static decltype(&mbevq_pr_get_output) f = nullptr;
	return sym(f, "mb_pr_get_output")(verbose, format, ifile, ofile, error);
}
int mbevq_pr_get_rollbias(int verbose, char *file, int *mbp_rollbias_mode, double *mbp_rollbias, double *mbp_rollbias_port, double *mbp_rollbias_stbd, int *error) {
	static decltype(&mbevq_pr_get_rollbias) f = nullptr;
	return sym(f, "mb_pr_get_rollbias")(verbose, file, mbp_rollbias_mode, mbp_rollbias, mbp_rollbias_port, mbp_rollbias_stbd, error);
}
int mbevq_pr_update_heading(int verbose, char *file, int mbp_heading_mode, double mbp_headingbias, int *error) {
	static decltype(&mbevq_pr_update_heading) f = nullptr;
	return sym(f, "mb_pr_update_heading")(verbose, file, mbp_heading_mode, mbp_headingbias, error);
}
int mbevq_pr_update_navadj(int verbose, char *file, int mbp_navadj_mode, char *mbp_navadjfile, int mbp_navadj_algorithm, int *error) {
	static decltype(&mbevq_pr_update_navadj) f = nullptr;
	return sym(f, "mb_pr_update_navadj")(verbose, file, mbp_navadj_mode, mbp_navadjfile, mbp_navadj_algorithm, error);
}
int mbevq_pr_update_rollbias(int verbose, char *file, int mbp_rollbias_mode, double mbp_rollbias, double mbp_rollbias_port, double mbp_rollbias_stbd, int *error) {
	static decltype(&mbevq_pr_update_rollbias) f = nullptr;
	return sym(f, "mb_pr_update_rollbias")(verbose, file, mbp_rollbias_mode, mbp_rollbias, mbp_rollbias_port, mbp_rollbias_stbd, error);
}
int mbevq_put_all(int verbose, void *mbio_ptr, void *store_ptr, int usevalues, int kind, int time_i[7], double time_d, double navlon, double navlat, double speed, double heading, int nbath, int namp, int nss, char *beamflag, double *bath, double *amp, double *bathacrosstrack, double *bathalongtrack, double *ss, double *ssacrosstrack, double *ssalongtrack, char *comment, int *error) {
	static decltype(&mbevq_put_all) f = nullptr;
	return sym(f, "mb_put_all")(verbose, mbio_ptr, store_ptr, usevalues, kind, time_i, time_d, navlon, navlat, speed, heading, nbath, namp, nss, beamflag, bath, amp, bathacrosstrack, bathalongtrack, ss, ssacrosstrack, ssalongtrack, comment, error);
}
char * mbevq_shell_quote(const char *text, char *out, size_t size) {
	static decltype(&mbevq_shell_quote) f = nullptr;
	return sym(f, "mb_shell_quote")(text, out, size);
}
int mbevq_triangulate(int verbose, struct swath *data, int *error) {
	static decltype(&mbevq_triangulate) f = nullptr;
	return auxsym(f, "mb_triangulate")(verbose, data, error);
}
int mbevq_update_arrays(int verbose, void *mbio_ptr, int nbath, int namp, int nss, int *error) {
	static decltype(&mbevq_update_arrays) f = nullptr;
	return sym(f, "mb_update_arrays")(verbose, mbio_ptr, nbath, namp, nss, error);
}
int mbevq_write_init(int verbose, char *file, int format, void **mbio_ptr, int *beams_bath, int *beams_amp, int *pixels_ss, int *error) {
	static decltype(&mbevq_write_init) f = nullptr;
	return sym(f, "mb_write_init")(verbose, file, format, mbio_ptr, beams_bath, beams_amp, pixels_ss, error);
}
void mbevq_mblsqr_lsqr(int m, int n, void (*aprod)(int mode, int m, int n, double x[], double y[], void *UsrWrk), double damp, void *UsrWrk, double u[], double v[], double w[], double x[], double se[], double atol, double btol, double conlim, int itnlim, FILE *nout, int *istop_out, int *itn_out, double *anorm_out, double *acond_out, double *rnorm_out, double *arnorm_out, double *xnorm_out) {
	static decltype(&mbevq_mblsqr_lsqr) f = nullptr;
	auxsym(f, "mblsqr_lsqr")(m, n, aprod, damp, UsrWrk, u, v, w, x, se, atol, btol, conlim, itnlim, nout, istop_out, itn_out, anorm_out, acond_out, rnorm_out, arnorm_out, xnorm_out);
}

/* mbgrdviz: MBIO */
int mbevq_user_host_date(int verbose, char user[256], char host[256], char date[32], int *error) {
	static decltype(&mbevq_user_host_date) f = nullptr;
	return sym(f, "mb_user_host_date")(verbose, user, host, date, error);
}
int mbevq_datalist_read3(int verbose, void *datalist_ptr, int *pstatus, char *path, char *ppath, int *astatus, char *apath,
                         char *dpath, int *format, double *weight, int *error) {
	static decltype(&mbevq_datalist_read3) f = nullptr;
	return sym(f, "mb_datalist_read3")(verbose, datalist_ptr, pstatus, path, ppath, astatus, apath, dpath, format, weight,
	                                   error);
}
int mbevq_get_fnv(int verbose, char *file, int *format, int *error) {
	static decltype(&mbevq_get_fnv) f = nullptr;
	return sym(f, "mb_get_fnv")(verbose, file, format, error);
}
int mbevq_segynumber(int verbose, void *mbio_ptr, unsigned int *line, unsigned int *shot, unsigned int *cdp, int *error) {
	static decltype(&mbevq_segynumber) f = nullptr;
	return sym(f, "mb_segynumber")(verbose, mbio_ptr, line, shot, cdp, error);
}
char *mbevq_day_name(int verbose, int day) {
	static decltype(&mbevq_day_name) f = nullptr;
	return sym(f, "mb_day_name")(verbose, day);
}
char *mbevq_month_name(int verbose, int month) {
	static decltype(&mbevq_month_name) f = nullptr;
	return sym(f, "mb_month_name")(verbose, month);
}

/* mbgrdviz: MBaux */
int mbevq_read_gmt_grd(int verbose, char *grdfile, int *grid_projection_mode, char *grid_projection_id, float *nodatavalue,
                       int *nxy, int *n_columns, int *n_rows, double *min, double *max, double *xmin, double *xmax,
                       double *ymin, double *ymax, double *dx, double *dy, float **data, float **data_dzdx,
                       float **data_dzdy, int *error) {
	static decltype(&mbevq_read_gmt_grd) f = nullptr;
	return auxsym(f, "mb_read_gmt_grd")(verbose, grdfile, grid_projection_mode, grid_projection_id, nodatavalue, nxy,
	                                    n_columns, n_rows, min, max, xmin, xmax, ymin, ymax, dx, dy, data, data_dzdx,
	                                    data_dzdy, error);
}
int mbevq_gis_init(int verbose, int type, struct mb_gisdata_struct **gis, int *error) {
	static decltype(&mbevq_gis_init) f = nullptr;
	return auxsym(f, "mb_gis_init")(verbose, type, gis, error);
}
int mbevq_gis_deall(int verbose, struct mb_gisdata_struct **gis, int *error) {
	static decltype(&mbevq_gis_deall) f = nullptr;
	return auxsym(f, "mb_gis_deall")(verbose, gis, error);
}
int mbevq_gis_addlayer(int verbose, struct mb_gisdata_struct *gis, const char *name, int *ilayer, int *error) {
	static decltype(&mbevq_gis_addlayer) f = nullptr;
	return auxsym(f, "mb_gis_addlayer")(verbose, gis, name, ilayer, error);
}
int mbevq_gis_addfeature(int verbose, struct mb_gisdata_struct *gis, int layer, int color, int size, int fillcolor,
                         const char *name, int npart, const int *partstart, const int *parttype, int npoint,
                         const double *lon, const double *lat, const double *z, int *error) {
	static decltype(&mbevq_gis_addfeature) f = nullptr;
	return auxsym(f, "mb_gis_addfeature")(verbose, gis, layer, color, size, fillcolor, name, npart, partstart, parttype,
	                                      npoint, lon, lat, z, error);
}
int mbevq_gis_read(int verbose, const char *file, struct mb_gisdata_struct *gis, int *error) {
	static decltype(&mbevq_gis_read) f = nullptr;
	return auxsym(f, "mb_gis_read")(verbose, file, gis, error);
}
int mbevq_gis_write(int verbose, const char *file, const char *program_name, struct mb_gisdata_struct *gis, int *error) {
	static decltype(&mbevq_gis_write) f = nullptr;
	return auxsym(f, "mb_gis_write")(verbose, file, program_name, gis, error);
}
int mbevq_gis_shapefile_type(int verbose, const char *file, int *type, int *error) {
	static decltype(&mbevq_gis_shapefile_type) f = nullptr;
	return auxsym(f, "mb_gis_shapefile_type")(verbose, file, type, error);
}
int mbevq_gis_import_shapefile(int verbose, const char *file, const double *bounds, int color, int size, int fillcolor,
                               struct mb_gisdata_struct *gis, int *nimport, int *nskip, int *error) {
	static decltype(&mbevq_gis_import_shapefile) f = nullptr;
	return auxsym(f, "mb_gis_import_shapefile")(verbose, file, bounds, color, size, fillcolor, gis, nimport, nskip, error);
}
int mbevq_gis_export_shapefile(int verbose, const char *file, struct mb_gisdata_struct *gis, int *error) {
	static decltype(&mbevq_gis_export_shapefile) f = nullptr;
	return auxsym(f, "mb_gis_export_shapefile")(verbose, file, gis, error);
}
}
