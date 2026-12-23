/*======================================================================================
 * mbe_mbio.h -- MBIO for MB-System's mbedit-qt sources (mbe_core.cc and its widgets).
 *
 * Those files include MB-System's own headers (mb_define.h, mb_status.h, ...). The viewer is built
 * without them and loads the MBIO library at RUN time (mbedit_mbio.h), so the headers of those
 * names in mbio_shim/ include this file instead: the table every MB-System tool of the viewer
 * shares, plus the entry points only this tool needs (mbe_mbio.cpp), under their MBIO names.
 *====================================================================================*/

#ifndef MBE_MBIO_H_
#define MBE_MBIO_H_

extern "C" {
#include "mbedit_mbio.h"
}

/* mb_define.h, mb_status.h, mb_process.h */
#define DTR 0.01745329251994329500
#define MB_DATA_NONE 0
#define MB_DETECT_LIDAR 3
#define MB_DETECT_PHOTOGRAMMETRY 4
#define MB_PULSE_LIDAR 4
#define MB_PROJECTION_GEOGRAPHIC 0
#define MB_PROJECTION_PROJECTED 1
#define MB_ERROR_WRITE_FAIL 5
#define MB_ERROR_NO_DATA_LOADED -13
#define MB_VERSION (mbedit_mbio_version())

#define MB_HISTORY_DIR "mbhistory"
#define MB_HISTORY_ENV "MB_HISTORY"
#define MB_HISTORY_MANIFEST_SUFFIX ".manifest"
#define MB_HISTORY_MODE_DEFAULT 0
#define MB_HISTORY_MODE_ONCE 1
#define MB_HISTORY_MODE_FORCE 2
#define MB_HISTORY_NOTE_CREATED "created"
#define MB_HISTORY_NAME_LENGTH 256
struct mb_history_entry {
	int version;
	char utc[32];
	double time_d;
	char program[MB_HISTORY_NAME_LENGTH];
	char user[MB_HISTORY_NAME_LENGTH];
	char host[MB_HISTORY_NAME_LENGTH];
	long size;
	unsigned int crc32;
	char snapshot[MB_PATH_MAXLINE];
	char note[MB_HISTORY_NAME_LENGTH];
};

struct mbna_gmtgrid;

/* Pick this tool's entry points out of the loaded MBIO library. False, with the reason in `msg`, when
 * one is missing. */
bool mbe_mbio_open(char *msg, int msglen);
/* the host's grid reader (mbna_grid.h), for the reference surface */
void mbe_set_grid_reader(int (*reader)(const char *path, struct mbna_gmtgrid *hdr, float *data));

struct mbe_mbio_table {
	int (*coor_scale)(int verbose, double latitude, double *mtodeglon, double *mtodeglat);
	int (*esf_check)(int verbose, char *swathfile, char *esffile, int *found, int *error);
	int (*esf_open)(int verbose, const char *program_name, char *esffile, bool load, int output, struct mb_esf_struct *esf,
	                int *error);
	int (*freed)(int verbose, const char *sourcefile, int sourceline, void **ptr, int *error);
	int (*get_date)(int verbose, double time_d, int time_i[7]);
	int (*history_paths)(int verbose, const char *file, char *dir, size_t dirsize, char *base, size_t basesize, int *error);
	int (*history_read_manifest)(int verbose, const char *file, int *nentry, struct mb_history_entry **entries, int *error);
	int (*history_snapshot)(int verbose, const char *file, const char *program_name, const char *note, int mode,
	                        int *version, int *error);
	int (*proj_init)(int verbose, char *projection, void **pjptr, int *error);
	int (*proj_free)(int verbose, void **pjptr, int *error);
	int (*proj_forward)(int verbose, void *pjptr, double lon, double lat, double *easting, double *northing, int *error);
	int (*swap_check)(void);
	int (*user_host_date)(int verbose, char user[256], char host[256], char date[32], int *error);
};
extern mbe_mbio_table mbe_mbio;

/* mb_aux.h, answered by the viewer's grid reader instead of a GMT session of its own */
int mbe_read_gmt_grd(int verbose, char *grdfile, int *grid_projection_mode, char *grid_projection_id, float *nodatavalue,
                     int *nxy, int *n_columns, int *n_rows, double *min, double *max, double *xmin, double *xmax,
                     double *ymin, double *ymax, double *dx, double *dy, float **data, float **data_dzdx,
                     float **data_dzdy, int *error);

#define mb_coor_scale            mbe_mbio.coor_scale
#define mb_esf_check             mbe_mbio.esf_check
#define mb_esf_open              mbe_mbio.esf_open
#define mb_freed                 mbe_mbio.freed
#define mb_get_date              mbe_mbio.get_date
#define mb_history_paths         mbe_mbio.history_paths
#define mb_history_read_manifest mbe_mbio.history_read_manifest
#define mb_history_snapshot      mbe_mbio.history_snapshot
#define mb_proj_init             mbe_mbio.proj_init
#define mb_proj_free             mbe_mbio.proj_free
#define mb_proj_forward          mbe_mbio.proj_forward
#define mb_swap_check            mbe_mbio.swap_check
#define mb_user_host_date        mbe_mbio.user_host_date
#define mb_read_gmt_grd          mbe_read_gmt_grd

#endif /* MBE_MBIO_H_ */
