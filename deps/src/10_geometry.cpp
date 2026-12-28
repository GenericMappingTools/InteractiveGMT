struct Gizmo;     // Fledermaus-style scale/tilt/azimuth handle (defined below)
struct QuadNode;  // tiled-LOD pyramid node (defined below Scene)
struct Scene;     // the per-window scene (defined below; forward-declared for the line-tool decls)

// GRAPHICAL ELEMENT: custom dock title bar that folds the dock HORIZONTALLY.
// Open  -> a normal horizontal strip: "▾ Title" across the top.
// Folded -> a thin vertical strip (~one text-height wide) with "▸" at the top and
// the Title painted rotated 90° (reading bottom->top) down the window edge, so the
// collapsed dock costs only its strip width instead of leaving its full open width
// as dead, unusable space. Clicking anywhere on the bar toggles via onClick.
// (No Q_OBJECT: this TU has no moc — we override virtuals and call a std::function.)
// Defined here (shared, early fragment) so both the 3-D viewer's Scene Objects dock
// (70_window.cpp) and the X,Y plot tool's Object Manager dock (65_xyplot.cpp) fold through
// the SAME mechanism — one dock-fold idiom, not a per-window reimplementation.
struct FoldTitleBar : QWidget {
	QString title;
	bool    folded    = false;
	int     openWidth = 0;            // dock width remembered at fold time, restored on un-fold
	// Open bar's minimum = just its glyphs, the title elided into whatever width is left. Set for the
	// Scene Objects dock, whose opening width (3 cm, objDockOpenWidthPx) is narrower than its title.
	bool    compactMin = false;
	std::function<void()> onClick;
	// Undock / re-dock button, painted at the right end of the OPEN bar (the same glyph and the same
	// job as the "Panels" dock's own float button). A custom title bar widget swallows the press Qt
	// would have turned into a drag, so without this the dock has no undock affordance at all; with
	// it every dock in the window is torn off and put back through ONE function (dockToggleFloat).
	std::function<void()> onFloat;
	QRect   floatRect;                // hit area of that glyph while open (empty when folded)
	// Close button, painted right of the float glyph -- only for a dock that can be closed and opened
	// again from a menu (the Workspace panel). Unset = no glyph, the bar as it always was.
	std::function<void()> onClose;
	QRect   closeRect;
	int glyphsWidth(const QFontMetrics &fm) const {
		return (onFloat ? fm.horizontalAdvance(QString::fromUtf8("\xE2\x9D\x90")) + 12 : 0)
		     + (onClose ? fm.horizontalAdvance(QString::fromUtf8("\xE2\x9C\x95")) + 12 : 0);
	}
	explicit FoldTitleBar(const QString &t, QWidget *parent = nullptr)
		: QWidget(parent), title(t) {
		setCursor(Qt::PointingHandCursor);
		setToolTip("Fold / un-fold this panel");
	}
	QSize sizeHint() const override {
		QFontMetrics fm(font());
		const int thick = fm.height() + 8;                       // strip thickness
		const int along = fm.horizontalAdvance(title) + thick + 12 + glyphsWidth(fm);
		return folded ? QSize(thick, along) : QSize(along, thick);
	}
	QSize minimumSizeHint() const override {
		if (!compactMin || folded) return sizeHint();
		QFontMetrics fm(font());
		const int thick = fm.height() + 8;
		return QSize(fm.horizontalAdvance(QStringLiteral("▾ ")) + 12 + glyphsWidth(fm), thick);
	}
	void mousePressEvent(QMouseEvent *e) override {
		// The float glyph first (it sits inside the bar, so a plain "anywhere folds" test would
		// swallow it), then the fold anywhere else on the bar.
		if (onClose && !folded && closeRect.contains(e->position().toPoint())) { onClose(); return; }
		if (onFloat && !folded && floatRect.contains(e->position().toPoint())) { onFloat(); return; }
		if (onClick) onClick();
	}
	void paintEvent(QPaintEvent*) override {
		QPainter p(this);
		p.setPen(palette().color(QPalette::WindowText));
		QFontMetrics fm(font());
		const QString glyph = folded ? QStringLiteral("▸")  // ▸ folded
									 : QStringLiteral("▾"); // ▾ open
		if (!folded) {
			const int y = (height() + fm.ascent() - fm.descent()) / 2;
			const QString fg = QString::fromUtf8("\xE2\x9D\x90");
			const QString cg = QString::fromUtf8("\xE2\x9C\x95");
			const int fw = onFloat ? fm.horizontalAdvance(fg) + 8 : 0;
			const int cw = onClose ? fm.horizontalAdvance(cg) + 8 : 0;
			const int cgap = onClose ? 4 : 0;
			// Elided to the room left of the float glyph: a no-op at the bar's full sizeHint, and what
			// keeps a compactMin bar readable at a narrower width.
			p.drawText(6, y, fm.elidedText(glyph + " " + title, Qt::ElideRight, width() - 6 - fw - cw - cgap - 8));
			if (onClose) {                                  // close glyph, right end
				closeRect = QRect(width() - cw - 4, 0, cw, height());
				p.drawText(closeRect, Qt::AlignCenter, cg);
			}
			else
				closeRect = QRect();
			if (onFloat) {                                  // undock / re-dock glyph, right end
				floatRect = QRect(width() - fw - 4 - cw - cgap, 0, fw, height());
				p.drawText(floatRect, Qt::AlignCenter, fg);
			}
			else
				floatRect = QRect();
		} else {
			floatRect = QRect();                            // no float glyph on the folded strip
			closeRect = QRect();
			// arrow centred near the top of the vertical strip
			p.drawText(QRect(0, 2, width(), fm.height()), Qt::AlignHCenter, glyph);
			// title rotated to read bottom->top, filling the strip below the arrow
			p.save();
			p.translate(0, height());
			p.rotate(-90);
			p.drawText(QRect(4, 0, height() - fm.height() - 8, width()),
					   Qt::AlignVCenter | Qt::AlignLeft, title);
			p.restore();
		}
	}
};

// THE width the Scene Objects dock opens at: 3 cm on the screen it is on (user's rule: it never opens
// wider). Every place that opens the dock at a width the CODE chooses takes it from here — the first
// content, an un-fold with no remembered width, a park that reveals a folded dock.
static int objDockOpenWidthPx(QWidget *w) {
	QScreen *sc = w ? w->screen() : QGuiApplication::primaryScreen();
	// Qt computes this from the screen's LOGICAL size (size() / physicalSize()), so it is already in the
	// units widget widths are in. Never divide it by devicePixelRatio: at 200% scaling that halved the
	// dock to 1.5 cm.
	double dpi = sc ? sc->physicalDotsPerInchX() : 96.0;
	if (!(dpi > 50.0 && dpi < 600.0)) dpi = sc ? sc->logicalDotsPerInchX() : 96.0;  // a bogus EDID
	return qRound(3.0 / 2.54 * dpi);
}

// A QLabel that opens something on a plain LEFT click — used for the Scene Objects row labels:
// left-clicking the element description pops its properties menu (onClick gets the GLOBAL point).
struct ClickableLabel : QLabel {
	std::function<void(const QPoint&)> onClick;        // LEFT click  -> properties / fold
	std::function<void(const QPoint&)> onRightClick;   // RIGHT click -> context menu (e.g. Save…)
	std::function<void()>              onDoubleClick;  // LEFT double click -> reopen / raise (parked X,Y plots)
	using QLabel::QLabel;
	// A label that answers BOTH gestures cannot act on the first press: opening the properties menu
	// there (a modal exec) eats the second click, so the double-click never arrives — which is exactly
	// why double-clicking a master handle appeared to do nothing. So when both are wired, the single
	// click waits out the double-click interval and is cancelled if the second click lands.
	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && onClick) {
			const QPoint gp = e->globalPosition().toPoint();
			if (!onDoubleClick) { onClick(gp); return; }
			pendingClick = true;
			QTimer::singleShot(QApplication::doubleClickInterval(), this, [this, gp]() {
				if (!pendingClick) return;                  // a double-click took it
				pendingClick = false;
				if (onClick) onClick(gp);
			});
			return;
		}
		if (e->button() == Qt::RightButton && onRightClick) onRightClick(e->globalPosition().toPoint());
		else QLabel::mousePressEvent(e);
	}
	void mouseDoubleClickEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && onDoubleClick) {
			pendingClick = false;                           // cancel the waiting single click
			onDoubleClick();
			return;
		}
		QLabel::mouseDoubleClickEvent(e);
	}
	bool pendingClick = false;
};

// ===== A 3-D CURVE DRAWN AS A TUBE — ONE constructor, ONE look, ONE default thickness =========
// Magnetic field lines (69_magfield.cpp) and satellite orbits (gmtvtk_overlay_tube_h, 90_c_api.cpp)
// are THE SAME OPERATION: a polyline that lives at a real height above the planet, drawn as solid
// geometry so the depth buffer can occlude it against the globe. They therefore share this, rather
// than each configuring a vtkTubeFilter of its own — the second copy was written and immediately
// drifted (8 sides and capping matched, the radius did not: 0.12 world units against the field
// lines' 0.006 Earth radii, i.e. three times too thin to see, reported as "the tubes aren't there").
//
// RADIUS IS IN EARTH RADII, the unit the field-line dialog's own box is labelled in, because that
// is the only unit in which "how thick is this curve" means the same thing on the globe and on the
// flat map. kCurveTubeR is that box's default, so an orbit and a field line come out alike.
static const int    kCurveTubeSides = 8;
static const double kCurveTubeR     = 0.006;     // Earth radii — magfield3d.ui's tubeBox default

static vtkSmartPointer<vtkTubeFilter> makeCurveTube(vtkPolyData *lines, double radius) {
	vtkSmartPointer<vtkTubeFilter> t = vtkSmartPointer<vtkTubeFilter>::New();
	if (lines) t->SetInputData(lines);
	t->SetNumberOfSides(kCurveTubeSides);
	t->CappingOn();
	t->SetRadius(radius);
	return t;
}

// ...and the shading those tubes wear, so one does not end up flatter than the other.
static void curveTubeLook(vtkActor *a) {
	if (!a) return;
	a->GetProperty()->SetAmbient(0.25);
	a->GetProperty()->SetDiffuse(0.8);
}

// A caller-supplied GMTdataset drawn over the surface as lines or points. Each carries
// its own vtkActor so the right-click context menu can retune its colour / line style /
// point size live. Mode: 0 = points, 1 = lines.
struct Overlay {
	vtkSmartPointer<vtkActor> actor;
	int mode = 1;
	vtkSmartPointer<vtkPolyData> baseLine;   // the mapper input polydata (points always; line- or vert-cells per mode)
	vtkSmartPointer<vtkTexture>  stripeTex;  // 1-D stipple texture (kept alive) for dashed/dotted
	int lineStyle = 0;                       // 0 solid, 1 dashed, 2 dotted (so colour edits rebuild it)
	// --- drawn as a TUBE rather than a screen-space line (satellite orbits; the magnetic field
	// lines in 69_magfield.cpp do the same thing with the same filter). 0 = a plain line, which is
	// what every element that does not ask for this keeps. A tube is real 3-D geometry, so it takes
	// perspective and occlusion properly instead of staying a constant-width screen stroke.
	vtkSmartPointer<vtkTubeFilter> tubeFlt;
	double tubeRadius = 0.0;
	// The line width in force when this became a tube. The Width control scales the radius about it
	// (overlaySetLineWidth, 50_scene.cpp), so the default width gives back the default thickness.
	double tubeRefWidth = 0.0;
	// HOW FAR ABOVE THE SURFACE this line's highest vertex sits, in world units. Only the globe's
	// clip plane reads it: that plane is positioned at the sphere's CENTRE, which is the true limb
	// for something lying ON the skin but cuts a raised line off early — an orbit at 420 km is still
	// in view well past the ground horizon. Anything that stays on the surface leaves this 0 and is
	// clipped exactly as before.
	double clipLift = 0.0;
	std::string name;                        // label shown in the Scene Objects panel
	std::string srcSrs; std::vector<double> srcXY;  // the system its x,y were drawn in + those x,y (2 per vertex), kept the first time the window changes system under it (sceneRecrossVectors)
	bool   realZ = false;                    // the vertices carry a real elevation, not a flat z=0 map
	                                          // annotation -- i.e. this line is CLAMPED TO THE SURFACE
	                                          // (a coastline/border draped on the relief, a draped track,
	                                          // a depth-bearing point cloud). Such a line is real 3-D
	                                          // geometry and must be OCCLUDED by terrain in front of it,
	                                          // exactly like a solid3D symbol: applyVectorStacking keeps it
	                                          // out of the depth-cleared overlay layer in 3-D. Computed in
	                                          // addOverlay from the z's themselves, so no caller can forget
	                                          // to declare it and none has to be taught a new argument.
	// CLAMPED TO THE GROUND, as a user choice rather than a property of the source: every vertex takes
	// the height of the surface under its own x,y. An x,y (lon,lat) dataset has no elevation of its own
	// — a coastline, an imported track, a plotted boundary — so on a 3-D relief or a globe it either
	// lies flat at z = 0 and cuts through mountains, or it drapes. Both are wanted, so it is a toggle
	// on the element's own handle. `zClampSave` is the z it had BEFORE the first clamp, so unclamping
	// restores the source data exactly instead of guessing zero.
	bool   clamped = false;
	std::vector<double> zClampSave;
	// THE DRAPE a clamped line is DRAWN with (lineDrapeBuild, 55_lineprops.cpp). `baseLine` keeps its
	// own vertices (picking, labels, per-vertex info and the unclamp all index them); what the mapper
	// shows is this copy: the same vertices FIRST (same ids), plus one vertex wherever the line crosses
	// a cell edge of the grid, every height read off the TILES ON SCREEN — not the full-res grid,
	// which the LOD only shows when zoomed right in. A height from the grid against a coarser mesh is
	// what left a draped coastline floating or buried once the zscale magnified the difference.
	vtkSmartPointer<vtkPolyData> drapePD;
	std::vector<vtkIdType> drapeSrc;         // per ADDED vertex (id >= baseLine's count): its segment's start vertex
	std::vector<float>     drapeZ0;          // per drape vertex: the height where no tile covers it
	vtkMTimeType drapeSrcMTime = 0;          // baseLine's MTime the drape was built from
	const void  *drapeRoot = nullptr;        // the pyramid it was built against
	size_t       drapeSig = 0;               // the on-screen tile set its heights were read from
	int          freeOwner = -2;             // clamped: the layer it belonged to before the ground's took it (-2 = none did)
	int    stack = 0;                       // draw-order rank in the shared vector pile (higher = on top)
	std::vector<int> segoff;                 // per-segment start offsets (nseg+1 entries) -> rebuild cells on line<->points toggle
	int    nseg = 0;                         // segment count (segoff has nseg+1 entries)
	std::string groupName;                   // Scene Objects group tag ("" = top-level, ungrouped); overlays
	                                          // sharing a non-empty groupName fold under ONE collapsible parent
	                                          // row in rebuildSceneObjects (e.g. Geography > Plate boundaries'
	                                          // 7 boundary-type layers under "Plate boundaries PB")
	std::vector<std::string> info;           // per-SEGMENT hover text (nseg entries, line mode only); empty =
	                                          // no hover info. Looked up by pickOverlayInfoAt via pickOverlayAt's
	                                          // segment index -- same hit-test the context-menu path already uses.
	std::vector<std::string> vertexInfo;     // per-VERTEX hover text (npts entries, line OR points mode); empty =
	                                          // no per-vertex info. The finer-grained twin of `info` above -- a
	                                          // dropped "x y text" table's own gmtread .text column (drop.jl's
	                                          // `_ds_vertex_texts`), one string per point, 1:1 with baseLine's
	                                          // vtkPoints. pickOverlayInfoAt checks this FIRST (via pickOverlayAt's
	                                          // vertex index), falling back to per-segment `info` otherwise.
	bool labelsShown = false;                 // "Show point labels" toggle (55_lineprops.cpp): billboard text
	                                          // labels built from vertexInfo, same mechanism city names use
	                                          // (gmtvtk_add_texts_h). Tracks whether they are currently added.
	bool namesShown = false;                  // "Show names" toggle: ONE billboard label per SEGMENT, at that
	                                           // segment's centroid, carrying its own `info` text (a GADM
	                                           // province, a plate-boundary name). Same billboard mechanism
	                                           // as the per-vertex labels above — a different anchor, not a
	                                           // different kind of label.
	std::string namesGroup;                   // text group tag for those ("<name> (names)").
	std::string labelsGroup;                  // text group tag for the toggled labels (lazily set to
	                                          // "<name> (labels)"), so gmtvtk_remove_overlay_group_h can erase
	                                          // just them without touching this overlay itself.
	std::vector<double> interiorXYZ;         // SHAPENC "bounded ensemble" (OUT polygon + hidden point swarm,
	                                          // Mirone convention): the swarm's x,y,z, stashed here at add-time
	                                          // instead of being added to the scene -- empty = not a bounded
	                                          // OUT polygon, no "Plot interior points" menu item.
	bool interiorAdded = false;              // true once "Plot interior points" has added the swarm as its
	                                          // own overlay (that overlay then owns its own Scene Objects row,
	                                          // checkbox and Delete -- no separate toggle state needed here).
	bool isShapencBoundary = false;          // a SHAPENC OUT/IN polygon (drop.jl's _add_shapenc_bounded):
	                                          // a coverage boundary, not a measurable line -- suppresses
	                                          // "Line length…"/"Azimuth…"/"Convert to points" in its context
	                                          // menu (same kind of source-intrinsic distinction as Polygon's
	                                          // isFault/isSlip/nestKind, not a per-call-site special case).
	bool isShapencInteriorPoints = false;    // the points overlay "Plot interior points" itself added (its
	                                          // OWN row, not the OUT polygon it came from) -- adds "Quick
	                                          // grid" (Auto/Set increments…, gridding not implemented yet)
	                                          // and "Point cloud view" (real 3-D, view_points) to its menu.
	// Display-only holes for annotations (Grid Tools > Contours). `gapAnchors` are GLOBAL vertex
	// indices where a label sits; `gapHalfPx` is how far the hole reaches each side of one, in SCREEN
	// PIXELS. Kept in pixels, not world units, so the hole can be re-cut whenever the zoom changes and
	// stay exactly as wide as the (screen-constant) label that sits in it. The points and segment
	// offsets are never touched — only the drawn line cells (overlayRebuildGapCells, 50_scene.cpp).
	std::vector<int> gapAnchors;
	double gapHalfPx = 0.0;
	// This line stands for ONE value of the window's grid (a contour level), so colouring it through
	// the grid's own colormap is meaningful. Set by Grid Tools > Contours; it is what puts "Color by
	// grid colormap" on the group's properties menu, instead of the menu having to recognise the
	// group by name.
	bool cptColorable = false;
	// FILLED: the same actor also paints the area its rings enclose (overlayBuildFill, 50_scene.cpp),
	// even-odd over every segment, so a ring inside a ring is a hole. One actor, so colour, opacity,
	// visibility, VE, the globe and the vector pile treat outline and fill as one element.
	bool filled = false;
	// A Vector Wizard product: the key Julia keeps its trace under (src/vectorwizard.jl), so its menu can
	// offer "Save as SVG / EPS / PDF / DEF…" of that trace. Empty = not one. A key, not the name: a rename
	// must not orphan it.
	std::string vwKey;
	bool noFill = false;                     // suppresses ONLY "Fill polygons": set by the MB-System swath
	                                          // tracks (mbHostAddTrack), a ship's track is never an area
	std::string mbNav;                       // an MB-System navigation track (or its swath bounds): the name the
	                                          // track was given when mbHostAddTrack laid it here, which is how
	                                          // mbgrdviz knows it (a later Rename does not orphan it). Non-empty
	                                          // puts the "MB-System" submenu (the Action menu's editors) on its
	                                          // row and on its group's handle. "" = not a track.
	std::string mbFile;                      // the swath file of a track no mbgrdviz knows (a swath cloud's
	int mbFormat = 0;                        // navigation, gmtvtk_mb_cloud_nav_h) and its MBIO format: the
	                                          // "MB-System" submenu opens the editors on it. "" = mbgrdviz's
	// A tool's GUIDE line that the tool's dialog can be pointed at (Satellite > SWOT's swath edges):
	// `pickTool` names the dialog, `pickVerb` the request it is sent, `pickLabel` the menu item that
	// sends it (g_overlayToolPick, 55_lineprops.cpp). Set by gmtvtk_overlay_set_tool_pick_h. Non-empty =
	// a guide, not data: its menus drop "Clamp to ground", "Fill polygons" and "Show names".
	std::string pickTool, pickVerb, pickLabel;
	// A lon/lat BOX this line stands for (Tools > Geocoder's place rectangle): its menu offers the Tiles
	// Tool opened on it (tilesToolOpenOn, 70_window.cpp). Set by gmtvtk_overlay_set_tiles_box_h.
	bool hasTilesBox = false;
	double tilesBox[4] = {0, 0, 0, 0};       // W, E, S, N in degrees
	// The same box, offered as "Get me a background" while the window shows no raster (a field polygon
	// loaded into an empty window, RemoteS HLS). Set by gmtvtk_overlay_set_background_box_h.
	bool tilesBackground = false;
	std::vector<unsigned char> segRGB;       // ONE COLOUR PER SEGMENT (nseg*3, 0..255) drawn instead of the line
	                                          // colour; empty = the line colour (overlaySetSegColors, 55_lineprops.cpp)
	bool riverNet = false;                   // a RIVER NETWORK (Drainage analysis' streams, one segment per
	                                          // reach): the menu offers saving the right-clicked river with
	                                          // all its upstream reaches (riverSaveUpstream, 55_lineprops.cpp)
	std::string coastRes;                    // a GSHHG COASTLINE's resolution letter (l/i/h/f/c/a), set by
	                                          // gmtvtk_overlay_set_coastres_h. Non-empty = the line menu offers
	                                          // "Mask > Land/Ocean" (grdlandmask at this same resolution).
	bool noConvertToPoints = false;         // suppresses ONLY "Convert to points"/"Convert to line" in the
	                                          // context menu, unlike isShapencBoundary which also drops
	                                          // "Line length…"/"Azimuth…" -- for lines where scattering to
	                                          // points makes no sense but length/azimuth still does (e.g.
	                                          // Geography > Magnetic isochrons > GPlates).
	bool zIsPlaceholder = false;             // true when the caller's source data was 2-column (x,y only)
	                                          // and z=0 was a stored-geometry placeholder, NOT real data --
	                                          // showLineDataTable (55_lineprops.cpp) must not invent/show a Z
	                                          // column for these (e.g. Magnetic isochrons > GPlates, a 2-col
	                                          // GPlates export). Default false preserves existing overlays'
	                                          // "always show Z" behaviour (coastlines/plate boundaries/...)
	                                          // until each is confirmed to genuinely have no z of its own.
	// The overlay's OWN DATA, one row per vertex, exactly as the source table had it -- every column,
	// under its own name (gmtvtk_overlay_set_table_h). A dropped table can be far wider than the three
	// coordinates that get plotted (x y z mag date …), and "Show data table" must show WHAT THE DATA
	// IS, not the three numbers the renderer happened to need. Empty = no table was supplied, and the
	// dialog falls back to the plotted coordinates. Same pair, same meaning, as SymbolLayer's.
	std::vector<std::string> dataHdr;
	std::vector<std::vector<std::string>> dataRows;
	bool noDataTable = false;                // suppresses "Show data table…" entirely -- for overlays whose
	                                          // per-vertex table is meaningless to the user (e.g. Geophysics >
	                                          // Magnetics > Import *.gmt/*.nc cruise tracks: thousands of raw
	                                          // nav fixes, no useful per-row content). Default false preserves
	                                          // every existing overlay's table.
	// Owner layer: see Curtain::veOwner. THIS element's VE, nobody else's.
	int veOwner = -1;                        // == kAxesOwnerBase
};

// GMT's vector attributes (the -Sv/-SV modifiers) of an arrow. THE arrow (arrowParts, below)
// draws from these; the defaults are the X,Y plot's arrow — one filled head at the end, sized from the pen.
enum ArrowHeadKind { AH_None, AH_Arrow, AH_Open, AH_Inverted, AH_OpenInverted, AH_Circle, AH_Square, AH_Terminal };
struct ArrowStyle {
	int    head[3]   = { AH_None, AH_Arrow, AH_None };  // at the begin (+b), the end (+e), the middle (+m)
	int    side[3]   = { 0, 0, 0 };                     // 0 the whole head, +1 its left half (+l), -1 its right (+r)
	bool   midReverse = false;                          // +mr: the middle head points back to the begin
	double lengthPt  = 0.0;                             // head length, points; 0 = from the pen (3*max(2.5,w)+4 px)
	double headFrac  = 0.0;                             // > 0: head length as this fraction of the arrow instead
	                                                    // (a scaled vector field's heads grow with its arrows)
	double halfWidth = 0.35;                            // head half-width / length = tan(apex angle (+a) / 2)
	double shape     = 0.0;                             // +h, -2..2: how far the head's back is pulled to its tip
	bool   fill      = true;                            // +g / +g-
	bool   fillPen   = true;                            // the fill is the pen's colour …
	double headRGB[3] = { 0.0, 0.0, 0.0 };              // … or this one
	bool   outline   = false;                           // +p: the head outlined with the pen
	double trimPt[2] = { 0.0, 0.0 };                    // +t: the arrow shortened at its begin / end, points
};

// THE arrow, everywhere one is drawn: the X,Y plot's feather/compass/biplot arrow series (vtkXYShapePlot
// kind 11) and its legend, its annotation arrows (xyAnnotPaint), the map's drawn arrows (85_polygon.cpp),
// every vector field's arrow glyph (arrowGlyphPD, 50_scene.cpp: grdvector, the arrow-field import) and
// the Fault plane demo's slip arrows (68_faultdemo.cpp). On a chart or a drawn arrow it is worked
// out in a plane of screen PIXELS, so neither unequal axis scales nor a zoom bend or resize it. The tip
// is at (tx,ty), the tail at (fx,fy); `penW` is the line width and `scale` the pixels per unit of both
// (a HiDPI ratio). By default (ArrowStyle()) the head is a filled triangle 3*max(2.5, penW)+4 long and
// 0.35 of that wide each side, never longer than 0.6 of the shaft (0.4 with heads at both ends); the
// shaft stops at the head's base, so a thick pen never pokes out past the tip. False when tip and tail
// coincide.
//
// The whole arrow, every GMT vector attribute (ArrowStyle, 10_geometry.cpp): `fills` are the filled
// shapes (heads), `strokes` the open polylines drawn with the pen (open heads, terminal lines, head
// outlines), s0->s1 the shaft once heads and trims have taken their share. `ptToPx` turns the style's
// points (head length, trims) into the same pixels. An explicit head length is still capped by the shaft.
typedef std::array<double,2> AP2;
struct ArrowParts { std::vector<std::vector<AP2>> fills, strokes; AP2 s0, s1; };
static bool arrowParts(double tx, double ty, double fx, double fy, double penW, double scale, double ptToPx,
                       const ArrowStyle &st, ArrowParts &out) {
	out.fills.clear(); out.strokes.clear();
	const double dx = tx - fx, dy = ty - fy, len = std::hypot(dx, dy);
	if (!(len > 0.0)) return false;
	const double ux = dx / len, uy = dy / len;
	const double tb = std::max(0.0, st.trimPt[0]) * ptToPx, te = std::max(0.0, st.trimPt[1]) * ptToPx;
	const double L = len - tb - te;
	if (!(L > 0.0)) return false;                                      // trimmed away
	const AP2 B = { fx + ux * tb, fy + uy * tb }, E = { tx - ux * te, ty - uy * te };
	const int nEnds = (st.head[0] != AH_None) + (st.head[1] != AH_None);
	const double hl = (st.headFrac > 0.0) ? st.headFrac * len
	                : (st.lengthPt > 0.0) ? st.lengthPt * ptToPx : (3.0 * std::max(2.5, penW) + 4.0) * scale;
	const double h = std::min(hl, (nEnds > 1 ? 0.4 : 0.6) * L);       // a short shaft: smaller heads
	const double w = h * std::max(0.0, st.halfWidth), shape = std::clamp(st.shape, -2.0, 2.0);
	// One head at P pointing along (ddx,ddy): adds its pieces and returns how far back from P the
	// shaft has to stop.
	auto head = [&](const AP2 &P, double ddx, double ddy, int kind, int side) -> double {
		const double nx = -ddy, ny = ddx;                              // to the head's left
		auto at = [&](double back, double left) -> AP2 { return { P[0] - back * ddx + left * nx, P[1] - back * ddy + left * ny }; };
		const bool L = side >= 0, R = side <= 0;                        // which halves
		std::vector<AP2> poly;
		double cut = 0.0;
		switch (kind) {
		case AH_Arrow: case AH_Inverted: {
			const bool inv = kind == AH_Inverted;                       // inverted: the base at P, the tip inside
			const double back = h * (1.0 - 0.5 * shape);               // where the back's middle sits
			const AP2 tip = inv ? at(h, 0.0) : P, mid = inv ? at(h - back, 0.0) : at(back, 0.0);
			const AP2 bl = inv ? at(0.0, w) : at(h, w), br = inv ? at(0.0, -w) : at(h, -w);
			poly.push_back(tip);
			if (L) poly.push_back(bl);
			if (shape != 0.0 || !(L && R)) poly.push_back(mid);
			if (R) poly.push_back(br);
			cut = inv ? 0.0 : std::max(0.0, back);
			break;
		}
		case AH_Open:
			out.strokes.push_back({});
			if (L) out.strokes.back().push_back(at(h, w));
			out.strokes.back().push_back(P);
			if (R) out.strokes.back().push_back(at(h, -w));
			return 0.0;
		case AH_OpenInverted:
			out.strokes.push_back({});
			if (L) out.strokes.back().push_back(at(0.0, w));
			out.strokes.back().push_back(at(h, 0.0));
			if (R) out.strokes.back().push_back(at(0.0, -w));
			return 0.0;
		case AH_Circle:
			for (int k = 0; k <= ((L && R) ? 35 : 36); ++k) {           // a whole circle never repeats its start
				const double a = (L && R ? 2.0 : 1.0) * vtkMath::Pi() * k / 36.0 + (L && R ? 0.0 : R ? vtkMath::Pi() : 0.0);
				poly.push_back(at(-w * std::cos(a), w * std::sin(a)));
			}
			cut = st.fill ? w : 0.0;
			break;
		case AH_Square:
			poly = { at(-w, L ? w : 0.0), at(w, L ? w : 0.0), at(w, R ? -w : 0.0), at(-w, R ? -w : 0.0) };
			cut = st.fill ? w : 0.0;
			break;
		case AH_Terminal:
			out.strokes.push_back({ at(0.0, L ? w : 0.0), at(0.0, R ? -w : 0.0) });
			return 0.0;
		default:
			return 0.0;
		}
		if (st.fill) out.fills.push_back(poly);
		if (st.outline || !st.fill) {                                  // +p (an unfilled head is its outline)
			out.strokes.push_back(poly);
			out.strokes.back().push_back(poly.front());
		}
		return cut;
	};
	const double cb = head(B, -ux, -uy, st.head[0], st.side[0]);
	const double ce = head(E,  ux,  uy, st.head[1], st.side[1]);
	if (st.head[2] != AH_None) {
		const AP2 M = { 0.5 * (B[0] + E[0]), 0.5 * (B[1] + E[1]) };
		const double r = st.midReverse ? -1.0 : 1.0;
		head({ M[0] + r * ux * 0.5 * h, M[1] + r * uy * 0.5 * h }, r * ux, r * uy, st.head[2], st.side[2]);   // centred on the middle
	}
	out.s0 = { B[0] + ux * cb, B[1] + uy * cb };
	out.s1 = { E[0] - ux * ce, E[1] - uy * ce };
	return true;
}

// An arrow's lengths are given in points; on screen a point is 96/72 logical px, times the HiDPI `scale`.
static double arrowPtToPx(double scale) { return scale * 96.0 / 72.0; }

// An ArrowStyle as text and back — THE one spelling of an arrow's attributes wherever they leave the
// viewer: session files, the X,Y window's state that Plot with GMT.jl reads, the map arrows' get/set.
// 19 numbers: headB headE headM sideB sideE sideM midReverse lengthPt headFrac halfWidth shape fill
// fillPen r g b outline trimB trimE (the host's `_gmt_arrow_mods` reads the same order).
static std::string arrowStyleText(const ArrowStyle &a) {
	char b[512];
	snprintf(b, sizeof b, "%d %d %d %d %d %d %d %.10g %.10g %.10g %.10g %d %d %.10g %.10g %.10g %d %.10g %.10g",
	         a.head[0], a.head[1], a.head[2], a.side[0], a.side[1], a.side[2], a.midReverse ? 1 : 0,
	         a.lengthPt, a.headFrac, a.halfWidth, a.shape, a.fill ? 1 : 0, a.fillPen ? 1 : 0,
	         a.headRGB[0], a.headRGB[1], a.headRGB[2], a.outline ? 1 : 0, a.trimPt[0], a.trimPt[1]);
	return b;
}
static bool arrowStyleParse(ArrowStyle &a, const std::string &t) {
	double v[19];
	const char *p = t.c_str();
	for (double &x : v) {
		char *end = nullptr;
		x = std::strtod(p, &end);
		if (end == p) return false;                            // fewer than 19 numbers: not a style
		p = end;
	}
	for (int k = 0; k < 3; ++k) {
		a.head[k] = std::clamp((int)v[k], (int)AH_None, (int)AH_Terminal);
		a.side[k] = v[3 + k] > 0 ? 1 : v[3 + k] < 0 ? -1 : 0;
	}
	a.midReverse = v[6] != 0;  a.lengthPt = v[7];  a.headFrac = v[8];  a.halfWidth = v[9];  a.shape = v[10];
	a.fill = v[11] != 0;  a.fillPen = v[12] != 0;
	a.headRGB[0] = v[13];  a.headRGB[1] = v[14];  a.headRGB[2] = v[15];
	a.outline = v[16] != 0;  a.trimPt[0] = v[17];  a.trimPt[1] = v[18];
	return true;
}

// A generic SCREEN-CONSTANT symbol layer (volcanoes, seismicity, cities, …): N glyphs of one
// shape (GMT symbol code) stamped at N points by a vtkGlyph3D. The glyph source is a UNIT shape
// in the XY plane (radius 0.5); a per-frame observer rescales `glyph->SetScaleFactor` so the
// on-screen size stays `sizePx` pixels at any zoom (same camera math the gizmo uses). Point
// positions are pre-baked with the surface's xfac (x*xfac) so the glyph itself is NOT distorted;
// the actor carries only the z scale (1,1,zfac*ve) so symbols ride VE like the other overlays.
// Solid 3-D glyphs ("o" sphere / "u" cube) are a true volume, not flat in Z like the rest — the
// actor's (1,1,zfac*ve) scale would otherwise squash them into a near-zero-height pancake (zfac
// converts metres to degree-equivalent world units, typically ~1e-5), so their unit SOURCE is
// pre-scaled by `zfix` (Z *= 1/(zfac*ve), updated per-frame in symbolRescaleCB) to cancel that
// factor out before the actor re-applies it — net effect: the glyph reads as a true screen-
// constant-size ball/box in every axis, same as X/Y, while its CENTRE still sits at the real
// VE-scaled depth.
struct SymbolLayer {
	vtkSmartPointer<vtkActor>   actor;
	vtkSmartPointer<vtkGlyph3D> glyph;       // flat glyphs only: source(unit shape)+input(points); CPU-duplicates
	                                          // the source mesh per point, fine for small/flat shapes but O(N*mesh)
	                                          // memory — NOT used for solid3D (see glyphMapper).
	vtkSmartPointer<vtkGlyph3DMapper> glyphMapper;  // solid3D (sphere/cube) only: GPU-instanced glyphing —
	                                          // renders the SAME small source mesh N times without ever building
	                                          // one combined N*mesh polydata on the CPU. A large seismicity
	                                          // catalog (tens of thousands of events) with vtkGlyph3D's real
	                                          // per-event sphere tessellation was the actual "spheres are slow"
	                                          // bottleneck (point clouds bypass this entirely — just vertices).
	vtkSmartPointer<vtkTransform> zfix;             // solid3D only: Z-cancelling pre-transform on the source
	vtkSmartPointer<vtkTransformPolyDataFilter> zfixFilter;  // solid3D only: applies `zfix` to the unit source
	double sizePx = 8.0;                      // requested on-screen size in PIXELS
	vtkSmartPointer<vtkPolyData> customGlyph; // an EXTERNAL 3-D model loaded as this layer's glyph
	                                           // ("Symbol > Load 3-D model…"), already normalised to the
	                                           // unit contract (centred, longest side 1). When set it
	                                           // REPLACES makeSolidGlyph's shape in symbolSetPipeline —
	                                           // the size, colour and placement rules are untouched.
	std::string customGlyphPath;              // where it came from, for the menu's own label
	// FLOORS for a world-sized body, so it never draws thinner than the line it stands on. A
	// spacecraft is a real object and its size is in world units, but a track is drawn EITHER as a
	// tube (world) OR, once that tube goes sub-pixel, as a screen-width line (pixels) — at a
	// geostationary zoom the ring is a 10 px stroke while a 400 km body is 4 px, and the thing the
	// stroke is about becomes a speck on it. Both floors are carried because the two are not
	// comparable until the frame's world-per-pixel is known (symbolRescaleCB does that comparison).
	double worldMinWorld = 0.0;               // >= this many world units (twice the tube's diameter)
	double worldMinPx    = 0.0;               // …and >= this many pixels (twice the line's width)
	double worldSize = 0.0;                   // > 0: the glyph is a WORLD-SIZED BODY of this diameter in
	                                           // world units, so it grows and shrinks with zoom like the
	                                           // terrain it stands on — a spacecraft is an OBJECT in the
	                                           // scene, not a map marker. 0 = the screen-constant rule
	                                           // every other layer uses (symbolRescaleCB reads it).
	bool   filled = true;                     // filled polygon glyph (fill+edge) vs open line glyph (edge only)
	bool   solid3D = false;                   // the pipeline it is running RIGHT NOW: true = sphere/cube volume
	bool   wantSolid = false;                 // what it was ASKED for ("o"/"u"): a volume in 3-D, and its FLAT
	                                           // counterpart (circle/square) on a flat-2-D map — a sphere is a
	                                           // 3-D thing and a top-down map has no third dimension to show it
	                                           // in. symbolApplyKind flips solid3D between the two live.
	int    wantFilled = 1;                    // the `filled` flag AS REQUESTED, before an open glyph overrides it
	double fillRGB[3] = { 1.0, 1.0, 0.0 };    // the layer's colours / edge width, kept so the pipeline can be
	double edgeRGB[3] = { 0.0, 0.0, 0.0 };    // rebuilt (2-D <-> 3-D, shape change) without losing them
	double edgeWidth = 1.0;
	std::string sym  = "c";                   // GMT symbol code (for the Scene Objects label / properties)
	std::string name;                         // label shown in the Scene Objects panel
	std::vector<std::string> info;            // per-point hover text (multi-line); empty = no hover info
	int    stack = 0;                          // draw-order rank in the shared vector pile (higher = on top)
	bool   oneShot = false;                   // placed by the Symbols draw tool: exactly ONE point, whole-
	                                           // layer double-click-then-drag moves that single point
	                                           // (see symLayerDrag) — false for batch layers (volcanoes etc)
	bool   tideGauge = false;                 // a VIRTUAL TIDE GAUGE (Tsunamis > Plot virtual tide gauges): the
	                                           // NSWING dialog collects every visible one as its maregraph
	                                           // positions, in memory ("In memory location"), never a file
	// The layer's OWN DATA, one row per point: what the thing IS (a catalog's lon/lat/depth/mag/date),
	// supplied by whoever plotted it (gmtvtk_symbol_set_table_h). "Show data table" shows THIS —
	// never a graphical property like the on-screen symbol size, which is not data.
	std::vector<std::string> dataHdr;         // column names; empty = the layer carries no data table
	std::vector<std::vector<std::string>> dataRows;   // npts rows, each dataHdr.size() fields
	std::vector<double> zOrig;                // the z each point was PLOTTED at (a seismicity hypocentre).
	                                           // Flat 2-D writes 0 into the points and 3-D writes these
	                                           // back (symbolApplyZ) — the depth is never lost, and the
	                                           // glyph's colour/lighting/size are never touched to fake it.
	std::vector<double> xyOrig;               // the TRUE lon/lat each point was plotted at, 2 per point.
	std::string srcSrs; std::vector<double> srcXY;  // the system its x,y were drawn in + those x,y (2 per vertex), kept the first time the window changes system under it (sceneRecrossVectors)
	                                           // The points themselves carry x already multiplied by xfac,
	                                           // which is a FLAT-map quantity; the globe needs the real
	                                           // lon/lat to put the point on the sphere (symbolApplyZ).
	ArrowStyle arrow;                         // ARROW layers only: the glyph's GMT vector attributes (arrowGlyphPD)
	std::vector<double> uvOrig;               // ARROW layers only: each point's (east, north) vector, 2 per
	                                           // point, exactly as plotted. The drawn orientation ("symVec")
	                                           // is (u, v, 0) on a map and the same vector turned into the
	                                           // point's local east/north frame on the globe (symbolApplyZ).
	                                           // Empty = not an arrow layer: nothing is oriented.
	std::vector<char> arrowGrounded;          // ARROW layers: 1 where the point's z was taken off the relief
	                                           // (its source had none) and must be re-taken when the arrow
	                                           // length changes (arrowRegroundLayer, 90_c_api.cpp).
	int    posMode = 0;                       // which state the points are in right now: 0 = 3-D (real
	                                           // depth), 1 = flat 2-D (z zeroed), 2 = globe (on the sphere)
	double posVE   = 0.0;                     // the drawn z scale (zfac*ve) the GLOBE positions were built
	                                           // with — there the exaggeration is baked into the radius, so
	                                           // a VE change has to move the points. -1 forces a rebuild.
	// Owner layer: see Curtain::veOwner. THIS element's VE, nobody else's.
	int veOwner = -1;                        // == kAxesOwnerBase
};

// SymbolLayer carries exactly ONE of glyph (flat shapes) / glyphMapper (solid3D sphere/cube) — every
// generic per-layer feature (hover data table, point editing, shape-menu, colour recolouring) goes
// through these two accessors instead of hard-coding `sl.glyph`, so it works for both pipelines.
static vtkPolyData *symInputPD(SymbolLayer &sl) {
	if (sl.glyphMapper) return vtkPolyData::SafeDownCast(sl.glyphMapper->GetInput());
	if (sl.glyph)       return vtkPolyData::SafeDownCast(sl.glyph->GetInput());
	return nullptr;
}
static vtkPolyData *symSourcePD(SymbolLayer &sl) {
	if (sl.glyphMapper) return sl.glyphMapper->GetSource(0);
	if (sl.glyph)       return vtkPolyData::SafeDownCast(sl.glyph->GetSource());
	return nullptr;
}
static void symTouchSource(SymbolLayer &sl) {         // mark the glyph pipeline dirty after an in-place edit
	if (sl.glyphMapper) sl.glyphMapper->Modified();
	if (sl.glyph)       sl.glyph->Modified();
}

// Moment magnitude of a fault from its size: M0 = mu·L·W·slip (mu in 1e10 Pa, L/W in km -> m, slip
// in m), Mw = (2/3)·log10(M0) − 6.07. THE Mw of the app: the "Vertical elastic deformation" dialog
// (70_window.cpp) and the Fault plane demo (68_faultdemo.cpp) both call it. NaN unless L, W, slip
// and mu are all positive.
static double faultMomentMagnitude(double L, double W, double slip, double mu) {
	if (!(L > 0 && W > 0 && slip > 0 && mu > 0)) return std::numeric_limits<double>::quiet_NaN();
	const double M0 = mu * 1e10 * (L * 1e3) * (W * 1e3) * slip;     // N·m
	return (2.0 / 3.0) * std::log10(M0) - 6.07;
}

// THE size of ONE symbol, on screen, in px: the layer's base size times THAT point's own factor (the
// "symScale" array a scaled layer carries — see symbolSetPipeline). `sl.sizePx` alone is the base,
// which on a scaled layer is the size of the BIGGEST symbol only; reading it per point is what makes
// a magnitude-scaled catalog report and behave as what it actually draws. Every reader of "how big
// is this symbol" goes through here — the pick tolerances, the properties dialog, the data table.
static double symPointSizePx(SymbolLayer &sl, vtkIdType i) {
	vtkPolyData *pd = symInputPD(sl);
	vtkDataArray *sc = pd ? pd->GetPointData()->GetArray("symScale") : nullptr;
	if (!sc || i < 0 || i >= sc->GetNumberOfTuples()) return sl.sizePx;   // unscaled layer: one size
	const double f = sc->GetComponent(i, 0);
	return (f > 0.0) ? sl.sizePx * f : sl.sizePx;
}

// A Fledermaus-style vertical "curtain": a textured wall hung along an XY track.
struct Curtain {
	vtkSmartPointer<vtkActor> actor;
	std::string name;                        // label shown in the Scene Objects panel
	// A PICTURE SHEET (gmtvtk_add_image_sheet_h): a flat textured quad, e.g. one scene quicklook of a
	// tool dialog stack. `groupName` = the stack it belongs to (its master row, removed together);
	// `pickTool`/`pickVerb` = the dialog a plain click on it is sent to, with picked=<name>.
	std::string groupName, pickTool, pickVerb;
	double sheetZ = 0.0;                     // a sheet: its height (TRUE z), what its stack slider compares
	std::vector<unsigned char> sheetAlpha;   // a sheet: its picture's alpha (row 0 = bottom), so a click on a
	int sheetAW = 0, sheetAH = 0;            // see-through part goes on to the sheet below
	// THE LAYER THIS ELEMENT BELONGS TO: the ExtraObj::tag of the grid that was ACTIVE when it was
	// created, or kAxesOwnerBase for the base relief. It is the ONLY exaggeration this element is ever
	// drawn with (layerZScale) -- no other layer's VE can reach it. Same field, same meaning, on every
	// map-space element (Overlay, Curtain, Polygon, SymbolLayer, TextLabel, MecaBall), so "whose VE
	// scales this?" has ONE answer and ONE lookup for all of them (SACRED_LAW.md).
	int veOwner = -1;                        // == kAxesOwnerBase
};

// An INDEXED image's palette, as a colour bar. The palette IS the legend — one labelled block per
// class (K-means classification's classes, or any indexed raster's colour table), which is why the
// bar is DISCRETE and its labels are the pixel VALUES, not interpolated tick numbers. Carried by
// whichever object holds the image: `Scene::palette` for a window's primary image, `ExtraObj::palette`
// for a dropped/derived one. `n == 0` = this object is not an indexed image and has no legend.
// A colour bar's two axis labels, as GMT's colorbar names them: `x` runs ALONG the bar (-Bx+l, the
// quantity), `y` sits at its top end (-By+l, the unit). Owned by whatever owns the bar — every grid
// layer, an indexed image's legend, each Aquamoto side — set from its Color Bar row's "Labels…",
// drawn by buildColorbar and handed to the GMT.jl script's colorbar call.
// The two fonts the bar is written with, as GMT names them: `labFont` for the two axis labels
// (FONT_LABEL), `annFont` for the tick numbers / class values (FONT_ANNOT_PRIMARY). Same owner, so a
// layer keeps its own fonts through every rebuild of the one bar. Defaults = what the bar always drew.
struct BarFont {
	std::string family = "Arial";            // VTK's freetype faces: Arial / Courier / Times
	int    size = 10;                        // VTK font size (screen-constant)
	double color[3] = { 0.9, 0.9, 0.9 };
	bool   bold = false, italic = false;
};
struct BarLabels {
	std::string x, y;
	BarFont labFont{ "Arial", 12 };          // the axis labels
	BarFont annFont;                         // the annotations (tick numbers)
};

struct PaletteLegend {
	vtkSmartPointer<vtkLookupTable> lut;
	int  n = 0;
	bool show = true;                        // the Color Bar row's per-object "want it shown" intent
	BarLabels lab;                           // its axis labels
	// Optional NAMES of the pixel values (gmtvtk_image_set_class_names_h), entry k = value k: the short
	// one labels value k's block on the colour bar, the long one goes into the hover readout.
	std::vector<std::string> shortName, longName;
	// A GREY RAMP (a single-band quantity drawn grey: a 16-bit satellite band, a thermal channel), not
	// class colours: its Color Bar row offers the colormaps a grid's does, `cptName` is the one in use,
	// and `greySrc` is the image's own one-byte texture input, kept to colour from (and to put back).
	bool ramp = false;
	std::string cptName;
	vtkSmartPointer<vtkImageData> greySrc;
};

// ============================ AxesSet =======================================
// SACRED_LAW.md "Raster-own-axes law", in its final and absolute form: EACH RASTER HAS ITS OWN
// AXES. PERIOD. Not one shared window cube re-framed to whoever loaded last -- a real, separate
// set of axes OWNED BY the raster's own master handle container: its own cube, its own tick
// marks, its own X/Y/Z number billboards, its own axis-name titles, and its own FRAME (the true
// data limits, in ITS OWN units, that those numbers annotate). It is STRICTLY PROHIBITED for any
// raster to reuse, inherit, re-frame or hide another raster's axes: the base surface holds
// `Scene::baseAxes`, every dropped/derived grid, image or mesh holds its own `ExtraObj::ax`, and
// a Scene Objects "Axes" row toggles THAT set and nothing else.
//
// Everything the axes need lives HERE, so there is no window-level axis state left for one handle
// to reach into. x0..z1 are TRUE DATA coordinates (never the scaled actor space) -- `axesScaledBox`
// is the ONE place they are turned into the drawn xfac/zfac*ve box, so every consumer of a set's
// geometry reads the same source (SACRED_LAW.md: fix the shared source, never each call site).
// HOW ONE SET IS DRAWN, as its Axes properties dialog asked (56_axesprops.cpp parses AxesSet::props into
// this on Apply). `custom` false = never edited: rebuildAxesFor draws exactly as it always has.
struct AxesDraw {
	bool   custom = false;
	// Per axis X Y Z, the -B intervals. a: step <= 0 with aAuto -> niceNum's; !aOn -> no annotations.
	// f: minor ticks (fOn, fAuto as a). g: grid spacing (gAuto or 0 -> the annotation step).
	bool   aOn[3] = { true, true, true },  aAuto[3] = { true, true, true };
	bool   fOn[3] = { false, false, false }, fAuto[3] = { true, true, true };
	bool   gAuto[3] = { true, true, true };
	double a[3] = { 0, 0, 0 }, aPh[3] = { 0, 0, 0 };
	double f[3] = { 0, 0, 0 }, fPh[3] = { 0, 0, 0 };
	double g[3] = { 0, 0, 0 }, gPh[3] = { 0, 0, 0 };
	// MAP_FRAME_AXES per side W E S N Z: 0 annotations + ticks, 1 line + ticks, 2 line only, 3 not drawn.
	int    side[5] = { 0, 1, 0, 1, 0 };
	bool   gridW = false, gridS = false;     // grid lines from the West (horizontal) / South (vertical) axis
	bool   noFrame = false;                  // -B+n
	int    frameLine = 0;                    // -B line: 0 drawn, 1 hairline, 2 not drawn, 3 bare frame
	double tickMajorPx = 0, tickMinorPx = 0; // MAP_TICK_LENGTH_PRIMARY, pixels (0 = the box-relative default)
	std::string label[2];                    // -Bx/-By label: empty = no axis name
	vtkSmartPointer<vtkTextProperty> annot;  // FONT_ANNOT_PRIMARY: every number, also ones made later
	// The set's SCREEN look before its first Apply: a field left at GMT's default draws this, never
	// GMT's paper black (56_axesprops.cpp restores it before applying what the user changed).
	vtkSmartPointer<vtkTextProperty> annot0, label0;
	vtkSmartPointer<vtkProperty>     frame0[3], grid0[3], tick0;
};

struct AxesSet {
	vtkSmartPointer<vtkCubeAxesActor> cube;      // the box + gridlines (native labels/ticks OFF)
	vtkSmartPointer<vtkActor>         ticks;     // our own single outward tickmarks
	vtkSmartPointer<vtkPolyData>      tickPD;    // ... their geometry (rewritten every render)
	std::vector<vtkSmartPointer<vtkBillboardTextActor3D>> xlab, ylab, zlab;  // the value NUMBERS
	vtkSmartPointer<vtkBillboardTextActor3D> title[2];   // the X/Y axis NAME titles
	std::string name[2] = { "X", "Y" };          // ... their text, from THIS raster's own `geog`
	// THIS raster's own frame, in TRUE data coordinates. z0/z1 are in ITS OWN UNITS (a mGal anomaly
	// over a metre bathymetry keeps mGal), which is the whole point of the Z half of the law.
	double x0 = 0, x1 = 1, y0 = 0, y1 = 1, z0 = 0, z1 = 1;
	int    geog  = 0;        // THIS raster's own x,y kind: != 0 -> no axis names (degrees say it), 0 -> X/Y
	// Z PIN. A 3-D cube's layers are one quantity sampled at many levels, so every layer must be boxed
	// and numbered alike — the pin holds this set's Z box + Z tick labels at the WHOLE cube's range
	// instead of the layer's own. It lives HERE, on the set the cube's layers own, because that is what
	// it describes: as a window-level flag applied only to the BASE set (Scene::cubeZLock, gone) it
	// pinned whatever raster happened to be the base and did nothing at all for a cube mounted as an
	// EXTRA — the same operation behaving differently per element type. Values are UNSCALED data
	// (scaled by zfac*ve on use); set through gmtvtk_set_cube_axes_zrange, by name.
	bool   zLock = false;
	double zLo = 0, zHi = 0;
	bool   zNeg = false;     // number the Z axis as -z: a volume whose vertical axis is a DEPTH, positive down (VolumeSlices::zdown)
	bool   shown = true;     // the owning handle's "Axes" checkbox (its OWN intent)
	bool   built = false;    // actors created + added to the renderers
	// THE LAYER THIS SET BELONGS TO: the ExtraObj::tag of the raster that owns it, or kAxesOwnerBase
	// for the base relief's own set. The set's drawn Z scale is THAT layer's exaggeration, never the
	// active layer's -- see axesZScale. A frame boxed with another grid's VE draws a raster's axes at
	// a height its own geometry never has: the axis ran off past its own data (a lat axis reaching 0
	// under a grid spanning 34-40), the camera fit followed the box and lost the surface on rotation,
	// and every set in the window moved together as though the VE were window-wide -- which is exactly
	// what per-layer VE exists to prevent (SACRED_LAW.md: each grid its own parameters, axes included).
	int    owner = -1;       // == kAxesOwnerBase
	AxesDraw draw;           // what the Axes properties dialog asked for (custom false = never edited)
	vtkSmartPointer<vtkActor>    frame, grid;        // the flat-2-D frame border (MAP_FRAME_PEN) and grid
	vtkSmartPointer<vtkPolyData> framePD, gridPD;    // lines (MAP_GRID_PEN_PRIMARY): made on first use
	// THIS set's Axes properties (deps/ui/axes_props.ui, 56_axesprops.cpp): every field of the dialog
	// as "GMT_KEY" or "GMT_KEY.part" -> value, in GMT's own spelling. Lives on the set, like everything
	// else the axes own, so two rasters never share one. Empty = never edited (the .ui's defaults).
	std::map<std::string, std::string> props;
};
static const int kAxesOwnerBase = -1;   // AxesSet::owner value meaning "the base relief's own set"

// An extra dataset dropped into an existing window (a second grid/image surface). Listed in
// the Scene Objects panel with its own show/hide checkbox. `drape` is its optional image actor.
// HOW ONE RASTER LAYER IS LIT AND SHADED -- one layer's own, never the window's.
// SACRED_LAW.md: every grid carries its own independent set of parameters. A window holding a
// bathymetry grid and a gravity anomaly must be able to hillshade one and leave the other on plain
// CPT colours, with its own sun and its own contrast, exactly as it already carries its own CPT,
// its own z range, its own axes and (since the same fix) its own vertical exaggeration.
// Held by BOTH Scene (the BASE relief's own set) and ExtraObj (each dropped grid's), so there is
// ONE shape and ONE resolver -- lookOfActor() / activeLookPtr() -- and no second code path that
// answers "how is this layer shaded" differently depending on which kind of layer is asking.
// NOT here, and deliberately: the renderer-level passes (SSAO, tone mapping, FXAA, IBL, cast
// shadows) and the vtkLight objects themselves. Those belong to the RENDERER, not to a raster --
// one scene cannot hold two OpenGL light rigs. The baked relief shade, which is what a grid's
// look actually is, is computed per layer on the CPU and so is fully per layer here.
struct LayerShade {
	bool   useHillshade = false;      // baked hillshade master on/off; rendered UNLIT so relief reads
	                                  // even flat-on (2-D map). Alt to lit/PBR. Two styles (hillGrd):
	bool   hillGrd      = false;      //   false = Lambert (mesh-normal N.L, VE-corrected, darken-only),
	                                  //   true  = GMT grdimage (z-gradient, VE-independent, HSV illuminate).
	double hillAmbient  = 0.25;       // Lambert hillshade shadow floor (0 = black valleys, 1 = no shade)
	double hillGain     = 2.0;        // grdimage relief contrast: atan slope on the z-gradient signal
	bool   litBake      = true;       // FLAT image only: bake a CPU PBR shade (approximates the lit 3-D
	                                  // surface) so "Shaded image" alone reproduces the loaded-grid look.
	                                  // Mutually exclusive with useHillshade; both off (flat) = plain CPT.
	bool   pbrBake      = false;      // Illumination method 7: with litBake, the CPU PBR shade is baked PER
	                                  // NODE onto the grid's OWN surface (hillshadeMapper), never a drape.
	                                  // Off = method 1, VTK's own PBR render of that same surface.
	bool   noShade      = false;      // "Remove illumination": NO light at all, plain CPT, unlit.
	bool   picked       = false;      // a method was CHOSEN for this layer (sceneSetReliefLook, the one act that picks one).
	                                  // Only a VOLUME's slices read it: they are drawn unlit until a light is asked for, and
	                                  // VTK cannot light a plane whose relief is in its DATA, so a chosen method 1 is baked
	                                  // per node there, by the same function method 7 is (hillshadeMapper).
	double lightAz = 315.0, lightEl = 45.0;   // THIS layer's sun: azimuth (deg from north, CW) + elevation
	double roughness = 0.3, metallic = 0.0, ior = 1.5;   // its PBR material (F3D defaults)
	double opacity = 1.0;             // THIS layer's opacity (gmtvtk_layer_opacity_h); every tile inherits it
};

// GridLay: how to read ANY of GMT's four grid memory layouts with (ix, iy), iy counted from the SOUTH.
// `zlayout` is the layout string's first two characters as 2 bits: bit0 row-major, bit1 north-first
// ("BCB" = 0, "TRB" = 3). This is the ONE place a layout is resolved (SACRED_LAW.md): a builder that
// needs a z value calls GridLay::at, never raw index maths.
struct GridLay {
	size_t     off;      // element offset of (ix=0, iy=0) = the SW corner
	ptrdiff_t  sx, sy;   // element stride per +1 in x / +1 in y (northwards)
	inline float at(const float *z, int ix, int iy) const {
		return z[(ptrdiff_t)off + (ptrdiff_t)ix * sx + (ptrdiff_t)iy * sy];
	}
};
static inline GridLay gridLay(int nx, int ny, int zlayout) {
	const bool rowmajor = (zlayout & 1) != 0, northFirst = (zlayout & 2) != 0;
	if (rowmajor)
		return northFirst ? GridLay{ (size_t)(ny - 1) * (size_t)nx,  1, -(ptrdiff_t)nx }
		                  : GridLay{ 0,                              1,  (ptrdiff_t)nx };
	return northFirst ? GridLay{ (size_t)(ny - 1), (ptrdiff_t)ny, -1 }
	                  : GridLay{ 0,                (ptrdiff_t)ny,  1 };
}

// THE HOST'S PIN ON A GRID BUFFER. A grid handed over by Julia is READ WHERE IT LIES, in the layout it
// has (GMT.jl/GDAL hand row-major "TRB") -- never copied (user's order, 2026-11-13: "each side holding a
// copy" doubled every grid; a Landsat temperature grid of 242 MB cost 484). Julia keeps the array alive
// for as long as C++ holds it: `g_juliaGridPin(ptr)` is asked when C++ adopts a buffer -- it answers a
// pin id (Julia now holds the array strongly) or 0 (not a buffer Julia offered: then C++ keeps a copy
// of its own). The pin is shared by every copy of the handle (GridZ below) and released ONCE, by the
// last one, through `g_juliaGridUnpin(id)`. Registered by the host (gmtvtk_set_grid_pin_callbacks).
typedef uint64_t(*JuliaGridPinFn)(const void *ptr);
typedef void(*JuliaGridUnpinFn)(uint64_t id);
static JuliaGridPinFn   g_juliaGridPin   = nullptr;
static JuliaGridUnpinFn g_juliaGridUnpin = nullptr;
struct GridPin {
	uint64_t id = 0;
	explicit GridPin(uint64_t i) : id(i) {}
	~GridPin() { if (id && g_juliaGridUnpin) g_juliaGridUnpin(id); }
	GridPin(const GridPin &) = delete;
	GridPin &operator=(const GridPin &) = delete;
};

// A LAYER'S Z: the one handle every Scene-side consumer reads a grid through. Either BORROWED (a pinned
// host buffer, in the layout the host has it: `code`) or OWNED (a column-major copy, ONLY for buffers
// the host did not offer -- C++-internal grids, test buffers). Read with at(ix, iy); `[k]` keeps the
// old index k = ix*ny + iy working; `data()`/`layout()` hand the raw buffer + its layout code to a
// builder that resolves it through GridLay. begin()/end() walk the raw storage (order-free uses only:
// NaN scans, min/max).
struct GridZ {
	const float *p = nullptr;          // the values: the host's buffer, or own.data()
	std::vector<float> own;            // owned storage (column-major), empty when borrowed
	std::shared_ptr<GridPin> pin;      // the host's pin on p (borrowed); the last copy releases it
	GridLay lay{ 0, 1, 1 };
	int nx = 0, ny = 0, code = 0;

	GridZ() = default;
	GridZ(const GridZ &o) { *this = o; }
	GridZ(GridZ &&o) noexcept { *this = std::move(o); }
	GridZ &operator=(const GridZ &o) {
		if (this == &o) return *this;
		const bool owned = o.p && !o.own.empty() && o.p == o.own.data();
		own = o.own;  pin = o.pin;  lay = o.lay;  nx = o.nx;  ny = o.ny;  code = o.code;
		p = owned ? own.data() : o.p;
		return *this;
	}
	GridZ &operator=(GridZ &&o) noexcept {
		if (this == &o) return *this;
		const bool owned = o.p && !o.own.empty() && o.p == o.own.data();
		own = std::move(o.own);  pin = std::move(o.pin);  lay = o.lay;  nx = o.nx;  ny = o.ny;  code = o.code;
		p = owned ? own.data() : o.p;
		o.p = nullptr;  o.nx = o.ny = 0;  o.code = 0;
		return *this;
	}

	bool   empty() const { return !p || nx <= 0 || ny <= 0; }
	size_t size()  const { return empty() ? 0 : (size_t)nx * (size_t)ny; }
	float  at(int ix, int iy) const { return lay.at(p, ix, iy); }
	float  operator[](size_t k) const { return at((int)(k / (size_t)ny), (int)(k % (size_t)ny)); }
	const float *data()   const { return p; }
	int          layout() const { return code; }
	const float *begin()  const { return p; }
	const float *end()    const { return p + size(); }
	void clear() {
		p = nullptr;  own.clear();  own.shrink_to_fit();  pin.reset();
		nx = ny = 0;  code = 0;  lay = GridLay{ 0, 1, 1 };
	}
	// Take the grid `z` (nx x ny, layout `zlayout`). Borrowed when the host pins it; otherwise copied
	// into own storage, column-major. Safe when `z` is this handle's own buffer (the new pin, or the
	// copy, is made before the old storage goes).
	void set(const float *z, int nx_, int ny_, int zlayout) {
		const uint64_t id = (z && g_juliaGridPin) ? g_juliaGridPin(z) : 0;
		if (id) {
			auto np = std::make_shared<GridPin>(id);
			own.clear();  own.shrink_to_fit();
			pin = std::move(np);  p = z;  code = zlayout;
		}
		else {
			std::vector<float> cm((size_t)nx_ * (size_t)ny_);
			if (!zlayout) std::copy(z, z + cm.size(), cm.begin());
			else {
				const GridLay l = gridLay(nx_, ny_, zlayout);
				for (int ix = 0; ix < nx_; ++ix)
					for (int iy = 0; iy < ny_; ++iy) cm[(size_t)ix * ny_ + iy] = l.at(z, ix, iy);
			}
			own = std::move(cm);  pin.reset();  p = own.data();  code = 0;
		}
		nx = nx_;  ny = ny_;  lay = gridLay(nx, ny, code);
	}
	// A column-major COPY, for the few consumers that must keep a plain vector of their own.
	std::vector<float> toCM() const {
		std::vector<float> v(size());
		for (int ix = 0; ix < nx; ++ix) for (int iy = 0; iy < ny; ++iy) v[(size_t)ix * ny + iy] = at(ix, iy);
		return v;
	}
};

// ONE external-reflectance store: a per-node intensity grid computed by GMT in Julia (the
// "Illumination (Hillshade)" tool, src/hillshade.jl) over a true-coord box, sampled by WORLD
// position. A window normally has one (Scene::shadeIn). An Aquamoto layer has TWO -- see
// Scene::shadeInLand -- because water and land are two images standing on two different surfaces;
// they are the SAME struct read through the SAME haveExternShade/externShadeAt, never a fork.
struct ExternShade {
	// THE INTENSITY GRID (grdgradient's output, what grdimage -I takes), ONE BYTE PER NODE: value/iscale
	// rounded to -127..127, -128 = NaN (user's order, 2026-11-30: never a 4-byte float copy). Written only
	// by externShadeLoad, read only by externShadeAt (40_shading.cpp).
	std::vector<int8_t> inten;     // column-major inten[ix*ny + iy], the gridZ layout
	float  iscale = 0.0f;          // value = inten * iscale
	int    nx = 0, ny = 0;
	double x0 = 0.0, x1 = 0.0, y0 = 0.0, y1 = 0.0;
	int    model = 0;              // the Mirone illum_model that produced it (0 = none loaded)
	// …OR A FINISHED PICTURE. An Aquamoto side lit with METHOD 1 is VTK's own render of that side's
	// surface (the host renders it offscreen), so what arrives is colour, not an intensity: nx*ny RGB,
	// row-major, row 0 = SOUTH, over the same box. ExternShade() clears it with the rest, so every path
	// that drops a side's model drops this too.
	std::vector<unsigned char> rgb;
	// WHOSE reflectance this is: the Scene Objects name of the layer it was computed for ("" = the
	// base surface). A reflectance is computed FROM ONE LAYER's z, so it describes that layer and
	// nothing else. Without an owner it was a window-wide value and every bake consumed it, so
	// illuminating one grid re-lit every other grid in the window — layers interfering with each
	// other, reported 2026-09-07. Read it through externShadeOwns(), never bare.
	std::string owner;
};

// An image's PIXEL VALUES (DN) for the hover readout: an image wider than 8 bits is drawn from an 8-bit
// copy, so the colour on screen is not its value. Handed over by the host (drop.jl `_push_image_dn`)
// in the texture's own order -- row 0 = south, west -> east, bands fastest -- spanning [x0,x1]x[y0,y1],
// the same box the texture covers. Empty (nx == 0) for an 8-bit image: its readout is the colour.
//
// READ WHERE IT LIES (user's order, 2026-11-14): the values are the host's own image array, pinned
// (GridPin, the same pin a grid takes), addressed by element strides -- value (ix, iy south-first,
// band b) is element `off + ix*sx + iy*sy + b*sb` of `esize`-byte integers (1: UInt8/Bool, 2: UInt16).
// It used to be a COPY of that array (a Landsat band: 121 MB more, for every 16-bit image opened).
// A buffer the host did not offer is copied into `own` (canonical order), as before.
struct ImgDN {
	const void *p = nullptr;
	int esize = 2;                          // bytes per value: 1 or 2
	long long off = 0, sx = 0, sy = 0, sb = 0;
	std::vector<uint16_t> own;              // a copy, only when the host's buffer could not be pinned
	std::shared_ptr<GridPin> pin;           // the host's pin on p
	int nx = 0, ny = 0, nb = 0;
	double x0 = 0.0, x1 = 0.0, y0 = 0.0, y1 = 0.0;
	ImgDN() = default;
	ImgDN(const ImgDN &o) { *this = o; }
	ImgDN &operator=(const ImgDN &o) {         // an OWNED copy must point at its own buffer, not o's
		if (this == &o) return *this;
		const bool owned = o.p && !o.own.empty() && o.p == static_cast<const void *>(o.own.data());
		own = o.own;  pin = o.pin;  esize = o.esize;  off = o.off;  sx = o.sx;  sy = o.sy;  sb = o.sb;
		nx = o.nx;  ny = o.ny;  nb = o.nb;  x0 = o.x0;  x1 = o.x1;  y0 = o.y0;  y1 = o.y1;
		p = owned ? static_cast<const void *>(own.data()) : o.p;
		return *this;
	}
	unsigned value(int ix, int iy, int b) const {
		const long long k = off + ix * sx + iy * sy + b * sb;
		return esize == 2 ? static_cast<const uint16_t *>(p)[k] : static_cast<const uint8_t *>(p)[k];
	}
	// The values at (x,y) into `out` ("1234" or "12 34 56"); false outside the image.
	bool at(double x, double y, QString &out) const {
		if (!p || nx <= 0 || ny <= 0 || nb <= 0 || x1 == x0 || y1 == y0) return false;
		const double fx = (x - std::min(x0, x1)) / std::abs(x1 - x0), fy = (y - std::min(y0, y1)) / std::abs(y1 - y0);
		if (!(fx >= 0.0 && fx <= 1.0 && fy >= 0.0 && fy <= 1.0)) return false;
		const int ix = std::min(nx - 1, (int)(fx * nx)), iy = std::min(ny - 1, (int)(fy * ny));
		out.clear();
		for (int b = 0; b < nb; ++b) {
			if (b) out += ' ';
			out += QString::number(value(ix, iy, b));
		}
		return true;
	}
};

// A GRID SEEN FLAT IS A PICTURE (gridPicture, 70_window.cpp). In flat 2-D a grid layer whose colour is
// a per-node function of its own data — unlit (plain CPT) or BAKED (hillshade A/B, method 7, a loaded
// reflectance, day/night) — is drawn as ONE quad carrying one texture, and its mesh tiles are freed:
//   * unlit:  an INDEX texture, 1 B/node (0 = NaN, 1..255 = z over the colour range; a class grid: one
//             index per class) + a 256-entry palette, looked up in the fragment shader;
//   * baked:  an RGB texture, 3 B/node, painted by bakeLayerRGBA — THE plain-grid bake.
// The texture bytes are generated at UPLOAD and freed: the GPU holds the only copy. Method 1 (VTK's
// own lit render) is not a picture — it is light on geometry — so it keeps the tiles.
struct FlatPic {
	bool   on = false;                       // the layer currently draws its picture
	bool   rgb = false;                      // RGB texture (baked) vs index + palette (unlit)
	bool   exact = false;                    // index = class number (a class grid), not a quantised z
	vtkSmartPointer<vtkTexture> tex, pal;
	vtkSmartPointer<vtkActor>   actor;       // the BASE's quad actor (an extra draws through its own actor)
	vtkProp3D *group = nullptr;              // the base: the assembly it was put in (a rebuild = stale)
	// what the texture was made from — any change regenerates it
	const float *z = nullptr;
	int    nx = 0, ny = 0;
	double lo = 0.0, hi = 0.0, frame[4] = { 0, 0, 0, 0 };
	double floor = NAN;                      // the z the quad was laid at (picSetQuad: the layer's floor)
	bool   pix = false;
	long   styleGen = -1;                    // Scene::styleGen (every shading input bumps it)
	vtkMTimeType lutStamp = 0;
	double nan[3] = { -1, -1, -1 }, ve = 0.0;
};

// A VOLUME LAYER'S MODEL (a 3-D Earth model, 88_volume.cpp): the nodes as the host lent them, and the
// three slice planes cut out of them. The layer itself is an ordinary mesh extra (isMesh) whose actor
// draws the slices, so it has its row, its checkbox, its VE, its own axes and its Remove like any mesh.
// `pin` is declared BEFORE `rg` so the VTK array borrowing the host's buffer goes first.
static const double kVolumeVE = 0.1;         // the VE a volume opens with: its horizontal layer a hundredth of its width high
struct VolumeSlices {
	std::shared_ptr<GridPin> pin;            // the host's pin on the values `rg` reads (null: VTK copied them)
	vtkSmartPointer<vtkRectilinearGrid> rg;  // the model's nodes, x fastest, then y, then z (z up)
	int n[3]  = { 0, 0, 0 };                 // nodes along x, y, z
	int at[3] = { 0, 0, 0 };                 // node index of the x, y and z slice
	bool on[3] = { true, true, true };       // which of the three slices are drawn
	std::string label;                       // the quantity, for the dialog title ("dvs (%)")
	// The model's VALUE range -- what its Color Bar row recolours over. ExtraObj::zmin/zmax hold its
	// DEPTH range (the vertical frame), which for a grid is the same thing and for a volume is not.
	double vmin = 0.0, vmax = 1.0;
	// CUT MODE: a volume whose nodes are not a lattice (a curvilinear .vts, an unstructured .vtu, a
	// rotated image) is sliced by axis-aligned cut planes through THIS dataset, values interpolated on
	// the cut (88_volume.cpp). `rg` then carries no values: only the slider positions along each axis.
	// Null = lattice mode, each slice is a node plane of `rg`.
	vtkSmartPointer<vtkDataSet> ds;
	// The vertical axis as the dialog names it. The default is an Earth model's: z = -depth, shown as
	// a depth in km. A cube's time/level axis or a VTK model's z says what it is (gmtvtk_volume_zaxis_h).
	std::string zname = "Depth", zunit = "km";
	bool zdown = true;                       // show -z (a depth); false = z as it is
	// CUBE MODE (88_volume.cpp): instead of up to three planes, ONE axis (cubeAxis) is active and the
	// volume from its begin up to the slider (cubeEnd[axis] false) or from the slider to its end (true)
	// is drawn as a solid block, all six faces filled with the model's values. onSaved keeps the planes'
	// switches while the mode is on (`on` mirrors the active axis, for whoever reads on[2]).
	bool cube = false;
	int cubeAxis = 2;
	bool cubeEnd[3] = { false, false, false };
	bool onSaved[3] = { true, true, true };
	// CUT-AWAY (88_volume.cpp volumeCutawayPD): a box is taken out of the volume -- on each axis from the slider
	// to the end (cutEnd[a]) or from the start to the slider -- and what is exposed is drawn: the three faces of
	// the hole, and the top map everywhere except over it. Exclusive with the cube mode.
	bool cut = false;
	bool cutEnd[3] = { true, true, true };
	// GMT illumination (methods 2/3/4) of every node plane, per fixed axis (gmtvtk_volume_shade_h): the
	// reflectance bytes only, indexed by node (88_volume.cpp volumeAttachShade).
	ExternShade shade[3];
	// ON THE GLOBE (88_volume.cpp volumeSyncGlobe): the planes are drawn on the sphere, so their z is the
	// radius: z is scaled by globeZ into the body mapping's units (physical depth at the Earth's scale, times
	// the layer's own VE) and the horizontal slice stands ON the surface -- it is the map. 0 = flat view.
	bool onGlobe = false;
	double globeZ = 0.0;
	double hk = 1.0;                  // the CUBE's own height factor (the cone): scales the vertical sections, the block and, in the flat views, the height of the horizontal slice
	double rve = -1.0;                // the layer's VE (gizmo) as last drawn: the relief of the horizontal layer's values, as a grid's. -1 = not drawn yet
	double rk  = 0.0;                 // ...and what it gives: z units of the planes per unit of value (88_volume.cpp volumeRefresh)
	// DISPLAY LIMITS on the two horizontal axes (x, y): only the nodes limLo..limHi are drawn (planes, block, cut-away).
	// limHi < 0 = the whole axis. Dragged with the markers at the ends of the axes (88_volume.cpp VolLimit).
	int limLo[2] = { 0, 0 }, limHi[2] = { -1, -1 };
	// TRUE VOLUME VIEW (88_volume.cpp volumeSolidSync): the whole volume ray cast, see-through below `solidLo` and solid
	// from `solidHi` on. Exclusive with the cube and the cut-away. On the globe the graphics card bends each ray's points onto the lattice.
	bool solid = false;
	bool sameUnits = false;           // x, y and z are lengths in one unit (a VTK file): the view opens at true proportions
	double solidLo = 0.0, solidHi = 0.0;     // in the model's values; equal = not chosen yet
	int solidDensity = 50;                   // 0..100, a factor of ten each 25
	vtkSmartPointer<vtkImageData> solidImg;  // what the ray caster is fed, while the view is on
	double solidR[2] = { 0.0, 1.0 };         // the values its lowest and highest codes stand for
	vtkSmartPointer<vtkVolume> solidProp;
	std::vector<double> solidKey;            // what the prop's colours and opacity were last made from
	std::vector<double> solidBody;           // on the globe: the body and the display limits the prop is bent by; empty = flat
	double solidLim[4] = { 0.0, 0.0, 0.0, 0.0 };   // those limits, lon and lat
	double solidStep = 1.0;                  // on the globe: the step along a ray
	std::vector<double> solidView;           // the camera and the look of its last frame there, and how long ago they changed
	QElapsedTimer solidMoved;
};

struct ExtraObj {
	vtkSmartPointer<vtkActor> actor;
	// A VOLUME layer's POLAR SECTION wedge (88_volume.cpp, the polar panel): a second actor of the SAME layer, in a
	// renderer of its own. Null for every layer but a volume with its polar panel open. Wherever a layer is told from
	// its actor (its look, its z scale and VE, its external light, the shade bake), this one answers to the layer
	// too -- so the wedge is lit by the very function and look the layer's 3-D slices are, never a copy of them.
	vtkSmartPointer<vtkActor> polarActor;
	std::shared_ptr<VolumeSlices> vol;       // a VOLUME layer's model + slices (88_volume.cpp); null otherwise
	ImgDN dn;                                // an image's pixel values for the readout (see ImgDN)
	// This raster's OWN axes (Raster-own-axes law above). Built when the extra is adopted; torn
	// down with it. NEVER shared with, and never driven by, any other handle in the window.
	AxesSet ax;
	vtkSmartPointer<vtkActor> drape;
	vtkSmartPointer<vtkTexture> tex;         // dropped-image texture (reused to rebuild flat plane / drape)
	// Day/night only: the texture as it arrived, so the darkening is reversible (dayNightImageLayer,
	// 40_shading.cpp). Null whenever day/night is off -- no second copy of any image otherwise.
	vtkSmartPointer<vtkImageData> dnPristine;
	std::string name;                        // label shown in the Scene Objects panel (file name)
	bool   isImage = false;                  // dropped IMAGE (flat plane / drapeable) vs grid surface
	bool   mbCloudGrid = false;              // gridded from this window's swath point cloud (its 3D Soundings
	                                         // pane): a line area drawn on it offers "Show point-cloud"
	bool   isMesh  = false;                  // a POLYGON MESH layer (a VTK .vtp/.vtu surface, a GMTfv
	                                         // solid) added into this window as an extra. Carries no
	                                         // gridZ and no LUT, so it never resolves as the active
	                                         // grid and its Scene Objects group has no Color Bar row —
	                                         // otherwise an ordinary non-image extra in every respect
	                                         // (own checkbox, own stacking rank, own axes on adoption).
	bool   isIso   = false;                  // the mesh is an ISO-SURFACE of a cube (own Scene Objects icon)
	bool   draped  = false;                  // image currently draped on the host grid (else a flat plane)
	bool   drapeApplied = false;             // the drape's automatic side effects (this image's own Axes
	                                         // off; the HOST GRID unchecked, above all its axes) have
	                                         // already fired for the CURRENT drape episode -- see
	                                         // imageRebuildActor. Latched so the every-rebuild calls
	                                         // (stacking, VE) cannot keep re-clearing what the user has
	                                         // since ticked back on by hand.
	double zpos    = 0.0;                    // flat-plane TRUE z — sits above/below the relief, NEVER at z=0
	// Is that z still the one the WINDOW decides (just clear of everything standing in it), or did the
	// user place this image by hand through Stack order? An image is added before the window's content
	// necessarily exists -- an Aquamoto companion mask is added while the composite surface has not
	// been built yet, so the z range it could be given at that moment was ZERO. Left at that, the mask
	// ended up buried the instant the surface stood up (measured: quad at 1.5e-7, surface to 0.033),
	// checked in Scene Objects and invisible on screen. An auto-placed image therefore re-floats
	// whenever the scene's bounds change (sceneRefloatAutoImages, called from applyVE); one the user
	// has stacked by hand never moves again.
	bool   zposAuto = true;
	double zposGeom = 0.0;                   // the zpos the QUAD's points were actually built at. A
	                                         // re-float moves the ACTOR (SetPosition), it never
	                                         // rebuilds it: Scene Objects rows, the stacking pile and
	                                         // the picking hooks all hold this actor's raw pointer, and
	                                         // swapping it under them is a use-after-free (it crashed
	                                         // the window when the re-float did rebuild).
	double bx0 = 0, bx1 = 0, by0 = 0, by1 = 0;  // image footprint (true coords): tcoords + grid-overlap test
	int    gstack  = 0;                   // GRID draw-order rank in the grid pile (base relief + grids)
	// THIS LAYER'S OWN REFLECTANCE (the Illumination tool's models 2/3/4, pushed with side 2 = "the
	// active layer"). It used to share the window's one slot, `Scene::shadeIn` — which in an Aquamoto
	// window is the TANK's water light: lighting a grid dropped into a tsunami window overwrote the
	// tank, and the tank's per-slice re-light overwrote the grid, so its illumination came out wrong
	// and the dialog could not change it. Read through externShadeOfActor (40_shading.cpp).
	ExternShade shadeIn;
	// THE FILE THIS ELEMENT CAME FROM, when it belongs to a multi-element file group (a tsunami
	// netCDF's bathymetry, masks, static grids, satellite drape, rendered image): the group's name.
	// Set by the loader that made it (gmtvtk_set_extra_owner_h), never guessed. Scene Objects nests
	// the element under that file's row, and the row's Remove takes exactly these — BY TAG, never
	// "every extra in the window". Empty = the element is nobody's child.
	std::string owner;
	int    tag     = 0;                      // UNIQUE, STABLE group tag (assigned once at creation from
	                                         // Scene::gridTagSeq, never reused). The Color Bar row carries
	                                         // this tag so a recolour always hits THIS grid, regardless of
	                                         // the grid's current index in s->extras (which shifts on delete).
	// Per-grid DATA layer + colour state (grids only). A dropped grid is a first-class layer: it carries
	// its own full-res z (for the hover/coordinate readout when it is the active/displayed grid) and its
	// own LUT + z range (so the single rendered colorbar can be retargeted to it). Mirrors the base
	// surface's Scene-level gridZ / surfLut / zmin-zmax. Empty for images.
	GridZ gridZ;                             // full-res z, read in place (GridZ: the host buffer, pinned)
	int    gnx = 0, gny = 0;
	double gx0 = 0, gx1 = 1, gy0 = 0, gy1 = 1;
	double zmin = 0, zmax = 0;               // this grid's own z range (drives its colorbar)
	// THIS GRID'S OWN NaN BACKDROP — the same quad Scene::nanPlane is for the base, built and kept by
	// the same nanPlaneSync. A grid's holes wear the NaN fill colour whether it was opened first (the
	// base) or second (an extra); only the base ever had one, so load ORDER decided the colour of a hole.
	vtkSmartPointer<vtkActor>       nanPlane;
	vtkSmartPointer<vtkPlaneSource> nanPlaneSrc;
	bool   gridHasNaN = false;               // set where this layer's z is stored (gmtvtk_add_surface_h)
	bool   categorical = false;              // its values are CLASSES (basins, LDD…): each node its own square,
	                                         // no light (gmtvtk_set_grid_categorical_h)
	// THIS GRID'S OWN ZOOM PYRAMID — the base's tiled LOD (QuadNode, buildQuadNode, the same refine
	// test), so a grid opened second sharpens on zoom exactly like one opened first. The actor stays ONE
	// actor (everything that styles, stacks, hides or globes a layer talks to it); its mapper reads
	// `lodPD`, which refineExtraLod refills with the tiles the camera needs whenever that set changes.
	// Plain grids only (a draped grid keeps its single mesh, as the base's drape path does).
	QuadNode *lodRoot = nullptr;             // owned; freed by extraLodFree when the layer is removed
	vtkSmartPointer<vtkPolyData> lodPD;      // the actor's mapper input: the visible tiles, appended
	// The tile GEOMETRIES lodPD currently holds (change detector). Geometries, not nodes: a node can be
	// shown by its full tile or by its off-screen stand-in (QuadNode::cTilePD), and a switch between the
	// two is a change even though the set of nodes is the same.
	std::vector<vtkPolyData *> lodShown;
	uint64_t lodFrame = 0;                   // bumped each refine; tiles store lastUsed
	size_t lodBytes = 0;                     // resident tile geometry, against Scene::lodBudgetBytes
	FlatPic pic;                             // flat 2-D: the layer as ONE picture quad (gridPicture, 70_window.cpp)
	vtkSmartPointer<vtkScalarsToColors> lut; // this grid's colour map (for the retargeted colorbar)
	// The CPT CONTROL NODES this layer's lut was built from — the same pair the base keeps in
	// Scene::baseCz / baseCrgb, and kept for the same reason: a lut can be USED but not REBUILT from,
	// and flipping a layer between the flat image and the 3-D surface has to rebuild it. Without these
	// on the extra, "Shaded image (2-D)" could only ever act on the base, which is why it sat greyed
	// out on any window whose displayed grid was not the base one.
	std::vector<double> cz, crgb;
	// The NAME of the palette those nodes came from ("turbo", "geo", a Color Palettes entry), shown on
	// the first row of the Color Bar's colormap menu. Set by whoever puts a palette on the layer
	// (gmtvtk_set_cpt_name_h from the host, the Color Palettes editor here); "" = a palette with no
	// name (one read out of a data file, one edited by hand).
	std::string cptName;
	bool   showBar = true;                   // user wants this grid's colorbar shown (when it is active)
	BarLabels barLab;                        // its colorbar's axis labels
	LayerShade look;                         // THIS grid's own lighting + shading set (see LayerShade)
	// THIS GRID'S OWN VERTICAL EXAGGERATION (SACRED_LAW.md: every grid carries its own parameter set,
	// and the VE is one of them). Dimensionless, same meaning as Scene::ve -- which is now the BASE
	// relief's own number, not a window-wide one. The VE gizmo and the VE dialog edit whichever layer
	// is ACTIVE, so exaggerating a gravity anomaly cannot stretch the bathymetry underneath it. The
	// NORMALISER (Scene::zfac) stays window-wide on purpose -- see sceneZRef: deriving that per layer
	// re-scales and re-LIGHTS layers nobody touched, which is the opposite of this same law.
	double ve = 1.0;
	// SAME QUANTITY AS THE BASE (a basement surface under the topography, both elevations in metres):
	// this layer's z maps to world units with the BASE's normaliser (Scene::zfac) instead of its own
	// z span, so the two stand on one vertical scale. Its VE multiplier stays its own. Set by the grid's
	// "Same vertical scale as <base>" menu item, or on add when both grids name the same real z unit.
	bool   zShareBase = false;
	int    cubeLayers = 0;                   // >1 iff this grid is a 3-D-cube variable (its menu offers
	                                         // "Cube layers…", opening the slider bound to THIS cube)
	PaletteLegend palette;                   // images only: an indexed image's class legend (see above)
	int    geog = 0;                         // this grid's OWN x,y kind: !=0 -> lon/lat, 0 -> cartesian X/Y.
	                                         // Mirrors the base surface's Scene-level baseGeog. The axis
	                                         // NAME titles follow the ACTIVE grid's flag, so a cartesian
	                                         // derived grid (a gravmag3d anomaly computed with the dialog's
	                                         // "Geographic" UNCHECKED) is never labelled lon/lat just
	                                         // because the window's parent grid happened to be geographic.
};

// A user-drawn polygon (closed polyline) from the toolbar polygon tool. Vertices are kept in
// TRUE coords; the line actor is hung in the surface's scaled space (xfac,1,zfac*ve), so it
// tracks VE like the other overlays. Built by 85_polygon.cpp.
struct Polygon {
	std::vector<std::array<double,3>> v;     // vertices, TRUE coords; closed ring (first == last) when closed
	vtkSmartPointer<vtkActor>    line;       // the polyline actor
	vtkSmartPointer<vtkPolyData> linePD;     // its geometry (rebuilt as vertices move)
	vtkSmartPointer<vtkActor>    fill;       // filled face (closed rects/polygons only); colour+opacity INDEPENDENT of the outline
	vtkSmartPointer<vtkPolyData> fillPD;
	double fillColor[3] = { 1.0, 0.55, 0.0 };// fill colour (default orange, matches outline); editable in Line Properties
	double fillOpacity  = 0.0;               // fill transparency (0 = no fill -> outline-only look preserved by default)
	std::string name;                        // label shown in the Scene Objects panel ("polygon N")
	std::string srcSrs; std::vector<double> srcXY;  // the system its x,y were drawn in + those x,y (2 per vertex), kept the first time the window changes system under it (sceneRecrossVectors)
	bool   clamped = false;                  // draped on the terrain (see Overlay::clamped — same toggle,
	std::vector<double> zClampSave;          // same one function, offered on every vector element's handle)
	size_t drapeSig = 0;                     // on-screen tile set its outline was draped on (sceneRedrapeClamped)
	std::string groupName;                   // when non-empty, polys sharing it fold under ONE collapsible Scene Objects node (e.g. "Slip model" — Import Model Slip patches)
	bool closed = true;                      // closed ring (polygon/rect/circle) vs open chain (polyline)
	bool zIsPlaceholder = false;             // the caller's data had no Z (every z sent was the 0 filler):
	                                         // the data table must not invent a Z column (Overlay twin)
	bool isRect = false;                     // drawn with a rectangle tool (SH_Rect/SH_RectN): vertex edits stay axis-aligned
	ArrowStyle arrow;                        // an arrow's GMT vector attributes (Arrow properties…)
	bool isArrow = false;                    // "Arrow" (SH_Arrow): an open line whose last vertex carries THE arrow's
	double headKey[5] = { 0, 0, 0, 0, 0 };   // heads (arrowParts, in screen px; the face actor is the heads) —
	                                         // tip/tail on screen + line width it was last built for
	bool isLineArea = false;                 // "Line area" (SH_LineArea): v is the 4-corner rectangle ring; the central
	                                         // line joins the midpoints of its two short ends (v0-v3 and v1-v2) and is
	                                         // drawn in the same actor. Corner edits keep it a rectangle (lineAreaDragCorner)
	bool isFault = false;                    // drawn with the Draw Fault tool (SH_Fault): props hold the elastic-deformation dialog
	double faultSlip = std::nan("");         // dislocation slip in METERS (set when imported from a sub-fault file; NaN = unknown -> dialog default)
	double faultRake = std::nan("");         // dislocation rake in DEGREES (set on import; NaN = unknown -> dialog default)
	double faultStrike   = std::nan("");     // strike in DEGREES (file mean, set on import; NaN = unknown -> seed from trace azimuth)
	double faultDip      = std::nan("");     // dip in DEGREES (file mean, set on import; NaN = unknown -> dialog default)
	double faultWidth    = std::nan("");     // TOTAL down-dip width ny·Dy (km geog / data units, set on import; NaN = unknown)
	double faultDepthTop = std::nan("");     // depth to top of the shallowest patch in km (set on import; NaN = unknown)
	double faultLength   = std::nan("");     // along-strike patch length Dx (km) — Import Model Slip patches (NaN = unknown)
	bool   isSlip = false;                   // Import Model Slip patch (a rectangular sub-fault): opens the elastic dialog + lists in its Faults combo
	int    slipSeg = -1;                     // fault-segment index of a slip-model patch (-1 = not a slip patch; usually 0)
	vtkSmartPointer<vtkActor>    faultPlane; // gray surface-projection patch of the dipping fault plane (sits BELOW the trace)
	vtkSmartPointer<vtkPolyData> faultPlanePD;
	vtkSmartPointer<vtkActor>    faultPlane3D; // the actual dipping fault plane in 3-D (top buried at the deepest trace point; 3-D-only)
	vtkSmartPointer<vtkPolyData> faultPlane3DPD;
	vtkSmartPointer<vtkActor>    faultArrows; // flat slip-direction arrows imprinted on each face of the 3-D plane (rake / rake+180)
	vtkSmartPointer<vtkPolyData> faultArrowsPD;
	bool   faultPlane3DShown = true;         // user's desired visibility for the buried plane (actual visibility is this AND not flat-2D)
	int    stack = 0;                        // draw-order rank in the shared vector pile (higher = on top)
	bool   isMeca = false;                   // focal-mechanism beachball patch: excluded from the shared vector
	                                          // pile (gatherStackItems) — mecaBuildPatch already gives every
	                                          // patch (fill AND line) its own consistent cross-event rank offset;
	                                          // applyVectorStacking's generic per-item ramp would otherwise
	                                          // overwrite the LINE's offset (it never touches fill) with an
	                                          // unrelated global order, letting an occluded event's outline
	                                          // bleed through the opaque fill of the one covering it.
	int    nestKind = 0;                     // 0 = ordinary shape; 1 = "Nested grids" rectangle (special menu)
	double nestXi = 0, nestYi = 0;           // child cell sizes (0 = inherit parent inc; resolved by nestReflow)
	int    nestReg = 0;                       // 0 grid / 1 pixel registration (carried into COMCOT/NSWING info)
	int    nestIx0 = 0, nestIx1 = 0;          // parent-grid node indices of the snapped W/E edges (1-based on display)
	int    nestIy0 = 0, nestIy1 = 0;          // parent-grid node indices of the snapped S/N edges
	// Owner layer: see Curtain::veOwner. THIS element's VE, nobody else's.
	int veOwner = -1;                        // == kAxesOwnerBase
};

// Cached compression/dilatation/rim colour + rim width for ONE focal-mechanism batch (keyed by its
// Scene Objects groupName) — lets the group's properties dialog pre-fill from the LAST-applied
// values without asking Julia (the actual re-plot on Apply still round-trips through Julia, since a
// new rim width needs fresh geodesic geometry — see gmtvtk_set_meca_group_props_h).
struct MecaGroupProps {
	std::string name;
	double compColor[3]   = { 0.0, 0.0, 0.0 };
	double dilatColor[3]  = { 1.0, 1.0, 1.0 };
	double rimColor[3]    = { 0.0, 0.0, 0.0 };
	double rimWidthPct    = 1.0;             // percent of disk radius (dialog units; Julia wants a 0..1 fraction)
	// Per-event date label ("Plot event date"), OFF by default — matches the import dialog's own
	// chkPlotEventDate default (unchecked). Font fields mirror TextLabel's so textApplyProps' font
	// family set ("Arial"/"Courier"/"Times") stays the single source of truth for valid values.
	bool   plotDate       = false;
	std::string dateFont  = "Arial";
	int    dateFontSize   = 7;               // small — a catalog's dates sit right above each ball, one per event
	double dateColor[3]   = { 0.0, 0.0, 0.0 };   // black — yellow (TextLabel's own default) washes out
	                                              // against light relief/basemap backgrounds, illegible
	bool   dateBold       = false;
	bool   dateItalic     = false;
	// The group's OWN properties dialog, if currently open (nullptr otherwise). QPointer auto-nulls
	// when the dialog is destroyed (WA_DeleteOnClose) — mecaGroupPropsDialog (50_scene.cpp) checks
	// this before building a new one, so re-clicking the Scene Objects row raises the existing window
	// instead of stacking a fresh duplicate on top of it every time (2026-07-05 bug).
	QPointer<QDialog> propsDlg;
};

// One focal-mechanism beachball's DRAG state. A ball = 2 filled sector actors (comp/dilat) + 1
// stroked rim/nodal-line actor, grouped by EVENT (evid/3 — see gmtvtk_add_meca_h/mecaBuildPatch,
// evid = ei*3+role). Dragging must move all of an event's actors together and leave a thin line
// from the ball's ORIGINAL plotted position to wherever it was dropped — the same epicenter-to-
// symbol convention _focal_plot already draws statically for lon0/lat0 anchor columns, here drawn
// live from a mouse drag instead of read from a file column. `actors` are RAW, non-owning pointers
// (the owning Polygon in s->polys keeps them alive) — never a cached index into s->polys, which can
// shift under an unrelated erase elsewhere (see polyIndexOfActor's "never cache" convention).
struct MecaBall {
	std::string groupName;              // batch name ("Focal mechanisms"), matches Polygon::groupName
	int    event = -1;                  // ei (evid/3)
	double x0 = 0, y0 = 0;               // ORIGINAL plotted centre (same coord convention as Polygon::v)
	double offX = 0, offY = 0;          // cumulative drag offset from x0/y0 (same convention); 0,0 = never moved
	double radius = 0;                  // on-screen radius reference (same convention), for hit-testing
	double zLow = 1e30;                 // MIN baked Z over every rank this event contributed (mecaBuildPatch/
	                                     // Lines' z0+rank*kMecaRankZStep) — the anchor line/dot render a shade
	                                     // BELOW this so the ball's own opaque fill always occludes them where
	                                     // it currently sits (real depth test, no polygon-offset — matches
	                                     // mecaBuildLines' own cross-primitive-safe technique, not
	                                     // polyMakeLineActor's terrain line-offset).
	std::string info;                   // hover metadata (date/magnitude/depth), gmtvtk_set_meca_infos_h
	double strike = 0, dip = 0, rake = 0;    // this event's Aki & Richards angles, gmtvtk_set_meca_sdr_h.
	bool   hasSDR = false;                   // A ball is PATCH GEOMETRY, so the numbers that produced it
	                                         // cannot be read back off the display (see _MECA_TABLE,
	                                         // src/session.jl) - they are attached, per batch, by the
	                                         // plotting side. false = never attached (a batch plotted
	                                         // by an older host), and that ball offers no menu entry.
	std::vector<vtkActor*> actors;      // this event's fill(s) + line actor
	vtkSmartPointer<vtkActor>    anchor;     // drag-trail LINE, built lazily on first drag
	vtkSmartPointer<vtkPolyData> anchorPD;
	vtkSmartPointer<vtkActor>    anchorDot;  // small filled dot marking the ORIGINAL point (never moves)
	vtkProp3D *dateLabel = nullptr;          // this event's "Plot event date" label (TextLabel::mecaEvent
	                                         // links it back here — gmtvtk_add_meca_h wires this pointer),
	                                         // nullptr if plotdate was off. RAW, non-owning (s->texts owns
	                                         // it); mecaDragTo repositions it alongside the ball's own actors.
	                                         // Only SetPosition (vtkProp3D) is ever called on it, so the
	                                         // billboard-vs-flat concrete type underneath never matters here.
	// Owner layer: see Curtain::veOwner. THIS element's VE, nobody else's.
	int veOwner = -1;                        // == kAxesOwnerBase
};

// A text label: either a user-placed toolbar annotation (the "T" Text tool), or a batch-owned
// label (Focal mechanisms' per-event date, Geography > Cities' name labels). ALWAYS a
// vtkBillboardTextActor3D — always faces the camera at a constant screen size, like the cube's
// tick-number labels (STANDING RULE, 2026-07-24: the old plain/flat vtkTextActor3D rendering, which
// lay flat on the z=0 plane and world-scaled with view extent, is RETIRED for every text label, no
// exceptions — it read as if painted into the terrain/basemap texture from most view angles, and
// went huge/distorted at a whole-earth zoom; see .wolf/cerebrum.md's Decision Log for the history).
// `groupName` (non-empty = owned by a batch) governs BATCH membership only now — bulk find/erase,
// folding its Scene Objects row under the batch's own row instead of listing one row per label
// (rebuildSceneObjects), and bottom- vs centre-vertical-justification (textApplyProps) — it no
// longer selects the render kind. Every label (grouped or not) is directly click-draggable on the
// plane (polyHitText) and gets its own right-click properties (textLabelMenu for standalone labels,
// batchTextLabelsDialog — with a this-one/whole-group scope choice — for batch-owned ones). Stored
// in TRUE coords (x,y); the actor sits in the surface's scaled space (x*xfac).
//
// ONE EXCEPTION to the billboard rule, added 2026-07-27 on explicit instruction: a CONTOUR label
// must READ ALONG ITS CONTOUR (rotated to the local line direction) and sit at the contour's own
// height — neither of which a billboard can do, since it is by definition always upright and always
// facing the camera. Those labels set `flat` and are rendered by vtkTextActor3D lying in the XY
// plane, rotated by `angle` about Z, positioned at the real `pos[2]`, and world-scaled so their size
// matches the gap cut for them in the line. Nothing else may set `flat`: the standing rule above
// still governs every user-placed and batch label.
struct TextLabel {
	std::array<double,3> pos;                // anchor, TRUE coords; z = 0 for plane labels, the annotated
	                                          // height for a contour label (applyVE scales it by zfac*ve)
	vtkSmartPointer<vtkProp3D> actor;         // vtkBillboardTextActor3D, or vtkTextActor3D when `flat`
	double angle = 0.0;                      // `flat` only: rotation about Z in degrees, from the line's own
	                                          // direction, so the text reads along what it annotates
	double wscale = 0.0;                     // `flat` only: world units per screen pixel at build time — the
	                                          // actor's uniform scale, which is what makes a pixel-designed
	                                          // font come out the size the caller measured in world units
	bool   flat = false;                     // see the EXCEPTION above; never set for a normal label
	double offX = 0.0, offY = 0.0;           // `flat` only: shift from the anchor to the actor's own origin,
	                                          // so the glyphs end up CENTRED on the anchor whatever corner
	                                          // vtkTextActor3D measures itself from (textApplyProps measures
	                                          // the real quad and fills this in; applyVE reuses it)
	std::string text;                        // the shown string (rendered in the scene)
	std::string name;                        // short Scene Objects label ("Text N")
	std::string srcSrs; std::vector<double> srcXY;  // the system its x,y were drawn in + those x,y (2 per vertex), kept the first time the window changes system under it (sceneRecrossVectors)
	std::string font  = "Arial";             // VTK font family: "Arial" / "Courier" / "Times"
	int    size  = 18;
	double color[3] = { 0.0, 0.0, 0.0 };     // default: black
	bool   bold = false, italic = false;
	std::string groupName;                   // non-empty = owned by a batch (e.g. focal-mechanism date
	                                          // labels); tags it for bulk find/erase (deleteMecaGroup) and
	                                          // folds its Scene Objects row under the batch's own row
	                                          // instead of listing one row per label (rebuildSceneObjects)
	bool   vcenter = false;                  // force CENTRED vertical justification even for a batch-owned
	                                          // label (textApplyProps otherwise bottom-justifies those, so
	                                          // a focal-mechanism date grows upward off its ball). A contour
	                                          // annotation has to straddle its line, not sit above it.
	bool ruler = false;                       // ruler-owned annotation; draggable, with its own font
	                                          // properties and Scene Objects row, exactly like any other
	                                          // text label — which is why rulerSetLabel UPDATES these in
	                                          // place instead of dropping and recreating them
	int  rulerId  = -1;                       // WHICH measurement it belongs to (Ruler::id) — a window
	                                          // holds as many rulers as the user drew, each with its own
	                                          // Scene Objects group
	int  rulerLeg = -1;                       // which leg of that ruler it annotates (valid iff ruler)
	bool rulerCum = false;                    // false = this leg's length, true = cumulative at its end
	std::array<double,3> rulerAnchor{};       // where the geometry puts it; `pos` may sit off it after a
	                                          // user drag, and that offset is carried across rebuilds
	int mecaEvent = -1;                      // valid iff groupName non-empty: the 0-based event index
	                                          // (evid/3) this label belongs to — gmtvtk_add_meca_h uses it
	                                          // to wire MecaBall::dateLabel so a drag carries the label along
	// Owner layer: see Curtain::veOwner. THIS element's VE, nobody else's.
	int veOwner = -1;                        // == kAxesOwnerBase
};

// ONE ruler measurement: the vertices the user clicked, the measured length of each leg, and the
// track actor drawn through them. A window keeps as many of these as were drawn — starting a new
// measurement, or picking up any other draw tool, NEVER touches the ones already made; only the
// measurement's own "Remove" in Scene Objects (rulerRemove) takes one away. Its distance labels are
// ordinary TextLabels tagged with `id` (TextLabel::rulerId), so they are draggable and carry their
// own font properties like any other label.
struct Ruler {
	int id = 0;                                        // stable, never reused: names the group "Ruler <id>"
	std::vector<std::array<double,3>> verts;           // clicked vertices, data coords
	std::vector<double> legValues;                     // measured length of leg i (verts[i] -> verts[i+1])
	QString unit;                                      // the unit legValues are in (Preferences)
	QString prefSig;                                   // "distAzimType|measureUnits" they were measured
	                                                    // under; a change re-measures instead of relabelling
	vtkSmartPointer<vtkActor>    line;
	vtkSmartPointer<vtkPolyData> pd;
	int stack = 0;                                     // its track's rank in the SHARED vector pile
};

// A handle to one line-like scene object for the shared Line Properties tool (55_lineprops.cpp).
// `kind` selects how style (solid/dashed/dotted) is applied (each line type stipples differently);
// `actor` is the renderable. Reachable by right-click on the line OR on its Scene Objects row.
enum LineKind { LK_Profile, LK_Overlay, LK_Polygon };
struct LineRef {
	LineKind  kind;
	vtkActor *actor = nullptr;
};
static void showLineProperties(Scene *s, const LineRef &lr);                 // the properties dialog
static void showArrowProperties(Scene *s, vtkActor *lineActor);             // a drawn arrow's GMT vector attributes (85_polygon.cpp)
static void arrowPropertiesDialog(QWidget *parent, const std::function<ArrowStyle *()> &style,
                                  const std::function<void()> &apply);       // THE arrow dialog (65_xyplot.cpp)
static void popupLineObjectMenu(Scene *s, const LineRef &lr, const QString &name, const QPoint &gp);
// Clamp-to-ground, the GROUP half (55_lineprops.cpp, which this file is #included before): the Scene
// Objects group row in 50_scene.cpp offers the toggle for every member of a tagged group at once.
static bool lineGroupIsClamped(Scene *s, const std::string &gname);
static bool lineGroupCanClamp(Scene *s, const std::string &gname);
static void lineGroupSetClamped(Scene *s, const std::string &gname, bool on);
static bool lineGroupHasNames(Scene *s, const std::string &gname);      // per-segment names available?
static bool lineGroupNamesShown(Scene *s, const std::string &gname);    // ...and plotted right now?
static void lineGroupSetNames(Scene *s, const std::string &gname, bool on);
static bool lineGroupIsGuide(Scene *s, const std::string &gname);       // every member a tool's guide line?
static void lineGroupRename(Scene *s, const std::string &oldName, const std::string &newName);
static void lineGroupRenamePrompt(Scene *s, const std::string &gname);   // ask, then rename (menu + dbl-click)
// The "MB-System" submenu (mbgrdviz's Action menu editors) of a navigation track and of its group's
// handle (55_lineprops.cpp): the tracks of a group, and the submenu itself (nothing added for none).
static std::vector<std::string> lineGroupMbNavs(Scene *s, const std::string &gname);
static std::vector<std::pair<std::string, int>> lineGroupMbFiles(Scene *s, const std::string &gname);
#ifdef GMTVTK_MBEDITVIZ
// A line area's "Show point-cloud" (90_c_api.cpp): the window's swath soundings inside `ring` in a view of
// their own, with their own 3D Soundings
static void mbShowAreaCloud(Scene *s, const std::vector<std::array<double, 3>> &ring);
// ...and a navigation track's (or a group of tracks'): the soundings of those swath files, the same view
static void mbShowFilesCloud(Scene *s, const QStringList &files);
#endif
// A point cloud's Scene Objects menus (50_scene.cpp): its master handle and its "Points" row
static void cloudObjectMenu(Scene *s, const QPoint &gp);
static void cloudPointsMenu(Scene *s, const QPoint &gp);
static void addMbSystemMenu(QMenu &m, const std::vector<std::string> &navs, QWidget *parent = nullptr,
                            const std::vector<std::pair<std::string, int>> &own = {}, Scene *s = nullptr);
static void overlayBuildFill(Overlay &ov);                                 // filled overlay's triangles (50_scene.cpp)
static bool overlayActorFilled(Scene *s, vtkActor *a);                     // ...is this actor one? (50_scene.cpp)
static void vwSaveProduct(Scene *s, const std::string &key);               // Vector Wizard product -> SVG/EPS/PDF/DEF (50_scene.cpp)
static void lineRenamePrompt(Scene *s, const LineRef &lr);               // ...the same for ONE element's label
static void applyVectorStacking(Scene *s);                      // shared vector-pile draw-order (50_scene.cpp)
static void restackVector(Scene *s, int *stackPtr, int op);    // move one vector element through the pile
static void applyGridStacking(Scene *s);                        // grid-pile draw-order: base relief + grids (50_scene.cpp)
static void refreshGridColorbar(Scene *s);                      // THE decider of which bar is on screen (50_scene.cpp)
static void restackGrid(Scene *s, int *stackPtr, int op);      // move one grid through the grid pile
static void lineApplyStyle(Scene *s, const LineRef &lr, int style);
static int  lineCurrentStyle(Scene *s, const LineRef &lr);
static void polygonDelete(Scene *s, vtkActor *lineActor);                    // remove a finished polygon
static void overlayDelete(Scene *s, vtkActor *a);                            // remove an overlay line/point (50)
static void overlayDeleteGroup(Scene *s, const std::string &groupName);      // remove every overlay tagged with groupName (50)
static void textBatchDelete(Scene *s, const std::string &groupName);         // remove a text batch + what it owns (50)
static int addTextsBatch(Scene *s, const double *xy, const char *texts, int n,
                          double r, double g, double b, int size, const char *font,
                          int bold, int italic, const char *groupName, const int *eventIdx,
                          int vcenter, const double *z, const double *angleDeg, int flat);  // batch text labels (90)
static void polyRebuildLine(Scene *s, Polygon &pg);                         // rebuild a polygon actor from pg.v (85)
static void polyRebuildFill(Scene *s, Polygon &pg);                         // rebuild a closed polygon's filled face (85)
static int  polyIndexOfActor(Scene *s, vtkActor *a);                        // index of polygon whose line==a, or -1 (55)
static int  extraIndexOfActor(Scene *s, vtkProp3D *a);                      // index of the extra owning this actor, or -1 (50)
static bool lineClosedRing(Scene *s, const LineRef &lr);                    // closed polygon ring? (55)
static int  polyHitPolygon(Scene *s, int x, int y, double tol);             // polygon under cursor? (85)
static void nestReflow(Scene *s);                                            // re-quantize "Nested grids" chain (85); idempotent, so untouched rects (ancestors included) stay put
// Region + node spacing of a nesting PARENT — the base grid, or the rect one level out (85).
struct NestLims { double x0, x1, y0, y1, xi, yi; };
static bool nestBaseGrid(Scene *s, NestLims &g);                             // base grid's own limits + increment; false when no grid is loaded
static void nestNewChild(Scene *s);                                         // append a refined nested child (85)
static void nestSetRect(Scene *s, Polygon &pg, double x0, double x1, double y0, double y1);  // force a rect's ring to these axis-aligned limits + rebuild (85)
struct MovieAnno;                                                           // movie -L label / -P indicator (defined below)
static bool movieAnnoRemove(Scene *s, int id);                              // drop one movie annotation + its actors (58)
static MovieAnno *movieAnnoFind(Scene *s, int id);                          // look one up by id (58)
static void layoutMovieAnnos(Scene *s);                                     // re-place every annotation for the current render size (58)
static const char *annoSourceName(int source);                              // "frame number", "elapsed time", … (58)

// Per-side illumination snapshot for an Aquamoto layer. WATER and LAND are two SEPARATE images, each
// with its OWN light: editing the selected side updates only ITS snapshot, and bakeAquaShade re-bakes
// the OTHER side from its own (unchanged) snapshot -- so a water edit changes NOTHING of the land
// (no colour, no light), and vice versa. Only geometry (xfac/zfac/ve) is shared (read live from Scene).

struct AquaSideShade {
	bool   valid = false;
	bool   useHillshade = true, hillGrd = true, litBake = false;
	double lightAz = 315.0, lightEl = 45.0, hillAmbient = 0.3, hillGain = 2.0;
	double roughness = 0.45, metallic = 0.0, lightIntensity = 1.0, fillIntensity = 0.4;
};

// One MOVIE ANNOTATION: a frame LABEL (GMT movie -L) or a PROGRESS INDICATOR (-P). Both are 2-D
// overlay elements pinned to the frame perimeter, so they share one struct, one layout function and
// one Scene Objects row builder rather than forking into two parallel systems.
//
// The DISPLAYED STRING is computed host-side and pushed in with gmtvtk_anno_set_h: only Julia knows
// the frame table, the elapsed-time scale and the C-format the user asked for, and re-deriving any of
// that here would be a second implementation of the same quantity. C++ owns placement and drawing.
//
// Every geometric field is in PIXELS of the render window (fontsize, offsets, widths, pen widths), so
// the layout can be done in display coordinates -- normalized-viewport coordinates would turn every
// circular indicator into an ellipse on a non-square window. 0 means "GMT's default for this kind",
// resolved in layoutMovieAnnos where the render size is known.
struct MovieAnno {
	int  id = 0;                       // stable handle id (Scene::movieAnnoSeq); never reused
	bool progress = false;             // false = a -L label, true = a -P indicator
	std::string name;                  // Scene Objects row name
	std::string text;                  // the string to draw right now (host-computed)

	// -L: which quantity the host is feeding us. Carried only so the properties dialog can name it;
	// the drawing code never branches on it.
	int  source = 1;                   // 0 elapsed, 1 frame, 2 percent, 3 fixed string, 4 column, 5 word

	// -P: which of GMT's six indicators (0..5 = a..f), and how far along it is.
	int    style = 0;
	double frac  = 0.0;                // 0..1
	bool   annot = false;              // -P+a: this indicator carries a centred label too

	// Placement, shared by both kinds: GMT's +j reference point and +o offset.
	int    just = 0;                   // 0..8 = TL TC TR ML MC MR BL BC BR
	double offx = 0.0, offy = 0.0;     // pixels, inward from the reference point (0 = 20% of font size)
	double width = 0.0;                // -P+w indicator size in pixels (0 = GMT default per kind)

	// -L text box (+f +g +p +c +r).
	double fontsize   = 0.0;           // 0 = auto (3% of the smaller render dimension)
	double fontrgb[3] = {0.0, 0.0, 0.0};
	bool   hasFill    = false;  double fillrgb[3] = {1.0, 1.0, 1.0};
	bool   hasPen     = false;  double penrgb[3]  = {0.0, 0.0, 0.0};  double penwidth = 1.0;
	double clearance  = 0.0;           // pixels around the text inside the box (0 = 15% of font size)
	bool   rounded    = false;

	// -P moving (+g fill / +p pen) and static (+G fill / +P pen) looks. Which of the two each style
	// uses is the style's business (GMT: a is fills, b..e are pens, f is a static pen + moving fill);
	// the defaults below are overwritten per style in annoApplyStyleDefaults when the host passed none.
	bool   hasFg = false;  double fgrgb[3] = {1.0, 0.0, 0.0};  double fgwidth = 0.0;
	bool   hasBg = false;  double bgrgb[3] = {0.0, 0.0, 0.0};  double bgwidth = 0.0;

	bool visible = true;

	// Actors. A label is a text actor plus an optional box; an indicator is a static prop, a moving
	// prop and (styles b..f under +a) a centred label of its own.
	vtkSmartPointer<vtkTextActor>  label;
	vtkSmartPointer<vtkActor2D>    boxActor, boxLine, staticActor, movingActor;
	vtkSmartPointer<vtkPolyData>   boxPD, boxLinePD, staticPD, movingPD;
};

// ---- scene we hang onto for the callbacks / menu actions --------------------
// An animated model (glTF) on screen: its reader gives the pose at any time `t`, 0..dur seconds.
struct MeshAnim {
	vtkSmartPointer<vtkGLTFReader> reader;
	vtkWeakPointer<vtkActor> actor;          // gone = its layer was removed
	double t = 0.0, dur = 0.0;
};

struct Scene {
	vtkSmartPointer<vtkRenderer>          ren;
	vtkSmartPointer<vtkActor>             surf;
	// What a RECENTRE gesture (middle-click, 'c') may land on, when the window's content is not one
	// base surface — the Fault plane demo's two blocks. Empty = the base surface, the ordinary case.
	std::vector<vtkProp *>                pickTargets;
	vtkSmartPointer<vtkActor>             splatPick;     // ...of a window with Gaussian splats (87_vtkio.cpp)
	// Tiled render (plain grid): the surface is split into tile actors held by `surfGroup`
	// (a vtkAssembly) so ONE transform (base scale + VE) drives them all and GetBounds unions
	// them. `tiles` lists the parts for per-actor ops (material / edges / colour map). Empty +
	// null for the single-actor paths (cloud / FV / drape / image) -> helpers fall back to surf.
	vtkSmartPointer<vtkAssembly>          surfGroup;
	std::vector<vtkSmartPointer<vtkActor>> tiles;
	vtkSmartPointer<vtkActor>             drape;   // optional image overlay (CPT base shows under transparent texels)
	// The NaN backdrop. A NaN is a DATA HOLE: the mesh builders emit no cell there, so the surface has
	// a real gap and nothing is left for the light to illuminate. This flat, UNLIT quad sits just under
	// the grid floor in the Preferences NaN fill colour, so a hole reads as that colour instead of as
	// the window background — and, being real geometry, it is what a click in a hole lands on.
	// FLAT-2-D ONLY: in a tilted 3-D view the quad would read as a base plane under the relief, which
	// is forbidden — see nanPlaneUpdate.
	// (It was promised in a comment and never written: holes showed the window background, so a white
	// NaN preference came out as the dark backdrop. `nanPlaneUpdate` builds and maintains it.)
	vtkSmartPointer<vtkActor>             nanPlane;
	vtkSmartPointer<vtkPlaneSource>       nanPlaneSrc;
	bool                                  gridHasNaN = false;   // set where the z layer is stored
	bool                                  baseCategorical = false;   // the base's values are CLASSES (ExtraObj::categorical)
	double                                clipBounds[6] = { 1, -1, 1, -1, 1, -1 };   // visible bounds the depth range was last fitted to (syncClipToVisible)
	double                                clipRange[2] = { 0, 0 };                    // ...and the range that fit gave (someone else's reset changes it)
	// The BASE surface's OWN axes (SACRED_LAW.md Raster-own-axes law -- see AxesSet above). This is
	// the PRIMARY raster's set, not "the window's axes": it is owned by the base surface's own master
	// handle exactly as every ExtraObj owns `ex.ax`, and nothing else in the window may frame, hide or
	// re-label it. There is deliberately NO window-level axes state left here for a handle to reach.
	AxesSet baseAxes;
	// (The 3-D cube Z pin used to live here, window-wide, and was honoured for the BASE set only —
	// see AxesSet::zLock, which is where it belongs: on the axes the cube's own layers wear.)
	vtkSmartPointer<vtkRenderer>          axesRen;  // overlay layer (1) shared by ALL text/vector billboards (every raster's tick labels, the polygon handles, meca anchors): own headlight (even, view-independent text brightness) + own depth (never occluded by the surface); shares the main camera. A RENDER LAYER, not axis state.
	vtkSmartPointer<vtkScalarBarActor>    bar;       // coloured strip only
	vtkSmartPointer<vtkActor2D>           barTicks;  // our own tick-mark lines (strip has none in VTK 9.6)
	std::vector<vtkSmartPointer<vtkTextActor>> barLabels;  // our own tick numbers
	std::vector<double>                   barValues; // value at each tick/label
	vtkSmartPointer<vtkPoints>            barTickPts;// tick endpoints (rewritten in place on drag)
	double barX0 = 0.93, barY0 = 0.55;               // colorbar frame bottom-left, normalized (draggable)
	bool   barDragging = false;
	double barGrabX = 0, barGrabY = 0;               // mouse-to-origin offset while dragging
	vtkSmartPointer<vtkCellPicker>        picker;
	vtkSmartPointer<vtkPointPicker>       pointPicker;   // coordinate-readout fallback for a Verts-only
	                                                      // point cloud (view_points, "Point cloud view")
	                                                      // -- vtkCellPicker's ray-cell intersection never
	                                                      // hits a zero-area vertex cell, so a plain point
	                                                      // cloud got NO hover readout at all through
	                                                      // `picker` alone (SACRED_LAW.md: the readout must
	                                                      // work the same everywhere; this is the missing
	                                                      // hit-test for the one geometry kind that needs a
	                                                      // genuinely different picker, not a special case).
	QVTKOpenGLNativeWidget *widget = nullptr;
	QMainWindow *win    = nullptr;
	// VERTICAL EXAGGERATION — A PLAIN MULTIPLIER ON THE HORIZONTAL SCALE, AND IT STAYS THAT WAY.
	// The drawn height of a z value is `zfac * ve`, where `zfac` is the scale of the HORIZONTAL
	// dimensions (sceneZRefFor: degrees of latitude per metre for geographic data, 1 for Cartesian)
	// and `ve` is this number. So ve = 1 draws z at the same scale as the map's own horizontal axes,
	// ve = 2 twice as tall, ve = 0.5 half.
	// WHAT IT IS NOT, AND MUST NEVER BECOME: a function of the GRID's numbers. Not its z span, not
	// its min/max, not the ratio of its vertical unit to its horizontal one — those units are
	// unrelated quantities (metres under degrees, mGal over kilometres) and the exaggeration does not
	// depend on them. A z-span rule is also how one layer's VE reached another, which is separately
	// forbidden: see the rule above sceneZRefFor.
	// THIS FIELD IS THE BASE RELIEF'S OWN. Every dropped layer carries its own (ExtraObj::ve) and
	// moves nothing but itself; this one moves the base relief and the shared map space with it.
	double ve = 1.0;            // the base relief's own multiplier on the horizontal scale
	double zmin = 0, zmax = 0;  // true (unscaled) z range
	double x0 = 0, x1 = 1;      // true x range (for cube-axis labels / readout)
	double y0 = 0, y1 = 1;      // true y range
	double xfac = 1.0;          // base X actor scale (cos(midlat) for geographic)
	int    scaleGeog = -1;      // the `geographic` flag xfac/zfac/ve were derived with. -1 = "as the
	                            // window was built", i.e. baseGeog. Only a change of COORDINATE KIND
	                            // (Tools > Project: degrees in, metres out) makes them wrong, and
	                            // gmtvtk_show_new_element_h re-derives them when this says so.
	// Z NORMALISER = THE SCALE OF THE HORIZONTAL DIMENSIONS, and nothing else. Cached value of
	// `sceneZRef()` (sceneZRefFor, this file): degrees of latitude per metre for geographic data, 1 for
	// Cartesian, the sphere's own for the globe. `zfac * ve` is the drawn z scale.
	// NO GRID'S NUMBERS ENTER IT: not a z span, not a min/max, not the ratio of a layer's vertical unit
	// to its horizontal one. That is the user's standing order, and it is also what keeps one layer's
	// exaggeration off every other layer -- a z-span term made this a function of whichever layer was
	// active, so selecting or deriving a layer re-scaled and re-lit layers nobody had touched.
	// It is a property of the MAP, which is why it is a single window-level number while the
	// exaggeration itself is per layer (Scene::ve for the base, ExtraObj::ve for each dropped grid).
	double zfac = 1.0;          // = sceneZRef(): the horizontal scale (re-derived, never assumed)
	// SACRED_LAW.md "derived-variable axes law": once a crop/derive reframes the window onto a
	// SUBREGION (gmtvtk_reframe_h), surfGetBounds() must report THAT subregion instead of the
	// primary surface's own full bounds — every bounds-driven function (applyVE's axes-cube resize,
	// fitSnapView's camera fit, rebuildAxisLabels' custom tick-label billboards — ALL THREE read
	// surfGetBounds, never s->baseAxes.cube directly) then automatically stays consistent with the reframe
	// with ZERO changes to any of them. false = untouched, normal behaviour (report the real actor).
	bool   viewBoundsOverride = false;
	double viewBounds[6] = { 0,0,0,0,0,0 };
	// ...and WHOSE frame it is, so the pin can be read at the CURRENT scale (viewBoundsFromOwner).
	// `viewBounds` alone is a snapshot at the VE of the moment it was pinned. false = only the
	// snapshot exists (a caller that pinned raw numbers, e.g. the fault demo's own scene).
	bool   viewBoundsLive  = false;
	int    viewBoundsOwner = 0;              // AxesSet::owner of the pinned set (kAxesOwnerBase / an extra's tag)

	// --- full-resolution DATA layer (decoupled from the render geometry) -----
	// The grid's z kept once at full res, column-major z[i*gny + j] (GMT layout). Hover readout
	// and profile cross-sections sample THIS (bilinear), so they stay full-res no matter what the
	// render path draws (future tiled-LOD pyramid) — and need no vtkCellLocator over the surface.
	GridZ gridZ;                             // full-res z, read in place (GridZ: the host buffer, pinned)
	int    gnx = 0, gny = 0;
	double gx0 = 0, gx1 = 1, gy0 = 0, gy1 = 1;
	double gdx = 0, gdy = 0;                          // true-coord node spacing (tile build + SSE)

	// --- ACTIVE grid routing (multi-grid windows) ---------------------------
	// A window can hold several grids (base relief + dropped/computed grids). The "active" grid is the
	// topmost VISIBLE one; it drives the hover/coordinate readout and is the only grid whose colorbar is
	// shown. These point the readout at the active grid's data layer (null -> use the base gridZ above).
	// resolveActiveGrid()/refreshGridColorbar() (50_scene.cpp) set them on every add / toggle / restack.
	const GridZ *actZ = nullptr;
	int    actNx = 0, actNy = 0;
	double actX0 = 0, actX1 = 1, actY0 = 0, actY1 = 1;
	// The colorbar's CURRENT display range — decoupled from zmin/zmax (which stay the base relief's range
	// for the cube axes / VE). buildColorbar sets these to the active grid's range; layoutColorbar reads
	// them so ticks place correctly when the bar is retargeted to a dropped grid.
	double barLo = 0, barHi = 1;
	bool   surfShowBar = true;              // base relief: user wants its colorbar shown (when active)
	BarLabels surfBarLab;                   // base relief's colorbar axis labels (Aquamoto: the water bar's)
	BarLabels barLabShown;                  // the labels the window's one bar (`bar`) is drawn with now
	// gridZ holds the FLAT 2x2 PLACEHOLDER an image plane rides on, not a data layer. A bare image is
	// promoted with a 2x2 all-zero z (there is no elevation), and that z is still copied into gridZ so
	// the hover readout has a footprint to test against — but it is NOT a quantity, so it must never
	// resolve as the active grid: that made a bare image window paint a colour bar for a degenerate
	// z range [0,0], which VTK renders as ONE FLAT COLOUR (the LUT's top end — a pure red bar).
	bool   gridPlaceholder = false;
	bool   surfCloud = false;               // the PRIMARY surface is a point cloud (view_points /
	                                         // "Point cloud view" / a dropped .laz), NOT a heightfield:
	                                         // it colours by z through surfLut and owns a colorbar +
	                                         // Z axis exactly like a grid, but carries no gridZ layer.
	                                         // resolveActiveGrid honours it so the bar/axes/readout all
	                                         // describe it (a cloud used to resolve to "no active grid",
	                                         // and every refreshGridColorbar destroyed its colour bar).

	// --- Aquamoto dual colorbar (water / land) ------------------------------
	// A tsunami netCDF layer (customLayerTexture) needs TWO colour scales at once: `bar` above
	// (built exactly like any other grid's colorbar by showLayerImageTail) serves as the WATER bar;
	// this is a SEPARATE, persistent LAND bar for the (static, file-open-time) bathymetry range.
	// Only one is ever visible at a time, gated by aquaShowWater (mirrors the Aquamoto dialog's
	// Shade Water/Land radio) ANDed with each side's own Scene-Objects checkbox.
	vtkSmartPointer<vtkScalarsToColors>    aquaLandLut;      // keeps the land CTF alive (mirrors surfLut)
	vtkSmartPointer<vtkScalarBarActor>    aquaLandBar;
	vtkSmartPointer<vtkActor2D>           aquaLandBarTicks;
	std::vector<vtkSmartPointer<vtkTextActor>> aquaLandBarLabels;
	std::vector<double>                   aquaLandBarValues;
	vtkSmartPointer<vtkPoints>            aquaLandBarTickPts;
	double aquaLandBarLo = 0, aquaLandBarHi = 1;
	bool   aquaLandShowBar = true;           // Scene-Objects "Color Bar Land" checkbox intent
	BarLabels aquaLandBarLab;                // the Land bar's axis labels
	bool   aquaShowWater = true;             // which side is ACTIVE; default water (per spec)
	std::string aquaVarLabel;                // Scene Objects label for the composited surface's OWN
	                                          // group = the active variable's real name, whatever the
	                                          // file itself calls it (gmtvtk_aqua_set_var_label_h);
	                                          // empty -> rebuildSceneObjects falls back to surfName.

	// --- tiled-LOD pyramid (plain grid) -------------------------------------
	// Quadtree of tiles; coarse near root, refined per-frame by screen-space error so only the
	// visible region at the needed resolution is resident. surfGroup holds the live tile actors.
	QuadNode *quadRoot = nullptr;
	FlatPic   basePic;                       // flat 2-D: the base as ONE picture quad (gridPicture, 70_window.cpp)
	vtkSmartPointer<vtkScalarsToColors> surfLut;     // shared LUT for lazily-built tiles
	bool     surfCtfRange = false;
	double   nanColor[3] = { 1.0, 1.0, 1.0 };         // Preferences "NaN fill colour" (seeded from QSettings at build)
	int      surfEdges = 0;                           // current wire-edge state (applied to new tiles)
	// Magnification gmtvtk_capture_rect_rgb photographs this window at (vtkWindowToImageFilter's
	// integer scale). 2 is the default every interactive caller wants -- Roi Crop's "Crop Image" grabs
	// at slide resolution. A host that photographs a window PER ANIMATION FRAME wants 1: the cost of
	// the grab is the pixel count, and the extra pixels are thrown away by a consumer that needs the
	// picture at the grid's own node resolution. Set through gmtvtk_set_capture_scale_h; there is
	// still ONE capture function (SACRED_LAW.md -- never a second one that drifts).
	int      captureScale = 2;
	uint64_t lodFrame = 0;                            // bumped each refine; tiles store lastUsed
	size_t   lodResidentBytes = 0;                    // approx resident tile geometry bytes
	// Cap on the OFF-SCREEN tile cache (LRU-evicted past it), per pyramid. Was 1 GiB: a grid that had
	// once been zoomed kept up to a gigabyte of tiles nobody was looking at (measured 2026-11-13, Landsat
	// 7721x7841: the window held ~1.9 GB over the grid it showed). 256 MiB still holds several zoom
	// levels of a full-screen view, which is what the cache is for (zoom in, out, in without re-meshing).
	size_t   lodBudgetBytes = (size_t)256 << 20;
	vtkSmartPointer<vtkCallbackCommand> lodCmd;       // camera-modified observer: marks the LOD dirty
	// THE BASE PYRAMID IS RE-FITTED AT RENDER TIME (AxisLabelCB, the render's StartEvent -- the door the
	// grid extras' pyramids already use), not inside every camera Modified event. A window build or a
	// reframe moves the camera through several intermediate states (ResetCamera, position, zoom,
	// parallel scale...), and refining at each one meshed tiles for views that were never drawn:
	// 40 tiles / 9.5 M cells / 1.1 s / ~1 GB on a Landsat-size grid, for a final view that needed one.
	// `lodDirty` = the camera moved since the last pass; `lodVp` = the viewport size of that pass (a
	// resize changes what is on screen without touching the camera).
	bool     lodDirty = false;
	int      lodVp[2] = { 0, 0 };
	// MESHING BUDGET PER CAMERA EVENT. Refinement runs inside the camera callback, i.e. before the
	// frame is allowed to finish, so a zoom that crosses a level threshold used to mesh that ENTIRE
	// level -- hundreds of makeGridTile calls -- with the UI frozen until the last one. The budget
	// caps how much may be meshed in one pass; whatever is left over is covered by its COARSER parent
	// tile (already built, so free) and finished on a short timer. Blur-then-sharpen, never a freeze.
	// Bumped by applyShading, i.e. whenever ANY shading input changes (mode, sun, sliders, the
	// Hillshade tool's reflectance). A tile's colours are valid exactly while its own stamp matches.
	long styleGen      = 1;
	long lodCellsLeft  = 0;                           // sampled cells still meshable in THIS pass
	bool lodPending    = false;                       // a pass ran short -> more detail still owed
	bool lodTimerArmed = false;                       // one catch-up timer in flight, never a storm

	// --- title-bar zoom readout ---------------------------------------------
	// `titleBase` is whatever the host set (the "i'GMT -- <file>" part); the zoom percentage is
	// appended for display, never stored into it, so re-setting the title cannot accumulate
	// suffixes. sceneSetTitleBase() is the ONE setter.
	std::string titleBase;
	std::string titleExtra;                           // what the DATA adds after the zoom (an Aquamoto
	                                                  // slice's model time); empty for everything else
	QString     titleShown;                           // last string pushed to setWindowTitle (change gate)

	// --- flat-2D (top-down ortho map) toggle --------------------------------
	// One-button switch to a true planimetric map: VE collapsed to 0 (relief flat,
	// z carried by colour only), orthographic top-down camera, rotation/tilt locked.
	// The 3D camera + VE are saved here and restored on toggle back.
	bool   flat2d = false;
	// --- globe (geographic orthographic) view mode --------------------------
	// The THIRD view mode of the 2D/3D toolbar button, offered only for geographic (lon/lat) data.
	// lon/lat/z are mapped onto a real sphere and looked at through the PARALLEL camera, which is
	// what a geographic orthographic projection IS — so there is no hand-written forward projection,
	// no visible-hemisphere test (the depth buffer does it) and no fixed projection centre (dragging
	// the trackball re-centres the hemisphere). The mapping lives in ONE object, `globeXf`, built by
	// sceneGlobeTransform(); every geometry producer reaches it through sceneGeoToWorld /
	// sceneWorldToGeo or through the per-actor filter globeAttachActor() installs.
	//
	// `flat2d` and `globe` are the two flags of ONE tri-state (3-D / flat-2-D map / globe). Their
	// mutual exclusion is maintained by the SINGLE switch sceneSetViewMode() (70_window.cpp) and by
	// nothing else — never set one of them next to the other by hand.
	bool   globe = false;
	// WHICH BODY the data is wrapped onto while `globe` is up. false = the sphere (the globe proper),
	// true = the QSC CUBE (PROJ's +proj=qsc, the fourth view mode). It is deliberately NOT a second,
	// parallel "cube mode": a cube is the same operation as a globe — lon/lat/z onto a 3-D body, seen
	// through the parallel camera — so it reuses this whole engine (globeXf, globeAttachActor,
	// globeDensifyPD, globeClip, the graticule, applyVE's scaling) and changes only the ONE transform
	// that sits in globeXf. SACRED_LAW.md, "same operation, ALWAYS same function": forking a second
	// body pipeline beside this one is exactly what that forbids.
	bool   cube = false;
	// Sphere radius in world units. 180/pi makes one degree of equatorial arc exactly one world unit,
	// i.e. the SAME horizontal unit the flat lon/lat map already uses — so zfac / ve / sceneZRef keep
	// meaning exactly what they meant, and the relief rides the sphere radially at the same VE.
	double globeR = 57.29577951308232;
	vtkSmartPointer<vtkGeneralTransform>   globeXf;    // (lon,lat,z) -> world XYZ; THE mapping
	// The same mapping with the vector lift behind it (kGlobeVectorLift): what every LINE/POINT/POLYGON
	// element wears, so it rides a hair over the skin instead of z-fighting it. Built from globeXf in
	// sceneGlobeUpdateTransform, never independently.
	vtkSmartPointer<vtkGeneralTransform>   globeVecXf;
	// …and the same mapping with ONLY the hair, for a vector that is CLAMPED TO THE GROUND. A draped
	// element carries the terrain's own z per vertex, so it needs no ceiling to clear a raster — it IS
	// on the raster. Both are built side by side in sceneGlobeUpdateTransform, from the same globeXf and
	// the same formula, differing only in how much lift they ask for.
	vtkSmartPointer<vtkGeneralTransform>   globeVecGndXf;
	vtkSmartPointer<vtkTransform>          globeLin;   // its linear half (degrees -> r,phi,theta)
	// The cube body's transform, when `cube` is up. It lives INSIDE globeXf (which keeps its identity
	// as the one mapping object every attached filter already holds); this pointer only exists so the
	// radius / z-scale can be pushed into it on a VE change. -1 = globeXf carries nothing yet, 0 = it
	// is wearing the sphere, 1 = the cube. See sceneGlobeUpdateTransform.
	vtkSmartPointer<vtkAbstractTransform>  cubeXf;
	int    globeXfKind = -1;
	// Per-actor render hook: the transform filter spliced between an actor's own polydata and its
	// mapper while the globe is on, plus the mapper input connection it displaced (restored verbatim
	// when the globe goes off). Keyed by the actor, so an actor deleted meanwhile simply drops out.
	struct GlobeHook {
		vtkSmartPointer<vtkTransformPolyDataFilter> filt;
		vtkSmartPointer<vtkAlgorithmOutput>         savedIn;
		// ...AND the thing that produces it. Holding the port alone is not enough: vtkAlgorithmOutput
		// keeps only a RAW pointer to its producer, so when the mapper's input is replaced below the
		// producer can lose its last reference and be destroyed while this port object survives. The
		// restore on detach then calls GetProducer()->GetExecutive() on freed memory — an access
		// violation that takes the whole window out. It bites hardest when the input was set with
		// SetInputData(), where the producer is an internal vtkTrivialProducer nothing else owns.
		vtkSmartPointer<vtkAlgorithm>               savedProducer;
		// When the actor's geometry had to be REFINED before the transform (globeDensifyPD), the filter
		// is fed a copy — so the copy goes stale the moment the source changes (a line edited, a ruler
		// extended). `srcPD` + `srcMTime` are what the copy was made from and when, so the next sync can
		// tell and re-make it. Null srcPD = no copy was needed, the filter reads the source directly.
		vtkSmartPointer<vtkPolyData> srcPD;
		vtkMTimeType                 srcMTime = 0;
	};
	std::map<vtkActor *, GlobeHook> globeHooks;
	// THE EARTH SHELL (88_volume.cpp earthShellSync): the faint sphere a volume on the globe is read against.
	vtkSmartPointer<vtkActor> earthShell;
	bool   earthOn = true;
	double earthOpacity = 0.15;
	// THE FAR SIDE IS ALWAYS HIDDEN. The terrain sphere occludes itself, but only where there IS
	// terrain: a coastline (or any vector) on the back of the planet has nothing in front of it over a
	// regional grid, and even over a global one a line riding sea level can graze past the limb. So
	// every globe-hooked mapper gets THIS plane — through the planet's centre, normal pointing at the
	// camera, re-aimed every frame — which removes the far hemisphere exactly, geometrically, with no
	// backdrop sphere to swallow a bathymetry grid's own sub-sea-level relief.
	vtkSmartPointer<vtkPlane> globeClip;
	// The globe's FRAME: a lon/lat graticule drawn just above the sphere, which is what a globe has
	// instead of a rectangular axes box (the box is hidden while this is up — rebuildAxisLabels).
	vtkSmartPointer<vtkActor> globeFrame;
	double globeFrameR = -1.0;               // radius the graticule was last built for (rebuild when it moves)
	int    globeFrameStack = 0;              // its rank in the unified draw-order pile (it is a LINE form,
	                                         // so it rides the same pile every other vector does)
	bool   globeFrameCube = false;           // …and which BODY it was built on (sphere and cube share a radius)
	// The graticule is CLAMPED TO THE RELIEF (globeFrameUpdate), so its geometry depends on the
	// surface it was draped over, not on the radius alone: these are the relief's own z limits and the
	// exaggeration in force when the arcs were built. A new grid or a VE change moves the surface, so
	// the frame is rebuilt instead of being left wrapped around the shape of a layer that is gone.
	double globeFrameZ0 = 0.0, globeFrameZ1 = 0.0, globeFrameVE = -1.0;
	bool   imageOnly = false;   // loaded as a bare image (no elevation): readout shows pixel colour, not z
	ImgDN  baseDN;              // the PRIMARY image's pixel values, when it is wider than 8 bits (see ImgDN)
	PaletteLegend palette;      // the PRIMARY image's class legend, when that image is indexed (see
	                            // PaletteLegend); an extra/derived image carries its own on its ExtraObj
	// Images whose FULL-PRECISION (UInt16) source the host still holds (_IMG_ORIG, savefile.jl), by
	// Scene Objects name ("" = the primary image). "Auto histogram stretch (new image)" re-derives an
	// 8-bit image from that source, so the entry only appears for an image that HAS one — on a plain
	// 8-bit image there is nothing wider to stretch from. Set from Julia (gmtvtk_image_set_has_orig_h).
	std::set<std::string> imgHasOrig;
	// Cubes made of Landsat or Sentinel-2 bands, by Scene Objects name: their handle offers "Spectral
	// indices…" on the cube's file. Set from Julia (gmtvtk_set_spectral_cube_h, drop.jl _list_parts!).
	std::set<std::string> specCubeNames;
	// Images that are genuine 3-band RGB, by the same naming. "Explore RGB" splits an image into its
	// colour components, so it is offered ONLY for one that HAS them — Mirone hides the entry for any
	// non-RGB image (mirone.m: `if (ndims(img) < 3), return, end`). Set from Julia
	// (gmtvtk_image_set_rgb_h), which is the only side that knows how many bands an image really has:
	// every image reaches the viewer as an RGBA texture, indexed and grey ones included.
	std::set<std::string> imgRGB;
	// Handles that hold a MASK -- a raster with exactly two states (0/1), whatever kind it arrived as:
	// an 8-bit picture or a 0/1 grid (a tsunami file's inundation footprint is written either way).
	// "Digitize whites" traces the boundary between those two states, so it is offered only for these.
	// Set from Julia (gmtvtk_set_mask_flag_h), the only side that sees the raster's real values.
	std::set<std::string> maskNames;
	// Handles that are a Streaming Earth's scaffold image (gmtvtk_set_stream_base_flag_h): never shown, so no
	// Image row and no image tools; a Projection row instead.
	std::set<std::string> streamBaseNames;
	// The FILES an element is made of, keyed by the element's own name (a .vrt's sources, set by the
	// host: gmtvtk_set_source_files_h). Scene Objects lists them under that element's group, each with
	// a "Load file" menu.
	std::map<std::string, std::vector<std::string>> srcFiles;
	// The BANDS a multi-band element holds (a cube), keyed the same way (gmtvtk_set_source_bands_h):
	// one row each under its group, with a "Load band" menu (g_juliaBandRow).
	std::map<std::string, std::vector<std::string>> srcBands;
	// The TABLES an element carries with it (an HLS cube's time series: date, mean, clear fraction), keyed
	// the same way (gmtvtk_set_source_tables_h). The table lives in the host, in memory; its row (under
	// the element's group) offers Show table / Plot in the X,Y tool / Save as (g_juliaTableRow).
	std::map<std::string, std::vector<std::string>> srcTables;
	// The SEGMENT of a line overlay that a right-click in the VIEW landed on, while that click's menu is
	// open (-1 otherwise, e.g. a menu opened from the Scene Objects row = the whole element). A traced
	// mask outline is one overlay of many polygons: its Area / Delete act on the polygon clicked.
	int menuSeg = -1;
	bool   emptyStart = false;  // full-chrome launcher with no data yet (hidden placeholder); drop -> promote
	bool   gridAdopted = false; // a real grid was dropped onto an imageOnly canvas (Background region /
	                            // bare image) and adopted as the hover heightfield -> readout shows z,
	                            // NOT pixel colour, even though the canvas itself stays imageOnly
	bool   layerImgMode = false;// base is a grid shown as a FLAT illuminated IMAGE (3-D-cube layer scrub,
	                            // gmtvtk_show_layer_image_h): a flat quad + hillshade texture, full-res z in
	                            // gridZ for the readout. A same-size layer switch just repaints the texture
	                            // (no geometry rebuild). Cleared by buildSceneContent (any real surface build).
	int    layerTexW = 0, layerTexH = 0;   // baked hillshade texture size (<= grid size; capped so a huge
	                            // cube's per-layer bake stays cheap). Fast-repaint reuses the texture iff these match.
	bool   customLayerTexture = false;  // the drape texture was supplied ALREADY COMPOSITED by the host
	                            // (gmtvtk_show_layer_rgba_h, e.g. Aquamoto's dry/wet blend) instead of baked
	                            // here from a single CPT + illumination -- rebakeLayerImage/refineLayerDetail
	                            // must never regenerate it from gridZ+cpt, or they would silently overwrite it.
	// Aquamoto hillshade: shade the host-composited texture through the SAME applyReliefShade the whole
	// app uses (bakeAquaShade), so the Shading dock's Hillshade drives the tsunami too. aquaBaseRGBA is
	// the UNSHADED composite (row-major, row0=south, nx*ny*4) re-shaded on every dock change; aquaBathyZ
	// is the static bathymetry (column-major, like gridZ) = the LAND surface, while gridZ carries the
	// per-slice stage = the WATER surface. Empty -> not an Aquamoto layer, bakeAquaShade is a no-op.
	std::vector<unsigned char> aquaBaseRGBA;
	std::vector<float>         aquaBathyZ;
	// THE LIT layer picture (aquaBakeNodes, 40_shading.cpp) the 3-D surface's vertices are coloured from,
	// cached per shading generation (styleGen) so every LOD tile of one pass reads the same bake.
	std::vector<unsigned char> aquaLitRGBA;
	long                       aquaLitGen = 0;
	// "Sat img" is on: the land side shows the satellite picture AS IT IS, no light over it.
	bool                       aquaLandPlain = false;
	// WHICH pixels are dry land, decided ONCE by the host that composited them (`_aqua_indland`,
	// aquamoto.jl) and pushed WITH the composite. Same layout as aquaBaseRGBA: one byte per node,
	// row-major, row 0 = south, 1 = land. The shading below splits the two sides BY THIS MASK and
	// never by a test of its own — re-deriving it here was one operation with two implementations
	// (SACRED_LAW.md), and the moment they disagreed the relight lit a land pixel with the water
	// light and the dry/wet split vanished on screen.
	std::vector<unsigned char> aquaLandMask;
	AquaSideShade aquaWaterShade;   // WATER image's OWN light (updated only when Water is the selected side)
	AquaSideShade aquaLandShade;    // LAND  image's OWN light (updated only when Land  is the selected side)
	bool aquaShadeSelWater = true;  // which side the Shading dock edits (Shade Water/Land radio). PURE
	                                // selector: flipping it changes NOTHING visible, NOT the colorbar --
	                                // it only routes the NEXT shading edit to water (true) or land (false).
	// WHICH SIDE THE ILLUMINATION DIALOG IS AIMED AT. -1 = the whole window (every ordinary window, and
	// the toolbar button on an Aquamoto one); 0 = the tsunami's WATER side; 1 = its LAND side. Set by
	// the two palette buttons beside Shade Water / Shade Land (75_aquamoto.cpp) and by the toolbar
	// button, ALWAYS immediately before the dialog is opened, so the dialog never inherits a stale aim.
	// The method picked in the dialog then lands on that side alone -- a tsunami layer is two images
	// standing on two surfaces (SACRED_LAW.md, two-surface illumination law), so each side's method is
	// its own choice.
	int  aquaIllumSide = -1;
	// 3-D-cube shading selection. A cube layer can be shown either as the fast flat shaded IMAGE (the new
	// "Shaded image (2-D)" algorithm) or, if the user picks one of the surface looks (Cast shadows /
	// Hillshade Lambert / grdimage) in the Shading dock, as a real 3-D surface with that look. The dock
	// re-renders the CURRENT layer through g_juliaCubeLayer when the choice changes.
	bool   isCube = false;      // this window is showing a 3-D-cube layer (cube layer switches read cubeFlatImg)
	std::string cubeTarget;           // the layered element the cube layer slider drives now (cubeSliderFollow)
	std::set<std::string> cubeVisPrev; // layered elements on screen at the last follow (which one was just turned on)
	int    cubeNLayers = 0;     // >1 iff the BASE surface is a 3-D-cube variable (its menu offers "Cube layers…")
	// A CUBE LAYER IS A GRID AND OPENS LIKE EVERY OTHER GRID -- a real 3-D surface, coloured through
	// its own CTF, with the Surface / Color Bar / Axes rows a grid has and no draped texture. This
	// used to default to TRUE, so a cube (and a .vrt band stack) came up as a baked flat IMAGE with
	// an "Image drape" row in Scene Objects -- the same data wearing a different display than a plain
	// grid, which is exactly the fork SACRED_LAW.md forbids. "Shaded image (2-D)" still switches into
	// the flat look, for a cube and a plain grid alike, because that is a SHARED control
	// (sceneSetShadedImage2D) and not something a file kind gets to decide on the user's behalf.
	bool   cubeFlatImg = false; // render the base grid as the flat shaded IMAGE (else a real 3-D surface)
	int    cubeLayerCur = 0;    // current cube layer index (0-based) + colour-range choice (bookkeeping)
	int    cubeUseGlobal = 0;
	QCheckBox *cbFlat = nullptr, *cbShadow = nullptr, *cbHillL = nullptr, *cbHillG = nullptr, *cbPBR = nullptr;   // Shading dock checkboxes
	std::function<void()> syncFlatEnable;   // grey out the Shading controls that do nothing on a flat baked image
	std::function<void()> syncFlatBox;      // point "Shaded image (2-D)" at the layer the window is SHOWING
	                                        // (checked + enabled state). Re-run wherever the active grid can
	                                        // change — refreshGridColorbar — so the box never describes a
	                                        // layer that is no longer on screen.
	// Base grid's CPT (control nodes) + geographic flag, kept so the Shading dock can rebuild the base as
	// a flat IMAGE or a real SURFACE on demand (rebuildBaseFromStored) from s->gridZ without the host.
	std::vector<double> baseCz, baseCrgb;
	std::string baseCptName;                 // the base grid's palette name (ExtraObj::cptName's twin)
	int    baseGeog = 0;
	// Hi-res zoom detail tile: on camera-settle a sharper texture of just the visible region is baked and
	// laid over the base drape, so a deep zoom is crisp without paying for it during scrubbing.
	vtkSmartPointer<vtkActor>     layerDetail;
	vtkSmartPointer<vtkImageData> layerDetailImg;
	vtkSmartPointer<vtkCallbackCommand> layerCamCmd;   // camera observer -> schedules a settle refine
	QTimer *layerDetailTimer = nullptr;                // debounce (bake only after the camera stops)
	double  layerDetailReg[4] = { 0, 0, 0, 0 };        // baked tile region (true W,E,S,N); skip if unchanged
	// TRUE-SCALE geometry: the primary surface is an FV MESH (a GMT solid, a poly2fv mesh, a dropped
	// .vtk mesh) whose vertices are real coordinates in one common unit -- a sphere of radius 1 is 2
	// wide and 2 TALL. The grid relief normaliser (sceneZRef: z span -> a tenth of the horizontal span)
	// is a GRID convention and squashes such a body flat (a unit sphere came out 10x flatter than wide:
	// a cookie). So for a mesh zfac stays 1 and GMTfv.zscale is the ONLY exaggeration, exactly as
	// view_fv documents it. Set through the build contract (buildSceneContent's trueScaleMesh), so any
	// later grid/image build into the same window clears it by construction.
	bool   fvTrueScale = false;
	bool   fvSolid = false;     // window's content is a body-button GMT solid (cube/sphere/torus/…) built
	                            // in place by gmtvtk_promote_fv_h -> a later body click REPLACES it here
	double sav_pos[3] = {0, 0, 0};
	double sav_foc[3] = {0, 0, 0};
	double sav_vup[3] = {0, 0, 1};
	int    sav_parallel = 0;
	double sav_ve = 1.0;
	bool   sav_surfLit = true;

	// --- shading state, live-tunable from the Shading dock ------------------
	// A controllable directional KEY light (azimuth/elevation, like a GMT hillshade
	// sun) + a dim FILL so shadowed slopes aren't pure black. No LightKit (its angles
	// are camera-relative and not user-controllable) and no IBL by default.
	vtkSmartPointer<vtkLight>     keyLight, fillLight;
	vtkSmartPointer<vtkTexture>   envTex;
	vtkSmartPointer<vtkSSAOPass>          ssao;   // persistent passes: rebuilding them every
	vtkSmartPointer<vtkToneMappingPass>   tone;   // applyShading() leaks their GPU FBOs (VTK warns
	vtkSmartPointer<vtkOpenGLFXAAPass>    fxaa;   // "FrameBufferObject should have been deleted")
	vtkSmartPointer<vtkCameraPass>        shadowCam;   // cached cast-shadow opaque sequence (sun self-shadowing terrain)
	vtkSmartPointer<vtkShadowMapBakerPass> shadowBaker; // its depth-map baker (resolution lives here)
	double ssaoRadius = 0.5, ssaoBias = 1e-4;
	// THE BASE RELIEF'S OWN lighting + shading set. Every dropped grid holds the same struct
	// (ExtraObj::look), so "how is this layer shaded" has ONE shape and ONE resolver for every
	// layer in the window -- lookOfActor() below. Nothing here is window-wide any more.
	LayerShade look;
	double lightIntensity = 1.0, fillIntensity = 0.35, envIntensity = 1.0;
	bool   useSSAO = true, useTone = true, useFXAA = true, useIBL = false;
	// SSAO IN THE FLAT 2-D MAP is off unless the user turned it on WHILE in 2-D (the Illumination
	// dialog's SSAO box). It darkens creases of a relief seen from the side; on a map seen straight down
	// it barely shows, and its buffers are the biggest of a window's (user's order, 2026-11-13).
	bool   ssaoIn2D = false;
	bool   useShadows = false;        // sun cast-shadows (terrain self-shadowing) — OFF by default (opt-in; mutually exclusive with useHillshade)
	int    shadowRes  = 2048;         // shadow depth-map resolution (higher = crisper shadow edges)
	// METHOD 7's own copies of three of those passes. The flat-image bake cannot run through VTK's
	// passes (a tone pass over an already-toned texture tones it twice, and a flat quad has nothing to
	// occlude or shadow), so applyPBRShade does the same three things itself, from the grid, and reads
	// THESE. Separate from useTone/useSSAO/useShadows because those switch GPU passes on. Defaults are
	// method 1's (tone and occlusion on, shadows off), so the two methods start from one picture.
	bool   bakeTone = true, bakeAO = true, bakeShadows = false;
	// --- EXTERNAL illumination (View > "Illumination (Hillshade)…", port of Mirone shading_params.m).
	// A per-node REFLECTANCE grid computed by GMT grdgradient in Julia (src/hillshade.jl) and pushed
	// down by gmtvtk_set_shade_intensity_h. When it is present the shade engine takes the intensity
	// from HERE instead of deriving one from the surface normal — the modulation itself stays
	// gmtIlluminate(), the one HSV modulator (SACRED_LAW: same operation, same function). Sampled by
	// WORLD POSITION (sampleGrid), so it serves the surface, the LOD tiles, the flat-image bake and
	// the Aquamoto composite alike, at any resolution and with no index bookkeeping.
	//
	// TWO of them, for the same reason the Shading dock keeps two AquaSideShade snapshots: an Aquamoto
	// tsunami layer is TWO images with TWO surfaces -- water stands on the live stage, land on the
	// static bathymetry -- so ONE reflectance cannot describe both. The tool computes each side's
	// reflectance from that side's OWN surface and pushes it here; every other window has water only.
	ExternShade shadeIn;             // the window's reflectance (in Aquamoto: the WATER side's)
	ExternShade shadeInLand;         // Aquamoto only: the LAND side's own reflectance

	// DAY / NIGHT: a FACTOR multiplied into the colour a bake already decided, never a light and never
	// part of the dock's state (dayNightFactor / applyDayNight, 40_shading.cpp). The sub-solar point
	// comes from the host (GMT.solar). `on` gates every call, so off = bit-identical bakes.
	struct DayNightShade {
		bool   on       = false;     // the whole feature's gate (gmtvtk_set_daynight_h)
		double sunLon   = 0.0;       // sub-solar point, degrees
		double sunLat   = 0.0;
		double twilight = 6.0;       // half-width of the dusk band, in DEGREES OF SOLAR ELEVATION
		double night    = 0.42;      // the deep-night factor (1 = no darkening at all)
	};
	DayNightShade dayNight;
	// "Remove illumination" (the tool's ✕, Mirone's ImageResetOrigImg_CB): NO light at all — the
	// surface renders UNLIT with its plain CPT colours. Distinct from every look toggle, because
	// "no hillshade" still leaves the PBR scene lights on and the grid still looks illuminated.
	// Cleared by anything that turns a light back on (the dock's looks, the sun sliders, a new model).

	bool   matteSurf = false;        // fv colour mesh: keep s->surf MATTE (Phong, no specular/IBL) so the
									 // data colour reads true; glossy PBR mirrored the bright sky env to grey
									 // on up-facing facets. applyShading honours this (else it re-clobbers it).

	std::vector<Overlay> overlays;   // GMTdataset line/point overlays (per-element context menus)
	std::vector<Curtain> curtains;   // Fledermaus vertical image curtains hung along an XY track
	// The LEVEL SLIDER of a picture-sheet stack (gmtvtk_sheet_slider_h): an upright axis at TRUE (sheetX, sheetY)
	// from the ground to the top level, a tick per level and a knob the view drags (GLView, sheetKnob*); every
	// sheet of `sheetGroup` above the knob is hidden. Level k (1..n) sits at z = sheetZ0 + k*sheetDz. The
	// actors ride the window scales like the sheets (applyVE -> sheetSliderScale).
	vtkSmartPointer<vtkActor> sheetAxis, sheetTicks, sheetKnob;
	vtkSmartPointer<vtkBillboardTextActor3D> sheetKnobText;
	vtkSmartPointer<vtkActor> sheetSel;       // the CHOSEN sheet's thin red outline (gmtvtk_sheet_select_h), at
	double sheetSelZ = 0.0;                  // its sheet's height; hidden with its level
	double sheetX = 0.0, sheetY = 0.0;
	int sheetN = 0, sheetK = 0, sheetVeOwner = -1;
	bool sheetDrag = false;
	std::string sheetGroup;
	double sheetZ0 = 0.0, sheetDz = 1.0;
	std::vector<std::string> sheetLabels;
	std::vector<ExtraObj> extras;    // grids/images dropped into this window after it opened
	std::vector<SymbolLayer> symbols;       // screen-constant glyph layers (volcanoes, seismicity, …)
	vtkSmartPointer<vtkCommand> symSizeCmd; // per-frame rescale observer, installed once (addSymbols)
	vtkSmartPointer<vtkCommand> arrowHeadCmd; // per-frame observer keeping drawn arrows' heads pixel-sized (85_polygon.cpp)

	// --- coordinate reference system (CRS) ----------------------------------
	// The single per-window store of the data's georeferencing, pushed down from Julia
	// (gmtvtk_set_crs) which resolves all three interchangeable forms via GMT.jl. An empty CRS
	// (no proj4/wkt and epsg==0) means UNREFERENCED data -> the Geography menu stays disabled, since
	// placing GSHHG coastlines/borders/rivers needs a reference frame.
	std::string crsProj4, crsWkt;
	int         crsEpsg = 0;
	QMenu *geoMenu = nullptr;   // the Geography menu (built disabled; enabled once a CRS is set)
	QMenu *elasticMenu = nullptr;   // Seismology > Elastic deformation (disabled until a CRS is set)
	// The Geophysics menu is PAGED (a discipline chooser that rotates into Tsunamis / Seismology /
	// Magnetics / Gravity / Plates and back). Which page it is showing is real window state — a
	// session that puts the window back has to put the menu back too — so the page id is recorded
	// here and `gphySetPage` is how anything outside the menu code puts it back. 0 = the chooser.
	int gphyPage = 0;
	// SCENE OBJECTS, HELD STILL. While this is set, `rebuildSceneObjects` does nothing: an animation
	// that adds an element per frame would otherwise rebuild the whole tree tens of times a second
	// and the panel flickers like a strobe (the satellite one-day run, satellite.jl). Set and cleared
	// through gmtvtk_freeze_scene_objects_h, which rebuilds ONCE on the way out — so the rows the user
	// ends up with are the same rows an unfrozen run would have left, just built once instead of 360
	// times. Never set for anything the user is expected to interact with mid-run.
	int objFrozen = 0;
	std::function<void(int)> gphySetPage;
	bool hasCRS() const { return !crsProj4.empty() || !crsWkt.empty() || crsEpsg != 0; }

	// --- Swipe / Link tool (two ways to compare two rasters) -----------------
	// One toolbar slot, two modes (57_swipe.cpp) — `swipeToolMode` picks which one `swipeAct`'s
	// toggle drives, mirroring the 2D/3D flyout's shape (icon + dropdown) but each mode needs its own
	// partner-resolution flow before it can turn on, so the dropdown only SELECTS a mode; the slot
	// click is what toggles the selected mode on/off.
	enum class ToolMode { Swipe, Link };
	ToolMode swipeToolMode = ToolMode::Swipe;

	// Swipe: ONE camera-aligned cut plane, given to both paired layers of THIS window with opposite
	// normals: A keeps the half LEFT of the divider, B the half right of it. The props are RAW
	// (non-owning) identity handles — every use re-validates them against the live layer list, so a
	// layer deleted while the tool is on simply drops out. `swipeSavedVis` is the visibility of every
	// raster before the tool hid the non-paired ones; it is replayed when the tool switches off.
	bool   swipeOn   = false;
	double swipeFrac = 0.5;          // divider position as a fraction of the render-window width
	vtkProp3D *swipeAProp = nullptr;
	vtkProp3D *swipeBProp = nullptr;
	vtkSmartPointer<vtkPlane> swipePlaneA, swipePlaneB;
	vtkSmartPointer<vtkCallbackCommand> swipeCamCmd;   // camera-modified: keep the cut screen-vertical
	QAction *swipeAct = nullptr;      // the shared toggle (enabled per the ACTIVE mode's own usability)
	QToolButton *swipeToolBtn = nullptr;  // the VISIBLE toolbar button -- swipeAct is never added to the
	                                     // toolbar itself (see 70_window.cpp), so its enabled/checked
	                                     // state does not reach the screen on its own; every setter
	                                     // that touches swipeAct's enabled state must ALSO touch this.
	QWidget *swipeBar = nullptr;      // the draggable divider overlay, parented on `widget`
	std::vector<std::pair<vtkProp3D*, int>> swipeSavedVis;

	// "Download grid" button pinned to the bottom-centre of an Ocean Color browse image (the L4 PNG a
	// double-click in the browser placed here). It is a real QPushButton parented on `widget`, like
	// swipeBar above, repositioned from the image actor's own bounds before every render — so it
	// tracks pan/zoom/rotate and disappears with the image. `ocBtnOwner` is the ExtraObj name it
	// belongs to and `ocBtnUrl` the L3 netCDF address it downloads (see src/oceancolor.jl).
	QPushButton *ocBtn = nullptr;
	std::string  ocBtnOwner, ocBtnUrl;

	// Link shows ONE of a pair at a time instead of splitting them across a divider: a right-click
	// swaps which one you are looking at, at whatever zoom you are already at. Two flavours, picked
	// by what the window actually holds (57_swipe.cpp):
	//   IN-WINDOW  — this window holds >=2 rasters: the SAME pairing swipeLayers/swipePartnerDialog
	//     give Swipe, and the right-click just flips which of the two is visible. The camera is NEVER
	//     touched, which is exactly what "respecting the current zoom" means — nothing about the view
	//     moves, only which raster is drawn. `linkAProp`/`linkBProp` are RAW, non-owning identity
	//     handles re-validated against the live layer list on every use (same convention as Swipe's
	//     own aProp/bProp); `linkSavedVis` is every raster's visibility before Link hid the non-paired
	//     ones, replayed when Link switches off.
	//   CROSS-WINDOW — this window holds only ONE raster: the partner is ANOTHER OPEN WINDOW whose
	//     data frame overlaps this one's, and the right-click raises it framed on the region THIS
	//     window is currently showing. `linkPartnerScene` holds it, set on BOTH scenes so the gesture
	//     works from either side; it is a RAW handle too, always re-validated with sceneAlive() before
	//     use (a partner window closed meanwhile is simply dropped, never dereferenced).
	// The gesture is PRESS-AND-HOLD, not a toggle: hold the right button to peek at the other one,
	// release to snap back to the one you started on. `linkPeeking` is that held state (so a peek
	// interrupted by the tool switching off, or by a layer disappearing, still snaps back);
	// `linkPeekFilter` is the QObject event filter on `widget` that owns the raw press/release —
	// installed while Link is on, removed when it is off, so right-drag zoom behaves normally again.
	bool   linkOn = false;
	bool   linkPeeking = false;
	QObject *linkPeekFilter = nullptr;
	vtkProp3D *linkAProp = nullptr;
	vtkProp3D *linkBProp = nullptr;
	Scene *linkPartnerScene = nullptr;
	std::vector<std::pair<vtkProp3D*, int>> linkSavedVis;

	QAction *act2D = nullptr;        // shared checkable "Flat 2D (map)" action (toolbar + View menu)
	// Refresh the 2D/3D/Globe toolbar button (its glyph + which mode is ticked) from the CURRENT mode.
	// act2D's toggled() cannot carry this on its own: 3-D and the globe both leave it unchecked, so a
	// 3-D -> globe switch emits nothing. sceneSetViewMode calls this instead — one notification, every
	// transition, whichever direction.
	std::function<void()> syncViewMode;
	// Set the instant this window starts being destroyed, and checked by sceneAlive(). Registration
	// in g_scenes says the STRUCT is still there; it says nothing about the WIDGETS, and ~QWidget has
	// already destroyed every child by the time Qt emits destroyed(). Anything that reacts to a
	// window dying — an X,Y plot's own destroyed handler rebuilding this window's Scene Objects dock
	// is the case that caught it — would then paint a dock whose contents are freed memory.
	bool tearingDown = false;
	// A HELPER WINDOW IS NOT ONE OF THE USER'S WINDOWS. The off-screen staging window the Aquamoto
	// "Combined image" renders in (gmtvtk_open_empty_offscreen) is built by the very same builder as a
	// real viewer, so without this flag it took a taskbar button, an Alt-Tab slot and a place in
	// `g_openWindows` — and a user who closed every window he could see was left with an invisible one
	// he could not reach, holding the session (and its RAM) open. Set only by that call; it removes the
	// window from the count and has it closed with the last real one.
	bool helperWindow = false;
	QWidget *objPanel = nullptr;     // Scene Objects dock content (rebuilt when overlays change)
	QDockWidget *objDock = nullptr;  // the Scene Objects dock itself (re-shown when the first nested rect lands)
	FoldTitleBar *objFoldBar = nullptr;  // Scene Objects dock fold toggle (call ->onClick() to fold/unfold programmatically)
	FoldTitleBar *shadeFoldBar = nullptr; // Shading dock fold toggle (Surface row click folds/un-folds it via toggleShadingFold)
	QDockWidget *shadeDock    = nullptr;  // the Shading dock itself (re-shown when an empty launcher is promoted to a grid)
	std::string surfName;            // Scene Objects label for s->surf ("" -> "Surface"; named solids set it)
	bool transplantUndoAvail = false; // a transplant is applied + not yet undone -> offer "Undo transplant" (Julia toggles this via gmtvtk_set_transplant_undo)
	QPlainTextEdit *console = nullptr;   // Julia console dock output (commands eval'd in Main via g_juliaEval)
	QPlainTextEdit *errConsole = nullptr; // read-only message log: execution errors from background callbacks (gmtvtk_log_error)

	// --- bottom-RIGHT status corner (QGIS-style) + the Messages dock --------
	// The message log used to be an "Errors" tab inside the Panels dock; it now lives in its own
	// "Messages" dock, opened by the speech-bubble button of the status corner (buildIGStatusBar,
	// 70_window.cpp) and hidden until then. `crsChip` shows the window's EPSG (000 = unreferenced).
	QDockWidget *msgDock   = nullptr;   // the "Messages" dock holding errConsole (starts hidden)
	QToolButton *msgBtn    = nullptr;   // status-corner speech bubble opening it (red dot = unread)
	bool         msgUnread = false;     // log grew since the dock was last opened
	QToolButton *crsChip   = nullptr;   // status-corner CRS chip ("EPSG:4326" / "EPSG:000")

	// --- bottom docks: Julia Console / Profile (MATLAB-style) ---------------
	// Each opened and closed by its own button in the centre of the status bar (buildIGStatusBar,
	// 70_window.cpp). The Profile button exists on screen only while there is a profile to show.
	QDockWidget *conDock  = nullptr;   // "Julia Console" dock (starts hidden)
	QDockWidget *profDock = nullptr;   // "Profile" dock (starts hidden)
	QToolButton *conBtn   = nullptr;   // status-bar centre: console toggle
	QToolButton *profBtn  = nullptr;   // status-bar centre: profile toggle (hidden until a profile exists)
	QToolButton *axesBtn  = nullptr;   // status-bar centre: cube axes on/off (3-D views only)
	QToolButton *gizBtn   = nullptr;   // status-bar centre: gizmo on/off (3-D views only)
	QToolButton *playBtn  = nullptr;   // status-bar centre: play / pause (only while an animated model is shown)
	std::vector<MeshAnim> anims;       // the animated models of this window
	QToolButton *veChip   = nullptr;   // status-bar corner: "VE ×n" of the active layer, opens its dialog (3-D only)
	QTableView *dataTable       = nullptr;   // LAST floating table popped for this window by
	                                         // gmtvtk_set_table (show_table). Kept only so
	                                         // gmtvtk_scene_state can report its row count; the dialog
	                                         // itself is parentless and self-deleting (nulls this).

	// --- point-cloud rubber-band selection (Ctrl+right-drag) ----------------
	// Ported from GMTF3D f3d_ext_interactor.cxx: drag a box to (de)select points; the
	// picked set is highlighted (caller colour) and kept for the host to read back.
	vtkSmartPointer<vtkPolyData>  cloudPD;        // the point cloud (set by view_points; null for grids)
	std::string hoverInfo;                        // text of the symbol tooltip currently shown ("" = none)
	bool   rbEnabled   = false;                   // rubber-band selection active (point clouds only)
	bool   rbSelecting = false;                   // mid Ctrl+right-drag or Shift+left-drag
	bool   rbByLeft    = false;                   // ...and it is the Shift+left one
	bool   rbConsume   = false;                   // swallow the context menu this right-release triggers
	int    rbX0 = 0, rbY0 = 0;                    // drag start (VTK display px)
	double rbR = 0.83, rbG = 0.83, rbB = 0.83;    // highlight colour for the picked points
	vtkSmartPointer<vtkActor2D>   rbBox;          // the 2D selection rectangle overlay
	vtkSmartPointer<vtkPoints>    rbBoxPts;
	vtkSmartPointer<vtkActor>     rbHL;           // highlight overlay (selected points drawn on top)
	vtkSmartPointer<vtkPoints>    rbHLPts;
	vtkSmartPointer<vtkPolyData>  rbHLPoly;
	std::set<vtkIdType> rbSel;                    // current selection (point ids into cloudPD)
	std::vector<std::vector<vtkIdType>> rbUndo;   // prior selection states (Ctrl+Z undo)
	vtkSmartPointer<vtkCallbackCommand> rbCmd;

	// A TSUNAMI window (the Aquamoto viewer's, or a staging / side-popup one aquamoto.jl opens). Its only
	// effect: such a window never wears the NaN backdrop (nanPlaneUpdate). Set by sceneSetAquaWindow.
	bool aquaWindow = false;
	Gizmo *giz = nullptr;       // interaction gizmo (owns its own drag observers)

	// middle-button: pan while dragging, recenter rotation centre on a click (no drag)
	vtkSmartPointer<vtkCallbackCommand> midCmd;
	bool   midDown = false, midMoved = false, midPicked = false;
	int    midX = 0, midY = 0;
	double midPick[3] = {0, 0, 0};

	// --- profile track (Ctrl+left-drag): sample surface elevation along a line --
	vtkSmartPointer<vtkActor>       profLine;          // 3D drape polyline laid on the relief
	vtkSmartPointer<vtkPolyData>    profPD;            // its geometry (TRUE coords) — for restyle + save
	vtkSmartPointer<vtkTexture>     profStripe;        // 1-D stipple texture for dashed/dotted style
	vtkSmartPointer<vtkCellLocator> surfLoc;           // built lazily from surf polydata (TRUE coords)
	class ProfilePanel *prof     = nullptr; // 2D (s,z) panel (a tab in the bottom dock)
	int    profStyle = 0;                              // 0 solid, 1 dashed, 2 dotted
	int    profStack = 0;                              // its rank in the SHARED draw-order pile: the track is
	                                                   // a vector like any other, so it obeys the same
	                                                   // "vectors above every raster" law (gatherStackItems)
	bool   profiling = false;
	double track0[2] = {0, 0};                         // press point in TRUE (x,y)
	double track1[2] = {0, 0};                         // end point in TRUE (x,y) — last drag/edit position
	bool   profEdit = false;                           // its two ends are under vertex edit (EditVerts, 85)
	// The marker on the track — the 3-D twin of the Profile panel's curve marker. The PANEL owns its
	// position (ProfilePanel::markerX, a distance along the track); this actor only shows it.
	vtkSmartPointer<vtkActor>    profMark;
	vtkSmartPointer<vtkPolyData> profMarkPD;
	bool   profMarkDrag = false, profMarkMoved = false;
	int    profMarkPX = 0, profMarkPY = 0;             // press position (display px)
	std::vector<double> profS, profZ;                  // last profile (along-track distance, elevation)
	QString profDistUnit;                              // profS's unit, as the distance engine names it ("m", "km", "units")

	// --- polygon draw / edit tool (toolbar polygon button) ------------------
	// Draw mode (polyMode, toolbar toggle on): left-click adds a vertex, right-click removes the
	// last, double-left-click closes the polygon. Idle (polyMode off): double-click ON a finished
	// polygon enters edit mode (polyEdit) — square handles at the vertices, click-drag moves one.
	// The toolbar offers five draw tools, all routed through this one machinery. Polygon, polyline,
	// rectangle and circle all finalize into a `Polygon` (a vertex ring; polyline is the only open
	// one) and so share preview / edit / delete / Scene-Objects / Line-Properties code. Text places
	// a billboard label instead. polyShape selects which tool the active (checked) button drives.
	enum ShapeKind { SH_Polygon, SH_Polyline, SH_Line, SH_Rect, SH_Circle, SH_Text, SH_RectN, SH_Fault, SH_Ruler,
	                 SH_Symbol,                                   // Symbols flyout: one click places polySymCode
	                 SH_LineArea,                                 // a straight line inside its own rectangle
	                 SH_TideGauge,                                // Tsunamis > Plot virtual tide gauges: one circle per click
	                 SH_Arrow };                                  // drawn like SH_Line, ends as a one-arrow arrow layer
	ShapeKind polyShape = SH_Polygon;                  // active tool while polyMode is on
	std::string polySymCode = "c";                     // GMT symbol code the SH_Symbol tool places
	std::vector<Polygon> polys;                        // finished polygons / polylines / rects / circles
	// "Point at a line" pick a tool can ARM (Plates > Euler rotations' "Pick in view" / "Rect
	// select"). Deliberately generic — any later tool that needs the user to point at lines reuses
	// this one mechanism, not its own.
	//   1 = CLICK: each left click resolves the line under the cursor through the SAME hit tests the
	//       double-click edit path uses (polyHitPolygon, then pickOverlayAt). Stays armed, so several
	//       lines can be collected; the tool disarms it.
	//   2 = RECT: two clicks (anchor, opposite corner) rubber-band a rectangle — drawn by the SAME
	//       preview the rectangle DRAW tool uses (polyRebuildPreview) — and every line with a vertex
	//       inside it answers at once. One-shot: it disarms itself on the second click.
	// `vectorPickCB` gets the Scene Objects labels, one per line, '\n'-separated ("" = nothing hit).
	int  vectorPickMode = 0;
	// CLICK mode only: fire on a LEFT DOUBLE-click instead of a single click (Compute Euler pole's
	// "Pick lines from Figure"). Same hit test, same callback — vectorPickFire is the one resolver;
	// this only says WHICH mouse event calls it.
	bool vectorPickDbl = false;
	bool vectorPickDrawing = false;                    // RECT: the anchor click has happened
	std::array<double,3> vectorPickAnchor{ 0, 0, 0 };  // RECT: that anchor, in TRUE world coords
	int  vectorPickPrevShape = 0;                      // RECT: polyShape before the preview borrowed it
	std::function<void(const std::string &)> vectorPickCB;
	// vectorPickMode == 3: a POINT pick — the click answers with the world (x,y) it landed on rather
	// than with whatever element sits there. The Shape detector (floodfill.m's magic wand) needs the
	// seed point itself, not a line. Same arming/disarming and the same left-click consumption as the
	// element picks above, so an armed seed pick can never leak into a camera rotate either.
	std::function<void(double, double)> seedPickCB;
	// Tool dialogs whose scene footprints are on this window (Sentinel-2, Landsat): a plain left CLICK in
	// the view (released within 3 px of the press: never a pan) goes to each as what=<verb>, px, py in
	// TRUE world coords, and the dialog chooses the scene under it. (tool, verb); gmtvtk_set_click_tool_h.
	std::vector<std::pair<std::string, std::string>> clickTools;
	// …and how the user says "that's all of them": a right-click or a double-click, both routed here
	// (the tool's own button works too). Only the multi-seed collector sets this.
	std::function<void()> seedPickEndCB;
	// The window's own "plot a seismicity catalog" step (sendSeismicity, 70_window.cpp): ensure a base
	// map, append the VISIBLE region, hand the block to Julia. Held here so the whole path — not just
	// the Julia half — can be driven without the modal dialog (gmtvtk_seismicity_send_test).
	std::function<void(const std::string &)> sendSeismicityFn;
	std::vector<MecaGroupProps> mecaGroups;            // one entry per focal-mechanism batch groupName
	std::vector<MecaBall> mecaBalls;                   // one entry per plotted event (drag + anchor line state)
	int    mecaDrag = -1;                               // index into mecaBalls being click-dragged (-1 = none)
	// Scene Objects group rows the USER has opened by hand, keyed by their label. rebuildSceneObjects
	// throws the whole tree away and builds a new one on every change, so without this every manual
	// unfold would snap shut again on the next rebuild. A grid group starts FOLDED (only the container
	// row shows, not Surface/Color Bar/Axes) and appears here once opened.
	std::unordered_set<std::string> objExpanded;
	// A panel rebuild has been asked for from inside a row's own handler and is waiting for the
	// current event to finish (sceneQueueRebuildObjects, 50_scene.cpp). Rebuilding the tree deletes
	// every row widget in it, including the checkbox Qt is still dispatching, so it may never happen
	// inline. Coalesces: many requests in one event produce one rebuild.
	bool   objRebuildQueued = false;
	int    vecSeq = 0;                                  // monotonic seed for shared vector-pile stack ranks
	int    surfStack = 0;                               // base relief's rank in the GRID pile (base + grids)
	int    gridSeq   = 0;                               // monotonic seed for grid-pile ranks (newest on top)
	int    gridTagSeq = 0;                              // monotonic seed for UNIQUE grid GROUP tags (never reused;
	                                                    // -1 is reserved for the base relief grid)
	std::vector<TextLabel> texts;                      // user-placed text labels
	std::vector<MovieAnno> movieAnnos;                 // movie frame labels (-L) + progress bars (-P)
	int    movieAnnoSeq = 0;                           // monotonic id seed; ids are never reused
	vtkSmartPointer<vtkCallbackCommand> movieAnnoCmd;  // per-render re-layout (installed with the first one)
	bool   polyMode    = false;                        // draw-mode button toggled on
	bool   polyDrawing = false;                        // mid-building the current polygon
	std::vector<std::array<double,3>> polyCur;         // in-progress vertices (TRUE coords)
	vtkSmartPointer<vtkActor>    polyPreview;          // rubber preview: placed verts + segment to cursor
	vtkSmartPointer<vtkPolyData> polyPreviewPD;
	int    polyPreviewStack = 0;                       // the preview's rank in the SHARED vector pile
	int    polyEdit     = -1;                          // index into polys being edited (-1 = none)
	bool   polyEditMid  = false;                       // polyEdit is a line area edited by its CENTRAL LINE: two
	                                                    // handles at its ends (length + orientation), box follows
	int    polyDragVert = -1;                          // vertex index being click-dragged (-1 = none)
	bool   polyDragWhole = false;                       // Shift+drag in edit mode: translate the WHOLE element
	double polyDragLastW[2] = {0.0, 0.0};              // last picked world (x,y) for the incremental whole-drag delta
	int    textDrag     = -1;                          // index into texts being click-dragged (-1 = none)
	int    symArmed     = -1;                          // index into symbols (an oneShot one) armed for drag by
	                                                    // a double-click — PERSISTS like polyEdit, until toggled
	                                                    // off by another double-click (-1 = none)
	int    symLayerDrag = -1;                          // index into symbols actively being click-dragged RIGHT
	                                                    // NOW — transient, like polyDragVert (-1 = none)
	int    symDragPressX = 0, symDragPressY = 0;       // press-point (px) for symLayerDrag's threshold gate —
	                                                    // real movement doesn't commit until past a few px, so a
	                                                    // plain click on an armed symbol can't nudge its position
	int    symPtDrag = -1;                             // BATCH symbol layer (index into symbols, oneShot==false)
	                                                    // with a single POINT being click-dragged RIGHT NOW, idle
	                                                    // (no arm/double-click step, unlike symLayerDrag/symArmed —
	                                                    // a batch layer has many points, so press-and-drag picks
	                                                    // the nearest one directly). -1 = none.
	int    symPtIdx  = -1;                             // which point within symbols[symPtDrag] (-1 = none)
	double symPtDragLastW[2] = {0.0, 0.0};             // last picked world (x,y) for the incremental drag delta —
	                                                    // same convention as polyDragLastW
	// "Copy me" (line/polyline/polygon context menu, 85_polygon.cpp copyMeStart/End): a clone follows
	// the cursor, attached to no button, until a left click drops it. The clone lives HERE as its own
	// floating Polygon (never pushed into `polys` until commit) and is redrawn every move through the
	// SAME polyRebuildLine every drawn shape uses; it commits through the SAME polyFinalize a draw
	// tool's double-click uses — no parallel geometry or finalize path (SACRED_LAW).
	bool    copyDragging = false;                      // true from "Copy me" click to the commit/left-click
	Polygon copyGhost;                                  // the floating clone (its own line/fill actors)
	std::array<double,3> copyAnchorW{ 0, 0, 0 };        // last picked world (x,y) — incremental drag delta, same convention as polyDragLastW
	vtkSmartPointer<vtkActor>    polyHandles;          // square vertex handles for the edited polygon
	vtkSmartPointer<vtkPolyData> polyHandlePD;
	int    polyHandlesStack = 0;                       // the edit handles' rank in the SHARED vector pile
	vtkSmartPointer<vtkActor>    symHandle;            // yellow handle on the armed symbol (symArmed) —
	vtkSmartPointer<vtkPolyData> symHandlePD;          // visible "selected" feedback + a comfortable drag target
	qint64 polyLastClickMs = -10000;                   // last left-press time (double-click detect)
	int    polyLastClickX = 0, polyLastClickY = 0;     // last left-press position (px)
	vtkSmartPointer<vtkCallbackCommand> polyCmd;       // mouse observers (priority above the gizmo)
	QAction *polyAct = nullptr;                         // active draw toggle action — set on the checked tool
	std::vector<QAction*> shapeActs;                    // all five draw-tool buttons (for mutual untoggle)
	// Ruler measurements. Each one is a PERSISTENT element in its own right, exactly like a drawn
	// polygon: a double-click (or switching tools) ends the one being drawn, the next one starts
	// ALONGSIDE it, and NOTHING removes a measurement except its own group's Remove in Scene Objects.
	std::vector<Ruler> rulers;
	int rulerActive = -1;                              // index in `rulers` of the one being drawn, -1 = none
	int rulerNextId = 1;                               // ids are never reused, so "Ruler 3" stays "Ruler 3"
	// The rubber-band radius circle belongs to the draw GESTURE, not to a measurement, so there is
	// one of it for the window and it is hidden the moment a ruler is finished.
	vtkSmartPointer<vtkActor> rulerCircle;
	vtkSmartPointer<vtkPolyData> rulerCirclePD;
	int rulerCircleStack = 0;                          // its rank in the SHARED vector pile
	std::array<double,3> rulerLiveEnd{};               // live (rubber-band) leg cache — see rulerLiveLeg:
	double  rulerLiveVal = 0.0;                        // the SAME measuring function serves the moving
	QString rulerLiveUnit;                             // label, it is just asked less often than the
	qint64  rulerLiveMs = 0;                           // mouse moves
	QAction *rulerAct = nullptr;

	// Vertical elastic deformation dialog state — persisted here so reopening the dialog (it is
	// rebuilt from scratch each time) restores the user's last-typed Fault/Dislocation values. The
	// trace geometry (Length/Strike) is always re-seeded from the live fault polyline so a vertex
	// drag is honoured; these non-geometry fields are restored from memory. Only single faults are
	// editable, so one slot suffices.
	struct FaultDlgState {
		bool valid = false;
		QString len, wid, strike, dip, depth, depTop;   // Fault Geometry boxes
		QString dStrike, rake, slip, N, q, mu;          // Dislocation Geometry boxes
		bool hide = false, scc = false;
		int  coord = 0;                                  // coordCombo index: 0 = Geogs, 1 = Cart
	};
	FaultDlgState faultDlg;
	QString nswingParams;                               // NSWING dialog fields, saved on close, restored on reopen (raw "key=value\n…" block)
	QWidget *elasticDlg = nullptr;                      // open (non-modal) Vertical elastic deformation dialog, if any
	QWidget *focalStudioDlg = nullptr;                  // open (non-modal) Focal Meca Studio demo dialog, if any
	QWidget *faultDemoDlg = nullptr;                    // open Fault plane demo, if any: an UNPARENTED
	                                                    // top-level, so findChild cannot be used to find it
	QWidget *magFieldDlg = nullptr;                     // open "Magnetic field lines (3-D)" window, if any
	                                                    // (69_magfield.cpp) — UNPARENTED, like the demo above
	QWidget *cubeDlg = nullptr;                         // open (non-modal) 3-D cube layer selector dialog, if any

	// A tool window closed with its X does NOT die: it hides and PARKS as a handle in the bottom strip
	// of THIS window's Scene Objects dock, where a double-click brings it back and its own menu holds
	// the real delete. ONE list and ONE row builder (rebuildSceneObjects, 50_scene.cpp) for every kind
	// of parkable tool — X,Y plots, the Contours dialog, whatever comes next — never a per-tool strip.
	// The owning tool supplies the label/icon/tooltip and the two actions, so parking adds no
	// knowledge of any particular tool here.
	struct ParkedTool {
		QWidget *win = nullptr;                          // the hidden window: also the entry's identity
		QString  label, tip;
		int      icon = 0;                                // ObjIcon (50_scene.cpp), int here: not visible yet
		std::function<void()>               unpark;       // double-click, or ticking the row's checkbox
		std::function<void(const QPoint &)> menu;         // properties AND context menu: ONE lambda, both buttons
	};
	std::vector<ParkedTool> parkedTools;

	// ONE PLOT = ONE MASTER HANDLE (SACRED_LAW.md, Scene Objects registration law). A tool whose
	// single action lands SEVERAL elements -- Geography > "Sun and terminators" makes terminator
	// lines, the night polygons it paints and the sub-solar marker -- declares them here instead of
	// leaving three loose rows side by side in the panel. Key = the child's own group name (or, for a
	// symbol layer, its layer name); value = the label of the master row they all hang under.
	// Filled from the host (gmtvtk_set_group_master_h); read only by rebuildSceneObjects, which
	// re-parents each member's row and gives the master a Remove that takes every member with it.
	std::map<std::string, std::string> groupMaster;

	// IN-PLACE editing of an OVERLAY line (a contour, a coastline island, a dropped .xy track): the
	// vertex handles hang off the overlay's own points, so nothing is converted, copied or added —
	// no new element, no new Scene Objects row. It is the SAME edit gesture and the SAME handle /
	// hit-test / drag code a drawn polygon uses; `editVerts` (85_polygon.cpp) is the one view both
	// go through. -1 = not editing an overlay (a drawn polygon may still be under edit via polyEdit;
	// the two are mutually exclusive).
	int ovEdit    = -1;                                 // index into `overlays`
	int ovEditSeg = -1;                                 // which segment of it

	double annotWpp = 0.0;                              // world-per-pixel the screen-constant contour
	                                                     // annotations were last sized/cut for
	                                                     // (followZoomAnnotations, 50_scene.cpp)
};

// THE Z scale of a symbol layer's actor: squashed onto the map plane in flat 2-D, its real VE-scaled
// depth in 3-D. Every place that scales a symbol layer reads it from HERE — applyVE on a VE / mode
// change AND addSymbols when a layer is first created, because a catalog plotted into a window that
// is ALREADY in flat-2D (every base map) must land flat immediately, not only after the user happens
// to toggle 3-D and back. The layer's POINTS always keep the true hypocentre depth; only this scale
// changes, so tilting the view restores the cloud (SACRED_LAW.md: same operation, same function).
// THE VERTICAL EXAGGERATION IN FORCE for anything drawn in MAP space (vector overlays, polygons,
// symbol layers, beachball anchors, rulers, text): the ACTIVE layer's own, resolved in 50_scene.cpp
// through the SAME resolveActiveGrid the hover readout, the colour bar and the Z axis already share --
// so an overlay can never ride a different exaggeration than the grid it is drawn on. Every grid keeps
// its OWN number (ExtraObj::ve; Scene::ve is the BASE relief's), which is why this is a lookup and not
// a plain Scene field (SACRED_LAW.md: each grid its own parameters, one code path that resolves them).
static double sceneZRefFor(Scene *s, double zlo, double zhi,   // this file, below: ONE layer's normaliser
                           double lx0, double lx1, double ly0, double ly1);
static double sceneZRefForExtra(Scene *s, const ExtraObj &ex); // ...asked about a dropped layer's own frame
static void sceneSetAquaWindow(Scene *s, bool on);             // 70_window.cpp: THE Scene::aquaWindow setter
static double activeVE(Scene *s);                        // 50_scene.cpp, beside resolveActiveGrid
static void volumeRefresh(Scene *s, ExtraObj &ex);          // 88_volume.cpp: refill a volume layer's planes
static double *activeVEPtr(Scene *s);                    // ...and its writable face, for the VE controls
void gizmoSyncVE(Scene *s);                              // 20_gizmo.cpp -- re-read the handle's number
double gizmoShownVE(Scene *s);                           // ...and what it is showing right now
static LayerShade *activeLookPtr(Scene *s);              // 50_scene.cpp -- the ACTIVE layer's shade set
// ...and the drawn z scale that follows from it: THE ONE expression every map-space actor is scaled by.
// THE DRAWN Z SCALE of the MAP itself -- the base relief's own normaliser times the base relief's own
// VE. What rides it: everything that is drawn in map space and belongs to no single grid (vector
// overlays, drawn polygons and their fault planes, symbol layers, beachball anchors, rulers, text
// labels, the profile drape, the selection highlight).
//
// It is the BASE relief's and NOT the active layer's, deliberately. Reading the active layer's here
// was how one grid's VE reached everything else in the window: exaggerating a gravity anomaly, or
// merely making it the active layer, re-scaled every drawn line and symbol on the map -- the fault
// traces of C:\v\sessa.igmtz, at their true -5 km and -37 km, ended up as two rows of dashes hanging
// in space far below the terrain they belong to. Each grid keeps its OWN exaggeration and moves
// NOTHING but itself (SACRED_LAW.md: each grid independent of all others); the shared map keeps one
// scale, which is the base relief's.
static inline double sceneZScale(Scene *s) { return s ? s->zfac * s->ve : 1.0; }

// The shade set every Shading control EDITS: the ACTIVE layer's own. One accessor, so no control has
// to know whether the layer on screen is the base relief or a dropped grid.
static inline LayerShade &activeLook(Scene *s) {
	static LayerShade orphan;                     // no scene: writes land somewhere harmless
	LayerShade *p = s ? activeLookPtr(s) : nullptr;
	return p ? *p : orphan;
}

// The exaggeration of the layer THIS ACTOR belongs to: a dropped grid/image carries its own
// (ExtraObj::ve), everything else is the base relief's (Scene::ve). Needed wherever a computation
// has to match the geometry AS DRAWN for one SPECIFIC layer rather than for the active one --
// the relief shading's normal correction above all, which bakes into that layer's own colours.
// The SHADE SET of the layer THIS ACTOR belongs to: a dropped grid carries its own (ExtraObj::look),
// everything else is the base relief's (Scene::look). The shading engine is handed an actor at every
// entry point it has (applySurfStyle, hillshadeMapper, the per-actor bake), so one resolver here is
// all it takes for each layer to be lit and shaded by ITS OWN settings -- no second code path, and no
// control that behaves differently depending on which layer it lands on (SACRED_LAW.md).
static const LayerShade &lookOfActor(Scene *s, vtkProp3D *a) {
	static const LayerShade fallback;                 // no scene: struct defaults, never a null deref
	if (!s) return fallback;
	if (a)
		for (auto &ex : s->extras)
			if (ex.actor.Get() == a || ex.drape.Get() == a || ex.polarActor.Get() == a) return ex.look;
	return s->look;
}

// The DRAWN Z SCALE of the layer this actor belongs to: that layer's own normaliser times its own ve.
// The pair, resolved together, because a layer's height is the product and nothing may take one half
// from one layer and the other half from another.
static void layerZOf(Scene *s, vtkProp3D *a, double &zfac, double &ve) {
	zfac = s ? s->zfac : 1.0;  ve = s ? s->ve : 1.0;
	if (!s || !a) return;
	for (auto &ex : s->extras)
		if (ex.actor.Get() == a || ex.drape.Get() == a || ex.polarActor.Get() == a) {
			// BOTH halves are this layer's: its own axis mapping and its own ve. Taking the mapping from
			// the window while the ve came from the layer is what lit one grid by another's numbers.
			zfac = sceneZRefForExtra(s, ex);  ve = ex.vol ? ex.vol->hk : ex.ve;  return;   // a volume's height is its cube factor, not the gizmo's relief
		}
}

// NO AUTOMATIC OPENING VE. Tried 2026-09-09 and reverted the same hour: seeding a new layer with the
// exaggeration that would make ITS OWN span reach the reference height drew a small-range layer (an
// Okada deformation of centimetres over kilometres of bathymetry, ~1e4x) far outside the shared frame
// -- outside the axes box, outside the camera fit, off the screen entirely. Inside ONE shared 3-D
// space a layer's height is only meaningful against the other layers, so a layer opens at ve = 1 like
// every other and the user raises it deliberately. That is what per-layer ve is FOR, and with the
// arithmetic-only bounds on the VE handle it now stretches that layer alone.
static double veOfActor(Scene *s, vtkProp3D *a) {
	if (!s) return 1.0;
	if (a)
		for (auto &ex : s->extras)
			if (ex.actor.Get() == a || ex.drape.Get() == a || ex.polarActor.Get() == a) return ex.vol ? ex.vol->hk : ex.ve;
	return s->ve;
}

// NO SEPARATE LIGHTING REFERENCE, and none is needed: with the VE defined against the DISPLAYED
// dimensions, a layer at ve = 1 already stands a tenth of the map's drawn width tall, so the
// relief the shading engine sees IS the relief the eye sees. `shadeZRefFor` / `kShadeReference`
// existed only while the geometry was drawn at true scale (flat), and are deleted with it.

// The exaggeration of the layer named by an AxesSet::owner tag: kAxesOwnerBase -> the base relief's
// own (Scene::ve), else the dropped grid carrying that tag (ExtraObj::ve). The same lookup veOfActor
// does, asked by TAG rather than by actor, because an axes set is not one of its layer's actors -- it
// is the frame drawn around it -- and a tag outlives that layer's actors being rebuilt.
static int activeOwnerTag(Scene *s);   // 50_scene.cpp -- the ACTIVE grid's tag, kAxesOwnerBase if none
static bool sceneHasVisibleGrid(Scene *s);   // 50_scene.cpp -- resolveActiveGrid found a VISIBLE grid layer

static double veOfOwner(Scene *s, int owner) {
	if (!s) return 1.0;
	if (owner != kAxesOwnerBase)
		for (auto &ex : s->extras)
			if (ex.tag == owner) return ex.vol ? ex.vol->hk : ex.ve;
	return s->ve;
}

// THE DRAWN Z SCALE OF ONE OWNED ELEMENT: the map's horizontal-scale normaliser times the VE of the
// layer that element BELONGS to (Overlay::veOwner and friends). Every map-space actor is scaled by
// this, with its own owner, so a line drawn on a gravity anomaly rides THAT grid's exaggeration and
// one drawn on the bathymetry rides the bathymetry's -- and moving either moves only what belongs to
// it. sceneZScale (the base relief's) remains the scale of things that belong to no layer at all.
// THE AXIS MAPPING OF ONE LAYER: kVEReference x displayed horizontal size / THAT layer's own z
// range (sceneZRefFor). Asked per layer, never shared, so no layer's range can set another's
// height. Scene::zfac caches the BASE's, which is all it ever means now.
static double zfacOfOwner(Scene *s, int owner) {
	if (!s) return 1.0;
	if (owner != kAxesOwnerBase)
		for (auto &ex : s->extras)
			if (ex.tag == owner) return sceneZRefForExtra(s, ex);
	return s->zfac;
}

static inline double layerZScale(Scene *s, int owner) { return s ? zfacOfOwner(s, owner) * veOfOwner(s, owner) : 1.0; }

static inline double symbolZScale(Scene *s, int owner) { return (s && s->flat2d) ? 0.0 : layerZScale(s, owner); }

// The globe's ONE mapping (defined just below, next to the rest of the globe engine). Declared here
// because symbolApplyZ — which is the same "put this element where THIS view mode says" rule applied
// to a symbol layer — sits above it in this file.
static inline void sceneGeoToWorld(Scene *s, double lon, double lat, double z, double out[3]);
static inline void sceneGeoToWorldVec(Scene *s, double lon, double lat, double z, double out[3]);
static inline bool sceneWorldToGeo(Scene *s, const double p[3], double &lon, double &lat, double &z);

// THE glyph KIND of a symbol layer, same rule and same shape as symbolZScale above: a layer that asked
// for a sphere/cube is that volume in 3-D and its flat counterpart (circle/square) on a flat-2-D map.
// Defined in 50_scene.cpp (it needs the glyph sources); declared here because applyVE drives it.
// True when the pipeline changed -> the vector stacking must be re-applied (that is where the
// occlusion rule lives: flat glyph = depth-cleared overlay layer, 3-D body = real depth test).
static bool symbolApplyKind(Scene *s, SymbolLayer &sl);
static void applyVectorStacking(Scene *s);             // 50_scene.cpp: re-rank the shared vector pile

// Put ONE layer at the right height for the current view mode. The actor's scale is NEVER used to
// flatten: scaling a lit sphere to zero thickness zeroes its normals and the glyph renders black, and
// switching lighting off to hide that changes how the symbol LOOKS (an unlit flat colour instead of
// the shaded one) — neither is acceptable, the symbol's appearance is not this function's to change.
// So the POSITIONS move instead: in flat 2-D every point's z is set to 0, in 3-D each is put back to
// the depth it was plotted at (kept per layer in `zOrig`). Colour, lighting, glyph and size are
// untouched in both modes; only where the point sits changes. Both call sites (applyVE, addSymbols)
// go through here, so a layer created in 2-D and a layer that lived through a toggle end up identical.
// … and the GLOBE is the third state of exactly the same rule: the point goes where its own lon/lat
// lands on the sphere (sceneGeoToWorld — the scene's ONE mapping, never a second formula here), with
// the actor's z scale dropped to 1 because the transform has already folded the VE into the radius.
// The glyph is still the same glyph, still the same size and colour: only where the point sits moves.
static inline void symbolApplyZ(Scene *s, SymbolLayer &sl) {
	if (!sl.actor) return;
	const bool globe = (s && s->globe);
	sl.actor->SetScale(1.0, 1.0, globe ? 1.0 : layerZScale(s, sl.veOwner)); // ITS OWN layer s VE
	// x already baked in
	vtkPolyData *pd = symInputPD(sl);
	if (!pd || !pd->GetPoints() || sl.zOrig.empty()) return;
	vtkPoints *pts = pd->GetPoints();
	const vtkIdType n = pts->GetNumberOfPoints();
	if ((size_t)n != sl.zOrig.size()) return;                     // never guess against a stale cache
	const int want = globe ? 2 : ((s && s->flat2d) ? 1 : 0);
	// The globe's positions depend on VE (the radius carries the relief), so that state is stale when
	// the exaggeration moved — but ONLY then. Re-writing every point of a catalog on every pass (this
	// runs per frame now, via sceneGlobeSync) would be a per-frame rewrite of a million-point layer.
	const double ve = layerZScale(s, sl.veOwner);
	if (want == sl.posMode && (want != 2 || sl.posVE == ve)) return;
	sl.posVE = ve;
	const bool haveXY = (sl.xyOrig.size() == (size_t)n * 2);
	const double gx = (s && s->xfac != 0.0) ? s->xfac : 1.0;
	// An ARROW layer's orientation follows its points: on a map the (east, north) vector is drawn as it
	// is (x is already baked with xfac, so world X is the east direction); on the globe it is turned
	// into the point's own east/north tangent directions, taken off the SAME mapping the point uses.
	vtkDataArray *vec = (sl.uvOrig.size() == (size_t)n * 2) ? pd->GetPointData()->GetArray("symVec") : nullptr;
	for (vtkIdType i = 0; i < n; ++i) {
		double p[3];  pts->GetPoint(i, p);
		const double lon = haveXY ? sl.xyOrig[(size_t)i*2] : p[0] / gx;
		const double lat = haveXY ? sl.xyOrig[(size_t)i*2+1] : p[1];
		if (want == 2) sceneGeoToWorldVec(s, lon, lat, sl.zOrig[(size_t)i], p);   // VECTOR mapping: same radius as a line
		else { p[0] = lon * gx;  p[1] = lat;  p[2] = (want == 1) ? 0.0 : sl.zOrig[(size_t)i]; }
		pts->SetPoint(i, p);
		if (vec) {
			const double u = sl.uvOrig[(size_t)i*2], v = sl.uvOrig[(size_t)i*2+1];
			double w[3] = { u, v, 0.0 };
			if (want == 2) {
				const double eps = 1e-3, z = sl.zOrig[(size_t)i];
				double pe[3], pn[3];
				sceneGeoToWorldVec(s, lon + eps, lat, z, pe);
				sceneGeoToWorldVec(s, lon, lat + eps, z, pn);
				double e[3] = { pe[0]-p[0], pe[1]-p[1], pe[2]-p[2] }, nn[3] = { pn[0]-p[0], pn[1]-p[1], pn[2]-p[2] };
				const double le = std::sqrt(e[0]*e[0] + e[1]*e[1] + e[2]*e[2]);
				const double ln = std::sqrt(nn[0]*nn[0] + nn[1]*nn[1] + nn[2]*nn[2]);
				for (int k = 0; k < 3; ++k)
					w[k] = (le > 0 ? u * e[k] / le : 0.0) + (ln > 0 ? v * nn[k] / ln : 0.0);
			}
			vec->SetTuple(i, w);
		}
	}
	if (vec) vec->Modified();
	pts->Modified();  pd->Modified();  symTouchSource(sl);
	sl.posMode = want;
}

// Move ONE point of a symbol layer to a TRUE (lon, lat, z) position. THE writer — every drag goes
// through it — so the layer's remembered origin (xyOrig / zOrig, which is what every view-mode
// switch replays through symbolApplyZ above) and the point actually drawn can never disagree.
// Writing only the drawn point, as the drag handlers used to, meant a symbol dragged to a new place
// jumped back to its old one the next time the view mode changed.
static inline void symbolSetPointTrue(Scene *s, SymbolLayer &sl, vtkIdType i,
                                      double lon, double lat, double z) {
	vtkPolyData *pd = symInputPD(sl);
	if (!pd || !pd->GetPoints()) return;
	vtkPoints *pts = pd->GetPoints();
	if (i < 0 || i >= pts->GetNumberOfPoints()) return;
	double w[3];
	if (s && s->globe) sceneGeoToWorldVec(s, lon, lat, z, w);   // the writer must match symbolApplyZ exactly
	else { w[0] = lon * (s && s->xfac != 0.0 ? s->xfac : 1.0);  w[1] = lat;
	       w[2] = (sl.posMode == 1) ? 0.0 : z; }        // flat 2-D keeps the layer squashed on the map
	pts->SetPoint(i, w);
	pts->Modified();  pd->Modified();  symTouchSource(sl);
	if ((size_t)i < sl.zOrig.size())          sl.zOrig[(size_t)i] = z;
	if ((size_t)i * 2 + 1 < sl.xyOrig.size()) { sl.xyOrig[(size_t)i*2] = lon; sl.xyOrig[(size_t)i*2+1] = lat; }
}

// The TRUE (lon, lat, z) a symbol layer's point i is at — the read half of the pair above, and the
// only correct way to ask, because the drawn point is in whatever space the current view mode uses.
static inline void symbolGetPointTrue(Scene *s, const SymbolLayer &sl, vtkIdType i, double out[3]) {
	out[0] = out[1] = out[2] = 0.0;
	if ((size_t)i * 2 + 1 < sl.xyOrig.size()) {
		out[0] = sl.xyOrig[(size_t)i*2];  out[1] = sl.xyOrig[(size_t)i*2+1];
		out[2] = ((size_t)i < sl.zOrig.size()) ? sl.zOrig[(size_t)i] : 0.0;
		return;
	}
	vtkPolyData *pd = symInputPD(const_cast<SymbolLayer &>(sl));
	if (!pd || !pd->GetPoints() || i < 0 || i >= pd->GetPoints()->GetNumberOfPoints()) return;
	double p[3];  pd->GetPoints()->GetPoint(i, p);
	double zz;
	sceneWorldToGeo(s, p, out[0], out[1], zz);
	out[2] = (s && s->globe) ? zz : p[2];
}

// WHERE a text label's actor sits, derived from its TRUE position. THE placer: applyVE, every drag,
// every property edit and the beachball date label all call this, so a label can never be put down
// by one rule and re-placed by another (they disagreed the moment a third view mode existed).
// `addX`/`addY` are an extra TRUE-coord offset the caller owns — the beachball's live drag offset.
// The pixel nudges tl.offX/offY are FLAT-map quantities (world units along X/Y) and mean nothing on
// a sphere, so they are not applied there.
static inline void textApplyPos(Scene *s, TextLabel &tl, double addX = 0.0, double addY = 0.0) {
	if (!tl.actor) return;
	const double lon = tl.pos[0] + addX, lat = tl.pos[1] + addY;
	if (s && s->globe) {
		double w[3];  sceneGeoToWorld(s, lon, lat, tl.pos[2], w);
		tl.actor->SetPosition(w);
		return;
	}
	tl.actor->SetPosition(lon * (s ? s->xfac : 1.0) - tl.offX, lat - tl.offY,
	                      tl.pos[2] * layerZScale(s, tl.veOwner));   // ITS OWN layer s VE
}

// ============================================================================================
// GLOBE (geographic orthographic) VIEW MODE — the one mapping, and the one way to wear it
// ============================================================================================
// WHAT THIS IS. A geographic orthographic projection is what you see when you look at a SPHERE
// from infinitely far away. So the viewer does not compute a projection at all: it puts the data
// on a sphere and switches the camera to parallel. The hidden hemisphere is hidden by the depth
// buffer, the projection centre is wherever the camera happens to look (so the trackball rotates
// the globe for free), and going back to the flat map is a filter detach — nothing is baked.
//
// WHERE THE MAPPING LIVES. In `Scene::globeXf`, ONE vtkGeneralTransform, and nowhere else. The
// C++ maths (sceneGeoToWorld / sceneWorldToGeo) and the RENDER path (the transform filter that
// globeAttachActor splices in front of an actor's mapper) read the SAME object, so they cannot
// drift apart — the failure this file has been bitten by before (SACRED_LAW.md: same operation,
// same function). Never write a second lon/lat -> XYZ formula anywhere in this project.
//
//   (lon, lat, z) --globeLin (linear)--> (r, phi, theta) --vtkSphericalTransform--> (X, Y, Z)
//     r     = globeR + z * (zfac * ve)      radial relief, at the SAME vertical exaggeration
//     phi   = (90 - lat) in radians         colatitude, so +Z is the north pole
//     theta = lon in radians
//
// globeR = 180/pi, so one degree of equatorial arc is one world unit — the same horizontal unit
// the flat lon/lat map already uses. That is what lets zfac / ve / sceneZRef keep their meanings.
// --- THE CUBE BODY: PROJ's quadrilateralized spherical cube (+proj=qsc) ----------------------
// The same mode, a different body. Where the globe wraps lon/lat/z onto a sphere, this wraps it onto
// a CUBE of half-side globeR, with each of the six faces carrying PROJ's QSC projection of the
// spherical square that faces it. QSC and not s2: QSC is EQUAL-AREA (constant area scale, 6/pi, over
// the whole planet), so a square kilometre of ocean draws as the same number of pixels wherever it
// sits on the cube; s2's default UVtoST warp is Google's cell-size heuristic, neither equal-area nor
// conformal, and it emits [0,1] texture coordinates rather than metres.
//
// WHERE THE PROJECTION COMES FROM: PROJ, through GDAL, on the Julia side — never re-derived here.
// The QSC forward/inverse is SAMPLED once per session by src/cube.jl (GMT.lonlat2xy / xy2lonlat with
// `+proj=qsc`) and pushed in through gmtvtk_set_cube_warp. That keeps the rule this file has been
// bitten by before (SACRED_LAW.md, and the standing "use GMT's own maths, never a hand-rolled
// lookalike"): the numbers below ARE PROJ's numbers, tabulated, not a second implementation of them.
//
// WHAT IS TABULATED is the smallest invariant piece: the face-local warp
//     W : (a, b) -> (u, v),  both in [-1, 1]^2
// where (a, b) are the face's GNOMONIC coordinates (where the ray from the planet's centre pierces
// the flat face) and (u, v) are QSC's own face coordinates (its metres / globeR). One table serves
// all six faces — PROJ treats every cube side alike, verified exact to 1e-15 against all six
// lat_0/lon_0 settings — so the only per-face data is an integer frame, below.
//
// AND IT IS TABULATED IN ONE OCTANT, not over the whole square, because W is C0 but NOT C1: PROJ's
// QSC picks a quadrant inside each face, and the derivative jumps across the face DIAGONALS (du/db
// measured at a=0.6 goes 0.135 -> -0.304 as b crosses 0.6). A regular (a,b) grid cuts that kink at an
// angle, so every cell straddling a diagonal interpolates across a corner and the error stops falling
// like h^2 — it is 23x worse than it should be, and BICUBIC is worse still, overshooting the kink.
// Folding by W's own symmetries — W(-a,b) = (-u,v), W(a,-b) = (u,-v), W(b,a) = (v,u), all exact —
// reduces every point to 0 <= b <= a, and tabulating THAT on (a, b/a) puts the kink exactly on the
// b/a = 1 edge of the table. Smooth interior, error back to h^2, and a quarter of the memory.
static int                 g_cubeWarpN = 0;
static std::vector<double> g_cubeWarpFwd;      // n*n*2 over (a, b/a) in [0,1]^2 -> (u, v)
static std::vector<double> g_cubeWarpInv;      // n*n*2 over (u, v/u) in [0,1]^2 -> (a, b)

// Look (p, q) up in one of the two tables above, folding into the first octant on the way in and
// unfolding the answer on the way out. Both tables have the same shape, so this serves either
// direction. Returns false only when no table has been pushed yet, in which case the caller falls
// back to the identity warp = the plain gnomonic cube (still a cube, still every point on the face
// the ray says it is on, just without QSC's equal-area redistribution).
static bool cubeWarpApply(const std::vector<double> &tab, double p, double q, double &ox, double &oy) {
	const int n = g_cubeWarpN;
	if (n < 2 || tab.size() < (size_t)n * (size_t)n * 2) return false;
	const double sp = (p < 0.0) ? -1.0 : 1.0, sq = (q < 0.0) ? -1.0 : 1.0;
	double A = std::fabs(p), B = std::fabs(q);
	bool swapped = false;
	if (B > A) { std::swap(A, B);  swapped = true; }        // …now 0 <= B <= A: the first octant
	const double s = (A > 0.0) ? B / A : 0.0;
	const double gx = std::min(std::max(A, 0.0), 1.0) * (n - 1);
	const double gy = std::min(std::max(s, 0.0), 1.0) * (n - 1);
	int i0 = (int)gx, j0 = (int)gy;
	if (i0 > n - 2) i0 = n - 2;
	if (j0 > n - 2) j0 = n - 2;
	const double fx = gx - i0, fy = gy - j0;
	auto at = [&](int i, int j, int c) { return tab[((size_t)j * n + i) * 2 + c]; };
	double out[2];
	for (int c = 0; c < 2; ++c)
		out[c] = (1-fx)*(1-fy)*at(i0,j0,c)   + fx*(1-fy)*at(i0+1,j0,c)
		       + (1-fx)*fy    *at(i0,j0+1,c) + fx*fy    *at(i0+1,j0+1,c);
	if (swapped) std::swap(out[0], out[1]);                 // the swap symmetry exchanges the outputs too
	ox = sp * out[0];  oy = sq * out[1];
	return true;
}

// The six faces, each as the integer frame (n, e1, e2) that reproduces PROJ's own axis convention
// for that face's lat_0/lon_0 — n is the outward face normal, e1 the axis QSC's +u runs along and e2
// the axis its +v runs along. Verified against `+proj=qsc` for all six settings (front lon_0=0,
// right lon_0=90, back lon_0=180, left lon_0=-90, top lat_0=90, bottom lat_0=-90) to 1e-15, which is
// what makes ONE warp table enough for the whole cube.
struct CubeFace { double n[3], e1[3], e2[3]; };
static const CubeFace kCubeFaces[6] = {
	{ { 1, 0, 0}, { 0, 1, 0}, { 0, 0, 1} },     // 0 front   lat_0=0   lon_0=0
	{ { 0, 1, 0}, {-1, 0, 0}, { 0, 0, 1} },     // 1 right   lat_0=0   lon_0=90
	{ {-1, 0, 0}, { 0,-1, 0}, { 0, 0, 1} },     // 2 back    lat_0=0   lon_0=180
	{ { 0,-1, 0}, { 1, 0, 0}, { 0, 0, 1} },     // 3 left    lat_0=0   lon_0=-90
	{ { 0, 0, 1}, { 0, 1, 0}, {-1, 0, 0} },     // 4 top     lat_0=90
	{ { 0, 0,-1}, { 0, 1, 0}, { 1, 0, 0} },     // 5 bottom  lat_0=-90
};

// Which face a direction belongs to: the one whose normal the direction leans on hardest. This is
// pure geometry (the ray/cube intersection), not projection — it is the same answer for the inverse,
// where the largest component of a point on the cube is its own face's normal.
static inline int cubeFaceOf(const double d[3]) {
	const double ax = std::fabs(d[0]), ay = std::fabs(d[1]), az = std::fabs(d[2]);
	if (ax >= ay && ax >= az) return d[0] >= 0.0 ? 0 : 2;
	if (ay >= az)             return d[1] >= 0.0 ? 1 : 3;
	return d[2] >= 0.0 ? 4 : 5;
}

static inline double cubeDot(const double a[3], const double b[3]) {
	return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

// (lon, lat, z) -> world XYZ on the cube, and back. Written as a vtkWarpTransform so it can sit
// inside the SAME globeXf every attached filter and every C++ maths call already reads — the cube is
// a body swap, not a second pipeline.
//
//   forward:  d      = the unit direction of (lon, lat)
//             face   = cubeFaceOf(d);  (a,b) = its gnomonic coords on that face
//             (u,v)  = W(a,b)                                   <- PROJ's QSC, tabulated
//             P0     = globeR * (n + u*e1 + v*e2)               <- the face point, z = 0
//             P      = P0 * (1 + z*zscale / |P0|)               <- relief along the RADIUS
//
// THE RELIEF RIDES THE RADIUS, not the face normal, and that is not a detail — it is the difference
// between a cube and a cube covered in shards. The face point P0 is continuous across a cube edge
// (both faces agree there: |u| or |v| = 1, and QSC agrees on the seam), but a face NORMAL jumps 90
// degrees across it. Displacing along the normal therefore pushed one corner of an edge-straddling
// cell along nA and the next along nB, shearing it into a blade that grew with VE — at VE 11 the
// cube's edges were fringed with them. The radius is continuous everywhere, so the seam stays shut.
// It is also the same rule the SPHERE already obeys ("r = globeR + z * (zfac * ve)", radial relief):
// one body, one meaning for a metre of topography, which is what SACRED_LAW.md asks for anyway.
class vtkQSCCubeTransform : public vtkWarpTransform
{
public:
	static vtkQSCCubeTransform *New();
	vtkTypeMacro(vtkQSCCubeTransform, vtkWarpTransform);

	void SetRadius(double r) { if (r != this->Radius) { this->Radius = r; this->Modified(); } }
	void SetZScale(double k) { if (k != this->ZScale) { this->ZScale = k; this->Modified(); } }

	vtkAbstractTransform *MakeTransform() override { return vtkQSCCubeTransform::New(); }

protected:
	vtkQSCCubeTransform() = default;
	~vtkQSCCubeTransform() override = default;

	void InternalDeepCopy(vtkAbstractTransform *t) override {
		this->Superclass::InternalDeepCopy(t);
		if (auto *o = vtkQSCCubeTransform::SafeDownCast(t)) { this->Radius = o->Radius; this->ZScale = o->ZScale; }
	}

	void ForwardTransformPoint(const double in[3], double out[3]) override {
		const double d2r = vtkMath::Pi() / 180.0;
		const double cl = std::cos(in[1]*d2r);
		const double d[3] = { cl * std::cos(in[0]*d2r), cl * std::sin(in[0]*d2r), std::sin(in[1]*d2r) };
		const CubeFace &F = kCubeFaces[cubeFaceOf(d)];
		const double dn = cubeDot(d, F.n);
		const double a  = (dn != 0.0) ? cubeDot(d, F.e1) / dn : 0.0;
		const double b  = (dn != 0.0) ? cubeDot(d, F.e2) / dn : 0.0;
		double u = a, v = b;
		cubeWarpApply(g_cubeWarpFwd, a, b, u, v);
		const double R = this->Radius;
		const double P0[3] = { R*(F.n[0] + u*F.e1[0] + v*F.e2[0]),
		                       R*(F.n[1] + u*F.e1[1] + v*F.e2[1]),
		                       R*(F.n[2] + u*F.e1[2] + v*F.e2[2]) };
		const double L = std::sqrt(cubeDot(P0, P0));          // R at a face centre, R*sqrt(3) at a corner
		const double k = (L > 0.0) ? (1.0 + in[2] * this->ZScale / L) : 1.0;
		for (int i = 0; i < 3; ++i) out[i] = P0[i] * k;       // radial relief: seam-safe at every edge
	}
	void ForwardTransformPoint(const float in[3], float out[3]) override {
		const double di[3] = { in[0], in[1], in[2] };  double dout[3];
		this->ForwardTransformPoint(di, dout);
		for (int i = 0; i < 3; ++i) out[i] = (float)dout[i];
	}

	void InverseTransformPoint(const double in[3], double out[3]) override {
		// The forward map only SCALES the face point along its own radius, so the input's largest
		// component still names its face, and dividing by that component's value puts it back on the
		// cube — no search, no iteration for the geometric half.
		const CubeFace &F = kCubeFaces[cubeFaceOf(in)];
		const double R = (this->Radius != 0.0) ? this->Radius : 1.0;
		const double rin = std::sqrt(cubeDot(in, in));        // read BEFORE any write: `in` may alias `out`
		const double m = cubeDot(in, F.n);                    // = R * (1 + z*zscale/L)
		const double u = (m != 0.0) ? cubeDot(in, F.e1) / m : 0.0;
		const double v = (m != 0.0) ? cubeDot(in, F.e2) / m : 0.0;
		const double L = R * std::sqrt(1.0 + u*u + v*v);      // |P0| for this (u,v)
		double a = u, b = v;
		cubeWarpApply(g_cubeWarpInv, u, v, a, b);
		// The inverse table is only the SEED. What the readout must invert is what was DRAWN, i.e.
		// the forward table — so two Newton steps against that same forward table pin (a,b) to the
		// pair the render would have produced, and the hover readout can no longer disagree with the
		// picture by the two tables' independent interpolation error (~1e-5, tens of metres). Costs a
		// handful of lookups on a path that runs once per hovered pixel.
		for (int it = 0; it < 2 && g_cubeWarpN >= 2; ++it) {
			double u0 = a, v0 = b;
			cubeWarpApply(g_cubeWarpFwd, a, b, u0, v0);
			const double du = u - u0, dv = v - v0;
			if (std::fabs(du) < 1e-12 && std::fabs(dv) < 1e-12) break;
			const double h = 1e-4;
			double up, vp, um, vm;
			cubeWarpApply(g_cubeWarpFwd, a + h, b, up, vp);
			cubeWarpApply(g_cubeWarpFwd, a - h, b, um, vm);
			const double J00 = (up - um) / (2*h), J10 = (vp - vm) / (2*h);
			cubeWarpApply(g_cubeWarpFwd, a, b + h, up, vp);
			cubeWarpApply(g_cubeWarpFwd, a, b - h, um, vm);
			const double J01 = (up - um) / (2*h), J11 = (vp - vm) / (2*h);
			const double det = J00*J11 - J01*J10;
			if (std::fabs(det) < 1e-12) break;
			a += ( J11*du - J01*dv) / det;
			b += (-J10*du + J00*dv) / det;
		}
		const double d[3] = { F.n[0] + a*F.e1[0] + b*F.e2[0],
		                      F.n[1] + a*F.e1[1] + b*F.e2[1],
		                      F.n[2] + a*F.e1[2] + b*F.e2[2] };
		const double dl = std::sqrt(cubeDot(d, d));
		const double r2d = 180.0 / vtkMath::Pi();
		out[0] = std::atan2(d[1], d[0]) * r2d;
		out[1] = (dl > 0.0) ? std::asin(std::min(1.0, std::max(-1.0, d[2] / dl))) * r2d : 0.0;
		out[2] = (this->ZScale != 0.0) ? (rin - L) / this->ZScale : 0.0;
	}
	void InverseTransformPoint(const float in[3], float out[3]) override {
		const double di[3] = { in[0], in[1], in[2] };  double dout[3];
		this->InverseTransformPoint(di, dout);
		for (int i = 0; i < 3; ++i) out[i] = (float)dout[i];
	}

	// Both derivatives by central difference on the map above — the warp is a table, so there is no
	// analytic Jacobian to be had, and this is only ever asked for when normals/vectors ride along.
	void ForwardTransformDerivative(const double in[3], double out[3], double der[3][3]) override {
		this->NumericDerivative(true, in, out, der);
	}
	void ForwardTransformDerivative(const float in[3], float out[3], float der[3][3]) override {
		double di[3] = { in[0], in[1], in[2] }, dout[3], dd[3][3];
		this->NumericDerivative(true, di, dout, dd);
		for (int i = 0; i < 3; ++i) { out[i] = (float)dout[i];
			for (int j = 0; j < 3; ++j) der[i][j] = (float)dd[i][j]; }
	}
	void InverseTransformDerivative(const double in[3], double out[3], double der[3][3]) override {
		this->NumericDerivative(false, in, out, der);
	}
	void InverseTransformDerivative(const float in[3], float out[3], float der[3][3]) override {
		double di[3] = { in[0], in[1], in[2] }, dout[3], dd[3][3];
		this->NumericDerivative(false, di, dout, dd);
		for (int i = 0; i < 3; ++i) { out[i] = (float)dout[i];
			for (int j = 0; j < 3; ++j) der[i][j] = (float)dd[i][j]; }
	}

private:
	vtkQSCCubeTransform(const vtkQSCCubeTransform &) = delete;
	void operator=(const vtkQSCCubeTransform &) = delete;

	// `in` AND `out` ARE THE SAME ARRAY at every call VTK makes — vtkAbstractTransform asks for the
	// derivative IN PLACE (`InternalTransformDerivative(point, point, matrix)`, TransformPointsNormals-
	// Vectors), and so does vtkGeneralTransform when it chains a concatenation. Taking a copy FIRST is
	// therefore not defensive tidiness: transforming into `out` clobbers the input, and every finite
	// difference below then perturbed the WORLD XYZ as if it were (lon, lat, z) — a Jacobian evaluated
	// at a garbage point. That Jacobian is what VTK inverts and transposes to carry the surface NORMALS
	// onto the body, so the cube came out lit by nonsense: normals that were neither the face's nor the
	// radius', whole regions baked to black (the "hole through the north pole"), and the picture changed
	// with nothing but the light. The sphere never showed it because vtkSphericalTransform is VTK's own
	// and handles the aliasing.
	void NumericDerivative(bool fwd, const double in[3], double out[3], double der[3][3]) {
		const double at[3] = { in[0], in[1], in[2] };          // `in` may alias `out` — copy before writing
		if (fwd) this->ForwardTransformPoint(at, out);
		else     this->InverseTransformPoint(at, out);
		const double h = fwd ? 1e-4 : (1e-6 * std::max(1.0, this->Radius));
		for (int j = 0; j < 3; ++j) {
			double p[3] = { at[0], at[1], at[2] }, m[3] = { at[0], at[1], at[2] }, fp[3], fm[3];
			p[j] += h;  m[j] -= h;
			if (fwd) { this->ForwardTransformPoint(p, fp);  this->ForwardTransformPoint(m, fm); }
			else     { this->InverseTransformPoint(p, fp);  this->InverseTransformPoint(m, fm); }
			for (int i = 0; i < 3; ++i) der[i][j] = (fp[i] - fm[i]) / (2.0 * h);
		}
	}

	double Radius = 57.29577951308232;
	double ZScale = 1.0;
};
vtkStandardNewMacro(vtkQSCCubeTransform);

// Nearest hit of the ray org + t*dir with the BODY's zero-level surface (sphere or cube of radius
// globeR). false = the ray misses it entirely (sky). Same job for both bodies, one function.
static bool sceneBodyRayHit(Scene *s, const double org[3], const double dir[3], double &t) {
	const double R = s ? s->globeR : 1.0;
	if (s && s->cube) {                       // slab method against the box [-R, R]^3
		double tmin = -1e300, tmax = 1e300;
		for (int i = 0; i < 3; ++i) {
			if (std::fabs(dir[i]) < 1e-300) { if (org[i] < -R || org[i] > R) return false;  continue; }
			double t1 = (-R - org[i]) / dir[i], t2 = (R - org[i]) / dir[i];
			if (t1 > t2) std::swap(t1, t2);
			tmin = std::max(tmin, t1);  tmax = std::min(tmax, t2);
			if (tmin > tmax) return false;
		}
		t = tmin;
		return true;
	}
	const double a = dir[0]*dir[0] + dir[1]*dir[1] + dir[2]*dir[2];
	const double b = 2.0 * (org[0]*dir[0] + org[1]*dir[1] + org[2]*dir[2]);
	const double c = org[0]*org[0] + org[1]*org[1] + org[2]*org[2] - R*R;
	const double disc = b*b - 4.0*a*c;
	if (a <= 0.0 || disc < 0.0) return false;
	t = (-b - std::sqrt(disc)) / (2.0*a);
	return true;
}

// A VECTOR on a body rides a hair ABOVE the skin, and it does so GEOMETRICALLY. The body maps every
// point to a radius, so scaling the mapped point about the origin by (1 + eps) IS a radial lift — one
// number, no second body formula, and the same lift whatever the body (sphere or cube) or the VE.
// Why not a depth-buffer bias, which is what the flat map uses: a bias moves the line in DEPTH only, so
// a coastline on the near hemisphere's far shoulder gets drawn THROUGH the bulge standing in front of
// it — the user's report verbatim, "located correctly viewed from above, floating out of place seen
// sideways". A real lift cannot do that: the line is where it is, and whatever stands before it hides
// it. 3e-3 of the radius is ~19 km of Earth — enough increments on this window's depth buffer (so no z-fight against an image
// plane its z = 0 vectors are exactly coincident with) and under a pixel of parallax at any angle a
// globe is actually looked at.
static const double kGlobeVectorLift = 3e-3;
// The lift of a vector CLAMPED to the ground (globeVecGndXf): ~64 m of Earth, a rounding guard only — it
// lies on the drawn surface already and the depth nudge keeps it in front.
static const double kGlobeGroundLift = 1e-5;

static void sceneGlobeUpdateTransform(Scene *s) {
	if (!s) return;
	// ONE mapping object for the life of the scene — the attached filters hold a pointer to it, so a
	// BODY change (globe <-> cube) swaps what is concatenated INSIDE it rather than replacing it.
	const int kind = s->cube ? 1 : 0;
	if (!s->globeXf) {
		s->globeXf = vtkSmartPointer<vtkGeneralTransform>::New();
		s->globeXfKind = -1;
	}
	if (s->globeXfKind != kind) {
		s->globeXf->Identity();                     // drop the previous body, keep the object
		s->globeXf->PostMultiply();                 // applied in the order concatenated
		if (kind == 1) {
			s->cubeXf  = vtkSmartPointer<vtkQSCCubeTransform>::New();
			s->globeLin = nullptr;
			s->globeXf->Concatenate(s->cubeXf);
		}
		else {
			s->globeLin = vtkSmartPointer<vtkTransform>::New();
			auto sph = vtkSmartPointer<vtkSphericalTransform>::New();
			s->cubeXf = nullptr;
			s->globeXf->Concatenate(s->globeLin);
			s->globeXf->Concatenate(sph);
		}
		s->globeXfKind = kind;
	}
	const double k = sceneZScale(s);                // the SAME drawn z scale every flat actor gets
	if (kind == 1) {
		auto *cx = static_cast<vtkQSCCubeTransform *>(s->cubeXf.Get());
		cx->SetRadius(s->globeR);
		cx->SetZScale(k);
	}
	else {
		const double d2r = vtkMath::Pi() / 180.0;
		vtkNew<vtkMatrix4x4> M;
		M->Zero();
		M->SetElement(0, 2, k);                 M->SetElement(0, 3, s->globeR);        // r
		M->SetElement(1, 1, -d2r);              M->SetElement(1, 3, vtkMath::Pi()/2);  // phi = colatitude
		M->SetElement(2, 0, d2r);                                                      // theta = lon
		M->SetElement(3, 3, 1.0);
		s->globeLin->SetMatrix(M);
	}
	// THE VECTOR MAPPING: the SAME body transform with the radial lift behind it (kGlobeVectorLift).
	// It is built from globeXf, never beside it — a second body formula here is exactly what
	// SACRED_LAW.md forbids — and it is rebuilt in this one place, so a body swap or a VE change
	// reaches lines and surfaces together.
	if (!s->globeVecXf) s->globeVecXf = vtkSmartPointer<vtkGeneralTransform>::New();
	s->globeVecXf->Identity();
	s->globeVecXf->PostMultiply();
	s->globeVecXf->Concatenate(s->globeXf);
	// …ABOVE THE TOPMOST RASTER, not above z = 0. An image is not laid on the skin: it rides a plane at
	// its own `ex.zpos`, which is `zmax + imageStackStep` = deliberately ABOVE the relief (50_scene.cpp),
	// and on a body that height becomes a bigger RADIUS. A vector lifted a fixed hair over globeR is then
	// UNDER the map — vector data hidden by a raster, which is the one thing SACRED_LAW.md's stacking
	// rule forbids outright (it is why a coastline vanished entirely on a cubified global basemap). So
	// the lift is measured from whatever stands highest, in the same z scale the body transform uses,
	// and the constant is only the hair on top of that.
	// NO VECTOR UNDER ANY RASTER, EVER — grid or image, base or extra. So the ceiling is the highest
	// thing any raster in this window reaches: an image's plane height (ex.zpos), a grid's own zmax,
	// and the base surface's zmax. Taking only the images left a coastline inside the relief the
	// moment the window had a grid in it, which is the same violation one raster kind further along.
	double zTop = s->zmax;
	for (const auto &ex : s->extras)
		zTop = std::max(zTop, ex.isImage ? ex.zpos : ex.zmax);
	if (zTop < 0.0) zTop = 0.0;                     // an all-below-sea-level window: the skin is the ceiling
	const double lift = 1.0 + (s->globeR > 0.0 ? (zTop * k) / s->globeR : 0.0) + kGlobeVectorLift;
	s->globeVecXf->Scale(lift, lift, lift);         // about the body's centre = along the radius
	s->globeVecXf->Modified();
	// THE CEILING IS FOR A VECTOR THAT HAS NO GROUND OF ITS OWN — a lon/lat line lying at z = 0, which
	// would otherwise be buried under an image plane or inside the relief. A vector CLAMPED TO THE
	// GROUND already carries the terrain's z at every vertex (lineSetClamped -> sampleActiveZ, the same
	// sampler the readout and the profile use), so raising it to the window's global ceiling does not
	// protect it from anything — it TEARS IT OFF the surface it was just draped onto, by the whole
	// (zTop - z) of the window: over deep water that is kilometres, and on a cube face, seen close, it
	// is a coastline hanging in the sky above the sea floor. (Worse there than on the sphere: the lift
	// is a scale about the centre, and a cube point's radius runs from globeR at a face centre to
	// globeR*sqrt(3) at a corner, so the same factor lifts by up to sqrt(3) times as much.)
	// So a grounded vector gets the HAIR ONLY, from the same construction, and nothing else changes.
	if (!s->globeVecGndXf) s->globeVecGndXf = vtkSmartPointer<vtkGeneralTransform>::New();
	s->globeVecGndXf->Identity();
	s->globeVecGndXf->PostMultiply();
	s->globeVecGndXf->Concatenate(s->globeXf);
	// …and not even the hair. kGlobeVectorLift is ~19 km of Earth: sized for a flat z = 0 line against an
	// image plane it is exactly coincident with. A clamped line is draped vertex by vertex onto the tiles
	// on screen (lineDrapeBuild) and wins the depth test by applyVectorStacking's small real-z nudge, so
	// 19 km of lift only made it FLOAT — the coastline hanging above the shore, seen at a high zscale.
	const double hair = 1.0 + kGlobeGroundLift;
	s->globeVecGndXf->Scale(hair, hair, hair);
	s->globeVecGndXf->Modified();
	s->globeXf->Modified();                         // every attached filter re-executes
}

// (lon, lat, z) -> world XYZ through the transform above. The ONE forward call for C++ maths
// (graticule, limb, any future projected annotation) — always the same object the render uses.
static inline void sceneGeoToWorld(Scene *s, double lon, double lat, double z, double out[3]) {
	if (!s || !s->globe) { out[0] = lon * (s ? s->xfac : 1.0); out[1] = lat;
	                       out[2] = z * (s ? sceneZScale(s) : 1.0); return; }
	if (!s->globeXf) sceneGlobeUpdateTransform(s);
	const double in[3] = { lon, lat, z };
	s->globeXf->TransformPoint(in, out);
}

// The same mapping a VECTOR ELEMENT is rendered with: the body transform PLUS the radial vector lift
// (globeVecXf, built above). A symbol layer is vector data — a marker, a catalog, a spacecraft — so a
// point of it must land where a LINE at that same (lon, lat, z) lands, and `globeXf` alone is a
// different radius: it omits the lift, which is the window's raster ceiling plus a hair. Placing
// symbols with the raw body transform therefore put every one of them BELOW the vectors and under the
// raster ceiling on the globe — visible as a satellite body floating off the orbit track it stands
// on, by the whole (zTop*k/globeR + hair) of the window. One operation, one mapping (SACRED_LAW.md):
// this is the ONE call a symbol's globe position goes through, never `sceneGeoToWorld` beside it.
static inline void sceneGeoToWorldVec(Scene *s, double lon, double lat, double z, double out[3]) {
	if (!s || !s->globe) { sceneGeoToWorld(s, lon, lat, z, out); return; }   // flat / 3-D: no lift exists
	if (!s->globeVecXf) sceneGlobeUpdateTransform(s);
	if (!s->globeVecXf) { sceneGeoToWorld(s, lon, lat, z, out); return; }
	const double in[3] = { lon, lat, z };
	s->globeVecXf->TransformPoint(in, out);
}

// World XYZ -> (lon, lat, z). The inverse of the same object, so a readout can never disagree with
// what is drawn. Returns false only when the point is degenerate (dead centre of the sphere).
static inline bool sceneWorldToGeo(Scene *s, const double p[3], double &lon, double &lat, double &z) {
	if (!s || !s->globe) {
		lon = p[0] / ((s && s->xfac != 0.0) ? s->xfac : 1.0);
		lat = p[1];
		const double zs = s ? sceneZScale(s) : 1.0;
		z = (zs != 0.0) ? p[2] / zs : 0.0;
		return true;
	}
	if (!s->globeXf) sceneGlobeUpdateTransform(s);
	const double rho = std::sqrt(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]);
	if (rho < 1e-9) return false;
	double out[3];
	s->globeXf->GetInverse()->TransformPoint(p, out);
	lon = out[0]; lat = out[1]; z = out[2];
	while (lon < -180.0) lon += 360.0;      // one canonical branch, [-180, 180)
	while (lon >= 180.0) lon -= 360.0;
	return true;
}

// A quad that spans 60 degrees of longitude is a CHORD once it is put on a sphere, not an arc: the
// 2x2 polydata every flat image plane is built from (makeGridFromArray(z,2,2,...)) would come out
// as a flat card floating over the globe. So coarse geometry is refined BEFORE the transform, here,
// by splitting every triangle edge longer than `maxSegDeg` degrees until nothing is. Grids and
// dense coastlines already have far finer cells than that and come back untouched (one cheap pass
// that finds no long edge). Point attributes — the z scalar, the texture coordinates an image drape
// rides on, the baked normals — are interpolated at each midpoint, so a refined image keeps its
// texture exactly. Written here rather than pulled from FiltersModeling (vtkLinearSubdivisionFilter)
// because that would add a VTK module, hence a new DLL to the shipped runtime bundle, for 60 lines.
//
// LINES need it for the same reason and are the commoner case: a plate boundary, a ruler leg or a
// coarse imported track is a handful of vertices spanning tens of degrees, and a straight segment
// between two points on a sphere is a chord THROUGH it — the line would disappear inside the planet
// and re-emerge. They are refined by splitting each segment into equal steps, not by the triangle
// subdivision below (a polyline has no edges to halve, and halving would move the vertices' spacing
// rather than keep it).
static vtkSmartPointer<vtkPolyData> globeDensifyPD(vtkPolyData *in, double maxSegDeg = 2.0) {
	if (!in || !in->GetPoints()) return nullptr;
	const bool haveLines = in->GetLines() && in->GetLines()->GetNumberOfCells() > 0;
	if (in->GetNumberOfPolys() == 0 && !haveLines) return nullptr;
	// (x,y are still lon/lat here — this runs BEFORE the transform, which is the only place a
	// "how many degrees is this edge" question has an answer.)
	auto tooLong = [&](vtkPoints *P, vtkIdType a, vtkIdType b) {
		double pa[3], pb[3];  P->GetPoint(a, pa);  P->GetPoint(b, pb);
		return std::abs(pa[0]-pb[0]) > maxSegDeg || std::abs(pa[1]-pb[1]) > maxSegDeg;
	};
	// --- LINES ------------------------------------------------------------------------------------
	// Done first and on its own: a lines-only overlay (every coastline, boundary, track and ruler)
	// never reaches the triangle code below.
	if (haveLines) {
		vtkPoints *P = in->GetPoints();
		bool any = false;
		{
			auto it = vtk::TakeSmartPointer(in->GetLines()->NewIterator());
			for (it->GoToFirstCell(); !it->IsDoneWithTraversal() && !any; it->GoToNextCell()) {
				vtkIdList *ids = it->GetCurrentCell();
				for (vtkIdType e = 0; e + 1 < ids->GetNumberOfIds() && !any; ++e)
					any = tooLong(P, ids->GetId(e), ids->GetId(e+1));
			}
		}
		if (any) {
			vtkNew<vtkPoints> np;  np->DeepCopy(P);
			vtkPointData *ipd = in->GetPointData();
			vtkNew<vtkPointData> opd;
			opd->InterpolateAllocate(ipd, P->GetNumberOfPoints());
			for (vtkIdType i = 0; i < P->GetNumberOfPoints(); ++i) opd->CopyData(ipd, i, i);
			vtkNew<vtkCellArray> nc;
			auto it = vtk::TakeSmartPointer(in->GetLines()->NewIterator());
			std::vector<vtkIdType> poly;
			for (it->GoToFirstCell(); !it->IsDoneWithTraversal(); it->GoToNextCell()) {
				vtkIdList *ids = it->GetCurrentCell();
				const vtkIdType n = ids->GetNumberOfIds();
				if (n < 2) continue;
				poly.clear();
				poly.push_back(ids->GetId(0));
				for (vtkIdType e = 0; e + 1 < n; ++e) {
					const vtkIdType a = ids->GetId(e), b = ids->GetId(e+1);
					double pa[3], pb[3];  np->GetPoint(a, pa);  np->GetPoint(b, pb);
					const double span = std::max(std::abs(pa[0]-pb[0]), std::abs(pa[1]-pb[1]));
					const int k = (int)std::min(512.0, std::ceil(span / maxSegDeg));   // segments to cut it into
					for (int j = 1; j < k; ++j) {
						const double t = (double)j / k;
						const vtkIdType id = np->InsertNextPoint(pa[0] + t*(pb[0]-pa[0]),
						                                         pa[1] + t*(pb[1]-pa[1]),
						                                         pa[2] + t*(pb[2]-pa[2]));
						vtkNew<vtkIdList> src;  src->SetNumberOfIds(2);  src->SetId(0, a);  src->SetId(1, b);
						double w[2] = { 1.0 - t, t };
						opd->InterpolatePoint(ipd, id, src, w);   // per-vertex colour / scalars ride along
						poly.push_back(id);
					}
					poly.push_back(b);
				}
				nc->InsertNextCell((vtkIdType)poly.size(), poly.data());
			}
			auto out = vtkSmartPointer<vtkPolyData>::New();
			out->SetPoints(np);
			out->SetLines(nc);
			out->GetPointData()->ShallowCopy(opd);
			out->SetVerts(in->GetVerts());
			out->SetPolys(in->GetPolys());     // a lines+polys hybrid keeps its faces (none needs it today)
			return out;
		}
		if (in->GetNumberOfPolys() == 0) return nullptr;   // lines already fine -> nothing to copy
	}
	// EARLY OUT, and it is the COMMON case: a grid tile's cells are already far finer than the limit.
	// This is asked of the INPUT, whatever its cell shape, before anything is triangulated or copied —
	// returning nothing means the caller feeds the actor's ORIGINAL polydata straight to the transform.
	// The tile cache is budgeted in gigabytes; a DeepCopy of every tile that never needed refining
	// would silently double it, which is not an option.
	{
		vtkPoints *P = in->GetPoints();
		bool any = false;
		auto it = vtk::TakeSmartPointer(in->GetPolys()->NewIterator());
		for (it->GoToFirstCell(); !it->IsDoneWithTraversal() && !any; it->GoToNextCell()) {
			vtkIdList *ids = it->GetCurrentCell();
			const vtkIdType nId = ids->GetNumberOfIds();
			for (vtkIdType e = 0; e < nId && !any; ++e)
				any = tooLong(P, ids->GetId(e), ids->GetId((e+1) % nId));
		}
		if (!any) return nullptr;
	}
	// Something is too coarse -> refine, which is edge-based and therefore wants triangles.
	vtkSmartPointer<vtkPolyData> tri = in;
	{
		vtkNew<vtkTriangleFilter> tf;  tf->SetInputData(in);  tf->PassLinesOn();  tf->Update();
		if (tf->GetOutput() && tf->GetOutput()->GetNumberOfPolys() > 0) tri = tf->GetOutput();
	}
	vtkSmartPointer<vtkPolyData> cur = vtkSmartPointer<vtkPolyData>::New();
	cur->DeepCopy(tri);
	for (int pass = 0; pass < 8; ++pass) {          // 8 halvings = 256x; a 2x2 quad reaches 2 deg long before that
		vtkPoints *P = cur->GetPoints();
		vtkCellArray *C = cur->GetPolys();
		if (!P || !C) break;
		bool any = false;
		{
			auto it = vtk::TakeSmartPointer(C->NewIterator());
			for (it->GoToFirstCell(); !it->IsDoneWithTraversal() && !any; it->GoToNextCell()) {
				vtkIdList *ids = it->GetCurrentCell();
				if (ids->GetNumberOfIds() != 3) continue;
				for (int e = 0; e < 3 && !any; ++e)
					any = tooLong(P, ids->GetId(e), ids->GetId((e+1)%3));
			}
		}
		if (!any) break;
		// One uniform 1->4 split of every triangle, with midpoints shared between neighbours (keyed by
		// the vertex-id pair) so the mesh stays watertight and no crack opens along a shared edge.
		vtkNew<vtkPoints> np;  np->DeepCopy(P);
		vtkPointData *ipd = cur->GetPointData();
		vtkNew<vtkPointData> opd;                    // grows alongside np, same ids
		opd->InterpolateAllocate(ipd, P->GetNumberOfPoints());
		for (vtkIdType i = 0; i < P->GetNumberOfPoints(); ++i) opd->CopyData(ipd, i, i);
		std::map<std::pair<vtkIdType, vtkIdType>, vtkIdType> mid;
		auto midpoint = [&](vtkIdType a, vtkIdType b) {
			const std::pair<vtkIdType, vtkIdType> key(std::min(a, b), std::max(a, b));
			auto f = mid.find(key);
			if (f != mid.end()) return f->second;
			double pa[3], pb[3];  np->GetPoint(a, pa);  np->GetPoint(b, pb);
			const vtkIdType id = np->InsertNextPoint(0.5*(pa[0]+pb[0]), 0.5*(pa[1]+pb[1]), 0.5*(pa[2]+pb[2]));
			vtkNew<vtkIdList> src;  src->SetNumberOfIds(2);  src->SetId(0, a);  src->SetId(1, b);
			double w[2] = { 0.5, 0.5 };
			opd->InterpolatePoint(ipd, id, src, w);   // z scalar, tcoords and normals ride along
			mid[key] = id;
			return id;
		};
		vtkNew<vtkCellArray> nc;
		auto it = vtk::TakeSmartPointer(C->NewIterator());
		for (it->GoToFirstCell(); !it->IsDoneWithTraversal(); it->GoToNextCell()) {
			vtkIdList *ids = it->GetCurrentCell();
			if (ids->GetNumberOfIds() != 3) continue;
			const vtkIdType a = ids->GetId(0), b = ids->GetId(1), c = ids->GetId(2);
			const vtkIdType ab = midpoint(a, b), bc = midpoint(b, c), ca = midpoint(c, a);
			const vtkIdType t[4][3] = { {a, ab, ca}, {ab, b, bc}, {ca, bc, c}, {ab, bc, ca} };
			for (auto &q : t) nc->InsertNextCell(3, q);
		}
		auto nxt = vtkSmartPointer<vtkPolyData>::New();
		nxt->SetPoints(np);
		nxt->SetPolys(nc);
		nxt->GetPointData()->ShallowCopy(opd);
		nxt->SetLines(cur->GetLines());
		nxt->SetVerts(cur->GetVerts());
		cur = nxt;
	}
	return cur;
}

// Put ONE actor on the globe (on=true) or take it back off (on=false). The actor's own polydata is
// never touched: a vtkTransformPolyDataFilter carrying the scene's shared globeXf is spliced in
// front of its mapper, and the mapper input connection it displaced is kept so the detach restores
// the pipeline EXACTLY as it was (SACRED_LAW.md "removal undoes what add did"). Idempotent both ways.
//
// A globe-attached actor must sit at scale (1,1,1): its geometry has already been through the
// transform, which folds in xfac and the VE. applyVE is the one place that decides that.
// `vec` says WHAT this actor is, and therefore how much lift it needs (sceneGlobeUpdateTransform
// builds both amounts from the one body mapping):
//   VEC_NONE (0) — a surface: the body mapping itself, no lift.
//   VEC_FLAT (1) — a line/points/polygon lying at its own z with no ground under it: the mapping plus
//                  the lift to the window's raster CEILING, so no raster can bury it.
//   VEC_GND  (2) — the same, but CLAMPED to the ground: it already carries the terrain's z, so it gets
//                  the hair only. Lifting it to the ceiling is what tore a draped coastline off the
//                  surface and left it hanging over the sea floor.
enum { VEC_NONE = 0, VEC_FLAT = 1, VEC_GND = 2 };
static void globeAttachActor(Scene *s, vtkActor *a, bool on, int vec = VEC_NONE) {
	if (!s || !a) return;
	auto it = s->globeHooks.find(a);
	// WHICH transform this actor should be wearing right now. Read here, once, so the attach and the
	// re-check below can never disagree.
	vtkAbstractTransform *want = s->globeXf.Get();
	if (vec == VEC_GND  && s->globeVecGndXf) want = s->globeVecGndXf.Get();
	else if (vec != VEC_NONE && s->globeVecXf) want = s->globeVecXf.Get();
	if (on) {
		// IS THAT ENTRY STILL ABOUT THIS ACTOR? The map is keyed by a RAW vtkActor*, and nothing erases
		// an entry when its actor dies — so an element that is deleted and rebuilt (a swath re-laid
		// every frame of the satellite animation, a line edited, any tool that replaces its geometry)
		// frees an actor and VTK hands the NEXT one the very same address. The stale entry then says
		// "already on the globe" about an actor that has never been touched, this function returns at
		// once, and the element draws in RAW LON/LAT for ever — flat grey patches lying in the z = 0
		// plane beside the planet, which is exactly how it was found.
		// The hook is only real if the mapper is actually reading through its filter. That is the one
		// question worth asking here, it is a pointer compare, and it heals every such path at once
		// rather than making each delete site remember to detach.
		if (it != s->globeHooks.end()) {
			vtkPolyDataMapper *mm = vtkPolyDataMapper::SafeDownCast(a->GetMapper());
			const bool live = mm && it->second.filt &&
			                  mm->GetNumberOfInputConnections(0) > 0 &&
			                  mm->GetInputConnection(0, 0) == it->second.filt->GetOutputPort();
			if (!live) { s->globeHooks.erase(it); it = s->globeHooks.end(); }
		}
		if (it != s->globeHooks.end()) {
			// …and if the element's own state has since changed what it should be wearing — "Clamp to
			// ground" toggled on a line already on the body — re-point it. sceneGlobeSync runs this pass
			// every frame, so the toggle needs no second code path to reach the transform.
			if (it->second.filt && it->second.filt->GetTransform() != want)
				it->second.filt->SetTransform(want);
			// Already wearing it — but if the refined COPY it is being fed was made from a source that
			// has changed since (an edited line, an extended ruler), re-make it. Cheap: the check is one
			// MTime compare, and for the overwhelmingly common case (nothing refined, or nothing changed)
			// it stops right here.
			Scene::GlobeHook &h = it->second;
			if (h.srcPD && h.filt && h.srcPD->GetMTime() != h.srcMTime) {
				vtkSmartPointer<vtkPolyData> dense = globeDensifyPD(h.srcPD);
				if (dense) h.filt->SetInputData(dense);
				else       h.filt->SetInputData(h.srcPD);
				h.srcMTime = h.srcPD->GetMTime();
			}
			return;
		}
		vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(a->GetMapper());
		if (!m || m->GetNumberOfInputConnections(0) == 0) return;
		vtkAlgorithmOutput *src = m->GetInputConnection(0, 0);
		if (!src) return;
		Scene::GlobeHook h;
		h.savedIn = src;
		h.savedProducer = src->GetProducer();   // keep it alive; see the field's note
		h.filt = vtkSmartPointer<vtkTransformPolyDataFilter>::New();
		h.filt->SetTransform(want);
		// Densify coarse geometry here and feed the refined copy to the filter: an image plane is a 2x2
		// quad and a coastline segment can span tens of degrees — both cut straight through the sphere
		// as chords otherwise.
		vtkPolyData *pd = vtkPolyData::SafeDownCast(m->GetInput());
		vtkSmartPointer<vtkPolyData> dense = pd ? globeDensifyPD(pd) : nullptr;
		if (dense) { h.filt->SetInputData(dense);  h.srcPD = pd;  h.srcMTime = pd->GetMTime(); }
		else       h.filt->SetInputConnection(src);
		m->SetInputConnection(h.filt->GetOutputPort());
		// A globe actor sits at identity scale: the transform has already folded xfac and the VE into
		// the geometry it produces. Set it HERE, with the hook, so the two halves of "this actor is on
		// the globe" are one act — an actor BORN while the globe is up (a coastline plotted now, a grid
		// dropped now) carries its creator's flat-map scale until something says otherwise, and that is
		// exactly how a freshly plotted coastline ended up drawn in raw lon/lat, collapsed edge-on to a
		// single black streak across the screen.
		a->SetScale(1.0, 1.0, 1.0);
		// The far hemisphere, gone — EXCEPT for a line that stands above the surface. `globeClip` is
		// the plane through the sphere's centre, which is exactly the limb for geometry lying ON the
		// skin (every coastline, border and draped track: they leave clipLift at 0 and are clipped
		// precisely as before). A raised line is not in that position: a satellite at 420 km is still
		// in view a long way past the ground horizon, and the centre plane chopped its orbit off
		// there — the arcs that should carry on around the limb simply vanished. Such an actor gets
		// its OWN plane, pushed back by its own height, so it is cut where IT actually goes out of
		// sight. What the planet genuinely hides is then hidden by the depth buffer, which already
		// owns that job on a body (applyVectorStacking's `onBody` branch, 50_scene.cpp).
		double lift = 0.0;
		for (const auto &ov : s->overlays)
			if (ov.actor.Get() == a) { lift = ov.clipLift; break; }
		// A RAISED CURVE GETS NO CLIP PLANE AT ALL — which is exactly what the magnetic field lines
		// do (69_magfield.cpp adds none), and they are the same kind of object: solid tube geometry
		// standing off the planet. The plane exists for vectors lying ON the skin, where the coplanar
		// z-fight makes the depth test unreliable and the far hemisphere has to go geometrically. A
		// tube at 400 km is not in that position: it is real 3-D geometry against a real sphere, so
		// the DEPTH BUFFER occludes it correctly and for free, including the arcs that carry on
		// around the limb. Clipping it at the centre plane cut those off; clipping it at its own
		// height (what this first tried) was a second, invented rule for the same job.
		if (lift <= 0.0 && s->globeClip) m->AddClippingPlane(s->globeClip);
		s->globeHooks[a] = h;
	}
	else {
		if (it == s->globeHooks.end()) return;
		if (vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(a->GetMapper())) {
			if (it->second.savedIn) m->SetInputConnection(it->second.savedIn);
			// Take the plane off only if this actor was GIVEN one. A raised curve is attached
			// without one (see the attach branch), and asking VTK to remove a plane from a mapper
			// that has none is an error on the console every time the view mode changes.
			if (s->globeClip && m->GetNumberOfClippingPlanes() > 0)
				m->RemoveClippingPlane(s->globeClip);
		}
		s->globeHooks.erase(it);
	}
}

// Aim the far-side clip at the CURRENT camera: the plane sits at the planet's centre with its normal
// pointing at the eye, so "kept" is exactly the hemisphere facing the viewer. Called once per frame
// (rebuildAxisLabels), which is what makes the far side stay hidden while the globe is spun rather
// than only at the moment the mode was entered.
static void sceneGlobeAimClip(Scene *s) {
	if (!s || !s->globe || !s->ren || !s->ren->GetActiveCamera()) return;
	if (!s->globeClip) s->globeClip = vtkSmartPointer<vtkPlane>::New();
	double pos[3], foc[3];
	s->ren->GetActiveCamera()->GetPosition(pos);
	s->ren->GetActiveCamera()->GetFocalPoint(foc);
	double n[3] = { pos[0]-foc[0], pos[1]-foc[1], pos[2]-foc[2] };
	const double L = std::sqrt(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
	if (L < 1e-12) return;
	for (int i = 0; i < 3; ++i) n[i] /= L;
	// THE CUBE HAS NO SEPARATING PLANE, and pretending it does is what chopped its faces in half.
	// On a sphere the plane through the centre IS the limb: near hemisphere = { P . v > 0 }, exactly.
	// On a cube the near surface is the union of the faces with n . v > 0, which is not a half-space —
	// look at a corner and a point on the plainly visible +X face has P.v = (R + y + z)/sqrt(3), which
	// goes NEGATIVE in that face's far corner, so the clip ate a wedge out of a face being looked at
	// straight on. A convex body's own depth buffer already hides its far side (a cube view is a
	// global dataset, i.e. a closed body), so here the plane is pushed out past the farthest corner
	// (R*sqrt(3)) and clips nothing at all — the SAME plane object, still owned by the same mappers,
	// simply positioned where this body's far side actually begins.
	const double back = s->cube ? (2.0 * std::sqrt(3.0) * s->globeR) : (1e-3 * s->globeR);
	// (Sphere: a hair BEHIND the centre, so geometry sitting exactly on the great circle — the limb —
	// is not clipped away by rounding and made to flicker as the globe turns.)
	s->globeClip->SetOrigin(-back * n[0], -back * n[1], -back * n[2]);
	s->globeClip->SetNormal(n);

}

// --- surface accessors: one actor (cloud/FV/drape/image) or a tiled grid -----------------
// When the grid is tiled, the transform/bounds/visibility live on the vtkAssembly `surfGroup`
// and the renderable parts are `tiles`; otherwise everything is the single actor `surf`. These
// helpers hide that split so call sites stay uniform. (Group null + tiles empty -> surf.)
static inline vtkProp3D *surfProp(Scene *s) {
	if (s->surfGroup) return s->surfGroup.Get();
	return s->surf.Get();
}
static inline void surfSetScale(Scene *s, double x, double y, double z) {
	if (vtkProp3D *p = surfProp(s)) p->SetScale(x, y, z);
}

// THE NaN FILL COLOUR'S SURFACE — one flat, unlit quad under the grid floor, in `Scene::nanColor`.
//
// SACRED_LAW.md, preference-application law: the NaN colour is applied by CONSTRUCTION, at a point
// every grid passes through. `makeGridCTF` does that for the LUT, but a LUT paints nothing where
// there is no cell, and the mesh builders deliberately emit none over a NaN (a hole cannot be lit —
// painting the quad and letting the light multiply it turned a white NaN beige). The colour has to
// come from something BEHIND the hole, and that is this. Its absence is why a Copernicus grid's land
// showed the window background instead of the white the Preferences promise.
//
// ONE plane per scene, driven from `applyVE` — the funnel every build, VE change, flat/3-D switch and
// layer switch already ends in — so no builder has to remember a step, and from the Preferences
// handler, so a colour change reaches it like it reaches every LUT. It carries the SURFACE's own
// scale (read off the surface prop, never recomputed here) and is pushed a hair below it, so the
// order is right in a tilted view and in the flat 2-D one, where the surface's Z scale is 0.
// ONE GRID's NaN backdrop: build it on first need, then keep it at the grid's own extent and floor,
// riding its owner's scale, in the Preferences NaN colour. The base and every grid extra go through
// this same function (nanPlaneUpdate below), so a hole looks the same whichever order grids arrived in.
static void nanPlaneSync(Scene *s, vtkSmartPointer<vtkActor> &plane, vtkSmartPointer<vtkPlaneSource> &src,
                         bool want, vtkProp3D *owner, double gx0, double gx1, double gy0, double gy1,
                         double zf) {                // zf: the grid floor, where NaN nodes' geometry is pinned
	if (!want || !owner) {
		if (plane) plane->SetVisibility(0);
		return;
	}
	if (!plane) {
		src = vtkSmartPointer<vtkPlaneSource>::New();
		src->SetResolution(1, 1);
		vtkNew<vtkPolyDataMapper> map;
		map->SetInputConnection(src->GetOutputPort());
		map->ScalarVisibilityOff();                 // a flat colour, never a scalar mapped through a LUT
		plane = vtkSmartPointer<vtkActor>::New();
		plane->SetMapper(map);
		plane->GetProperty()->LightingOff();        // a hole is not a surface: no light may touch it
		plane->PickableOff();
		s->ren->AddActor(plane);
	}
	src->SetOrigin(gx0, gy0, zf);
	src->SetPoint1(gx1, gy0, zf);
	src->SetPoint2(gx0, gy1, zf);
	src->Modified();
	double sc[3] = { 1.0, 1.0, 1.0 };
	owner->GetScale(sc);
	plane->SetScale(sc[0], sc[1], sc[2]);
	// Position is applied AFTER the scale, so this offset survives a Z scale of 0 (flat 2-D) — where
	// plane and surface would otherwise be coplanar and fight for the depth buffer.
	plane->SetPosition(0.0, 0.0, -0.002 * (gx1 - gx0) * (sc[0] != 0.0 ? sc[0] : 1.0));
	plane->GetProperty()->SetColor(s->nanColor[0], s->nanColor[1], s->nanColor[2]);
	plane->SetVisibility(1);
}

static void nanPlaneUpdate(Scene *s) {
	if (!s || !s->ren) return;
	vtkProp3D *sp = surfProp(s);
	// A HOLE WEARS THE PREFERENCES NaN COLOUR (SACRED_LAW.md, preference-application law): one flat,
	// UNLIT quad at the grid floor, so a hole reads as that colour instead of as the window background.
	// Deleting it outright (41b5e13) left every flat map's holes in the background colour whatever the
	// preference said.
	//
	// FLAT-2-D ONLY: in a tilted 3-D view the same quad is a full-extent sheet standing under the
	// relief, a base plane, which is forbidden. And NEVER in a tsunami window (Scene::aquaWindow): that
	// is where it painted a collar along the Aquamoto land/water line and came up under the Water-side
	// popup's half grid, so those windows show exactly what they showed without it. `applyVE` runs on
	// every mode switch and sceneSetAquaWindow calls this too, so the quad follows both.
	const bool want = s->gridHasNaN && s->flat2d && !s->aquaWindow && !s->globe && !s->imageOnly &&
	                  !s->gridPlaceholder && sp != nullptr && sp->GetVisibility() != 0 &&
	                  s->gx1 > s->gx0 && s->gy1 > s->gy0;
	nanPlaneSync(s, s->nanPlane, s->nanPlaneSrc, want, sp, s->gx0, s->gx1, s->gy0, s->gy1, s->zmin);
	// EVERY GRID, NOT ONLY THE BASE. A grid opened second is an extra, and it has holes exactly like
	// the one opened first: the same flat-2-D-only / no-tsunami-window / owner-visible rule, the same
	// sync, its own quad at its own extent and floor, riding its own actor's scale.
	for (auto &ex : s->extras) {
		if (ex.isImage || ex.isMesh || !ex.actor) continue;
		const bool wantEx = ex.gridHasNaN && s->flat2d && !s->aquaWindow && !s->globe &&
		                    ex.actor->GetVisibility() != 0 && ex.gx1 > ex.gx0 && ex.gy1 > ex.gy0;
		nanPlaneSync(s, ex.nanPlane, ex.nanPlaneSrc, wantEx, ex.actor.Get(),
		             ex.gx0, ex.gx1, ex.gy0, ex.gy1, ex.zmin);
	}
}

// ── the 3-D view's camera gestures, in ONE place ─────────────────────────────────────────────────
// Qt pixels -> VTK display pixels, the middle-button pan, and the recentre-on-what-is-under-the-
// cursor that BOTH the middle-click and the 'c' key perform. They are free functions on a renderer
// because they have three callers that must behave identically: the main window's widget (GLView,
// 60_profile.cpp), the gizmo's key handler (20_gizmo.cpp) and the Fault plane demo's widget
// (68_faultdemo.cpp). SACRED_LAW.md: same operation, same function.

// WHAT A RECENTRE GESTURE MAY LAND ON. A window's base surface, unless the scene names its own props
// (Scene::pickTargets) — the demo's two fault blocks, and any future scene whose content is not one
// base raster. Never a per-call-site list: 'c' and the middle click must aim at the same things.
static std::vector<vtkProp *> sceneRecenterTargets(Scene *s) {
	if (!s) return {};
	if (!s->pickTargets.empty()) return s->pickTargets;
	if (vtkProp3D *p = surfProp(s)) return { p };
	return {};
}

static void displayPxFromQt(QWidget *w, vtkRenderWindow *rw, const QPoint &p, double &dx, double &dy) {
	const double r = w->devicePixelRatioF();
	const int    H = rw->GetSize()[1];
	dx = p.x() * r;                 // VTK display coords = bottom-up device px
	dy = H - p.y() * r;
}

// Drag the world under the cursor: move the camera by the world-space shift between two display
// points taken at the focal point's depth. Caller renders.
// Is this display-pixel event OWNED by `ren`? A render window can carry more than one renderer — the
// Fault plane demo hangs its deformation inset in a corner of the same window — and then "the mouse is
// over the scene" stops being the same statement as "the mouse is over THIS renderer".
//
// NOT a viewport test: the main renderer's viewport is the WHOLE window, so "inside my rectangle" is
// true for it even when the pointer is deep inside the inset. The question is which renderer the event
// is POKED into, and vtkRenderWindowInteractor::FindPokedRenderer already answers it — walking the
// collection BACKWARDS, so a small renderer added after a full-window one wins inside its own box. Same
// answer the interactor style uses to pick the camera it drives, so a handler asking this can never
// disagree with the style about whose gesture it was.
static bool renIsPoked(vtkRenderWindowInteractor *rwi, vtkRenderer *ren, int x, int y) {
	return rwi && ren && rwi->FindPokedRenderer(x, y) == ren;
}

// The world point under a display pixel, taken at the FOCAL POINT'S depth. THE one place that maths
// lives: `camPanByDisplay` drags the world with it, `camRecenterOnPick` falls back on it when there is
// no geometry under the pointer, and the gizmo's +/- zoom and arrow-key pan (20_gizmo.cpp) aim with it.
// Returns false when the renderer cannot answer (no camera, degenerate transform).
static bool camWorldAtFocalDepth(vtkRenderer *ren, double x, double y, double out[3]) {
	vtkCamera *cam = ren ? ren->GetActiveCamera() : nullptr;
	if (!cam) return false;
	double fp[3]; cam->GetFocalPoint(fp);
	ren->SetWorldPoint(fp[0], fp[1], fp[2], 1.0); ren->WorldToDisplay();
	const double depth = ren->GetDisplayPoint()[2];
	ren->SetDisplayPoint(x, y, depth); ren->DisplayToWorld();
	double w[4]; for (int i = 0; i < 4; ++i) w[i] = ren->GetWorldPoint()[i];
	if (w[3] == 0.0) return false;
	out[0] = w[0]/w[3]; out[1] = w[1]/w[3]; out[2] = w[2]/w[3];
	return true;
}

static void camPanByDisplay(vtkRenderer *ren, double ox, double oy, double nx, double ny) {
	vtkCamera *cam = ren ? ren->GetActiveCamera() : nullptr;
	if (!cam) return;
	double fp[3]; cam->GetFocalPoint(fp);
	ren->SetWorldPoint(fp[0], fp[1], fp[2], 1.0); ren->WorldToDisplay();
	const double depth = ren->GetDisplayPoint()[2];
	ren->SetDisplayPoint(nx, ny, depth); ren->DisplayToWorld();
	double np[4]; for (int i = 0; i < 4; ++i) np[i] = ren->GetWorldPoint()[i];
	ren->SetDisplayPoint(ox, oy, depth); ren->DisplayToWorld();
	double op[4]; for (int i = 0; i < 4; ++i) op[i] = ren->GetWorldPoint()[i];
	if (np[3] != 0.0) { np[0] /= np[3]; np[1] /= np[3]; np[2] /= np[3]; }
	if (op[3] != 0.0) { op[0] /= op[3]; op[1] /= op[3]; op[2] /= op[3]; }
	const double m[3] = { op[0]-np[0], op[1]-np[1], op[2]-np[2] };
	double pos[3]; cam->GetPosition(pos);
	cam->SetFocalPoint(fp[0]+m[0], fp[1]+m[1], fp[2]+m[2]);
	cam->SetPosition (pos[0]+m[0], pos[1]+m[1], pos[2]+m[2]);
	ren->ResetCameraClippingRange();
}

// Put the rotation centre on whatever was picked, keeping the view direction and distance — the
// middle-CLICK and the 'c' key are the same gesture with two triggers. Returns false when the pick
// missed every target, so the caller can skip its render.
static bool camRecenterOnPick(vtkRenderer *ren, const std::vector<vtkProp *> &targets, double x, double y) {
	vtkCamera *cam = ren ? ren->GetActiveCamera() : nullptr;
	if (!cam || targets.empty()) return false;
	vtkNew<vtkCellPicker> pk; pk->SetTolerance(0.0005);
	pk->PickFromListOn();
	for (vtkProp *p : targets) if (p) pk->AddPickList(p);
	if (!pk->Pick(x, y, 0.0, ren)) return false;
	double pick[3]; pk->GetPickPosition(pick);
	double pos[3], fp[3]; cam->GetPosition(pos); cam->GetFocalPoint(fp);
	const double d[3] = { pos[0]-fp[0], pos[1]-fp[1], pos[2]-fp[2] };
	cam->SetFocalPoint(pick);
	cam->SetPosition(pick[0]+d[0], pick[1]+d[1], pick[2]+d[2]);
	ren->ResetCameraClippingRange();
	return true;
}

// camRecenterOnPick's gesture on a POINT CLOUD. vtkCellPicker cannot pick a cloud: measured on a swath
// cloud it returned one and the same point wherever the pointer was, so 'c' jumped there once and then
// never moved again. The cloud is aimed by THE cloud pick, pickCloudPointAt (below, the hover
// readout's own): the nearest cloud point under the pointer, in scaled world coords.
static bool pickCloudPointAt(Scene *s, int dx, int dy, double w[3]);
static bool camRecenterOnCloud(Scene *s, double x, double y) {
	vtkCamera *cam = (s && s->ren) ? s->ren->GetActiveCamera() : nullptr;
	double pick[3];
	if (!cam || !s->surf || !s->surf->GetVisibility() || !pickCloudPointAt(s, int(x), int(y), pick)) return false;
	double pos[3], fp[3]; cam->GetPosition(pos); cam->GetFocalPoint(fp);
	const double d[3] = { pos[0]-fp[0], pos[1]-fp[1], pos[2]-fp[2] };
	cam->SetFocalPoint(pick);
	cam->SetPosition(pick[0]+d[0], pick[1]+d[1], pick[2]+d[2]);
	s->ren->ResetCameraClippingRange();
	return true;
}

// The same gesture aimed by the MOUSE POINTER instead of a click position — what the 'c' key needs.
// Returns false when there is no widget, or the pointer is over nothing pickable.
static bool camRecenterAtCursor(Scene *s) {
	if (!s || !s->ren || !s->widget) return false;
	double dx, dy;
	displayPxFromQt(s->widget, s->widget->renderWindow(), s->widget->mapFromGlobal(QCursor::pos()), dx, dy);
	if (s->surfCloud && s->cloudPD)                       // a point cloud: vtkCellPicker cannot pick it
		return camRecenterOnCloud(s, dx, dy);
	return camRecenterOnPick(s->ren, sceneRecenterTargets(s), dx, dy);
}
static inline void surfGetScale(Scene *s, double sc[3]) {
	if (vtkProp3D *p = surfProp(s)) p->GetScale(sc); else { sc[0]=sc[1]=sc[2]=1.0; }
}
// The ACTIVE grid layer's own (unscaled) data z range — defined next to resolveActiveGrid
// (50_scene.cpp), which is also what the readout and the colorbar resolve through, so all three
// always describe the SAME layer. false = no grid layer at all (point cloud, solid, bare image).
static bool activeGridZRange(Scene *s, double &zlo, double &zhi);
static int  activeGridGeog(Scene *s);

static bool viewBoundsFromOwner(Scene *s, double b[6]);   // below axesScaledBox: the pin, read now

static inline void surfGetBounds(Scene *s, double b[6]) {
	// GLOBE: the actor's own bounds are already the truth — its geometry has been through globeXf, so
	// GetBounds() reports the real spherical cap in world XYZ. Both overrides below are lon/lat/z
	// quantities and would describe a frame that exists in no mode but the flat one, so neither
	// applies here: a bbox in degrees means nothing once the data is on a sphere.
	if (s->globe) {
		// A VOLUME carries no base relief: the placeholder under it is not what the window shows. The
		// bounds are those of the volumes standing on the sphere (their geometry went through the same
		// mapping), so the camera frames the planet region the model covers.
		double u[6] = { 1e300, -1e300, 1e300, -1e300, 1e300, -1e300 };
		bool anyVol = false;
		for (auto &ex : s->extras) {
			if (!ex.vol || !ex.actor || !ex.actor->GetVisibility()) continue;
			double e[6];
			ex.actor->GetBounds(e);
			if (!(e[1] >= e[0])) continue;
			for (int i = 0; i < 3; ++i) { u[2*i] = std::min(u[2*i], e[2*i]);  u[2*i+1] = std::max(u[2*i+1], e[2*i+1]); }
			anyVol = true;
		}
		if (anyVol) { for (int i = 0; i < 6; ++i) b[i] = u[i];  return; }
		if (vtkProp3D *p = surfProp(s)) p->GetBounds(b);
		else { b[0]=b[2]=b[4] = -s->globeR; b[1]=b[3]=b[5] = s->globeR; }
		return;
	}
	if (s->viewBoundsOverride) {
		if (!viewBoundsFromOwner(s, b)) for (int i = 0; i < 6; ++i) b[i] = s->viewBounds[i];
	}
	else if (vtkProp3D *p = surfProp(s)) p->GetBounds(b);
	// SACRED_LAW.md "derived-variable axes law", Z half: a NEW grid is a NEW quantity with its OWN Z
	// axis and, more likely than not, its OWN UNITS (a gravity anomaly in mGal computed over a
	// bathymetry grid in m). It must never wear the parent's Z frame. The X/Y half already reframes
	// (viewBounds above); Z is taken here, at the ONE source every bounds-driven function reads
	// (applyVE's axes box, fitSnapView's camera fit, rebuildAxisLabels' tick billboards, the gizmo),
	// so they all follow the active layer automatically. When the base surface IS the active grid this
	// returns its own zmin/zmax = the actor bounds, i.e. no change to the ordinary single-grid case.
	// ...and at the ACTIVE LAYER'S OWN drawn z scale. `sceneZScale(s)` is `s->zfac * s->ve` -- the BASE
	// relief's normaliser and the BASE relief's VE -- so taking the active layer's z RANGE and scaling
	// it by that took one half of the product from one layer and the other from another: exactly what
	// layerZOf's comment forbids, in the one place every bounds consumer reads. It put the axes cube's
	// z box and fitSnapView's camera fit at the wrong height for any layer but the base (the camera
	// then framed a box tens of times too short and flew inside the grid).
	double zlo, zhi;
	if (activeGridZRange(s, zlo, zhi)) {
		const double zs = layerZScale(s, activeOwnerTag(s));   // THIS layer's own zfac * its own ve
		b[4] = zlo * zs; b[5] = zhi * zs;
	}
}
// HOW FAR IN THE VIEW IS, as a number that means something without a remembered starting point:
// the data's own width divided by the width of world the viewport currently shows. 1x = the whole
// dataset spans the window, 4x = a quarter of it does. Deliberately NOT "camera distance vs the
// distance at load": that needs an anchor captured at fit time, and it silently lies the moment a
// reframe (a crop, a new file, a derived variable) changes what "all of it" means. This definition
// re-derives itself from surfGetBounds, which is already THE bounds source every frame-driven
// function reads, so it follows the active layer for free. 0 = nothing to measure against.
static double sceneZoomFactor(Scene *s) {
	if (!s || !s->ren) return 0.0;
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (!cam) return 0.0;
	double b[6];
	surfGetBounds(s, b);
	const double dataW = b[1] - b[0];
	if (!(dataW > 0.0)) return 0.0;
	int *sz = s->ren->GetSize();
	const double aspect = (sz && sz[1] > 0) ? (double)sz[0] / (double)sz[1] : 1.0;
	double visH;
	if (cam->GetParallelProjection())
		visH = 2.0 * cam->GetParallelScale();
	else {
		double p[3], fp[3];
		cam->GetPosition(p); cam->GetFocalPoint(fp);
		const double d = std::sqrt(vtkMath::Distance2BetweenPoints(p, fp));
		visH = 2.0 * d * std::tan(vtkMath::RadiansFromDegrees(cam->GetViewAngle() * 0.5));
	}
	const double visW = visH * aspect;
	return (visW > 0.0) ? dataW / visW : 0.0;
}

// Compose and push the titlebar. THE only place setWindowTitle is called for a viewer window, so the
// file name and the readout can never drift apart or double up. Gated on the composed string really
// changing: this runs inside the render StartEvent, and handing Qt an identical title every frame is
// pointless work.
static void updateTitleZoom(Scene *s) {
	if (!s || !s->win) return;
	QString t = QString::fromStdString(s->titleBase);
	// the zoom of what is displayed: an empty launcher displays nothing (its placeholder is hidden), so none
	const double z = s->emptyStart ? 0.0 : sceneZoomFactor(s);
	if (z > 0.0) t += QString("   —   %1%").arg(qRound(z * 100.0));
	// …and whatever the DATA on screen has to say about itself, after the zoom: an Aquamoto slice puts
	// its model time here, so the window says WHEN as well as what. Set through sceneSetTitleExtra
	// (gmtvtk_set_title_extra_h); empty for everything else, which composes exactly as before.
	if (!s->titleExtra.empty()) t += QString("   —   %1").arg(QString::fromStdString(s->titleExtra));
	if (t != s->titleShown) { s->titleShown = t; s->win->setWindowTitle(t); }
}

// THE setter for a viewer window's title. Stores the host's text as the BASE and re-composes; never
// let a caller reach setWindowTitle directly, or the zoom suffix gets baked into the base and the
// next update appends a second one.
static void sceneSetTitleBase(Scene *s, const QString &base) {
	if (!s) return;
	s->titleBase = base.toStdString();
	s->titleShown.clear();                 // force the push even if the composed text is unchanged
	updateTitleZoom(s);
}

// …and THE setter for the data's own suffix (an Aquamoto slice's model time). Same rule: stored
// separately and composed by updateTitleZoom, never written into the base.
static void sceneSetTitleExtra(Scene *s, const QString &extra) {
	if (!s) return;
	const std::string e = extra.toStdString();
	if (e == s->titleExtra) return;
	s->titleExtra = e;
	s->titleShown.clear();
	updateTitleZoom(s);
}

static inline void surfSetVisibility(Scene *s, int v) {
	if (vtkProp3D *p = surfProp(s)) p->SetVisibility(v);
}
// The renderable actors carrying material / mapper / edges. Tiles when tiled, else the surf.
static inline std::vector<vtkActor*> surfActors(Scene *s) {
	std::vector<vtkActor*> v;
	if (!s->tiles.empty()) { for (auto &a : s->tiles) v.push_back(a.Get()); }
	else if (s->surf)        v.push_back(s->surf.Get());
	return v;
}

// Topmost VISIBLE raster (base relief or a dropped grid) — target of the 'e' mesh toggle and other
// per-active-raster ops. Same "highest grid-pile rank wins" rule as resolveActiveGrid (images stack
// by zpos, not the pile, so they are not raster-mesh targets). `actors` already includes the optional
// image drape so the wire toggles on both layers together. `edgeState` points at the int holding the
// current wire state (base relief: s->surfEdges, also stamped on new tiles by buildTileActor); null
// for a dropped grid (single actor — read EdgeVisibility straight off it).
struct TopRaster { std::vector<vtkActor*> actors; int *edgeState = nullptr; bool valid = false; };

static inline TopRaster resolveTopRaster(Scene *s) {
	TopRaster tr;
	int bestStack = 0; bool have = false;
	std::vector<vtkActor*> base = surfActors(s);
	vtkProp3D *sp = surfProp(s);
	if (!base.empty() && sp && sp->GetVisibility()) {
		tr.actors = base;
		if (s->drape) tr.actors.push_back(s->drape.Get());
		tr.edgeState = &s->surfEdges; tr.valid = true;
		bestStack = s->surfStack; have = true;
	}
	for (auto &ex : s->extras) {
		if (ex.isImage || !ex.actor || !ex.actor->GetVisibility()) continue;
		if (!have || ex.gstack >= bestStack) {             // ties impossible (ranks normalized unique)
			bestStack = ex.gstack; have = true; tr.valid = true;
			tr.actors = { ex.actor.Get() };
			if (ex.drape) tr.actors.push_back(ex.drape.Get());
			tr.edgeState = nullptr;
		}
	}
	return tr;
}

// One node of the tiled-LOD quadtree. Covers the inclusive full-grid index region [i0..i1]x[j0..j1],
// rendered at stride `step` (1 = full res = leaf). `actor` is built lazily and lives in surfGroup
// while resident; `lastUsed` drives LRU eviction. worldSpacing = true-coord node gap at this step
// (feeds the screen-space-error test).
struct QuadNode {
	int level = 0;
	int i0 = 0, i1 = 0, j0 = 0, j1 = 0;
	int step = 1;
	bool leaf = true;
	double cx = 0, cy = 0;            // region centre (true coords)
	double hx = 0, hy = 0;            // region half-extents (true coords): the box the view-frustum test uses
	double worldSpacing = 0;          // true-coord node gap at this node's step
	// THIS NODE'S OWN z range (true z units), for the view-frustum box. NaN = not computed yet (the
	// root's NaN means the whole tree is owed: quadZRangeEnsure, 70_window.cpp). The box used to take
	// the WHOLE LAYER's z range for every node: on a global grid that is a slab ~a tenth of the map
	// tall, so in a 3-D view nodes below and beside the screen still touched the frustum and were
	// meshed at full resolution -- 6.2 M cells per zoom step on a 21600x9600 grid, tens of GB.
	float zlo = NAN, zhi = NAN;
	QuadNode *child[4] = { nullptr, nullptr, nullptr, nullptr };
	vtkSmartPointer<vtkActor> actor;  // built geometry; null = not resident (nothing cached)
	vtkSmartPointer<vtkPolyData> tilePD;   // a GRID EXTRA's tile geometry (its pyramid has no actor per
	                                        // tile: the layer's one actor shows the appended tiles)
	// Is this node's actor currently PART OF THE SCENE? Distinct from `actor != null`, which only
	// says the geometry exists. Coarsening takes a tile OUT of the assembly but KEEPS it built, so
	// zooming back in re-adds it instead of re-meshing it (see dropNodeActor / ensureNodeActor).
	bool     inScene = false;
	// Shading state this tile's colours were baked under (Scene::styleGen). Re-baking is expensive —
	// hillshadeMapper maps every point through the CPT and shades it — so it must happen when the
	// shading actually CHANGED, not every time a cached tile comes back on screen.
	long     styleGen = 0;
	uint64_t lastUsed = 0;
	size_t   bytes = 0;
	// THE OFF-SCREEN STAND-IN. A node whose box lies wholly outside the camera frustum is drawn by a
	// TINY tile over the same box (lodCoarseStep: ~kLodCoarseSpan samples a side) instead of its full
	// up-to-513x513 one: the surface keeps covering the whole grid -- so its bounds, the axes, the VE
	// and the camera fit that read them are unchanged, and a resize never exposes a hole -- at a few
	// thousandths of the cost. Kept apart from `actor`/`tilePD` so a node that goes off screen and
	// comes back still finds its full tile in the cache. Same lifecycle flags as the full tile.
	vtkSmartPointer<vtkActor>    cActor;   // base pyramid
	vtkSmartPointer<vtkPolyData> cTilePD;  // grid extra's pyramid
	bool     cInScene  = false;
	long     cStyleGen = 0;
	size_t   cBytes    = 0;
};
static const int kLodCoarseSpan = 32;   // samples per side of an off-screen stand-in tile
static inline int lodCoarseStep(const QuadNode *n) {
	const int span = std::max(n->i1 - n->i0, n->j1 - n->j0);
	return std::max(n->step, (span + kLodCoarseSpan - 1) / kLodCoarseSpan);
}
// Resident bytes of one tile as it really sits in memory: points (float xyz 12) + z scalar 4 + normal
// 12 + the mapper's per-point RGBA colours 4 + the bakes' per-point colour 3, and per quad cell the
// 32/64-bit connectivity (4 ids + offset). The old count (28 B/pt) left the colours out, so the cache
// held more than its budget said.
static inline size_t lodTileBytes(vtkIdType npts, vtkIdType ncel) {
	return (size_t)npts * (12 + 4 + 12 + 4 + 3) + (size_t)ncel * 40;
}

// Show / hide the Profile dock — THE door every path that fills the Profile panel goes through
// (Ctrl+drag track, a plotted series, Delete profile). Its status-bar button comes and goes with it:
// there is nothing to open while no profile exists. The button's pressed state follows the dock's
// own visibility (wired where the dock is built, 70_window.cpp).
static void sceneShowProfile(Scene *s, bool show) {
	if (!s || !s->profDock) return;
	if (s->profBtn) s->profBtn->setVisible(show);
	if (show) {
		s->profDock->show();
		s->profDock->raise();
	}
	else
		s->profDock->hide();
}

// The status bar's console button: the Julia Console dock on screen -> hidden, otherwise shown with
// the cursor in its input line.
static void sceneToggleConsole(Scene *s) {
	if (!s || !s->conDock) return;
	if (!s->conDock->isHidden()) {
		s->conDock->hide();
		return;
	}
	s->conDock->show();
	s->conDock->raise();
	if (QWidget *w = s->conDock->widget()) w->setFocus(Qt::OtherFocusReason);
}

// ---- dock undock / re-dock geometry memory ---------------------------------
// A QDockWidget torn off and put back comes home wherever Qt's own bookkeeping leaves it: on a
// different edge, at a different size, and (for a dock whose title bar we replaced) sometimes
// nowhere sensible at all. So every dock in this viewer remembers ITS OWN docked area and docked
// size and restores them itself, through ONE function -- never a per-dock hand-rolled restore
// (SACRED_LAW: same operation, same function).
//
// WHAT PUTS IT BACK is QMainWindow's own layout serializer -- saveState()/restoreState(), the only
// thing in Qt that describes a dock area's SPLIT SIZES. addDockWidget + resizeDocks cannot: they
// re-insert the dock and then argue with the relayout Qt runs as the dock un-floats, which is why a
// re-docked panel landed somewhere else at some other size.
//
// So: the WHOLE window layout is snapshotted while the dock is still DOCKED -- at the mouse press
// that starts a title-bar drag, and in the float button just before it tears the panel off -- and
// that snapshot is restored the moment the dock comes back in. Area, split sizes, neighbours: all
// of it, exactly as it stood.
//
// Kept on the dock itself as a dynamic property (igDockLayout, a QByteArray), so nothing outlives
// the dock. Every dock in the window must have an objectName -- restoreState matches docks BY NAME
// and silently skips any that has none.
struct DockGeomFilter : QObject {
	QMainWindow *mw;
	DockGeomFilter(QMainWindow *m, QDockWidget *d) : QObject(d), mw(m) {}
	bool eventFilter(QObject *o, QEvent *ev) override {
		QDockWidget *d = qobject_cast<QDockWidget*>(o);
		// A press on a docked panel is the start of a possible tear-off -- the last instant the
		// layout still describes where this panel belongs. Cheap enough to take every time.
		if (d && mw && !d->isFloating() && d->isVisible()
		      && (ev->type() == QEvent::MouseButtonPress || ev->type() == QEvent::NonClientAreaMouseButtonPress))
			d->setProperty("igDockLayout", mw->saveState());
		return QObject::eventFilter(o, ev);
	}
};

// Snapshot the window layout while `d` is docked. Called before any deliberate float.
static void dockSnapshotLayout(QMainWindow *mw, QDockWidget *d) {
	if (mw && d && !d->isFloating()) d->setProperty("igDockLayout", mw->saveState());
}

// WHERE A TORN-OFF PANEL LANDS. Qt floats a dock AT THE PLACE IT WAS SITTING, which for a BOTTOM
// dock is the bottom edge of the window -- so the floating window's title bar is at, or under, the
// bottom of the screen: dragged off-screen the instant it is undocked, and unreachable. So a
// deliberate float (`force`) is placed centred on the viewer window, and any float is clamped
// wholly inside the screen's available area if it would otherwise hang off it.
static void dockPlaceFloating(QMainWindow *mw, QDockWidget *d, bool force) {
	if (!d || !d->isFloating()) return;
	QScreen *sc = (mw && mw->screen()) ? mw->screen() : QGuiApplication::primaryScreen();
	if (!sc) return;
	const QRect avail = sc->availableGeometry();
	QRect g = d->frameGeometry();
	if (!force && avail.contains(g)) return;               // dragged somewhere legible: leave it alone
	QSize sz(qMin(g.width(),  avail.width()  - 40),
	         qMin(g.height(), avail.height() - 80));
	if (sz.width() < 200) sz.setWidth(qMin(600, avail.width() - 40));
	if (sz.height() < 120) sz.setHeight(qMin(320, avail.height() - 80));
	const QPoint c = mw ? mw->frameGeometry().center() : avail.center();
	QRect want(QPoint(c.x() - sz.width() / 2, c.y() - sz.height() / 2), sz);
	if (want.right()  > avail.right())  want.moveRight(avail.right());
	if (want.bottom() > avail.bottom()) want.moveBottom(avail.bottom());
	if (want.left()   < avail.left())   want.moveLeft(avail.left());
	if (want.top()    < avail.top())    want.moveTop(avail.top());
	d->resize(want.size());
	d->move(want.topLeft());
}

// Put a just-re-docked dock back exactly where it was, from that snapshot. Deferred one event-loop
// pass: Qt is still finishing the un-float relayout inside the signal that brings us here, and a
// restoreState() run in the middle of it is undone by the rest of it.
static void dockRestoreLayout(QMainWindow *mw, QDockWidget *d) {
	if (!mw || !d) return;
	const QByteArray st = d->property("igDockLayout").toByteArray();
	if (st.isEmpty()) return;
	QPointer<QDockWidget> pd(d);
	QPointer<QMainWindow> pm(mw);
	QTimer::singleShot(0, d, [pm, pd, st]() {
		if (!pm || !pd) return;
		pm->restoreState(st);
		// restoreState puts the dock back the way the snapshot had it -- docked. If something (a
		// drop mid-restore) left it floating anyway, put it down and let the next pass re-apply.
		if (pd->isFloating()) { pd->setFloating(false); pm->restoreState(st); }
	});
}

// Wire a dock into the memory above. Call once, right after addDockWidget. `name` is the objectName
// restoreState matches on -- REQUIRED, and unique within the window.
static void installDockGeometryMemory(QMainWindow *mw, QDockWidget *d, const char *name) {
	if (!mw || !d || d->property("igDockWired").toBool()) return;
	d->setProperty("igDockWired", true);
	if (d->objectName().isEmpty() && name && name[0]) d->setObjectName(QString::fromUtf8(name));
	d->installEventFilter(new DockGeomFilter(mw, d));
	// Back in, by drag or by button: the panel returns to its own place and size, which is what
	// "re-dock" has to mean. A move BETWEEN edges without floating never comes through here, so
	// deliberately re-homing a docked panel still works.
	QObject::connect(d, &QDockWidget::topLevelChanged, d, [mw, d](bool floating) {
		if (floating) dockPlaceFloating(mw, d, /*force=*/false);   // never off the bottom of the screen
		else          dockRestoreLayout(mw, d);
	});
}

// THE undock / re-dock toggle: every title-bar float button runs this, so a panel always tears off
// the same way and always comes back to its own place and size.
static void dockToggleFloat(QMainWindow *mw, QDockWidget *d) {
	if (!d) return;
	if (!d->isFloating()) {
		dockSnapshotLayout(mw, d);
		d->setFloating(true);
		dockPlaceFloating(mw, d, /*force=*/true);   // centred on the window, fully on screen
		return;
	}
	d->setFloating(false);      // the topLevelChanged handler restores the snapshot
}

// THE fold of a 3-D window's side dock (Scene Objects, Workspace): replace the dock's title bar with a
// FoldTitleBar whose click hides `body` and shrinks the dock to the bar's thin vertical strip
// (resizeDocks), the title rotated down the window edge; un-folding restores the body and the open
// width remembered at fold time (or objDockOpenWidthPx when there is none).
static FoldTitleBar *makeDockFoldable(QMainWindow *win, QDockWidget *d, QWidget *body, const QString &titleText) {
	FoldTitleBar *bar = new FoldTitleBar(titleText, d);  // GRAPHICAL ELEMENT: dock title bar = fold toggle
	d->setTitleBarWidget(bar);                        // swap Qt's default title bar for our fold strip
	bar->onClick = [win, d, body, bar]() {
		const bool fold = body->isVisible();          // visible now -> fold it away
		// Remember the open width only from a DOCKED dock: a floating one is a free-resized
		// top-level window, and storing its width here would hand that size to the dock area
		// the panel is put back into.
		if (fold && !d->isFloating()) bar->openWidth = d->width();
		body->setVisible(!fold);                      // hide body -> dock can shrink to the strip
		bar->folded = fold;
		bar->updateGeometry();                        // sizeHint flips orientation
		bar->update();
		const int w = fold ? bar->sizeHint().width()
						   : (bar->openWidth > 0 ? bar->openWidth : objDockOpenWidthPx(d));
		// resizeDocks only moves docks INSIDE the main window; a floating dock is a top-level
		// window and must be resized as one, or folding it leaves a thin strip rattling around
		// inside a full-width window that never shrank.
		if (d->isFloating()) d->resize(w, d->height());
		else                 win->resizeDocks({d}, {w}, Qt::Horizontal);  // collapse to / expand from the strip width
	};
	return bar;
}

// Profile-track helpers (defined after ProfilePanel, below). DragCB drives these on Ctrl+drag.
// profilerBegin returns false when the cursor misses a data surface (grid/image) — vector-only
// or an empty Background region has nothing to sample, so the Ctrl+drag must not arm profiling.
static bool profilerBegin(Scene *s, int dx, int dy);
static void profilerDrag(Scene *s, int dx, int dy);
static void profilerEnd(Scene *s);
static bool profileHitAt(Scene *s, int dx, int dy);              // cursor near the profile line?
static void popupProfileMenu(Scene *s, const QPoint &globalPos); // its right-click menu
static void profileClear(Scene *s);                              // wipe the line + 2D panel

// MATLAB "peaks" — a recognizable relief surface.
static double peaks(double x, double y) {
	return  3.0 * std::pow(1 - x, 2) * std::exp(-(x * x) - std::pow(y + 1, 2))
		  - 10.0 * (x / 5.0 - std::pow(x, 3) - std::pow(y, 5)) * std::exp(-(x * x) - (y * y))
		  - (1.0 / 3.0) * std::exp(-std::pow(x + 1, 2) - (y * y));
}

// Build a structured grid surface as vtkPolyData (points + quads + z scalar),
// mirroring how grid2fv_direct emits a GMT grid.
static vtkSmartPointer<vtkPolyData> makeGridSurface(int nx, int ny, double x0, double x1, double y0, double y1,
                                                    double &zmin, double &zmax) {
	vtkNew<vtkPoints>     pts;   pts->SetDataTypeToFloat();
	vtkNew<vtkFloatArray> zval;  zval->SetName("z");
	pts->Allocate(nx * ny);
	zval->Allocate(nx * ny);

	const double dx = (x1 - x0) / (nx - 1);
	const double dy = (y1 - y0) / (ny - 1);
	zmin =  1e30; zmax = -1e30;
	for (int j = 0; j < ny; ++j) {
		double y = y0 + j * dy;
		for (int i = 0; i < nx; ++i) {
			double x = x0 + i * dx;
			double z = peaks(x, y);
			pts->InsertNextPoint(x, y, z);
			zval->InsertNextValue(z);
			if (z < zmin) zmin = z;
			if (z > zmax) zmax = z;
		}
	}

	vtkNew<vtkCellArray> quads;
	for (int j = 0; j < ny - 1; ++j) {
		for (int i = 0; i < nx - 1; ++i) {
			vtkIdType a =  j      * nx + i;
			vtkIdType b =  j      * nx + i + 1;
			vtkIdType c = (j + 1) * nx + i + 1;
			vtkIdType d = (j + 1) * nx + i;
			vtkIdType cell[4] = { a, b, c, d };
			quads->InsertNextCell(4, cell);
		}
	}

	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	pd->SetPolys(quads);
	pd->GetPointData()->SetScalars(zval);
	return pd;
}

// Paint NaN-scalar nodes/cells with the Preferences "NaN fill colour". A vtkColorTransferFunction
// maps a NaN scalar to its NanColor; the grid builders keep NaN nodes' z SCALAR = NaN (only their
// geometry z is filled to a finite floor), so those cells render in this colour. No-op for a plain
// LUT (grids always carry a CTF here).
static void applyNanColorToLut(vtkScalarsToColors *lut, const double nanRGB[3]) {
	if (auto *ctf = vtkColorTransferFunction::SafeDownCast(lut)) {
		ctf->SetNanColor(nanRGB[0], nanRGB[1], nanRGB[2]);
		ctf->SetNanOpacity(1.0);
	}
	else if (auto *tbl = vtkLookupTable::SafeDownCast(lut)) {
		tbl->SetNanColor(nanRGB[0], nanRGB[1], nanRGB[2], 1.0);
	}
}

// THE one place a grid's colour transfer function is built from a CPT (cz/crgb node arrays, the
// shape every Julia colour path already hands over).
//
// SACRED_LAW.md, "same operation, ALWAYS same function" — and its own lesson that when a value has
// more than one consumer you fix the SHARED SOURCE, not each call site. Building the CTF and
// applying the Preferences NaN fill colour were separate steps, so of the six grid-LUT builders in
// this code base only three remembered the second step: the primary surface, an added surface and
// the Preferences re-apply had the NaN colour; the cube-layer, Aquamoto-land and mesh builders
// silently dropped it. Same control, different behaviour per element type = the violation.
//
// Applying it HERE makes that impossible to get wrong: a grid LUT that exists has the NaN colour on
// it by construction, and a new builder cannot forget a step it never has to take.
// THE one place a grid mapper's scalar->colour mapping is configured.
//
// `InterpolateScalarsBeforeMapping` is deliberately OFF, and that is the whole point of this
// function. With it ON, VTK stops asking the LUT for a colour per fragment: it bakes the LUT into a
// 1-D colour TEXTURE and turns every scalar into a texture COORDINATE. A NaN scalar becomes a NaN
// coordinate, which samples the clamped edge of that texture — the vtkColorTransferFunction's
// NanColor is never consulted at all. So NaN cells came out in the ramp's end colour on every grid
// mapper that had it on, no matter how correctly the Preferences NaN fill colour had been applied
// to the LUT. Setting the colour and being able to SEE it are two different things, and the fix for
// the second one lives here.
//
// It costs a slightly less smooth gradient across a cell. Correct NaN wins.
static void configureGridMapper(vtkMapper *m, vtkScalarsToColors *lut,
                                double zmin, double zmax, bool ctfRange) {
	if (!m) return;
	m->SetLookupTable(lut);
	m->SetScalarRange(zmin, zmax);
	if (ctfRange) m->UseLookupTableScalarRangeOn();		// colours keyed to the CPT's own z nodes
	m->ScalarVisibilityOn();
	m->InterpolateScalarsBeforeMappingOff();
}

// WHY THE DISCRETIZABLE SUBCLASS. A plain vtkColorTransferFunction maps a scalar array by
// EVALUATING the piecewise function once per point — a node search plus an interpolation, measured
// at ~400 ns/point. The tiled-LOD render path hands it 800 k points at a stroke whenever a zoom
// crosses a level, and the mapper defers that work into the first Render, so the whole cost landed
// inside one frame: 30 ms of meshing followed by ~330 ms of colour mapping, i.e. ~90% of the "one
// or two zoom levels that go very slow". vtkDiscretizableColorTransferFunction is the SAME function
// (same nodes, same GetColor, same NanColor — every existing consumer, colour bar included, still
// sees a vtkColorTransferFunction) that maps ARRAYS through an internal 1024-entry table instead:
// one index, no search. Discretizing the ramp is invisible at 1024 steps.
//
// Note what this deliberately does NOT do: turn InterpolateScalarsBeforeMapping back on in
// configureGridMapper. That would be faster still and is exactly the bug fixed there — a NaN scalar
// becomes a NaN texture coordinate and never consults NanColor. The speed comes from the LUT, the
// NaN correctness stays where it was won.
static vtkSmartPointer<vtkColorTransferFunction>
makeGridCTF(const Scene *s, const double *cz, const double *crgb, int ncolor) {
	vtkSmartPointer<vtkDiscretizableColorTransferFunction> ctf =
		vtkSmartPointer<vtkDiscretizableColorTransferFunction>::New();
	for (int i = 0; i < ncolor; ++i)
		ctf->AddRGBPoint(cz[i], crgb[3*i], crgb[3*i+1], crgb[3*i+2]);
	// 1024 entries for any ordinary palette; a CLASS palette (two nodes per class, _class_nodes) needs
	// several entries per class or neighbouring classes share one, so the table grows with the nodes.
	ctf->SetNumberOfValues(std::max(1024, 8 * ncolor));
	ctf->DiscretizeOn();
	if (s) applyNanColorToLut(ctf, s->nanColor);
	return ctf;
}

// THE grid-buffer accessor. A caller-supplied z buffer arrives in one of GMT's memory layouts and is
// read WHERE IT LIES — the host NEVER transposes a grid into a second matrix first. `zlayout` is the
// layout as a 2-bit code, exactly the GMT layout string's first two characters:
//   bit 0 — set: ROW-major ('?R?', x fastest);  clear: COLUMN-major ('?C?', y fastest)
//   bit 1 — set: row 0 = NORTH ('T??');         clear: row 0 = SOUTH ('B??')
// So 0 = "BCB" (what GMT's own modules return), 3 = "TRB" (what `gmtread(..., layout="TRB")` and
// everything GDAL produces return), 1 = "BRB", 2 = "TCB". All four collapse to one offset + two
// element strides, so every consumer indexes by (ix, iy) with iy counted from the SOUTH and no
// layout costs a copy. This is the ONE place a layout is resolved (SACRED_LAW.md): a builder that
// needs a z value calls GridLay::at, never raw index maths.
// (GridLay / gridLay: defined near the top of this file, beside GridZ.)

// Fill `dst` with the grid in the CANONICAL column-major z[ix*ny+iy] order every Scene-side consumer
// (hover readout, profile, tiles, the flat-image / crop bakes) reads. This is NOT an added copy: the
// data layer was always copied into its own vector (Scene::gridZ / ExtraObj::gridZ) — the copy just
// stopped assuming the source order. A BCB source is still one flat memcpy-shaped run.
static void gridCopyToCM(std::vector<float> &dst, const float *z, int nx, int ny, int zlayout) {
	dst.resize((size_t)nx * (size_t)ny);
	if (!zlayout) { std::copy(z, z + (size_t)nx * (size_t)ny, dst.begin()); return; }
	const GridLay lay = gridLay(nx, ny, zlayout);
	for (int ix = 0; ix < nx; ++ix) {
		float *col = dst.data() + (size_t)ix * (size_t)ny;
		for (int iy = 0; iy < ny; ++iy) col[iy] = lay.at(z, ix, iy);
	}
}

// Build a surface from a caller-supplied grid, read in place through GridLay (see above): `zlayout`
// picks the source layout, (ix,iy) maps to (x[ix], y[iy]) with y ascending.
// NaN cells are PAINTED (not dropped): every quad is emitted; a NaN node keeps its
// z SCALAR = NaN (so the CTF paints it with its NanColor = the Preferences NaN fill colour) but its
// geometry z is pinned to the grid floor (zmin) so the mesh stays valid (flat filled hole).
// Display-mesh node budget. A satellite-sized grid (6000 x 6000 = 36 M nodes) meshed one node per
// grid cell is 36 M points + 36 M quads + normals + a per-point colour bake: minutes of work and
// gigabytes, which is a HANG, not a slow draw. The primary surface never hits this because it is
// tiled by the LOD quadtree; a grid ADDED to a window (a dropped grid, an RTP, a PCA component)
// goes through this function as ONE mesh, so the cap has to live here — in the one builder every
// such grid passes through, never in the tool that happened to produce a big grid.
// 1.5 M nodes ~ 1225 x 1225, i.e. about one mesh node per screen pixel on a maximised window — past
// that the extra triangles are invisible and cost only time (4 M measured ~0.7 s more per grid add).
static const long long kMeshNodeBudget = 1500000;

// A ONE-BYTE PICTURE (a grey band, a mask) AS A ONE-CHANNEL GPU TEXTURE. VTK 9.6's own loader
// (vtkOpenGLTexture::Load) sends every texture of fewer than 3 components through MapScalarsToColors,
// SetColorModeToDirectScalars or not: it keeps an RGBA copy (4 B/px) inside the vtkTexture and uploads
// RGBA. Measured 2026-11-29: a 7000 x 7000 one-byte picture cost +547 MB at its first render, 12x its
// own 47 MB. VTK's mapper draws a 1-channel texture object as grey (and a 2-channel one as grey + alpha)
// by itself — vtkOpenGLPolyDataMapper reads `GetComponents()` — so only the upload needs replacing:
// when the input is unsigned char with 1 or 2 components, this uploads the bytes as they are (GL_R8 /
// GL_RG8) whenever VTK's loader would have rebuilt the texture, then hands over to that loader, which
// finds nothing to rebuild and does the rest (activation, blending) as always. Anything else (RGB,
// RGBA, other types) is VTK's own path, untouched. VTK itself is not modified.
class GreyTexture : public vtkOpenGLTexture {
public:
	static GreyTexture *New();
	vtkTypeMacro(GreyTexture, vtkOpenGLTexture);
	void Load(vtkRenderer *ren) override {
		vtkImageData *in = this->GetInput();
		vtkDataArray *sc = in ? in->GetPointData()->GetScalars() : nullptr;
		const int nc = sc ? sc->GetNumberOfComponents() : 0;
		if (!this->ExternalTextureObject && !this->CubeMap && !this->IsDepthTexture && sc &&
		    sc->GetDataType() == VTK_UNSIGNED_CHAR && (nc == 1 || nc == 2)) {
			auto *renWin = static_cast<vtkOpenGLRenderWindow*>(ren->GetRenderWindow());
			const vtkMTimeType t = this->LoadTime.GetMTime();
			if (this->GetMTime() > t || in->GetMTime() > t || this->RenderWindow == nullptr ||
			    renWin->GetGenericContext() != this->RenderWindow->GetGenericContext() ||
			    renWin->GetContextCreationTime() > this->LoadTime) {
				int dims[3];
				in->GetDimensions(dims);
				this->RenderWindow = renWin;
				if (!this->TextureObject) this->TextureObject = vtkTextureObject::New();
				this->TextureObject->SetUseSRGBColorSpace(this->GetUseSRGBColorSpace());
				this->TextureObject->ResetFormatAndType();
				this->TextureObject->SetContext(renWin);
				this->TextureObject->Create2DFromRaw(dims[0], dims[1], nc, VTK_UNSIGNED_CHAR, sc->GetVoidPointer(0));
				const int f = this->Interpolate ? vtkTextureObject::Linear : vtkTextureObject::Nearest;
				this->TextureObject->SetMinificationFilter(f);
				this->TextureObject->SetMagnificationFilter(f);
				const int w = this->GetWrap() == vtkTexture::Repeat ? vtkTextureObject::Repeat :
				              this->GetWrap() == vtkTexture::MirroredRepeat ? vtkTextureObject::MirroredRepeat :
				              vtkTextureObject::ClampToEdge;
				this->TextureObject->SetWrapS(w);
				this->TextureObject->SetWrapT(w);
				this->TextureObject->SetWrapR(w);
				this->LoadTime.Modified();
			}
		}
		vtkOpenGLTexture::Load(ren);
	}
protected:
	GreyTexture() = default;
	~GreyTexture() override = default;
};
vtkStandardNewMacro(GreyTexture);

// THE texture for an image (dropped, derived, a drape): GreyTexture, so a one-byte picture stays one
// byte on the GPU; RGB(A) pictures go through VTK's loader exactly as a plain vtkTexture would.
static vtkSmartPointer<vtkTexture> newImageTexture() {
	return vtkSmartPointer<vtkTexture>::Take(GreyTexture::New());
}

// IMAGE-TEXTURE BUDGET — the image counterpart of kMeshNodeBudget. An image's texture is uploaded to the
// graphics card, and that upload is what costs: measured 2026-11-29 on a 7000 x 7000 picture, the first
// render committed +360 MB for an RGBA texture (2x its size) and +547 MB for a ONE-byte grey/mask one
// (12x), on integrated graphics all of it ordinary RAM charged to iGMT. A screen shows ~2-3 M pixels,
// so a texture past this side is invisible detail paid for in memory. The FULL-RESOLUTION image stays
// with the host (readout, computations, Save), exactly as a grid keeps its full z beside a capped mesh.
static const int kImageTexMax = 4096;

// The pixels to hand to the GPU for an image of iw x ih pixels, `nb` bytes each (row 0 = south, as
// every texture buffer here): `img` itself when its long side fits kImageTexMax, else an AREA-AVERAGED
// copy in `buf`, no larger than kImageTexMax on its long side, and iw/ih are set to that copy's size.
// Each output texel averages exactly the source pixels whose span it covers, so the picture keeps its
// place on its bounding box. With an alpha band (nb 2 or 4) the colour is averaged weighted by alpha —
// a transparent pixel's hidden colour never bleeds into a visible edge (see _alpha_bleed!, drape.jl).
static const unsigned char *capImageTexture(const unsigned char *img, int &iw, int &ih, int nb,
                                            std::vector<unsigned char> &buf) {
	if (!img || iw <= 0 || ih <= 0 || nb <= 0 || nb > 4 || std::max(iw, ih) <= kImageTexMax) return img;
	const double sc = (double)kImageTexMax / std::max(iw, ih);
	const int ow = std::max(1, (int)std::lround(iw * sc)), oh = std::max(1, (int)std::lround(ih * sc));
	buf.assign((size_t)ow * oh * nb, 0);
	const bool hasA = (nb == 2 || nb == 4);
	const int nc = hasA ? nb - 1 : nb;                 // colour channels (alpha is the last band)
	for (int r = 0; r < oh; ++r) {
		const int y0 = (int)((long long)r * ih / oh);
		const int y1 = std::max(y0 + 1, (int)((long long)(r + 1) * ih / oh));
		for (int c = 0; c < ow; ++c) {
			const int x0 = (int)((long long)c * iw / ow);
			const int x1 = std::max(x0 + 1, (int)((long long)(c + 1) * iw / ow));
			unsigned long long acc[4] = { 0, 0, 0, 0 }, accw[3] = { 0, 0, 0 }, wsum = 0;
			for (int y = y0; y < y1; ++y) {
				const unsigned char *p = img + ((size_t)y * iw + x0) * nb;
				for (int x = x0; x < x1; ++x, p += nb) {
					for (int k = 0; k < nb; ++k) acc[k] += p[k];
					if (hasA) {
						const unsigned a = p[nb - 1];
						wsum += a;
						for (int k = 0; k < nc; ++k) accw[k] += (unsigned long long)p[k] * a;
					}
				}
			}
			const unsigned long long n = (unsigned long long)(y1 - y0) * (x1 - x0);
			unsigned char *o = buf.data() + ((size_t)r * ow + c) * nb;
			for (int k = 0; k < nb; ++k) o[k] = (unsigned char)((acc[k] + n / 2) / n);
			if (hasA && wsum > 0)
				for (int k = 0; k < nc; ++k) o[k] = (unsigned char)((accw[k] + wsum / 2) / wsum);
		}
	}
	iw = ow;  ih = oh;
	return buf.data();
}

static vtkSmartPointer<vtkPolyData> makeGridFromArray(const float *z, int nx, int ny,
													  double x0, double x1,
													  double y0, double y1,
													  double &zmin, double &zmax,
													  bool triangulate = true,
													  bool wantTC = true,     // texture coords only needed for image drape
													  int zlayout = 0,
													  bool holeRim = false) { // Scene::aquaWindow: tsunami NaN-hole rim
	// Over budget: mesh a SUBSAMPLE of the nodes. Only the geometry is thinned — the caller keeps the
	// full-resolution z (Scene::gridZ / ExtraObj::gridZ), which is what the hover readout, the colour
	// bar, the flat-2D bake and every computation read, so nothing but the triangle count changes.
	// The sample keeps the FIRST and LAST node of each axis, so x0/x1/y0/y1 still describe the mesh
	// exactly and the georeferencing is untouched.
	if ((long long)nx * (long long)ny > kMeshNodeBudget && nx > 1 && ny > 1) {
		const int step = (int)std::ceil(std::sqrt((double)nx * (double)ny / (double)kMeshNodeBudget));
		int mx = (nx - 1) / step + 1,  my = (ny - 1) / step + 1;
		if ((long long)(mx - 1) * step < nx - 1) ++mx;      // ... and land exactly on the last node
		if ((long long)(my - 1) * step < ny - 1) ++my;
		const GridLay lay = gridLay(nx, ny, zlayout);
		std::vector<float> zd((size_t)mx * my);
		for (int j = 0; j < my; ++j) {                      // BCB (column-major, south-first) output
			const int sj = std::min(j * step, ny - 1);
			for (int i = 0; i < mx; ++i)
				zd[(size_t)i * my + j] = lay.at(z, std::min(i * step, nx - 1), sj);
		}
		auto pd = makeGridFromArray(zd.data(), mx, my, x0, x1, y0, y1, zmin, zmax, triangulate, wantTC, 0, holeRim);
		// z range is the DATA's, not the subsample's: it drives the Z axis and the colour bar, and
		// those must describe the grid, not the triangles (SACRED_LAW.md, derived-variable axes law).
		double lo = 1e30, hi = -1e30;
		for (long long k = 0; k < (long long)nx * ny; ++k) {
			const float v = z[k];
			if (!std::isnan(v)) { if (v < lo) lo = v;  if (v > hi) hi = v; }
		}
		if (lo <= hi) { zmin = lo; zmax = hi; }
		return pd;
	}
	vtkNew<vtkPoints>     pts;   pts->SetDataTypeToFloat();
	vtkNew<vtkFloatArray> zval;  zval->SetName("z");
	vtkNew<vtkFloatArray> tcoord; tcoord->SetNumberOfComponents(2); tcoord->SetName("tc");
	pts->Allocate(nx * ny);
	zval->Allocate(nx * ny);
	if (wantTC) tcoord->Allocate(2 * nx * ny);

	const GridLay lay = gridLay(nx, ny, zlayout);
	const double dx = (nx > 1) ? (x1 - x0) / (nx - 1) : 0.0;
	const double dy = (ny > 1) ? (y1 - y0) / (ny - 1) : 0.0;
	const double xspan = (x1 != x0) ? (x1 - x0) : 1.0;
	const double yspan = (y1 != y0) ? (y1 - y0) : 1.0;
	zmin =  1e30; zmax = -1e30;
	for (int j = 0; j < ny; ++j) {            // j = y row
		double y = y0 + j * dy;
		for (int i = 0; i < nx; ++i) {        // i = x col
			double x = x0 + i * dx;
			double zz = lay.at(z, i, j);
			pts->InsertNextPoint(x, y, zz);
			zval->InsertNextValue(zz);
			if (wantTC) {
				tcoord->InsertNextValue((x - x0) / xspan);   // u: west->east
				tcoord->InsertNextValue((y - y0) / yspan);   // v: south->north (texture is south-first)
			}
			if (!std::isnan(zz)) {
				if (zz < zmin) zmin = zz;
				if (zz > zmax) zmax = zz;
			}
		}
	}
	if (zmin > zmax) { zmin = 0.0; zmax = 1.0; }   // all-NaN guard

	// NaN nodes' GEOMETRY z. A NaN node on the RIM of a hole — one that still has data neighbours —
	// takes the MEAN OF THOSE NEIGHBOURS, in z and in its scalar alike; a NaN node with no data
	// around it is pinned to the grid floor as before (it carries no cell, so only its coordinate
	// has to be finite). Same id order as the insert loop above (id = j*nx + i).
	//
	// THE RIM IS WHY. A cell whose corners straddle a hole's edge used to be dropped, and where TWO
	// grids are cut from one field by the same mask (an Aquamoto layer's water half and land half)
	// BOTH of them dropped it: a one-cell slot ran along the whole coastline, owned by nobody —
	// invisible from above, wide open as the camera tilts. The rim node gives that cell four finite
	// corners with honest values, so the two meshes meet along it instead of both refusing it.
	std::vector<float> rimZ;                   // written after the scan, so a rim never feeds a rim
	std::vector<vtkIdType> rimId;
	for (int j = 0; j < ny; ++j) {
		for (int i = 0; i < nx; ++i) {
			if (!std::isnan(lay.at(z, i, j))) continue;
			double acc = 0.0; int n = 0;
			// The rim is the TSUNAMI's (`holeRim`). Anywhere else a NaN is never given a value: the node
			// is pinned to the floor with its NaN scalar and the cell rule below draws only between real
			// nodes (makeGridTile's rule).
			if (holeRim)
				for (int dj = -1; dj <= 1; ++dj)
					for (int di = -1; di <= 1; ++di) {
						if (!di && !dj) continue;
						const int ii = i + di, jj = j + dj;
						if (ii < 0 || ii >= nx || jj < 0 || jj >= ny) continue;
						const double v = lay.at(z, ii, jj);
						if (!std::isnan(v)) { acc += v; ++n; }
					}
			const vtkIdType id = (vtkIdType)j * nx + i;
			pts->SetPoint(id, x0 + i * dx, y0 + j * dy, n ? acc / n : zmin);
			if (n) { rimId.push_back(id); rimZ.push_back((float)(acc / n)); }
		}
	}
	// The scalar too: left NaN, the CTF would paint the rim in the NaN fill colour and draw a bright
	// collar around every hole — the cell is real now, so it must carry a real value.
	for (size_t k = 0; k < rimId.size(); ++k) zval->SetValue(rimId[k], rimZ[k]);

	vtkNew<vtkCellArray> cells;
	// vtkCellArray defaults to 64-bit ids on win64. A grid id is < nx*ny; when that fits in
	// int32 use 32-bit connectivity storage -> halve the cell-array RAM (huge on big grids).
	if ((double)nx * (double)ny < 2.0e9) cells->Use32BitStorage();
	for (int j = 0; j < ny - 1; ++j) {
		for (int i = 0; i < nx - 1; ++i) {
			vtkIdType a =  j      * nx + i;
			vtkIdType b =  j      * nx + i + 1;
			vtkIdType c = (j + 1) * nx + i + 1;
			vtkIdType d = (j + 1) * nx + i;
			// A NaN IS A DATA HOLE, and the hole stays a real gap in the mesh: no geometry, no normal,
			// NOTHING FOR THE LIGHT TO HIT (emitting the quad and relying on the NaN scalar -> CTF
			// NanColor paints the right colour and then lets the PBR light multiply it — white NaN
			// came out beige). What changed is only the hole's RIM: a cell with at least one corner
			// on data is kept, its NaN corners carrying the neighbour mean set above, so the edge is
			// a full cell wide instead of half of one. A cell with NO data at all is still dropped.
			{
				const int nanN = (int)std::isnan(lay.at(z, i,     j    )) + (int)std::isnan(lay.at(z, i + 1, j    )) +
				                 (int)std::isnan(lay.at(z, i + 1, j + 1)) + (int)std::isnan(lay.at(z, i,     j + 1));
				if (holeRim) {
					if (nanN == 4) continue;                 // tsunami: the rim, as always
				}
				else if (nanN > 0) {
					// Outside a tsunami window: ONLY BETWEEN REAL NODES -- three real corners draw their
					// triangle, fewer draw nothing (makeGridTile's rule, same reason).
					if (nanN == 1) {
						const vtkIdType cq[4] = { a, b, c, d };
						const bool nanAt[4] = { std::isnan(lay.at(z, i, j)) != 0, std::isnan(lay.at(z, i + 1, j)) != 0,
						                        std::isnan(lay.at(z, i + 1, j + 1)) != 0, std::isnan(lay.at(z, i, j + 1)) != 0 };
						int bad = 0; while (bad < 4 && !nanAt[bad]) ++bad;
						const vtkIdType tri[3] = { cq[(bad + 1) % 4], cq[(bad + 2) % 4], cq[(bad + 3) % 4] };
						cells->InsertNextCell(3, tri);
					}
					continue;
				}
			}
			if (triangulate) {
				vtkIdType t1[3] = { a, b, c };   // lower-right tri
				vtkIdType t2[3] = { a, c, d };   // upper-left  tri
				cells->InsertNextCell(3, t1);
				cells->InsertNextCell(3, t2);
			}
			else {
				vtkIdType quad[4] = { a, b, c, d };
				cells->InsertNextCell(4, quad);
			}
		}
	}

	// Per-vertex normals computed INLINE from the height field (central differences of z),
	// so this single polydata feeds the mapper directly and we SKIP vtkPolyDataNormals -> no
	// full second copy of points+cells+scalars (the dominant grid-RAM waste). Point id order
	// matches the insert loop above: id = j*nx + i. NaN node / NaN neighbour -> flat up normal.
	vtkNew<vtkFloatArray> norm; norm->SetNumberOfComponents(3); norm->SetName("Normals");
	norm->SetNumberOfTuples((vtkIdType)nx * ny);
	for (int j = 0; j < ny; ++j) {
		for (int i = 0; i < nx; ++i) {
			float nxv = 0.f, nyv = 0.f, nzv = 1.f;
			const float zc = lay.at(z, i, j);
			if (!std::isnan(zc)) {
				const int il = i > 0 ? i-1 : i,  ir = i < nx-1 ? i+1 : i;
				const int jd = j > 0 ? j-1 : j,  ju = j < ny-1 ? j+1 : j;
				const float zl = lay.at(z, il, j),  zr = lay.at(z, ir, j);
				const float zb = lay.at(z, i, jd),  zt = lay.at(z, i, ju);
				if (!holeRim) {
					// By a hole: one-sided differences from the REAL neighbours it has (makeGridTile's rule),
					// never the flat normal that lit a pale ring round every hole.
					auto slope = [&](float lo, float hi, int dLo, int dHi, double h) -> double {
						if (!std::isnan(lo) && !std::isnan(hi) && dHi + dLo > 0) return (hi - lo) / ((dHi + dLo) * h);
						if (!std::isnan(hi) && dHi > 0) return (hi - zc) / (dHi * h);
						if (!std::isnan(lo) && dLo > 0) return (zc - lo) / (dLo * h);
						return 0.0;
					};
					const double gx = slope(zl, zr, i - il, ir - i, dx);
					const double gy = slope(zb, zt, j - jd, ju - j, dy);
					double vx = -gx, vy = -gy, vz = 1.0;
					const double inv = 1.0 / std::sqrt(vx*vx + vy*vy + vz*vz);
					nxv = (float)(vx*inv); nyv = (float)(vy*inv); nzv = (float)(vz*inv);
				}
				else if (!std::isnan(zl) && !std::isnan(zr) && !std::isnan(zb) && !std::isnan(zt)) {
					const double ddx = (ir - il) * dx, ddy = (ju - jd) * dy;
					const double gx = ddx != 0.0 ? (zr - zl) / ddx : 0.0;
					const double gy = ddy != 0.0 ? (zt - zb) / ddy : 0.0;
					double vx = -gx, vy = -gy, vz = 1.0;
					const double inv = 1.0 / std::sqrt(vx*vx + vy*vy + vz*vz);
					nxv = (float)(vx*inv); nyv = (float)(vy*inv); nzv = (float)(vz*inv);
				}
			}
			const vtkIdType id = (vtkIdType)j*nx + i;
			norm->SetTypedComponent(id, 0, nxv);
			norm->SetTypedComponent(id, 1, nyv);
			norm->SetTypedComponent(id, 2, nzv);
		}
	}

	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	pd->SetPolys(cells);
	pd->GetPointData()->SetScalars(zval);
	pd->GetPointData()->SetNormals(norm);     // baked normals -> buildAndShow skips vtkPolyDataNormals
	if (wantTC) pd->GetPointData()->SetTCoords(tcoord);   // for optional image drape
	return pd;
}

// A grid geometry coloured PER CELL (makeGridTile's pixelCells squares: value + normal on the square,
// corners shared). Marked in field data so the one shading bake can tell it from a mesh that merely
// carries a per-face z (those are not grid tiles and are not relief-shaded). A vtkAppendPolyData does
// not carry field data across, so a layer's appended tiles are re-marked after the append.
static void markPixelCells(vtkPolyData *pd) {
	if (!pd || !pd->GetFieldData()) return;
	vtkNew<vtkUnsignedCharArray> f;  f->SetName("igmtPixelCells");  f->InsertNextValue(1);
	pd->GetFieldData()->AddArray(f);
}
static bool isPixelCells(vtkPolyData *pd) {
	return pd && pd->GetFieldData() && pd->GetFieldData()->GetAbstractArray("igmtPixelCells") != nullptr;
}

// Build ONE tile of a grid: the inclusive node block [i0..i1] x [j0..j1] of the full column-major
// z[i*ny + j], as a small quad polydata with baked per-vertex normals (z-scalar for CPT colour).
// Adjacent tiles SHARE their boundary row/col (i1 == next i0) so the seam has no gap. Normals are
// computed from the GLOBAL neighbours, so a border vertex's normal matches the neighbouring tile
// (no lighting seam). No tcoords (the tiled path is the plain CPT grid, never draped). Local point
// id = (j-j0)*tw + (i-i0). The basis for the tiled-LOD render (P1/P2).
static vtkSmartPointer<vtkPolyData> makeGridTile(const float *z, int nx, int ny,
												 int i0, int i1, int j0, int j1,
												 double x0, double dx, double y0, double dy,
												 double fillZ,       // NaN nodes' geometry z (grid floor) -> painted flat hole
												 int step = 1,       // step>1 -> coarse LOD tile (sub-sampled)
												 bool holeRim = false,    // Scene::aquaWindow: tsunami NaN-hole rim
												 bool pixelCells = false,  // grid with NaNs: each node its own square
												 int zlayout = 0) {        // GridLay code of z: the buffer is read WHERE IT LIES
	if (step < 1) step = 1;
	const GridLay ZL = gridLay(nx, ny, zlayout);   // THE layout resolver: z is never re-ordered
	// Sampled global indices for this tile, ALWAYS including the far edge i1/j1 so a coarse tile
	// still spans its whole region and meets neighbours. step=1 -> every node (full res).
	std::vector<int> xs, ys;
	for (int i = i0; i < i1; i += step) xs.push_back(i);  xs.push_back(i1);
	for (int j = j0; j < j1; j += step) ys.push_back(j);  ys.push_back(j1);
	const int tw = (int)xs.size(), th = (int)ys.size();

	// ── EACH NODE ITS OWN SQUARE (a grid that has NaNs, outside a tsunami window) ─────────────────
	// A mesh whose CORNERS are the nodes cannot respect NaNs: a cell exists only between real nodes,
	// so the half-cell around every real node at a hole's edge (and every isolated real node) has no
	// area -- a daily SST grid showed 13% of the map where its data covers 17.6% -- and the only way
	// to give it area is to invent values at the NaN corners. Here every real node is a square of its
	// own, coloured by ITS value and lit by ITS normal, and a NaN node is simply no square: the same
	// footprint the flat per-pixel bake (method 7) paints, and nothing invented. The squares' corners
	// take the mean of the REAL nodes that meet there, so the surface stays continuous across data.
	// Each tile draws its sampled nodes except the far edge i1/j1 (the next tile's first), unless that
	// edge is the grid's own last node. A coarse node's square covers its whole step x step block.
	if (pixelCells) {
		auto Zp = [&](int a, int b) -> float {
			a = a < 0 ? 0 : (a > nx - 1 ? nx - 1 : a);
			b = b < 0 ? 0 : (b > ny - 1 ? ny - 1 : b);
			return ZL.at(z, a, b);
		};
		//
		// SHARED CORNERS, VALUE AND NORMAL ON THE SQUARE. Every square used to own four private vertices,
		// each repeating the square's value and normal: 4 x (xyz + z + normal + colours) per node. But a
		// corner's height is the mean of the real nodes that meet there -- the SAME number for every square
		// that touches it -- so the corners are one lattice the squares share, and the per-square value and
		// normal live where they belong, on the cell. Same squares, same colours, same light, about a
		// third of the memory (measured 2026-11-13: the 4-vertex tiles were most of a Landsat window's
		// footprint). The field-data flag `igmtPixelCells` tells the shading bake (hillshadeMapper) that
		// this geometry is coloured per CELL; nothing else needs to know.
		const int nxs = (xs.back() == nx - 1) ? tw : tw - 1;
		const int nys = (ys.back() == ny - 1) ? th : th - 1;
		// the mean of the real nodes among (a0|a1) x (b0|b1): the height of the corner they share
		auto cornerZ = [&](int a0, int a1, int b0, int b1, float self) -> float {
			const float v[4] = { Zp(a0, b0), Zp(a1, b0), Zp(a0, b1), Zp(a1, b1) };
			double acc = 0.0; int n = 0;
			for (float w : v) if (!std::isnan(w)) { acc += w; ++n; }
			return n ? (float)(acc / n) : self;
		};
		// Corner lattice: column c in 0..nxs, row r in 0..nys. Corner c is the LEFT edge of square c and
		// the RIGHT edge of square c-1 -- the very x both squares used to put there on their own. Its
		// height takes the sampled columns on either side of it (the previous code took (i-s, i) on a
		// square's left and (i, i+s) on its right, which is the same pair wherever the sampling is
		// regular; at the one irregular gap -- the last interval before a grid's final node at a coarse
		// step -- the two squares used to disagree there and left a hairline step).
		const int ncx = nxs + 1, ncy = nys + 1;
		auto cornerX = [&](int c) -> double {
			if (c < nxs) return x0 + (xs[c] - 0.5) * dx;
			const int i = xs[nxs - 1];
			const int in = (nxs < tw) ? xs[nxs] : i + 1;
			return x0 + ((xs.back() == nx - 1 && nxs == tw) ? (i + 0.5) : (in - 0.5)) * dx;
		};
		auto cornerY = [&](int r) -> double {
			if (r < nys) return y0 + (ys[r] - 0.5) * dy;
			const int j = ys[nys - 1];
			const int jn = (nys < th) ? ys[nys] : j + 1;
			return y0 + ((ys.back() == ny - 1 && nys == th) ? (j + 0.5) : (jn - 0.5)) * dy;
		};
		auto sideL = [&](int c) { return (c > 0) ? xs[c - 1] : xs[0] - step; };          // sampled column left of corner c
		auto sideR = [&](int c) { return (c < tw) ? xs[c] : xs[tw - 1] + step; };        // …and right of it
		auto sideD = [&](int r) { return (r > 0) ? ys[r - 1] : ys[0] - step; };
		auto sideU = [&](int r) { return (r < th) ? ys[r] : ys[th - 1] + step; };
		vtkNew<vtkPoints> ppts;  ppts->SetDataTypeToFloat();  ppts->SetNumberOfPoints((vtkIdType)ncx * ncy);
		for (int r = 0; r < ncy; ++r) {
			const double yc = cornerY(r);
			const int bD = sideD(r), bU = sideU(r);
			for (int c = 0; c < ncx; ++c)
				ppts->SetPoint((vtkIdType)r * ncx + c, cornerX(c), yc,
				               cornerZ(sideL(c), sideR(c), bD, bU, (float)fillZ));
		}
		vtkNew<vtkFloatArray> cval;  cval->SetName("z");  cval->Allocate((vtkIdType)nxs * nys);
		vtkNew<vtkFloatArray> cnrm;  cnrm->SetNumberOfComponents(3);  cnrm->SetName("Normals");
		cnrm->Allocate((vtkIdType)nxs * nys * 3);
		vtkNew<vtkCellArray>  pcells;
		pcells->Use32BitStorage();               // a tile has far fewer than 2^31 points
		pcells->AllocateEstimate((vtkIdType)nxs * nys, 4);
		for (int jj = 0; jj < nys; ++jj) {
			const int j = ys[jj];
			for (int ii = 0; ii < nxs; ++ii) {
				const int i = xs[ii];
				const float zc = ZL.at(z, i, j);
				if (std::isnan(zc)) continue;                               // a NaN node is no square
				// normal from the node's REAL full-res neighbours, one-sided by a hole
				const int il = i > 0 ? i - 1 : i, ir = i < nx - 1 ? i + 1 : i;
				const int jd = j > 0 ? j - 1 : j, ju = j < ny - 1 ? j + 1 : j;
				auto slope = [&](float lo, float hi, int dLo, int dHi, double h) -> double {
					if (!std::isnan(lo) && !std::isnan(hi) && dHi + dLo > 0) return (hi - lo) / ((dHi + dLo) * h);
					if (!std::isnan(hi) && dHi > 0) return (hi - zc) / (dHi * h);
					if (!std::isnan(lo) && dLo > 0) return (zc - lo) / (dLo * h);
					return 0.0;
				};
				const double gx = slope(Zp(il, j), Zp(ir, j), i - il, ir - i, dx);
				const double gy = slope(Zp(i, jd), Zp(i, ju), j - jd, ju - j, dy);
				double vx = -gx, vy = -gy, vz = 1.0;
				const double inv = 1.0 / std::sqrt(vx*vx + vy*vy + vz*vz);
				vx *= inv; vy *= inv; vz *= inv;
				const vtkIdType sw = (vtkIdType)jj * ncx + ii;
				const vtkIdType quad[4] = { sw, sw + 1, sw + ncx + 1, sw + ncx };   // SW, SE, NE, NW
				pcells->InsertNextCell(4, quad);
				cval->InsertNextValue(zc);                                  // the square wears ITS value
				cnrm->InsertNextTuple3(vx, vy, vz);
			}
		}
		vtkSmartPointer<vtkPolyData> ppd = vtkSmartPointer<vtkPolyData>::New();
		ppd->SetPoints(ppts);
		ppd->SetPolys(pcells);
		ppd->GetCellData()->SetScalars(cval);
		ppd->GetCellData()->SetNormals(cnrm);
		markPixelCells(ppd);
		return ppd;
	}

	vtkNew<vtkPoints>     pts;  pts->SetDataTypeToFloat(); pts->Allocate(tw * th);
	vtkNew<vtkFloatArray> zval; zval->SetName("z");        zval->Allocate(tw * th);
	vtkNew<vtkFloatArray> nrm;  nrm->SetNumberOfComponents(3); nrm->SetName("Normals");
	nrm->SetNumberOfTuples((vtkIdType)tw * th);

	// Which vertices sample no data at all -- outside a tsunami window the cell test below reads THIS,
	// because a coarse vertex may stand in for a real node of its block (see `si`/`sj`).
	std::vector<char> vtxNaN((size_t)tw * th, 0);
	auto Z = [&](int a, int b) -> float { return ZL.at(z, a, b); };   // full-res node value
	for (int jj = 0; jj < th; ++jj) {
		const int j = ys[jj]; const double y = y0 + j * dy;
		for (int ii = 0; ii < tw; ++ii) {
			const int i = xs[ii]; const double x = x0 + i * dx;
			// A NaN IS NEVER GIVEN A VALUE here (outside a tsunami window): no neighbour mean, no value
			// borrowed from another node. What a NaN node cannot carry, the cell rule below handles by
			// drawing only between REAL nodes.
			const int si = i, sj = j;
			const float zz = ZL.at(z, i, j);
			vtxNaN[(size_t)jj * tw + ii] = std::isnan(zz) ? 1 : 0;
			// NaN node. On the RIM of a hole (data among its full-res neighbours) it takes their MEAN,
			// in geometry and in scalar alike -- the same rule makeGridFromArray uses, and for the same
			// reason: the rim cell is kept now, so its NaN corners must carry honest finite values or
			// the hole's edge is half a cell short and the CTF paints a collar around it. With no data
			// around it at all, it is pinned to the floor as before (it carries no cell).
			// (Tsunami path only.)
			float zrim = zz;
			if (holeRim && std::isnan(zz)) {
				double acc = 0.0; int n = 0;
				for (int dj = -1; dj <= 1; ++dj)
					for (int di = -1; di <= 1; ++di) {
						if (!di && !dj) continue;
						const int ii2 = i + di, jj2 = j + dj;
						if (ii2 < 0 || ii2 >= nx || jj2 < 0 || jj2 >= ny) continue;
						const float v = ZL.at(z, ii2, jj2);
						if (!std::isnan(v)) { acc += v; ++n; }
					}
				if (n) zrim = (float)(acc / n);
			}
			pts->InsertNextPoint(x, y, std::isnan(zrim) ? fillZ : zrim);
			zval->InsertNextValue(zrim);
			// ILLUMINATION COMES FROM THE GRID, NOT FROM THE MESH. The normal is computed from this
			// node's TRUE FULL-RESOLUTION neighbours (i±1, j±1), never from the LOD-sampled ones, so
			// one node has ONE normal at every zoom level -- which is the only way the hillshade can
			// be the same illumination at every zoom step.
			//
			// It used to read the SAMPLED neighbours (step nodes away), so a node's normal changed
			// with the LOD: fine detail at step 1, progressively smoothed as the view pulled back, and
			// re-baked by hillshadeMapper on every refinement. That is the shifting, re-generating
			// illumination the user saw while zooming -- and it also disagreed with makeGridFromArray,
			// the non-tiled builder, which has always used the full-resolution neighbours.
			// (the node actually sampled -- `si`,`sj` -- so a stand-in vertex wears ITS normal)
			const int il = si > 0 ? si-1 : si, ir = si < nx-1 ? si+1 : si;
			const int jdF = sj > 0 ? sj-1 : sj, juF = sj < ny-1 ? sj+1 : sj;
			float nxv = 0.f, nyv = 0.f, nzv = 1.f;
			if (!holeRim && !std::isnan(zz)) {
				// THE NORMAL OF A NODE BY A HOLE comes from the neighbours it HAS: a central difference where
				// both sides exist, a one-sided one where only one does. Flat (0,0,1) whenever any neighbour
				// was NaN is what lit a pale, unshaded ring around every hole and cloud gap.
				auto slope = [&](float lo, float hi, int dLo, int dHi, double h) -> double {
					if (!std::isnan(lo) && !std::isnan(hi) && dHi + dLo > 0) return (hi - lo) / ((dHi + dLo) * h);
					if (!std::isnan(hi) && dHi > 0) return (hi - zz) / (dHi * h);
					if (!std::isnan(lo) && dLo > 0) return (zz - lo) / (dLo * h);
					return 0.0;
				};
				const double gx = slope(Z(il, sj), Z(ir, sj), si - il, ir - si, dx);   // REAL neighbours only
				const double gy = slope(Z(si, jdF), Z(si, juF), sj - jdF, juF - sj, dy);
				double vx = -gx, vy = -gy, vz = 1.0;
				const double inv = 1.0 / std::sqrt(vx*vx + vy*vy + vz*vz);
				nxv = (float)(vx*inv); nyv = (float)(vy*inv); nzv = (float)(vz*inv);
			}
			else if (!std::isnan(zz)) {
				const float zl = ZL.at(z, il, sj),  zr = ZL.at(z, ir, sj);
				const float zb = ZL.at(z, si, jdF), zt = ZL.at(z, si, juF);
				if (!std::isnan(zl) && !std::isnan(zr) && !std::isnan(zb) && !std::isnan(zt)) {
					const double ddx = (ir - il) * dx, ddy = (juF - jdF) * dy;   // full-res spans too
					const double gx = ddx != 0.0 ? (zr - zl) / ddx : 0.0;
					const double gy = ddy != 0.0 ? (zt - zb) / ddy : 0.0;
					double vx = -gx, vy = -gy, vz = 1.0;
					const double inv = 1.0 / std::sqrt(vx*vx + vy*vy + vz*vz);
					nxv = (float)(vx*inv); nyv = (float)(vy*inv); nzv = (float)(vz*inv);
				}
			}
			const vtkIdType lid = (vtkIdType)jj * tw + ii;
			nrm->SetTypedComponent(lid, 0, nxv);
			nrm->SetTypedComponent(lid, 1, nyv);
			nrm->SetTypedComponent(lid, 2, nzv);
		}
	}

	vtkNew<vtkCellArray> cells;
	if ((double)tw * th < 2.0e9) cells->Use32BitStorage();
	for (int jj = 0; jj < th - 1; ++jj) {
		for (int ii = 0; ii < tw - 1; ++ii) {
			const vtkIdType a = (vtkIdType)jj    * tw + ii;
			const vtkIdType b = (vtkIdType)jj    * tw + ii + 1;
			const vtkIdType c = (vtkIdType)(jj+1)* tw + ii + 1;
			const vtkIdType d = (vtkIdType)(jj+1)* tw + ii;
			// A NaN IS A DATA HOLE — same rule as makeGridFromArray above, same reason (a hole has
			// no geometry, so no light can reach it). The sampled corner nodes are the ones actually
			// meshed at this LOD step, so a coarse tile's hole follows what it draws.
			if (holeRim) {   // tsunami: the hole's RIM is kept, dropped only when ALL FOUR corners are NaN
				const int nanN = (int)std::isnan(ZL.at(z, xs[ii  ], ys[jj  ])) +
				                 (int)std::isnan(ZL.at(z, xs[ii+1], ys[jj  ])) +
				                 (int)std::isnan(ZL.at(z, xs[ii+1], ys[jj+1])) +
				                 (int)std::isnan(ZL.at(z, xs[ii  ], ys[jj+1]));
				if (nanN == 4) continue;
			}
			else {
				// ONLY BETWEEN REAL NODES. Four real corners: the whole cell. Exactly three: the triangle of
				// those three -- it lies wholly between real data, so it covers no NaN node, and it is what
				// keeps a speckled grid's data on screen (with four-or-nothing a daily SST grid showed half of
				// it). Two or fewer: nothing.
				const vtkIdType cq[4] = { a, b, c, d };
				int nNaN = 0, bad = -1;
				for (int k = 0; k < 4; ++k) if (vtxNaN[(size_t)cq[k]]) { ++nNaN; bad = k; }
				if (nNaN == 1) {
					const vtkIdType tri[3] = { cq[(bad + 1) % 4], cq[(bad + 2) % 4], cq[(bad + 3) % 4] };
					cells->InsertNextCell(3, tri);
				}
				if (nNaN != 0) continue;
			}
			const vtkIdType quad[4] = { a, b, c, d };
			cells->InsertNextCell(4, quad);
		}
	}

	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	pd->SetPolys(cells);
	pd->GetPointData()->SetScalars(zval);
	pd->GetPointData()->SetNormals(nrm);
	return pd;
}

// Build a point cloud as vtkPolyData: N vertices (one Verts cell each) coloured by their
// z scalar. A Verts-only polydata renders as points; the rubber-band selector indexes
// these point ids. Mirrors GMTF3D view_points' EMPTY-sided mesh (a pure point cloud).
static vtkSmartPointer<vtkPolyData> makePointCloud(const double *xyz, int npts,
												   double &zmin, double &zmax) {
	vtkNew<vtkPoints>     pts;  pts->SetDataTypeToDouble(); pts->Allocate(npts);
	vtkNew<vtkFloatArray> zval; zval->SetName("z");        zval->Allocate(npts);
	vtkNew<vtkCellArray>  verts;
	zmin = 1e30; zmax = -1e30;
	for (int i = 0; i < npts; ++i) {
		const double x = xyz[3*i], y = xyz[3*i+1], z = xyz[3*i+2];
		const vtkIdType id = pts->InsertNextPoint(x, y, z);
		zval->InsertNextValue(z);
		verts->InsertNextCell(1, &id);
		if (z < zmin) zmin = z;
		if (z > zmax) zmax = z;
	}
	if (zmin > zmax) { zmin = 0.0; zmax = 1.0; }   // all-equal / empty guard
	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	pd->SetVerts(verts);
	pd->GetPointData()->SetScalars(zval);
	return pd;
}

// Build an arbitrary FV mesh (GMTfv solids / polygons, a mesh read off disk) as vtkPolyData: `nv`
// SHARED vertices (xyz triples), `nfaces` polygon cells (corner counts in sides[], flat 0-based
// corner ids in indices[] = sum(sides) entries). Fills zmin/zmax from the vertex z. Mirrors GMTF3D
// fv_to_mesh's shared-vertex packing (sides/indices), but lets VTK tessellate n-gons + compute
// normals (no Julia-side normal pass).
//
// FOUR colourings, in this priority, exactly ONE array ending up active — `fvApplyColorMode`
// (90_c_api.cpp) puts the matching mode on the mapper and is the only place that does:
//   1. `facergb` (nfaces*3, 0..255) -> DIRECT cell-data colours: flat per-face, explicit/categorical
//      (a GMTfv solid's face colours).
//   2. `vertrgb` (nv*3, 0..255)     -> DIRECT point-data colours: smooth per-vertex, which is what a
//      scanned or authored model carries (PLY red/green/blue, glTF COLOR_0, an OBJ's `v x y z r g b`).
//      The z scalar is still ADDED (just not active), so anything reading "z" off the mesh still finds it.
//   3. `facez` (nfaces)             -> per-FACE z SCALAR through the CPT/CTF that ALSO feeds the
//      colorbar, so faceted colours and the bar MATCH.
//   4. none                          -> the per-vertex z scalar, smooth CPT colouring.
static vtkSmartPointer<vtkPolyData> makeFvMesh(const double *xyz, int nv,
											   const int *sides, int nfaces, const int *indices,
											   const unsigned char *facergb, const unsigned char *vertrgb,
											   const double *facez,
											   double &zmin, double &zmax) {
	vtkNew<vtkPoints>     pts;  pts->SetDataTypeToDouble(); pts->SetNumberOfPoints(nv);
	vtkNew<vtkFloatArray> zval; zval->SetName("z"); zval->SetNumberOfComponents(1); zval->SetNumberOfTuples(nv);
	zmin = 1e30; zmax = -1e30;
	for (int i = 0; i < nv; ++i) {
		const double x = xyz[3*i], y = xyz[3*i+1], z = xyz[3*i+2];
		pts->SetPoint(i, x, y, z);
		zval->SetValue(i, (float)z);
		if (z < zmin) zmin = z;
		if (z > zmax) zmax = z;
	}
	if (zmin > zmax) { zmin = 0.0; zmax = 1.0; }   // all-equal / empty guard

	vtkNew<vtkCellArray> cells;
	int off = 0;
	for (int f = 0; f < nfaces; ++f) {
		const int np = sides[f];
		cells->InsertNextCell(np);
		for (int a = 0; a < np; ++a)
			cells->InsertCellPoint(indices[off + a]);
		off += np;
	}

	vtkSmartPointer<vtkPolyData> pd = vtkSmartPointer<vtkPolyData>::New();
	pd->SetPoints(pts);
	pd->SetPolys(cells);
	if (vertrgb && !facergb) {
		// Per-VERTEX colours are the file's own, so they become the ACTIVE point scalars; z stays on
		// the mesh as a plain array (AddArray, not SetScalars) so nothing that looks up "z" loses it.
		vtkNew<vtkUnsignedCharArray> col;
		col->SetName("vertexcolors");
		col->SetNumberOfComponents(3);
		col->SetNumberOfTuples(nv);
		for (int i = 0; i < nv; ++i)
			col->SetTuple3(i, vertrgb[3*i], vertrgb[3*i+1], vertrgb[3*i+2]);
		pd->GetPointData()->AddArray(zval);
		pd->GetPointData()->SetScalars(col);
	}
	else {
		pd->GetPointData()->SetScalars(zval);
	}

	if (facergb) {
		vtkNew<vtkUnsignedCharArray> col;
		col->SetName("facecolors");
		col->SetNumberOfComponents(3);
		col->SetNumberOfTuples(nfaces);
		for (int f = 0; f < nfaces; ++f)
			col->SetTuple3(f, facergb[3*f], facergb[3*f+1], facergb[3*f+2]);
		pd->GetCellData()->SetScalars(col);
	}
	else if (facez) {
		vtkNew<vtkFloatArray> fz;
		fz->SetName("facez");
		fz->SetNumberOfComponents(1);
		fz->SetNumberOfTuples(nfaces);
		for (int f = 0; f < nfaces; ++f)
			fz->SetValue(f, (float)facez[f]);
		pd->GetCellData()->SetScalars(fz);
	}
	return pd;
}

// THE mesh colour mode: `makeFvMesh` has already attached exactly one array, this puts the matching
// mode on the mapper, and it is the ONLY place that does. gmtvtk_view_fv, gmtvtk_promote_fv_h,
// gmtvtk_add_mesh_h and the shading revert (`fvRestoreColorMode`, below) all call it, so no door can
// invent a second spelling of the same five lines (SACRED_LAW.md: same operation, ALWAYS same
// function). It used to be written out twice in 90_c_api.cpp, which is exactly how the per-VERTEX
// mode could have been added to one door and not the others.
//
//   faceRGB : direct per-FACE RGB   -> cell data, no LUT (categorical / a solid's face colours)
//   vertRGB : direct per-VERTEX RGB -> point data, no LUT (a scanned or authored model's own colours)
//   cellZ   : per-FACE z            -> cell data THROUGH the CTF, so the colour bar matches
//   none    : per-VERTEX z          -> point data through the CTF (the grid-like default; untouched)
//
// InterpolateScalarsBeforeMapping is turned OFF for every one of the three: it is a POINT-data LUT
// optimisation that bakes the table into a texture indexed by per-point tcoords, and both kinds of
// direct RGB and cell data have no business going through it — cell scalars have no tcoord at all
// (that was the "grey top row"), and a direct colour must reach the framebuffer as itself.
static void fvApplyColorMode(vtkPolyDataMapper *m, bool faceRGB, bool vertRGB, bool cellZ) {
	if (!m || !(faceRGB || vertRGB || cellZ)) return;
	m->InterpolateScalarsBeforeMappingOff();
	if (faceRGB || cellZ) m->SetScalarModeToUseCellData();
	else                  m->SetScalarModeToUsePointData();
	if (cellZ) {
		m->SetColorModeToMapScalars();                // face-z through the CTF = same as the bar
		// THE GREY-TOP-ROW BUG: faces at the max z sit AT the colormap's upper limit. With clamping
		// off (or via the ISBM texture border) a value at/above the top node maps to grey instead of
		// the top colour -- a grey ring on the torus crest (the grid hid it: only one peak vertex
		// hits the limit). Force the CTF to CLAMP so above-range == top colour, below-range ==
		// bottom colour, NEVER grey.
		if (auto *ctf = vtkColorTransferFunction::SafeDownCast(m->GetLookupTable()))
			ctf->SetClamping(1);
		m->UseLookupTableScalarRangeOn();             // map through the CTF's own [zmin,zmax] range
	}
	else {
		m->SetColorModeToDirectScalars();             // RGB straight from the array
	}
	m->ScalarVisibilityOn();
	m->Modified();
}

// What colouring does this mapper's GEOMETRY carry? Read off the active scalars `makeFvMesh` set, so
// there is no flag to keep in sync with the data — the polydata IS the record.
//
// A 3/4-component UNSIGNED CHAR array is a colour; a 1-component numeric CELL array is a per-face z.
// A grid surface's active point scalars are 1-component float z, which matches nothing here and
// leaves the caller on its ordinary CPT path — which is why this is safe to consult for every actor.
// (A baked hillshade is NOT confused with a vertex colour: the bake is attached as a NAMED field
// array selected with SelectColorArray, never as the active scalars.)
static bool fvMeshColorMode(vtkPolyDataMapper *m, bool &faceRGB, bool &vertRGB, bool &cellZ) {
	faceRGB = vertRGB = cellZ = false;
	if (!m) return false;
	vtkPolyData *pd = vtkPolyData::SafeDownCast(m->GetInput());
	if (!pd) return false;
	auto isRGB = [](vtkDataArray *a) {
		return a && a->GetDataType() == VTK_UNSIGNED_CHAR &&
		       (a->GetNumberOfComponents() == 3 || a->GetNumberOfComponents() == 4);
	};
	vtkDataArray *cs = pd->GetCellData()  ? pd->GetCellData()->GetScalars()  : nullptr;
	vtkDataArray *ps = pd->GetPointData() ? pd->GetPointData()->GetScalars() : nullptr;
	if (isRGB(cs))                                  faceRGB = true;
	else if (isRGB(ps))                             vertRGB = true;
	else if (cs && cs->GetNumberOfComponents() == 1) cellZ  = true;
	return faceRGB || vertRGB || cellZ;
}

// Put back the colouring the geometry says it has. The mesh doors set an explicit mode on their
// mapper and the shading revert used to overwrite it with "point data, through the LUT" — which is
// right for a grid and silently wrong for every mesh: a per-vertex RGB array mapped through a LUT is
// coloured by its MAGNITUDE, so a whole model came out one flat colour off the top of the ramp.
// One function decides, for every actor, so the revert cannot disagree with the door again.
static void fvRestoreColorMode(vtkPolyDataMapper *m) {
	if (!m) return;
	bool f = false, v = false, cz = false;
	if (fvMeshColorMode(m, f, v, cz)) { fvApplyColorMode(m, f, v, cz); return; }
	m->SetScalarModeToUsePointData();         // a grid surface: colour from the active scalars (z)
	m->SetColorModeToMapScalars();            // through the LUT
	m->ScalarVisibilityOn();
}

// "Nice" axis step (Heckbert) — round 1/2/5 ×10^n covering the range.
static double niceNum(double range, bool round) {
	if (range <= 0.0)
		return 1.0;
	double expv = std::floor(std::log10(range));
	double f = range / std::pow(10.0, expv);
	double nf;
	if (round)
		nf = (f < 1.5) ? 1.0 : (f < 3.0) ? 2.0 : (f < 7.0) ? 5.0 : 10.0;
	else
		nf = (f <= 1.0) ? 1.0 : (f <= 2.0) ? 2.0 : (f <= 5.0) ? 5.0 : 10.0;
	return nf * std::pow(10.0, expv);
}

// Same tick geometry as placeTickBillboards below (kept in lockstep on purpose — same spacing via
// niceNum, same outward-direction math), but NO number billboards: just the outward tick segments,
// appended to tpts/tlines. Used to complete a flat-2-D map's frame on the far (un-annotated) edge
// once the near edge already got the real, numbered ticks — SACRED_LAW.md: every mapping display
// needs axes on all 4 sides, annotations belong on the near (south/west) pair only.
static void placeTickMarksOnly(double v0, double v1, double d0, double d1,
		int axis, double fixedA, double fixedB, const double ctr[3],
		vtkPoints *tpts, vtkCellArray *tlines, double tickLen, double step = 0, double phase = 0) {
	const double vspan = v1 - v0;
	if (std::abs(vspan) <= 1e-12 || std::abs(d1 - d0) <= 1e-12 || !tpts || !tlines) return;
	if (step <= 0 || std::abs(vspan) / step > 5000)        // auto, or a stride too fine to draw
		step = niceNum(niceNum(std::abs(vspan), false) / 4.0, true);
	const double lo = std::min(v0, v1), hi = std::max(v0, v1);
	const double eps = 1e-9 * std::abs(vspan);
	for (double v = std::ceil((lo - phase) / step) * step + phase; v <= hi + eps; v += step) {
		if (v < lo - eps) continue;
		const double frac = (v - v0) / vspan;
		const double dpos = d0 + frac * (d1 - d0);
		double p[3];
		if      (axis == 0) { p[0] = dpos;   p[1] = fixedA; p[2] = fixedB; }
		else if (axis == 1) { p[0] = fixedA; p[1] = dpos;   p[2] = fixedB; }
		else                { p[0] = fixedA; p[1] = fixedB; p[2] = dpos;   }
		double wo[3] = { p[0]-ctr[0], p[1]-ctr[1], p[2]-ctr[2] };
		wo[axis] = 0.0;
		double wl = std::sqrt(wo[0]*wo[0] + wo[1]*wo[1] + wo[2]*wo[2]);
		if (wl > 1e-9) { wo[0]/=wl; wo[1]/=wl; wo[2]/=wl; }
		else { wo[0] = (axis==0?0.0:-1.0); wo[1] = (axis==1?0.0:-1.0); wo[2] = 0.0; }
		const double q[3] = { p[0]+wo[0]*tickLen, p[1]+wo[1]*tickLen, p[2]+wo[2]*tickLen };
		vtkIdType ia = tpts->InsertNextPoint(p);
		vtkIdType ib = tpts->InsertNextPoint(q);
		tlines->InsertNextCell(2); tlines->InsertCellPoint(ia); tlines->InsertCellPoint(ib);
	}
}

// Lay one axis' value labels along the chosen edge as horizontal screen-facing billboards, with
// ONE clean tickmark per label (appended to tpts/tlines). The tick points OUTWARD in world space
// (perpendicular to the axis, away from the cube centre) — a SINGLE mark, never the cube's
// two-faces double. The label is then pushed in screen space PAST the tick's end so it never sits
// on the axis or the tick. Values are TRUE (v0..v1); positions follow the DRAWN coords (d0..d1).
// Actors pooled + reused. axis: 0=x varies, 1=y varies, 2=z varies; other two coords pinned to
// the edge (fixedA, fixedB). tickLen is the tick length in world units.
// step <= 0 = auto (~5 ticks). `start` = first pool slot to use (a second edge of the same axis
// continues after the first); returns the slots used. Slots past the return are hidden.
static size_t placeTickBillboards(Scene *s,
		std::vector<vtkSmartPointer<vtkBillboardTextActor3D>> &pool,
		double v0, double v1, double d0, double d1,
		int axis, double fixedA, double fixedB, const double ctr[3],
		vtkPoints *tpts, vtkCellArray *tlines, double tickLen,
		double step = 0, double phase = 0, size_t start = 0) {
	size_t used = start;
	const double vspan = v1 - v0;
	if (std::abs(vspan) > 1e-12 && std::abs(d1 - d0) > 1e-12) {
		if (step <= 0 || std::abs(vspan) / step > 2000)    // auto (~5 ticks), or too fine to label
			step = niceNum(niceNum(std::abs(vspan), false) / 4.0, true);
		const double lo = std::min(v0, v1), hi = std::max(v0, v1);
		const double eps = 1e-9 * std::abs(vspan);
		for (double v = std::ceil((lo - phase) / step) * step + phase; v <= hi + eps; v += step) {
			if (v < lo - eps) continue;
			const double frac = (v - v0) / vspan;
			const double dpos = d0 + frac * (d1 - d0);
			double p[3];
			if      (axis == 0) { p[0] = dpos;   p[1] = fixedA; p[2] = fixedB; }
			else if (axis == 1) { p[0] = fixedA; p[1] = dpos;   p[2] = fixedB; }
			else                { p[0] = fixedA; p[1] = fixedB; p[2] = dpos;   }

			// World outward = (edge - centre) with the along-axis part removed -> perpendicular to
			// the axis, pointing away from the cube. ONE direction -> ONE tick (no double).
			double wo[3] = { p[0]-ctr[0], p[1]-ctr[1], p[2]-ctr[2] };
			wo[axis] = 0.0;
			double wl = std::sqrt(wo[0]*wo[0] + wo[1]*wo[1] + wo[2]*wo[2]);
			if (wl > 1e-9) { wo[0]/=wl; wo[1]/=wl; wo[2]/=wl; }
			else { wo[0] = (axis==0?0.0:-1.0); wo[1] = (axis==1?0.0:-1.0); wo[2] = 0.0; }
			const double q[3] = { p[0]+wo[0]*tickLen, p[1]+wo[1]*tickLen, p[2]+wo[2]*tickLen };
			if (tpts && tlines) {                 // emit the single outward tick segment
				vtkIdType ia = tpts->InsertNextPoint(p);
				vtkIdType ib = tpts->InsertNextPoint(q);
				tlines->InsertNextCell(2); tlines->InsertCellPoint(ia); tlines->InsertCellPoint(ib);
			}

			if (used >= pool.size()) {            // grow the pool on demand
				vtkSmartPointer<vtkBillboardTextActor3D> nt = vtkSmartPointer<vtkBillboardTextActor3D>::New();
				vtkTextProperty *tp = nt->GetTextProperty();
				tp->SetColor(1.0, 1.0, 1.0);
				tp->SetFontFamilyToArial();          // SAME font + size on X/Y/Z (all billboards)
				tp->BoldOff(); tp->ItalicOff(); tp->ShadowOff();
				tp->SetFontSize(10);
				tp->SetJustificationToCentered();
				tp->SetVerticalJustificationToCentered();
				nt->ForceOpaqueOn();                 // never sorted/faded as translucent
				nt->PickableOff();
				// Live in the overlay layer, NOT s->ren: its headlight keeps the camera-facing
				// text equally bright at every view angle, and its own depth buffer stops the
				// surface from occluding the labels.
				(s->axesRen ? s->axesRen : s->ren)->AddViewProp(nt);
				pool.push_back(nt);
			}
			vtkBillboardTextActor3D *t = pool[used];
			char buf[64]; std::snprintf(buf, sizeof(buf), "%g", std::abs(v) < eps ? 0.0 : v);
			t->SetInput(buf);
			t->SetPosition(p[0], p[1], p[2]);
			// Offset the label in SCREEN space along the tick direction, PAST the tick's end:
			// project the edge point p and the tick end q, then push by |q-p|_screen + a gap.
			double sp[2], sq[2];
			s->ren->SetWorldPoint(p[0], p[1], p[2], 1.0); s->ren->WorldToDisplay();
			{ double *dd = s->ren->GetDisplayPoint(); sp[0] = dd[0]; sp[1] = dd[1]; }
			s->ren->SetWorldPoint(q[0], q[1], q[2], 1.0); s->ren->WorldToDisplay();
			{ double *dd = s->ren->GetDisplayPoint(); sq[0] = dd[0]; sq[1] = dd[1]; }
			double ox = sq[0]-sp[0], oy = sq[1]-sp[1];
			double tl = std::sqrt(ox*ox + oy*oy);
			if (tl > 1e-6) { ox /= tl; oy /= tl; } else { ox = 0; oy = -1; }
			const int off = int(tl) + 16;          // sit just past the tick end (+16 px gap)
			t->SetDisplayOffset(int(ox * off), int(oy * off));
			// Anchor the text's INNER edge at the offset point and let it grow OUTWARD only, so a
			// long label never spills back inside the cube. The outward screen dir (ox,oy) chooses
			// the justification: e.g. outward up-right -> anchor bottom-left -> text extends up-right.
			vtkTextProperty *jp = t->GetTextProperty();
			if      (ox >  0.30) jp->SetJustificationToLeft();
			else if (ox < -0.30) jp->SetJustificationToRight();
			else                 jp->SetJustificationToCentered();
			if      (oy >  0.30) jp->SetVerticalJustificationToBottom();
			else if (oy < -0.30) jp->SetVerticalJustificationToTop();
			else                 jp->SetVerticalJustificationToCentered();
			t->SetVisibility(1);
			++used;
		}
	}
	for (size_t i = used; i < pool.size(); ++i) pool[i]->SetVisibility(0);   // hide unused
	return used;
}

// Grid lines of one axis across the flat map: one segment per grid value, spanning the other axis
// (oLo..oHi) at height z. Same value walk as the ticks (step <= 0 = auto).
static void placeGridLines(double v0, double v1, double d0, double d1, int axis,
		double oLo, double oHi, double z, double step, double phase,
		vtkPoints *pts, vtkCellArray *lines) {
	const double vspan = v1 - v0;
	if (std::abs(vspan) <= 1e-12 || std::abs(d1 - d0) <= 1e-12 || !pts || !lines) return;
	if (step <= 0 || std::abs(vspan) / step > 5000)
		step = niceNum(niceNum(std::abs(vspan), false) / 4.0, true);
	const double lo = std::min(v0, v1), hi = std::max(v0, v1);
	const double eps = 1e-9 * std::abs(vspan);
	for (double v = std::ceil((lo - phase) / step) * step + phase; v <= hi + eps; v += step) {
		if (v < lo - eps) continue;
		const double dpos = d0 + (v - v0) / vspan * (d1 - d0);
		vtkIdType ia, ib;
		if (axis == 0) { ia = pts->InsertNextPoint(dpos, oLo, z); ib = pts->InsertNextPoint(dpos, oHi, z); }
		else           { ia = pts->InsertNextPoint(oLo, dpos, z); ib = pts->InsertNextPoint(oHi, dpos, z); }
		lines->InsertNextCell(2); lines->InsertCellPoint(ia); lines->InsertCellPoint(ib);
	}
}

// Place one axis NAME title billboard at the midpoint of the axis' camera-near edge, pushed
// OUTWARD in screen space past the number labels so it never overlaps them or the cube. Same
// overlay-billboard mechanism as the tick numbers (cube-native titles don't render in this setup).
static void placeAxisTitle(Scene *s, vtkBillboardTextActor3D *t, int axis,
						   double dmid, double fixedA, double fixedB,
						   const double ctr[3], double tickLen) {
	if (!t) return;
	double p[3];
	if      (axis == 0) { p[0] = dmid;   p[1] = fixedA; p[2] = fixedB; }
	else if (axis == 1) { p[0] = fixedA; p[1] = dmid;   p[2] = fixedB; }
	else                { p[0] = fixedA; p[1] = fixedB; p[2] = dmid;   }
	double wo[3] = { p[0]-ctr[0], p[1]-ctr[1], p[2]-ctr[2] };
	wo[axis] = 0.0;
	double wl = std::sqrt(wo[0]*wo[0] + wo[1]*wo[1] + wo[2]*wo[2]);
	if (wl > 1e-9) { wo[0]/=wl; wo[1]/=wl; wo[2]/=wl; }
	else { wo[0] = (axis==0?0.0:-1.0); wo[1] = (axis==1?0.0:-1.0); wo[2] = 0.0; }
	const double q[3] = { p[0]+wo[0]*tickLen, p[1]+wo[1]*tickLen, p[2]+wo[2]*tickLen };
	t->SetPosition(p[0], p[1], p[2]);
	double sp[2], sq[2];
	s->ren->SetWorldPoint(p[0], p[1], p[2], 1.0); s->ren->WorldToDisplay();
	{ double *dd = s->ren->GetDisplayPoint(); sp[0] = dd[0]; sp[1] = dd[1]; }
	s->ren->SetWorldPoint(q[0], q[1], q[2], 1.0); s->ren->WorldToDisplay();
	{ double *dd = s->ren->GetDisplayPoint(); sq[0] = dd[0]; sq[1] = dd[1]; }
	double ox = sq[0]-sp[0], oy = sq[1]-sp[1];
	double tl = std::sqrt(ox*ox + oy*oy);
	if (tl > 1e-6) { ox /= tl; oy /= tl; } else { ox = 0; oy = -1; }
	const int off = int(tl) + 96;          // sit WELL past the number labels (they use +16)
	t->SetDisplayOffset(int(ox * off), int(oy * off));
	// Anchor so the title grows OUTWARD only (never back over the numbers), same as the numbers.
	vtkTextProperty *jp = t->GetTextProperty();
	if      (ox >  0.30) jp->SetJustificationToLeft();
	else if (ox < -0.30) jp->SetJustificationToRight();
	else                 jp->SetJustificationToCentered();
	if      (oy >  0.30) jp->SetVerticalJustificationToBottom();
	else if (oy < -0.30) jp->SetVerticalJustificationToTop();
	else                 jp->SetVerticalJustificationToCentered();
	t->SetVisibility(1);
}

// Z tick labels are horizontal screen-facing billboards (perpendicular to Z) on the camera-nearest
// vertical edge; X/Y tick numbers are billboards on the nearer floor edges. Axis NAME titles are
// also billboards (placeAxisTitle). All recomputed every render as the near edges change with view.
// 3-D cube: overwrite the (VE-scaled) Z bounds with the whole cube's pinned z-range so the axis box
// is identical on every layer. No-op unless THIS SET carries the pin — every axes set is asked, base
// or extra alike, because a cube mounted as an extra layer is the same thing as one mounted as the
// base and gets the same treatment. Scales the stored (unscaled) data range by the current zfac*ve,
// matching surfGetBounds' scaled space.
// THE DRAWN Z SCALE OF ONE AXES SET: the map's normaliser times the exaggeration of the layer that
// OWNS this set -- never the active layer's. The ONE place a set's Z becomes world height, so a
// raster's cube box, its Z tick billboards and the camera fit onto it all read the SAME number, and a
// raster standing at a different VE gets a different one.
// NO FLAT-2-D EXCEPTION. One was written here on the assumption that flat-2-D squashes the window's Z
// to zero — it does not (it is a top-down orthographic CAMERA; the relief and its VE stay exactly as
// in 3-D, see sceneSetViewMode). All the exception did was hand every set the BASE layer's scale in
// the mode a window OPENS in, so a dropped grid's box ignored its own VE until the view was tilted —
// caught by the runtime proof, not by reading the code.
static inline double axesZScale(Scene *s, const AxesSet &A) {
	if (!s) return 1.0;
	return layerZScale(s, A.owner);   // ITS OWN layer's mapping and ITS OWN ve
}

static inline void pinAxesZ(Scene *s, const AxesSet &A, double b[6]) {
	if (!A.zLock) return;
	const double zs = axesZScale(s, A);
	b[4] = A.zLo * zs;
	b[5] = A.zHi * zs;
}

// Put the axes CUBE's box on `bIn`. ONE function for it: applyVE calls it when the geometry/VE
// changed, rebuildAxisLabels calls it every render — so when the ACTIVE grid changes (a derived
// variable in different units becomes the visible one) the box re-fits on its own, with no call
// site to hunt down. Takes a COPY: the degenerate-Z guard (a zero range makes vtkCubeAxesActor
// compute a NaN label count and abort the render) must not leak back into the caller's bounds,
// which drive the flat-map Z-hide test. Only touches the actor when the box actually moved —
// SetBounds always Modified()s, and this runs inside the render's StartEvent.
static inline void axesSetBounds(Scene *s, AxesSet &A, const double bIn[6]) {
	if (!A.cube) return;
	double b[6];
	for (int i = 0; i < 6; ++i) b[i] = bIn[i];
	if (b[5] <= b[4]) b[5] = b[4] + 1.0;         // flat-Z (flat-2D collapses VE to 0) — unchanged rule
	// X or Y degenerate too: any flat SHEET standing on edge has one (a plane of quads at constant x,
	// a single-row grid). vtkAxisActor turns a zero span into an invalid tick count ("Number of labels
	// -2147483647"), so give that axis a span proportionate to the ones that do have extent. Guarded
	// HERE, at the one axes-cube box setter every caller goes through (applyVE, rebuildAxisLabels,
	// gmtvtk_reframe_h), so it holds for every data source at once — SACRED_LAW.md's own lesson: fix
	// the shared source a bounds value has many consumers of, never each call site.
	for (int k = 0; k < 4; k += 2) {
		if (b[k + 1] > b[k]) continue;
		double pad = 0.0;
		for (int j = 0; j < 6; j += 2) pad = std::max(pad, b[j + 1] - b[j]);
		pad = (pad > 0.0) ? pad * 0.5 : 1.0;
		b[k] -= pad; b[k + 1] += pad;
	}
	double cur[6]; A.cube->GetBounds(cur);
	for (int i = 0; i < 6; ++i)
		if (std::abs(cur[i] - b[i]) > 1e-9 * (1.0 + std::abs(b[i]))) { A.cube->SetBounds(b); return; }
}

// ===================== per-raster axes: the ONE set of primitives ============
// SACRED_LAW.md Raster-own-axes law. Every raster's axes go through THESE and only these, so a set
// can only ever be built, framed, boxed, labelled or torn down as a WHOLE, by its OWN owner.

// A set's drawn (xfac / zfac*ve scaled) box, from ITS OWN true-data frame. The ONE place a set's
// data limits become world coordinates — the cube box, the tick billboards and the camera fit all
// read it, so they can never disagree about where a raster's axes are.
static inline void axesScaledBox(Scene *s, const AxesSet &A, double b[6]) {
	const double zs = axesZScale(s, A);      // THIS set's own layer's, never the active layer's
	b[0] = A.x0 * s->xfac; b[1] = A.x1 * s->xfac;
	b[2] = A.y0;           b[3] = A.y1;
	b[4] = A.z0 * zs;      b[5] = A.z1 * zs;
}

// The pinned view frame (sceneReframeSet), read NOW: the owning raster's own axes frame, which is kept
// in data units, at that layer's CURRENT scale. The pin used to be only a snapshot taken at the VE of
// the moment, so every later VE change left it describing a box the geometry no longer occupies, and
// every camera placement framed that ghost -- a 1000 km model at VE 0.05 got its parallel camera
// parked twenty times too far out, where the SSAO pass quantised every flat surface into stripes.
// false = no live owner (raw numbers were pinned, or the owning layer is gone): use the snapshot.
static bool viewBoundsFromOwner(Scene *s, double b[6]) {
	if (!s || !s->viewBoundsLive) return false;
	const AxesSet *A = nullptr;
	if (s->viewBoundsOwner == kAxesOwnerBase) A = &s->baseAxes;
	else
		for (auto &ex : s->extras) if (ex.tag == s->viewBoundsOwner) { A = &ex.ax; break; }
	if (!A) return false;
	axesScaledBox(s, *A, b);
	if (b[5] <= b[4]) b[5] = b[4] + 1.0;       // degenerate-Z guard, the same one sceneReframeSet applies
	return true;
}

// Point a set at ITS OWN raster's limits. THE only way a frame is ever set: a caller names the set
// it owns and hands it that raster's own numbers — there is no call that can re-frame "the window",
// so no handle can move another's axes.
static inline void axesSetFrame(AxesSet &A, double x0, double x1, double y0, double y1,
                                double z0, double z1, int geog) {
	A.x0 = x0; A.x1 = x1; A.y0 = y0; A.y1 = y1; A.z0 = z0; A.z1 = z1; A.geog = geog;
}

// Build a raster's axes: its own cube, its own tickmark actor, its own two axis-NAME billboards.
// ONE builder for every raster in the window — the base surface and every dropped/derived grid,
// image or mesh all get an IDENTICAL, independent set (SACRED_LAW.md: same operation, same
// function; never a second axes-construction path for "extras"). Idempotent: a set already built
// is left alone. `addToRen` false = an empty launcher, which must not flash an axis box before it
// holds data; the set is completed and shown by axesShow once the raster arrives.
static void axesBuild(Scene *s, AxesSet &A, bool addToRen) {
	if (A.built || !s || !s->ren) return;
	A.cube = vtkSmartPointer<vtkCubeAxesActor>::New();
	A.cube->SetCamera(s->ren->GetActiveCamera());
	double b[6]; axesScaledBox(s, A, b);
	if (b[5] - b[4] <= 0.0) b[5] = b[4] + 1.0;      // zero Z extent (bare image / flat) -> avoid
	                                                 // vtkAxisActor 0/0 label-count crash
	A.cube->SetBounds(b);
	A.cube->SetXAxisRange(A.x0, A.x1);               // TRUE labels despite the actor scale
	A.cube->SetYAxisRange(A.y0, A.y1);
	A.cube->SetZAxisRange(A.z0, A.z1);
	A.cube->GetTitleTextProperty(0)->SetColor(0.9, 0.9, 0.9);
	A.cube->GetLabelTextProperty(0)->SetColor(0.8, 0.8, 0.8);
	A.cube->GetXAxesLinesProperty()->SetColor(0.7, 0.7, 0.7);
	// Geographic data -> lon/lat axis names; cartesian -> X/Y. Z always unnamed. Drawn as overlay
	// billboards (placeAxisTitle), NOT cube-native titles (those don't render in this StaticTriad
	// setup with native labels off). Clear the cube titles so nothing competes.
	A.cube->SetXTitle(" "); A.cube->SetYTitle(" "); A.cube->SetZTitle(" ");  // single space, NOT "" — empty makes vtkVectorText error "Text is not set!" every render
	A.name[0] = A.geog ? "" : "X";            // geographic: NO name (the degree annotations say it)
	A.name[1] = A.geog ? "" : "Y";                // X/Y names only — Z gets NO name title
	for (int i = 0; i < 2; ++i) {
		auto t = vtkSmartPointer<vtkBillboardTextActor3D>::New();
		vtkTextProperty *tp = t->GetTextProperty();
		tp->SetColor(1.0, 1.0, 1.0);
		tp->SetFontFamilyToArial(); tp->BoldOn(); tp->ItalicOff(); tp->ShadowOff();
		tp->SetFontSize(13);                         // a touch larger + bold so the name reads as a title
		tp->SetJustificationToCentered();
		tp->SetVerticalJustificationToCentered();
		t->SetInput(A.name[i].empty() ? " " : A.name[i].c_str());
		t->ForceOpaqueOn();
		t->PickableOff();
		t->SetVisibility(0);                         // rebuildAxesFor positions + shows it
		(s->axesRen ? s->axesRen : s->ren)->AddViewProp(t);   // overlay layer: even brightness, never occluded
		A.title[i] = t;
	}
	A.cube->DrawXGridlinesOn(); A.cube->DrawYGridlinesOn(); A.cube->DrawZGridlinesOn();
	A.cube->SetGridLineLocation(vtkCubeAxesActor::VTK_GRID_LINES_FURTHEST);
	// StaticTriad pins X,Y to the zmin FLOOR (coplanar) — Y/X labels are ALWAYS on the bottom
	// edge, never lifting to a top edge — with native 3-D text (parallel/orthogonal to the axis,
	// reorienting with the view). Mirrors the user's f3d_ext_cube_axes.cxx (his HARD RULE). Z's
	// OWN labels run along the axis -> OFF; Z values are drawn as horizontal billboards (ALWAYS
	// perpendicular to Z) by rebuildAxesFor().
	A.cube->SetFlyModeToStaticTriad();
	A.cube->SetTickLocationToOutside();
	A.cube->SetScreenSize(13.0);
	A.cube->SetZAxisVisibility(1);                   // draw the Z axis LINE (+ gridlines) like X/Y
	// Native value labels AND native ticks OFF on ALL THREE axes. rebuildAxesFor draws the values as
	// identical freetype billboards AND draws our own SINGLE outward tickmark per label (A.ticks) —
	// the cube's native ticks were doubled across the two faces sharing each edge. Only the cube's
	// axis LINES + gridlines remain.
	A.cube->SetXAxisLabelVisibility(0);
	A.cube->SetYAxisLabelVisibility(0);
	A.cube->SetZAxisLabelVisibility(0);
	A.cube->SetXAxisTickVisibility(0);
	A.cube->SetYAxisTickVisibility(0);
	A.cube->SetZAxisTickVisibility(0);
	// MAJOR ticks only on every axis. Minor ticks defaulted ON and made a dense two-directional
	// comb on Z (its range is thousands, so minor=majorDelta/5 packed ~30 marks; X/Y ranges are
	// small so theirs stayed sparse) -> Z now ticks like X/Y.
	A.cube->XAxisMinorTickVisibilityOff();
	A.cube->YAxisMinorTickVisibilityOff();
	A.cube->ZAxisMinorTickVisibilityOff();
	for (int i = 0; i < 3; ++i) {                    // white, ARIAL, non-bold -> X/Y/Z share ONE font
		vtkTextProperty *tp = A.cube->GetTitleTextProperty(i);
		tp->SetColor(1.0, 1.0, 1.0); tp->SetFontFamilyToArial(); tp->BoldOff(); tp->ItalicOff(); tp->ShadowOff();
		vtkTextProperty *lp = A.cube->GetLabelTextProperty(i);
		lp->SetColor(1.0, 1.0, 1.0); lp->SetFontFamilyToArial(); lp->BoldOff(); lp->ItalicOff(); lp->ShadowOff();
	}
	// Our own SINGLE outward tickmarks (rebuilt every render by rebuildAxesFor). Unlit grey lines,
	// like the cube's axis lines; the cube's native (doubled) ticks are off.
	A.tickPD = vtkSmartPointer<vtkPolyData>::New();
	vtkNew<vtkPolyDataMapper> tm; tm->SetInputData(A.tickPD);
	A.ticks = vtkSmartPointer<vtkActor>::New();
	A.ticks->SetMapper(tm);
	A.ticks->GetProperty()->SetColor(0.85, 0.85, 0.85);
	A.ticks->GetProperty()->LightingOff();
	A.ticks->GetProperty()->SetLineWidth(1.0);
	A.ticks->PickableOff();
	if (addToRen) { s->ren->AddActor(A.cube); s->ren->AddActor(A.ticks); }
	A.built = addToRen;      // not yet in the renderer -> not finished; axesShow completes it
}

// Put a built-but-not-yet-added set on screen (the empty-launcher promote path). Separate from
// axesBuild only so a blank window can hold a set that draws nothing until its raster arrives.
static inline void axesShow(Scene *s, AxesSet &A) {
	if (!s || !s->ren || !A.cube || A.built) return;
	s->ren->AddActor(A.cube);
	if (A.ticks) s->ren->AddActor(A.ticks);
	A.built = true;
}

// Tear a raster's axes down WITH the raster. Removing an object must take its axes with it — the
// set is the handle's property, so nothing of it may outlive the handle (SACRED_LAW.md "removal
// undoes what add did"; the user's own repro was a deleted crop leaving behind an axes box no row
// could ever clear again).
static void axesDestroy(Scene *s, AxesSet &A) {
	if (!s) return;
	vtkRenderer *ov = (s->axesRen ? s->axesRen.Get() : s->ren.Get());
	if (s->ren) {
		if (A.cube)  s->ren->RemoveActor(A.cube);
		if (A.ticks) s->ren->RemoveActor(A.ticks);
	}
	if (ov) { if (A.grid) ov->RemoveActor(A.grid); if (A.frame) ov->RemoveActor(A.frame); }
	A.frame = A.grid = nullptr; A.framePD = A.gridPD = nullptr;
	if (ov) {
		for (auto &t : A.title) if (t) ov->RemoveViewProp(t);
		for (auto &l : A.xlab)  if (l) ov->RemoveViewProp(l);
		for (auto &l : A.ylab)  if (l) ov->RemoveViewProp(l);
		for (auto &l : A.zlab)  if (l) ov->RemoveViewProp(l);
	}
	A.title[0] = A.title[1] = nullptr;
	A.xlab.clear(); A.ylab.clear(); A.zlab.clear();
	A.cube = nullptr; A.ticks = nullptr; A.tickPD = nullptr;
	A.built = false;
}

// Hide every renderable piece of a set in one go — used when the owning handle is unchecked, or the
// set's own "Axes" row is. A set is all-or-nothing: box, ticks, numbers and titles share the owner's
// fate, so a hidden raster can never leave stray axis text on screen.
static inline void axesHideAll(AxesSet &A) {
	if (A.cube)  A.cube->SetVisibility(0);
	if (A.ticks) A.ticks->SetVisibility(0);
	if (A.frame) A.frame->SetVisibility(0);
	if (A.grid)  A.grid->SetVisibility(0);
	for (auto &l : A.xlab)  if (l) l->SetVisibility(0);
	for (auto &l : A.ylab)  if (l) l->SetVisibility(0);
	for (auto &l : A.zlab)  if (l) l->SetVisibility(0);
	for (auto &t : A.title) if (t) t->SetVisibility(0);
}

// Current visible world region (W/E/S/N in TRUE data coords) = the part of the map on screen at the
// CURRENT camera/zoom: project the 4 viewport corners onto the z=0 plane (the flat map), undo the X
// aspect scale (xfac), take the bbox, clamp to the data frame. The ONE source of "what's on screen
// right now" — buildAndShow's own `visibleRegion` lambda (70_window.cpp, used by every Geography/
// Seismology leaf) is a one-line forwarder to this; the Link tool's cross-window camera sync
// (57_swipe.cpp) reads the SAME thing off the SOURCE window before pointing the partner at it. false
// if there is no renderer/window yet (an empty launcher with no camera set up).
static bool sceneVisibleRegion(Scene *s, double &W, double &E, double &S, double &N) {
	if (!s || !s->ren || !s->widget || !s->widget->renderWindow()) return false;
	const int *sz = s->widget->renderWindow()->GetSize();
	const double w = sz[0], h = sz[1];
	const double gx = (s->xfac != 0.0) ? s->xfac : 1.0;
	// GLOBE: "the flat map plane" does not exist — the ray has to be intersected with the SPHERE, and
	// the answer read back through the scene's own inverse. Four corners are not enough there either:
	// a hemisphere's extreme longitudes are reached at the LIMB, not at the viewport corners, and a
	// corner that misses the globe altogether (zoomed out, sky in the corner) contributes nothing. So
	// the viewport is sampled on a coarse grid and every ray that HITS is folded in. The longitudes
	// are unwrapped against the first hit so a view straddling the date line reports (e.g.) 170..190
	// rather than the whole world.
	if (s->globe) {
		const int NS = 12;
		double lon0 = 0.0;  bool first = true;
		for (int iy = 0; iy <= NS; ++iy) {
			for (int ix = 0; ix <= NS; ++ix) {
				double nr[4], fr[4];
				const double dx = w * ix / NS, dy = h * iy / NS;
				s->ren->SetDisplayPoint(dx, dy, 0.0); s->ren->DisplayToWorld();
				for (int i = 0; i < 4; ++i) nr[i] = s->ren->GetWorldPoint()[i];
				s->ren->SetDisplayPoint(dx, dy, 1.0); s->ren->DisplayToWorld();
				for (int i = 0; i < 4; ++i) fr[i] = s->ren->GetWorldPoint()[i];
				if (nr[3] != 0.0) { nr[0] /= nr[3]; nr[1] /= nr[3]; nr[2] /= nr[3]; }
				if (fr[3] != 0.0) { fr[0] /= fr[3]; fr[1] /= fr[3]; fr[2] /= fr[3]; }
				const double d[3] = { fr[0]-nr[0], fr[1]-nr[1], fr[2]-nr[2] };
				// Nearest hit with the body's zero level — the sphere, or the cube's box. One
				// function for both (sceneBodyRayHit), so the mode cannot grow a second ray test.
				double t = 0.0;
				if (!sceneBodyRayHit(s, nr, d, t)) continue;
				const double P[3] = { nr[0] + t*d[0], nr[1] + t*d[1], nr[2] + t*d[2] };
				double lon, lat, zz;
				if (!sceneWorldToGeo(s, P, lon, lat, zz)) continue;
				if (first) { lon0 = lon; W = E = lon; S = N = lat; first = false; continue; }
				while (lon - lon0 >  180.0) lon -= 360.0;      // unwrap against the first hit
				while (lon - lon0 < -180.0) lon += 360.0;
				W = std::min(W, lon); E = std::max(E, lon);
				S = std::min(S, lat); N = std::max(N, lat);
			}
		}
		if (first) return false;                              // nothing on screen but sky
		// The unwrap above can leave the pair anywhere on the real line (a view over the date line
		// comes out as 279..438). Slide the whole window back so its CENTRE is a legal longitude —
		// every caller of this feeds a query box to GMT or a web service, and 438 is not a longitude.
		while (0.5 * (W + E) >=  180.0) { W -= 360.0; E -= 360.0; }
		while (0.5 * (W + E) <  -180.0) { W += 360.0; E += 360.0; }
		S = std::max(S, -90.0);  N = std::min(N, 90.0);
		return (E > W && N > S);
	}
	const double corners[4][2] = { {0,0}, {w,0}, {0,h}, {w,h} };
	bool any = false;
	for (const auto &c : corners) {
		double nr[4], fr[4];
		s->ren->SetDisplayPoint(c[0], c[1], 0.0); s->ren->DisplayToWorld();
		for (int i = 0; i < 4; ++i) nr[i] = s->ren->GetWorldPoint()[i];
		s->ren->SetDisplayPoint(c[0], c[1], 1.0); s->ren->DisplayToWorld();
		for (int i = 0; i < 4; ++i) fr[i] = s->ren->GetWorldPoint()[i];
		if (nr[3] != 0.0) { nr[0] /= nr[3]; nr[1] /= nr[3]; nr[2] /= nr[3]; }
		if (fr[3] != 0.0) { fr[0] /= fr[3]; fr[1] /= fr[3]; fr[2] /= fr[3]; }
		const double dirz = fr[2] - nr[2];
		if (dirz == 0.0) continue;                          // ray parallel to the map plane
		const double t0 = -nr[2] / dirz;
		const double tx = (nr[0] + t0 * (fr[0] - nr[0])) / gx;
		const double ty =  nr[1] + t0 * (fr[1] - nr[1]);
		if (!any) { W = E = tx; S = N = ty; any = true; }
		else { W = std::min(W, tx); E = std::max(E, tx); S = std::min(S, ty); N = std::max(N, ty); }
	}
	if (!any) return false;
	// WHAT IS ON SCREEN — the viewport, NOT the data frame. This used to be clamped to the displayed
	// raster's own bounds (surfGetBounds), which made "the visible region" a lie the moment the user
	// zoomed OUT: the map is a small rectangle in the middle of a much larger view, and every caller
	// that asks a web service for "the region I am looking at" (Seismicity, the Geography datasets,
	// Earth Tides) got the grid's extent back instead. Events / coastlines / tide points in the area
	// actually on screen but outside the grid were then never even requested — they cannot show,
	// and no amount of zooming out brings them in. A vector overlay landing outside the raster is
	// fine and needs no framing decision (SACRED_LAW.md vector-import law: overlays never reframe).
	// The only clamp left is to what a GEOGRAPHIC region can legally be: a viewport can extend past
	// the poles or wrap several turns of longitude, and no query box may.
	// A LONGITUDE SPAN IS AT MOST ONE TURN. Zoomed out, the viewport corners map to lon far outside
	// the world (the map is a small rectangle in the middle of it), and clamping each end separately
	// to ±360 still hands out a box up to 720 degrees wide. Every consumer of this feeds it to GMT as
	// a -R: `coast` answers "Map region exceeds 360 degrees" + "General map projection error" and the
	// module fails outright (GMT error 74) — the user's "Geography FAILED … GMT error number = 74",
	// i.e. no coastline at all, purely because the view was zoomed out. More than a turn on screen
	// means the whole world is on screen, so that is what is asked for; a legal span is only slid
	// back so its centre is a real longitude.
	// …ALL OF WHICH IS ABOUT DEGREES. A projected window (a LIDAR2011 mosaic in PT-TM06 metres, a UTM
	// grid) or a cartesian one hands out its own units here, and clamping those to ±90 / one turn of
	// 360 crushed the region to a sliver at the origin. The lon/lat a geographic query needs is made
	// from this answer by sceneToLonLat (30_app.cpp), never by pretending metres are degrees.
	if (!activeGridGeog(s)) return (E > W && N > S);
	S = std::max(S, -90.0);  N = std::min(N, 90.0);
	if (E - W >= 360.0) { W = -180.0;  E = 180.0; }
	else {
		while (0.5 * (W + E) >=  180.0) { W -= 360.0;  E -= 360.0; }
		while (0.5 * (W + E) <  -180.0) { W += 360.0;  E += 360.0; }
	}
	return (E > W && N > S);
}

static void rebuildAxisLabels(Scene *s);      // below: lays every set's billboards out for the current camera
static double sceneWorldPerPixel(Scene *s);   // 50_scene.cpp: world units per screen pixel at the focal point

// Display-pixel box {x0,x1,y0,y1} of one SHOWN annotation billboard. Same measurement the text labels'
// gaps use (vtkTextRenderer at the window's DPI); its box is relative to the anchor and already carries
// the justification placeTickBillboards/placeAxisTitle chose.
static bool billboardDisplayBox(Scene *s, vtkBillboardTextActor3D *t, int dpi, double box[4]) {
	if (!t || !t->GetVisibility() || !t->GetInput() || !*t->GetInput()) return false;
	vtkTextRenderer *tr = vtkTextRenderer::GetInstance();
	int bb[4] = { 0, 0, 0, 0 };
	if (!tr || !tr->GetBoundingBox(t->GetTextProperty(), t->GetInput(), bb, dpi)) return false;
	const double *p = t->GetPosition();
	s->ren->SetWorldPoint(p[0], p[1], p[2], 1.0); s->ren->WorldToDisplay();
	const double *d = s->ren->GetDisplayPoint();
	const int *off = t->GetDisplayOffset();
	const double ax = d[0] + off[0], ay = d[1] + off[1];
	box[0] = ax + bb[0]; box[1] = ax + bb[1]; box[2] = ay + bb[2]; box[3] = ay + bb[3];
	return true;
}

// TOP-DOWN FIT THAT SPENDS THE WHOLE DISPLAY AREA. A map seen straight down is fitted so that its frame
// PLUS its annotations (tick numbers, axis names) fill the viewport, aspect kept: on the limiting side
// the outermost text touches the viewport edge, the other side is centred. The annotations are
// screen-constant (pixel font, pixel offsets), so no fixed fill fraction can be right — it wastes room
// in a big window and clips labels in a small one. They are MEASURED instead, after rebuildAxisLabels
// has laid them out for the current camera, and the fit repeated: the tick length is world-sized, so
// the label offsets move a little with the zoom and settle in a couple of passes. A raster with no
// axes shown measures no margin and fills edge to edge.
static void fitTopDownWithAnnotations(Scene *s, const double b[6]) {
	vtkRenderer *ren = s->ren;
	vtkCamera *cam = ren->GetActiveCamera();
	const int *vs = ren->GetSize();
	if (!cam || !vs || vs[0] < 16 || vs[1] < 16) return;
	int dpi = s->widget->renderWindow()->GetDPI();
	if (dpi <= 0) dpi = 72;
	const double pad = 4.0;                         // px between the outermost text and the viewport edge
	const double sc[3] = { 0.5*(b[0]+b[1]), 0.5*(b[2]+b[3]), 0.5*(b[4]+b[5]) };
	const double diag = std::sqrt((b[1]-b[0])*(b[1]-b[0]) + (b[3]-b[2])*(b[3]-b[2]) + (b[5]-b[4])*(b[5]-b[4]));
	for (int pass = 0; pass < 3; ++pass) {
		// Back onto the frame centre (the previous pass panned off it), so Zoom scales about it.
		{
			double pos[3], foc[3]; cam->GetPosition(pos); cam->GetFocalPoint(foc);
			const double d[3] = { pos[0]-foc[0], pos[1]-foc[1], pos[2]-foc[2] };
			cam->SetFocalPoint(sc);
			cam->SetPosition(sc[0]+d[0], sc[1]+d[1], sc[2]+d[2]);
		}
		rebuildAxisLabels(s);
		double fx0 = 1e300, fx1 = -1e300, fy0 = 1e300, fy1 = -1e300;   // the frame on screen
		for (double cx : { b[0], b[1] })
			for (double cy : { b[2], b[3] })
				for (double cz : { b[4], b[5] }) {
					ren->SetWorldPoint(cx, cy, cz, 1.0); ren->WorldToDisplay();
					const double *d = ren->GetDisplayPoint();
					fx0 = std::min(fx0, d[0]); fx1 = std::max(fx1, d[0]);
					fy0 = std::min(fy0, d[1]); fy1 = std::max(fy1, d[1]);
				}
		if (fx1 - fx0 < 1e-6 || fy1 - fy0 < 1e-6) return;
		double ux0 = fx0, ux1 = fx1, uy0 = fy0, uy1 = fy1;             // frame + every shown annotation
		bool any = false;
		auto take = [&](vtkBillboardTextActor3D *t) {
			double box[4];
			if (!billboardDisplayBox(s, t, dpi, box)) return;
			any = true;
			ux0 = std::min(ux0, box[0]); ux1 = std::max(ux1, box[1]);
			uy0 = std::min(uy0, box[2]); uy1 = std::max(uy1, box[3]);
		};
		auto takeSet = [&](AxesSet &A) {
			for (auto &t : A.xlab) take(t);
			for (auto &t : A.ylab) take(t);
			for (auto &t : A.zlab) take(t);
			take(A.title[0]); take(A.title[1]);
		};
		takeSet(s->baseAxes);
		for (auto &ex : s->extras) takeSet(ex.ax);
		double mL = fx0 - ux0, mR = ux1 - fx1, mB = fy0 - uy0, mT = uy1 - fy1;
		if (any) {
			// The far edges carry tick marks only (no numbers), and those stick out too.
			const double wpp = sceneWorldPerPixel(s);
			const double tickPx = (wpp > 0.0) ? 0.00625 * diag / wpp : 0.0;
			mL = std::max(mL, tickPx) + pad; mR = std::max(mR, tickPx) + pad;
			mB = std::max(mB, tickPx) + pad; mT = std::max(mT, tickPx) + pad;
		}
		const double aw = vs[0] - mL - mR, ah = vs[1] - mB - mT;
		if (aw < 8.0 || ah < 8.0) return;          // no room at all: keep the caller's fit
		cam->Zoom(std::min(aw / (fx1 - fx0), ah / (fy1 - fy0)));
		// Zoom scaled about the viewport centre; slide the frame to the middle of the room left over.
		const double sx = 0.5 * (mL - mR), sy = 0.5 * (mB - mT);
		const double wpp = sceneWorldPerPixel(s);
		if (wpp > 0.0 && (sx != 0.0 || sy != 0.0)) {
			double up[3], dop[3], rt[3];
			cam->GetViewUp(up); cam->GetDirectionOfProjection(dop);
			vtkMath::Cross(dop, up, rt); vtkMath::Normalize(rt);
			vtkMath::Cross(rt, dop, up); vtkMath::Normalize(up);
			double pos[3], foc[3]; cam->GetPosition(pos); cam->GetFocalPoint(foc);
			for (int i = 0; i < 3; ++i) {
				const double m = -(sx * rt[i] + sy * up[i]) * wpp;
				pos[i] += m; foc[i] += m;
			}
			cam->SetPosition(pos); cam->SetFocalPoint(foc);
		}
	}
	rebuildAxisLabels(s);
}

// Point the camera at `b` (an already xfac/zfac/ve-SCALED world bbox) using the SAME re-center +
// NDC-fit-zoom technique gmtvtk_reframe_z_h/fitSnapView use — WITHOUT touching the axes cube or the
// scene's own x0/x1/y0/y1 bookkeeping. gmtvtk_reframe_z_h (90_c_api.cpp) is this PLUS that axes/frame
// bookkeeping, extracted here so a caller that wants to LOOK AT a region without redefining what this
// window's data frame IS can reuse the exact same maths (SACRED_LAW: fix/share the source, never
// refork it) — the Link tool's cross-window camera sync (57_swipe.cpp) is exactly that caller: it
// must never touch the PARTNER window's own axes/frame, only point its camera.
static void cameraFitToScaledBBox(Scene *s, const double b[6], bool keepMargin) {
	if (!s || !s->ren || !s->widget || !s->widget->renderWindow()) return;
	vtkRenderer *ren = s->ren;
	vtkCamera *cam = ren->GetActiveCamera();
	{
		const double sc[3] = { 0.5*(b[0]+b[1]), 0.5*(b[2]+b[3]), 0.5*(b[4]+b[5]) };
		double pos[3], foc[3]; cam->GetPosition(pos); cam->GetFocalPoint(foc);
		const double d[3] = { pos[0]-foc[0], pos[1]-foc[1], pos[2]-foc[2] };
		cam->SetFocalPoint(sc);
		cam->SetPosition(sc[0]+d[0], sc[1]+d[1], sc[2]+d[2]);
	}
	const int *sz = s->widget->renderWindow()->GetSize();
	const double aspect = (sz && sz[1] > 0) ? double(sz[0]) / double(sz[1]) : 1.0;
	const double targetFill = !s->flat2d ? 0.88 : (keepMargin ? 0.84 : 1.0);
	for (int pass = 0; pass < 2; ++pass) {
		vtkMatrix4x4 *M = cam->GetCompositeProjectionTransformMatrix(aspect, -1.0, 1.0);
		double nx0=1e300, nx1=-1e300, ny0=1e300, ny1=-1e300;
		for (double cx : { b[0], b[1] })
			for (double cy : { b[2], b[3] })
				for (double cz : { b[4], b[5] }) {
					double p[4] = { cx, cy, cz, 1.0 }, o[4];
					M->MultiplyPoint(p, o);
					if (o[3] == 0.0) continue;
					const double ndcx = o[0]/o[3], ndcy = o[1]/o[3];
					nx0 = std::min(nx0, ndcx); nx1 = std::max(nx1, ndcx);
					ny0 = std::min(ny0, ndcy); ny1 = std::max(ny1, ndcy);
				}
		const double wfrac = (nx1 - nx0) / 2.0, hfrac = (ny1 - ny0) / 2.0;
		// WIDTH alone is the 3-D rule (a tilted relief block is wider than tall, and fitting its height
		// would leave the map tiny). A BODY is the opposite case: a sphere seen through the parallel
		// camera is a disc and a cube opened on its corner is a hexagon TALLER than it is wide, so
		// fitting width alone let the planet start with its top and bottom off-screen. Fit both axes
		// there, exactly as the flat map does.
		const double frac = (s->flat2d || s->globe) ? std::max(wfrac, hfrac) : wfrac;
		if (frac <= 1e-6) break;
		cam->Zoom(targetFill / frac);
	}
	if (s->flat2d && !s->globe) fitTopDownWithAnnotations(s, b);   // frame + annotations fill the viewport
	ren->ResetCameraClippingRange();
}

// The X/Y axis NAME titles, from the ACTIVE layer's own x,y kind. Geographic -> NONE (user order);
// cartesian -> "X"/"Y". ONE function for it (buildAndShow seeds the billboards, rebuildAxisLabels
// calls this every render), so the names re-follow the layer the moment the active one changes —
// a cartesian derived grid dropped into a geographic window must NOT keep saying lon/lat. Only
// touches the actors when the name actually changed (this runs inside the render's StartEvent).
// Names come from the SET's OWN `geog`, never from "the active layer": a cartesian derived grid is
// labelled X/Y and the geographic parent it was computed over stays lon/lat, at the same time, on
// their own axes. Only touches the actors when the name actually changed (runs inside the render's
// StartEvent).
static inline void syncAxisNames(Scene *s, AxesSet &A) {
	(void)s;
	const char *want[2] = { A.geog ? "" : "X", A.geog ? "" : "Y" };   // geographic: no name at all
	for (int i = 0; i < 2; ++i) {
		if (A.name[i] == want[i]) continue;
		A.name[i] = want[i];
		if (A.title[i]) A.title[i]->SetInput(A.name[i].empty() ? " " : A.name[i].c_str());   // " ": VTK errors on ""
	}
}

// Draw ONE raster's axes, from ITS OWN frame. Nothing in here reads the window's primary surface,
// the "active" grid, or any other handle's state — the entire geometry comes from `A` (SACRED_LAW.md
// Raster-own-axes law: axes cannot be shared between rasters). `visible` is the owning handle's
// verdict: its container checkbox AND the set's own Axes row.
// Does THIS set draw no Z? Flat-2-D (Z points at the camera), a degenerate drawn Z extent, or an owner
// that HAS NO ELEVATION AT ALL. An image is a picture on a flat plane: its pixel values are colour, not
// height, so there is no quantity for a Z axis to measure. Without this a Base Map viewed in 3-D grew
// a Z axis numbered 0..255 with a fan of gridlines standing off the map. Asked of the SET'S OWN owner,
// not of the window: a window holding a relief grid AND an image keeps the grid's Z axis.
static bool axesZHidden(Scene *s, const AxesSet &A, const double b[6]) {
	bool ownerIsImage = false;
	if (A.owner != kAxesOwnerBase) {
		for (const auto &ex : s->extras)
			if (ex.tag == A.owner) { ownerIsImage = ex.isImage; break; }
	}
	else ownerIsImage = s->imageOnly;          // the base itself is a bare picture
	return s->flat2d || ownerIsImage || (b[5] - b[4]) <= 0.0;
}

// The frame-border and grid-line actors of an edited set, made on first use. Border beside the ticks
// and grid in the overlay layer, so the map never covers them (they lie in its plane).
static void axesEnsureLineActors(Scene *s, AxesSet &A) {
	if (!s || !s->ren) return;
	auto make = [](vtkSmartPointer<vtkActor> &act, vtkSmartPointer<vtkPolyData> &pd, vtkRenderer *ren) {
		if (act) return;
		pd = vtkSmartPointer<vtkPolyData>::New();
		vtkNew<vtkPolyDataMapper> m; m->SetInputData(pd);
		act = vtkSmartPointer<vtkActor>::New();
		act->SetMapper(m);
		act->GetProperty()->SetColor(0.85, 0.85, 0.85);
		act->GetProperty()->LightingOff();
		act->GetProperty()->SetLineWidth(1.0);
		act->PickableOff();
		act->SetVisibility(0);
		ren->AddActor(act);
	};
	make(A.frame, A.framePD, s->axesRen ? s->axesRen.Get() : s->ren.Get());
	make(A.grid, A.gridPD, s->axesRen ? s->axesRen.Get() : s->ren.Get());
}

// The annotation font onto one number (the pools grow while drawing, so new numbers take it too).
static void axesCopyFace(vtkTextProperty *dst, vtkTextProperty *src) {
	if (!dst || !src) return;
	dst->SetFontFamily(src->GetFontFamily());
	dst->SetFontSize(src->GetFontSize());
	dst->SetBold(src->GetBold());
	dst->SetItalic(src->GetItalic());
	dst->SetColor(src->GetColor());
}

// The automatic -B steps: annotations ~5 per axis (niceNum), minor ticks 1/5 of that (1/4 on a 2-stride).
static double axesAutoStep(double span) {
	return niceNum(niceNum(std::abs(span), false) / 4.0, true);
}
static double axesAutoMinor(double a) {
	const double m = a / std::pow(10.0, std::floor(std::log10(a)));
	return a / ((m > 1.5 && m < 3.0) ? 4.0 : 5.0);
}

// AN EDITED SET: drawn as its Axes properties dialog says. The -B intervals (a, f, g with phase), each
// side per MAP_FRAME_AXES (annotations + ticks / line + ticks / line only / not drawn), the grid boxes,
// the tick lengths, the frame line, the axis names. Same placement functions as the plain path.
static void rebuildAxesDrawn(Scene *s, AxesSet &A, const double b[6], const double ctr[3],
                             double xEdgeY, double yEdgeX, double zx, double zy, double diag) {
	const AxesDraw &D = A.draw;
	axesEnsureLineActors(s, A);
	const bool zHide = axesZHidden(s, A, b);
	const bool flat = zHide;                           // a flat map (flat-2-D, an image, no Z): 4 sides, own grid
	if (D.noFrame) {                                   // -B+n: nothing at all
		axesHideAll(A);
		return;
	}
	const bool bare = D.frameLine == 3;                // only the frame line
	const bool lineOn = D.frameLine != 2;              // 000: no frame line

	// Tick lengths: points on screen -> world, measured across this box at its centre.
	double tickLen = 0.00625 * diag, minorLen = 0.5 * tickLen;
	if (D.tickMajorPx > 0 || D.tickMinorPx > 0) {
		double p0[2], p1[2];
		s->ren->SetWorldPoint(ctr[0], ctr[1], ctr[2], 1.0); s->ren->WorldToDisplay();
		{ double *d = s->ren->GetDisplayPoint(); p0[0] = d[0]; p0[1] = d[1]; }
		s->ren->SetWorldPoint(ctr[0] + 0.1 * (b[1] - b[0]), ctr[1], ctr[2], 1.0); s->ren->WorldToDisplay();
		{ double *d = s->ren->GetDisplayPoint(); p1[0] = d[0]; p1[1] = d[1]; }
		const double px = std::hypot(p1[0] - p0[0], p1[1] - p0[1]);
		if (px > 1e-6) {
			const double wpp = 0.1 * (b[1] - b[0]) / px;
			if (D.tickMajorPx > 0) tickLen = D.tickMajorPx * wpp;
			minorLen = D.tickMinorPx > 0 ? D.tickMinorPx * wpp : 0.5 * tickLen;
		}
	}

	// Per axis: the resolved steps (true data units).
	const double v0[3] = { A.x0, A.y0, A.zLock ? A.zLo : A.z0 };
	const double v1[3] = { A.x1, A.y1, A.zLock ? A.zHi : A.z1 };
	double aStep[3], fStep[3], gStep[3];
	for (int k = 0; k < 3; k++) {
		const double au = axesAutoStep(v1[k] - v0[k]);
		aStep[k] = (D.aAuto[k] || D.a[k] <= 0) ? au : D.a[k];
		fStep[k] = (D.fAuto[k] || D.f[k] <= 0) ? axesAutoMinor(aStep[k]) : D.f[k];
		gStep[k] = (D.gAuto[k] || D.g[k] <= 0) ? aStep[k] : D.g[k];
	}

	vtkNew<vtkPoints> tp; vtkNew<vtkCellArray> tl;       // ticks (tick pen)
	vtkNew<vtkPoints> fp; vtkNew<vtkCellArray> fl;       // frame lines (frame pen)
	vtkNew<vtkPoints> gp; vtkNew<vtkCellArray> gl;       // grid lines (grid pen)
	auto frameSeg = [&](double xa, double ya, double xb, double yb) {
		vtkIdType i0 = fp->InsertNextPoint(xa, ya, b[4]);
		vtkIdType i1 = fp->InsertNextPoint(xb, yb, b[4]);
		fl->InsertNextCell(2); fl->InsertCellPoint(i0); fl->InsertCellPoint(i1);
	};
	// One edge of one axis, drawn in `mode`. `used` carries the axis' number pool across its edges.
	auto edge = [&](std::vector<vtkSmartPointer<vtkBillboardTextActor3D>> &pool, size_t &used, int k,
	                double d0, double d1, double fixedA, double fixedB, int mode) {
		if (bare || mode >= 2) return;
		if (D.aOn[k]) {
			if (mode == 0)
				used = placeTickBillboards(s, pool, v0[k], v1[k], d0, d1, k, fixedA, fixedB, ctr, tp, tl, tickLen,
				                           aStep[k], D.aPh[k], used);
			else
				placeTickMarksOnly(v0[k], v1[k], d0, d1, k, fixedA, fixedB, ctr, tp, tl, tickLen, aStep[k], D.aPh[k]);
		}
		if (D.fOn[k])
			placeTickMarksOnly(v0[k], v1[k], d0, d1, k, fixedA, fixedB, ctr, tp, tl, minorLen, fStep[k], D.fPh[k]);
	};
	size_t nx = 0, ny = 0, nz = 0;
	enum { W = 0, E = 1, S = 2, N = 3, Z = 4 };
	if (flat) {
		edge(A.xlab, nx, 0, b[0], b[1], b[2], b[4], D.side[S]);
		edge(A.xlab, nx, 0, b[0], b[1], b[3], b[4], D.side[N]);
		edge(A.ylab, ny, 1, b[2], b[3], b[0], b[4], D.side[W]);
		edge(A.ylab, ny, 1, b[2], b[3], b[1], b[4], D.side[E]);
		if (lineOn) {
			if (D.side[S] <= 2) frameSeg(b[0], b[2], b[1], b[2]);
			if (D.side[E] <= 2) frameSeg(b[1], b[2], b[1], b[3]);
			if (D.side[N] <= 2) frameSeg(b[1], b[3], b[0], b[3]);
			if (D.side[W] <= 2) frameSeg(b[0], b[3], b[0], b[2]);
		}
		if (!bare) {
			if (D.gridS) placeGridLines(v0[0], v1[0], b[0], b[1], 0, b[2], b[3], b[4], gStep[0], D.gPh[0], gp, gl);
			if (D.gridW) placeGridLines(v0[1], v1[1], b[2], b[3], 1, b[0], b[1], b[4], gStep[1], D.gPh[1], gp, gl);
		}
		A.cube->SetXAxisVisibility(0);               // the border is ours, in the frame pen
		A.cube->SetYAxisVisibility(0);
		A.cube->DrawXGridlinesOff(); A.cube->DrawYGridlinesOff();
	}
	else {
		// 3-D: the numbers follow the camera to the near edges, drawn as the South / West sides say.
		edge(A.xlab, nx, 0, b[0], b[1], xEdgeY, b[4], D.side[S]);
		edge(A.ylab, ny, 1, b[2], b[3], yEdgeX, b[4], D.side[W]);
		A.cube->SetXAxisVisibility(lineOn && D.side[S] <= 2 ? 1 : 0);
		A.cube->SetYAxisVisibility(lineOn && D.side[W] <= 2 ? 1 : 0);
		const bool gx = D.gridS && !bare, gy = D.gridW && !bare;
		if (gx) A.cube->DrawXGridlinesOn(); else A.cube->DrawXGridlinesOff();
		if (gy) A.cube->DrawYGridlinesOn(); else A.cube->DrawYGridlinesOff();
	}
	if (zHide) {
		A.cube->SetZAxisVisibility(0);
		A.cube->DrawZGridlinesOff();
	}
	else {
		edge(A.zlab, nz, 2, b[4], b[5], zx, zy, D.side[Z]);
		A.cube->SetZAxisVisibility(lineOn && D.side[Z] <= 2 ? 1 : 0);
		if ((D.gridS || D.gridW) && !bare) A.cube->DrawZGridlinesOn(); else A.cube->DrawZGridlinesOff();
	}
	// Numbers no edge used go dark; the ones drawn wear the annotation font.
	const std::pair<std::vector<vtkSmartPointer<vtkBillboardTextActor3D>> *, size_t> pools[3] =
		{ { &A.xlab, nx }, { &A.ylab, ny }, { &A.zlab, zHide ? 0 : nz } };
	for (const auto &pl : pools)
		for (size_t i = 0; i < pl.first->size(); ++i) {
			vtkBillboardTextActor3D *t = (*pl.first)[i];
			if (!t) continue;
			if (i >= pl.second) t->SetVisibility(0);
			else if (D.annot) axesCopyFace(t->GetTextProperty(), D.annot);
		}
	// Axis names: shown when the dialog gives one, on the annotated (near / south-west) edges.
	const double tEdge[2] = { flat ? b[2] : xEdgeY, flat ? b[0] : yEdgeX };
	for (int i = 0; i < 2; i++) {
		if (!A.title[i]) continue;
		if (D.label[i].empty() || bare) { A.title[i]->SetVisibility(0); continue; }
		placeAxisTitle(s, A.title[i], i, i == 0 ? 0.5*(b[0]+b[1]) : 0.5*(b[2]+b[3]), tEdge[i], b[4], ctr, tickLen);
	}
	if (D.frameLine == 1 && A.frame) A.frame->GetProperty()->SetLineWidth(1.0);   // 00: hairline
	A.tickPD->SetPoints(tp); A.tickPD->SetLines(tl); A.tickPD->Modified();
	A.framePD->SetPoints(fp); A.framePD->SetLines(fl); A.framePD->Modified();
	A.gridPD->SetPoints(gp); A.gridPD->SetLines(gl); A.gridPD->Modified();
	A.frame->SetVisibility(flat ? 1 : 0);
	A.grid->SetVisibility(flat ? 1 : 0);
}

static void rebuildAxesFor(Scene *s, AxesSet &A, bool visible) {
	if (!s->ren || !s->ren->GetActiveCamera() || !A.cube) return;
	// Hidden owner (or its own Axes row unchecked): the WHOLE set goes dark. This callback fires
	// every render and would otherwise re-show the billboards, so honour the verdict here.
	if (!visible) { axesHideAll(A); return; }
	A.cube->SetVisibility(1);
	if (A.ticks) A.ticks->SetVisibility(1);
	double b[6]; axesScaledBox(s, A, b);         // THIS raster's own drawn (VE-scaled) bounds
	pinAxesZ(s, A, b);                           // 3-D cube: hold THIS set's Z box to the whole cube's
	                                             // range, whether its layers ride the base or an extra
	axesSetBounds(s, A, b);                      // re-box if VE / the raster's own frame moved
	const double ctr[3] = { 0.5*(b[0]+b[1]), 0.5*(b[2]+b[3]), 0.5*(b[4]+b[5]) };
	double cam[3]; s->ren->GetActiveCamera()->GetPosition(cam);

	// ALL THREE axes' value labels are IDENTICAL freetype billboards (same font + size on X/Y/Z;
	// the cube's native labels use a different text engine, so they are off). Each axis is labelled
	// on the box edge CLOSEST TO THE CAMERA so the labels stay in front and readable as the view
	// rotates: X on the nearer front/back floor edge (y=ymin|ymax), Y on the nearer left/right
	// floor edge (x=xmin|xmax), Z up the nearest vertical corner. We also draw our OWN single
	// outward tickmark per label (the cube's native ticks were doubled across two faces -> off).
	const double diag = std::sqrt((b[1]-b[0])*(b[1]-b[0]) + (b[3]-b[2])*(b[3]-b[2]) + (b[5]-b[4])*(b[5]-b[4]));
	// ===== TICKMARK LENGTH ===== world length of every axis tick = this fraction of the bbox
	// diagonal. Lower it for shorter ticks, raise it for longer.
	const double tickLen = 0.00625 * diag;
	// Pick the candidate value nearer the camera along one coordinate.
	auto nearer = [](double a, double c, double camc) { return std::abs(camc-a) <= std::abs(camc-c) ? a : c; };
	double xEdgeY = nearer(b[2], b[3], cam[1]);   // X labels on nearer y (front/back) floor edge
	double yEdgeX = nearer(b[0], b[1], cam[0]);   // Y labels on nearer x (left/right) floor edge
	// Top-down view ('2' snap, +Y up): pin the Y (north) annotations to the screen-left (xmin)
	// edge instead of the camera-near edge, so north labels always sit on the left of the map.
	double dop[3]; s->ren->GetActiveCamera()->GetDirectionOfProjection(dop);
	if (dop[2] < -0.999) yEdgeX = b[0];
	// Flat-2-D is a FIXED top-down view, never rotated -- "nearer the camera" is meaningless there
	// and, worse, unstable: an orthographic top-down camera's Y position often sits exactly on the
	// bbox's vertical centre, so `nearer(b[2],b[3],cam[1])` is a near-tie decided by float noise
	// (proven live: the SAME scene showed X annotations on the bottom edge on one run and not at
	// all on another). Pin X to south (b[2]) deterministically, same spirit as the existing Y pin
	// two lines up. SACRED_LAW.md: "all mapping displays must have axes on all 4 sides" -- the
	// mirrored tick-only marks on the far edges (below) complete the frame.
	if (s->flat2d) xEdgeY = b[2];
	// Z: nearest of the 4 vertical edges (compared at mid-height).
	double zx = b[0], zy = b[2], zbest = 1e300;
	for (double cx : { b[0], b[1] })
		for (double cy : { b[2], b[3] }) {
			const double dd = (cx-cam[0])*(cx-cam[0]) + (cy-cam[1])*(cy-cam[1]) + (ctr[2]-cam[2])*(ctr[2]-cam[2]);
			if (dd < zbest) { zbest = dd; zx = cx; zy = cy; }
		}
	// Edited in its Axes properties dialog: drawn as the dialog says (intervals, sides, grid, frame pen).
	if (A.draw.custom) {
		rebuildAxesDrawn(s, A, b, ctr, xEdgeY, yEdgeX, zx, zy, diag);
		return;
	}
	if (A.frame) A.frame->SetVisibility(0);
	if (A.grid)  A.grid->SetVisibility(0);
	vtkNew<vtkPoints> tp; vtkNew<vtkCellArray> tl;
	// Terminology: ANNOTATIONS = the coordinate NUMBERS (xlabels/ylabels billboards). LABELS =
	// the axis NAME titles (axTitle, e.g. "lon"/"lat"). Flat-2D is a top-down lon/lat MAP: it
	// KEEPS the X/Y coordinate numbers (like the imageOnly map) and only hides the axis-NAME
	// titles for a clean look. The Z axis is perpendicular to the screen in top-down view, so it
	// (line + numbers) is hidden below.
	const bool hideNames = s->flat2d || s->imageOnly;
	placeTickBillboards(s, A.xlab, A.x0, A.x1, b[0], b[1], 0, xEdgeY, b[4], ctr, tp, tl, tickLen);
	placeTickBillboards(s, A.ylab, A.y0, A.y1, b[2], b[3], 1, yEdgeX, b[4], ctr, tp, tl, tickLen);
	if (s->flat2d) {
		// Complete the frame: plain (un-numbered) ticks on the FAR edge from each annotated one --
		// south got the real X ticks above, so north gets the mirror; west got the real Y ticks,
		// so east gets the mirror. SACRED_LAW.md: axes on all 4 sides, always.
		const double xFar = (xEdgeY == b[2]) ? b[3] : b[2];
		const double yFar = (yEdgeX == b[0]) ? b[1] : b[0];
		placeTickMarksOnly(A.x0, A.x1, b[0], b[1], 0, xFar, b[4], ctr, tp, tl, tickLen);
		placeTickMarksOnly(A.y0, A.y1, b[2], b[3], 1, yFar, b[4], ctr, tp, tl, tickLen);
	}
	if (hideNames) {
		if (A.title[0]) A.title[0]->SetVisibility(0);
		if (A.title[1]) A.title[1]->SetVisibility(0);
	}
	else {
		// The NAMES come from THIS raster's own x,y kind — never from the window or from whatever
		// layer happens to be "active": a cartesian derived grid (a gravmag3d anomaly computed with
		// the dialog's "Geographic" unchecked -> its x,y are metres) reads "X"/"Y" on ITS axes while
		// the geographic parent keeps "lon"/"lat" on ITS OWN, simultaneously.
		syncAxisNames(s, A);
		// X/Y NAME labels at the midpoint of each floor edge, pushed well past the numbers. No Z name.
		// A geographic raster has none: its degree annotations already say what the axes are.
		if (A.name[0].empty()) { if (A.title[0]) A.title[0]->SetVisibility(0); }
		else placeAxisTitle(s, A.title[0], 0, 0.5*(b[0]+b[1]), xEdgeY, b[4], ctr, tickLen);
		if (A.name[1].empty()) { if (A.title[1]) A.title[1]->SetVisibility(0); }
		else placeAxisTitle(s, A.title[1], 1, 0.5*(b[2]+b[3]), yEdgeX, b[4], ctr, tickLen);
	}
	// Z axis: hide in flat-2D (top-down map -> Z points at the camera, meaningless) or when the
	// drawn Z extent is degenerate. Drives the cube Z LINE/gridlines + the Z number billboards so
	// the toggle is self-correcting every render (no stale state on 2D<->3D switch).
	// ...and, third, when the raster this set belongs to HAS NO ELEVATION AT ALL. An image is a
	// picture on a flat plane: its pixel values are colour, not height, so there is no quantity for a
	// Z axis to measure. Without this a Base Map viewed in 3-D grew a Z axis numbered 0..255 — the
	// image's 8-bit range read as metres — with a fan of gridlines standing off the map.
	// Asked of the SET'S OWN owner, not of the window: a window holding a relief grid AND an image
	// must keep the grid's Z axis while the image's stays off.
	const bool zHide = axesZHidden(s, A, b);
	A.cube->SetZAxisVisibility(zHide ? 0 : 1);
	if (zHide) A.cube->DrawZGridlinesOff(); else A.cube->DrawZGridlinesOn();
	// Flat map (no Z relief): the X/Y gridlines lie coplanar with the image, drawing a graticule
	// mesh over the map (and thin coplanar lines FXAA then re-thicknesses). Drop them when flat;
	// keep them in 3-D where they sit on the far box walls as a depth reference.
	if (zHide) { A.cube->DrawXGridlinesOff(); A.cube->DrawYGridlinesOff(); }
	else       { A.cube->DrawXGridlinesOn();  A.cube->DrawYGridlinesOn();  }
	if (zHide) {
		for (auto &l : A.zlab) l->SetVisibility(0);
	}
	else {
		// The Z NUMBERS come from THIS raster's OWN z range, in ITS OWN UNITS — the third layer of
		// the derived-variable axes law, now structural: a mGal anomaly can no longer be numbered in
		// its parent's metres because it does not share, and cannot reach, the parent's axes. The
		// only override is the 3-D cube's z-pin, carried by THIS set (AxesSet::zLock) so every layer
		// of one cube is numbered alike — base-mounted or extra-mounted, no difference.
		double zlo = A.z0, zhi = A.z1;
		if (A.zLock) { zlo = A.zLo; zhi = A.zHi; }
		if (A.zNeg) { zlo = -zlo; zhi = -zhi; }          // a depth: the numbers grow DOWNWARDS (the placer takes a decreasing range)
		placeTickBillboards(s, A.zlab, zlo, zhi, b[4], b[5], 2, zx, zy, ctr, tp, tl, tickLen);
	}
	if (s->flat2d) {
		// The actual 4-side BORDER: a closed rectangle connecting the 4 corners, not just interval
		// ticks -- SACRED_LAW.md "all mapping displays must have axes on all 4 sides" means a real
		// frame, same as any GMT map border. Same tickPD line pipeline the ticks already use.
		vtkIdType c0 = tp->InsertNextPoint(b[0], b[2], b[4]);
		vtkIdType c1 = tp->InsertNextPoint(b[1], b[2], b[4]);
		vtkIdType c2 = tp->InsertNextPoint(b[1], b[3], b[4]);
		vtkIdType c3 = tp->InsertNextPoint(b[0], b[3], b[4]);
		tl->InsertNextCell(5);
		tl->InsertCellPoint(c0); tl->InsertCellPoint(c1); tl->InsertCellPoint(c2);
		tl->InsertCellPoint(c3); tl->InsertCellPoint(c0);
	}
	if (A.tickPD) {
		A.tickPD->SetPoints(tp);
		A.tickPD->SetLines(tl);
		A.tickPD->Modified();
	}
}

// The View menu's "Axes cube" entry is a WINDOW-WIDE VIEW COMMAND, not a handle: it flips every
// raster's OWN intent at once (and the screenshot paths use it to take the decoration out of the
// captured pixels and put it back). That is not sharing — each set keeps its own `shown` flag and
// its own frame; this just sets them all, the way "hide all overlays" would. NOTHING here reads or
// writes another handle's frame, which is what the law forbids.
static inline bool sceneAxesShown(Scene *s) {
	if (!s) return false;
	if (s->baseAxes.shown) return true;
	for (auto &ex : s->extras) if (ex.ax.shown) return true;
	return false;
}
// Is ANY raster's axes actually ON SCREEN right now? Distinct from sceneAxesShown above, which is
// the user's INTENT: an empty launcher's set is never added to the renderer (axesBuild's blankStart
// path) yet its `shown` still defaults true, and a hidden raster's set is intended-on but drawn off.
// The scene-state dump reports THIS, since a test asking "are there axes" means on screen.
static inline bool sceneAxesOnScreen(Scene *s) {
	if (!s) return false;
	auto live = [](const AxesSet &A) { return A.built && A.cube && A.cube->GetVisibility() != 0; };
	if (live(s->baseAxes)) return true;
	for (auto &ex : s->extras) if (live(ex.ax)) return true;
	return false;
}

static inline void sceneAxesSetShown(Scene *s, bool on) {
	if (!s) return;
	s->baseAxes.shown = on;
	for (auto &ex : s->extras) ex.ax.shown = on;
	if (!on) {                      // hide immediately; rebuildAxisLabels re-shows the visible ones
		axesHideAll(s->baseAxes);
		for (auto &ex : s->extras) axesHideAll(ex.ax);
	}
}

// EACH raster's own axes intent, saved and put back exactly — for a capture that hides every set for
// one shot. Restoring through sceneAxesSetShown(s, anyShown) is wrong: it switches the intent ON for
// EVERY raster, hidden ones included, and since a container row's checkbox ORs its axes intent, every
// loaded grid came back checked ("Plot with GMT.jl activates all loaded grids").
struct AxesShownSnap { bool base = false; std::vector<bool> ex; };
static AxesShownSnap sceneAxesSnapshot(Scene *s) {
	AxesShownSnap snap;
	if (!s) return snap;
	snap.base = s->baseAxes.shown;
	snap.ex.reserve(s->extras.size());
	for (auto &ex : s->extras) snap.ex.push_back(ex.ax.shown);
	return snap;
}
static void sceneAxesRestore(Scene *s, const AxesShownSnap &snap) {
	if (!s) return;
	s->baseAxes.shown = snap.base;
	for (size_t i = 0; i < s->extras.size() && i < snap.ex.size(); ++i)
		s->extras[i].ax.shown = snap.ex[i];
}

// Is a raster's OWN handle showing? An axes set is a property of its container, so it lives and dies
// with it — the group-uncheck law, applied to the one child row that used to escape it because the
// axes were window-level and there was only one of them to gate.
static inline bool extraVisible(const ExtraObj &ex) {
	if (ex.actor && ex.actor->GetVisibility()) return true;
	if (ex.drape && ex.drape->GetVisibility()) return true;
	return false;
}

// HIDE A WHOLE RASTER LAYER — its surface actor, its drape AND its own axes intent. This is what a
// group's top checkbox does, and it is the ONE function every programmatic layer hide goes through
// (adopt-a-derived-variable, hide-other-grids, hide-other-images, hide-surface).
//
// SACRED_LAW.md, group-uncheck law read the OTHER way round: the "Surface" CHILD row hides the
// surface and NOTHING ELSE — not the Color Bar, not the Axes. Those are separate child rows with
// their own checkboxes and their own intent flags, so nothing may derive their on-screen state from
// the surface actor's visibility (that gate is what made unchecking "Surface" blank a still-checked
// Axes row). A layer-level hide therefore has to say so EXPLICITLY, here, by switching the layer's
// own axes intent off — which is also what leaves the panel's checkbox telling the truth.
// The COLOUR BAR intent is the same story as the axes intent, and it was missed. The container row's
// checkbox is an OR over the whole group -- surface || axes || colour bar || drape (rebuildSceneObjects,
// 50_scene.cpp) -- so a layer hidden with its `showBar` still set comes back CHECKED with nothing on
// screen. That is the group-uncheck law broken from the other end: a hidden group whose box is still
// ticked. Reported on a loaded session, where the lower-stack grids kept their checkboxes after the
// last raster was adopted. A layer-level hide therefore switches the bar intent off here too, in the
// SAME one function, and never in a caller.
// SELECTING A LAYER RE-READS THE VE HANDLE. Every VE is per layer now, so the number on the gizmo
// (and the cone it sizes) describes whichever layer is ACTIVE -- and this setter, with its base twin
// below, is the ONE transition a layer selection goes through (the by-prop door delegates to them,
// and so do the Scene Objects checkboxes, hide_other_grids and the session restore). Syncing HERE
// means no caller has to remember to, which is how the handle came to sit on a stale number.
static void streamTilesSetVisible(Scene *s, bool on);   // 89_tilestream.cpp
static inline void rasterLayerSetVisible(Scene *s, ExtraObj &ex, bool on) {
	// A Streaming Earth layer IS its streamed tiles: they show and hide with it; its scaffold image never shows.
	const bool tiles = s->streamBaseNames.count(ex.name) != 0;
	if (tiles) streamTilesSetVisible(s, on);
	if (ex.actor) ex.actor->SetVisibility(on && !tiles ? 1 : 0);
	if (ex.drape) ex.drape->SetVisibility(on && !tiles ? 1 : 0);
	ex.ax.shown = on;
	// ex.palette.show is an IMAGE's own equivalent of a grid's showBar (50_scene.cpp's group checkbox
	// ORs it in exactly the same way: `ex.palette.n > 0 && ex.palette.show`). Left untouched here, a
	// hidden image group still reported CHECKED off its stale legend intent -- the group-uncheck law
	// broken from the same end already fixed for grids below, just missed for images.
	if (!on) { axesHideAll(ex.ax); ex.showBar = false; ex.palette.show = false; }
	// ...and SYMMETRICALLY on the way back. A hide clears the bar intents above, so a layer that was
	// added hidden and then checked came up with no colour bar at all and no way to get one: an
	// Aquamoto companion MASK is exactly that case (added, then hidden, then checked by the user), and
	// its palette IS its legend -- the 0/1 black-and-white bar that says what the picture means. The
	// group-uncheck law cascades a hide to every child row; this is the same rule read forwards.
	else { ex.showBar = true; if (ex.palette.n > 0) ex.palette.show = true; }
	gizmoSyncVE(s);                       // the handle now states THIS selection's own VE
}
static inline void baseLayerSetVisible(Scene *s, bool on) {
	if (!s) return;
	const bool tiles = s->streamBaseNames.count(s->surfName) || s->streamBaseNames.count(std::string());   // as rasterLayerSetVisible
	if (tiles) streamTilesSetVisible(s, on);
	surfSetVisibility(s, on && !tiles ? 1 : 0);
	if (s->drape) s->drape->SetVisibility(on && !tiles ? 1 : 0);
	s->baseAxes.shown = on;
	// s->palette.show is the base IMAGE's legend intent, exactly as ex.palette.show is an extra's (the
	// base image group ORs it in, 50_scene.cpp). Left on, a base image hidden by a newly adopted one
	// stayed a CHECKED group with its "Color Bar" row checked under an unchecked "Image" — the
	// group-uncheck law, broken here for the base layer after it had been fixed for the extras.
	if (!on) { axesHideAll(s->baseAxes); s->surfShowBar = false; s->aquaLandShowBar = false; s->palette.show = false; }
	else if (s->palette.n > 0) s->palette.show = true;   // ...and back, as rasterLayerSetVisible does
	gizmoSyncVE(s);                       // same rule as rasterLayerSetVisible above
}
// The BY-PROP door onto the same two setters — Swipe/Link switch layers by actor pointer, and a
// layer switch there is a layer switch like any other: its axes travel with it. A prop that is not
// a raster layer keeps the plain actor behaviour.
static inline void sceneLayerSetVisibleByProp(Scene *s, vtkProp3D *p, bool on) {
	if (!s || !p) return;
	if (p == surfProp(s) || (s->drape && p == s->drape.Get())) { baseLayerSetVisible(s, on); return; }
	for (auto &ex : s->extras)
		if (ex.actor.Get() == p || (ex.drape && ex.drape.Get() == p)) { rasterLayerSetVisible(s, ex, on); return; }
	p->SetVisibility(on ? 1 : 0);
}

// (The NaN-hole backdrop plane that used to live here is GONE, by explicit request: a grid with no
// NaNs got a white sheet under it in 3-D for nothing. NaN cells are already painted by the colour
// transfer function's NaN colour on the surface itself (makeGridCTF), which is where a hole's colour
// belongs — there is no second actor to keep in step with the frame any more.)

// Every raster's axes, redrawn from ITS OWN frame. This is the whole of the window's axis work: a
// loop over independent sets, with NO window-level box and NO shared frame — each set fitted to and
// numbered in its own raster's limits and units. Only ONE of them is drawn at a time (see the end).
static void globeFrameUpdate(Scene *s, bool visible);   // 70_window.cpp: the graticule, the globe's frame
static void sceneGlobeSync(Scene *s);                   // below: put the WHOLE scene on the sphere / take it off
static void volumeSyncGlobe(Scene *s, ExtraObj &ex, bool on);   // 88_volume.cpp: a volume's planes follow the view mode
static double volumeGroundZ(const VolumeSlices &v, double x, double y);   // 88_volume.cpp: the horizontal surface, relief included
static ExtraObj *volumeUnderCursor(Scene *s);                     // 88_volume.cpp: the readout of a volume
static bool volumeReadout(Scene *s, ExtraObj &ex, double lon, double lat, double zBody, double wz, QString &txt);
static bool volumePickAt(Scene *s, double mx, double my, double w[3]);
static void earthShellSync(Scene *s);                           // 88_volume.cpp: the faint Earth surface under a volume on the globe
// Defined in 50_scene.cpp (it needs the image placement + actor rebuild); declared here because
// applyVE drives it — see ExtraObj::zposAuto.
static void sceneRefloatAutoImages(Scene *s);
static void sceneRedrapeImages(Scene *s);      // re-lay every draped image on the relief's CURRENT z
static AxesSet *axesForActive(Scene *s);       // 50_scene.cpp — the active raster's own frame

static void rebuildAxisLabels(Scene *s) {
	if (!s || !s->ren || !s->ren->GetActiveCamera()) return;
	// THE VE HANDLE STATES THE ACTIVE LAYER'S OWN NUMBER, EVERY FRAME. Hooking the individual paths
	// that change which grid is active was not enough: the visibility setters were covered, but
	// SWAPPING grids -- the pile order (applyStacking), Swipe, Link, a derived layer being adopted, a
	// session restoring one -- changes the ACTIVE layer without touching a visibility flag, and the
	// handle went on showing the previous layer's VE. This runs inside the render's StartEvent, which
	// every one of those paths ends in, and gizmoSyncVE returns at once when the number has not moved,
	// so it costs nothing, cannot loop, and no future path can get it wrong either.
	gizmoSyncVE(s);
	// EVERY FRAME, while the globe is up: make sure everything in the scene is actually ON it. The
	// alternative — each of the twenty-odd places that build an actor remembering to hook it — is the
	// per-call-site fix this file's own SACRED_LAW notes warn about, and it had already failed once:
	// a coastline plotted after the globe was raised got no hook and drew in raw lon/lat. The pass is
	// a map lookup per actor that early-outs on everything already hooked, so it costs nothing per
	// frame and cannot be forgotten by a future add path.
	if (s->globe) sceneGlobeSync(s);
	// An axes set is drawn from ITS OWN `shown` intent — the state of the "Axes" child row — and from
	// NOTHING ELSE. It used to be ANDed with the owning raster's actor visibility, which made the
	// "Surface" child row hide the axes as a side effect while their own checkbox stayed ticked: one
	// control doing another control's job, i.e. exactly what SACRED_LAW.md forbids. A LAYER-level hide
	// (a group's checkbox, adopting a derived variable, hide-other-grids) switches the intent off
	// itself, through rasterLayerSetVisible/baseLayerSetVisible above — explicitly, not by inference.
	// GLOBE: a rectangular lon/lat box is not a frame for a sphere — it is a wrong answer, not a
	// missing feature. So every axes set goes down and the GRATICULE comes up in its place, and it
	// happens HERE, in the one path every axes rebuild goes through, so no caller can find a way to
	// put a cube around the globe. Nothing is destroyed: leaving the mode rebuilds the sets from their
	// own (untouched) limits on the very next pass.
	//
	// It is the SAME "Axes" checkbox that drives it (`baseAxes.shown`, the row axesRow builds): the
	// graticule IS this window's axes while the globe is up, so unchecking that row must put it away.
	// Reading a different flag — or none, as this did — is the row doing nothing, which is what the
	// user saw.
	if (s->globe) {
		axesHideAll(s->baseAxes);
		for (auto &ex : s->extras) axesHideAll(ex.ax);
		// …AND THE GRATICULE IS READ FROM THE RASTERS THAT ACTUALLY EXIST, never from a flag alone.
		// It is this window's axes while a body is up, so it is owned by the rasters it frames and dies
		// with them (SACRED_LAW.md "removal undoes what add did", raster-own-axes law). `baseAxes.shown`
		// is only an INTENT flag: axesDestroy tears the rectangular set down but cannot clear it, and no
		// removal path touches globeFrame, so deleting a cubified grid left the graticule standing over
		// an empty window with no row left that could ever put it away. Asking each EXISTING raster for
		// its own intent is the same question the flat branch below asks, one set at a time.
		bool frame = (surfProp(s) != nullptr) && s->baseAxes.shown;
		for (auto &ex : s->extras)
			if ((ex.actor || ex.drape) && ex.ax.shown) { frame = true; break; }
		globeFrameUpdate(s, frame);
		return;
	}
	globeFrameUpdate(s, false);                 // off the globe the graticule is always down
	// ONE SET OF AXES ON SCREEN, NEVER TWO (user order, 2026-11-07). Every raster still OWNS its set,
	// framed to its own limits and units, and keeps its own `shown` intent -- but only ONE set is drawn:
	// the one owned by the layer the window is showing (axesForActive: the same resolver the readout, the
	// colour bar and the Z range follow). A swath cloud with the grid made from it both checked drew the
	// cloud's box AND the grid's, two frames over one picture. If the active layer's own Axes row is
	// unchecked, the first other set whose row is checked is drawn instead -- still one.
	AxesSet *one = axesForActive(s);
	if (one && !one->shown) one = nullptr;
	if (!one) {
		if (s->baseAxes.shown) one = &s->baseAxes;
		else for (auto &ex : s->extras) if (ex.ax.shown) { one = &ex.ax; break; }
	}
	rebuildAxesFor(s, s->baseAxes, one == &s->baseAxes);
	for (auto &ex : s->extras)
		rebuildAxesFor(s, ex.ax, one == &ex.ax);
}

// Renderer StartEvent -> keep the axis labels on the camera-near edges as the view rotates.
static void followZoomAnnotations(Scene *s);   // 50_scene.cpp: keep screen-constant contour labels + their line holes sized to the view

// THE DEPTH RANGE FOLLOWS WHAT IS SHOWN. The camera's clipping range is fitted to the props visible
// when it was last reset; a layer checked back on whose drawn relief is taller (the SST at its own z
// scale, after layer0's) fell outside it and was clipped away whole, leaving only its NaN backdrop —
// "unchecking layer0 makes the SST invisible". The Scene Objects rows toggle actors directly, so no
// setter sees every show/hide; the render does.
// WHAT IS SHOWN INCLUDES THE TOP LAYER. The vectors applyStacking parks in the depth-cleared layer
// (axesRen) are drawn with the SAME camera, so they are cut by the SAME near/far planes — but
// ren->ComputeVisiblePropBounds never sees them. A track at z = 0 over a second grid whose relief lies
// thousands of metres down (the base grid hidden, so nothing else stretches the range) sat in front of
// the near plane: its row checked, nothing on screen. The range is fitted to the union of both layers.
// Refitted when the bounds change AND when anyone else has reset the range since the last fit: the
// other resets (camera moves, the interactor, addOverlay) fit it to the main layer alone, and a
// shortcut on the bounds only left that too-thin range in force. Nothing changed: nothing done, so
// a render loop (Aquamoto's held slider) pays for one comparison.
static void syncClipToVisible(Scene *s) {
	if (!s || !s->ren) return;
	double b[6], t[6];
	s->ren->ComputeVisiblePropBounds(b);
	// Nothing shown in the main layer (an empty launcher: its 0..1 placeholder is hidden) -> leave the
	// range alone. The top layer only WIDENS a fit, never makes one by itself: the placeholder's axes
	// billboards live there flagged visible, and a range fitted to them alone drew a 0..1 axes box
	// over the empty window.
	if (!vtkMath::AreBoundsInitialized(b)) return;
	if (s->axesRen && s->axesRen.Get() != s->ren.Get()) {
		s->axesRen->ComputeVisiblePropBounds(t);
		if (vtkMath::AreBoundsInitialized(t))
			for (int k = 0; k < 6; k += 2) {
				b[k] = std::min(b[k], t[k]);
				b[k + 1] = std::max(b[k + 1], t[k + 1]);
			}
	}
	vtkCamera *cam = s->ren->GetActiveCamera();
	double cr[2] = {0, 0};
	if (cam) cam->GetClippingRange(cr);
	bool same = cam && cr[0] == s->clipRange[0] && cr[1] == s->clipRange[1];
	for (int k = 0; k < 6 && same; ++k) if (b[k] != s->clipBounds[k]) same = false;
	if (same) return;
	for (int k = 0; k < 6; ++k) s->clipBounds[k] = b[k];
	s->ren->ResetCameraClippingRange(b);
	if (cam) cam->GetClippingRange(s->clipRange);
}

static void refineExtraLods(Scene *s);   // 70_window.cpp: every visible grid extra's zoom pyramid
static void refineBaseLodIfDue(Scene *s); // 70_window.cpp: the base's pyramid, when the camera/viewport moved
static void baseLodFree(Scene *s);        // 70_window.cpp: release the base's pyramid and its cached tiles
static void extraLodFree(ExtraObj &ex);  // 70_window.cpp: release it (layer removal)

static void sceneRedrapeClamped(Scene *s);   // 55_lineprops.cpp: clamped lines follow the tiles on screen

static void AxisLabelCB(vtkObject*, unsigned long, void *cd, void*) {
	Scene *s = static_cast<Scene*>(cd);
	refineBaseLodIfDue(s);                     // the base's tiles for THIS frame's camera (not per camera event)
	refineExtraLods(s);                        // a grid opened second sharpens on zoom like the first
	sceneRedrapeClamped(s);                    // …and a clamped line re-lies on whatever tiles that left on screen
	rebuildAxisLabels(s);
	nanPlaneUpdate(s);                         // each grid's NaN backdrop follows ITS grid's checkbox, like its axes
	syncClipToVisible(s);                      // …and the depth range follows what is visible (after the backdrop)
	followZoomAnnotations(s);                  // cheap: gated on a real change in world-per-pixel
	updateTitleZoom(s);                        // cheap: gated on the composed title really changing
}

// Apply vertical exaggeration. The actor carries the base scale (xfac aspect + zfac); the gizmo
// factor `ve` multiplies the Z. Cube-axis labels stay TRUE because their ranges are pinned to the
// data ranges, not the bounds.
//
// THE VE IS CALCULATED UNIQUELY FROM THE PLOTTED / DISPLAYED DIMENSIONS (user's order, 2026-09-09).
//
// VE is a statement about the PICTURE and about nothing else:
//
//     ve = (the relief's DISPLAYED height) / (kVEReference x the map's DISPLAYED horizontal size)
//
// so ve = 1 means "this layer's relief stands a tenth of the map's own drawn width tall", ve = 2
// twice that, ve = 0.5 half. Both quantities in that ratio are PLOT dimensions, measured in the
// world units the scene is drawn in. Nothing in it is a distance on the ground, a unit of z, or a
// ratio between the units of z and of x,y.
//
// The number that carries a z VALUE into that displayed height is `zfac`, and it is the plain axis
// mapping every plot has -- the layer's own z axis range spread over the displayed height the VE
// asks for -- exactly as GMT's -JZ maps a z range onto a z axis of so many centimetres:
//
//     zfac = kVEReference x (displayed horizontal size) / (this layer's own z range)
//     drawn height of z   = z x zfac x ve
//
// FORBIDDEN, and each of these has been written here and torn back out:
//   * A UNIT RECONCILIATION. `1/111111` -- metres of z turned into degrees of latitude -- is the
//     ratio of the vertical unit to the horizontal one, and z's unit is unknowable anyway (metres,
//     mGal, nT, mm/yr). Never again.
//   * ANY VE VALUE COMPUTED FROM A GRID, whether it lands in `zfac` (the old two-branch auto-fit) or
//     in `ve` (the `openingVE` I wrote and deleted the same hour). `ve` opens at the constant 1.
//   * PER-LAYER SPANS FED THROUGH ONE WINDOW-WIDE NUMBER. `zfac` used to be asked about whichever
//     layer was ACTIVE and then applied to every layer, so selecting or deriving a layer re-scaled
//     and re-lit layers nobody had touched. EVERY layer is now mapped by ITS OWN range and drawn at
//     ITS OWN ve (layerZScale / veOfOwner), so a grid's height depends on that grid alone.
static AxesSet *axesForActive(Scene *s);               // 50_scene.cpp — the active raster's own frame

// VE = 1 draws a layer's relief this tall, as a fraction of the map's own DISPLAYED horizontal size.
// The only number in the scheme, and it is a statement about the PICTURE.
static const double kVEReference = 0.1;
// The globe's own, for the same reason: there the displayed horizontal size that matters is the
// planet's RADIUS, not a longitude span. 2% of the radius reads as real, exaggerated topography
// (Earth's true relief is 0.14%) instead of the bed of spikes 10% of a 360-degree span produced.
static const double kVEReferenceGlobe = 0.02;

// BOTH halves of the ratio are THIS LAYER's. The z span was already per-layer; the horizontal size
// H was not -- it was read off `s->x0..y1`, the BASE surface's footprint, so a layer's height was the
// ratio of ITS OWN z range to SOMEONE ELSE'S map width. That is the third bullet above ("per-layer
// spans fed through one window-wide number") surviving in the half nobody looked at, and it is a real
// bug, not a nicety: dropping a 12.7-degree-wide bathymetry grid into a window whose base is a
// 0.43-degree tsunami patch made H 30x too small, so the grid was drawn 30x flat AND -- since the
// relief light corrects normals by 1/(zfac*ve), makeReliefLight -- lit 30x too hard, all black gashes
// and blown highlights. `s->xfac` stays shared: it is the ONE actor x scale the whole scene is drawn
// with, so (lx1-lx0)*xfac IS this layer's own drawn width in that same world.
static double sceneZRefFor(Scene *s, double zlo, double zhi,
                           double lx0, double lx1, double ly0, double ly1) {
	if (!s) return 1.0;
	// An FV MESH is already in true coordinates (Scene::fvTrueScale): its z IS one of the displayed
	// dimensions already, so there is nothing to map -- mapping it is what flattened a sphere into a
	// cookie. GMTfv.zscale rides on top as Scene::ve, which is what view_fv promises.
	if (s->fvTrueScale) return 1.0;
	const double zspan = zhi - zlo;                    // the layer's own axis range (see the rule above)
	if (s->globe) {
		const double R = (s->globeR > 0.0 && std::isfinite(s->globeR)) ? s->globeR : 1.0;
		return (zspan > 0.0 && std::isfinite(zspan)) ? kVEReferenceGlobe * R / zspan : 1.0;
	}
	// H -- THE DISPLAYED HORIZONTAL SIZE of THIS LAYER, in the world units the picture is drawn in: its
	// own lon span times the aspect factor the x axis is actually drawn with, or its own lat span,
	// whichever is the larger. This is a PLOT dimension, not a distance on the ground.
	double H = std::max(std::fabs(lx1 - lx0) * s->xfac, std::fabs(ly1 - ly0));
	// A layer that never got a footprint of its own (a degenerate/unset frame) falls back to the
	// window's, which is the old behaviour and the only thing left to say -- never to a bare 1.0, which
	// would collapse the layer onto the z axis.
	if (!(H > 0.0) || !std::isfinite(H))
		H = std::max(std::fabs(s->x1 - s->x0) * s->xfac, std::fabs(s->y1 - s->y0));
	if (!(zspan > 0.0) || !(H > 0.0) || !std::isfinite(zspan) || !std::isfinite(H)) return 1.0;
	return kVEReference * H / zspan;
}

// ONE dropped grid layer's own normaliser: its own z range over its OWN x/y footprint. THE accessor
// every per-layer caller uses, so no call site has to remember which four fields an extra's frame
// lives in (`gx0..gy1`, the grid's true corners).
static double sceneZRefForExtra(Scene *s, const ExtraObj &ex) {
	// The same quantity as the base (ExtraObj::zShareBase) is mapped like the base, or the two would not
	// stand on one vertical scale: a basement surface would float at the wrong depth under its topography.
	if (ex.zShareBase && s) return s->zfac;
	return sceneZRefFor(s, ex.zmin, ex.zmax, ex.gx0, ex.gx1, ex.gy0, ex.gy1);
}

// The BASE relief's own, which is what Scene::zfac caches -- its own z range over its own footprint,
// which for the base IS the window's (s->x0..y1 are the base surface's true corners).
static double sceneZRef(Scene *s) {
	return s ? sceneZRefFor(s, s->zmin, s->zmax, s->x0, s->x1, s->y0, s->y1) : 1.0;
}

// Put the WHOLE scene on the globe, or take it all back off — the list is deliberately the SAME one
// applyVE scales, and for the same reason: an actor that rides the vertical exaggeration is an actor
// that lives in map coordinates, so it is exactly an actor that must ride the sphere too. Whenever a
// new kind of actor is added to applyVE's list it must be added here in the same edit, or it will be
// the one thing left floating flat beside a globe.
//
// Symbol layers are NOT here: their glyphs must not be warped by the transform (a volcano is a glyph,
// not geography), so their POINTS are moved instead — symbolApplyZ, one line further down applyVE.
static bool sceneHasRealGrid(Scene *s);     // 55_lineprops.cpp: a grid to stand on (not an image placeholder)

static void streamGlobeSync(Scene *s, bool on);   // 89_tilestream.cpp: the streamed tiles

static void sceneGlobeSync(Scene *s) {
	if (!s) return;
	const bool on = s->globe;
	// Re-aim the far-side clip BEFORE anything is hooked, so a mapper joining this frame is given a
	// plane that already points the right way (and so the plane exists at all on the first pass).
	if (on) sceneGlobeAimClip(s);
	// A volume's planes carry their own z, so the mode reaches them here, not through the body transform alone.
	// (Going UP: before the hooks, so the filter is fed the planes already in the body's z. Going DOWN: after
	// them, below -- the detach puts back the mapper input it saved, which would undo the refill.)
	if (on) for (auto &ex : s->extras) if (ex.vol) volumeSyncGlobe(s, ex, true);
	for (vtkActor *a : surfActors(s)) globeAttachActor(s, a, on);
	globeAttachActor(s, s->drape, on);
	// A vector's lift depends on whether it is standing on the ground (clamped) or floating at its own
	// z — its OWN state, asked per element, not one answer for the whole scene.
	for (auto &ov : s->overlays)  globeAttachActor(s, ov.actor, on, ov.clamped ? VEC_GND : VEC_FLAT);
	for (auto &cu : s->curtains)  globeAttachActor(s, cu.actor, on);
	for (auto &ex : s->extras)  { globeAttachActor(s, ex.actor, on); globeAttachActor(s, ex.drape, on); }
	globeAttachActor(s, s->profLine, on, true);
	globeAttachActor(s, s->profMark, on, true);
	globeAttachActor(s, s->rbHL, on, true);
	// A POLYGON STANDS ON THE GROUND WHENEVER THERE IS GROUND: polyRebuildLine drapes its outline
	// (polyDrapeCorners) and polyRebuildFill drapes its face node by node, whether or not "Clamp to
	// ground" was ticked, so both already carry the terrain's z — lifting them to the raster ceiling as
	// well is what left a drawn polygon hanging far above the globe.
	const bool ground = sceneHasRealGrid(s);
	for (auto &pg : s->polys) {
		const int pv = (pg.clamped || ground) ? VEC_GND : VEC_FLAT;
		globeAttachActor(s, pg.line, on, pv);      globeAttachActor(s, pg.fill, on, pv);
		globeAttachActor(s, pg.faultPlane, on, VEC_FLAT);  globeAttachActor(s, pg.faultPlane3D, on, VEC_FLAT);
		globeAttachActor(s, pg.faultArrows, on, VEC_FLAT);
	}
	for (auto &mb : s->mecaBalls) { globeAttachActor(s, mb.anchor, on, true); globeAttachActor(s, mb.anchorDot, on, true); }
	globeAttachActor(s, s->polyPreview, on, true);
	globeAttachActor(s, s->polyHandles, on, true);
	for (auto &rr : s->rulers) globeAttachActor(s, rr.line, on, true);
	globeAttachActor(s, s->rulerCircle, on, true);
	streamGlobeSync(s, on);
	// Symbol layers move their POINTS instead of wearing the filter (a glyph must not be warped), so
	// they are brought along here rather than by globeAttachActor — same pass, same guarantee for a
	// layer plotted after the globe went up. symbolApplyZ is a no-op for a layer already in the right
	// state, so this is free for everything that has not changed.
	for (auto &sl : s->symbols) symbolApplyZ(s, sl);
	if (!on) for (auto &ex : s->extras) if (ex.vol) volumeSyncGlobe(s, ex, false);
	earthShellSync(s);
	// Hooks whose actor has since been deleted: drop them, so the map never grows without bound and a
	// later detach cannot reach into freed memory.
	if (!on) s->globeHooks.clear();
}

static void sheetSliderDrop(Scene *s) {
	for (vtkProp *a : { (vtkProp *)s->sheetAxis.Get(), (vtkProp *)s->sheetTicks.Get(), (vtkProp *)s->sheetKnob.Get(),
	                    (vtkProp *)s->sheetKnobText.Get() })
		if (a && s->ren) s->ren->RemoveViewProp(a);
	s->sheetAxis = nullptr;  s->sheetTicks = nullptr;  s->sheetKnob = nullptr;  s->sheetKnobText = nullptr;
	if (s->sheetSel && s->ren) s->ren->RemoveViewProp(s->sheetSel);   // the chosen sheet's outline too
	s->sheetSel = nullptr;
	s->sheetGroup.clear();
	s->sheetLabels.clear();
	s->sheetN = s->sheetK = 0;
	s->sheetDrag = false;
}
// ── the LEVEL SLIDER of a picture-sheet stack (Scene::sheetAxis …, gmtvtk_sheet_slider_h) ──────────────
// The scale the slider's actors ride: the SAME the stack's sheets get in applyVE (kx, 1, their layer's VE).
static void sheetSliderScales(Scene *s, double &kx, double &kz) {
	kx = s->globe ? 1.0 : s->xfac;
	kz = s->globe ? 1.0 : layerZScale(s, s->sheetVeOwner);
}
static void sheetSliderScale(Scene *s) {
	double kx, kz; sheetSliderScales(s, kx, kz);
	if (s->sheetSel) s->sheetSel->SetScale(kx, 1.0, kz);   // the chosen sheet's outline, same scales
	if (!s->sheetKnob) return;
	for (vtkActor *a : { s->sheetAxis.Get(), s->sheetTicks.Get(), s->sheetKnob.Get() })
		if (a) a->SetScale(kx, 1.0, kz);
	if (s->sheetKnobText)                         // a billboard: placed in scaled space by hand
		s->sheetKnobText->SetPosition(s->sheetX * kx, s->sheetY, (s->sheetZ0 + s->sheetK * s->sheetDz) * kz);
}
// Knob on level k (1..n): the sheets above it hidden, the knob and its date moved there.
static void sheetSliderSet(Scene *s, int k) {
	if (!s->sheetKnob || s->sheetN < 1) return;
	k = std::max(1, std::min(s->sheetN, k));
	s->sheetK = k;
	const double top = s->sheetZ0 + k * s->sheetDz + 1e-9 * std::fabs(s->sheetDz);
	for (auto &cu : s->curtains)
		if (cu.groupName == s->sheetGroup && cu.actor) cu.actor->SetVisibility(cu.sheetZ <= top ? 1 : 0);
	if (s->sheetSel) s->sheetSel->SetVisibility(s->sheetSelZ <= top ? 1 : 0);   // with its sheet
	auto *pd = vtkPolyData::SafeDownCast(s->sheetKnob->GetMapper()->GetInput());
	if (pd && pd->GetPoints()) {
		pd->GetPoints()->SetPoint(0, s->sheetX, s->sheetY, s->sheetZ0 + k * s->sheetDz);
		pd->GetPoints()->Modified();
		pd->Modified();
	}
	if (s->sheetKnobText && k <= (int)s->sheetLabels.size())
		s->sheetKnobText->SetInput(("  " + s->sheetLabels[(size_t)k - 1]).c_str());
	sheetSliderScale(s);
}
// The TRUE point (x, y, z) of the slider in display pixels, through the actors' own scale.
static void sheetSliderToDisplay(Scene *s, double z, double out[2]) {
	double kx, kz; sheetSliderScales(s, kx, kz);
	s->ren->SetWorldPoint(s->sheetX * kx, s->sheetY, z * kz, 1.0);
	s->ren->WorldToDisplay();
	const double *d = s->ren->GetDisplayPoint();
	out[0] = d[0]; out[1] = d[1];
}
// Is display point (dx, dy) on the knob? (what grabs it)
static bool sheetKnobHit(Scene *s, double dx, double dy) {
	if (!s || !s->sheetKnob || !s->sheetKnob->GetVisibility() || !s->ren) return false;
	double p[2]; sheetSliderToDisplay(s, s->sheetZ0 + s->sheetK * s->sheetDz, p);
	return std::hypot(p[0] - dx, p[1] - dy) <= 14.0;
}
// The knob dragged to display point (dx, dy): the level whose place on the axis is nearest. True when
// the level changed.
static bool sheetKnobDragTo(Scene *s, double dx, double dy) {
	if (!s || !s->sheetKnob || s->sheetN < 1) return false;
	double b[2], t[2];
	sheetSliderToDisplay(s, s->sheetZ0, b);
	sheetSliderToDisplay(s, s->sheetZ0 + s->sheetN * s->sheetDz, t);
	const double vx = t[0] - b[0], vy = t[1] - b[1], L2 = vx * vx + vy * vy;
	if (L2 <= 0.0) return false;
	const double f = ((dx - b[0]) * vx + (dy - b[1]) * vy) / L2;
	const int k = std::max(1, std::min(s->sheetN, (int)std::lround(f * s->sheetN)));
	if (k == s->sheetK) return false;
	sheetSliderSet(s, k);
	return true;
}

static void applyVE(Scene *s) {
	s->zfac = sceneZRef(s);        // re-derived from the drawn geometry, never from a unit assumption
	// THE SCALE EVERY ACTOR GETS, decided once, here — including in the globe, where it is (1,1,1)
	// because the sphere transform has already folded xfac and the VE into the geometry it produces
	// (sceneGlobeUpdateTransform). Doing it any other way would mean the actor's own matrix stretching
	// an already-spherical shape, which is not a vertical exaggeration but a squashed egg.
	sceneGlobeUpdateTransform(s);                 // radius/VE first: the attached filters read it
	const bool   G  = s->globe;
	const double kx = G ? 1.0 : s->xfac;
	// ONE scale for the MAP -- the base relief, its drape, and every map-space actor that belongs to no
	// single grid (overlays, polygons, symbols, anchors, rulers, text) -- and then EACH dropped layer on
	// ITS OWN, inside the extras loop below (s->zfac * ex.ve). That is the whole per-layer VE rule: a
	// grid's exaggeration moves that grid and nothing else, and the shared map has a scale of its own
	// that no grid can drag around. The normaliser (s->zfac, sceneZRefFor) is horizontal-derived, so no
	// layer's data enters it either.
	const double kzBase = G ? 1.0 : sceneZScale(s);
	const double kzAct  = kzBase;             // same thing now, kept so the call sites below read plainly
	surfSetScale(s, kx, 1.0, kzBase);
	if (s->drape) s->drape->SetScale(kx, 1.0, kzBase);  // welded to the base surface
	// EVERY map-space element on the VE OF THE LAYER IT BELONGS TO (its own veOwner, stamped when it was
	// created from the grid then active). A contour set traced on a gravity anomaly rides that anomaly's
	// exaggeration; a track drawn on the bathymetry rides the bathymetry's. Nothing here reads the
	// ACTIVE layer, so selecting a layer moves nothing, and exaggerating one moves only what is ITS OWN.
	for (auto &ov : s->overlays)
		if (ov.actor) ov.actor->SetScale(kx, 1.0, G ? 1.0 : layerZScale(s, ov.veOwner));
	for (auto &cu : s->curtains)
		if (cu.actor) cu.actor->SetScale(kx, 1.0, G ? 1.0 : layerZScale(s, cu.veOwner));
	sheetSliderScale(s);                          // a sheet stack's level slider rides the same scales
	for (auto &ex : s->extras) {                                       // each dropped grid/image at ITS OWN VE
		if (ex.vol && ex.vol->rve != ex.ve) volumeRefresh(s, ex);    // the gizmo's VE is the horizontal layer's relief: redraw it
		// A GRID has a real elevation span (ex.zmin/ex.zmax, set by gmtvtk_add_surface_h's grid branch) and
		// rides ITS OWN axis mapping times ITS OWN ve. An IMAGE has no span of its own -- it is a flat plane
		// at ex.zpos, never given ex.zmin/ex.zmax (they stay the ExtraObj default, 0/0) -- so feeding them to
		// sceneZRefFor hit its degenerate-span guard and returned the FALLBACK 1.0 instead of the window's
		// real scale. It was built at s->zfac*ex.ve (imageRebuildActor); every later applyVE (triggered the
		// moment real z data arrives, e.g. Aquamoto's first slice) then rescaled it down to ~1.0*ex.ve --
		// its world-space height collapsed while everything else scaled up, so it ended up glued flat
		// against, and buried under, the base surface it should have stood well above (invisible mask).
		// NOT sceneZScale(s) for the image branch -- that is s->zfac*s->ve (the BASE's own ve baked in),
		// which would then get multiplied by ex.ve AGAIN below and double-count the base's exaggeration
		// on top of the image's own (caught by test-ve-rules-gui.jl: changing ONLY the base's ve moved
		// an image whose own ve never changed). imageRebuildActor built it at s->zfac*ex.ve -- window
		// zfac, this layer's own ve, nothing else -- so applyVE must reproduce exactly that.
		// A DRAPED image is the exception: its points ARE the base relief's own nodes (imageDrapePD reads
		// s->gridZ), so it is welded to the base exactly like s->drape and rides kzBase. At its own ve the
		// base flattened under VE -> 0 while the picture on it kept standing at ve 1.
		const double kzEx = G ? 1.0 : (ex.isImage && ex.draped) ? kzBase
		                  : (ex.isImage ? s->zfac : sceneZRefForExtra(s, ex)) * (ex.vol ? 1.0 : ex.ve);
		if (ex.actor) ex.actor->SetScale(kx, 1.0, kzEx);  // (flat image z=zpos is baked in geometry -> scale carries VE)
		if (ex.drape) ex.drape->SetScale(kx, 1.0, kzEx);
	}
	if (s->profLine) s->profLine->SetScale(kx, 1.0, kzAct);  // profile drape tracks the base
	if (s->profMark) s->profMark->SetScale(kx, 1.0, kzAct);  // …and so does its marker
	if (s->rbHL)     s->rbHL->SetScale(kx, 1.0, kzAct);      // selection highlight tracks the cloud
	for (auto &pg : s->polys) {                                    // each polygon on ITS OWN layer's VE
		const double kzPg = G ? 1.0 : layerZScale(s, pg.veOwner);
		if (pg.line)        pg.line->SetScale(kx, 1.0, kzPg);
		if (pg.fill)        pg.fill->SetScale(kx, 1.0, kzPg);          // filled face rides VE with its outline
		if (pg.faultPlane)  pg.faultPlane->SetScale(kx, 1.0, kzPg);   // gray patch rides VE
		if (pg.faultPlane3D) pg.faultPlane3D->SetScale(kx, 1.0, kzPg);// buried plane rides VE too
		if (pg.faultArrows) pg.faultArrows->SetScale(kx, 1.0, kzPg);  // slip arrows ride VE with the plane
	}
	for (auto &mb : s->mecaBalls) {                                // drag-anchor line + dot, same rule
		const double kzMb = G ? 1.0 : layerZScale(s, mb.veOwner);
		if (mb.anchor)    mb.anchor->SetScale(kx, 1.0, kzMb);
		if (mb.anchorDot) mb.anchorDot->SetScale(kx, 1.0, kzMb);
	}
	// Text labels sit on the XY plane (pos[2] = 0) unless they annotate something at a real height —
	// a contour label rides at its own contour's z, so it must follow VE like every other z-bearing
	// actor above (or it drifts away from the line it belongs to as soon as VE or the view changes).
	// On the globe the position comes from the scene's ONE mapping instead; the pixel nudges offX/offY
	// are flat-map quantities (world units along X/Y) and have no meaning on a sphere, so they are not
	// applied there.
	for (auto &tl : s->texts) textApplyPos(s, tl);
	// Symbol depth (z) rides VE too — EXCEPT in flat 2-D, where the layer is squashed onto the map
	// plane (Z scale 0) and springs back to its real depth the moment the view tilts. The DEPTH IS
	// NEVER LOST: it lives in the layer's points, and only the actor's Z scale changes, so a
	// seismicity catalog is a plain map dot looking straight down and a hypocentre cloud in 3-D,
	// following the 2D/3D toggle live. This is the VIEWER's job, done here for EVERY symbol layer, so
	// an image window and a grid window behave identically in the identical view (SACRED_LAW.md: same
	// operation, same function — no per-raster-kind fork, and no plotter deciding z once at plot time).
	// … and the glyph KIND follows the same mode switch: a sphere is a 3-D body, so on a flat-2-D map
	// the layer draws its flat counterpart (a circle) instead — both halves of "what a symbol layer
	// looks like in this view mode" applied here, for every layer, from the one place that decides it.
	bool kindChanged = false;
	for (auto &sl : s->symbols) { kindChanged |= symbolApplyKind(s, sl);  symbolApplyZ(s, sl); }
	// A layer that just swapped between its flat and its solid form has swapped occlusion rules with
	// it: in 3-D a buried hypocentre is a real body that terrain above it must HIDE, in flat 2-D it is
	// a map marker that must show regardless. That decision lives in applyStacking, so re-run it —
	// once, after the whole loop — or the tilted view keeps drawing events through the surface.
	if (kindChanged) applyVectorStacking(s);
	if (s->polyPreview) s->polyPreview->SetScale(kx, 1.0, kzAct);  // in-progress draw preview
	if (s->polyHandles) s->polyHandles->SetScale(kx, 1.0, kzAct);  // edit-mode vertex handles
	for (auto &rr : s->rulers)                                   // every ruler track and the
		if (rr.line) rr.line->SetScale(kx, 1.0, kzAct);            // draw gesture's radius
	if (s->rulerCircle) s->rulerCircle->SetScale(kx, 1.0, kzAct);  // circle ride VE like the rest
	// Every actor that just got this mode's scale also gets (or loses) this mode's GEOMETRY — one
	// walk, same list, so the two halves of "what this view mode does to an element" can never be
	// applied to different sets of actors.
	sceneGlobeSync(s);
	// An AUTO-placed image plane re-floats on the window's CURRENT bounds. An image is added before
	// the window necessarily has content -- an Aquamoto companion mask is added while the composite
	// surface is not built yet, so the z it could be given then was derived from an empty scene, and
	// the surface standing up afterwards buried it. This is the one place every bounds change already
	// passes through, so no builder has to remember it (see ExtraObj::zposAuto).
	sceneRefloatAutoImages(s);
	nanPlaneUpdate(s);   // the NaN fill colour's backdrop carries the surface's scale — see above
	gizmoSyncVE(s);   // the VE handle states the ACTIVE layer's number, whoever just changed it
	// EVERY raster's axes ride VE, each from its OWN frame — there is no window box to resize. The
	// per-set work (box + degenerate-Z guard + gridline/Z-axis toggles + the billboards) is exactly
	// what rebuildAxisLabels already does for all of them, so VE only has to re-point the cameras and
	// let that ONE path run (SACRED_LAW.md: same operation, same function — never a second axes-fitting
	// implementation living in applyVE).
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (s->baseAxes.cube) s->baseAxes.cube->SetCamera(cam);
	for (auto &ex : s->extras) if (ex.ax.cube) ex.ax.cube->SetCamera(cam);
	rebuildAxisLabels(s);                        // every set re-boxed + re-labelled from its own limits
	s->widget->renderWindow()->Render();
}

// SACRED_LAW.md derived-variable axes law, the UNDO half. A derived variable (a crop, an RTP, any
// "compute X from Y" result) re-frames the window onto ITS OWN limits through `gmtvtk_reframe_h`,
// which PINS `viewBoundsOverride` so every bounds consumer (axes cube, tick billboards, camera fit,
// gizmo) follows it. Removing that object must RELEASE the pin: otherwise the axes cube and its tick
// text stay boxed on a bbox nothing in the scene occupies any more — and since the object's own
// handle is gone with it, no Scene Objects row can ever clear them again (the user's own repro:
// "remove the cropped image and it leaves behind its axes that can't be deleted"). Clearing the flag
// makes `surfGetBounds` fall back to the real remaining content; `applyVE` then re-boxes the cube and
// rebuilds the labels from it — the SAME path every other frame change goes through, no second
// axes-fitting implementation. Call from EVERY object-removal site.
// Re-frame axes + camera onto whatever the scene actually holds now (defined in 90_c_api.cpp, next to
// the gmtvtk_reframe_* exports it is built from — this fragment is #included long before them).
static void sceneReframeToContent(Scene *s);
// Put a window that has just lost its LAST raster back into its ground state (defined in 70_window.cpp,
// next to the view-mode switch it goes through). Called from EVERY removal site.
static void sceneResetToGroundState(Scene *s);

// Point a raster's own set at its own limits and pin the view to it (defined in 90_c_api.cpp).
static void sceneReframeSet(Scene *s, AxesSet *A, double x0, double x1, double y0, double y1,
                            double z0, double z1, int geog, int keepMargin, int moveCamera);

static void sceneClearViewOverride(Scene *s) {
	if (!s || !s->viewBoundsOverride) return;
	s->viewBoundsOverride = false;
	// With the pin released, surfGetBounds reports the REAL remaining content again. Re-frame onto it
	// through the SAME entry point the crop used to frame itself — axes box, X/Y ranges, the s->x0..y1
	// bookkeeping (which the crop SHRANK to its own limits) and the camera all come back together,
	// instead of an axes-only fix that would leave the camera parked on the deleted object.
	sceneReframeToContent(s);
	applyVE(s);
}

// Everything that must happen after ANY raster object is removed from the scene. ONE function, called
// from every removal site (the image row's Remove, the grid row's Remove/Move, gmtvtk_remove_grid_h),
// so a deletion can never leave a different kind of wreckage depending on which row it went through.
//
// (1) RESTORE THE SOURCE. A derived variable is added CHECKED with its source UNCHECKED
//     (SACRED_LAW.md derived-variable display law). Deleting the derived result therefore tends to
//     leave a window in which NOTHING is checked: the source is still hidden and the thing that
//     replaced it is gone. Same rule as "Remove illumination restores the original" — removing a
//     derived product must un-hide what it displaced, not just delete itself. The blank scaffold
//     plane of an image-canvas window (imageOnly) is NOT content and is never restored — it is an
//     opaque sheet that would cover the map.
// (2) RELEASE THE FRAME. See sceneClearViewOverride: the axes cube + tick billboards would otherwise
//     stay boxed on the removed object's bbox, with its handle gone and no row left to clear them.
static void sceneAfterObjectRemoved(Scene *s) {
	if (!s) return;
	bool anyVisible = false;
	for (auto &ex : s->extras)
		if (ex.actor && ex.actor->GetVisibility()) { anyVisible = true; break; }
	// The base layer counts whatever it is: a grid surface, or an IMAGE base (a basemap tile, a blank
	// map canvas, a dropped picture), whose picture is its drape. An image base used to be skipped
	// here, so removing the last layer shown over it left it hidden for good: no picture, no axes
	// (2026-10-11, SWOT: remove the gridded pass, and the map under it never came back).
	const bool hasBase = surfProp(s) || s->drape;
	if (!anyVisible && hasBase) {
		if (vtkProp3D *sp = surfProp(s)) anyVisible = sp->GetVisibility() != 0;
		if (s->drape) anyVisible = anyVisible || s->drape->GetVisibility() != 0;
	}
	if (!anyVisible) {
		// Topmost survivor first (extras are the pile, last = most recently added), else the base layer.
		bool restored = false;
		for (size_t i = s->extras.size(); i-- > 0; ) {
			if (!s->extras[i].actor) continue;
			rasterLayerSetVisible(s, s->extras[i], true);   // the WHOLE layer comes back, axes included
			restored = true;
			break;
		}
		if (!restored && hasBase) baseLayerSetVisible(s, true);
	}
	// (2) THE FRAME, released only when ITS OWNER is gone. The pin belongs to one raster
	//     (viewBoundsOwner). Removing ANOTHER layer used to release it anyway, so the raster still on
	//     screen fell back to the base's bounds: two crops of one Base Map, the first removed, and the
	//     second's box spanned the whole map (2026-12-02, SACRED_LAW.md raster-own-axes law). When the
	//     owner itself went and an extra is what the window now shows, the pin passes to THAT extra's
	//     own set, framed by its own limits; with nothing but the base (or nothing) left, released.
	if (s->viewBoundsOverride) {
		bool ownerAlive = false;
		if (s->viewBoundsOwner == kAxesOwnerBase) ownerAlive = hasBase;
		else for (auto &ex : s->extras) if (ex.tag == s->viewBoundsOwner) { ownerAlive = true; break; }
		if (!ownerAlive) {
			AxesSet *act = axesForActive(s);
			const ExtraObj *actEx = nullptr;
			for (auto &ex : s->extras) if (act == &ex.ax) { actEx = &ex; break; }
			if (actEx)
				sceneReframeSet(s, act, act->x0, act->x1, act->y0, act->y1, act->z0, act->z1, act->geog,
				                actEx->isImage ? 1 : 0, 1);   // images keep their label margin, as at their birth
			else
				sceneClearViewOverride(s);
		}
	}
	// (3) GROUND STATE. Nothing left to show -> the window is a fresh empty launcher again, body mode
	//     and vertical exaggeration included (no-ops while any raster survives).
	sceneResetToGroundState(s);
}

// Build + exec the per-element context menu for an overlay (defined after addOverlay,
// near the Qt window code). Forward-declared so the gizmo's left-click handler can call it.
static void popupOverlayMenu(Scene *s, vtkActor *a, int mode, const QPoint &globalPos);
static void symbolLayerMenu(Scene *s, vtkActor *act, const QPoint &gp);   // symbol-layer menu (50_scene.cpp)

// Squared distance from point (px,py) to segment [a,b] (all display coords).
static double segDist2(double px, double py, const double a[2], const double b[2]) {
	const double vx = b[0]-a[0], vy = b[1]-a[1];
	const double L2 = vx*vx + vy*vy;
	double t = (L2 > 1e-12) ? ((px-a[0])*vx + (py-a[1])*vy) / L2 : 0.0;
	t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
	const double cx = a[0]+t*vx, cy = a[1]+t*vy;
	const double ex = px-cx, ey = py-cy;
	return ex*ex + ey*ey;
}

// World -> display projection as a plain 4x4 multiply. vtkRenderer::WorldToDisplay computes the
// SAME thing, but rebuilds the camera's composite transform and round-trips through the renderer
// for EVERY point — fine for a handful of vertices, ruinous for the million-vertex overlays a
// dropped LiDAR/point-cloud file produces (pickOverlayAt runs on every mouse-move). Built once
// per pick, then it is pure arithmetic per point.
struct DisplayProjector {
	vtkNew<vtkMatrix4x4> M;
	double ox = 0.0, oy = 0.0, sx = 0.0, sy = 0.0;
	bool ok = false;
	explicit DisplayProjector(vtkRenderer *ren) {
		if (!ren || !ren->GetActiveCamera()) return;
		M->DeepCopy(ren->GetActiveCamera()->GetCompositeProjectionTransformMatrix(
		                ren->GetTiledAspectRatio(), 0.0, 1.0));
		const int *sz = ren->GetSize(), *org = ren->GetOrigin();
		if (!sz || sz[0] <= 0 || sz[1] <= 0) return;
		ox = org ? org[0] : 0.0; oy = org ? org[1] : 0.0;
		sx = 0.5 * sz[0];        sy = 0.5 * sz[1];
		ok = true;
	}
	// (x,y,z) in SCALED world coords -> device px (bottom-up), matching WorldToDisplay's convention.
	inline void project(double x, double y, double z, double &dx, double &dy) const {
		const double *m = M->GetData();
		const double wx = m[0]*x + m[1]*y + m[2]*z  + m[3];
		const double wy = m[4]*x + m[5]*y + m[6]*z  + m[7];
		const double ww = m[12]*x + m[13]*y + m[14]*z + m[15];
		const double iw = (ww != 0.0) ? 1.0 / ww : 0.0;
		dx = ox + sx * (wx * iw + 1.0);
		dy = oy + sy * (wy * iw + 1.0);
	}
};

// Vertices a single overlay may contribute to ONE hit-test. A point cloud (a dropped .laz is
// millions of points) is scanned with a stride so the cost per mouse-move stays bounded; at the
// 12 px tolerance below, a dense cloud still answers the pick with a neighbouring point, which is
// the same actor and the same Scene Objects row. Without this cap the hover readout (onMouseMove
// -> pickOverlayInfoAt) projected every vertex of every overlay on EVERY motion event and the
// window froze solid the moment the user tried to rotate.
static const vtkIdType kPickVertexBudget = 40000;

// Vertex count of the window's PRIMARY surface actor (0 when it has no polydata mapper input, e.g.
// the tiled-LOD grid path, whose readout never goes through a picker anyway). Used to recognise a
// big point cloud before running an O(N)-per-pick VTK picker on it.
static vtkIdType surfPointCount(const Scene *s) {
	if (!s || !s->surf) return 0;
	vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(s->surf->GetMapper());
	if (!m) return 0;
	vtkPolyData *pd = m->GetInput();
	return (pd && pd->GetPoints()) ? pd->GetNumberOfPoints() : 0;
}

// Nearest point of the primary surface's cloud under the cursor (device px), in SCALED world
// coords -- the coordinate-readout hit-test for a cloud too big for vtkCellPicker/vtkPointPicker.
// Strided screen-space scan, bounded by kPickVertexBudget, same technique as pickOverlayAt.
static bool pickCloudPointAt(Scene *s, int dx, int dy, double w[3]) {
	if (!s || !s->surf) return false;
	vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(s->surf->GetMapper());
	vtkPolyData *pd = m ? m->GetInput() : nullptr;
	if (!pd || !pd->GetPoints()) return false;
	vtkPoints *pts = pd->GetPoints();
	const vtkIdType np = pts->GetNumberOfPoints();
	if (np <= 0) return false;
	const DisplayProjector proj(s->ren);
	if (!proj.ok) return false;
	double sc[3]; s->surf->GetScale(sc);
	const double tol = 12.0;
	double best = tol * tol;
	bool found = false;
	const vtkIdType step = (np > kPickVertexBudget) ? (np / kPickVertexBudget + 1) : 1;
	for (vtkIdType i = 0; i < np; i += step) {
		double p[3]; pts->GetPoint(i, p);
		const double X = p[0]*sc[0], Y = p[1]*sc[1], Z = p[2]*sc[2];
		double ppx, ppy; proj.project(X, Y, Z, ppx, ppy);
		const double ex = ppx-dx, ey = ppy-dy;
		const double dd = ex*ex + ey*ey;
		if (dd < best) { best = dd; w[0] = X; w[1] = Y; w[2] = Z; found = true; }
	}
	return found;
}

// Pick the overlay nearest the cursor at VTK display coords (dx,dy, bottom-up device px).
// vtkPropPicker/vtkCellPicker miss thin 1-2px lines, so this projects every overlay vertex
// to the screen (applying the actor's scale) and measures the cursor's pixel distance to the
// line segments (lines) or to the points (points). Returns the closest overlay within `tol`
// px, or nullptr. Deterministic, no render-pass pick. `outSeg` (optional): for a line-mode hit,
// the index into that overlay's own segoff/nseg (which stored polyline this point index falls
// in) — used by the double-click "promote to editable Polygon" path (85_polygon.cpp) to isolate
// just the clicked segment. -1 if not applicable (points mode, or no hit).
// A vertex id of what an overlay's mapper DRAWS, as an id of its own `baseLine`. Identical unless the
// line is clamped: its drape (Overlay::drapePD) keeps baseLine's vertices first and appends the ones it
// adds, so an added vertex answers with the start of the segment it lies on.
static inline vtkIdType overlayDrapeSrcId(const Overlay &ov, vtkIdType id) {
	if (!ov.clamped || !ov.drapePD || !ov.baseLine || !ov.baseLine->GetPoints()) return id;
	const vtkIdType n = ov.baseLine->GetPoints()->GetNumberOfPoints();
	if (id < n) return id;
	const size_t k = (size_t)(id - n);
	return k < ov.drapeSrc.size() ? ov.drapeSrc[k] : id;
}

static vtkActor *pickOverlayAt(Scene *s, int dx, int dy, int &outMode, int *outSeg = nullptr, int *outVertex = nullptr) {
	if (outSeg) *outSeg = -1;
	if (outVertex) *outVertex = -1;
	if (!s || s->overlays.empty())
		return nullptr;
	vtkRenderer *ren = s->ren;
	const double tol = 12.0;             // pick radius in device px
	double best = tol * tol;             // squared
	double trueBest = 1e30;              // uncapped nearest (for diagnostics)
	vtkActor *bestA = nullptr;
	int bestMode = 1;
	Overlay *bestOv = nullptr;
	vtkIdType bestI0 = -1;

	const DisplayProjector proj(ren);
	if (!proj.ok) return nullptr;

	for (auto &ov : s->overlays) {
		if (!ov.actor || !ov.actor->GetVisibility())
			continue;
		vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(ov.actor->GetMapper());
		if (!m) continue;
		vtkPolyData *pd = m->GetInput();
		if (!pd || !pd->GetPoints()) continue;
		double sc[3]; ov.actor->GetScale(sc);
		vtkPoints *pts = pd->GetPoints();
		const vtkIdType np = pts->GetNumberOfPoints();
		if (np <= 0) continue;

		// Cheap whole-overlay reject FIRST: the screen box of the actor's 8 bounds corners contains
		// every projected vertex, so a cursor outside it (+tol) cannot hit this overlay and its
		// vertices are never touched. One 8-point projection instead of np.
		{
			double b[6]; ov.actor->GetBounds(b);
			double bx0 = 1e300, bx1 = -1e300, by0 = 1e300, by1 = -1e300;
			for (int c = 0; c < 8; ++c) {
				double cx, cy;
				proj.project(b[(c & 1) ? 1 : 0], b[(c & 2) ? 3 : 2], b[(c & 4) ? 5 : 4], cx, cy);
				bx0 = std::min(bx0, cx); bx1 = std::max(bx1, cx);
				by0 = std::min(by0, cy); by1 = std::max(by1, cy);
			}
			if (dx < bx0 - tol || dx > bx1 + tol || dy < by0 - tol || dy > by1 + tol)
				continue;
		}

		// A vertex count over the budget (a point cloud, or any overlay big enough to stall the
		// per-mouse-move hover readout) is scanned strided, as nearest VERTEX, in either mode: the
		// answer is the same actor and — via bestI0 -> segoff below — the same segment, at bounded
		// cost. Only a within-budget line overlay pays the exact nearest-SEGMENT test.
		const bool strided = np > kPickVertexBudget;
		vtkCellArray *lines = (ov.mode == 1) ? pd->GetLines() : nullptr;
		if (ov.mode == 1 && !lines) continue;

		if (strided || ov.mode != 1) {   // points, or an oversized overlay: nearest vertex
			const vtkIdType step = strided ? (np / kPickVertexBudget + 1) : 1;
			for (vtkIdType i = 0; i < np; i += step) {
				double p[3]; pts->GetPoint(i, p);
				double ppx, ppy; proj.project(p[0]*sc[0], p[1]*sc[1], p[2]*sc[2], ppx, ppy);
				const double ex = ppx-dx, ey = ppy-dy;
				const double dd = ex*ex + ey*ey;
				if (dd < trueBest) trueBest = dd;
				if (dd < best) {
					best = dd; bestA = ov.actor; bestMode = ov.mode == 1 ? 1 : 0; bestOv = &ov;
					bestI0 = overlayDrapeSrcId(ov, i);   // vertex index in EITHER mode -- points-mode overlays have no
					              // segoff/outSeg use for it, but vertexInfo hover (pickOverlayInfoAt)
					              // needs it regardless of mode; previously forced -1 for points,
					              // which silently killed vertex hover for every points-mode overlay.
				}
			}
			continue;
		}

		// project all points to display once (apply the actor's scale; no rot/trans on overlays)
		std::vector<double> px(np), py(np);
		for (vtkIdType i = 0; i < np; ++i) {
			double p[3]; pts->GetPoint(i, p);
			proj.project(p[0]*sc[0], p[1]*sc[1], p[2]*sc[2], px[i], py[i]);
		}

		{                                // lines: nearest segment
			vtkNew<vtkIdList> idl;
			lines->InitTraversal();
			while (lines->GetNextCell(idl)) {
				const vtkIdType n = idl->GetNumberOfIds();
				for (vtkIdType k = 0; k + 1 < n; ++k) {
					const vtkIdType i0 = idl->GetId(k), i1 = idl->GetId(k+1);
					const double a[2] = { px[i0], py[i0] };
					const double b[2] = { px[i1], py[i1] };
					const double dd = segDist2((double)dx, (double)dy, a, b);
					if (dd < trueBest) trueBest = dd;
					if (dd < best) { best = dd; bestA = ov.actor; bestMode = 1; bestOv = &ov; bestI0 = overlayDrapeSrcId(ov, i0); }
				}
			}
		}
	}
	(void)trueBest;
	if (bestA) outMode = bestMode;
	if (outSeg && bestOv && bestI0 >= 0) {
		for (int k = 0; k < bestOv->nseg; ++k)
			if (bestI0 >= bestOv->segoff[k] && bestI0 < bestOv->segoff[k+1]) { *outSeg = k; break; }
	}
	if (outVertex && bestI0 >= 0) *outVertex = (int)bestI0;
	return bestA;
}

// Nearest OVERLAY SEGMENT/VERTEX under the cursor that carries hover info (e.g. a plate-boundary
// velocity/plate-pair block, or a dropped table's per-row text). Reuses pickOverlayAt -- the SAME
// hit-test the context-menu / "promote clicked segment" paths already use, never a second parallel
// picker for the same quantity -- to find the nearest overlay + its vertex (either mode) and segment
// (line mode only) index. Per-VERTEX info (finer-grained: one entry per point, e.g. a dropped
// "x y text" table, LINE or POINTS mode alike) is checked FIRST; per-SEGMENT info (e.g. plate-
// boundary blocks, line mode only) is the fallback. Used by onMouseMove to pop a tooltip when
// hovering e.g. a plate boundary segment or a dropped table's own point/vertex.
static bool pickOverlayInfoAt(Scene *s, int dx, int dy, std::string &out) {
	int mode = 1, seg = -1, vtx = -1;
	vtkActor *a = pickOverlayAt(s, dx, dy, mode, &seg, &vtx);
	if (!a)
		return false;
	for (auto &ov : s->overlays) {
		if (ov.actor.Get() != a)
			continue;
		if (vtx >= 0 && vtx < (int)ov.vertexInfo.size() && !ov.vertexInfo[vtx].empty()) {
			out = ov.vertexInfo[vtx];
			return true;
		}
		if (mode != 1 || seg < 0 || seg >= (int)ov.info.size())
			return false;
		out = ov.info[seg];
		return !out.empty();
	}
	return false;
}

static double sampleZ(const Scene *s, double x, double y);   // defined below (base relief height sampler)

// (`solid3DBuried` lived here: "is this hypocentre below the terrain's height at its x,y". It was the
// WRONG QUESTION and is gone — see symGlyphVisibleAt below. Do not bring it back: burial is a fact
// about the ground, visibility is a fact about the camera, and picking needs the second one.)

// PICKING IS NOT RENDERING. A symbol under the cursor answers — its tooltip, its properties menu,
// its drag — whether or not the terrain is drawn in front of it. Depth decides what is PAINTED (a
// buried hypocentre is hidden by the surface above it, applyStacking + the real depth test); it does
// not decide what the user can interrogate, and gating picking on it left a 3-D view where the only
// events that ever answered were the ones shallow enough to stick out above the ground.
//
// Two gates lived here and both are gone: solid3DBuried ("is the point below the ground", a fact
// about the terrain that ignores where the camera is) and its replacement, a camera->event
// line-of-sight walk (correct as a visibility test, still the wrong question for picking). Do not
// add a third: if a symbol projects near the cursor, it answers.

// Nearest SYMBOL layer under the cursor (device px). Symbols sit ON TOP of overlays, so the click
// dispatcher tests this first. Projects each glyph's anchor point (x already xfac-baked; the actor
// carries the z scale) to display and takes the nearest within a size-aware tolerance, so big
// symbols are easy to hit. Returns the layer's actor (-> symbolLayerMenu) or nullptr.
static vtkActor *pickSymbolAt(Scene *s, int dx, int dy) {
	if (!s || s->symbols.empty())
		return nullptr;
	vtkRenderer *ren = s->ren;
	vtkActor *bestA = nullptr;
	SymbolLayer *bestSl = nullptr;
	double best = 1e30;
	double bestW[3] = { 0.0, 0.0, 0.0 };            // the winner's TRUE coords, for the visibility test
	for (auto &sl : s->symbols) {
		if (!sl.actor || !sl.actor->GetVisibility())
			continue;
		vtkPolyData *pd = symInputPD(sl);
		if (!pd || !pd->GetPoints())
			continue;
		double sc[3]; sl.actor->GetScale(sc);
		vtkPoints *pts = pd->GetPoints();
		const vtkIdType np = pts->GetNumberOfPoints();
		const double xfacInv = (s->xfac != 0.0) ? 1.0 / s->xfac : 1.0;
		for (vtkIdType i = 0; i < np; ++i) {
			// EACH symbol is picked at ITS OWN size (symPointSizePx) — on a scaled layer the layer's
			// base size is the biggest symbol's, so using it for all would let a tiny one grab clicks.
			const double tol = std::max(12.0, symPointSizePx(sl, i) * 0.6);
			const double tol2 = tol * tol;
			double p[3]; pts->GetPoint(i, p);
			ren->SetWorldPoint(p[0]*sc[0], p[1]*sc[1], p[2]*sc[2], 1.0);
			ren->WorldToDisplay();
			double d[3]; ren->GetDisplayPoint(d);
			const double ex = d[0]-dx, ey = d[1]-dy, dd = ex*ex + ey*ey;
			if (dd <= tol2 && dd < best) {
				best = dd;  bestA = sl.actor;  bestSl = &sl;
				bestW[0] = p[0]*xfacInv;  bestW[1] = p[1];  bestW[2] = p[2];
			}
		}
	}
	(void)bestSl;  (void)bestW;                 // nearest symbol wins, buried or not (see above)
	return bestA;
}

// Nearest SYMBOL POINT under the cursor that carries hover info (device px). Mirrors pickSymbolAt
// but tracks the individual point index so we can fetch its per-point text, and only considers
// layers that actually have info. On a hit, writes that point's multi-line text to `out` and
// returns true. Used by onMouseMove to pop a tooltip when hovering e.g. a volcano symbol.
static bool pickSymbolInfoAt(Scene *s, int dx, int dy, std::string &out) {
	if (!s || s->symbols.empty())
		return false;
	vtkRenderer *ren = s->ren;
	double best = 1e30;
	double bestW[3] = { 0.0, 0.0, 0.0 };
	const std::string *bestInfo = nullptr;
	SymbolLayer *bestSl = nullptr;
	for (auto &sl : s->symbols) {
		if (sl.info.empty() || !sl.actor || !sl.actor->GetVisibility())
			continue;
		vtkPolyData *pd = symInputPD(sl);
		if (!pd || !pd->GetPoints())
			continue;
		double sc[3]; sl.actor->GetScale(sc);
		vtkPoints *pts = pd->GetPoints();
		const vtkIdType np = pts->GetNumberOfPoints();
		const double xfacInv = (s->xfac != 0.0) ? 1.0 / s->xfac : 1.0;
		for (vtkIdType i = 0; i < np; ++i) {
			if ((size_t)i >= sl.info.size()) break;        // info must align 1:1 with points
			const double tol  = std::max(12.0, symPointSizePx(sl, i) * 0.6);   // each at ITS OWN size
			const double tol2 = tol * tol;
			double p[3]; pts->GetPoint(i, p);
			ren->SetWorldPoint(p[0]*sc[0], p[1]*sc[1], p[2]*sc[2], 1.0);
			ren->WorldToDisplay();
			double d[3]; ren->GetDisplayPoint(d);
			const double ex = d[0]-dx, ey = d[1]-dy, dd = ex*ex + ey*ey;
			if (dd <= tol2 && dd < best) {
				best = dd;  bestInfo = &sl.info[i];  bestSl = &sl;
				bestW[0] = p[0]*xfacInv;  bestW[1] = p[1];  bestW[2] = p[2];
			}
		}
	}
	(void)bestSl;  (void)bestW;                 // the tooltip is information, not paint (see above)
	if (bestInfo) { out = *bestInfo; return true; }
	return false;
}

// Nearest POINT within a BATCH symbol layer (sl.oneShot == false) under the cursor — the pick half
// of the per-point drag gesture (polygonHandlePress/Move, 85_polygon.cpp). oneShot symbols (the
// standalone Draggable Symbol tool) are skipped here: they already have their own double-click-arm-
// then-drag flow (symArmed/symLayerDrag) with exactly one point, no picking needed. Same projection
// + tolerance convention as pickSymbolAt/pickSymbolInfoAt. Writes the layer + point index on a hit.
//
// A layer that carries its OWN DATA (dataHdr — a catalog: an earthquake's lon/lat/depth/magnitude
// as recorded) is NOT DRAGGABLE and is skipped outright. Dragging an event to a different place
// would silently rewrite a measurement; the symbol is a picture OF the datum, and the datum is not
// the user's to move with the mouse. Same rule as its data table, which is read-only for exactly
// this reason. Hand-placed symbols (no data of their own) stay draggable.
static bool pickSymbolPointAt(Scene *s, int dx, int dy, int &outLayer, int &outPoint) {
	if (!s || s->symbols.empty())
		return false;
	vtkRenderer *ren = s->ren;
	double best = 1e30;
	double bestW[3] = { 0.0, 0.0, 0.0 };
	int bestLayer = -1, bestPoint = -1;
	for (size_t li = 0; li < s->symbols.size(); ++li) {
		SymbolLayer &sl = s->symbols[li];
		if (sl.oneShot || !sl.dataHdr.empty() || !sl.actor || !sl.actor->GetVisibility())
			continue;
		vtkPolyData *pd = symInputPD(sl);
		if (!pd || !pd->GetPoints())
			continue;
		double sc[3]; sl.actor->GetScale(sc);
		vtkPoints *pts = pd->GetPoints();
		const vtkIdType np = pts->GetNumberOfPoints();
		const double xfacInv = (s->xfac != 0.0) ? 1.0 / s->xfac : 1.0;
		for (vtkIdType i = 0; i < np; ++i) {
			const double tol  = std::max(12.0, symPointSizePx(sl, i) * 0.6);   // each at ITS OWN size
			const double tol2 = tol * tol;
			double p[3]; pts->GetPoint(i, p);
			ren->SetWorldPoint(p[0]*sc[0], p[1]*sc[1], p[2]*sc[2], 1.0);
			ren->WorldToDisplay();
			double d[3]; ren->GetDisplayPoint(d);
			const double ex = d[0]-dx, ey = d[1]-dy, dd = ex*ex + ey*ey;
			if (dd <= tol2 && dd < best) {
				best = dd;  bestLayer = (int)li;  bestPoint = (int)i;
				bestW[0] = p[0]*xfacInv;  bestW[1] = p[1];  bestW[2] = p[2];
			}
		}
	}
	(void)bestW;                                // same rule as the other two pickers: no depth gate
	if (bestLayer < 0) return false;
	outLayer = bestLayer; outPoint = bestPoint;
	return true;
}

// Is the cursor (VTK display px dx,dy) on the profile line? Same screen-space segment
// distance test as pickOverlayAt (thin lines miss hardware pickers), on s->profPD.
static bool profileHitAt(Scene *s, int dx, int dy) {
	if (!s || !s->profLine || !s->profLine->GetVisibility() || !s->profPD || !s->profPD->GetPoints())
		return false;
	vtkRenderer *ren = s->ren;
	vtkPoints *pts = s->profPD->GetPoints();
	const vtkIdType np = pts->GetNumberOfPoints();
	if (np < 2) return false;
	double sc[3]; s->profLine->GetScale(sc);
	std::vector<double> px(np), py(np);
	for (vtkIdType i = 0; i < np; ++i) {
		double p[3]; pts->GetPoint(i, p);
		ren->SetWorldPoint(p[0]*sc[0], p[1]*sc[1], p[2]*sc[2], 1.0);
		ren->WorldToDisplay();
		double d[3]; ren->GetDisplayPoint(d);
		px[i] = d[0]; py[i] = d[1];
	}
	const double tol2 = 12.0 * 12.0;
	for (vtkIdType i = 0; i + 1 < np; ++i) {
		const double a[2] = { px[i], py[i] }, b[2] = { px[i+1], py[i+1] };
		if (segDist2((double)dx, (double)dy, a, b) <= tol2)
			return true;
	}
	return false;
}

// Bilinear sample of the full-res data layer at TRUE coords (x,y). Returns NaN outside the grid
// or when any of the four corners is NaN (so callers skip it). O(1), no locator, render-LOD
// independent — the basis for full-res hover + profile under the tiled-LOD render path.
static double sampleGrid(const float *Z, int nx, int ny, double gx0, double gx1, double gy0, double gy1,
                         double x, double y, int zlayout = 0) {   // zlayout: GridLay code of Z
	if (!Z || nx < 2 || ny < 2)
		return std::numeric_limits<double>::quiet_NaN();
	const double dx = (gx1 - gx0) / (nx - 1);
	const double dy = (gy1 - gy0) / (ny - 1);
	if (dx == 0.0 || dy == 0.0)
		return std::numeric_limits<double>::quiet_NaN();
	const double fx = (x - gx0) / dx, fy = (y - gy0) / dy;
	if (!(fx >= 0.0 && fy >= 0.0 && fx <= nx - 1 && fy <= ny - 1))   // negated: a NaN coord must fail too
		return std::numeric_limits<double>::quiet_NaN();
	const int i0 = std::min((int)fx, nx - 2), j0 = std::min((int)fy, ny - 2);
	const double tx = fx - i0, ty = fy - j0;
	const GridLay L = gridLay(nx, ny, zlayout);
	const double z00 = L.at(Z, i0,     j0    );   // read where it lies (GridLay)
	const double z10 = L.at(Z, i0 + 1, j0    );
	const double z01 = L.at(Z, i0,     j0 + 1);
	const double z11 = L.at(Z, i0 + 1, j0 + 1);
	if (std::isnan(z00) || std::isnan(z10) || std::isnan(z01) || std::isnan(z11))
		return std::numeric_limits<double>::quiet_NaN();
	return (1-tx)*(1-ty)*z00 + tx*(1-ty)*z10 + (1-tx)*ty*z01 + tx*ty*z11;
}

// Base relief data layer (profiles / cross-sections sample THIS — unchanged by multi-grid routing).
static double sampleZ(const Scene *s, double x, double y) {
	if (s->gridZ.empty()) return std::numeric_limits<double>::quiet_NaN();
	return sampleGrid(s->gridZ.data(), s->gnx, s->gny, s->gx0, s->gx1, s->gy0, s->gy1, x, y, s->gridZ.layout());
}

// ACTIVE grid data layer — what the hover/coordinate readout reports. Falls back to the base relief
// when no dropped grid is active (actZ null), so a single-grid window behaves exactly as before.
static double sampleActiveZ(const Scene *s, double x, double y) {
	if (s->actZ && !s->actZ->empty())
		return sampleGrid(s->actZ->data(), s->actNx, s->actNy, s->actX0, s->actX1, s->actY0, s->actY1, x, y, s->actZ->layout());
	return sampleZ(s, x, y);
}

// Ray vs one triangle (Möller–Trumbore), all in SCALED world space. dir need not be unit; t is the
// same near->far parameter as the unproject ray. Returns true + t on a front/back hit (two-sided).
static bool rayTri(const double o[3], const double d[3],
                   const double a[3], const double b[3], const double c[3], double &t) {
	const double e1[3] = { b[0]-a[0], b[1]-a[1], b[2]-a[2] };
	const double e2[3] = { c[0]-a[0], c[1]-a[1], c[2]-a[2] };
	const double pq[3] = { d[1]*e2[2]-d[2]*e2[1], d[2]*e2[0]-d[0]*e2[2], d[0]*e2[1]-d[1]*e2[0] };
	const double det = e1[0]*pq[0] + e1[1]*pq[1] + e1[2]*pq[2];
	if (std::fabs(det) < 1e-30) return false;
	const double inv = 1.0/det;
	const double tv[3] = { o[0]-a[0], o[1]-a[1], o[2]-a[2] };
	const double u = (tv[0]*pq[0] + tv[1]*pq[1] + tv[2]*pq[2]) * inv;
	if (u < 0.0 || u > 1.0) return false;
	const double qv[3] = { tv[1]*e1[2]-tv[2]*e1[1], tv[2]*e1[0]-tv[0]*e1[2], tv[0]*e1[1]-tv[1]*e1[0] };
	const double v = (d[0]*qv[0] + d[1]*qv[1] + d[2]*qv[2]) * inv;
	if (v < 0.0 || u + v > 1.0) return false;
	t = (e2[0]*qv[0] + e2[1]*qv[1] + e2[2]*qv[2]) * inv;
	return t >= 0.0;
}

// Hover pick against the buried 3-D fault plane(s). The plane's 4 corners live in the polydata in
// RAW (true) coords; scale them (xfac,1,zfac*ve) into the same world the unproject ray lives in,
// ray-cast the two triangles, keep the nearest. On a hit returns the SCALED hit point in wOut and
// its ray parameter in tOut so the caller can compare depth against the surface hit.
static bool pickFaultPlaneAt(Scene *s, const double o[3], const double d[3], double wOut[3], double &tOut) {
	if (s->flat2d) return false;
	bool got = false; double best = 1e300;
	for (auto &pg : s->polys) {
		if (!pg.isFault || !pg.faultPlane3D || !pg.faultPlane3D->GetVisibility()) continue;
		vtkPoints *P = pg.faultPlane3DPD ? pg.faultPlane3DPD->GetPoints() : nullptr;
		if (!P || P->GetNumberOfPoints() < 4) continue;
		double c[4][3];
		for (int i = 0; i < 4; ++i) {
			// The polydata is in TRUE coords; the ray is in world. Cross that gap with the scene's own
			// mapping, so the quad the ray is tested against is the quad on screen in EVERY view mode.
			double r[3]; P->GetPoint(i, r);
			sceneGeoToWorld(s, r[0], r[1], r[2], c[i]);
		}
		double t;
		if ((rayTri(o, d, c[0], c[1], c[2], t) || rayTri(o, d, c[0], c[2], c[3], t)) && t < best) {
			best = t; got = true;
		}
	}
	if (!got) return false;
	wOut[0] = o[0] + best*d[0]; wOut[1] = o[1] + best*d[1]; wOut[2] = o[2] + best*d[2];
	tOut = best;
	return true;
}

// ============================================================================================
// WHICH IMAGE DOES THE EYE SEE ALONG THIS RAY — THE one answer for "is what is displayed here an
// image?", asked by the hover readout (the cursor's ray), Roi Crop and Info (a vertical ray through a
// point, seenImageAt). User's order, 2026-11-17: with several grids/images in a window, the readout
// and the crop must ALWAYS refer to what is DISPLAYED — an image on top answers with ITS colours /
// values, never with the z of a grid hidden underneath it.
//
// The rule is the render's own: along the ray, the nearest visible image that is NOT behind the
// grid surface (`tSurf`, the ray parameter of the surface hit; +inf when no surface is hit). A flat
// image quad is met where the ray crosses its plane, inside its footprint; an image DRAPED on the
// relief is met at the surface hit itself, inside its footprint. A tie goes to the image drawn later
// (the extras are drawn over the base, the later over the earlier) — and an image tied with the
// surface (flat-2-D, where every z is 0) wins, as images are laid ABOVE the relief by construction.
// Everything in SCALED world space, the ray's own. Not on the globe (images there are drapes on the
// sphere, and the sphere is not a plane): no answer, and the readout keeps what it always said.
struct SeenImage {
	ExtraObj *ex = nullptr;   // the image extra seen; nullptr + base = the window's own image surface
	bool   base  = false;
	bool   valid = false;
	double t     = 1e300;     // ray parameter of the hit
	double w[3]  = { 0.0, 0.0, 0.0 };
};

static SeenImage seenImageOnRay(Scene *s, const double o[3], const double d[3], double tSurf,
                                const double wSurf[3]) {
	SeenImage best;
	if (!s || s->globe) return best;
	const double tTol = 1e-9 * (1.0 + std::fabs(tSurf < 1e299 ? tSurf : 0.0));
	auto take = [&](double t, const double P[3], ExtraObj *ex, bool base) {
		if (best.valid && t > best.t + tTol) return;               // farther than what is already seen
		best.valid = true; best.t = t; best.ex = ex; best.base = base;
		best.w[0] = P[0]; best.w[1] = P[1]; best.w[2] = P[2];
	};
	auto flatPlane = [&](vtkProp3D *a, ExtraObj *ex, bool base) {
		if (!a || !a->GetVisibility() || d[2] == 0.0) return;
		double b[6]; a->GetBounds(b);
		if (b[5] - b[4] > 1e-6 * (1.0 + std::fabs(b[5]))) return;   // not a flat quad
		const double t = (b[5] - o[2]) / d[2];
		if (t < 0.0 || t > 1.0 || t > tSurf + tTol) return;        // behind the eye, or under the surface
		const double P[3] = { o[0] + t * d[0], o[1] + t * d[1], b[5] };
		if (P[0] < b[0] || P[0] > b[1] || P[1] < b[2] || P[1] > b[3]) return;
		take(t, P, ex, base);
	};
	auto draped = [&](vtkProp3D *a, ExtraObj *ex) {
		if (!a || !a->GetVisibility() || tSurf >= 1e299) return;
		double b[6]; a->GetBounds(b);
		if (wSurf[0] < b[0] || wSurf[0] > b[1] || wSurf[1] < b[2] || wSurf[1] > b[3]) return;
		take(tSurf, wSurf, ex, false);
	};
	if (s->imageOnly && !s->gridAdopted) flatPlane(surfProp(s), nullptr, true);
	for (auto &ex : s->extras) {                                  // draw order: later = drawn over
		if (!ex.isImage) continue;
		flatPlane(ex.actor.Get(), &ex, false);
		if (ex.drape) draped(ex.drape.Get(), &ex);
	}
	return best;
}

// The same question at a map POINT (true x, y): a vertical ray from above everything, the surface
// being the active grid's own height there at its own drawn scale (what the readout's march hits).
static SeenImage seenImageAt(Scene *s, double tx, double ty) {
	SeenImage none;
	if (!s || !s->ren || s->globe) return none;
	double bb[6];
	s->ren->ComputeVisiblePropBounds(bb);
	if (bb[0] > bb[1]) return none;                               // nothing visible
	const double gx  = (s->xfac != 0.0) ? s->xfac : 1.0;
	const double top = bb[5] + 1.0 + std::fabs(bb[5]), bot = bb[4] - 1.0 - std::fabs(bb[4]);
	const double o[3] = { tx * gx, ty, top };
	const double d[3] = { 0.0, 0.0, bot - top };
	double tSurf = 1e300;
	double wS[3] = { o[0], o[1], 0.0 };
	if (sceneHasVisibleGrid(s)) {
		const double h = sampleActiveZ(s, tx, ty);
		if (!std::isnan(h)) {
			wS[2]  = h * layerZScale(s, activeOwnerTag(s));
			tSurf = (wS[2] - top) / d[2];
		}
	}
	return seenImageOnRay(s, o, d, tSurf, wS);
}

static int mecaHitAt(Scene *s, int x, int y);   // beachball under cursor (defined in 85_polygon.cpp)

// Mouse move (default priority): live coordinate readout. Runs only when the gizmo
// did not grab the drag (the gizmo's high-priority observer aborts the event then).
static bool sceneShowsAnything(Scene *s);   // 55_lineprops.cpp: is any element on screen?

// SWIPE: the readout speaks for the HALF the cursor is in (57_swipe.cpp). The layer of the other half
// is hidden for the length of one readout and put back after it, so the readout's own resolvers
// (resolveActiveGrid, seenImageOnRay, the active-z routing) see exactly what the eye sees there.
struct SwipeReadSave {
	vtkProp3D *hidden = nullptr;
	const GridZ *actZ = nullptr;
	int    nx = 0, ny = 0;
	double x0 = 0, x1 = 1, y0 = 0, y1 = 1;
};
static void swipeReadoutBegin(Scene *s, int mx, SwipeReadSave &sv);   // 57_swipe.cpp
static void swipeReadoutEnd(Scene *s, SwipeReadSave &sv);             // 57_swipe.cpp

static void onMouseMoveRead(vtkObject *caller, unsigned long eid, void *clientData, void *cd);

static void onMouseMove(vtkObject *caller, unsigned long eid, void *clientData, void *cd) {
	Scene *s = static_cast<Scene*>(clientData);
	SwipeReadSave sv;
	if (s && s->swipeOn && s->widget && s->widget->interactor())
		swipeReadoutBegin(s, s->widget->interactor()->GetEventPosition()[0], sv);
	onMouseMoveRead(caller, eid, clientData, cd);
	if (s) swipeReadoutEnd(s, sv);
}

static void onMouseMoveRead(vtkObject*, unsigned long, void *clientData, void* /*cd*/) {
	Scene *s = static_cast<Scene*>(clientData);
	// Skip the readout only WHILE a rubber-band box is being dragged (the drag owns the cursor).
	// Not on rbEnabled: that is set once, for good, on every point-cloud window (enableRubberBand) --
	// gating on it killed the readout there for ever, and on every grid later made in that window
	// (an MB swath cloud gridded by the 3D Soundings pane).
	if (s->rbSelecting)
		return;
	if (!sceneShowsAnything(s)) {
		if (s->win && s->win->statusBar()) s->win->statusBar()->clearMessage();
		return;
	}
	int *p = s->widget->interactor()->GetEventPosition();   // device px, bottom-up
	const int mx = p[0], my = p[1];
	// Per-symbol hover info: if the cursor is over a symbol that carries metadata (e.g. a volcano),
	// pop its multi-line text as a tooltip. Anti-flicker: only call showText when the hovered TEXT
	// CHANGES (Qt keeps a same-text tip fixed, but re-issuing it every move + hideText on near-miss
	// frames made it strobe), and only hideText on a real hit->miss transition. Offset the tip off
	// the cursor (+18,+18) so it never sits under the pointer (self-occlusion also caused flicker).
	{
		std::string sinfo;
		bool haveInfo = pickSymbolInfoAt(s, mx, my, sinfo);
		if (!haveInfo) {                 // focal-mechanism beachball metadata (gmtvtk_set_meca_infos_h)
			const int bi = mecaHitAt(s, mx, my);
			if (bi >= 0 && !s->mecaBalls[bi].info.empty()) { sinfo = s->mecaBalls[bi].info; haveInfo = true; }
		}
		if (!haveInfo)                   // per-segment overlay metadata (e.g. plate boundaries)
			haveInfo = pickOverlayInfoAt(s, mx, my, sinfo);
		if (haveInfo) {
			if (sinfo != s->hoverInfo) {
				QToolTip::showText(QCursor::pos() + QPoint(18, 18),
				                   QString::fromStdString(sinfo), s->widget);
				s->hoverInfo = sinfo;
			}
		} else if (!s->hoverInfo.empty()) {
			QToolTip::hideText();
			s->hoverInfo.clear();
		}
	}
	// GPU z-buffer pick: read the depth under the cursor and unproject it. O(1) regardless of grid
	// size — no software cell traversal — so the readout never stalls, needs no cell locator, and
	// can't OOM on a 200 MB grid (the old vtkCellPicker path did all three). One-pixel glReadPixels.
	// Cursor -> world WITHOUT the GPU z-buffer: GetZbufferDataAtPoint returns 1.0 (far plane)
	// through the QVTKOpenGLNativeWidget FBO, so the old depth-read never resolved a hit. Build
	// this pixel's world ray by unprojecting the near (depth 0) and far (depth 1) planes — camera
	// inverse only, no buffer read — then intersect it with the scene in SCALED world space:
	//   - grid (gridZ): march the ray against the full-res heightfield (sampleZ), LOD-independent;
	//   - bare image (imageOnly): hit the flat z=0 drape plane;
	//   - FV mesh / point cloud: software ray-cast with the resident vtkCellPicker (bounded geom).
	// Produces a scaled world point w[3] + hit flag; the readout below consumes it unchanged.
	double w[3] = { 0.0, 0.0, 0.0 };
	bool hit = false;
	double nr[4], fr[4];
	s->ren->SetDisplayPoint((double)mx, (double)my, 0.0); s->ren->DisplayToWorld();
	for (int i = 0; i < 4; ++i) nr[i] = s->ren->GetWorldPoint()[i];
	s->ren->SetDisplayPoint((double)mx, (double)my, 1.0); s->ren->DisplayToWorld();
	for (int i = 0; i < 4; ++i) fr[i] = s->ren->GetWorldPoint()[i];
	if (nr[3] != 0.0) { nr[0] /= nr[3]; nr[1] /= nr[3]; nr[2] /= nr[3]; }
	if (fr[3] != 0.0) { fr[0] /= fr[3]; fr[1] /= fr[3]; fr[2] /= fr[3]; }
	const double dirx = fr[0] - nr[0], diry = fr[1] - nr[1], dirz = fr[2] - nr[2];
	// The ACTIVE layer's own drawn scale, paired with its own grid below (sampleActiveZ): one layer's
	// heights times another layer's scale is a surface nobody drew -- the same march polyPickWorld runs.
	const double zsc = layerZScale(s, activeOwnerTag(s));
	const double gx  = (s->xfac != 0.0) ? s->xfac : 1.0;
	// March against the ACTIVE (topmost-visible) grid so the readout tracks the grid actually shown.
	const bool haveActive = (s->actZ && !s->actZ->empty()) || !s->gridZ.empty();
	if (haveActive) {
		// g(t) = Pz(t) - sampleActiveZ(truex,truey)*zsc; first sign change along the ray = nearest
		// surface crossing, then bisect. NaN (off-grid) segments are skipped.
		auto eval = [&](double t, double &fval) -> bool {
			const double X = nr[0] + t*dirx, Y = nr[1] + t*diry, Z = nr[2] + t*dirz;
			// GLOBE / CUBE: the surface is not a heightfield over world Z, it is a heightfield over
			// the body's own radius. The scene's ONE inverse mapping already answers exactly that —
			// sceneWorldToGeo hands back the z the ray point stands at — so "how far above the
			// surface am I" is the same subtraction in every mode and needs no per-body radius
			// formula of its own (any such formula is a second copy of the mapping, and the one
			// written here went wrong for the cube the moment its relief started riding the radius).
			// Reading it off the inverse also means the readout cannot disagree with the render.
			if (s->globe) {
				const double P[3] = { X, Y, Z };
				double lon, lat, zz;
				if (!sceneWorldToGeo(s, P, lon, lat, zz)) return false;
				const double h = sampleActiveZ(s, lon, lat);
				if (std::isnan(h)) return false;
				fval = (zz - h) * zsc;
				return true;
			}
			const double h = sampleActiveZ(s, X / gx, Y);
			if (std::isnan(h)) return false;
			fval = Z - h * zsc; return true;
		};
		const int NS = 512;
		double pt = 0.0, pf = 0.0; bool have = false;
		for (int k = 0; k <= NS && !hit; ++k) {
			const double t = (double)k / NS; double fv;
			if (!eval(t, fv)) { have = false; continue; }
			if (have && ((pf <= 0.0 && fv >= 0.0) || (pf >= 0.0 && fv <= 0.0))) {
				double a = pt, b = t, fa = pf;
				for (int it = 0; it < 40; ++it) {
					const double m = 0.5*(a+b); double fm;
					if (!eval(m, fm)) break;
					if ((fa <= 0.0 && fm <= 0.0) || (fa >= 0.0 && fm >= 0.0)) { a = m; fa = fm; } else b = m;
				}
				const double t0 = 0.5*(a+b);
				w[0] = nr[0] + t0*dirx; w[1] = nr[1] + t0*diry; w[2] = nr[2] + t0*dirz; hit = true;
			}
			pt = t; pf = fv; have = true;
		}
	} else if (!haveActive && volumeUnderCursor(s) && volumePickAt(s, (double)mx, (double)my, w)) {
		hit = true;                  // a VOLUME is what the eye sees: its slice under the cursor, at its own depth
	} else if (s->imageOnly) {
		if (dirz != 0.0) {
			const double t0 = -nr[2] / dirz;
			if (t0 >= 0.0 && t0 <= 1.0) { w[0] = nr[0] + t0*dirx; w[1] = nr[1] + t0*diry; w[2] = 0.0; hit = true; }
		}
	} else if (s->picker && surfPointCount(s) > kPickVertexBudget) {
		// A BIG cloud (a .laz is millions of points): both vtkCellPicker and vtkPointPicker walk
		// every point on every mouse-move -- that is what made rotating a dropped point cloud hang.
		// Same answer (nearest point under the cursor) at bounded cost: the SAME strided screen-space
		// scan pickOverlayAt uses, so there is one hit-test technique for big clouds, not two.
		hit = pickCloudPointAt(s, mx, my, w);
	} else if (s->picker) {
		if (s->picker->Pick((double)mx, (double)my, 0.0, s->ren) && s->picker->GetCellId() >= 0) {
			s->picker->GetPickPosition(w); hit = true;
		}
		// The cell picker never hits a Verts-only point cloud (zero-area cells) -- fall back to
		// nearest-point picking so a plain point cloud (view_points/"Point cloud view") gets the
		// SAME LL-corner coordinate readout every other scene kind already has.
		else if (s->pointPicker && s->pointPicker->Pick((double)mx, (double)my, 0.0, s->ren) &&
		         s->pointPicker->GetPointId() >= 0) {
			s->pointPicker->GetPickPosition(w); hit = true;
		}
	}
	// The SURFACE the ray really met (march / picker), before any map-plane fallback below stands in
	// for one: an image is visible in front of THIS, never in front of a plane nobody drew.
	const bool surfHit = hit;
	const double wSurf[3] = { w[0], w[1], w[2] };
	// Over a grid but the ray hit a NaN hole (no surface there) — the march above found no crossing.
	// Coordinates must NEVER go blank: intersect the ray with the base map plane (z=0) to recover x,y
	// (z is then sampled as NaN below and printed literally). Accept only inside the grid footprint so
	// pointing at empty sky still leaves the readout blank.
	// (Not on the globe: "the base map plane" is z=0, which on a sphere is the equatorial plane cutting
	// straight through it — recovering x,y from it would report a point on the far side. A miss there
	// stays a miss; the march above is what answers, or nothing does.)
	if (!hit && haveActive && !s->globe && dirz != 0.0) {
		const double t0 = -nr[2] / dirz;
		if (t0 >= 0.0) {
			const double X = nr[0] + t0 * dirx, Y = nr[1] + t0 * diry;
			const bool useAct = (s->actZ && !s->actZ->empty());
			const double bx0 = useAct ? s->actX0 : s->gx0, bx1 = useAct ? s->actX1 : s->gx1;
			const double by0 = useAct ? s->actY0 : s->gy0, by1 = useAct ? s->actY1 : s->gy1;
			const double tx = X / gx;
			if (tx >= std::min(bx0, bx1) && tx <= std::max(bx0, bx1) &&
				Y  >= std::min(by0, by1) && Y  <= std::max(by0, by1)) {
				w[0] = X; w[1] = Y; w[2] = 0.0; hit = true;
			}
		}
	}
	// No grid ON SCREEN (an image laid over a window whose grid is unchecked): what is under the cursor
	// lies on the map plane, so the plane answers, wherever the image reaches. The march above aimed at
	// the HIDDEN grid and missed everywhere outside its footprint, so hovering the image read nothing.
	if (!hit && !s->globe && dirz != 0.0 && !sceneHasVisibleGrid(s)) {
		const double t0 = -nr[2] / dirz;
		if (t0 >= 0.0 && t0 <= 1.0) { w[0] = nr[0] + t0*dirx; w[1] = nr[1] + t0*diry; w[2] = 0.0; hit = true; }
	}
	// An IMAGE in front of the surface (or with no surface behind it) is what the eye sees here: the
	// point reported is where the ray meets THAT image, and the readout below speaks for it (its DN,
	// else its colour) — never for the z of a grid it covers. One resolver, seenImageOnRay.
	SeenImage seen;
	{
		const double o[3]  = { nr[0], nr[1], nr[2] };
		const double dd[3] = { dirx, diry, dirz };
		double tSurf = 1e300;
		const double dlen2 = dirx*dirx + diry*diry + dirz*dirz;
		if (surfHit && dlen2 > 0.0)
			tSurf = ((wSurf[0]-nr[0])*dirx + (wSurf[1]-nr[1])*diry + (wSurf[2]-nr[2])*dirz) / dlen2;
		seen = seenImageOnRay(s, o, dd, tSurf, wSurf);
		if (seen.valid) { w[0] = seen.w[0]; w[1] = seen.w[1]; w[2] = seen.w[2]; hit = true; }
	}
	// Buried 3-D fault plane: cast the same ray at its quad. If it is nearer to the camera than the
	// surface hit (or the surface missed), report the PLANE's own x,y,z so the user can verify the
	// plane geometry directly (otherwise the plane never shows coordinates at all).
	bool onPlane = false;
	{
		const double o[3]  = { nr[0], nr[1], nr[2] };
		const double dd[3] = { dirx, diry, dirz };
		double tHit = 1e300;
		if (hit) {
			const double dlen2 = dirx*dirx + diry*diry + dirz*dirz;
			if (dlen2 > 0.0)
				tHit = ((w[0]-nr[0])*dirx + (w[1]-nr[1])*diry + (w[2]-nr[2])*dirz) / dlen2;
		}
		double wp[3], tp;
		if (pickFaultPlaneAt(s, o, dd, wp, tp) && (!hit || tp <= tHit)) {
			w[0] = wp[0]; w[1] = wp[1]; w[2] = wp[2]; hit = true; onPlane = true;
		}
	}
	// World XYZ -> the TRUE coordinates the user is told about, through the scene's own inverse: in
	// every flat mode that is the historical `w[0]/xfac, w[1]`, and on the globe it is the sphere
	// inverse. One call, so no readout below has to know which view mode it is printing for.
	double rdX = 0.0, rdY = 0.0, rdZ = 0.0;
	sceneWorldToGeo(s, w, rdX, rdY, rdZ);
	if (onPlane) {
		// Plane hit: z is the plane's OWN depth (undo the actor's z scale), not the surface elevation.
		// A fault plane is map-space geometry, so it rides the MAP's scale (sceneZScale, the base
		// relief's) — and that is therefore also the VE this readout must name. Printing the active
		// layer's here stated a number that had not scaled the thing under the cursor.
		const double zsc = sceneZScale(s);
		s->win->statusBar()->showMessage(
			QString("fault plane:  x = %1    y = %2    z = %3   (VE ×%4)")
				.arg(rdX, 0, 'f', 3).arg(rdY, 0, 'f', 3)
				.arg(s->globe ? rdZ : ((zsc != 0.0) ? w[2] / zsc : 0.0), 0, 'f', 3).arg(s->ve, 0, 'f', 2));
	} else if (hit) {
		// An image wider than 8 bits (a 16-bit band, a mask) is drawn from an 8-bit copy: its readout is
		// its own VALUE (DN), never the colour of that copy. The topmost visible such image under the
		// cursor answers (extras are drawn over the base, the later over the earlier).
		QString dn;
		bool haveDN = false;
		const PaletteLegend *dnPal = nullptr;    // the answering image's palette: its value NAMES, if any
		if (seen.valid) {                        // the image the eye sees here, and no other
			if (seen.ex && seen.ex->dn.at(rdX, rdY, dn)) { haveDN = true; dnPal = &seen.ex->palette; }
			else if (seen.base && s->baseDN.at(rdX, rdY, dn)) { haveDN = true; dnPal = &s->palette; }
		}
		else if ((s->imageOnly && !s->gridAdopted) || !sceneHasVisibleGrid(s)) {
			for (auto it = s->extras.rbegin(); !haveDN && it != s->extras.rend(); ++it)
				if (it->isImage && it->actor && it->actor->GetVisibility() && it->dn.at(rdX, rdY, dn)) {
					haveDN = true;
					dnPal = &it->palette;
				}
			if (!haveDN && surfProp(s) && surfProp(s)->GetVisibility() && s->baseDN.at(rdX, rdY, dn)) {
				haveDN = true;
				dnPal = &s->palette;
			}
		}
		// A VOLUME under the cursor answers with its geographic coordinates, its depth and ITS VALUE there --
		// never the colour of the pixel (the rgb branch below is for pictures). Only when no grid and no image
		// is what the eye sees here.
		QString volTxt;
		ExtraObj *volX = (!haveActive && !seen.valid && !haveDN) ? volumeUnderCursor(s) : nullptr;
		const bool volRead = volX && volumeReadout(s, *volX, rdX, rdY, rdZ, w[2], volTxt);
		if (volRead) {
			s->win->statusBar()->showMessage(volTxt);
		} else if (haveDN) {
			// A classified image names its values (Köppen-Geiger: 14 = "Cfa — Temperate, no dry season,
			// hot summer"): the name follows the number. Images without names print what they always did.
			QString cls;
			bool okv = false;
			const int v = dn.toInt(&okv);
			if (okv && dnPal && v >= 0 && v < (int)dnPal->longName.size()) {
				const QString sn = QString::fromStdString(dnPal->shortName[v]);
				const QString ln = QString::fromStdString(dnPal->longName[v]);
				cls = (sn.isEmpty() || sn == ln) ? ln : sn + QString::fromUtf8(" \xE2\x80\x94 ") + ln;
			}
			s->win->statusBar()->showMessage(QString("x = %1    y = %2    DN = %3")
				.arg(rdX, 0, 'f', 3).arg(rdY, 0, 'f', 3).arg(dn) + (cls.isEmpty() ? QString() : "    " + cls));
		} else if (seen.valid || (s->imageOnly && !s->gridAdopted)) {
			// An image is what is displayed here (bare image window, or an image over the grids):
			// no elevation -> show the pixel COLOUR under the cursor instead of z.
			// Read it straight from the framebuffer (the drape is unlit, so the pixel is the
			// image's true albedo). p is bottom-up display pixels, matching GetPixelData.
			vtkNew<vtkUnsignedCharArray> px;
			s->widget->renderWindow()->GetPixelData(p[0], p[1], p[0], p[1], 1, px.GetPointer());
			int r = 0, g = 0, b = 0;
			if (px->GetNumberOfTuples() >= 1 && px->GetNumberOfComponents() >= 3) {
				r = px->GetValue(0); g = px->GetValue(1); b = px->GetValue(2);
			}
			s->win->statusBar()->showMessage(
				QString("x = %1    y = %2    rgb = %3 %4 %5")
					.arg(rdX, 0, 'f', 3).arg(rdY, 0, 'f', 3)
					.arg(r).arg(g).arg(b));
		} else {
			const double truex = rdX, truey = rdY;
			// z from the full-res DATA layer (render-LOD independent). Fall back to the unprojected
			// depth z (undo base/VE actor scale zfac*ve) for surfaces with no data layer (FV mesh /
			// point cloud), and where the sample misses (off-grid / NaN). flat-2D: zsc=0 -> z 0.
			double ztrue;
			bool zknown = true;
			if (haveActive) {
				ztrue = sampleActiveZ(s, truex, truey);
				zknown = !std::isnan(ztrue);   // NaN hole in the grid -> report z = NaN, never blank
			}
			else {
				const double zsc = sceneZScale(s);
				ztrue = (zsc != 0.0) ? w[2] / zsc : 0.0;
			}
			const QString zstr = zknown ? QString::number(ztrue, 'f', 3) : QStringLiteral("NaN");
			s->win->statusBar()->showMessage(                  // true coords
				QString("x = %1    y = %2    z = %3   (VE ×%4)")
					.arg(truex, 0, 'f', 3).arg(truey, 0, 'f', 3)
					.arg(zstr).arg(activeVE(s), 0, 'f', 2));
		}
	} else {
		s->win->statusBar()->clearMessage();
	}
}

// The four view modes and THE switch between them (70_window.cpp, later in this TU).
enum { IGVIEW_3D = 0, IGVIEW_FLAT2D = 1, IGVIEW_GLOBE = 2, IGVIEW_CUBE = 3 };
static void sceneSetViewMode(Scene *s, int mode);

// ============================================================================================
//  Camera placement by AZIMUTH / ELEVATION / VISIBLE WIDTH, and a grid ROW read-out.
//  Both are shared services: the Aquamoto Cinema tab drives them from its widgets, the host
//  drives them from Julia through gmtvtk_set_view_azel_h / gmtvtk_grid_row_h (90_c_api.cpp).
//  ONE implementation each -- a script that wants "look at it from 35 degrees" and a spin box
//  that wants the same thing must not each carry their own camera maths (SACRED_LAW.md).
// ============================================================================================

// Place the camera. `azDeg` is the compass bearing the camera looks FROM (0 = from -y, i.e. the
// south edge; 90 = from +x), `elDeg` its height angle above the horizontal, `widthData` the width
// of the scene the view should span IN DATA UNITS (<= 0 keeps the current zoom), and `focusData`
// the point looked at, also in data units (null = the centre of the drawn surface). `veOrNeg > 0`
// sets the vertical exaggeration first, through the SAME door gmtvtk_apply_scene_state uses.
//
// Data units, not world: actors are drawn scaled by (xfac, 1, zfac*ve) (see applyVE), and no caller
// should have to know that. The conversion happens here, once.
void sceneSetViewAzElSpan(Scene *s, double azDeg, double elDeg, double widthData,
                          const double *focusData, double veOrNeg) {
	if (!s || !s->ren || !s->widget) return;
	// THIS FUNCTION PLACES THE CAMERA AND NOTHING ELSE. It does NOT change the window's view mode:
	// which mode a window is in is the window's own business (an Aquamoto tank is put in 3-D when it
	// opens, 75_aquamoto.cpp), and a camera setter that silently switched modes would be deciding
	// that for every caller behind its back.
	if (veOrNeg > 0.0) {
		double *vp = activeVEPtr(s);          // the ACTIVE layer's own ve, like every other VE control
		if (vp && veOrNeg != *vp) { *vp = veOrNeg; applyVE(s); }
	}
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (!cam) return;
	double b[6];
	surfGetBounds(s, b);
	double f[3] = { 0.5 * (b[0] + b[1]), 0.5 * (b[2] + b[3]), 0.5 * (b[4] + b[5]) };
	if (focusData) {
		f[0] = focusData[0] * s->xfac;
		f[1] = focusData[1];
		f[2] = focusData[2] * sceneZScale(s);
	}
	const double a = vtkMath::RadiansFromDegrees(azDeg), e = vtkMath::RadiansFromDegrees(elDeg);
	// Parallel projection: the distance sets no scale, only the clipping range, so it is simply kept
	// well outside the data. The zoom is the parallel scale below.
	double diag = std::max(1e-9, std::sqrt((b[1]-b[0])*(b[1]-b[0]) + (b[3]-b[2])*(b[3]-b[2]) +
	                                       (b[5]-b[4])*(b[5]-b[4])));
	const double dist = 4.0 * diag;
	cam->ParallelProjectionOn();
	cam->SetFocalPoint(f);
	cam->SetPosition(f[0] + dist * std::sin(a) * std::cos(e),
	                 f[1] - dist * std::cos(a) * std::cos(e),
	                 f[2] + dist * std::sin(e));
	cam->SetViewUp(0.0, 0.0, 1.0);
	cam->OrthogonalizeViewUp();
	if (widthData > 0.0) {
		// vtkCamera's parallel scale is the viewport HALF-HEIGHT in world units; the widget asks for a
		// WIDTH, so divide by the render window's aspect. A width in data units is a width in world
		// units times xfac (the horizontal scale applyVE draws with).
		const int *sz = s->widget->renderWindow() ? s->widget->renderWindow()->GetSize() : nullptr;
		const double aspect = (sz && sz[1] > 0) ? double(sz[0]) / double(sz[1]) : 1.0;
		cam->SetParallelScale(std::max(1e-9, widthData * s->xfac / (2.0 * aspect)));
	}
	s->ren->ResetCameraClippingRange();
	if (s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// The window's CURRENT camera as the same three numbers, so a dialog's boxes can show where the
// mouse has just put the view instead of lying about it. Returns false when there is no camera.
bool sceneGetViewAzElSpan(Scene *s, double &azDeg, double &elDeg, double &widthData) {
	if (!s || !s->ren || !s->widget) return false;
	vtkCamera *cam = s->ren->GetActiveCamera();
	if (!cam) return false;
	double p[3], f[3];
	cam->GetPosition(p);
	cam->GetFocalPoint(f);
	const double dx = p[0] - f[0], dy = p[1] - f[1], dz = p[2] - f[2];
	const double horiz = std::sqrt(dx * dx + dy * dy);
	azDeg = vtkMath::DegreesFromRadians(std::atan2(dx, -dy));
	elDeg = vtkMath::DegreesFromRadians(std::atan2(dz, std::max(1e-12, horiz)));
	const int *sz = s->widget->renderWindow() ? s->widget->renderWindow()->GetSize() : nullptr;
	const double aspect = (sz && sz[1] > 0) ? double(sz[0]) / double(sz[1]) : 1.0;
	const double xfac = (s->xfac != 0.0) ? s->xfac : 1.0;
	widthData = 2.0 * aspect * cam->GetParallelScale() / xfac;
	return true;
}

// One ROW of the window's active data layer, as (x, z) in DATA units: the z values along the grid
// row nearest `yData`, for the x range [x0, x1] (pass x1 <= x0 for "to the east edge"). This is the
// layer the hover readout reads (Scene::gridZ, refreshed by every cube-layer / Aquamoto slice
// switch), so a profile taken here always describes the slice on screen. Returns false when the
// window carries no data layer.
bool sceneGridRowSeries(Scene *s, double yData, double x0, double x1,
                        std::vector<double> &xs, std::vector<double> &zs) {
	xs.clear(); zs.clear();
	if (!s || s->gridZ.empty() || s->gnx < 2 || s->gny < 1) return false;
	const double dx = (s->gx1 - s->gx0) / double(s->gnx - 1);
	const double dy = (s->gny > 1) ? (s->gy1 - s->gy0) / double(s->gny - 1) : 0.0;
	int iy = (dy != 0.0) ? int(std::lround((yData - s->gy0) / dy)) : 0;
	iy = std::max(0, std::min(s->gny - 1, iy));
	const double xa = std::max(s->gx0, x0);
	const double xb = (x1 > x0) ? std::min(s->gx1, x1) : s->gx1;
	int ia = int(std::floor((xa - s->gx0) / dx)), ib = int(std::ceil((xb - s->gx0) / dx));
	ia = std::max(0, std::min(s->gnx - 1, ia));
	ib = std::max(ia, std::min(s->gnx - 1, ib));
	xs.reserve(size_t(ib - ia + 1));
	zs.reserve(size_t(ib - ia + 1));
	for (int ix = ia; ix <= ib; ++ix) {                       // gridZ read where it lies (GridZ::at)
		xs.push_back(s->gx0 + ix * dx);
		zs.push_back(double(s->gridZ.at(ix, iy)));
	}
	return xs.size() >= 2;
}
