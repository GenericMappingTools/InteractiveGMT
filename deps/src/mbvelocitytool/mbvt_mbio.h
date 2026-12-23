/*======================================================================================
 * mbvt_mbio.h -- MBIO for MB-System's mbvelocitytool-qt sources (mbvt_core.cc, mbvt_widget.cc).
 *
 * Those files include MB-System's own headers (mb_define.h, mb_status.h, ...). The viewer is built
 * without them and loads the MBIO library at RUN time (deps/src/mbedit/mbedit_mbio.h), so the
 * headers of those names in mbio_shim/ include this file instead: the swath editor's function
 * table, plus the entry points only this tool needs (mbvt_mbio.cpp), under their MBIO names.
 *====================================================================================*/

#ifndef MBVT_MBIO_H_
#define MBVT_MBIO_H_

extern "C" {
#include "../mbedit/mbedit_mbio.h"
const char *mbedit_mbio_version(void);
}

/* mb_define.h, mb_status.h, mb_process.h */
#define DTR 0.01745329251994329500
#define MB_DATA_NONE 0
#define MB_ERROR_BAD_PARAMETER 12
#define MBP_ANGLES_OK 0
#define MBP_ANGLES_SNELL 1
#define MBP_ANGLES_SNELLNULL 2
#define MB_VERSION (mbedit_mbio_version())

/* Pick this tool's entry points out of the MBIO library the swath editor's loader has loaded.
 * False, with the reason in `msg`, when one is missing. */
bool mbvt_mbio_open(char *msg, int msglen);

struct mbvt_mbio_table {
	int (*format_source)(int verbose, int *format, int *platform_source, int *nav_source, int *sensordepth_source,
	                     int *heading_source, int *attitude_source, int *svp_source, int *error);
	int (*extract_svp)(int verbose, void *mbio_ptr, void *store_ptr, int *kind, int *nsvp, double *depth, double *velocity,
	                   int *error);
	int (*get_date)(int verbose, double time_d, int time_i[7]);
	int (*ttimes)(int verbose, void *mbio_ptr, void *store_ptr, int *kind, int *nbeams, double *ttimes, double *angles,
	              double *angles_forward, double *angles_null, double *heave, double *alongtrack_offset, double *draft,
	              double *ssv, int *error);
	int (*xyz_to_takeoff)(int verbose, double x, double y, double z, double *theta, double *phi, int *error);
	int (*rt_init)(int verbose, int number_node, double *depth, double *velocity, void **modelptr, int *error);
	int (*rt_deall)(int verbose, void **modelptr, int *error);
	int (*pr_get_svp)(int verbose, char *file, int *mbp_svp_mode, char *mbp_svpfile, int *mbp_angle_mode, int *mbp_corrected,
	                  int *error);
	int (*pr_update_svp)(int verbose, char *file, int mbp_svp_mode, char *mbp_svpfile, int mbp_angle_mode, int mbp_corrected,
	                     int *error);
	int (*pr_get_static)(int verbose, char *file, int *mbp_static_mode, char *mbp_staticfile, int *error);
	int (*pr_update_static)(int verbose, char *file, int mbp_static_mode, char *mbp_staticfile, int *error);
	int (*user_host_date)(int verbose, char user[256], char host[256], char date[32], int *error);
	int (*format_flags)(int verbose, int *format, bool *variable_beams, bool *traveltime, bool *beam_flagging, int *error);
	int (*rt)(int verbose, void *modelptr, double source_depth, double source_angle, double end_time, int ssv_mode,
	          double surface_vel, double null_angle, int nplot_max, int *nplot, double *xplot, double *zplot, double *tplot,
	          double *x, double *z, double *travel_time, int *ray_stat, int *error);
};
extern mbvt_mbio_table mbvt_mbio;

/* MBIO's mb_rt, refusing the rays it would trace forever (mbvt_mbio.cpp) */
int mbvt_rt(int verbose, void *modelptr, double source_depth, double source_angle, double end_time, int ssv_mode,
            double surface_vel, double null_angle, int nplot_max, int *nplot, double *xplot, double *zplot, double *tplot,
            double *x, double *z, double *travel_time, int *ray_stat, int *error);

#define mb_format_flags       mbvt_mbio.format_flags
#define mb_format_source      mbvt_mbio.format_source
#define mb_extract_svp        mbvt_mbio.extract_svp
#define mb_get_date           mbvt_mbio.get_date
#define mb_ttimes             mbvt_mbio.ttimes
#define mb_xyz_to_takeoff     mbvt_mbio.xyz_to_takeoff
#define mb_rt_init            mbvt_mbio.rt_init
#define mb_rt_deall           mbvt_mbio.rt_deall
#define mb_rt                 mbvt_rt
#define mb_pr_get_svp         mbvt_mbio.pr_get_svp
#define mb_pr_update_svp      mbvt_mbio.pr_update_svp
#define mb_pr_get_static      mbvt_mbio.pr_get_static
#define mb_pr_update_static   mbvt_mbio.pr_update_static
#define mb_user_host_date     mbvt_mbio.user_host_date

#endif /* MBVT_MBIO_H_ */
