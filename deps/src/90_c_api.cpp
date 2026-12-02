// ============================================================================
//  C API — the Julia bridge. Self-contained; ccall these from Julia.
// ============================================================================
#if defined(_WIN32)
#  define GMTVTK_API extern "C" __declspec(dllexport)
#else
#  define GMTVTK_API extern "C"
#endif

// Earth metrics for geographic grids: kMetersPerDegLat now lives in 00_includes.cpp, so the
// vertical normaliser (sceneZRefFor, 10_geometry.cpp) can derive itself from the horizontal scale.

// The VE every window opens at. A CONSTANT, and it stays one.
static const double kVEDefault = 1.0;

// Work out the base actor scales. NOTHING about the VE is CALCULATED anywhere -- not here, not from
// the grid's horizontal extent, not from its z span, not from the two together.
//
//   drawn height = z * zfac * ve
//     zfac : the scale of the HORIZONTAL dimensions (sceneZRefFor, 10_geometry.cpp) -- 1/111111 for
//            geographic (degrees of latitude per metre), 1 for Cartesian. Not computed here.
//     ve   : the user's own multiplier. Opens at 1 = TRUE SCALE, and only the user moves it.
//
// GONE, and not coming back (user's order, 2026-09-09, stated twice): `openingVE`, which computed an
// opening exaggeration as 0.1 * H / (zspan * zfac) -- a VE calculated from the grid's horizontal
// distances AND its vertical distances. That is exactly what is forbidden, whether the result lands
// in `zfac` (the old two-branch fit) or in `ve`. If a window opens looking flat, it is because the
// data IS flat at true scale, and raising the VE is the user's decision to make.
//
//   geographic: x,y are degrees -> xfac = cos(midlat) makes the lon axis the right physical width.
//   cartesian:  xfac = 1 (z assumed in the same unit as x,y).
static void computeScales(int geographic, double x0, double x1, double y0, double y1,
						  double zmin, double zmax,
						  double &xfac, double &zfac, double &ve0) {
	(void)x0; (void)x1; (void)zmin; (void)zmax;   // DELIBERATELY UNUSED: no VE is derived from them
	// HORIZONTAL basis only. xfac makes the x axis physically right against y.
	xfac = geographic ? std::max(1e-6, std::cos(0.5 * (y0 + y1) * vtkMath::Pi() / 180.0)) : 1.0;
	zfac = 1.0;                      // placeholder; sceneZRef() fills it before anything is drawn
	ve0  = kVEDefault;               // 1. A constant. Never a function of this grid's numbers.
}

// View a GMT.jl grid (non-blocking; pump gmtvtk_process_events to run the loop).
// `z` is the grid's z buffer, read WHERE IT LIES (never transposed by the host): `zlayout`=0 for
// GMT's own "BCB" (column-major, (iy,ix) at z[ix*ny+iy], row 0 = south), !=0 for "TRB" (row-major,
// row 0 = north) — see GridLay (10_geometry.cpp), which is the ONE place the two are resolved.
// (x0,x1,y0,y1) is its data range (y ascending). `geographic`!=0
// treats x,y as degrees (z assumed metres). NaN nodes are skipped.
// Returns an opaque figure handle (the Scene*); pass it to gmtvtk_add_overlay_h to add
// elements to THIS window later. The handle is valid until the window is closed.
GMTVTK_API void *gmtvtk_view_grid(const float *z, int nx, int ny, double x0, double x1, double y0, double y1, int geographic,
								 const double *cz, const double *crgb, int ncolor, const unsigned char *img,
								 int iw, int ih, int ibands, int edges, int triangulate, int image_only, const char *title,
								 int zlayout) {
	std::vector<unsigned char> capBuf;                 // the image's texture within its budget (capImageTexture)
	if (img && iw > 0 && ih > 0 && ibands > 0) img = capImageTexture(img, iw, ih, ibands, capBuf);
	double zmin = 0.0, zmax = 1.0;
	// Plain CPT grid (no drape, not a bare image) -> TILED render: no giant single polydata; the
	// tile actors are built in buildAndShow from z. Drape / image_only keep the single-polydata
	// path. Tiled path still needs the global z range (LUT + Z axis) -> one cheap scan, no alloc.
	const bool tiled = (img == nullptr) && (image_only == 0);
	vtkSmartPointer<vtkPolyData> pd;
	if (tiled) {
		zmin = 1e30; zmax = -1e30;
		for (vtkIdType k = 0, ntot = (vtkIdType)nx * ny; k < ntot; ++k) {
			const float zz = z[k];
			if (!std::isnan(zz)) { if (zz < zmin) zmin = zz; if (zz > zmax) zmax = zz; }
		}
		if (zmin > zmax) { zmin = 0.0; zmax = 1.0; }
	} else {
		pd = makeGridFromArray(z, nx, ny, x0, x1, y0, y1, zmin, zmax, triangulate != 0, /*wantTC=*/img != nullptr, zlayout);
	}
	double xfac, zfac, ve0;
	computeScales(geographic, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0);
	Scene *s = buildAndShow(pd, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0, cz, crgb, ncolor, img, iw, ih, ibands, edges, false, geographic, title,
	                        /*objname=*/nullptr, /*imageOnly=*/image_only != 0,
	                        /*gz=*/tiled ? z : nullptr, /*gnx=*/nx, /*gny=*/ny,
	                        /*blankStart=*/false, /*openFlat2D=*/image_only == 0,   // grids open in 2D from frame 1
	                        /*gzLayout=*/zlayout);
	if (s && !image_only && !tiled)                    // drape path: keep full-res z for hover/profile
		sceneSetGridLayer(s, z, nx, ny, x0, x1, y0, y1, 0.0, 0.0, zlayout);   // (tiled path already populated it in buildAndShow)
	// (grids already opened in flat-2D from frame 1 via buildAndShow's openFlat2D — no post-hoc switch,
	// no 3-D flash.)
	if (s && image_only) {
		// Bare image (imageOnly already set inside buildAndShow before the panel was built, so the
		// Scene Objects list has no "Surface"/"Image drape" rows). Open straight into a top-down
		// orthographic map. image_only==1 -> REFERENCED image: keep the X/Y (lon/lat) axes and
		// leave a margin so their labels stay on screen. image_only==2 -> PLAIN image (no georef):
		// hide the axes entirely and fill the viewport edge-to-edge.
		vtkCamera *cam = s->ren->GetActiveCamera();
		double fp[3]; cam->GetFocalPoint(fp);
		cam->SetViewUp(0.0, 1.0, 0.0);
		cam->SetPosition(fp[0], fp[1], fp[2] + 1.0);
		cam->ParallelProjectionOn();
		s->flat2d = true;                      // before the fit: the numbers it measures sit on their 2-D edges
		if (image_only == 2) {                 // plain image: no axes, maximize edge-to-edge
			s->baseAxes.shown = false;         // ITS OWN intent — rebuildAxisLabels re-derives the
			                                    // actor visibility every render, so a bare
			                                    // SetVisibility(0) here would be undone next frame
			fitSnapView(s, /*topMode=*/true);
		}
		else {                                 // referenced image: keep X/Y axes, leave a margin
			fitSnapView(s, /*topMode=*/true, /*fill=*/0.84);   // Z axis is hidden by the set's own
			                                    // flat/degenerate-Z rule (rebuildAxesFor)
		}
		// A bare image IS a 2D map: enter flat-2D so the toolbar/menu "Flat 2D" button shows
		// pressed and drag-rotation is locked. We're already in the top-down ortho view, so don't
		// re-run the enter-2D camera setup — just set the flag and prime the saved 3D state used
		// when the user later toggles to 3D (perspective view of the flat textured plane).
		s->flat2d = true;
		cam->GetPosition(s->sav_pos);
		cam->GetFocalPoint(s->sav_foc);
		s->sav_vup[0] = 0.0; s->sav_vup[1] = 1.0; s->sav_vup[2] = 0.0;
		s->sav_parallel = 0;        // 3D = perspective
		s->sav_ve       = s->ve;
		s->sav_surfLit  = false;    // image plane: unlit albedo
		if (s->giz) setGizmoVisible(*s->giz, false);
		if (s->act2D) s->act2D->setChecked(true);
		s->widget->renderWindow()->Render();
	}
	return s;
}

// View a point cloud (non-blocking). `xyz` = npts (x,y,z) triples in true data coords;
// the points are coloured by z through the CPT control nodes (cz[i] -> crgb[i], rgb 0..1;
// 0 = built-in ramp). (x0,x1,y0,y1) is the data range; geographic!=0 treats x,y as degrees
// (z metres). `pointsize` in px (<=0 = default). Ctrl+right-drag selects points (box marquee,
// toggle, Ctrl+Z undo); pick(r,g,b) is the highlight colour for the selected points.
// Returns the figure handle (Scene*); read the selection back with gmtvtk_get_selection.
static void configurePointCloud(Scene *s, vtkSmartPointer<vtkPolyData> pd, double pointsize,
                                double pickr, double pickg, double pickb);   // defined just below

GMTVTK_API void *gmtvtk_view_points(const double *xyz, int npts,
									const double *cz, const double *crgb, int ncolor,
									double x0, double x1, double y0, double y1, int geographic,
									double pointsize, double pickr, double pickg, double pickb,
									const char *title) {
	if (!xyz || npts <= 0)
		return nullptr;
	double zmin = 0.0, zmax = 1.0;
	auto pd = makePointCloud(xyz, npts, zmin, zmax);
	double xfac, zfac, ve0;
	computeScales(geographic, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0);
	Scene *s = buildAndShow(pd, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0,
							cz, crgb, ncolor, nullptr, 0, 0, 0, 0, true, geographic, title);
	if (!s)
		return nullptr;
	configurePointCloud(s, pd, pointsize, pickr, pickg, pickb);
	s->widget->renderWindow()->Render();
	return s;
}

// Turn a scene whose content was just built with buildSceneContent(pointCloud=true) into a real
// point-cloud display. THE one place the cloud look/behaviour is defined -- gmtvtk_view_points (own
// window) and gmtvtk_promote_points_h (empty launcher reused in place) both call it, so a cloud
// looks and behaves identically whichever door opened it (SACRED_LAW.md).
static void configurePointCloud(Scene *s, vtkSmartPointer<vtkPolyData> pd, double pointsize,
                                double pickr, double pickg, double pickb) {
	if (!s || !s->surf)
		return;
	s->surfCloud = true;      // the primary surface IS the data layer: colour bar + Z axis + readout
	                          // resolve through it (resolveActiveGrid, 50_scene.cpp)
	// Render as round points of the requested size (the Verts-only polydata draws as points).
	// Lighting OFF: the builder set a PBR material (for surfaces); shading N lit sphere
	// impostors per frame makes rotate/zoom crawl on big clouds. Flat CPT-coloured points
	// (round via the sphere impostor mask, but unlit) render far faster and read the same.
	s->surf->GetProperty()->SetRepresentationToPoints();
	s->surf->GetProperty()->SetPointSize(pointsize > 0.0 ? pointsize : 4.0);
	s->surf->GetProperty()->SetRenderPointsAsSpheres(false);  // plain GL_POINTS = one fast draw (sphere impostors are fill-heavy)
	s->surf->GetProperty()->LightingOff();
	s->surf->GetProperty()->SetInterpolationToFlat();
	// Bypass the builder's vtkPolyDataNormals stage (useless for unlit points) -> the mapper
	// draws the cloud polydata directly.
	if (auto *m = vtkPolyDataMapper::SafeDownCast(s->surf->GetMapper()))
		m->SetInputData(pd);
	// Ctrl+right-drag rubber-band selection over this cloud.
	enableRubberBand(s, pd, pickr, pickg, pickb);
	// Scene Objects was filled by the builder BEFORE the window knew it holds a cloud: rebuilt now, so the
	// cloud has its own group (icon, Points row, menus) and is never listed as a grid surface
	rebuildSceneObjects(s);
}

// Promote an EMPTY launcher window into a full point-cloud viewer IN PLACE (same window), the
// cloud becoming the window's PRIMARY surface: CPT colouring by z, colour bar, its own X/Y/Z axes,
// VE gizmo, LOD interaction, rubber-band selection. Mirrors gmtvtk_promote_fv_h / _surface_h --
// recompute the scene through buildSceneContent, the EXACT same builder gmtvtk_view_points uses,
// so a dropped .laz and `view_points(D)` produce the same display. Returns 1 (window reused) or
// 0 (declined: not an empty launcher -> the caller falls back to an overlay).
GMTVTK_API int gmtvtk_promote_points_h(void *handle, const double *xyz, int npts,
                                       const double *cz, const double *crgb, int ncolor,
                                       double x0, double x1, double y0, double y1, int geographic,
                                       double pointsize, double pickr, double pickg, double pickb,
                                       const char *objname) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xyz || npts <= 0)
		return 0;
	if (!s->emptyStart)                       // a window with real data keeps it; caller overlays instead
		return 0;

	double zmin = 0.0, zmax = 1.0;
	auto pd = makePointCloud(xyz, npts, zmin, zmax);
	double xfac, zfac, ve0;
	computeScales(geographic, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0);

	// buildSceneContent's caller contract: imageOnly, x0..y1, zmin/zmax, xfac/zfac/ve set first.
	s->x0 = x0; s->x1 = x1; s->y0 = y0; s->y1 = y1; s->zmin = zmin; s->zmax = zmax;
	s->xfac = xfac; s->zfac = zfac; s->ve = ve0;
	s->imageOnly = false;
	s->surfName  = (objname && objname[0]) ? objname : "";

	// A cloud is a 3-D object, and the launcher is sitting in flat-2D ORTHO. Switch to perspective
	// BEFORE buildSceneContent, not after: its default-view block (ResetCamera + 35deg + Zoom 1.5)
	// frames the data through whatever projection is active, so fitting under ortho and flipping to
	// perspective afterwards left the cloud clipped and off-centre.
	s->flat2d = false;
	if (s->act2D) s->act2D->setChecked(false);
	if (vtkCamera *cam = s->ren->GetActiveCamera()) cam->ParallelProjectionOff();

	buildSceneContent(s, pd, x0, x1, y0, y1, cz, crgb, ncolor, nullptr, 0, 0, 0,
	                  /*edges=*/0, /*pointCloud=*/true, geographic, nullptr, 0, 0, /*blankStart=*/false);
	s->emptyStart = false;

	// Rebuild the gizmo against the REAL data (the launcher's was sized for the 0..1 placeholder).
	s->giz = enableGizmo(s, 0.01);   // teardown already done inside buildSceneContent (before its camera fit)

	// applyShading FIRST, configurePointCloud AFTER it -- the same order a fresh window uses
	// (buildAndShow runs applyShading internally, then gmtvtk_view_points configures the cloud).
	// applyShading's applySurfStyle re-asserts the PBR/lit material on s->surf, so running it AFTER
	// the cloud config re-lit the points and washed the CPT colours out to a pale IBL tint.
	applyShading(s);
	configurePointCloud(s, pd, pointsize, pickr, pickg, pickb);
	// Only now (surfCloud set) does the cloud resolve as the active layer -> the bar targets it, and
	// the Scene Objects rows are built against the bar that actually ends up on screen.
	refreshGridColorbar(s);
	rebuildSceneObjects(s);
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// View an arbitrary GMTfv mesh (solids / polygons; non-blocking). `xyz` = nv vertex triples
// (true coords); `nfaces` polygon cells given by corner counts sides[nfaces] + flat 0-based
// corner ids indices[sum(sides)]. `facergb` (nfaces*3, 0..255) gives flat per-face colours and
// `vertrgb` (nv*3, 0..255) smooth per-vertex ones (a mesh file's own colours); pass both null +
// CPT nodes (cz[ncolor]/crgb[ncolor*3], 0 = built-in ramp) to colour per-vertex by
// z. (x0,x1,y0,y1,z0,z1) is the data bbox (z0,z1 label the Z axis). geographic!=0 -> lon/lat
// axis titles. zscale = vertical exaggeration (GMTfv.zscale; <=0 -> 1). edges!=0 draws cell
// wires (toggle live with 'e'). Returns the figure handle (Scene*), valid until the window closes.
GMTVTK_API void *gmtvtk_view_fv(const double *xyz, int nv, const int *sides, int nfaces,
								const int *indices, const unsigned char *facergb,
								const unsigned char *vertrgb, const double *facez,
								const double *cz, const double *crgb, int ncolor,
								double x0, double x1, double y0, double y1, double z0, double z1,
								int geographic, double zscale, int edges, const char *title,
								const char *objname) {
	if (!xyz || nv <= 0 || !sides || !indices || nfaces <= 0)
		return nullptr;
	double zmin, zmax;
	auto pd = makeFvMesh(xyz, nv, sides, nfaces, indices, facergb, vertrgb, facez, zmin, zmax);
	// Four colouring modes -- see fvApplyColorMode, which owns what each one does to the mapper.
	// `vdirect` keeps the SMOOTH-normal surface buildAndShow made: per-vertex colours are an
	// interpolated quantity, and splitting the normals at 30 degrees would facet a scanned model.
	const bool   direct  = (facergb != nullptr);
	const bool   vdirect = (!direct && vertrgb != nullptr);
	const bool   cellz   = (!direct && !vdirect && facez != nullptr);
	const int    nc = (direct || vdirect) ? 0 : ncolor;   // explicit colours override any CPT
	const double ve = (zscale > 0.0) ? zscale : 1.0; // GMTfv.zscale already resolves the exaggeration
	// objname (named solid e.g. "Torus") labels the Scene Objects checkbox; buildAndShow sets it
	// BEFORE the panel is built so the checkbox is created once with the right name (no overlap).
	// trueScaleMesh: an FV mesh's z is the SAME unit as its x,y (a unit sphere is 2 wide and 2 tall),
	// so it must NOT go through the grid relief normaliser -- that is what flattened solids into
	// cookies. zscale (= ve) stays the one and only exaggeration. See Scene::fvTrueScale.
	Scene *s = buildAndShow(pd, x0, x1, y0, y1, z0, z1, 1.0, 1.0, ve,
							nc ? cz : nullptr, nc ? crgb : nullptr, nc,
							nullptr, 0, 0, 0, edges, false, geographic, title, objname,
							/*imageOnly=*/false, /*gz=*/nullptr, /*gnx=*/0, /*gny=*/0,
							/*blankStart=*/false, /*openFlat2D=*/false, /*gzLayout=*/0,
							/*trueScaleMesh=*/true);
	if (!s)
		return nullptr;
	if (direct || vdirect || cellz) {
		auto *m = vtkPolyDataMapper::SafeDownCast(s->surf->GetMapper());
		if (direct || cellz) {
			// Faceted normals (sharp solid edges, split at >30deg), replacing buildAndShow's
			// smooth-normal surface path. Kept alive by the mapper's input connection. NOT for
			// per-vertex colours, which are smooth by definition.
			vtkNew<vtkPolyDataNormals> fn;
			fn->SetInputData(pd);
			fn->SplittingOn();
			fn->SetFeatureAngle(30.0);
			fn->ConsistencyOn();
			if (m) m->SetInputConnection(fn->GetOutputPort());
		}
		fvApplyColorMode(m, direct, vdirect, cellz);
		if ((direct || vdirect) && s->bar) setColorbarVisible(s, false);  // explicit colours have no z legend
		// Matte (no specular) so the data colour reads true, not a glossy sheen. (This was NOT the
		// grey-cell cause — that was the cell-data texture path — but a colormap mesh still
		// reads better matte.) applyShading honours s->matteSurf on every re-apply.
		s->matteSurf = true;
		applyShading(s);
		s->widget->renderWindow()->Render();
	}
	return s;
}

// Build a named GMT solid (cube/sphere/torus/…) INTO an existing window IN PLACE — the 3-D Bodies
// toolbar path. Reuses the SAME window (no new window) when it is an empty launcher OR already holds a
// body-button solid (then the old body is REPLACED). A window showing REAL data (grid/image/points/
// poly-mesh) is left untouched and we return 0, so the host instead opens the solid in its own window
// (gmtvtk_view_fv). Mirrors gmtvtk_promote_surface_h: recompute the scene through buildSceneContent —
// the EXACT same build path gmtvtk_view_fv uses — so nothing drifts. Returns 1 (reused) / 0 (declined).
GMTVTK_API int gmtvtk_promote_fv_h(void *handle,
								   const double *xyz, int nv, const int *sides, int nfaces,
								   const int *indices, const unsigned char *facergb,
								   const unsigned char *vertrgb, const double *facez,
								   const double *cz, const double *crgb, int ncolor,
								   double x0, double x1, double y0, double y1, double z0, double z1,
								   int geographic, double zscale, int edges, const char *objname) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xyz || nv <= 0 || !sides || !indices || nfaces <= 0)
		return 0;
	// Only an empty launcher OR a window already holding a body-button solid may be reused; a window
	// with real data declines (return 0) so the caller opens the solid in a fresh window instead.
	if (!s->emptyStart && !s->fvSolid)
		return 0;

	double zmin, zmax;
	auto pd = makeFvMesh(xyz, nv, sides, nfaces, indices, facergb, vertrgb, facez, zmin, zmax);
	const bool   direct  = (facergb != nullptr);
	const bool   vdirect = (!direct && vertrgb != nullptr);
	const bool   cellz   = (!direct && !vdirect && facez != nullptr);
	const int    nc = (direct || vdirect) ? 0 : ncolor;
	const double ve = (zscale > 0.0) ? zscale : 1.0;

	// FV uses UNIT horizontal scale + zscale as VE (matches gmtvtk_view_fv: buildAndShow(...,1,1,ve,...)).
	// The CALLER's contract for buildSceneContent: set imageOnly, x0..y1, zmin/zmax, xfac/zfac/ve first.
	s->x0 = x0; s->x1 = x1; s->y0 = y0; s->y1 = y1; s->zmin = z0; s->zmax = z1;
	s->xfac = 1.0; s->zfac = 1.0; s->ve = ve;
	s->imageOnly = false;
	s->surfName  = (objname && objname[0]) ? objname : "";

	buildSceneContent(s, pd, x0, x1, y0, y1, nc ? cz : nullptr, nc ? crgb : nullptr, nc,
					  nullptr, 0, 0, 0, edges, false, geographic, nullptr, 0, 0, /*blankStart=*/false,
					  /*gzLayout=*/0, /*trueScaleMesh=*/true);   // true coords: no relief normalising (see gmtvtk_view_fv)

	// SAME post-step as gmtvtk_view_fv, replacing buildSceneContent's smooth-normal surface for the
	// FACETED modes only, then the ONE colour-mode function both doors share.
	if (direct || vdirect || cellz) {
		auto *m = vtkPolyDataMapper::SafeDownCast(s->surf->GetMapper());
		if (direct || cellz) {
			vtkNew<vtkPolyDataNormals> fn;
			fn->SetInputData(pd);
			fn->SplittingOn();
			fn->SetFeatureAngle(30.0);
			fn->ConsistencyOn();
			if (m) m->SetInputConnection(fn->GetOutputPort());
		}
		fvApplyColorMode(m, direct, vdirect, cellz);
		if ((direct || vdirect) && s->bar) setColorbarVisible(s, false);
		s->matteSurf = true;
	}

	s->emptyStart = false;
	s->fvSolid    = true;     // window now holds a body-button solid -> the next body click REPLACES it

	// Rebuild the gizmo from scratch against the REAL surface (the launcher's was sized for the 0..1
	// placeholder), exactly as gmtvtk_promote_surface_h does for a promoted grid.
	s->giz = enableGizmo(s, 0.01);   // teardown already done inside buildSceneContent (before its camera fit)

	// A solid is 3-D: leave flat2d OFF, refresh the 2D/3D toolbar icon, force perspective (the launcher
	// opened in flat-2D ortho), and re-show the Shading dock folded (the launcher hid it with no body).
	s->flat2d = false;
	if (s->act2D) s->act2D->setChecked(false);
	if (vtkCamera *cam = s->ren->GetActiveCamera()) cam->ParallelProjectionOff();
	if (s->shadeDock && s->shadeFoldBar) {
		if (QWidget *body = s->shadeDock->widget()) body->setVisible(false);
		s->shadeFoldBar->folded    = true;
		s->shadeFoldBar->openWidth = 240;
		s->shadeFoldBar->updateGeometry();
		s->shadeFoldBar->update();
		s->shadeDock->setVisible(true);
		if (s->win)
			s->win->resizeDocks({s->shadeDock}, {s->shadeFoldBar->sizeHint().width()}, Qt::Horizontal);
	}

	rebuildSceneObjects(s);
	applyShading(s);
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Number of points currently selected (Ctrl+right-drag) in a point-cloud figure.
GMTVTK_API int gmtvtk_selection_count(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	return (int)s->rbSel.size();
}

// Copy up to `n` selected point ids (0-based, into the cloud passed to view_points) into
// `out`. Returns the number copied.
GMTVTK_API int gmtvtk_get_selection(void *handle, int *out, int n) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !out)
		return 0;
	int k = 0;
	for (vtkIdType id : s->rbSel) {
		if (k >= n) break;
		out[k++] = (int)id;
	}
	return k;
}

// The selected points themselves, in TRUE data coords (x,y,z triples, the order of
// gmtvtk_get_selection's ids), up to `n` points. Returns the number copied. For a cloud opened by a
// drop / File > Open, where the host holds no copy of the data to index into.
GMTVTK_API int gmtvtk_get_selection_xyz(void *handle, double *xyz, int n) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xyz || !s->cloudPD || !s->cloudPD->GetPoints())
		return 0;
	vtkPoints *pts = s->cloudPD->GetPoints();
	const vtkIdType np = pts->GetNumberOfPoints();
	int k = 0;
	for (vtkIdType id : s->rbSel) {
		if (k >= n) break;
		if (id >= np) continue;
		pts->GetPoint(id, xyz + 3 * k);
		++k;
	}
	return k;
}

// The REPL side of a cloud selection (src/points.jl): called with (window, count) after every change.
GMTVTK_API void gmtvtk_set_cloud_selection_callback(void *fn) {
	g_juliaCloudSel = reinterpret_cast<JuliaCloudSelFn>(fn);
}

// Set the visibility of an extra object (dropped/added grid or image) found by its Scene Objects
// name. Used to add a "layerN" blank grid HIDDEN: it still gets a (unchecked) Scene Objects
// row, but its surface is not drawn. Re-renders + rebuilds the panel so the checkbox tracks it.
GMTVTK_API int gmtvtk_set_object_visible(void *handle, const char *name, int vis) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name)
		return 0;
	for (auto &ex : s->extras) {
		if (ex.name != name) continue;
		rasterLayerSetVisible(s, ex, vis != 0);   // WHOLE layer: actor + drape + its own axes intent
		rebuildAxisLabels(s);
		// ANY raster's visibility change retargets the bar — grid OR image. An indexed image owns a bar
		// too (its palette legend), and refreshGridColorbar is the ONE function that decides which bar,
		// if any, is on screen. Gating it on !isImage made this shared operation do nothing for one
		// element type (SACRED_LAW.md): hiding the Ocean Color browse picture left its legend standing
		// in a window with nothing else in it.
		refreshGridColorbar(s);
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	// The BASE surface goes through this SAME setter — not a parallel show/hide pair. gmtvtk_hide_surface
	// could only hide, and gmtvtk_hide_other_grids already treats base + extras uniformly, so anything
	// that unchecked the base (the derived-variable display law: "the source is UNCHECKED") had no way
	// to check it back. "" means the window's primary, the same convention _find_object_named uses.
	if (s->surf && (!*name || s->surfName == name)) {
		baseLayerSetVisible(s, vis != 0);
		rebuildAxisLabels(s);
		refreshGridColorbar(s);
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	return 0;
}

// The polydata a single-mesh grid actor was built from (makeGridFromArray): the mapper's own input,
// or the input of the vtkPolyDataNormals between them (the draped path). Its points are TRUE coords.
static vtkPolyData *gridMeshPD(vtkActor *a) {
	vtkPolyDataMapper *m = a ? vtkPolyDataMapper::SafeDownCast(a->GetMapper()) : nullptr;
	if (!m) return nullptr;
	if (vtkPolyDataNormals *nf = vtkPolyDataNormals::SafeDownCast(m->GetInputAlgorithm()))
		return vtkPolyData::SafeDownCast(nf->GetInputDataObject(0, 0));
	return m->GetInput();
}

// Move every point of a mesh from the old x/y frame onto the new one (an affine map per axis), z kept.
static void meshRemapXY(vtkPolyData *pd, double ox0, double ox1, double oy0, double oy1,
                        double nx0, double nx1, double ny0, double ny1) {
	if (!pd || !pd->GetPoints() || ox1 == ox0 || oy1 == oy0) return;
	vtkPoints *P = pd->GetPoints();
	const double kx = (nx1 - nx0) / (ox1 - ox0), ky = (ny1 - ny0) / (oy1 - oy0);
	for (vtkIdType i = 0, n = P->GetNumberOfPoints(); i < n; ++i) {
		double p[3]; P->GetPoint(i, p);
		P->SetPoint(i, nx0 + (p[0] - ox0) * kx, ny0 + (p[1] - oy0) * ky, p[2]);
	}
	P->Modified();
	pd->Modified();
}

// After a layer's frame moved: everything that is DERIVED from frames re-reads them.
static int gridFrameSettle(Scene *s) {
	applyVE(s);                                  // cube boxes + scaled actors on the new bounds
	nanPlaneUpdate(s);                           // the hole backdrop spans the new extent
	refreshGridColorbar(s);                      // also re-routes the hover readout's footprint
	rebuildAxisLabels(s);
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// NEW COORDINATES, SAME GRID: move a grid layer's x/y frame IN PLACE — the base ("" or its own name)
// or an extra by name. The nodes, their z, the palette, the actor, its Scene Objects row, its
// visibility and its place in the pile are all untouched; only where the nodes stand changes. This
// is what a registration toggle is (grdedit -T: same nodes, region moved half a cell — nested.jl
// `_nested_gridline_base!`), so it must not cost the layer anything else. The tiled pyramid is
// rebuilt on the new frame (its nodes carry their centres), a single mesh has its points remapped,
// and the layer's own axes are re-framed to its new extent. Returns 1 done, 0 no such grid.
GMTVTK_API int gmtvtk_set_grid_frame_h(void *handle, const char *name,
                                       double x0, double x1, double y0, double y1) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !(x1 > x0) || !(y1 > y0))
		return 0;
	for (auto &ex : s->extras) {
		if (ex.isImage || ex.name != name || ex.gnx < 2 || ex.gny < 2) continue;
		if (ex.lodRoot) {
			extraLodFree(ex);
			ex.lodRoot = buildQuadNode(0, ex.gnx - 1, 0, ex.gny - 1, 0,
			                           x0, (x1 - x0) / (ex.gnx - 1), y0, (y1 - y0) / (ex.gny - 1));
		}
		else
			meshRemapXY(gridMeshPD(ex.actor), ex.gx0, ex.gx1, ex.gy0, ex.gy1, x0, x1, y0, y1);
		ex.gx0 = x0; ex.gx1 = x1; ex.gy0 = y0; ex.gy1 = y1;
		if (ex.lodRoot) refineExtraLod(s, ex);
		axesSetFrame(ex.ax, x0, x1, y0, y1, ex.zmin, ex.zmax, ex.geog);
		return gridFrameSettle(s);
	}
	if (s->surf && !s->gridZ.empty() && s->gnx > 1 && s->gny > 1 && (!*name || s->surfName == name)) {
		if (s->quadRoot) {
			freeSubtreeActors(s, s->quadRoot);
			quadFreeTree(s->quadRoot);
		}
		else
			meshRemapXY(gridMeshPD(s->surf), s->gx0, s->gx1, s->gy0, s->gy1, x0, x1, y0, y1);
		s->gx0 = x0; s->gx1 = x1; s->gy0 = y0; s->gy1 = y1;
		s->gdx = (x1 - x0) / (s->gnx - 1);
		s->gdy = (y1 - y0) / (s->gny - 1);
		s->x0 = x0; s->x1 = x1; s->y0 = y0; s->y1 = y1;
		if (s->quadRoot) {
			s->quadRoot = buildQuadNode(0, s->gnx - 1, 0, s->gny - 1, 0, x0, s->gdx, y0, s->gdy);
			refineQuadtree(s);
		}
		axesSetFrame(s->baseAxes, x0, x1, y0, y1, s->baseAxes.z0, s->baseAxes.z1, s->baseAxes.geog);
		sceneRedrapeImages(s);                   // images draped on the base follow its nodes
		return gridFrameSettle(s);
	}
	return 0;
}

// Add a GMTdataset overlay to the most-recent window (call right after gmtvtk_view_grid).
// `xyz` = npts triples (x,y,z) in true data coords; `segoff` = nseg+1 segment offsets;
// mode 0 = points, 1 = polylines. rgb in 0..1; linewidth/pointsize in px (<=0 = default).
GMTVTK_API void gmtvtk_add_overlay(const double *xyz, int npts, const int *segoff, int nseg,
								   int mode, double r, double g, double b,
								   double linewidth, double pointsize) {
	addOverlay(g_lastScene, xyz, npts, segoff, nseg, mode, r, g, b, linewidth, pointsize);
}

// Add an overlay to a SPECIFIC window by its handle (from gmtvtk_view_grid). Lets the
// host add points/lines to an existing figure that is no longer the most-recent one.
// A stale handle (window already closed) is silently ignored. Returns 1 if added, 0 if
// the handle is dead. addOverlay re-renders, so the new elements appear immediately.
GMTVTK_API int gmtvtk_add_overlay_h(void *handle, const double *xyz, int npts, const int *segoff, int nseg,
								   int mode, double r, double g, double b,
								   double linewidth, double pointsize, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	addOverlay(s, xyz, npts, segoff, nseg, mode, r, g, b, linewidth, pointsize, name);
	return 1;
}

// Same as gmtvtk_add_overlay_ex_h (groupName folds Scene Objects rows sharing it under one
// collapsible parent with hide-all/Remove-all -- SACRED_LAW.md: "each file creates its own master
// handle"), plus an optional INTERIOR point swarm (x,y,z, `nInterior` points -- null/0 for none)
// stashed on the new overlay instead of being added to the scene. SHAPENC "bounded ensemble"
// support (shapenc.jl/drop.jl): Mirone's own convention is to plot only an ensemble's OUTER/INNER
// boundary polygon, not its raw point swarm -- the swarm rides along on the OUT polygon's Overlay
// (Overlay::interiorXYZ, 10_geometry.cpp) until the user picks "Plot interior points" in its Scene
// Objects context menu (popupLineObjectMenu, 55_lineprops.cpp), which adds it as its own ordinary
// points overlay (in the SAME group) via this SAME addOverlay() -- one function, not a fork.
// `isShapencBoundary` marks the new overlay as a coverage boundary, not a measurable line --
// Overlay::isShapencBoundary (10_geometry.cpp) -- so its context menu drops "Line length…"/
// "Azimuth…"/"Convert to points" (popupLineObjectMenu, 55_lineprops.cpp; user: these make no sense
// on a SHAPENC OUT/IN polygon). Pass it for BOTH the OUT polygon and its IN holes -- all of a
// bounded ensemble's boundary rows, not just the outer ring.
GMTVTK_API int gmtvtk_add_overlay_bounded_h(void *handle, const double *xyz, int npts, const int *segoff, int nseg,
									   int mode, double r, double g, double b,
									   double linewidth, double pointsize, const char *name, const char *groupName,
									   const double *interiorXYZ, int nInterior, int isShapencBoundary) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	addOverlay(s, xyz, npts, segoff, nseg, mode, r, g, b, linewidth, pointsize, name, groupName, nullptr,
	           interiorXYZ, nInterior, isShapencBoundary != 0);
	return 1;
}

// Fill caller-allocated `out` (n points -> 3n doubles) with an overlay's raw x,y,z, found by its
// actor pointer -- ALL in-process, no file (project rule: never write a temp file). COLUMN-MAJOR
// (out[0..n)=x, out[n..2n)=y, out[2n..3n)=z), NOT interleaved per-point -- so the Julia caller can
// `reshape(buf, n, 3)` straight into an n×3 Matrix with ZERO copy (matches Julia's own column-major
// layout exactly); an interleaved fill would force a real copy/transpose on the Julia side to
// un-interleave it, which is exactly the wasted work this is avoiding by not going through a file.
// Used by "Point cloud view" (55_lineprops.cpp) to hand a SHAPENC interior-points overlay's swarm to
// Julia's view_points; `n` must match the overlay's actual point count exactly (the caller already
// knows it -- it built the menu action from the same vtkPoints this reads). Returns 1 on success, 0
// if the actor/overlay isn't found or `n` doesn't match.
GMTVTK_API int gmtvtk_overlay_points_h(void *handle, void *actorPtr, double *out, int n) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !actorPtr || !out || n <= 0)
		return 0;
	vtkActor *a = static_cast<vtkActor*>(actorPtr);
	for (auto &ov : s->overlays) {
		if (ov.actor.Get() != a || !ov.baseLine)
			continue;
		vtkPoints *pts = ov.baseLine->GetPoints();
		if (!pts || (int)pts->GetNumberOfPoints() != n)
			return 0;
		for (int i = 0; i < n; ++i) {
			double p[3]; pts->GetPoint(i, p);
			out[i] = p[0]; out[n + i] = p[1]; out[2*n + i] = p[2];
		}
		return 1;
	}
	return 0;
}

// Extended form of gmtvtk_add_overlay_h: also tags the overlay with a Scene Objects GROUP name
// (rebuildSceneObjects folds every overlay sharing the same non-empty group under one collapsible
// parent row -- same fold the slip-model patches use) and, for line mode, a per-SEGMENT hover info
// block: nseg records joined by RS ('\x1e', the gmtvtk_add_symbols_h `info` convention), shown as a
// tooltip when the cursor hovers that segment (pickOverlayAt's segment index). groupName/info may
// be null/"" (behaves exactly like gmtvtk_add_overlay_h). Used by Geography > Plate boundaries
// (7 boundary-type layers, one group, each segment carrying its own type/velocity/plate-pair text).
// UNLIKE gmtvtk_add_overlay_h, `linewidth` here is in POINTS, not device pixels -- this is the
// user-facing unit everywhere else a line width is entered (the Line Properties dialog's width
// box, 55_lineprops.cpp) -- converted to px with the SAME dpi/72 formula that dialog uses, so a
// layer added here reads back the exact width a user would have typed. `pointsize` (points-mode
// overlays only) is unchanged, still px. Returns 1 if added.
GMTVTK_API int gmtvtk_add_overlay_ex_h(void *handle, const double *xyz, int npts, const int *segoff, int nseg,
								      int mode, double r, double g, double b,
								      double linewidth, double pointsize,
								      const char *name, const char *groupName, const char *info) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	double dpi = 72.0;
	if (s->widget && s->widget->renderWindow() && s->widget->renderWindow()->GetDPI() > 0)
		dpi = s->widget->renderWindow()->GetDPI();
	const double pxPerPt = dpi / 72.0;
	addOverlay(s, xyz, npts, segoff, nseg, mode, r, g, b, linewidth * pxPerPt, pointsize, name, groupName, info);
	return 1;
}

// Same as gmtvtk_add_overlay_ex_h, plus `noConvertToPoints`: suppresses ONLY the "Convert to
// points"/"Convert to line" context-menu item (Overlay::noConvertToPoints, 10_geometry.cpp) --
// unlike gmtvtk_add_overlay_bounded_h's isShapencBoundary, "Line length…"/"Azimuth…" stay. Also
// `zIsPlaceholder`: the caller's source was 2-column (x,y only), z=0 is a stored-geometry filler,
// not real data -- showLineDataTable (55_lineprops.cpp) must show only #/X/Y, never invent a Z
// column (Overlay::zIsPlaceholder). Used by Geography > Magnetic isochrons > GPlates (a coverage
// line you'd still want to measure, just never scatter to points, and whose source truly has no
// z). Returns 1 if added.
GMTVTK_API int gmtvtk_add_overlay_ex2_h(void *handle, const double *xyz, int npts, const int *segoff, int nseg,
								      int mode, double r, double g, double b,
								      double linewidth, double pointsize,
								      const char *name, const char *groupName, const char *info,
								      int noConvertToPoints, int zIsPlaceholder) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	double dpi = 72.0;
	if (s->widget && s->widget->renderWindow() && s->widget->renderWindow()->GetDPI() > 0)
		dpi = s->widget->renderWindow()->GetDPI();
	const double pxPerPt = dpi / 72.0;
	addOverlay(s, xyz, npts, segoff, nseg, mode, r, g, b, linewidth * pxPerPt, pointsize, name, groupName, info,
	           nullptr, 0, false, false, noConvertToPoints != 0, zIsPlaceholder != 0);
	return 1;
}

// Same as gmtvtk_add_overlay_ex2_h, plus `noDataTable`: suppresses "Show data table…" entirely
// (Overlay::noDataTable, 10_geometry.cpp) -- for overlays whose raw per-vertex table is meaningless
// to the user (e.g. Geophysics > Magnetics > Import *.gmt/*.nc cruise tracks: thousands of raw nav
// fixes). Returns 1 if added.
GMTVTK_API int gmtvtk_add_overlay_ex3_h(void *handle, const double *xyz, int npts, const int *segoff, int nseg,
								      int mode, double r, double g, double b,
								      double linewidth, double pointsize,
								      const char *name, const char *groupName, const char *info,
								      int noConvertToPoints, int zIsPlaceholder, int noDataTable) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	double dpi = 72.0;
	if (s->widget && s->widget->renderWindow() && s->widget->renderWindow()->GetDPI() > 0)
		dpi = s->widget->renderWindow()->GetDPI();
	const double pxPerPt = dpi / 72.0;
	addOverlay(s, xyz, npts, segoff, nseg, mode, r, g, b, linewidth * pxPerPt, pointsize, name, groupName, info,
	           nullptr, 0, false, false, noConvertToPoints != 0, zIsPlaceholder != 0, noDataTable != 0);
	return 1;
}

// Same as gmtvtk_add_overlay_ex3_h, plus `vertexInfo`: per-VERTEX hover text, npts records joined by
// RS ('\x1e'), one per point -- the finer-grained twin of `info` (which is per-SEGMENT). Used by a
// dropped "x y text" table (drop.jl's `_ds_vertex_texts`, gmtread's own trailing text column): the
// line drawn on top of a referenced grid/image gets per-point hover text (pickOverlayInfoAt,
// 10_geometry.cpp) AND its Scene Objects context menu offers "Show point labels" (55_lineprops.cpp)
// to plot that same text as billboard labels, exactly like Geography's city names. NULL/"" behaves
// exactly like gmtvtk_add_overlay_ex3_h. Returns 1 if added.
GMTVTK_API int gmtvtk_add_overlay_ex4_h(void *handle, const double *xyz, int npts, const int *segoff, int nseg,
								      int mode, double r, double g, double b,
								      double linewidth, double pointsize,
								      const char *name, const char *groupName, const char *info,
								      int noConvertToPoints, int zIsPlaceholder, int noDataTable,
								      const char *vertexInfo) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	double dpi = 72.0;
	if (s->widget && s->widget->renderWindow() && s->widget->renderWindow()->GetDPI() > 0)
		dpi = s->widget->renderWindow()->GetDPI();
	const double pxPerPt = dpi / 72.0;
	addOverlay(s, xyz, npts, segoff, nseg, mode, r, g, b, linewidth * pxPerPt, pointsize, name, groupName, info,
	           nullptr, 0, false, false, noConvertToPoints != 0, zIsPlaceholder != 0, noDataTable != 0,
	           nullptr, 0, 0.0, false, vertexInfo);
	return 1;
}

// A modal question over this window with TWO named answers: returns 0 for `first`, 1 for `second`, -1
// when the box is closed without either. For a host decision that is the user's to make (drop.jl: split
// a vector file into one handle per category, or keep it as one). `second` is the default button.
GMTVTK_API int gmtvtk_ask_two_choices_h(void *handle, const char *title, const char *text,
                                        const char *first, const char *second) {
	Scene *s = static_cast<Scene*>(handle);
	QWidget *parent = sceneAlive(s) ? static_cast<QWidget*>(s->win) : nullptr;
	QMessageBox box(parent);
	box.setIcon(QMessageBox::Question);
	box.setWindowTitle(QString::fromUtf8(title ? title : ""));
	box.setText(QString::fromUtf8(text ? text : ""));
	QPushButton *a = box.addButton(QString::fromUtf8(first && first[0] ? first : "Yes"), QMessageBox::AcceptRole);
	QPushButton *b = box.addButton(QString::fromUtf8(second && second[0] ? second : "No"), QMessageBox::RejectRole);
	box.setDefaultButton(b);
	box.exec();
	if (box.clickedButton() == a) return 0;
	if (box.clickedButton() == b) return 1;
	return -1;
}

// A modal Save-as dialog over this window, for a host that has to ask WHERE to write (grid calculator:
// a result too big to display, written to disk instead). `seed` is the proposed file name, or a full
// path when the host knows a fitting folder; a bare name opens in the remembered default folder, and
// with none remembered in Documents — never in the program folder Qt would pick by itself. `filter`
// is a Qt filter string ("GeoTIFF (*.tiff);;All files (*)"). The chosen path (UTF-8) goes into `out`;
// returns its byte length, or 0 when the dialog was cancelled (or `out` is too small for the path).
GMTVTK_API int gmtvtk_ask_save_path_h(void *handle, const char *title, const char *seed, const char *filter,
                                      char *out, int outlen) {
	if (!out || outlen <= 0) return 0;
	out[0] = 0;
	Scene *s = static_cast<Scene*>(handle);
	QWidget *parent = sceneAlive(s) ? static_cast<QWidget*>(s->win) : nullptr;
	const QString name = QString::fromUtf8(seed ? seed : "");
	QString start = QFileInfo(name).isAbsolute() ? name : prefStartDir(name);
	if (!QFileInfo(start).isAbsolute())
		start = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(start);
	const QString fn = QFileDialog::getSaveFileName(parent, QString::fromUtf8(title ? title : "Save"), start,
	                                                QString::fromUtf8(filter ? filter : ""));
	if (fn.isEmpty()) return 0;
	rememberStartDir(fn);
	const QByteArray u = QDir::toNativeSeparators(fn).toUtf8();
	if (u.size() >= outlen) return 0;
	std::memcpy(out, u.constData(), (size_t)u.size() + 1);
	return (int)u.size();
}

// Fill (on=1) or unfill the line overlay(s) called `name` — the host's door to the SAME
// overlaySetFilled the "Fill polygons" menu item runs. Returns how many overlays matched.
GMTVTK_API int gmtvtk_overlay_set_filled_h(void *handle, const char *name, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	std::vector<vtkActor*> hits;
	for (auto &ov : s->overlays) if (ov.actor && ov.mode == 1 && ov.name == name) hits.push_back(ov.actor.Get());
	for (vtkActor *a : hits) overlaySetFilled(s, a, on != 0);
	return (int)hits.size();
}

// Put the dropped grid called `name` on the base relief's vertical scale (on=1) or back on its own
// (ExtraObj::zShareBase) — the SAME extraSetZShare its "Same vertical scale as …" menu item runs.
// Returns 1 if a grid of that name was found.
GMTVTK_API int gmtvtk_grid_share_zscale_h(void *handle, const char *name, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	for (size_t i = 0; i < s->extras.size(); ++i) {
		if (s->extras[i].isImage || s->extras[i].name != name) continue;
		extraSetZShare(s, i, on != 0);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	return 0;
}

// Mark the overlay(s) called `name` as the Vector Wizard product kept under `key` (Overlay::vwKey), so
// their menus offer "Save as SVG / EPS / PDF / DEF…". Returns how many matched.
GMTVTK_API int gmtvtk_overlay_set_vwkey_h(void *handle, const char *name, const char *key) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !key) return 0;
	int n = 0;
	for (auto &ov : s->overlays) if (ov.name == name) { ov.vwKey = key; ++n; }
	return n;
}

// Read a line OVERLAY's current pen by its Scene Objects name, so Save Session can capture edits the
// user made AFTER the layer was added (coastlines/borders/rivers are :menu recipes that otherwise
// replay with the default pen). out = { r, g, b, width_px, style(0 solid/1 dashed/2 dotted), opacity }.
// Returns 1 if a matching overlay was found (out filled), 0 otherwise (out untouched).
GMTVTK_API int gmtvtk_overlay_style_h(void *handle, const char *name, double *out) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !out) return 0;
	for (auto &ov : s->overlays) {
		if (!ov.actor || ov.name != name) continue;
		double c[3]; ov.actor->GetProperty()->GetColor(c);
		out[0] = c[0]; out[1] = c[1]; out[2] = c[2];
		out[3] = ov.actor->GetProperty()->GetLineWidth();
		out[4] = (double)ov.lineStyle;
		out[5] = ov.actor->GetProperty()->GetOpacity();
		return 1;
	}
	return 0;
}

// Apply a pen (colour 0..1, width px, style 0/1/2, opacity) to the line OVERLAY named `name` — the
// Load Session twin of gmtvtk_overlay_style_h, used to re-apply a coastline/border/river layer's saved
// edits after it is re-generated with the default pen. Reuses applyLineStyle for the stipple so it
// matches the Line Properties dialog exactly. Returns 1 if applied, 0 if no overlay matched.
GMTVTK_API int gmtvtk_set_overlay_style_h(void *handle, const char *name,
                                          double r, double g, double b, double width, int style, double opacity) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	for (auto &ov : s->overlays) {
		if (!ov.actor || ov.name != name) continue;
		ov.actor->GetProperty()->SetColor(r, g, b);       // colour first: applyLineStyle bakes it into the stripe
		overlaySetLineWidth(s, ov, width);
		applyLineStyle(s, ov.actor, style);               // sets ov.lineStyle + rebuilds the stipple texture (also sets opacity)
		if (style == 0) ov.actor->GetProperty()->SetOpacity(opacity);   // solid: honour saved opacity (stipple needs its own)
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	return 0;
}

// Show/hide ONE vector element by the label Scene Objects shows, whatever family it belongs to — a
// line/point overlay, a symbol layer, a drawn polygon or a text label. ONE setter for the lot, so a
// caller that has a name and a checkbox state never has to know which container the element lives in
// (SACRED_LAW: same operation, same function — the counterpart of gmtvtk_serialize_vector_h, which
// answers "the vertices of the element called X" across the same families).
//
// Used by Load Session to restore an UNCHECKED row: the add exports always come back visible, so a
// hidden element would otherwise return switched on. Returns 1 if something answered to that name.
GMTVTK_API int gmtvtk_set_vector_visible_h(void *handle, const char *name, int vis) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !name[0]) return 0;
	const std::string want = name;
	int hit = 0;
	for (auto &ov : s->overlays)
		if (ov.name == want && ov.actor) { ov.actor->SetVisibility(vis ? 1 : 0); hit = 1; }
	for (auto &sl : s->symbols)
		if (sl.name == want && sl.actor) { sl.actor->SetVisibility(vis ? 1 : 0); hit = 1; }
	for (auto &pg : s->polys) {
		if (pg.name != want) continue;
		if (pg.line) pg.line->SetVisibility(vis ? 1 : 0);
		if (pg.fill) pg.fill->SetVisibility(vis ? 1 : 0);
		hit = 1;
	}
	for (auto &tl : s->texts)
		if (tl.name == want && tl.actor) { tl.actor->SetVisibility(vis ? 1 : 0); hit = 1; }
	if (!hit) return 0;
	rebuildSceneObjects(s);                     // the row's own checkbox follows the actor, never a default
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Is the vector element called `name` ON SCREEN? The read twin of gmtvtk_set_vector_visible_h, over
// the same families plus the batch-named ones (a slip model and a focal-mechanism batch by their group
// name, a curtain by its own). The ACTOR's visibility is the answer — the same fact the Scene Objects
// checkbox is built from, cascade from an unchecked group row included. `part` = 1 asks about a fault's
// 3-D dipping plane instead of its trace. Returns 1 shown, 0 present but hidden, -1 no such element.
// For a consumer that must reproduce what the window shows (the GMT.jl script export): an unchecked
// row is not on screen, so it is not in the figure either.
GMTVTK_API int gmtvtk_vector_shown_h(void *handle, const char *name, int part) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !name[0]) return -1;
	const std::string want = name;
	int found = -1;
	auto see = [&found](vtkProp *p) {
		if (!p) return;
		if (p->GetVisibility()) found = 1;
		else if (found < 0) found = 0;
	};
	if (part == 1) {
		for (auto &pg : s->polys)
			if (pg.isFault && pg.name == want) { see(pg.faultPlane3D); see(pg.faultPlane); }
		return found;
	}
	for (auto &ov : s->overlays) if (ov.name == want) see(ov.actor);
	for (auto &sl : s->symbols)  if (sl.name == want) see(sl.actor);
	for (auto &pg : s->polys)
		if (pg.name == want || (pg.isSlip && pg.groupName == want)) { see(pg.line); see(pg.fill); }
	for (auto &tl : s->texts)     if (tl.name == want) see(tl.actor);
	for (auto &mb : s->mecaBalls) if (mb.groupName == want) for (auto *a : mb.actors) see(a);
	for (auto &cu : s->curtains)  if (cu.name == want) see(cu.actor);
	for (auto &r : s->rulers)
		if ("Ruler " + std::to_string(r.id) == want) see(r.line);
	return found;
}

// The pen ON SCREEN of the line called `name` — a drawn polygon (a nested-grid rectangle among them)
// or a ruler's track ("Ruler <id>", its Scene Objects group name): out5 = r,g,b (0..1), width (screen
// px), shown (0/1). Read off the actor, where Line Properties puts them. Returns 1, 0 when no such line.
GMTVTK_API int gmtvtk_line_pen_h(void *handle, const char *name, double *out5) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !name[0] || !out5) return 0;
	const std::string want = name;
	vtkActor *a = nullptr;
	for (auto &pg : s->polys) if (pg.name == want && pg.line) { a = pg.line; break; }
	if (!a)
		for (auto &r : s->rulers) if ("Ruler " + std::to_string(r.id) == want && r.line) { a = r.line; break; }
	if (!a) return 0;
	a->GetProperty()->GetColor(out5);
	out5[3] = a->GetProperty()->GetLineWidth();
	out5[4] = a->GetVisibility() ? 1.0 : 0.0;
	return 1;
}

// Add a screen-constant SYMBOL layer to a window by its handle: `npts` (x,y,z) triples in TRUE
// coords, one GMT symbol code (sym: "c" circle "s" square "t" triangle "i" inv-triangle "d" diamond
// "h" hexagon "n" pentagon "g" octagon "a" star "x" cross "+" plus "-" dash), `sizePx` = on-screen
// size in PIXELS (caller converts points->px), `filled` 0/1, (fr,fg,fb) fill + (er,eg,eb) edge rgb
// 0..1, `edgeWidth` outline px. Symbols stay a constant pixel size at any zoom. Returns 1 if added.
// `info` (or null) = optional per-point hover text: npts records joined by RS ('\x1e'), each a
// ready-to-show multi-line block (lines separated by '\n'). Adopted only if it has exactly npts
// records; the viewer then pops the matching block as a tooltip when the cursor is over a symbol.
GMTVTK_API int gmtvtk_add_symbols_h(void *handle, const double *xyz, int npts, const char *sym,
                                    double sizePx, int filled,
                                    double fr, double fg, double fb,
                                    double er, double eg, double eb, double edgeWidth,
                                    const char *name, const char *info) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	return addSymbols(s, xyz, npts, std::string(sym ? sym : "c"), sizePx, filled,
	                  fr, fg, fb, er, eg, eb, edgeWidth, std::string(name ? name : ""), info);
}

// Attach the layer's OWN DATA to the symbol layer named `name` (the most recently added one with
// that name; empty name = the most recent layer). This is what "Show data table" shows — a catalog's
// lon/lat/depth/magnitude/date, whatever the plotter actually has — never a graphical property.
// `hdr` = column names joined by US ('\x1f'); `rows` = npts records joined by RS ('\x1e'), each
// record its fields joined by US. Text, because the plotter has already formatted them (a date is a
// date, not a float) and the table only displays. Adopted only when it aligns 1:1 with the points.
GMTVTK_API int gmtvtk_symbol_set_table_h(void *handle, const char *name, const char *hdr, const char *rows) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || s->symbols.empty() || !hdr || !rows) return 0;
	SymbolLayer *sl = nullptr;
	if (name && name[0]) {
		for (size_t i = s->symbols.size(); i-- > 0; )
			if (s->symbols[i].name == name) { sl = &s->symbols[i]; break; }
	}
	else sl = &s->symbols.back();
	if (!sl) return 0;
	auto split = [](const std::string &str, char sep) {
		std::vector<std::string> out;
		size_t a = 0;
		while (a <= str.size()) {
			const size_t b = str.find(sep, a);
			if (b == std::string::npos) { out.push_back(str.substr(a));  break; }
			out.push_back(str.substr(a, b - a));
			a = b + 1;
		}
		return out;
	};
	const std::vector<std::string> H = split(std::string(hdr), '\x1f');
	const std::vector<std::string> R = split(std::string(rows), '\x1e');
	vtkPolyData *pd = symInputPD(*sl);
	const size_t npts = (pd && pd->GetPoints()) ? (size_t)pd->GetPoints()->GetNumberOfPoints() : 0;
	if (H.empty() || R.size() != npts) return 0;              // never a table that doesn't match the points
	sl->dataHdr = H;
	sl->dataRows.clear();
	sl->dataRows.reserve(npts);
	for (const auto &r : R) sl->dataRows.push_back(split(r, '\x1f'));
	return 1;
}

// The SAME thing for a line/point OVERLAY: attach the source table the overlay was built from, so
// "Show data table…" shows every column the data really has (x y z mag date …) under its own name,
// instead of the three coordinates the renderer needed. `name` picks the most recently added overlay
// with that name (empty = the most recent one); packing is identical to gmtvtk_symbol_set_table_h
// (hdr = names joined by US '\x1f'; rows = records joined by RS '\x1e', fields by US), and the table
// is adopted only when it has one row per VERTEX — a table that does not line up is not shown at all.
GMTVTK_API int gmtvtk_overlay_set_table_h(void *handle, const char *name, const char *hdr, const char *rows) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || s->overlays.empty() || !hdr || !rows) return 0;
	Overlay *ov = nullptr;
	if (name && name[0]) {
		for (size_t i = s->overlays.size(); i-- > 0; )
			if (s->overlays[i].name == name) { ov = &s->overlays[i]; break; }
	}
	else ov = &s->overlays.back();
	if (!ov) return 0;
	auto split = [](const std::string &str, char sep) {
		std::vector<std::string> out;
		size_t a = 0;
		while (a <= str.size()) {
			const size_t b = str.find(sep, a);
			if (b == std::string::npos) { out.push_back(str.substr(a));  break; }
			out.push_back(str.substr(a, b - a));
			a = b + 1;
		}
		return out;
	};
	const std::vector<std::string> H = split(std::string(hdr), '\x1f');
	const std::vector<std::string> R = split(std::string(rows), '\x1e');
	size_t npts = 0;
	if (ov->actor && ov->actor->GetMapper()) {
		if (vtkPolyData *pd = vtkPolyData::SafeDownCast(ov->actor->GetMapper()->GetInput()))
			if (pd->GetPoints()) npts = (size_t)pd->GetPoints()->GetNumberOfPoints();
	}
	if (H.empty() || npts == 0 || R.size() != npts) return 0;
	ov->dataHdr = H;
	ov->dataRows.clear();
	ov->dataRows.reserve(npts);
	for (const auto &r : R) ov->dataRows.push_back(split(r, '\x1f'));
	return 1;
}

// Same as gmtvtk_add_symbols_h, plus PER-POINT size and fill colour: `sizeScale` = npts factors
// relative to `sizePx` (null = all 1), `ptRGB` = npts RGB triplets 0..1 (null = the flat fill colour).
// ONE layer, ONE Scene Objects handle, ONE call — the point of it: a "scaled symbols" table used to
// be plotted one add-symbols call per ROW, which meant one actor and one panel row per point.
GMTVTK_API int gmtvtk_add_symbols_ex_h(void *handle, const double *xyz, int npts, const char *sym,
                                       double sizePx, int filled,
                                       double fr, double fg, double fb,
                                       double er, double eg, double eb, double edgeWidth,
                                       const char *name, const char *info,
                                       const double *sizeScale, const double *ptRGB) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	return addSymbols(s, xyz, npts, std::string(sym ? sym : "c"), sizePx, filled,
	                  fr, fg, fb, er, eg, eb, edgeWidth, std::string(name ? name : ""), info,
	                  /*oneShot=*/false, sizeScale, ptRGB);
}

// Put back the two per-layer flags a session snapshot carries but gmtvtk_add_symbols_ex_h cannot take
// (session.jl `_session_rebuild_symbols!`): `oneShot` (a Symbols-tool point — whole-layer double-click
// then drag) and `tideGauge` (a virtual tide gauge the NSWING dialog collects). Applied to the layer
// named `name`, the last one with that name (the one just rebuilt). Returns 1, or 0 when none matches.
GMTVTK_API int gmtvtk_symbol_set_flags_h(void *handle, const char *name, int oneShot, int tideGauge) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	for (auto it = s->symbols.rbegin(); it != s->symbols.rend(); ++it)
		if (it->name == name) {
			it->oneShot   = oneShot != 0;
			it->tideGauge = tideGauge != 0;
			return 1;
		}
	return 0;
}

// Add a VECTOR FIELD as solid 3-D arrows (the Fault plane demo's vtkArrowSource), one symbol layer:
// `xyz` = npts (x,y,z) TRUE tail positions, a NaN z = "stand on the relief" (arrowGroundZ); `uv` =
// npts (east, north) components; `length` = the WORLD length of the LONGEST arrow (world y = the data
// y unit, world x = x*xfac), every other arrow scaled by its magnitude relative to it; `ptRGB` = npts
// RGB 0..1 (colour by magnitude) or null for the flat colour (r,g,b). Zero-length vectors must not be
// passed (they have no direction). `info`: per-arrow hover text, as gmtvtk_add_symbols_h. Returns 1.
GMTVTK_API int gmtvtk_add_arrows_h(void *handle, const double *xyz, const double *uv, int npts,
                                   double length, const double *ptRGB, double r, double g, double b,
                                   const char *name, const char *info) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xyz || !uv || npts <= 0 || !(length > 0.0)) return 0;
	double mmax = 0.0;
	for (int i = 0; i < npts; ++i) mmax = std::max(mmax, std::sqrt(uv[2*i]*uv[2*i] + uv[2*i+1]*uv[2*i+1]));
	if (!(mmax > 0.0)) return 0;
	std::vector<double> scale((size_t)npts), xyz2(xyz, xyz + (size_t)npts * 3);
	std::vector<char> grounded((size_t)npts, 0);
	for (int i = 0; i < npts; ++i) {
		const double m = std::sqrt(uv[2*i]*uv[2*i] + uv[2*i+1]*uv[2*i+1]);
		scale[(size_t)i] = std::max(m / mmax, 1e-6);   // addSymbols reads <= 0 as "unscaled"
		if (!std::isfinite(xyz[3*i+2])) {
			xyz2[(size_t)i*3+2] = arrowGroundZ(s, xyz[3*i], xyz[3*i+1], uv[2*i], uv[2*i+1], length * scale[(size_t)i]);
			grounded[(size_t)i] = 1;
		}
	}
	if (!addSymbols(s, xyz2.data(), npts, "arrow", 8.0, 1, r, g, b, 0.0, 0.0, 0.0, /*edgeWidth=*/0.0,
	                std::string(name ? name : ""), info, false, scale.data(), ptRGB, uv))
		return 0;
	SymbolLayer &sl = s->symbols.back();
	if (!(sl.arrow.headFrac > 0.0)) sl.arrow.headFrac = 0.30;   // what arrowGlyphPD already draws, said
	                                                             // here so the Heads dialog shows it
	sl.worldSize = length;                             // a vector is measured in the map's units, not px
	sl.arrowGrounded = std::move(grounded);
	symbolRescaleCB(nullptr, 0, s, nullptr);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Recolour the arrow layer `name`: `ptRGB` = one RGB (0..1) per arrow (colour by magnitude), or null
// to drop the per-arrow colours and paint the whole layer (r,g,b). Rebuilt through symbolSetPipeline,
// THE constructor, so orientation and sizes come along untouched.
GMTVTK_API int gmtvtk_arrows_set_rgb_h(void *handle, const char *name, const double *ptRGB, int npts,
                                       double r, double g, double b) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	for (size_t li = s->symbols.size(); li-- > 0; ) {
		SymbolLayer &sl = s->symbols[li];
		if (sl.name != name || sl.uvOrig.empty()) continue;
		if (!arrowLayerSetRGB(s, sl, ptRGB, npts, r, g, b)) return 0;
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	return 0;
}

// The arrow layer `name`'s heads — GMT's -Q of a vector field: the head kind (ArrowHeadKind) at the tail
// and at the tip, the head length as a fraction of each arrow, its half-width over its length (tan of
// half the apex angle), filled or not, and whether the layer is a SOLID body in 3-D (0 = it stays a flat
// arrow on the map in every view, a field drawn as lines). Rebuilt through THE constructor
// (symbolSetPipeline -> arrowGlyphPD). Returns 1, or 0 when there is no such arrow layer.
GMTVTK_API int gmtvtk_arrows_set_style_h(void *handle, const char *name, int headBegin, int headEnd,
                                         double headFrac, double halfWidth, int filled, int solid) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	for (size_t li = s->symbols.size(); li-- > 0; ) {
		SymbolLayer &sl = s->symbols[li];
		if (sl.name != name || sl.uvOrig.empty()) continue;
		sl.arrow.head[0] = std::clamp(headBegin, (int)AH_None, (int)AH_Terminal);
		sl.arrow.head[1] = std::clamp(headEnd, (int)AH_None, (int)AH_Terminal);
		if (headFrac > 0.0) sl.arrow.headFrac = headFrac;
		if (halfWidth > 0.0) sl.arrow.halfWidth = halfWidth;
		sl.arrow.fill = filled != 0;
		sl.wantSolid = solid != 0;
		vtkPolyData *pd = symInputPD(sl);
		if (!pd) return 0;
		symbolSetPipeline(s, sl, pd, sl.wantSolid && !s->flat2d);
		symbolRescaleCB(nullptr, 0, s, nullptr);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	return 0;
}

// A map arrow's GMT vector attributes as THE text (arrowStyleText): `what` 0 = the vector-field arrow
// layer called `name`, 1 = the drawn arrow (Arrow draw tool) called `name`. Returns the text's length
// (call with cap 0 to size the buffer), -1 when there is no such arrow. The setter takes the same text
// and redraws the arrow through THE arrow; 1, or 0.
static ArrowStyle *mapArrowStyle(Scene *s, int what, const char *name) {
	if (!sceneAlive(s) || !name) return nullptr;
	if (what == 0) {
		for (size_t li = s->symbols.size(); li-- > 0; )
			if (s->symbols[li].name == name && !s->symbols[li].uvOrig.empty()) return &s->symbols[li].arrow;
	}
	else
		for (auto &pg : s->polys) if (pg.isArrow && pg.name == name) return &pg.arrow;
	return nullptr;
}
GMTVTK_API int gmtvtk_arrow_style_get_h(void *handle, int what, const char *name, char *buf, int cap) {
	ArrowStyle *a = mapArrowStyle(static_cast<Scene*>(handle), what, name);
	if (!a) return -1;
	const std::string t = arrowStyleText(*a);
	if (buf && cap > 0) { std::strncpy(buf, t.c_str(), (size_t)cap - 1); buf[cap - 1] = '\0'; }
	return (int)t.size();
}
GMTVTK_API int gmtvtk_arrow_style_set_h(void *handle, int what, const char *name, const char *text) {
	Scene *s = static_cast<Scene*>(handle);
	if (what != 0 && sceneAlive(s) && name)         // a drawn line of that name (a session's): an arrow again
		for (auto &pg : s->polys)
			if (pg.name == name && !pg.isArrow && !pg.closed && pg.v.size() >= 2) {
				pg.isArrow = true;                                 // (its colour is the restored line's)
				arrowHeadInstall(s);
				rebuildSceneObjects(s);                            // its row's icon becomes the arrow's
				break;
			}
	ArrowStyle *a = mapArrowStyle(s, what, name);
	if (!a || !text || !arrowStyleParse(*a, text)) return 0;
	if (what == 0) {
		for (auto &sl : s->symbols)
			if (&sl.arrow == a) {
				if (vtkPolyData *pd = symInputPD(sl)) symbolSetPipeline(s, sl, pd, sl.solid3D);
				symbolRescaleCB(nullptr, 0, s, nullptr);
			}
	}
	else
		for (auto &pg : s->polys) if (&pg.arrow == a) polyRebuildLine(s, pg);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Read back the arrow layer `name`'s vectors: fills `uv` (2 per arrow, east/north, as plotted) up to
// `cap` arrows and returns the arrow count (call with cap 0 to size the buffer). What the host needs
// to recolour a layer by magnitude through a colormap it builds.
GMTVTK_API int gmtvtk_arrows_get_uv_h(void *handle, const char *name, double *uv, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	for (size_t li = s->symbols.size(); li-- > 0; ) {
		const SymbolLayer &sl = s->symbols[li];
		if (sl.name != name || sl.uvOrig.empty()) continue;
		const int n = (int)(sl.uvOrig.size() / 2);
		if (uv && cap > 0) std::copy(sl.uvOrig.begin(), sl.uvOrig.begin() + 2 * std::min(n, cap), uv);
		return n;
	}
	return 0;
}

// Add a vertical image "curtain" to a window by its handle (from gmtvtk_view_grid). The
// wall follows the XY track (px,py); `u` = per-column horizontal texture coord (0..1);
// `topz` (or null) clips each column top to a surface (else flat top at zmax). img is
// row-major, row 0 = BOTTOM of the picture, w*h pixels of `comps` (3=RGB, 4=RGBA). zmin/zmax
// are the TRUE vertical extent (same z units as the grid). flipv!=0 inverts the image's
// vertical sense. Returns 1 if added, 0 if the handle is dead.
GMTVTK_API int gmtvtk_add_curtain_h(void *handle, const double *px, const double *py, const double *u, int n,
									const double *topz, const unsigned char *img, int w, int h, int comps,
									double zmin, double zmax, int flipv) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	auto tex = makeBufferTexture(img, w, h, comps);
	if (!tex)
		return 0;
	addCurtain(s, px, py, u, n, topz, tex, zmin, zmax, flipv);
	return 1;
}

// Same, but the curtain image is read from a FILE by VTK (JPEG/PNG/TIFF/...). The host
// passes a path instead of a packed buffer, sidestepping image-layout ambiguity. Returns
// 1 if added, 0 if the handle is dead or the image could not be read.
GMTVTK_API int gmtvtk_add_curtain_file_h(void *handle, const double *px, const double *py, const double *u, int n,
										 const double *topz, const char *imgpath,
										 double zmin, double zmax, int flipv) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	auto tex = makeFileTexture(imgpath);
	if (!tex)
		return 0;
	addCurtain(s, px, py, u, n, topz, tex, zmin, zmax, flipv);
	return 1;
}

// A PICTURE SHEET: a picture laid FLAT at height `z` on the
// quadrilateral `xy` (4 corners, TRUE coords: SW, SE, NE, NW -- the picture's bottom-left, bottom-right,
// top-right, top-left). A Curtain like any other (same row, same VE, same globe handling), named `name`;
// `group` = the stack it belongs to (declare its master with gmtvtk_set_group_master_h), `tool`/`verb` =
// the dialog a plain click on it is sent to with picked=<name> (empty = not clickable). Returns 1, or 0
// on a dead window or an unreadable picture.
// `img` = w*h pixels of `comps` (3 RGB, 4 RGBA: alpha 0 = see-through, e.g. a quicklook's no-data),
// row 0 = the picture's BOTTOM (the curtain convention).
GMTVTK_API int gmtvtk_add_image_sheet_h(void *handle, const char *name, const char *group, const double *xy, double z,
                                        const unsigned char *img, int w, int h, int comps,
                                        const char *tool, const char *verb) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xy || !img || w < 1 || h < 1 || !name || !name[0]) return 0;
	auto tex = makeBufferTexture(img, w, h, comps);
	if (!tex) return 0;
	vtkNew<vtkPoints> pts; pts->SetDataTypeToDouble();
	vtkNew<vtkFloatArray> tc; tc->SetNumberOfComponents(2); tc->SetName("tc");
	const float uv[4][2] = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
	for (int i = 0; i < 4; ++i) {
		pts->InsertNextPoint(xy[2*i], xy[2*i+1], z);
		tc->InsertNextTuple2(uv[i][0], uv[i][1]);
	}
	vtkNew<vtkCellArray> quad;
	vtkIdType q[4] = { 0, 1, 2, 3 };
	quad->InsertNextCell(4, q);
	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	pd->SetPolys(quad);
	pd->GetPointData()->SetTCoords(tc);
	vtkNew<vtkPolyDataMapper> map;
	map->SetInputData(pd);
	map->ScalarVisibilityOff();
	vtkSmartPointer<vtkActor> a = vtkSmartPointer<vtkActor>::New();
	a->SetMapper(map);
	a->SetTexture(tex);
	a->GetProperty()->LightingOff();              // the picture's own colours, as a curtain shows them
	a->SetScale(s->xfac, 1.0, layerZScale(s, activeOwnerTag(s)));
	s->ren->AddActor(a);
	Curtain cu{ a, name };
	cu.veOwner = activeOwnerTag(s);
	cu.groupName = group ? group : "";
	cu.pickTool = tool ? tool : "";
	cu.pickVerb = verb ? verb : "";
	cu.sheetZ = z;
	if (comps == 4) {                             // its alpha: a click on a see-through part goes on below
		cu.sheetAlpha.resize((size_t)w * h);
		for (size_t i = 0; i < (size_t)w * h; ++i) cu.sheetAlpha[i] = img[4 * i + 3];
		cu.sheetAW = w;  cu.sheetAH = h;
	}
	s->curtains.push_back(cu);
	rebuildSceneObjects(s);
	// NO Render here: sheets come in a batch (a whole quicklook stack), and a full-window render per
	// picture was most of the stack's time. The caller draws once at the end (the slider,
	// gmtvtk_sheet_slider_h, and the Scene Objects thaw both render).
	return 1;
}


// Points as one actor: screen-sized round dots (`px`) of colour `rgb`.
static vtkSmartPointer<vtkActor> sheetDots(const std::vector<std::array<double, 3>> &p, double px, const double rgb[3]) {
	vtkNew<vtkPoints> pts;
	vtkNew<vtkCellArray> verts;
	for (const auto &q : p) { vtkIdType id = pts->InsertNextPoint(q[0], q[1], q[2]); verts->InsertNextCell(1, &id); }
	auto pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	pd->SetVerts(verts);
	vtkNew<vtkPolyDataMapper> m;
	m->SetInputData(pd);
	auto a = vtkSmartPointer<vtkActor>::New();
	a->SetMapper(m);
	a->GetProperty()->SetColor(rgb[0], rgb[1], rgb[2]);
	a->GetProperty()->SetPointSize((float)px);
	a->GetProperty()->RenderPointsAsSpheresOn();
	a->GetProperty()->LightingOff();
	a->PickableOff();
	return a;
}

// The LEVEL SLIDER of picture-sheet stack `group`: an upright axis at TRUE (x, y) from the ground to the
// top level, a tick at each level 1..n (level k at z = z0 + k*dz) and a knob the view drags (GLView ->
// sheetKnobHit / sheetKnobDragTo); every sheet above the knob is hidden, so the stack is read from any level
// down. `labels` = n TAB-separated texts, one per level, shown beside the knob (the pass date). The actors
// ride the window scales like the sheets (applyVE). n <= 0 removes the slider.
GMTVTK_API int gmtvtk_sheet_slider_h(void *handle, const char *group, double x, double y, double z0, double dz,
                                     int n, const char *labels) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	sheetSliderDrop(s);
	if (n <= 0 || !group || !group[0] || !s->ren) return 0;
	s->sheetGroup = group;
	s->sheetX = x;  s->sheetY = y;  s->sheetZ0 = z0;  s->sheetDz = dz;  s->sheetN = n;
	s->sheetVeOwner = activeOwnerTag(s);
	for (const QString &l : QString::fromUtf8(labels ? labels : "").split('\t')) s->sheetLabels.push_back(l.toStdString());
	s->sheetLabels.resize((size_t)n);
	{                                                // the axis: ground to top level
		vtkNew<vtkLineSource> ln;
		ln->SetPoint1(x, y, z0);
		ln->SetPoint2(x, y, z0 + n * dz);
		vtkNew<vtkPolyDataMapper> m;
		m->SetInputConnection(ln->GetOutputPort());
		s->sheetAxis = vtkSmartPointer<vtkActor>::New();
		s->sheetAxis->SetMapper(m);
		s->sheetAxis->GetProperty()->SetColor(0.92, 0.92, 0.92);
		s->sheetAxis->GetProperty()->SetLineWidth(4.0f);
		s->sheetAxis->GetProperty()->RenderLinesAsTubesOn();
		s->sheetAxis->GetProperty()->LightingOff();
		s->sheetAxis->PickableOff();
	}
	std::vector<std::array<double, 3>> ticks;
	for (int k = 1; k <= n; ++k) ticks.push_back({ x, y, z0 + k * dz });
	const double tickRGB[3] = { 0.75, 0.75, 0.75 }, knobRGB[3] = { 1.0, 0.85, 0.0 };
	s->sheetTicks = sheetDots(ticks, 9.0, tickRGB);
	s->sheetKnob = sheetDots({ { x, y, z0 + n * dz } }, 22.0, knobRGB);
	s->sheetKnobText = vtkSmartPointer<vtkBillboardTextActor3D>::New();
	s->sheetKnobText->GetTextProperty()->SetFontSize(15);
	s->sheetKnobText->GetTextProperty()->SetColor(1.0, 1.0, 1.0);
	s->sheetKnobText->GetTextProperty()->SetJustificationToLeft();
	s->sheetKnobText->GetTextProperty()->SetVerticalJustificationToCentered();
	s->sheetKnobText->PickableOff();
	s->ren->AddActor(s->sheetAxis);
	s->ren->AddActor(s->sheetTicks);
	s->ren->AddActor(s->sheetKnob);
	s->ren->AddActor(s->sheetKnobText);
	sheetSliderSet(s, n);                            // knob at the top: every level shown
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// A thin RED OUTLINE round the picture sheet `name` -- the scene the dialog has chosen -- at the sheet's own
// height, hidden with its level when the slider's knob is below it. One at a time: a new one replaces it;
// "" just removes it. Returns 1 when drawn.
GMTVTK_API int gmtvtk_sheet_select_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->ren) return 0;
	if (s->sheetSel) s->ren->RemoveViewProp(s->sheetSel);
	s->sheetSel = nullptr;
	const Curtain *cu = nullptr;
	if (name && name[0])
		for (const auto &c : s->curtains) if (c.name == name && c.actor) { cu = &c; break; }
	int ok = 0;
	if (cu) {
		auto *src = vtkPolyData::SafeDownCast(cu->actor->GetMapper()->GetInput());
		if (src && src->GetPoints() && src->GetNumberOfPoints() >= 4) {
			vtkNew<vtkPoints> pts;
			for (vtkIdType i = 0; i < 4; ++i) pts->InsertNextPoint(src->GetPoint(i));
			vtkNew<vtkCellArray> ln;
			vtkIdType ids[5] = { 0, 1, 2, 3, 0 };
			ln->InsertNextCell(5, ids);
			auto pd = vtkSmartPointer<vtkPolyData>::New();
			pd->SetPoints(pts);
			pd->SetLines(ln);
			vtkNew<vtkPolyDataMapper> m;
			m->SetInputData(pd);
			m->SetResolveCoincidentTopologyToPolygonOffset();   // drawn over its own picture, never under it
			s->sheetSel = vtkSmartPointer<vtkActor>::New();
			s->sheetSel->SetMapper(m);
			s->sheetSel->GetProperty()->SetColor(1.0, 0.0, 0.0);
			s->sheetSel->GetProperty()->SetLineWidth(2.5f);
			s->sheetSel->GetProperty()->RenderLinesAsTubesOn();
			s->sheetSel->GetProperty()->LightingOff();
			s->sheetSel->PickableOff();
			s->sheetSelZ = cu->sheetZ;
			s->ren->AddActor(s->sheetSel);
			sheetSliderScale(s);
			if (s->sheetKnob)                             // hidden with its level, like the sheet itself
				s->sheetSel->SetVisibility(cu->actor->GetVisibility());
			ok = 1;
		}
	}
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return ok;
}

// Remove every picture sheet of stack `group` (and its master declarations). Returns how many went.
GMTVTK_API int gmtvtk_remove_image_sheets_h(void *handle, const char *group) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !group || !group[0]) return 0;
	if (s->sheetGroup == group) sheetSliderDrop(s);
	int n = 0;
	for (size_t i = s->curtains.size(); i-- > 0; ) {
		if (s->curtains[i].groupName != group) continue;
		if (s->curtains[i].actor) s->ren->RemoveActor(s->curtains[i].actor);
		s->groupMaster.erase(s->curtains[i].name);
		s->curtains.erase(s->curtains.begin() + (long)i);
		++n;
	}
	if (n) {
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	}
	return n;
}

// POP a floating table of `data` for this window — show_table(fig, D) and everything built on it
// (the polyline Line-length/Azimuth tables, gmtgravmag3d's track mode, grdseamount's statistics).
// `data` is COLUMN-MAJOR (Julia layout): element (row r, col c) lives at data[(size_t)c*nrows + r].
// `headers`, if non-null/non-empty, is the column names joined by TAB ('\t'), one per column
// (missing/empty -> "C1, C2, ..."). `name` (or null) titles the window. Returns 1 if shown, 0 if the
// handle is dead. The data is COPIED (the caller's pointer is only valid during this call).
// `text`, if non-null/non-empty, is the dataset's TEXT column, one string per row joined by '\n':
// it becomes the table's last column, named by `headers`' entry after the numeric ones (or "Text").
// No text -> no column, never an empty one.
//
// SACRED_LAW: this pops THE shared table dialog (buildDataTableDialog, 55_lineprops.cpp) — the same
// one the per-line "Show data table…" and the X,Y tool's "Show in Data Table" use, Save button and
// all. There is exactly ONE "show a table of numbers" implementation in the app; the old bottom-dock
// "Data Viewer" spreadsheet tab was a second one, and is gone.
//
// `matrix` (gmtvtk_set_matrix_table): a grid or an image band, shown as MATLAB's variable editor shows a
// matrix -- uniform narrow columns, values to 5 significant digits (the y column, the first, keeps 10).
// Save writes the full values either way.
static int setDataTable(void *handle, const char *name, const double *data, int nrows, int ncols,
                        const char *headers, const char *text, bool matrix) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	if (nrows < 0) nrows = 0;
	if (ncols < 0) ncols = 0;

	QStringList cols;
	if (headers && headers[0])
		cols = QString::fromUtf8(headers).split('\t');
	QStringList hdr;  hdr << "#";                       // the builder numbers the rows in column 0
	for (int c = 0; c < ncols; ++c)
		hdr << ((c < cols.size() && !cols[c].isEmpty()) ? cols[c] : QString("C%1").arg(c + 1));
	QStringList txt;                                     // the text column, only when there is one
	if (text && text[0]) {
		txt = QString::fromUtf8(text).split('\n');
		while (txt.size() < nrows) txt << QString();
		hdr << ((ncols < cols.size() && !cols[ncols].isEmpty()) ? cols[ncols] : QString("Text"));
	}
	const bool hasTxt = !txt.isEmpty();

	// Own the numbers: the caller's buffer dies now. ONE copy, shared by the lazy table (it reads them
	// while painting) and Save — a big grid must not be held three times over.
	auto valsp = std::make_shared<std::vector<double>>();
	std::vector<double> &vals = *valsp;
	vals.reserve((size_t)nrows * (size_t)ncols);
	for (int c = 0; c < ncols; ++c)
		for (int r = 0; r < nrows; ++r)
			vals.push_back(data ? data[(size_t)c * nrows + r] : 0.0);
	auto txtp = std::make_shared<const QStringList>(txt);
	// A matrix's y column (its first): just enough significant digits to tell neighbouring rows apart,
	// the same rule the x heads are written with (_table_heads, table.jl).
	int ydig = 10;
	if (matrix && ncols > 0 && nrows > 1) {
		double dy = HUGE_VAL, my = 0.0;
		for (int r = 0; r < nrows; ++r) {
			my = std::max(my, std::fabs(vals[r]));
			if (r) dy = std::min(dy, std::fabs(vals[r] - vals[r - 1]));
		}
		if (dy > 0 && my > 0 && std::isfinite(dy))
			ydig = std::clamp((int)std::ceil(std::log10(my / dy)) + 1, 3, 10);
	}

	const QString title = (name && name[0]) ? QString::fromUtf8(name) : QString("Data");
	// Save…: the table as it stands, tab-separated with its header line — the plain text every other
	// tool in this app can read straight back.
	auto onSave = [valsp, hdr, txtp, hasTxt, nrows, ncols, title]() {
		const std::vector<double> &vals = *valsp;
		const QStringList &txt = *txtp;
		QString fn = QFileDialog::getSaveFileName(nullptr, "Save table", prefStartDir("table.txt"),
		                                          "Text (*.txt *.dat *.csv);;All files (*)");
		if (fn.isEmpty()) return;
		rememberStartDir(fn);
		QFile f(fn);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return;
		QTextStream out(&f);
		out << "#";
		for (int c = 0; c < ncols; ++c) out << '\t' << hdr[c + 1];
		if (hasTxt) out << '\t' << hdr[ncols + 1];
		out << '\n';
		for (int r = 0; r < nrows; ++r) {
			for (int c = 0; c < ncols; ++c)
				out << (c ? "\t" : "") << QString::number(vals[(size_t)c * nrows + r], 'g', 10);
			if (hasTxt) out << '\t' << txt[r];
			out << '\n';
		}
		f.close();
	};
	QTableView *tbl = buildDataTableDialog(title, nrows, hdr,
		[valsp, txtp, nrows, ncols, matrix, ydig](int row, int col) {
			if (col >= ncols) return (*txtp)[row];
			return QString::number((*valsp)[(size_t)col * nrows + row], 'g', !matrix ? 10 : col > 0 ? 5 : ydig);
		},
		/*editable=*/false, onSave, matrix, s->win);
	// Remember the last table popped for this window, ONLY so gmtvtk_scene_state can report its row
	// count (n_table). It is parentless and self-deleting, so drop the pointer when it goes.
	s->dataTable = tbl;
	if (tbl) QObject::connect(tbl, &QObject::destroyed, tbl, [s]() { if (sceneAlive(s)) s->dataTable = nullptr; });
	return 1;
}

GMTVTK_API int gmtvtk_set_table(void *handle, const char *name, const double *data,
								int nrows, int ncols, const char *headers, const char *text) {
	return setDataTable(handle, name, data, nrows, ncols, headers, text, false);
}

GMTVTK_API int gmtvtk_set_matrix_table(void *handle, const char *name, const double *data,
                                       int nrows, int ncols, const char *headers) {
	return setDataTable(handle, name, data, nrows, ncols, headers, nullptr, true);
}

// A table whose every cell is TEXT, already written by the host (a DataFrame: numbers, strings, dates,
// `missing`, side by side). `cells` holds nrows*ncols NUL-terminated UTF-8 strings, column by column,
// `nbytes` long in all; `headers` is TAB-separated. Shown in THE shared table dialog, lazily: the bytes
// are kept once and a cell is decoded only when it is painted. Returns 0 on a dead window or when the
// buffer does not hold exactly nrows*ncols cells.
GMTVTK_API int gmtvtk_set_text_table(void *handle, const char *name, const char *cells, int64_t nbytes,
                                     int nrows, int ncols, const char *headers) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || nrows < 0 || ncols < 0 || nbytes < 0 || (nbytes > 0 && !cells))
		return 0;
	const size_t n = (size_t)nrows * (size_t)ncols;
	auto buf = std::make_shared<const std::string>(cells ? cells : "", (size_t)nbytes);
	auto off = std::make_shared<std::vector<size_t>>();
	off->reserve(n + 1);
	off->push_back(0);
	for (size_t i = 0; i < (size_t)nbytes; ++i)
		if ((*buf)[i] == '\0') off->push_back(i + 1);
	if (off->size() != n + 1)
		return 0;
	QStringList cols;
	if (headers && headers[0])
		cols = QString::fromUtf8(headers).split('\t');
	QStringList hdr;  hdr << "#";
	for (int c = 0; c < ncols; ++c)
		hdr << ((c < cols.size() && !cols[c].isEmpty()) ? cols[c] : QString("C%1").arg(c + 1));
	auto text = [buf, off, nrows](int row, int col) {
		const size_t k = (size_t)col * nrows + row;
		return QString::fromUtf8(buf->data() + (*off)[k], (qsizetype)((*off)[k + 1] - (*off)[k] - 1));
	};
	const QString title = (name && name[0]) ? QString::fromUtf8(name) : QString("Data");
	// Save…: tab-separated, its header line first, every cell as it is shown.
	auto onSave = [text, hdr, nrows, ncols]() {
		QString fn = QFileDialog::getSaveFileName(nullptr, "Save table", prefStartDir("table.txt"),
		                                          "Text (*.txt *.dat *.csv);;All files (*)");
		if (fn.isEmpty()) return;
		rememberStartDir(fn);
		QFile f(fn);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return;
		QTextStream out(&f);
		out << "#";
		for (int c = 0; c < ncols; ++c) out << '\t' << hdr[c + 1];
		out << '\n';
		for (int r = 0; r < nrows; ++r) {
			for (int c = 0; c < ncols; ++c) out << (c ? "\t" : "") << text(r, c);
			out << '\n';
		}
		f.close();
	};
	QTableView *tbl = buildDataTableDialog(title, nrows, hdr, text, /*editable=*/false, onSave, false, s->win);
	s->dataTable = tbl;
	if (tbl) QObject::connect(tbl, &QObject::destroyed, tbl, [s]() { if (sceneAlive(s)) s->dataTable = nullptr; });
	return 1;
}

// Plot a generic (x,y) series in the bottom-dock "Profile" panel and surface it. Used by the tide
// download (x = epoch seconds, y = sea level, isDate=1 -> the x axis paints date/time labels).
// Returns 0 on a dead window / no panel / fewer than 2 points. NOTE: this reuses the elevation
// profiler's panel, so a later Ctrl+drag profile overwrites it — the shared panel needs work.
GMTVTK_API int gmtvtk_show_profile_xy(void *handle, const double *x, const double *y, int n,
                                      const char *title, const char *xlabel, const char *ylabel,
                                      int isDate) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->prof || !x || !y || n < 2)
		return 0;
	std::vector<double> xv(x, x + n), yv(y, y + n);
	s->prof->setSeries(xv, yv,
		QString::fromUtf8(title  ? title  : ""),
		QString::fromUtf8((xlabel && xlabel[0]) ? xlabel : "x"),
		QString::fromUtf8((ylabel && ylabel[0]) ? ylabel : "y"),
		isDate != 0);
	sceneShowProfile(s, true);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Open the window's CURRENT profile/series (whatever its bottom-dock Profile panel shows — a
// Ctrl-drag elevation profile or a downloaded tide series) in a standalone X,Y plot tool window.
// The programmatic twin of the panel's right-click "Open in X,Y plot tool". Returns the new
// XYPlot *handle (opaque), or null on a dead window / no panel / fewer than 2 points.
GMTVTK_API void *gmtvtk_open_profile_in_xyplot(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->prof)
		return nullptr;
	const std::vector<double> &X = s->prof->seriesX();
	const std::vector<double> &Y = s->prof->seriesY();
	if (X.size() < 2)
		return nullptr;
	const QByteArray t = s->prof->seriesTitle().toUtf8();
	const QByteArray xl = s->prof->seriesXLabel().toUtf8();
	const QByteArray yl = s->prof->seriesYLabel().toUtf8();
	XYPlot *p = openSeriesInXYTool(X, Y, t.isEmpty() ? "i'GMT  —  Profile" : t.constData(),
	                               xl.constData(), yl.constData(), s->prof);
	// This plot came OUT of `s`, so `s` is where it parks when its window is closed with the X.
	if (p) p->owner = s;
	return p;
}

// Is a figure handle still live (its window open)?  1 = yes, 0 = closed/invalid.
GMTVTK_API int gmtvtk_is_alive(void *handle) {
	return sceneAlive(static_cast<Scene*>(handle)) ? 1 : 0;
}

// Bring an existing window to the front. Used when the host detects a file is already open and,
// instead of opening a duplicate, raises the window that already shows it.
GMTVTK_API void gmtvtk_raise(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->win) return;
	s->win->setWindowState(s->win->windowState() & ~Qt::WindowMinimized);
	s->win->showNormal();
	s->win->raise();
	s->win->activateWindow();
}

// Change an already-open window's titlebar (e.g. drag-drop / promote loading a file into the
// empty launcher, which was built with a generic placeholder title).
GMTVTK_API void gmtvtk_set_title_h(void *handle, const char *title) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->win || !title) return;
	sceneSetTitleBase(s, QString::fromUtf8(title));   // stores the base; the zoom readout is re-appended
}

// Set the Scene Objects label of the window's BASE surface. gmtvtk_view_grid always opens the base as
// the unnamed "Surface"; "Move to new window" re-opens a grid there and then calls this so the moved
// grid KEEPS its name — and with it every name-driven per-row option (e.g. a "layerN" blank
// grid's "Transplant 2nd grid…"). Null/empty -> back to the default "Surface".
GMTVTK_API void gmtvtk_set_surface_name_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	s->surfName = (name && name[0]) ? name : "";
	rebuildSceneObjects(s);                 // relabel the base row in the Scene Objects panel
}

// ============================================================================================
// Progress dialog for long operations (multi-patch Okada calculation)
// ============================================================================================

extern QProgressDialog *g_progress;  // from 30_app.cpp

// Show a modal progress dialog with range 0..max. `title` is shown above the bar.
// The dialog has no cancel button (auto-close only). Returns 1 on success, 0 on failure.
GMTVTK_API int gmtvtk_progress_show(int max, const char *title) {
	if (!QApplication::instance()) return 0;
	if (g_progress) delete g_progress;
	g_progress = new QProgressDialog();
	g_progress->setWindowTitle(title ? title : "Processing");
	g_progress->setRange(0, max);
	g_progress->setValue(0);
	g_progress->setMinimumDuration(0);   // show immediately
	g_progress->setCancelButton(nullptr); // no cancel button
	g_progress->setWindowModality(Qt::ApplicationModal);
	g_progress->show();
	QApplication::processEvents();
	return 1;
}

// Show a NON-MODAL progress dialog with range 0..max (max==0 => an indeterminate "busy" marquee). Unlike
// gmtvtk_progress_show (application-modal, for a tight synchronous loop), this leaves the main window fully
// interactive — used for a long asynchronous run (NSWING) whose advance is pushed from a Julia Timer via
// gmtvtk_progress_update while the run proceeds on a separate task. Returns 1 on success, 0 on failure.
// Create the Qt application (the SAME one the first window would), without opening anything. For a
// host that must act on the application before any window exists — the test run installs its
// window filter here. Returns 1 when the application exists.
GMTVTK_API int gmtvtk_app_init() {
	ensureApp();
	return QApplication::instance() ? 1 : 0;
}

GMTVTK_API int gmtvtk_progress_show_async(int max, const char *title) {
	if (g_progressMirror) { g_progressMirror->setRange(0, max > 0 ? max : 0); g_progressMirror->setValue(0); }
	// ensureApp, not a bail-out: the FIRST grid of a session is exactly the slow one worth reporting,
	// and at that moment no window — and therefore no QApplication — exists yet. Returning 0 here left
	// that one case, the one the dialog is for, with no dialog at all.
	ensureApp();
	if (!QApplication::instance()) return 0;
	if (g_progress) { delete g_progress; g_progress = nullptr; }
	g_progress = new QProgressDialog();
	g_progress->setWindowTitle("Working");          // titlebar caption: fixed, distinct from the label text below
	g_progress->setLabelText(title ? title : "Working");
	g_progress->setRange(0, max > 0 ? max : 0);     // max==0 -> busy marquee (indeterminate)
	g_progress->setValue(0);
	g_progress->setMinimumDuration(0);              // show immediately
	g_progress->setCancelButton(nullptr);           // no cancel button
	g_progress->setWindowModality(Qt::NonModal);    // main window stays interactive during the run
	// Stays-on-top so a later click on the main iGMT window (during a long run) can't bury it again —
	// raise()/activateWindow() alone only win the FIRST time, not for the rest of the run.
	g_progress->setWindowFlags(g_progress->windowFlags() | Qt::WindowStaysOnTopHint);
	g_progress->show();
	g_progress->raise();
	g_progress->activateWindow();
	QApplication::processEvents();
	return 1;
}

// Set the progress bar's value AND/OR its label text. value < 0 leaves the value untouched (so a caller
// can update only the status text — e.g. the live nswing -V line + ETA). label == nullptr leaves the text.
GMTVTK_API void gmtvtk_progress_status(int value, const char *label) {
	if (g_progressMirror && value >= 0) g_progressMirror->setValue(value);
	if (!g_progress) return;
	if (value >= 0)  g_progress->setValue(value);
	if (label)       g_progress->setLabelText(QString::fromUtf8(label));
	QApplication::processEvents();
}

// Update the progress value. Does nothing if no dialog is shown.
GMTVTK_API void gmtvtk_progress_update(int value) {
	if (g_progress) {
		g_progress->setValue(value);
		QApplication::processEvents();  // keep UI responsive
	}
}

// File > Plot with GMT.jl… — the script editor's text, in memory both ways (no file behind it).
// show: open (or refresh) this window's editor holding `text` (UTF-8). Returns 1 when shown.
// `handle` is a 3-D viewer or an X,Y plot — both get the one editor (buildScriptEditor).
GMTVTK_API int gmtvtk_script_editor_show_h(void *handle, const char *text) {
	if (!text) return 0;
	if (sceneAlive(static_cast<Scene*>(handle)))
		buildScriptEditor(scriptHostScene(static_cast<Scene*>(handle)), QString::fromUtf8(text));
	else if (xyAlive(static_cast<XYPlot*>(handle)))
		buildScriptEditor(scriptHostXY(static_cast<XYPlot*>(handle)), QString::fromUtf8(text));
	else
		return 0;
	return 1;
}

// The Axes properties of ONE raster's own set (by layer name; "" = the base), as "KEY=value" lines —
// what File > Plot with GMT.jl turns into -B / --PAR. Empty when that set was never edited.
// Returns the byte length; copies when cap is larger.
GMTVTK_API int gmtvtk_axes_props_h(void *handle, const char *name, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	AxesSet *A = (name && *name) ? axesForName(s, name) : &s->baseAxes;
	if (!A || !A->draw.custom) return 0;
	std::string out;
	for (const auto &kv : A->props) out += kv.first + "=" + kv.second + "\n";
	if (buf && cap > (int)out.size()) {
		memcpy(buf, out.data(), out.size());
		buf[out.size()] = '\0';
	}
	return (int)out.size();
}

// text: the editor's CURRENT text (what the user edited), UTF-8. Two-phase: call with buf=NULL to get
// the byte count, then with a buffer of at least count+1. Returns the byte count, 0 when there is no
// editor for this window.
GMTVTK_API int gmtvtk_script_editor_text_h(void *handle, char *buf, int cap) {
	// The editor's owners: a viewer window, an X,Y plot, and the IPMA radar dialog (its Plot with GMT.jl).
	if (!sceneAlive(static_cast<Scene*>(handle)) && !xyAlive(static_cast<XYPlot*>(handle)) && !ipmaAlive(handle)) return 0;
	QDialog *d = scriptEditorRegistry().value(handle, nullptr);
	QPlainTextEdit *ed = d ? d->findChild<QPlainTextEdit *>() : nullptr;
	if (!ed) return 0;
	const QByteArray u = ed->toPlainText().toUtf8();
	if (buf && cap > u.size()) {
		memcpy(buf, u.constData(), u.size());
		buf[u.size()] = '\0';
	}
	return (int)u.size();
}

// set_text: replace the editor's text with `text` (UTF-8) WITHOUT bringing the editor up — a field edited
// in the script graph (src/nodescript.jl `_nodegraph_edit`). Done as one edit of the document, so the
// editor's Ctrl+Z takes it back. Returns 1 when there was an editor to write to.
GMTVTK_API int gmtvtk_script_editor_set_text_h(void *handle, const char *text) {
	if (!text) return 0;
	if (!sceneAlive(static_cast<Scene*>(handle)) && !xyAlive(static_cast<XYPlot*>(handle))) return 0;
	QDialog *d = scriptEditorRegistry().value(handle, nullptr);
	QPlainTextEdit *ed = d ? d->findChild<QPlainTextEdit *>() : nullptr;
	if (!ed) return 0;
	const int vpos = ed->verticalScrollBar()->value();           // the user keeps their place in the text
	QTextCursor c(ed->document());
	c.select(QTextCursor::Document);
	c.insertText(QString::fromUtf8(text));
	ed->verticalScrollBar()->setValue(vpos);
	return 1;
}

// The script graph's pictures: box `id` shows `rgb` (w*h*3 bytes, RGB, row by row from the top) — the
// figure as it stands after that step. id 0 clears them all (a new graph is coming). Sent BEFORE
// gmtvtk_nodegraph_show_h, which draws them. Returns 1 when stored.
GMTVTK_API int gmtvtk_nodegraph_preview_h(void *handle, int id, int w, int h, const unsigned char *rgb) {
	QWidget *parent = nullptr;
	if (sceneAlive(static_cast<Scene*>(handle))) parent = static_cast<Scene*>(handle)->win;
	else if (xyAlive(static_cast<XYPlot*>(handle))) parent = static_cast<XYPlot*>(handle)->win;
	if (!parent) return 0;
	NodeGraph *g = nodeGraphWindow(handle, parent);
	if (id == 0) {
		g->previews.clear();
		return 1;
	}
	if (!rgb || w <= 0 || h <= 0) return 0;
	g->previews.insert(id, QImage(rgb, w, h, 3 * w, QImage::Format_RGB888).copy());
	return 1;
}

// The script graph (71_nodegraph.cpp): show (or refresh) the graph window of `handle`'s script editor,
// holding the graph Julia parsed from the editor's text (`_nodegraph_blob`, one tab-separated record per
// line). Returns 1 when shown.
GMTVTK_API int gmtvtk_nodegraph_show_h(void *handle, const char *blob) {
	if (!blob) return 0;
	QWidget *parent = nullptr;
	if (sceneAlive(static_cast<Scene*>(handle))) parent = static_cast<Scene*>(handle)->win;
	else if (xyAlive(static_cast<XYPlot*>(handle))) parent = static_cast<XYPlot*>(handle)->win;
	if (!parent) return 0;
	nodeGraphShow(handle, parent, QString::fromUtf8(blob));
	return 1;
}

// Close and destroy the progress dialog. Safe to call when none exists.
GMTVTK_API void gmtvtk_progress_close() {
	// The mirror belongs to the run that registered it: fill it, then let it go, so the NEXT tool's
	// progress does not move a bar in a tab that has nothing to do with it.
	if (g_progressMirror) { g_progressMirror->setValue(g_progressMirror->maximum()); g_progressMirror = nullptr; }
	if (g_progress) {
		g_progress->close();
		delete g_progress;
		g_progress = nullptr;
	}
	QApplication::processEvents();
}

// Does this window have a primary surface? 0 for a bare empty() launcher (no data yet); used by
// the drop handler to decide between PROMOTING an empty window vs adding into a populated one.
// Is an element called `name` still ON SCREEN in this window? Ground truth, read straight off the
// live scene — every container a Scene Objects row can come from, raster and vector alike, so a kind
// this does not know about cannot silently answer "gone". "" means the window's PRIMARY surface (the
// unnamed base an `iview`/`view_grid` open builds), which counts only while the window really has
// content: an empty launcher's hidden placeholder is not an element.
//
// The host's open-once filter asks THIS before refusing to re-open a file (`_open_window_for`,
// dispatch.jl). It used to ask only whether the WINDOW was alive, so deleting a grid through its own
// handle and then loading its file again did nothing at all — the window was still there, the check
// passed, and the open was swallowed. A Julia-side registry cannot answer it either: it only knows
// what it remembers being added, never what the user has since removed.
GMTVTK_API int gmtvtk_has_element_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	const std::string k = name ? name : "";
	if (s->surfName == k && ((s->surf && !s->emptyStart) || s->drape)) return 1;
	for (auto &ex : s->extras)  if (ex.name == k) return 1;
	for (auto &ov : s->overlays) if (ov.name == k || ov.groupName == k) return 1;
	for (auto &sl : s->symbols)  if (sl.name == k) return 1;
	for (auto &pg : s->polys)    if (pg.name == k || pg.groupName == k) return 1;
	for (auto &tl : s->texts)    if (tl.name == k || tl.groupName == k) return 1;
	return 0;
}

GMTVTK_API int gmtvtk_has_surface(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	// emptyStart launcher carries a HIDDEN placeholder surf only -> report "no surface" so a dropped
	// file PROMOTES into a fresh full window (and the launcher is retired) rather than adding in.
	return (sceneAlive(s) && s->surf && !s->emptyStart) ? 1 : 0;
}

// Reveal + un-fold the Scene Objects dock (unfoldSceneObjects, 70_window.cpp — same helper the
// first nested-rectangle drop uses). Called from Julia after RTP3D / Total-field-to-Components
// finishes, so the user immediately sees the new grid land in the panel instead of it staying
// folded shut.
GMTVTK_API void gmtvtk_unfold_scene_objects_h(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (sceneAlive(s)) unfoldSceneObjects(s);
}

// Read-only introspection for the test suite: serialize the window's scene state into `buf` as a
// single semicolon-separated list of key=value tokens (split on ';', then on the first '='). Returns
// the FULL length (excluding the NUL); if it is >= cap the caller's buffer was too small (re-call
// with a bigger one). NEVER mutates the scene — purely a snapshot. The reported `axes` flag is
// whether the cube axes are actually IN the renderer (an empty launcher carries the axes object but
// does NOT add it), so it doubles as the "coordinate grid present" invariant. Each extra object is
// emitted as extraN=kind:name (kind = image | grid). No-op (returns 0) on a dead handle.
// ABI GENERATION of this library. BUMP IT whenever a host-facing export's SIGNATURE changes in a way
// a mismatched host cannot detect by itself — an added trailing argument above all, since the call
// still links and still returns, it just reads the data wrong.
//
// Why this exists: the grid layout code (`zlayout`, GridLay) was added as a trailing argument to
// gmtvtk_view_grid / _add_surface_h / _promote_surface_h / _replace_base_grid_h / _show_layer_image_h
// / _show_layer_rgba_h / _aqua_set_bathy_h. A host that passes it to a library built before it exists
// gets NO error: the older library reads a row-major ("TRB") buffer as column-major and paints
// vertical stripes. The host now refuses such a library at load time instead (libgmtvtk.jl).
//   1 = pre-zlayout (implicit: the export is absent in those builds)
//   2 = grid buffers carry a layout code
//   3 = the Aquamoto composite carries its dry/wet mask (gmtvtk_show_layer_rgba_h)
//   6 = gmtvtk_add_poly_full takes a trailing `groupName` (Scene Objects group tag). A generation-5
//       library reads that pointer as nothing at all and the polygon lands ungrouped — or worse, a
//       generation-6 HOST calling a generation-5 library pushes one argument too many. Exactly the
//       silent-trailing-argument case this counter exists for.
//   7 = gmtvtk_set_shade_intensity_h takes a trailing `side` (0 = the window / Aquamoto WATER,
//       1 = Aquamoto LAND). A generation-6 library reads it as garbage and can file the water
//       reflectance under land; a generation-6 host pushes none and leaves land unlit.
//   9 = gmtvtk_set_cube_axes_zrange takes the cube element's NAME as its second argument — the Z pin
//       moved onto the axes set that cube's layers own (AxesSet::zLock). A generation-8 library reads
//       the name pointer as zmin.
//  10 = the mesh doors take a per-VERTEX RGB array: gmtvtk_view_fv and gmtvtk_promote_fv_h gained
//       `vertrgb` right after `facergb`, and gmtvtk_add_mesh_h gained BOTH (it took no colours at
//       all). A mesh file's own colours — PLY red/green/blue, glTF COLOR_0 — are per vertex, and
//       there was nowhere to put them. Every argument after the insertion point shifts, so a
//       generation-9 library reads `facez` as the vertex colours and the CPT nodes as `facez`.
//  13 = the magfield TEXTURE CALLBACK gained two LEADING arguments: `which` (0 = the Earth picture,
//       1 = the IGRF total field) and `date`. The callback pointer is installed through
//       gmtvtk_set_magfield_callback, whose own signature did NOT change — so nothing about the
//       export tells a mismatched pair apart, and the missing-export check passes. A generation-12
//       library then calls a generation-13 host's callback with the OLD argument list: the host
//       reads `which`/`date` off registers that hold nothing, takes the texture BUFFER POINTER from
//       a slot that holds a byte count, and writes the picture through it. That is not a wrong
//       picture, it is an instant process death — the whole viewer disappears the moment the tool
//       is opened. A callback's signature is a host-facing ABI exactly like an export's.
//  16 = gmtvtk_capture_view_rgb became gmtvtk_capture_view_rgba: the whole-view capture the GMT.jl
//       script export plots for a globe/cube window now hands back FOUR bands, the window
//       background transparent. Both the name and the band count changed, so a mismatched pair
//       fails at the symbol lookup rather than reading a 4-band buffer as 3 (which would shear
//       the picture into diagonal garbage and tint it).
//  17 = gmtvtk_set_table gained a trailing `text` argument (one string per row, '\n'-joined; null or
//       empty = no text column): a GMTdataset's text column (tttimes' station names) is shown as the
//       table's last column. A generation-16 library ignores it; a generation-16 host passes none
//       and a generation-17 library reads garbage off the missing argument.
//   18: gmtvtk_add_mesh_h takes `geog` and `zscale` before `name`: the mesh layer's own lon/lat flag and
//       its own vertical scale (its layer VE). Without them a lon/lat mesh added beside another was drawn
//       at VE 1, metres tall on degrees, and the adopt framed the window on it. A generation-17 library
//       reads `geog` as the name.
GMTVTK_API int gmtvtk_abi_version(void) { return 18; }

// The axis labels of the colour bar ON SCREEN (the window's one bar, `bar`): "x\x1fy", either part
// possibly empty. Two-pass like every string getter here: returns the length (without the NUL),
// writing into `buf` when `cap` is large enough. 0 = no bar, or a bar with no labels.
GMTVTK_API int gmtvtk_colorbar_labels_h(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->bar) return 0;
	if (s->barLabShown.x.empty() && s->barLabShown.y.empty()) return 0;
	const std::string o = s->barLabShown.x + '\x1f' + s->barLabShown.y;
	if (buf && cap > (int)o.size()) {
		memcpy(buf, o.data(), o.size());
		buf[o.size()] = '\0';
	}
	return (int)o.size();
}

GMTVTK_API int gmtvtk_scene_state(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[96];
	auto kvi = [&](const char *k, long v) { o += k; o += '='; o += std::to_string(v); o += ';'; };
	auto kvd = [&](const char *k, double v) { snprintf(t, sizeof(t), "%s=%.10g;", k, v); o += t; };
	const bool alive = sceneAlive(s);
	kvi("alive", alive ? 1 : 0);
	if (alive) {
		const int axesShown = sceneAxesOnScreen(s) ? 1 : 0;
		kvi("has_surface", (s->surf && !s->emptyStart) ? 1 : 0);
		kvi("emptyStart",  s->emptyStart ? 1 : 0);
		kvi("imageOnly",   s->imageOnly ? 1 : 0);
		kvi("flat2d",      s->flat2d ? 1 : 0);
		kvi("axes",        axesShown);
		kvi("crs",         s->hasCRS() ? 1 : 0);
		kvd("x0", s->x0); kvd("x1", s->x1); kvd("y0", s->y0); kvd("y1", s->y1);
		kvd("zmin", s->zmin); kvd("zmax", s->zmax);
		// The pin is per-axes-set now: report the set of the raster ON DISPLAY, the same one axZ0/axZ1
		// below are read from, so the two always describe the same layer.
		{ AxesSet *A = axesForActive(s); kvi("cubeZLock", (A && A->zLock) ? 1 : 0); }
		// Axis box Z extent of the raster ON DISPLAY — a cube must report the SAME value on every
		// layer (regression guard). Reads the set that raster OWNS, like everything else now does.
		if (AxesSet *A = axesForActive(s))
			if (A->cube) { double ab[6]; A->cube->GetBounds(ab); kvd("axZ0", ab[4]); kvd("axZ1", ab[5]); }
		// What the VE HANDLE is showing: the ACTIVE layer's own exaggeration, the number the user
		// reads off the gizmo. 0 = no handle on this window.
		kvd("gizve", gizmoShownVE(s));
		kvi("n_extras",   (long)s->extras.size());
		kvi("n_overlays", (long)s->overlays.size());
		kvi("n_curtains", (long)s->curtains.size());
		kvi("n_polys",    (long)s->polys.size());
		kvi("n_texts",    (long)s->texts.size());
		kvi("drape",      s->drape ? 1 : 0);
		// Is a colour bar actually on screen? An RGB image never has one (it has no z), so this is
		// what a test asserts on after a Base Map / image open, instead of eyeballing the window.
		kvi("colorbar",   s->bar ? 1 : 0);
		// Colour bar: is one drawn, and (an INDEXED image's palette legend) how many class blocks.
		kvi("bar",  (s->bar && s->bar->GetVisibility() != 0) ? 1 : 0);
		{ PaletteLegend *pl = resolveActivePalette(s); kvi("palN", pl ? (long)pl->n : 0L); }
		kvi("n_table",    (s->dataTable && s->dataTable->model()) ? (long)s->dataTable->model()->rowCount() : -1);
		o += "surf_name="; o += s->surfName; o += ';';
		// …and whether the BASE layer is on screen, the same question `extravis<i>` answers for each
		// extra. Without it a caller can read every extra's checked state and not the base's, which is
		// exactly what a session has to store to put the panel back the way the user left it.
		kvi("surfvis", (surfProp(s) && surfProp(s)->GetVisibility() != 0) ? 1 : 0);
		// The renderer's own view volume: the bounds of every VISIBLE prop and the camera's clipping
		// range. A parallel camera stores depth linearly between the two planes, so one prop far outside
		// the scene stretches that range and coarsens every depth step inside it.
		{
			double vb[6];
			s->ren->ComputeVisiblePropBounds(vb);
			kvd("vb_x0", vb[0]); kvd("vb_x1", vb[1]); kvd("vb_y0", vb[2]);
			kvd("vb_y1", vb[3]); kvd("vb_z0", vb[4]); kvd("vb_z1", vb[5]);
			double cr[2];
			s->ren->GetActiveCamera()->GetClippingRange(cr);
			kvd("clip_near", cr[0]); kvd("clip_far", cr[1]);
			double sb[6];
			surfGetBounds(s, sb);                    // what the camera placements frame against
			kvd("sb_x0", sb[0]); kvd("sb_x1", sb[1]); kvd("sb_y0", sb[2]);
			kvd("sb_y1", sb[3]); kvd("sb_z0", sb[4]); kvd("sb_z1", sb[5]);
		}
		for (size_t i = 0; i < s->extras.size(); ++i) {
			o += "extra" + std::to_string((int)i) + '=';
			o += (s->extras[i].isImage ? "image:" : s->extras[i].isMesh ? "mesh:" : "grid:");
			o += s->extras[i].name; o += ';';
			// …and whether it is actually ON SCREEN. "the window still lists it" and "the user can see
			// it" are different questions, and only the second one matches a bug report.
			kvi(("extravis" + std::to_string((int)i)).c_str(),
			    (s->extras[i].actor && s->extras[i].actor->GetVisibility() != 0) ? 1 : 0);
		}
		// Per-polygon introspection (drives the fault-trace icon/menu regression tests): the icon kind a
		// row would get + the flags it derives from. "poly<i>=<isFault>,<closed>,<nestKind>:<name>;"
		for (size_t i = 0; i < s->polys.size(); ++i) {
			const Polygon &pg = s->polys[i];
			o += "poly" + std::to_string((int)i) + '=';
			o += std::to_string(pg.isFault ? 1 : 0) + ',';
			o += std::to_string(pg.closed  ? 1 : 0) + ',';
			o += std::to_string(pg.nestKind) + ':';
			o += pg.name; o += ';';
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Serialize the window's RESTORABLE display state (Save Session) as a ";"-terminated "k=v;" string:
// vertical exaggeration, flat-2D mode, the full active camera (position/focal/up + parallel scale +
// view angle + projection flag), the colorbar frame position and the whole SHADING state (relief
// look, its geometry, sun, material knobs and the VTK path's render passes). Two-pass like gmtvtk_scene_state
// (call with buf=nullptr to size, then again to fill). gmtvtk_apply_scene_state consumes this verbatim.
GMTVTK_API int gmtvtk_scene_state_full(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[96];
	auto kvi = [&](const char *k, long v) { o += k; o += '='; o += std::to_string(v); o += ';'; };
	auto kvd = [&](const char *k, double v) { snprintf(t, sizeof(t), "%s=%.12g;", k, v); o += t; };
	if (sceneAlive(s)) {
		kvi("alive", 1);
		kvd("ve", s->ve);                             // the BASE relief's own vertical exaggeration
		// ...and every dropped grid/image's own, keyed by its STABLE tag (ExtraObj::tag, never reused),
		// because each layer carries its own parameter set and the VE is one of them (SACRED_LAW.md).
		// A session written before this existed simply has no ve_<tag> keys and those layers restore at
		// the default 1, which is what they were drawn at when it was saved.
		for (auto &ex : s->extras) {
			char k[32]; snprintf(k, sizeof(k), "ve_%d", ex.tag);
			kvd(k, ex.ve);
			// The ACTOR'S OWN Z-scale, ground truth rather than the formula that is supposed to have
			// produced it: an image's zmin/zmax are never set (only a grid's are), and applyVE used to
			// feed them to the grid-only per-layer reference anyway, which silently fell back to 1.0 on
			// the degenerate 0/0 span -- ve_<tag>/zfac above would still read as if nothing were wrong,
			// because they are the INTENDED numbers, not what got applied. This is what a test checks
			// instead (test-ve-rules-gui.jl "an image's own Z-scale survives a VE change").
			if (ex.actor) {
				double sc[3]; ex.actor->GetScale(sc);
				char k2[32]; snprintf(k2, sizeof(k2), "zscale_%d", ex.tag);
				kvd(k2, sc[2]);
			}
		}
		// The geometry scale factors applyVE actually uses — (xfac, 1, zfac*ve). `zfac` is re-derived
		// from the drawn geometry (sceneZRef), so these two are the only honest description of how far
		// z is stretched relative to x. Anything that has to reproduce this window's vertical
		// proportions somewhere else (the GMT.jl script export's -JZ height, gmtscript.jl) reads them
		// here instead of re-deriving a unit convention of its own — a second copy of that scaling is
		// exactly the fork SACRED_LAW.md forbids. gmtvtk_apply_scene_state ignores them on the way
		// back: they are DERIVED state, recomputed by applyVE, not something to push in.
		kvd("zfac", s->zfac); kvd("xfac", s->xfac);
		// Render-window pixel size. Symbol sizes and line widths in this viewer are SCREEN PIXELS; any
		// consumer that has to express them on PAPER (the GMT.jl script export, where GMT wants POINTS)
		// needs the pixel extent the plot occupies to convert. Without it px would be emitted as if they
		// were points, which is simply a different size.
		if (s->widget && s->widget->renderWindow()) {
			const int *wsz = s->widget->renderWindow()->GetSize();
			kvi("winw", wsz[0]); kvi("winh", wsz[1]);
			// The DPI that converts a LINE WIDTH between the user's POINTS and the actor's pixels.
			// `gmtvtk_add_overlay_ex_h` and the Line Properties dialog both take points and store
			// `pt * dpi/72` using THIS number, so anything reading a width back off an actor must
			// divide by THIS number or the thickness the user set is not the thickness it reports.
			const double dpi = s->widget->renderWindow()->GetDPI();
			kvd("dpi", dpi > 0 ? dpi : 72.0);
		}
		kvi("flat2d", s->flat2d ? 1 : 0);
		// The view mode is a FOUR-state (3-D / flat 2-D / globe / cube) and `flat2d` above can only
		// carry two of them, so the whole answer travels in its own key. It is written alongside, not
		// instead: a session file read by an older library still finds the flat2d it knows.
		kvi("viewmode", s->globe ? (s->cube ? 3 : 2) : (s->flat2d ? 1 : 0));
		// The PAGED Geophysics menu's current page is NOT saved. A restored session must open on the
		// discipline chooser, never on whatever page the menu was left rotated to — reopening it
		// expanded was reported as plainly irritating (2026-09-07). Nothing writes `gphypage` any more
		// and nothing reads it back (gmtvtk_apply_scene_state); an older session that still carries the
		// key is simply ignored.
		// THE SHADING STATE. Everything the Illumination dialog writes into the Scene, so a window
		// reloaded from a session (or restored after a movie run) wears the look the user left it
		// in instead of the struct defaults. `look` is the four-state relief look derived from the
		// three flags it is set through -- emitted as the LOOK, not as the flags, because
		// sceneSetReliefLook is what puts it back and the flags are its implementation. The legacy
		// per-flag keys are still ACCEPTED by gmtvtk_apply_scene_state (a session written before
		// this, or a host driving the window by hand); they are just no longer what is written.
		kvi("look", s->look.useHillshade ? (s->look.hillGrd ? 3 : 2) : (s->look.litBake ? 1 : 0));
		kvi("noshade", s->look.noShade ? 1 : 0);       // "Remove illumination": no light at all
		kvi("pbrbake", s->look.pbrBake ? 1 : 0);       // look 1 as method 7 (per-node bake), else method 1
		kvi("imgmode", s->layerImgMode ? 1 : 0);  // flat baked image vs 3-D surface (the look's geometry)
		kvd("sunaz", s->look.lightAz); kvd("sunel", s->look.lightEl);
		kvd("hillgain", s->look.hillGain); kvd("hillamb", s->look.hillAmbient);
		kvd("rough", s->look.roughness); kvd("metal", s->look.metallic);
		// ...and EVERY dropped grid's own shade set, one compact record per layer keyed by its stable
		// tag: look,noshade,sunaz,sunel,hillgain,hillamb,rough,metal. The keys above stay exactly what
		// they were -- the BASE relief's -- so an older reader still finds what it expects, and a
		// session written before per-layer looks simply has no lk_<tag> records (SACRED_LAW.md: each
		// grid its own parameters, and one code path that writes them).
		for (auto &ex : s->extras) {
			char k[32]; snprintf(k, sizeof(k), "lk_%d", ex.tag);
			const LayerShade &L = ex.look;
			const int lookId = L.useHillshade ? (L.hillGrd ? 3 : 2) : (L.litBake ? 1 : 0);
			char v[200];
			snprintf(v, sizeof(v), "%s=%d,%d,%.12g,%.12g,%.12g,%.12g,%.12g,%.12g,%d;", k, lookId,
			         L.noShade ? 1 : 0, L.lightAz, L.lightEl, L.hillGain, L.hillAmbient, L.roughness, L.metallic,
			         L.pbrBake ? 1 : 0);
			o += v;
		}
		kvd("keyi", s->lightIntensity); kvd("filli", s->fillIntensity); kvd("envi", s->envIntensity);
		kvd("ssaorad", s->ssaoRadius);
		// The render PASSES of the VTK (PBR) path -- not looks, but the user turned them on and off
		// and expects to find them as they were left.
		kvi("ibl", s->useIBL ? 1 : 0);   kvi("ssao", s->useSSAO ? 1 : 0);
		kvi("tone", s->useTone ? 1 : 0); kvi("fxaa", s->useFXAA ? 1 : 0);
		kvi("shadows", s->useShadows ? 1 : 0); kvi("shadowres", s->shadowRes);
		// …and method 7's own three, which its bake does itself (see Scene::bakeTone).
		kvi("baketone", s->bakeTone ? 1 : 0); kvi("bakeao", s->bakeAO ? 1 : 0);
		kvi("bakeshadows", s->bakeShadows ? 1 : 0);
		kvd("barX0", s->barX0); kvd("barY0", s->barY0);
		if (s->ren) {
			if (vtkCamera *cam = s->ren->GetActiveCamera()) {
				double p[3], f[3], u[3];
				cam->GetPosition(p); cam->GetFocalPoint(f); cam->GetViewUp(u);
				kvd("cam_px", p[0]); kvd("cam_py", p[1]); kvd("cam_pz", p[2]);
				kvd("cam_fx", f[0]); kvd("cam_fy", f[1]); kvd("cam_fz", f[2]);
				kvd("cam_ux", u[0]); kvd("cam_uy", u[1]); kvd("cam_uz", u[2]);
				kvd("cam_ps", cam->GetParallelScale());
				kvd("cam_va", cam->GetViewAngle());
				kvi("cam_par", cam->GetParallelProjection());
			}
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Restore the display state produced by gmtvtk_scene_state_full (Load Session). Order matters: VE
// rescales the geometry and flat-2D moves the camera to top-down, so both run BEFORE the saved camera
// is applied verbatim on top. Missing keys are left untouched. Each key is matched whole (";key=") so
// no key can be a substring of another (barX0 vs barY0, ve vs cam_va).
GMTVTK_API void gmtvtk_apply_scene_state(void *handle, const char *kv) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s || !sceneAlive(s) || !kv) return;
	const std::string buf = std::string(";") + kv;
	auto getd = [&](const char *k, double &out) -> bool {
		const std::string pat = std::string(";") + k + "=";
		const size_t p = buf.find(pat);
		if (p == std::string::npos) return false;
		out = atof(buf.c_str() + p + pat.size());
		return true;
	};
	auto geti = [&](const char *k, int &out) -> bool { double d; if (!getd(k, d)) return false; out = (int)d; return true; };

	double d; int i;
	// Each layer's own VE goes in FIRST, so the single applyVE below draws every one of them at its
	// own exaggeration in one pass (SACRED_LAW.md: one code path, each grid its own parameters).
	// A LAYER WITH NO SAVED ve_<tag> OPENS AT ITS OWN DEFAULT (1), never at the base's number.
	// It used to fall back to the base `ve` so that a session written before per-layer VE existed
	// would come back looking as it did -- but that is a VE value passed FROM one grid TO others, which
	// is forbidden outright (SACRED_LAW.md; the user's standing order: no VE crosses between grids, for
	// any reason, compatibility included). An old session therefore restores its base exaggeration and
	// leaves every other layer at 1, which the user raises per layer if wanted.
	const bool haveBase = getd("ve", d) && d > 0.0;
	for (auto &ex : s->extras) {
		char k[32]; snprintf(k, sizeof(k), "ve_%d", ex.tag);
		double dv;
		if (getd(k, dv) && dv > 0.0) ex.ve = dv;       // THIS layer's own, and nothing else's
	}
	if (haveBase) s->ve = d;                                         // the base relief's own
	applyVE(s);                                                      // VE first: rescales all actors
	// … then the view mode. `viewmode` is the whole four-state and wins when the session has one; a
	// file written before it existed still restores through `flat2d`, which is the same switch with
	// the two body modes left out. One entry point either way (sceneSetViewMode), never two paths.
	if (geti("viewmode", i))      sceneSetViewMode(s, (i == 3) ? IGVIEW_CUBE
	                                                : (i == 2) ? IGVIEW_GLOBE
	                                                : (i == 1) ? IGVIEW_FLAT2D : IGVIEW_3D);
	else if (geti("flat2d", i)) {
		if (i && !s->flat2d)      sceneSetFlat2D(s, true);
		else if (!i && s->flat2d) sceneSetFlat2D(s, false);
	}
	// The Geophysics menu is deliberately NOT restored — see gmtvtk_scene_state_full. A loaded session
	// opens on the discipline chooser; `gphypage` in an older session file is ignored.
	if (s->ren) {                                                    // finally the exact saved camera
		if (vtkCamera *cam = s->ren->GetActiveCamera()) {
			double px, py, pz, fx, fy, fz, ux, uy, uz, ps, va;
			if (geti("cam_par", i)) { if (i) cam->ParallelProjectionOn(); else cam->ParallelProjectionOff(); }
			if (getd("cam_fx", fx) && getd("cam_fy", fy) && getd("cam_fz", fz)) cam->SetFocalPoint(fx, fy, fz);
			if (getd("cam_px", px) && getd("cam_py", py) && getd("cam_pz", pz)) cam->SetPosition(px, py, pz);
			if (getd("cam_ux", ux) && getd("cam_uy", uy) && getd("cam_uz", uz)) cam->SetViewUp(ux, uy, uz);
			if (getd("cam_ps", ps)) cam->SetParallelScale(ps);
			if (getd("cam_va", va)) cam->SetViewAngle(va);
			s->ren->ResetCameraClippingRange();
		}
	}
	// THE SHADING STATE, put back through the same doors the Illumination dialog uses: the knobs are
	// plain Scene values, the LOOK goes through sceneSetReliefLook and the flat-image geometry through
	// sceneSetShadedImage2D -- never a second copy of what those two decide. Knobs first, because both
	// of them re-bake from the values they find.
	{
		int i = 0; double d2 = 0.0; bool touched = false;
		auto kd = [&](const char *k, double &f) { if (getd(k, d2)) { f = d2; touched = true; } };
		auto kb = [&](const char *k, bool &f)   { if (geti(k, i))  { f = (i != 0); touched = true; } };
		kd("sunaz", s->look.lightAz);        kd("sunel", s->look.lightEl);
		kd("hillgain", s->look.hillGain);    kd("hillamb", s->look.hillAmbient);
		kd("rough", s->look.roughness);      kd("metal", s->look.metallic);
		kd("keyi", s->lightIntensity);  kd("filli", s->fillIntensity);
		kd("envi", s->envIntensity);    kd("ssaorad", s->ssaoRadius);
		kb("ibl", s->useIBL);           kb("ssao", s->useSSAO);
		kb("tone", s->useTone);         kb("fxaa", s->useFXAA);
		kb("shadows", s->useShadows);
		kb("baketone", s->bakeTone);    kb("bakeao", s->bakeAO);
		kb("bakeshadows", s->bakeShadows);
		if (geti("shadowres", i) && i > 0) { s->shadowRes = i; touched = true; }
		// The geometry the look is drawn on (3-D surface vs flat baked image), through its ONE switch.
		if (geti("imgmode", i) && (i != 0) != s->layerImgMode) { sceneSetShadedImage2D(s, i != 0); touched = false; }
		// The look itself. `keepExternShade`: an Illumination model this session also restored (its
		// own :illum recipe) must survive the look being put back -- restoring a snapshot is not the
		// user picking a new look.
		if (geti("look", i)) { sceneSetReliefLook(s, i, /*keepExternShade=*/true); touched = false; }
		else {
			// A session written before `look` existed (or a host driving the window by hand) still
			// speaks the three flags sceneSetReliefLook sets. Same state, older spelling — so it is
			// TRANSLATED into a look and set through the one setter, never written flag by flag here.
			int hs = s->look.useHillshade, hg = s->look.hillGrd, lb = s->look.litBake, any = 0;
			if (geti("hillshade", i)) { hs = (i != 0); any = 1; }
			if (geti("hillgrd",   i)) { hg = (i != 0); any = 1; }
			if (geti("litbake",   i)) { lb = (i != 0); any = 1; }
			if (any)
				sceneSetReliefLook(s, hs ? (hg ? RL_HillGrdimage : RL_HillLambert) : (lb ? RL_PBR : RL_None),
				                   /*keepExternShade=*/true);
		}
		if (geti("noshade", i) && (i != 0) != s->look.noShade) { s->look.noShade = (i != 0); touched = true; }
		if (geti("pbrbake", i) && (i != 0) != s->look.pbrBake) { s->look.pbrBake = (i != 0); touched = true; }
		// Each dropped layer's own set, from its lk_<tag> record. Written straight into that layer's
		// LayerShade -- sceneSetReliefLook is the setter for the ACTIVE layer, which is not what this
		// is restoring; the single applyShading below re-bakes every layer from its own numbers.
		for (auto &ex : s->extras) {
			char k[40]; snprintf(k, sizeof(k), ";lk_%d=", ex.tag);
			const size_t p = buf.find(k);
			if (p == std::string::npos) continue;
			int lookId = 0, ns = 0, pb = 0;
			double az = 0, el = 0, gn = 0, am = 0, ro = 0, me = 0;
			// 9th field (pbrBake) is absent in sessions written before it existed.
			if (sscanf(buf.c_str() + p + strlen(k), "%d,%d,%lf,%lf,%lf,%lf,%lf,%lf,%d",
			           &lookId, &ns, &az, &el, &gn, &am, &ro, &me, &pb) < 8) continue;
			ex.look.pbrBake      = (pb != 0);
			ex.look.useHillshade = (lookId == 2 || lookId == 3);
			ex.look.hillGrd      = (lookId == 3);
			ex.look.litBake      = (lookId == 1);
			ex.look.noShade = (ns != 0);
			ex.look.lightAz = az;   ex.look.lightEl     = el;
			ex.look.hillGain = gn;  ex.look.hillAmbient = am;
			ex.look.roughness = ro; ex.look.metallic    = me;
			touched = true;
		}
		if (touched) applyShading(s);
	}
	bool okbar = false; double bx, by;
	if (getd("barX0", bx)) { s->barX0 = bx; okbar = true; }
	if (getd("barY0", by)) { s->barY0 = by; okbar = true; }
	if (okbar && s->bar) layoutColorbar(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Recolour a live surface from a new CPT: cz[n] boundary z + crgb[n*3] (0..1). s->surfLut is always
// a vtkColorTransferFunction, shared by the surface mapper, every LOD tile mapper and the colorbar,
// so mutating its nodes in place recolours all of them at once. Called from Julia (_recolor) after
// the colormap chooser picks a name. No-op on a bare image (no surfLut/colorbar).
GMTVTK_API void gmtvtk_set_cpt(void *handle, const double *cz, const double *crgb, int n) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !cz || !crgb || n < 2) return;
	vtkColorTransferFunction *ctf = vtkColorTransferFunction::SafeDownCast(s->surfLut);
	if (!ctf) return;                       // only the CTF path supports live recolour
	ctf->RemoveAllPoints();
	for (int i = 0; i < n; ++i)
		ctf->AddRGBPoint(cz[i], crgb[3*i], crgb[3*i+1], crgb[3*i+2]);
	// The STORED nodes are now these. Every rebuild-from-stored (the "Shaded image (2-D)" flip, a cube
	// layer switch) builds its colours from them, so leaving them at what the layer was BORN with makes
	// the next rebuild silently throw the user's chosen colormap away and put the original back. The
	// colour a layer has is whatever was last set on it — one place records that, and it is here.
	s->baseCz.assign(cz, cz + n);
	s->baseCrgb.assign(crgb, crgb + (size_t)3 * n);
	s->surfCtfRange = true;
	// Rebuild the legend through THE decider (refreshGridColorbar), not by re-pointing the strip's
	// LUT: the ticks are built there, from the nodes just stored, so the numbers follow the palette
	// instead of staying on whatever range the bar was first built with.
	refreshGridColorbar(s);
	// In "flat image" relief look the surface is a PRE-BAKED RGBA texture, not scalar+LUT mapped --
	// mutating the CTF alone recolours the colorbar but leaves the already-baked pixels untouched.
	// rebakeLayerImage re-bakes the drape from the (now-updated) CTF; no-op when not in that mode.
	if (s->layerImgMode && !s->customLayerTexture) rebakeLayerImage(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Recolour ONE grid of a multi-grid window. gridSel: -1 = base relief surface (s->surfLut, shared
// by the surface, every LOD tile and the colorbar); 0..N-1 = the Nth dropped/added grid (its own
// ExtraObj lut, shared by that grid's mapper). Mutating the target's CTF nodes in place recolours
// exactly that grid — fixing the old bug where the colormap chooser on any grid's Color Bar row
// always recoloured the FIRST grid. refreshGridColorbar then rebuilds the legend strip if the
// recoloured grid is the active (topmost-visible) one. Called from Julia (_recolor_grid).
GMTVTK_API void gmtvtk_set_cpt_grid(void *handle, int gridSel, const double *cz, const double *crgb, int n) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !cz || !crgb || n < 2) return;
	vtkScalarsToColors *lut = nullptr;          // gridSel is the grid's UNIQUE TAG (-1 = base relief)
	ExtraObj *tgt = nullptr;
	if (gridSel < 0) lut = s->surfLut;
	else for (auto &ex : s->extras) if (!ex.isImage && ex.tag == gridSel) { lut = ex.lut; tgt = &ex; break; }
	vtkColorTransferFunction *ctf = vtkColorTransferFunction::SafeDownCast(lut);
	if (!ctf) return;                         // only the CTF path supports live recolour
	ctf->RemoveAllPoints();
	for (int i = 0; i < n; ++i)
		ctf->AddRGBPoint(cz[i], crgb[3*i], crgb[3*i+1], crgb[3*i+2]);
	// Record the new nodes ON THE LAYER THAT WAS RECOLOURED — same reason as gmtvtk_set_cpt above: a
	// rebuild-from-stored ("Shaded image (2-D)") reads these, and stale ones put the old palette back.
	if (tgt) {
		tgt->cz.assign(cz, cz + n);
		tgt->crgb.assign(crgb, crgb + (size_t)3 * n);
	}
	if (gridSel < 0) {
		s->baseCz.assign(cz, cz + n);
		s->baseCrgb.assign(crgb, crgb + (size_t)3 * n);
		s->surfCtfRange = true;
		// Base relief in "flat image" look is a PRE-BAKED RGBA texture, not scalar+LUT mapped --
		// re-bake it from the just-updated CTF (extras are always live LUT-mapped, no bake needed).
		if (s->layerImgMode && !s->customLayerTexture) rebakeLayerImage(s);
		// A CUBE keeps the palette it is given. Without this the next layer switch rebuilt its colours
		// from the default colormap and threw the user's palette away one step later — the colour of a
		// cube is a property of the cube, not of the layer that happens to be showing.
		if (s->cubeNLayers > 1 && g_juliaCubeCpt) g_juliaCubeCpt(s, cz, crgb, n);
	}
	refreshGridColorbar(s);                   // retarget/refresh the single legend strip to the active grid
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// TEST PROBE: sample the colour ONE grid's own lut maps a z value to (RGB, 0..1 into out3). gridSel:
// -1 = base relief (s->surfLut), 0..N-1 = the Nth extra grid (its own lut). Lets the test suite assert
// per-grid colorbar isolation (recolouring grid A must NOT change grid B's colours). Returns 1 on
// success, 0 if the handle/grid/lut is missing. Not used by the UI — purely for regression tests.
GMTVTK_API int gmtvtk_grid_rgb_at(void *handle, int gridSel, double z, double *out3) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !out3) return 0;
	vtkScalarsToColors *lut = nullptr;          // gridSel is the grid's UNIQUE TAG (-1 = base relief)
	if (gridSel < 0) lut = s->surfLut;
	else for (auto &ex : s->extras) if (!ex.isImage && ex.tag == gridSel) { lut = ex.lut; break; }
	if (!lut) return 0;
	const unsigned char *c = lut->MapValue(z);   // works for both vtkColorTransferFunction and vtkLookupTable
	out3[0] = c[0] / 255.0; out3[1] = c[1] / 255.0; out3[2] = c[2] / 255.0;
	return 1;
}

// Set the window's coordinate reference system (all three interchangeable forms — PROJ4 / WKT /
// EPSG). Julia resolves them via GMT.jl and pushes them here right after the window opens. Storing
// any of them marks the data as referenced and enables the Geography menu (disabled by default since
// it needs a reference frame); an all-empty CRS disables it again.
// The window's system as ONE string the host transform takes (crs.jl _crs_srs: proj4, else WKT, else
// EPSG:n); "" = unreferenced.
static std::string sceneSrsString(const Scene *s) {
	if (!s->crsProj4.empty()) return s->crsProj4;
	if (!s->crsWkt.empty()) return s->crsWkt;
	return s->crsEpsg != 0 ? "EPSG:" + std::to_string(s->crsEpsg) : std::string();
}

// One element's x,y (2 per vertex, `cur`) brought into system `to`. The first time, the element keeps
// the system it was drawn in (`from`, the window's until now) and those x,y; every crossing after that
// starts from them, so going back to the original system gives the original numbers exactly and no
// error piles up. A vertex the transform cannot place takes its neighbour's position (a NaN vertex
// would poison the actor's bounds). false = nothing changed.
static bool recrossXY(std::string &srcSrs, std::vector<double> &srcXY, const std::string &from,
                      const std::string &to, std::vector<double> &cur) {
	if (cur.empty()) return false;
	if (srcSrs.empty()) { srcSrs = from; srcXY = cur; }
	if (srcXY.size() != cur.size()) { srcSrs = from; srcXY = cur; }   // geometry edited since: re-anchor
	std::vector<double> out = srcXY;
	const int n = int(out.size() / 2);
	if (srcSrs != to && g_juliaSrsXY(srcSrs.c_str(), to.c_str(), out.data(), n) < 0) return false;
	int last = -1;
	for (int i = 0; i < n; i++) {
		if (std::isfinite(out[2*i]) && std::isfinite(out[2*i+1])) { last = i; continue; }
		if (last >= 0) { out[2*i] = out[2*last]; out[2*i+1] = out[2*last+1]; }
	}
	if (last < 0) return false;                 // nothing of it exists in the new system
	for (int i = 0; i < n && !(std::isfinite(out[2*i]) && std::isfinite(out[2*i+1])); i++) {
		int j = i + 1;                          // leading failures: the first good vertex
		while (j < n && !(std::isfinite(out[2*j]) && std::isfinite(out[2*j+1]))) j++;
		out[2*i] = out[2*j]; out[2*i+1] = out[2*j+1];
	}
	cur.swap(out);
	return true;
}

// THE crossing of a window's VECTOR elements when the window changes system (a raster in another
// system adopted into it: a UTM scene opened over a lon/lat map). Every line, polygon, text and symbol
// was crossed into the window's system when it was drawn (crs.jl); without this they kept those
// numbers and sat far outside the new frame -- the S2/Landsat footprints and region box "vanished"
// the moment the scene's image opened. Same host transform as every plot (crs.jl _srs_xy).
static void sceneRecrossVectors(Scene *s, const std::string &from, const std::string &to) {
	if (!g_juliaSrsXY || from.empty() || to.empty() || from == to) return;
	std::vector<double> xy;
	for (auto &ov : s->overlays) {
		if (!ov.baseLine || !ov.baseLine->GetPoints()) continue;
		vtkPoints *pts = ov.baseLine->GetPoints();
		const vtkIdType n = pts->GetNumberOfPoints();
		xy.resize(size_t(n) * 2);
		for (vtkIdType i = 0; i < n; i++) { double p[3]; pts->GetPoint(i, p); xy[2*i] = p[0]; xy[2*i+1] = p[1]; }
		if (!recrossXY(ov.srcSrs, ov.srcXY, from, to, xy)) continue;
		for (vtkIdType i = 0; i < n; i++) { double p[3]; pts->GetPoint(i, p); p[0] = xy[2*i]; p[1] = xy[2*i+1]; pts->SetPoint(i, p); }
		pts->Modified();
		ov.baseLine->Modified();
		if (ov.filled) overlayBuildFill(ov);
		if (!ov.gapAnchors.empty()) overlayRebuildGapCells(s, ov);
	}
	for (auto &pg : s->polys) {
		xy.resize(pg.v.size() * 2);
		for (size_t i = 0; i < pg.v.size(); i++) { xy[2*i] = pg.v[i][0]; xy[2*i+1] = pg.v[i][1]; }
		if (!recrossXY(pg.srcSrs, pg.srcXY, from, to, xy)) continue;
		for (size_t i = 0; i < pg.v.size(); i++) { pg.v[i][0] = xy[2*i]; pg.v[i][1] = xy[2*i+1]; }
		polyRebuildLine(s, pg);
		if (pg.fill) polyRebuildFill(s, pg);
	}
	for (auto &t : s->texts) {
		xy = { t.pos[0], t.pos[1] };
		if (!recrossXY(t.srcSrs, t.srcXY, from, to, xy)) continue;
		t.pos[0] = xy[0]; t.pos[1] = xy[1];
	}
	for (auto &sl : s->symbols) {
		if (sl.xyOrig.empty()) continue;
		xy = sl.xyOrig;
		if (!recrossXY(sl.srcSrs, sl.srcXY, from, to, xy)) continue;
		sl.xyOrig = xy;
		sl.posMode = -1;                        // symbolApplyZ writes the points back from xyOrig
		symbolApplyZ(s, sl);
	}
	applyVE(s);                                 // texts and every actor re-placed at the window's scales
}

GMTVTK_API void gmtvtk_set_crs(void *handle, const char *proj4, const char *wkt, int epsg) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	const std::string was = sceneSrsString(s);
	s->crsProj4 = proj4 ? proj4 : "";
	s->crsWkt   = wkt   ? wkt   : "";
	s->crsEpsg  = epsg;
	sceneRecrossVectors(s, was, sceneSrsString(s));
	if (s->geoMenu) s->geoMenu->menuAction()->setEnabled(s->hasCRS());
	sceneUpdateCrsChip(s);      // the status corner reads the SAME store (never its own copy)
}

// Read the window's CRS back (the counterpart to gmtvtk_set_crs — nothing previously exposed the
// actual proj4/wkt strings, only a "has one at all" boolean via gmtvtk_scene_state). Used by "Crop
// Image (with coords)" to georeference a captured picture with the SAME CRS the window itself
// already carries, so it round-trips through Save Image as a real GeoTIFF. Truncates into the
// caller's buffers (null-terminated); returns the EPSG code (0 if none / window not alive).
GMTVTK_API int gmtvtk_get_crs(void *handle, char *proj4buf, int proj4cap, char *wktbuf, int wktcap) {
	Scene *s = static_cast<Scene*>(handle);
	if (proj4buf && proj4cap > 0) proj4buf[0] = '\0';
	if (wktbuf && wktcap > 0) wktbuf[0] = '\0';
	if (!sceneAlive(s)) return 0;
	if (proj4buf && proj4cap > 0) {
		std::strncpy(proj4buf, s->crsProj4.c_str(), proj4cap - 1);
		proj4buf[proj4cap - 1] = '\0';
	}
	if (wktbuf && wktcap > 0) {
		std::strncpy(wktbuf, s->crsWkt.c_str(), wktcap - 1);
		wktbuf[wktcap - 1] = '\0';
	}
	return s->crsEpsg;
}

// Close a window programmatically (WA_DeleteOnClose -> destroy + bookkeeping). Used to retire an
// empty launcher once a dropped file has been promoted into a full viewer window.
GMTVTK_API void gmtvtk_close(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (sceneAlive(s) && s->win) s->win->close();
}

// Register a freshly-opened file in the persistent Recent Files list (File > Recent Files).
// Called from Julia after a successful open. cat: 0 = grid, 1 = image, 2 = dataset.
GMTVTK_API void gmtvtk_add_recent(const char *path, int cat) {
	addRecentFile(path, cat);
}

// Standalone demo surface (MATLAB peaks) — no host data needed.
GMTVTK_API void gmtvtk_view_demo(void) {
	double zmin = 0.0, zmax = 1.0;
	auto pd = makeGridSurface(140, 140, -3, 3, -3, 3, zmin, zmax);
	double xfac, zfac, ve0;
	computeScales(0, -3, 3, -3, 3, zmin, zmax, xfac, zfac, ve0);
	buildAndShow(pd, -3, 3, -3, 3, zmin, zmax, xfac, zfac, ve0, nullptr, nullptr, 0,
				 nullptr, 0, 0, 0, 0, false, 0, "i'GMT  —  demo");
}

// Register the Julia eval callback used by the in-window console dock. `fn` is a Julia
// @cfunction (signature JuliaEvalFn). Pass nullptr to detach. Called once after dlopen.
GMTVTK_API void gmtvtk_set_julia_eval(JuliaEvalFn fn) {
	g_juliaEval = fn;
}

// Register the console's "is this input complete?" test (signature JuliaCompleteFn), which lets
// Enter on an open block add a continuation line instead of running it. nullptr = every input is
// complete. Called once after dlopen, next to gmtvtk_set_julia_eval.
GMTVTK_API void gmtvtk_set_julia_complete(JuliaCompleteFn fn) {
	g_juliaComplete = fn;
}

// The Julia console's saved command history file: the host passes the Julia REPL's own history file
// at start-up (NULL or "" = nothing saved). Read lazily, when the first console needs it; if a
// console already holds the list, it is read again now, so every open console recalls the new file.
// The test suite uses it to keep its commands out of the user's own history.
GMTVTK_API void gmtvtk_set_console_history_path(const char *path) {
	g_consoleHistPath = (path && path[0]) ? QString::fromUtf8(path) : QString();
	const bool wasLoaded = g_consoleHistLoaded;
	g_consoleHistLoaded = false;
	if (wasLoaded) consoleHistory();
}

// Register the file-drop callback. `fn` is a Julia @cfunction (signature JuliaDropFn) called
// with each dropped file's path; Julia reads + views it. Pass nullptr to detach.
GMTVTK_API void gmtvtk_set_drop_callback(JuliaDropFn fn) {
	g_juliaDrop = fn;
}

// Register the Ctrl+V paste callback (paste.jl `_on_paste`, signature JuliaPasteFn), called
// fn(scene, text, rgb, w, h, nbands): exactly one of `text` (a numeric table) and `rgb` (w*h*nbands
// packed bytes, top row first, borrowed for the call only) carries the clipboard payload. Copied
// FILES never reach here — they go through the drop callback, the same path a real drop takes.
// Pass nullptr to detach (Ctrl+V then only handles copied files).
GMTVTK_API void gmtvtk_set_paste_callback(JuliaPasteFn fn) {
	g_juliaPaste = fn;
}

// Push one execution-error line into a 3-D viewer window's read-only "Errors" tab and raise that
// tab (so a failure in a background callback is VISIBLE in the window, not just on the REPL's
// stderr). `scene` is the window's Scene*; no-op if the handle is dead or has no Errors tab. The
// X,Y tool has its own twin, gmtvtk_xyplot_log. Best-effort: Julia calls this from catch blocks.
GMTVTK_API void gmtvtk_log_error(void *scene, const char *msg) {
	if (msg) sceneLogError(static_cast<Scene*>(scene), QString::fromUtf8(msg));
}

// The SAME line in the SAME log, for a message that is NOT a failure — the counterpart of Julia's
// `_viewer_log_info` (console.jl), which is where the notices come from: "Saved session -> …",
// "Pasted 412 points", "already in this window; nothing was downloaded". Written and left to be
// found: it does NOT raise the status corner's red dot, which is reserved for things that went
// wrong. Everything else about it is gmtvtk_log_error.
GMTVTK_API void gmtvtk_log_info(void *scene, const char *msg) {
	if (msg) sceneLogError(static_cast<Scene*>(scene), QString::fromUtf8(msg), false);
}

// Modal error box — for host failures the user MUST see. sceneLogError alone silently drops the
// message when the window has no Errors console (the bare empty launcher), and even with one the
// bottom tabs may be folded — "it failed but the reason was written somewhere invisible" reads as
// "the feature did nothing" (Focal mechanisms bug reports, 2026-07-04). Runs on the UI thread
// (host callbacks are invoked from menu actions).
// The window's X actor scale (cos(midlat) for geographic windows, 1 for cartesian) — the host
// needs it to build symbols that are ROUND ON SCREEN: a symbol drawn in raw degrees is squeezed
// by xfac on X, so the host pre-divides its X offsets by this (focal-mechanism beachballs; any
// future screen-round symbol). Returns 1.0 for a dead/unknown handle.
GMTVTK_API double gmtvtk_get_xfac(void *scene) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !(s->xfac > 0.0)) return 1.0;
	return s->xfac;
}

GMTVTK_API void gmtvtk_error_box(void *scene, const char *title, const char *msg) {
	Scene *s = static_cast<Scene*>(scene);
	if (!msg) return;
	QWidget *parent = (s && sceneAlive(s)) ? static_cast<QWidget*>(s->win) : nullptr;
	QMessageBox::warning(parent, QString::fromUtf8(title && title[0] ? title : "Error"),
	                     QString::fromUtf8(msg));
}

// Register the basemap-picker callback. `fn` (Julia @cfunction, signature JuliaBaseMapFn) is called
// with a clicked tile's geographic region "W/E/S/N/wrap"; Julia crops data/etopo4.jpg + adds it.
GMTVTK_API void gmtvtk_set_basemap_callback(JuliaBaseMapFn fn) {
	g_juliaBaseMap = fn;
}

// Set the host-side version lines Help > About shows (GMT version, GMT.jl version, and whether GMT
// is a system-wide install or GMT_jll). Pushed from Julia at __init__; one or more "\n"-separated lines.
GMTVTK_API void gmtvtk_set_about_info(const char *txt) {
	g_aboutHostInfo = QString::fromUtf8(txt ? txt : "");
}

#ifdef GMTVTK_MBEDIT
// Parking for every MB-System tool window (MbEditHost::park & co., mbeditViewerHost): the viewer's
// ONE parked-tool list, with the Show / Delete menu every parked tool has.
static void mbHostPark(void *win, QWidget *tool, const char *label, std::function<void()> show,
                       std::function<void()> remove) {
	Scene *s = static_cast<Scene *>(win);
	if (!sceneAlive(s) || !tool)
		return;
	parkTool(s, tool, QString::fromUtf8(label), IC_Polyline,
	         QString::fromUtf8(label) + " — double-click to bring it back, click for Show / Delete", show,
	         [show, remove](const QPoint &at) {
		QMenu menu;
		QAction *aShow = menu.addAction("Show");
		menu.addSeparator();
		QAction *aDel = menu.addAction("Delete");
		QAction *pick = menu.exec(at);
		if (pick == aShow)
			show();
		else if (pick == aDel)
			remove();
	});
}
static void mbHostUnpark(void *win, QWidget *tool) { unparkTool(static_cast<Scene *>(win), tool); }
// the window it was opened from; else the most recent viewer window; else any open one
static void *mbHostParkWhere(void *preferred) {
	Scene *s = static_cast<Scene *>(preferred);
	if (sceneAlive(s))
		return s;
	if (sceneAlive(g_lastScene))
		return g_lastScene;
	for (Scene *o : g_scenes)
		if (sceneAlive(o) && o->win)
			return o;
	return nullptr;
}
static void mbHostParkOnMinimise(QWidget *tool, std::function<void()> park) { parkOnMinimise(tool, std::move(park)); }

// An MB-System x,y line (a navigation track, a swath bound) laid on a viewer window, through the
// overlay door. A track has NO z of its own: the z = 0 it is handed with is geometry, not data, so
// it is flagged as a placeholder and its Data table shows #/X/Y only. It is NOT clamped on arrival:
// it gets the handle's own "Clamp to ground" like every line, and the user turns it on.
// every track mbHostAddTrack has put in a window, by its actor (compared, never dereferenced): what
// mbeditviz's map opening reads to tell an MB-System navigation line from any other line
static std::set<vtkActor *> g_mbTrackActors;
static bool mbHostAddTrack(void *win, const double *xyz, int npts, const int *segoff, int nseg, double r, double g,
                           double b, double width, const char *name, const char *group) {
	// a track is a LINE: "Convert to points" on it is an offer to turn a ship's track into a dot cloud
	if (gmtvtk_add_overlay_ex4_h(win, xyz, npts, segoff, nseg, /*mode=lines*/1, r, g, b, width, 0.0, name, group, "",
	                             /*noConvertToPoints=*/1, /*zIsPlaceholder=*/1, /*noDataTable=*/0, "") != 1)
		return false;
	// ...nor an area: no "Fill polygons" on it (the overlay just added is the last one)
	Scene *s = static_cast<Scene *>(win);
	if (sceneAlive(s) && !s->overlays.empty()) {
		s->overlays.back().noFill = true;
		s->overlays.back().mbNav = name ? name : "";   // its "MB-System" menu (55_lineprops.cpp)
		g_mbTrackActors.insert(s->overlays.back().actor.Get());
	}
	return true;
}

// THE VIEWER'S 3-D VIEW for an MB-System tool window (MbEditHost::view3d*): GLView, its own Scene,
// the trackball style and enableGizmo — built exactly as the Fault plane demo builds its view
// (68_faultdemo.cpp), so the tool navigates like every iGMT 3-D view and none of it is re-done.
// The one thing GLView cannot know: while the tool has an edit mode ARMED, the left button is the
// tool's. QVTKOpenGLNativeWidget::event() hands every event to VTK BEFORE any mouse*Event, so the
// left button is taken here, in event(), before VTK can see it — the gizmo and the trackball then
// never act on an edit. Unarmed, every event goes on to GLView untouched.
class MbView3D : public GLView {
public:
	explicit MbView3D(QWidget *parent) : GLView() { setParent(parent); }
	std::function<bool()> armed;
	std::function<void(int, int, int)> tool;          // 0 press, 1 move, 2 release; device px, bottom-left
	std::function<void(QKeyEvent *, bool)> key;
	Scene *scene = nullptr;
	std::vector<vtkProp *> ownProps;                  // the gizmo's: never framed, never a recentre target
	bool leftOwned = false;                           // an armed press started here: its moves/release too
protected:
	bool event(QEvent *e) override {
		const QEvent::Type t = e->type();
		if (t == QEvent::MouseButtonPress || t == QEvent::MouseButtonDblClick || t == QEvent::MouseMove ||
		    t == QEvent::MouseButtonRelease) {
			auto *me = static_cast<QMouseEvent *>(e);
			const bool left = me->button() == Qt::LeftButton;
			const bool startsEdit = (t == QEvent::MouseButtonPress || t == QEvent::MouseButtonDblClick) && left &&
			                        armed && armed();
			if (startsEdit || leftOwned) {
				double x, y;
				displayPxFromQt(this, renderWindow(), me->position().toPoint(), x, y);
				if (t == QEvent::MouseButtonPress && left) {
					leftOwned = true;
					if (tool) tool(0, int(x), int(y));
				}
				else if (t == QEvent::MouseMove && leftOwned) {
					if (tool) tool(1, int(x), int(y));
				}
				else if (t == QEvent::MouseButtonRelease && left && leftOwned) {
					leftOwned = false;
					if (tool) tool(2, int(x), int(y));
				}
				return true;                          // VTK (gizmo, trackball) never sees an edit
			}
		}
		return GLView::event(e);
	}
	void enterEvent(QEnterEvent *e) override {        // the tool window's sliders must not keep the keys
		setFocus(Qt::MouseFocusReason);
		GLView::enterEvent(e);
	}
	void keyPressEvent(QKeyEvent *e) override {
		GLView::keyPressEvent(e);
		if (key) key(e, true);
	}
	void keyReleaseEvent(QKeyEvent *e) override {
		GLView::keyReleaseEvent(e);
		if (key) key(e, false);
	}
};

// the direction every iGMT 3-D window opens with (buildSceneContent, 70_window.cpp): azimuth 0 (looking
// north), 35 degrees above the horizontal, +Z up, perspective. The fit along it is fitSnapView's.
static void mbView3dSetDirection(vtkCamera *cam) {
	const double el = 35.0 * vtkMath::Pi() / 180.0;
	cam->ParallelProjectionOff();
	cam->SetFocalPoint(0, 0, 0);
	cam->SetPosition(0, -std::cos(el), std::sin(el));
	cam->SetViewUp(0, 0, 1);
}

static void *mbView3dMake(QWidget *parent, std::function<bool()> armed, std::function<void(int, int, int)> tool,
                          std::function<void(QKeyEvent *, bool)> key, QWidget **widget, vtkRenderer **ren) {
	auto *v = new MbView3D(parent);
	v->armed = std::move(armed);
	v->tool = std::move(tool);
	v->key = std::move(key);
	vtkNew<vtkGenericOpenGLRenderWindow> rw;
	v->setRenderWindow(rw);
	vtkSmartPointer<vtkRenderer> r = vtkSmartPointer<vtkRenderer>::New();
	applyBackgroundPref(r);                           // Preferences "Background color" — the ONE applier
	rw->AddRenderer(r);
	vtkNew<vtkInteractorStyleTrackballCamera> style;  // what buildAndShow installs under the gizmo
	v->interactor()->SetInteractorStyle(style);
	Scene *s = new Scene();
	s->ren = r;
	s->widget = v;
	s->ve = 1.0;
	v->s = s;
	v->scene = s;
	// the props the renderer holds BEFORE the gizmo goes in are none; whatever enableGizmo adds is its own
	s->giz = enableGizmo(s, 0.01);
	vtkPropCollection *pc = r->GetViewProps();
	pc->InitTraversal();
	while (vtkProp *p = pc->GetNextProp())
		v->ownProps.push_back(p);
	mbView3dSetDirection(r->GetActiveCamera());
	// same teardown order as a window's: the gizmo comes off the renderer and the interactor first
	QObject::connect(v, &QObject::destroyed, [s]() {
		disableGizmo(s);
		delete s;
	});
	*widget = v;
	*ren = r;
	return v;
}
static void mbView3dSetBounds(void *view, const double b[6]) {
	auto *v = static_cast<MbView3D *>(view);
	if (!v || !v->scene) return;
	for (int i = 0; i < 6; ++i) v->scene->viewBounds[i] = b[i];
	v->scene->viewBoundsOverride = true;          // what surfGetBounds hands the gizmo and fitSnapView
	// a recentre ('c', the middle click) lands on the tool's content, never on the handle
	v->scene->pickTargets.clear();
	vtkPropCollection *pc = v->scene->ren->GetViewProps();
	pc->InitTraversal();
	while (vtkProp *p = pc->GetNextProp())
		if (std::find(v->ownProps.begin(), v->ownProps.end(), p) == v->ownProps.end() && vtkActor::SafeDownCast(p))
			v->scene->pickTargets.push_back(p);
}
static double mbView3dVE(void *view) {
	auto *v = static_cast<MbView3D *>(view);
	return (v && v->scene && v->scene->ve > 0.0) ? v->scene->ve : 1.0;
}
static void mbView3dSetVE(void *view, double ve) {
	auto *v = static_cast<MbView3D *>(view);
	if (v && v->scene && ve > 0.0) v->scene->ve = ve;
}
static void mbView3dFrame(void *view) {            // the window's own fit, from MB-System's opening direction
	auto *v = static_cast<MbView3D *>(view);
	if (!v || !v->scene) return;
	mbView3dSetDirection(v->scene->ren->GetActiveCamera());
	if (v->scene->giz)
		for (int i = 0; i < 3; ++i) v->scene->giz->panOff[i] = 0.0;
	fitSnapView(v->scene, false);
	v->renderWindow()->Render();
}

// THE SAME TOOL HOOKS ON AN EXISTING VIEWER WINDOW (MbEditHost::view3dAttach, the 3D Soundings pane).
// MbView3D's left-button rule, applied to the window's own GLView from the outside: an event filter
// sees every event before the widget does, so while the tool has an edit mode ARMED its left-button
// gesture is taken here and VTK (gizmo, trackball) never sees it. Unarmed, everything goes on
// untouched. Keys: only while armed, and AFTER the view has had them (the view's own keys first).
struct MbAttach : QObject {
	QPointer<QWidget> w;                     // the window's GLView, while it lives
	Scene *s = nullptr;
	std::function<bool()> armed;
	std::function<void(int, int, int)> tool;
	std::function<void(QKeyEvent *, bool)> key;
	bool leftOwned = false;
	bool inKey = false;
	bool zSaved = false;                     // the window's own z range, kept while mbAttachZRange sets it
	double zmin0 = 0.0, zmax0 = 0.0;
	bool eventFilter(QObject *o, QEvent *e) override {
		if (!sceneAlive(s) || o != s->widget)
			return false;
		const QEvent::Type t = e->type();
		if (t == QEvent::MouseButtonPress || t == QEvent::MouseButtonDblClick || t == QEvent::MouseMove ||
		    t == QEvent::MouseButtonRelease) {
			auto *me = static_cast<QMouseEvent *>(e);
			const bool left = me->button() == Qt::LeftButton;
			// Shift+left starts the tool even unarmed: on a swath cloud's window (the only window this is
			// attached to) Shift+left-drag is the tool's Grab (the tool switches to it for that drag)
			const bool startsEdit = (t == QEvent::MouseButtonPress || t == QEvent::MouseButtonDblClick) && left &&
			                        ((armed && armed()) || (me->modifiers() & Qt::ShiftModifier));
			if (startsEdit || leftOwned) {
				double x, y;
				displayPxFromQt(s->widget, s->widget->renderWindow(), me->position().toPoint(), x, y);
				if (t == QEvent::MouseButtonPress && left) {
					leftOwned = true;
					if (tool) tool(0, int(x), int(y));
				}
				else if (t == QEvent::MouseMove && leftOwned) {
					if (tool) tool(1, int(x), int(y));
				}
				else if (t == QEvent::MouseButtonRelease && left && leftOwned) {
					leftOwned = false;
					if (tool) tool(2, int(x), int(y));
				}
				return true;
			}
		}
		else if ((t == QEvent::KeyPress || t == QEvent::KeyRelease) && !inKey && key && armed && armed()) {
			inKey = true;
			QApplication::sendEvent(o, e);       // the view's own keys first (this filter skips it: inKey)
			inKey = false;
			key(static_cast<QKeyEvent *>(e), t == QEvent::KeyPress);
			return true;
		}
		return false;
	}
};
static void *mbView3dAttach(void *scene, std::function<bool()> armed, std::function<void(int, int, int)> tool,
                            std::function<void(QKeyEvent *, bool)> key, QWidget **widget, vtkRenderer **ren) {
	Scene *s = static_cast<Scene *>(scene);
	if (!sceneAlive(s) || !s->widget || !s->ren)
		return nullptr;
	auto *a = new MbAttach;                  // owned by the tool (view3dDetach), not by the window: the
	a->w = s->widget;                        // window may die first, and the filter goes with it then
	a->s = s;
	a->armed = std::move(armed);
	a->tool = std::move(tool);
	a->key = std::move(key);
	s->widget->installEventFilter(a);
	*widget = s->widget;
	*ren = s->ren;
	return a;
}
static void mbView3dDetach(void *view) {
	auto *a = static_cast<MbAttach *>(view);
	if (!a) return;
	if (a->w) {
		a->w->removeEventFilter(a);
		a->w->unsetCursor();
	}
	if (a->zSaved && sceneAlive(a->s)) {     // the window's own z range back (mbAttachZRange)
		a->s->zmin = a->zmin0;
		a->s->zmax = a->zmax0;
		applyVE(a->s);
		if (a->s->widget) a->s->widget->renderWindow()->Render();
	}
	delete a;
}
// MbEditHost::attachZRange: the cloud window's z range = the tool's shown soundings' (its axes box, frame
// and Reset View follow it -- applyVE re-boxes), the window's own kept for view3dDetach
static void mbAttachZRange(void *view, double zmin, double zmax) {
	auto *a = static_cast<MbAttach *>(view);
	if (!a || !sceneAlive(a->s) || !a->s->surfCloud || !(zmax > zmin)) return;
	if (!a->zSaved) {
		a->zmin0 = a->s->zmin;
		a->zmax0 = a->s->zmax;
		a->zSaved = true;
	}
	if (a->s->zmin == zmin && a->s->zmax == zmax) return;
	a->s->zmin = zmin;
	a->s->zmax = zmax;
	applyVE(a->s);
	if (a->s->widget) a->s->widget->renderWindow()->Render();
}
// the window's own point-cloud actor (null when the window is not a cloud)
static vtkActor *mbAttachCloudActor(void *view) {
	auto *a = static_cast<MbAttach *>(view);
	if (!a || !sceneAlive(a->s) || !a->s->surfCloud) return nullptr;
	return a->s->surf.Get();
}
static void mbAttachFrame(void *view) {
	auto *a = static_cast<MbAttach *>(view);
	if (!a || !sceneAlive(a->s)) return;
	fitSnapView(a->s, false);
	if (a->s->widget) a->s->widget->renderWindow()->Render();
}
// a narrow right-side dock of the window holding `content`; `closed` runs once when it goes
static QWidget *mbAddPane(void *scene, QWidget *content, const char *title, std::function<void()> closed) {
	Scene *s = static_cast<Scene *>(scene);
	if (!sceneAlive(s) || !s->win || !content) {
		delete content;
		return nullptr;
	}
	auto *dock = new QDockWidget(QString::fromUtf8(title ? title : ""), s->win);
	dock->setAttribute(Qt::WA_DeleteOnClose);
	dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
	dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
	content->setFixedWidth(content->width());   // narrow: the .ui's own width
	dock->setWidget(content);
	s->win->addDockWidget(Qt::RightDockWidgetArea, dock);
	QObject::connect(dock, &QObject::destroyed, [closed]() { if (closed) closed(); });
	dock->show();
	return dock;
}

// EXPERIMENTAL (IGMT_WITH_MBEDIT in CMakeLists.txt; Julia lists these in _LIB_OPTIONAL).
// The swath bathymetry editor (MB-System's mbedit, ported: deps/src/mbedit/). Open it, as
// `mbedit -I file -F format`; an empty file opens it with File > Open offered. useEsf decides
// about an existing edit save file: -1 ask, 0 ignore, 1 apply (mbedit -S). 1 = open.
// The MBIO library GMT loaded with its MB-System supplement (GMT_CUSTOM_LIBS), found by the host
// through GMT; "" = none. Every MB-System tool's loader tries it.
GMTVTK_API void gmtvtk_mbedit_set_mbio_hint(const char *path) {
	mbeditSetMbioHint(QString::fromUtf8(path ? path : ""));
}
GMTVTK_API int gmtvtk_mbedit_open(const char *file, int format, int useEsf) {
	ensureApp();
	return mbeditOpenWindow(nullptr, mbeditViewerHost(), QString::fromUtf8(file ? file : ""), format, useEsf) ? 1 : 0;
}
// [open, numfiles, currentfile, nbuffer, ngood, icurrent, nplot, nflagged, nunflagged] -> out[0:n-1]
GMTVTK_API int gmtvtk_mbedit_state(int *out, int n) {
	return mbeditState(out, n);
}
// A key typed on the editor's canvas (mbedit's key macros: x flag view, c unflag view, f forward, ...)
GMTVTK_API int gmtvtk_mbedit_key(int ch) {
	return mbeditKey(ch) ? 1 : 0;
}
// One press + release of the edit button at canvas pixel (x, y), in the current mode
GMTVTK_API int gmtvtk_mbedit_click(int x, int y) {
	return mbeditClick(x, y) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbedit_save_png(const char *path) {
	return (path && mbeditSavePng(QString::fromUtf8(path))) ? 1 : 0;
}
// Quit: the file being edited is saved (its edit save file written), the window closed
GMTVTK_API int gmtvtk_mbedit_close(void) {
	return mbeditClose() ? 1 : 0;
}
#endif // GMTVTK_MBEDIT

#ifdef GMTVTK_MBVELOCITY
// EXPERIMENTAL (IGMT_WITH_MBVELOCITYTOOL in CMakeLists.txt; Julia lists these in _LIB_OPTIONAL).
// The water sound velocity profile editor (MB-System's mbvelocitytool, ported:
// deps/src/mbvelocitytool/). Open it, as `mbvelocitytool -I swath -F format -W editsvp -S displaysvp`;
// every file may be empty. 1 = open and every given file loaded.
GMTVTK_API int gmtvtk_mbvelocity_open(const char *swath, int format, const char *editsvp, const char *displaysvp) {
	ensureApp();
	return mbvelocityOpenWindow(nullptr, mbvelocityViewerHost(), QString::fromUtf8(swath ? swath : ""), format,
	                            QString::fromUtf8(editsvp ? editsvp : ""), QString::fromUtf8(displaysvp ? displaysvp : ""))
	           ? 1 : 0;
}
// [open, edit, nedit, ndisplay, nbuffer, nbeams_with_residuals, canvas_width, canvas_height] -> out[0:n-1]
GMTVTK_API int gmtvtk_mbvelocity_state(int *out, int n) {
	return mbvelocityState(out, n);
}
// The canvas's mouse: button 1 drags the nearest node (x0,y0) -> (x1,y1), 2 adds one, 3 deletes one
GMTVTK_API int gmtvtk_mbvelocity_mouse(int button, int x0, int y0, int x1, int y1) {
	return mbvelocityMouse(button, x0, y0, x1, y1) ? 1 : 0;
}
// Node i of the editable profile -> out[0] depth, out[1] velocity; 0 when there is no such node
GMTVTK_API int gmtvtk_mbvelocity_edit_node(int i, double *out) {
	return (out && mbvelocityEditNode(i, &out[0], &out[1])) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbvelocity_reprocess(void) {
	return mbvelocityReprocess() ? 1 : 0;
}
// File > Save swath svp file (<swath>.svp + the mbprocess parameter file)
GMTVTK_API int gmtvtk_mbvelocity_save_swath_svp(void) {
	return mbvelocitySaveSwathSvp() ? 1 : 0;
}
// File > Save residuals as offsets (<swath>.sbo, <swath>.sbao + the mbprocess parameter file)
GMTVTK_API int gmtvtk_mbvelocity_save_residuals(void) {
	return mbvelocitySaveResiduals() ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbvelocity_save_png(const char *path) {
	return (path && mbvelocitySavePng(QString::fromUtf8(path))) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbvelocity_close(void) {
	return mbvelocityClose() ? 1 : 0;
}
#endif // GMTVTK_MBVELOCITY

#ifdef GMTVTK_MBNAVEDIT
// EXPERIMENTAL (IGMT_WITH_MBNAVEDIT in CMakeLists.txt; Julia lists these in _LIB_OPTIONAL).
// The interactive navigation editor (MB-System's mbnavedit, ported: deps/src/mbnavedit/). Open it, as
// `mbnavedit -I file -F format [-D] [-X] [-P] [-N]`: `files` is newline-separated (each a swath file or a
// datalist), `formats` holds `nfiles` format ids (null: guess each). The switches are -1 to leave one as it
// is; `useprevious` answers the "use the previously edited navigation" question (-1 ask). 1 = a file loaded,
// or the editor open when no file was given.
GMTVTK_API int gmtvtk_mbnavedit_open(const char *files, const int *formats, int nfiles, int browse, int runmbprocess,
                                     int usepingdata, int stripcomments, int useprevious) {
	ensureApp();
	QStringList list;
	if (files && files[0])
		list = QString::fromUtf8(files).split('\n', Qt::SkipEmptyParts);
	std::vector<int> forms;
	for (int i = 0; i < list.size(); i++)
		forms.push_back((formats && i < nfiles) ? formats[i] : 0);
	return mbnaveditOpenWindow(nullptr, mbnaveditViewerHost(), list, forms, browse, runmbprocess, usepingdata, stripcomments,
	                           useprevious) ? 1 : 0;
}
// [open, file_open, numfiles, currentfile, nbuff, current_id, nplot, nload_total, ndump_total,
//  number_plots, model_mode, mode_pick, canvas_width, canvas_height]
GMTVTK_API int gmtvtk_mbnavedit_state(int *out, int n) {
	return mbnaveditState(out, n);
}
// record i: out = [time_d, lon, lat, speed, heading, sensor depth]; *selected = plot selection bits
GMTVTK_API int gmtvtk_mbnavedit_record(int i, double *out, int *selected) {
	return (out && selected && mbnaveditRecord(i, out, selected)) ? 1 : 0;
}
// plot iplot's box: out = [ixmin, ixmax, iymin, iymax, type]
GMTVTK_API int gmtvtk_mbnavedit_plot_box(int iplot, int *out) {
	return (out && mbnaveditPlotBox(iplot, out)) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbnavedit_record_xy(int iplot, int i, int *xy) {
	return (xy && mbnaveditRecordXY(iplot, i, &xy[0], &xy[1])) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbnavedit_mouse(int button, int x0, int y0, int x1, int y1) {
	return mbnaveditMouse(button, x0, y0, x1, y1) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbnavedit_key(int ch) {
	return mbnaveditKey(ch) ? 1 : 0;
}
// click the button / toggle / menu entry of that object name (mbnavedit.ui and its dialogs)
GMTVTK_API int gmtvtk_mbnavedit_press(const char *name) {
	return (name && mbnaveditPress(QString::fromUtf8(name))) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbnavedit_save_png(const char *path) {
	return (path && mbnaveditSavePng(QString::fromUtf8(path))) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbnavedit_close(void) {
	return mbnaveditClose() ? 1 : 0;
}
#endif // GMTVTK_MBNAVEDIT

#ifdef GMTVTK_MBEDITVIZ
// EXPERIMENTAL (IGMT_WITH_MBEDITVIZ in CMakeLists.txt; Julia lists these in _LIB_OPTIONAL).
// mbeditviz's survey map: the grid it makes is a NEW ELEMENT of the window mbeditviz was opened from
// (the derived-variable display law), never a window of its own. It goes in through the SAME doors
// every derived grid uses — gmtvtk_promote_surface_h (which is gmtvtk_add_surface_h unless the
// window is an empty launcher), then gmtvtk_show_new_element_h (checked, the rest unchecked, its own
// axes, Scene Objects unfolded) — and is re-gridded the way transplant.jl swaps one: the base grid
// in place (gmtvtk_replace_base_grid_h), an extra removed and re-added under its name. The handle
// mbeditviz holds is (window, element name, the line groups it added there).
GMTVTK_API int gmtvtk_replace_base_grid_h(void *handle, const float *z, int nx, int ny, double x0, double x1, double y0,
                                          double y1, int geographic, const double *cz, const double *crgb, int ncolor,
                                          const char *name, int zlayout);   // defined further down
GMTVTK_API int gmtvtk_promote_surface_h(void *handle, const float *z, int nx, int ny, double x0, double x1, double y0,
                                        double y1, int geographic, const double *cz, const double *crgb, int ncolor,
                                        const unsigned char *img, int iw, int ih, int ibands, int image_only,
                                        const char *name, int zlayout);
GMTVTK_API void gmtvtk_show_new_element_h(void *handle, const char *name, double x0, double x1, double y0, double y1,
                                          double z0, double z1, int hasBbox, int keepMargin);
GMTVTK_API int gmtvtk_add_surface_h(void *handle, const float *z, int nx, int ny, double x0, double x1, double y0,
                                    double y1, int geographic, const double *cz, const double *crgb, int ncolor,
                                    const unsigned char *img, int iw, int ih, int ibands, int image_only,
                                    const char *name, int zlayout);
GMTVTK_API int gmtvtk_remove_grid_h(void *handle, const char *name);
GMTVTK_API int gmtvtk_remove_overlay_group_h(void *handle, const char *groupName);
GMTVTK_API void *gmtvtk_open_empty(const char *title);

struct MbVizMap {
	Scene *s = nullptr;
	std::string name;                    // the grid element's Scene Objects name
};
// the line groups each result put in its window, kept past mapClose so a re-grid under the same name
// replaces them instead of piling a second copy on top (the "replace, never pile up" rule)
static std::map<std::pair<Scene *, std::string>, std::set<std::string>> g_mbVizGroups;
// mbeditviz's own navigation tracks, by actor (compared, never dereferenced): their navigation name,
// which they do NOT carry as Overlay::mbNav (that puts the "MB-System" editors menu on a line)
static std::map<vtkActor *, std::string> g_mbVizTrackNav;

static bool mbVizIsBase(Scene *s, const std::string &name) {
	return !s->emptyStart && !s->gridZ.empty() && s->surfName == name;
}
static ExtraObj *mbVizExtra(Scene *s, const std::string &name) {
	for (auto &ex : s->extras)
		if (!ex.isImage && ex.name == name)
			return &ex;
	return nullptr;
}

static MbEditVizHost mbeditvizViewerHost() {
	MbEditVizHost h;
	h.base = mbeditViewerHost();
	h.base.busyText = [](const char *text) {      // the app's ONE busy notice, named for this tool
		if (!g_progress)
			showBusyDialog("MBeditviz");
		if (g_progress) {
			g_progress->setLabelText(QString::fromUtf8(text));
			QApplication::processEvents();
		}
	};
	// the window mapOpen resolves `into` to (below): is it a geographic map? An empty launcher has no
	// coordinate system yet -- it takes the map's own.
	h.mapWindowGeographic = [](void *into) {
		Scene *s = static_cast<Scene *>(mbHostParkWhere(into));
		return sceneAlive(s) && !s->emptyStart && s->baseGeog != 0;
	};
	h.mapOpen = [](void *into, const char *title, const float *z, int nx, int ny, double x0, double x1, double y0,
	               double y1, int geographic, const double *cz, const double *crgb, int ncolor) -> void * {
		Scene *s = static_cast<Scene *>(mbHostParkWhere(into));   // the parent window, else the most recent
		if (!s)
			s = static_cast<Scene *>(gmtvtk_open_empty("MBeditviz"));
		if (!sceneAlive(s) || !title || !title[0])
			return nullptr;
		const std::string name = title;
		// a previous result of this name: its lines go, its grid is replaced
		auto key = std::make_pair(s, name);
		for (const std::string &g : g_mbVizGroups[key])
			gmtvtk_remove_overlay_group_h(s, g.c_str());
		g_mbVizGroups[key].clear();
		int ok;
		if (mbVizIsBase(s, name))
			ok = gmtvtk_replace_base_grid_h(s, z, nx, ny, x0, x1, y0, y1, geographic, cz, crgb, ncolor, title, 0);
		else {
			gmtvtk_remove_grid_h(s, title);
			ok = gmtvtk_promote_surface_h(s, z, nx, ny, x0, x1, y0, y1, geographic, cz, crgb, ncolor, nullptr, 0, 0, 0, 0,
			                              title, 0);
		}
		if (!ok || !sceneAlive(s))
			return nullptr;
		double z0 = 1e300, z1 = -1e300;
		for (size_t i = 0; i < size_t(nx) * size_t(ny); i++)
			if (!std::isnan(z[i])) {
				z0 = std::min(z0, double(z[i]));
				z1 = std::max(z1, double(z[i]));
			}
		if (z0 > z1) {
			z0 = 0.0;
			z1 = 1.0;
		}
		// THE transition every new raster takes: checked, the rest unchecked, its own axes
		gmtvtk_show_new_element_h(s, title, x0, x1, y0, y1, z0, z1, /*hasBbox=*/1, /*keepMargin=*/0);
		// ...and the navigation lines of the layers it just unchecked go with them: this map shows the
		// lines mbeditviz was given (added next, on THIS layer), never every line mbgrdviz read. Each is
		// only unchecked -- its row stays, ticking it brings it back.
		const int owner = activeOwnerTag(s);
		bool hid = false;
		for (auto &ov : s->overlays)
			if (ov.actor && ov.veOwner != owner && g_mbTrackActors.count(ov.actor.Get()) && ov.actor->GetVisibility()) {
				ov.actor->SetVisibility(0);
				hid = true;
			}
		if (hid) {
			rebuildSceneObjects(s);
			if (s->widget && s->widget->renderWindow())
				s->widget->renderWindow()->Render();
		}
		auto *mp = new MbVizMap;
		mp->s = s;
		mp->name = name;
		return mp;
	};
	h.mapAlive = [](void *map) {
		auto *mp = static_cast<MbVizMap *>(map);
		return mp && sceneAlive(mp->s) && (mbVizIsBase(mp->s, mp->name) || mbVizExtra(mp->s, mp->name));
	};
	h.mapScene = [](void *map) -> void * {
		auto *mp = static_cast<MbVizMap *>(map);
		return (mp && sceneAlive(mp->s)) ? mp->s : nullptr;
	};
	h.mapClose = [](void *map) { delete static_cast<MbVizMap *>(map); };   // the data stays in the window
	h.mapUpdate = [](void *map, const float *z, int nx, int ny, double x0, double x1, double y0, double y1, int geographic,
	                 const double *cz, const double *crgb, int ncolor) {
		auto *mp = static_cast<MbVizMap *>(map);
		if (!mp || !sceneAlive(mp->s))
			return false;
		Scene *s = mp->s;
		const char *nm = mp->name.c_str();
		if (mbVizIsBase(s, mp->name))
			return gmtvtk_replace_base_grid_h(s, z, nx, ny, x0, x1, y0, y1, geographic, cz, crgb, ncolor, nm, 0) == 1;
		gmtvtk_remove_grid_h(s, nm);
		return gmtvtk_add_surface_h(s, z, nx, ny, x0, x1, y0, y1, geographic, cz, crgb, ncolor, nullptr, 0, 0, 0, 0, nm, 0) == 1;
	};
	h.mapAddLines = [](void *map, const double *xyz, int npts, const int *segoff, int nseg, double r, double g, double b,
	                   double width, const char *name, const char *group) {
		auto *mp = static_cast<MbVizMap *>(map);
		if (!mp || !sceneAlive(mp->s))
			return false;
		if (group && group[0])
			g_mbVizGroups[std::make_pair(mp->s, mp->name)].insert(group);
		if (!mbHostAddTrack(mp->s, xyz, npts, segoff, nseg, r, g, b, width, name, group))
			return false;
		// mbeditviz's OWN tracks are already in an editor: no "MB-System" menu on them (or on their
		// group), which would open mbeditviz from mbeditviz's own output again and again. Their
		// navigation name is kept here instead, for the map's nav pick (mapShapes).
		Overlay &ov = mp->s->overlays.back();
		g_mbVizTrackNav[ov.actor.Get()] = ov.mbNav;
		ov.mbNav.clear();
		return true;
	};
	h.mapShapes = [](void *map) {
		std::vector<MbEditVizShape> out;
		auto *mp = static_cast<MbVizMap *>(map);
		Scene *s = mp ? mp->s : nullptr;
		if (!sceneAlive(s))
			return out;
		for (const auto &pg : s->polys) {
			MbEditVizShape sh;
			sh.name = pg.name;
			sh.closed = pg.closed;
			sh.isRect = pg.isRect;
			for (const auto &p : pg.v)
				sh.v.push_back({p[0], p[1]});
			out.push_back(std::move(sh));
		}
		// the imported line selected with a double-click (edited in place, Scene::ovEdit): a navigation
		// track is a source line as good as a drawn one
		const EditVerts e = editVerts(s);
		if (e.ov && e.valid()) {
			MbEditVizShape sh;
			sh.name = e.ov->name;
			sh.closed = e.closedRing();
			sh.selected = true;
			sh.nav = e.ov->mbNav;
			if (sh.nav.empty()) {
				auto it = g_mbVizTrackNav.find(e.ov->actor.Get());
				if (it != g_mbVizTrackNav.end())
					sh.nav = it->second;
			}
			for (int i = 0; i < e.n(); i++) {
				double p[3];
				e.get(i, p);
				sh.v.push_back({p[0], p[1]});
			}
			out.push_back(std::move(sh));
		}
		return out;
	};
	h.mapColor = [](void *map, double z, double rgb[3]) {   // ITS grid's own colours, not the window's bar
		auto *mp = static_cast<MbVizMap *>(map);
		if (!mp || !sceneAlive(mp->s))
			return false;
		vtkScalarsToColors *lut = nullptr;
		if (mbVizIsBase(mp->s, mp->name))
			lut = mp->s->surfLut;
		else if (ExtraObj *ex = mbVizExtra(mp->s, mp->name))
			lut = ex->lut;
		if (!lut)
			return false;
		lut->GetColor(z, rgb);
		return true;
	};
	h.mapWindow = [](void *map) -> QWidget * {
		auto *mp = static_cast<MbVizMap *>(map);
		return (mp && sceneAlive(mp->s)) ? mp->s->win : nullptr;
	};
	return h;
}

// Open mbeditviz, as `mbeditviz -I file -F format`; an empty file opens it with the file list empty.
// outputMode: 0 edit, 1 browse. 1 = open (and, with a file, at least one file listed).
GMTVTK_API int gmtvtk_mbeditviz_open(const char *file, int format, int outputMode) {
	ensureApp();
	return mbeditvizOpenWindow(nullptr, mbeditvizViewerHost(), QString::fromUtf8(file ? file : ""), format, outputMode) ? 1 : 0;
}
// [open, numfiles, numloaded, gridstatus, nx, ny, nselected, nselected_flagged, editor_open] -> out[0:n-1]
GMTVTK_API int gmtvtk_mbeditviz_state(int *out, int n) {
	return mbeditvizState(out, n);
}
// View All, then the grid dialog's Apply with this cell size in metres (<=0: the suggested one)
GMTVTK_API int gmtvtk_mbeditviz_view_all(double cellsize) {
	return mbeditvizViewAll(cellsize) ? 1 : 0;
}
// the soundings of the drawn shape `shape` into the 3-D editor: what 0 region, 1 area, 2 nav
GMTVTK_API int gmtvtk_mbeditviz_select(int what, const char *shape) {
	return mbeditvizSelect(what, QString::fromUtf8(shape ? shape : "")) ? 1 : 0;
}
// a region given by its corners, in the survey map's (projected, metre) coordinates
GMTVTK_API int gmtvtk_mbeditviz_select_box(double x0, double x1, double y0, double y1) {
	return mbeditvizSelectBox(x0, x1, y0, y1) ? 1 : 0;
}
// the 3-D editor: a key macro, an edit mode (0 toggle .. 5 info), one left click on sounding i
GMTVTK_API int gmtvtk_mbeditviz_editor_key(int ch) {
	return mbeditvizEditorKey(ch) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbeditviz_editor_mode(int mode) {
	return mbeditvizEditorMode(mode) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbeditviz_editor_click(int i) {
	return mbeditvizEditorClickSounding(i) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbeditviz_editor_save_png(const char *path) {
	return (path && mbeditvizEditorSavePng(QString::fromUtf8(path))) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbeditviz_close_editor(void) {
	return mbeditvizCloseEditor() ? 1 : 0;
}
// close the survey map: the grid goes, and the edits are written to the edit save files
GMTVTK_API int gmtvtk_mbeditviz_close_map(void) {
	return mbeditvizCloseMap() ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbeditviz_close(void) {
	return mbeditvizClose() ? 1 : 0;
}
// The 3D Soundings pane of the swath point cloud the window `handle` shows: its soundings, every one,
// editable in a narrow right-side pane. 1 = open. The soundings are mbgetdata's (MB-System's GMT module, run by the host with -A-1000000): lon, lat, z
// each nping x nbeam, column-major (ping fastest), NaN = no beam, flagged beams shifted by -1000000.
// ptime / pfile: every ping's time and its file (an index into `files`, '\n'-separated) -- mblist -OM.F,
// what the pane saves its edits by (each file's .esf).
GMTVTK_API int gmtvtk_mb_cloud_pane_h(void *handle, const double *lon, const double *lat, const double *z, int nping,
                                      int nbeam, const char *name, const double *ptime, const int *pfile,
                                      const char *files) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !s->surfCloud)
		return 0;
	const QStringList fl = QString::fromUtf8(files ? files : "").split('\n', Qt::SkipEmptyParts);
	return mb3dsdgOpenCloud(s, mbeditViewerHost(), lon, lat, z, nping, nbeam, QString::fromUtf8(name ? name : ""), ptime,
	                        pfile, fl) ? 1 : 0;
}
// The GOOD soundings of window `handle`'s swath-cloud pane as they stand (its edits included): lon/lat/z
// triples into xyz (up to cap; null xyz counts). The count, -1 when the window has no such pane. What
// the pane's CUBE gridding grids (src/interpolate.jl).
GMTVTK_API int gmtvtk_mb_cloud_good_h(void *handle, double *xyz, int cap) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s))
		return -1;
	return mb3dsdgCloudGood(s, xyz, cap);
}
// Mark the grid `name` of window `handle` as gridded from that window's swath point cloud (the 3D
// Soundings pane's Gridding / CUBE): a line area drawn on it then offers "Show point-cloud". 1 = marked
GMTVTK_API int gmtvtk_mb_tag_cloud_grid_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !name)
		return 0;
	for (auto &ex : s->extras)
		if (ex.name == name && !ex.isImage) {
			ex.mbCloudGrid = true;
			return 1;
		}
	return 0;
}
// A line area's "Show point-cloud": the window's swath soundings inside the area, in a NEW point-cloud
// window (gmtvtk_view_points, the window every point cloud gets) with its own 3D Soundings pane
// (mb3dsdgOpenAreaCloud). Closing that window is its pane's Discard.
// The window a sub-cloud view (an area's, a track's) opens in: gmtvtk_view_points, the window every
// point cloud gets, framed on the soundings it is given. ONE maker and ONE closer for both views.
static std::function<void *(const double *, int, const QString &)> mbSubCloudWindowMaker(Scene *s) {
	const int geog = s->baseGeog ? 1 : 0;
	return [geog](const double *xyz, int np, const QString &title) -> void * {
		double x0 = xyz[0], x1 = xyz[0], y0 = xyz[1], y1 = xyz[1];
		for (int i = 1; i < np; i++) {
			x0 = std::min(x0, xyz[3 * i]);  x1 = std::max(x1, xyz[3 * i]);
			y0 = std::min(y0, xyz[3 * i + 1]);  y1 = std::max(y1, xyz[3 * i + 1]);
		}
		return gmtvtk_view_points(xyz, np, nullptr, nullptr, 0, x0, x1, y0, y1, geog, 3.0, 1.0, 0.0, 0.0,
		                          title.toUtf8().constData());
	};
}
static void mbSubCloudWindowClose(void *w) { if (sceneAlive(static_cast<Scene *>(w))) gmtvtk_close(w); }

static void mbShowAreaCloud(Scene *s, const std::vector<std::array<double, 3>> &ring) {
	if (!sceneAlive(s) || ring.size() < 4)
		return;
	std::vector<double> xy;
	const size_t n = (ring.front() == ring.back()) ? ring.size() - 1 : ring.size();   // the closing duplicate
	for (size_t i = 0; i < n; i++) {
		xy.push_back(ring[i][0]);
		xy.push_back(ring[i][1]);
	}
	QApplication::setOverrideCursor(Qt::WaitCursor);
	mb3dsdgOpenAreaCloud(s, xy.data(), int(xy.size() / 2), mbSubCloudWindowMaker(s), mbSubCloudWindowClose);
	QApplication::restoreOverrideCursor();
}

// A navigation track's "Show point-cloud" (its "MB-System" submenu, addMbSystemMenu): the soundings of
// its swath file(s), in the same view an area gets. Accept / Discard / the parent's pane: the same.
static void mbShowFilesCloud(Scene *s, const QStringList &files) {
	if (!sceneAlive(s) || files.isEmpty())
		return;
	QApplication::setOverrideCursor(Qt::WaitCursor);
	mb3dsdgOpenFileCloud(s, files, mbSubCloudWindowMaker(s), mbSubCloudWindowClose);
	QApplication::restoreOverrideCursor();
}
// The 3D Soundings pane's Residues: window `handle`'s good soundings (gmtvtk_mb_cloud_good_h's order) at
// z = res[i], the sounding minus the surface its Gridding made (NaN = off that grid, left out), in the same
// view an area gets -- Accept hands its flags to the full cloud, so the next Gridding drops them. 1 = opened
GMTVTK_API int gmtvtk_mb_residue_cloud_h(void *handle, const double *res, int n) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !res || n <= 0)
		return 0;
	QApplication::setOverrideCursor(Qt::WaitCursor);
	const bool ok = mb3dsdgOpenResidueCloud(s, res, n, mbSubCloudWindowMaker(s), mbSubCloudWindowClose);
	QApplication::restoreOverrideCursor();
	return ok ? 1 : 0;
}
// The open residue view's Auto flag slider, moved to t (0.1 .. 1) as the user moves it: the soundings
// farther from the surface than t x the largest residue get flagged. The good count after it, -1 = none
GMTVTK_API int gmtvtk_mb_residue_autoflag(double t) {
	if (!mb3dsdgAutoFlag(t))
		return -1;
	int drawn = 0, good = 0, flagged = 0;
	mb3dsdgCounts(&drawn, &good, &flagged);
	return good;
}
// The window the open swath-cloud pane is docked in -- a residue / area / track view's own window while one
// is open. Null = no pane
GMTVTK_API void *gmtvtk_mb_pane_scene() {
	return mb3dsdgCloudScene();
}
// Window `handle`'s swath cloud has been gridded (the pane's Gridding / CUBE made a surface in it): its
// pane offers Residues. 1 = the window has such a pane
GMTVTK_API int gmtvtk_mb_cloud_gridded_h(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || mb3dsdgCloudName(s).isEmpty())
		return 0;
	mb3dsdgCloudGridded(s);
	return 1;
}
// The same from the host: window `handle`'s cloud, the soundings of the swath file `file`. 1 = opened
GMTVTK_API int gmtvtk_mb_file_cloud_h(void *handle, const char *file) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !file || !*file)
		return 0;
	mbShowFilesCloud(s, QStringList{ QString::fromUtf8(file) });
	return mb3dsdgAreaOpen() ? 1 : 0;
}
// The same "Show point-cloud" from coordinates: the soundings of window `handle`'s swath cloud inside the
// polygon of n x,y vertices (true coords). 1 = the area window and its pane opened
GMTVTK_API int gmtvtk_mb_area_cloud_h(void *handle, const double *xy, int n) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !xy || n < 3)
		return 0;
	std::vector<std::array<double, 3>> ring;
	for (int i = 0; i < n; i++)
		ring.push_back({xy[2 * i], xy[2 * i + 1], 0.0});
	ring.push_back(ring.front());
	mbShowAreaCloud(s, ring);
	return mb3dsdgAreaOpen() ? 1 : 0;
}
// The open 3D Soundings view: out[0] points it draws, out[1] good, out[2] flagged soundings. 1 = open
GMTVTK_API int gmtvtk_mb_soundings_counts(int *out) {
	return (out && mb3dsdgCounts(&out[0], &out[1], &out[2])) ? 1 : 0;
}
// The open 3D Soundings pane's buttons that are shown: bit 0 CUBE filter, bit 1 Gridding, bit 2 Discard
// (an area / track view). -1 = no pane
GMTVTK_API int gmtvtk_mb_pane_buttons() {
	return mb3dsdgPaneButtons();
}
// View > Show flagged of the open 3D Soundings view, through its menu entry. 1 = done
GMTVTK_API int gmtvtk_mb_soundings_show_flagged(int on) {
	return mb3dsdgSetShowFlagged(on != 0) ? 1 : 0;
}
// The open area pane's Accept (accept = 1) or Discard (0), as its buttons. 1 = there was one
GMTVTK_API int gmtvtk_mb_area_finish_h(int accept) {
	return mb3dsdgAreaFinish(accept != 0) ? 1 : 0;
}
// CUBE flagging on window `handle`'s swath-cloud pane: the good soundings (gmtvtk_mb_cloud_good_h's
// order) where bad[i] != 0 become FILTER flags of the pane, saved by its Save. How many, -1 = no pane.
GMTVTK_API int gmtvtk_mb_cloud_flag_h(void *handle, const unsigned char *bad, int n) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s))
		return -1;
	return mb3dsdgCloudFlag(s, bad, n);
}
// CUBE flagging of swath files with no pane: n soundings (ping index, beam) written as FILTER flags to
// each file's .esf -- `files` '\n'-separated, ptime / pfile (nping) every ping's time and file index.
// n, or -1 on failure.
GMTVTK_API int gmtvtk_mb_esf_flag(const char *files, const double *ptime, const int *pfile, int nping,
                                  const int *ping, const int *beam, int n) {
	ensureApp();                              // the MBIO loader may ask through a message box
	const QStringList fl = QString::fromUtf8(files ? files : "").split('\n', Qt::SkipEmptyParts);
	return mb3dsdgEsfFlag(mbeditViewerHost(), fl, ptime, pfile, nping, ping, beam, n);
}
// The ship's navigation lines of that pane's window: n ping positions (lon, lat), `line` (n) the index
// into `files` ('\n'-separated) of the file each belongs to -- one track per file, named for it, laid
// through mbHostAddTrack (the door mbgrdviz's navigation takes: an ordinary line element, its Scene
// Objects row under the master group `group`, double-click, properties). The pane's Navigation toggle
// shows / hides them with gmtvtk_set_vector_visible_h, the one vector visibility setter. `formats`
// (nformats, one per file) the MBIO formats: each track keeps its file and format (Overlay::mbFile /
// mbFormat) for the "MB-System" menu mbgrdviz's tracks have. 1 = laid
GMTVTK_API int gmtvtk_mb_cloud_nav_h(void *handle, const double *lon, const double *lat, const int *line, int n,
                                     const char *files, const int *formats, int nformats, const char *group) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !lon || !lat || !line || n < 2)
		return 0;
	const QStringList fl = QString::fromUtf8(files ? files : "").split('\n', Qt::SkipEmptyParts);
	const std::string grp = group && *group ? group : "Navigation";
	auto names = std::make_shared<std::vector<std::string>>();
	std::vector<double> xyz;
	auto flush = [&](int f) {
		const int npts = int(xyz.size() / 3);
		if (npts >= 2) {
			std::string nm = (f >= 0 && f < fl.size()) ? QFileInfo(fl[f]).fileName().toStdString()
			                                           : "track " + std::to_string(f + 1);
			const int seg[2] = {0, npts};
			if (mbHostAddTrack(s, xyz.data(), npts, seg, 1, 0.0, 0.0, 0.0, 1.5, nm.c_str(), grp.c_str())) {
				names->push_back(nm);
				// no mbgrdviz knows this track: it carries its own file, for its "MB-System" menu
				if (f >= 0 && f < fl.size() && !s->overlays.empty()) {
					s->overlays.back().mbFile = fl[f].toStdString();
					s->overlays.back().mbFormat = (formats && f < nformats) ? formats[f] : 0;
				}
			}
		}
		xyz.clear();
	};
	for (int i = 0; i < n; i++) {
		if (i > 0 && line[i] != line[i - 1])
			flush(line[i - 1]);
		if (std::isnan(lon[i]) || std::isnan(lat[i]) || (lon[i] == 0.0 && lat[i] == 0.0))
			continue;
		xyz.push_back(lon[i]);
		xyz.push_back(lat[i]);
		xyz.push_back(0.0);
	}
	flush(line[n - 1]);
	if (names->empty())
		return 0;
	mb3dsdgSetNavToggle([s, names](bool on) {
		if (!sceneAlive(s))
			return;
		for (const std::string &nm : *names)
			gmtvtk_set_vector_visible_h(s, nm.c_str(), on ? 1 : 0);
	}, true);
	return 1;
}
#endif // GMTVTK_MBEDITVIZ

#ifdef GMTVTK_MBGRDVIZ
// EXPERIMENTAL (IGMT_WITH_MBGRDVIZ in CMakeLists.txt; Julia lists these in _LIB_OPTIONAL).
// mbgrdviz's views are ordinary windows of this viewer. What the tool reads and adds goes through the
// viewer's own doors: the window's base grid, its drawn polygons and one-point symbols (read only),
// gmtvtk_add_poly_full / polygonDelete for routes, addSymbols / sceneDeleteGroup for sites and vectors,
// gmtvtk_add_overlay_ex2_h for navigation, juliaOpenFile for every file, gmtvtk_open_empty and
// gmtvtk_view_grid for new windows.
GMTVTK_API int gmtvtk_add_poly_full(void *handle, const double *xyz, int npts, int closed, int isRect,
                                    double lr, double lg, double lb, double lw, int lstyle,
                                    double fr, double fg, double fb, double fop, const char *name,
                                    const char *groupName);   // defined further down
GMTVTK_API void *gmtvtk_open_empty(const char *title);      // defined further down
// The grid a window shows, for mbgrdviz: THE active-grid resolver (the colour bar's and the
// readout's), so the tool plans on the last opened grid, not on whichever came first. With every
// surface unticked, the grid whose row is ticked (the colour bar's own rule). Needs a real heightfield.
static ActiveGrid mbgrdvizShownGrid(Scene *s) {
	if (!sceneAlive(s))
		return ActiveGrid();
	ActiveGrid ag = resolveActiveGrid(s);       // skips placeholders and images itself
	if (!ag.valid)
		ag = resolveActiveGrid(s, /*requireVisible=*/false);
	if (!ag.valid || !ag.z || ag.nx < 2 || ag.ny < 2 || ag.z->size() < size_t(ag.nx) * size_t(ag.ny))
		return ActiveGrid();
	return ag;
}

static MbGrdVizHost mbgrdvizViewerHost() {
	MbGrdVizHost h;
	h.base = mbeditViewerHost();
	h.base.busyText = [](const char *text) {      // the app's ONE busy notice, named for this tool
		if (!g_progress)
			showBusyDialog("MBgrdviz");
		if (g_progress) {
			g_progress->setLabelText(QString::fromUtf8(text));
			QApplication::processEvents();
		}
	};
	h.alive = [](void *win) { return sceneAlive(static_cast<Scene *>(win)); };
	h.window = [](void *win) -> QWidget * {
		Scene *s = static_cast<Scene *>(win);
		return sceneAlive(s) ? s->win : nullptr;
	};
	h.title = [](void *win) {
		Scene *s = static_cast<Scene *>(win);
		return (sceneAlive(s) && s->win) ? s->win->windowTitle() : QString();
	};
	h.grid = [](void *win, MbGrdVizGrid &g) {
		Scene *s = static_cast<Scene *>(win);
		const ActiveGrid ag = mbgrdvizShownGrid(s);
		if (!ag.valid)
			return false;
		const bool base = ag.z == &s->gridZ;
		g.z = ag.z->toCM();                      // column-major, row 0 = south: the tool's own layout
		g.nx = ag.nx;
		g.ny = ag.ny;
		g.x0 = ag.x0;
		g.x1 = ag.x1;
		g.y0 = ag.y0;
		g.y1 = ag.y1;
		g.dx = (base && s->gdx > 0) ? s->gdx : (ag.x1 - ag.x0) / (ag.nx - 1);
		g.dy = (base && s->gdy > 0) ? s->gdy : (ag.y1 - ag.y0) / (ag.ny - 1);
		g.geographic = ag.geog != 0;
		if (s->crsEpsg > 0)
			g.crs = "EPSG:" + std::to_string(s->crsEpsg);
		else if (!s->crsProj4.empty())
			g.crs = s->crsProj4;
		else if (!s->crsWkt.empty())
			g.crs = s->crsWkt;
		g.name = !ag.name.empty() ? ag.name : (s->win ? s->win->windowTitle().toStdString() : std::string());
		return true;
	};
	h.gridKey = [](void *win) -> std::string {
		const ActiveGrid ag = mbgrdvizShownGrid(static_cast<Scene *>(win));
		if (!ag.valid)
			return std::string();
		char k[128];
		std::snprintf(k, sizeof(k), "|%p|%d|%d|%.17g|%.17g|%.17g|%.17g", static_cast<const void *>(ag.z->data()), ag.nx,
		              ag.ny, ag.x0, ag.x1, ag.y0, ag.y1);
		return ag.name + k;
	};
	h.openFile = [](void *win, const char *path) -> void * {
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s))
			s = static_cast<Scene *>(gmtvtk_open_empty("MBgrdviz"));
		if (!sceneAlive(s))
			return nullptr;
		juliaOpenFile(s, path);
		return sceneAlive(s) ? s : nullptr;
	};
	h.newWindow = [](const char *title, const MbGrdVizGrid &g) -> void * {
		// mbgrdviz's default colour table (Haxby) over the grid's range
		static const double hr[11] = {0.950, 1.000, 1.000, 1.000, 0.941, 0.804, 0.541, 0.416, 0.196, 0.157, 0.145};
		static const double hg[11] = {0.950, 0.729, 0.631, 0.741, 0.925, 1.000, 0.925, 0.922, 0.745, 0.498, 0.224};
		static const double hb[11] = {0.950, 0.522, 0.267, 0.341, 0.475, 0.635, 0.682, 1.000, 1.000, 0.984, 0.686};
		double zmin = 1e30, zmax = -1e30;
		for (float v : g.z)
			if (!std::isnan(v)) {
				zmin = std::min(zmin, double(v));
				zmax = std::max(zmax, double(v));
			}
		if (zmin > zmax) {
			zmin = 0.0;
			zmax = 1.0;
		}
		double cz[11], crgb[33];
		for (int i = 0; i < 11; i++) {   // index 0 = the top of the range, as mbview's table runs
			cz[i] = zmin + (zmax - zmin) * i / 10.0;
			crgb[3 * i] = hr[10 - i];
			crgb[3 * i + 1] = hg[10 - i];
			crgb[3 * i + 2] = hb[10 - i];
		}
		Scene *s = static_cast<Scene *>(gmtvtk_view_grid(g.z.data(), g.nx, g.ny, g.x0, g.x1, g.y0, g.y1, g.geographic ? 1 : 0,
		                                                 cz, crgb, 11, nullptr, 0, 0, 0, 0, 0, 0, title, /*zlayout=BCB*/0));
		if (sceneAlive(s) && !g.geographic && !g.crs.empty()) {   // the new window keeps its parent grid's projection
			// Through the ONE setter, so the EPSG chip and the Geography menu follow it too.
			if (g.crs.rfind("EPSG:", 0) == 0)
				gmtvtk_set_crs(s, "", "", std::atoi(g.crs.c_str() + 5));
			else
				gmtvtk_set_crs(s, g.crs.c_str(), "", 0);
		}
		return s;
	};
	h.lines = [](void *win) {
		std::vector<MbGrdVizLine> out;
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s))
			return out;
		for (const auto &pg : s->polys) {
			if (pg.isFault || pg.isSlip || pg.isMeca || pg.nestKind != 0 || !pg.line)
				continue;
			MbGrdVizLine l;
			l.name = pg.name;
			l.group = pg.groupName;
			l.closed = pg.closed;
			l.isRect = pg.isRect;
			l.v = pg.v;
			if (l.closed && l.v.size() > 1 && l.v.front() == l.v.back())
				l.v.pop_back();                  // the ring's closing duplicate
			pg.line->GetProperty()->GetColor(l.rgb);
			l.width = pg.line->GetProperty()->GetLineWidth();
			out.push_back(std::move(l));
		}
		return out;
	};
	h.selectedLine = [](void *win, MbGrdVizLine &l) {
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s))
			return false;
		const EditVerts e = editVerts(s);   // the ONE view of what a double-click selected
		if (!e.valid() || e.n() < 2 || e.closedRing() || (e.pg && e.pg->closed))
			return false;
		l = MbGrdVizLine();
		l.name = e.pg ? e.pg->name : e.ov ? e.ov->name : std::string("Profile");
		for (int i = 0; i < e.n(); i++) {
			double p[3];
			e.get(i, p);
			l.v.push_back({p[0], p[1], p[2]});
		}
		return true;
	};
	h.hasLine = [](void *win, const char *name) {
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s) || !name)
			return false;
		for (const auto &pg : s->polys)
			if (pg.name == name)
				return true;
		for (const auto &ov : s->overlays)
			if (ov.name == name)
				return true;
		return false;
	};
	h.addLine = [](void *win, const MbGrdVizLine &l) {
		std::vector<double> xyz;
		for (const auto &p : l.v) {
			xyz.push_back(p[0]);
			xyz.push_back(p[1]);
			xyz.push_back(p[2]);
		}
		return gmtvtk_add_poly_full(win, xyz.data(), int(l.v.size()), l.closed ? 1 : 0, 0, l.rgb[0], l.rgb[1], l.rgb[2],
		                            l.width, 0, 0.0, 0.0, 0.0, 0.0, l.name.c_str(), l.group.c_str()) >= 0;
	};
	h.removeLine = [](void *win, const char *name) {
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s) || !name)
			return false;
		for (const auto &pg : s->polys)
			if (pg.name == name && pg.line) {
				polygonDelete(s, pg.line.Get());   // the Scene Objects row's own Remove
				return true;
			}
		return false;
	};
	h.points = [](void *win) {
		std::vector<MbGrdVizPoint> out;
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s))
			return out;
		for (const auto &sl : s->symbols) {
			if (!sl.oneShot || sl.xyOrig.size() < 2)
				continue;
			MbGrdVizPoint p;
			p.name = sl.name;
			p.x = sl.xyOrig[0];
			p.y = sl.xyOrig[1];
			p.z = sl.zOrig.empty() ? 0.0 : sl.zOrig[0];
			p.rgb[0] = sl.fillRGB[0];
			p.rgb[1] = sl.fillRGB[1];
			p.rgb[2] = sl.fillRGB[2];
			p.sizePx = sl.sizePx;
			out.push_back(std::move(p));
		}
		return out;
	};
	h.addPoints = [](void *win, const std::vector<MbGrdVizPoint> &pts, const char *master) {
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s))
			return false;
		for (const MbGrdVizPoint &p : pts) {
			const double xyz[3] = {p.x, p.y, p.z};
			addSymbols(s, xyz, 1, "c", p.sizePx, /*filled=*/1, p.rgb[0], p.rgb[1], p.rgb[2], 0.0, 0.0, 0.0, 1.0, p.name,
			           nullptr, /*oneShot=*/true);
			if (master && master[0])
				s->groupMaster[p.name] = master;
		}
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow())
			s->widget->renderWindow()->Render();
		return true;
	};
	h.removePoint = [](void *win, const char *name) {
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s) || !name || !name[0])
			return false;
		sceneDeleteGroup(s, {GroupChild(GroupChild::SymbolLayer, std::string(name))});
		return true;
	};
	h.addLines = mbHostAddTrack;
	h.addColoredPoints = [](void *win, const double *xyz, int npts, const double *rgb, double sizePx, const char *name,
	                        const char *master) {
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s) || npts <= 0)
			return false;
		addSymbols(s, xyz, npts, "c", sizePx, /*filled=*/1, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, std::string(name ? name : ""),
		           nullptr, false, nullptr, rgb);
		if (master && master[0])
			s->groupMaster[std::string(name ? name : "")] = master;
		rebuildSceneObjects(s);
		return true;
	};
	h.render = [](void *win) {
		Scene *s = static_cast<Scene *>(win);
		if (sceneAlive(s) && s->widget && s->widget->renderWindow())
			s->widget->renderWindow()->Render();
	};
	h.openMbedit = [](QWidget *parent, const QString &file, int format) {
		return mbeditOpenWindow(parent, mbeditViewerHost(), file, format);
	};
	h.openMbeditviz = [](QWidget *parent, const QString &file, int format, bool replace) {
		return mbeditvizOpenWindow(parent, mbeditvizViewerHost(), file, format, 0, replace);
	};
	h.openMbvelocity = [](QWidget *parent, const QString &file, int format) {
		return mbvelocityOpenWindow(parent, mbvelocityViewerHost(), file, format);
	};
#ifdef GMTVTK_MBNAVEDIT
	h.openMbnavedit = [](QWidget *parent, const QStringList &files, const std::vector<int> &formats) {
		return mbnaveditOpenWindow(parent, mbnaveditViewerHost(), files, formats);
	};
#endif
	// The tool's "Pick in view": the viewer's shared click pick (Scene::vectorPickMode 1, resolved by
	// vectorPickFire) armed on `win`. Each click answers with the clicked track's mbgrdviz name
	// (Overlay::mbNav), "" for a line that is not a track. A null `cb` disarms.
	h.pickNav = [](void *win, std::function<void(const std::string &)> cb) {
		Scene *s = static_cast<Scene *>(win);
		if (!sceneAlive(s))
			return false;
		if (!cb) {
			if (s->vectorPickMode == 1)
				vectorPickDisarm(s);
			s->vectorPickCB = nullptr;
			return true;
		}
		s->vectorPickCB = [s, cb](const std::string &names) {
			const std::string nm = names.substr(0, names.find('\n'));
			if (nm.empty())
				return;                                  // clicked past every line: stay armed
			std::string nav;
			for (const auto &ov : s->overlays)
				if (ov.name == nm && !ov.mbNav.empty()) {
					nav = ov.mbNav;
					break;
				}
			cb(nav);
		};
		s->vectorPickPrevShape = (int)s->polyShape;
		s->vectorPickMode = 1;
		s->vectorPickDbl = false;
		s->vectorPickDrawing = false;
		if (s->widget)
			s->widget->setCursor(Qt::CrossCursor);
		return true;
	};
	return h;
}

// Open mbgrdviz (or raise it), bound to the window `handle` (may be null); with a grid `file`, it is
// opened as mbgrdviz -I opens one (into that window when it is empty, else a new one). 1 = open.
GMTVTK_API int gmtvtk_mbgrdviz_open(void *handle, const char *file) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	return mbgrdvizOpenWindow(nullptr, mbgrdvizViewerHost(), sceneAlive(s) ? s : nullptr, QString::fromUtf8(file ? file : ""))
	           ? 1 : 0;
}
// [open, nviews, current_view_ready, nroute, nsite, nnav, nvector, working_route] -> out[0:n-1]
GMTVTK_API int gmtvtk_mbgrdviz_state(int *out, int n) {
	return mbgrdvizState(out, n);
}
// the engine's file operations: what = MBGRDVIZ_OPEN_* / MBGRDVIZ_SAVE_* (deps/src/mbgrdviz/mbgrdviz.h)
GMTVTK_API int gmtvtk_mbgrdviz_open_file(int what, const char *path) {
	return mbgrdvizOpen(what, QString::fromUtf8(path ? path : "")) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbgrdviz_save(int what, const char *path) {
	return mbgrdvizSave(what, QString::fromUtf8(path ? path : "")) ? 1 : 0;
}
// the route the writers and the profile take (empty: all routes)
GMTVTK_API int gmtvtk_mbgrdviz_select_route(const char *name) {
	return mbgrdvizSelectRoute(QString::fromUtf8(name ? name : "")) ? 1 : 0;
}
// the survey area: a two-point line of the window by name, and its width in metres
GMTVTK_API int gmtvtk_mbgrdviz_set_area(const char *line, double width) {
	return mbgrdvizSetArea(QString::fromUtf8(line ? line : ""), width) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbgrdviz_set_region(const char *rect) {
	return mbgrdvizSetRegion(QString::fromUtf8(rect ? rect : "")) ? 1 : 0;
}
// the survey dialog's values, then Generate Route; the route's name -> name_out (cap bytes); 1 = made
GMTVTK_API int gmtvtk_mbgrdviz_generate_survey(const int *p, const char *name, char *name_out, int cap) {
	if (!p)
		return 0;
	const QString r = mbgrdvizGenerateSurvey(p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10],
	                                         QString::fromUtf8(name ? name : ""));
	if (name_out && cap > 0)
		snprintf(name_out, size_t(cap), "%s", r.toUtf8().constData());
	return r.isEmpty() ? 0 : 1;
}
GMTVTK_API int gmtvtk_mbgrdviz_survey_dismiss(void) {
	return mbgrdvizSurveyDismiss() ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbgrdviz_open_region(void) {
	return mbgrdvizOpenRegion() ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbgrdviz_select_nav(int nav, int selected) {
	return mbgrdvizSelectNav(nav, selected != 0) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbgrdviz_close(void) {
	return mbgrdvizClose() ? 1 : 0;
}
// the navigation line a track of a window was drawn for (by the name it was drawn with); -1 = none
GMTVTK_API int gmtvtk_mbgrdviz_nav_index(const char *track) {
	return mbgrdvizNavIndex(track ? track : "");
}
GMTVTK_API int gmtvtk_mbgrdviz_nav_selected(int nav) {
	return mbgrdvizNavSelected(nav);
}
// "Pick in view" down (1) / up (0); 1 = the pick is armed on the tool's window
GMTVTK_API int gmtvtk_mbgrdviz_pick_nav(int on) {
	return mbgrdvizPickNav(on != 0) ? 1 : 0;
}
// the "MB-System" submenu a Scene Objects element would show: of the overlay `element` (group = 0) or
// of the group handle `element` (group = 1); its items '\n'-separated -> out (cap bytes). Returns the
// number of items (0 = no submenu).
GMTVTK_API int gmtvtk_mbgrdviz_track_menu_test(void *handle, const char *element, int group, char *out, int cap) {
	Scene *s = static_cast<Scene *>(handle);
	if (out && cap > 0)
		out[0] = '\0';
	if (!sceneAlive(s) || !element)
		return 0;
	std::vector<std::string> navs;
	std::vector<std::pair<std::string, int>> own;
	if (group) {
		navs = lineGroupMbNavs(s, element);
		own = lineGroupMbFiles(s, element);
	}
	else
		for (const auto &ov : s->overlays)
			if (ov.name == element && !ov.mbNav.empty()) {
				navs.push_back(ov.mbNav);
				if (!ov.mbFile.empty())
					own.push_back({ov.mbFile, ov.mbFormat});
				break;
			}
	QMenu m;
	addMbSystemMenu(m, navs, s->win, own, s);
	std::string items;
	int n = 0;
	for (QAction *a : m.actions())
		if (QMenu *sub = a->menu()) {
			if (a->text() != "MB-System")
				continue;
			for (QAction *it : sub->actions()) {
				if (!items.empty())
					items += '\n';
				items += it->text().toStdString();
				n++;
			}
		}
	if (out && cap > 0)
		snprintf(out, size_t(cap), "%s", items.c_str());
	return n;
}
// run the submenu's item `which` (0 MBedit .. 3 MBvelocitytool) on the track `track`; 1 = opened
GMTVTK_API int gmtvtk_mbgrdviz_nav_editor(int which, const char *track) {
	return mbgrdvizNavEditor(which, {std::string(track ? track : "")}) ? 1 : 0;
}
#endif // GMTVTK_MBGRDVIZ

#ifdef GMTVTK_MBNAVADJUST
// EXPERIMENTAL (IGMT_WITH_MBNAVADJUST in CMakeLists.txt; Julia lists these in _LIB_OPTIONAL).
// The navigation adjustment tool (MB-System's mbnavadjust, ported: deps/src/mbnavadjust/). Its Julia side
// (src/mbnavadjust.jl) runs the MB-System programs upstream runs through system() and reads grids the way
// GMT_Read_Data hands them to MB-System; both are wired the first time the tool is opened.
//   run(command) -> exit status
//   grid(path, idims[3] = ncols, nrows, registration, dvals[8] = wesn, inc, zmin, zmax, remark[160],
//        data (ncols * nrows floats, north row first, NaN = no data; null = header only), n) -> 1 ok, 0 not
typedef int (*JuliaMbnaRunFn)(const char *command);
typedef int (*JuliaMbnaGridFn)(const char *path, int *idims, double *dvals, char *remark, float *data, long long n);
static JuliaMbnaRunFn g_juliaMbnaRun = nullptr;
static JuliaMbnaGridFn g_juliaMbnaGrid = nullptr;

GMTVTK_API void gmtvtk_set_mbnavadjust_callbacks(JuliaMbnaRunFn run, JuliaMbnaGridFn grid) {
	g_juliaMbnaRun = run;
	g_juliaMbnaGrid = grid;
}

static int mbnavadjustReadGrid(const char *path, struct mbna_gmtgrid *hdr, float *data) {
	if (!g_juliaMbnaGrid || !path || !hdr)
		return 0;
	int idims[3] = {0, 0, 0};
	double dvals[8] = {0, 0, 0, 0, 0, 0, 0, 0};
	char remark[160] = "";
	const long long n = data ? (long long)hdr->n_columns * hdr->n_rows : 0;
	if (g_juliaMbnaGrid(path, idims, dvals, remark, data, n) != 1)
		return 0;
	hdr->n_columns = idims[0];
	hdr->n_rows = idims[1];
	hdr->registration = idims[2];
	for (int i = 0; i < 4; i++)
		hdr->wesn[i] = dvals[i];
	hdr->inc[0] = dvals[4];
	hdr->inc[1] = dvals[5];
	hdr->z_min = dvals[6];
	hdr->z_max = dvals[7];
	std::memcpy(hdr->remark, remark, sizeof(hdr->remark));
	hdr->remark[sizeof(hdr->remark) - 1] = '\0';
	return 1;
}

// The viewer's doors for the tool: mbgrdviz's own (the file door, the window's tracks, the line pick),
// plus a line's pen and a group's removal through the exports every element already has.
static MbNavAdjustHost mbnavadjustViewerHost() {
	MbNavAdjustHost h;
	h.base = mbeditViewerHost();
	h.base.busyText = [](const char *text) {      // the app's ONE busy notice, named for this tool
		if (!g_progress)
			showBusyDialog("MBnavadjust");
		if (g_progress) {
			g_progress->setLabelText(QString::fromUtf8(text));
			QApplication::processEvents();
		}
	};
	const MbGrdVizHost gv = mbgrdvizViewerHost();
	h.alive = gv.alive;
	h.window = gv.window;
	h.openFile = [](const char *path, const char *title) -> void * {
		Scene *s = static_cast<Scene *>(gmtvtk_open_empty(title && title[0] ? title : "MBnavadjust"));
		if (!sceneAlive(s))
			return nullptr;
		juliaOpenFile(s, path);
		return sceneAlive(s) ? s : nullptr;
	};
	h.addLine = [](void *win, const double *xyz, int npts, double r, double g, double b, double width, const char *name,
	               const char *group) {
		const int segoff[2] = {0, npts};
		return mbHostAddTrack(win, xyz, npts, segoff, 1, r, g, b, width, name, group);
	};
	h.removeGroup = [](void *win, const char *group) { return gmtvtk_remove_overlay_group_h(win, group) == 1; };
	h.setLineStyle = [](void *win, const char *name, double r, double g, double b, double width) {
		return gmtvtk_set_overlay_style_h(win, name, r, g, b, width, 0, 1.0) == 1;
	};
	h.pickLine = gv.pickNav;
	h.render = gv.render;
	h.run = [](const char *command) { return g_juliaMbnaRun ? g_juliaMbnaRun(command) : -1; };
	h.readGrid = mbnavadjustReadGrid;
	return h;
}

// Geophysics > MB-System > MBnavadjust. Its Julia side is wired the first time it is opened, through the
// warm-up hook (nothing of it at start-up), so the first open waits for it, as mbprocess's entry does.
static void mbnavadjustMenuOpen(QWidget *win, Scene *s) {
	auto open = [win, s]() {
		MbNavAdjustHost h = mbnavadjustViewerHost();
		h.base.parkScene = sceneAlive(s) ? s : nullptr;
		mbnavadjustOpenWindow(win, h);
	};
	if (g_juliaMbnaRun && g_juliaMbnaGrid) {
		open();
		return;
	}
	warmupTool("mbnavadjust");
	QApplication::setOverrideCursor(Qt::WaitCursor);
	auto tries = std::make_shared<int>(0);
	auto step = std::make_shared<std::function<void()>>();
	*step = [win, open, tries, step]() {
		if (!(g_juliaMbnaRun && g_juliaMbnaGrid) && ++*tries < 200) {   // ~10 s, then say so instead of hanging
			QTimer::singleShot(50, win, *step);
			return;
		}
		QApplication::restoreOverrideCursor();
		if (g_juliaMbnaRun && g_juliaMbnaGrid)
			open();
		else
			QMessageBox::warning(win, "MBnavadjust", "The MBnavadjust tool's Julia side did not answer (src/mbnavadjust.jl).");
	};
	QTimer::singleShot(0, win, *step);
}

// Open the tool (or raise it), from viewer window `handle` (may be null: it parks in the first one);
// with a `project` (.nvh), opened as `mbnavadjust -I project`. 1 = open (and the project, when given).
GMTVTK_API int gmtvtk_mbnavadjust_open(void *handle, const char *project) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	MbNavAdjustHost h = mbnavadjustViewerHost();
	h.base.parkScene = sceneAlive(s) ? s : nullptr;
	return mbnavadjustOpenWindow(sceneAlive(s) ? s->win : nullptr, h, QString::fromUtf8(project ? project : "")) ? 1 : 0;
}
// [open, project_open, num_files, num_surveys, num_crossings, num_crossings_analyzed, num_truecrossings,
//  num_ties, num_globalties, inversion_status, grid_status, naverr_mode, view_list, crossing_select,
//  tie_select, modelplot, visualization_status, list_count]
GMTVTK_API int gmtvtk_mbnavadjust_state(int *out, int n) {
	return out ? mbnavadjustState(out, n) : 0;
}
// click the button / toggle / menu entry of that object name (mbnavadjust*.ui)
GMTVTK_API int gmtvtk_mbnavadjust_press(const char *name) {
	return (name && mbnavadjustPress(QString::fromUtf8(name))) ? 1 : 0;
}
// File > New (1) / Open (2) / Import Swath Data (3) / ... as One Survey (4) / Import Reference Grid (5),
// without the file dialog; `format` the MBIO format id of an import (0: from the file name)
GMTVTK_API int gmtvtk_mbnavadjust_file_select(int mode, const char *path, int format) {
	return (path && mbnavadjustFileSelect(mode, QString::fromUtf8(path), format)) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbnavadjust_list_select(int row) {
	return mbnavadjustListSelect(row) ? 1 : 0;
}
// row `row` of the list into `out`; its full length, -1 past the end
GMTVTK_API int gmtvtk_mbnavadjust_list_item(int row, char *out, int cap) {
	const QString s = mbnavadjustListItem(row);
	if (s.isNull())
		return -1;
	const QByteArray b = s.toUtf8();
	if (out && cap > 0)
		std::snprintf(out, size_t(cap), "%s", b.constData());
	return int(b.size());
}
// canvas: 0 contours, 1 misfit, 2 z offset, 3 modelplot
GMTVTK_API int gmtvtk_mbnavadjust_mouse(int canvas, int button, int x0, int y0, int x1, int y1) {
	return mbnavadjustMouse(canvas, button, x0, y0, x1, y1) ? 1 : 0;
}
GMTVTK_API int gmtvtk_mbnavadjust_save_png(int canvas, const char *path) {
	return (path && mbnavadjustSavePng(canvas, QString::fromUtf8(path))) ? 1 : 0;
}
// the message log into `out`; its full length
GMTVTK_API int gmtvtk_mbnavadjust_messages(char *out, int cap) {
	const QByteArray b = mbnavadjustMessages().toUtf8();
	if (out && cap > 0)
		std::snprintf(out, size_t(cap), "%s", b.constData());
	return int(b.size());
}
GMTVTK_API int gmtvtk_mbnavadjust_close(void) {
	return mbnavadjustClose() ? 1 : 0;
}
#endif // GMTVTK_MBNAVADJUST

#ifdef GMTVTK_PCE
// EXPERIMENTAL (IGMT_WITH_PCE in CMakeLists.txt; Julia lists these in _LIB_OPTIONAL).
// The point cloud editor: mbgrdviz's own window doors (a window's grid, the file door), the swath
// editor's host with the busy notice named for this tool.
static PceHost pceViewerHost() {
	PceHost h;
	h.base = mbeditViewerHost();
	h.base.busyText = [](const char *text) {      // the app's ONE busy notice, named for this tool
		if (!g_progress)
			showBusyDialog("pointCloudEditor");
		if (g_progress) {
			g_progress->setLabelText(QString::fromUtf8(text));
			QApplication::processEvents();
		}
	};
	const MbGrdVizHost gv = mbgrdvizViewerHost();
	h.alive = gv.alive;
	h.grid = gv.grid;
	h.openFile = gv.openFile;
	return h;
}

// Open the point cloud editor (or raise it) on the grid of window `handle` (may be null) or on `file`
// (a grid, opened in a window of its own, or a swath file .mb*); elev = the original's -elev. 1 = open.
GMTVTK_API int gmtvtk_pce_open(void *handle, const char *file, int elev) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	return pceOpenWindow(nullptr, pceViewerHost(), sceneAlive(s) ? s : nullptr, QString::fromUtf8(file ? file : ""),
	                     elev != 0) ? 1 : 0;
}
// [open, npoints, ncells, nbad, editmode, selecting, elevprofile, nprofile] -> out[0:n-1]
GMTVTK_API int gmtvtk_pce_state(int *out, int n) {
	return pceState(out, n);
}
GMTVTK_API int gmtvtk_pce_set_edit_mode(int mode) {
	return pceSetEditMode(mode) ? 1 : 0;
}
GMTVTK_API int gmtvtk_pce_set_vertical_exagg(double value) {
	return pceSetVerticalExagg(value) ? 1 : 0;
}
// a rubber band released in select mode, window pixels from the top left
GMTVTK_API int gmtvtk_pce_rubber_band(int x0, int y0, int x1, int y1) {
	return pceRubberBand(x0, y0, x1, y1) ? 1 : 0;
}
GMTVTK_API int gmtvtk_pce_set_elev_profile(int on) {
	return pceSetElevProfile(on != 0) ? 1 : 0;
}
GMTVTK_API int gmtvtk_pce_canvas_size(int *out2) {
	return (out2 && pceCanvasSize(&out2[0], &out2[1])) ? 1 : 0;
}
GMTVTK_API int gmtvtk_pce_save_png(const char *path) {
	return (path && pceSavePng(QString::fromUtf8(path))) ? 1 : 0;
}
GMTVTK_API int gmtvtk_pce_close(void) {
	return pceClose() ? 1 : 0;
}
#endif // GMTVTK_PCE

#ifdef GMTVTK_WCDVIEWER
// EXPERIMENTAL (IGMT_WITH_WCDVIEWER in CMakeLists.txt; Julia lists these in _LIB_OPTIONAL).
// The water column viewer (port of kmwcd_viewer.py, deps/src/wcdviewer/). Its data side is Julia's
// (src/wcdviewer.jl), wired the first time the viewer is opened -- never at start-up.
static WcdHost g_wcdCallbacks;
GMTVTK_API void gmtvtk_set_wcd_callbacks(void *open, void *ping, void *bottom, void *pick) {
	g_wcdCallbacks.open = reinterpret_cast<decltype(g_wcdCallbacks.open)>(open);
	g_wcdCallbacks.ping = reinterpret_cast<decltype(g_wcdCallbacks.ping)>(ping);
	g_wcdCallbacks.bottom = reinterpret_cast<decltype(g_wcdCallbacks.bottom)>(bottom);
	g_wcdCallbacks.pick = reinterpret_cast<decltype(g_wcdCallbacks.pick)>(pick);
}
static WcdHost wcdViewerHost() {
	WcdHost h = g_wcdCallbacks;
	h.base = mbeditViewerHost();
	h.base.busyText = [](const char *text) {      // the app's ONE busy notice, named for this tool
		if (!g_progress)
			showBusyDialog("Water column viewer");
		if (g_progress) {
			g_progress->setLabelText(QString::fromUtf8(text));
			QApplication::processEvents();
		}
	};
	return h;
}
static bool wcdWired() { return g_wcdCallbacks.open && g_wcdCallbacks.ping; }

// Open the viewer (or raise it), with `file` loaded when given. 1 = open.
GMTVTK_API int gmtvtk_wcd_open(const char *file) {
	ensureApp();
	if (!wcdWired())
		return 0;
	return wcdOpenWindow(nullptr, wcdViewerHost(), QString::fromUtf8(file ? file : "")) ? 1 : 0;
}
// [open, npings, current ping, npicks, nbottom] -> out[0:n-1]
GMTVTK_API int gmtvtk_wcd_state(int *out, int n) {
	return wcdState(out, n);
}
GMTVTK_API int gmtvtk_wcd_set_ping(int i) {
	return wcdSetPing(i) ? 1 : 0;
}
GMTVTK_API int gmtvtk_wcd_pick_at(double x, double depth) {
	return wcdPickAt(x, depth) ? 1 : 0;
}
GMTVTK_API int gmtvtk_wcd_save_png(const char *path) {
	return (path && wcdSavePng(QString::fromUtf8(path))) ? 1 : 0;
}
GMTVTK_API int gmtvtk_wcd_grab_window(const char *path) {
	return (path && wcdGrabWindow(QString::fromUtf8(path))) ? 1 : 0;
}
GMTVTK_API int gmtvtk_wcd_close(void) {
	return wcdClose() ? 1 : 0;
}
#endif // GMTVTK_WCDVIEWER

// A GMT plugin's state (src/gmtplugin.jl; `which` = GMTVTK_PLUGIN_MBSYSTEM / _GMTSAR): 0 = not installed
// ("Install as plugin"), 1 = installed and passed its self-test ("<name> plugin installed"), 2 = installed
// and a newer one is on the release ("Update the plugin"), 3 = not offered here but the GMT in use
// already has its modules ("<name> modules installed with GMT").
GMTVTK_API void gmtvtk_set_plugin_state(int which, int state) {
	if (which < 0 || which >= GMTVTK_PLUGIN_COUNT) return;
	g_pluginState[which] = (state >= 0 && state <= 3) ? state : 0;
}

// VectorCraft / PhotoCraft (src/craftapps.jl; `which` = GMTVTK_CRAFT_VECTORCRAFT / _PHOTOCRAFT): what the
// Plot with GMT.jl dialog's button offers, see g_craftState. Every open editor's button follows at once.
GMTVTK_API void gmtvtk_set_craft_state(int which, int state) {
	if (which < 0 || which >= GMTVTK_CRAFT_COUNT) return;
	g_craftState[which] = (state >= 0 && state <= 3) ? state : 0;
	craftRefreshEditors();
}

// Is that plugin offered here at all (Windows: only with GMT_jll's GMT)? 1 = yes.
GMTVTK_API void gmtvtk_set_plugin_offered(int which, int on) {
	if (which < 0 || which >= GMTVTK_PLUGIN_COUNT) return;
	g_pluginOffered[which] = on != 0;
}

// Geophysics > MB-System > Process swath data (72_mbprocess.cpp): the host's mbset / mbprocess
// runner, fn(scene, params, out, cap) with the "key=value" requests documented in src/mbprocess.jl.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_mbprocess_callback(JuliaMbProcessFn fn) {
	g_juliaMbProcess = fn;
}

// Open (or raise) that dialog, on `file` when one is given ("" = empty input). 1 = open.
GMTVTK_API int gmtvtk_mbprocess_open(const char *file) {
	ensureApp();
	return mbprocessOpen(nullptr, nullptr, QString::fromUtf8(file ? file : "")) ? 1 : 0;
}

// The same, opened from viewer window `handle` (as its menu entry does): it parks in that window.
GMTVTK_API int gmtvtk_mbprocess_open_h(void *handle, const char *file) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return 0;
	return mbprocessOpen(s->win, s, QString::fromUtf8(file ? file : "")) ? 1 : 0;
}

// Is the dialog parked in window `handle` (hidden, with its row in Scene Objects)? 1 = yes, 0 = no,
// -1 = no dialog (tests).
GMTVTK_API int gmtvtk_mbprocess_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!g_mbProcess || !g_mbProcess->dlg) return -1;
	const bool hidden = !g_mbProcess->dlg->isVisible();
	bool row = false;
	if (sceneAlive(s))
		for (auto &pt : s->parkedTools)
			if (pt.win == g_mbProcess->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}

// Set the open dialog's widget for mbset key `key` to `value`, as the user would (tests). 1 = done.
GMTVTK_API int gmtvtk_mbprocess_set_par(const char *key, const char *value) {
	MbProcessDialog *m = g_mbProcess;
	if (!m || !key) return 0;
	const QString k = QString::fromUtf8(key);
	for (QWidget *w : m->parWidgets) {
		if (MbProcessDialog::parKey(w) != k) continue;
		m->filling = true;
		MbProcessDialog::parShow(w, QString::fromUtf8(value ? value : ""));
		m->filling = false;
		m->changed.insert(k);
		return 1;
	}
	return 0;
}

// Drive the open dialog (tests): 0 = copy the log into `out`, 1 = press Process, 2 = press Save .par,
// 3 / 4 = check / uncheck "Apply the bathymetry edits", 5 = destroy, 6 = close (= park). Returns the number of files listed
// (action 0: the log's byte length), or -1 with no dialog open.
GMTVTK_API int gmtvtk_mbprocess_test(int action, char *out, int cap) {
	MbProcessDialog *m = g_mbProcess;
	if (!m) return -1;
	switch (action) {
	case 0: {
		const QByteArray t = m->log->toPlainText().toUtf8();
		if (out && cap > 0) {
			const int n = std::min((int)t.size(), cap - 1);
			memcpy(out, t.constData(), (size_t)n);
			out[n] = '\0';
		}
		return (int)t.size();
	}
	case 1: m->process->click(); break;
	case 2: m->savePar->click(); break;
	case 3: m->edits->setChecked(true); break;
	case 4: m->edits->setChecked(false); break;
	case 5:                                  // destroy it (the parked row's Delete)
		m->reallyClose = true;
		m->dlg->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		return 0;
	case 6:                                  // the window's X: parks when it has a window to park in
		m->dlg->close();
		QApplication::processEvents();
		return 0;
	default: break;
	}
	return (int)m->list.size();
}

// Geophysics > Seismology > Seismic stations & waveforms (72_seisstations.cpp): the host's FDSN client,
// fn(scene, params, out, cap) with the "key=value" requests documented in src/seisstations.jl.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_seisstations_callback(JuliaSeisStationsFn fn) {
	g_juliaSeisStations = fn;
}

// Open (or raise) that dialog from viewer window `handle` (as its menu entry does): it parks in that
// window and its region starts as that window's view. 1 = open.
GMTVTK_API int gmtvtk_seisstations_open_h(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return 0;
	return seisStationsOpen(s->win, s) ? 1 : 0;
}

// Is the dialog parked in window `handle` (hidden, with its row in Scene Objects)? 1 = yes, 0 = no,
// -1 = no dialog (tests).
GMTVTK_API int gmtvtk_seisstations_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!g_seisStations || !g_seisStations->dlg) return -1;
	const bool hidden = !g_seisStations->dlg->isVisible();
	bool row = false;
	if (sceneAlive(s))
		for (auto &pt : s->parkedTools)
			if (pt.win == g_seisStations->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}

// Drive the open dialog (tests): 1 = press Find stations, 2 = select every listed channel and press
// Fetch waveforms, 5 = destroy, 6 = close (= park). Returns the number of channels listed, or -1 with no
// dialog open.
GMTVTK_API int gmtvtk_seisstations_test(int action) {
	SeisStationsDialog *m = g_seisStations;
	if (!m) return -1;
	switch (action) {
	case 1: m->search->click(); break;
	case 2:
		m->table->selectAll();
		m->fetch->click();
		break;
	case 5:                                  // destroy it (the parked row's Delete)
		m->reallyClose = true;
		m->dlg->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		return 0;
	case 6:                                  // the window's X: parks when it has a window to park in
		m->dlg->close();
		QApplication::processEvents();
		return 0;
	default: break;
	}
	return m->table->rowCount();
}

// Tests of the manual buttons: on = 1 makes openManualPage (30_app.cpp) RECORD the URL it would open
// instead of starting a browser, on = 0 opens again, on = -1 leaves the mode as it is. The last URL
// recorded is copied into `out`; returns its length.
GMTVTK_API int gmtvtk_manual_url_test(int on, char *out, int cap) {
	if (on >= 0) g_manualUrlRecord = on != 0;
	if (on == 1) g_manualUrlLast.clear();
	const QByteArray t = g_manualUrlLast.toUtf8();
	if (out && cap > 0) {
		const int n = std::min((int)t.size(), cap - 1);
		memcpy(out, t.constData(), (size_t)n);
		out[n] = '\0';
	}
	return (int)t.size();
}

// Set the path to the world logo image painted in the basemap picker (data/etopo4_logo.jpg).
GMTVTK_API void gmtvtk_set_basemap_logo(const char *path) {
	g_basemapLogo = QString::fromUtf8(path ? path : "");
}

// Set the path to the Base Map toolbar button icon (data/basemap_icon.png). Must be set before a
// window is built (the toolbar reads g_basemapIcon at construction); empty -> hand-painted fallback.
GMTVTK_API void gmtvtk_set_basemap_icon(const char *path) {
	g_basemapIcon = QString::fromUtf8(path ? path : "");
}

// Register the Tiles-Tool callback. `fn` (Julia @cfunction, signature JuliaTilesFn) is called with a
// "op;..." request from the picker; op "go" hands "go;W/E/S/N;zoom;provider;cache;merc" and Julia builds
// the mosaic (GMT.mosaic, two zoom levels coarser) into a new viewer. nullptr to detach.
GMTVTK_API void gmtvtk_set_tiles_callback(JuliaTilesFn fn) {
	g_juliaTiles = fn;
}

// Set the equirectangular world image (data/etopo4.jpg, [-180 180]/[-90 90]) the Tiles-Tool picker
// crops/zooms as its base. Pushed from Julia (gmtvtk_set_tiles_world) at __init__.
GMTVTK_API void gmtvtk_set_tiles_world(const char *path) {
	g_tilesWorld = QString::fromUtf8(path ? path : "");
}

// Phase 2: push a coarser-mosaic background (a PNG written by Julia) into the open picker `dlg` (a
// TilesBgHost* — the Tiles Tool AND the "pick on map" region picker both are one), covering
// [W..E]/[S..N]; painted over the etopo base, under the refined mesh. Called SYNCHRONOUSLY from
// Julia's op "bg" (so `dlg` is the live picker that issued the request). A bad path / null pixmap is
// ignored inside setBg.
GMTVTK_API void gmtvtk_tiles_set_bg(void *dlg, const char *pngpath, double W, double E, double S, double N) {
	if (!TilesBgHost::alive(dlg)) return;     // the picker that asked may be closed by now
	reinterpret_cast<TilesBgHost*>(dlg)->setBgFromJulia(QString::fromUtf8(pngpath ? pngpath : ""), W, E, S, N);
}

// Append one line to the open Tiles-Tool picker's collapsible "Downloads info" console. Called from
// Julia (GMT.mosaic's per-tile fetch messages via TILE_LOGGER, plus the download/ready bracket), so the
// user sees tile activity in the picker itself rather than the iGMT viewer's Errors tab. `dlg` = the
// live TilesBgHost *that issued the request (a picker with no console of its own just drops it).
GMTVTK_API void gmtvtk_tiles_log(void *dlg, const char *msg) {
	// The BACKGROUND prefill logs through here for minutes; if its window was closed in the meantime
	// this pointer is dead memory, so the host must be looked up, never merely null-checked.
	if (!msg || !TilesBgHost::alive(dlg)) return;
	reinterpret_cast<TilesBgHost*>(dlg)->logDownload(QString::fromUtf8(msg));
}

// Answer to op "footprints": how the data under the picked region is tiled. `rects` is 4*n doubles
// (W,E,S,N per tile) and `names` the matching newline-joined tile names (may be empty). They are
// drawn UNDER the picked rectangle. `dlg` is the TilesBgHost* that asked. n = 0 clears them, which is
// the honest answer when a region covers no data at all.
GMTVTK_API void gmtvtk_tiles_set_footprints(void *dlg, const double *rects, const char *names, int n) {
	if (!TilesBgHost::alive(dlg)) return;     // the picker that asked may be closed by now
	auto *host = reinterpret_cast<TilesBgHost*>(dlg);
	if (!host->map) return;
	const QStringList nm = QString::fromUtf8(names ? names : "").split('\n');
	std::vector<TilesArea::Footprint> out;
	if (rects && n > 0) {
		out.reserve(n);
		for (int k = 0; k < n; ++k)
			out.push_back({ rects[4 * k], rects[4 * k + 1], rects[4 * k + 2], rects[4 * k + 3],
			                k < nm.size() ? nm[k] : QString() });
	}
	host->map->setFootprints(std::move(out));
}

// Register the Ocean Color Data Browser callback. `fn` (Julia @cfunction, signature JuliaOceanColorFn)
// gets the dialog's "key=value" request block (see 30_app.cpp) and answers by calling the two
// push-back exports below on the same `dlg`. nullptr to detach.
GMTVTK_API void gmtvtk_set_oceancolor_callback(JuliaOceanColorFn fn) {
	g_juliaOceanColor = fn;
}

// Fill one of the Ocean Color browser's two preview tiles. `i` is 0 (the older image) or 1 (the
// newer one); `png` is a local file the host has already downloaded ("" leaves the slot blank);
// `caption` is the date line under the tile; `url` the browse-image address the Extract button will
// hand back; `ymd` that composite's START day (yyyymmdd), which is what < and > step from.
// Called SYNCHRONOUSLY from Julia while its request is on the stack, so `dlg` is the live dialog.
GMTVTK_API void gmtvtk_oc_set_tile(void *dlg, int i, const char *png, const char *caption,
                                   const char *url, const char *ymd) {
	if (!dlg) return;
	reinterpret_cast<OceanColorDialog *>(dlg)->setTile(i, QString::fromUtf8(png ? png : ""),
	                                                   QString::fromUtf8(caption ? caption : ""),
	                                                   QString::fromUtf8(url ? url : ""),
	                                                   QString::fromUtf8(ymd ? ymd : ""));
}

// Pin the "Download grid" button under the Ocean Color browse image named `name` in `handle`. The
// browse image is the L4 product; `url` is the L3 netCDF of the same name, which the button asks
// Julia to fetch (req=grid). Called right after Julia places the image. One button per window — a
// second image re-points it rather than stacking buttons.
GMTVTK_API void gmtvtk_oc_attach_grid_button_h(void *handle, const char *name, const char *url,
                                               const char *tip) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return;
	ocAttachGridButton(s, QString::fromUtf8(name ? name : ""), QString::fromUtf8(url ? url : ""),
	                   QString::fromUtf8(tip ? tip : ""));
}

// Open the downloaded L3 file `path` in `handle` on the NEXT event-loop turn, not now.
//
// Why deferred: the Extract / Download-grid button calls Julia synchronously from its clicked()
// handler, so while the download runs the Qt loop is already inside an event. Opening the file from
// in there puts the open path's OWN async progress dialog up inside that blocked turn, where it
// spins but never gets the clean turn it needs to come down again — the "endless Working window".
// Handing the path to a singleShot instead lets the click handler finish first, so the open then
// runs from an idle loop.
//
// It goes back through the Ocean Color callback (`req=place`) rather than the generic file-drop one
// because an OB.DAAC L3m file is NOT an anonymous netCDF: which variable to load and which palette
// to colour it with are both known from the product, so the picker dialog must never appear.
// `region` is "w/e/s/n" to read ONLY that box out of the file (the draw-a-rectangle path), or "" for
// the whole grid.
GMTVTK_API void gmtvtk_oc_queue_place(void *handle, const char *path, const char *region) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !path || !*path) return;
	const QString p = QString::fromUtf8(path);
	const QString rg = QString::fromUtf8(region ? region : "");
	QTimer::singleShot(0, s->win, [s, p, rg]() {
		if (!sceneAlive(s) || !g_juliaOceanColor) return;
		// Hand the browser back to itself when this window has one open, so the open reports on its
		// status line and refreshes its cache line. The pinned Download-grid button has no dialog and
		// passes nullptr, which every push-back export already tolerates.
		auto it = g_oceanColorDlgs.find(s);
		void *dlg = (it != g_oceanColorDlgs.end()) ? static_cast<void *>(it->second) : nullptr;
		const QByteArray q = QString("req=place\nfile=%1\nregion=%2\n").arg(p).arg(rg).toUtf8();
		g_juliaOceanColor(s, dlg, q.constData());		// Julia puts up (and takes down) its own dialog
	});
}

// --- grid-download progress -------------------------------------------------------------------
// An L3 file is tens of MB: the user gets the real numbers, not a spinner. Julia calls _begin once,
// _set on every libcurl progress tick, _end when the transfer stops (success, failure or cancel).
// _set returns 1 when the user hit Cancel, which Julia turns into an aborted download.
GMTVTK_API void gmtvtk_oc_progress_begin(void *handle, const char *what) {
	Scene *s = static_cast<Scene *>(handle);
	ocProgressBegin(sceneAlive(s) ? s->win : nullptr, QString::fromUtf8(what ? what : ""));
}
GMTVTK_API int gmtvtk_oc_progress_set(const char *what, double done, double total) {
	return ocProgressSet(QString::fromUtf8(what ? what : ""), done, total);
}
GMTVTK_API void gmtvtk_oc_progress_end() {
	ocProgressEnd();
}

// The Ocean Color browser's status line (bottom left). Same synchronous contract as the tile setter.
GMTVTK_API void gmtvtk_oc_status(void *dlg, const char *msg) {
	if (!dlg) return;
	reinterpret_cast<OceanColorDialog *>(dlg)->setStatus(QString::fromUtf8(msg ? msg : ""));
}

// THE APP'S ONE BUSY NOTICE, reachable from the host (SACRED_LAW.md, no-dead-time law: any
// operation that keeps the UI thread for more than an eyeblink SHOWS THE USER THAT IT IS WORKING).
// `showBusyDialog`/`closeBusyDialog` (30_app.cpp) are what File > Open, the drop path and every
// compute tool raise; these two are the same pair and nothing else, so a Julia-side tool cannot end
// up with a second, differently-behaved notice. The title says what the user is waiting FOR, never
// a generic "Please wait".
GMTVTK_API void gmtvtk_busy_show(const char *title) { showBusyDialog(title ? title : ""); }
GMTVTK_API void gmtvtk_busy_close() { closeBusyDialog(); }

// Ask for the NASA Earthdata username/password (a modal dialog on `handle`'s window) and copy them
// into the caller's buffers. Returns 1 when both were given, 0 on Cancel or an empty field — which
// the host must treat as "do not download", never as a reason to try anonymously. The busy overlay
// comes down first: it paints over modal dialogs, and a question the user cannot see is a hang.
GMTVTK_API int gmtvtk_oc_ask_login(void *handle, const char *msg, char *user, int ucap,
                                   char *pass, int pcap) {
	Scene *s = static_cast<Scene *>(handle);
	closeBusyDialog();
	return ocAskLogin(sceneAlive(s) ? s : nullptr, msg, user, ucap, pass, pcap);
}

// A plain information box on `handle`'s window — how the host tells the user what it just did with
// their login (which file it went into, and what that file is).
GMTVTK_API void gmtvtk_oc_message(void *handle, const char *title, const char *text) {
	Scene *s = static_cast<Scene *>(handle);
	closeBusyDialog();
	QMessageBox::information(sceneAlive(s) && s->win ? static_cast<QWidget *>(s->win) : nullptr,
	                         QString::fromUtf8(title ? title : ""), QString::fromUtf8(text ? text : ""));
}

// Which Product rows the browser's current instrument really has: bit i of `mask` set = row i+1 is
// available, `cur` (1-based) is the row now in force. The dialog greys the rest out — the catalogue
// lives on the host side, so this is pushed, exactly like the tiles and the status line.
GMTVTK_API void gmtvtk_oc_set_products(void *dlg, int mask, int cur) {
	if (!dlg) return;
	reinterpret_cast<OceanColorDialog *>(dlg)->setProducts(mask, cur);
}

// The browser's cache line: the full directory the downloads live in and how much is in it. The host
// owns that path (it is under GMTuserdir), so it is pushed, never derived here. Same contract again.
GMTVTK_API void gmtvtk_oc_cache_info(void *dlg, const char *msg) {
	if (!dlg) return;
	reinterpret_cast<OceanColorDialog *>(dlg)->setCacheInfo(QString::fromUtf8(msg ? msg : ""));
}

// Register the LIDAR2011-PT callback (Mirone cartas_militares.m 'nikles' mode). `fn` (Julia
// @cfunction, signature JuliaLidarFn) gets "op;..." from the picker: "init" (asks for the tile table,
// pushed back via gmtvtk_lidar_set_tiles) and "go;rMin/rMax/cMin/cMax;res;dir" (build the mosaic).
// nullptr to detach.
GMTVTK_API void gmtvtk_set_lidar_callback(JuliaLidarFn fn) {
	g_juliaLidar = fn;
}

// Set the path to the LIDAR2011 picker's background image (data/PTimg_lidar.jpg, mainland Portugal in
// the survey's metric frame over the extent lidarPT() hard-codes). Pushed from Julia at __init__.
GMTVTK_API void gmtvtk_set_lidar_image(const char *path) {
	g_lidarImg = QString::fromUtf8(path ? path : "");
}

// Push the survey's tile table into the open LIDAR2011 picker `dlg` (a LidarPicker*). `rects` is 4*n
// doubles — x0,x1,y0,y1 per row, row 0 being the survey's global bounding box — and `names` the
// matching newline-joined tile names, i.e. exactly the rows Julia read from data/lidarPT.dat with
// gmtread. Called SYNCHRONOUSLY from Julia's op "init", so `dlg` is the live picker.
GMTVTK_API void gmtvtk_lidar_set_tiles(void *dlg, const double *rects, const char *names, int n) {
	if (!dlg || !rects || n < 1) return;
	QStringList nm = QString::fromUtf8(names ? names : "").split('\n');
	LidarPicker *p = reinterpret_cast<LidarPicker*>(dlg);
	p->map->setTiles(rects, nm, n);
	p->map->update();
}

// Where the background image (the SAME data/PTimg_lidar.jpg) sits in THIS picker's coordinates. The
// LIDAR2011 frame is the extent lidarPT() hard-codes and needs no call; the Cartas Militares grid is
// in another CRS (Datum Lisboa "coordenadas militares"), so Julia converts those four corners into it
// and pushes them here before the tiles. Call it BEFORE gmtvtk_lidar_set_tiles: that one re-frames
// the view, and the margins it leaves are meant to show the image.
GMTVTK_API void gmtvtk_lidar_set_bg(void *dlg, double x0, double x1, double y0, double y1) {
	if (!dlg || !(x1 > x0) || !(y1 > y0)) return;
	LidarPicker *p = reinterpret_cast<LidarPicker*>(dlg);
	p->map->BGX0 = x0; p->map->BGX1 = x1; p->map->BGY0 = y0; p->map->BGY1 = y1;
	p->map->update();
}

// One-line progress text in the open LIDAR2011 picker (replaces Mirone's aguentabar while the tiles
// are being read). Empty string hides it. `dlg` = the live LidarPicker* that issued the request.
GMTVTK_API void gmtvtk_lidar_status(void *dlg, const char *msg) {
	if (!dlg) return;
	LidarPicker *p = reinterpret_cast<LidarPicker*>(dlg);
	p->setStatus(QString::fromUtf8(msg ? msg : ""));
	QApplication::processEvents();          // we are called from inside the blocking build -> paint now
}

// Register the Background-region callback. `fn` (Julia @cfunction, signature JuliaBgRegionFn) is
// called with "W/E/S/N/geographic" from the File > Background region dialog; Julia opens a fresh
// blank white 2-D map framed to those limits. nullptr to detach.
GMTVTK_API void gmtvtk_set_bgregion_callback(JuliaBgRegionFn fn) {
	g_juliaBgRegion = fn;
}

// Register the New-Window callback. `fn` (Julia @cfunction, signature JuliaNewWindowFn) is called
// (with the clicked window's Scene*) from File > New Window; Julia opens a fresh empty launcher and
// registers it. nullptr to detach.
GMTVTK_API void gmtvtk_set_newwindow_callback(JuliaNewWindowFn fn) {
	g_juliaNewWindow = fn;
}

// Register the Geography-menu callback. `fn` (Julia @cfunction, signature JuliaGeoFn) is called
// with "<kind>/<res>/W/E/S/N" (the visible region at the current zoom) when a Plot-coastline leaf
// is chosen; Julia runs GMT.coast and adds the lines via gmtvtk_add_overlay_h. nullptr to detach.
GMTVTK_API void gmtvtk_set_geography_callback(JuliaGeoFn fn) {
	g_juliaGeo = fn;
}

// Register the window-region -> lon/lat converter (JuliaLonLatBoxFn, 30_app.cpp) that sceneToLonLat
// asks before any geographic request leaves a projected window. nullptr to detach.
GMTVTK_API void gmtvtk_set_lonlat_box_callback(JuliaLonLatBoxFn fn) {
	g_juliaLonLatBox = fn;
}

// Put the overlay named `name` (the newest of that name) on TOP of the window's vector pile -- the SAME
// restackVector the handle's "Bring to front" menu runs. 1 = moved, 0 = no such overlay.
GMTVTK_API int gmtvtk_overlay_to_front_h(void *scene, const char *name) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !name || !name[0]) return 0;
	for (auto it = s->overlays.rbegin(); it != s->overlays.rend(); ++it) {
		if (it->name != name) continue;
		restackVector(s, &it->stack, 0);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	return 0;
}

// Register the host's point transform (crs.jl _on_srs_xy) sceneRecrossVectors moves vector elements with.
GMTVTK_API void gmtvtk_set_srs_xy_callback(JuliaSrsXYFn fn) {
	g_juliaSrsXY = fn;
}

// Register the 3-D Bodies toolbar callback. `fn` (Julia @cfunction, signature JuliaSolidFn) is
// called with a GMT solid name ("cube"/"sphere"/"torus"/…) when the user clicks a body in the
// flyout; Julia builds the named GMTfv via SOLIDS and opens it with view_fv. nullptr to detach.
GMTVTK_API void gmtvtk_set_solid_callback(JuliaSolidFn fn) {
	g_juliaSolid = fn;
}

// Register the grdsample callback (GMT menu). `fn` (Julia @cfunction, signature JuliaGrdsampleFn)
// is called with (scene, "input;output;I;R;n;r;T;S") when the user runs the grdsample dialog: scene
// is the receiving window (for "selected" input + adding the result as a layer), S the source
// element's Scene Objects label. nullptr to detach.
GMTVTK_API void gmtvtk_set_grdsample_callback(JuliaGrdsampleFn fn) {
	g_juliaGrdsample = fn;
}

// Register the NSWING tsunami callback (Geophysics menu). `fn` (Julia @cfunction, JuliaNswingFn) is
// called with (scene, "key=value\n…") when the user hits RUN in the NSWING dialog: scene is the
// receiving window, the block carries every field (grids, output mode/name, -M/-Z/-X/-N/-t/…).
// nullptr to detach.
GMTVTK_API void gmtvtk_set_nswing_callback(JuliaNswingFn fn) {
	g_juliaNswing = fn;
}

// Register the Save/Load Session callbacks (File menu). Save: fn(scene, path) writes THIS window's
// state to `path` (.igmtz); Load: fn(path) rebuilds a window from `path`. session.jl
// _on_save_session / _on_load_session. nullptr to detach.
GMTVTK_API void gmtvtk_set_save_session_callback(JuliaSaveSessionFn fn) {
	g_juliaSaveSession = fn;
}
GMTVTK_API void gmtvtk_set_load_session_callback(JuliaLoadSessionFn fn) {
	g_juliaLoadSession = fn;
}
// File > Save Session (portable): fn(scene, path) as Save, plus every file the window's layers read
// put inside the zip (session.jl _on_save_session, portable=true). nullptr to detach.
GMTVTK_API void gmtvtk_set_save_portable_session_callback(JuliaSaveSessionFn fn) {
	g_juliaSavePortableSession = fn;
}

// Load a .igmtz session into `scene` -- the SAME path (loadSessionIntoWindow, 70_window.cpp) the
// File > Load Session menu action uses. Called from drop.jl's _on_drop for a dropped/opened .igmtz
// (window drop, File > Open, Recent Files, desktop-icon drop) so there is ONE session-load path,
// not a second Julia-side re-derivation of the menu's priming warm-up (SACRED_LAW.md).
GMTVTK_API void gmtvtk_load_session_h(void *scene, const char *path) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !s->win) return;
	loadSessionIntoWindow(s, s->win, QString::fromUtf8(path));
}

// Grab the ENTIRE main window (titlebar-to-statusbar, incl. the Scene Objects dock) -- unlike
// gmtvtk_save_png (VTK render surface only), this is the only way to visually diagnose a Scene
// Objects panel paint bug (stale/overlapping tree rows etc).
GMTVTK_API int gmtvtk_window_screenshot(void *scene, const char *path) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !s->win) return 0;
	QPixmap pm = s->win->grab();
	return pm.save(QString::fromUtf8(path), "PNG") ? 1 : 0;
}

// Register the Color Palettes dialog's one callback (Image > Color Palettes). fn(scene, req, rgb,
// nrows, txt, txtCap) sources palette rows, reads/writes .cpt files and draws the CIE76 curve --
// see JuliaPaletteFn (30_app.cpp) for the request grammar. nullptr to detach.
GMTVTK_API void gmtvtk_set_palette_callback(JuliaPaletteFn fn) {
	g_juliaPalette = fn;
}

// Register the Load Bands dialog's callback (Image > Load Bands). fn(scene, req, txt, txtCap)
// probes the window's multiband file and loads bands out of it -- see JuliaBandsFn (30_app.cpp)
// for the request grammar. nullptr to detach.
GMTVTK_API void gmtvtk_set_bands_callback(JuliaBandsFn fn) {
	g_juliaBands = fn;
}

// Register the IGRF Calculator's single-point callback (Geophysics > Magnetics > IGRF). fn(state)
// with state = "lon/lat/elev_m/date_dec" returns "F/H/X/Y/Z/D/I" (or "" on failure). Same
// Julia-owned-buffer convention as gmtvtk_set_dimfun_callback. nullptr to detach.
GMTVTK_API void gmtvtk_set_igrf_point_callback(JuliaIgrfPointFn fn) {
	g_juliaIgrfPoint = fn;
}

// Register the IGRF Calculator's grid Compute callback. fn(scene, params) with params =
// "W/E/S/N/xinc/yinc/elev_m/date_dec/fieldcode" (fieldcode one of T|H|X|Y|Z|D|I) opens a new
// viewer window with the computed field grid. nullptr to detach.
GMTVTK_API void gmtvtk_set_igrf_grid_callback(JuliaIgrfGridFn fn) {
	g_juliaIgrfGrid = fn;
}

// Register the IGRF Calculator's Input Mag File "Compute" callback. fn(scene, params) with
// params = "infile;outfile;nHeaders;elev_m;date_dec" reads infile's lon/lat columns, computes
// Total Field for each row and writes the result to outfile. nullptr to detach.
GMTVTK_API void gmtvtk_set_igrf_file_callback(JuliaIgrfFileFn fn) {
	g_juliaIgrfFile = fn;
}

// Register the Reduction to the Pole / Total field to Components Compute callback (Geophysics >
// Magnetics). fn(scene, params) with params = "fieldFile;fieldDip;fieldDec;magDip;magDec;
// component;newRows;newCols;mirror" runs rtp3d() and adds the result grid to `scene`. nullptr to detach.
GMTVTK_API void gmtvtk_set_rtp3d_callback(JuliaRtp3DFn fn) {
	g_juliaRtp3D = fn;
}

// Register the Tsunami travel-times callback (Geophysics > Tsunamis > "Tsunami travel times…").
// fn(scene, params) with the newline-separated "key=value" block documented at JuliaTttFn
// (30_app.cpp) runs GMT.jl's ttt / wave_travel_time / tttimes. nullptr to detach.
GMTVTK_API void gmtvtk_set_ttt_callback(JuliaTttFn fn) {
	g_juliaTtt = fn;
}

// Register the Copernicus/ECMWF download callback (Satellite > Copernicus). fn(scene, params, out,
// cap) with the newline-separated "key=value" block documented at JuliaEcmwfFn (30_app.cpp) runs
// GMT.jl's `ecmwf` and answers in `out`. nullptr to detach.
GMTVTK_API void gmtvtk_set_ecmwf_callback(JuliaEcmwfFn fn) {
	g_juliaEcmwf = fn;
}

// Register the Copernicus/ECV callback (Satellite > Copernicus). fn(scene, params, out, cap) with
// the newline-separated "key=value" block documented at JuliaEcvFn (30_app.cpp) builds the
// `ecv-for-climate-change` request and answers in `out`. nullptr to detach.
GMTVTK_API void gmtvtk_set_ecv_callback(JuliaEcvFn fn) {
	g_juliaEcv = fn;
}

// Register the Sentinel Hub imagery callback (Satellite > Copernicus). fn(scene, params, out, cap)
// with the newline-separated "key=value" block documented at JuliaSentinelHubFn (30_app.cpp) logs
// in, lists the configurations and layers, and brings an image back. nullptr to detach.
GMTVTK_API void gmtvtk_set_sentinelhub_callback(JuliaSentinelHubFn fn) {
	g_juliaSentinelHub = fn;
}

// Register the satellite ground-track callback (the Satellite menu). fn(scene, params, out, cap)
// with the newline-separated "key=value" block documented at JuliaSatelliteFn (30_app.cpp) reads a
// TLE source, lists what is in it, and plots the selected objects' ground tracks into `scene`.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_satellite_callback(JuliaSatelliteFn fn) {
	g_juliaSatellite = fn;
}

// Register the Satellite > Remote sensing callback (every RemoteSDialog). fn(scene, params, out, cap)
// with the request/directive blocks documented at JuliaRemoteSFn (30_app.cpp). nullptr to detach.
GMTVTK_API void gmtvtk_set_remotes_callback(JuliaRemoteSFn fn) {
	g_juliaRemoteS = fn;
}

// Open a Remote sensing tool with `file` in its File box (today: "modisl2", MODIS L2 swath to grid),
// on the NEXT event-loop turn — the file-drop callback that asks is itself running inside a Qt event
// and must return before the dialog calls back into Julia (same deferral as gmtvtk_aqua_queue_open).
GMTVTK_API void gmtvtk_remotes_queue_open(void *scene, const char *tool, const char *file) {
	Scene *s = static_cast<Scene *>(scene);
	if (!sceneAlive(s) || !tool || !file || std::string(tool) != "modisl2") return;
	const QString f = QString::fromUtf8(file);
	QTimer::singleShot(0, s->win, [s, f]() { if (sceneAlive(s)) rsOpenL2With(s, f); });
}

// Register the FFT tool callback (Mag/Grav > FFT tool, Image > FFT Spectrum, Grid Tools > Spectrum).
// fn(scene, params) with params = "op;grid1;grid2;newRows;newCols;coords;detrend;value" runs the
// spectrum/correlation/field-transform asked for and adds its result to `scene`. nullptr to detach.
GMTVTK_API void gmtvtk_set_fftstuff_callback(JuliaFFTStuffFn fn) {
	g_juliaFFTStuff = fn;
}

// Register the gravmag3d Compute callback (Geophysics > Magnetics). fn(scene, params) with
// params a newline-separated "key=value" block (see JuliaGravMag3DFn in 30_app.cpp) runs GMT.jl's
// gravmag3d() and adds the anomaly grid to `scene`. nullptr to detach.
GMTVTK_API void gmtvtk_set_gravmag3d_callback(JuliaGravMag3DFn fn) {
	g_juliaGravMag3D = fn;
}

// Register the grdgravmag3d Compute callback (Geophysics > Magnetics). fn(scene, params) with params
// a newline-separated "key=value" block (see JuliaGrdGravMag3DFn in 30_app.cpp) runs GMT.jl's
// grdgravmag3d() and adds the anomaly grid to `scene`. nullptr to detach.
GMTVTK_API void gmtvtk_set_grdgravmag3d_callback(JuliaGrdGravMag3DFn fn) {
	g_juliaGrdGravMag3D = fn;
}

// Register the grdredpol Compute callback (Geophysics > Magnetics). fn(scene, params) with params a
// newline-separated "key=value" block (see JuliaGrdRedPolFn in 30_app.cpp) runs the grdredpol
// supplement and adds the continuous-RTP grid to `scene`. nullptr to detach.
GMTVTK_API void gmtvtk_set_grdredpol_callback(JuliaGrdRedPolFn fn) {
	g_juliaGrdRedPol = fn;
}

// Register the "Open full manual page" callback (the green ? disk on every module dialog).
// fn(name) opens that GMT module's page of the GMTjl_doc manual. nullptr to detach.
GMTVTK_API void gmtvtk_set_manual_callback(JuliaOpenManualFn fn) {
	g_juliaOpenManual = fn;
}

// Register the grdgradient OK callback (GMT menu). fn(scene, params) with params a newline-separated
// "key=value" block (see JuliaGrdGradientFn in 30_app.cpp) runs GMT.jl's grdgradient() on the
// window's grid and adds the result. nullptr to detach.
GMTVTK_API void gmtvtk_set_grdgradient_callback(JuliaGrdGradientFn fn) {
	g_juliaGrdGradient = fn;
}

// Register the Illumination / Hillshade OK callback (View menu, port of Mirone shading_params.m).
// fn(scene, params) with params a newline-separated "key=value" block (see JuliaHillshadeFn in
// 30_app.cpp) computes the reflectance and pushes it back with gmtvtk_set_shade_intensity_h.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_hillshade_callback(JuliaHillshadeFn fn) {
	g_juliaHillshade = fn;
}

// Register the JIT warm-up callback (see JuliaWarmupFn / warmupTool in 30_app.cpp). fn(tool) is
// called when a tool's dialog OPENS, so Julia can start compiling that tool's code while the user
// is still filling the dialog in. It must return at once (spawn, don't compute). nullptr to detach.
GMTVTK_API void gmtvtk_set_warmup_callback(JuliaWarmupFn fn) {
	g_juliaWarmup = fn;
}

// Load (or clear) the EXTERNAL illumination: a per-node reflectance grid computed by GMT
// grdgradient in Julia (src/hillshade.jl, the Hillshade tool). `inten` is column-major
// inten[ix*ny + iy] — the same layout the surface z uses — over the true-coord box [x0,x1]x[y0,y1];
// `model` is the Mirone illum_model that produced it, kept only so the dialog can report what is
// loaded. nx < 2 || ny < 2 || inten == nullptr CLEARS it and hands the look back to the Shading dock.
//
// Loading one turns the hillshade master ON (the surface must render UNLIT for baked colours to show)
// and selects the grdimage style, which is the honest label: the modulator this reflectance ends in
// IS gmt_illuminate, exactly as in Mirone's mex_illuminate. Nothing else about the shade engine
// changes — applyReliefShade simply takes the intensity from the grid instead of from the normal.
// `side` names WHICH surface the reflectance describes, because an Aquamoto tsunami layer has two:
// 0 = the window's only surface, and in Aquamoto the WATER (the live stage); 1 = the Aquamoto LAND
// (the static bathymetry). Water and land are separate images standing on separate surfaces, so one
// reflectance cannot describe both -- the tool computes each side's from that side's OWN grid and
// pushes it with the matching `side`, and bakeAquaShade reads the one that belongs to each pixel.
// A CLEAR (inten == nullptr / nx < 2 / ny < 2) always drops BOTH sides, whatever `side` says: the
// tool's models are alternatives, never a pipeline, and "Remove illumination" means the whole layer.
GMTVTK_API void gmtvtk_set_shade_intensity_h(void *handle, const float *inten, int nx, int ny,
                                             double x0, double x1, double y0, double y1, int model,
                                             int side) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	if (!inten || nx < 2 || ny < 2) {
		if (side == 2) {                 // the active layer's own light only (see the push below)
			const ActiveGrid ag = resolveActiveGrid(s);
			if (ag.valid && ag.tag >= 0)
				for (auto &ex : s->extras) if (ex.tag == ag.tag) {
					ex.shadeIn = ExternShade();
					if (model < 0) {         // "Remove illumination" on THIS layer: its light, off
						sceneSetReliefLook(s, RL_None, /*keepExternShade=*/true);
						activeLook(s).noShade = true;
					}
					applyShading(s);
					return;
				}
		}
		s->shadeIn     = ExternShade();
		s->shadeInLand = ExternShade();
		if (model < 0 && side != 2)      // a WINDOW-wide "Remove": every layer's light, extras' too
			for (auto &ex : s->extras) ex.shadeIn = ExternShade();
		// model < 0 is the tool's "Remove illumination" (Mirone's ImageResetOrigImg_CB): EVERY light
		// goes off, not just this tool's reflectance, so the grid falls back to plain CPT colour. Just
		// dropping the reflectance would hand it to the Shading dock's own look — still an
		// illumination, and to the eye "the button did nothing". model == 0 is the plain internal
		// clear (a model that replaced the shade with its own picture) and leaves the dock alone.
		if (model < 0) {
			s->useShadows = false;
			// THROUGH THE ONE SETTER. "Remove illumination" is an ACT that chooses a method (none), so
			// it goes where every other method choice goes instead of writing the look flags here —
			// otherwise this function has an exception to the rule that a data push never sets the look.
			sceneSetReliefLook(s, RL_None, /*keepExternShade=*/true);
			s->look.noShade    = true;       // 3-D surface   -> unlit, plain CPT (applySurfStyle)
			// Removal undoes exactly what the push did (and only that): loading a model switched each
			// Aquamoto side's OWN snapshot to "hillshade", so the ✕ switches both back. Without this the
			// tsunami stayed lit by a light the user never asked the dock for. `model == 0` (a model
			// that paints its own picture) is the quiet clear and leaves the dock's look alone.
			s->aquaWaterShade.useHillshade = s->aquaLandShade.useHillshade = false;
			s->aquaWaterShade.litBake      = s->aquaLandShade.litBake      = false;
		}
		applyShading(s);
		return;
	}
	// side 2 = THE ACTIVE LAYER (the Illumination tool's plain-grid push). When that layer is a grid
	// EXTRA, the reflectance is ITS OWN (ExtraObj::shadeIn) — never the window's slot, which in an
	// Aquamoto window is the TANK's water light. The base keeps its slot (side 0), as ever.
	if (side == 2) {
		const ActiveGrid ag = resolveActiveGrid(s);
		ExtraObj *X = nullptr;
		if (ag.valid && ag.tag >= 0)
			for (auto &ex : s->extras) if (ex.tag == ag.tag) { X = &ex; break; }
		if (X) {
			ExternShade &XE = X->shadeIn;
			XE = ExternShade();
			externShadeLoad(XE, inten, (size_t)nx * ny);
			XE.nx = nx;  XE.ny = ny;  XE.x0 = x0;  XE.x1 = x1;  XE.y0 = y0;  XE.y1 = y1;
			XE.model = model;
			XE.owner = X->name;
			applyShading(s);
			return;
		}
		side = 0;
	}
	ExternShade &E = (side == 1) ? s->shadeInLand : s->shadeIn;
	E.rgb.clear();                       // a reflectance replaces a method-1 picture on this side
	externShadeLoad(E, inten, (size_t)nx * ny);
	E.nx = nx;   E.ny = ny;
	E.x0 = x0;   E.x1 = x1;
	E.y0 = y0;   E.y1 = y1;
	E.model = model;
	// WHOSE light this is. The tool computes a reflectance FROM ONE LAYER's z (the active one, resolved
	// through the same activeGridName the readout, colorbar and axes use), so it describes that layer.
	// Stamped here, at the one door a reflectance enters by, and checked by externShadeOwns at every
	// bake — that is what keeps one layer's illumination out of every other layer's picture.
	E.owner = activeGridName(s);
	// THIS FUNCTION DELIVERS DATA. IT DOES NOT CHOOSE THE METHOD — no exception, ever.
	//
	// It used to force `noShade=false; useHillshade=true; hillGrd=true; useShadows=false` on the Scene
	// (and the same three flags on this side's snapshot) at EVERY push. A reflectance is re-pushed
	// whenever the surface under it changes — an Aquamoto slice re-lights the water at every timestep
	// — so loading a new layer silently rewrote the illumination method the user had chosen. One fact,
	// "what is lighting this window", owned in two places, with the frequent one winning.
	//
	// The method is now set in ONE place, by the act that chooses it: `sceneSetReliefLook`, called by
	// the Illumination dialog / the Shading dock. A data push may not touch it. `A.valid` is set
	// because it says this side HAS a reflectance to consume — that is data too, not a look; the side
	// shades from it through `wExt`/`lExt` in bakeAquaShade regardless of the look flags.
	AquaSideShade &A = (side == 1) ? s->aquaLandShade : s->aquaWaterShade;
	A.valid = true;
	// A SHADED GRID HAS NO DRAPE. The reflectance is consumed on the grid's OWN surface by
	// hillshadeMapper (its extern-shade branch), the same function every other method lights through —
	// never by rebuilding the base as a flat image with a drape texture.
	applyShading(s);
}

// A reflectance FOR THE GRID NAMED `name` (the Illumination tool's plain-grid push, which knows which
// grid it lit). A grid EXTRA gets it in its OWN slot (ExtraObj::shadeIn) and nothing else is touched;
// the base (its own name, or "") goes through the window door as side 0. Named, never "the active
// layer": resolving by activity let a push meant for one grid land on the tank whenever something
// else happened to be active at that instant. `inten` NULL clears that grid's light (`model` < 0 =
// "Remove illumination" on it). A name nobody owns touches nothing.
GMTVTK_API void gmtvtk_set_shade_intensity_named_h(void *handle, const char *name, const float *inten,
                                                   int nx, int ny, double x0, double x1, double y0,
                                                   double y1, int model) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	const std::string nm = name ? name : "";
	for (auto &ex : s->extras) {
		if (ex.name != nm) continue;
		ex.shadeIn = ExternShade();
		if (inten && nx >= 2 && ny >= 2) {
			externShadeLoad(ex.shadeIn, inten, (size_t)nx * ny);
			ex.shadeIn.nx = nx;  ex.shadeIn.ny = ny;
			ex.shadeIn.x0 = x0;  ex.shadeIn.x1 = x1;  ex.shadeIn.y0 = y0;  ex.shadeIn.y1 = y1;
			ex.shadeIn.model = model;
			ex.shadeIn.owner = ex.name;
		}
		else if (model < 0) {
			ex.look.noShade = true;
			ex.look.useHillshade = false;
		}
		applyShading(s);
		return;
	}
	if (nm.empty() || nm == s->surfName)
		gmtvtk_set_shade_intensity_h(handle, inten, nx, ny, x0, x1, y0, y1, model, 0);
}

// THE GRID NAMED `name` HOLDS CLASSES, NOT A QUANTITY (drainage basins, LDD codes, any label grid).
// Drawn as one: each node its OWN square in its own colour — makeGridTile's per-node squares, the
// same tiles a grid with NaNs already gets, coloured per cell so no colour is ever blended across a
// cell from the class next door — and with NO light, because the "slope" between class 5 and class 9
// is not relief and shading it paints dark and bright fringes along every class border. The zoom
// pyramid is rebuilt on the spot (the same rebuild gmtvtk_set_grid_frame_h does), so the tiles
// already on screen are replaced, never mixed with smooth ones. The base ("" or its own name) or an
// extra by name. Returns 1 done, 0 no such grid.
GMTVTK_API int gmtvtk_set_grid_categorical_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	auto unlit = [](LayerShade &lk, ExternShade &es) {   // no light of any kind on this layer
		lk.noShade = true;  lk.useHillshade = false;  lk.hillGrd = false;  lk.litBake = false;  lk.pbrBake = false;
		es = ExternShade();
	};
	for (auto &ex : s->extras) {
		if (ex.isImage || ex.isMesh || ex.name != name || ex.gnx < 2 || ex.gny < 2) continue;
		ex.categorical = true;
		unlit(ex.look, ex.shadeIn);
		if (ex.lodRoot) {
			extraLodFree(ex);
			ex.lodRoot = buildQuadNode(0, ex.gnx - 1, 0, ex.gny - 1, 0, ex.gx0, (ex.gx1 - ex.gx0) / (ex.gnx - 1),
			                           ex.gy0, (ex.gy1 - ex.gy0) / (ex.gny - 1));
			refineExtraLod(s, ex);
		}
		applyShading(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	if (s->surf && !s->gridZ.empty() && s->gnx > 1 && s->gny > 1 && (!*name || s->surfName == name)) {
		s->baseCategorical = true;
		unlit(s->look, s->shadeIn);
		if (s->quadRoot) {
			freeSubtreeActors(s, s->quadRoot);
			quadFreeTree(s->quadRoot);
			s->quadRoot = buildQuadNode(0, s->gnx - 1, 0, s->gny - 1, 0, s->gx0, s->gdx, s->gy0, s->gdy);
			refineQuadtree(s);
		}
		applyShading(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	return 0;
}

// DAY / NIGHT: darken the night side of the Earth, for ONE instant.
//
// `on` = 0 switches it off and puts every layer back exactly as it was (an image extra's texture is
// restored from the pristine copy dayNightImageLayer kept). `sunLon`/`sunLat` are the SUB-SOLAR POINT
// in degrees — the host computes it with GMT.solar (src/solar.jl, the app's one source of truth for
// where the sun is); nothing on this side does any astronomy. `twilight` is the half-width of the
// dusk band in DEGREES OF SOLAR ELEVATION (0 -> a hard terminator), `night` the factor the deep night
// side is multiplied by (1 = no darkening).
//
// It is NOT a light and NOT part of the Shading dock's state: it is a second FACTOR multiplied into
// the colour each bake already produced (dayNightFactor / applyDayNight, 40_shading.cpp), which is
// why it costs one multiply per sample and is cheap enough to follow a clock — the polygon it
// replaced cost 3.76 s a repaint on the globe. Cheap enough, too, that the whole of the work here is
// to store the numbers and re-run the SAME applyShading every other shading change runs.
GMTVTK_API int gmtvtk_set_daynight_h(void *handle, int on, double sunLon, double sunLat,
                                     double twilight, double night) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	Scene::DayNightShade &dn = s->dayNight;
	const bool was = dn.on;
	dn.on = (on != 0);
	if (dn.on) {
		dn.sunLon   = sunLon;
		dn.sunLat   = sunLat;
		dn.twilight = twilight;
		dn.night    = (night < 0.0) ? 0.0 : (night > 1.0 ? 1.0 : night);
	}
	if (!dn.on && !was) return 0;                // off, and it already was: nothing to re-bake
	// The flat-image / Aquamoto drape is baked by rebakeLayerImage, the surfaces and the image extras
	// by applyShading. Both are the SAME functions every other shading change goes through.
	if (s->layerImgMode) rebakeLayerImage(s);
	applyShading(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return dn.on ? 1 : 0;
}

// Register the grdseamount Compute callback (GMT menu). fn(scene, params) with params a
// newline-separated "key=value" block (see JuliaGrdSeamountFn in 30_app.cpp) builds the synthetic
// seamount grid and adds it to `scene`. nullptr to detach.
GMTVTK_API void gmtvtk_set_grdseamount_callback(JuliaGrdSeamountFn fn) {
	g_juliaGrdSeamount = fn;
}

// Register the Import *.gmt/*.nc cruise track callback (Geophysics > Magnetics). fn(scene, path,
// isList) — isList nonzero means `path` is a list-file (one cruise file path per line). nullptr to
// detach.
GMTVTK_API void gmtvtk_set_import_gmt_callback(JuliaImportGmtFn fn) {
	g_juliaImportGmt = fn;
}

// Register the Clip Grid Apply callback (Grid Tools, port of Mirone src_figs/ml_clip.m). fn(scene,
// params) with params = "below;above;belowVal;aboveVal;inBetween;stretch" clips the window's grid
// and adds the result to `scene`. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_clipgrid_callback(JuliaClipGridFn fn) {
	g_juliaClipGrid = fn;
}

// Register the Binarize callback (Image menu, port of Mirone src_figs/thresholdit.m). fn(scene, dlg,
// params) with params = "op;args" (see JuliaBinarizeFn, 30_app.cpp) does every threshold/clean-up op
// on the window's image and pushes the result back into `dlg` with the two functions below. Returns
// 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_binarize_callback(JuliaBinarizeFn fn) {
	g_juliaBinarize = fn;
}

// Tools > Vector Wizard (see JuliaVectorWizardFn, 30_app.cpp): register the Julia side, and the two
// ways it talks back into the open dialog `dlg` (a VectorWizardDialog*) — the preview picture (w*h
// RGB triplets, row-major, top row first) and a text line (0 = the source, 1 = the last result).
GMTVTK_API void gmtvtk_set_vectorwizard_callback(JuliaVectorWizardFn fn) {
	g_juliaVectorWizard = fn;
}
GMTVTK_API void gmtvtk_vectorwizard_set_preview(void *dlg, int w, int h, const unsigned char *rgb) {
	if (dlg) reinterpret_cast<VectorWizardDialog *>(dlg)->setPreview(w, h, rgb);
}
GMTVTK_API void gmtvtk_vectorwizard_set_text(void *dlg, int which, const char *txt) {
	if (dlg) reinterpret_cast<VectorWizardDialog *>(dlg)->setText(which, txt);
}

// Push the grey-level histogram into the open Binarize dialog `dlg` (a BinarizeDialog*). `counts` is
// `n` (256) bin counts, as GMT.jl's histogray gives them. Called SYNCHRONOUSLY from Julia's op
// "init", so `dlg` is the live dialog.
GMTVTK_API void gmtvtk_binarize_set_histogram(void *dlg, const double *counts, int n) {
	if (!dlg || !counts || n < 1) return;
	reinterpret_cast<BinarizeDialog *>(dlg)->setHistogram(counts, n);
}

// A 16-bit image in Binarize: the histogram that follows has DN bins over [lo, hi], and the
// level / window handles speak DNs. Called at "init", before gmtvtk_binarize_set_histogram.
GMTVTK_API void gmtvtk_binarize_set_data_range(void *dlg, double lo, double hi) {
	if (!dlg || !(hi > lo)) return;
	reinterpret_cast<BinarizeDialog *>(dlg)->setDataRange(lo, hi);
}

// Push the CURRENT mask into the open Binarize dialog `dlg` for display. `mask` is w*h bytes,
// row-major with the TOP row first, 0 = black / 255 = white (a display copy — Julia keeps the
// full-resolution mask, this one may be decimated). `level` moves the single-line handle, `lo`/`hi`
// the window handles; any of them < 0 leaves that handle where the user put it. Called
// SYNCHRONOUSLY from Julia while it services an op, so `dlg` is the live dialog.
GMTVTK_API void gmtvtk_binarize_set_preview(void *dlg, int w, int h, const unsigned char *mask,
                                            double level, double lo, double hi) {
	if (!dlg) return;
	reinterpret_cast<BinarizeDialog *>(dlg)->setPreview(w, h, mask, level, lo, hi);
}

// Register the "Image -> Show Histogram" callback (port of Mirone src_figs/image_histo.m).
// fn(scene, dlg, px, npix, nb) receives the pixels the window is DISPLAYING and pushes one band's
// counts at a time back with gmtvtk_histo_set_counts. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_image_histo_callback(JuliaImageHistoFn fn) {
	g_juliaImageHisto = fn;
}

// Push one band's histogram into the open Image histogram dialog `dlg` (an ImageHistoDialog*).
// `band` is 0/1/2 (R,G,B — 0 alone for a single-band display) and `counts` is `n` (256) bin counts,
// as GMT.jl's histogray gives them. Called SYNCHRONOUSLY from the JuliaImageHistoFn call above, so
// `dlg` is the live dialog.
GMTVTK_API void gmtvtk_histo_set_counts(void *dlg, int band, const double *counts, int n) {
	if (!dlg || !counts || n < 1) return;
	reinterpret_cast<ImageHistoDialog *>(dlg)->setCounts(band, counts, n);
}

// Julia counted the IMAGE's own data rather than the displayed bytes: `nbands` is its band count
// (1 = one axes, 3 = R/G/B — the RGBA texture of a one-band picture cannot tell) and [lo, hi] the
// DATA values its bins span (a 16-bit band: DN bins, lo..hi), which label the X axis; the
// counts that follow may then be any number of bins. lo == hi = keep the 8-bit 0..255 axes.
// Same synchronous contract as gmtvtk_histo_set_counts.
GMTVTK_API void gmtvtk_histo_set_bands(void *dlg, int nbands, double lo, double hi) {
	if (!dlg) return;
	auto *ih = reinterpret_cast<ImageHistoDialog *>(dlg);
	ih->setBands(nbands);
	if (hi > lo) ih->setXRange(lo, hi);
}

// The histogram just pushed into `dlg` was of a wider-than-8-bit image's own values, and the window
// displays an 8-bit copy of it: reveal the dialog's "Show it in 0-255" button. Same synchronous
// contract as gmtvtk_histo_set_counts.
GMTVTK_API void gmtvtk_histo_offer_display8(void *dlg) {
	if (!dlg) return;
	reinterpret_cast<ImageHistoDialog *>(dlg)->offerDisplay8();
}

// Register the row-removed callback. fn(scene, kind, name) drops the live grid/image Julia keeps
// behind a Scene Objects row that was just deleted (see JuliaForgetFn, 30_app.cpp). nullptr to detach.
GMTVTK_API void gmtvtk_set_forget_callback(JuliaForgetFn fn) {
	g_juliaForget = fn;
}

// ONE COPY OF A GRID: the host's pin / unpin pair (GridZ, 10_geometry.cpp). With them registered a grid
// handed over is kept where it lies; without them (nullptr) every grid is copied, as it used to be.
GMTVTK_API void gmtvtk_set_grid_pin_callbacks(JuliaGridPinFn pin, JuliaGridUnpinFn unpin) {
	g_juliaGridPin   = pin;
	g_juliaGridUnpin = unpin;
}

// Register the "Image Enhance -> 1 - Indexed and RGB" callback (port of Mirone src_figs/image_enhance.m).
// fn(scene, dlg, params) with params = "op;args" (see JuliaImageEnhanceFn, 30_app.cpp). Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_image_enhance_callback(JuliaImageEnhanceFn fn) {
	g_juliaImageEnhance = fn;
}

// Push one band into the open Adjust Contrast dialog `dlg` (an ImageEnhanceDialog*): its `n` (256)
// histogram bins, as GMT.jl's histogray gives them, plus the band's own data range [lo,hi] (Mirone's
// minCData/maxCData) and how many bands the image has (1 = the reshaped single-plot figure).
GMTVTK_API void gmtvtk_enhance_set_band(void *dlg, int band, const double *counts, int n,
                                        double lo, double hi, int nbands) {
	if (!dlg || !counts || n < 1) return;
	reinterpret_cast<ImageEnhanceDialog *>(dlg)->setBand(band, counts, n, lo, hi, nbands);
}

// A 16-bit image in Image Enhance: the histograms that follow have DN bins over [lo, hi], and
// the contrast windows and boxes speak DNs. Called at "init", before gmtvtk_enhance_set_band.
GMTVTK_API void gmtvtk_enhance_set_data_range(void *dlg, double lo, double hi) {
	if (!dlg || !(hi > lo)) return;
	reinterpret_cast<ImageEnhanceDialog *>(dlg)->setDataRange(lo, hi);
}

// Register the "Image > Image resize" callback (port of Mirone src_figs/imageresize.m).
// fn(scene, dlg, params) with params = "op;args" (see JuliaImageResizeFn, 30_app.cpp). Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_image_resize_callback(JuliaImageResizeFn fn) {
	g_juliaImageResize = fn;
}

// Answer to the Resize Image dialog's "init": the SOURCE image's size in pixels. The dialog cannot
// measure it itself — the texture it displays was padded to the window bbox by _drape_to_bbox.
GMTVTK_API void gmtvtk_resize_set_size(void *dlg, int w, int h) {
	if (!dlg || w < 1 || h < 1) return;
	reinterpret_cast<ImageResizeDialog *>(dlg)->setSize(w, h);
}

// Register the "Image > Shape detector" callback (port of Mirone src_figs/floodfill.m).
// fn(scene, params) with params = "op;args" (see JuliaFloodFillFn, 30_app.cpp). Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_floodfill_callback(JuliaFloodFillFn fn) {
	g_juliaFloodFill = fn;
}

// Register the "Image > K-means classification" callback (port of src_figs/classificationfig.m).
// fn(scene, dlg, params) with params = "op;args" (see JuliaClassifyFn, 30_app.cpp). Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_classify_callback(JuliaClassifyFn fn) {
	g_juliaClassify = fn;
}

// Give an image its PALETTE, i.e. declare it INDEXED: `rgb` is n*3 bytes, entry k = the colour of
// pixel value k. The palette becomes that image's colour bar — a discrete legend, one labelled block
// per value (buildColorbar's discreteN path) — and a "Color Bar" row under the image's group in Scene
// Objects. `name` picks the image ("" = the window's primary one). n <= 0 clears it.
//
// The image's PIXELS are not touched: the viewer's texture is expanded from the palette host-side
// (src/drape.jl `_pixaccess_img`), the stored image stays indexed, and this is only the legend.
// "Which image does the host mean by this name?" — ONE resolver for every per-image host call
// (palette, pixels, …), because they must never disagree about which image a name points at.
// An image EXTRA of that name wins; otherwise it is the window's PRIMARY image, which answers both
// to "" (how most host calls name it) AND to its own Scene Objects name, because a file dropped on
// an empty launcher is PROMOTED to primary while the host still calls it by its file name — that
// mismatch is what once left a re-opened indexed image with no legend at all. Returns the extra (or
// nullptr = "the primary"); `isPrimary` says whether a primary was matched at all.
static ExtraObj *imageExtraByName(Scene *s, const std::string &nm, bool &isPrimary) {
	isPrimary = false;
	if (!s) return nullptr;
	for (auto &ex : s->extras) if (ex.isImage && ex.name == nm) return &ex;
	isPrimary = (s->drape && (nm.empty() || nm == s->surfName));
	return nullptr;
}

GMTVTK_API void gmtvtk_image_set_palette_h(void *handle, const char *name, const unsigned char *rgb,
                                           int n) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	const std::string nm = name ? name : "";
	bool isPrimary = false;
	ExtraObj *ex = imageExtraByName(s, nm, isPrimary);
	PaletteLegend *pl = ex ? &ex->palette : (isPrimary ? &s->palette : nullptr);
	if (!pl) return;
	if (n <= 0 || !rgb) { pl->lut = nullptr; pl->n = 0; refreshGridColorbar(s); rebuildSceneObjects(s); return; }
	if (n > 256) n = 256;
	vtkSmartPointer<vtkLookupTable> lut = vtkSmartPointer<vtkLookupTable>::New();
	lut->SetNumberOfTableValues(n);
	lut->SetTableRange(0.0, (double)n);       // block k spans [k, k+1] — see buildColorbar's labels
	for (int k = 0; k < n; ++k)
		lut->SetTableValue(k, rgb[3*k] / 255.0, rgb[3*k+1] / 255.0, rgb[3*k+2] / 255.0, 1.0);
	lut->Build();
	pl->lut = lut;  pl->n = n;
	refreshGridColorbar(s);
	rebuildSceneObjects(s);
}

// Give an INDEXED image's pixel values NAMES: `names` holds one line per value (line k = value k),
// "short\tlong". The short name labels value k's block on the colour bar; "short — long" follows the
// value in the hover readout. A line with no tab is used for both. NULL or "" clears them.
GMTVTK_API void gmtvtk_image_set_class_names_h(void *handle, const char *name, const char *names) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	bool isPrimary = false;
	ExtraObj *ex = imageExtraByName(s, name ? name : "", isPrimary);
	PaletteLegend *pl = ex ? &ex->palette : (isPrimary ? &s->palette : nullptr);
	if (!pl) return;
	pl->shortName.clear();
	pl->longName.clear();
	if (names && names[0]) {
		for (const QString &ln : QString::fromUtf8(names).split('\n')) {
			const int t = ln.indexOf('\t');
			pl->shortName.push_back((t < 0 ? ln : ln.left(t)).toStdString());
			pl->longName.push_back((t < 0 ? ln : ln.mid(t + 1)).toStdString());
		}
	}
	refreshGridColorbar(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Set/clear a per-image flag under EVERY name that image answers to. ONE function for every such
// flag, because they are all looked up by menus that name the image differently: the PRIMARY image
// is "" to most host calls but carries its own Scene Objects name once a dropped file has been
// PROMOTED to primary — the same mismatch that once left a re-opened indexed image with no legend.
// Flagging it under both names is what makes either lookup find it.
static void imageFlagSet(Scene *s, std::set<std::string> &flags, const std::string &nm, bool on) {
	auto touch = [&](const std::string &k) { if (on) flags.insert(k); else flags.erase(k); };
	touch(nm);
	bool isPrimary = false;
	if (!imageExtraByName(s, nm, isPrimary) && isPrimary)
		touch(nm.empty() ? s->surfName : std::string());
}

// Does this image have a FULL-PRECISION (UInt16) source stashed host-side (_IMG_ORIG, savefile.jl)?
// Only such an image offers "Auto histogram stretch (new image)", which re-derives from it.
// `name` = the image's Scene Objects name ("" = the window's primary image).
GMTVTK_API void gmtvtk_image_set_has_orig_h(void *handle, const char *name, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	imageFlagSet(s, s->imgHasOrig, name ? name : "", on != 0);
}

// The pixel VALUES (DN) of an image drawn from an 8-bit copy, for the hover readout (see ImgDN). `buf`
// = nx*ny*nb values, row 0 = south, west -> east, bands fastest, spanning [x0,x1]x[y0,y1]; copied, so
// the host's buffer is free once this returns. Kept on the image's OWN object (the extra, or the
// primary), so it goes when the image does. `buf` NULL clears it.
GMTVTK_API void gmtvtk_image_set_dn_h(void *handle, const char *name, const uint16_t *buf, int nx, int ny,
                                      int nb, double x0, double x1, double y0, double y1) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	bool isPrimary = false;
	ExtraObj *ex = imageExtraByName(s, name ? name : "", isPrimary);
	ImgDN *d = ex ? &ex->dn : (isPrimary ? &s->baseDN : nullptr);
	if (!d) return;
	*d = ImgDN{};
	if (!buf || nx <= 0 || ny <= 0 || nb <= 0) return;
	d->own.assign(buf, buf + (size_t)nx * ny * nb);
	d->p = d->own.data();  d->esize = 2;
	d->off = 0;  d->sx = nb;  d->sy = (long long)nx * nb;  d->sb = 1;   // row 0 south, bands fastest
	d->nx = nx;  d->ny = ny;  d->nb = nb;
	d->x0 = x0;  d->x1 = x1;  d->y0 = y0;  d->y1 = y1;
}

// The same pixel values, READ WHERE THEY LIE: `p` is the host's own image array (`esize`-byte integers,
// 1 = UInt8/Bool, 2 = UInt16), value (ix, iy south-first, band b) at element off + ix*sx + iy*sy + b*sb.
// The host is asked to pin it (g_juliaGridPin, the grid pin); refused, the values are copied into the
// canonical order instead, so the readout works either way. `p` NULL clears it.
GMTVTK_API void gmtvtk_image_set_dn_view_h(void *handle, const char *name, const void *p, int esize,
                                           int nx, int ny, int nb, long long off, long long sx, long long sy,
                                           long long sb, double x0, double x1, double y0, double y1) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	bool isPrimary = false;
	ExtraObj *ex = imageExtraByName(s, name ? name : "", isPrimary);
	ImgDN *d = ex ? &ex->dn : (isPrimary ? &s->baseDN : nullptr);
	if (!d) return;
	*d = ImgDN{};
	if (!p || nx <= 0 || ny <= 0 || nb <= 0 || (esize != 1 && esize != 2)) return;
	d->nx = nx;  d->ny = ny;  d->nb = nb;
	d->x0 = x0;  d->x1 = x1;  d->y0 = y0;  d->y1 = y1;
	const uint64_t id = g_juliaGridPin ? g_juliaGridPin(p) : 0;
	if (id) {
		d->pin = std::make_shared<GridPin>(id);
		d->p = p;  d->esize = esize;  d->off = off;  d->sx = sx;  d->sy = sy;  d->sb = sb;
		return;
	}
	ImgDN src;  src.p = p;  src.esize = esize;  src.off = off;  src.sx = sx;  src.sy = sy;  src.sb = sb;
	d->own.resize((size_t)nx * ny * nb);
	for (int iy = 0; iy < ny; ++iy)
		for (int ix = 0; ix < nx; ++ix)
			for (int b = 0; b < nb; ++b)
				d->own[((size_t)iy * nx + ix) * nb + b] = (uint16_t)src.value(ix, iy, b);
	d->p = d->own.data();  d->esize = 2;
	d->off = 0;  d->sx = nb;  d->sy = (long long)nx * nb;  d->sb = 1;
}

// Is this image genuine 3-band RGB? Only such an image offers "Explore RGB", which splits it into
// its colour components (Mirone hides the entry for anything else). The viewer cannot tell — every
// image arrives as an RGBA texture, grey and indexed ones expanded on the way — so Julia says.
// `name` = the image's Scene Objects name ("" = the window's primary image).
GMTVTK_API void gmtvtk_image_set_rgb_h(void *handle, const char *name, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	imageFlagSet(s, s->imgRGB, name ? name : "", on != 0);
}

// Is this handle a MASK — a raster with exactly two states (0/1)? Only such a handle offers
// "Digitize whites", which traces the boundary of its white region. Julia is the only side that sees
// the raster's real values (the viewer gets a texture, or a height field with a colour table), so it
// says. Set for IMAGE and GRID handles alike: a tsunami file's inundation footprint arrives as a
// picture, the same mask opened as a file of its own arrives as a grid, and one action digitizes
// both. `name` = the handle's Scene Objects name ("" = the window's primary raster).
GMTVTK_API void gmtvtk_set_mask_flag_h(void *handle, const char *name, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	const std::set<std::string> before = s->maskNames;
	imageFlagSet(s, s->maskNames, name ? name : "", on != 0);
	// The flag arrives AFTER the handle's row was built: redraw the panel so the row wears the mask icon.
	if (s->maskNames != before) sceneQueueRebuildObjects(s);
}

// The files element `name` is made of (a .vrt's sources), '\n'-separated full paths. Scene Objects
// lists them under that element's group, each with a "Load file" menu. Empty `files` clears the list.
GMTVTK_API void gmtvtk_set_source_files_h(void *handle, const char *name, const char *files) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return;
	std::vector<std::string> v;
	const std::string all = files ? files : "";
	size_t a = 0;
	while (a < all.size()) {
		size_t b = all.find('\n', a);
		if (b == std::string::npos) b = all.size();
		if (b > a) v.push_back(all.substr(a, b - a));
		a = b + 1;
	}
	if (v.empty()) s->srcFiles.erase(name);
	else s->srcFiles[name] = v;
	sceneQueueRebuildObjects(s);
}

// The bands element `name` holds (a cube), '\n'-separated labels in band order. Scene Objects lists
// them under that element's group, each with a "Load band" menu. Empty `bands` clears the list.
GMTVTK_API void gmtvtk_set_source_bands_h(void *handle, const char *name, const char *bands) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return;
	std::vector<std::string> v;
	const std::string all = bands ? bands : "";
	size_t a = 0;
	while (a < all.size()) {
		size_t b = all.find('\n', a);
		if (b == std::string::npos) b = all.size();
		if (b > a) v.push_back(all.substr(a, b - a));
		a = b + 1;
	}
	if (v.empty()) s->srcBands.erase(name);
	else s->srcBands[name] = v;
	sceneQueueRebuildObjects(s);
}

// Flag element `name` as a cube of Landsat or Sentinel-2 bands (on=1) or not (on=0): its handle then
// offers "Spectral indices…" on the cube's file (Scene::specCubeNames).
GMTVTK_API void gmtvtk_set_spectral_cube_h(void *handle, const char *name, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return;
	if (on) s->specCubeNames.insert(name);
	else    s->specCubeNames.erase(name);
}

// Register the "Load band" callback (JuliaBandRowFn); nullptr detaches.
GMTVTK_API void gmtvtk_set_band_row_callback(JuliaBandRowFn fn) {
	g_juliaBandRow = fn;
}

// Replace the PIXELS of an existing image IN PLACE, keeping everything else about it: the same
// actor, the same plane, the same z position in the stack, the same Scene Objects row, the same
// georeference. `img` is the packed RGB(A) texture buffer the host already builds for every image
// (src/drape.jl `_drape_to_bbox`), `name` picks the image ("" = the window's primary one).
//
// Used by Image > Flip: a flip re-orders pixels inside the SAME ground extent, so nothing about the
// image's placement may move. Handing the whole buffer back (instead of flipping the texture here)
// keeps ONE implementation of the flip — the host's, on the stored GMTimage — with this call only
// uploading what the stored image now says. Returns 1 if an image was found and re-uploaded.
// Drape (on != 0) or undrape the image extra called `name` on the window's grid — the SAME act as its
// Scene Objects "Drape" menu item (ex.draped + imageRebuildActor), for a host that adds an image that
// belongs on the relief (Aquamoto's satellite land). Returns 1, 0 when no such image extra.
GMTVTK_API int gmtvtk_image_set_draped_h(void *handle, const char *name, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	bool isPrimary = false;
	ExtraObj *ex = imageExtraByName(s, name ? name : "", isPrimary);
	if (!ex) return 0;
	if (ex->draped != (on != 0)) { ex->draped = (on != 0); imageRebuildActor(s, *ex); applyVE(s); applyStacking(s); }
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return ex->draped == (on != 0) ? 1 : 0;
}

GMTVTK_API int gmtvtk_image_set_pixels_h(void *handle, const char *name, const unsigned char *img,
                                         int iw, int ih, int ibands) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !img || iw < 1 || ih < 1 || ibands < 1) return 0;
	bool isPrimary = false;
	ExtraObj *ex = imageExtraByName(s, name ? name : "", isPrimary);
	vtkTexture *tx = ex ? ex->tex.Get() : (isPrimary ? s->drape->GetTexture() : nullptr);
	if (!tx) return 0;
	std::vector<unsigned char> capBuf;                 // the same budget as the image's first upload
	img = capImageTexture(img, iw, ih, ibands, capBuf);
	vtkNew<vtkImageData> tex_img;
	tex_img->SetDimensions(iw, ih, 1);
	tex_img->AllocateScalars(VTK_UNSIGNED_CHAR, ibands);
	memcpy(tex_img->GetScalarPointer(), img, (size_t)iw * ih * ibands);
	tx->SetInputData(tex_img); tx->InterpolateOn(); tx->SetColorModeToDirectScalars(); tx->Modified();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Rewrite ONLY THE ALPHA of the 4-band image `name`'s existing texture from a per-NODE mask: `mask`
// is nx*ny bytes, row-major, row 0 = SOUTH (non-zero = opaque), and texel (c, r) at u = (c+0.5)/W
// takes node round(u*(nx-1)) on a gridline grid (ties to even) or floor(u*nx) on a PIXEL-registered
// one (`pixreg`: the texture then spans cell edges) — the very sampling `_aqua_sat_node` /
// `_aqua_sat_rgba` (aquasat.jl) builds the full picture with, so the two produce identical texels.
//
// For the Aquamoto satellite drape, whose colours are fixed and whose land/water cut moves with the
// wave: re-sending the whole RGBA through gmtvtk_image_set_pixels_h at every slice (a 3060x1904
// texture at Res 4) plus that function's own forced Render() is what made < / > crawl with "Sat img"
// on. This touches one byte per texel in place and does NOT render — the slice push that follows
// renders once. Returns 1, or 0 when there is no such 4-band texture (the caller then builds it whole).
GMTVTK_API int gmtvtk_image_set_alpha_mask_h(void *handle, const char *name, const unsigned char *mask,
                                             int nx, int ny, int pixreg) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !mask || nx < 1 || ny < 1) return 0;
	bool isPrimary = false;
	ExtraObj *ex = imageExtraByName(s, name ? name : "", isPrimary);
	vtkTexture *tx = ex ? ex->tex.Get() : nullptr;
	if (!tx) return 0;
	vtkImageData *im = vtkImageData::SafeDownCast(tx->GetInput());
	if (!im || im->GetNumberOfScalarComponents() != 4 || im->GetScalarType() != VTK_UNSIGNED_CHAR) return 0;
	int dims[3];
	im->GetDimensions(dims);
	const int W = dims[0], H = dims[1];
	if (W < 1 || H < 1) return 0;
	unsigned char *px = static_cast<unsigned char *>(im->GetScalarPointer());
	if (!px) return 0;
	auto node = [pixreg](double u, int n) {
		const double v = pixreg ? std::floor(u * n) : std::nearbyint(u * (n - 1));
		return std::clamp((int)v, 0, n - 1);
	};
	std::vector<int> ixs(W), iys(H);
	for (int c = 0; c < W; ++c) ixs[c] = node((c + 0.5) / W, nx);
	for (int r = 0; r < H; ++r) iys[r] = node((r + 0.5) / H, ny);
	for (int r = 0; r < H; ++r) {
		const unsigned char *mrow = mask + (size_t)iys[r] * nx;
		unsigned char *prow = px + (size_t)r * W * 4 + 3;
		for (int c = 0; c < W; ++c) prow[(size_t)c * 4] = mrow[ixs[c]] ? 0xff : 0x00;
	}
	im->Modified();
	tx->Modified();
	return 1;
}

// Image > Flip > Up-Down / Left-Right -> Julia (see JuliaImageFlipFn, 30_app.cpp). nullptr detaches.
GMTVTK_API void gmtvtk_set_image_flip_callback(JuliaImageFlipFn fn) {
	g_juliaImageFlip = fn;
}

// Image > Explore RGB -> Julia (see JuliaRgbExploreFn, 30_app.cpp). nullptr detaches.
GMTVTK_API void gmtvtk_set_rgbexplore_callback(JuliaRgbExploreFn fn) {
	g_juliaRgbExplore = fn;
}

// Answer to Explore RGB's "init": the montage thumbnails. `rgba` holds `n` images of w*h RGBA
// pixels back to back, row 0 = SOUTH (the same buffer convention every image reaches the viewer in).
GMTVTK_API void gmtvtk_rgbexp_set_thumbs(void *dlg, const unsigned char *rgba, int w, int h, int n) {
	if (!dlg) return;
	reinterpret_cast<RgbExploreDialog *>(dlg)->setThumbs(rgba, w, h, n);
}

// Answer to the K-means dialog's "compute": how many classes came out, so listbox_classes can offer
// them (0 … k-1) and "Isolate selected class" can run. k <= 0 empties the list again.
GMTVTK_API void gmtvtk_classify_set_classes(void *dlg, int k) {
	if (!dlg) return;
	reinterpret_cast<ClassificationDialog *>(dlg)->setClasses(k);
}

// Register the Adjust Contrast ScaterPlot callback. fn(scene, px, npix, nb, label) plots the three
// bands of the pixels the window is DISPLAYING. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_rgb_scatter_callback(JuliaRgbScatterFn fn) {
	g_juliaRgbScatter = fn;
}

// Push into `dlg`, at "init", the limits "Auto histogram stretch" would stretch band `band` between
// (Julia's `_enh_auto_limits`) — drawn by the dialog's "Show auto stretch limits" box.
GMTVTK_API void gmtvtk_enhance_set_auto_limits(void *dlg, int band, double lo, double hi) {
	if (!dlg || !(hi >= lo)) return;
	reinterpret_cast<ImageEnhanceDialog *>(dlg)->setAutoLimits(band, lo, hi);
}

// Register the Empilhador Compute callback (Tools, port of Mirone src_figs/empilhador.m). fn(scene,
// params) with params = the "list=/out=/fmt=/region=/l2=..." block described in 30_app.cpp stacks the
// listed files into one 3-D file. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_empilhador_callback(JuliaEmpilhadorFn fn) {
	g_juliaEmpilhador = fn;
}

// Register the Grid calculator Compute callback (Grid Tools, port of Mirone src_figs/grid_calculator.m).
// fn(scene, params) with params = the "expr=/base=/file<i>=" block described in 30_app.cpp evaluates
// the expression over the named grids and adds the result to `scene`. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_gridcalc_callback(JuliaGridCalcFn fn) {
	g_juliaGridCalc = fn;
}

// Register the Synthetic terrain Compute callback (Grid Tools). fn(scene, params) with the "key=value"
// block described in 30_app.cpp builds the relief and adds it to `scene`. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_synthterrain_callback(JuliaSynthTerrainFn fn) {
	g_juliaSynthTerrain = fn;
}

// Register the grdtrend Compute callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp fits the trend and adds trend/residuals/weights to `scene`. Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_grdtrend_callback(JuliaGrdTrendFn fn) {
	g_juliaGrdTrend = fn;
}

// Register the grdfft Compute callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp transforms the window's grid in the frequency domain, or estimates its
// power spectrum, and delivers the result. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_grdfft_callback(JuliaGrdFFTFn fn) {
	g_juliaGrdFFT = fn;
}

// Register the trend2d Compute callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp fits the polynomial to the given x,y,z table and shows the result in the
// window's Data Viewer. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_trend2d_callback(JuliaTrend2DFn fn) {
	g_juliaTrend2D = fn;
}

// Register the Make CPT callback (GMT menu, makecpt + grd2cpt). fn(scene, params) with the
// "key=value" block described in 30_app.cpp builds the palette and applies it to the named layer
// and/or writes it to a .cpt file. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_cptbuild_callback(JuliaCptBuildFn fn) {
	g_juliaCptBuild = fn;
}

// Register the grdhisteq Compute callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp equalizes the window's grid, or reports its equal-area levels. Returns
// 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_grdhisteq_callback(JuliaGrdHistEqFn fn) {
	g_juliaGrdHistEq = fn;
}

// Register the xyz2grd callback (GMT menu). fn(scene, params) with the "key=value" block described
// in 30_app.cpp turns the given table into a grid and adds it to `scene`. Returns 1/0. nullptr to
// detach.
GMTVTK_API void gmtvtk_set_xyz2grd_callback(JuliaXyz2GrdFn fn) {
	g_juliaXyz2Grd = fn;
}

// Register the grdfill Compute callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp fills the window's grid's holes, or reports where they are. Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_grdfill_callback(JuliaGrdFillFn fn) {
	g_juliaGrdFill = fn;
}

// Register the gravfft Compute callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp computes the geopotential or the isostatic response of the window's grid,
// or the admittance|coherence spectrum, and delivers it. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_gravfft_callback(JuliaGravFFTFn fn) {
	g_juliaGravFFT = fn;
}

// Register the grdrotater callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp reconstructs the window's grid by the given rotation. Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_grdrotater_callback(JuliaGrdRotaterFn fn) {
	g_juliaGrdRotater = fn;
}

// Register the talwani2d callback (GMT menu). fn(scene, params) with the "key=value" block described
// in 30_app.cpp models a geopotential anomaly over 2-D bodies read from a cross-section file.
// Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_talwani2d_callback(JuliaTalwani2DFn fn) {
	g_juliaTalwani2D = fn;
}

// Register the talwani3d callback (GMT menu). fn(scene, params) with the "key=value" block described
// in 30_app.cpp models a geopotential anomaly over 3-D bodies read from a contour file, onto a grid
// or at listed locations. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_talwani3d_callback(JuliaTalwani3DFn fn) {
	g_juliaTalwani3D = fn;
}

// Register the greenspline callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp grids or evaluates scattered data with a Green's-function spline. Returns
// 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_greenspline_callback(JuliaGreensplineFn fn) {
	g_juliaGreenspline = fn;
}

// Register the gmtflexure callback (GMT menu). fn(scene, params) with the "key=value" block described
// in 30_app.cpp solves the flexure of a 2-D plate along a profile. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_gmtflexure_callback(JuliaGmtFlexureFn fn) {
	g_juliaGmtFlexure = fn;
}

// Register the grdflexure callback (GMT menu). fn(scene, params) with the "key=value" block described
// in 30_app.cpp solves the flexure of a surface under a load for the chosen rheology. Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_grdflexure_callback(JuliaGrdFlexureFn fn) {
	g_juliaGrdFlexure = fn;
}

// Register the grdvolume Compute callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp measures the window's grid against the chosen contour(s). Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_grdvolume_callback(JuliaGrdVolumeFn fn) {
	g_juliaGrdVolume = fn;
}

// Register the gravprisms callback (GMT menu). fn(scene, params) with the "key=value" block described
// in 30_app.cpp models the geopotential field of a body made of rectangular prisms, read from a table
// or created from surfaces. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_gravprisms_callback(JuliaGravPrismsFn fn) {
	g_juliaGravPrisms = fn;
}

// Register the grdvector callback (GMT menu). fn(scene, params) with the "key=value" block described
// in 30_app.cpp draws the vector field of two grids into the window. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_grdvector_callback(JuliaGrdVectorFn fn) {
	g_juliaGrdVector = fn;
}

// Julia hands the Earth regions dialog the collection listing it just asked for. `dlg` is the
// pointer the callback was called with, so the listing goes back to the dialog that wanted it: it
// opens in the shared text popup, where double-clicking a row fills that dialog's code box.
GMTVTK_API void gmtvtk_earthregions_set_listing(void *dlg, const char *title, const char *text) {
	auto *w = static_cast<EarthRegionsDialog *>(dlg);
	if (!w || !w->dlg) return;
	w->showListing(QString::fromUtf8(title ? title : "Regions"),
	               QString::fromUtf8(text ? text : ""));
}

// Julia hands the Earth regions dialog the boundaries of the code it was just asked about, so the
// Region boxes always SHOW where the chosen region is. Filled this way they are a readout, not an
// override — the dialog remembers that and still sends the code, so the rounding and the
// exact/rounded choice are applied once, by GMT, and not a second time on top of their own result.
GMTVTK_API void gmtvtk_earthregions_set_region(void *dlg, double w, double e, double s, double n) {
	auto *d = static_cast<EarthRegionsDialog *>(dlg);
	if (!d || !d->dlg) return;
	d->fillRegion(w, e, s, n);
}

// Julia hands the Earth regions dialog the PNG of the map it was asked to draw ("Plot it"). The file
// is GMT's own output, written to a temporary path by the Julia side; it is READ here and shown in a
// window of its own. Nothing about the scene changes — a figure is not a layer.
GMTVTK_API void gmtvtk_earthregions_set_plot(void *dlg, const char *title, const char *path,
                                             const char *script) {
	auto *d = static_cast<EarthRegionsDialog *>(dlg);
	if (!d || !d->dlg || !path) return;
	d->showPlot(QString::fromUtf8(title ? title : "Earth regions"), QString::fromUtf8(path),
	            QString::fromUtf8(script ? script : ""));
}

// Register the Earth regions callback (Tools menu). fn(scene, dlg, params) with the "key=value" block
// described in 30_app.cpp lists a region collection, or brings one region's raster or boundaries
// into the window. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_earthregions_callback(JuliaEarthRegionsFn fn) {
	g_juliaEarthRegions = fn;
}

// Julia hands the GADM dialog the list of administrative names it just asked for. It opens in the
// shared read-only text popup, where a double-click appends that name to the dialog's Subregions box.
GMTVTK_API void gmtvtk_gadm_set_listing(void *dlg, const char *title, const char *text) {
	auto *w = static_cast<GadmDialog *>(dlg);
	if (!w || !w->dlg) return;
	w->showListing(QString::fromUtf8(title ? title : "GADM"), QString::fromUtf8(text ? text : ""));
}

// Julia fills the GADM dialog's country list: `rows` is one "Name (ISO3)" per line, already sorted.
// Pushed synchronously from the dialog's own "mode=countries" request as it opens.
GMTVTK_API void gmtvtk_gadm_set_countries(void *dlg, const char *rows) {
	auto *w = static_cast<GadmDialog *>(dlg);
	if (!w || !w->dlg || !rows) return;
	w->setCountries(QString::fromUtf8(rows).split('\n', Qt::SkipEmptyParts));
}

// Register the GADM callback (Geography menu). fn(scene, dlg, params) with the "key=value" block
// described in 30_app.cpp lists a unit's children or adds its boundaries to the window as vectors.
// Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_gadm_callback(JuliaGadmFn fn) {
	g_juliaGadm = fn;
}

// Append one line to the open DGT LIDAR dialog's log pane. `dlg` is the DgtLidarDialog the callback
// was called with, so the progress of a download goes back to the dialog that started it (same shape
// as gmtvtk_tiles_log). The pane repaints on the spot: the run that writes these never returns to the
// event loop until it is over.
GMTVTK_API void gmtvtk_dgt_log(void *dlg, const char *msg) {
	auto *d = static_cast<DgtLidarDialog *>(dlg);
	if (!d || !d->dlg) return;
	d->log(QString::fromUtf8(msg ? msg : ""));
}

// Register the DGT LIDAR callback (Tools menu). fn(scene, dlg, params) with the "key=value" block
// described in 30_app.cpp downloads the survey tiles over a region (dgt_lidar) and/or mosaics them
// (dgt_mosaic), adding a mosaic grid to the window. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_dgt_callback(JuliaDgtFn fn) {
	g_juliaDgt = fn;
}

// Register the EMODNET callback (Tools menu; contract in 30_app.cpp). nullptr to detach.
GMTVTK_API void gmtvtk_set_emodnet_callback(JuliaEmodnetFn fn) {
	g_juliaEmodnet = fn;
}

// One line into the EMODNET dialog's log pane, painted now (the read that writes it blocks the loop).
GMTVTK_API void gmtvtk_emodnet_log(void *dlg, const char *msg) {
	auto *d = static_cast<EmodnetDialog *>(dlg);
	if (!d || !d->dlg) return;
	d->log(QString::fromUtf8(msg ? msg : ""));
}

// Julia's answer to the EMODNET dialog's mode=tiles: the DTM's tiles, `rects` = 4*n doubles
// (W,E,S,N per tile), `names` newline-joined, `release` the DTM release they belong to.
GMTVTK_API void gmtvtk_emodnet_set_tiles(void *dlg, const double *rects, const char *names, int n,
                                         const char *release) {
	auto *d = static_cast<EmodnetDialog *>(dlg);
	if (!d || !d->dlg) return;
	const QStringList nm = QString::fromUtf8(names ? names : "").split('\n');
	std::vector<TilesArea::Footprint> out;
	for (int k = 0; rects && k < n; ++k)
		out.push_back({ rects[4 * k], rects[4 * k + 1], rects[4 * k + 2], rects[4 * k + 3],
		                k < nm.size() ? nm[k] : QString() });
	d->setTiles(std::move(out), QString::fromUtf8(release ? release : ""));
}

// Register the IPMA radar rain callback (Tools > PT Tools; contract in 30_app.cpp). nullptr to detach.
GMTVTK_API void gmtvtk_set_ipma_callback(JuliaIpmaFn fn) {
	g_juliaIpma = fn;
}

// Julia's walk of the IPMA dialog's mode=fetch span, once per 5-minute step: step k of ntot, its time
// `label` ("yyyy-MM-dd HH:mm"), the PNG (`n` bytes, copied; none when status is 0 or 1) and `status`:
// 0 not on IPMA's server, 1 the dialog already holds it, 2 from Julia's memory, 3 downloaded now.
GMTVTK_API void gmtvtk_ipma_add_frame(void *dlg, const char *label, const unsigned char *png, int n, int k, int ntot,
                                      int status) {
	auto *d = static_cast<IpmaRadarDialog *>(dlg);
	if (!d || !d->dlg) return;
	d->addFrame(QString::fromUtf8(label ? label : ""), png, n, k, ntot, status);
}

// Julia's answer to an IPMA background request: layer `which` (0 = under the whole radar, 1 = the
// sharper patch on screen) as `w` x `h` RGBA bytes, row 1 = north, copied; e = its outer edges in Web
// Mercator metres (x0 x1 y0 y1).
GMTVTK_API void gmtvtk_ipma_set_bg(void *dlg, int which, const unsigned char *rgba, int w, int h,
                                   double x0, double x1, double y0, double y1) {
	auto *d = static_cast<IpmaRadarDialog *>(dlg);
	if (!d || !d->dlg || !rgba || w <= 0 || h <= 0) return;
	const double e[4] = { x0, x1, y0, y1 };
	d->setBg(which, QImage(rgba, w, h, 4 * w, QImage::Format_RGBA8888).copy(), e);
}

// One frame of the IPMA dialog's "Save movie": frame `k` (0-based) shown on its map and the map grabbed
// to `path` as a PNG. Returns 1/0.
GMTVTK_API int gmtvtk_ipma_grab_frame(void *dlg, int k, const char *path) {
	auto *d = static_cast<IpmaRadarDialog *>(dlg);
	if (!d || !d->dlg || !path) return 0;
	return d->grabFrame(k, QString::fromUtf8(path)) ? 1 : 0;
}

// Drive / read window `handle`'s IPMA radar rain dialog (tests), through its own widgets: "" = read only,
// "fetch" / "play" = click that button, "frame:N" = slider to N, "start:<t>" / "end:<t>" = type a time
// ("yyyy-MM-dd HH:mm") and press Enter, "movie:<path>" = Save movie to that file, "zoom:N" = N wheel notches at the map's centre (negative = out), "bg:N" = pick
// Background entry N, "bgfile:<path>" = a grid/image background (the step after "From file…"'s file
// dialog), "shot:<png>" = grab the dialog, "close" = close (= park). out[0..9] = visible,
// frames held, slider value, playing, parked row in `handle`, start and end as seconds since 1970,
// background layer 0 present, sharper layer 1 present, map scale relative to the whole-radar fit,
// the dialog's address (the script editor's owner key), its script editor open. `out` holds 12.
// More actions: "image:<path>" = Save image to that file, "script" = click Plot with GMT.jl….
// Returns 1, or 0 with no dialog.
GMTVTK_API int gmtvtk_ipma_test(void *handle, const char *action, double *out) {
	auto it = g_ipmaDlgs.find(static_cast<Scene *>(handle));
	if (it == g_ipmaDlgs.end() || !it->second->dlg) return 0;
	IpmaRadarDialog *m = it->second;
	const QString a = QString::fromUtf8(action ? action : "");
	if (a == "fetch") m->btFetch->click();
	else if (a == "play") m->btPlay->click();
	else if (a.startsWith("frame:")) m->slider->setValue(a.mid(6).toInt());
	else if (a.startsWith("start:") || a.startsWith("end:")) {
		// Typed and finished with Enter, as the user does: the box's own editingFinished does the rest.
		QDateTimeEdit *e = a.startsWith("start:") ? m->dtStart : m->dtEnd;
		QDateTime t = QDateTime::fromString(a.mid(a.indexOf(':') + 1), IpmaRadarDialog::kFmt);
		t.setTimeSpec(Qt::UTC);
		e->setDateTime(t);
		QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
		QApplication::sendEvent(e, &press);
	}
	else if (a.startsWith("typeend:")) {
		// Key by key into the End box, the text selected first, then Enter: what a user typing a time does.
		QDateTimeEdit *e = m->dtEnd;
		e->setFocus();
		e->selectAll();
		for (const QChar c : a.mid(8)) {
			QKeyEvent k(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
			QApplication::sendEvent(e, &k);
		}
		QKeyEvent ret(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
		QApplication::sendEvent(e, &ret);
	}
	else if (a.startsWith("movie:")) {
		// "Save movie…" past its file dialog: the same request saveMovie() sends.
		const QString kv = QString("mode=movie\nfile=%1\nnframes=%2\nrate=%3\n").arg(a.mid(6))
		                   .arg(m->labels.size()).arg(1000.0 / IpmaRadarDialog::kPlayMs, 0, 'f', 4);
		QString ans;
		m->ask(kv, nullptr, ans);
		m->say(ans);
	}
	else if (a.startsWith("zoom:")) {
		const int n = a.mid(5).toInt();
		const QPointF c(m->view->width() / 2.0, m->view->height() / 2.0);
		for (int k = 0; k < std::abs(n); ++k) {
			QWheelEvent we(c, m->view->mapToGlobal(c), QPoint(), QPoint(0, n > 0 ? 120 : -120),
			               Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
			QApplication::sendEvent(m->view, &we);
		}
	}
	else if (a.startsWith("bg:")) m->cbBg->setCurrentIndex(a.mid(3).toInt());
	else if (a.startsWith("bgpopup:")) {                             // the Background drop-down, opened, grabbed
		m->cbBg->showPopup();
		QApplication::processEvents();
		m->cbBg->view()->window()->grab().save(a.mid(8), "PNG");
		m->cbBg->hidePopup();
	}
	else if (a.startsWith("bgfile:")) m->pickFile(a.mid(7));     // what "From file…" does after its file dialog
	else if (a.startsWith("image:")) m->writeImage(a.mid(6));      // "Save image…" past its file dialog
	else if (a == "script") m->btScript->click();                  // Plot with GMT.jl…
	else if (a.startsWith("shot:")) m->dlg->grab().save(a.mid(5), "PNG");
	else if (a == "close") m->dlg->close();
	Scene *s = static_cast<Scene *>(handle);
	bool row = false;
	if (sceneAlive(s))
		for (auto &pt : s->parkedTools)
			if (pt.win == m->dlg) row = true;
	if (out) {
		out[0] = m->dlg->isVisible() ? 1 : 0;
		out[1] = double(m->pngs.size());
		out[2] = m->slider->value();
		out[3] = m->playTimer ? 1 : 0;
		out[4] = row ? 1 : 0;
		out[5] = double(m->dtStart->dateTime().toSecsSinceEpoch());
		out[6] = double(m->dtEnd->dateTime().toSecsSinceEpoch());
		out[7] = m->view->bg[0].img.isNull() ? 0 : 1;
		out[8] = m->view->bg[1].img.isNull() ? 0 : 1;
		out[9] = m->view->fitMpp > 0 ? m->view->mpp / m->view->fitMpp : 0;
		out[10] = double(reinterpret_cast<quintptr>(static_cast<void *>(m)));   // the script editor's owner key
		out[11] = scriptEditorRegistry().value(m, nullptr) ? 1 : 0;            // its script editor is open
	}
	return 1;
}

// Register the Euler rotations Compute callback (Plates menu). fn(scene, params) with the "key=value"
// block described in 30_app.cpp rotates the chosen line / adds two poles / interpolates a rotation
// model, all through GMT's spotter modules. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_euler_callback(JuliaEulerFn fn) {
	g_juliaEuler = fn;
}

// Julia hands the Euler dialog back whatever the tab it just served has to SAY (the summed pole as
// "lon lat angle", the interpolated pole table, or the GMT command line). Called from inside the
// callback; the dialog reads it once the call returns.
GMTVTK_API void gmtvtk_euler_result(const char *txt) {
	g_eulerResult = (txt && txt[0]) ? txt : "";
}

// Register the Vector Operations Apply callback (Tools menu, port of Mirone's line_operations.m).
// fn(scene, params) with the "key=value" block described in 30_app.cpp. Returns 1/0. nullptr detaches.
GMTVTK_API void gmtvtk_set_lineops_callback(JuliaLineOpsFn fn) {
	g_juliaLineOps = fn;
}

// Julia hands the Vector Operations dialog its report ("buffer: 3 zone(s) added", or the failure).
// Written from inside the callback; the dialog clears this before calling and reads it right after —
// the same synchronous channel gmtvtk_euler_result is.
GMTVTK_API void gmtvtk_lineops_result(const char *txt) {
	g_lineOpsResult = (txt && txt[0]) ? txt : "";
}

// Every LINE element of the window, one per output line, as
//     name \t kind \t closed \t npts \t r \t g \t b \t width \t style
// with kind 0 = imported/plotted line overlay, 1 = drawn polygon/polyline. The SAME set the Vector
// Operations dialog lists (LineOpsDialog::refillTargets) and the same one gmtvtk_serialize_vector_h
// can answer for — a host-side op that works on "all the lines" (delete DUP, scale, GMT_DB) needs
// the list without having a dialog in front of it. Faults, slip patches and nested-grid rectangles
// are NOT lines to operate on, exactly as the dialog's own filter has it. Two-pass buffer.
GMTVTK_API int gmtvtk_vector_names_h(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	if (sceneAlive(s)) {
		// NOT called `emit`: Qt #defines that to nothing, so `auto emit = …` loses its name.
		auto addRow = [&o](const std::string &name, int kind, int closed, int npts,
		                   vtkActor *a, int style) {
			double c[3] = { 0, 0, 0 }; double lw = 1.0;
			if (a) { a->GetProperty()->GetColor(c); lw = a->GetProperty()->GetLineWidth(); }
			std::string nm = name;
			for (char &ch : nm) if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
			o += nm;
			char t[192];
			snprintf(t, sizeof(t), "\t%d\t%d\t%d\t%.6g\t%.6g\t%.6g\t%.6g\t%d\n",
			         kind, closed, npts, c[0], c[1], c[2], lw, style);
			o += t;
		};
		for (auto &pg : s->polys) {
			if (pg.isFault || pg.isSlip || pg.isMeca || pg.nestKind != 0) continue;
			addRow(pg.name, 1, pg.closed ? 1 : 0, (int)pg.v.size(), pg.line.Get(), 0);
		}
		for (auto &ov : s->overlays) {
			if (ov.mode != 1) continue;                       // point layers are not lines
			int npts = 0;
			if (vtkPolyData *pd = ov.baseLine) {
				if (vtkPoints *p = pd->GetPoints()) npts = (int)p->GetNumberOfPoints();
			}
			addRow(ov.name, 0, 0, npts, ov.actor.Get(), (int)ov.lineStyle);
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Remove ONE named vector element, whichever family it lives in — the removal its OWN Scene Objects
// row performs, never a second one (polygonDelete for a drawn shape, overlayDelete for a line/point
// overlay: the two functions the unified line menu's "Delete" already calls). Returns how many
// elements answered to that name.
GMTVTK_API int gmtvtk_remove_vector_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !name[0]) return 0;
	const std::string want = name;
	int n = 0;
	// Collect first, delete after: both deleters mutate the very vectors being walked.
	std::vector<vtkActor *> polyKill, ovlKill;
	for (auto &pg : s->polys)
		if (pg.name == want && pg.line) polyKill.push_back(pg.line.Get());
	for (auto &ov : s->overlays)
		if (ov.name == want && ov.actor) ovlKill.push_back(ov.actor.Get());
	for (vtkActor *a : polyKill) { polygonDelete(s, a); ++n; }
	for (vtkActor *a : ovlKill)  { overlayDelete(s, a);  ++n; }
	if (n) {
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);   // see gmtvtk_add_meca_h
	}
	return n;
}

// Compute Euler pole: the brute-force search runs on a Julia task, so its progress cannot come back
// as the return value of a callback. It is pushed here instead — `cur` of the `nmax` longitudes
// done (a negative `cur` means the run has ended) and `txt`, the tab-separated pole lon, lat,
// angle, starting residue and best-fit residue (plus the confidence volume, for Hellinger). The
// dialog writes them straight into its boxes, the way the MATLAB dialog updated them live.
GMTVTK_API void gmtvtk_compute_euler_progress(int cur, int nmax, const char *txt) {
	computeEulerProgress(cur, nmax, QString::fromUtf8(txt ? txt : ""));
}

// Register the grdlandmask Compute callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp builds the wet/dry mask (or masks the window's grid) and adds it to
// `scene`. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_grdlandmask_callback(JuliaGrdLandmaskFn fn) {
	g_juliaGrdLandmask = fn;
}

// Register grdblend's two callbacks (GMT menu; contract in 30_app.cpp): `headers` reads the grid
// headers the footprint map draws, `run` does the Compute. nullptr detaches.
GMTVTK_API void gmtvtk_set_grdblend_callbacks(JuliaGrdBlendHeadersFn headers, JuliaGrdBlendFn run) {
	g_juliaGrdBlendHeaders = headers;
	g_juliaGrdBlend = run;
}

// Register the grdfilter Compute callback (GMT menu). fn(scene, params) with the "key=value" block
// described in 30_app.cpp filters the window's grid and adds the result to `scene`. Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_grdfilter_callback(JuliaGrdFilterFn fn) {
	g_juliaGrdFilter = fn;
}

// Register the Project (gdalwarp) OK callback (Tools menu). fn(scene, params) with the "key=value"
// block described in 30_app.cpp warps the window's raster into the target CRS and adds the result to
// `scene`. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_project_callback(JuliaProjectFn fn) {
	g_juliaProject = fn;
}

// Register the interpolation (griding) Compute callback (GMT menu). fn(scene, params) with the
// "key=value" block described in 30_app.cpp grids the chosen data file with the chosen module and
// adds the result to `scene`. Returns 1/0. nullptr to detach.
GMTVTK_API void gmtvtk_set_interpolate_callback(JuliaInterpolateFn fn) {
	g_juliaInterpolate = fn;
}
// Register the CUBE geometry callback (30_app.cpp's JuliaCubeMetaFn): the Region block's prefill.
GMTVTK_API void gmtvtk_set_cubemeta_callback(JuliaCubeMetaFn fn) {
	g_juliaCubeMeta = fn;
}

// Tell the viewer where the .ui files are (the host's own deps/ui — they ship WITH the Julia
// package, while this DLL may be loaded from the depot runtime cache instead). Called once at load
// time from src/libgmtvtk.jl. An empty/absent path is ignored, so the module-dir rule still applies.
GMTVTK_API void gmtvtk_set_ui_dir(const char *path) {
	g_uiDirOverride = (path && path[0]) ? QString::fromUtf8(path) : QString();
}

// Register the Plot seismicity callback (Geophysics > Seismology). `fn` (Julia @cfunction,
// JuliaSeismicityFn) is called with (scene, "key=value\n…") on the dialog's OK: scene is the
// receiving window, the block carries format/file/date range/magnitude/depth filters, the
// per-interval sizes/colours and the visible map region. nullptr to detach.
GMTVTK_API void gmtvtk_set_seismicity_callback(JuliaSeismicityFn fn) {
	g_juliaSeismicity = fn;
}

// Register the Vertical elastic deformation callback. fn(scene, params) is called with the
// "action;coord;len;wid;…;mu;R;I" string when the user clicks Compute / Save fault. nullptr to detach.
GMTVTK_API void gmtvtk_set_elastic_callback(JuliaElasticFn fn) {
	g_juliaElastic = fn;
}

// Register the fault-trace endpoint callback (Strike/Length edits in the elastic dialog).
// fn(lon1, lat1, strike, len_km) returns "lon2/lat2" (the direct-geodesic endpoint) or "". nullptr
// to detach (geographic Strike/Length edits then leave the drawn trace unchanged).
GMTVTK_API void gmtvtk_set_faultgeom_callback(JuliaFaultGeomFn fn) {
	g_juliaFaultGeom = fn;
}

// Register the Import-Trace-Fault callback (Geophysics > Seismology > Elastic deformation). fn(scene,
// path) reads the sub-fault file and adds the traces via gmtvtk_add_fault_h. nullptr to detach.
GMTVTK_API void gmtvtk_set_importfault_callback(JuliaImportFaultFn fn) {
	g_juliaImportFault = fn;
}

// Add a fault trace LINE to a window by its handle — the host-import twin of the interactive Draw
// Fault tool. `xy` is `npts` (lon,lat) pairs in TRUE (data) coords; z is draped onto the surface by
// polyRebuildLine, so the host need not supply it. The line is finalized through the very same path
// as a drawn fault (polyFinalize with the "fault" prefix), so it lands as an isFault polyline named
// "fault N" with the Vertical-elastic-deformation context menu — identical properties to Draw Fault.
// `slip` (METERS) and `rake` (DEGREES) seed the Vertical elastic deformation dialog's Dislocation
// Geometry boxes when the fault's dialog opens (pass NaN to leave the dialog default). Returns 1 if
// added, 0 on a dead handle / too few points.
GMTVTK_API int gmtvtk_add_fault_h(void *handle, const double *xy, int npts, double slip, double rake) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xy || npts < 2) return 0;
	std::vector<std::array<double,3>> verts;
	verts.reserve(npts);
	for (int i = 0; i < npts; ++i) verts.push_back({ xy[2*i], xy[2*i + 1], 0.0 });
	polyFinalize(s, verts, false, "fault");
	if (!s->polys.empty()) {                 // polyFinalize pushed the new fault last
		s->polys.back().faultSlip = slip;    // meters (NaN = unknown)
		s->polys.back().faultRake = rake;    // degrees (NaN = unknown)
	}
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Add a fault trace LINE *with its full slip-model geometry* — the host-import twin of Draw Fault for
// Import Trace Fault. Same as gmtvtk_add_fault_h (finalizes the trace through polyFinalize → isFault
// "fault N" line, seeds slip/rake) but ALSO carries the geometry read from the sub-fault file:
// `strike`/`dip` (DEGREES), `width` = the TOTAL down-dip width ny·Dy (km geog / data units), and
// `depthTop` = depth to the top of the shallowest patch (km). With the geometry known, it immediately
// draws the dipping fault plane and ITS SURFACE-PROJECTION RECTANGLE (the gray patch hugging the
// ground) via faultUpdatePlane — exactly what Mirone's subfault() plots — instead of waiting for the
// user to open the elastic dialog. `geog` (1/0) selects the geodesic vs cartesian down-dip walk. The
// geometry is also stored on the polygon so the dialog opens seeded with the file's true values.
// Returns 1 if added, 0 on a dead handle / too few points.
GMTVTK_API int gmtvtk_add_fault_geom_h(void *handle, const double *xy, int npts,
                                       double slip, double rake,
                                       double strike, double dip, double width, double depthTop, int geog) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xy || npts < 2) return 0;
	std::vector<std::array<double,3>> verts;
	verts.reserve(npts);
	for (int i = 0; i < npts; ++i) verts.push_back({ xy[2*i], xy[2*i + 1], 0.0 });
	polyFinalize(s, verts, false, "fault");
	if (s->polys.empty()) return 0;          // polyFinalize pushed the new fault last
	int pi = (int)s->polys.size() - 1;
	Polygon &pg = s->polys[pi];
	pg.faultSlip = slip;  pg.faultRake = rake;          // meters / degrees (NaN = unknown)
	pg.faultStrike = strike; pg.faultDip = dip; pg.faultWidth = width; pg.faultDepthTop = depthTop;
	faultUpdatePlane(s, width, dip, strike, rake, geog != 0, pi);   // draw plane + surface-projection rect now
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Rebuild the dipping plane + gray surface-projection patch + slip arrows for EVERY fault in the window
// from each fault's stored geometry. Load Session adds the faults BEFORE it applies the saved display
// state (VE / flat-2D / camera); calling this AFTER that state is applied re-seats the planes in the
// final scaled space — the same effect the user otherwise got by opening and closing the elastic dialog.
// Faults with unknown geometry (NaN width/dip/strike — a bare trace) are skipped. No-op on a dead handle.
GMTVTK_API void gmtvtk_refresh_fault_planes(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	const bool geog = s->hasCRS();
	bool any = false;
	for (int i = 0; i < (int)s->polys.size(); ++i) {
		Polygon &pg = s->polys[i];
		if (!pg.isFault || std::isnan(pg.faultWidth) || std::isnan(pg.faultDip) || std::isnan(pg.faultStrike)) continue;
		faultUpdatePlane(s, pg.faultWidth, pg.faultDip, pg.faultStrike,
		                 std::isnan(pg.faultRake) ? 0.0 : pg.faultRake, geog, i);
		any = true;
	}
	if (any && s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Register the Import-Model-Slip callback (Geophysics > Seismology > Elastic deformation). fn(scene,
// path) reads the sub-fault file and adds every patch via gmtvtk_add_slip_patches_h. nullptr to detach.
GMTVTK_API void gmtvtk_set_modelslip_callback(JuliaModelSlipFn fn) {
	g_juliaModelSlip = fn;
}

// Add a whole SLIP MODEL — every sub-fault patch as a filled surface-projection polygon — to a window
// by its handle. The host-import twin of Import Trace Fault, but for the full Mirone subfault() plot:
// each patch is a flat quad coloured by its slip (NOT the dipping 3-D plane). `xy` is the concatenated
// (x,y) vertex pairs of every patch in TRUE (data) coords; `vcounts[i]` = vertex count of patch i
// (typically 4); `npatch` = number of patches; `rgb` = 3*npatch face colours in 0..1 (one per patch,
// already mapped from slip by the host); `name` = the Scene Objects group label (e.g. "Slip model")
// every patch folds under. The per-patch DISLOCATION GEOMETRY arrays (each npatch long; null = absent)
// — `slip` (m), `rake`/`strike`/`dip` (deg), `depthTop` (km, top of patch) — plus the model-wide
// `dx`/`dy` patch length/width (km) and optional `seg` segment id — are stored on each patch so its
// "Vertical elastic deformation" menu opens the dialog seeded from THIS patch and the dialog can list
// every patch in its Faults combo and Compute the whole model. z is left 0 and draped onto the surface
// by polyRebuildLine. Each patch is a closed, filled Polygon named "patch N". The Scene Objects panel +
// draw-order pile are rebuilt ONCE after the whole batch. Returns the number of patches added, 0 on a
// dead handle / bad input.
GMTVTK_API int gmtvtk_add_slip_patches_h(void *handle, const double *xy, const int *vcounts,
                                         int npatch, const double *rgb, const char *name,
                                         const double *slip, const double *rake, const double *strike,
                                         const double *dip, const double *depthTop,
                                         double dx, double dy, const int *seg) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xy || !vcounts || !rgb || npatch < 1) return 0;
	const std::string grp = (name && name[0]) ? name : "Slip model";
	int xyoff = 0, added = 0;
	for (int p = 0; p < npatch; ++p) {
		const int nv = vcounts[p];
		if (nv < 3) { xyoff += 2 * (nv > 0 ? nv : 0); continue; }   // need >=3 corners for a face
		Polygon pg;
		pg.v.reserve(nv + 1);
		for (int i = 0; i < nv; ++i) pg.v.push_back({ xy[xyoff + 2*i], xy[xyoff + 2*i + 1], 0.0 });
		pg.v.push_back(pg.v.front());                  // close the ring (first == last)
		xyoff += 2 * nv;
		pg.closed = true;
		pg.groupName = grp;
		pg.name = "patch " + std::to_string(p + 1);
		pg.fillColor[0] = rgb[3*p]; pg.fillColor[1] = rgb[3*p + 1]; pg.fillColor[2] = rgb[3*p + 2];
		pg.fillOpacity = 1.0;                          // slip patches are SOLID-filled (Mirone FaceColor)
		pg.isSlip = true;                              // rectangular sub-fault: opens the elastic dialog, lists in its Faults combo
		pg.slipSeg = seg ? seg[p] : 0;
		if (slip)     pg.faultSlip     = slip[p];      // dislocation slip (m)
		if (rake)     pg.faultRake     = rake[p];      // rake (deg)
		if (strike)   pg.faultStrike   = strike[p];    // strike (deg)
		if (dip)      pg.faultDip      = dip[p];       // dip (deg)
		if (depthTop) pg.faultDepthTop = depthTop[p];  // depth to top of patch (km)
		pg.faultLength = dx;                           // along-strike patch length (km)
		pg.faultWidth  = dy;                           // down-dip patch width (km)
		polyRebuildLine(s, pg);                        // builds the outline + the filled face from pg
		if (pg.line) { pg.line->GetProperty()->SetColor(0.0, 0.0, 0.0); pg.line->GetProperty()->SetLineWidth(0.4); }  // thin black edges (Mirone patch default)
		pg.stack = s->vecSeq++;                        // each patch lands on the shared vector pile
		pg.veOwner = activeOwnerTag(s);
		s->polys.push_back(pg);
		++added;
	}
	if (added == 0) return 0;
	applyVectorStacking(s);                            // normalize ranks + draw-order offsets across the batch
	rebuildSceneObjects(s);                            // ONE panel rebuild for the whole model
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return added;
}

// Register the Focal mechanisms callback (Geophysics > Seismology > Focal mechanisms). fn(scene,
// params) reads/filters the catalog and adds every event's beachball via gmtvtk_add_meca_h.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_focal_callback(JuliaFocalFn fn) {
	g_juliaFocal = fn;
}

GMTVTK_API void gmtvtk_set_fault_demo_callback(JuliaFaultDemoFn fn, JuliaFaultDemoMeshFn meshFn) {
	g_juliaFaultDemo = fn;
	g_juliaFaultDemoMesh = meshFn;
}

// The fault demo's inset deformation field (68_faultdemo.cpp -> src/deform.jl's GMT.okada). Its own
// callback, because a computed grid has no business travelling as the console's captured stdout.
GMTVTK_API void gmtvtk_set_okada_inset_callback(JuliaOkadaInsetFn fn) {
	g_juliaOkadaInset = fn;
}

// View > Workspace Panel (77_workspace.cpp -> src/workspace.jl): lists the Julia session's variables
// and shows one as a table or a picture. nullptr to detach.
GMTVTK_API void gmtvtk_set_workspace_callback(JuliaWorkspaceFn fn) {
	g_juliaWorkspace = fn;
}

// Open the Workspace dock of window `handle` (tests; the menu row calls workspaceShow directly).
// Returns the number of variable rows it lists, or -1 for a dead handle.
GMTVTK_API int gmtvtk_workspace_show_h(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->win) return -1;
	workspaceShow(s);
	QDockWidget *dock = s->win->findChild<QDockWidget*>(kWsDockName);
	auto *tree = dock ? qobject_cast<QTreeWidget*>(dock->widget()) : nullptr;
	if (!tree) return -1;
	// variable rows, inside the "This window" / "Julia session" groups (a group row carries no kind)
	int n = 0;
	for (QTreeWidgetItemIterator it(tree); *it; ++it)
		if (!(*it)->data(0, Qt::UserRole).toString().isEmpty()) ++n;
	return n;
}

// T & L > "Day length & axial tilt" (74_daylength_gmt.cpp): the host draws the base picture with GMT.jl
// (src/daylength.jl) and hands over each day's overlay as a display list. nullptr to detach.
GMTVTK_API void gmtvtk_set_daylength_callback(JuliaDayLengthBaseFn baseFn, JuliaDayLengthListFn listFn) {
	g_juliaDayLengthBase = baseFn;
	g_juliaDayLengthList = listFn;
}

// Drive / read the "Earth orbit & day length" demo (74_daylength.cpp; tests). `action`: "" = read only,
// "day:N" = day N, "tilt:T" = axial tilt T, "lat:L" = latitude L, "play" = one Play frame, "close" =
// close (= park). out[0..7] = dialog exists, visible, day, declination, latitude, its day length (h),
// Earth's x on the orbit, parked row in window `handle`. Returns 1, or 0 with no dialog.
GMTVTK_API int gmtvtk_daylength_test(void *handle, const char *action, double *out) {
	DayLengthDialog *m = g_dayLength;
	if (!m || !m->dlg) return 0;
	const QString a = QString::fromUtf8(action ? action : "");
	if (a.startsWith("day:")) m->slider->setValue(a.mid(4).toInt());
	else if (a.startsWith("tilt:")) m->tilt->setValue(a.mid(5).toDouble());
	else if (a.startsWith("lat:")) m->lat->setValue(a.mid(4).toDouble());
	else if (a == "play") m->tick();
	else if (a == "close") m->dlg->close();
	Scene *s = static_cast<Scene *>(handle);
	bool row = false;
	if (sceneAlive(s))
		for (auto &pt : s->parkedTools)
			if (pt.win == m->dlg) row = true;
	if (out) {
		const int d = m->slider->value();
		const double dec = m->chart->decl.empty() ? 0.0 : m->chart->decl[size_t(d - 1)];
		out[0] = 1;
		out[1] = m->dlg->isVisible() ? 1 : 0;
		out[2] = d;
		out[3] = dec;
		out[4] = m->lat->value();
		out[5] = dlDayLength(m->lat->value(), dec);
		out[6] = m->earthPos[0];
		out[7] = row ? 1 : 0;
	}
	return 1;
}

// Drive / read the "Sun-synchronous orbit" demo (74_sunsync.cpp; tests). `action`: "" = read only,
// "day:N", "alt:H" (km), "incl:I", "ltan:L" (h, on 1 January), "sso" = press "Make sun-synchronous",
// "play" = one Play frame, "close" = close (= park). out[0..8] = dialog exists, visible, day,
// inclination, node drift (deg/day), LTAN today (h), share of the revolution in shadow, beta (deg),
// parked row in window `handle`, and out[9] = 1 (plane disc shown) + 2 (Earth shown) + 4 (both
// arrows shown) + 8 (both cameras orthographic). "ortho:0/1" sets the "Orthographic" box; "plane:0/1"
// sets the "Orbit plane only" box. Returns 1, or 0 with no dialog.
GMTVTK_API int gmtvtk_sunsync_test(void *handle, const char *action, double *out) {
	SunSyncDialog *m = g_sunSync;
	if (!m || !m->dlg) return 0;
	const QString a = QString::fromUtf8(action ? action : "");
	if (a.startsWith("day:")) m->slider->setValue(a.mid(4).toInt());
	else if (a.startsWith("alt:")) m->alt->setValue(a.mid(4).toDouble());
	else if (a.startsWith("incl:")) m->incl->setValue(a.mid(5).toDouble());
	else if (a.startsWith("ltan:")) m->ltan0->setValue(a.mid(5).toDouble());
	else if (a == "sso") {
		for (QPushButton *b : m->dlg->findChildren<QPushButton *>())
			if (b->text() == "Make sun-synchronous") b->click();
	}
	else if (a.startsWith("plane:")) m->planeBox->setChecked(a.mid(6).toInt() != 0);
	else if (a.startsWith("ortho:")) m->orthoBox->setChecked(a.mid(6).toInt() != 0);
	else if (a == "play") m->tick();
	else if (a == "close") m->dlg->close();
	Scene *s = static_cast<Scene *>(handle);
	bool row = false;
	if (sceneAlive(s))
		for (auto &pt : s->parkedTools)
			if (pt.win == m->dlg) row = true;
	if (out) {
		const int d = m->slider->value();
		out[9] = (m->disc->GetVisibility() ? 1 : 0) + (m->earth->GetVisibility() ? 2 : 0) +
		         (m->normalArrow->GetVisibility() && m->sunArrow->GetVisibility() ? 4 : 0) +
		         (m->ren->GetActiveCamera()->GetParallelProjection() &&
		          m->inset->GetActiveCamera()->GetParallelProjection() ? 8 : 0);
		out[0] = 1;
		out[1] = m->dlg->isVisible() ? 1 : 0;
		out[2] = d;
		out[3] = m->incl->value();
		out[4] = ssNodeRate(m->h(), m->incl->value());
		out[5] = m->chart->ltan[size_t(d - 1)];
		out[6] = m->chart->shadow[size_t(d - 1)];
		out[7] = m->beta;
		out[8] = row ? 1 : 0;
	}
	return 1;
}

// The ephemeris of "Solar system" / "Sky viewer" (74_ephem.cpp; tests). `what`: "sun", "moon", "mercury"
// .. "neptune" -> out[0..2] = RA, Dec (deg, mean equator and equinox OF DATE) and distance (AU) at the
// Terrestrial-Time Julian Date `jd`; "moonecl" -> out[0..2] = the Moon's ecliptic longitude, latitude
// (deg, of date) and distance (km); "helio:<body>" (mercury .. neptune, earth, pluto, ceres, eris,
// apophis, halley -- 0 outside their 1900-2100 tables) -> out[0..2] = heliocentric x, y, z (AU, J2000 ecliptic) at
// the TT Julian Date `jd`; "gmst" -> out[0] = GMST (deg) at the UT Julian Date `jd`; "deltat"
// -> out[0] = TT - UT (s) for the decimal year `jd`; "stars" -> out[0..2] = catalogue stars, named stars,
// constellations. Returns 1, or 0 for an unknown `what`.
GMTVTK_API int gmtvtk_ephem_test(const char *what, double jd, double *out) {
	const QString w = QString::fromUtf8(what ? what : "").toLower();
	if (w == "gmst") { out[0] = ephGMST(jd); return 1; }
	if (w == "deltat") { out[0] = ephDeltaT(jd); return 1; }
	if (w == "moonecl") { ephMoon(jd, out[0], out[1], out[2]); return 1; }
	if (w == "helio:apophis") {
		if (!ephApophisSpan(jd)) return 0;
		ephApophisHelio(jd, out);
		return 1;
	}
	if (w == "helio:halley") {
		if (!ephHalleySpan(jd)) return 0;
		ephHalleyHelio(jd, out);
		return 1;
	}
	if (w.startsWith("helio:"))
		for (int p = 0; p < EPH_NPLANETS; ++p)
			if (w.mid(6) == QString(kEphPlanetName[p]).toLower()) {
				ephPlanetHelio(p, jd, out);
				return 1;
			}
	if (w == "stars") {
		const EphCatalog &c = ephCatalog();
		out[0] = double(c.stars.size());
		out[1] = double(c.names.size());
		out[2] = double(c.constellations.size());
		return 1;
	}
	for (int b = 0; b < SKY_NBODIES; ++b)
		if (w == QString(kSkyBodyName[b]).toLower()) {
			double q[3], P[3][3], v[3];
			ephGeocentric(b, jd, q);
			ephPrecession(jd, P);
			for (int i = 0; i < 3; ++i) v[i] = P[i][0] * q[0] + P[i][1] * q[1] + P[i][2] * q[2];
			const double d = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
			out[0] = std::atan2(v[1], v[0]) / kEphRad;
			if (out[0] < 0) out[0] += 360.0;
			out[1] = std::asin(v[2] / d) / kEphRad;
			out[2] = d;
			return 1;
		}
	return 0;
}

// Drive / read the "Solar system" demo (74_solarsys.cpp; tests). `action`: "" = read only, "jd:J" = the
// UT Julian Date J, "scale:N" = the "Distances" pick (3 = Titius-Bode), "names:0/1" = the "Names" box,
// "dwarfs:0/1" = the "Ceres & Eris" box, "apophis:0/1" = the "Apophis" box, "halley:0/1" = the "Halley" box, "panel:0/1" = fold/unfold the right panel (by its button),
// "hover:N" = the cursor on body N's centre (-1 = off the view), "close:N" = a long-lens camera on body N
// from outside its orbit, "png:path" = the view saved as a PNG, "play" = one Play frame, "close" =
// close (= park). out[0..9] = dialog exists, visible, JD (UT), Earth's heliocentric x, y (AU, J2000
// ecliptic), Mars' distance from the Sun (AU), Earth's drawn distance from the Sun (scene units), parked
// row in window `handle`, the "Distances" pick, Earth's drawn x; out[10..15] = names on screen, 1 Ceres
// + 2 Eris + 4 Pluto + 8 Apophis + 16 Halley drawn, right panel shown, hovered body (-1 none), Neptune's drawn distance (scene
// units), Neptune's distance from the Sun (AU). Returns 1, or 0 with no dialog.
GMTVTK_API int gmtvtk_solarsys_test(void *handle, const char *action, double *out) {
	SolarSysDialog *m = g_solarSys;
	if (!m || !m->dlg) return 0;
	const QString a = QString::fromUtf8(action ? action : "");
	if (a.startsWith("jd:")) m->setJD(a.mid(3).toDouble());
	else if (a.startsWith("scale:")) m->scaleBox->setCurrentIndex(a.mid(6).toInt());
	else if (a.startsWith("names:")) m->labelsBox->setChecked(a.mid(6).toInt() != 0);
	else if (a.startsWith("dwarfs:")) m->dwarfBox->setChecked(a.mid(7).toInt() != 0);
	else if (a.startsWith("apophis:")) m->apoBox->setChecked(a.mid(8).toInt() != 0);
	else if (a.startsWith("halley:")) m->halBox->setChecked(a.mid(7).toInt() != 0);
	else if (a == "top") m->frame(m->outerAU(), true);
	else if (a == "all") m->frame(m->outerAU(), false);
	else if (a.startsWith("orbits:")) m->orbitsBox->setChecked(a.mid(7).toInt() != 0);
	else if (a.startsWith("panel:")) {
		if ((a.mid(6).toInt() != 0) != m->side->isVisible()) m->sideBtn->click();
	}
	else if (a.startsWith("close:")) {
		// The camera on body N, from outside its orbit looking sunwards, slightly above the plane.
		const int p = std::clamp(a.mid(6).toInt(), 0, kSolN - 1);
		const double R = m->bodyR(p), *c = m->pos[p];
		const double r = std::hypot(c[0], c[1]);
		vtkCamera *cam = m->ren->GetActiveCamera();
		cam->SetFocalPoint(c[0], c[1], c[2]);
		// From far outside, through a long lens: the clipping range then spans the whole system, as in the
		// demo's own wide views, while the body still fills a third of the picture.
		cam->SetPosition(c[0] + 150.0 * c[0] / r, c[1] + 150.0 * c[1] / r, c[2] + 15.0);
		cam->SetViewUp(0, 0, 1);
		cam->SetViewAngle(2.0 * std::atan(3.0 * R / 150.0) / kEphRad);
		m->ren->ResetCameraClippingRange();
		m->view->renderWindow()->Render();
	}
	else if (a.startsWith("png:")) {
		m->view->renderWindow()->Render();
		vtkNew<vtkWindowToImageFilter> w2i;
		w2i->SetInput(m->view->renderWindow());
		w2i->ReadFrontBufferOff();
		w2i->Update();
		vtkNew<vtkPNGWriter> wr;
		wr->SetFileName(a.mid(4).toUtf8().constData());
		wr->SetInputConnection(w2i->GetOutputPort());
		wr->Write();
	}
	else if (a.startsWith("hover:")) {
		// The cursor put on body N's centre (widget coordinates), or off the view with "hover:-1".
		const int p = a.mid(6).toInt();
		if (p < 0 || p >= kSolN) m->hover(QPoint(), false);
		else {
			double d[3];
			m->ren->SetWorldPoint(m->pos[p][0], m->pos[p][1], m->pos[p][2], 1.0);
			m->ren->WorldToDisplay();
			m->ren->GetDisplayPoint(d);
			const double r = m->view->devicePixelRatioF();
			const int H = m->view->renderWindow()->GetSize()[1];
			m->hover(QPoint(int(std::lround(d[0] / r)), int(std::lround((H - d[1]) / r))), true);
		}
	}
	else if (a == "play") m->tick();
	else if (a == "close") m->dlg->close();
	Scene *s = static_cast<Scene *>(handle);
	bool row = false;
	if (sceneAlive(s))
		for (auto &pt : s->parkedTools)
			if (pt.win == m->dlg) row = true;
	if (out) {
		int nLbl = 0;
		for (auto &l : m->label) nLbl += l->GetVisibility() ? 1 : 0;
		out[10] = nLbl;
		out[11] = (m->planet[EPH_CERES]->GetVisibility() ? 1 : 0) + (m->planet[EPH_ERIS]->GetVisibility() ? 2 : 0) +
		          (m->planet[EPH_PLUTO]->GetVisibility() ? 4 : 0) + (m->planet[kSolApo]->GetVisibility() ? 8 : 0) +
		          (m->planet[kSolHal]->GetVisibility() ? 16 : 0);
		out[12] = m->side->isVisible() ? 1 : 0;
		out[13] = m->hovered;
		out[14] = std::sqrt(m->pos[EPH_NEPTUNE][0] * m->pos[EPH_NEPTUNE][0] +
		                    m->pos[EPH_NEPTUNE][1] * m->pos[EPH_NEPTUNE][1] +
		                    m->pos[EPH_NEPTUNE][2] * m->pos[EPH_NEPTUNE][2]);
		out[15] = std::sqrt(m->helio[EPH_NEPTUNE][0] * m->helio[EPH_NEPTUNE][0] +
		                    m->helio[EPH_NEPTUNE][1] * m->helio[EPH_NEPTUNE][1] +
		                    m->helio[EPH_NEPTUNE][2] * m->helio[EPH_NEPTUNE][2]);
		out[0] = 1;
		out[1] = m->dlg->isVisible() ? 1 : 0;
		out[2] = m->jd;
		out[3] = m->helio[EPH_EMB][0];
		out[4] = m->helio[EPH_EMB][1];
		out[5] = std::sqrt(m->helio[EPH_MARS][0] * m->helio[EPH_MARS][0] + m->helio[EPH_MARS][1] * m->helio[EPH_MARS][1] +
		                   m->helio[EPH_MARS][2] * m->helio[EPH_MARS][2]);
		out[6] = std::sqrt(m->pos[EPH_EMB][0] * m->pos[EPH_EMB][0] + m->pos[EPH_EMB][1] * m->pos[EPH_EMB][1] +
		                   m->pos[EPH_EMB][2] * m->pos[EPH_EMB][2]);
		out[7] = row ? 1 : 0;
		out[8] = m->scaleBox->currentIndex();
		out[9] = m->pos[EPH_EMB][0];
	}
	return 1;
}

// The eclipse search of "Earth-Moon system" (74_eclipse.cpp; tests): every eclipse with greatest eclipse
// between the UT Julian Dates jd0 and jd1, up to `max` rows of 5 doubles in `out`: UT Julian Date,
// 1 solar / 0 lunar, kind (solar 0 partial 1 annular 2 total; lunar 0 penumbral 1 partial 2 total),
// gamma (Earth radii, + north), magnitude (lunar: umbral, penumbral for kind 0). Returns the count found.
GMTVTK_API int gmtvtk_eclipse_search_test(double jd0, double jd1, double *out, int max) {
	const std::vector<EclEvent> ev = eclSearch(jd0, jd1);
	for (int i = 0; i < int(ev.size()) && i < max; ++i) {
		out[5 * i] = ev[size_t(i)].jdUT;
		out[5 * i + 1] = ev[size_t(i)].solar ? 1 : 0;
		out[5 * i + 2] = ev[size_t(i)].kind;
		out[5 * i + 3] = ev[size_t(i)].gamma;
		out[5 * i + 4] = ev[size_t(i)].mag;
	}
	return int(ev.size());
}

// Drive / read the "Earth-Moon system" demo (74_eclipse.cpp; tests). `action`: "" = read only, "jd:J" =
// the UT Julian Date J, "next" / "prev" = the eclipse buttons, "animate" = click "Animate eclipse" (READ
// mode "anim": out[0..4] = its first and last contacts as UT JDs, still running 1/0, track frames,
// frames with umbra limits, points of the penumbra's limits), "row:N" = click list row N, "solar:0/1",
// "lunar:0/1", "pen:0/1" = the list filters, "cam:N" = camera mode, "panel:0/1" = fold the panel,
// "play", "close" (= park), "png:path" = the view saved as a PNG. out[0..11] = dialog exists, visible,
// JD (UT), list rows, events found, share of the Moon's sunward half in the Earth's umbra, largest share
// of the Sun hidden on the Earth, Moon's sunward-half share of skin vertices that are dark (night
// skin), camera mode, parked row in window `handle`, panel shown, current list row. The info panel's
// text goes to `text` (up to `ntext` bytes) when not null. Returns 1, or 0 with no dialog.
// "slider:V" = drag the time slider to V minutes, "place:LAT,LON" = type a place into the lat/lon boxes.
// Two READ modes replace out[0..11] (and `text`): "moon" = the "Moon from a place" panel -- lit fraction,
// bright limb x/y on screen (y down), altitude, azimuth, age (d), elongation, next rise, next set, next
// new, next full (UT JDs), above the horizon (1/0); its text goes to `text`. "camera" = the camera's
// position (0..2) and focal point (3..5), the slider's centre JD (6) and value (7), the place's latitude
// (8), longitude (9) and city row (10), the points of the solar eclipse's umbra edge + 1000 x those of
// its penumbra edge on the Earth (11), the place's name to `text`. "placerow:N" = pick city row N (0 = typed lat/lon).
GMTVTK_API void gmtvtk_set_whereami_callback(JuliaWhereamiFn fn) {
	g_juliaWhereami = fn;
}

GMTVTK_API int gmtvtk_eclipse_test(void *handle, const char *action, double *out, char *text, int ntext) {
	EclipseDialog *m = g_eclipse;
	if (!m || !m->dlg) return 0;
	const QString a = QString::fromUtf8(action ? action : "");
	if (a == "anim") {                                      // "Animate eclipse": first, last contact, running
		if (out) {
			for (int i = 0; i < 12; ++i) out[i] = 0.0;
			out[0] = m->animBegin;
			out[1] = m->animFinish;
			out[2] = m->animEnd > 0.0 ? 1.0 : 0.0;
			out[3] = double(m->trC.size());                    // the track: frames, and those with umbra limits
			auto valid = [](const std::vector<std::array<double, 3>> &v) {
				return double(std::count_if(v.begin(), v.end(), [](const std::array<double, 3> &p) { return !std::isnan(p[0]); }));
			};
			out[4] = valid(m->trN);
			out[5] = valid(m->trPN) + valid(m->trPS);          // the penumbra's limits
		}
		return 1;
	}
	if (a == "moon" || a == "camera") {
		if (out) {
			for (int i = 0; i < 12; ++i) out[i] = 0.0;
			if (a == "moon") {
				const double v[12] = {m->phase->illum, m->phase->bx, m->phase->by, m->mAlt, m->mAz, m->mAge,
				                      m->mElong, m->mRise, m->mSet, m->mNew, m->mFull, m->phase->up ? 1.0 : 0.0};
				for (int i = 0; i < 12; ++i) out[i] = v[i];
			}
			else {
				vtkCamera *cam = m->ren->GetActiveCamera();
				cam->GetPosition(out);
				cam->GetFocalPoint(out + 3);
				out[6] = m->sliderMid;
				out[7] = m->slider->value();
				out[8] = m->lat->value();
				out[9] = m->lon->value();
				out[10] = m->place->currentIndex();
				out[11] = m->edgePD[0]->GetNumberOfPoints() + 1000.0 * m->edgePD[1]->GetNumberOfPoints();
			}
		}
		if (text && ntext > 0) {
			const QByteArray t = (a == "moon" ? m->moonInfo->text() : m->place->currentText()).toUtf8();
			const int n = std::min(int(t.size()), ntext - 1);
			std::memcpy(text, t.constData(), size_t(n));
			text[n] = 0;
		}
		return 1;
	}
	if (a.startsWith("jd:")) m->setJD(a.mid(3).toDouble());
	else if (a.startsWith("slider:")) m->slider->setValue(a.mid(7).toInt());   // what a drag does
	else if (a.startsWith("placerow:")) m->place->setCurrentIndex(a.mid(9).toInt());
	else if (a.startsWith("place:")) {
		const QStringList p = a.mid(6).split(',');
		if (p.size() == 2) {
			m->lat->setValue(p[0].toDouble());                 // what typing in the boxes does
			m->lon->setValue(p[1].toDouble());
		}
	}
	else if (a == "next") m->stepEvent(1);
	else if (a == "prev") m->stepEvent(-1);
	else if (a == "animate") m->animBtn->click();
	else if (a.startsWith("row:")) {
		const int r = a.mid(4).toInt();
		if (r >= 0 && r < m->list->count()) {
			m->list->setCurrentRow(r);
			m->gotoEvent(m->list->item(r)->data(Qt::UserRole).toInt());   // what the row's click does
		}
	}
	else if (a.startsWith("solar:")) m->solarBox->setChecked(a.mid(6).toInt() != 0);
	else if (a.startsWith("lunar:")) m->lunarBox->setChecked(a.mid(6).toInt() != 0);
	else if (a.startsWith("pen:")) m->penBox->setChecked(a.mid(4).toInt() != 0);
	else if (a.startsWith("cam:")) {
		m->camMode = std::clamp(a.mid(4).toInt(), 0, 3);
		if (m->camMode == 0) m->overview();
		else m->applyCamera();
	}
	else if (a.startsWith("panel:")) {
		if ((a.mid(6).toInt() != 0) != m->side->isVisible()) m->sideBtn->click();
	}
	else if (a.startsWith("png:")) {
		m->view->renderWindow()->Render();
		vtkNew<vtkWindowToImageFilter> w2i;
		w2i->SetInput(m->view->renderWindow());
		w2i->ReadFrontBufferOff();
		w2i->Update();
		vtkNew<vtkPNGWriter> wr;
		wr->SetFileName(a.mid(4).toUtf8().constData());
		wr->SetInputConnection(w2i->GetOutputPort());
		wr->Write();
	}
	else if (a == "play") m->tick();
	else if (a == "close") m->dlg->close();
	Scene *s = static_cast<Scene *>(handle);
	bool row = false;
	if (sceneAlive(s))
		for (auto &pt : s->parkedTools)
			if (pt.win == m->dlg) row = true;
	if (out) {
		// Night on the Moon: the share of its skin vertices facing away from the Sun that are darkened.
		double sd[3];
		for (int i = 0; i < 3; ++i) sd[i] = m->S[i] - m->M[i];
		vtkMath::Normalize(sd);
		int nNight = 0, nDark = 0;
		vtkPoints *pts = m->skin[1].pd->GetPoints();
		for (vtkIdType v = 0; v < pts->GetNumberOfPoints(); ++v) {
			double p[3];
			pts->GetPoint(v, p);
			if (eclDot(p, sd) >= 0.0) continue;
			++nNight;
			unsigned char c[4];
			m->skin[1].rgba->GetTypedTuple(v, c);
			nDark += c[3] > 0 ? 1 : 0;
		}
		out[0] = 1;
		out[1] = m->dlg->isVisible() ? 1 : 0;
		out[2] = m->jd;
		out[3] = m->list->count();
		out[4] = double(m->events.size());
		out[5] = m->moonUmbra;
		out[6] = m->earthShadow;
		out[7] = nNight ? double(nDark) / nNight : 0.0;
		out[8] = m->camMode;
		out[9] = row ? 1 : 0;
		out[10] = m->side->isVisible() ? 1 : 0;
		out[11] = m->list->currentRow();
	}
	if (text && ntext > 0) {
		const QByteArray t = m->info->text().toUtf8();
		const int n = std::min(int(t.size()), ntext - 1);
		std::memcpy(text, t.constData(), size_t(n));
		text[n] = 0;
	}
	return 1;
}

// Drive / read the "Sky viewer" (74_skyview.cpp; tests). `action`: "" = read only, "jd:J" = the UT
// Julian Date J, "lat:L", "lon:L", "place:Name" = pick a city, "mag:M" = the magnitude limit,
// "day:0/1" = the "Daylight" box, "look:B" = look at body B (0 Sun, 1 Moon, 2.. planets), "click:x,y" =
// a click at widget point (x, y) ("click:center" = the view's centre), "play" = one Play frame, "close" = close (= park). out[0..12] = dialog
// exists, visible, JD (UT), stars drawn, Sun altitude, Sun azimuth, Moon altitude, Moon azimuth, parked
// row in window `handle`, gaze altitude, gaze azimuth, the latitude, the Moon's lit share. The text of
// the identify panel goes to `pick` (up to `npick` bytes) when not null. Returns 1, or 0 with no dialog.
GMTVTK_API int gmtvtk_sky_test(void *handle, const char *action, double *out, char *pick, int npick) {
	SkyViewDialog *m = g_skyView;
	if (!m || !m->dlg) return 0;
	const QString a = QString::fromUtf8(action ? action : "");
	if (a.startsWith("jd:")) m->setJD(a.mid(3).toDouble());
	else if (a.startsWith("lat:")) m->lat->setValue(a.mid(4).toDouble());
	else if (a.startsWith("lon:")) m->lon->setValue(a.mid(4).toDouble());
	else if (a.startsWith("place:")) m->place->setCurrentIndex(m->place->findText(a.mid(6)));
	else if (a.startsWith("mag:")) m->magLim->setValue(a.mid(4).toDouble());
	else if (a.startsWith("day:")) m->dayBox->setChecked(a.mid(4).toInt() != 0);
	else if (a.startsWith("look:")) m->lookAt(std::clamp(a.mid(5).toInt(), 0, SKY_NBODIES - 1));
	else if (a == "click:center") m->identify(m->view->rect().center());
	else if (a.startsWith("click:")) {
		const QStringList xy = a.mid(6).split(',');
		if (xy.size() == 2) m->identify(QPoint(xy[0].toInt(), xy[1].toInt()));
	}
	else if (a == "play") m->tick();
	else if (a == "close") m->dlg->close();
	Scene *s = static_cast<Scene *>(handle);
	bool row = false;
	if (sceneAlive(s))
		for (auto &pt : s->parkedTools)
			if (pt.win == m->dlg) row = true;
	if (out) {
		double sa, sz, ma, mz;
		SkyViewDialog::altAz(m->bodyW[SKY_SUN], sa, sz);
		SkyViewDialog::altAz(m->bodyW[SKY_MOON], ma, mz);
		out[0] = 1;
		out[1] = m->dlg->isVisible() ? 1 : 0;
		out[2] = m->jd;
		out[3] = m->nShown;
		out[4] = sa;
		out[5] = sz;
		out[6] = ma;
		out[7] = mz;
		out[8] = row ? 1 : 0;
		out[9] = m->alt;
		out[10] = m->az;
		out[11] = m->lat->value();
		out[12] = m->moonIllum;
	}
	if (pick && npick > 0) {
		const QByteArray t = m->pickLbl->text().toUtf8();
		const int n = std::min(int(t.size()), npick - 1);
		std::memcpy(pick, t.constData(), size_t(n));
		pick[n] = 0;
	}
	return 1;
}

// "Magnetic field lines (3-D)" (69_magfield.cpp): the IGRF streamline tracer and the Earth texture,
// both computed on the Julia side (src/magfield.jl).
GMTVTK_API void gmtvtk_set_magfield_callback(JuliaMagLinesFn linesFn, JuliaMagTexFn texFn) {
	g_juliaMagLines = linesFn;
	g_juliaMagTex   = texFn;
}

// ...and where its two magnetic (dip) poles are for a date — the extremum of |inclination|.
GMTVTK_API void gmtvtk_set_magfield_poles_callback(JuliaMagPolesFn fn) {
	g_juliaMagPoles = fn;
}


// ...and the polar-cap shoreline the 2-D track plot is drawn over (GSHHG, the same dump the
// Geography menu's coastline uses).
GMTVTK_API void gmtvtk_set_magfield_coast_callback(JuliaMagCoastFn fn) {
	g_juliaMagCoast = fn;
}

// ...and the land/sea mask that plot FILLS with (grdlandmask), since a clipped shoreline dump is a
// set of open arcs and cannot be filled as polygons.
GMTVTK_API void gmtvtk_set_magfield_mask_callback(JuliaMagMaskFn fn) {
	g_juliaMagMask = fn;
}

// Build ONE flat "meca" patch (outline + fill) directly, bypassing the shared polyRebuildFill
// triangulator (85_polygon.cpp). That path runs vtkTriangleFilter -> vtkPolygon::Triangulate,
// which assumes a SIMPLE (non-self-intersecting) polygon; patch_meca's equal-area boundary can
// carry a hairline self-crossing right at its start/end seam (several pieces of the boundary all
// meet at the same disk point), which corrupts ear-clipping into a jagged self-crossing fill.
// vtkContourTriangulator is built for exactly this class of ill-conditioned contour input (it's
// the tool used for medical-imaging contour reconstruction, where messy/self-touching contours
// are the norm) and triangulates it correctly. `z0` is a single CONSTANT for the whole patch
// (sampled once at the event's location, or 0 off a grid) — beachball disks are flat schematic
// symbols, never terrain-draped (matches Mirone, which draws them on the flat 2-D map).
//
// `rank` (this patch's 0-based index within the whole gmtvtk_add_meca_h batch) breaks ties
// between PHYSICALLY OVERLAPPING beachballs. A dense catalog routinely has two events' disks
// overlap in world space (their epicentres are closer than the sum of their plotted radii — no
// data-entry error, just real geology plotted at a schematic symbol size); every other filled-
// polygon feature in the app (drawn polygons, slip patches) never overlaps another instance of
// itself, so this never came up before. applyStacking's per-element depth ramp (50_scene.cpp)
// only touches LINE/POINT coincident-topology params for a "vec" stack item, never polygon
// params — so every meca fill was left at the SAME fixed offset, and two overlapping fills had
// no consistent front/back order: the GPU rasterizer's tie-break is whatever triangle happens to
// win per-pixel, which is why the render looked shredded/random at overlaps, not "wrong" per
// mechanism (each mechanism's own geometry was already verified correct in isolation). Fix: give
// every patch (fill AND outline) its OWN small offset step by rank, so patch order — which is
// catalog order, deterministic — always wins ties consistently, the same way applyStacking's
// per-rank ramp does for every other vector element.
// `rings` = ALL the simple closed contours (open form, no duplicated end point; pg.v holds the
// first one for the pick/Scene-Objects plumbing) sharing ONE depth rank — i.e. one event's
// whole dilatational sector set or whole compressive sector set, in ONE actor. Grouping per
// rank instead of one-actor-per-ring matters for real catalogs: a 133-event ISF batch as
// per-ring actors was ~thousands of VTK actors and rendered "horribly slow"; per-rank it is
// ≤2 fill actors + 1 line actor per event. The rings of one rank never overlap (disk sectors),
// so feeding the whole set to vtkContourTriangulator (even-odd across the set = their union)
// triangulates them together correctly in one pass.
static void mecaBuildPatch(Scene *s, Polygon &pg, double z0, int rank, double zStep,
                           const std::vector<std::vector<std::array<double,3>>> &rings) {
	// `rank` is the EVENT index (gmtvtk_add_meca_h passes `evid[p]`, NOT the flat patch index `p`) —
	// every sub-loop and border-ring segment of the SAME event shares one rank, since they never
	// spatially overlap each other by construction and so never need to out-rank one another.
	// (2026-07-05, USER LAW) Every ball's fill is ALWAYS the complete, uncut set of sector triangles
	// — geometric clipping against a neighbour was tried and reverted same day (it bakes the
	// neighbour's PLOT-TIME position into this ball's polydata; dragging the neighbour only moves
	// ITS actor, so the bake goes stale and leaves a permanent "bite" where it used to sit). Cross-
	// ball occlusion is depth-test ONLY, via `rank*zStep` applied as the actor's POSITION (see the
	// SetPosition call below), not baked into the vertex Z — a baked-in-vertex real-Z step (tried and
	// reverted same day) gets multiplied by the actor's own SetScale(xfac,1,zfac*ve): for geographic
	// data `zfac` is ~1/111111 (metres-to-degrees), so a "1.0" bake shrinks to ~9e-6 and is lost to
	// depth-buffer noise regardless of rank — exactly why a lower ball's rim/nodal STROKE kept
	// showing through a higher ball's opaque FILL ("why do I still see nodal lines behind the top
	// beachball"). `SetPosition` is applied in PARENT space AFTER Scale (same trick MecaBall drag
	// already relies on for its X/Y offset), so `zStep` — sized by the caller off a REAL on-screen
	// quantity (batch reference radius), not a raw world-Z unit — survives ANY zfac/VE combination.
	std::vector<std::array<double,3>> ring(pg.v.begin(), pg.v.end() - 1);   // pg.v is closed (front==back)
	for (auto &p : ring) p[2] = z0;

	// Build the outline actor (other code — Scene Objects rows, click-menu targeting, delete paths —
	// expects every polygon's `pg.line` to exist and null-checks it defensively) but NEVER add it to
	// any renderer: a beachball's two parts are each already a SOLID opaque fill (black/white), so
	// their shared boundary IS the visible nodal-plane line — a stroke drawn on top has no visual
	// job here, and its GL_POLYGON_OFFSET_LINE bias is a SEPARATE, not-numerically-comparable state
	// from the fill's GL_POLYGON_OFFSET_FILL bias, so a lower-rank event's own outline kept winning
	// against a higher-rank event's opaque fill and bled through it. An actor that's never added to
	// a renderer can never bleed through anything, while `pg.line`'s default VTK visibility (true)
	// keeps the Scene Objects checkbox state consistent with the (always-visible) fill.
	if (!pg.linePD) pg.linePD = vtkSmartPointer<vtkPolyData>::New();
	std::vector<std::array<double,3>> closed = ring; closed.push_back(ring.front());
	polyFillLine(pg.linePD, closed, false);
	pg.line = polyMakeLineActor(s, pg.linePD, 0.0, 0.0, 0.0);
	pg.line->GetProperty()->SetLineWidth(0.6);

	// Triangulate EVERY ring SEPARATELY and append the triangles (union). Feeding the whole set
	// to ONE vtkContourTriangulator with even-odd across contours was tried and is WRONG here:
	// adjacent same-colour sectors share whole nodal-curve edges (and near-degenerate mechanisms
	// produce slightly overlapping sliver sectors), and even-odd CANCELS coincident/overlapping
	// coverage — a thrust ball's black lens vanished. Per-ring triangulation + append renders
	// the union: double-painted overlap is harmless for one opaque colour.
	const double zl = z0;
	vtkNew<vtkAppendPolyData> app;
	for (const auto &rg : rings) {
		if (rg.size() < 3) continue;
		vtkNew<vtkPoints> pts;
		vtkNew<vtkCellArray> lines;
		for (auto &p : rg) pts->InsertNextPoint(p[0], p[1], zl);
		vtkNew<vtkIdList> ids;
		for (vtkIdType i = 0; i < (vtkIdType)rg.size(); ++i) ids->InsertNextId(i);
		ids->InsertNextId(0);
		lines->InsertNextCell(ids);
		vtkNew<vtkPolyData> contour; contour->SetPoints(pts); contour->SetLines(lines);
		vtkNew<vtkContourTriangulator> tri; tri->SetInputData(contour); tri->Update();
		vtkNew<vtkPolyData> piece; piece->ShallowCopy(tri->GetOutput());
		app->AddInputData(piece);
	}
	app->Update();

	if (!pg.fillPD) pg.fillPD = vtkSmartPointer<vtkPolyData>::New();
	pg.fillPD->ShallowCopy(app->GetOutput());
	vtkNew<vtkPolyDataMapper> map; map->SetInputData(pg.fillPD); map->ScalarVisibilityOff();
	pg.fill = vtkSmartPointer<vtkActor>::New();
	pg.fill->SetMapper(map);
	pg.fill->GetProperty()->SetColor(pg.fillColor[0], pg.fillColor[1], pg.fillColor[2]);
	pg.fill->GetProperty()->SetOpacity(1.0);       // beachballs are ALWAYS fully opaque — never translucent
	pg.fill->GetProperty()->LightingOff();
	pg.fill->GetProperty()->EdgeVisibilityOff();
	pg.fill->GetProperty()->BackfaceCullingOff();
	pg.fill->PickableOff();
	pg.fill->ForceOpaqueOn();     // hard-pin to VTK's opaque render pass, never the translucent/blended one
	pg.line->ForceOpaqueOn();
	pg.fill->SetScale(s->xfac, 1.0, layerZScale(s, pg.veOwner));
	pg.fill->SetPosition(0.0, 0.0, rank * zStep);   // cross-ball depth rank — see comment above
	(s->axesRen ? s->axesRen : s->ren)->AddActor(pg.fill);
}

// One event's stroke set (rim circle + the two nodal-plane curves) as ONE real LINE actor with
// a constant PIXEL width — the beachball's black separating lines must be visible at ANY zoom
// (world-space ribbon quads went sub-pixel and dissolved into dotted noise on small balls, and
// cost ~135 extra actors per event). Cross-event depth ordering is `rank*zStep` via SetPosition
// (AFTER SetScale, immune to zfac/VE) — MUST match mecaBuildPatch's convention exactly, or a
// higher-ranked ball's fill and a lower-ranked ball's own stroke stop comparing consistently.
static void mecaBuildLines(Scene *s, Polygon &pg, double z0, int rank, double zStep, double widthPx,
                           const std::vector<std::vector<std::array<double,3>>> &plines) {
	const double zl = z0;
	vtkNew<vtkPoints> pts;
	vtkNew<vtkCellArray> cells;
	for (const auto &pl : plines) {
		if (pl.size() < 2) continue;
		const vtkIdType base = pts->GetNumberOfPoints();
		for (auto &p : pl) pts->InsertNextPoint(p[0], p[1], zl);
		vtkNew<vtkIdList> ids;
		for (vtkIdType i = 0; i < (vtkIdType)pl.size(); ++i) ids->InsertNextId(base + i);
		cells->InsertNextCell(ids);
	}
	if (!pg.linePD) pg.linePD = vtkSmartPointer<vtkPolyData>::New();
	pg.linePD->SetPoints(pts);
	pg.linePD->SetLines(cells);
	vtkNew<vtkPolyDataMapper> map; map->SetInputData(pg.linePD); map->ScalarVisibilityOff();
	pg.line = vtkSmartPointer<vtkActor>::New();
	pg.line->SetMapper(map);
	pg.line->GetProperty()->SetColor(pg.fillColor[0], pg.fillColor[1], pg.fillColor[2]);
	pg.line->GetProperty()->SetLineWidth((float)std::max(0.5, widthPx));
	pg.line->GetProperty()->LightingOff();
	pg.line->PickableOff();
	pg.line->ForceOpaqueOn();
	pg.line->SetScale(s->xfac, 1.0, layerZScale(s, pg.veOwner));
	pg.line->SetPosition(0.0, 0.0, rank * zStep);   // cross-ball depth rank — MUST match mecaBuildPatch
	(s->axesRen ? s->axesRen : s->ren)->AddActor(pg.line);
}

// Add a flat text label to a window by its handle — the host/import twin of the Text draw tool
// (polyPlaceText, above). Sits on the XY plane at (x,y), rendered in the overlay layer so it is
// never occluded by the relief. Used by Focal mechanisms' "Plot event date" option (and any future
// host-driven label). `size` <= 0 keeps the TextLabel default (18px). Returns 1 if added.
GMTVTK_API int gmtvtk_add_text_h(void *handle, double x, double y, const char *text,
                                 double r, double g, double b, int size) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !text || !text[0]) return 0;
	TextLabel tl;
	tl.pos = { x, y, 0.0 };
	tl.text = text;
	tl.name = "Text " + std::to_string((int)s->texts.size() + 1);
	tl.color[0] = r; tl.color[1] = g; tl.color[2] = b;
	if (size > 0) tl.size = size;
	tl.actor = vtkSmartPointer<vtkBillboardTextActor3D>::New();     // ALWAYS billboard, see TextLabel
	textApplyProps(s, tl);
	(s->axesRen ? s->axesRen : s->ren)->AddActor(tl.actor);
	tl.veOwner = activeOwnerTag(s);
	s->texts.push_back(tl);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Serialize the window's text labels as "x;y;r;g;b;size;group;text\n" lines, one per label. `group`
// is the batch tag (empty for a single user-placed label); the text string comes last so it may
// contain ';' (readers split on the first 7 separators); newlines are flattened to spaces.
// Two-pass like the other serializers (buf=nullptr sizes, second call fills).
//
// `includeGroups` is why ONE function serves two callers instead of two forks: Save Session wants
// only the USER-placed labels (0) because a batch's labels are rebuilt by its owning recipe, while
// the GMT.jl script export wants EVERY label on screen (1) — no recipe redraws them there, and since
// gmtvtk_capture_rect_rgb stopped baking text into the captured pixels, a label this blob omits is a
// label the exported figure loses. Session rebuilds each line via gmtvtk_add_text_h.
// "On screen" is meant literally in mode 1: a HIDDEN label (its row unchecked, or its group's) is not
// on screen, so it is not in the figure. Mode 0 keeps hidden labels — the session must restore them.
GMTVTK_API int gmtvtk_serialize_texts(void *handle, char *buf, int cap, int includeGroups) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[128];
	if (sceneAlive(s)) {
		for (auto &tl : s->texts) {
			// A RULER's distance annotations are never written here for a session (mode 0): they belong to the
			// measurement, and gmtvtk_add_ruler_h re-measures and re-labels it on rebuild. Writing them
			// too would restore each label twice — once as the ruler's, once as a loose "Text N".
			// In mode 1 they ARE written: the figure has no measurement to re-label it, and a visible
			// label the blob omits is a label the figure loses.
			if (tl.ruler && !includeGroups) continue;
			if (!includeGroups && !tl.groupName.empty()) continue;
			if (includeGroups && (!tl.actor || !tl.actor->GetVisibility())) continue;
			snprintf(t, sizeof(t), "%.12g;%.12g;%.6g;%.6g;%.6g;%d;",
			         tl.pos[0], tl.pos[1], tl.color[0], tl.color[1], tl.color[2], tl.size);
			o += t;
			std::string grp = tl.groupName;
			for (char &c : grp) if (c == ';' || c == '\n' || c == '\r') c = ' ';
			o += grp; o += ';';
			std::string txt = tl.text;
			for (char &c : txt) if (c == '\n' || c == '\r') c = ' ';
			o += txt; o += '\n';
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Copy ONE vector element's vertices out of the window, looked up by the SAME label Scene Objects
// shows. Both element families answer here — a drawn Polygon (Scene::polys) and an imported line
// Overlay (Scene::overlays) — because an operation on "a line" must not care which door the line came
// in through (SACRED_LAW: one operation, one function). Drawn polygons are searched first, then
// overlays; the first exact name match wins. Output: one SEGMENT per line, its vertices written "x,y"
// and joined by '|', in TRUE world coordinates (the stored points are true — only the actor carries
// xfac/VE). Two-pass buffer, like every other serializer here: call with buf=nullptr for the length,
// then again with a buffer of that size + 1. Returns 0 when no element carries that name.
GMTVTK_API int gmtvtk_serialize_vector_h(void *handle, const char *name, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[64];
	if (sceneAlive(s) && name && name[0]) {
		const std::string want = name;
		bool done = false;
		for (auto &pg : s->polys) {
			if (pg.name != want) continue;
			for (size_t i = 0; i < pg.v.size(); ++i) {
				snprintf(t, sizeof(t), "%.12g,%.12g", pg.v[i][0], pg.v[i][1]);
				o += t; if (i + 1 < pg.v.size()) o += '|';
			}
			o += '\n';
			done = true;
			break;
		}
		for (auto &ov : s->overlays) {
			if (done) break;
			if (ov.name != want) continue;
			vtkPolyData *pd = ov.baseLine;
			if (!pd) {
				if (vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(ov.actor ? ov.actor->GetMapper() : nullptr))
					pd = m->GetInput();
			}
			vtkPoints *pts = pd ? pd->GetPoints() : nullptr;
			if (!pts) break;
			const vtkIdType np = pts->GetNumberOfPoints();
			// segoff holds nseg+1 start offsets; an overlay stored without them is one single segment.
			std::vector<int> off = ov.segoff;
			if ((int)off.size() < 2) off = { 0, (int)np };
			for (size_t k = 0; k + 1 < off.size(); ++k) {
				const int i0 = off[k], i1 = off[k + 1];
				for (int i = i0; i < i1 && i < (int)np; ++i) {
					double p[3]; pts->GetPoint(i, p);
					snprintf(t, sizeof(t), "%.12g,%.12g", p[0], p[1]);
					o += t; if (i + 1 < i1 && i + 1 < (int)np) o += '|';
				}
				o += '\n';
			}
			done = true;
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// The per-segment INFO text of one named line element — for an imported table that is the segment
// header the file carried ("> 5 EURASIA/NORTH AMERICA FIN\"…\" STG0\"…\"" for a Mirone isochron), which
// is where an isochron keeps its own Euler poles. One segment per output line; empty when the element
// has no info (drawn polygons never do). Two-pass buffer, same as the serializers above.
GMTVTK_API int gmtvtk_vector_info_h(void *handle, const char *name, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	if (sceneAlive(s) && name && name[0]) {
		const std::string want = name;
		for (auto &ov : s->overlays) {
			if (ov.name != want) continue;
			for (auto &t : ov.info) {
				std::string one = t;
				for (char &c : one) if (c == '\n' || c == '\r') c = ' ';
				o += one; o += '\n';
			}
			break;
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Serialize the window's USER-drawn polygons/polylines/rectangles/circles (Save Session) as one line
// each:
//   closed;isRect;lr;lg;lb;lw;lstyle;fr;fg;fb;fop;name;x0,y0,z0|x1,y1,z1|...\n
// Line colour/width are read off the actor (they live there, not on Polygon); fill colour/opacity and
// lineStyle come from the struct. SKIPS faults (isFault), nested-grid rects (nestKind) and slip-model
// patches (groupName) — those are rebuilt by their own recipes, not this generic-polygon blob. `name`
// is sanitized of the delimiters (; | newline). Two-pass buffer. Session rebuilds via gmtvtk_add_poly_full.
GMTVTK_API int gmtvtk_serialize_polys(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[160];
	if (sceneAlive(s)) {
		for (auto &pg : s->polys) {
			if (pg.isFault || pg.nestKind != 0 || !pg.groupName.empty()) continue;
			double lc[3] = { 0, 0, 0 }; double lw = 2.5;
			if (pg.line) { pg.line->GetProperty()->GetColor(lc); lw = pg.line->GetProperty()->GetLineWidth(); }
			// field 7 (lstyle) is reserved 0 — Polygon has no per-line dashed/dotted style (that lives on
			// Overlay). Kept in the format so the reader's fixed 12-field layout is stable.
			snprintf(t, sizeof(t), "%d;%d;%.6g;%.6g;%.6g;%.6g;%d;%.6g;%.6g;%.6g;%.6g;",
			         pg.closed ? 1 : 0, pg.isRect ? 1 : 0, lc[0], lc[1], lc[2], lw, 0,
			         pg.fillColor[0], pg.fillColor[1], pg.fillColor[2], pg.fillOpacity);
			o += t;
			std::string nm = pg.name;
			for (char &c : nm) if (c == ';' || c == '\n' || c == '\r' || c == '|') c = '_';
			o += nm; o += ';';
			for (size_t i = 0; i < pg.v.size(); ++i) {
				snprintf(t, sizeof(t), "%.10g,%.10g,%.10g", pg.v[i][0], pg.v[i][1], pg.v[i][2]);
				o += t; if (i + 1 < pg.v.size()) o += '|';
			}
			o += '\n';
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Can GMT REDRAW this raster layer from its data + CPT alone, or is what the user sees the product of
// something GMT has no equivalent for? Answers as "k=v;" for one layer (`name` empty = the base
// surface):
//   repro=0|1;why=<short reason>;x0=..;x1=..;y0=..;y1=..;
//
// This exists because the alternative is worse than useless: without it the GMT.jl script export
// emitted a PLAIN, unshaded grdimage for a shaded/draped/host-composited surface and put a "shading
// not exported" line in the script header — i.e. it quietly produced a figure that does not look like
// the window, which is the degrade-instead-of-do this project's SACRED_LAW.md opens by forbidding.
// With this, the exporter knows to hand GMT the PIXELS THAT ARE ON SCREEN instead (as a GMTimage,
// draped over the grid for a 3-D view), so the figure is right whether or not GMT can express the
// look. `why` is for the script's own header, so the reader knows which layers are pictures.
//
// The bbox comes back in the same call because the exporter needs the LAYER'S OWN footprint to capture
// it (the base's scene extent, an extra grid's gx0..gy1, an extra image's bx0..by1) and there was no
// other way to ask for it.
GMTVTK_API int gmtvtk_layer_display(void *handle, const char *name, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[128];
	auto kvd = [&](const char *k, double v) { snprintf(t, sizeof(t), "%s=%.12g;", k, v); o += t; };
	if (sceneAlive(s)) {
		const std::string want = (name && name[0]) ? name : std::string();
		const ExtraObj *ex = nullptr;
		if (!want.empty())
			for (const auto &e : s->extras) if (e.name == want) { ex = &e; break; }
		const char *why = nullptr;
		const bool isImageLayer = ex ? ex->isImage : s->imageOnly;
		if (isImageLayer) {
			// An IMAGE actor is rendered LightingOff — flat albedo, the pixels as they are. GMT drawing
			// the same image gives the same picture, so an image is reproducible unless the window is
			// compositing it into something else.
			if      (ex && ex->draped)             why = "draped image texture";
			else if (!s->aquaBaseRGBA.empty())     why = "host-composited Aquamoto image";
		}
		else {
			// A GRID SURFACE. This is the case that matters and the one that was wrong: by DEFAULT the
			// viewer LIGHTS this surface — PBR key + fill light, SSAO, tone mapping — and GMT draws flat
			// CPT colours. Those are not the same picture, so the ordinary, untouched grid window is
			// NOT reproducible and its pixels must be captured. Only `noShade` (View > Illumination's
			// "Remove illumination": no light at all, plain CPT) is what GMT actually draws.
			if      (!s->aquaBaseRGBA.empty())     why = "host-composited Aquamoto image";
			else if (s->drape)                     why = "draped image texture";
			else if (s->useShadows)                why = "cast shadows";
			else if (activeLook(s).useHillshade)        why = activeLook(s).hillGrd ? "baked grdimage hillshade" : "baked Lambert hillshade";
			else if (!s->shadeIn.inten.empty() ||
			         !s->shadeInLand.inten.empty()) why = "external illumination grid";
			else if (s->layerTexW > 0 && activeLook(s).litBake) why = "baked PBR shaded image";
			else if (!activeLook(s).noShade)                  why = "lit 3-D surface (PBR key+fill light)";
		}
		o += "repro="; o += (why ? '0' : '1'); o += ';';
		o += "why="; o += (why ? why : ""); o += ';';
		if (ex) {
			// An extra grid carries gx0..gy1; an image its footprint bx0..by1.
			if (ex->isImage) { kvd("x0", ex->bx0); kvd("x1", ex->bx1); kvd("y0", ex->by0); kvd("y1", ex->by1); }
			else             { kvd("x0", ex->gx0); kvd("x1", ex->gx1); kvd("y0", ex->gy0); kvd("y1", ex->gy1); }
		}
		else { kvd("x0", s->x0); kvd("x1", s->x1); kvd("y0", s->y0); kvd("y1", s->y1); }
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// THE PBR SETTINGS one grid layer is lit with (`name` empty = the base surface), so the GMT.jl export
// can hand GMT the GRID and have `grdimage -I+P` light it — GMT's port of method 7 (gmt_pbr_*,
// gmt_support.c) — instead of a capture of the pixels. Only READS the layer's own LayerShade and the
// renderer's light rig; the same numbers makeReliefLight/reliefLightRig feed applyPBRShade with:
//   az;el;rough;metal;ior;keyi;filli;tone;ao;ssaor;shadow;zscale;xfac;gizi;bake
// `tone/ao/shadow` are method 7's own switches (bakeTone/bakeAO/bakeShadows) when the layer is baked
// with method 7, method 1's passes (useTone/useSSAO/useShadows) otherwise. `ssaor` is in drawn world
// units; `zscale` is the layer's drawn z scale (its normaliser times its own VE), `xfac` the drawn x
// scale, so the host can express both in GMT's own terms. `gizi` is the gizmo light's intensity
// (0 = none): a third light GMT's +P does not have.
GMTVTK_API int gmtvtk_layer_pbr(void *handle, const char *name, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[128];
	auto kvd = [&](const char *k, double v) { snprintf(t, sizeof(t), "%s=%.12g;", k, v); o += t; };
	if (sceneAlive(s)) {
		const std::string want = (name && name[0]) ? name : std::string();
		const ExtraObj *ex = nullptr;
		if (!want.empty())
			for (const auto &e : s->extras) if (e.name == want) { ex = &e; break; }
		const LayerShade &lk = ex ? ex->look : s->look;
		const bool bake = lk.litBake && lk.pbrBake;
		ReliefLight L;
		reliefLightRig(s, lk.ior, L);
		kvd("az", lk.lightAz);         kvd("el", lk.lightEl);
		kvd("rough", lk.roughness);    kvd("metal", lk.metallic);    kvd("ior", lk.ior);
		kvd("keyi", s->lightIntensity); kvd("filli", s->fillIntensity);
		kvd("tone", (bake ? s->bakeTone : s->useTone) ? 1 : 0);
		kvd("ao", (bake ? s->bakeAO : s->useSSAO) ? 1 : 0);
		kvd("ssaor", s->ssaoRadius);
		kvd("shadow", (bake ? s->bakeShadows : s->useShadows) ? 1 : 0);
		kvd("zscale", layerZScale(s, ex ? ex->tag : kAxesOwnerBase));
		kvd("xfac", s->xfac);
		kvd("gizi", L.gizI);
		kvd("bake", bake ? 1 : 0);
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Serialize the window's line/point OVERLAYS (dropped tables, coastlines, imported vectors) as one
// line each:
//   mode;r;g;b;lw;ps;lstyle;stack;visible;filled;group;name;x,y,z|x,y,z>x,y,z|x,y,z\n
// (`filled` = Overlay::filled; a blob written before it existed has 12 fields, see _parse_overlays_blob)
// ';' separates fields, '>' separates SEGMENTS, '|' separates vertices, ',' separates coordinates —
// the same nesting GMT's own multisegment tables use. Geometry comes off `baseLine` in RAW DATA
// coordinates (the VE/x scaling lives on the actor, not in the points), split by the overlay's own
// `segoff`, so what comes out is exactly what went in. Colour/width/point size are read off the
// actor, where the context menu writes them; `stack` is the shared vector pile's draw-order rank, so
// a consumer can reproduce the painter order instead of guessing it, and `visible` lets an unchecked
// row be skipped. `group` is the Scene Objects group tag ("" = a top-level row), so a multi-layer
// import comes back folded under ONE master row instead of as loose rows. `group` and `name` are
// sanitized of the delimiters. Two-pass buffer, like every serializer here.
//
// Written for the GMT.jl script export (gmtscript.jl), which had no way to see a vector layer at all;
// Save Session reads THE SAME blob (`drawn/overlays.txt`) and rebuilds through
// gmtvtk_add_overlay_ex_h — one snapshot of what a window's overlays are, two consumers.
GMTVTK_API int gmtvtk_serialize_overlays(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[160];
	if (sceneAlive(s)) {
		for (auto &ov : s->overlays) {
			if (!ov.baseLine) continue;
			vtkPoints *pts = ov.baseLine->GetPoints();
			if (!pts || pts->GetNumberOfPoints() <= 0) continue;
			double c[3] = { 0, 0, 0 }; double lw = 1.0, ps = 1.0; int vis = 1;
			if (ov.actor) {
				ov.actor->GetProperty()->GetColor(c);
				lw = ov.actor->GetProperty()->GetLineWidth();
				ps = ov.actor->GetProperty()->GetPointSize();
				vis = ov.actor->GetVisibility() ? 1 : 0;
			}
			snprintf(t, sizeof(t), "%d;%.6g;%.6g;%.6g;%.6g;%.6g;%d;%d;%d;%d;",
			         ov.mode, c[0], c[1], c[2], lw, ps, ov.lineStyle, ov.stack, vis, ov.filled ? 1 : 0);
			o += t;
			// Only the FIELD separator and newlines are removed from a name. '|' and '>' are delimiters
			// INSIDE the vertex field, which comes after both names, so a layer called "Quakes M>5" keeps
			// its own name instead of reloading as "Quakes M_5".
			auto clean = [](std::string v) {
				for (char &ch : v) if (ch == ';' || ch == '\n' || ch == '\r') ch = '_';
				return v;
			};
			o += clean(ov.groupName); o += ';';
			o += clean(ov.name);      o += ';';
			// Segments come from `segoff` (nseg+1 offsets). An overlay that never recorded any is one
			// segment spanning every point — the same fallback the line/points toggle uses.
			const vtkIdType np = pts->GetNumberOfPoints();
			std::vector<int> off = ov.segoff;
			if ((int)off.size() < 2) { off.clear(); off.push_back(0); off.push_back((int)np); }
			for (size_t sgi = 0; sgi + 1 < off.size(); ++sgi) {
				if (sgi) o += '>';
				for (int i = off[sgi]; i < off[sgi + 1] && i < (int)np; ++i) {
					double p[3];
					pts->GetPoint(i, p);
					snprintf(t, sizeof(t), "%.10g,%.10g,%.10g", p[0], p[1], p[2]);
					o += t;
					if (i + 1 < off[sgi + 1] && i + 1 < (int)np) o += '|';
				}
			}
			o += '\n';
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Serialize the window's SYMBOL layers (volcanoes, seismicity, cities, tide stations, the Symbols
// draw tool) as one line each:
//   sym;sizePx;filled;r;g;b;er;eg;eb;ew;evis;stack;visible;oneShot;hasScale;hasRGB;hasVec;worldSize;tideGauge;name;<points>\n
// (21 fields; blobs written before virtual tide gauges existed have 20 — no tideGauge — and before
// arrow layers 18 — no hasVec/worldSize either; the reader, _parse_symbols_blob, tells them apart by
// that count.)
// `sym` is the GMT symbol code the layer was built with, so a consumer can ask GMT for the same
// glyph instead of inventing one. Points come from the glyph pipeline's input polydata via
// symInputPD — the accessor that already covers BOTH pipelines (flat vtkGlyph3D and solid3D
// vtkGlyph3DMapper), never `sl.glyph` directly, which would silently skip every sphere/cube layer.
// Same field/vertex delimiters and two-pass buffer as the serializers above.
//
// A point is "x,y,z", and carries its PER-POINT size scale and/or colour when the layer has them —
// "x,y,z,scale", "x,y,z,r,g,b" or "x,y,z,scale,r,g,b" (then ",u,v" on an arrow layer), said once per
// layer by the `hasScale`/`hasRGB`/`hasVec`
// flags so the reader knows the token width without guessing. Those two arrays ("symScale" active
// scalars, "symRGB" named array — addSymbols, 50_scene.cpp) are what makes a seismicity layer scale
// with magnitude and colour with depth; a snapshot without them restores the catalog as uniform dots,
// which is why they are here and not "metadata". `oneShot` marks a Symbols-draw-tool point (whole-
// layer drag) so a rebuilt layer keeps that behaviour instead of becoming a batch layer.
GMTVTK_API int gmtvtk_serialize_symbols(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[160];
	if (sceneAlive(s)) {
		for (auto &sl : s->symbols) {
			vtkPolyData *pd = symInputPD(sl);
			if (!pd || !pd->GetPoints() || pd->GetPoints()->GetNumberOfPoints() <= 0) continue;
			// FILL is the actor colour, EDGE is its EdgeColor/EdgeVisibility/LineWidth — the pair
			// symLayerBuild writes (50_scene.cpp). Reading the fill twice and calling it an outline
			// would export every black-edged yellow triangle with a yellow edge.
			double c[3] = { 0, 0, 0 }, e[3] = { 0, 0, 0 }; double ew = 1.0; int vis = 1, evis = 0;
			if (sl.actor) {
				sl.actor->GetProperty()->GetColor(c);
				sl.actor->GetProperty()->GetEdgeColor(e);
				ew   = sl.actor->GetProperty()->GetLineWidth();
				evis = sl.actor->GetProperty()->GetEdgeVisibility() ? 1 : 0;
				vis  = sl.actor->GetVisibility() ? 1 : 0;
			}
			// Per-point size scale / colour, if this layer was built with them (addSymbols' sizeScale /
			// ptRGB). "symScale" is the ACTIVE scalars, "symRGB" a named array — same names, read back.
			vtkDataArray *scArr = pd->GetPointData() ? pd->GetPointData()->GetScalars() : nullptr;
			if (scArr && scArr->GetNumberOfComponents() != 1) scArr = nullptr;
			vtkUnsignedCharArray *rgbArr = pd->GetPointData()
				? vtkUnsignedCharArray::SafeDownCast(pd->GetPointData()->GetArray("symRGB")) : nullptr;
			if (rgbArr && rgbArr->GetNumberOfComponents() != 3) rgbArr = nullptr;
			// An ARROW layer also carries each point's (east, north) vector and its world length —
			// without them a restored field would come back as arrows pointing nowhere, at no size.
			const bool hasVec = (sl.uvOrig.size() == (size_t)pd->GetPoints()->GetNumberOfPoints() * 2);
			snprintf(t, sizeof(t), "%s;%.6g;%d;%.6g;%.6g;%.6g;%.6g;%.6g;%.6g;%.6g;%d;%d;%d;%d;%d;%d;%d;%.10g;%d;",
			         sl.sym.c_str(), sl.sizePx, sl.filled ? 1 : 0, c[0], c[1], c[2],
			         e[0], e[1], e[2], ew, evis, sl.stack, vis, sl.oneShot ? 1 : 0,
			         scArr ? 1 : 0, rgbArr ? 1 : 0, hasVec ? 1 : 0, sl.worldSize, sl.tideGauge ? 1 : 0);
			o += t;
			std::string nm = sl.name;      // ';' only — see the overlay serializer's `clean` above
			for (char &ch : nm) if (ch == ';' || ch == '\n' || ch == '\r') ch = '_';
			o += nm; o += ';';
			// NOTE the coordinates leave here EXACTLY as the polydata holds them, which for a symbol
			// layer means x is BAKED (`addSymbols`: `xyz[3i] * s->xfac`, because the actor scales only
			// z — see applyVE's "x already baked into the points"). Un-baking is done by the CONSUMER
			// (`_symbol_layer`, gmtscript.jl) through `gmtvtk_get_xfac`, so it happens in exactly one
			// place; correcting it here as well would divide x twice.
			vtkPoints *pts = pd->GetPoints();
			const vtkIdType np = pts->GetNumberOfPoints();
			for (vtkIdType i = 0; i < np; ++i) {
				double p[3];
				pts->GetPoint(i, p);
				snprintf(t, sizeof(t), "%.10g,%.10g,%.10g", p[0], p[1], p[2]);
				o += t;
				if (scArr && i < scArr->GetNumberOfTuples()) {
					snprintf(t, sizeof(t), ",%.6g", scArr->GetComponent(i, 0));
					o += t;
				}
				if (rgbArr && i < rgbArr->GetNumberOfTuples()) {
					unsigned char rgb[3] = { 0, 0, 0 };
					rgbArr->GetTypedTuple(i, rgb);
					snprintf(t, sizeof(t), ",%d,%d,%d", (int)rgb[0], (int)rgb[1], (int)rgb[2]);
					o += t;
				}
				if (hasVec) {
					snprintf(t, sizeof(t), ",%.10g,%.10g", sl.uvOrig[(size_t)i*2], sl.uvOrig[(size_t)i*2+1]);
					o += t;
				}
				if (i + 1 < np) o += '|';
			}
			o += '\n';
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Rebuild one polygon from a saved session (the inverse of gmtvtk_serialize_polys). `xyz` = npts
// (x,y,z) triples (the stored ring, closing duplicate included for closed shapes). Builds the line +
// fill exactly as the draw tool would (polyRebuildLine reads fillColor/fillOpacity from the struct),
// then stamps the saved outline colour/width onto the actor. lineStyle is stored but not re-applied
// yet (rebuilt polys are solid). Returns the new polygon's index, or -1.
// `groupName` (may be null/empty) tags the new polygon into a Scene Objects GROUP: every polygon
// sharing it folds under ONE collapsible row whose checkbox cascades to all of them, and the whole
// group is removable by tag through gmtvtk_remove_polys_h. That is what a tool producing SEVERAL
// polygons in one action needs (Geography > Sun and terminators paints one night side per
// terminator) — the same grouping the slip-model patches already ride on, not a second mechanism.
// An empty group is the old behaviour exactly: one loose top-level row, as a drawn polygon gets.
GMTVTK_API int gmtvtk_add_poly_full(void *handle, const double *xyz, int npts, int closed, int isRect,
                                    double lr, double lg, double lb, double lw, int lstyle,
                                    double fr, double fg, double fb, double fop, const char *name,
                                    const char *groupName) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xyz || npts <= 0) return -1;
	Polygon pg;
	pg.closed = closed != 0; pg.isRect = isRect != 0;
	pg.name = (name && name[0]) ? name : "polygon";
	pg.groupName = (groupName && groupName[0]) ? groupName : "";
	(void)lstyle;                                   // reserved (Polygon has no dashed/dotted style)
	pg.fillColor[0] = fr; pg.fillColor[1] = fg; pg.fillColor[2] = fb; pg.fillOpacity = fop;
	// NO Z IN THE DATA -> NO Z COLUMN. Asked of the z's, same as the overlay door (50_scene.cpp): a
	// 2-column source (a satellite swath, a night side) can only arrive here with the 0 filler.
	pg.zIsPlaceholder = true;
	for (int i = 0; i < npts; ++i) {
		pg.v.push_back({ xyz[3*i], xyz[3*i+1], xyz[3*i+2] });
		if (xyz[3*i+2] != 0.0) pg.zIsPlaceholder = false;
	}
	polyRebuildLine(s, pg);
	if (pg.line) { pg.line->GetProperty()->SetColor(lr, lg, lb); pg.line->GetProperty()->SetLineWidth(lw); }
	pg.stack = s->vecSeq++;
	pg.veOwner = activeOwnerTag(s);
	s->polys.push_back(pg);
	applyVectorStacking(s);       // ALWAYS: it is what puts a vector on the overlay layer and off the
	                              // raster's depth — a polygon that skipped it would z-fight the globe.
	// FROZEN (Scene::objFrozen): the caller is adding many of these in a row and is driving its own
	// redraws, so the tree rebuild and the render wait for the thaw. Those two are what made an
	// animated swath stutter — a whole panel rebuilt and a whole scene redrawn per polygon.
	if (!s->objFrozen) {
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	}
	return (int)s->polys.size() - 1;
}

// Remove every polygon tagged `groupName` — the polygon twin of gmtvtk_remove_overlay_group_h and
// gmtvtk_remove_symbols_h, and like both of them a thin call on the ONE shared group deleter
// (sceneDeleteGroup, 50_scene.cpp), never a hand-rolled erase loop. A tool whose re-run must REPLACE
// what it painted (the solar night sides) removes its group first and adds it again. Returns 1 if
// the handle was alive; removing a group that is not there is a no-op.
// Declare that `child` -- an overlay/polygon GROUP name, or a SYMBOL LAYER name -- belongs to the
// plot called `master`: its Scene Objects row is then parented to ONE collapsed master handle
// instead of standing loose beside its siblings (SACRED_LAW.md, Scene Objects registration law:
// one import/plot producing more than one element hangs under ONE master group named for its
// source). A tool calls this once per child before it plots. `master` empty -> drop the declaration.
// The master row is created only while at least one of its members is on screen, and its own Remove
// deletes every declared member.
GMTVTK_API int gmtvtk_set_group_master_h(void *handle, const char *child, const char *master) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !child || !child[0]) return 0;
	if (master && master[0]) s->groupMaster[std::string(child)] = std::string(master);
	else                     s->groupMaster.erase(std::string(child));
	rebuildSceneObjects(s);
	return 1;
}

// The same declaration for a GRID `child` (a tool delivering many grids from one run — the HLS time
// series, one per date): its group hangs under `master`, whose own menu offers one colour palette for
// all its grids and Remove all (gridGroupMenu, 50_scene.cpp). The master is OPENED, so a new grid
// declared under it is revealed in Scene Objects (derived-variable display law); the user may fold it.
GMTVTK_API int gmtvtk_set_grid_group_h(void *handle, const char *child, const char *master) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !child || !child[0]) return 0;
	if (master && master[0]) {
		s->groupMaster[std::string(child)] = std::string(master);
		s->objExpanded.insert(std::string(master));
	}
	else
		s->groupMaster.erase(std::string(child));
	rebuildSceneObjects(s);
	return 1;
}

// The cube dock's "Save as 3-D netCDF…" button: offered only when the cube the dock drives is NOT
// already a 3-D netCDF (a band stack, a multi-band GeoTIFF). The host decides, from the cube's source.
GMTVTK_API void gmtvtk_cube_dock_saveable_h(void *handle, int saveable) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->cubeDlg) return;
	if (auto *b = s->cubeDlg->findChild<QPushButton *>("saveCubeBtn")) b->setVisible(saveable != 0);
}

GMTVTK_API int gmtvtk_remove_polys_h(void *handle, const char *groupName) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !groupName || !*groupName) return 0;
	sceneDeleteGroup(s, { GroupChild(GroupChild::Polygons, std::string(groupName)) });
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);   // see gmtvtk_add_meca_h
	return 1;
}

// Serialize the window's fault traces AND slip-model patches (Save Session) — the two Polygon kinds
// the generic gmtvtk_serialize_polys skips. Two record shapes, tagged by the first field:
//   F;slip;rake;strike;dip;width;depthTop;geog;name;x0,y0|x1,y1|...        (a Draw/Import fault trace)
//   S;group;slip;rake;strike;dip;depthTop;length;width;seg;fr,fg,fb;x,y|…  (one slip-model patch)
// Unknown numeric geometry is written by %g as "nan" (the reader turns it back into NaN). Slip-patch
// vertices drop the closing duplicate (the rebuild re-closes each ring). `geog` (whole-scene proxy =
// hasCRS) selects the fault plane's geodesic vs cartesian down-dip walk on rebuild. Session rebuilds
// faults via gmtvtk_add_fault_geom_h/_h and slip groups via gmtvtk_add_slip_patches_h. Two-pass buffer.
GMTVTK_API int gmtvtk_serialize_faults(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[256];
	if (sceneAlive(s)) {
		const int geog = s->hasCRS() ? 1 : 0;
		for (auto &pg : s->polys) {
			if (pg.isFault) {
				std::string nm = pg.name;
				for (char &c : nm) if (c == ';' || c == '\n' || c == '\r' || c == '|') c = '_';
				snprintf(t, sizeof(t), "F;%.10g;%.10g;%.10g;%.10g;%.10g;%.10g;%d;",
				         pg.faultSlip, pg.faultRake, pg.faultStrike, pg.faultDip, pg.faultWidth, pg.faultDepthTop, geog);
				o += t; o += nm; o += ';';
				for (size_t i = 0; i < pg.v.size(); ++i) {
					snprintf(t, sizeof(t), "%.10g,%.10g", pg.v[i][0], pg.v[i][1]);
					o += t; if (i + 1 < pg.v.size()) o += '|';
				}
				o += '\n';
			}
			else if (pg.isSlip) {
				std::string grp = pg.groupName;
				for (char &c : grp) if (c == ';' || c == '\n' || c == '\r' || c == '|') c = '_';
				snprintf(t, sizeof(t), "S;%s;%.10g;%.10g;%.10g;%.10g;%.10g;%.10g;%.10g;%d;%.6g,%.6g,%.6g;",
				         grp.c_str(), pg.faultSlip, pg.faultRake, pg.faultStrike, pg.faultDip, pg.faultDepthTop,
				         pg.faultLength, pg.faultWidth, pg.slipSeg, pg.fillColor[0], pg.fillColor[1], pg.fillColor[2]);
				o += t;
				size_t nv = pg.v.size();
				if (nv >= 2 && pg.v.front() == pg.v.back()) --nv;   // drop closing dup (rebuild re-closes)
				for (size_t i = 0; i < nv; ++i) {
					snprintf(t, sizeof(t), "%.10g,%.10g", pg.v[i][0], pg.v[i][1]);
					o += t; if (i + 1 < nv) o += '|';
				}
				o += '\n';
			}
			// The fault's 3-D DIPPING PLANE, as the geometry that is actually on screen:
			//   P;name;x,y,z|x,y,z|...
			// A consumer that needs the plane (the GMT.jl script export, gmtscript.jl) must not
			// re-walk strike/dip/width down-dip in its own language — that walk is geodesic, lives in
			// updateFaultPlane, and a second copy of it is the fork SACRED_LAW.md forbids. So the
			// quad is READ OFF the actor that already holds it. A new tag: the session's reader
			// dispatches on F/S/N and ignores anything else, so this is additive.
			if (pg.isFault) {
				vtkActor *pl = pg.faultPlane3D ? pg.faultPlane3D.Get() : pg.faultPlane.Get();
				vtkPolyData *ppd = pl ? vtkPolyData::SafeDownCast(pl->GetMapper() ? pl->GetMapper()->GetInput() : nullptr) : nullptr;
				if (ppd && ppd->GetPoints() && ppd->GetPoints()->GetNumberOfPoints() >= 3) {
					std::string nm = pg.name;
					for (char &c : nm) if (c == ';' || c == '\n' || c == '\r' || c == '|') c = '_';
					o += "P;"; o += nm; o += ';';
					vtkPoints *pp = ppd->GetPoints();
					const vtkIdType np = pp->GetNumberOfPoints();
					for (vtkIdType i = 0; i < np; ++i) {
						double q[3];
						pp->GetPoint(i, q);
						snprintf(t, sizeof(t), "%.10g,%.10g,%.10g", q[0], q[1], q[2]);
						o += t; if (i + 1 < np) o += '|';
					}
					o += '\n';
				}
			}
			// (was the `else` tail of the F/S chain above; the P block broke the chain, so the
			// mutual exclusion is spelled out to keep the emitted set byte-identical)
			if (!pg.isFault && !pg.isSlip && pg.nestKind == 1) {   // "Nested grids" (tsunami) rectangle — its own quantization params
				std::string nm = pg.name;
				for (char &c : nm) if (c == ';' || c == '\n' || c == '\r' || c == '|') c = '_';
				snprintf(t, sizeof(t), "N;%.12g;%.12g;%d;", pg.nestXi, pg.nestYi, pg.nestReg);
				o += t; o += nm; o += ';';
				for (size_t i = 0; i < pg.v.size(); ++i) {
					snprintf(t, sizeof(t), "%.12g,%.12g", pg.v[i][0], pg.v[i][1]);
					o += t; if (i + 1 < pg.v.size()) o += '|';
				}
				o += '\n';
			}
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Serialize the window's RULER measurements (Save Session) as one line each:
//   id;x,y,z|x,y,z|…\n
// Only the clicked vertices travel. The leg lengths, their unit and the annotation text are NOT
// stored on purpose: they are a MEASUREMENT under the Preferences in force (Ruler::prefSig), and
// rulerRebuild re-measures whenever that signature differs — so a session reopened with a different
// Dist/Azim type or distance unit shows correct numbers instead of stale ones relabelled. Two-pass
// buffer like every serializer here; session rebuilds each line via gmtvtk_add_ruler_h.
GMTVTK_API int gmtvtk_serialize_rulers(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	std::string o;
	char t[96];
	if (sceneAlive(s)) {
		for (auto &r : s->rulers) {
			if (r.verts.size() < 2) continue;               // a half-drawn one is not a measurement yet
			snprintf(t, sizeof(t), "%d;", r.id);
			o += t;
			for (size_t i = 0; i < r.verts.size(); ++i) {
				snprintf(t, sizeof(t), "%.10g,%.10g,%.10g", r.verts[i][0], r.verts[i][1], r.verts[i][2]);
				o += t; if (i + 1 < r.verts.size()) o += '|';
			}
			o += '\n';
		}
	}
	const int n = (int)o.size();
	if (buf && cap > 0) { int c = (n < cap - 1) ? n : cap - 1; memcpy(buf, o.data(), c); buf[c] = '\0'; }
	return n;
}

// Rebuild ONE ruler measurement from a saved session (the inverse of gmtvtk_serialize_rulers). `xyz`
// = npts (x,y,z) triples, the clicked vertices.
//
// It goes through the SAME rulerBegin / rulerRebuild / rulerFinish the draw tool uses, so a restored
// measurement is the same kind of object as a drawn one — its own Scene Objects group, its own track
// actor, its own draggable per-leg labels, its own Remove (SACRED_LAW: one operation, one function).
// The legs are measured HERE, now, under the current Preferences; nothing about the numbers is
// restored from the file. Returns 1 on success, 0 if the handle is dead or fewer than 2 vertices.
GMTVTK_API int gmtvtk_add_ruler_h(void *handle, const double *xyz, int npts) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xyz || npts < 2) return 0;
	rulerBegin(s);                                        // closes any half-drawn one, opens a new id
	if (s->rulerActive < 0) return 0;
	Ruler &r = s->rulers[s->rulerActive];
	for (int i = 0; i < npts; ++i)
		r.verts.push_back({ xyz[3*i], xyz[3*i+1], xyz[3*i+2] });
	rulerFinish(s);                                       // measures every leg, labels it, freezes it
	rebuildSceneObjects(s);
	return 1;
}

// Rebuild a "Nested grids" (tsunami) rectangle from a saved session (inverse of the N record in
// gmtvtk_serialize_faults). `xy` = npts (x,y) corner pairs; xi/yi = child cell sizes; reg = grid(0)/
// pixel(1) registration. Recreates the nestKind==1 Polygon exactly as the draw tool would, then runs
// nestReflow to recompute the chain indices. The saved verts already obey the nesting rule and the
// snap is idempotent (nearest parent node), so they are re-derived to themselves and the restored
// rect does not move. Returns the polygon index.
GMTVTK_API int gmtvtk_add_nested_rect(void *handle, const double *xy, int npts,
                                      double xi, double yi, int reg, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xy || npts < 2) return -1;
	Polygon pg;
	pg.closed = true; pg.isRect = true; pg.nestKind = 1;
	pg.nestXi = xi; pg.nestYi = yi; pg.nestReg = reg;
	pg.name = (name && name[0]) ? name : "Nested rectangle";
	for (int i = 0; i < npts; ++i) pg.v.push_back({ xy[2*i], xy[2*i + 1], 0.0 });
	if (pg.v.size() >= 2 && !(pg.v.front() == pg.v.back())) pg.v.push_back(pg.v.front());   // close the ring
	polyRebuildLine(s, pg);
	pg.stack = s->vecSeq++;
	pg.veOwner = activeOwnerTag(s);
	s->polys.push_back(pg);
	applyVectorStacking(s);
	nestReflow(s);                                 // idempotent: saved verts already obey the rule, so this only recomputes the chain indices
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return (int)s->polys.size() - 1;
}

// Batch form of gmtvtk_add_text_h: `xy` = n (x,y) pairs, `texts` = n records joined by RS
// ('\x1e', the gmtvtk_add_symbols_h `info` convention). ONE Scene-Objects rebuild + ONE render
// for the whole batch — the per-call rebuild+Render of the single-label form is what made
// Focal mechanisms' per-event "Plot event date" loop take ~90 s for a 133-event catalog
// (2026-07-04); a label loop must come through here instead. `font` (NULL/"" -> TextLabel's own
// default "Arial") and `groupName` (NULL/"" -> ungrouped) let a batch owner (Focal mechanisms'
// date labels) style + tag every label in one call — the tag is what lets deleteMecaGroup find
// and erase them again, and rebuildSceneObjects fold them under the batch's own row instead of
// flooding Scene Objects with one row per event. `eventIdx` (may be NULL) is a parallel n-length
// array giving each label's 0-based event index (evid/3) — gmtvtk_add_meca_h reads the resulting
// TextLabel::mecaEvent to wire MecaBall::dateLabel, so dragging a ball carries its date along.
// `vcenter` forces CENTRED vertical justification on a batch-owned label, which textApplyProps
// otherwise bottom-justifies (TextLabel::vcenter): a contour annotation must straddle its own line,
// where a focal-mechanism date must grow upward off its ball.
//
// `z` and `angleDeg` (both may be NULL) and `flat` serve the ONE exception to the billboard rule
// (TextLabel::flat, 10_geometry.cpp): a contour label must read ALONG its contour and sit at the
// contour's own height, neither of which an always-upright camera-facing billboard can do. With
// flat != 0 the labels are vtkTextActor3D lying in the XY plane, turned by `angleDeg[i]` about Z,
// anchored at height `z[i]`, and uniformly world-scaled by sceneWorldPerPixel so their size matches
// the gap the caller cut for them. Returns the number added.
GMTVTK_API int gmtvtk_add_texts_ex_h(void *handle, const double *xy, const char *texts, int n,
                                  double r, double g, double b, int size,
                                  const char *font, int bold, int italic, const char *groupName,
                                  const int *eventIdx, int vcenter,
                                  const double *z, const double *angleDeg, int flat) {
	// Thin wrapper: addTextsBatch (50_scene.cpp) is the shared core, also called directly by a line
	// overlay's "Show point labels" toggle (55_lineprops.cpp), which runs earlier in this translation
	// unit than this export -- SACRED_LAW.md, one operation, one function.
	return addTextsBatch(static_cast<Scene*>(handle), xy, texts, n, r, g, b, size, font, bold, italic,
	                      groupName, eventIdx, vcenter, z, angleDeg, flat);
}

// The original batch-text entry point: gmtvtk_add_texts_ex_h with vcenter = 0, i.e. batch-owned
// labels keep bottom justification (Focal mechanisms' per-event dates grow upward off their ball).
GMTVTK_API int gmtvtk_add_texts_h(void *handle, const double *xy, const char *texts, int n,
                                  double r, double g, double b, int size,
                                  const char *font, int bold, int italic, const char *groupName,
                                  const int *eventIdx) {
	return gmtvtk_add_texts_ex_h(handle, xy, texts, n, r, g, b, size, font, bold, italic,
	                             groupName, eventIdx, 0, nullptr, nullptr, 0);
}

// Add a batch of focal-mechanism "beachball" patches (Seismology > Focal mechanisms) to a window
// by its handle. Each event contributes TWO consecutive patches — compressive then dilatational,
// computed in Julia from the nodal-plane geometry (Mirone's patch_meca.m equal-area projection)
// and centred on the event's lon/lat. Packed exactly like gmtvtk_add_slip_patches_h: `xy` =
// concatenated (x,y) vertex pairs of every patch, in order; `vcounts[i]` = vertex count of patch
// i; `npatch` = 2*nevents; `rgb` = 3*npatch face colours (black/white, precomputed by the host).
// `evid[i]` = the 0-based EVENT index patch i belongs to (Julia assigns it once per kept event,
// shared by that event's comp/dilat sub-loops AND its border-ring segments) — the cross-event
// depth-ordering rank is THIS, not the flat patch index `p`: a per-patch rank grows with however
// many sub-loops/ring-segments an event happens to split into (a dense border ring alone can be
// 60+ extra patches), inflating the polygon-offset magnitude far beyond what's needed and, past
// some point, its ordering stops being reliable (observed: an entire quadrant vanishing). Ranking
// by event index instead keeps the magnitude bounded by EVENT COUNT regardless of how finely any
// one event's disk is subdivided, and patches sharing the same event legitimately don't need to
// out-rank each other (comp/dilat/ring never spatially overlap within one event by construction).
// Patches are PLAIN closed polygons (no isSlip/isFault wiring, unlike the slip-model patches) —
// clicking one just shows the ordinary polygon Remove/fill menu. `name` = the Scene Objects group
// label ("Focal mechanisms" if null/empty). Returns the number of patches added.
GMTVTK_API int gmtvtk_add_meca_h(void *handle, const double *xy, const int *vcounts, int npatch,
                                 const double *rgb, const int *evid,
                                 double compR, double compG, double compB,
                                 double dilatR, double dilatG, double dilatB,
                                 double rimR, double rimG, double rimB, double rimWidthPct,
                                 const char *name,
                                 int plotDate, const char *dateFont, int dateFontSize,
                                 double dateR, double dateG, double dateB,
                                 int dateBold, int dateItalic) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xy || !vcounts || !rgb || !evid || npatch < 1) return 0;
	const std::string grp = (name && name[0]) ? name : "Focal mechanisms";
	// Wire format: vcounts[p] > 0 = a simple closed FILL ring; vcounts[p] < 0 = |vcounts[p]|
	// vertices of an open POLYLINE to stroke (rim circle / nodal-plane curve). Entries sharing
	// the same evid[p] (the cross-event depth rank, ei*3+role from Julia) are batched into ONE
	// actor — one fill actor per event per colour role, one line actor per event — which is
	// what keeps a real 100+-event catalog at a few hundred actors instead of tens of thousands
	// (the "horribly slow" bug, 2026-07-04). rgb is uniform within a rank by construction
	// (role determines colour), so the first entry's colour serves the whole group.
	struct MecaIn { int p; std::vector<std::vector<std::array<double,3>>> rings, plines;
	                double cx = 0.0, cy = 0.0; int nv = 0; };
	std::map<int, MecaIn> groups;                      // keyed by rank; std::map = build in rank order
	int xyoff = 0, added = 0;
	for (int p = 0; p < npatch; ++p) {
		const bool isline = vcounts[p] < 0;
		const int nv = isline ? -vcounts[p] : vcounts[p];
		if (nv < (isline ? 2 : 3)) { xyoff += 2 * nv; continue; }
		std::vector<std::array<double,3>> rg;
		rg.reserve(nv);
		double cx = 0.0, cy = 0.0;
		for (int i = 0; i < nv; ++i) {
			const double x = xy[xyoff + 2*i], y = xy[xyoff + 2*i + 1];
			rg.push_back({ x, y, 0.0 });
			cx += x; cy += y;
		}
		xyoff += 2 * nv;
		auto it = groups.find(evid[p]);
		if (it == groups.end()) { it = groups.emplace(evid[p], MecaIn{}).first; it->second.p = p; }
		MecaIn &mi = it->second;
		(isline ? mi.plines : mi.rings).push_back(std::move(rg));
		mi.cx += cx; mi.cy += cy; mi.nv += nv;
	}
	// A single BATCH-WIDE reference radius (largest ball, from each event's own rim/nodal-line
	// group) sizes the cross-ball Z-position step below — see mecaBuildPatch's comment for why a
	// batch-shared, on-screen-scaled step (not a fixed raw-Z unit) is what makes it survive both
	// geographic vs cartesian zfac AND the user's VE slider.
	double refRadius = 0.0;
	for (auto &kv2 : groups) {
		if (kv2.first % 3 != 2) continue;          // only the rim/nodal-line group has the full disk extent
		MecaIn &mi = kv2.second;
		if (mi.plines.empty() || mi.nv == 0) continue;
		const double ccx = mi.cx / mi.nv, ccy = mi.cy / mi.nv;
		const auto &first = mi.plines.front();
		if (first.empty()) continue;
		const double ddx = (first[0][0] - ccx) * s->xfac, ddy = first[0][1] - ccy;
		refRadius = std::max(refRadius, std::sqrt(ddx*ddx + ddy*ddy));
	}
	const double zStep = (refRadius > 0.0) ? 0.02 * refRadius : 1.0;
	for (auto &kv2 : groups) {
		const int rank = kv2.first;
		MecaIn &mi = kv2.second;
		Polygon pg;
		const auto &vref = mi.rings.empty() ? mi.plines.front() : mi.rings.front();
		pg.v.assign(vref.begin(), vref.end());
		pg.v.push_back(pg.v.front());
		pg.closed = true;
		pg.isMeca = true;
		pg.groupName = grp;
		pg.name = "beachball patch " + std::to_string(mi.p + 1);   // vestigial: isMeca patches never get their own row
		pg.fillColor[0] = rgb[3*mi.p]; pg.fillColor[1] = rgb[3*mi.p + 1]; pg.fillColor[2] = rgb[3*mi.p + 2];
		pg.fillOpacity = 1.0;                          // beachball quadrants are SOLID-filled (Mirone FaceColor)
		const double z0raw = s->gridZ.empty() ? 0.0 : sampleZ(s, mi.cx / mi.nv, mi.cy / mi.nv);
		const double z0 = std::isnan(z0raw) ? 0.0 : z0raw;
		// (2026-07-05, USER LAW) Every ball's own geometry is ALWAYS the complete, uncut disk —
		// NEVER permanently clip/delete part of one ball's fill or stroke against a neighbour.
		// A geometric clip (tried and reverted same day) bakes the neighbour's PLOT-TIME position
		// into this ball's polydata; dragging only moves the neighbour's actor (SetPosition), so the
		// bake goes stale and leaves a permanent "bite" where the neighbour USED to be. Occlusion
		// between balls is depth-test ONLY (see mecaBuildPatch/mecaBuildLines: both fill and line
		// carry the SAME real-Z-per-rank convention, no incomparable polygon-offset bias) — a real
		// GPU depth test is re-evaluated every frame from each actor's CURRENT transform, so it
		// tracks a drag for free with zero rebuild, and never mutates anyone's shape.
		if (!mi.rings.empty()) {
			mecaBuildPatch(s, pg, z0, rank, zStep, mi.rings);
		} else {
			mecaBuildLines(s, pg, z0, rank, zStep, rimWidthPct, mi.plines);
		}
		// Drag bookkeeping: fold this rank's actor(s) into its EVENT's MecaBall (rank = ei*3+role,
		// see the struct comment). The role==2 (rim/nodal-line) rank alone carries the authoritative
		// centre + radius reference, in the SAME xy convention as `xy`/pg.v (x pre-divided by xfac
		// for the screen-round trick) — mecaHitAt/mecaUpdateAnchor (85_polygon.cpp) reproject it the
		// same way, so the convention only has to be internally consistent, never "true degrees".
		{
			const int ei = rank / 3, role = rank % 3;
			MecaBall *mb = nullptr;
			for (auto &b : s->mecaBalls) if (b.groupName == grp && b.event == ei) { mb = &b; break; }
			if (!mb) { s->mecaBalls.push_back(MecaBall{}); mb = &s->mecaBalls.back(); mb->groupName = grp; mb->event = ei;
			                 mb->veOwner = activeOwnerTag(s); }
			if (pg.fill) mb->actors.push_back(pg.fill.Get());
			if (pg.line) mb->actors.push_back(pg.line.Get());
			if (!pg.v.empty()) mb->zLow = std::min(mb->zLow, pg.v[0][2]);   // vertex Z is z0 only now (rank lives in actor Position) — mecaHitAt/mecaUpdateAnchor placeholder, not a real occlusion key
			if (role == 2 && !pg.v.empty()) {
				mb->x0 = mi.cx / mi.nv; mb->y0 = mi.cy / mi.nv;
				// pg.v[0] is the rim circle's angle-0 vertex, i.e. on the RAW (pre-scale) x-axis —
				// its raw x-distance from centre is rdeg/xfac (the ellipse's x semi-axis in this
				// pre-scaled space), NOT the ball's true on-screen radius. The actor's SetScale(xfac,…)
				// is what turns that ellipse into a round ball; scale ddx by xfac here so mb->radius is
				// the TRUE visual radius (uniform in every direction), matching what mecaCoveredByAnyBall/
				// mecaClipTrail (85_polygon.cpp) test against.
				const double ddx = (pg.v[0][0] - mb->x0) * s->xfac, ddy = pg.v[0][1] - mb->y0;
				mb->radius = std::sqrt(ddx*ddx + ddy*ddy);
			}
		}
		pg.stack = s->vecSeq++;                        // lands on the shared vector pile
		pg.veOwner = activeOwnerTag(s);
		s->polys.push_back(pg);
		++added;
	}
	if (added == 0) return 0;
	// Cache this batch's colours/rim-width AND date-label settings for the group's properties dialog
	// (mecaGroupPropsDialog, 50_scene.cpp) to pre-fill from, without asking Julia — the ACTUAL Apply
	// round-trip still goes through Julia (a new rim width needs fresh geodesic geometry). Every field
	// the dialog can show MUST be cached here: before this fix only compColor/dilatColor/rimColor/
	// rimWidthPct were, so opening the dialog on a catalog plotted WITH "Plot event date" on still
	// showed the checkbox OFF (MecaGroupProps' struct default) — touching any OTHER control (e.g.
	// outline colour) then fired commit(), which read that wrong OFF state and round-tripped
	// plotdate=0 to Julia, silently deleting the date labels the user already had on screen.
	auto fillCache = [&](MecaGroupProps &g) {
		g.compColor[0]=compR; g.compColor[1]=compG; g.compColor[2]=compB;
		g.dilatColor[0]=dilatR; g.dilatColor[1]=dilatG; g.dilatColor[2]=dilatB;
		g.rimColor[0]=rimR; g.rimColor[1]=rimG; g.rimColor[2]=rimB;
		g.rimWidthPct = rimWidthPct;
		g.plotDate = plotDate != 0;
		g.dateFont = (dateFont && dateFont[0]) ? dateFont : "Arial";
		g.dateFontSize = dateFontSize > 0 ? dateFontSize : 7;
		g.dateColor[0]=dateR; g.dateColor[1]=dateG; g.dateColor[2]=dateB;
		g.dateBold = dateBold != 0;
		g.dateItalic = dateItalic != 0;
	};
	bool found = false;
	for (auto &g : s->mecaGroups) if (g.name == grp) { fillCache(g); found = true; break; }
	if (!found) {
		MecaGroupProps g; g.name = grp;
		fillCache(g);
		s->mecaGroups.push_back(g);
	}
	// Wire each ball to its "Plot event date" label (gmtvtk_add_texts_h groupName+mecaEvent tag), if
	// any — so a drag (mecaDragTo, 85_polygon.cpp) carries the date text along instead of leaving it
	// behind at the epicenter. Idempotent re-scan: safe whether the texts were added before or after
	// this call, and cheap (at most one match per ball).
	for (auto &mb : s->mecaBalls) {
		if (mb.groupName != grp) continue;
		mb.dateLabel = nullptr;
		for (auto &tl : s->texts)
			if (tl.groupName == grp && tl.mecaEvent == mb.event) { mb.dateLabel = tl.actor.Get(); break; }
	}
	applyVectorStacking(s);
	rebuildSceneObjects(s);
	// A recolour (gmtvtk_remove_meca_group_h then straight back here) does TWO rebuilds of the Scene
	// Objects panel back-to-back with no real event-loop turn in between — rebuildSceneObjects wipes
	// the OLD QTreeWidget via deleteLater(), which normally only actually runs once control returns
	// to the top of the app's event loop; back-to-back rebuilds can otherwise leave the stale tree
	// (and its old "Focal mechanisms" row) alive alongside the new one until then. Force the pending
	// deferred delete through NOW so the panel never shows a transient duplicate row.
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	// Beachballs are placed at their true world lon/lat (geodesic), but a still-blank empty
	// launcher's camera is framing its tiny placeholder plane, nowhere near that -> the batch
	// plots successfully yet is invisible (looked like "loading does nothing"). Same "first
	// content into an empty window: frame it" rule gmtvtk_add_surface_h already applies. MUST
	// reset from axesRen (mecaBuildPatch adds pg.fill there, never to s->ren) since ResetCamera
	// fits ONLY that renderer's own props -> resetting s->ren sees just the hidden placeholder
	// and leaves the camera pointed at nothing; axesRen shares s->ren's camera object (SetActiveCamera
	// in buildAndShow) so fitting through it still repositions the one camera both renderers use.
	if (s->emptyStart) (s->axesRen ? s->axesRen : s->ren)->ResetCamera();
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return added;
}

// Attach per-EVENT hover metadata (date/magnitude/depth, newline-separated display text) to an
// already-plotted focal-mechanism batch: infos[ei] goes to the group's ball whose event index is
// ei — the same 0-based ei the host encoded as evid = ei*3+role in gmtvtk_add_meca_h, so the two
// calls pair naturally. onMouseMove (10_geometry.cpp) pops the string as a tooltip when the cursor
// is over that ball, reusing the symbol-hover mechanism (same anti-flicker rules). Returns the
// number of balls that received a string.
GMTVTK_API int gmtvtk_set_meca_infos_h(void *handle, const char *name, const char *const *infos, int n) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !infos || n < 1) return 0;
	const std::string grp = (name && name[0]) ? name : "Focal mechanisms";
	int nset = 0;
	for (auto &b : s->mecaBalls)
		if (b.groupName == grp && b.event >= 0 && b.event < n && infos[b.event]) {
			b.info = infos[b.event];
			++nset;
		}
	return nset;
}

// Attach per-EVENT Aki & Richards angles to an already-plotted focal-mechanism batch:
// sdr[3*ei], sdr[3*ei+1], sdr[3*ei+2] (strike, dip, rake, degrees) go to the group's ball whose
// event index is ei — the same pairing gmtvtk_set_meca_infos_h uses, and the same 0-based ei the
// host encoded as evid = ei*3+role in gmtvtk_add_meca_h, so the three calls pair naturally. The
// scene stores a beachball as PATCH GEOMETRY, so without this the numbers that produced it cannot
// be read back off the display (see _MECA_TABLE, src/session.jl); this is what lets ONE ball's
// right-click menu hand its own mechanism to the Fault plane demo. Batch form on purpose — one
// call per catalog, never one per event. Returns the number of balls that received angles.
GMTVTK_API int gmtvtk_set_meca_sdr_h(void *handle, const char *name, const double *sdr, int n) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !sdr || n < 1) return 0;
	const std::string grp = (name && name[0]) ? name : "Focal mechanisms";
	int nset = 0;
	for (auto &b : s->mecaBalls)
		if (b.groupName == grp && b.event >= 0 && b.event < n) {
			b.strike = sdr[3*b.event];  b.dip = sdr[3*b.event + 1];  b.rake = sdr[3*b.event + 2];
			b.hasSDR = true;
			++nset;
		}
	return nset;
}

// Register the callback for the focal-mechanism GROUP properties dialog (mecaGroupPropsDialog,
// 50_scene.cpp): fn(scene, groupName, "key=value\n…") on Apply. nullptr to detach.
GMTVTK_API void gmtvtk_set_meca_props_callback(JuliaMecaPropsFn fn) {
	g_juliaMecaProps = fn;
}

// Remove every isMeca patch sharing groupName (a whole focal-mechanism batch) plus its cached
// properties-dialog state. Used by the Scene Objects group row's "Remove" menu AND as the first
// step of a recolour/re-stroke (Julia removes the old batch, then re-plots it fresh — see
// gmtvtk_set_meca_props_callback). Returns 1 if the scene handle was alive, 0 otherwise.
GMTVTK_API int gmtvtk_remove_meca_group_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	deleteMecaGroup(s, QString::fromUtf8(name));
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);   // see gmtvtk_add_meca_h
	return 1;
}

// World-space WIDTH that a screen-constant billboard label of `text` would occupy at the scene's
// focal depth, given the same font fields gmtvtk_add_texts_h takes. Two steps, both taken in the
// machinery that actually draws the label: vtkTextRenderer measures the string in PIXELS with the
// billboards' own text engine (so kerning/bold/italic/font family are the real ones, not a
// chars * average-width guess), then ONE display->world round trip at the camera's focal point
// converts pixels to world units (correct under perspective too, unlike a parallel-scale formula).
// Used by Grid Tools > Contours to leave un-annotated any contour too short to carry its own label
// (src/contours.jl). Returns 0 on any failure, so a caller can fall back rather than mis-filter.
// `outHeight` (may be NULL) receives the label's world-space HEIGHT the same way — a caller that has
// to keep labels from overlapping each other needs both sides of the box, not just its width.
GMTVTK_API double gmtvtk_label_width_world_h(void *handle, const char *text, int size,
                                             const char *font, int bold, int italic,
                                             double *outHeight) {
	Scene *s = static_cast<Scene*>(handle);
	if (outHeight) *outHeight = 0.0;
	if (!sceneAlive(s) || !text || !*text) return 0.0;
	if (!s->widget || !s->widget->renderWindow()) return 0.0;

	int dpi = s->widget->renderWindow()->GetDPI();
	if (dpi <= 0) dpi = 72;
	vtkNew<vtkTextProperty> tp;                               // mirror textApplyProps' font fields
	tp->SetFontFamilyAsString((font && *font) ? font : "Arial");
	tp->SetFontSize(size > 0 ? size : 18);
	tp->SetBold(bold != 0);
	tp->SetItalic(italic != 0);
	vtkTextRenderer *tr = vtkTextRenderer::GetInstance();
	int bb[4] = { 0, 0, 0, 0 };
	if (!tr || !tr->GetBoundingBox(tp, text, bb, dpi)) return 0.0;
	const double wpx = double(bb[1] - bb[0] + 1);
	const double hpx = double(bb[3] - bb[2] + 1);
	if (!(wpx > 0.0)) return 0.0;

	const double wpp = sceneWorldPerPixel(s);      // the SAME scale the flat label actor is built with
	if (!(wpp > 0.0)) return 0.0;
	if (outHeight) *outHeight = hpx * wpp;
	return wpx * wpp;
}

// Same as gmtvtk_add_overlay_ex2_h, plus DISPLAY-ONLY holes for annotations. `gapAnchors` are
// ascending GLOBAL 0-based vertex indices where a label sits, and `gapHalfPx` is how far the hole
// reaches each side of one in SCREEN PIXELS. The points and the segment offsets stay WHOLE, so the
// data table, Line length, Save and double-click-to-edit all still see one unbroken polyline — only
// the drawn line cells have holes (cutting the geometry instead is what made a double-click grab a
// fragment of a contour and spawn a row per piece).
//
// Pixels, not world units, on purpose: the labels are screen-constant, so the holes are re-cut from
// these same anchors whenever the zoom changes (overlayRebuildGapCells / followZoomAnnotations,
// 50_scene.cpp) and stay exactly as wide as the text sitting in them. Returns 1 if added.
GMTVTK_API int gmtvtk_add_overlay_gapped_h(void *handle, const double *xyz, int npts, const int *segoff, int nseg,
                                      int mode, double r, double g, double b,
                                      double linewidth, double pointsize,
                                      const char *name, const char *groupName, const char *info,
                                      int noConvertToPoints, int zIsPlaceholder,
                                      const int *gapAnchors, int nGapAnchors, double gapHalfPx,
                                      int cptColorable) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))
		return 0;
	double dpi = 72.0;
	if (s->widget && s->widget->renderWindow() && s->widget->renderWindow()->GetDPI() > 0)
		dpi = s->widget->renderWindow()->GetDPI();
	const double pxPerPt = dpi / 72.0;
	addOverlay(s, xyz, npts, segoff, nseg, mode, r, g, b, linewidth * pxPerPt, pointsize, name, groupName, info,
	           nullptr, 0, false, false, noConvertToPoints != 0, zIsPlaceholder != 0, false,
	           gapAnchors, nGapAnchors, gapHalfPx, cptColorable != 0);
	return 1;
}

// World units per screen pixel at the camera's focal point — the scale everything screen-constant is
// built from. Exposed so the host can express a size in pixels (Grid Tools > Contours turns its
// measured label width into the pixel half-width the line holes are cut with).
GMTVTK_API double gmtvtk_world_per_pixel_h(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0.0;
	return sceneWorldPerPixel(s);
}

// test hook: run the REAL double-click handler (polygonHandleDblClick) at the screen position of
// world point (x,y,z), then report what is under vertex edit. out2 = { polyEdit, ovEdit }, and the
// return value is ovEditSeg. Lets the test suite check the in-place overlay edit without a mouse.
// test hook: what the ACTIVE-grid resolver sees, read-only. Writes "key=value;" pairs: the visible
// resolve (valid, tag, name), activeOwnerTag, actZ (null or which grid it points at), the base's
// visibility, and per extra its tag, name, visibility, gstack and gridZ size. Returns the length.
GMTVTK_API int gmtvtk_active_grid_test(void *scene, char *out, int cap) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !out || cap <= 0) return -1;
	const ActiveGrid ag = resolveActiveGrid(s);
	std::string r = "valid=" + std::to_string(ag.valid ? 1 : 0) + ";tag=" + std::to_string(ag.tag) + ";name=" + ag.name +
	                ";owner=" + std::to_string(activeOwnerTag(s)) + ";actZ=" +
	                (!s->actZ ? std::string("null") : s->actZ == &s->gridZ ? std::string("base") : std::string("extra")) +
	                ";baseVis=" + std::to_string(surfProp(s) && surfProp(s)->GetVisibility() ? 1 : 0) +
	                ";baseStack=" + std::to_string(s->surfStack) + ";baseNz=" + std::to_string(s->gridZ.size());
	for (auto &ex : s->extras)
		r += ";ex" + std::to_string(ex.tag) + "=" + ex.name + "|vis=" +
		     std::to_string(ex.actor && ex.actor->GetVisibility() ? 1 : 0) + "|stack=" + std::to_string(ex.gstack) +
		     "|nz=" + std::to_string(ex.gridZ.size()) + "|img=" + std::to_string(ex.isImage ? 1 : 0) +
		     "|nnan=" + std::to_string(std::count_if(ex.gridZ.begin(), ex.gridZ.end(), [](float v) { return std::isnan(v); })) +
		     "|gnx=" + std::to_string(ex.gnx) + "|gny=" + std::to_string(ex.gny) +
		     "|kz=" + std::to_string(layerZScale(s, ex.tag)) +
		     "|akz=" + std::to_string(ex.actor ? ex.actor->GetScale()[2] : 0.0) +
		     "|abz=" + std::to_string(ex.actor ? ex.actor->GetBounds()[4] : 0.0) + "," +
		     std::to_string(ex.actor ? ex.actor->GetBounds()[5] : 0.0);
	for (auto &ov : s->overlays) {
		double b[6] = {0, 0, 0, 0, 0, 0}, sc[3] = {0, 0, 0};
		if (ov.actor) { ov.actor->GetBounds(b); ov.actor->GetScale(sc); }
		r += ";ov=" + ov.name + "|grp=" + ov.groupName + "|owner=" + std::to_string(ov.veOwner) +
		     "|clamped=" + std::to_string(ov.clamped ? 1 : 0) + "|vis=" + std::to_string(ov.actor && ov.actor->GetVisibility() ? 1 : 0) +
		     "|akz=" + std::to_string(sc[2]) + "|abz=" + std::to_string(b[4]) + "," + std::to_string(b[5]);
	}
	std::snprintf(out, (size_t)cap, "%s", r.c_str());
	return (int)r.size();
}

// test hook: the clamp's sampler at TRUE (x,y): out = { sampleActiveZ, sampleZ (base), actX0, actX1, actY0, actY1,
// actNx, actNy }. Returns 1 when the window is alive.
GMTVTK_API int gmtvtk_sample_active_test(void *scene, double x, double y, double *out) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !out) return 0;
	out[0] = sampleActiveZ(s, x, y);  out[1] = sampleZ(s, x, y);
	out[2] = s->actX0;  out[3] = s->actX1;  out[4] = s->actY0;  out[5] = s->actY1;
	out[6] = s->actNx;  out[7] = s->actNy;
	return 1;
}

GMTVTK_API int gmtvtk_dblclick_test(void *scene, double x, double y, double z, int *out2) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !s->widget) return -1;
	double d[2];
	polyToDisplay(s, { x, y, z }, d);
	polygonHandleDblClick(s, (int)std::lround(d[0]), (int)std::lround(d[1]));
	if (out2) { out2[0] = s->polyEdit; out2[1] = s->ovEdit; }
	return s->ovEditSeg;
}

// A draw tool, the real gesture: trigger the toolbar entry named `tool` ("Arrow", "Line", …) — the very
// QAction the user clicks — then a left press at each of the `npts` (x,y,z) TRUE points and a
// double-click on the last. Returns the number of drawn shapes afterwards, -1 when there is no such tool.
GMTVTK_API int gmtvtk_draw_tool_test(void *scene, const char *tool, const double *xyz, int npts) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !s->widget || !tool || !xyz || npts <= 0) return -1;
	QAction *act = nullptr;
	for (QAction *a : s->shapeActs)
		if (a->text() == QString::fromUtf8(tool)) act = a;
	if (!act) return -1;
	act->trigger();
	double d[2];
	for (int i = 0; i < npts; ++i) {
		polyToDisplay(s, { xyz[3*i], xyz[3*i+1], xyz[3*i+2] }, d);
		polygonHandlePress(s, 0, (int)std::lround(d[0]), (int)std::lround(d[1]), false);
	}
	polygonHandleDblClick(s, (int)std::lround(d[0]), (int)std::lround(d[1]));
	return (int)s->polys.size();
}

// Set drawn arrow `idx`'s GMT vector attributes, as Arrow properties… does, then rebuild it through THE
// arrow. `spec` = "key=value;…" with keys b e m (head kinds, ArrowHeadKind numbers), bs es ms (side: 0, 1
// left, -1 right), mr (0/1), len (pt), ang (apex degrees), shape, fill (0/1), pen (0/1 fill = line
// colour), rgb (r,g,b 0..1), out (0/1), tb te (trims, pt). Returns 1, or 0 when `idx` is not an arrow.
static void testArrowStyleFromSpec(ArrowStyle &a, const char *spec);
GMTVTK_API int gmtvtk_arrow_style_test(void *scene, int idx, const char *spec) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !spec || idx < 0 || idx >= (int)s->polys.size() || !s->polys[idx].isArrow) return 0;
	Polygon &pg = s->polys[idx];
	testArrowStyleFromSpec(pg.arrow, spec);
	polyRebuildLine(s, pg);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// The same, for X,Y series `idx` of the current page (a feather / arrow series): set its style as the
// Arrow properties dialog does and repaint. 1, or 0 when it is not an arrow series.
GMTVTK_API int gmtvtk_xyplot_arrow_style_test(void *handle, int idx, const char *spec) {
	XYPlot *p = static_cast<XYPlot*>(handle);              // never xyAlive: g_xyplots is per DLL
	if (!p || !spec || p->pages.empty()) return 0;
	XYPage &pg = xyCur(p);
	if (idx < 0 || idx >= (int)pg.series.size() || pg.series[idx].kind != 11) return 0;
	testArrowStyleFromSpec(pg.series[idx].arrow, spec);
	if (auto *sp = vtkXYShapePlot::SafeDownCast(pg.series[idx].plot)) sp->Arrow = pg.series[idx].arrow;
	if (p->widget && p->widget->renderWindow()) p->widget->renderWindow()->Render();
	return 1;
}

static void testArrowStyleFromSpec(ArrowStyle &a, const char *spec) {
	for (const QString &kv : QString::fromUtf8(spec).split(';', Qt::SkipEmptyParts)) {
		const QString k = kv.section('=', 0, 0).trimmed(), v = kv.section('=', 1).trimmed();
		const double d = v.toDouble();
		if      (k == "b")  a.head[0] = (int)d;
		else if (k == "e")  a.head[1] = (int)d;
		else if (k == "m")  a.head[2] = (int)d;
		else if (k == "bs") a.side[0] = (int)d;
		else if (k == "es") a.side[1] = (int)d;
		else if (k == "ms") a.side[2] = (int)d;
		else if (k == "mr") a.midReverse = d != 0;
		else if (k == "len") a.lengthPt = d;
		else if (k == "ang") a.halfWidth = std::tan(vtkMath::RadiansFromDegrees(d) / 2.0);
		else if (k == "shape") a.shape = d;
		else if (k == "fill") a.fill = d != 0;
		else if (k == "pen") a.fillPen = d != 0;
		else if (k == "rgb") { const QStringList c = v.split(','); for (int i = 0; i < 3 && i < c.size(); ++i) a.headRGB[i] = c[i].toDouble(); }
		else if (k == "out") a.outline = d != 0;
		else if (k == "tb") a.trimPt[0] = d;
		else if (k == "te") a.trimPt[1] = d;
	}
}

// The drawn shape `idx`: out5 = { vertex count, line cells in its actor, isArrow, head length on screen
// in px (tip to the shaft's end), filled triangles shown (0 when its face actor is hidden or absent) }.
GMTVTK_API int gmtvtk_poly_shape_test(void *scene, int idx, double *out5) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !out5 || idx < 0 || idx >= (int)s->polys.size()) return 0;
	const Polygon &pg = s->polys[idx];
	out5[0] = (double)pg.v.size();
	out5[1] = pg.linePD ? (double)pg.linePD->GetNumberOfLines() : 0.0;
	out5[2] = pg.isArrow ? 1.0 : 0.0;
	out5[3] = 0.0;
	ArrowMap am;
	if (pg.isArrow && arrowMapParts(s, pg, am)) {
		double d0[2], d1[2];
		polyToDisplay(s, pg.v.back(), d0);
		polyToDisplay(s, am.s1, d1);
		out5[3] = std::hypot(d1[0] - d0[0], d1[1] - d0[1]);
	}
	out5[4] = (pg.fill && pg.fill->GetVisibility() && pg.fillPD) ? (double)pg.fillPD->GetNumberOfPolys() : 0.0;
	return 1;
}

// Remove every line/point OVERLAY tagged with `groupName`, plus the text labels that carry the same
// group tag (gmtvtk_add_texts_h's groupName) -- the overlay twin of gmtvtk_remove_meca_group_h, and
// the same "drop the batch's labels too, or a re-plot leaves the old ones behind" rule
// deleteMecaGroup follows. Used by Grid Tools > Contours, whose Apply always redraws the WHOLE
// elevation list and so must first wipe what the previous Apply drew. Returns 1 if the handle was
// alive, 0 otherwise.
GMTVTK_API int gmtvtk_remove_overlay_group_h(void *handle, const char *groupName) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !groupName || !*groupName) return 0;
	// overlayDeleteGroup drops the group's labels too, and does the restack + rebuild + render — so
	// this export and the group row's own "Remove" cannot behave differently.
	overlayDeleteGroup(s, std::string(groupName));
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);   // see gmtvtk_add_meca_h
	return 1;
}

// Remove the SYMBOL layer called `name` — the missing counterpart of gmtvtk_add_symbols_h, and the
// symbol twin of gmtvtk_remove_overlay_group_h above. (That one only reaches a symbol layer an
// overlay MADE, whose name it derives as "<group> (points)", so a layer added under its own name had
// no way back out.) Needed by any tool whose re-run must REPLACE its marker instead of stacking a
// second one on the first — Geography > Sun and terminators does exactly that with the sub-solar
// point. Returns 1 if the handle was alive, 0 otherwise; removing a layer that is not there is a
// no-op, so a first run needs no special case.
// Make the symbol layer called `name` a WORLD-SIZED body: `worldSize` is the glyph's diameter in
// world units (the unit one degree of equatorial arc is measured in — globeR = 180/pi), and the layer
// then grows and shrinks with zoom like the terrain it stands on, instead of holding a constant pixel
// size. `worldSize <= 0` puts it back on the screen-constant rule, which is what every layer gets by
// default. Used by the Satellite tool's spacecraft: a satellite is an OBJECT in the scene, not a
// marker drawn on the map. Returns how many layers were changed.
// Make sure an orbit standing `ztop` world units above the ground is INSIDE THE VIEW — camera only,
// never the axes. A geostationary satellite is 35 786 km up: on the globe that is a ring of about 6.6
// Earth radii, so a camera framed on the planet has it far outside the field and the orbit is drawn
// perfectly and seen by nobody. Low orbits (an ISS track is 6 % of the radius) already fit and are
// left alone — the test below is what keeps this from re-zooming a view the user has set.
//
// THE AXES ARE NOT TOUCHED, deliberately: a track is VECTOR data landing on whatever is displayed
// (SACRED_LAW.md, vector-import law), so it gets no frame of its own. This only dollies the camera
// back far enough to see what was already plotted.
GMTVTK_API int gmtvtk_fit_camera_for_orbit_h(void *handle, double ztop) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->ren || !(ztop > 0.0)) return 0;
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (!cam) return 0;
	const double k = sceneZScale(s);
	double b[6];
	if (s->globe) {                            // a sphere of orbit radius about the body's centre
		const double R = s->globeR + ztop * k;
		b[0] = b[2] = b[4] = -R;
		b[1] = b[3] = b[5] =  R;
	}
	else {                                     // flat map / 3-D: the map's own extent, raised to the orbit
		surfGetBounds(s, b);
		b[5] = std::max(b[5], ztop * k);
	}
	// Does it already fit? Same camera maths the screen-constant symbols use: `vph` is the world height
	// spanning the viewport at the focal plane. Half the bbox's largest extent has to sit inside half of
	// that, with a little margin, or nothing here moves.
	double vph;
	if (cam->GetParallelProjection())
		vph = 2.0 * cam->GetParallelScale();
	else
		vph = 2.0 * cam->GetDistance() * std::tan(cam->GetViewAngle() * 0.5 * vtkMath::Pi() / 180.0);
	const double need = std::max(std::max(std::fabs(b[1]), std::fabs(b[0])),
	                    std::max(std::max(std::fabs(b[3]), std::fabs(b[2])),
	                             std::max(std::fabs(b[5]), std::fabs(b[4]))));
	if (2.0 * need <= vph * 0.98) return 0;    // already on screen: leave the user's view alone
	s->ren->ResetCamera(b);                    // keeps the view DIRECTION, only backs the camera off
	s->ren->ResetCameraClippingRange();        // …and lets the far plane reach the new distance
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// SPIN THE GLOBE ABOUT ITS OWN ROTATION AXIS until the meridian `lon` faces the camera — the view
// motion of the one-day animation (satellite.jl's `_anim_frame!`). The camera keeps its DISTANCE and
// its LATITUDE: the only thing that changes is which meridian it looks down, so the planet turns
// under it exactly as it turns under the satellite. A no-op in any view that is not the globe.
//
// A ROTATION ABOUT THE POLE, AND NOTHING ELSE. Aiming the camera at the sub-satellite POINT was
// tried twice and is wrong however it is damped: a polar orbit's subpoint swings from pole to pole
// and flips half the world in longitude twice per revolution, so the view tumbles — set on the point
// it spins like a top, and rate-limited it merely wanders (measured: a median 90° off centre, the
// satellite behind the planet for half the run). The axis is the one physical thing in the picture
// that does not move, and a turn about it is the only view change that reads as the Earth rotating.
//
// IT GLIDES THERE ON ITS OWN CLOCK. `stepDeg > 0` hands the target to a 16 ms timer that walks the
// camera round a small step at a time and renders each one, so the motion is continuous no matter
// how slowly the frames behind it arrive. `stepDeg <= 0` means "be there now" — what the first frame
// of a run wants, so it opens on its subject instead of crawling to it from wherever the window was
// pointing.
//
// The target meridian's own direction comes from `s->globeXf`, the body's OWN mapping — the very
// transform every actor on the globe is bent by (sceneGlobeTransform, 10_geometry.cpp). No sphere
// formula is written here; a second one would be free to disagree with the first (SACRED_LAW.md).
struct GlobeGlide {
	double  targetAz = 0.0;                    // world azimuth of the meridian being turned to, radians
	double  stepDeg  = 1.0;                    // how far the view may turn per 16 ms tick
	QTimer *timer    = nullptr;
};
static std::map<Scene *, GlobeGlide> g_globeGlide;

// Put the camera at world azimuth `az`, keeping the latitude it already has and its distance.
static void globeCamSetAz(Scene *s, double az) {
	vtkCamera *cam = s->ren->GetActiveCamera();
	double c[3];  cam->GetPosition(c);
	const double cn = vtkMath::Norm(c);
	const double d  = cam->GetDistance();
	if (!(cn > 0.0) || !(d > 0.0) || !std::isfinite(cn) || !std::isfinite(d)) return;
	const double sinPhi = c[2] / cn;                        // the viewpoint's own latitude, kept
	const double cosPhi = std::sqrt(std::max(0.0, 1.0 - sinPhi * sinPhi));
	const double dh[3] = { cosPhi * std::cos(az), cosPhi * std::sin(az), sinPhi };
	// NORTH, as seen from there: the world's +Z with the radial part taken out. Over a pole that
	// vanishes, and then any perpendicular will do — there is no "north" to point at from above it.
	double up[3] = { -dh[2]*dh[0], -dh[2]*dh[1], 1.0 - dh[2]*dh[2] };
	if (vtkMath::Norm(up) < 1e-6) { up[0] = 0.0; up[1] = 1.0; up[2] = 0.0; }
	cam->SetFocalPoint(0.0, 0.0, 0.0);                      // the body's centre: the axis passes through it
	cam->SetPosition(dh[0]*d, dh[1]*d, dh[2]*d);
	cam->SetViewUp(up);
	cam->OrthogonalizeViewUp();
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// The camera's current world azimuth, or NaN if it has no meaningful one.
static double globeCamAz(Scene *s) {
	double c[3];  s->ren->GetActiveCamera()->GetPosition(c);
	const double h = std::sqrt(c[0]*c[0] + c[1]*c[1]);
	if (!(h > 0.0) || !std::isfinite(h)) return std::numeric_limits<double>::quiet_NaN();
	return std::atan2(c[1], c[0]);
}

// One tick of the glide: a small turn about the pole towards the target meridian, and a render.
// Stops itself on arrival — a timer running on a view with nothing left to do is a window
// repainting for no reason.
static void globeGlideTick(Scene *s) {
	auto it = g_globeGlide.find(s);
	if (it == g_globeGlide.end()) return;
	GlobeGlide &g = it->second;
	if (!sceneAlive(s) || !s->ren || !s->globe || !s->ren->GetActiveCamera()) {
		if (g.timer) g.timer->stop();
		return;
	}
	const double cur = globeCamAz(s);
	if (!std::isfinite(cur)) { if (g.timer) g.timer->stop(); return; }
	double dif = g.targetAz - cur;                          // shortest way round
	while (dif >  vtkMath::Pi()) dif -= 2.0 * vtkMath::Pi();
	while (dif < -vtkMath::Pi()) dif += 2.0 * vtkMath::Pi();
	const double difDeg = dif * 180.0 / vtkMath::Pi();
	if (std::fabs(difDeg) <= 1e-3) { if (g.timer) g.timer->stop(); return; }
	const double stepDeg = (std::fabs(difDeg) > g.stepDeg) ? (difDeg > 0 ? g.stepDeg : -g.stepDeg)
	                                                       : difDeg;
	globeCamSetAz(s, cur + stepDeg * vtkMath::Pi() / 180.0);
}

// PROBE: what is actually happening to a polygon on the body. `out8` comes back as
//   [0] = 1 if a polygon of this name exists          [1] = 1 if its FILL actor carries a globe hook
//   [2] = 1 if its LINE actor carries one             [3] = s->globe
//   [4..7] = the fill actor's world bounds xmin,xmax,zmin,zmax — |x| ~ globeR (57.3) when the actor
//            really is on the sphere, ~180 when it is still lying in raw lon/lat.
// Exists because a swath drawn on a globe came out as flat patches in the z=0 plane and reading the
// code could not settle whether the hook was missing or being undone.
GMTVTK_API int gmtvtk_poly_globe_probe_h(void *handle, const char *name, double *out8) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !out8) return 0;
	for (int i = 0; i < 8; ++i) out8[i] = 0.0;
	out8[3] = s->globe ? 1.0 : 0.0;
	for (auto &pg : s->polys) {
		if (!name || pg.name != name) continue;
		out8[0] = 1.0;
		if (pg.fill) {
			out8[1] = (s->globeHooks.find(pg.fill.Get()) != s->globeHooks.end()) ? 1.0 : 0.0;
			double b[6];  pg.fill->GetBounds(b);
			out8[4] = b[0];  out8[5] = b[1];  out8[6] = b[4];  out8[7] = b[5];
		}
		if (pg.line) out8[2] = (s->globeHooks.find(pg.line.Get()) != s->globeHooks.end()) ? 1.0 : 0.0;
		return 1;
	}
	return 1;
}

// HOLD THE SCENE OBJECTS TREE STILL while something is drawing many elements in a row — the
// satellite one-day animation adds a swath piece and re-lays its track on every one of 360 frames,
// and rebuilding the whole panel each time makes it strobe. `on != 0` freezes; 0 thaws AND rebuilds
// once, so the rows the user is left with are exactly the rows an unfrozen run would have built.
// Only for a run the user is not expected to click inside: the panel is stale until it is thawed.
GMTVTK_API int gmtvtk_freeze_scene_objects_h(void *handle, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	const int was = s->objFrozen;
	s->objFrozen = (on != 0) ? 1 : 0;
	if (was && !s->objFrozen) {
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	}
	return 1;
}

GMTVTK_API int gmtvtk_globe_spin_to_h(void *handle, double lon, double stepDeg) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->ren || !s->globe || !s->globeXf) return 0;
	if (!s->ren->GetActiveCamera()) return 0;
	double p[3] = { lon, 0.0, 0.0 }, w[3];
	s->globeXf->TransformPoint(p, w);                       // that meridian, on the equator
	const double h = std::sqrt(w[0]*w[0] + w[1]*w[1]);
	if (!(h > 0.0) || !std::isfinite(h)) return 0;
	const double az = std::atan2(w[1], w[0]);
	if (stepDeg <= 0.0) {                                   // be there now
		auto it = g_globeGlide.find(s);
		if (it != g_globeGlide.end() && it->second.timer) it->second.timer->stop();
		globeCamSetAz(s, az);
		return 1;
	}
	GlobeGlide &g = g_globeGlide[s];
	g.targetAz = az;
	g.stepDeg  = stepDeg;
	if (!g.timer) {
		g.timer = new QTimer(s->widget ? static_cast<QObject *>(s->widget) : nullptr);
		QObject::connect(g.timer, &QTimer::timeout, g.timer, [s]() { globeGlideTick(s); });
		// The timer OUTLIVES one target: a new frame just moves the goalposts, and the camera keeps
		// turning. It stops itself on arrival, and is restarted here if it had stopped.
		QObject::connect(g.timer, &QObject::destroyed, g.timer, [s]() { g_globeGlide.erase(s); });
	}
	if (!g.timer->isActive()) g.timer->start(16);           // ~60 renders a second
	return 1;
}

GMTVTK_API int gmtvtk_symbol_set_world_size_h(void *handle, const char *name, double worldSize) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !*name) return 0;
	// THE FLOOR COMES FROM THE TRACK ITSELF. The body and the line it stands on share a name (they are
	// one object), so the overlay of that name IS this body's track: the floor is twice what that line
	// actually draws as — twice the tube's diameter while the tube is what you see, and twice the
	// line's width in pixels once the tube has gone sub-pixel and the stroke is what you see. Read
	// here, from the element itself, rather than passed in by a caller that would have to guess it.
	double minWorld = 0.0, minPx = 0.0;
	for (const auto &ov : s->overlays) {
		if (ov.name != name || !ov.actor) continue;
		const double lw = ov.actor->GetProperty()->GetLineWidth();
		minPx = 2.0 * (lw > 0.0 ? lw : 1.0);
		if (ov.tubeRadius > 0.0)                       // tubeRadius is in EARTH RADII (globeR = 1 R_E)
			minWorld = 2.0 * (2.0 * ov.tubeRadius * (s->globeR > 0.0 ? s->globeR : 1.0));
		break;
	}
	int hit = 0;
	for (auto &sl : s->symbols) {
		if (sl.name != name) continue;
		sl.worldSize     = (worldSize > 0.0) ? worldSize : 0.0;
		sl.worldMinWorld = minWorld;
		sl.worldMinPx    = minPx;
		hit++;
	}
	if (hit) {
		symbolRescaleCB(nullptr, 0, s, nullptr);      // the ONE sizer: apply it now, not next frame
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	}
	return hit;
}

GMTVTK_API int gmtvtk_remove_symbols_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !*name) return 0;
	sceneDeleteGroup(s, { GroupChild(GroupChild::SymbolLayer, std::string(name)) });
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);   // see gmtvtk_add_meca_h
	return 1;
}

// =================================================================================================
//  Reprojection of the window's VECTOR content (Tools > Project, src/project.jl).
//
//  Mirone's gdal_project.m warps the raster and then re-projects the figure's lines, patches and
//  text into the result; the same must happen here, except the result lands in THIS window (the
//  derived-variable display law), so the elements are moved IN PLACE rather than copied.
//
//  The host owns the projection maths (GMT.jl/PROJ), so the split is: read every vector point out,
//  let the host transform them, write them back. Read and write walk the SAME list in the SAME
//  order through ONE visitor below — the write is only correct because of that, so never grow a
//  second walk for either half.
//
//  Symbol layers are the one special case: their points are stored with the window's x aspect scale
//  already baked in (addSymbols: x*xfac), so they are un-baked on the way out and re-baked on the
//  way in — always against the xfac in force AT THAT MOMENT, which a reprojection changes (see
//  sceneRederiveScales). That is why the host reads BEFORE adopting the warped raster and writes
//  AFTER: each half then uses the factor that was true for it.
// =================================================================================================

// Visit the stored (x,y) of every vector element whose geometry is a plain point set. `fn(x, y)` may
// modify its arguments; the new values are stored only when `write`. Returns the number of points
// visited. NOT visited, because their geometry is not a point map that survives a warp: focal
// beachballs (a fixed-radius glyph), rulers (their labels are measured lengths) and image curtains
// (a texture hung on a track) — gmtvtk_vector_unmapped_h counts those so the host can say so.
template <class F>
static int sceneVisitVectorXY(Scene *s, bool write, F fn) {
	if (!s) return 0;
	int n = 0;
	const double xf = (s->xfac != 0.0) ? s->xfac : 1.0;
	for (auto &ov : s->overlays) {                       // GMTdataset line / point overlays
		vtkPoints *p = ov.baseLine ? ov.baseLine->GetPoints() : nullptr;
		if (!p) continue;
		for (vtkIdType i = 0, np = p->GetNumberOfPoints(); i < np; ++i, ++n) {
			double q[3]; p->GetPoint(i, q);
			fn(q[0], q[1]);
			if (write) p->SetPoint(i, q[0], q[1], q[2]);
		}
	}
	for (auto &sl : s->symbols) {                        // glyph layers — x is baked with xfac
		vtkPolyData *pd = symInputPD(sl);
		vtkPoints *p = pd ? pd->GetPoints() : nullptr;
		if (!p) continue;
		for (vtkIdType i = 0, np = p->GetNumberOfPoints(); i < np; ++i, ++n) {
			double q[3]; p->GetPoint(i, q);
			double x = q[0] / xf, y = q[1];
			fn(x, y);
			if (write) p->SetPoint(i, x * xf, y, q[2]);
		}
	}
	for (auto &pg : s->polys) {                          // drawn polygons / polylines / rects / faults
		if (pg.isMeca) continue;                         // a beachball patch is a glyph, not a shape
		for (auto &v : pg.v) { ++n; fn(v[0], v[1]); }
	}
	for (auto &tl : s->texts) { ++n; fn(tl.pos[0], tl.pos[1]); }   // label anchors
	return n;
}

// How many vector points gmtvtk_vector_points_get_h/_set_h will move.
GMTVTK_API int gmtvtk_vector_points_count_h(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	return sceneVisitVectorXY(s, false, [](double &, double &) {});
}

// Read them out as x0,y0,x1,y1,… (`cap` = capacity of `xy` in DOUBLES). Returns the point count
// written, or 0 if the buffer is too small.
GMTVTK_API int gmtvtk_vector_points_get_h(void *handle, double *xy, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xy) return 0;
	const int n = sceneVisitVectorXY(s, false, [](double &, double &) {});
	if (n <= 0 || cap < 2 * n) return 0;
	int k = 0;
	sceneVisitVectorXY(s, false, [xy, &k](double &x, double &y) { xy[k++] = x; xy[k++] = y; });
	return n;
}

// Write them back (same order, same count) and rebuild whatever is derived from them. `n` MUST be
// the count the matching _get_h returned; anything else is refused outright rather than scrambling
// half the scene.
GMTVTK_API int gmtvtk_vector_points_set_h(void *handle, const double *xy, int n) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xy || n <= 0) return 0;
	if (sceneVisitVectorXY(s, false, [](double &, double &) {}) != n) return 0;
	int k = 0;
	sceneVisitVectorXY(s, true, [xy, &k](double &x, double &y) { x = xy[k++]; y = xy[k++]; });
	for (auto &ov : s->overlays) {
		if (!ov.baseLine || !ov.baseLine->GetPoints()) continue;
		ov.baseLine->GetPoints()->Modified();
		ov.baseLine->Modified();
	}
	for (auto &sl : s->symbols) {
		vtkPolyData *pd = symInputPD(sl);
		if (!pd || !pd->GetPoints()) continue;
		pd->GetPoints()->Modified();
		pd->Modified();
	}
	// A polygon's drawn geometry (outline, filled face) is DERIVED from pg.v, so it is rebuilt
	// through the same polyRebuildLine every vertex edit uses — never by poking its polydata here.
	for (auto &pg : s->polys) {
		if (pg.isMeca) continue;
		polyRebuildLine(s, pg);
	}
	gmtvtk_refresh_fault_planes(handle);   // fault traces moved -> their dipping planes re-derive
	applyVE(s);                            // text anchors re-positioned + axes/labels + one Render
	return n;
}

// What this window holds that a reprojection CANNOT simply move, as "kind=count;…" (see the visitor
// above for why). Returns the total, so a caller can skip the message when there is nothing to say.
GMTVTK_API int gmtvtk_vector_unmapped_h(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	const int nm = (int)s->mecaBalls.size(), nr = (int)s->rulers.size(), nc = (int)s->curtains.size();
	if (buf && cap > 0) {
		const std::string t = "beachballs=" + std::to_string(nm) + ";rulers=" + std::to_string(nr) +
		                      ";curtains=" + std::to_string(nc);
		const int k = std::min((int)t.size(), cap - 1);
		std::memcpy(buf, t.c_str(), k);
		buf[k] = '\0';
	}
	return nm + nr + nc;
}

// DO NOT RE-ADD a `gmtvtk_rescale_scene_h` export here. There was one, called by src/project.jl
// AFTER the warped raster had been adopted — a second, half implementation of "put a new raster on
// screen in its own frame", running after the re-frame had already pinned `viewBounds` and fitted
// the camera in the OLD scaled space. On screen: the surface shrank to a speck and the near/far
// planes sliced a depth slab out of it. The work now lives inside the ONE adopt transition
// (`sceneRederiveScales`, called by gmtvtk_show_new_element_h BEFORE it re-frames), so no caller
// has to know the window's drawing scales exist, and no caller can get the order wrong.

// Set the window's VIEW MODE: 0 = 3-D perspective, 1 = flat 2-D map, 2 = globe (the geographic
// orthographic projection), 3 = cube (PROJ's quadrilateralized spherical cube, +proj=qsc). The SAME
// switch the toolbar's view-mode flyout drives, exported so the host can drive it too (session
// restore, scripts, the GUI tests). Both BODY modes are refused for data that is not geographic —
// there is no lon/lat to put on a sphere or a cube — and the refusal is reported, not silently
// swallowed: returns 1 when the window is in the requested mode afterwards, else 0.
GMTVTK_API int gmtvtk_set_view_mode_h(void *scene, int mode) {
	Scene *s = (Scene*)scene;
	if (!s || !sceneAlive(s)) return 0;
	if (igViewIsBody(mode) && activeGridGeog(s) == 0) return 0;
	sceneSetViewMode(s, mode);
	const int now = s->globe ? (s->cube ? IGVIEW_CUBE : IGVIEW_GLOBE)
	                        : (s->flat2d ? IGVIEW_FLAT2D : IGVIEW_3D);
	return (now == mode) ? 1 : 0;
}

// … and read it back (same encoding). Lets the host ask what the window is showing without
// duplicating the four-state rule on its side.
GMTVTK_API int gmtvtk_get_view_mode_h(void *scene) {
	Scene *s = (Scene*)scene;
	if (!s || !sceneAlive(s)) return 0;
	return s->globe ? (s->cube ? IGVIEW_CUBE : IGVIEW_GLOBE)
	                : (s->flat2d ? IGVIEW_FLAT2D : IGVIEW_3D);
}

// THE QSC WARP, handed over from Julia — the projection this library never computes itself.
// `n` is the side of the square sample grid, `fwd` its n*n*2 doubles mapping a regular (a,b) grid in
// [-1,1]^2 (a cube face's gnomonic coordinates) to QSC's own face coordinates (u,v), and `inv` the
// same grid the other way. One table serves all six faces and every window — the warp is a constant
// of the projection, not a per-scene setting — so this is called once per session (src/cube.jl) and
// simply overwrites what was there. n < 2 clears it, which leaves the cube mode drawing the plain
// gnomonic cube rather than refusing to work.
GMTVTK_API void gmtvtk_set_cube_warp(int n, const double *fwd, const double *inv) {
	if (n < 2 || !fwd || !inv) { g_cubeWarpN = 0; g_cubeWarpFwd.clear(); g_cubeWarpInv.clear(); return; }
	const size_t cnt = (size_t)n * (size_t)n * 2;
	g_cubeWarpFwd.assign(fwd, fwd + cnt);
	g_cubeWarpInv.assign(inv, inv + cnt);
	g_cubeWarpN = n;
}

// Clamp / unclamp a vector element to the ground BY NAME, through the SAME lineSetClamped the
// handle's "Clamp to ground" item runs. Exported because the IMPORTER is what knows whether a
// dataset has a z of its own: an x,y feature (a coastline, a plate boundary) hands over its raw
// vertices — z = 0, which is its true source z and what a release must give back — and then asks for
// the clamp here. It never drapes the points itself; there is ONE clamp implementation and this is
// the door to it. `name` matches an overlay's name or a group tag; returns the number of elements
// switched (0 = nothing matched, or no grid to clamp to).
// Mark the overlay named `name` (the most recently added one, when several share it) as a GSHHG
// coastline plotted at resolution `res` — its line menu then offers "Mask > Land/Ocean".
GMTVTK_API int gmtvtk_overlay_set_coastres_h(void *scene, const char *name, const char *res) {
	Scene *s = (Scene*)scene;
	if (!s || !sceneAlive(s) || !name || !name[0] || !res) return 0;
	for (auto it = s->overlays.rbegin(); it != s->overlays.rend(); ++it) {
		if (it->name != name) continue;
		it->coastRes = res;
		return 1;
	}
	return 0;
}

// Mark the overlay named `name` (the most recently added one, when several share it) as a GUIDE line
// of tool dialog `tool` (Overlay::pickTool): its menu offers `label`, which sends that dialog the
// request `verb` with the line's name — what the dialog's own pickline_ button does — and drops
// "Clamp to ground", "Fill polygons" and "Show names". Returns 1 when the overlay was found.
GMTVTK_API int gmtvtk_overlay_set_tool_pick_h(void *scene, const char *name, const char *tool,
                                              const char *verb, const char *label) {
	Scene *s = (Scene*)scene;
	if (!s || !sceneAlive(s) || !name || !name[0] || !tool || !tool[0] || !verb || !verb[0]) return 0;
	for (auto it = s->overlays.rbegin(); it != s->overlays.rend(); ++it) {
		if (it->name != name) continue;
		it->pickTool = tool;
		it->pickVerb = verb;
		it->pickLabel = label ? label : "";
		return 1;
	}
	return 0;
}

// Tool dialog `tool` has scene footprints on this window: a plain left click in the view is sent to it as
// what=<verb>, px, py (Scene::clickTools, GLView::mouseReleaseEvent). An empty `verb` takes `tool` off.
GMTVTK_API int gmtvtk_set_click_tool_h(void *scene, const char *tool, const char *verb) {
	Scene *s = (Scene*)scene;
	if (!s || !sceneAlive(s) || !tool || !tool[0]) return 0;
	const std::string t(tool), v(verb ? verb : "");
	auto &L = s->clickTools;
	L.erase(std::remove_if(L.begin(), L.end(), [&t](const std::pair<std::string, std::string> &p) { return p.first == t; }), L.end());
	if (!v.empty()) L.emplace_back(t, v);
	return 1;
}

// Mark every overlay named (or grouped as) `name` as a RIVER NETWORK (Overlay::riverNet): its
// right-click menu then offers "Save this river and its upstream network…". Returns how many.
GMTVTK_API int gmtvtk_overlay_set_river_net_h(void *scene, const char *name) {
	Scene *s = (Scene*)scene;
	if (!s || !sceneAlive(s) || !name || !name[0]) return 0;
	int n = 0;
	for (auto &o : s->overlays)
		if (o.name == name || o.groupName == name) { o.riverNet = true; ++n; }
	return n;
}

// ONE COLOUR PER SEGMENT on the overlay named `name` (Overlay::segRGB, overlaySetSegColors): `rgb` =
// n*3 bytes, n = its segment count, in segment order; `rgb` NULL (or n 0) = back to its line colour.
// Returns 1 done, 0 no such overlay or n is not its segment count.
GMTVTK_API int gmtvtk_overlay_seg_colors_h(void *scene, const char *name, const unsigned char *rgb, int n) {
	Scene *s = (Scene*)scene;
	if (!s || !sceneAlive(s) || !name || !name[0]) return 0;
	for (auto &o : s->overlays) {
		if (o.name != name || !o.actor) continue;
		if (rgb && n != o.nseg) return 0;
		overlaySetSegColors(s, o, (rgb && n > 0) ? rgb : nullptr);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return 1;
	}
	return 0;
}

GMTVTK_API int gmtvtk_line_clamp_h(void *scene, const char *name, int on) {
	Scene *s = (Scene*)scene;
	if (!s || !sceneAlive(s) || !name || !name[0]) return 0;
	int n = 0;
	for (auto &o : s->overlays) {
		if (!o.actor || (o.name != name && o.groupName != name)) continue;
		LineRef lr{ LK_Overlay, o.actor.Get() };
		const bool was = lineIsClamped(s, lr);
		lineSetClamped(s, lr, on != 0);
		if (lineIsClamped(s, lr) != was) ++n;
	}
	for (auto &p : s->polys) {
		if (!p.line || (p.name != name && p.groupName != name)) continue;
		LineRef lr{ LK_Polygon, p.line.Get() };
		const bool was = lineIsClamped(s, lr);
		lineSetClamped(s, lr, on != 0);
		if (lineIsClamped(s, lr) != was) ++n;
	}
	return n;
}

// Register the Julia side of the movie tool (Tools > Make movie). See JuliaMovieFn in 30_app.cpp for
// the "key=value" block the dialog sends. nullptr detaches.
GMTVTK_API void gmtvtk_set_movie_callback(JuliaMovieFn fn) {
	g_juliaMovie = fn;
}

// STOP A RUNNING MOVIE. The render loop lives in the host (src/moviedlg.jl), one frame callback per
// frame, so the only thing a Stop button can do is RAISE A FLAG that the loop reads between frames —
// it must not kill anything mid-encode. The flag is set by the Cinema tab's "Stop" and cleared by its
// "Go"; the host asks for it with gmtvtk_movie_aborted_h and ends the run itself, which is what makes
// the partial file and the progress bar get cleaned up by the code that owns them.
static int g_movieAbort = 0;
GMTVTK_API void gmtvtk_movie_abort_h(int on) { g_movieAbort = on ? 1 : 0; }
GMTVTK_API int  gmtvtk_movie_aborted_h(void) { return g_movieAbort; }

// Open Tools > Make movie on this window, the same dialog the menu entry opens (one constructor, so
// the menu and this cannot drift). Returns 1 when it is up, 0 when the window is gone or the .ui
// could not be loaded. Its counterpart for the cube slider is gmtvtk_show_cube_layer_dialog.
GMTVTK_API int gmtvtk_open_movie_dialog_h(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return 0;
	auto it = g_movieDlgs.find(s);
	if (it != g_movieDlgs.end()) { it->second->unpark(); return 1; }   // the SAME dialog the menu opens
	MovieDialog *m = new MovieDialog(s->widget ? s->widget->window() : nullptr, s);
	if (!m->dlg) { delete m; return 0; }
	QObject::connect(m->dlg, &QObject::destroyed, [m] { delete m; });
	m->dlg->show();
	return 1;
}

// --- movie annotations: frame labels (GMT movie -L) and progress indicators (-P) ------------------
//
// The look/placement fields arrive here already resolved: the GMT-style spec (`-Lf+jTL+gwhite`, or
// the keyword form) is parsed ONCE, in Julia (src/movie.jl), so the two option surfaces cannot drift
// into two different readings of the same modifier. Every geometric argument is in PIXELS of the
// render window; 0 means "GMT's default for this kind", resolved at layout time where the render size
// is known. Colour arrays are 3 doubles in 0..1; pass NULL to leave a default in place.
//
// Returns the new annotation's id (> 0), or 0 if the window is gone. The id is stable for the life of
// the element and never reused.
GMTVTK_API int gmtvtk_anno_add_h(void *handle, const char *name, int isProgress, int source,
                                 int style, int annot, int just,
                                 double offx, double offy, double width,
                                 double fontsize, const double *fontrgb,
                                 int hasFill, const double *fillrgb,
                                 int hasPen, const double *penrgb, double penwidth,
                                 double clearance, int rounded,
                                 int hasFg, const double *fgrgb, double fgwidth,
                                 int hasBg, const double *bgrgb, double bgwidth) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return 0;
	MovieAnno a;
	a.name      = (name && *name) ? name : (isProgress ? "Progress" : "Label");
	a.progress  = isProgress != 0;
	a.source    = source;
	a.style     = (style < 0) ? 0 : (style > 5 ? 5 : style);
	a.annot     = annot != 0;
	a.just      = (just < 0) ? 0 : (just > 8 ? 8 : just);
	a.offx      = offx;      a.offy = offy;      a.width = width;
	a.fontsize  = fontsize;  a.clearance = clearance;  a.rounded = rounded != 0;
	a.hasFill   = hasFill != 0;
	a.hasPen    = hasPen != 0;   a.penwidth = penwidth;
	a.hasFg     = hasFg != 0;    a.fgwidth  = fgwidth;
	a.hasBg     = hasBg != 0;    a.bgwidth  = bgwidth;
	if (fontrgb) annoCopyRGB(a.fontrgb, fontrgb);
	if (fillrgb) annoCopyRGB(a.fillrgb, fillrgb);
	if (penrgb)  annoCopyRGB(a.penrgb,  penrgb);
	if (fgrgb)   annoCopyRGB(a.fgrgb,   fgrgb);
	if (bgrgb)   annoCopyRGB(a.bgrgb,   bgrgb);
	return movieAnnoAdd(s, a);
}

// Push one frame's state into an annotation. `id <= 0` addresses EVERY annotation in the window,
// which is what a movie frame does: one call updates the whole set. `text` may be NULL (leave the
// string alone) and `haveFrac` = 0 leaves the progress fraction alone.
GMTVTK_API int gmtvtk_anno_set_h(void *handle, int id, const char *text, double frac, int haveFrac) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return 0;
	return movieAnnoSet(s, id, text, frac, text != nullptr, haveFrac != 0) ? 1 : 0;
}

GMTVTK_API int gmtvtk_anno_remove_h(void *handle, int id) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return 0;
	return movieAnnoRemove(s, id) ? 1 : 0;
}

// How many annotations this window carries, so the host can tell "nothing to update" from "the window
// is gone" (-1).
GMTVTK_API int gmtvtk_anno_count_h(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return -1;
	return (int)s->movieAnnos.size();
}

// Drain Qt's OWN diagnostics — everything above debug/info since the last call — into `buf` as one
// line each, and clear them. Each is reported as "Qt ERROR: …", because that is what they are: a
// defect in this code that did not stop the program. They went to stderr, nothing read them, and a
// test run stayed green with "QThreadStorage: entry 2 destroyed before end of thread" in its output.
// The host records them where its own failures go (the sink runtests.jl asserts on, so they FAIL the
// run). Returns the number of BYTES written (0 = nothing pending);
// the messages are dropped whether or not they fit, so a full buffer cannot wedge the queue.
GMTVTK_API int gmtvtk_take_messages(char *buf, int cap) {
	if (!buf || cap <= 0) { g_qtMessages.clear(); return 0; }
	std::string all;
	for (const std::string &m : g_qtMessages) { all += m; all += '\n'; }
	g_qtMessages.clear();
	const int n = (int)std::min<size_t>(all.size(), (size_t)cap - 1);
	memcpy(buf, all.data(), (size_t)n);
	buf[n] = '\0';
	return n;
}

// Headless mode: 1 = a test run, so no QMessageBox may block it or cover the screen. Every modal is
// intercepted as it is shown, its title+text recorded like any other error (drained by
// gmtvtk_take_messages, which makes the suite fail on it), and dismissed. 0 = normal interactive
// behaviour, dialogs and all. See EnterDefocusFilter (30_app.cpp).
GMTVTK_API void gmtvtk_set_headless(int on) {
	g_headless = (on != 0);
}

// Tear Qt down in the right order — see appShutdown (30_app.cpp) for WHY this exists. Called from
// Julia's atexit, on the main thread, before the C runtime starts running static destructors.
// Safe to call twice, and safe to call when no window was ever opened.
GMTVTK_API void gmtvtk_shutdown(void) {
	appShutdown();
}

// Remove the overlay(s) called `name` — ONE element, matched by its own name rather than by the
// group it hangs under. gmtvtk_remove_overlay_group_h deletes a whole tagged group, which is the
// wrong tool when several elements share one group and only one of them is being replaced: every
// satellite track hangs under "Satellite tracks", so removing by group would take them all.
//
// Deletion itself goes through sceneDeleteGroup like every other removal in this file — this only
// resolves a name to an actor. Returns how many were removed.
GMTVTK_API int gmtvtk_remove_overlay_named_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !name || !*name) return 0;
	const std::string want = name;
	std::vector<GroupChild> kill;
	for (auto &o : s->overlays)
		if (o.actor && o.name == want) kill.push_back(GroupChild(GroupChild::Overlays, o.actor.Get()));
	if (kill.empty()) return 0;
	const int n = (int)kill.size();
	sceneDeleteGroup(s, kill);
	rebuildSceneObjects(s);
	return n;
}

// Draw a named vector overlay as a TUBE instead of a screen-space line, and tell the globe how far
// above the surface it stands. Both halves belong to the same act, which is why they are one call:
// a line is drawn as a tube exactly when it is real 3-D geometry, and real 3-D geometry standing off
// the planet is also what the globe's clip plane has to stop cutting short.
//
//   radius : tube radius in EARTH RADII — the same unit, and by default the same number
//            (kCurveTubeR = 0.006), as the field-line dialog's own thickness box. <= 0 puts the
//            element back to a plain line.
//   lift   : > 0 marks this curve as standing OFF the planet. Such a curve is given no globe clip
//            plane at all, exactly as the field lines have none: it is solid geometry against a
//            solid sphere, so the depth buffer occludes it — including the arcs that carry on
//            around the limb, which the centre plane used to cut off. 0 = an ordinary surface
//            vector, clipped exactly as every other one in the app still is.
//
// ADDITIVE ON PURPOSE: this touches one named element after it exists. `addOverlay` — 24 parameters
// and every vector in the application flowing through it — is not modified, so no existing caller's
// pipeline or clipping changes in any way.
GMTVTK_API int gmtvtk_overlay_tube_h(void *handle, const char *name, double radius, double lift) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !sceneAlive(s) || !name) return 0;
	const std::string want = name;
	int hit = 0;
	for (auto &o : s->overlays) {
		if (!o.actor || !o.baseLine) continue;
		if (o.name != want && o.groupName != want) continue;
		if (!o.actor->GetMapper()) continue;
		o.tubeRadius = (radius > 0.0) ? radius : 0.0;
		o.clipLift   = (lift   > 0.0) ? lift   : 0.0;
		if (o.tubeRadius > 0.0) {
			// makeCurveTube / curveTubeLook (10_geometry.cpp) — literally the field lines' tube.
			// The radius arrives in EARTH RADII, the unit magfield3d.ui's own box uses, and is
			// converted here to the world units this scene draws in (globeR = one Earth radius).
			const double rw = o.tubeRadius * (s->globeR > 0.0 ? s->globeR : 1.0);
			o.tubeFlt = makeCurveTube(o.baseLine, rw);
			curveTubeLook(o.actor);
			// The width the Width control scales this radius about (overlaySetLineWidth).
			const double lw = o.actor->GetProperty()->GetLineWidth();
			o.tubeRefWidth = (lw > 0.0) ? lw : 1.0;
		}
		else o.tubeFlt = nullptr;                  // back to the line it was built as
		// overlayRefreshSource (50_scene.cpp) seats the mapper on whatever this element now wears —
		// tube or raw line — and puts the globe transform back around it, in the right order. The
		// same function a line-style edit goes through, so the two cannot handle it differently.
		overlayRefreshSource(s, o);
		hit++;
	}
	if (hit) {
		sceneGlobeAimClip(s);            // aim the new per-actor plane before the next frame
		applyVectorStacking(s);          // a tube is real geometry: let the depth buffer own it
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	}
	return hit;
}

// What a named IMAGE handle actually IS inside the renderer, so a "it is checked but I see nothing"
// report can be MEASURED instead of guessed: out[0] found, out[1] actor visibility, out[2] zpos,
// out[3..8] the actor's world bounds, out[9] its drawn z scale, out[10] whether the renderer holds
// it. Returns 1 when the name matched an image extra.
GMTVTK_API int gmtvtk_image_probe_h(void *handle, const char *name, double *out) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !out) return 0;
	for (auto &ex : s->extras) {
		if (!ex.isImage || ex.name != name) continue;
		double b[6] = {0,0,0,0,0,0};
		if (ex.actor) ex.actor->GetBounds(b);
		out[0] = 1.0;
		out[1] = ex.actor ? (double)ex.actor->GetVisibility() : -1.0;
		out[2] = ex.zpos;
		for (int i = 0; i < 6; ++i) out[3 + i] = b[i];
		out[9]  = layerZScale(s, kAxesOwnerBase);
		out[10] = (ex.actor && s->ren && s->ren->HasViewProp(ex.actor)) ? 1.0 : 0.0;
		vtkActor *a = vtkActor::SafeDownCast(ex.actor);
		out[11] = a && a->GetProperty() ? a->GetProperty()->GetOpacity() : -1.0;
		out[12] = a && a->GetTexture() ? 1.0 : 0.0;
		out[13] = a && a->GetMapper() ? (double)a->GetMapper()->GetInput()->GetNumberOfPoints() : -1.0;
		// ...and where the BASE is standing, so "above/below" can be compared instead of assumed.
		double bb[6] = {0,0,0,0,0,0};
		if (vtkProp3D *bp = surfProp(s)) bp->GetBounds(bb);
		out[14] = bb[4];  out[15] = bb[5];
		out[16] = (s->drape && s->drape->GetVisibility()) ? 1.0 : 0.0;
		if (s->drape) { double db[6]; s->drape->GetBounds(db); out[17] = db[4]; out[18] = db[5]; }
		return 1;
	}
	return 0;
}

// CLICK a Scene Objects row's checkbox, exactly as the user does — the widget itself, through Qt's
// own signal, not the by-name C setter (which bypasses every row handler and so never exercised the
// path that crashed). `label` is the row's text ("LongBeach", "z", "Color Bar", …), matched on the
// first row that carries it. Returns 1 if a row was clicked.
GMTVTK_API int gmtvtk_scene_row_click_h(void *handle, const char *label, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !label || !s->objPanel) return 0;
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	if (!tree) return 0;
	const QString want = QString::fromUtf8(label);
	QTreeWidgetItemIterator it(tree);
	for (; *it; ++it) {
		QWidget *w = tree->itemWidget(*it, 0);
		if (!w) continue;
		bool hit = false;
		for (QLabel *l : w->findChildren<QLabel*>()) if (l->text() == want) { hit = true; break; }
		if (!hit) continue;
		QCheckBox *cb = w->findChild<QCheckBox*>();
		if (!cb) continue;
		cb->setChecked(on != 0);            // fires the row's own handler, like a click
		return 1;
	}
	return 0;
}

// A raster layer's OPACITY (0..1): the window's own grid when `name` is empty or is its own name,
// else the dropped layer of that name — its surface and, if it has one, its drape together, so a
// draped map fades as one layer. Returns 1 if a layer was found.
GMTVTK_API int gmtvtk_layer_opacity_h(void *handle, const char *name, double opacity) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	const double a = std::clamp(opacity, 0.0, 1.0);
	const std::string nm = name ? name : "";
	int hit = 0;
	// The value lives in the layer's LOOK, which applySurfStyle applies to every actor of that layer —
	// so a level-of-detail tile meshed or re-added later comes back just as see-through. What is on
	// screen now is set directly, and styleGen moves so cached tiles are restyled when they return.
	if (nm.empty() || nm == s->surfName) {
		s->look.opacity = a;
		if (s->surf) s->surf->GetProperty()->SetOpacity(a);
		for (auto &t : s->tiles) if (t) t->GetProperty()->SetOpacity(a);
		if (s->drape) s->drape->GetProperty()->SetOpacity(a);
		hit = (s->surf || !s->tiles.empty()) ? 1 : 0;
	}
	else {
		for (auto &ex : s->extras) {
			if (ex.name != nm) continue;
			ex.look.opacity = a;
			if (ex.actor) ex.actor->GetProperty()->SetOpacity(a);
			if (ex.drape) ex.drape->GetProperty()->SetOpacity(a);
			hit = 1;
		}
	}
	if (hit) ++s->styleGen;
	if (hit && s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return hit;
}

// The same click, on the row called `label` INSIDE the group row called `group` — the way to reach
// one layer's own "Axes" or "Color Bar", which every layer's group carries under the same label.
// Searches the group's whole subtree (groups nest). Returns 1 if a row was clicked.
GMTVTK_API int gmtvtk_scene_child_row_click_h(void *handle, const char *group, const char *label, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !group || !label || !s->objPanel) return 0;
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	if (!tree) return 0;
	const QString wantGroup = QString::fromUtf8(group), want = QString::fromUtf8(label);
	auto rowHas = [tree](QTreeWidgetItem *item, const QString &text) {
		QWidget *w = tree->itemWidget(item, 0);
		if (!w) return false;
		for (QLabel *l : w->findChildren<QLabel*>()) if (l->text() == text) return true;
		return false;
	};
	std::function<QCheckBox *(QTreeWidgetItem *)> findIn = [&](QTreeWidgetItem *parent) -> QCheckBox * {
		for (int i = 0; i < parent->childCount(); ++i) {
			QTreeWidgetItem *c = parent->child(i);
			if (rowHas(c, want))
				if (QWidget *w = tree->itemWidget(c, 0))
					if (QCheckBox *cb = w->findChild<QCheckBox*>()) return cb;
			if (QCheckBox *cb = findIn(c)) return cb;
		}
		return nullptr;
	};
	for (QTreeWidgetItemIterator it(tree); *it; ++it) {
		if (!rowHas(*it, wantGroup)) continue;
		if (QCheckBox *cb = findIn(*it)) {
			cb->setChecked(on != 0);        // the row's own handler, like a click
			return 1;
		}
	}
	return 0;
}

// The Scene Objects name of the grid ON DISPLAY in window `handle` ("" = the base surface):
// activeGridName, the resolver the colour bar, the Z axis and the hover readout use. THE answer to
// "which grid does a Grid Tool work on" for the host (InteractiveGMT._active_grid) — a tool that took
// the base grid instead contoured the bathymetry under a travel-time layer.
GMTVTK_API const char *gmtvtk_active_grid_name_h(void *handle) {
	static std::string out;
	Scene *s = static_cast<Scene *>(handle);
	out = sceneAlive(s) ? activeGridName(s) : std::string();
	return out.c_str();
}

// The PRIMARY surface's Scene Objects name (s->surfName; "" for an unnamed base or no window). The
// row-removed callback asks it to tell the base row from an extra: the base is not in the host's
// object registry, its data lives in the window's figure.
GMTVTK_API const char *gmtvtk_base_name_h(void *handle) {
	static std::string out;
	Scene *s = static_cast<Scene *>(handle);
	out = sceneAlive(s) ? s->surfName : std::string();
	return out.c_str();
}

// WHAT THE WINDOW IS SHOWING, of any kind -- what Info ("i") describes. The visible grid layer when
// there is one (resolveActiveGrid, the readout's and colour bar's resolver); otherwise the TOPMOST
// VISIBLE IMAGE, by the image pile's own rule (greatest zpos, later extras win a tie -- as
// resolveActivePalette), then the primary image. Returns 1 = grid, 2 = image, 0 = nothing on screen;
// `out` gets its Scene Objects name ("" = the base surface, as gmtvtk_active_grid_name_h).
GMTVTK_API int gmtvtk_active_element_h(void *handle, char *out, int cap) {
	if (out && cap > 0) out[0] = '\0';
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return 0;
	auto put = [out, cap](const std::string &nm) {
		if (out && cap > 0) {
			const int n = std::min<int>((int)nm.size(), cap - 1);
			memcpy(out, nm.data(), n);
			out[n] = '\0';
		}
	};
	// An image OVER the grids is what is shown: asked of THE resolver (seenImageAt) at the middle of
	// the view — the camera's focal point — so Info describes what the readout reads there.
	if (sceneHasVisibleGrid(s) && s->ren && s->ren->GetActiveCamera()) {
		double fp[3];
		s->ren->GetActiveCamera()->GetFocalPoint(fp);
		const double gx = (s->xfac != 0.0) ? s->xfac : 1.0;
		const SeenImage si = seenImageAt(s, fp[0] / gx, fp[1]);
		if (si.valid) {
			put(si.ex ? si.ex->name : s->surfName);
			return 2;
		}
	}
	if (sceneHasVisibleGrid(s)) {
		put(activeGridName(s));
		return 1;
	}
	const ExtraObj *best = nullptr;
	for (auto &ex : s->extras) {
		if (!ex.isImage || !ex.actor || !ex.actor->GetVisibility()) continue;
		if (!best || ex.zpos >= best->zpos) best = &ex;
	}
	if (best) {
		put(best->name);
		return 2;
	}
	if (s->imageOnly && surfProp(s) && surfProp(s)->GetVisibility()) {
		put(s->surfName);
		return 2;
	}
	return 0;
}

// WHAT IS DISPLAYED AT A MAP POINT (true x, y): 2 = an image (seenImageAt — the image the eye sees
// there, above any grid it covers), 1 = the visible grid layer, 0 = nothing. `out` gets its Scene
// Objects name ("" = the base surface). Roi Crop asks it at the rectangle's centre, so a crop takes
// what the user is looking at, the same thing the hover readout reads there.
GMTVTK_API int gmtvtk_displayed_at_h(void *handle, double x, double y, char *out, int cap) {
	if (out && cap > 0) out[0] = '\0';
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return 0;
	auto put = [out, cap](const std::string &nm) {
		if (out && cap > 0) {
			const int n = std::min<int>((int)nm.size(), cap - 1);
			memcpy(out, nm.data(), n);
			out[n] = '\0';
		}
	};
	const SeenImage si = seenImageAt(s, x, y);
	if (si.valid) {
		put(si.ex ? si.ex->name : s->surfName);
		return 2;
	}
	if (sceneHasVisibleGrid(s)) {
		put(activeGridName(s));
		return 1;
	}
	return 0;
}

// The CRS selector (73_crsselect.cpp): its one data callback (src/crsselect.jl). nullptr to detach.
GMTVTK_API void gmtvtk_set_crs_select_callback(JuliaCrsFn fn) {
	g_juliaCrs = fn;
}

// Open the CRS selector, modal, over the window `handle` (NULL = no parent), `initial` preselected.
// Returns 1 and the chosen authority ID ("EPSG:3763") in `out`, 0 when cancelled or it failed.
GMTVTK_API int gmtvtk_crs_select(void *handle, const char *initial, char *out, int cap) {
	if (out && cap > 0) out[0] = '\0';
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	QWidget *parent = sceneAlive(s) ? s->win : nullptr;
	QString chosen;
	if (!crsSelectDialog(parent, QString::fromUtf8(initial ? initial : ""), chosen)) return 0;
	const QByteArray b = chosen.toUtf8();
	if (!out || cap <= b.size()) return 0;
	memcpy(out, b.constData(), b.size());
	out[b.size()] = '\0';
	return 1;
}

// THE CRASH REPORT, at the start after a session that died (src/crashreport.jl builds it). `summary` is
// the text shown (selectable, and Copy-able as the details), `zip` the report file, `email` where to
// send it, `mailto` a mailto: link with subject and text already filled in. "Send e-mail..." opens the
// mail program with that link AND an Explorer window with the zip selected, to attach it. No mail
// program (webmail): "Copy address" + "Open folder" do the same by hand. The dialog stays open after
// those two, so both can be used. Returns 1 when the user chose to send, 0 otherwise.
GMTVTK_API int gmtvtk_crash_report_dialog(const char *summary, const char *zip, const char *email, const char *mailto) {
	ensureApp();
	const QString zp   = QString::fromUtf8(zip ? zip : "");
	const QString addr = QString::fromUtf8(email ? email : "");
	QMessageBox box;
	box.setIcon(QMessageBox::Warning);
	box.setWindowTitle("iGMT closed unexpectedly");
	box.setText("iGMT closed unexpectedly the last time it was used.\n\n"
	            "A crash report was saved. Please e-mail it to\n\n    " + addr + "\n\n"
	            "so the cause can be found and fixed. Attach this file to the e-mail:\n\n    " +
	            QDir::toNativeSeparators(zp) + "\n\n"
	            "\"Send e-mail...\" opens your mail program and the folder with the file. If you use webmail, "
	            "use \"Copy address\" and \"Open folder\" instead.");
	box.setDetailedText(QString::fromUtf8(summary ? summary : ""));
	QPushButton *send = box.addButton("Send e-mail...", QMessageBox::AcceptRole);
	QPushButton *copy = box.addButton("Copy address", QMessageBox::ActionRole);
	QPushButton *dir  = box.addButton("Open folder", QMessageBox::ActionRole);
	box.addButton("Close", QMessageBox::RejectRole);
	box.setDefaultButton(send);
	auto showFile = [&]() {
#ifdef _WIN32
		QProcess::startDetached("explorer.exe", { "/select,", QDir::toNativeSeparators(zp) });
#else
		QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(zp).absolutePath()));
#endif
	};
	// every button closes a QMessageBox: Copy / Open folder do their job and show it again
	for (;;) {
		box.exec();
		QAbstractButton *c = box.clickedButton();
		if (c == copy) {
			QApplication::clipboard()->setText(addr);
			continue;
		}
		if (c == dir) {
			showFile();
			continue;
		}
		if (c == send) {
			QDesktopServices::openUrl(QUrl(QString::fromUtf8(mailto ? mailto : ""), QUrl::TolerantMode));
			showFile();
			return 1;
		}
		return 0;
	}
}

// --- test-only hooks for the fault-trace endpoint logic (exercised by the Julia test suite) -------
// Compiled ONLY into gmtvtk_test.dll (GMTVTK_TEST_API, set by the gmtvtk_test CMake target).
// The production gmtvtk.dll never sees these symbols at all — not hidden, not exported.
#ifdef GMTVTK_TEST_API

// test hook: a KEY PRESS on the window's view, the user's way — a real QKeyEvent sent to the GL widget,
// so it runs through GLView::keyPressEvent exactly as the keyboard does (Qt::Key value, no modifiers).
// Returns 1 when the event was delivered.
GMTVTK_API int gmtvtk_view_key_test(void *scene, int qtKey) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !s->widget) return 0;
	QKeyEvent press(QEvent::KeyPress, qtKey, Qt::NoModifier);
	QApplication::sendEvent(s->widget, &press);
	QKeyEvent release(QEvent::KeyRelease, qtKey, Qt::NoModifier);
	QApplication::sendEvent(s->widget, &release);
	return 1;
}

// test hook: set a colour bar's labels THE USER'S WAY — a left click on the "Color Bar" row (the
// first one at all when `group` is empty, else the one inside the group row called `group`), then
// "Labels…" from the menu that opens, then the two boxes of the dialog filled with `xl` / `yl` and
// OK. Every step is the real widget getting the real event; the menu and the dialog run their own
// modal loops, so the next step is queued from inside the previous one. Returns 1 when the dialog
// was reached and accepted, 0 when a step found nothing (-1 no row, -2 no menu item, -3 no dialog).
GMTVTK_API int gmtvtk_colorbar_labels_test(void *handle, const char *group, const char *xl, const char *yl) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s || !s->objPanel) return 0;
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	if (!tree) return 0;
	const QString wantGroup = QString::fromUtf8(group ? group : "");
	auto labelOf = [tree](QTreeWidgetItem *it, const QString &text) -> ClickableLabel * {
		QWidget *w = tree->itemWidget(it, 0);
		if (!w) return nullptr;
		for (QLabel *l : w->findChildren<QLabel*>())   // (ClickableLabel has no Q_OBJECT of its own)
			if (l->text() == text)
				if (auto *c = dynamic_cast<ClickableLabel *>(l)) return c;
		return nullptr;
	};
	ClickableLabel *row = nullptr;
	for (QTreeWidgetItemIterator it(tree); *it && !row; ++it) {
		if (!wantGroup.isEmpty()) {
			if (!labelOf(*it, wantGroup)) continue;
			std::function<ClickableLabel *(QTreeWidgetItem *)> findIn = [&](QTreeWidgetItem *p) -> ClickableLabel * {
				for (int i = 0; i < p->childCount(); ++i) {
					if (ClickableLabel *l = labelOf(p->child(i), "Color Bar")) return l;
					if (ClickableLabel *l = findIn(p->child(i))) return l;
				}
				return nullptr;
			};
			row = findIn(*it);
		}
		else
			row = labelOf(*it, "Color Bar");
	}
	if (!row) return -1;
	int result = -2;
	const QString x = QString::fromUtf8(xl ? xl : ""), y = QString::fromUtf8(yl ? yl : "");
	// The real gesture, tried until it goes through: with other GUI tests running beside this one
	// (the parallel runner), another window taking the focus closes the row's popup menu before the
	// timer reaches it, and one try came back -2 (no menu found). A missed try changed nothing (the
	// labels are written only on the dialog's OK), so trying again is safe.
	for (int attempt = 0; attempt < 10 && result != 1; ++attempt) {
		result = -2;
		QTimer::singleShot(50, [&result, x, y]() {             // inside the menu's exec
			auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
			QAction *pick = nullptr;
			if (m) for (QAction *a : m->actions()) if (a->text() == "Labels…") pick = a;
			if (!pick) { if (m) m->close(); return; }
			result = -3;
			QTimer::singleShot(50, [&result, x, y]() {         // inside the dialog's exec
				auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
				if (!d) return;
				const QList<QLineEdit *> e = d->findChildren<QLineEdit *>();
				if (e.size() < 2) { d->reject(); return; }
				e[0]->setText(x);
				e[1]->setText(y);
				result = 1;
				d->accept();
			});
			m->close();
			pick->trigger();
		});
		const QPoint c = row->rect().center();
		QMouseEvent press(QEvent::MouseButtonPress, QPointF(c), row->mapToGlobal(QPointF(c)),
		                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(row, &press);
		QApplication::processEvents();
		// A try whose menu vanished leaves its timer behind: let it fire on nothing before the next.
		if (result != 1) { QElapsedTimer w; w.start(); while (w.elapsed() < 150) QApplication::processEvents(); }
	}
	return result;
}

// test hooks: a colour bar's FONTS. ------------------------------------------------------------------
// A font as the tests spell it: "Family,size,bold,italic,#rrggbb".
static QString cbFontSpec(vtkTextProperty *tp) {
	if (!tp) return QString();
	double c[3]; tp->GetColor(c);
	return QString("%1,%2,%3,%4,%5").arg(QString::fromLatin1(tp->GetFontFamilyAsString()))
	       .arg(tp->GetFontSize()).arg(tp->GetBold()).arg(tp->GetItalic())
	       .arg(QColor::fromRgbF(c[0], c[1], c[2]).name());
}

// What the bar ON SCREEN is drawn with, read off its own text actors (not the stored BarLabels):
// "ann=<spec>;annsame=<0|1>;lab=<spec>" — `ann` the first tick number, `annsame` 1 when every tick
// number wears that same font, `lab` the X label. `land` != 0 reads the Aquamoto Land bar instead.
// Two-pass like every string getter; 0 = no such bar.
GMTVTK_API int gmtvtk_colorbar_fonts_test(void *handle, int land, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s) return 0;   // (not sceneAlive: that registry is this dll's own copy, the window is the production dll's)
	const auto &labels = land ? s->aquaLandBarLabels : s->barLabels;
	const size_t nt    = land ? s->aquaLandBarValues.size() : s->barValues.size();
	if ((land ? !s->aquaLandBar : !s->bar) || nt == 0 || labels.size() < nt + 2) return 0;
	const QString ann = cbFontSpec(labels[0]->GetTextProperty());
	bool same = true;
	for (size_t i = 1; i < nt; ++i) same = same && cbFontSpec(labels[i]->GetTextProperty()) == ann;
	const std::string o = QString("ann=%1;annsame=%2;lab=%3").arg(ann).arg(same ? 1 : 0)
	                      .arg(cbFontSpec(labels[nt]->GetTextProperty())).toStdString();
	if (buf && cap > (int)o.size()) { memcpy(buf, o.data(), o.size()); buf[o.size()] = '\0'; }
	return (int)o.size();
}

// Fill the open "Color bar labels and fonts" dialog's two font blocks from specs ("" = leave that block
// as it is) and press OK. The colour goes through the block's own button and the QColorDialog it opens.
static bool cbFillFontsDialog(QDialog *d, const QString &labSpec, const QString &annSpec) {
	if (!d) return false;
	auto fill = [d](const QString &title, const QString &spec) -> bool {
		if (spec.isEmpty()) return true;
		const QStringList p = spec.split(',');
		if (p.size() != 5) return false;
		QGroupBox *g = nullptr;
		for (QGroupBox *b : d->findChildren<QGroupBox *>()) if (b->title() == title) g = b;
		if (!g) return false;
		QComboBox *cf = g->findChild<QComboBox *>();
		QSpinBox  *cs = g->findChild<QSpinBox *>();
		QPushButton *cc = g->findChild<QPushButton *>();
		QCheckBox *cb = nullptr, *ci = nullptr;
		for (QCheckBox *k : g->findChildren<QCheckBox *>()) {
			if (k->text() == "Bold") cb = k;
			if (k->text() == "Italic") ci = k;
		}
		if (!cf || !cs || !cc || !cb || !ci) return false;
		cf->setCurrentText(p[0]);
		cs->setValue(p[1].toInt());
		cb->setChecked(p[2] == "1");
		ci->setChecked(p[3] == "1");
		const QColor want(p[4]);
		bool picked = false;
		QTimer::singleShot(50, [want, &picked]() {                 // inside QColorDialog::getColor's exec
			if (auto *cd = qobject_cast<QColorDialog *>(QApplication::activeModalWidget())) {
				cd->setCurrentColor(want);
				picked = true;
				cd->accept();
			}
		});
		cc->click();
		return picked;
	};
	const bool ok = fill("Labels font", labSpec) && fill("Annotations font", annSpec);
	if (ok) d->accept(); else d->reject();
	return ok;
}

// test hook: set a colour bar's fonts THE USER'S WAY, by one of the two doors:
//   route 0 — a left click on the first "Color Bar" row of Scene Objects, then "Fonts…" from its menu;
//   route 1 — a right-click in the 3-D view ON the bar's first tick number (`land` != 0: the Land bar's).
// Then the dialog's font blocks filled from `labSpec` / `annSpec` and OK. Returns 1 when the dialog was
// reached and accepted; -1 no row / no bar, -2 no "Fonts…" item, -3 no dialog, -4 a font block missing.
GMTVTK_API int gmtvtk_colorbar_fonts_set_test(void *handle, int route, int land, const char *labSpec,
                                              const char *annSpec) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s) return -1;
	const QString ls = QString::fromUtf8(labSpec ? labSpec : ""), as = QString::fromUtf8(annSpec ? annSpec : "");
	int result = -3;
	auto armDialog = [&result, ls, as]() {
		QTimer::singleShot(50, [&result, ls, as]() {             // inside the dialog's exec
			auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
			if (!d) return;
			result = cbFillFontsDialog(d, ls, as) ? 1 : -4;
		});
	};
	if (route == 1) {
		const auto &labels = land ? s->aquaLandBarLabels : s->barLabels;
		if (!s->widget || !s->widget->renderWindow() || labels.empty() || !labels[0]) return -1;
		double bb[4];
		labels[0]->GetBoundingBox(s->ren, bb);                   // display px, bottom-up
		const double dpr = s->widget->devicePixelRatioF();
		const int H = s->widget->renderWindow()->GetSize()[1];
		const QPoint at(int(0.5 * (bb[0] + bb[1]) / dpr), int((H - 0.5 * (bb[2] + bb[3])) / dpr));
		armDialog();
		QContextMenuEvent ce(QContextMenuEvent::Mouse, at, s->widget->mapToGlobal(at));
		QApplication::sendEvent(s->widget, &ce);
		QApplication::processEvents();
		return result;
	}
	if (!s->objPanel) return -1;
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	if (!tree) return -1;
	ClickableLabel *row = nullptr;
	for (QTreeWidgetItemIterator it(tree); *it && !row; ++it) {
		QWidget *w = tree->itemWidget(*it, 0);
		if (!w) continue;
		for (QLabel *l : w->findChildren<QLabel*>())
			if (l->text() == "Color Bar")
				if (auto *c = dynamic_cast<ClickableLabel *>(l)) { row = c; break; }
	}
	if (!row) return -1;
	result = -2;
	QTimer::singleShot(50, [&result, armDialog]() {               // inside the menu's exec
		auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
		QAction *pick = nullptr;
		if (m) for (QAction *a : m->actions()) if (a->text() == "Fonts…") pick = a;
		if (!pick) { if (m) m->close(); return; }
		result = -3;
		armDialog();
		m->close();
		pick->trigger();
	});
	const QPoint c = row->rect().center();
	QMouseEvent press(QEvent::MouseButtonPress, QPointF(c), row->mapToGlobal(QPointF(c)),
	                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(row, &press);
	QApplication::processEvents();
	return result;
}

// test hook: a button (push or tool), by objectName, inside a top-level dialog, by window title -- searched over
// QApplication::topLevelWidgets(), which both dlls share, so it reaches a dialog the PRODUCTION dll built
// (the Plot with GMT.jl editor lives in its file-static registry, out of this dll's sight). Writes the
// button's text to `out`; with `click` != 0 the button is then clicked, as the mouse would. Returns 1
// when found, 0 otherwise.
GMTVTK_API int gmtvtk_dialog_button_test(const char *title, const char *name, int click, char *out, int cap) {
	if (!title || !name) return 0;
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (w->windowTitle() != QString::fromUtf8(title)) continue;
		QAbstractButton *b = w->findChild<QAbstractButton *>(QString::fromUtf8(name));
		if (!b) continue;
		if (out && cap > 0) {
			const QByteArray t = b->text().toUtf8();
			const int n = std::min((int)t.size(), cap - 1);
			memcpy(out, t.constData(), n);
			out[n] = 0;
		}
		if (click) { b->click(); QApplication::processEvents(); }
		return 1;
	}
	return 0;
}

// test hook: THE GMT.jl SCRIPT GRAPH (71_nodegraph.cpp), driven like a user. Searched over the shared
// topLevelWidgets, so it reaches the window the PRODUCTION dll built. `label` empty: returns the number of
// boxes in the visible graph (0 = no graph on screen). Otherwise: clicks — a real press and release on the
// view — the first field row labelled `label`, types `text` into the in-place editor that opens over it,
// then Enter. Returns 1 when the row was found and its editor took the text, 0 otherwise.
GMTVTK_API int gmtvtk_nodegraph_test(const char *label, const char *text) {
	QWidget *win = nullptr;
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w->objectName() == "nodeGraphWindow" && w->isVisible()) { win = w; break; }
	QGraphicsView *v = win ? win->findChild<QGraphicsView *>() : nullptr;
	if (!v || !v->scene()) return 0;
	const QString want = QString::fromUtf8(label ? label : "");
	if (want.isEmpty()) {
		int n = 0;
		for (QGraphicsItem *it : v->scene()->items())
			if (!it->parentItem() && (it->flags() & QGraphicsItem::ItemIsMovable)) n++;
		return n;
	}
	QGraphicsItem *row = nullptr;
	for (QGraphicsItem *it : v->scene()->items(Qt::AscendingOrder))
		if (it->data(0).toInt() > 0 && it->data(3).toString() == want) { row = it; break; }
	if (!row) return 0;
	v->ensureVisible(row);
	QApplication::processEvents();
	const QString val = QString::fromUtf8(text ? text : "");
	const QPoint at = v->mapFromScene(row->sceneBoundingRect().center());
	const QPointF gat(v->viewport()->mapToGlobal(at));
	QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), gat, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(v->viewport(), &press);
	QMouseEvent rel(QEvent::MouseButtonRelease, QPointF(at), gat, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(v->viewport(), &rel);
	for (int i = 0; i < 3; i++) QApplication::processEvents();    // the panel opens one event-loop turn later
	// The click opens the field's panel under the row, in the graph — no dialog. Answer it as the user would:
	// the item picked from its list by name, or the number typed and the box left.
	QFrame *panel = v->viewport()->findChild<QFrame *>("nodeGraphPanel");
	if (panel && panel->isVisible()) {
		if (QComboBox *cb = panel->findChild<QComboBox *>()) {
			const int i = cb->findText(val);
			if (i < 0) return 0;
			cb->hidePopup();
			cb->setCurrentIndex(i);
			cb->activated(i);
			QApplication::processEvents();
			return 1;
		}
		if (QDoubleSpinBox *sb = panel->findChild<QDoubleSpinBox *>()) {
			sb->setValue(val.toDouble());
			sb->editingFinished();
			QApplication::processEvents();
			return 1;
		}
		return 0;
	}
	QLineEdit *le = nullptr;                                      // a field edited as code: the in-place editor
	for (QLineEdit *e : v->viewport()->findChildren<QLineEdit *>())
		if (e->isVisible()) le = e;
	if (!le) return 0;
	le->setText(QString::fromUtf8(text ? text : ""));
	QKeyEvent kp(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
	QApplication::sendEvent(le, &kp);
	QApplication::processEvents();
	return 1;
}

// The menu that pops up next (polled until it is on screen): walk `path` through it and its submenus by
// entry text, trigger the last entry, close the menu. `*ok` = 1 when the whole path was found.
static void ngTestPickMenu(const QStringList &path, std::shared_ptr<int> ok, int tries = 80) {
	QTimer::singleShot(25, [path, ok, tries]() {
		QMenu *top = qobject_cast<QMenu *>(QApplication::activePopupWidget());
		if (!top) {
			if (tries > 0) ngTestPickMenu(path, ok, tries - 1);
			return;
		}
		QMenu *cur = top;
		QAction *hit = nullptr;
		for (int i = 0; i < path.size() && cur; i++) {
			hit = nullptr;
			for (QAction *a : cur->actions())
				if (a->text() == path[i]) { hit = a; break; }
			if (!hit) break;
			cur = QMenu::menuInAction(hit);
		}
		const bool found = hit && !QMenu::menuInAction(hit) && hit->text() == path.last();
		top->close();
		if (found) {
			*ok = 1;
			hit->trigger();
		}
	});
}

// test hook: A STEP ADDED TO / REMOVED FROM the visible script graph (71_nodegraph.cpp), by the user's own
// gestures. `how`:
//   "button" — click the graph's Add step button and pick `path` in the menu it opens ("Annotations/Text label");
//   "box"    — right-click the title of the box whose title starts with `target`, pick `path` in its menu
//              ("Add a step after/Map/Grid lines", "Remove this step");
//   "drop"   — drop the module whose key is `path` from the palette onto the program link that leaves the box
//              whose title starts with `target`.
// Returns 1 when the menu entry / the link was found and the gesture made, 0 otherwise.
GMTVTK_API int gmtvtk_nodegraph_step_test(const char *how, const char *target, const char *path) {
	QWidget *win = nullptr;
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w->objectName() == "nodeGraphWindow" && w->isVisible()) { win = w; break; }
	QGraphicsView *v = win ? win->findChild<QGraphicsView *>() : nullptr;
	if (!v || !v->scene()) return 0;
	const QString h = QString::fromUtf8(how ? how : ""), want = QString::fromUtf8(target ? target : "");
	const QString p = QString::fromUtf8(path ? path : "");
	auto ok = std::make_shared<int>(0);
	if (h == "button") {
		QPushButton *b = win->findChild<QPushButton *>("graphAdd");
		if (!b) return 0;
		ngTestPickMenu(p.split('/'), ok);
		b->click();                                                   // opens its menu (Qt 6: without waiting for it)
		QElapsedTimer t;
		t.start();
		while (!*ok && t.elapsed() < 3000) QApplication::processEvents(QEventLoop::AllEvents, 50);
		return *ok;
	}
	// the box (a movable top-level item) whose title starts with `target`
	QGraphicsItem *box = nullptr;
	for (QGraphicsItem *it : v->scene()->items())
		if (!it->parentItem() && (it->flags() & QGraphicsItem::ItemIsMovable))
			for (QGraphicsItem *c : it->childItems())
				if (auto *t = dynamic_cast<QGraphicsSimpleTextItem *>(c))
					if (t->text().startsWith(want)) { box = it; break; }
	if (!box) return 0;
	const QRectF br = box->sceneBoundingRect();
	if (h == "box") {
		v->ensureVisible(box);
		QApplication::processEvents();
		const QPoint at = v->mapFromScene(QPointF(br.center().x(), br.top() + 8));   // its title bar
		ngTestPickMenu(p.split('/'), ok);
		QContextMenuEvent ce(QContextMenuEvent::Mouse, at, v->viewport()->mapToGlobal(at));
		QApplication::sendEvent(v->viewport(), &ce);                  // its menu: returns once it is closed
		return *ok;
	}
	if (h == "drop") {
		// the program link leaving that box: it starts at the middle of the box's bottom edge
		const QPointF start(br.center().x(), br.bottom());
		QGraphicsPathItem *link = nullptr;
		for (QGraphicsItem *it : v->scene()->items())
			if (auto *pi = dynamic_cast<QGraphicsPathItem *>(it))
				if (!pi->parentItem() && pi->path().elementCount() > 0 &&
				    QLineF(QPointF(pi->path().elementAt(0)), start).length() < 3.0) { link = pi; break; }
		if (!link) return 0;
		const QPointF mid = link->path().pointAtPercent(0.5);
		v->centerOn(mid);
		QApplication::processEvents();
		const QPointF at(v->mapFromScene(mid));
		QMimeData md;
		md.setData(NG_MIME, p.toUtf8());
		QDragEnterEvent de(at.toPoint(), Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(v->viewport(), &de);
		QDropEvent dr(at, Qt::CopyAction, &md, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(v->viewport(), &dr);
		return dr.isAccepted() ? 1 : 0;
	}
	return 0;
}

// test hook: in the top-level window titled `title`, bring its tab labelled `tab` to the front (as a
// click on the tab does), so the fields on it are visible to the typing hooks. 1 = done, 0 = no such tab.
GMTVTK_API int gmtvtk_dialog_tab_test(const char *title, const char *tab) {
	if (!title || !tab) return 0;
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (w->windowTitle() != QString::fromUtf8(title)) continue;
		for (QTabWidget *tw : w->findChildren<QTabWidget *>())
			for (int i = 0; i < tw->count(); ++i)
				if (tw->tabText(i) == QString::fromUtf8(tab) && tw->isTabEnabled(i)) {
					tw->setCurrentIndex(i);
					for (int k = 0; k < 5; ++k) QApplication::processEvents();
					return 1;
				}
	}
	return 0;
}

// test hook: WHERE a line overlay is and HOW it is drawn, read off the live actor -- what the grid-
// independence tests need to tell "the row is checked but nothing is on screen" apart into its causes.
// Writes "key=value;" pairs: visibility, which renderer holds it (main / the depth-cleared top layer),
// its veOwner and the window's active owner, the actor scale, its world bounds, and both renderers'
// clipping ranges. Returns the length written, 0 when no overlay of that name (or group) exists.
GMTVTK_API int gmtvtk_overlay_probe_test(void *scene, const char *name, char *out, int cap) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !name || !out || cap <= 0) return 0;
	out[0] = '\0';
	const std::string want = name;
	Overlay *ov = nullptr;
	for (auto &o : s->overlays)
		if (o.actor && (o.name == want || o.groupName == want)) { ov = &o; break; }
	if (!ov) return 0;
	vtkActor *a = ov->actor.Get();
	char buf[2048];
	double b[6];
	a->GetBounds(b);
	const double *sc = a->GetScale();
	double cr[2] = {0, 0}, ct[2] = {0, 0};
	if (s->ren && s->ren->GetActiveCamera()) s->ren->GetActiveCamera()->GetClippingRange(cr);
	if (s->axesRen && s->axesRen->GetActiveCamera()) s->axesRen->GetActiveCamera()->GetClippingRange(ct);
	snprintf(buf, sizeof(buf),
	         "vis=%d;inRen=%d;inTop=%d;veOwner=%d;active=%d;sx=%.9g;sy=%.9g;sz=%.9g;"
	         "bx0=%.9g;bx1=%.9g;by0=%.9g;by1=%.9g;bz0=%.9g;bz1=%.9g;clip0=%.9g;clip1=%.9g;topClip0=%.9g;topClip1=%.9g;"
	         "flat2d=%d;realZ=%d;clamped=%d",
	         a->GetVisibility() ? 1 : 0, (s->ren && s->ren->HasViewProp(a)) ? 1 : 0,
	         (s->axesRen && s->axesRen->HasViewProp(a)) ? 1 : 0, ov->veOwner, activeOwnerTag(s), sc[0], sc[1], sc[2],
	         b[0], b[1], b[2], b[3], b[4], b[5], cr[0], cr[1], ct[0], ct[1], s->flat2d ? 1 : 0, ov->realZ ? 1 : 0,
	         ov->clamped ? 1 : 0);
	snprintf(out, size_t(cap), "%s", buf);
	return int(strlen(out));
}

// Open the Color Palettes editor on one Aquamoto side exactly as that side's Color Bar row does --
// through the SAME `aquaSideEditorRange` + `showColorPalettesAquaSide` pair, never a second opinion
// about the limits -- and report the limits it opened on in `out2`. Exists so a test can assert the
// two things the editor owes the user: it proposes WHAT IS ALREADY ACTIVE, and it changes NOTHING
// until Apply. Returns 1 on success.
GMTVTK_API int gmtvtk_color_palettes_open_test(void *handle, int side, double *out2) {
	Scene *s = static_cast<Scene*>(handle);
	// NOT sceneAlive(): the live-scene registry is a file-static, so the test twin holds its own empty
	// copy and every scene made by the shipped library looks dead in here (see libgmtvtk_test.jl's
	// note on what does and does not cross the DLL boundary). The sibling hooks test the pointer only.
	if (!s) return 0;
	double lo = 0.0, hi = 1.0;
	aquaSideEditorRange(s, side, lo, hi);
	if (out2) { out2[0] = lo; out2[1] = hi; }
	showColorPalettesAquaSide(s, side, lo, hi);
	return 1;
}

// How many doubles gmtvtk_magfield_test writes. The ONE place this number is stated; the Julia side
// reads it back through gmtvtk_magfield_test_n() rather than repeating the literal, so the buffer
// and the writer cannot drift apart again.
#define GMTVTK_MAGFIELD_TEST_N 21

// The size above, callable — so a host allocates what this build actually writes instead of what
// some comment said when the test was written.
GMTVTK_API int gmtvtk_magfield_test_n(void) { return GMTVTK_MAGFIELD_TEST_N; }

// Drive the "Magnetic field lines (3-D)" window (69_magfield.cpp) and read its state back.
// control: ""            just report
//          "date:<year>" set the date box     "compute" press Compute
//          "skin:0|1|2"  the sphere combo     "color:0|1" the colour-by-|B| box
//          "poles:0|1"   the dip-pole markers
//          "reset"       Reset view           "close"   close the window
// out: THE CALLER MUST SUPPLY GMTVTK_MAGFIELD_TEST_N DOUBLES. Every slot below is written
//      unconditionally, so a shorter buffer is a heap overrun in the caller's allocator, not a
//      truncated answer — and the corruption surfaces later, in an unrelated allocation. That is
//      exactly what happened: this list documented [0..13], the body grew [14..20], and the Julia
//      test kept passing zeros(14), which killed the suite with an access violation inside the GC.
//      Add a slot here and you MUST bump GMTVTK_MAGFIELD_TEST_N in the same edit.
//      [0] polylines  [1] points  [2] tube actor visible  [3] globe carries a texture
//      [4] tubes coloured by scalars  [5] date box  [6] tube radius  [7] camera distance
//      [8] skin index  [9] pole markers visible  [10..11] N pole lon/lat  [12..13] S pole lon/lat
//      [14] hover calls  [15] trail year  [16] trail tag visible  [17] trail visible
//      [18] restore pending  [19] track size  [20] pole hover
GMTVTK_API int gmtvtk_magfield_test(void *handle, const char *control, double value, double *out) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	auto *d = qobject_cast<QDialog *>(s->magFieldDlg);    // unparented top-level: ask the Scene
	if (!d) return 0;
	auto *m = static_cast<MagField *>(d->property("magFieldState").value<void *>());
	if (!m) return 0;
	const QString name = control ? QString::fromUtf8(control) : QString();
	if (name == "close") { d->close(); QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); return 1; }
	if (name == "date")        m->date->setValue(value);
	else if (name == "skin")   m->skin->setCurrentIndex(int(value));
	else if (name == "color")  m->colorByB->setChecked(value != 0.0);
	else if (name == "poles")  m->showPoles->setChecked(value != 0.0);
	else if (name == "lon")    m->nlon->setValue(int(value));
	else if (name == "ring")   m->nring->setValue(int(value));
	else if (name == "rmax")   m->rmax->setValue(value);
	else if (name == "tube")   m->tubeR->setValue(value);
	else if (name == "compute") { if (auto *b = d->findChild<QPushButton *>("computeButton")) b->click(); }
	else if (name == "reset")   { if (auto *b = d->findChild<QPushButton *>("resetViewButton")) b->click(); }
	QApplication::processEvents();
	if (!out) return 1;
	out[0] = m->lines ? double(m->lines->GetNumberOfLines()) : 0.0;
	out[1] = m->lines ? double(m->lines->GetNumberOfPoints()) : 0.0;
	out[2] = (m->tubes && m->tubes->GetVisibility()) ? 1.0 : 0.0;
	out[3] = (m->globe && m->globe->GetTexture()) ? 1.0 : 0.0;
	out[4] = (m->tubes && m->tubes->GetMapper() && m->tubes->GetMapper()->GetScalarVisibility()) ? 1.0 : 0.0;
	out[5] = m->date->value();
	out[6] = m->tubeFlt ? m->tubeFlt->GetRadius() : 0.0;
	out[7] = m->renderer && m->renderer->GetActiveCamera() ? m->renderer->GetActiveCamera()->GetDistance() : 0.0;
	out[8] = m->skin ? m->skin->currentIndex() : -1;
	out[9] = (m->poleMark[0] && m->poleMark[0]->GetVisibility()) ? 1.0 : 0.0;
	for (int k = 0; k < 2; ++k) {
		out[10 + 2*k] = m->poleLonLat[k][0];
		out[11 + 2*k] = m->poleLonLat[k][1];
	}
	// The pole-track / hover probe slots.
	out[14] = double(m->hoverCalls);
	out[15] = double(m->trailYear);
	out[16] = (m->trailTag && m->trailTag->GetVisibility()) ? 1.0 : 0.0;
	out[17] = (m->trail[0] && m->trail[0]->GetVisibility()) ? 1.0 : 0.0;
	out[18] = m->restorePending ? 1.0 : 0.0;
	out[19] = double(m->track.size());
	out[20] = double(m->poleHover);
	return 1;
}

// Drive the actual fault-demo controls, inspect displayed matrices, and capture the whole dialog.
GMTVTK_API int gmtvtk_fault_demo_test(void *handle, const char *control, int value,
	const char *png, double *out) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	auto *d = qobject_cast<QDialog *>(s->faultDemoDlg);   // unparented top-level: ask the Scene
	if (!d) return 0;
	auto *f = static_cast<FaultDemo *>(d->property("faultDemoState").value<void *>());
	if (!f) return 0;
	const QString name = control ? QString::fromUtf8(control) : QString();
	if (name == "close") { d->close(); QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); return 1; }
	if (name == "keyC") {                  // the gizmo's 'c' = recentre on what is under the pointer
		// Point at the MODEL, not at the raw geometric centre of the view. faultDemoCamera frames the
		// blocks deliberately LOW (the controls column beside them is tall), so the middle of the
		// viewport is empty space ABOVE the model: camRecenterAtCursor picks nothing there, returns
		// false and the focal point never moves — the gesture looked dead when it is not. Project the
		// blocks' own bounds centre to display pixels instead, which is what "the pointer is over the
		// model" actually means for this dialog.
		QPoint at(f->view->width()/2, f->view->height()/2);
		double bb[6];
		if (faultDemoBounds(f, bb)) {
			f->renderer->SetWorldPoint(0.5*(bb[0]+bb[1]), 0.5*(bb[2]+bb[3]), 0.5*(bb[4]+bb[5]), 1.0);
			f->renderer->WorldToDisplay();
			double dp[3];
			f->renderer->GetDisplayPoint(dp);
			const double r = f->view->devicePixelRatioF();
			const int H = f->view->renderWindow()->GetSize()[1];
			at = QPoint(int(dp[0]/r), int((H - dp[1])/r));   // VTK device px, bottom-up -> Qt logical, top-down
		}
		QCursor::setPos(f->view->mapToGlobal(at));
		QApplication::processEvents();
		auto *rwi = f->view->interactor();
		rwi->SetControlKey(0);
		rwi->SetKeyCode('c');
		rwi->SetKeySym("c");
		rwi->InvokeEvent(vtkCommand::KeyPressEvent, nullptr);
	}
	else if (name.startsWith("ve:")) {     // what the gizmo's vertical-exaggeration handle does, minus the drag
		if (!f->gizScene) return 0;
		f->gizScene->ve = name.mid(3).toDouble();
		applyVE(f->gizScene);
	}
	else if (!name.isEmpty()) {
		if (auto *slider = d->findChild<QSlider *>(name)) slider->setValue(value);
		else if (auto *button = d->findChild<QPushButton *>(name)) button->click();
		else return 0;
	}
	QApplication::processEvents();
	if (out) {
		for (int b = 0; b < 2; ++b)
			for (int i = 0; i < 4; ++i)
				for (int j = 0; j < 4; ++j) out[b*16+i*4+j] = f->matrices[b]->GetElement(i,j);
		out[32] = f->meshes[0]->GetNumberOfCells();
		out[33] = f->meshes[1]->GetNumberOfCells();
		out[34] = f->slip->value();
		out[35] = f->timer->isActive() ? 1 : 0;
		for (int b = 0; b < 2; ++b) {
			double bounds[6];
			f->meshes[b]->GetBounds(bounds);
			out[36+2*b] = bounds[4]; out[37+2*b] = bounds[5];
		}
		out[40] = d->findChild<QSpinBox *>("rakeValue")->width();
		out[41] = f->beach->width();
		out[42] = f->beach->strike;
		out[43] = f->beach->dip;
		out[44] = f->beach->rake;
		out[45] = f->gizScene ? f->gizScene->ve : 0.0;
		double ab[6]; f->blocks[0]->GetBounds(ab);
		out[46] = ab[5];                                   // footwall top AS DRAWN (VE included)
		out[47] = (f->gizScene && f->gizScene->giz) ? 1 : 0;
		double foc[3] = {};
		if (auto *cam = f->renderer->GetActiveCamera()) cam->GetFocalPoint(foc);
		out[48] = foc[0]; out[49] = foc[1]; out[50] = foc[2];   // rotation centre ('c' / middle-click)
	}
	if (png && png[0]) {
		f->view->renderWindow()->Render();
		return d->grab().save(QString::fromUtf8(png)) ? 1 : 0;
	}
	return 1;
}
// test hook: HOW FAR OFF THE GROUND is a vector element standing, ON THE BODY, as the renderer draws
// it. This is the one measurement that catches the class of bug where a line that has been clamped to
// the terrain is then lifted away from it by the body's vector transform (the coastline hanging in the
// sky over the sea floor on a cubified grid).
//
// It compares the two radii that must agree, both taken from the SAME objects the render uses:
//   r_vec  — the vertex as the mapper receives it, i.e. AFTER the transform filter globeAttachActor
//            spliced in (globeVecXf / globeVecGndXf, whichever this element was given).
//   r_gnd  — the same source vertex through the body mapping ALONE (Scene::globeXf, no lift). Because
//            the element is clamped, that source z IS the terrain height there, so this is the point on
//            the surface the vertex is supposed to be sitting on.
// The gap is reported as a FRACTION of r_gnd, which is what makes the assertion scale-free: a hair
// (kGlobeVectorLift) is 0.003, while a lift to the window's raster ceiling is a large fraction of the
// radius on any window with real relief.
//
// `out3` gets { max gap fraction, mean gap fraction, kGlobeVectorLift }. Returns the number of
// vertices measured, 0 when the name matched nothing, or a negative code: -1 not on a body,
// -2 the element is not attached to the body, -3 no geometry.
GMTVTK_API int gmtvtk_vector_ground_gap_test(void *scene, const char *name, double *out3) {
	// (No sceneAlive() gate: the hooks live in a SECOND library, gmtvtk_test.dll, with its own copy of
	// every file-static — including the alive-scene registry the host's window was never entered in.
	// Asking it here answers "no" for a perfectly live window and the hook reports nothing.)
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !name || !out3) return 0;
	out3[0] = out3[1] = 0.0;  out3[2] = kGlobeVectorLift;
	if (!s->globe) return -1;
	const std::string want = name;
	Overlay *ov = nullptr;
	for (auto &o : s->overlays)
		if (o.actor && (o.name == want || o.groupName == want)) { ov = &o; break; }
	if (!ov) return 0;
	auto hk = s->globeHooks.find(ov->actor.Get());
	if (hk == s->globeHooks.end() || !hk->second.filt) return -2;
	hk->second.filt->Update();
	vtkPolyData *out = hk->second.filt->GetOutput();
	vtkPolyData *in  = vtkPolyData::SafeDownCast(hk->second.filt->GetInput());
	if (!out || !in || !out->GetPoints() || !in->GetPoints()) return -3;
	const vtkIdType n = std::min(in->GetNumberOfPoints(), out->GetNumberOfPoints());
	if (n < 1) return -3;
	if (!s->globeXf) return -3;
	double sum = 0.0, worst = 0.0;
	int cnt = 0;
	const vtkIdType step = (n > 2000) ? (n / 2000) : 1;      // bounded cost on a dense coastline
	for (vtkIdType i = 0; i < n; i += step) {
		double src[3], w[3], gnd[3];
		in->GetPoint(i, src);
		out->GetPoint(i, w);
		s->globeXf->TransformPoint(src, gnd);                // the body mapping alone: the ground point
		const double rg = std::sqrt(gnd[0]*gnd[0] + gnd[1]*gnd[1] + gnd[2]*gnd[2]);
		const double rv = std::sqrt(w[0]*w[0] + w[1]*w[1] + w[2]*w[2]);
		if (rg <= 0.0) continue;
		const double g = std::fabs(rv - rg) / rg;
		sum += g;  if (g > worst) worst = g;  ++cnt;
	}
	if (cnt < 1) return -3;
	out3[0] = worst;  out3[1] = sum / cnt;
	return cnt;
}

// test hook: how far a CLAMPED line is from the surface AS DRAWN, in data z units, measured at every
// segment's midpoint (where a straight segment leaves a bending surface) against the tile on screen
// there. out4 = { max gap of the drape the mapper draws, max gap the line's own vertices alone would
// have, number of midpoints measured for the drape, the same for the vertices }. Returns 1, or <= 0
// when the element is not a clamped line over a tiled grid.
GMTVTK_API int gmtvtk_clamp_drape_gap_test(void *scene, const char *name, double *out4) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !name || !out4) return 0;
	out4[0] = out4[1] = out4[2] = out4[3] = 0.0;
	Overlay *ov = nullptr;
	for (auto &o : s->overlays)
		if (o.actor && (o.name == name || o.groupName == name)) { ov = &o; break; }
	if (!ov || !ov->clamped || !ov->drapePD || !ov->baseLine) return -1;
	sceneRedrapeClamped(s);                         // as the next render would leave it
	DrawnSurf ds;
	if (!drawnSurfOf(s, ds)) return -2;
	std::map<vtkPolyData *, TileLat> cache;
	auto gapOf = [&](vtkPolyData *pd, double &worst, double &cnt) {
		vtkPoints *P = pd->GetPoints();
		vtkCellArray *L = pd->GetLines();
		if (!P || !L) return;
		auto it = vtk::TakeSmartPointer(L->NewIterator());
		for (it->GoToFirstCell(); !it->IsDoneWithTraversal(); it->GoToNextCell()) {
			vtkIdList *ids = it->GetCurrentCell();
			for (vtkIdType e = 0; e + 1 < ids->GetNumberOfIds(); ++e) {
				double a[3], b[3];  P->GetPoint(ids->GetId(e), a);  P->GetPoint(ids->GetId(e + 1), b);
				const double m[3] = { 0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1]), 0.5 * (a[2] + b[2]) };
				vtkPolyData *t = drawnTileAt(s, ds, (m[0] - ds.x0) / ds.dx, (m[1] - ds.y0) / ds.dy);
				if (!t) continue;
				const double h = tileHeightAt(tileLatOf(t, cache), m[0], m[1]);
				if (std::isnan(h)) continue;
				worst = std::max(worst, std::fabs(m[2] - h));
				cnt += 1.0;
			}
		}
	};
	gapOf(ov->drapePD, out4[0], out4[2]);
	gapOf(ov->baseLine, out4[1], out4[3]);
	return 1;
}

// test hook: drive and read back one dock's undock / re-dock, so the dock geometry memory
// (installDockGeometryMemory, 10_geometry.cpp) is PROVED rather than eyeballed. `name` is the dock's
// objectName ("consoleDock", "profileDock", "sceneObjectsDock", "messagesDock").
//   action 0 = report only
//          1 = undock (float)      -- through dockToggleFloat, the title-bar buttons' own path
//          2 = re-dock             -- likewise
// Writes "x,y,w,h,floating,area" into `buf` (area = Qt::DockWidgetArea, 0 while floating).
// Returns 1 when the dock was found.
GMTVTK_API int gmtvtk_dock_probe_test(void *handle, const char *name, int action, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s || !s->win || !name || !name[0]) return 0;
	QDockWidget *d = s->win->findChild<QDockWidget*>(QString::fromUtf8(name));
	if (!d) return 0;
	if (action == 1 || action == 2) {
		dockToggleFloat(s->win, d);
		QCoreApplication::processEvents();      // let the deferred restore (singleShot 0) run
		QCoreApplication::processEvents();
	}
	else if (action == 3 && d->isFloating()) {  // user-resizes the torn-off window, then re-docks
		d->resize(d->width() * 2 / 3, d->height() * 2);
		QCoreApplication::processEvents();
	}
	const QRect g = d->geometry();
	if (buf && cap > 0) {
		char t[160];
		snprintf(t, sizeof(t), "%d,%d,%d,%d,%d,%d", g.x(), g.y(), g.width(), g.height(),
		         d->isFloating() ? 1 : 0, d->isFloating() ? 0 : (int)s->win->dockWidgetArea(d));
		const int n = (int)strlen(t), c = (n < cap - 1) ? n : cap - 1;
		memcpy(buf, t, c); buf[c] = '\0';
	}
	return 1;
}

// test hook: inspect and drive the "Sun and terminators" (solar) dialog -- which buttons it carries,
// and that MINIMISING it parks a handle in Scene Objects that brings it back.
//   action 0 = report only
//          1 = minimise it (the park trigger)
//          2 = un-park through the parked row's own action
// Writes "close=<0|1>,update=<0|1>,minbox=<0|1>,visible=<0|1>,parked=<n>".
GMTVTK_API int gmtvtk_solar_test(void *handle, int action, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s || !s->win) return 0;
	QDialog *d = nullptr;
	for (QDialog *c : s->win->findChildren<QDialog*>())
		if (c->windowTitle() == "solar") { d = c; break; }
	if (!d) return 0;
	if (action == 1) {
		d->setWindowState(d->windowState() | Qt::WindowMinimized);
		QCoreApplication::processEvents();
		QCoreApplication::processEvents();
	}
	else if (action == 2) {
		for (const auto &pt : s->parkedTools)
			if (pt.win == d && pt.unpark) { pt.unpark(); break; }
		QCoreApplication::processEvents();
	}
	int parked = 0;
	for (const auto &pt : s->parkedTools) if (pt.win == d) ++parked;
	if (buf && cap > 0) {
		char t[192];
		snprintf(t, sizeof(t), "close=%d,update=%d,minbox=%d,visible=%d,parked=%d",
		         d->findChild<QPushButton*>("push_close")  ? 1 : 0,
		         d->findChild<QPushButton*>("push_update") ? 1 : 0,
		         (d->windowFlags() & Qt::WindowMinimizeButtonHint) ? 1 : 0,
		         d->isVisible() ? 1 : 0, parked);
		const int n = (int)strlen(t), c = (n < cap - 1) ? n : cap - 1;
		memcpy(buf, t, c); buf[c] = '\0';
	}
	return 1;
}

// test hook: drive the Julia console with REAL key presses. Types `cmd` one character at a time
// ('\n' = an Enter press, so a multi-line input is typed exactly as a user would; '\b' = Backspace)
// and presses Enter (when given, and not ending in '\b'), then sends `ups` Up presses and `downs` Down presses, and reports the console's
// current INPUT (prompt and continuation indents stripped) -- so REPL-style recall and continuation
// lines are proved by the widget's own key handling, not by reading the code. With `ups` = -1 it
// reports the WHOLE pane's text instead (what the user sees).
GMTVTK_API int gmtvtk_console_history_test(void *handle, const char *cmd, int ups, int downs,
                                           char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s || !s->win) return 0;
	// findChild<ReplConsole*> is not available (no Q_OBJECT -- this TU has no moc), so walk the
	// QPlainTextEdits and dynamic_cast: the console is the only one of this type in the window.
	ReplConsole *rc = nullptr;
	for (QPlainTextEdit *e : s->win->findChildren<QPlainTextEdit*>())
		if ((rc = dynamic_cast<ReplConsole*>(e))) break;
	if (!rc) return 0;
	auto key = [&](int k, const QString &txt = QString()) {
		QKeyEvent press(QEvent::KeyPress, k, Qt::NoModifier, txt);
		QCoreApplication::sendEvent(rc, &press);
	};
	if (cmd && cmd[0]) {
		for (const QChar ch : QString::fromUtf8(cmd)) {
			if (ch == '\n')      key(Qt::Key_Return, "\r");
			else if (ch == '\b') key(Qt::Key_Backspace, "\b");   // '\b' = a Backspace press
			else                 key(ch.toUpper().unicode(), QString(ch));
		}
		if (!QString::fromUtf8(cmd).endsWith('\b')) key(Qt::Key_Return, "\r");   // a trailing '\b': no Enter
	}
	for (int i = 0; i < ups;   ++i) key(Qt::Key_Up);
	for (int i = 0; i < downs; ++i) key(Qt::Key_Down);
	if (buf && cap > 0) {
		const QByteArray t = (ups < 0 ? rc->toPlainText() : rc->input()).toUtf8();
		const int c = (t.size() < cap - 1) ? t.size() : cap - 1;
		memcpy(buf, t.constData(), c); buf[c] = '\0';
	}
	return 1;
}

// test hook: grab an X,Y plot window (titlebar-to-statusbar) as a PNG, so a failing test/manual
// probe can SEE the live axis/tick state instead of guessing from data alone. Deliberately skips
// xyAlive's g_xyplots lookup: that registry is a file-static in gmtvtk.dll, invisible from this
// test dll's own copy (same reason _register_faultgeom_test mirrors callbacks, see
// test/libgmtvtk_test.jl) -- the handle is still a valid address, so a plain null-check suffices.
// test hook: drive the X,Y curve marker with REAL Qt mouse events at data point (x,y) on the current
// page — gesture 0 = click, 1 = double-click, 2 = drag from the marker to (x,y), -1 = none (report only). out[0..1] = the
// marker's data point after it (NaN = none), out[2] = 1 when the rendered frame shows the label's
// yellow box (the marker is really DRAWN, not only stored). Returns the marker's series index.
GMTVTK_API int gmtvtk_xyplot_mark_test(void *handle, double x, double y, int gesture, double *out) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || !p->widget || p->pages.empty() || !out) return -2;   // NOT xyAlive: g_xyplots is per-DLL
	out[0] = out[1] = std::numeric_limits<double>::quiet_NaN();  out[2] = 0;
	p->widget->renderWindow()->Render();                    // lay the axes out before mapping through them
	XYPage &pg = xyCur(p);
	const double dpr = p->widget->devicePixelRatioF();
	const int H = p->widget->renderWindow()->GetSize()[1];
	auto toQt = [&](double sx, double sy) { return QPointF(sx / dpr, (H - sy) / dpr); };
	double sx, sy;
	if (!xyDataToScene(pg, x, y, sx, sy)) return -3;
	const QPointF at = toQt(sx, sy);
	auto send = [&](QEvent::Type t, const QPointF &q, Qt::MouseButtons bs) {
		QMouseEvent ev(t, q, p->widget->mapToGlobal(q), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
		               bs, Qt::NoModifier);
		QCoreApplication::sendEvent(p->widget, &ev);
	};
	if (gesture == 2 || gesture == 3) {                      // 3 = the same drag in 40 small steps, as a hand moves
		double mx, my, msx, msy;
		if (!xyMarkPoint(pg, mx, my) || !xyDataToScene(pg, mx, my, msx, msy)) return -4;
		const QPointF from = toQt(msx, msy);
		send(QEvent::MouseButtonPress, from, Qt::LeftButton);
		const int steps = gesture == 3 ? 40 : 2;
		for (int k = 1; k <= steps; ++k) send(QEvent::MouseMove, from + (at - from) * (double(k) / steps), Qt::LeftButton);
		send(QEvent::MouseButtonRelease, at, Qt::NoButton);
	}
	else if (gesture == 4) {                                 // right-click ON the marker, pick "Remove"
		double mx, my, msx, msy;
		if (!xyMarkPoint(pg, mx, my) || !xyDataToScene(pg, mx, my, msx, msy)) return -4;
		const QPointF on = toQt(msx, msy);
		QTimer::singleShot(300, []() {
			for (QWidget *w : QApplication::topLevelWidgets())
				if (QMenu *m = qobject_cast<QMenu *>(w)) if (m->isVisible())
					for (QAction *a : m->actions()) if (a->text() == "Remove") { m->setActiveAction(a); QKeyEvent k(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier); QCoreApplication::sendEvent(m, &k); return; }
		});
		QMouseEvent ev(QEvent::MouseButtonPress, on, p->widget->mapToGlobal(on), Qt::RightButton, Qt::RightButton, Qt::NoModifier);
		QCoreApplication::sendEvent(p->widget, &ev);
	}
	else if (gesture >= 0) {                                 // -1 = no gesture: only report
		send(QEvent::MouseButtonPress, at, Qt::LeftButton);
		send(QEvent::MouseButtonRelease, at, Qt::NoButton);
		if (gesture == 1) {
			send(QEvent::MouseButtonDblClick, at, Qt::LeftButton);
			send(QEvent::MouseButtonRelease, at, Qt::NoButton);
		}
	}
	double mx, my;
	if (xyMarkPoint(pg, mx, my)) { out[0] = mx; out[1] = my; }
	p->widget->renderWindow()->Render();
	const QImage img = p->widget->grabFramebuffer();
	for (int j = 0; j < img.height() && !out[2]; ++j)
		for (int i = 0; i < img.width(); ++i)
			if (img.pixel(i, j) == qRgb(255, 255, 225)) { out[2] = 1; break; }
	return pg.markSel;
}

// test hook: DOUBLE-CLICK entry `entry` (0 = top) of the current page's chart legend with real Qt mouse
// events, answer the rename dialog that opens with `newName`, and write the series' name afterwards
// into buf. Returns 1 when a dialog opened and was answered, 0 when none did, <0 on a bad call.
GMTVTK_API int gmtvtk_xyplot_legend_dblclick_test(void *handle, int entry, const char *newName, char *buf, int cap) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || !p->widget || p->pages.empty() || !buf || cap < 2) return -2;
	buf[0] = '\0';
	p->widget->renderWindow()->Render();
	vtkChartXY *chart = xyCur(p).chart;
	vtkChartLegend *lg = chart ? chart->GetLegend() : nullptr;
	if (!lg) return -3;
	const int *sz = p->widget->renderWindow()->GetSize();
	// the legend's box, found with its own Hit over the scene (a 2 px raster)
	double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
	for (int sy = 0; sy < sz[1]; sy += 2)
		for (int sx = 0; sx < sz[0]; sx += 2) {
			vtkContextMouseEvent cm;  cm.SetPos(vtkVector2f((float)sx, (float)sy));
			if (lg->Hit(cm)) { x0 = std::min(x0, (double)sx); x1 = std::max(x1, (double)sx);
			                   y0 = std::min(y0, (double)sy); y1 = std::max(y1, (double)sy); }
		}
	if (x1 < x0) return -4;
	int n = 0;
	for (vtkIdType i = 0; i < chart->GetNumberOfPlots(); ++i) {
		vtkPlot *pl = chart->GetPlot(i);
		if (pl && pl->GetVisible() && pl->GetLegendVisibility() && pl->GetNumberOfLabels() > 0 && !pl->GetLabel(0).empty()) ++n;
	}
	if (entry < 0 || entry >= n) return -5;
	const double pad = std::min(5.0, (y1 - y0) / 4.0), rowH = (y1 - y0 - 2.0 * pad) / n;
	const double sx = (x0 + x1) / 2, sy = y1 - pad - (entry + 0.5) * rowH;
	const double dpr = p->widget->devicePixelRatioF();
	const QPointF at(sx / dpr, (sz[1] - sy) / dpr);
	bool answered = false;
	const std::string nn = newName ? newName : "";
	QTimer::singleShot(300, [&answered, nn]() {
		for (QWidget *w : QApplication::topLevelWidgets())
			if (auto *d = qobject_cast<QInputDialog *>(w)) if (d->isVisible()) {
				d->setTextValue(QString::fromStdString(nn));  d->accept();  answered = true;  return;
			}
	});
	auto send = [&](QEvent::Type t) {
		QMouseEvent ev(t, at, p->widget->mapToGlobal(at), Qt::LeftButton,
		               t == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(p->widget, &ev);
	};
	send(QEvent::MouseButtonPress);  send(QEvent::MouseButtonRelease);
	send(QEvent::MouseButtonDblClick);  send(QEvent::MouseButtonRelease);
	if (!answered) {                                       // no modal opened: let the timer fire harmlessly
		QElapsedTimer et; et.start();
		while (et.elapsed() < 500) QCoreApplication::processEvents();
	}
	const std::vector<XYSeries> &se = xyCur(p).series;
	std::string names;
	for (const auto &s : se) { if (!names.empty()) names += "|"; names += s.name; }
	snprintf(buf, cap, "%s", names.c_str());
	return answered ? 1 : 0;
}

// test hook: what "Image -> Show Histogram" gets from the window — sceneDisplayedRGB, the pixels it
// histograms. Returns the pixel count (0 = it would refuse), *nb = bytes per pixel; the label into buf.
GMTVTK_API int gmtvtk_displayed_rgb_test(void *handle, const char *name, int *nb, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s || !nb) return -1;
	std::vector<unsigned char> px;
	QString label;
	*nb = 0;
	if (!sceneDisplayedRGB(s, name, px, *nb, label) || *nb < 1) return 0;
	if (buf && cap > 1) snprintf(buf, cap, "%s", label.toUtf8().constData());
	return (int)(px.size() / (size_t)*nb);
}

// test hook: the Object Manager's "Legend" row -> right-click -> "Edit…", type `texts` ("|"-separated,
// one per legend entry, top to bottom) into the dialog and press OK. Writes the series names after it
// ("|"-separated) into buf. Returns 1 when the dialog opened and was accepted, 0 otherwise.
GMTVTK_API int gmtvtk_xyplot_legend_edit_test(void *handle, const char *texts, char *buf, int cap) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->objMgr || p->pages.empty() || !texts || !buf || cap < 2) return -2;
	buf[0] = '\0';
	QTreeWidgetItem *row = nullptr;
	for (QTreeWidgetItemIterator it(p->objMgr); *it; ++it)
		if ((*it)->data(0, Qt::UserRole).toInt() == -2) { row = *it; break; }
	if (!row) return -3;
	const QPoint pos = p->objMgr->visualItemRect(row).center();
	const QStringList want = QString::fromUtf8(texts).split('|');
	bool done = false;
	std::string seen;
	QTimer::singleShot(300, [&done, &seen, want]() {
		for (QWidget *w : QApplication::topLevelWidgets())
			if (QMenu *m = qobject_cast<QMenu *>(w)) if (m->isVisible()) {
				for (QAction *a : m->actions()) seen += a->text().toStdString() + ";";
			}
		for (QWidget *w : QApplication::topLevelWidgets())
			if (QMenu *m = qobject_cast<QMenu *>(w)) if (m->isVisible())
				for (QAction *a : m->actions()) if (a->text() == "Edit…") {
					auto poll = std::make_shared<std::function<void(int)>>();
					*poll = [&done, want, poll](int left) {
						for (QWidget *w2 : QApplication::topLevelWidgets())
							if (QDialog *d = qobject_cast<QDialog *>(w2)) if (d->isVisible() && d->objectName() == "xyLegendEdit") {
								for (int k = 0; k < want.size(); ++k)
									if (QLineEdit *e = d->findChild<QLineEdit *>(QString("legendEntry%1").arg(k))) e->setText(want[k]);
								d->accept();  done = true;  return;
							}
						if (left > 0) QTimer::singleShot(50, [poll, left]() { (*poll)(left - 1); });
					};
					QTimer::singleShot(50, [poll]() { (*poll)(60); });
					m->setActiveAction(a);
					QKeyEvent k(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
					QCoreApplication::sendEvent(m, &k);
					return;
				}
	});
	p->objMgr->customContextMenuRequested(pos);   // the REAL handler (gmtvtk.dll), as a right-click
	std::string names;
	for (const auto &se : xyCur(p).series) { if (!names.empty()) names += "|"; names += se.name; }
	snprintf(buf, cap, "%s", done ? names.c_str() : ("menu: " + seen + " names: " + names).c_str());
	return done ? 1 : 0;
}

// test hooks for the X,Y "Geomagnetic bar code" tools (65_xyplot.cpp) — the user's gestures, through
// Qt's own event delivery to the real widgets, so the handlers run exactly where they run for real.
// Like gmtvtk_xyplot_mark_test they never call xyAlive (g_xyplots is per-DLL).
//  - CLICK the button (or toolbar action) whose object name is `name`. 1 = clicked, 0 = no such
//    visible widget.
GMTVTK_API int gmtvtk_xyplot_click_test(void *handle, const char *name) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || !name) return 0;
	QWidget *w = p->win->findChild<QAbstractButton *>(QString::fromUtf8(name));
	if (!w)
		for (QToolBar *tb : p->win->findChildren<QToolBar *>())
			for (QAction *a : tb->actions())
				if (a->objectName() == QString::fromUtf8(name)) w = tb->widgetForAction(a);
	if (!w || !w->isVisible()) return 0;
	const QPointF c = QRectF(w->rect()).center();
	QMouseEvent press(QEvent::MouseButtonPress, c, w->mapToGlobal(c), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(w, &press);
	QMouseEvent rel(QEvent::MouseButtonRelease, c, w->mapToGlobal(c), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(w, &rel);
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	return 1;
}
//  - CHOOSE the menu item whose object name is `name` (its triggered(), as a menu click delivers it).
//    1 = triggered, 0 = no such enabled item.
GMTVTK_API int gmtvtk_xyplot_menu_test(void *handle, const char *name) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || !name) return 0;
	for (QAction *a : p->win->findChildren<QAction *>())
		if (a->objectName() == QString::fromUtf8(name) && a->isEnabled()) {
			a->trigger();
			for (int i = 0; i < 5; ++i) QApplication::processEvents();
			return 1;
		}
	return 0;
}
//  - The Object Manager row labelled `text`: what 0 = CLICK its label with the mouse (press + release
//    on the tree's viewport), 1 = check its box, 2 = uncheck it. 1 = done, 0 = no such row.
GMTVTK_API int gmtvtk_xyplot_objmgr_test(void *handle, const char *text, int what) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || !p->objMgr || !text) return 0;   // not xyAlive: this copy of the code has its own registry
	QTreeWidgetItem *it = nullptr;
	for (int i = 0; i < p->objMgr->topLevelItemCount() && !it; ++i)
		if (p->objMgr->topLevelItem(i)->text(0) == QString::fromUtf8(text)) it = p->objMgr->topLevelItem(i);
	if (!it) return 0;
	if (what == 1 || what == 2) {
		it->setCheckState(0, what == 1 ? Qt::Checked : Qt::Unchecked);
	}
	else {
		QWidget *vp = p->objMgr->viewport();
		const QRect r = p->objMgr->visualItemRect(it);
		const QPointF c(xyObjMgrLabelX(p, it) + 12, r.center().y());
		QMouseEvent press(QEvent::MouseButtonPress, c, vp->mapToGlobal(c), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(vp, &press);
		QMouseEvent rel(QEvent::MouseButtonRelease, c, vp->mapToGlobal(c), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(vp, &rel);
	}
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	return 1;
}
//  - TYPE `text` into the line edit `name` and press Enter; for a combo box, pick item number `text`.
GMTVTK_API int gmtvtk_xyplot_type_test(void *handle, const char *name, const char *text) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || !name || !text) return 0;
	if (auto *e = p->win->findChild<QLineEdit *>(QString::fromUtf8(name))) {
		if (!e->isVisible()) return 0;
		e->setFocus();
		e->selectAll();
		QKeyEvent del(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
		QApplication::sendEvent(e, &del);
		QKeyEvent typed(QEvent::KeyPress, 0, Qt::NoModifier, QString::fromUtf8(text));
		QApplication::sendEvent(e, &typed);
		QKeyEvent ret(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
		QApplication::sendEvent(e, &ret);
		for (int i = 0; i < 5; ++i) QApplication::processEvents();
		return 1;
	}
	if (auto *cb = p->win->findChild<QComboBox *>(QString::fromUtf8(name))) {
		if (!cb->isVisible()) return 0;
		cb->setCurrentIndex(QString::fromUtf8(text).toInt());
		for (int i = 0; i < 5; ++i) QApplication::processEvents();
		return 1;
	}
	return 0;
}
//  - RIGHT-CLICK the chart at data point (x,y) of the current page and, when a menu comes up, click
//    its item `item` with the mouse (inside the menu's own loop, under its grab, as the user does).
//    1 = the item was clicked, 0 = no menu / no such item.
GMTVTK_API int gmtvtk_xyplot_rclick_test(void *handle, double x, double y, const char *item) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->widget || p->pages.empty() || !item) return 0;
	p->widget->renderWindow()->Render();
	double sx, sy;
	if (!xyDataToScene(xyCur(p), x, y, sx, sy)) return 0;
	const double dpr = p->widget->devicePixelRatioF();
	const int H = p->widget->renderWindow()->GetSize()[1];
	const QPointF at(sx / dpr, (H - sy) / dpr);
	auto clicked = std::make_shared<int>(0);
	struct Clicker : QObject {
		QString want; std::shared_ptr<int> clicked;
		bool eventFilter(QObject *o, QEvent *e) override {
			auto *m = qobject_cast<QMenu *>(o);
			if (m && e->type() == QEvent::Show && *clicked == 0) {
				QPointer<QMenu> pm(m);
				QString w = want; auto c = clicked;
				auto tries = std::make_shared<int>(0);
				auto step = std::make_shared<std::function<void()>>();
				*step = [pm, w, c, tries, step]() {
					if (!pm || *c) return;
					QAction *hit = nullptr;
					for (QAction *a : pm->actions()) if (a->text() == w) { hit = a; break; }
					if (!(pm->isVisible() && hit && pm->actionGeometry(hit).isValid())) {
						if (++*tries < 100) QTimer::singleShot(30, pm, *step);
						else { *c = -2; pm->close(); }
						return;
					}
					const QPoint q = pm->actionGeometry(hit).center();
					QMouseEvent press(QEvent::MouseButtonPress, q, pm->mapToGlobal(QPointF(q)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
					QApplication::sendEvent(pm, &press);
					QMouseEvent rel(QEvent::MouseButtonRelease, q, pm->mapToGlobal(QPointF(q)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
					QApplication::sendEvent(pm, &rel);
					*c = 1;
				};
				QTimer::singleShot(30, pm, *step);
			}
			return QObject::eventFilter(o, e);
		}
	};
	auto *f = new Clicker;
	f->want = QString::fromUtf8(item); f->clicked = clicked;
	qApp->installEventFilter(f);
	QMouseEvent press(QEvent::MouseButtonPress, at, p->widget->mapToGlobal(at), Qt::RightButton, Qt::RightButton, Qt::NoModifier);
	QApplication::sendEvent(p->widget, &press);
	QMouseEvent rel(QEvent::MouseButtonRelease, at, p->widget->mapToGlobal(at), Qt::RightButton, Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(p->widget, &rel);
	qApp->removeEventFilter(f);
	delete f;
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	return *clicked == 1 ? 1 : 0;
}
//  - OPEN the properties of annotation `idx` of the current page (xyAnnotProps — what its Object Manager
//    row's double-click opens) and, once the modal dialog is up, CLICK its control named `name` (a check
//    box, a button), then close it with its Close button. 1 = the control was clicked, 0 = not.
GMTVTK_API int gmtvtk_xyplot_annot_props_test(void *handle, int idx, const char *name) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || p->pages.empty() || !name || idx < 0 || idx >= (int)xyCur(p).annots.size()) return 0;
	auto clicked = std::make_shared<int>(0);
	struct Clicker : QObject {
		QString want; std::shared_ptr<int> clicked;
		bool eventFilter(QObject *o, QEvent *e) override {
			auto *d = qobject_cast<QDialog *>(o);
			if (d && e->type() == QEvent::Show && *clicked == 0 && d->windowTitle().endsWith(" properties")) {
				QPointer<QDialog> pd(d);
				QString w = want; auto c = clicked;
				QTimer::singleShot(30, d, [pd, w, c] {
					if (!pd) return;
					if (auto *b = pd->findChild<QAbstractButton *>(w)) { b->click(); *c = 1; }
					for (QDialogButtonBox *bb : pd->findChildren<QDialogButtonBox *>())
						if (QPushButton *cl = bb->button(QDialogButtonBox::Close)) { cl->click(); return; }
					pd->accept();
				});
			}
			return QObject::eventFilter(o, e);
		}
	};
	auto *f = new Clicker;
	f->want = QString::fromUtf8(name); f->clicked = clicked;
	qApp->installEventFilter(f);
	xyAnnotProps(p, idx);
	qApp->removeEventFilter(f);
	delete f;
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	return *clicked;
}
//  - RIGHT-CLICK the gallery icon of plot type `type` ("bar stack", ...) and trigger its menu item `item`.
//    1 = the item was triggered, 0 = no icon / no menu / no such item.
GMTVTK_API int gmtvtk_xyplot_gallery_menu_test(void *handle, const char *type, const char *item) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || !type || !item) return 0;    // not xyAlive: g_xyplots is this DLL's own, empty copy
	auto *gal = p->win->findChild<QToolBar *>("xyPlotTypes");
	if (!gal) return 0;
	auto *a = gal->findChild<QAction *>(QString("xyPlotType_%1").arg(QString::fromUtf8(type).replace(' ', '_')));
	QWidget *b = a ? gal->widgetForAction(a) : nullptr;
	if (!b) return 0;
	const QPoint at = b->rect().center();
	QContextMenuEvent ev(QContextMenuEvent::Mouse, at, b->mapToGlobal(at));
	QApplication::sendEvent(b, &ev);
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	for (QMenu *m : p->win->findChildren<QMenu *>()) {
		if (!m->isVisible()) continue;
		for (QAction *it : m->actions())
			if (it->text() == QString::fromUtf8(item)) {
				m->close();
				it->trigger();
				for (int i = 0; i < 5; ++i) QApplication::processEvents();
				return 1;
			}
	}
	return 0;
}
//  - DOUBLE-CLICK the bar code strip at `age` (drops a pico there, or removes the one under it).
//    Returns the number of picos after it, -1 when the strip is not showing.
GMTVTK_API int gmtvtk_xyplot_magbar_dblclick_test(void *handle, double age) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->magBar || !p->magBar->isVisible() || p->pages.empty()) return -1;
	p->widget->renderWindow()->Render();
	double x;
	if (!xyMagAgeToX(xyCur(p).mag, age, x)) return -1;
	const QPointF at(xyMagXToPx(p, x), p->magBar->height() / 2.0);
	for (QEvent::Type t : { QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease }) {
		QMouseEvent ev(t, at, p->magBar->mapToGlobal(at), Qt::LeftButton,
		               t == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(p->magBar, &ev);
	}
	return (int)xyCur(p).mag.picos.size();
}
//  - the current page's magnetic state: out[0] bar on, [1] bricks, [2] measured / [3] synthetic /
//    [4] fit series index (-1 none), [5] star row, [6] first-guess row, [7] fitted isochron x, [8]
//    pinned lines, [9] picos, [10] control strip / [11] bar strip / [12] "Synthetic RTP" / [13] "Fit"
//    / [14] age list / [15] age box visible, [16] last spreading rate, [17] contamination, [18] ages
//    in the age line, [19] series on the page, [20] current page, [21] pages. Returns the count filled.
GMTVTK_API int gmtvtk_xyplot_mag_state_test(void *handle, double *out, int cap) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !out || p->pages.empty()) return 0;
	const XYPage &pg = xyCur(p);
	const XYMag &m = pg.mag;
	auto vis = [](QWidget *w) { return (w && w->isVisible()) ? 1.0 : 0.0; };
	const double v[] = {
		m.barOn ? 1.0 : 0.0, (double)m.bStart.size(), (double)xyMagSeries(pg, 1), (double)xyMagSeries(pg, 2),
		(double)xyMagSeries(pg, 3), (double)m.starIdx, (double)m.guessIdx, m.ageLineX, (double)m.pinned.size(),
		(double)m.picos.size(), vis(p->magCtl), vis(p->magBar), vis(p->magBtnSynth), vis(p->magBtnFit),
		vis(p->magAgeCombo), vis(p->magAgeEdit), m.lastSpeed, m.contam, (double)m.ageLine.size(),
		(double)pg.series.size(), (double)p->curPageIdx, (double)p->pages.size() };
	const int n = std::min(cap, (int)(sizeof(v) / sizeof(v[0])));
	for (int i = 0; i < n; ++i) out[i] = v[i];
	return n;
}

//  - LEFT-DRAG on the chart from data point (x0,y0) to (x1,y1) of the current page, through Qt's mouse
//    events (press, moves, release) — the Spector-Grant band, or a fit line's end. 1 = sent.
GMTVTK_API int gmtvtk_xyplot_drag_test(void *handle, double x0, double y0, double x1, double y1) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->widget || p->pages.empty()) return 0;
	p->widget->renderWindow()->Render();
	double ax, ay, bx, by;
	if (!xyDataToScene(xyCur(p), x0, y0, ax, ay) || !xyDataToScene(xyCur(p), x1, y1, bx, by)) return 0;
	const double dpr = p->widget->devicePixelRatioF();
	const int H = p->widget->renderWindow()->GetSize()[1];
	auto q = [&](double sx, double sy) { return QPointF(sx / dpr, (H - sy) / dpr); };
	auto send = [&](QEvent::Type t, const QPointF &at, Qt::MouseButtons bs) {
		QMouseEvent ev(t, at, p->widget->mapToGlobal(at), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, bs, Qt::NoModifier);
		QApplication::sendEvent(p->widget, &ev);
	};
	send(QEvent::MouseButtonPress, q(ax, ay), Qt::LeftButton);
	for (int k = 1; k <= 5; ++k)
		send(QEvent::MouseMove, q(ax + (bx - ax) * k / 5.0, ay + (by - ay) * k / 5.0), Qt::LeftButton);
	send(QEvent::MouseButtonRelease, q(bx, by), Qt::NoButton);
	for (int i = 0; i < 3; ++i) QApplication::processEvents();
	return 1;
}
//  - the current page's legend: when (dx,dy) is not (0,0), LEFT-DRAG it by that many scene px from just
//    inside its box's bottom-left corner, through Qt's mouse events (press, moves, release). Then
//    out[0..1] = its corner (scene px), out[2] = 1 when it has a place of its own (CUSTOM), out[3] = 1
//    when the press point was on the legend. Returns the count filled.
GMTVTK_API int gmtvtk_xyplot_legend_test(void *handle, double dx, double dy, double *out, int cap) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->widget || p->pages.empty() || !out) return 0;
	vtkChartLegend *lg = xyCur(p).chart->GetLegend();
	if (!lg) return 0;
	p->widget->renderWindow()->Render();
	const double ax = lg->GetPoint()[0] + 4.0, ay = lg->GetPoint()[1] + 4.0;
	vtkContextMouseEvent cm;
	cm.SetPos(vtkVector2f((float)ax, (float)ay));
	const bool onLegend = lg->Hit(cm);               // the box as the last paint laid it out
	if (dx != 0.0 || dy != 0.0) {
		const double dpr = p->widget->devicePixelRatioF();
		const int H = p->widget->renderWindow()->GetSize()[1];
		auto q = [&](double sx, double sy) { return QPointF(sx / dpr, (H - sy) / dpr); };
		auto send = [&](QEvent::Type t, const QPointF &at, Qt::MouseButtons bs) {
			QMouseEvent ev(t, at, p->widget->mapToGlobal(at), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, bs, Qt::NoModifier);
			QApplication::sendEvent(p->widget, &ev);
		};
		send(QEvent::MouseButtonPress, q(ax, ay), Qt::LeftButton);
		for (int k = 1; k <= 5; ++k)
			send(QEvent::MouseMove, q(ax + dx * k / 5.0, ay + dy * k / 5.0), Qt::LeftButton);
		send(QEvent::MouseButtonRelease, q(ax + dx, ay + dy), Qt::NoButton);
		for (int i = 0; i < 3; ++i) QApplication::processEvents();
		p->widget->renderWindow()->Render();
	}
	const float *pt = lg->GetPoint();
	const double v[] = { pt[0], pt[1], lg->GetHorizontalAlignment() == vtkChartLegend::CUSTOM ? 1.0 : 0.0,
	                     onLegend ? 1.0 : 0.0 };
	const int n = std::min(cap, (int)(sizeof(v) / sizeof(v[0])));
	for (int i = 0; i < n; ++i) out[i] = v[i];
	return n;
}
//  - switch the Spector-Grant tool on for series `sel` with wavenumber unit factor `unit` (what its
//    toggle does after the unit question, which a test cannot answer), or off (sel < 0).
GMTVTK_API int gmtvtk_xyplot_sg_on_test(void *handle, int sel, double unit) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || p->pages.empty()) return 0;
	XYPage &pg = xyCur(p);
	if (sel >= 0) {
		pg.sgSel = sel; pg.sgUnit = unit; pg.sgActive = true;
		xySGShowLines(pg, true);
	}
	else {
		pg.sgActive = false; pg.sgDragging = false;
		if (pg.sgFit) { pg.chart->RemovePlotInstance(pg.sgFit); pg.sgFit = nullptr; }
		pg.sgFitTable = nullptr;
		xySGShowLines(pg, false);
	}
	p->widget->renderWindow()->Render();
	return 1;
}
//  - the current page's kept Spector-Grant lines: out[0] = count, then 7 per line (x0 y0 x1 y1 m b
//    depth). Returns the numbers filled.
GMTVTK_API int gmtvtk_xyplot_sg_state_test(void *handle, double *out, int cap) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !out || cap < 1 || p->pages.empty()) return 0;
	const XYPage &pg = xyCur(p);
	int n = 0;
	out[n++] = (double)pg.sgLines.size();
	for (const XYSGLine &l : pg.sgLines)
		for (double v : { l.x0, l.y0, l.x1, l.y1, l.m, l.b, l.depth })
			if (n < cap) out[n++] = v;
	return n;
}

// test hook: what the X,Y Misc menu SHOWS — out[0] "Log X axis" checked, out[1] "Log Y axis"
// checked, out[2] the checked "Time axis (X)" item (its xTimeFmt code, -1 none). Returns 1, 0 if no menu.
GMTVTK_API int gmtvtk_xyplot_misc_state_test(void *handle, int *out) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !out || !p->actLogX || !p->actLogY) return 0;
	out[0] = p->actLogX->isChecked() ? 1 : 0;
	out[1] = p->actLogY->isChecked() ? 1 : 0;
	out[2] = -1;
	for (int i = 0; i < 6; ++i) if (p->actTime[i] && p->actTime[i]->isChecked()) out[2] = i;
	return 1;
}

// test hook: the Profile panel's curve marker of window `handle` — set it to `setX` unless that is
// NaN (through the panel's own setMarker, so every linked view follows), and return where it is.
GMTVTK_API double gmtvtk_profile_marker_test(void *handle, double setX) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->prof) return std::numeric_limits<double>::quiet_NaN();
	if (!std::isnan(setX)) s->prof->setMarker(setX);
	return s->prof->markerX();
}

// test hook: the dot an "Extract profile…" curve of the current page shows on its drawn line. out3 =
// the dot's TRUE x, y, z (NaN when it has no point). Returns 1 when the dot is on screen, 0 when it is
// hidden or not built, -1 when no curve of the page is linked to a line. Not xyAlive (per-DLL registry).
GMTVTK_API int gmtvtk_xyplot_linedot_test(void *handle, double *out3) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || p->pages.empty() || !out3) return -1;
	out3[0] = out3[1] = out3[2] = std::numeric_limits<double>::quiet_NaN();
	for (auto &se : xyCur(p).series) {
		XYLineLink *L = se.lineLink.get();
		if (!L) continue;
		if (!L->dot || !L->dotPD) return 0;
		if (L->dotPD->GetNumberOfPoints() > 0) L->dotPD->GetPoint(0, out3);
		return L->dot->GetVisibility() ? 1 : 0;
	}
	return -1;
}

GMTVTK_API int gmtvtk_xyplot_screenshot_test(void *handle, const char *path) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win || !path) return 0;
	QPixmap pm = p->win->grab();
	return pm.save(QString::fromUtf8(path), "PNG") ? 1 : 0;
}

// test hook: does the Scene Objects row whose label is `label` answer a DOUBLE-CLICK (i.e. is its
// rename gesture wired)? Returns 1 when the row exists and carries an onDoubleClick, 0 when it
// exists without one, -1 when there is no such row. Checking the handler rather than firing it: the
// rename itself opens a modal prompt, which a test cannot answer.
GMTVTK_API int gmtvtk_objrow_hasdbl_test(void *handle, const char *label) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->objPanel || !label) return -1;
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget *>();
	if (!tree) return -1;
	const QString want = QString::fromUtf8(label);
	QList<QTreeWidgetItem *> stack;
	for (int i = 0; i < tree->topLevelItemCount(); ++i) stack << tree->topLevelItem(i);
	while (!stack.isEmpty()) {
		QTreeWidgetItem *it = stack.takeFirst();
		for (int i = 0; i < it->childCount(); ++i) stack << it->child(i);
		QWidget *w = tree->itemWidget(it, 0);
		if (!w) continue;
		// ClickableLabel has no Q_OBJECT (it needs none), so findChildren cannot ask for it by type —
		// walk the QLabels and cast.
		for (QLabel *lb : w->findChildren<QLabel *>()) {
			if (lb->text() != want) continue;
			ClickableLabel *cl = dynamic_cast<ClickableLabel *>(lb);
			return (cl && cl->onDoubleClick) ? 1 : 0;
		}
	}
	return -1;
}

// test hook: grab a PT picker (Cartas Militares / LIDAR2011) by its window title, so a test -- or a
// pair of eyes -- can SEE what the tile mesh actually paints (the sheet numbers, the selection, the
// background placement) instead of trusting the paint code. Returns 1 when a window with that title
// was found and the PNG written.
GMTVTK_API int gmtvtk_pt_picker_shot_test(const char *title, const char *path) {
	if (!title || !path) return 0;
	const QString want = QString::fromUtf8(title);
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (w->windowTitle() != want) continue;
		QPixmap pm = w->grab();
		return pm.save(QString::fromUtf8(path), "PNG") ? 1 : 0;
	}
	return 0;
}

// test hook: open the FFT tool on `scene`, optionally CLICK one of its buttons by objectName (the
// real handler runs, exactly as a user click would), and grab the dialog as a PNG so a test can see
// the live layout instead of trusting the .ui. Returns 1 when the dialog opened and, if a button was
// asked for, that button existed. `button`/`path` may be empty/null.
// Interpolate's Options are remembered: a dialog takes `value` for option `key` of `method` and saves it the
// way Options > OK does (saveOptions); it closes; a NEW dialog then reads that option back (optValue). The
// value read -> out (cap bytes). The iGMT.ini entry it went through is put back as it was. 1 = ran
GMTVTK_API int gmtvtk_interp_options_roundtrip_test(void *handle, const char *method, const char *key,
                                                    const char *value, char *out, int cap) {
	Scene *s = static_cast<Scene *>(handle);
	// the window comes from the production library: its Scene is the same struct, but not in THIS library's
	// registry, so sceneAlive() would refuse it -- a non-null pointer to a live window is all this needs
	if (!s || !s->win || !method || !key || !value || !out || cap <= 0) return 0;
	const QString m = QString::fromUtf8(method), k = QString::fromUtf8(key);
	const QString iniKey = "Interpolate/" + m + "/" + k;
	QSettings st0 = igmtSettings();
	const bool had = st0.contains(iniKey);
	const QVariant was = st0.value(iniKey);
	auto *a = new InterpolationDialog(s->win, s);
	if (!a->dlg) return 0;
	a->optVals[m][k] = QString::fromUtf8(value);
	a->saveOptions(m);
	a->dlg->close();                             // WA_DeleteOnClose: the dialog and its wrapper go
	QApplication::processEvents();
	auto *b = new InterpolationDialog(s->win, s);
	if (!b->dlg) return 0;
	QString got;
	for (const auto &o : InterpolationDialog::optionSpec(m))
		if (o.key == k) got = b->optValue(m, o);
	b->dlg->close();
	QApplication::processEvents();
	QSettings st1 = igmtSettings();             // the user's own entry back
	if (had) st1.setValue(iniKey, was);
	else st1.remove(iniKey);
	snprintf(out, size_t(cap), "%s", got.toUtf8().constData());
	return 1;
}

// Ctrl+left-drag's profile start (profilerBegin) at the CENTRE of window `handle`'s view: 1 = a profile
// track started there (and is ended again at once), 0 = the window refused it. The window may come from
// the production library (same Scene struct, not in this library's registry).
GMTVTK_API int gmtvtk_profile_begin_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->widget || !s->widget->renderWindow()) return 0;
	const int *sz = s->widget->renderWindow()->GetSize();
	if (!profilerBegin(s, sz[0] / 2, sz[1] / 2)) return 0;
	profilerEnd(s);
	return 1;
}

// A whole Ctrl+left-drag profile: begin at view fraction (fx0,fy0), drag to (fx1,fy1), release — the
// same profilerBegin/Drag/End the gesture runs. Returns the track's point count (0 = no track).
GMTVTK_API int gmtvtk_profile_drag_test(void *handle, double fx0, double fy0, double fx1, double fy1) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->widget || !s->widget->renderWindow()) return 0;
	const int *sz = s->widget->renderWindow()->GetSize();
	if (!profilerBegin(s, int(fx0 * sz[0]), int(fy0 * sz[1]))) return 0;
	profilerDrag(s, int(fx1 * sz[0]), int(fy1 * sz[1]));
	profilerEnd(s);
	QApplication::processEvents();
	return (s->profPD && s->profPD->GetPoints()) ? int(s->profPD->GetNumberOfPoints()) : 0;
}

// "Transplant 2nd grid"'s in-window source list for window `handle` (transplantCandidates): the other
// grids meeting the active grid's box, newline-joined. Empty = the tool goes straight to the file picker.
GMTVTK_API const char *gmtvtk_transplant_cands_test(void *handle) {
	static std::string out;
	Scene *s = static_cast<Scene *>(handle);
	out = s ? transplantCandidates(s).join("\n").toStdString() : std::string();
	return out.c_str();
}

// activeGridName for window `handle` ("" = the base surface): the grid every grid tool works on.
GMTVTK_API const char *gmtvtk_active_grid_name_test(void *handle) {
	static std::string out;
	Scene *s = static_cast<Scene *>(handle);
	out = s ? activeGridName(s) : std::string();
	return out.c_str();
}

// Rebuild window `handle`'s Scene Objects panel now — what any later action in the window does. A row
// whose existence wrongly hangs on a passing state (a checkbox) only shows that on the NEXT rebuild.
GMTVTK_API int gmtvtk_objects_rebuild_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s) return 0;
	rebuildSceneObjects(s);
	QApplication::processEvents();
	return 1;
}

GMTVTK_API int gmtvtk_fft_dialog_test(void *handle, const char *button, const char *path) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s) return 0;
	FFTStuffDialog::openFor(nullptr, s);
	auto it = FFTStuffDialog::registry().find(s);
	if (it == FFTStuffDialog::registry().end() || !it.value()->dlg) return 0;
	QDialog *d = it.value()->dlg;
	d->show();
	QApplication::processEvents();
	int ok = 1;
	if (button && *button) {
		QPushButton *b = d->findChild<QPushButton *>(QString::fromUtf8(button));
		if (!b) ok = 0;
		else { b->click();  QApplication::processEvents(); }
	}
	if (path && *path) {
		QApplication::processEvents();
		if (!d->grab().save(QString::fromUtf8(path), "PNG")) ok = 0;
	}
	return ok;
}

// test hook: open the Copernicus / ECMWF download dialog on `scene` and grab it as a PNG, so a test
// (or a pair of eyes) sees the LIVE dialog — the runtime-added bits included (the calendar icons
// that sit inside the two date boxes are added in C++, so they are invisible in the .ui itself).
// Returns 1 when the dialog opened and, if asked, the grab was written.
GMTVTK_API int gmtvtk_ecmwf_dialog_test(void *handle, const char *path) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s) return 0;
	auto *w = new EcmwfDialog(nullptr, s);
	if (!w->dlg) return 0;
	w->dlg->show();
	QApplication::processEvents();
	int ok = 1;
	if (path && *path) {
		QApplication::processEvents();
		if (!w->dlg->grab().save(QString::fromUtf8(path), "PNG")) ok = 0;
	}
	// The LOGICAL size (what the .ui's geometry is in), not the grab's device pixels.
	return ok ? (w->dlg->width() * 10000 + w->dlg->height()) : 0;
}

// test hook: tell THIS dll that `scene` is alive. `g_scenes` — the set `sceneAlive` answers from —
// is a file-static, so a window opened by the production gmtvtk.dll is invisible to this one, and
// every alive-gated path (parkTool and everything else that refuses to touch a dead scene) bails
// out here for a scene that is perfectly alive. The Scene struct is byte-identical between the two
// dlls (same source, same compiler), so adopting the pointer is the same mirroring the callback
// registrations already do.
static void testBorrowScene(Scene *s);   // below: borrow, given back when the window goes
// Does THIS dll still count `scene` as a live window? Pointer comparison only -- safe to ask about a
// window that is already gone, which is the point: after its window closes the answer must be 0.
GMTVTK_API int gmtvtk_scene_borrowed_test(void *scene) {
	return g_scenes.count(static_cast<Scene *>(scene)) ? 1 : 0;
}
GMTVTK_API int gmtvtk_scene_adopt_test(void *scene) {
	Scene *s = static_cast<Scene *>(scene);
	if (!s) return 0;
	testBorrowScene(s);
	return 1;
}

// test hook: minimise the FFT tool (which parks it in Scene Objects) or bring it back. `park` != 0
// runs the same parkNow() the minimise button reaches; 0 runs unpark(). Returns 1 when the dialog is
// hidden (parked) afterwards, 0 when it is visible — so a test can assert both directions.
GMTVTK_API int gmtvtk_fft_park_test(void *handle, int park) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s) return -1;
	auto it = FFTStuffDialog::registry().find(s);
	if (it == FFTStuffDialog::registry().end() || !it.value()->dlg) return -1;
	if (park) it.value()->parkNow();
	else      it.value()->unpark();
	QApplication::processEvents();
	return it.value()->dlg->isVisible() ? 0 : 1;
}

// test hook: CLOSE the FFT tool opened on `scene` by THIS dll (gmtvtk_fft_dialog_test). It is parentless
// and lives in this dll's own registry, so the production library's window teardown never sees it: a
// test that only closes its window left the dialog standing for the rest of the shard (2026-11-13).
// The dialog's own X: close() -> WA_DeleteOnClose -> its destroyed handler drops the registry entry.
// Returns 1 when no FFT tool is left for `scene`.
GMTVTK_API int gmtvtk_fft_close_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s) return 0;
	auto it = FFTStuffDialog::registry().find(s);
	if (it != FFTStuffDialog::registry().end() && it.value()->dlg) {
		it.value()->dlg->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QApplication::processEvents();
	}
	return FFTStuffDialog::registry().contains(s) ? 0 : 1;
}

// test hook: what the FFT tool's size boxes ended up holding (rows, cols) — the numbers every
// transform is then run at. out[0] = rows, out[1] = cols.
GMTVTK_API int gmtvtk_fft_sizes_test(void *handle, int *out2) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !out2) return 0;
	auto it = FFTStuffDialog::registry().find(s);
	if (it == FFTStuffDialog::registry().end() || !it.value()->dlg) return 0;
	out2[0] = it.value()->edRows ? it.value()->edRows->text().toInt() : -1;
	out2[1] = it.value()->edCols ? it.value()->edCols->text().toInt() : -1;
	return 1;
}

// test hook: fire the Object Manager's "Show in Data Table" action for series `idx` (same call
// xyObjMgrMenu makes), then grab the resulting floating, parentless QDialog (found by scanning
// top-level widgets -- it isn't a child of p->win, so p->win->grab() alone would miss it) as a PNG.
GMTVTK_API int gmtvtk_xyplot_show_table_test(void *handle, int idx, const char *path) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !path) return 0;
	xyShowDataTable(p, idx);
	QDialog *dlg = nullptr;
	for (QWidget *w : QApplication::topLevelWidgets())
		if (auto *d = qobject_cast<QDialog*>(w); d && d->isVisible()) dlg = d;
	if (!dlg) return 0;
	QPixmap pm = dlg->grab();
	return pm.save(QString::fromUtf8(path), "PNG") ? 1 : 0;
}

// test hook: diagnostic — the format (0=NativeFormat/registry, 1=IniFormat) and fileName() of the
// app's actual settings store (igmtSettings(), 30_app.cpp), into a caller buffer. Returns the format.
GMTVTK_API int gmtvtk_settings_format_test(char *buf, int cap) {
	QSettings st = igmtSettings();
	QByteArray fn = st.fileName().toUtf8();
	if (buf && cap > 0) {
		int n = std::min((int)fn.size(), cap - 1);
		memcpy(buf, fn.constData(), n);
		buf[n] = '\0';
	}
	return (int)st.format();
}

// Inject a 2-vertex fault line (lon1,lat1)->(lon2,lat2) into the scene so the apply logic has a
// target without going through the interactive draw tool. Returns the number of fault polygons.
GMTVTK_API int gmtvtk_fault_add_test(void *scene, double lon1, double lat1, double lon2, double lat2) {
	Scene *s = (Scene*)scene; if (!s) return 0;
	Polygon pg; pg.isFault = true; pg.closed = false; pg.name = "Fault 1";
	pg.v = { { lon1, lat1, 0.0 }, { lon2, lat2, 0.0 } };
	pg.stack = s->vecSeq++;
	polyRebuildLine(s, pg);
	pg.veOwner = activeOwnerTag(s);
	s->polys.push_back(pg);
	int n = 0; for (auto &p : s->polys) if (p.isFault) ++n;
	return n;
}

// test hook: inject a polygon/polyline from a flat xyz array (npts * 3 doubles) and put it straight
// into vertex-edit mode (polyEnterEdit) — bypasses the double-click-to-enter-edit gesture so the
// Ctrl+C-copies-line-vertices path (60_profile.cpp keyPressEvent) can be tested directly. Returns
// the new polygon's index (s->polyEdit).
GMTVTK_API int gmtvtk_poly_edit_add_test(void *scene, const double *xyz, int npts, int closed) {
	Scene *s = (Scene*)scene; if (!s || npts <= 0) return -1;
	Polygon pg; pg.closed = closed != 0; pg.name = "test poly";
	for (int i = 0; i < npts; ++i) pg.v.push_back({ xyz[3*i], xyz[3*i+1], xyz[3*i+2] });
	pg.stack = s->vecSeq++;
	polyRebuildLine(s, pg);
	pg.veOwner = activeOwnerTag(s);
	s->polys.push_back(pg);
	const int idx = (int)s->polys.size() - 1;
	polyEnterEdit(s, idx);
	return s->polyEdit;
}

// Run the real endpoint-recompute core (the same faultApplyGeom the dialog calls). Writes the new
// endpoint to out2[0..1] and returns the fault line's vertex count after the apply (0 on failure).
GMTVTK_API int gmtvtk_fault_apply_test(void *scene, double strike, double len, int geog, double *out2) {
	Scene *s = (Scene*)scene; if (!s) return 0;
	double lo = 0, la = 0;
	if (!faultApplyGeom(s, strike, len, geog != 0, &lo, &la)) return 0;
	if (out2) { out2[0] = lo; out2[1] = la; }
	for (auto &p : s->polys) if (p.isFault) return (int)p.v.size();
	return 0;
}

// test hook: newline-joined text of every label in the Scene Objects panel (lets the test assert
// the "<fault> — plane" handle row actually exists).
GMTVTK_API const char *gmtvtk_objrows_test(void *scene) {
	static std::string buf; buf.clear();
	Scene *s = (Scene*)scene; if (!s || !s->objPanel) return "";
	for (QLabel *l : s->objPanel->findChildren<QLabel*>()) {
		const std::string t = l->text().toStdString();
		if (!t.empty()) { buf += t; buf += '\n'; }
	}
	return buf.c_str();
}

// test hook: the icon kind (ObjIcon) the Scene Objects row labelled `label` wears; -1 when no such row.
GMTVTK_API int gmtvtk_objicon_test(void *scene, const char *label) {
	Scene *s = (Scene*)scene;
	if (!s || !s->objPanel || !label) return -1;
	for (QWidget *row : s->objPanel->findChildren<QWidget*>()) {
		QLabel *icon = nullptr; bool match = false;
		for (QLabel *l : row->findChildren<QLabel*>(QString(), Qt::FindDirectChildrenOnly)) {
			if (l->property("iconKind").isValid()) icon = l;
			else if (l->text() == QString::fromUtf8(label)) match = true;
		}
		if (match && icon) return icon->property("iconKind").toInt();
	}
	return -1;
}

// test hook: save Scene Objects icon `kind` (ObjIcon) as a PNG at `path`, to look at it. 1 = written.
GMTVTK_API int gmtvtk_objicon_png_test(int kind, const char *path) {
	ensureApp();
	return (path && makeObjectIcon(kind).save(QString::fromUtf8(path))) ? 1 : 0;
}

// test hook: the Scene Objects panel as a TREE -- one line per row, indented two spaces per level --
// so a test can assert PARENTING (a plot's elements hanging under their one master handle), which the
// flat gmtvtk_objrows_test above cannot show.
GMTVTK_API const char *gmtvtk_objtree_test(void *scene) {
	static std::string buf; buf.clear();
	Scene *s = (Scene*)scene;
	if (!s || !s->objPanel) return "";
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	if (!tree) return "";
	std::function<void(QTreeWidgetItem*, int)> walk = [&](QTreeWidgetItem *it, int depth) {
		QString label;
		if (QWidget *w = tree->itemWidget(it, 0)) {
			for (QLabel *l : w->findChildren<QLabel*>())
				if (!l->text().isEmpty()) { label = l->text(); break; }
		}
		if (label.isEmpty()) label = it->text(0);
		buf += std::string((size_t)depth * 2, ' ');
		buf += label.toStdString();
		buf += '\n';
		for (int i = 0; i < it->childCount(); ++i) walk(it->child(i), depth + 1);
	};
	for (int i = 0; i < tree->topLevelItemCount(); ++i) walk(tree->topLevelItem(i), 0);
	return buf.c_str();
}

// test hook: the same tree WITH EACH ROW'S CHECKBOX, "[x] label" / "[ ] label" ("    " when the row
// has none), so a test can assert the group-uncheck law on what the user actually sees.
GMTVTK_API const char *gmtvtk_objtree_checks_test(void *scene) {
	static std::string buf; buf.clear();
	Scene *s = (Scene*)scene;
	if (!s || !s->objPanel) return "";
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	if (!tree) return "";
	std::function<void(QTreeWidgetItem*, int)> walk = [&](QTreeWidgetItem *it, int depth) {
		QString label; const char *box = "    ";
		if (QWidget *w = tree->itemWidget(it, 0)) {
			for (QLabel *l : w->findChildren<QLabel*>())
				if (!l->text().isEmpty()) { label = l->text(); break; }
			if (QCheckBox *cb = w->findChild<QCheckBox*>()) box = cb->isChecked() ? "[x] " : "[ ] ";
		}
		if (label.isEmpty()) label = it->text(0);
		buf += std::string((size_t)depth * 2, ' ');
		buf += box;
		buf += label.toStdString();
		buf += '\n';
		for (int i = 0; i < it->childCount(); ++i) walk(it->child(i), depth + 1);
	};
	for (int i = 0; i < tree->topLevelItemCount(); ++i) walk(tree->topLevelItem(i), 0);
	return buf.c_str();
}

// test hook: the base surface row's "Remove" — the SAME sceneRemoveSurface its menu item calls.
// Returns 1 when there was a base surface to remove.
static void testBorrowScene(Scene *s);   // below: borrow, given back when the window goes
GMTVTK_API int gmtvtk_scene_remove_surface_test(void *scene) {
	Scene *s = (Scene*)scene;
	if (!s) return 0;
	testBorrowScene(s);                      // a window of the production dll: alive here too
	if (!sceneAlive(s) || (!s->surf && !s->surfGroup && !s->drape)) return 0;
	sceneRemoveSurface(s);
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	return 1;
}

// test hook: CLICK the checkbox of the Scene Objects row at `path` ("tsu.nc/z", "tsu.nc/z/Axes" —
// labels from the top, '/'-separated), exactly as the user's click does (QCheckBox::click, so its
// own toggled handler runs), then let the queued panel rebuild land. Returns the box's state AFTER
// the rebuild (1 checked / 0 unchecked), -1 when no such row or it has no checkbox.
GMTVTK_API int gmtvtk_objrow_click_test(void *scene, const char *path) {
	Scene *s = (Scene*)scene;
	if (!s || !s->objPanel || !path) return -1;
	const QStringList want = QString::fromUtf8(path).split('/');
	auto find = [&](QTreeWidget *tree) -> QCheckBox * {
		std::function<QCheckBox *(QTreeWidgetItem*, int)> walk = [&](QTreeWidgetItem *it, int depth) -> QCheckBox * {
			QString label; QCheckBox *cb = nullptr;
			if (QWidget *w = tree->itemWidget(it, 0)) {
				for (QLabel *l : w->findChildren<QLabel*>())
					if (!l->text().isEmpty()) { label = l->text(); break; }
				cb = w->findChild<QCheckBox*>();
			}
			if (label.isEmpty()) label = it->text(0);
			if (depth >= want.size() || label != want[depth]) return nullptr;
			if (depth == want.size() - 1) return cb;
			for (int i = 0; i < it->childCount(); ++i)
				if (QCheckBox *r = walk(it->child(i), depth + 1)) return r;
			return nullptr;
		};
		for (int i = 0; i < tree->topLevelItemCount(); ++i)
			if (QCheckBox *r = walk(tree->topLevelItem(i), 0)) return r;
		return nullptr;
	};
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	QCheckBox *cb = tree ? find(tree) : nullptr;
	if (!cb) return -1;
	cb->click();
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	tree = s->objPanel->findChild<QTreeWidget*>();
	cb = tree ? find(tree) : nullptr;
	return cb ? (cb->isChecked() ? 1 : 0) : -1;
}

// test hook: PRESS the label of the Scene Objects row whose text is `label` (any depth), exactly as the
// user's click does, and pick the item `item` of the menu it opens -- the whole user gesture, menu exec
// and all, so whatever the item's handler does to the panel (a Remove rebuilds it under the very row
// whose menu is running) happens as it does for the user. Returns 1 when the item was picked, 0 when
// the row was found but its menu had no such item, -1 when no such row.
GMTVTK_API int gmtvtk_objrow_menu_pick_test(void *scene, const char *label, const char *item) {
	Scene *s = (Scene*)scene;
	if (!s || !s->objPanel || !label || !item) return -1;
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	if (!tree) return -1;
	const QString want = QString::fromUtf8(label), what = QString::fromUtf8(item);
	ClickableLabel *row = nullptr;
	for (QTreeWidgetItemIterator it(tree); *it && !row; ++it) {
		QWidget *w = tree->itemWidget(*it, 0);
		if (!w) continue;
		for (QLabel *l : w->findChildren<QLabel*>())
			if (l->text() == want)
				if (auto *c = dynamic_cast<ClickableLabel *>(l)) { row = c; break; }
	}
	if (!row) return -1;
	// A row that also answers a double-click opens its menu only after the double-click interval
	// (ClickableLabel), so the menu is WAITED for -- polled until it is up, inside its own exec -- and
	// never left open: a menu nobody closes blocks the caller for good.
	auto st = std::make_shared<int>(0);                         // 0 waiting, 1 picked, 2 no such item
	QTimer *poll = new QTimer();
	poll->setInterval(20);
	QObject::connect(poll, &QTimer::timeout, [st, what]() {
		if (*st) return;
		auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
		if (!m) return;
		QAction *pick = nullptr;
		for (QAction *a : m->actions()) if (a->text() == what) pick = a;
		if (!pick) { *st = 2; m->close(); return; }
		*st = 1;
		m->setActiveAction(pick);                                   // highlighted, then Enter: the menu's own
		QKeyEvent k(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier); // activation, so exec returns `pick`
		QApplication::sendEvent(m, &k);
	});
	poll->start();
	const QPoint c = row->rect().center();
	QMouseEvent press(QEvent::MouseButtonPress, QPointF(c), row->mapToGlobal(QPointF(c)),
	                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(row, &press);
	QElapsedTimer t;
	t.start();
	while (!*st && t.elapsed() < 3000) QApplication::processEvents(QEventLoop::AllEvents, 20);
	poll->stop();
	delete poll;
	if (QWidget *p = QApplication::activePopupWidget()) p->close();   // whatever happened, no menu stays up
	for (int i = 0; i < 5; ++i) QApplication::processEvents();          // the deferred handler runs
	return *st == 1 ? 1 : 0;
}

// test hook: z-range + vertex count of the fault trace line geometry (draped if z spans the relief,
// a flat chord if ~constant). out[0]=zmin out[1]=zmax out[2]=npts. Returns 1 if a fault line exists.
GMTVTK_API int gmtvtk_trace_zbounds_test(void *scene, double *out) {
	Scene *s = (Scene*)scene; if (!s) return 0;
	for (auto &p : s->polys) if (p.isFault && p.linePD) {
		double b[6] = {0,0,0,0,0,0}; p.linePD->GetBounds(b);
		if (out) { out[0] = b[4]; out[1] = b[5]; out[2] = (double)p.linePD->GetNumberOfPoints(); }
		return 1;
	}
	return 0;
}

// test hook: drag focal-mechanism ball `idx` (0-based, plot order) by (dx,dy) in its own xy
// convention (see MecaBall's struct comment) — calls the SAME mecaDragTo the live mouse drag uses,
// skipping only the screen-to-world projection step. out3 (or null) receives [offX, offY, anchor?].
// Returns 1 if idx was valid.
GMTVTK_API int gmtvtk_meca_drag_test(void *scene, int idx, double dx, double dy, double *out3) {
	Scene *s = (Scene*)scene;
	if (!s || idx < 0 || idx >= (int)s->mecaBalls.size()) return 0;
	MecaBall &mb = s->mecaBalls[idx];
	mecaDragTo(s, idx, mb.x0 + dx, mb.y0 + dy);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	if (out3) { out3[0] = mb.offX; out3[1] = mb.offY; out3[2] = mb.anchor ? 1.0 : 0.0; }
	return 1;
}

// test hook: the frame of the axes set the window currently answers for (axesForActive) —
// out7 = [hasSet, x0, x1, y0, y1, z0, z1]. This is what a reframe/Z-grow actually moves, so it is
// what a reframe test must read (the scene's own zmin/zmax describe the base GRID's data, not the
// frame). Returns 1 when a set owns the display, 0 when none does.
GMTVTK_API int gmtvtk_active_axes_test(void *scene, double *out7) {
	Scene *s = (Scene*)scene;
	if (!s || !out7) return 0;
	AxesSet *A = axesForActive(s);
	out7[0] = A ? 1.0 : 0.0;
	if (!A) { for (int i = 1; i < 7; ++i) out7[i] = 0.0;  return 0; }
	out7[1] = A->x0; out7[2] = A->x1; out7[3] = A->y0; out7[4] = A->y1; out7[5] = A->z0; out7[6] = A->z1;
	return 1;
}

// test hook: diagnostic — s->symArmed, whether the yellow handle actor exists/is visible, and its
// current point count. out4 = [symArmed, handleExists, handleVisible, handleNumPoints].
GMTVTK_API void gmtvtk_sym_debug_test(void *scene, double *out4) {
	Scene *s = (Scene*)scene;
	if (!s || !out4) return;
	out4[0] = s->symArmed;
	out4[1] = s->symHandle ? 1 : 0;
	out4[2] = (s->symHandle && s->symHandle->GetVisibility()) ? 1 : 0;
	out4[3] = (s->symHandlePD && s->symHandlePD->GetPoints()) ? s->symHandlePD->GetPoints()->GetNumberOfPoints() : 0;
}

// test hook: what a symbol LAYER is DRAWING right now (not what it was asked for) —
// out5 = [solid3D, wantSolid, scalingByPerPointSize, npts, sizePx]. `scalingByPerPointSize` reads the
// live mapper/glyph scale mode, so a layer that carries per-point factors but ignores them (the
// vtkGlyph3DMapper bug) reads 0 here. Returns 0 when idx is out of range.
GMTVTK_API int gmtvtk_symbol_layer_test(void *scene, int idx, double *out5) {
	Scene *s = (Scene*)scene;
	if (!s || !out5 || idx < 0 || (size_t)idx >= s->symbols.size()) return 0;
	SymbolLayer &sl = s->symbols[(size_t)idx];
	bool byScalar = false;
	if (sl.glyphMapper)  byScalar = (sl.glyphMapper->GetScaleMode() == vtkGlyph3DMapper::SCALE_BY_MAGNITUDE);
	else if (sl.glyph)   byScalar = (sl.glyph->GetScaleMode() == VTK_SCALE_BY_SCALAR);
	vtkPolyData *in = symInputPD(sl);
	out5[0] = sl.solid3D ? 1 : 0;
	out5[1] = sl.wantSolid ? 1 : 0;
	out5[2] = byScalar ? 1 : 0;
	out5[3] = (in && in->GetPoints()) ? (double)in->GetPoints()->GetNumberOfPoints() : 0.0;
	out5[4] = sl.sizePx;
	return 1;
}

// test hook: run the window's OWN seismicity step (sendSeismicity, 70_window.cpp) with `params`,
// skipping only the modal dialog that would normally produce them — the base-map check and the
// visible-region append are exercised for real. Returns 0 if the window has no such step.
GMTVTK_API int gmtvtk_seismicity_send_test(void *scene, const char *params) {
	Scene *s = (Scene*)scene;
	if (!s || !s->sendSeismicityFn) return 0;
	s->sendSeismicityFn(params ? params : "");
	return 1;
}

// test hook: how many pixels of the RENDERED IMAGE are within `tol` of colour (r,g,b), 0..1 each.
// Reads the framebuffer in memory (no file), so a test can assert what is ACTUALLY ON SCREEN rather
// than what the scene graph says should be — the difference between "the layer is in the right
// renderer" and "the surface really does hide what is buried under it".
GMTVTK_API int gmtvtk_pixel_count_test(void *scene, double r, double g, double b, double tol) {
	Scene *s = (Scene*)scene;
	if (!s || !s->widget || !s->widget->renderWindow()) return -1;
	vtkRenderWindow *rw = s->widget->renderWindow();
	rw->Render();
	const int *sz = rw->GetSize();
	if (!sz || sz[0] <= 0 || sz[1] <= 0) return -1;
	vtkNew<vtkUnsignedCharArray> px;
	if (!rw->GetPixelData(0, 0, sz[0] - 1, sz[1] - 1, /*front=*/1, px.GetPointer())) return -1;
	const vtkIdType n = px->GetNumberOfTuples();
	const int nc = px->GetNumberOfComponents();
	if (nc < 3) return -1;
	const double tr = r * 255.0, tg = g * 255.0, tb = b * 255.0, t = tol * 255.0;
	int hits = 0;
	for (vtkIdType i = 0; i < n; ++i) {
		const unsigned char *p = px->GetPointer(i * nc);
		if (std::fabs(p[0] - tr) <= t && std::fabs(p[1] - tg) <= t && std::fabs(p[2] - tb) <= t) ++hits;
	}
	return hits;
}

// test hook: the SYMBOL TOOLTIP the cursor would get over the symbol plotted at TRUE world (x,y,z) —
// the point is projected to its pixel exactly as the live hover does, then pickSymbolInfoAt runs.
// Empty (return 0) when no symbol there answers, which is also what "the terrain hides it" looks like.
GMTVTK_API int gmtvtk_symbol_hover_test(void *scene, double x, double y, double z, char *out, int cap) {
	Scene *s = (Scene*)scene;
	if (!s || !s->ren || !out || cap <= 0) return 0;
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	double wp[3];
	sceneGeoToWorld(s, x, y, s->flat2d ? 0.0 : z, wp);      // flat-2D squashes the layer onto the map
	s->ren->SetWorldPoint(wp[0], wp[1], wp[2], 1.0);
	s->ren->WorldToDisplay();
	double d[3];  s->ren->GetDisplayPoint(d);
	std::string txt;
	if (!pickSymbolInfoAt(s, (int)std::lround(d[0]), (int)std::lround(d[1]), txt)) return 0;
	const int n = (int)std::min<size_t>(txt.size(), (size_t)cap - 1);
	memcpy(out, txt.data(), (size_t)n);  out[n] = 0;
	return n;
}

// test hook: is symbol layer `idx` parked on the DEPTH-CLEARED OVERLAY layer (drawn over everything,
// the flat-2-D map-marker rule) or in the main renderer (real depth test, so terrain above a buried
// hypocentre hides it)? 1 = overlay, 0 = main renderer, -1 = no such layer.
GMTVTK_API int gmtvtk_symbol_toplayer_test(void *scene, int idx) {
	Scene *s = (Scene*)scene;
	if (!s || idx < 0 || (size_t)idx >= s->symbols.size()) return -1;
	vtkActor *a = s->symbols[(size_t)idx].actor.Get();
	if (!a) return -1;
	return (s->axesRen && s->axesRen->HasViewProp(a)) ? 1 : 0;
}

// test hook: the DATA TABLE symbol layer `idx` carries — "<ncols>;<nrows>;<hdr,…>;<row0,…>", the
// same strings "Show data table" puts in its cells. Empty when the layer carries no data.
GMTVTK_API int gmtvtk_symbol_table_test(void *scene, int idx, char *buf, int cap) {
	Scene *s = (Scene*)scene;
	if (!s || !buf || cap <= 0 || idx < 0 || (size_t)idx >= s->symbols.size()) return 0;
	SymbolLayer &sl = s->symbols[(size_t)idx];
	std::string o = std::to_string((int)sl.dataHdr.size()) + ';' + std::to_string((int)sl.dataRows.size()) + ';';
	for (size_t i = 0; i < sl.dataHdr.size(); ++i) { if (i) o += ','; o += sl.dataHdr[i]; }
	o += ';';
	if (!sl.dataRows.empty())
		for (size_t i = 0; i < sl.dataRows[0].size(); ++i) { if (i) o += ','; o += sl.dataRows[0][i]; }
	const int n = (int)std::min<size_t>(o.size(), (size_t)cap - 1);
	memcpy(buf, o.data(), (size_t)n);  buf[n] = 0;
	return n;
}

// test hook: remove symbol layer `idx` through the SAME function the properties menu's Remove uses
// (symbolRemoveLayer, 50_scene.cpp) — not a bypass. Returns 1 when a layer was removed.
GMTVTK_API int gmtvtk_symbol_remove_test(void *scene, int idx) {
	Scene *s = (Scene*)scene;
	if (!s || idx < 0 || (size_t)idx >= s->symbols.size()) return 0;
	vtkActor *a = s->symbols[(size_t)idx].actor.Get();
	const int ok = symbolRemoveLayer(s, a) ? 1 : 0;
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return ok;
}

// test hook: send a synthetic Ctrl+C key press to the GL widget (GLView::keyPressEvent) — same
// dispatch mechanism as gmtvtk_symbol_ui_drag_test's mouse events, exercising the REAL copy-armed-
// symbol-to-clipboard code path, not a bypass.
GMTVTK_API void gmtvtk_send_ctrlc_test(void *scene) {
	Scene *s = (Scene*)scene;
	if (!s || !s->widget) return;
	QKeyEvent ev(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier, "c");
	QApplication::sendEvent(s->widget, &ev);
}

// test hook: current camera position(3)+focal point(3) into out6 — used to prove Ctrl+C does/doesn't
// leak into the gizmo's bare-'c' recenter-camera hotkey (20_gizmo.cpp KeyCB) when the copy-armed-
// symbol branch (60_profile.cpp) doesn't consume the event. Returns 1 if scene/camera valid.
GMTVTK_API int gmtvtk_camera_get_test(void *scene, double *out6) {
	Scene *s = (Scene*)scene;
	if (!s || !s->ren || !out6) return 0;
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (!cam) return 0;
	double pos[3], fp[3]; cam->GetPosition(pos); cam->GetFocalPoint(fp);
	for (int i = 0; i < 3; ++i) { out6[i] = pos[i]; out6[3+i] = fp[i]; }
	return 1;
}

// test hook: current clipboard text (UTF-8, caller-owned buffer semantics like other _test string
// getters — returns a pointer to a static buffer, valid until the next call).
GMTVTK_API const char *gmtvtk_clipboard_get_test() {
	static std::string buf;
	buf = QApplication::clipboard()->text().toStdString();
	return buf.c_str();
}

// test hook: place a NATIVE symbol (kind 0=circle/1=square/2=star, GMT codes c/s/a) at world
// (x,y,z), on-screen size `sizePx`, bypassing pixel-picking — mirrors gmtvtk_fault_add_test's
// world-coords pattern. Calls the SAME addSymbols (oneShot=true) the live one-click Symbols
// flyout uses. Returns the new layer's index in s->symbols, or -1.
GMTVTK_API int gmtvtk_symbol_add_test(void *scene, int kind, double x, double y, double z, double sizePx) {
	Scene *s = (Scene*)scene;
	if (!s) return -1;
	const double w[3] = { x, y, z };
	const char *sym = kind == 0 ? "c" : kind == 1 ? "s" : "a";
	addSymbols(s, w, 1, sym, sizePx, 1, 1.0, 0.55, 0.0, 0.0, 0.0, 0.0, 1.0, "", nullptr, true);
	return (int)s->symbols.size() - 1;
}

// test hook: drag native symbol `idx` (index into s->symbols) to world (x,y,z) — calls the SAME
// single-point update the live double-click-then-drag uses (mirrors gmtvtk_meca_drag_test).
GMTVTK_API int gmtvtk_symbol_drag_test(void *scene, int idx, double x, double y, double z) {
	Scene *s = (Scene*)scene;
	if (!s || idx < 0 || idx >= (int)s->symbols.size()) return 0;
	SymbolLayer &sl = s->symbols[idx];
	auto *pd = symInputPD(sl);
	if (!pd || !pd->GetPoints() || pd->GetPoints()->GetNumberOfPoints() == 0) return 0;
	symbolSetPointTrue(s, sl, 0, x, y, z);          // the SAME single writer the live drag uses
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// test hook: current world (x,y,z) of symbol layer `idx`'s single point (TRUE coords, x un-baked
// out of xfac). Returns 1 if idx valid and has a point.
GMTVTK_API int gmtvtk_symbol_get_pos_test(void *scene, int idx, double *out3) {
	Scene *s = (Scene*)scene;
	if (!s || idx < 0 || idx >= (int)s->symbols.size() || !out3) return 0;
	SymbolLayer &sl = s->symbols[idx];
	auto *pd = symInputPD(sl);
	if (!pd || !pd->GetPoints() || pd->GetPoints()->GetNumberOfPoints() == 0) return 0;
	symbolGetPointTrue(s, sl, 0, out3);             // the read half of the same pair
	return 1;
}

// test hook: hover the cursor over world (x,y) with a GENUINE QMouseEvent (the same dispatch a live
// mouse takes, so the whole readout path runs) and hand back what the status bar then reads.
GMTVTK_API int gmtvtk_hover_readout_test(void *scene, double x, double y, char *out, int cap) {
	Scene *s = (Scene*)scene;
	if (!s || !s->widget || !s->ren || !s->widget->renderWindow() || !s->win) return 0;
	const double dpr = s->widget->devicePixelRatioF();
	const int Hpx = s->widget->renderWindow()->GetSize()[1];
	double wp[3];  sceneGeoToWorld(s, x, y, 0.0, wp);
	s->ren->SetWorldPoint(wp[0], wp[1], wp[2], 1.0);
	s->ren->WorldToDisplay();
	double d[3]; s->ren->GetDisplayPoint(d);
	const QPointF p(d[0] / dpr, (Hpx - d[1]) / dpr);
	s->win->statusBar()->clearMessage();       // else a leftover message reads as a successful hover
	QMouseEvent ev(QEvent::MouseMove, p, s->widget->mapToGlobal(p.toPoint()),
	               Qt::NoButton, Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(s->widget, &ev);
	QApplication::processEvents();
	QString m = s->win->statusBar()->currentMessage();
	// Nothing to read means the readout never fired — say WHERE the hover landed, so a test can tell
	// "the readout is broken" from "the synthetic point missed the widget".
	if (m.isEmpty() || m == "ready") {
		double nr[4], fr[4];
		s->ren->SetDisplayPoint(d[0], d[1], 0.0); s->ren->DisplayToWorld();
		for (int i = 0; i < 4; ++i) nr[i] = s->ren->GetWorldPoint()[i];
		s->ren->SetDisplayPoint(d[0], d[1], 1.0); s->ren->DisplayToWorld();
		for (int i = 0; i < 4; ++i) fr[i] = s->ren->GetWorldPoint()[i];
		if (nr[3] != 0.0) { nr[0] /= nr[3]; nr[1] /= nr[3]; nr[2] /= nr[3]; }
		if (fr[3] != 0.0) { fr[0] /= fr[3]; fr[1] /= fr[3]; fr[2] /= fr[3]; }
		m = QString("<no readout:%1> p=(%2,%3) gridZ=%4 actZ=%5 imageOnly=%6 nrz=%7 frz=%8 "
		            "gbox=%9/%10/%11/%12 xfac=%13")
		        .arg(m.isEmpty() ? "blank" : "ready")
		        .arg(p.x(), 0, 'f', 1).arg(p.y(), 0, 'f', 1)
		        .arg((int)s->gridZ.size()).arg(s->actZ ? (int)s->actZ->size() : -1)
		        .arg(s->imageOnly ? 1 : 0)
		        .arg(nr[2], 0, 'g', 6).arg(fr[2], 0, 'g', 6)
		        .arg(s->gx0, 0, 'g', 6).arg(s->gx1, 0, 'g', 6)
		        .arg(s->gy0, 0, 'g', 6).arg(s->gy1, 0, 'g', 6)
		        .arg(s->xfac, 0, 'g', 6);
	}
	const QByteArray msg = m.toUtf8();
	if (out && cap > 0) { qstrncpy(out, msg.constData(), cap); }
	return (int)msg.size();
}

// test hook: simulate a REAL double-click-then-drag gesture at world (x1,y1,z1), dragging to world
// (x2,y2,z2), by sending genuine QMouseEvents through s->widget — the SAME Qt dispatch path a live
// user's mouse goes through (GLView's overridden mousePress/DblClick/Move/ReleaseEvent, the gizmo's
// abort-guard, the symArmed/symLayerDrag state machine) — NOT just the underlying point-update
// code (that's gmtvtk_symbol_drag_test). Sequence: press-release-press-DBLCLICK-release (a complete
// double-click gesture, arms it), THEN a SEPARATE press-move-release (the actual drag).
GMTVTK_API int gmtvtk_symbol_ui_drag_test(void *scene, double x1, double y1, double z1,
                                          double x2, double y2, double z2) {
	Scene *s = (Scene*)scene;
	if (!s || !s->widget || !s->ren || !s->widget->renderWindow()) return 0;
	vtkRenderer *ren = s->ren;
	const double zc = sceneZScale(s);
	const double dpr = s->widget->devicePixelRatioF();
	const int Hpx = s->widget->renderWindow()->GetSize()[1];
	auto toLogical = [&](double wx, double wy, double wz) -> QPointF {
		double wp[3];  sceneGeoToWorld(s, wx, wy, wz, wp);
		ren->SetWorldPoint(wp[0], wp[1], wp[2], 1.0);
		ren->WorldToDisplay();
		double d[3]; ren->GetDisplayPoint(d);
		return QPointF(d[0] / dpr, (Hpx - d[1]) / dpr);
	};
	const QPointF p1 = toLogical(x1, y1, z1), p2 = toLogical(x2, y2, z2);
	QWidget *w = s->widget;
	auto send = [&](QEvent::Type t, const QPointF &p, Qt::MouseButton btn, Qt::MouseButtons btns) {
		QMouseEvent ev(t, p, w->mapToGlobal(p.toPoint()), btn, btns, Qt::NoModifier);
		QApplication::sendEvent(w, &ev);
	};
	send(QEvent::MouseButtonPress,    p1, Qt::LeftButton, Qt::LeftButton);
	send(QEvent::MouseButtonRelease,  p1, Qt::LeftButton, Qt::NoButton);
	send(QEvent::MouseButtonPress,    p1, Qt::LeftButton, Qt::LeftButton);
	send(QEvent::MouseButtonDblClick, p1, Qt::LeftButton, Qt::LeftButton);
	send(QEvent::MouseButtonRelease,  p1, Qt::LeftButton, Qt::NoButton);
	send(QEvent::MouseButtonPress,    p1, Qt::LeftButton, Qt::LeftButton);
	send(QEvent::MouseMove,           p2, Qt::LeftButton, Qt::LeftButton);
	send(QEvent::MouseButtonRelease,  p2, Qt::LeftButton, Qt::NoButton);
	s->widget->renderWindow()->Render();
	return 1;
}

// test hook: PLAIN click (press-move-release, NO double-click, NO arm toggle) at world (x,y,z),
// with the release offset by (dxPx,dyPx) SCREEN pixels from the press — simulates the sub-pixel
// jitter a real mouse has between down and up on an already-armed symbol, to test whether that
// alone (i.e. NOT a deliberate drag gesture) nudges the symbol via the symArmed/symLayerDrag
// press-starts-a-drag-with-no-threshold path (85_polygon.cpp:1475).
GMTVTK_API int gmtvtk_symbol_click_jitter_test(void *scene, double x, double y, double z,
                                               double dxPx, double dyPx) {
	Scene *s = (Scene*)scene;
	if (!s || !s->widget || !s->ren || !s->widget->renderWindow()) return 0;
	vtkRenderer *ren = s->ren;
	const double zc = sceneZScale(s);
	const double dpr = s->widget->devicePixelRatioF();
	const int Hpx = s->widget->renderWindow()->GetSize()[1];
	double wp[3];  sceneGeoToWorld(s, x, y, z, wp);
	ren->SetWorldPoint(wp[0], wp[1], wp[2], 1.0);
	ren->WorldToDisplay();
	double d[3]; ren->GetDisplayPoint(d);
	const QPointF p1(d[0] / dpr, (Hpx - d[1]) / dpr);
	const QPointF p2 = p1 + QPointF(dxPx, dyPx);
	QWidget *w = s->widget;
	auto send = [&](QEvent::Type t, const QPointF &p, Qt::MouseButton btn, Qt::MouseButtons btns) {
		QMouseEvent ev(t, p, w->mapToGlobal(p.toPoint()), btn, btns, Qt::NoModifier);
		QApplication::sendEvent(w, &ev);
	};
	send(QEvent::MouseButtonPress,   p1, Qt::LeftButton, Qt::LeftButton);
	send(QEvent::MouseMove,          p2, Qt::LeftButton, Qt::LeftButton);
	send(QEvent::MouseButtonRelease, p2, Qt::LeftButton, Qt::NoButton);
	s->widget->renderWindow()->Render();
	return 1;
}

// test hook: flip the flat-2D / 3-D view mode (drives the same sceneSetFlat2D the toolbar uses).
GMTVTK_API void gmtvtk_set_flat2d_test(void *scene, int on) {
	Scene *s = (Scene*)scene; if (!s) return;
	sceneSetFlat2D(s, on != 0);
}


// test hooks: open / close the REAL Vertical-elastic-deformation dialog (drives the actual lifecycle,
// so the test sees whether the plane + handle SURVIVE the dialog closing). open returns 1 if a dialog
// is up; close fires the destroyed handler (WA_DeleteOnClose).
GMTVTK_API int gmtvtk_fault_open_dialog_test(void *scene) {
	Scene *s = (Scene*)scene; if (!s) return 0;
	faultRunDialog(s);
	return s->elasticDlg ? 1 : 0;
}
GMTVTK_API void gmtvtk_fault_close_dialog_test(void *scene) {
	Scene *s = (Scene*)scene; if (!s || !s->elasticDlg) return;
	s->elasticDlg->close();
}

// test hooks: open/close the REAL IGRF Calculator (drives the actual QUiLoader load path, not a
// stand-in) and report back what it actually loaded — proof the .ui is respected, not a claim.
// out[0]=width out[1]=height out[2]=mapArea found out[3]=latDec found out[4]=fieldCombo item count
// out[5]=magFile1Edit found out[6]=xMin(geometry box) found. Returns 1 if the dialog loaded at all.
static IgrfDialog *g_igrfTestDlg = nullptr;
GMTVTK_API int gmtvtk_igrf_open_dialog_test(double *out) {
	ensureApp();   // QWidget ctor crashes hard with no QApplication instance yet
	if (g_igrfTestDlg && g_igrfTestDlg->dlg) g_igrfTestDlg->dlg->close();
	g_igrfTestDlg = new IgrfDialog(nullptr, nullptr);
	if (!g_igrfTestDlg->dlg) return 0;
	g_igrfTestDlg->dlg->show();
	QApplication::processEvents();
	if (out) {
		out[0] = g_igrfTestDlg->dlg->width();
		out[1] = g_igrfTestDlg->dlg->height();
		out[2] = g_igrfTestDlg->mapArea ? 1 : 0;
		out[3] = g_igrfTestDlg->latDec ? 1 : 0;
		out[4] = g_igrfTestDlg->fieldCombo ? g_igrfTestDlg->fieldCombo->count() : -1;
		out[5] = g_igrfTestDlg->magFile1Edit ? 1 : 0;
		out[6] = g_igrfTestDlg->xMin ? 1 : 0;
		out[7] = g_igrfTestDlg->dlg->maximumWidth();
		out[8] = g_igrfTestDlg->dlg->maximumHeight();
		out[9] = g_igrfTestDlg->dlg->minimumWidth();
		out[10] = g_igrfTestDlg->dlg->minimumHeight();
		out[11] = (g_igrfTestDlg->dlg->windowFlags() & Qt::MSWindowsFixedSizeDialogHint) ? 1 : 0;
		out[12] = g_igrfTestDlg->dlg->layout() ? g_igrfTestDlg->dlg->layout()->sizeConstraint() : -1;
		out[13] = g_igrfTestDlg->mapArea ? g_igrfTestDlg->mapArea->maximumHeight() : -1;
	}
	return 1;
}
GMTVTK_API void gmtvtk_igrf_close_dialog_test() {
	if (g_igrfTestDlg && g_igrfTestDlg->dlg) g_igrfTestDlg->dlg->close();   // WA_DeleteOnClose self-frees the wrapper
	g_igrfTestDlg = nullptr;
}
// Grab an actual PNG of the currently-open test dialog — lets a real visual check happen instead
// of trusting width/height numbers alone. Returns 1 on success.
GMTVTK_API int gmtvtk_igrf_screenshot_test(const char *path) {
	if (!g_igrfTestDlg || !g_igrfTestDlg->dlg) return 0;
	QApplication::processEvents();
	QPixmap pm = g_igrfTestDlg->dlg->grab();
	return pm.save(QString::fromUtf8(path), "PNG") ? 1 : 0;
}

// test hook: grab the ENTIRE main window (titlebar-to-statusbar, incl. the Scene Objects dock) --
// unlike gmtvtk_save_png (VTK render surface only), this is the only way to visually diagnose a
// Scene Objects panel paint bug (stale/overlapping tree rows etc). No processEvents pump here on
// purpose -- the caller controls timing so a race can be captured, not papered over.

// test hooks: open/close/screenshot the REAL Geomagnetic Bar Code dialog (same drive-the-actual-
// widget-then-look pattern as the IGRF hooks above — never trust "didn't throw" for a paint bug).
GMTVTK_API void *gmtvtk_open_empty(const char *title);   // defined below; forward-declared for the test hook

// A test hook that BORROWS a window built by the other dll has to give the pointer back when the
// window goes. Two things outlive it otherwise, and both are dangling:
//
//   * the static `g_*TestDlg` pointer — the dialog is parented to `s->win`, so closing the window
//     destroys it, but nothing here hears about that;
//   * the borrowed `Scene *` in THIS dll's `g_scenes` — it is inserted so `sceneAlive()` lets the
//     dialog touch the scene, and it is only ever ERASED by the dll that owns the window, in its own
//     copy of `g_scenes`. This dll therefore reports a freed Scene as alive, for ever.
//
// The next call through any hook then walks a freed QWidget or writes into a freed Scene:
// EXCEPTION_ACCESS_VIOLATION inside QObject::blockSignals (`QSignalBlocker` in
// ComputeEulerDialog::setPickDown), reproduced 2026-08-03 by opening the dialog on a window, closing
// the window, then calling gmtvtk_ceuler_set_test. It aborts the whole suite, taking every test after
// it with it, which is how it stayed invisible.
//
// ONE function does the borrowing, for every hook, so no site can forget the giving-back half. A
// repeat open on the same dialog just connects again — the handler is idempotent.
// The borrowing for a hook that has no dialog slot to tie it to (a scene adopted as it is, or a dialog
// kept in a per-window registry rather than a g_*TestDlg pointer): the borrowed Scene is given back when
// its WINDOW is destroyed. Without this a closed window stays "alive" here for ever, and the next thing
// in this dll that walks g_scenes -- rebuildSceneObjects -> swipeRefreshAvailability ->
// linkPartnerWindows -- reads the freed Scene: std::bad_alloc / SIGSEGV on Linux and macOS (2026-10-07,
// the grdlandmask parking test right after the DGT one), silently "fine" on Windows.
static void testBorrowScene(Scene *s) {
	if (!s) return;
	g_scenes.insert(s);
	static std::unordered_set<Scene *> wired;      // one give-back per window, however often borrowed
	if (s->win && wired.insert(s).second)
		QObject::connect(s->win, &QObject::destroyed, [s]() { g_scenes.erase(s); wired.erase(s); });
}

template <class T>
static void testBorrowWindow(Scene *s, T **slot) {
	if (!s) return;
	g_scenes.insert(s);
	QDialog *d = (*slot) ? (*slot)->dlg : nullptr;
	if (!d) return;
	QObject::connect(d, &QObject::destroyed, [s, slot]() { *slot = nullptr; g_scenes.erase(s); });
}

// The parked row's "Delete", verbatim — the branch every parkedMenu() carries (70_window.cpp):
// unpark the row, then DESTROY the dialog. `reallyClose = true; dlg->close()` is NOT that operation:
// these dialogs deliberately leave WA_DeleteOnClose unset, because a close PARKS them, so all a
// close does is HIDE the widget. The wrapper, its per-window registry entry (g_oceanColorDlgs and
// the like) and everything it holds stay alive, and the next open hands the SAME dialog back with
// the same widget state — which is what made "a fresh dialog comes back on the .ui defaults" fail
// while the browser looked fine to a user. Every *_delete_dialog_test hook goes through here, so a
// test destroys a dialog the way the menu item destroys it (SACRED_LAW.md: one operation, one shape).
template <class T>
static void testDeleteParkedDialog(T **slot) {
	T *w = *slot;
	QDialog *d = (w && w->dlg) ? w->dlg : nullptr;
	if (d) {
		w->reallyClose = true;
		unparkTool(w->scn, d);
		d->deleteLater();
	}
	*slot = nullptr;
	// deleteLater alone only POSTS the destruction; the wrapper's destructor (which drops the
	// registry entry) has to have run before this returns, or the next open still finds the old one.
	// Addressed to THIS dialog: a null receiver would flush every pending deleteLater in the
	// application and destroy unrelated windows inside this call (see rebuildSceneObjects,
	// 50_scene.cpp, where exactly that produced an intermittent access violation).
	if (d) QApplication::sendPostedEvents(d, QEvent::DeferredDelete);
	QApplication::processEvents();
}

// test hooks: open/close the REAL Euler rotations dialog on a REAL window (`handle`, or a throwaway
// empty one when null). Same purpose as the IGRF/bar-code pair: a QUiLoader failure or a widget name
// that drifted out of the .ui shows up here instead of on the user's first click.
static EulerDialog *g_eulerTestDlg = nullptr;
static void *g_eulerTestWin = nullptr;
GMTVTK_API int gmtvtk_euler_open_dialog_test(void *handle) {
	ensureApp();
	// The caller's window was built by gmtvtk.dll, whose `g_scenes` registry is NOT this dll's, so
	// sceneAlive() would reject a perfectly live handle here — the pointer is taken as given (same
	// convention as gmtvtk_fault_open_dialog_test). Only a null handle gets a throwaway window.
	Scene *s = static_cast<Scene *>(handle);
	if (!s) {
		if (!g_eulerTestWin) g_eulerTestWin = gmtvtk_open_empty("euler test");
		s = static_cast<Scene *>(g_eulerTestWin);
	}
	// …and the dialog itself asks sceneAlive() before touching the scene (it must, in production), so
	// this dll's own registry has to know about the borrowed window too.
	g_scenes.insert(s);
	if (!s || !s->win) return 0;
	// Exactly what the menu entry does: a dialog already open (or PARKED) for this window comes back,
	// it is never doubled.
	auto it = g_eulerDlgs.find(s);
	if (it != g_eulerDlgs.end() && it->second && it->second->dlg) {
		g_eulerTestDlg = it->second;
		testBorrowWindow(s, &g_eulerTestDlg);
		g_eulerTestDlg->unpark();
		QApplication::processEvents();
		return 1;
	}
	g_eulerTestDlg = new EulerDialog(s->win, s);
	if (!g_eulerTestDlg->dlg) return 0;
	testBorrowWindow(s, &g_eulerTestDlg);
	g_eulerTestDlg->dlg->show();
	QApplication::processEvents();
	return 1;
}
// The X: PARKS the dialog (hidden, still alive, a row in Scene Objects) — so the pointer is kept, and
// gmtvtk_euler_targets_test still answers, which is how a test checks the state survived the close.
GMTVTK_API void gmtvtk_euler_close_dialog_test() {
	if (g_eulerTestDlg && g_eulerTestDlg->dlg) g_eulerTestDlg->dlg->close();
	QApplication::processEvents();
}
// Really destroy it (the parked row's "Delete"), for a test that wants a clean window afterwards.
GMTVTK_API void gmtvtk_euler_delete_dialog_test() { testDeleteParkedDialog(&g_eulerTestDlg); }
// ---- Ocean Color Data Browser (OceanColorDialog) ----------------------------------------------
// Same three-part shape as the Euler rotations hooks above: open the REAL dialog on a REAL window,
// close it (which PARKS it), destroy it. A QUiLoader failure or a widget name that drifted out of
// oceancolor_browser.ui shows up here instead of on the user's first click.
static OceanColorDialog *g_ocTestDlg = nullptr;
static void *g_ocTestWin = nullptr;
GMTVTK_API int gmtvtk_oc_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s) {
		if (!g_ocTestWin) g_ocTestWin = gmtvtk_open_empty("ocean color test");
		s = static_cast<Scene *>(g_ocTestWin);
	}
	g_scenes.insert(s);				// the dialog asks sceneAlive() before touching the scene
	if (!s || !s->win) return 0;
	// Exactly what the menu entry does: a dialog already open (or PARKED) for this window comes back,
	// it is never doubled.
	auto it = g_oceanColorDlgs.find(s);
	if (it != g_oceanColorDlgs.end() && it->second && it->second->dlg) {
		g_ocTestDlg = it->second;
		testBorrowWindow(s, &g_ocTestDlg);
		g_ocTestDlg->unpark();
		QApplication::processEvents();
		return 1;
	}
	g_ocTestDlg = new OceanColorDialog(s->win, s);
	if (!g_ocTestDlg->dlg) return 0;
	testBorrowWindow(s, &g_ocTestDlg);
	QApplication::processEvents();
	return 1;
}
// The X: PARKS the dialog (hidden, still alive, a row in Scene Objects) — so the pointer is kept and
// gmtvtk_oc_state_test still answers, which is how a test checks the tiles survived the close.
GMTVTK_API void gmtvtk_oc_close_dialog_test() {
	if (g_ocTestDlg && g_ocTestDlg->dlg) g_ocTestDlg->dlg->close();
	QApplication::processEvents();
}
// Really destroy it (the parked row's "Delete"), for a test that wants a clean window afterwards.
GMTVTK_API void gmtvtk_oc_delete_dialog_test() { testDeleteParkedDialog(&g_ocTestDlg); }
// 1 when the dialog is currently PARKED (hidden but alive, with its Scene Objects row), 0 when it is
// on screen, -1 when there is none.
GMTVTK_API int gmtvtk_oc_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!g_ocTestDlg || !g_ocTestDlg->dlg) return -1;
	const bool hidden = !g_ocTestDlg->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == g_ocTestDlg->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
// What the browser is currently showing, as four '\n'-separated fields:
//   <selected tile index>, <combo indices "inst/prod/period">, <tile 0 "ymd\turl">, <tile 1 "ymd\turl">
// Returns how many tiles carry an image (0..2) — enough to check that a park/unpark kept them,
// without a screenshot.
GMTVTK_API int gmtvtk_oc_state_test(char *buf, int cap) {
	if (!g_ocTestDlg || !g_ocTestDlg->dlg) return -1;
	OceanColorDialog *o = g_ocTestDlg;
	QStringList f;
	f << QString::number(o->sel)
	  << QString("%1/%2/%3").arg(o->cbInst ? o->cbInst->currentIndex() + 1 : 0)
	                        .arg(o->cbProd ? o->cbProd->currentIndex() + 1 : 0)
	                        .arg(o->cbPeriod ? o->cbPeriod->currentIndex() + 1 : 0);
	int filled = 0;
	for (int i = 0; i < 2; ++i) {
		f << (o->startYmd[i] + "\t" + o->url[i]);
		if (!o->url[i].isEmpty()) ++filled;
	}
	const QByteArray cur = f.join('\n').toUtf8();
	if (buf && cap > 0) {
		const int c = (cur.size() < cap - 1) ? cur.size() : cap - 1;
		memcpy(buf, cur.constData(), c);
		buf[c] = '\0';
	}
	return filled;
}
// Drive the browser the way the user does: set the three combos (1-based, 0 = leave alone). Each
// change fires the SAME handler a click fires, so this exercises the real request path.
GMTVTK_API int gmtvtk_oc_select_test(int inst, int prod, int period) {
	if (!g_ocTestDlg || !g_ocTestDlg->dlg) return 0;
	OceanColorDialog *o = g_ocTestDlg;
	if (inst   > 0 && o->cbInst)   o->cbInst->setCurrentIndex(inst - 1);
	if (prod   > 0 && o->cbProd)   o->cbProd->setCurrentIndex(prod - 1);
	if (period > 0 && o->cbPeriod) o->cbPeriod->setCurrentIndex(period - 1);
	QApplication::processEvents();
	return 1;
}

// ---- Compute Euler pole (ComputeEulerDialog) --------------------------------------------------
// Same three-part shape as the Euler rotations hooks above: open the REAL dialog on a REAL window,
// drive its widgets by name, read the boxes back. A .ui rename or a QUiLoader failure surfaces here.
static ComputeEulerDialog *g_ceulerTestDlg = nullptr;
static void *g_ceulerTestWin = nullptr;

GMTVTK_API int gmtvtk_ceuler_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s) {
		if (!g_ceulerTestWin) g_ceulerTestWin = gmtvtk_open_empty("compute euler test");
		s = static_cast<Scene *>(g_ceulerTestWin);
	}
	g_scenes.insert(s);
	if (!s || !s->win) return 0;
	auto it = g_ceulerDlgs.find(s);
	if (it != g_ceulerDlgs.end() && it->second && it->second->dlg) {
		g_ceulerTestDlg = it->second;
		testBorrowWindow(s, &g_ceulerTestDlg);
		g_ceulerTestDlg->unpark();
		QApplication::processEvents();
		return 1;
	}
	g_ceulerTestDlg = new ComputeEulerDialog(s->win, s);
	if (!g_ceulerTestDlg->dlg) return 0;
	testBorrowWindow(s, &g_ceulerTestDlg);
	g_ceulerTestDlg->dlg->show();
	QApplication::processEvents();
	return 1;
}

// Set one control by name ("line1", "line2", "polelon", "polelat", "poleang", "lonrange",
// "latrange", "angrange", "nlon", "nlat", "nang", "hellinger", "plotres", "residfile").
GMTVTK_API int gmtvtk_ceuler_set_test(const char *what, const char *value) {
	if (!g_ceulerTestDlg || !g_ceulerTestDlg->dlg || !what) return 0;
	ComputeEulerDialog *D = g_ceulerTestDlg;
	const QString k = QString::fromUtf8(what);
	const QString v = QString::fromUtf8(value ? value : "");
	auto put = [&v](QLineEdit *e) { if (!e) return 0; e->setText(v); return 1; };
	int r = 0;
	if      (k == "line1")    { if (D->line1) { D->line1->setCurrentText(v); r = 1; } }
	else if (k == "line2")    { if (D->line2) { D->line2->setCurrentText(v); r = 1; } }
	else if (k == "polelon")  r = put(D->pLon);
	else if (k == "polelat")  r = put(D->pLat);
	else if (k == "poleang")  r = put(D->pAng);
	else if (k == "lonrange") r = put(D->lonRange);
	else if (k == "latrange") r = put(D->latRange);
	else if (k == "angrange") r = put(D->angRange);
	// The N-points boxes go through the same "N*Delta" rule typing them does (editingFinished).
	else if (k == "nlon")     { r = put(D->nLon); D->syncNInt(D->nLon, D->lonRange); }
	else if (k == "nlat")     { r = put(D->nLat); D->syncNInt(D->nLat, D->latRange); }
	else if (k == "nang")     { r = put(D->nAng); D->syncNInt(D->nAng, D->angRange); }
	else if (k == "residfile") r = put(D->errFile);
	else if (k == "hellinger") { if (D->hellChk) { D->hellChk->setChecked(v == "1"); r = 1; } }
	else if (k == "plotres")   { if (D->plotResChk) { D->plotResChk->setChecked(v == "1"); r = 1; } }
	// Press / release "Pick lines from Figure" — the pick answers then arrive through the shared
	// gmtvtk_euler_pick_deliver_test door (one pick mechanism, one test door).
	else if (k == "pick")      { if (D->pickBtn) { D->setPickDown(v == "1"); r = 1; } }
	QApplication::processEvents();
	return r;
}

// Press Compute. The brute-force search runs on a Julia task, so this returns as soon as it started;
// the caller then polls gmtvtk_ceuler_read_test("running") / the result boxes.
GMTVTK_API int gmtvtk_ceuler_compute_test() {
	if (!g_ceulerTestDlg || !g_ceulerTestDlg->dlg) return 0;
	g_ceulerTestDlg->run();
	QApplication::processEvents();
	return 1;
}

GMTVTK_API int gmtvtk_ceuler_stop_test() {
	if (!g_ceulerTestDlg || !g_ceulerTestDlg->dlg) return 0;
	g_ceulerTestDlg->stop();
	QApplication::processEvents();
	return 1;
}

// Read one box by name ("polelon", "polelat", "poleang", "stresidue", "bfresidue", "lines",
// "nlat", "nintlabel", "running"). Returns the number of bytes the answer needs.
GMTVTK_API int gmtvtk_ceuler_read_test(const char *what, char *buf, int cap) {
	if (!g_ceulerTestDlg || !g_ceulerTestDlg->dlg || !what) return -1;
	ComputeEulerDialog *D = g_ceulerTestDlg;
	const QString k = QString::fromUtf8(what);
	QString v;
	if      (k == "polelon")   v = D->fLon ? D->fLon->text() : QString();
	else if (k == "polelat")   v = D->fLat ? D->fLat->text() : QString();
	else if (k == "poleang")   v = D->fAng ? D->fAng->text() : QString();
	else if (k == "stresidue") v = D->stRes ? D->stRes->text() : QString();
	else if (k == "bfresidue") v = D->bfRes ? D->bfRes->text() : QString();
	else if (k == "nlat")      v = D->nLat ? D->nLat->text() : QString();
	else if (k == "nlon")      v = D->nLon ? D->nLon->text() : QString();
	else if (k == "lonrange")  v = D->lonRange ? D->lonRange->text() : QString();
	else if (k == "nintlabel") v = D->nIntLbl ? D->nIntLbl->text() : QString();
	else if (k == "running")   v = (D->stopBtn && D->stopBtn->isEnabled()) ? "1" : "0";
	else if (k == "visible")   v = D->dlg->isVisible() ? "1" : "0";     // the FIRST open must be visible
	else if (k == "line1")     v = D->line1 ? D->line1->currentText() : QString();
	else if (k == "line2")     v = D->line2 ? D->line2->currentText() : QString();
	else if (k == "pickdown")  v = (D->pickBtn && D->pickBtn->isChecked()) ? "1" : "0";
	else if (k == "lines") {                       // what the two combos offer, '\n' joined
		QStringList all;
		if (D->line1) for (int i = 0; i < D->line1->count(); ++i) all << D->line1->itemText(i);
		v = all.join('\n');
	}
	const QByteArray cur = v.toUtf8();
	if (buf && cap > 0) {
		const int c = (cur.size() < cap - 1) ? cur.size() : cap - 1;
		memcpy(buf, cur.constData(), c);
		buf[c] = '\0';
	}
	return cur.size();
}

// Find an action anywhere in a menu tree whose text CONTAINS `needle` ('&' accelerators ignored).
// `exact` first over the WHOLE tree, then a contains pass: "Plates" must not land on "GPlates".
static QAction *menuFindDeep(QWidget *root, const QString &needle, bool exact) {
	if (!root) return nullptr;
	for (QAction *a : root->actions()) {
		QString t = a->text();
		t.remove('&');
		t.remove(QChar(0x2026));                       // trailing "…" is decoration, not identity
		t = t.trimmed();
		if (exact ? (t.compare(needle, Qt::CaseInsensitive) == 0) : t.contains(needle, Qt::CaseInsensitive))
			return a;
		if (QMenu *m = a->menu())
			if (QAction *r = menuFindDeep(m, needle, exact)) return r;
	}
	return nullptr;
}

// Pick a REAL menu entry exactly as the user does, '/'-separated for the dynamic discipline menus
// ("Plates/Compute Euler pole" first rebuilds the Geophysics menu into the Plates block, then fires
// the entry). Returns how many steps actually fired — the only way a test can exercise the menu
// path itself, which is NOT the same code the *_open_dialog_test hooks run.
GMTVTK_API int gmtvtk_menu_trigger_test(void *handle, const char *path) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win || !path) return 0;
	int n = 0;
	for (const QString &step : QString::fromUtf8(path).split('/', Qt::SkipEmptyParts)) {
		QAction *a = menuFindDeep(s->win->menuBar(), step.trimmed(), true);
		if (!a) a = menuFindDeep(s->win->menuBar(), step.trimmed(), false);
		// ...and the TOOLBAR, because a command lives in exactly one place and that place is not
		// always a menu: Color Palettes and Illumination (Hillshade) are toolbar buttons. A hook that
		// only knows about the menu bar cannot reach half the window's commands.
		if (!a) {
			const QString want = step.trimmed().remove('&');
			for (QToolBar *bar : s->win->findChildren<QToolBar *>()) {
				for (QAction *act : bar->actions()) {
					const QString have = act->text().remove('&');
					if (have.compare(want, Qt::CaseInsensitive) == 0 ||
					    have.contains(want, Qt::CaseInsensitive)) { a = act; break; }
				}
				if (a) break;
			}
		}
		// ...and the draw-tool FLYOUTS (shapes, symbols): their tools live in a toolbar button's own
		// menu, which neither search above reaches. s->shapeActs holds every one of them.
		if (!a) {
			const QString want = step.trimmed().remove('&');
			for (QAction *act : s->shapeActs)
				if (act && act->text().remove('&').compare(want, Qt::CaseInsensitive) == 0) { a = act; break; }
		}
		if (!a) return n;
		a->trigger();
		QApplication::processEvents();
		++n;
	}
	return n;
}

// The same pick, aimed at the menu bar of a TOOL window instead of the viewer's — Color Palettes
// owns one, with the Make CPT entry on it, and gmtvtk_menu_trigger_test can only ever see the main
// window's. `title` matches the window title loosely; steps are '|'-separated because a menu label
// may itself contain '/' ("Make CPT (makecpt / grd2cpt)"). Returns how many steps fired.
GMTVTK_API int gmtvtk_window_menu_trigger_test(const char *title, const char *path) {
	if (!title || !path) return 0;
	QMainWindow *target = nullptr;
	const QString want = QString::fromUtf8(title);
	for (QWidget *w : QApplication::topLevelWidgets()) {
		auto *mw = qobject_cast<QMainWindow *>(w);
		if (mw && mw->windowTitle().contains(want, Qt::CaseInsensitive)) { target = mw; break; }
	}
	if (!target) return 0;
	int n = 0;
	for (const QString &step : QString::fromUtf8(path).split('|', Qt::SkipEmptyParts)) {
		QAction *a = menuFindDeep(target->menuBar(), step.trimmed(), true);
		if (!a) a = menuFindDeep(target->menuBar(), step.trimmed(), false);
		if (!a) return n;
		a->trigger();
		QApplication::processEvents();
		++n;
	}
	return n;
}

// Is a top-level window with this title on screen? The companion assertion of the two triggers
// above: "the entry fired" is not "the dialog opened".
// --- Earth regions test hooks ------------------------------------------------------------------
// The listing is not a menu action and not a scene object, so none of the hooks above can reach it:
// it is a dialog button that hands text back to that dialog, which then opens a popup you pick from.
// These three drive exactly that chain — list, double-click a row, read the code box — because the
// pick is the whole point of the listing and a test that only proved the window opened would miss it.

// Find a top-level QDialog by title: an EXACT match over all of them first, then a contains pass.
// The order matters here — the listing popup is titled "Earth regions — the IHO collection", so a
// contains-only search for "Earth regions" finds IT rather than the dialog that owns it.
static QDialog *findDialogByTitle(const char *needle) {
	if (!needle) return nullptr;
	const QString want = QString::fromUtf8(needle);
	for (int pass = 0; pass < 2; ++pass)
		for (QWidget *w : QApplication::topLevelWidgets()) {
			auto *d = qobject_cast<QDialog *>(w);
			if (!d || !d->isWindow()) continue;
			const QString t = d->windowTitle();
			if (pass == 0 ? (t.compare(want, Qt::CaseInsensitive) == 0)
			              : t.contains(want, Qt::CaseInsensitive)) return d;
		}
	return nullptr;
}

// Pick `collection` in the Earth regions dialog and press "List its regions". Returns 1 if it fired.
GMTVTK_API int gmtvtk_earthregions_list_test(const char *dlgTitle, const char *collection) {
	QDialog *d = findDialogByTitle(dlgTitle);
	if (!d) return 0;
	if (auto *cb = d->findChild<QComboBox *>("cb_collection")) {
		const int i = cb->findText(QString::fromUtf8(collection ? collection : ""), Qt::MatchFixedString);
		if (i < 0) return 0;
		cb->setCurrentIndex(i);
	}
	auto *b = d->findChild<QPushButton *>("push_list");
	if (!b) return 0;
	b->click();
	QApplication::processEvents();
	return 1;
}

// Double-click line `line` (0-based, 0 = the column header) of the listing popup whose title
// contains `popupTitle` — a REAL mouse event on the text viewport, so it goes through the same
// event filter a user's click does. Returns 1 if the event was delivered.
GMTVTK_API int gmtvtk_earthregions_pick_test(const char *popupTitle, int line) {
	QDialog *d = findDialogByTitle(popupTitle);
	if (!d) return 0;
	auto *te = d->findChild<QPlainTextEdit *>();
	if (!te) return 0;
	QTextBlock blk = te->document()->findBlockByNumber(line);
	if (!blk.isValid()) return 0;
	QTextCursor c(blk);
	const QPointF p = te->cursorRect(c).center();
	QMouseEvent ev(QEvent::MouseButtonDblClick, p, te->viewport()->mapToGlobal(p.toPoint()),
	               Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(te->viewport(), &ev);
	QApplication::processEvents();
	return 1;
}

// What the Earth regions dialog's code box holds ("" when there is no such dialog).
GMTVTK_API const char *gmtvtk_earthregions_code_test(const char *dlgTitle) {
	static QByteArray out;
	out.clear();
	if (QDialog *d = findDialogByTitle(dlgTitle))
		if (auto *e = d->findChild<QLineEdit *>("edit_code"))
			out = e->text().trimmed().toUtf8();
	out.append('\0');
	return out.constData();
}

// The four Region boxes, as "W/E/S/N" ("" when any is empty or there is no such dialog) — the
// readout a picked or typed code is supposed to leave behind.
GMTVTK_API const char *gmtvtk_earthregions_region_test(const char *dlgTitle) {
	static QByteArray out;
	out.clear();
	if (QDialog *d = findDialogByTitle(dlgTitle)) {
		QStringList p;
		for (const char *nm : { "edit_xmin", "edit_xmax", "edit_ymin", "edit_ymax" }) {
			auto *e = d->findChild<QLineEdit *>(nm);
			p << (e ? e->text().trimmed() : QString());
		}
		if (!p.contains(QString())) out = p.join('/').toUtf8();
	}
	out.append('\0');
	return out.constData();
}

// Type `code` into the code box exactly as a user does and finish the edit, so the limits lookup
// runs. Returns 1 if the box was there.
GMTVTK_API int gmtvtk_earthregions_type_test(const char *dlgTitle, const char *code) {
	QDialog *d = findDialogByTitle(dlgTitle);
	if (!d) return 0;
	auto *e = d->findChild<QLineEdit *>("edit_code");
	if (!e) return 0;
	e->setText(QString::fromUtf8(code ? code : ""));
	emit e->editingFinished();
	QApplication::processEvents();
	return 1;
}

// How many top-level windows with this title are VISIBLE on screen (a hidden one does not count:
// gmtvtk_window_exists_test below counts every window that exists, shown or not).
GMTVTK_API int gmtvtk_window_visible_test(const char *title) {
	if (!title) return 0;
	const QString want = QString::fromUtf8(title);
	int n = 0;
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w->isWindow() && w->isVisible() && w->windowTitle().contains(want, Qt::CaseInsensitive)) ++n;
	return n;
}

// Close the first visible top-level window with this title, exactly as its X does (a close event, so
// a tool that parks on X parks). Returns 1 if one was found.
GMTVTK_API int gmtvtk_window_close_test(const char *title) {
	if (!title) return 0;
	const QString want = QString::fromUtf8(title);
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w->isWindow() && w->isVisible() && w->windowTitle().contains(want, Qt::CaseInsensitive)) {
			w->close();
			QApplication::processEvents();
			return 1;
		}
	return 0;
}

GMTVTK_API int gmtvtk_window_exists_test(const char *title) {
	if (!title) return 0;
	const QString want = QString::fromUtf8(title);
	int n = 0;
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w->isWindow() && w->windowTitle().contains(want, Qt::CaseInsensitive)) ++n;
	return n;
}

// The whole menu tree as text, one action per line, indented by depth ("" = no window). Diagnostic
// companion of gmtvtk_menu_trigger_test: it says what the menus ACTUALLY hold at that moment, which
// the dynamic discipline menus (they clear and repopulate themselves) make impossible to assume.
static void menuDumpDeep(QWidget *root, int depth, QString &out) {
	if (!root || depth > 6) return;
	for (QAction *a : root->actions()) {
		QString t = a->text();
		t.remove('&');
		out += QString(depth * 2, ' ') + (t.isEmpty() ? QString("---") : t) + '\n';
		if (QMenu *m = a->menu()) menuDumpDeep(m, depth + 1, out);
	}
}

GMTVTK_API int gmtvtk_menu_dump_test(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene *>(handle);
	QString out;
	if (s && s->win) menuDumpDeep(s->win->menuBar(), 0, out);
	const QByteArray cur = out.toUtf8();
	if (buf && cap > 0) {
		const int c = (cur.size() < cap - 1) ? cur.size() : cap - 1;
		memcpy(buf, cur.constData(), c);
		buf[c] = '\0';
	}
	return cur.size();
}

// Adopt whatever Compute Euler pole dialog this window already has (one opened through the MENU) as
// the dialog gmtvtk_ceuler_read_test/_set_test talk to. 0 when there is none.
GMTVTK_API int gmtvtk_ceuler_adopt_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	auto it = g_ceulerDlgs.find(s);
	if (it == g_ceulerDlgs.end() || !it->second || !it->second->dlg) return 0;
	g_ceulerTestDlg = it->second;
	return 1;
}

GMTVTK_API void gmtvtk_ceuler_delete_dialog_test() { testDeleteParkedDialog(&g_ceulerTestDlg); }

// 1 when the dialog is currently PARKED (hidden but alive, with its Scene Objects row), 0 when it is
// on screen, -1 when there is none.
GMTVTK_API int gmtvtk_euler_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!g_eulerTestDlg || !g_eulerTestDlg->dlg) return -1;
	const bool hidden = !g_eulerTestDlg->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == g_eulerTestDlg->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
// How many line elements the dialog's target list offers, and which of them are selected (joined by
// '\n' into `buf`) — enough to check the list really sees the window's lines, and that a pick landed,
// without a screenshot.
GMTVTK_API int gmtvtk_euler_targets_test(char *buf, int cap) {
	if (!g_eulerTestDlg || !g_eulerTestDlg->targetList) return -1;
	QStringList sel;
	for (QListWidgetItem *it : g_eulerTestDlg->targetList->selectedItems()) sel << it->text();
	const QByteArray cur = sel.join('\n').toUtf8();
	if (buf && cap > 0) {
		const int c = (cur.size() < cap - 1) ? cur.size() : cap - 1;
		memcpy(buf, cur.constData(), c);
		buf[c] = '\0';
	}
	return g_eulerTestDlg->targetList->count();
}

// (No "read the Euler answer" hook lives here on purpose: Julia writes that answer into gmtvtk.dll's
// own g_eulerResult, and THIS dll has a separate copy of it — a hook here would always read empty.
// The tests check the answer through Julia's own record of it, InteractiveGMT._euler_last_result.)

// Drive the dialog's own pick machinery from a test: arm mode (1 = click, 2 = rectangle) and feed it
// clicks at TRUE world coordinates, exactly as the interactor would. Returns 1 when the pick was
// armed / the click was delivered.
GMTVTK_API int gmtvtk_euler_arm_pick_test(int mode) {
	if (!g_eulerTestDlg || !g_eulerTestDlg->dlg) return 0;
	QPushButton *b = (mode == 2) ? g_eulerTestDlg->rectBtn : g_eulerTestDlg->pickBtn;
	if (!b) return 0;
	b->setChecked(mode != 0);
	QApplication::processEvents();
	return 1;
}
// Deliver ONE pick answer the way the scene would (names '\n'-separated) — covers the dialog half of
// the pick without needing a synthetic mouse event on the render window.
GMTVTK_API int gmtvtk_euler_pick_deliver_test(void *handle, const char *names) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->vectorPickCB) return 0;
	auto cb = s->vectorPickCB;              // copy: a tool may end its own pick from inside the answer
	cb(names ? names : "");
	QApplication::processEvents();
	return 1;
}

// test hooks: the REAL Plate calculator dialog on a REAL window. Unlike the Euler pair above these
// DO exercise the Julia round trip — the dialog fills its combos and its pole boxes from it — which
// works because the test setup registers the euler callback into THIS dll too and mirrors Julia's
// answer back through this dll's own gmtvtk_euler_result (see libgmtvtk_test.jl).
static PlateCalcDialog *g_plateTestDlg = nullptr;
static void *g_plateTestWin = nullptr;
GMTVTK_API int gmtvtk_platecalc_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);         // taken as given, like the Euler hook above
	if (!s) {
		if (!g_plateTestWin) g_plateTestWin = gmtvtk_open_empty("plate calc test");
		s = static_cast<Scene *>(g_plateTestWin);
	}
	g_scenes.insert(s);
	if (!s || !s->win) return 0;
	auto it = g_plateDlgs.find(s);
	if (it != g_plateDlgs.end() && it->second && it->second->dlg) {
		g_plateTestDlg = it->second;
		testBorrowWindow(s, &g_plateTestDlg);
		g_plateTestDlg->unpark();
		QApplication::processEvents();
		return 1;
	}
	g_plateTestDlg = new PlateCalcDialog(s->win, s);
	if (!g_plateTestDlg->dlg) return 0;
	testBorrowWindow(s, &g_plateTestDlg);
	g_plateTestDlg->dlg->show();
	QApplication::processEvents();
	return 1;
}
// --- Make movie dialog: the X parks it, it does not die -------------------------------------------
// Looked up in g_movieDlgs by scene rather than through a test-only global: that map is what the menu
// and gmtvtk_open_movie_dialog_h already key the one-dialog-per-window rule on, so the test observes
// the same state the app does.
static MovieDialog *movieTestDlg(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	auto it = g_movieDlgs.find(s);
	return (it == g_movieDlgs.end()) ? nullptr : it->second;
}
// Open it the way the menu does. A Scene* made by the PRODUCTION dll is unknown to this dll's own
// live-scene set (file-static, one copy per DLL), so it is taken as given and inserted first —
// exactly what gmtvtk_platecalc_open_dialog_test does. 1 = up (a second call unparks the same one).
GMTVTK_API int gmtvtk_movie_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	testBorrowScene(s);
	return gmtvtk_open_movie_dialog_h(s);
}
// The X, driven the way a user drives it.
GMTVTK_API void gmtvtk_movie_close_dialog_test(void *handle) {
	MovieDialog *m = movieTestDlg(handle);
	if (m && m->dlg) m->dlg->close();
	QApplication::processEvents();
}
// 1 = parked (hidden + a Scene Objects row), 0 = on screen, -1 = no dialog.
GMTVTK_API int gmtvtk_movie_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	MovieDialog *m = movieTestDlg(handle);
	if (!m || !m->dlg) return -1;
	const bool hidden = !m->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == m->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
// The parked row's own "Delete" — the ONLY thing that ends the dialog. 1 = it is gone. Uses the same
// testDeleteParkedDialog every other parked dialog's Delete test uses: deleteLater alone only POSTS
// the destruction, and the wrapper's destructor (which drops the g_movieDlgs entry) has to have run
// before this returns.
GMTVTK_API int gmtvtk_movie_delete_dialog_test(void *handle) {
	MovieDialog *m = movieTestDlg(handle);
	if (!m) return 0;
	testDeleteParkedDialog(&m);
	return movieTestDlg(handle) == nullptr ? 1 : 0;
}

// PT Tools > DGT LIDAR: the dialog's park contract, and its map picker's "Use this region". Opened
// WITHOUT begin() — that checks the portal account over the network; parking is not about that.
static DgtLidarDialog *dgtTestDlg(void *handle) {
	auto it = g_dgtDlgs.find({ static_cast<Scene *>(handle), false });
	return (it == g_dgtDlgs.end()) ? nullptr : it->second;
}
GMTVTK_API int gmtvtk_dgt_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	testBorrowScene(s);
	DgtLidarDialog *w = dgtTestDlg(handle);
	if (w) w->unpark();
	else {
		w = new DgtLidarDialog(s->win, s, false);
		if (!w->dlg) { delete w; return 0; }
		w->dlg->show();
	}
	QApplication::processEvents();
	return 1;
}
// 0 = the X, 1 = minimise, 2 = Esc.
GMTVTK_API void gmtvtk_dgt_leave_dialog_test(void *handle, int how) {
	DgtLidarDialog *w = dgtTestDlg(handle);
	if (!w || !w->dlg) return;
	if (how == 1)      w->dlg->setWindowState(w->dlg->windowState() | Qt::WindowMinimized);
	else if (how == 2) w->dlg->reject();
	else               w->dlg->close();
	QApplication::processEvents();
}
// 1 = parked (hidden + a Scene Objects row), 0 = on screen, -1 = no dialog.
GMTVTK_API int gmtvtk_dgt_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	DgtLidarDialog *w = dgtTestDlg(handle);
	if (!w || !w->dlg) return -1;
	const bool hidden = !w->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == w->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
// Open the map, give it a region, press "Use this region". 1 = the map is PARKED (alive, hidden, a
// row), the region reached the dialog's boxes and the dialog is back on screen; 0 otherwise.
GMTVTK_API int gmtvtk_dgt_use_region_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	DgtLidarDialog *w = dgtTestDlg(handle);
	if (!w || !w->dlg || !s) return 0;
	w->openPicker(s->win);
	QApplication::processEvents();
	QPointer<MapRegionPicker> p = w->picker;
	if (p.isNull() || !p->map || !p->btnUse) return 0;
	p->map->hasRegion = true;
	p->map->rW = -9.2;  p->map->rE = -9.1;  p->map->rS = 38.7;  p->map->rN = 38.8;
	p->btnUse->click();
	QApplication::processEvents();
	if (p.isNull() || p->isVisible()) return 0;
	bool row = false;
	for (auto &pt : s->parkedTools) if (pt.win == p.data()) row = true;
	const bool boxes = w->xmin && w->xmin->text().toDouble() == -9.2;
	return (row && boxes && w->dlg->isVisible()) ? 1 : 0;
}
// The dialog's parked-row "Delete": 1 = the dialog AND its map are gone.
GMTVTK_API int gmtvtk_dgt_delete_dialog_test(void *handle) {
	DgtLidarDialog *w = dgtTestDlg(handle);
	if (!w) return 0;
	QPointer<MapRegionPicker> p = w->picker;
	testDeleteParkedDialog(&w);
	if (!p.isNull()) QApplication::sendPostedEvents(p.data(), QEvent::DeferredDelete);
	QApplication::processEvents();
	return (dgtTestDlg(handle) == nullptr && p.isNull()) ? 1 : 0;
}

// grdlandmask (GMT menu): the same park contract, driven the way a user drives it. `how` for the
// way out: 0 = the X, 1 = minimise, 2 = Esc.
static GrdLandmaskDialog *landmaskTestDlg(void *handle) {
	auto it = g_landmaskDlgs.find(static_cast<Scene *>(handle));
	return (it == g_landmaskDlgs.end()) ? nullptr : it->second;
}
GMTVTK_API int gmtvtk_landmask_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	testBorrowScene(s);
	const int ok = openGrdLandmaskDialog(s->win, s);
	QApplication::processEvents();
	return ok;
}
GMTVTK_API void gmtvtk_landmask_leave_dialog_test(void *handle, int how) {
	GrdLandmaskDialog *g = landmaskTestDlg(handle);
	if (!g || !g->dlg) return;
	if (how == 1)      g->dlg->setWindowState(g->dlg->windowState() | Qt::WindowMinimized);
	else if (how == 2) g->dlg->reject();
	else               g->dlg->close();
	QApplication::processEvents();
}
// 1 = parked (hidden + a Scene Objects row), 0 = on screen, -1 = no dialog.
GMTVTK_API int gmtvtk_landmask_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	GrdLandmaskDialog *g = landmaskTestDlg(handle);
	if (!g || !g->dlg) return -1;
	const bool hidden = !g->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == g->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
// The parked row's own "Delete". 1 = it is gone.
GMTVTK_API int gmtvtk_landmask_delete_dialog_test(void *handle) {
	GrdLandmaskDialog *g = landmaskTestDlg(handle);
	if (!g) return 0;
	testDeleteParkedDialog(&g);
	return landmaskTestDlg(handle) == nullptr ? 1 : 0;
}

// "Save line/polygon…" on every overlay named (or grouped as) `name`: how many of them would be
// offered the 3-D (x y z) choice. -1 = no such overlay. Pure x,y data must give 0.
GMTVTK_API int gmtvtk_line_save_offers3d_test(void *scene, const char *name) {
	Scene *s = (Scene*)scene;
	if (!s || !name) return -1;
	testBorrowScene(s);                  // a window of gmtvtk.dll: known to this DLL's registry too
	int found = 0, n3 = 0;
	for (auto &o : s->overlays) {
		if (!o.actor || (o.name != name && o.groupName != name)) continue;
		++found;
		LineRef lr{ LK_Overlay, o.actor.Get() };
		std::vector<std::vector<std::array<double,3>>> pl;
		lineGatherPolylines(s, lr, pl);
		if (lineSaveOffers3D(s, lr, pl)) ++n3;
	}
	return found ? n3 : -1;
}

// How many per-segment colours (Overlay::segRGB) the overlay named `name` carries: 0 = drawn in its
// line colour, -1 = no such overlay. With `out3` non-null, segment `seg`'s colour is copied there.
GMTVTK_API int gmtvtk_overlay_seg_colors_test(void *scene, const char *name, int seg, unsigned char *out3) {
	Scene *s = (Scene*)scene;
	if (!s || !name) return -1;
	testBorrowScene(s);
	for (auto &o : s->overlays) {
		if (o.name != name || !o.actor) continue;
		const int n = (int)o.segRGB.size() / 3;
		if (out3 && seg >= 0 && seg < n) for (int b = 0; b < 3; ++b) out3[b] = o.segRGB[(size_t)3 * seg + b];
		return n;
	}
	return -1;
}

// Drainage analysis (Grid Tools): the same park contract. `how`: 0 = the X, 1 = minimise, 2 = Esc.
static HydroDialog *hydroTestDlg(void *handle) {
	auto it = g_hydroDlgs.find(static_cast<Scene *>(handle));
	return (it == g_hydroDlgs.end()) ? nullptr : it->second;
}
// Opens it the way its menu entry does (hydroOpen): a parked one comes back. 1 = on screen.
GMTVTK_API int gmtvtk_hydro_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	testBorrowScene(s);
	const int ok = hydroOpen(s->win, s) ? 1 : 0;
	QApplication::processEvents();
	return ok;
}
GMTVTK_API void gmtvtk_hydro_leave_dialog_test(void *handle, int how) {
	HydroDialog *h = hydroTestDlg(handle);
	if (!h || !h->dlg) return;
	if (how == 1)      h->dlg->setWindowState(h->dlg->windowState() | Qt::WindowMinimized);
	else if (how == 2) h->dlg->reject();
	else               h->dlg->close();
	QApplication::processEvents();
}
// 1 = parked (hidden + a Scene Objects row), 0 = on screen, -1 = no dialog.
GMTVTK_API int gmtvtk_hydro_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	HydroDialog *h = hydroTestDlg(handle);
	if (!h || !h->dlg) return -1;
	const bool hidden = !h->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == h->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
// The parked row's own "Delete". 1 = it is gone.
GMTVTK_API int gmtvtk_hydro_delete_dialog_test(void *handle) {
	HydroDialog *h = hydroTestDlg(handle);
	if (!h) return 0;
	testDeleteParkedDialog(&h);
	return hydroTestDlg(handle) == nullptr ? 1 : 0;
}

// Tsunami travel times (Geophysics > Tsunamis): the same park contract. `how`: 0 = the X, 1 =
// minimise, 2 = Esc, 3 = the dialog's own Close button.
static TttDialog *tttTestDlg(void *handle) {
	auto it = g_tttDlgs.find(static_cast<Scene *>(handle));
	return (it == g_tttDlgs.end()) ? nullptr : it->second;
}
GMTVTK_API int gmtvtk_ttt_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	testBorrowScene(s);
	const int ok = openTttDialog(s->win, s);
	QApplication::processEvents();
	return ok;
}
GMTVTK_API void gmtvtk_ttt_leave_dialog_test(void *handle, int how) {
	TttDialog *t = tttTestDlg(handle);
	if (!t || !t->dlg) return;
	if (how == 1)      t->dlg->setWindowState(t->dlg->windowState() | Qt::WindowMinimized);
	else if (how == 2) t->dlg->reject();
	else               t->dlg->close();
	QApplication::processEvents();
}
// Place the source the way the user does: press the dialog's OWN button ("Plot point source" /
// "Draw Fault source"), then click the map at each (x,y) through the viewer's own press handler (the
// fault line ends with a double-click on its last vertex, as a drawn line does). Returns what Compute
// would send as `srcxy` — "x,y;x,y;…" — or "!" + the refusal Compute would pop up.
GMTVTK_API const char *gmtvtk_ttt_place_source_test(void *handle, int fault, const double *xy, int n) {
	static std::string out;
	out.clear();
	Scene *s = static_cast<Scene *>(handle);
	TttDialog *t = tttTestDlg(handle);
	if (!t || !t->dlg || !sceneAlive(s)) return "!no dialog";
	if (auto *b = t->dlg->findChild<QPushButton *>(fault ? "push_faultsrc" : "push_pointsrc")) b->click();
	QApplication::processEvents();
	for (int i = 0; i < n; ++i) {
		double d[2];
		polyToDisplay(s, { xy[2 * i], xy[2 * i + 1], 0.0 }, d);
		polygonHandlePress(s, 0, (int)std::lround(d[0]), (int)std::lround(d[1]), false);
		if (fault && i == n - 1) polygonHandleDblClick(s, (int)std::lround(d[0]), (int)std::lround(d[1]));
	}
	QApplication::processEvents();
	QString err;
	const QString src = t->sourceXY(err);
	out = src.isEmpty() ? ("!" + err.toStdString()) : src.toStdString();
	return out.c_str();
}
// The fill colour of the placed "TTT source" point (rgb into out3). 1 = found.
GMTVTK_API int gmtvtk_ttt_src_fill_test(void *handle, double *out3) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !out3) return 0;
	for (const SymbolLayer &sl : s->symbols) {
		if (sl.name != TttDialog::kSrcName || !sl.actor) continue;
		const double *c = sl.actor->GetProperty()->GetColor();
		out3[0] = c[0];  out3[1] = c[1];  out3[2] = c[2];
		return 1;
	}
	return 0;
}
// 1 = parked (hidden + a Scene Objects row), 0 = on screen, -1 = no dialog.
GMTVTK_API int gmtvtk_ttt_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	TttDialog *t = tttTestDlg(handle);
	if (!t || !t->dlg) return -1;
	const bool hidden = !t->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == t->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
// The parked row's own "Delete". 1 = it is gone.
GMTVTK_API int gmtvtk_ttt_delete_dialog_test(void *handle) {
	TttDialog *t = tttTestDlg(handle);
	if (!t) return 0;
	testDeleteParkedDialog(&t);
	return tttTestDlg(handle) == nullptr ? 1 : 0;
}

// grdblend (GMT menu): the same park contract (`how`: 0 = the X, 1 = minimise, 2 = Esc), plus the
// footprint map's edit of the list, driven through the dialog's own pick().
static GrdBlendDialog *blendTestDlg(void *handle) {
	auto it = g_blendDlgs.find(static_cast<Scene *>(handle));
	return (it == g_blendDlgs.end()) ? nullptr : it->second;
}
GMTVTK_API int gmtvtk_grdblend_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	testBorrowScene(s);
	const int ok = openGrdBlendDialog(s->win, s);
	QApplication::processEvents();
	return ok;
}
GMTVTK_API void gmtvtk_grdblend_leave_dialog_test(void *handle, int how) {
	GrdBlendDialog *g = blendTestDlg(handle);
	if (!g || !g->dlg) return;
	if (how == 1)      g->dlg->setWindowState(g->dlg->windowState() | Qt::WindowMinimized);
	else if (how == 2) g->dlg->reject();
	else               g->dlg->close();
	QApplication::processEvents();
}
// 1 = parked (hidden + a Scene Objects row), 0 = on screen, -1 = no dialog.
GMTVTK_API int gmtvtk_grdblend_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	GrdBlendDialog *g = blendTestDlg(handle);
	if (!g || !g->dlg) return -1;
	const bool hidden = !g->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == g->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
GMTVTK_API int gmtvtk_grdblend_delete_dialog_test(void *handle) {
	GrdBlendDialog *g = blendTestDlg(handle);
	if (!g) return 0;
	testDeleteParkedDialog(&g);
	return blendTestDlg(handle) == nullptr ? 1 : 0;
}
// ---- Synthetic terrain (SynthTerrainDialog): open it on a window, for a look at the form -------
GMTVTK_API int gmtvtk_synthterrain_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	testBorrowScene(s);
	const int ok = openSynthTerrainDialog(s->win, s);
	QApplication::processEvents();
	return ok;
}
// ---- Grid calculator (GridCalculatorDialog): the same open / leave / parked / delete shape ------
static GridCalculatorDialog *gridCalcTestDlg(void *handle) {
	auto it = g_gridCalcDlgs.find(static_cast<Scene *>(handle));
	return (it == g_gridCalcDlgs.end()) ? nullptr : it->second;
}
GMTVTK_API int gmtvtk_gridcalc_open_dialog_test(void *handle) {
	ensureApp();
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->win) return 0;
	testBorrowScene(s);
	const int ok = openGridCalcDialog(s->win, s);
	QApplication::processEvents();
	return ok;
}
// how: 0 = the X (close), 1 = minimise, 2 = Esc, 3 = a click on "push_close" (hidden and unwired now).
GMTVTK_API void gmtvtk_gridcalc_leave_dialog_test(void *handle, int how) {
	GridCalculatorDialog *g = gridCalcTestDlg(handle);
	if (!g || !g->dlg) return;
	if (how == 1) g->dlg->setWindowState(g->dlg->windowState() | Qt::WindowMinimized);
	else if (how == 2) {
		QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
		QApplication::sendEvent(g->dlg, &esc);
	}
	else if (how == 3) {
		if (auto *b = g->dlg->findChild<QPushButton *>("push_close")) b->click();
	}
	else g->dlg->close();
	QApplication::processEvents();
}
// 1 = parked (hidden + a Scene Objects row), 0 = on screen, -1 = no dialog.
GMTVTK_API int gmtvtk_gridcalc_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	GridCalculatorDialog *g = gridCalcTestDlg(handle);
	if (!g || !g->dlg) return -1;
	const bool hidden = !g->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == g->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
GMTVTK_API int gmtvtk_gridcalc_delete_dialog_test(void *handle) {
	GridCalculatorDialog *g = gridCalcTestDlg(handle);
	if (!g) return 0;
	testDeleteParkedDialog(&g);
	return gridCalcTestDlg(handle) == nullptr ? 1 : 0;
}
// Type `expr` into the open dialog and press Compute — the dialog's own runCompute, list refill
// included — then hand back the list's rows, one per line. Returns the row count, -1 = no dialog.
GMTVTK_API int gmtvtk_gridcalc_compute_test(void *handle, const char *expr, char *out, int cap) {
	GridCalculatorDialog *g = gridCalcTestDlg(handle);
	if (!g || !g->dlg || !g->cmdEdit || !g->listBox) return -1;
	g->cmdEdit->setPlainText(QString::fromUtf8(expr ? expr : ""));
	if (auto *b = g->dlg->findChild<QPushButton *>("push_compute")) b->click();
	QApplication::processEvents();
	QStringList rows;
	for (int i = 0; i < g->listBox->count(); ++i) rows << g->listBox->item(i)->text();
	const QByteArray u = rows.join('\n').toUtf8();
	if (out && cap > 0) {
		const int n = std::min<int>(cap - 1, (int)u.size());
		memcpy(out, u.constData(), (size_t)n);
		out[n] = 0;
	}
	return g->listBox->count();
}
// Build an expression the way a user does: `steps` is newline-separated, each "btn:<objectName>" (a
// keypad button clicked) or "list:<row text>" (that list row double-clicked). The box is cleared
// first; its text afterwards is written to `out`. Returns 1, or -1 = no dialog / unknown step.
GMTVTK_API int gmtvtk_gridcalc_type_test(void *handle, const char *steps, char *out, int cap) {
	GridCalculatorDialog *g = gridCalcTestDlg(handle);
	if (!g || !g->dlg || !g->cmdEdit || !g->listBox) return -1;
	g->cmdEdit->clear();
	for (const QString &st : QString::fromUtf8(steps ? steps : "").split('\n', Qt::SkipEmptyParts)) {
		if (st.startsWith("btn:")) {
			auto *b = g->dlg->findChild<QPushButton *>(st.mid(4));
			if (!b) return -1;
			b->click();
		}
		else if (st.startsWith("list:")) {
			const auto hits = g->listBox->findItems(st.mid(5), Qt::MatchExactly);
			if (hits.isEmpty()) return -1;
			g->listBox->itemDoubleClicked(hits.first());     // the signal a real double-click emits
		}
		else return -1;
	}
	QApplication::processEvents();
	const QByteArray u = g->cmdEdit->toPlainText().toUtf8();
	if (out && cap > 0) {
		const int n = std::min<int>(cap - 1, (int)u.size());
		memcpy(out, u.constData(), (size_t)n);
		out[n] = 0;
	}
	return 1;
}
// 1 = the dialog's Close button is on screen (it must not be), 0 = hidden/absent, -1 = no dialog.
GMTVTK_API int gmtvtk_gridcalc_close_button_test(void *handle) {
	GridCalculatorDialog *g = gridCalcTestDlg(handle);
	if (!g || !g->dlg) return -1;
	auto *b = g->dlg->findChild<QPushButton *>("push_close");
	return (b && b->isVisibleTo(g->dlg)) ? 1 : 0;
}

// Put `paths` (newline-separated) on the map through the dialog's own header read (the Julia
// callback, as Scan and Add... do). Returns how many boxes the map holds.
GMTVTK_API int gmtvtk_grdblend_feed_test(void *handle, const char *paths) {
	GrdBlendDialog *g = blendTestDlg(handle);
	if (!g || !paths) return -1;
	for (const auto &h : g->readHeaders(QString::fromUtf8(paths).split('\n', Qt::SkipEmptyParts)))
		if (h.second && g->footOf(h.first.path) < 0) g->feet.push_back(h.first);
	if (g->map) g->map->fit();
	return (int)g->feet.size();
}
// A map pick on box `i` (`mode` 0 toggle, 1 add, 2 remove; i = -1: every box). Returns the list size.
GMTVTK_API int gmtvtk_grdblend_pick_test(void *handle, int i, int mode) {
	GrdBlendDialog *g = blendTestDlg(handle);
	if (!g) return -1;
	std::vector<int> idx;
	if (i >= 0) idx.push_back(i);
	else for (int k = 0; k < (int)g->feet.size(); ++k) idx.push_back(k);
	g->pick(idx, mode);
	QApplication::processEvents();
	return g->list ? g->list->count() : -1;
}
// Type `dir` into the Directory box and enter it (editingFinished, as Enter or a focus-out does).
// Returns how many boxes the map holds.
GMTVTK_API int gmtvtk_grdblend_scan_test(void *handle, const char *dir) {
	GrdBlendDialog *g = blendTestDlg(handle);
	if (!g || !g->dirEdit) return -1;
	g->dirEdit->setText(QString::fromUtf8(dir ? dir : ""));
	emit g->dirEdit->editingFinished();
	QApplication::processEvents();
	return (int)g->feet.size();
}
// The dialog as the user sees it, saved to `path` (PNG). 1 = written.
GMTVTK_API int gmtvtk_grdblend_grab_test(void *handle, const char *path) {
	GrdBlendDialog *g = blendTestDlg(handle);
	if (!g || !g->dlg || !path) return 0;
	QApplication::processEvents();
	return g->dlg->grab().save(QString::fromUtf8(path)) ? 1 : 0;
}
// Press arrow key `key` (0 left, 1 right, 2 up, 3 down; `shift` 1 = with Shift) on the footprint
// map; `xy` gets the view centre (data coords) after it. 1 = done.
GMTVTK_API int gmtvtk_grdblend_key_test(void *handle, int key, int shift, double *xy) {
	GrdBlendDialog *g = blendTestDlg(handle);
	if (!g || !g->map || !xy) return 0;
	static const int keys[4] = { Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Down };
	if (key >= 0 && key < 4) {
		QKeyEvent ev(QEvent::KeyPress, keys[key], shift ? Qt::ShiftModifier : Qt::NoModifier);
		QApplication::sendEvent(g->map, &ev);
	}
	const QPointF c = g->map->viewCentre();
	xy[0] = c.x();
	xy[1] = c.y();
	return 1;
}
// The geometry boxes as "W/E/S/N|inc" (what Compute would send).
GMTVTK_API const char *gmtvtk_grdblend_region_test(void *handle) {
	static std::string buf;
	GrdBlendDialog *g = blendTestDlg(handle);
	buf = (g && g->geo) ? (g->geo->region() + "|" + g->geo->inc()).toStdString() : std::string();
	return buf.c_str();
}

// The X: PARKS it (kept alive), same contract as the Euler dialog's.
GMTVTK_API void gmtvtk_platecalc_close_dialog_test() {
	if (g_plateTestDlg && g_plateTestDlg->dlg) g_plateTestDlg->dlg->close();
	QApplication::processEvents();
}
GMTVTK_API void gmtvtk_platecalc_delete_dialog_test() { testDeleteParkedDialog(&g_plateTestDlg); }
// 1 = parked (hidden + a Scene Objects row), 0 = on screen, -1 = no dialog.
GMTVTK_API int gmtvtk_platecalc_parked_test(void *handle) {
	Scene *s = static_cast<Scene *>(handle);
	if (!g_plateTestDlg || !g_plateTestDlg->dlg) return -1;
	const bool hidden = !g_plateTestDlg->dlg->isVisible();
	bool row = false;
	if (s) for (auto &pt : s->parkedTools) if (pt.win == g_plateTestDlg->dlg) row = true;
	return (hidden && row) ? 1 : 0;
}
// Drive the three selectors the way a user would: the model radio (by its key), then the two plate
// combos (by plate abbreviation). Any of them may be empty to leave that one alone. Returns the
// number of plates the moving combo ended up holding, or -1 when there is no dialog.
GMTVTK_API int gmtvtk_platecalc_select_test(const char *model, const char *fix, const char *mov) {
	if (!g_plateTestDlg || !g_plateTestDlg->dlg) return -1;
	PlateCalcDialog *p = g_plateTestDlg;
	if (model && *model) {
		const QString key = QString::fromUtf8(model);
		for (int i = 0; i < (int)p->modelBtns.size(); ++i)
			if (p->modelKeys[i] == key) { p->modelBtns[i]->setChecked(true); break; }
		QApplication::processEvents();
	}
	auto pick = [](QComboBox *cb, const char *abbrev) {
		if (!cb || !abbrev || !*abbrev) return;
		const int i = cb->findData(QString::fromUtf8(abbrev));
		if (i >= 0) cb->setCurrentIndex(i);
	};
	pick(p->cbFixed, fix);
	pick(p->cbMoving, mov);
	QApplication::processEvents();
	return p->cbMoving ? p->cbMoving->count() : -1;
}
// Fill the point boxes and press Calculate, exactly as the button does.
GMTVTK_API int gmtvtk_platecalc_calc_test(double lon, double lat) {
	if (!g_plateTestDlg || !g_plateTestDlg->dlg) return 0;
	if (g_plateTestDlg->edLon) g_plateTestDlg->edLon->setText(QString::number(lon, 'g', 10));
	if (g_plateTestDlg->edLat) g_plateTestDlg->edLat->setText(QString::number(lat, 'g', 10));
	g_plateTestDlg->calculate(g_plateTestDlg->dlg, false);
	QApplication::processEvents();
	return 1;
}
// A click on the plate map, at true lon/lat — the whole bdn_plate path (plate under the point, its
// nearest neighbour, the pole, the velocity) without a synthetic mouse event.
GMTVTK_API int gmtvtk_platecalc_map_click_test(double lon, double lat) {
	if (!g_plateTestDlg || !g_plateTestDlg->map) return 0;
	g_plateTestDlg->map->pickAt(lon, lat);
	QApplication::processEvents();
	return 1;
}
// How many plate polygons the map holds for the current model, and the tag of the plate under a
// point ('' when none) — enough to check the map really loaded and hit-tests where it should.
GMTVTK_API int gmtvtk_platecalc_map_test(double lon, double lat, char *buf, int cap) {
	if (!g_plateTestDlg || !g_plateTestDlg->map) return -1;
	const QByteArray b = g_plateTestDlg->map->plateAt(lon, lat).toUtf8();
	if (buf && cap > 0) {
		const int c = (b.size() < cap - 1) ? b.size() : cap - 1;
		memcpy(buf, b.constData(), c);
		buf[c] = '\0';
	}
	return (int)g_plateTestDlg->map->polys.size();
}
// Read one field back: "polelon" | "polelat" | "polerate" | "lon" | "lat" | "speed" | "azim" |
// "abs2rel" (visible/checked state) | "fixenabled". Returns the text length, -1 when unknown.
GMTVTK_API int gmtvtk_platecalc_read_test(const char *what, char *buf, int cap) {
	if (!g_plateTestDlg || !g_plateTestDlg->dlg || !what) return -1;
	PlateCalcDialog *p = g_plateTestDlg;
	const QString w = QString::fromUtf8(what);
	QString v;
	if      (w == "polelon")    v = p->poleLon  ? p->poleLon->text()  : QString();
	else if (w == "polelat")    v = p->poleLat  ? p->poleLat->text()  : QString();
	else if (w == "polerate")   v = p->poleRate ? p->poleRate->text() : QString();
	else if (w == "lon")        v = p->edLon    ? p->edLon->text()    : QString();
	else if (w == "lat")        v = p->edLat    ? p->edLat->text()    : QString();
	else if (w == "speed")      v = p->lbSpeed  ? p->lbSpeed->text()  : QString();
	else if (w == "azim")       v = p->lbAzim   ? p->lbAzim->text()   : QString();
	else if (w == "abs2rel")    v = (p->abs2rel && p->abs2rel->isVisible()) ? "1" : "0";
	else if (w == "fixenabled") v = (p->cbFixed && p->cbFixed->isEnabled()) ? "1" : "0";
	else return -1;
	const QByteArray b = v.toUtf8();
	if (buf && cap > 0) {
		const int c = (b.size() < cap - 1) ? b.size() : cap - 1;
		memcpy(buf, b.constData(), c);
		buf[c] = '\0';
	}
	return b.size();
}
// Grab the whole dialog: the only way to check the LAYOUT (Mirone's geometry, box sizes, the map).
GMTVTK_API int gmtvtk_platecalc_screenshot_test(const char *path) {
	if (!g_plateTestDlg || !g_plateTestDlg->dlg) return 0;
	QApplication::processEvents();
	QPixmap pm = g_plateTestDlg->dlg->grab();
	return pm.save(QString::fromUtf8(path), "PNG") ? 1 : 0;
}

static MagBarcodeDialog *g_magbarTestDlg = nullptr;
static void *g_magbarTestWin = nullptr;
// Goes through the EXACT real path: a real empty window (gmtvtk_open_empty) as parent, no manual
// resize (the dialog gets whatever size the .ui/layout naturally gives it, same as production) -
// eliminates "my test harness parented/sized it differently than the real menu action" as a cause.
GMTVTK_API int gmtvtk_magbarcode_open_dialog_test() {
	ensureApp();
	if (g_magbarTestDlg && g_magbarTestDlg->dlg) g_magbarTestDlg->dlg->close();
	if (!g_magbarTestWin) g_magbarTestWin = gmtvtk_open_empty("magbar test");
	Scene *s = (Scene*)g_magbarTestWin;
	if (!s || !s->win) return 0;
	g_magbarTestDlg = new MagBarcodeDialog(s->win);
	if (!g_magbarTestDlg->dlg) return 0;
	g_magbarTestDlg->dlg->show();
	QApplication::processEvents();
	return 1;
}
GMTVTK_API void gmtvtk_magbarcode_close_dialog_test() {
	if (g_magbarTestDlg && g_magbarTestDlg->dlg) g_magbarTestDlg->dlg->close();   // WA_DeleteOnClose self-frees
	g_magbarTestDlg = nullptr;
}
GMTVTK_API int gmtvtk_magbarcode_screenshot_test(const char *path) {
	if (!g_magbarTestDlg || !g_magbarTestDlg->dlg) return 0;
	QApplication::processEvents();
	QPixmap pm = g_magbarTestDlg->dlg->grab();
	return pm.save(QString::fromUtf8(path), "PNG") ? 1 : 0;
}
// Scroll the view to a given age (Ma) so a screenshot can inspect any part of the timescale.
GMTVTK_API void gmtvtk_magbarcode_scroll_test(double ageMa) {
	if (!g_magbarTestDlg || !g_magbarTestDlg->barcodeArea) return;
	g_magbarTestDlg->barcodeArea->setScroll(ageMa);
	if (g_magbarTestDlg->scrollBar)
		g_magbarTestDlg->scrollBar->setValue((int)(g_magbarTestDlg->barcodeArea->scrollY *
		                                            g_magbarTestDlg->barcodeArea->barHeight));
	QApplication::processEvents();
}
// Simulate a real left click at widget-local (x,y) on barcodeArea, then read back the resulting
// statusLabel text (proves the click->age readout actually fires through Qt's own event path).
GMTVTK_API void gmtvtk_magbarcode_click_test(double x, double y, char *outText, int outLen) {
	if (!g_magbarTestDlg || !g_magbarTestDlg->barcodeArea) return;
	QPointF pt(x, y);
	QPoint gpt = g_magbarTestDlg->barcodeArea->mapToGlobal(pt.toPoint());
	QMouseEvent press(QEvent::MouseButtonPress, pt, gpt, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(g_magbarTestDlg->barcodeArea, &press);
	QMouseEvent release(QEvent::MouseButtonRelease, pt, gpt, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(g_magbarTestDlg->barcodeArea, &release);
	QApplication::processEvents();
	if (outText && outLen > 0 && g_magbarTestDlg->barcodeArea->statusLabel) {
		QByteArray b = g_magbarTestDlg->barcodeArea->statusLabel->text().toUtf8();
		int n = std::min((int)b.size(), outLen - 1);
		memcpy(outText, b.constData(), n);
		outText[n] = 0;
	}
}
// Chron under a widget-local point (same lookup hover uses) — proves hover targeting + the new
// data/Cande_Kent_95.dat are wired correctly, without needing a real popup tooltip to screenshot.
GMTVTK_API void gmtvtk_magbarcode_hover_test(double x, double y, char *outText, int outLen) {
	if (!g_magbarTestDlg || !g_magbarTestDlg->barcodeArea) return;
	const auto *c = g_magbarTestDlg->barcodeArea->chronAt(x, y);
	QByteArray b = c ? c->name.toUtf8() : QByteArray();
	if (outText && outLen > 0) {
		int n = std::min((int)b.size(), outLen - 1);
		memcpy(outText, b.constData(), n);
		outText[n] = 0;
	}
}

// Run the REAL faultUpdatePlane (gray surface patch + buried 3-D plane) and report the 3-D plane.
// out[0]=exists out[1]=npts out[2]=visibility out[3]=zTop out[4]=zBot out[5]=grayVisible.
// Returns 1 when a 3-D plane actor exists. Lets the Julia test assert the plane is actually built.
GMTVTK_API int gmtvtk_fault_plane_test(void *scene, double width, double dip, double strike,
                                       int geog, double *out) {
	Scene *s = (Scene*)scene; if (!s) return 0;
	faultUpdatePlane(s, width, dip, strike, 90.0, geog != 0);   // rake fixed: this test asserts plane geometry, not arrows
	for (auto &p : s->polys) if (p.isFault && p.faultPlane3D) {
		double b[6] = {0,0,0,0,0,0};
		if (p.faultPlane3DPD) p.faultPlane3DPD->GetBounds(b);
		if (out) {
			out[0] = 1;
			out[1] = p.faultPlane3DPD ? (double)p.faultPlane3DPD->GetNumberOfPoints() : 0;
			out[2] = (double)p.faultPlane3D->GetVisibility();
			out[3] = b[5];   // zmax = top
			out[4] = b[4];   // zmin = bottom
			out[5] = p.faultPlane ? (double)p.faultPlane->GetVisibility() : 0;
		}
		return 1;
	}
	if (out) for (int i = 0; i < 6; ++i) out[i] = 0;
	return 0;
}

// test hook: verify NswingDialog's "only RUN executes" invariant for real, instead of by reading the
// source. Builds a real (never shown) NswingDialog, sends a SYNTHETIC Return keypress straight into
// its Name field via QApplication::sendEvent (same technique as gmtvtk_meca_drag_test/
// gmtvtk_symbol_ui_drag_test — drive the real widget, don't call internals directly), and reports
// whether the dialog ended up ACCEPTED as a result. Never touches g_juliaNswing/GMT.
GMTVTK_API int gmtvtk_nswing_enter_test(void *scene) {
	Scene *s = static_cast<Scene*>(scene);
	NswingDialog dlg(nullptr, s);
	dlg.show();                                 // QDialog::keyPressEvent's default-button search checks
	QApplication::processEvents();              // isVisible() — an unshown dialog would false-negative
	dlg.nameEdit->setFocus();
	QApplication::processEvents();
	QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
	QApplication::sendEvent(dlg.nameEdit, &press);
	QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
	QApplication::sendEvent(dlg.nameEdit, &release);
	int ran = dlg.result() == QDialog::Accepted ? 1 : 0;
	dlg.hide();
	return ran;
}

// test hook: the NSWING dialog on `scene` as the user meets it — "level=<n>|enabled=<0/1>|prompt=<text>"
// for the level it starts on and its Nest box — then, when `level0` is not empty, that file TYPED into
// the Nest box (the real textChanged path), appending "|dt=<Time step box>|geog=<0/1>". -> out (cap bytes).
GMTVTK_API int gmtvtk_nswing_level0_test(void *scene, const char *level0, char *out, int cap) {
	Scene *s = static_cast<Scene*>(scene);
	NswingDialog dlg(nullptr, s);
	QString r = QString("level=%1|enabled=%2|prompt=%3").arg(dlg.levelCombo->currentIndex())
		.arg(dlg.nestEdit->isEnabled() ? 1 : 0).arg(dlg.nestEdit->placeholderText());
	if (!dlg.noBase_) {                           // a window WITH a grid: what level 0 says
		dlg.showLevel(0);
		r += QString("|level0text=%1").arg(dlg.nestEdit->placeholderText());
		dlg.showLevel(dlg.levelCombo->currentIndex());
	}
	if (level0 && *level0) {
		dlg.nestEdit->setText(QString::fromUtf8(level0));
		QApplication::processEvents();
		r += QString("|dt=%1|geog=%2").arg(dlg.dtEdit->text()).arg(dlg.cGeog->isChecked() ? 1 : 0);
		r += QString("|next=%1").arg(dlg.nextOpenLevel());
	}
	const QByteArray b = r.toUtf8();
	if (out && cap > 0) {
		const int n = std::min(cap - 1, (int)b.size());
		memcpy(out, b.constData(), n);
		out[n] = '\0';
	}
	return (int)b.size();
}

// test hook: build the NSWING nesting-rule popup from a check's output text (message + "@@NESTGEOM"
// line), show it, grab it to `pngPath`. Returns 1 when the drawn dialog was built, 0 when the text
// carried no usable geometry (the plain warning would be shown instead).
GMTVTK_API int gmtvtk_nest_rules_view_test(const char *out, const char *pngPath) {
	QDialog *dlg = buildNestRulesDialog(nullptr, QString::fromUtf8(out));
	if (!dlg) return 0;
	dlg->show();
	QElapsedTimer t; t.start();
	while (t.elapsed() < 400) QApplication::processEvents(QEventLoop::AllEvents, 50);
	if (pngPath && pngPath[0]) dlg->grab().save(QString::fromUtf8(pngPath));
	delete dlg;
	return 1;
}

// test hook: open a real AquamotoWindow (loaded from aquamoto.ui via QUiLoader, no parent), show
// it, and report whether every expected control was actually found by findChild — the exact bug
// class an "it compiled" claim would miss (a reparenting mistake leaving the window visually
// empty). Optionally grabs a screenshot to `pngPath` ("" to skip) so the result can be visually
// verified, not just asserted. Returns: 1 = window + every control found, 0 = the .ui failed to
// load at all, -1 = window loaded but one or more expected controls were missing.
GMTVTK_API int gmtvtk_aquamoto_open_test(void *scene, const char *pngPath) {
	auto *w = new AquamotoWindow(nullptr, (Scene*)scene);
	if (!w->win) { delete w; return 0; }
	w->win->show();
	// Pump events for a bit (not just one processEvents() call) -- a brand-new native window's
	// first paint can lag the OS theme engine (UxTheme "Scrollbar" data), so a screenshot grabbed
	// too early can catch an under-themed frame that a normally-running app never shows.
	{
		QElapsedTimer t; t.start();
		while (t.elapsed() < 500) { QApplication::processEvents(QEventLoop::AllEvents, 50); }
	}
	const bool allFound = w->pathEdit && w->sliceSlider && w->sliceSpin && w->splitDryWetCheck &&
	                       w->scaleGlobalCheck && w->waterTransparencySlider && w->loadRamBtn && w->runInBtn;
	if (pngPath && pngPath[0]) {
		QPixmap pm = w->win->grab();
		pm.save(QString::fromUtf8(pngPath));
		if (w->sliceSlider) {
			// A separate, upscaled close-up of JUST the slider widget -- the arrow glyphs are only
			// a few px tall in the full-window shot, easy to miss/misjudge at that scale.
			QPixmap sl = w->sliceSlider->grab();
			QPixmap big = sl.scaled(sl.width() * 4, sl.height() * 4);
			QString p2 = QString::fromUtf8(pngPath) + ".slider.png";
			big.save(p2);
		}
	}
	return allFound ? 1 : -1;
}

// test hook: diagnose WHERE the AquamotoWindow's size diverges from the .ui's declared geometry.
// out[0,1] = win->size() right after QUiLoader::load() (before show()); out[2,3] = win->sizeHint();
// out[4,5] = win->layout() ? layout()->minimumSize() : (-1,-1); out[6,7] = win->size() after
// show()+processEvents(). Lets the mismatch be pinned to "load already wrong" vs
// "content needs more room than 760x640" vs "show() itself re-lays-out" instead of guessing.
GMTVTK_API int gmtvtk_aquamoto_size_test(void *scene, double *out) {
	auto *w = new AquamotoWindow(nullptr, (Scene*)scene);
	if (!w->win) { delete w; return 0; }
	out[0] = w->win->size().width();  out[1] = w->win->size().height();
	out[2] = w->win->sizeHint().width(); out[3] = w->win->sizeHint().height();
	if (w->win->layout()) {
		out[4] = w->win->layout()->minimumSize().width();
		out[5] = w->win->layout()->minimumSize().height();
	} else { out[4] = -1; out[5] = -1; }
	w->win->show();
	QApplication::processEvents();
	out[6] = w->win->size().width(); out[7] = w->win->size().height();
	return 1;
}

// test hook: isolate whether a bare "windowsvista"-styled QScrollBar draws arrow buttons AT ALL in
// this environment -- a standalone QWidget + QScrollBar, nothing from AquamotoWindow/CubeLayerDialog
// involved, to settle whether the "force windowsvista" trick genuinely works here before blaming
// any specific dialog's wiring.
GMTVTK_API int gmtvtk_scrollbar_style_test(const char *pngPath, const char *styleKey) {
	auto *host = new QWidget(nullptr);
	host->resize(300, 60);
	auto *sb = new QScrollBar(Qt::Horizontal, host);
	sb->setGeometry(10, 20, 260, 20);
	sb->setRange(1, 180);
	sb->setValue(1);
	QString styleName = "(app default, no override)";
	const QString key = QString::fromUtf8(styleKey ? styleKey : "");
	if (!key.isEmpty()) {
		if (QStyle *classicStyle = QStyleFactory::create(key)) {
			classicStyle->setParent(sb);
			sb->setStyle(classicStyle);
			styleName = classicStyle->objectName();
		} else {
			styleName = "(create FAILED)";
		}
	}
	host->show();
	QElapsedTimer t; t.start();
	while (t.elapsed() < 500) { QApplication::processEvents(QEventLoop::AllEvents, 50); }
	if (pngPath && pngPath[0]) {
		QPixmap pm = host->grab();
		QPixmap big = pm.scaled(pm.width() * 3, pm.height() * 3);
		big.save(QString::fromUtf8(pngPath));
	}
	qWarning("scrollbar_style_test: requested=%s style=%s transient=%d", qUtf8Printable(key),
	         qUtf8Printable(styleName), sb->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, sb));
	return 1;
}

// test hook: flip an Aquamoto scene to "Shade Land" (same state change the Scene Objects "Color Bar
// Land" checkbox lambda makes, 50_scene.cpp:1489/1496) so the LAND colorbar becomes visible without
// driving the real Qt checkbox — lets a screenshot show its ACTUAL rendered geometry (bar rect vs
// tick positions) for diagnosis. Returns 1 on success, 0 on a dead scene.
GMTVTK_API int gmtvtk_aqua_force_land_bar_test(void *scene) {
	// NOTE: sceneAlive() checks a file-static registry that does NOT cross the DLL boundary (this
	// hook is called with a Scene *opened through the PRODUCTION gmtvtk.dll, not this test dll) --
	// only a null-check here, no registry lookup.
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->ren) return 0;
	s->aquaLandShowBar = true;
	s->aquaShowWater = false;
	refreshGridColorbar(s);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// test hook: THE CINEMA TAB'S PROFILE RANGE BOXES — the x the figure is drawn over, and therefore the
// span the host is asked for its reference on. A fixture tank is metres wide while a benchmark's is
// kilometres, so a test that wants the analytic curve to exist at all has to ask over a range the
// solution actually covers. Same two boxes the user types in; returns 1 when both were found.
GMTVTK_API int gmtvtk_aqua_set_prof_range_test(void *scene, double x0, double len) {
	(void)scene;
	QLineEdit *e0 = nullptr, *e1 = nullptr;
	for (QWidget *tl : QApplication::topLevelWidgets()) {
		if (QLineEdit *a = tl->findChild<QLineEdit *>("cinemaProfileX0Edit"))  e0 = a;
		if (QLineEdit *b = tl->findChild<QLineEdit *>("cinemaProfileLenEdit")) e1 = b;
	}
	if (!e0 || !e1) return 0;
	e0->setText(QString::number(x0, 'g', 12));
	e1->setText(QString::number(len, 'g', 12));
	QApplication::processEvents(QEventLoop::AllEvents, 10);
	return 1;
}

// test hook: IS THIS WIDGET ENABLED? By object name, over the shared QApplication's top-level list.
// It is how "the Rendered image block is LOCKED on a benchmark window" is asserted on the widget
// itself rather than on the code that was supposed to lock it. -1 = no widget of that name.
GMTVTK_API int gmtvtk_widget_enabled_test(const char *name) {
	if (!name || !*name) return -1;
	const QString n = QString::fromUtf8(name);
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QWidget *w = tl->findChild<QWidget *>(n))
			return w->isEnabled() ? 1 : 0;
	return -1;
}

// test hooks: WHERE ON THE SCREEN things are, for tests that press the REAL OS mouse (the user's
// gesture, through whichever viewer library owns the window). Each returns 1 and the global pixel
// centre in *x, *y; 0/-1 when not found.
//  - a widget `widget` of the visible top-level window `window` (both by object name)
GMTVTK_API int gmtvtk_widget_screen_test(const char *window, const char *widget, int *x, int *y) {
	if (!window || !widget || !x || !y) return -1;
	for (QWidget *tl : QApplication::topLevelWidgets()) {
		if (tl->objectName() != QString::fromUtf8(window) || !tl->isVisible()) continue;
		QWidget *w = tl->findChild<QWidget *>(QString::fromUtf8(widget));
		if (!w || !w->isVisible()) return 0;
		const QPoint g = w->mapToGlobal(w->rect().center());
		*x = g.x(); *y = g.y();
		return 1;
	}
	return -1;
}
//  - the Scene Objects row labelled `label` (anywhere in the tree; its groups are unfolded and the
//    row scrolled into view first, as the user would)
GMTVTK_API int gmtvtk_objrow_screen_test(void *scene, const char *label, int *x, int *y) {
	Scene *s = (Scene*)scene;
	if (!s || !s->objPanel || !label || !x || !y) return -1;
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	if (!tree) return -1;
	const QString want = QString::fromUtf8(label);
	std::function<QTreeWidgetItem *(QTreeWidgetItem *)> walk = [&](QTreeWidgetItem *it) -> QTreeWidgetItem * {
		QString l;
		if (QWidget *w = tree->itemWidget(it, 0))
			for (QLabel *lb : w->findChildren<QLabel*>())
				if (!lb->text().isEmpty()) { l = lb->text(); break; }
		if (l.isEmpty()) l = it->text(0);
		if (l == want) return it;
		for (int i = 0; i < it->childCount(); ++i)
			if (QTreeWidgetItem *r = walk(it->child(i))) return r;
		return nullptr;
	};
	QTreeWidgetItem *hit = nullptr;
	for (int i = 0; i < tree->topLevelItemCount() && !hit; ++i) hit = walk(tree->topLevelItem(i));
	if (!hit) return 0;
	for (QTreeWidgetItem *p = hit->parent(); p; p = p->parent()) p->setExpanded(true);
	tree->scrollToItem(hit);
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	const QRect r = tree->visualItemRect(hit);
	const QPoint g = tree->viewport()->mapToGlobal(QPoint(r.left() + std::min(60, r.width() / 2), r.center().y()));
	*x = g.x(); *y = g.y();
	return 1;
}
//  - vertex `i` of the overlay named `name`, where it is drawn in the 3-D view
GMTVTK_API int gmtvtk_overlay_point_screen_test(void *scene, const char *name, int i, int *x, int *y) {
	Scene *s = (Scene*)scene;
	if (!s || !name || !x || !y || !s->widget || !s->ren) return -1;
	for (auto &o : s->overlays) {
		if (o.name != name || !o.actor || !o.baseLine) continue;
		vtkPoints *pts = o.baseLine->GetPoints();
		if (!pts || i < 0 || i >= pts->GetNumberOfPoints()) return 0;
		double p[4] = { 0, 0, 0, 1 }, q[4];
		pts->GetPoint(i, p);
		o.actor->GetMatrix()->MultiplyPoint(p, q);
		s->ren->SetWorldPoint(q[0], q[1], q[2], 1.0);
		s->ren->WorldToDisplay();
		double d[3]; s->ren->GetDisplayPoint(d);
		const double dpr = s->widget->devicePixelRatioF();
		const int H = s->widget->renderWindow()->GetSize()[1];
		const QPoint g = s->widget->mapToGlobal(QPoint(int(d[0] / dpr), int((H - d[1]) / dpr)));
		*x = g.x(); *y = g.y();
		return 1;
	}
	return -1;
}
//  - the item `text` of the menu now popped up
GMTVTK_API int gmtvtk_popup_item_screen_test(const char *text, int *x, int *y) {
	if (!text || !x || !y) return -1;
	auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
	if (!m) return -1;
	for (QAction *a : m->actions())
		if (a->text() == QString::fromUtf8(text)) {
			const QPoint g = m->mapToGlobal(m->actionGeometry(a).center());
			*x = g.x(); *y = g.y();
			return 1;
		}
	return 0;
}
// test hook: ARM A REAL OS CLICK on the item `text` of the NEXT menu that pops up. A menu runs its own
// modal loop (QMenu::exec) inside whatever event the user's right-click arrived in, so a test driving
// the real mouse from outside never regains control while it is open; this does the second click
// from inside that loop instead — still real OS input (SetCursorPos + mouse_event, physical pixels =
// Qt's logical pixels x the screen's device pixel ratio), so the menu receives exactly the user's click.
// Disarms itself after one menu. Returns 1 when armed (Windows only; 0 elsewhere).
#ifdef _WIN32
extern "C" __declspec(dllimport) int __stdcall SetCursorPos(int x, int y);                                          // user32
extern "C" __declspec(dllimport) void __stdcall mouse_event(unsigned long f, unsigned long dx, unsigned long dy, unsigned long d, unsigned long long extra);
#endif
static QString g_autoclickTrace;          // what the armed real click saw and did (gmtvtk_autoclick_trace_test)
GMTVTK_API int gmtvtk_autoclick_trace_test(char *buf, int cap) {
	const QByteArray b = g_autoclickTrace.toUtf8();
	if (buf && cap > 0) { const int n = std::min(int(b.size()), cap - 1); std::memcpy(buf, b.constData(), size_t(n)); buf[n] = '\0'; }
	return int(b.size());
}
GMTVTK_API int gmtvtk_popup_autoclick_os_test(const char *text) {
#ifdef _WIN32
	if (!text) return 0;
	g_autoclickTrace.clear();
	struct OsClicker : QObject {
		QString want; bool done = false;
		bool eventFilter(QObject *o, QEvent *e) override {
			auto *m = qobject_cast<QMenu *>(o);
			if (m && e->type() == QEvent::Show && !done) {
				done = true;
				QPointer<QMenu> pm(m);
				const QString w = want;
				auto tries = std::make_shared<int>(0);
				auto step = std::make_shared<std::function<void()>>();
				*step = [pm, w, tries, step]() {
					if (!pm) return;
					QAction *hit = nullptr;
					for (QAction *a : pm->actions()) if (a->text() == w) { hit = a; break; }
					if (*tries == 0) { QStringList t; for (QAction *a : pm->actions()) t << a->text(); g_autoclickTrace += "menu: " + t.join(" | ") + "\n"; }
					if (!(pm->isVisible() && hit && QApplication::activePopupWidget() == pm.data())) {
						if (++*tries < 100) QTimer::singleShot(30, pm, *step); else { g_autoclickTrace += "gave up\n"; pm->close(); }
						return;
					}
					const QPoint g = pm->mapToGlobal(pm->actionGeometry(hit).center());
					const double r = pm->devicePixelRatioF();
					SetCursorPos(int(std::lround(g.x() * r)), int(std::lround(g.y() * r)));
					g_autoclickTrace += QString("click at %1,%2 (ratio %3)\n").arg(std::lround(g.x() * r)).arg(std::lround(g.y() * r)).arg(r);
					QTimer::singleShot(250, [] {
						mouse_event(0x0002ul, 0, 0, 0, 0);   // MOUSEEVENTF_LEFTDOWN
						mouse_event(0x0004ul, 0, 0, 0, 0);     // MOUSEEVENTF_LEFTUP
					});
				};
				QTimer::singleShot(100, pm, *step);
				qApp->removeEventFilter(this);
				deleteLater();
			}
			return QObject::eventFilter(o, e);
		}
	};
	auto *f = new OsClicker;
	f->want = QString::fromUtf8(text);
	qApp->installEventFilter(f);
	return 1;
#else
	(void)text;
	return 0;
#endif
}

//  - the object name of the active (front) top-level window -> buf
GMTVTK_API int gmtvtk_active_window_test(char *buf, int cap) {
	QWidget *w = QApplication::activeWindow();
	const QByteArray n = w ? w->objectName().toUtf8() : QByteArray();
	if (buf && cap > 0) { const int k = std::min(int(n.size()), cap - 1); std::memcpy(buf, n.constData(), size_t(k)); buf[k] = '\0'; }
	return w ? 1 : 0;
}

// test hook: THE CURRENT INDEX of the combo box `widget` inside the visible top-level window `window`
// (both by object name); -1 when there is no such combo.
GMTVTK_API int gmtvtk_combo_index_test(const char *window, const char *widget) {
	if (!window || !widget) return -1;
	for (QWidget *tl : QApplication::topLevelWidgets()) {
		if (tl->objectName() != QString::fromUtf8(window) || !tl->isVisible()) continue;
		if (auto *cb = tl->findChild<QComboBox *>(QString::fromUtf8(widget))) return cb->currentIndex();
	}
	return -1;
}

// test hook: the segment a right-click in the view would have landed on (Scene::menuSeg), for the next
// gmtvtk_line_menu_click_test — the click itself picks it with pickOverlayAt. -1 = none (the whole element).
GMTVTK_API void gmtvtk_set_menu_seg_test(void *scene, int seg) {
	if (Scene *s = (Scene*)scene) s->menuSeg = seg;
}

// test hook: how many segments the overlay `name` holds; -1 when there is no such overlay.
GMTVTK_API int gmtvtk_overlay_nseg_test(void *scene, const char *name) {
	Scene *s = (Scene*)scene;
	if (!s || !name) return -1;
	for (auto &o : s->overlays) if (o.name == name) return o.nseg;
	return -1;
}

// test hook: RIGHT-CLICK MENU OF A LINE, CLICKED WITH THE MOUSE. Opens the SAME menu a right-click on
// the overlay named `overlay` opens (popupLineObjectMenu, modal exec, holding the input grab) and,
// once it is on screen, presses and releases the left button on the item whose text is `item` — the
// user's click, not a QAction::trigger(), so the item runs exactly where it runs for real: inside the
// menu's own event loop, under its grab. Then lets the queued work land (~2 s of events). Returns 1
// when the item was clicked, 0 when the menu had no such item, -1 when there is no such overlay.
static void testBorrowScene(Scene *s);   // below: borrow, given back when the window goes
static QString g_lineMenuTrace;   // what gmtvtk_line_menu_click_test saw (gmtvtk_line_menu_trace_test)
GMTVTK_API int gmtvtk_line_menu_click_test(void *scene, const char *overlay, const char *item) {
	Scene *s = (Scene*)scene;
	if (!s || !overlay || !item) return -1;
	testBorrowScene(s);
	vtkActor *act = nullptr;
	LineKind kind = LK_Overlay;
	for (auto it = s->overlays.rbegin(); it != s->overlays.rend(); ++it)
		if (it->name == overlay) { act = it->actor.Get(); break; }
	if (!act)                                          // …or a drawn shape (line, arrow, polygon) of that name
		for (auto &pg : s->polys)
			if (pg.name == overlay) { act = pg.line.Get(); kind = LK_Polygon; break; }
	if (!act) return -1;
	const QString want = QString::fromUtf8(item);
	auto clicked = std::make_shared<int>(0);
	// Watch for THE menu being shown, then click its item where it is drawn. (g_lineMenuTrace: above.)
	g_lineMenuTrace.clear();
	struct MenuClicker : QObject {
		QString want; std::shared_ptr<int> clicked;
		bool eventFilter(QObject *o, QEvent *e) override {
			auto *m = qobject_cast<QMenu *>(o);
			if (m && e->type() == QEvent::Show) {
				g_lineMenuTrace += QString("show QMenu '%1' (%2 actions)%3\n").arg(m->title()).arg(m->actions().size())
				                   .arg(*clicked == 0 ? "" : " -- ignored, already handled");
			}
			if (m && e->type() == QEvent::Show && *clicked == 0) {
				QPointer<QMenu> pm(m);
				QString w = want; auto c = clicked;
				// Poll until the menu is really up with its item laid out (a busy machine can take far
				// longer than any fixed delay), then click; give up after ~3 s and close it. A give-up
				// RECORDS which condition was still false (gmtvtk_line_menu_trace_test), so a failure
				// says why instead of only "0".
				auto tries = std::make_shared<int>(0);
				auto step = std::make_shared<std::function<void()>>();
				auto t0 = std::make_shared<QElapsedTimer>();
				t0->start();
				*step = [pm, w, c, tries, step, t0]() {
					if (!pm) { if (*c == 0) g_lineMenuTrace += "menu destroyed before the click\n"; return; }
					if (*c) return;
					QAction *hit = nullptr;
					for (QAction *a : pm->actions())
						if (a->text() == w) { hit = a; break; }
					const bool vis = pm->isVisible(), geo = hit && pm->actionGeometry(hit).isValid();
					QWidget *ap = QApplication::activePopupWidget();
					const bool ready = vis && hit && geo && ap == pm.data();
					if (!ready) {
						if (++*tries < 100) QTimer::singleShot(30, pm, *step);
						else {
							QStringList items;
							for (QAction *a : pm->actions()) items << ("'" + a->text() + "'");
							g_lineMenuTrace += QString("GAVE UP after %1 ms, %2 polls: visible=%3 item=%4 geometry=%5 "
							                           "activePopup=%6 (%7)\n  items: %8\n")
								.arg(t0->elapsed()).arg(*tries).arg(vis).arg(hit != nullptr).arg(geo)
								.arg(ap == pm.data() ? "this menu" : ap ? "ANOTHER popup" : "none")
								.arg(ap ? QString(ap->metaObject()->className()) + " '" + ap->windowTitle() + "'" : QString("-"))
								.arg(items.join(", "));
							*c = -2;
							pm->close();
						}
						return;
					}
					g_lineMenuTrace += QString("clicked after %1 ms, %2 polls\n").arg(t0->elapsed()).arg(*tries);
					const QPoint p = pm->actionGeometry(hit).center();
					const QPointF gp = pm->mapToGlobal(p);
					QMouseEvent press(QEvent::MouseButtonPress, p, gp, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
					QApplication::sendEvent(pm, &press);
					QMouseEvent rel(QEvent::MouseButtonRelease, p, gp, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
					QApplication::sendEvent(pm, &rel);
					*c = 1;
				};
				QTimer::singleShot(30, pm, *step);
			}
			return QObject::eventFilter(o, e);
		}
	};
	auto *f = new MenuClicker;
	f->want = want; f->clicked = clicked;
	qApp->installEventFilter(f);
	popupLineObjectMenu(s, LineRef{ kind, act }, QString::fromUtf8(overlay), QPoint(200, 200));
	qApp->removeEventFilter(f);
	delete f;
	if (*clicked == 0) g_lineMenuTrace += "the menu call returned with no click and no give-up\n";
	QElapsedTimer t; t.start();
	while (t.elapsed() < 4000) { QApplication::processEvents(QEventLoop::AllEvents, 50); }
	return *clicked == 1 ? 1 : 0;
}

// test hook: what the last gmtvtk_line_menu_click_test saw (every QMenu shown, and why it gave up when it
// did). Copied into `out`; returns its length.
GMTVTK_API int gmtvtk_line_menu_trace_test(char *out, int cap) {
	const QByteArray t = g_lineMenuTrace.toUtf8();
	if (out && cap > 0) {
		const int n = std::min((int)t.size(), cap - 1);
		memcpy(out, t.constData(), (size_t)n);
		out[n] = '\0';
	}
	return (int)t.size();
}

// test hook: IS THE TOP-LEVEL WINDOW OF THIS OBJECT NAME VISIBLE AND THE ACTIVE (front) ONE?
// 1 = active, 0 = visible but not active, -1 = no such visible window. How "a dialog opens in front
// of the iGMT window, not behind it" is asserted on the window system's own answer.
// test hook: KEEP THE TEST RUN'S WINDOWS OFF THE USER'S SCREEN. One application-wide filter (both
// DLLs share Qt, so it sees the production DLL's windows too): every top-level window, as it is shown
// or moved onto the desktop, is parked beyond the left edge of the virtual desktop. Windows go on
// rendering there, so a pixel read-back sees the same frame. on=0 brings every parked window back
// where it was — for the few items that press the REAL mouse, which needs the window on screen.
// Menus, combo lists and tooltips are left alone. Returns the PREVIOUS state (0/1), so an item that
// switches it off can put back exactly what it found; -1 without an application.
// ...AND NO TEST EVER WAITS ON A DIALOG. A message box raised while the windows are parked is off
// screen and modal: nobody can see it or press it, and the run used to hang on it for good (the
// mbvelocitytool item, on "Unable to open the Levitus database"). Each one is recorded and dismissed
// as it appears, so the item goes on to its own checks, and the run's verdict lists every box that
// came up (gmtvtk_dismissed_dialogs_test, test/runtests.jl): a failure, said in the box's own words.
static QStringList g_testDismissedDialogs;
struct TestWindowParker : QObject {
	bool on = false;
	static QRect desk() {
		QScreen *sc = QGuiApplication::primaryScreen();
		return sc ? sc->virtualGeometry() : QRect(0, 0, 1920, 1080);
	}
	static bool eligible(QWidget *w) {
		if (!w || !w->isWindow()) return false;
		const Qt::WindowType t = w->windowType();
		return t != Qt::Popup && t != Qt::ToolTip && t != Qt::Desktop;
	}
	void park(QWidget *w) {
		const QRect d = desk();
		if (!d.intersects(w->frameGeometry())) return;       // already off the desktop
		w->setProperty("igmtParkedFrom", w->pos());
		w->move(d.left() - w->frameGeometry().width() - 1000, d.top());
	}
	bool eventFilter(QObject *o, QEvent *e) override {
		if (on && e->type() == QEvent::Show) {
			if (auto *mb = qobject_cast<QMessageBox *>(o)) {
				g_testDismissedDialogs << (mb->windowTitle() + ": " + mb->text() +
				                           (mb->informativeText().isEmpty() ? QString() : " " + mb->informativeText()))
				                              .simplified();
				std::fprintf(stderr, "[test] dismissed a dialog no one could see: %s\n",
				             g_testDismissedDialogs.back().toUtf8().constData());
				QPointer<QMessageBox> box(mb);
				QTimer::singleShot(0, mb, [box]() { if (box) box->done(QDialog::Rejected); });
			}
		}
		if (on && (e->type() == QEvent::Show || e->type() == QEvent::Move)) {
			QWidget *w = qobject_cast<QWidget *>(o);
			if (eligible(w) && w->isVisible()) park(w);
		}
		return QObject::eventFilter(o, e);
	}
};
// the message boxes dismissed so far (see above), newline-separated into buf; returns how many
GMTVTK_API int gmtvtk_dismissed_dialogs_test(char *buf, int cap) {
	const QByteArray b = g_testDismissedDialogs.join('\n').toUtf8();
	if (buf && cap > 0) {
		const int n = std::min(int(b.size()), cap - 1);
		std::memcpy(buf, b.constData(), size_t(n));
		buf[n] = '\0';
	}
	return int(g_testDismissedDialogs.size());
}
GMTVTK_API int gmtvtk_hide_windows_test(int on) {
	if (!QApplication::instance()) return -1;
	// This DLL's own ensureApp() looks only at ITS g_app, which is still null here: the first test hook
	// that calls it would build a SECOND QApplication, and every window after that would bypass the
	// filter below (it lives on the first one). Adopt the application that already exists instead.
	if (!g_app) g_app = qobject_cast<QApplication *>(QApplication::instance());
	static TestWindowParker *p = nullptr;
	if (!p) { p = new TestWindowParker; QApplication::instance()->installEventFilter(p); }
	const int was = p->on ? 1 : 0;
	p->on = (on != 0);
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (!TestWindowParker::eligible(w) || !w->isVisible()) continue;
		if (p->on) p->park(w);
		else if (w->property("igmtParkedFrom").isValid()) {
			w->move(w->property("igmtParkedFrom").toPoint());
			w->setProperty("igmtParkedFrom", QVariant());
		}
	}
	QApplication::processEvents();
	return was;
}

GMTVTK_API int gmtvtk_window_active_test(const char *name) {
	if (!name || !*name) return -1;
	const QString n = QString::fromUtf8(name);
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (tl->objectName() == n && tl->isVisible())
			return tl->isActiveWindow() ? 1 : 0;
	return -1;
}

// test hook: IS THIS TOP-LEVEL WINDOW OWNED BY ANOTHER WINDOW, in the window system's own sense (Windows:
// GetWindow(GW_OWNER); elsewhere its QWindow's transient parent) — an owned window can never go behind
// its owner. 1 owned, 0 not, -1 no such window.
#ifdef _WIN32
extern "C" __declspec(dllimport) void *__stdcall GetWindow(void *hwnd, unsigned int cmd);   // user32; GW_OWNER = 4
#endif
GMTVTK_API int gmtvtk_window_owned_test(const char *name) {
	if (!name) return -1;
	for (QWidget *tl : QApplication::topLevelWidgets()) {
		if (tl->objectName() != QString::fromUtf8(name) || !tl->isVisible()) continue;
#ifdef _WIN32
		return GetWindow(reinterpret_cast<void *>(tl->winId()), 4u) ? 1 : 0;
#else
		// Qt's portable name for the Windows owner: the transient parent (WM_TRANSIENT_FOR on X11)
		QWindow *w = tl->windowHandle();
		return (w && w->transientParent()) ? 1 : 0;
#endif
	}
	return -1;
}

// test hook: AN X,Y PLOT WINDOW'S PARK STATE. With `close` = 1 its window is first closed as the X button
// closes it (an owned plot parks). Returns bit0 = parked, bit1 = window visible, -1 = no window.
// No xyAlive: the plot lives in gmtvtk.dll, whose registry this twin library does not share — the
// caller passes a handle it knows is open.
GMTVTK_API int gmtvtk_xyplot_park_state_test(void *handle, int close) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!p || !p->win) return -1;
	if (close) {
		p->win->close();
		QApplication::processEvents();
	}
	return (p->parked ? 1 : 0) | (p->win->isVisible() ? 2 : 0);
}

// test hook: PRESS RETURN IN A WIDGET of a visible top-level window, both found by object name, the way
// a keyboard does it (QApplication::sendEvent: an ignored key goes on up to the parents, dialog
// included). 1 = sent, 0 = no such window/widget.
GMTVTK_API int gmtvtk_press_return_test(const char *window, const char *widget) {
	if (!window || !widget) return 0;
	for (QWidget *tl : QApplication::topLevelWidgets()) {
		if (tl->objectName() != QString::fromUtf8(window) || !tl->isVisible()) continue;
		QWidget *w = tl->findChild<QWidget *>(QString::fromUtf8(widget));
		if (!w) return 0;
		w->setFocus();
		QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, "\r");
		QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier, "\r");
		QApplication::sendEvent(w, &press);
		QApplication::sendEvent(w, &release);
		QApplication::processEvents();
		return 1;
	}
	return 0;
}

// test hook: WHERE A .ui's LAYOUTS PUT EVERY WIDGET. Loads the file off screen at its own size and
// writes one line per named widget: "name parent x y w h" (geometry relative to its parent widget),
// the dialog itself first. Used to turn a layout-managed .ui into absolute geometry.
GMTVTK_API int gmtvtk_ui_geometry_dump_test(const char *path, char *out, int cap) {
	if (!path || !out || cap <= 0) return 0;
	out[0] = '\0';
	QUiLoader loader;
	QFile f(QString::fromUtf8(path));
	if (!f.open(QFile::ReadOnly)) return 0;
	QWidget *w = loader.load(&f, nullptr);
	f.close();
	if (!w) return 0;
	w->setAttribute(Qt::WA_DontShowOnScreen);
	w->show();
	QApplication::processEvents(QEventLoop::AllEvents, 50);
	QString s = QString("%1 - 0 0 %2 %3 min %4 %5\n").arg(w->objectName()).arg(w->width()).arg(w->height())
	            .arg(w->minimumSizeHint().width()).arg(w->minimumSizeHint().height());
	for (QWidget *c : w->findChildren<QWidget *>()) {
		const QString n = c->objectName();
		if (n.isEmpty() || n.startsWith("qt_")) continue;
		const QRect g = c->geometry();
		s += QString("%1 %2 %3 %4 %5 %6\n").arg(n, c->parentWidget() ? c->parentWidget()->objectName() : QString("-"))
		     .arg(g.x()).arg(g.y()).arg(g.width()).arg(g.height());
	}
	delete w;
	const QByteArray b = s.toUtf8();
	const int n = std::min<int>(b.size(), cap - 1);
	memcpy(out, b.constData(), n);
	out[n] = '\0';
	return 1;
}

// test hook: PUT THE η(x) FIGURE UP (or take it down), through the Cinema tab's own box — the one
// control that owns it, clicked the way the user clicks it, so nothing here can show a figure the
// dialog would not. Returns 1 when the box was found and set.
GMTVTK_API int gmtvtk_aqua_show_eta_test(void *scene, int on) {
	(void)scene;
	QCheckBox *box = nullptr;
	int n = 0;
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QCheckBox *c = tl->findChild<QCheckBox *>("cinemaProfileCheckBox")) { box = c; ++n; }
	if (!box || n != 1) return 0;
	box->setChecked(on != 0);          // its own toggled handler runs showEtaFigure
	QApplication::processEvents(QEventLoop::AllEvents, 10);
	return 1;
}

// test hook: WHAT THE η(x) FIGURE IS SHOWING RIGHT NOW — its point count, and the sum of its y
// values in `outSum`. It exists so "the track figure FOLLOWED the slice" is a measurement of the
// curve on screen and not a claim about the code: step the transport, read this again, and the
// number must have moved. A figure frozen on an earlier slice (what the `etaHostCurves_` gate did
// to a drawn track) returns the very same sum for ever.
//
// Found the same way as the arrows below: the figure is a child of the render widget, and its
// ProfilePanel is the only one under it, so the shared QApplication's top-level list reaches it
// without this dll needing the other one's registry.
GMTVTK_API int gmtvtk_aqua_eta_curve_test(void *scene, double *outSum, int which) {
	(void)scene;
	const ProfilePanel *panel = nullptr;
	int n = 0;
	// dynamic_cast, not findChildren<EtaFigure*>: EtaFigure carries no Q_OBJECT (it is not moc'd), so
	// Qt has no metaobject to match it by — the type test has to be C++'s own.
	for (QWidget *tl : QApplication::topLevelWidgets())
		for (QWidget *w : tl->findChildren<QWidget *>())
			if (EtaFigure *f = dynamic_cast<EtaFigure *>(w))
				if (f->panel) { panel = f->panel; ++n; }
	if (!panel) return -2;
	if (n != 1)  return -3;
	// `which`: 0 = the curve itself (the slice's profile / the track), 1 = the REFERENCE curve, the
	// benchmark's analytic solution at this slice's model time. Both must move when the slice does.
	const std::vector<double> &y = (which == 1) ? panel->seriesY2() : panel->seriesY();
	double sum = 0.0;
	for (double v : y) sum += v;
	if (outSum) *outSum = sum;
	return (int)y.size();
}


// test hook: HOLD THE SLICE SLIDER'S ARROW DOWN, FOR REAL, AND REPORT HOW FAR IT GOT.
//
// This is the only way to prove the transport actually steps: the defect it exists for lives in Qt's
// own auto-repeat, and no source reading and no Julia-level call can see it. A QToolButton with
// autoRepeat starts its repeat timer in QAbstractButton::mousePressEvent and CANCELS it the moment
// the button is disabled — so a `transportEnable(false)` covering these arrows gave exactly ONE step
// per hold, however long the user held it, and the code looked perfectly reasonable.
//
// `dir` < 0 = the left arrow, otherwise the right. The press and the release are synthetic
// QMouseEvents delivered to the button itself, so Qt's repeat machinery runs exactly as it does under
// a real finger; in between, the event loop is pumped for `ms` milliseconds, which is what lets each
// repeat's slice actually draw. `outSlice` (optional) gets the slider's value at the end. Returns the
// NUMBER OF SLICES the hold advanced — 1 is the defect, >1 is a transport that repeats.
// test hook: TYPE INTO an Aquamoto dialog line edit (by its .ui object name) and finish the edit, as
// a user does — `editingFinished` fires — then hand back the widget's tooltip, i.e. what hovering it
// shows. Found through the shared QApplication like the hook below. Returns 1, -2 no such widget.
GMTVTK_API int gmtvtk_aqua_edit_tip_test(void *scene, const char *objName, const char *text,
                                         char *outTip, int cap) {
	(void)scene;
	QLineEdit *le = nullptr;
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QLineEdit *e = tl->findChild<QLineEdit *>(QString::fromUtf8(objName ? objName : ""))) { le = e; break; }
	if (!le) return -2;
	if (text) { le->setText(QString::fromUtf8(text)); emit le->editingFinished(); }
	QApplication::processEvents();
	const QByteArray tip = le->toolTip().toUtf8();
	if (outTip && cap > 0) { const int n = std::min(cap - 1, (int)tip.size()); memcpy(outTip, tip.constData(), n); outTip[n] = 0; }
	return 1;
}

// test hook: TICK / UNTICK an Aquamoto dialog checkbox by its .ui object name, as a click does
// (`toggled` fires and its handler runs to the end). Returns 1, -2 no such checkbox.
GMTVTK_API int gmtvtk_aqua_check_test(void *scene, const char *objName, int on) {
	(void)scene;
	QCheckBox *cb = nullptr;
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QCheckBox *c = tl->findChild<QCheckBox *>(QString::fromUtf8(objName ? objName : ""))) { cb = c; break; }
	if (!cb) return -2;
	cb->setChecked(on != 0);
	QApplication::processEvents();
	return 1;
}

GMTVTK_API int gmtvtk_aqua_hold_arrow_test(void *scene, int dir, int ms, int *outSlice,
                                           int *outDistinct, int *outDistinctCurve) {
	// THE WIDGETS ARE FOUND THROUGH Qt, NOT THROUGH THE REGISTRY. This hook is compiled into
	// gmtvtk_test.dll, which BORROWS the window built by the production dll (see the test-hook note
	// above gmtvtk_open_empty): `AquamotoWindow::registry()` is a file-static and this dll's copy is
	// empty. Both dlls share the one QApplication, so the dialog's own widgets are reachable by name
	// off the top-level list — `sliceSlider` is the .ui's name for the slice scrollbar, and the two
	// arrows are the QToolButtons beside it, told apart by their arrow type.
	// NO sceneAlive() HERE. This dll keeps its OWN `g_scenes`, and a window built by the production
	// dll is not in it (that is the borrowing this whole test block is built around) — the check
	// rejected every live window. It is not needed either: nothing below touches the Scene, the
	// widgets are found through the shared QApplication.
	(void)scene;
	QScrollBar *slider = nullptr;
	int nFound = 0;
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QScrollBar *sb = tl->findChild<QScrollBar *>("sliceSlider")) { slider = sb; ++nFound; }
	// Distinct codes, so a failing test says WHICH step failed instead of "something": -2 = no
	// Aquamoto dialog is open at all, -3 = more than one is (the hook cannot tell which is meant).
	if (!slider)     return -2;
	if (nFound != 1) return -3;
	QToolButton *btn = nullptr;
	if (QWidget *row = slider->parentWidget())
		for (QToolButton *b : row->findChildren<QToolButton *>())
			if (b->arrowType() == (dir < 0 ? Qt::LeftArrow : Qt::RightArrow)) { btn = b; break; }
	if (!btn) return -4;                             // the arrows are not where they are built
	const int start = slider->value();
	const QPoint c = btn->rect().center();
	const QPointF cf(c);
	QMouseEvent press(QEvent::MouseButtonPress, cf, btn->mapToGlobal(c),
	                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(btn, &press);
	// SAMPLED WHILE THE BUTTON IS STILL DOWN. The question this hook has to answer is not "did the
	// figure catch up once the user let go" — it is whether the analytic curve travels WITH the slice
	// under the finger. So the reference curve's checksum is read at every distinct slice the hold
	// passes through, and `outDistinct` reports how many DIFFERENT ones were seen before the release.
	// 1 means the curve stood still for the whole hold; that is the defect.
	QElapsedTimer t;  t.start();
	std::vector<double> seenRef, seenCurve;
	int lastSlice = start;
	while (t.elapsed() < ms) {
		QApplication::processEvents(QEventLoop::AllEvents, 10);
		if (slider->value() != lastSlice) {
			lastSlice = slider->value();
			// BOTH CURVES, at every slice the hold passes through: the figure's own curve (the track,
			// or the row it follows when no track is drawn) and the analytic reference. Either of them
			// standing still under the finger is the defect, so both are counted.
			double sum = 0.0;
			if (gmtvtk_aqua_eta_curve_test(nullptr, &sum, 1) >= 2) {
				bool fresh = true;
				for (double v : seenRef) if (v == sum) { fresh = false; break; }
				if (fresh) seenRef.push_back(sum);
			}
			double sc = 0.0;
			if (gmtvtk_aqua_eta_curve_test(nullptr, &sc, 0) >= 2) {
				bool fresh = true;
				for (double v : seenCurve) if (v == sc) { fresh = false; break; }
				if (fresh) seenCurve.push_back(sc);
			}
		}
	}
	if (outDistinct)      *outDistinct      = (int)seenRef.size();
	if (outDistinctCurve) *outDistinctCurve = (int)seenCurve.size();
	QMouseEvent rel(QEvent::MouseButtonRelease, cf, btn->mapToGlobal(c),
	                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(btn, &rel);
	QApplication::processEvents(QEventLoop::AllEvents, 10);
	const int end = slider->value();
	if (outSlice) *outSlice = end;
	return std::abs(end - start);
}

// test hook: PRESS (down=1) or RELEASE (down=0) the slice slider's < (dir<0) / > arrow, and return
// at once, WITHOUT pumping anything. The hold hook above runs its own processEvents loop, which the
// app never does: there the outer loop is the Julia Timer's gmtvtk_process_events, whose `inPump`
// guard turns every nested tick during a slice draw into a no-op. A hold measured under the test's
// own loop is therefore a different machine from the one the user holds, and it stayed green while
// the real one stalled. With press and release split, the caller holds by SLEEPING in Julia, so the
// app's own pump drives the repeats exactly as it does under a finger.
// Returns the slider value (>= 0), -2 no Aquamoto dialog, -3 more than one, -4 no such arrow.
GMTVTK_API int gmtvtk_aqua_arrow_press_test(void *scene, int dir, int down) {
	(void)scene;
	QScrollBar *slider = nullptr;
	int nFound = 0;
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QScrollBar *sb = tl->findChild<QScrollBar *>("sliceSlider")) { slider = sb; ++nFound; }
	if (!slider)     return -2;
	if (nFound != 1) return -3;
	QToolButton *btn = nullptr;
	if (QWidget *row = slider->parentWidget())
		for (QToolButton *b : row->findChildren<QToolButton *>())
			if (b->arrowType() == (dir < 0 ? Qt::LeftArrow : Qt::RightArrow)) { btn = b; break; }
	if (!btn) return -4;
	const QPoint c = btn->rect().center();
	QMouseEvent ev(down ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease, QPointF(c),
	               btn->mapToGlobal(c), Qt::LeftButton, down ? Qt::LeftButton : Qt::NoButton,
	               Qt::NoModifier);
	QApplication::sendEvent(btn, &ev);
	return slider->value();
}

// test hook: how many times the window's render window has FINISHED A RENDER since the last reset —
// i.e. how many pictures actually reached the screen. `reset` != 0 zeroes it (installing the observer
// on first use). A slice that is read and pushed but never rendered is invisible to every Julia-side
// count; this is the count of what the user sees. -1 no widget/render window.
// test hook: what the 3-D view really PAINTS while Aquamoto's < / > is held. Every Paint event the
// view widget receives is logged with the slice slider's value at that moment, so "each layer was
// shown in turn" is read from the frames themselves, not from the host's state. mode 1 = start (and
// clear) the log; mode 0 = copy up to `cap` logged slider values into `out`, return how many.
struct PaintLogFilter : QObject {
	QScrollBar *slider = nullptr;
	std::vector<int> log;
	bool eventFilter(QObject *o, QEvent *e) override {
		if (e->type() == QEvent::Paint || e->type() == QEvent::UpdateRequest)
			log.push_back(slider ? slider->value() : -1);
		return QObject::eventFilter(o, e);
	}
};
GMTVTK_API int gmtvtk_paint_log_test(void *scene, int mode, int *out, int cap) {
	static std::map<void *, PaintLogFilter *> filters;
	Scene *s = (Scene*)scene;
	if (!s || !s->widget) return -1;
	PaintLogFilter *&f = filters[s->widget];
	if (!f) {
		f = new PaintLogFilter;
		s->widget->installEventFilter(f);
	}
	if (mode == 1) {
		f->log.clear();
		f->slider = nullptr;
		for (QWidget *tl : QApplication::topLevelWidgets())
			if (QScrollBar *sb = tl->findChild<QScrollBar *>("sliceSlider")) { f->slider = sb; break; }
		return 0;
	}
	const int n = (int)std::min<size_t>(f->log.size(), (size_t)cap);
	for (int i = 0; i < n; ++i) out[i] = f->log[(size_t)i];
	return n;
}

GMTVTK_API int gmtvtk_render_count_test(void *scene, int reset) {
	static std::map<void *, int> counts;
	static std::set<void *> hooked;
	Scene *s = (Scene*)scene;
	if (!s || !s->widget || !s->widget->renderWindow()) return -1;
	vtkRenderWindow *rw = s->widget->renderWindow();
	if (!hooked.count(rw)) {
		hooked.insert(rw);
		vtkNew<vtkCallbackCommand> cb;
		cb->SetClientData(rw);
		cb->SetCallback([](vtkObject *, unsigned long, void *cd, void *) { ++counts[cd]; });
		rw->AddObserver(vtkCommand::EndEvent, cb);
	}
	if (reset) counts[rw] = 0;
	return counts[rw];
}

// test hook: EVERY axes set in the window, not just the active one — the base's and each extra's —
// as "name|shown|onscreen|zlock|z0|z1\n" per set, `onscreen` = its box actor is built and visible and
// z0/z1 = that box's DRAWN Z bounds. A box that pierces a surface is usually NOT the active set's
// (that one is pinned): it is a second raster's own set standing beside it, which every
// active-set-only check is blind to. Returns the number of sets.
GMTVTK_API int gmtvtk_axes_sets_test(void *scene, char *buf, int cap) {
	Scene *s = (Scene*)scene;
	if (!s || !buf || cap <= 0) return -1;
	std::string o;
	int n = 0;
	auto one = [&](const std::string &name, AxesSet &A) {
		const bool on = A.built && A.cube && A.cube->GetVisibility() != 0;
		double b[6] = { 0, 0, 0, 0, 0, 0 };
		if (A.cube) A.cube->GetBounds(b);
		char t[256];
		snprintf(t, sizeof(t), "%s|%d|%d|%d|%.10g|%.10g\n", name.c_str(), A.shown ? 1 : 0, on ? 1 : 0,
		         A.zLock ? 1 : 0, b[4], b[5]);
		o += t;
		++n;
	};
	one(s->surfName, s->baseAxes);
	for (auto &ex : s->extras) one(ex.name, ex.ax);
	// …and every VISIBLE prop in the scene that is not an axes box, as "@class|name|z0|z1": what the
	// boxes must stand below. `name` is the owning extra's, or "base" for the primary's actors.
	if (s->ren) {
		vtkPropCollection *pc = s->ren->GetViewProps();
		pc->InitTraversal();
		while (vtkProp *p = pc->GetNextProp()) {
			vtkProp3D *p3 = vtkProp3D::SafeDownCast(p);
			if (!p3 || !p3->GetVisibility() || vtkCubeAxesActor::SafeDownCast(p)) continue;
			if (vtkBillboardTextActor3D::SafeDownCast(p)) continue;
			std::string who = "?";
			if (p3 == surfProp(s) || p3 == s->drape.Get()) who = "base";
			for (auto &ex : s->extras) if (ex.actor.Get() == p3) who = ex.name;
			double b[6];
			p3->GetBounds(b);
			if (!(std::isfinite(b[4]) && std::isfinite(b[5])) || b[4] > b[5]) continue;
			char t[256];
			snprintf(t, sizeof(t), "@%s|%s|%.10g|%.10g|transl=%d\n", p->GetClassName(), who.c_str(), b[4], b[5],
			         p3->HasTranslucentPolygonalGeometry());
			o += t;
		}
	}
	const int k = std::min(cap - 1, (int)o.size());
	memcpy(buf, o.data(), k);
	buf[k] = 0;
	return n;
}

// test hook: EVERY VISIBLE axes box actually in the renderer, owned or not, one line each:
// "owner|x0|x1|y0|y1|z0|z1" (owner = the set's raster name, or "ORPHAN" when no set holds it).
// Returns how many are visible -- the one-axes-on-screen law says never more than 1.
GMTVTK_API int gmtvtk_cube_axes_onscreen_test(void *scene, char *buf, int cap) {
	Scene *s = (Scene*)scene;
	if (!s || !s->ren || !buf || cap <= 0) return -1;
	std::string o;
	int n = 0;
	vtkRendererCollection *rc = s->widget && s->widget->renderWindow() ? s->widget->renderWindow()->GetRenderers() : nullptr;
	if (!rc) return -1;
	rc->InitTraversal();
	int ri = 0;
	while (vtkRenderer *r = rc->GetNextItem()) {
	vtkPropCollection *pc = r->GetViewProps();
	pc->InitTraversal();
	while (vtkProp *p = pc->GetNextProp()) {
		vtkCubeAxesActor *c = vtkCubeAxesActor::SafeDownCast(p);
		if (!c || !c->GetVisibility()) continue;
		std::string who = "ORPHAN";
		if (s->baseAxes.cube.Get() == c) who = "base:" + s->surfName;
		for (auto &ex : s->extras) if (ex.ax.cube.Get() == c) who = ex.name;
		double b[6]; c->GetBounds(b);
		char t[512];
		snprintf(t, sizeof(t), "ren%d|%s|%.6g|%.6g|%.6g|%.6g|%.6g|%.6g\n", ri, who.c_str(), b[0], b[1], b[2], b[3], b[4], b[5]);
		o += t;
		++n;
	}
	pc->InitTraversal();
	while (vtkProp *p = pc->GetNextProp()) {          // every other visible actor: what else draws lines
		vtkActor *a = vtkActor::SafeDownCast(p);
		if (!a || !a->GetVisibility() || vtkCubeAxesActor::SafeDownCast(p)) continue;
		vtkPolyData *pd = a->GetMapper() ? vtkPolyData::SafeDownCast(a->GetMapper()->GetInput()) : nullptr;
		double b[6]; a->GetBounds(b);
		double c[3]; a->GetProperty()->GetColor(c);
		char t[512];
		snprintf(t, sizeof(t), "  ren%d actor %s pts=%lld lines=%lld polys=%lld verts=%lld rgb=%.2f,%.2f,%.2f b=%.6g/%.6g/%.6g/%.6g/%.6g/%.6g\n",
		         ri, p->GetClassName(), pd ? (long long)pd->GetNumberOfPoints() : -1,
		         pd ? (long long)pd->GetNumberOfLines() : -1, pd ? (long long)pd->GetNumberOfPolys() : -1,
		         pd ? (long long)pd->GetNumberOfVerts() : -1, c[0], c[1], c[2], b[0], b[1], b[2], b[3], b[4], b[5]);
		o += t;
	}
	++ri;
	}
	const int k = std::min(cap - 1, (int)o.size());
	memcpy(buf, o.data(), k);
	buf[k] = 0;
	return n;
}

// test hook: FNV-1a hash of the image extra `name`'s texture bytes, and its W x H x bands. Lets a test
// say two routes to the same picture put the SAME texels on screen. Returns 1, 0 no such texture.
GMTVTK_API int gmtvtk_image_tex_hash_test(void *scene, const char *name, unsigned long long *hash,
                                          int *w, int *h, int *nb) {
	Scene *s = (Scene*)scene;
	if (!s || !hash) return 0;
	vtkTexture *tx = nullptr;
	for (auto &ex : s->extras) if (ex.name == (name ? name : "")) { tx = ex.tex.Get(); break; }
	vtkImageData *im = tx ? vtkImageData::SafeDownCast(tx->GetInput()) : nullptr;
	if (!im || im->GetScalarType() != VTK_UNSIGNED_CHAR) return 0;
	int d[3];
	im->GetDimensions(d);
	const int c = im->GetNumberOfScalarComponents();
	const unsigned char *p = static_cast<const unsigned char *>(im->GetScalarPointer());
	unsigned long long x = 1469598103934665603ULL;
	for (size_t i = 0, n = (size_t)d[0] * d[1] * c; i < n; ++i) { x ^= p[i]; x *= 1099511628211ULL; }
	*hash = x;
	if (w) *w = d[0];
	if (h) *h = d[1];
	if (nb) *nb = c;
	return 1;
}

// test hook: the SCREEN position (physical pixels) of the < (dir<0) / > arrow's centre, after raising
// and activating the Aquamoto dialog — so a test can press it with REAL OS mouse input. A synthetic
// QMouseEvent sent straight to the button bypasses Qt's mouse grab, so a release that the app LOSES
// (a window shown or activated mid-hold takes the grab, the button never hears the release, and its
// auto-repeat runs on for ever) is invisible to it. Returns 1, or <0 as gmtvtk_aqua_arrow_press_test.
GMTVTK_API int gmtvtk_aqua_arrow_screen_test(void *scene, int dir, int *outX, int *outY) {
	(void)scene;
	QScrollBar *slider = nullptr;
	int nFound = 0;
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QScrollBar *sb = tl->findChild<QScrollBar *>("sliceSlider")) { slider = sb; ++nFound; }
	if (!slider)     return -2;
	if (nFound != 1) return -3;
	QToolButton *btn = nullptr;
	if (QWidget *row = slider->parentWidget())
		for (QToolButton *b : row->findChildren<QToolButton *>())
			if (b->arrowType() == (dir < 0 ? Qt::LeftArrow : Qt::RightArrow)) { btn = b; break; }
	if (!btn) return -4;
	QWidget *top = btn->window();
	top->show(); top->raise(); top->activateWindow();
	QApplication::processEvents();
	const QPoint g = btn->mapToGlobal(btn->rect().center());
	const qreal dpr = btn->devicePixelRatioF();
	if (outX) *outX = (int)std::lround(g.x() * dpr);
	if (outY) *outY = (int)std::lround(g.y() * dpr);
	return 1;
}

// test hook: is the arrow `dir` the widget under the OS cursor right now? 1 yes, 0 no (another widget or
// none), <0 no slider/arrow. Qt's own answer, from the cursor where the window system has put it: the
// window-title check only says the cursor is somewhere on Aquamoto, and a window still settling after
// it was brought back on screen puts the arrow elsewhere than gmtvtk_aqua_arrow_screen_test read it.
GMTVTK_API int gmtvtk_aqua_arrow_under_cursor_test(void *scene, int dir) {
	(void)scene;
	QScrollBar *slider = nullptr;
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QScrollBar *sb = tl->findChild<QScrollBar *>("sliceSlider")) slider = sb;
	if (!slider) return -2;
	QToolButton *btn = nullptr;
	if (QWidget *row = slider->parentWidget())
		for (QToolButton *b : row->findChildren<QToolButton *>())
			if (b->arrowType() == (dir < 0 ? Qt::LeftArrow : Qt::RightArrow)) { btn = b; break; }
	if (!btn) return -4;
	QApplication::processEvents();
	return QApplication::widgetAt(QCursor::pos()) == btn ? 1 : 0;
}

// test hook: the arrow's press state as Qt sees it — "down|qtButtons|grabber|activeWindow|popup" in
// `buf`. For telling a LOST RELEASE (down=1 with the OS button up) from anything else.
GMTVTK_API int gmtvtk_aqua_arrow_state_test(void *scene, int dir, char *buf, int cap) {
	(void)scene;
	QScrollBar *slider = nullptr;
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QScrollBar *sb = tl->findChild<QScrollBar *>("sliceSlider")) slider = sb;
	if (!slider || !buf || cap <= 0) return -2;
	QToolButton *btn = nullptr;
	if (QWidget *row = slider->parentWidget())
		for (QToolButton *b : row->findChildren<QToolButton *>())
			if (b->arrowType() == (dir < 0 ? Qt::LeftArrow : Qt::RightArrow)) { btn = b; break; }
	if (!btn) return -4;
	QWidget *g = QWidget::mouseGrabber();
	QWidget *a = QApplication::activeWindow();
	QWidget *p = QApplication::activePopupWidget();
	const QByteArray s = QString("%1|%2|%3|%4|%5")
		.arg(btn->isDown() ? 1 : 0).arg((int)QGuiApplication::mouseButtons())
		.arg(g ? g->metaObject()->className() + QString(":") + g->objectName() + ":" + g->windowTitle() : QString("-"))
		.arg(a ? a->windowTitle() : QString("-"))
		.arg(p ? p->metaObject()->className() : "-").toUtf8();
	const int k = std::min(cap - 1, (int)s.size());
	memcpy(buf, s.constData(), k);
	buf[k] = 0;
	return btn->isDown() ? 1 : 0;
}

// test hook: pin the window's 3-D view widget to w x h pixels (0,0 releases it), so captures taken in
// different runs are the same size and comparable pixel for pixel. Returns 1, 0 no widget.
GMTVTK_API int gmtvtk_view_fixed_size_test(void *scene, int w, int h) {
	Scene *s = (Scene*)scene;
	if (!s || !s->widget) return 0;
	if (w > 0 && h > 0) s->widget->setFixedSize(w, h);
	else { s->widget->setMinimumSize(0, 0); s->widget->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX); }
	QApplication::processEvents();
	return 1;
}

// test hook: the slice slider's current value, no pumping. -2 no Aquamoto dialog.
GMTVTK_API int gmtvtk_aqua_slider_value_test(void *scene) {
	(void)scene;
	for (QWidget *tl : QApplication::topLevelWidgets())
		if (QScrollBar *sb = tl->findChild<QScrollBar *>("sliceSlider")) return sb->value();
	return -2;
}

// test hook: WHAT IS ACTUALLY ON THE TSUNAMI TEXTURE, one side at a time. `side`: 0 = water, 1 =
// land, split by the SAME `aquaLandMask` the composite was painted with and the shading reads —
// never a second opinion about which pixel is which. `out3` gets the mean R, G, B (0..255) of that
// side's texels; the return value is the texel count, 0 when there is no composite to measure.
//
// It exists so "changing the water did not touch the land" is a MEASUREMENT of the pixels, not a
// claim about the code: light one side, read both sides' means, and the untouched one must come back
// bit-identical. Reads the live drape texture, changes nothing.
GMTVTK_API int gmtvtk_aqua_side_rgb_test(void *scene, int side, double *out3) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !out3) return 0;
	const int want = (side == 1) ? 1 : 0;
	double sum[3] = { 0.0, 0.0, 0.0 };
	long n = 0;
	const int nx = s->gnx, ny = s->gny;
	// FLAT-IMAGE MODE: the composited drape texture, split by the pushed mask.
	vtkTexture   *tx = s->drape ? s->drape->GetTexture() : nullptr;
	vtkImageData *id = tx ? vtkImageData::SafeDownCast(tx->GetInput()) : nullptr;
	int dims[3] = { 0, 0, 0 };
	if (id) id->GetDimensions(dims);
	const bool haveMask = (nx > 1 && ny > 1 && (int)s->aquaLandMask.size() == nx * ny &&
	                       id && dims[0] == nx && dims[1] == ny);
	// A PLAIN GRID in flat-image mode has no side split: average the whole texture, so a standalone
	// half-window can be compared with the same half inside the composite, like with like.
	const bool plainTex = (!haveMask && id && dims[0] > 1 && dims[1] > 1 && s->layerImgMode);
	if (haveMask || plainTex) {
		const unsigned char *px = static_cast<const unsigned char*>(id->GetScalarPointer());
		if (!px) return 0;
		const long np = haveMask ? (long)nx * ny : (long)dims[0] * dims[1];
		const int nc = id->GetNumberOfScalarComponents();
		for (long i = 0; i < np; ++i) {
			if (haveMask && (s->aquaLandMask[i] != 0 ? 1 : 0) != want) continue;
			if (nc >= 4 && px[i * nc + 3] == 0) continue;      // fully transparent texel: not shown
			sum[0] += px[i * nc]; sum[1] += px[i * nc + 1]; sum[2] += px[i * nc + 2];
			++n;
		}
	}
	else {
		// 3-D SURFACE MODE: the BAKED per-vertex colours ("hillshade"), split by the same dry/wet test
		// the two colour bars are applied with (`aquaLandColors`) — the surface's own side split, not a
		// second opinion. This is the mode a tsunami window actually opens in, so a per-side test that
		// only knew about the texture measured nothing.
		// THE SURFACE, not whatever else the window holds: the biggest actor carrying a baked
		// "hillshade" array. A flat quad (4 points) also answers to surfActors, and averaging it
		// instead of the grid is how this hook came back with four nodes and a meaningless colour.
		vtkPolyData *best = nullptr;
		vtkIdType bestN = 0;
		for (vtkActor *a : surfActors(s)) {
			vtkPolyDataMapper *m = a ? vtkPolyDataMapper::SafeDownCast(a->GetMapper()) : nullptr;
			if (!m) continue;
			if (m->GetNumberOfInputConnections(0) > 0) m->Update();
			vtkPolyData *p = vtkPolyData::SafeDownCast(m->GetInput());
			// A NaN-grid tile keeps its baked colour PER SQUARE (isPixelCells), every other surface per vertex.
			if (!p || !(isPixelCells(p) ? p->GetCellData() : static_cast<vtkDataSetAttributes*>(p->GetPointData()))
			               ->GetArray("hillshade")) continue;
			if (p->GetNumberOfPoints() > bestN) { bestN = p->GetNumberOfPoints(); best = p; }
		}
		for (int once = 0; best && once == 0; ++once) {
			vtkPolyData *pd = best;
			const bool perCell = isPixelCells(pd);
			std::vector<unsigned char> isLand;
			vtkSmartPointer<vtkUnsignedCharArray> lc = perCell ? nullptr : aquaLandColors(s, pd, isLand);
			// A PLAIN GRID WINDOW (no two-sided layer) has no side split: `side` is ignored and every
			// node counts. That is what makes a standalone half-window directly comparable with the
			// same half inside the composite — the point of the whole measurement. (Per square or per
			// vertex is the same mean: a square's four vertices used to repeat its one colour.)
			const bool split = lc && isLand.size() == (size_t)pd->GetNumberOfPoints();
			vtkUnsignedCharArray *col = vtkUnsignedCharArray::SafeDownCast(
				perCell ? pd->GetCellData()->GetArray("hillshade") : pd->GetPointData()->GetArray("hillshade"));
			const vtkIdType want_n = perCell ? pd->GetNumberOfCells() : pd->GetNumberOfPoints();
			if (!col || col->GetNumberOfTuples() != want_n) continue;
			for (vtkIdType i = 0; i < col->GetNumberOfTuples(); ++i) {
				if (split && (isLand[(size_t)i] != 0 ? 1 : 0) != want) continue;
				sum[0] += col->GetTypedComponent(i, 0);
				sum[1] += col->GetTypedComponent(i, 1);
				sum[2] += col->GetTypedComponent(i, 2);
				++n;
			}
		}
	}
	if (n == 0) return 0;
	out3[0] = sum[0] / n; out3[1] = sum[1] / n; out3[2] = sum[2] / n;
	return (int)n;
}

// test hook: the light a side (or the window, `side < 0`) is actually shading with —
// {useHillshade, hillGrd, ambient, gain, litBake, roughness, metallic}. The external-reflectance
// path consumes only the first four, so two windows that disagree there cannot produce the same
// picture from the same reflectance; this is how that is checked instead of assumed.
GMTVTK_API int gmtvtk_side_light_test(void *scene, int side, double *out7) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !out7) return 0;
	if (side < 0) {
		const LayerShade &lk = s->look;
		out7[0] = lk.useHillshade; out7[1] = lk.hillGrd; out7[2] = lk.hillAmbient;
		out7[3] = lk.hillGain;     out7[4] = lk.litBake; out7[5] = lk.roughness; out7[6] = lk.metallic;
		return 1;
	}
	const AquaSideShade &A = (side == 1) ? s->aquaLandShade : s->aquaWaterShade;
	if (!A.valid) return 0;
	out7[0] = A.useHillshade; out7[1] = A.hillGrd; out7[2] = A.hillAmbient;
	out7[3] = A.hillGain;     out7[4] = A.litBake; out7[5] = A.roughness; out7[6] = A.metallic;
	return 1;
}

// test hook: hand back the window's LAYER TEXTURE, raw. `dims3` gets {width, height, components};
// with `buf` null (or too small) nothing is copied and the needed byte count is returned, so a caller
// sizes its buffer from the same call. This is the picture itself — no window chrome, no screenshot
// scaling — which is what lets two windows be compared pixel for pixel.
GMTVTK_API int gmtvtk_layer_texture_test(void *scene, unsigned char *buf, int cap, int *dims3) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->drape) return 0;
	vtkTexture   *tx = s->drape->GetTexture();
	vtkImageData *id = tx ? vtkImageData::SafeDownCast(tx->GetInput()) : nullptr;
	if (!id) return 0;
	int d[3] = { 0, 0, 0 }; id->GetDimensions(d);
	const int nc = id->GetNumberOfScalarComponents();
	if (d[0] < 2 || d[1] < 2 || nc < 3) return 0;
	if (dims3) { dims3[0] = d[0]; dims3[1] = d[1]; dims3[2] = nc; }
	const int need = d[0] * d[1] * nc;
	if (!buf || cap < need) return need;
	const unsigned char *px = static_cast<const unsigned char*>(id->GetScalarPointer());
	if (!px) return 0;
	std::memcpy(buf, px, (size_t)need);
	return need;
}

// test hook: is the VISIBLE Swipe/Link toolbar button currently enabled? Direct property read, no
// simulated click -- lets a test catch a model/view desync (swipeAct enabled but the on-screen
// tbSwipe button left disabled, or vice versa) that driving only the QAction would never expose.
GMTVTK_API int gmtvtk_swipe_btn_enabled_test(void *scene) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->swipeToolBtn) return -1;
	return s->swipeToolBtn->isEnabled() ? 1 : 0;
}

// test hook: put the toolbar slot in Swipe or Link mode WITHOUT arming it (swipeSetMode) -- the state
// the real dropdown produces on its way to arming, isolated so a test can check availability/icon
// bookkeeping alone. The real dropdown handler is swipeSelectMode = this PLUS the arming click;
// gmtvtk_swipe_select_mode_h wraps that one.
GMTVTK_API void gmtvtk_swipe_set_mode_test(void *scene, int linkMode) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s) return;
	swipeSetMode(s, linkMode != 0);
}

// test hook: what kind of Link is running on this window -- 0 = off, 1 = in-window pair (two rasters
// of this window), 2 = cross-window pair (partner is another open window).
GMTVTK_API int gmtvtk_link_state_test(void *scene) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->linkOn) return 0;
	return s->linkPartnerScene ? 2 : 1;
}

// test hook: simulate a REAL click on the Swipe/Link toolbar button — QAbstractButton::click(), the
// SAME press+release+clicked() sequence Qt performs for an actual mouse click. Verifies the ACTUAL
// signal wiring (tbSwipe -> actSwipe -> swipeToggled/linkToggled), not just calling the internal
// handler directly. Returns the button's checked state afterward, or -1 if it doesn't exist yet.
GMTVTK_API int gmtvtk_swipe_click_test(void *scene) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->swipeToolBtn) return -1;
	s->swipeToolBtn->click();
	return s->swipeToolBtn->isChecked() ? 1 : 0;
}

// test hook: emit the viewport's customContextMenuRequested signal directly at (x,y) WIDGET-LOCAL
// pixel coordinates — the SAME signal Qt delivers for a real right-click (Qt::CustomContextMenu
// policy). Verifies the ACTUAL connected routing lambda (70_window.cpp) -- the Link swallow, the
// rubber-band/polygon-drawing guards, the per-element hit tests.
GMTVTK_API void gmtvtk_right_click_test(void *scene, int x, int y) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->widget) return;
	s->widget->customContextMenuRequested(QPoint(x, y));
}

// test hook: turn Link mode on/off exactly as the real toolbar toggle does (linkToggled,
// 57_swipe.cpp), without needing to click the real checkable button. Returns 1 if Link ended up ON
// (0 if it refused — not enough rasters, or the pair doesn't overlap; check status bar text via
// gmtvtk_objrows_test-style introspection if you need the reason).
GMTVTK_API int gmtvtk_link_toggle_test(void *scene, int on) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->swipeAct) return 0;
	linkToggled(s, s->swipeAct, on != 0);
	return s->linkOn ? 1 : 0;
}

// test hook: Link's press-and-hold peek (linkPeek, 57_swipe.cpp) driven directly — on=1 is "right
// button held", on=0 is "released". Bypasses the event plumbing; gmtvtk_right_button_test below is
// the one that goes through it.
GMTVTK_API void gmtvtk_link_peek_test(void *scene, int on) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s) return;
	linkPeek(s, on != 0);
}

// test hook: deliver a REAL right-button press (press=1) or release (press=0) to the viewport at
// (x,y) WIDGET-LOCAL pixels, exactly as Qt does for a physical click — QApplication::sendEvent runs
// the installed event filters, so this exercises the ACTUAL LinkPeekFilter wiring (and its
// rubber-band / polygon-drawing guards), not just linkPeek called by hand.
GMTVTK_API void gmtvtk_right_button_test(void *scene, int x, int y, int press) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->widget) return;
	const QPointF pos(x, y);
	QMouseEvent ev(press ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease,
	               pos, s->widget->mapToGlobal(pos.toPoint()),
	               Qt::RightButton, press ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(s->widget, &ev);
}

// test hook: read back a window's CURRENT visible world region (sceneVisibleRegion, 10_geometry.cpp)
// as (W,E,S,N) into `out4`. Returns 0 if there is no renderer yet (an unbuilt empty launcher).
// test hook: what colour did the shade bake actually put on the surface at (lon, lat)?
// out5 = { r, g, b, matchedLon, matchedLat } of the nearest SOURCE vertex (true coords, i.e. the
// geometry as it is before any globe/cube transform). Returns 0 when nothing is baked (no
// "hillshade" array = the surface is being lit live by the GPU instead), 1 when it read one.
// Exists because a shading defect on a body has two possible homes — a wrong BAKE or a wrong LIGHT —
// and they are indistinguishable by eye. This says which: if two points on opposite faces over
// comparable terrain come back with very different brightness, the bake is face-dependent and the
// lights are innocent.
GMTVTK_API int gmtvtk_probe_shade_test(void *scene, double lon, double lat, double *out5) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !out5) return 0;
	std::vector<vtkActor*> acts = surfActors(s);
	double best = 1e300;  int got = 0;
	for (vtkActor *a : acts) {
		if (!a) continue;
		vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(a->GetMapper());
		if (!m) continue;
		vtkPolyData *pd = nullptr;
		auto hk = s->globeHooks.find(a);
		if (hk != s->globeHooks.end() && hk->second.filt) {
			if (vtkAlgorithm *up = hk->second.filt->GetInputAlgorithm()) up->Update();
			pd = vtkPolyData::SafeDownCast(hk->second.filt->GetInput());
		}
		if (!pd) { if (m->GetNumberOfInputConnections(0) > 0) m->Update();
		           pd = vtkPolyData::SafeDownCast(m->GetInput()); }
		if (!pd || !pd->GetPoints()) continue;
		// A NaN-grid tile is coloured PER SQUARE (isPixelCells): its baked colour is a cell array and a
		// square stands at its centre. Otherwise per vertex, as before.
		const bool perCell = isPixelCells(pd);
		vtkDataArray *col = perCell ? pd->GetCellData()->GetArray("hillshade")
		                            : pd->GetPointData()->GetArray("hillshade");
		if (!col) continue;
		vtkPoints *P = pd->GetPoints();
		const vtkIdType n = perCell ? pd->GetNumberOfCells() : P->GetNumberOfPoints();
		const double gx = (s->xfac != 0.0) ? s->xfac : 1.0;
		vtkNew<vtkIdList> cids;
		for (vtkIdType i = 0; i < n; ++i) {
			double p[3] = { 0.0, 0.0, 0.0 };
			if (perCell) {
				pd->GetCellPoints(i, cids);
				const vtkIdType k = cids->GetNumberOfIds();
				for (vtkIdType q = 0; q < k; ++q) { double c[3]; P->GetPoint(cids->GetId(q), c); p[0] += c[0]; p[1] += c[1]; }
				if (k) { p[0] /= k; p[1] /= k; }
			}
			else P->GetPoint(i, p);
			const double dl = p[0] / gx - lon, dt = p[1] - lat;
			const double d2 = dl*dl + dt*dt;
			if (d2 < best) {
				best = d2;
				double c[3];  col->GetTuple(i, c);
				out5[0] = c[0]; out5[1] = c[1]; out5[2] = c[2];
				out5[3] = p[0] / gx; out5[4] = p[1];
				got = 1;
			}
		}
	}
	return got;
}

GMTVTK_API int gmtvtk_visible_region_test(void *scene, double *out4) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !out4) return 0;
	double W, E, S, N;
	if (!sceneVisibleRegion(s, W, E, S, N)) return 0;
	out4[0] = W; out4[1] = E; out4[2] = S; out4[3] = N;
	return 1;
}

// test hook: THE GRID MESH'S NaN CONTRACT, measured on what makeGridTile really builds. `z` is a BCB
// buffer (column-major, south-first: z[i*ny + j]); the whole grid is meshed as ONE tile at `step`,
// with the builder's own holeRim / pixelCells switches. Nothing is inferred from the code -- every
// number is counted off the returned polydata:
//   out[0] cells                      out[1] points
//   out[2] cells with a NaN scalar at any of their points
//   out[3] cells whose centroid's nearest node is NaN  (a square/cell standing ON a NaN)
//   out[4] cell points whose scalar is not the value of THEIR OWN node (an invented value)
//   out[5] real SAMPLED nodes (step grid) that no cell centroid falls nearest to (pixelCells only)
// Returns 1, or 0 on bad input.
GMTVTK_API int gmtvtk_tile_mesh_test(const float *z, int nx, int ny, int step, int holeRim,
                                     int pixelCells, double *out) {
	if (!z || nx < 2 || ny < 2 || !out) return 0;
	const double x0 = 0.0, dx = 1.0, y0 = 0.0, dy = 1.0;
	float zmin = std::numeric_limits<float>::max();
	for (vtkIdType k = 0; k < (vtkIdType)nx * ny; ++k) if (!std::isnan(z[k]) && z[k] < zmin) zmin = z[k];
	vtkSmartPointer<vtkPolyData> pd = makeGridTile(z, nx, ny, 0, nx - 1, 0, ny - 1, x0, dx, y0, dy,
	                                               (double)zmin, step, holeRim != 0, pixelCells != 0);
	if (!pd) return 0;
	auto Zn = [&](int i, int j) -> float {
		i = i < 0 ? 0 : (i > nx - 1 ? nx - 1 : i);  j = j < 0 ? 0 : (j > ny - 1 ? ny - 1 : j);
		return z[(vtkIdType)i * ny + j];
	};
	vtkDataArray *sc = pd->GetPointData()->GetScalars();
	// A NaN-grid tile carries its value PER SQUARE (cell scalars, corners shared -- makeGridTile's
	// pixelCells branch). Every vertex of a square then "carries" the square's own value: the same
	// contract as when each square owned four vertices repeating it, read where it now lives.
	vtkDataArray *csc = pd->GetCellData() ? pd->GetCellData()->GetScalars() : nullptr;
	vtkCellArray *polys = pd->GetPolys();
	double nCells = 0, nNaNCell = 0, nOnNaN = 0, nInvented = 0;
	std::vector<char> covered((size_t)nx * ny, 0);
	vtkNew<vtkIdList> ids;
	vtkIdType cid = -1;
	polys->InitTraversal();
	while (polys->GetNextCell(ids)) {
		++nCells;  ++cid;
		double cx = 0.0, cy = 0.0; bool hasNaN = false;
		const vtkIdType np = ids->GetNumberOfIds();
		auto valAt = [&](vtkIdType k) -> double {
			if (csc && !sc) return csc->GetTuple1(cid);
			return sc ? sc->GetTuple1(ids->GetId(k)) : 0.0;
		};
		for (vtkIdType k = 0; k < np; ++k) {
			double p[3]; pd->GetPoint(ids->GetId(k), p);
			cx += p[0]; cy += p[1];
			const double v = valAt(k);
			if (std::isnan(v)) hasNaN = true;
			if (!pixelCells) {
				// corner mesh: a point sits ON a node, and must carry that node's own value
				const int pi = (int)std::lround((p[0] - x0) / dx), pj = (int)std::lround((p[1] - y0) / dy);
				const float own = Zn(pi, pj);
				if (!(std::isnan(own) ? std::isnan(v) : std::fabs(v - own) <= 1e-5 * (1.0 + std::fabs(own))))
					++nInvented;
			}
		}
		if (hasNaN) ++nNaNCell;
		cx /= (double)np; cy /= (double)np;
		// a square is centred on its node only at step 1; at a coarse step the node is its lower-left
		// quarter, so the owning node is the sampled one the square STARTS at
		int ci, cj;
		if (pixelCells) {
			double b[6];                          // bounds of this cell
			b[0] = b[2] = 1e300; b[1] = b[3] = -1e300;
			for (vtkIdType k = 0; k < np; ++k) {
				double p[3]; pd->GetPoint(ids->GetId(k), p);
				b[0] = std::min(b[0], p[0]); b[1] = std::max(b[1], p[0]);
				b[2] = std::min(b[2], p[1]); b[3] = std::max(b[3], p[1]);
			}
			ci = (int)std::lround(b[0] + 0.5);  cj = (int)std::lround(b[2] + 0.5);
			const float own = Zn(ci, cj);
			for (vtkIdType k = 0; k < np; ++k) {
				const double v = valAt(k);
				if (!(std::fabs(v - own) <= 1e-5 * (1.0 + std::fabs(own)))) { ++nInvented; break; }
			}
		}
		else {
			ci = (int)std::lround(cx);  cj = (int)std::lround(cy);
		}
		if (std::isnan(Zn(ci, cj)) && pixelCells) ++nOnNaN;
		if (!pixelCells) {
			// a corner-mesh cell stands on a NaN when ANY of its corner nodes is NaN and it still exists
			// with a finite-looking value there -- already counted in nInvented; here count cells whose
			// every corner node is NaN (nothing real under it at all)
			bool anyReal = false;
			for (vtkIdType k = 0; k < np; ++k) {
				double p[3]; pd->GetPoint(ids->GetId(k), p);
				if (!std::isnan(Zn((int)std::lround(p[0]), (int)std::lround(p[1])))) anyReal = true;
			}
			if (!anyReal) ++nOnNaN;
		}
		if (ci >= 0 && ci < nx && cj >= 0 && cj < ny) covered[(size_t)ci * ny + cj] = 1;
	}
	double nMissed = 0;
	if (pixelCells) {
		for (int i = 0; i < nx; i += step)
			for (int j = 0; j < ny; j += step)
				if (!std::isnan(Zn(i, j)) && !covered[(size_t)i * ny + j]) ++nMissed;
		// the grid's last row/column are nodes of their own even off the step lattice
		for (int j = 0; j < ny; j += step)
			if ((nx - 1) % step && !std::isnan(Zn(nx - 1, j)) && !covered[(size_t)(nx - 1) * ny + j]) ++nMissed;
		for (int i = 0; i < nx; i += step)
			if ((ny - 1) % step && !std::isnan(Zn(i, ny - 1)) && !covered[(size_t)i * ny + ny - 1]) ++nMissed;
	}
	out[0] = nCells; out[1] = (double)pd->GetNumberOfPoints(); out[2] = nNaNCell;
	out[3] = nOnNaN; out[4] = nInvented; out[5] = nMissed;
	return 1;
}

// A rubber-band box over window `handle`'s point cloud, as Shift+left-drag ends one: the cloud points
// inside the display rectangle (fractions of the view, 0..1) are TOGGLED in the selection by the same
// rbAreaPick the mouse uses. The selection's size after it.
GMTVTK_API int gmtvtk_cloud_select_box_test(void *handle, double fx0, double fy0, double fx1, double fy1) {
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->ren || !s->cloudPD)
		return -1;
	const int *sz = s->ren->GetSize();
	std::vector<vtkIdType> hit;
	rbAreaPick(s, int(fx0 * sz[0]), int(fy0 * sz[1]), int(fx1 * sz[0]), int(fy1 * sz[1]), hit);
	for (vtkIdType id : hit) {
		auto it = s->rbSel.find(id);
		if (it == s->rbSel.end()) s->rbSel.insert(id);
		else                      s->rbSel.erase(it);
	}
	return int(s->rbSel.size());
}

// Open the Axes properties of the window's BASE raster, as its Axes row's label click does, on tab
// `tab` (0 Frame ... 6 Fonts). Returns the dialog's tab count, 0 when it did not open.
GMTVTK_API int gmtvtk_axesprops_open_test(void *scene, int tab) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s) return 0;
	axesPropsOpen(s, &s->baseAxes);
	for (AxesPropsDialog *p : g_axesProps)
		if (p->s == s && p->owner == kAxesOwnerBase) {
			auto *t = p->dlg->findChild<QTabWidget *>("tabs");
			if (!t) return 0;
			t->setCurrentIndex(tab);
			QApplication::processEvents();
			return t->count();
		}
	return 0;
}

// In the open base-axes dialog: put `value` in the field `key` ("KEY" or "KEY.part"), CLICK Apply,
// and read the base set's actors back: out[0] = first X annotation's font size, out[1] = tick pen
// width (px), out[2] = X frame-line width (px). 1 = done, 0 = no dialog / no such field.
GMTVTK_API int gmtvtk_axesprops_apply_test(void *scene, const char *key, const char *value, double *out) {
	Scene *s = static_cast<Scene*>(scene);
	for (AxesPropsDialog *p : g_axesProps)
		if (p->s == s && p->owner == kAxesOwnerBase) {
			QWidget *w = p->field(QString::fromUtf8(key ? key : ""));
			auto *ap = p->dlg->findChild<QPushButton *>("btnApply");
			if (!w || !ap || !out) return 0;
			axpSet(w, QString::fromUtf8(value ? value : ""));
			ap->click();
			QApplication::processEvents();
			const AxesSet &A = s->baseAxes;
			out[0] = (!A.xlab.empty() && A.xlab[0]) ? A.xlab[0]->GetTextProperty()->GetFontSize() : -1;
			out[1] = A.ticks ? A.ticks->GetProperty()->GetLineWidth() : -1;
			out[2] = A.cube ? A.cube->GetXAxesLinesProperty()->GetLineWidth() : -1;
			return 1;
		}
	return 0;
}

// What the base set draws now: out[0..5] = visible X numbers, visible Y numbers, grid-line cells,
// frame-line cells, tick cells (grid/frame -1 when their actor is hidden or absent), axis names shown.
GMTVTK_API int gmtvtk_axesprops_counts_test(void *scene, double *out) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !out || !s->widget) return 0;
	s->widget->renderWindow()->Render();
	const AxesSet &A = s->baseAxes;
	auto shown = [](const std::vector<vtkSmartPointer<vtkBillboardTextActor3D>> &pool) {
		int n = 0;
		for (const auto &t : pool) if (t && t->GetVisibility()) n++;
		return double(n);
	};
	out[0] = shown(A.xlab);
	out[1] = shown(A.ylab);
	out[2] = (A.grid && A.grid->GetVisibility() && A.gridPD) ? double(A.gridPD->GetNumberOfLines()) : -1;
	out[3] = (A.frame && A.frame->GetVisibility() && A.framePD) ? double(A.framePD->GetNumberOfLines()) : -1;
	out[4] = A.tickPD ? double(A.tickPD->GetNumberOfLines()) : -1;
	out[5] = double((A.title[0] && A.title[0]->GetVisibility() ? 1 : 0) + (A.title[1] && A.title[1]->GetVisibility() ? 1 : 0));
	return 1;
}

// The open base-axes dialog's enabled tabs as bits (bit i = tab i enabled), plus bit 15 = the
// "Vertical" side combo enabled. -1 when no such dialog is open.
GMTVTK_API int gmtvtk_axesprops_tabmask_test(void *scene) {
	Scene *s = static_cast<Scene*>(scene);
	for (AxesPropsDialog *p : g_axesProps)
		if (p->s == s && p->owner == kAxesOwnerBase) {
			auto *t = p->dlg->findChild<QTabWidget *>("tabs");
			auto *z = p->dlg->findChild<QComboBox *>("cmbSideZ");
			if (!t || !z) return -1;
			int m = 0;
			for (int i = 0; i < t->count() && i < 15; i++)
				if (t->isTabEnabled(i)) m |= 1 << i;
			if (z->isEnabled()) m |= 1 << 15;
			return m;
		}
	return -1;
}

// Grab the first visible top-level window whose title contains `title` to a PNG (docs screenshots of
// tool dialogs, e.g. "NSWING"). 1 = saved, 0 = no such window or the save failed.
// Press the Workspace dock's fold bar (the same mousePressEvent a click runs, away from its glyphs).
// Returns the dock's width afterwards, negated when the dock is now folded; 0 = no Workspace dock, or
// a hidden one (then nothing is pressed).
GMTVTK_API int gmtvtk_workspace_fold_test(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s || !s->win) return 0;          // (not sceneAlive: that registry is the production dll's)
	QDockWidget *dock = s->win->findChild<QDockWidget*>(kWsDockName);
	// (a plain QWidget here: the bar's C++ type belongs to the production dll, not to this test twin)
	QWidget *bar = dock ? dock->titleBarWidget() : nullptr;
	if (!bar || !dock->widget() || dock->isHidden()) return 0;
	QMouseEvent press(QEvent::MouseButtonPress, QPointF(3, 3), QPointF(bar->mapToGlobal(QPoint(3, 3))),
	                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(bar, &press);
	QApplication::processEvents();
	return dock->widget()->isVisible() ? dock->width() : -dock->width();
}

// The widths the Workspace panel's room-making is judged by: the display area (central widget) and the
// window. 1 = filled, 0 = no window.
GMTVTK_API int gmtvtk_window_widths_test(void *handle, int *central, int *window) {
	Scene *s = static_cast<Scene*>(handle);
	if (!s || !s->win || !s->win->centralWidget() || !central || !window) return 0;
	QApplication::processEvents();
	*central = s->win->centralWidget()->width();
	*window  = s->win->width();
	return 1;
}

// Count the display area's (central widget's) Resize and Paint events -- a blink is the display
// resized / painted at an in-between size. start = 1: begin counting (from 0); start = 0: return the
// counts so far in `resizes` / `paints`. 1 = done, 0 = no window.
struct PaintCounter : QObject {
	int resizes = 0, paints = 0;
	using QObject::QObject;
	bool eventFilter(QObject *, QEvent *e) override {
		if (e->type() == QEvent::Resize) ++resizes;
		else if (e->type() == QEvent::Paint || e->type() == QEvent::UpdateRequest) ++paints;
		return false;
	}
};
GMTVTK_API int gmtvtk_paint_count_test(void *handle, int start, int *resizes, int *paints) {
	Scene *s = static_cast<Scene*>(handle);
	QWidget *c = (s && s->win) ? s->win->centralWidget() : nullptr;
	if (!c) return 0;
	auto *pc = static_cast<PaintCounter*>(c->findChild<QObject*>("igPaintCounter", Qt::FindDirectChildrenOnly));
	if (start) {
		if (!pc) {
			pc = new PaintCounter(c);
			pc->setObjectName("igPaintCounter");
			c->installEventFilter(pc);
		}
		pc->resizes = pc->paints = 0;
		return 1;
	}
	QApplication::processEvents();
	if (!pc || !resizes || !paints) return 0;
	*resizes = pc->resizes;
	*paints  = pc->paints;
	return 1;
}

// The table dialog's "Plot X,Y", by the real gestures: a mouse press on column `colA`'s header, then a
// Ctrl+press on `colB`'s (0 = none), then a click on the button. Columns count as the table shows them
// ("#" is 0). 1 = pressed, -1 = the button was disabled, 0 = no such table.
GMTVTK_API int gmtvtk_table_plot_test(const char *title, int colA, int colB) {
	if (!title) return 0;
	const QString want = QString::fromUtf8(title);
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (!w->isVisible() || !w->windowTitle().contains(want, Qt::CaseInsensitive)) continue;
		auto *tbl = w->findChild<QTableView*>();
		QPushButton *btn = nullptr;
		for (QPushButton *b : w->findChildren<QPushButton*>()) if (b->text() == "Plot X,Y") btn = b;
		if (!tbl || !btn) return 0;
		QHeaderView *hh = tbl->horizontalHeader();
		auto press = [hh](int col, Qt::KeyboardModifiers mod) {
			const QPointF p(hh->sectionViewportPosition(col) + hh->sectionSize(col) / 2.0, hh->height() / 2.0);
			const QPointF g(hh->viewport()->mapToGlobal(p.toPoint()));
			QMouseEvent dn(QEvent::MouseButtonPress, p, g, Qt::LeftButton, Qt::LeftButton, mod);
			QMouseEvent up(QEvent::MouseButtonRelease, p, g, Qt::LeftButton, Qt::NoButton, mod);
			QApplication::sendEvent(hh->viewport(), &dn);
			QApplication::sendEvent(hh->viewport(), &up);
		};
		press(colA, Qt::NoModifier);
		if (colB > 0) press(colB, Qt::ControlModifier);
		QApplication::processEvents();
		if (!btn->isEnabled()) return -1;
		btn->click();
		QApplication::processEvents();
		return 1;
	}
	return 0;
}

// Width of the first visible top-level window whose title contains `title`; 0 = none.
GMTVTK_API int gmtvtk_toplevel_width_test(const char *title) {
	if (!title) return 0;
	const QString want = QString::fromUtf8(title);
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w->isVisible() && w->windowTitle().contains(want, Qt::CaseInsensitive)) return w->width();
	return 0;
}

GMTVTK_API int gmtvtk_toplevel_grab_test(const char *title, const char *path) {
	if (!title || !path) return 0;
	const QString want = QString::fromUtf8(title);
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w->isVisible() && w->windowTitle().contains(want, Qt::CaseInsensitive))
			return w->grab().save(QString::fromUtf8(path), "PNG") ? 1 : 0;
	return 0;
}

// Drive one widget of a visible top-level window (docs screenshots of filled-in tool dialogs).
// `what`: 0 = setText on the QLineEdit `objName`, 1 = click the button `objName`, 2 = check the
// radio/check button `objName`, 3 = resize the window itself to `text` = "w,h" (objName unused).
// 1 = done, 0 = no such window/widget.
// test hook: the current text of combo `objName` in the visible top-level window whose title contains
// `title`, and the window's x on screen in out2[0] (the left edge), its width in out2[1]. Returns 1.
GMTVTK_API int gmtvtk_toplevel_combo_text_test(const char *title, const char *objName, char *out, int cap, int *out2) {
	if (!title || !objName || !out || cap <= 0) return 0;
	const QString want = QString::fromUtf8(title);
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (!w->isVisible() || !w->windowTitle().contains(want, Qt::CaseInsensitive)) continue;
		auto *c = w->findChild<QComboBox *>(QString::fromUtf8(objName));
		const QByteArray t = c ? c->currentText().toUtf8() : QByteArray();
		const int n = std::min((int)t.size(), cap - 1);
		memcpy(out, t.constData(), n);
		out[n] = 0;
		if (out2) { out2[0] = w->x(); out2[1] = w->width(); }
		return 1;
	}
	return 0;
}

GMTVTK_API int gmtvtk_toplevel_widget_test(const char *title, const char *objName, int what, const char *text) {
	if (!title || !objName) return 0;
	const QString want = QString::fromUtf8(title);
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (!w->isVisible() || !w->windowTitle().contains(want, Qt::CaseInsensitive)) continue;
		if (what == 3) {
			const QStringList wh = QString::fromUtf8(text ? text : "").split(',');
			if (wh.size() != 2) return 0;
			w->resize(wh[0].toInt(), wh[1].toInt());
		}
		else if (what == 0) {
			auto *e = w->findChild<QLineEdit *>(QString::fromUtf8(objName));
			if (!e) return 0;
			e->setText(QString::fromUtf8(text ? text : ""));
		}
		else {
			auto *b = w->findChild<QAbstractButton *>(QString::fromUtf8(objName));
			if (!b) return 0;
			if (what == 1) b->click();
			else           b->setChecked(true);
		}
		QApplication::processEvents();
		return 1;
	}
	return 0;
}

// test hook (docs screenshots): pick the item of QComboBox `objName` of a visible top-level window whose
// text CONTAINS `text` (case-insensitive) — setCurrentIndex, so its currentIndexChanged handlers run as
// on a user's pick. 1 = done, 0 = no such window/combo/item.
GMTVTK_API int gmtvtk_toplevel_combo_test(const char *title, const char *objName, const char *text) {
	if (!title || !objName || !text) return 0;
	const QString want = QString::fromUtf8(title), item = QString::fromUtf8(text);
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (!w->isVisible() || !w->windowTitle().contains(want, Qt::CaseInsensitive)) continue;
		auto *cb = w->findChild<QComboBox *>(QString::fromUtf8(objName));
		if (!cb) return 0;
		for (int i = 0; i < cb->count(); ++i)
			if (cb->itemText(i).contains(item, Qt::CaseInsensitive)) {
				cb->setCurrentIndex(i);
				QApplication::processEvents();
				return 1;
			}
		return 0;
	}
	return 0;
}

// test hook (docs screenshots): EXPAND the Scene Objects group(s) whose label contains `label` — the
// tree item opened, and remembered in objExpanded as a user's click on its arrow is, so the rebuilds
// that follow keep it open. Returns how many groups were opened.
GMTVTK_API int gmtvtk_objgroup_expand_test(void *scene, const char *label) {
	Scene *s = (Scene*)scene;
	if (!s || !label) return 0;
	testBorrowScene(s);
	if (!sceneAlive(s) || !s->objPanel) return 0;
	QTreeWidget *tree = s->objPanel->findChild<QTreeWidget*>();
	if (!tree) return 0;
	const QString want = QString::fromUtf8(label);
	int n = 0;
	for (int i = 0; i < tree->topLevelItemCount(); ++i) {
		QTreeWidgetItem *it = tree->topLevelItem(i);
		const QString key = it->data(0, Qt::UserRole).toString();
		if (!key.contains(want, Qt::CaseInsensitive)) continue;
		s->objExpanded.insert(key.toStdString());
		it->setExpanded(true);
		++n;
	}
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	return n;
}

// test hook: THE CRS SELECTOR, DRIVEN LIKE A USER. Opens it (preselecting `initial`), and once it is on
// screen: types `filter`, ticks "Hide deprecated" when asked, clicks the row whose Authority ID is `pick`
// and then OK -- both with real mouse presses -- after first squeezing the dialog to 560x480 to see
// that everything still fits. `out` gets what the dialog returned. Bits of the result:
//   1 dialog visible and active   2 no taller than the screen   4 after the squeeze every pane is
//   inside the dialog and none collapsed   8 the picked row was visible after the filter
//   16 the preselected row was current at open   32 the details pane names the picked system
//   64 the dialog returned the picked ID
static void crsTestClick(QWidget *w, QPoint at) {
	const QPointF p(at);
	QMouseEvent press(QEvent::MouseButtonPress, p, w->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QMouseEvent release(QEvent::MouseButtonRelease, p, w->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(w, &press);
	QApplication::sendEvent(w, &release);
	QApplication::processEvents();
}
GMTVTK_API int gmtvtk_crs_select_test(const char *initial, const char *filter, const char *pick,
                                      int hideDep, char *out, int cap) {
	if (out && cap > 0) out[0] = '\0';
	ensureApp();
	int flags = 0;
	const QString want = QString::fromUtf8(pick ? pick : "");
	const QString pre = QString::fromUtf8(initial ? initial : "");
	const QVariant userRecent = igmtSettings().value("crs/recent");   // a test never edits the user's list
	QString chosen;
	struct Restore {
		QVariant v;
		~Restore() { if (v.isValid()) igmtSettings().setValue("crs/recent", v); else igmtSettings().remove("crs/recent"); }
	} restore{userRecent};
	crsSelectDialog(nullptr, pre, chosen, [&](QDialog *d) {
		d->raise();
		d->activateWindow();
		QApplication::processEvents();
		if (d->isVisible() && d->isActiveWindow()) flags |= 1;
		if (const QScreen *scr = d->screen())
			if (d->frameGeometry().height() <= scr->availableGeometry().height()) flags |= 2;
		auto *tree = d->findChild<QTreeWidget *>("crsTree");
		if (!pre.isEmpty() && tree->currentItem() && tree->currentItem()->text(1).compare(pre, Qt::CaseInsensitive) == 0)
			flags |= 16;
		d->resize(560, 480);
		QApplication::processEvents();
		bool fits = true;
		for (const char *n : {"filterEdit", "recentTree", "crsTree", "infoText", "mapFrame", "buttonBox"}) {
			QWidget *c = d->findChild<QWidget *>(n);
			if (!c || c->geometry().bottom() > d->height() || c->geometry().right() > d->width() || c->height() < 20)
				fits = false;
		}
		if (fits) flags |= 4;
		d->resize(780, 860);
		QApplication::processEvents();
		d->findChild<QLineEdit *>("filterEdit")->setText(QString::fromUtf8(filter ? filter : ""));
		if (hideDep) crsTestClick(d->findChild<QCheckBox *>("hideDeprecated"), QPoint(8, 11));
		QTreeWidgetItem *hit = nullptr;
		std::function<void(QTreeWidgetItem *)> find = [&](QTreeWidgetItem *g) {
			for (int c = 0; c < g->childCount() && !hit; c++) {
				QTreeWidgetItem *ch = g->child(c);
				if (ch->text(1) == want && !ch->isHidden()) hit = ch;
				else find(ch);
			}
		};
		// The catalogue rows arrive asynchronously: keep the event loop running and look again until the
		// wanted row is there (10 s budget), instead of one look that fails under the parallel suite's load.
		const auto t0 = std::chrono::steady_clock::now();
		for (;;) {
			for (int t = 0; t < tree->topLevelItemCount() && !hit; t++)
				if (!tree->topLevelItem(t)->isHidden()) find(tree->topLevelItem(t));
			if (hit || std::chrono::steady_clock::now() - t0 > std::chrono::seconds(10)) break;
			QApplication::processEvents(QEventLoop::AllEvents, 25);
		}
		if (hit) {
			flags |= 8;
			tree->scrollToItem(hit);
			QApplication::processEvents();
			crsTestClick(tree->viewport(), tree->visualItemRect(hit).center());
			if (d->findChild<QTextBrowser *>("infoText")->toPlainText().contains(hit->text(0))) flags |= 32;
		}
		QPushButton *ok = d->findChild<QDialogButtonBox *>("buttonBox")->button(QDialogButtonBox::Ok);
		if (ok->isEnabled()) crsTestClick(ok, ok->rect().center());
		else d->reject();
	});
	if (!want.isEmpty() && chosen == want) flags |= 64;
	const QByteArray b = chosen.toUtf8();
	if (out && cap > b.size()) { memcpy(out, b.constData(), b.size()); out[b.size()] = '\0'; }
	return flags;
}

// test hook: THE SELECTOR FROM TOOLS > PROJECT, the user's own path. Picks Tools > Project... in the
// window of `handle`, clicks the "Select CRS..." button with the mouse, and in the selector that comes
// up types `filter`, clicks the row `pick` and OK. `out` gets the Destination box afterwards. Bits:
//   1 the Project dialog is on screen   2 its CRS button (push_crs) is visible, inside the dialog
//   4 the button brought the selector up   8 the Destination box holds `pick`
//   16 the Projections combo shows the picked system
GMTVTK_API int gmtvtk_project_crs_test(void *handle, const char *filter, const char *pick, char *out, int cap) {
	if (out && cap > 0) out[0] = '\0';
	int flags = 0;
	const QString want = QString::fromUtf8(pick ? pick : "");
	const QVariant userRecent = igmtSettings().value("crs/recent");
	struct Restore {
		QVariant v;
		~Restore() { if (v.isValid()) igmtSettings().setValue("crs/recent", v); else igmtSettings().remove("crs/recent"); }
	} restore{userRecent};
	if (gmtvtk_menu_trigger_test(handle, "Tools/Project") < 2) return 0;
	QDialog *pd = nullptr;
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w->isVisible() && w->objectName() == "ProjectDialog") pd = qobject_cast<QDialog *>(w);
	if (!pd) return 0;
	flags |= 1;
	QPushButton *sel = pd->findChild<QPushButton *>("push_crs");     // the .ui's own button
	if (!sel || !sel->isVisible() || !pd->rect().contains(sel->geometry())) { pd->close(); return flags; }
	flags |= 2;
	// The selector is modal: drive it from a timer that fires inside its exec().
	auto tries = std::make_shared<int>(0);
	auto alive = std::make_shared<bool>(true);     // a timer outliving this call must not touch its stack
	auto step = std::make_shared<std::function<void()>>();
	*step = [&, tries, step, alive]() {
		if (!*alive) return;
		QDialog *d = nullptr;
		for (QWidget *w : QApplication::topLevelWidgets())
			if (w->isVisible() && w->objectName() == "CrsSelect") d = qobject_cast<QDialog *>(w);
		if (!d) {
			if (++*tries < 400) QTimer::singleShot(25, *step);
			return;
		}
		flags |= 4;
		auto *tree = d->findChild<QTreeWidget *>("crsTree");
		d->findChild<QLineEdit *>("filterEdit")->setText(QString::fromUtf8(filter ? filter : ""));
		QTreeWidgetItem *hit = nullptr;
		std::function<void(QTreeWidgetItem *)> find = [&](QTreeWidgetItem *g) {
			for (int c = 0; c < g->childCount() && !hit; c++) {
				QTreeWidgetItem *ch = g->child(c);
				if (ch->text(1) == want && !ch->isHidden()) hit = ch;
				else find(ch);
			}
		};
		for (int t = 0; t < tree->topLevelItemCount() && !hit; t++)
			if (!tree->topLevelItem(t)->isHidden()) find(tree->topLevelItem(t));
		// The catalogue rows arrive asynchronously (two-phase protocol): under load the wanted row may
		// not be in the tree yet. Wait for it (same 10 s budget as the dialog's own appearance) instead
		// of giving up on the first look, which is what failed only in the parallel suite.
		if (!hit && ++*tries < 400) { QTimer::singleShot(25, *step); return; }
		if (hit) {
			tree->scrollToItem(hit);
			QApplication::processEvents();
			crsTestClick(tree->viewport(), tree->visualItemRect(hit).center());
		}
		QPushButton *ok = d->findChild<QDialogButtonBox *>("buttonBox")->button(QDialogButtonBox::Ok);
		if (ok->isEnabled()) crsTestClick(ok, ok->rect().center());
		else d->reject();
	};
	QTimer::singleShot(0, *step);
	crsTestClick(sel, sel->rect().center());
	QApplication::processEvents();
	const QString dst = pd->findChild<QPlainTextEdit *>("edit_target")->toPlainText();
	if (!want.isEmpty() && dst == want) flags |= 8;
	if (auto *cb = pd->findChild<QComboBox *>("combo_proj"))
		if (!want.isEmpty() && cb->currentText().contains(want)) flags |= 16;
	const QByteArray b = dst.toUtf8();
	if (out && cap > b.size()) { memcpy(out, b.constData(), b.size()); out[b.size()] = '\0'; }
	*alive = false;
	pd->close();
	return flags;
}

// test hook: THE STATUS-CORNER EPSG CHIP. Clicks it with the mouse; returns 1 when the CRS selector came
// up, and `out` gets its preselected row's Authority ID (the window's own system, "" when unreferenced).
GMTVTK_API int gmtvtk_crs_chip_test(void *handle, char *out, int cap) {
	if (out && cap > 0) out[0] = '\0';
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->crsChip) return 0;
	int ok = 0;
	QString pre;
	auto tries = std::make_shared<int>(0);
	auto alive = std::make_shared<bool>(true);
	auto step = std::make_shared<std::function<void()>>();
	*step = [&, tries, step, alive]() {
		if (!*alive) return;
		QDialog *d = nullptr;
		for (QWidget *w : QApplication::topLevelWidgets())
			if (w->isVisible() && w->objectName() == "CrsSelect") d = qobject_cast<QDialog *>(w);
		if (!d) {
			if (++*tries < 400) QTimer::singleShot(25, *step);
			return;
		}
		ok = 1;
		if (QTreeWidgetItem *it = d->findChild<QTreeWidget *>("crsTree")->currentItem()) pre = it->text(1);
		d->reject();
	};
	QTimer::singleShot(0, *step);
	crsTestClick(s->crsChip, s->crsChip->rect().center());
	QApplication::processEvents();
	*alive = false;
	const QByteArray b = pre.toUtf8();
	if (out && cap > b.size()) { memcpy(out, b.constData(), b.size()); out[b.size()] = '\0'; }
	return ok;
}

// test hook: A PICK ON THE EPSG CHIP, all the way. Clicks the chip, types `filter`, clicks the row `pick`
// and OK -- then whatever follows runs as it does for the user: the reprojection, or the warning that it
// cannot be done (closed here, its text into `out`). Bits: 1 the selector came up  2 the row was picked
// and accepted  4 a warning box came up.
GMTVTK_API int gmtvtk_crs_chip_pick_test(void *handle, const char *filter, const char *pick, char *out, int cap) {
	if (out && cap > 0) out[0] = '\0';
	Scene *s = static_cast<Scene *>(handle);
	if (!s || !s->crsChip) return 0;
	int flags = 0;
	QString warn;
	const QString want = QString::fromUtf8(pick ? pick : "");
	const QVariant userRecent = igmtSettings().value("crs/recent");
	struct Restore {
		QVariant v;
		~Restore() { if (v.isValid()) igmtSettings().setValue("crs/recent", v); else igmtSettings().remove("crs/recent"); }
	} restore{userRecent};
	auto tries = std::make_shared<int>(0);
	auto alive = std::make_shared<bool>(true);
	auto step = std::make_shared<std::function<void()>>();
	*step = [&, tries, step, alive]() {
		if (!*alive) return;
		for (QWidget *w : QApplication::topLevelWidgets()) {
			if (!w->isVisible()) continue;
			if (auto *mb = qobject_cast<QMessageBox *>(w)) {          // the "cannot be done" warning
				flags |= 4;
				warn = mb->text();
				mb->accept();
				return;
			}
			if (w->objectName() == "CrsSelect" && !(flags & 1)) {
				auto *d = qobject_cast<QDialog *>(w);
				flags |= 1;
				auto *tree = d->findChild<QTreeWidget *>("crsTree");
				d->findChild<QLineEdit *>("filterEdit")->setText(QString::fromUtf8(filter ? filter : ""));
				QTreeWidgetItem *hit = nullptr;
				std::function<void(QTreeWidgetItem *)> find = [&](QTreeWidgetItem *g) {
					for (int c = 0; c < g->childCount() && !hit; c++) {
						QTreeWidgetItem *ch = g->child(c);
						if (ch->text(1) == want && !ch->isHidden()) hit = ch;
						else find(ch);
					}
				};
				for (int t = 0; t < tree->topLevelItemCount() && !hit; t++)
					if (!tree->topLevelItem(t)->isHidden()) find(tree->topLevelItem(t));
				if (hit) {
					tree->scrollToItem(hit);
					QApplication::processEvents();
					crsTestClick(tree->viewport(), tree->visualItemRect(hit).center());
				}
				QPushButton *ok = d->findChild<QDialogButtonBox *>("buttonBox")->button(QDialogButtonBox::Ok);
				if (hit && ok->isEnabled()) { flags |= 2; crsTestClick(ok, ok->rect().center()); }
				else d->reject();
				// keep watching: a warning box may follow
				break;
			}
		}
		if (++*tries < 400) QTimer::singleShot(25, *step);
	};
	const int seen = int(g_testDismissedDialogs.size());
	QTimer::singleShot(0, *step);
	crsTestClick(s->crsChip, s->crsChip->rect().center());
	QApplication::processEvents();
	*alive = false;
	// The warning is this hook's own expected box, not a stray one: claimed from the parker's record
	// (which may have dismissed it before the watcher above got to it).
	for (int i = int(g_testDismissedDialogs.size()) - 1; i >= seen; i--)
		if (g_testDismissedDialogs[i].startsWith("Reproject: ")) {
			flags |= 4;
			if (warn.isEmpty()) warn = g_testDismissedDialogs[i].mid(11);
			g_testDismissedDialogs.removeAt(i);
		}
	const QByteArray b = warn.toUtf8();
	if (out && cap > b.size()) { memcpy(out, b.constData(), b.size()); out[b.size()] = '\0'; }
	return flags;
}

// A left click on the view at the TRUE point (x, y, z), through the viewer's own press handler — what
// an armed pick (a tool's "Pick a scene" button) receives from the mouse. 1 = the press was consumed.
GMTVTK_API int gmtvtk_view_press_test(void *scene, double x, double y, double z) {
	Scene *s = static_cast<Scene *>(scene);
	if (!s) return 0;
	testBorrowScene(s);                  // the window belongs to the production library
	if (!s->widget) return 0;
	double d[2];
	polyToDisplay(s, { x, y, z }, d);
	const bool used = polygonHandlePress(s, 0, (int)std::lround(d[0]), (int)std::lround(d[1]), false);
	QApplication::processEvents();
	return used ? 1 : 0;
}

// test hook: put a picture-stack slider's knob on level `k`, through the SAME apply a drag runs. Returns
// how many sheets of its stack are visible afterwards, -1 = no slider.
GMTVTK_API int gmtvtk_sheet_slider_set_test(void *scene, int k) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->sheetKnob) return -1;
	sheetSliderSet(s, k);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	int n = 0;
	for (const auto &cu : s->curtains) if (cu.groupName == s->sheetGroup && cu.actor && cu.actor->GetVisibility()) ++n;
	return n;
}

// test hook: the window's vertical exaggeration set to `ve` (> 0; <= 0 leaves it), then a REAL Qt drag
// of the stack slider's knob from where it is to level `k`'s place on the axis -- press, move, release
// through GLView. Returns the knob's level afterwards, -1 = no slider.
GMTVTK_API int gmtvtk_sheet_knob_drag_test(void *scene, int k, double ve) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !s->sheetKnob || !s->widget || !s->widget->renderWindow()) return -1;
	if (ve > 0.0) { s->ve = ve; applyVE(s); }
	s->widget->renderWindow()->Render();
	const double dpr = s->widget->devicePixelRatioF();
	const int Hpx = s->widget->renderWindow()->GetSize()[1];
	auto logical = [&](double z) {
		double d[2]; sheetSliderToDisplay(s, z, d);
		return QPointF(d[0] / dpr, (Hpx - d[1]) / dpr);
	};
	const QPointF p1 = logical(s->sheetZ0 + s->sheetK * s->sheetDz), p2 = logical(s->sheetZ0 + k * s->sheetDz);
	QWidget *w = s->widget;
	auto send = [&](QEvent::Type t, const QPointF &p, Qt::MouseButton b, Qt::MouseButtons bs) {
		QMouseEvent ev(t, p, w->mapToGlobal(p.toPoint()), b, bs, Qt::NoModifier);
		QApplication::sendEvent(w, &ev);
	};
	send(QEvent::MouseButtonPress, p1, Qt::LeftButton, Qt::LeftButton);
	send(QEvent::MouseMove, (p1 + p2) / 2, Qt::NoButton, Qt::LeftButton);
	send(QEvent::MouseMove, p2, Qt::NoButton, Qt::LeftButton);
	send(QEvent::MouseButtonRelease, p2, Qt::LeftButton, Qt::NoButton);
	s->widget->renderWindow()->Render();
	return s->sheetK;
}

// A plain left CLICK (press and release on the same pixel) at the TRUE point (x, y, z), sent as real Qt
// mouse events to the view widget, so it runs through the view's own handlers (GLView) — what a user's
// click does. 1 = sent.
GMTVTK_API int gmtvtk_view_click_test(void *scene, double x, double y, double z) {
	Scene *s = static_cast<Scene *>(scene);
	if (!s) return 0;
	testBorrowScene(s);                  // the window belongs to the production library
	if (!s->widget || !s->widget->renderWindow()) return 0;
	double d[2];
	polyToDisplay(s, { x, y, z }, d);
	const double r = s->widget->devicePixelRatioF();
	const int    H = s->widget->renderWindow()->GetSize()[1];
	const QPointF p(d[0] / r, (H - d[1]) / r);           // the inverse of displayPxFromQt
	const QPointF g = s->widget->mapToGlobal(p);
	QMouseEvent press(QEvent::MouseButtonPress, p, g, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(s->widget, &press);
	QMouseEvent release(QEvent::MouseButtonRelease, p, g, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(s->widget, &release);
	QApplication::processEvents();
	return 1;
}

// test hook: THE BASE PYRAMID AS IT STANDS, counted off the tree (never inferred from code):
//   out[0] full tiles on screen         out[1] off-screen stand-ins on screen
//   out[2] points of everything on screen (both kinds)
//   out[3] resident tile bytes (lodResidentBytes, on screen + cached)   out[4] its budget
//   out[5..10] the tile assembly's bounds (xmin,xmax,ymin,ymax,zmin,zmax) -- what the axes, VE and the
//   camera fit read (surfGetBounds), so coverage of the whole grid is checked where it matters.
// Returns 1, or 0 when the window has no tiled base surface.
static void lodStatsWalk(QuadNode *n, double *out) {
	if (!n) return;
	if (n->inScene && n->actor) {
		out[0] += 1;
		if (auto *pd = vtkPolyData::SafeDownCast(n->actor->GetMapper()->GetInput())) out[2] += pd->GetNumberOfPoints();
	}
	if (n->cInScene && n->cActor) {
		out[1] += 1;
		if (auto *pd = vtkPolyData::SafeDownCast(n->cActor->GetMapper()->GetInput())) out[2] += pd->GetNumberOfPoints();
	}
	for (int k = 0; k < 4; ++k) lodStatsWalk(n->child[k], out);
}
GMTVTK_API int gmtvtk_lod_stats_test(void *scene, double *out11) {
	Scene *s = static_cast<Scene*>(scene);
	if (!s || !out11 || !s->quadRoot || !s->surfGroup) return 0;
	for (int k = 0; k < 11; ++k) out11[k] = 0.0;
	lodStatsWalk(s->quadRoot, out11);
	out11[3] = (double)s->lodResidentBytes;
	out11[4] = (double)s->lodBudgetBytes;
	double b[6]; s->surfGroup->GetBounds(b);
	for (int k = 0; k < 6; ++k) out11[5 + k] = b[k];
	return 1;
}
#endif // GMTVTK_TEST_API

// Register the grid-metadata callback used by the grdsample dialog's "OR Ref grid" picker.
// fn(path) returns "W/E/S/N/xinc/yinc/nx/ny" (or "" on failure). nullptr to detach.
GMTVTK_API void gmtvtk_set_gridmeta_callback(JuliaGridMetaFn fn) {
	g_juliaGridMeta = fn;
}

// Register the grdsample Region cross-field recompute callback (Mirone dim_funs.m, in Julia).
// fn(which, state) -> 8 recomputed "xMin/xMax/yMin/yMax/xInc/yInc/nCols/nRows" fields. nullptr to detach.
GMTVTK_API void gmtvtk_set_dimfun_callback(JuliaDimFunFn fn) {
	g_juliaDimFun = fn;
}

// Register the File > Save Grid / Save Image callback. `fn` (Julia @cfunction, signature
// JuliaSaveFn) is called with "<kind>;<fmt>;<path>" when the user picks a file in the Save dialog;
// Julia writes the window's primary grid/image to that path. nullptr to detach.
GMTVTK_API void gmtvtk_set_save_callback(JuliaSaveFn fn) {
	g_juliaSave = fn;
}

// Register the File > Save Screenshot GeoTIFF callback (in-memory pixel hand-off, see
// JuliaSaveGeoTiffFn). nullptr to detach.
GMTVTK_API void gmtvtk_set_save_geotiff_callback(JuliaSaveGeoTiffFn fn) {
	g_juliaSaveGeoTiff = fn;
}

// Register the Scene Objects "Move to new window" callback (grid rows). fn(scene, "<kind>;<name>")
// returns 1 if Julia re-opened the grid in a new window (the source window then removes it), 0 on
// failure (the grid stays put). nullptr to detach.
GMTVTK_API void gmtvtk_set_move_callback(JuliaMoveFn fn) {
	g_juliaMove = fn;
}

// Register the Scene Objects image-row "Auto histogram stretch" callback. fn(scene, "image;<name>")
// builds a percentile histogram-stretched 8-bit copy of the named image as a new row. nullptr to detach.
GMTVTK_API void gmtvtk_set_img_stretch_callback(JuliaImgStretchFn fn) {
	g_juliaImgStretch = fn;
}

// Register the tide-station download callback. The two "Download Mareg …" entries on a Tide
// Stations star's right-click menu call fn(scene, mode, station): mode "2days" | "calendar",
// station = the clicked star's "Name:/Code:/Country:" block. Julia opens the download window.
GMTVTK_API void gmtvtk_set_tides_callback(JuliaTidesFn fn) {
	g_juliaTides = fn;
}

// Register the tide-prediction callback. The "Plot tides (now)"/"Plot tides (calendar)" entries on
// a Tide Prediction Stations triangle's right-click menu call fn(scene, mode, station): mode is
// "now" or "calendar/<startISO>/<endISO>"; station is the clicked triangle's hover text (the
// station name). Julia harmonic-synthesizes a prediction over the requested window and opens an
// X,Y plot window.
GMTVTK_API void gmtvtk_set_tidemodel_callback(JuliaTideModelFn fn) {
	g_juliaTideModel = fn;
}

// Register the Earth-tides callback. The Geography > Earth Tides dialog calls fn(scene, req) with
// "<mode>/<startISO>/<endISO>/<lon>/<lat>/<comp>/<W>/<E>/<S>/<N>" (mode "series"|"grid", comp a
// subset of "VEN"); Julia runs GMT.earthtide. nullptr to detach.
GMTVTK_API void gmtvtk_set_earthtide_callback(JuliaEarthTideFn fn) {
	g_juliaEarthTide = fn;
}

// Register the solar Compute callback (Geography > Sun and terminators). fn(scene, params) with the
// "key=value" block described in 30_app.cpp draws the requested terminators as line overlays, paints
// the night side of the ones asked for, and (optionally) reports the sun's position. Returns 1/0.
// nullptr to detach.
GMTVTK_API void gmtvtk_set_solar_callback(JuliaSolarFn fn) {
	g_juliaSolar = fn;
}

// Julia hands the solar dialog the sun report it just produced. Called from inside the callback; the
// dialog reads it once the call returns and shows it in its own read-only box.
GMTVTK_API void gmtvtk_solar_report(const char *txt) {
	g_solarReport = (txt && txt[0]) ? txt : "";
}

// Register the 3D cube layer selector callback. Called when the user selects a layer from the
// non-modal cube layer dialog. nullptr to detach.
GMTVTK_API void gmtvtk_set_cube_layer_callback(JuliaCubeLayerFn fn) {
	g_juliaCubeLayer = fn;
}

// Register the "Load all in RAM" callback for the cube layer dock. nullptr to detach.
GMTVTK_API void gmtvtk_set_cube_loadall_callback(JuliaCubeLoadAllFn fn) {
	g_juliaCubeLoadAll = fn;
}

// Register the "a palette was applied to a cube" callback. nullptr to detach.
GMTVTK_API void gmtvtk_set_cube_cpt_callback(JuliaCubeCptFn fn) {
	g_juliaCubeCpt = fn;
}

// Register the "Save as 3-D netCDF…" callback for the cube layer dock. nullptr to detach.
GMTVTK_API void gmtvtk_set_cube_save_callback(JuliaCubeSaveFn fn) {
	g_juliaCubeSave = fn;
}

// Register the per-element "Cube layers…" callback (reopen the slider bound to a named cube). nullptr to detach.
GMTVTK_API void gmtvtk_set_cube_slider_callback(JuliaCubeSliderFn fn) {
	g_juliaCubeSlider = fn;
}

// Flag the Scene Objects element `name` (the base surface or an extra grid) as a 3-D cube with
// `nLayers` layers, so its properties menu offers "Cube layers…". nLayers <= 1 clears the flag.
GMTVTK_API void gmtvtk_mark_element_cube(void *scene, const char *name, int nLayers) {
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !name) return;
	QString nm = QString::fromUtf8(name);
	int nl = nLayers > 1 ? nLayers : 0;
	if (!s->surfName.empty() && nm == QString::fromStdString(s->surfName)) { s->cubeNLayers = nl; return; }
	for (auto &ex : s->extras)
		if (nm == QString::fromStdString(ex.name)) { ex.cubeLayers = nl; return; }
}

// Which cube-layer algorithm is selected in the Shading dock: 1 = flat shaded image (fast), 0 = a
// surface look (Cast shadows / Hillshade). Julia's cube-layer callback reads this to pick how to
// render the layer.
GMTVTK_API int gmtvtk_cube_flat_mode(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	return (sceneAlive(s) && s->cubeFlatImg) ? 1 : 0;
}

// Julia marks the window as showing a 3-D-cube layer (0-based index + colour-range choice) after each
// render, so the Shading dock can re-render THIS layer when the user switches algorithm and reflect
// the active choice in its checkboxes (enables the cube-only "Shaded image (2-D)" box).
GMTVTK_API void gmtvtk_mark_cube(void *handle, int layer_index, int use_global) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	s->isCube = true; s->cubeLayerCur = layer_index; s->cubeUseGlobal = use_global;
	syncShadeChecks(s);
}

// Pin the vertical axis box + Z tick labels of the raster called `name` to the whole cube's z-range,
// so the axes do NOT shift as the user switches layers (each layer's own min/max differs slightly).
// `name` is the cube element's Scene Objects name ("" = the window's primary), resolved through the
// SAME axesForName every other by-name axes op uses — so it can only ever touch the set that raster
// OWNS, and does nothing at all when nothing answers to the name (never a fallback onto the base:
// SACRED_LAW.md, no-fallback-to-someone-else's-set).
//
// It is per-SET, not per-window: a cube mounted as an EXTRA layer is the same thing as one mounted as
// the base and gets the same pin. As a window-wide flag honoured for the base only, this did nothing
// for an extra cube (its box jumped on every layer) while pinning the base — some unrelated grid — to
// the cube's range. Call it after each layer is mounted: an extra cube's layer is re-added on every
// switch, taking its axes set (and its pin) with it. zmax <= zmin clears the pin. No render here —
// the next rebuildAxesFor picks it up.
GMTVTK_API void gmtvtk_set_cube_axes_zrange(void *handle, const char *name, double zmin, double zmax) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	AxesSet *A = axesForName(s, name ? name : "");
	if (!A) return;
	if (zmax > zmin) { A->zLock = true; A->zLo = zmin; A->zHi = zmax; }
	else             { A->zLock = false; }
}

// Show or hide the axes set OWNED BY the raster called `name` — the programmatic form of that
// raster's own "Axes" checkbox in Scene Objects (rebuildSceneObjects' axesRow, 50_scene.cpp), and it
// touches exactly what the checkbox touches: THAT set's `shown`, nothing else.
//
// For the companion surface of a layer that stands on two of them — the Aquamoto half a Water/Land
// popup puts beside the half it is about — where a second box, a second pair of "lon"/"lat" labels
// and a second Z scale describe nodes the first box already covers. It is a HIDE, never a re-point:
// the set stays the raster's own (SACRED_LAW.md, no-fallback-to-someone-else's-set), and `axesForName`
// answers nothing when no raster owns the name, in which case this does nothing at all.
GMTVTK_API void gmtvtk_set_axes_shown_h(void *handle, const char *name, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	AxesSet *A = axesForName(s, name ? name : "");
	if (!A) return;
	A->shown = (on != 0);
	if (!A->shown) axesHideAll(*A);
	rebuildAxisLabels(s);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Declare the extra called `name` a child of the file group `owner` (ExtraObj::owner): the loader
// that just added it says where it came from, so Scene Objects nests it under that file's row and the
// row's Remove takes it — by that tag, never by position. "" makes it nobody's child. Returns 1, or 0
// when no extra has that name.
GMTVTK_API int gmtvtk_set_extra_owner_h(void *handle, const char *name, const char *owner) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	for (auto &ex : s->extras)
		if (ex.name == name) {
			ex.owner = owner ? owner : "";
			rebuildSceneObjects(s);
			return 1;
		}
	return 0;
}

// Move the raster called `name` inside the window's ONE draw-order pile: `op` is the same code the
// Scene Objects "Stack order" menu uses (0 top, 1 bottom, 2 forward, 3 backward), through the same
// `restackGrid` those four actions call — never a second ordering of our own.
//
// The pile's top is also WHICH LAYER THE WINDOW IS ABOUT: `resolveActiveGrid` takes the highest rank,
// and the colour bar, the Z axis annotation and the hover readout all follow it. So a companion
// surface added beside the one a window exists to show (the Aquamoto half a Water/Land popup stands
// next to its own half) is sent to the bottom here — otherwise, being added last, it would arrive on
// top and the window would describe the companion instead of its subject.
// "" is the window's primary, the same convention gmtvtk_set_object_visible uses.
GMTVTK_API int gmtvtk_restack_grid_h(void *handle, const char *name, int op) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name) return 0;
	int *sp = nullptr;
	for (auto &ex : s->extras) if (ex.name == name) { sp = &ex.gstack; break; }
	if (!sp && s->surf && (!*name || s->surfName == name)) sp = &s->surfStack;
	if (!sp) return 0;
	restackGrid(s, sp, op);
	refreshGridColorbar(s);
	rebuildAxisLabels(s);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// The window's raster layers, read-only, from `swipeLayers` (57_swipe.cpp) — the ONE list of rasters
// with their pile rank, visibility and true extent. One line per layer, tab-separated, name LAST:
//   base \t rank \t visible \t opacity \t x0 \t x1 \t y0 \t y1 \t name
// `base` = 1 for the window's own surface/image (its name may be a display fallback), 0 for an extra.
// File > Plot with GMT.jl asks this to leave out a layer that is unchecked or entirely covered.
// Two-phase like the other blob exports: returns the full length; writes when `cap` is large enough.
GMTVTK_API int gmtvtk_raster_layers_h(void *handle, char *buf, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return -1;
	std::string r;
	char num[256];
	for (const SwipeLayer &L : swipeLayers(s)) {
		bool extra = false;
		for (auto &ex : s->extras) if (ex.actor.Get() == L.prop) { extra = true; break; }
		const double op = (!L.actors.empty() && L.actors[0]) ? L.actors[0]->GetProperty()->GetOpacity() : 1.0;
		std::snprintf(num, sizeof(num), "%d\t%d\t%d\t%.6g\t%.17g\t%.17g\t%.17g\t%.17g\t",
		              extra ? 0 : 1, L.rank, L.visible ? 1 : 0, op, L.x0, L.x1, L.y0, L.y1);
		r += num;  r += L.name;  r += '\n';
	}
	if (buf && cap > (int)r.size()) std::memcpy(buf, r.c_str(), r.size() + 1);
	return (int)r.size();
}

// Re-fit the camera to what the window now holds, in the mode it is already in — the same fit the
// 2-D/3-D switch performs, without the switch.
//
// A raster added to a window that is ALREADY in flat 2-D is why: that mode parks the camera just
// above the surface's own z-max (sceneSetViewMode's FLAT2D branch) and, in parallel projection,
// anything taller than the raster that set it lands behind the camera or outside the clipping range
// — the Aquamoto land companion (2245 m) simply did not appear next to a water half whose z-max is
// 3 m, until the user toggled 3-D and back. The bounds are read again here, so the fit follows the
// content instead of whatever set it first.
GMTVTK_API void gmtvtk_refit_view_h(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->ren) return;
	if (s->flat2d) {
		double b[6]; surfGetBounds(s, b);
		if (vtkCamera *cam = s->ren->GetActiveCamera()) {
			const double fp[3] = { 0.5*(b[0]+b[1]), 0.5*(b[2]+b[3]), 0.5*(b[4]+b[5]) };
			cam->SetFocalPoint(fp[0], fp[1], fp[2]);
			cam->SetViewUp(0.0, 1.0, 0.0);
			cam->SetPosition(fp[0], fp[1], b[5] + (b[5] - b[4]) + 1.0);
			cam->ParallelProjectionOn();
		}
	}
	s->ren->ResetCameraClippingRange();
	fitSnapView(s, /*topMode=*/s->flat2d);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Show the non-modal 3D cube layer selector dialog. `scene` is the target window, `name` is the
// cube's base name (for the dialog title), `nLayers` is the number of layers in the cube. The
// dialog stays open until the user closes it, allowing quick layer switching.
GMTVTK_API void gmtvtk_show_cube_layer_dialog(void *scene, const char *name, int nLayers) {
	ensureApp();
	Scene *s = static_cast<Scene*>(scene);
	if (!sceneAlive(s) || !name || nLayers <= 0) return;
	showCubeLayerDialog(s, QString::fromUtf8(name), nLayers);   // per-Scene dialog (70_window.cpp)
}

// Show the MODAL multi-variable netCDF picker. `rows` is a "\t"-separated,
// "\n"-terminated table ("name\tsize\ttype\n..."). Writes the 0-based indices of
// the ticked variables into `sel` (capacity `maxSel`), sets `*prescan` to whether
// the per-layer min/max option is on, and returns how many variables were chosen
// (0 = cancelled). Blocks until the user answers (called synchronously from the
// Julia drop handler).
GMTVTK_API int gmtvtk_pick_netcdf_var(void *scene, const char *title, const char *rows,
                                      int *sel, int maxSel, int *prescan) {
	ensureApp();
	Scene *s = static_cast<Scene*>(scene);
	if (!rows) return 0;
	return showNetcdfVarDialog(s, QString::fromUtf8(title ? title : ""), QString::fromUtf8(rows),
	                           sel, maxSel, prescan);
}

// Prepare an EMPTY launcher to receive geographic IMAGE objects as ExtraObj images. The basemap
// must NOT promote its first tile into the window's "surface" (that row has no image-properties
// menu); instead every tile is an ExtraObj image listed in Scene Objects with the same menu. This
// recomputes the window scales from the image bbox + switches it to a flat-2-D geographic map, then
// the caller adds the image via gmtvtk_add_surface_h and calls gmtvtk_fit2d. No-op (0) on a window
// that already has data (caller then just adds the image on top, keeping the current view).
GMTVTK_API int gmtvtk_frame_for_image_h(void *handle, double x0, double x1, double y0, double y1,
                                        int geographic) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->emptyStart) return 0;
	double zmin = 0.0, zmax = 1.0, xfac, zfac, ve0;
	computeScales(geographic, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0);
	s->x0 = x0; s->x1 = x1; s->y0 = y0; s->y1 = y1; s->zmin = zmin; s->zmax = zmax;
	s->xfac = xfac; s->zfac = zfac; s->ve = ve0;
	s->imageOnly  = true;             // a basemap is a 2-D map: no colorbar, no surface row
	s->emptyStart = false;            // real data from here on -> images add via the normal path
	if (s->surf) s->surf->SetVisibility(0);                 // keep the launcher placeholder hidden
	s->baseAxes.shown = true;                               // the base's OWN intent (the tile that lands
	                                                         // next is an ExtraObj and brings its OWN axes)
	return 1;
}

// Frame the camera to the scene in flat-2-D top-down. Called after adding image objects into a
// launcher prepared by gmtvtk_frame_for_image_h (the normal add path does not auto-frame because
// the hidden placeholder still counts as a surface). Sets the shared "Flat 2D" state + button.
GMTVTK_API void gmtvtk_fit2d(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	vtkCamera *cam = s->ren->GetActiveCamera();
	double fp[3]; cam->GetFocalPoint(fp);
	cam->SetViewUp(0.0, 1.0, 0.0);
	cam->SetPosition(fp[0], fp[1], fp[2] + 1.0);
	cam->ParallelProjectionOn();
	fitSnapView(s, /*topMode=*/true);
	s->flat2d = true;
	if (s->giz) setGizmoVisible(*s->giz, false);
	if (s->act2D) s->act2D->setChecked(true);
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// REMOVED 2026-08-02 (SACRED_LAW.md raster-own-axes law): this used to grow/union the frame to cover
// a newly-added basemap tile or Tiles-Tool image. Two failed shapes, both violations: the original
// unconditionally rebuilt the primary surface via buildSceneContent(s, nullptr, ...) -- destroying a
// REAL grid/image already loaded, replacing it with a blank z=0 placeholder; patched to skip that
// case, it became a silent no-op instead -- SACRED_LAW's own opening words, "disabling a control to
// prevent breakage is NOT a fix — it IS the violation." The actual law: EVERY raster, unconditionally,
// gets its own axes reframe (gmtvtk_show_new_element_h via Julia's `_adopt_new_element`) — never a
// merged/grown frame, never a special "it's just a backdrop" exception. Both callers (basemap.jl's
// `_on_basemap`, drop.jl's `_place_image_in_window`) now call `_adopt_new_element` unconditionally
// after adding their image, exactly like any other dropped raster. Do not re-add a growth/merge
// mechanism for this — that shape of fix has already failed twice.

// Hide the window's base surface plane AND its own drape, if any (keeping geometry for axis bounds
// + hover sampling). Used by the basemap/drop scaffold paths: the promoted flat z=0 plane is only
// scaffold under the draped tile, which is added as a SEPARATE ExtraObj there, so those callers
// never have a base s->drape and hiding surf alone was enough. A PRIMARY bare image window
// (gmtvtk_view_grid with image_only) DOES carry its texture on the base s->drape, not an extra — so
// this must hide both, or "hide the primary" leaves the actual picture fully visible underneath.
// Pick the Swipe/Link toolbar mode programmatically — the SAME entry point the dropdown menu items
// use (swipeSelectMode, 57_swipe.cpp): reset the shared toggle off, swap the slot's icon/tooltip,
// re-check availability, then TURN THE PICKED MODE ON (picking is starting — there is no separate
// arming call, here or in the UI). A real (non-test) export: it is legitimate small
// host-scriptable UI state, and — unlike a `_test`-dll hook — it runs the availability check
// against THIS window's own production `g_scenes`, the one that actually has every other open
// window in it (a test-dll hook has its own separate, always-empty copy of that registry; see the
// cross-DLL note on gmtvtk_aqua_force_land_bar_test below).
GMTVTK_API void gmtvtk_swipe_select_mode_h(void *handle, int linkMode) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	swipeSelectMode(s, linkMode != 0);
}

GMTVTK_API void gmtvtk_hide_surface(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	baseLayerSetVisible(s, false);   // WHOLE base layer: surface + drape + its own axes intent
	rebuildAxisLabels(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Hide every grid (base surface AND every non-image extra) EXCEPT `keepname` — the ground-truth
// version of the SACRED_LAW.md derived-variable display rule. Operates DIRECTLY on the live scene
// (s->extras / s->surf / s->surfName), never through a Julia-side bookkeeping dict — a Julia-side
// registry can only hide what IT remembers being added, so any grid that reached the scene through
// a path the registry doesn't track is invisible to a Julia-only fix. Reading straight off the
// actual actors/names removes that whole class of gap: whatever the Scene Objects panel shows a
// checkbox for is exactly what this loop can see and hide.
// `keep_none` != 0 hides EVERY grid, no exceptions (used when the new derived variable is a
// DIFFERENT kind than what it was derived from — e.g. "Crop Image" capturing a picture FROM a
// grid: the source to uncheck is a grid, but the result is an image, so there is no grid NAME to
// pass as `keepname` at all). Without this, an empty/"" `keepname` would be ambiguous with "keep
// the unnamed base" instead of "keep nothing".
GMTVTK_API void gmtvtk_hide_other_grids(void *handle, const char *keepname, int keep_none) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	const std::string keep = keepname ? keepname : "";
	for (auto &ex : s->extras) {
		if (ex.isImage || (!keep_none && ex.name == keep)) continue;
		rasterLayerSetVisible(s, ex, false);       // WHOLE layer: actor + drape + its own axes intent
	}
	if (surfProp(s) && (keep_none || s->surfName != keep))
		baseLayerSetVisible(s, false);
	rebuildAxisLabels(s);
	refreshGridColorbar(s);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Same as gmtvtk_hide_other_grids, for images: hide every image (primary bare image AND every
// image extra) EXCEPT `keepname`, reading directly off the live scene. The primary bare image's
// texture lives on s->drape gated by s->imageOnly (sceneHasImage's own check), never on a grid's
// s->surf mesh, so it is hidden the same way gmtvtk_hide_surface already does for that case.
GMTVTK_API void gmtvtk_hide_other_images(void *handle, const char *keepname) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	const std::string keep = keepname ? keepname : "";
	for (auto &ex : s->extras) {
		if (!ex.isImage || ex.name == keep) continue;
		rasterLayerSetVisible(s, ex, false);       // WHOLE layer: actor + drape + its own axes intent
	}
	if (s->imageOnly && s->drape && s->surfName != keep)
		baseLayerSetVisible(s, false);
	rebuildAxisLabels(s);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Capture the CURRENT render as RGB pixels, cropped to the on-screen rectangle that world bbox
// (w,e,south,north — plain data coordinates, same convention rectRoiCrop already computes) projects
// to at the CURRENT camera state (no flat2d forcing, unlike the GeoTIFF export — works at any
// THE MAGNIFICATION gmtvtk_capture_rect_rgb photographs THIS window at.
//
// That export grabs through vtkWindowToImageFilter at an integer scale, hard-wired to 2 — right for
// every interactive caller (Roi Crop's "Crop Image" wants slide resolution), wrong for a host that
// photographs a window once per ANIMATION FRAME: the grab costs its pixel count, and at scale 2 a
// 640x385 grid came back 1962x2550, twenty times the pixels a node-resolution consumer can use.
//
// Set per window, and it is the ONE capture function that reads it — never a second capture export
// beside the first, which would be the fork SACRED_LAW.md forbids and would drift the moment one of
// the two got a fix. Default 2, so a window nobody calls this on behaves exactly as before and every
// existing caller is untouched; 0 or less restores the default.
GMTVTK_API void gmtvtk_set_capture_scale_h(void *handle, int scale) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	s->captureScale = (scale > 0) ? scale : 2;
}

// OPEN THIS SCENE'S AQUAMOTO WINDOW — the same act as Geophysics > Tsunamis > "Aquamoto viewer…".
//
// The menu entry is `AquamotoWindow::openFor(win, s)` and nothing else (70_window.cpp), and this is
// that call, reachable from the host so a session can be driven end to end without a hand on the
// menu. It is NOT a second way to open the tool: same function, same window, same registry entry —
// re-opening one that already exists just re-shows it, exactly as the menu does.
//
// Returns 1 when the window is up, 0 when the scene is dead or the tool declined to open.
GMTVTK_API int gmtvtk_aquamoto_open_h(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	if (!g_aquamotoReopen) return 0;
	g_aquamotoReopen(s);
	QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
	return (g_aquamotoHasWindow && g_aquamotoHasWindow(s)) ? 1 : 0;
}

// METHOD 1 (VTK PBR) WITHOUT A WINDOW — VTK's own render path, into an OFFSCREEN buffer.
//
// Method 1 IS the render: `SetInterpolationToPBR` on an actor, the sky environment lighting it, VTK
// rasterising it. Nothing may stand in for that (never the CPU bake, which is method 7 and a
// different picture). But a host that composes a tsunami layer out of TWO such renders, once per
// animation frame, cannot be opening windows for them: a window shows on the desktop, costs ~0.15 s
// to build and ~0.35 s to tear down, and — if it is borrowed from the user, or moved off-screen —
// either hijacks what they are looking at or loses its framebuffer and grabs the background.
//
// So the render happens in a vtkRenderWindow of its own with OffScreenRendering ON: no desktop, no
// visibility to depend on, nothing to flicker, and the same material, the same lights and the same
// environment the on-screen path uses — `makeGridFromArray` for the surface, `makeSkyEnv` for the
// environment, the same property calls `applySurfStyle` makes. One render, one grab, no window.
//
// The camera is parallel and straight down, framed EXACTLY on the data bbox, so the returned image
// is the map and nothing else: `outW x outH` pixels covering x0..x1, y0..y1, first row NORTH,
// RGB triplets. Caller owns the buffer (gmtvtk_free_rgb frees it). Returns 1, or 0 on failure.
GMTVTK_API int gmtvtk_pbr_render_offscreen(const float *z, int nx, int ny, int zlayout,
                                           double x0, double x1, double y0, double y1,
                                           const double *cz, const double *crgb, int ncolor,
                                           double azim, double elev, double rough, double metal,
                                           double keyI, double fillI, int outW, int outH,
                                           unsigned char **outRgb, int *oW, int *oH);
GMTVTK_API int gmtvtk_pbr_render_offscreen_tex(const float *z, int nx, int ny, int zlayout,
                                           double x0, double x1, double y0, double y1,
                                           const double *cz, const double *crgb, int ncolor,
                                           double azim, double elev, double rough, double metal,
                                           double keyI, double fillI, int outW, int outH,
                                           unsigned char **outRgb, int *oW, int *oH,
                                           const unsigned char *texRgb, int texW, int texH, int texBands);

GMTVTK_API int gmtvtk_pbr_render_offscreen(const float *z, int nx, int ny, int zlayout,
                                           double x0, double x1, double y0, double y1,
                                           const double *cz, const double *crgb, int ncolor,
                                           double azim, double elev, double rough, double metal,
                                           double keyI, double fillI, int outW, int outH,
                                           unsigned char **outRgb, int *oW, int *oH) {
	// THE ORIGINAL EXPORT, UNCHANGED. Its signature is ABI and method 1 goes through it for BOTH
	// halves — the water side included — so a new feature does not get to touch it. The textured
	// variant is a SEPARATE export below (`gmtvtk_pbr_render_offscreen_tex`); this forwards to its
	// no-texture case, so there is still exactly one implementation.
	return gmtvtk_pbr_render_offscreen_tex(z, nx, ny, zlayout, x0, x1, y0, y1, cz, crgb, ncolor,
	                                       azim, elev, rough, metal, keyI, fillI, outW, outH,
	                                       outRgb, oW, oH, nullptr, 0, 0, 0);
}

// The same render, optionally with the albedo as a TEXTURE instead of a CPT: Aquamoto's "Sat img"
// drapes a satellite mosaic on the land half, and method 1 is a RENDER that is never stood in for by
// a CPU bake — so the render itself takes the picture. A NEW export, called by nothing that existed
// before it, so no previously-working caller changes and the ABI generation does not move.
// `texRgb` NULL (or `texW` 0) = exactly the old behaviour. The image is row 0 = SOUTH, west->east,
// `texBands` (3 or 4) per pixel.
GMTVTK_API int gmtvtk_pbr_render_offscreen_tex(const float *z, int nx, int ny, int zlayout,
                                           double x0, double x1, double y0, double y1,
                                           const double *cz, const double *crgb, int ncolor,
                                           double azim, double elev, double rough, double metal,
                                           double keyI, double fillI, int outW, int outH,
                                           unsigned char **outRgb, int *oW, int *oH,
                                           const unsigned char *texRgb, int texW, int texH, int texBands) {
	if (!z || nx < 2 || ny < 2 || !outRgb || !oW || !oH) return 0;
	if (outW < 2) outW = nx;
	if (outH < 2) outH = ny;
	const bool useTex = (texRgb && texW > 0 && texH > 0 && (texBands == 3 || texBands == 4));

	double zmin = 0.0, zmax = 1.0;
	// TEXTURE COORDINATES ONLY WHEN THERE IS A TEXTURE. `makeGridFromArray` is the ONE grid-surface
	// builder (10_geometry.cpp) and it already knows how to lay u,v across the bbox — the same ones a
	// draped on-screen surface wears — so nothing new is computed here.
	vtkSmartPointer<vtkPolyData> pd =
		makeGridFromArray(z, nx, ny, x0, x1, y0, y1, zmin, zmax, /*triangulate=*/true,
		                  /*wantTC=*/useTex, zlayout,
		                  // ALWAYS the tsunami rim: this render exists only for the Aquamoto halves
		                  // (_pbr_capture), so their mesh is exactly what it has always been.
		                  /*holeRim=*/true);
	if (!pd) return 0;

	// THE ALBEDO IS LINEARISED FIRST — a PBR material's colour is LINEAR light, not a screen colour.
	//
	// A CPT node is an sRGB colour (what the palette shows on a monitor). VTK's PBR path takes the
	// property colour as linear radiance and gamma-encodes the result on its way out, so an sRGB value
	// fed in straight comes back encoded TWICE: c^(1/2.2) on top of c. That lifts every mid-tone
	// toward white and strips the colour out of the picture — measured over the wet nodes of a tsunami
	// stage, the palette's own saturation is 24.6% and the render gave back 15.6%, a wash of a third,
	// which is what made this half look pale beside the same palette drawn by grdimage.
	//
	// Undo it where the colour enters: linearise each node (c^2.2) so the encode on the way out lands
	// on the palette's own colour. `makeGridCTF` still builds the LUT — the one constructor, with the
	// NaN fill colour and the discretisation (SACRED_LAW.md) — it is only handed light instead of
	// screen values.
	std::vector<double> lin;
	const double *albedo = crgb;
	if (crgb && ncolor > 0) {
		lin.resize((size_t)ncolor * 3);
		for (size_t i = 0; i < lin.size(); ++i) {
			const double c = crgb[i] < 0.0 ? 0.0 : (crgb[i] > 1.0 ? 1.0 : crgb[i]);
			lin[i] = std::pow(c, 2.2);
		}
		albedo = lin.data();
	}
	// The colour transfer function through THE constructor every grid's LUT goes through, so the NaN
	// fill colour and the discretisation are this program's, not a second recipe (SACRED_LAW.md).
	vtkSmartPointer<vtkScalarsToColors> lut = makeGridCTF(nullptr, cz, albedo, ncolor);

	vtkNew<vtkPolyDataNormals> norm;
	norm->SetInputData(pd);
	norm->SplittingOff();
	norm->ConsistencyOn();
	norm->ComputePointNormalsOn();

	vtkNew<vtkPolyDataMapper> map;
	map->SetInputConnection(norm->GetOutputPort());
	if (lut && !useTex) { map->SetLookupTable(lut); map->SetScalarVisibility(1); map->UseLookupTableScalarRangeOn(); }
	else if (useTex)    { map->ScalarVisibilityOff(); }   // the texture IS the colour; scalars would fight it

	vtkNew<vtkActor> act;
	act->SetMapper(map);
	// THE ALBEDO AS A PICTURE. Same linearisation reason as the CPT above: a PBR base colour is LINEAR
	// light and VTK gamma-encodes on the way out, so an sRGB texture fed in straight comes back
	// encoded twice and washes out. VTK does that correction itself when the texture says it holds
	// sRGB — `UseSRGBColorSpaceOn` — which is the same fix applied at the door the data enters,
	// rather than a second pow() loop of our own over every texel.
	// It goes on the PROPERTY as the BASE COLOUR, never on the actor: VTK's PBR shader samples only
	// `SetBaseColorTexture` (40_shading.cpp says the same of the on-screen drape), so an actor texture
	// is silently ignored and the surface renders the property's plain white — measured: land mean 227
	// and no correlation at all with the mosaic. Attached below, once `prop` exists.
	vtkSmartPointer<vtkTexture> tex;
	if (useTex) {
		vtkNew<vtkImageData> tex_img;
		tex_img->SetDimensions(texW, texH, 1);
		tex_img->AllocateScalars(VTK_UNSIGNED_CHAR, texBands);
		memcpy(tex_img->GetScalarPointer(), texRgb, (size_t)texW * texH * texBands);
		tex = vtkSmartPointer<vtkTexture>::New();
		tex->SetInputData(tex_img);
		tex->InterpolateOn();
		tex->UseSRGBColorSpaceOn();
	}
	// THE SAME GEOMETRY SCALING THE ON-SCREEN SURFACE WEARS. x/y are degrees and z is metres, so an
	// unscaled surface is a cliff-face of relief against a fraction of a degree of ground: every normal
	// points sideways and the render washes out. `computeScales` is the one place those factors come
	// from (the same call every window's surface is built through), and the actor is scaled by them.
	double xfac = 1.0, zfac = 1.0, ve0 = 1.0;
	computeScales(/*geographic=*/1, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0);
	act->SetScale(xfac, 1.0, zfac * ve0);
	// THE PICTURE IS THE GRID, NODE FOR NODE — SO IT CANNOT BE LETTERBOXED.
	//
	// This render is not looked at: it is a HALF of a composited image, and its consumer
	// (`_aqua_combine_halves`, aquashade.jl) reads node (r,c) at the same FRACTION of the picture.
	// That pairing holds only if the picture covers the grid's bbox and nothing else. Framing the
	// actor to fit — a parallel scale taken from "whichever axis needs more" — leaves BACKGROUND BARS
	// on the other axis, and then every node reads a shifted pixel while the nodes under the bars read
	// the renderer's background: a flat slab with straight edges laid across the map, and a sea that
	// is the render's background instead of the water. Measured on a tsunami stage (385x640): the
	// water half came back 30% one flat grey, the composite wore a grey rectangle over the coast.
	//
	// The fix is to make the WORLD aspect equal the PIXEL aspect, by scaling x — then the frame is the
	// bbox exactly and there is nothing to letterbox. (For a geographic grid with square cells this
	// simply renders in degree space; the relief's own z scaling is untouched.)
	// BOTH AXES CARRY THE SAME HALF-CELL. A pixel is a CELL and a node sits at its CENTRE, so the
	// frame spans nx cells while the nodes span nx-1 of them — in x AND in y. Expanding only y (as
	// this did at first) leaves x scaled by (nx-1)/nx and shifted half a cell, so every pixel samples
	// BETWEEN nodes: the picture comes out soft and its coastline sits beside the grid's.
	{
		double bb[6]; act->GetBounds(bb);
		const double ex = (outW > 1) ? double(outW) / double(outW - 1) : 1.0;
		const double ey = (outH > 1) ? double(outH) / double(outH - 1) : 1.0;
		const double Xw = (bb[1] - bb[0]) * ex, Yw = (bb[3] - bb[2]) * ey;
		const double wantA = (outH > 0) ? double(outW) / double(outH) : 1.0;
		if (Xw > 0.0 && Yw > 0.0 && wantA > 0.0)
			act->SetScale(xfac * (wantA * Yw / Xw), 1.0, zfac * ve0);
	}
	// THE PBR MATERIAL — the same calls applySurfStyle makes for a grid the user is looking at.
	vtkProperty *prop = act->GetProperty();
	prop->SetAmbient(0.0); prop->SetDiffuse(1.0); prop->SetSpecular(0.0);
	prop->SetAmbientColor(1.0, 1.0, 1.0);
	prop->SetInterpolationToPBR();
	prop->SetMetallic(metal < 0.0 ? 0.0 : (metal > 1.0 ? 1.0 : metal));
	prop->SetRoughness(rough < 0.05 ? 0.3 : rough);
	prop->SetBaseIOR(1.5);              // the on-screen PBR look's own IOR (applySurfStyle) — it was
	                                    // missing here, so this render was a different material
	if (tex) prop->SetBaseColorTexture(tex);

	vtkNew<vtkRenderer> ren;
	ren->AddActor(act);
	ren->SetBackground(1.0, 1.0, 1.0);
	// IBL, exactly as the on-screen path lights a PBR surface — without it a PBR material renders
	// near-black, since the environment IS most of its light.
	// The sky at a QUARTER gain. At 1.0 it floods the map: measured mean brightness 222/255 over the
	// whole picture, colour washed out of both the relief and the sea, while the key light's azimuth
	// still moved the mean by only 4 counts — the environment was doing nearly all the lighting.
	// THE SKY THE WINDOW USES. A Scene's `envIntensity` is 1.0 and that is the light the PBR half the
	// user approves is rendered under; a quarter of it here made this render a different picture from
	// the same grid shown in a window.
	vtkSmartPointer<vtkTexture> env = makeSkyEnv(1.0);
	if (env) { ren->UseImageBasedLightingOn(); ren->SetEnvironmentTexture(env); }

	// The sun: direction from azimuth (deg from north, clockwise) + elevation, as everywhere else.
	const double az = azim * vtkMath::Pi() / 180.0, el = elev * vtkMath::Pi() / 180.0;
	vtkNew<vtkLight> key;
	key->SetLightTypeToSceneLight();
	key->SetPosition(std::sin(az) * std::cos(el), std::cos(az) * std::cos(el), std::sin(el));
	key->SetFocalPoint(0.0, 0.0, 0.0);
	key->SetIntensity(keyI > 0.0 ? keyI : 1.0);
	ren->AddLight(key);
	// NO HEADLIGHT unless the caller asks for one. The sky environment already lights every face, so a
	// headlight on top of it washed the whole map pale — the relief was there but the colour was gone.
	if (fillI > 0.0) {
		vtkNew<vtkLight> fill;
		fill->SetLightTypeToHeadlight();
		fill->SetIntensity(fillI);
		ren->AddLight(fill);
	}

	vtkNew<vtkRenderWindow> rw;
	rw->SetOffScreenRendering(1);            // no desktop, no visibility to depend on
	rw->AddRenderer(ren);
	rw->SetSize(outW, outH);
	rw->SetMultiSamples(0);

	// STRAIGHT DOWN, PARALLEL, FRAMED ON THE BBOX — so a pixel is a place and the grab needs no
	// projection arithmetic afterwards.
	vtkCamera *cam = ren->GetActiveCamera();
	// Framed on the ACTOR'S OWN BOUNDS (it is scaled, so the data bbox is not where it sits), then
	// forced straight down and parallel. ResetCamera first so the clipping range brackets the whole
	// surface — set by hand it clipped the relief away and the gaps showed as background.
	ren->ResetCamera();
	cam->ParallelProjectionOn();
	double b[6]; act->GetBounds(b);
	const double cx = 0.5 * (b[0] + b[1]), cy = 0.5 * (b[2] + b[3]);
	cam->SetFocalPoint(cx, cy, 0.5 * (b[4] + b[5]));
	cam->SetPosition(cx, cy, b[5] + std::max(1.0, (b[5] - b[4]) * 4.0 + 1.0));
	cam->SetViewUp(0.0, 1.0, 0.0);
	// THE FRAME IS THE BBOX, EXACTLY. The actor was re-scaled above so the world aspect IS the pixel
	// aspect, so half the height frames both axes with no bars — never a max() of the two, which is
	// what put a background slab on whichever axis lost (see the note at the SetScale above).
	// The half CELL: a pixel is a cell, a node sits at its centre, so the frame covers ny cells while
	// the nodes span ny-1 of them. Without this the picture is off by half a cell in each direction.
	const double halfY = 0.5 * (b[3] - b[2]) * ((outH > 1) ? double(outH) / double(outH - 1) : 1.0);
	cam->SetParallelScale(halfY);
	ren->ResetCameraClippingRange();
	rw->Render();

	vtkNew<vtkWindowToImageFilter> w2i;
	w2i->SetInput(rw);
	w2i->SetScale(1);
	w2i->ReadFrontBufferOff();
	w2i->Update();
	vtkImageData *im = w2i->GetOutput();
	if (!im) return 0;
	int dims[3] = { 0, 0, 0 }; im->GetDimensions(dims);
	if (dims[0] < 1 || dims[1] < 1) return 0;

	const int W = dims[0], H = dims[1];
	unsigned char *buf = new unsigned char[(size_t)W * H * 3];
	for (int r = 0; r < H; ++r) {                    // VTK hands rows bottom-up; we return north first
		auto *src = static_cast<unsigned char*>(im->GetScalarPointer(0, r, 0));
		std::memcpy(buf + (size_t)(H - 1 - r) * W * 3, src, (size_t)W * 3);
	}
	*outRgb = buf; *oW = W; *oH = H;
	return 1;
}

// THE PREFERENCES "NaN fill colour", for a host that paints grid NaNs itself.
//
// SACRED_LAW.md's preference-application law: the value is read from ONE place. In-window that place
// is `prefNanColorRGB` (30_app.cpp), read once where the Scene is created and applied by
// `makeGridCTF` so no builder can forget it. A host building a picture of a grid OUTSIDE the viewer
// (Aquamoto's half images, which are coloured by GMT's own grdimage) has the same duty and must not
// acquire a second source for it — it asks HERE, and gets the identical read.
//
// rgb: three doubles, 0..1. Never fails; a missing/invalid setting yields the documented white.
GMTVTK_API void gmtvtk_pref_nan_color(double *rgb) {
	if (!rgb) return;
	prefNanColorRGB(rgb[0], rgb[1], rgb[2]);
}

// A host tool's own remembered value (a dialog's last region, …), kept in the SAME ~/.gmt/iGMT.ini
// every iGMT preference lives in (igmtSettings, 30_app.cpp) — never a file of the tool's own, never
// the registry. `key` is a QSettings key ("remotes/hls_region").
// get: writes the value (UTF-8, NUL-terminated, truncated to cap) and returns its length; -1 = unset.
GMTVTK_API int gmtvtk_setting_get(const char *key, char *buf, int cap) {
	if (!key || !key[0] || !buf || cap <= 0) return -1;
	QSettings st = igmtSettings();
	if (!st.contains(QString::fromUtf8(key))) return -1;
	const QByteArray v = st.value(QString::fromUtf8(key)).toString().toUtf8();
	const int n = std::min((int)v.size(), cap - 1);
	memcpy(buf, v.constData(), (size_t)n);
	buf[n] = '\0';
	return n;
}
GMTVTK_API void gmtvtk_setting_set(const char *key, const char *val) {
	if (!key || !key[0]) return;
	QSettings st = igmtSettings();
	st.setValue(QString::fromUtf8(key), QString::fromUtf8(val ? val : ""));
	st.sync();
}

// DRIVE THE TILE PYRAMID TO CONVERGENCE, and say how many passes it took.
//
// The base grid renders as a quadtree of LOD tiles, refined by `refineQuadtree` (70_window.cpp) from
// the CAMERA observer — i.e. only when the camera moves. A host that sets up a window and then grabs
// its pixels without ever moving the camera can therefore capture a surface whose quadrants are
// still sitting at different levels: a coarser tile is decimated geometry, its normals are smoother,
// and under the PBR material that shades to a visibly different tone, so the tile edge reads as a
// clean step across the picture. (Measured on a tsunami stage: seams exactly at the capture's row
// and column midpoints — the root's four children — a ~6/255 offset that repeated passes removed.)
//
// `Scene::lodPending` cannot answer "is it settled?": the per-pass cell cap it belonged to was
// removed (see refineQuadtree's own note, 70_window.cpp), so it is now cleared at the top of every
// pass and never set — it is always false. What a pass actually did is visible in the build
// counters, so convergence is asked of those: run passes until one neither BUILDS a tile nor RE-ADDS
// a cached one, which is the definition of "nothing left to refine at this camera".
//
// Returns the number of passes run (>= 1), or 0 when the window has no tiled surface to settle
// (untiled grid, image-only, dead scene) — the caller then has nothing to wait for.
GMTVTK_API int gmtvtk_lod_settle_h(void *handle, int maxPasses) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->quadRoot || s->tiles.empty()) return 0;
	if (maxPasses <= 0) maxPasses = 32;
	int passes = 0;
	while (passes < maxPasses) {
		const long b0 = g_lodBuilt, r0 = g_lodReadd;
		refineQuadtree(s);
		++passes;
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		if (g_lodBuilt == b0 && g_lodReadd == r0) break;   // nothing built, nothing re-added -> settled
	}
	return passes;
}

// tilt/zoom). Same proven NDC-projection technique as captureAxesInteriorRGB (70_window.cpp, Save
// Screenshot GeoTIFF), applied to an arbitrary caller-supplied bbox instead of the whole data bbox.
// Z isn't sampled per-point (would need the real terrain height under the rectangle); the corners
// bracket the WHOLE scene's z-range instead, which only ever widens the captured pixel rect a
// little under a tilted view and is exact in the app's common flat/top-down orthographic mode
// (z doesn't move screen x/y there at all). Used by Roi Crop Tools' "Crop Image" on a window with
// no separate bitmap image — the rendered GRID is itself the picture to crop in that case. Axes /
// colorbar, and every drawn polygon/line overlay/symbol layer (the crop-selection rectangle ITSELF
// is one of these — it must never bake into the picture it's selecting) are hidden for the capture
// and restored after. Caller owns the returned buffer (gmtvtk_free_rgb frees it). Returns 1 on
// success, 0 if the bbox has zero on-screen area (e.g. the rectangle is fully off the viewport).
GMTVTK_API int gmtvtk_capture_rect_rgb(void *handle, double w, double e, double south, double north,
                                        unsigned char **outRgb, int *outW, int *outH) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->ren || !s->widget || !outRgb || !outW || !outH) return 0;
	const AxesShownSnap axesVis = sceneAxesSnapshot(s);   // per raster, never one OR for all of them
	const bool barVis  = colorbarVisible(s);
	sceneAxesSetShown(s, false);   // decoration only — never part of the captured pixels (EVERY
	                                // raster's own set, so none of them bleeds into the capture)
	if (s->bar)  setColorbarVisible(s, false);
	// The crop-selection rectangle (and any other drawn line/point overlay, symbol layer) is UI
	// markup, never part of the picture being captured — hide every one for the shot, remember
	// which were actually visible so only those come back after.
	std::vector<vtkActor*> hiddenPolyLine, hiddenPolyFill;
	for (auto &pg : s->polys) {
		if (pg.line && pg.line->GetVisibility()) { pg.line->SetVisibility(0); hiddenPolyLine.push_back(pg.line.Get()); }
		if (pg.fill && pg.fill->GetVisibility()) { pg.fill->SetVisibility(0); hiddenPolyFill.push_back(pg.fill.Get()); }
	}
	std::vector<vtkActor*> hiddenOverlay;
	for (auto &ov : s->overlays)
		if (ov.actor && ov.actor->GetVisibility()) { ov.actor->SetVisibility(0); hiddenOverlay.push_back(ov.actor.Get()); }
	std::vector<vtkActor*> hiddenSymbol;
	for (auto &sl : s->symbols)
		if (sl.actor && sl.actor->GetVisibility()) { sl.actor->SetVisibility(0); hiddenSymbol.push_back(sl.actor.Get()); }
	// EVERY OTHER vector prop has to go too, for the same reason and one more: a consumer that draws
	// these elements itself gets them TWICE if they are also baked into the picture. That is exactly
	// what the GMT.jl script export showed — a text label rendered once by the capture at screen size
	// and once by GMT at its own, the same "BlaBla" printed over itself at two sizes. Text labels,
	// focal beachballs, curtains and a fault's plane/arrow actors were all still in the shot.
	std::vector<vtkProp*> hiddenProp;
	auto hideProp = [&](vtkProp *p) {
		if (p && p->GetVisibility()) { p->SetVisibility(0); hiddenProp.push_back(p); }
	};
	for (auto &tl : s->texts)     hideProp(tl.actor);
	for (auto &mb : s->mecaBalls) { for (auto *a : mb.actors) hideProp(a); hideProp(mb.anchor); hideProp(mb.anchorDot); }
	for (auto &cu : s->curtains)  hideProp(cu.actor);
	for (auto &pg : s->polys) { hideProp(pg.faultPlane); hideProp(pg.faultPlane3D); hideProp(pg.faultArrows); }
	s->widget->renderWindow()->Render();

	vtkNew<vtkWindowToImageFilter> w2i;
	w2i->SetInput(s->widget->renderWindow());
	w2i->SetScale(s->captureScale > 0 ? s->captureScale : 2); w2i->Update();
	vtkImageData *full = w2i->GetOutput();
	int dims[3]; full->GetDimensions(dims);

	vtkCamera *cam = s->ren->GetActiveCamera();
	const double aspect = (dims[1] > 0) ? double(dims[0]) / double(dims[1]) : 1.0;
	vtkMatrix4x4 *M = cam->GetCompositeProjectionTransformMatrix(aspect, -1.0, 1.0);
	const double bx0 = w * s->xfac, bx1 = e * s->xfac;                    // world/scene units (actor scale)
	const double bz0 = s->zmin * s->zfac * s->ve, bz1 = s->zmax * s->zfac * s->ve;
	double nx0=1e300, nx1=-1e300, ny0=1e300, ny1=-1e300;
	for (double cx : { bx0, bx1 })
		for (double cy : { south, north })
			for (double cz : { bz0, bz1 }) {
				double p[4] = { cx, cy, cz, 1.0 }, o[4];
				M->MultiplyPoint(p, o);
				if (o[3] != 0.0) {
					const double ndcx = o[0]/o[3], ndcy = o[1]/o[3];
					nx0 = std::min(nx0, ndcx); nx1 = std::max(nx1, ndcx);
					ny0 = std::min(ny0, ndcy); ny1 = std::max(ny1, ndcy);
				}
			}
	auto ndcToPix = [](double n, int size) { return std::clamp(int(std::round((n*0.5+0.5) * (size-1))), 0, size-1); };
	const int px0 = ndcToPix(nx0, dims[0]), px1 = ndcToPix(nx1, dims[0]);
	const int py0 = ndcToPix(ny0, dims[1]), py1 = ndcToPix(ny1, dims[1]);
	const bool ok = (px1 > px0 && py1 > py0);
	if (ok) {
		const int cw = px1 - px0 + 1, ch = py1 - py0 + 1;
		*outW = cw; *outH = ch;
		unsigned char *buf = new unsigned char[size_t(cw) * size_t(ch) * 3];
		for (int row = 0; row < ch; ++row) {
			auto *src = static_cast<unsigned char*>(full->GetScalarPointer(px0, py0 + row, 0));
			unsigned char *dst = buf + size_t(ch - 1 - row) * size_t(cw) * 3;   // bottom-up -> top-first
			std::memcpy(dst, src, size_t(cw) * 3);
		}
		*outRgb = buf;
	}
	sceneAxesRestore(s, axesVis);
	if (s->bar)  setColorbarVisible(s, barVis);
	for (auto *a : hiddenPolyLine) a->SetVisibility(1);
	for (auto *a : hiddenPolyFill) a->SetVisibility(1);
	for (auto *a : hiddenOverlay)  a->SetVisibility(1);
	for (auto *a : hiddenSymbol)   a->SetVisibility(1);
	for (auto *p : hiddenProp)     p->SetVisibility(1);
	s->widget->renderWindow()->Render();
	return ok ? 1 : 0;
}

// ONE RASTER LAYER's displayed pixels: gmtvtk_capture_rect_rgb (unchanged, the one screen grab) with
// every OTHER raster of the window hidden for the shot. `name` is the layer's name exactly as
// gmtvtk_raster_layers_h lists it (swipeLayers, the same walk).
//
// Why: the GMT.jl script export draws a window's raster pile layer by layer, each from ITS displayed
// pixels. A plain rectangle grab is the COMPOSITE of everything over that rectangle, so on a tsunami
// session (bathymetry + Okada + nested grids, all checked) the full-region layer's picture already held
// every nested grid, and each nested grid's picture held the finer ones — GMT then drew every nest two,
// three, four times, at screen resolution and pixel-snapped, i.e. repeated and out of place. A layer's
// picture is that layer and nothing else.
//
// RGBA, not RGB. The pixel rect is the bbox projected and snapped to whole screen pixels, so it overhangs
// the layer by a pixel or two, and a NaN node is a hole in the mesh: with every other raster hidden,
// both show the window BACKGROUND, which GMT then painted over the layer below as white bands. So the
// shot is taken twice, over black and over white, and coverage solved from the pair (a = 1-(W-B),
// F = B/a) — the same two-matte identity captureViewRGBA (50_scene.cpp) uses. Background = alpha 0.
// Returns 1 on success, 0 when no layer has that name or the rectangle is off screen.
GMTVTK_API int gmtvtk_capture_layer_rect_rgba(void *handle, const char *name, double w, double e, double south,
                                              double north, unsigned char **outRgba, int *outW, int *outH) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->widget || !s->ren || !name || !outRgba || !outW || !outH) return 0;
	const std::string nm = name;
	const std::vector<SwipeLayer> layers = swipeLayers(s);
	bool found = false;
	for (const SwipeLayer &L : layers) if (L.name == nm) { found = true; break; }
	if (!found) return 0;
	std::vector<vtkProp*> hidden;
	auto hide = [&](vtkProp *p) {
		if (p && p->GetVisibility()) { p->SetVisibility(0); hidden.push_back(p); }
	};
	for (const SwipeLayer &L : layers) {
		if (L.name == nm) continue;
		hide(L.prop);
		for (vtkActor *a : L.actors) hide(a);
	}
	double bg[3], bg2[3];
	s->ren->GetBackground(bg);
	s->ren->GetBackground2(bg2);
	const int hadGradient = s->ren->GetGradientBackground();
	s->ren->GradientBackgroundOff();
	unsigned char *pB = nullptr, *pW = nullptr;
	int wB = 0, hB = 0, wW = 0, hW = 0;
	s->ren->SetBackground(0.0, 0.0, 0.0);
	const int okB = gmtvtk_capture_rect_rgb(handle, w, e, south, north, &pB, &wB, &hB);
	s->ren->SetBackground(1.0, 1.0, 1.0);
	const int okW = gmtvtk_capture_rect_rgb(handle, w, e, south, north, &pW, &wW, &hW);
	s->ren->SetBackground(bg);                    // the window goes back exactly as it was
	s->ren->SetBackground2(bg2);
	if (hadGradient) s->ren->GradientBackgroundOn();
	for (vtkProp *p : hidden) p->SetVisibility(1);
	s->widget->renderWindow()->Render();
	int ok = 0;
	if (okB && okW && pB && pW && wB == wW && hB == hW && wB > 0 && hB > 0) {
		const size_t np = (size_t)wB * (size_t)hB;
		unsigned char *po = new unsigned char[np * 4];
		for (size_t i = 0; i < np; ++i) {
			const unsigned char *B = pB + i * 3, *W = pW + i * 3;
			int a = 0;
			for (int c = 0; c < 3; ++c) a = std::max(a, 255 - (int(W[c]) - int(B[c])));
			a = std::clamp(a, 0, 255);
			po[i * 4 + 3] = (unsigned char)a;
			for (int c = 0; c < 3; ++c)               // un-premultiply: F = B / a (white where a == 0)
				po[i * 4 + c] = (a == 0) ? 255 :
					(unsigned char)std::clamp((int)std::lround(255.0 * double(B[c]) / double(a)), 0, 255);
		}
		*outRgba = po; *outW = wB; *outH = hB;
		ok = 1;
	}
	delete[] pB;
	delete[] pW;
	return ok;
}

// Capture the rectangle's picture straight FROM THE GRID DATA, at native data resolution, through
// bakeLayerRGBA (40_shading.cpp) -- the SAME relief-shade source of truth the flat-image drape and
// its hi-res zoom-detail tile already bake from (SACRED_LAW.md: one shading engine, never forked).
// Unlike gmtvtk_capture_rect_rgb (a SCREEN-SPACE grab: quality is tied to the CURRENT render-window
// size and zoom, so a small window or a zoomed-out view yields a tiny/blurry crop even though the
// underlying grid is full-resolution), this bakes as many pixels as the rectangle spans grid nodes
// (capped like every other bake, kLayerTexMaxPix) -- resolution matches "Crop Grid"'s own data-space
// crop, independent of window size or camera angle. Used by Roi Crop Tools' "Crop Image"/"Crop Image
// (with coords)" whenever there is no separate bitmap image to crop (the rendered GRID IS the
// picture); falls back (returns 0) to the screen-space capture when there is no baked grid to read
// (e.g. surfLut isn't a vtkColorTransferFunction), letting the caller keep the old path as a fallback.
GMTVTK_API int gmtvtk_capture_rect_databaked(void *handle, double w, double e, double south, double north,
                                              unsigned char **outRgb, int *outW, int *outH) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !outRgb || !outW || !outH) return 0;
	if (s->gridZ.empty() || s->gnx < 2 || s->gny < 2 || s->gdx == 0.0 || s->gdy == 0.0) return 0;
	if (!(e > w && north > south)) return 0;
	vtkColorTransferFunction *ctf = vtkColorTransferFunction::SafeDownCast(s->surfLut);
	if (!ctf) return 0;
	const int wnx = std::max(2, (int)std::lround((e - w) / s->gdx) + 1);
	const int wny = std::max(2, (int)std::lround((north - south) / s->gdy) + 1);
	int txW, txH; layerTexSize(wnx, wny, txW, txH);
	std::vector<unsigned char> rgba;
	bakeLayerRGBA(s, s->gridZ.data(), s->gnx, s->gny, s->gx0, s->gy0, s->gdx, s->gdy, ctf,
	              s->zmin, s->zmax, w, e, south, north, txW, txH, rgba, nullptr, s->gridZ.layout());
	if (rgba.size() != (size_t)txW * txH * 4) return 0;
	unsigned char *buf = new unsigned char[(size_t)txW * txH * 3];
	for (size_t i = 0, n = (size_t)txW * txH; i < n; ++i) {           // drop alpha; flip row 0 south -> row 0 north
		const size_t row = i / txW, col = i % txW;
		const size_t srci = (row * txW + col) * 4, dsti = ((size_t)(txH - 1 - row) * txW + col) * 3;
		buf[dsti] = rgba[srci]; buf[dsti+1] = rgba[srci+1]; buf[dsti+2] = rgba[srci+2];
	}
	*outRgb = buf; *outW = txW; *outH = txH;
	return 1;
}

// THE PICTURE A GRID LAYER DISPLAYS, one pixel per grid node — what File > Save Image writes when the
// window is showing a grid (or a cube layer, or a tsunami layer) rather than an image. Nothing is
// re-made here: a tsunami layer is aquaBakeNodes, the very pixels it is lit with; any other grid is
// bakeLayerRGBA, THE plain-grid bake its flat image and zoom tile are painted with (SACRED_LAW.md: one
// shading engine). An extra is baked with the window's look over ITS OWN surface — its own z range,
// its own axis mapping and its own reflectance — the same side mechanism a tsunami side is lit with.
// `name` = the Scene Objects label of the grid ("" or the base's own name = the base surface).
// nx*ny RGB, FIRST ROW NORTH, x fastest. Caller frees with gmtvtk_free_rgb. Returns 1, or 0 when the
// name resolves to no grid with a colour map.
GMTVTK_API int gmtvtk_grid_picture_h(void *handle, const char *name, unsigned char **outRgb, int *oW, int *oH) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !outRgb || !oW || !oH) return 0;
	const std::string nm = name ? name : "";
	std::vector<unsigned char> px;
	int nx = 0, ny = 0;
	if (nm.empty() || nm == s->surfName) {
		nx = s->gnx;  ny = s->gny;
		if (s->gridZ.size() != (size_t)nx * ny || nx < 2 || ny < 2) return 0;
		if (!aquaBakeNodes(s, px)) {                    // not a tsunami layer: the plain-grid bake
			vtkColorTransferFunction *ctf = vtkColorTransferFunction::SafeDownCast(s->surfLut);
			if (!ctf) return 0;
			bakeLayerRGBA(s, s->gridZ.data(), nx, ny, s->gx0, s->gy0, s->gdx, s->gdy, ctf,
			              s->zmin, s->zmax, s->gx0, s->gx1, s->gy0, s->gy1, nx, ny, px, nullptr, s->gridZ.layout());
		}
	}
	else {
		ExtraObj *ex = nullptr;
		for (auto &e : s->extras)
			if (!e.isImage && e.name == nm && !e.gridZ.empty()) { ex = &e; break; }
		if (!ex) return 0;
		nx = ex->gnx;  ny = ex->gny;
		vtkColorTransferFunction *ctf = vtkColorTransferFunction::SafeDownCast(ex->lut);
		if (!ctf || nx < 2 || ny < 2 || ex->gridZ.size() != (size_t)nx * ny) return 0;
		const double dx = (ex->gx1 - ex->gx0) / (nx - 1), dy = (ex->gy1 - ex->gy0) / (ny - 1);
		const AquaSideShade A = snapshotShade(s);
		const double zf = (ex->zmax > ex->zmin) ? sceneZRefFor(s, ex->zmin, ex->zmax, ex->gx0, ex->gx1, ex->gy0, ex->gy1) : 0.0;
		bakeLayerRGBA(s, ex->gridZ.data(), nx, ny, ex->gx0, ex->gy0, dx, dy, ctf, ex->zmin, ex->zmax,
		              ex->gx0, ex->gx1, ex->gy0, ex->gy1, nx, ny, px, nullptr, ex->gridZ.layout(), &A, &ex->shadeIn, zf);
	}
	if (px.size() != (size_t)nx * ny * 4) return 0;
	unsigned char *buf = new unsigned char[(size_t)nx * ny * 3];
	for (int r = 0; r < ny; ++r)
		for (int c = 0; c < nx; ++c) {
			const unsigned char *p = &px[((size_t)r * nx + c) * 4];
			unsigned char *d = buf + ((size_t)(ny - 1 - r) * nx + c) * 3;   // row 0 south -> row 0 north
			d[0] = p[0];  d[1] = p[1];  d[2] = p[2];
		}
	*outRgb = buf; *oW = nx; *oH = ny;
	return 1;
}

// The WHOLE rendered view as RGB pixels, at the current camera, exactly as it stands on screen.
//
// Why this is NOT gmtvtk_capture_rect_rgb with a big rectangle: that one takes a world bbox and
// projects its corners through the camera to find the pixel rect to cut out, which assumes the data
// coordinates ARE the world coordinates. In the GLOBE and CUBE view modes they are not -- lon/lat/z
// is wrapped onto a sphere / a QSC cube by `globeXf` (10_geometry.cpp) -- so those corners land
// nowhere near the body and the crop is meaningless. There is also nothing to crop TO: a 3-D body
// seen through the camera is a PICTURE of the window, so the whole viewport is what is wanted.
//
// Nothing is hidden either, for the same reason -- EXCEPT the colour bar, which the caller (the GMT.jl
// script export's globe/cube path, gmtscript.jl) draws itself with GMT's `colorbar`, and the gizmo,
// which is window chrome. Every
// other decoration -- graticule, vectors, labels -- has to be IN the picture, where
// gmtvtk_capture_rect_rgb must hide them because its caller draws them a second time itself.
//
// FOUR bands, RGBA: the window BACKGROUND is not part of the picture. A globe dropped into a GMT
// figure must arrive as the planet alone — the viewer's wall colour is chrome, and pasting it into
// the script's figure would paint a rectangle of it over whatever the script draws underneath. The
// transparency comes from captureViewRGBA (50_scene.cpp), the SAME capture the Save dialog's Copy to
// Clipboard uses, so the exported picture and the copied one can never differ.
//
// Caller owns the returned buffer (gmtvtk_free_rgb frees it); the layout is the same (band, col,
// row) top-row-first one both rect captures hand back. Returns 1 on success, 0 if there is no
// render window to read.
GMTVTK_API int gmtvtk_capture_view_rgba(void *handle, unsigned char **outRgb, int *outW, int *outH) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !outRgb || !outW || !outH) return 0;
	// NO COLOUR BAR IN THE PICTURE. The GMT.jl figure draws its own (gmtscript.jl `_script_body_view!`
	// emits a `colorbar` of the same CPT): a bar grabbed at screen resolution, light text made for the
	// viewer's dark wall, is poor next to GMT's. So every piece of the window's bars — strip, ticks,
	// numbers, axis labels, the Aquamoto land bar too — is hidden for THIS capture and put back exactly
	// as it was. Only here: the Save dialog's copy goes through captureViewRGBA as it is.
	std::vector<std::pair<vtkProp *, int>> hidden;
	auto hide = [&](vtkProp *p) {
		if (!p) return;
		hidden.push_back({ p, p->GetVisibility() });
		p->SetVisibility(0);
	};
	hide(s->bar);          hide(s->barTicks);
	for (auto &ta : s->barLabels) hide(ta);
	hide(s->aquaLandBar);  hide(s->aquaLandBarTicks);
	for (auto &ta : s->aquaLandBarLabels) hide(ta);
	// …and the GIZMO: an interaction handle (the VE cone and its "z x" readout on the globe), chrome of the
	// window, not part of the figure. Its actors are only read and restored here; setGizmoVisible stays
	// the one thing that decides what the gizmo shows.
	if (Gizmo *g = s->giz) {
		hide(g->shaft);  hide(g->vcone);  hide(g->shaftH);  hide(g->harrow);  hide(g->ring);
		hide(g->label);  hide(g->azLabel);  hide(g->inclLabel);
	}
	vtkSmartPointer<vtkImageData> full = captureViewRGBA(s, 2);
	for (auto &h : hidden) h.first->SetVisibility(h.second);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();   // the window, as it was
	if (!full) return 0;
	int dims[3]; full->GetDimensions(dims);
	if (dims[0] < 2 || dims[1] < 2 || full->GetNumberOfScalarComponents() != 4) return 0;
	const int cw = dims[0], ch = dims[1];
	unsigned char *buf = new unsigned char[size_t(cw) * size_t(ch) * 4];
	for (int row = 0; row < ch; ++row) {
		auto *src = static_cast<unsigned char*>(full->GetScalarPointer(0, row, 0));
		std::memcpy(buf + size_t(ch - 1 - row) * size_t(cw) * 4, src, size_t(cw) * 4);  // bottom-up -> top-first
	}
	*outRgb = buf; *outW = cw; *outH = ch;
	return 1;
}

// Put what this window SHOWS on the system clipboard, background transparent — the same call the
// Save dialog's "Copy to Clipboard" button makes (sceneCopyViewToClipboard, 87_vtkio.cpp). One
// implementation, two doors. Returns 1 on success.
GMTVTK_API int gmtvtk_copy_view_clipboard_h(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	std::string err;
	return sceneCopyViewToClipboard(s, err) ? 1 : 0;
}

// Free a buffer returned by gmtvtk_capture_rect_rgb / gmtvtk_capture_rect_databaked /
// gmtvtk_capture_view_rgba.
GMTVTK_API void gmtvtk_free_rgb(unsigned char *buf) { delete[] buf; }

// THE TSUNAMI LAYER PICTURE, handed to the host: the very pixels the layer is lit with
// (aquaBakeNodes, 40_shading.cpp — each side through the plain-grid bake from its own surface), so
// "Rendered image", "Water side" and "Land side" show the layer and never a second picture of it.
// `side`: -1 = the whole layer; 0 = the water alone, 1 = the land alone (the other side's nodes are
// painted with the Preferences NaN colour). nx*ny RGB, FIRST ROW NORTH. Caller frees with
// gmtvtk_free_rgb. Returns 1, or 0 when the window has no tsunami layer.
GMTVTK_API int gmtvtk_aqua_layer_rgb_h(void *handle, int side, unsigned char **outRgb, int *oW, int *oH) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !outRgb || !oW || !oH) return 0;
	std::vector<unsigned char> px;
	if (!aquaBakeNodes(s, px)) return 0;
	const int nx = s->gnx, ny = s->gny;
	const bool haveMask = s->aquaLandMask.size() == (size_t)nx * ny;
	const unsigned char nan[3] = { (unsigned char)(s->nanColor[0] * 255.0 + 0.5),
	                               (unsigned char)(s->nanColor[1] * 255.0 + 0.5),
	                               (unsigned char)(s->nanColor[2] * 255.0 + 0.5) };
	unsigned char *buf = new unsigned char[(size_t)nx * ny * 3];
	for (int r = 0; r < ny; ++r)
		for (int c = 0; c < nx; ++c) {
			const size_t i = (size_t)r * nx + c;
			unsigned char *d = buf + ((size_t)(ny - 1 - r) * nx + c) * 3;   // row 0 south -> row 0 north
			const bool land = haveMask && s->aquaLandMask[i] != 0;
			if (side >= 0 && land != (side == 1)) { d[0] = nan[0]; d[1] = nan[1]; d[2] = nan[2]; continue; }
			d[0] = px[4*i]; d[1] = px[4*i+1]; d[2] = px[4*i+2];
		}
	*outRgb = buf; *oW = nx; *oH = ny;
	return 1;
}

// METHOD 1 ON ONE TSUNAMI SIDE: VTK's own render of that side's surface, pushed by the host (which
// renders it offscreen, `_pbr_capture`) as the side's picture — ExternShade::rgb, taken as it is by
// aquaBakeNodes. `rgb` is nx*ny RGB, FIRST ROW NORTH, over the layer's own nodes; NULL clears it.
// Lives in the side's ExternShade, so any other method chosen for the side drops it.
GMTVTK_API int gmtvtk_aqua_set_side_rgb_h(void *handle, int side, const unsigned char *rgb, int nx, int ny) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	ExternShade &E = (side == 1) ? s->shadeInLand : s->shadeIn;
	E = ExternShade();
	if (rgb && nx == s->gnx && ny == s->gny && nx > 1 && ny > 1) {
		E.nx = nx;  E.ny = ny;
		E.x0 = s->gx0;  E.x1 = s->gx1;  E.y0 = s->gy0;  E.y1 = s->gy1;
		E.model = 1;
		E.owner = activeGridName(s);
		E.rgb.resize((size_t)nx * ny * 3);
		for (int r = 0; r < ny; ++r)                          // row 0 north -> row 0 south
			memcpy(E.rgb.data() + (size_t)r * nx * 3, rgb + (size_t)(ny - 1 - r) * nx * 3, (size_t)nx * 3);
	}
	applyShading(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return E.rgb.empty() && rgb ? 0 : 1;
}

// THE METHOD ONE TSUNAMI SIDE IS LIT WITH, as the viewer holds it — the ONE record of it. 1 = a
// pushed render, 2/3/4 = a loaded reflectance (its model), 5 grdimage, 6 Lambert, 7 the PBR bake,
// 0 = unlit. The host asks this at every slice instead of keeping a copy that a dialog pick made in
// C++ never updates (which is how 7 picked in the dialog came back as 1 on the next layer).
GMTVTK_API int gmtvtk_aqua_side_method_h(void *handle, int side) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	const ExternShade &E = (side == 1) ? s->shadeInLand : s->shadeIn;
	if (haveExternRGB(E)) return 1;
	if (haveExternShade(E)) return E.model;
	const AquaSideShade &own = (side == 1) ? s->aquaLandShade : s->aquaWaterShade;
	const AquaSideShade A = own.valid ? own : snapshotShade(s);
	if (A.useHillshade) return A.hillGrd ? 5 : 6;
	return A.litBake ? 7 : 0;
}

// "Sat img" on a tsunami layer: the land side shows the satellite picture as it is (aquaBakeNodes).
GMTVTK_API void gmtvtk_aqua_set_land_plain_h(void *handle, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	s->aquaLandPlain = (on != 0);
	applyShading(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// The light ONE tsunami side is drawn with, for the host's method-1 render of it: sun azimuth,
// elevation, roughness, metallic, key and fill intensity (out6). The side's own snapshot — the same
// numbers aquaBakeNodes lights it with — so the render and the bake cannot be aimed differently.
GMTVTK_API int gmtvtk_aqua_side_light_h(void *handle, int side, double *out6) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !out6) return 0;
	const AquaSideShade &own = (side == 1) ? s->aquaLandShade : s->aquaWaterShade;
	const AquaSideShade A = own.valid ? own : snapshotShade(s);
	out6[0] = A.lightAz;  out6[1] = A.lightEl;  out6[2] = A.roughness;
	out6[3] = A.metallic; out6[4] = A.lightIntensity;  out6[5] = A.fillIntensity;
	return 1;
}

// Re-frame ONE RASTER's OWN axes + the camera onto an arbitrary world bbox (x0,x1,y0,y1 -- plain
// data coordinates). SACRED_LAW.md Raster-own-axes law + derived-variable axes law: a crop, an RTP,
// a grdgravmag3d anomaly is a NEW quantity in ITS OWN units, so it is framed and numbered in ITS OWN
// limits -- and it does that by moving ITS OWN set, never a window-level box that the layer it was
// derived FROM would have to share. `axesForName` picks the set from the Scene Objects label the
// host already addresses layers by; nameless (nullptr) means "the raster on display", resolved
// through the SAME resolveActiveGrid the colorbar and the hover readout use.
//
// `keepMargin`: images keep their axis tick LABELS on screen with a margin (fill=0.84 -- the SAME
// value gmtvtk_view_grid's own referenced-image path already uses, 90_c_api.cpp's imode==1 branch)
// instead of grids' own edge-to-edge fill=1.0 (which deliberately pushes labels off-screen -- see
// fitSnapView's own comment; that is correct, EXISTING behaviour for grids, not something to
// change). Passing the wrong one for an image wiped its axis labels entirely -- found live 2026-07-21.
//
// The camera-fit maths itself lives in ONE place, `cameraFitToScaledBBox` (10_geometry.cpp) -- this
// function is that PLUS the per-raster frame bookkeeping; the Link tool's cross-window sync
// (57_swipe.cpp) calls the camera-only half directly, since it must never touch the PARTNER
// window's own axes.
// `moveCamera` = 0 re-frames the AXES only and leaves the camera exactly where the user put it.
// One implementation with a flag, never a second reframe path: a depth-bearing OVERLAY (a seismicity
// catalog, whose hypocentres hang below the map) needs the Z box grown so the cloud is inside the
// frame, but moving the view it lands on would re-zoom the map out from under the user — the same
// fault as the old post-plot fitSnapView snap. A raster taking over the window still passes 1.
static void sceneReframeSet(Scene *s, AxesSet *A, double x0, double x1, double y0, double y1,
                            double z0, double z1, int geog, int keepMargin, int moveCamera = 1) {
	if (!sceneAlive(s) || !s->ren || !s->widget || !A) return;
	// The raster's own frame, in TRUE data coordinates. Everything downstream (the cube box, the
	// tick billboards, the axis names) reads it from HERE, so there is exactly one place a raster's
	// axes can be told what they annotate.
	axesSetFrame(*A, x0, x1, y0, y1, z0, z1, geog);
	if (!A->built) axesShow(s, *A);            // first framing of a set built on a blank canvas
	double b[6]; axesScaledBox(s, *A, b);
	if (b[5] <= b[4]) b[5] = b[4] + 1.0;       // degenerate-Z guard, same as axesSetBounds' own
	// The base surface's set doubles as the window's data-frame bookkeeping (s->x0..y1 feed the hover
	// readout's clamp and sceneVisibleRegion). Keep it in step ONLY when it is the base set being
	// framed -- an extra's frame is its own business and must never rewrite the window's.
	if (A == &s->baseAxes) { s->x0 = x0; s->x1 = x1; s->y0 = y0; s->y1 = y1; }
	// Camera fit: the VIEW is genuinely shared (one window, one camera), so pointing it at the raster
	// the user just loaded is not axis state and does not violate the law -- no other raster's AXES
	// are touched, only what the single camera happens to be looking at.
	s->viewBoundsOverride = true;              // camera/gizmo bounds follow the framed raster
	for (int i = 0; i < 6; ++i) s->viewBounds[i] = b[i];
	s->viewBoundsLive  = true;                 // ...at ITS current scale, not this moment's (viewBoundsFromOwner)
	s->viewBoundsOwner = A->owner;
	if (moveCamera) cameraFitToScaledBBox(s, b, keepMargin != 0);
	// The scene's depth extent just changed. Without re-deriving the near/far planes, a camera left
	// where it was (moveCamera=0, the Z-grow path) keeps a clipping range cut for the OLD bounds and
	// silently culls geometry that is still visible, still in the renderer and still checked in the
	// panel. cameraFitToScaledBBox does this itself; the no-move path never did.
	else if (s->ren) s->ren->ResetCameraClippingRange();
	rebuildAxisLabels(s);                      // every set redrawn from its OWN frame
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Grow the DISPLAYED raster's Z frame so it contains [z0,z1], leaving X/Y and THE CAMERA untouched.
// For a depth-bearing overlay: a seismicity catalog's hypocentres hang tens of km below a regional
// grid whose own box is a few km tall, so without this the cloud is drawn correctly and sits outside
// the axes cube where nothing can see it. Only grows, never shrinks — an overlay may not take frame
// away from the raster — and never touches X/Y (SACRED_LAW.md vector-import law: an overlay does not
// re-frame the map it lands on; its DEPTH, however, has to be inside the box to exist on screen).
GMTVTK_API void gmtvtk_grow_z_frame_h(void *handle, double z0, double z1) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	// ONLY A GRID HAS A Z FRAME. Asked through the SAME resolver the Z axis, the colour bar and the
	// hover readout use (resolveActiveGrid), never off whatever axes set happens to be active: on an
	// IMAGE window (a Base Map) the active set can resolve to the BASE — the blank scaffold plane an
	// image window carries — whose synthetic 0..1 Z passes the "has a Z range" test below and is not
	// data at all. Growing that fake frame down to a hypocentre depth (-600 km) rebuilt the window's
	// bounds hundreds of km tall, and everything in the main renderer fell outside the camera's
	// clipping range: a blank canvas with the axes billboards (overlay renderer) still drawn, and
	// Scene Objects still showing image + symbols checked. Reported as "the second plot deletes the
	// basemap image and shows no circles" — second, because the first plot resolved to the image's
	// own set and was stopped by the degenerate-Z guard.
	ActiveGrid ag = resolveActiveGrid(s);
	if (!ag.valid) return;                     // no grid on display -> no Z frame to grow, full stop
	AxesSet *A = axesForActive(s);
	if (!A) return;
	// A raster with NO Z range of its own — an image, whose zmin==zmax — has no vertical frame to
	// extend: stretching its degenerate box down to a hypocentre depth blows the whole scene up (the
	// picture vanishes and the axes run to hundreds of km). An overlay may only GROW a real Z frame,
	// never invent one.
	if (!(A->z1 > A->z0)) return;
	const double nz0 = std::min(A->z0, z0), nz1 = std::max(A->z1, z1);
	if (nz0 == A->z0 && nz1 == A->z1) return;               // already contains it
	sceneReframeSet(s, A, A->x0, A->x1, A->y0, A->y1, nz0, nz1, A->geog, 0, /*moveCamera=*/0);
}

// Z-EXPLICIT form, addressed BY NAME. A MESH layer (a VTK .vtp surface, a GMTfv solid) has no grid
// data layer at all, so no resolver can speak for its Z and the caller supplies it.
GMTVTK_API void gmtvtk_reframe_named_h(void *handle, const char *name,
                                       double x0, double x1, double y0, double y1,
                                       double z0, double z1, int geog, int keepMargin) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	sceneReframeSet(s, axesForName(s, name), x0, x1, y0, y1, z0, z1, geog, keepMargin);
}

// Z-EXPLICIT form for the raster currently on display (the crop / derive tools, which have just made
// their result the visible one). Not a second implementation -- the same body, with the set resolved
// by display instead of by name.
GMTVTK_API void gmtvtk_reframe_z_h(void *handle, double x0, double x1, double y0, double y1,
                                   double z0, double z1, int keepMargin) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	AxesSet *A = axesForActive(s);
	sceneReframeSet(s, A, x0, x1, y0, y1, z0, z1, A ? A->geog : activeGridGeog(s), keepMargin);
}

// Z comes from the ACTIVE grid (activeGridZRange), NOT s->zmin/zmax: the caller of this form is
// always a DERIVED grid variable, which carries its own units, so the base surface's range would box
// and label it wrong (SACRED_LAW.md derived-variable axes law, Z half). Falls back to the base range
// when no grid layer resolves (image / cloud / solid window).
// Window's currently displayed raster (grid/image) footprint, in plain DATA coordinates (W,E,S,N)
// -- the SAME bounds source axes/reframe/hover already read (surfGetBounds, 10_geometry.cpp), just
// un-scaled back from xfac-baked screen space (same un-scale sceneReframeToContent above uses) --
// plus the WINDOW's own geographic flag (activeGridGeog, the SAME source syncAxisNames uses to pick
// lon/lat vs X/Y axis names). Used by drop.jl to CLIP a dropped table to what is actually on screen
// before overlaying it -- "on top of the image" means bounded BY it, never sprawling past its edges
// (e.g. a whole-earth station catalog dropped on a regional grid). The geographic flag MUST come
// from the WINDOW, not the dropped table's own (often absent) proj metadata -- a plain ASCII x,y
// file carries no proj4/wkt of its own, so asking the table "are you geographic?" answered "no" even
// while sitting on top of a geographic image, silently skipping GMT's periodic-longitude clip
// (`f=:g`) and corrupting the clip for any table crossing the 180°/0° meridian. Returns 0 (outputs
// untouched) if the window has no bounds yet (unbuilt empty launcher) -- the caller then skips the
// clip, not fails the drop.
GMTVTK_API int gmtvtk_get_display_bounds_h(void *handle, double *out4, int *outGeog) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !out4) return 0;
	// NOTHING REAL ON DISPLAY -> no bounds, exactly as the doc above promises ("Returns 0 if the
	// window has no bounds yet"). An emptyStart launcher carries a HIDDEN 0..1 PLACEHOLDER surface,
	// and surfGetBounds happily reports that unit square: callers that CLIP to these bounds (a
	// dropped table, a seismicity catalog) then cut their whole dataset against a 1x1 degree box at
	// the origin and put nothing on screen. `has_surface` (scene state) and gmtvtk_has_surface_h
	// already judge a window by this same `surf && !emptyStart` rule — this hook was the one place
	// that did not, and answered for scenery that is not there.
	const bool realBase  = (s->surf && !s->emptyStart) || (s->drape && s->drape->GetVisibility());
	bool realExtra = false;
	for (auto &ex : s->extras)
		if ((ex.actor && ex.actor->GetVisibility()) || (ex.drape && ex.drape->GetVisibility())) { realExtra = true; break; }
	if (!realBase && !realExtra) return 0;
	double b[6]; surfGetBounds(s, b);
	const double xf = (s->xfac != 0.0) ? s->xfac : 1.0;
	out4[0] = b[0] / xf; out4[1] = b[1] / xf; out4[2] = b[2]; out4[3] = b[3];
	if (outGeog) *outGeog = activeGridGeog(s);
	return 1;
}

GMTVTK_API void gmtvtk_reframe_h(void *handle, double x0, double x1, double y0, double y1, int keepMargin) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	double zlo = s->zmin, zhi = s->zmax;
	activeGridZRange(s, zlo, zhi);
	gmtvtk_reframe_z_h(handle, x0, x1, y0, y1, zlo, zhi, keepMargin);
}

// Re-frame the window onto the content it actually holds NOW (forward-declared in 10_geometry.cpp for
// `sceneClearViewOverride`, which calls it after releasing a derived variable's frame pin). Bounds
// come from `surfGetBounds` — which, with the pin gone, reports the real remaining actors — and are
// un-scaled back to data coordinates because gmtvtk_reframe_z_h takes plain data limits. `keepMargin`
// follows the house convention: a picture keeps the margin that holds its tick labels on screen, a
// grid fills edge-to-edge (see gmtvtk_reframe_z_h's own note).
static void sceneReframeToContent(Scene *s) {
	if (!sceneAlive(s) || !s->ren) return;
	double b[6]; surfGetBounds(s, b);
	const double xf = (s->xfac != 0.0) ? s->xfac : 1.0;
	const double zs = sceneZScale(s);
	const double zf = (zs != 0.0) ? zs : 1.0;
	double zlo, zhi;
	const bool hasGrid = activeGridZRange(s, zlo, zhi);
	gmtvtk_reframe_z_h(s, b[0] / xf, b[1] / xf, b[2], b[3], b[4] / zf, b[5] / zf, hasGrid ? 0 : 1);
	s->viewBoundsOverride = false;     // reframe re-pins it; the "override" now IS the real content
}

// A NEWLY LOADED element has arrived in this window: make it the thing on display. ONE function for
// the whole "a new file/variable landed" transition, called by every load path so none of them can
// drift (SACRED_LAW.md derived-variable display law + group-uncheck law):
//
//   * every OTHER data layer (base surface, grids, images, meshes) is hidden -> its Scene Objects
//     group and every child row re-read the live actor visibility and show unchecked
//   * `name` is made visible and checked
//   * the axes cube + camera re-frame onto the NEW element's OWN bbox, X, Y *and* Z -- a new
//     quantity in its own units never wears the previous layer's frame
//   * Scene Objects is unfolded so the new row is actually on screen, never hidden in a closed group
//
// `hasBbox` == 0 skips only the re-frame (caller has no meaningful extent, e.g. a bare table).
// `keepMargin` follows gmtvtk_reframe_h's convention: 1 for images (keeps tick labels on screen),
// 0 for grids (edge-to-edge, the existing grid convention).
// A change of the HORIZONTAL coordinate kind (Tools > Project: degrees in, metres out) re-derives
// the window's horizontal drawing basis. X AND Y ONLY — **Z IS NEVER TOUCHED HERE**.
//
// The scene is drawn in the scaled space (xfac, 1, zfac*ve):
//   xfac  makes the x axis physically right against y — cos(midlat) for degrees, 1 for metres
//   zfac  is sceneZRef(): horizontal span / active layer's z span — DERIVED, never a unit
//   ve    is the user's exaggeration (a dimensionless fraction) and is THEIRS: never reset here
// So this touches xfac and nothing else. `zfac` follows on its own, because reprojecting changes
// the horizontal span it is measured against and applyVE re-derives it; `ve` means the same thing
// before and after (the relief still spans the same fraction of the map), which is the whole point
// of it being dimensionless.
//
// It MUST run BEFORE the re-frame, never after: sceneReframeSet pins `viewBounds` in SCALED units
// and fits the camera to them, so scales changed afterwards leave the camera and the axes box
// describing a box the geometry no longer occupies — which renders as a speck with the near/far
// planes slicing a depth slab out of the surface.
//
// Symbol layers carry x*xfac in their own points (addSymbols), so they are re-baked by the ratio;
// every other actor takes the new scale from applyVE.
static void sceneRederiveScales(Scene *s, int geographic,
                                double x0, double x1, double y0, double y1) {
	if (!sceneAlive(s)) return;
	(void)x0; (void)x1;                       // the horizontal basis needs the latitude band only
	const double xfac = geographic
	                  ? std::max(1e-6, std::cos(0.5 * (y0 + y1) * vtkMath::Pi() / 180.0)) : 1.0;
	const double old = (s->xfac != 0.0) ? s->xfac : 1.0;
	s->xfac = xfac;                           // zfac follows via applyVE; ve is untouched — see above
	s->scaleGeog = geographic ? 1 : 0;
	const double k = xfac / old;
	if (k != 1.0) {
		for (auto &sl : s->symbols) {
			vtkPolyData *pd = symInputPD(sl);
			vtkPoints *p = pd ? pd->GetPoints() : nullptr;
			if (!p) continue;
			for (vtkIdType i = 0, np = p->GetNumberOfPoints(); i < np; ++i) {
				double q[3]; p->GetPoint(i, q);
				p->SetPoint(i, q[0] * k, q[1], q[2]);
			}
			p->Modified(); pd->Modified();
		}
	}
	applyVE(s);                            // every actor re-scaled; axes redrawn from their own frames
	s->ren->ResetCameraClippingRange();    // the scene's depth extent just changed by orders of magnitude
}

GMTVTK_API void gmtvtk_show_new_element_h(void *handle, const char *name,
                                          double x0, double x1, double y0, double y1,
                                          double z0, double z1, int hasBbox, int keepMargin) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	const std::string keep = name ? name : "";
	// A LAYER transition, so it moves whole layers: actor + drape + that layer's own axes intent, through
	// the one function every programmatic layer hide uses. The axes have to be switched off EXPLICITLY
	// here — they are no longer suppressed as a side effect of the surface being invisible, because the
	// "Surface" child row must hide the surface and nothing else (SACRED_LAW.md).
	for (auto &ex : s->extras)
		rasterLayerSetVisible(s, ex, ex.name == keep);
	if (surfProp(s) && s->surfName != keep)           // the window's own base layer is a layer too
		baseLayerSetVisible(s, false);
	else if (surfProp(s)) {
		// ... and when the base IS the element being adopted, it is CHECKED BACK ON. Without this the
		// transition could only ever hide the base, so aiming it at the base (putting the ORIGINAL back
		// after a derive -- illumination's "Remove", any future undo) showed nothing at all. An extra
		// keep-target is already switched on by the loop above; the base has to be too, or the one
		// shared transition is only half a transition for one layer out of all of them.
		baseLayerSetVisible(s, true);
	}
	// A MESH is a 3-D body: seen through the flat-2D top-down orthographic camera a cube is just a
	// square. Switch the window to the 3-D view it would have opened in on its own, through the ONE
	// 2D<->3D function (sceneSetFlat2D) — never inlined camera maths. Done BEFORE the re-frame, whose
	// camera fit must run against the view mode the element ends up being shown in.
	bool wantsPerspective = s->fvSolid && s->surfName == keep;
	for (auto &ex : s->extras) if (ex.name == keep && ex.isMesh) wantsPerspective = true;
	if (wantsPerspective && s->flat2d) sceneSetFlat2D(s, false);
	// Frame the axes OF THE RASTER THAT JUST ARRIVED — resolved BY NAME, so this transition can only
	// ever move that one raster's own set (SACRED_LAW.md Raster-own-axes law). Every other raster in
	// the window keeps the axes it owns, framed to its own limits, ready to be correct the moment it
	// is checked back on: that is what makes re-showing an earlier layer impossible to get wrong.
	// Its geographic flag comes from the raster too, so the axis NAMES follow the data, not the window.
	if (hasBbox) {
		AxesSet *A = axesForName(s, name);
		int geog = s->baseGeog;
		for (auto &ex : s->extras) if (ex.name == keep) geog = ex.geog;
		// A change of COORDINATE KIND (degrees <-> projected) invalidates the window's drawing
		// scales. Re-derive them from THIS element FIRST, so the re-frame below pins its scaled
		// view bounds and fits the camera in the space the geometry actually ends up in.
		const int basis = (s->scaleGeog >= 0) ? s->scaleGeog : s->baseGeog;
		if (geog != basis) sceneRederiveScales(s, geog, x0, x1, y0, y1);
		sceneReframeSet(s, A, x0, x1, y0, y1, z0, z1, geog, keepMargin);
	}
	refreshGridColorbar(s);          // bar + hover readout follow whatever is now the visible layer
	rebuildSceneObjects(s);          // every row's checked state re-read from the live actors
	unfoldSceneObjects(s);           // ... and the panel actually open, so the new row is visible
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Add a POLYGON MESH (a VTK .vtp/.vtu surface, a GMTfv solid) into an EXISTING window as its own
// Scene Objects layer -- the mesh counterpart of gmtvtk_add_surface_h. Built with the SAME makeFvMesh
// the fv viewer uses, hung in the window's own scaled space (xfac, 1, zfac*ve) like every other extra
// so it tracks VE, and given a stacking rank off the same unified pile. Starts HIDDEN, exactly like a
// dropped grid does; the caller's gmtvtk_show_new_element_h is what puts it on screen.
// Returns 1 / 0.
GMTVTK_API int gmtvtk_add_mesh_h(void *handle, const double *xyz, int nv, const int *sides, int nfaces,
                                 const int *indices, const unsigned char *facergb,
                                 const unsigned char *vertrgb,
                                 const double *cz, const double *crgb, int ncolor,
                                 int geog, double zscale, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !xyz || nv <= 0 || !sides || !indices || nfaces <= 0) return 0;
	double zmin, zmax;
	auto pd = makeFvMesh(xyz, nv, sides, nfaces, indices, facergb, vertrgb, nullptr, zmin, zmax);
	// The SAME colouring rule the promote door obeys -- this one used to take no colours at all, so
	// the very same mesh arrived coloured when it promoted an empty launcher and height-shaded when
	// it landed as an extra. That is a shared operation behaving differently by entry door
	// (SACRED_LAW.md), and it is why `facergb`/`vertrgb` are here.
	const bool direct  = (facergb != nullptr);
	const bool vdirect = (!direct && vertrgb != nullptr);

	vtkSmartPointer<vtkScalarsToColors> lut;
	if (cz && crgb && ncolor > 0) {
		lut = makeGridCTF(s, cz, crgb, ncolor);		// NaN fill colour applied by construction
	}
	else {
		vtkNew<vtkLookupTable> t;
		t->SetHueRange(0.667, 0.0); t->SetNumberOfTableValues(256); t->SetRampToLinear();
		t->SetTableRange(zmin, zmax); t->Build(); lut = t;
	}
	vtkNew<vtkPolyDataNormals> fn;                 // faceted normals: sharp solid edges, like view_fv
	fn->SetInputData(pd);
	fn->SplittingOn(); fn->SetFeatureAngle(30.0); fn->ConsistencyOn();
	vtkNew<vtkPolyDataMapper> map;
	// Per-VERTEX colours are smooth by definition, so they keep the mesh's own normals rather than
	// the 30-degree split -- the same choice gmtvtk_view_fv makes for the same reason.
	if (vdirect) map->SetInputData(pd);
	else         map->SetInputConnection(fn->GetOutputPort());
	map->SetLookupTable(lut); map->SetScalarRange(zmin, zmax);
	map->ScalarVisibilityOn();
	fvApplyColorMode(map, direct, vdirect, false);

	ExtraObj ex;
	ex.isMesh = true;
	// THIS mesh's own vertical scale (GMTfv.zscale: metres of height against degrees of lon/lat), as its
	// layer VE -- what the promote door makes Scene::ve. Left at 1, a lon/lat mesh added beside another
	// stood metres tall on a footprint of degrees, and the adopt framed the window on that needle.
	ex.ve = (zscale > 0.0 && std::isfinite(zscale)) ? zscale : 1.0;
	ex.actor = vtkSmartPointer<vtkActor>::New();
	ex.actor->SetMapper(map);
	ex.actor->GetProperty()->SetInterpolationToPBR();
	ex.actor->GetProperty()->SetMetallic(0.0);
	ex.actor->GetProperty()->SetRoughness(0.45);
	ex.actor->SetScale(s->xfac, 1.0, s->zfac * ex.ve);   // this layer's own VE
	ex.actor->SetVisibility(0);
	s->ren->AddActor(ex.actor);
	ex.name = (name && name[0]) ? name : ("Mesh " + std::to_string((int)s->extras.size() + 1));
	ex.gstack = s->vecSeq++;                       // unified pile: newest layer lands on top
	ex.tag    = ++s->gridTagSeq;
	// THIS mesh's own x,y kind, set at the door: the adopt (gmtvtk_show_new_element_h) compares it with
	// the window's and re-derives the window's scales on a mismatch, so a lon/lat mesh left at 0 here
	// turned a lon/lat window cartesian and drew every layer in it at the wrong x and z scale.
	ex.geog   = geog ? 1 : 0;
	// A layer added HIDDEN starts with its axes intent OFF, matching it. The axes are drawn from that
	// intent alone now (rebuildAxisLabels), so a default-true `shown` would box an empty frame around a
	// layer that is not on screen yet; the caller's gmtvtk_show_new_element_h turns both on together.
	ex.ax.shown = (ex.actor && ex.actor->GetVisibility() != 0);
	ex.ax.owner = ex.tag;                    // THIS layer's axes ride THIS layer's VE, nobody else's
	s->extras.push_back(ex);
	{
		// A mesh is a raster layer in this respect too: it gets ITS OWN axes, framed to its own XY
		// footprint and its own z range (SACRED_LAW.md Raster-own-axes law). Its bbox comes from the
		// built geometry, since a mesh carries no grid header.
		ExtraObj &ne = s->extras.back();
		double mb[6]; pd->GetBounds(mb);
		axesSetFrame(ne.ax, mb[0], mb[1], mb[2], mb[3], zmin, zmax, ne.geog);
		axesBuild(s, ne.ax, true);
	}
	applyGridStacking(s);
	rebuildSceneObjects(s);
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// ISO-SURFACE of a 3-D cube (a tomography model, an earthquake-count volume): the surface where the
// cube's value crosses `level`. It is extracted here and handed to gmtvtk_add_mesh_h VERBATIM, so it
// IS a mesh layer -- the one mesh element, with its Scene Objects row, properties, Remove and its own
// VE -- never a second kind of surface with a display path of its own (SACRED_LAW.md).
//
// The cube is read WHERE IT LIES (grid memory-layout law): layer k starts at k*nx*ny and is addressed
// through gridLay(nx, ny, zlayout) exactly like a grid. `xc`/`yc`/`zc` are the NODE coordinates (nx, ny,
// nz values), so an irregular z (tomography layers) is taken as it is: the cube is a rectilinear grid,
// not an image. `rgb` is the surface colour (3 bytes), `opacity` 0..1, `geog` != 0 names its axes lon/lat.
// Returns 1; 0 on a dead window or bad input; -1 when the cube never crosses `level`.
GMTVTK_API int gmtvtk_add_isosurface_h(void *handle, const float *cube, int nx, int ny, int nz, int zlayout,
                                       const double *xc, const double *yc, const double *zc,
                                       double level, const unsigned char *rgb, double opacity, int geog,
                                       const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !cube || !xc || !yc || !zc || !rgb || nx < 2 || ny < 2 || nz < 2) return 0;
	vtkNew<vtkRectilinearGrid> rg;
	rg->SetDimensions(nx, ny, nz);
	vtkNew<vtkDoubleArray> ax, ay, az;
	for (int i = 0; i < nx; i++) ax->InsertNextValue(xc[i]);
	for (int j = 0; j < ny; j++) ay->InsertNextValue(yc[j]);
	for (int k = 0; k < nz; k++) az->InsertNextValue(zc[k]);
	rg->SetXCoordinates(ax);
	rg->SetYCoordinates(ay);
	rg->SetZCoordinates(az);
	vtkNew<vtkFloatArray> val;
	val->SetNumberOfTuples((vtkIdType)nx * ny * nz);
	const GridLay lay = gridLay(nx, ny, zlayout);
	const size_t layer = (size_t)nx * (size_t)ny;
	vtkIdType p = 0;
	for (int k = 0; k < nz; k++) {
		const float *zk = cube + (size_t)k * layer;
		for (int j = 0; j < ny; j++)
			for (int i = 0; i < nx; i++) val->SetValue(p++, lay.at(zk, i, j));
	}
	rg->GetPointData()->SetScalars(val);
	vtkNew<vtkContourFilter> cf;
	cf->SetInputData(rg);
	cf->SetValue(0, level);
	cf->ComputeNormalsOff();
	cf->ComputeScalarsOff();
	cf->Update();
	vtkPolyData *pd = cf->GetOutput();
	vtkCellArray *polys = pd ? pd->GetPolys() : nullptr;
	const vtkIdType nv = pd ? pd->GetNumberOfPoints() : 0;
	if (nv == 0 || !polys || polys->GetNumberOfCells() == 0) return -1;
	std::vector<double> xyz((size_t)nv * 3);
	for (vtkIdType i = 0; i < nv; i++) pd->GetPoint(i, &xyz[(size_t)i * 3]);
	std::vector<int> sides, idx;
	vtkIdType npts;
	const vtkIdType *ids;
	for (polys->InitTraversal(); polys->GetNextCell(npts, ids); ) {
		sides.push_back((int)npts);
		for (vtkIdType a = 0; a < npts; a++) idx.push_back((int)ids[a]);
	}
	// One colour for every face: the mesh door's DIRECT-colour path, which also gives the surface the
	// mesh's own smoothed normals (split only at sharp creases).
	std::vector<unsigned char> frgb(sides.size() * 3);
	for (size_t f = 0; f < sides.size(); f++) {
		frgb[3 * f] = rgb[0]; frgb[3 * f + 1] = rgb[1]; frgb[3 * f + 2] = rgb[2];
	}
	const int ok = gmtvtk_add_mesh_h(handle, xyz.data(), (int)nv, sides.data(), (int)sides.size(), idx.data(),
	                                 frgb.data(), nullptr, nullptr, nullptr, 0, geog, 1.0, name);
	if (ok && !s->extras.empty() && s->extras.back().actor)
		s->extras.back().actor->GetProperty()->SetOpacity(std::clamp(opacity, 0.0, 1.0));
	return ok;
}

// Open an EMPTY viewer window: a FULL-chrome launcher (menus + toolbar + 2-D map) that simply has
// no data yet -> a blank dark canvas, exactly as if a (still unloaded) image were about to show.
// It is built through buildAndShow (imageOnly => no colorbar) on a tiny placeholder plane that we
// then hide, so the window carries the real UI; drop a file (or use the toolbar Open button) to
// load data, which PROMOTES into a fresh full window (emptyStart -> gmtvtk_has_surface reports 0).
GMTVTK_API void *gmtvtk_open_empty(const char *title) {
	double zmin = 0.0, zmax = 1.0;
	const double x0 = 0.0, x1 = 1.0, y0 = 0.0, y1 = 1.0;
	float z[4] = {0, 0, 0, 0};
	auto pd = makeGridFromArray(z, 2, 2, x0, x1, y0, y1, zmin, zmax, /*triangulate=*/true);
	double xfac, zfac, ve0;
	computeScales(0, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0);
	Scene *s = buildAndShow(pd, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0, nullptr, nullptr, 0,
	                        nullptr, 0, 0, 0, 0, false, 0,
	                        title ? title : "i'GMT",
	                        /*objname=*/nullptr, /*imageOnly=*/true,
	                        /*gz=*/nullptr, /*gnx=*/0, /*gny=*/0, /*blankStart=*/true);
	if (!s)
		return nullptr;
	s->emptyStart = true;                    // hidden placeholder only -> drop promotes to a real window
	// (Scene Objects dock already starts folded with no flash, done in buildAndShow's blankStart block.)
	if (s->surf) s->surf->SetVisibility(0);  // hide the placeholder plane -> blank canvas
	axesHideAll(s->baseAxes);                // no axes until there is data
	if (s->giz) setGizmoVisible(*s->giz, false);

	// Same flat-2D state a bare image opens in (top-down ortho, drag-rotation locked, "Flat 2D"
	// button pressed), with the saved 3-D state primed for a later toggle.
	vtkCamera *cam = s->ren->GetActiveCamera();
	double fp[3]; cam->GetFocalPoint(fp);
	cam->SetViewUp(0.0, 1.0, 0.0);
	cam->SetPosition(fp[0], fp[1], fp[2] + 1.0);
	cam->ParallelProjectionOn();
	fitSnapView(s, /*topMode=*/true);
	s->flat2d = true;
	cam->GetPosition(s->sav_pos);
	cam->GetFocalPoint(s->sav_foc);
	s->sav_vup[0] = 0.0; s->sav_vup[1] = 1.0; s->sav_vup[2] = 0.0;
	s->sav_parallel = 0;
	s->sav_ve       = s->ve;
	s->sav_surfLit  = false;
	if (s->act2D) s->act2D->setChecked(true);

	s->win->statusBar()->showMessage("Drop a grid / image / table file here, or use the Open button");
	// Force VISIBLE even when the process was launched hidden (desktop shortcut via wscript style 0
	// sets STARTUPINFO SW_HIDE, which the first top-level window would otherwise inherit).
	s->win->setWindowState(s->win->windowState() & ~Qt::WindowMinimized);
	s->win->showNormal();
	s->win->raise();
	s->win->activateWindow();
	s->widget->renderWindow()->Render();
	return s;
}

// AN EMPTY WINDOW THE USER NEVER SEES — a staging area for a render that is only ever photographed.
//
// Aquamoto's "Combined image" puts the two halves up as two SURFACES and captures them, because
// method 1 IS VTK's GPU render and cannot exist in a CPU-composited picture. That staging window was
// a normal one: it appeared, white and empty, for the half-second the build took, then closed — a
// parasite window flashing on every press.
//
// It cannot simply be left unshown: the GL context a QVTKOpenGLNativeWidget renders through is
// created when the widget is first shown, so a window that was never shown has nothing to render
// with. It is therefore built and shown exactly as `gmtvtk_open_empty` builds it — one code path,
// never a second window builder (SACRED_LAW.md) — and then put where no screen is, with zero
// opacity as well, in the same call. The capture reads the BACK buffer, which does not care where
// the window sits.
//
// Caller closes it with `gmtvtk_close`, or keeps it and reuses it: reuse is what makes the cost zero
// after the first press.
GMTVTK_API void *gmtvtk_open_empty_offscreen(const char *title) {
	Scene *s = static_cast<Scene*>(gmtvtk_open_empty(title));
	if (!s || !s->win) return s;
	// NOT ONE OF THE USER'S WINDOWS, and it must not look like one. Off-screen and transparent is not
	// enough on Windows: a plain top-level still takes a TASKBAR BUTTON and an Alt-Tab slot, and the
	// taskbar's own thumbnail renders it — the user saw a second "i'GMT" he could not open, could not
	// close, and which kept the session (and its RAM) alive after every real window was gone.
	// Qt::Tool takes it out of both, and Scene::helperWindow takes it out of `g_openWindows` and has
	// it closed with the last real window.
	s->helperWindow = true;
	if (g_openWindows > 0) --g_openWindows;  // the shared builder counted it; a helper is not counted
	// NO setWindowFlags HERE. Qt::Tool would take the taskbar button away, but changing a window's
	// flags after it is shown DESTROYS AND RECREATES THE NATIVE WINDOW — and with it the GL context
	// this window exists to render through. That is not a cosmetic risk: this is the surface every
	// "Rendered image" is drawn on, once per slice. The taskbar button is instead dealt with by the
	// window not OUTLIVING its purpose: it is uncounted (above), closed with the last real window
	// (70_window.cpp) and torn down once it goes idle (`_aqua_stage_close!`, aquamoto.jl).
	s->win->setWindowOpacity(0.0);           // invisible even if a compositor ignores the move
	// -10000 LOGICAL, not -32000: Windows keeps window positions inside ±32768 PHYSICAL pixels, and at
	// 225% scaling -32000 became -72000 — Qt then printed a setGeometry refusal on every build. Still
	// far past the left of any real desktop.
	s->win->move(-10000, -10000);            // …and off every screen
	s->win->lower();
	return s;
}

// Add a grid/image dropped into an EXISTING window: build a CPT-coloured surface (or, with an
// image buffer, additionally a flat textured drape) actor, register it in the Scene Objects
// panel, and render. Aligns with the window's base scale (xfac/zfac/VE). `name` labels the row.
// Returns 1 on success, 0 if the handle is dead / inputs invalid / memory ran out. Out of memory is a
// std::bad_alloc: escaping this extern "C" export it would terminate the whole process, so it is
// caught here and reported as the same 0 every caller already treats as "not added".
// `geographic` (!=0 -> x,y are lon,lat) sits in the SAME argument slot as gmtvtk_promote_surface_h's,
// so the two calls read identically at every call site. It is per-GRID, not per-window: a window
// built around a geographic parent can perfectly well be showing a CARTESIAN derived grid (a
// gravmag3d anomaly computed with the dialog's "Geographic" unchecked has x,y in metres), and the
// axis NAMES follow the ACTIVE grid's flag — see activeGridGeog/syncAxisNames.
GMTVTK_API int gmtvtk_add_surface_h(void *handle, const float *z, int nx, int ny,
									double x0, double x1, double y0, double y1, int geographic,
									const double *cz, const double *crgb, int ncolor,
									const unsigned char *img, int iw, int ih, int ibands,
									int image_only, const char *name, int zlayout) try {   // zlayout: 0 = "BCB", !=0 = "TRB" (GridLay)
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !z || nx < 2 || ny < 2)
		return 0;
	double zmin = 0.0, zmax = 1.0;
	ExtraObj ex;
	const bool hasImg = (img && iw > 0 && ih > 0 && ibands > 0);
	std::vector<unsigned char> capBuf;                 // the image's texture within its budget (capImageTexture)
	if (hasImg) img = capImageTexture(img, iw, ih, ibands, capBuf);
	// THE SAME SURFACE A BASE GRID GETS. A plain grid opened FIRST is the base: a zoom pyramid of
	// makeGridTile tiles (each real node its own square when the grid has NaNs, a NaN node no square,
	// normals from each node's real full-res neighbours), refined as the camera moves. Opened SECOND it
	// used to be ONE makeGridFromArray mesh instead — a corner mesh that drops every cell touching a NaN,
	// lit by vtkPolyDataNormals, thinned to a node budget and never refined — so the same SST file lost
	// data at every cloud edge, was lit differently and stayed blurred on zoom, depending only on load
	// ORDER (SACRED_LAW.md). A plain grid now gets the base's pyramid (ExtraObj::lodRoot, refineExtraLod):
	// same quadtree, same refine test, same tile builder and switches. Its one bake runs only when the
	// set of tiles on screen changes, and that set is bounded by the screen, not by the grid.
	// A draped grid (hasImg) keeps makeGridFromArray: it needs texture coords, and the base's drape
	// path uses that same builder too. The layer's z is copied ONCE here and moved into ex.gridZ below.
	const bool plainGrid = !hasImg;
	vtkSmartPointer<vtkPolyData> pd;
	if (plainGrid) {
		ex.gridZ.set(z, nx, ny, zlayout);            // the host's buffer, read where it lies -- never a copy
		zmin = 1e30; zmax = -1e30;
		for (float v : ex.gridZ) if (!std::isnan(v)) { if (v < zmin) zmin = v; if (v > zmax) zmax = v; }
		if (zmin > zmax) { zmin = 0.0; zmax = 1.0; }
		for (float v : ex.gridZ) if (std::isnan(v)) { ex.gridHasNaN = true; break; }
		const double dx = (x1 - x0) / (nx - 1), dy = (y1 - y0) / (ny - 1);   // sceneSetGridLayer's spacing
		ex.lodRoot = buildQuadNode(0, nx - 1, 0, ny - 1, 0, x0, dx, y0, dy);   // the base's own pyramid
		ex.lodPD = vtkSmartPointer<vtkPolyData>::New();                       // tiles land here (refineExtraLod)
		pd = ex.lodPD;
	}
	else
		pd = makeGridFromArray(z, nx, ny, x0, x1, y0, y1, zmin, zmax, false, /*wantTC=*/true, zlayout,
		                       s->aquaWindow);

	vtkNew<vtkPolyDataNormals> norms;              // the draped path's normals (makeGridTile bakes its own)
	norms->SetInputData(pd);
	norms->SetFeatureAngle(90.0); norms->SplittingOff(); norms->ConsistencyOn();
	if (image_only && hasImg) {
		// A dropped IMAGE: no elevation, so it must NOT sit at z=0 slicing the relief. It rides a
		// horizontal plane that defaults to ON TOP of the surface (z = zmax + a small gap) and can be
		// re-ordered / draped via its Scene Objects properties menu (imageObjectMenu). The texture is
		// kept on the ExtraObj so the actor can be rebuilt flat<->draped without re-uploading pixels.
		vtkNew<vtkImageData> tex_img;
		tex_img->SetDimensions(iw, ih, 1);
		tex_img->AllocateScalars(VTK_UNSIGNED_CHAR, ibands);
		memcpy(tex_img->GetScalarPointer(), img, (size_t)iw * ih * ibands);
		ex.tex = newImageTexture();
		ex.tex->SetInputData(tex_img); ex.tex->InterpolateOn();
		// THE BYTES AS THEY ARE. Direct scalars alone does NOT do it for a one-byte picture: VTK's loader
		// maps any texture of < 3 components into a kept RGBA copy whatever the colour mode (measured
		// 2026-11-29, 12x the picture's size). newImageTexture (GreyTexture, 10_geometry.cpp) uploads it
		// as a 1-channel texture; for 3/4-band textures direct scalars is what VTK's own loader honours.
		ex.tex->SetColorModeToDirectScalars();
		ex.isImage = true;
		ex.bx0 = x0; ex.bx1 = x1; ex.by0 = y0; ex.by1 = y1;
		ex.zpos = imageTopZ(s);                    // default: clear of everything on screen, never at z=0
		imageRebuildActor(s, ex);                  // builds ex.actor (flat plane) + adds it to the renderer
	} else {
		// A grid: CPT-coloured surface (+ optional image drape on top).
		vtkSmartPointer<vtkScalarsToColors> lut;
		bool ctfRange = false;
		if (cz && crgb && ncolor > 0) {
			lut = makeGridCTF(s, cz, crgb, ncolor); ctfRange = true;
		}
		else {
			vtkNew<vtkLookupTable> t;
			t->SetHueRange(0.667, 0.0); t->SetNumberOfTableValues(256); t->SetRampToLinear();
			t->SetTableRange(zmin, zmax); t->Build(); lut = t;
		}
		applyNanColorToLut(lut, s->nanColor);   // paint this grid's NaN cells with the NaN fill colour
		vtkNew<vtkPolyDataMapper> map;
		// CONCRETE polydata with its normals already computed, exactly like the primary surface's
		// mapper carries — not a live pipeline connection. The relief-shade bake (hillshadeMapper)
		// reads the mapper's input directly; handing it an unexecuted filter output means no normals,
		// which is how an added layer ended up unshaded and blown out by PBR while the base beside it
		// was shaded correctly. One shape of mapper input for every grid, base or extra.
		if (plainGrid) map->SetInputData(pd);         // normals baked by makeGridTile, as on a base tile
		else { norms->Update(); map->SetInputData(norms->GetOutput()); }
		configureGridMapper(map, lut, zmin, zmax, ctfRange);
		ex.actor = vtkSmartPointer<vtkActor>::New();
		ex.actor->SetMapper(map);
		ex.actor->GetProperty()->SetInterpolationToPBR();
		ex.actor->GetProperty()->SetMetallic(0.0);
		ex.actor->GetProperty()->SetRoughness(0.45);
		ex.actor->SetScale(s->xfac, 1.0, s->zfac * ex.ve);   // this layer's own VE
		// A newly ADDED grid starts UNCHECKED (hidden): this function stacks a new grid on top of
		// whatever the window already shows, and two grids visible/checked at once is never wanted —
		// the user can't tell anything happened (they overlap) and it's confusing besides. The
		// Scene Objects "Surface" row checkbox mirrors this actor's own VTK visibility, so this ALONE
		// makes the row start unchecked, for every caller of this shared function (RTP, IGRF grid,
		// nested transplant, dropped grids, …) — same operation, same behaviour, no per-caller flag.
		ex.actor->SetVisibility(0);
		s->ren->AddActor(ex.actor);
		// Make this dropped grid a FULL layer: keep its full-res z (readout source when it is the active
		// grid) and its own LUT + z range (so the colorbar can be retargeted to it). applyGridStacking()
		// below puts it on top -> refreshGridColorbar() makes it the active grid + shows its colorbar.
		if (!plainGrid) ex.gridZ.set(z, nx, ny, zlayout);   // a plain grid's was taken above
		if (!plainGrid)
			for (float v : ex.gridZ) if (std::isnan(v)) { ex.gridHasNaN = true; break; }
		ex.gnx = nx; ex.gny = ny;
		ex.gx0 = x0; ex.gx1 = x1; ex.gy0 = y0; ex.gy1 = y1;
		ex.zmin = zmin; ex.zmax = zmax; ex.lut = lut; ex.geog = geographic ? 1 : 0;
		// ...and NOW that this layer's own frame and z range are known, put it on ITS OWN drawn z scale.
		// The SetScale above ran before either was filled in, so all it could use was `s->zfac` -- the
		// BASE relief's normaliser -- and nothing here calls applyVE afterwards, so that borrowed number
		// was what the layer was actually drawn (and, through hillshadeMapper, lit) at.
		ex.actor->SetScale(s->xfac, 1.0, sceneZRefForExtra(s, ex) * ex.ve);
		// Keep the CPT NODES too, not just the built lut: flipping this layer to the flat image look and
		// back rebuilds its colours, and a lut cannot be rebuilt from. Mirrors Scene::baseCz/baseCrgb.
		if (cz && crgb && ncolor > 0) {
			ex.cz.assign(cz, cz + ncolor);
			ex.crgb.assign(crgb, crgb + (size_t)3 * ncolor);
		}
		if (hasImg) {                                // grid + drape image on top
			vtkNew<vtkImageData> tex_img;
			tex_img->SetDimensions(iw, ih, 1);
			tex_img->AllocateScalars(VTK_UNSIGNED_CHAR, ibands);
			memcpy(tex_img->GetScalarPointer(), img, (size_t)iw * ih * ibands);
			vtkSmartPointer<vtkTexture> tex = newImageTexture();   // a one-byte picture stays one byte (GreyTexture)
			tex->SetInputData(tex_img); tex->InterpolateOn(); tex->SetColorModeToDirectScalars();
			vtkNew<vtkPolyDataMapper> dmap;
			dmap->SetInputConnection(norms->GetOutputPort());
			dmap->ScalarVisibilityOff();
			vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();
			dmap->SetRelativeCoincidentTopologyPolygonOffsetParameters(-1.0, -1.0);
			ex.drape = vtkSmartPointer<vtkActor>::New();
			ex.drape->SetMapper(dmap); ex.drape->SetTexture(tex);
			ex.drape->GetProperty()->LightingOff();
			ex.drape->SetScale(s->xfac, 1.0, sceneZRefForExtra(s, ex) * ex.ve);   // welded to its own grid
			s->ren->AddActor(ex.drape);
		}
	}

	// Adopt a dropped GRID as the hover heightfield when this window had none — a blank / image canvas
	// (imageOnly: a Background-region white plane, or a bare image). The readout then reports the
	// grid's z instead of the canvas pixel colour. We DO NOT touch imageOnly (the canvas itself is NOT
	// a grid and must not gain a grid surface row); a separate gridAdopted flag flips just the readout.
	// The existing AXES extent (x0..y1), CRS and base scales are LEFT UNTOUCHED — the grid is added
	// INTO the existing frame, not promoted over it. Images carry no elevation, so they are skipped.
	if (!ex.isImage && s->imageOnly && !s->gridAdopted) {
		sceneSetGridLayer(s, z, nx, ny, x0, x1, y0, y1, 0.0, 0.0, zlayout);
		s->gridAdopted = true;                         // readout switches from pixel-colour to z
		surfSetVisibility(s, 0);                       // HIDE the opaque blank canvas so the grid shows through
		if (s->shadeDock) s->shadeDock->setVisible(true);   // canvas now has a shaded body -> reveal Shading dock
	}

	ex.name = (name && name[0]) ? name : ("Object " + std::to_string((int)s->extras.size() + 1));
	const bool addedGrid = !ex.isImage;
	ex.gstack = s->vecSeq++;                 // unified pile: the newest raster (grid OR image) lands on top
	// UNIQUE, STABLE group tag (the Color Bar resolves by this). Given to EVERY layer, an image
	// included: it is also the name its own per-layer parameters answer to — its `ve` in a saved
	// session (ve_%d), its shade set (lk_%d) and, since the per-layer-VE fix, its AXES (AxesSet::owner
	// -> veOfOwner). An untagged layer's axes would have fallen back to the base relief's VE and been
	// boxed at a height its own geometry never has. Every grid-only consumer already guards with
	// `!ex.isImage` or compares against a resolved grid tag, so tagging images changes nothing there.
	ex.tag = ++s->gridTagSeq;
	// Added HIDDEN (a grid) or visible (an image): its axes intent starts the same way — see the note in
	// gmtvtk_add_mesh_h. gmtvtk_show_new_element_h switches layer + axes on together when it is adopted.
	ex.ax.shown = (ex.actor && ex.actor->GetVisibility() != 0);
	ex.ax.owner = ex.tag;                    // THIS layer's axes ride THIS layer's VE, nobody else's
	s->extras.push_back(ex);
	{
		// This raster's OWN axes, born WITH it (SACRED_LAW.md Raster-own-axes law). Framed to ITS OWN
		// extent, ITS OWN z range in ITS OWN units, ITS OWN geographic flag — never the window's, never
		// the layer it happens to have been dropped on top of. Built here, at the ONE place an extra
		// raster comes into existence, so no add path can ever produce a raster without axes of its own.
		ExtraObj &ne = s->extras.back();
		if (ne.lodRoot) refineExtraLod(s, ne);   // its first tiles, for the current camera (it has geometry from birth)
		if (ne.isImage) axesSetFrame(ne.ax, ne.bx0, ne.bx1, ne.by0, ne.by1, ne.zpos, ne.zpos, geographic ? 1 : 0);
		else            axesSetFrame(ne.ax, ne.gx0, ne.gx1, ne.gy0, ne.gy1, ne.zmin, ne.zmax, ne.geog);
		// Starts HIDDEN like the raster itself: the caller's gmtvtk_show_new_element_h is what puts
		// both on screen. rebuildAxisLabels gates every set on its own owner's visibility anyway.
		axesBuild(s, ne.ax, true);
	}
	if (addedGrid) applyShading(s);
	applyGridStacking(s);                    // order the new raster (grid or image) in the one pile
	rebuildSceneObjects(s);
	if (!s->surf && s->extras.size() == 1)   // first content dropped into an empty window: frame it
		s->ren->ResetCamera();
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}
catch (const std::bad_alloc &) {
	return 0;
}

// PROMOTE an empty launcher window into a real grid/image window IN PLACE: the SAME window is
// reused (no new window, the old one is NOT destroyed). We recompute the scales from the dropped
// data and rebuild the scene through buildSceneContent — the EXACT same data-build path a fresh
// view_grid uses — so there is nothing to reproduce and nothing to drift. If the window already
// has a surface (not an empty launcher) we just add the surface as an extra. Returns 1 / 0.
GMTVTK_API int gmtvtk_promote_surface_h(void *handle, const float *z, int nx, int ny,
										double x0, double x1, double y0, double y1, int geographic,
										const double *cz, const double *crgb, int ncolor,
										const unsigned char *img, int iw, int ih, int ibands,
										int image_only, const char *name, int zlayout) try {   // zlayout: 0 = "BCB", !=0 = "TRB" (GridLay)
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !z || nx < 2 || ny < 2)
		return 0;
	if (!s->emptyStart)   // already a real window -> ordinary "add into existing window"
		return gmtvtk_add_surface_h(handle, z, nx, ny, x0, x1, y0, y1, geographic,
									cz, crgb, ncolor, img, iw, ih, ibands, image_only, name, zlayout);

	const bool hasImg    = (img && iw > 0 && ih > 0 && ibands > 0);
	const bool imageOnly = (image_only != 0);
	std::vector<unsigned char> capBuf;                 // the image's texture within its budget (capImageTexture)
	if (hasImg) img = capImageTexture(img, iw, ih, ibands, capBuf);

	// z range + scales from the REAL data (the launcher's were for the 0..1 placeholder).
	double zmin = 1e30, zmax = -1e30;
	for (vtkIdType k = 0, ntot = (vtkIdType)nx * ny; k < ntot; ++k) {
		const float zz = z[k];
		if (!std::isnan(zz)) { if (zz < zmin) zmin = zz; if (zz > zmax) zmax = zz; }
	}
	if (zmin > zmax) { zmin = 0.0; zmax = 1.0; }
	double xfac, zfac, ve0;
	computeScales(geographic, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0);
	s->x0 = x0; s->x1 = x1; s->y0 = y0; s->y1 = y1; s->zmin = zmin; s->zmax = zmax;
	s->xfac = xfac; s->zfac = zfac; s->ve = ve0;
	s->imageOnly = imageOnly;
	if (imageOnly) { s->useTone = false; s->useSSAO = false; }   // bare picture: no PBR/lit content to tone-map/occlude (see buildAndShow)
	s->surfName  = (name && name[0]) ? name : "";

	// Plain grid -> TILED path (gz), exactly like gmtvtk_view_grid. Draped image -> single actor
	// with tcoords (pd) so the texture can sit on it. buildSceneContent removes the launcher's
	// placeholder content and rebuilds everything (surface, axes, colorbar, default 3-D view, ...).
	vtkSmartPointer<vtkPolyData> pd;
	const float *gz = nullptr; int gnx = 0, gny = 0;
	if (hasImg) {
		double zlo = zmin, zhi = zmax;
		pd = makeGridFromArray(z, nx, ny, x0, x1, y0, y1, zlo, zhi, /*triangulate=*/true, /*wantTC=*/true, zlayout,
		                       s->aquaWindow);
	} else {
		gz = z; gnx = nx; gny = ny;
	}
	buildSceneContent(s, pd, x0, x1, y0, y1, cz, crgb, ncolor, img, iw, ih, ibands,
					  /*edges=*/0, /*pointCloud=*/false, geographic, gz, gnx, gny, /*blankStart=*/false, zlayout);

	// The single-actor (drape) path needs full-res z for hover/profile/pick; the tiled path already
	// populated s->gridZ inside buildSceneContent. For a bare IMAGE that z is the flat 2x2 plane the
	// texture rides on — a footprint, not data — so it is flagged as a placeholder: it must feed the
	// hover readout and NOTHING else. Unflagged, it resolved as the window's active grid and painted
	// a colour bar for the range [0,0], which VTK draws as one flat colour (a pure red bar).
	if (!gz)
		sceneSetGridLayer(s, z, nx, ny, x0, x1, y0, y1, 0.0, 0.0, zlayout, /*placeholder=*/imageOnly);

	s->emptyStart = false;

	// Rebuild the gizmo from scratch against the REAL surface, the SAME way a fresh window does (its
	// haxisLen is measured from the visible surface bounds inside enableGizmo). The launcher's gizmo
	// was calibrated for the 0..1 placeholder, and hand re-keying it kept yielding a giant horizontal
	// axis — tearing it down and recreating gives exactly the normal-grid gizmo, no special-casing.
	s->giz = enableGizmo(s, 0.01);   // teardown already done inside buildSceneContent (before its camera fit)

	// Both a grid and a bare image open in top-down flat-2D (matching gmtvtk_view_grid): grids as a
	// shaded-relief map, images as the textured plane. The grid branch saves the 3-D view first.
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (imageOnly) {
		// (No Z axis: each set turns its own Z off from its own degenerate/flat-2D rule in rebuildAxesFor
		// — writing it here would only be undone on the next render, and would touch one chosen set.)
		double fp[3]; cam->GetFocalPoint(fp);
		cam->SetViewUp(0.0, 1.0, 0.0);
		cam->SetPosition(fp[0], fp[1], fp[2] + 1.0);
		cam->ParallelProjectionOn();
		fitSnapView(s, /*topMode=*/true);
		s->flat2d = true;
		cam->GetPosition(s->sav_pos); cam->GetFocalPoint(s->sav_foc);
		s->sav_vup[0] = 0.0; s->sav_vup[1] = 1.0; s->sav_vup[2] = 0.0;
		s->sav_parallel = 0; s->sav_ve = s->ve; s->sav_surfLit = false;
		if (s->giz) setGizmoVisible(*s->giz, false);
		// NB: setChecked WITHOUT a signal blocker so the toolbar 2D/3D icon (driven by act2D::toggled)
		// refreshes. The flat-2D toggle is on act2D::triggered, not toggled, so there is no re-entrancy.
		if (s->act2D) s->act2D->setChecked(true);
	} else {
		// A grid opens in flat-2D (top-down shaded-relief map) — the SAME switch gmtvtk_view_grid uses
		// (sceneSetFlat2D saves the just-built oblique 3-D camera for a later switch back). buildSceneContent
		// left the 3-D camera but the flag still reads 2D from the launcher, so clear it first to FORCE the
		// switch (and there is no intermediate render here, so the 3-D view never flashes on screen).
		s->flat2d = false;
		sceneSetFlat2D(s, true);
		// The empty launcher's Shading dock was created HIDDEN (no body to light back then). Now there
		// IS a surface, so re-show it FOLDED to the side strip — exactly the state a fresh grid opens in,
		// and what the Surface row click then un-folds. Without this the dock stays permanently hidden
		// when a grid is opened via Recent Files / drop into the launcher.
		if (s->shadeDock && s->shadeFoldBar) {
			if (QWidget *body = s->shadeDock->widget()) body->setVisible(false);
			s->shadeFoldBar->folded    = true;
			s->shadeFoldBar->openWidth = 240;
			s->shadeFoldBar->updateGeometry();
			s->shadeFoldBar->update();
			s->shadeDock->setVisible(true);
			if (s->win)
				s->win->resizeDocks({s->shadeDock}, {s->shadeFoldBar->sizeHint().width()}, Qt::Horizontal);
		}
	}

	rebuildSceneObjects(s);
	applyShading(s);
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}
catch (const std::bad_alloc &) {   // out of memory: 0, never a process abort (see gmtvtk_add_surface_h)
	return 0;
}

// Replace the window's BASE grid data IN PLACE (Grid Tools > Transplant 2nd grid, and its undo).
// Unlike gmtvtk_add_surface_h (which adds a NEW layer) this rebuilds the existing base surface from
// new z of the SAME region, keeping the user's camera, vertical exaggeration, gizmo, colormap-driving
// name, AND every extra/overlay/polygon (buildSceneContent's teardown removes only the base surface,
// axes and colorbar — see its prologue). Scaling (xfac/zfac/ve) is deliberately KEPT, not recomputed,
// so the saved camera stays valid and the data edit does not jump the view. `name` (may be empty ->
// keep current) drives the Scene Objects "Surface" row label.
GMTVTK_API int gmtvtk_replace_base_grid_h(void *handle, const float *z, int nx, int ny,
                                          double x0, double x1, double y0, double y1, int geographic,
                                          const double *cz, const double *crgb, int ncolor,
                                          const char *name, int zlayout) {   // zlayout: 0 = "BCB", !=0 = "TRB" (GridLay)
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !z || nx < 2 || ny < 2)
		return 0;

	// SAME SURFACE, NEW HEIGHTS -> update it in place (70_window.cpp). This is what an animating
	// layer does at every frame, and rebuilding the scene for it costs ~165 ms plus a blink of the
	// gizmo and the Scene Objects tree. The full rebuild below is for a genuinely DIFFERENT grid
	// (a crop, an RTP result, a first promotion), which is when rows, axes and name really change.
	if (sceneUpdateBaseGridZ(s, z, nx, ny, x0, x1, y0, y1, cz, crgb, ncolor, name, zlayout)) {
		if (envFlag("IGMT_TRACE_REPLACE")) { fprintf(stdout, "[replace] in-place z update\n"); fflush(stdout); }
		return 1;
	}

	// Snapshot the camera (world coords stay valid because xfac/zfac/ve are unchanged below).
	vtkCamera *cam = s->ren->GetActiveCamera();
	double cpos[3], cfoc[3], cvup[3];
	cam->GetPosition(cpos);  cam->GetFocalPoint(cfoc);  cam->GetViewUp(cvup);
	const double cpscale = cam->GetParallelScale();
	const int    cpar    = cam->GetParallelProjection();

	// New z range (for the colorbar) — but KEEP xfac/zfac/ve so the surface's world scaling is stable.
	double zmin = 1e30, zmax = -1e30;
	for (vtkIdType k = 0, ntot = (vtkIdType)nx * ny; k < ntot; ++k) {
		const float zz = z[k];
		if (!std::isnan(zz)) { if (zz < zmin) zmin = zz; if (zz > zmax) zmax = zz; }
	}
	if (zmin > zmax) { zmin = 0.0; zmax = 1.0; }
	s->x0 = x0; s->x1 = x1; s->y0 = y0; s->y1 = y1; s->zmin = zmin; s->zmax = zmax;
	s->imageOnly = false;
	if (name && name[0]) s->surfName = name;

	// Rebuild ONLY the base surface (tiled gz path). gz fills s->gridZ/gnx/gny/gx*/gd *internally.
	const bool trace = envFlag("IGMT_TRACE_REPLACE");
	const double tA = trace ? lodNowMs() : 0.0;
	buildSceneContent(s, nullptr, x0, x1, y0, y1, cz, crgb, ncolor, nullptr, 0, 0, 0,
	                  /*edges=*/0, /*pointCloud=*/false, geographic, z, nx, ny, /*blankStart=*/false, zlayout);
	const double tB = trace ? lodNowMs() : 0.0;

	// Rebuild the gizmo against the new surface (as promote does), then restore the camera so the
	// user's zoom / orientation / 2D-or-3D view is untouched by the data edit.
	s->giz = enableGizmo(s, 0.01);   // teardown already done inside buildSceneContent
	cam->SetPosition(cpos);  cam->SetFocalPoint(cfoc);  cam->SetViewUp(cvup);
	cam->SetParallelProjection(cpar);  if (cpar) cam->SetParallelScale(cpscale);
	gizmoApplyForMode(s);           // the ONE rule for what the handle is in this view mode

	const double tC = trace ? lodNowMs() : 0.0;
	applyVE(s);              // re-scale surface + extras + cube axes to the current VE and new bounds
	sceneRedrapeImages(s);   // the base's heights just changed -> every draped image follows them
	const double tD = trace ? lodNowMs() : 0.0;
	applyStacking(s);        // re-offset extras/vectors against the rebuilt base + refresh colorbar
	const double tE = trace ? lodNowMs() : 0.0;
	rebuildSceneObjects(s);
	const double tF = trace ? lodNowMs() : 0.0;
	applyShading(s);
	const double tG = trace ? lodNowMs() : 0.0;
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	if (trace) {
		fprintf(stdout, "[replace] build %6.1f | gizmo %5.1f | VE %5.1f | stack %5.1f | objs %5.1f | shade %5.1f | render %6.1f ms\n",
		        tB - tA, tC - tB, tD - tC, tE - tD, tF - tE, tG - tF, lodNowMs() - tG);
		fflush(stdout);
	}
	return 1;
}

// Show a 2-D grid layer as a fast ILLUMINATED IMAGE (Mirone-style) — the cheap alternative to a
// warped 3-D surface for scrubbing the layers of a heavy 3-D cube. The relief is NOT triangulated:
// a single flat quad carries an nx*ny texture, so a layer switch is a texture repaint + Render, not
// a per-layer geometry rebuild. The full-res z stays in s->gridZ, so the coordinate readout still
// reports the true elevation (not a pixel colour) and overlays drape correctly. The colorbar is
// kept (this is a grid shown as an image, not a bare image).
//
// Shared tail of gmtvtk_show_layer_image_h (bakes the texture from a CPT + illumination) and
// gmtvtk_show_layer_rgba_h (the texture arrives ALREADY composited, e.g. Aquamoto's dry/wet blend).
// First call (or a grid-size / extent change) builds the flat drape scene; every later same-size
// call takes the FAST path: overwrite the texture bytes + s->gridZ, one Render. `cz/crgb/ncolor` is
// only the CPT the colourbar legend reflects (the surface itself is 100% covered by the drape, so
// this never colours a visible pixel). `isCustom` marks the texture as host-composited so the
// generic relight/hi-res-detail paths (rebakeLayerImage/refineLayerDetail, 40_shading.cpp) never
// try to regenerate it from gridZ+cpt and stomp it. Returns 1 on success, 0 on a dead/invalid scene.
static int showLayerImageTail(Scene *s, const unsigned char *rgba, int txW, int txH,
                              const float *z, int nx, int ny,
                              double x0, double x1, double y0, double y1, int geographic,
                              const double *cz, const double *crgb, int ncolor, const char *name,
                              bool isCustom, int zlayout) {   // z layout code: 0 = "BCB", 3 = "TRB" (GridLay); default in the fwd decl
	const double dx = (nx > 1) ? (x1 - x0) / (nx - 1) : 0.0;
	const double dy = (ny > 1) ? (y1 - y0) / (ny - 1) : 0.0;

	// ---- FAST path: same window, same grid size + extent -> just repaint the drape texture ----
	if (s->layerImgMode && s->drape && !s->emptyStart &&
	    s->gnx == nx && s->gny == ny && s->layerTexW == txW && s->layerTexH == txH &&
	    s->gx0 == x0 && s->gx1 == x1 && s->gy0 == y0 && s->gy1 == y1) {
		vtkTexture *tx = s->drape->GetTexture();
		vtkImageData *id = tx ? vtkImageData::SafeDownCast(tx->GetInput()) : nullptr;
		int dims[3] = { 0, 0, 0 }; if (id) id->GetDimensions(dims);
		if (id && dims[0] == txW && dims[1] == txH) {
			memcpy(id->GetScalarPointer(), rgba, (size_t)txW * txH * 4);
			id->Modified(); tx->Modified();
			s->gridZ.set(z, nx, ny, zlayout);   // hover now reads the NEW layer's z, where it lies
			if (s->quadRoot) s->quadRoot->zlo = NAN;   // node z boxes follow the new z
			s->zmin = cz[0]; s->zmax = cz[ncolor - 1];
			if (name && name[0]) s->surfName = name;
			s->customLayerTexture = isCustom;
			// Aquamoto: keep the UNSHADED composite as the shading base, then relight it through the
			// SHARED engine (bakeAquaShade -> applyReliefShade), so this slice is hillshaded like the
			// previous one and the Shading dock keeps driving it. gridZ (above) is this slice's stage.
			if (isCustom) {
				s->aquaBaseRGBA.assign(rgba, rgba + (size_t)txW * txH * 4);
				bakeAquaShade(s);
			}

			// Recolour + retarget the colorbar to THIS layer -- was previously only s->zmin/zmax being
			// updated silently, leaving the on-screen bar (ticks, labels, LUT) frozen on whatever layer
			// built it first (e.g. every later cube-layer switch or Aquamoto slice change never moved
			// the bar). Mutate s->surfLut's CTF nodes in place (same trick as gmtvtk_set_cpt) so the
			// surface mapper stays in sync too, then rebuild the bar's ticks/labels for the new range.
			if (cz && crgb && ncolor > 1) {
				vtkColorTransferFunction *ctf = vtkColorTransferFunction::SafeDownCast(s->surfLut);
				if (ctf) {
					ctf->RemoveAllPoints();
					for (int i = 0; i < ncolor; ++i)
						ctf->AddRGBPoint(cz[i], crgb[3*i], crgb[3*i+1], crgb[3*i+2]);
				}
				s->baseCz.assign(cz, cz + ncolor);
				s->baseCrgb.assign(crgb, crgb + 3 * ncolor);
			}
			destroyColorbar(s);
			// For an Aquamoto layer, `bar` is specifically the WATER side -- only rebuild/show it while
			// aquaShowWater is true (the Shade Water/Land radio). Without this gate, every slice repaint
			// (fireSlice fires right after the radio toggle) unconditionally redrew the water bar and
			// undid whatever refreshGridColorbar had just done to switch to the land bar.
			if (s->surfShowBar && (!s->customLayerTexture || s->aquaShowWater))
				buildColorbar(s, s->surfLut, s->zmin, s->zmax, 0, &s->surfBarLab);

			sceneRedrapeImages(s);      // this slice's z is a new relief -> re-lay every draped image
			invalidateLayerDetail(s);   // the zoom detail tile is for the OLD layer -> refresh on settle
			if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
			return 1;
		}
	}

	// ---- FULL build: flat draped scene (first layer, or grid size/extent changed) ----
	const bool fromEmpty = s->emptyStart;
	const double zmin = cz[0], zmax = cz[ncolor - 1];
	s->x0 = x0; s->x1 = x1; s->y0 = y0; s->y1 = y1; s->zmin = zmin; s->zmax = zmax;
	if (name && name[0]) s->surfName = name;

	// Scale: from the real extent on a launcher promote; kept (with a camera snapshot) on an in-place
	// rebuild so the view does not jump.
	vtkCamera *cam = s->ren->GetActiveCamera();
	double cpos[3], cfoc[3], cvup[3], cpscale = 1.0; int cpar = 0;
	if (fromEmpty) {
		double xfac, zfac, ve0;
		computeScales(geographic, x0, x1, y0, y1, zmin, zmax, xfac, zfac, ve0);
		s->xfac = xfac; s->zfac = zfac; s->ve = ve0;
	}
	else {
		cam->GetPosition(cpos); cam->GetFocalPoint(cfoc); cam->GetViewUp(cvup);
		cpscale = cam->GetParallelScale(); cpar = cam->GetParallelProjection();
	}

	// Flat 2x2 quad (z=0) with tcoords; the nx*ny hillshade rides on it as the drape texture.
	const float flatz[4] = { 0.f, 0.f, 0.f, 0.f };
	double zlo = 0, zhi = 0;
	vtkSmartPointer<vtkPolyData> pd = makeGridFromArray(flatz, 2, 2, x0, x1, y0, y1, zlo, zhi,
	                                                    /*triangulate=*/true, /*wantTC=*/true);
	s->imageOnly = false;          // keep the colorbar + z readout (a grid shown as an image, not a bare image)
	buildSceneContent(s, pd, x0, x1, y0, y1, cz, crgb, ncolor, rgba, txW, txH, 4,
	                  /*edges=*/0, /*pointCloud=*/false, geographic, nullptr, 0, 0, /*blankStart=*/false);

	// Full-res data layer for the hover/coordinate readout (the single-actor drape path does NOT
	// populate gridZ; only the tiled path does — so set it here, and re-point the active-grid routing).
	sceneSetGridLayer(s, z, nx, ny, x0, x1, y0, y1, dx, dy, zlayout);
	s->actZ = &s->gridZ; s->actNx = nx; s->actNy = ny;
	s->actX0 = x0; s->actX1 = x1; s->actY0 = y0; s->actY1 = y1;
	s->layerImgMode = true;
	s->layerTexW = txW; s->layerTexH = txH;
	s->customLayerTexture = isCustom;
	// Aquamoto: stash the UNSHADED composite as the shading base (applyShading below -> bakeAquaShade
	// relights it through the shared engine). Clear it for a plain baked layer so bakeAquaShade stays a
	// no-op there.
	if (isCustom) {
		s->aquaBaseRGBA.assign(rgba, rgba + (size_t)txW * txH * 4);
		// Seed each side's OWN light from the current dock ONCE (both start equally lit); thereafter each
		// side is only ever updated when it is the selected side, so they stay independent.
		if (!s->aquaWaterShade.valid) s->aquaWaterShade = snapshotShade(s);
		if (!s->aquaLandShade.valid)  s->aquaLandShade  = snapshotShade(s);
	}
	else          { s->aquaBaseRGBA.clear(); s->aquaBathyZ.clear(); s->aquaLandMask.clear(); }   // the mask belongs to the composite: they go together
	s->emptyStart = false;
	// (2-D map: every set hides its own Z from its own flat/degenerate rule in rebuildAxesFor.)

	// Rebuild the gizmo against the new bounds, then either open flat-2D top-down (launcher promote,
	// the way a normal grid opens) or restore the previous view (in-place rebuild).
	s->giz = enableGizmo(s, 0.01);   // teardown already done inside buildSceneContent
	if (fromEmpty) {
		s->flat2d = false; sceneSetFlat2D(s, true);
		// The empty launcher created the Shading dock HIDDEN (no body to light back then). There is a
		// surface now, so reveal it FOLDED to the side strip — exactly as promote_surface_h does, so a
		// cube layer gets the same live Shading controls (relight via rebakeLayerImage) as any grid.
		if (s->shadeDock && s->shadeFoldBar) {
			if (QWidget *body = s->shadeDock->widget()) body->setVisible(false);
			s->shadeFoldBar->folded    = true;
			s->shadeFoldBar->openWidth = 240;
			s->shadeFoldBar->updateGeometry();
			s->shadeFoldBar->update();
			s->shadeDock->setVisible(true);
			if (s->win)
				s->win->resizeDocks({s->shadeDock}, {s->shadeFoldBar->sizeHint().width()}, Qt::Horizontal);
		}
	}
	else {
		cam->SetPosition(cpos); cam->SetFocalPoint(cfoc); cam->SetViewUp(cvup);
		cam->SetParallelProjection(cpar); if (cpar) cam->SetParallelScale(cpscale);
	}
	gizmoApplyForMode(s);

	// Hi-res zoom detail: a settle-debounced timer re-bakes a sharp tile of the visible region, driven
	// by a camera-modified observer (see refineLayerDetail / onLayerCamera, 40_shading.cpp).
	if (!s->layerDetailTimer) {
		s->layerDetailTimer = new QTimer(s->win);
		s->layerDetailTimer->setSingleShot(true);
		QObject::connect(s->layerDetailTimer, &QTimer::timeout, s->win, [s]() { refineLayerDetail(s); });
	}
	if (s->layerCamCmd && s->ren->GetActiveCamera()) s->ren->GetActiveCamera()->RemoveObserver(s->layerCamCmd);
	s->layerCamCmd = vtkSmartPointer<vtkCallbackCommand>::New();
	s->layerCamCmd->SetCallback(onLayerCamera);
	s->layerCamCmd->SetClientData(s);
	s->ren->GetActiveCamera()->AddObserver(vtkCommand::ModifiedEvent, s->layerCamCmd);

	applyVE(s);
	applyStacking(s);
	sceneRedrapeImages(s);   // new base heights -> every draped image is re-laid on them
	rebuildSceneObjects(s);
	applyShading(s);
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

GMTVTK_API int gmtvtk_show_layer_image_h(void *handle, const float *z, int nx, int ny,
                                         double x0, double x1, double y0, double y1, int geographic,
                                         const double *cz, const double *crgb, int ncolor,
                                         const char *name, int zlayout) {   // zlayout: 0 = "BCB", !=0 = "TRB" (GridLay)
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !z || nx < 2 || ny < 2 || !cz || !crgb || ncolor < 2)
		return 0;

	// CPT for baking (a vtkColorTransferFunction over the exact GMT control nodes).
	auto ctf = makeGridCTF(s, cz, crgb, ncolor);		// NaN fill colour applied by construction

	// A cube opens as an illuminated relief map: default a FRESH cube window to the grdimage hillshade
	// (done before the bake so the very first texture is already shaded). The Shading dock then switches
	// style (Lambert / off) or moves the sun and relights live via rebakeLayerImage.
	if (s->emptyStart && !s->layerImgMode) { s->look.useHillshade = true; s->look.hillGrd = true; }

	const double dx = (nx > 1) ? (x1 - x0) / (nx - 1) : 0.0;
	const double dy = (ny > 1) ? (y1 - y0) / (ny - 1) : 0.0;
	int txW, txH; layerTexSize(nx, ny, txW, txH);      // capped texture size (subsample a heavy cube)
	std::vector<unsigned char> rgba;
	bakeLayerRGBA(s, z, nx, ny, x0, y0, dx, dy, ctf, cz[0], cz[ncolor - 1],
	              x0, x1, y0, y1, txW, txH, rgba, /*baseRGBA=*/nullptr, zlayout);   // base texture = the whole extent

	return showLayerImageTail(s, rgba.data(), txW, txH, z, nx, ny, x0, x1, y0, y1, geographic,
	                          cz, crgb, ncolor, name, /*isCustom=*/false, zlayout);
}

// Aquamoto-style variant: the caller (Julia) hands over an ALREADY-COMPOSITED RGBA texture (e.g.
// a dry-land / wet-water blend that no single CPT could produce) instead of a z array to bake —
// same flat-quad "first call builds, later same-size calls just repaint" scene as
// gmtvtk_show_layer_image_h, minus the internal CPT bake. `rgba` is nx*ny*4 bytes (no subsampling —
// the caller already sized it to the display resolution it wants). `zhover` (nx*ny floats, e.g. the
// water stage) feeds the coordinate readout the same way gridZ does for the CPT path. `cz/crgb/
// ncolor` is only the colourbar legend's scale (e.g. the water colour ramp) — it never colours a
// visible pixel, since the drape covers the surface 100%.
GMTVTK_API int gmtvtk_show_layer_rgba_h(void *handle, const unsigned char *rgba, int nx, int ny,
                                        double x0, double x1, double y0, double y1, int geographic,
                                        const double *cz, const double *crgb, int ncolor,
                                        const float *zhover, const char *name, int zlayout,
                                        const unsigned char *landmask) {   // zlayout: `zhover`'s layout code (GridLay); `rgba` and `landmask` are always row-major row0=south
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !rgba || nx < 2 || ny < 2 || !cz || !crgb || ncolor < 2 || !zhover)
		return 0;
	// The dry/wet mask arrives WITH the composite it belongs to and replaces whatever the previous
	// slice left behind — the two are one push, so they can never describe different slices. A caller
	// with no mask (nothing else pushes a custom composite today) leaves the layer unsplit rather than
	// letting the shading invent a split of its own.
	if (landmask) s->aquaLandMask.assign(landmask, landmask + (size_t)nx * ny);
	else          s->aquaLandMask.clear();
	// A FRESH tsunami (no base composite pushed yet): WATER opens FLAT (the host-composited 256-colour
	// :polar image, Mirone-style) -- hillshade relighting saturates the water's steep-gradient normals
	// and washes the palette toward white/dark, a 2-colour collapse of an image that is really 256.
	// LAND opens SHADED (grdimage hillshade) by default -- AquaSideShade's own defaults (useHillshade=
	// true, hillGrd=true) already say so; only WATER needs an explicit flat override. Each side gets
	// its OWN valid snapshot here so bakeAquaShade never falls back to the live dock state for either.
	if (s->aquaBaseRGBA.empty()) {
		// A TSUNAMI LAYER IS A LIT PICTURE, NOT A LIT SURFACE: its colours are baked per side
		// (aquaBakeNodes) and drawn unlit, so the window's screen-space passes (tone mapping, SSAO,
		// shadows) would re-darken finished colours over the whole framebuffer — the defect a bare image
		// had, fixed the same way. METHOD 7's own switches start where the Illumination dialog's boxes
		// start (the dialog seeds them from the pass flags), so the picture the tank opens with is the
		// picture applying 7 from the dialog gives — never one only the opening can make.
		s->useTone = s->useSSAO = s->useShadows = false;
		s->bakeTone = s->useTone;  s->bakeAO = s->useSSAO;  s->bakeShadows = s->useShadows;
		s->aquaLandPlain = false;          // a new file starts without "Sat img"
		s->aquaWaterShade = AquaSideShade{};
		s->aquaWaterShade.valid = true; s->aquaWaterShade.useHillshade = false; s->aquaWaterShade.hillGrd = false;
		s->aquaWaterShade.litBake = false;
		s->aquaLandShade = AquaSideShade{};
		s->aquaLandShade.valid = true;                    // useHillshade/hillGrd default true -> shaded
		// Live dock state mirrors whichever side aquaShadeSelWater currently edits, so the Shading
		// dock checkboxes reflect the truth the first time it's opened on this file.
		const AquaSideShade &live = s->aquaShadeSelWater ? s->aquaWaterShade : s->aquaLandShade;
		s->look.useHillshade = live.useHillshade; s->look.hillGrd = live.hillGrd; s->look.litBake = live.litBake;
	}
	// ALREADY STANDING ON THE 3-D SURFACE? Then this slice is A NEW Z FOR THE SAME SURFACE, not a new
	// scene. Building the flat quad here and flipping it back to 3-D afterwards is a full teardown —
	// remove the layer, rebuild it through the grid builder, destroy and rebuild the gizmo, rebuild
	// Scene Objects: ~165 ms and a visible blink PER SLICE, which is the animation stalling in the
	// middle of the display. `sceneUpdateBaseGridZ` is the fast path that already exists for exactly
	// this (70_window.cpp) and it refuses anything that is not the same surface, so a real change of
	// layer still falls through to the full builder below. The composite is kept with it, so
	// re-checking "Shaded image (2-D)" restores the land/water blend from this very slice.
	// The composite is stored BEFORE the z update: that update re-lights the surface, and the surface
	// wears this slice's composite (aquaBakeNodes), not the previous one.
	if (!s->layerImgMode && !s->aquaBaseRGBA.empty() && s->aquaBaseRGBA.size() == (size_t)nx * ny * 4) {
		std::vector<unsigned char> prev(rgba, rgba + (size_t)nx * ny * 4);
		prev.swap(s->aquaBaseRGBA);
		if (sceneUpdateBaseGridZ(s, zhover, nx, ny, x0, x1, y0, y1, cz, crgb, ncolor, name, zlayout)) {
			refreshGridColorbar(s);        // the water scale moved with the slice
			return 1;
		}
		s->aquaBaseRGBA.swap(prev);        // not the same surface: the full builder below takes over
	}
	return showLayerImageTail(s, rgba, nx, ny, zhover, nx, ny, x0, x1, y0, y1, geographic,
	                          cz, crgb, ncolor, name, /*isCustom=*/true, zlayout);
}

// Build/replace Aquamoto's persistent LAND colorbar (the bathymetry range + :geo ramp) once, at
// file-open time -- it never changes per slice, unlike the water bar showLayerImageTail already
// refreshes every call. Visibility is decided by refreshGridColorbar (aquaShowWater / aquaLandShowBar),
// never forced on here. Returns 1 on success, 0 on a dead scene or bad CPT.
GMTVTK_API int gmtvtk_aqua_set_land_cpt_h(void *handle, const double *cz, const double *crgb, int ncolor,
                                          double lo, double hi) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !cz || !crgb || ncolor < 2) return 0;
	auto ctf = makeGridCTF(s, cz, crgb, ncolor);		// NaN fill colour applied by construction
	s->aquaLandLut = ctf;
	buildAquaLandColorbar(s, s->aquaLandLut, lo, hi);
	setAquaLandColorbarVisible(s, s->aquaLandShowBar && !s->aquaShowWater);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return 1;
}

// Hand the Aquamoto layer its static BATHYMETRY (the LAND surface for hillshading). `zlayout` is the
// caller's layout code (GridLay) — the buffer is read where it lies and STORED column-major
// z[ix*ny+iy], exactly like gridZ (the per-slice stage = WATER surface). Stored once at file-open;
// bakeAquaShade then shades LAND pixels from this and WATER pixels from the live stage, both through
// the SAME applyReliefShade the rest of the app uses. Relights immediately. Returns 1 on success.
GMTVTK_API int gmtvtk_aqua_set_bathy_h(void *handle, const float *z, int nx, int ny, int zlayout) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !z || nx < 2 || ny < 2) return 0;
	gridCopyToCM(s->aquaBathyZ, z, nx, ny, zlayout);
	bakeAquaShade(s);   // land surface now available -> relight through the shared engine
	return 1;
}

// Display label for the composited water/land surface's OWN Scene Objects group -- the active
// time-varying quantity variable's real name, whatever the file itself calls it (no assumed
// naming). The outer per-file wrapper group (rebuildSceneObjects) uses surfName (the file name)
// instead, so the two never collide. Purely cosmetic: Save/session still key off surfName/name.
// Returns 1 on success, 0 on a dead scene.
GMTVTK_API int gmtvtk_aqua_set_var_label_h(void *handle, const char *label) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	s->aquaVarLabel = label ? label : "";
	rebuildSceneObjects(s);
	return 1;
}

// Open `path` in `handle`'s Aquamoto viewer, on the NEXT event-loop turn.
//
// An NSWING tsunami netCDF (a static 2-D "bathymetry" grid + at least one time-varying 3-D quantity)
// has exactly one thing in the app that can display it, so the file-open path recognises it and sends
// it straight here instead of popping the generic multi-variable picker (src/drop.jl,
// `_is_aquamoto_file`). The window and the open are the SAME AquamotoWindow::openFor +
// setAndOpenPath the Geophysics > Tsunamis > Aquamoto viewer entry and its Browse button use
// (75_aquamoto.cpp) -- never a second open path (SACRED_LAW.md).
//
// Deferred for the same reason gmtvtk_oc_queue_place is: the caller is Julia's own file-open callback,
// already running inside a Qt event, and the open below calls BACK into Julia (the console-eval
// bridge) and raises its own progress dialog. A singleShot lets that callback finish first, so the
// open runs from an idle loop -- no nested Julia -> C++ -> Julia eval, and the progress dialog gets
// the clean turns it needs to come down again.
// The host says whether this window's cube is now held WHOLE IN MEMORY. Julia calls it at the end of
// every load-all (`_aqua_load_all`), so every route into RAM — the netCDF tab's own button, the Benchs
// tab's checkbox, a run or a load asked to keep it — reports through one place, and the controls that
// describe residency ("Load all in RAM" frozen at "In RAM ✓") cannot be left saying the opposite of
// what is true. The reset in the other direction is the file open itself.
GMTVTK_API void gmtvtk_aqua_set_ram_loaded_h(void *handle, int on) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return;
	AquamotoWindow *w = AquamotoWindow::registry().value(s, nullptr);
	if (!w) return;
	if (on) w->markCubeInRam();
	else    w->markCubeOnDisk();
}

// WHAT THIS WINDOW'S η(x) FIGURE DRAWS, from the host. Asked for after every slice
// (AquamotoWindow::askEtaCurves -> _aqua_eta_curves) and answered here:
//   * (xm, ym) REPLACES the model curve the figure read off the displayed grid — for a window whose
//     model is not one grid (Catalina benchmark 1 stitches its profile from three nesting levels).
//     `nm < 2` leaves the scene's own curve alone, which is the ordinary case.
//   * (xr, yr) is the REFERENCE curve drawn dashed over the same axes (a benchmark's analytic
//     solution). `nr < 2` CLEARS it, so a window that stops having one cannot keep a stale curve.
GMTVTK_API void gmtvtk_aqua_set_eta_curves_h(void *handle,
                                             const double *xm, const double *ym, int nm,
                                             const double *xr, const double *yr, int nr,
                                             const char *name) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return;
	AquamotoWindow *w = AquamotoWindow::registry().value(s, nullptr);
	if (!w || !w->etaFig) return;
	std::vector<double> XM, YM, XR, YR;
	if (xm && ym && nm >= 2) { XM.assign(xm, xm + nm); YM.assign(ym, ym + nm); }
	if (xr && yr && nr >= 2) { XR.assign(xr, xr + nr); YR.assign(yr, yr + nr); }
	w->setEtaCurves(XM, YM, XR, YR, (name && *name) ? QString::fromUtf8(name) : QString());
}

// A WINDOW IS DECLARED A BENCHMARK WINDOW HERE, and the dialog locks what does not apply to one: the
// "Rendered image" block, which would spend a full two-sided render per slice on a numerical flume
// whose answer is the η(x) curve. `on = 0` gives it back. Called by benchmark1.jl's
// `_bm1_mark_scene!`, the single place that registers a window in `_BM1_SCENES`, so the lock and the
// registration can never disagree.
GMTVTK_API void gmtvtk_aqua_set_benchmark_h(void *handle, int on) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return;
	aquamotoSetBenchmarkLock(s, on != 0);
}

GMTVTK_API void gmtvtk_aqua_queue_open(void *handle, const char *path) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s) || !path || !*path) return;
	const QString p = QString::fromUtf8(path);
	QTimer::singleShot(0, s->win, [s, p]() {
		if (!sceneAlive(s)) return;
		AquamotoWindow::openFor(s->win, s);
		AquamotoWindow *w = AquamotoWindow::registry().value(s, nullptr);
		if (w) w->setAndOpenPath(p);
	});
}

// Mark a window as a TSUNAMI one (Scene::aquaWindow, sceneSetAquaWindow): it never wears the NaN
// backdrop. The Aquamoto viewer's own window is marked by openFor; this is for the windows
// aquamoto.jl opens itself (the sea-bed and combined-image staging windows, the Water/Land side
// popup), called right after the window exists.
GMTVTK_API void gmtvtk_set_aqua_window_h(void *handle, int on) {
	Scene *s = static_cast<Scene *>(handle);
	if (!sceneAlive(s)) return;
	sceneSetAquaWindow(s, on != 0);
}

// Open a VTK-readable file (.vtp/.vti/.vtr/.vts/.vtu/.vtm/.vtk/.vtkhdf and the .pvt* parallel forms,
// plus the 3-D mesh-exchange formats .ply/.obj/.stl/.off/.byu/.gltf/.glb)
// INTO this window. Neither GMT nor GDAL can parse these, so Julia's `_open_spec_into` catches the
// extension and routes it here instead of `gmtread` (src/drop.jl); the reading and the classification
// happen in 87_vtkio.cpp, and the result is handed to the EXACT builders every other data source
// already uses (SACRED_LAW.md -- one display path per kind of object, never a VTK-only one):
//
//   grid-shaped structured data -> gmtvtk_promote_surface_h / gmtvtk_add_surface_h
//   polygon cells               -> gmtvtk_promote_fv_h / gmtvtk_add_mesh_h
//   line cells / points only    -> gmtvtk_add_overlay_h (over a blank frame if the window is empty)
//
// EVERY kind lands in THIS window -- a VTK file never spawns a second one. Whatever it turned out to
// hold is then adopted through gmtvtk_show_new_element_h: shown, everything previously displayed
// hidden/unchecked, axes + camera re-framed onto the new element's own X/Y/Z extent.
//
// `promote` != 0 means the receiving window is a bare launcher and may be promoted in place.
// Returns 1 (loaded), 0 (failed -> `errbuf` says why).
GMTVTK_API int gmtvtk_open_vtk_h(void *handle, const char *path, const char *name, int promote,
                                 char *errbuf, int errcap) {
	auto fail = [errbuf, errcap](const std::string &msg) {
		if (errbuf && errcap > 0) {
			const int n = std::min((int)msg.size(), errcap - 1);
			std::memcpy(errbuf, msg.c_str(), n);
			errbuf[n] = '\0';
		}
		return 0;
	};
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s))     return fail("window is closed");
	if (!path || !path[0])  return fail("no file path");

	VtkIoLoad L;
	std::string err;
	if (!vtkioLoad(path, L, err)) return fail(err.empty() ? "could not read the VTK file" : err);
	const char *nm = (name && name[0]) ? name : "";
	if (s->win) s->win->statusBar()->showMessage(QString::fromStdString("VTK: " + L.detail), 5000);
	// File > Recent Files is stamped HERE, not by the Julia caller: only now is it known whether the
	// file held a grid (category 0) or a mesh / vector dataset (category 2).
	gmtvtk_add_recent(QFileInfo(QString::fromUtf8(path)).absoluteFilePath().toUtf8().constData(),
	                  L.kind == VtkIoLoad::Grid ? 0 : 2);

	if (L.kind == VtkIoLoad::Grid) {
		const int ok = promote
			? gmtvtk_promote_surface_h(handle, L.z.data(), L.nx, L.ny, L.x0, L.x1, L.y0, L.y1, 0,
			                           nullptr, nullptr, 0, nullptr, 0, 0, 0, 0, nm, /*zlayout=*/0)
			: gmtvtk_add_surface_h(handle, L.z.data(), L.nx, L.ny, L.x0, L.x1, L.y0, L.y1, 0,
			                       nullptr, nullptr, 0, nullptr, 0, 0, 0, 0, nm, /*zlayout=*/0);
		if (!ok) return fail("the grid could not be added to the window");
		// SACRED_LAW.md raster-own-axes law: EACH raster creates ITS OWN axes, UNCONDITIONALLY --
		// primary or extra, no exceptions, never reuses/inherits axes already showing.
		double zlo = L.z.empty() ? 0.0 : (double)L.z[0], zhi = zlo;
		for (float v : L.z) { if (v < zlo) zlo = v; if (v > zhi) zhi = v; }
		gmtvtk_show_new_element_h(handle, nm, L.x0, L.x1, L.y0, L.y1, zlo, zhi, 1, 0);
		return 1;
	}

	if (L.kind == VtkIoLoad::Mesh) {
		const int nv     = (int)(L.xyz.size() / 3);
		const int nfaces = (int)L.sides.size();
		// A mesh loads IN PLACE like everything else -- as its own Scene Objects layer of THIS window,
		// never a second window. An empty launcher is promoted (the mesh becomes the window's base
		// surface); a window already holding data gets the mesh as an extra layer.
		// The file's OWN colours, when it carries them (PLY red/green/blue, glTF COLOR_0, a .vtp's
		// cell colours). Handed to BOTH doors, so a coloured model looks the same whether it
		// promoted an empty launcher or landed as an extra.
		const unsigned char *frgb = L.frgb.empty() ? nullptr : L.frgb.data();
		const unsigned char *vrgb = L.vrgb.empty() ? nullptr : L.vrgb.data();
		const int ok = promote
			? gmtvtk_promote_fv_h(handle, L.xyz.data(), nv, L.sides.data(), nfaces, L.indices.data(),
			                      frgb, vrgb, nullptr, nullptr, nullptr, 0,
			                      L.x0, L.x1, L.y0, L.y1, L.z0, L.z1, 0, 1.0, 0, nm)
			: gmtvtk_add_mesh_h(handle, L.xyz.data(), nv, L.sides.data(), nfaces, L.indices.data(),
			                    frgb, vrgb, nullptr, nullptr, 0, /*geog=*/0, /*zscale=*/1.0, nm);
		if (!ok) return fail("the mesh could not be displayed");
		// SACRED_LAW.md raster-own-axes law: EACH raster/mesh creates ITS OWN axes, UNCONDITIONALLY.
		gmtvtk_show_new_element_h(handle, nm, L.x0, L.x1, L.y0, L.y1, L.z0, L.z1, 1, 0);
		return 1;
	}

	// Lines / points are OVERLAYS, and an overlay needs a frame to live in. An empty launcher gets the
	// same blank 2x2 hidden base surface the SHAPENC vector path already promotes it with (drop.jl's
	// _add_shapenc_bounded) -- one way to frame vector data, not a second.
	if (promote) {
		const float blank[4] = { 0.f, 0.f, 0.f, 0.f };
		const double px = (L.x1 - L.x0) * 0.05, py = (L.y1 - L.y0) * 0.05;
		gmtvtk_promote_surface_h(handle, blank, 2, 2, L.x0 - px, L.x1 + px, L.y0 - py, L.y1 + py, 0,
		                         nullptr, nullptr, 0, nullptr, 0, 0, 0, 1, "", /*zlayout=*/0);
		gmtvtk_hide_surface(handle);
	}
	const int npts = (int)(L.xyz.size() / 3);
	const int mode = (L.kind == VtkIoLoad::Lines) ? 1 : 0;
	const int nseg = (L.kind == VtkIoLoad::Lines) ? (int)L.segoff.size() - 1 : 0;
	const int ok = gmtvtk_add_overlay_h(handle, L.xyz.data(), npts,
	                                    mode ? L.segoff.data() : nullptr, nseg,
	                                    mode, 0.9, 0.35, 0.1, 0.0, 0.0, nm);
	if (!ok) return fail("the overlay could not be added to the window");
	// SACRED_LAW.md "Vector-import-onto-existing-display law": a line/points OVERLAY is drawn ON TOP
	// of whatever is already there and must NEVER reframe/hide it — the opposite of the Grid/Mesh
	// branches above. `gmtvtk_show_new_element_h` (their reframe+hide-others call) is deliberately
	// NOT called here. The `promote` scaffold above (padded to L's own bbox) already gives an EMPTY
	// launcher its frame; a populated window keeps its existing raster's axes untouched, exactly like
	// the GMT-table drop path (drop.jl's `_open_spec_into`, gated off `_adopt_new_element` for
	// `GMTdataset`/`Vector{GMTdataset}`) — this is the SAME rule for the VTK-file door, not a second
	// one. Found still violating it 2026-08-02: this call used to fire unconditionally here, framing
	// the window to the overlay's own extent and hiding every raster under it.
	return 1;
}

// Remove an EXTRA grid (a dropped/added grid surface, addressed by its Scene Objects name) IN PLACE,
// same teardown as the grid row's "Remove" menu item. Used by the "layerN" transplant path:
// Julia removes the blank grid, then re-adds a FILLED grid under the SAME name. Returns 1 if removed,
// 0 if no extra grid carried that name (or the window is dead).
GMTVTK_API int gmtvtk_remove_grid_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !name[0]) return 0;
	const std::string want = name;
	for (size_t i = 0; i < s->extras.size(); ++i) {
		if (s->extras[i].isImage || s->extras[i].name != want) continue;
		sceneRemoveExtraAt(s, i);                // THE removal (50_scene.cpp), same as the row's Remove
		return 1;
	}
	return 0;
}

// Remove an EXTRA image by its Scene Objects name — the image twin of gmtvtk_remove_grid_h above,
// through the SAME `sceneRemoveExtraAt` the image row's own "Remove" uses. Returns 1 if removed, 0 if
// no extra image carried that name (or the window is dead).
GMTVTK_API int gmtvtk_remove_image_h(void *handle, const char *name) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !name || !name[0]) return 0;
	const std::string want = name;
	for (size_t i = 0; i < s->extras.size(); ++i) {
		if (!s->extras[i].isImage || s->extras[i].name != want) continue;
		sceneRemoveExtraAt(s, i);
		return 1;
	}
	return 0;
}

// Julia toggles whether a transplant undo is currently available (set true after a transplant, false
// after it is undone). Gates the "Undo transplant" rectangle-menu entry so it vanishes once applied.
GMTVTK_API void gmtvtk_set_transplant_undo(void *handle, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (sceneAlive(s)) s->transplantUndoAvail = (on != 0);
}

// Pump the Qt event loop once. Returns the number of viewer windows still open
// (0 = all closed; the host can stop pumping).
// NON-REENTRANT, and this is not a nicety. The Julia pump Timer calls this ~50 Hz. A Qt handler run
// from here can call BACK into Julia (every tool that hands work to the host does), and that Julia
// code yields to its own scheduler the moment it waits on anything — a download, a sleep. The
// scheduler is then free to fire the pump Timer AGAIN, which re-enters this function while the first
// call is still on the stack: two Qt event loops nested inside each other, delivering events to
// widgets that the outer frame is in the middle of using, and destroying objects it will touch when
// it resumes. That is a random crash whose cause is whatever was on screen at the time.
//
// One flag makes the second tick a no-op instead. The window count is still returned truthfully, so
// the pump keeps ticking and never mistakes this for "all windows closed".
GMTVTK_API int gmtvtk_process_events(void) {
	static bool inPump = false;
	if (inPump) return g_openWindows;              // a nested tick: let the outer one finish
	// THE RE-ENTRY FLAG IS CLEARED ON EVERY EXIT PATH, including an exception thrown inside the
	// pump. processEvents() runs the Julia callbacks (the in-window console, every tool's
	// registration), and one of those throwing used to leave `inPump` stuck TRUE for the life of
	// the process: from then on this function returned immediately without pumping anything, so the
	// window stopped processing events entirely while still looking alive. That is the whole of
	// what CI reported on 2026-09-12 (a console redirect_stdout throwing on a headless runner,
	// src/console.jl): a QTimer that never advanced, and a close that destroyed a dialog whose
	// deferred deletes had been piling up unprocessed. A Julia exception is not guaranteed to run
	// C++ destructors on every platform, so this is belt AND braces: an RAII guard, plus a catch
	// that records what it swallowed instead of losing it.
	struct PumpGuard {
		bool &flag;
		~PumpGuard() { flag = false; }
	} guard{inPump};
	inPump = true;
	if (g_app) {
		try { g_app->processEvents(); }
		catch (const std::exception &e) { gmtvtkRecordMessage(QString("pump: ") + e.what()); }
		catch (...) { gmtvtkRecordMessage("pump: a callback threw a non-C++ exception"); }
	}
	return g_openWindows;
}

// Pixel size of one Scene's VTK render surface. Movie generation snapshots this once and refuses
// a mid-run resize, because ffmpeg image sequences must have one stable geometry.
GMTVTK_API int gmtvtk_render_size_h(void *handle, int *w, int *h) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->widget || !s->widget->renderWindow()) return 0;
	const int *sz = s->widget->renderWindow()->GetSize();
	if (w) *w = sz[0];
	if (h) *h = sz[1];
	return (sz[0] > 0 && sz[1] > 0) ? 1 : 0;
}

// TURN THIS WINDOW INTO A PHOTO BOOTH: off the screen, stripped of chrome, surface sized to the data.
//
// A host that composes a picture from renders (Aquamoto's per-side illumination) needs a window to
// render INTO, and that window has no business being seen: during an animation two of them would sit
// beside the user's window flickering once per frame. It also has no business carrying a menu bar,
// docks, a status bar or the bottom tab strip, which claim the frame's height before the GL widget
// gets any -- which is why asking a normal window for a 640x385 surface left the widget two pixels
// tall (measured; the capture came back 125x2).
//
// So: every dock and every piece of chrome hidden, then the window moved far off-screen, then the
// surface sized. It is still a REAL window with a real GL context -- VTK renders and
// gmtvtk_capture_rect_rgb grabs exactly as before, because nothing about the pipeline changes when
// the frame is not on a monitor. It is simply never shown to anybody.
//
// Returns 1 when the surface came out within a couple of pixels of w x h, 0 otherwise (the window is
// still a usable photo booth either way -- the caller just works at the size it got).
GMTVTK_API int gmtvtk_set_render_size_h(void *handle, int w, int h);   // defined just below

GMTVTK_API int gmtvtk_make_photo_window_h(void *handle, int w, int h) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->win || !s->widget) return 0;
	for (QDockWidget *d : s->win->findChildren<QDockWidget*>())
		d->hide();
	if (QMenuBar *mb = s->win->menuBar())       mb->hide();
	if (QStatusBar *sb = s->win->statusBar())   sb->hide();
	if (QToolBar *tb = s->win->findChild<QToolBar*>()) tb->hide();
	for (QToolBar *tb : s->win->findChildren<QToolBar*>()) tb->hide();
	// A MAXIMIZED WINDOW CANNOT BE RESIZED. `resize()` on one is ignored by the window manager, so the
	// GL surface stayed at the screen's size and every grab came back at screen resolution — measured:
	// asked for 640x385, surface 2475x1800, and the capture 1585 px wide. The state goes first, then
	// the size can land.
	s->win->setWindowState(s->win->windowState() & ~Qt::WindowMaximized & ~Qt::WindowFullScreen);
	s->win->showNormal();
	QApplication::processEvents();
	// OFF THE SCREEN, not hidden: hiding a window tears its GL surface down on some drivers, and a
	// torn-down surface renders nothing. Moved instead, so it keeps a live context nobody can see.
	s->win->move(-10000, -10000);            // off screen, inside the ±32768 physical limit (see above)
	QApplication::processEvents();
	return (w > 1 && h > 1) ? gmtvtk_set_render_size_h(handle, w, h) : 1;
}

// SIZE THIS WINDOW'S RENDER SURFACE to w x h pixels (the GL viewport, not the frame).
//
// For a host that photographs a window rather than looking at it, the render size IS the cost: a
// 640x385 grid shown in a ~980x1275 viewport renders and grabs five times the pixels a
// node-resolution consumer can use. Sizing the surface to the data makes the capture native.
//
// The top level is resized by the DELTA between the current surface and the wanted one, so menu bar,
// docks and frame are accounted for without assuming any of their sizes. Returns 1 when the surface
// ended up within a pixel or two of the request (Qt clamps to the widget's minimums and to the
// screen), 0 when it could not be honoured -- the caller then simply works at whatever size it got.
GMTVTK_API int gmtvtk_set_render_size_h(void *handle, int w, int h) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->widget || !s->win || w < 2 || h < 2) return 0;
	vtkRenderWindow *rw = s->widget->renderWindow();
	if (!rw) return 0;
	const int *sz = rw->GetSize();
	if (!sz || sz[0] <= 0 || sz[1] <= 0) return 0;
	if (sz[0] == w && sz[1] == h) return 1;
	// The GL widget lives in a layout, so it cannot be resized directly -- grow/shrink the window by
	// the shortfall and let the layout hand the difference to the widget.
	//
	// AND VERIFY, BECAUSE THE LAYOUT MAY REFUSE. Menu bar, docks, status bar and the bottom tab strip
	// all claim height first; asking a window for less than they need leaves the GL widget with
	// whatever is left, which can be a couple of pixels. (Measured: requesting 640x385 produced a
	// surface so short the capture came back 125x2.) A resize that did not land is UNDONE -- the
	// caller gets 0 and a window exactly as it was, never a ruined one.
	const int ow = s->win->width(), oh = s->win->height();
	s->widget->setMinimumSize(1, 1);
	s->win->resize(ow + (w - sz[0]), oh + (h - sz[1]));
	QApplication::processEvents();
	const int *now = rw->GetSize();
	if (now && std::abs(now[0] - w) <= 2 && std::abs(now[1] - h) <= 2)
		return 1;
	s->win->resize(ow, oh);
	QApplication::processEvents();
	return 0;
}

// Save a PNG of one SPECIFIC Scene render surface. Movie generation must never depend on
// g_lastRW: another window can become "last" between frames while the Qt event loop is pumping.
// `scale` uses vtkWindowToImageFilter's integer magnification and leaves the on-screen window size
// untouched. We force exactly one render after the host has applied all frame mutations, then read
// the back buffer so the captured image is the frame just rendered by this Scene.
GMTVTK_API int gmtvtk_save_png_h(void *handle, const char *path, int scale) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !s->widget || !s->widget->renderWindow() || !path || !path[0]) return 0;
	vtkRenderWindow *rw = s->widget->renderWindow();
	rw->Render();
	vtkNew<vtkWindowToImageFilter> w2i;
	w2i->SetInput(rw);
	w2i->SetScale(scale > 0 ? scale : 1);
	w2i->ShouldRerenderOn();       // needed for SetScale > 1; rerenders the SAME Scene deterministically
	w2i->ReadFrontBufferOff();
	w2i->Update();
	vtkNew<vtkPNGWriter> wr;
	wr->SetFileName(path);
	wr->SetInputConnection(w2i->GetOutputPort());
	wr->Write();
	return 1;
}

// Save a PNG of the most-recent window (for verification/offscreen capture).
GMTVTK_API int gmtvtk_save_png(const char *path) {
	if (!g_lastRW) return 0;
	vtkNew<vtkWindowToImageFilter> w2i;
	w2i->SetInput(g_lastRW);
	w2i->ShouldRerenderOff();      // capture the DISPLAYED frame, not a clean re-render
	w2i->ReadFrontBufferOn();      // -> GPU-specific artifacts (e.g. grey cells) are visible
	w2i->Update();
	vtkNew<vtkPNGWriter> wr;
	wr->SetFileName(path);
	wr->SetInputConnection(w2i->GetOutputPort());
	wr->Write();
	return 1;
}

// Orbit a window's camera (azimuth/elevation degrees) + re-render. For scripted verification
// from a chosen view (the interactive user does this with the mouse).
GMTVTK_API void gmtvtk_orbit(void *handle, double az, double el, double zoom) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	vtkCamera *cam = s->ren->GetActiveCamera();
	const double tA = lodNowMs();
	cam->Azimuth(az);
	cam->Elevation(el);
	cam->OrthogonalizeViewUp();
	if (zoom > 0.0) cam->Zoom(zoom);                 // camera Modified -> the LOD refine runs in here
	const double tB = lodNowMs();
	s->ren->ResetCameraClippingRange();
	const double tC = lodNowMs();
	s->widget->renderWindow()->Render();
	if (g_lodTrace) {
		fprintf(stdout, "[orbit] cam+lod %6.1f | clip %5.1f | render %6.1f ms\n",
		        tB - tA, tC - tB, lodNowMs() - tC);
		fflush(stdout);
	}
}

// Place the camera by AZIMUTH / ELEVATION / visible WIDTH, all in the data's own units — the same
// placement the Aquamoto Cinema tab's view boxes make (sceneSetViewAzElSpan, 10_geometry.cpp), so a
// script and the dialog put the camera in exactly the same spot for the same numbers.
//
// `az` is the bearing the camera looks FROM (0 = from the south/-y edge, 90 = from +x), `el` its
// height angle, `width` the scene width the view spans (<= 0 keeps the current zoom), `ve` the
// vertical exaggeration (<= 0 keeps it). `useFocus != 0` looks at (fx, fy, fz) in data units;
// otherwise the drawn surface's own centre. `gmtvtk_orbit` stays what it is — a RELATIVE nudge,
// the mouse's move; this is the absolute placement.
GMTVTK_API int gmtvtk_set_view_azel_h(void *handle, double az, double el, double width, double ve,
                                      int useFocus, double fx, double fy, double fz) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	const double f[3] = { fx, fy, fz };
	sceneSetViewAzElSpan(s, az, el, width, useFocus ? f : nullptr, ve);
	return 1;
}

// …and read the same three numbers back off the live camera (out3 = az, el, width), so a caller can
// show where the mouse has just put the view instead of its own stale idea of it.
GMTVTK_API int gmtvtk_get_view_azel_h(void *handle, double *out3) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s) || !out3) return 0;
	return sceneGetViewAzElSpan(s, out3[0], out3[1], out3[2]) ? 1 : 0;
}

// One ROW of the window's active data layer as (x, z) in data units — the η(x) profile of the slice
// on screen, the same series the Cinema tab's floating figure draws (sceneGridRowSeries). `y` picks
// the row (nearest node), `x0`/`x1` the range (x1 <= x0 = to the east edge). Fills at most `cap`
// points into `xs`/`zs` and returns how many; pass xs = null to ask for the count only.
GMTVTK_API int gmtvtk_grid_row_h(void *handle, double y, double x0, double x1,
                                 double *xs, double *zs, int cap) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	std::vector<double> vx, vz;
	if (!sceneGridRowSeries(s, y, x0, x1, vx, vz)) return 0;
	const int n = (int)vx.size();
	if (!xs || !zs || cap <= 0) return n;
	const int m = std::min(n, cap);
	std::copy(vx.begin(), vx.begin() + m, xs);
	std::copy(vz.begin(), vz.begin() + m, zs);
	return m;
}

// THE method setter, exported. `look`: 0 = none, 1 = VTK (PBR), 2 = Hillshade (Lambert),
// 3 = Hillshade (grdimage) — the four relief looks. `keepModel != 0` keeps a loaded Illumination
// model instead of dropping it, which is what the tool's own models (2/3/4/9) need: they push a
// reflectance and then declare the method that consumes it.
//
// Choosing the method is an ACT, and this is the only place it happens. Nothing that merely refreshes
// data — a new slice, a re-lit water surface — may reach it.
GMTVTK_API void gmtvtk_set_relief_look_h(void *handle, int look, int keepModel) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	sceneSetReliefLook(s, look, keepModel != 0);
}

// Open the Illumination dialog on this window, aimed at one side (`side`: 0 water, 1 land, -1 the
// whole window) — the SAME door the viewer's toolbar button and the two buttons beside Shade Water /
// Shade Land go through (`showIllumination`, 70_window.cpp), so a host that opens it gets exactly the
// dialog a click gets, aim and title included.
GMTVTK_API void gmtvtk_show_illumination_h(void *handle, int side) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	showIllumination(s->widget ? s->widget->window() : nullptr, s, side);
}

// THE method setter AIMED AT ONE AQUAMOTO SIDE (`side`: 0 = water, 1 = land; < 0 = the whole window,
// which is the plain setter above). A tsunami layer's water and land stand on different surfaces and
// each carries its own method, so the two palette buttons beside Shade Water / Shade Land send their
// choice here instead of to the window-wide setter — which would put BOTH sides on it.
GMTVTK_API void gmtvtk_set_relief_look_side_h(void *handle, int look, int keepModel, int side) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	if (side < 0) sceneSetReliefLook(s, look, keepModel != 0);
	else          sceneSetReliefLookAquaSide(s, look, side, keepModel != 0);
}

// Drop ONE Aquamoto side's loaded Illumination model ("Remove illumination" aimed at a side). The
// window-wide removal is `gmtvtk_set_shade_intensity_h` with a null grid and model < 0, and it drops
// BOTH sides on purpose; this is the same act for a single side, so removing the water's light leaves
// the land's exactly as the user set it. That side also stops shading (its snapshot's own look flags
// go off), which is what "removed" means to the eye — the other side's snapshot is untouched.
GMTVTK_API void gmtvtk_clear_shade_side_h(void *handle, int side) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	dropExternShadeSide(s, side);
	AquaSideShade &A = (side == 1) ? s->aquaLandShade : s->aquaWaterShade;
	A.useHillshade = false;
	A.litBake      = false;
	applyShading(s);
}

// Is an Illumination MODEL still loaded on ONE Aquamoto side (`side`: 0 = water, 1 = land)? 1 = yes.
// The per-side counterpart of the question below, and asked for the same reason: the water side is
// re-lit at every timestep from the model it was given, and picking a LOOK for that side drops it —
// so the host must ask about THAT side, not about "either side", or the water would keep re-pushing a
// model the user replaced just because the land still holds one.
GMTVTK_API int gmtvtk_has_extern_shade_side_h(void *handle, int side) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	return haveExternShade((side == 1) ? s->shadeInLand : s->shadeIn) ? 1 : 0;
}

// Is an Illumination MODEL still loaded on this window (an externally computed reflectance)? 1 = yes.
// The host asks before re-pushing one: picking a relief look (VTK PBR, grdimage, Lambert) DROPS the
// loaded model — `sceneSetReliefLook` -> `dropExternShade` — because the looks and the models are
// alternatives. Without this question the host kept re-pushing the old model at every slice change,
// and each push force-sets useHillshade/hillGrd, silently putting the window back on a hillshade
// method a moment after the user had chosen another one.
GMTVTK_API int gmtvtk_has_extern_shade_h(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return 0;
	return (haveExternShade(s->shadeIn) || haveExternShade(s->shadeInLand)) ? 1 : 0;
}

// Is the window drawing its layer as a FLAT DRAPED IMAGE (1) or as a 3-D SURFACE (0)? The host asks
// so it can hand over what that mode actually consumes: a 3-D surface is coloured from the grid + its
// CPT and never looks at a composited texture, so building one for it is pure waste — and the flat
// push would knock the window out of 3-D on every frame. -1 = dead handle.
GMTVTK_API int gmtvtk_layer_is_image_h(void *handle) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return -1;
	return s->layerImgMode ? 1 : 0;
}

// What the DATA on screen adds to the window title, after the zoom percentage — an Aquamoto slice's
// model time ("t = 122.5 s"). Empty clears it. The title is composed in ONE place (updateTitleZoom),
// so this never fights the zoom readout or the file name.
GMTVTK_API void gmtvtk_set_title_extra_h(void *handle, const char *text) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return;
	sceneSetTitleExtra(s, text ? QString::fromUtf8(text) : QString());
}

// Toggle red/cyan ANAGLYPH stereo on the window. on=1 enable, on=0 disable, on<0 flip.
// Sets the stereo TYPE to anaglyph first so it renders on a normal monitor (VTK's default
// CrystalEyes type needs quad-buffer hardware/shutter glasses and shows nothing without them).
// Returns the new state: 1 = on, 0 = off, -1 = dead handle.
GMTVTK_API int gmtvtk_set_stereo(void *handle, int on) {
	Scene *s = static_cast<Scene*>(handle);
	if (!sceneAlive(s)) return -1;
	vtkRenderWindow *rw = s->widget->renderWindow();
	const int want = (on < 0) ? (rw->GetStereoRender() ? 0 : 1) : (on ? 1 : 0);
	rw->SetStereoTypeToAnaglyph();
	rw->SetStereoRender(want);
	rw->Render();
	return want;
}

// ============================================================================
//  X,Y plot tool (65_xyplot.cpp) — standalone 2-D plotter. Its opaque handle is
//  an XYPlot* (NOT a Scene*), so it has its own is_alive/close/raise. It shares
//  the QApplication + the gmtvtk_process_events pump with the 3-D windows.
// ============================================================================

// Open an empty X,Y plot window (non-blocking; pump gmtvtk_process_events). Returns
// the opaque XYPlot *handle; add curves with gmtvtk_xyplot_add_series.
GMTVTK_API void *gmtvtk_xyplot_open(const char *title) {
	return buildXYPlot(title);
}

// Add one (x,y) series of `n` points to a plot window. `name` labels it in the
// legend / Object Manager (null -> "Line N"). (r,g,b) in 0..1 is the line colour
// (pass r<0 for the default); `width` in px (<=0 -> default). Returns the series
// index, or -1 on a dead handle / bad input. Renders immediately.
GMTVTK_API int gmtvtk_xyplot_add_series(void *handle, const double *x, const double *y, int n,
                                        const char *name, double r, double g, double b, double width,
                                        int lineType, int marker, double markerSize) {
	return xyAddSeries(static_cast<XYPlot*>(handle), x, y, n, name, r, g, b, width,
	                   lineType, marker, markerSize);
}

// Same series-add as above, drawn as BARS (histogram / bar graph) instead of a polyline. `barWidth`
// is in X DATA units; pass <=0 to size the bars from the data (90% of the median x spacing).
// `width` is the bars' OUTLINE pen, in px, as everywhere else. Same one xyAddSeries underneath, so
// a bar series is a first-class series: Object Manager row, properties, save, page copy, delete.
GMTVTK_API int gmtvtk_xyplot_add_bars(void *handle, const double *x, const double *y, int n,
                                      const char *name, double r, double g, double b,
                                      double width, double barWidth) {
	return xyAddSeries(static_cast<XYPlot*>(handle), x, y, n, name, r, g, b, width,
	                   -1, -1, -1.0, /*kind=*/1, barWidth);
}

// Add a screen-constant "+" cross at data point (x,y) -- e.g. the Tide tool's "Now" indicator.
// sizePx is the on-screen half-arm-length target (both arms always equal, independent of X/Y data
// scale, recomputed every render so it survives zoom/pan/resize); widthPx is the stroke thickness,
// a real (not VTK-marker-hijacked) line width. Returns the series index, or -1 on a dead handle.
GMTVTK_API int gmtvtk_xyplot_add_now_cross(void *handle, double x, double y,
                                           double r, double g, double b,
                                           double sizePx, double widthPx, const char *name) {
	return xyAddNowCross(static_cast<XYPlot*>(handle), x, y, r, g, b, sizePx, widthPx, name);
}

// Remove every series from a plot window.
GMTVTK_API void gmtvtk_xyplot_clear(void *handle) {
	xyClear(static_cast<XYPlot*>(handle));
}

// Is an X,Y plot handle still live (its window open)? 1 = yes, 0 = closed/invalid.
GMTVTK_API int gmtvtk_xyplot_is_alive(void *handle) {
	return xyAlive(static_cast<XYPlot*>(handle)) ? 1 : 0;
}

// Close an X,Y plot window programmatically.
// The window is destroyed by the EVENT LOOP, some time after this returns. For a plot with no owner
// dock to park in, that close is final, so the handle is marked dead HERE — otherwise it keeps
// reporting alive in the gap, and the "one window, new page" reuse (`_XY_CURRENT`, xyplot.jl) hands
// the next `xyplot()` a dying window plus its stale series (test-scene-gui's X,Y items saw series
// counts of 3 and 5 where 0 and 2 were due). An OWNED plot PARKS instead of dying — it is meant to
// stay alive and restorable, so it is left alone.
GMTVTK_API void gmtvtk_xyplot_close(void *handle) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !p->win) return;
	if (!p->owner) p->tearingDown = true;
	p->win->close();
}

// Tell an X,Y plot window which 3-D viewer it belongs to. That viewer's Scene Objects dock is where
// the plot PARKS as a handle when its window is closed with the X (instead of being destroyed):
// double-click the row to bring it back, or use its menu to delete it for good. Without an owner
// there is no dock to park in and the X closes the window for real, as before. Call right after
// gmtvtk_xyplot_open when the plot was opened from a viewer window.
GMTVTK_API void gmtvtk_xyplot_set_owner(void *handle, void *scene) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p)) return;
	Scene *s = static_cast<Scene*>(scene);
	p->owner = (s && sceneAlive(s)) ? s : nullptr;
	// An owned plot parks on MINIMISE too, like every tool that has a window to park in. Installed
	// once per plot; a plot with no owner keeps the window manager's own minimise.
	if (p->owner && p->win && !p->win->property("igmtMinParks").toBool()) {
		p->win->setProperty("igmtMinParks", true);
		parkOnMinimise(p->win, [p]() { xyParkNow(p); });
	}
}

// Bring an X,Y plot window to the front.
GMTVTK_API void gmtvtk_xyplot_raise(void *handle) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !p->win) return;
	p->win->setWindowState(p->win->windowState() & ~Qt::WindowMinimized);
	p->win->showNormal(); p->win->raise(); p->win->activateWindow();
}

// Bring an X,Y plot window to the front WHATEVER state it is in: a parked one comes back through its
// own way back (xyUnpark — its Scene Objects row goes too), any other is raised.
GMTVTK_API void gmtvtk_xyplot_bring_front(void *handle) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !p->win) return;
	if (p->parked) xyUnpark(p);
	else           gmtvtk_xyplot_raise(handle);
}

// Set the X-axis TIME mode of an X,Y plot window: X is read as Unix epoch SECONDS and the bottom
// axis ticks are formatted accordingly. fmt: 0 = linear (plain numbers), 1 = date (auto by span),
// 2 = date yyyy-mm-dd, 3 = time HH:MM, 4 = decimal year, 5 = day-of-year. Ticks auto-update on
// zoom/pan. No-op on a dead handle.
GMTVTK_API void gmtvtk_xyplot_set_xtime(void *handle, int fmt) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return;
	xySetXTime(p, fmt);
}

// Current page's X-axis time mode (0 = linear, 1..5 as gmtvtk_xyplot_set_xtime). 0 on a dead handle.
// Lets Julia read the parent page's mode so a derivative result (same x = time) inherits it.
GMTVTK_API int gmtvtk_xyplot_get_xtime(void *handle) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return 0;
	return xyCur(p).xTimeFmt;
}

// Toggle log scaling on an X,Y plot axis. axis: 0 = X (bottom), 1 = Y (left). on != 0 enables.
// Data must be positive for VTK to activate it. No-op on a dead handle.
GMTVTK_API void gmtvtk_xyplot_set_logscale(void *handle, int axis, int on) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return;
	xySetLog(p, axis, on != 0);
}

// Draw the CURRENT page as one of the plot-type gallery's types, by its gallery name ("stairs",
// "scatter", "bar stack", ...) — the same xySetPlotType a click on the gallery runs. 1 = done, 0 =
// dead handle or unknown name.
GMTVTK_API int gmtvtk_xyplot_set_plot_type(void *handle, const char *name) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return 0;
	return xySetPlotTypeByName(p, name) ? 1 : 0;
}

// The CURRENT page's look for a plot type that draws its own frame (radar, rose, biplot, cornerplot,
// marginalhist): `square` != 0 = a square plot area, `hideAxes` != 0 = the chart's own axes and grid
// hidden, and the axes' limits [x0,x1] / [y0,y1] when finite (fixed, as Misc's zoom leaves them; NaN =
// automatic). No-op on a dead handle.
GMTVTK_API void gmtvtk_xyplot_set_page_look(void *handle, int square, int hideAxes,
                                            double x0, double x1, double y0, double y1) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return;
	XYPage &pg = xyCur(p);
	pg.square = square != 0;
	pg.axesHidden = hideAxes != 0;
	xyApplyPageLook(p, pg);
	auto lim = [](vtkAxis *a, double lo, double hi) {
		if (!std::isfinite(lo) || !std::isfinite(hi) || hi <= lo) return;
		a->SetBehavior(vtkAxis::FIXED);
		a->SetRange(lo, hi);
	};
	lim(pg.chart->GetAxis(vtkAxis::BOTTOM), x0, x1);
	lim(pg.chart->GetAxis(vtkAxis::LEFT), y0, y1);
	if (p->widget && p->widget->renderWindow())
		p->widget->renderWindow()->Render();
}

// Draw series `idx` of the CURRENT page as plot kind `kind` (XYSeries::kind: 0 line ... 8 filled polygons, 9 error
// bars, 10 bubbles, 11 arrows) — the host's way to make what the gallery's own types make. 1 = done, 0 = bad handle/index.
GMTVTK_API int gmtvtk_xyplot_set_series_kind(void *handle, int idx, int kind) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return 0;
	XYPage &pg = xyCur(p);
	if (idx < 0 || idx >= (int)pg.series.size() || kind < 0 || kind > 11)
		return 0;
	pg.series[idx].kind = kind;
	xyRebuildPlots(p);
	return 1;
}

// Attach to series `idx` of the CURRENT page the columns its points came from: `ncols` columns of
// `nrows` values (column-major, nrows must equal the series' own row count), `names` their headers
// separated by '\t', optionally followed by two more: the headers of the series' X and Y. "Show in
// Data Table" shows them before X and Y. 1 = done, 0 = bad handle/index/size.
GMTVTK_API int gmtvtk_xyplot_set_series_columns(void *handle, int idx, int ncols, int nrows, const double *data,
                                                const char *names) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || ncols < 0 || nrows < 0 || (ncols > 0 && !data))
		return 0;
	XYPage &pg = xyCur(p);
	if (idx < 0 || idx >= (int)pg.series.size())
		return 0;
	XYSeries &se = pg.series[idx];
	if (!se.table || (int)se.table->GetNumberOfRows() != nrows)
		return 0;
	const QStringList nm = QString::fromUtf8(names ? names : "").split('\t');
	se.srcCols.assign((size_t)ncols, std::vector<double>());
	se.srcNames.assign((size_t)ncols, std::string());
	for (int c = 0; c < ncols; ++c) {
		se.srcCols[c].assign(data + (size_t)c * nrows, data + (size_t)(c + 1) * nrows);
		se.srcNames[c] = c < nm.size() ? nm[c].toStdString() : QString("col %1").arg(c + 1).toStdString();
	}
	se.xName = ncols + 1 < nm.size() ? nm[ncols].toStdString() : std::string();
	se.yName = ncols + 1 < nm.size() ? nm[ncols + 1].toStdString() : std::string();
	return 1;
}

// Make the CURRENT page a biplot page (_xy_biplot_page, xyanalysis.jl): `explained` = the percentage of
// the variance each of the `n` principal components explains, `pcx`/`pcy` the two drawn (1-based), and
// `spec` the input it was drawn from, handed back in the "biplotpc:" request of the side panel
// (xyBiplotSyncUi) when it picks another pair. 1 = done, 0 = bad handle / arguments.
GMTVTK_API int gmtvtk_xyplot_set_biplot(void *handle, int n, const double *explained, int pcx, int pcy,
                                        const char *spec) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || n < 2 || !explained || pcx < 1 || pcx > n || pcy < 1 || pcy > n || pcx == pcy)
		return 0;
	XYPage &pg = xyCur(p);
	pg.bpVar.assign(explained, explained + n);
	pg.bpPC[0] = pcx;
	pg.bpPC[1] = pcy;
	pg.bpSpec = spec ? spec : "";
	xyBiplotSyncUi(p);
	return 1;
}

// The CURRENT page IS one GMT.jl function, drawn from `spec` (its input as Julia's own text, first line
// "fn=<function>"); `style` is a corner plot's (xyCornerStyleNames), whose side panel then shows.
GMTVTK_API int gmtvtk_xyplot_set_gmtjl(void *handle, int style, const char *spec) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !spec || !spec[0]) return 0;
	XYPage &pg = xyCur(p);
	pg.cpStyle = style;
	pg.gjSpec = spec;
	xyCornerSyncUi(p);
	return 1;
}

// The opacity (0..1) of series `idx`'s fill on the CURRENT page; < 0 gives it back its kind's own.
GMTVTK_API int gmtvtk_xyplot_set_series_fill_alpha(void *handle, int idx, double alpha) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p)) return 0;
	XYPage &pg = xyCur(p);
	if (idx < 0 || idx >= (int)pg.series.size()) return 0;
	pg.series[idx].fillAlpha = alpha;
	xyApplyStyle(p, pg.series[idx]);
	return 1;
}

// Drop every label of the CURRENT page (a biplot redrawn on another pair puts its names back).
GMTVTK_API void gmtvtk_xyplot_clear_labels(void *handle) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return;
	xyCur(p).labels.clear();
}

// Give series `idx` of the CURRENT page an entry in the legend (on != 0) or none (on = 0): it is still drawn.
// 1 = done, 0 = bad handle/index.
GMTVTK_API int gmtvtk_xyplot_set_series_legend(void *handle, int idx, int on) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return 0;
	XYPage &pg = xyCur(p);
	if (idx < 0 || idx >= (int)pg.series.size())
		return 0;
	XYSeries &se = pg.series[idx];
	se.inLegend = on != 0;
	xyApplyStyle(p, se);
	if (p->widget && p->widget->renderWindow())
		p->widget->renderWindow()->Render();
	return 1;
}

// The CURRENT page's chart, as it is on screen, written to the PNG `path` (the chart only: no menus,
// gallery or Object Manager). 1 = written.
GMTVTK_API int gmtvtk_xyplot_save_png(void *handle, const char *path) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !path || !p->widget || !p->widget->renderWindow())
		return 0;
	vtkRenderWindow *rw = p->widget->renderWindow();
	rw->Render();
	vtkNew<vtkWindowToImageFilter> w2i;
	w2i->SetInput(rw);
	w2i->ReadFrontBufferOff();
	w2i->Update();
	vtkNew<vtkPNGWriter> wr;
	wr->SetFileName(path);
	wr->SetInputConnection(w2i->GetOutputPort());
	wr->Write();
	return 1;
}

// The current page as a figure, format by the file's extension (.pdf .ps .svg .png .jpg) — the same
// xyExportFigure File > Export figure runs. 1 = written, 0 = not (the reason goes to the Messages log).
GMTVTK_API int gmtvtk_xyplot_export(void *handle, const char *path) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !path)
		return 0;
	const QString err = xyExportFigure(p, QString::fromUtf8(path));
	if (!err.isEmpty()) xyLog(p, "Export figure: " + err);
	return err.isEmpty() ? 1 : 0;
}

// Resize the X,Y window to w x h pixels (what a figure for the documentation is taken at). 1 = done.
GMTVTK_API int gmtvtk_xyplot_set_window_size(void *handle, int w, int h) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !p->win || w < 200 || h < 150)
		return 0;
	p->win->resize(w, h);
	for (int i = 0; i < 5; ++i) QApplication::processEvents();
	return 1;
}

// The per-point values of series `idx` of the CURRENT page (what errorbar / bubblechart draw): `what`
// 0 = Y error bars, 1 = X error bars (lower deltas `a`, upper `b`; b NULL = symmetric), 2 = bubble
// sizes (`a`). n values, one per row. Nothing is redrawn: the host sets the kind next. 1 = done.
GMTVTK_API int gmtvtk_xyplot_set_point_values(void *handle, int idx, int what, const double *a, const double *b, int n) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !a || n < 0)
		return 0;
	XYPage &pg = xyCur(p);
	if (idx < 0 || idx >= (int)pg.series.size() || what < 0 || what > 2)
		return 0;
	XYSeries &se = pg.series[idx];
	const std::vector<double> va(a, a + n), vb = b ? std::vector<double>(b, b + n) : va;
	if (what == 0)      { se.errYlo = va; se.errYhi = vb; }
	else if (what == 1) { se.errXlo = va; se.errXhi = vb; }
	else                  se.bubble = va;
	return 1;
}

// Put a text on the CURRENT page at DATA position (x, y) — drawn by the chart, so it follows zoom and
// pan. Colour r,g,b in 0..1, `size` in points, ha / va: -1 left/bottom, 0 centre, 1 right/top.
GMTVTK_API void gmtvtk_xyplot_add_label(void *handle, double x, double y, const char *text,
                                        double r, double g, double b, double size, int ha, int va) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !text)
		return;
	XYLabel l;
	l.x = x; l.y = y; l.text = text; l.r = r; l.g = g; l.b = b;
	l.size = size > 0 ? size : 11; l.ha = ha; l.va = va;
	xyCur(p).labels.push_back(l);
	if (p->widget && p->widget->renderWindow())
		p->widget->renderWindow()->Render();
}

// Make the label just added to the CURRENT page (gmtvtk_xyplot_add_label) bold, or not.
GMTVTK_API void gmtvtk_xyplot_label_bold(void *handle, int bold) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || xyCur(p).labels.empty())
		return;
	xyCur(p).labels.back().bold = bold != 0;
	if (p->widget && p->widget->renderWindow())
		p->widget->renderWindow()->Render();
}

// Tie the label just added to the CURRENT page (gmtvtk_xyplot_add_label) to the series named `owner`:
// it then shows only while that series is checked, and is deleted with it. "" unties it.
GMTVTK_API void gmtvtk_xyplot_label_owner(void *handle, const char *owner) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || xyCur(p).labels.empty())
		return;
	xyCur(p).labels.back().owner = owner ? owner : "";
	if (p->widget && p->widget->renderWindow())
		p->widget->renderWindow()->Render();
}

// Spector-Grant depth-to-sources over band [xa,xb] of series `sel` (the SAME fit the interactive
// drag tool runs): fit ln(power) vs wavenumber, return depth = |slope|/(4Ï€)·unit in metres. Returns
// NaN on a dead handle / bad series / < 2 positive-power points in the band. Programmatic twin of
// the Analysis > "Depth to sources (Spector-Grant)" drag tool.
GMTVTK_API double gmtvtk_xyplot_specgrant(void *handle, int sel, double xa, double xb, double unit) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return std::nan("");
	double slope, inter, depth, xlo, xhi;
	if (!xySGFit(p, sel, xa, xb, unit, slope, inter, depth, xlo, xhi))
		return std::nan("");
	return depth;
}

// Append a line to the X,Y window's collapsible Console panel (and echo on the status bar). Used by
// the Julia callbacks to surface errors/results IN the window instead of only on the REPL's stderr.
// is_error != 0 auto-expands the (default-collapsed) panel. No-op on a dead handle / null msg.
GMTVTK_API void gmtvtk_xyplot_log(void *handle, const char *msg, int is_error) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !msg)
		return;
	xyLog(p, QString::fromUtf8(msg), is_error != 0);
}

// Run an Analysis op exactly as the Analysis menu does: gate on the wired callback + the current
// Object-Manager series (xyCurrentSel, which now defaults to the last series), then dispatch to
// Julia. Returns the series index used, or -1 if not wired / no series. The programmatic twin of
// clicking an Analysis menu item — used by tests and scripts.
GMTVTK_API int gmtvtk_xyplot_run_analysis(void *handle, const char *op) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !op)
		return -1;
	if (!g_juliaXYAna) { xyLog(p, "Analysis: not wired (rebuild the DLL + restart Julia)", true); return -1; }
	const int sel = xyCurrentSel(p);
	if (sel < 0) { xyLog(p, "Select a series in the Object Manager first", true); return -1; }
	g_juliaXYAna(p, op, sel);
	return sel;
}

// Set the bottom (X) and left (Y) axis titles of an X,Y plot window. Null leaves a
// title unchanged. Renders.
GMTVTK_API void gmtvtk_xyplot_set_labels(void *handle, const char *xlabel, const char *ylabel) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return;
	if (xlabel) xyCur(p).chart->GetAxis(vtkAxis::BOTTOM)->SetTitle(xlabel);
	if (ylabel) xyCur(p).chart->GetAxis(vtkAxis::LEFT)->SetTitle(ylabel);
	if (p->widget && p->widget->renderWindow())
		p->widget->renderWindow()->Render();
}

// Set (or clear, with null/empty) the rich-text header strip above an X,Y plot window's chart —
// e.g. the Tide tool's "Next High Tide … / Time now … / Next Low Tide …" lines. HTML-ish rich
// text (Qt::RichText): <b>, <br>, and inline color spans all work. Hidden when empty.
GMTVTK_API void gmtvtk_xyplot_set_info(void *handle, const char *html) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !p->infoLabel)
		return;
	const bool has = html && html[0];
	p->infoLabel->setText(has ? QString::fromUtf8(html) : QString());
	p->infoLabel->setVisible(has);
	xyRebuildObjMgr(p);                    // (dis)appear in the Object Manager along with the text
}

// Add a new PAGE (Excel-like tab) to an X,Y window and switch to it, so the next gmtvtk_xyplot_*
// calls (add_series / set_labels) land on the fresh page. `name` labels the tab (null -> "Page N").
// Returns the new page index, or -1 on a dead handle. Used by Julia when an Analysis result's units
// don't fit the parent axes (FFT / autocorrelation / derivatives).
GMTVTK_API int gmtvtk_xyplot_add_page(void *handle, const char *name) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return -1;
	return xyNewPage(p, name, true);
}

// Number of series on the CURRENT page (-1 on a dead handle). Lets Julia iterate the page for Save.
GMTVTK_API int gmtvtk_xyplot_series_count(void *handle) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return -1;
	return (int)xyCur(p).series.size();
}

// Number of (x,y) points in series `sel` of the current page (-1 on a dead handle / bad index).
GMTVTK_API int gmtvtk_xyplot_series_npoints(void *handle, int sel) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p))
		return -1;
	std::vector<XYSeries> &series = xyCur(p).series;
	if (sel < 0 || sel >= (int)series.size() || !series[sel].table)
		return -1;
	return (int)series[sel].table->GetNumberOfRows();
}

// Copy series `sel` (current page) into caller buffers `x`,`y` (each at least `maxn` doubles).
// Returns the number of points copied (min(npoints, maxn)), or -1 on a dead handle / bad index.
// The C side owns the vtkTables; this hands Julia a snapshot so Analysis / Save can read the data
// that lives on the page actually being shown (Julia no longer mirrors per-page series).
GMTVTK_API int gmtvtk_xyplot_get_series(void *handle, int sel, double *x, double *y, int maxn) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !x || !y || maxn < 1)
		return -1;
	std::vector<XYSeries> &series = xyCur(p).series;
	if (sel < 0 || sel >= (int)series.size() || !series[sel].table)
		return -1;
	vtkTable *t = series[sel].table;
	const int n = std::min(maxn, (int)t->GetNumberOfRows());
	for (int r = 0; r < n; ++r) {
		x[r] = t->GetValue(r, 0).ToDouble();
		y[r] = t->GetValue(r, 1).ToDouble();
	}
	return n;
}

// Name of series `sel` on the current page, into `buf` (capacity `cap`, NUL-terminated). Returns the
// number of chars written (excluding NUL), or -1 on a dead handle / bad index. Lets Julia label an
// Analysis result "<name> <suffix>" without mirroring the names.
GMTVTK_API int gmtvtk_xyplot_series_name(void *handle, int sel, char *buf, int cap) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !buf || cap < 1)
		return -1;
	std::vector<XYSeries> &series = xyCur(p).series;
	if (sel < 0 || sel >= (int)series.size())
		return -1;
	const std::string &nm = series[sel].name;
	const int n = std::min((int)nm.size(), cap - 1);
	std::memcpy(buf, nm.data(), n);
	buf[n] = '\0';
	return n;
}

// Register the File-menu callback (Open / Save / New) for X,Y plot windows. `fn`
// (Julia @cfunction, signature JuliaXYFn) is called fn(plot, action, sel, path):
// action "open" | "save" | "new"; sel = selected series index (Save; -1 = none);
// path = the file chosen in the native dialog. Pass nullptr to detach.
GMTVTK_API void gmtvtk_xyplot_set_callback(JuliaXYFn fn) {
	g_juliaXY = fn;
}

// Register the Analysis-menu callback. `fn` (Julia @cfunction, signature JuliaXYAnaFn) is called
// fn(plot, op, sel): op = the operation tag, sel = the selected series. Pass nullptr to detach.
GMTVTK_API void gmtvtk_xyplot_set_analysis_callback(JuliaXYAnaFn fn) {
	g_juliaXYAna = fn;
}

// A request the X,Y window sent to Julia failed: `msg` is shown in a message box in front of the user
// when the request returns (xyRequest, 65_xyplot.cpp), not only in the Errors tab. No-op on a dead handle.
GMTVTK_API void gmtvtk_xyplot_request_failed(void *handle, const char *msg) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p)) return;
	p->reqErr = QString::fromUtf8(msg && msg[0] ? msg : "The request failed.");
}

// Magnetic modelling (65_xyplot.cpp "Geomagnetic bar code", xymag.jl). The CURRENT page's bar code:
// `n` normal-polarity bricks [a0[i], a1[i]] (Ma, ascending), their anomaly names joined by '\x1f'
// ("a" = unnamed), and the two ages as typed (start > end = the bar runs old -> young).
GMTVTK_API void gmtvtk_xyplot_mag_set_bar(void *handle, const double *a0, const double *a1, int n,
                                          const char *labels, double ageStart, double ageEnd) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || n < 0 || (n > 0 && (!a0 || !a1))) return;
	xyMagSetBar(p, a0, a1, n, labels, ageStart, ageEnd);
}

// The current page's synthetic RTP profile: (x, y) of `n` points, the age under each point, and the
// full spreading rate (cm/yr) it was computed with. Adds the "Synthetic RTP" series or updates it.
GMTVTK_API void gmtvtk_xyplot_mag_set_synth(void *handle, const double *x, const double *y,
                                            const double *ageLine, int n, double speed) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !x || !y || !ageLine || n < 2) return;
	xyMagSetSynth(p, x, y, ageLine, n, speed);
}

// The current page's fitted isochron: the synthetic chunk at its best-correlation place (x, y, `n`
// points, drawn dashed as series `name`) and the x where the chosen age now falls (the dashed line).
GMTVTK_API void gmtvtk_xyplot_mag_set_fit(void *handle, const double *x, const double *y, int n,
                                          double ageX, const char *name) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !x || !y || n < 1) return;
	xyMagSetFit(p, x, y, n, ageX, name);
}

// The age under every point of the current page's synthetic, into `buf` (capacity `cap`). Returns the
// number of ages (call with buf = null for the size), -1 on a dead handle.
GMTVTK_API int gmtvtk_xyplot_mag_ageline(void *handle, double *buf, int cap) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p)) return -1;
	const std::vector<double> &a = xyCur(p).mag.ageLine;
	if (buf) std::copy_n(a.begin(), std::min((int)a.size(), std::max(cap, 0)), buf);
	return (int)a.size();
}

// X,Y session (File > Session, xysession.jl). The whole window's state as a manifest text (no series
// data), into `buf` (capacity `cap`, NUL-terminated when it fits). Returns its length in bytes (call
// with buf = null for the size), -1 on a dead handle.
GMTVTK_API int gmtvtk_xyplot_session_state(void *handle, char *buf, int cap) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p)) return -1;
	const std::string st = xySessionState(p);
	if (buf && cap > 0) {
		const int n = std::min((int)st.size(), cap - 1);
		std::memcpy(buf, st.data(), (size_t)n);
		buf[n] = '\0';
	}
	return (int)st.size();
}

// Put a saved state (gmtvtk_xyplot_session_state's text) back on a window whose pages and series were
// just rebuilt in the same order.
GMTVTK_API void gmtvtk_xyplot_session_apply(void *handle, const char *text) {
	xySessionApply(static_cast<XYPlot*>(handle), text);
}

// Number of pages of an X,Y window (-1 on a dead handle).
GMTVTK_API int gmtvtk_xyplot_page_count(void *handle) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	return xyAlive(p) ? (int)p->pages.size() : -1;
}

// Width and height of the current page's plot area in chart (device) pixels, the units of a series' pen
// width; the device pixel ratio a marker size is multiplied by on its way to VTK; and the render window's
// DPI, a text of size N being drawn N * DPI / 72 pixels tall -- so File > Plot with GMT.jl can give the
// figure the plot's shape and size pens, symbols and text to it as the chart does. Returns 0 when unknown.
GMTVTK_API int gmtvtk_xyplot_plot_width(void *handle, double *w, double *h, double *dpr, double *dpi) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	*w = 0.0; *h = 0.0; *dpr = 1.0; *dpi = 72.0;
	if (xyAlive(p) && p->widget && p->widget->renderWindow() && p->widget->renderWindow()->GetDPI() > 0)
		*dpi = p->widget->renderWindow()->GetDPI();
	if (!xyAlive(p) || p->curPageIdx < 0 || p->curPageIdx >= (int)p->pages.size()) return 0;
	vtkChartXY *c = p->pages[p->curPageIdx].chart;
	if (!c) return 0;
	*w = (double)(c->GetPoint2()[0] - c->GetPoint1()[0]);
	*h = (double)(c->GetPoint2()[1] - c->GetPoint1()[1]);
	*dpr = p->widget ? p->widget->devicePixelRatioF() : 1.0;
	return *w > 0 ? 1 : 0;
}

// The tick positions the current page's axis `which` (0 bottom, 1 left, 2 right) is annotated at, in
// data units, into `buf` (capacity `cap`; null for the count only) -- so File > Plot with GMT.jl can
// annotate where the chart does. Returns the number of ticks, -1 on a dead handle.
GMTVTK_API int gmtvtk_xyplot_axis_ticks(void *handle, int which, double *buf, int cap) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || p->curPageIdx < 0 || p->curPageIdx >= (int)p->pages.size()) return -1;
	vtkChartXY *c = p->pages[p->curPageIdx].chart;
	vtkAxis *ax = c ? c->GetAxis(which == 0 ? vtkAxis::BOTTOM : which == 1 ? vtkAxis::LEFT : vtkAxis::RIGHT) : nullptr;
	vtkDoubleArray *t = ax ? ax->GetTickPositions() : nullptr;
	if (!t) return 0;
	const int n = (int)t->GetNumberOfTuples();
	for (int i = 0; buf && i < n && i < cap; ++i) buf[i] = t->GetValue(i);
	return n;
}

// The current page's legend box as last painted, scene px, its corner relative to the plot area's
// bottom-left: r = {x, y, w, h}. 0 when no legend is on screen. Plot with GMT.jl (xyscript.jl) puts
// GMT's legend there. vtkChartLegend keeps that box in a protected member only (its Hit test reads
// it); a member pointer formed through a derived class reaches it without a cast.
struct XYLegendRectPeek : vtkChartLegend {
	static vtkRectf vtkChartLegend::*rect() { return &XYLegendRectPeek::Rect; }
};
GMTVTK_API int gmtvtk_xyplot_legend_box(void *handle, double *r) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	r[0] = r[1] = r[2] = r[3] = 0.0;
	if (!xyAlive(p) || p->curPageIdx < 0 || p->curPageIdx >= (int)p->pages.size()) return 0;
	vtkChartXY *c = p->pages[p->curPageIdx].chart;
	vtkChartLegend *lg = c ? c->GetLegend() : nullptr;
	if (!lg || !c->GetShowLegend() || !lg->GetVisible()) return 0;
	const vtkRectf &b = lg->*XYLegendRectPeek::rect();
	if (b.GetWidth() <= 0.0f || b.GetHeight() <= 0.0f) return 0;
	r[0] = b.GetX() - c->GetPoint1()[0];  r[1] = b.GetY() - c->GetPoint1()[1];
	r[2] = b.GetWidth();  r[3] = b.GetHeight();
	return 1;
}

// Points of series `sel` on page `page` (any page, not only the current one); -1 on a bad handle/index.
GMTVTK_API int gmtvtk_xyplot_page_series_npoints(void *handle, int page, int sel) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || page < 0 || page >= (int)p->pages.size()) return -1;
	const std::vector<XYSeries> &series = p->pages[page].series;
	if (sel < 0 || sel >= (int)series.size() || !series[sel].table) return -1;
	return (int)series[sel].table->GetNumberOfRows();
}

// The track under series `sel` of the current page (one (x,y) per row; a profile from the 3-D viewer
// carries it): copied into `x`,`y` (capacity `cap`; null for the size only), `*geog` = 1 lon/lat, 0
// cartesian. Returns the number of track points, 0 when the series has none, -1 on a bad handle/index.
GMTVTK_API int gmtvtk_xyplot_series_track(void *handle, int sel, double *x, double *y, int cap, int *geog) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p)) return -1;
	const std::vector<XYSeries> &series = xyCur(p).series;
	if (sel < 0 || sel >= (int)series.size()) return -1;
	const XYSeries &se = series[sel];
	if (geog) *geog = se.trackGeog;
	if (se.trackGeog < 0) return 0;
	const int n = (int)se.trackX.size();
	if (x && y && cap > 0) {
		std::copy_n(se.trackX.begin(), std::min(n, cap), x);
		std::copy_n(se.trackY.begin(), std::min(n, cap), y);
	}
	return n;
}

// Give series `sel` of the current page its track (`n` points, one per row; `geog` 1 = lon/lat). n = 0
// removes it. Returns 1, 0 when n does not match the series' row count, -1 on a bad handle/index.
GMTVTK_API int gmtvtk_xyplot_set_track(void *handle, int sel, const double *x, const double *y, int n, int geog) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p)) return -1;
	std::vector<XYSeries> &series = xyCur(p).series;
	if (sel < 0 || sel >= (int)series.size() || !series[sel].table) return -1;
	XYSeries &se = series[sel];
	if (n <= 0 || !x || !y) { se.trackX.clear(); se.trackY.clear(); se.trackGeog = -1; return 1; }
	if (n != (int)se.table->GetNumberOfRows()) return 0;
	se.trackX.assign(x, x + n);
	se.trackY.assign(y, y + n);
	se.trackGeog = geog ? 1 : 0;
	return 1;
}

// Link series `sel` of the current page (it must carry its track, gmtvtk_xyplot_set_track) to the drawn
// line `actor` of the 3-D window `scene` it was extracted along: the curve's marker then shows on that
// line ("Extract profile…", measure.jl). `sel` < 0 = the page's last series (the one just added).
// Returns 1, 0 when the actor is not a line of that window or the series has no track, -1 on a bad handle.
GMTVTK_API int gmtvtk_xyplot_link_line(void *handle, int sel, void *scene, void *actor) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !sceneAlive(static_cast<Scene*>(scene))) return -1;
	if (sel < 0) sel = (int)xyCur(p).series.size() - 1;
	return xyLinkSeriesToLine(p, sel, static_cast<Scene*>(scene), static_cast<vtkActor*>(actor)) ? 1 : 0;
}

// The Spector-Grant fit's answer (xyanalysis.jl `_xy_sgfit`, GMT trend1d): ln(power) = m*k + b.
GMTVTK_API void gmtvtk_xyplot_sg_set_fit(void *handle, double m, double b) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p)) return;
	p->sgFitM = m; p->sgFitB = b; p->sgFitGot = std::isfinite(m) && std::isfinite(b);
}

// The 3-D viewer this X,Y window belongs to (its spectra came from that viewer's grids), or null.
GMTVTK_API void *gmtvtk_xyplot_owner(void *handle) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	return (xyAlive(p) && p->owner && sceneAlive(p->owner)) ? p->owner : nullptr;
}

// Copy series `sel` of page `page` into `x`,`y` (at least `maxn` each). Returns the count copied.
GMTVTK_API int gmtvtk_xyplot_page_get_series(void *handle, int page, int sel, double *x, double *y, int maxn) {
	XYPlot *p = static_cast<XYPlot*>(handle);
	if (!xyAlive(p) || !x || !y || maxn < 1 || page < 0 || page >= (int)p->pages.size()) return -1;
	const std::vector<XYSeries> &series = p->pages[page].series;
	if (sel < 0 || sel >= (int)series.size() || !series[sel].table) return -1;
	vtkTable *t = series[sel].table;
	const int n = std::min(maxn, (int)t->GetNumberOfRows());
	for (int r = 0; r < n; ++r) {
		x[r] = t->GetValue(r, 0).ToDouble();
		y[r] = t->GetValue(r, 1).ToDouble();
	}
	return n;
}

// ============================================================================
//  gmtedit — the MGD77 track editor (67_gmtedit.cpp). Its opaque handle is a
//  GmtEdit* (NOT a Scene*), like the X,Y tool's. Julia owns the data: it reads
//  the cruise, computes the outlier/nav/despike numbers and writes the netCDF
//  back; this API is only how the window is filled and read back.
// ============================================================================

// Open an editor window (non-blocking; pump gmtvtk_process_events). `widthKm` is
// gmtedit's -L, the width of the displayed distance window. Returns the GmtEdit*.
GMTVTK_API void *gmtvtk_gmtedit_open(const char *title, double widthKm) {
	return buildGmtEdit(title, widthKm);
}

// Is an editor handle still live (its window open)? 1 = yes, 0 = closed/invalid.
GMTVTK_API int gmtvtk_gmtedit_is_alive(void *handle) {
	return geAlive(static_cast<GmtEdit*>(handle)) ? 1 : 0;
}

// Close an editor window programmatically.
GMTVTK_API void gmtvtk_gmtedit_close(void *handle) {
	GmtEdit *s = static_cast<GmtEdit*>(handle);
	if (geAlive(s) && s->win) s->win->close();
}

// Bring an editor window to the front.
GMTVTK_API void gmtvtk_gmtedit_raise(void *handle) {
	GmtEdit *s = static_cast<GmtEdit*>(handle);
	if (geAlive(s) && s->win) { s->win->raise(); s->win->activateWindow(); }
}

// Register the one Julia callback the editor talks back through, fn(edit, action, arg).
// See JuliaGmtEditFn (67_gmtedit.cpp) for the action list. Pass nullptr to detach.
GMTVTK_API void gmtvtk_set_gmtedit_callback(JuliaGmtEditFn fn) {
	g_juliaGmtEdit = fn;
}

// Window title (Julia sets it to "gmtedit <cruise>" after a load).
GMTVTK_API void gmtvtk_gmtedit_set_title(void *handle, const char *title) {
	GmtEdit *s = static_cast<GmtEdit*>(handle);
	if (geAlive(s) && s->win && title) s->win->setWindowTitle(QString::fromUtf8(title));
}

// The file's plottable variable names, comma-separated (the context-menu submenus).
GMTVTK_API void gmtvtk_gmtedit_set_varlist(void *handle, const char *csv) {
	geSetVarList(static_cast<GmtEdit*>(handle), csv);
}

// Attach the 3-D viewer window (a Scene*) this editor was opened from — gmtedit.m's hMirAxes. It
// enables the toolbar's link tool, which sends the clicked record to that window as a marker at
// its own lon/lat. Pass nullptr to detach.
GMTVTK_API void gmtvtk_gmtedit_set_parent(void *handle, void *scene) {
	geSetParent(static_cast<GmtEdit*>(handle), scene);
}

// The shared abscissa: `n` values, `isDist` != 0 when they are km along track (else
// record numbers). Resets the scroll bar range and any detached segment.
GMTVTK_API void gmtvtk_gmtedit_set_x(void *handle, const double *x, int n, int isDist) {
	geSetX(static_cast<GmtEdit*>(handle), x, n, isDist != 0);
}

// Fill one panel (slot 0..2) with a variable's values plus its name and axis title.
GMTVTK_API void gmtvtk_gmtedit_set_channel(void *handle, int slot, const char *var,
                                            const char *label, const double *y, int n) {
	geSetChannel(static_cast<GmtEdit*>(handle), slot, var, label, y, n);
}

// Replace one panel's red flags (the outlier detector / nav filter results).
GMTVTK_API void gmtvtk_gmtedit_set_flags(void *handle, int slot, const int *flags, int n) {
	geSetFlags(static_cast<GmtEdit*>(handle), slot, flags, n);
}

// Read one panel's red flags back (1 = flagged). Returns the count written, 0 if the
// buffer is too small or the handle is dead.
GMTVTK_API int gmtvtk_gmtedit_get_flags(void *handle, int slot, int *out, int n) {
	return geGetFlags(static_cast<GmtEdit*>(handle), slot, out, n);
}

// Read one panel's CURRENT values back (despikes and dragged segments included), in the
// same record order as gmtvtk_gmtedit_get_flags. Returns the count written.
GMTVTK_API int gmtvtk_gmtedit_get_channel(void *handle, int slot, double *out, int n) {
	return geGetChannel(static_cast<GmtEdit*>(handle), slot, out, n);
}

// Records currently loaded (0 when the window is empty).
GMTVTK_API int gmtvtk_gmtedit_npoints(void *handle) {
	GmtEdit *s = static_cast<GmtEdit*>(handle);
	return geAlive(s) ? s->n : 0;
}

// Move one point onto a new value (the despike result).
GMTVTK_API void gmtvtk_gmtedit_set_point(void *handle, int slot, int idx, double y) {
	geSetPoint(static_cast<GmtEdit*>(handle), slot, idx, y);
}

// Overlay an extra curve on one panel (a grid sampled along track, or another variable).
GMTVTK_API void gmtvtk_gmtedit_add_overlay(void *handle, int slot, const double *x, const double *y,
                                            int n, const char *name, double r, double g, double b,
                                            double width) {
	geAddOverlay(static_cast<GmtEdit*>(handle), slot, x, y, n, name, r, g, b, width);
}

// gmtedit's -P: draw a vertical marker at `x` and open the display centred on it.
GMTVTK_API void gmtvtk_gmtedit_set_mark(void *handle, double x) {
	geSetMark(static_cast<GmtEdit*>(handle), x);
}

// Write the smoothing parameter csaps itself would choose into the outlier dialog's
// "Smoothing parameter (p)" box (the dialog asks for it whenever the channel changes).
GMTVTK_API void gmtvtk_gmtedit_set_autop(void *handle, int slot, double p) {
	GmtEdit *s = static_cast<GmtEdit*>(handle);
	(void)slot;
	if (geAlive(s) && s->outlierP)
		s->outlierP->setText(QString::number(p, 'g', 8));
}

// Show the nav filter's hit count in its own title, as gmtedit.m's "(found %d)" does.
GMTVTK_API void gmtvtk_gmtedit_set_navfound(void *handle, int nfound) {
	GmtEdit *s = static_cast<GmtEdit*>(handle);
	if (geAlive(s) && s->navDlg)
		s->navDlg->setWindowTitle(QString("Speed and Slope filter (found %1)").arg(nfound));
}

// Append one line to the editor's collapsible message panel; `isError` pops it open.
GMTVTK_API void gmtvtk_gmtedit_log(void *handle, const char *msg, int isError) {
	geLog(static_cast<GmtEdit*>(handle), QString::fromUtf8(msg ? msg : ""), isError != 0);
}

// Pop a read-only report window (Cruise Info, and the warnings gmtedit.m puts in a warndlg).
GMTVTK_API void gmtvtk_gmtedit_message(void *handle, const char *title, const char *text) {
	geShowMessage(static_cast<GmtEdit*>(handle), title, text);
}

// Register the seed callback used when a C++-spawned X,Y window (Profile -> X,Y tool) hands its
// initial series to Julia so a QtXYPlot mirror is registered. `fn` signature JuliaXYSeedFn; null
// to detach (the window then adds the series C++-side, losing Julia Save/Analysis on it).
GMTVTK_API void gmtvtk_xyplot_set_seed_callback(JuliaXYSeedFn fn) {
	g_juliaXYSeed = fn;
}

// Register the "new blank X,Y window" callback (3-D viewer Tools > X,Y plot) so Julia registers a
// mirror for the empty window. `fn` signature JuliaXYNewFn; null to detach.
GMTVTK_API void gmtvtk_xyplot_set_new_callback(JuliaXYNewFn fn) {
	g_juliaXYNew = fn;
}

// Open a blank X,Y plot window exactly as the 3-D viewer's Tools > X,Y plot menu does (opens it in
// C++ AND registers the Julia mirror via the new-window callback). Returns the XYPlot *handle.
GMTVTK_API void *gmtvtk_open_xyplot_from_host(void) {
	return xyOpenBlankFromHost();
}

