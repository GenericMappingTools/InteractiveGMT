static vtkSmartPointer<vtkTexture> makeSkyEnv(double gain = 1.0) {
	const int W = 1024, H = 512;
	const double sunAz = 0.62, sunEl = 0.40;     // sun direction (fraction of 2pi / pi)
	const double sunCx = sunAz * W, sunCy = (1.0 - sunEl) * H, sunR = 70.0;
	vtkNew<vtkImageData> sky;
	sky->SetDimensions(W, H, 1);
	sky->AllocateScalars(VTK_FLOAT, 3);
	float *px = static_cast<float*>(sky->GetScalarPointer());
	for (int y = 0; y < H; ++y) {
		double v = double(y) / (H - 1);          // 0 top .. 1 bottom
		double up = 1.0 - v;                      // 0 horizon-ish .. 1 zenith
		// sky above the mid-line, ground below
		double r, g, b;
		if (up > 0.5) {                           // sky: zenith -> horizon
			double t = (up - 0.5) * 2.0;          // 0 horizon .. 1 zenith
			r = 0.55 + 0.85 * t; g = 0.62 + 1.05 * t; b = 0.78 + 1.35 * t;
		} else {                                  // ground: horizon -> nadir
			double t = up * 2.0;                  // 0 nadir .. 1 horizon
			r = 0.20 + 0.30 * t; g = 0.18 + 0.30 * t; b = 0.16 + 0.32 * t;
		}
		for (int x = 0; x < W; ++x) {
			double rr = r, gg = g, bb = b;
			double dx = x - sunCx, dy = y - sunCy;
			double d = std::sqrt(dx*dx + dy*dy);
			if (d < sunR * 3.0) {                 // soft sun glow + hot core
				double s = std::exp(-(d*d) / (2.0 * sunR * sunR));
				rr += 6.0 * s; gg += 5.6 * s; bb += 4.8 * s;
			}
			*px++ = float(rr * gain); *px++ = float(gg * gain); *px++ = float(bb * gain);
		}
	}
	vtkSmartPointer<vtkTexture> env = vtkSmartPointer<vtkTexture>::New();
	env->SetInputData(sky);
	env->SetColorModeToDirectScalars();
	env->MipmapOn();
	env->InterpolateOn();
	env->UseSRGBColorSpaceOff();
	return env;
}

// GMT gmt_illuminate() port (gmt_support.c): modulate a CPT colour by a hillshade INTENSITY in
// [-1,1] exactly the way grdimage does — in HSV space, preserving hue. Positive intensity lightens
// (slope faces the sun), negative darkens (slope in shade), 0 leaves the colour untouched. GMT
// defaults: COLOR_HSV_MAX_S 0.1, MIN_S 1.0, MAX_V 1.0, MIN_V 0.3. rgb in/out are 0..1.
static void gmtIlluminate(double intensity, double *rgb) {
	if (intensity == 0.0) return;
	if (intensity >  1.0) intensity =  1.0;
	if (intensity < -1.0) intensity = -1.0;
	double hsv[3]; vtkMath::RGBToHSV(rgb, hsv);
	double s = hsv[1], v = hsv[2];
	if (intensity > 0.0) {                            // lighten toward low-saturation white
		const double di = 1.0 - intensity;
		if (s != 0.0) s = di * s + intensity * 0.1;   // COLOR_HSV_MAX_S
		v = di * v + intensity * 1.0;                 // COLOR_HSV_MAX_V
	}
	else {                                            // darken toward grey
		const double di = 1.0 + intensity;
		if (s != 0.0) s = di * s - intensity * 1.0;   // COLOR_HSV_MIN_S
		v = di * v - intensity * 0.3;                 // COLOR_HSV_MIN_V
	}
	hsv[1] = s < 0.0 ? 0.0 : (s > 1.0 ? 1.0 : s);
	hsv[2] = v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
	vtkMath::HSVToRGB(hsv, rgb);
}

// ============================================================================
// ONE relief-shade source of truth. The 3-D surface mapper (hillshadeMapper) AND the flat 2-D
// image bake (bakeLayerRGBA) BOTH call applyReliefShade so the SAME grid + sun produces the SAME
// colours whether drawn as a warped surface or a flat picture. Never fork this maths again.
//   (A) Lambert   (hillGrd == false): CPT(z) * (ambient + (1-ambient)*max(0, n'·L)), darken-only,
//                 with the normal VE-corrected onto the displayed relief (n.x/xfac, n.y, n.z/(zfac·ve)).
//   (B) grdimage  (hillGrd == true):  gmt_illuminate(CPT(z), (2/Ï€)·atan(gain·(n·Lg − Lgz))), the GMT
//                 grdimage -I look from the TRUE-coord z-gradient normal (VE-independent).
// ============================================================================
// --- the Hillshade tool's externally-computed reflectance -------------------------------------
// Present only while an illumination model from View > "Illumination (Hillshade)…" is loaded.
// Sampled by WORLD position so every consumer (surface, LOD tile, flat bake, Aquamoto) reads the
// same grid through the same call, whatever its own resolution or point ordering.
static inline bool haveExternShade(const ExternShade &e) {
	return e.nx > 1 && e.ny > 1 && (int)e.inten.size() == e.nx * e.ny;
}
static inline bool haveExternShade(const Scene *s) {
	return s && haveExternShade(s->shadeIn);
}
// A side's METHOD-1 PICTURE (ExternShade::rgb).
static inline bool haveExternRGB(const ExternShade &e) {
	return e.nx > 1 && e.ny > 1 && e.rgb.size() == (size_t)e.nx * e.ny * 3;
}
// Forget the loaded model. Any Shading-dock control that AIMS or STYLES the light (sun azimuth /
// elevation, the four relief looks) calls this first: asking the dock for a different light means
// the user wants the dock's own light back, so the control must bite instead of sitting inert
// under a baked GMT reflectance (SACRED_LAW: a shared control never becomes a no-op). The caller
// re-runs applyShading itself.
static ExtraObj *activeExtraOf(Scene *s);                   // 50_scene.cpp: the active grid, when an extra
static inline void dropExternShade(Scene *s) {
	if (!s) return;
	// …and the ACTIVE extra's own reflectance (ExtraObj::shadeIn), when the dock is working on one.
	// In ADDITION to the window's two, never instead: the tank's looks are set at file open while its
	// companion grids are still the active layer, and skipping the window's slots then changed the
	// tank's light (measured on the pixel baseline).
	if (ExtraObj *X = activeExtraOf(s)) {         // another grid is the target: ITS light only
		X->shadeIn = ExternShade();
		activeLook(s).noShade = false;
		return;
	}
	s->shadeIn     = ExternShade();
	s->shadeInLand = ExternShade();   // both sides, or the dock would move one image and not the other
	activeLook(s).noShade = false;   // asking for a light ends "Remove illumination" on THAT layer
}
// …the same, for ONE Aquamoto side. An Aquamoto layer's two sides each hold their own reflectance,
// so a method chosen for one side replaces THAT side's model and must leave the other's standing.
// `side`: 1 = LAND (the static bathymetry), anything else = WATER (the live stage). `noShade` is the
// window's, not a side's, so it is cleared here too: asking for a light ends "Remove illumination".
static inline void dropExternShadeSide(Scene *s, int side) {
	if (!s) return;
	((side == 1) ? s->shadeInLand : s->shadeIn) = ExternShade();
	activeLook(s).noShade = false;
}
// Reflectance at TRUE-coord (x,y), or NaN outside the grid / on a NaN node.
// Deliberately NOT longitude-aware: a reflectance arrives already in the frame of the grid it lights
// (hillshade.jl rolls a GMT module's re-wrapped output back before pushing it), so a wrap-around
// retry here would only be a second, sampler-side opinion about the same question — and one that
// changes how EVERY model is sampled, including the ones that were never in the wrong frame.
static inline double externShadeAt(const ExternShade &e, double x, double y) {
	// sampleGrid's bilinear rule, on the 1-byte grid (column-major, as it was pushed)
	const int nx = e.nx, ny = e.ny;
	if (nx < 2 || ny < 2 || (int)e.inten.size() != nx * ny) return std::numeric_limits<double>::quiet_NaN();
	const double dx = (e.x1 - e.x0) / (nx - 1), dy = (e.y1 - e.y0) / (ny - 1);
	if (dx == 0.0 || dy == 0.0) return std::numeric_limits<double>::quiet_NaN();
	const double fx = (x - e.x0) / dx, fy = (y - e.y0) / dy;
	if (!(fx >= 0.0 && fy >= 0.0 && fx <= nx - 1 && fy <= ny - 1)) return std::numeric_limits<double>::quiet_NaN();
	const int i0 = std::min((int)fx, nx - 2), j0 = std::min((int)fy, ny - 2);
	const double tx = fx - i0, ty = fy - j0;
	const int8_t *q = e.inten.data();
	const int8_t q00 = q[(size_t)i0 * ny + j0],       q10 = q[(size_t)(i0 + 1) * ny + j0];
	const int8_t q01 = q[(size_t)i0 * ny + j0 + 1],   q11 = q[(size_t)(i0 + 1) * ny + j0 + 1];
	if (q00 == -128 || q10 == -128 || q01 == -128 || q11 == -128) return std::numeric_limits<double>::quiet_NaN();
	return e.iscale * ((1-tx)*(1-ty)*q00 + tx*(1-ty)*q10 + (1-tx)*ty*q01 + tx*ty*q11);
}
// THE ONE WRITER of an intensity grid: n floats in, one byte per node kept (see ExternShade::inten).
static inline void externShadeLoad(ExternShade &e, const float *v, size_t n) {
	float amax = 0.0f;
	for (size_t k = 0; k < n; ++k) if (!std::isnan(v[k])) amax = std::max(amax, std::fabs(v[k]));
	e.iscale = (amax > 0.0f) ? amax / 127.0f : 1.0f;
	e.inten.resize(n);
	for (size_t k = 0; k < n; ++k)
		e.inten[k] = std::isnan(v[k]) ? (int8_t)-128 : (int8_t)std::lround(v[k] / e.iscale);
}
static inline double externShadeAt(const Scene *s, double x, double y) {
	return externShadeAt(s->shadeIn, x, y);
}

// EACH LAYER IS LIT BY ITS OWN REFLECTANCE AND BY NOTHING ELSE. `layer` is a Scene Objects name
// ("" = the base surface); the answer is true only when the loaded reflectance was computed FOR that
// layer. Every consumer of the extern shade asks this first, so illuminating one grid can no longer
// change how any other grid in the window is drawn (2026-09-07: reported as layer0's illumination
// changing when another layer arrived). A reflectance with no owner (an older state) belongs to the
// base surface, which is where the single-layer windows that predate this always applied it.
static inline bool externShadeOwns(const Scene *s, const std::string &layer) {
	if (!s || !haveExternShade(s->shadeIn)) return false;
	return s->shadeIn.owner.empty() ? layer.empty() : (s->shadeIn.owner == layer);
}

// The Scene Objects name of the layer an actor belongs to: an extra by its own name, anything else
// (the base surface and every LOD tile of it) the base's. ONE resolver, so "which layer is this
// actor?" has one answer wherever it is asked.
static inline std::string layerNameOfActor(Scene *s, vtkActor *a) {
	const int idx = a ? extraIndexOfActor(s, a) : -1;
	return (idx >= 0) ? s->extras[idx].name : s->surfName;
}

// THE REFLECTANCE THAT LIGHTS THIS ACTOR'S LAYER, or null. A grid extra reads ITS OWN slot
// (ExtraObj::shadeIn) and nothing else; the base reads the window's slot, when it was computed for
// the base. An extra used to read the window's slot whenever it carried the extra's name — the same
// slot that is the TANK's water light in an Aquamoto window, so the two overwrote each other.
static inline const ExternShade *externShadeOfActor(Scene *s, vtkActor *a) {
	const int idx = a ? extraIndexOfActor(s, a) : -1;
	if (idx >= 0) {
		const ExternShade &X = s->extras[idx].shadeIn;
		return haveExternShade(X) ? &X : nullptr;
	}
	return externShadeOwns(s, s->surfName) ? &s->shadeIn : nullptr;
}

struct ReliefLight {
	double Lx, Ly, Lz;          // sun dir, lit convention (Lambert / PBR key light)
	double LxG, LyG, LzG;       // sun dir, grdimage (inverted elevation)
	double fx, fz, fzRef;       // normal-correction: 1/xfac, 1/(zfacShade·ve), 1/zfacShade (ve = 1)
	double amb, gain, twoOverPi;
	bool   grd;
	double rough, metal, keyI, fillI;   // PBR bake: roughness, metalness, key + fill light intensity
	double baseF0;                      // PBR bake: dielectric reflectance at normal incidence, from the IOR
	double Gx, Gy, Gz, gizI;            // PBR bake: the gizmo's own scene light (gizI 0 = none / switched off)
	bool   tone;                        // PBR bake: NeutralPBR tone mapping (Scene::bakeTone)
};

// THE REST OF METHOD 1's LIGHT RIG, read off the live renderer objects so the CPU bake is lit by the
// same lights the VTK render is. The key (sun) and the headlight fill are already in ReliefLight; the
// third light is the gizmo's (20_gizmo.cpp enableGizmo: a directional scene light at 1.4, brighter
// than the sun), which is on whenever the gizmo exists and cast shadows is off. Only READ here.
static void reliefLightRig(Scene *s, double ior, ReliefLight &L, bool shadows, bool tone) {
	const double r = (ior > 0.0) ? (ior - 1.0) / (ior + 1.0) : 0.2;
	L.baseF0 = r * r;                                        // vtkProperty::ComputeReflectanceFromIOR
	L.Gx = 0.0;  L.Gy = 0.0;  L.Gz = 1.0;  L.gizI = 0.0;
	L.tone = tone;
	// Method 1 mutes the gizmo's light while cast shadows are on (applyShading), because it would
	// flood them. The bake's own shadows get the same rig.
	if (!s || shadows || !s->giz || !s->giz->light || !s->giz->light->GetSwitch()) return;
	double p[3], f[3];
	s->giz->light->GetPosition(p);
	s->giz->light->GetFocalPoint(f);
	double d[3] = { p[0] - f[0], p[1] - f[1], p[2] - f[2] };
	const double len = std::sqrt(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]);
	if (!(len > 0.0)) return;
	L.Gx = d[0] / len;  L.Gy = d[1] / len;  L.Gz = d[2] / len;
	L.gizI = s->giz->light->GetIntensity();
}
// ...with method 7's own switches, for every bake but method 1's on a volume.
static void reliefLightRig(Scene *s, double ior, ReliefLight &L) {
	reliefLightRig(s, ior, L, s && s->bakeShadows, s ? s->bakeTone : true);
}
// `ve` is THE LAYER BEING SHADED's own exaggeration (ExtraObj::ve, or Scene::ve for the base), never
// a window-wide one: a grid drawn at its own VE has to be lit at that same VE or its slopes get
// corrected by a number belonging to a different layer.
// `zfac` is THIS layer's own axis mapping (sceneZRefFor over its own z range) and `ve` its own
// exaggeration, so the normal correction describes the relief exactly AS DRAWN -- which, the VE being
// defined against the displayed dimensions, is also the relief the eye sees. One pair, one layer.
static ReliefLight makeReliefLight(Scene *s, const LayerShade &lk, double zfac, double ve) {
	ReliefLight L;
	const double az  = lk.lightAz * vtkMath::Pi() / 180.0;
	const double el  = lk.lightEl * vtkMath::Pi() / 180.0;
	L.Lx = std::sin(az) * std::cos(el);  L.Ly = std::cos(az) * std::cos(el);  L.Lz = std::sin(el);
	const double elG = (90.0 - lk.lightEl) * vtkMath::Pi() / 180.0;   // grdimage inverts elevation
	L.LxG = std::sin(az) * std::cos(elG); L.LyG = std::cos(az) * std::cos(elG); L.LzG = std::sin(elG);
	L.fx    = (s->xfac != 0.0) ? 1.0 / s->xfac : 1.0;
	L.fz    = (zfac * ve != 0.0) ? 1.0 / (zfac * ve) : 1.0;
	L.fzRef = (zfac != 0.0) ? 1.0 / zfac : 1.0;            // same, at the reference VE (ve = 1)
	L.amb = lk.hillAmbient;  L.gain = lk.hillGain;  L.twoOverPi = 2.0 / vtkMath::Pi();  L.grd = lk.hillGrd;
	L.rough = lk.roughness < 0.05 ? 0.05 : lk.roughness;   // clamp so the GGX lobe stays finite
	L.metal = lk.metallic < 0.0 ? 0.0 : (lk.metallic > 1.0 ? 1.0 : lk.metallic);
	L.keyI = s->lightIntensity;  L.fillI = s->fillIntensity;
	reliefLightRig(s, lk.ior, L);
	return L;
}

// A data-space normal turned into the normal of the relief AS DRAWN. THE one place that conversion
// happens, and every look goes through it — because a relief shade computed from the raw data-space
// normal is UNIT-DEPENDENT: the same terrain in degrees and in metres has wildly different dz/dx, so
// it shaded completely differently (a reprojected grid's land saturated to flat white while the very
// same data in degrees beside it shaded correctly). What the user sees is the drawn surface, so that
// is what gets shaded — and the drawn surface is unit-free by construction (Scene::ve / sceneZRef).
// `withVE` = follow the user's exaggeration slider (Lambert does, by design); false = the reference
// exaggeration, so the look stays VE-independent as documented, without being unit-dependent.
static inline void reliefDrawnNormal(const ReliefLight &L, const double nv[3], bool withVE, double o[3]) {
	o[0] = nv[0] * L.fx;
	o[1] = nv[1];
	o[2] = nv[2] * (withVE ? L.fz : L.fzRef);
	const double len = std::sqrt(o[0]*o[0] + o[1]*o[1] + o[2]*o[2]);
	if (len > 0.0) { o[0] /= len; o[1] /= len; o[2] /= len; }
}

// METHOD 7: method 1's picture computed on the CPU, per flat-image pixel, from the data-space normal
// nv. rgb is 0..1, the albedo in and the shaded colour out.
//
// IT IS VTK 9.6's OWN PBR FRAGMENT SHADER, TERM FOR TERM — not a lookalike Cook-Torrance. The
// sources are vtkOpenGLPolyDataMapper.cxx (ReplaceShaderLight), glsl/vtkPBRFunctions.glsl and
// vtkToneMappingPass.cxx (NeutralPBR). The first version of this bake was a textbook BRDF with its
// own fill and a 0.12 ambient floor, and it differed from the render in every stage, which is why
// it looked nothing like method 1:
//   * ALBEDO. VTK takes the CPT colour as LINEAR light ("VTK colors are expressed in linear color
//     space") and gamma-encodes the result, pow(1/2.2). The old bake stayed in screen values with no
//     encode, so it came out much darker and more saturated than the render.
//   * DIFFUSE is Lambert's albedo/PI, times (1 - F) * (1 - metallic). The old one had no 1/PI.
//   * SPECULAR is GGX D * the height-correlated Smith visibility * Schlick F with VTK's F90 (specular
//     occlusion) and HdL, not V·H and the separable Smith G over 4·NdV·NdL.
//   * THE LIGHTS are method 1's rig as the renderer holds it: the key (sun), the HEADLIGHT fill
//     (L = V: straight down in a top-down map; VTK passes HdL = 1 for it), and the gizmo's own 1.4
//     scene light whenever it is switched on (reliefLightRig). The old bake had a hemispherical fill
//     and an invented ambient floor instead, and no gizmo light, which is the brightest of the three.
//   * THE NORMAL is the relief AS DRAWN, at the window's own VE: the actor is scaled by
//     (xfac, 1, zfac*ve) and VTK's normal matrix carries exactly that onto the mesh normals.
//   * TONE. Method 1 draws through the NeutralPBR tone-mapping pass (on by default; the pass
//     linearises the frame, compresses the highlights with a slight desaturation, and re-encodes),
//     so the same curve is the last stage here. SSAO, FXAA and the IBL sky are screen/environment
//     passes this bake has no scene for; with IBL off (the default) method 1 has no environment term
//     either, so there is nothing to stand in for it.
//   * TONE, OCCLUSION AND SHADOWS follow method 1's three passes, from method 7's own switches
//     (Scene::bakeTone/bakeAO/bakeShadows). `ao` and `sunVis` come from reliefOcclusion, computed
//     over the grid. VTK's order is: shader output gamma-encoded, SSAO multiplies that, and the tone
//     pass linearises it again, so with tone mapping on the occlusion reaches the radiance as ao^2.2.
//     With tone mapping off it multiplies the encoded colour. A shadowed pixel loses the sun only;
//     the headlight and the gizmo light still reach it, as in method 1's shadow-map pass.
// A 2-D map is viewed straight down, so V = +Z.
static inline void applyPBRShade(const ReliefLight &L, const double nvRaw[3], double rgb[3],
                                 double ao = 1.0, double sunVis = 1.0) {
	double N[3];
	reliefDrawnNormal(L, nvRaw, /*withVE=*/true, N);
	auto clampd = [](double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); };
	const double NdV = clampd(N[2], 1e-5, 1.0);                           // V = +Z
	const double rough = L.rough, met = L.metal;
	const double recPI = 1.0 / vtkMath::Pi();
	double alb[3], F0[3], F90[3];
	for (int i = 0; i < 3; ++i) {
		alb[i] = clampd(rgb[i], 0.0, 1.0);
		F0[i]  = L.baseF0 + (alb[i] - L.baseF0) * met;                    // mix(baseF0, albedo, metallic)
	}
	// Specular occlusion: an F0 under 2% loses its grazing lobe; edgeTint is VTK's default white.
	const double f90 = clampd((F0[0] + F0[1] + F0[2]) * (50.0 * 0.33), 0.0, 1.0);
	for (int i = 0; i < 3; ++i) F90[i] = f90 + (1.0 - f90) * met;
	// D_GGX and V_SmithCorrelated exactly as vtkPBRFunctions.glsl writes them (the latter takes
	// roughness^2 as its a2, which is VTK's convention and is kept so the lobe is VTK's lobe).
	const double a  = rough * rough, a2 = a * a;
	double Lo[3] = { 0.0, 0.0, 0.0 };
	auto addLight = [&](double NdH, double NdL, double HdL, double radiance) {
		if (!(radiance > 0.0)) return;
		const double d    = (NdH * a2 - NdH) * NdH + 1.0;
		const double D    = a2 / (vtkMath::Pi() * d * d);
		const double ggxV = NdL * std::sqrt(a + NdV * (NdV - a * NdV));
		const double ggxL = NdV * std::sqrt(a + NdL * (NdL - a * NdL));
		const double Vis  = 0.5 / (ggxV + ggxL);
		const double fw   = std::pow(1.0 - HdL, 5.0);
		for (int i = 0; i < 3; ++i) {
			const double F    = F0[i] + (F90[i] - F0[i]) * fw;
			const double spec = D * Vis * F;
			const double diff = (1.0 - met) * (1.0 - F) * alb[i] * recPI;
			Lo[i] += radiance * (diff + spec) * NdL;
		}
	};
	auto addDirectional = [&](double lx, double ly, double lz, double radiance) {
		double H[3] = { lx, ly, lz + 1.0 };                                // normalize(V + L), V = +Z
		const double hl = std::sqrt(H[0]*H[0] + H[1]*H[1] + H[2]*H[2]);
		if (hl > 0.0) { H[0] /= hl; H[1] /= hl; H[2] /= hl; }
		const double HdL = clampd(H[0]*lx + H[1]*ly + H[2]*lz, 1e-5, 1.0);
		const double NdL = clampd(N[0]*lx + N[1]*ly + N[2]*lz, 1e-5, 1.0);
		const double NdH = clampd(N[0]*H[0] + N[1]*H[1] + N[2]*H[2], 1e-5, 1.0);
		addLight(NdH, NdL, HdL, radiance);
	};
	addDirectional(L.Lx, L.Ly, L.Lz, L.keyI * sunVis);                    // the sun (0 in cast shadow)
	addDirectional(L.Gx, L.Gy, L.Gz, L.gizI);                             // the gizmo's light (0 = none)
	addLight(NdV, NdV, 1.0, L.fillI);                                     // the headlight: L = H = V
	ao = clampd(ao, 0.0, 1.0);
	if (!L.tone) {                                                        // no tone pass: encode, then SSAO
		for (int i = 0; i < 3; ++i)
			rgb[i] = clampd(std::pow(clampd(Lo[i], 0.0, 1.0), 1.0 / 2.2) * ao, 0.0, 1.0);
		return;
	}
	if (ao < 1.0) {                                                       // SSAO before the tone pass
		const double a = std::pow(ao, 2.2);
		for (int i = 0; i < 3; ++i) Lo[i] *= a;
	}
	// NeutralPBR (Khronos PBR Neutral), then the sRGB encode — vtkToneMappingPass verbatim.
	const double startCompression = 0.8 - 0.04, desaturation = 0.15;
	const double x = std::min(Lo[0], std::min(Lo[1], Lo[2]));
	const double offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
	double t[3] = { Lo[0] - offset, Lo[1] - offset, Lo[2] - offset };
	const double peak = std::max(t[0], std::max(t[1], t[2]));
	if (peak >= startCompression) {
		const double d = 1.0 - startCompression;
		const double newPeak = 1.0 - d * d / (peak + d - startCompression);
		const double g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
		for (int i = 0; i < 3; ++i) {
			t[i] *= newPeak / peak;
			t[i] = t[i] + (newPeak - t[i]) * g;
		}
	}
	for (int i = 0; i < 3; ++i)
		rgb[i] = std::pow(clampd(t[i], 0.0, 1.0), 1.0 / 2.2);
}

// METHOD 7's AMBIENT OCCLUSION AND CAST SHADOW, computed from the grid.
// Method 1 gets both from VTK passes that work on the rendered depth. A flat image has no depth, so
// here they are computed on the relief AS DRAWN: heights z/L.fz and horizontal distances x/L.fx, y,
// the same scaling reliefDrawnNormal gives the normal. With that, the occlusion radius is method 1's
// own number (Scene::ssaoRadius, in world units of the drawn scene) and the shadows follow the VE.
template <class ZAt>
static double gridTopZ(int nx, int ny, const ZAt &zAt) {        // highest non-NaN z; NaN if none
	double top = -std::numeric_limits<double>::infinity();
	for (int ix = 0; ix < nx; ++ix)
		for (int iy = 0; iy < ny; ++iy) {
			const double v = zAt(ix, iy);
			if (v > top) top = v;
		}
	return std::isinf(top) ? std::numeric_limits<double>::quiet_NaN() : top;
}
struct BakeOcclusion {
	bool   ao = false, shadow = false;
	double R = 0.0;          // occlusion radius, drawn units (Scene::ssaoRadius)
	double hTop = 0.0;       // highest drawn height in the grid: a shadow ray above it cannot be blocked
};
static BakeOcclusion makeBakeOcclusion(const Scene *s, const ReliefLight &L, double zTop) {
	BakeOcclusion O;
	if (!s) return O;
	O.ao = s->bakeAO && s->ssaoRadius > 0.0;
	O.R  = s->ssaoRadius;
	O.shadow = s->bakeShadows && !std::isnan(zTop);
	O.hTop = zTop / L.fz;
	return O;
}
// `zAt(ix, iy)` is the grid node's z (NaN allowed), iy counted from the south. The outputs are the two
// factors applyPBRShade takes: ao (1 = unoccluded) and sunVis (0 = the sun is blocked).
// Occlusion: horizon-based, 8 directions x 6 samples inside R. Each direction contributes how far the
// terrain rises above the pixel's own tangent plane (sin of the horizon angle minus sin of the tangent
// angle), weighted down toward R. That is the fraction of the normal's hemisphere the terrain hides,
// which is what SSAO's hemisphere samples count.
// Shadow: march from the node toward the sun, bilinear heights, step one cell growing slowly with
// distance, until the ray is above the highest point of the grid or leaves it.
template <class ZAt>
static void reliefOcclusion(const ReliefLight &L, const BakeOcclusion &O, const ZAt &zAt, int nx, int ny,
                            double dx, double dy, int ix, int iy, const double nv[3],
                            double &ao, double &sunVis) {
	ao = 1.0;  sunVis = 1.0;
	if ((!O.ao && !O.shadow) || nx < 2 || ny < 2 || dx == 0.0 || dy == 0.0) return;
	const double z0 = zAt(ix, iy);
	if (std::isnan(z0)) return;
	const double h0 = z0 / L.fz;
	const double kx = L.fx / dx, ky = 1.0 / dy;                  // drawn distance -> grid index
	const double cell = std::min(std::fabs(dx) / L.fx, std::fabs(dy));
	const double NaN = std::numeric_limits<double>::quiet_NaN();
	auto hAt = [&](double fx, double fy) -> double {             // bilinear drawn height; NaN off the grid
		if (!(fx >= 0.0 && fy >= 0.0 && fx <= nx - 1 && fy <= ny - 1)) return NaN;
		const int x0 = (int)fx, y0 = (int)fy;
		const int x1 = std::min(x0 + 1, nx - 1), y1 = std::min(y0 + 1, ny - 1);
		const double tx = fx - x0, ty = fy - y0;
		const double a = zAt(x0, y0), b = zAt(x1, y0), c = zAt(x0, y1), d = zAt(x1, y1);
		return ((a * (1.0 - tx) + b * tx) * (1.0 - ty) + (c * (1.0 - tx) + d * tx) * ty) / L.fz;
	};
	if (O.shadow && L.Lz > 0.0) {
		const double hl = std::sqrt(L.Lx * L.Lx + L.Ly * L.Ly);
		if (hl > 1e-6) {
			const double ux = L.Lx / hl, uy = L.Ly / hl, tanEl = L.Lz / hl;
			const double bias = 0.25 * cell * tanEl;                 // keeps a lit slope from shadowing itself
			double t = cell;
			for (int k = 0; k < 512; ++k) {
				const double ray = h0 + t * tanEl;
				if (ray > O.hTop) break;
				const double fx = ix + ux * t * kx, fy = iy + uy * t * ky;
				if (!(fx >= 0.0 && fy >= 0.0 && fx <= nx - 1 && fy <= ny - 1)) break;
				const double h = hAt(fx, fy);
				if (!std::isnan(h) && h > ray + bias) { sunVis = 0.0; break; }
				t += cell * (1.0 + k / 64.0);
			}
		}
	}
	if (O.ao && O.R > cell) {
		double N[3];
		reliefDrawnNormal(L, nv, /*withVE=*/true, N);
		const int ND = 8, NS = 6;
		double occ = 0.0;
		for (int d = 0; d < ND; ++d) {
			const double ang = 2.0 * vtkMath::Pi() * d / ND;
			const double cx = std::cos(ang), sy = std::sin(ang);
			const double tanT = N[2] > 1e-6 ? -(N[0] * cx + N[1] * sy) / N[2] : 0.0;
			const double sinT = tanT / std::sqrt(1.0 + tanT * tanT);
			double best = 0.0;
			for (int j = 0; j < NS; ++j) {
				const double r = O.R * (j + 0.5) / NS;
				const double h = hAt(ix + cx * r * kx, iy + sy * r * ky);
				if (std::isnan(h)) continue;
				const double dh = h - h0;
				const double sinH = dh / std::sqrt(dh * dh + r * r);
				const double w = 1.0 - (r / O.R) * (r / O.R);
				best = std::max(best, (sinH - sinT) * w);
			}
			occ += best;
		}
		ao = std::clamp(1.0 - occ / ND, 0.0, 1.0);
	}
}
// Modulate rgb (0..1, in/out) by the relief shade for a TRUE-coord surface normal nv.
// `externI`, when given, is a reflectance somebody else already computed for THIS point — the GMT
// grdgradient intensity the Hillshade tool pushes down (Scene::shadeInten, see hillshade.jl). It
// replaces the intensity this function would derive from nv; the modulation is the SAME
// gmtIlluminate() every other path ends in, which is exactly what Mirone's mex_illuminate does.
static inline void applyReliefShade(const ReliefLight &L, const double nv[3], double rgb[3],
                                    const double *externI = nullptr) {
	if (externI) { gmtIlluminate(*externI, rgb); return; }
	double c[3];
	if (!L.grd) {                                             // (A) Lambert, VE-corrected, darken-only
		reliefDrawnNormal(L, nv, /*withVE=*/true, c);
		double sh = c[0]*L.Lx + c[1]*L.Ly + c[2]*L.Lz;
		if (sh < 0.0) sh = 0.0;
		const double I = L.amb + (1.0 - L.amb) * sh;
		rgb[0] = std::min(1.0, rgb[0]*I); rgb[1] = std::min(1.0, rgb[1]*I); rgb[2] = std::min(1.0, rgb[2]*I);
		return;
	}
	reliefDrawnNormal(L, nv, /*withVE=*/false, c);             // (B) grdimage -I, VE-independent
	const double raw   = c[0]*L.LxG + c[1]*L.LyG + c[2]*L.LzG - L.LzG;   // slope-toward-sun; 0 on flat
	const double inten = L.twoOverPi * std::atan(L.gain * raw);
	gmtIlluminate(inten, rgb);
}

// ============================================================================
// DAY / NIGHT — the night side darkened, as a FACTOR on the colour a bake has already decided.
//
// It is a second modulation standing BESIDE the relief shade, never on top of its data: nothing here
// reads or writes Scene::shadeInten, the ExternShade snapshots or any Shading-dock field, so the dock
// keeps sole ownership of what it owns and the two factors simply multiply. Every call is gated on
// `s->dayNight.on`, which is false until a host asks for it — with it off, `applyDayNight` returns
// before touching anything and the bakes are bit-identical to what they were.
//
// The geometry is one dot product: the cosine of the solar zenith angle at (lon, lat), i.e. the sine
// of the sun's elevation there. WHERE THE SUN IS comes from the host (GMT.solar, the one source of
// truth this app has for that); this end only asks "how high is it here".
static inline double dayNightFactor(const Scene *s, double lon, double lat) {
	const Scene::DayNightShade &dn = s->dayNight;
	if (!dn.on) return 1.0;
	const double d2r = vtkMath::Pi() / 180.0;
	const double sinE = std::sin(lat * d2r) * std::sin(dn.sunLat * d2r) +
	                    std::cos(lat * d2r) * std::cos(dn.sunLat * d2r) *
	                    std::cos((lon - dn.sunLon) * d2r);
	const double elev = std::asin(sinE > 1.0 ? 1.0 : (sinE < -1.0 ? -1.0 : sinE)) / d2r;
	// Smoothstep across [-twilight, +twilight] of solar elevation: full day above it, `night` below,
	// and a soft band between — a hard cut reads as a drawn line rather than as dusk.
	const double w = (dn.twilight > 1e-6) ? dn.twilight : 1e-6;
	double t = (elev + w) / (2.0 * w);
	t = (t < 0.0) ? 0.0 : (t > 1.0 ? 1.0 : t);
	t = t * t * (3.0 - 2.0 * t);
	return dn.night + (1.0 - dn.night) * t;
}

// THE one place the factor is applied. `dn >= 1` is the full-daylight / feature-off case and returns
// without doing arithmetic at all, which is what makes "off" cost nothing and change nothing.
static inline void applyDayNight(double dn, double rgb[3]) {
	if (dn >= 1.0) return;
	rgb[0] *= dn;  rgb[1] *= dn;  rgb[2] *= dn;
}

// DAY / NIGHT on a textured IMAGE layer. `applyShading` deliberately leaves image extras alone —
// they are pictures, not shaded surfaces — so the factor cannot reach them through any bake. It
// reaches them here, by rewriting the texture itself. Called for every image extra on every shading
// pass; with day/night off and never used on this layer it returns on the first line.
static void dayNightImageLayer(Scene *s, ExtraObj &ex) {
	if (!ex.isImage || !ex.tex) return;
	if (!s->dayNight.on) {
		// Put the picture back exactly as it arrived — the copy is dropped, so nothing is kept for a
		// layer that is not being darkened.
		if (ex.dnPristine) {
			ex.tex->SetInputData(ex.dnPristine);
			ex.tex->Modified();
			ex.dnPristine = nullptr;
		}
		return;
	}
	if (!ex.dnPristine) {
		ex.dnPristine = vtkImageData::SafeDownCast(ex.tex->GetInput());
		if (!ex.dnPristine) return;
	}
	vtkImageData *src = ex.dnPristine;
	vtkUnsignedCharArray *sa = vtkUnsignedCharArray::SafeDownCast(src->GetPointData()->GetScalars());
	if (!sa) return;
	int dims[3];  src->GetDimensions(dims);
	const int W = dims[0], H = dims[1], nc = sa->GetNumberOfComponents();
	// 3+ bands = colour; 1 band = a grey picture kept at one byte per pixel (its value IS its grey, so
	// darkening the value darkens the colour). 2 bands (grey + alpha) likewise on the first.
	if (W < 1 || H < 1 || nc < 1) return;
	const int ncol = std::min(nc, 3) == 2 ? 1 : std::min(nc, 3);   // colour channels to darken
	vtkNew<vtkImageData> dst;
	dst->DeepCopy(src);
	vtkUnsignedCharArray *da = vtkUnsignedCharArray::SafeDownCast(dst->GetPointData()->GetScalars());
	if (!da) return;
	// Texel -> true coords across the layer's own footprint. Row 0 is the SOUTH edge: that is the
	// tcoord convention the image plane is built with (by0 at v = 0), so this reads the same way up
	// as the picture is drawn.
	const double dx = (W > 1) ? (ex.bx1 - ex.bx0) / (W - 1) : 0.0;
	const double dy = (H > 1) ? (ex.by1 - ex.by0) / (H - 1) : 0.0;
	vtkSMPTools::For(0, H, [&](int jBeg, int jEnd) {
	for (int j = jBeg; j < jEnd; ++j) {
		const double lat = ex.by0 + j * dy;
		unsigned char *row = da->GetPointer((vtkIdType)j * W * nc);
		for (int i = 0; i < W; ++i) {
			const double f = dayNightFactor(s, ex.bx0 + i * dx, lat);
			if (f >= 1.0) continue;
			unsigned char *p = row + (vtkIdType)i * nc;
			for (int c = 0; c < ncol; ++c) p[c] = (unsigned char)(p[c] * f + 0.5);
		}
	}
	});
	ex.tex->SetInputData(dst);
	ex.tex->Modified();
}

// ============================================================================
// Flat illuminated IMAGE bake (3-D-cube layer scrubbing). A cube layer is drawn as a flat quad
// carrying a hillshade texture instead of a warped surface (see gmtvtk_show_layer_image_h,
// 90_c_api.cpp). The SAME illumination the 3-D relief uses is baked per texture pixel here, honouring
// the SAME Shading-dock toggles (useHillshade master, hillGrd = grdimage vs Lambert, az/el/gain/
// ambient) so the dock drives a cube layer exactly like a surface — the only difference is the result
// is written into the drape texture (rebakeLayerImage) rather than a per-vertex colour array.
// Cast-shadows does NOT apply (a flat plane has no relief to self-shadow); it stays 3-D-only.
// ============================================================================

// Cap the baked texture to this many pixels. A cube layer's hillshade is a screen picture, never
// larger than a display needs, so a heavy cube subsamples to here — the per-layer bake cost is then
// bounded no matter how big the grid is (the full-res z still lives in s->gridZ for the readout).
static const size_t kLayerTexMaxPix = 1500000;

// Pick the baked texture size (txW,txH) for a grid of nx*ny — the grid size, subsampled uniformly
// (aspect preserved) once it exceeds kLayerTexMaxPix.
static void layerTexSize(int nx, int ny, int &txW, int &txH) {
	txW = nx; txH = ny;
	const double npix = (double)nx * ny;
	if (npix > (double)kLayerTexMaxPix) {
		const double sc = std::sqrt((double)kLayerTexMaxPix / npix);
		txW = std::max(2, (int)std::lround(nx * sc));
		txH = std::max(2, (int)std::lround(ny * sc));
	}
}

// Bake a txW*txH RGBA texture (row 0 = south, matching the drape origin) from grid z, a CPT and the
// scene's shading state. The CPT is discretized into a 1024-entry table ONCE (per-pixel
// vtkColorTransferFunction::GetColor was the cube-scrub stall). Grid is subsampled to the texture
// size (nearest) but the slope uses full-res neighbours so the hillshade stays crisp. Colour per
// pixel follows the Shading dock, mirroring hillshadeMapper. In flat-image mode the two Hillshade
// boxes are the ONLY illumination control (PBR lights don't touch a baked texture); with BOTH off
// the image is drawn as plain CPT colour, no shade — a deliberately available "flat map" look.
//   * hillshade OFF + litBake   -> PBR (C): CPU Cook-Torrance, the lit-surface look (applyPBRShade).
//   * hillshade OFF + !litBake  -> plain CPT(z), no shade.
//   * useHillshade + hillGrd    -> grdimage (B): data-gradient normal, atan soft-clip, gmt_illuminate.
//   * useHillshade + !hillGrd   -> Lambert (A): CPT(z) * (ambient + (1-ambient)*max(0, n.L)),
//                                  darken-only. Uses the DATA-space normal (VE-independent — a flat
//                                  image has no displayed relief to VE-correct onto, unlike the 3-D
//                                  surface Lambert).
// NaN z -> the Preferences NaN fill colour (opaque). Bakes an arbitrary TRUE-coord WINDOW [wx0,wx1]x[wy0,wy1] of the grid (the
// whole extent for the base texture, a zoomed sub-rectangle for the detail tile), so the same code
// serves both the full-map bake and the hi-res zoom refine. This loop IS the cost of a layer switch /
// relight / zoom refine: no VTK geometry.
// `baseRGBA` (optional, node-resolution nx*ny*4, row-major row0=south) overrides the CPT lookup: when
// given, each pixel's ALBEDO is the host composite (e.g. Aquamoto's dry/wet blend) instead of CPT(z),
// and everything else — the SAME gradient, normal and applyReliefShade/applyPBRShade — is identical.
// This is how the tsunami shades through the ONE bake function instead of a fork; grids pass nullptr.
static AquaSideShade snapshotShade(Scene *s);                          // below
static ReliefLight makeReliefLightSide(Scene *s, const AquaSideShade &a, double zfac);  // below
// `sideA` / `sideE` (optional, an Aquamoto side): bake with THAT side's own light and look and the
// reflectance loaded on THAT side, instead of the window's look and the base's reflectance. A
// tsunami side is lit by this very function, the plain grid's, from its own surface — never by a
// loop of its own (SACRED_LAW.md). Omitted, the bake is exactly what it always was.
static void bakeLayerRGBA(Scene *s, const float *z, int nx, int ny, double gx0, double gy0,
                          double dx, double dy, vtkColorTransferFunction *ctf, double lo, double hi,
                          double wx0, double wx1, double wy0, double wy1,
                          int txW, int txH, std::vector<unsigned char> &out,
                          const unsigned char *baseRGBA = nullptr,
                          int zlayout = 0,     // z layout: 0 = "BCB" (s->gridZ), !=0 = a caller's "TRB" buffer
                          const AquaSideShade *sideA = nullptr, const ExternShade *sideE = nullptr,
                          double sideZfac = 0.0) {   // the side's OWN axis mapping (0 = the window's)
	out.assign((size_t)txW * txH * 4, 0);
	if ((!ctf && !baseRGBA) || dx == 0.0 || dy == 0.0) return;
	// discretize the CPT once (skipped when a host composite supplies the albedo); grows with the CPT's
	// nodes exactly as makeGridCTF's own table does, so a class palette keeps one colour per class here too
	const int NT = ctf ? std::max(1024, 8 * ctf->GetSize()) : 1024;
	std::vector<unsigned char> tbl(baseRGBA ? 0 : (size_t)NT * 3);
	if (!baseRGBA) {
		const double span = (hi > lo) ? (hi - lo) : 1.0;
		double c[3];
		for (int i = 0; i < NT; ++i) {
			ctf->GetColor(lo + span * i / (NT - 1), c);
			tbl[3*i+0] = (unsigned char)(c[0]*255.0+0.5);
			tbl[3*i+1] = (unsigned char)(c[1]*255.0+0.5);
			tbl[3*i+2] = (unsigned char)(c[2]*255.0+0.5);
		}
	}
	const double invspan = (hi > lo) ? (NT - 1) / (hi - lo) : 0.0;
	const bool   hill  = sideA ? sideA->useHillshade : s->look.useHillshade;
	const bool   pbr   = !hill && (sideA ? sideA->litBake : s->look.litBake);   // flat PBR bake (method 7)
	// Hillshade tool: GMT-computed reflectance — consumed only when it is THIS layer's own. This bake
	// paints the BASE surface's drape (its callers pass s->gridZ), so the owner asked about is the base.
	// An Aquamoto side consumes its OWN side's reflectance, whatever its look.
	const bool   ext   = sideA ? (sideE && haveExternShade(*sideE)) : externShadeOwns(s, s->surfName);
	const bool   shade = hill || pbr || (sideA && ext);           // any per-pixel shade (hillshade or PBR)
	// the BASE relief's own look, own axis mapping (Scene::zfac) and own VE -- or the side's own light
	const ReliefLight L = sideA ? makeReliefLightSide(s, *sideA, sideZfac) : makeReliefLight(s, s->look, s->zfac, s->ve);
	const GridLay zlay = gridLay(nx, ny, zlayout);                               // THE layout resolver (10_geometry.cpp)
	auto Zc = [&](int ix, int iy) -> double { return zlay.at(z, ix, iy); };
	auto clampi = [](int v, int hi2) { return v < 0 ? 0 : (v > hi2 ? hi2 : v); };
	// Method 7's occlusion and cast shadows (reliefOcclusion). The shadow march needs the grid's top.
	double zTop = std::numeric_limits<double>::quiet_NaN();
	if (pbr && s->bakeShadows) zTop = gridTopZ(nx, ny, [&](int ix, int iy) { return Zc(ix, iy); });
	const BakeOcclusion occ = pbr ? makeBakeOcclusion(s, L, zTop) : BakeOcclusion();
	// Per-row parallel: every output row is a disjoint slice of `out`, and every read (z, tbl LUT,
	// light L) is shared read-only, so no locks. vtkSMPTools runs on VTK's SMP backend (TBB here).
	vtkSMPTools::For(0, txH, [&](vtkIdType rBeg, vtkIdType rEnd) {
	for (int r = (int)rBeg; r < (int)rEnd; ++r) {
		const double ty = (txH > 1) ? wy0 + (wy1 - wy0) * r / (txH - 1) : wy0;   // row r=0 -> south
		const int iy  = clampi((int)std::lround((ty - gy0) / dy), ny - 1);
		const int iym = iy > 0 ? iy - 1 : iy, iyp = iy < ny - 1 ? iy + 1 : iy;
		for (int col = 0; col < txW; ++col) {
			const double tx = (txW > 1) ? wx0 + (wx1 - wx0) * col / (txW - 1) : wx0;
			const int ix = clampi((int)std::lround((tx - gx0) / dx), nx - 1);
			const double zc = Zc(ix, iy);
			unsigned char *p = out.data() + ((size_t)r * txW + col) * 4;
			unsigned char cr, cg, cb;
			if (baseRGBA) {                       // albedo from the host composite (node-aligned, row0=south)
				const size_t bi = ((size_t)iy * nx + ix) * 4;
				cr = baseRGBA[bi]; cg = baseRGBA[bi+1]; cb = baseRGBA[bi+2];
			} else {
				if (std::isnan(zc)) {   // paint NaN with the Preferences NaN fill colour (opaque)
					p[0] = (unsigned char)(s->nanColor[0]*255.0+0.5);
					p[1] = (unsigned char)(s->nanColor[1]*255.0+0.5);
					p[2] = (unsigned char)(s->nanColor[2]*255.0+0.5);
					p[3] = 255; continue;
				}
				int ti = (int)((zc - lo) * invspan); if (ti < 0) ti = 0; else if (ti > NT - 1) ti = NT - 1;
				const unsigned char *rgb8 = &tbl[3 * ti];
				cr = rgb8[0]; cg = rgb8[1]; cb = rgb8[2];
			}
			if (!shade) { p[0] = cr; p[1] = cg; p[2] = cb; p[3] = 255; continue; }
			// Hillshade tool: the reflectance is already known for this world position -> modulate
			// with it and skip the gradient entirely (the SAME gmtIlluminate the normal path ends in).
			if (ext) {
				const double ei = sideA ? externShadeAt(*sideE, tx, ty) : externShadeAt(s, tx, ty);
				if (!std::isnan(ei)) {
					double c[3] = { cr / 255.0, cg / 255.0, cb / 255.0 };
					applyReliefShade(L, nullptr, c, &ei);
					p[0] = (unsigned char)std::min(255.0, c[0] * 255.0 + 0.5);
					p[1] = (unsigned char)std::min(255.0, c[1] * 255.0 + 0.5);
					p[2] = (unsigned char)std::min(255.0, c[2] * 255.0 + 0.5);
					p[3] = 255; continue;
				}
			}
			// central-difference gradient (full-res neighbours), edge-clamped; NaN neighbour -> flat.
			const int ixm = ix > 0 ? ix - 1 : ix, ixp = ix < nx - 1 ? ix + 1 : ix;
			const double za = Zc(ixp, iy), zb = Zc(ixm, iy);
			const double zu = Zc(ix, iyp), zd = Zc(ix, iym);
			const double dzdx = (ixp == ixm || std::isnan(za) || std::isnan(zb)) ? 0.0 : (za - zb) / ((ixp - ixm) * dx);
			const double dzdy = (iyp == iym || std::isnan(zu) || std::isnan(zd)) ? 0.0 : (zu - zd) / ((iyp - iym) * dy);
			double n0 = -dzdx, n1 = -dzdy, n2 = 1.0;
			const double len = std::sqrt(n0*n0 + n1*n1 + n2*n2);
			if (len > 0.0) { n0 /= len; n1 /= len; n2 /= len; }
			const double nv[3] = { n0, n1, n2 };
			double c[3] = { cr / 255.0, cg / 255.0, cb / 255.0 };
			if (pbr) {                                           // PBR lit look (no hillshade selected)
				double ao, sunVis;
				reliefOcclusion(L, occ, Zc, nx, ny, dx, dy, ix, iy, nv, ao, sunVis);
				applyPBRShade(L, nv, c, ao, sunVis);
			}
			else     applyReliefShade(L, nv, c);                 // SHARED hillshade (grdimage or Lambert), matches the surface
			p[0] = (unsigned char)std::min(255.0, c[0] * 255.0 + 0.5);
			p[1] = (unsigned char)std::min(255.0, c[1] * 255.0 + 0.5);
			p[2] = (unsigned char)std::min(255.0, c[2] * 255.0 + 0.5);
			p[3] = 255;
		}
	}
	});

	// DAY / NIGHT, as its own pass over the finished texture. Deliberately NOT folded into the loop
	// above: that loop has three different exits (no shade, extern reflectance, gradient shade) and a
	// factor applied at three places is three places to get it wrong. One pass, one condition, and it
	// does not run at all unless a host has asked for it — so this cannot alter any existing bake.
	if (s->dayNight.on) {
		const double txdx = (txW > 1) ? (wx1 - wx0) / (txW - 1) : 0.0;
		const double txdy = (txH > 1) ? (wy1 - wy0) / (txH - 1) : 0.0;
		vtkSMPTools::For(0, txH, [&](int jBeg, int jEnd) {
		for (int j = jBeg; j < jEnd; ++j) {
			const double ty = wy0 + j * txdy;
			unsigned char *row = &out[(size_t)j * txW * 4];
			for (int i = 0; i < txW; ++i) {
				unsigned char *p = row + (size_t)i * 4;
				if (p[3] == 0) continue;                    // untouched texel: nothing to darken
				const double f = dayNightFactor(s, wx0 + i * txdx, ty);
				if (f >= 1.0) continue;
				p[0] = (unsigned char)(p[0] * f + 0.5);
				p[1] = (unsigned char)(p[1] * f + 0.5);
				p[2] = (unsigned char)(p[2] * f + 0.5);
			}
		}
		});
	}
}

// The visible TRUE-coord rectangle (W,E,S,N) = the part of the flat map on screen at the current
// zoom. Project the 4 viewport corners onto the z=0 plane, undo the X aspect scale (xfac), take the
// bbox, clamp to the data frame. Mirrors the hover readout / Geography visibleRegion math. false if
// nothing visible.
static bool layerVisibleRegion(Scene *s, double &W, double &E, double &S, double &N) {
	if (!s->ren || !s->widget || !s->widget->renderWindow()) return false;
	const int *sz = s->widget->renderWindow()->GetSize();
	const double w = sz[0], h = sz[1];
	const double gx = (s->xfac != 0.0) ? s->xfac : 1.0;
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
		if (dirz == 0.0) continue;
		const double t0 = -nr[2] / dirz;
		const double tx = (nr[0] + t0 * (fr[0] - nr[0])) / gx;
		const double ty =  nr[1] + t0 * (fr[1] - nr[1]);
		if (!any) { W = E = tx; S = N = ty; any = true; }
		else { W = std::min(W, tx); E = std::max(E, tx); S = std::min(S, ty); N = std::max(N, ty); }
	}
	if (!any) return false;
	W = std::max(W, s->gx0); E = std::min(E, s->gx1);
	S = std::max(S, s->gy0); N = std::min(N, s->gy1);
	return (E > W && N > S);
}

// Re-bake the current cube layer's BASE drape texture (whole extent) in place from s->gridZ +
// s->surfLut + the current Shading state. Called from applyShading, so EVERY Shading-dock change
// (sun az/el, gain, Lambert/grdimage/off) relights the flat image live — the image-mode counterpart
// of hillshadeMapper re-colouring a surface. No-op unless the window is in cube-image mode.
static void invalidateLayerDetail(Scene *s);   // fwd (defined below)

// Snapshot the live Shading-dock illumination into a per-side struct (one side's OWN light).
static AquaSideShade snapshotShade(Scene *s) {
	AquaSideShade a; a.valid = true;
	a.useHillshade = s->look.useHillshade; a.hillGrd = s->look.hillGrd; a.litBake = s->look.litBake;
	a.lightAz = s->look.lightAz; a.lightEl = s->look.lightEl; a.hillAmbient = s->look.hillAmbient; a.hillGain = s->look.hillGain;
	a.roughness = s->look.roughness; a.metallic = s->look.metallic;
	a.lightIntensity = s->lightIntensity; a.fillIntensity = s->fillIntensity;
	return a;
}
// makeReliefLight, but with the light/style taken from a per-side snapshot (geometry xfac/zfac/ve still
// live from the Scene). Lets WATER and LAND shade with independent suns through the SAME applyReliefShade.
// `zfac` is the SIDE's own axis mapping (sceneZRefFor over its own nodes, the normaliser a plain grid
// of that side alone gets); 0 = the window's. With the window's, a ±1 m wave was measured against the
// stage's whole range — land elevations included — and came out flat and barely lit.
static ReliefLight makeReliefLightSide(Scene *s, const AquaSideShade &a, double zfac) {
	const double ve = s->ve;                      // the tank IS the base relief -- its own VE and look
	const LayerShade &lk = s->look;
	ReliefLight L;
	const double az  = a.lightAz * vtkMath::Pi() / 180.0;
	const double el  = a.lightEl * vtkMath::Pi() / 180.0;
	L.Lx = std::sin(az) * std::cos(el);  L.Ly = std::cos(az) * std::cos(el);  L.Lz = std::sin(el);
	const double elG = (90.0 - a.lightEl) * vtkMath::Pi() / 180.0;
	L.LxG = std::sin(az) * std::cos(elG); L.LyG = std::cos(az) * std::cos(elG); L.LzG = std::sin(elG);
	L.fx    = (s->xfac != 0.0) ? 1.0 / s->xfac : 1.0;
	// The LIGHTING reference, like every other shade path (makeReliefLight) — never the geometry's
	// horizontal-scale normaliser, or the tank's water and land both wash out to flat colour.
	const double zsh = (zfac > 0.0) ? zfac : s->zfac;
	L.fz    = (zsh * ve != 0.0) ? 1.0 / (zsh * ve) : 1.0;
	L.fzRef = (zsh != 0.0) ? 1.0 / zsh : 1.0;              // same, at the reference VE (ve = 1)
	L.amb = a.hillAmbient;  L.gain = a.hillGain;  L.twoOverPi = 2.0 / vtkMath::Pi();  L.grd = a.hillGrd;
	L.rough = a.roughness < 0.05 ? 0.05 : a.roughness;
	L.metal = a.metallic < 0.0 ? 0.0 : (a.metallic > 1.0 ? 1.0 : a.metallic);
	L.keyI = a.lightIntensity;  L.fillI = a.fillIntensity;
	reliefLightRig(s, lk.ior, L);
	return L;
}

// Aquamoto hillshade: see aquaBakeNodes below — each side through the plain-grid bake, from its own
// surface with its own light, so editing one side leaves the other pixel-identical.
// IGMT_TRACE_AQUA, read the live process block. Not getenv(): on Windows the CRT keeps its own
// snapshot taken at start-up, so a variable the host sets afterwards (Julia's ENV[...], which calls
// SetEnvironmentVariableW) never appears in it — the same trap 70_window.cpp's envFlag documents.
#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned long __stdcall
GetEnvironmentVariableA(const char *name, char *buf, unsigned long size);
static bool aquaTraceOn() { char b[8]; return GetEnvironmentVariableA("IGMT_TRACE_AQUA", b, sizeof b) > 0; }
#else
static bool aquaTraceOn() { const char *v = std::getenv("IGMT_TRACE_AQUA"); return v && *v; }
#endif

// DAY / NIGHT on the Aquamoto composite. The tsunami layer is a host-composited TEXTURE — no CPT,
// no node bake — so the night factor reaches it HERE, in the same bake that decides its pixels, and
// nowhere else (`dayNightNodeBake` keeps the per-node path off this quad; a bake there would tint
// the whole picture with one flat CPT colour). Applied AFTER the two-sided relief shade, as the
// second factor it is: land and water are darkened alike because the terminator is not a property
// of the surface, and each side keeps the light its own snapshot gave it.
// Texel (r = south..north, col) -> true coords, the SAME mapping the shading loop below uses.
static void dayNightAquaPass(Scene *s, unsigned char *out, int nx, int ny) {
	if (!s->dayNight.on) return;
	const double dx = s->gdx != 0.0 ? s->gdx : 1.0, dy = s->gdy != 0.0 ? s->gdy : 1.0;
	vtkSMPTools::For(0, ny, [&](vtkIdType rBeg, vtkIdType rEnd) {
	for (int r = (int)rBeg; r < (int)rEnd; ++r) {
		const double lat = s->gy0 + r * dy;
		for (int col = 0; col < nx; ++col) {
			const double f = dayNightFactor(s, s->gx0 + col * dx, lat);
			if (f >= 1.0) continue;
			unsigned char *p = out + ((size_t)r * nx + col) * 4;
			p[0] = (unsigned char)(p[0] * f + 0.5);
			p[1] = (unsigned char)(p[1] * f + 0.5);
			p[2] = (unsigned char)(p[2] * f + 0.5);
		}
	}
	});
}

// THE TSUNAMI LAYER'S PICTURE, one pixel per node (nx*ny RGBA, row 0 = south -- the composite's own
// layout). EACH SIDE IS LIT BY bakeLayerRGBA, THE PLAIN-GRID BAKE, from ITS OWN surface (water: the
// live stage s->gridZ; land: the static bathymetry s->aquaBathyZ), with ITS OWN light and look and the
// reflectance loaded on it -- exactly what a plain grid of that surface gets (SACRED_LAW.md: same
// operation, same function; two-surface law: each side from its own surface). The colours it lights
// are the host composite's (aquaBaseRGBA). The two results are then taken node by node by
// aquaLandMask, the mask the composite was painted with. A side lit with METHOD 1 carries VTK's own
// render of its surface instead (ExternShade::rgb), taken as it is.
// BOTH GEOMETRIES DRAW FROM THIS ONE PICTURE: the flat image copies it into its texture
// (bakeAquaShade), the 3-D surface colours its vertices from it (hillshadeMapper), and the host's
// "Rendered image" / "Water side" / "Land side" capture it (gmtvtk_aqua_layer_rgb_h). There is no
// other tsunami light. Returns false when the layer has no composite yet.
static bool aquaBakeNodes(Scene *s, std::vector<unsigned char> &out) {
	const int nx = s->gnx, ny = s->gny;
	const size_t np = (size_t)nx * ny;
	if (nx < 2 || ny < 2 || s->aquaBaseRGBA.size() != np * 4) return false;
	const unsigned char *base = s->aquaBaseRGBA.data();
	const double dx = s->gdx != 0.0 ? s->gdx : 1.0, dy = s->gdy != 0.0 ? s->gdy : 1.0;
	const bool haveMask = s->aquaLandMask.size() == np;
	auto side = [&](int sd, std::vector<unsigned char> &o) {
		// A SATELLITE LAND IS A PHOTOGRAPH: shown as it is, never lit a second time (only the night
		// still reaches it).
		if (sd == 1 && s->aquaLandPlain) {
			o.assign(base, base + np * 4);
			dayNightAquaPass(s, o.data(), nx, ny);
			return;
		}
		const ExternShade &E = (sd == 1) ? s->shadeInLand : s->shadeIn;
		// THIS side's surface, read where it lies: the land side's bathymetry (Aquamoto's own column-major
		// copy) or the water side's stage (the window's grid, in the layout its host buffer has).
		const float *Zp = (sd == 1) ? s->aquaBathyZ.data() : s->gridZ.data();
		const size_t Zn = (sd == 1) ? s->aquaBathyZ.size() : s->gridZ.size();
		const int    Zl = (sd == 1) ? 0 : s->gridZ.layout();
		const GridLay ZL = gridLay(nx, ny, Zl);
		if (haveExternRGB(E) && E.nx == nx && E.ny == ny) {     // METHOD 1: the render, as it is
			o.resize(np * 4);
			for (size_t i = 0; i < np; ++i) {
				o[4*i] = E.rgb[3*i];  o[4*i+1] = E.rgb[3*i+1];  o[4*i+2] = E.rgb[3*i+2];  o[4*i+3] = 255;
			}
			dayNightAquaPass(s, o.data(), nx, ny);          // the night reaches a render as it reaches a bake
			return;
		}
		if (Zn != np) { o.assign(base, base + np * 4); return; }   // no surface: its colours verbatim
		const AquaSideShade &own = (sd == 1) ? s->aquaLandShade : s->aquaWaterShade;
		const AquaSideShade A = own.valid ? own : snapshotShade(s);
		// THIS SIDE's own z range, over its own nodes -> its own axis mapping, exactly what a plain grid
		// of this side alone is drawn and lit with.
		double lo = std::numeric_limits<double>::infinity(), hi = -lo;
		for (int ix = 0; ix < nx; ++ix)
			for (int iy = 0; iy < ny; ++iy) {
				const bool land = haveMask && s->aquaLandMask[(size_t)iy * nx + ix] != 0;
				if (land != (sd == 1)) continue;
				const double v = ZL.at(Zp, ix, iy);
				if (std::isfinite(v)) { lo = std::min(lo, v);  hi = std::max(hi, v); }
			}
		const double zf = (hi > lo) ? sceneZRefFor(s, lo, hi, s->gx0, s->gx1, s->gy0, s->gy1) : 0.0;
		bakeLayerRGBA(s, Zp, nx, ny, s->gx0, s->gy0, dx, dy, nullptr, 0.0, 1.0,
		              s->gx0, s->gx1, s->gy0, s->gy1, nx, ny, o, base, /*zlayout=*/Zl, &A, &E, zf);
	};
	std::vector<unsigned char> w, l;
	side(0, w);
	if (haveMask) side(1, l);
	if (w.size() != np * 4 || (haveMask && l.size() != np * 4)) return false;
	out.resize(np * 4);
	for (size_t i = 0; i < np; ++i) {
		const unsigned char *p = (haveMask && s->aquaLandMask[i] != 0) ? &l[4*i] : &w[4*i];
		out[4*i] = p[0];  out[4*i+1] = p[1];  out[4*i+2] = p[2];  out[4*i+3] = base[4*i+3];
	}
	return true;
}

// The flat tsunami image: THE layer picture above, into the drape texture.
static void bakeAquaShade(Scene *s) {
	if (!s || !s->layerImgMode || !s->customLayerTexture || !s->drape) return;
	vtkTexture   *tx = s->drape->GetTexture();
	vtkImageData *id = tx ? vtkImageData::SafeDownCast(tx->GetInput()) : nullptr;
	if (!id) return;
	int dims[3] = { 0, 0, 0 }; id->GetDimensions(dims);
	if (dims[0] != s->gnx || dims[1] != s->gny || id->GetNumberOfScalarComponents() != 4) return;
	std::vector<unsigned char> px;
	if (!aquaBakeNodes(s, px)) return;
	memcpy(id->GetScalarPointer(), px.data(), px.size());
	id->Modified(); tx->Modified();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

static void rebakeLayerImage(Scene *s) {
	if (!s || !s->layerImgMode || !s->drape || s->gridZ.empty() || s->gnx < 2 || s->gny < 2) return;
	if (s->customLayerTexture) {   // Aquamoto: shade via the SHARED engine, ONE SIDE AT A TIME
		// A BAKE IS NOT AN EDIT. It re-draws what the two sides already say; it may not WRITE either
		// side's light. This used to snapshot the live look into whichever side the Shade Water/Land
		// radio happened to select, at EVERY bake -- and a bake runs for reasons that have nothing to
		// do with editing a side: every water re-light (one per timestep), every reflectance push,
		// every applyShading. So lighting the WATER re-stamped the LAND's snapshot with the live look
		// whenever Land was the selected radio, and that is exactly "changing the water changed the
		// land". WATER AND LAND ARE INDEPENDENT, FULL STOP.
		//
		// A side's light is now written ONLY by the act that aims that side: sceneSetReliefLookAquaSide
		// (the two Illumination buttons beside Shade Water / Shade Land) and sceneSetReliefLook (the
		// window-wide pick, which is the whole window's choice and says so). One writer per fact.
		bakeAquaShade(s);
		return;
	}
	vtkColorTransferFunction *ctf = vtkColorTransferFunction::SafeDownCast(s->surfLut);
	if (!ctf) return;
	vtkTexture *tx = s->drape->GetTexture();
	vtkImageData *id = tx ? vtkImageData::SafeDownCast(tx->GetInput()) : nullptr;
	if (!id) return;
	int dims[3] = { 0, 0, 0 }; id->GetDimensions(dims);
	if (dims[0] != s->layerTexW || dims[1] != s->layerTexH) return;
	std::vector<unsigned char> rgba;
	bakeLayerRGBA(s, s->gridZ.data(), s->gnx, s->gny, s->gx0, s->gy0, s->gdx, s->gdy, ctf,
	              s->zmin, s->zmax, s->gx0, s->gx1, s->gy0, s->gy1, s->layerTexW, s->layerTexH, rgba,
	              nullptr, s->gridZ.layout());
	if (rgba.size() != (size_t)dims[0] * dims[1] * 4) return;
	memcpy(id->GetScalarPointer(), rgba.data(), rgba.size());
	id->Modified(); tx->Modified();
	invalidateLayerDetail(s);   // shading changed -> the zoom detail tile is stale; refresh on settle
}

// Bake a HI-RES detail tile over the currently-visible sub-rectangle and lay it over the base drape,
// so a deep zoom shows crisp relief instead of the magnified base texels. Cheap because it covers
// only the visible window (bounded by the same kLayerTexMaxPix cap) and fires only when the camera
// SETTLES (layerDetailTimer), never during interaction or per layer switch. When zoomed out enough
// that the base texture already resolves the view, the tile is dropped.
static void refineLayerDetail(Scene *s) {
	if (!s || !s->layerImgMode || s->gridZ.empty() || s->gnx < 2 || s->gny < 2) return;
	if (s->customLayerTexture) return;   // host-composited texture (Aquamoto) -- no CPT to bake a hi-res tile from
	if (!s->ren || !s->widget || !s->widget->renderWindow()) return;
	vtkColorTransferFunction *ctf = vtkColorTransferFunction::SafeDownCast(s->surfLut);
	if (!ctf) return;
	double W, E, S, N;
	if (!layerVisibleRegion(s, W, E, S, N)) return;
	const double fullx = s->gx1 - s->gx0, fully = s->gy1 - s->gy0;
	if (fullx <= 0.0 || fully <= 0.0) return;
	// Not zoomed in enough -> the base texture is fine; drop any existing tile.
	if ((E - W) / fullx > 0.55 && (N - S) / fully > 0.55) {
		if (s->layerDetail) { s->ren->RemoveActor(s->layerDetail); s->layerDetail = nullptr; s->layerDetailImg = nullptr; }
		s->layerDetailReg[0] = s->layerDetailReg[1] = 0.0;
		return;
	}
	// Already have (nearly) this region -> nothing to do.
	auto nearv = [](double a, double b, double span) { return std::abs(a - b) < 0.03 * span; };
	if (s->layerDetail && s->layerDetail->GetVisibility() &&
	    nearv(s->layerDetailReg[0], W, fullx) && nearv(s->layerDetailReg[1], E, fullx) &&
	    nearv(s->layerDetailReg[2], S, fully) && nearv(s->layerDetailReg[3], N, fully))
		return;
	// Texture: as many texels as the window has grid nodes, capped (crisp to the data limit).
	const int wnx = std::max(2, (int)std::lround((E - W) / s->gdx) + 1);
	const int wny = std::max(2, (int)std::lround((N - S) / s->gdy) + 1);
	int txW, txH; layerTexSize(wnx, wny, txW, txH);
	std::vector<unsigned char> rgba;
	bakeLayerRGBA(s, s->gridZ.data(), s->gnx, s->gny, s->gx0, s->gy0, s->gdx, s->gdy, ctf,
	              s->zmin, s->zmax, W, E, S, N, txW, txH, rgba, nullptr, s->gridZ.layout());
	vtkSmartPointer<vtkImageData> id = vtkSmartPointer<vtkImageData>::New();
	id->SetDimensions(txW, txH, 1);
	id->AllocateScalars(VTK_UNSIGNED_CHAR, 4);
	memcpy(id->GetScalarPointer(), rgba.data(), rgba.size());
	vtkNew<vtkTexture> tex; tex->SetInputData(id); tex->InterpolateOn();
	// flat quad over [W,E]x[S,N], z=0, full-texture tcoords (row 0 = south).
	vtkNew<vtkPoints> pts; pts->SetDataTypeToFloat();
	pts->InsertNextPoint(W, S, 0); pts->InsertNextPoint(E, S, 0); pts->InsertNextPoint(E, N, 0); pts->InsertNextPoint(W, N, 0);
	vtkNew<vtkFloatArray> tc; tc->SetNumberOfComponents(2); tc->SetName("tc");
	tc->InsertNextTuple2(0, 0); tc->InsertNextTuple2(1, 0); tc->InsertNextTuple2(1, 1); tc->InsertNextTuple2(0, 1);
	vtkNew<vtkCellArray> cells; vtkIdType q[4] = { 0, 1, 2, 3 }; cells->InsertNextCell(4, q);
	vtkNew<vtkPolyData> pd; pd->SetPoints(pts); pd->SetPolys(cells); pd->GetPointData()->SetTCoords(tc);
	vtkNew<vtkPolyDataMapper> map; map->SetInputData(pd); map->ScalarVisibilityOff();
	vtkMapper::SetResolveCoincidentTopologyToPolygonOffset();
	map->SetRelativeCoincidentTopologyPolygonOffsetParameters(-2.0, -2.0);   // beat the base drape (-1) on the z-tie
	if (s->layerDetail) s->ren->RemoveActor(s->layerDetail);
	s->layerDetail = vtkSmartPointer<vtkActor>::New();
	s->layerDetail->SetMapper(map);
	s->layerDetail->SetTexture(tex);
	s->layerDetail->GetProperty()->LightingOff();
	s->layerDetail->SetScale(s->xfac, 1.0, s->zfac * s->ve);
	s->layerDetailImg = id;
	s->layerDetailReg[0] = W; s->layerDetailReg[1] = E; s->layerDetailReg[2] = S; s->layerDetailReg[3] = N;
	s->ren->AddActor(s->layerDetail);
	if (s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// The detail tile is now stale (layer switched / relit): hide it and schedule a fresh refine once
// the user pauses. Debounced, so rapid scrubbing never bakes a tile mid-flight.
static void invalidateLayerDetail(Scene *s) {
	if (!s || !s->layerImgMode) return;
	if (s->layerDetail) s->layerDetail->SetVisibility(0);
	s->layerDetailReg[0] = s->layerDetailReg[1] = 0.0;   // force a rebake
	if (s->layerDetailTimer) s->layerDetailTimer->start(180);
}

// Camera-modified observer: (re)start the settle timer so the detail tile refines only once the
// camera stops moving, never every frame during a pan/zoom.
static void onLayerCamera(vtkObject*, unsigned long, void *cd, void*) {
	Scene *s = static_cast<Scene*>(cd);
	if (s && s->layerImgMode && s->layerDetailTimer) s->layerDetailTimer->start(180);
}

// Mirror the Scene's shading state onto the four Shading-dock checkboxes without re-firing their
// handlers. "Shaded image (2-D)" is the base GEOMETRY toggle (flat image vs surface) — checked when
// the base is currently a flat image, enabled whenever there is a grid to flip. The three hillshade
// looks (Cast shadows / Lambert / grdimage) are the ILLUMINATION, independent of the geometry toggle.
// Called at the end of applyShading so the dock always reflects the live state.
static void syncShadeChecks(Scene *s) {
	if (!s || !s->cbFlat) return;                       // dock not built yet
	QSignalBlocker b0(s->cbFlat), b1(s->cbShadow), b2(s->cbHillL), b3(s->cbHillG), b4(s->cbPBR);
	s->cbFlat->setEnabled(s->gnx > 1 && !s->gridZ.empty());
	s->cbFlat->setChecked(s->layerImgMode);
	s->cbShadow->setChecked(s->useShadows);
	const LayerShade &lkA = activeLook(s);        // the dock shows the ACTIVE layer's own look
	s->cbHillL->setChecked(lkA.useHillshade && !lkA.hillGrd);
	s->cbHillG->setChecked(lkA.useHillshade &&  lkA.hillGrd);
	// PBR = the lit look with no hillshade / shadows. On a 3-D surface that IS the default (all off);
	// on a flat image it means the PBR bake is on (litBake). Reflect both so the box tracks reality.
	s->cbPBR->setChecked(!lkA.useHillshade && !s->useShadows && (s->layerImgMode ? lkA.litBake : true));
	if (s->syncFlatEnable) s->syncFlatEnable();   // grey the flat-dead controls when a layer enters image mode
}

// Baked hillshade for ONE surface mapper (single actor or a LOD tile). Two ALTERNATIVE styles,
// selected by s->look.hillGrd; both bake a per-point RGB "hillshade" field (active z scalars untouched,
// so the colour bar still maps z) and the caller renders the surface UNLIT. When off: revert to
// live CPT scalar colouring.
//
//  (A) s->look.hillGrd == false — LAMBERT (the original look): per-node colour = CPT(z) * Lambert shade.
//      The mesh normal is VE-CORRECTED to the displayed relief — normalize(n.x/xfac, n.y,
//      n.z/(zfac*ve)) — dotted with the sun, with a hillAmbient floor so valleys aren't pure black.
//      Darken-only (multiply). Shade tracks the on-screen exaggeration.
//
//  (B) s->look.hillGrd == true  — GMT grdimage from the z-GRADIENT (VE-independent): the baked normal is
//      already n = normalize(-dz/dx, -dz/dy, 1) in TRUE DATA units, so it IS the z-gradient. With
//      sun L (az from north CW, el above horizon) the Lambertian reflectance n.L is recentred to a
//      signed relief signal  raw = 2*(n.L) - 1  (so a sun OVERHEAD, el=90, lights flat ground
//      brightest and grazing sun darkens — el behaves like a real sun), soft-clipped to (-1,1) by
//      an atan (grdgradient -Nt style, amp = s->look.hillGain), then gmt_illuminate() blends it into the
//      CPT colour the way grdimage -I does (lightens AND darkens, hue preserved).
// THE LAND BAR PAINTS THE LAND — ON THE 3-D SURFACE TOO.
//
// An Aquamoto layer is not one quantity with one colour scale. Its WET nodes are water heights and
// belong to the water bar; its DRY nodes are ground elevations and belong to the LAND bar
// (`gmtvtk_aqua_set_land_cpt_h` -> `Scene::aquaLandLut`), and the dry/wet line is the host's own mask,
// the SAME one the flat composite was painted with and `bakeAquaShade` splits its two lights by
// (`Scene::aquaLandMask`). The flat 2-D image has always been built that way host-side. The 3-D
// surface was not: it mapped the WHOLE stage through the water CPT alone, so every dry node came out
// at the top of :polar — a solid red continent standing over the sea, with the land colorbar hanging
// beside it describing colours that were nowhere on screen.
//
// So the node's colour is looked up in the node's OWN bar, at the node's OWN quantity: the stage z
// through the water LUT for water, the BATHYMETRY (`Scene::aquaBathyZ`, the land side's surface — and
// on a dry node the stage equals it) through the land LUT for land. Nothing else changes: the shade
// that multiplies these colours, the normals it uses, and the light it uses are the existing ones.
//
// Returns the per-point land colours (RGBA tuples, same indexing as the caller's `mapped`) and fills
// `isLand` with one flag per point, or nullptr when this is not an Aquamoto layer — in which case
// there is one bar, and the caller's own lookup is the whole answer.
static vtkSmartPointer<vtkUnsignedCharArray> aquaLandColors(Scene *s, vtkPolyData *pd,
                                                            std::vector<unsigned char> &isLand) {
	isLand.clear();
	if (!s || !pd || !s->aquaLandLut) return nullptr;
	const int nx = s->gnx, ny = s->gny;
	if (nx < 2 || ny < 2) return nullptr;
	if ((int)s->aquaLandMask.size() != nx * ny || (int)s->aquaBathyZ.size() != nx * ny) return nullptr;
	vtkPoints *pts = pd->GetPoints();
	if (!pts) return nullptr;
	const vtkIdType n = pd->GetNumberOfPoints();
	if (n < 1) return nullptr;
	const double dx = s->gdx != 0.0 ? s->gdx : 1.0, dy = s->gdy != 0.0 ? s->gdy : 1.0;
	isLand.assign((size_t)n, 0);
	// The land quantity, per point: the bathymetry under it. A wet point is given the same value as its
	// stage lookup would use -- it is never read back (isLand decides), it only keeps the array dense.
	vtkNew<vtkFloatArray> lz;
	lz->SetNumberOfComponents(1);
	lz->SetNumberOfTuples(n);
	for (vtkIdType i = 0; i < n; ++i) {
		double p[3]; pts->GetPoint(i, p);
		int ix = (int)std::lround((p[0] - s->gx0) / dx);
		int iy = (int)std::lround((p[1] - s->gy0) / dy);
		ix = std::min(std::max(ix, 0), nx - 1);
		iy = std::min(std::max(iy, 0), ny - 1);
		const bool land = s->aquaLandMask[(size_t)iy * nx + ix] != 0;   // mask: row-major, row 0 = south
		isLand[(size_t)i] = land ? 1 : 0;
		lz->SetTypedComponent(i, 0, s->aquaBathyZ[(size_t)ix * ny + iy]);   // bathy: column-major, like gridZ
	}
	// NO "this piece has no land, so skip it". The layer decides, never the piece: the base surface is a
	// pyramid of LOD TILES, and a tile that happens to hold only sea would have taken a different
	// colouring path from its neighbours -- the caller's plain-LUT branch instead of the baked one. That
	// is one layer painted two ways, and it showed as exactly what it is: a rectangle of visibly
	// different water, tile-shaped, hanging in the middle of the map (the SW quadrant of tsu_time.nc,
	// the one quadrant with no coast in it). Every tile of an Aquamoto layer goes through here; the
	// all-water ones simply come back with `isLand` all zeros and are painted by the water bar alone.
	// MapScalars is the thread-safe, vectorised lookup (MapValue is not) -- the same call the water side
	// above is served by, so both bars are read exactly one way.
	// …AND IT MUST BE BUILT FIRST. `makeGridCTF` returns a vtkDiscretizableColorTransferFunction, which
	// maps an ARRAY through an internal 1024-entry table; that table is filled by Build(). The water LUT
	// is a mapper's LUT, so the render pass builds it and the call below just works. This one belongs to
	// no mapper — it only ever paints the land colorbar — so unbuilt it mapped EVERY node to black, land
	// coming out a black continent instead of the geo ramp the bar beside it was showing.
	s->aquaLandLut->Build();
	vtkSmartPointer<vtkUnsignedCharArray> out = vtkSmartPointer<vtkUnsignedCharArray>::Take(
		s->aquaLandLut->MapScalars(lz, VTK_COLOR_MODE_MAP_SCALARS, 0));
	if (aquaTraceOn()) {
		long nl = 0; for (vtkIdType i = 0; i < n; ++i) nl += isLand[(size_t)i];
		double lo = 1e30, hi = -1e30;
		for (vtkIdType i = 0; i < n; ++i) {
			if (!isLand[(size_t)i]) continue;
			const double v = lz->GetTypedComponent(i, 0);
			if (v < lo) lo = v;  if (v > hi) hi = v;
		}
		vtkIdType li = -1; for (vtkIdType i = 0; i < n; ++i) if (isLand[(size_t)i]) { li = i; break; }
		fprintf(stdout, "[aqua-land] pts=%lld land=%ld bathy(land) %.2f..%.2f | mapped=%d comps=%d",
		        (long long)n, nl, lo, hi, (int)(out != nullptr), out ? out->GetNumberOfComponents() : 0);
		if (out && li >= 0) {
			const unsigned char *p = out->GetPointer(li * out->GetNumberOfComponents());
			fprintf(stdout, " | first land RGB = %3d,%3d,%3d at z=%.2f", p[0], p[1], p[2],
			        lz->GetTypedComponent(li, 0));
		}
		fprintf(stdout, "\n"); fflush(stdout);
	}
	return out;
}

// MAY day/night bake per-NODE colours onto this actor? ONLY when the actor's colour really is the
// CPT's — i.e. when a node bake is what decides the pixel. Everything else wears a picture or its
// own colours, and writing an RGB array onto it does not darken it, it REPLACES what it looks like:
//   * a TEXTURED actor (a drape, and the flat quad a grid-shown-as-an-image rides on) has VTK
//     MODULATE the texture by the vertex colour, so a bake tints the picture. The Aquamoto quad is
//     the worst case: its geometry is a flat z=0 rectangle, so every node maps to the SAME CPT
//     colour and the whole tsunami composite — land included — came out washed in that one colour.
//     Those layers are darkened in their OWN bake (bakeLayerRGBA / bakeAquaShade / dayNightImageLayer),
//     which is where their pixels are decided.
//   * a mesh with its own colours (per-vertex/per-face RGB, or per-face z) would have them pushed
//     through the LUT by MAGNITUDE — the flat-red failure `fvRestoreColorMode` exists to stop.
// That last question is asked of `fvMeshColorMode`, the ONE function that answers "what colouring
// does this geometry really have" (10_geometry.cpp) — never of the mapper's live colour mode, which
// this very function sets to DirectScalars on every successful bake and would therefore stop
// recognising its own grids from the second pass on.
// This is a QUESTION, not a change: it only ever gates the day/night-only path, so with the feature
// off nothing here can run at all.
static bool dayNightNodeBake(Scene *s, vtkActor *act, vtkPolyDataMapper *m) {
	if (!act || !m) return false;
	if (act->GetTexture()) return false;                       // a picture rides on this actor
	if (s->layerImgMode) {                                      // flat-image quad (cube layer / Aquamoto):
		for (vtkActor *a : surfActors(s)) if (a == act) return false;   // its pixels are the drape texture
	}
	bool fRGB = false, vRGB = false, cZ = false;
	if (fvMeshColorMode(m, fRGB, vRGB, cZ)) return false;      // mesh's own colours, not LUT values
	return true;
}

// IS THIS ACTOR A VOLUME'S SLICE PLANE (or its polar wedge)? Their relief is in their DATA, not their geometry.
static bool isVolumeSliceActor(Scene *s, vtkActor *act) {
	for (auto &ex : s->extras)
		if (ex.vol && (ex.actor.Get() == act || ex.polarActor.Get() == act)) return true;
	return false;
}
// THE ONE QUESTION "is this layer's PBR picture baked per node?" -- method 7 always; and method 1 on a volume's
// slices once it has been CHOSEN: VTK's own lighting cannot show a plane's data relief (the planes are flat), so
// method 1 there is the same per-node PBR bake method 7 is, instead of nothing. A fresh volume (nothing chosen
// yet) stays drawn as its plain values.
static inline bool lookBakesPBR(const LayerShade &lk, bool volumeSlice) {
	return lk.litBake && !lk.useHillshade && (lk.pbrBake || (volumeSlice && lk.picked));
}
// AMBIENT OCCLUSION AND CAST SHADOWS ON A VOLUME'S PLANES: reliefOcclusion, the function every grid goes through, run over
// each plane as the map it is lit as. A plane's relief is its value field (volumeSliceNormals: 0.25 of the plane's longer
// side over the palette's range), so its heights are the values at that scale and its distances are node steps; the light
// `L` is the one its normals are lit with. "volnode" (88_volume.cpp volumeAttachNode) says which node, of which plane, each
// point is. Nothing outside what is drawn of a plane occludes or casts.
static void volumeOcclusion(const Scene *s, const ExtraObj &ex, const ReliefLight &L, bool wantAO, bool wantShadow,
                            vtkPolyData *pd, vtkDataArray *nrm, std::vector<float> &ao, std::vector<float> &sunVis) {
	const VolumeSlices &v = *ex.vol;
	vtkFloatArray *nd = vtkFloatArray::SafeDownCast(pd->GetPointData()->GetArray("volnode"));
	const vtkIdType n = pd->GetNumberOfPoints();
	const double W = std::max(std::fabs(ex.gx1 - ex.gx0) * std::fabs(s->xfac), std::fabs(ex.gy1 - ex.gy0));      // drawn width
	if (!nd || !nrm || nd->GetNumberOfTuples() != n || !(W > 0.0) || (!wantAO && !wantShadow)) return;
	struct Plane { int lo[2] = { INT_MAX, INT_MAX }, hi[2] = { -1, -1 };  std::vector<float> z; };
	std::map<std::pair<int, int>, Plane> planes;                       // (fixed axis, its node) -> what is drawn of it
	const float *N = nd->GetPointer(0);
	auto keyOf = [&](vtkIdType i) { const int a = (int)N[4 * i + 3];  return std::make_pair(a, (int)N[4 * i + a]); };
	auto uwOf = [&](vtkIdType i, int &u, int &w) {
		const int a = (int)N[4 * i + 3];
		u = (int)std::lround(N[4 * i + (a == 0 ? 1 : 0)]);  w = (int)std::lround(N[4 * i + (a == 2 ? 1 : 2)]);
	};
	for (vtkIdType i = 0; i < n; ++i) {
		Plane &p = planes[keyOf(i)];
		int c[2];  uwOf(i, c[0], c[1]);
		for (int q = 0; q < 2; ++q) { p.lo[q] = std::min(p.lo[q], c[q]);  p.hi[q] = std::max(p.hi[q], c[q]); }
	}
	const double span = (v.vmax > v.vmin) ? v.vmax - v.vmin : 1.0;
	ao.assign((size_t)n, 1.0f);  sunVis.assign((size_t)n, 1.0f);
	for (auto &kp : planes) {
		const int a = kp.first.first, au = (a == 0) ? 1 : 0, aw = (a == 2) ? 1 : 2;
		Plane &p = kp.second;
		const int nu = p.hi[0] - p.lo[0] + 1, nw = p.hi[1] - p.lo[1] + 1, side = std::max(v.n[au], v.n[aw]);
		if (nu < 2 || nw < 2) continue;
		vtkDataArray *val = nullptr;
		vtkNew<vtkProbeFilter> probe;                                    // no lattice: the values are read on the axes' nodes
		if (v.ds) {
			vtkNew<vtkRectilinearGrid> g;
			vtkDataArray *c[3] = { v.rg->GetXCoordinates(), v.rg->GetYCoordinates(), v.rg->GetZCoordinates() };
			vtkNew<vtkDoubleArray> one;
			one->InsertNextValue(c[a]->GetTuple1(kp.first.second));
			c[a] = one;
			g->SetDimensions(a == 0 ? 1 : v.n[0], a == 1 ? 1 : v.n[1], a == 2 ? 1 : v.n[2]);
			g->SetXCoordinates(c[0]);  g->SetYCoordinates(c[1]);  g->SetZCoordinates(c[2]);
			probe->SetInputData(g);  probe->SetSourceData(v.ds);  probe->Update();
			vtkDataArray *own = v.ds->GetPointData()->GetScalars();
			if (own && own->GetName()) val = probe->GetOutput()->GetPointData()->GetArray(own->GetName());
		}
		else val = v.rg->GetPointData()->GetScalars();
		if (!val) continue;
		vtkDataArray *ok = v.ds ? probe->GetOutput()->GetPointData()->GetArray(probe->GetValidPointMaskArrayName()) : nullptr;
		p.z.resize((size_t)nu * nw);
		for (int w = 0; w < nw; ++w)
			for (int u = 0; u < nu; ++u) {
				int q[3];
				q[a] = kp.first.second;  q[au] = u + p.lo[0];  q[aw] = w + p.lo[1];
				const vtkIdType id = v.ds ? (vtkIdType)q[aw] * v.n[au] + q[au]
				                          : ((vtkIdType)q[2] * v.n[1] + q[1]) * v.n[0] + q[0];
				p.z[(size_t)w * nu + u] = (id >= val->GetNumberOfTuples() || (ok && ok->GetTuple1(id) == 0.0))
				                        ? std::numeric_limits<float>::quiet_NaN() : (float)(val->GetTuple1(id) * 0.25 * side / span);
			}
		auto Z = [&](int u, int w) -> double { return p.z[(size_t)w * nu + u]; };
		BakeOcclusion O;
		O.ao = wantAO && s->ssaoRadius > 0.0;
		O.R  = s->ssaoRadius / W * side;                                 // the scene's radius, in this plane's node steps
		const double top = wantShadow ? gridTopZ(nu, nw, Z) : std::numeric_limits<double>::quiet_NaN();
		O.shadow = !std::isnan(top);
		O.hTop   = top / L.fz;
		vtkSMPTools::For(0, n, [&](vtkIdType b, vtkIdType e) {
			for (vtkIdType i = b; i < e; ++i) {
				if (keyOf(i) != kp.first) continue;
				int u, w;  uwOf(i, u, w);
				double nv[3], A = 1.0, S = 1.0;
				nrm->GetTuple(i, nv);
				reliefOcclusion(L, O, Z, nu, nw, 1.0, 1.0, u - p.lo[0], w - p.lo[1], nv, A, S);
				ao[(size_t)i] = (float)A;  sunVis[(size_t)i] = (float)S;
			}
		});
	}
}
static void hillshadeMapper(Scene *s, vtkActor *act) {
	if (!act) return;
	const LayerShade &lk = lookOfActor(s, act);   // THIS layer's own look, never the window's
	vtkPolyDataMapper *m = vtkPolyDataMapper::SafeDownCast(act->GetMapper());
	if (!m) return;

	// PULL THE PIPELINE FIRST. A mapper wired with SetInputConnection (a grid added as an EXTRA goes
	// through a vtkPolyDataNormals filter) has no computed output until something asks for it — so
	// `GetInput()` hands back an empty polydata with no normals, and the `return` below then skipped
	// the bake ENTIRELY for that layer. It stayed lit by raw PBR + the sky IBL instead, which blows
	// steep ground out to flat grey-white while the base surface beside it is correctly shaded: the
	// same operation producing a different result for one kind of layer, i.e. the violation. Never
	// let this function no-op its way out of shading something.
	// …AND PULL IT FROM THE RIGHT END OF THE PIPELINE. On a globe or a cube, globeAttachActor splices
	// a vtkTransformPolyDataFilter BETWEEN the actor's polydata and its mapper, so `m->GetInput()`
	// stops being lon/lat/z and becomes WORLD XYZ on the body. Everything below then went wrong at
	// once, and BAKED the result into the vertex colours, which is why no change to the scene lights
	// could move it: the normals handed to applyReliefShade were world normals being VE-corrected as
	// if they were flat-map ones, so every cube face got a different, wrong illumination and any face
	// whose world normal opposed the sun baked to solid BLACK; and the extern-shade sampler below
	// read those world XYZ as if they were true x/y, landing in the wrong part of the reflectance
	// grid and clamping off its edge — the straight-edged rectangle across a face.
	// The bake belongs on the SOURCE geometry, in true coords, exactly as on the flat map: one bake,
	// same inputs, whatever body the window is wearing (SACRED_LAW.md). The transform filter carries
	// the colour array through to the mapper on its own, so nothing downstream needs to know.
	vtkPolyData *pd = nullptr;
	auto hk = s->globeHooks.find(act);
	if (hk != s->globeHooks.end() && hk->second.filt) {
		if (vtkAlgorithm *up = hk->second.filt->GetInputAlgorithm()) up->Update();
		pd = vtkPolyData::SafeDownCast(hk->second.filt->GetInput());
	}
	if (!pd) {
		if (m->GetNumberOfInputConnections(0) > 0) m->Update();
		pd = vtkPolyData::SafeDownCast(m->GetInput());
	}
	// THE SECOND BAR, if this layer has one (an Aquamoto land/water surface). It is asked for BEFORE
	// the hillshade question, because it is not a light: a tsunami's dry nodes must wear the land bar's
	// colours whether or not the window is currently hillshading. Nothing else in this app gets a
	// non-null here.
	// …and ONLY for the tsunami layer's OWN actors (the base surface and its tiles). `aquaLandColors`
	// answers from the WINDOW's tsunami state, so every other grid in an Aquamoto window whose nodes
	// matched — the file's own "bathymetry" row above all — came back wearing the tank's picture: the
	// sea floor painted with the WATER's colours, and "Water transparency" showing through to nothing.
	// An actor that belongs to an extra is that extra's, and is coloured as the plain grid it is.
	std::vector<unsigned char> isLand;
	bool ownedByExtra = false;
	for (auto &ex : s->extras)
		if (ex.actor.Get() == act || ex.drape.Get() == act || ex.polarActor.Get() == act) { ownedByExtra = true; break; }
	vtkSmartPointer<vtkUnsignedCharArray> landCol =
		(pd && !ownedByExtra) ? aquaLandColors(s, pd, isLand) : nullptr;

	// DAY / NIGHT keeps the bake alive when no relief shade is selected: the night side still has to
	// be darkened, and the only place a surface's colour can be modulated per NODE is here. The whole
	// condition is false unless a host has asked for day/night, so with the feature off every line
	// below behaves exactly as it always has.
	//
	// ...and ONLY for an actor whose colour really is the LUT's. `dayNightNodeBake` is what says so.
	const bool dnOn = s->dayNight.on && dayNightNodeBake(s, act, m);
	// METHOD 7 ON THE GRID'S OWN SURFACE: the CPU PBR shade (applyPBRShade, the same one bakeLayerRGBA
	// runs) baked per node, exactly like the hillshade looks below. Never a flat image with a drape.
	const bool pbrB = lookBakesPBR(lk, isVolumeSliceActor(s, act));
	if (!lk.useHillshade && !pbrB && !landCol && !dnOn) {  // revert to whatever this geometry's colouring IS
		// NOT hard-coded to "point data, through the LUT" any more. That is right for a grid and
		// wrong for every MESH: a per-vertex RGB array pushed through a LUT is mapped by its
		// MAGNITUDE, so a magenta model rendered as one flat red off the top of the ramp, and a
		// solid's per-FACE colours were reverted onto point data they do not live on. The mesh doors
		// set an explicit mode and this ran after them, so it silently won.
		fvRestoreColorMode(m);                    // 10_geometry.cpp — one decision, every actor
		return;
	}
	if (!pd) return;
	// A TSUNAMI SURFACE WEARS THE LAYER PICTURE. Its colours and its light are aquaBakeNodes' -- each
	// side through the plain-grid bake from its own surface -- the very pixels the flat image shows, so
	// the two geometries cannot light the tank differently. Each vertex takes its own node.
	if (landCol) {
		if (s->aquaLitGen != s->styleGen || s->aquaLitRGBA.size() != (size_t)s->gnx * s->gny * 4) {
			if (!aquaBakeNodes(s, s->aquaLitRGBA)) s->aquaLitRGBA.clear();
			s->aquaLitGen = s->styleGen;
		}
		vtkPoints *vp = pd->GetPoints();
		const int gnx = s->gnx, gny = s->gny;
		if (vp && !s->aquaLitRGBA.empty() && s->gdx != 0.0 && s->gdy != 0.0) {
			const vtkIdType np = pd->GetNumberOfPoints();
			vtkSmartPointer<vtkUnsignedCharArray> col = vtkSmartPointer<vtkUnsignedCharArray>::New();
			col->SetName("hillshade");
			col->SetNumberOfComponents(3);
			col->SetNumberOfTuples(np);
			const unsigned char *lit = s->aquaLitRGBA.data();
			vtkSMPTools::For(0, np, [&](vtkIdType iBeg, vtkIdType iEnd) {
			for (vtkIdType i = iBeg; i < iEnd; ++i) {
				double p[3]; vp->GetPoint(i, p);
				int ix = (int)std::lround((p[0] - s->gx0) / s->gdx), iy = (int)std::lround((p[1] - s->gy0) / s->gdy);
				ix = ix < 0 ? 0 : (ix > gnx - 1 ? gnx - 1 : ix);
				iy = iy < 0 ? 0 : (iy > gny - 1 ? gny - 1 : iy);
				const unsigned char *c = lit + ((size_t)iy * gnx + ix) * 4;
				col->SetTypedComponent(i, 0, c[0]);
				col->SetTypedComponent(i, 1, c[1]);
				col->SetTypedComponent(i, 2, c[2]);
			}
			});
			pd->GetPointData()->AddArray(col);
			m->SetScalarModeToUsePointFieldData();
			m->SelectColorArray("hillshade");
			m->SetColorModeToDirectScalars();
			m->ScalarVisibilityOn();
			return;
		}
	}
	// A grid geometry coloured PER CELL (makeGridTile's NaN squares: value and normal on the square,
	// corners shared -- see markPixelCells) is shaded per cell: the SAME loop below, run over its
	// squares instead of its vertices, each square sampled at its own centre (its node). Every other
	// geometry is shaded per vertex, as it always was.
	const bool perCell = isPixelCells(pd);
	vtkDataSetAttributes *att = perCell ? static_cast<vtkDataSetAttributes*>(pd->GetCellData())
	                                    : static_cast<vtkDataSetAttributes*>(pd->GetPointData());
	vtkDataArray *nrm = att->GetNormals();
	vtkDataArray *zs  = att->GetScalars();
	// Prefer the actor's OWN mapper LUT (a dropped grid extra carries its own CPT); fall back to the
	// scene's primary LUT. For the primary surface/tiles these are the same object, so this is a no-op
	// there but lets an extra grid hillshade with its true colours instead of the canvas LUT.
	vtkScalarsToColors *lut = m->GetLookupTable() ? m->GetLookupTable() : (s->surfLut ? s->surfLut.Get() : nullptr);
	if (!zs || !lut)   return;                    // no scalars/LUT -> leave as-is
	// …normals only matter to the shade itself — and an Aquamoto surface shades from its two sides'
	// own lights even when the window look is off, so it needs them too.
	if (!nrm && (lk.useHillshade || pbrB || landCol)) return;

	double lzf = 1.0, lve = 1.0;
	layerZOf(s, act, lzf, lve);                    // THIS actor's own normaliser + VE (VE is what we want)
	// ...and THIS actor's own LIGHTING reference, from its own z range, in place of the geometry
	// normaliser: see makeReliefLight. Each layer lights like terrain from its own numbers.
	// A VOLUME's slice normals are the relief of its VALUE field, already in the plane's own proportions
	// (volumeSliceNormals): no axis scale may touch them. The layer's normaliser is that of its DEPTH axis, in
	// degrees per km; it divided the tilt of every normal by ~20 to 80, and no look showed any relief. The gizmo's
	// VE alone makes that relief stronger or weaker, the same on the flat map and on the globe. At VE = 1 it is as
	// high as a map's (kVEReference of the width; volumeSliceNormals builds it at 0.25).
	// Under VE = 1 it is lit as at 1: a layer drawn low (a volume opens at kVolumeVE) keeps a light that shows its values.
	const ExtraObj *volEx = nullptr;
	for (auto &ex : s->extras)
		if (ex.vol && (ex.actor.Get() == act || ex.polarActor.Get() == act)) { volEx = &ex;  lzf = kVEReference / 0.25;  lve = std::max(1.0, ex.ve);  break; }
	ReliefLight L = makeReliefLight(s, lookOfActor(s, act), lzf, lve);
	std::vector<float> volAO, volSun;
	if (volEx) {
		L.fx = 1.0;
		// Method 1 on a volume is this same bake (lookBakesPBR), so it takes method 1's own switches; its tone mapping
		// is the window's pass, which runs over these colours after them.
		if (!lk.pbrBake) reliefLightRig(s, lk.ior, L, s->useShadows, false);
		if (pbrB && !perCell)
			volumeOcclusion(s, *volEx, L, lk.pbrBake ? s->bakeAO : s->useSSAO, lk.pbrBake ? s->bakeShadows : s->useShadows,
			                pd, nrm, volAO, volSun);
	}

	const vtkIdType n = perCell ? pd->GetNumberOfCells() : pd->GetNumberOfPoints();
	// Map EVERY z to its CPT colour in one serial batch: vtkScalarsToColors::MapValue is NOT
	// thread-safe (returns a pointer into a shared internal buffer), so it can't be called from the
	// parallel loop. MapScalars is a vectorised, thread-safe alternative that returns an owned RGBA
	// array; the parallel loop then only does the (stateless) shade maths from those bytes + normals.
	vtkSmartPointer<vtkUnsignedCharArray> mapped =
		vtkSmartPointer<vtkUnsignedCharArray>::Take(lut->MapScalars(zs, VTK_COLOR_MODE_MAP_SCALARS, 0));
	if (!mapped) return;
	const int mc = mapped->GetNumberOfComponents();      // RGBA = 4
	// The land bar's own lookup, same shape, same indexing (see aquaLandColors). Dropped if it did not
	// come back with one tuple per point -- a colour taken from the wrong index is worse than one bar.
	const bool twoBar = !perCell && landCol && landCol->GetNumberOfTuples() == pd->GetNumberOfPoints() &&
	                    isLand.size() == (size_t)pd->GetNumberOfPoints();
	const int lc = twoBar ? landCol->GetNumberOfComponents() : 0;
	// Hillshade tool: an externally computed reflectance, sampled at each point's TRUE-coord (x,y).
	// The polydata carries true data coords (the actor holds xfac/ve), so this works for the single
	// surface and for every LOD tile without either of them knowing its own grid index range.
	// …and ONLY if that reflectance was computed for THIS actor's layer. Any other layer's light is
	// not this layer's business (see externShadeOwns).
	const ExternShade *extE = externShadeOfActor(s, act);   // THIS layer's own light, or none
	const bool ext = extE != nullptr;
	// A VOLUME's slice carries the reflectance of ITS OWN node plane as a point array (88_volume.cpp,
	// volumeAttachShade): taken by node, since a vertical plane has no (x,y) map to sample.
	vtkDataArray *illA = perCell ? nullptr : pd->GetPointData()->GetArray("illum");
	const bool illOn = ext && illA && illA->GetNumberOfTuples() == pd->GetNumberOfPoints();
	// A tsunami surface normally never reaches this loop: it wears the layer picture (above). This is
	// only the case of no picture to wear yet, and then its nodes get their two bars' colours, unlit —
	// there is no second tsunami light here.
	const bool aqua = twoBar;
	// Method 7's occlusion and cast shadows (reliefOcclusion), from THIS layer's own grid: the base's
	// s->gridZ, or the extra's own. Both are stored column-major ("BCB", layout 0).
	const GridZ *gz = &s->gridZ;   // THIS layer's own grid, read where it lies
	int gnx = s->gnx, gny = s->gny;
	double ggx0 = s->gx0, ggy0 = s->gy0, gdx = s->gdx, gdy = s->gdy;
	for (auto &ex : s->extras)
		if (ex.actor.Get() == act) {
			gz = &ex.gridZ;  gnx = ex.gnx;  gny = ex.gny;  ggx0 = ex.gx0;  ggy0 = ex.gy0;
			gdx = (ex.gnx > 1) ? (ex.gx1 - ex.gx0) / (ex.gnx - 1) : 0.0;
			gdy = (ex.gny > 1) ? (ex.gy1 - ex.gy0) / (ex.gny - 1) : 0.0;
			break;
		}
	const bool haveGrid = gnx > 1 && gny > 1 && gdx != 0.0 && gdy != 0.0 && gz->size() == (size_t)gnx * gny;
	auto Zg = [&](int ix, int iy) -> double { return gz->at(ix, iy); };
	double zTop = std::numeric_limits<double>::quiet_NaN();
	if (pbrB && haveGrid && s->bakeShadows) zTop = gridTopZ(gnx, gny, Zg);
	const BakeOcclusion occ = (pbrB && haveGrid) ? makeBakeOcclusion(s, L, zTop) : BakeOcclusion();
	const bool occOn = occ.ao || occ.shadow;
	// The points are needed by the extern reflectance sampler, by day/night, which asks each node
	// where it is on the Earth, and by method 7's occlusion. Same array, one reason more to fetch it.
	vtkPoints *pts = (ext || dnOn || occOn) ? pd->GetPoints() : nullptr;
	if ((ext || dnOn || occOn) && !pts) return;
	// Where element i stands: a vertex, or -- per cell -- the square's centre, i.e. its node. Centres
	// are taken once, serially (cell traversal is not thread-safe), and only when something samples
	// by position.
	std::vector<double> ctr;
	if (perCell && pts) {
		ctr.resize((size_t)n * 2);
		vtkNew<vtkIdList> ids;
		vtkCellArray *polys = pd->GetPolys();
		for (vtkIdType c = 0; c < n && polys; ++c) {
			polys->GetCellAtId(c, ids);
			double sx = 0.0, sy = 0.0;
			const vtkIdType k = ids->GetNumberOfIds();
			for (vtkIdType q = 0; q < k; ++q) { double p[3]; pts->GetPoint(ids->GetId(q), p); sx += p[0]; sy += p[1]; }
			ctr[2 * c] = k ? sx / k : 0.0;  ctr[2 * c + 1] = k ? sy / k : 0.0;
		}
	}
	auto posOf = [&](vtkIdType i, double p[3]) {
		if (perCell) { p[0] = ctr[2 * i]; p[1] = ctr[2 * i + 1]; p[2] = 0.0; }
		else         pts->GetPoint(i, p);
	};
	vtkSmartPointer<vtkUnsignedCharArray> col = vtkSmartPointer<vtkUnsignedCharArray>::New();
	col->SetName("hillshade");
	col->SetNumberOfComponents(3);
	col->SetNumberOfTuples(n);
	// Per-point parallel: disjoint output tuples, all reads (mapped colours, normals, light L) shared
	// read-only. GetTuple(i, buf) writes the caller's own buffer, so it is safe under concurrent reads.
	vtkSMPTools::For(0, n, [&](vtkIdType iBeg, vtkIdType iEnd) {
	for (vtkIdType i = iBeg; i < iEnd; ++i) {
		double nv[3] = { 0.0, 0.0, 1.0 };
		if (nrm) nrm->GetTuple(i, nv);
		// EACH NODE FROM ITS OWN BAR: a dry node's ground elevation through the LAND lut, a wet node's
		// stage through the water one. One bar -> `twoBar` is false and this is the lookup it always was.
		const bool land = twoBar && isLand[(size_t)i] != 0;
		const unsigned char *rgb8 = land ? landCol->GetPointer(i * lc)    // land bar, at the bathymetry
		                                 : mapped->GetPointer(i * mc);    // water bar, at the stage z
		double c[3] = { rgb8[0] / 255.0, rgb8[1] / 255.0, rgb8[2] / 255.0 };
		double ei = std::numeric_limits<double>::quiet_NaN();
		if (aqua) {
			// colours only (see above)
		}
		else if (ext || illOn || lk.useHillshade) {
			if (illOn) ei = illA->GetTuple1(i);
			else if (ext) { double p[3]; posOf(i, p); ei = externShadeAt(*extE, p[0], p[1]); }
			if (lk.useHillshade)                                         // colour only when the look is unlit
				applyReliefShade(L, nv, c, std::isnan(ei) ? nullptr : &ei);  // SHARED shade (extern / grdimage / Lambert)
		}
		else if (pbrB) {                                                 // method 7: the SHARED PBR shade
			double ao = 1.0, sunVis = 1.0;
			if (occOn) {
				double p[3]; posOf(i, p);
				int ix = (int)std::lround((p[0] - ggx0) / gdx), iy = (int)std::lround((p[1] - ggy0) / gdy);
				ix = ix < 0 ? 0 : (ix > gnx - 1 ? gnx - 1 : ix);
				iy = iy < 0 ? 0 : (iy > gny - 1 ? gny - 1 : iy);
				reliefOcclusion(L, occ, Zg, gnx, gny, gdx, gdy, ix, iy, nv, ao, sunVis);
			}
			if (!volAO.empty()) { ao = volAO[(size_t)i];  sunVis = volSun[(size_t)i]; }
			applyPBRShade(L, nv, c, ao, sunVis);
		}
		// …and THEN the night, as the second factor on whatever colour the lines above decided. Never
		// instead of them: with no relief shade selected the CPT colour is what this layer looks like
		// in daylight, and this multiply is the whole of the change.
		if (dnOn) { double pw[3]; posOf(i, pw); applyDayNight(dayNightFactor(s, pw[0], pw[1]), c); }
		col->SetTypedComponent(i, 0, (unsigned char)(c[0] * 255.0 + 0.5));
		col->SetTypedComponent(i, 1, (unsigned char)(c[1] * 255.0 + 0.5));
		col->SetTypedComponent(i, 2, (unsigned char)(c[2] * 255.0 + 0.5));
	}
	});
	if (aquaTraceOn()) {
		double b[6]; act->GetBounds(b);
		fprintf(stdout, "[bake] x %8.3f..%8.3f y %8.3f..%8.3f | hill=%d grd=%d twoBar=%d ext=%d n=%lld\n",
		        b[0], b[1], b[2], b[3], (int)lk.useHillshade, (int)lk.hillGrd, (int)twoBar, (int)ext,
		        (long long)n);
		fflush(stdout);
	}
	att->AddArray(col);                             // per vertex, or per square (perCell)
	if (perCell) m->SetScalarModeToUseCellFieldData();
	else         m->SetScalarModeToUsePointFieldData();
	m->SelectColorArray("hillshade");
	m->SetColorModeToDirectScalars();               // use the baked RGB verbatim (no LUT)
	m->ScalarVisibilityOn();
}

// Apply the per-surface MATERIAL + hillshade colouring for one actor, honouring the Scene's
// style toggles. Shared by applyShading (all actors) and ensureNodeActor (each new LOD tile),
// so a tile built mid-flight matches the rest.
static void applySurfStyle(Scene *s, vtkActor *a) {
	const LayerShade &lk = lookOfActor(s, a);   // THIS layer's own look, never the window's
	vtkProperty *prop = a->GetProperty();
	prop->SetOpacity(lk.opacity);              // so a tile meshed or re-added later is as see-through as the rest
	// AN AQUAMOTO SURFACE IS ALWAYS UNLIT. Its colours are baked PER NODE, per side, by
	// hillshadeMapper, so the renderer must show them verbatim — and, decisively, the material may not
	// depend on the window look: that look is written when a side is aimed, and flipping the actor
	// between lit and unlit re-rendered BOTH halves of the tank on a one-side act. Keyed off the layer
	// having two surfaces (`aquaBathyZ`), never off a light.
	// …THE TANK's surfaces, not every actor in a tsunami window: a grid opened into it (layer0.grd) is
	// an extra with its own look, and it was forced unlit here — loaded dark, and no illumination
	// method could ever reach it (SACRED_LAW.md: one grid never touches another).
	if (!s->aquaBathyZ.empty() && !s->aquaLandMask.empty() && extraIndexOfActor(s, a) < 0) {
		prop->SetInterpolationToFlat();
		prop->SetAmbient(1.0); prop->SetDiffuse(0.0); prop->SetSpecular(0.0);
		prop->SetAmbientColor(1.0, 1.0, 1.0);
		hillshadeMapper(s, a);
		return;
	}
	if (lk.noShade) {
		// No illumination at all: flat, fully ambient, so the CPT colour shows exactly as the colour
		// bar says. hillshadeMapper below reverts the mapper to live CPT scalars (useHillshade is off
		// whenever this is on), so nothing modulates the colour either.
		prop->SetInterpolationToFlat();
		prop->SetAmbient(1.0); prop->SetDiffuse(0.0); prop->SetSpecular(0.0);
		prop->SetAmbientColor(1.0, 1.0, 1.0);
	}
	else if (lk.useHillshade || lookBakesPBR(lk, isVolumeSliceActor(s, a))) {
		// Baked shade IS the shading -> render UNLIT (flat ambient) so colours show verbatim.
		prop->SetInterpolationToFlat();
		prop->SetAmbient(1.0); prop->SetDiffuse(0.0); prop->SetSpecular(0.0);
		prop->SetAmbientColor(1.0, 1.0, 1.0);
	}
	else if (s->matteSurf) {
		prop->SetInterpolationToPhong();
		prop->SetSpecular(0.0); prop->SetAmbient(0.25); prop->SetDiffuse(0.9);
	}
	else {
		// Restore VTK property defaults first: the hillshade branch leaves Diffuse=0/Ambient=1,
		// and PBR albedo = Diffuse-coeff * DiffuseColor, so a leftover Diffuse=0 renders the
		// surface near-black. Reset before re-asserting PBR.
		prop->SetAmbient(0.0); prop->SetDiffuse(1.0); prop->SetSpecular(0.0);
		prop->SetAmbientColor(1.0, 1.0, 1.0);
		prop->SetInterpolationToPBR();
		prop->SetMetallic(lk.metallic);
		prop->SetRoughness(lk.roughness);
		prop->SetBaseIOR(lk.ior);
	}
	hillshadeMapper(s, a);   // bake or revert the per-node colours to match the material
}

// (Re)assemble the post-process pass chain from the Scene's toggles, then apply
// the live material/light values. Called at setup and from the Shading dock.
static void applyShading(Scene *s) {
	// ANY shading input just changed (mode, sun, sliders, the Hillshade tool's reflectance). Bumping
	// this invalidates every cached LOD tile's colours exactly once — a tile compares its own stamp on
	// its way back into the scene, so it re-bakes when the look really changed and never otherwise.
	++s->styleGen;
	// material — PBR on the RELIEF SURFACE ONLY. The drape is a textured picture and MUST
	// stay Phong: VTK's PBR shader samples only SetBaseColorTexture, so a PBR drape ignores
	// its SetTexture and renders flat grey. Do NOT touch s->drape's material here.
	// Per-surface material + hillshade colouring. matteSurf (fv colour mesh) stays PURE-DIFFUSE
	// Phong (glossy PBR + bright sky IBL mirrored a grey specular highlight onto up-facing crest
	// facets — the "grey top row"); useHillshade renders UNLIT with baked CPT*shade colours; else
	// PBR. applySurfStyle runs at setup AND on every shading slider, so it must re-assert the
	// material each call or a slider would re-clobber it.
	// The gizmo's light first (why it is muted: below, at the shadow pass): the bakes read whether it is on.
	if (s->giz && s->giz->light)
		s->useShadows ? s->giz->light->SwitchOff() : s->giz->light->SwitchOn();
	for (vtkActor *a : surfActors(s))     // all tiles (tiled grid) or the single surface
		applySurfStyle(s, a);
	// Dropped GRID surfaces (extras) are shaded too, so the Shading dock controls them like the
	// primary relief — each hillshades with its own CPT (hillshadeMapper prefers the actor's LUT).
	// Image extras are textured pictures (kept unlit) and are left untouched.
	for (auto &ex : s->extras)
		if (!ex.isImage && ex.actor) applySurfStyle(s, ex.actor.Get());
	// …and the IMAGE extras, which no bake reaches, get the day/night factor written into their own
	// texture. A no-op unless day/night is on (or was, on this layer — then it restores it).
	for (auto &ex : s->extras)
		if (ex.isImage) dayNightImageLayer(s, ex);
	// key light: aim from azimuth (deg from north, clockwise) + elevation.
	// dir points FROM the scene TO the sun; for a directional light only the
	// Position-minus-FocalPoint direction matters.
	{
		// The renderer holds ONE light rig -- OpenGL cannot give each raster its own -- so it is aimed
		// by the ACTIVE layer's sun, the same layer the dock is editing. The BAKED relief shade, which is
		// what a grid's look actually is, is computed per layer on the CPU and does follow each layer's own.
		const LayerShade &lkS = activeLook(s);
		const double az = lkS.lightAz * vtkMath::Pi() / 180.0;
		const double el = lkS.lightEl * vtkMath::Pi() / 180.0;
		const double dx = std::sin(az) * std::cos(el);   // east
		const double dy = std::cos(az) * std::cos(el);   // north
		const double dz = std::sin(el);                  // up
		s->keyLight->SetFocalPoint(0.0, 0.0, 0.0);
		s->keyLight->SetPosition(dx, dy, dz);
		s->keyLight->SetIntensity(s->lightIntensity);
		s->fillLight->SetIntensity(s->fillIntensity);
		// ON A 3-D BODY ONLY, the same direction is read in the CAMERA's frame instead of the world's.
		// Everything above is untouched for a flat map — this branch cannot be reached unless s->globe
		// is up, so an ordinary grid's lighting is exactly what it always was.
		// Why: azimuth/elevation is a MAP-frame direction. On the flat map every normal is +Z, so one
		// fixed world direction lights the whole scene. A sphere or a cube has no single map frame, so
		// that same fixed direction leaves whole faces (and the globe's trailing limb) on the ambient
		// floor alone. A CAMERA light takes its position in camera coordinates (+x right, +y up, +z
		// toward the viewer) and VTK re-derives it every frame, so az/el keeps meaning "from the left /
		// above / in front of me" however the trackball has turned the planet, with no per-frame code.
		// This is the LIT (PBR / VTK illumination) half of the problem only. The BAKED half — a
		// hillshade computed from world normals because hillshadeMapper was reading the transformed
		// end of the pipeline — is fixed at its own source, in hillshadeMapper below; a baked colour
		// cannot be rescued by any light, which is exactly how the two were told apart.
		// The gizmo's light is included because it is the one that decides the picture: enableGizmo
		// (20_gizmo.cpp) adds a SECOND scene light at intensity 1.4, brighter than the key light, fixed
		// at world (0.6, 0.4, 1.0). Aiming only the key light left that one still blacking out whatever
		// face had turned away from it. Its direction is kept verbatim — this does not re-tune the
		// gizmo's rig, only the frame that direction is expressed in. (20_gizmo.cpp is not edited;
		// applyShading already reaches into s->giz->light for the cast-shadow toggle.)
		const int lt = s->globe ? VTK_LIGHT_TYPE_CAMERA_LIGHT : VTK_LIGHT_TYPE_SCENE_LIGHT;
		s->keyLight->SetLightType(lt);
		if (s->giz && s->giz->light) {
			s->giz->light->SetLightType(lt);
			s->giz->light->SetPosition(0.6, 0.4, 1.0);
			s->giz->light->SetFocalPoint(0.0, 0.0, 0.0);
		}
	}
	// The gizmo adds its OWN bright (1.4) scene light to s->ren (20_gizmo enableGizmo). It is a
	// shadow-caster (non-headlight, non-positional) brighter than the sun, shining from a fixed
	// near-overhead direction, so it floods the sun's cast shadows and bakes a competing second
	// shadow map -> toggling "Cast shadows" looked like it did nothing. Cast-shadows and the gizmo
	// light are alternatives: the gizmo light is muted while shadows are on (at the top of this function).
	// IBL — vtkRenderer (9.6) has no env-intensity setter, so bake the gain into
	// the texture (rebuilt only when the value actually moved, to keep sliders cheap).
	if (s->useIBL) {
		static double lastGain = -1.0;
		if (!s->envTex || s->envIntensity != lastGain) {
			s->envTex = makeSkyEnv(s->envIntensity);
			lastGain = s->envIntensity;
		}
		s->ren->UseImageBasedLightingOn();
		s->ren->SetEnvironmentTexture(s->envTex);
	} else {
		s->ren->UseImageBasedLightingOff();
		s->ren->SetEnvironmentTexture(nullptr);
	}
	// pass chain: base -> [SSAO] -> [tone] -> [FXAA]
	// base is either the cast-shadow camera pass (sun self-shadowing) or the plain render steps.
	// The shadow graph is built ONCE and cached on the Scene (rebuilding passes leaks GPU FBOs):
	// only keyLight casts (fillLight is a headlight, which the baker skips), so terrain shadows
	// fall along the sun azimuth/elevation and track the light sliders for free.
	//
	// A VOLUME carries its occlusion and its shadows in its own colours (volumeOcclusion, above): with nothing in the window
	// that VTK lights, the two passes have nothing to do but darken it a second time.
	bool lit = false, vols = false;
	for (vtkActor *a : surfActors(s))
		if (a && a->GetVisibility()) lit = true;
	for (auto &ex : s->extras) {
		if (!ex.actor || !ex.actor->GetVisibility() || ex.isImage) continue;
		if (ex.vol) vols = true;
		else        lit = true;
	}
	const bool volOnly = vols && !lit;
	vtkSmartPointer<vtkRenderPass> chain;
	if (s->useShadows && !volOnly) {
		if (!s->shadowCam) {
			// shared opaque sequence (lights + opaque), used by BOTH the depth-map baker and the
			// shadowed main pass so they rasterise identical geometry.
			vtkNew<vtkLightsPass>           lights;
			vtkNew<vtkOpaquePass>           opaque;
			vtkNew<vtkSequencePass>         opaqueSeq;
			vtkNew<vtkRenderPassCollection> opaquePasses;
			opaquePasses->AddItem(lights);
			opaquePasses->AddItem(opaque);
			opaqueSeq->SetPasses(opaquePasses);

			s->shadowBaker = vtkSmartPointer<vtkShadowMapBakerPass>::New();
			s->shadowBaker->SetOpaqueSequence(opaqueSeq);
			s->shadowBaker->SetResolution(s->shadowRes);

			vtkNew<vtkShadowMapPass> shadow;
			shadow->SetShadowMapBakerPass(s->shadowBaker);
			shadow->SetOpaqueSequence(opaqueSeq);

			// full scene sequence: lights -> shadowed opaque -> translucent -> volumetric -> overlay.
			vtkNew<vtkTranslucentPass>      translucent;
			vtkNew<vtkVolumetricPass>       volumetric;
			vtkNew<vtkOverlayPass>          overlay;
			vtkNew<vtkSequencePass>         seq;
			vtkNew<vtkRenderPassCollection> passes;
			passes->AddItem(lights);
			passes->AddItem(shadow);
			passes->AddItem(translucent);
			passes->AddItem(volumetric);
			passes->AddItem(overlay);
			seq->SetPasses(passes);

			s->shadowCam = vtkSmartPointer<vtkCameraPass>::New();   // owns the whole graph above
			s->shadowCam->SetDelegatePass(seq);
		}
		s->shadowBaker->SetResolution(s->shadowRes);
		chain = s->shadowCam;
	} else {
		chain = vtkSmartPointer<vtkRenderStepsPass>::New();
	}
	// WHICH EFFECT PASSES THIS WINDOW REALLY RUNS. Each keeps full-window GPU buffers (SSAO the biggest:
	// float colour + position + normal + depth), which on an integrated GPU are SYSTEM memory -- measured
	// ~336 MB for an EMPTY window at 2503x1879 (2026-11-13). So: none in a window with nothing to draw,
	// no SSAO in the flat 2-D map unless asked for there (Scene::ssaoIn2D), and a pass that drops out is
	// RELEASED, not kept: its buffers otherwise stayed allocated for the life of the window.
	const bool content = !s->emptyStart;
	const bool doSSAO  = content && !volOnly && s->useSSAO && (!s->flat2d || s->ssaoIn2D);
	const bool doTone  = content && s->useTone;
	const bool doFXAA  = content && s->useFXAA;
	auto releasePass = [s](auto &pass) {
		if (!pass) return;
		if (s->widget && s->widget->renderWindow()) {
			s->widget->makeCurrent();                        // its buffers live in this window's context
			pass->ReleaseGraphicsResources(s->widget->renderWindow());
			s->widget->doneCurrent();
		}
		pass = nullptr;
	};
	if (!doSSAO) releasePass(s->ssao);
	if (!doTone) releasePass(s->tone);
	if (!doFXAA) releasePass(s->fxaa);
	if (doSSAO) {
		if (!s->ssao) s->ssao = vtkSmartPointer<vtkSSAOPass>::New();
		s->ssao->SetRadius(s->ssaoRadius);
		s->ssao->SetBias(s->ssaoBias);
		s->ssao->SetKernelSize(256);
		s->ssao->BlurOn();
		s->ssao->SetDelegatePass(chain);
		chain = s->ssao;
	}
	if (doTone) {
		if (!s->tone) s->tone = vtkSmartPointer<vtkToneMappingPass>::New();
		s->tone->SetToneMappingType(vtkToneMappingPass::NeutralPBR);
		s->tone->SetDelegatePass(chain);
		chain = s->tone;
	}
	if (doFXAA) {
		if (!s->fxaa) s->fxaa = vtkSmartPointer<vtkOpenGLFXAAPass>::New();
		s->fxaa->SetDelegatePass(chain);
		chain = s->fxaa;
	}
	s->ren->SetPass(chain);
	rebakeLayerImage(s);   // flat-image mode: relight the drape texture to match the new state (shared shade)
	syncShadeChecks(s);    // keep the Shading-dock checkboxes in sync with the live state
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// WHICH RELIEF LOOK THE WINDOW WEARS — the one place that decides it, for every caller.
//
// The four looks are alternatives, so choosing one is a single act: drop whatever external
// reflectance was loaded (a look computed here REPLACES a loaded Illumination model), set the flags
// that `applyShading` / `applyReliefShade` read, and re-shade. The Shading dock's checkboxes used to
// write those flags themselves, inside a lambda captured over the boxes — which meant the maths was
// reachable ONLY by clicking that dock. The Illumination dialog's methods 4 (grdimage) and 5
// (Lambert) ARE these two looks, so they come through here rather than growing a second copy of a
// reflectance this file already owns (SACRED_LAW.md: same operation, always the same function).
//
// It deliberately does NOT touch a checkbox: `applyShading` ends in `syncShadeChecks`, which derives
// the dock from the live flags. So the dock follows whoever set the look, and the day the dock's two
// hillshade boxes are removed this function and its callers are unaffected — nothing here knows a
// checkbox exists.
// CAST SHADOWS IS NOT A LOOK. It is a render PASS on the VTK path — the sun's own self-shadowing,
// a sibling of SSAO, tone mapping and FXAA, not a way of deriving a reflectance. The Shading dock
// used to put it in the exclusive group with the three real looks, which is why it was mistaken for
// one; `Scene::useShadows` is an independent flag, owned by the VTK (PBR) method's own checkbox.
enum ReliefLook { RL_None = 0, RL_PBR, RL_HillLambert, RL_HillGrdimage };

// `keepExternShade` exists for exactly one caller: RESTORING a saved snapshot (Load Session /
// movie's restore_view, through gmtvtk_apply_scene_state). Picking a look is a user action that
// replaces whatever Illumination model was loaded; putting a snapshot back is not -- the session
// restores the model itself (its own :illum recipe) and this must not throw it away a moment later.
// Same function, one parameter, never a second look setter for the restore path.
static void sceneSetReliefLook(Scene *s, int look, bool keepExternShade = false) {
	if (!s) return;
	if (!keepExternShade)
		dropExternShade(s);             // a look picked here replaces a loaded Illumination model
	// The look lands on the ACTIVE layer -- picking "Lambert" over a gravity anomaly must not
	// re-shade the bathymetry underneath it (SACRED_LAW.md: each grid independent of any other).
	LayerShade &lkA = activeLook(s);
	lkA.useHillshade = (look == RL_HillLambert || look == RL_HillGrdimage);
	lkA.hillGrd      = (look == RL_HillGrdimage);
	lkA.litBake      = (look == RL_PBR);
	lkA.picked       = true;                // a method was chosen on this layer (see LayerShade::picked)
	// A LOOK IS THE WINDOW'S, NOT ONE SIDE'S. An Aquamoto layer keeps a light snapshot per side so the
	// dock can edit water and land independently — but the LOOK (VTK PBR / grdimage / Lambert / none)
	// is the whole window's choice, and it must land on BOTH. It used to reach only the side the Shade
	// Water/Land radio happened to select (rebakeLayerImage snapshots that one), so picking "VTK (PBR)"
	// lit the water with it and left the land on whatever it had — the two halves permanently out of
	// step, and the method the user chose never applied to land at all.
	// Only the three LOOK flags are copied: each side's own sun, gain and ambience stay its own.
	// …and ONLY when the look is the TANK's — the active layer is not another grid. A look picked for
	// a grid opened into a tsunami window (layer0.grd) used to be copied onto both tank sides too, so
	// lighting that grid re-lit the tank (SACRED_LAW.md: one grid never touches another).
	if (!activeExtraOf(s))
		for (AquaSideShade *A : { &s->aquaWaterShade, &s->aquaLandShade })
			if (A->valid) { A->useHillshade = lkA.useHillshade; A->hillGrd = lkA.hillGrd; A->litBake = lkA.litBake; }
	applyShading(s);                     // …which re-syncs the dock and re-bakes a flat image
	if (s->syncFlatEnable) s->syncFlatEnable();   // which sliders are live depends on the chosen look
}

// THE SAME ACT, AIMED AT ONE AQUAMOTO SIDE. A tsunami layer is two images standing on two surfaces
// (SACRED_LAW.md, two-surface illumination law), so water and land each get their OWN method — the
// two palette buttons beside Shade Water / Shade Land aim the Illumination dialog at one of them.
// `side`: 1 = LAND, anything else = WATER.
//
// The look flags are written where every look is written (the live `activeLook`), and the side's own
// snapshot is then taken by `snapshotShade` — the VERY function a Shading-dock edit snapshots with, so
// a side aimed here and a side edited in the dock are described by one piece of code, never two. The
// OTHER side's snapshot is not touched, which is what leaves its own method standing.
static void sceneSetReliefLookAquaSide(Scene *s, int look, int side, bool keepExternShade = false) {
	if (!s) return;
	if (!keepExternShade)
		dropExternShadeSide(s, side);    // a look picked here replaces THIS side's loaded model
	// THE WINDOW LOOK IS NOT TOUCHED. Writing the three flags into `activeLook` was the last piece of
	// this operation that both sides could see: `applySurfStyle` keys the actor's MATERIAL off them,
	// so aiming the water flipped the whole tank between lit and unlit and the land visibly changed
	// with it. The choice belongs to the side that was aimed, and nowhere else.
	// `aquaShadeSelWater` is NOT touched either: it is a SELECTOR (which side the colour bar shows /
	// the radio names), and aiming one side's light may not move what the other side displays.
	AquaSideShade &A = (side == 1) ? s->aquaLandShade : s->aquaWaterShade;
	A = snapshotShade(s);                // the live sun / gain / material the dialog just wrote…
	A.useHillshade = (look == RL_HillLambert || look == RL_HillGrdimage);   // …with THIS side's look
	A.hillGrd      = (look == RL_HillGrdimage);
	A.litBake      = (look == RL_PBR);
	applyShading(s);
	if (s->syncFlatEnable) s->syncFlatEnable();
}

// Add a GMTdataset overlay (lines or points) to an existing scene. `xyz` is npts
// triples (x,y,z) in TRUE data coords; `segoff` holds nseg+1 offsets so segment k is
// points [segoff[k], segoff[k+1]). mode 0 = points, 1 = polylines. The actor gets the
// surface's base scale (xfac/zfac/VE) so it sits in register, and a coincident-topology
// offset toward the camera so it wins the depth tie with the surface (draws on top).
// Rebuild the Scene Objects panel: one checkbox per scene element (surface, image
// drape, each line/point overlay) that toggles the actor's visibility. Re-called
// whenever the overlay set changes, since overlays are added after the window shows.
// `zfac` is THIS layer's own axis mapping (sceneZRefFor over its own z range) and `ve` its own
// exaggeration, so the normal correction describes the relief exactly AS DRAWN -- which, the VE
// being defined against the displayed dimensions, is also the relief the eye sees.
