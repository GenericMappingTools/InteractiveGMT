// 89_tilestream.cpp — the DISPLAY half of the streaming Earth (GE_REPLACEMENT_PLAN.md, phases A3/B).
//
// Julia decides WHICH tiles are wanted (src/globestream.jl: globe_select_tiles) and fetches them
// (src/streamearth.jl, through the Google governor and the disk cache). This file only (1) says where
// the camera is looking and how big the view is, and (2) puts a tile picture on the sphere (or on the
// flat map) and takes it off again.
//
//  * `gmtvtk_stream_view_h` — the view as three numbers: the point looked at (lon, lat) and ppd = screen
//    pixels per degree of arc there. The globe is a PARALLEL camera on a sphere (globeR = 180/pi, so one
//    degree of equatorial arc is one world unit), so ppd is just window height / (2 * parallel scale).
//    The flat 2-D map answers the same way, so the same streamer drives both.
//  * `gmtvtk_stream_tile_put_h` — a tile = a small patch (lon/lat quad, refined for Web Mercator pictures
//    so the picture's rows land on the right latitudes) textured from a FILE (VTK's own readers). It goes
//    through globeAttachActor like every other surface, so the globe, the far-side clip and the flat map
//    all treat it as they treat a grid or an image. Not a Scene Objects row of its own: the streaming
//    layer's ONE master row is the host's job, a hundred tiles are not a hundred rows.
//  * Coarse tiles under fine ones: each tile's polygon offset grows with its level, so a child lies on
//    top of its parent with no z-fight while the parent stays up until the children are in.
//
// The tiles live in a file-static table keyed by Scene*, validated against the scene's renderer on every
// access (a window that died and whose address was reused is never mistaken for the old one).

struct StreamTile {
	vtkSmartPointer<vtkActor> actor;
	vtkRenderer *ren = nullptr;
};
static std::map<Scene*, std::map<std::string, StreamTile>> g_streamTiles;

static std::map<std::string, StreamTile> &streamTilesOf(Scene *s) {
	auto &m = g_streamTiles[s];
	for (auto it = m.begin(); it != m.end();) {
		if (it->second.ren != s->ren.Get()) it = m.erase(it);
		else ++it;
	}
	return m;
}

static double streamMercY(double latDeg) {
	const double r = std::max(-89.9999, std::min(89.9999, latDeg)) * 3.14159265358979323846 / 180.0;
	return std::log(std::tan(0.78539816339744831 + 0.5 * r));
}

// A tile's patch: columns x rows of nodes at (lon, lat, 0), texture coordinates (u, v) with v = 0 at the
// SOUTH edge of the picture. `wesn` is the tile's whole box (the picture covers all of it); a tile whose
// box runs past a pole (Google's plate-carree root tiles span -180..180 in latitude) is drawn only up to
// +-90, its picture cut to match. `merc` = the picture is Web Mercator: v follows the Mercator y of each
// node's latitude, so the rows of the picture land on the latitudes they belong to.
static vtkSmartPointer<vtkPolyData> streamTilePatch(const double *wesn, int merc) {
	const double W = wesn[0], E = wesn[1], S = wesn[2], N = wesn[3];
	const double Sg = std::max(S, -90.0), Ng = std::min(N, 90.0);
	const int nx = 2;
	const int ny = merc ? 9 : 2;
	vtkNew<vtkPoints> pts;
	pts->SetDataTypeToDouble();
	vtkNew<vtkFloatArray> tc;
	tc->SetNumberOfComponents(2);
	tc->SetName("tc");
	const double yS = merc ? streamMercY(S) : S, yN = merc ? streamMercY(N) : N;
	for (int j = 0; j < ny; ++j) {
		const double lat = Sg + (Ng - Sg) * j / (double)(ny - 1);
		const double yy = merc ? streamMercY(lat) : lat;
		const double v = (yN > yS) ? (yy - yS) / (yN - yS) : 0.0;
		for (int i = 0; i < nx; ++i) {
			const double lon = W + (E - W) * i / (double)(nx - 1);
			pts->InsertNextPoint(lon, lat, 0.0);
			tc->InsertNextTuple2((double)i / (double)(nx - 1), v);
		}
	}
	vtkNew<vtkCellArray> quads;
	for (int j = 0; j + 1 < ny; ++j) {
		vtkIdType q[4] = { (vtkIdType)(j * nx), (vtkIdType)(j * nx + 1), (vtkIdType)((j + 1) * nx + 1), (vtkIdType)((j + 1) * nx) };
		quads->InsertNextCell(4, q);
	}
	auto pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	pd->SetPolys(quads);
	pd->GetPointData()->SetTCoords(tc);
	return pd;
}

// Shown or hidden as their layer is (rasterLayerSetVisible / baseLayerSetVisible): every tile now, and every tile
// put afterwards (gmtvtk_stream_tile_put_h reads the same state).
static std::set<Scene*> g_streamHidden;
static void streamTilesSetVisible(Scene *s, bool on) {
	if (on) g_streamHidden.erase(s); else g_streamHidden.insert(s);
	auto it = g_streamTiles.find(s);
	if (it == g_streamTiles.end()) return;
	for (auto &kv : it->second) if (kv.second.actor) kv.second.actor->SetVisibility(on ? 1 : 0);
}

// The streamed tiles in sceneGlobeSync's pass, like every other element: on and off the globe by globeAttachActor.
static void streamGlobeSync(Scene *s, bool on) {
	auto it = g_streamTiles.find(s);
	if (it == g_streamTiles.end()) return;
	for (auto &kv : it->second)
		if (kv.second.ren == s->ren.Get()) globeAttachActor(s, kv.second.actor, on);
}

static void streamTileDrop(Scene *s, StreamTile &t) {
	if (!t.actor) return;
	globeAttachActor(s, t.actor, false);
	if (s->ren) s->ren->RemoveActor(t.actor);
	t.actor = nullptr;
}


// The C API of this fragment (gmtvtk_stream_*) lives in 90_c_api.cpp, where GMTVTK_API is defined.

// ---- the mouse of a streaming window: double click = zoom to that point (as Google Earth does) -------------
// The window's generic pick (camRecenterOnPick) aims at the base raster's actors; the streamed tiles are not
// among them (and the base is hidden while streaming), so a click there found nothing or the wrong thing and
// the view jumped. Here the point under the pointer is found the way the picture is made: on the globe the
// view ray meets the sphere of radius globeR (the skin the tiles lie on); on the flat map the pointer's
// world point at the focal depth. Streaming windows are marked by the host (gmtvtk_stream_active_h); a window
// that is not marked is never touched, so every other window keeps exactly the behaviour it had.
static std::map<Scene*, int> g_streamActive;       // Scene* -> 1 while the host streams into it, 2 = DATED imagery (Google, Esri)
static bool streamHasDates(Scene *s) { auto it = g_streamActive.find(s); return it != g_streamActive.end() && it->second == 2; }
static std::map<Scene*, int> g_streamAnimGen;      // Scene* -> animation generation (a new gesture cancels the old)

static bool streamPick(Scene *s, double dx, double dy, double P[3]) {
	if (!s || !s->ren) return false;
	vtkRenderer *ren = s->ren.Get();
	if (s->globe && !s->cube) {
		// The pointer's ray, built STRAIGHT FROM THE CAMERA (the globe view is a parallel camera): a point on
		// the plane through the focal point, offset from it by the pixel offset times world units per pixel
		// along the camera's right and up axes, travelling along the view direction. All in doubles, no matrix.
		// The general unprojection (DisplayToWorld of the near and far planes) lost the point at street level:
		// measured 2026-12-15 at 1 px = 2 m, the readout was ~400 m off and points 40 px apart read the same.
		vtkCamera *cam = ren->GetActiveCamera();
		if (!cam || !cam->GetParallelProjection()) return false;
		const int *vs = ren->GetSize();
		const int *vo = ren->GetOrigin();
		if (!vs || vs[1] < 1) return false;
		double pos[3], fp[3], up[3];
		cam->GetPosition(pos);  cam->GetFocalPoint(fp);  cam->GetViewUp(up);
		double d[3] = { fp[0] - pos[0], fp[1] - pos[1], fp[2] - pos[2] };
		const double L = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		if (L < 1e-12) return false;
		for (int i = 0; i < 3; ++i) d[i] /= L;
		// right = d x up, then up re-made orthogonal: up' = right x d
		double r[3] = { d[1] * up[2] - d[2] * up[1], d[2] * up[0] - d[0] * up[2], d[0] * up[1] - d[1] * up[0] };
		const double rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
		if (rl < 1e-12) return false;
		for (int i = 0; i < 3; ++i) r[i] /= rl;
		const double u[3] = { r[1] * d[2] - r[2] * d[1], r[2] * d[0] - r[0] * d[2], r[0] * d[1] - r[1] * d[0] };
		const double wpp = 2.0 * cam->GetParallelScale() / (double)vs[1];      // world units per pixel
		const double ox = (dx - vo[0] - 0.5 * vs[0]) * wpp, oy = (dy - vo[1] - 0.5 * vs[1]) * wpp;
		double a[3];
		for (int i = 0; i < 3; ++i) a[i] = fp[i] + ox * r[i] + oy * u[i] - 2.0 * s->globeR * d[i];   // start well in front of the sphere
		const double R = s->globeR;
		const double bd = a[0] * d[0] + a[1] * d[1] + a[2] * d[2];
		const double c = a[0] * a[0] + a[1] * a[1] + a[2] * a[2] - R * R;
		const double disc = bd * bd - c;
		if (disc < 0.0) return false;                // the pointer is over the sky
		const double t = -bd - std::sqrt(disc);      // the near hit
		for (int i = 0; i < 3; ++i) P[i] = a[i] + t * d[i];
		return true;
	}
	if (!s->globe && s->flat2d) return camWorldAtFocalDepth(ren, dx, dy, P);
	return false;
}

// Move the view so `P` is at its centre and the scale is `factor` times what it is, in ~0.35 s.
static void streamZoomTo(Scene *s, const double P[3], double factor) {
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (!cam || !cam->GetParallelProjection()) return;
	double pos0[3], fp0[3], up0[3];
	cam->GetPosition(pos0);  cam->GetFocalPoint(fp0);  cam->GetViewUp(up0);
	const double sc0 = cam->GetParallelScale();
	const double sc1 = std::max(0.001, sc0 * factor);
	double off0[3] = { pos0[0] - fp0[0], pos0[1] - fp0[1], pos0[2] - fp0[2] };
	const double D = std::sqrt(off0[0] * off0[0] + off0[1] * off0[1] + off0[2] * off0[2]);
	if (D < 1e-9) return;
	const bool globe = s->globe;
	double dir0[3] = { off0[0] / D, off0[1] / D, off0[2] / D }, dir1[3] = { dir0[0], dir0[1], dir0[2] };
	double fp1[3] = { P[0], P[1], P[2] };
	if (globe) {                                       // the point faces the viewer: look straight down its radius
		const double r = std::sqrt(P[0] * P[0] + P[1] * P[1] + P[2] * P[2]);
		if (r < 1e-9) return;
		for (int i = 0; i < 3; ++i) dir1[i] = P[i] / r;
	}
	else fp1[2] = fp0[2];
	const int gen = ++g_streamAnimGen[s];
	struct Step { static void run(Scene *s, int gen, int k, int n, double sc0, double sc1, double D, const double *dir0,
	                              const double *dir1, const double *fp0, const double *fp1, const double *up0, bool globe) {
		if (!sceneAlive(s) || !s->ren || g_streamAnimGen[s] != gen) return;
		vtkCamera *cam = s->ren->GetActiveCamera();
		if (!cam) return;
		double t = (double)k / (double)n;
		t = t * t * (3.0 - 2.0 * t);                   // smoothstep
		double fp[3], dir[3];
		for (int i = 0; i < 3; ++i) { fp[i] = fp0[i] + (fp1[i] - fp0[i]) * t;  dir[i] = dir0[i] + (dir1[i] - dir0[i]) * t; }
		const double dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
		if (dl > 1e-9) for (int i = 0; i < 3; ++i) dir[i] /= dl;
		cam->SetFocalPoint(fp);
		cam->SetPosition(fp[0] + dir[0] * D, fp[1] + dir[1] * D, fp[2] + dir[2] * D);
		cam->SetViewUp(up0[0], up0[1], up0[2]);
		if (globe) cam->OrthogonalizeViewUp();
		cam->SetParallelScale(sc0 * std::pow(sc1 / sc0, t));
		s->ren->ResetCameraClippingRange();
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		if (k < n) {
			// the arrays live in the heap copy below: copy the numbers into the next call's closure
			double d0[3] = { dir0[0], dir0[1], dir0[2] }, d1[3] = { dir1[0], dir1[1], dir1[2] };
			double f0[3] = { fp0[0], fp0[1], fp0[2] }, f1[3] = { fp1[0], fp1[1], fp1[2] }, u0[3] = { up0[0], up0[1], up0[2] };
			QTimer::singleShot(20, [=]() { run(s, gen, k + 1, n, sc0, sc1, D, d0, d1, f0, f1, u0, globe); });
		}
	} };
	Step::run(s, gen, 1, 16, sc0, sc1, D, dir0, dir1, fp0, fp1, up0, globe);
}

// GLView::mouseDoubleClickEvent / recenterAt call these. false = not a streaming window (or nothing under
// the pointer): the caller carries on exactly as it always did.
static bool streamDoubleClick(Scene *s, double dx, double dy) {
	if (!s || !sceneAlive(s) || !g_streamActive.count(s)) return false;
	double P[3];
	if (!streamPick(s, dx, dy, P)) return false;
	streamZoomTo(s, P, 0.35);
	return true;
}
static bool streamRecenter(Scene *s, double dx, double dy) {
	if (!s || !sceneAlive(s) || !g_streamActive.count(s)) return false;
	double P[3];
	if (!streamPick(s, dx, dy, P)) return false;
	streamZoomTo(s, P, 1.0);
	return true;
}

// ---- dragging a streaming globe: the point under the pointer STAYS under the pointer ------------------------
// The generic drag (the gizmo's "Free" grab, 20_gizmo.cpp) turns the camera at a fixed 0.5 degrees per pixel,
// whatever the zoom. At street level one pixel is ~0.0001 degrees of ground, so a few pixels of mouse movement
// threw the view to the other side of the planet (measured offscreen: 80 px = 90 degrees). Here the globe is
// held like a ball: the point A under the old pointer position is carried to the point B under the new one, by
// the rotation about the planet's centre that takes A to B — applied to the camera, inversely. Zoom-independent
// by construction. Over the sky (no sphere under the pointer) the view holds still.
//
// It is NEW code beside the gizmo, not a change to it: an observer on the interactor at a priority above the
// gizmo's (10), attached only to windows the host marks as streaming. The PRESS is left to run on (the gizmo
// still sees it and keeps its own state); only the MOVES of a drag that began on the globe are taken (the abort
// flag keeps the gizmo and the trackball from also turning the camera). Every other window is untouched.
static bool streamDrag(Scene *s, int ox, int oy, int nx, int ny) {
	if (!s || !sceneAlive(s) || !s->ren || !s->globe || s->cube) return false;
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (!cam) return false;
	double A[3], B[3];
	if (!streamPick(s, ox, oy, A) || !streamPick(s, nx, ny, B)) return true;
	const double ax = A[1] * B[2] - A[2] * B[1], ay = A[2] * B[0] - A[0] * B[2], az = A[0] * B[1] - A[1] * B[0];
	const double sn = std::sqrt(ax * ax + ay * ay + az * az);
	const double cs = A[0] * B[0] + A[1] * B[1] + A[2] * B[2];
	if (sn < 1e-12) return true;
	const double angDeg = std::atan2(sn, cs) * 180.0 / 3.14159265358979323846;
	vtkNew<vtkTransform> t;
	t->RotateWXYZ(-angDeg, ax / sn, ay / sn, az / sn);          // the camera turns the opposite way to the globe
	double pos[3], fp[3], up[3], npos[3], nfp[3], nup[3];
	cam->GetPosition(pos);  cam->GetFocalPoint(fp);  cam->GetViewUp(up);
	t->TransformPoint(pos, npos);  t->TransformPoint(fp, nfp);  t->TransformVector(up, nup);
	cam->SetPosition(npos);  cam->SetFocalPoint(nfp);  cam->SetViewUp(nup);
	cam->OrthogonalizeViewUp();
	s->ren->ResetCameraClippingRange();
	return true;
}

struct StreamMouse {
	vtkSmartPointer<vtkCallbackCommand> cmd;
	vtkSmartPointer<vtkCallbackCommand> readCmd;      // the coordinate readout (streamReadoutCB)
	vtkRenderWindowInteractor *rwi = nullptr;
	unsigned long tags[4] = { 0, 0, 0, 0 };
	bool drag = false;
	int lastX = 0, lastY = 0;
};
static std::map<Scene*, StreamMouse*> g_streamMouse;

static void streamMouseCB(vtkObject *caller, unsigned long eid, void *client, void *) {
	Scene *s = static_cast<Scene*>(client);
	auto it = g_streamMouse.find(s);
	vtkCallbackCommand *self = (it != g_streamMouse.end()) ? it->second->cmd.Get() : nullptr;
	if (self) self->SetAbortFlagOnExecute(0);
	if (!s || it == g_streamMouse.end() || !sceneAlive(s) || !g_streamActive.count(s) || !s->globe || s->cube) return;
	StreamMouse *m = it->second;
	vtkRenderWindowInteractor *rwi = vtkRenderWindowInteractor::SafeDownCast(caller);
	if (!rwi) return;
	const int x = rwi->GetEventPosition()[0], y = rwi->GetEventPosition()[1];
	if (eid == vtkCommand::LeftButtonPressEvent) {
		m->drag = false;
		// not when another tool owns the left button, and not for Ctrl+drag (the profile track)
		if (rwi->GetControlKey()) return;
		if (s->polyDragVert >= 0 || s->textDrag >= 0 || s->barDragging || s->mecaDrag >= 0 || s->symLayerDrag >= 0 ||
		    (s->polyMode && (s->polyDrawing || s->polyShape == Scene::SH_Text))) return;
		// This observer sees the press BEFORE the window's own handlers: a press on a vertex handle in edit
		// mode, a beachball, an armed symbol or a profile marker is that element's drag, never the globe's.
		if ((s->polyEdit >= 0 && polyHitHandle(s, x, y, 10.0) >= 0) || mecaHitAt(s, x, y) >= 0 ||
		    (s->symArmed >= 0 && symHitHandle(s, x, y, 16.0)) || profMarkHit(s, x, y)) return;
		double P[3];
		if (!streamPick(s, x, y, P)) return;                  // the press is over the sky: not a globe drag
		m->drag = true;  m->lastX = x;  m->lastY = y;         // the press itself runs on, untouched
	}
	else if (eid == vtkCommand::MouseMoveEvent) {
		if (!m->drag) return;
		if (streamDrag(s, m->lastX, m->lastY, x, y)) {
			m->lastX = x;  m->lastY = y;
			if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
			if (self) self->SetAbortFlagOnExecute(1);         // neither the gizmo nor the trackball turns it too
		}
	}
	else if (eid == vtkCommand::LeftButtonReleaseEvent) {
		m->drag = false;
	}
}

// ---- the COORDINATES under the pointer of a streaming window ----------------------------------------------
// The window's readout (onMouseMove, 10_geometry.cpp) speaks for the window's rasters and elements; while
// streaming, the base image is unchecked and the tiles are not elements, so it finds nothing on screen and
// clears the status bar — no coordinates at all. This observer runs AFTER it (priority -1 < its default 0)
// and, only when it left the status bar EMPTY, writes the lon/lat of the point under the pointer, found the
// way the picture is made (streamPick: the ray meets the sphere, or the flat map). A readout the window did
// write (an overlay, a symbol, a grid laid over the tiles) is never overwritten. Streaming windows only.
static void streamReadoutCB(vtkObject *caller, unsigned long, void *client, void *) {
	Scene *s = static_cast<Scene*>(client);
	if (!s || !sceneAlive(s) || !g_streamActive.count(s) || !s->win || !s->win->statusBar()) return;
	if (!s->win->statusBar()->currentMessage().isEmpty()) return;
	vtkRenderWindowInteractor *rwi = vtkRenderWindowInteractor::SafeDownCast(caller);
	if (!rwi) return;
	double P[3];
	if (!streamPick(s, rwi->GetEventPosition()[0], rwi->GetEventPosition()[1], P)) return;   // over the sky
	double lon = 0.0, lat = 0.0, z = 0.0;
	if (!sceneWorldToGeo(s, P, lon, lat, z)) return;
	if (lon > 180.0) lon -= 360.0;
	if (lon < -180.0) lon += 360.0;
	auto dms = [](double v, char pos, char neg) {
		const char h = v < 0.0 ? neg : pos;
		v = std::fabs(v);
		int d = (int)v;
		double mf = (v - d) * 60.0;
		int mi = (int)mf;
		double sc = (mf - mi) * 60.0;
		if (sc >= 59.995) { sc = 0.0;  if (++mi == 60) { mi = 0;  ++d; } }
		return QString("%1°%2'%3\"%4").arg(d).arg(mi, 2, 10, QChar('0')).arg(sc, 5, 'f', 2, QChar('0')).arg(QChar(h));
	};
	s->win->statusBar()->showMessage(QString("lon = %1    lat = %2      %3  %4")
		.arg(lon, 0, 'f', 6).arg(lat, 0, 'f', 6).arg(dms(lat, 'N', 'S')).arg(dms(lon, 'E', 'W')));
}

static void streamMouseAttach(Scene *s, bool on) {
	auto it = g_streamMouse.find(s);
	if (!on) {
		if (it == g_streamMouse.end()) return;
		StreamMouse *m = it->second;
		if (m->rwi) for (int i = 0; i < 4; ++i) if (m->tags[i]) m->rwi->RemoveObserver(m->tags[i]);
		delete m;
		g_streamMouse.erase(it);
		return;
	}
	if (it != g_streamMouse.end() || !s || !s->widget || !s->widget->renderWindow()) return;
	vtkRenderWindowInteractor *rwi = s->widget->interactor();
	if (!rwi) return;
	StreamMouse *m = new StreamMouse;
	m->rwi = rwi;
	m->cmd = vtkSmartPointer<vtkCallbackCommand>::New();
	m->cmd->SetCallback(streamMouseCB);
	m->cmd->SetClientData(s);
	m->tags[0] = rwi->AddObserver(vtkCommand::LeftButtonPressEvent, m->cmd, 20.0);   // above the gizmo's 10
	m->tags[1] = rwi->AddObserver(vtkCommand::MouseMoveEvent, m->cmd, 20.0);
	m->tags[2] = rwi->AddObserver(vtkCommand::LeftButtonReleaseEvent, m->cmd, 20.0);
	m->readCmd = vtkSmartPointer<vtkCallbackCommand>::New();
	m->readCmd->SetCallback(streamReadoutCB);
	m->readCmd->SetClientData(s);
	m->tags[3] = rwi->AddObserver(vtkCommand::MouseMoveEvent, m->readCmd, -1.0);   // after the window's readout (0)
	g_streamMouse[s] = m;
}
