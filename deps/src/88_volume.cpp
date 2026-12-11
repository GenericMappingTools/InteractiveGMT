// 88_volume.cpp — a 3-D VOLUME layer: an Earth model (EarthScope EMC tomography, any lon/lat/depth
// model, src/volume.jl) shown as three slice planes through it, one per axis, moved by a dialog.
//
// The model is a vtkRectilinearGrid over the host's own buffer (pinned, read where it lies: x fastest,
// then y, then z), so its uneven depth layers are taken as they are -- nothing is resampled. The
// layer is an ordinary MESH extra (isMesh): one actor, drawing the slices, with the mesh element's
// Scene Objects row, checkbox, VE, own axes and Remove (SACRED_LAW.md -- one element kind, not a
// second display path). Moving a slice only refills that actor's mapper input; the actor itself, which
// Scene Objects and the stacking pile hold by pointer, is never replaced.
//
// ONE slices dialog per window, like the cube layer slider: every volume keeps its OWN slice positions
// (VolumeSlices::at/on), and the one dialog drives whichever volume is active, re-pointed at it by
// volumeSlicesFollow.

static ExtraObj *volumeExtra(Scene *s, int tag) {
	if (!s || !sceneAlive(s)) return nullptr;
	for (auto &e : s->extras)
		if (e.tag == tag && e.vol) return &e;
	return nullptr;
}

// A SLICE'S RELIEF NORMALS, for the Shading dock. The dock's light is THE grid bake (hillshadeMapper,
// 40_shading.cpp): CPT colour of each node's value, modulated by the node's normal. A grid's normal
// comes from its heights; a slice plane has none, so the plane's normals are taken from its OWN VALUE
// FIELD, read as relief over the plane (grdimage -I on a section): n = (-dv/du, -dv/dw, 1) in the
// plane's own node steps, scaled by the model's value span. The plane is shaded as a map seen face on,
// so the dock's sun, looks and VE act on every slice exactly as on a grid -- through the same bake.
// The geometry filter emits the plane's nodes u fastest, then w (u, w = the two free axes in order).
static void volumeSliceNormals(const VolumeSlices &v, int a, vtkPolyData *sp) {
	vtkDataArray *val = sp ? sp->GetPointData()->GetScalars() : nullptr;
	if (!val) return;
	const int au = (a == 0) ? 1 : 0, aw = (a == 2) ? 1 : 2;
	const int nu = v.n[au], nw = v.n[aw];
	if ((vtkIdType)nu * nw != sp->GetNumberOfPoints() || nu < 2 || nw < 2) return;
	const double span = (v.vmax > v.vmin) ? v.vmax - v.vmin : 1.0;
	const double k = 0.25 * std::max(nu, nw) / span;
	auto V = [&](int iu, int iw) { return val->GetTuple1((vtkIdType)iw * nu + iu); };
	vtkNew<vtkFloatArray> nrm;
	nrm->SetName("Normals");
	nrm->SetNumberOfComponents(3);
	nrm->SetNumberOfTuples((vtkIdType)nu * nw);
	for (int iw = 0; iw < nw; iw++) {
		const int wm = iw > 0 ? iw - 1 : iw, wp = iw < nw - 1 ? iw + 1 : iw;
		for (int iu = 0; iu < nu; iu++) {
			const int um = iu > 0 ? iu - 1 : iu, up = iu < nu - 1 ? iu + 1 : iu;
			const double a1 = V(up, iw), b1 = V(um, iw), a2 = V(iu, wp), b2 = V(iu, wm);
			const double gu = (std::isnan(a1) || std::isnan(b1)) ? 0.0 : (a1 - b1) / (up - um);
			const double gw = (std::isnan(a2) || std::isnan(b2)) ? 0.0 : (a2 - b2) / (wp - wm);
			double n0 = -gu * k, n1 = -gw * k, n2 = 1.0;
			const double len = std::sqrt(n0 * n0 + n1 * n1 + n2 * n2);
			nrm->SetTuple3((vtkIdType)iw * nu + iu, n0 / len, n1 / len, n2 / len);
		}
	}
	sp->GetPointData()->SetNormals(nrm);
}

// The same relief normals for a CUT slice (cut mode: the plane's points are wherever the cut crossed the
// cells, not a lattice). The value field's gradient over the cut polygons (vtkGradientFilter) gives
// dv/du and dv/dw in world units; times the slider's own step along u and w they are the per-step
// differences the lattice version takes between neighbouring nodes, so both modes shade alike.
static void volumeCutNormals(const VolumeSlices &v, int a, vtkPolyData *sp) {
	if (!sp || sp->GetNumberOfPoints() == 0 || !sp->GetPointData()->GetScalars()) return;
	const int au = (a == 0) ? 1 : 0, aw = (a == 2) ? 1 : 2;
	vtkDataArray *cu = (au == 0) ? v.rg->GetXCoordinates() : v.rg->GetYCoordinates();
	vtkDataArray *cw = (aw == 1) ? v.rg->GetYCoordinates() : v.rg->GetZCoordinates();
	const int nu = v.n[au], nw = v.n[aw];
	if (nu < 2 || nw < 2) return;
	const double du = (cu->GetTuple1(nu - 1) - cu->GetTuple1(0)) / (nu - 1);
	const double dw = (cw->GetTuple1(nw - 1) - cw->GetTuple1(0)) / (nw - 1);
	vtkNew<vtkGradientFilter> gr;
	gr->SetInputData(sp);
	gr->SetInputScalars(vtkDataObject::FIELD_ASSOCIATION_POINTS, sp->GetPointData()->GetScalars()->GetName());
	gr->SetResultArrayName("volumeGrad");
	gr->Update();
	vtkDataArray *g = gr->GetOutput() ? gr->GetOutput()->GetPointData()->GetArray("volumeGrad") : nullptr;
	if (!g || g->GetNumberOfTuples() != sp->GetNumberOfPoints()) return;
	const double span = (v.vmax > v.vmin) ? v.vmax - v.vmin : 1.0;
	const double k = 0.25 * std::max(nu, nw) / span;
	vtkNew<vtkFloatArray> nrm;
	nrm->SetName("Normals");
	nrm->SetNumberOfComponents(3);
	nrm->SetNumberOfTuples(sp->GetNumberOfPoints());
	for (vtkIdType i = 0; i < sp->GetNumberOfPoints(); i++) {
		double gu = g->GetComponent(i, au) * du, gw = g->GetComponent(i, aw) * dw;
		if (std::isnan(gu)) gu = 0.0;
		if (std::isnan(gw)) gw = 0.0;
		const double n0 = -gu * k, n1 = -gw * k, n2 = 1.0;
		const double len = std::sqrt(n0 * n0 + n1 * n1 + n2 * n2);
		nrm->SetTuple3(i, n0 / len, n1 / len, n2 / len);
	}
	sp->GetPointData()->SetNormals(nrm);
}

// ON THE GLOBE a plane's z is the radius (the body mapping adds it to the sphere's own): scaled into
// the body's units by v.globeZ, except the HORIZONTAL slice of the plane view, which is the MAP and so
// stands on the surface itself, whatever depth it was cut at. The planes are made in the model's own
// coordinates first (the relief normals and the reflectance read those), and only then moved.
// THE HORIZONTAL LAYER'S RELIEF -- what the gizmo's exaggeration does on every surface: its values stand up.
// The layer's VE is 1 = flat; above 1 each node rises by its value (about the middle of the palette range), at
// a tenth of the depth span per unit of excess VE across the palette range. The depth axis is the cube's own
// (VolumeSlices::hk), not this.
static void volumeRelief(const VolumeSlices &v, vtkPolyData *sp) {
	const double kx = v.rve - 1.0;
	if (kx <= 0.0 || !sp || !sp->GetPoints() || !v.rg || v.n[2] < 2 || !(v.vmax > v.vmin)) return;
	vtkDataArray *val = sp->GetPointData()->GetScalars();
	vtkDataArray *cz = v.rg->GetZCoordinates();
	if (!val || !cz || val->GetNumberOfTuples() != sp->GetNumberOfPoints()) return;
	const double span = std::fabs(cz->GetTuple1(v.n[2] - 1) - cz->GetTuple1(0));
	const double mid = 0.5 * (v.vmin + v.vmax), amp = 0.05 * span * kx / (v.vmax - v.vmin);
	vtkPoints *p = sp->GetPoints();
	for (vtkIdType i = 0; i < p->GetNumberOfPoints(); i++) {
		const double t = val->GetTuple1(i);
		if (std::isnan(t)) continue;
		double q[3];
		p->GetPoint(i, q);
		q[2] += (t - mid) * amp;
		p->SetPoint(i, q);
	}
	p->Modified();
}

static void volumeGlobeZ(const VolumeSlices &v, bool onSurface, vtkPolyData *sp, bool horiz = false) {
	if (!sp || !sp->GetPoints()) return;
	if (!v.onGlobe && v.hk == 1.0) return;
	vtkPoints *p = sp->GetPoints();
	// A model whose nodes are CELL CENTRES (-179..179 in 2 degree steps) covers the whole sphere in its
	// cells, but its node range leaves a 2 degree wedge open at the date line and a cap open at each pole:
	// on a flat map that is just a margin, on a globe it is a visible hole. The slices are stretched so the
	// outermost nodes stand half a cell further out, onto the true edge -- only when that edge IS the
	// meridian seam / the pole (never for a regional model, which stays exactly where it is).
	double xa = 0.0, xs = 1.0, xo = 0.0, ya = 0.0, ys = 1.0, yo = 0.0;      // q' = o + (q - a) * s
	if (v.onGlobe && v.rg && v.n[0] > 1 && v.n[1] > 1) {
		vtkDataArray *cx = v.rg->GetXCoordinates(), *cy = v.rg->GetYCoordinates();
		const double x0 = cx->GetTuple1(0), x1 = cx->GetTuple1(v.n[0] - 1);
		const double y0 = cy->GetTuple1(0), y1 = cy->GetTuple1(v.n[1] - 1);
		const double dx = (x1 - x0) / (v.n[0] - 1), dy = (y1 - y0) / (v.n[1] - 1);
		if (x1 > x0 && std::fabs((x1 - x0) + dx - 360.0) < 1.0e-3 * dx) {         // a full circle of cells
			xa = x0;  xo = x0 - 0.5 * dx;  xs = ((x1 - x0) + dx) / (x1 - x0);
		}
		if (y1 > y0) {
			const bool lo = std::fabs((y0 - 0.5 * dy) + 90.0) < 1.0e-3 * dy;
			const bool hi = std::fabs((y1 + 0.5 * dy) - 90.0) < 1.0e-3 * dy;
			if (lo || hi) {
				const double ylo = lo ? -90.0 : y0, yhi = hi ? 90.0 : y1;
				ya = y0;  yo = ylo;  ys = (yhi - ylo) / (y1 - y0);
			}
		}
	}
	for (vtkIdType i = 0; i < p->GetNumberOfPoints(); i++) {
		double q[3];
		p->GetPoint(i, q);
		if (xs != 1.0) q[0] = xo + (q[0] - xa) * xs;
		if (ys != 1.0) q[1] = yo + (q[1] - ya) * ys;
		if (!horiz) q[2] *= v.hk;                          // the cube's height, never the horizontal slice's
		if (v.onGlobe) q[2] = onSurface ? 0.0 : q[2] * v.globeZ;
		p->SetPoint(i, q);
	}
	p->Modified();
	sp->Modified();
}

// The reflectance (GMT's, pushed by gmtvtk_volume_shade_h) of the nodes a plane polydata stands on, as a
// per-point "illum" array for the bake to take. `b` = the plane's fixed axis, `ext` = its node extent (the
// geometry filter emits its points x fastest, then y, then z). No reflectance loaded for that axis: no array.
static void volumeAttachShade(const VolumeSlices &v, int b, const int ext[6], vtkPolyData *sp) {
	const ExternShade &E = v.shade[b];
	if (!sp || E.inten.empty() || (size_t)E.inten.size() != (size_t)v.n[0] * v.n[1] * v.n[2]) return;
	if ((vtkIdType)(ext[1] - ext[0] + 1) * (ext[3] - ext[2] + 1) * (ext[5] - ext[4] + 1) != sp->GetNumberOfPoints()) return;
	vtkNew<vtkFloatArray> ill;
	ill->SetName("illum");
	ill->SetNumberOfTuples(sp->GetNumberOfPoints());
	vtkIdType p = 0;
	for (int k = ext[4]; k <= ext[5]; k++)
		for (int j = ext[2]; j <= ext[3]; j++)
			for (int i = ext[0]; i <= ext[1]; i++) {
				const int8_t q = E.inten[((size_t)k * v.n[1] + j) * v.n[0] + i];
				ill->SetValue(p++, q == -128 ? std::numeric_limits<float>::quiet_NaN() : E.iscale * q);
			}
	sp->GetPointData()->AddArray(ill);
}

// CUBE MODE: the part of the volume from the active axis' begin up to its slider (or from the slider to
// its end) as a SOLID block -- every one of its six faces drawn, filled with the model's values (the
// actor's LUT colours them, like a slice). LATTICE mode: each face is the grid's own node plane
// (rectilinear geometry filter on the sub-extent), so the values are exact. CUT mode: the dataset is
// clipped by the plane at the slider and its outer surface taken, the cut face included.
static vtkSmartPointer<vtkPolyData> volumeCubePD(const VolumeSlices &v) {
	const int a = std::clamp(v.cubeAxis, 0, 2);
	const int k = std::clamp(v.at[a], 0, v.n[a] - 1);
	auto pd = vtkSmartPointer<vtkPolyData>::New();
	if (v.ds) {
		vtkDataArray *c = (a == 0) ? v.rg->GetXCoordinates() : (a == 1) ? v.rg->GetYCoordinates() : v.rg->GetZCoordinates();
		const bool ascending = c->GetTuple1(0) <= c->GetTuple1(v.n[a] - 1);
		double org[3] = { 0.0, 0.0, 0.0 }, nrm[3] = { 0.0, 0.0, 0.0 };
		org[a] = c->GetTuple1(k);
		nrm[a] = 1.0;
		vtkNew<vtkPlane> pl;
		pl->SetOrigin(org);
		pl->SetNormal(nrm);
		vtkNew<vtkClipDataSet> clip;
		clip->SetInputData(v.ds);
		clip->SetClipFunction(pl);
		clip->SetValue(0.0);
		clip->SetInsideOut(v.cubeEnd[a] == ascending ? 0 : 1);   // default keeps the larger-coordinate side
		clip->Update();
		vtkNew<vtkDataSetSurfaceFilter> surf;
		surf->SetInputData(clip->GetOutput());
		surf->Update();
		pd->DeepCopy(surf->GetOutput());
		volumeGlobeZ(v, false, pd);
		return pd;
	}
	int lo[3] = { 0, 0, 0 }, hi[3] = { v.n[0] - 1, v.n[1] - 1, v.n[2] - 1 };
	if (v.cubeEnd[a]) lo[a] = k; else hi[a] = k;
	vtkNew<vtkAppendPolyData> app;
	int added = 0;
	for (int b = 0; b < 3; b++) {
		for (int side = 0; side < 2; side++) {
			if (side == 1 && hi[b] == lo[b]) continue;            // a one-node-thick block has one face there
			int ext[6] = { lo[0], hi[0], lo[1], hi[1], lo[2], hi[2] };
			ext[2 * b] = ext[2 * b + 1] = side ? hi[b] : lo[b];
			vtkNew<vtkRectilinearGridGeometryFilter> gf;
			gf->SetInputData(v.rg);
			gf->SetExtent(ext);
			gf->Update();
			vtkPolyData *sp = gf->GetOutput();
			if (!sp || sp->GetNumberOfPolys() == 0) continue;     // a face with a collapsed side is a line
			volumeCutNormals(v, b, sp);                           // the faces are shaded by the same relief as a slice
			volumeAttachShade(v, b, ext, sp);
			volumeGlobeZ(v, false, sp);                           // a block has real depth on the globe
			app->AddInputData(sp);
			added++;
		}
	}
	if (added) {
		app->Update();
		pd->DeepCopy(app->GetOutput());
	}
	return pd;
}

// THE MODE THE DIALOG IS IN, as one number: 0 = the planes, 1 = the cube block, 2 = the cut-away. ONE setter,
// so the planes' own switches are saved when a mode is entered and put back when it is left, whichever mode
// the user goes to next.
static void volumeSetMode(VolumeSlices &v, int mode) {
	const int cur = v.cube ? 1 : v.cut ? 2 : 0;
	if (cur == mode) return;
	if (cur == 0) for (int a = 0; a < 3; a++) v.onSaved[a] = v.on[a];
	if (mode == 0) for (int a = 0; a < 3; a++) v.on[a] = v.onSaved[a];
	else if (mode == 1) { v.cubeAxis = 2;  for (int a = 0; a < 3; a++) v.on[a] = (a == v.cubeAxis); }   // the vertical axis first
	else for (int a = 0; a < 3; a++) v.on[a] = true;
	v.cube = (mode == 1);
	v.cut  = (mode == 2);
}

// CUT-AWAY: a box taken out of the volume and what that exposes, the figure of a globe with a wedge removed.
// On each axis the removed range runs from the slider to the end (cutEnd) or from the start to the slider. Drawn:
//  * the three faces of the hole that stand INSIDE the volume (each spans the other two axes' removed ranges),
//    so a Longitude wall, a Latitude wall and a floor at the depth slider, filled with the model's values;
//  * the top map (the shallowest layer) everywhere EXCEPT over the hole, as the rectangles around its footprint.
// Lattice mode only (a cut dataset has no node planes): the planes are drawn instead.
static vtkSmartPointer<vtkPolyData> volumeCutawayPD(const VolumeSlices &v) {
	int lo[3], hi[3];                                   // the removed box, in node indices
	for (int a = 0; a < 3; a++) {
		const int k = std::clamp(v.at[a], 0, v.n[a] - 1);
		if (v.cutEnd[a]) { lo[a] = k; hi[a] = v.n[a] - 1; }
		else             { lo[a] = 0; hi[a] = k; }
	}
	vtkNew<vtkAppendPolyData> app;
	int added = 0;
	auto drawPlane = [&](int axis, const int e[6]) {         // one node plane (axis = its fixed axis), as a slice is
		vtkNew<vtkRectilinearGridGeometryFilter> gf;
		gf->SetInputData(v.rg);
		gf->SetExtent(const_cast<int *>(e));
		gf->Update();
		vtkPolyData *sp = gf->GetOutput();
		if (!sp || sp->GetNumberOfPolys() == 0) return;
		volumeCutNormals(v, axis, sp);
		volumeAttachShade(v, axis, e, sp);
		volumeGlobeZ(v, false, sp);                     // real depth, like a block
		app->AddInputData(sp);
		added++;
	};
	// the faces of the hole: the plane stands at the slider; it spans the other axes' removed ranges
	for (int a = 0; a < 3; a++) {
		const int f = v.cutEnd[a] ? lo[a] : hi[a];
		int e[6] = { lo[0], hi[0], lo[1], hi[1], lo[2], hi[2] };
		e[2 * a] = e[2 * a + 1] = f;
		drawPlane(a, e);
	}
	// the top map around the hole's footprint (only when the hole reaches the top)
	const int top = v.n[2] - 1;
	if (hi[2] >= top) {
		const int x0 = lo[0], x1 = hi[0], y0 = lo[1], y1 = hi[1], nx = v.n[0], ny = v.n[1];
		const int rects[4][4] = { { 0, x0, 0, ny - 1 },             // west of the hole, all latitudes
		                          { x1, nx - 1, 0, ny - 1 },        // east of it
		                          { x0, x1, 0, y0 },                // south of it, between
		                          { x0, x1, y1, ny - 1 } };         // north of it, between
		for (auto &r : rects) {
			if (r[1] <= r[0] || r[3] <= r[2]) continue;           // nothing to draw there
			const int e[6] = { r[0], r[1], r[2], r[3], top, top };
			drawPlane(2, e);
		}
	}
	else {                                                          // the hole stays below the surface: the map is whole
		const int e[6] = { 0, v.n[0] - 1, 0, v.n[1] - 1, top, top };
		drawPlane(2, e);
	}
	auto pd = vtkSmartPointer<vtkPolyData>::New();
	if (added) {
		app->Update();
		pd->DeepCopy(app->GetOutput());
	}
	return pd;
}

// The slices that are switched on, as ONE polydata carrying the model's values (the actor's LUT colours
// them). LATTICE mode: each slice is the rectilinear grid's own node plane at that index -- exact
// values, no cut. CUT mode (`v.ds`): an axis-aligned plane at the slider's position cuts the dataset,
// and the values on the cut are interpolated inside the cells it crosses -- the data is never resampled.
static vtkSmartPointer<vtkPolyData> volumeSlicesPD(const VolumeSlices &v) {
	if (v.cube) return volumeCubePD(v);
	if (v.cut && !v.ds) return volumeCutawayPD(v);
	vtkNew<vtkAppendPolyData> app;
	int added = 0;
	for (int a = 0; a < 3; a++) {
		if (!v.on[a]) continue;
		if (v.ds) {
			vtkDataArray *c = (a == 0) ? v.rg->GetXCoordinates() : (a == 1) ? v.rg->GetYCoordinates() : v.rg->GetZCoordinates();
			double org[3] = { 0.0, 0.0, 0.0 }, nrm[3] = { 0.0, 0.0, 0.0 };
			org[a] = c->GetTuple1(std::clamp(v.at[a], 0, v.n[a] - 1));
			nrm[a] = 1.0;
			vtkNew<vtkPlane> pl;
			pl->SetOrigin(org);
			pl->SetNormal(nrm);
			vtkNew<vtkCutter> cut;
			cut->SetInputData(v.ds);
			cut->SetCutFunction(pl);
			cut->GenerateTrianglesOn();
			cut->Update();
			vtkPolyData *sp = cut->GetOutput();
			if (!sp || sp->GetNumberOfPoints() == 0) continue;
			volumeCutNormals(v, a, sp);
			volumeGlobeZ(v, false, sp);                     // real depth: the Depth slider moves the layer radially
			app->AddInputData(sp);
			added++;
			continue;
		}
		int ext[6] = { 0, v.n[0] - 1, 0, v.n[1] - 1, 0, v.n[2] - 1 };
		ext[2 * a] = ext[2 * a + 1] = std::clamp(v.at[a], 0, v.n[a] - 1);
		vtkNew<vtkRectilinearGridGeometryFilter> gf;
		gf->SetInputData(v.rg);
		gf->SetExtent(ext);
		gf->Update();
		vtkPolyData *sp = gf->GetOutput();
		volumeSliceNormals(v, a, sp);
		volumeAttachShade(v, a, ext, sp);
		if (a == 2 && !v.cube) volumeRelief(v, sp);
		volumeGlobeZ(v, false, sp, a == 2 && !v.cube);   // real depth: the Depth slider moves the layer radially
		app->AddInputData(sp);
		added++;
	}
	auto pd = vtkSmartPointer<vtkPolyData>::New();
	if (added) {
		app->Update();
		pd->DeepCopy(app->GetOutput());
	}
	return pd;
}

// Refill the layer's actor with its current slices.
static void volumeRefresh(Scene *s, ExtraObj &ex) {
	if (!ex.actor || !ex.vol) return;
	auto *map = vtkPolyDataMapper::SafeDownCast(ex.actor->GetMapper());
	if (!map) return;
	ex.vol->rve = ex.ve;                       // the gizmo's VE as drawn now (applyVE compares against it)
	// ON THE GLOBE the mapper is fed through the body's filter, which holds a COPY of the old planes. Refilling
	// the mapper under it leaves that copy standing as "the source" the bake reads and writes, so the baked
	// colours go into polydata nobody draws and the mapper asks for a colour array that is not there: slices
	// that show no data, or white. So the filter is taken off first, the planes are baked as they are, and the
	// filter goes back on carrying the finished colours (globeAttachActor copies the point data along).
	const bool onBody = s->globe && s->globeHooks.count(ex.actor.Get()) > 0;
	if (onBody) globeAttachActor(s, ex.actor.Get(), false);
	map->SetInputData(volumeSlicesPD(*ex.vol));
	applySurfStyle(s, ex.actor.Get());   // the new planes go through the layer's own light (THE bake)
	if (onBody) globeAttachActor(s, ex.actor.Get(), true);
	// Lines clamped to the ground stand on THIS model's depth slice (groundZAt, 55_lineprops.cpp): it
	// may just have moved, so every clamped line is laid again through the one drape.
	for (auto &o : s->overlays)
		if (o.clamped) o.drapeSrcMTime = 0;
	for (auto &pg : s->polys)
		pg.drapeSig = (size_t)-1;
	sceneRedrapeClamped(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// THE EARTH'S SURFACE, as a very faint translucent shell at the globe's own radius, so the slices standing in
// and under the planet have something to be read against. One shell per window, drawn only while the globe is up
// and a volume is showing; its transparency is the user's (Scene::earthOpacity, the Volume slices dialog's
// sphere button and slider). It is a plain sphere in world coordinates (the globe's own units, globeR = one Earth
// radius), so it does NOT go through the body transform, and nothing can pick it. Later a topo/bathy image can
// take its place as the surface.
static void earthShellSync(Scene *s) {
	if (!s || !s->ren) return;
	bool anyVolume = false;
	for (auto &ex : s->extras)
		if (ex.vol && ex.actor && ex.actor->GetVisibility()) { anyVolume = true; break; }
	const bool want = s->globe && s->earthOn && anyVolume;
	if (!want) {
		if (s->earthShell && s->earthShell->GetVisibility()) s->earthShell->SetVisibility(0);
		return;
	}
	if (!s->earthShell) {
		vtkNew<vtkSphereSource> sph;
		sph->SetRadius(1.0);
		sph->SetThetaResolution(120);
		sph->SetPhiResolution(60);
		vtkNew<vtkPolyDataMapper> map;
		map->SetInputConnection(sph->GetOutputPort());
		s->earthShell = vtkSmartPointer<vtkActor>::New();
		s->earthShell->SetMapper(map);
		s->earthShell->GetProperty()->SetLighting(false);              // a tint, not a lit surface
		s->earthShell->GetProperty()->SetColor(0.62, 0.74, 0.95);
		s->earthShell->PickableOff();
		s->ren->AddActor(s->earthShell);
	}
	const double r = s->globeR * 0.999;                                 // just under the surface map: it never hides it
	s->earthShell->SetScale(r, r, r);
	s->earthShell->GetProperty()->SetOpacity(std::clamp(s->earthOpacity, 0.0, 1.0));
	if (!s->earthShell->GetVisibility()) s->earthShell->SetVisibility(1);
}

// THE VOLUME ON THE GLOBE. The body mapping lifts a point by (z * the base relief's scale) above the
// sphere, but a volume's z is its own quantity: a DEPTH in km (an Earth model), metres, or a cube's
// time/level. So the planes are handed to the mapping with their z already in the body's units:
// physical depth at the Earth's scale (globeR is one Earth radius), times the layer's own VE -- the same
// number the VE handle edits -- divided by the scale the mapping applies. A z that is not a length (a
// cube's time or level) has no physical radius: its range is drawn 5 % of the planet's radius deep.
// The horizontal slice stands on the surface (volumeGlobeZ), so with the globe up the window shows the
// MAP of the active level, and the Longitude / Latitude slices are the sections beneath it.
// Called every frame the globe is up and once on leaving it (sceneGlobeSync): refills the planes only
// when the mode or the scale has really changed.
static void volumeSyncGlobe(Scene *s, ExtraObj &ex, bool on) {
	if (!ex.vol) return;
	VolumeSlices &v = *ex.vol;
	double gz = 0.0;
	if (on) {
		const double k = sceneZScale(s);
		const double kmPer = (v.zunit == "m") ? 1.0e-3 : (v.zunit == "km" || v.zunit.empty()) ? 1.0 : 0.0;
		if (kmPer > 0.0) {
			// ...but never so exaggerated that the deepest layer passes the planet's centre: past it the radius
			// turns negative and every section folds over to the far side of the globe (a 2800 km model at the
			// volume's default VE of 4 does exactly that). The deepest point stays 10 % of the radius out.
			double deepest = 0.0;
			if (v.rg) if (vtkDataArray *c = v.rg->GetZCoordinates())
				deepest = std::max(std::fabs(c->GetTuple1(0)), std::fabs(c->GetTuple1(v.n[2] - 1))) * kmPer;
			const double veMax = (deepest > 0.0) ? 0.9 * 6371.0 / deepest : v.hk;
			gz = (s->globeR / 6371.0) * kmPer * std::min(1.0, veMax / v.hk);   // hk itself is applied in the geometry
		}
		else if (v.rg) {
			vtkDataArray *c = v.rg->GetZCoordinates();
			const double span = c ? std::fabs(c->GetTuple1(v.n[2] - 1) - c->GetTuple1(0)) : 0.0;
			if (span > 0.0) gz = 0.05 * s->globeR / span;
		}
		gz = (k > 0.0) ? gz / k : 0.0;
	}
	if (v.onGlobe == on && std::fabs(v.globeZ - gz) <= 1e-9 * std::fabs(gz)) return;
	v.onGlobe = on;
	v.globeZ = gz;
	volumeRefresh(s, ex);
}

// THE VOLUME UNDER THE CURSOR, for the status-bar readout: the visible volume standing highest in the pile.
static ExtraObj *volumeUnderCursor(Scene *s) {
	ExtraObj *best = nullptr;
	for (auto &ex : s->extras)
		if (ex.vol && ex.actor && ex.actor->GetVisibility() && (!best || ex.gstack >= best->gstack)) best = &ex;
	return best;
}

// The point of a volume's slices under screen position (mx, my), in world XYZ -- on the globe the sphere's own
// coordinates, since the picker reads what is drawn. Anything else the window shows over it is not asked here.
static bool volumePickAt(Scene *s, double mx, double my, double w[3]) {
	ExtraObj *ex = volumeUnderCursor(s);
	if (!ex || !ex->actor || !s->ren) return false;
	vtkNew<vtkCellPicker> cp;
	cp->SetTolerance(0.0005);
	cp->PickFromListOn();
	cp->AddPickList(ex->actor);
	if (!cp->Pick(mx, my, 0.0, s->ren) || cp->GetCellId() < 0) return false;
	cp->GetPickPosition(w);
	return true;
}

// WHAT THE CURSOR IS ON, said in the model's own terms: its geographic coordinates, its depth (or the vertical
// axis' own name and unit) and THE MODEL'S VALUE there -- never the colour the pixel happens to wear. `lon`, `lat`
// and `zBody` come from sceneWorldToGeo (on the globe `zBody` is the radial lift the planes were given, which
// undoes through globeZ); `wz` is the world z of the hit, undone through the actor's own scale in the flat views.
// A horizontal slice standing on the globe's surface carries no depth of its own: it is the slider's.
// False when the volume cannot answer (a cut dataset has no node lattice), and the caller prints what it did.
static bool volumeReadout(Scene *s, ExtraObj &ex, double lon, double lat, double zBody, double wz, QString &txt) {
	const VolumeSlices &v = *ex.vol;
	if (v.ds || !v.rg) return false;
	vtkDataArray *vals = v.rg->GetPointData() ? v.rg->GetPointData()->GetScalars() : nullptr;
	if (!vals || vals->GetNumberOfTuples() != (vtkIdType)v.n[0] * v.n[1] * v.n[2]) return false;
	vtkDataArray *zc = v.rg->GetZCoordinates();
	double z;
	if (v.onGlobe && v.globeZ != 0.0) {
		// the horizontal slice is drawn ON the surface: a hit within 1 % of the model's depth span of it is that slice
		const double span = std::fabs(zc->GetTuple1(v.n[2] - 1) - zc->GetTuple1(0));
		const bool surfaceMap = false;                                       // the layer carries its real depth now
		z = surfaceMap ? zc->GetTuple1(std::clamp(v.at[2], 0, v.n[2] - 1)) : zBody / v.globeZ;
	}
	else {
		const double sc = ex.actor->GetScale()[2];
		z = (sc != 0.0) ? wz / sc : zc->GetTuple1(std::clamp(v.at[2], 0, v.n[2] - 1));
	}
	// The vertical planes were drawn at the cube's height factor (hk); the horizontal slice was not. A hit that is
	// the horizontal slice (its own depth) is read as it is, every other hit is divided by hk.
	if (v.hk != 1.0 && v.hk > 0.0) {
		const double zslice = zc->GetTuple1(std::clamp(v.at[2], 0, v.n[2] - 1));
		const double span = std::fabs(zc->GetTuple1(v.n[2] - 1) - zc->GetTuple1(0));
		const bool horizHit = v.on[2] && !v.cube && std::fabs(z - zslice) <= 0.01 * span;
		if (!horizHit) z /= v.hk;
	}
	auto nearest = [](vtkDataArray *c, int n, double x) {              // the node nearest x, on an increasing or decreasing axis
		int best = 0;
		double bd = 1e300;
		for (int i = 0; i < n; i++) { const double d = std::fabs(c->GetTuple1(i) - x); if (d < bd) { bd = d; best = i; } }
		return best;
	};
	const int ix = nearest(v.rg->GetXCoordinates(), v.n[0], lon);
	const int iy = nearest(v.rg->GetYCoordinates(), v.n[1], lat);
	const int iz = nearest(zc, v.n[2], z);
	const double val = vals->GetTuple1(((vtkIdType)iz * v.n[1] + iy) * v.n[0] + ix);
	const QString num = std::isnan(val) ? QStringLiteral("NaN") : QString::number(val, 'g', 6);
	const double zs = v.zdown ? -z : z;
	txt = QString("x = %1    y = %2    %3 = %4%5    %6 = %7")
	          .arg(lon, 0, 'f', 3).arg(lat, 0, 'f', 3)
	          .arg(QString::fromStdString(v.zname.empty() ? "z" : v.zname))
	          .arg(zs, 0, 'g', 6).arg(v.zunit.empty() ? QString() : " " + QString::fromStdString(v.zunit))
	          .arg(QString::fromStdString(v.label.empty() ? "value" : v.label)).arg(num);
	return true;
}

// The coordinate a slice stands at, as the dialog shows it: lon/lat in degrees, z as the volume's own
// vertical axis says (an Earth model's: a DEPTH, km down; a cube's time or level, a VTK model's z).
static QString volumeSliceText(const VolumeSlices &v, int a, bool geog) {
	vtkDataArray *c = (a == 0) ? v.rg->GetXCoordinates() : (a == 1) ? v.rg->GetYCoordinates() : v.rg->GetZCoordinates();
	const double val = c->GetTuple1(std::clamp(v.at[a], 0, v.n[a] - 1));
	if (a == 2) {
		const QString num = QString::number(v.zdown ? -val : val, 'g', 6);
		return v.zunit.empty() ? num : num + " " + QString::fromStdString(v.zunit);
	}
	return geog ? QString::fromUtf8("%1°").arg(val, 0, 'f', 3) : QString::number(val, 'g', 6);
}

// THE SLICES DIALOG: one row per axis -- a checkbox (draw this slice), a slider (move it node by node)
// and the coordinate it stands at. It PARKS on close, Esc and minimise, like every tool dialog
// (parkTool / parkOnMinimise, 50_scene.cpp); the handle brings it back. `tag` is the volume it drives
// NOW; retarget() points it at another one.
class VolumeSlicesDlg : public QDialog {
public:
	Scene *s;
	int tag = -1;
	QLabel *head = nullptr;
	QCheckBox *chk[3] = {};
	QSlider *sl[3] = {};
	QLabel *val[3] = {};
	QCheckBox *beg[3] = {}, *fin[3] = {};   // cube mode: "begin" / "end", mutually exclusive per row
	QToolButton *cubeBtn = nullptr;         // upper-right corner: cube mode on/off
	QToolButton *cutBtn = nullptr;          // ...and its neighbour: the cut-away on/off
	QToolButton *earthBtn = nullptr;        // ...and the Earth-surface sphere
	QSlider *earthSl = nullptr;             // ...with its opacity
	QDoubleSpinBox *depthSp = nullptr;      // the CUBE's own vertical size (the gizmo scales the map layers, not this)
	static constexpr int kW = 430, kM = 8, kPitch = 28, kSlX = 98, kValX = 334, kHeadW = 0, kDepthW = 156;   // tight: no empty margins or columns
	VolumeSlicesDlg(Scene *scene, QWidget *parent) : QDialog(parent), s(scene) {}
	void park() {
		hide();
		ExtraObj *ex = volumeExtra(s, tag);
		const QString nm = ex ? QString::fromStdString(ex->name) : QString("volume");
		parkTool(s, this, "Volume slices", IC_Rect,
		         QString("Parked volume slices (%1). Double-click to bring them back.").arg(nm),
		         [this]() {
			         unparkTool(s, this);
			         setWindowState(windowState() & ~Qt::WindowMinimized);
			         showNormal();  raise();  activateWindow();
		         },
		         nullptr);
	}
	// The widgets as the volume's mode wants them. Planes: three checkboxes, three sliders. Cube: ONE axis
	// is live (the checkboxes then behave as radio buttons), the other sliders are dead, and every row
	// carries its begin / end pair.
	void applyMode(const VolumeSlices &v) {
		{ QSignalBlocker be(earthBtn), bs(earthSl);                 // the Earth shell is the WINDOW's, not the volume's
		  earthBtn->setChecked(s->earthOn);
		  earthSl->setValue((int)std::lround(s->earthOpacity * 100.0));
		  earthSl->setEnabled(s->earthOn); }
		{ QSignalBlocker bc(cubeBtn), bd(cutBtn); cubeBtn->setChecked(v.cube); cutBtn->setChecked(v.cut); }
		const bool sided = v.cube || v.cut;                 // begin / end rows: both modes take a side per axis
		for (int a = 0; a < 3; a++) {
			const bool act = !v.cube || a == v.cubeAxis;      // the cut-away uses all three axes
			const bool endSide = v.cut ? v.cutEnd[a] : v.cubeEnd[a];
			QSignalBlocker b1(chk[a]), b2(beg[a]), b3(fin[a]);
			chk[a]->setChecked(v.cube ? a == v.cubeAxis : v.cut ? true : v.on[a]);
			chk[a]->setEnabled(!v.cut);                        // nothing to switch off: all three walls are the hole
			sl[a]->setEnabled(act);
			sl[a]->setGeometry(kSlX, kM + kPitch * (a + 1), sided ? 122 : 232, 26);
			beg[a]->setVisible(sided);  fin[a]->setVisible(sided);
			beg[a]->setEnabled(act);    fin[a]->setEnabled(act);
			beg[a]->setChecked(!endSide);
			fin[a]->setChecked(endSide);
		}
	}
	// Show the volume `ex`'s OWN slice state, without firing anything: that state is already on screen.
	void retarget(ExtraObj &ex) {
		tag = ex.tag;
		const VolumeSlices &v = *ex.vol;
		const bool geog = ex.geog != 0;
		setWindowTitle(QString("Volume slices — %1").arg(QString::fromStdString(ex.name)));
		head->setText(QString::fromStdString(v.label));
		head->setToolTip(QString::fromStdString(v.label));
		{ QSignalBlocker bd(depthSp);  depthSp->setValue(v.hk); }
		const QString names[3] = { geog ? "Longitude" : "X", geog ? "Latitude" : "Y", QString::fromStdString(v.zname) };
		for (int a = 0; a < 3; a++) {
			QSignalBlocker b1(chk[a]), b2(sl[a]);
			chk[a]->setText(names[a]);
			chk[a]->setChecked(v.on[a]);
			sl[a]->setRange(0, v.n[a] - 1);
			sl[a]->setValue(v.at[a]);
			val[a]->setText(volumeSliceText(v, a, geog));
		}
		applyMode(v);
	}
protected:
	void reject() override { park(); }
	void closeEvent(QCloseEvent *e) override {
		if (e->spontaneous()) { e->ignore(); park(); return; }
		QDialog::closeEvent(e);
	}
};

// The window's one slices dialog (null while none was opened, or after it was closed for good).
static QHash<Scene *, QPointer<VolumeSlicesDlg>> &volumeDlgs() {
	static QHash<Scene *, QPointer<VolumeSlicesDlg>> reg;
	return reg;
}

// RE-POINT THE ONE DIALOG at THE ACTIVE LAYER -- asked of resolveActiveGrid, THE resolver the colour
// bar, the Z axis, the VE handle and the readout already answer from (SACRED_LAW.md: one question,
// one answer). A rule of its own ("the volume just turned on") sent the sliders to NA07 while the bar,
// the axes and the VE still described PNW10 -- the sliders drove one model and the window showed
// another. When the active layer is not a volume (a grid on top, nothing on screen) the dialog keeps
// the volume it drives. `wantTag` (a volume just opened, already adopted as active) wins outright.
// With no volume left in the window the dialog goes.
static void volumeSlicesFollow(Scene *s, int wantTag) {
	if (!sceneAlive(s)) return;
	QPointer<VolumeSlicesDlg> dlg = volumeDlgs().value(s);
	if (!dlg) return;
	ExtraObj *t = volumeExtra(s, wantTag);
	if (!t) {
		const ActiveGrid ag = resolveActiveGrid(s);
		if (ag.valid && ag.tag >= 0) t = volumeExtra(s, ag.tag);
	}
	if (!t) {
		if (volumeExtra(s, dlg->tag)) return;                                    // still there: keep it
		for (auto &e : s->extras) if (e.vol) { dlg->retarget(e); return; }       // it was removed
		volumeDlgs().remove(s); dlg->deleteLater();                              // no volume left
		return;
	}
	if (t->tag != dlg->tag) dlg->retarget(*t);
}

// The volume the dialog's widgets act on RIGHT NOW. A volume removed under the dialog sends it to the
// next one (or closes it) instead of acting on nothing.
static ExtraObj *volumeDlgTarget(VolumeSlicesDlg *dlg) {
	ExtraObj *e = volumeExtra(dlg->s, dlg->tag);
	if (!e) volumeSlicesFollow(dlg->s);
	return e;
}

static void volumeSlicesOpen(Scene *s, ExtraObj &ex) {
	if (!s || !ex.vol || !s->win) return;
	if (QPointer<VolumeSlicesDlg> d = volumeDlgs().value(s)) {   // the window's dialog: aim it, show it
		d->retarget(ex);
		unparkTool(s, d);
		d->showNormal();  d->raise();  d->activateWindow();
		return;
	}
	auto *dlg = new VolumeSlicesDlg(s, s->win);
	dlg->setObjectName("volumeSlicesDlg");
	dlg->setWindowFlags(Qt::Window | Qt::WindowCloseButtonHint | Qt::WindowMinimizeButtonHint);
	dlg->setWindowModality(Qt::NonModal);
	// Absolute geometry, no layouts: 11 px margins, 26 px rows on a 32 px pitch.
	const int W = VolumeSlicesDlg::kW, rowH = 26, pitch = VolumeSlicesDlg::kPitch, m = VolumeSlicesDlg::kM;
	dlg->head = new QLabel(dlg);
	dlg->head->setGeometry(m, m, VolumeSlicesDlg::kHeadW, rowH);
	// CUBE MODE switch, upper-right corner: a small checkable button with a cube on it.
	dlg->cubeBtn = new QToolButton(dlg);
	dlg->cubeBtn->setObjectName("volumeCubeMode");
	dlg->cubeBtn->setCheckable(true);
	dlg->cubeBtn->setAutoRaise(false);
	dlg->cubeBtn->setGeometry(VolumeSlicesDlg::kValX, m, 26, 26);   // right above the coordinates
	{
		QPixmap pm(40, 40);
		pm.fill(Qt::transparent);
		QPainter p(&pm);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setPen(QPen(QColor(40, 40, 40), 2.0));
		p.setBrush(QColor(120, 170, 230));
		p.drawRect(QRectF(6, 14, 20, 20));                                   // front face
		p.setBrush(QColor(170, 205, 245));
		p.drawPolygon(QPolygonF({ QPointF(6, 14), QPointF(14, 6), QPointF(34, 6), QPointF(26, 14) }));    // top
		p.setBrush(QColor(90, 135, 195));
		p.drawPolygon(QPolygonF({ QPointF(26, 14), QPointF(34, 6), QPointF(34, 26), QPointF(26, 34) })); // right
		p.end();
		dlg->cubeBtn->setIcon(QIcon(pm));
		dlg->cubeBtn->setIconSize(QSize(20, 20));
	}
	dlg->cubeBtn->setToolTip(wrappedTooltip(QString("Cube mode: show the volume as a solid block, all six faces "
	                                                "filled with the model's values, from the beginning of the "
	                                                "chosen axis up to its slider (begin) or from the slider to "
	                                                "its end (end). Only one axis is live; click Longitude, "
	                                                "Latitude or the vertical axis to switch it.")));
	QObject::connect(dlg->cubeBtn, &QToolButton::toggled, dlg, [dlg](bool on) {
		ExtraObj *e = volumeDlgTarget(dlg);
		if (!e) return;
		VolumeSlices &v = *e->vol;
		volumeSetMode(v, on ? 1 : 0);
		dlg->applyMode(v);
		volumeRefresh(dlg->s, *e);
	});
	// THE EARTH SURFACE: a sphere button (a faint translucent shell at the globe's radius, drawn while the globe is
	// up) and its transparency slider, in the same row. The slices are read against it.
	dlg->earthBtn = new QToolButton(dlg);
	dlg->earthBtn->setObjectName("volumeEarthShell");
	dlg->earthBtn->setCheckable(true);
	dlg->earthBtn->setAutoRaise(false);
	dlg->earthBtn->setGeometry(VolumeSlicesDlg::kValX + 60, m, 26, 26);
	{
		QPixmap pm(40, 40);
		pm.fill(Qt::transparent);
		QPainter p(&pm);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setPen(QPen(QColor(40, 40, 40), 2.0));
		p.setBrush(QColor(150, 190, 245));
		p.drawEllipse(QRectF(5, 5, 30, 30));                                 // the planet
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(QRectF(14, 5, 12, 30));                                // a meridian
		p.drawLine(QPointF(5, 20), QPointF(35, 20));                         // the equator
		p.end();
		dlg->earthBtn->setIcon(QIcon(pm));
		dlg->earthBtn->setIconSize(QSize(20, 20));
	}
	dlg->earthBtn->setToolTip(wrappedTooltip(QString("Earth surface: a faint translucent sphere at the planet's "
	                                                 "surface, shown on the globe so the slices can be read against "
	                                                 "it. The slider sets its transparency.")));
	dlg->earthSl = new QSlider(Qt::Horizontal, dlg);
	dlg->earthSl->setObjectName("volumeEarthOpacity");
	dlg->earthSl->setRange(0, 100);
	dlg->depthSp = new QDoubleSpinBox(dlg);
	dlg->depthSp->setObjectName("volumeDepthScale");
	dlg->depthSp->setRange(0.01, 1000.0);
	dlg->depthSp->setDecimals(2);
	dlg->depthSp->setSingleStep(0.5);
	dlg->depthSp->setPrefix(QString::fromUtf8("Height \xC3\x97"));
	dlg->depthSp->setGeometry(VolumeSlicesDlg::kHeadW + m + 2, m, VolumeSlicesDlg::kDepthW, 26);
	dlg->depthSp->setToolTip(wrappedTooltip(QString("Extra height of the cube (the vertical sections and the block), on top of the "
	                                                "gizmo's exaggeration, which moves the horizontal slice and the cube together.")));
	QObject::connect(dlg->depthSp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), dlg, [dlg](double k) {
		if (!sceneAlive(dlg->s)) return;
		ExtraObj *ex = volumeExtra(dlg->s, dlg->tag);
		if (!ex) return;
		ex->vol->hk = k;
		volumeRefresh(dlg->s, *ex);
		applyVE(dlg->s);                 // the axes box and everything standing on the layer follow the cube's new height
		if (dlg->s->widget && dlg->s->widget->renderWindow()) dlg->s->widget->renderWindow()->Render();
	});
	dlg->earthSl->setGeometry(VolumeSlicesDlg::kHeadW + VolumeSlicesDlg::kDepthW + m + 8, m, VolumeSlicesDlg::kValX - VolumeSlicesDlg::kHeadW - VolumeSlicesDlg::kDepthW - m - 12, 26);
	dlg->earthSl->setToolTip(wrappedTooltip(QString("Earth surface opacity (0 = invisible, 100 = solid).")));
	QObject::connect(dlg->earthBtn, &QToolButton::toggled, dlg, [dlg](bool on) {
		if (!sceneAlive(dlg->s)) return;
		dlg->s->earthOn = on;
		dlg->earthSl->setEnabled(on);
		earthShellSync(dlg->s);
		if (dlg->s->widget && dlg->s->widget->renderWindow()) dlg->s->widget->renderWindow()->Render();
	});
	QObject::connect(dlg->earthSl, &QSlider::valueChanged, dlg, [dlg](int k) {
		if (!sceneAlive(dlg->s)) return;
		dlg->s->earthOpacity = k / 100.0;
		earthShellSync(dlg->s);
		if (dlg->s->widget && dlg->s->widget->renderWindow()) dlg->s->widget->renderWindow()->Render();
	});
	// CUT-AWAY switch, next to it: a box is taken out of the volume (from each slider to its end, or the
	// other way, by the begin / end pair) and the three faces of the hole are drawn, with the top map around it.
	dlg->cutBtn = new QToolButton(dlg);
	dlg->cutBtn->setObjectName("volumeCutaway");
	dlg->cutBtn->setCheckable(true);
	dlg->cutBtn->setAutoRaise(false);
	dlg->cutBtn->setGeometry(VolumeSlicesDlg::kValX + 30, m, 26, 26);
	{
		QPixmap pm(40, 40);
		pm.fill(Qt::transparent);
		QPainter p(&pm);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setPen(QPen(QColor(40, 40, 40), 2.0));
		p.setBrush(QColor(120, 170, 230));
		p.drawRect(QRectF(6, 14, 20, 20));                                   // front face
		p.setBrush(QColor(170, 205, 245));
		p.drawPolygon(QPolygonF({ QPointF(6, 14), QPointF(14, 6), QPointF(34, 6), QPointF(26, 14) }));    // top
		p.setBrush(QColor(90, 135, 195));
		p.drawPolygon(QPolygonF({ QPointF(26, 14), QPointF(34, 6), QPointF(34, 26), QPointF(26, 34) })); // right
		p.setBrush(QColor(245, 245, 245));                                   // the notch taken out of the near corner
		p.drawRect(QRectF(16, 14, 10, 10));
		p.end();
		dlg->cutBtn->setIcon(QIcon(pm));
		dlg->cutBtn->setIconSize(QSize(20, 20));
	}
	dlg->cutBtn->setToolTip(wrappedTooltip(QString("Cut-away: take a box out of the volume and show what it "
	                                               "exposes -- a Longitude wall, a Latitude wall and a floor at "
	                                               "the Depth slider, filled with the model's values -- with the "
	                                               "top map around the hole. Begin / end picks, per axis, which "
	                                               "side of its slider is removed.")));
	QObject::connect(dlg->cutBtn, &QToolButton::toggled, dlg, [dlg](bool on) {
		ExtraObj *e = volumeDlgTarget(dlg);
		if (!e) return;
		volumeSetMode(*e->vol, on ? 2 : 0);
		dlg->applyMode(*e->vol);
		volumeRefresh(dlg->s, *e);
	});
	for (int a = 0; a < 3; a++) {
		const int y = m + pitch * (a + 1);
		dlg->chk[a] = new QCheckBox(dlg);
		dlg->chk[a]->setObjectName(QString("volumeSliceOn%1").arg(a));
		dlg->chk[a]->setGeometry(m, y, 88, rowH);
		dlg->sl[a] = new QSlider(Qt::Horizontal, dlg);
		dlg->sl[a]->setObjectName(QString("volumeSlice%1").arg(a));
		dlg->sl[a]->setGeometry(VolumeSlicesDlg::kSlX, y, 232, rowH);
		dlg->beg[a] = new QCheckBox("begin", dlg);
		dlg->beg[a]->setObjectName(QString("volumeCubeBegin%1").arg(a));
		dlg->beg[a]->setGeometry(224, y, 58, rowH);
		dlg->fin[a] = new QCheckBox("end", dlg);
		dlg->fin[a]->setObjectName(QString("volumeCubeEnd%1").arg(a));
		dlg->fin[a]->setGeometry(284, y, 46, rowH);
		dlg->beg[a]->hide();  dlg->fin[a]->hide();
		auto *grp = new QButtonGroup(dlg);                     // begin / end: exactly one, never both
		grp->setExclusive(true);
		grp->addButton(dlg->beg[a]);  grp->addButton(dlg->fin[a]);
		dlg->val[a] = new QLabel(dlg);
		dlg->val[a]->setGeometry(VolumeSlicesDlg::kValX, y, W - VolumeSlicesDlg::kValX - m, rowH);
		QObject::connect(dlg->fin[a], &QCheckBox::toggled, dlg, [dlg, a](bool on) {
			ExtraObj *e = volumeDlgTarget(dlg);
			if (!e) return;
			if (e->vol->cut) e->vol->cutEnd[a] = on;  else e->vol->cubeEnd[a] = on;
			if (e->vol->cube || e->vol->cut) volumeRefresh(dlg->s, *e);
		});
		QObject::connect(dlg->chk[a], &QCheckBox::toggled, dlg, [dlg, a](bool on) {
			ExtraObj *e = volumeDlgTarget(dlg);
			if (!e) return;
			VolumeSlices &v = *e->vol;
			if (v.cube) {                                      // radio behaviour: this axis, never none
				if (on) {
					v.cubeAxis = a;
					for (int b = 0; b < 3; b++) v.on[b] = (b == a);
				}
				dlg->applyMode(v);
				if (on) volumeRefresh(dlg->s, *e);
				return;
			}
			v.on[a] = on;
			volumeRefresh(dlg->s, *e);
		});
		QObject::connect(dlg->sl[a], &QSlider::valueChanged, dlg, [dlg, a](int k) {
			ExtraObj *e = volumeDlgTarget(dlg);
			if (!e) return;
			e->vol->at[a] = k;
			dlg->val[a]->setText(volumeSliceText(*e->vol, a, e->geog != 0));
			volumeRefresh(dlg->s, *e);
		});
	}
	dlg->setFixedSize(W, m + pitch * 4 + m);
	dlg->retarget(ex);
	parkOnMinimise(dlg, [dlg]() { dlg->park(); });
	// Gone (window closing, last volume removed): its parked handle goes too, and the window forgets it.
	// Context = the window, so a dead window drops the connection; sceneAlive first, the Scene may
	// already be freed at window teardown.
	QObject::connect(dlg, &QObject::destroyed, s->win, [s, dlg]() {
		volumeDlgs().remove(s);
		if (sceneAlive(s)) unparkTool(s, dlg);
	});
	volumeDlgs().insert(s, dlg);
	dlg->move(s->win->mapToGlobal(QPoint(40, 60)));
	dlg->show();
}
