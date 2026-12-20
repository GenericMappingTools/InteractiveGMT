static void rebuildSceneObjects(Scene *s);          // defined just below; refreshed after edits

// Closing a TOOL window with the X does NOT destroy it: the window hides and PARKS as a handle at the
// bottom of its owner's Scene Objects dock, where a double-click brings it back and its own menu
// offers the real deletion. Every parkable tool (X,Y plots, the Contours dialog, …) goes on the SAME
// Scene::parkedTools list and its row is built by `rebuildSceneObjects`'s OWN row builder — so the
// handle is identical in look and behaviour to every other row, and there is never a second
// look-alike strip per tool.
static void unfoldSceneObjects(Scene *s);   // 70_window.cpp: reveal + unfold the dock
static double sceneWorldPerPixel(Scene *s); // defined below: world units per screen pixel at the focal point
static void symbolLayerMenu(Scene *s, vtkActor *act, const QPoint &gp);   // symbol-layer properties (defined below)
// Read a mesh file (.ply .obj .stl .off .byu .gltf .glb .vtk…) as a GLYPH source: triangulated,
// normalled and normalised to the unit contract every glyph here obeys (centred on the origin,
// longest side 1). Defined in 87_vtkio.cpp — the file that owns every mesh reader, so the symbol
// menu does not grow a second one (SACRED_LAW.md).
static vtkSmartPointer<vtkPolyData> vtkioReadGlyphModel(const std::string &path, std::string &err);
static void toggleShadingFold(Scene *s);            // defined in 70_window.cpp (FoldTitleBar complete there)
static void swipeRefreshAvailability(Scene *s);     // 57_swipe.cpp: the Swipe button needs >=2 rasters
static void textApplyProps(Scene *s, TextLabel &tl); // 85_polygon.cpp: re-apply font fields to the actor
static void deleteSlipGroup(Scene *s, const QString &groupName); // 85_polygon.cpp: delete all patches in a slip model
static void deleteMecaGroup(Scene *s, const QString &groupName); // 85_polygon.cpp: delete a focal-mechanism batch
static void rulerRemove(Scene *s, int idx);          // 85_polygon.cpp: delete ONE ruler (track + its labels)
static void mecaGroupPropsDialog(Scene *s, const QString &groupName, const QPoint &gp); // defined below
// THE shared "pop a floating table of this object's data" dialog (55_lineprops.cpp) — Save button
// included. Every table in the app is this one function; a second one is the violation.
// Read-only tables are lazy (cell() is kept and called while painting); editable ones come back as a
// QTableWidget. `matrixLook` = a grid/image laid out as a matrix (MATLAB's variable editor). `refWin` =
// the window whose width a wide table may grow to.
static QTableView *buildDataTableDialog(const QString &title, int nrows, const QStringList &hdr,
                                        const std::function<QString(int,int)> &cell,
                                        bool editable, std::function<void()> onSave,
                                        bool matrixLook = false, QWidget *refWin = nullptr);
static int  addSymbols(Scene *s, const double *xyz, int npts, const std::string &sym,   // defined below:
                       double sizePx, int filled, double fr, double fg, double fb,      // THE symbol-layer
                       double er, double eg, double eb, double edgeWidth,               // builder
                       const std::string &name, const char *info, bool oneShot,
                       const double *sizeScale, const double *ptRGB, const double *vec = nullptr);
// 70_window.cpp: THE read-only text popup. `onPickLine`, when given, makes a DOUBLE-CLICK on a line
// hand that whole line back — how the Earth regions listing lets a region be chosen by clicking it.
// Returns the popup, so a caller that wants to close it after a pick can.
static QDialog *showInfoText(QWidget *parent, const QString &title, const QString &text,
                             std::function<void(const QString &)> onPickLine = nullptr);

// Install the window's full-res DATA LAYER (the z buffer everything non-visual reads: hover readout,
// profile sampling, the flat-image / crop bakes). ONE setter for all seven fields — SACRED_LAW.md's
// "same operation, same function": the fields were set inline at four call sites and one of them
// (gmtvtk_view_grid's non-tiled drape path) filled gridZ/gnx/gny/gx0..gy1 but silently left
// gdx/gdy at 0, which made every gdx-gated consumer (gmtvtk_capture_rect_databaked, so Roi Crop
// Tools' "Crop Image") bail to a low-res fallback on exactly the ordinary grid window.
// `dx`/`dy` <= 0 (the usual case) derive the spacing from the extent; a caller that already knows the
// grid's own increment (gmtvtk_set_layer_image) passes it verbatim.
// `zlayout`!=0 says the CALLER's buffer is "TRB" (row-major, north first — what
// `gmtread(..., layout="TRB")` returns); the Scene keeps THAT buffer (GridZ: pinned by the host) and
// every consumer reads it through GridLay -- no copy, no transposition.
static void sceneSetGridLayer(Scene *s, const float *z, int nx, int ny,
                              double x0, double x1, double y0, double y1,
                              double dx = 0.0, double dy = 0.0, int zlayout = 0,
                              bool placeholder = false) {   // true = an image plane's flat z, not data
	if (!s || !z || nx < 1 || ny < 1) return;
	s->gridPlaceholder = placeholder;
	s->gridZ.set(z, nx, ny, zlayout);   // the host's buffer, read where it lies (GridZ) -- never a copy
	if (s->quadRoot) s->quadRoot->zlo = NAN;   // the pyramid's node z boxes are recomputed from THIS z
	s->gnx = nx; s->gny = ny;
	s->gx0 = x0; s->gx1 = x1; s->gy0 = y0; s->gy1 = y1;
	s->gdx = (dx > 0.0) ? dx : ((nx > 1) ? (x1 - x0) / (nx - 1) : 0.0);
	s->gdy = (dy > 0.0) ? dy : ((ny > 1) ? (y1 - y0) / (ny - 1) : 0.0);
	// Does this grid HAVE holes? Asked once, here, where the buffer is stored — the NaN backdrop
	// (nanPlaneUpdate) is shown only for a grid that needs one, and applyVE must not rescan a grid on
	// every camera-driven call.
	s->gridHasNaN = false;
	s->baseCategorical = false;          // a new grid is a quantity until its host says it holds classes
	if (!placeholder)
		for (float v : s->gridZ) if (std::isnan(v)) { s->gridHasNaN = true; break; }
	// The hover readout's ROUTING must follow the layer it reads — the two are one fact, so they are
	// set in one place. refreshGridColorbar does it for a GRID window; it deliberately does nothing on
	// an imageOnly one, so a bare image PROMOTED over an empty launcher kept the launcher placeholder's
	// footprint in actX0..actY1 while gridZ underneath had been replaced. Every hover then tested
	// against a box the image does not live in, found nothing, and the coordinate line stayed "ready" —
	// no coordinates on ANY re-opened image. A grid window overwrites these a moment later with the
	// active grid's own values (refreshGridColorbar), which is the same answer.
	s->actZ = &s->gridZ; s->actNx = nx; s->actNy = ny;
	s->actX0 = x0; s->actX1 = x1; s->actY0 = y0; s->actY1 = y1;
}

static void sceneMessagesUnread(Scene *s, bool on);   // 70_window.cpp — status-corner bubble's red dot

// Append one execution-error line to a window's read-only message log (so a failure in a background
// op is VISIBLE in the window, not just on the REPL's stderr). Shared by the gmtvtk_log_error export
// and the fire-and-forget g_juliaEval callers below. Best-effort / no-throw.
// `isError` is what the RED DOT means. This one console carries both failures and plain notices
// ("Saved session -> …", "already in this window; nothing was downloaded"), and a dot raised by a
// notice says nothing: the user opens the window, finds a success message, and learns to ignore the
// next dot. Notices are written and left to be found; only a failure flags the bubble.
static void sceneLogError(Scene *s, const QString &msg, bool isError = true) {
	if (!s || !sceneAlive(s) || !s->errConsole) return;
	s->errConsole->appendPlainText(QString("[%1]  %2")
		.arg(QTime::currentTime().toString("HH:mm:ss")).arg(msg));
	// The log lives in its own "Messages" dock (was the Panels > Errors tab): raise it if the user
	// already has it open, else flag the status corner's bubble so the new line isn't lost.
	if (s->msgDock && s->msgDock->isVisible()) s->msgDock->raise();
	else if (isError)                          sceneMessagesUnread(s, true);
}

// Hand a colormap NAME back to the Julia host, which recomputes CPT nodes over the surface's data
// range and ccalls gmtvtk_set_cpt to recolour live. `fig` is bound to THIS window by _console_eval.
// A NEGATIVE return flags a Julia error (|n| bytes of text) -> route it to the Errors tab.
// THE VALUE RANGE a layer's palette spans -- what a colormap pick on its Color Bar row recolours over.
// For a grid it is its z range; a VOLUME's z range is its DEPTH frame, so its own value range is used.
static void layerValueRange(const ExtraObj &ex, double &lo, double &hi) {
	if (ex.vol) { lo = ex.vol->vmin;  hi = ex.vol->vmax; }
	else        { lo = ex.zmin;       hi = ex.zmax; }
}

static void applyColormap(Scene *s, const QString &name, int gridSel) {
	if (!s || !g_juliaEval || name.isEmpty()) return;
	// Recolour the grid the Color Bar row belongs to (gridSel is the grid's UNIQUE GROUP TAG: -1 = base
	// relief, >0 = a dropped grid's tag). Resolve BY TAG (never by index — indices shift on delete) and
	// hand Julia THAT grid's own z range so the CPT spans the right grid, not the first one.
	double zmn = s->zmin, zmx = s->zmax;
	if (gridSel >= 0)
		for (auto &ex : s->extras)
			if (!ex.isImage && ex.tag == gridSel) { layerValueRange(ex, zmn, zmx); break; }
	// Address the WINDOW, not the console's `fig`. `fig` is bound from the host's figure registry, and a
	// window only lands in it when a grid PROMOTED it — so on a window whose grid arrived as an extra
	// (a grid dropped on an image, an Ocean Color subregion) there was no `fig` to bind and every
	// colormap pick died as an unbound name. The handle is what identifies a window everywhere else in
	// this file; gridSel already says which layer inside it.
	char rng[96];
	snprintf(rng, sizeof rng, "%.17g, %.17g, %d", zmn, zmx, gridSel);
	std::string cmd = "InteractiveGMT._recolor_grid(Ptr{Cvoid}(UInt(" +
	                  std::to_string((unsigned long long)reinterpret_cast<uintptr_t>(s)) + ")), \"" +
	                  name.toStdString() + "\", " + rng + ")";
	std::vector<char> buf(1 << 12);
	int n = g_juliaEval(s, cmd.c_str(), buf.data(), (int)buf.size());
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
}

// ===== COLORBAR (scalar bar strip + our own ticks/numbers) ===============================
// vtkScalarBarActor draws ONLY the coloured strip; the tick marks and numbers are our own 2D
// actors (VTK 9.6's strip has no tick geometry and its built-in labels overlap a narrow bar).
// All three are positioned from s->barX0/barY0 so the whole assembly toggles + drags as a unit.
namespace cbar {
	constexpr double W = 0.06, H = 0.40;     // frame size (normalized viewport)
	constexpr double BARRATIO = 0.30;        // coloured strip = right 30% of W
	constexpr double TICKLEN = 0.006;        // tick length (points LEFT from the strip edge)
	constexpr double LABELGAP = 0.004;       // gap between a tick's outer end and its number
}

// A bar's two axis labels (BarLabels) ride at the END of its label list, after the tick numbers —
// which own the first nTicks entries and are laid out against them: entry nTicks is the x label,
// nTicks+1 the y label. Living in the same list, they are removed, shown / hidden and grabbed for a
// drag together with the numbers by every loop that already handles those.
// ONE BarFont onto a text property — every number and label of every colour bar goes through it.
static void barApplyFont(vtkTextProperty *tp, const BarFont &f) {
	if (!tp) return;
	tp->SetFontFamilyAsString(f.family.c_str());
	tp->SetFontSize(f.size);
	tp->SetColor(f.color[0], f.color[1], f.color[2]);
	tp->SetBold(f.bold ? 1 : 0);
	tp->SetItalic(f.italic ? 1 : 0);
}

static void barAddTitles(Scene *s, std::vector<vtkSmartPointer<vtkTextActor>> &labels, const BarLabels &lab) {
	for (int k = 0; k < 2; ++k) {
		vtkSmartPointer<vtkTextActor> ta = vtkSmartPointer<vtkTextActor>::New();
		ta->SetInput((k == 0 ? lab.x : lab.y).c_str());
		vtkTextProperty *tp = ta->GetTextProperty();
		barApplyFont(tp, lab.labFont);
		tp->SetJustificationToCentered();
		tp->SetVerticalJustificationToBottom();   // rotated, "above the anchor" is to its left
		if (k == 0) tp->SetOrientation(90.0);     // x: reads up the bar
		ta->GetPositionCoordinate()->SetCoordinateSystemToNormalizedViewport();
		s->ren->AddViewProp(ta);
		labels.push_back(ta);
	}
}

// Place them: the x label up the bar's left side, clear of its numbers; the y label over its top end.
static void barLayoutTitles(Scene *s, std::vector<vtkSmartPointer<vtkTextActor>> &labels, size_t nTicks,
                            double X0, double Y0) {
	if (labels.size() < nTicks + 2) return;
	const double barLeft = X0 + cbar::W * (1.0 - cbar::BARRATIO);
	size_t nch = 0;                                  // the widest tick number, in characters
	for (size_t i = 0; i < nTicks; ++i)
		if (labels[i] && labels[i]->GetInput()) nch = std::max(nch, strlen(labels[i]->GetInput()));
	const int *sz = s->ren->GetSize();
	const double vw = (sz && sz[0] > 0) ? sz[0] : 1000.0;
	const double dpi = s->ren->GetRenderWindow() ? s->ren->GetRenderWindow()->GetDPI() : 72.0;
	const int fs = (nTicks > 0 && labels[0]) ? labels[0]->GetTextProperty()->GetFontSize() : 10;
	const double numW = nch * 0.7 * fs * dpi / 72.0 / vw;           // ~0.7 em a digit (7 pt at size 10)
	if (labels[nTicks])
		labels[nTicks]->SetPosition(barLeft - cbar::TICKLEN - cbar::LABELGAP - numW - 0.004, Y0 + cbar::H / 2);
	if (labels[nTicks + 1])
		labels[nTicks + 1]->SetPosition(barLeft + cbar::W * cbar::BARRATIO / 2, Y0 + cbar::H + 0.01);
}

// Reposition the existing colorbar actors from s->barX0/barY0 — called on build and each drag
// step. Rewrites coords in place; never recreates actors.
static void layoutColorbar(Scene *s) {
	if (!s || !s->bar) return;
	const double X0 = s->barX0, Y0 = s->barY0;
	const double barLeft = X0 + cbar::W * (1.0 - cbar::BARRATIO);
	s->bar->SetPosition(X0, Y0);
	s->bar->SetWidth(cbar::W); s->bar->SetHeight(cbar::H);
	const double lo = s->barLo, hi = s->barHi;       // active grid's display range (not the base zmin/zmax)
	const double span = (hi > lo) ? (hi - lo) : 1.0;
	for (size_t i = 0; i < s->barValues.size(); ++i) {
		const double frac = (s->barValues[i] - lo) / span;       // 0 at bottom (zmin) .. 1 at top
		const double y = Y0 + frac * cbar::H;
		if (s->barTickPts) {
			s->barTickPts->SetPoint(2*i,   barLeft,                y, 0.0);
			s->barTickPts->SetPoint(2*i+1, barLeft - cbar::TICKLEN, y, 0.0);
		}
		if (i < s->barLabels.size() && s->barLabels[i])
			s->barLabels[i]->SetPosition(barLeft - cbar::TICKLEN - cbar::LABELGAP, y);
	}
	if (s->barTickPts) s->barTickPts->Modified();
	barLayoutTitles(s, s->barLabels, s->barValues.size(), X0, Y0);
}

// Build the colorbar actors and add them to the renderer, for the colour map `lut` over [lo,hi]
// (the active grid's range — may differ from the base relief's zmin/zmax). Stores the range in
// barLo/barHi so layoutColorbar places ticks against it.
//
// `discreteN > 0` = an INDEXED image's palette legend (PaletteLegend): [lo,hi] is [0,n], one block
// per class, and the labels are the class VALUES centred in their block instead of nice-number ticks
// along a continuous ramp. Same actors, same layout, same drag — ONE colour bar in this viewer, with
// the discrete case as an argument rather than a second bar that could drift from it.
// `names` (discrete only, optional): block k is labelled names[k] instead of the number k.
static void buildColorbar(Scene *s, vtkScalarsToColors *lut, double lo, double hi, int discreteN = 0,
                          const BarLabels *lab = nullptr, const std::vector<std::string> *names = nullptr) {
	if (!s) return;
	s->barLabShown = lab ? *lab : BarLabels{};   // the owner's axis labels, drawn after the numbers
	// NO imageOnly test here. Whether a z bar is wanted is decided ONCE, by refreshGridColorbar, which
	// resolves the active grid and only reaches this function when one is displayed and wants a bar. A
	// second opinion at this depth could only ever contradict the first — and did: on a window built
	// from a bare image (an Ocean Color browse picture), refreshGridColorbar correctly resolved the grid
	// laid over it and called in, and this line silently dropped the bar on the floor.
	if (!(hi > lo)) hi = lo + 1.0;           // guard a degenerate (flat) grid
	s->barLo = lo; s->barHi = hi;
	s->bar = vtkSmartPointer<vtkScalarBarActor>::New();
	s->bar->SetLookupTable(lut);
	s->bar->SetTitle("");                    // drop the big 'Z' title
	s->bar->SetDrawTickLabels(false);        // WE draw the numbers — kill the overlapping built-ins
	s->bar->SetTextPositionToPrecedeScalarBar();
	s->bar->SetBarRatio(cbar::BARRATIO);
	// Without this, vtkScalarBarActor still auto-shrinks the PAINTED swatch inside its own
	// Position/Height box to leave internal room for label text metrics -- even with DrawTickLabels
	// off -- so the coloured strip does not reach the actor's own top/bottom edge (the strip visibly
	// stops short of the 0 tick our OWN layoutColorbar draws at the true edge). Forces the strip to
	// fill the full declared height.
	s->bar->SetUnconstrainedFontSize(true);
	s->ren->AddViewProp(s->bar);

	// A palette legend annotates the CLASSES, one label per block, centred: value k sits at k+0.5 in
	// the [0,n] range the blocks span. Nice-number ticks would be meaningless here — the pixel values
	// are names, not a measured quantity.
	if (discreteN > 0) {
		s->barValues.clear(); s->barLabels.clear();
		s->barTickPts = vtkSmartPointer<vtkPoints>::New();
		vtkNew<vtkCellArray> dlines;
		// Too many classes to label one by one: annotate every mth so the strip stays readable.
		const int lstep = (discreteN <= 24) ? 1 : (discreteN + 23) / 24;
		for (int k = 0; k < discreteN; k += lstep) {
			s->barValues.push_back(k + 0.5);
			vtkIdType a = s->barTickPts->InsertNextPoint(0, 0, 0);
			vtkIdType b = s->barTickPts->InsertNextPoint(0, 0, 0);
			dlines->InsertNextCell(2); dlines->InsertCellPoint(a); dlines->InsertCellPoint(b);
			vtkSmartPointer<vtkTextActor> ta = vtkSmartPointer<vtkTextActor>::New();
			const std::string txt = (names && k < (int)names->size() && !(*names)[k].empty()) ? (*names)[k]
			                                                                                   : std::to_string(k);
			ta->SetInput(txt.c_str());
			barApplyFont(ta->GetTextProperty(), s->barLabShown.annFont);
			ta->GetTextProperty()->SetJustificationToRight();
			ta->GetTextProperty()->SetVerticalJustificationToCentered();
			ta->GetPositionCoordinate()->SetCoordinateSystemToNormalizedViewport();
			s->ren->AddViewProp(ta);
			s->barLabels.push_back(ta);
		}
		vtkNew<vtkPolyData> dpd; dpd->SetPoints(s->barTickPts); dpd->SetLines(dlines);
		vtkNew<vtkCoordinate> dnc; dnc->SetCoordinateSystemToNormalizedViewport();
		vtkNew<vtkPolyDataMapper2D> dmap; dmap->SetInputData(dpd); dmap->SetTransformCoordinate(dnc);
		s->barTicks = vtkSmartPointer<vtkActor2D>::New();
		s->barTicks->SetMapper(dmap);
		s->barTicks->GetProperty()->SetColor(0.9, 0.9, 0.9);
		s->barTicks->GetProperty()->SetLineWidth(1.5);
		s->ren->AddViewProp(s->barTicks);
		barAddTitles(s, s->barLabels, s->barLabShown);
		layoutColorbar(s);
		return;
	}
	// Nice round tick values (800, 900, ...) at a constant 1/2/5 x10^n step.
	const double step = niceNum(niceNum(hi - lo, false) / 5.0, true);
	// Decimal places to print: driven by the tick STEP, not hard-coded. A relief grid (step 100/1000)
	// prints integers; a tsunami water range (step 0.02/0.05 m) prints "0.02", not "0". The old fixed
	// "%.0f" collapsed every fractional tick to "0"/"-0" -- the all-zero colourbar users kept hitting.
	int decimals = 0;
	if (step > 0) {
		const double d = std::floor(std::log10(step));
		if (d < 0) decimals = std::min(6, (int)(-d));
	}
	const double qscale = std::pow(10.0, decimals);
	s->barValues.clear(); s->barLabels.clear();
	s->barTickPts = vtkSmartPointer<vtkPoints>::New();
	vtkNew<vtkCellArray> tlines;
	for (double v = std::ceil(lo / step) * step; v <= hi + 1e-9 * (hi - lo); v += step) {
		s->barValues.push_back(v);
		vtkIdType a = s->barTickPts->InsertNextPoint(0, 0, 0);   // real coords set by layoutColorbar
		vtkIdType b = s->barTickPts->InsertNextPoint(0, 0, 0);
		tlines->InsertNextCell(2); tlines->InsertCellPoint(a); tlines->InsertCellPoint(b);
		// Snap a tick that rounds to zero at this precision to +0 so it never prints "-0".
		double vv = (std::llround(v * qscale) == 0) ? 0.0 : v;
		char buf[32]; snprintf(buf, sizeof buf, "%.*f", decimals, vv);
		vtkSmartPointer<vtkTextActor> ta = vtkSmartPointer<vtkTextActor>::New();
		ta->SetInput(buf);
		barApplyFont(ta->GetTextProperty(), s->barLabShown.annFont);
		ta->GetTextProperty()->SetJustificationToRight();
		ta->GetTextProperty()->SetVerticalJustificationToCentered();
		ta->GetPositionCoordinate()->SetCoordinateSystemToNormalizedViewport();
		s->ren->AddViewProp(ta);
		s->barLabels.push_back(ta);
	}
	vtkNew<vtkPolyData> tpd; tpd->SetPoints(s->barTickPts); tpd->SetLines(tlines);
	vtkNew<vtkCoordinate> nc; nc->SetCoordinateSystemToNormalizedViewport();
	vtkNew<vtkPolyDataMapper2D> tmap; tmap->SetInputData(tpd); tmap->SetTransformCoordinate(nc);
	s->barTicks = vtkSmartPointer<vtkActor2D>::New();
	s->barTicks->SetMapper(tmap);
	s->barTicks->GetProperty()->SetColor(0.9, 0.9, 0.9);
	s->barTicks->GetProperty()->SetLineWidth(1.5);
	s->ren->AddViewProp(s->barTicks);
	barAddTitles(s, s->barLabels, s->barLabShown);

	layoutColorbar(s);
}

// Aquamoto's LAND colorbar: a SEPARATE, persistent bar for the (static, file-open-time) bathymetry
// range -- `bar` above serves as the WATER bar (built the normal way by showLayerImageTail). Only
// one of the two is ever visible at once (see refreshGridColorbar), so this shares the water bar's
// screen position (barX0/barY0) rather than tracking its own. Kept as its own small function rather
// than parameterizing buildColorbar/layoutColorbar -- those are threaded through a dozen call sites
// (drag, colormap chooser, session save/restore) that all assume exactly ONE bar; this is a
// genuinely different lifecycle (built once, never retargeted to "the active grid").
static void layoutAquaLandColorbar(Scene *s) {
	if (!s || !s->aquaLandBar) return;
	const double X0 = s->barX0, Y0 = s->barY0;   // shared position: never shown at the same time as `bar`
	const double barLeft = X0 + cbar::W * (1.0 - cbar::BARRATIO);
	s->aquaLandBar->SetPosition(X0, Y0);
	s->aquaLandBar->SetWidth(cbar::W); s->aquaLandBar->SetHeight(cbar::H);
	const double lo = s->aquaLandBarLo, hi = s->aquaLandBarHi;
	const double span = (hi > lo) ? (hi - lo) : 1.0;
	for (size_t i = 0; i < s->aquaLandBarValues.size(); ++i) {
		const double frac = (s->aquaLandBarValues[i] - lo) / span;
		const double y = Y0 + frac * cbar::H;
		if (s->aquaLandBarTickPts) {
			s->aquaLandBarTickPts->SetPoint(2*i,   barLeft,                y, 0.0);
			s->aquaLandBarTickPts->SetPoint(2*i+1, barLeft - cbar::TICKLEN, y, 0.0);
		}
		if (i < s->aquaLandBarLabels.size() && s->aquaLandBarLabels[i])
			s->aquaLandBarLabels[i]->SetPosition(barLeft - cbar::TICKLEN - cbar::LABELGAP, y);
	}
	if (s->aquaLandBarTickPts) s->aquaLandBarTickPts->Modified();
	barLayoutTitles(s, s->aquaLandBarLabels, s->aquaLandBarValues.size(), X0, Y0);
}

// Built ONCE when an Aquamoto file opens (bathymetry range is static -- never re-scanned per
// slice). Mirrors buildColorbar's tick generation exactly.
static void buildAquaLandColorbar(Scene *s, vtkScalarsToColors *lut, double lo, double hi) {
	if (!s) return;
	if (s->aquaLandBar)      { s->ren->RemoveViewProp(s->aquaLandBar); s->aquaLandBar = nullptr; }
	if (s->aquaLandBarTicks) { s->ren->RemoveViewProp(s->aquaLandBarTicks); s->aquaLandBarTicks = nullptr; }
	for (auto &ta : s->aquaLandBarLabels) if (ta) s->ren->RemoveViewProp(ta);
	s->aquaLandBarLabels.clear(); s->aquaLandBarValues.clear(); s->aquaLandBarTickPts = nullptr;
	if (!(hi > lo)) hi = lo + 1.0;
	s->aquaLandBarLo = lo; s->aquaLandBarHi = hi;
	s->aquaLandBar = vtkSmartPointer<vtkScalarBarActor>::New();
	s->aquaLandBar->SetLookupTable(lut);
	s->aquaLandBar->SetTitle("");
	s->aquaLandBar->SetDrawTickLabels(false);
	s->aquaLandBar->SetTextPositionToPrecedeScalarBar();
	s->aquaLandBar->SetBarRatio(cbar::BARRATIO);
	s->aquaLandBar->SetUnconstrainedFontSize(true);   // see buildColorbar -- stops the painted strip
	                                                   // shrinking inside its own Position/Height box
	s->aquaLandBar->SetVisibility(0);   // hidden until refreshGridColorbar decides it should show
	s->ren->AddViewProp(s->aquaLandBar);

	const double step = niceNum(niceNum(hi - lo, false) / 5.0, true);
	int decimals = 0;
	if (step > 0) {
		const double d = std::floor(std::log10(step));
		if (d < 0) decimals = std::min(6, (int)(-d));
	}
	const double qscale = std::pow(10.0, decimals);
	vtkNew<vtkCellArray> tlines;
	s->aquaLandBarTickPts = vtkSmartPointer<vtkPoints>::New();
	// LAND bar MUST show a tick at exactly `lo` (sea level, 0) -- ceil(lo/step)*step can drift off lo
	// by floating-point noise and silently skip it. Build the value list explicitly: lo first, then
	// the regular step grid strictly above it (skip a regular tick that lands on/near lo already).
	std::vector<double> ticks;
	ticks.push_back(lo);
	for (double v = std::ceil(lo / step) * step; v <= hi + 1e-9 * (hi - lo); v += step) {
		if (v <= lo + 1e-9 * std::max(1.0, hi - lo)) continue;   // don't duplicate the forced `lo` tick
		ticks.push_back(v);
	}
	for (double v : ticks) {
		s->aquaLandBarValues.push_back(v);
		vtkIdType a = s->aquaLandBarTickPts->InsertNextPoint(0, 0, 0);
		vtkIdType b = s->aquaLandBarTickPts->InsertNextPoint(0, 0, 0);
		tlines->InsertNextCell(2); tlines->InsertCellPoint(a); tlines->InsertCellPoint(b);
		double vv = (std::llround(v * qscale) == 0) ? 0.0 : v;
		char buf[32]; snprintf(buf, sizeof buf, "%.*f", decimals, vv);
		vtkSmartPointer<vtkTextActor> ta = vtkSmartPointer<vtkTextActor>::New();
		ta->SetInput(buf);
		ta->GetTextProperty()->SetColor(0.9, 0.9, 0.9);
		ta->GetTextProperty()->SetFontSize(10);
		ta->GetTextProperty()->SetJustificationToRight();
		ta->GetTextProperty()->SetVerticalJustificationToCentered();
		ta->GetPositionCoordinate()->SetCoordinateSystemToNormalizedViewport();
		s->ren->AddViewProp(ta);
		s->aquaLandBarLabels.push_back(ta);
	}
	vtkNew<vtkPolyData> tpd; tpd->SetPoints(s->aquaLandBarTickPts); tpd->SetLines(tlines);
	vtkNew<vtkCoordinate> nc; nc->SetCoordinateSystemToNormalizedViewport();
	vtkNew<vtkPolyDataMapper2D> tmap; tmap->SetInputData(tpd); tmap->SetTransformCoordinate(nc);
	s->aquaLandBarTicks = vtkSmartPointer<vtkActor2D>::New();
	s->aquaLandBarTicks->SetMapper(tmap);
	s->aquaLandBarTicks->GetProperty()->SetColor(0.9, 0.9, 0.9);
	s->aquaLandBarTicks->GetProperty()->SetLineWidth(1.5);
	s->aquaLandBarTicks->SetVisibility(0);
	s->ren->AddViewProp(s->aquaLandBarTicks);
	barAddTitles(s, s->aquaLandBarLabels, s->aquaLandBarLab);
	for (size_t i = s->aquaLandBarValues.size(); i < s->aquaLandBarLabels.size(); ++i)
		s->aquaLandBarLabels[i]->SetVisibility(0);   // hidden with the rest of the Land bar

	layoutAquaLandColorbar(s);
}

static void setAquaLandColorbarVisible(Scene *s, bool on) {
	if (!s || !s->aquaLandBar) return;
	s->aquaLandBar->SetVisibility(on ? 1 : 0);
	if (s->aquaLandBarTicks) s->aquaLandBarTicks->SetVisibility(on ? 1 : 0);
	for (auto &ta : s->aquaLandBarLabels) if (ta) ta->SetVisibility(on ? 1 : 0);
}

// Show/hide the WHOLE colorbar (strip + ticks + numbers) together. The old code toggled only the
// strip, so the numbers kept floating after the strip vanished.
static void setColorbarVisible(Scene *s, bool on) {
	if (!s || !s->bar) return;
	s->bar->SetVisibility(on ? 1 : 0);
	if (s->barTicks) s->barTicks->SetVisibility(on ? 1 : 0);
	for (auto &ta : s->barLabels) if (ta) ta->SetVisibility(on ? 1 : 0);
}

static bool colorbarVisible(Scene *s) { return s && s->bar && s->bar->GetVisibility() != 0; }
// Aquamoto's LAND bar (see layoutAquaLandColorbar) shares the SAME barX0/barY0 frame as `s->bar` —
// only one of the two is ever visible at once — so drag hit-testing must treat either as "the bar".
static bool aquaLandColorbarVisible(Scene *s) { return s && s->aquaLandBar && s->aquaLandBar->GetVisibility() != 0; }

// --- colorbar left-drag, handled at the GLView widget level (60_profile.cpp), exactly like the
// polygon-vertex / text-label drags. Qt delivers the press to the widget BEFORE VTK's interactor
// adapter, so a VTK observer would lose the race to the trackball — the widget path is the only
// reliable one in this codebase. nx/ny are NORMALIZED viewport coords (bottom-up, 0..1).
// The cursor must be ON the bar itself (coloured strip + its ticks) or ON one of its numbers --
// never the empty part of the actor's frame or a margin around it.
static bool colorbarLabelHit(Scene *s, const std::vector<vtkSmartPointer<vtkTextActor>> &labels,
                             double nx, double ny) {
	if (!s->ren->GetRenderWindow()) return false;
	const int *sz = s->ren->GetRenderWindow()->GetSize();   // same pixels nx/ny were normalised by
	if (!sz || sz[0] <= 0 || sz[1] <= 0) return false;
	const double px = nx * sz[0], py = ny * sz[1];
	double bb[4];
	for (const auto &ta : labels) {
		if (!ta || !ta->GetVisibility()) continue;
		ta->GetBoundingBox(s->ren, bb);              // display pixels: xmin, xmax, ymin, ymax
		if (px >= bb[0] && px <= bb[1] && py >= bb[2] && py <= bb[3]) return true;
	}
	return false;
}
static bool colorbarHit(Scene *s, double nx, double ny) {   // cursor over the (visible) bar or a label?
	if (!s || (!colorbarVisible(s) && !aquaLandColorbarVisible(s))) return false;
	const double L = s->barX0 + cbar::W * (1.0 - cbar::BARRATIO) - cbar::TICKLEN, R = s->barX0 + cbar::W;
	const double B = s->barY0, T = s->barY0 + cbar::H;
	if (nx >= L && nx <= R && ny >= B && ny <= T) return true;
	return (colorbarVisible(s) && colorbarLabelHit(s, s->barLabels, nx, ny)) ||
	       (aquaLandColorbarVisible(s) && colorbarLabelHit(s, s->aquaLandBarLabels, nx, ny));
}
static bool colorbarGrab(Scene *s, double nx, double ny) {
	if (!colorbarHit(s, nx, ny)) return false;
	s->barDragging = true;
	s->barGrabX = nx - s->barX0;
	s->barGrabY = ny - s->barY0;
	return true;
}
static bool colorbarDragTo(Scene *s, double nx, double ny) {
	if (!s || !s->barDragging) return false;
	s->barX0 = std::min(std::max(nx - s->barGrabX, 0.05), 1.0 - cbar::W);
	s->barY0 = std::min(std::max(ny - s->barGrabY, 0.0),  1.0 - cbar::H);
	layoutColorbar(s);              // repositions s->bar (water/grid) -- harmless no-op if hidden
	layoutAquaLandColorbar(s);      // repositions the LAND bar too -- whichever is visible moves
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return true;
}
static bool colorbarRelease(Scene *s) {
	if (!s || !s->barDragging) return false;
	s->barDragging = false;
	return true;
}

// The colormap chooser: a popup of common GMT master CPTs (applied on click) plus a Custom… entry
// for any name GMT's makecpt accepts. Opened from the colorbar's Scene Objects row. `apply` is what
// a picked name DOES — the generic case recolours one grid via applyColormap (see the colorbarRow
// callers below); Aquamoto's water/land rows (aquaWaterColorbarRow/aquaLandColorbarRow) pass a
// different `apply` since their colour comes from a host-composited texture, not a scalar+LUT
// surface, and needs its own Julia entry point + a slice re-render (g_aquamotoSetCmap).
// Defined in 70_window.cpp (needs the dialog class); declared here so a Color Bar row can offer it.
static void showColorPalettes(Scene *s, int gridSel, double zmin, double zmax);
static void showCptGallery(Scene *s, int pinSel = INT_MIN, double pinMin = 0.0, double pinMax = 0.0,
                           std::function<void(const QString &)> custom = nullptr);   // 70_window.cpp — the GMT palette gallery. pinSel != INT_MIN aims it at that grid layer; `custom` applies a picked NAME itself (a layer that is not a plain grid: an image ramp, an Aquamoto side)
// …and the same editor aimed at ONE SIDE of an Aquamoto layer (0 water, 1 land): same window, same
// palettes, same z boxes — its Apply reaches the host that composites the layer instead of a LUT.
static void showColorPalettesAquaSide(Scene *s, int side, double zmin, double zmax);

// THE LIMITS THE EDITOR OPENS ON for one Aquamoto side: WHAT IS ALREADY ACTIVE, never a fresh
// opinion. Water = the CPT the layer is drawn with (`baseCz`, the nodes the last slice pushed, which
// the water bar is annotated from); land = its own bar's span. `zmin`/`zmax` are deliberately NOT
// used for water: on a tsunami those describe the SURFACE, whose dry nodes carry the land elevation,
// so they open the editor on the highest hill. ONE function, so the Color Bar row and anything else
// that opens this editor can never propose different numbers.
static void aquaSideEditorRange(Scene *s, int side, double &lo, double &hi) {
	lo = 0.0;  hi = 1.0;
	if (!s) return;
	if (side == 1) { lo = s->aquaLandBarLo;  hi = s->aquaLandBarHi;  return; }
	if (s->baseCz.size() >= 2 && s->baseCz.back() > s->baseCz.front()) { lo = s->baseCz.front();  hi = s->baseCz.back(); }
	else                                                               { lo = s->zmin;            hi = s->zmax; }
}

// `more` (optional) adds the "Color Palettes…" entry below the quick list — the full editor
// (ColorPalettesWindow, 70_window.cpp, port of Mirone's color_palettes.m). Only the rows that can
// take an ARBITRARY palette pass it: a grid's Color Bar row can, Aquamoto's water/land rows cannot
// (their colour comes from a host-composited texture built from a named cmap, see g_aquamotoSetCmap).
// THE slot holding the palette NAME of one grid layer (gridSel = its tag, -1 = the base relief), or
// nullptr when no such grid exists. Read by the Color Bar menu, written by gmtvtk_set_cpt_name_h and
// the Color Palettes editor.
static std::string *gridCptNameSlot(Scene *s, int gridSel) {
	if (!s) return nullptr;
	if (gridSel < 0) return &s->baseCptName;
	for (auto &ex : s->extras)
		if (!ex.isImage && ex.tag == gridSel) return &ex.cptName;
	return nullptr;
}

// What a Color Bar row says is in use. A palette with no name (read out of a file, edited by hand)
// is said to be exactly that, never left blank or guessed.
static QString cptNameShown(const std::string &nm) {
	return nm.empty() ? QString("custom palette") : QString::fromStdString(nm);
}

// The palette an Aquamoto side (0 water, 1 land) wears. That layer is painted by the host, which keeps
// each side's palette (aquamoto.jl `_aqua_cmap_name`), so the name is asked of it; "" when the side
// wears an editor palette or the host cannot answer.
static std::string aquaSideCptName(Scene *s, int side) {
	if (!s || !g_juliaEval) return std::string();
	const std::string cmd = "InteractiveGMT._aqua_cmap_name(Ptr{Cvoid}(UInt(" +
		std::to_string((unsigned long long)reinterpret_cast<uintptr_t>(s)) + ")), " + std::to_string(side) + ")";
	std::vector<char> buf(1 << 10);
	const int n = g_juliaEval(s, cmd.c_str(), buf.data(), (int)buf.size());
	if (n <= 0) return std::string();
	return QString::fromUtf8(buf.data(), std::min(n, (int)buf.size() - 1)).trimmed().toStdString();
}

// `current` (optional): the name of the palette the layer WEARS NOW. Given, it is the menu's first
// row (a plain label, not an action) and the matching quick-list entry is ticked. nullptr = a menu
// with no layer behind it (the group recolour), which has no single palette to name.
static void chooseColormap(Scene *s, const QPoint &gp, std::function<void(const QString&)> apply,
                           std::function<void()> more = nullptr, std::function<void()> labels = nullptr,
                           const QString *current = nullptr, std::function<void()> gallery = nullptr) {
	if (!s || !apply) return;
	static const char *kMaps[] = {
		"viridis", "turbo", "jet", "hot", "haxby", "geo", "relief", "rainbow",
		"polar", "seis", "gray", "plasma", "magma", "cividis", "roma", "vik",
		"ndvi",                                    // iGMT's own: data/cpt/ndvi.cpt (cpt.jl _cmap_arg)
	};
	QMenu m(s->win);
	if (current) {
		auto *head = new QWidgetAction(&m);
		auto *lab = new QLabel("In use: <b>" + current->toHtmlEscaped() + "</b>", &m);
		lab->setContentsMargins(8, 4, 8, 4);
		head->setDefaultWidget(lab);
		m.addAction(head);
		m.addSeparator();
	}
	for (const char *nm : kMaps) {
		const QString q = QString::fromLatin1(nm);
		QAction *a = m.addAction(q, [apply, q]() { apply(q); });
		if (current && q.compare(*current, Qt::CaseInsensitive) == 0) {
			a->setCheckable(true);
			a->setChecked(true);
		}
	}
	m.addSeparator();
	// A caller that hands over the CPT gallery gets it IN PLACE of "Custom…": the gallery's Custom tab takes
	// a typed name or a .cpt file, so the same thing is not offered twice.
	if (gallery) {
		m.addAction("Color palettes collection…", [gallery]() { gallery(); });
	}
	else {
		m.addAction("Custom…", [s, apply]() {
			bool ok = false;
			const QString nm = QInputDialog::getText(s->win, "Colormap", "GMT CPT name:",
			                                         QLineEdit::Normal, "", &ok);
			if (ok) apply(nm.trimmed());
		});
	}
	if (more) {
		m.addSeparator();
		m.addAction("Color Palettes…", [more]() { more(); });
	}
	if (labels) {
		m.addSeparator();
		m.addAction("Labels…", [labels]() { labels(); });
		m.addAction("Fonts…",  [labels]() { labels(); });   // same dialog: labels + their fonts
	}
	m.exec(gp);
}

// One font block of the colour bar dialog (family / size / bold / italic / colour), seeded from `f`.
// `read` is filled with the function that copies the widgets back into a BarFont on OK.
static QGroupBox *barFontGroup(QDialog *d, const QString &title, const BarFont &f,
                               std::function<void(BarFont&)> &read) {
	QGroupBox *g = new QGroupBox(title, d);
	QFormLayout *fl = new QFormLayout(g);
	QComboBox *eFont = new QComboBox(g);
	eFont->addItems({ "Arial", "Courier", "Times" });
	eFont->setCurrentText(QString::fromStdString(f.family));
	QSpinBox *eSize = new QSpinBox(g); eSize->setRange(4, 200); eSize->setValue(f.size);
	QCheckBox *eBold = new QCheckBox("Bold", g);   eBold->setChecked(f.bold);
	QCheckBox *eItal = new QCheckBox("Italic", g); eItal->setChecked(f.italic);
	auto col = std::make_shared<QColor>(QColor::fromRgbF(f.color[0], f.color[1], f.color[2]));
	QPushButton *eColor = new QPushButton(g);
	auto paintSwatch = [eColor](const QColor &c) { eColor->setStyleSheet("background:" + c.name()); };
	paintSwatch(*col);
	QObject::connect(eColor, &QPushButton::clicked, g, [d, col, paintSwatch]() {
		const QColor c = QColorDialog::getColor(*col, d, "Text colour");
		if (c.isValid()) { *col = c; paintSwatch(c); }
	});
	QHBoxLayout *style = new QHBoxLayout;
	style->addWidget(eBold);
	style->addWidget(eItal);
	style->addStretch(1);
	fl->addRow("Font", eFont);
	fl->addRow("Size", eSize);
	fl->addRow("Style", style);
	fl->addRow("Colour", eColor);
	read = [eFont, eSize, eBold, eItal, col](BarFont &o) {
		o.family = eFont->currentText().toStdString();
		o.size   = eSize->value();
		o.bold   = eBold->isChecked();
		o.italic = eItal->isChecked();
		o.color[0] = col->redF(); o.color[1] = col->greenF(); o.color[2] = col->blueF();
	};
	return g;
}

// "Labels…" on a Color Bar row: the bar's two axis labels — X along the bar (the quantity), Y at its
// top (the unit), GMT colorbar's -Bx+l / -By+l. `owner` finds the labels at the moment they are
// written (by tag, never a pointer held across a menu that could outlive a deleted layer); `redraw`
// rebuilds the bar that owns them.
static void colorbarLabelsDialog(Scene *s, std::function<BarLabels*()> owner, std::function<void()> redraw) {
	if (!s || !s->win || !owner) return;
	BarLabels *lab = owner();
	if (!lab) return;
	QDialog d(s->win);
	d.setWindowTitle("Color bar labels and fonts");
	QFormLayout *f = new QFormLayout(&d);
	// The two label boxes are the dialog's FIRST two line edits (gmtvtk_colorbar_labels_test fills
	// them in that order) — the font blocks below are built after them.
	QLineEdit *ex = new QLineEdit(QString::fromStdString(lab->x), &d);
	QLineEdit *ey = new QLineEdit(QString::fromStdString(lab->y), &d);
	ex->setToolTip("Written along the bar: the quantity it colours (e.g. Elevation)");
	ey->setToolTip("Written over the bar's top: the unit (e.g. m)");
	ex->setMinimumWidth(260);
	f->addRow("X label (along the bar):", ex);
	f->addRow("Y label (at its top):", ey);
	std::function<void(BarFont&)> readLab, readAnn;
	f->addRow(barFontGroup(&d, "Labels font", lab->labFont, readLab));
	f->addRow(barFontGroup(&d, "Annotations font", lab->annFont, readAnn));
	QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
	QObject::connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	f->addRow(bb);
	if (d.exec() != QDialog::Accepted) return;
	if (!(lab = owner())) return;                   // the layer went while the dialog was up
	lab->x = ex->text().trimmed().toStdString();
	lab->y = ey->text().trimmed().toStdString();
	readLab(lab->labFont);
	readAnn(lab->annFont);
	if (redraw) redraw();
}

// Shared string/font/colour editor for a text label — the ONE dialog both the Text tool's
// PLACEMENT (polyPlaceText, 85_polygon.cpp — string/font/size/colour/bold/italic chosen up front,
// not just left at TextLabel's bare defaults) and an EXISTING label's right-click "Text
// Properties…" (textPropsDialog, below) use, never two forked copies of the same form. Seeded from
// (and writes back into) the given fields directly. Returns true iff accepted with a non-empty
// string.
static bool textFontDialog(QWidget *parent, const QString &title, std::string &text,
                           std::string &font, int &size, double color[3], bool &bold, bool &italic) {
	QDialog d(parent);
	d.setWindowTitle(title);
	QFormLayout *fl = new QFormLayout(&d);
	QLineEdit *eText = new QLineEdit(QString::fromStdString(text), &d);
	QComboBox *eFont = new QComboBox(&d);
	eFont->addItems({ "Arial", "Courier", "Times" });
	eFont->setCurrentText(QString::fromStdString(font));
	QSpinBox *eSize = new QSpinBox(&d); eSize->setRange(4, 300); eSize->setValue(size);
	QCheckBox *eBold = new QCheckBox("Bold", &d);   eBold->setChecked(bold);
	QCheckBox *eItal = new QCheckBox("Italic", &d); eItal->setChecked(italic);
	QColor col = QColor::fromRgbF(color[0], color[1], color[2]);
	QPushButton *eColor = new QPushButton(&d);
	auto paintSwatch = [eColor](const QColor &c) { eColor->setStyleSheet("background:" + c.name()); };
	paintSwatch(col);
	QObject::connect(eColor, &QPushButton::clicked, [&]() {
		const QColor c = QColorDialog::getColor(col, &d, "Text colour");
		if (c.isValid()) { col = c; paintSwatch(c); }
	});
	fl->addRow("Text", eText);
	fl->addRow("Font", eFont);
	fl->addRow("Size", eSize);
	fl->addRow(eBold);
	fl->addRow(eItal);
	fl->addRow("Colour", eColor);
	QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
	fl->addRow(bb);
	QObject::connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	if (d.exec() != QDialog::Accepted) return false;
	text = eText->text().toStdString();
	if (text.empty()) return false;
	font   = eFont->currentText().toStdString();
	size   = eSize->value();
	bold   = eBold->isChecked();
	italic = eItal->isChecked();
	color[0] = col.redF(); color[1] = col.greenF(); color[2] = col.blueF();
	return true;
}

// Font / colour editor for an EXISTING text label. Reachable from the label's Scene-Objects row or
// a canvas right-click. Edits the string, family (Arial/Courier/Times — VTK's built-in faces),
// size, colour, bold and italic, then re-applies and re-renders.
static void textPropsDialog(Scene *s, vtkProp3D *act) {
	TextLabel *tl = nullptr;
	for (auto &t : s->texts) if (t.actor.Get() == act) { tl = &t; break; }
	if (!tl) return;
	if (!textFontDialog(s->widget, "Text Properties", tl->text, tl->font, tl->size, tl->color, tl->bold, tl->italic))
		return;
	textApplyProps(s, *tl);
	rebuildSceneObjects(s);                            // the row label tracks the (possibly new) text
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Right-click menu for a text label: edit properties or delete it.
static void textLabelMenu(Scene *s, vtkProp3D *act, const QPoint &globalPos) {
	QMenu m(s->widget);
	QAction *props = m.addAction("Text Properties…");
	// A label is vector data too: its position and its text, as a table line, like every other
	// vector element's Copy to Clipboard.
	QAction *clip  = m.addAction("Copy to Clipboard");
	QAction *del   = m.addAction("Remove");
	QAction *chosen = m.exec(globalPos);
	if (chosen == props) { textPropsDialog(s, act); return; }
	if (chosen == clip) {
		for (const auto &t : s->texts) {
			if (t.actor.Get() != act) continue;
			const double xfacInv = (s->xfac != 0.0) ? 1.0 / s->xfac : 1.0;
			QString txt;
			QTextStream out(&txt);
			out << "#X\tY\tZ\tText\n"
			    << QString::number(t.pos[0] * xfacInv, 'g', 10) << '\t'
			    << QString::number(t.pos[1], 'g', 10) << '\t'
			    << QString::number(t.pos[2], 'g', 10) << '\t'
			    << QString::fromStdString(t.text) << '\n';
			QApplication::clipboard()->setText(txt);
			if (s->win) s->win->statusBar()->showMessage("Label copied to clipboard", 4000);
			return;
		}
		return;
	}
	if (chosen != del) return;
	for (size_t i = 0; i < s->texts.size(); ++i) {
		if (s->texts[i].actor.Get() != act) continue;
		if (s->axesRen) s->axesRen->RemoveActor(act);
		if (s->ren)     s->ren->RemoveActor(act);   // (harmless if it was on the overlay layer)
		s->texts.erase(s->texts.begin() + i);
		rebuildSceneObjects(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return;
	}
}

// Fledermaus-style type icons for the Scene Objects rows: a tiny glyph that says, at a glance,
// what kind of element a row is (surface / image / line / points / curtain / polygon / text /
// colourbar / profile). Drawn into a 16x16 transparent pixmap (matches the small checkbox).
enum ObjIcon { IC_Surface, IC_Image, IC_Line, IC_Points, IC_Curtain,
               IC_Polygon, IC_Polyline, IC_Rect, IC_Circle, IC_Text, IC_ColorBar, IC_Profile, IC_NestRect,
               IC_Axes, IC_StraightLine, IC_Beachball, IC_LineArea, IC_Cloud, IC_Arrow, IC_Mask, IC_Iso };

static QPixmap makeObjectIcon(int kind) {
	// Drawn in a 16-unit coordinate space but rasterised at high DPI (supersampled) so the glyph
	// stays crisp instead of pixelated. LOGICAL is the on-screen size; dpr the supersample factor.
	const int    LOGICAL = 18;
	const qreal  dpr     = 4.0;
	QPixmap pm(int(LOGICAL * dpr), int(LOGICAL * dpr));
	pm.setDevicePixelRatio(dpr);
	pm.fill(Qt::transparent);
	QPainter p(&pm); p.setRenderHint(QPainter::Antialiasing, true);
	p.scale(LOGICAL / 16.0, LOGICAL / 16.0);             // map the 0..16 drawing space onto LOGICAL px
	auto dots = [&](std::initializer_list<QPointF> ps, const QColor &c) {  // small vertex handles
		p.setPen(Qt::NoPen); p.setBrush(c);
		for (const QPointF &q : ps) p.drawEllipse(q, 1.5, 1.5);
	};
	switch (kind) {
	case IC_Surface: {
		// A tilted, colour-graded mesh patch (perspective top face) — the Fledermaus "surface" look.
		const QPointF A(1, 10), B(9, 13), C(15, 7), D(7, 3);     // bottom-L, bottom-R, top-R, top-L
		const int n = 4;
		auto P = [&](double u, double v) {                       // bilinear over the quad
			QPointF bot = A * (1 - u) + B * u;
			QPointF top = D * (1 - u) + C * u;
			return bot * (1 - v) + top * v;
		};
		for (int j = 0; j < n; ++j)                              // colour cells: far(v=1) blue -> near(v=0) tan
			for (int i = 0; i < n; ++i) {
				double v = (j + 0.5) / n;
				QColor c(int(70 + 150 * (1 - v)), int(120 + 70 * (1 - v)), int(190 * v + 60));
				QPolygonF cell; cell << P((double)i/n, (double)j/n) << P((double)(i+1)/n, (double)j/n)
				                     << P((double)(i+1)/n, (double)(j+1)/n) << P((double)i/n, (double)(j+1)/n);
				p.setPen(Qt::NoPen); p.setBrush(c); p.drawPolygon(cell);
			}
		p.setPen(QPen(QColor(30, 50, 60), 0.6));                 // mesh lines
		for (int i = 0; i <= n; ++i) { p.drawLine(P((double)i/n, 0), P((double)i/n, 1));
		                               p.drawLine(P(0, (double)i/n), P(1, (double)i/n)); }
		break;
	}
	case IC_Image: {                                            // framed picture: sky + hill
		p.setPen(QPen(QColor(60, 60, 60), 1.0)); p.setBrush(QColor(150, 200, 235));
		p.drawRect(2, 3, 12, 10);
		p.setPen(Qt::NoPen); p.setBrush(QColor(110, 160, 90));
		QPolygonF hill; hill << QPointF(2, 13) << QPointF(6, 7) << QPointF(9, 11) << QPointF(12, 6) << QPointF(14, 13);
		p.drawPolygon(hill);
		p.setBrush(QColor(245, 220, 90)); p.drawEllipse(QPointF(11, 5.5), 1.6, 1.6);
		break;
	}
	case IC_Mask: {                                            // a MASK: black and white only — a black frame,
		p.setPen(QPen(Qt::black, 1.0)); p.setBrush(Qt::black);     // a white blob (the "true" region) with a
		p.drawRect(2, 3, 12, 10);                                   // black hole in it: a binary picture
		QPainterPath blob;
		blob.moveTo(4.0, 9.5);
		blob.cubicTo(3.5, 5.0, 8.5, 4.0, 10.5, 5.5);
		blob.cubicTo(13.5, 7.5, 12.5, 11.5, 9.0, 11.5);
		blob.cubicTo(6.5, 11.5, 4.3, 12.0, 4.0, 9.5);
		p.setPen(Qt::NoPen); p.setBrush(Qt::white); p.drawPath(blob);
		p.setBrush(Qt::black); p.drawEllipse(QPointF(8.6, 8.4), 1.3, 1.1);
		break;
	}
	case IC_Line: {                                            // overlay track: a clean coloured line, no handles
		p.setPen(QPen(QColor(40, 90, 170), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		QPolygonF l; l << QPointF(2, 12) << QPointF(6, 5) << QPointF(10, 10) << QPointF(14, 3);
		p.drawPolyline(l);
		break;
	}
	case IC_StraightLine: {                                    // fault trace: ONE straight diagonal segment
		p.setPen(QPen(QColor(40, 90, 170), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.drawLine(QPointF(2, 13), QPointF(14, 3));
		break;
	}
	case IC_Points: {
		p.setPen(Qt::NoPen); p.setBrush(QColor(210, 90, 60));
		const QPointF pts[5] = {{3,5},{8,3},{13,6},{5,12},{11,12}};
		for (auto &q : pts) p.drawEllipse(q, 1.8, 1.8);
		break;
	}
	case IC_Cloud: {                                           // point cloud: a dense dot swarm, coloured by depth
		static const double xy[22][2] = {{2,9},{3.5,7},{4,11},{5,5.5},{5.5,9},{6.5,12.5},{7,7},{7.5,3.5},
		                                 {8,10},{8.5,13.5},{9,5.5},{9.5,8.5},{10,12},{10.5,3},{11,6.5},
		                                 {11.5,10},{12,13},{12.5,4.5},{13,8},{13.5,11.5},{14.5,6},{6,2.5}};
		p.setPen(Qt::NoPen);
		for (const auto &q : xy) {
			const double t = (q[1] - 2.0) / 12.0;                // top blue -> bottom yellow, like the CPT
			p.setBrush(QColor::fromHsvF(0.66 * (1.0 - t), 0.85, 0.9));
			p.drawEllipse(QPointF(q[0], q[1]), 1.0, 1.0);
		}
		break;
	}
	case IC_Iso: {                                             // iso-surface: a lumpy shaded blob with contour rings
		QPainterPath blob;
		blob.moveTo(3.0, 8.5);
		blob.cubicTo(2.0, 4.0, 7.0, 1.5, 10.5, 3.0);
		blob.cubicTo(14.5, 4.5, 15.0, 9.5, 12.0, 12.5);
		blob.cubicTo(9.5, 15.0, 4.0, 14.0, 3.0, 8.5);
		p.setPen(QPen(QColor(20, 90, 100), 1.0)); p.setBrush(QColor(60, 190, 200));
		p.drawPath(blob);
		p.setBrush(Qt::NoBrush); p.setPen(QPen(QColor(20, 90, 100), 0.8));
		p.drawEllipse(QPointF(8.5, 8.5), 3.6, 3.0);
		p.drawEllipse(QPointF(8.5, 8.5), 1.5, 1.2);
		break;
	}
	case IC_Curtain: {                                         // hanging panel with a wavy bottom
		p.setPen(QPen(QColor(60, 60, 60), 1.0)); p.setBrush(QColor(120, 170, 210, 180));
		QPainterPath cp; cp.moveTo(2, 2); cp.lineTo(14, 2); cp.lineTo(14, 11);
		cp.cubicTo(12, 14, 10, 9, 8, 12); cp.cubicTo(6, 14, 4, 10, 2, 12); cp.closeSubpath();
		p.drawPath(cp);
		break;
	}
	case IC_Polygon: {                                         // irregular closed ring, fill + vertex handles
		QPolygonF poly; poly << QPointF(3, 5) << QPointF(13, 4) << QPointF(14, 11)
		                     << QPointF(8, 14) << QPointF(2, 11);
		p.setPen(QPen(QColor(40, 40, 40), 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(QColor(255, 200, 120, 150)); p.drawPolygon(poly);
		dots({{3,5},{13,4},{14,11},{8,14},{2,11}}, QColor(190, 110, 30));
		break;
	}
	case IC_Polyline: {                                        // open vertex chain, handles at the bends
		p.setPen(QPen(QColor(40, 40, 40), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		QPolygonF l; l << QPointF(2, 13) << QPointF(6, 4) << QPointF(10, 11) << QPointF(14, 4);
		p.drawPolyline(l);
		dots({{2,13},{6,4},{10,11},{14,4}}, QColor(40, 40, 40));
		break;
	}
	case IC_Rect: {                                            // rectangle, fill + corner handles
		p.setPen(QPen(QColor(40, 40, 40), 1.4)); p.setBrush(QColor(255, 200, 120, 150));
		p.drawRect(3, 4, 10, 9);
		dots({{3,4},{13,4},{13,13},{3,13}}, QColor(190, 110, 30));
		break;
	}
	case IC_Circle: {                                          // circle outline, light fill
		p.setPen(QPen(QColor(40, 40, 40), 1.4)); p.setBrush(QColor(255, 200, 120, 150));
		p.drawEllipse(QPointF(8, 8.5), 6, 6);
		break;
	}
	case IC_LineArea: {                                        // "Line area": tilted box + its central line
		p.setPen(QPen(QColor(40, 40, 40), 1.2, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
		p.setBrush(Qt::NoBrush);
		QPolygonF box; box << QPointF(1.5, 7.0) << QPointF(13.0, 3.0) << QPointF(14.5, 9.0) << QPointF(3.0, 13.0);
		p.drawPolygon(box);
		p.drawLine(QPointF(2.25, 10.0), QPointF(13.75, 6.0));
		break;
	}
	case IC_Arrow: {                                           // drawn arrow: a thin shaft and a filled head
		p.setPen(QPen(QColor(40, 40, 40), 1.2, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
		p.drawLine(QPointF(2.5, 13.5), QPointF(10.0, 6.0));
		p.setPen(Qt::NoPen); p.setBrush(QColor(40, 40, 40));
		QPolygonF head; head << QPointF(14.0, 2.0) << QPointF(12.0, 7.6) << QPointF(8.4, 4.0);
		p.drawPolygon(head);
		break;
	}
	case IC_NestRect: {                                        // "Nested grids": three concentric thin rects
		p.setPen(QPen(QColor(40, 40, 40), 0.8, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
		p.setBrush(Qt::NoBrush);
		p.drawRect(QRectF(1.5, 2.5, 13.0, 11.0));   // outer
		p.drawRect(QRectF(4.0, 4.5,  8.0,  7.0));   // middle
		p.drawRect(QRectF(6.5, 6.5,  3.0,  3.0));   // inner
		break;
	}
	case IC_Beachball: {                                      // strike-slip focal-mechanism beachball:
		// circle split by the two (vertical/horizontal) nodal planes into 4 quadrants, alternating
		// black compressional / white dilatational — the classic strike-slip "bowtie" pattern.
		const QPointF O(8, 8); const double R = 6.5;
		p.setPen(Qt::NoPen); p.setBrush(Qt::white); p.drawEllipse(O, R, R);
		p.setBrush(Qt::black);
		p.drawPie(QRectF(O.x() - R, O.y() - R, 2 * R, 2 * R), 45 * 16, 90 * 16);
		p.drawPie(QRectF(O.x() - R, O.y() - R, 2 * R, 2 * R), 225 * 16, 90 * 16);
		p.setPen(QPen(QColor(20, 20, 20), 1.0)); p.setBrush(Qt::NoBrush); p.drawEllipse(O, R, R);
		break;
	}
	case IC_Text: {
		QFont f = p.font(); f.setBold(true); f.setPointSize(11); p.setFont(f);
		p.setPen(QColor(40, 40, 40)); p.drawText(pm.rect(), Qt::AlignCenter, "T");
		break;
	}
	case IC_ColorBar: {                                        // vertical rainbow strip
		for (int y = 2; y < 14; ++y) {
			double t = (y - 2) / 12.0;
			p.setPen(QColor::fromHsvF(0.66 * (1 - t), 0.85, 0.95));
			p.drawLine(5, y, 11, y);
		}
		p.setPen(QPen(QColor(60, 60, 60), 0.8)); p.setBrush(Qt::NoBrush); p.drawRect(5, 2, 6, 11);
		break;
	}
	case IC_Profile: {                                         // axes + a profile curve
		p.setPen(QPen(QColor(120, 120, 120), 1.0)); p.drawLine(2, 13, 14, 13); p.drawLine(2, 13, 2, 3);
		p.setPen(QPen(QColor(200, 70, 60), 1.6));
		QPainterPath pp; pp.moveTo(2, 10); pp.cubicTo(5, 4, 8, 12, 14, 5);
		p.drawPath(pp);
		break;
	}
	case IC_Axes: {                                            // a small 3-axis corner gizmo (X red, Y green, Z blue)
		const QPointF O(4, 12);
		p.setPen(QPen(QColor(210, 70, 60), 1.6)); p.drawLine(O, QPointF(14, 12));   // X -> right
		p.setPen(QPen(QColor(70, 170, 80), 1.6)); p.drawLine(O, QPointF(4, 2));     // Z -> up
		p.setPen(QPen(QColor(70, 110, 200), 1.6)); p.drawLine(O, QPointF(11, 6));   // Y -> back/oblique
		p.setPen(Qt::NoPen); p.setBrush(QColor(50, 50, 50)); p.drawEllipse(O, 1.4, 1.4);
		break;
	}
	}
	p.end();
	return pm;
}

// ---- dropped-image placement & draping ------------------------------------
// An image has no elevation, so a dropped image must NOT sit at z=0 where it would slice through
// the relief. It rides on a horizontal plane at ex.zpos (TRUE z, defaulting to ON TOP of the
// surface); it can be raised/lowered (stack) or DRAPED onto the grid when the footprints overlap.
// imageRebuildActor rebuilds ex.actor for the current mode; the texture (ex.tex) is reused either way.

// Index of the extra owning this actor (re-find each call; the vector may have changed). -1 if gone.
static int extraIndexOfActor(Scene *s, vtkProp3D *a) {
	for (size_t i = 0; i < s->extras.size(); ++i)
		if (s->extras[i].actor.Get() == a || (s->extras[i].polarActor && s->extras[i].polarActor.Get() == a)) return (int)i;
	return -1;
}

// True if the image footprint overlaps the host grid footprint (a drape needs a grid underneath).
static bool imageOverlapsGrid(Scene *s, const ExtraObj &ex) {
	if (s->gridZ.empty() || s->gnx < 2 || s->gny < 2) return false;
	if (s->gx1 <= s->gx0 || s->gy1 <= s->gy0) return false;   // degenerate header -> no node lattice
	                                                           // to build the drape on (imageRebuildActor)
	return ex.bx0 < s->gx1 && ex.bx1 > s->gx0 && ex.by0 < s->gy1 && ex.by1 > s->gy0;
}

// The TRUE-z range of what is actually STANDING in this window. `s->zmin/zmax` is the BASE LAYER's
// own data range, which is not the same thing: on an Aquamoto window it is the WATER STAGE (±0.03 m
// on a real tsunami file) while the land that stage is composited on rises tens to hundreds of
// metres. An image placed from `s->zmax` alone then sits BURIED INSIDE the terrain — which is why a
// checked beach mask, a footprint that lives exactly on that land, drew nothing at all.
//
// The surface actor's bounds are the DRAWN geometry (scaled by sceneZScale = zfac*ve), so they come
// back to true z by dividing by that same factor. An ordinary single-grid window gets its own
// zmin/zmax back unchanged — the actor IS that grid. The globe is excluded: there the actor's bounds
// are a sphere in world XYZ, a quantity that is not a z at all (surfGetBounds says the same).
static void sceneTrueZRange(Scene *s, double &lo, double &hi) {
	lo = s->zmin;  hi = s->zmax;
	if (!s || s->globe) return;
	vtkProp3D *p = surfProp(s);
	if (!p) return;
	double b[6];
	p->GetBounds(b);
	const double k = sceneZScale(s);
	if (!(k > 0) || !std::isfinite(b[4]) || !std::isfinite(b[5]) || b[5] < b[4]) return;
	const double tlo = b[4] / k, thi = b[5] / k;
	if (tlo < lo) lo = tlo;
	if (thi > hi) hi = thi;
}

// Vertical step for "stack up/down" + the default on-top gap: 2% of the relief range — the range of
// what is on screen (above), never the base layer's data range alone.
static double imageStackStep(Scene *s) {
	double lo, hi;
	sceneTrueZRange(s, lo, hi);
	const double r = hi - lo;
	if (r > 0) return 0.02 * r;
	// A FLAT window has no vertical range to take a percentage of: an Aquamoto composite, a cube layer
	// shown as a baked image, a bare image canvas — everything stands at z = 0. A fixed 1.0 here parked
	// the plane a whole unit above a scene that is one pixel thick, i.e. outside what the flat-2-D
	// camera shows, and the image (a mask, above all) simply never appeared. The separation has to be
	// small ON THE SCALE OF THE PICTURE, so it comes from the horizontal extent, which always exists.
	double b[6] = {0,0,0,0,0,0};
	if (vtkProp3D *p = surfProp(s)) p->GetBounds(b);
	const double span = std::max(b[1] - b[0], b[3] - b[2]);
	return (span > 0) ? 1e-3 * span : 1e-3;
}

// Where a NEW image goes by default: clear of everything standing in the window. ONE answer, so the
// add path and the stacking menu cannot disagree about what "on top" means.
static double imageTopZ(Scene *s) {
	double lo, hi;
	sceneTrueZRange(s, lo, hi);
	return hi + imageStackStep(s);
}

// THE drape mesh — the ONE place an image's draped geometry is built (SACRED_LAW.md: same operation,
// same function). Built on the host grid's OWN NODES over the image∩grid footprint, so it is
// vertex-for-vertex the relief. Two callers: the first build/flip (imageRebuildActor) and the
// re-drape that follows a change of the relief's heights (sceneRedrapeImages). Neither owns a copy
// of this maths.
//
// This used to resample the heightfield onto a capped 256x256 lattice. That lattice is a COARSE
// APPROXIMATION of the surface: between its samples it cuts straight through the real relief, so
// every ridge finer than a lattice cell poked out THROUGH the picture and painted the grid's own
// CPT colours over it (the user's repro: yellowish grid relief piercing a draped I.tiff). No
// depth bias can fix that — the error is geometric, tens of metres, not z-buffer noise. Sampling
// on the nodes themselves makes the drape vertex-for-vertex identical to the surface, so there
// is nothing left to pierce.
static vtkSmartPointer<vtkPolyData> imageDrapePD(Scene *s, ExtraObj &ex) {
	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	const double dx = (s->gnx > 1) ? (s->gx1 - s->gx0) / (s->gnx - 1) : 0.0;
	const double dy = (s->gny > 1) ? (s->gy1 - s->gy0) / (s->gny - 1) : 0.0;
	if (dx <= 0.0 || dy <= 0.0 || (int)s->gridZ.size() < s->gnx * s->gny) return pd;
	const double cx0 = std::max(ex.bx0, s->gx0), cx1 = std::min(ex.bx1, s->gx1);
	const double cy0 = std::max(ex.by0, s->gy0), cy1 = std::min(ex.by1, s->gy1);
	// Node index window covering the intersection (inclusive), clamped to the grid.
	const int i0 = std::max(0, (int)std::floor((cx0 - s->gx0) / dx));
	const int i1 = std::min(s->gnx - 1, (int)std::ceil((cx1 - s->gx0) / dx));
	const int j0 = std::max(0, (int)std::floor((cy0 - s->gy0) / dy));
	const int j1 = std::min(s->gny - 1, (int)std::ceil((cy1 - s->gy0) / dy));
	const int nx = i1 - i0 + 1, ny = j1 - j0 + 1;
	if (nx < 2 || ny < 2) return pd;
	vtkNew<vtkPoints> pts; pts->SetDataTypeToFloat(); pts->Allocate(nx * ny);
	vtkNew<vtkFloatArray> tc; tc->SetNumberOfComponents(2); tc->SetName("tc"); tc->Allocate(2 * nx * ny);
	std::vector<char> ok((size_t)nx * ny, 0);          // node carries real elevation (not NaN)
	for (int j = 0; j < ny; ++j) {
		const double y = s->gy0 + (j0 + j) * dy;
		for (int i = 0; i < nx; ++i) {
			const double x = s->gx0 + (i0 + i) * dx;
			// Straight NODE read (not an interpolation): the surface's own vertex value, so the two
			// meshes share their vertices exactly, read where it lies (GridZ::at).
			const float zf = s->gridZ.at(i0 + i, j0 + j);
			const bool good = !std::isnan(zf);
			ok[(size_t)j * nx + i] = good ? 1 : 0;
			pts->InsertNextPoint(x, y, good ? (double)zf : 0.0);
			tc->InsertNextTuple2((x - ex.bx0) / (ex.bx1 - ex.bx0), (y - ex.by0) / (ex.by1 - ex.by0));
		}
	}
	vtkNew<vtkCellArray> cells;
	for (int j = 0; j < ny - 1; ++j)
		for (int i = 0; i < nx - 1; ++i) {
			// Skip any cell touching a NaN node: the surface has no facet there either, and a
			// NaN-as-zero corner would spike the drape down to z=0 through the relief.
			if (!ok[(size_t)j*nx+i] || !ok[(size_t)j*nx+i+1] ||
			    !ok[(size_t)(j+1)*nx+i+1] || !ok[(size_t)(j+1)*nx+i]) continue;
			vtkIdType q[4] = { (vtkIdType)(j*nx+i), (vtkIdType)(j*nx+i+1),
			                   (vtkIdType)((j+1)*nx+i+1), (vtkIdType)((j+1)*nx+i) };
			cells->InsertNextCell(4, q);
		}
	pd->SetPoints(pts); pd->SetPolys(cells); pd->GetPointData()->SetTCoords(tc);
	return pd;
}

// (Re)build the image actor for its current flat/draped state and (re)register it in the renderer.
static void imageRebuildActor(Scene *s, ExtraObj &ex) {
	if (ex.actor) s->ren->RemoveActor(ex.actor);
	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	const bool drape = ex.draped && imageOverlapsGrid(s, ex);
	ex.draped = drape;
	// DRAPED = the image is painted ONTO the host grid, so the two are ONE thing on screen, standing
	// inside ONE frame -- the GRID'S. Exactly one set of axes survives a drape, and it is the grid's:
	//
	//   * the HOST GRID keeps EVERYTHING -- visible, checked, AXES ON. Its frame is the frame the
	//     draped picture is being shown in. Draping never switches any of it off. If the grid was
	//     hidden when the image landed (dropping it ran gmtvtk_show_new_element_h, which hides every
	//     other layer -- derived-variable display law), draping brings it BACK: you cannot drape a
	//     picture onto a surface that is switched off, and its Scene Objects row must say so.
	//   * the IMAGE's own axes go OFF, and only they. Draped, it has no footprint of its own on
	//     screen, it is wearing the grid's -- a second box over the same relief is the thing being
	//     removed here.
	//
	// The image's axes do not come back on their own -- ONLY a manual tick of its Axes row. Latched on
	// `drapeApplied` so the every-rebuild calls (stacking, VE) cannot keep clearing a box the user has
	// since ticked back on by hand.
	if (drape) {
		if (!ex.drapeApplied) {
			surfSetVisibility(s, 1);                    // the host grid: never left unchecked by a drape
			ex.ax.shown = false; axesHideAll(ex.ax);    // the IMAGE's own axes -- the only ones touched
			ex.drapeApplied = true;
		}
	}
	else ex.drapeApplied = false;             // a later re-drape is a new episode and fires again
	if (drape) pd = imageDrapePD(s, ex);      // THE drape mesh (one builder, shared with sceneRedrapeImages)
	else {
		// Flat horizontal plane at ex.zpos spanning the image bbox (single quad, full-texture tcoords).
		vtkNew<vtkPoints> pts; pts->SetDataTypeToFloat();
		pts->InsertNextPoint(ex.bx0, ex.by0, ex.zpos); pts->InsertNextPoint(ex.bx1, ex.by0, ex.zpos);
		pts->InsertNextPoint(ex.bx1, ex.by1, ex.zpos); pts->InsertNextPoint(ex.bx0, ex.by1, ex.zpos);
		vtkNew<vtkFloatArray> tc; tc->SetNumberOfComponents(2); tc->SetName("tc");
		tc->InsertNextTuple2(0, 0); tc->InsertNextTuple2(1, 0); tc->InsertNextTuple2(1, 1); tc->InsertNextTuple2(0, 1);
		vtkNew<vtkCellArray> cells; vtkIdType q[4] = { 0, 1, 2, 3 }; cells->InsertNextCell(4, q);
		pd->SetPoints(pts); pd->SetPolys(cells); pd->GetPointData()->SetTCoords(tc);
	}
	vtkNew<vtkPolyDataMapper> map; map->SetInputData(pd); map->ScalarVisibilityOff();
	if (drape) {                              // pull the drape toward the camera so it wins z-fighting on the relief
		vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();
		map->SetRelativeCoincidentTopologyPolygonOffsetParameters(-1.0, -1.0);
	}
	vtkSmartPointer<vtkActor> a = vtkSmartPointer<vtkActor>::New();
	a->SetMapper(map); a->SetTexture(ex.tex);
	a->GetProperty()->LightingOff();          // a finished picture: full albedo, no shading
	// A flat plane rides THIS extra's own VE; a drape is the base relief's own nodes, so it is welded to
	// the base's scale (same rule as applyVE).
	a->SetScale(s->xfac, 1.0, drape ? sceneZScale(s) : s->zfac * ex.ve);
	ex.actor = a;
	ex.zposGeom = ex.zpos;                    // the height these points were built at (see zposGeom)
	s->ren->AddActor(a);
}

// Re-float every AUTO-placed image plane on the window's CURRENT bounds. Declared in 10_geometry.cpp
// and called from applyVE — the one path every bounds change already goes through.
//
// An image is added before the window necessarily HAS content: an Aquamoto companion mask is added
// while the composite surface has not been built yet, so the height it could be given at that moment
// came from an empty scene (zero z range). The surface standing up afterwards then towered over it —
// measured on tsu_time.nc: mask quad at drawn z 1.5e-7, composite up to 0.0333 — so the mask was
// CHECKED in Scene Objects and invisible on screen. Placement is not a one-shot property of the add;
// it is a property of what is standing in the window, and it is re-answered here.
//
// An image the user has stacked BY HAND (Stack order) carries zposAuto = false and never moves.
//
// THE PLANE IS MOVED, NEVER REBUILT. Scene Objects rows, the draw-order pile and the picking hooks
// all hold this actor's RAW pointer (captured when the row was built), so replacing the actor under
// them is a use-after-free — doing that from here crashed the window outright. The quad's points stay
// where they were built (`zposGeom`) and the actor carries the difference as a POSITION, applied in
// drawn units because a position is not multiplied by the actor's own scale.
static void sceneRefloatAutoImages(Scene *s) {
	if (!s || s->globe) return;                   // on the sphere an image is positioned by the globe map
	const double want = imageTopZ(s);
	if (!std::isfinite(want)) return;
	for (auto &ex : s->extras) {
		if (!ex.isImage || !ex.zposAuto || ex.draped || !ex.actor) continue;
		ex.zpos = want;
		const double k = s->zfac * ex.ve;         // the scale its geometry is drawn at (see applyVE)
		ex.actor->SetPosition(0.0, 0.0, (want - ex.zposGeom) * k);
	}
}

// RE-DRAPE every draped image onto the relief's CURRENT heights. Declared in 10_geometry.cpp and
// called from the three (and only three) places the window's base height field is (re)installed:
// the in-place z update of an animating layer (sceneUpdateBaseGridZ), the full base rebuild
// (gmtvtk_replace_base_grid_h) and the flat-image fast repaint (showLayerImageTail).
//
// A drape is BUILT ON THE SURFACE'S OWN NODES, so it is only the relief while the relief still has
// those heights. An Aquamoto rendered image draped on z and then left alone through slice after
// slice kept the z of the slice it was draped at: the wave moved under a picture that did not, so
// the relief came up THROUGH it in more and more places (the user's "bits of z trespass the
// surface", cured by undrape + drape again). That manual undrape/drape IS this function — a drape
// is not a one-shot property of the add, it is a property of the heights standing in the window,
// and it is re-answered here.
//
// THE ACTOR IS KEPT, ONLY ITS GEOMETRY IS REPLACED. Scene Objects rows, the draw-order pile and the
// picking hooks all hold this actor's RAW pointer, so swapping the actor from here is a
// use-after-free (the same reason sceneRefloatAutoImages moves its planes instead of rebuilding
// them). The mapper takes the new polydata; nothing above the mapper changes.
static void sceneRedrapeImages(Scene *s) {
	if (!s || s->globe) return;                   // on the sphere geometry comes from the globe map
	for (auto &ex : s->extras) {
		if (!ex.isImage || !ex.draped || !ex.actor) continue;
		vtkPolyDataMapper *map = vtkPolyDataMapper::SafeDownCast(ex.actor->GetMapper());
		if (!map) continue;
		vtkSmartPointer<vtkPolyData> pd = imageDrapePD(s, ex);
		if (pd->GetNumberOfPoints() < 4) continue;   // no overlap left -> keep what is showing
		map->SetInputData(pd);
		map->Modified();
	}
}

// Properties menu for a dropped image (left-click its Scene Objects row): order it relative to the
// surface (top/bottom/stack), drape it on the grid (if footprints overlap), or delete it.
// Remove extras[idx] (a dropped/derived grid or image) from the scene. THE removal — the image row's
// Remove, the grid row's Remove/Move and both C exports all come here, so a deletion can never behave
// differently depending on which row it was triggered from (SACRED_LAW.md). `sceneAfterObjectRemoved`
// carries the "re-show what it hid + release the frame it pinned" half.
static void sceneRemoveExtraAt(Scene *s, size_t idx) {
	if (!s || idx >= s->extras.size()) return;
	ExtraObj &ex = s->extras[idx];
	if (s->ren && ex.actor) s->ren->RemoveActor(ex.actor);
	if (s->ren && ex.drape) s->ren->RemoveActor(ex.drape);
	if (s->ren && ex.nanPlane) s->ren->RemoveActor(ex.nanPlane);   // its NaN backdrop goes with it
	extraLodFree(ex);                                              // …and its zoom pyramid
	axesDestroy(s, ex.ax);         // its OWN axes die with it — box, ticks, numbers, titles. Nothing
	                                 // of a deleted raster may outlive its handle (SACRED_LAW.md
	                                 // "removal undoes what add did"): the old window-level cube left
	                                 // a stale box behind that no row could ever clear again.
	const bool wasGrid = !ex.isImage;
	// THE HEIGHT FIELD THIS GRID LENT THE WINDOW goes back too ("removal undoes what add did"). On an
	// image window the first grid added is ADOPTED as the window's own readout height field
	// (gmtvtk_add_surface_h: sceneSetGridLayer + gridAdopted, and the image canvas hidden). Removing the
	// grid used to leave all of that standing: the window kept the deleted grid's full z (measured
	// 2026-11-13: a 242 MB Landsat temperature stayed pinned after its row was removed) and the canvas
	// hidden. The role passes to the next grid layer still there, or the window gets its own flat image
	// footprint back (the 2x2 placeholder an image window is opened with) and its canvas.
	if (wasGrid && s->gridAdopted && !ex.gridZ.empty() && s->gridZ.data() == ex.gridZ.data()) {
		ExtraObj *next = nullptr;
		for (auto &o : s->extras)
			if (&o != &ex && !o.isImage && !o.isMesh && !o.gridZ.empty()) { next = &o; break; }
		if (next)
			sceneSetGridLayer(s, next->gridZ.data(), next->gnx, next->gny, next->gx0, next->gx1, next->gy0, next->gy1,
			                  0.0, 0.0, next->gridZ.layout());
		else {
			const float flat[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			sceneSetGridLayer(s, flat, 2, 2, s->x0, s->x1, s->y0, s->y1, 0.0, 0.0, 0, /*placeholder=*/true);
			s->gridAdopted = false;
			// The canvas itself comes back through sceneAfterObjectRemoved (below) -- the ONE restore,
			// which brings the whole base layer back, axes included. Showing just its actor here made
			// that restore think something was already visible and skip the axes.
		}
	}
	// Julia keeps the LIVE GMTgrid/GMTimage behind this row in its own registry (_SCENE_OBJS,
	// savefile.jl). Deleting the actor here without saying so left that object alive and still
	// resolvable: a tool that looks an object up by kind (Binarize, Adjust Contrast, Save…) would
	// then hand back an image the user had already deleted. The row and the data die together.
	if (g_juliaForget)
		g_juliaForget(s, ex.isImage ? "image" : (ex.isMesh ? "mesh" : "grid"), ex.name.c_str());
	s->extras.erase(s->extras.begin() + idx);
	sceneAfterObjectRemoved(s);
	if (wasGrid) applyGridStacking(s);      // renormalize ranks
	// …and retarget the bar for EITHER kind. An image's palette legend is that image's bar, so deleting
	// the image must take it with it ("removal undoes what add did"): with this gated on wasGrid, the
	// legend of a removed indexed image (an Ocean Color browse picture) stayed painted on an empty
	// window with no row left that could ever clear it.
	refreshGridColorbar(s);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// "Copy to Clipboard", the image handle's own entry beside "Save image…": Save writes the DATA
// (georeferenced, full precision), this puts the PICTURE — the view exactly as displayed, wrapped on
// the globe or tilted in 3-D, background transparent — on the system clipboard. Both image-handle
// menus (an extra image and the window's own) call THIS, so there is one behaviour and one message.
static bool sceneCopyViewToClipboard(Scene *s, std::string &err);   // 87_vtkio.cpp
static void copyViewToClipboardUI(Scene *s) {
	std::string err;
	if (sceneCopyViewToClipboard(s, err)) {
		if (s && s->win) s->win->statusBar()->showMessage("View copied to clipboard", 4000);
	}
	else if (s && s->win) {
		QMessageBox::warning(s->win, "Copy to Clipboard",
		                     "Could not copy the view.\n\n" + QString::fromStdString(err));
	}
}

// "Digitize whites" — trace the boundary of a MASK's white (1) region and draw it as a red line
// overlay. The tracing is GDAL's (GDALPolygonize), host-side, on the handle's own raster: the viewer
// holds a texture / a height field, not the mask's values. ONE entry point for every kind of mask
// handle (an image row, a grid row, the window's own primary raster) — the host resolves the name.
static void digitizeWhitesUI(Scene *s, const std::string &name) {
	if (!s || !g_juliaEval) return;
	std::string esc;                                   // a Scene Objects name is free text: quote it safely
	for (char ch : name) {
		if (ch == '\\' || ch == '"') esc.push_back('\\');
		esc.push_back(ch);
	}
	const std::string cmd = "InteractiveGMT._digitize_whites(Ptr{Cvoid}(UInt(" +
	                        std::to_string((unsigned long long)reinterpret_cast<uintptr_t>(s)) +
	                        ")), \"" + esc + "\")";
	std::vector<char> buf(1 << 12);
	// Polygonizing a big mask is seconds of host work: the busy notice goes around the blocking call
	// (no-dead-time law), never a frozen window with nothing on it.
	showBusyDialog("Digitizing mask boundary...");
	int n = g_juliaEval(s, cmd.c_str(), buf.data(), (int)buf.size());
	closeBusyDialog();
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
}

// The PhotoCraft round trip on a raster's Scene Objects menu (src/craftapps.jl: _pc_send / _pc_back):
// "Edit in PhotoCraft" sends the picture, "Get back from PhotoCraft" puts the edited one in place of
// the original. ONE pair of entries for every raster menu that offers it -- an image extra, the
// window's own image, the base grid -- added by photoCraftItems and answered by photoCraftChosen, so
// the three menus cannot drift apart. The menus compare exec()'s action against their own, so the
// two actions are handed back and checked first (a `triggered` slot would leave exec() returning an
// action the menu's own dispatch does not know).
struct PhotoCraftActs { QAction *send = nullptr, *back = nullptr; };

static PhotoCraftActs photoCraftItems(QMenu &m) {
	PhotoCraftActs a;
	if (g_craftState[GMTVTK_CRAFT_PHOTOCRAFT] == 3) return a;   // no PhotoCraft for this system
	a.send = m.addAction("Edit in PhotoCraft");
	a.back = m.addAction("Get back from PhotoCraft");
	a.send->setToolTip("Open this picture in PhotoCraft to edit it");
	a.back->setToolTip("Bring the picture edited in PhotoCraft back, in place of this one");
	m.addSeparator();
	return a;
}

// `kind` "image" | "grid"; `name` the element's name ("" = the window's own image). Returns true when
// `c` was one of the two entries (then it has been run).
static bool photoCraftChosen(QAction *c, const PhotoCraftActs &a, Scene *s, const char *kind, const QString &name) {
	if (!c || (c != a.send && c != a.back)) return false;
	if (!g_juliaEval || !sceneAlive(s)) return true;
	const bool back = (c == a.back);
	QString nm = name;
	nm.replace("\"", "\\\"");
	const QString cmd = QString("InteractiveGMT.%1(Ptr{Nothing}(UInt(%2)), \"%3\", raw\"%4\")")
	                    .arg(back ? "_pc_back" : "_pc_send").arg((qulonglong)(quintptr)s).arg(kind).arg(nm);
	std::vector<char> buf(1 << 14);
	// No dead time: up from the click; the host's own notices ("Starting PhotoCraft...") take over.
	showBusyDialog(back ? "Getting the picture back from PhotoCraft..." : "Sending the picture to PhotoCraft...");
	const int r = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	closeBusyDialog();
	const QString txt = QString::fromUtf8(buf.data(), r < 0 ? -r : r).trimmed();
	if (r < 0) {
		sceneLogError(s, txt);
		QMessageBox::warning(s->win, "PhotoCraft", txt);
	}
	else if (s->win) s->win->statusBar()->showMessage(txt, 6000);
	return true;
}

// THE properties menu of an image handle — every image, the window's own (base) one included, so
// five bands loaded the same way show the same entries (SACRED_LAW: one element type, one menu).
// `idx` = the image's index in s->extras, or -1 for the window's base image. The base image is the
// window's own raster: it is not in the image pile, so Stack order and Drape are shown but greyed.
static void sceneRemoveSurface(Scene *s);   // below: the base image's Remove / Move
static void applyStacking(Scene *s);                          // the one raster/vector pile (below)
static void restackStack(Scene *s, int *stackPtr, int op);
// "Make movie…" on a layered element's handle (a cube, an image series): the window's own Tools >
// Make movie, triggered — the SAME dialog (unparked with its settings when it exists), set on its
// layer source, which steps the very slider this element is on. Never a second movie door.
static void openMakeMovie(Scene *s);   // 70_window.cpp, after MovieDialog
static void cubeSliderFollow(Scene *s);   // 70_window.cpp, beside the slider it retargets
static void volumeSlicesFollow(Scene *s, int wantTag = -1);   // 88_volume.cpp: the one slices dialog follows the active volume
static bool streamHasDates(Scene *s);   // 89_tilestream.cpp: the window streams DATED imagery (Google, Esri)

static void imageHandleMenu(Scene *s, int idx, const QPoint &g) {
	const bool base = idx < 0;
	if (!base && idx >= (int)s->extras.size()) return;
	// The names the base image answers to: "" to most host calls, its own name once a dropped file was
	// promoted to it (a flag set before the promotion only knows that one) — see imageFlagSet.
	const std::string key = base ? s->surfName : s->extras[idx].name;
	auto flagged = [s, base, &key](const std::set<std::string> &f) {
		return f.count(key) != 0 || (base && f.count(std::string()) != 0);
	};
	const std::string cname = base ? std::string() : key;           // what the host calls take
	const QString qname = base ? (s->surfName.empty() ? QString("Image") : QString::fromStdString(s->surfName))
	                           : QString::fromStdString(key);
	const bool draped = !base && s->extras[idx].draped;
	// Stacking orders the image against the RELIEF SURFACE, and drape lays it on the grid — both are
	// meaningless without a real grid. An image-only window (iview_image_obj) carries only a hidden
	// blank scaffold plane, which is NOT a grid: sceneHasGrid excludes it (gates on !imageOnly), so
	// the stack + drape entries grey out when the window holds just image(s).
	const bool hasGrid = !base && sceneHasGrid(s);
	const bool canDrape = !draped && hasGrid && imageOverlapsGrid(s, s->extras[idx]);
	QMenu m(s->widget);
	QMenu *stackMenu = m.addMenu("Stack order");
	QAction *aTop = stackMenu->addAction("Place on top");
	QAction *aBot = stackMenu->addAction("Place at bottom");
	QAction *aUp  = stackMenu->addAction("Bring forward");
	QAction *aDn  = stackMenu->addAction("Send backward");
	stackMenu->setEnabled(!draped && hasGrid);                                       // need a relief to stack against
	for (QAction *a : { aTop, aBot, aUp, aDn }) a->setEnabled(!draped && hasGrid);
	m.addSeparator();
	QAction *aDrape = m.addAction(draped ? "Undrape (flat)" : "Drape on grid");
	aDrape->setEnabled(draped || canDrape);
	m.addSeparator();
	// Percentile histogram stretch of this image, IN PLACE. It re-derives from the FULL-PRECISION
	// (UInt16) source the host stashed when the image was loaded, so it is offered ONLY for an image
	// that has one (s->imgHasOrig, set from Julia). On a plain 8-bit image there is nothing wider to
	// stretch from and the entry would have nothing to do.
	QAction *aStretch = flagged(s->imgHasOrig) ? m.addAction("Auto histogram stretch") : nullptr;
	// The same wide (UInt16) images are the satellite bands: Landsat calibration (radiance / reflectance
	// TOA, surface reflectance, brightness temperature) opened on THIS image's file.
	QAction *aCalib = (g_rsCalibrateImage && flagged(s->imgHasOrig))
	                  ? m.addAction("Landsat calibration (radiance / reflectance TOA)…") : nullptr;
	// A cube of Landsat or Sentinel-2 bands: the Spectral indices tool opened on THIS cube's file.
	QAction *aIndices = (g_rsIndicesImage && flagged(s->specCubeNames)) ? m.addAction("Spectral indices…") : nullptr;
	// Binarize, Shape detector and K-means classification are NOT here: they live in the Image menu,
	// which opens them — or brings back a parked/hidden one — for the displayed image.
	// Same "Image > Show Histogram" the menu bar opens, on THIS handle's image (the menu-bar entry
	// has to guess which image is displayed; here the handle already says which one).
	const bool se = flagged(s->streamBaseNames);    // a Streaming Earth's scaffold: no image tools
	QAction *aHisto = (g_showImageHisto && !se) ? m.addAction("Show Histogram") : nullptr;
	// Same "Image > Image Enhance > 1 - Indexed and RGB" dialog, on THIS handle's image.
	QAction *aEnhance = (g_enhanceReopen && !se) ? m.addAction("Image Enhance") : nullptr;
	QAction *aResize = (g_showImageResize && !se) ? m.addAction("Image resize…") : nullptr;
	// A MASK (two states, 0/1 — a tsunami file's inundation footprint, a beach) can be DIGITIZED: the
	// outline of its whites, as vector geometry. Offered only for a handle Julia flagged as a mask.
	QAction *aDigit = flagged(s->maskNames) ? m.addAction("Digitize whites") : nullptr;
	// A SERIES OF IMAGES held as one element (an HLS true-colour time series): the SAME "Cube layers…" a
	// grid cube offers, through the same callback -- one layer slider, one movie source, for both kinds.
	const int imgLayers = base ? s->cubeNLayers : s->extras[idx].cubeLayers;
	QAction *aCube = (imgLayers > 1 && g_juliaCubeSlider) ? m.addAction("Cube layers…") : nullptr;
	QAction *aMovie = imgLayers > 1 ? m.addAction("Make movie…") : nullptr;
	m.addSeparator();
	const PhotoCraftActs pc = photoCraftItems(m);
	QAction *aSave = m.addAction("Save image…");
	QAction *aClip = m.addAction("Copy to Clipboard");
	// Same move a grid row offers (gridObjectMenu): re-open this image in a fresh iGMT window, then
	// drop it from here. ONE function does the move for both kinds — moveObjectToNewWindow.
	QAction *aMove = m.addAction("Move to new window");
	QAction *aDel = m.addAction("Remove");
	QAction *c = m.exec(g);
	if (!c) return;
	if (photoCraftChosen(c, pc, s, "image", QString::fromStdString(cname))) return;
	if (aDigit && c == aDigit) { digitizeWhitesUI(s, cname); return; }
	if (aCube && c == aCube) { g_juliaCubeSlider(s, key.c_str()); return; }
	if (aMovie && c == aMovie) { openMakeMovie(s); return; }
	if (aHisto && c == aHisto) { g_showImageHisto(s, cname.c_str()); return; }
	if (aEnhance && c == aEnhance) { g_enhanceReopen(s, cname.c_str()); return; }
	if (aCalib && c == aCalib) { g_rsCalibrateImage(s, cname.c_str()); return; }
	if (aIndices && c == aIndices) { g_rsIndicesImage(s, cname.c_str()); return; }
	if (aResize && c == aResize) { g_showImageResize(s, cname.c_str()); return; }
	if (c == aMove) {
		if (!moveObjectToNewWindow(s, "image", QString::fromStdString(cname))) return;   // a failed move leaves the image put
		if (base) sceneRemoveSurface(s);
		else sceneRemoveExtraAt(s, (size_t)idx);
		return;
	}
	if (c == aSave) { saveObjectDialog(s, "image", qname); return; }
	if (c == aClip) { copyViewToClipboardUI(s); return; }
	if (aStretch && c == aStretch) { stretchImageObject(s, QString::fromStdString(key)); return; }
	if (c == aDel) {
		if (base) sceneRemoveSurface(s);          // removes image + axes; window stays open
		else sceneRemoveExtraAt(s, (size_t)idx);
		return;
	}
	if (base) return;                             // Stack order / Drape: greyed for the base image
	ExtraObj &ex = s->extras[idx];            // vector unchanged during exec -> index still valid
	const double step = imageStackStep(s);
	if (c == aDrape) {
		ex.draped = !ex.draped;
		imageRebuildActor(s, ex);
		applyStacking(s);                         // the rebuilt plane joins (or leaves) the raster pile
	}
	else {
		// Stacking = the VERTICAL ORDER of the whole pile, in which the RELIEF SURFACE is itself a
		// member. So with one grid + one image, "Stack down" pushes the image below the surface — the
		// same as "Place at bottom" (there is nothing else to pass). Build the ordered pile bottom->top
		// (images sorted by zpos, the surface slotted at its mid-z), move THIS image one slot (or to an
		// end), then re-derive every image's zpos from its side of the surface.
		const bool hasSurf = (surfProp(s) != nullptr);
		const double smid = 0.5 * (s->zmin + s->zmax);
		struct Slot { bool surf; int idx; double key; };
		std::vector<Slot> pile;
		for (size_t i = 0; i < s->extras.size(); ++i)
			if (s->extras[i].isImage) pile.push_back({ false, (int)i, s->extras[i].zpos });
		if (hasSurf) pile.push_back({ true, -1, smid });
		std::sort(pile.begin(), pile.end(), [](const Slot &a, const Slot &b) { return a.key < b.key; });
		int pos = 0; for (size_t k = 0; k < pile.size(); ++k) if (!pile[k].surf && pile[k].idx == idx) { pos = (int)k; break; }
		Slot tgt = pile[pos]; pile.erase(pile.begin() + pos);    // pull the image out, then reinsert one slot over
		int dest = pos;
		if      (c == aTop) dest = (int)pile.size();             // top of the pile
		else if (c == aBot) dest = 0;                            // bottom of the pile
		else if (c == aUp)  dest = std::min(pos + 1, (int)pile.size());   // climb one slot (may cross the surface)
		else if (c == aDn)  dest = std::max(pos - 1, 0);                  // sink one slot
		pile.insert(pile.begin() + dest, tgt);
		// Re-derive z: images below the surface go under the pile's FLOOR, images above over its TOP
		// (step apart). Floor and top are what is STANDING in the window (sceneTrueZRange) — the same
		// answer a fresh add uses, so "Place on top" and the default placement cannot disagree.
		double zlo, zhi;
		sceneTrueZRange(s, zlo, zhi);
		int si = -1; for (size_t k = 0; k < pile.size(); ++k) if (pile[k].surf) { si = (int)k; break; }
		for (int k = 0; k < (int)pile.size(); ++k) {
			if (pile[k].surf) continue;
			ExtraObj &e = s->extras[pile[k].idx];
			e.zposAuto = false;                   // placed BY HAND now: the window stops re-floating it
			e.zpos = (si < 0)      ? zhi + (k + 1) * step               // no surface: stack all above the top
			       : (k < si)      ? zlo - (si - k) * step              // below the relief
			                       : zhi + (k - si) * step;             // above the relief
		}
		for (auto &e : s->extras) if (e.isImage) imageRebuildActor(s, e);
		// ...and THE pile, the one every raster is seen by: same op a grid's Stack order runs.
		const int op = (c == aTop) ? 0 : (c == aBot) ? 1 : (c == aUp) ? 2 : 3;
		restackStack(s, &s->extras[idx].gstack, op);
		applyStacking(s);                         // rebuilt planes carry fresh mappers: re-apply offsets
	}
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// An image EXTRA's handle (by its actor): the one image menu above.
static void imageObjectMenu(Scene *s, vtkProp3D *actor, const QPoint &g) {
	const int idx = extraIndexOfActor(s, actor);
	if (idx >= 0) imageHandleMenu(s, idx, g);
}

// ---- UNIFIED draw-order pile (base relief + GRIDS + VECTORS) --------------------------------
// ONE pile so any element — a grid, the base relief, an overlay, a symbol layer, or a polygon /
// fault trace — can be ordered ABOVE or BELOW any other element it overlaps. Previously grids and
// vectors lived in two separate piles (vectors hard-wired above all grids), so "Place on top /
// at bottom" on a fault drawn over a grid had nothing in its own pile to move past and did
// nothing. Now everything shares one polygon-offset ramp: rank 0 = bottom, higher = drawn on top.
// Images are excluded (they carry their own zpos stacking).
//
// `vec` marks line/point geometry: it gets an extra half-step lift on its LINE/POINT offsets so a
// vector sitting at the same rank as the surface beneath it stays visible (resolves the z-fight
// with that surface) without overtaking the next element a full rank up.
// `realZ`: this vector's vertices carry a real elevation (a line CLAMPED to the surface), so terrain
// in front of it must hide it — the same treatment solid3D gets, for the same reason.
struct StackItem { std::vector<vtkActor*> actors; int *stack; bool vec; bool solid3D = false;
                   bool realZ = false; bool filled = false; };   // filled: its triangles take the rank too

static std::vector<StackItem> gatherStackItems(Scene *s) {
	std::vector<StackItem> v;
	std::vector<vtkActor*> base = surfActors(s);
	if (!base.empty()) v.push_back({ base, &s->surfStack, false });   // base relief
	// Dropped grids AND image planes: ONE raster pile, so the stack order decides which raster is seen,
	// whatever its kind. Images used to be left out and ordered only by their plane height, and every
	// auto-placed image sits at the SAME height: two overlapping images had no order at all, and a grid
	// below them in the stack (its offset from this pile) was drawn over them. A DRAPED image lies on
	// the relief's own nodes with its own fixed bias, so it stays out.
	for (auto &ex : s->extras) {
		if (!ex.actor || (ex.isImage && ex.draped)) continue;
		std::vector<vtkActor*> a = { ex.actor.Get() };
		if (ex.drape) a.push_back(ex.drape.Get());
		// On the base's own vertical scale (ExtraObj::zShareBase) it is REAL geometry beside the base
		// relief (a basement kilometres under its topography): no rank bias — the depth test decides,
		// or the pile's offset would print the deeper surface over the one above it.
		// A VOLUME (88_volume.cpp) is the same: its slice planes cross each other in real depth, and the
		// rank bias a second model got (20000 per rank) saturated the depth buffer, so its depth slice was
		// drawn over the vertical slices it lies behind.
		v.push_back({ a, &ex.gstack, false, ex.zShareBase || (bool)ex.vol });
	}
	// The Ctrl+drag profile track is a VECTOR element like any other line: it joins the SAME pile so the
	// shared "vectors above every raster" rule (applyStacking below) lifts it over grid2 as well — never
	// a private setActorTopLayer call of its own.
	// On EXISTENCE, like every other line below (`if (o.actor)`) — never on visibility: a hidden track is
	// still an element of the pile, and showing it again must find it where it was.
	if (s->profLine && s->profPD && s->profPD->GetNumberOfPoints() >= 2)
		v.push_back({ { s->profLine.Get() }, &s->profStack, true, false });
	for (auto &o  : s->overlays) if (o.actor) v.push_back({ { o.actor.Get()  }, &o.stack,  true, false, o.realZ });
	for (auto &sl : s->symbols)  if (sl.actor) v.push_back({ { sl.actor.Get() }, &sl.stack, true, sl.solid3D });
	// A drawn shape's own pieces — its filled face (an arrow's heads) and a fault's surface patch — lie
	// where its outline lies: they ride the outline's entry, never a fixed depth offset of their own,
	// which the raster ramp buries under a few rasters while the outline stays on top. The "Copy me"
	// clone in flight is a drawn shape too.
	auto shape = [&v](Polygon &pg) {
		std::vector<vtkActor*> a = { pg.line.Get() };
		if (pg.fill)       a.push_back(pg.fill.Get());
		if (pg.faultPlane) a.push_back(pg.faultPlane.Get());
		v.push_back({ a, &pg.stack, true, false, false, true });
	};
	for (auto &pg : s->polys) if (pg.line && !pg.isMeca) shape(pg);
	if (s->copyGhost.line) shape(s->copyGhost);
	// The draw tool's own lines — the shape being drawn, the edit handles, the ruler tracks and the
	// ruler's circle — are vectors like the shapes they make: the SAME pile places them, exactly as it
	// places a finished drawn line. On a fixed depth offset of their own they were buried by the raster
	// ramp (20000 per rank) as soon as a few rasters stood above the base (an HLS series window).
	if (s->polyPreview) v.push_back({ { s->polyPreview.Get() }, &s->polyPreviewStack, true, false });
	if (s->polyHandles) v.push_back({ { s->polyHandles.Get() }, &s->polyHandlesStack, true, false });
	for (auto &r : s->rulers) if (r.line) v.push_back({ { r.line.Get() }, &r.stack, true, false });
	if (s->rulerCircle) v.push_back({ { s->rulerCircle.Get() }, &s->rulerCircleStack, true, false });
	// The GRATICULE — the globe's axes — is a LINE FORM, so it joins the SAME pile: the rasters-below-
	// vectors sort is what keeps it visible over an image drawn on the sphere. It used to sit outside
	// the pile with the mapper's default (0,0) coincident offset, which loses the tie to a flat image
	// lying at exactly sea level (its drape carries -1) — the axes vanished under the picture.
	// realZ = it lies ON the body's own skin, so it takes the on-body coplanar nudge, not the full ramp.
	if (s->globeFrame && s->globeFrame->GetVisibility())
		v.push_back({ { s->globeFrame.Get() }, &s->globeFrameStack, true, false, true });
	return v;
}

// Park a vector actor in the depth-cleared OVERLAY layer (axesRen, layer 1: shares the main camera but
// clears its own depth) so it is drawn ON TOP of all 3-D terrain by RENDER ORDER, or move it back to the
// main 3-D layer. Idempotent. This is how a vector ranked above every raster wins without any depth-
// offset magic — the exact mechanism the Z-axis labels already use. Removal paths must clear BOTH layers.
static void setActorTopLayer(Scene *s, vtkActor *a, bool top) {
	if (!a || !s->ren) return;
	vtkRenderer *ov = s->axesRen ? s->axesRen.Get() : s->ren.Get();
	if (top && ov != s->ren.Get()) {
		if (s->ren->HasViewProp(a)) s->ren->RemoveActor(a);
		if (!ov->HasViewProp(a))    ov->AddActor(a);
	} else {
		if (ov != s->ren.Get() && ov->HasViewProp(a)) ov->RemoveActor(a);
		if (!s->ren->HasViewProp(a)) s->ren->AddActor(a);
	}
}

// Tear the colorbar actors out of the renderer so the bar can be rebuilt for a different (active) grid.
// Leaves s->barX0/barY0 (drag position) intact so the bar stays put across retargets.
static void destroyColorbar(Scene *s) {
	if (!s) return;
	if (s->bar)      { s->ren->RemoveViewProp(s->bar);      s->bar = nullptr; }
	if (s->barTicks) { s->ren->RemoveViewProp(s->barTicks); s->barTicks = nullptr; }
	for (auto &ta : s->barLabels) if (ta) s->ren->RemoveViewProp(ta);
	s->barLabels.clear();
	s->barValues.clear();
	s->barTickPts = nullptr;
}

// One resolved grid layer: which grid currently drives the readout + colorbar. valid=false when no grid
// is visible (every grid hidden) -> caller hides the colorbar and clears the readout routing.
struct ActiveGrid {
	bool   valid = false;
	const GridZ *z = nullptr;
	int    nx = 0, ny = 0;
	double x0 = 0, x1 = 1, y0 = 0, y1 = 1, zmin = 0, zmax = 1;
	int    geog = 0;           // this layer's OWN x,y kind (lon/lat vs cartesian) — drives the axis NAMES
	vtkScalarsToColors *lut = nullptr;
	int    tag = -1;           // the layer's UNIQUE GROUP TAG (-1 = base relief), i.e. exactly the
	                           // `gridSel` gmtvtk_set_cpt_grid/applyColormap take — so a tool that
	                           // resolved the active layer can recolour THAT layer, never "the first"
	bool   showBar = true;     // active grid's per-grid "show colorbar" intent
	std::string name;          // its Scene Objects label — the key any host-side (Julia) lookup needs,
	                           // so a grdtrack/compute runs on the DISPLAYED grid, not the base one
};

// The active grid is the TOPMOST VISIBLE grid (highest pile rank). The base relief participates via
// s->surfStack / s->surfLut / s->zmin-zmax; each dropped grid via its own ExtraObj fields.
//
// `requireVisible` = false answers the SAME question with the surface-visibility test lifted: which
// grid layer OWNS the colour bar. The Color Bar is its own child row with its own checkbox, so
// unchecking "Surface" must not take it away (SACRED_LAW.md — one control, one job); with every
// surface switched off there is no visible grid, and the bar still belongs to the grid whose row is
// ticked. ONE resolver with one argument, never a second rule for "which grid is this about".
static ActiveGrid resolveActiveGrid(Scene *s, bool requireVisible = true) {
	ActiveGrid ag;
	int  bestStack = 0;
	bool have = false;
	auto vis = [requireVisible](vtkProp3D *p) { return p && (!requireVisible || p->GetVisibility()); };
	// A POINT CLOUD is the window's data layer just as much as a grid is: it colours by z through
	// s->surfLut, so it owns the colour bar, the Z axis annotation and the hover z the same way.
	// It simply has no gridZ heightfield (ag.z stays null -- the readout then falls back to its
	// picker path). Without this a cloud resolved as "no active grid" and EVERY refreshGridColorbar
	// (rebuildSceneObjects, applyStacking, any visibility toggle) destroyed its bar.
	if (s->surfCloud && s->gridZ.empty()) {
		vtkProp3D *sp = surfProp(s);
		if (vis(sp) && s->surfLut) {
			ag.valid = true; ag.z = nullptr; ag.nx = 0; ag.ny = 0;
			ag.x0 = s->x0; ag.x1 = s->x1; ag.y0 = s->y0; ag.y1 = s->y1;
			ag.zmin = s->zmin; ag.zmax = s->zmax; ag.lut = s->surfLut; ag.showBar = s->surfShowBar;
			ag.geog = s->baseGeog;
			ag.name = s->surfName;
			bestStack = s->surfStack; have = true;
		}
	}
	if (!s->gridZ.empty() && !s->gridPlaceholder) {             // base relief, if it carries a data layer
		vtkProp3D *sp = surfProp(s);
		if (vis(sp)) {
			ag.valid = true; ag.z = &s->gridZ; ag.nx = s->gnx; ag.ny = s->gny;
			ag.x0 = s->gx0; ag.x1 = s->gx1; ag.y0 = s->gy0; ag.y1 = s->gy1;
			ag.zmin = s->zmin; ag.zmax = s->zmax; ag.lut = s->surfLut; ag.showBar = s->surfShowBar;
			ag.geog = s->baseGeog;
			ag.name = s->surfName;
			bestStack = s->surfStack; have = true;
		}
	}
	// A VOLUME (88_volume.cpp) is a data layer too: it colours by its values through its own lut, so it
	// owns the colour bar, the Z axis (its depth range, ex.zmin/zmax) and the VE handle exactly like a
	// grid. It has no 2-D heightfield, so ag.z stays null -- the readout then falls back, as for a cloud.
	for (auto &ex : s->extras) {
		if (ex.isImage || (ex.gridZ.empty() && !ex.vol) || !vis(ex.actor.Get())) continue;
		if (!have || ex.gstack >= bestStack) {                 // ties impossible (ranks normalized unique)
			bestStack = ex.gstack; have = true; ag.valid = true;
			ag.z = ex.gridZ.empty() ? nullptr : &ex.gridZ; ag.nx = ex.gnx; ag.ny = ex.gny;
			ag.x0 = ex.gx0; ag.x1 = ex.gx1; ag.y0 = ex.gy0; ag.y1 = ex.gy1;
			ag.zmin = ex.zmin; ag.zmax = ex.zmax; ag.lut = ex.lut; ag.showBar = ex.showBar;
			ag.geog = ex.geog;
			ag.name = ex.name;
			ag.tag  = ex.tag;
		}
	}
	return ag;
}

// THE ONE resolver for "whose vertical exaggeration is this?" -- a WRITABLE handle on the ACTIVE
// layer's own `ve`, so the VE gizmo, the VE dialog and the session restore all edit exactly the number
// the drawn scale reads back. Resolved through resolveActiveGrid with requireVisible=false, for the
// same reason the colour bar uses that face: with every surface unticked there is no visible grid, and
// the VE handle still belongs to the layer whose row is ticked. A change of active layer therefore
// moves the controls onto that layer's own number with no call-site changes anywhere.
// Base relief, point cloud, or nothing resolved -> Scene::ve, which IS the base layer's own number.
// SACRED_LAW.md: every grid carries its own parameter set, and ONE code path resolves which set is meant.
// THE ACTIVE layer's shade set, writable -- what every Shading-dock control edits. Same resolver, same
// requireVisible=false face, same reasoning as activeVEPtr below: the dock belongs to the layer whose
// row is ticked, so switching layer moves the whole dock onto that layer's own settings and nothing
// the dock does can reach across into another grid (SACRED_LAW.md: each grid independent of any other).
static LayerShade *activeLookPtr(Scene *s) {
	if (!s) return nullptr;
	const ActiveGrid ag = resolveActiveGrid(s);
	if (ag.valid && ag.tag >= 0)
		for (auto &ex : s->extras)
			if (ex.tag == ag.tag) return &ex.look;
	return &s->look;
}

// The ACTIVE grid as an extra (nullptr when the base is active, or nothing is) — the same resolver
// activeLookPtr uses, for the reflectance a layer owns (ExtraObj::shadeIn).
static ExtraObj *activeExtraOf(Scene *s) {
	if (!s) return nullptr;
	const ActiveGrid ag = resolveActiveGrid(s);
	if (ag.valid && ag.tag >= 0)
		for (auto &ex : s->extras)
			if (ex.tag == ag.tag) return &ex;
	return nullptr;
}

static double *activeVEPtr(Scene *s) {
	if (!s) return nullptr;
	// requireVisible = TRUE: this number SCALES GEOMETRY. A layer nobody can see must never decide how
	// the window is drawn: a hidden layer that still fed the drawn scale, while activeGridZRange
	// (requireVisible=true) fed the range it multiplies, put the Z axis off the screen once already.
	// The colour bar keeps its requireVisible=false face: a bar can legitimately belong to a layer whose
	// Surface row is unticked. Geometry cannot.
	const ActiveGrid ag = resolveActiveGrid(s);
	if (ag.valid && ag.tag >= 0)
		for (auto &ex : s->extras)
			if (ex.tag == ag.tag) {
				return &ex.ve;
			}
	return &s->ve;
}

// Read-only face of the same resolver -- forward-declared in 10_geometry.cpp, where sceneZScale (the
// drawn z scale every map-space actor gets) needs it above this file in the include order.
// THE OWNER TAG a map-space element created RIGHT NOW belongs to: the ACTIVE grid s tag, or
// kAxesOwnerBase when no grid is active (a bare image window, an empty launcher). Stamped once, at
// creation, into Overlay/Polygon/SymbolLayer/TextLabel/Curtain::veOwner -- so the thing is drawn
// forever after at the exaggeration of the layer it was drawn ON, and no other layer s VE can move
// it (SACRED_LAW.md: each grid its own parameters; nothing crosses).
static int activeOwnerTag(Scene *s) {
	if (!s) return kAxesOwnerBase;
	const ActiveGrid ag = resolveActiveGrid(s);
	return (ag.valid && ag.tag >= 0) ? ag.tag : kAxesOwnerBase;
}

// Is any grid layer ON SCREEN? Same resolver, visible face. When none is, the window shows images only
// (a derived mask adopted with everything else unchecked): the readout and Info are about the image.
static bool sceneHasVisibleGrid(Scene *s) {
	return s && resolveActiveGrid(s).valid;
}

static double activeVE(Scene *s) {
	const double *p = activeVEPtr(s);
	return (p && *p > 0.0) ? *p : 1.0;
}

// The z (data) range the AXES must annotate — forward-declared in 10_geometry.cpp, where
// surfGetBounds needs it. SACRED_LAW.md derived-variable axes law: a NEW grid is a NEW quantity
// with its OWN Z axis and units (a gravity anomaly in mGal computed over a bathymetry grid in m),
// so it gets ITS OWN axes, never a copy of the parent's. Resolved through the SAME resolveActiveGrid
// the readout and the colorbar use, so the box, the numbers, the bar and the readout can never
// describe different layers. false -> no grid layer resolved (point cloud, solid, bare image) or a
// degenerate range: caller keeps the real actor bounds.
static bool activeGridZRange(Scene *s, double &zlo, double &zhi) {
	if (!s) return false;
	ActiveGrid ag = resolveActiveGrid(s);
	if (!ag.valid || !(ag.zmax > ag.zmin)) return false;
	zlo = ag.zmin; zhi = ag.zmax;
	return true;
}


// x,y kind of the layer the window is CURRENTLY SHOWING: !=0 -> lon/lat, 0 -> cartesian. Same law and
// same resolver as activeGridZRange above — a grid we KNOW is cartesian (gravmag3d run with the
// dialog's "Geographic" unchecked: the body coordinates are metres, so the anomaly's x,y are metres)
// must read "X"/"Y", never "lon"/"lat" inherited from whatever grid the window was built around.
// Falls back to the base surface's own flag when no grid layer resolves (cloud, solid, bare image).
// The grid layer the window is CURRENTLY SHOWING, as something a caller can ACT on: the ExtraObj when
// the active grid is an extra, nullptr when it is the base surface (or when no grid is visible at all —
// callers pair this with resolveActiveGrid(s).valid, which answers that). Same rule, same resolver as
// resolveActiveGrid, so "which layer does this control operate on?" has the SAME answer as "which layer
// does the colour bar / Z axis / readout describe?" — one question, one answer (SACRED_LAW.md).
static ExtraObj *activeGridLayer(Scene *s) {
	if (!s) return nullptr;
	ActiveGrid ag = resolveActiveGrid(s);
	if (!ag.valid) return nullptr;
	for (auto &ex : s->extras)
		if (!ex.isImage && !ex.gridZ.empty() && ex.name == ag.name) return &ex;
	return nullptr;                            // the base surface owns it
}

static int activeGridGeog(Scene *s) {
	if (!s) return 0;
	ActiveGrid ag = resolveActiveGrid(s);
	return ag.valid ? ag.geog : s->baseGeog;
}

// ---- which raster's axes does a call mean? ---------------------------------
// SACRED_LAW.md Raster-own-axes law. Every axis operation names ONE raster and gets THAT raster's
// own set — there is no way left to address "the window's axes", which is exactly the point.
//
// By NAME: the Scene Objects label the host already uses to address a layer (the same key
// gmtvtk_show_new_element_h, the colorbar retarget and every host-side compute use), so a load path
// frames the axes of the thing it just loaded and nothing else.
//
// NO MATCH -> nullptr, and the caller MUST then leave every set alone. This used to fall back to
// `&s->baseAxes`, which is a LICENCE TO STEAL another raster's axes and was exactly that in
// practice: a derived variable (a crop) whose own name did not resolve had its re-frame land on the
// PARENT's set, so the crop appeared inside the parent's box — the parent's axes moved, the crop
// never got any of its own. A raster only ever addresses ITS OWN set; the base surface is addressed
// by ITS OWN name (`s->surfName`, "" being how the host names an unnamed primary), never as a
// catch-all for names nobody claimed (SACRED_LAW.md raster-own-axes law: "IT NEVER NEVER NEVER
// REUSES SOMEONE ELSE'S AXIS").
static AxesSet *axesForName(Scene *s, const char *name) {
	if (!s) return nullptr;
	const std::string k = name ? name : "";
	for (auto &ex : s->extras) if (ex.name == k) return &ex.ax;
	if (surfProp(s) && s->surfName == k) return &s->baseAxes;   // the base, addressed BY ITS OWN name
	return nullptr;                                             // nobody's -> touch nothing
}

// By DISPLAY: the set owned by the raster the window is currently showing. Routed through the SAME
// resolveActiveGrid the hover readout and the colorbar go through, so the box, the numbers, the bar
// and the readout can never end up describing different layers (the lesson of the derived-variable
// axes law's second layer: fix the shared source, never each call site).
static AxesSet *axesForActive(Scene *s) {
	if (!s) return nullptr;
	ActiveGrid ag = resolveActiveGrid(s);
	// A GRID RESOLVED: the answer is ITS set and no one else's. The base (tag -1) owns the base set —
	// resolveActiveGrid only returns it when it is visible. This used to match extras by name only, so
	// when the base was the active grid nothing matched and the search fell through to "the topmost
	// visible image": a tsunami layer with "Sat img" on handed out the SATELLITE IMAGE's axes, and the
	// Z pin / Z grow / reframe meant for the tank landed on the photograph's set. Matched by TAG, the
	// element's identity, never by guessing.
	if (ag.valid) {
		if (ag.tag < 0) return &s->baseAxes;
		for (auto &ex : s->extras) if (ex.tag == ag.tag) return &ex.ax;
		return nullptr;
	}
	// No grid layer resolved (bare image, cloud, solid): the topmost VISIBLE image extra owns the
	// display, else the base surface — but only when the BASE IS ITSELF VISIBLE. A hidden base does
	// not own the display, and handing its set out as a fallback is the same steal `axesForName`
	// above documents: the caller would move the axes of a raster that is not even on screen.
	ExtraObj *top = nullptr;
	for (auto &ex : s->extras) {
		if (!ex.isImage || !extraVisible(ex)) continue;
		if (!top || ex.zpos >= top->zpos) top = &ex;
	}
	if (top) return &top->ax;
	vtkProp3D *sp = surfProp(s);
	const bool baseVis = (sp && sp->GetVisibility() != 0) || (s->drape && s->drape->GetVisibility() != 0);
	return baseVis ? &s->baseAxes : nullptr;
}

// Scene Objects label of the grid the window is CURRENTLY DISPLAYING (topmost visible). Empty when
// that is the base surface (which the host knows under the empty name) or when no grid is visible.
// Every host-side computation that must run on what the user is looking at — Extract profile's
// grdtrack, and any future one — asks HERE, so there is one answer for all of them.
static std::string activeGridName(Scene *s) {
	if (!s) return std::string();
	ActiveGrid ag = resolveActiveGrid(s);
	return ag.valid ? ag.name : std::string();
}

// The palette legend the window should be showing: the TOPMOST VISIBLE indexed image (highest in the
// image pile = greatest zpos; later extras win a tie), or the primary image's own when that is the
// indexed one. Mirrors resolveActiveGrid's rule for grids — one resolver per kind, never a guess at
// the call site. Returns nullptr when no visible image carries a palette.
static PaletteLegend *resolveActivePalette(Scene *s) {
	if (!s) return nullptr;
	PaletteLegend *best = nullptr;
	double bestZ = 0;
	bool   have = false;
	for (auto &ex : s->extras) {
		if (!ex.isImage || ex.palette.n <= 0 || !ex.palette.lut) continue;
		if (!ex.actor || !ex.actor->GetVisibility()) continue;
		if (!have || ex.zpos >= bestZ) { bestZ = ex.zpos; best = &ex.palette; have = true; }
	}
	if (have) return best;
	if (s->palette.n > 0 && s->palette.lut && s->drape && s->drape->GetVisibility()) return &s->palette;
	return nullptr;
}

// Draw the active palette legend, if any wants to be drawn. The ONE place the discrete bar is built,
// reached from both branches of refreshGridColorbar below.
static bool buildPaletteColorbar(Scene *s) {
	PaletteLegend *pl = resolveActivePalette(s);
	if (!pl || !pl->show) return false;
	buildColorbar(s, pl->lut, 0.0, (double)pl->n, pl->n, &pl->lab, pl->shortName.empty() ? nullptr : &pl->shortName);
	return true;
}

// IS THIS AN AQUAMOTO (tsunami cube) WINDOW? The one question every "does this window's colour come
// from the Aquamoto state" decision asks — the Scene Objects rows, the two colour bars, the file
// wrapper group.
//
// It used to be spelled `s->customLayerTexture`, which is a DIFFERENT question: that flag says the
// drape currently on screen is a host-composited texture, and it is deliberately CLEARED whenever the
// layer is drawn as a 3-D surface instead (rebuildBaseFromStored). So in 3-D the window silently
// stopped being "an Aquamoto window": it grew the GENERIC Color Bar row, whose colormap chooser
// recolours the live LUT (gmtvtk_set_cpt) and nothing else — and the next slice pushed the colours
// built from the Julia _AquaState again, i.e. the user's pick lasted exactly one frame and then went
// back to polar. The state is the truth about the window; the texture flag is a fact about the frame.
static inline bool sceneIsAquamoto(Scene *s) {
	return s && g_aquamotoHasWindow && g_aquamotoHasWindow(s);
}

// Retarget the single rendered colorbar + the hover/coordinate readout to the active (topmost-visible)
// grid. Called on every grid add / visibility toggle / restack / delete. No grid visible -> bar hidden.
// For an Aquamoto window: `bar` (built here as usual) is the WATER bar, shown
// only while aquaShowWater is true; the separate, persistent aquaLandBar is shown only while it's
// false -- the two are mutually exclusive, matching the dialog's Shade Water/Land radio.
static void refreshGridColorbar(Scene *s) {
	if (!s) return;
	// TWO questions, ONE resolver (resolveActiveGrid, argument = whether the layer has to be on screen):
	//   `vis` — which layer the hover READOUT and the Z axis follow: the topmost VISIBLE grid, always.
	//   `ag`  — which layer OWNS the colour bar. With every surface switched off, the bar still belongs
	//           to the grid whose own "Color Bar" row is ticked: that row is a separate handle with its
	//           own checkbox, and unchecking "Surface" hides the surface and NOTHING ELSE
	//           (SACRED_LAW.md). The bar used to vanish with the surface purely because this asked the
	//           visible-only question and got "no grid".
	volumeSlicesFollow(s);                     // the one slices dialog follows the SAME active layer as this bar
	ActiveGrid vis = resolveActiveGrid(s);
	ActiveGrid ag  = vis.valid ? vis : resolveActiveGrid(s, /*requireVisible=*/false);
	// A window BUILT from a bare image is a bare image only while no grid is displayed IN it. The moment
	// one is — a dropped grid, an Ocean Color subregion cut from the L3 file behind the browse picture —
	// the z bar and the z readout belong to THAT grid. Asked through the same resolveActiveGrid the Z
	// axis, the hover readout and the Illumination tool go through, never off the build-time imageOnly
	// flag: that flag says how the window STARTED, not what it is showing (SACRED_LAW.md — one question,
	// one answer). Gating on it here is why a subregion grid came up with no colour bar at all.
	if (s->imageOnly && !ag.valid) {           // genuinely nothing but the picture — but an INDEXED
		destroyColorbar(s);                    // image's palette legend is not a z bar, and it
		buildPaletteColorbar(s);               // is exactly what such a window has to show
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return;
	}
	destroyColorbar(s);
	const bool isAqua = sceneIsAquamoto(s);
	// A FLAT layer has no scale to show. zmax == zmin is not a colour ramp: the bar comes out as one
	// solid block of the LUT's first colour (the red strip). THE DECIDER is where that is settled --
	// buildColorbar deliberately never second-guesses this call (see its own note) -- so a degenerate
	// range is resolved to "no bar" here, exactly like "no grid".
	const bool flatRange = ag.valid && !(ag.zmax > ag.zmin);
	if (!ag.valid || !ag.lut || flatRange) {   // nothing visible to colour -> no bar, readout falls back
		s->actZ = nullptr;
		buildPaletteColorbar(s);               // no grid claims the bar: an indexed image may still legend
		if (isAqua) setAquaLandColorbarVisible(s, false);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return;
	}
	// Route the hover/coordinate readout to the VISIBLE active grid (nothing on screen -> nothing to
	// read); only DRAW the bar if the grid that owns it wants it.
	if (vis.valid) {
		s->actZ = vis.z; s->actNx = vis.nx; s->actNy = vis.ny;
		s->actX0 = vis.x0; s->actX1 = vis.x1; s->actY0 = vis.y0; s->actY1 = vis.y1;
	}
	else s->actZ = nullptr;
	// THE SINGLE BAR SLOT belongs to whichever checked legend sits ON TOP. An image's own indexed
	// palette (its Scene Objects "Color Bar" row) is drawn ABOVE any active grid -- the same "topmost
	// visible image owns it" rule resolveActiveAxesAndReadout already applies to axes/readout above --
	// so a CHECKED image legend must win the slot over the grid's z-bar. Before this, buildPaletteColorbar
	// was only ever reached from the two "nothing but a bare image" early returns above: the moment any
	// grid was active (every Aquamoto window, always), a checked mask/image Color Bar row simply never
	// got drawn -- the checkbox said one thing, the screen another (the exact lie this project's own
	// SACRED_LAW.md bans: no displayed image or grid may announce a colour bar it isn't showing).
	if (buildPaletteColorbar(s)) {
		if (isAqua) setAquaLandColorbarVisible(s, false);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return;
	}
	const bool showWaterBar = ag.showBar && (!isAqua || s->aquaShowWater);
	// THE BAR DESCRIBES THE PALETTE THAT IS ON IT. A palette carries its own z boundaries — Color
	// Palettes' Min Z / Max Z, a CPT built with an explicit -T, the whole-cube range behind "global
	// min/max" — and annotating those colours with the layer's DATA range prints numbers the colours
	// do not have: apply a palette over -8/13.5 to a layer whose own range is -8/7.5 and the strip
	// went grey while its ticks still said 7.5. The nodes last set on the layer are recorded (baseCz /
	// ex.cz, by gmtvtk_set_cpt / gmtvtk_set_cpt_grid — the only two ways a layer's colours change), so
	// the range is read from THEM, and falls back to the data range for a layer that has none.
	double bz0 = ag.zmin, bz1 = ag.zmax;
	const BarLabels *lab = &s->surfBarLab;     // the layer's own axis labels, resolved by the same tag
	{
		const std::vector<double> *nodes = nullptr;
		if (ag.tag < 0) nodes = &s->baseCz;
		else for (auto &ex : s->extras) if (!ex.isImage && ex.tag == ag.tag) { nodes = &ex.cz; lab = &ex.barLab; break; }
		if (nodes && nodes->size() >= 2 && nodes->back() > nodes->front()) {
			bz0 = nodes->front();  bz1 = nodes->back();
		}
	}
	if (showWaterBar) buildColorbar(s, ag.lut, bz0, bz1, 0, lab);
	if (isAqua) setAquaLandColorbarVisible(s, s->aquaLandShowBar && !s->aquaShowWater);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// RIGHT-CLICK ON THE COLOUR BAR ITSELF (its numbers, its labels, its strip): the same "Color bar labels
// and fonts" dialog its Scene Objects Color Bar row opens, aimed at the owner of the bar ON SCREEN —
// resolved exactly as refreshGridColorbar hands the bar out: the Land bar when it is the one up, else
// a checked palette legend (it wins the slot), else the grid that owns the bar (base or extra, by tag).
// The owner is pinned by KIND + TAG when the click lands and re-found by them when the dialog closes,
// never by a pointer held across the modal loop. nx/ny: normalized viewport, bottom-up. False = the
// cursor is not on a bar (the caller's other right-click targets get their turn).
static bool colorbarFontsAtCursor(Scene *s, double nx, double ny) {
	if (!colorbarHit(s, nx, ny)) return false;
	if (aquaLandColorbarVisible(s)) return false;        // Aquamoto: not touched (no authorization)
	if (PaletteLegend *pl = resolveActivePalette(s); pl && pl->show) {
		int ptag = -1;                                   // -1 = the window's primary image
		if (pl != &s->palette)
			for (auto &ex : s->extras) if (&ex.palette == pl) { ptag = ex.tag; break; }
		colorbarLabelsDialog(s, [s, ptag]() -> BarLabels* {
			if (ptag < 0) return &s->palette.lab;
			for (auto &ex : s->extras) if (ex.isImage && ex.tag == ptag) return &ex.palette.lab;
			return nullptr;
		}, [s]() { refreshGridColorbar(s); });
		return true;
	}
	const ActiveGrid vis = resolveActiveGrid(s);
	const ActiveGrid ag  = vis.valid ? vis : resolveActiveGrid(s, /*requireVisible=*/false);
	const int gtag = ag.valid ? ag.tag : -1;
	// A grid's bar offers two things: its labels and fonts (what a right-click always did) and the CPT
	// gallery, which colours that same active grid.
	QMenu m(s->win);
	m.addAction("Labels and fonts", [s, gtag]() {
		colorbarLabelsDialog(s, [s, gtag]() -> BarLabels* {
			if (gtag < 0) return &s->surfBarLab;
			for (auto &ex : s->extras) if (!ex.isImage && ex.tag == gtag) return &ex.barLab;
			return nullptr;
		}, [s]() { refreshGridColorbar(s); });
	});
	m.addAction("Color palettes collection", [s]() { showCptGallery(s); });
	m.exec(QCursor::pos());
	return true;
}

// Normalize every element's rank to 0..n-1 by current `stack`, then map rank -> polygon offset
// (k=0 bottom .. higher k drawn on top). Grids/relief and vector lines share the SAME ramp, so a
// fault can sit above or below the grid it was drawn on.
static void applyStacking(Scene *s) {
	std::vector<StackItem> it = gatherStackItems(s);
	const int n = (int)it.size();
	if (n == 0) return;
	std::vector<int> ord(n);
	for (int i = 0; i < n; ++i) ord[i] = i;
	// HARD LAW: VECTOR DATA IS ALWAYS ON TOP OF EVERY RASTER. So the pile is sorted RASTERS FIRST, then
	// vectors — a vector can never end up ranked between two grids (which used to leave a line drawn over
	// grid1 but hidden under grid2). Within each class the user's own pile order is preserved, so Stack
	// up/down still reorders vectors among themselves and grids among themselves. Enforced HERE, in the one
	// place every element's rank is normalized, so every path (add grid, toggle visibility, restack,
	// profile track, session load) obeys it without its own copy of the rule.
	std::stable_sort(ord.begin(), ord.end(), [&](int a, int b) {
		if (it[a].vec != it[b].vec) return !it[a].vec;      // raster (vec=false) below vector
		return *it[a].stack < *it[b].stack;
	});
	// SMALL per-rank step: the coincident offset is used ONLY to break near-coplanar z-fights (e.g. two
	// overlapping grids at the same elevation, a line lying on its grid). It must NOT be large — a big
	// offset drags a vector so far toward the camera it pokes THROUGH a grid drawn over it. Genuine 3-D
	// occlusion (a line hidden under taller grid2) is left to real geometry; "always on top" is handled by
	// the depth-cleared overlay layer, not by offset magnitude. 20000 << the -200000 edit-handle band.
	const double step = 20000.0;
	// ANCHOR the ramp on the base relief: it is real lit 3-D terrain, not a coplanar overlay, so it must
	// keep its build-default coincident offset (0,0) — stamping a huge offset on it saturates the depth
	// buffer and visibly shifts its shading/tonality. Offsets are computed RELATIVE to the surface rank,
	// so the surface stays at u=0 regardless of stacking; a vector ranked below it gets a positive (push
	// away) offset, above it a negative (pull nearer) one. Absent base relief -> anchor 0 (old behaviour).
	int surfRank = 0;
	for (int k = 0; k < n; ++k) if (it[ord[k]].stack == &s->surfStack) { surfRank = k; break; }
	int topRasterRank = -1;
	for (int k = 0; k < n; ++k) if (!it[ord[k]].vec) topRasterRank = k;   // ranks == position (sorted), so last raster
	// The offset the TOPMOST raster wears — the depth a vector lying on the map has to clear on a 3-D
	// body, where "on top of the raster" is decided by the depth buffer and not by a separate layer.
	const double uTop = (topRasterRank >= 0) ? -(topRasterRank - surfRank) * step : 0.0;
	for (int k = 0; k < n; ++k) {
		*it[ord[k]].stack = k;                              // 0..n-1 (survives deletes)
		const bool   vec     = it[ord[k]].vec;
		const bool   solid3D = it[ord[k]].solid3D;
		const double u   = -(k - surfRank) * step;          // rank ramp; base relief stays at 0 (tonality-safe)
		// A vector gets its PLAIN rank offset (no half-step), which breaks the z-fight against the raster it
		// lies on. It can no longer be ranked below a raster (see the sort above), so every vector also goes
		// to the depth-cleared OVERLAY layer and is drawn on top purely by render order — no offset magnitude
		// could lift a line over taller terrain, which is why the layer, not the offset, enforces the law.
		// solid3D (sphere/cube) is exempted from the coincident-offset ramp always: it is real lit 3-D
		// geometry with genuine depth of its own (e.g. a buried earthquake), not a coincident 2-D-ish
		// overlay, so it never gets an offset bias — real depth decides whether 3-D terrain occludes it.
		// But in flat-2D (sceneSetFlat2D, top-down ORTHOGRAPHIC camera) that real depth test would just
		// as legitimately hide a buried event behind the terrain directly above it — wrong there: 2-D is
		// a MAP view, every marker must show regardless of its true depth, pinned at its surface (x,y).
		// So flat2d still promotes solid3D to the depth-cleared overlay layer, same as any other vector;
		// only genuine 3-D perspective gets the real-occlusion treatment. sceneSetFlat2D re-runs this
		// function on every 2D<->3D toggle so the promotion updates immediately.
		// A vector CLAMPED TO THE SURFACE (realZ: a coastline/border draped on the relief, a draped
		// track) is in exactly solid3D's position and is treated exactly the same way. It is not a
		// flat map annotation floating above the terrain — it lies ON it, so a mountain standing
		// between it and the camera MUST hide it, which is the whole reason for drawing relief.
		// Promoting it to the depth-cleared overlay layer is what made a border run over the peaks.
		// flat2d is the same exception as solid3D's: a top-down MAP shows every line regardless.
		const bool realZ   = it[ord[k]].realZ;
		// A 3-D BODY (globe or cube) is the third member of this exemption, and for the same reason the
		// other two are in it: the planet is real 3-D geometry, so what is on ITS FAR SIDE must be hidden
		// BY IT. Promoting a vector to the depth-cleared layer there draws the whole back of the world
		// over the front — a coastline set on a QSC cube came out as South America printed across Africa,
		// which reads as "the vectors are not projected" and is really "the vectors are not occluded".
		// The sphere only ever escaped it because globeClip removes the far hemisphere geometrically; the
		// cube has no such plane (a cube's near surface is not a half-space, see sceneGlobeAimClip) and so
		// showed the defect bare. The coplanar z-fight against the surface the line LIES on is broken by
		// the offset ramp below exactly as it is for every other vector — the layer was never what did that.
		const bool onBody  = (s && s->globe);
		// IN 3-D, REAL GEOMETRY DECIDES for a vector that lives at a real height -- a solid3D body, a
		// line CLAMPED to the relief, anything on a globe/cube. Confirmed by the user 2026-09-09 after I
		// had briefly promoted every vector to the depth-cleared layer in 3-D as well: NO, not in 3-D.
		// Flat-2-D is the exception and stays one: a top-down MAP shows every line whatever its depth.
		// The rasters-below-vectors SORT above is absolute in both modes; this decides only which of
		// the two -- render order or the depth buffer -- resolves occlusion once they are drawn.
		const bool byDepth = solid3D || realZ || onBody;     // let real geometry decide, no bias ramp
		const bool onTop = vec && (!byDepth || s->flat2d) && topRasterRank >= 0 && k > topRasterRank;
		for (vtkActor *a : it[ord[k]].actors) {
			if (vec) setActorTopLayer(s, a, onTop);         // solid3D / clamped: onTop only in flat2d
			vtkPolyDataMapper *mp = vtkPolyDataMapper::SafeDownCast(a->GetMapper());
			if (!mp) continue;
			if (solid3D) {
				// leave depth resolution at the mapper's own default (no bias) -> real occlusion.
				// A raster lands here only as a grid on the base's vertical scale; it may have worn a
				// rank bias before that was switched on, so its bias is cleared, not just left alone.
				if (!vec) mp->SetRelativeCoincidentTopologyPolygonOffsetParameters(0.0, 0.0);
			}
			else if ((realZ || onBody) && !s->flat2d) {
				// Lying ON the surface, so it still needs a nudge out of the coplanar z-fight — but a
				// FEW depth increments, not the pile ramp: 20000 of them would put it back through the
				// mountain the depth test just hid it behind.
				// A 3-D BODY puts EVERY vector in that position, clamped or not: a coastline on the globe
				// or the QSC cube lies on the planet's own skin, and the planet is barely a thousand depth
				// increments thick on screen — the pile ramp reaches straight through it and prints the
				// far side over the near one (the "coastlines all screwed on the cube" report). The pile
				// ORDER still holds among vectors; only the depth BIAS is capped to what a coplanar fight
				// actually needs.
				// Four increments, and no more. On a BODY the vector is already held off the skin
				// GEOMETRICALLY (globeVecXf's radial lift, 10_geometry.cpp), so the only thing left here is
				// an exact tie to break. A bigger bias is what drew a line THROUGH the planet's near bulge
				// and made it read as floating out of place seen sideways.
				const double nudge = -4.0;
				mp->SetRelativeCoincidentTopologyLineOffsetParameters(0.0, nudge);
				mp->SetRelativeCoincidentTopologyPointOffsetParameter(nudge);
				// A FILLED overlay's triangles lie where its lines lie: same nudge, or its area
				// z-fights the surface its outline was just lifted off.
				if (it[ord[k]].filled || overlayActorFilled(s, a)) mp->SetRelativeCoincidentTopologyPolygonOffsetParameters(0.0, nudge);
				if (!vec) mp->SetRelativeCoincidentTopologyPolygonOffsetParameters(0.0, 0.0);   // a raster on the body: no pile bias
			}
			else if (vec) {
				mp->SetRelativeCoincidentTopologyLineOffsetParameters(0.0, u);
				mp->SetRelativeCoincidentTopologyPointOffsetParameter(u);
				// ...and the same rank value, so two coplanar filled layers (a traced picture's
				// colours) are ordered by the pile exactly like their outlines.
				if (it[ord[k]].filled || overlayActorFilled(s, a)) mp->SetRelativeCoincidentTopologyPolygonOffsetParameters(0.0, u);
			}
			else {
				mp->SetRelativeCoincidentTopologyPolygonOffsetParameters(0.0, u);
			}
		}
	}
	refreshGridColorbar(s);                                // topmost grid may have changed -> retarget bar
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Move the element owning *stackPtr through the unified pile (op: 0=top, 1=bottom, 2=up, 3=down),
// then re-apply offsets. Works across grids AND vectors — that is what makes a lone fault's stack
// actions actually do something against the grid under it.
static void restackStack(Scene *s, int *stackPtr, int op) {
	std::vector<StackItem> it = gatherStackItems(s);
	const int n = (int)it.size();
	if (n < 2 || !stackPtr) return;
	std::vector<int> ord(n);
	for (int i = 0; i < n; ++i) ord[i] = i;
	std::stable_sort(ord.begin(), ord.end(), [&](int a, int b) { return *it[a].stack < *it[b].stack; });
	int pos = -1;
	for (int k = 0; k < n; ++k) if (it[ord[k]].stack == stackPtr) { pos = k; break; }
	if (pos < 0) return;
	const bool movingVec = it[ord[pos]].vec;
	int nRaster = 0;
	for (int k = 0; k < n; ++k) if (!it[ord[k]].vec) ++nRaster;
	int dest = (op == 0) ? n - 1 : (op == 1) ? 0 : (op == 2) ? std::min(pos + 1, n - 1) : std::max(pos - 1, 0);
	// The LAW (vectors always above every raster) clamps the move to the element's own class: a vector
	// slides only among the vectors (never down into the rasters), a raster only among the rasters (never
	// up past a vector). Without this clamp "Place at bottom" on a line would silently do nothing after
	// applyStacking re-sorted it back — clamping makes the menu action mean what it says.
	if (movingVec) dest = std::max(dest, nRaster);
	else           dest = std::min(dest, nRaster - 1);
	if (dest == pos) return;
	const int moved = ord[pos];
	ord.erase(ord.begin() + pos);
	ord.insert(ord.begin() + dest, moved);
	for (int k = 0; k < n; ++k) *it[ord[k]].stack = k;
	applyStacking(s);
}

// Back-compat aliases: grids and vectors now share ONE pile, so both entry points funnel here.
static void applyGridStacking(Scene *s) { applyStacking(s); }
static void restackGrid(Scene *s, int *stackPtr, int op) { restackStack(s, stackPtr, op); }

// Append the 4 grid-pile stacking actions to a grid row's menu, wired to *stackPtr. Enabled only when
// there are 2+ grids (base relief counts) to order against. Shared by the base surface + extra grids.
static void addGridStackActions(Scene *s, QMenu &m, int *stackPtr) {
	const int nGrids = (int)gatherStackItems(s).size();
	QMenu *stackMenu = m.addMenu("Stack order");
	QAction *aTop = stackMenu->addAction("Place on top");
	QAction *aBot = stackMenu->addAction("Place at bottom");
	QAction *aUp  = stackMenu->addAction("Bring forward");
	QAction *aDn  = stackMenu->addAction("Send backward");
	stackMenu->setEnabled(nGrids > 1);
	for (QAction *a : { aTop, aBot, aUp, aDn }) a->setEnabled(nGrids > 1);
	QObject::connect(aTop, &QAction::triggered, [s, stackPtr]() { restackGrid(s, stackPtr, 0); rebuildSceneObjects(s); });
	QObject::connect(aBot, &QAction::triggered, [s, stackPtr]() { restackGrid(s, stackPtr, 1); rebuildSceneObjects(s); });
	QObject::connect(aUp,  &QAction::triggered, [s, stackPtr]() { restackGrid(s, stackPtr, 2); rebuildSceneObjects(s); });
	QObject::connect(aDn,  &QAction::triggered, [s, stackPtr]() { restackGrid(s, stackPtr, 3); rebuildSceneObjects(s); });
}

// Remove the primary surface (grid or image), its colorbar, and its cube axes from the scene,
// leaving the window open and empty so a new file can be dropped in. Mirrors the self-cleaning
// prologue of buildSceneContent — same actors removed, same pointers nulled.
static void sceneRemoveSurface(Scene *s) {
	if (!s || !s->ren) return;
	// The Aquamoto control window is lifetime-tied to its nc cube surface: removing the surface destroys
	// the (otherwise un-killable) window too. Do it FIRST, before the surface actors go.
	if (g_aquamotoDestroy && g_aquamotoHasWindow && g_aquamotoHasWindow(s)) g_aquamotoDestroy(s);
	// Same as sceneRemoveExtraAt: the row and the live object behind it die together, or a later
	// lookup by kind hands back data the user already deleted. The primary is registered under its
	// own name (empty for an unnamed base surface).
	if (g_juliaForget)
		g_juliaForget(s, s->imageOnly ? "image" : "grid", s->surfName.c_str());
	s->baseDN = ImgDN{};                 // its pixel values (readout) go with it
	// LOD quad-tree observer + tile cache
	if (s->lodCmd && s->ren->GetActiveCamera())
		s->ren->GetActiveCamera()->RemoveObserver(s->lodCmd);
	s->lodCmd = nullptr; baseLodFree(s);   // the pyramid and its cached tiles, really released
	// Primary surface actors (tiled or single) + image drape
	if (s->surfGroup) s->ren->RemoveActor(s->surfGroup);
	if (s->surf)      s->ren->RemoveActor(s->surf);
	if (s->drape)     s->ren->RemoveActor(s->drape);
	s->surfGroup = nullptr; s->surf = nullptr; s->drape = nullptr; s->surfLut = nullptr;
	// The base raster's OWN axes go with it — box, ticks, numbers, titles, as one owned unit.
	axesDestroy(s, s->baseAxes);
	// Colorbar strip + tick lines + numeric labels
	if (s->bar)      s->ren->RemoveViewProp(s->bar);
	if (s->barTicks) s->ren->RemoveViewProp(s->barTicks);
	for (auto &ta : s->barLabels) if (ta) s->ren->RemoveViewProp(ta);
	s->bar = nullptr; s->barTicks = nullptr;
	s->barLabels.clear(); s->barValues.clear();
	// Profile line anchored to the old surface. It is a pile vector now, so it may be parked in the
	// depth-cleared overlay renderer — clear BOTH layers (setActorTopLayer's own contract).
	if (s->profLine) {
		s->ren->RemoveActor(s->profLine);
		if (s->axesRen) s->axesRen->RemoveActor(s->profLine);
		s->profLine = nullptr;
	}
	if (s->profMark) {
		s->ren->RemoveActor(s->profMark);
		if (s->axesRen) s->axesRen->RemoveActor(s->profMark);   // it rides its track's layer (trackMarkSync)
		s->profMark = nullptr; s->profMarkPD = nullptr;
	}
	// Full-res z data buffer + active-grid pointer
	s->gridZ.clear(); s->gnx = 0; s->gny = 0; s->gdx = 0.0; s->gdy = 0.0; s->actZ = nullptr;
	s->viewBoundsOverride = false;   // no content left to keep a derived variable's frame pinned to
	// Mark window as empty — a dropped file will promote into it
	s->emptyStart   = true;
	s->imageOnly    = false;
	s->gridAdopted  = false;
	s->fvSolid      = false;
	s->surfName.clear();
	// Hide the Shading dock when no other loaded grids remain
	{
		bool hasOtherGrid = false;
		for (const auto &ex : s->extras) if (!ex.isImage) { hasOtherGrid = true; break; }
		if (!hasOtherGrid && s->shadeDock) s->shadeDock->setVisible(false);
	}
	// The window's LAST raster may have just left: back to the ground state of a fresh empty launcher —
	// off any body, VE 1, no pinned frame, no gizmo (70_window.cpp, the same function every other
	// removal site calls). A no-op while any raster survives.
	sceneResetToGroundState(s);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// The grid that materialises "Nested rectangle N" can be (RE)FILLED by sampling a 2nd grid onto that
// RECTANGLE's nodes ("Transplant 2nd grid…"). Returns the rectangle's 1-based chain position, 0 when
// the name is not a nesting level's. Transplantability is an INTRINSIC property of the grid (encoded
// in its name, carried on G.title), NOT a per-window flag — so the option follows the grid wherever
// its row lives: as a dropped EXTRA grid (gridObjectMenu) or, after "Move to new window", as that
// window's BASE surface (surfaceObjectMenu). One predicate, one handler, offered identically.
//
// The FILE forms count as the same layer: "Create blank grid" makes the in-window "layer1", and
// running NSWING writes that level out as "layer1.grd" (nswing.jl `nest_paths`), which comes back as
// its own row when opened. Both ARE nesting level 1, so both keep the option — a filled layer1.grd
// must stay refillable, at a NEW SIZE if its rectangle has been resized since. "layer0" is the base
// bathymetry, not a rectangle, and correctly yields 0.
static int nestChainIndexOfGrid(const QString &nm) {
	static const QRegularExpression re("^layer([0-9]+)(?:\\.(?:grd|nc))?$", QRegularExpression::CaseInsensitiveOption);
	const QRegularExpressionMatch m = re.match(nm);
	return m.hasMatch() ? m.captured(1).toInt() : 0;
}

// Geometry of the "Nested grids" rectangle at 1-based chain position `idx`, AS IT IS RIGHT NOW —
// the rectangle is the authority on a nesting level's limits and cell size (nestReflow re-quantizes
// it on every drag/edit), so a refill asks it rather than trusting the grid's own, possibly stale,
// extent. False when there is no such rectangle or it has no cell size yet.
static bool nestRectGeom(Scene *s, int idx, double &x0, double &x1, double &y0, double &y1,
                         double &xi, double &yi) {
	if (idx <= 0) return false;
	int k = 0;
	for (auto &pg : s->polys) {
		if (pg.nestKind != 1) continue;
		if (++k != idx) continue;
		x0 = y0 = 1e300; x1 = y1 = -1e300;
		for (auto &v : pg.v) {
			x0 = std::min(x0, v[0]); x1 = std::max(x1, v[0]);
			y0 = std::min(y0, v[1]); y1 = std::max(y1, v[1]);
		}
		xi = pg.nestXi; yi = pg.nestYi;
		return (x1 > x0 && y1 > y0 && xi > 0 && yi > 0);
	}
	return false;
}

// Run the "Transplant 2nd grid…" fill on the nested blank grid named `nm`: pick an implant file and hand
// it to Julia (_on_nested_transplant), which samples it onto this grid's nodes. Works for the base
// surface and for an extra grid alike — Julia detects which and replaces in place / re-adds.
// A grid ALREADY IN THIS WINDOW can fill the nested layer — most often layer0, the bathymetry the
// nesting chain was drawn on, which is the whole point of a nested grid. So offer those first and
// keep the file picker for anything else. A candidate must be usable without asking the user to
// think: SAME coordinate kind (both lon/lat or both cartesian — mixing them would sample degrees
// onto metres) and a region that TOTALLY contains the nested grid, since a partial cover would
// leave part of the layer blank. Everything else in the window is simply not offered.
// A DEFORMATION grid is not bathymetry: "Okada z" (and "Okada z (model)") carry sea-floor
// displacement, which is nswing's SOURCE input, never a nesting level's depths. Recognised by the
// same name rule the NSWING dialog uses to FIND that source (populateFromScene, 70_window.cpp), so
// the two agree on what an Okada layer is.
static bool nestIsDeformation(const QString &n) { return n.startsWith("Okada z", Qt::CaseInsensitive); }

// A NESTED LEVEL is not a source for another nested level: layer1, layer2 … are themselves filled
// from a parent, at their own refined increment and covering only their own small window, so feeding
// one into the next just resamples an already-resampled grid. layer0 is the exception and the whole
// point — it is the parent bathymetry the chain was drawn on. Same name rule as the option itself
// (file forms included), so a level can never be offered to fill another one under its .grd name.
static bool nestIsInnerLayer(const QString &n) { return nestChainIndexOfGrid(n) > 0; }

static bool nestGridExtent(Scene *s, const QString &nm, double &x0, double &x1, double &y0,
                           double &y1, int &geog, int &nx, int &ny) {
	for (auto &ex : s->extras) {
		if (ex.isImage || ex.isMesh || ex.gridZ.empty() || QString::fromStdString(ex.name) != nm) continue;
		x0 = ex.gx0; x1 = ex.gx1; y0 = ex.gy0; y1 = ex.gy1; geog = ex.geog; nx = ex.gnx; ny = ex.gny;
		return true;
	}
	if (!s->gridZ.empty() && QString::fromStdString(s->surfName) == nm) {   // the base surface is a grid too
		x0 = s->gx0; x1 = s->gx1; y0 = s->gy0; y1 = s->gy1; geog = s->baseGeog; nx = s->gnx; ny = s->gny;
		return true;
	}
	return false;
}

// THE implant-source chooser of every "Transplant 2nd grid": the grids of this window that can serve
// (`cands`, by their Scene Objects labels) plus an "External file…" button; with no candidate it is
// straight the file picker. Returns a grid label or a file path, empty = cancelled. One dialog for one
// choice — the nesting-level fill and the Grid Tools / rectangle transplant both ask through it.
// Ask only when there is something to ask about: with no usable grid in the window this is the file
// picker, with no extra click in the way. When there IS, both routes are in plain sight — the grids to
// pick from, and an "External file…" BUTTON beside OK, never an entry buried at the bottom of the list
// where it reads as one more grid.
static QString chooseImplantSource(Scene *s, const QString &prompt, const QStringList &cands) {
	QString src;
	if (!cands.isEmpty()) {
		QDialog dlg(s->win);
		dlg.setWindowTitle("Transplant 2nd grid");
		auto *v = new QVBoxLayout(&dlg);
		v->addWidget(new QLabel(prompt, &dlg));
		auto *list = new QListWidget(&dlg);
		list->addItems(cands);
		list->setCurrentRow(0);
		v->addWidget(list);
		auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		QPushButton *bExt = bb->addButton("External file…", QDialogButtonBox::ActionRole);
		v->addWidget(bb);
		bool wantFile = false;
		QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		QObject::connect(list, &QListWidget::itemDoubleClicked, &dlg, [&dlg]() { dlg.accept(); });
		QObject::connect(bExt, &QPushButton::clicked, &dlg, [&dlg, &wantFile]() { wantFile = true; dlg.accept(); });
		if (dlg.exec() != QDialog::Accepted) return QString();
		if (!wantFile && list->currentItem()) src = list->currentItem()->text();
	}
	if (src.isEmpty()) {                                   // external file (picked, or the only option)
		const QString fn = QFileDialog::getOpenFileName(s->win, "Select grid to implant", prefStartDir(),
			"Grids (*.grd *.nc *.tif *.tiff *.img);;All files (*)");
		if (fn.isEmpty()) return QString();
		rememberStartDir(fn);
		src = fn;
	}
	return src;
}

static void runNestedTransplant(Scene *s, const QString &nm) {
	if (!g_juliaEval) return;

	// The nested layer being filled, and every in-window grid that could legitimately fill it. Listed
	// by its Scene Objects label and nothing else — that is the name the user already knows the layer
	// by, and the panel is right there if they want its extent.
	double tx0, tx1, ty0, ty1; int tgeog = s->baseGeog, tnx, tny;
	QStringList cands;
	bool haveT = nestGridExtent(s, nm, tx0, tx1, ty0, ty1, tgeog, tnx, tny);
	// THE TARGET IS THE RECTANGLE, not the grid standing on screen. A nesting level's limits and cell
	// size live on its "Nested rectangle N" polygon and change whenever it is dragged or edited
	// (nestReflow re-quantizes the whole chain), so a refill must be sampled onto the rectangle's
	// CURRENT nodes — that is what makes "refill with a different size" work at all. The grid's own
	// extent is only the fallback for a level whose rectangle is gone.
	double rx0, rx1, ry0, ry1, rxi, ryi;
	const bool haveRect = nestRectGeom(s, nestChainIndexOfGrid(nm), rx0, rx1, ry0, ry1, rxi, ryi);
	if (haveRect) {
		tx0 = rx0; tx1 = rx1; ty0 = ry0; ty1 = ry1;
		haveT = true;
	}
	if (haveT) {
		auto covers = [&](double x0, double x1, double y0, double y1) {
			const double eps = 1e-9;
			return x0 <= tx0 + eps && x1 >= tx1 - eps && y0 <= ty0 + eps && y1 >= ty1 - eps;
		};
		const QString base = QString::fromStdString(s->surfName);
		if (!s->gridZ.empty() && base != nm && !nestIsDeformation(base) && !nestIsInnerLayer(base) &&
		    s->baseGeog == tgeog &&
		    covers(s->gx0, s->gx1, s->gy0, s->gy1))
			cands << base;
		for (auto &ex : s->extras) {
			const QString en = QString::fromStdString(ex.name);
			if (ex.isImage || ex.isMesh || ex.gridZ.empty() || en == nm) continue;
			if (nestIsDeformation(en) || nestIsInnerLayer(en)) continue;
			if (ex.geog != tgeog || !covers(ex.gx0, ex.gx1, ex.gy0, ex.gy1)) continue;
			cands << en;
		}
	}

	const QString src = chooseImplantSource(s, QString("Fill '%1' from a grid in this window:").arg(nm), cands);
	if (src.isEmpty()) return;
	// ONE entry point either way: Julia resolves `src` as an in-window grid name first, else as a path.
	// The rectangle's geometry rides along when there is one: Julia builds the level at THAT size and
	// samples into it, so a resized rectangle refills at its new size instead of the old grid's.
	auto num = [](double v) { return QString::number(v, 'g', 15); };
	QString cmd = QString("InteractiveGMT._on_nested_transplant(Ptr{Cvoid}(UInt(%1)),raw\"%2\",raw\"%3\"")
		.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(nm).arg(src);
	if (haveRect)
		cmd += QString(",%1,%2,%3,%4,%5,%6").arg(num(rx0)).arg(num(rx1)).arg(num(ry0)).arg(num(ry1))
		                                    .arg(num(rxi)).arg(num(ryi));
	cmd += ")";
	std::vector<char> buf(1 << 12);
	int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
}

// Grid Tools > "Transplant 2nd grid" and a rectangle's "Transplant 2nd grid…": implant into the ACTIVE
// grid (the one the window is showing — every grid tool takes it). The window's OTHER grids whose
// bounding box intersects the active grid's are offered first, beside "External file…"; with none of
// them it is straight the file picker (chooseImplantSource). Same coordinate kind only: a lon/lat box
// and a metre box cannot be compared, let alone implanted into one another. `res` 1 = keep host
// resolution, 0 = adopt the implant's; `rect` = "W/E/S/N" clip of the rectangle path, "" otherwise.
static QStringList transplantCandidates(Scene *s) {
	const QString act = QString::fromStdString(activeGridName(s));   // "" = the base surface
	double tx0 = s->gx0, tx1 = s->gx1, ty0 = s->gy0, ty1 = s->gy1; int tgeog = s->baseGeog, tnx, tny;
	const bool haveT = act.isEmpty() ? !s->gridZ.empty()
	                                 : nestGridExtent(s, act, tx0, tx1, ty0, ty1, tgeog, tnx, tny);
	QStringList cands;
	if (haveT) {
		auto meets = [&](double x0, double x1, double y0, double y1) {
			return x0 < tx1 && x1 > tx0 && y0 < ty1 && y1 > ty0;
		};
		// The base is the host when the active name is empty OR is the base's own label — never its own source.
		const bool baseIsActive = act.isEmpty() || act == QString::fromStdString(s->surfName);
		if (!baseIsActive && !s->gridZ.empty() && s->baseGeog == tgeog && meets(s->gx0, s->gx1, s->gy0, s->gy1))
			cands << QString::fromStdString(s->surfName);
		for (auto &ex : s->extras) {
			const QString en = QString::fromStdString(ex.name);
			if (ex.isImage || ex.isMesh || ex.gridZ.empty() || en == act) continue;
			if (ex.geog != tgeog || !meets(ex.gx0, ex.gx1, ex.gy0, ex.gy1)) continue;
			cands << en;
		}
	}
	return cands;
}

static void runTransplant(Scene *s, int res, const QString &rect) {
	if (!g_juliaEval) return;
	const QString act  = QString::fromStdString(activeGridName(s));   // "" = the base surface
	const QString host = act.isEmpty() ? QString::fromStdString(s->surfName) : act;
	const QString src  = chooseImplantSource(s, QString("Implant into '%1' a grid from this window:").arg(host),
	                                         transplantCandidates(s));
	if (src.isEmpty()) return;
	// Julia resolves `src` as a window grid name first, else as a file path (_on_transplant).
	const QString cmd = QString("InteractiveGMT._on_transplant(Ptr{Cvoid}(UInt(%1)),raw\"%2\",%3,\"%4\",raw\"%5\")")
		.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(src).arg(res).arg(rect).arg(act);
	std::vector<char> buf(1 << 12);
	int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));   // Julia threw -> Errors tab
}

// Run grdinfo on the named grid (Julia InteractiveGMT._info_text_named, info.jl) and show the report
// in the same read-only popup the toolbar 'i' button uses. Shared by the base-surface and extra-grid
// handle menus — one grdinfo entry point, not a per-menu reimplementation.
static void runGridInfo(Scene *s, const QString &nm) {
	if (!g_juliaEval) { if (s->win) s->win->statusBar()->showMessage("Info: Julia eval not registered", 3000); return; }
	const QString cmd = QString("InteractiveGMT._info_text_named(Ptr{Cvoid}(UInt(%1)),raw\"%2\",\"grdinfo\")")
		.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(nm);
	std::vector<char> buf(1 << 16);
	int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	QString txt = QString::fromUtf8(buf.data(), n < 0 ? -n : n);
	showInfoText(s->win, "Info — grdinfo — " + nm, txt);
}

// "Volume slices…" on a cube's handle: the cube's three slice planes, as a volume layer of its own
// (Julia InteractiveGMT._on_cube_volume, volume.jl, which reports its own errors). Shared by the
// base-surface and extra-grid handle menus.
static void runCubeVolume(Scene *s, const QString &nm) {
	if (!g_juliaEval) return;
	const QString cmd = QString("InteractiveGMT._on_cube_volume(Ptr{Cvoid}(UInt(%1)),raw\"%2\")")
		.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(nm);
	std::vector<char> buf(1 << 12);
	int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));   // Julia threw -> Errors tab
}

// Properties menu for the BASE relief surface row: Save, grid-pile stacking, and Remove.
static void surfaceObjectMenu(Scene *s, const QPoint &gp) {
	const QString nm = s->surfName.empty() ? QString("Surface") : QString::fromStdString(s->surfName);
	QMenu m(s->widget);
	QAction *aSave = m.addAction("Save grid…");
	QAction *aInfo = m.addAction("Info (grdinfo)…");
	QAction *aMove = m.addAction("Move to new window");      // re-open this grid in a fresh iGMT window, then drop it here
	QAction *aTransplant = nullptr;                          // present iff this base grid is a nesting level (moved here)
	if (g_juliaEval && nestChainIndexOfGrid(nm) > 0)
		aTransplant = m.addAction("Transplant 2nd grid…");
	QAction *aCube = nullptr;                                // present iff this base grid is a 3-D cube variable
	if (s->cubeNLayers > 1 && g_juliaCubeSlider)
		aCube = m.addAction("Cube layers…");
	QAction *aVol = (s->cubeNLayers > 1 && g_juliaEval) ? m.addAction("Volume slices…") : nullptr;
	QAction *aMovie = s->cubeNLayers > 1 ? m.addAction("Make movie…") : nullptr;
	QAction *aAqua = nullptr;                                // present iff this surface is an Aquamoto layer
	if (g_aquamotoReopen && g_aquamotoHasWindow && g_aquamotoHasWindow(s))
		aAqua = m.addAction("Aquamoto viewer…");             // re-show the hidden Aquamoto control window
	m.addSeparator();
	// The base grid's picture out to PhotoCraft; back, it is draped on this grid (the only one a
	// picture can be draped on -- imageRebuildActor drapes onto the base's nodes).
	const PhotoCraftActs pc = photoCraftItems(m);
	addGridStackActions(s, m, &s->surfStack);
	m.addSeparator();
	QAction *aRem = m.addAction("Remove");                   // removes surface + colorbar + axes; window stays open
	QAction *c = m.exec(gp);
	if (!c) return;
	if (photoCraftChosen(c, pc, s, "grid", nm)) return;
	if (c == aSave) { saveObjectDialog(s, "grid", nm); return; }
	if (c == aInfo) { runGridInfo(s, nm); return; }
	if (aTransplant && c == aTransplant) { runNestedTransplant(s, nm); return; }
	if (aCube && c == aCube) { g_juliaCubeSlider(s, nm.toUtf8().constData()); return; }
	if (aVol && c == aVol) { runCubeVolume(s, nm); return; }
	if (aMovie && c == aMovie) { openMakeMovie(s); return; }
	if (aAqua && c == aAqua) { g_aquamotoReopen(s); return; }
	if (c == aMove) { if (moveObjectToNewWindow(s, "grid", nm)) sceneRemoveSurface(s); return; }
	if (c == aRem) sceneRemoveSurface(s);
}

// Remove the WHOLE Aquamoto file group: every variable nested under the master row, then the base.
// A group's Remove takes every child (SACRED_LAW.md). Through the same per-element removals the
// children's own rows use — back to front, since sceneRemoveExtraAt erases from s->extras.
static void aquaRemoveFileGroup(Scene *s) {
	if (!s) return;
	// ONLY THIS FILE'S OWN. An extra dropped in from anywhere else is not a child of this group.
	const std::string file = s->surfName;
	for (size_t i = s->extras.size(); i-- > 0; )
		if (!file.empty() && s->extras[i].owner == file) sceneRemoveExtraAt(s, i);
	sceneRemoveSurface(s);      // last: also destroys the Aquamoto control window
}

// The master row's own menu: what means something for the FILE. Save / grdinfo / Move / stacking stay
// on the z variable's group inside, where they describe what they act on.
static void aquaFileObjectMenu(Scene *s, const QPoint &gp) {
	if (!s) return;
	QMenu m(s->widget);
	QAction *aAqua = nullptr;
	if (g_aquamotoReopen && g_aquamotoHasWindow && g_aquamotoHasWindow(s))
		aAqua = m.addAction("Aquamoto viewer…");          // re-show the hidden Aquamoto control window
	if (aAqua) m.addSeparator();
	// "Remove" — the SAME word every other Scene Objects handle carries. A master row's Remove takes
	// its whole group by definition (SACRED_LAW.md group law), so it needs no invented wording of its
	// own to say so.
	QAction *aRem = m.addAction("Remove");
	QAction *c = m.exec(gp);
	if (!c) return;
	if (aAqua && c == aAqua) { g_aquamotoReopen(s); return; }
	if (c == aRem) aquaRemoveFileGroup(s);
}

// Properties menu for a dropped GRID surface (its Scene Objects row). EVERY added element must carry
// a handle menu — for a grid that is: save it to disk, stack it in the grid pile, or delete it.
// Reached by a left- OR right-click on the row label.
// Put a dropped grid on the base's vertical scale, or back on its own (ExtraObj::zShareBase). One
// function for the menu item and the host export; applyVE re-scales exactly as a VE change does.
static void extraSetZShare(Scene *s, size_t idx, bool on) {
	if (!s || idx >= s->extras.size()) return;
	s->extras[idx].zShareBase = on;
	applyVE(s);
	applyVectorStacking(s);          // the pile's depth bias follows the flag (gatherStackItems)
}

static void gridObjectMenu(Scene *s, vtkProp3D *actor, const QPoint &g) {
	int idx = extraIndexOfActor(s, actor);
	if (idx < 0) return;
	const QString nm = QString::fromStdString(s->extras[idx].name);
	QMenu m(s->widget);
	// Same quantity as the window's base relief (a basement under its topography): draw it on the
	// base's vertical scale. Offered only when there IS a base relief to share with.
	QAction *aShare = nullptr;
	if (s->surf && !s->emptyStart && !s->gridZ.empty()) {
		const QString base = s->surfName.empty() ? QString("the base grid") : QString::fromStdString(s->surfName);
		aShare = m.addAction("Same vertical scale as " + base);
		aShare->setCheckable(true);
		aShare->setChecked(s->extras[idx].zShareBase);
		aShare->setToolTip("For the same quantity as the base (e.g. two elevations in metres): one vertical scale for both");
		m.addSeparator();
	}
	QAction *aSave  = m.addAction("Save grid…");
	QAction *aInfo  = m.addAction("Info (grdinfo)…");
	QAction *aMove  = m.addAction("Move to new window"); // re-open this grid in a fresh iGMT window, then drop it here
	// A nesting level's grid ("layer1" hollow from the Nested-grids tool, or the "layer1.grd" NSWING
	// wrote for it) can be filled or REfilled: implant a 2nd grid, sampled onto the RECTANGLE's current
	// nodes. Julia removes this grid + re-adds the filled one under the same name (gmtvtk_remove_grid_h
	// + _add_grid_to_scene), at the rectangle's size — which may differ from the one on screen.
	QAction *aTransplant = nullptr;
	if (g_juliaEval && nestChainIndexOfGrid(nm) > 0)
		aTransplant = m.addAction("Transplant 2nd grid…");
	QAction *aCube = nullptr;                             // present iff this extra grid is a 3-D cube variable
	if (s->extras[idx].cubeLayers > 1 && g_juliaCubeSlider)
		aCube = m.addAction("Cube layers…");
	QAction *aVol = (s->extras[idx].cubeLayers > 1 && g_juliaEval) ? m.addAction("Volume slices…") : nullptr;
	QAction *aMovie = s->extras[idx].cubeLayers > 1 ? m.addAction("Make movie…") : nullptr;
	m.addSeparator();
	addGridStackActions(s, m, &s->extras[idx].gstack);   // grid-pile draw order (base relief + grids)
	m.addSeparator();
	QAction *aDel   = m.addAction("Remove");
	QAction *c = m.exec(g);
	if (!c) return;
	if (aShare && c == aShare) { extraSetZShare(s, (size_t)idx, aShare->isChecked()); return; }
	if (c == aSave) { saveObjectDialog(s, "grid", nm); return; }
	if (c == aInfo) { runGridInfo(s, nm); return; }
	if (aTransplant && c == aTransplant) { runNestedTransplant(s, nm); return; }  // fill blank nested grid
	if (aCube && c == aCube) { g_juliaCubeSlider(s, nm.toUtf8().constData()); return; }
	if (aVol && c == aVol) { runCubeVolume(s, nm); return; }
	if (aMovie && c == aMovie) { openMakeMovie(s); return; }
	if (c == aMove || c == aDel) {
		// Move = open this grid in a new window, then delete it from here; a failed move keeps it.
		if (c == aMove && !moveObjectToNewWindow(s, "grid", nm)) return;
		sceneRemoveExtraAt(s, (size_t)idx);
	}
}

// Properties menu of a MESH layer (a GMTfv solid, a VTK surface, an mbmesh reconstruction), the base of a window or
// an extra: it is triangles, so none of a grid's entries (grid formats, grdinfo, the grid pile) apply to it.
static void meshObjectMenu(Scene *s, const QString &nm, const std::function<void()> &remove, const QPoint &g) {
	QMenu m(s->widget);
	QAction *aSave = m.addAction("Save mesh…");
	m.addSeparator();
	QAction *aDel = m.addAction("Remove");
	QAction *c = m.exec(g);
	if (c == aSave) { saveObjectDialog(s, "mesh", nm); return; }
	if (c == aDel) remove();
}
static void volumeSlicesOpen(Scene *s, ExtraObj &ex);                      // 88_volume.cpp

// The GMT.jl plot script of the vertical slice `axis` (0 longitude / x, 1 latitude / y) of the volume `nm`, where
// the slices dialog has it, shown in THIS window's "Plot with GMT.jl" editor (Julia
// InteractiveGMT._on_volume_section_script, volume.jl, which reports its own errors). The slices dialog's polar
// buttons call this from their right-click menu.
static void volumeSectionScript(Scene *s, const QString &nm, int axis, double kr) {
	if (!g_juliaEval) return;
	// `kr`: the polar panel's radial scale ("thickness"), which the script reproduces as its own KR knob.
	const QString cmd = QString("InteractiveGMT._on_volume_section_script(Ptr{Cvoid}(UInt(%1)),raw\"%2\",%3,%4)")
		.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(nm).arg(axis).arg(kr, 0, 'g', 6);
	std::vector<char> buf(1 << 12);
	const int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
	if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
}

// A VOLUME's handle menu: its slices dialog, Save and Remove. (The polar sections are the slices dialog's own
// buttons, on its Longitude and Latitude rows.)
static void volumeObjectMenu(Scene *s, size_t idx, const QPoint &g) {
	const ExtraObj &ex = s->extras[idx];
	const QString nm = QString::fromStdString(ex.name);
	QMenu m(s->widget);
	QAction *aDlg = m.addAction("Volume slices…");
	m.addSeparator();
	QAction *aSave = m.addAction("Save mesh…");
	QAction *aDel = m.addAction("Remove");
	QAction *c = m.exec(g);
	if (!c) return;
	if (c == aDlg) { volumeSlicesOpen(s, s->extras[idx]); return; }
	if (c == aSave) { saveObjectDialog(s, "mesh", nm); return; }
	if (c == aDel) sceneRemoveExtraAt(s, idx);
}
static void extraMeshObjectMenu(Scene *s, vtkProp3D *actor, const QPoint &g) {
	const int idx = extraIndexOfActor(s, actor);
	if (idx < 0) return;
	if (s->extras[idx].vol) { volumeObjectMenu(s, (size_t)idx, g); return; }
	meshObjectMenu(s, QString::fromStdString(s->extras[idx].name),
	               [s, actor]() { const int i = extraIndexOfActor(s, actor); if (i >= 0) sceneRemoveExtraAt(s, (size_t)i); }, g);
}
static void baseMeshObjectMenu(Scene *s, const QPoint &g) {
	const QString nm = s->surfName.empty() ? QString("Surface") : QString::fromStdString(s->surfName);
	meshObjectMenu(s, nm, [s]() { sceneRemoveSurface(s); }, g);
}

// Focal-mechanism GROUP properties: compression / dilatation / outline colour + outline width,
// plus the per-event date label (off/on, font/size/colour/bold/italic). EVERY control applies
// IMMEDIATELY (user requirement, 2026-07-04) — there is no Apply/OK gate here, unlike this
// codebase's usual "only the action button executes" dialogs (measure/NSWING/etc, where a text
// field mid-edit is meaningless). A colour/width/font pick IS already a complete, meaningful value
// the moment it's chosen, so each control's own change signal fires the SAME commit routine used
// to round-trip through g_juliaMecaProps (remove the old batch, re-plot from the cached ORIGINAL
// catalog params with the new overrides merged in) — closing the dialog (OK or Cancel/X, both wired
// to just close) never "loses" anything since it already happened live.
static void mecaGroupPropsDialog(Scene *s, const QString &groupName, const QPoint & /*gp*/) {
	const std::string gname = groupName.toStdString();
	MecaGroupProps *gp = nullptr;
	for (auto &g : s->mecaGroups) if (g.name == gname) { gp = &g; break; }
	if (!gp) { s->mecaGroups.push_back(MecaGroupProps{}); gp = &s->mecaGroups.back(); gp->name = gname; }
	if (gp->propsDlg) {                        // already open -> bring it to front, don't stack a duplicate
		gp->propsDlg->raise();
		gp->propsDlg->activateWindow();
		return;
	}
	MecaGroupProps cur = *gp;

	QDialog *dlg = new QDialog(s->widget);
	gp->propsDlg = dlg;
	dlg->setAttribute(Qt::WA_DeleteOnClose);
	dlg->setWindowTitle("Focal mechanisms — properties");
	QVBoxLayout *lay = new QVBoxLayout(dlg);

	// commit() (assigned further down, once every widget exists) is called from every control's
	// change signal. The dialog is now NON-MODAL (dlg->show(), not exec()) so this function returns
	// immediately — any lambda referencing local stack variables by reference would dangle the
	// instant that happens. Hold `commit` in a heap object via shared_ptr so every connect() lambda
	// (each capturing the shared_ptr BY VALUE, refcounted) keeps it alive for exactly as long as the
	// widgets/connections themselves live, which is exactly the dialog's own lifetime.
	auto commit = std::make_shared<std::function<void()>>();
	auto colorRow = [&](const QString &label, const double rgb[3], const QString &dialogTitle) {
		QHBoxLayout *h = new QHBoxLayout();
		h->addWidget(new QLabel(label, dlg));
		QPushButton *btn = new QPushButton(dlg);
		btn->setFixedWidth(60);
		auto paint = [btn](double r, double g, double b) {
			btn->setProperty("r", r); btn->setProperty("g", g); btn->setProperty("b", b);
			btn->setStyleSheet(QString("background-color: %1;").arg(QColor::fromRgbF(r, g, b).name()));
		};
		paint(rgb[0], rgb[1], rgb[2]);
		QObject::connect(btn, &QPushButton::clicked, [btn, paint, dialogTitle, commit]() {
			QColor init = QColor::fromRgbF(btn->property("r").toDouble(), btn->property("g").toDouble(), btn->property("b").toDouble());
			QColor picked = QColorDialog::getColor(init, btn, dialogTitle);
			if (picked.isValid()) { paint(picked.redF(), picked.greenF(), picked.blueF()); if (*commit) (*commit)(); }
		});
		h->addWidget(btn);
		lay->addLayout(h);
		return btn;
	};
	QPushButton *compBtn  = colorRow("Compression colour:", cur.compColor, "Choose compression colour");
	QPushButton *dilatBtn = colorRow("Dilatation colour:",  cur.dilatColor, "Choose dilatation colour");
	QPushButton *rimBtn   = colorRow("Outline colour:",     cur.rimColor, "Choose outline colour");

	QHBoxLayout *hw = new QHBoxLayout();
	hw->addWidget(new QLabel("Outline width:", dlg));
	QDoubleSpinBox *rimSpin = new QDoubleSpinBox(dlg);
	rimSpin->setRange(0.0, 10.0);  rimSpin->setSingleStep(0.1);  rimSpin->setSuffix(" %");
	rimSpin->setValue(cur.rimWidthPct);
	hw->addWidget(rimSpin);
	lay->addLayout(hw);

	// Per-event date label — OFF by default (matches the import dialog's chkPlotEventDate default).
	// Font row only makes sense once the checkbox is on, so it's enabled/disabled alongside it.
	QCheckBox *dateChk = new QCheckBox("Plot event date", dlg);
	dateChk->setChecked(cur.plotDate);
	lay->addWidget(dateChk);

	QWidget *fontRow = new QWidget(dlg);
	QHBoxLayout *hf = new QHBoxLayout(fontRow);
	hf->setContentsMargins(0, 0, 0, 0);
	hf->addWidget(new QLabel("Date font:", fontRow));
	QComboBox *dateFontCombo = new QComboBox(fontRow);
	dateFontCombo->addItems({ "Arial", "Courier", "Times" });   // textApplyProps' supported font families
	dateFontCombo->setCurrentText(QString::fromStdString(cur.dateFont));
	hf->addWidget(dateFontCombo);
	QSpinBox *dateSizeSpin = new QSpinBox(fontRow);
	dateSizeSpin->setRange(4, 300);  dateSizeSpin->setValue(cur.dateFontSize);
	hf->addWidget(dateSizeSpin);
	QCheckBox *dateBoldChk = new QCheckBox("Bold", fontRow);     dateBoldChk->setChecked(cur.dateBold);
	QCheckBox *dateItalChk = new QCheckBox("Italic", fontRow);  dateItalChk->setChecked(cur.dateItalic);
	hf->addWidget(dateBoldChk);
	hf->addWidget(dateItalChk);
	QPushButton *dateColorBtn = new QPushButton(fontRow);
	dateColorBtn->setFixedWidth(60);
	auto paintDateColor = [dateColorBtn](double r, double g, double b) {
		dateColorBtn->setProperty("r", r); dateColorBtn->setProperty("g", g); dateColorBtn->setProperty("b", b);
		dateColorBtn->setStyleSheet(QString("background-color: %1;").arg(QColor::fromRgbF(r, g, b).name()));
	};
	paintDateColor(cur.dateColor[0], cur.dateColor[1], cur.dateColor[2]);
	QObject::connect(dateColorBtn, &QPushButton::clicked, [dateColorBtn, paintDateColor, commit]() {
		QColor init = QColor::fromRgbF(dateColorBtn->property("r").toDouble(), dateColorBtn->property("g").toDouble(), dateColorBtn->property("b").toDouble());
		QColor picked = QColorDialog::getColor(init, dateColorBtn, "Choose date colour");
		if (picked.isValid()) { paintDateColor(picked.redF(), picked.greenF(), picked.blueF()); if (*commit) (*commit)(); }
	});
	hf->addWidget(dateColorBtn);
	lay->addWidget(fontRow);
	fontRow->setEnabled(dateChk->isChecked());
	QObject::connect(dateChk, &QCheckBox::toggled, fontRow, &QWidget::setEnabled);

	// Placeholder — NOT wired to commit()/g_juliaMecaProps, no MecaGroupProps field: purely a
	// locked stub until repel is actually implemented (planned: GMT.jl's textrepel.jl or a
	// variant of its algorithm, to spread overlapping beachballs apart).
	QCheckBox *repelChk = new QCheckBox("Repel", dlg);
	repelChk->setToolTip("Repel the beachballs such that they do not overlap");
	repelChk->setEnabled(false);
	lay->addWidget(repelChk);

	// Single "Close" button — Qt maps it to the box's rejected() signal; nothing to Apply/Cancel
	// anymore since every control already committed live, so it just closes the (WA_DeleteOnClose) dialog.
	QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
	QObject::connect(bb, &QDialogButtonBox::rejected, dlg, &QDialog::close);
	lay->addWidget(bb);

	// The commit routine: read every widget's CURRENT value, update the s->mecaGroups cache, and
	// round-trip through g_juliaMecaProps — this is what USED to run only after `dlg.exec()`
	// accepted; now every control's own change signal calls it directly, so the 3-D view updates
	// as each value is picked instead of waiting for a button that no longer exists.
	*commit = [=]() {
		double cc[3] = { compBtn->property("r").toDouble(),  compBtn->property("g").toDouble(),  compBtn->property("b").toDouble() };
		double dc[3] = { dilatBtn->property("r").toDouble(), dilatBtn->property("g").toDouble(), dilatBtn->property("b").toDouble() };
		double rc[3] = { rimBtn->property("r").toDouble(),   rimBtn->property("g").toDouble(),   rimBtn->property("b").toDouble() };
		const double rimPct = rimSpin->value();
		const bool plotDate = dateChk->isChecked();
		const std::string dateFont = dateFontCombo->currentText().toStdString();
		const int dateFontSize = dateSizeSpin->value();
		double dtc[3] = { dateColorBtn->property("r").toDouble(), dateColorBtn->property("g").toDouble(), dateColorBtn->property("b").toDouble() };
		const bool dateBold = dateBoldChk->isChecked();
		const bool dateItalic = dateItalChk->isChecked();

		auto fillProps = [&](MecaGroupProps &g) {
			g.compColor[0]=cc[0]; g.compColor[1]=cc[1]; g.compColor[2]=cc[2];
			g.dilatColor[0]=dc[0]; g.dilatColor[1]=dc[1]; g.dilatColor[2]=dc[2];
			g.rimColor[0]=rc[0]; g.rimColor[1]=rc[1]; g.rimColor[2]=rc[2];
			g.rimWidthPct = rimPct;
			g.plotDate = plotDate;
			g.dateFont = dateFont;
			g.dateFontSize = dateFontSize;
			g.dateColor[0]=dtc[0]; g.dateColor[1]=dtc[1]; g.dateColor[2]=dtc[2];
			g.dateBold = dateBold;
			g.dateItalic = dateItalic;
		};
		bool found = false;
		for (auto &g : s->mecaGroups) if (g.name == gname) { fillProps(g); found = true; break; }
		if (!found) {
			MecaGroupProps g; g.name = gname;
			fillProps(g);
			s->mecaGroups.push_back(g);
		}

		if (!g_juliaMecaProps) { sceneLogError(s, "Focal mechanisms: properties callback not registered"); return; }
		char buf[512];
		std::snprintf(buf, sizeof(buf),
		              "compcolor=%d/%d/%d\ndilatcolor=%d/%d/%d\nrimcolor=%d/%d/%d\nrimwidth=%.5f\n"
		              "plotdate=%d\ndatefont=%s\ndatefontsize=%d\ndatecolor=%d/%d/%d\ndatebold=%d\ndateitalic=%d",
		              (int)(cc[0]*255.0+0.5), (int)(cc[1]*255.0+0.5), (int)(cc[2]*255.0+0.5),
		              (int)(dc[0]*255.0+0.5), (int)(dc[1]*255.0+0.5), (int)(dc[2]*255.0+0.5),
		              (int)(rc[0]*255.0+0.5), (int)(rc[1]*255.0+0.5), (int)(rc[2]*255.0+0.5),
		              rimPct / 100.0,
		              plotDate ? 1 : 0, dateFont.c_str(), dateFontSize,
		              (int)(dtc[0]*255.0+0.5), (int)(dtc[1]*255.0+0.5), (int)(dtc[2]*255.0+0.5),
		              dateBold ? 1 : 0, dateItalic ? 1 : 0);
		g_juliaMecaProps(s, gname.c_str(), buf);
	};

	// Colour buttons (compBtn/dilatBtn/rimBtn via colorRow, dateColorBtn above) are already wired to
	// commit() at construction. Wire the remaining controls the same way — QColorDialog::getColor is
	// itself a blocking modal (fires once on its own OK, never mid-drag), so none of this can spam
	// the round-trip faster than the user actually picks a new value.
	QObject::connect(rimSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [commit](double) { if (*commit) (*commit)(); });
	QObject::connect(dateChk, &QCheckBox::toggled, [commit](bool) { if (*commit) (*commit)(); });
	QObject::connect(dateFontCombo, &QComboBox::currentTextChanged, [commit](const QString &) { if (*commit) (*commit)(); });
	QObject::connect(dateSizeSpin, QOverload<int>::of(&QSpinBox::valueChanged), [commit](int) { if (*commit) (*commit)(); });
	QObject::connect(dateBoldChk, &QCheckBox::toggled, [commit](bool) { if (*commit) (*commit)(); });
	QObject::connect(dateItalChk, &QCheckBox::toggled, [commit](bool) { if (*commit) (*commit)(); });

	dlg->show();   // non-modal: the 3-D view stays interactive while values are picked live
}

// ================================================================================================
//  THE group deletion — sceneDeleteGroup
//
//  A group in Scene Objects is a top row plus its children, and deleting the top row deletes EVERY
//  child with it. There is exactly ONE function that does that, for every group that exists today
//  and every group added later. A caller says only WHAT its children ARE — a list, case by case,
//  since only the caller knows what it built. Unmaking each KIND of child lives here, once, and
//  nowhere else (SACRED_LAW.md: same operation, same function).
//
//  Before this there was a delete function per kind — overlayDeleteGroup, deleteMecaGroup,
//  deleteSlipGroup, a private one for text batches — and they drifted exactly as the law predicts:
//  each knew about the children IT remembered. "Show point labels" called the OVERLAY group deleter
//  on a batch of TEXT; deleting an overlay left the labels it owned standing with a handle of their
//  own; removing a label batch left behind the symbol layer its own menu had made. Every one of
//  those was a child some other deleter did not know about.
//
//  Adding a new group later means listing its children at the call site, never writing a new
//  deleter. Adding a new KIND of child means one case here, and every existing group can hold one.
// ================================================================================================
struct GroupChild {
	enum Kind {
		Overlays,      // every overlay tagged `tag` (or the single one at `actor`)
		TextBatch,     // every TextLabel tagged `tag` (gmtvtk_add_texts_h groupName)
		SymbolLayer,   // the symbol layer named `tag`
		Polygons       // every Polygon tagged `tag` (slip patches, focal-mechanism batches)
	};
	Kind         kind;
	std::string  tag;
	vtkActor    *actor = nullptr;
	GroupChild(Kind k, const std::string &t) : kind(k), tag(t) {}
	GroupChild(Kind k, vtkActor *a)          : kind(k), actor(a) {}
};

static void sceneDeleteGroup(Scene *s, const std::vector<GroupChild> &children) {
	if (!s || children.empty()) return;
	for (const GroupChild &c : children) {
		if (c.tag.empty() && !c.actor) continue;
		switch (c.kind) {
		case GroupChild::Overlays:
			for (int i = (int)s->overlays.size(); i-- > 0; ) {
				// A TAG names an element the same way for every kind: its GROUP if it is in one, its OWN
				// NAME if it is not. This branch used to test the group name alone, while the SymbolLayer
				// branch below tested the element name — so a master's Remove took the symbol layers of a
				// plot and left its ungrouped overlays standing (a satellite's track outliving its body).
				// One identity rule, all kinds (SACRED_LAW.md); it is also what gmtvtk_remove_overlay_named_h
				// already means by a name.
				const bool hit = c.actor ? (s->overlays[i].actor.Get() == c.actor)
				                         : (s->overlays[i].groupName == c.tag || s->overlays[i].name == c.tag);
				if (!hit) continue;
				if (s->ren     && s->overlays[i].actor) s->ren->RemoveActor(s->overlays[i].actor);
				if (s->axesRen && s->overlays[i].actor) s->axesRen->RemoveActor(s->overlays[i].actor);
				s->overlays.erase(s->overlays.begin() + i);
				// Scene::ovEdit is an INDEX into this vector: drop it if its target just died, shift
				// it if the erase moved it, or vertex handles land on some other line.
				if (s->ovEdit == i)     { s->ovEdit = -1; s->ovEditSeg = -1;
				                          if (s->polyHandles) s->polyHandles->SetVisibility(0); }
				else if (s->ovEdit > i)   --s->ovEdit;
			}
			break;
		case GroupChild::TextBatch:
			for (size_t i = s->texts.size(); i-- > 0; ) {
				if (s->texts[i].groupName != c.tag) continue;
				if (s->texts[i].actor) {
					if (s->axesRen) s->axesRen->RemoveActor(s->texts[i].actor);
					if (s->ren)     s->ren->RemoveActor(s->texts[i].actor);
				}
				s->texts.erase(s->texts.begin() + i);
			}
			s->textDrag = -1;                       // that index just moved under us
			// An overlay that PLOTTED this batch ("Show point labels") keeps a checkable entry
			// pointing at it; leave it ticked and it would try to delete a batch that is gone.
			for (auto &ov : s->overlays)
				if (ov.labelsGroup == c.tag) { ov.labelsShown = false; ov.labelsGroup.clear(); }
			break;
		case GroupChild::SymbolLayer:
			for (size_t i = s->symbols.size(); i-- > 0; ) {
				const bool hit = c.actor ? (s->symbols[i].actor.Get() == c.actor)
				                         : (s->symbols[i].name == c.tag);
				if (!hit) continue;
				if (s->symbols[i].actor && s->ren) s->ren->RemoveActor(s->symbols[i].actor);
				if (s->symArmed == (int)i) s->symArmed = -1;
				s->symbols.erase(s->symbols.begin() + i);
			}
			break;
		case GroupChild::Polygons:
			deleteSlipGroup(s, QString::fromStdString(c.tag));   // erases every Polygon with this tag
			break;
		}
	}
	applyVectorStacking(s);
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// A batch of text labels and what it owns, expressed as its child list. Not a second deleter: it
// only NAMES the children (the labels, plus the "(points)" symbol layer its menu may have made) and
// hands them to the one above.
static void textBatchDelete(Scene *s, const std::string &gn) {
	if (!s || gn.empty()) return;
	sceneDeleteGroup(s, { GroupChild(GroupChild::TextBatch,   gn),
	                      GroupChild(GroupChild::SymbolLayer, gn + " (points)") });
}

// ── A MASTER HANDLE OVER GRIDS ── A tool that delivers MANY grids from one run (the HLS time series:
// one index grid per date) declares each under ONE master (gmtvtk_set_grid_group_h). Each grid keeps
// its own ordinary group, built by the same builder as always and only PARENTED to the master
// (rebuildSceneObjects); the master adds what only a set of grids has: one colour palette for them
// all, and one Remove that takes them all. Members are found BY NAME through Scene::groupMaster, the
// same child -> master map every other master reads — never by position.
struct GridGroupMember { int tag; double zmin, zmax; };   // tag -1 = the window's base relief

static std::string gridGroupMasterOf(Scene *s, const std::string &nm) {
	auto it = s->groupMaster.find(nm);
	return (it == s->groupMaster.end()) ? std::string() : it->second;
}

static std::vector<GridGroupMember> gridGroupMembers(Scene *s, const std::string &m) {
	std::vector<GridGroupMember> out;
	if (!s || m.empty()) return out;
	if (!s->imageOnly && !s->surfCloud && !s->emptyStart && surfProp(s) && gridGroupMasterOf(s, s->surfName) == m)
		out.push_back({ -1, s->zmin, s->zmax });
	for (const auto &ex : s->extras)
		if (!ex.isImage && !ex.isMesh && gridGroupMasterOf(s, ex.name) == m)
			out.push_back({ ex.tag, ex.zmin, ex.zmax });
	return out;
}

// Does the master hold any RASTER (a grid or an image, base or extra)? Grids and images both hang under
// a raster master (a true-colour series is one image per date); only grids take its palette entries.
static bool rasterGroupHas(Scene *s, const std::string &m) {
	if (!s || m.empty()) return false;
	if (!s->emptyStart && !s->surfCloud && gridGroupMasterOf(s, s->surfName) == m && (surfProp(s) || s->drape)) return true;
	for (const auto &ex : s->extras) if (!ex.isMesh && gridGroupMasterOf(s, ex.name) == m) return true;
	return false;
}

// The master's box is the OR of what its rasters show (group-uncheck law).
static bool gridGroupVisible(Scene *s, const std::string &m) {
	if (!s->surfCloud && !s->emptyStart && gridGroupMasterOf(s, s->surfName) == m) {
		if (s->imageOnly) { if (s->drape && s->drape->GetVisibility() != 0) return true; }
		else if (vtkProp3D *sp = surfProp(s)) { if (sp->GetVisibility() != 0) return true; }
	}
	for (const auto &ex : s->extras)
		if (!ex.isMesh && gridGroupMasterOf(s, ex.name) == m && ex.actor && ex.actor->GetVisibility() != 0)
			return true;
	return false;
}

// One colormap on EVERY grid of the master, through THE one grid recolour (`_recolor_grid`, the same
// host function a grid's own Color Bar row reaches through applyColormap). `common`: every grid on
// the group's global min/max, so equal values wear equal colours from one date to the next;
// otherwise each grid spans its own range.
static void gridGroupRecolor(Scene *s, const std::string &m, const QString &cmap, bool common) {
	if (!s || !g_juliaEval || cmap.isEmpty()) return;
	const std::vector<GridGroupMember> mem = gridGroupMembers(s, m);
	double lo = INFINITY, hi = -INFINITY;
	for (const auto &g : mem) {
		if (std::isfinite(g.zmin)) lo = std::min(lo, g.zmin);
		if (std::isfinite(g.zmax)) hi = std::max(hi, g.zmax);
	}
	const bool useCommon = common && lo < hi;
	const std::string ptr = std::to_string((unsigned long long)reinterpret_cast<uintptr_t>(s));
	QApplication::setOverrideCursor(Qt::WaitCursor);   // one recolour per grid: show it is working
	for (const auto &g : mem) {
		char rng[96];
		snprintf(rng, sizeof rng, "%.17g, %.17g, %d", useCommon ? lo : g.zmin, useCommon ? hi : g.zmax, g.tag);
		const std::string cmd = "InteractiveGMT._recolor_grid(Ptr{Cvoid}(UInt(" + ptr + ")), \"" +
		                        cmap.toStdString() + "\", " + rng + ")";
		std::vector<char> buf(1 << 12);
		const int n = g_juliaEval(s, cmd.c_str(), buf.data(), (int)buf.size());
		if (n < 0) { sceneLogError(s, QString::fromUtf8(buf.data(), -n)); break; }
	}
	QApplication::restoreOverrideCursor();
}

// A master's members AT EVERY DEPTH (a satellite's swath is declared under the satellite, which is under
// "Satellites"), as Remove targets; their declarations are dropped with them.
static std::vector<GroupChild> groupFamilyTakeKids(Scene *s, const std::string &m) {
	std::set<std::string> fam = { m };
	for (bool grew = true; grew; ) {
		grew = false;
		for (const auto &kv : s->groupMaster)
			if (fam.count(kv.second) && fam.insert(kv.first).second) grew = true;
	}
	std::vector<GroupChild> kids;
	for (const std::string &nm : fam) {
		kids.push_back(GroupChild(GroupChild::Overlays,    nm));
		kids.push_back(GroupChild(GroupChild::Polygons,    nm));
		kids.push_back(GroupChild(GroupChild::SymbolLayer, nm));
		kids.push_back(GroupChild(GroupChild::TextBatch,   nm));
		s->groupMaster.erase(nm);
	}
	return kids;
}

// Remove EVERY grid of the master — each through the deleter its own row's Remove uses
// (sceneRemoveExtraAt / sceneRemoveSurface) — plus any non-grid member, as the generic master does.
static void gridGroupRemove(Scene *s, const std::string m) {   // by value: the row whose menu called this dies in the rebuild
	if (!s || m.empty()) return;
	for (size_t i = s->extras.size(); i-- > 0; ) {
		if (i >= s->extras.size()) continue;            // a removal may have shortened the list
		const ExtraObj &ex = s->extras[i];
		if (gridGroupMasterOf(s, ex.name) == m) sceneRemoveExtraAt(s, i);     // grids and images alike
	}
	if (!s->emptyStart && (surfProp(s) || s->drape) && gridGroupMasterOf(s, s->surfName) == m)
		sceneRemoveSurface(s);
	sceneDeleteGroup(s, groupFamilyTakeKids(s, m));
	s->objExpanded.erase(m);
	rebuildSceneObjects(s);
}

static void gridGroupMenu(Scene *s, const std::string m, const QPoint &g) {
	if (!s) return;
	QMenu mm(s->widget);
	QAction *aCommon = nullptr, *aOwn = nullptr;
	if (!gridGroupMembers(s, m).empty()) {           // a palette is for grids; images keep their colours
		aCommon = mm.addAction("Color palette for all grids — one common range…");
		aCommon->setToolTip("Every grid on the global min/max of the group: equal values, equal colours");
		aOwn    = mm.addAction("Color palette for all grids — each its own range…");
		mm.addSeparator();
	}
	QAction *aRem    = mm.addAction("Remove all");
	mm.setToolTipsVisible(true);
	QAction *c = mm.exec(g);
	if (!c) return;
	if (c == aRem) { gridGroupRemove(s, m); return; }
	if (!c || (c != aCommon && c != aOwn)) return;
	const bool common = (c == aCommon);
	chooseColormap(s, g, [s, m, common](const QString &nm) { gridGroupRecolor(s, m, nm, common); });
}

// THE properties menu of a batch of text labels, wherever its row happens to sit: standalone (File >
// Open xy(z) > Import text, its own top-level group) or nested as the "Labels" sub-handle of the
// overlay that plotted it ("Show point labels"). ONE menu for one kind of thing — the row's position
// in the tree is not a reason for a second, look-alike implementation (SACRED_LAW.md).
//   * Plot locations as points — a 7 pt symbol where each label sits, through addSymbols, the same
//     builder every symbol layer uses. Checkable: unchecking removes just that layer.
//   * Remove — the whole batch, by tag.
static std::function<void(const QPoint&)> textBatchMenu(Scene *s, const std::string &gn) {
	const std::string ptsName = gn + " (points)";
	bool ptsShown = false;
	for (auto &sl : s->symbols) if (sl.name == ptsName) ptsShown = true;
	return [s, gn, ptsName, ptsShown](const QPoint &g) {
		QMenu m(s->widget);
		QAction *pts = m.addAction("Plot locations as points");
		pts->setCheckable(true);
		pts->setChecked(ptsShown);
		QAction *del = m.addAction("Remove");
		QAction *chosen = m.exec(g);
		if (!chosen) return;
		// EVERYTHING below runs on the next event-loop turn, never inline. rebuildSceneObjects
		// destroys every row widget — including the ClickableLabel whose mousePressEvent is calling
		// us and the std::function holding THIS lambda, captured strings and all. Mutating inline
		// therefore returns into freed memory: that is the crash that took the whole window down
		// when a Labels row was removed. Same hazard vectorPickFire documents (85_polygon.cpp) and
		// solves the same way — get out of the dying object's call stack first.
		QTimer::singleShot(0, s->widget, [s, gn, ptsName, ptsShown, remove = (chosen == del)]() {
		if (!sceneAlive(s)) return;
		if (!remove) {
			if (ptsShown) {                                // toggle off: drop just that layer
				for (size_t i = s->symbols.size(); i-- > 0; ) {
					if (s->symbols[i].name != ptsName) continue;
					if (s->symbols[i].actor && s->ren) s->ren->RemoveActor(s->symbols[i].actor);
					s->symbols.erase(s->symbols.begin() + i);
				}
			}
			else {
				std::vector<double> xyz;
				for (auto &t : s->texts) {                 // TRUE coords: addSymbols bakes xfac itself
					if (t.groupName != gn || t.mecaEvent >= 0 || !t.actor) continue;
					xyz.push_back(t.pos[0]); xyz.push_back(t.pos[1]); xyz.push_back(t.pos[2]);
				}
				if (!xyz.empty())
					addSymbols(s, xyz.data(), (int)(xyz.size() / 3), "c",
					           7.0 * 96.0 / 72.0,           // 7 pt, the default asked for
					           /*filled=*/1, 1.0, 0.85, 0.0, 0.0, 0.0, 0.0, 1.0,
					           ptsName, nullptr, false, nullptr, nullptr);
			}
			rebuildSceneObjects(s);
			if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
			return;
		}
		textBatchDelete(s, gn);                            // the whole batch + what it owns
		});
	};
}

// Rebuild the Scene Objects panel AFTER the current event has finished.
//
// `rebuildSceneObjects` throws the whole tree away: every QTreeWidgetItem and every row widget in it
// is DELETED. Calling it from inside a row's own checkbox handler therefore destroys the very
// QCheckBox Qt is still dispatching the `toggled` signal for, and — worse — the group checkbox
// cascade (beginGroupHandle) is then left walking a QTreeWidgetItem that no longer exists, reading
// freed child widgets one after another. That is a use-after-free, and it is what crashed the window
// after a few checks/unchecks of an Aquamoto group (its two colour-bar rows rebuilt inline). A row
// context menu has the same problem: the ClickableLabel whose click is being handled dies under it.
//
// So: anything reached from a row handler queues the rebuild through here. Requests coalesce, and
// the timer is owned by the window, so a closed window never fires one.
// THE ROWS ABOVE A CLICKED ROW FOLLOW IT, IN PLACE (SACRED_LAW.md, group-uncheck law, read upwards): each
// group above `item` gets the OR of its own rows' boxes, nothing is deleted or rebuilt. A click used to
// queue a whole-panel rebuild for this, which tore the tree down and made every row blink on every
// show/hide. The group's box is set under a signal blocker: its own toggle would cascade back DOWN into
// the rows the user just set. The two things a rebuild re-derives from what is on screen are re-derived
// here too — the Shading dock's flat box (which layer is showing) and the Swipe button (raster count).
static void objRowsAboveFollow(Scene *s, QTreeWidget *tree, QTreeWidgetItem *item) {
	if (!s || !sceneAlive(s) || !tree || !item) return;
	auto boxOf = [tree](QTreeWidgetItem *it) -> QCheckBox* {
		QWidget *w = tree->itemWidget(it, 0);
		return w ? w->findChild<QCheckBox*>() : nullptr;
	};
	for (QTreeWidgetItem *p = item->parent(); p; p = p->parent()) {
		QCheckBox *pb = boxOf(p);
		if (!pb) continue;
		bool any = false;
		for (int i = 0; i < p->childCount() && !any; ++i)
			if (QCheckBox *cb = boxOf(p->child(i))) any = cb->isChecked();
		if (pb->isChecked() == any) continue;
		const QSignalBlocker block(pb);
		pb->setChecked(any);
	}
	if (s->syncFlatBox) s->syncFlatBox();
	swipeRefreshAvailability(s);
}

static void sceneQueueRebuildObjects(Scene *s) {
	if (!s || !sceneAlive(s) || s->objRebuildQueued) return;
	QObject *ctx = s->win ? static_cast<QObject*>(s->win)
	                      : (s->widget ? static_cast<QObject*>(s->widget) : nullptr);
	if (!ctx) return;                       // no owner to hang the timer on: nothing to rebuild either
	s->objRebuildQueued = true;
	QTimer::singleShot(0, ctx, [s]() {
		if (!sceneAlive(s)) return;
		s->objRebuildQueued = false;
		rebuildSceneObjects(s);
	});
}

// RENAME A RASTER (a variable: grid or image, base or extra) — a DOUBLE-CLICK on its name in Scene
// Objects, the gesture every other label is renamed by (lineGroupRenamePrompt). The name is the
// handle's KEY everywhere, so the rename moves EVERY key that carries it: the label itself, the C-side
// per-name sets/maps, and the host's registries (`_rename_object!`, savefile.jl). A name already worn
// by another raster of this window is refused: names resolve layers, two alike would be ambiguous.
static void rasterRenamePrompt(Scene *s, const std::string &oldName, bool base) {
	if (!s || !sceneAlive(s)) return;
	bool ok = false;
	const QString nn = QInputDialog::getText(s->win, "Rename", "Name:", QLineEdit::Normal,
	                                         QString::fromStdString(oldName), &ok).trimmed();
	if (!ok || nn.isEmpty() || !sceneAlive(s)) return;
	const std::string nw = nn.toStdString();
	if (nw == oldName) return;
	bool taken = (!base && s->surfName == nw);
	for (const auto &ex : s->extras) if (ex.name == nw) taken = true;
	if (taken) {
		QMessageBox::warning(s->win, "Rename", "Another layer of this window is already called \"" + nn + "\".");
		return;
	}
	if (base) s->surfName = nw;
	for (auto &ex : s->extras) {
		if (!base && ex.name == oldName) ex.name = nw;
		if (ex.owner == oldName) ex.owner = nw;
	}
	for (std::set<std::string> *st : { &s->imgHasOrig, &s->specCubeNames, &s->imgRGB, &s->maskNames, &s->streamBaseNames })
		if (st->erase(oldName)) st->insert(nw);
	for (auto *mp : { &s->srcFiles, &s->srcBands, &s->srcTables }) {
		auto it = mp->find(oldName);
		if (it != mp->end()) { auto v = it->second; mp->erase(it); (*mp)[nw] = v; }
	}
	{
		auto it = s->groupMaster.find(oldName);
		if (it != s->groupMaster.end()) { const std::string m = it->second; s->groupMaster.erase(it); s->groupMaster[nw] = m; }
	}
	if (s->objExpanded.erase(oldName)) s->objExpanded.insert(nw);
	if (g_juliaEval) {
		auto esc = [](const std::string &t) {
			QString q = QString::fromStdString(t);
			q.replace("\\", "\\\\").replace("\"", "\\\"").replace("$", "\\$");
			return q.toStdString();
		};
		const std::string cmd = "InteractiveGMT._rename_object!(Ptr{Cvoid}(UInt(" +
			std::to_string((unsigned long long)reinterpret_cast<uintptr_t>(s)) + ")), \"" +
			esc(oldName) + "\", \"" + esc(nw) + "\")";
		std::vector<char> buf(1 << 12);
		const int n = g_juliaEval(s, cmd.c_str(), buf.data(), (int)buf.size());
		if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
	}
	sceneQueueRebuildObjects(s);              // never rebuild under the label that was double-clicked
}

static void rebuildSceneObjects(Scene *s) {
	if (!s)
		return;
	// HELD STILL (Scene::objFrozen, set by gmtvtk_freeze_scene_objects_h): an animation that adds an
	// element per frame would rebuild this whole tree several times a second and the panel strobes.
	// The unfreeze rebuilds once, so the rows end up exactly as they would have anyway.
	if (s->objFrozen)
		return;
	// The Shading dock's "Shaded image (2-D)" box describes the layer the window is SHOWING, so it is
	// re-derived HERE — the one function every scene change ends in (add, show/hide, restack, delete,
	// gmtvtk_show_new_element_h). Doing it in refreshGridColorbar was too early on the add path: a new
	// grid is created HIDDEN and only becomes visible later, so the box was still being told "no grid".
	if (s->syncFlatBox) s->syncFlatBox();
	if (!s->objPanel)
		return;
	// PAINT ONCE, AT THE END. The rebuild below empties the panel and repopulates it; with painting
	// live, every intermediate state reaches the screen, so a caller that rebuilds repeatedly — an
	// Aquamoto slice change, i.e. every frame of a playing tsunami — makes the whole Scene Objects
	// tree visibly blink. Freezing updates for the duration collapses it to one repaint of the final
	// tree. The guard is RAII so the many `return`s below cannot leave the panel frozen.
	struct FreezeRepaint {
		QWidget *w;
		bool     was;
		explicit FreezeRepaint(QWidget *p) : w(p), was(p && p->updatesEnabled()) { if (w) w->setUpdatesEnabled(false); }
		~FreezeRepaint() { if (w && was) { w->setUpdatesEnabled(true); w->update(); } }
	} freeze(s->objPanel);
	// Wipe the previous layout + its checkboxes before rebuilding. deleteLater() (not delete) is
	// deliberate -- this can run reentrantly from inside a row's own signal (a checkbox toggle that
	// triggers a visibility change that ends up calling back in here), so the old row widgets must
	// outlive the current call stack. But a caller that fires several rebuilds back-to-back with no
	// real event-loop turn between them (session replay: one rebuild per recipe, all inside one
	// synchronous Julia call) would otherwise have the OLD tree widget still alive and painting
	// UNDER the new one, overlapping row text until the deferred delete eventually lands -- so the
	// deletes are flushed here instead of waiting for the loop.
	//
	// PER WIDGET, never `sendPostedEvents(nullptr, DeferredDelete)`. A null receiver flushes the
	// deletes of the WHOLE APPLICATION: any window with a deleteLater pending -- a just-closed X,Y
	// plot, a closed viewer -- is destroyed right here, inside this function, and its destroyed()
	// handler runs re-entrantly (an X,Y plot's calls straight back into rebuildSceneObjects, and
	// frees its XYPlot struct). This invocation then carried on using pointers those handlers had
	// just invalidated and died on a virtual call into a freed QTreeWidget: an EXCEPTION_ACCESS
	// VIOLATION that landed in whatever ran next, roughly one GUI run in three. Addressing each
	// dying widget individually destroys exactly what this rebuild is discarding and nothing else.
	if (QLayout *old = s->objPanel->layout()) {
		QLayoutItem *it;
		std::vector<QWidget *> dying;
		while ((it = old->takeAt(0)) != nullptr) {
			if (it->widget())
				dying.push_back(it->widget());
			delete it;
		}
		delete old;
		for (QWidget *w : dying) w->deleteLater();
		for (QWidget *w : dying) QCoreApplication::sendPostedEvents(w, QEvent::DeferredDelete);
	}
	// Small checkboxes: the indicator is the ONLY hit target for show/hide. The type icon + the
	// descriptive label sit to its right; right-clicking the icon/label opens the row's properties
	// menu (toggle is no longer wired to the text — Fledermaus behaviour the user asked for).
	s->objPanel->setStyleSheet("QCheckBox::indicator{width:13px;height:13px;}"
	                           "QTreeWidget{border:none;background:transparent;}");
	QVBoxLayout *col = new QVBoxLayout(s->objPanel);
	col->setContentsMargins(2, 2, 2, 2);
	col->setSpacing(0);

	// The panel is a real Qt tree: each grid / image / fault is a collapsible PARENT node, its parts
	// (surface, drape, colorbar, axes — or trace, surface-projection, fault-plane) are CHILD rows.
	// Each leaf still hosts the exact same [checkbox][icon][label] widget (so the checkbox alone
	// toggles, and a left-click on the label opens properties); the tree only adds the grouping.
	QTreeWidget *tree = new QTreeWidget(s->objPanel);
	tree->setHeaderHidden(true);
	tree->setColumnCount(1);
	tree->setRootIsDecorated(true);              // show expand / collapse arrows on parent nodes
	tree->setUniformRowHeights(false);           // child rows size to their hosted widget
	tree->setSelectionMode(QAbstractItemView::NoSelection);
	tree->setFocusPolicy(Qt::NoFocus);
	tree->setIndentation(14);
	col->addWidget(tree);

	// curParent: the group node that newly-made rows attach to. null = top level.
	QTreeWidgetItem *curParent = nullptr;
	// parentStack: lets beginGroupHandle/beginSlipGroup NEST (a group opened while curParent is
	// already set attaches as ITS child instead of a new top-level item) -- used by the Aquamoto file
	// wrapper (one variable's group nested inside the main per-file group). endGroup restores the
	// OUTER curParent instead of unconditionally nulling it, so non-nested callers (the overwhelming
	// majority) see no behaviour change: push null, pop null.
	std::vector<QTreeWidgetItem*> parentStack;

	// One row = [checkbox] [type icon] [label] hosted in a tree item (child of curParent, else top-level).
	// onToggle drives visibility; onProps (optional) is the properties menu, opened by a LEFT click on the
	// description label (the checkbox only toggles).
	auto makeRow = [&](const QString &label, int iconKind, bool checked,
	                   std::function<void(bool)> onToggle,
	                   std::function<void(const QPoint&)> onProps,
	                   const QString &tip = QString(),
	                   std::function<void(const QPoint&)> onContext = nullptr,
	                   std::function<void()> onDblClick = nullptr) {
		QWidget *row = new QWidget(tree);
		QHBoxLayout *h = new QHBoxLayout(row);
		h->setContentsMargins(0, 1, 0, 1);
		h->setSpacing(5);

		// Box only — no text, so only the box toggles. Its state is set BEFORE it has a parent: setChecked
		// raises an accessibility event, and with Windows UI Automation active (the foreground moving
		// between windows is enough) UIA walks from a checkbox already inside the window being rebuilt
		// into a widget this rebuild has just freed (QAccessibleWidget::window -> QWidget::windowHandle,
		// an access violation). A box with no parent yet gives it nothing to walk. h->addWidget below
		// parents it to the row, as before.
		QCheckBox *cb = new QCheckBox();
		cb->setChecked(checked);
		cb->setToolTip("Show / hide");
		QObject::connect(cb, &QCheckBox::toggled, [s, onToggle](bool on) {
			onToggle(on);
			if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		});
		QLabel *icon = new QLabel(row); icon->setPixmap(makeObjectIcon(iconKind));
		icon->setProperty("iconKind", iconKind);          // which glyph this row wears (test hook gmtvtk_objicon_test)
		ClickableLabel *text = new ClickableLabel(label, row);   // left-click -> properties
		if (!tip.isEmpty()) { icon->setToolTip(tip); text->setToolTip(tip); }

		h->addWidget(cb, 0);
		h->addWidget(icon, 0);
		h->addWidget(text, 1);

		if (onProps) {                                      // left-click the description -> properties menu
			text->setCursor(Qt::PointingHandCursor);
			text->onClick = onProps;
		}
		if (onContext) text->onRightClick = onContext;      // right-click the description -> context menu (Save…)
		if (onDblClick) text->onDoubleClick = onDblClick;   // double-click -> reopen (a parked X,Y plot)

		QTreeWidgetItem *item = new QTreeWidgetItem();
		if (curParent) curParent->addChild(item); else tree->addTopLevelItem(item);
		tree->setItemWidget(item, 0, row);
		// THE ROWS ABOVE FOLLOW (SACRED_LAW.md, group-uncheck law, read upwards): a group's box is the
		// OR of its rows, so it is recomputed after the USER changes one — checking the bathymetry left
		// its tsunami file row unchecked. On `clicked`, the user's act, NEVER on `toggled`: code sets
		// boxes too (a slice, a sync, a group's cascade). In place — objRowsAboveFollow — never a rebuild.
		QTreeWidget *t = tree;
		QObject::connect(cb, &QCheckBox::clicked, [s, t, item](bool) { objRowsAboveFollow(s, t, item); cubeSliderFollow(s); });
	};

	// A Streaming Earth's own rows under its group, with no box (the group's cascade must never flip them): its
	// PROJECTION (a click switches orthographic globe <-> Cartesian flat map through the toolbar's sceneSetViewMode)
	// and, for dated imagery, its CAPTURE DATES — the one layer slider over the dates under the view.
	auto plainRow = [&](const QString &label, const QString &tip, std::function<void(const QPoint&)> onClick) {
		QWidget *row = new QWidget(tree);
		QHBoxLayout *h = new QHBoxLayout(row);
		h->setContentsMargins(0, 1, 0, 1);
		h->setSpacing(5);
		h->addSpacing(row->style()->pixelMetric(QStyle::PM_IndicatorWidth));
		QLabel *icon = new QLabel(row); icon->setPixmap(makeObjectIcon(IC_Circle));
		ClickableLabel *text = new ClickableLabel(label, row);
		text->setCursor(Qt::PointingHandCursor);
		text->setToolTip(tip);
		text->onClick = onClick;
		h->addWidget(icon, 0);
		h->addWidget(text, 1);
		QTreeWidgetItem *item = new QTreeWidgetItem();
		if (curParent) curParent->addChild(item); else tree->addTopLevelItem(item);
		tree->setItemWidget(item, 0, row);
	};
	auto streamProjRow = [&](const std::string &nm) {
		plainRow(s->cube ? "Projection: Cube" : s->globe ? "Projection: Orthographic" : "Projection: Cartesian",
		         s->globe && !s->cube ? "Click: Cartesian (flat map)" : "Click: Orthographic (globe)",
		         [s](const QPoint&) { sceneSetViewMode(s, s->globe && !s->cube ? IGVIEW_FLAT2D : IGVIEW_GLOBE); sceneQueueRebuildObjects(s); });
		if (streamHasDates(s) && g_juliaCubeSlider)
			plainRow("Capture dates…", "The capture dates of the imagery under the view, on a time slider",
			         [s, nm](const QPoint&) {
				         showBusyDialog("Reading capture dates...");
				         g_juliaCubeSlider(s, nm.c_str());   // THE layer slider door ("Cube layers…")
				         closeBusyDialog();
			         });
	};

	// beginGroupHandle / endGroup: a collapsible PARENT node that is ITSELF a full handle — its header
	// hosts the exact same [checkbox][icon][label] widget a leaf row does, so the container toggles and
	// carries its own properties menu (same options as the Surface/Image handle it stands for). Rows made
	// between it and endGroup attach as its children. onToggle drives the container's show/hide; onProps
	// (left-click) / onContext (right-click) are its properties menus. Any may be null.
	// `startFolded` groups show ONLY their container row until the user opens them (a grid: its
	// Surface / Color Bar / Axes rows stay out of the way). The choice is the user's from then on:
	// s->objExpanded remembers every group they opened by hand, so the next rebuild — and this
	// function rebuilds the whole tree on every change — reopens it instead of snapping it shut.
	// `onDbl`, when given, is what a DOUBLE-CLICK on the group's label does — for a master handle that
	// is renaming it, the gesture a label is renamed by everywhere else.
	auto beginGroupHandle = [&](const QString &name, int iconKind, bool checked,
	                            std::function<void(const QPoint&)> onProps,
	                            std::function<void(const QPoint&)> onContext,
	                            const QString &tip = QString(), bool startFolded = false,
	                            std::function<void()> onDbl = nullptr)
	                            -> QTreeWidgetItem* {
		QTreeWidgetItem *grp = new QTreeWidgetItem();
		if (curParent) curParent->addChild(grp); else tree->addTopLevelItem(grp);
		grp->setData(0, Qt::UserRole, name);            // key for the expand/collapse memory below
		grp->setExpanded(!startFolded || s->objExpanded.count(name.toStdString()) != 0);
		parentStack.push_back(curParent);
		curParent = grp;

		QWidget *row = new QWidget(tree);
		QHBoxLayout *h = new QHBoxLayout(row);
		h->setContentsMargins(0, 1, 0, 1);
		h->setSpacing(5);

		QCheckBox *cb = new QCheckBox(row);                  // box only — toggles the WHOLE group
		cb->setChecked(checked);
		cb->setToolTip("Show / hide the whole group");
		// The container checkbox drives EVERY containee: it flips each child row's own checkbox, so every
		// part (surface, drape, colorbar, axes, trace, plane, …) toggles through its own handler.
		const std::string gname = name.toStdString();
		QObject::connect(cb, &QCheckBox::toggled, [s, grp, tree, gname](bool on) {
			// COLLECT FIRST, THEN TOGGLE. Each child's own handler runs inside `setChecked`, and a
			// handler is allowed to change the scene — if one of them ever rebuilds this panel, every
			// item and row widget here is deleted mid-loop and `grp->childCount()` / `tree->itemWidget`
			// read freed memory (that crash is why rebuilds from handlers are queued now,
			// sceneQueueRebuildObjects). Guarded QPointers make the cascade survive it regardless: a
			// box that died is simply skipped.
			std::vector<QPointer<QCheckBox>> boxes;
			boxes.reserve((size_t)grp->childCount());
			for (int i = 0; i < grp->childCount(); ++i) {
				QWidget *cw = tree->itemWidget(grp->child(i), 0);
				if (!cw) continue;
				if (QCheckBox *ccb = cw->findChild<QCheckBox*>()) boxes.push_back(ccb);
			}
			for (QPointer<QCheckBox> &ccb : boxes) {
				if (!ccb) continue;                                       // deleted by an earlier handler
				if (ccb->isChecked() != on) ccb->setChecked(on);          // fires the child's own toggle
			}
			// A batch's TEXT LABELS carry this group's tag and deliberately have no row of their own
			// (they would flood the panel), so the loop above cannot reach them — they have to be
			// toggled here or a hidden group keeps its annotations on screen. SACRED_LAW.md's
			// group-uncheck law: unchecking the top row hides EVERY element of the group.
			for (auto &tl : s->texts)
				if (tl.groupName == gname && tl.actor) tl.actor->SetVisibility(on ? 1 : 0);
			if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		});
		// the groups above follow — on the USER's click only, in place (see makeRow)
		QTreeWidget *t = tree;
		QObject::connect(cb, &QCheckBox::clicked, [s, t, grp](bool) { objRowsAboveFollow(s, t, grp); cubeSliderFollow(s); });

		QLabel *icon = new QLabel(row); icon->setPixmap(makeObjectIcon(iconKind));
		icon->setProperty("iconKind", iconKind);          // which glyph this row wears (test hook gmtvtk_objicon_test)
		ClickableLabel *text = new ClickableLabel(name, row);
		QFont f = text->font(); f.setBold(true); text->setFont(f);   // container labels stay bold
		// The tooltip's FIRST LINE is the handle's full name (a file name, mostly), which the narrow
		// dock usually cuts off; the usage hint follows on the next line. Rich text with the break WRITTEN
		// IN: the application's tooltip filter (StickyTooltipFilter -> wrappedTooltip) simplifies a plain
		// tooltip, which turns a "\n" into a space; one that starts with "<" is shown as it is.
		const QString fullTip = "<qt><nobr><b>" + name.toHtmlEscaped() + "</b></nobr>" +
		                        (tip.isEmpty() ? QString() : "<br>" + tip.toHtmlEscaped()) + "</qt>";
		icon->setToolTip(fullTip); text->setToolTip(fullTip);
		if (onProps)   { text->setCursor(Qt::PointingHandCursor); text->onClick = onProps; }
		if (onContext) text->onRightClick = onContext;
		if (onDbl)     text->onDoubleClick = onDbl;

		h->addWidget(cb, 0);
		h->addWidget(icon, 0);
		h->addWidget(text, 1);
		tree->setItemWidget(grp, 0, row);
		return grp;
	};
	auto endGroup = [&]() {
		curParent = parentStack.empty() ? nullptr : parentStack.back();
		if (!parentStack.empty()) parentStack.pop_back();
	};

	// ── ONE PLOT = ONE MASTER HANDLE ──────────────────────────────────────────────────────────────
	// Scene::groupMaster says which child groups / symbol layers belong to which master row (see its
	// note there). A member's row is not built differently -- it is built by the SAME builder as
	// always and simply PARENTED to the master, so nothing here forks a second row implementation
	// (SACRED_LAW.md). The master is created lazily, so one whose elements are all gone never shows,
	// and it starts collapsed: a Compute that draws four terminators, four night polygons and a sun
	// marker costs ONE row until the user opens it.
	std::map<std::string, QTreeWidgetItem*> masterItems;
	// A master may also be an OBJECT ROW that some earlier pass already built — a satellite's own group,
	// which is not a master handle of its own but a group node under one. Anything declared with that
	// object's name as its master hangs INSIDE it, beside the parts already there (a satellite's swath
	// is a brother of its Track and its Spacecraft, not a cousin one level up).
	std::map<std::string, QTreeWidgetItem*> objItems;
	auto masterOf = [s](const std::string &nm) -> std::string {
		auto it = s->groupMaster.find(nm);
		return (it == s->groupMaster.end()) ? std::string() : it->second;
	};
	auto masterItemFor = [&](const std::string &member) -> QTreeWidgetItem* {
		std::string m = masterOf(member);
		if (m.empty()) return nullptr;                    // not declared: an ordinary top-level row
		// Walk UP the declaration chain: the named parent first, and — when that parent has no row of
		// its own this time round (a satellite plotted without its body) — whatever IT hangs under.
		// Never invent a row for a name that is itself declared inside something else: that is how one
		// object ends up with two rows, half its parts in each.
		for (int hop = 0; hop < 8; ++hop) {
			auto oi = objItems.find(m);
			if (oi != objItems.end()) return oi->second;
			auto mi = masterItems.find(m);
			if (mi != masterItems.end()) return mi->second;
			const std::string up = masterOf(m);
			if (up.empty()) break;                        // m is a real master: its row is built below
			m = up;
		}
		auto it = masterItems.find(m);
		if (it != masterItems.end()) return it->second;
		// A master over GRIDS (gmtvtk_set_grid_group_h) carries the grid-set menu: one palette for all,
		// Remove all. Its box is the OR of its grids.
		if (rasterGroupHas(s, m)) {
			std::function<void(const QPoint&)> gmenu = [s, m](const QPoint &g) { gridGroupMenu(s, m, g); };
			QTreeWidgetItem *save = curParent;
			curParent = nullptr;                          // a master is always a top-level row
			QTreeWidgetItem *grp = beginGroupHandle(QString::fromStdString(m), IC_Surface, gridGroupVisible(s, m),
			                                        gmenu, gmenu,
			                                        "Everything this run produced — click for Remove all (and, for grids, one colour palette for all)",
			                                        /*startFolded=*/true);
			endGroup();
			curParent = save;
			masterItems[m] = grp;
			return grp;
		}
		// The master's Remove takes EVERY declared member with it, in ONE sceneDeleteGroup call --
		// the same deleter each member's own row uses, never a second removal path.
		auto menu = [s, m](const QPoint &g) {
			QMenu mm(s->widget);
			QAction *rem = mm.addAction("Remove");
			if (mm.exec(g) != rem) return;
			// EVERYTHING below runs on the next event-loop turn, never inline: sceneDeleteGroup rebuilds
			// Scene Objects, which deletes the row (and the ClickableLabel whose click is calling us) that
			// owns THIS lambda -- `s` and `m` die with it. Reading them afterwards was the 2026-12-02 crash
			// (ACCESS_VIOLATION reading s->curtains off freed memory, after Remove on a scene tool's
			// footprint/quicklook group). Same cure as the Labels row's Remove above: get out of the dying
			// object's call stack first; the deferred lambda owns its own copies.
			QTimer::singleShot(0, s->widget, [sc = s, master = m]() {
			if (!sceneAlive(sc)) return;
			// The sheets are matched by declaration below, so read them before the declarations go.
			std::set<std::string> sheets;
			for (const auto &cu : sc->curtains) {
				auto mit = sc->groupMaster.find(cu.name);
				if (mit != sc->groupMaster.end() && mit->second == master) sheets.insert(cu.name);
			}
			sceneDeleteGroup(sc, groupFamilyTakeKids(sc, master));
			if (!sceneAlive(sc)) return;
			// ...and the picture sheets declared under it (a quicklook stack): the master's Remove takes
			// every member, whatever kind of element it is.
			bool gone = false;
			for (size_t i = sc->curtains.size(); i-- > 0; ) {
				if (sc->curtains[i].groupName.empty() || !sheets.count(sc->curtains[i].name)) continue;
				if (sc->curtains[i].actor) sc->ren->RemoveActor(sc->curtains[i].actor);
				sc->curtains.erase(sc->curtains.begin() + (long)i);
				gone = true;
			}
			if (gone) {
				// the stack's level slider goes with its last sheet
				bool left = false;
				for (const auto &cu : sc->curtains) if (!sc->sheetGroup.empty() && cu.groupName == sc->sheetGroup) left = true;
				if (!left) sheetSliderDrop(sc);
				sceneQueueRebuildObjects(sc);
				if (sc->widget && sc->widget->renderWindow()) sc->widget->renderWindow()->Render();
			}
			});
		};
		QTreeWidgetItem *save = curParent;
		curParent = nullptr;                              // a master is always a top-level row
		QTreeWidgetItem *grp = beginGroupHandle(QString::fromStdString(m), IC_Line, true, menu, menu,
		                                        "Everything this plot produced — click for Remove",
		                                        /*startFolded=*/true);
		endGroup();
		curParent = save;
		masterItems[m] = grp;
		return grp;
	};

	// Slip-model group (Import Model Slip): a collapsible parent with a "Delete group" property.
	// Replaces the default beginGroup for slip groups to add the delete menu.
	auto beginSlipGroup = [&](const QString &name, int iconKind = IC_Rect) {
		QTreeWidgetItem *grp = new QTreeWidgetItem();
		if (curParent) curParent->addChild(grp); else tree->addTopLevelItem(grp);
		grp->setExpanded(false);   // start collapsed: a slip model is many patches
		parentStack.push_back(curParent);
		curParent = grp;

		// Custom row widget: [checkbox] [icon] [label] with right-click delete menu.
		QWidget *row = new QWidget(tree);
		QHBoxLayout *h = new QHBoxLayout(row);
		h->setContentsMargins(0, 1, 0, 1);
		h->setSpacing(5);

		// Checkbox toggles all children in this group.
		QCheckBox *cb = new QCheckBox(row);
		cb->setToolTip("Show / hide all patches");
		// FROM WHAT IS ACTUALLY ON SCREEN, never a hard "true": this function rebuilds the whole tree
		// on every change, and a group whose members were hidden by its CONTAINER (a satellite's row
		// unticked, cascading to its swath) would come back ticked with nothing drawn — the
		// group-uncheck law broken by a stale default. A group with no members left keeps the old
		// answer, which is the only case the hard-coded value was ever right for.
		{
			const std::string gn0 = name.toStdString();
			bool anyPatch = false, patchVis = false;
			for (const auto &p : s->polys) {
				if (p.groupName != gn0) continue;
				anyPatch = true;
				if ((p.line && p.line->GetVisibility() != 0) || (p.fill && p.fill->GetVisibility() != 0))
					{ patchVis = true; break; }
			}
			cb->setChecked(!anyPatch || patchVis);
		}
		QObject::connect(cb, &QCheckBox::toggled, [s, name](bool on) {
			std::string gname = name.toStdString();
			// Toggle all patches with this groupName directly on their actors.
			for (auto &pg : s->polys) {
				if (pg.groupName != gname) continue;
				if (pg.line)  pg.line->SetVisibility(on ? 1 : 0);
				if (pg.fill)  pg.fill->SetVisibility((on && pg.fill->GetProperty()->GetOpacity() > 0.0) ? 1 : 0);
			}
			if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		});

		QLabel *icon = new QLabel(row); icon->setPixmap(makeObjectIcon(iconKind));
		icon->setProperty("iconKind", iconKind);          // which glyph this row wears (test hook gmtvtk_objicon_test)
		ClickableLabel *text = new ClickableLabel(name, row);
		QString tip = "Right-click to delete the entire slip model";
		icon->setToolTip(tip); text->setToolTip(tip);

		h->addWidget(cb, 0);
		h->addWidget(icon, 0);
		h->addWidget(text, 1);

		// Right-click opens delete menu.
		text->onRightClick = [s, name](const QPoint &g) {
			QMenu m(s->widget);
			QAction *aDel = m.addAction(QString("Delete group (%1)").arg(name));
			if (m.exec(g) == aDel) {
				deleteSlipGroup(s, name);
			}
		};

		tree->setItemWidget(grp, 0, row);
	};

	// Actor-backed rows (show/hide = actor visibility); lr != null adds the line-object menu.
	auto addRow = [&](const QString &label, vtkProp3D *a, int iconKind, const LineRef *lr = nullptr) {
		if (!a)
			return;
		std::function<void(const QPoint&)> ctx = nullptr;
		std::function<void()> dbl = nullptr;
		if (lr) { LineRef ref = *lr; QString nm = label;
			ctx = [s, ref, nm](const QPoint &g) { popupLineObjectMenu(s, ref, nm, g); };
			// DOUBLE-CLICK RENAMES the row — every vector element's label, not just a group header.
			dbl = [s, ref]() { lineRenamePrompt(s, ref); }; }
		makeRow(label, iconKind, a->GetVisibility() != 0,
		        [a](bool on) { a->SetVisibility(on ? 1 : 0); }, ctx,
		        lr ? QString("Left-click for properties, double-click to rename") : QString(),
		        nullptr, dbl);
	};

	// Right-click handler factory for a saveable grid/image row: pops a one-item "Save…" menu that
	// opens the format-picker dialog for that object (kind = "grid" | "image"; name = the row label,
	// matched against the Julia object store). kind is a string literal (static lifetime).
	auto saveCtx = [s](const char *kind, const QString &name) {
		return [s, kind, name](const QPoint &g) {
			QMenu m(s->widget);
			QAction *a = m.addAction(QString("Save %1…").arg(kind));
			if (m.exec(g) == a) saveObjectDialog(s, kind, name);
		};
	};

	// This grid's COLORBAR row: per-grid show/hide intent (*flag = &s->surfShowBar or &ex.showBar,
	// honoured by refreshGridColorbar when the grid is active) + colormap chooser on the label.
	// The checkbox shows THIS ROW'S OWN intent flag and nothing else. It used to be ANDed with the
	// container's visibility, so hiding the surface silently unchecked a Color Bar the user had left
	// on — a control reporting another control's state (SACRED_LAW.md). The group-uncheck law is
	// served where it belongs: the container's checkbox CASCADES into this row's own handler
	// (beginGroupHandle), which flips the flag for real instead of merely drawing it unticked.
	auto colorbarRow = [&](bool *flag, int gridSel) {
		makeRow("Color Bar", IC_ColorBar, *flag,
		        [s, flag](bool on) { *flag = on; refreshGridColorbar(s); },
		        [s, gridSel](const QPoint &g) {
		            // The quick list recolours by NAME; "Color Palettes…" opens the full editor on THIS
		            // grid (its tag + its own z range, so the palette lands on the layer whose row was
		            // clicked — same by-tag targeting applyColormap uses).
		            double zmn = s->zmin, zmx = s->zmax;
		            if (gridSel >= 0)
		                for (auto &ex : s->extras)
		                    if (!ex.isImage && ex.tag == gridSel) { layerValueRange(ex, zmn, zmx); break; }
		            const std::string *slot = gridCptNameSlot(s, gridSel);
		            const QString inUse = cptNameShown(slot ? *slot : std::string());
		            chooseColormap(s, g, [s, gridSel](const QString &nm) { applyColormap(s, nm, gridSel); },
		                           [s, gridSel, zmn, zmx]() { showColorPalettes(s, gridSel, zmn, zmx); },
		                           [s, gridSel]() {
		                               colorbarLabelsDialog(s, [s, gridSel]() -> BarLabels* {
		                                   if (gridSel < 0) return &s->surfBarLab;
		                                   for (auto &ex : s->extras)
		                                       if (!ex.isImage && ex.tag == gridSel) return &ex.barLab;
		                                   return nullptr;
		                               }, [s]() { refreshGridColorbar(s); });
		                           }, &inUse,
		                           // the gallery (its Custom tab replaces "Custom…"), aimed at THIS row's grid
		                           [s, gridSel, zmn, zmx]() { showCptGallery(s, gridSel, zmn, zmx); });
		        },
		        "Show / hide this grid's colorbar · left-click the label to choose a colormap or set its labels");
	};
	// An INDEXED image's palette legend row. The same Color Bar row a grid group gets — same flag
	// semantics, same refreshGridColorbar — minus the colormap chooser: this palette IS the image's
	// data (its class colours), not a ramp to be swapped for another. Its labels are set the same way.
	// A GREY RAMP (pl->ramp: a single-band quantity drawn grey, e.g. a Landsat band) is not classes: its
	// row gets the SAME colormap menu a grid's Color Bar has, "In use" included, and a pick recolours the
	// image's own values through that CPT (host `_recolor_image`).
	auto paletteRow = [&](PaletteLegend *pl, const std::string &imgName) {
		makeRow("Color Bar", IC_ColorBar, pl->show,
		        [s, pl](bool on) { pl->show = on; refreshGridColorbar(s); },
		        [s, pl, imgName](const QPoint &g) {
		            auto dlg = [s, pl]() {
		                colorbarLabelsDialog(s, [pl]() { return &pl->lab; }, [s]() { refreshGridColorbar(s); });
		            };
		            if (pl->ramp) {
		                const QString inUse = cptNameShown(pl->cptName);
		                const std::function<void(const QString &)> applyImg = [s, imgName](const QString &cm) {
		                    if (!g_juliaEval || cm.isEmpty()) return;
		                    QString en = QString::fromStdString(imgName);
		                    en.replace("\\", "\\\\").replace("\"", "\\\"");
		                    QString ec = cm;
		                    ec.replace("\\", "\\\\").replace("\"", "\\\"");
		                    const std::string cmd = "InteractiveGMT._recolor_image(Ptr{Cvoid}(UInt(" +
		                        std::to_string((unsigned long long)reinterpret_cast<uintptr_t>(s)) + ")), \"" +
		                        en.toStdString() + "\", \"" + ec.toStdString() + "\")";
		                    std::vector<char> buf(1 << 12);
		                    const int n = g_juliaEval(s, cmd.c_str(), buf.data(), (int)buf.size());
		                    if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
		                };
		                chooseColormap(s, g, applyImg, nullptr, dlg, &inUse,
		                               [s, applyImg]() { showCptGallery(s, INT_MIN, 0.0, 0.0, applyImg); });
		                return;
		            }
		            QMenu m(s->win);
		            m.addAction("Labels…", dlg);
		            m.addAction("Fonts…", dlg);
		            m.exec(g);
		        },
		        "Show / hide this indexed image's class legend · left-click the label to set its labels");
	};
	// Aquamoto's two colorbar rows. Unlike the generic colorbarRow above (checkbox = a separate
	// "want this shown" intent flag, meaningful because there's only ever ONE active grid to be
	// wrong about), these checkboxes reflect the bar's ACTUAL on-screen visibility directly --
	// otherwise, since only ONE of water/land is ever drawn at a time, the un-shown side's checkbox
	// would stay stuck exactly as the user last left it and never visibly react to the Shade
	// Water/Land radio, which is precisely the "not toggling" bug this replaces. Checking either
	// box also SWITCHES the active side (mirrors clicking the corresponding radio); unchecking one
	// just hides it without touching the other.
	// Colormap picks on either side go through g_aquamotoSetCmap (75_aquamoto.cpp): it sets the
	// side's cmap in the Julia _AquaState and re-renders the CURRENT slice, unlike the generic
	// applyColormap/gmtvtk_set_cpt_grid path (a host-composited texture has no scalar+LUT surface
	// for that to recolour — see the flat-image-bake bug this replaces).
	// IS THE TANK'S WATER BAR SHOWING? `s->bar` is the WINDOW's one colour bar and describes whichever grid
	// is ACTIVE; with the bathymetry row checked it shows the BATHYMETRY's scale, and the Water row read
	// that as its own — the `z` group stayed checked over a hidden tank. It is the water bar only while
	// the tank itself (the base, tag -1) is the active grid. One answer, for the row and its group.
	auto aquaWaterBarOn = [&]() -> bool {
		if (!s->bar || s->bar->GetVisibility() == 0) return false;
		const ActiveGrid ag = resolveActiveGrid(s);
		return !(ag.valid && ag.tag >= 0);   // no OTHER grid active (the flat tank resolves to none)
	};
	auto aquaWaterColorbarRow = [&]() {
		const bool vis = aquaWaterBarOn();
		makeRow("Color Bar water", IC_ColorBar, vis,
		        [s](bool on) { s->surfShowBar = on; if (on) s->aquaShowWater = true; refreshGridColorbar(s); sceneQueueRebuildObjects(s); },
		        [s](const QPoint &g) {
		            const QString inUse = cptNameShown(aquaSideCptName(s, 0));
		            chooseColormap(s, g, [s](const QString &nm) {
		                if (g_aquamotoSetCmap) g_aquamotoSetCmap(s, 0, nm.toUtf8().constData());
		            },
		            // …AND THE FULL EDITOR, the same entry a grid's Color Bar row offers. Its absence here
		            // was one control doing less for one element type (SACRED_LAW.md); it applies through
		            // g_aquamotoSetCPT, the door this layer's colours are painted behind.
		            // …OPENED ON WHAT IS ALREADY ACTIVE — see aquaSideEditorRange.
		            [s]() { double lo, hi; aquaSideEditorRange(s, 0, lo, hi);
		                    showColorPalettesAquaSide(s, 0, lo, hi); },
		            // the water bar is the base layer's: its labels are the base's
		            [s]() { colorbarLabelsDialog(s, [s]() { return &s->surfBarLab; },
		                                         [s]() { refreshGridColorbar(s); }); },
		            &inUse,
		            [s]() { showCptGallery(s, INT_MIN, 0.0, 0.0, [s](const QString &nm) {
		                        if (g_aquamotoSetCmap) g_aquamotoSetCmap(s, 0, nm.toUtf8().constData()); }); });
		        },
		        "Show / hide the Water colorbar · checking it switches to Shade Water · left-click the label to choose a colormap");
	};
	auto aquaLandColorbarRow = [&]() {
		const bool vis = s->aquaLandBar && s->aquaLandBar->GetVisibility() != 0;
		makeRow("Color Bar Land", IC_ColorBar, vis,
		        [s](bool on) { s->aquaLandShowBar = on; if (on) s->aquaShowWater = false; refreshGridColorbar(s); sceneQueueRebuildObjects(s); },
		        [s](const QPoint &g) {
		            const QString inUse = cptNameShown(aquaSideCptName(s, 1));
		            chooseColormap(s, g, [s](const QString &nm) {
		                if (g_aquamotoSetCmap) g_aquamotoSetCmap(s, 1, nm.toUtf8().constData());
		            },
		            // The LAND side's own span, through the same resolver the water side uses.
		            [s]() { double lo, hi; aquaSideEditorRange(s, 1, lo, hi);
		                    showColorPalettesAquaSide(s, 1, lo, hi); },
		            // the Land bar is built once per file: rebuilt here, with its new labels
		            [s]() { colorbarLabelsDialog(s, [s]() { return &s->aquaLandBarLab; }, [s]() {
		                        if (!s->aquaLandBar) return;
		                        vtkSmartPointer<vtkScalarsToColors> lut = s->aquaLandBar->GetLookupTable();
		                        buildAquaLandColorbar(s, lut, s->aquaLandBarLo, s->aquaLandBarHi);
		                        refreshGridColorbar(s);
		                    }); },
		            &inUse,
		            [s]() { showCptGallery(s, INT_MIN, 0.0, 0.0, [s](const QString &nm) {
		                        if (g_aquamotoSetCmap) g_aquamotoSetCmap(s, 1, nm.toUtf8().constData()); }); });
		        },
		        "Show / hide the Land colorbar · checking it switches to Shade Land · left-click the label to choose a colormap");
	};
	// Per-raster AXES handle. `A` is the axes set OWNED BY the raster whose group this row sits in —
	// its own cube, ticks, numbers and frame. SACRED_LAW.md Raster-own-axes law: this checkbox may
	// touch THAT set and nothing else. It used to drive the single window-level `s->axes`, so
	// unchecking one grid's Axes row blanked every other raster's axes as well — the violation this
	// whole per-raster split exists to make structurally impossible. The checkbox shows the set's OWN
	// intent, never the owning raster's visibility — see colorbarRow for why that AND had to go.
	auto axesRow = [&](AxesSet *A) {
		const bool av = A && A->shown;
		makeRow("Axes", IC_Axes, av,
		        [s, A](bool on) { if (A) { A->shown = on; if (!on) axesHideAll(*A); rebuildAxisLabels(s); } },
		        [s, A](const QPoint&) { axesPropsOpen(s, A); },
		        "This raster's own axes · left-click the label for its Axes properties");
	};

	// The FILES an element is made of (a .vrt's sources: s->srcFiles, keyed by the element's name).
	// One row per file and NO checkbox: a file on disk is not something on screen to show or hide.
	// Left- or right-click opens its menu; "Load file" opens it into THIS window through the same door
	// File > Open uses (juliaOpenFile). Queued: an open rebuilds this panel, and the row whose click is
	// running belongs to it.
	// The BANDS of a multi-band element (a cube: s->srcBands) are rows of the same kind: "Load band"
	// hands (owner, band number) to the host, which adds that band to the window as a new element.
	auto sourceFileRows = [&](const std::string &owner) {
		std::vector<std::pair<QString, std::function<void(const QPoint&)>>> rows;   // label, menu
		std::vector<QString> tips;
		QObject *ctx = s->win ? static_cast<QObject*>(s->win) : static_cast<QObject*>(s->widget);
		auto fi = s->srcFiles.find(owner);
		if (fi != s->srcFiles.end())
			for (const std::string &f : fi->second) {
				const QString path = QString::fromStdString(f);
				rows.push_back({QFileInfo(path).fileName(), [s, path, ctx](const QPoint &g) {
					QMenu m;
					QAction *load = m.addAction("Load file");
					if (m.exec(g) != load || !ctx) return;
					const QByteArray u8 = path.toUtf8();
					QTimer::singleShot(0, ctx, [s, u8]() { if (sceneAlive(s)) juliaOpenFile(s, u8.constData()); });
				}});
				tips.push_back("<qt><nobr><b>" + path.toHtmlEscaped() + "</b></nobr><br>Click for Load file</qt>");
			}
		auto bi = s->srcBands.find(owner);
		// Where the bands are STORED: the file the element was opened from (its row is listed just above).
		// A band row reads its band from there when clicked, so it says so -- nothing else on screen tells.
		const QString bandFile = (fi != s->srcFiles.end() && !fi->second.empty())
		                         ? QString::fromStdString(fi->second.front()) : QString();
		if (bi != s->srcBands.end())
			for (size_t k = 0; k < bi->second.size(); ++k) {
				const QString label = QString::fromStdString(bi->second[k]);
				const int band = (int)k + 1;
				rows.push_back({label, [s, owner, band, label, ctx](const QPoint &g) {
					QMenu m;
					QAction *load = m.addAction("Load band");
					if (m.exec(g) != load || !ctx || !g_juliaBandRow) return;
					QTimer::singleShot(0, ctx, [s, owner, band, label]() {
						if (!sceneAlive(s) || !g_juliaBandRow) return;
						showBusyDialog(QString("Loading %1…").arg(label).toUtf8().constData());
						g_juliaBandRow(s, owner.c_str(), band);
						closeBusyDialog();
					});
				}});
				tips.push_back("<qt><nobr><b>Band " + QString::number(band) + ": " + label.toHtmlEscaped() + "</b></nobr>" +
				               (bandFile.isEmpty() ? QString() :
				                "<br>Stored in the file <nobr><b>" + QFileInfo(bandFile).fileName().toHtmlEscaped() + "</b></nobr>" +
				                "<br>in the folder <nobr>" + QFileInfo(bandFile).absolutePath().toHtmlEscaped() + "</nobr>" +
				                "<br>(not in memory: Load band reads it from that file)") +
				               "<br>Click for Load band</qt>");
			}
		std::vector<int> icons(rows.size(), (int)IC_Image);
		// The TABLES the element carries (s->srcTables: an HLS cube's time series), in memory in the host.
		// Same row kind, a curve icon: Show table / Plot / Save as, each handed to the host (g_juliaTableRow).
		auto ti = s->srcTables.find(owner);
		if (ti != s->srcTables.end())
			for (size_t k = 0; k < ti->second.size(); ++k) {
				const QString label = QString::fromStdString(ti->second[k]);
				const int tbl = (int)k + 1;
				rows.push_back({label, [s, owner, tbl, label, ctx](const QPoint &g) {
					QMenu m;
					QAction *show = m.addAction("Show table");
					QAction *plot = m.addAction("Plot in the X,Y tool");
					QAction *save = m.addAction("Save as…");
					QAction *got = m.exec(g);
					const int action = got == show ? 1 : got == plot ? 2 : got == save ? 3 : 0;
					if (!action || !ctx || !g_juliaTableRow) return;
					QTimer::singleShot(0, ctx, [s, owner, tbl, action]() {
						if (!sceneAlive(s) || !g_juliaTableRow) return;
						g_juliaTableRow(s, owner.c_str(), tbl, action);
					});
				}});
				icons.push_back((int)IC_Profile);
				tips.push_back("<qt><nobr><b>" + label.toHtmlEscaped() + "</b></nobr>" +
				               "<br>Kept in memory with this element" +
				               "<br>Click for Show table / Plot in the X,Y tool / Save as</qt>");
			}
		for (size_t r = 0; r < rows.size(); ++r) {
			std::function<void(const QPoint&)> menu = rows[r].second;
			QWidget *row = new QWidget(tree);
			QHBoxLayout *h = new QHBoxLayout(row);
			h->setContentsMargins(0, 1, 0, 1);
			h->setSpacing(5);
			QLabel *icon = new QLabel(row);
			icon->setPixmap(makeObjectIcon(icons[r]));
			icon->setProperty("iconKind", icons[r]);
			ClickableLabel *text = new ClickableLabel(rows[r].first, row);
			icon->setToolTip(tips[r]);
			text->setToolTip(tips[r]);
			text->setCursor(Qt::PointingHandCursor);
			text->onClick = menu;
			text->onRightClick = menu;
			h->addWidget(icon, 0);
			h->addWidget(text, 1);
			QTreeWidgetItem *item = new QTreeWidgetItem();
			if (curParent) curParent->addChild(item); else tree->addTopLevelItem(item);
			tree->setItemWidget(item, 0, row);
		}
	};

	// ── AQUAMOTO FILE WRAPPER ── every variable loaded from the open tsunami netCDF -- the composited
	// water/land surface below, PLUS bathymetry and any other static grid loaded alongside it as an
	// extra -- nests under ONE collapsible parent named after the file: each variable gets its own
	// group, all hosted in the main group for the file. Scoped to the WINDOW being an Aquamoto one
	// (sceneIsAquamoto -- never the per-frame texture flag), so the tree is the same in 2-D and 3-D.
	const bool aquaWrap = sceneIsAquamoto(s);
	// A GROUP'S BOX IS THE OR OF WHAT ITS ROWS SHOW (SACRED_LAW.md, group-uncheck law) — one function
	// per kind of group, used by the group's own row AND by any row above it, so a container can never
	// read a state its children do not display.
	auto extraGrpOn = [&](const ExtraObj &ex) -> bool {
		vtkProp3D *a = ex.actor.Get();
		const bool v = a && a->GetVisibility() != 0;
		return ex.isImage ? (v || ex.ax.shown || (ex.palette.n > 0 && ex.palette.show))
		                  : (v || ex.ax.shown || ((!ex.isMesh || ex.vol) && ex.showBar) ||
		                     (ex.drape && ex.drape->GetVisibility() != 0));
	};
	// The base relief group. The two Aquamoto colour-bar rows show their bar ACTORS (one of the pair
	// is up at a time), so the group reads the actors too. It used to read the `aquaLandShowBar` FLAG,
	// which stays true while the Land row shows unchecked: the uncheck cascade skipped that
	// already-unchecked row, the flag survived, and the `z` box came back checked — two clicks.
	auto baseGrpOnOf = [&](vtkProp3D *sp) -> bool {
		if (!sp) return false;
		const bool aquaBarsOn = aquaWaterBarOn() ||
		                        (s->aquaLandBar && s->aquaLandBar->GetVisibility() != 0);
		return sp->GetVisibility() != 0 || s->baseAxes.shown ||
		       (s->drape && s->drape->GetVisibility() != 0) ||
		       (aquaWrap ? aquaBarsOn : s->surfShowBar);
	};
	// In an Aquamoto window the FILE's own elements (tagged with its name by the loader,
	// ExtraObj::owner) go inside the file wrapper; everything else comes after it, at top level.
	const std::string aquaFile = aquaWrap ? s->surfName : std::string();
	auto inFile = [&](const ExtraObj &ex) { return aquaWrap && !aquaFile.empty() && ex.owner == aquaFile; };
	if (aquaWrap) {
		const QString fileNm = s->surfName.empty() ? QString("Tsunami") : QString::fromStdString(s->surfName);
		// The FILE row's box is the OR of its children — the tank group and the file's own elements —
		// never a constant `true`, which left it checked over a file whose every row was off.
		bool fileOn = !s->imageOnly && baseGrpOnOf(surfProp(s));
		for (const auto &ex : s->extras) if (inFile(ex) && extraGrpOn(ex)) fileOn = true;
		// This row is the FILE, not the z surface: its own menu, whose Remove takes every child
		// (aquaRemoveFileGroup). Borrowing surfaceObjectMenu left the other variables behind.
		beginGroupHandle(fileNm, IC_Surface, fileOn,
		        [s](const QPoint &g) { aquaFileObjectMenu(s, g); },
		        [s](const QPoint &g) { aquaFileObjectMenu(s, g); },
		        "Every variable loaded from this file · right-click to remove the whole file");
	}

	// ── GRID GROUPS ── each grid = [surface][drape?][colorbar][axes], split by a light rule. A bare
	// image (view_image) is its own group (image row + axes). Non-grid objects follow, after a rule.
	if (!s->imageOnly && s->surfCloud) {
		// A POINT CLOUD is not a grid: its own icon, its own menus (no grid Save / grdinfo / stacking),
		// a "Points" row for the point properties, and the colour bar + axes it really owns.
		if (vtkProp3D *sp = surfProp(s)) {
			const QString nm = s->surfName.empty() ? QString("Point cloud") : QString::fromStdString(s->surfName);
			beginGroupHandle(nm, IC_Cloud, baseGrpOnOf(sp),
			        [s](const QPoint &g) { cloudObjectMenu(s, g); },
			        [s](const QPoint &g) { cloudObjectMenu(s, g); },
			        "Checkbox toggles the whole group · click for Info / Remove",
			        /*startFolded=*/true);
			makeRow("Points", IC_Cloud, sp->GetVisibility() != 0,
			        [s, sp](bool on) { sp->SetVisibility(on ? 1 : 0); refreshGridColorbar(s); },
			        [s](const QPoint &g) { cloudPointsMenu(s, g); },
			        "Click for point size / shape / colour",
			        [s](const QPoint &g) { cloudPointsMenu(s, g); });
			colorbarRow(&s->surfShowBar, -1);
			axesRow(&s->baseAxes);
			endGroup();
		}
	}
	else if (!s->imageOnly) {
		if (vtkProp3D *sp = surfProp(s)) {                  // base relief grid group — header IS the surface handle
			const QString nm = (aquaWrap && !s->aquaVarLabel.empty()) ? QString::fromStdString(s->aquaVarLabel)
			                  : s->surfName.empty() ? QString("Surface") : QString::fromStdString(s->surfName);
			// The CONTAINER's box says whether ANY part of the group is on — surface, drape, colour bar
			// or axes. Reading only the surface actor made it lie the moment the Surface child row was
			// unchecked on its own (bar + axes still up, container drawn empty), and the next rebuild
			// then dragged every child's box down with it. Its toggle still cascades to every child.
			const bool baseVis = sp->GetVisibility() != 0;
			const bool baseGrpOn = baseGrpOnOf(sp);    // what its rows show — see baseGrpOnOf
			// Declared under a grid master (gmtvtk_set_grid_group_h): the SAME group, parented to it.
			QTreeWidgetItem *baseMasterSave = curParent;
			if (!aquaWrap)
				if (QTreeWidgetItem *mi = masterItemFor(s->surfName)) curParent = mi;
			beginGroupHandle(nm, IC_Surface, baseGrpOn,
			        nullptr,                                              // container does NOT fold the Shading dock (the Surface leaf does)
			        [s](const QPoint &g) { if (s->fvTrueScale) baseMeshObjectMenu(s, g); else surfaceObjectMenu(s, g); },
			        "Checkbox toggles the whole group · right-click for save / stacking · double-click to rename",
			        /*startFolded=*/true,                                 // just the grid row until opened
			        [s]() { rasterRenamePrompt(s, s->surfName, true); });
			// A grid held as a flat picture (layerImgMode) IS its surface: the texture on its quad is the
			// grid's own shaded colours. A shaded grid has no "Image drape" row — the Surface row is it,
			// shows the picture's state and shows/hides the picture with the quad.
			const bool ownPicture = s->layerImgMode && s->drape;
			const bool surfVis = ownPicture ? (baseVis || s->drape->GetVisibility() != 0) : baseVis;
			makeRow("Surface", IC_Surface, surfVis,                      // Surface leaf handle kept as a child
			        [s, sp](bool on) {
			            sp->SetVisibility(on ? 1 : 0);
			            if (s->layerImgMode && s->drape) s->drape->SetVisibility(on ? 1 : 0);
			            refreshGridColorbar(s); },
			        [s](const QPoint&) { toggleShadingFold(s); },
			        "Left-click to fold / un-fold the Shading panel · right-click for save / stacking",
			        [s](const QPoint &g) { if (s->fvTrueScale) baseMeshObjectMenu(s, g); else surfaceObjectMenu(s, g); });
			if (s->drape && !ownPicture) addRow(QString("Image drape"), s->drape, IC_Image);   // a real image draped on the grid
			// Each child row draws ITS OWN state. Hiding the base surface as part of a LAYER transition
			// (SACRED_LAW.md's "uncheck the source" when a derived result replaces it) switches these
			// flags off for real, at the transition (baseLayerSetVisible), so the rows come up unchecked
			// without this builder having to second-guess them from the surface actor.
			if (aquaWrap) {                      // Aquamoto: same file group, but each variable's row is
				                                  // its OWN independent handle -- never merged into one
				                                  // combined label/row (that would mix variables together).
				aquaWaterColorbarRow();
				aquaLandColorbarRow();
			} else {
				if (!s->fvTrueScale) colorbarRow(&s->surfShowBar, -1);    // base relief grid (a base MESH has none, like an extra mesh)
			}
			axesRow(&s->baseAxes);               // the BASE raster's OWN set
			sourceFileRows(s->surfName);
			endGroup();
			curParent = baseMasterSave;
		}
	} else if (s->drape) {                                  // bare image (view_image) group — header IS the image handle
		const QString nm = s->surfName.empty() ? QString("Image") : QString::fromStdString(s->surfName);
		vtkProp3D *dp = s->drape;
		// The window's own image: THE image menu, the same one every other image handle opens.
		std::function<void(const QPoint&)> imgMenu = [s](const QPoint &g) { imageHandleMenu(s, -1, g); };
		const bool imgVis   = dp->GetVisibility() != 0;
		const bool imgGrpOn = imgVis || s->baseAxes.shown || (s->palette.n > 0 && s->palette.show);
		// a MASK (two states, flagged by the host: gmtvtk_set_mask_flag_h) wears the mask icon
		const int imgIcon = (s->maskNames.count(s->surfName) || s->maskNames.count(std::string())) ? IC_Mask : IC_Image;
		// Declared under a raster master (gmtvtk_set_grid_group_h): the SAME group, parented to it.
		QTreeWidgetItem *imgMasterSave = curParent;
		if (QTreeWidgetItem *mi = masterItemFor(s->surfName)) curParent = mi;
		beginGroupHandle(nm, imgIcon, imgGrpOn,
		        imgMenu, imgMenu,
		        "Left- or right-click for properties (save / remove)",
		        // FOLDED, like every other image and grid group. Three bands opened the same way came up
		        // as one EXPANDED group (the first, the window's base image) and two folded ones — one
		        // operation behaving differently for one element (SACRED_LAW.md).
		        /*startFolded=*/!(s->streamBaseNames.count(s->surfName) || s->streamBaseNames.count(std::string())),   // a Streaming Earth opens: its Projection row in sight
		        [s]() { rasterRenamePrompt(s, s->surfName, true); });   // double-click: rename
		// The picture is the drape AND the base surface it lies on: one element, one switch. Hiding the
		// drape alone left the base mesh on screen in its placeholder CPT colour (a red plate).
		if (s->streamBaseNames.count(s->surfName) || s->streamBaseNames.count(std::string())) {   // a Streaming Earth: its layer IS the streamed tiles
			makeRow("Streamed imagery", IC_Image, s->baseAxes.shown, [s](bool on) { baseLayerSetVisible(s, on); rebuildAxisLabels(s); },
			        nullptr, "Show / hide the streamed tiles");
			streamProjRow(s->surfName);
		}
		else
		makeRow("Image", imgIcon, imgVis,                           // Image leaf handle kept as a child
		        [s, dp](bool on) {
			        dp->SetVisibility(on ? 1 : 0);
			        for (vtkActor *a : surfActors(s)) a->SetVisibility(on ? 1 : 0);
		        }, nullptr,
		        "Right-click for properties (save / remove)", imgMenu);
		if (s->palette.n > 0) paletteRow(&s->palette, s->surfName);
		axesRow(&s->baseAxes);                             // the primary IMAGE's OWN set
		sourceFileRows(s->surfName);
		endGroup();
		curParent = imgMasterSave;
	}

	// Dropped grids / images: one group each. In an Aquamoto window the FILE's own elements (tagged
	// with its name by the loader, ExtraObj::owner) go inside the file wrapper; everything else comes
	// after it, at top level. Placement used to be by POSITION — every extra in the window landed in
	// the tsunami file's group, and that group's Remove deleted them all.
	auto emitExtra = [&](ExtraObj &ex) {
		const QString nm = QString::fromStdString(ex.name);
		// A grid declared under a grid master (gmtvtk_set_grid_group_h): the SAME group, parented to it.
		QTreeWidgetItem *exMasterSave = curParent;
		if (!inFile(ex))
			if (QTreeWidgetItem *mi = masterItemFor(ex.name)) curParent = mi;
		if (ex.isImage) {                                  // dropped image group — header IS the image handle
			vtkProp3D *a = ex.actor.Get();
			const int imgIcon = s->maskNames.count(ex.name) ? IC_Mask : IC_Image;   // a mask wears the mask icon
			beginGroupHandle(nm, imgIcon, extraGrpOn(ex),
			        [s, a](const QPoint &g) { imageObjectMenu(s, a, g); },
			        [s, a](const QPoint &g) { imageObjectMenu(s, a, g); },
			        "Left- or right-click for image properties (incl. Save)",
			        // FOLDED, exactly like the dropped-GRID group below. An extra's group is one row until
			        // the user opens it; only the image branch was missing the flag, so a tsunami file's
			        // byte masks (LongBeach / ShortBeach) arrived expanded while its bathymetry arrived
			        // folded — one operation behaving differently for one element type (SACRED_LAW.md).
			        // `objExpanded` still remembers whatever the user opens afterwards.
			        /*startFolded=*/!s->streamBaseNames.count(ex.name),   // a Streaming Earth opens: its Projection row in sight
			        [s, en = ex.name]() { rasterRenamePrompt(s, en, false); });   // double-click: rename
			if (s->streamBaseNames.count(ex.name)) {                           // a Streaming Earth: its layer IS the streamed tiles
				makeRow("Streamed imagery", IC_Image, ex.ax.shown,
				        [s, en = ex.name](bool on) { for (auto &e2 : s->extras) if (e2.name == en) rasterLayerSetVisible(s, e2, on); rebuildAxisLabels(s); },
				        nullptr, "Show / hide the streamed tiles");
				streamProjRow(ex.name);
			}
			else
			makeRow("Image", imgIcon, a && a->GetVisibility() != 0,    // Image leaf handle kept as a child
			        [a](bool on) { if (a) a->SetVisibility(on ? 1 : 0); },
			        [s, a](const QPoint &g) { imageObjectMenu(s, a, g); },
			        "Left- or right-click for image properties (incl. Save)",
			        [s, a](const QPoint &g) { imageObjectMenu(s, a, g); });
			if (ex.palette.n > 0) paletteRow(&ex.palette, ex.name);
			axesRow(&ex.ax);                         // THIS image's OWN set
		} else {                                           // dropped grid group — header mirrors the surface handle
			vtkProp3D *a = ex.actor.Get();
			const bool gvis = a && a->GetVisibility() != 0;
			const int gic = ex.isIso ? IC_Iso : IC_Surface;
			beginGroupHandle(nm, gic, extraGrpOn(ex),
			        nullptr,                                               // container does NOT fold the Shading dock (the Surface leaf does)
			        [s, a, mesh = ex.isMesh](const QPoint &g) { if (mesh) extraMeshObjectMenu(s, a, g); else gridObjectMenu(s, a, g); },  // right-click: save / delete
			        "Checkbox toggles the whole group · right-click to save / delete · double-click to rename",
			        /*startFolded=*/true,                                  // just the grid row until opened
			        [s, en = ex.name]() { rasterRenamePrompt(s, en, false); });
			makeRow("Surface", gic, gvis,                                 // Surface leaf handle kept as a child
			        [s, a](bool on) { if (a) a->SetVisibility(on ? 1 : 0); refreshGridColorbar(s); },
			        [s](const QPoint&) { toggleShadingFold(s); },
			        "Left-click for Shading · right-click to save / delete",
			        [s, a, mesh = ex.isMesh](const QPoint &g) { if (mesh) extraMeshObjectMenu(s, a, g); else gridObjectMenu(s, a, g); });
			if (ex.drape) addRow("Image drape", ex.drape, IC_Image);
			// A MESH layer (VTK .vtp/.vtu surface, GMTfv solid) carries no z data layer and no LUT, so
			// it never resolves as the active grid -- a Color Bar row would be permanently inert. Every
			// other row is identical to a grid's. A VOLUME is the exception that is no exception: it IS
			// coloured by its values through its own CPT and owns the colour bar (resolveActiveGrid), so
			// it gets the SAME Color Bar row a grid gets.
			if (!ex.isMesh || ex.vol) colorbarRow(&ex.showBar, ex.tag);   // resolve by the grid's UNIQUE tag, not its (shifting) index
			axesRow(&ex.ax);                         // THIS grid/mesh's OWN set
		}
		sourceFileRows(ex.name);
		endGroup();
		curParent = exMasterSave;
	};
	for (auto &ex : s->extras) if (inFile(ex)) emitExtra(ex);

	if (aquaWrap) endGroup();   // close the per-file wrapper opened above

	for (auto &ex : s->extras) if (!inFile(ex)) emitExtra(ex);

	// ── OTHER OBJECTS ── lines / points / curtains / polygons / text / profile (top-level rows; a fault
	// with planes becomes its own group, see below).
	QString ovlGroupOpen;                                // name of the currently-open overlay-group node (empty = none)
	QTreeWidgetItem *ovlMasterSave = nullptr;            // curParent to restore when a MASTERED group closes
	// THE symbol-layer row builder, one copy, called from two places: the overlay loop below (which
	// emits a mastered element's symbol rows right after its own, so one satellite reads track-then-
	// body instead of the panel listing every track and then every body) and the symbols loop further
	// down, for every layer the first pass did not claim. `symShown` is what keeps them from being
	// built twice — never a second builder, and never a re-parenting pass afterwards (the rows carry
	// per-item widgets, and lifting one out with takeChild destroys its widget).
	std::set<const SymbolLayer *> symShown;
	auto emitSymbolRow = [&](SymbolLayer &sl, const QString &label = QString()) {
		vtkActor *a = sl.actor.Get();
		makeRow(label.isEmpty() ? QString::fromStdString(sl.name) : label, IC_Points,
		        a && a->GetVisibility() != 0,
		        [a](bool on) { if (a) a->SetVisibility(on ? 1 : 0); },
		        [s, a](const QPoint &g) { symbolLayerMenu(s, a, g); },
		        "Left-click for symbol properties");
		symShown.insert(&sl);
	};
	for (auto &ov : s->overlays) {
		// Overlays sharing a non-empty groupName (e.g. Geography > Plate boundaries' 7 boundary-type
		// layers, added back-to-back in one batch) fold under ONE collapsible parent row instead of
		// flooding the list -- same consecutive-run fold the slip-model patches use above. The
		// container's own checkbox cascades to every child row's checkbox via beginGroupHandle's
		// existing toggle handler, so unchecking the group hides every member (SACRED_LAW: group-
		// uncheck cascades to every child, full stop).
		if (!ovlGroupOpen.isEmpty() && QString::fromStdString(ov.groupName) != ovlGroupOpen) {
			endGroup();  ovlGroupOpen.clear();
			if (ovlMasterSave) { curParent = ovlMasterSave; ovlMasterSave = nullptr; }
		}
		if (!ov.groupName.empty() && ovlGroupOpen.isEmpty()) {
			const std::string gn = ov.groupName;
			// Declared as part of a bigger plot? Then this group is a CHILD of that plot's master row.
			if (QTreeWidgetItem *mi = masterItemFor(gn)) { ovlMasterSave = curParent; curParent = mi; }
			const bool cptable = ov.cptColorable;      // a group of per-level lines (contours)
			const std::string vwKey = ov.vwKey;        // a Vector Wizard trace: saveable as SVG/EPS/PDF/DEF
			// ONE menu on both buttons — left-click properties and right-click context are the same
			// thing, so they are the same lambda (never two look-alikes).
			auto grpMenu = [s, gn, cptable, vwKey](const QPoint &g) {
				QMenu m(s->widget);
				QAction *aCpt = nullptr, *aBlack = nullptr;
				// A group of MB-System navigation tracks: mbgrdviz's Action menu editors, on every track
				// of the group (each submenu item does its own work, so `pick` matches nothing below).
				addMbSystemMenu(m, lineGroupMbNavs(s, gn), s->win, lineGroupMbFiles(s, gn), s);
				QAction *aVw = vwKey.empty() ? nullptr : m.addAction("Save as SVG / EPS / PDF / DEF…");
				if (aVw) m.addSeparator();
				if (cptable) {
					// Each line of this group IS one value of the grid, so it can be painted with the
					// value's own colour out of the grid's colormap. The colours live with the grid on
					// the Julia side, so ask there (it calls back through gmtvtk_set_overlay_style_h).
					aCpt   = m.addAction("Color by grid colormap");
					aBlack = m.addAction("Single color (black)");
					m.addSeparator();
				}
				// Clamp/unclamp the WHOLE group in one click — "Plate boundaries PB" is seven layers,
				// and draping them one row at a time is not a thing anyone should have to do. Applied
				// by TAG through lineGroupSetClamped, which loops over the same lineSetClamped a single
				// row uses (per-group ops apply by tag, and never a second implementation).
				QAction *aClamp = nullptr;
				const bool guide = lineGroupIsGuide(s, gn);   // a tool's guide lines: no clamp, no names
				if (!guide && lineGroupCanClamp(s, gn)) {
					aClamp = m.addAction("Clamp to ground");
					aClamp->setCheckable(true);
					aClamp->setChecked(lineGroupIsClamped(s, gn));
					aClamp->setToolTip("Drape every line of this group on the surface below it");
					m.addSeparator();
				}
				// Plot every member's own name (GADM's provinces, a plate-boundary set) in one click —
				// by TAG, through the same overlayToggleNames a single row uses.
				QAction *aNames = nullptr;
				if (!guide && lineGroupHasNames(s, gn)) {
					aNames = m.addAction("Show names");
					aNames->setCheckable(true);
					aNames->setChecked(lineGroupNamesShown(s, gn));
					aNames->setToolTip("Plot the name of every element of this group at its centre");
					m.addSeparator();
				}
				// The master handle's own name. Renaming re-tags every member in one go
				// (lineGroupRename), which is what keeps them ONE group.
				QAction *aRen = m.addAction("Rename…");
				QAction *aRem = m.addAction("Remove");
				QAction *pick = m.exec(g);
				if (aVw && pick == aVw) { vwSaveProduct(s, vwKey); return; }
				if (pick == aRen) { lineGroupRenamePrompt(s, gn); return; }
				if (pick == aRem) { overlayDeleteGroup(s, gn); return; }
				if (aClamp && pick == aClamp) { lineGroupSetClamped(s, gn, aClamp->isChecked()); return; }
				if (aNames && pick == aNames) { lineGroupSetNames(s, gn, aNames->isChecked()); return; }
				if (!pick || !g_juliaEval) return;
				if (pick == aCpt || pick == aBlack) {
					const QString cmd = QString("InteractiveGMT._contour_color_by_cpt(Ptr{Cvoid}(UInt(%1)),%2)")
						.arg((qulonglong)reinterpret_cast<uintptr_t>(s)).arg(pick == aCpt ? 1 : 0);
					static std::vector<char> buf(1 << 12);
					int n = g_juliaEval(s, cmd.toStdString().c_str(), buf.data(), (int)buf.size());
					if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
				}
			};
			// Start FOLDED, like a grid's group: a contour set is 20+ levels, and a group that unfurls
			// on every rebuild buries everything else in the panel. s->objExpanded still remembers any
			// group the user opens by hand.
			// DOUBLE-CLICK RENAMES the master handle — the same prompt its "Rename…" item opens, so the
			// gesture and the menu are one function, never two look-alikes.
			beginGroupHandle(QString::fromStdString(ov.groupName), IC_Line,
			                 ov.actor && ov.actor->GetVisibility() != 0, grpMenu, grpMenu,
			                 "Click for group properties (colors, Remove); double-click to rename",
			                 /*startFolded=*/true, [s, gn = ov.groupName]() { lineGroupRenamePrompt(s, gn); });
			ovlGroupOpen = QString::fromStdString(ov.groupName);
		}
		// popupLineObjectMenu handles LK_Overlay for EITHER mode already (Convert to points/line +
		// Delete) -- gating &lr to line-mode only left every points-mode overlay (a SHAPENC Point
		// ensemble, a dropped x,y table converted via "Convert to points", ...) with NO context menu
		// at all: no properties, no Delete, not even the "Left-click for properties" tooltip. Every
		// Scene Objects element needs a working properties/Remove menu (SACRED_LAW.md); this was the
		// one row builder that silently dropped it for one sub-kind of the SAME element type.
		// An overlay that owns a label batch ("Show point labels") becomes the PARENT of it: the row
		// stays the element's own handle (beginGroupHandle's header IS a full handle, same checkbox,
		// same properties menu addRow would have given it) and the labels hang UNDER it as "Labels".
		// Never a sibling "<name> (labels)" row next to it — a thing that belongs to an element is a
		// sub-handle of that element (SACRED_LAW.md, Scene Objects registration law).
		const std::string lgn = ov.labelsGroup;
		bool hasLabels = false;
		if (!lgn.empty())
			for (auto &t : s->texts)
				if (t.groupName == lgn && t.mecaEvent < 0 && t.actor) { hasLabels = true; break; }
		// An UNGROUPED overlay declared as part of a bigger plot — a satellite TRACK, whose master is
		// "Satellites" and which shares its name with the spacecraft body standing on it — is a CHILD of
		// that master row, exactly as a symbol layer already is below. Same row, same builder, different
		// parent: no intermediate group node is invented for it, so the two rows of one satellite end up
		// siblings under the master, each with its own checkbox.
		// The flag is what says "this row was re-parented", NEVER the saved pointer: at top level
		// curParent IS null, so testing the pointer made the first mastered element look un-parented —
		// it then skipped its own symbol rows AND never restored curParent, leaving every later element
		// nested by accident.
		QTreeWidgetItem *ovSaveParent = curParent;
		bool ovReparented = false;
		if (ov.groupName.empty())
			if (QTreeWidgetItem *mi = masterItemFor(ov.name)) { curParent = mi; ovReparented = true; }
		// An element of a mastered plot that also owns SYMBOL layers of the same name is ONE OBJECT
		// DRAWN IN TWO PARTS — a satellite: its track, and the spacecraft standing on it. It becomes a
		// GROUP HANDLE named for the object, with one row per part, so the object can be switched as a
		// whole from its own row and each part switched on its own underneath. The group's Remove takes
		// BOTH parts (SACRED_LAW.md: killing a handle kills its descendants), and its checkbox cascades
		// to both through beginGroupHandle's own toggle handler (group-uncheck law).
		std::vector<SymbolLayer *> parts;
		if (ovReparented)
			for (auto &sl : s->symbols)
				if (sl.name == ov.name && !symShown.count(&sl)) parts.push_back(&sl);
		auto emitOwnSymbols = [&]() {
			for (SymbolLayer *p : parts) emitSymbolRow(*p);
		};
		LineRef lr{ LK_Overlay, ov.actor };
		if (!parts.empty() && !hasLabels) {
			const std::string on2 = ov.name;
			// Whatever ELSE this satellite has put in the scene under its own name: the ground-coverage
			// swath is a polygon group called "<name> swath" (satellite.jl's `_sat_cover_group`). It is a
			// PART of this object like the track and the body, so it belongs to this row's own visibility,
			// its own Remove, and — through the declaration below — inside this group in the tree.
			const std::string covGrp = on2 + " swath";
			// ONE menu on both buttons — the properties click and the context click are the same thing.
			auto objMenu = [s, on2, covGrp](const QPoint &g) {
				QMenu m(s->widget);
				QAction *rem = m.addAction("Remove");
				if (m.exec(g) != rem) return;
				// By TAG, every kind, in ONE call — the same deleter every other group Remove uses.
				// A group's Remove takes its descendants (SACRED_LAW.md), swath included.
				sceneDeleteGroup(s, { GroupChild(GroupChild::Overlays,    on2),
				                      GroupChild(GroupChild::SymbolLayer, on2),
				                      GroupChild(GroupChild::Polygons,    covGrp) });
			};
			bool anyVis = (ov.actor && ov.actor->GetVisibility() != 0);
			for (SymbolLayer *p : parts)
				if (p->actor && p->actor->GetVisibility()) anyVis = true;
			for (const auto &pg : s->polys)
				if (pg.groupName == covGrp && ((pg.line && pg.line->GetVisibility() != 0) ||
				                               (pg.fill && pg.fill->GetVisibility() != 0))) { anyVis = true; break; }
			QTreeWidgetItem *objGrp =
				beginGroupHandle(QString::fromStdString(ov.name), ov.mode == 1 ? IC_Line : IC_Points, anyVis,
				                 objMenu, objMenu,
				                 "This satellite — click for Remove (takes every part of it)",
				                 /*startFolded=*/true);
			addRow("Track", ov.actor, ov.mode == 1 ? IC_Line : IC_Points, &lr);
			for (SymbolLayer *p : parts) emitSymbolRow(*p, QStringLiteral("Spacecraft"));
			endGroup();
			// Declared AFTER the row exists: the polygon pass runs later and resolves "<name> swath" to
			// this very item, so the swath lands as a BROTHER of Track and Spacecraft.
			objItems[on2] = objGrp;
			if (ovReparented) curParent = ovSaveParent;
			continue;
		}
		if (!hasLabels) {
			addRow(QString::fromStdString(ov.name), ov.actor, ov.mode == 1 ? IC_Line : IC_Points, &lr);
			emitOwnSymbols();
			if (ovReparented) curParent = ovSaveParent;
			continue;
		}
		const QString onm = QString::fromStdString(ov.name);
		LineRef ref = lr;
		auto ovMenu = [s, ref, onm](const QPoint &g) { popupLineObjectMenu(s, ref, onm, g); };
		beginGroupHandle(onm, ov.mode == 1 ? IC_Line : IC_Points,
		                 ov.actor && ov.actor->GetVisibility() != 0, ovMenu, ovMenu,
		                 "Left-click for properties, double-click to rename", /*startFolded=*/true,
		                 [s, ref]() { lineRenamePrompt(s, ref); });
		bool labVis = false;
		for (auto &t : s->texts)
			if (t.groupName == lgn && t.mecaEvent < 0 && t.actor && t.actor->GetVisibility()) labVis = true;
		makeRow("Labels", IC_Text, labVis,
		        [s, lgn](bool on) {
		        	for (auto &t : s->texts)
		        		if (t.groupName == lgn && t.mecaEvent < 0 && t.actor)
		        			t.actor->SetVisibility(on ? 1 : 0);
		        },
		        textBatchMenu(s, lgn), "Left-click for label properties");
		endGroup();
		emitOwnSymbols();                     // …after the element's own group node, still under the master
		if (ovReparented) curParent = ovSaveParent;
	}
	if (!ovlGroupOpen.isEmpty()) endGroup();
	if (ovlMasterSave) { curParent = ovlMasterSave; ovlMasterSave = nullptr; }   // leave the master row
	for (auto &sl : s->symbols) {                        // screen-constant symbol layers (props menu)
		if (symShown.count(&sl)) continue;               // already placed beside the element it belongs to
		// A symbol layer declared as part of a bigger plot (the sub-solar marker of "Sun and
		// terminators") is a CHILD of that plot's master row -- same row, different parent.
		QTreeWidgetItem *save = curParent;
		if (QTreeWidgetItem *mi = masterItemFor(sl.name)) curParent = mi;
		emitSymbolRow(sl);
		curParent = save;
	}
	for (auto &cu : s->curtains) {
		// A picture sheet of a stack hangs under the stack's master row (masterItemFor, the same
		// declaration symbol layers use); a plain curtain stays a top-level row.
		QTreeWidgetItem *save = curParent;
		if (!cu.groupName.empty())
			if (QTreeWidgetItem *mi = masterItemFor(cu.name)) curParent = mi;
		addRow(QString::fromStdString(cu.name), cu.actor, IC_Curtain);
		curParent = save;
	}
	QString slipGroupOpen;                               // name of the currently-open slip-patch group node (empty = none)
	QTreeWidgetItem *polyMasterSave = nullptr;           // curParent to restore when a MASTERED group closes
	std::set<std::string> mecaGroupsShown;               // focal-mechanism groupNames already given their ONE row
	for (auto &pg : s->polys) {                          // user-drawn polygons / polylines / rects / circles
		// Focal-mechanism beachball patches (comp/dilat/rim-ring, dozens to hundreds per catalog) get
		// NO individual rows at all — just ONE row per batch (groupName), first time it's seen. Left-
		// click opens the colours/outline properties dialog; right-click offers Remove.
		if (pg.isMeca) {
			if (mecaGroupsShown.insert(pg.groupName).second) {
				const QString gname = QString::fromStdString(pg.groupName);
				// A ball's rim/nodal-plane STROKE is `p.line` (mecaBuildLines), a SEPARATE actor from the
				// comp/dilat FILL (`p.fill`, mecaBuildPatch) — scan the whole group for either, so the row's
				// checkbox is never stuck unchecked just because the first-seen patch is line-only.
				bool vis = false;
				for (auto &p : s->polys) if (p.isMeca && p.groupName == pg.groupName &&
				                              ((p.fill && p.fill->GetVisibility() != 0) || (p.line && p.line->GetVisibility() != 0))) { vis = true; break; }
				makeRow(gname, IC_Beachball, vis,
				        [s, gname](bool on) {
				            const std::string gn = gname.toStdString();
				            for (auto &p : s->polys) if (p.isMeca && p.groupName == gn) {
				                if (p.fill) p.fill->SetVisibility(on ? 1 : 0);
				                if (p.line) p.line->SetVisibility(on ? 1 : 0);
				            }
				        },
				        [s, gname](const QPoint &g) { mecaGroupPropsDialog(s, gname, g); },
				        "Left-click for properties (colours, outline) · right-click to remove",
				        [s, gname](const QPoint &g) {
				            QMenu m(s->widget);
				            QAction *aRem = m.addAction("Remove");
				            if (m.exec(g) == aRem) deleteMecaGroup(s, gname);
				        });
			}
			continue;
		}
		// Slip-model patches (Import Model Slip) carry a groupName: fold every consecutive patch that
		// shares it under ONE collapsible parent node so 100s of patches don't flood the panel as a flat
		// list. Close the open group when the run ends or the name changes.
		if (!slipGroupOpen.isEmpty() && QString::fromStdString(pg.groupName) != slipGroupOpen) {
			endGroup();  slipGroupOpen.clear();
			if (polyMasterSave) { curParent = polyMasterSave; polyMasterSave = nullptr; }
		}
		if (!pg.groupName.empty() && slipGroupOpen.isEmpty()) {
			// Part of a bigger plot (the night polygons of "Sun and terminators")? -> under its master.
			if (QTreeWidgetItem *mi = masterItemFor(pg.groupName)) { polyMasterSave = curParent; curParent = mi; }
			beginSlipGroup(QString::fromStdString(pg.groupName), IC_Rect);
			slipGroupOpen = QString::fromStdString(pg.groupName);
		}
		LineRef lr{ LK_Polygon, pg.line };
		const QString nm = QString::fromStdString(pg.name);   // name is prefixed per type by polyFinalize
		// Icon by SHAPE, gated on vertex count for open chains (a 2-point line is a LINE, not a
		// polyline/polygon): fault/line with 2 vertices -> straight-line icon; >2 -> polyline icon.
		// Closed rings -> rect / circle / polygon.
		int ic = pg.isFault              ? (pg.v.size() > 2 ? IC_Polyline : IC_StraightLine)
		       : !pg.groupName.empty()   ? IC_Rect      // slip-model patches are rectangles, not generic polygons
		       : pg.nestKind == 1        ? IC_NestRect
		       : pg.isLineArea           ? IC_LineArea
		       : pg.isArrow              ? IC_Arrow
		       : !pg.closed              ? (pg.v.size() > 2 ? IC_Polyline : IC_StraightLine)
		       : nm.startsWith("rect")   ? IC_Rect
		       : nm.startsWith("circle") ? IC_Circle
		                                 : IC_Polygon;
		// A fault that carries a surface-projection and/or a 3-D plane becomes its OWN collapsible group
		// (trace + surface projection + fault plane as children). A bare 2-point trace stays a top-level row.
		const bool faultGroup = pg.isFault && (pg.faultPlane || pg.faultPlane3D);
		if (faultGroup) {                                   // container checkbox toggles trace + projection + plane at once
			LineRef cref = lr; QString cnm = nm;
			const bool anyVis = pg.line && pg.line->GetVisibility() != 0;
			beginGroupHandle(nm, ic, anyVis,
			        [s, cref, cnm](const QPoint &g) { popupLineObjectMenu(s, cref, cnm, g); },
			        [s, cref, cnm](const QPoint &g) { popupLineObjectMenu(s, cref, cnm, g); },
			        "Left- or right-click for fault properties");
		}

		// Custom row (not addRow) so the filled FACE follows the outline's checkbox; the fill's own
		// opacity still gates whether anything is actually drawn (opacity 0 = no fill).
		{
			vtkActor *la = pg.line.Get();
			vtkActor *fa = pg.fill.Get();
			LineRef ref = lr; QString nm2 = nm;
			makeRow(faultGroup ? QString("Trace") : nm, ic, la && la->GetVisibility() != 0,
			        [la, fa](bool on) {
			            if (la) la->SetVisibility(on ? 1 : 0);
			            if (fa) fa->SetVisibility((on && fa->GetProperty()->GetOpacity() > 0.0) ? 1 : 0);
			        },
			        [s, ref, nm2](const QPoint &g) { popupLineObjectMenu(s, ref, nm2, g); },
			        "Left-click for properties");
		}

		// The gray surface-PROJECTION patch is its OWN graphical element — its own handle (hide + Remove).
		if (pg.isFault && pg.faultPlane) {
			vtkActor *fp = pg.faultPlane.Get();
			makeRow(QString("Surface projection"), IC_Rect, fp->GetVisibility() != 0,
			        [fp](bool on) { fp->SetVisibility(on ? 1 : 0); },
			        [s, fp](const QPoint &g) {
			            QMenu m(s->widget);
			            QAction *aRem = m.addAction("Remove");
			            if (m.exec(g) != aRem) return;
			            if (s->ren) s->ren->RemoveActor(fp);
			            for (auto &p : s->polys) if (p.faultPlane.Get() == fp) {
			                p.faultPlane = nullptr; p.faultPlanePD = nullptr; break;
			            }
			            sceneQueueRebuildObjects(s);   // never inline: this row's label is the click being handled
			            if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
			        },
			        "Gray surface projection of the fault plane · left-click for Remove");
		}

		// The buried 3-D dipping fault plane is its OWN graphical element with its OWN handle — NOT the
		// gray surface projection (that is a separate, surface-draped patch). The handle toggles only the
		// 3-D plane (hidden in flat-2D); left-click the label for a Remove menu.
		if (pg.isFault && pg.faultPlane3D) {
			// Capture the STABLE actor pointer (vtkSmartPointer keeps the object alive at a fixed
			// address even if s->polys reallocates); never a raw Polygon* (that dangles on regrow).
			vtkActor *fp3 = pg.faultPlane3D.Get();
			makeRow(QString("Fault plane"), IC_Rect, pg.faultPlane3DShown,
			        [s, fp3](bool on) {
			            for (auto &p : s->polys) if (p.faultPlane3D.Get() == fp3) {
			                p.faultPlane3DShown = on;
			                if (p.faultArrows) p.faultArrows->SetVisibility((on && !s->flat2d) ? 1 : 0);
			                break;
			            }
			            fp3->SetVisibility((on && !s->flat2d) ? 1 : 0); },
			        [s, fp3](const QPoint &g) {
			            QMenu m(s->widget);
			            QAction *aRem = m.addAction("Remove");
			            if (m.exec(g) != aRem) return;
			            if (s->ren) s->ren->RemoveActor(fp3);
			            for (auto &p : s->polys) if (p.faultPlane3D.Get() == fp3) {   // null the owning fault's slot
			                if (p.faultArrows && s->ren) s->ren->RemoveActor(p.faultArrows);
			                p.faultArrows = nullptr; p.faultArrowsPD = nullptr;
			                p.faultPlane3D = nullptr; p.faultPlane3DPD = nullptr; break;
			            }
			            sceneQueueRebuildObjects(s);   // never inline: this row's label is the click being handled
			            if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
			        },
			        "Buried 3-D fault plane (visible from below the surface) · left-click for Remove");
		}

		if (faultGroup) endGroup();
	}
	if (!slipGroupOpen.isEmpty()) endGroup();            // close a slip-model group still open at the list's end
	if (polyMasterSave) { curParent = polyMasterSave; polyMasterSave = nullptr; }   // leave the master row
	// RULERS: ONE collapsible group handle PER MEASUREMENT, holding that ruler's track and every one of
	// its leg/total annotations — so a measurement with a dozen legs costs ONE row in the panel until
	// the user opens it (startFolded; their choice is remembered from then on, like every other group).
	// A window keeps every measurement ever drawn: only the group's own Remove deletes one, and it
	// deletes ALL of that group's sub-handles with it. Nothing else — a new ruler, another draw tool —
	// may take one away.
	for (size_t ri = 0; ri < s->rulers.size(); ++ri) {
		Ruler &r = s->rulers[ri];
		const int rid = r.id;
		const QString gname = QString("Ruler %1").arg(rid);
		const bool trackVis = r.line && r.line->GetVisibility();
		bool anyVis = trackVis;
		for (auto &tl : s->texts)
			if (tl.ruler && tl.rulerId == rid && tl.actor && tl.actor->GetVisibility()) anyVis = true;
		auto rulerMenu = [s, rid](const QPoint &g) {
			QMenu m(s->widget);
			QAction *del = m.addAction("Remove");
			if (m.exec(g) != del) return;
			for (size_t k = 0; k < s->rulers.size(); ++k)      // by id: the row's index can have shifted
				if (s->rulers[k].id == rid) { rulerRemove(s, (int)k); return; }
		};
		beginGroupHandle(gname, IC_Polyline, anyVis, rulerMenu, rulerMenu,
		                 "Measured track and its distance labels", /*startFolded=*/true);
		if (r.line) {
			vtkActor *rl = r.line.Get(), *rc = s->rulerCircle.Get();
			makeRow("Track", IC_Polyline, trackVis,
			        [s, rl, rc](bool on) {
			        	rl->SetVisibility(on ? 1 : 0);
			        	if (rc) rc->SetVisibility(0);    // the radius circle belongs to the live draw only
			        	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
			        },
			        rulerMenu, "The measured line — left-click to remove this ruler");
		}
		for (auto &tl : s->texts) {
			if (!tl.ruler || tl.rulerId != rid || !tl.actor) continue;
			vtkProp3D *act = tl.actor.Get();
			makeRow(QString::fromStdString(tl.name), IC_Text, act->GetVisibility() != 0,
			        [act](bool on) { act->SetVisibility(on ? 1 : 0); },
			        [s, act](const QPoint &g) { textLabelMenu(s, act, g); },
			        "Left-click for properties");
		}
		endGroup();
	}
	// BATCH-IMPORTED text (File > Open xy(z) > Import text, and any future batch that tags its labels
	// with a groupName of its own): ONE master group handle named for the source file, holding a row
	// per label, starting collapsed — SACRED_LAW.md's Scene Objects registration law. Without it a
	// whole imported text file was on screen with NO handle at all. Labels owned by ANOTHER batch
	// element (a focal mechanism's event date, mecaEvent >= 0) are excluded: they are already
	// represented by their own batch's row and must not get a second one.
	std::set<std::string> textGroupsShown;
	for (auto &tl : s->texts) {
		if (!tl.actor || tl.ruler || tl.groupName.empty() || tl.mecaEvent >= 0) continue;
		if (!textGroupsShown.insert(tl.groupName).second) continue;
		const std::string gn = tl.groupName;
		// A batch that BELONGS to an overlay ("Show point labels") already has its row, nested as that
		// overlay's "Labels" sub-handle — it must not also appear here as a top-level sibling.
		// Same for a batch tagged with an overlay GROUP's own tag (a contour set's level annotations,
		// tagged "Contours" like its lines): that group already owns it — its checkbox sweeps it by tag,
		// its Remove (overlayDeleteGroup) and Rename (lineGroupRename) take it along — so a second,
		// empty top-level row of the same name is a duplicate handle.
		bool ownedByOverlay = false;
		for (auto &ov : s->overlays) if (ov.labelsGroup == gn || ov.groupName == gn) ownedByOverlay = true;
		if (ownedByOverlay) continue;
		const QString gname = QString::fromStdString(gn);
		bool anyVis = false;
		for (auto &t : s->texts)
			if (t.groupName == gn && t.mecaEvent < 0 && t.actor && t.actor->GetVisibility()) anyVis = true;
		auto groupMenu = textBatchMenu(s, gn);          // the SAME menu the nested "Labels" row carries
		// The master handle is the ONLY row: an imported text file is one element, not one element
		// per line — a thousand-line table would otherwise put a thousand rows in the panel. Its
		// checkbox reaches every label through beginGroupHandle's own by-groupName sweep (it toggles
		// the tagged TextLabels directly, not just child rows), so a childless group still shows and
		// hides the whole import, and its Remove deletes the whole batch.
		beginGroupHandle(gname, IC_Text, anyVis, groupMenu, groupMenu,
		                 "Imported text labels", /*startFolded=*/true);
		endGroup();
	}
	for (auto &tl : s->texts) {                          // user-placed text labels (toggle + right-click menu)
		if (!tl.actor || tl.ruler) continue;             // ruler annotations have their own group, above
		// Batch-owned labels (Focal mechanisms' per-event date, gmtvtk_add_texts_h groupName tag) get
		// NO row of their own — a catalog can carry 100s, which would flood this panel exactly like the
		// meca fill patches would without their own ONE-row-per-batch folding above. They're controlled
		// entirely by the batch's own row (visibility + Plot event date / font in mecaGroupPropsDialog).
		if (!tl.groupName.empty()) continue;
		// GetVisibility/SetVisibility are vtkProp3D base methods — no downcast needed, works the
		// same whether tl.actor is the label's actual concrete type or not.
		vtkProp3D *act = tl.actor.Get();
		makeRow(QString::fromStdString(tl.name), IC_Text, act->GetVisibility() != 0,
		        [act](bool on) { act->SetVisibility(on ? 1 : 0); },
		        [s, act](const QPoint &g) { textLabelMenu(s, act, g); },
		        "Left-click for properties");
	}
	// Movie annotations (frame labels -L, progress indicators -P). One import/plot producing more than
	// one element hangs under ONE master group (SACRED_LAW.md, Scene Objects registration law), and a
	// movie can carry up to 32 of each — so they fold into a single collapsed row until opened, and the
	// group's own Remove takes every one of them with it.
	if (!s->movieAnnos.empty()) {
		bool anyVis = false;
		for (auto &a : s->movieAnnos) if (a.visible) anyVis = true;
		auto groupMenu = [s](const QPoint &g) {
			QMenu m;
			m.addAction(QString("%1 movie annotation(s)").arg((int)s->movieAnnos.size()))->setEnabled(false);
			m.addSeparator();
			QAction *rem = m.addAction("Remove all");
			if (m.exec(g) == rem) {
				while (!s->movieAnnos.empty()) movieAnnoRemove(s, s->movieAnnos.front().id);
			}
		};
		beginGroupHandle("Movie annotations", IC_Text, anyVis, groupMenu, groupMenu,
		                 "Frame labels and progress indicators drawn into movie frames",
		                 /*startFolded=*/true);
		for (auto &a : s->movieAnnos) {
			const int id = a.id;
			const QString nm = QString::fromStdString(a.name);
			const int icon = !a.progress ? IC_Text : (a.style <= 2 ? IC_Circle : IC_Rect);
			const QString tip = a.progress
				? QString("Progress indicator '%1'").arg(QChar((char)('a' + a.style)))
				: QString("Frame label — %1").arg(annoSourceName(a.source));
			makeRow(nm, icon, a.visible,
			        [s, id](bool on) {
			        	MovieAnno *m = movieAnnoFind(s, id);
			        	if (!m) return;
			        	m->visible = on;
			        	layoutMovieAnnos(s);
			        },
			        [s, id](const QPoint &g) {
			        	MovieAnno *m = movieAnnoFind(s, id);
			        	if (!m) return;
			        	QMenu menu;
			        	menu.addAction(m->progress
			        	               ? QString("Progress indicator '%1'").arg(QChar((char)('a' + m->style)))
			        	               : QString("Label — %1").arg(annoSourceName(m->source)))->setEnabled(false);
			        	if (!m->text.empty())
			        		menu.addAction(QString("Showing: %1").arg(QString::fromStdString(m->text)))->setEnabled(false);
			        	menu.addSeparator();
			        	QAction *rem = menu.addAction("Remove");
			        	if (menu.exec(g) == rem) movieAnnoRemove(s, id);
			        },
			        tip);
		}
		endGroup();
	}
	// The profile track's row lives as long as the TRACK does (profileClear drops profPD), not as long as
	// it is visible: gating on visibility made unchecking the row delete the row, leaving no way back.
	if (s->profLine && s->profPD && s->profPD->GetNumberOfPoints() >= 2) {
		LineRef lr{ LK_Profile, s->profLine };
		addRow("Profile", s->profLine, IC_Profile, &lr);
	}
	// (The Aquamoto CONTROL window has NO row here. A tool window closed with its X is a PARKED TOOL,
	// and every tool kind — X,Y plot, Contours, Illumination, Aquamoto — goes into the one shared
	// bottom strip below via parkTool. It used to get a hand-built top-level row right here, which put
	// a tool among the DATA elements and made this the second implementation of a shared operation.
	// Its lifetime is still tied to its cube surface: that Remove destroys it, see g_aquamotoDestroy
	// in sceneRemoveSurface.)
	// (A MASTER's children are ordered BY ELEMENT, not by kind — a satellite's track then its body,
	// then the next satellite. That is done WHERE THE ROWS ARE BUILT, in the overlay loop above, which
	// pulls in the symbol rows sharing its name as it goes. It must NOT be done by re-parenting
	// finished rows here: these rows carry per-item WIDGETS, and QTreeWidgetItem::takeChild destroys
	// the widget of every item it lifts out — the whole panel came back blank.)
	// Remember which groups the user opens / closes by hand (keyed by the label stamped on the item in
	// beginGroupHandle), so the next rebuild restores that instead of re-folding what they just opened.
	QObject::connect(tree, &QTreeWidget::itemExpanded, tree, [s](QTreeWidgetItem *it) {
		const QString nm = it ? it->data(0, Qt::UserRole).toString() : QString();
		if (!nm.isEmpty()) s->objExpanded.insert(nm.toStdString());
	});
	QObject::connect(tree, &QTreeWidget::itemCollapsed, tree, [s](QTreeWidgetItem *it) {
		const QString nm = it ? it->data(0, Qt::UserRole).toString() : QString();
		if (!nm.isEmpty()) s->objExpanded.erase(nm.toStdString());
	});

	// Default open width of the dock: 3 cm (objDockOpenWidthPx, the user's rule). Applied ONCE per window, the first time the panel has anything in it
	// (a later manual resize is the user's and is never overridden), and never while the panel is
	// folded, where the fold strip owns the width. It lives here, not at window creation, because an
	// empty launcher's panel is still empty then: that window used to keep its folded strip width for
	// good. Deferred by a zero timer so the layout has settled before the resize.
	// The "done" mark lives ON THE DOCK, so it dies with its window. It used to be a static set of
	// Scene pointers that was never cleared: a new window allocated at a closed one's address was taken
	// as already done, and opened at whatever width Qt gave it (260 px, ~5.7 cm, instead of 3 cm).
	{
		if (s->win && s->objDock && tree->topLevelItemCount() > 0 && !s->objDock->property("igObjWidthDone").toBool()) {
			s->objDock->setProperty("igObjWidthDone", true);
			// An empty launcher starts FOLDED; content has just arrived, so open it — skipping folded
			// docks (what this used to do) left exactly that window stuck at its 63 px fold strip.
			unfoldSceneObjects(s);
			QMainWindow *mw = s->win;
			QDockWidget *dk = s->objDock;
			QTimer::singleShot(0, dk, [mw, dk]() {
				mw->resizeDocks({dk}, {objDockOpenWidthPx(dk)}, Qt::Horizontal);
			});
		}
	}

	// The TOOL windows of this scene that were closed with the X live at the BOTTOM EDGE of the dock —
	// in their own strip UNDER the tree, not merely as the last rows inside it, so they stay put at
	// the bottom however long the object list grows. Closing parks them here instead of destroying
	// them (same "the X only hides it" idea as the Aquamoto window above); a double-click brings one
	// back and its own menu holds the real delete. Every tool kind shares this one strip and builder.
	if (!s->parkedTools.empty()) {
		QTreeWidget *bot = new QTreeWidget(s->objPanel);
		bot->setHeaderHidden(true);
		bot->setColumnCount(1);
		bot->setRootIsDecorated(false);
		bot->setUniformRowHeights(false);
		bot->setSelectionMode(QAbstractItemView::NoSelection);
		bot->setFocusPolicy(Qt::NoFocus);
		bot->setIndentation(0);
		bot->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		col->addWidget(bot, 0);                  // stretch 0: the tree above keeps all the spare height
		// `makeRow` captures `tree` BY REFERENCE, so re-pointing it here sends the parked rows into the
		// bottom strip while still building them with the panel's one and only row builder.
		tree = bot;
		curParent = nullptr;
		// EVERY route out of a parked row is DEFERRED to the next event-loop turn. Un-parking calls
		// unparkTool -> rebuildSceneObjects, which deletes this very strip and the row widget whose
		// signal is running: doing that synchronously frees the emitter under its own handler, and
		// the viewer dies or wedges. The context object is `objPanel`, not the row (which the rebuild
		// destroys) and not the Scene (which is not a QObject), so a closing window cancels the call.
		QWidget *ctx = s->objPanel;
		auto defer = [ctx](std::function<void()> fn) {
			if (fn) QTimer::singleShot(0, ctx, [fn]() { fn(); });
		};
		for (const auto &pt : s->parkedTools) {
			if (!pt.win) continue;
			// Copy the two actions BY VALUE: the row's lambdas outlive this loop, and parkedTools is a
			// vector that a later park/unpark can reallocate under a captured reference.
			auto unpark = pt.unpark;
			auto menu   = pt.menu;
			auto menuDeferred = [defer, menu](const QPoint &g) { defer([menu, g]() { menu(g); }); };
			makeRow(pt.label, pt.icon, /*checked=*/false,
			        // Checkbox: ticking is just another way of bringing the window back; unticking an
			        // already-hidden tool means nothing.
			        [defer, unpark](bool on) { if (on) defer(unpark); },
			        menuDeferred, pt.tip, menuDeferred,
			        [defer, unpark]() { defer(unpark); });      // double-click: straight back, no menu
		}
		int h = 4;                               // strip is exactly as tall as its rows: no dead space
		for (int i = 0; i < bot->topLevelItemCount(); ++i)
			if (QWidget *w = bot->itemWidget(bot->topLevelItem(i), 0)) h += w->sizeHint().height();
		bot->setFixedHeight(h);
	}

	// The Swipe toolbar button needs TWO rasters; the raster set is exactly what was just rebuilt
	// above, so its enabled state is refreshed here rather than from every add / delete / toggle.
	swipeRefreshAvailability(s);
}

// Re-cut the DISPLAY-ONLY holes an overlay carries for its annotations (Overlay::gapAnchors /
// gapHalfPx). The points and segment offsets are never touched — only the line cells: each anchor
// loses the stretch of line reaching `gapHalfPx` SCREEN PIXELS to either side of it, measured along
// the line in the same x-scaled space it is drawn in. Because the half-width is stored in pixels and
// converted here with the CURRENT sceneWorldPerPixel, a hole is always exactly as wide as the
// screen-constant label sitting in it, at every zoom.
static void overlayRebuildGapCells(Scene *s, Overlay &ov) {
	if (!s || !ov.baseLine || !ov.baseLine->GetPoints() || ov.mode != 1) return;
	vtkPoints *pts = ov.baseLine->GetPoints();
	const double half = ov.gapHalfPx * sceneWorldPerPixel(s);
	vtkNew<vtkCellArray> cells;
	size_t ai = 0;                                  // cursor into the ascending anchor list
	for (int k = 0; k + 1 < (int)ov.segoff.size(); ++k) {
		const int a = ov.segoff[k], z = ov.segoff[k + 1];
		if (z - a < 2) continue;
		while (ai < ov.gapAnchors.size() && ov.gapAnchors[ai] < a) ++ai;
		int runStart = a;
		while (ai < ov.gapAnchors.size() && ov.gapAnchors[ai] < z && half > 0.0) {
			const int m = ov.gapAnchors[ai++];
			double pm[3]; pts->GetPoint(m, pm);
			int ga = m;  double d = 0.0;            // walk back until `half` of line is behind us
			while (ga > a && d < half) {
				double p0[3], p1[3]; pts->GetPoint(ga, p1); pts->GetPoint(ga - 1, p0);
				d += std::hypot((p1[0] - p0[0]) * s->xfac, p1[1] - p0[1]);
				--ga;
			}
			int gb = m;  d = 0.0;                   // and forward
			while (gb < z - 1 && d < half) {
				double p0[3], p1[3]; pts->GetPoint(gb, p0); pts->GetPoint(gb + 1, p1);
				d += std::hypot((p1[0] - p0[0]) * s->xfac, p1[1] - p0[1]);
				++gb;
			}
			(void)pm;
			if (gb - ga < 2) continue;              // nothing worth opening up
			if (ga - runStart >= 1) {               // emit the run that ends at the hole
				cells->InsertNextCell(ga - runStart + 1);
				for (int q = runStart; q <= ga; ++q) cells->InsertCellPoint(q);
			}
			runStart = gb;                          // resume on the far side
		}
		if (z - runStart >= 2) {
			cells->InsertNextCell(z - runStart);
			for (int q = runStart; q < z; ++q) cells->InsertCellPoint(q);
		}
	}
	ov.baseLine->SetLines(cells);
	ov.baseLine->Modified();
}

// Keep screen-constant annotations honest as the camera moves: re-scale every flat text label and
// re-cut every annotation hole when the view's world-per-pixel has changed materially. Called from
// the per-render observer (AxisLabelCB), so it must be cheap — the 2% gate means it does nothing at
// all on a plain rotate or a small nudge, and the work itself touches only the labels and the few
// vertices around each anchor.
static void followZoomAnnotations(Scene *s) {
	if (!s || !sceneAlive(s)) return;
	bool anyFlat = false;
	for (auto &tl : s->texts) if (tl.flat) { anyFlat = true; break; }
	bool anyGap = false;
	for (auto &ov : s->overlays) if (!ov.gapAnchors.empty()) { anyGap = true; break; }
	if (!anyFlat && !anyGap) return;
	const double wpp = sceneWorldPerPixel(s);
	if (!(wpp > 0.0)) return;
	if (s->annotWpp > 0.0 && std::abs(wpp - s->annotWpp) <= 0.02 * s->annotWpp) return;   // no real change
	s->annotWpp = wpp;
	for (auto &tl : s->texts) if (tl.flat) textApplyProps(s, tl);
	for (auto &ov : s->overlays) if (!ov.gapAnchors.empty()) overlayRebuildGapCells(s, ov);
}

// Park `win` as a handle in `s`'s Scene Objects bottom strip (see Scene::parkedTools). The caller has
// already hidden the window; this is only the bookkeeping + the dock refresh. Re-parking the same
// window replaces its entry rather than stacking a second row. `unpark` is what a double-click (or
// ticking the row) runs; `menu` serves BOTH the properties button and the row's context menu, so a
// tool cannot end up with two different menus.
static void parkTool(Scene *s, QWidget *win, const QString &label, int icon, const QString &tip,
                     std::function<void()> unpark, std::function<void(const QPoint &)> menu) {
	if (!s || !sceneAlive(s) || !win) return;
	for (auto &pt : s->parkedTools) {
		if (pt.win != win) continue;
		pt.label = label;  pt.tip = tip;  pt.icon = icon;
		pt.unpark = std::move(unpark);  pt.menu = std::move(menu);
		rebuildSceneObjects(s);
		unfoldSceneObjects(s);
		return;
	}
	Scene::ParkedTool pt;
	pt.win = win;  pt.label = label;  pt.tip = tip;  pt.icon = icon;
	pt.unpark = std::move(unpark);  pt.menu = std::move(menu);
	s->parkedTools.push_back(std::move(pt));
	rebuildSceneObjects(s);
	// A HANDLE NOBODY CAN SEE IS NO HANDLE AT ALL. Revealing the dock is part of parking, not an extra
	// step each caller has to remember: the region picker, the profile windows and the histogram all
	// called unfoldSceneObjects right after parkTool, the Fault plane demo did not — so its window
	// vanished into a folded dock and read as destroyed. Doing it HERE is the only way a new parkable
	// tool cannot forget a step it never has to take (same shape as makeGridCTF and the NaN colour).
	unfoldSceneObjects(s);
}

// Drop `win`'s parked entry — it is either coming back on screen or being destroyed for good. No-op
// if it was not parked, so both paths can call it unconditionally.
static void unparkTool(Scene *s, QWidget *win) {
	if (!s || !sceneAlive(s) || !win) return;
	const size_t before = s->parkedTools.size();
	for (size_t i = s->parkedTools.size(); i-- > 0; )
		if (s->parkedTools[i].win == win) s->parkedTools.erase(s->parkedTools.begin() + i);
	if (s->parkedTools.size() != before) rebuildSceneObjects(s);
}


// MINIMISE MEANS PARK — ONE implementation for every parkable tool, installed as a filter on the
// window itself. Two things in here are not decoration:
//   * the minimise is undone with the window-state FLAG, never showNormal(): showNormal() re-shows a
//     window Qt is in the middle of minimising, and that is what tore the Fault plane demo down
//     instead of parking it (its own hand-rolled copy of this handler called showNormal + hide);
//   * the work is deferred with a zero-timer, because acting inside the WindowStateChange handler
//     acts on a state change Qt has not finished applying.
// `park` is the tool's own park closure (parkTool + whatever else it wants); everything around it —
// the state flag, the hide, the deferral — is the same for all of them, so it lives here once.
static void parkOnMinimise(QWidget *win, std::function<void()> park) {
	if (!win || !park) return;
	struct MinimiseParks : QObject {
		QWidget *w;
		std::function<void()> park;
		MinimiseParks(QWidget *win, std::function<void()> p) : QObject(win), w(win), park(std::move(p)) {}
		bool eventFilter(QObject *o, QEvent *e) override {
			if (e->type() == QEvent::WindowStateChange && w->windowState().testFlag(Qt::WindowMinimized))
				QTimer::singleShot(0, w, [this]() {
					w->setWindowState(w->windowState() & ~Qt::WindowMinimized);   // undo the WM's minimise
					w->hide();
					park();
				});
			return QObject::eventFilter(o, e);
		}
	};
	win->installEventFilter(new MinimiseParks(win, std::move(park)));
}
// World units per SCREEN PIXEL at the camera's focal point. ONE source for every "how big is this on
// screen" question (gmtvtk_label_width_world_h's px->world conversion AND the world scale a flat
// contour label is given), so a measured width and the actor built from it can never disagree. One
// display->world round trip, so it is right under perspective too, unlike a parallel-scale formula.
// Returns 0 when there is no live renderer to ask.
static double sceneWorldPerPixel(Scene *s) {
	if (!s || !sceneAlive(s)) return 0.0;
	vtkRenderer *ren = s->axesRen ? s->axesRen : s->ren;
	if (!ren) return 0.0;
	vtkCamera *cam = ren->GetActiveCamera();
	if (!cam) return 0.0;
	double fp[3];
	cam->GetFocalPoint(fp);
	ren->SetWorldPoint(fp[0], fp[1], fp[2], 1.0);
	ren->WorldToDisplay();
	double dp[3];
	ren->GetDisplayPoint(dp);
	double a[4], b[4];
	ren->SetDisplayPoint(dp[0], dp[1], dp[2]);        ren->DisplayToWorld();  ren->GetWorldPoint(a);
	ren->SetDisplayPoint(dp[0] + 1.0, dp[1], dp[2]);  ren->DisplayToWorld();  ren->GetWorldPoint(b);
	if (a[3] != 0.0) { a[0] /= a[3]; a[1] /= a[3]; a[2] /= a[3]; }
	if (b[3] != 0.0) { b[0] /= b[3]; b[1] /= b[3]; b[2] /= b[3]; }
	const double d = std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) +
	                           (b[2] - a[2]) * (b[2] - a[2]));
	return (std::isfinite(d) && d > 0.0) ? d : 0.0;
}

// A FILLED overlay (Overlay::filled): its polydata carries triangles next to its line cells, made
// from its OWN segments by earcut — every segment is a ring (closed by id, dropping a
// repeated end point), and rings inside rings are holes. The triangles index the overlay's own
// points, so whatever moves those points (Clamp to ground, a vertex drag) moves the fill with them;
// anything that changes the SEGMENTS calls this again. Triangulated on a z=0 copy of the points,
// so a clamped (draped) ring is split by its map outline, not by a best-fit plane through the relief.
// `filled` off (or points mode) clears the triangles.
static void overlayBuildFill(Overlay &ov) {
	if (!ov.baseLine) return;
	if (!ov.filled || ov.mode != 1) {
		if (ov.baseLine->GetNumberOfPolys() > 0) { ov.baseLine->SetPolys(nullptr); ov.baseLine->Modified(); }
		return;
	}
	vtkPoints *pts = ov.baseLine->GetPoints();
	if (!pts) return;
	const int np = (int)pts->GetNumberOfPoints();
	vtkNew<vtkPoints> flat; flat->SetDataTypeToDouble(); flat->SetNumberOfPoints(np);
	for (int i = 0; i < np; ++i) { double p[3]; pts->GetPoint(i, p); flat->SetPoint(i, p[0], p[1], 0.0); }
	std::vector<int> off = ov.segoff;
	if ((int)off.size() < 2) off = { 0, np };
	// The rings: [a, z) id ranges, with bbox and area for the nesting test below.
	struct Ring { int a, z; double x0, x1, y0, y1, area; };
	std::vector<Ring> R;
	for (size_t k = 0; k + 1 < off.size(); ++k) {
		const int a = off[k];
		int z = std::min(off[k + 1], np);
		if (z - a >= 2) {
			double p0[3], p1[3];
			flat->GetPoint(a, p0);  flat->GetPoint(z - 1, p1);
			if (p0[0] == p1[0] && p0[1] == p1[1]) --z;       // the closing copy: close by id instead
		}
		if (z - a < 3) continue;                              // fewer than 3 corners encloses nothing
		Ring r{ a, z, 1e300, -1e300, 1e300, -1e300, 0.0 };
		for (int i = a; i < z; ++i) {
			double p[3], q[3];
			flat->GetPoint(i, p);  flat->GetPoint(i + 1 < z ? i + 1 : a, q);
			r.x0 = std::min(r.x0, p[0]);  r.x1 = std::max(r.x1, p[0]);
			r.y0 = std::min(r.y0, p[1]);  r.y1 = std::max(r.y1, p[1]);
			r.area += p[0] * q[1] - q[0] * p[1];
		}
		r.area = std::abs(r.area) / 2;
		R.push_back(r);
	}
	// Even-odd, made explicit: a ring's DEPTH is how many rings contain it (even = an area, odd = a
	// hole) and its PARENT the smallest one that does. Each area is then triangulated with ITS OWN
	// holes by earcut. vtkContourTriangulator was the first choice and is quadratic in the holes: a
	// traced sky with ~400 holes took 10 s for one layer.
	const int n = (int)R.size();
	auto inside = [&](double x, double y, const Ring &g) {
		bool c = false;
		for (int i = g.a, j = g.z - 1; i < g.z; j = i++) {
			double pi[3], pj[3];
			flat->GetPoint(i, pi);  flat->GetPoint(j, pj);
			if (((pi[1] > y) != (pj[1] > y)) && (x < (pj[0] - pi[0]) * (y - pi[1]) / (pj[1] - pi[1]) + pi[0])) c = !c;
		}
		return c;
	};
	std::vector<int> depth(n, 0), parent(n, -1);
	for (int i = 0; i < n; ++i) {
		double p[3];
		flat->GetPoint(R[i].a, p);
		for (int j = 0; j < n; ++j) {
			if (i == j || R[j].area <= R[i].area) continue;
			if (p[0] < R[j].x0 || p[0] > R[j].x1 || p[1] < R[j].y0 || p[1] > R[j].y1) continue;
			if (!inside(p[0], p[1], R[j])) continue;
			++depth[i];
			if (parent[i] < 0 || R[j].area < R[parent[i]].area) parent[i] = j;
		}
	}
	std::vector<std::vector<int>> holes(n);
	for (int i = 0; i < n; ++i) if ((depth[i] & 1) && parent[i] >= 0) holes[parent[i]].push_back(i);
	vtkNew<vtkCellArray> tris;
	using Pt = std::array<double, 2>;
	for (int i = 0; i < n; ++i) {
		if (depth[i] & 1) continue;                           // a hole: triangulated with its area
		std::vector<std::vector<Pt>> poly;                    // earcut's input: area ring, then holes
		std::vector<vtkIdType> ids;                           // earcut's vertex index -> point id
		auto addRing = [&](const Ring &g) {
			poly.emplace_back();
			for (int k = g.a; k < g.z; ++k) {
				double p[3];
				flat->GetPoint(k, p);
				poly.back().push_back({ p[0], p[1] });
				ids.push_back(k);
			}
		};
		addRing(R[i]);
		for (int k : holes[i]) addRing(R[k]);
		const std::vector<uint32_t> t = mapbox::earcut<uint32_t>(poly);
		for (size_t k = 0; k + 2 < t.size(); k += 3) {
			const vtkIdType tri[3] = { ids[t[k]], ids[t[k + 1]], ids[t[k + 2]] };
			tris->InsertNextCell(3, tri);
		}
	}
	ov.baseLine->SetPolys(tris);
	ov.baseLine->Modified();
}

// Turn an overlay's fill on/off (its "Fill polygons" menu item, gmtvtk_overlay_set_filled_h). The
// pile is re-run so the triangles get their rank offset at once.
static void overlaySetFilled(Scene *s, vtkActor *a, bool on) {
	if (!s || !a) return;
	for (auto &ov : s->overlays) {
		if (ov.actor.Get() != a) continue;
		ov.filled = on;
		overlayBuildFill(ov);
		applyVectorStacking(s);
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		return;
	}
}

// "Save as SVG / EPS / PDF / DEF…" on a Vector Wizard product (Overlay::vwKey): ask for the file, then the
// Wizard's own callback writes the trace kept under `key` — the same writers its Save… button uses.
static void vwSaveProduct(Scene *s, const std::string &key) {
	if (!s || !sceneAlive(s) || key.empty() || !g_juliaVectorWizard) return;
	const QString fn = QFileDialog::getSaveFileName(s->win, "Save traced vectors", prefStartDir("traced.svg"),
		"SVG (*.svg);;Encapsulated PostScript (*.eps);;PDF (*.pdf);;GMT custom symbol (*.def)");
	if (fn.isEmpty()) return;
	rememberStartDir(fn);
	const QString msg = "saveproduct\n" + fn + "\n" + QString::fromStdString(key);
	showBusyDialog("Saving…");
	const int ok = g_juliaVectorWizard(s, nullptr, msg.toUtf8().constData());
	closeBusyDialog();
	if (!ok) QMessageBox::warning(s->win, "Vector Wizard", "Save failed — see this window's Errors console.");
}

// Is `a` the actor of a FILLED overlay? The vector pile asks, to give its triangles the same rank
// offset as its lines (applyStacking).
static bool overlayActorFilled(Scene *s, vtkActor *a) {
	if (!s || !a) return false;
	for (auto &ov : s->overlays) if (ov.actor.Get() == a) return ov.filled;
	return false;
}

// `interiorXYZ`/`nInterior`: SHAPENC "bounded ensemble" support (Mirone convention -- an OUTER
// boundary polygon wraps a point swarm that's plotted only on demand). Meaningful only when this
// call is adding the OUT polygon itself: the swarm is stashed on the new Overlay, NOT added to the
// scene, until the user picks "Plot interior points" (popupLineObjectMenu, 55_lineprops.cpp) --
// which just calls this SAME function again with mode=0 to add it as its own ordinary overlay.
static void addOverlay(Scene *s, const double *xyz, int npts, const int *segoff, int nseg,
					   int mode, double r, double g, double b, double linewidth, double pointsize,
					   const char *name = nullptr, const char *groupName = nullptr, const char *info = nullptr,
					   const double *interiorXYZ = nullptr, int nInterior = 0, bool isShapencBoundary = false,
					   bool isShapencInteriorPoints = false, bool noConvertToPoints = false,
					   bool zIsPlaceholder = false, bool noDataTable = false,
					   const int *gapAnchors = nullptr, int nGapAnchors = 0, double gapHalfPx = 0.0,
					   bool cptColorable = false, const char *vertexInfo = nullptr) {
	if (!s || !xyz || npts <= 0)
		return;

	vtkNew<vtkPoints> pts; pts->SetDataTypeToDouble(); pts->Allocate(npts);
	// Does this line carry a real elevation, or is it a flat map annotation? Asked of the z's rather
	// than of the caller: a coastline clamped to the relief and a contour drawn at z=0 arrive through
	// the same door, and the difference that matters downstream (whether terrain may hide it) is
	// exactly the difference the coordinates already state. `zIsPlaceholder` is the caller's own way
	// of saying "the z I sent is not an elevation", so it vetoes the answer.
	bool realZ = false;
	for (int i = 0; i < npts && !realZ; ++i)
		if (xyz[3*i+2] != 0.0) realZ = true;
	if (zIsPlaceholder) realZ = false;
	// A line with NO z of its own (an MB-System track, a 2-column table) lives ON TOP of the grid it is
	// laid on: that grid's highest z, at that grid's VE only (veOwner, below). Never at z = 0: over a
	// sea floor thousands of metres down, z = 0 put the line above the camera the grid was framed with,
	// and its row stayed checked while nothing was drawn. No grid under it: z = 0 is all there is.
	double zTop = 0.0;
	if (zIsPlaceholder) {
		const ActiveGrid ag = resolveActiveGrid(s);
		if (ag.valid && ag.zmax >= ag.zmin) zTop = ag.zmax;
	}
	for (int i = 0; i < npts; ++i)
		pts->InsertNextPoint(xyz[3*i], xyz[3*i+1], zIsPlaceholder ? zTop : xyz[3*i+2]);

	// `gaps` = ngaps pairs of GLOBAL 0-based vertex indices (a,b), ascending: the stretch strictly
	// between a and b is not DRAWN. The points and `segoff` stay whole, so everything that reads the
	// geometry -- the data table, Line length, double-click-to-edit, Save -- still sees ONE unbroken
	// polyline. Only the line CELLS have holes. Used by Grid Tools > Contours to open a hole for each
	// label without chopping the contour into fragments (which is what made a double-click grab a
	// piece of a contour instead of the contour).
	vtkNew<vtkCellArray> cells;
	if (mode == 1) {                          // polylines: one cell per segment
		for (int k = 0; k < nseg; ++k) {
			const int a = segoff[k], z = segoff[k+1];
			if (z - a < 2)
				continue;                     // a lone point is not a line
			cells->InsertNextCell(z - a);
			for (int i = a; i < z; ++i)
				cells->InsertCellPoint(i);
		}
	}
	else {                                    // points: one vertex cell per point
		for (int i = 0; i < npts; ++i) {
			cells->InsertNextCell(1);
			cells->InsertCellPoint(i);
		}
	}

	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	if (mode == 1)
		pd->SetLines(cells);
	else
		pd->SetVerts(cells);

	vtkNew<vtkPolyDataMapper> map;
	map->SetInputData(pd);
	map->ScalarVisibilityOff();               // flat single colour, not the grid CPT
	// Pull the overlay toward the camera so a track laid on the surface is not z-fought. This is only
	// the value it is BORN with — applyVectorStacking re-stamps it from the pile rank on the next
	// pass, and for a line that carries real z it stamps a small one (see there).
	vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();
	map->SetRelativeCoincidentTopologyLineOffsetParameters(0.0, -8000.0);
	map->SetRelativeCoincidentTopologyPointOffsetParameter(-8000.0);

	vtkSmartPointer<vtkActor> a = vtkSmartPointer<vtkActor>::New();
	a->SetMapper(map);
	a->GetProperty()->LightingOff();          // overlays read as a flat HUD colour
	a->GetProperty()->SetColor(r, g, b);
	// Caller-unspecified width (<=0, e.g. every dropped/imported vector: drop.jl, grid.jl add!,
	// geography.jl, aquamoto.jl, focal.jl) falls back to Preferences "Default line thickness" --
	// the SAME preference interactively-drawn polygons already honour (85_polygon.cpp) -- not a
	// second hardcoded default (SACRED_LAW.md: fix the shared source once, not each call site).
	a->GetProperty()->SetLineWidth(linewidth > 0.0 ? linewidth : prefLineWidthPx(s));
	a->GetProperty()->SetPointSize(pointsize > 0.0 ? pointsize : 6.0);
	if (mode == 0)
		a->GetProperty()->SetRenderPointsAsSpheres(true);   // round points (toggle in the menu)
	a->SetScale(s->xfac, 1.0, layerZScale(s, activeOwnerTag(s)));  // the layer it is drawn ON

	s->ren->AddActor(a);
	Overlay ov{ a, mode };
	ov.realZ = realZ;                         // clamped to the surface -> terrain may hide it (see the field)
	// THE SOURCE Z, kept the moment it arrives — before anything can drape it. That is the whole
	// contract of "Clamp to ground": clamping borrows the terrain's height, releasing gives the
	// element back the z IT CAME WITH. Recording it here rather than at the first clamp is what makes
	// that true for a line that was clamped by its importer (a Geography boundary) as well as for one
	// the user clamps by hand; inferring it later cannot work, because by then the source z is gone.
	ov.zClampSave.resize((size_t)npts);
	for (int i = 0; i < npts; ++i) ov.zClampSave[(size_t)i] = zIsPlaceholder ? zTop : xyz[3*i+2];
	ov.baseLine = pd;                         // keep the geometry (both modes) for restyling + line<->points toggle
	ov.segoff.assign(segoff, segoff + nseg + 1);   // remember segments so a Points overlay can rebuild polylines
	ov.nseg = nseg;
	// Source-identity naming: if the caller knows where this came from (a GMT feature, a file, a
	// dataset) it passes that name and we use it verbatim; otherwise fall back to "Line N"/"Points N".
	ov.name = (name && name[0]) ? std::string(name)
	                            : (mode == 1 ? "Line " : "Points ") + std::to_string((int)s->overlays.size() + 1);
	if (groupName && groupName[0])
		ov.groupName = groupName;
	if (info && info[0] && mode == 1) {        // per-segment hover text: nseg records joined by RS ('\x1e')
		std::vector<std::string> recs;
		const char *p = info;
		while (true) {
			const char *e = strchr(p, '\x1e');
			recs.emplace_back(e ? std::string(p, e - p) : std::string(p));
			if (!e) break;
			p = e + 1;
		}
		if ((int)recs.size() == nseg)          // adopt only if it aligns 1:1 with the segments, else drop it
			ov.info = std::move(recs);
	}
	if (vertexInfo && vertexInfo[0]) {         // per-VERTEX hover text: npts records joined by RS ('\x1e'),
	                                            // one per point (drop.jl's `_ds_vertex_texts`) -- the finer
	                                            // twin of the per-segment `info` above.
		std::vector<std::string> recs;
		const char *p = vertexInfo;
		while (true) {
			const char *e = strchr(p, '\x1e');
			recs.emplace_back(e ? std::string(p, e - p) : std::string(p));
			if (!e) break;
			p = e + 1;
		}
		if ((int)recs.size() == npts)          // adopt only if it aligns 1:1 with the points, else drop it
			ov.vertexInfo = std::move(recs);
	}
	if (interiorXYZ && nInterior > 0)
		ov.interiorXYZ.assign(interiorXYZ, interiorXYZ + 3 * nInterior);
	ov.isShapencBoundary = isShapencBoundary;
	ov.isShapencInteriorPoints = isShapencInteriorPoints;
	ov.noConvertToPoints = noConvertToPoints;
	ov.zIsPlaceholder = zIsPlaceholder;
	ov.noDataTable = noDataTable;
	if (gapAnchors && nGapAnchors > 0 && gapHalfPx > 0.0) {
		ov.gapAnchors.assign(gapAnchors, gapAnchors + nGapAnchors);
		ov.gapHalfPx = gapHalfPx;
	}
	ov.cptColorable = cptColorable;
	ov.stack = s->vecSeq++;                    // new overlay lands on top of the shared vector pile
	ov.veOwner = activeOwnerTag(s);   // the grid it was drawn on -- its VE, nobody else s
	s->overlays.push_back(ov);
	if (!ov.gapAnchors.empty()) overlayRebuildGapCells(s, s->overlays.back());   // cut the label holes
	applyVectorStacking(s);                   // normalize ranks + set this overlay's draw-order offset
	rebuildSceneObjects(s);                   // refresh the Scene Objects checkbox list
	// Every other actor-adding path (surfaces, images, gizmo, curtains, profiles) resets the
	// clipping range after adding its actor -- this one didn't. Harmless normally (a real grid's
	// own bounds already give a comfortably wide clip range), but a promoted EMPTY-launcher scaffold
	// (_promote_dataset, drop.jl) is a perfectly flat z=0 placeholder, so ResetCamera() at promote
	// time sets a razor-thin clip slab around z=0 -- any overlay added afterward with real (nonzero)
	// relief, e.g. a SHAPENC point cloud's actual depth/elevation column, falls outside near/far and
	// is silently culled: no error, just an empty-looking window. Proven live (CARTA604_IH.nc, a
	// 17245-pt bathymetry cloud: invisible with real ~-30 m depths, visible with z~0).
	if (s->ren) s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow())
		s->widget->renderWindow()->Render();
}

// Batch text-label builder shared by gmtvtk_add_texts_ex_h (the C API export) and any internal
// caller that needs the SAME billboard-label mechanism city names use (SACRED_LAW.md: one
// operation, one function) -- e.g. a line overlay's "Show point labels" toggle (55_lineprops.cpp),
// which cannot call the C API export directly (it runs earlier in this one translation unit, before
// 90_c_api.cpp's definitions). `xy` = n (x,y) pairs, `texts` = n records joined by RS ('\x1e').
// `font` (NULL/"" -> TextLabel's own default "Arial") and `groupName` (NULL/"" -> ungrouped) tag the
// whole batch; `eventIdx` (may be NULL) wires TextLabel::mecaEvent (focal-mechanism date labels).
// `flat`/`z`/`angleDeg` are the one exception to the billboard rule (contour annotations, which must
// lie in the XY plane along their own line) -- see gmtvtk_add_texts_ex_h's own comment for the full
// rationale. Returns the number of labels actually added (blank records are skipped).
static int addTextsBatch(Scene *s, const double *xy, const char *texts, int n,
                          double r, double g, double b, int size, const char *font,
                          int bold, int italic, const char *groupName, const int *eventIdx,
                          int vcenter, const double *z, const double *angleDeg, int flat) {
	if (!sceneAlive(s) || !xy || !texts || n < 1) return 0;
	const char *p = texts;
	int added = 0;
	const double wscale = flat ? sceneWorldPerPixel(s) : 0.0;
	for (int i = 0; i < n; ++i) {
		const char *e = strchr(p, '\x1e');
		std::string txt = e ? std::string(p, e - p) : std::string(p);
		if (!txt.empty()) {
			TextLabel tl;
			tl.pos = { xy[2*i], xy[2*i + 1], z ? z[i] : 0.0 };
			tl.text = std::move(txt);
			tl.name = "Text " + std::to_string((int)s->texts.size() + 1);
			tl.color[0] = r; tl.color[1] = g; tl.color[2] = b;
			if (size > 0) tl.size = size;
			if (font && font[0]) tl.font = font;
			tl.bold = bold != 0;
			tl.italic = italic != 0;
			if (groupName && groupName[0]) tl.groupName = groupName;
			if (eventIdx) tl.mecaEvent = eventIdx[i];
			tl.vcenter = vcenter != 0;
			tl.flat    = flat != 0;
			tl.angle   = angleDeg ? angleDeg[i] : 0.0;
			tl.wscale  = wscale;
			if (tl.flat) tl.actor = vtkSmartPointer<vtkTextActor3D>::New();
			else         tl.actor = vtkSmartPointer<vtkBillboardTextActor3D>::New();
			textApplyProps(s, tl);
			(s->axesRen ? s->axesRen : s->ren)->AddActor(tl.actor);
			tl.veOwner = activeOwnerTag(s);
			s->texts.push_back(tl);
			++added;
		}
		if (!e) break;
		p = e + 1;
	}
	if (added == 0) return 0;
	rebuildSceneObjects(s);
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	return added;
}

// Toggle an existing overlay between polyline (mode 1) and points (mode 0) IN PLACE: rebuild the
// polydata cells from the retained points + segment offsets, no re-add. `toPoints` != 0 -> points.
// The "Convert to points / Convert to line" menu action (55_lineprops.cpp) drives this.
static void overlaySetMode(Scene *s, vtkActor *actor, int toPoints) {
	if (!s || !actor) return;
	Overlay *ov = nullptr;
	for (auto &o : s->overlays) if (o.actor.Get() == actor) { ov = &o; break; }
	if (!ov || !ov->baseLine) return;
	const int mode = toPoints ? 0 : 1;
	if (ov->mode == mode) return;
	vtkPolyData *pd = ov->baseLine;
	const int npts = (int)pd->GetNumberOfPoints();
	vtkNew<vtkCellArray> cells;
	if (mode == 1) {                          // points -> polylines (one cell per stored segment)
		for (int k = 0; k < ov->nseg; ++k) {
			const int a = ov->segoff[k], z = ov->segoff[k+1];
			if (z - a < 2) continue;          // a lone point is not a line
			cells->InsertNextCell(z - a);
			for (int i = a; i < z; ++i) cells->InsertCellPoint(i);
		}
		pd->SetVerts(nullptr);
		pd->SetLines(cells);
	}
	else {                                    // polylines -> points (one vertex cell per point)
		for (int i = 0; i < npts; ++i) { cells->InsertNextCell(1); cells->InsertCellPoint(i); }
		pd->SetLines(nullptr);
		pd->SetVerts(cells);
	}
	pd->Modified();
	ov->mode = mode;
	overlayBuildFill(*ov);                    // points enclose nothing; back to a line, a filled one refills
	ov->actor->GetProperty()->SetRenderPointsAsSpheres(mode == 0);   // round points, like a fresh Points overlay
	if (s->widget && s->widget->renderWindow())
		s->widget->renderWindow()->Render();
}

// Query an overlay's current mode (1 = line, 0 = points; -1 if the actor is not an overlay). Lets
// the context menu label the toggle "Convert to points" vs "Convert to line".
static int overlayMode(Scene *s, vtkActor *actor) {
	if (s && actor)
		for (auto &o : s->overlays) if (o.actor.Get() == actor) return o.mode;
	return -1;
}

// Detach ONE stored segment [segoff[segIdx],segoff[segIdx+1]) from a multi-segment overlay,
// rebuilding its points + cells from the remaining segments. Used when a segment is promoted into
// an editable Polygon (85_polygon.cpp overlayPromoteSegmentToPolygon) — the rest of the overlay
// (e.g. a coastline's other islands) stays exactly as it was.
static void overlayRemoveSegment(Scene *s, Overlay &ov, int segIdx) {
	if (!s || segIdx < 0 || segIdx >= ov.nseg || !ov.baseLine) return;
	vtkPolyData *pd = ov.baseLine;
	vtkPoints *oldPts = pd->GetPoints();
	if (!oldPts) return;

	vtkNew<vtkPoints> newPts; newPts->SetDataTypeToDouble();
	std::vector<int> segoffNew; segoffNew.push_back(0);
	for (int k = 0; k < ov.nseg; ++k) {
		if (k == segIdx) continue;
		const int ka = ov.segoff[k], kz = ov.segoff[k+1];
		for (int i = ka; i < kz; ++i) {
			double p[3]; oldPts->GetPoint(i, p);
			newPts->InsertNextPoint(p);
		}
		segoffNew.push_back((int)newPts->GetNumberOfPoints());
	}
	ov.segoff = segoffNew;
	ov.nseg -= 1;

	vtkNew<vtkCellArray> cells;
	if (ov.mode == 1) {
		for (int k = 0; k < ov.nseg; ++k) {
			const int ka = ov.segoff[k], kz = ov.segoff[k+1];
			if (kz - ka < 2) continue;          // a lone point is not a line
			cells->InsertNextCell(kz - ka);
			for (int i = ka; i < kz; ++i) cells->InsertCellPoint(i);
		}
		pd->SetLines(cells);
	}
	else {
		for (int i = 0; i < (int)newPts->GetNumberOfPoints(); ++i) { cells->InsertNextCell(1); cells->InsertCellPoint(i); }
		pd->SetVerts(cells);
	}
	pd->SetPoints(newPts);
	pd->Modified();
	overlayBuildFill(ov);                     // the rings changed: a filled overlay's area follows them
}

// THE arrow as a UNIT glyph — tail at the origin, tip at (1,0,0), the frame every vector-field layer
// scales and turns per point — drawn by THE arrow (arrowParts, 10_geometry.cpp) with the layer's GMT
// vector attributes. `st` without a head size of its own takes heads 0.30 of the arrow (the field look):
// a field's heads grow with its arrows. Flat (2-D map): the shaft, every filled head and every pen
// stroke as filled polygons, the shaft and strokes `kShaft` thick. Solid (3-D): that same outline given
// the same thickness in z — a body that reads from any camera, with the 2-D one's exact proportions.
static vtkSmartPointer<vtkPolyData> arrowGlyphPD(const ArrowStyle &st, bool solid) {
	// half-thickness of the shaft and of pen strokes (unit arrow): a body's, or a line drawing's when the
	// heads are not filled (a field drawn as lines, grdvector with "Solid 3-D arrows" unticked)
	const double kShaft = st.fill ? 0.045 : 0.012;
	ArrowStyle g = st;
	if (!(g.headFrac > 0.0)) g.headFrac = 0.30;
	g.trimPt[0] = g.trimPt[1] = 0.0;                           // a unit glyph has no points to trim
	ArrowParts ap;
	vtkNew<vtkPoints> pts;
	vtkNew<vtkCellArray> polys;
	auto poly = [&](const std::vector<AP2> &v) {
		if (v.size() < 3) return;
		polys->InsertNextCell((vtkIdType)v.size());
		for (const AP2 &q : v) polys->InsertCellPoint(pts->InsertNextPoint(q[0], q[1], 0.0));
	};
	auto band = [&](const AP2 &a, const AP2 &b) {             // a pen stroke `kShaft` thick
		const double dx = b[0] - a[0], dy = b[1] - a[1], L = std::hypot(dx, dy);
		if (!(L > 0.0)) return;
		const double nx = -dy / L * kShaft, ny = dx / L * kShaft;
		poly({ { a[0] + nx, a[1] + ny }, { a[0] - nx, a[1] - ny }, { b[0] - nx, b[1] - ny }, { b[0] + nx, b[1] + ny } });
	};
	if (arrowParts(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, g, ap)) {
		band(ap.s0, ap.s1);
		for (const auto &f : ap.fills) poly(f);
		for (const auto &k : ap.strokes) for (size_t i = 1; i < k.size(); ++i) band(k[i - 1], k[i]);
	}
	vtkNew<vtkPolyData> flat; flat->SetPoints(pts); flat->SetPolys(polys);
	vtkNew<vtkTriangleFilter> tri; tri->SetInputData(flat); tri->Update();   // concave heads, one cell type
	vtkSmartPointer<vtkPolyData> out = vtkSmartPointer<vtkPolyData>::New();
	if (!solid) { out->DeepCopy(tri->GetOutput()); return out; }
	// Solid: top and bottom faces at z = +-kShaft, and a wall on every edge only one triangle uses (the
	// outline). Pieces overlap (a head over the shaft's end): harmless for an opaque lit body.
	vtkPolyData *t = tri->GetOutput();
	vtkNew<vtkPoints> sp;
	vtkNew<vtkCellArray> sc;
	const vtkIdType n = t->GetNumberOfPoints();
	for (vtkIdType i = 0; i < n; ++i) { double q[3]; t->GetPoint(i, q); sp->InsertNextPoint(q[0], q[1], kShaft); }
	for (vtkIdType i = 0; i < n; ++i) { double q[3]; t->GetPoint(i, q); sp->InsertNextPoint(q[0], q[1], -kShaft); }
	std::map<std::pair<vtkIdType, vtkIdType>, int> edges;      // undirected edge -> how many triangles use it
	std::vector<std::array<vtkIdType, 2>> directed;
	vtkCellArray *tc = t->GetPolys();
	tc->InitTraversal();
	vtkNew<vtkIdList> ids;
	while (tc->GetNextCell(ids)) {
		if (ids->GetNumberOfIds() != 3) continue;
		const vtkIdType a = ids->GetId(0), b = ids->GetId(1), c = ids->GetId(2);
		const vtkIdType top[3] = { a, b, c }, bot[3] = { c + n, b + n, a + n };
		sc->InsertNextCell(3, top); sc->InsertNextCell(3, bot);
		for (const auto &e : { std::array<vtkIdType, 2>{ a, b }, std::array<vtkIdType, 2>{ b, c }, std::array<vtkIdType, 2>{ c, a } }) {
			++edges[{ std::min(e[0], e[1]), std::max(e[0], e[1]) }];
			directed.push_back(e);
		}
	}
	for (const auto &e : directed)
		if (edges[{ std::min(e[0], e[1]), std::max(e[0], e[1]) }] == 1) {
			const vtkIdType q1[3] = { e[1], e[0], e[0] + n }, q2[3] = { e[1], e[0] + n, e[1] + n };
			sc->InsertNextCell(3, q1); sc->InsertNextCell(3, q2);
		}
	vtkNew<vtkPolyData> body; body->SetPoints(sp); body->SetPolys(sc);
	vtkNew<vtkPolyDataNormals> norms;                         // hard edges: a flat-sided body, not a blob
	norms->SetInputData(body);
	norms->ComputePointNormalsOn(); norms->ComputeCellNormalsOff(); norms->SplittingOn();
	norms->ConsistencyOn(); norms->AutoOrientNormalsOff();
	norms->Update();
	out->DeepCopy(norms->GetOutput());
	return out;
}

// ---- generic screen-constant SYMBOL layers (volcanoes, seismicity, cities, …) ----------------
// Build a UNIT glyph (centred at origin, fits a radius-0.5 circle -> diameter 1) for a GMT symbol
// code. Filled shapes -> a single polygon cell (fill = actor colour, outline = actor EdgeVisibility);
// open shapes (x + -) -> line cells (no fill, drawn in the edge colour). `filled` is returned so the
// caller knows whether the fill colour applies. Unknown code -> circle.
static vtkSmartPointer<vtkPolyData> makeSymbolGlyph(const std::string &sym, bool &filled,
                                                    const ArrowStyle *arrow = nullptr) {
	if (sym == "arrow") {                  // flat arrow: THE arrow (arrowGlyphPD), the layer's own attributes
		filled = true;                     // same frame as the solid one (tail at the origin, tip at (1,0,0)),
		return arrowGlyphPD(arrow ? *arrow : ArrowStyle(), false);   // so a layer keeps anchor and length flat
	}
	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	vtkNew<vtkPoints> p;
	vtkNew<vtkCellArray> ca;
	const double R = 0.5, D2R = vtkMath::Pi() / 180.0;
	// closed regular n-gon, first vertex at `startDeg`, on radius R -> one filled polygon
	auto poly = [&](int n, double startDeg) {
		filled = true;
		ca->InsertNextCell(n);
		for (int i = 0; i < n; ++i) {
			const double a = (startDeg + i * 360.0 / n) * D2R;
			ca->InsertCellPoint(p->InsertNextPoint(R * std::cos(a), R * std::sin(a), 0.0));
		}
		pd->SetPoints(p); pd->SetPolys(ca);
	};
	if      (sym == "c") poly(32, 0.0);    // circle
	else if (sym == "p") {                 // point: GMT draws a tiny fixed dot -> a small circle
		filled = true;
		ca->InsertNextCell(16);
		for (int i = 0; i < 16; ++i) {
			const double a = i * 360.0 / 16 * D2R;
			ca->InsertCellPoint(p->InsertNextPoint(0.15 * std::cos(a), 0.15 * std::sin(a), 0.0));
		}
		pd->SetPoints(p); pd->SetPolys(ca);
	}
	else if (sym == "s") poly(4, 45.0);    // square
	else if (sym == "t") poly(3, 90.0);    // triangle (apex up)
	else if (sym == "i") poly(3, -90.0);   // inverted triangle (apex down)
	else if (sym == "d") poly(4, 90.0);    // diamond
	else if (sym == "h") poly(6, 0.0);     // hexagon
	else if (sym == "n") poly(5, 90.0);    // pentagon
	else if (sym == "g") poly(8, 22.5);    // octagon
	else if (sym == "a") {                 // 5-point star (concave -> hand-triangulated + outline)
		// The OpenGL2 mapper fan-triangulates a polygon cell from its vertex 0, which fills a CONCAVE
		// star wrong (the notches get covered -> an arrow blob). So build the FILL as an explicit fan
		// of triangles from the centre, and carry the 10-segment boundary as a separate closed
		// polyline. addSymbols paints the triangles with the fill colour and the polyline with the
		// edge colour (per-cell direct colours), so there are no internal "spoke" edges.
		filled = true;
		const double ri = 0.20;
		const vtkIdType ctr = p->InsertNextPoint(0.0, 0.0, 0.0);
		vtkIdType v[10];
		for (int i = 0; i < 10; ++i) {
			const double a = (90.0 + i * 36.0) * D2R, rr = (i % 2 == 0) ? R : ri;
			v[i] = p->InsertNextPoint(rr * std::cos(a), rr * std::sin(a), 0.0);
		}
		for (int i = 0; i < 10; ++i) {            // fill: centre-fan triangles
			ca->InsertNextCell(3);
			ca->InsertCellPoint(ctr); ca->InsertCellPoint(v[i]); ca->InsertCellPoint(v[(i + 1) % 10]);
		}
		vtkNew<vtkCellArray> lines;               // outline: closed boundary polyline (no spokes)
		lines->InsertNextCell(11);
		for (int i = 0; i < 10; ++i) lines->InsertCellPoint(v[i]);
		lines->InsertCellPoint(v[0]);
		pd->SetPoints(p); pd->SetPolys(ca); pd->SetLines(lines);
	}
	else if (sym == "x" || sym == "+" || sym == "-" || sym == "y") {   // open line glyphs
		filled = false;
		auto seg = [&](double x0, double y0, double x1, double y1) {
			const vtkIdType i0 = p->InsertNextPoint(x0, y0, 0.0);
			const vtkIdType i1 = p->InsertNextPoint(x1, y1, 0.0);
			ca->InsertNextCell(2); ca->InsertCellPoint(i0); ca->InsertCellPoint(i1);
		};
		if      (sym == "x") { seg(-R, -R, R, R); seg(-R, R, R, -R); }   // diagonal cross
		else if (sym == "+") { seg(-R, 0, R, 0);  seg(0, -R, 0, R);  }   // plus
		else if (sym == "y") { seg(0, -R, 0, R); }                       // vertical dash
		else                 { seg(-R, 0, R, 0); }                       // dash
		pd->SetPoints(p); pd->SetLines(ca);
	}
	else poly(32, 0.0);                    // unknown -> circle
	return pd;
}

// A UNIT SATELLITE BODY — the 3-D glyph behind symbol code "sat" (the Satellite menu plants one on
// each orbit at the current epoch). Built from VTK primitives rather than shipped as a mesh file:
// ~500 triangles, no asset to install beside the DLL, no third-party licence, and it stays a
// compiled-in constant like every other glyph here. Canonical frame, sized to the same Ø1 unit box
// the other glyphs use: the solar wings run along X (x in ±0.50), +Z is the antenna mast and -Z the
// nadir dish (z in -0.25..0.31), the body is thin in Y (±0.13).
// Per-part colours are baked into the CellData as a NAMED array ("satRGB", never the active scalars):
// inert today — the solid pipeline colours the whole glyph by the actor, like a sphere or a cube —
// but they cost nothing and are what a per-part colour pass would read.
static vtkSmartPointer<vtkPolyData> makeSatelliteGlyph() {
	static const unsigned char kBus[3]   = { 218, 176,  84 };   // gold thermal blanket
	static const unsigned char kWing[3]  = {  46,  84, 158 };   // solar cells
	static const unsigned char kMetal[3] = { 200, 205, 212 };   // dish, mast, wing booms

	vtkNew<vtkAppendPolyData> app;
	std::vector<std::pair<vtkIdType, const unsigned char *>> parts;   // (ncells, colour), in append order

	// Push one primitive through an affine placement into the pile, remembering its cell count so the
	// colours below can be laid down per part. Everything is triangulated on the way in: vtkCubeSource
	// emits quads and vtkConeSource a polygon cap, and a glyph source that mixes cell types shades
	// unevenly under vtkGlyph3DMapper.
	auto add = [&](vtkAlgorithmOutput *port, vtkTransform *t, const unsigned char *rgb) {
		vtkNew<vtkTriangleFilter> tri;
		tri->SetInputConnection(port);
		vtkNew<vtkTransformPolyDataFilter> xf;
		xf->SetInputConnection(tri->GetOutputPort());
		xf->SetTransform(t);
		xf->Update();
		parts.emplace_back(xf->GetOutput()->GetNumberOfCells(), rgb);
		vtkNew<vtkPolyData> part;
		part->DeepCopy(xf->GetOutput());
		app->AddInputData(part);            // the filter references it; the local smart pointer may die
	};
	vtkNew<vtkTransform> ident;

	vtkNew<vtkCubeSource> bus;                          // spacecraft bus
	bus->SetXLength(0.26); bus->SetYLength(0.24); bus->SetZLength(0.26);
	add(bus->GetOutputPort(), ident, kBus);

	for (int sx = -1; sx <= 1; sx += 2) {               // the two solar wings + the booms carrying them
		vtkNew<vtkCubeSource> wing;
		wing->SetXLength(0.30); wing->SetYLength(0.26); wing->SetZLength(0.015);
		vtkNew<vtkTransform> tw; tw->Translate(sx * 0.35, 0.0, 0.0);
		add(wing->GetOutputPort(), tw, kWing);

		vtkNew<vtkCylinderSource> boom;                 // vtkCylinderSource runs along Y -> turn it to X
		boom->SetRadius(0.010); boom->SetHeight(0.08); boom->SetResolution(8);
		vtkNew<vtkTransform> tb; tb->Translate(sx * 0.17, 0.0, 0.0); tb->RotateZ(90.0);
		add(boom->GetOutputPort(), tb, kMetal);
	}

	vtkNew<vtkConeSource> dish;                         // nadir dish: apex at the bus, open end facing -Z
	dish->SetRadius(0.10); dish->SetHeight(0.12); dish->SetResolution(16);
	dish->SetDirection(0.0, 0.0, 1.0); dish->SetCenter(0.0, 0.0, -0.19);
	add(dish->GetOutputPort(), ident, kMetal);

	vtkNew<vtkCylinderSource> mast;                     // antenna mast, +Z (away from Earth)
	mast->SetRadius(0.008); mast->SetHeight(0.18); mast->SetResolution(8);
	vtkNew<vtkTransform> tm; tm->Translate(0.0, 0.0, 0.22); tm->RotateX(90.0);
	add(mast->GetOutputPort(), tm, kMetal);

	vtkNew<vtkPolyDataNormals> norms;                   // hard edges: the bus must read as a box, not a blob
	norms->SetInputConnection(app->GetOutputPort());
	norms->ComputePointNormalsOn(); norms->ComputeCellNormalsOff(); norms->SplittingOn();
	norms->Update();
	vtkSmartPointer<vtkPolyData> out = norms->GetOutput();

	const vtkIdType nc = out->GetNumberOfCells();       // splitting duplicates POINTS, never reorders cells
	vtkNew<vtkUnsignedCharArray> cc;
	cc->SetNumberOfComponents(3); cc->SetName("satRGB"); cc->SetNumberOfTuples(nc);
	vtkIdType t = 0;
	for (auto &pr : parts)
		for (vtkIdType i = 0; i < pr.first && t < nc; ++i, ++t) cc->SetTypedTuple(t, pr.second);
	for (; t < nc; ++t) cc->SetTypedTuple(t, kMetal);
	out->GetCellData()->AddArray(cc);                   // AddArray, NOT SetScalars — see the note above
	return out;
}

// Unit-diameter (radius 0.5) SOLID 3-D glyph for "o" (sphere) / "u" (cube) — a true volume, not a
// flat XY polygon, so it stays visible from any camera angle (the flat glyphs above go edge-on
// invisible in an oblique 3-D view). Always filled; normals included so LightingOn() actually
// shades it (addSymbols turns lighting on only for these two codes).
static vtkSmartPointer<vtkPolyData> makeSolidGlyph(const std::string &sym, const ArrowStyle *arrow = nullptr) {
	if (sym == "sat") return makeSatelliteGlyph();     // spacecraft body (built above, already normalled)
	if (sym == "arrow")                 // vector arrow: TAIL at the origin, tip at (1,0,0) — a vector is drawn
		return arrowGlyphPD(arrow ? *arrow : ArrowStyle(), true);   // FROM its point. THE arrow, as a body
	if (sym == "u") {                   // cube: vtkCubeSource has no built-in normals -> compute them
		vtkNew<vtkCubeSource> cube;
		cube->SetXLength(1.0); cube->SetYLength(1.0); cube->SetZLength(1.0);
		vtkNew<vtkPolyDataNormals> norms;
		norms->SetInputConnection(cube->GetOutputPort());
		norms->ComputePointNormalsOn(); norms->ComputeCellNormalsOff(); norms->SplittingOn();
		norms->Update();
		return norms->GetOutput();
	}
	vtkNew<vtkSphereSource> sph;           // sphere: normals are generated automatically
	sph->SetRadius(0.5); sph->SetThetaResolution(16); sph->SetPhiResolution(16);
	sph->Update();
	return sph->GetOutput();
}

// Per-frame (renderer StartEvent): rescale every symbol layer's glyph so its on-screen size stays
// `sizePx` pixels at any zoom. `vph` = world height spanning the full viewport at the focal plane —
// the SAME camera math the gizmo uses; worldPerPx = vph / viewportHeightPx. The unit glyph is Ø1, so
// ScaleFactor = sizePx * worldPerPx. ClientData is the Scene*. (Also callable directly to prime it.)
static void symbolRescaleCB(vtkObject*, unsigned long, void *clientData, void*) {
	Scene *s = static_cast<Scene*>(clientData);
	if (!s || !s->ren || s->symbols.empty()) return;
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (!cam) return;
	const int *sz = s->ren->GetSize();
	const double Hpx = (sz && sz[1] > 0) ? (double)sz[1] : 600.0;   // DEVICE px (matches WorldToDisplay)
	double vph;
	if (cam->GetParallelProjection())
		vph = 2.0 * cam->GetParallelScale();
	else
		vph = 2.0 * cam->GetDistance() * std::tan(cam->GetViewAngle() * 0.5 * vtkMath::Pi() / 180.0);
	// sizePx is LOGICAL pixels (what a user means); 1 logical px = dpr device px, so multiply by dpr.
	const double dpr = (s->widget) ? s->widget->devicePixelRatioF() : 1.0;
	const double worldPerLogPx = (vph / Hpx) * dpr;
	for (auto &sl : s->symbols) {
		// A WORLD-SIZED layer (a spacecraft body) is a thing standing in the scene, not a marker drawn
		// on it: its size is in world units and the camera is what makes it bigger or smaller, so the
		// per-frame screen-constant rule is exactly what must NOT be applied to it. Everything else
		// keeps worldSize == 0 and the pixel rule below, unchanged.
		// A world-sized body also obeys its floors (SymbolLayer::worldMin*): never thinner than twice
		// the track it stands on, whether that track is currently a world-sized tube or a screen-width
		// line. The pixel floor can only be compared here, where worldPerLogPx is known.
		const double wfloor = std::max(sl.worldMinWorld, sl.worldMinPx * worldPerLogPx);
		const double scale = (sl.worldSize > 0.0) ? std::max(sl.worldSize, wfloor)
		                                          : std::max(1e-9, sl.sizePx * worldPerLogPx);
		if (sl.glyphMapper) {                  // solid3D: GPU-instanced path (vtkGlyph3DMapper)
			sl.glyphMapper->SetScaleFactor(scale);
			sl.glyphMapper->Modified();
		}
		else if (sl.glyph) {                 // flat glyphs: CPU-duplicated path (vtkGlyph3D)
			sl.glyph->SetScaleFactor(scale);
			sl.glyph->Modified();
		}
		else continue;
		if (sl.solid3D && sl.zfix) {           // cancel the actor's (1,1,zfac*ve) Z-squash, see SymbolLayer
			// …EXCEPT ON A BODY, WHERE THERE IS NO SQUASH TO CANCEL. `globeAttachActor` puts every
			// hooked actor at scale (1,1,1) and the body transform has already folded z in, so undoing
			// a squash that is not there multiplies the glyph's height by 1/zfac. On a grid in METRES
			// that is ~1e5: the spacecraft became a sheet taller than the window, seen edge-on as a
			// white vertical band across the globe. Cancel only what the actor is actually wearing.
			const double zc = s->globe ? 1.0 : sceneZScale(s);
			const double zInv = (std::fabs(zc) > 1e-12) ? (1.0 / zc) : 0.0;   // ve==0 (flat) -> degenerate, harmless
			sl.zfix->Identity();
			sl.zfix->Scale(1.0, 1.0, zInv);
		}
	}
}

// ---- vector DRAW-ORDER stacking ----------------------------------------------------------------
// Vectors (line overlays, symbol layers, polygons / fault traces) now share the SAME unified pile
// as the base relief and grids (see applyStacking above) — "stacking" decides WHO DRAWS ON TOP
// where elements overlap, including a vector versus the grid it sits on. These thin wrappers keep
// the historical call sites working; they funnel into the one pile. polyHandles ride a much-more-
// negative constant offset (85_polygon.cpp) so edit handles stay visible above any pile rank.
static void applyVectorStacking(Scene *s) { applyStacking(s); }
static void restackVector(Scene *s, int *stackPtr, int op) { restackStack(s, stackPtr, op); }

// The FLAT counterpart of a solid glyph: a sphere seen straight down on a 2-D map IS a circle, and a
// cube IS a square. Used by symbolApplyKind — never by the plotters, which keep asking for what they
// mean ("o") and let the viewer decide how that reads in the current view mode.
// ("sat" -> diamond: seen straight down on a flat map a spacecraft has no third dimension to be a
// body in either, and a diamond keeps it distinct from the circles every other layer defaults to.)
static inline std::string symFlatCode(const std::string &sym) {
	if (sym == "u")   return "s";
	if (sym == "sat") return "d";
	if (sym == "arrow") return "arrow";   // an arrow seen from above is still an arrow (makeSymbolGlyph)
	return "c";
}

// THE constructor of a symbol layer's render pipeline — the only place either pipeline is wired.
// addSymbols calls it to build a new layer, symbolApplyKind when the 2-D/3-D mode flips a solid layer
// to its flat counterpart and back, and the shape menu when the user picks another glyph. Everything
// it needs beyond the points comes off the layer itself (sym, sizePx, colours, edge width) or off the
// input polydata (the per-point size factors "symScale" as active scalars, the per-point colours
// "symRGB" as a named array), so a rebuild can never silently drop them. SACRED_LAW.md: same
// operation, same function — a second copy of this wiring is the violation, and the one that existed
// (the shape menu's hand-rolled downgrade) is exactly how per-point sizes and colours got lost.
static void symbolSetPipeline(Scene *s, SymbolLayer &sl, vtkPolyData *in, bool solid) {
	if (!s || !in || !sl.actor) return;
	const std::string code = solid ? sl.sym : (sl.wantSolid ? symFlatCode(sl.sym) : sl.sym);
	bool glyphFilled = true;
	// An external model loaded onto this layer IS its solid shape — makeSolidGlyph is the built-in
	// catalogue, and a loaded model simply takes its place (it arrives normalised to the same unit
	// contract, so every size/placement rule below is unchanged). The flat branch is untouched: a
	// top-down 2-D map has no third dimension for a model to be a body in.
	vtkSmartPointer<vtkPolyData> src = solid ? (sl.customGlyph ? sl.customGlyph : makeSolidGlyph(code, &sl.arrow))
	                                         : makeSymbolGlyph(code, glyphFilled, &sl.arrow);
	const bool wantFill = glyphFilled && (sl.wantFilled != 0);
	const double fr = sl.fillRGB[0], fg = sl.fillRGB[1], fb = sl.fillRGB[2];
	const double er = sl.edgeRGB[0], eg = sl.edgeRGB[1], eb = sl.edgeRGB[2];
	const double edgeWidth = sl.edgeWidth;
	// Per-point size factors / colours, as they were handed in (see the array names above).
	const bool hasScale = (in->GetPointData()->GetScalars() != nullptr);
	const bool hasRGB   = (in->GetPointData()->GetArray("symRGB") != nullptr);
	// Per-point DIRECTION (an arrow layer's vectors, "symVec"): the glyph's +X axis is turned onto it.
	// A layer without it is not oriented at all, exactly as before.
	const bool hasVec   = (in->GetPointData()->GetArray("symVec") != nullptr);
	// A glyph that carries BOTH filled polys and outline lines (the concave star) is coloured PER
	// CELL — fill triangles in the fill colour, the boundary polyline in the edge colour — so the
	// outline is the star boundary only (no internal triangulation spokes that EdgeVisibility draws).
	const bool cellColoured = (src->GetNumberOfLines() > 0 && src->GetNumberOfPolys() > 0);
	if (cellColoured) {
		auto to255 = [](double c) { return (unsigned char)(c < 0 ? 0 : c > 1 ? 255 : c * 255.0 + 0.5); };
		unsigned char cf[3] = { to255(fr), to255(fg), to255(fb) };   // fill (triangles)
		unsigned char ce[3] = { to255(er), to255(eg), to255(eb) };   // edge (boundary line)
		const vtkIdType nL = src->GetNumberOfLines(), nP = src->GetNumberOfPolys();
		vtkNew<vtkUnsignedCharArray> cc; cc->SetNumberOfComponents(3); cc->SetNumberOfTuples(nL + nP);
		vtkIdType t = 0;                              // vtkPolyData cell order is Verts, Lines, Polys
		for (vtkIdType i = 0; i < nL; ++i, ++t) cc->SetTypedTuple(t, wantFill ? ce : cf);
		for (vtkIdType i = 0; i < nP; ++i, ++t) cc->SetTypedTuple(t, cf);
		src->GetCellData()->SetScalars(cc);
	}

	// Solid 3-D glyphs ride the actor's (1,1,zfac*ve) Z scale for POSITION like every other symbol,
	// but that would also squash their own volume flat (zfac converts metres to a tiny degree-
	// equivalent unit). `zfix` pre-divides the unit source's Z by that same factor so it cancels
	// out after the actor re-applies it — kept live (not baked once) because ve changes at runtime;
	// symbolRescaleCB updates it every frame alongside the screen-size ScaleFactor.
	vtkSmartPointer<vtkTransform> zfix;
	vtkSmartPointer<vtkTransformPolyDataFilter> zfixFilter;
	vtkSmartPointer<vtkGlyph3D>       g;
	vtkSmartPointer<vtkGlyph3DMapper> gm;
	vtkSmartPointer<vtkMapper> map3D;
	if (solid) {
		zfix = vtkSmartPointer<vtkTransform>::New();
		zfixFilter = vtkSmartPointer<vtkTransformPolyDataFilter>::New();
		zfixFilter->SetInputData(src);
		zfixFilter->SetTransform(zfix);
		// solid (sphere/cube) uses vtkGlyph3DMapper — GPU instancing, the source mesh is uploaded ONCE
		// and drawn N times, never duplicated into one combined CPU polydata. vtkGlyph3D would tessellate
		// and copy the full sphere mesh (e.g. 16x16 res, ~480 tris) into ONE polydata PER point — for a
		// 30k-event seismicity catalog that's ~15M triangles built on the CPU every time the source is
		// touched, which is exactly what made "Global seismicity" slow to plot and to manipulate (point
		// clouds never hit this path — they render as bare vtkPoints, no glyphing at all).
		vtkNew<vtkGlyph3DMapper> m;
		m->SetInputData(in);
		m->SetSourceConnection(zfixFilter->GetOutputPort());
		// Per-point size factors work HERE TOO, and by the same rule as the flat path: ScaleFactor is
		// the screen-size driver (symbolRescaleCB) and the array multiplies it, so a magnitude-scaled
		// catalog keeps its relative sizes while staying screen-constant. NoDataScaling (what this
		// branch used to do unconditionally) threw the factors away and drew every event at the
		// layer's base size — the whole point of a scaled-symbol layer, silently lost.
		if (hasScale) { m->SetScaleArray("symScale");  m->SetScaleModeToScaleByMagnitude(); }
		else          { m->SetScaleModeToNoDataScaling(); }
		if (hasVec) {
			m->OrientOn();
			m->SetOrientationArray("symVec");
			m->SetOrientationModeToDirection();
		}
		else m->OrientOff();
		m->SetScaleFactor(sl.sizePx > 0.0 ? sl.sizePx : 8.0);   // placeholder; primed + driven per frame
		if (hasRGB) {
			m->ScalarVisibilityOn();
			m->SetScalarModeToUsePointFieldData();
			m->SelectColorArray("symRGB");
			m->SetColorModeToDirectScalars();
		}
		else { m->ScalarVisibilityOff(); }
		gm = m;
		map3D = m;
	}
	else {
		vtkSmartPointer<vtkGlyph3D> gg = vtkSmartPointer<vtkGlyph3D>::New();
		gg->SetSourceData(src);
		gg->SetInputData(in);
		// Uniform size unless the layer carries per-point factors; ScaleFactor is the screen-size
		// driver either way (symbolRescaleCB), so scale-by-scalar multiplies the two and the layer
		// stays screen-constant with each glyph at its own relative size.
		if (hasScale) gg->SetScaleModeToScaleByScalar();
		else          gg->SetScaleModeToDataScalingOff();
		if (hasVec) {                         // input array 1 = the vectors vtkGlyph3D orients by
			gg->OrientOn();
			gg->SetVectorModeToUseVector();
			gg->SetInputArrayToProcess(1, 0, 0, vtkDataObject::FIELD_ASSOCIATION_POINTS, "symVec");
		}
		else gg->OrientOff();
		gg->SetScaleFactor(sl.sizePx > 0.0 ? sl.sizePx : 8.0);   // placeholder; primed + driven per frame
		g = gg;

		vtkNew<vtkPolyDataMapper> map;
		map->SetInputConnection(gg->GetOutputPort());
		if (hasRGB) {                         // per-point fill: colour by the named array, not the
			map->ScalarVisibilityOn();        // active (scale) scalars — vtkGlyph3D copies input point
			map->SetScalarModeToUsePointFieldData();   // data onto every generated glyph point
			map->SelectColorArray("symRGB");
			map->SetColorModeToDirectScalars();
		}
		else if (cellColoured) { map->ScalarVisibilityOn(); map->SetScalarModeToUseCellData(); map->SetColorModeToDirectScalars(); }
		else                   { map->ScalarVisibilityOff(); }
		// The huge negative bias below forces a flat glyph to WIN the depth test against the coincident
		// surface it sits directly on (z=0, e.g. a volcano marker) — it has no real depth of its own.
		// A solid glyph (sphere/cube) DOES carry real depth (e.g. a buried earthquake hypocentre) and
		// must lose the depth test to genuinely shallower surface geometry above it (the solid branch
		// above leaves its mapper at the default unbiased depth resolution).
		vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();   // lift off the z=0 map plane
		map->SetRelativeCoincidentTopologyPolygonOffsetParameters(0.0, -8000.0);
		map->SetRelativeCoincidentTopologyLineOffsetParameters(0.0, -8000.0);
		map->SetRelativeCoincidentTopologyPointOffsetParameter(-8000.0);
		map3D = map;
	}

	sl.actor->SetMapper(map3D);
	// Flat glyphs are unlit (constant colour, like the gizmo). A sphere/cube needs real shading to
	// read as a volume rather than a flat disc — that's the whole point of offering them — so turn
	// lighting ON just for those two; a sphere's fine facet mesh also looks messy with edges drawn,
	// so skip EdgeVisibility for it (a cube keeps its box outline, which reads fine).
	sl.actor->GetProperty()->SetLighting(solid);
	if (wantFill) {
		sl.actor->GetProperty()->SetColor(fr, fg, fb);
		sl.actor->GetProperty()->SetEdgeColor(er, eg, eb);
		// Cell-coloured glyphs (star) draw their outline as a coloured boundary line, NOT actor edges
		// (which would expose the fill triangulation as spokes); edgeWidth sets that line's width.
		// (a spacecraft glyph is a many-facet assembly like the sphere — edges would draw its whole
		// triangulation, so it is excluded for the same reason "o" is; a cube's box outline reads fine)
		sl.actor->GetProperty()->SetEdgeVisibility((edgeWidth > 0.0 && !cellColoured && code != "o" && code != "sat") ? 1 : 0);
		sl.actor->GetProperty()->SetLineWidth(edgeWidth > 0.0 ? edgeWidth : 1.0);
	}
	else {                                 // open glyph: drawn in the edge colour, no fill
		sl.actor->GetProperty()->SetColor(er, eg, eb);
		sl.actor->GetProperty()->SetEdgeVisibility(0);
		sl.actor->GetProperty()->SetLineWidth(edgeWidth > 0.0 ? edgeWidth : 1.5);
	}
	sl.glyph = g;  sl.glyphMapper = gm;  sl.zfix = zfix;  sl.zfixFilter = zfixFilter;
	sl.solid3D = solid;  sl.filled = wantFill;
}

// Put ONE layer's glyph KIND right for the current view mode — the sibling of symbolApplyZ
// (10_geometry.cpp), and driven from the same place (applyVE). A sphere is a 3-D body: looking
// straight down at a flat-2-D map there is no third dimension for it to be a body IN, so the layer
// draws its flat counterpart (circle / square) there and the real volume the moment the view tilts.
// A layer that asked for a flat glyph in the first place is left alone.
// Returns true when the pipeline actually changed — the caller must then re-run the vector stacking,
// because WHO OCCLUDES WHOM is decided from `solid3D` (applyStacking: a flat glyph goes to the
// depth-cleared overlay layer and draws over everything; a real 3-D body stays in the main renderer
// and loses the depth test to terrain above it). Switching the pipeline without restacking left a
// tilted view drawing buried hypocentres straight THROUGH the surface.
static bool symbolApplyKind(Scene *s, SymbolLayer &sl) {
	if (!sl.wantSolid || !sl.actor) return false;
	const bool solid = !(s && s->flat2d);
	if (solid == sl.solid3D) return false;             // already running the right pipeline
	vtkPolyData *in = symInputPD(sl);
	if (!in) return false;
	symbolSetPipeline(s, sl, in, solid);
	symbolRescaleCB(nullptr, 0, s, nullptr);           // prime ScaleFactor/zfix on the new pipeline
	return true;
}

// ---- ARROW layers (a vector field drawn as solid arrows: a symbol layer carrying "symVec") ----------

// The height an ARROW stands at when its source has none: the highest relief under its whole length
// (tail to tip, 25 samples of the active grid), so a straight solid arrow is not buried in the slope
// it crosses. A draped line followed the ground vertex by vertex; a rigid arrow has to clear it.
// (lon,lat) TRUE coords, (u,v) its direction, `len` its length in WORLD units (x = lon*xfac).
static double arrowGroundZ(Scene *s, double lon, double lat, double u, double v, double len) {
	const double m = std::sqrt(u*u + v*v);
	const double gx = (s->xfac != 0.0) ? s->xfac : 1.0;
	const double dlon = (m > 0.0) ? len * u / m / gx : 0.0, dlat = (m > 0.0) ? len * v / m : 0.0;
	double zmax = -std::numeric_limits<double>::infinity();
	for (int k = 0; k <= 24; ++k) {
		const double z = sampleActiveZ(s, lon + dlon * k / 24.0, lat + dlat * k / 24.0);
		if (std::isfinite(z) && z > zmax) zmax = z;
	}
	if (!std::isfinite(zmax)) return 0.0;
	// …and lifted by the arrow's own head radius (0.12 of its length, makeSolidGlyph "arrow"), turned
	// from world units into the layer's z units at the current exaggeration, so the axis resting on
	// the highest ground does not leave half the arrow inside it.
	const double zc = layerZScale(s, activeOwnerTag(s));
	return zmax + ((zc > 0.0) ? 0.12 * len / zc : 0.0);
}

// Re-seat the auto-grounded points of an arrow layer after its length changed (a longer arrow crosses
// more relief). Points that came with their own z are never touched.
static void arrowRegroundLayer(Scene *s, SymbolLayer &sl) {
	const size_t n = sl.zOrig.size();
	if (sl.arrowGrounded.size() != n || sl.uvOrig.size() != n * 2 || sl.xyOrig.size() != n * 2) return;
	vtkPolyData *pd = symInputPD(sl);
	vtkDataArray *sc = pd ? pd->GetPointData()->GetArray("symScale") : nullptr;
	for (size_t i = 0; i < n; ++i) {
		if (!sl.arrowGrounded[i]) continue;
		const double f = sc ? sc->GetComponent((vtkIdType)i, 0) : 1.0;
		sl.zOrig[i] = arrowGroundZ(s, sl.xyOrig[2*i], sl.xyOrig[2*i+1], sl.uvOrig[2*i], sl.uvOrig[2*i+1],
		                           sl.worldSize * f);
	}
	sl.posMode = -1;                                   // force symbolApplyZ to write the points back
	symbolApplyZ(s, sl);
}

// THE recolouring of an arrow layer: `ptRGB` = one RGB (0..1) per arrow (colour by magnitude), or
// null = drop the per-arrow colours and paint the whole layer (r,g,b). Rebuilt through
// symbolSetPipeline, THE constructor, so orientation and sizes come along untouched. The export
// (gmtvtk_arrows_set_rgb_h) and the properties menu both come here.
static bool arrowLayerSetRGB(Scene *s, SymbolLayer &sl, const double *ptRGB, int npts,
                             double r, double g, double b) {
	vtkPolyData *pd = symInputPD(sl);
	if (!pd) return false;
	const vtkIdType n = pd->GetNumberOfPoints();
	if (ptRGB && npts != (int)n) return false;
	pd->GetPointData()->RemoveArray("symRGB");
	if (ptRGB) {
		auto to255 = [](double c) { return (unsigned char)(c < 0 ? 0 : c > 1 ? 255 : c * 255.0 + 0.5); };
		vtkNew<vtkUnsignedCharArray> cc; cc->SetName("symRGB"); cc->SetNumberOfComponents(3);
		cc->SetNumberOfTuples(n);
		for (vtkIdType i = 0; i < n; ++i) {
			unsigned char t[3] = { to255(ptRGB[3*i]), to255(ptRGB[3*i+1]), to255(ptRGB[3*i+2]) };
			cc->SetTypedTuple(i, t);
		}
		pd->GetPointData()->AddArray(cc);
	}
	else {
		sl.fillRGB[0] = r; sl.fillRGB[1] = g; sl.fillRGB[2] = b;
	}
	pd->Modified();
	symbolSetPipeline(s, sl, pd, sl.solid3D);
	symbolRescaleCB(nullptr, 0, s, nullptr);
	return true;
}

// Stamp N glyphs of one GMT symbol code at N (x,y,z) points (TRUE coords). Screen-constant size:
// x is pre-baked with xfac so the glyph is NOT x-stretched; the actor carries only the z scale so
// symbols ride VE. The per-frame observer (installed once) keeps `sizePx` literal at any zoom.
// `sizeScale` (or null) = per-point size FACTOR relative to sizePx, and `ptRGB` (or null) = per-point
// fill colour, 3 doubles 0..1 per point. They are what makes a "scaled symbols" import ONE layer with
// ONE Scene Objects handle instead of one layer per row: the size rides vtkGlyph3D's scale-by-scalar
// (the per-frame observer keeps driving ScaleFactor, so the layer is still screen-constant, each glyph
// just carries its own factor) and the colour rides a point-data array the glyph copies to its output,
// which the mapper reads by name — a separate array, so the two never fight over the active scalars.
static int addSymbols(Scene *s, const double *xyz, int npts, const std::string &sym,
                      double sizePx, int filled,
                      double fr, double fg, double fb,
                      double er, double eg, double eb, double edgeWidth,
                      const std::string &name, const char *info = nullptr, bool oneShot = false,
                      const double *sizeScale = nullptr, const double *ptRGB = nullptr,
                      const double *vec) {
	if (!s || !xyz || npts <= 0) return 0;

	vtkNew<vtkPoints> pts; pts->SetDataTypeToDouble(); pts->Allocate(npts);
	for (int i = 0; i < npts; ++i)
		pts->InsertNextPoint(xyz[3*i] * s->xfac, xyz[3*i+1], xyz[3*i+2]);   // x baked, z raw
	vtkSmartPointer<vtkPolyData> in = vtkSmartPointer<vtkPolyData>::New();
	in->SetPoints(pts);
	if (sizeScale) {                                   // ACTIVE scalars: vtkGlyph3D scales by these
		vtkNew<vtkFloatArray> sc; sc->SetName("symScale"); sc->SetNumberOfComponents(1);
		sc->SetNumberOfTuples(npts);
		for (int i = 0; i < npts; ++i) sc->SetValue(i, (float)(sizeScale[i] > 0.0 ? sizeScale[i] : 1.0));
		in->GetPointData()->SetScalars(sc);
	}
	if (ptRGB) {                                       // NAMED array: the mapper colours by this one
		vtkNew<vtkUnsignedCharArray> cc; cc->SetName("symRGB"); cc->SetNumberOfComponents(3);
		cc->SetNumberOfTuples(npts);
		auto to255 = [](double c) { return (unsigned char)(c < 0 ? 0 : c > 1 ? 255 : c * 255.0 + 0.5); };
		for (int i = 0; i < npts; ++i) {
			unsigned char t[3] = { to255(ptRGB[3*i]), to255(ptRGB[3*i+1]), to255(ptRGB[3*i+2]) };
			cc->SetTypedTuple(i, t);
		}
		in->GetPointData()->AddArray(cc);
	}
	if (vec) {                                         // NAMED array: an arrow layer's directions
		// (east, north) per point, drawn as (u, v, 0) on a map; symbolApplyZ turns them onto the
		// sphere's tangent plane on the globe, from `uvOrig` below.
		vtkNew<vtkDoubleArray> va; va->SetName("symVec"); va->SetNumberOfComponents(3);
		va->SetNumberOfTuples(npts);
		for (int i = 0; i < npts; ++i) { double w[3] = { vec[2*i], vec[2*i+1], 0.0 }; va->SetTuple(i, w); }
		in->GetPointData()->AddArray(va);
	}

	vtkSmartPointer<vtkActor> a = vtkSmartPointer<vtkActor>::New();
	s->ren->AddActor(a);
	SymbolLayer sl;
	if (vec) sl.uvOrig.assign(vec, vec + (size_t)npts * 2);
	sl.actor = a;
	sl.sizePx = (sizePx > 0.0 ? sizePx : 8.0);
	sl.sym = sym;
	sl.wantSolid = (sym == "o" || sym == "u" || sym == "sat" || sym == "arrow");   // sphere / cube / spacecraft / arrow: a true volume — in 3-D
	sl.wantFilled = filled;
	sl.fillRGB[0] = fr; sl.fillRGB[1] = fg; sl.fillRGB[2] = fb;
	sl.edgeRGB[0] = er; sl.edgeRGB[1] = eg; sl.edgeRGB[2] = eb;
	sl.edgeWidth = edgeWidth;
	// Build the render pipeline from the ONE builder. `solid` is decided by the VIEW MODE, not by the
	// caller: a window already in flat 2-D (every base map) must get the flat counterpart right away,
	// exactly as symbolApplyZ lands the layer flattened rather than waiting for a toggle.
	symbolSetPipeline(s, sl, in, sl.wantSolid && !(s && s->flat2d));
	a->SetScale(1.0, 1.0, symbolZScale(s, sl.veOwner));            // ride VE, flat in 2-D; x already baked
	sl.oneShot = oneShot;                // Symbols draw tool: exactly one point, whole-layer drag applies
	// Remember WHERE each point was PLOTTED, so any view mode can put it back without ever touching the
	// glyph's colour, lighting or size (symbolApplyZ). zOrig is the plotted depth (flat-2D writes 0 and
	// 3-D writes this back); xyOrig is the plotted lon/lat, which the GLOBE mode needs because there the
	// position is not the flat one at all — it is that lon/lat mapped onto the sphere.
	sl.zOrig.resize(npts);
	sl.xyOrig.resize((size_t)npts * 2);
	for (int i = 0; i < npts; ++i) {
		sl.zOrig[(size_t)i] = xyz[3*i+2];
		sl.xyOrig[(size_t)i*2    ] = xyz[3*i];        // TRUE lon (x is baked with xfac in the points)
		sl.xyOrig[(size_t)i*2 + 1] = xyz[3*i+1];
	}
	sl.stack = s->vecSeq++;              // new layer lands on top of the whole vector pile
	sl.name = name.empty() ? ("Symbols " + std::to_string((int)s->symbols.size() + 1) + " (" + sym + ")")
	                       : name;
	// Per-point hover info (optional): one record per point, records joined by RS ('\x1e'), each
	// record a ready-to-show multi-line block. Only adopt it when it aligns 1:1 with the points.
	if (info && info[0]) {
		std::vector<std::string> recs;
		const std::string packed(info);
		size_t a = 0;
		while (a <= packed.size()) {
			size_t b = packed.find('\x1e', a);
			if (b == std::string::npos) { recs.push_back(packed.substr(a)); break; }
			recs.push_back(packed.substr(a, b - a));
			a = b + 1;
		}
		if ((int)recs.size() == npts)
			sl.info = std::move(recs);
	}
	sl.veOwner = activeOwnerTag(s);
	s->symbols.push_back(sl);
	// Z scale + the shading that goes with it, from the ONE place that decides both (symbolApplyZ,
	// 10_geometry.cpp). Done here as well as in applyVE because a layer created while the window is
	// ALREADY flat-2D (every base map) must land flattened and unlit right away — otherwise its
	// hypocentres hang off the picture, and a squashed lit sphere draws black.
	symbolApplyZ(s, s->symbols.back());
	applyVectorStacking(s);                // normalize ranks + set this layer's draw-order offset

	if (!s->symSizeCmd) {                  // install the per-frame rescaler once per scene
		vtkSmartPointer<vtkCallbackCommand> cmd = vtkSmartPointer<vtkCallbackCommand>::New();
		cmd->SetCallback(symbolRescaleCB);
		cmd->SetClientData(s);
		s->ren->AddObserver(vtkCommand::StartEvent, cmd);
		s->symSizeCmd = cmd;
	}
	symbolRescaleCB(nullptr, 0, s, nullptr);           // prime size for the first frame

	rebuildSceneObjects(s);
	// A stale clip range (computed before this actor existed) can cut it out of the rendered image
	// even though it's on-screen — sceneSetFlat2D always resets this on a 2D<->3D transition, which
	// is why a round-trip toggle "fixes" newly-added symbols that would otherwise clip; do it here
	// too so a fresh layer never depends on a later, unrelated mode toggle to become visible.
	if (s->ren) s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow())
		s->widget->renderWindow()->Render();
	return 1;
}

// Index of the symbol layer whose actor==a, or -1 (mirrors polyIndexOfActor's "never cache" style —
// callers re-find by pointer since s->symbols can shift under an unrelated erase elsewhere).
static int symbolLayerIndexOfActor(Scene *s, vtkActor *a) {
	for (int i = 0; i < (int)s->symbols.size(); ++i) if (s->symbols[i].actor.Get() == a) return i;
	return -1;
}

// THE save of a symbol layer, the twin of lineSavePoints (55_lineprops.cpp) for point datasets:
// its DATA table when it carries one (a catalog's lon/lat/depth/mag/date, header line included),
// else the plotted coordinates. One function, called by the data table's "Save…" button and by the
// layer's own "Save data…" menu entry — never two paths that could write different files.
// The layer's data AS TEXT — its own table when it carries one, else the plotted coordinates. The
// ONE builder behind both the file this save writes and the layer's "Copy to Clipboard", so the two
// can never emit different numbers (same rule `lineTableText` follows for lines, 55_lineprops.cpp).
static QString symbolDataText(Scene *s, SymbolLayer &sl) {
	QString txt;
	vtkPolyData *pd = symInputPD(sl);
	if (!s || !pd || !pd->GetPoints()) return txt;
	const int n = (int)pd->GetPoints()->GetNumberOfPoints();
	if (n == 0) return txt;
	QTextStream out(&txt);
	const bool haveData = (!sl.dataHdr.empty() && (int)sl.dataRows.size() == n);
	const double xfacInv = (s->xfac != 0.0) ? 1.0 / s->xfac : 1.0;
	if (haveData) {
		out << '#';
		for (size_t c = 0; c < sl.dataHdr.size(); ++c) out << (c ? "\t" : "") << QString::fromStdString(sl.dataHdr[c]);
		out << '\n';
		for (const auto &r : sl.dataRows) {
			for (size_t c = 0; c < r.size(); ++c) out << (c ? "\t" : "") << QString::fromStdString(r[c]);
			out << '\n';
		}
	}
	else {
		out << "#X\tY\tZ\n";
		for (int k = 0; k < n; ++k) {
			double p[3];  pd->GetPoints()->GetPoint(k, p);
			out << QString::number(p[0] * xfacInv, 'g', 10) << '\t'
			    << QString::number(p[1], 'g', 10) << '\t'
			    << QString::number(sl.zOrig.size() == (size_t)n ? sl.zOrig[(size_t)k] : p[2], 'g', 10) << '\n';
		}
	}
	return txt;
}

static void symbolSaveData(Scene *s, SymbolLayer &sl) {
	if (!s) return;
	vtkPolyData *pd = symInputPD(sl);
	if (!pd || !pd->GetPoints()) return;
	const int n = (int)pd->GetPoints()->GetNumberOfPoints();
	if (n == 0) return;
	QString defName = QString::fromStdString(sl.name.empty() ? "symbols" : sl.name).simplified();
	defName.replace(QRegularExpression("[^A-Za-z0-9._-]+"), "_");
	QString fn = QFileDialog::getSaveFileName(s->win, "Save data", prefStartDir(defName + ".dat"),
	                                          "Data files (*.dat *.txt);;All files (*)");
	if (fn.isEmpty()) return;
	rememberStartDir(fn);
	QFile f(fn);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
		QMessageBox::warning(s->win, "Save", "Could not write " + fn);
		return;
	}
	QTextStream out(&f);
	out << symbolDataText(s, sl);
	f.close();
}

// Floating data viewer for a symbol layer: a non-modal window with a table of its point(s) in TRUE
// coords (X un-baked out of xfac). Mirrors showLineDataTable's look/role (55_lineprops.cpp) — same
// #/X/Y[/Z] columns, same floating/non-modal/WA_DeleteOnClose window. Editable for every layer (a
// symbol has no "drawn-tool-only" restriction the way LK_Polygon editing does): a committed cell
// rewrites the point directly in the glyph's input vtkPoints and re-renders. Re-finds the layer by
// actor pointer on every edit (never caches the index — `act` is the stable identity, matching
// polyIndexOfActor's convention) so a layer deleted while the table is open just no-ops instead of
// writing into freed/reused memory.
static void showSymbolDataTable(Scene *s, vtkActor *act, const QString &name) {
	const int si0 = symbolLayerIndexOfActor(s, act);
	if (si0 < 0) return;
	vtkPolyData *pd0 = symInputPD(s->symbols[si0]);
	if (!pd0 || !pd0->GetPoints()) return;
	const int nrows = (int)pd0->GetPoints()->GetNumberOfPoints();
	if (nrows == 0) return;
	const double xfacInv = (s->xfac != 0.0) ? 1.0 / s->xfac : 1.0;

	// THE LAYER'S DATA when it carries some — a catalog's own lon/lat/depth/mag/date, exactly the
	// columns whoever plotted it handed over (gmtvtk_symbol_set_table_h) — else the plotted point
	// coordinates, which for a hand-placed symbol IS its data and stays editable. What never appears
	// is a GRAPHICAL property (the on-screen symbol size): that is how the data is drawn, not data.
	SymbolLayer &sl0 = s->symbols[si0];
	const bool haveData = (!sl0.dataHdr.empty() && (int)sl0.dataRows.size() == nrows);
	const int ncoord = s->flat2d ? 2 : 3;
	QStringList hdr; hdr << "#";
	if (haveData) for (const auto &h : sl0.dataHdr) hdr << QString::fromStdString(h);
	else        { hdr << "X" << "Y";  if (!s->flat2d) hdr << "Z"; }
	// THE shared table dialog (buildDataTableDialog, 55_lineprops.cpp) — the same one the per-line
	// "Show data table…", the X,Y tool's "Show in Data Table" and gmtvtk_set_table pop, Save button
	// and all. A symbol layer had its own hand-built dialog here, which is exactly the second
	// implementation SACRED_LAW forbids: it drifted feature-short (no Save at all).
	// A catalog's table is read-only, hence read while it is painted: its rows are owned by the cell
	// reader, never looked up through s->symbols[si0], which a removed layer would leave dangling.
	// The coordinate table is editable, hence built whole right here, so it may read the layer live.
	auto rows = haveData ? std::make_shared<const std::vector<std::vector<std::string>>>(sl0.dataRows) : nullptr;
	QTableWidget *tbl = qobject_cast<QTableWidget*>(buildDataTableDialog(
		name.isEmpty() ? QString("Symbol data") : (name + " — data"), nrows, hdr,
		[s, si0, rows, xfacInv](int row, int col) {
			if (rows) {
				const auto &r = (*rows)[(size_t)row];
				return col < (int)r.size() ? QString::fromStdString(r[(size_t)col]) : QString();
			}
			vtkPolyData *pd = symInputPD(s->symbols[(size_t)si0]);
			double p[3];  pd->GetPoints()->GetPoint(row, p);
			return QString::number(col == 0 ? p[0] * xfacInv : p[col], 'g', 10);
		},
		/*editable=*/!haveData,                   // a catalog is a record, not a form
		[s, si0]() { symbolSaveData(s, s->symbols[(size_t)si0]); }, false, s->win));
	if (!tbl) return;                             // read-only catalog: nothing to write back

	std::shared_ptr<bool> guard = std::make_shared<bool>(false);
	QObject::connect(tbl, &QTableWidget::cellChanged, tbl, [s, tbl, act, guard](int row, int col) {
		if (*guard || col < 1 || col > 3) return;             // ignore the "#" column / our own edits
		const int si = symbolLayerIndexOfActor(s, act);
		if (si < 0) return;                                   // layer was deleted -> nothing to write
		if (!s->symbols[si].dataHdr.empty()) return;          // showing the layer's DATA: the columns are
		                                                       // its record, not the point's coordinates
		vtkPolyData *pd = symInputPD(s->symbols[si]);
		if (!pd || !pd->GetPoints() || row < 0 || row >= (int)pd->GetPoints()->GetNumberOfPoints()) return;
		bool ok = false;
		const double val = tbl->item(row, col)->text().toDouble(&ok);
		double p[3]; pd->GetPoints()->GetPoint(row, p);
		*guard = true;
		if (!ok) {                                            // bad number -> restore the old cell text
			const double old = (col == 1) ? p[0] * (s->xfac != 0.0 ? 1.0 / s->xfac : 1.0) : p[col - 1];
			tbl->item(row, col)->setText(QString::number(old, 'g', 10));
			*guard = false;
			return;
		}
		if (col == 1) p[0] = val * s->xfac;                   // X: re-bake xfac, matches addSymbols
		else          p[col - 1] = val;                       // Y / Z
		pd->GetPoints()->SetPoint(row, p);
		pd->GetPoints()->Modified();
		pd->Modified();
		*guard = false;
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	});
}

// Font/colour/visibility properties for a grouped (billboard) text label, right-clicked directly.
// `clickedIdx` is the SPECIFIC label under the cursor (index into s->texts) — its CURRENT values
// seed the dialog, and a scope choice ("This label only" / "All labels in this group") decides
// whether a change lands on just that one label or every label sharing its `groupName` (e.g. every
// Cities star name). Same live-edit idea as mecaGroupPropsDialog's date-font controls (font
// family/size/colour/bold/italic), but standalone: no compression/dilatation/rim colours
// (meca-specific), no g_juliaMecaProps replot round-trip — these labels are already plotted, so
// every control just re-`textApplyProps`-s the target label(s) directly and re-renders.
static void batchTextLabelsDialog(Scene *s, const std::string &groupName, int clickedIdx, const QPoint &gp) {
	std::vector<TextLabel*> labels;
	for (auto &tl : s->texts) if (tl.groupName == groupName) labels.push_back(&tl);
	if (labels.empty()) return;
	const bool hasClicked = clickedIdx >= 0 && clickedIdx < (int)s->texts.size()
	                      && s->texts[clickedIdx].groupName == groupName;
	TextLabel &first = hasClicked ? s->texts[clickedIdx] : *labels.front();

	QDialog *dlg = new QDialog(s->widget);
	dlg->setAttribute(Qt::WA_DeleteOnClose);
	dlg->setWindowTitle(QString::fromStdString(groupName) + " — text label properties");
	QVBoxLayout *lay = new QVBoxLayout(dlg);

	// Scope choice only makes sense when there's more than one label in the group AND we actually
	// know which specific one was clicked (a right-click straight on the star, rather than through
	// some other path with no particular label in mind, has no "this one" to offer).
	const bool offerScope = hasClicked && labels.size() > 1;
	QRadioButton *scopeOne = offerScope ? new QRadioButton("This label only", dlg) : nullptr;
	QRadioButton *scopeAll = offerScope ? new QRadioButton("All labels in this group", dlg) : nullptr;
	if (offerScope) {
		scopeOne->setChecked(true);
		lay->addWidget(scopeOne);
		lay->addWidget(scopeAll);
	}

	QCheckBox *visChk = new QCheckBox("Show name", dlg);
	visChk->setChecked(first.actor && first.actor->GetVisibility() != 0);
	lay->addWidget(visChk);

	QWidget *fontRow = new QWidget(dlg);
	QHBoxLayout *hf = new QHBoxLayout(fontRow);
	hf->setContentsMargins(0, 0, 0, 0);
	hf->addWidget(new QLabel("Font:", fontRow));
	QComboBox *fontCombo = new QComboBox(fontRow);
	fontCombo->addItems({ "Arial", "Courier", "Times" });   // textApplyProps' supported font families
	fontCombo->setCurrentText(QString::fromStdString(first.font));
	hf->addWidget(fontCombo);
	QSpinBox *sizeSpin = new QSpinBox(fontRow);
	sizeSpin->setRange(4, 300); sizeSpin->setValue(first.size);
	hf->addWidget(sizeSpin);
	QCheckBox *boldChk = new QCheckBox("Bold", fontRow);     boldChk->setChecked(first.bold);
	QCheckBox *italChk = new QCheckBox("Italic", fontRow);   italChk->setChecked(first.italic);
	hf->addWidget(boldChk);
	hf->addWidget(italChk);
	QPushButton *colorBtn = new QPushButton(fontRow);
	colorBtn->setFixedWidth(60);
	auto paintColor = [colorBtn](double r, double g, double b) {
		colorBtn->setProperty("r", r); colorBtn->setProperty("g", g); colorBtn->setProperty("b", b);
		colorBtn->setStyleSheet(QString("background-color: %1;").arg(QColor::fromRgbF(r, g, b).name()));
	};
	paintColor(first.color[0], first.color[1], first.color[2]);
	auto commit = std::make_shared<std::function<void()>>();
	QObject::connect(colorBtn, &QPushButton::clicked, [colorBtn, paintColor, commit, dlg]() {
		QColor init = QColor::fromRgbF(colorBtn->property("r").toDouble(), colorBtn->property("g").toDouble(), colorBtn->property("b").toDouble());
		QColor picked = QColorDialog::getColor(init, dlg, "Choose text colour");
		if (picked.isValid()) { paintColor(picked.redF(), picked.greenF(), picked.blueF()); if (*commit) (*commit)(); }
	});
	hf->addWidget(colorBtn);
	lay->addWidget(fontRow);

	QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
	QObject::connect(bb, &QDialogButtonBox::rejected, dlg, &QDialog::close);
	lay->addWidget(bb);

	*commit = [=]() {
		const bool vis = visChk->isChecked();
		const std::string font = fontCombo->currentText().toStdString();
		const int size = sizeSpin->value();
		const bool bold = boldChk->isChecked(), italic = italChk->isChecked();
		double c[3] = { colorBtn->property("r").toDouble(), colorBtn->property("g").toDouble(), colorBtn->property("b").toDouble() };
		auto apply = [&](TextLabel &tl) {
			tl.font = font; tl.size = size; tl.bold = bold; tl.italic = italic;
			tl.color[0] = c[0]; tl.color[1] = c[1]; tl.color[2] = c[2];
			textApplyProps(s, tl);
			if (tl.actor) tl.actor->SetVisibility(vis ? 1 : 0);
		};
		if (offerScope && scopeOne->isChecked()) {
			if (clickedIdx >= 0 && clickedIdx < (int)s->texts.size()) apply(s->texts[clickedIdx]);
		} else {
			for (auto &tl : s->texts) if (tl.groupName == groupName) apply(tl);
		}
		if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
	};
	if (offerScope) {
		QObject::connect(scopeOne, &QRadioButton::toggled, dlg, [commit](bool){ (*commit)(); });
		QObject::connect(scopeAll, &QRadioButton::toggled, dlg, [commit](bool){ (*commit)(); });
	}
	QObject::connect(visChk,    &QCheckBox::toggled,          dlg, [commit](bool){ (*commit)(); });
	QObject::connect(fontCombo, &QComboBox::currentTextChanged, dlg, [commit](const QString&){ (*commit)(); });
	QObject::connect(sizeSpin,  QOverload<int>::of(&QSpinBox::valueChanged), dlg, [commit](int){ (*commit)(); });
	QObject::connect(boldChk,   &QCheckBox::toggled,          dlg, [commit](bool){ (*commit)(); });
	QObject::connect(italChk,   &QCheckBox::toggled,          dlg, [commit](bool){ (*commit)(); });
	dlg->move(gp);
	dlg->show();
}

// THE removal of a symbol layer: drop its actor from both renderers (it may be parked on the
// depth-cleared overlay layer, see applyStacking), erase the layer, renormalize the vector pile and
// rebuild the Scene Objects panel. One function, so the properties menu's Remove and any other
// caller (a test, a future "clear all overlays") take exactly the same steps.
static bool symbolRemoveLayer(Scene *s, vtkActor *act) {
	if (!s || !act) return false;
	bool hit = false;
	for (size_t i = 0; i < s->symbols.size(); ++i) if (s->symbols[i].actor.Get() == act) {
		if (s->ren)     s->ren->RemoveActor(act);
		if (s->axesRen) s->axesRen->RemoveActor(act);   // may have been parked on the overlay layer
		s->symbols.erase(s->symbols.begin() + i);
		hit = true;
		break;
	}
	if (!hit) return false;
	applyVectorStacking(s);            // renormalize ranks after the removed slot
	rebuildSceneObjects(s);
	return true;
}

// Right-click / left-click properties for a symbol layer row: change shape, fill + edge colour,
// on-screen size and edge width, or delete the layer. Edits the SymbolLayer + its actor/glyph in
// place (no re-upload of points); size goes through the per-frame rescaler so it stays literal px.
static void symbolLayerMenu(Scene *s, vtkActor *act, const QPoint &gp) {
	SymbolLayer *sl = nullptr;
	for (auto &x : s->symbols) if (x.actor.Get() == act) { sl = &x; break; }
	if (!sl) return;
	auto reRender = [&] { if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render(); };

	// WHICH symbol of the layer was clicked, or -1 when the menu came from the Scene Objects row (no
	// symbol under a cursor there). A scaled layer's symbols have DIFFERENT sizes, so anything that
	// reports or edits "the size" has to mean the one the user actually clicked.
	int clickedPt = -1;
	if (s->widget && s->widget->renderWindow()) {
		const QPoint lp = s->widget->mapFromGlobal(gp);
		const double r  = s->widget->devicePixelRatioF();
		const int    H  = s->widget->renderWindow()->GetSize()[1];
		int li = -1, pi = -1;
		if (pickSymbolPointAt(s, int(lp.x() * r), int(H - lp.y() * r), li, pi) &&
		    li >= 0 && li < (int)s->symbols.size() && s->symbols[li].actor.Get() == act)
			clickedPt = pi;
	}

	// Keep a cell-coloured glyph (a star: filled polys + outline lines) in sync with the layer's
	// current fill (actor Color) and edge (actor EdgeColor) colours, by repainting its per-cell
	// direct scalars. For a plain source (no outline lines) it restores ordinary actor colouring +
	// EdgeVisibility. Call after any shape / fill / edge change so those menu edits keep working.
	auto applyCellColours = [&] {
		if (!sl->glyph) return;                    // solid3D: plain lit actor colour, no per-cell scalars
		vtkPolyData *src = vtkPolyData::SafeDownCast(sl->glyph->GetSource());
		vtkPolyDataMapper *mp = vtkPolyDataMapper::SafeDownCast(sl->actor->GetMapper());
		if (!src || !mp) return;
		const vtkIdType nL = src->GetNumberOfLines(), nP = src->GetNumberOfPolys();
		if (nL > 0 && nP > 0) {                       // cell-coloured (star)
			auto to255 = [](double c) { return (unsigned char)(c < 0 ? 0 : c > 1 ? 255 : c * 255.0 + 0.5); };
			double *fc = sl->actor->GetProperty()->GetColor();
			double *ec = sl->actor->GetProperty()->GetEdgeColor();
			unsigned char cf[3] = { to255(fc[0]), to255(fc[1]), to255(fc[2]) };
			unsigned char ce[3] = { to255(ec[0]), to255(ec[1]), to255(ec[2]) };
			vtkNew<vtkUnsignedCharArray> arr; arr->SetNumberOfComponents(3); arr->SetNumberOfTuples(nL + nP);
			vtkIdType t = 0;                          // vtkPolyData cell order: Verts, Lines, Polys
			for (vtkIdType i = 0; i < nL; ++i, ++t) arr->SetTypedTuple(t, sl->filled ? ce : cf);
			for (vtkIdType i = 0; i < nP; ++i, ++t) arr->SetTypedTuple(t, cf);
			src->GetCellData()->SetScalars(arr);
			mp->ScalarVisibilityOn(); mp->SetScalarModeToUseCellData(); mp->SetColorModeToDirectScalars();
			sl->actor->GetProperty()->SetEdgeVisibility(0);
		} else {                                      // plain glyph: ordinary actor colouring
			src->GetCellData()->SetScalars(nullptr);
			mp->ScalarVisibilityOff();
			sl->actor->GetProperty()->SetEdgeVisibility(
				sl->filled && sl->actor->GetProperty()->GetLineWidth() > 0 ? 1 : 0);
		}
		src->Modified(); sl->glyph->Modified();
	};

	QMenu m(s->widget);
	// A SPACECRAFT gets its GROUND COVERAGE at the top of the menu: the strip of Earth its instrument
	// sees along the track that is plotted, painted grey and half transparent. It is a CHECKABLE
	// entry, and the tick is read off the scene itself (are the polygons here?) rather than off a
	// flag someone has to keep true — so the same click that paints it takes it away again, and a
	// band removed from Scene Objects leaves the entry unticked, as it should.
	// "This is a satellite" is the master row it was declared under (gmtvtk_set_group_master_h,
	// satellite.jl) — the same key the tree groups its track and its body by, never a name match.
	QAction *covA = nullptr;
	std::string covGrp;
	{
		auto gm = s->groupMaster.find(sl->name);
		if (gm != s->groupMaster.end() && gm->second == "Satellites" && g_juliaSatellite) {
			covGrp = sl->name + " swath";          // ONE convention, mirrored at _sat_cover_group()
			bool on = false;
			for (const auto &pg : s->polys) if (pg.groupName == covGrp) { on = true; break; }
			covA = m.addAction("Ground coverage (swath)");
			covA->setCheckable(true);
			covA->setChecked(on);
			covA->setToolTip("Paint the strip of ground this satellite's instrument covers along its track");
			m.addSeparator();
		}
	}
	// Tide-station layers get two download entries at the TOP of the menu. They hand the star under
	// the cursor (reuse the hover picker to grab its Name/Code/Country block) to Julia, which opens
	// the Mareg download window in the requested mode. Only shown when a tides callback is registered.
	QAction *dl2 = nullptr; QAction *dlCal = nullptr; std::string station;
	if (sl->name == "Tide Stations" && g_juliaTides && s->widget && s->widget->renderWindow()) {
		const QPoint lp = s->widget->mapFromGlobal(gp);
		const double r  = s->widget->devicePixelRatioF();
		const int    H  = s->widget->renderWindow()->GetSize()[1];
		pickSymbolInfoAt(s, int(lp.x() * r), int(H - lp.y() * r), station);
		dl2   = m.addAction("Download Mareg (2 days)");
		dlCal = m.addAction("Download Mareg (Calendar)");
		m.addSeparator();
	}
	// Tide-prediction (xtide.mat harmonic model) triangles get two entries at the top, same
	// reuse-the-hover-picker trick as the download entries above (the hover text IS the exact
	// station name, no further parsing needed -- see _tidestations_data). "(now)" = the existing
	// 7-day-centred-on-now window with the Next High/Low + "Now" cross. "(calendar)" lets the user
	// pick an arbitrary [start,end] (unlike the mareg download's calendar dialog, NOT capped at
	// "now" -- this is a harmonic MODEL, past and future predictions are equally valid).
	QAction *plotTidesNowA = nullptr; QAction *plotTidesCalA = nullptr; std::string tideStation;
	if (sl->name == "Tide Prediction Stations" && g_juliaTideModel && s->widget && s->widget->renderWindow()) {
		const QPoint lp = s->widget->mapFromGlobal(gp);
		const double r  = s->widget->devicePixelRatioF();
		const int    H  = s->widget->renderWindow()->GetSize()[1];
		pickSymbolInfoAt(s, int(lp.x() * r), int(H - lp.y() * r), tideStation);
		plotTidesNowA = m.addAction("Plot tides (now)");
		plotTidesCalA = m.addAction("Plot tides (calendar)");
		m.addSeparator();
	}
	// A window holding a 3-D CUBE (a netCDF cube, a band stack, a time series of grids): the series of
	// the cube THROUGH this symbol — every layer interpolated at its location (GMT's grdinterpolate -S,
	// on the Julia side), shown in the X,Y plot tool. Mirone's "3D interpolation". The clicked symbol,
	// or every symbol of the layer when the menu came from its Scene Objects row.
	QAction *tblA  = m.addAction("Show data table…");     // THE shared table dialog (Save button included)
	QAction *saveA = m.addAction("Save data…");           // …and the same save that button calls
	QAction *interp3A = nullptr;                          // right after "Save data…" (user's order)
	{
		bool hasCube = s->cubeNLayers > 1;
		for (const auto &ex : s->extras) if (ex.cubeLayers > 1) { hasCube = true; break; }
		if (hasCube && g_juliaEval) {
			interp3A = m.addAction("3D interpolation");
			interp3A->setToolTip("The cube's value at this symbol in every layer, as a series in the X,Y plot tool");
		}
	}
	QAction *clipA = m.addAction("Copy to Clipboard");    // the same text, to the clipboard (symbolDataText)
	// Any linked name labels (Cities' city names) get their OWN properties menu on a right-click of
	// the LABEL itself (70_window.cpp's view dispatch -> batchTextLabelsDialog) — never nested in
	// here. This menu stays symbol-only: shape/colour/size/stacking/remove.
	m.addSeparator();
	QMenu *tm = m.addMenu("Symbol");
	static const std::pair<const char*, const char*> KINDS[] = {
		{"Circle","c"}, {"Square","s"}, {"Triangle","t"}, {"Inverted triangle","i"},
		{"Diamond","d"}, {"Hexagon","h"}, {"Pentagon","n"}, {"Octagon","g"},
		{"Star","a"}, {"Cross","x"}, {"Plus","+"}, {"Dash","-"}, {"Vertical dash","y"}, {"Point","p"} };
	// A WORLD-SIZED layer is a BODY standing in the scene (a spacecraft), not a marker drawn on the
	// map: it is measured in world units and grows with zoom, so "make it a dash" is not a shape it can
	// take. Its list is the 3-D solids only, plus the door to an external model. Every other layer
	// keeps the flat catalogue exactly as it was.
	static const std::pair<const char*, const char*> SOLIDS[] = {
		{"Sphere","o"}, {"Cube","u"}, {"Spacecraft","sat"} };
	const bool bodyLayer = (sl->worldSize > 0.0);
	std::vector<QAction*> kindActs;
	QAction *loadModelA = nullptr;
	if (bodyLayer) {
		for (const auto &k : SOLIDS) {
			QAction *a = tm->addAction(k.first);
			a->setCheckable(true);
			a->setChecked(!sl->customGlyph && sl->sym == k.second);
			kindActs.push_back(a);
		}
		tm->addSeparator();
		loadModelA = tm->addAction(sl->customGlyph
			? QString("Loaded model: %1 — load another…")
			  .arg(QFileInfo(QString::fromStdString(sl->customGlyphPath)).fileName())
			: QString("Load 3-D model…"));
		loadModelA->setCheckable(true);
		loadModelA->setChecked(sl->customGlyph != nullptr);
	}
	else {
		for (const auto &k : KINDS) {
			QAction *a = tm->addAction(k.first); a->setCheckable(true); a->setChecked(sl->sym == k.second);
			kindActs.push_back(a);
		}
	}
	// An ARROW layer (a vector field) is not a marker: its shape is the arrow, its size is a length in
	// the map's units and its colour is either the magnitude through a colormap or one flat colour.
	// So it gets exactly those three properties, and none of the marker ones (shape, px size, edge).
	const bool arrowLayer = !sl->uvOrig.empty();
	if (arrowLayer) tm->menuAction()->setVisible(false);
	QMenu *propM = m.addMenu(arrowLayer ? "Arrow properties" : "Symb properties");
	QAction *fillA = propM->addAction(arrowLayer ? "Single colour…" : "Fill colour…");
	QAction *edgeA = propM->addAction("Edge colour…");
	QAction *sizeA = propM->addAction("Size (px)…");
	QAction *sizePtA = propM->addAction("Size (points)…");
	QAction *ewA   = propM->addAction("Edge width (px)…");
	QAction *arrCmapA = nullptr, *arrLenA = nullptr, *arrHeadA = nullptr;
	if (arrowLayer) {
		for (QAction *a : { edgeA, sizeA, sizePtA, ewA }) a->setVisible(false);
		arrCmapA = propM->addAction("Colour by magnitude…");
		arrLenA  = propM->addAction("Arrow length…");
		arrHeadA = propM->addAction("Heads and shape…");     // THE arrow dialog: GMT's vector attributes
	}
	m.addSeparator();
	// Draw-order stacking in the SHARED vector pile (overlays + symbols + polygons): controls who
	// draws on top where vector elements overlap; they stay on the relief (no z lift). Enabled once
	// there are 2+ vector elements of ANY type to order against.
	QMenu *stackMenu = m.addMenu("Stack order");
	QAction *topA = stackMenu->addAction("Place on top");
	QAction *botA = stackMenu->addAction("Place at bottom");
	QAction *upA  = stackMenu->addAction("Bring forward");
	QAction *dnA  = stackMenu->addAction("Send backward");
	const size_t nVec = s->overlays.size() + s->symbols.size() + s->polys.size();
	stackMenu->setEnabled(nVec > 1);
	for (QAction *a : { topA, botA, upA, dnA }) a->setEnabled(nVec > 1);
	m.addSeparator();
	QAction *delA  = m.addAction("Remove");
	QAction *ch = m.exec(gp);
	if (!ch) return;

	if (covA && ch == covA) {
		// OFF is local: the polygons are here, tagged, and the shared group deleter takes them —
		// asking Julia to delete what this side is holding would be a second removal path.
		for (const auto &pg : s->polys) if (pg.groupName == covGrp) {
			sceneDeleteGroup(s, { GroupChild(GroupChild::Polygons, covGrp) });
			return;
		}
		// ON: the band is geodesy on the plotted track, which lives on the Julia side with the track.
		// `sl` does not survive the call (the callback rebuilds the scene), so the name is copied out.
		const std::string nm = sl->name;
		// NO DEAD TIME (SACRED_LAW.md): walking a whole pass out to both swath edges blocks this
		// thread, and a menu that vanishes onto a frozen window reads as a crash.
		auto askJulia = [&](const QString &extra) -> QString {
			std::vector<char> buf(1 << 16);
			buf[0] = '\0';
			const QString kv = QString("what=coverage\nname=%1\n").arg(QString::fromStdString(nm)) + extra;
			showBusyDialog("Computing ground coverage…");
			const int ok = g_juliaSatellite(s, kv.toUtf8().constData(), buf.data(), (int)buf.size());
			closeBusyDialog();
			const QString ans = QString::fromUtf8(buf.data());
			if (!ok) {
				QMessageBox::warning(s->widget, "Ground coverage",
					ans.isEmpty() ? QString("The Julia side failed and said nothing about why.") : ans);
				return QString();
			}
			return ans;
		};
		QString ans = askJulia(QString());
		// A mission whose published swath this app does not carry is ASKED for, never guessed: a
		// swath is an instrument's own number, and an invented one would draw a lie on the map.
		if (ans == "NEEDWIDTH") {
			bool okIn = false;
			const double w = QInputDialog::getDouble(s->widget, "Ground coverage",
				QString("No published swath is known for \"%1\".\nSwath width (km):")
					.arg(QString::fromStdString(nm)),
				200.0, 0.1, 6000.0, 1, &okIn);
			if (!okIn) return;
			ans = askJulia(QString("width=%1\n").arg(w, 0, 'f', 3));
		}
		if (!ans.isEmpty() && s->win) s->win->statusBar()->showMessage(ans, 5000);
		return;
	}
	if (interp3A && ch == interp3A) {
		// The points in DATA coordinates (the world x carries the window's xfac), as "x y;x y;…".
		vtkPolyData *pd = symInputPD(*sl);
		if (!pd || !pd->GetPoints()) return;
		const int n = (int)pd->GetPoints()->GetNumberOfPoints();
		const double xfacInv = (s->xfac != 0.0) ? 1.0 / s->xfac : 1.0;
		std::string pts;
		for (int k = 0; k < n; ++k) {
			if (clickedPt >= 0 && k != clickedPt) continue;
			double p[3];  pd->GetPoints()->GetPoint(k, p);
			char b[80];
			snprintf(b, sizeof b, "%s%.17g %.17g", pts.empty() ? "" : ";", p[0] * xfacInv, p[1]);
			pts += b;
		}
		if (pts.empty()) return;
		std::string nm = sl->name;
		for (char &c : nm) if (c == '"' || c == '\\' || c == '$') c = '_';   // a Julia string literal
		const std::string cmd = "InteractiveGMT._cube_point_series(Ptr{Cvoid}(UInt(" +
		                        std::to_string((unsigned long long)reinterpret_cast<uintptr_t>(s)) + ")), \"" +
		                        pts + "\", \"" + nm + "\")";
		showBusyDialog("Interpolating the cube at the symbol…");
		std::vector<char> buf(1 << 12);
		const int r = g_juliaEval(s, cmd.c_str(), buf.data(), (int)buf.size());
		closeBusyDialog();
		if (r < 0) {
			const QString err = QString::fromUtf8(buf.data(), -r);
			sceneLogError(s, err);
			QMessageBox::warning(s->widget, "3D interpolation", err);
		}
		return;
	}
	if (ch == tblA)  { showSymbolDataTable(s, act, QString::fromStdString(sl->name)); return; }
	if (ch == saveA) { symbolSaveData(s, *sl); return; }
	if (ch == clipA) {
		QApplication::clipboard()->setText(symbolDataText(s, *sl));
		if (s->win) s->win->statusBar()->showMessage("Data copied to clipboard", 4000);
		return;
	}
	if (ch == plotTidesNowA) { g_juliaTideModel(s, "now", tideStation.c_str()); return; }
	if (ch == plotTidesCalA) {
		const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
		QDialog dlg(s->widget);
		dlg.setWindowTitle("Plot tides — date range (UTC)");
		QFormLayout *fl = new QFormLayout(&dlg);
		QDateTimeEdit *eStart = new QDateTimeEdit(nowUtc.addDays(-3), &dlg);
		QDateTimeEdit *eEnd   = new QDateTimeEdit(nowUtc.addDays(4), &dlg);
		for (QDateTimeEdit *e : { eStart, eEnd }) {
			e->setDisplayFormat("yyyy-MM-dd HH:mm");
			e->setCalendarPopup(true);
			e->setTimeSpec(Qt::UTC);
		}
		fl->addRow("Start time:", eStart);
		fl->addRow("End time:",   eEnd);
		QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		fl->addRow(bb);
		QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		// Keep end >= start as either side is edited (clamp toward the moved edge, don't fight the user).
		QObject::connect(eStart, &QDateTimeEdit::dateTimeChanged, &dlg,
		                 [eEnd](const QDateTime &d){ if (eEnd->dateTime() < d) eEnd->setDateTime(d); });
		QObject::connect(eEnd, &QDateTimeEdit::dateTimeChanged, &dlg,
		                 [eStart](const QDateTime &d){ if (eStart->dateTime() > d) eStart->setDateTime(d); });
		if (dlg.exec() != QDialog::Accepted) return;
		const QString req = "calendar/" + eStart->dateTime().toString("yyyy-MM-ddTHH:mm:ss")
		                  + "/"          + eEnd->dateTime().toString("yyyy-MM-ddTHH:mm:ss");
		g_juliaTideModel(s, req.toUtf8().constData(), tideStation.c_str());
		return;
	}
	if (ch == dl2)   { g_juliaTides(s, "2days",    station.c_str()); return; }
	if (ch == dlCal) {
		// Calendar download: pop a small dialog with two calendar-linked date/time editors (start,
		// end). Default = the last 2 days (start = now-2d, end = now), all in UTC to match the IOC
		// feed and the Profile time axis. Both editors are capped at "now" via setMaximumDateTime
		// so no future instant can ever be picked. On OK we hand Julia "calendar/<startISO>/<endISO>"
		// and _on_tides_download turns that into maregrams(starttime, days). No Q_OBJECT/moc needed
		// (no new signals/slots — connect to QDialog::accept and a clamp lambda).
		const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
		QDialog dlg(s->widget);
		dlg.setWindowTitle("Download Mareg — date range (UTC)");
		QFormLayout *fl = new QFormLayout(&dlg);
		QDateTimeEdit *eStart = new QDateTimeEdit(nowUtc.addDays(-2), &dlg);
		QDateTimeEdit *eEnd   = new QDateTimeEdit(nowUtc, &dlg);
		for (QDateTimeEdit *e : { eStart, eEnd }) {
			e->setDisplayFormat("yyyy-MM-dd HH:mm");
			e->setCalendarPopup(true);
			e->setTimeSpec(Qt::UTC);
			e->setMaximumDateTime(nowUtc);            // guard: no date/time in the future
		}
		fl->addRow("Start:", eStart);
		fl->addRow("End:",   eEnd);
		QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		fl->addRow(bb);
		QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		// Keep end >= start as either side is edited (clamp toward the moved edge, don't fight the user).
		QObject::connect(eStart, &QDateTimeEdit::dateTimeChanged, &dlg,
		                 [eEnd](const QDateTime &d){ if (eEnd->dateTime() < d) eEnd->setDateTime(d); });
		QObject::connect(eEnd, &QDateTimeEdit::dateTimeChanged, &dlg,
		                 [eStart](const QDateTime &d){ if (eStart->dateTime() > d) eStart->setDateTime(d); });
		if (dlg.exec() != QDialog::Accepted) return;
		const QString req = "calendar/" + eStart->dateTime().toString("yyyy-MM-ddTHH:mm:ss")
		                  + "/"          + eEnd->dateTime().toString("yyyy-MM-ddTHH:mm:ss");
		g_juliaTides(s, req.toUtf8().constData(), station.c_str());
		return;
	}

	if (loadModelA && ch == loadModelA) {         // an external mesh becomes this body's shape
		const QString f = QFileDialog::getOpenFileName(s->widget, "Load a 3-D model as this symbol",
			prefStartDir(), "3-D models (*.ply *.obj *.stl *.off *.byu *.gltf *.glb *.vtk *.vtp);;All files (*)");
		if (f.isEmpty()) return;
		rememberStartDir(f);
		std::string err;
		vtkSmartPointer<vtkPolyData> mdl = vtkioReadGlyphModel(f.toStdString(), err);
		if (!mdl) {
			QMessageBox::warning(s->widget, "Load 3-D model",
				QString("Could not use that file as a symbol:\n%1").arg(QString::fromStdString(err)));
			return;
		}
		sl->customGlyph = mdl;
		sl->customGlyphPath = f.toStdString();
		sl->wantSolid = true;                      // a model is a volume: it is the 3-D shape of this layer
		vtkPolyData *pd = symInputPD(*sl);
		if (pd) symbolSetPipeline(s, *sl, pd, !(s && s->flat2d));
		symbolRescaleCB(nullptr, 0, s, nullptr);
		reRender(); return;
	}
	if (bodyLayer) {
		for (size_t i = 0; i < kindActs.size(); ++i) if (ch == kindActs[i]) {   // back to a built-in solid
			sl->sym = SOLIDS[i].second;
			sl->customGlyph = nullptr;             // an explicit pick drops any loaded model
			sl->customGlyphPath.clear();
			sl->wantSolid = true;
			vtkPolyData *pd = symInputPD(*sl);
			if (pd) symbolSetPipeline(s, *sl, pd, !(s && s->flat2d));
			symbolRescaleCB(nullptr, 0, s, nullptr);
			reRender(); return;
		}
	}
	for (size_t i = 0; i < kindActs.size() && !bodyLayer; ++i) if (ch == kindActs[i]) {  // change shape (any -> flat glyph)
		// An explicit pick: from here on this layer IS that flat glyph, in every view mode (so a
		// sphere layer the user turned into a triangle stays a triangle when the view tilts).
		// Rebuilt by symbolSetPipeline — the same builder addSymbols uses, so a layer carrying
		// per-point sizes or colours keeps them (the hand-rolled downgrade this replaced dropped
		// both, silently redrawing a scaled catalog at one uniform size).
		sl->sym = KINDS[i].second;
		sl->wantSolid = false;
		vtkPolyData *pd = symInputPD(*sl);
		if (pd) symbolSetPipeline(s, *sl, pd, false);
		symbolRescaleCB(nullptr, 0, s, nullptr);     // prime ScaleFactor on the rebuilt pipeline
		reRender(); return;
	}
	if (arrowLayer && ch == fillA) {                  // one flat colour: drops the per-arrow colours
		const double *c = sl->fillRGB;
		QColor q = QColorDialog::getColor(QColor(int(c[0]*255), int(c[1]*255), int(c[2]*255)), s->widget, "Arrow colour");
		if (q.isValid()) { arrowLayerSetRGB(s, *sl, nullptr, 0, q.redF(), q.greenF(), q.blueF()); reRender(); }
		return;
	}
	if (arrHeadA && ch == arrHeadA) {                // the glyph is THE arrow: rebuilt through THE constructor
		const std::string nm = sl->name;
		auto layer = [s, nm]() -> SymbolLayer * {
			for (auto &L : s->symbols) if (L.name == nm && !L.uvOrig.empty()) return &L;
			return nullptr;
		};
		arrowPropertiesDialog(s->widget,
			[layer]() -> ArrowStyle * { SymbolLayer *L = layer(); return L ? &L->arrow : nullptr; },
			[s, layer]() {
				SymbolLayer *L = layer();
				vtkPolyData *pd = L ? symInputPD(*L) : nullptr;
				if (!pd) return;
				symbolSetPipeline(s, *L, pd, L->solid3D);
				symbolRescaleCB(nullptr, 0, s, nullptr);
				if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
			});
		return;
	}
	if (arrCmapA && ch == arrCmapA) {
		// The colormap is built on the Julia side (GMT's CPTs) over the layer's own magnitude range
		// and comes back through gmtvtk_arrows_set_rgb_h — the host owns every CPT in this app.
		const std::string nm = sl->name;
		chooseColormap(s, gp, [s, nm](const QString &cm) {
			if (!g_juliaEval || cm.isEmpty()) return;
			QString esc = QString::fromStdString(nm);
			esc.replace("\\", "\\\\").replace("\"", "\\\"");
			const std::string cmd = "InteractiveGMT._recolor_arrows(Ptr{Cvoid}(UInt(" +
				std::to_string((unsigned long long)reinterpret_cast<uintptr_t>(s)) + ")), \"" +
				esc.toStdString() + "\", \"" + cm.toStdString() + "\")";
			std::vector<char> buf(1 << 12);
			const int n = g_juliaEval(s, cmd.c_str(), buf.data(), (int)buf.size());
			if (n < 0) sceneLogError(s, QString::fromUtf8(buf.data(), -n));
		});
		return;
	}
	if (arrLenA && ch == arrLenA) {                  // live: the arrows grow/shrink as the value changes
		const double w0 = sl->worldSize;
		QDialog dlg(s->widget);
		dlg.setWindowTitle("Arrow length");
		QFormLayout *form = new QFormLayout(&dlg);
		QDoubleSpinBox *box = new QDoubleSpinBox(&dlg);
		box->setRange(1, 1000); box->setSingleStep(10); box->setDecimals(0); box->setSuffix(" %");
		box->setValue(100);
		QObject::connect(box, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [s, sl, w0](double v) {
			sl->worldSize = w0 * v / 100.0;
			arrowRegroundLayer(s, *sl);                 // a longer arrow crosses more relief
			symbolRescaleCB(nullptr, 0, s, nullptr);
			if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		});
		form->addRow("Length (% of current)", box);
		QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
		QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::accept);
		form->addRow(bb);
		dlg.exec();
		return;
	}
	if (ch == fillA) {
		double *c = sl->actor->GetProperty()->GetColor();
		QColor q = QColorDialog::getColor(QColor(int(c[0]*255), int(c[1]*255), int(c[2]*255)), s->widget, "Fill colour");
		if (q.isValid()) {
			sl->actor->GetProperty()->SetColor(q.redF(), q.greenF(), q.blueF());
			// Remember it on the LAYER too: the actor property is not the only reader any more — a
			// pipeline rebuild (2-D <-> 3-D glyph kind, shape change) paints from these.
			sl->fillRGB[0] = q.redF(); sl->fillRGB[1] = q.greenF(); sl->fillRGB[2] = q.blueF();
			if (!sl->filled) { sl->edgeRGB[0] = q.redF(); sl->edgeRGB[1] = q.greenF(); sl->edgeRGB[2] = q.blueF(); }
			applyCellColours(); reRender();
		}
		return;
	}
	if (ch == edgeA) {
		double *c = sl->actor->GetProperty()->GetEdgeColor();
		QColor q = QColorDialog::getColor(QColor(int(c[0]*255), int(c[1]*255), int(c[2]*255)), s->widget, "Edge colour");
		if (q.isValid()) {
			sl->actor->GetProperty()->SetEdgeColor(q.redF(), q.greenF(), q.blueF());
			sl->edgeRGB[0] = q.redF(); sl->edgeRGB[1] = q.greenF(); sl->edgeRGB[2] = q.blueF();
			applyCellColours(); reRender();
		}
		return;
	}
	// Size dialogs: a live QDoubleSpinBox so the glyph resizes AS the value changes (not on OK).
	// px and points share one helper; pxPerUnit converts the spinbox unit to sl->sizePx (1 pt = 96/72 px).
	// It opens on the CLICKED symbol's OWN size (symPointSizePx), not the layer's base — on a scaled
	// layer the base is the biggest symbol's size, and reporting it for a small one is simply wrong.
	// Editing keeps the layer's relative scheme (a magnitude scaling is not the user's to lose here):
	// the whole layer is scaled by the ratio that makes THAT symbol the requested size.
	auto liveSizeDialog = [&](const char *unitLabel, double pxPerUnit, double lo, double hi) {
		const double base0 = sl->sizePx;
		const double cur0  = (clickedPt >= 0) ? symPointSizePx(*sl, clickedPt) : sl->sizePx;
		const bool   scaled = (cur0 != base0);
		QDialog dlg(s->widget);
		dlg.setWindowTitle("Symbol size");
		QFormLayout *form = new QFormLayout(&dlg);
		QDoubleSpinBox *box = new QDoubleSpinBox(&dlg);
		box->setRange(lo, hi); box->setSingleStep(1.0); box->setDecimals(1);
		box->setValue(cur0 / pxPerUnit);
		QObject::connect(box, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
		                 [s, sl, pxPerUnit, base0, cur0](double v) {
			sl->sizePx = (cur0 > 0.0) ? base0 * (v * pxPerUnit / cur0) : v * pxPerUnit;
			symbolRescaleCB(nullptr, 0, s, nullptr);     // re-stamp glyph scale, then redraw
			if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
		});
		form->addRow(QString(scaled ? "This symbol (%1)" : "Size (%1)").arg(unitLabel), box);
		QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
		QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::accept);
		form->addRow(bb);
		dlg.exec();
	};
	if (ch == sizeA)   { liveSizeDialog("px", 1.0, 1, 400); return; }
	if (ch == sizePtA) { liveSizeDialog("points", 96.0 / 72.0, 1, 300); return; }
	if (ch == ewA) {
		bool ok = false;
		double v = QInputDialog::getDouble(s->widget, "Edge width", "width (px):",
		                                   sl->actor->GetProperty()->GetLineWidth(), 0, 20, 1, &ok);
		if (ok) {
			sl->actor->GetProperty()->SetLineWidth(v);
			if (sl->filled) sl->actor->GetProperty()->SetEdgeVisibility(v > 0 ? 1 : 0);
			reRender();
		}
		return;
	}
	if (ch == topA || ch == botA || ch == upA || ch == dnA) {
		restackVector(s, &sl->stack, ch == topA ? 0 : ch == botA ? 1 : ch == upA ? 2 : 3);
		reRender(); return;
	}
	if (ch == delA) { symbolRemoveLayer(s, act); reRender(); return; }
}

// Add a Fledermaus-style vertical "curtain": an image hung on a vertical wall that
// follows the XY track (px,py) THROUGH the scene (a seismic / midwater profile). Geometry
// = 2N verts (top+bottom per column) joined by N-1 quads; the picture is an UNLIT texture
// (emissive look = true colour, doesn't take the scene lighting). `u` is the per-column
// horizontal texture coord (0..1, computed host-side: chord length or even spacing). `topz`
// (or null) clips each column's top vertex to a surface so the wall hugs the relief; null =
// flat top at zmax. img is row-major, row 0 = BOTTOM of the picture, w*h pixels of `comps`
// each. Shares the surface's scale so the wall rises/falls with the relief under VE.
// Texture from a raw RGB[A] buffer (row 0 = BOTTOM of the picture, VTK texture origin).
static vtkSmartPointer<vtkTexture> makeBufferTexture(const unsigned char *img, int w, int h, int comps) {
	if (!img || w <= 0 || h <= 0 || comps <= 0)
		return nullptr;
	vtkNew<vtkImageData> tex_img;
	tex_img->SetDimensions(w, h, 1);
	tex_img->AllocateScalars(VTK_UNSIGNED_CHAR, comps);
	memcpy(tex_img->GetScalarPointer(), img, (size_t)w * h * comps);
	vtkSmartPointer<vtkTexture> tex = vtkSmartPointer<vtkTexture>::New();
	tex->SetInputData(tex_img);
	tex->InterpolateOn();
	return tex;
}

// Texture decoded from an image FILE by VTK itself (JPEG/PNG/TIFF/...). Avoids any GMT
// layout ambiguity. VTK image readers already place the picture's first (top) scanline at
// the bottom of the texture image, which matches our tcoord convention (v=1 at the wall
// top shows the picture top), so NO Y-flip is applied. Use flipv at the call site to invert.
static vtkSmartPointer<vtkTexture> makeFileTexture(const char *path) {
	if (!path || !*path)
		return nullptr;
	vtkSmartPointer<vtkImageReader2> reader;
	reader.TakeReference(vtkImageReader2Factory::CreateImageReader2(path));
	if (!reader)
		return nullptr;
	reader->SetFileName(path);
	reader->Update();
	vtkSmartPointer<vtkTexture> tex = vtkSmartPointer<vtkTexture>::New();
	tex->SetInputConnection(reader->GetOutputPort());
	tex->InterpolateOn();
	return tex;
}

static void addCurtain(Scene *s, const double *px, const double *py, const double *u, int n,
					   const double *topz, vtkSmartPointer<vtkTexture> tex,
					   double zmin, double zmax, int flipv) {
	if (!s || !px || !py || n < 2 || !tex || zmax <= zmin)
		return;
	const double span = zmax - zmin;
	auto vat = [&](double z) -> float {
		float f = float((z - zmin) / span);
		return flipv ? (1.0f - f) : f;        // image first scanline -> top by default
	};

	vtkNew<vtkPoints> pts; pts->SetDataTypeToDouble(); pts->Allocate(2 * n);
	vtkNew<vtkFloatArray> tc; tc->SetNumberOfComponents(2); tc->SetName("tc"); tc->Allocate(2 * 2 * n);
	for (int i = 0; i < n; ++i) {
		double ztop = topz ? topz[i] : zmax;
		if (ztop < zmin) ztop = zmin;
		if (ztop > zmax) ztop = zmax;
		pts->InsertNextPoint(px[i], py[i], ztop);     // vertex 2i   = top
		pts->InsertNextPoint(px[i], py[i], zmin);     // vertex 2i+1 = bottom
		float ui = float(u ? u[i] : (n > 1 ? double(i) / (n - 1) : 0.0));
		tc->InsertNextTuple2(ui, vat(ztop));
		tc->InsertNextTuple2(ui, vat(zmin));
	}
	vtkNew<vtkCellArray> quads;
	for (int i = 0; i < n - 1; ++i) {
		vtkIdType q[4] = { 2*i, 2*i+1, 2*(i+1)+1, 2*(i+1) };   // top_i, bot_i, bot_i+1, top_i+1
		quads->InsertNextCell(4, q);
	}
	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	pd->SetPolys(quads);
	pd->GetPointData()->SetTCoords(tc);

	vtkNew<vtkPolyDataMapper> map;
	map->SetInputData(pd);
	map->ScalarVisibilityOff();               // colour comes from the texture

	vtkSmartPointer<vtkActor> a = vtkSmartPointer<vtkActor>::New();
	a->SetMapper(map);
	a->SetTexture(tex);
	a->GetProperty()->LightingOff();          // unlit = the emissive curtain look (true image colour)
	a->SetScale(s->xfac, 1.0, layerZScale(s, activeOwnerTag(s)));  // the layer it hangs from

	s->ren->AddActor(a);
	Curtain cu{ a, "Curtain " + std::to_string((int)s->curtains.size() + 1) };
	cu.veOwner = activeOwnerTag(s);
	s->curtains.push_back(cu);
	rebuildSceneObjects(s);                   // refresh the Scene Objects checkbox list
	if (s->widget && s->widget->renderWindow())
		s->widget->renderWindow()->Render();
}

// A 1-D stipple texture: one repeat = `onFrac` opaque dash/dot then a transparent gap, with
// SOFT (antialiased) edges so it doesn't look ragged. RGB is the line's colour (so it shows
// even if VTK replaces material colour with the texture); alpha gives the gaps. Tiled along the
// line via tcoords -> dashes/dots, with NO change to the geometry (one cheap cell).
static vtkSmartPointer<vtkTexture> makeStripeTex(double onFrac, double r, double g, double b) {
	const int W = 256;
	const double on   = std::max(2.0, onFrac * W);     // dash length in texels
	const double edge = std::clamp(0.08 * W, 2.0, on * 0.5);   // soft ramp width
	vtkNew<vtkImageData> img;
	img->SetDimensions(W, 1, 1);
	img->AllocateScalars(VTK_UNSIGNED_CHAR, 4);
	unsigned char *p = static_cast<unsigned char*>(img->GetScalarPointer());
	const unsigned char cr = (unsigned char)std::lround(255.0 * r);
	const unsigned char cg = (unsigned char)std::lround(255.0 * g);
	const unsigned char cb = (unsigned char)std::lround(255.0 * b);
	for (int x = 0; x < W; ++x) {
		// smoothstep up at [0,edge], full across the dash, smoothstep down at [on-edge,on]
		double a;
		const double xd = x + 0.5;
		if (xd >= on) a = 0.0;
		else {
			const double rise = std::clamp(xd / edge, 0.0, 1.0);
			const double fall = std::clamp((on - xd) / edge, 0.0, 1.0);
			const double s = std::min(rise, fall);
			a = s * s * (3.0 - 2.0 * s);               // smoothstep
		}
		p[4*x+0] = cr; p[4*x+1] = cg; p[4*x+2] = cb;
		p[4*x+3] = (unsigned char)std::lround(255.0 * a);
	}
	vtkSmartPointer<vtkTexture> t = vtkSmartPointer<vtkTexture>::New();
	t->SetInputData(img);
	t->InterpolateOn();                         // smooth (antialiased) edges
	t->MipmapOn();                              // no shimmer when zoomed out
	t->RepeatOn();                              // tile along the line
	return t;
}

// 1-D texture coords along the line = cumulative arc length / `period`, measured in the
// DISPLAYED (actor-scaled) space so z (metres, drawn at zfac) does not dominate the spacing.
// `period` is a FIXED world length = one dash+gap, so the pattern repeats every `period` along
// EVERY polyline independently (a coastline's short island segments still get real dots — the
// old total-length normalization gave each short polyline < 1 repeat -> a solid blob).
static void setStippleTCoords(vtkPolyData *pd, const double sc[3], double period) {
	vtkPoints *sp = pd->GetPoints();
	vtkCellArray *sl = pd->GetLines();
	if (!sp || !sl || !(period > 0.0)) return;
	const vtkIdType np = sp->GetNumberOfPoints();
	vtkNew<vtkFloatArray> tc; tc->SetNumberOfComponents(2); tc->SetNumberOfTuples(np);
	for (vtkIdType i = 0; i < np; ++i) tc->SetTuple2(i, 0.0, 0.0);

	auto segLen = [&](const double A[3], const double B[3]) {
		const double dx = (B[0]-A[0])*sc[0], dy = (B[1]-A[1])*sc[1], dz = (B[2]-A[2])*sc[2];
		const double L = std::sqrt(dx*dx + dy*dy + dz*dz);
		return (L > 0.0 && L < 1e30) ? L : 0.0;
	};
	const double inv = 1.0 / period;
	vtkNew<vtkIdList> idl;
	sl->InitTraversal();
	while (sl->GetNextCell(idl)) {
		const vtkIdType n = idl->GetNumberOfIds();
		if (n > 0) tc->SetTuple2(idl->GetId(0), 0.0, 0.0);
		double cum = 0.0;
		for (vtkIdType k = 0; k + 1 < n; ++k) {
			double A[3], B[3]; sp->GetPoint(idl->GetId(k), A); sp->GetPoint(idl->GetId(k+1), B);
			cum += segLen(A, B);
			tc->SetTuple2(idl->GetId(k+1), cum * inv, 0.0);
		}
	}
	pd->GetPointData()->SetTCoords(tc);
}

// Apply a line style: 0 = solid, 1 = dashed, 2 = dotted. Implemented as a repeating stipple
// TEXTURE on the unchanged line geometry (one cell), so it is cheap and crash-proof regardless
// of how densely the line is sampled. The texture carries the current colour, so a colour edit
// re-runs this. `style` is remembered on the Overlay so the colour action can rebuild.
// THE one place an overlay's mapper is pointed back at its own geometry.
//
// "Its own geometry" is not simply `baseLine` any more, and that is the whole reason this exists:
//   * a TUBED element (a satellite orbit) is drawn from its vtkTubeFilter, not from the raw line;
//   * an element ON THE GLOBE is drawn through the transform filter globeAttachActor splices in
//     front of the mapper — the mapper's input is that filter's output, never the lon/lat line.
// So `m->SetInputData(ov->baseLine)`, which is what this used to be written as inline under the
// comment "geometry never changes", silently undoes BOTH: the tube reverts to a thin line and the
// globe transform is dropped, so the element is drawn in raw lon/lat straight across a spherical
// view. That is exactly what editing a line's thickness or style did — reported as "lines go
// cartesian over an otherwise spherical projection".
//
// Every path that needs to re-seat a mapper's input goes through here, so none of them can forget
// a stage the element is wearing.
static void overlayRefreshSource(Scene *s, Overlay &o) {
	if (!o.actor || !o.baseLine) return;
	vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(o.actor->GetMapper());
	if (!m) return;
	// Off the globe first: the hook remembers the mapper's CURRENT input to restore later, so it
	// has to be retired before that input is swapped (see GlobeHook::savedProducer).
	const bool hooked = s && s->globe && s->globeHooks.count(o.actor.Get()) > 0;
	if (hooked) globeAttachActor(s, o.actor, false);
	if (o.tubeFlt && o.tubeRadius > 0.0) m->SetInputConnection(o.tubeFlt->GetOutputPort());
	else if (o.clamped && o.drapePD)     m->SetInputData(o.drapePD);   // a clamped line is drawn from its drape
	else                                 m->SetInputData(o.baseLine);
	if (s && s->globe) globeAttachActor(s, o.actor, true);
}

// THE width of a vector line, whatever that element happens to be drawn with.
//
// A plain line obeys vtkProperty::SetLineWidth. A TUBED line (a satellite orbit) does not — it is
// solid geometry, and its thickness is the tube's RADIUS — so setting only the property left the
// Width box doing NOTHING for that one element type while it worked for every other line. That is
// SACRED_LAW.md's opening diagnostic word for word: a shared control that does something different,
// or nothing, for element X is the violation. One control, one function, every element type.
//
// The tube keeps the RATIO it was created with: `tubeRefWidth` is the line width in force at the
// moment it became a tube, so the width box scales its radius about that point and the default
// width reproduces the default thickness exactly.
static void overlaySetLineWidth(Scene *s, Overlay &o, double w) {
	if (!o.actor || !(w > 0.0)) return;
	o.actor->GetProperty()->SetLineWidth(w);          // still right for a plain line, harmless for a tube
	if (o.tubeFlt && o.tubeRadius > 0.0 && o.tubeRefWidth > 0.0) {
		const double rw = o.tubeRadius * (s && s->globeR > 0.0 ? s->globeR : 1.0);
		o.tubeFlt->SetRadius(rw * (w / o.tubeRefWidth));
	}
}

// ...and by name, for the callers that have one instead of an Overlay in hand.
static void overlaySetLineWidthByActor(Scene *s, vtkActor *a, double w) {
	if (!s || !a) return;
	for (auto &o : s->overlays)
		if (o.actor.Get() == a) { overlaySetLineWidth(s, o, w); return; }
	a->GetProperty()->SetLineWidth(w);                // not an overlay: the plain behaviour
}

static void applyLineStyle(Scene *s, vtkActor *a, int style) {
	Overlay *ov = nullptr;
	for (auto &o : s->overlays) if (o.actor.Get() == a) { ov = &o; break; }
	if (!ov || !ov->baseLine) return;
	vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(a->GetMapper());
	if (!m) return;
	ov->lineStyle = style;
	overlayRefreshSource(s, *ov);               // tube and globe survive a style edit
	if (style == 0) {                           // solid: drop the texture + tcoords
		a->SetTexture(nullptr);
		ov->baseLine->GetPointData()->SetTCoords(nullptr);
		a->GetProperty()->SetOpacity(1.0);
		ov->stripeTex = nullptr;
	}
	else {
		double sc[3]; a->GetScale(sc);
		// period = a small FIXED fraction of the line's horizontal (scaled) extent -> a fine,
		// even pattern on every polyline, independent of total length / island count.
		double b[6]; ov->baseLine->GetBounds(b);
		const double ex = (b[1]-b[0])*sc[0], ey = (b[3]-b[2])*sc[1];
		double diag = std::sqrt(ex*ex + ey*ey);
		if (!(diag > 0.0)) diag = 1.0;
		const double onFrac = (style == 1) ? 0.5  : 0.18;     // dotted: short on -> a dot
		const double nDiv   = (style == 1) ? 100.0 : 260.0;   // dotted: more, closer
		const double period = diag / nDiv;
		double c[3]; a->GetProperty()->GetColor(c);
		setStippleTCoords(ov->baseLine, sc, period);
		ov->stripeTex = makeStripeTex(onFrac, c[0], c[1], c[2]);
		a->SetTexture(ov->stripeTex);
		a->GetProperty()->SetOpacity(0.999);    // force the translucent pass so alpha gaps show
	}
	m->Modified();
	if (s->widget) s->widget->renderWindow()->Render();
}

// THE point properties of any element drawn as points (a points overlay, a point cloud): size, with a
// live spinbox (mirrors the Line Properties dialog), and the round-points toggle.
static void addPointsPropsActions(QMenu &m, Scene *s, vtkActor *a) {
	if (!s || !a) return;
	QWidget *win = s->win;
	m.addAction("Point size…", [=]() {
		QDialog dlg(win);
		dlg.setWindowTitle("Point size");
		QFormLayout *form = new QFormLayout(&dlg);
		QDoubleSpinBox *szBox = new QDoubleSpinBox(&dlg);
		szBox->setRange(1.0, 60.0); szBox->setSingleStep(1.0); szBox->setDecimals(1);
		szBox->setValue(a->GetProperty()->GetPointSize());
		QObject::connect(szBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [s, a](double sz) {
			a->GetProperty()->SetPointSize(sz);
			if (s->widget) s->widget->renderWindow()->Render();   // apply as the value changes
		});
		form->addRow("Size (px)", szBox);
		QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
		QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::accept);
		form->addRow(bb);
		dlg.exec();
	});
	QAction *rp = m.addAction("Round points", [=]() {
		a->GetProperty()->SetRenderPointsAsSpheres(!a->GetProperty()->GetRenderPointsAsSpheres());
		s->widget->renderWindow()->Render();
	});
	rp->setCheckable(true); rp->setChecked(a->GetProperty()->GetRenderPointsAsSpheres());
}

// A point cloud's "Points" row (the window's primary cloud, Scene::surfCloud): the point properties
// every points element has, and how the points are coloured -- by Z through the cloud's palette (its
// Color Bar), or one solid colour.
static void cloudPointsMenu(Scene *s, const QPoint &gp) {
	auto *a = s ? vtkActor::SafeDownCast(surfProp(s)) : nullptr;
	if (!a) return;
	QMenu m(s->widget);
	addPointsPropsActions(m, s, a);
	m.addSeparator();
	auto *mp = a->GetMapper();
	QAction *aByZ = m.addAction("Colour by Z", [s, mp]() {
		if (mp) mp->ScalarVisibilityOn();
		s->widget->renderWindow()->Render();
	});
	aByZ->setCheckable(true);
	aByZ->setChecked(mp && mp->GetScalarVisibility());
	m.addAction("Solid colour…", [s, a, mp]() {
		double c[3]; a->GetProperty()->GetColor(c);
		const QColor q = QColorDialog::getColor(QColor::fromRgbF(c[0], c[1], c[2]), s->win, "Point colour");
		if (!q.isValid()) return;
		a->GetProperty()->SetColor(q.redF(), q.greenF(), q.blueF());
		if (mp) mp->ScalarVisibilityOff();
		s->widget->renderWindow()->Render();
	});
	m.exec(gp);
}

// A point cloud's master handle: what means something for the cloud as a whole.
static void cloudObjectMenu(Scene *s, const QPoint &gp) {
	if (!s) return;
	const QString nm = s->surfName.empty() ? QString("Point cloud") : QString::fromStdString(s->surfName);
	QMenu m(s->widget);
	QAction *aInfo = m.addAction("Info…");
	m.addSeparator();
	QAction *aRem = m.addAction("Remove");                   // the cloud + colour bar + axes; window stays open
	QAction *c = m.exec(gp);
	if (!c) return;
	if (c == aInfo) {
		if (!s->cloudPD) return;
		double b[6]; s->cloudPD->GetBounds(b);
		QMessageBox::information(s->win, nm,
			QString("Points: %1\nX: %2  to  %3\nY: %4  to  %5\nZ: %6  to  %7")
				.arg(qlonglong(s->cloudPD->GetNumberOfPoints()))
				.arg(b[0], 0, 'g', 10).arg(b[1], 0, 'g', 10).arg(b[2], 0, 'g', 10)
				.arg(b[3], 0, 'g', 10).arg(b[4], 0, 'g', 8).arg(b[5], 0, 'g', 8));
		return;
	}
	if (c == aRem) sceneRemoveSurface(s);
}

// Per-element context menu for an overlay (lines: colour / width / style / tubes; points:
// colour / size / round). Pops on a RIGHT-click only (customContextMenuRequested, 70_window.cpp);
// no visual selection state, just the menu.
static void popupOverlayMenu(Scene *s, vtkActor *a, int mode, const QPoint &globalPos) {
	if (!s || !a) return;
	if (mode == 1) {                         // lines -> the shared Line Properties tool
		QString nm = "Line";
		for (auto &o : s->overlays) if (o.actor.Get() == a) { nm = QString::fromStdString(o.name); break; }
		popupLineObjectMenu(s, LineRef{ LK_Overlay, a }, nm, globalPos);
		return;
	}
	QWidget *win = s->win;
	QMenu m(win);
	m.addAction("Overlay color…", [=]() {
		double c[3]; a->GetProperty()->GetColor(c);
		QColor init(int(c[0]*255), int(c[1]*255), int(c[2]*255));
		QColor q = QColorDialog::getColor(init, win, "Overlay color");
		if (q.isValid()) {
			a->GetProperty()->SetColor(q.redF(), q.greenF(), q.blueF());
			Overlay *ov = nullptr;                       // a dashed/dotted line carries its colour in
			for (auto &o : s->overlays) if (o.actor.Get() == a) { ov = &o; break; }   // the stipple
			if (ov && ov->lineStyle != 0) applyLineStyle(s, a, ov->lineStyle);         // texture -> rebuild
			else s->widget->renderWindow()->Render();
		}
	});
	if (mode == 1) {                         // lines: width + style + tube
		m.addAction("Line width…", [=]() {
			bool ok = false;
			double w = QInputDialog::getDouble(win, "Line width", "width (px):",
				a->GetProperty()->GetLineWidth(), 0.5, 40.0, 1, &ok);
			if (ok) {
				a->GetProperty()->SetLineWidth(w);
				s->widget->renderWindow()->Render();
			}
		});
		QMenu *st = m.addMenu("Line style");
		st->addAction("Solid",  [=]() { applyLineStyle(s, a, 0); });
		st->addAction("Dashed", [=]() { applyLineStyle(s, a, 1); });
		st->addAction("Dotted", [=]() { applyLineStyle(s, a, 2); });
		QAction *tu = m.addAction("Render as tubes", [=]() {
			const bool on = !a->GetProperty()->GetRenderLinesAsTubes();
			a->GetProperty()->SetRenderLinesAsTubes(on);
			if (on) {                            // tube = shaded round cross-section: need lighting,
				a->GetProperty()->LightingOn();  // Phong, and a wide line or it looks like a flat line
				a->GetProperty()->SetInterpolationToPhong();
				a->GetProperty()->SetAmbient(0.25); a->GetProperty()->SetDiffuse(0.8);
				a->GetProperty()->SetSpecular(0.3); a->GetProperty()->SetSpecularPower(20.0);
				if (a->GetProperty()->GetLineWidth() < 10.0) a->GetProperty()->SetLineWidth(10.0);
			}
			else {
				a->GetProperty()->LightingOff();
			}
			s->widget->renderWindow()->Render();
		});
		tu->setCheckable(true); tu->setChecked(a->GetProperty()->GetRenderLinesAsTubes());
	}
	else                                     // points: size + round toggle
		addPointsPropsActions(m, s, a);
	m.addSeparator();
	m.addAction("Hide overlay", [=]() {
		a->SetVisibility(0);
		s->widget->renderWindow()->Render();
	});
	m.exec(globalPos);
}

// Delete an overlay line/point element (coastlines, boundaries, rivers, imported xy) by its actor:
// drop the actor, erase the record, restack and rebuild the Scene Objects list. The TWIN of
// polygonDelete — overlays hide via the Scene Objects checkbox and DELETE via the unified line menu.
// An overlay is a group whenever it owns a "Labels" sub-handle, so it is deleted the same way every
// other group is: name the children, hand them over. Its labels (and the symbol layer that batch's
// own menu may have made) are PART of it, not neighbours — leaving them behind left labels floating
// over a deleted line with a handle of their own.
static void overlayDelete(Scene *s, vtkActor *a) {
	if (!s || !a) return;
	std::vector<GroupChild> kids{ GroupChild(GroupChild::Overlays, a) };
	for (auto &ov : s->overlays) {
		if (ov.actor.Get() != a || ov.labelsGroup.empty()) continue;
		kids.push_back(GroupChild(GroupChild::TextBatch,   ov.labelsGroup));
		kids.push_back(GroupChild(GroupChild::SymbolLayer, ov.labelsGroup + " (points)"));
	}
	sceneDeleteGroup(s, kids);
}

// The grouped-overlay row's "Remove" (e.g. Geography > Plate boundaries' one handle over 7 boundary
// -type layers, a contour set over 20+ levels): its children are every overlay carrying the tag,
// every text label carrying it (a contour set's elevation numbers, which have no row of their own),
// and the symbol layer a label batch's menu may have made. Named here, deleted by sceneDeleteGroup.
static void overlayDeleteGroup(Scene *s, const std::string &groupName) {
	if (!s || groupName.empty()) return;
	sceneDeleteGroup(s, { GroupChild(GroupChild::Overlays,    groupName),
	                      GroupChild(GroupChild::TextBatch,   groupName),
	                      GroupChild(GroupChild::SymbolLayer, groupName + " (points)") });
}

// Right-click menu for the profile track line. The property entries now live in the shared Line
// Properties tool (55_lineprops.cpp); this just routes the profile line to the unified menu.
static void popupProfileMenu(Scene *s, const QPoint &globalPos) {
	if (!s || !s->profLine) return;
	popupLineObjectMenu(s, LineRef{ LK_Profile, s->profLine }, "Profile", globalPos);
}

// QVTKOpenGLNativeWidget forwards left/right/wheel to the VTK interactor, but VTK's adapter
// never delivers the MIDDLE button to our observers (both MiddleCB and the old event-filter
// were dead for that reason). Qt DOES deliver mouse events to the widget itself (the
// right-click context menu proves it), so handle the middle button HERE in the widget's own
// Qt handlers: middle-click with no drag recenters the view on the surface point under the
// cursor (identical math to the working `c` hotkey); middle-drag pans. Left/right/wheel fall
// through to the base class unchanged, so VTK interaction + the context menu still work.

// THE view capture — one function for every "give me a picture of what this window shows": the Save
// dialog's Copy to Clipboard and the GMT.jl script export's globe/cube whole-view grdimage. It hands
// back RGBA with the viewer's backdrop TRANSPARENT: the background is chrome, not data, so a globe
// pasted into a slide or dropped into a GMT figure must arrive as the planet alone and not as a
// rectangle of this window's wall colour.
//
// The alpha is MEASURED, not asked for. The window's buffer format is left exactly as it is — no
// alpha bit planes switched on and off under a live GL context, which is a change to the surface the
// widget is presenting from. Instead the frame is captured TWICE, over a black background and over a
// white one, and the standard two-matte identities recover both channels exactly:
//     over black:  B = a*F           over white:  W = a*F + (1-a)
//     =>  a = 1 - (W - B)            F = B / a
// Only the background COLOUR changes between the two, which is a plain renderer property restored
// immediately afterwards. Anti-aliased edges and semi-transparent props come out right, because the
// identities are the compositing maths itself rather than a guess at which pixels are "background".
// Result is a DEEP COPY: the restore render cannot overwrite the pixels the caller is holding.
// `scale` is vtkWindowToImageFilter's integer magnification (2 = slide resolution). Rows come back
// bottom-up, as VTK always hands them over; flipping is the caller's business, as it already was.
static vtkSmartPointer<vtkImageData> captureViewRGBA(Scene *s, int scale) {
	if (!s || !s->ren || !s->widget || !s->widget->renderWindow()) return nullptr;
	vtkRenderWindow *rw = s->widget->renderWindow();
	double bg[3], bg2[3];
	s->ren->GetBackground(bg);
	s->ren->GetBackground2(bg2);
	const int hadGradient = s->ren->GetGradientBackground();

	auto shoot = [&](double r, double g, double b) {
		s->ren->GradientBackgroundOff();
		s->ren->SetBackground(r, g, b);
		rw->Render();
		vtkNew<vtkWindowToImageFilter> w2i;
		w2i->SetInput(rw);
		w2i->SetScale(scale > 0 ? scale : 1);
		w2i->ShouldRerenderOn();                  // required by SetScale > 1
		w2i->ReadFrontBufferOff();
		w2i->Update();
		vtkSmartPointer<vtkImageData> im = vtkSmartPointer<vtkImageData>::New();
		im->DeepCopy(w2i->GetOutput());
		return im;
	};
	vtkSmartPointer<vtkImageData> onBlack = shoot(0.0, 0.0, 0.0);
	vtkSmartPointer<vtkImageData> onWhite = shoot(1.0, 1.0, 1.0);

	s->ren->SetBackground(bg);                    // the window goes back exactly as it was …
	s->ren->SetBackground2(bg2);
	if (hadGradient) s->ren->GradientBackgroundOn();
	rw->Render();                                 // … and is repainted before anyone can see otherwise

	if (!onBlack || !onWhite) return nullptr;
	int d1[3], d2[3];
	onBlack->GetDimensions(d1);
	onWhite->GetDimensions(d2);
	if (d1[0] != d2[0] || d1[1] != d2[1] || d1[0] < 2 || d1[1] < 2) return nullptr;
	if (onBlack->GetScalarType() != VTK_UNSIGNED_CHAR || onBlack->GetNumberOfScalarComponents() < 3)
		return nullptr;
	const int w = d1[0], h = d1[1];
	const int nb = onBlack->GetNumberOfScalarComponents(), nw = onWhite->GetNumberOfScalarComponents();

	vtkSmartPointer<vtkImageData> out = vtkSmartPointer<vtkImageData>::New();
	out->SetDimensions(w, h, 1);
	out->AllocateScalars(VTK_UNSIGNED_CHAR, 4);
	const unsigned char *pb = (const unsigned char *)onBlack->GetScalarPointer();
	const unsigned char *pw = (const unsigned char *)onWhite->GetScalarPointer();
	unsigned char *po = (unsigned char *)out->GetScalarPointer();
	const size_t np = (size_t)w * (size_t)h;
	size_t nOpaque = 0;                           // how much of the frame survived as picture
	for (size_t i = 0; i < np; ++i) {
		const unsigned char *B = pb + i * nb;
		const unsigned char *W = pw + i * nw;
		// One coverage for the pixel: the channel that moved LEAST between the two backgrounds is the
		// one least polluted by the background itself, and taking the max alpha over the three keeps a
		// pixel that is opaque in any channel fully opaque (a black object over black must not vanish).
		int a = 0;
		for (int c = 0; c < 3; ++c) {
			const int ac = 255 - (int(W[c]) - int(B[c]));
			if (ac > a) a = ac;
		}
		if (a < 0)   a = 0;
		if (a > 255) a = 255;
		po[i * 4 + 3] = (unsigned char)a;
		// A fully transparent pixel still carries a COLOUR, and it is the colour every application
		// that drops the alpha will show: Windows' CF_DIB has no alpha channel at all, so PowerPoint,
		// Paint or any plain bitmap paste renders exactly these RGB values. WHITE, therefore — a page
		// is white, and a picture flattened onto white still reads. Black here would paste the globe
		// inside a black slab, which is the same complaint as the background never having left.
		if (a == 0) { po[i * 4] = po[i * 4 + 1] = po[i * 4 + 2] = 255; continue; }
		++nOpaque;
		for (int c = 0; c < 3; ++c) {             // un-premultiply: F = B / a
			int v = (int)std::lround(255.0 * double(B[c]) / double(a));
			po[i * 4 + c] = (unsigned char)(v < 0 ? 0 : (v > 255 ? 255 : v));
		}
	}
	// SELF-CHECK, and it is not paranoia: an ENTIRELY INVISIBLE picture is the one outcome that must
	// never leave this function. If a driver hands back two captures that hold only the cleared
	// background — content missing from the grabbed frame for any reason — then W - B is 255 in every
	// pixel and the maths above says "transparent everywhere", i.e. the user copies nothing at all.
	// So the result is required to contain some picture; if it does not, the transparency attempt is
	// ABANDONED and the frame is handed over opaque, exactly as it looks on screen. Background
	// included is a lesser failure than nothing at all, and it is visible, so it can be reported.
	if (nOpaque < np / 100) {                     // under 1% of the frame is picture -> matte failed
		vtkSmartPointer<vtkImageData> plain = shoot(bg[0], bg[1], bg[2]);   // the view as it looks
		s->ren->SetBackground(bg);
		s->ren->SetBackground2(bg2);
		if (hadGradient) s->ren->GradientBackgroundOn();
		rw->Render();
		if (!plain) return nullptr;
		int dp[3];
		plain->GetDimensions(dp);
		if (dp[0] != w || dp[1] != h) return nullptr;
		const int npc = plain->GetNumberOfScalarComponents();
		const unsigned char *pp = (const unsigned char *)plain->GetScalarPointer();
		for (size_t i = 0; i < np; ++i) {
			for (int c = 0; c < 3; ++c) po[i * 4 + c] = pp[i * npc + c];
			po[i * 4 + 3] = 255;
		}
	}
	return out;
}
