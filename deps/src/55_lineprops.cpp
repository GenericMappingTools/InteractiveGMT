// ============================================================================
//  Line Properties tool — a shared, extensible dialog for every line-like scene
//  object (the profile track, GMTdataset line overlays, drawn polygons).
//
//  It supersedes the old per-line context-menu property entries: those menus now
//  just open this dialog ("Line properties…"). The same dialog is reachable from a
//  right-click on the line in the 3-D view OR a right-click on the object's row in
//  the Scene Objects list. Add a new property by adding one row to the QFormLayout
//  in showLineProperties — every line type picks it up.
// ============================================================================

// Current solid/dashed/dotted style of a line object (so the dialog opens on the right value).
static int lineCurrentStyle(Scene *s, const LineRef &lr) {
	if (lr.kind == LK_Profile) return s->profStyle;
	if (lr.kind == LK_Overlay)
		for (auto &o : s->overlays) if (o.actor.Get() == lr.actor) return o.lineStyle;
	return 0;                                            // polygons: solid only for now
}

// Apply solid(0)/dashed(1)/dotted(2) to a line object. Each kind stipples differently: overlays
// go through applyLineStyle (per-overlay stipple texture); the profile rebuilds its own stripe on
// s->profPD; polygons stay solid (their draped geometry is rebuilt on every vertex edit, which
// would drop a stipple). Centralised here so the dialog is style-agnostic.
static void lineApplyStyle(Scene *s, const LineRef &lr, int style) {
	vtkActor *a = lr.actor;
	if (!a) return;
	if (lr.kind == LK_Overlay) { applyLineStyle(s, a, style); return; }
	if (lr.kind == LK_Polygon) {                         // polygon: solid only
		a->SetTexture(nullptr);
		if (s->widget) s->widget->renderWindow()->Render();
		return;
	}
	// LK_Profile — mirror the stipple path computeProfile / the old menu used.
	if (!s->profPD) return;
	s->profStyle = style;
	if (style == 0) {
		a->SetTexture(nullptr);
		s->profPD->GetPointData()->SetTCoords(nullptr);
		a->GetProperty()->SetOpacity(1.0);
		s->profStripe = nullptr;
	}
	else {
		double sc[3]; a->GetScale(sc);
		double b[6]; s->profPD->GetBounds(b);
		const double ex = (b[1]-b[0])*sc[0], ey = (b[3]-b[2])*sc[1];
		double diag = std::sqrt(ex*ex + ey*ey);
		if (!(diag > 0.0)) diag = 1.0;
		const double onFrac = (style == 1) ? 0.5 : 0.18;   // dotted = short on -> a dot
		const double nDiv   = (style == 1) ? 100.0 : 260.0;
		setStippleTCoords(s->profPD, sc, diag / nDiv);
		double c[3]; a->GetProperty()->GetColor(c);
		s->profStripe = makeStripeTex(onFrac, c[0], c[1], c[2]);
		a->SetTexture(s->profStripe);
		a->GetProperty()->SetOpacity(0.999);               // force translucent pass so alpha gaps show
	}
	if (auto *mm = vtkPolyDataMapper::SafeDownCast(a->GetMapper())) mm->Modified();
	if (s->widget) s->widget->renderWindow()->Render();
}

// ONE COLOUR PER SEGMENT on an overlay (Overlay::segRGB): `rgb` = nseg*3 bytes, one colour per segment
// in segment order, painted on that segment's line cell; nullptr = back to the overlay's one line
// colour. Each line cell is matched to its segment by its first point (addOverlay skips a segment of
// a lone point and a contour's label gaps split one segment into several cells, so the cell index is
// not the segment index). The colours ride the polydata's cell data, which every filter between it
// and the mapper (tube, clamp) carries through.
static void overlaySetSegColors(Scene *s, Overlay &o, const unsigned char *rgb) {
	if (!s || !o.actor || !o.baseLine) return;
	vtkPolyDataMapper *mp = vtkPolyDataMapper::SafeDownCast(o.actor->GetMapper());
	if (!rgb || o.nseg <= 0 || (int)o.segoff.size() != o.nseg + 1) {
		o.segRGB.clear();
		o.baseLine->GetCellData()->RemoveArray("segRGB");
		o.baseLine->Modified();
		if (mp) mp->ScalarVisibilityOff();
		return;
	}
	o.segRGB.assign(rgb, rgb + (size_t)o.nseg * 3);
	vtkCellArray *lines = o.baseLine->GetLines();
	const vtkIdType nc = o.baseLine->GetNumberOfCells();
	vtkNew<vtkUnsignedCharArray> col;
	col->SetName("segRGB");
	col->SetNumberOfComponents(3);
	col->SetNumberOfTuples(nc);
	const vtkIdType nVerts = o.baseLine->GetNumberOfVerts();   // cell order: verts, then lines
	for (vtkIdType c = 0; c < nc; ++c) col->SetTypedTuple(c, rgb);
	if (lines) {
		vtkNew<vtkIdList> ids;
		for (vtkIdType c = 0; c < lines->GetNumberOfCells(); ++c) {
			lines->GetCellAtId(c, ids);
			if (ids->GetNumberOfIds() < 1) continue;
			const int p = (int)ids->GetId(0);
			const auto it = std::upper_bound(o.segoff.begin(), o.segoff.end(), p);
			const int k = (int)(it - o.segoff.begin()) - 1;
			if (k >= 0 && k < o.nseg) col->SetTypedTuple(nVerts + c, rgb + (size_t)3 * k);
		}
	}
	o.baseLine->GetCellData()->AddArray(col);
	o.baseLine->Modified();
	if (mp) {
		mp->ScalarVisibilityOn();
		mp->SetScalarModeToUseCellFieldData();
		mp->SelectColorArray("segRGB");
		mp->SetColorModeToDirectScalars();
	}
}

// The dialog. Live-applies every change to the actor; add a row to extend it.
static void showLineProperties(Scene *s, const LineRef &lr) {
	if (!s || !lr.actor) return;
	vtkActor *a = lr.actor;
	QDialog dlg(s->win);
	dlg.setWindowTitle("Line Properties");
	QFormLayout *form = new QFormLayout(&dlg);

	// --- Colour: a swatch button that opens QColorDialog ---------------------
	double c0[3]; a->GetProperty()->GetColor(c0);
	QPushButton *colBtn = new QPushButton(&dlg);
	auto paintSwatch = [colBtn](const QColor &q) {
		colBtn->setStyleSheet(QString("background:%1; min-width:64px;").arg(q.name()));
	};
	paintSwatch(QColor(int(c0[0]*255), int(c0[1]*255), int(c0[2]*255)));
	QObject::connect(colBtn, &QPushButton::clicked, [&dlg, s, lr, a, paintSwatch]() {
		double c[3]; a->GetProperty()->GetColor(c);
		QColor q = QColorDialog::getColor(QColor(int(c[0]*255), int(c[1]*255), int(c[2]*255)),
										  &dlg, "Line color");
		if (!q.isValid()) return;
		a->GetProperty()->SetColor(q.redF(), q.greenF(), q.blueF());
		// A line painted ONE COLOUR PER SEGMENT (river systems) takes the picked colour as a whole: the
		// segment colours go, or this button would change a colour nobody can see.
		if (lr.kind == LK_Overlay)
			for (auto &o : s->overlays) if (o.actor.Get() == a && !o.segRGB.empty()) overlaySetSegColors(s, o, nullptr);
		paintSwatch(q);
		lineApplyStyle(s, lr, lineCurrentStyle(s, lr));    // refresh the stipple colour if dashed/dotted
		if (s->widget) s->widget->renderWindow()->Render();
	});
	form->addRow("Color", colBtn);

	// --- Width ---------------------------------------------------------------
	// One underlying VTK line width (pixels), exposed BOTH in pixels and in POINTS (the cartographic
	// / GMT pen unit). px = pt · dpi/72; the two boxes stay in two-way sync. A guard flag stops the
	// programmatic setValue of one box from recursing back into the other.
	double dpi = 72.0;
	if (s->widget && s->widget->renderWindow() && s->widget->renderWindow()->GetDPI() > 0)
		dpi = s->widget->renderWindow()->GetDPI();
	const double pxPerPt = dpi / 72.0;
	auto wGuard = std::make_shared<bool>(false);

	QDoubleSpinBox *wBox = new QDoubleSpinBox(&dlg);
	wBox->setRange(0.5, 40.0); wBox->setSingleStep(0.5); wBox->setDecimals(1);
	wBox->setValue(a->GetProperty()->GetLineWidth());

	QDoubleSpinBox *wptBox = new QDoubleSpinBox(&dlg);
	wptBox->setRange(0.25, 30.0); wptBox->setSingleStep(0.25); wptBox->setDecimals(2);
	wptBox->setValue(a->GetProperty()->GetLineWidth() / pxPerPt);

	QObject::connect(wBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
		[s, a, wptBox, pxPerPt, wGuard](double w) {
			if (*wGuard) return;
			*wGuard = true;
			overlaySetLineWidthByActor(s, a, w);   // a tube changes RADIUS, a line changes width
			wptBox->setValue(w / pxPerPt);
			*wGuard = false;
			if (s->widget) s->widget->renderWindow()->Render();
		});
	QObject::connect(wptBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
		[s, a, wBox, pxPerPt, wGuard](double pt) {
			if (*wGuard) return;
			*wGuard = true;
			const double w = pt * pxPerPt;
			overlaySetLineWidthByActor(s, a, w);
			wBox->setValue(w);
			*wGuard = false;
			if (s->widget) s->widget->renderWindow()->Render();
		});
	form->addRow("Width (px)", wBox);
	form->addRow("Width (points)", wptBox);

	// --- Style (solid / dashed / dotted) -------------------------------------
	QComboBox *stBox = new QComboBox(&dlg);
	stBox->addItems(QStringList() << "Solid" << "Dashed" << "Dotted");
	stBox->setCurrentIndex(lineCurrentStyle(s, lr));
	if (lr.kind == LK_Polygon) stBox->setEnabled(false);   // polygon outlines: solid only for now
	QObject::connect(stBox, QOverload<int>::of(&QComboBox::currentIndexChanged), [s, lr](int idx) {
		lineApplyStyle(s, lr, idx);
	});
	form->addRow("Style", stBox);

	// --- Render as tubes -----------------------------------------------------
	QCheckBox *tubeBox = new QCheckBox(&dlg);
	tubeBox->setChecked(a->GetProperty()->GetRenderLinesAsTubes());
	QObject::connect(tubeBox, &QCheckBox::toggled, [s, a, wBox](bool on) {
		a->GetProperty()->SetRenderLinesAsTubes(on);
		if (on) {                                          // tube = shaded round cross-section
			a->GetProperty()->LightingOn();
			a->GetProperty()->SetInterpolationToPhong();
			a->GetProperty()->SetAmbient(0.25); a->GetProperty()->SetDiffuse(0.8);
			a->GetProperty()->SetSpecular(0.3); a->GetProperty()->SetSpecularPower(20.0);
			if (a->GetProperty()->GetLineWidth() < 10.0) { overlaySetLineWidthByActor(s, a, 10.0); wBox->setValue(10.0); }
		}
		else a->GetProperty()->LightingOff();
		if (s->widget) s->widget->renderWindow()->Render();
	});
	form->addRow("Render as tubes", tubeBox);

	// --- Opacity -------------------------------------------------------------
	QDoubleSpinBox *opBox = new QDoubleSpinBox(&dlg);
	opBox->setRange(0.05, 1.0); opBox->setSingleStep(0.05); opBox->setDecimals(2);
	opBox->setValue(a->GetProperty()->GetOpacity());
	QObject::connect(opBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [s, a](double v) {
		a->GetProperty()->SetOpacity(v);
		if (s->widget) s->widget->renderWindow()->Render();
	});
	form->addRow("Opacity", opBox);

	// --- Fill (closed polygons / rectangles only) ----------------------------
	// A closed ring carries a FILLED FACE whose colour and transparency are INDEPENDENT of the
	// outline above. Default fill opacity is 0 (no fill) so the historic outline-only look is kept
	// until the user dials it up here. Open lines / polylines have no fill, so these rows are absent.
	if (lineClosedRing(s, lr)) {
		const int pi0 = polyIndexOfActor(s, a);
		if (pi0 >= 0) {
			double f0[3]; { Polygon &pg = s->polys[pi0]; f0[0]=pg.fillColor[0]; f0[1]=pg.fillColor[1]; f0[2]=pg.fillColor[2]; }

			QPushButton *fillBtn = new QPushButton(&dlg);
			auto paintFill = [fillBtn](const QColor &q) {
				fillBtn->setStyleSheet(QString("background:%1; min-width:64px;").arg(q.name()));
			};
			paintFill(QColor(int(f0[0]*255), int(f0[1]*255), int(f0[2]*255)));
			QObject::connect(fillBtn, &QPushButton::clicked, [&dlg, s, a, paintFill]() {
				const int pi = polyIndexOfActor(s, a);
				if (pi < 0) return;
				Polygon &pg = s->polys[pi];
				QColor q = QColorDialog::getColor(QColor(int(pg.fillColor[0]*255), int(pg.fillColor[1]*255),
				                                         int(pg.fillColor[2]*255)), &dlg, "Fill color");
				if (!q.isValid()) return;
				pg.fillColor[0]=q.redF(); pg.fillColor[1]=q.greenF(); pg.fillColor[2]=q.blueF();
				if (pg.fill) pg.fill->GetProperty()->SetColor(pg.fillColor[0], pg.fillColor[1], pg.fillColor[2]);
				paintFill(q);
				if (s->widget) s->widget->renderWindow()->Render();
			});
			form->addRow("Fill color", fillBtn);

			// Fill transparency: 0 = none (no fill drawn) … 1 = opaque. Independent of the outline opacity.
			QDoubleSpinBox *fopBox = new QDoubleSpinBox(&dlg);
			fopBox->setRange(0.0, 1.0); fopBox->setSingleStep(0.05); fopBox->setDecimals(2);
			fopBox->setValue(s->polys[pi0].fillOpacity);
			QObject::connect(fopBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [s, a](double v) {
				const int pi = polyIndexOfActor(s, a);
				if (pi < 0) return;
				Polygon &pg = s->polys[pi];
				pg.fillOpacity = v;
				if (pg.fill) {
					pg.fill->GetProperty()->SetOpacity(v);
					pg.fill->SetVisibility((v > 0.0 && pg.line && pg.line->GetVisibility()) ? 1 : 0);
				}
				if (s->widget) s->widget->renderWindow()->Render();
			});
			form->addRow("Fill opacity", fopBox);
		}
	}

	QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
	QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::accept);
	QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	form->addRow(bb);

	dlg.exec();
}

// Collect a line object's polylines in TRUE coords (one inner vector per polyline cell).
// Polygon -> its closed ring; profile -> the draped track; overlay -> each polyline cell.
static void lineGatherPolylines(Scene *s, const LineRef &lr,
								std::vector<std::vector<std::array<double,3>>> &out) {
	out.clear();
	if (lr.kind == LK_Polygon) {
		for (auto &pg : s->polys) if (pg.line.Get() == lr.actor) { out.push_back(pg.v); break; }
	}
	else if (lr.kind == LK_Profile) {
		if (s->profPD && s->profPD->GetPoints()) {
			vtkPoints *pts = s->profPD->GetPoints();
			std::vector<std::array<double,3>> pl;
			for (vtkIdType i = 0; i < pts->GetNumberOfPoints(); ++i) {
				double p[3]; pts->GetPoint(i, p); pl.push_back({ p[0], p[1], p[2] });
			}
			out.push_back(pl);
		}
	}
	else {                                               // overlay (line OR points mode): walk each
		// stored SEGMENT via ov.segoff -- set unconditionally by addOverlay for both modes, so this is
		// the ONE way to recover an overlay's segments regardless of how its polydata stores cells. A
		// points-mode overlay (vtkPolyData::SetVerts, no SetLines at all) has ZERO line cells, so the
		// old GetLines()-traversal silently produced an empty `out` for every points-mode overlay (a
		// SHAPENC Point ensemble, "Convert to points", ...) -- "Show data table..." did nothing, no
		// error. ov.segoff/nseg already carry the same segment boundaries GetLines() would have
		// walked, so reading them directly works for either mode with no branch, instead of a second
		// points-only traversal bolted on next to this one.
		for (auto &o : s->overlays) {
			if (o.actor.Get() != lr.actor || !o.baseLine) continue;
			vtkPoints *pts = o.baseLine->GetPoints();
			if (pts && o.nseg > 0 && (int)o.segoff.size() == o.nseg + 1) {
				for (int k = 0; k < o.nseg; ++k) {
					const int a = o.segoff[k], z = o.segoff[k + 1];
					if (z <= a) continue;
					std::vector<std::array<double,3>> pl;
					for (int i = a; i < z; ++i) {
						double p[3]; pts->GetPoint(i, p); pl.push_back({ p[0], p[1], p[2] });
					}
					out.push_back(pl);
				}
			}
			break;
		}
	}
}

// Write the gathered polylines as a multisegment table. 2D = x y (corners). 3D = x y z, each
// segment subdivided (one sub-point per grid node) with z INTERPOLATED from the grid below
// (sampleZ); off a grid, the stored vertex z is used. Multi-segment uses GMT '>' headers.
// The table's TEXT — the one place the 2-D/3-D formatting lives, so the file writer below and the
// Save dialog's "Copy to Clipboard" can never emit different numbers.
static QString lineTableText(Scene *s, const std::vector<std::vector<std::array<double,3>>> &polylines,
							 bool threeD) {
	QString txt;
	QTextStream out(&txt);
	out.setRealNumberPrecision(15);   // QTextStream's default is 6 digits: a re-read track (the profile's
	                                  // distances) would be measured on rounded coordinates
	const bool haveGrid = !s->gridZ.empty();
	double spacing = 0.0;                                // grid node spacing for the 3-D subdivision
	if (haveGrid) {
		const double sx = std::abs(s->gdx), sy = std::abs(s->gdy);
		spacing = (sx > 0 && sy > 0) ? std::min(sx, sy) : std::max(sx, sy);
	}
	const bool multi = polylines.size() > 1;
	for (auto &pl : polylines) {
		if (pl.empty()) continue;
		if (multi) out << ">\n";                         // GMT multisegment header
		if (!threeD) {
			for (auto &p : pl) out << p[0] << '\t' << p[1] << '\n';   // 2D: corners only
			continue;
		}
		const int m = (int)pl.size();                    // 3D: subdivide + interpolate z from the grid
		for (int i = 0; i < m - 1; ++i) {
			const auto &a = pl[i];
			const auto &b = pl[i + 1];
			const double dx = b[0] - a[0], dy = b[1] - a[1];
			const double dist = std::hypot(dx, dy);
			int nsub = 1;
			if (haveGrid && spacing > 0.0 && dist > 0.0)
				nsub = std::clamp((int)std::ceil(dist / spacing), 1, 20000);
			for (int k = 0; k < nsub; ++k) {             // a..(b exclusive); next segment writes b
				const double t = (double)k / nsub;
				const double x = a[0] + t * dx, y = a[1] + t * dy;
				double z = a[2] + t * (b[2] - a[2]);     // fallback: linear along the chord
				if (haveGrid) { const double h = sampleZ(s, x, y); if (!std::isnan(h)) z = h; }
				out << x << '\t' << y << '\t' << z << '\n';
			}
		}
		const auto &last = pl[m - 1];                    // the final vertex
		double z = last[2];
		if (haveGrid) { const double h = sampleZ(s, last[0], last[1]); if (!std::isnan(h)) z = h; }
		out << last[0] << '\t' << last[1] << '\t' << z << '\n';
	}
	return txt;
}

static bool lineWriteTable(Scene *s, const std::vector<std::vector<std::array<double,3>>> &polylines,
						   bool threeD, const QString &path) {
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
	QTextStream out(&f);
	QString txt = lineTableText(s, polylines, threeD);
	// The window's CRS rides in the first segment header, `> "+proj=…"`: a bare x y table says nothing of
	// what its numbers are. `_header_crs!` (drop.jl) reads it back as the dataset's CRS.
	if (!s->crsProj4.empty()) {
		const QString h = "> \"" + QString::fromStdString(s->crsProj4) + "\"";
		txt = txt.startsWith(">\n") ? h + txt.mid(1) : h + "\n" + txt;
	}
	out << txt;
	f.close();
	return true;
}

// Save a line/polygon. The user picks 2D (x y) or 3D (x y z, grid-interpolated), then a file. A
// plain table extension (.txt/.dat) is written directly; an OGR vector extension (.gpkg/.shp/.kml)
// is written by handing a temp table to GMT.gmtwrite in Julia (the C++ viewer has no GMT) — GMT
// picks the format from the extension. `g_juliaEval` is the in-process bridge to the host session.
// Is this element PURE 2-D data — its source had x,y only, and every z it carries is the renderer's
// 0 filler (Overlay::zIsPlaceholder / Polygon::zIsPlaceholder)? The ONE test for it: the data table
// shows no Z column for it, and "Save line/polygon…" saves it as x,y only.
static bool lineSourceIsXY(Scene *s, const LineRef &lr) {
	if (lr.kind == LK_Overlay) {
		for (const auto &o : s->overlays) if (o.actor.Get() == lr.actor) return o.zIsPlaceholder;
		return false;
	}
	if (lr.kind == LK_Polygon)
		for (const auto &pg : s->polys)
			if (pg.line.Get() == lr.actor || pg.fill.Get() == lr.actor) return pg.zIsPlaceholder;
	return false;
}

// Does "Save line/polygon…" offer the 3-D (x y z) choice for this element? The save dialog and its
// test hook both ask here.
static bool lineSaveOffers3D(Scene *s, const LineRef &lr,
                             const std::vector<std::vector<std::array<double,3>>> &polylines) {
	// A 3-D save needs a z to save: a grid under the line (z sampled from it), or vertices that
	// actually carry different z's. A line drawn on a flat 2-D backdrop has neither, so the choice
	// is not offered at all — it would only write a constant third column. PURE 2-D data (a source
	// with x,y only: basin outlines, an x,y table, …) is saved as x,y and nothing else, grid under it
	// or not: a z sampled from a grid it never had is invented data.
	const bool pureXY = lineSourceIsXY(s, lr);
	bool have3D = !pureXY && !s->gridZ.empty();
	if (!have3D && !pureXY) {
		double z0 = 0.0; bool first = true;
		for (auto &pl : polylines) {
			for (auto &p : pl) {
				if (first) { z0 = p[2]; first = false; continue; }
				if (std::abs(p[2] - z0) > 1e-12) { have3D = true; break; }
			}
			if (have3D) break;
		}
	}
	return have3D;
}

static void lineSavePoints(Scene *s, const LineRef &lr) {
	std::vector<std::vector<std::array<double,3>>> polylines;
	lineGatherPolylines(s, lr, polylines);
	if (polylines.empty()) return;
	const bool isPoly = (lr.kind == LK_Polygon);
	const bool have3D = lineSaveOffers3D(s, lr, polylines);

	const QString title = isPoly ? "Save polygon" : "Save line";
	QDialog dlg(s->win);
	dlg.setWindowTitle(title);
	QVBoxLayout *v = new QVBoxLayout(&dlg);
	v->addWidget(new QLabel("Coordinates:", &dlg));
	QComboBox *combo = new QComboBox(&dlg);
	combo->addItem("2D  (x y)");
	if (have3D) { combo->addItem("3D  (x y z)"); combo->setCurrentIndex(1); }
	v->addWidget(combo);

	// No Cancel (Esc still closes): Save sits at the right end, Copy to Clipboard beside it.
	QHBoxLayout *br = new QHBoxLayout();
	QPushButton *clip = new QPushButton("Copy to Clipboard", &dlg);
	br->addWidget(clip, 0);
	br->addStretch(1);
	QPushButton *saveBtn = new QPushButton("Save", &dlg);
	saveBtn->setDefault(true);
	br->addWidget(saveBtn, 0);
	v->addLayout(br);

	QObject::connect(saveBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
	QObject::connect(clip, &QPushButton::clicked, &dlg, [&dlg, s, &polylines, combo]() {
		QApplication::clipboard()->setText(lineTableText(s, polylines, combo->currentIndex() == 1));
		if (s->win) s->win->statusBar()->showMessage("Coordinates copied to clipboard", 4000);
		dlg.reject();                                    // done — nothing to save, just close
	});
	if (dlg.exec() != QDialog::Accepted) return;
	const bool threeD = (combo->currentIndex() == 1);

	const QString defName = isPoly ? "polygon.gpkg" : "line.txt";
	QString fn = QFileDialog::getSaveFileName(s->win, isPoly ? "Save polygon" : "Save line", prefStartDir(defName),
		"GMT table (*.txt *.dat);;GeoPackage (*.gpkg);;Shapefile (*.shp);;KML (*.kml);;All files (*)");
	if (fn.isEmpty()) return;
	rememberStartDir(fn);

	const QString ext = QFileInfo(fn).suffix().toLower();
	const bool ogr = (ext == "gpkg" || ext == "shp" || ext == "kml");

	if (!ogr) {                                          // plain table -> write directly
		lineWriteTable(s, polylines, threeD, fn);
		return;
	}
	// OGR vector format: write a temp table, then GMT.gmtwrite it in Julia by the chosen extension.
	if (!g_juliaEval) {
		QMessageBox::warning(s->win, "Save",
			"Saving to .gpkg/.shp/.kml needs the Julia/GMT host (use a plain .txt here).");
		return;
	}
	const QString tmp = QDir::tempPath() + "/igmt_save_" +
						QString::number(QDateTime::currentMSecsSinceEpoch()) + ".txt";
	if (!lineWriteTable(s, polylines, threeD, tmp)) return;
	std::string cmd = "InteractiveGMT._gmtwrite_line(raw\"" + tmp.toStdString() + "\", raw\"" +
					  fn.toStdString() + "\", " + (isPoly ? "true" : "false") + ")";
	std::vector<char> buf(1 << 12);
	int n = g_juliaEval(s, cmd.c_str(), buf.data(), (int)buf.size());   // _gmtwrite_line removes the temp file
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));     // save failed -> Errors tab
}

// Find the index of the finished polygon whose actor is `a`, or -1. (s->polys can be re-found on
// every edit so a deleted/reordered polygon never gets a stale index written back.)
static int polyIndexOfActor(Scene *s, vtkActor *a) {
	for (size_t i = 0; i < s->polys.size(); ++i) if (s->polys[i].line.Get() == a) return (int)i;
	return -1;
}

// Floating data viewer for a line object: a non-modal window with a table of its vertices in TRUE
// coords. Reuses lineGatherPolylines, so it serves polygon / polyline / rect / circle / profile /
// overlay alike. Columns are #, X, Y, Z. For the drawn shapes (LK_Polygon: polygon / polyline /
// rect / circle) the X/Y/Z cells are EDITABLE: committing a cell writes the new coordinate back to
// pg.v, keeps a closed ring's duplicated first/last vertex in sync, and rebuilds + re-renders the
// outline live. Profile/overlay lines are GMT-owned, so they stay read-only. The window is its own
// top-level (no parent), deletes itself on close, and does NOT block the viewer. A "Save…" button
// calls lineSavePoints(s, lr) directly — the exact function "Save line/polygon…" uses — so there
// is one save path, not a second one reimplemented here.
// Build + show a floating, non-modal, parentless "#/coord…" data-table dialog. THE ONE shared
// builder for every "pop a table of this object's data" action in the app -- the 3-D viewer's
// per-line "Show data table…" (below) AND the X,Y plot tool's per-series "Show in Data Table"
// (65_xyplot.cpp xyShowDataTable) both call this SAME function; neither owns its own dialog/table
// construction (SACRED_LAW: same operation, same function, never a second reimplementation per
// window type). `hdr` is "#" plus one entry per data column; `cell(row,col)` returns column `col`'s
// (0-based, matching hdr[col+1]) TEXT for `row` — text, not a number, because some columns are not
// numbers (a catalog's date) and the caller is the only one that knows how its own values read.
// `editable` leaves the "#" column non-editable but opens the data cells for editing -- the caller
// wires its own cellChanged handler on the returned table, which is then a QTableWidget (write-back
// rules are caller-specific, e.g. polygon vertices vs. a read-only catalog). `onSave`, if set, adds a
// "Save…" button.
//
// A READ-ONLY table is never filled cell by cell: a QTableWidget item per cell made a 1000x1000 grid
// a million objects before the window could even appear. It is a QTableView over DataTableModel,
// which asks `cell` only for the cells being painted, so its size costs nothing. That is why `cell`
// is KEPT for the life of the window: whatever it reads must be owned by the lambda (by value or a
// shared_ptr), never a reference to a caller's local or a pointer into an element that can be
// deleted while the table is open. An editable table is still built whole (small by nature -- the
// vertices of a drawn shape, hand-placed symbols), because its cellChanged handlers edit its items.
// THE "open an X,Y plot window with one series" door (65_xyplot.cpp, #included later). The Profile
// panel's "Open in X,Y plot tool" and this table's "Plot X,Y" both go through it. `seriesName` names
// the curve (the Profile panel's is "Profile").
struct XYPlot;
class ProfilePanel;
static XYPlot *openSeriesInXYTool(const std::vector<double> &x, const std::vector<double> &y,
                                  const char *title, const char *xlabel, const char *ylabel,
                                  ProfilePanel *markFrom = nullptr, const char *seriesName = "Profile");

class DataTableModel : public QAbstractTableModel {
public:
	DataTableModel(int nrows, const QStringList &hdr, std::function<QString(int,int)> cell, bool alignRight,
	               QObject *parent)
		: QAbstractTableModel(parent), nrows_(nrows), hdr_(hdr), cell_(std::move(cell)), alignRight_(alignRight) {}
	int rowCount(const QModelIndex &p = QModelIndex()) const override { return p.isValid() ? 0 : nrows_; }
	int columnCount(const QModelIndex &p = QModelIndex()) const override { return p.isValid() ? 0 : (int)hdr_.size(); }
	QVariant data(const QModelIndex &i, int role) const override {
		if (!i.isValid()) return QVariant();
		if (role == Qt::TextAlignmentRole && alignRight_) return QVariant(Qt::AlignRight | Qt::AlignVCenter);
		if (role != Qt::DisplayRole) return QVariant();
		return i.column() == 0 ? QString::number(i.row() + 1) : cell_(i.row(), i.column() - 1);
	}
	QVariant headerData(int sec, Qt::Orientation o, int role) const override {
		if (o == Qt::Horizontal && role == Qt::DisplayRole && sec >= 0 && sec < (int)hdr_.size()) return hdr_[sec];
		return QAbstractTableModel::headerData(sec, o, role);
	}
private:
	int nrows_;
	QStringList hdr_;
	std::function<QString(int,int)> cell_;
	bool alignRight_;
};

// `matrixLook` (a grid or an image band, read-only): MATLAB's variable editor -- every data column the
// SAME narrow width, sized from a sample of cells and the x headers, compact rows, numbers right-aligned
// and cells (not rows) selected, so as many cells as possible fit on screen. The "#" and y columns
// (the first two) keep their own widths.
static QTableView *buildDataTableDialog(const QString &title, int nrows, const QStringList &hdr,
                                        const std::function<QString(int,int)> &cell,
                                        bool editable, std::function<void()> onSave,
                                        bool matrixLook, QWidget *refWin) {
	// The window the table belongs to (the iGMT window, the X,Y tool): a wide table opens up to ITS
	// width, never wider. `refWin` when the caller knows it; else the active MAIN window -- never another
	// dialog (the last table popped would cap the next one at its own width).
	QWidget *from = refWin ? refWin : qobject_cast<QMainWindow*>(QApplication::activeWindow());
	if (!from)                                            // never the SCREEN: the iGMT window on display
		for (QWidget *w : QApplication::topLevelWidgets())
			if (qobject_cast<QMainWindow*>(w) && w->isVisible()) { from = w; break; }
	QDialog *dlg = new QDialog(nullptr);                  // top-level, parentless -> truly floating
	dlg->setAttribute(Qt::WA_DeleteOnClose);
	dlg->setWindowTitle(title);
	dlg->setWindowFlag(Qt::Window, true);
	QVBoxLayout *lay = new QVBoxLayout(dlg);

	const int ncoord = hdr.size() - 1;
	QTableView *tbl = nullptr;
	if (editable) {
		QTableWidget *tw = new QTableWidget(nrows, ncoord + 1, dlg);
		tw->setHorizontalHeaderLabels(hdr);
		for (int k = 0; k < nrows; ++k) {
			QTableWidgetItem *idx = new QTableWidgetItem(QString::number(k + 1));
			idx->setFlags(idx->flags() & ~Qt::ItemIsEditable);   // the "#" column is never editable
			tw->setItem(k, 0, idx);
			for (int c = 0; c < ncoord; ++c)
				tw->setItem(k, c + 1, new QTableWidgetItem(cell(k, c)));
		}
		tbl = tw;
	}
	else {
		tbl = new QTableView(dlg);
		tbl->setModel(new DataTableModel(nrows, hdr, cell, matrixLook, tbl));
		tbl->setEditTriggers(QAbstractItemView::NoEditTriggers);
		tbl->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);   // no per-row height pass
	}
	tbl->verticalHeader()->setVisible(false);             // our "#" column already numbers the rows
	QHeaderView *hh = tbl->horizontalHeader();
	if (matrixLook && !editable) {
		tbl->setSelectionBehavior(QAbstractItemView::SelectItems);
		tbl->setWordWrap(false);
		const QFontMetrics fc(tbl->font()), fh(hh->font());
		const int pad = 10;
		int w = fc.horizontalAdvance("0.0000");
		for (int c = 2; c < (int)hdr.size(); ++c)        // the x heads (cheap: one line each)
			w = std::max(w, fh.horizontalAdvance(hdr[c]));
		const int sr = std::min(nrows, 40), sc = std::min(ncoord, 40);
		for (int r = 0; r < sr; ++r)
			for (int c = 1; c < sc; ++c)
				w = std::max(w, fc.horizontalAdvance(cell(r, c)));
		hh->setMinimumSectionSize(8);
		hh->setDefaultSectionSize(w + pad);
		tbl->verticalHeader()->setMinimumSectionSize(8);
		tbl->verticalHeader()->setDefaultSectionSize(fc.height() + 4);
		hh->setResizeContentsPrecision(200);
		tbl->resizeColumnToContents(0);
		if (ncoord > 0) tbl->resizeColumnToContents(1);
	}
	else {
		// Cells, not rows: a click on a column's header selects that COLUMN (Plot X,Y below), which
		// row selection would turn into a no-op.
		tbl->setSelectionBehavior(QAbstractItemView::SelectItems);
		hh->setResizeContentsPrecision(200);   // size columns from the first rows, not all
		tbl->resizeColumnsToContents();
	}
	lay->addWidget(tbl);

	// PLOT X,Y: the data columns picked by their headers (Ctrl+click for the second) go to the X,Y plot
	// tool -- the first one clicked is X, the second Y; a single column is plotted against the row
	// number. Read from what the table SHOWS (an edited cell included); a cell that is not a number
	// (text, a date, "missing") leaves its row out.
	auto order = std::make_shared<std::vector<int>>();    // data columns in the order they were clicked
	QObject::connect(hh, &QHeaderView::sectionClicked, tbl, [order](int sec) {
		if (sec < 1) return;                              // the "#" column is not data
		order->erase(std::remove(order->begin(), order->end(), sec), order->end());
		order->push_back(sec);
	});
	QPushButton *plotBtn = new QPushButton("Plot X,Y", dlg);
	plotBtn->setToolTip("Plot columns in the X,Y plot tool: click a column's header for Y against the row "
	                    "number, or Ctrl+click a second one -- the first clicked is X, the second Y.");
	auto selectedCols = [tbl, order]() {
		std::vector<int> sel;
		for (const QModelIndex &ix : tbl->selectionModel()->selectedColumns())
			if (ix.column() >= 1) sel.push_back(ix.column());
		std::sort(sel.begin(), sel.end());
		std::vector<int> out;
		for (int c : *order) if (std::binary_search(sel.begin(), sel.end(), c)) out.push_back(c);
		for (int c : sel) if (std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
		return out;
	};
	auto syncPlot = [plotBtn, selectedCols]() {
		const size_t n = selectedCols().size();
		plotBtn->setEnabled(n == 1 || n == 2);
	};
	syncPlot();
	QObject::connect(tbl->selectionModel(), &QItemSelectionModel::selectionChanged, plotBtn,
	                 [syncPlot](const QItemSelection &, const QItemSelection &) { syncPlot(); });
	QObject::connect(plotBtn, &QPushButton::clicked, tbl, [tbl, hdr, title, selectedCols]() {
		const std::vector<int> cols = selectedCols();
		if (cols.empty() || cols.size() > 2) return;
		QAbstractItemModel *m = tbl->model();
		const int nr = m->rowCount();
		auto num = [m](int r, int c, bool &ok) { return m->data(m->index(r, c)).toString().trimmed().toDouble(&ok); };
		std::vector<double> x, y;
		x.reserve(nr);
		y.reserve(nr);
		for (int r = 0; r < nr; ++r) {
			bool okx = true, oky = false;
			const double xv = cols.size() == 2 ? num(r, cols[0], okx) : (double)(r + 1);
			const double yv = num(r, cols.back(), oky);
			if (okx && oky && std::isfinite(xv) && std::isfinite(yv)) {
				x.push_back(xv);
				y.push_back(yv);
			}
		}
		const QString xl = cols.size() == 2 ? hdr.value(cols[0]) : QString("row"), yl = hdr.value(cols.back());
		if (x.size() < 2) {
			QMessageBox::warning(tbl->window(), "Plot X,Y",
				QString("\"%1\" against \"%2\" has fewer than two rows where both are numbers.").arg(yl, xl));
			return;
		}
		const QByteArray t = (title + " — " + yl + " vs " + xl).toUtf8(), xb = xl.toUtf8(), yb = yl.toUtf8();
		openSeriesInXYTool(x, y, t.constData(), xb.constData(), yb.constData(), nullptr, yb.constData());
	});

	QHBoxLayout *btnRow = new QHBoxLayout();
	btnRow->addWidget(plotBtn);
	btnRow->addStretch(1);
	if (onSave) {
		QPushButton *saveBtn = new QPushButton("Save…", dlg);
		btnRow->addWidget(saveBtn);
		QObject::connect(saveBtn, &QPushButton::clicked, tbl, onSave);
	}
	lay->addLayout(btnRow);

	// As wide as the columns need, up to the width of the iGMT window the table belongs to -- the WINDOW,
	// never the screen; a matrix is as tall as its rows need too, up to that window's height. It opens
	// over that window, its left edge on the window's, so a full-width table covers exactly the window.
	const int maxW = from ? from->width() : 360;
	const int maxH = from ? from->height() : 450;
	int wneed = 40 + tbl->verticalScrollBar()->sizeHint().width();
	for (int c = 0; c < std::min((int)hdr.size(), 400); ++c) wneed += tbl->columnWidth(c);
	const int wdlg = std::max(360, std::min(wneed, maxW));
	int hdlg = 450;
	if (matrixLook && !editable) {                        // a matrix wants room: as many cells as fit
		const int hneed = 90 + std::min(nrows, 400) * tbl->verticalHeader()->defaultSectionSize();
		hdlg = std::clamp(hneed, 200, std::max(200, maxH));
	}
	dlg->resize(wdlg, hdlg);
	if (from) {
		const QRect g = from->geometry();                 // client area of the iGMT window, in screen coords
		dlg->move(g.left() + (g.width() - wdlg) / 2, g.top() + std::max(0, (g.height() - hdlg) / 2));
	}
	dlg->show();                                          // non-modal: REPL + viewer stay live
	return tbl;
}

static void showLineDataTable(Scene *s, const LineRef &lr, const QString &name) {
	std::vector<std::vector<std::array<double,3>>> polylines;
	lineGatherPolylines(s, lr, polylines);
	if (polylines.empty()) return;

	// Editing writes back to a single polygon ring; only LK_Polygon has that 1:1 row<->pg.v mapping.
	const bool editable = (lr.kind == LK_Polygon && polylines.size() == 1);
	// EVERY VERTEX OF THE ELEMENT, not just its first polyline. A multi-segment element (a satellite
	// track cut at the dateline, any multi-segment import) has its data spread over all of them, and
	// counting only the first one both truncated the table and — worse — made the row count disagree
	// with the source table below, so the element's OWN columns were silently rejected and the raw
	// plotted x/y/z printed instead: a track reported as "X Y Z" with an internal world-unit Z and no
	// altitude anywhere. Single-segment elements (every editable polygon) are unchanged by this.
	std::vector<std::array<double,3>> pl;
	for (const auto &seg : polylines) pl.insert(pl.end(), seg.begin(), seg.end());
	const int nrows = (int)pl.size();
	vtkActor *actor = lr.actor;

	// Does this overlay's Z come from real source data, or is it a stored-geometry placeholder
	// (Overlay::zIsPlaceholder -- e.g. Magnetic isochrons > GPlates, a 2-column x,y export)? Only
	// LK_Overlay rows have a matching Overlay entry at all.
	Overlay *ovp = nullptr;
	if (lr.kind == LK_Overlay)
		for (auto &o : s->overlays) if (o.actor.Get() == actor) { ovp = &o; break; }

	// In flat-2D a DRAWN shape's (LK_Polygon: rectangle/polygon/circle) Z is genuinely meaningless --
	// it was drawn on the 2-D screen, z=0 by construction -- so drop that column there: #/X/Y (3) in
	// 2D, #/X/Y/Z (4) in 3D. An OVERLAY (LK_Overlay: a dropped/imported dataset, e.g. a SHAPENC point
	// cloud) is different: its Z came from the SOURCE data at import time regardless of how the
	// window happens to be displaying it right now, so hiding it in flat-2D would silently throw away
	// real input data the user explicitly asked this table to show -- always show all 3 for overlays,
	// UNLESS the source itself was 2-column and z=0 is only a placeholder (zIsPlaceholder): there is
	// no real Z to show, so never invent one.
	// Same veto for a polygon whose source had no Z (Polygon::zIsPlaceholder, gmtvtk_add_poly_full).
	// Both vetoes are lineSourceIsXY, the one test "Save line/polygon…" applies too.
	const bool showZ  = (!s->flat2d || lr.kind == LK_Overlay) && !lineSourceIsXY(s, lr);
	QStringList hdr;   hdr << "#" << "X" << "Y";   if (showZ) hdr << "Z";

	// THE SOURCE TABLE WINS. When the overlay carries the data it was built from (Overlay::dataHdr /
	// dataRows, set by whoever imported it), that is what the table shows -- ALL of its columns, under
	// their own names. The plotted x/y/z are only the three the renderer needed; a table with more
	// columns than that is not "an x,y,z line" and must not be reported as one. The fallback below is
	// for overlays that never carried a table (drawn shapes, contours, coastlines).
	const bool haveSrc = ovp && !ovp->dataRows.empty() && (int)ovp->dataRows.size() == nrows &&
	                     !ovp->dataHdr.empty();
	if (haveSrc) {
		hdr.clear();
		hdr << "#";
		for (const std::string &h : ovp->dataHdr) hdr << QString::fromStdString(h);
	}
	// Owned by the cell reader: a read-only table reads them while it is painted, long after this
	// function has returned and possibly after the overlay itself has been removed.
	auto rows = haveSrc ? std::make_shared<const std::vector<std::vector<std::string>>>(ovp->dataRows) : nullptr;
	auto plv  = std::make_shared<const std::vector<std::array<double,3>>>(std::move(pl));

	QTableWidget *tbl = qobject_cast<QTableWidget*>(buildDataTableDialog(
		name.isEmpty() ? QString("Line data") : (name + " — data"), nrows, hdr,
		[plv, rows](int row, int col) {
			if (rows) {
				const std::vector<std::string> &r = (*rows)[row];
				return (col >= 0 && col < (int)r.size()) ? QString::fromStdString(r[col]) : QString();
			}
			return QString::number((*plv)[row][col], 'g', 10);
		},
		editable && !haveSrc, [s, lr]() { lineSavePoints(s, lr); }, false, s->win));

	// Live write-back: a committed X/Y/Z cell updates pg.v and rebuilds the outline. Connected only
	// for editable (LK_Polygon) tables. cellChanged also fires when we programmatically fix a cell,
	// so a guard flag stops re-entrancy.
	if (editable && tbl) {
		std::shared_ptr<bool> guard = std::make_shared<bool>(false);
		QObject::connect(tbl, &QTableWidget::cellChanged, tbl, [s, tbl, actor, guard](int row, int col) {
			if (*guard || col < 1 || col > 3) return;        // ignore the "#" column / our own edits
			const int pi = polyIndexOfActor(s, actor);
			if (pi < 0) return;                              // polygon was deleted -> nothing to write
			Polygon &pg = s->polys[pi];
			const int n = (int)pg.v.size();
			if (row < 0 || row >= n) return;
			const int ci = col - 1;                          // X=0 / Y=1 / Z=2
			bool ok = false;
			const double val = tbl->item(row, col)->text().toDouble(&ok);
			*guard = true;
			if (!ok) {                                       // bad number -> restore the old cell text
				tbl->item(row, col)->setText(QString::number(pg.v[row][ci], 'g', 10));
				*guard = false;
				return;
			}
			pg.v[row][ci] = val;
			// Closed ring keeps first == last; mirror the partner vertex and its cell.
			if (pg.closed && n >= 2 && (pg.v.front() == pg.v.back() || row == 0 || row == n - 1)) {
				const int partner = (row == 0) ? n - 1 : (row == n - 1) ? 0 : -1;
				if (partner >= 0) {
					pg.v[partner][ci] = val;
					tbl->item(partner, col)->setText(QString::number(val, 'g', 10));
				}
			}
			*guard = false;
			polyRebuildLine(s, pg);
			if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		});
	}
}

// ---- "Nested grids" menu actions (the special tsunami rectangle; see nesting_sizes.m) ----------

// Axis-aligned bbox of the polygon at index pi.
static void nestPolyBBox(Scene *s, int pi, double &x0, double &x1, double &y0, double &y1) {
	x0 = y0 = 1e300; x1 = y1 = -1e300;
	for (auto &v : s->polys[pi].v) { x0 = std::min(x0, v[0]); x1 = std::max(x1, v[0]);
	                                 y0 = std::min(y0, v[1]); y1 = std::max(y1, v[1]); }
}

// "Show nesting info": the COMCOT/NSWING -R/-I + start/end indices (1-based) for this nested rect.
static void nestShowInfo(Scene *s, vtkActor *a) {
	const int pi = polyIndexOfActor(s, a);
	if (pi < 0) return;
	const Polygon &pg = s->polys[pi];
	double x0, x1, y0, y1; nestPolyBBox(s, pi, x0, x1, y0, y1);
	const double xi = pg.nestXi, yi = pg.nestYi;
	const long ncols = (xi > 0) ? (long)std::lround((x1 - x0) / xi) + 1 : 0;
	const long nrows = (yi > 0) ? (long)std::lround((y1 - y0) / yi) + 1 : 0;
	QString t;
	t += QString("-R%1/%2/%3/%4 -I%5/%6\n")
	         .arg(x0, 0, 'g', 12).arg(x1, 0, 'g', 12).arg(y0, 0, 'g', 12).arg(y1, 0, 'g', 12)
	         .arg(xi, 0, 'g', 12).arg(yi, 0, 'g', 12);
	t += QString("nx = %1   ny = %2\n").arg(ncols).arg(nrows);
	t += QString("x_start = %1\nx_end = %2\ny_start = %3\ny_end = %4")
	         .arg(pg.nestIx0 + 1).arg(pg.nestIx1 + 1).arg(pg.nestIy0 + 1).arg(pg.nestIy1 + 1);
	showInfoText(s->win, "Info — Nesting info", t);
}

// "Create blank grid": build a zero grid at this rect's limits/increments via the Julia/GMT host
// (the C++ viewer has no GMT) and add it to THIS SAME window as a HIDDEN extra surface — it shows
// up as an (unchecked) "Nested grid N" row in Scene Objects but is not drawn. The scene handle is
// embedded in the command so Julia adds to this exact window. Deferred a turn so the menu's event
// finishes first.
static void nestCreateBlankGrid(Scene *s, vtkActor *a) {
	const int pi = polyIndexOfActor(s, a);
	if (pi < 0) return;
	const Polygon &pg = s->polys[pi];
	double x0, x1, y0, y1; nestPolyBBox(s, pi, x0, x1, y0, y1);
	const double xi = pg.nestXi, yi = pg.nestYi;
	if (!(xi > 0 && yi > 0)) {
		if (s->win) s->win->statusBar()->showMessage("Nested grid has no cell size yet.", 4000);
		return;
	}
	if (!g_juliaEval) {
		QMessageBox::warning(s->win, "Create blank grid", "Creating a grid needs the Julia/GMT host.");
		return;
	}
	// Chain position (1-based) of THIS rect among the nested rectangles, so the grid is named to
	// follow the stack order: base grid first, then "layer1", "layer2", … inward.
	int chainIdx = 0;
	for (int j = 0; j <= pi; ++j) if (s->polys[j].nestKind == 1) ++chainIdx;
	auto num = [](double v) { return QString::number(v, 'g', 15); };
	const QString cmd = QString("InteractiveGMT._nested_blank_grid(Ptr{Cvoid}(UInt(%1)),%2,%3,%4,%5,%6,%7,%8,%9)")
	                        .arg((qulonglong)reinterpret_cast<uintptr_t>(s))
	                        .arg(num(x0)).arg(num(x1)).arg(num(y0)).arg(num(y1))
	                        .arg(num(xi)).arg(num(yi)).arg(s->hasCRS() ? "true" : "false").arg(chainIdx);
	QTimer::singleShot(0, s->win, [s, cmd]() {
		std::vector<char> buf(1 << 12);
		int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
		if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
	});
}

// "Rectangle limits (edit)…": a Mirone-style "Limits" window for ANY drawn rectangle (plain or
// "Nested grids"). The N/W/E/S boxed labels are pure layout help -- they carry no click handler --
// and there is no "Is Geographic?" checkbox (this viewer has no independent geographic flag per
// rectangle). "-R" is informational only: it builds "-RW/E/S/N" from whatever is CURRENTLY typed
// in the four edit boxes and shows it in a small popup; it never touches the rectangle. OK is the
// ONE action button -- it applies the typed limits through nestSetRect, the SAME setter a nested
// rect's vertex-drag release already uses, so a nested rect then re-quantizes via nestReflow exactly
// as dragging it would.
static void showRectLimitsDialog(Scene *s, vtkActor *a) {
	const int pi = polyIndexOfActor(s, a);
	if (pi < 0) return;
	double x0, x1, y0, y1; nestPolyBBox(s, pi, x0, x1, y0, y1);   // current W,E,S,N

	QDialog dlg(s->win);
	dlg.setWindowTitle("Limits");

	auto edit = [&dlg](double val) {
		auto *e = new QLineEdit(QString::number(val, 'g', 12), &dlg);
		e->setValidator(new QDoubleValidator(e));
		e->setAlignment(Qt::AlignHCenter);
		e->setMinimumWidth(100);
		return e;
	};
	QLineEdit *eN = edit(y1), *eW = edit(x0), *eE = edit(x1), *eS = edit(y0);

	auto compassLbl = [&dlg](const QString &t) {
		auto *l = new QLabel(t, &dlg);
		l->setFrameStyle(QFrame::Box | QFrame::Plain);
		l->setAlignment(Qt::AlignCenter);
		l->setFixedSize(26, 26);
		return l;
	};
	auto *compass = new QGridLayout();
	compass->addWidget(compassLbl("N"), 0, 1);
	compass->addWidget(compassLbl("W"), 1, 0);
	compass->addWidget(compassLbl("E"), 1, 2);
	compass->addWidget(compassLbl("S"), 2, 1);

	auto *vals = new QGridLayout();
	vals->addWidget(eN, 0, 0, 1, 2);
	vals->addWidget(eW, 1, 0);
	vals->addWidget(eE, 1, 1);
	vals->addWidget(eS, 2, 0, 1, 2);

	auto *mid = new QHBoxLayout();
	mid->addLayout(compass);
	mid->addLayout(vals, 1);

	auto *btnR = new QPushButton("-R", &dlg);
	btnR->setToolTip("Show the GMT -R option built from the current box values");
	auto *top = new QHBoxLayout();
	top->addStretch();
	top->addWidget(btnR);

	QObject::connect(btnR, &QPushButton::clicked, [&dlg, eW, eE, eS, eN]() {
		const QString rtext = QString("-R%1/%2/%3/%4")
		    .arg(eW->text().trimmed()).arg(eE->text().trimmed())
		    .arg(eS->text().trimmed()).arg(eN->text().trimmed());
		QDialog rd(&dlg);
		rd.setWindowTitle("-R");
		auto *rv = new QHBoxLayout(&rd);
		auto *rtxt = new QLineEdit(rtext, &rd);
		rtxt->setReadOnly(true);
		rtxt->setMinimumWidth(260);
		rtxt->selectAll();
		auto *rcopy = new QPushButton("Copy", &rd);
		QObject::connect(rcopy, &QPushButton::clicked, [rtext]() { QApplication::clipboard()->setText(rtext); });
		rv->addWidget(rtxt);
		rv->addWidget(rcopy);
		rd.exec();
	});

	auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);

	auto *v = new QVBoxLayout(&dlg);
	v->addLayout(top);
	v->addLayout(mid);
	v->addWidget(bb);

	if (dlg.exec() != QDialog::Accepted) return;

	bool okW = false, okE = false, okS = false, okN = false;
	const double W = eW->text().toDouble(&okW), E = eE->text().toDouble(&okE);
	const double S = eS->text().toDouble(&okS), N = eN->text().toDouble(&okN);
	if (!(okW && okE && okS && okN) || !(E > W) || !(N > S)) {
		QMessageBox::warning(s->win, "Limits", "Enter valid limits (E > W and N > S).");
		return;
	}

	const int pi2 = polyIndexOfActor(s, a);   // re-resolve: the modal exec() may have let other events run
	if (pi2 < 0) return;
	Polygon &pg = s->polys[pi2];
	nestSetRect(s, pg, W, E, S, N);         // set the ring to the new axis-aligned limits + rebuild
	if (pg.nestKind == 1) nestReflow(s);     // nested rect: re-quantize + cascade descendants (drag-release path)
	else {
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	}
}

// ---- Length / azimuth / area (CRS-aware, computed in Julia/GMT) --------------------------------
//
// Total vertex count across all of a line object's polylines.
static int lineVertexCount(Scene *s, const LineRef &lr) {
	std::vector<std::vector<std::array<double,3>>> pls;
	lineGatherPolylines(s, lr, pls);
	int n = 0; for (auto &pl : pls) n += (int)pl.size();
	return n;
}

// Total straight segments (sum of verts-1 per polyline). 1 = a single straight line -> singular
// menu labels + a single-number result; >1 = a polyline -> plural labels + a Data Viewer table.
static int lineSegmentCount(Scene *s, const LineRef &lr) {
	std::vector<std::vector<std::array<double,3>>> pls;
	lineGatherPolylines(s, lr, pls);
	int n = 0; for (auto &pl : pls) if (pl.size() >= 2) n += (int)pl.size() - 1;
	return n;
}

// Which objects get the length/azimuth + area properties: drawn polygons and imported overlay
// LINES, but ONLY when small (<=100 vertices). That single threshold excludes BOTH the coastlines
// (thousands of points) AND moderately large imported xy files — exactly the user's cut. The
// profile track is out (it has its own "Save with distance"); points/grids/images are not lines.
static bool lineMeasurable(Scene *s, const LineRef &lr) {
	if (lr.kind != LK_Overlay && lr.kind != LK_Polygon) return false;
	const int n = lineVertexCount(s, lr);
	return n >= 2 && n <= 100;
}

// Does this window hold a REAL grid to sample — not the fake 2x2 all-zero placeholder every
// vector-only empty-launcher promote uses to get framed axes without data (drop.jl's zblank=zeros(2,2)
// convention: vector overlays, Background region, the Coastlines/basemap scaffold)? `!gridZ.empty()`
// alone is true for that placeholder too (still a non-empty 4-element vector), which is why a genuine
// grid's node count is the signal — no real grid is ever exactly 2x2. ONE test, used by every menu
// entry that samples the grid ("Extract profile…" on a drawn line AND on the Ctrl-drag track), so the
// gate can never drift between them.
// A ground = what sampleActiveZ reads: the ACTIVE grid (an opened topography grid is an extra, never the
// base, in a window built from a volume or an image), else the base relief. Asking only for the base
// left "Clamp to ground" missing with ETOPO on screen, while the drape itself would have used it.
static bool sceneHasRealGrid(Scene *s) {
	if (!s) return false;
	if (s->actZ && !s->actZ->empty() && s->actNx > 2 && s->actNy > 2) return true;
	return !s->gridZ.empty() && s->gnx > 2 && s->gny > 2;
}

// THE GROUND OF A VOLUME: its HORIZONTAL (depth) slice. When the window's active layer is a volume
// (an EMC model), the surface a line is clamped to is that plane, at the depth the slices dialog has
// it -- the model has no relief, its depth slice is its floor. Off the model's footprint, or with the
// depth slice switched off, there is no ground (NaN: the vertex keeps its own z). A line drawn over a
// volume carries the volume's own z scale (Overlay::veOwner = the active layer when it was added), so
// the slice depth, in the model's own units, is the height to give it.
static const ExtraObj *activeVolumeGround(Scene *s) {
	if (!s || (s->actZ && !s->actZ->empty())) return nullptr;
	const ActiveGrid ag = resolveActiveGrid(s);
	if (!ag.valid || ag.tag < 0) return nullptr;
	for (auto &e : s->extras)
		if (e.tag == ag.tag && e.vol && e.vol->rg && e.vol->on[2]) return &e;
	return nullptr;
}

// The height of the ground under (x, y) for the clamp: the active volume's depth slice, else the
// active grid (sampleActiveZ). The one sampler every clamp/drape step in this file reads.
static double groundZAt(Scene *s, double x, double y) {
	if (const ExtraObj *e = activeVolumeGround(s)) {
		const VolumeSlices &v = *e->vol;
		double b[6];
		v.rg->GetBounds(b);
		if (x < b[0] || x > b[1] || y < b[2] || y > b[3]) return std::numeric_limits<double>::quiet_NaN();
		// THE GROUND IS THE DEPTH LAYER, in every view: the line stands on the slice and follows the Depth slider.
		// On the globe the slice's z is a radius, scaled into the body's units (VolumeSlices::globeZ, the same
		// factor its planes were given), or the line would be laid at a different radius than the layer it
		// is clamped to.
		return volumeGroundZ(v, x, y);
	}
	return sampleActiveZ(s, x, y);
}

// Something to clamp to: a grid, or a volume's depth slice.
static bool sceneHasGround(Scene *s) {
	return sceneHasRealGrid(s) || activeVolumeGround(s) != nullptr;
}

// A finished, closed polygon ring (>=4 vertices incl. the repeated first==last) — the only shape an
// "Area under polygon" makes sense for. Open polylines / rects-in-progress are excluded.
static bool lineClosedRing(Scene *s, const LineRef &lr) {
	if (lr.kind != LK_Polygon) return false;
	const int pi = polyIndexOfActor(s, lr.actor);
	return pi >= 0 && s->polys[pi].closed && s->polys[pi].v.size() >= 4;
}

// A line OVERLAY whose every segment is a closed ring (>= 4 vertices, last == first) — a set of
// polygons drawn as lines, e.g. "Digitize whites"' outline of a mask (outer rings and holes).
static bool lineOverlayClosedRings(Scene *s, const LineRef &lr) {
	if (lr.kind != LK_Overlay) return false;
	std::vector<std::vector<std::array<double,3>>> segs;
	lineGatherPolylines(s, lr, segs);
	if (segs.empty()) return false;
	for (const auto &sg : segs) {
		if (sg.size() < 4) return false;
		if (sg.front()[0] != sg.back()[0] || sg.front()[1] != sg.back()[1]) return false;
	}
	return true;
}

// The POLYGON segment `seg` of a closed-ring overlay belongs to, as segment indices (0-based): its outer
// ring and that ring's own holes — a clicked hole answers with the polygon it is a hole of. Decided by
// the host's ONE ring rule (_ring_region, measure.jl: the even-odd nesting _ring_holes uses), never by
// a second copy of it here. Empty on failure.
static std::vector<int> overlayRingRegion(Scene *s, const LineRef &lr, int seg) {
	std::vector<int> out;
	if (!g_juliaEval || seg < 0) return out;
	std::vector<std::vector<std::array<double,3>>> polylines;
	lineGatherPolylines(s, lr, polylines);
	if (seg >= (int)polylines.size()) return out;
	const QString tmp = QDir::tempPath() + "/igmt_rings_" + QString::number(QDateTime::currentMSecsSinceEpoch()) + ".txt";
	if (!lineWriteTable(s, polylines, /*threeD=*/false, tmp)) return out;
	const QString cmd = QString("InteractiveGMT._ring_region(raw\"%1\", %2)").arg(tmp).arg(seg);
	std::vector<char> buf(1 << 16);
	const int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	QFile::remove(tmp);
	if (n < 0) { sceneLogError(s, QString::fromUtf8(buf.data(), -n)); return out; }
	for (const QString &t : QString::fromUtf8(buf.data(), n).split(' ', Qt::SkipEmptyParts)) {
		bool ok = false;
		const int k = t.toInt(&ok);
		if (ok) out.push_back(k);
	}
	return out;
}

// DELETE ONE POLYGON of a many-polygon (closed-ring) overlay: the polygon segment `seg` belongs to — its
// outer ring and its own holes (overlayRingRegion) — and nothing else; when that is every segment it
// holds, the overlay itself goes. THE one implementation: the line menu's "Delete this polygon" and the
// Delete key in edit mode (polyEditDeleteSelected, 85_polygon.cpp) both come here.
static void overlayDeletePolygonAt(Scene *s, const LineRef &lr, int seg) {
	vtkActor *a = lr.actor;
	std::vector<int> region = overlayRingRegion(s, lr, seg);
	Overlay *ov = nullptr;
	for (auto &o : s->overlays) if (o.actor.Get() == a) { ov = &o; break; }
	if (!ov || region.empty()) return;
	if ((int)region.size() >= ov->nseg) { overlayDelete(s, a); return; }   // it was the last one
	std::sort(region.rbegin(), region.rend());          // highest first: indices below stay valid
	for (int k : region) overlayRemoveSegment(s, *ov, k);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Hand the object's 2-D vertices to a Julia measure function over the in-process console bridge.
// `fn` is "_line_measure" (table -> Data Viewer) or "_poly_area" (number -> message box). The temp
// table, the scene handle and the window's proj4 go across; Julia decides geographic vs cartesian.
// Deferred a turn (like nestCreateBlankGrid) so the menu's own event finishes before the (possibly
// slow first-call) GMT compile runs. `box` shows the result in a dialog, else the status bar.
// `only` (optional): measure just these segments (0-based) of the object — the polygon clicked out of
// a many-polygon overlay (overlayRingRegion). Empty = the whole object, as always.
static void lineRunMeasure(Scene *s, const LineRef &lr, const char *fn, bool box,
                           const std::vector<int> &only = std::vector<int>()) {
	if (!g_juliaEval) {
		QMessageBox::warning(s->win, "Measure", "This computation needs the Julia/GMT host.");
		return;
	}
	std::vector<std::vector<std::array<double,3>>> polylines;
	lineGatherPolylines(s, lr, polylines);
	if (!only.empty()) {
		std::vector<std::vector<std::array<double,3>>> sel;
		for (int k : only)
			if (k >= 0 && k < (int)polylines.size()) sel.push_back(std::move(polylines[k]));
		polylines.swap(sel);
	}
	if (polylines.empty()) return;
	const QString tmp = QDir::tempPath() + "/igmt_measure_" +
						QString::number(QDateTime::currentMSecsSinceEpoch()) + ".txt";
	if (!lineWriteTable(s, polylines, /*threeD=*/false, tmp)) return;   // 2-D x y, '>' multisegment
	const bool isPoly = (lr.kind == LK_Polygon);
	// Thread the Preferences Dist/Azim approximation + azimuth direction so the host picks the
	// matching engine (geod for Ellipsoidal/Spherical, mapproject -jf for Flat Earth; geodesicarea
	// vs gmtspatial -Q for areas). Defaults applied Julia-side if these are empty.
	const QString distAzimType = prefDistAzimType();   // capture for window title
	const QString cmd = QString("InteractiveGMT.%1(Ptr{Cvoid}(UInt(%2)),raw\"%3\",raw\"%4\",%5,raw\"%6\",raw\"%7\",raw\"%8\")")
							.arg(fn)
							.arg((qulonglong)reinterpret_cast<uintptr_t>(s))
							.arg(tmp)
							.arg(QString::fromStdString(s->crsProj4))
							.arg(isPoly ? "true" : "false")
							.arg(distAzimType)
							.arg(prefAzimDir())
							.arg(prefMeasureUnits());
	QTimer::singleShot(0, s->win, [s, cmd, box, distAzimType]() {
		std::vector<char> buf(1 << 14);
		int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
		const QString out = QString::fromUtf8(buf.data(), std::abs(n));
		if (n < 0) { sceneLogError(s, out); return; }              // Julia threw -> Errors tab
		if (box) {
			QMessageBox mb(QMessageBox::Information, QString("Result (%1)").arg(distAzimType), out, QMessageBox::Ok, s->win);
			mb.setTextInteractionFlags(Qt::TextSelectableByMouse);
			mb.exec();
		} else if (!out.isEmpty() && s->win) {
			s->win->statusBar()->showMessage(out, 6000);           // total length -> status bar
		}
	});
}

// The Scene Objects label of the element a LineRef points at, or "" when it has none (the Ctrl-drag
// profile track). ONE resolver for both families, so a caller that has a LineRef and needs a NAME
// never has to know which container the element lives in.
static std::string lineElementName(Scene *s, const LineRef &lr) {
	if (!s || !lr.actor) return std::string();
	if (lr.kind == LK_Polygon) {
		for (auto &pg : s->polys) if (pg.line.Get() == lr.actor) return pg.name;
	} else if (lr.kind == LK_Overlay) {
		for (auto &ov : s->overlays) if (ov.actor.Get() == lr.actor) return ov.name;
	}
	return std::string();
}

// "Extract profile…": sample the ACTIVE grid along this drawn line/polyline via GMT.grdtrack (the
// host owns GMT) and show the (distance, elevation) graph in the bottom-dock Profile panel — the
// grdtrack twin of the Ctrl+left-drag profiler. The line is densified in Julia by grid spacing, so
// even a two-vertex straight line yields a full-resolution profile. `_extract_profile` pushes the
// result back through gmtvtk_show_profile_xy; nothing is returned here. Deferred a turn (like the
// measurements) so the menu's own event finishes before the possibly-slow first grdtrack compile.
static void lineExtractProfile(Scene *s, const LineRef &lr) {
	if (!g_juliaEval) {
		QMessageBox::warning(s->win, "Extract profile", "This computation needs the Julia/GMT host.");
		return;
	}
	std::vector<std::vector<std::array<double,3>>> polylines;
	lineGatherPolylines(s, lr, polylines);
	if (polylines.empty()) return;
	const QString tmp = QDir::tempPath() + "/igmt_profile_" +
						QString::number(QDateTime::currentMSecsSinceEpoch()) + ".txt";
	if (!lineWriteTable(s, polylines, /*threeD=*/false, tmp)) return;   // 2-D x y, '>' multisegment
	// The grid to sample is the one ON DISPLAY (topmost visible), never the base one hidden under it —
	// same answer the readout and the colorbar use (activeGridName -> resolveActiveGrid).
	//
	// The line's OWN Scene Objects label goes across too: a line that Vector Operations' `thicken`
	// has widened carries N+1 parallel tracks host-side, and the profile of a thickened line is the
	// STACK of them (Mirone's StackTrack). Julia looks the name up and finds nothing for an ordinary
	// line, so both cases go down this one function — no second "stacked profile" entry point.
	// …and the line's actor, so the X,Y curve's marker can show on THIS line (gmtvtk_xyplot_link_line,
	// which checks it is still a line of this window before touching it).
	const QString cmd = QString("InteractiveGMT._extract_profile(Ptr{Cvoid}(UInt(%1)),raw\"%2\",raw\"%3\",raw\"%4\",raw\"%5\",raw\"%6\",raw\"%7\",Ptr{Cvoid}(UInt(%8)))")
							.arg((qulonglong)reinterpret_cast<uintptr_t>(s))
							.arg(tmp)
							.arg(QString::fromStdString(s->crsProj4))
							.arg(prefDistAzimType())
							.arg(prefMeasureUnits())
							.arg(QString::fromStdString(activeGridName(s)))
							.arg(QString::fromStdString(lineElementName(s, lr)))
							.arg((qulonglong)reinterpret_cast<uintptr_t>(lr.actor));
	QTimer::singleShot(0, s->win, [s, cmd]() {
		std::vector<char> buf(1 << 12);
		int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
		if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));   // Julia threw -> Errors tab
	});
}

// The object's bounding box W/E/S/N (true coords). false when it has no area. ONE rectangle convention
// for every rectangle tool (transplant, Roi Crop, Ocean Color region) and for the crop menu's "what is
// displayed in it" question.
static bool lineBBox(Scene *s, const LineRef &lr, double &w, double &e, double &so, double &no) {
	std::vector<std::vector<std::array<double,3>>> polylines;
	lineGatherPolylines(s, lr, polylines);
	w = 1e300; e = -1e300; so = 1e300; no = -1e300;
	for (const auto &pl : polylines)
		for (const auto &p : pl) {
			w  = std::min(w,  p[0]);  e  = std::max(e,  p[0]);
			so = std::min(so, p[1]);  no = std::max(no, p[1]);
		}
	return e > w && no > so;
}

// "Transplant 2nd grid…": the rectangle-handle path of Grid Tools > Transplant 2nd grid (port of
// Mirone utils/transplants.m). The clicked rectangle/polygon's bounding box (W/E/S/N) clips the
// implant grid before it is implanted into THIS window's host grid — the "connection to rectangle
// handles". Same _on_transplant as the Grid Tools menu (which passes an empty rect), keep-host-res.
static void rectTransplant(Scene *s, const LineRef &lr) {
	if (!g_juliaEval) {
		QMessageBox::warning(s->win, "Transplant 2nd grid", "This computation needs the Julia/GMT host.");
		return;
	}
	double w, e, so, no;                                                   // rectangle bounding box
	if (!lineBBox(s, lr, w, e, so, no)) return;
	const QString rect = QString("%1/%2/%3/%4").arg(w, 0, 'g', 16).arg(e, 0, 'g', 16)
	                                           .arg(so, 0, 'g', 16).arg(no, 0, 'g', 16);
	runTransplant(s, 1, rect);   // the SAME transplant as the Grid Tools menu (source chooser included)
}

// Undo the last transplant (restores the original grid kept on the Julia side). Same action as Ctrl+Z.
static void rectTransplantUndo(Scene *s) {
	if (!g_juliaEval) return;
	const QString cmd = QString("InteractiveGMT._on_transplant_undo(Ptr{Cvoid}(UInt(%1)))")
							.arg((qulonglong)reinterpret_cast<uintptr_t>(s));
	std::vector<char> buf(1 << 12);
	int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
}

// "Roi Crop Tools" (port of Mirone's draw_funs.m rectangle "ROI Crop Tools" submenu /
// mirone.m ImageCrop_CB): crop this rectangle's bounding box out of the window's PRIMARY grid or
// image and open the result as a NEW window. kind: "grid" | "image" (plain, no coord annotations,
// Mirone's bare `mirone(I)`) | "image_coords" (keeps geo axes, Mirone's `mirone(I,tmp)`). Only the
// three basic crops are ported for now — Mirone's fuller ROI toolset (stats/clip/fill-gaps/spectral…)
// is not.
static void rectRoiCrop(Scene *s, const LineRef &lr, const char *kind) {
	if (!g_juliaEval) {
		QMessageBox::warning(s->win, "Roi Crop Tools", "This computation needs the Julia/GMT host.");
		return;
	}
	double w, e, so, no;                                                   // rectangle bounding box
	if (!lineBBox(s, lr, w, e, so, no)) return;
	const QString rect = QString("%1/%2/%3/%4").arg(w, 0, 'g', 16).arg(e, 0, 'g', 16)
	                                           .arg(so, 0, 'g', 16).arg(no, 0, 'g', 16);
	const QString cmd = QString("InteractiveGMT._on_roi_crop(Ptr{Cvoid}(UInt(%1)),\"%2\",\"%3\")")
							.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(kind).arg(rect);
	std::vector<char> buf(1 << 12);
	showBusyDialog("Cropping...");                 // a streamed picture is assembled from its tiles first
	int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	closeBusyDialog();
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));         // Julia threw -> Errors tab
}

// "Ocean Color: load only this region" on a rectangle drawn over a browse image. Same rectangle
// bounding box as rectRoiCrop above — ONE rectangle convention — handed to the host, which fetches the
// L3 netCDF behind the picture and reads only that box out of it (grdcut). The address of that file
// is the one pinned under the image when it was placed (`ocBtnUrl`), so nothing is re-derived here.
static void rectOceanColorRegion(Scene *s, const LineRef &lr) {
	if (!g_juliaEval) {
		QMessageBox::warning(s->win, "Ocean Color", "This download needs the Julia/GMT host.");
		return;
	}
	std::vector<std::vector<std::array<double,3>>> polylines;
	lineGatherPolylines(s, lr, polylines);
	if (polylines.empty()) return;
	double w = 1e300, e = -1e300, so = 1e300, no = -1e300;
	for (const auto &pl : polylines)
		for (const auto &p : pl) {
			w  = std::min(w,  p[0]);  e  = std::max(e,  p[0]);
			so = std::min(so, p[1]);  no = std::max(no, p[1]);
		}
	if (!(e > w && no > so)) return;
	const QString rect = QString("%1/%2/%3/%4").arg(w, 0, 'g', 16).arg(e, 0, 'g', 16)
	                                           .arg(so, 0, 'g', 16).arg(no, 0, 'g', 16);
	const QString cmd = QString("InteractiveGMT._oc_region(Ptr{Cvoid}(UInt(%1)),\"%2\",\"%3\")")
	                        .arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(rect)
	                        .arg(QString::fromStdString(s->ocBtnUrl));
	std::vector<char> buf(1 << 12);
	int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
}

// "GMT remote dataset over this rectangle…": the Earth regions dialog's "Dataset to bring back" with
// the rectangle as its region (defined in 70_window.cpp, after EarthRegionsDialog — same
// forward-declare pattern as faultRunDialog below). w/e/so/no are the rectangle in WINDOW units.
static void rectRemoteDataset(Scene *s, double w, double e, double so, double no);

// "DGT LIDAR (Portugal)…" on a small rectangle: the DGT dialog with the rectangle as its region
// (defined in 70_window.cpp after DgtLidarDialog). w/e/so/no are lon/lat.
static void rectDgtLidar(Scene *s, double w, double e, double so, double no);

// Area of a lon/lat box in km2 (sphere).
static double lonLatBoxKm2(double w, double e, double so, double no) {
	const double d2r = 3.14159265358979323846 / 180.0, R = 6371.0088;
	return R * R * std::fabs((e - w) * d2r) * std::fabs(std::sin(no * d2r) - std::sin(so * d2r));
}

// Is the whole lon/lat box inside MAINLAND Portugal? Coarse coastline + Spanish border outline
// (islands and Spain excluded); all four corners must fall inside.
static bool lonLatBoxInMainlandPT(double w, double e, double so, double no) {
	static const double P[][2] = {
		{-8.90, 41.90}, {-8.20, 42.17}, {-7.40, 41.90}, {-6.85, 41.99}, {-6.18, 41.58}, {-6.55, 41.30},
		{-6.95, 41.00}, {-6.80, 40.30}, {-7.05, 39.70}, {-7.30, 39.10}, {-7.10, 38.90}, {-7.35, 38.40},
		{-6.95, 38.15}, {-7.35, 37.85}, {-7.40, 37.15}, {-8.00, 36.95}, {-9.05, 36.95}, {-9.05, 37.45},
		{-8.85, 38.10}, {-9.25, 38.40}, {-9.55, 38.78}, {-9.55, 39.35}, {-9.15, 39.65}, {-8.85, 40.15},
		{-8.70, 40.65}, {-8.75, 41.20}, {-8.92, 41.80} };
	const int n = int(sizeof(P) / sizeof(P[0]));
	const double cx[4] = { w, e, w, e }, cy[4] = { so, so, no, no };
	for (int k = 0; k < 4; k++) {
		bool in = false;
		for (int i = 0, j = n - 1; i < n; j = i++)
			if (((P[i][1] > cy[k]) != (P[j][1] > cy[k])) &&
			    (cx[k] < (P[j][0] - P[i][0]) * (cy[k] - P[i][1]) / (P[j][1] - P[i][1]) + P[i][0]))
				in = !in;
		if (!in) return false;
	}
	return true;
}

// Open the Vertical elastic deformation dialog for a fault line (defined in 70_window.cpp, after the
// ElasticDialog class — this fragment is #included before it, so forward-declare it here).
static void faultRunDialog(Scene *s, vtkActor *seedPatch = nullptr);

// Hand this fault trace to the Fault plane demo (origin + true length + azimuth; the rest is the
// user's to fill in there). Also 70_window.cpp, so forward-declared for the same reason.
static void showFaultTraceInFaultPlane(Scene *s, vtkActor *a);

// Start a "Copy me" clone-and-follow-mouse (defined in 85_polygon.cpp, #included after this fragment —
// same forward-declare pattern as faultRunDialog above).
static void copyMeStart(Scene *s, const Polygon &src);

// ── Clamp to ground ───────────────────────────────────────────────────────────────────────────────
// An x,y (lon,lat) vector element has no elevation of its own, so on a 3-D relief or on the globe it
// either lies at z = 0 — cutting through every mountain and, on a sphere, sitting at sea level under
// the terrain — or it DRAPES on the surface under it. Which one is a display choice, so it is a
// toggle on the element's own handle rather than something decided once at import.
//
// ONE function for every vector kind (SACRED_LAW: same operation, same function). The height comes
// from `sampleActiveZ`, the same sampler the coordinate readout, the profile and the ray-march use,
// so a draped line sits exactly on the surface those report. The pre-clamp z is kept per element, so
// unclamping restores the SOURCE data rather than guessing zero — a track that really did carry
// depths gets them back.
//
// It needs no knowledge of the view mode: the vertices are TRUE coords in every mode, and what turns
// a z into a height above the map (flat) or a radius (globe) is the one transform each actor already
// wears.
static bool lineIsClamped(Scene *s, const LineRef &lr) {
	if (!s || !lr.actor) return false;
	if (lr.kind == LK_Overlay) {
		for (auto &o : s->overlays) if (o.actor.Get() == lr.actor) return o.clamped;
	}
	else if (lr.kind == LK_Polygon) {
		const int pi = polyIndexOfActor(s, lr.actor);
		if (pi >= 0) return s->polys[pi].clamped;
	}
	return false;
}

// Is there anything to clamp TO? No grid -> no ground, and the item has no meaning.
static bool lineCanClamp(Scene *s, const LineRef &lr) {
	return s && lr.actor && sceneHasGround(s) &&
	       (lr.kind == LK_Overlay || lr.kind == LK_Polygon);
}

// ── THE DRAPE: a clamped line lies on the surface AS DRAWN ───────────────────────────────────────────
// Clamping gives each vertex the grid's height at its own x,y (sampleActiveZ). That is the right number
// and the wrong picture: the surface on screen is the LOD pyramid's tiles, a SUBSAMPLE of the grid at
// every zoom short of full resolution, and a line segment is straight between its vertices whatever
// the terrain does under it. Both gaps are scaled by the zscale, so at a high one the coastline floats
// over the coarse mesh in one place and dives under a ridge between two vertices in the next.
//
// So the line is DRAWN from a copy (Overlay::drapePD) with a vertex wherever it crosses a cell edge of
// the grid (and each cell's diagonal), each one given the height of the tile ON SCREEN under it,
// interpolated over the same triangle the GPU draws. The copy is re-heighted whenever the set of tiles
// on screen changes (sceneRedrapeClamped, from the render's StartEvent, beside the LOD refine) and
// rebuilt whenever the line itself changes. Unclamped lines never get a copy.

// A LONGITUDE ON THE GRID'S OWN SIDE OF THE DATELINE. A 0..360 grid and a -180..180 coastline (or the
// reverse) describe the same Earth, but x = -9 is simply off a 0..360 grid: sampled as it is, Iberia,
// Britain and everything west of Greenwich got no height — and, with the drape, the nearest tile's.
// Shifted by 360 when the window is geographic and the shift lands on the grid; untouched otherwise.
static double lonOntoGrid(const Scene *s, double x) {
	if (!s || !s->actZ) return x;
	const bool geog = s->globe || s->crsProj4.find("longlat") != std::string::npos ||
	                  s->crsProj4.find("latlong") != std::string::npos;
	if (!geog) return x;
	const double lo = std::min(s->actX0, s->actX1), hi = std::max(s->actX0, s->actX1);
	if (x >= lo && x <= hi) return x;
	if (x + 360.0 >= lo && x + 360.0 <= hi) return x + 360.0;
	if (x - 360.0 >= lo && x - 360.0 <= hi) return x - 360.0;
	return x;
}

// The pyramid that draws the ACTIVE grid — the one sampleActiveZ reads — or false when that grid is
// not tiled (then the line keeps the grid's own heights, densified).
struct DrawnSurf {
	QuadNode *root = nullptr;
	ExtraObj *ex = nullptr;       // null = the base surface
	double    x0 = 0, dx = 1, y0 = 0, dy = 1;
};
static bool drawnSurfOf(Scene *s, DrawnSurf &ds) {
	if (!s || !s->actZ) return false;
	if (s->actZ == &s->gridZ) {
		if (!s->quadRoot || s->gdx == 0.0 || s->gdy == 0.0) return false;
		ds.root = s->quadRoot;  ds.ex = nullptr;
		ds.x0 = s->gx0;  ds.dx = s->gdx;  ds.y0 = s->gy0;  ds.dy = s->gdy;
		return true;
	}
	for (auto &ex : s->extras) {
		if (&ex.gridZ != s->actZ) continue;
		if (!ex.lodRoot || ex.gnx < 2 || ex.gny < 2) return false;
		ds.root = ex.lodRoot;  ds.ex = &ex;
		ds.x0 = ex.gx0;  ds.dx = (ex.gx1 - ex.gx0) / (ex.gnx - 1);
		ds.y0 = ex.gy0;  ds.dy = (ex.gy1 - ex.gy0) / (ex.gny - 1);
		return ds.dx != 0.0 && ds.dy != 0.0;
	}
	return false;
}

// A base tile's OWN geometry (true coords). On the globe the mapper reads the transform filter's
// output instead, so the source is found through the actor's globe hook — only if that hook is live.
static vtkPolyData *lodTileSource(Scene *s, vtkActor *a) {
	if (!a) return nullptr;
	vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(a->GetMapper());
	if (!m) return nullptr;
	auto it = s->globeHooks.find(a);
	if (it != s->globeHooks.end() && it->second.filt && m->GetNumberOfInputConnections(0) > 0 &&
	    m->GetInputConnection(0, 0) == it->second.filt->GetOutputPort()) {
		if (it->second.srcPD) return it->second.srcPD;
		if (it->second.savedProducer && it->second.savedIn)
			return vtkPolyData::SafeDownCast(it->second.savedProducer->GetOutputDataObject(it->second.savedIn->GetIndex()));
		return nullptr;
	}
	return m->GetInput();
}

// Which tiles are on screen, as one number: a change means the drawn surface changed.
static size_t drawnSurfSig(Scene *s, const DrawnSurf &ds) {
	size_t h = (size_t)ds.root;
	auto mix = [&h](size_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
	if (ds.ex) {
		for (vtkPolyData *pd : ds.ex->lodShown) { mix((size_t)pd);  if (pd) mix((size_t)pd->GetMTime()); }
	}
	else {
		for (auto &sp : s->tiles) {
			vtkPolyData *pd = lodTileSource(s, sp.Get());
			mix((size_t)pd);  if (pd) mix((size_t)pd->GetMTime());
		}
	}
	return h;
}

// The tile on screen over grid index (fi, fj): down the pyramid to the first node that is drawn.
static vtkPolyData *drawnTileAt(Scene *s, const DrawnSurf &ds, double fi, double fj) {
	QuadNode *n = ds.root;
	if (!n) return nullptr;
	// OFF THE GRID IS NO TILE (half a cell of slack: a pixel-cell tile's rim). Never the nearest one —
	// that handed a point beyond the grid's edge the height of whatever tile happened to be closest.
	if (fi < n->i0 - 0.5 || fi > n->i1 + 0.5 || fj < n->j0 - 0.5 || fj > n->j1 + 0.5) return nullptr;
	fi = std::max((double)n->i0, std::min(fi, (double)n->i1));
	fj = std::max((double)n->j0, std::min(fj, (double)n->j1));
	while (n) {
		if (ds.ex) {
			if (n->inScene  && n->tilePD)  return n->tilePD;
			if (n->cInScene && n->cTilePD) return n->cTilePD;
		}
		else {
			if (n->inScene  && n->actor)  return lodTileSource(s, n->actor);
			if (n->cInScene && n->cActor) return lodTileSource(s, n->cActor);
		}
		QuadNode *next = nullptr;
		for (int k = 0; k < 4 && !next; ++k) {
			QuadNode *c = n->child[k];
			if (c && fi >= c->i0 && fi <= c->i1 && fj >= c->j0 && fj <= c->j1) next = c;
		}
		n = next;         // inside the parent's range a child always covers it (they share their edges)
	}
	return nullptr;
}

// A tile is a W x H lattice of vertices, row-major, x fastest (makeGridTile, both of its kinds). Its
// columns' x and rows' y, read once per tile per pass.
struct TileLat {
	int W = 0, H = 0;
	std::vector<double> xs, ys;
	vtkPoints    *P  = nullptr;
	vtkDataArray *zs = nullptr;   // the point z scalar (NaN = no data there); null on a pixel-cell tile
};
static const TileLat &tileLatOf(vtkPolyData *pd, std::map<vtkPolyData *, TileLat> &cache) {
	auto it = cache.find(pd);
	if (it != cache.end()) return it->second;
	TileLat &L = cache[pd];
	vtkPoints *P = pd ? pd->GetPoints() : nullptr;
	const vtkIdType n = P ? P->GetNumberOfPoints() : 0;
	if (n < 4) return L;
	double p[3];  P->GetPoint(0, p);
	const double yRow = p[1];
	int W = 1;
	while (W < n) { P->GetPoint(W, p);  if (p[1] != yRow) break;  ++W; }
	if (W < 2 || n % W != 0 || n / W < 2) return L;
	const int H = (int)(n / W);
	L.xs.resize(W);  L.ys.resize(H);
	for (int c = 0; c < W; ++c) { P->GetPoint(c, p);  L.xs[c] = p[0]; }
	for (int r = 0; r < H; ++r) { P->GetPoint((vtkIdType)r * W, p);  L.ys[r] = p[1]; }
	if (!(L.xs.back() > L.xs.front()) || !(L.ys.back() > L.ys.front())) { L.xs.clear(); L.ys.clear(); return L; }
	L.W = W;  L.H = H;  L.P = P;
	// BY NAME: the shading bake may put its colours in the scalars slot; "z" is makeGridTile's own array
	L.zs = pd->GetPointData() ? pd->GetPointData()->GetArray("z") : nullptr;
	return L;
}

// The height of a tile at (x, y) ON THE TRIANGLE THE GPU DRAWS: a quad (SW, SE, NE, NW) is drawn as the
// fan (SW,SE,NE) + (SW,NE,NW), i.e. split along its SW-NE diagonal. NaN where the tile has no data.
static double tileHeightAt(const TileLat &L, double x, double y) {
	if (L.W < 2) return std::numeric_limits<double>::quiet_NaN();
	auto cell = [](const std::vector<double> &v, double q, double &u) -> int {
		const int n = (int)v.size();
		if (q <= v[0])     { u = 0.0;  return 0; }
		if (q >= v[n - 1]) { u = 1.0;  return n - 2; }
		int k = (int)(std::upper_bound(v.begin(), v.end(), q) - v.begin()) - 1;
		k = std::max(0, std::min(k, n - 2));
		const double d = v[k + 1] - v[k];
		u = d != 0.0 ? (q - v[k]) / d : 0.0;
		return k;
	};
	double u, v;
	const int c = cell(L.xs, x, u), r = cell(L.ys, y, v);
	const vtkIdType a = (vtkIdType)r * L.W + c, b = a + 1, cc = a + L.W + 1, d = a + L.W;
	const bool lower = (u >= v);   // the SW-SE-NE triangle
	if (L.zs) {
		const vtkIdType third = lower ? b : d;
		if (std::isnan(L.zs->GetComponent(a, 0)) || std::isnan(L.zs->GetComponent(cc, 0)) ||
		    std::isnan(L.zs->GetComponent(third, 0)))
			return std::numeric_limits<double>::quiet_NaN();
	}
	double pa[3], pb[3], pc[3], pd[3];
	L.P->GetPoint(a, pa);  L.P->GetPoint(cc, pc);
	if (lower) { L.P->GetPoint(b, pb);  return pa[2] + u * (pb[2] - pa[2]) + v * (pc[2] - pb[2]); }
	L.P->GetPoint(d, pd);
	return pa[2] + u * (pc[2] - pd[2]) + v * (pd[2] - pa[2]);
}

// THE HEIGHT OF THE SURFACE AS DRAWN at (x, y): the tile on screen there, on the grid's own side of the
// dateline, else the active grid itself. One sampler for every vector that drapes — a clamped line's
// drape (lineDrapeHeights) and a polygon's outline (polyDrapeCorners) — so the two can never stand on
// different surfaces. Holds its tile cache for as many samples as the caller takes.
struct DrawnSampler {
	Scene *s;
	DrawnSurf ds;
	bool have = false;
	std::map<vtkPolyData *, TileLat> cache;
	explicit DrawnSampler(Scene *sc) : s(sc) { have = drawnSurfOf(s, ds); }
	double at(double x, double y) {
		const double gx = lonOntoGrid(s, x);
		double h = std::numeric_limits<double>::quiet_NaN();
		if (have)
			if (vtkPolyData *t = drawnTileAt(s, ds, (gx - ds.x0) / ds.dx, (y - ds.y0) / ds.dy))
				h = tileHeightAt(tileLatOf(t, cache), gx, y);
		return std::isnan(h) ? groundZAt(s, gx, y) : h;
	}
};

// Re-read every drape vertex's height off the tiles on screen. Where no tile answers (off the grid, a
// NaN hole, an untiled grid) the vertex keeps its grid height (drapeZ0).
static void lineDrapeHeights(Scene *s, Overlay &o, const DrawnSurf *ds, size_t sig,
                             std::map<vtkPolyData *, TileLat> &cache) {
	vtkPoints *P = o.drapePD ? o.drapePD->GetPoints() : nullptr;
	if (!P) return;
	const vtkIdType n = P->GetNumberOfPoints();
	for (vtkIdType i = 0; i < n; ++i) {
		double p[3];  P->GetPoint(i, p);
		double h = std::numeric_limits<double>::quiet_NaN();
		if (ds) {
			const double gx = lonOntoGrid(s, p[0]);      // the tile is looked up where the GRID has this point
			if (vtkPolyData *t = drawnTileAt(s, *ds, (gx - ds->x0) / ds->dx, (p[1] - ds->y0) / ds->dy))
				h = tileHeightAt(tileLatOf(t, cache), gx, p[1]);
		}
		if (std::isnan(h)) h = (i < (vtkIdType)o.drapeZ0.size()) ? o.drapeZ0[(size_t)i] : p[2];
		p[2] = h;
		P->SetPoint(i, p);
	}
	P->Modified();
	o.drapePD->Modified();
	o.drapeSig = sig;
}

// Build the drape from the line's own geometry: its vertices first (same ids), then one vertex per
// crossing of the active grid's cell edges and diagonals, cell structure and cell data unchanged.
static const double kDrapeMaxAdded = 2.0e6;   // added vertices per line; past it the lattice is strided
static void lineDrapeBuild(Scene *s, Overlay &o) {
	vtkPolyData *in = o.baseLine;
	if (!s || !in || !in->GetPoints()) return;
	DrawnSurf ds;
	const bool have = drawnSurfOf(s, ds);
	o.drapeSrcMTime = in->GetMTime();
	// A CLAMPED LINE BELONGS TO THE GROUND IT STANDS ON. Its heights are the active layer's, in that layer's own units, so
	// that layer's scale draws them. The scale of the layer it was added on put it at another level than the ground.
	if (sceneHasGround(s)) {
		const int own = activeOwnerTag(s);
		if (o.veOwner != own) {
			if (o.freeOwner == -2) o.freeOwner = o.veOwner;
			o.veOwner = own;
			if (o.actor && !s->globe) o.actor->SetScale(s->xfac, 1.0, layerZScale(s, own));
		}
	}
	o.drapeRoot = have ? (const void *)ds.root : nullptr;
	if (!o.drapePD) o.drapePD = vtkSmartPointer<vtkPolyData>::New();

	vtkPoints *P = in->GetPoints();
	const vtkIdType n0 = P->GetNumberOfPoints();
	vtkNew<vtkPoints> np;  np->DeepCopy(P);
	vtkPointData *ipd = in->GetPointData();
	vtkNew<vtkPointData> opd;
	opd->InterpolateAllocate(ipd, n0);
	for (vtkIdType i = 0; i < n0; ++i) opd->CopyData(ipd, i, i);
	o.drapeZ0.assign((size_t)n0, 0.0f);
	for (vtkIdType i = 0; i < n0; ++i) {
		double p[3];  P->GetPoint(i, p);
		const double h = groundZAt(s, lonOntoGrid(s, p[0]), p[1]);
		o.drapeZ0[(size_t)i] = (float)(std::isnan(h) ? p[2] : h);
	}
	o.drapeSrc.clear();

	// The lattice the line is cut on: the active grid's nodes (a pixel-cell tile's edges sit half a cell
	// off them). Its spacing comes from the grid sampleActiveZ reads, tiled or not.
	const bool gridOk = s->actZ && s->actNx > 1 && s->actNy > 1 && s->actX1 != s->actX0 && s->actY1 != s->actY0;
	const double gx0 = s->actX0, gy0 = s->actY0;
	const double gdx = gridOk ? (s->actX1 - s->actX0) / (s->actNx - 1) : 1.0;
	const double gdy = gridOk ? (s->actY1 - s->actY0) / (s->actNy - 1) : 1.0;
	bool pix = false;
	if (have) pix = ds.ex ? ((ds.ex->gridHasNaN || ds.ex->categorical) && !s->aquaWindow)
	                      : ((s->gridHasNaN || s->baseCategorical) && !s->aquaWindow);
	const double off = pix ? 0.5 : 0.0;

	vtkCellArray *lines = in->GetLines();
	const bool haveLines = gridOk && lines && lines->GetNumberOfCells() > 0;
	vtkSmartPointer<vtkCellArray> nl = vtkSmartPointer<vtkCellArray>::New();
	if (haveLines) {
		// how many vertices the full lattice would add -> the stride that keeps it within budget
		double est = 0.0;
		{
			auto it = vtk::TakeSmartPointer(lines->NewIterator());
			for (it->GoToFirstCell(); !it->IsDoneWithTraversal(); it->GoToNextCell()) {
				vtkIdList *ids = it->GetCurrentCell();
				for (vtkIdType e = 0; e + 1 < ids->GetNumberOfIds(); ++e) {
					double pa[3], pb[3];  P->GetPoint(ids->GetId(e), pa);  P->GetPoint(ids->GetId(e + 1), pb);
					est += 1.5 * (std::abs((pb[0] - pa[0]) / gdx) + std::abs((pb[1] - pa[1]) / gdy));
				}
			}
		}
		const double k = std::max(1.0, std::ceil(est / kDrapeMaxAdded));
		vtkNew<vtkIdList> src;  src->SetNumberOfIds(2);
		std::vector<double> ts;
		std::vector<vtkIdType> poly;
		auto it = vtk::TakeSmartPointer(lines->NewIterator());
		for (it->GoToFirstCell(); !it->IsDoneWithTraversal(); it->GoToNextCell()) {
			vtkIdList *ids = it->GetCurrentCell();
			const vtkIdType m = ids->GetNumberOfIds();
			poly.clear();
			if (m > 0) poly.push_back(ids->GetId(0));
			for (vtkIdType e = 0; e + 1 < m; ++e) {
				const vtkIdType a = ids->GetId(e), b = ids->GetId(e + 1);
				double pa[3], pb[3];  P->GetPoint(a, pa);  P->GetPoint(b, pb);
				// lattice coords of the two ends: integer = a cell edge
				const double ia = ((pa[0] - gx0) / gdx - off) / k, ib = ((pb[0] - gx0) / gdx - off) / k;
				const double ja = ((pa[1] - gy0) / gdy - off) / k, jb = ((pb[1] - gy0) / gdy - off) / k;
				const double di = ib - ia, dj = jb - ja;
				ts.clear();
				auto edges = [&ts](double s0, double sd) {
					if (sd == 0.0) return;
					const double lo = std::min(s0, s0 + sd), hi = std::max(s0, s0 + sd);
					for (double q = std::floor(lo) + 1.0; q < hi; q += 1.0) ts.push_back((q - s0) / sd);
				};
				edges(ia, di);
				edges(ja, dj);
				ts.push_back(0.0);  ts.push_back(1.0);
				std::sort(ts.begin(), ts.end());
				// each cell's SW-NE diagonal, inside the piece that crosses that cell
				if (di != dj) {
					const size_t nt = ts.size();
					for (size_t q = 0; q + 1 < nt; ++q) {
						const double tm = 0.5 * (ts[q] + ts[q + 1]);
						const double ci = std::floor(ia + tm * di), cj = std::floor(ja + tm * dj);
						const double t = ((ci - ia) - (cj - ja)) / (di - dj);
						if (t > ts[q] && t < ts[q + 1]) ts.push_back(t);
					}
					std::sort(ts.begin(), ts.end());
				}
				for (double t : ts) {
					if (t <= 1e-12 || t >= 1.0 - 1e-12) continue;
					const double x = pa[0] + t * (pb[0] - pa[0]), y = pa[1] + t * (pb[1] - pa[1]);
					double z = groundZAt(s, lonOntoGrid(s, x), y);
					if (std::isnan(z)) z = pa[2] + t * (pb[2] - pa[2]);
					const vtkIdType id = np->InsertNextPoint(x, y, z);
					src->SetId(0, a);  src->SetId(1, b);
					double w[2] = { 1.0 - t, t };
					opd->InterpolatePoint(ipd, id, src, w);   // colours, stipple coords ride along
					o.drapeZ0.push_back((float)z);
					o.drapeSrc.push_back(a);
					poly.push_back(id);
				}
				poly.push_back(b);
			}
			nl->InsertNextCell((vtkIdType)poly.size(), poly.data());
		}
	}
	else if (lines)
		nl->DeepCopy(lines);

	vtkPolyData *out = o.drapePD;
	out->Initialize();
	out->SetPoints(np);
	out->SetVerts(in->GetVerts());
	out->SetLines(nl);
	out->SetPolys(in->GetPolys());
	out->SetStrips(in->GetStrips());
	out->GetPointData()->ShallowCopy(opd);
	out->GetCellData()->ShallowCopy(in->GetCellData());   // same cells, same order: per-segment colours hold
	std::map<vtkPolyData *, TileLat> cache;
	lineDrapeHeights(s, o, have ? &ds : nullptr, have ? drawnSurfSig(s, ds) : 0, cache);
}

// Every clamped line, kept on the surface as drawn: rebuilt when the line changed or the active grid
// did, re-heighted when the tiles on screen changed, untouched otherwise (one hash per frame).
static void sceneRedrapeClamped(Scene *s) {
	if (!s) return;
	bool any = false;
	for (auto &o : s->overlays) if (o.clamped && o.drapePD) { any = true;  break; }
	const bool ground = sceneHasGround(s);
	const bool polyGround = !s->polys.empty() && ground;
	const int own = activeOwnerTag(s);
	if (!any && !polyGround) return;
	DrawnSurf ds;
	const bool have = drawnSurfOf(s, ds);
	const size_t sig = have ? drawnSurfSig(s, ds) : 0;
	const void *root = have ? (const void *)ds.root : nullptr;
	std::map<vtkPolyData *, TileLat> cache;
	for (auto &o : s->overlays) {
		if (!o.clamped || !o.drapePD || !o.baseLine) continue;
		if (o.baseLine->GetMTime() != o.drapeSrcMTime || o.drapeRoot != root || (ground && o.veOwner != own))
			lineDrapeBuild(s, o);
		else if (o.drapeSig != sig)
			lineDrapeHeights(s, o, have ? &ds : nullptr, sig, cache);
	}
	// A polygon's outline is draped by its own rebuild (polyRebuildLine -> polyDrapeCorners, which reads
	// the same DrawnSampler): re-run it when the tiles it was laid on have been replaced.
	if (polyGround)
		for (auto &pg : s->polys) {
			if (!pg.line || (pg.drapeSig == sig && !(pg.clamped && pg.veOwner != own))) continue;
			pg.drapeSig = sig;
			if (pg.clamped) {                       // as a clamped line: on the ground's scale, and at the height it has now
				pg.veOwner = own;
				if (!s->globe) {
					pg.line->SetScale(s->xfac, 1.0, layerZScale(s, own));
					if (pg.fill) pg.fill->SetScale(s->xfac, 1.0, layerZScale(s, own));
				}
				if (activeVolumeGround(s))
					for (auto &q : pg.v) {
						const double h = groundZAt(s, lonOntoGrid(s, q[0]), q[1]);
						if (!std::isnan(h)) q[2] = h;
					}
			}
			polyRebuildLine(s, pg);
		}
}

// The GROUP half: clamp/unclamp every member of an overlay group at once — "Plate boundaries PB" is
// seven layers, and clamping them one row at a time is not a thing anyone should have to do. Applied
// BY TAG (groupName), never by index or by "the topmost one", per this project's standing rule for
// per-group operations. The group counts as clamped when ANY member is, so one click releases them
// all and the next click drapes them all.
static void lineGroupSetClamped(Scene *s, const std::string &gname, bool on);
static bool lineGroupIsClamped(Scene *s, const std::string &gname);

static void lineSetClamped(Scene *s, const LineRef &lr, bool on) {
	if (!lineCanClamp(s, lr)) return;
	// The z each vertex should now have: the terrain under it when clamping, its SOURCE z when
	// releasing. A vertex whose x,y falls off the grid (NaN sample) keeps what it had — an overlay can
	// legitimately run past the raster's edge (SACRED_LAW's vector-import law) and must not be
	// snapped to some invented height there.
	// Releasing gives the element back its SOURCE z — recorded when it was built (addOverlay), so it
	// survives even a first release of something its own importer clamped. An x,y dataset gets 0 back
	// because 0 is what it came with; a depth-bearing track gets its depths back. Falling back to the
	// CURRENT z (which is the terrain height once clamped) would make the first release a no-op, and
	// falling back to 0 would silently destroy real elevations — both were wrong.
	auto newZ = [&](double x, double y, double zNow, double zSaved, bool haveSaved) {
		if (!on) return haveSaved ? zSaved : zNow;
		const double h = groundZAt(s, lonOntoGrid(s, x), y);   // west of Greenwich on a 0..360 grid too
		return std::isnan(h) ? zNow : h;
	};
	if (lr.kind == LK_Overlay) {
		for (auto &o : s->overlays) {
			if (o.actor.Get() != lr.actor) continue;
			if (o.clamped == on) return;
			vtkPolyData *pd = o.baseLine;
			if (!pd || !pd->GetPoints()) return;
			vtkPoints *P = pd->GetPoints();
			const vtkIdType n = P->GetNumberOfPoints();
			const bool haveSaved = (o.zClampSave.size() == (size_t)n);   // recorded at build (addOverlay)
			for (vtkIdType i = 0; i < n; ++i) {
				double p[3]; P->GetPoint(i, p);
				p[2] = newZ(p[0], p[1], p[2],
				            (o.zClampSave.size() == (size_t)n) ? o.zClampSave[(size_t)i] : 0.0,
				            o.zClampSave.size() == (size_t)n);
				P->SetPoint(i, p);
			}
			P->Modified();  pd->Modified();
			o.clamped = on;
			// Drawn from its drape while clamped, from its own geometry once released — through the one
			// function that seats an overlay's mapper input, so the globe hook moves with it.
			if (on) lineDrapeBuild(s, o);
			else {
				o.drapePD = nullptr;  o.drapeSrc.clear();  o.drapeZ0.clear();
				if (o.freeOwner != -2) {                 // its own z again: back on the layer it was added on
					o.veOwner = o.freeOwner;  o.freeOwner = -2;
					if (o.actor && !s->globe) o.actor->SetScale(s->xfac, 1.0, layerZScale(s, o.veOwner));
				}
			}
			overlayRefreshSource(s, o);
			// A draped line is real 3-D geometry that terrain in front of it must HIDE; a flat one is a
			// map annotation drawn over everything. That rule lives in applyVectorStacking and reads
			// Overlay::realZ, so the flag moves with the clamp and the stacking is re-derived.
			o.realZ = on;
			applyVectorStacking(s);
			break;
		}
	}
	else {
		const int pi = polyIndexOfActor(s, lr.actor);
		if (pi < 0) return;
		Polygon &pg = s->polys[pi];
		if (pg.clamped == on) return;
		const size_t n = pg.v.size();
		const bool haveSaved = (pg.zClampSave.size() == n);
		if (on && !haveSaved) {
			pg.zClampSave.resize(n);
			for (size_t i = 0; i < n; ++i) pg.zClampSave[i] = pg.v[i][2];
		}
		for (size_t i = 0; i < n; ++i)
			pg.v[i][2] = newZ(pg.v[i][0], pg.v[i][1], pg.v[i][2],
			                  (pg.zClampSave.size() == n) ? pg.zClampSave[i] : 0.0,
			                  pg.zClampSave.size() == n);
		pg.clamped = on;
		polyRebuildLine(s, pg);        // the one rebuild every vertex edit goes through
	}
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// ONE segment, ONE name: put the overlay's per-segment text (Overlay::info — a GADM province, a
// plate-boundary name) on screen as a billboard label at each segment's own centroid. The SAME batch
// mechanism the per-vertex "Show point labels" and Geography's city names use (addTextsBatch), so the
// labels are draggable, have their own properties and their own Scene Objects row; only the anchor
// differs. Toggling off deletes just that batch — the line is untouched.
static void overlayToggleNames(Scene *s, Overlay *ov) {
	if (!s || !ov) return;
	if (ov->namesShown) {
		if (!ov->namesGroup.empty()) textBatchDelete(s, ov->namesGroup);
		ov->namesShown = false;
		return;
	}
	vtkPoints *pts = ov->baseLine ? ov->baseLine->GetPoints() : nullptr;
	if (!pts || ov->info.empty() || (int)ov->segoff.size() < 2) return;
	const int nseg = std::min((int)ov->info.size(), (int)ov->segoff.size() - 1);
	// ONE LABEL PER NAME. A single administrative unit is very often many polygons — a mainland plus
	// its islands, a multipart border — and every one of them carries the same name, so labelling per
	// SEGMENT stamps the same word a dozen times. The name goes on its BIGGEST piece (most vertices),
	// which is the one a reader would point at.
	struct Best { double cx, cy; int npt; };
	std::map<std::string, Best> best;
	std::vector<std::string> order;                        // first-seen order, so the map stays stable
	for (int k = 0; k < nseg; ++k) {
		const std::string &txt = ov->info[k];
		if (txt.empty()) continue;                         // a segment with no name gets no label
		const int a = ov->segoff[k], b = ov->segoff[k + 1];
		if (b <= a || b > pts->GetNumberOfPoints()) continue;
		// The centroid of the segment's own vertices — inside the ring for a country/province outline,
		// and on the line for an open boundary, which is where a name belongs either way.
		double cx = 0.0, cy = 0.0;
		for (int i = a; i < b; ++i) { double p[3]; pts->GetPoint(i, p); cx += p[0]; cy += p[1]; }
		cx /= (b - a);  cy /= (b - a);
		auto it = best.find(txt);
		if (it == best.end()) { best.emplace(txt, Best{ cx, cy, b - a });  order.push_back(txt); }
		else if (b - a > it->second.npt) it->second = Best{ cx, cy, b - a };
	}
	std::vector<double> xy;
	std::string blob;
	int nlab = 0;
	for (const std::string &txt : order) {
		const Best &bt = best[txt];
		xy.push_back(bt.cx);  xy.push_back(bt.cy);
		if (nlab++) blob += '\x1e';
		blob += txt;
	}
	if (!nlab) return;
	if (ov->namesGroup.empty()) ov->namesGroup = ov->name + " (names)";
	addTextsBatch(s, xy.data(), blob.c_str(), nlab, 0.0, 0.0, 0.0, 10, nullptr, 0, 0,
	              ov->namesGroup.c_str(), nullptr, 0, nullptr, nullptr, 0);
	ov->namesShown = true;
}

// Does any member of this group carry per-segment names, and are they on right now? Per-group ops
// apply BY TAG, through the same one-overlay function above — never a second implementation.
static bool lineGroupHasNames(Scene *s, const std::string &gname) {
	if (!s || gname.empty()) return false;
	for (auto &o : s->overlays) if (o.groupName == gname && !o.info.empty()) return true;
	return false;
}
static bool lineGroupNamesShown(Scene *s, const std::string &gname) {
	if (!s || gname.empty()) return false;
	for (auto &o : s->overlays) if (o.groupName == gname && o.namesShown) return true;
	return false;
}
static void lineGroupSetNames(Scene *s, const std::string &gname, bool on) {
	if (!s || gname.empty()) return;
	for (auto &o : s->overlays)
		if (o.groupName == gname && !o.info.empty() && o.namesShown != on) overlayToggleNames(s, &o);
}

// Rename a GROUP (a master handle) — every member's tag at once, by TAG, so the group stays one
// group. The tag IS the handle's name in Scene Objects and the key every per-group op resolves
// through, so all three carriers of it move together; nothing else in the app compares a group tag
// to a fixed string, which is what makes this safe.
static void lineGroupRename(Scene *s, const std::string &oldName, const std::string &newName) {
	if (!s || oldName.empty() || newName.empty() || oldName == newName) return;
	for (auto &o : s->overlays) if (o.groupName == oldName) o.groupName = newName;
	for (auto &p : s->polys)    if (p.groupName == oldName) p.groupName = newName;
	for (auto &t : s->texts)    if (t.groupName == oldName) t.groupName = newName;
}

// Rename ONE element (an overlay line/point layer, a drawn polygon) — its own row label, which for
// an element that owns children (its labels, its names) is also the header of its little group. The
// element-level twin of lineGroupRenamePrompt below; both are reached by DOUBLE-CLICKING the label.
static void lineRenamePrompt(Scene *s, const LineRef &lr) {
	if (!s || !lr.actor) return;
	std::string *slot = nullptr;
	if (lr.kind == LK_Overlay) {
		for (auto &o : s->overlays) if (o.actor.Get() == lr.actor) { slot = &o.name; break; }
	}
	else if (lr.kind == LK_Polygon) {
		const int pi = polyIndexOfActor(s, lr.actor);
		if (pi >= 0) slot = &s->polys[pi].name;
	}
	if (!slot) return;
	bool ok = false;
	const QString nn = QInputDialog::getText(s->widget, "Rename", "Name:", QLineEdit::Normal,
	                                         QString::fromStdString(*slot), &ok).trimmed();
	if (!ok || nn.isEmpty() || nn == QString::fromStdString(*slot)) return;
	*slot = nn.toStdString();
	rebuildSceneObjects(s);
}

// Ask for the new name and apply it. THE rename gesture: the group menu's "Rename…" and a
// double-click on the master handle's label are the same call, never two look-alikes.
static void lineGroupRenamePrompt(Scene *s, const std::string &gname) {
	if (!s || gname.empty()) return;
	bool ok = false;
	const QString nn = QInputDialog::getText(s->widget, "Rename", "Name:", QLineEdit::Normal,
	                                         QString::fromStdString(gname), &ok).trimmed();
	if (!ok || nn.isEmpty() || nn == QString::fromStdString(gname)) return;
	lineGroupRename(s, gname, nn.toStdString());
	rebuildSceneObjects(s);
}

static bool lineGroupIsClamped(Scene *s, const std::string &gname) {
	if (!s || gname.empty()) return false;
	for (auto &o : s->overlays) if (o.groupName == gname && o.clamped) return true;
	for (auto &p : s->polys)    if (p.groupName == gname && p.clamped) return true;
	return false;
}

static void lineGroupSetClamped(Scene *s, const std::string &gname, bool on) {
	if (!s || gname.empty()) return;
	// One call per member, through the SAME lineSetClamped a single row uses — the group is a loop
	// over the one function, never a second implementation of what clamping means.
	for (auto &o : s->overlays)
		if (o.groupName == gname && o.actor) { LineRef lr{ LK_Overlay, o.actor.Get() }; lineSetClamped(s, lr, on); }
	for (auto &p : s->polys)
		if (p.groupName == gname && p.line) { LineRef lr{ LK_Polygon, p.line.Get() }; lineSetClamped(s, lr, on); }
}

// Is there a ground under this group to clamp to, and any member that can take it?
static bool lineGroupCanClamp(Scene *s, const std::string &gname) {
	if (!s || gname.empty() || !sceneHasGround(s)) return false;
	for (auto &o : s->overlays) if (o.groupName == gname && o.actor) return true;
	for (auto &p : s->polys)    if (p.groupName == gname && p.line)  return true;
	return false;
}

// The MB-System navigation tracks of a group (Overlay::mbNav), each once, in the group's order.
static std::vector<std::string> lineGroupMbNavs(Scene *s, const std::string &gname) {
	std::vector<std::string> out;
	if (!s || gname.empty()) return out;
	for (auto &o : s->overlays)
		if (o.groupName == gname && !o.mbNav.empty() &&
		    std::find(out.begin(), out.end(), o.mbNav) == out.end())
			out.push_back(o.mbNav);
	return out;
}

// "MB-System": mbgrdviz's Action menu editors (Open Selected Nav in MBedit / MBeditviz / MBnavedit /
// MBvelocitytool), here on tracks that carry their own swath file (`own`: Overlay::mbFile / mbFormat, a
// swath cloud's navigation), through mbRunNavEditor -- what mbgrdviz-qt's own Action menu opens in the
// viewer too -- parked on `parent`. Nothing at all when there is none.
#ifdef GMTVTK_MBGRDVIZ
static MbGrdVizHost mbgrdvizViewerHost();   // 90_c_api.cpp
#endif
//
// "Show point-cloud" goes in the same submenu, for tracks whose swath file is part of window `s`'s point
// cloud (a dropped swath file's navigation): the soundings of THAT file in the view a line area's
// "Show point-cloud" opens. Built here, the one place the submenu is made, so a single track and its
// group's handle both get it.
static void addMbSystemMenu(QMenu &m, const std::vector<std::string> &navs, QWidget *parent,
                            const std::vector<std::pair<std::string, int>> &own, Scene *s) {
#ifdef GMTVTK_MBGRDVIZ
	(void)navs;
	QStringList files;
	std::vector<int> formats;
	for (const auto &f : own) {
		files << QString::fromStdString(f.first);
		formats.push_back(f.second);
	}
	if (files.isEmpty()) return;
	QMenu *mb = m.addMenu("MB-System");
	static const char *const kLabels[4] = { "Open in MBedit", "Open in MBeditviz", "Open in MBnavedit", "Open in MBvelocitytool" };
	for (int which = 0; which < 4; ++which)
		mb->addAction(kLabels[which], [which, files, formats, parent]() {
			mbRunNavEditor(mbgrdvizViewerHost(), parent, which, files, formats);
		});
#ifdef GMTVTK_MBEDITVIZ
	QStringList ownFiles;
	for (const auto &f : own) ownFiles << QString::fromStdString(f.first);
	if (s && !ownFiles.isEmpty() && mb3dsdgHasCloudFiles(s, ownFiles)) {
		mb->addSeparator();
		mb->addAction("Show point-cloud", [s, ownFiles]() { mbShowFilesCloud(s, ownFiles); });
	}
#endif
	m.addSeparator();
#else
	(void)m; (void)navs; (void)parent; (void)own; (void)s;
#endif
}

// The own swath files (Overlay::mbFile, with its format) of a group's tracks, each once, in order.
static std::vector<std::pair<std::string, int>> lineGroupMbFiles(Scene *s, const std::string &gname) {
	std::vector<std::pair<std::string, int>> out;
	if (!s || gname.empty()) return out;
	for (auto &o : s->overlays)
		if (o.groupName == gname && !o.mbFile.empty() &&
		    std::find_if(out.begin(), out.end(), [&](const auto &p) { return p.first == o.mbFile; }) == out.end())
			out.push_back({o.mbFile, o.mbFormat});
	return out;
}

// Point a tool dialog at one of its guide lines (Overlay::pickTool/pickVerb, the line's `pickLabel`
// menu item): (window, tool, verb, the line's name). Set by the dialog family that owns the tool
// (RemoteSDialog, 70_window.cpp) — the same request its "Pick … in the view" button sends.
static std::function<void(Scene *, const std::string &, const std::string &, const std::string &)> g_overlayToolPick;

// The Tiles Tool opened on a lon/lat box (70_window.cpp, after TilesPicker).
static void tilesToolOpenOn(Scene *s, double W, double E, double S, double N);

// A raster ON SCREEN: the base surface visible (not the hidden scaffold a vector-only window stands
// on), a bare image, or any grid/image extra that is checked. What "the window has a background" means.
static bool sceneShowsRaster(Scene *s) {
	if (!s) return false;
	if (!s->emptyStart && surfProp(s) && surfProp(s)->GetVisibility()) return true;
	if (s->imageOnly && s->drape && s->drape->GetVisibility()) return true;
	for (auto &ex : s->extras) if (ex.actor && ex.actor->GetVisibility()) return true;
	return false;
}

// Is ANY element on screen? A raster through THE raster decider above; every vector (overlays,
// symbols, drawn shapes, the draw tools' own lines, the profile track) through THE pile that lists
// them all (gatherStackItems); text labels, the one element kind outside the pile. Nothing on screen
// -> the lower-left readout says nothing: no coordinates, no value (user's order, 2026-12-09).
static bool sceneShowsAnything(Scene *s) {
	if (!s) return false;
	if (sceneShowsRaster(s)) return true;
	for (const StackItem &it : gatherStackItems(s)) {
		if (!it.vec) continue;                       // rasters: answered above, by their own decider
		for (vtkActor *a : it.actors) if (a && a->GetVisibility()) return true;
	}
	for (const auto &t : s->texts) if (t.actor && t.actor->GetVisibility()) return true;
	return false;
}

// Every line of group `gname` is a tool's guide line (Overlay::pickTool): the group menu then offers
// no "Clamp to ground" / "Show names" either.
static bool lineGroupIsGuide(Scene *s, const std::string &gname) {
	if (!s || gname.empty()) return false;
	bool any = false;
	for (const auto &o : s->overlays) {
		if (o.groupName != gname) continue;
		if (o.pickTool.empty()) return false;
		any = true;
	}
	return any;
}

// SAVE A RIVER AND EVERYTHING UPSTREAM OF IT. Segment `seg` of the river network `ov` (Overlay::riverNet,
// one segment per reach) is the river the user right-clicked; the host knows the network's topology
// (src/hydrology.jl `_hydro_save_upstream`: each reach starts where the reaches above it end) and writes
// that reach plus every reach draining into it, recursively, to the file picked here — a GMT ASCII
// multisegment table, or a GeoPackage / Shapefile / KML / GeoJSON, by the extension. The reach is
// named to the host by its index AND its two ends, so the host can check it is talking about the same line.
static void riverSaveUpstream(Scene *s, const Overlay &ov, int seg) {
	if (!s || seg < 0 || seg >= ov.nseg) return;
	if (!g_juliaEval) {
		QMessageBox::warning(s->win, "Save river", "Saving a river needs the Julia/GMT host.");
		return;
	}
	std::vector<std::vector<std::array<double,3>>> pl;
	lineGatherPolylines(s, LineRef{ LK_Overlay, ov.actor.Get() }, pl);
	if (seg >= (int)pl.size() || pl[seg].size() < 2) return;
	const auto &a = pl[seg].front(), &b = pl[seg].back();
	QString fn = QFileDialog::getSaveFileName(s->win, "Save river and its upstream network",
		prefStartDir("river_upstream.txt"),
		"GMT multisegment table (*.txt *.dat *.gmt);;GeoPackage (*.gpkg);;Shapefile (*.shp);;KML (*.kml);;"
		"GeoJSON (*.geojson);;All files (*)");
	if (fn.isEmpty()) return;
	rememberStartDir(fn);
	auto num = [](double v) { return QString::number(v, 'g', 17); };
	const QString cmd = QString("InteractiveGMT._hydro_save_upstream(Ptr{Cvoid}(UInt(%1)), raw\"%2\", %3, %4, %5, %6, %7, raw\"%8\")")
		.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(QString::fromStdString(ov.name)).arg(seg)
		.arg(num(a[0])).arg(num(a[1])).arg(num(b[0])).arg(num(b[1])).arg(QDir::toNativeSeparators(fn));
	std::vector<char> buf(1 << 14);
	QApplication::setOverrideCursor(Qt::WaitCursor);
	const int n = g_juliaEval(s, cmd.toUtf8().constData(), buf.data(), (int)buf.size());
	QApplication::restoreOverrideCursor();
	QString out = QString::fromUtf8(buf.data(), n < 0 ? -n : n).trimmed();
	if (out.size() >= 2 && out.startsWith('"') && out.endsWith('"')) out = out.mid(1, out.size() - 2);
	if (n < 0 || !out.startsWith("ok|")) {
		QMessageBox::warning(s->win, "Save river", out.isEmpty() ? QString("Could not save the river.") : out);
		return;
	}
	if (s->win) s->win->statusBar()->showMessage(out.mid(3), 6000);
}

// The unified right-click menu for a line object: "Line properties…" plus the kind's own actions
// (profile: save / delete; overlay & polygon: hide; polygon: delete). Shared by the 3-D-view
// right-click hit-test and the Scene Objects list rows, so both routes give the same menu.
static void popupLineObjectMenu(Scene *s, const LineRef &lr, const QString &name, const QPoint &gp) {
	if (!s || !lr.actor) return;
	QMenu m(s->win);
	vtkActor *a = lr.actor;

	// Is this a "Nested grids" rectangle, a Draw-Fault line, or an Import-Model-Slip patch?
	bool isNestRect = false, isFault = false, isSlip = false, isRectShape = false;
	if (lr.kind == LK_Polygon) {
		const int pi = polyIndexOfActor(s, a);
		if (pi >= 0 && s->polys[pi].nestKind == 1) isNestRect = true;
		if (pi >= 0 && s->polys[pi].isFault)       isFault = true;
		if (pi >= 0 && s->polys[pi].isSlip)        isSlip = true;
		if (pi >= 0 && (s->polys[pi].isRect || s->polys[pi].nestKind == 1)) isRectShape = true;
	}
	// The matching Overlay entry (LK_Overlay only) -- used below both to gate "Line length…"/
	// "Azimuth…"/"Convert to points" off a SHAPENC boundary (isShapencBoundary) and to offer "Plot
	// interior points" when it carries a stashed swarm (interiorXYZ). One lookup, two uses.
	Overlay *ovp = nullptr;
	if (lr.kind == LK_Overlay)
		for (auto &o : s->overlays) if (o.actor.Get() == a) { ovp = &o; break; }
	// A tool's guide line (Overlay::pickTool): a picture of where something is, not data.
	const bool guide = ovp && !ovp->pickTool.empty();

	// ...whose first property is pointing its tool at it — the same request as the dialog's own
	// "Pick … in the view" button.
	if (guide && g_overlayToolPick) {
		const std::string tool = ovp->pickTool, verb = ovp->pickVerb, nm = ovp->name;
		m.addAction(QString::fromStdString(ovp->pickLabel.empty() ? "Pick in the tool" : ovp->pickLabel),
		            [s, tool, verb, nm]() { if (g_overlayToolPick) g_overlayToolPick(s, tool, verb, nm); });
		m.addSeparator();
	}

	// A line standing for a lon/lat box (Tools > Geocoder's place rectangle): the Tiles Tool opened on
	// that box, zoomed in and with the tiles covering it already selected — pick a provider and GO.
	// A field polygon on a window with no background (RemoteS HLS): the same, worded "Get me a
	// background" and offered only while no raster is on screen (sceneShowsRaster).
	if (ovp && ovp->hasTilesBox && !(ovp->tilesBackground && sceneShowsRaster(s))) {
		const double W = ovp->tilesBox[0], E = ovp->tilesBox[1], S = ovp->tilesBox[2], N = ovp->tilesBox[3];
		m.addAction(ovp->tilesBackground ? "Get me a background" : "Tiles Tool on this area…", [s, W, E, S, N]() {
			// After the menu is gone: a dialog raised from inside the popup's grab never reaches the front.
			if (sceneAlive(s) && s->win)
				QTimer::singleShot(0, s->win, [s, W, E, S, N]() { if (sceneAlive(s)) tilesToolOpenOn(s, W, E, S, N); });
		});
		m.addSeparator();
	}

	// A RIVER NETWORK: save the river under the cursor with every river upstream of it. Only a
	// right-click ON a river in the view says which one (Scene::menuSeg); from the Scene Objects row
	// there is no river to start from, so the item says how to get one.
	if (ovp && ovp->riverNet) {
		const int seg = s->menuSeg;
		if (seg >= 0) {
			vtkActor *ra = ovp->actor.Get();      // re-found by its actor: the overlay list may move meanwhile
			m.addAction("Save this river and its upstream network…", [s, ra, seg]() {
				for (const auto &o : s->overlays) if (o.actor.Get() == ra) { riverSaveUpstream(s, o, seg); return; }
			});
		}
		else
			m.addAction("Save a river and its upstream network: right-click the river in the view")->setEnabled(false);
		// Each river SYSTEM (an outlet and every river draining to it) in a colour of its own, or the
		// whole network back in its line colour. The host knows the topology (_hydro_paint_systems).
		const std::string net = ovp->name;
		QAction *paint = m.addAction("Paint each river system in its own colour");
		paint->setCheckable(true);
		paint->setChecked(!ovp->segRGB.empty());
		QObject::connect(paint, &QAction::toggled, [s, net](bool on) {
			if (!g_juliaEval || !sceneAlive(s)) return;
			const QString cmd = QString("InteractiveGMT._hydro_paint_systems(Ptr{Cvoid}(UInt(%1)), raw\"%2\", %3)")
				.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(QString::fromStdString(net)).arg(on ? "true" : "false");
			std::vector<char> buf(1 << 12);
			const int n = g_juliaEval(s, cmd.toUtf8().constData(), buf.data(), (int)buf.size());
			QString out = QString::fromUtf8(buf.data(), n < 0 ? -n : n).trimmed();
			if (out.size() >= 2 && out.startsWith('"') && out.endsWith('"')) out = out.mid(1, out.size() - 2);
			if (n < 0 || !out.isEmpty()) QMessageBox::warning(s->win, "River systems", out.isEmpty() ? QString("Failed.") : out);
		});
		m.addSeparator();
	}

	// A fault line's (or slip patch's) first property is the elastic-deformation dialog. For a slip
	// patch the dialog opens seeded from THIS patch (faultRunDialog finds it via polyIndexOfActor) and
	// lists every patch of the model in its Faults combo.
	if (isFault || isSlip) {
		m.addAction("Vertical elastic deformation", [s, a]() { faultRunDialog(s, a); });
		// A DRAWN TRACE only (not a slip patch): send its origin, true length and azimuth to the Fault
		// plane demo. Dip, rake, width, depth and slip cannot be read off a line on a map, so the demo
		// keeps whatever it has for those and the user completes them there.
		if (isFault)
			m.addAction("Show in Fault plane", [s, a]() { showFaultTraceInFaultPlane(s, a); });
		m.addSeparator();
	}

#ifdef GMTVTK_MBEDITVIZ
	// A line area on a grid made from this window's swath cloud: "Show point-cloud" opens the cloud's
	// soundings inside it in a view of their own, with their own 3D Soundings, to refine the flags.
	if (lr.kind == LK_Polygon) {
		const int pi = polyIndexOfActor(s, a);
		bool cloudGrid = false;
		for (const auto &ex : s->extras) cloudGrid = cloudGrid || ex.mbCloudGrid;
		if (pi >= 0 && s->polys[pi].isLineArea && s->polys[pi].v.size() >= 4 && cloudGrid &&
		    mb3dsdgCloudGood(s, nullptr, 0) >= 0) {
			m.addAction("Show point-cloud", [s, a]() {
				const int k = polyIndexOfActor(s, a);
				if (k >= 0) mbShowAreaCloud(s, s->polys[k].v);
			});
			m.addSeparator();
		}
	}
#endif

	// An MB-System navigation track (or its swath bounds): its first properties are the editors
	// mbgrdviz's Action menu opens, on THIS track.
	if (ovp && !ovp->mbNav.empty()) {
		std::vector<std::pair<std::string, int>> own;
		if (!ovp->mbFile.empty())
			own.push_back({ovp->mbFile, ovp->mbFormat});
		addMbSystemMenu(m, { ovp->mbNav }, s->win, own, s);
	}

	// EVERY nested rectangle carries the nesting actions at the TOP of the menu, so the chain can
	// be extended from any level (each "New nested grid" inherits its parent's nesting behaviour).
	if (isNestRect) {
		m.addAction("Show nesting info", [s, a]() { nestShowInfo(s, a); });
		m.addAction("Create blank grid", [s, a]() { nestCreateBlankGrid(s, a); });
		m.addAction("New nested grid",   [s]()    { nestNewChild(s); });
		m.addSeparator();
	}

	// Slip-model patches (Import Model Slip) have ONLY the elastic-deformation dialog — no line
	// properties, save, table, measurements, or delete. The GROUP carries the delete action.
	const int api = (lr.kind == LK_Polygon) ? polyIndexOfActor(s, a) : -1;
	const bool isArrowShape = api >= 0 && s->polys[api].isArrow;       // a drawn arrow (SH_Arrow)
	if (!isSlip) {
		m.addAction("Line properties…", [s, lr]() { showLineProperties(s, lr); });
		if (isArrowShape)                                                 // its GMT vector attributes
			m.addAction("Arrow properties…", [s, a]() { showArrowProperties(s, a); });
		// Drape this element on the terrain, or put it back on its own z. Offered only where there IS
		// a ground to clamp to; checkable, because it is a state the user flips both ways.
		if (!guide && lineCanClamp(s, lr)) {
			QAction *cl = m.addAction("Clamp to ground");
			cl->setCheckable(true);
			cl->setChecked(lineIsClamped(s, lr));
			cl->setToolTip("Drape the element on the surface below it (unchecked = its own z)");
			QObject::connect(cl, &QAction::triggered, [s, lr](bool on) { lineSetClamped(s, lr, on); });
		}
		// A Vector Wizard product writes the trace it came from (the whole trace, whichever tone was clicked).
	if (ovp && !ovp->vwKey.empty()) {
		const std::string key = ovp->vwKey;
		m.addAction("Save as SVG / EPS / PDF / DEF…", [s, key]() { vwSaveProduct(s, key); });
		m.addSeparator();
	}
	// A line overlay's rings can be FILLED (a polygon file, a traced picture's colour layer): the
		// area takes the line colour, a ring inside a ring is a hole. Checkable, a state flipped both ways.
		// Not on an overlay whose maker said it is never an area (Overlay::noFill: the MB-System swath tracks).
		if (ovp && ovp->mode == 1 && !ovp->noFill && !guide) {
			QAction *fa = m.addAction("Fill polygons");
			fa->setCheckable(true);
			fa->setChecked(ovp->filled);
			fa->setToolTip("Paint the area the rings enclose in the line colour (a ring inside a ring is a hole)");
			QObject::connect(fa, &QAction::triggered, [s, a](bool on) { overlaySetFilled(s, a, on); });
		}
		m.addAction(isNestRect ? "Save rectangle…"
				  : isFault    ? "Save trace fault…"
				  : (lr.kind == LK_Polygon && lineClosedRing(s, lr) ? "Save polygon…" : "Save line…"),
					[s, lr]() { lineSavePoints(s, lr); });   // 2D / 3D (grid-interpolated z)
		// EVERY vector element can be copied, not just saved: the coordinates go to the clipboard
		// through `lineTableText` — the SAME text the Save dialog's own Copy button and the written
		// file are built from, so the three can never disagree. 3-D (grid-interpolated z) whenever the
		// element has a z worth writing, exactly as the file would.
		m.addAction("Copy to Clipboard", [s, lr]() {
			std::vector<std::vector<std::array<double,3>>> polylines;
			lineGatherPolylines(s, lr, polylines);
			if (polylines.empty()) return;
			bool have3D = false;
			for (const auto &pl : polylines) {
				double z0 = 0;  bool first = true;
				for (const auto &p : pl) {
					if (first) { z0 = p[2];  first = false;  continue; }
					if (std::abs(p[2] - z0) > 1e-12) { have3D = true;  break; }
				}
				if (have3D) break;
			}
			QApplication::clipboard()->setText(lineTableText(s, polylines, have3D));
			if (s->win) s->win->statusBar()->showMessage("Coordinates copied to clipboard", 4000);
		});
		if ((!ovp || !ovp->noDataTable) && !isArrowShape)                    // e.g. mgd77 cruise tracks, a drawn arrow: no table
			m.addAction("Show data table…",                                  // floating vertex table viewer
						[s, lr, name]() { showLineDataTable(s, lr, name); });
	}

	// "Copy me": lines, polylines and polygons only — not a rectangle (isRectShape, axis-aligned edits
	// mean a "free" copy would violate that constraint), not a fault trace or slip patch (own dedicated
	// dialog/menu). A circle has no distinguishing flag from a generic closed polygon anywhere else in
	// this menu either, so it rides along as one, same as everywhere else.
	if (!isSlip && !isFault && !isRectShape && lr.kind == LK_Polygon) {
		const int cpi = polyIndexOfActor(s, a);
		if (cpi >= 0)
			m.addAction("Copy me", [s, cpi]() { if (cpi < (int)s->polys.size()) copyMeStart(s, s->polys[cpi]); });
	}

	// ANY drawn rectangle (plain or "Nested grids") gets a numeric limits editor -- a Mirone-style
	// "Limits" window (N/W/E/S edit boxes, no geographic checkbox, "-R" previews the string).
	if (!isSlip && isRectShape)
		m.addAction("Rectangle limits (edit)…", [s, a]() { showRectLimitsDialog(s, a); });

	// A line overlay made only of CLOSED RINGS — "Digitize whites"' outline of a mask, its holes included —
	// is a set of polygons: it gets the AREA, whatever its vertex count (a traced outline has thousands,
	// which the small-object gate below exists to keep away from length/azimuth, not from an area).
	// The host measures every ring and takes the holes off (_poly_area, measure.jl).
	// Right-clicked ON one of its polygons in the view (s->menuSeg): the area of THAT polygon only (its
	// outer ring minus its own holes). From its Scene Objects row (no segment): the whole outline.
	const int pickSeg = (lr.kind == LK_Overlay) ? s->menuSeg : -1;
	const bool ringSet = !isSlip && lineOverlayClosedRings(s, lr);
	if (ringSet)
		m.addAction("Area under polygon…", [s, lr, pickSeg]() {
			if (pickSeg < 0) { lineRunMeasure(s, lr, "_poly_area", true); return; }
			const std::vector<int> region = overlayRingRegion(s, lr, pickSeg);
			if (!region.empty()) lineRunMeasure(s, lr, "_poly_area", true, region);
		});

	// CRS-aware measurements (length(s) + azimuth(s) for lines/polygons; area for closed polygons).
	// Gated to small objects so coastlines / large imports don't get them (lineMeasurable). The "(s)"
	// turns plural on a polyline (>1 segment); a polyline shows a table, a single line a number (!many).
	if (!isSlip && lineMeasurable(s, lr)) {
		if (lineClosedRing(s, lr)) {
			// Rectangles & generic polygons (closed rings): AREA only — NEVER line length / azimuth.
			// A "Nested grids" rectangle is excluded: it drives the nesting chain + its own blank grid,
			// so an area figure / transplant-into-host make no sense on it (the transplant lives on that
			// rect's "layerN" blank-grid row instead — see gridObjectMenu).
			if (!isNestRect) {
				m.addAction("Area under polygon…", [s, lr]() { lineRunMeasure(s, lr, "_poly_area", true); });
				// A REAL grid, not the fake 2x2 all-zero placeholder a vector-only empty-launcher
				// promote uses — the shared gate, same one "Extract profile…" uses.
				const bool hasRealGrid = sceneHasRealGrid(s);
				// On a grid: implant an external grid clipped to this rectangle (Grid Tools > Transplant).
				// "Undo transplant" shows ONLY while a transplant is applied+not-yet-undone (Julia keeps the
				// flag current via gmtvtk_set_transplant_undo); it disappears once undone here or via Ctrl+Z.
				if (!isSlip && hasRealGrid) {
					m.addAction("Transplant 2nd grid…", [s, lr]() { rectTransplant(s, lr); });
					if (s->transplantUndoAvail)
						m.addAction("Undo transplant", [s]() { rectTransplantUndo(s); });
				}
				// "Roi Crop Tools" (Mirone draw_funs.m item_tools): crop this rectangle out of the
				// window's primary grid and/or image into a new window.
				if (!isSlip && (hasRealGrid || sceneHasImage(s))) {
					QMenu *roi = m.addMenu("Roi Crop Tools");
					// "Crop Grid" only where a GRID is what is displayed in the rectangle: over an image
					// (seenImageAt at its centre — the resolver the readout and the crop itself use) the
					// rectangle is cropping a picture, and a grid entry would cut the layer under it.
					double rw, re, rs, rn;
					const bool imageShown = lineBBox(s, lr, rw, re, rs, rn) &&
					                        seenImageAt(s, 0.5 * (rw + re), 0.5 * (rs + rn)).valid;
					if (hasRealGrid && !imageShown)
						roi->addAction("Crop Grid", [s, lr]() { rectRoiCrop(s, lr, "grid"); });
					// Mirone (draw_funs.m:409-413) shows Crop Image / Crop Image (with coords) for a
					// GRID too, not only when a separate bitmap image is loaded — its own architecture
					// always has an underlying rendered image for a grid display. Match that: show
					// both whenever EITHER a grid or a real image is present, not gated on image alone.
					if (hasRealGrid || sceneHasImage(s)) {
						roi->addAction("Crop Image", [s, lr]() { rectRoiCrop(s, lr, "image"); });
						roi->addAction("Crop Image (with coords)", [s, lr]() { rectRoiCrop(s, lr, "image_coords"); });
					}
					// This window is showing an Ocean Color BROWSE image (the L4 picture) and knows the
					// address of the L3 data behind it — so a rectangle drawn on the picture can fetch the
					// real grid and load ONLY that box out of it. Offered only when that address exists;
					// `ocBtnUrl` is set when the browse image was placed.
					if (!s->ocBtnUrl.empty())
						roi->addAction("Ocean Color: load only this region",
						               [s, lr]() { rectOceanColorRegion(s, lr); });
				}
				// A rectangle on a display with a KNOWN CRS names a piece of the Earth, so GMT's remote
				// datasets can be fetched over it — the Earth regions "Dataset to bring back", with the
				// rectangle as the region. Nothing needs to be loaded under it, only the referencing.
				if (!isSlip && isRectShape && s->hasCRS()) {
					// By size: the remote datasets only make sense over > 50 km2; a rectangle of
					// <= 100 km2 inside mainland Portugal can also call the DGT LIDAR over it.
					double gw, ge, gs, gn;
					if (lineBBox(s, lr, gw, ge, gs, gn)) {
						sceneToLonLat(s, gw, ge, gs, gn);
						const double km2 = lonLatBoxKm2(gw, ge, gs, gn);
						if (km2 > 50.0)
							m.addAction("GMT remote dataset over this rectangle…", [s, lr]() {
								double rw, re, rs, rn;
								if (lineBBox(s, lr, rw, re, rs, rn)) rectRemoteDataset(s, rw, re, rs, rn);
							});
						if (km2 <= 100.0 && lonLatBoxInMainlandPT(gw, ge, gs, gn))
							m.addAction("DGT LIDAR (Portugal)…", [s, gw, ge, gs, gn]() {
								rectDgtLidar(s, gw, ge, gs, gn);
							});
					}
				}
			}
		} else {
			// Open lines / polylines only: length(s) + azimuth(s). Not for a SHAPENC boundary line
			// (user: a coverage OUT/IN boundary is not a thing you measure the length/azimuth of) --
			// Extract profile below keeps its OWN gate (a real grid may still legitimately underlie a
			// boundary added into an already-populated window), so this is scoped to just these two.
			if (!ovp || !ovp->isShapencBoundary) {
				const bool    many = lineSegmentCount(s, lr) > 1;
				const QString sfx  = many ? "s" : "";
				m.addAction(QString("Line length%1…").arg(sfx), [s, lr, many]() { lineRunMeasure(s, lr, "_line_length",  !many); });
				m.addAction(QString("Azimuth%1…").arg(sfx),     [s, lr, many]() { lineRunMeasure(s, lr, "_line_azimuth", !many); });
			}
			// Grid profile along the line (grdtrack) — only when this line actually sits on a REAL
			// grid (sceneHasRealGrid, the shared gate).
			if (sceneHasRealGrid(s))
				m.addAction("Extract profile…", [s, lr]() { lineExtractProfile(s, lr); });
		}
	}
	m.addSeparator();
	if (lr.kind == LK_Profile) {
		// The Ctrl+drag track is a line like any other, so it carries "Extract profile…" too — the SAME
		// action, through the SAME lineExtractProfile, so it re-samples with grdtrack at full grid
		// resolution (the live drag samples 300 points) on the DISPLAYED grid and opens the X,Y plot.
		if (sceneHasRealGrid(s))
			m.addAction("Extract profile…", [s, lr]() { lineExtractProfile(s, lr); });
		m.addAction("Save profile (with distance)…", [s]() {
			if (!s->profPD || !s->profPD->GetPoints()) return;
			QString fn = QFileDialog::getSaveFileName(s->win, "Save profile", prefStartDir("profile.txt"),
													  "Text (*.txt *.dat);;All files (*)");
			if (fn.isEmpty()) return;
			rememberStartDir(fn);
			QFile f(fn);
			if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return;
			QTextStream out(&f);
			out << "# distance\tx\ty\tz\n";
			vtkPoints *pts = s->profPD->GetPoints();
			const vtkIdType np = pts->GetNumberOfPoints();
			for (vtkIdType i = 0; i < np; ++i) {
				double p[3]; pts->GetPoint(i, p);
				const double dd = (i < (vtkIdType)s->profS.size()) ? s->profS[i] : 0.0;
				out << dd << '\t' << p[0] << '\t' << p[1] << '\t' << p[2] << '\n';
			}
			f.close();
		});
		m.addAction("Delete profile", [s]() { profileClear(s); rebuildSceneObjects(s); });
	}
	else if (lr.kind == LK_Polygon) {
		// Slip-model patches have no delete action; the GROUP carries it.
		if (!isSlip) {
			m.addAction(isNestRect ? "Delete rectangle" : isFault ? "Delete fault trace"
					  : lineClosedRing(s, lr) ? "Delete polygon" : "Delete line",
						[s, a]() { polygonDelete(s, a); });   // Hide = the Scene Objects checkbox
		}
	}
	else {                                               // overlay line (Coastlines, Boundaries, Rivers, imports)
		// Line <-> points toggle: a dropped x,y table draws as a polyline by default; this converts it
		// to a scatter of points (and back). Label reflects the CURRENT mode. Not for a SHAPENC
		// boundary (user: converting a coverage OUT/IN polygon to a point scatter makes no sense), nor
		// for any overlay flagged noConvertToPoints (e.g. Magnetic isochrons -- length/azimuth still
		// make sense there, just not the points scatter).
		if (!ovp || !(ovp->isShapencBoundary || ovp->noConvertToPoints)) {
			const int omode = overlayMode(s, a);
			if (omode == 1)
				m.addAction("Convert to points", [s, a]() { overlaySetMode(s, a, 1); });
			else if (omode == 0)
				m.addAction("Convert to line",   [s, a]() { overlaySetMode(s, a, 0); });
		}
		// SHAPENC "bounded ensemble" OUT polygon (shapenc.jl/drop.jl): its hidden point swarm rides
		// along in Overlay::interiorXYZ instead of being added to the scene. One-shot -- once added,
		// the swarm is its OWN overlay with its own Scene Objects row/checkbox/Delete, so the item
		// just disappears rather than needing a second "hide interior points" state to track here.
		if (ovp && !ovp->interiorXYZ.empty() && !ovp->interiorAdded) {
			m.addAction("Plot interior points", [s, ovp]() {
				const int n = (int)ovp->interiorXYZ.size() / 3;
				if (n <= 0) return;
				const std::vector<int> pseg = { 0, n };
				// Same groupName as the OUT polygon itself -- stays under the SAME master file handle
				// (SACRED_LAW.md: "each file creates its own master handle", ALL of it, not just the
				// boundary rows), not a separate ungrouped row.
				const char *gn = ovp->groupName.empty() ? nullptr : ovp->groupName.c_str();
				addOverlay(s, ovp->interiorXYZ.data(), n, pseg.data(), 1, /*mode=*/0,
				           1.0, 0.0, 0.0, 0.0, 0.0, (ovp->name + " interior points").c_str(), gn,
				           /*info=*/nullptr, /*interiorXYZ=*/nullptr, /*nInterior=*/0,
				           /*isShapencBoundary=*/false, /*isShapencInteriorPoints=*/true);
				ovp->interiorAdded = true;
			});
		}
		// A dropped "x y text" table's per-ROW text (drop.jl's `_ds_vertex_texts`, gmtread's own
		// trailing text column) rides along as Overlay::vertexInfo -- already used for hover
		// (pickOverlayInfoAt). This offers plotting that SAME text as billboard labels, one per
		// vertex, exactly the mechanism Geography's city names use (_add_city_labels!,
		// gmtvtk_add_texts_h) -- never a second label kind. Opt-in (checkable): unchecking removes
		// just the labels group, the line itself is untouched.
		if (ovp && !ovp->vertexInfo.empty()) {
			QAction *lab = m.addAction("Show point labels", [s, ovp]() {
				if (ovp->labelsShown) {
					// THE label-batch deletion (50_scene.cpp), the same one the batch's own row Remove
					// and the parent overlay's delete run — it also clears labelsShown/labelsGroup here,
					// and takes the "(points)" layer that batch's menu may have made.
					if (!ovp->labelsGroup.empty()) textBatchDelete(s, ovp->labelsGroup);
					ovp->labelsShown = false;
					return;
				}
				vtkPoints *pts = ovp->baseLine ? ovp->baseLine->GetPoints() : nullptr;
				if (!pts) return;
				const int n = (int)pts->GetNumberOfPoints();
				if (n != (int)ovp->vertexInfo.size()) return;
				std::vector<double> xy(2 * n);
				for (int i = 0; i < n; ++i) {
					double p[3]; pts->GetPoint(i, p);
					xy[2*i] = p[0]; xy[2*i + 1] = p[1];
				}
				std::string blob;
				for (int i = 0; i < n; ++i) {
					blob += ovp->vertexInfo[i];
					if (i + 1 < n) blob += '\x1e';
				}
				if (ovp->labelsGroup.empty())
					ovp->labelsGroup = ovp->name + " (labels)";
				addTextsBatch(s, xy.data(), blob.c_str(), n, 0.0, 0.0, 0.0, 9, nullptr, 0, 0,
				              ovp->labelsGroup.c_str(), nullptr, 0, nullptr, nullptr, 0);
				ovp->labelsShown = true;
			});
			lab->setCheckable(true);
			lab->setChecked(ovp->labelsShown);
		}
		// The per-SEGMENT twin: a line whose segments are named things (GADM provinces, plate
		// boundaries) can put those names on the map, one per segment at its centroid.
		if (ovp && !ovp->info.empty() && !guide) {
			QAction *nm = m.addAction("Show names", [s, ovp]() { overlayToggleNames(s, ovp); });
			nm->setCheckable(true);
			nm->setChecked(ovp->namesShown);
			nm->setToolTip("Plot each segment's own name at its centre");
		}
		// The points overlay "Plot interior points" itself created (its OWN row, not the OUT polygon):
		// "Quick grid" (gridding a scattered point cloud into a regular grid -- Auto estimates the
		// increment from the data spacing, Set increments… asks for it explicitly; NEITHER actually
		// grids yet, that's deferred) and "Point cloud view" (real 3-D: Z axis, colour-by-height,
		// rubber-band select -- InteractiveGMT.view_points, via a temp-file bridge since the point
		// count can be in the hundreds of thousands, too large to embed in a Julia eval string).
		if (ovp && ovp->isShapencInteriorPoints) {
			QMenu *qg = m.addMenu("Quick grid");
			qg->addAction("auto", [s]() {
				if (s->win) s->win->statusBar()->showMessage("Quick grid (auto): not implemented yet.", 4000);
			});
			qg->addAction("set increments", [s]() {
				QDialog dlg(s->win);
				dlg.setWindowTitle("Quick grid — increments");
				QFormLayout *fl = new QFormLayout(&dlg);
				QLineEdit *exI = new QLineEdit(&dlg);
				QLineEdit *eyI = new QLineEdit(&dlg);
				exI->setValidator(new QDoubleValidator(0.0, 1e30, 12, exI));
				eyI->setValidator(new QDoubleValidator(0.0, 1e30, 12, eyI));
				fl->addRow("Increment X:", exI);
				fl->addRow("Increment Y:", eyI);
				QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
				fl->addRow(bb);
				QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
				QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
				if (dlg.exec() == QDialog::Accepted && s->win)   // OK is the ONE action button -- gridding itself not implemented yet
					s->win->statusBar()->showMessage("Quick grid (increments): not implemented yet.", 4000);
			});
			m.addAction("Point cloud view", [s, ovp]() {
				// ALL in-process, no file (project rule: never write a temp file, no exceptions).
				// Julia calls gmtvtk_overlay_points_h back to fill its OWN buffer directly -- the
				// actor pointer + point count are embedded in the eval command exactly like
				// nestCreateBlankGrid's scene handle above, just two pointers instead of one.
				if (!ovp->baseLine || !ovp->baseLine->GetPoints()) return;
				const int n = (int)ovp->baseLine->GetPoints()->GetNumberOfPoints();
				if (n <= 0) return;
				if (!g_juliaEval) {
					QMessageBox::warning(s->win, "Point cloud view", "Needs the Julia/GMT host.");
					return;
				}
				vtkActor *actor = ovp->actor.Get();
				const QString cmd = QString("InteractiveGMT._on_pointcloud_view(Ptr{Cvoid}(UInt(%1)),Ptr{Cvoid}(UInt(%2)),%3,%4)")
				                        .arg((qulonglong)reinterpret_cast<uintptr_t>(s))
				                        .arg((qulonglong)reinterpret_cast<uintptr_t>(actor))
				                        .arg(n)
				                        .arg(s->hasCRS() ? "true" : "false");
				QTimer::singleShot(0, s->win, [s, cmd]() {
					std::vector<char> buf(1 << 12);
					int n2 = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
					if (n2 < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n2));
				});
			});
		}
		// A GSHHG coastline (Overlay::coastRes set): Mirone's "Mask > Land / Ocean" — grdlandmask, at the
		// coastline's own resolution, applied to the raster this window shows (the active grid, else the
		// topmost visible image). The result is a new derived element (coastmask.jl).
		if (ovp && !ovp->coastRes.empty()) {
			const std::string res = ovp->coastRes;
			auto runMask = [s, res](bool land) {
				std::string kind, target;
				const ActiveGrid ag = resolveActiveGrid(s);
				if (ag.valid && ag.z) { kind = "grid"; target = ag.name; }
				else {
					int best = 0; bool have = false;
					vtkProp3D *sp = surfProp(s);
					if (s->imageOnly && sp && sp->GetVisibility()) {
						kind = "image"; target = s->surfName; best = s->surfStack; have = true;
					}
					for (auto &ex : s->extras) {
						if (!ex.isImage || !ex.actor || !ex.actor->GetVisibility()) continue;
						if (!have || ex.gstack >= best) { kind = "image"; target = ex.name; best = ex.gstack; have = true; }
					}
				}
				if (kind.empty()) {
					if (s->win) s->win->statusBar()->showMessage("Mask: no grid or image on display to mask.", 4000);
					return;
				}
				if (!g_juliaEval) {
					QMessageBox::warning(s->win, "Mask", "Needs the Julia/GMT host.");
					return;
				}
				std::string esc;                          // the name as a Julia string literal
				for (char c : target) {
					if (c == '\\' || c == '"' || c == '$') esc += '\\';
					esc += c;
				}
				const QString cmd = QString("InteractiveGMT._on_coast_mask(Ptr{Cvoid}(UInt(%1)),\"%2\",%3,\"%4\",\"%5\")")
				                        .arg((qulonglong)reinterpret_cast<uintptr_t>(s))
				                        .arg(QString::fromStdString(res))
				                        .arg(land ? "true" : "false")
				                        .arg(QString::fromStdString(kind))
				                        .arg(QString::fromStdString(esc));
				QTimer::singleShot(0, s->win, [s, cmd, land]() {
					showBusyDialog(land ? "Masking land..." : "Masking ocean...");
					std::vector<char> buf(1 << 12);
					int n2 = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
					closeBusyDialog();
					if (n2 < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n2));
				});
			};
			QMenu *mk = m.addMenu("Mask");
			mk->addAction("Land",  [runMask]() { runMask(true); });
			mk->addAction("Ocean", [runMask]() { runMask(false); });
		}
		if (ringSet && pickSeg >= 0) {
			// A polygon of a many-polygon outline, clicked in the view: Delete takes THAT polygon (its
			// outer ring and its own holes) and nothing else. The whole outline goes from its row.
			m.addAction("Delete this polygon", [s, lr, pickSeg]() { overlayDeletePolygonAt(s, lr, pickSeg); });
		}
		else
			m.addAction(QString("Delete %1").arg(name),       // hide = the Scene Objects checkbox; this DELETES
						[s, a]() { overlayDelete(s, a); });
	}
	// Shared vector-pile draw-order: order this line/polygon against ALL other vector elements
	// (overlays + symbols + polygons). Not for the singleton profile track, nor for nested-grid
	// rectangles (the GRIDS carry the stacking, not their defining rectangles).
	int *stackPtr = nullptr;
	if (lr.kind == LK_Overlay)      { for (auto &o  : s->overlays) if (o.actor.Get() == a) { stackPtr = &o.stack;  break; } }
	else if (lr.kind == LK_Polygon && !isNestRect && !isSlip) { for (auto &pg : s->polys) if (pg.line.Get() == a) { stackPtr = &pg.stack; break; } }
	// Draw-order now spans ONE unified pile (base relief + grids + every vector), so a fault drawn on a
	// grid can be ordered above/below that grid even when it is the only vector. Show the actions whenever
	// there are 2+ stackable elements to reorder against.
	const size_t nVec = gatherStackItems(s).size();
	if (stackPtr && nVec > 1) {
		m.addSeparator();
		auto reRender = [s]() { if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render(); };
		QMenu *stackMenu = m.addMenu("Stack order");
		stackMenu->addAction("Place on top",    [s, stackPtr, reRender]() { restackVector(s, stackPtr, 0); reRender(); });
		stackMenu->addAction("Place at bottom", [s, stackPtr, reRender]() { restackVector(s, stackPtr, 1); reRender(); });
		stackMenu->addAction("Bring forward",   [s, stackPtr, reRender]() { restackVector(s, stackPtr, 2); reRender(); });
		stackMenu->addAction("Send backward",   [s, stackPtr, reRender]() { restackVector(s, stackPtr, 3); reRender(); });
	}
	(void)name;
	m.exec(gp);
}
