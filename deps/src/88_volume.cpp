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

// The slices that are switched on, as ONE polydata carrying the model's values (the actor's LUT colours
// them). LATTICE mode: each slice is the rectilinear grid's own node plane at that index -- exact
// values, no cut. CUT mode (`v.ds`): an axis-aligned plane at the slider's position cuts the dataset,
// and the values on the cut are interpolated inside the cells it crosses -- the data is never resampled.
static vtkSmartPointer<vtkPolyData> volumeSlicesPD(const VolumeSlices &v) {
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
	map->SetInputData(volumeSlicesPD(*ex.vol));
	applySurfStyle(s, ex.actor.Get());   // the new planes go through the layer's own light (THE bake)
	// Lines clamped to the ground stand on THIS model's depth slice (groundZAt, 55_lineprops.cpp): it
	// may just have moved, so every clamped line is laid again through the one drape.
	for (auto &o : s->overlays)
		if (o.clamped) o.drapeSrcMTime = 0;
	for (auto &pg : s->polys)
		pg.drapeSig = (size_t)-1;
	sceneRedrapeClamped(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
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
	// Show the volume `ex`'s OWN slice state, without firing anything: that state is already on screen.
	void retarget(ExtraObj &ex) {
		tag = ex.tag;
		const VolumeSlices &v = *ex.vol;
		const bool geog = ex.geog != 0;
		setWindowTitle(QString("Volume slices — %1").arg(QString::fromStdString(ex.name)));
		head->setText(QString::fromStdString(v.label));
		const QString names[3] = { geog ? "Longitude" : "X", geog ? "Latitude" : "Y", QString::fromStdString(v.zname) };
		for (int a = 0; a < 3; a++) {
			QSignalBlocker b1(chk[a]), b2(sl[a]);
			chk[a]->setText(names[a]);
			chk[a]->setChecked(v.on[a]);
			sl[a]->setRange(0, v.n[a] - 1);
			sl[a]->setValue(v.at[a]);
			val[a]->setText(volumeSliceText(v, a, geog));
		}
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
	const int W = 460, rowH = 26, pitch = 32, m = 11;
	dlg->head = new QLabel(dlg);
	dlg->head->setGeometry(m, m, W - 2 * m, rowH);
	for (int a = 0; a < 3; a++) {
		const int y = m + pitch * (a + 1);
		dlg->chk[a] = new QCheckBox(dlg);
		dlg->chk[a]->setObjectName(QString("volumeSliceOn%1").arg(a));
		dlg->chk[a]->setGeometry(m, y, 90, rowH);
		dlg->sl[a] = new QSlider(Qt::Horizontal, dlg);
		dlg->sl[a]->setObjectName(QString("volumeSlice%1").arg(a));
		dlg->sl[a]->setGeometry(m + 95, y, 250, rowH);
		dlg->val[a] = new QLabel(dlg);
		dlg->val[a]->setGeometry(m + 352, y, W - m - 352 - m, rowH);
		QObject::connect(dlg->chk[a], &QCheckBox::toggled, dlg, [dlg, a](bool on) {
			ExtraObj *e = volumeDlgTarget(dlg);
			if (!e) return;
			e->vol->on[a] = on;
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
