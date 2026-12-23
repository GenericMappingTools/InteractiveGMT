// ============================================================================
//  mbe_mbio.cpp -- the MBIO entry points the swath editor adds to the shared run-time table, and
//  its grid reader (see mbe_mbio.h).
// ============================================================================

#include <cstdio>

#include "mbe_mbio.h"

mbe_mbio_table mbe_mbio;
static bool s_open = false;
static int (*s_gridReader)(const char *, struct mbna_gmtgrid *, float *) = nullptr;

bool mbe_mbio_open(char *msg, int msglen) {
	if (s_open)
		return true;
	mbe_mbio_table t{};
	struct {
		void **slot;
		const char *name;
	} syms[] = {
		{(void **)&t.coor_scale, "mb_coor_scale"},
		{(void **)&t.esf_check, "mb_esf_check"},
		{(void **)&t.esf_open, "mb_esf_open"},
		{(void **)&t.freed, "mb_freed"},
		{(void **)&t.get_date, "mb_get_date"},
		{(void **)&t.history_paths, "mb_history_paths"},
		{(void **)&t.history_read_manifest, "mb_history_read_manifest"},
		{(void **)&t.history_snapshot, "mb_history_snapshot"},
		{(void **)&t.proj_init, "mb_proj_init"},
		{(void **)&t.proj_free, "mb_proj_free"},
		{(void **)&t.proj_forward, "mb_proj_forward"},
		{(void **)&t.swap_check, "mb_swap_check"},
		{(void **)&t.user_host_date, "mb_user_host_date"},
	};
	for (auto &s : syms) {
		*s.slot = mbedit_mbio_symbol(s.name);
		if (!*s.slot) {
			snprintf(msg, msglen, "The MB-System MBIO library does not export %s, which the swath editor needs", s.name);
			return false;
		}
	}
	mbe_mbio = t;
	s_open = true;
	return true;
}

void mbe_set_grid_reader(int (*reader)(const char *path, struct mbna_gmtgrid *hdr, float *data)) {
	s_gridReader = reader;
}

#ifdef GMTVTK_MBEDITVIZ
// MB-System's own mb_read_gmt_grd, in the MBaux library loaded beside MBIO (deps/src/mbview/mbevq_mbio.cpp)
extern "C" {
int mbevq_mbaux_check(char *msg, int msglen);
int mbevq_read_gmt_grd(int verbose, char *grdfile, int *grid_projection_mode, char *grid_projection_id, float *nodatavalue,
                       int *nxy, int *n_columns, int *n_rows, double *min, double *max, double *xmin, double *xmax,
                       double *ymin, double *ymax, double *dx, double *dy, float **data, float **data_dzdx,
                       float **data_dzdy, int *error);
}
#endif

int mbe_read_gmt_grd(int verbose, char *grdfile, int *grid_projection_mode, char *grid_projection_id, float *nodatavalue,
                     int *nxy, int *n_columns, int *n_rows, double *min, double *max, double *xmin, double *xmax,
                     double *ymin, double *ymax, double *dx, double *dy, float **data, float **data_dzdx,
                     float **data_dzdy, int *error) {
#ifdef GMTVTK_MBEDITVIZ
	char msg[512] = "";
	if (mbevq_mbaux_check(msg, int(sizeof(msg))))
		return mbevq_read_gmt_grd(verbose, grdfile, grid_projection_mode, grid_projection_id, nodatavalue, nxy, n_columns,
		                          n_rows, min, max, xmin, xmax, ymin, ymax, dx, dy, data, data_dzdx, data_dzdy, error);
#endif
	*error = MB_ERROR_OPEN_FAIL;
	return MB_FAILURE;
}
