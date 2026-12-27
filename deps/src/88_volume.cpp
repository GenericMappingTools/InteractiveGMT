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
// `ext` is the plane's node extent (the display limits may make it smaller than the whole plane); the plane's own
// dimensions come from it, the strength of the relief from the whole plane's, so a limited plane is lit as it was.
static void volumeSliceNormals(const VolumeSlices &v, int a, vtkPolyData *sp, const int *ext = nullptr) {
	vtkDataArray *val = sp ? sp->GetPointData()->GetScalars() : nullptr;
	if (!val) return;
	const int au = (a == 0) ? 1 : 0, aw = (a == 2) ? 1 : 2;
	int nu = v.n[au], nw = v.n[aw];
	if (ext) { nu = ext[2 * au + 1] - ext[2 * au] + 1;  nw = ext[2 * aw + 1] - ext[2 * aw] + 1; }
	if ((vtkIdType)nu * nw != sp->GetNumberOfPoints() || nu < 2 || nw < 2) return;
	const double span = (v.vmax > v.vmin) ? v.vmax - v.vmin : 1.0;
	const double k = 0.25 * std::max(v.n[au], v.n[aw]) / span;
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
// THE TOPMOST LAYER: the node of the vertical axis that is drawn highest, whichever way the axis is stored or turned over
// (volumeFlipZ). The depth slice of every volume opens there, and so does the cube mode: never in the middle.
static int volumeTopNode(const VolumeSlices &v) {
	vtkDataArray *c = v.rg ? v.rg->GetZCoordinates() : nullptr;
	const int last = std::max(0, v.n[2] - 1);
	return (c && c->GetNumberOfTuples() > last && c->GetTuple1(last) < c->GetTuple1(0)) ? 0 : last;
}

// THE HORIZONTAL LAYER IS A SURFACE LIKE ANY OTHER (SACRED_LAW.md): its values stand up at the grid's own scale
// (sceneZRefFor over the value range) times the layer's own VE, the number the gizmo's arrow drags (user order,
// 2026-12-11). In every mode: the depth slice, the top of the block, the top map of the cut-away. The cube's own
// height is another number, VolumeSlices::hk, set by the cyan cone.
//
// The node of the vertical axis that surface stands on, -1 = no horizontal surface is drawn.
static int volumeReliefNode(const VolumeSlices &v) {
	const int top = volumeTopNode(v), last = v.n[2] - 1;
	if (v.solid) return -1;
	if (v.cut && !v.ds) return top;
	if (!v.cube) return v.on[2] ? std::clamp(v.at[2], 0, last) : -1;
	if (v.cubeAxis != 2) return top;
	const int k = std::clamp(v.at[2], 0, last);
	return (v.cubeEnd[2] == (top == last)) ? top : k;             // the block keeps the top side, or ends at the slider
}

// How high a value stands over its layer, in the z units of the planes as drawn (VolumeSlices::rk, set by
// volumeRefresh). Held to the palette's range, as the colours are: the lowest colour stands on the layer itself.
static inline double volumeRise(const VolumeSlices &v, double t) {
	return std::isnan(t) ? 0.0 : (std::clamp(t, v.vmin, v.vmax) - v.vmin) * v.rk;
}

// Raise the points of `sp` that stand on the layer of node `kr`. A wall that meets that layer has points on it too, and
// they rise with it: no gap between the two. `hkAfter`: the piece is still to be stretched by the cube's height.
static void volumeRelief(const VolumeSlices &v, vtkPolyData *sp, int kr, bool hkAfter) {
	if (kr < 0 || v.rk <= 0.0 || !sp || !sp->GetPoints() || !v.rg || v.n[2] < 2) return;
	vtkDataArray *val = sp->GetPointData()->GetScalars();
	vtkDataArray *cz = v.rg->GetZCoordinates();
	if (!val || !cz || val->GetNumberOfTuples() != sp->GetNumberOfPoints()) return;
	const double z0 = cz->GetTuple1(kr), eps = 1.0e-5 * std::fabs(cz->GetTuple1(v.n[2] - 1) - cz->GetTuple1(0));
	const double f = (hkAfter && !v.onGlobe && v.hk > 0.0) ? 1.0 / v.hk : 1.0;
	vtkPoints *p = sp->GetPoints();
	for (vtkIdType i = 0; i < p->GetNumberOfPoints(); i++) {
		double q[3];
		p->GetPoint(i, q);
		if (std::fabs(q[2] - z0) > eps) continue;
		q[2] = z0 + volumeRise(v, val->GetTuple1(i)) * f;
		p->SetPoint(i, q);
	}
	p->Modified();
}

// The same height at any (x, y) of the layer of node `kr`: what a line clamped to it and the cursor's readout stand on.
static double volumeReliefAt(const VolumeSlices &v, int kr, double x, double y) {
	if (kr < 0 || v.rk <= 0.0 || v.ds || !v.rg) return 0.0;
	vtkDataArray *val = v.rg->GetPointData()->GetScalars();
	if (!val || val->GetNumberOfTuples() != (vtkIdType)v.n[0] * v.n[1] * v.n[2]) return 0.0;
	auto cell = [](vtkDataArray *c, int n, double p, int &i, double &t) {          // the cell of an increasing axis, and where in it
		int lo = 0, hi = n - 1;
		while (hi - lo > 1) {
			const int m = (lo + hi) / 2;
			if (c->GetTuple1(m) <= p) lo = m;
			else hi = m;
		}
		const double a = c->GetTuple1(lo), b = c->GetTuple1(hi);
		i = lo;  t = (b > a) ? std::clamp((p - a) / (b - a), 0.0, 1.0) : 0.0;
	};
	int i = 0, j = 0;
	double tx = 0.0, ty = 0.0;
	cell(v.rg->GetXCoordinates(), v.n[0], x, i, tx);
	cell(v.rg->GetYCoordinates(), v.n[1], y, j, ty);
	auto R = [&](int a, int b) { return volumeRise(v, val->GetTuple1(((vtkIdType)kr * v.n[1] + b) * v.n[0] + a)); };
	return (1 - ty) * ((1 - tx) * R(i, j) + tx * R(i + 1, j)) + ty * ((1 - tx) * R(i, j + 1) + tx * R(i + 1, j + 1));
}

// The height of the ground a volume gives at (x, y), in the units a line of its own is drawn in (layerZScale; on the globe
// the body's): its horizontal surface, relief included.
static double volumeGroundZ(const VolumeSlices &v, double x, double y) {
	const int kr = v.solid ? volumeTopNode(v) : std::max(0, volumeReliefNode(v));      // the true volume: its top layer, which has no relief
	const double z = v.rg->GetZCoordinates()->GetTuple1(kr), r = v.solid ? 0.0 : volumeReliefAt(v, kr, x, y);
	return v.onGlobe ? (z + r) * v.globeZ : z + r / v.hk;
}

static void volumeGlobeZ(const VolumeSlices &v, bool onSurface, vtkPolyData *sp) {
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
		// The cube's height is a thing of the flat views. On the globe a depth is a RADIUS and has one true scale.
		if (!v.onGlobe) q[2] *= v.hk;
		else q[2] = onSurface ? 0.0 : q[2] * v.globeZ;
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

// WHICH NODE EACH POINT IS, for the bake's ambient occlusion and cast shadows (40_shading.cpp volumeOcclusion): the point
// array "volnode" = node index along x, y, z and the plane's fixed axis `b`. With `ext`, the plane is the lattice's own
// (points as in volumeAttachShade); without it (a cut dataset) the indices are where the point stands along the axes.
static void volumeAttachNode(const VolumeSlices &v, int b, const int *ext, vtkPolyData *sp) {
	if (!sp || !sp->GetPoints() || !v.rg) return;
	const vtkIdType np = sp->GetNumberOfPoints();
	if (ext && (vtkIdType)(ext[1] - ext[0] + 1) * (ext[3] - ext[2] + 1) * (ext[5] - ext[4] + 1) != np) return;
	vtkNew<vtkFloatArray> nd;
	nd->SetName("volnode");
	nd->SetNumberOfComponents(4);
	nd->SetNumberOfTuples(np);
	if (ext) {
		vtkIdType p = 0;
		for (int k = ext[4]; k <= ext[5]; k++)
			for (int j = ext[2]; j <= ext[3]; j++)
				for (int i = ext[0]; i <= ext[1]; i++)
					nd->SetTuple4(p++, i, j, k, b);
	}
	else {
		vtkDataArray *c[3] = { v.rg->GetXCoordinates(), v.rg->GetYCoordinates(), v.rg->GetZCoordinates() };
		for (vtkIdType p = 0; p < np; p++) {
			double q[3], t[3];
			sp->GetPoint(p, q);
			for (int a = 0; a < 3; a++) {
				const double c0 = c[a]->GetTuple1(0), c1 = c[a]->GetTuple1(v.n[a] - 1);
				t[a] = (a == b) ? std::clamp(v.at[a], 0, v.n[a] - 1)
				     : (c1 != c0) ? std::clamp((q[a] - c0) / (c1 - c0), 0.0, 1.0) * (v.n[a] - 1) : 0.0;
			}
			nd->SetTuple4(p, t[0], t[1], t[2], b);
		}
	}
	sp->GetPointData()->AddArray(nd);
}

// CUBE MODE: the part of the volume from the active axis' begin up to its slider (or from the slider to
// its end) as a SOLID block -- every one of its six faces drawn, filled with the model's values (the
// actor's LUT colours them, like a slice). LATTICE mode: each face is the grid's own node plane
// (rectilinear geometry filter on the sub-extent), so the values are exact. CUT mode: the dataset is
// clipped by the plane at the slider and its outer surface taken, the cut face included.
// The nodes of horizontal axis `a` (0 = x, 1 = y) that are displayed: the user's display limits (VolumeSlices::limLo/limHi).
static void volumeLim(const VolumeSlices &v, int a, int &lo, int &hi) {
	lo = std::clamp(v.limLo[a], 0, std::max(0, v.n[a] - 1));
	hi = v.limHi[a] < 0 ? v.n[a] - 1 : std::clamp(v.limHi[a], lo, v.n[a] - 1);
}

static vtkSmartPointer<vtkPolyData> volumeCubePD(const VolumeSlices &v) {
	const int a = std::clamp(v.cubeAxis, 0, 2);
	int k = std::clamp(v.at[a], 0, v.n[a] - 1);
	if (a < 2 && !v.ds) { int l0, l1; volumeLim(v, a, l0, l1);  k = std::clamp(k, l0, l1); }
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
		if (a == 2 && clip->GetInsideOut()) volumeRelief(v, pd, k, true);      // the cut is the block's top
		volumeGlobeZ(v, false, pd);
		return pd;
	}
	int lo[3] = { 0, 0, 0 }, hi[3] = { v.n[0] - 1, v.n[1] - 1, v.n[2] - 1 };
	for (int b = 0; b < 2; b++) volumeLim(v, b, lo[b], hi[b]);
	if (v.cubeEnd[a]) lo[a] = k; else hi[a] = k;
	const int kr = volumeReliefNode(v);                           // the block's top is a surface: it has relief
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
			volumeAttachNode(v, b, ext, sp);
			volumeRelief(v, sp, kr, true);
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

// THE MODE THE DIALOG IS IN, as one number: 0 = the planes, 1 = the cube block, 2 = the cut-away, 3 = the true
// volume. ONE setter,
// so the planes' own switches are saved when a mode is entered and put back when it is left, whichever mode
// the user goes to next.
static void volumeSetMode(VolumeSlices &v, int mode) {
	const int cur = v.cube ? 1 : v.cut ? 2 : v.solid ? 3 : 0;
	if (cur == mode) return;
	if (cur == 0) for (int a = 0; a < 3; a++) v.onSaved[a] = v.on[a];
	if (mode == 0 || mode == 3) for (int a = 0; a < 3; a++) v.on[a] = v.onSaved[a];
	else if (mode == 1) {                                  // the vertical axis first, at the topmost layer: the whole block
		v.cubeAxis = 2;
		for (int a = 0; a < 3; a++) v.on[a] = (a == v.cubeAxis);
		v.at[2] = volumeTopNode(v);
		v.cubeEnd[2] = (v.at[2] == 0);
	}
	else for (int a = 0; a < 3; a++) v.on[a] = true;
	v.cube = (mode == 1);
	v.cut  = (mode == 2);
	v.solid = (mode == 3);
}

// CUT-AWAY: a box taken out of the volume and what that exposes, the figure of a globe with a wedge removed.
// On each axis the removed range runs from the slider to the end (cutEnd) or from the start to the slider. Drawn:
//  * the three faces of the hole that stand INSIDE the volume (each spans the other two axes' removed ranges),
//    so a Longitude wall, a Latitude wall and a floor at the depth slider, filled with the model's values;
//  * the top map (the shallowest layer) everywhere EXCEPT over the hole, as the rectangles around its footprint.
// Lattice mode only (a cut dataset has no node planes): the planes are drawn instead.
static vtkSmartPointer<vtkPolyData> volumeCutawayPD(const VolumeSlices &v) {
	int lo[3], hi[3];                                   // the removed box, in node indices
	int L0[3] = { 0, 0, 0 }, L1[3] = { v.n[0] - 1, v.n[1] - 1, v.n[2] - 1 };          // the displayed range of each axis
	for (int b = 0; b < 2; b++) volumeLim(v, b, L0[b], L1[b]);
	for (int a = 0; a < 3; a++) {
		const int k = std::clamp(v.at[a], L0[a], L1[a]);
		if (v.cutEnd[a]) { lo[a] = k; hi[a] = L1[a]; }
		else             { lo[a] = L0[a]; hi[a] = k; }
	}
	const int top = volumeTopNode(v);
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
		volumeAttachNode(v, axis, e, sp);
		volumeRelief(v, sp, top, true);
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
	if (lo[2] <= top && top <= hi[2]) {
		const int x0 = lo[0], x1 = hi[0], y0 = lo[1], y1 = hi[1], nx = v.n[0], ny = v.n[1];
		const int rects[4][4] = { { L0[0], x0, L0[1], L1[1] },      // west of the hole, all latitudes
		                          { x1, L1[0], L0[1], L1[1] },      // east of it
		                          { x0, x1, L0[1], y0 },            // south of it, between
		                          { x0, x1, y1, L1[1] } };          // north of it, between
		for (auto &r : rects) {
			if (r[1] <= r[0] || r[3] <= r[2]) continue;           // nothing to draw there
			const int e[6] = { r[0], r[1], r[2], r[3], top, top };
			drawPlane(2, e);
		}
	}
	else {                                                          // the hole stays below the surface: the map is whole
		const int e[6] = { L0[0], L1[0], L0[1], L1[1], top, top };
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
static vtkSmartPointer<vtkPolyData> volumeSolidPD(const VolumeSlices &v);       // below: the true volume view
static void volumeSolidImage(VolumeSlices &v);
static bool volumeSolidPickBody(Scene *s, const VolumeSlices &v, double mx, double my, double w[3]);

static vtkSmartPointer<vtkPolyData> volumeSlicesPD(const VolumeSlices &v) {
	if (v.solid) return volumeSolidPD(v);
	if (v.cube) return volumeCubePD(v);
	if (v.cut && !v.ds) return volumeCutawayPD(v);
	const int kr = volumeReliefNode(v);
	const bool weld = kr == volumeTopNode(v);               // the vertical slices reach up to the surface when it is the topmost layer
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
			volumeAttachNode(v, a, nullptr, sp);
			if (a == 2) volumeRelief(v, sp, kr, true);
			volumeGlobeZ(v, false, sp);                     // real depth: the Depth slider moves the layer radially
			app->AddInputData(sp);
			added++;
			continue;
		}
		int ext[6] = { 0, v.n[0] - 1, 0, v.n[1] - 1, 0, v.n[2] - 1 };
		for (int b = 0; b < 2; b++) volumeLim(v, b, ext[2 * b], ext[2 * b + 1]);
		ext[2 * a] = ext[2 * a + 1] = (a < 2) ? std::clamp(v.at[a], ext[2 * a], ext[2 * a + 1]) : std::clamp(v.at[a], 0, v.n[a] - 1);
		vtkNew<vtkRectilinearGridGeometryFilter> gf;
		gf->SetInputData(v.rg);
		gf->SetExtent(ext);
		gf->Update();
		vtkPolyData *sp = gf->GetOutput();
		volumeSliceNormals(v, a, sp, ext);
		volumeAttachShade(v, a, ext, sp);
		volumeAttachNode(v, a, ext, sp);
		if (a == 2 || weld) volumeRelief(v, sp, kr, true);
		volumeGlobeZ(v, false, sp);                          // real depth: the Depth slider moves the layer radially (the flat views stretch it with the cube)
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

static void polarPanelSync(Scene *s, ExtraObj &ex);          // below: the polar panel re-cuts the slice it shows

// Refill the layer's actor with its current slices.
static void volumeRefresh(Scene *s, ExtraObj &ex) {
	if (!ex.actor || !ex.vol) return;
	auto *map = vtkPolyDataMapper::SafeDownCast(ex.actor->GetMapper());
	if (!map) return;
	{                                          // THE HORIZONTAL LAYER'S SCALE: a grid's own, over the values, times this layer's VE
		VolumeSlices &v = *ex.vol;
		v.rve = ex.ve;                         // the gizmo's VE as drawn now (applyVE compares against it)
		const double zw = v.onGlobe ? v.globeZ * sceneZScale(s) : sceneZRefForExtra(s, ex);      // what the drawing does to a z of the planes
		v.rk = (ex.ve > 1.0e-6 && zw > 0.0 && v.vmax > v.vmin)                                     // 1e-6 is the gizmo's own floor: flat
		     ? sceneZRefFor(s, v.vmin, v.vmax, ex.gx0, ex.gx1, ex.gy0, ex.gy1) * ex.ve / zw : 0.0;
	}
	// ON THE GLOBE the mapper is fed through the body's filter, which holds a COPY of the old planes. Refilling
	// the mapper under it leaves that copy standing as "the source" the bake reads and writes, so the baked
	// colours go into polydata nobody draws and the mapper asks for a colour array that is not there: slices
	// that show no data, or white. So the filter is taken off first, the planes are baked as they are, and the
	// filter goes back on carrying the finished colours (globeAttachActor copies the point data along).
	const bool onBody = s->globe && s->globeHooks.count(ex.actor.Get()) > 0;
	if (onBody) globeAttachActor(s, ex.actor.Get(), false);
	if (!ex.vol->solid) ex.vol->solidImg = nullptr;
	else if (!ex.vol->solidImg) {
		QApplication::setOverrideCursor(Qt::WaitCursor);
		volumeSolidImage(*ex.vol);
		QApplication::restoreOverrideCursor();
	}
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
	polarPanelSync(s, ex);                      // a slider moved: the polar section (if open) is the slice as it is now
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
	// The Opacity slider now sets the opacity of the BASE MAP (the Earth's picture) -- on the globe too. The solid blue shell it used to tint
	// covered that picture completely at high opacity, so it is not drawn any more.
	const bool want = false && s->globe && s->earthOn && anyVolume;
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
// PHYSICAL DEPTH AT THE EARTH'S SCALE (globeR is one Earth radius) AND NOTHING ELSE, divided by the scale the
// mapping applies: 2850 km is 45 % of the way to the centre, for the layer, the sections, the block and the
// cut-away alike (user order, 2026-12-25). The cube's height (hk) does not enter: it once stretched the sections
// to 90 % and squeezed the layer to 22 %. A z that is not a length (a cube's time or level) has no physical
// radius: its range is drawn a fifth of the planet's radius deep.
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
		if (kmPer > 0.0) gz = (s->globeR / 6371.0) * kmPer;
		else if (v.rg) {
			vtkDataArray *c = v.rg->GetZCoordinates();
			const double span = c ? std::fabs(c->GetTuple1(v.n[2] - 1) - c->GetTuple1(0)) : 0.0;
			if (span > 0.0) gz = 0.2 * s->globeR / span;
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
	if (ex->vol->solid && ex->vol->onGlobe) return volumeSolidPickBody(s, *ex->vol, mx, my, w);
	vtkNew<vtkCellPicker> cp;
	cp->SetTolerance(0.0005);
	cp->PickFromListOn();
	vtkVolume *body = ex->vol->solid ? ex->vol->solidProp.Get() : nullptr;      // the true volume: the first thing in it that can be seen
	if (body) { cp->AddPickList(body);  body->PickableOn(); }
	else cp->AddPickList(ex->actor);
	const bool hit = cp->Pick(mx, my, 0.0, s->ren) && cp->GetCellId() >= 0;
	if (body) body->PickableOff();
	if (!hit) return false;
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
	// In the flat views every plane is drawn at the cube's height factor (hk): undo it for every hit.
	// The horizontal surface has relief: a hit on it is AT its layer, however high the value stands there.
	{
		const int kr = volumeReliefNode(v);
		const double zl = zc->GetTuple1(std::max(0, kr)), rise = volumeReliefAt(v, kr, lon, lat);
		const double hk = (!v.onGlobe && v.hk > 0.0) ? v.hk : 1.0;            // the globe is at true scale: nothing to undo
		const double span = std::fabs(zc->GetTuple1(v.n[2] - 1) - zc->GetTuple1(0));
		if (kr >= 0 && std::fabs(z - (zl * hk + rise)) <= 0.01 * span * hk + 0.05 * rise) z = zl;
		else z /= hk;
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
static bool polarPanelUsable(const ExtraObj &ex);                // below: is this volume an Earth model (a wedge makes sense)
static int polarPanelAxis(Scene *s, int tag);                    // ...which slice the polar panel shows now (-1 none)
static bool polarPanelMapOn(Scene *s);                           // ...is its surface map shown
static double polarPanelMapDepth(Scene *s);                      // ...how wide the surface map is (fraction of the section's length)
static void polarPanelSetMap(Scene *s, bool on);
static void polarPanelSetMapDepth(Scene *s, double f);
static void polarDialogSync(Scene *s);                           // ...the dialog's own surface map widgets follow the panel

class VolumeSlicesDlg : public QDialog {
public:
	Scene *s;
	int tag = -1;
	QToolButton *polarBtn[2] = {};          // the Longitude / Latitude rows' POLAR buttons (open the polar section panel)
	QCheckBox *mapChk = nullptr;            // the SURFACE MAP row (the polar panel's map on its outer arc): on / off ...
	QSlider *mapSl = nullptr;               // ... and how wide it is, as a percentage of the section's length
	QLabel *mapVal = nullptr;
	// The polar buttons as the volume says: offered for an Earth model only, and the one whose slice the panel
	// shows is pressed.
	void syncPolar(const ExtraObj &ex) {
		const bool ok = polarPanelUsable(ex);
		const int shown = polarPanelAxis(s, ex.tag);
		if (mapChk) {                                                // the surface map row: the panel's own state
			QSignalBlocker b1(mapChk), b2(mapSl);
			mapChk->setEnabled(ok);
			mapChk->setChecked(polarPanelMapOn(s));
			mapSl->setEnabled(ok && mapChk->isChecked());
			mapSl->setValue((int)std::lround(polarPanelMapDepth(s) * 100.0));
			mapVal->setText(QString("%1 %").arg(mapSl->value()));
		}
		for (int a = 0; a < 2; a++) {
			if (!polarBtn[a]) continue;
			QSignalBlocker b(polarBtn[a]);
			polarBtn[a]->setEnabled(ok);
			polarBtn[a]->setChecked(shown == a);
		}
	}
	QLabel *head = nullptr;
	QCheckBox *chk[3] = {};
	QSlider *sl[3] = {};
	QLabel *val[3] = {};
	QCheckBox *beg[3] = {}, *fin[3] = {};   // cube mode: "begin" / "end", mutually exclusive per row
	QCheckBox *zdownChk = nullptr;          // upper-left corner: the vertical axis is positive DOWN (a depth) / UP
	QToolButton *cubeBtn = nullptr;         // upper-right corner: cube mode on/off
	QToolButton *cutBtn = nullptr;          // ...and its neighbour: the cut-away on/off
	QToolButton *solidBtn = nullptr;        // ...and, on the cube's left, the true volume on/off
	QLabel *solidLab[3] = {}, *solidVal[3] = {};      // its rows, in the place of the slices' ones: from, to, density
	QSlider *solidSl[3] = {};
	QToolButton *earthBtn = nullptr;        // ...and the Earth-surface sphere
	QSlider *earthSl = nullptr;             // ...with its opacity
	static constexpr int kW = 430, kM = 8, kPitch = 28, kSlX = 98, kValX = 334, kHeadW = 0, kDepthW = 156, kPolarW = 24;   // tight: no empty margins or columns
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
	// The true volume's three rows as the volume has them now.
	void syncSolid(const VolumeSlices &v) {
		const double span = v.vmax - v.vmin;
		for (int i = 0; i < 3; i++) {
			QSignalBlocker b(solidSl[i]);
			const double q = i ? v.solidHi : v.solidLo;
			if (i == 2) solidSl[i]->setValue(v.solidDensity);
			else solidSl[i]->setValue(span > 0.0 ? (int)std::lround(1000.0 * (q - v.vmin) / span) : 0);
			solidVal[i]->setText(i == 2 ? QString("%1 %").arg(v.solidDensity) : QString::number(q, 'g', 4));
		}
	}
	// The widgets as the volume's mode wants them. Planes: three checkboxes, three sliders. Cube: ONE axis
	// is live (the checkboxes then behave as radio buttons), the other sliders are dead, and every row
	// carries its begin / end pair.
	void applyMode(const VolumeSlices &v) {
		{ QSignalBlocker be(earthBtn), bs(earthSl);                 // the Earth shell is the WINDOW's, not the volume's
		  earthBtn->setChecked(s->earthOn);
		  earthSl->setValue((int)std::lround(s->earthOpacity * 100.0));
		  earthSl->setEnabled(s->earthOn); }
		{ QSignalBlocker bc(cubeBtn), bd(cutBtn), be(solidBtn); cubeBtn->setChecked(v.cube); cutBtn->setChecked(v.cut); solidBtn->setChecked(v.solid); }
		const bool body = v.solid;                   // the true volume: its rows stand where the slices' ones do
		for (int a = 0; a < 3; a++) {
			chk[a]->setVisible(!body);  sl[a]->setVisible(!body);  val[a]->setVisible(!body);
			if (a < 2) polarBtn[a]->setVisible(!body);
			solidLab[a]->setVisible(body);  solidSl[a]->setVisible(body);  solidVal[a]->setVisible(body);
		}
		syncSolid(v);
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
		if (zdownChk) {                                                       // the vertical axis's sense, as the volume has it now
			QSignalBlocker bz(zdownChk);
			zdownChk->setChecked(v.zdown);
			zdownChk->setEnabled(!v.onGlobe && !v.ds);                         // the globe has no up or down to turn; a cut dataset has no node lattice
		}
		const QString names[3] = { geog ? "Longitude" : "X", geog ? "Latitude" : "Y", QString::fromStdString(v.zname) };
		for (int a = 0; a < 3; a++) {
			QSignalBlocker b1(chk[a]), b2(sl[a]);
			chk[a]->setText(names[a]);
			chk[a]->setChecked(v.on[a]);
			int s0 = 0, s1 = v.n[a] - 1;
			if (a < 2 && !v.ds) volumeLim(v, a, s0, s1);                  // the sliders stay inside the displayed range
			sl[a]->setRange(s0, s1);
			sl[a]->setValue(std::clamp(v.at[a], s0, s1));
			val[a]->setText(volumeSliceText(v, a, geog));
		}
		applyMode(v);
		syncPolar(ex);
	}
protected:
	void reject() override { park(); }
	void closeEvent(QCloseEvent *e) override {
		if (e->spontaneous()) { e->ignore(); park(); return; }
		QDialog::closeEvent(e);
	}
};

// TRUE VOLUME VIEW (VolumeSlices::solid): the whole volume ray cast, see-through where its values are low. The ray caster
// is fed a 16-bit copy of the values on an evenly spaced lattice (0 = no data), made when the view is switched on and freed
// when it is left. An even axis keeps its own nodes; an uneven one is interpolated at its finest step; a dataset that is no
// lattice is sampled on one (200 nodes along its longest side).
// The graphics card's colour and opacity tables get as wide as the two closest points of a curve ask for (65536 for two
// neighbouring codes, more than many cards take): the lowest value stands well clear of "no data", and so do all the points.
static constexpr double kSolidC0 = 256.0, kSolidGap = 64.0;
static void volumeSolidImage(VolumeSlices &v) {
	vtkSmartPointer<vtkDataArray> val = v.rg->GetPointData()->GetScalars();
	vtkSmartPointer<vtkDataArray> co[3] = { v.rg->GetXCoordinates(), v.rg->GetYCoordinates(), v.rg->GetZCoordinates() };
	int n[3] = { v.n[0], v.n[1], v.n[2] };
	if (v.ds) {
		double b[6];
		v.ds->GetBounds(b);
		const double L = std::max({ b[1] - b[0], b[3] - b[2], b[5] - b[4] });
		vtkNew<vtkImageData> lat;
		double sp[3];
		for (int a = 0; a < 3; a++) {
			const double w = b[2 * a + 1] - b[2 * a];
			n[a] = std::max(2, (int)std::lround(200.0 * w / L));
			sp[a] = w / (n[a] - 1);
			vtkNew<vtkDoubleArray> c;
			for (int i = 0; i < n[a]; i++) c->InsertNextValue(b[2 * a] + i * sp[a]);
			co[a] = c;
		}
		lat->SetDimensions(n);
		lat->SetOrigin(b[0], b[2], b[4]);
		lat->SetSpacing(sp);
		vtkNew<vtkProbeFilter> probe;
		probe->SetInputData(lat);
		probe->SetSourceData(v.ds);
		probe->Update();
		vtkDataArray *own = v.ds->GetPointData()->GetScalars();
		vtkPointData *pd = probe->GetOutput()->GetPointData();
		vtkDataArray *got = (own && own->GetName()) ? pd->GetArray(own->GetName()) : nullptr;
		vtkDataArray *ok = pd->GetArray(probe->GetValidPointMaskArrayName());
		if (!got || !ok) return;
		vtkNew<vtkFloatArray> f;
		f->SetNumberOfTuples(got->GetNumberOfTuples());
		for (vtkIdType i = 0; i < got->GetNumberOfTuples(); i++)
			f->SetValue(i, ok->GetTuple1(i) != 0.0 ? (float)got->GetTuple1(i) : std::numeric_limits<float>::quiet_NaN());
		val = f;
	}
	if (!val || val->GetNumberOfTuples() != (vtkIdType)n[0] * n[1] * n[2]) return;
	double r[2];
	val->GetFiniteRange(r);
	if (!(r[1] > r[0])) r[1] = r[0] + 1.0;

	// Each output node of an axis: the source node below it and how far it stands towards the next one.
	int m[3];
	double org[3], len[3];
	for (int a = 0; a < 3; a++) {
		const double c0 = co[a]->GetTuple1(0), c1 = co[a]->GetTuple1(n[a] - 1), mean = std::fabs(c1 - c0) / (n[a] - 1);
		double dmin = mean, dmax = mean;
		for (int i = 1; i < n[a]; i++) {
			const double d = std::fabs(co[a]->GetTuple1(i) - co[a]->GetTuple1(i - 1));
			dmin = std::min(dmin, d);  dmax = std::max(dmax, d);
		}
		org[a] = std::min(c0, c1);  len[a] = std::fabs(c1 - c0);
		m[a] = (dmax - dmin <= 1.0e-3 * mean) ? n[a] : std::max(n[a], (int)std::min(512.0, std::ceil(len[a] / std::max(dmin, len[a] / 512.0)) + 1.0));
	}
	const double big = std::cbrt((double)m[0] * m[1] * m[2] / 134217728.0);           // no more than 512^3 nodes in the graphics card
	std::vector<int> lo[3];
	std::vector<float> fr[3];
	for (int a = 0; a < 3; a++) {
		if (big > 1.0) m[a] = std::max(2, (int)(m[a] / big));
		const bool up = co[a]->GetTuple1(n[a] - 1) >= co[a]->GetTuple1(0);
		auto C = [&](int i) { return co[a]->GetTuple1(up ? i : n[a] - 1 - i); };       // always read upwards
		lo[a].resize(m[a]);  fr[a].resize(m[a]);
		for (int k = 0, i = 0; k < m[a]; k++) {
			const double x = org[a] + len[a] * k / (m[a] - 1);
			while (i < n[a] - 2 && C(i + 1) <= x) i++;
			double t = std::clamp((x - C(i)) / (C(i + 1) - C(i)), 0.0, 1.0);
			if (t < 1.0e-3) t = 0.0;
			if (t > 1.0 - 1.0e-3) t = 1.0;
			lo[a][k] = up ? i : n[a] - 1 - i;                                          // the node below; the next one is a step up or down in memory
			fr[a][k] = (float)t;
		}
	}
	const ptrdiff_t stride[3] = { 1, n[0], (ptrdiff_t)n[0] * n[1] };
	ptrdiff_t step[3];
	for (int a = 0; a < 3; a++) step[a] = co[a]->GetTuple1(n[a] - 1) >= co[a]->GetTuple1(0) ? stride[a] : -stride[a];

	auto im = vtkSmartPointer<vtkImageData>::New();
	im->SetDimensions(m);
	im->SetOrigin(org);
	im->SetSpacing(len[0] / (m[0] - 1), len[1] / (m[1] - 1), len[2] / (m[2] - 1));
	im->AllocateScalars(VTK_UNSIGNED_SHORT, 1);
	unsigned short *out = static_cast<unsigned short *>(im->GetScalarPointer());
	const double k16 = (65535.0 - kSolidC0) / (r[1] - r[0]);
	auto fill = [&](auto *src) {
		vtkSMPTools::For(0, m[2], [&](vtkIdType kb, vtkIdType ke) {
			for (vtkIdType k = kb; k < ke; k++)
				for (int j = 0; j < m[1]; j++) {
					unsigned short *o = out + ((size_t)k * m[1] + j) * m[0];
					for (int i = 0; i < m[0]; i++) {
						const ptrdiff_t p = lo[0][i] * stride[0] + lo[1][j] * stride[1] + lo[2][k] * stride[2];
						const double w[3] = { fr[0][i], fr[1][j], fr[2][k] };
						double q = 0.0;
						for (int c = 0; c < 8; c++) {
							double g = 1.0;
							ptrdiff_t at = p;
							for (int a = 0; a < 3; a++) {
								g *= (c >> a & 1) ? w[a] : 1.0 - w[a];
								if (c >> a & 1) at += step[a];
							}
							if (g > 0.0) q += g * (double)src[at];
						}
						o[i] = std::isfinite(q) ? (unsigned short)(kSolidC0 + std::clamp((q - r[0]) * k16, 0.0, 65535.0 - kSolidC0) + 0.5) : 0;
					}
				}
		});
	};
	switch (val->GetDataType()) {
		vtkTemplateMacro(fill(static_cast<VTK_TT *>(val->GetVoidPointer(0))));
	}
	v.solidImg = im;
	v.solidR[0] = r[0];  v.solidR[1] = r[1];
	if (v.solidLo != v.solidHi) return;                              // the user's own range stays

	// WHAT IS SEEN THROUGH, to begin with: Otsu's threshold parts the background from the body; solid from the top 0.05 %.
	std::vector<double> h(256, 0.0);
	const size_t np = (size_t)m[0] * m[1] * m[2];
	for (size_t i = 0; i < np; i++) if (out[i]) h[out[i] >> 8] += 1.0;
	double tot = 0.0, mt = 0.0, w = 0.0, mu = 0.0, best = -1.0;
	for (int i = 0; i < 256; i++) { tot += h[i];  mt += i * h[i]; }
	int cut = 0, top = 255;
	for (int i = 0; i < 255; i++) {
		w += h[i];  mu += i * h[i];
		if (w <= 0.0 || w >= tot) continue;
		const double d = mt * w / tot - mu, q = d * d / (w * (tot - w));
		if (q > best) { best = q;  cut = i; }
	}
	double above = 0.0;
	while (top > cut + 1 && (above += h[top]) < 5.0e-4 * tot) top--;
	v.solidLo = std::clamp(r[0] + (r[1] - r[0]) * cut / 255.0, v.vmin, v.vmax);
	v.solidHi = std::clamp(r[0] + (r[1] - r[0]) * top / 255.0, v.vmin, v.vmax);
	if (v.solidLo == v.solidHi) { v.solidLo = v.vmin;  v.solidHi = v.vmax; }
}

// THE TRUE VOLUME ON THE BODY (globe or cube). A ray caster only takes a straight box, so its box is the one standing around
// the volume in the body's own coordinates, and the graphics card takes every point of a ray back to lon, lat, z -- the
// inverse of THE body mapping (Scene::globeXf) -- and reads the model there, on its own lattice. Nothing is resampled:
// the Earth's surface, the bottom of the model and the display limits are cut where they are, not along the nodes of a box.
static const char *kSolidBodyGLSL = R"***(
vec3 g_body = vec3(0.0);   // where the ray stands on the model's lattice, in nodes

vec2 body_warp(vec2 w)     // the cube's face coordinates -> its gnomonic ones (cubeWarpApply)
{
  vec2 A = abs(w);
  bool swapped = A.y > A.x;
  if (swapped) A = A.yx;
  vec2 g = clamp(vec2(A.x, A.x > 0.0 ? A.y / A.x : 0.0), 0.0, 1.0) * 20.0;
  ivec2 i = min(ivec2(g), ivec2(19));
  vec2 f = g - vec2(i);
  int k = i.y * 21 + i.x;
  vec2 r = mix(mix(in_bodyWarp[k], in_bodyWarp[k + 1], f.x), mix(in_bodyWarp[k + 21], in_bodyWarp[k + 22], f.x), f.y);
  if (swapped) r = r.yx;
  return vec2(w.x < 0.0 ? -r.x : r.x, w.y < 0.0 ? -r.y : r.y);
}

vec3 body_geo(vec3 p)      // the body's coordinates -> lon, lat, z; in_bodyE = radius, drawn size of a unit of z, cube or not
{
  vec3 d = p;
  float L = in_bodyE.x;
  if (in_bodyE.z > 0.5)
  {
    vec3 q = abs(p), n, e1, e2;
    if (q.x >= q.y && q.x >= q.z)
    {
      float s = p.x >= 0.0 ? 1.0 : -1.0;
      n = vec3(s, 0.0, 0.0);  e1 = vec3(0.0, s, 0.0);  e2 = vec3(0.0, 0.0, 1.0);
    }
    else if (q.y >= q.z)
    {
      float s = p.y >= 0.0 ? 1.0 : -1.0;
      n = vec3(0.0, s, 0.0);  e1 = vec3(-s, 0.0, 0.0);  e2 = vec3(0.0, 0.0, 1.0);
    }
    else
    {
      float s = p.z >= 0.0 ? 1.0 : -1.0;
      n = vec3(0.0, 0.0, s);  e1 = vec3(0.0, 1.0, 0.0);  e2 = vec3(-s, 0.0, 0.0);
    }
    vec2 w = vec2(dot(p, e1), dot(p, e2)) / max(dot(p, n), 1.0e-9);
    L *= sqrt(1.0 + dot(w, w));
    w = body_warp(w);
    d = n + w.x * e1 + w.y * e2;
  }
  float h = length(d.xy);
  float lon = h > 0.0 ? degrees(atan(d.y, d.x)) : 0.0;
  float lat = (h > 0.0 || d.z != 0.0) ? degrees(atan(d.z, h)) : 0.0;
  return vec3(lon - 360.0 * floor((lon - in_bodyLim.x) / 360.0), lat, (length(p) - L) / in_bodyE.y);
}

bool body_out(vec3 q)
{
  return q.x > in_bodyLim.y || q.y < in_bodyLim.z || q.y > in_bodyLim.w || q.z < in_bodyZ.x || q.z > in_bodyZ.y;
}

float body_val(vec3 f)     // the model at a place of its lattice; in_bodyE.w = the nodes of a whole turn, 0 = not a whole turn
{
  vec3 t = (f + 0.5) / in_bodyN;
  if (in_bodyE.w > 0.0)
  {
    f.x -= in_bodyE.w * floor(f.x / in_bodyE.w);
    t.x = (f.x + 0.5) / in_bodyN.x;
    float past = f.x - (in_bodyN.x - 1.0);
    if (past > 0.0)        // between the last meridian and the first
      return mix(texture3D(in_volume[0], vec3((in_bodyN.x - 0.5) / in_bodyN.x, t.yz)).r,
                 texture3D(in_volume[0], vec3(0.5 / in_bodyN.x, t.yz)).r, clamp(past / (in_bodyE.w - in_bodyN.x + 1.0), 0.0, 1.0));
  }
  return texture3D(in_volume[0], t).r;
}

vec4 computeGradient(in vec3 texPos, in int c, in sampler3D volume, in int index)
{
  vec3 p = texPos * in_bodyA + in_bodyB;
  vec3 f = (texPos == g_dataPos) ? g_body : (body_geo(p) - in_bodyO) * in_bodyS;
  vec3 a = f + 1.0, b = f - 1.0;
  if (in_bodyE.w <= 0.0) { a.x = clamp(a.x, 0.0, in_bodyN.x - 1.0);  b.x = clamp(b.x, 0.0, in_bodyN.x - 1.0); }
  a.yz = clamp(a.yz, vec2(0.0), in_bodyN.yz - 1.0);
  b.yz = clamp(b.yz, vec2(0.0), in_bodyN.yz - 1.0);
  vec3 g = vec3(body_val(vec3(a.x, f.yz)) - body_val(vec3(b.x, f.yz)),
                body_val(vec3(f.x, a.y, f.z)) - body_val(vec3(f.x, b.y, f.z)),
                body_val(vec3(f.xy, a.z)) - body_val(vec3(f.xy, b.z))) / max(a - b, vec3(1.0e-3)) * in_bodyS;
  if (in_bodyE.z < 0.5)    // the sphere: the directions of lon, lat and z are known
  {
    float r2 = max(dot(p, p), 1.0e-12), h2 = max(dot(p.xy, p.xy), 1.0e-9 * r2), hh = sqrt(h2);
    return vec4(degrees(g.x / h2 * vec3(-p.y, p.x, 0.0) + g.y / r2 * vec3(-p.z * p.xy / hh, hh)) + g.z / (in_bodyE.y * sqrt(r2)) * p, -1.0);
  }
  float h = 2.0e-3 * in_bodyE.x;
  vec3 r;
  for (int i = 0; i < 3; ++i)
  {
    vec3 e = vec3(0.0);
    e[i] = h;
    vec3 q = body_geo(p + e) - body_geo(p - e);
    q.x -= 360.0 * floor(q.x / 360.0 + 0.5);
    r[i] = dot(g, q);
  }
  return vec4(r, -1.0);
}
)***";

static void volumeSolidBody(Scene *s, VolumeSlices &v) {
	const double zk = v.globeZ * sceneZScale(s);                        // the drawn size of a unit of z
	const std::vector<double> key = { (double)s->cube, s->globeR, zk, (double)v.limLo[0], (double)v.limHi[0], (double)v.limLo[1], (double)v.limHi[1],
	                                  (double)v.solidImg->GetMTime() };
	if (key == v.solidBody) return;
	v.solidBody = key;
	double o[3], sp[3], b[6], *lim = v.solidLim;
	int n[3];
	v.solidImg->GetOrigin(o);  v.solidImg->GetSpacing(sp);  v.solidImg->GetDimensions(n);  v.solidImg->GetBounds(b);
	for (int i = 0; i < 4; i++) lim[i] = b[i];
	if (!v.ds)
		for (int a = 0; a < 2; a++) {
			int l0, l1;
			volumeLim(v, a, l0, l1);
			vtkDataArray *c = a ? v.rg->GetYCoordinates() : v.rg->GetXCoordinates();
			lim[2 * a] = std::min(c->GetTuple1(l0), c->GetTuple1(l1));  lim[2 * a + 1] = std::max(c->GetTuple1(l0), c->GetTuple1(l1));
		}
	// Nodes that are cell centres leave a wedge open at the date line and a cap at each pole: those are filled (volumeGlobeZ).
	const double gap = 360.0 - (b[1] - b[0]);
	const bool round = std::fabs(gap) <= 1.01 * sp[0];
	if (round && (v.ds || !(v.limLo[0] > 0 || v.limHi[0] >= 0))) lim[1] = lim[0] + 360.0;
	if (lim[2] == b[2] && b[2] + 90.0 <= 1.01 * sp[1]) lim[2] = -90.0;
	if (lim[3] == b[3] && 90.0 - b[3] <= 1.01 * sp[1]) lim[3] = 90.0;

	vtkBoundingBox box;
	const int N = 90;
	for (int j = 0; j <= N; j++)
		for (int i = 0; i <= N; i++)
			for (int k = 4; k < 6; k++) {
				double w[3];
				sceneGeoToWorld(s, lim[0] + (lim[1] - lim[0]) * i / N, lim[2] + (lim[3] - lim[2]) * j / N, b[k] * v.globeZ, w);
				box.AddPoint(w);
			}
	const double L = box.GetMaxLength();
	box.Inflate(1.0e-3 * L);
	double wb[6], bsp[3];
	box.GetBounds(wb);
	float A[3], B[3], O[3], S[3], D[3];
	for (int a = 0; a < 3; a++) {
		const double W = wb[2 * a + 1] - wb[2 * a];
		bsp[a] = W / (n[a] - 1);
		A[a] = (float)(bsp[a] * n[a]);  B[a] = (float)(wb[2 * a] - 0.5 * bsp[a]);      // a node is the MIDDLE of its texel
		O[a] = (float)o[a];  S[a] = (float)(1.0 / sp[a]);  D[a] = (float)n[a];
	}
	vtkNew<vtkImageData> im;                                                 // the model's own values, in the box around the body
	im->SetDimensions(n);
	im->SetOrigin(wb[0], wb[2], wb[4]);
	im->SetSpacing(bsp);
	im->GetPointData()->SetScalars(v.solidImg->GetPointData()->GetScalars());
	auto *m = vtkGPUVolumeRayCastMapper::SafeDownCast(v.solidProp->GetMapper());
	m->SetInputData(im);
	v.solidStep = std::clamp(0.5 * sp[2] * zk, L / 2000.0, L / 800.0);

	float warp[441][2];
	for (int j = 0; j < 21; j++)
		for (int i = 0; i < 21; i++) {
			double p = i / 20.0, q = p * j / 20.0;
			const double u = p, w = q;
			cubeWarpApply(g_cubeWarpInv, u, w, p, q);
			warp[j * 21 + i][0] = (float)p;  warp[j * 21 + i][1] = (float)q;
		}
	const float E[4] = { (float)s->globeR, (float)zk, s->cube ? 1.0f : 0.0f, round ? (float)(360.0 / sp[0]) : 0.0f };
	const float Z[2] = { (float)b[4], (float)b[5] }, M[4] = { (float)lim[0], (float)lim[1], (float)lim[2], (float)lim[3] };
	vtkUniforms *un = v.solidProp->GetShaderProperty()->GetFragmentCustomUniforms();
	un->SetUniform3f("in_bodyA", A);  un->SetUniform3f("in_bodyB", B);  un->SetUniform3f("in_bodyO", O);
	un->SetUniform3f("in_bodyS", S);  un->SetUniform3f("in_bodyN", D);  un->SetUniform4f("in_bodyE", E);
	un->SetUniform4f("in_bodyLim", M);  un->SetUniform2f("in_bodyZ", Z);
	un->SetUniform2fv("in_bodyWarp", 441, warp);
}

// The first place under the cursor where the volume on the body has hidden a third of what is behind it.
static bool volumeSolidPickBody(Scene *s, const VolumeSlices &v, double mx, double my, double w[3]) {
	if (!v.solidProp || !v.solidImg || !v.solidProp->GetVisibility() || v.solidBody.empty() || !(v.globeZ > 0.0)) return false;
	double p[2][3], b[6], o[3], sp[3], t0 = 0.0, t1 = 1.0;
	for (int e = 0; e < 2; e++) {
		double q[4];
		s->ren->SetDisplayPoint(mx, my, (double)e);
		s->ren->DisplayToWorld();
		s->ren->GetWorldPoint(q);
		if (q[3] == 0.0) return false;
		for (int a = 0; a < 3; a++) p[e][a] = q[a] / q[3];
	}
	v.solidProp->GetMapper()->GetBounds(b);
	double len = 0.0;
	for (int a = 0; a < 3; a++) {
		const double d = p[1][a] - p[0][a];
		len += d * d;
		if (std::fabs(d) < 1.0e-12) {
			if (p[0][a] < b[2 * a] || p[0][a] > b[2 * a + 1]) return false;
			continue;
		}
		const double u = (b[2 * a] - p[0][a]) / d, q = (b[2 * a + 1] - p[0][a]) / d;
		t0 = std::max(t0, std::min(u, q));  t1 = std::min(t1, std::max(u, q));
	}
	len = std::sqrt(len);
	if (!(t1 > t0) || !(len > 0.0)) return false;
	int n[3];
	v.solidImg->GetOrigin(o);  v.solidImg->GetSpacing(sp);  v.solidImg->GetDimensions(n);
	const auto *val = static_cast<const unsigned short *>(v.solidImg->GetScalarPointer());
	vtkPiecewiseFunction *op = v.solidProp->GetProperty()->GetScalarOpacity();
	const double unit = v.solidProp->GetProperty()->GetScalarOpacityUnitDistance();
	vtkPlaneCollection *cuts = v.solidProp->GetMapper()->GetClippingPlanes();
	const int steps = 1500;
	const double ds = (t1 - t0) * len / steps, zlo = o[2], zhi = o[2] + (n[2] - 1) * sp[2];
	double seen = 1.0;
	for (int i = 0; i <= steps; i++) {
		const double t = t0 + (t1 - t0) * i / steps;
		double q[3], g[3];
		for (int a = 0; a < 3; a++) q[a] = p[0][a] + t * (p[1][a] - p[0][a]);
		bool cut = false;
		for (int c = 0; cuts && c < cuts->GetNumberOfItems(); c++)
			cut = cut || vtkPlane::SafeDownCast(cuts->GetItemAsObject(c))->EvaluateFunction(q) < 0.0;
		if (cut || !sceneWorldToGeo(s, q, g[0], g[1], g[2])) continue;
		g[2] /= v.globeZ;
		g[0] -= 360.0 * std::floor((g[0] - v.solidLim[0]) / 360.0);
		if (g[0] > v.solidLim[1] || g[1] < v.solidLim[2] || g[1] > v.solidLim[3] || g[2] < zlo || g[2] > zhi) continue;
		size_t at[3];
		for (int a = 0; a < 3; a++) at[a] = (size_t)std::clamp((int)std::lround((g[a] - o[a]) / sp[a]), 0, n[a] - 1);
		seen *= std::pow(1.0 - std::min(op->GetValue(val[(at[2] * n[1] + at[1]) * n[0] + at[0]]), 0.9999), ds / unit);
		if (seen < 0.67) {
			for (int a = 0; a < 3; a++) w[a] = q[a];
			return true;
		}
	}
	return false;
}

// What the layer's actor carries in the true volume view: the volume's box and nothing to see (one triangle without area
// from corner to corner), so the frame, the axes and the camera fit read their bounds where they always do.
static vtkSmartPointer<vtkPolyData> volumeSolidPD(const VolumeSlices &v) {
	double b[6];
	(v.ds ? static_cast<vtkDataSet *>(v.ds) : static_cast<vtkDataSet *>(v.rg))->GetBounds(b);
	if (!v.ds)
		for (int a = 0; a < 2; a++) {
			int l0, l1;
			volumeLim(v, a, l0, l1);
			vtkDataArray *c = a ? v.rg->GetYCoordinates() : v.rg->GetXCoordinates();
			b[2 * a] = std::min(c->GetTuple1(l0), c->GetTuple1(l1));  b[2 * a + 1] = std::max(c->GetTuple1(l0), c->GetTuple1(l1));
		}
	vtkNew<vtkPoints> p;
	p->InsertNextPoint(b[0], b[2], b[4]);
	p->InsertNextPoint(b[1], b[3], b[5]);
	p->InsertNextPoint(b[0], b[2], b[4]);
	vtkNew<vtkCellArray> tri;
	const vtkIdType ids[3] = { 0, 1, 2 };
	tri->InsertNextCell(3, ids);
	vtkNew<vtkFloatArray> val, nrm;
	val->SetName("value");
	nrm->SetName("Normals");
	nrm->SetNumberOfComponents(3);
	for (int i = 0; i < 3; i++) { val->InsertNextValue((float)v.vmin);  nrm->InsertNextTuple3(0.0, 0.0, 1.0); }
	auto pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(p);
	pd->SetPolys(tri);
	pd->GetPointData()->SetScalars(val);
	pd->GetPointData()->SetNormals(nrm);
	volumeGlobeZ(v, false, pd);
	return pd;
}

// Every frame (hhPlace, the renderer's StartEvent): each layer in the true volume view has its ray cast prop, which follows
// the layer's own actor -- shown or not, scale, opacity, Swipe's cut -- its colours and its light. The prop of a layer that
// left the view, or the window, is taken out.
static QElapsedTimer g_volumeWheel;       // since the last turn of the mouse wheel over a view with a volume (hhDrag)
static void volumeSolidSync(Scene *s) {
	vtkVolumeCollection *all = s->ren->GetVolumes();
	for (int i = all->GetNumberOfItems() - 1; i >= 0; i--) {
		auto *p = vtkVolume::SafeDownCast(all->GetItemAsObject(i));
		bool used = false;
		for (auto &ex : s->extras) used = used || (ex.vol && ex.vol->solid && ex.vol->solidProp.Get() == p);
		if (p && !used) s->ren->RemoveViewProp(p);
	}
	for (auto &ex : s->extras) {
		if (!ex.vol || !ex.actor) continue;
		VolumeSlices &v = *ex.vol;
		if (!v.solid || !v.solidImg) { v.solidProp = nullptr;  continue; }
		if (v.solidProp && (v.onGlobe == v.solidBody.empty() || (v.onGlobe && !(v.globeZ > 0.0)))) {
			s->ren->RemoveViewProp(v.solidProp);                     // to the globe or back: another mapper
			v.solidProp = nullptr;
		}
		if (v.onGlobe && !(v.globeZ > 0.0)) continue;
		if (!v.solidProp) {
			v.solidProp = vtkSmartPointer<vtkVolume>::New();
			v.solidBody.clear();
			if (v.onGlobe) {
				vtkNew<vtkGPUVolumeRayCastMapper> m;
				m->AutoAdjustSampleDistancesOff();                   // the step is volumeSolidBody's
				m->UseJitteringOn();
				v.solidProp->SetMapper(m);
				vtkShaderProperty *sh = v.solidProp->GetShaderProperty();
				sh->AddFragmentShaderReplacement("//VTK::ComputeGradient::Dec", true, kSolidBodyGLSL, false);
				sh->AddFragmentShaderReplacement("//VTK::BinaryMask::Impl", true,
					"vec3 body_p = g_dataPos * in_bodyA + in_bodyB;\n"
					"    if (in_bodyE.z < 0.5)\n    {\n      float body_z = (length(body_p) - in_bodyE.x) / in_bodyE.y;\n"
					"      g_skip = g_skip || body_z < in_bodyZ.x || body_z > in_bodyZ.y;\n    }\n"
					"    if (!g_skip)\n    {\n      vec3 body_q = body_geo(body_p);\n"
					"      g_skip = body_out(body_q);\n      g_body = (body_q - in_bodyO) * in_bodyS;\n    }\n    //VTK::BinaryMask::Impl", false);
				sh->AddFragmentShaderReplacement("texture3D(in_volume[0], g_dataPos)", false, "vec4(body_val(g_body))", true);
			}
			else {
				vtkNew<vtkSmartVolumeMapper> m;
				m->InteractiveAdjustSampleDistancesOff();            // the step along a ray is measured in the drawn units, not the data's
				m->AutoAdjustSampleDistancesOn();
				m->UseJitteringOn();                                 // no wood-grain bands
				v.solidProp->SetMapper(m);
			}
			v.solidProp->PickableOff();
			v.solidProp->GetProperty()->SetInterpolationTypeToLinear();
			v.solidKey.clear();
			s->ren->AddVolume(v.solidProp);
		}
		auto *m = vtkVolumeMapper::SafeDownCast(v.solidProp->GetMapper());
		if (v.onGlobe) volumeSolidBody(s, v);
		else if (m->GetInput() != v.solidImg.Get()) m->SetInputData(v.solidImg);
		double sc[3], b[6], ib[6];
		ex.actor->GetScale(sc);
		sc[2] *= v.hk;
		if (v.onGlobe) sc[0] = sc[1] = sc[2] = 1.0;                  // made in the body's own coordinates
		v.solidProp->SetScale(sc);
		v.solidProp->SetPosition(ex.actor->GetPosition());
		v.solidProp->SetVisibility(ex.actor->GetVisibility());
		vtkPlaneCollection *cuts = ex.actor->GetMapper()->GetClippingPlanes();
		vtkNew<vtkPlaneCollection> own;
		if (v.onGlobe && cuts) {                                     // every cut but the one that hides the far side: this is seen through
			for (int i = 0; i < cuts->GetNumberOfItems(); i++)
				if (cuts->GetItemAsObject(i) != s->globeClip.Get()) own->AddItem(vtkPlane::SafeDownCast(cuts->GetItemAsObject(i)));
			cuts = own->GetNumberOfItems() ? own.Get() : nullptr;
		}
		m->SetClippingPlanes(cuts);
		ex.actor->GetMapper()->GetBounds(b);                         // the display limits, as the box was given them
		m->vtkVolumeMapper::GetBounds(ib);
		m->SetCroppingRegionPlanes(b[0], b[1], b[2], b[3], ib[4], ib[5]);
		m->SetCroppingRegionFlagsToSubVolume();
		m->SetCropping(!v.onGlobe && (v.limLo[0] > 0 || v.limLo[1] > 0 || v.limHi[0] >= 0 || v.limHi[1] >= 0));

		const LayerShade &lk = ex.look;
		const bool lit = !lk.noShade && (lk.useHillshade || lookBakesPBR(lk, true) || !ex.shadeIn.inten.empty());
		const bool shade = lit || s->ssao;                           // the occlusion pass asks every volume for normals
		// Values at `solidHi` are solid after one 256th of the drawn volume, at density 50.
		const double unit = (std::fabs((ib[1] - ib[0]) * sc[0]) + std::fabs((ib[3] - ib[2]) * sc[1]) + std::fabs((ib[5] - ib[4]) * sc[2]))
		                  / 768.0 * std::pow(10.0, (50 - v.solidDensity) / 25.0);
		const std::vector<double> key = { (double)ex.lut->GetMTime(), v.solidLo, v.solidHi, unit, lk.opacity, (double)lit, (double)shade,
		                                  v.vmin, v.vmax, v.solidR[0], v.solidR[1] };
		// ON THE GLOBE a frame is heavy for the graphics card. While the mouse is moving the view or a slider the volume is
		// drawn at a third of the resolution with twice the step, and once in full when that has stopped.
		if (v.onGlobe) {
			vtkCamera *cam = s->ren->GetActiveCamera();
			std::vector<double> now = key;
			now.insert(now.end(), cam->GetPosition(), cam->GetPosition() + 3);
			now.insert(now.end(), cam->GetFocalPoint(), cam->GetFocalPoint() + 3);
			now.insert(now.end(), cam->GetViewUp(), cam->GetViewUp() + 3);
			now.push_back(cam->GetParallelScale());
			now.push_back(cam->GetViewAngle());
			if (now != v.solidView) { v.solidView = now;  v.solidMoved.start(); }
			const bool mouse = QGuiApplication::mouseButtons() != Qt::NoButton || (g_volumeWheel.isValid() && g_volumeWheel.elapsed() < 400);
			const bool rough = mouse && v.solidMoved.elapsed() < 250;
			auto *g = vtkGPUVolumeRayCastMapper::SafeDownCast(m);
			g->SetSampleDistance((float)(rough ? 2.0 * v.solidStep : v.solidStep));
			g->SetImageSampleDistance(rough && !s->ssao ? 3.0f : 1.0f);      // the occlusion pass needs every pixel
			if (rough && s->widget) {
				QTimer *still = s->widget->findChild<QTimer *>("volumeSolidStill");
				if (!still) {
					still = new QTimer(s->widget);
					still->setObjectName("volumeSolidStill");
					still->setSingleShot(true);
					still->setInterval(300);
					QObject::connect(still, &QTimer::timeout, s->widget, [s]() {
						if (sceneAlive(s) && s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
					});
				}
				still->start();
			}
		}
		if (key == v.solidKey) continue;
		v.solidKey = key;
		auto code = [&](double q) { return kSolidC0 + std::clamp((q - v.solidR[0]) / (v.solidR[1] - v.solidR[0]), 0.0, 1.0) * (65535.0 - kSolidC0); };
		std::vector<double> cz, crgb;
		const double k0 = code(v.vmin), k1 = std::max(code(v.vmax), k0 + kSolidGap);
		const int nc = std::clamp((int)((k1 - k0) / kSolidGap), 1, 255);
		for (int i = 0; i <= nc; i++) {
			const double c = k0 + (k1 - k0) * i / nc;
			double rgb[3];
			ex.lut->GetColor(v.solidR[0] + (v.solidR[1] - v.solidR[0]) * (c - kSolidC0) / (65535.0 - kSolidC0), rgb);
			cz.push_back(c);
			crgb.insert(crgb.end(), rgb, rgb + 3);
		}
		vtkSmartPointer<vtkColorTransferFunction> col = makeGridCTF(s, cz.data(), crgb.data(), (int)cz.size());
		// Transparent at `solidLo`, solid at `solidHi`; the two may cross, and then it is the LOW values that are solid.
		vtkNew<vtkPiecewiseFunction> op;
		const double c0 = code(v.solidLo), c1 = code(v.solidHi);
		const double left = c0 <= c1 ? 0.0 : lk.opacity, right = c0 <= c1 ? lk.opacity : 0.0;
		const double p = std::clamp(std::min(c0, c1), kSolidC0 + kSolidGap, 65535.0 - 2.0 * kSolidGap);
		const double q = std::clamp(std::max(c0, c1), p + kSolidGap, 65535.0 - kSolidGap);
		op->AddPoint(0.0, 0.0);                                      // no data
		op->AddPoint(kSolidC0, left);
		op->AddPoint(p, left);
		op->AddPoint(q, right);
		op->AddPoint(65535.0, right);
		vtkVolumeProperty *pr = v.solidProp->GetProperty();
		pr->SetColor(col);
		pr->SetScalarOpacity(op);
		pr->SetScalarOpacityUnitDistance(unit);
		pr->SetShade(shade ? 1 : 0);
		pr->SetAmbient(lit ? 0.3 : 1.0);
		pr->SetDiffuse(lit ? 0.7 : 0.0);
		pr->SetSpecular(lit ? 0.2 : 0.0);
		pr->SetSpecularPower(20.0);
	}
}

// ── THE CUBE'S HEIGHT HANDLE ────────────────────────────────────────────────────────────────────────
// A cone standing on the TOP of the cube's Z axis (the box edge the Z numbers are drawn on) that sets the
// active volume's HEIGHT (VolumeSlices::hk: the vertical sections, the block and the height the horizontal slice stands at;
// the slice stays flat). It replaces the "Height x" box the slices dialog used to carry: dragging the cone up
// makes the cube taller, down makes it shorter, and the cone rides the top of the axis as it moves.
// (On the globe there is no axes box: the cone stands on the visible disk, left of the view's gizmo.)
// It is a NEW object with its own actors and its own mouse observer --
// the gizmo's callbacks are not touched; this observer runs ahead of the gizmo's (priority 11 against its
// 10) and takes an event ONLY when the press is on this cone, so everywhere else the gizmo gets the mouse
// exactly as before. Shown while the active layer is a volume that is on screen and the view is not the
// flat 2-D map (there is no height to change on a map).
namespace {
constexpr double kHhGlobeLift = 1.4; // on the globe only: how high above the disk the cone floats, in handle-local units
constexpr double kHhCone0 = 0.165;   // cone height, in handle-local units (the gizmo's own cone size)
constexpr double kHhConeR = 0.0705;  // cone base radius
constexpr double kHhGlobeSide = -1.15; // on the globe only: how far LEFT of the view's centre, clear of the gizmo
constexpr double kHhMin   = 0.01, kHhMax = 1000.0;     // what the old box allowed

struct VolHeightHandle {
	Scene *s = nullptr;
	vtkSmartPointer<vtkConeSource> coneSrc;
	vtkSmartPointer<vtkActor> cone;
	vtkSmartPointer<vtkBillboardTextActor3D> label;
	vtkSmartPointer<vtkCallbackCommand> placeCmd, dragCmd;
	unsigned long placeTag = 0, dragTags[3] = { 0, 0, 0 };
	bool shown = false, grab = false;
	int startY = 0;
	double startHk = 1.0;
	// the frame it was last placed in (world): where the cone's base stands, the vertical, the screen-right,
	// the unit length -- and the offsets of the base from the foot (zero on a flat/3-D view: the foot IS the
	// top of the Z axis)
	double foot[3] = { 0, 0, 0 }, up[3] = { 0, 0, 1 }, right[3] = { 1, 0, 0 }, scale = 1.0;
	double lift = 0.0, side = 0.0;
};

QHash<Scene *, VolHeightHandle *> &volHeightHandles() {
	static QHash<Scene *, VolHeightHandle *> reg;
	return reg;
}

// The volume the handle drives: the ACTIVE layer, when it is a volume that is on screen -- the same resolver
// the colour bar, the Z axis and the readout answer from.
ExtraObj *hhTarget(Scene *s) {
	const ActiveGrid ag = resolveActiveGrid(s);
	if (!ag.valid || ag.tag < 0) return nullptr;
	ExtraObj *e = volumeExtra(s, ag.tag);
	return (e && e->vol && e->actor && e->actor->GetVisibility()) ? e : nullptr;
}

// A point `u` up the handle's vertical and `side` along screen-right from its foot, in world coordinates.
void hhPoint(const VolHeightHandle &h, double u, double side, double out[3]) {
	for (int i = 0; i < 3; ++i) out[i] = h.foot[i] + h.scale * (u * h.up[i] + side * h.right[i]);
}

// StartEvent on the renderer: show or hide, then stand the handle in the view at a fixed screen size
// (the same fraction of the viewport height the gizmo uses) and stretch the cone with the factor.
void hhPlace(vtkObject *caller, unsigned long, void *clientData, void *) {
	VolHeightHandle *h = static_cast<VolHeightHandle *>(clientData);
	vtkRenderer *ren = vtkRenderer::SafeDownCast(caller);
	if (!h || !sceneAlive(h->s) || !ren || !ren->GetActiveCamera()) return;
	Scene *s = h->s;
	volumeSolidSync(s);
	ExtraObj *t = hhTarget(s);
	h->shown = t && !s->flat2d && !s->globe;                // no height to set on the flat map, and the globe has no Z axis to stand it on
	for (vtkProp *p : { (vtkProp *)h->cone.Get(), (vtkProp *)h->label.Get() })
		if (p) p->SetVisibility(h->shown ? 1 : 0);
	if (!h->shown) return;

	vtkCamera *cam = ren->GetActiveCamera();
	double foc[3], pos[3];
	cam->GetFocalPoint(foc);  cam->GetPosition(pos);
	for (int i = 0; i < 3; ++i) { h->foot[i] = foc[i];  h->up[i] = (i == 2) ? 1.0 : 0.0; }
	h->lift = 0.0;  h->side = 0.0;
	if (s->globe) {                                        // on the planet: up is the radial direction, the cone stands on the visible disk
		double u[3] = { pos[0], pos[1], pos[2] };
		if (normalize3(u)) for (int i = 0; i < 3; ++i) { h->up[i] = u[i];  h->foot[i] = u[i] * s->globeR; }
		h->lift = kHhGlobeLift;  h->side = kHhGlobeSide;
	}
	else {
		// THE TOP OF THE Z AXIS: the volume's own axes box, drawn exactly as rebuildAxesFor draws it, and on it the
		// vertical edge the Z numbers stand on -- the one nearest the camera -- at its top.
		double bx[6];
		axesScaledBox(s, t->ax, bx);
		pinAxesZ(s, t->ax, bx);
		const double zmid = 0.5 * (bx[4] + bx[5]);
		double zx = bx[0], zy = bx[2], best = 1e300;
		for (double cx : { bx[0], bx[1] })
			for (double cy : { bx[2], bx[3] }) {
				const double dd = (cx - pos[0]) * (cx - pos[0]) + (cy - pos[1]) * (cy - pos[1]) + (zmid - pos[2]) * (zmid - pos[2]);
				if (dd < best) { best = dd;  zx = cx;  zy = cy; }
			}
		h->foot[0] = zx;  h->foot[1] = zy;  h->foot[2] = bx[5];
	}
	const double vph = cam->GetParallelProjection() ? 2.0 * cam->GetParallelScale()
	                 : 2.0 * cam->GetDistance() * std::tan(cam->GetViewAngle() * 0.5 * vtkMath::Pi() / 180.0);
	h->scale = std::max(1e-6, 0.16 * vph);
	const double vpn[3] = { pos[0] - foc[0], pos[1] - foc[1], pos[2] - foc[2] };
	const double upw[3] = { 0, 0, 1 };
	double r[3];
	cross3(upw, vpn, r);
	if (normalize3(r)) for (int i = 0; i < 3; ++i) h->right[i] = r[i];

	double c[3], tip[3];
	hhPoint(*h, h->lift + 0.5 * kHhCone0, h->side, c);
	hhPoint(*h, h->lift + kHhCone0 + 0.2, h->side, tip);
	h->coneSrc->SetHeight(kHhCone0 * h->scale);
	h->coneSrc->SetRadius(kHhConeR * h->scale);
	h->coneSrc->SetDirection(h->up[0], h->up[1], h->up[2]);
	h->coneSrc->SetCenter(c);
	h->label->SetPosition(tip);
	char buf[64];
	std::snprintf(buf, sizeof(buf), "height x %.2f", t->vol->hk);
	h->label->SetInput(buf);
}

// Press / move / release on the interactor, ahead of the gizmo's own observer.
void hhDrag(vtkObject *caller, unsigned long eid, void *clientData, void *) {
	VolHeightHandle *h = static_cast<VolHeightHandle *>(clientData);
	vtkRenderWindowInteractor *rwi = vtkRenderWindowInteractor::SafeDownCast(caller);
	if (!h || !rwi || !sceneAlive(h->s)) return;
	Scene *s = h->s;
	if (eid == vtkCommand::MouseWheelForwardEvent || eid == vtkCommand::MouseWheelBackwardEvent) {
		g_volumeWheel.start();                          // only noted: the zoom is the view's
		h->dragCmd->SetAbortFlagOnExecute(0);
		return;
	}
	bool handled = false;
	const int x = rwi->GetEventPosition()[0], y = rwi->GetEventPosition()[1];
	if (!h->grab && !renIsPoked(rwi, s->ren, x, y)) { h->dragCmd->SetAbortFlagOnExecute(0); return; }
	if (eid == vtkCommand::LeftButtonPressEvent) {
		ExtraObj *t = h->shown ? hhTarget(s) : nullptr;
		const bool busy = s->polyDragVert >= 0 || s->textDrag >= 0 || s->barDragging || s->mecaDrag >= 0 || s->symLayerDrag >= 0 ||
		                  (s->polyMode && (s->polyDrawing || s->polyShape == Scene::SH_Text));
		if (t && !busy && !rwi->GetControlKey()) {
			double q[3], baseC[2], apexC[2], edgeC[2];
			hhPoint(*h, h->lift, h->side, q);                        worldToDisplay(s->ren, q[0], q[1], q[2], baseC);
			hhPoint(*h, h->lift + kHhCone0, h->side, q);             worldToDisplay(s->ren, q[0], q[1], q[2], apexC);
			hhPoint(*h, h->lift, h->side + kHhConeR, q);             worldToDisplay(s->ren, q[0], q[1], q[2], edgeC);
			const double rBase = std::sqrt(dist2(baseC, edgeC[0], edgeC[1]));
			if (distToSeg(x, y, baseC, apexC) <= std::max(rBase * 1.6, 12.0)) {
				h->grab = true;  h->startY = y;  h->startHk = t->vol->hk;
				s->widget->renderWindow()->SetDesiredUpdateRate(15.0);
				handled = true;
			}
		}
	}
	else if (eid == vtkCommand::MouseMoveEvent) {
		if (h->grab) {
			ExtraObj *t = hhTarget(s);
			if (t) {
				const double dy = static_cast<double>(y - h->startY);       // up the screen = taller
				t->vol->hk = std::clamp(h->startHk * std::exp(0.01 * dy), kHhMin, kHhMax);
				volumeRefresh(s, *t);
				applyVE(s);                                                  // the axes box and everything standing on the layer follow
				s->widget->renderWindow()->Render();
			}
			handled = true;
		}
	}
	else if (eid == vtkCommand::LeftButtonReleaseEvent) {
		if (h->grab) {
			h->grab = false;  handled = true;
			s->widget->renderWindow()->SetDesiredUpdateRate(0.0001);
			s->widget->renderWindow()->Render();
		}
	}
	h->dragCmd->SetAbortFlagOnExecute(handled ? 1 : 0);
}
}   // namespace

// Stand the handle in the window (once per window; every volume added to it shares it).
static void volHeightEnsure(Scene *s) {
	if (!sceneAlive(s) || !s->ren || !s->widget || !s->widget->interactor() || volHeightHandles().contains(s)) return;
	auto *h = new VolHeightHandle();
	h->s = s;
	h->coneSrc = vtkSmartPointer<vtkConeSource>::New();
	h->coneSrc->SetResolution(24);
	auto mk = [](vtkPolyDataAlgorithm *src, double r, double g, double b) {
		vtkNew<vtkPolyDataMapper> m;
		m->SetInputConnection(src->GetOutputPort());
		vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();
		m->SetRelativeCoincidentTopologyPolygonOffsetParameters(0.0, -66000.0);     // on top of the volume, as the gizmo is
		m->SetRelativeCoincidentTopologyLineOffsetParameters(0.0, -66000.0);
		vtkSmartPointer<vtkActor> a = vtkSmartPointer<vtkActor>::New();
		a->SetMapper(m);
		a->GetProperty()->SetColor(r, g, b);
		a->GetProperty()->LightingOff();
		return a;
	};
	h->cone = mk(h->coneSrc, 0.2, 0.75, 1.0);                                       // cyan: not the gizmo's amber
	h->cone->PickableOff();
	h->label = vtkSmartPointer<vtkBillboardTextActor3D>::New();
	h->label->GetTextProperty()->SetColor(1, 1, 1);
	h->label->GetTextProperty()->SetFontSize(10);
	h->label->GetTextProperty()->SetJustificationToCentered();
	h->label->GetTextProperty()->SetBackgroundColor(0.05, 0.1, 0.2);               // readable over a white slice too
	h->label->GetTextProperty()->SetBackgroundOpacity(0.7);
	h->label->ForceOpaqueOn();
	h->cone->SetVisibility(0);  h->label->SetVisibility(0);
	vtkRenderer *ren = s->ren;
	vtkRenderer *tren = s->axesRen ? s->axesRen.Get() : ren;                         // text in the overlay renderer: white at every tilt
	ren->AddViewProp(h->cone);
	tren->AddViewProp(h->label);
	h->placeCmd = vtkSmartPointer<vtkCallbackCommand>::New();
	h->placeCmd->SetCallback(hhPlace);  h->placeCmd->SetClientData(h);
	h->placeTag = ren->AddObserver(vtkCommand::StartEvent, h->placeCmd);
	h->dragCmd = vtkSmartPointer<vtkCallbackCommand>::New();
	h->dragCmd->SetCallback(hhDrag);  h->dragCmd->SetClientData(h);
	vtkRenderWindowInteractor *rwi = s->widget->interactor();
	h->dragTags[0] = rwi->AddObserver(vtkCommand::LeftButtonPressEvent, h->dragCmd, 11.0);
	h->dragTags[1] = rwi->AddObserver(vtkCommand::MouseMoveEvent, h->dragCmd, 11.0);
	h->dragTags[2] = rwi->AddObserver(vtkCommand::LeftButtonReleaseEvent, h->dragCmd, 11.0);
	rwi->AddObserver(vtkCommand::MouseWheelForwardEvent, h->dragCmd, 13.0);      // ahead of whoever takes the wheel
	rwi->AddObserver(vtkCommand::MouseWheelBackwardEvent, h->dragCmd, 13.0);
	volHeightHandles().insert(s, h);
	// The window going away takes the handle's record with it (its VTK objects die with the renderer).
	if (s->win) QObject::connect(s->win, &QObject::destroyed, [s]() {
		VolHeightHandle *hh = volHeightHandles().take(s);
		delete hh;
	});
}

// ── THE DISPLAY LIMITS' MARKERS ─────────────────────────────────────────────────────────────────────
// Four small markers, one at each END of the two horizontal axes of the active volume's axes box (the X edge and
// the Y edge nearest the camera). Dragging one along its edge sets how much of the volume is displayed on that axis
// (VolumeSlices::limLo/limHi): the planes, the block and the cut-away are drawn only inside the limits, and the
// Volume slices dialog's sliders stay inside them. The markers stand where the limits are, so dragging one back to
// the end of its edge restores the whole axis. Each carries its coordinate. A new object with its own actors and
// its own mouse observer (priority 11, like the height handle): it takes an event ONLY when the press is on a
// marker. Shown on the 3-D view of a lattice volume (not on the globe, not on the flat map, not for a cut dataset).
static void volumeLimitDialogSync(Scene *s, ExtraObj &ex);       // below: the dialog's sliders follow the limits
namespace {
struct VolLimit {
	Scene *s = nullptr;
	vtkSmartPointer<vtkSphereSource> src[4];
	vtkSmartPointer<vtkActor> act[4];
	vtkSmartPointer<vtkBillboardTextActor3D> lab[4];
	vtkSmartPointer<vtkCallbackCommand> placeCmd, dragCmd;
	unsigned long placeTag = 0, dragTags[3] = { 0, 0, 0 };
	bool shown = false;
	int grab = -1;                                    // the marker being dragged: 2 * axis + end
	double pos[4][3] = {};                            // where each marker stands (world)
	double edge[2][2][3] = {};                        // per axis: the full edge's two ends (world)
};
QHash<Scene *, VolLimit *> &volLimits() {
	static QHash<Scene *, VolLimit *> reg;
	return reg;
}

ExtraObj *vlTarget(Scene *s) {
	ExtraObj *e = hhTarget(s);
	return (e && e->vol && !e->vol->ds && !s->globe && !s->flat2d) ? e : nullptr;
}

void vlPlace(vtkObject *caller, unsigned long, void *clientData, void *) {
	VolLimit *h = static_cast<VolLimit *>(clientData);
	vtkRenderer *ren = vtkRenderer::SafeDownCast(caller);
	if (!h || !sceneAlive(h->s) || !ren || !ren->GetActiveCamera()) return;
	Scene *s = h->s;
	ExtraObj *t = vlTarget(s);
	h->shown = t != nullptr;
	for (int m = 0; m < 4; ++m) {
		h->act[m]->SetVisibility(h->shown ? 1 : 0);
		h->lab[m]->SetVisibility(h->shown ? 1 : 0);
	}
	if (!h->shown) return;
	vtkCamera *cam = ren->GetActiveCamera();
	double pos[3];
	cam->GetPosition(pos);
	double bx[6];
	axesScaledBox(s, t->ax, bx);
	pinAxesZ(s, t->ax, bx);
	double nx = bx[0], ny = bx[2], best = 1e300;                    // the corner nearest the camera, in the ground plane
	for (double cx : { bx[0], bx[1] })
		for (double cy : { bx[2], bx[3] }) {
			const double dd = (cx - pos[0]) * (cx - pos[0]) + (cy - pos[1]) * (cy - pos[1]);
			if (dd < best) { best = dd;  nx = cx;  ny = cy; }
		}
	const double zb = bx[4];
	const double e0[2][3] = { { bx[0], ny, zb }, { nx, bx[2], zb } };
	const double e1[2][3] = { { bx[1], ny, zb }, { nx, bx[3], zb } };
	const VolumeSlices &v = *t->vol;
	const double vph = cam->GetParallelProjection() ? 2.0 * cam->GetParallelScale()
	                 : 2.0 * cam->GetDistance() * std::tan(cam->GetViewAngle() * 0.5 * vtkMath::Pi() / 180.0);
	for (int a = 0; a < 2; ++a) {
		vtkDataArray *c = a == 0 ? v.rg->GetXCoordinates() : v.rg->GetYCoordinates();
		const double c0 = c->GetTuple1(0), c1 = c->GetTuple1(v.n[a] - 1);
		int lo, hi;
		volumeLim(v, a, lo, hi);
		for (int e = 0; e < 2; ++e) {
			const int m = 2 * a + e;
			const double cv = c->GetTuple1(e ? hi : lo);
			const double u = c1 != c0 ? (cv - c0) / (c1 - c0) : 0.0;
			for (int i = 0; i < 3; ++i) { h->edge[a][e][i] = e ? e1[a][i] : e0[a][i];  h->pos[m][i] = e0[a][i] + u * (e1[a][i] - e0[a][i]); }
			h->src[m]->SetCenter(h->pos[m]);
			h->src[m]->SetRadius(0.014 * vph);
			char buf[48];
			std::snprintf(buf, sizeof(buf), "%.4g%s", cv, t->geog ? "\xC2\xB0" : "");
			h->lab[m]->SetInput(buf);
			h->lab[m]->SetPosition(h->pos[m]);
		}
	}
}

void vlDrag(vtkObject *caller, unsigned long eid, void *clientData, void *) {
	VolLimit *h = static_cast<VolLimit *>(clientData);
	vtkRenderWindowInteractor *rwi = vtkRenderWindowInteractor::SafeDownCast(caller);
	if (!h || !rwi || !sceneAlive(h->s)) return;
	Scene *s = h->s;
	bool handled = false;
	const int x = rwi->GetEventPosition()[0], y = rwi->GetEventPosition()[1];
	if (h->grab < 0 && !renIsPoked(rwi, s->ren, x, y)) { h->dragCmd->SetAbortFlagOnExecute(0); return; }
	if (eid == vtkCommand::LeftButtonPressEvent) {
		ExtraObj *t = h->shown ? vlTarget(s) : nullptr;
		const bool busy = s->polyDragVert >= 0 || s->textDrag >= 0 || s->barDragging || s->mecaDrag >= 0 || s->symLayerDrag >= 0 ||
		                  (s->polyMode && (s->polyDrawing || s->polyShape == Scene::SH_Text));
		if (t && !busy && !rwi->GetControlKey()) {
			double bestD = 14.0 * 14.0;
			for (int m = 0; m < 4; ++m) {
				double d2[2];
				worldToDisplay(s->ren, h->pos[m][0], h->pos[m][1], h->pos[m][2], d2);
				const double dd = dist2(d2, x, y);
				if (dd < bestD) { bestD = dd;  h->grab = m; }
			}
			if (h->grab >= 0) { s->widget->renderWindow()->SetDesiredUpdateRate(15.0);  handled = true; }
		}
	}
	else if (eid == vtkCommand::MouseMoveEvent) {
		if (h->grab >= 0) {
			ExtraObj *t = vlTarget(s);
			if (t) {
				VolumeSlices &v = *t->vol;
				const int a = h->grab / 2, e = h->grab % 2;
				double p0[2], p1[2];
				worldToDisplay(s->ren, h->edge[a][0][0], h->edge[a][0][1], h->edge[a][0][2], p0);
				worldToDisplay(s->ren, h->edge[a][1][0], h->edge[a][1][1], h->edge[a][1][2], p1);
				const double dx = p1[0] - p0[0], dy = p1[1] - p0[1], ll = dx * dx + dy * dy;
				if (ll > 1.0) {
					const double u = std::clamp(((x - p0[0]) * dx + (y - p0[1]) * dy) / ll, 0.0, 1.0);
					vtkDataArray *c = a == 0 ? v.rg->GetXCoordinates() : v.rg->GetYCoordinates();
					const int n = v.n[a];
					const double c0 = c->GetTuple1(0), c1 = c->GetTuple1(n - 1), want = c0 + u * (c1 - c0);
					int idx = 0;
					double bd = 1e300;
					for (int i = 0; i < n; ++i) {
						const double d = std::fabs(c->GetTuple1(i) - want);
						if (d < bd) { bd = d;  idx = i; }
					}
					int lo, hi;
					volumeLim(v, a, lo, hi);
					if (e == 0) lo = std::min(idx, hi - 1);
					else        hi = std::max(idx, lo + 1);
					lo = std::clamp(lo, 0, n - 2);  hi = std::clamp(hi, lo + 1, n - 1);
					v.limLo[a] = lo;
					v.limHi[a] = (hi == n - 1) ? -1 : hi;
					v.at[a] = std::clamp(v.at[a], lo, hi);
					volumeRefresh(s, *t);
					volumeLimitDialogSync(s, *t);
					s->widget->renderWindow()->Render();
				}
			}
			handled = true;
		}
	}
	else if (eid == vtkCommand::LeftButtonReleaseEvent) {
		if (h->grab >= 0) {
			h->grab = -1;  handled = true;
			s->widget->renderWindow()->SetDesiredUpdateRate(0.0001);
			s->widget->renderWindow()->Render();
		}
	}
	h->dragCmd->SetAbortFlagOnExecute(handled ? 1 : 0);
}
}   // namespace

static void volLimitEnsure(Scene *s) {
	if (!sceneAlive(s) || !s->ren || !s->widget || !s->widget->interactor() || volLimits().contains(s)) return;
	auto *h = new VolLimit();
	h->s = s;
	vtkRenderer *ren = s->ren;
	vtkRenderer *tren = s->axesRen ? s->axesRen.Get() : ren;
	for (int m = 0; m < 4; ++m) {
		h->src[m] = vtkSmartPointer<vtkSphereSource>::New();
		h->src[m]->SetThetaResolution(20);  h->src[m]->SetPhiResolution(14);
		vtkNew<vtkPolyDataMapper> mp;
		mp->SetInputConnection(h->src[m]->GetOutputPort());
		vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();
		mp->SetRelativeCoincidentTopologyPolygonOffsetParameters(0.0, -66000.0);
		h->act[m] = vtkSmartPointer<vtkActor>::New();
		h->act[m]->SetMapper(mp);
		h->act[m]->GetProperty()->SetColor(1.0, 0.35, 0.8);             // magenta: not the gizmo's amber nor the height cone's cyan
		h->act[m]->GetProperty()->LightingOff();
		h->act[m]->PickableOff();
		h->act[m]->SetVisibility(0);
		ren->AddViewProp(h->act[m]);
		h->lab[m] = vtkSmartPointer<vtkBillboardTextActor3D>::New();
		h->lab[m]->GetTextProperty()->SetColor(1, 1, 1);
		h->lab[m]->GetTextProperty()->SetFontSize(10);
		h->lab[m]->GetTextProperty()->SetJustificationToCentered();
		h->lab[m]->GetTextProperty()->SetBackgroundColor(0.25, 0.05, 0.2);
		h->lab[m]->GetTextProperty()->SetBackgroundOpacity(0.7);
		h->lab[m]->SetDisplayOffset(0, 16);
		h->lab[m]->ForceOpaqueOn();
		h->lab[m]->SetVisibility(0);
		tren->AddViewProp(h->lab[m]);
	}
	h->placeCmd = vtkSmartPointer<vtkCallbackCommand>::New();
	h->placeCmd->SetCallback(vlPlace);  h->placeCmd->SetClientData(h);
	h->placeTag = ren->AddObserver(vtkCommand::StartEvent, h->placeCmd);
	h->dragCmd = vtkSmartPointer<vtkCallbackCommand>::New();
	h->dragCmd->SetCallback(vlDrag);  h->dragCmd->SetClientData(h);
	vtkRenderWindowInteractor *rwi = s->widget->interactor();
	h->dragTags[0] = rwi->AddObserver(vtkCommand::LeftButtonPressEvent, h->dragCmd, 11.5);
	h->dragTags[1] = rwi->AddObserver(vtkCommand::MouseMoveEvent, h->dragCmd, 11.5);
	h->dragTags[2] = rwi->AddObserver(vtkCommand::LeftButtonReleaseEvent, h->dragCmd, 11.5);
	volLimits().insert(s, h);
	if (s->win) QObject::connect(s->win, &QObject::destroyed, [s]() { delete volLimits().take(s); });
}

// ── THE POLAR SECTION PANEL ─────────────────────────────────────────────────────────────────────────
// One vertical slice of an EARTH MODEL (the longitude or the latitude slice) drawn as the wedge of the globe
// it is -- the surface on the outer arc, the core-mantle boundary on the inner one -- in a PANEL OF ITS OWN on
// the right of the volume's window. The panel is a separate renderer with its own camera, its own light-grey
// ground, its own POLAR axes (the depth in km along the left edge, the coordinate along the section on the outer
// arc) and its own colour scale. Nothing of the 3-D / globe view enters it and nothing of it enters that view:
// the two never share a camera, an axis or a coordinate (while the panel is open the 3-D view simply narrows to
// the left half of the window). The Volume slices dialog drives it live: every slider move re-cuts the slice
// (volumeRefresh -> polarPanelSync). Built straight from the volume's own values, so there is no second copy of
// the data and no round trip through Julia. The same technique, a second renderer in the window, as the Fault
// plane demo's inset (68_faultdemo.cpp); this observer takes the mouse only inside the panel.
static void polarPanelSync(Scene *s, ExtraObj &ex);
static void polarPanelClose(Scene *s);
static void volumeBaseMapSet(Scene *s, std::string volName, double a);   // below: the Opacity slider's base map (adds it once)
namespace {
constexpr double kPolR = 6371.0;                      // the Earth's radius, km: the surface of an Earth model


struct PolarPanel {
	Scene *s = nullptr;
	vtkSmartPointer<vtkRenderer> ren;
	vtkSmartPointer<vtkPolyData> wedgePD, framePD, stripPD;
	vtkSmartPointer<vtkActor> wedge, frame, strip;      // strip: the SURFACE CHUNK, the base map bent along the outer arc (the section's geographic setting)
	std::vector<vtkSmartPointer<vtkBillboardTextActor3D>> labels;
	vtkSmartPointer<vtkTextActor> title;
	vtkSmartPointer<vtkCallbackCommand> fitCmd, mouseCmd;
	unsigned long fitTag = 0, mouseTags[9] = { 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	vtkSmartPointer<vtkTextActor> info;                // the radial scale's readout
	bool stValid = false;                              // the surface map is on the panel now ...
	double stGeom[8] = {};                             // ... and this is its geometry (see polarBuild; read by the GMT.jl export)
	double mapDepth = 0.08;                            // how far the surface map reaches behind the section, as a fraction of the section's own length (the user's width / stretch control)
	bool showMap = true;                             // the SURFACE MAP patch on the wedge's outer arc: ON by default, optional (the polar button's right-click menu)
	double topFrac = 0.0;                             // fraction of the panel's height kept free at the top for the title and readout (the surface chunk reaches the top)
	double kr = 1.0;                                   // RADIAL SCALE ("thickness"): the depth is drawn kr times its true size against the arc
	int lastW = 0, lastH = 0;                          // the window size the labels were last spaced for
	long styleGen = -1;                                // Scene::styleGen the wedge's light was last baked under
	double x0 = 0.5;                                   // the panel's left edge, as a fraction of the window's width: set from the wedge's own shape
	double dStepShown = 0.0, aStepShown = 0.0;         // the depth / arc annotation steps the panel is drawing now
	bool grab = false;                                 // a vertical drag in the panel is changing kr
	// DISPLAY-LIMIT MARKERS on the outer arc's two ends (the section's horizontal range, the same VolumeSlices::limLo/limHi the 3-D view's markers set)
	vtkSmartPointer<vtkSphereSource> mSrc[2];
	vtkSmartPointer<vtkActor> mAct[2];
	int limGrab = -1;                                  // the marker being dragged (0 = the smaller-coordinate end)
	bool limDrag = false;                              // while it is: the view and the centre of the wedge stay where they were
	double midFix = 0.0, midUsed = 0.0, kcUsed = 1.0;  // the coordinate at the wedge's centre (frozen during a drag), the arc factor
	double mPos[2][2] = {};
	bool userX0 = false;                               // the user set the split by dragging it: the auto-fit leaves x0 alone
	bool splitDrag = false, splitCursor = false;       // the divider between the two panes is being dragged / wears the resize cursor
	int startY = 0;
	double startKr = 1.0;
	bool open = false;
	int axis = 0, tag = -1;
	double bx[4] = { 0, 1, 0, 1 };                     // the wedge's x0, x1, y0, y1 (km from the Earth's centre)
};

QHash<Scene *, PolarPanel *> &polarPanels() {
	static QHash<Scene *, PolarPanel *> reg;
	return reg;
}

// The map patch's depth the user chose, kept per window (the panel object is made on the first open).
QHash<Scene *, double> &polarMapDepthPref() {
	static QHash<Scene *, double> reg;
	return reg;
}

// Is this volume an Earth model, the only thing a wedge of the globe makes sense for: geographic, and its
// vertical axis a depth in km.
bool polarIsEarth(const ExtraObj &ex) {
	if (!ex.vol || ex.vol->ds || !ex.vol->rg || ex.geog == 0 || !ex.vol->zdown) return false;
	std::string u = ex.vol->zunit;
	for (auto &c : u) c = (char)std::tolower((unsigned char)c);
	return u == "km";
}

// A round tick step giving about `want` ticks over `span`.
double polarNiceStep(double span, int want) {
	if (!(span > 0.0)) return 1.0;
	const double raw = span / want, p = std::pow(10.0, std::floor(std::log10(raw)));
	const double f = raw / p;
	return p * (f < 1.5 ? 1.0 : f < 3.5 ? 2.0 : f < 7.5 ? 5.0 : 10.0);
}

vtkSmartPointer<vtkBillboardTextActor3D> polarLabel(const std::string &txt, double x, double y) {
	vtkSmartPointer<vtkBillboardTextActor3D> t = vtkSmartPointer<vtkBillboardTextActor3D>::New();
	t->SetInput(txt.c_str());
	t->SetPosition(x, y, 2.0);
	t->GetTextProperty()->SetColor(0.1, 0.1, 0.1);
	t->GetTextProperty()->SetFontSize(12);
	t->GetTextProperty()->SetJustificationToCentered();
	t->GetTextProperty()->SetVerticalJustificationToCentered();
	t->ForceOpaqueOn();
	return t;
}

// The panel's viewport and the 3-D view's: complementary halves of the window split at p.x0.
void polarApplyViewports(PolarPanel &p) {
	p.ren->SetViewport(p.x0, 0.0, 1.0, 1.0);
	p.s->ren->SetViewport(0.0, 0.0, p.x0, 1.0);
	if (p.s->axesRen) p.s->axesRen->SetViewport(0.0, 0.0, p.x0, 1.0);
}

constexpr double polarMarginX = 64.0, polarMarginY = 52.0;       // pixels left free around the wedge for its tick labels

// The camera's parallel scale (half the height it shows, km) that fits the wedge and the tick labels around it in the
// panel of a window `sz` pixels big. ONE rule for the camera (polarFit) and for the label spacing (polarBuild).
double polarFitScale(const PolarPanel &p, const int *sz) {
	const double W = double(sz[0]) * (1.0 - p.x0), H = double(sz[1]);
	const double w = p.bx[1] - p.bx[0], h = p.bx[3] - p.bx[2];
	// the room for the tick labels is a FIXED number of pixels around the wedge, never a fraction of it: a wide
	// wedge must not pay a margin that grows with its size
	const double mx = polarMarginX, my = polarMarginY;
	const double pw = std::max(40.0, W - 2.0 * mx), ph = std::max(40.0, H - 2.0 * my - p.topFrac * H);
	return 0.5 * H * std::max(h / ph, w / pw);                                  // km per pixel x half the height in pixels
}

// Cut the slice out of the volume and lay it out as the wedge: points, quads, values, frame, ticks, title.
bool polarBuild(PolarPanel &p, ExtraObj &ex) {
	const VolumeSlices &v = *ex.vol;
	vtkDataArray *vals = v.rg->GetPointData() ? v.rg->GetPointData()->GetScalars() : nullptr;
	const int nx = v.n[0], ny = v.n[1], nz = v.n[2];
	if (!vals || vals->GetNumberOfTuples() != (vtkIdType)nx * ny * nz || nz < 2) return false;
	vtkDataArray *xc = v.rg->GetXCoordinates(), *yc = v.rg->GetYCoordinates(), *zc = v.rg->GetZCoordinates();
	const int axis = p.axis;
	const int ha = axis == 0 ? 1 : 0;                                  // the section's own horizontal axis
	int j0 = 0, j1 = (axis == 0 ? ny : nx) - 1;
	volumeLim(v, ha, j0, j1);                                          // the display limits: only these nodes make the wedge
	const int nh = j1 - j0 + 1;
	if (nh < 2) return false;
	{	// the radial scale never folds the model through the Earth's centre: the deepest node stays at 5% of the radius at most
		const double deepest = -zc->GetTuple1(0);
		const double kmax = deepest > 0.0 ? 0.95 * kPolR / deepest : 10.0;
		p.kr = std::clamp(p.kr, 0.1, std::max(0.1, std::min(10.0, kmax)));
	}
	const int fixedI = std::clamp(v.at[axis], 0, (axis == 0 ? nx : ny) - 1);
	vtkDataArray *hc = axis == 0 ? yc : xc;
	const double fixedV = axis == 0 ? xc->GetTuple1(fixedI) : yc->GetTuple1(fixedI);
	const double midNow = 0.5 * (hc->GetTuple1(j0) + hc->GetTuple1(j1));
	if (!p.limDrag) p.midFix = midNow;
	const double mid = p.limDrag ? p.midFix : midNow;                  // while a marker is dragged the wedge keeps its centre (the marker is under the mouse)
	p.midUsed = mid;
	const double kc = axis == 1 ? std::cos(fixedV * vtkMath::Pi() / 180.0) : 1.0;      // along a parallel the arc is shorter by cos(latitude)
	p.kcUsed = kc;
	auto theta = [&](double h) { return (h - mid) * kc * vtkMath::Pi() / 180.0; };    // radians from the vertical, clockwise

	vtkNew<vtkPoints> pts;
	pts->SetNumberOfPoints((vtkIdType)nh * nz);
	vtkNew<vtkFloatArray> val;
	val->SetName("value");
	val->SetNumberOfTuples((vtkIdType)nh * nz);
	double xmin = 1e300, xmax = -1e300, ymin = 1e300, ymax = -1e300;
	for (int k = 0; k < nz; ++k) {
		const double r = kPolR + p.kr * zc->GetTuple1(k);       // the surface stays on the Earth's radius; the depth is stretched inward by kr
		for (int j = 0; j < nh; ++j) {
			const double th = theta(hc->GetTuple1(j0 + j));
			const double x = r * std::sin(th), y = r * std::cos(th);
			const vtkIdType id = (vtkIdType)k * nh + j;
			pts->SetPoint(id, x, y, 0.0);
			const vtkIdType vi = axis == 0 ? ((vtkIdType)k * ny + (j0 + j)) * nx + fixedI : ((vtkIdType)k * ny + fixedI) * nx + (j0 + j);
			val->SetValue(id, (float)vals->GetTuple1(vi));
			xmin = std::min(xmin, x);  xmax = std::max(xmax, x);  ymin = std::min(ymin, y);  ymax = std::max(ymax, y);
		}
	}
	// THE SURFACE CHUNK: a band of the real surface (the volume's base map, its own texture) bent along the outer arc,
	// as long as the section and a few degrees wide across it, the section line down its middle -- the geographic setting
	// of the section, as in the tomography papers. Up on the page is OUTWARD, along the arc is the section's own direction.
	// Added to the bounds first, so the camera and the panel's width make room for it.
	bool haveStrip = false;
	double stR0 = 0.0, stT = 0.0;                                      // the patch's near radius (= the wedge's outer arc) and how far it reaches behind the section (km)
	// THE PERSPECTIVE. The map lies behind the section and is seen in one-point perspective: a point at depth fraction `f`
	// (0 at the section, 1 at the far edge) is scaled toward the section's centre line by k = 1 / (1 + a f), and its row
	// is placed at the perspective position of that depth. The near edge (k = 1) stays EXACTLY on the wedge's outer arc;
	// the far edge is shorter by 1 / (1 + a) whatever the patch's thickness, so a thin patch is clearly a receding
	// surface (a trapezoid) and never a flat band, and it keeps an even thickness along the whole arc.
	constexpr double kPerspective = 0.4;
	bool stWide = false;                                             // a section spanning over 120 degrees (a global model): ONLY the labels and the room round it differ (outward, not up) -- the map is in perspective like any other section's
	auto st_proj = [&](double th, double f, double &x, double &y) {
		const double k = 1.0 / (1.0 + kPerspective * f);                 // the scale at depth fraction f: 1 at the section, 1 / (1 + a) at the far edge
		const double rho = stT * (1.0 - k) / (1.0 - 1.0 / (1.0 + kPerspective));   // the depth f as it is SEEN: rows crowd toward the far edge (d / (D + d)), the far edge is still stT out
		const double rr = stR0 + rho, ang = th * k;                      // converging toward the centre line of the section
		x = rr * std::sin(ang);  y = rr * std::cos(ang);
	};
	{
		ExtraObj *bm = nullptr;
		const std::string bmName = "Base map (" + ex.name + ")";
		if (p.showMap)
			for (auto &e : p.s->extras) if (e.name == bmName && e.isImage && e.tex && e.bx1 > e.bx0 && e.by1 > e.by0) { bm = &e;  break; }
		if (bm) {
			const double sTh0 = std::min(theta(hc->GetTuple1(j0)), theta(hc->GetTuple1(j1)));
			const double sTh1 = std::max(theta(hc->GetTuple1(j0)), theta(hc->GetTuple1(j1)));
			const double rTop = kPolR + p.kr * zc->GetTuple1(nz - 1);
			const double arcLen = rTop * (sTh1 - sTh0);
			const double wedgeExt = std::max(xmax - xmin, ymax - ymin);
			stT = std::min(0.5 * rTop, std::max(0.03 * wedgeExt, p.mapDepth * arcLen));       // the user's width / stretch: the patch reaches this far behind the section (never past a quarter turn of the globe)
			stWide = (sTh1 - sTh0) > 2.1;
			stR0 = rTop;                                                // no gap: the patch starts ON the wedge's outer arc, which is the section line
			const double latMid = axis == 0 ? 0.5 * (hc->GetTuple1(j0) + hc->GetTuple1(j1)) : fixedV;
			const double degKm = rTop * vtkMath::Pi() / 180.0;          // km per degree of arc at the surface
			double behind = axis == 0 ? -1.0 : 1.0;                     // which way the map lies behind the section (the sign of the across coordinate)
			const double acrossKm = axis == 0 ? degKm * std::max(0.05, std::cos(latMid * vtkMath::Pi() / 180.0)) : degKm;   // across the section: a longitude degree shrinks with latitude
			{	// the picture only covers the volume's own region: the patch stops where it ends, it never smears the last row of pixels
				const bool wholeEarth = bm->bx1 > 180.0 + 1e-6;         // the [0 360] picture wraps: no edge across a longitude slice
				double roomBack = axis == 0 ? fixedV - bm->bx0 : bm->by1 - fixedV;      // picture left behind the section: west of a longitude slice, north of a latitude one
				const double roomFront = axis == 0 ? bm->bx1 - fixedV : fixedV - bm->by0;
				if (!wholeEarth && roomBack < stT / acrossKm && roomFront > roomBack) {   // ONLY a section standing at the picture's edge, with too little room on its usual side, takes the map to the other side (never vanishes); otherwise north stays up, west stays behind
					behind = -behind;
					roomBack = roomFront;
				}
				const double availDeg = wholeEarth ? 1e9 : roomBack;
				if (stT / acrossKm > availDeg) stT = std::max(0.02 * wedgeExt, std::max(0.0, availDeg) * acrossKm);
			}
			const double hw = stT / acrossKm;                           // how far the patch reaches behind the section, degrees across it
			constexpr int na = 28;                                      // fine rows: the texture is interpolated linearly across each quad, the perspective is not
			vtkNew<vtkPoints> sp;
			sp->SetNumberOfPoints((vtkIdType)nh * na);
			vtkNew<vtkFloatArray> stc;
			stc->SetNumberOfComponents(2);
			stc->SetName("TextureCoordinates");
			stc->SetNumberOfTuples((vtkIdType)nh * na);
			const double wrap360 = bm->bx1 > 180.0 + 1e-6;               // the Pacific-centred [0 360] picture
			for (int m = 0; m < na; ++m) {
				const double f = double(m) / (na - 1);
				const double across = fixedV + behind * f * hw;           // looking down on the surface: a longitude slice has WEST behind it, a latitude slice NORTH (unless that side has no picture)
				for (int j = 0; j < nh; ++j) {
					const double h = hc->GetTuple1(j0 + j);
					double lon = axis == 0 ? across : h, lat = axis == 0 ? h : across;
					if (wrap360) { lon = std::fmod(std::fmod(lon, 360.0) + 360.0, 360.0); }
					const vtkIdType id = (vtkIdType)m * nh + j;
					double x, y;
					st_proj(theta(h), f, x, y);
					sp->SetPoint(id, x, y, 0.0);
					stc->SetTuple2(id, std::clamp((lon - bm->bx0) / (bm->bx1 - bm->bx0), 0.0, 1.0), std::clamp((lat - bm->by0) / (bm->by1 - bm->by0), 0.0, 1.0));
					xmin = std::min(xmin, x);  xmax = std::max(xmax, x);  ymin = std::min(ymin, y);  ymax = std::max(ymax, y);
				}
			}
			vtkNew<vtkCellArray> sq;
			for (int m = 0; m + 1 < na; ++m)
				for (int j = 0; j + 1 < nh; ++j) {
					const vtkIdType a = (vtkIdType)m * nh + j;
					const vtkIdType q[4] = { a, a + 1, a + nh + 1, a + nh };
					sq->InsertNextCell(4, q);
				}
			if (!stWide) ymax += 0.17 * wedgeExt;                       // room above the map's far edge for its two rows of labels
			else {                                                      // all round the ring
				const double mg = 0.13 * wedgeExt;
				xmin -= mg;  xmax += mg;  ymin -= mg;  ymax += mg;
			}
			p.stripPD->Initialize();
			p.stripPD->SetPoints(sp);
			p.stripPD->SetPolys(sq);
			p.stripPD->GetPointData()->SetTCoords(stc);
			p.stripPD->Modified();
			p.strip->SetTexture(bm->tex);
			haveStrip = true;
			// what the GMT.jl export needs to draw this very patch (gmtvtk_volume_polar_map_state_h): the patch's near radius and
			// reach (km), which side of the section it lies (sign of the across coordinate), its width across (degrees), the
			// perspective, the near edge's angular span (degrees) and whether it is the flat band of a global section
			p.stGeom[0] = stR0;  p.stGeom[1] = stT;  p.stGeom[2] = behind;  p.stGeom[3] = hw;  p.stGeom[4] = kPerspective;
			p.stGeom[5] = sTh0 * 180.0 / vtkMath::Pi();  p.stGeom[6] = sTh1 * 180.0 / vtkMath::Pi();  p.stGeom[7] = stWide ? 1.0 : 0.0;
		}
		p.stValid = haveStrip;
		p.strip->SetVisibility(haveStrip ? 1 : 0);
		p.topFrac = haveStrip ? 0.15 : 0.0;
	}
	vtkNew<vtkCellArray> quads;
	for (int k = 0; k + 1 < nz; ++k)
		for (int j = 0; j + 1 < nh; ++j) {
			const vtkIdType a = (vtkIdType)k * nh + j;
			const vtkIdType q[4] = { a, a + 1, a + nh + 1, a + nh };
			quads->InsertNextCell(4, q);
		}
	p.wedgePD->Initialize();
	p.wedgePD->SetPoints(pts);
	p.wedgePD->SetPolys(quads);
	p.wedgePD->GetPointData()->SetScalars(val);
	// THE SAME LIGHT AS THE 3-D SLICES: the wedge is the same plane of nodes bent into a polar layout, so it takes the
	// plane's own relief normals (the relief of its value field, volumeSliceNormals) and its own reflectance
	// (volumeAttachShade), and is baked by the one function every layer's light goes through (applySurfStyle ->
	// hillshadeMapper) under the layer's own look -- registered as the layer's polar actor so that function finds it.
	{
		const int ext[6] = { axis == 0 ? fixedI : j0, axis == 0 ? fixedI : j1, axis == 0 ? j0 : fixedI, axis == 0 ? j1 : fixedI, 0, nz - 1 };
		volumeSliceNormals(v, axis, p.wedgePD, ext);
		volumeAttachShade(v, axis, ext, p.wedgePD);
		volumeAttachNode(v, axis, ext, p.wedgePD);
	}
	p.wedgePD->Modified();
	ex.polarActor = p.wedge;
	applySurfStyle(p.s, p.wedge);
	p.styleGen = p.s->styleGen;
	if (!p.limDrag) { p.bx[0] = xmin;  p.bx[1] = xmax;  p.bx[2] = ymin;  p.bx[3] = ymax; }     // frozen while a marker is dragged: the view does not move under the mouse
	// NO WASTED WIDTH: the panel is as wide as its wedge needs at the window's height (the wedge's own width over
	// height, with the label margin the fit already leaves), never wider; a narrow wedge leaves the rest of the
	// window to the 3-D view.
	if (p.s && p.s->widget && p.s->widget->renderWindow()) {
		const int *sz = p.s->widget->renderWindow()->GetSize();
		if (sz && sz[0] > 1 && sz[1] > 1) {
			const double A = (xmax - xmin) / std::max(1e-9, ymax - ymin);
			const double wpx = A * (double(sz[1]) * (1.0 - p.topFrac) - 2.0 * polarMarginY) + 2.0 * polarMarginX;   // the wedge at full height, plus its label margins
			if (!p.userX0 && !p.limDrag) p.x0 = 1.0 - std::clamp(wpx / double(sz[0]), 0.2, 0.6);
			if (p.open) polarApplyViewports(p);
		}
	}

	// THE FRAME: the two arcs and the two radial edges, and the ticks, in the panel's own annotation.
	const double th0 = std::min(theta(hc->GetTuple1(j0)), theta(hc->GetTuple1(j1)));
	const double th1 = std::max(theta(hc->GetTuple1(j0)), theta(hc->GetTuple1(j1)));
	const double rIn = kPolR + p.kr * zc->GetTuple1(0), rOut = kPolR + p.kr * zc->GetTuple1(nz - 1);
	const double ext = std::max(xmax - xmin, ymax - ymin);
	const double tl = 0.014 * ext;                                    // tick length, km
	vtkNew<vtkPoints> fp;
	vtkNew<vtkCellArray> fl;
	auto polyline = [&](const std::vector<std::array<double, 2>> &pl) {
		const vtkIdType n0 = fp->GetNumberOfPoints();
		fl->InsertNextCell((vtkIdType)pl.size());
		for (size_t i = 0; i < pl.size(); ++i) { fp->InsertNextPoint(pl[i][0], pl[i][1], 1.0);  fl->InsertCellPoint(n0 + (vtkIdType)i); }
	};
	auto arc = [&](double r) {
		std::vector<std::array<double, 2>> pl;
		for (int i = 0; i <= 120; ++i) { const double th = th0 + (th1 - th0) * i / 120.0;  pl.push_back({ r * std::sin(th), r * std::cos(th) }); }
		polyline(pl);
	};
	arc(rIn);  arc(rOut);
	polyline({ { rIn * std::sin(th0), rIn * std::cos(th0) }, { rOut * std::sin(th0), rOut * std::cos(th0) } });
	polyline({ { rIn * std::sin(th1), rIn * std::cos(th1) }, { rOut * std::sin(th1), rOut * std::cos(th1) } });
	if (haveStrip) {                                                  // the patch's outline, projected like the patch: its near edge is the wedge's outer arc, the far edge is smaller and higher
		std::vector<std::array<double, 2>> pl, sl0, sl1;
		for (int i = 0; i <= 120; ++i) {
			const double th = th0 + (th1 - th0) * i / 120.0;
			double x, y;
			st_proj(th, 1.0, x, y);
			pl.push_back({ x, y });
		}
		for (int i = 0; i <= 24; ++i) {
			double x, y;
			st_proj(th0, double(i) / 24.0, x, y);
			sl0.push_back({ x, y });
			st_proj(th1, double(i) / 24.0, x, y);
			sl1.push_back({ x, y });
		}
		polyline(pl);  polyline(sl0);  polyline(sl1);
	}
	for (auto &l : p.labels) p.ren->RemoveViewProp(l);
	p.labels.clear();
	// depth ticks on the left radial edge (the left-most angle), the depth in km: 0 at the surface
	const double dTop = -zc->GetTuple1(nz - 1), dBot = -zc->GetTuple1(0);
	// LABELS NEVER OVERLAP: the step is the finest round one whose labels stand far enough apart ON SCREEN. A depth
	// label is text running along the page, so along a left edge that is near-horizontal (a wide wedge) it needs its
	// WIDTH between neighbours, along a near-vertical one only its height. The pixel size comes from the same fit
	// the camera uses, so a resized window re-spaces them (polarFit).
	double pxPerKm = 0.1;
	if (p.s && p.s->widget && p.s->widget->renderWindow()) {
		const int *sz = p.s->widget->renderWindow()->GetSize();
		if (sz && sz[0] > 1 && sz[1] > 1) { pxPerKm = sz[1] / (2.0 * polarFitScale(p, sz));  p.lastW = sz[0];  p.lastH = sz[1]; }
	}
	const double needDepth = std::fabs(std::sin(th0)) * 84.0 + std::fabs(std::cos(th0)) * 32.0;      // px between depth labels
	double dStep = polarNiceStep(dBot - dTop, 2);                     // never fewer than a couple of labels, however thin the wedge
	for (int want : { 10, 8, 6, 5, 4, 3, 2 }) {
		const double st = polarNiceStep(dBot - dTop, want);
		if (p.kr * st * pxPerKm >= needDepth) { dStep = st;  break; }
	}
	p.dStepShown = dStep;                                              // what the panel annotates: the exported GMT script annotates the same
	const double nL[2] = { -std::cos(th0), std::sin(th0) };            // outward normal of the left edge
	for (double d = std::ceil(dTop / dStep) * dStep; d <= dBot + 1e-9; d += dStep) {
		const double r = kPolR - p.kr * d, ex0 = r * std::sin(th0), ey0 = r * std::cos(th0);
		polyline({ { ex0, ey0 }, { ex0 + tl * nL[0], ey0 + tl * nL[1] } });
		char b[32];  std::snprintf(b, sizeof(b), "%g", d);
		p.labels.push_back(polarLabel(b, ex0 + 3.6 * tl * nL[0], ey0 + 3.6 * tl * nL[1]));
	}
	// coordinate ticks on the outer arc: the section's own coordinate (latitude for a longitude slice, longitude for a latitude slice)
	{
		const double h0 = std::min(hc->GetTuple1(j0), hc->GetTuple1(j1)), h1 = std::max(hc->GetTuple1(j0), hc->GetTuple1(j1));
		double hs = polarNiceStep(h1 - h0, 1);
		for (int want : { 8, 6, 5, 4, 3, 2 }) {                     // finest step whose labels clear each other along the arc
			const double st = polarNiceStep(h1 - h0, want);
			if (rOut * std::fabs(st * kc) * vtkMath::Pi() / 180.0 * pxPerKm >= 90.0) { hs = st;  break; }
		}
		p.aStepShown = hs;
		for (double h = std::ceil(h0 / hs) * hs; h <= h1 + 1e-9; h += hs) {
			const double th = theta(h), sx = std::sin(th), cy = std::cos(th);
			char b[32];  std::snprintf(b, sizeof(b), "%g\xC2\xB0", h);
			if (haveStrip) {                                           // with the map up, the coordinate is annotated ABOVE the map's far edge, never over the picture
				double fx, fy;
				st_proj(th, 1.0, fx, fy);
				const double nx = stWide ? sx : 0.35 * sx, ny = stWide ? cy : 1.0, nl = std::hypot(nx, ny);   // up for a section seen from one side, outward round a global one
				polyline({ { fx, fy }, { fx + tl * nx / nl, fy + tl * ny / nl } });
				p.labels.push_back(polarLabel(b, fx + 3.4 * tl * nx / nl, fy + 3.4 * tl * ny / nl));
			}
			else {
				polyline({ { rOut * sx, rOut * cy }, { (rOut + tl) * sx, (rOut + tl) * cy } });
				p.labels.push_back(polarLabel(b, (rOut + 3.4 * tl) * sx, (rOut + 3.4 * tl) * cy));
			}
		}
	}
	p.framePD->Initialize();
	p.framePD->SetPoints(fp);
	p.framePD->SetLines(fl);
	p.framePD->Modified();
	for (int m = 0; m < 2; ++m) {                                      // the display-limit markers, on the outer arc's two ends
	const double th = m == 0 ? th0 : th1;
	p.mPos[m][0] = rOut * std::sin(th);  p.mPos[m][1] = rOut * std::cos(th);
	if (p.mSrc[m]) { p.mSrc[m]->SetCenter(p.mPos[m][0], p.mPos[m][1], 3.0);  p.mSrc[m]->SetRadius(0.016 * ext); }
	char b[32];  std::snprintf(b, sizeof(b), "%.4g\xC2\xB0", hc->GetTuple1(m == 0 ? j0 : j1));
	double lx = (rOut + 6.0 * tl) * std::sin(th) + (m == 0 ? 0.07 : -0.07) * ext, ly = (rOut + 6.0 * tl) * std::cos(th);   // pulled inward: a label at the panel's edge would be cut
	if (haveStrip) {                                                   // above the map's far edge, over the coordinate labels: never on the picture
		double fx, fy;
		st_proj(th, 1.0, fx, fy);
		if (stWide) { lx = fx + 6.5 * tl * std::sin(th);  ly = fy + 6.5 * tl * std::cos(th); }      // round a global ring: outside it, off the picture
		else        { lx = fx;  ly = fy + 9.0 * tl; }                                                  // a row of its own above the coordinate labels, over its own corner
	}
	auto lb = polarLabel(b, lx, ly);
	lb->GetTextProperty()->SetBackgroundColor(0.25, 0.05, 0.2);
	lb->GetTextProperty()->SetBackgroundOpacity(0.7);
	lb->GetTextProperty()->SetColor(1, 1, 1);
	p.labels.push_back(lb);
}
for (auto &l : p.labels) p.ren->AddViewProp(l);

char t[256];
	std::snprintf(t, sizeof(t), "POLAR SECTION\n%s = %.3f\xC2\xB0  %s", axis == 0 ? "longitude" : "latitude", fixedV, ex.name.c_str());
	p.title->SetInput(t);
	std::snprintf(t, sizeof(t), "depth (km): left edge\nradial scale x %.2f\n(wheel or drag)", p.kr);
	p.info->SetInput(t);
	return true;
}

// THE WEDGE'S LIGHT AS A GMT INTENSITY GRID, one value per node (the node order of the wedge: along the section
// fastest, then depth): what `grdimage -I` takes, so the exported GMT figure is lit as the panel is. The lit colour
// each node wears (the shared bake's "hillshade" array) is set against the colour its value alone gets from the
// palette, and the intensity in [-1, 1] that gmt_illuminate (gmtIlluminate: GMT's own, HSV) turns the one into the
// other is taken -- the exact answer for the grdimage looks, the nearest for any other. False when the wedge wears
// no light (the colours are the palette's own).
bool polarIntensity(PolarPanel &p, std::vector<float> &out) {
	vtkDataArray *col = p.wedgePD->GetPointData()->GetArray("hillshade");
	vtkDataArray *val = p.wedgePD->GetPointData()->GetScalars();
	vtkScalarsToColors *lut = p.wedge->GetMapper() ? p.wedge->GetMapper()->GetLookupTable() : nullptr;
	if (!col || !val || !lut || col->GetNumberOfComponents() < 3 || col->GetNumberOfTuples() != val->GetNumberOfTuples()) return false;
	const vtkIdType n = val->GetNumberOfTuples();
	vtkSmartPointer<vtkUnsignedCharArray> mapped = vtkSmartPointer<vtkUnsignedCharArray>::Take(lut->MapScalars(val, VTK_COLOR_MODE_MAP_SCALARS, 0));
	if (!mapped) return false;
	const int mc = mapped->GetNumberOfComponents();
	out.assign((size_t)n, 0.0f);
	for (vtkIdType i = 0; i < n; ++i) {
		if (!std::isfinite(val->GetTuple1(i))) continue;
		const unsigned char *m = mapped->GetPointer(i * mc);
		const double c0[3] = { m[0] / 255.0, m[1] / 255.0, m[2] / 255.0 };
		const double c1[3] = { col->GetComponent(i, 0) / 255.0, col->GetComponent(i, 1) / 255.0, col->GetComponent(i, 2) / 255.0 };
		double best = 0.0, bestErr = 1e9;
		for (int k = -40; k <= 40; ++k) {
			const double it = k / 40.0;
			double c[3] = { c0[0], c0[1], c0[2] };
			gmtIlluminate(it, c);
			const double err = (c[0] - c1[0]) * (c[0] - c1[0]) + (c[1] - c1[1]) * (c[1] - c1[1]) + (c[2] - c1[2]) * (c[2] - c1[2]);
			if (err < bestErr - 1e-12) { bestErr = err;  best = it; }
		}
		out[(size_t)i] = (float)best;
	}
	return true;
}

// StartEvent: keep the wedge fitted in the panel (whatever the window's size) and drop the panel if its volume is gone.
void polarFit(vtkObject *, unsigned long, void *clientData, void *) {
	PolarPanel *p = static_cast<PolarPanel *>(clientData);
	if (!p || !p->open || !sceneAlive(p->s) || !p->s->widget || !p->s->widget->renderWindow()) return;
	if (!volumeExtra(p->s, p->tag)) {
		Scene *s = p->s;
		QTimer::singleShot(0, s->widget, [s]() { auto *pp = polarPanels().value(s);  if (pp && pp->open && !volumeExtra(s, pp->tag)) polarPanelClose(s); });
		return;
	}
	const int *sz = p->s->widget->renderWindow()->GetSize();
	if (!sz || sz[0] < 2 || sz[1] < 2) return;
	if (p->s->styleGen != p->styleGen) {                                        // the Shading dock (or any shading input) changed: re-light the wedge, as the slices are
		if (ExtraObj *ex = volumeExtra(p->s, p->tag)) ex->polarActor = p->wedge;
		applySurfStyle(p->s, p->wedge);
		p->styleGen = p->s->styleGen;
	}
	if (sz[0] != p->lastW || sz[1] != p->lastH) {                               // the window was resized: re-space the labels for its pixels
		ExtraObj *ex = volumeExtra(p->s, p->tag);
		if (ex && polarIsEarth(*ex)) polarBuild(*p, *ex);
	}
	const double aspect = (double(sz[0]) * (1.0 - p->x0)) / double(sz[1]);
	const double scale = polarFitScale(*p, sz);
	const double cx = 0.5 * (p->bx[0] + p->bx[1]);                              // the wedge is centred: the colour scale is the 3-D view's, not repeated here
	const double cy = 0.5 * (p->bx[2] + p->bx[3]) - 0.02 * scale + p->topFrac * scale;   // the free band at the top: the focal point rises by half of it
	vtkCamera *cam = p->ren->GetActiveCamera();
	cam->SetFocalPoint(cx, cy, 0.0);
	cam->SetPosition(cx, cy, 10000.0);
	cam->SetViewUp(0.0, 1.0, 0.0);
	cam->SetParallelScale(scale);
	p->ren->ResetCameraClippingRange();
}

// The mouse inside the panel belongs to the panel: swallowed ahead of the 3-D view's gizmo and trackball
// (priority 12 against the gizmo's 10), so a drag, a click or the wheel over the polar plot never turns,
// tilts or pans the 3-D view behind. Outside the panel nothing here acts. What the panel DOES with the mouse is
// ONE thing, the RADIAL SCALE (how thick the wedge is drawn against its arc): the wheel steps it, a left drag up /
// down moves it continuously (up = thicker), both through the same polarSetKr.
void polarSetKr(PolarPanel *p, double kr) {
	ExtraObj *ex = volumeExtra(p->s, p->tag);
	if (!ex || !polarIsEarth(*ex)) return;
	p->kr = kr;
	polarBuild(*p, *ex);                       // clamps kr, re-lays the wedge, its ticks and the readout
	p->s->widget->renderWindow()->Render();
}

// The surface map's depth (how far it reaches behind the section, a fraction of the section's length): re-lays the panel.
void polarSetMapDepth(PolarPanel *p, double f) {
	p->mapDepth = std::clamp(f, 0.02, 1.5);
	polarMapDepthPref().insert(p->s, p->mapDepth);
	polarDialogSync(p->s);                                             // Ctrl + wheel: the dialog's slider follows
	ExtraObj *ex = volumeExtra(p->s, p->tag);
	if (!p->showMap || !ex || !polarIsEarth(*ex)) return;
	polarBuild(*p, *ex);
	p->s->widget->renderWindow()->Render();
}

void polarMouse(vtkObject *caller, unsigned long eid, void *clientData, void *) {
	PolarPanel *p = static_cast<PolarPanel *>(clientData);
	auto *rwi = vtkRenderWindowInteractor::SafeDownCast(caller);
	if (!p || !rwi || !p->mouseCmd) return;
	bool inside = false;
	if (p->open && sceneAlive(p->s) && p->s->widget && p->s->widget->renderWindow()) {
		const int *sz = p->s->widget->renderWindow()->GetSize();
		inside = sz && rwi->GetEventPosition()[0] >= (int)std::lround(p->x0 * sz[0]);
	}
	// THE DISPLAY-LIMIT MARKERS on the wedge's outer arc: press on one and drag it along the arc; the section (and the
// 3-D view's planes) are limited to the range between the two. Release re-centres the wedge on what is left.
if (p->open && sceneAlive(p->s) && p->s->widget && p->s->widget->renderWindow()) {
	const int mx = rwi->GetEventPosition()[0], my = rwi->GetEventPosition()[1];
	ExtraObj *lex = volumeExtra(p->s, p->tag);
	if (lex && eid == vtkCommand::LeftButtonPressEvent && p->limGrab < 0 && !rwi->GetControlKey()) {
		double bestD = 14.0 * 14.0;
		for (int m = 0; m < 2; ++m) {
			double d2[2];
			worldToDisplay(p->ren, p->mPos[m][0], p->mPos[m][1], 3.0, d2);
			const double dd = dist2(d2, mx, my);
			if (dd < bestD) { bestD = dd;  p->limGrab = m; }
		}
		if (p->limGrab >= 0) { p->limDrag = true;  p->mouseCmd->SetAbortFlagOnExecute(1);  return; }
	}
	if (lex && p->limGrab >= 0 && eid == vtkCommand::MouseMoveEvent) {
		p->ren->SetDisplayPoint(mx, my, 0.0);
		p->ren->DisplayToWorld();
		double w4[4];
		p->ren->GetWorldPoint(w4);
		const double wx = w4[3] != 0.0 ? w4[0] / w4[3] : w4[0], wy = w4[3] != 0.0 ? w4[1] / w4[3] : w4[1];
		const double th = std::atan2(wx, wy);                                   // radians from the vertical, clockwise
		const double hwant = p->midUsed + th * 180.0 / vtkMath::Pi() / std::max(1e-6, p->kcUsed);
		VolumeSlices &v = *lex->vol;
		const int ha = p->axis == 0 ? 1 : 0, n = v.n[ha];
		vtkDataArray *c = ha == 0 ? v.rg->GetXCoordinates() : v.rg->GetYCoordinates();
		int idx = 0;
		double bd = 1e300;
		for (int i = 0; i < n; ++i) { const double d = std::fabs(c->GetTuple1(i) - hwant);  if (d < bd) { bd = d;  idx = i; } }
		int lo, hi;
		volumeLim(v, ha, lo, hi);
		if (p->limGrab == 0) lo = std::min(idx, hi - 1);
		else                 hi = std::max(idx, lo + 1);
		lo = std::clamp(lo, 0, n - 2);  hi = std::clamp(hi, lo + 1, n - 1);
		v.limLo[ha] = lo;
		v.limHi[ha] = (hi == n - 1) ? -1 : hi;
		v.at[ha] = std::clamp(v.at[ha], lo, hi);
		volumeRefresh(p->s, *lex);                                              // the 3-D planes and (polarPanelSync) this wedge
		volumeLimitDialogSync(p->s, *lex);
		p->s->widget->renderWindow()->Render();
		p->mouseCmd->SetAbortFlagOnExecute(1);
		return;
	}
	if (p->limGrab >= 0 && eid == vtkCommand::LeftButtonReleaseEvent) {
		p->limGrab = -1;  p->limDrag = false;
		if (lex) polarBuild(*p, *lex);                                          // re-centre on the range that is left
		p->s->widget->renderWindow()->Render();
		p->mouseCmd->SetAbortFlagOnExecute(1);
		return;
	}
}
// THE DIVIDER between the 3-D view and the panel: a few pixels either side of x0 are a handle, resized by dragging
bool onSplit = false;
int winW = 0;
if (p->open && sceneAlive(p->s) && p->s->widget && p->s->widget->renderWindow()) {
	const int *sz2 = p->s->widget->renderWindow()->GetSize();
	if (sz2 && sz2[0] > 1) { winW = sz2[0];  onSplit = std::abs(rwi->GetEventPosition()[0] - (int)std::lround(p->x0 * sz2[0])) <= 5; }
}
if (eid == vtkCommand::MouseMoveEvent && !p->splitDrag && p->open && sceneAlive(p->s) && p->s->widget) {
	if (onSplit && !p->splitCursor) { p->s->widget->setCursor(Qt::SplitHCursor);  p->splitCursor = true; }
	else if (!onSplit && p->splitCursor) { p->s->widget->unsetCursor();  p->splitCursor = false; }
}
if (p->splitDrag && eid == vtkCommand::MouseMoveEvent && winW > 1) {
	p->x0 = std::clamp((double)rwi->GetEventPosition()[0] / (double)winW, 0.1, 0.9);
	p->userX0 = true;  p->lastW = 0;                                   // re-space the labels for the new pane width
	polarApplyViewports(*p);
	p->s->widget->renderWindow()->Render();
	p->mouseCmd->SetAbortFlagOnExecute(1);
	return;
}
if (eid == vtkCommand::LeftButtonPressEvent && onSplit) { p->splitDrag = true;  p->mouseCmd->SetAbortFlagOnExecute(1);  return; }
if (eid == vtkCommand::LeftButtonReleaseEvent && p->splitDrag) { p->splitDrag = false;  p->mouseCmd->SetAbortFlagOnExecute(1);  return; }
bool handled = inside && eid != vtkCommand::MouseMoveEvent;            // a plain move over the panel is nobody's to swallow
if (eid == vtkCommand::MouseMoveEvent) {
	if (p->grab && p->open) { polarSetKr(p, p->startKr * std::exp(0.01 * (rwi->GetEventPosition()[1] - p->startY)));  handled = true; }
	}
	else if (eid == vtkCommand::LeftButtonPressEvent) {
		if (inside) { p->grab = true;  p->startY = rwi->GetEventPosition()[1];  p->startKr = p->kr; }
	}
	else if (eid == vtkCommand::LeftButtonReleaseEvent) {
		if (p->grab) { p->grab = false;  handled = true; }
	}
	else if (inside && p->showMap && rwi->GetControlKey() && eid == vtkCommand::MouseWheelForwardEvent) polarSetMapDepth(p, p->mapDepth * 1.1);      // Ctrl + wheel: the surface map's depth
	else if (inside && p->showMap && rwi->GetControlKey() && eid == vtkCommand::MouseWheelBackwardEvent) polarSetMapDepth(p, p->mapDepth / 1.1);
	else if (inside && eid == vtkCommand::MouseWheelForwardEvent) polarSetKr(p, p->kr * 1.1);
	else if (inside && eid == vtkCommand::MouseWheelBackwardEvent) polarSetKr(p, p->kr / 1.1);
	p->mouseCmd->SetAbortFlagOnExecute(handled ? 1 : 0);
}
}   // namespace

static void polarPanelClose(Scene *s) {
	PolarPanel *p = polarPanels().value(s, nullptr);
	if (!p || !p->open || !sceneAlive(s)) return;
	p->open = false;
	p->splitDrag = false;
	if (p->splitCursor && s->widget) { s->widget->unsetCursor();  p->splitCursor = false; }
	if (ExtraObj *ex = volumeExtra(s, p->tag)) ex->polarActor = nullptr;       // the layer has no polar actor while the panel is shut
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->RemoveRenderer(p->ren);
	s->ren->SetViewport(0.0, 0.0, 1.0, 1.0);                 // the 3-D view gets its whole window back
	if (s->axesRen) s->axesRen->SetViewport(0.0, 0.0, 1.0, 1.0);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// The surface map patch wears the volume's BASE MAP: make it exist (the Opacity slider's own function, which adds it
// once), and put it back as the slider has it -- hidden at 0 -- when this is what created it. Returns the volume
// again: adding the image reallocates s->extras, so every ExtraObj* held across this call is stale.
static ExtraObj *polarMapEnsure(Scene *s, int tag) {
	ExtraObj *ex = volumeExtra(s, tag);
	if (!ex) return nullptr;
	const std::string vn = ex->name, bn = "Base map (" + vn + ")";
	auto have = [&]() { for (auto &e : s->extras) if (e.name == bn) return true;  return false; };
	if (!have()) {
		volumeBaseMapSet(s, vn, 1.0);
		if (have()) volumeBaseMapSet(s, vn, 0.0);
	}
	return volumeExtra(s, tag);
}

// The choice outlives the panel object (which is made on the first open): asked for before the first open, it is kept here.
static QHash<Scene *, bool> &polar_map_wanted() {
	static QHash<Scene *, bool> reg;
	return reg;
}

static bool polarPanelMapOn(Scene *s) {
	PolarPanel *p = polarPanels().value(s, nullptr);
	return p ? p->showMap : polar_map_wanted().value(s, true);
}

static double polarPanelMapDepth(Scene *s) {
	PolarPanel *p = polarPanels().value(s, nullptr);
	return p ? p->mapDepth : polarMapDepthPref().value(s, 0.08);
}

// The surface map's depth behind the section (fraction of the section's length, 0.02 .. 1.5); an open panel re-lays itself.
static void polarPanelSetMapDepth(Scene *s, double f) {
	f = std::clamp(f, 0.02, 1.5);
	polarMapDepthPref().insert(s, f);
	PolarPanel *p = polarPanels().value(s, nullptr);
	if (p) polarSetMapDepth(p, f);
}

// Show / hide the surface map patch; an open panel re-lays itself at once.
static void polarPanelSetMap(Scene *s, bool on) {
	polar_map_wanted().insert(s, on);
	PolarPanel *p = polarPanels().value(s, nullptr);
	if (!p) return;
	p->showMap = on;
	if (!p->open) return;
	ExtraObj *ex = on ? polarMapEnsure(s, p->tag) : volumeExtra(s, p->tag);
	if (ex && polarIsEarth(*ex) && polarBuild(*p, *ex) && s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Open the panel on the volume `tag`'s slice `axis` (0 longitude, 1 latitude), or re-aim an open one.
static void polarPanelOpen(Scene *s, int tag, int axis) {
	ExtraObj *ex = volumeExtra(s, tag);
	if (!ex || !polarIsEarth(*ex) || !s->widget || !s->widget->renderWindow() || !s->ren) return;
	PolarPanel *p = polarPanels().value(s, nullptr);
	if (polarPanelMapOn(s)) {                                      // the surface map patch is shown by default, optional (switched off in the polar button's right-click menu): only then is its picture needed
		ex = polarMapEnsure(s, tag);                               // adding the image reallocates s->extras
		if (!ex) return;
	}
	if (!p) {
		p = new PolarPanel();
		p->s = s;
		p->showMap = polar_map_wanted().value(s, true);
		p->mapDepth = polarMapDepthPref().value(s, 0.08);
		p->ren = vtkSmartPointer<vtkRenderer>::New();
		p->ren->SetBackground(0.97, 0.97, 0.94);             // its own light ground: the panel is plainly not the 3-D view
		p->ren->GetActiveCamera()->ParallelProjectionOn();
		p->ren->InteractiveOn();                              // the poked renderer over its half: the 3-D view's handlers stand aside (renIsPoked)
		p->wedgePD = vtkSmartPointer<vtkPolyData>::New();
		p->framePD = vtkSmartPointer<vtkPolyData>::New();
		vtkNew<vtkPolyDataMapper> wm;
		wm->SetInputData(p->wedgePD);
		wm->SetScalarModeToUsePointData();
		wm->ScalarVisibilityOn();
		wm->InterpolateScalarsBeforeMappingOn();
		p->wedge = vtkSmartPointer<vtkActor>::New();
		p->wedge->SetMapper(wm);
		p->wedge->GetProperty()->LightingOff();
		vtkNew<vtkPolyDataMapper> fm;
		fm->SetInputData(p->framePD);
		p->frame = vtkSmartPointer<vtkActor>::New();
		p->frame->SetMapper(fm);
		p->frame->GetProperty()->SetColor(0.1, 0.1, 0.1);
		p->frame->GetProperty()->SetLineWidth(1.5);
		p->frame->GetProperty()->LightingOff();
		p->stripPD = vtkSmartPointer<vtkPolyData>::New();
		vtkNew<vtkPolyDataMapper> sm;
		sm->SetInputData(p->stripPD);
		sm->ScalarVisibilityOff();
		p->strip = vtkSmartPointer<vtkActor>::New();
		p->strip->SetMapper(sm);
		p->strip->GetProperty()->LightingOff();
		p->strip->PickableOff();
		p->strip->VisibilityOff();
		p->ren->AddViewProp(p->wedge);
		p->ren->AddViewProp(p->strip);
		p->ren->AddViewProp(p->frame);
		for (int m = 0; m < 2; ++m) {
			p->mSrc[m] = vtkSmartPointer<vtkSphereSource>::New();
			p->mSrc[m]->SetThetaResolution(20);  p->mSrc[m]->SetPhiResolution(14);
			vtkNew<vtkPolyDataMapper> mm;
			mm->SetInputConnection(p->mSrc[m]->GetOutputPort());
			p->mAct[m] = vtkSmartPointer<vtkActor>::New();
			p->mAct[m]->SetMapper(mm);
			p->mAct[m]->GetProperty()->SetColor(1.0, 0.35, 0.8);
			p->mAct[m]->GetProperty()->LightingOff();
			p->mAct[m]->PickableOff();
			p->ren->AddViewProp(p->mAct[m]);
		}
		p->title = vtkSmartPointer<vtkTextActor>::New();
		p->title->GetTextProperty()->SetFontSize(14);
		p->title->GetTextProperty()->SetColor(0.1, 0.1, 0.1);
		p->title->GetTextProperty()->SetBold(1);
		p->title->GetPositionCoordinate()->SetCoordinateSystemToNormalizedViewport();
		p->title->GetTextProperty()->SetVerticalJustificationToTop();
		p->title->GetPositionCoordinate()->SetValue(0.04, 0.985);
		p->ren->AddViewProp(p->title);
		p->info = vtkSmartPointer<vtkTextActor>::New();
		p->info->GetTextProperty()->SetFontSize(12);
		p->info->GetTextProperty()->SetColor(0.3, 0.3, 0.3);
		p->info->GetPositionCoordinate()->SetCoordinateSystemToNormalizedViewport();
		p->info->GetTextProperty()->SetVerticalJustificationToTop();
		p->info->GetPositionCoordinate()->SetValue(0.04, 0.91);
		p->ren->AddViewProp(p->info);
		p->fitCmd = vtkSmartPointer<vtkCallbackCommand>::New();
		p->fitCmd->SetCallback(polarFit);  p->fitCmd->SetClientData(p);
		p->fitTag = p->ren->AddObserver(vtkCommand::StartEvent, p->fitCmd);
		p->mouseCmd = vtkSmartPointer<vtkCallbackCommand>::New();
		p->mouseCmd->SetCallback(polarMouse);  p->mouseCmd->SetClientData(p);
		vtkRenderWindowInteractor *rwi = s->widget->interactor();
		const unsigned long evs[9] = { vtkCommand::LeftButtonPressEvent, vtkCommand::LeftButtonReleaseEvent,
		                               vtkCommand::MiddleButtonPressEvent, vtkCommand::MiddleButtonReleaseEvent,
		                               vtkCommand::RightButtonPressEvent, vtkCommand::RightButtonReleaseEvent,
		                               vtkCommand::MouseWheelForwardEvent, vtkCommand::MouseWheelBackwardEvent,
		                               vtkCommand::MouseMoveEvent };
		for (int i = 0; i < 9; ++i) p->mouseTags[i] = rwi->AddObserver(evs[i], p->mouseCmd, 12.0);
		polarPanels().insert(s, p);
		if (s->win) QObject::connect(s->win, &QObject::destroyed, [s]() { delete polarPanels().take(s); });
	}
	p->axis = axis;  p->tag = tag;
	p->wedge->GetMapper()->SetLookupTable(ex->lut);
	if (!ex->cz.empty()) p->wedge->GetMapper()->SetScalarRange(ex->cz.front(), ex->cz.back());
	if (!polarBuild(*p, *ex)) return;
	if (!p->open) {
		p->open = true;
		polarApplyViewports(*p);                              // the panel takes only the width its wedge needs; the 3-D view (and its overlay layer) keeps the rest
		s->widget->renderWindow()->AddRenderer(p->ren);
	}
	s->widget->renderWindow()->Render();
}

static bool polarPanelUsable(const ExtraObj &ex) { return polarIsEarth(ex); }

// The panel's radial scale (1 until the user has set one).
static double polarPanelKr(Scene *s) {
	PolarPanel *p = polarPanels().value(s, nullptr);
	return p ? p->kr : 1.0;
}

// Which slice the panel shows right now (-1 = the panel is closed or shows another volume): the dialog's buttons read it.
static int polarPanelAxis(Scene *s, int tag) {
	PolarPanel *p = polarPanels().value(s, nullptr);
	return (p && p->open && p->tag == tag) ? p->axis : -1;
}

// Every slider move re-cuts the slice the panel shows.
static void polarPanelSync(Scene *s, ExtraObj &ex) {
	PolarPanel *p = polarPanels().value(s, nullptr);
	if (!p || !p->open || p->tag != ex.tag || !polarIsEarth(ex)) return;
	polarBuild(*p, ex);
}

// The window's one slices dialog (null while none was opened, or after it was closed for good).
static QHash<Scene *, QPointer<VolumeSlicesDlg>> &volumeDlgs() {
	static QHash<Scene *, QPointer<VolumeSlicesDlg>> reg;
	return reg;
}

// The dialog's surface map widgets follow the panel (the menu, Ctrl + wheel and the dialog's own row all move the same two values).
static void polarDialogSync(Scene *s) {
	QPointer<VolumeSlicesDlg> d = volumeDlgs().value(s);
	if (!d) return;
	if (ExtraObj *e = volumeExtra(s, d->tag)) d->syncPolar(*e);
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

// THE BASE MAP BEHIND A VOLUME, on the Cartesian display: the Volume slices dialog's Opacity slider (which on the globe
// tints the Earth's shell) sets how much of the BASE MAP of the volume's own region shows under the slices. The picture
// is the Base Map tool's own (the etopo4 image cropped to the region, Julia _on_volume_basemap), added once as an image
// layer named "Base map (<volume>)"; its opacity is set through gmtvtk_layer_opacity_h, the very function the layer's
// Properties use. At 0 it is hidden.
#ifdef _WIN32
extern "C" __declspec(dllexport) int gmtvtk_layer_opacity_h(void *handle, const char *name, double opacity);
#else
extern "C" int gmtvtk_layer_opacity_h(void *handle, const char *name, double opacity);
#endif
static void volumeBaseMapSet(Scene *s, std::string volName, double a) {      // by VALUE: the caller passes a name that lives in s->extras, which adding the image reallocates
	if (!sceneAlive(s)) return;
	const std::string nm = "Base map (" + volName + ")";
	auto have = [&]() { for (auto &e : s->extras) if (e.name == nm) return true;  return false; };
	if (!have()) {
		if (a <= 0.0 || !g_juliaEval) return;
		QApplication::setOverrideCursor(Qt::WaitCursor);                   // no dead time: the picture is being cropped
		const QString cmd = QString("InteractiveGMT._on_volume_basemap(Ptr{Cvoid}(UInt(%1)),raw\"%2\")")
			.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(QString::fromStdString(volName));
		std::vector<char> buf(1 << 12);
		const int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
		QApplication::restoreOverrideCursor();
		if (n < 0) { sceneLogError(s, QString::fromUtf8(buf.data(), -n));  return; }
		if (!have()) return;
	}
	gmtvtk_layer_opacity_h(s, nm.c_str(), a);
	for (auto &e : s->extras)
		if (e.name == nm) {
			if (e.actor) e.actor->SetVisibility(a > 0.0 ? 1 : 0);
			if (e.drape) e.drape->SetVisibility(a > 0.0 ? 1 : 0);
		}
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

static void volumeLimitDialogSync(Scene *s, ExtraObj &ex) {
	if (QPointer<VolumeSlicesDlg> d = volumeDlgs().value(s)) if (d->tag == ex.tag) d->retarget(ex);
}

// THE VERTICAL AXIS TURNED OVER (the slices dialog's "Z positive down"): the nodes' z change sign, so what was drawn up is
// drawn down and the other way round, and `zdown` follows so the dialog and the readout keep showing the SAME numbers. The
// values are never touched (they may be the host's own buffer), nor are the sliders: each stays on its node. Then the frame,
// the planes and the axes are re-made exactly as a drag of the height cone does.
static void volumeFlipZ(Scene *s, ExtraObj &ex) {
	VolumeSlices &v = *ex.vol;
	if (!v.rg || v.ds || v.onGlobe) return;
	double bz0[6] = { 0, 0, 0, 0, 0, 0 };
	if (ex.actor) ex.actor->GetBounds(bz0);                                   // where the cube stands now, for the camera to follow it
	vtkDataArray *az = v.rg->GetZCoordinates();
	for (vtkIdType k = 0; k < az->GetNumberOfTuples(); k++) az->SetTuple1(k, -az->GetTuple1(k));
	az->Modified();
	v.rg->Modified();
	v.solidImg = nullptr;                                                     // made again, the other way up
	v.zdown = !v.zdown;
	ex.ax.zNeg = v.zdown;                                                     // ...and its Z numbers: a depth grows downwards
	const double z0 = ex.zmin;
	ex.zmin = -ex.zmax;  ex.zmax = -z0;
	axesSetFrame(ex.ax, ex.ax.x0, ex.ax.x1, ex.ax.y0, ex.ax.y1, ex.zmin, ex.zmax, ex.ax.geog);   // the layer's OWN axes box: it turns over with its cube
	if (ex.ax.zLock) { const double l0 = ex.ax.zLo;  ex.ax.zLo = -ex.ax.zHi;  ex.ax.zHi = -l0; }
	volumeRefresh(s, ex);
	applyVE(s);
	double bz1[6] = { 0, 0, 0, 0, 0, 0 };
	if (ex.actor) ex.actor->GetBounds(bz1);
	if (s->ren && ex.actor && bz0[5] > bz0[4]) {                              // the cube jumped by the move of its centre: the camera goes with it, view and zoom as they were
		const double dz = 0.5 * ((bz1[4] + bz1[5]) - (bz0[4] + bz0[5]));
		vtkCamera *cam = s->ren->GetActiveCamera();
		double pos[3], foc[3];
		cam->GetPosition(pos);  cam->GetFocalPoint(foc);
		cam->SetPosition(pos[0], pos[1], pos[2] + dz);  cam->SetFocalPoint(foc[0], foc[1], foc[2] + dz);
		s->ren->ResetCameraClippingRange();
	}
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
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
	// Z POSITIVE DOWN, upper-left corner: tomography and most geology put depth as a number that grows downwards; a cube's own
	// layers (time, level) grow upwards. The box turns over with the tick (volumeFlipZ).
	dlg->zdownChk = new QCheckBox("z positive down", dlg);
	dlg->zdownChk->setObjectName("volumeZDown");
	dlg->zdownChk->setGeometry(m, m, 150, rowH);
	dlg->zdownChk->setToolTip(wrappedTooltip(QString("Ticked: the vertical axis is a depth, its numbers grow DOWNWARDS (tomography models "
	                                                 "and most geology). Unticked: they grow upwards. The cube, its Z axis and the "
	                                                 "readout follow.")));
	QObject::connect(dlg->zdownChk, &QCheckBox::toggled, dlg, [dlg](bool down) {
		ExtraObj *e = volumeDlgTarget(dlg);
		if (!e || !e->vol || e->vol->zdown == down) return;
		volumeFlipZ(dlg->s, *e);
		dlg->retarget(*e);
	});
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
		dlg->retarget(*e);                                 // the mode, and the depth slider where the mode put it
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
	// (The cube's height is no longer a box here: it is the cyan height handle standing in the window, volHeightEnsure.)
	dlg->earthSl->setGeometry(VolumeSlicesDlg::kHeadW + VolumeSlicesDlg::kDepthW + m + 8, m, VolumeSlicesDlg::kValX - VolumeSlicesDlg::kHeadW - VolumeSlicesDlg::kDepthW - m - 42, 26);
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
		if (ExtraObj *e = volumeDlgTarget(dlg)) volumeBaseMapSet(dlg->s, e->name, k / 100.0);   // the BASE MAP's opacity, on the Cartesian display and on the globe alike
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
	// TRUE VOLUME switch, on the cube's left: every value of the volume seen at once, the low ones see-through.
	dlg->solidBtn = new QToolButton(dlg);
	dlg->solidBtn->setObjectName("volumeSolid");
	dlg->solidBtn->setCheckable(true);
	dlg->solidBtn->setAutoRaise(false);
	dlg->solidBtn->setGeometry(VolumeSlicesDlg::kValX - 30, m, 26, 26);
	{
		QPixmap pm(40, 40);
		pm.fill(Qt::transparent);
		QPainter p(&pm);
		p.setRenderHint(QPainter::Antialiasing, true);
		QRadialGradient g(QPointF(20, 21), 13);                              // a body glowing inside a glass box
		g.setColorAt(0.0, QColor(255, 235, 130));
		g.setColorAt(0.55, QColor(225, 60, 20));
		g.setColorAt(1.0, QColor(150, 0, 0, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(g);
		p.drawEllipse(QRectF(7, 8, 26, 26));
		p.setPen(QPen(QColor(40, 40, 40), 2.0));
		p.setBrush(Qt::NoBrush);
		p.drawRect(QRectF(6, 14, 20, 20));
		p.drawPolygon(QPolygonF({ QPointF(6, 14), QPointF(14, 6), QPointF(34, 6), QPointF(26, 14) }));
		p.drawPolygon(QPolygonF({ QPointF(26, 14), QPointF(34, 6), QPointF(34, 26), QPointF(26, 34) }));
		p.end();
		dlg->solidBtn->setIcon(QIcon(pm));
		dlg->solidBtn->setIconSize(QSize(20, 20));
	}
	dlg->solidBtn->setToolTip(wrappedTooltip(QString("True volume: see the whole volume at once instead of slices of it, the low "
	                                                 "values transparent and the high ones solid, in the colours of the Color Bar. "
	                                                 "The rows below then set which values are seen.")));
	QObject::connect(dlg->solidBtn, &QToolButton::toggled, dlg, [dlg](bool on) {
		ExtraObj *e = volumeDlgTarget(dlg);
		if (!e) return;
		Scene *s = dlg->s;
		VolumeSlices &v = *e->vol;
		volumeSetMode(v, on ? 3 : 0);
		const bool fit = on && v.sameUnits && !v.onGlobe;                // a skull is not a tenth as tall as it is wide: true proportions, the first time
		if (fit) {
			v.sameUnits = false;                       // from here on the height is the user's (the cyan cone)
			v.hk = std::clamp(s->xfac / sceneZRefForExtra(s, *e), kHhMin, kHhMax);
		}
		volumeRefresh(s, *e);
		dlg->applyMode(v);
		if (!fit) return;
		applyVE(s);
		s->ren->ResetCamera(e->actor->GetBounds());
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	});
	for (int i = 0; i < 3; i++) {
		static const char *names[3] = { "From", "To", "Density" };
		static const char *tips[3] = {
			"The value where the volume starts to be seen: on this side of it everything is transparent.",
			"The value from which the volume is solid. Put it below From to see the LOW values instead of the high ones.",
			"How quickly the volume hides what is behind it: low = glass, high = a solid surface." };
		const int y = m + pitch * (i + 1);
		dlg->solidLab[i] = new QLabel(names[i], dlg);
		dlg->solidLab[i]->setGeometry(m, y, 88, rowH);
		dlg->solidSl[i] = new QSlider(Qt::Horizontal, dlg);
		dlg->solidSl[i]->setObjectName(QString("volumeSolid%1").arg(i));
		dlg->solidSl[i]->setRange(0, i == 2 ? 100 : 1000);
		dlg->solidSl[i]->setGeometry(VolumeSlicesDlg::kSlX, y, 232, rowH);
		dlg->solidSl[i]->setToolTip(wrappedTooltip(tips[i]));
		dlg->solidVal[i] = new QLabel(dlg);
		dlg->solidVal[i]->setGeometry(VolumeSlicesDlg::kValX, y, W - VolumeSlicesDlg::kValX - m, rowH);
		QObject::connect(dlg->solidSl[i], &QSlider::valueChanged, dlg, [dlg, i](int k) {
			ExtraObj *e = volumeDlgTarget(dlg);
			if (!e) return;
			VolumeSlices &v = *e->vol;
			if (i == 2) v.solidDensity = k;
			else (i ? v.solidHi : v.solidLo) = v.vmin + (v.vmax - v.vmin) * k / 1000.0;
			dlg->syncSolid(v);
			if (dlg->s->widget && dlg->s->widget->renderWindow()) dlg->s->widget->renderWindow()->Render();
		});
	}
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
		dlg->val[a]->setGeometry(VolumeSlicesDlg::kValX, y, W - VolumeSlicesDlg::kValX - m - (a < 2 ? VolumeSlicesDlg::kPolarW + 4 : 0), rowH);
		if (a < 2) {
			// POLAR SECTION, at the right end of the Longitude and Latitude rows: opens THIS vertical slice in a window of
			// its own as a polar plot (a wedge of the globe: surface on the outer arc, the core-mantle boundary on the inner
			// one), with its GMT.jl script, for plots like the published tomography cross sections.
			auto *pb = new QToolButton(dlg);
			dlg->polarBtn[a] = pb;
			pb->setObjectName(QString("volumePolar%1").arg(a));
			pb->setCheckable(true);
			pb->setAutoRaise(false);
			pb->setGeometry(W - m - VolumeSlicesDlg::kPolarW, y + 1, VolumeSlicesDlg::kPolarW, rowH - 2);
			QPixmap pm(40, 40);
			pm.fill(Qt::transparent);
			QPainter p(&pm);
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setPen(QPen(QColor(40, 40, 40), 2.0));
			p.setBrush(QColor(120, 170, 230));
			QPainterPath wedge;                                                   // an annular sector: the globe's section
			wedge.arcMoveTo(QRectF(4, 4, 32, 32), 55);
			wedge.arcTo(QRectF(4, 4, 32, 32), 55, 70);                            // outer arc (the surface)
			wedge.arcTo(QRectF(13, 13, 14, 14), 125, -70);                        // inner arc back (the core-mantle boundary)
			wedge.closeSubpath();
			p.drawPath(wedge);
			p.end();
			pb->setIcon(QIcon(pm));
			pb->setIconSize(QSize(18, 18));
			pb->setToolTip(wrappedTooltip(QString("Show this %1 slice as a POLAR section in a panel of its own, on the right of "
			                                      "this window: a wedge of the globe, the surface on the outer arc and the "
			                                      "core-mantle boundary on the inner one. The sliders move it live. Press again to "
			                                      "close it. Right-click for the plot script (Plot with GMT.jl). "
			                                      "Earth models only.").arg(a == 0 ? "longitude" : "latitude")));
			QObject::connect(pb, &QToolButton::clicked, dlg, [dlg, a]() {
				ExtraObj *e = volumeDlgTarget(dlg);
				if (!e) return;
				if (polarPanelAxis(dlg->s, e->tag) == a) polarPanelClose(dlg->s);      // the same button again: put it away
				else polarPanelOpen(dlg->s, e->tag, a);
				e = volumeDlgTarget(dlg);                  // opening may add the base map image, which reallocates s->extras: `e` is stale
				if (e) dlg->syncPolar(*e);
			});
			pb->setContextMenuPolicy(Qt::CustomContextMenu);
			QObject::connect(pb, &QToolButton::customContextMenuRequested, dlg, [dlg, a, pb](const QPoint &pos) {
				ExtraObj *e = volumeDlgTarget(dlg);
				if (!e || !pb->isEnabled()) return;
				QMenu m(dlg);
				QAction *aScript = m.addAction("Plot with GMT.jl…");
				aScript->setEnabled(polarPanelAxis(dlg->s, e->tag) == a);       // the script is of what the panel shows
				QAction *aMap = m.addAction("Show surface map on top");
				aMap->setCheckable(true);
				aMap->setChecked(polarPanelMapOn(dlg->s));
				aMap->setToolTip(wrappedTooltip("A patch of the real surface (the volume's base map) drawn in perspective on the wedge's outer arc, "
				                                "behind the section, to show its geographic setting."));
				QMenu *depthMenu = m.addMenu("Surface map depth");               // how far the map reaches behind the section (also Ctrl + wheel over the panel)
				QActionGroup *depthGroup = new QActionGroup(depthMenu);
				const double depths[5] = { 0.04, 0.08, 0.15, 0.3, 0.5 };
				const char *depthNames[5] = { "Very thin", "Thin", "Medium", "Thick", "Thicker" };
				QAction *depthAct[5];
				for (int i = 0; i < 5; ++i) {
					depthAct[i] = depthMenu->addAction(depthNames[i]);
					depthAct[i]->setCheckable(true);
					depthAct[i]->setActionGroup(depthGroup);
					depthAct[i]->setChecked(std::fabs(polarPanelMapDepth(dlg->s) - depths[i]) < 0.005);
				}
				depthMenu->setEnabled(polarPanelMapOn(dlg->s));
				QAction *chosen = m.exec(pb->mapToGlobal(pos));
				for (int i = 0; i < 5; ++i)
					if (chosen == depthAct[i]) polarPanelSetMapDepth(dlg->s, depths[i]);
				if (chosen == aScript) {
					volumeSectionScript(dlg->s, QString::fromStdString(e->name), a, polarPanelKr(dlg->s));
				}
				else if (chosen == aMap) {
					polarPanelSetMap(dlg->s, aMap->isChecked());
				}
				polarDialogSync(dlg->s);                                    // the dialog's own surface map row shows what the menu just set
			});
		}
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
	{	// THE SURFACE MAP ROW, under the three slice rows: a checkbox (the map on the polar panel's outer arc, shown or not) and a
		// slider (how wide it is, as a percentage of the section's length). The same two controls the polar button's right-click
		// menu and Ctrl + wheel over the panel move; every one of them leaves the others showing the truth (polarDialogSync).
		const int y = m + pitch * 4;
		dlg->mapChk = new QCheckBox("Surface", dlg);
		dlg->mapChk->setObjectName("volumeSurfaceMap");
		dlg->mapChk->setGeometry(m, y, 90, rowH);
		dlg->mapChk->setToolTip(wrappedTooltip("Show the real surface (the volume's base map) in perspective on the polar section's outer arc, "
		                                       "to show the section's geographic setting. Earth models, polar panel."));
		dlg->mapSl = new QSlider(Qt::Horizontal, dlg);
		dlg->mapSl->setObjectName("volumeSurfaceMapWidth");
		dlg->mapSl->setRange(2, 150);
		dlg->mapSl->setGeometry(VolumeSlicesDlg::kSlX, y, 232, rowH);
		dlg->mapSl->setToolTip(wrappedTooltip("How wide the surface map is, behind the polar section, as a percentage of the section's length. "
		                                      "Ctrl + wheel over the polar panel moves the same value."));
		dlg->mapVal = new QLabel(dlg);
		dlg->mapVal->setGeometry(VolumeSlicesDlg::kValX, y, W - VolumeSlicesDlg::kValX - m, rowH);
		QObject::connect(dlg->mapChk, &QCheckBox::toggled, dlg, [dlg](bool on) {
			polarPanelSetMap(dlg->s, on);
			polarDialogSync(dlg->s);
		});
		QObject::connect(dlg->mapSl, &QSlider::valueChanged, dlg, [dlg](int k) {
			polarPanelSetMapDepth(dlg->s, k / 100.0);
			dlg->mapVal->setText(QString("%1 %").arg(k));
		});
	}
	dlg->setFixedSize(W, m + pitch * 5 + m);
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
	{                                                                         // the 3-D view of a volume looks from azimuth 200, a COMPASS bearing: the camera stands south-south-west of the model, north is away from the user
		vtkCamera *cam = s->ren ? s->ren->GetActiveCamera() : nullptr;
		double p3[3], f3[3];
		if (cam) {
			cam->GetPosition(p3);  cam->GetFocalPoint(f3);
			const double dx = p3[0] - f3[0], dy = p3[1] - f3[1], dz = p3[2] - f3[2], hr = std::sqrt(dx * dx + dy * dy), r = std::sqrt(hr * hr + dz * dz);
			if (hr > 1e-9 * r && std::atan2(dz, hr) < 85.0 * vtkMath::Pi() / 180.0) {      // a top-down map has no azimuth to turn
				const double a = 200.0 * vtkMath::Pi() / 180.0;
				cam->SetPosition(f3[0] + hr * std::sin(a), f3[1] + hr * std::cos(a), p3[2]);
				cam->SetViewUp(0.0, 0.0, 1.0);
				s->ren->ResetCameraClippingRange();
				if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
			}
		}
	}
	dlg->raise();  dlg->activateWindow();                                     // the dialog opens ON SCREEN, never parked
}
