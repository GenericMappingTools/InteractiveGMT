// 87_vtkio.cpp — the file formats VTK reads and writes natively.
//
// Everything else in iGMT reaches disk through GMT.jl / GDAL on the Julia side; these are the
// families neither can parse (`gmtread` on a .vtp or a .glb just errors), so they are caught BEFORE
// the Julia read path (`_open_spec_into`, src/drop.jl) and handled here instead. `.hdf` / `.h5` are
// NOT ours — those stay with GDAL; only VTK's own `.vtkhdf` is claimed.
//
// Read covers every VTK dataset type plus the common 3-D MESH-EXCHANGE formats. Generic readers do
// the sniffing wherever one exists (the whole XML family, the whole legacy family), so the
// per-extension table below is as short as the formats allow:
//
//   .vti .vtr .vts .vtp .vtu + .pvti/.pvtr/.pvts/.pvtp/.pvtu   vtkXMLGenericDataObjectReader
//   .vtm .vtmb                                                  vtkXMLMultiBlockDataReader
//   .vtk (legacy, any dataset type)                             vtkGenericDataObjectReader
//   .vtkhdf                                                     vtkHDFReader
//   .ply                                                        vtkPLYReader
//   .obj                                                        vtkOBJReader
//   .stl                                                        vtkSTLReader
//   .off                                                        vtkOFFReader
//   .byu                                                        vtkBYUReader
//   .gltf .glb                                                  vtkGLTFReader
//
// What arrives is then mapped onto the display paths iGMT ALREADY has — never a new kind of scene
// object (SACRED_LAW.md: same operation, same function):
//
//   axis-aligned, uniformly spaced 2-D structured data  -> a GRID layer (colorbar, shading,
//                                                          hillshade, hover readout — all free)
//   anything with polygon cells                          -> the FV mesh path (gmtvtk_view_fv /
//                                                          gmtvtk_promote_fv_h)
//   line cells only                                      -> a line overlay
//   points only                                          -> a point cloud
//
// A volume, a curvilinear grid or an unstructured mesh is reduced to its bounding SURFACE first
// (vtkDataSetSurfaceFilter) — the polydata every one of those paths speaks.
//
// The mesh-exchange formats need nothing else: every one of them hands back plain vtkPolyData (or,
// for glTF, a multiblock of it), which is exactly what `vtkioFromPolyData` already consumes. They
// are NOT a second import path — adding one would be the fork SACRED_LAW.md forbids; they are three
// more lines in the reader table and nothing more.
//
// TWO things they brought that the VTK families never exercised, both handled at the read door:
//   * a SCENE, not a dataset. A glTF file is a whole scene graph and comes back as a multiblock of
//     many meshes; taking "the first block" (which is right for a .vtm, whose blocks are alternative
//     representations of one thing) would display one chair out of a room. `vtkioResolveDataSet`
//     MERGES the leaves instead — see there for when it does not.
//   * a different UP AXIS. glTF is Y-up by specification; iGMT, like every VTK scene it builds, is
//     Z-up, so a model read straight in lies on its side. The rotation belongs to the FORMAT, so it
//     is applied here at the read door (`vtkioYUpToZUp`) and nowhere downstream.

// What a VTK file turned into, ready to hand to an existing iGMT builder. Exactly one of the four
// kinds is filled; `detail` is a short human description for the status bar.
struct VtkIoLoad {
	enum Kind { None = 0, Grid, Mesh, Lines, Points, Volume };
	Kind kind = None;
	// Volume: the dataset the volume layer is built on (vtkioAsVolume). `lattice` = a vtkRectilinearGrid
	// with increasing axes carrying the values (its slices are node planes); otherwise any 3-D dataset,
	// sliced by cut planes. `vval` is the one-component point array it is coloured by.
	vtkSmartPointer<vtkDataSet> vds;
	vtkSmartPointer<vtkDataArray> vval;
	bool lattice = false;
	// Grid
	std::vector<float> z;
	int    nx = 0, ny = 0;
	double x0 = 0, x1 = 1, y0 = 0, y1 = 1;
	// Mesh / Lines / Points (xyz is shared; mesh adds the cell arrays, lines the segment offsets)
	std::vector<double> xyz;
	std::vector<int>    sides, indices, segoff;
	// The mesh's OWN colours, when the file carries them: `vrgb` per vertex (nv*3, 0..255) — PLY's
	// red/green/blue, glTF COLOR_0, an OBJ's `v x y z r g b` — or `frgb` per face (nfaces*3), which
	// is what a .vtu/.vtp with cell colours has. At most one is filled (`vtkioColorArray` picks
	// point data first) and both are empty for a file with no colour, which is then shaded by height
	// exactly as before.
	std::vector<unsigned char> vrgb, frgb;
	// A glTF's colour pictures as one (vtkioGltfPicture), and the geometry with its coordinates into it.
	vtkSmartPointer<vtkImageData> pic;
	vtkSmartPointer<vtkPolyData>  picPD;
	vtkSmartPointer<vtkGLTFReader> anim;      // the reader, kept when the file has an animation to play
	vtkSmartPointer<vtkPolyData>  splat;      // the blobs of a .splat (vtkioReadSplat); the mesh arrays then hold only their box
	double z0 = 0, z1 = 1;
	std::string detail;
};

// The far-to-near order made on the graphics card, straight into the index buffer the blobs are drawn with.
// Needs OpenGL 4.3 (compute shaders); without it make() returns false and the processor sorts (SplatHelper).
// A radix sort on 16-bit depths, 4 bits at a time: each invocation counts, then moves, its own run of 256 blobs
// in order, so blobs of equal depth keep their places. The GL names are numbers here: Mac headers stop at 4.1.
class SplatCardSort {
public:
	bool make(vtkPoints *pts, const double c[3], int index_buffer, bool new_points) {
		QOpenGLContext *now = QOpenGLContext::currentContext();
		if (!now || failed || now->isOpenGLES() || now->format().version() < qMakePair(4, 3)) return false;
		QOpenGLExtraFunctions *g = now->extraFunctions();
		const unsigned n = (unsigned)pts->GetNumberOfPoints(), runs = (n + 255) / 256, sums = (16 * runs + 511) / 512;
		GLint most = 0, was = 0;
		g->glGetIntegerv(0x90DE, &most);                       // GL_MAX_SHADER_STORAGE_BLOCK_SIZE
		if (most > 0 && 12ull * n > (unsigned long long)most) return false;
		g->glGetIntegerv(0x8B8D, &was);                        // GL_CURRENT_PROGRAM: VTK's, put back below
		if (now != ctx) { ctx = now;  std::fill(prog, prog + 6, 0u);  std::fill(buf, buf + 5, 0u);  size = 0; }
		if (!prog[0] && !compile(g)) { failed = true;  return false; }
		if (new_points || size != n) {
			for (int k = 0; k < 8 && g->glGetError(); k++) {}
			if (!buf[0]) g->glGenBuffers(5, buf);
			const qopengl_GLsizeiptr bytes[5] = { 12ll * n, 8ll * n, 8ll * n, 64ll * runs, 4ll * sums };
			for (int k = 0; k < 5; k++) {
				g->glBindBuffer(ssbo, buf[k]);
				g->glBufferData(ssbo, bytes[k], k ? nullptr : pts->GetVoidPointer(0), 0x88E4);      // GL_STATIC_DRAW
			}
			if (g->glGetError()) { release();  return false; }     // no room on the card
			size = n;
		}
		double b[6], lo = 0, hi = 0;                           // the depths there can be, from the blobs' box
		pts->GetBounds(b);
		for (int k = 0; k < 3; k++) { lo += std::min(c[k] * b[2*k], c[k] * b[2*k+1]);  hi += std::max(c[k] * b[2*k], c[k] * b[2*k+1]); }
		g->glBindBufferBase(ssbo, 0, buf[0]);
		g->glBindBufferBase(ssbo, 3, buf[3]);
		g->glBindBufferBase(ssbo, 4, buf[4]);
		g->glBindBufferBase(ssbo, 5, (GLuint)index_buffer);
		auto run = [&](int stage, unsigned jobs, int pass) {
			const GLuint p = prog[stage];
			g->glUseProgram(p);
			g->glBindBufferBase(ssbo, 1, buf[1 + (pass & 1)]);
			g->glBindBufferBase(ssbo, 2, buf[2 - (pass & 1)]);
			g->glUniform1ui(g->glGetUniformLocation(p, "n"), n);
			g->glUniform1ui(g->glGetUniformLocation(p, "runs"), runs);
			g->glUniform1ui(g->glGetUniformLocation(p, "jobs"), jobs);
			g->glUniform1ui(g->glGetUniformLocation(p, "pass"), (unsigned)pass);
			g->glUniform4f(g->glGetUniformLocation(p, "sight"), (float)c[0], (float)c[1], (float)c[2], (float)lo);
			g->glUniform1f(g->glGetUniformLocation(p, "scale"), hi > lo ? (float)(65535 / (hi - lo)) : 0.f);
			g->glDispatchCompute((jobs + 63) / 64, 1, 1);
			g->glMemoryBarrier(0x2000 | 0x2);                  // the next stage reads it, the draw takes it as indices
		};
		run(0, runs, 0);
		for (int pass = 0; pass < 4; pass++) {
			run(1, runs, pass);
			run(2, sums, pass);
			run(3, 1, pass);
			run(4, sums, pass);
			run(5, runs, pass);
		}
		g->glUseProgram((GLuint)was);
		return true;
	}
	void release() {
		if (ctx && ctx == QOpenGLContext::currentContext()) {
			QOpenGLExtraFunctions *g = ctx->extraFunctions();
			for (GLuint p : prog) if (p) g->glDeleteProgram(p);
			if (buf[0]) g->glDeleteBuffers(5, buf);
		}
		ctx = nullptr;                                         // the names died with their context otherwise
	}
private:
	static constexpr GLenum ssbo = 0x90D2;                     // GL_SHADER_STORAGE_BUFFER
	QPointer<QOpenGLContext> ctx;
	GLuint prog[6] = {}, buf[5] = {};                          // positions, two lists of (depth, blob), counts, sums
	unsigned size = 0;
	bool failed = false;

	bool compile(QOpenGLExtraFunctions *g) {
		static const char *const text = R"(
layout(local_size_x = 64) in;
layout(std430, binding = 0) readonly buffer B0 { float xyz[]; };
layout(std430, binding = 1) buffer B1 { uvec2 src[]; };
layout(std430, binding = 2) buffer B2 { uvec2 dst[]; };
layout(std430, binding = 3) buffer B3 { uint cnt[]; };
layout(std430, binding = 4) buffer B4 { uint sum[]; };
layout(std430, binding = 5) writeonly buffer B5 { uint order[]; };
uniform uint n, runs, jobs, pass;
uniform vec4 sight;
uniform float scale;
void main() {
	uint t = gl_GlobalInvocationID.x;
	if (t >= jobs) return;
	uint i0 = 256u * t, i1 = min(i0 + 256u, n), c0 = 512u * t, c1 = min(c0 + 512u, 16u * runs);
#if STAGE == 0
	for (uint i = i0; i < i1; i++) {
		float v = dot(sight.xyz, vec3(xyz[3u*i], xyz[3u*i+1u], xyz[3u*i+2u])) - sight.w;
		src[i] = uvec2(uint(clamp(v * scale, 0.0, 65535.0)), i);
	}
#elif STAGE == 1
	uint h[16];
	for (uint d = 0u; d < 16u; d++) h[d] = 0u;
	for (uint i = i0; i < i1; i++) h[(src[i].x >> (4u * pass)) & 15u]++;
	for (uint d = 0u; d < 16u; d++) cnt[d * runs + t] = h[d];
#elif STAGE == 2
	uint s = 0u;
	for (uint c = c0; c < c1; c++) s += cnt[c];
	sum[t] = s;
#elif STAGE == 3
	uint s = 0u, m = (16u * runs + 511u) / 512u;
	for (uint k = 0u; k < m; k++) { uint v = sum[k];  sum[k] = s;  s += v; }
#elif STAGE == 4
	uint s = sum[t];
	for (uint c = c0; c < c1; c++) { uint v = cnt[c];  cnt[c] = s;  s += v; }
#else
	uint h[16];
	for (uint d = 0u; d < 16u; d++) h[d] = cnt[d * runs + t];
	for (uint i = i0; i < i1; i++) {
		uvec2 e = src[i];
		uint to = h[(e.x >> (4u * pass)) & 15u]++;
		if (pass == 3u) order[to] = e.y;
		else dst[to] = e;
	}
#endif
}
)";
		for (int k = 0; k < 6; k++) {
			const std::string all = "#version 430\n#define STAGE " + std::to_string(k) + text;
			const char *p = all.c_str();
			const GLuint sh = g->glCreateShader(0x91B9);       // GL_COMPUTE_SHADER
			GLint ok = 0;
			g->glShaderSource(sh, 1, &p, nullptr);
			g->glCompileShader(sh);
			prog[k] = g->glCreateProgram();
			g->glAttachShader(prog[k], sh);
			g->glLinkProgram(prog[k]);
			g->glGetProgramiv(prog[k], 0x8B82, &ok);           // GL_LINK_STATUS
			if (!ok) {
				char log[600] = {};
				g->glGetShaderInfoLog(sh, sizeof(log) - 1, nullptr, log);
				std::fprintf(stderr, "Gaussian splats: the card cannot sort them, the processor will. %s\n", log);
			}
			g->glDeleteShader(sh);
			if (!ok) return false;
		}
		return true;
	}
};

// 3-D GAUSSIAN SPLATS: a scene made of soft see-through blobs. Each is blended over what is behind it, so
// they are drawn far to near, and VTK's mapper draws them as they come. This helper orders them each
// time the view turns: on the graphics card (SplatCardSort) or, without OpenGL 4.3, on the processor, which
// sends the card only the new ORDER (4 bytes per blob).
class SplatHelper : public vtkOpenGLPointGaussianMapperHelper {
public:
	static SplatHelper *New();
	vtkTypeMacro(SplatHelper, vtkOpenGLPointGaussianMapperHelper);
	int *sorted_on = nullptr;                 // the mapper's note of who sorted last
	void ReleaseGraphicsResources(vtkWindow *w) override {
		card.release();
		this->Superclass::ReleaseGraphicsResources(w);
	}
protected:
	~SplatHelper() override { card.release(); }
	void BuildBufferObjects(vtkRenderer *ren, vtkActor *act) override {
		this->Superclass::BuildBufferObjects(ren, act);
		fresh = true;                         // the blobs are back in the file's order
	}
	void RenderPieceDraw(vtkRenderer *ren, vtkActor *act) override {
		sort_blobs(ren, act);
		this->Superclass::RenderPieceDraw(ren, act);
	}
private:
	double dir[3] = { 0, 0, 0 };              // the view direction the order was made for
	bool fresh = true;
	SplatCardSort card;
	std::vector<float> dep;
	std::vector<unsigned short> key;
	std::vector<unsigned int> idx;

	void sort_blobs(vtkRenderer *ren, vtkActor *act) {
		vtkPoints *pts = this->CurrentInput ? this->CurrentInput->GetPoints() : nullptr;
		auto *xyz = pts ? vtkFloatArray::SafeDownCast(pts->GetData()) : nullptr;
		auto *ibo = this->Primitives[PrimitivePoints].IBO;
		const size_t n = xyz ? (size_t)xyz->GetNumberOfTuples() : 0;
		if (n < 2 || ibo->IndexCount != n) return;
		vtkMatrix4x4 *V = ren->GetActiveCamera()->GetViewTransformMatrix(), *M = act->GetMatrix();
		double c[3];                          // depth towards the eye, in the blobs' own coordinates
		for (int j = 0; j < 3; j++)
			c[j] = V->GetElement(2, 0) * M->GetElement(0, j) + V->GetElement(2, 1) * M->GetElement(1, j) + V->GetElement(2, 2) * M->GetElement(2, j);
		vtkMath::Normalize(c);
		if (!fresh && vtkMath::Distance2BetweenPoints(c, dir) < 1e-10) return;
		const bool on_card = !qEnvironmentVariableIsSet("INTERACTIVEGMT_SPLAT_CPU") && card.make(pts, c, ibo->GetHandle(), fresh);
		std::copy(c, c + 3, dir);
		fresh = false;
		if (sorted_on) *sorted_on = on_card ? 1 : 2;
		if (on_card) return;
		dep.resize(n);  key.resize(n);  idx.resize(n);
		const float *x = xyz->GetPointer(0), a = (float)c[0], b = (float)c[1], d = (float)c[2];
		constexpr int nt = 8, nk = 65536;     // a counting sort on 16-bit depths, in nt parallel parts
		auto parts = [n](auto f) {
			vtkSMPTools::For(0, nt, 1, [&](vtkIdType k0, vtkIdType k1) { for (vtkIdType k = k0; k < k1; k++) f(k, n * k / nt, n * (k + 1) / nt); });
		};
		float lo[nt], hi[nt];
		parts([&](vtkIdType k, size_t i0, size_t i1) {
			float l = VTK_FLOAT_MAX, h = -VTK_FLOAT_MAX;
			for (size_t i = i0; i < i1; i++) {
				const float v = dep[i] = a * x[3*i] + b * x[3*i+1] + d * x[3*i+2];
				l = std::min(l, v);  h = std::max(h, v);
			}
			lo[k] = l;  hi[k] = h;
		});
		const float l = *std::min_element(lo, lo + nt), h = *std::max_element(hi, hi + nt), s = h > l ? (nk - 1) / (h - l) : 0.f;
		std::vector<std::vector<unsigned int>> cnt(nt, std::vector<unsigned int>(nk, 0));
		parts([&](vtkIdType k, size_t i0, size_t i1) {
			for (size_t i = i0; i < i1; i++) cnt[k][key[i] = (unsigned short)std::min((dep[i] - l) * s, nk - 1.f)]++;
		});
		unsigned int sum = 0;
		for (int q = 0; q < nk; q++)
			for (auto &t : cnt) { const unsigned int m = t[q];  t[q] = sum;  sum += m; }
		parts([&](vtkIdType k, size_t i0, size_t i1) {
			for (size_t i = i0; i < i1; i++) idx[cnt[k][key[i]]++] = (unsigned int)i;
		});
		ibo->Upload(idx, vtkOpenGLIndexBufferObject::ElementArrayBuffer);
	}
};
vtkStandardNewMacro(SplatHelper);

class SplatMapper : public vtkOpenGLPointGaussianMapper {
public:
	static SplatMapper *New();
	vtkTypeMacro(SplatMapper, vtkOpenGLPointGaussianMapper);
	int sorted_on = 0;                        // who made the last order: 0 = nobody yet, 1 = the card, 2 = the processor
protected:
	vtkOpenGLPointGaussianMapperHelper *CreateHelper() override {
		SplatHelper *h = SplatHelper::New();
		h->Owner = this;
		h->sorted_on = &sorted_on;
		return h;
	}
};
vtkStandardNewMacro(SplatMapper);

// The blobs a reader fills, and the layer made of them. The mesh arrays get the blobs' box, so that the layer
// is built, framed and listed by the mesh doors; splatWear then swaps it.
struct SplatCloud {
	vtkNew<vtkFloatArray> pos, size, rot;
	vtkNew<vtkUnsignedCharArray> rgba;
	float *p, *s, *q;                      // xyz, three sizes, quaternion w,x,y,z of any length
	unsigned char *c;
	explicit SplatCloud(vtkIdType n) {
		pos->SetNumberOfComponents(3);  size->SetNumberOfComponents(3);  rot->SetNumberOfComponents(4);  rgba->SetNumberOfComponents(4);
		size->SetName("size");  rot->SetName("rotation");  rgba->SetName("RGBA");
		p = pos->WritePointer(0, 3 * n);  s = size->WritePointer(0, 3 * n);  q = rot->WritePointer(0, 4 * n);
		c = rgba->WritePointer(0, 4 * n);
	}
	void into(VtkIoLoad &L) {
		vtkNew<vtkPoints> pts;
		pts->SetData(pos);
		L.splat = vtkSmartPointer<vtkPolyData>::New();
		L.splat->SetPoints(pts);
		L.splat->GetPointData()->AddArray(size);
		L.splat->GetPointData()->AddArray(rot);
		L.splat->GetPointData()->SetScalars(rgba);
		double b[6];
		L.splat->GetBounds(b);
		L.x0 = b[0];  L.x1 = b[1];  L.y0 = b[2];  L.y1 = b[3];  L.z0 = b[4];  L.z1 = b[5];
		for (int k = 0; k < 8; k++) L.xyz.insert(L.xyz.end(), { b[k & 1], b[2 + (k >> 1 & 1)], b[4 + (k >> 2)] });
		L.indices = { 0,2,3,1, 4,5,7,6, 0,1,5,4, 2,6,7,3, 0,4,6,2, 1,3,7,5 };
		L.sides.assign(6, 4);
		L.vrgb.assign(24, 128);
		L.kind   = VtkIoLoad::Mesh;
		L.detail = QString("%1 Gaussian splats").arg(pos->GetNumberOfTuples()).toStdString();
	}
};

// A .splat file: 32 bytes per blob, no header -- position and three sizes (6 floats), RGBA and the rotation
// quaternion w,x,y,z ((byte - 128) / 128). Its y points DOWN: (x, z, -y) here.
static bool vtkioReadSplat(const std::string &path, VtkIoLoad &L, std::string &err) {
	QFile f(QString::fromStdString(path));
	const qint64 sz = f.size();
	if (sz < 32 || sz % 32 || sz / 32 > VTK_INT_MAX) { err = "not a .splat file (32 bytes per blob)"; return false; }
	if (!f.open(QIODevice::ReadOnly)) { err = "could not open the file"; return false; }
	const QByteArray raw = f.readAll();
	if (raw.size() != sz) { err = "could not read the whole file"; return false; }
	const vtkIdType n = sz / 32;
	SplatCloud cloud(n);
	float *p = cloud.p, *s = cloud.s, *q = cloud.q;
	unsigned char *c = cloud.c;
	std::atomic<bool> ok{true};
	vtkSMPTools::For(0, n, [&](vtkIdType i0, vtkIdType i1) {
		for (vtkIdType i = i0; i < i1; i++) {
			const char *r = raw.constData() + 32 * i;
			float v[6];
			std::memcpy(v, r, 24);
			for (float u : v) if (!std::isfinite(u)) ok = false;
			p[3*i] = v[0];  p[3*i+1] = v[2];  p[3*i+2] = -v[1];
			std::copy(v + 3, v + 6, s + 3 * i);
			std::memcpy(c + 4 * i, r + 24, 4);
			float o[4];
			for (int k = 0; k < 4; k++) o[k] = ((unsigned char)r[28 + k] - 128) / 128.f;
			if (o[0] == 0 && o[1] == 0 && o[2] == 0 && o[3] == 0) o[0] = 1;
			q[4*i] = o[0] + o[1];  q[4*i+1] = o[1] - o[0];  q[4*i+2] = o[2] + o[3];  q[4*i+3] = o[3] - o[2];   // the same turn, y down -> z up
		}
	});
	if (!ok) { err = "not a .splat file (positions that are not numbers)"; return false; }
	cloud.into(L);
	return true;
}

// ZSTD_decompress of the library Julia itself ships beside its executable (nothing of ours carries one).
// Returns true when exactly `need` bytes came out.
static bool vtkioUnzstd(const char *in, size_t n_in, char *out, size_t need, std::string &err) {
	using Fn = size_t (*)(void *, size_t, const void *, size_t);
	static Fn fn = [] {
		const QString bin = QCoreApplication::applicationDirPath();
		for (const QString &name : { bin + "/libzstd-1", bin + "/../lib/julia/libzstd", bin + "/../lib/libzstd", QString("zstd") }) {
			for (int ver : { -1, 1 }) {
				QLibrary lib(name, ver);
				if (Fn f = reinterpret_cast<Fn>(lib.resolve("ZSTD_decompress"))) return f;
			}
		}
		return Fn(nullptr);
	}();
	if (!fn) { err = "this .spz is version 4, and the zstd library that unpacks it was not found"; return false; }
	if (fn(out, need, in, n_in) != need) { err = "damaged .spz file (a part does not unpack)"; return false; }
	return true;
}

// A .spz file (github.com/nianticlabs/spz): a small header, then every blob's position, then every opacity,
// colour, size and rotation, then the terms that change the colour with the viewing angle, which are not read.
// Versions 2 and 3 are one gzip stream; version 4 packs each part with zstd. Its y points UP: (x, -z, y) here.
static bool vtkioReadSpz(const std::string &path, VtkIoLoad &L, std::string &err) {
	QFile f(QString::fromStdString(path));
	if (!f.open(QIODevice::ReadOnly)) { err = "could not open the file"; return false; }
	const QByteArray raw = f.readAll();
	auto u32 = [](const char *b) { unsigned v;  std::memcpy(&v, b, 4);  return v; };
	auto u64 = [](const char *b) { unsigned long long v;  std::memcpy(&v, b, 8);  return v; };
	const bool gz = raw.size() > 18 && (unsigned char)raw[0] == 0x1f && (unsigned char)raw[1] == 0x8b;
	z_stream zs = {};
	struct End { z_stream *z;  ~End() { if (z) inflateEnd(z); } } end{ nullptr };
	auto unzip = [&](char *out, size_t need) {
		zs.next_out  = reinterpret_cast<Bytef *>(out);
		zs.avail_out = (uInt)need;
		while (zs.avail_out > 0 && inflate(&zs, Z_NO_FLUSH) == Z_OK) {}
		return zs.avail_out == 0;
	};
	char head[32] = {};
	if (gz) {
		if (raw.size() > 4000000000LL) { err = "a .spz file this large is not read"; return false; }
		zs.next_in  = reinterpret_cast<Bytef *>(const_cast<char *>(raw.constData()));
		zs.avail_in = (uInt)raw.size();
		if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) { err = "could not start unpacking the file"; return false; }
		end.z = &zs;
		if (!unzip(head, 16)) { err = "not a .spz file"; return false; }
	}
	else if (raw.size() >= 32) std::memcpy(head, raw.constData(), 32);
	if (std::memcmp(head, "NGSP", 4) != 0) { err = "not a .spz file"; return false; }
	const unsigned ver = u32(head + 4), count = u32(head + 8), frac = (unsigned char)head[13];
	if (gz ? (ver != 2 && ver != 3) : ver != 4) { err = "a .spz file of version " + std::to_string(ver) + " is not read"; return false; }
	// 200 million: what fits the 4 GB one unpacking call can give; the other test refuses a made-up count
	if (count == 0 || count > 200000000u || 9ull * count > 1100ull * raw.size() || frac > 30) { err = "damaged .spz file (header)"; return false; }
	const size_t n = count, nq = ver == 2 ? 3 : 4;
	const size_t part[5] = { 9 * n, n, 3 * n, 3 * n, nq * n };           // position, opacity, colour, size, rotation
	std::vector<char> buf(part[0] + part[1] + part[2] + part[3] + part[4]);
	if (gz) {
		if (!unzip(buf.data(), buf.size())) { err = "damaged .spz file (it ends too soon)"; return false; }
	}
	else {
		const unsigned long long toc = u32(head + 16), size = raw.size();
		unsigned long long at = toc + 16ull * (unsigned char)head[15];
		if ((unsigned char)head[15] < 5 || toc < 32 || at > size) { err = "damaged .spz file (list of parts)"; return false; }
		char *out = buf.data();
		for (int k = 0; k < 5; k++) {
			const unsigned long long packed = u64(raw.constData() + toc + 16 * k), full = u64(raw.constData() + toc + 16 * k + 8);
			if (packed > size - at || full != part[k]) { err = "damaged .spz file (list of parts)"; return false; }
			if (!vtkioUnzstd(raw.constData() + at, packed, out, part[k], err)) return false;
			at += packed;
			out += part[k];
		}
	}
	const unsigned char *xyz = reinterpret_cast<const unsigned char *>(buf.data()), *op = xyz + part[0], *col = op + part[1];
	const unsigned char *siz = col + part[2], *turn = siz + part[3];
	unsigned char tone[256];
	float len[256];
	for (int k = 0; k < 256; k++) {        // colour: the constant term of the viewing-angle series, stored times 0.15
		tone[k] = (unsigned char)std::lround(255 * std::clamp(0.5 + 0.28209479177387814 / 0.15 * (k / 255.0 - 0.5), 0.0, 1.0));
		len[k]  = std::exp(k / 16.f - 10.f);
	}
	SplatCloud cloud(n);
	const float unit = 1.f / float(1u << frac);
	vtkSMPTools::For(0, (vtkIdType)n, [&](vtkIdType i0, vtkIdType i1) {
		for (vtkIdType i = i0; i < i1; i++) {
			float v[3], o[4];                  // o = x, y, z, w
			for (int k = 0; k < 3; k++) {
				const unsigned char *b = xyz + 9 * i + 3 * k;
				v[k] = float(int(unsigned(b[0]) << 8 | unsigned(b[1]) << 16 | unsigned(b[2]) << 24) >> 8) * unit;
				cloud.s[3*i+k] = len[siz[3*i+k]];
				cloud.c[4*i+k] = tone[col[3*i+k]];
			}
			cloud.c[4*i+3] = op[i];
			cloud.p[3*i] = v[0];  cloud.p[3*i+1] = -v[2];  cloud.p[3*i+2] = v[1];
			float rest = 1;                    // what is left for the component that is not stored
			int left = 3;
			if (ver == 2) {
				for (int k = 0; k < 3; k++) { o[k] = turn[3*i+k] / 127.5f - 1;  rest -= o[k] * o[k]; }
			}
			else {                             // the largest one's number, then sign + 9 bits for each of the others
				unsigned bits;
				std::memcpy(&bits, turn + 4 * i, 4);
				left = bits >> 30;
				for (int k = 3; k >= 0; k--) {
					if (k == left) continue;
					o[k] = float(bits & 511) / 511 * 0.70710678f * (bits & 512 ? -1 : 1);
					rest -= o[k] * o[k];
					bits >>= 10;
				}
			}
			o[left] = std::sqrt(std::max(rest, 0.f));
			cloud.q[4*i] = o[3] - o[0];  cloud.q[4*i+1] = o[0] + o[3];  cloud.q[4*i+2] = o[1] - o[2];  cloud.q[4*i+3] = o[2] + o[1];   // the same turn, y up -> z up
		}
	});
	cloud.into(L);
	return true;
}

// What 'c' and the middle click land on in a window with blobs (Scene::pickTargets): they have no surface for
// the picker, so this stands a small triangle where the blobs under the pointer hide half of what they hide in
// all. The window's base surface is offered after it, as it is without blobs: the nearest of the two is picked.
class SplatPick : public vtkActor {
public:
	static SplatPick *New();
	vtkTypeMacro(SplatPick, vtkActor);
	Scene *s = nullptr;
	void InitPathTraversal() override {
		blob = stand_on_blob();
		this->Superclass::InitPathTraversal();
		if (vtkProp3D *p = base()) p->InitPathTraversal();
	}
	vtkAssemblyPath *GetNextPath() override {
		if (blob) { blob = false;  return this->Superclass::GetNextPath(); }
		vtkProp3D *p = base();
		return p ? p->GetNextPath() : nullptr;
	}
private:
	bool blob = false;
	vtkProp3D *base() { vtkProp3D *p = surfProp(s);  return p && p->GetVisibility() ? p : nullptr; }   // never a hidden one

	bool stand_on_blob() {
		double x, y, end[2][4];                // the line of sight, near plane to far plane
		displayPxFromQt(s->widget, s->widget->renderWindow(), s->widget->mapFromGlobal(QCursor::pos()), x, y);
		for (int k = 0; k < 2; k++) {
			s->ren->SetDisplayPoint(x, y, k);
			s->ren->DisplayToWorld();
			s->ren->GetWorldPoint(end[k]);
			for (int i = 0; i < 4; i++) end[k][i] /= end[k][3] != 0 ? end[k][3] : 1;
			end[k][3] = 1;
		}
		std::vector<std::pair<double, double>> hits;      // where along it, how opaque there
		std::mutex mtx;
		auto look = [&](vtkActor *a) {
			auto *m = a && a->GetVisibility() ? SplatMapper::SafeDownCast(a->GetMapper()) : nullptr;
			vtkPolyData *pd = m ? m->GetInput() : nullptr;
			if (!pd) return;
			vtkNew<vtkMatrix4x4> inv;
			vtkMatrix4x4::Invert(a->GetMatrix(), inv);
			double o[4], f[4];
			inv->MultiplyPoint(end[0], o);
			inv->MultiplyPoint(end[1], f);
			const double d[3] = { f[0] - o[0], f[1] - o[1], f[2] - o[2] }, dd = vtkMath::Dot(d, d);
			const float *p = vtkFloatArray::SafeDownCast(pd->GetPoints()->GetData())->GetPointer(0);
			const float *sz = vtkFloatArray::SafeDownCast(pd->GetPointData()->GetArray("size"))->GetPointer(0);
			const float *rot = vtkFloatArray::SafeDownCast(pd->GetPointData()->GetArray("rotation"))->GetPointer(0);
			const unsigned char *c = vtkUnsignedCharArray::SafeDownCast(pd->GetPointData()->GetScalars())->GetPointer(0);
			vtkSMPTools::For(0, pd->GetNumberOfPoints(), [&](vtkIdType i0, vtkIdType i1) {
				std::vector<std::pair<double, double>> mine;
				for (vtkIdType i = i0; i < i1; i++) {
					const double v[3] = { p[3*i] - o[0], p[3*i+1] - o[1], p[3*i+2] - o[2] };
					const double big = std::max({ sz[3*i], sz[3*i+1], sz[3*i+2] }), t = vtkMath::Dot(v, d) / dd;
					if (vtkMath::Dot(v, v) - t * t * dd > 9 * big * big) continue;
					float q[4] = { rot[4*i], rot[4*i+1], rot[4*i+2], rot[4*i+3] }, R[3][3];
					vtkMath::QuaternionToMatrix3x3(q, R);
					double vv = 0, vd = 0, ww = 0;      // the same line where the blob is a unit ball
					for (int k = 0; k < 3; k++) {
						const double sk = std::max((double)sz[3*i+k], 1e-4 * big);
						const double a1 = (R[0][k]*v[0] + R[1][k]*v[1] + R[2][k]*v[2]) / sk, a2 = (R[0][k]*d[0] + R[1][k]*d[1] + R[2][k]*d[2]) / sk;
						vv += a1 * a1;  vd += a1 * a2;  ww += a2 * a2;
					}
					const double at = vd / ww, r2 = vv - at * vd;
					if (at > 0 && at < 1 && r2 < 9) mine.push_back({ at, c[4*i+3] / 255.0 * std::exp(-0.5 * r2) });
				}
				std::lock_guard<std::mutex> lk(mtx);
				hits.insert(hits.end(), mine.begin(), mine.end());
			});
		};
		look(s->surf);
		for (auto &ex : s->extras) look(ex.actor);
		std::sort(hits.begin(), hits.end());
		double through = 1;
		for (auto &h : hits) through *= 1 - h.second;
		if (through > 0.95) return false;                 // nothing one can see there
		const double half = 0.5 * (1 + through);
		double at = 0, u = 1;
		for (auto &h : hits) { at = h.first;  if ((u *= 1 - h.second) <= half) break; }
		double w[3], n[3], e[2][3];
		for (int i = 0; i < 3; i++) { n[i] = end[1][i] - end[0][i];  w[i] = end[0][i] + at * n[i]; }
		vtkMath::Normalize(n);
		vtkMath::Perpendiculars(n, e[0], e[1], 0);
		const double r = 0.02 * std::sqrt(vtkMath::Distance2BetweenPoints(w, s->ren->GetActiveCamera()->GetPosition()));
		vtkNew<vtkPoints> pts;
		pts->SetDataTypeToDouble();
		for (int k = 0; k < 3; k++) {
			const double g = k * 2 * vtkMath::Pi() / 3, cg = r * std::cos(g), sg = r * std::sin(g);
			pts->InsertNextPoint(w[0] + cg*e[0][0] + sg*e[1][0], w[1] + cg*e[0][1] + sg*e[1][1], w[2] + cg*e[0][2] + sg*e[1][2]);
		}
		vtkNew<vtkCellArray> tri;
		tri->InsertNextCell({ 0, 1, 2 });
		vtkNew<vtkPolyData> pd;
		pd->SetPoints(pts);
		pd->SetPolys(tri);
		vtkNew<vtkPolyDataMapper> pm;
		pm->SetInputData(pd);
		this->SetMapper(pm);
		return true;
	}
};
vtkStandardNewMacro(SplatPick);

// The layer the mesh doors built from the blobs' box draws the blobs instead.
static void splatWear(Scene *s, vtkActor *a, vtkPolyData *blobs) {
	vtkNew<SplatMapper> m;
	m->SetInputData(blobs);
	m->AnisotropicOn();
	m->SetScaleArray("size");
	m->SetRotationArray("rotation");
	m->SetScaleFactor(1.0);
	m->SetBoundScale(3.0);
	m->EmissiveOff();
	m->SetColorModeToDirectScalars();
	a->SetMapper(m);
	a->ForceTranslucentOn();
	a->GetProperty()->LightingOff();
	if (!s->splatPick) {
		vtkNew<SplatPick> p;
		p->s = s;
		s->splatPick = p;
	}
	s->pickTargets = { s->splatPick };
}

// Is this path one this file reads? VTK's own formats plus the mesh-exchange ones. Deliberately
// EXCLUDES .hdf / .h5 (plain HDF5 rasters keep going to GDAL) while claiming VTK's own .vtkhdf.
// Mirrors `_VTK_EXTS` (src/drop.jl), which is the list that actually routes a dropped file here;
// both must gain an extension together or the C side reads one the Julia side never sends.
static bool vtkioIsVtkPath(const std::string &path) {
	const int dot = (int)path.find_last_of('.');
	if (dot < 0) return false;
	QString ext = QString::fromStdString(path.substr(dot + 1)).toLower();
	static const char *kExts[] = { "vtk", "vti", "vtr", "vts", "vtp", "vtu", "vtm", "vtmb",
	                               "pvti", "pvtr", "pvts", "pvtp", "pvtu", "vtkhdf",
	                               // NOT ".g": BYU's own extension, but also BRL-CAD's, and claiming
	                               // it would swallow files VTK cannot read. ".byu" is unambiguous.
	                               "ply", "obj", "stl", "off", "byu", "gltf", "glb", "splat", "spz" };
	for (const char *e : kExts) if (ext == QLatin1String(e)) return true;
	return false;
}

static vtkSmartPointer<vtkImageData> vtkioGltfPicture(vtkGLTFReader *r, vtkDataObject *obj);

// Read the file with the reader that matches its family. Returns null + `err` on failure. `yUp` is
// set when the FORMAT declares a Y-up scene (glTF), so the caller can put the model upright without
// this function having to know what a scene is built from.
static vtkSmartPointer<vtkDataObject> vtkioReadFile(const std::string &path, std::string &err,
                                                    bool &yUp,
                                                    VtkIoLoad *L = nullptr) {
	const int dot = (int)path.find_last_of('.');
	const QString ext = dot < 0 ? QString() : QString::fromStdString(path.substr(dot + 1)).toLower();
	vtkSmartPointer<vtkDataObject> out;
	yUp = false;
	if (ext == "ply") {
		vtkNew<vtkPLYReader> r;
		r->SetFileName(path.c_str());
		r->Update();
		out = r->GetOutput();
	}
	else if (ext == "obj") {
		vtkNew<vtkOBJReader> r;                    // geometry only: an .mtl carries no geometry, and
		r->SetFileName(path.c_str());              // colour/texture is not a thing a mesh layer wears yet
		r->Update();
		out = r->GetOutput();
	}
	else if (ext == "stl") {
		vtkNew<vtkSTLReader> r;
		r->SetFileName(path.c_str());
		r->Update();
		out = r->GetOutput();
	}
	else if (ext == "off") {
		vtkNew<vtkOFFReader> r;
		r->SetFileName(path.c_str());
		r->Update();
		out = r->GetOutput();
	}
	else if (ext == "byu") {
		vtkNew<vtkBYUReader> r;
		r->SetGeometryFileName(path.c_str());      // BYU splits geometry/displacement/scalar/texture
		r->Update();
		out = r->GetOutput();
	}
	else if (ext == "gltf" || ext == "glb") {
		vtkNew<vtkGLTFReader> r;
		// The full name as VTK itself writes it ("C:", never "c:"): on any other the reader takes it for a new
		// file at every pose, reads it again and forgets which animation is on.
		r->SetFileName(vtksys::SystemTools::CollapseFullPath(path).c_str());
		// Skin / morph-target transforms baked into the points: a rigged model's REST pose is not
		// where its geometry sits, and iGMT has no notion of a node hierarchy to apply them later.
		r->ApplyDeformationsToGeometryOn();
		r->Update();
		out = r->GetOutputDataObject(0);
		if (L) {
			L->pic = vtkioGltfPicture(r, out);
			if (r->GetNumberOfAnimations() > 0 && r->GetAnimationDuration(0) > 0) L->anim = r.Get();
		}
		yUp = true;                                // glTF §3.3: +Y up, +Z toward the viewer
	}
	else if (ext == "vtkhdf") {
		vtkNew<vtkHDFReader> r;
		if (!r->CanReadFile(path.c_str())) { err = "not a readable VTKHDF file"; return nullptr; }
		r->SetFileName(path.c_str());
		r->Update();
		out = r->GetOutputDataObject(0);
	}
	else if (ext == "vtm" || ext == "vtmb") {
		vtkNew<vtkXMLMultiBlockDataReader> r;
		r->SetFileName(path.c_str());
		r->Update();
		out = r->GetOutputDataObject(0);
	}
	else if (ext == "vtk") {
		vtkNew<vtkGenericDataObjectReader> r;      // sniffs the legacy header for the dataset type
		r->SetFileName(path.c_str());
		r->Update();
		out = r->GetOutput();
	}
	else {
		vtkNew<vtkXMLGenericDataObjectReader> r;   // sniffs the XML root element for the dataset type
		r->SetFileName(path.c_str());
		r->Update();
		out = r->GetOutput();
	}
	if (!out) err = "VTK reader produced no dataset";
	return out;
}

// Is `c` (n values along one axis) uniformly spaced? A rectilinear/structured axis that is not
// tells us the data is NOT an iGMT grid (whose x/y are implied by a range + node count), so it must
// go down the mesh path instead of being silently resampled onto even spacing.
static bool vtkioAxisUniform(const double *c, int n) {
	if (n < 3) return true;
	const double step = c[1] - c[0];
	if (step == 0.0) return false;
	const double tol = std::fabs(step) * 1e-4;
	for (int i = 2; i < n; ++i)
		if (std::fabs((c[i] - c[i - 1]) - step) > tol) return false;
	return true;
}

// Is `a` a COLOUR array, and if so what is it, as 0..255 RGB triples?
//
// Two spellings, and both have to be recognised or half the formats arrive grey:
//   * unsigned char, 3 or 4 components -- PLY's red/green/blue(/alpha), a .vtp/.vtu with baked
//     colours, glTF COLOR_0 when the file stores it as bytes. Taken as-is.
//   * float/double, 3 or 4 components, NAMED as a colour and entirely inside [0, 1] -- glTF stores
//     COLOR_0 as normalised floats, and an OBJ's `v x y z r g b` comes back the same way. The name
//     test is what keeps a real 3-component SCALAR FIELD (a velocity, a displacement) out: those are
//     not colours no matter what range they happen to fall in, and painting one as RGB would be a
//     silent lie about the data. Scaled by 255.
// Alpha is dropped: the mesh path has no per-vertex transparency, and a 4th component fed to a
// 3-component direct-scalar mapper is not "nearly right", it is a different colour.
// Empty result = not a colour array, and the caller then leaves the mesh height-shaded.
static std::vector<unsigned char> vtkioColorArray(vtkDataArray *a, vtkIdType want) {
	std::vector<unsigned char> out;
	if (!a || a->GetNumberOfTuples() < want) return out;
	const int nc = a->GetNumberOfComponents();
	if (nc != 3 && nc != 4) return out;
	double scale;
	if (a->GetDataType() == VTK_UNSIGNED_CHAR) {
		scale = 1.0;
	}
	else if (a->GetDataType() == VTK_FLOAT || a->GetDataType() == VTK_DOUBLE) {
		const QString nm = QString::fromLatin1(a->GetName() ? a->GetName() : "").toLower();
		if (!(nm.contains("color") || nm.contains("colour") || nm.contains("rgb"))) return out;
		for (vtkIdType i = 0; i < want; ++i)
			for (int c = 0; c < 3; ++c) {
				const double v = a->GetComponent(i, c);
				if (!(v >= 0.0 && v <= 1.0)) return out;    // not normalised -> not a colour
			}
		scale = 255.0;
	}
	else {
		return out;
	}
	out.resize((size_t)want * 3);
	for (vtkIdType i = 0; i < want; ++i)
		for (int c = 0; c < 3; ++c) {
			const double v = a->GetComponent(i, c) * scale;
			out[(size_t)i * 3 + c] = (unsigned char)std::clamp((int)std::lround(v), 0, 255);
		}
	return out;
}

// The colour array on one attribute set: whatever it marks active first, then any array that passes
// the test above. Same "active, else scan" rule `vtkioPointScalars` uses for the z scalar -- the two
// answer different questions about the same data, so they read it the same way.
static std::vector<unsigned char> vtkioColors(vtkDataSetAttributes *da, vtkIdType want) {
	if (!da || want <= 0) return std::vector<unsigned char>();
	std::vector<unsigned char> c = vtkioColorArray(da->GetScalars(), want);
	if (!c.empty()) return c;
	for (int i = 0; i < da->GetNumberOfArrays(); ++i) {
		c = vtkioColorArray(da->GetArray(i), want);
		if (!c.empty()) return c;
	}
	return std::vector<unsigned char>();
}

// The colour pictures of a glTF, as ONE picture: a mesh layer is one actor, so every material's base
// colour (plus what it emits) goes side by side into it and each block's texture coordinates are moved
// to its own part. A picture the coordinates repeat is laid out repeated. Null = the file has none.
static vtkSmartPointer<vtkImageData> vtkioGltfPicture(vtkGLTFReader *r, vtkDataObject *obj) {
	struct Part { int base, emis; double ef[3]; int u0, u1, v0, v1; int w, h, x, y; };
	struct Leaf { vtkPolyData *pd; vtkSmartPointer<vtkDataArray> tc; int part; };
	std::vector<Part> parts;
	std::vector<Leaf> leaves;
	auto image = [r](int i) -> vtkImageData* {
		auto t = (i >= 0 && i < r->GetNumberOfTextures()) ? r->GetTexture(i) : nullptr;
		return t ? t->Image.Get() : nullptr;
	};
	auto field = [](vtkPolyData *pd, const char *nm, int c, double def) {
		vtkDataArray *a = pd->GetFieldData()->GetArray(nm);
		return (a && a->GetNumberOfTuples() > 0 && c < a->GetNumberOfComponents()) ? a->GetComponent(0, c) : def;
	};
	vtkCompositeDataSet *cds = vtkCompositeDataSet::SafeDownCast(obj);
	if (!cds) return nullptr;
	bool any = false;
	auto it = vtk::TakeSmartPointer(cds->NewIterator());
	for (it->InitTraversal(); !it->IsDoneWithTraversal(); it->GoToNextItem()) {
		vtkPolyData *pd = vtkPolyData::SafeDownCast(it->GetCurrentDataObject());
		if (!pd || pd->GetNumberOfPoints() == 0) continue;
		vtkDataArray *tc = pd->GetPointData()->GetTCoords();
		if (field(pd, "BaseColorTexCoordIndex", 0, 0) == 1) tc = pd->GetPointData()->GetArray("texcoord_1");
		Part p = { (int)field(pd, "BaseColorTextureIndex", 0, -1), (int)field(pd, "EmissiveTextureIndex", 0, -1),
		           { 1, 1, 1 }, 0, 1, 0, 1, 4, 4, 0, 0 };
		if (!tc || !image(p.base)) { p.base = p.emis = -1; tc = nullptr; }
		if (!image(p.emis)) p.emis = -1;
		for (int c = 0; c < 3; c++) p.ef[c] = field(pd, "EmissiveMultiplier", c, 1);
		if (tc) {
			any = true;
			double u[2], v[2];
			tc->GetRange(u, 0);  tc->GetRange(v, 1);              // glTF's v runs down the picture, VTK's up
			p.u0 = (int)std::floor(u[0] + 1e-4);      p.u1 = std::max(p.u0 + 1, (int)std::ceil(u[1] - 1e-4));
			p.v0 = (int)std::floor(1 - v[1] + 1e-4);  p.v1 = std::max(p.v0 + 1, (int)std::ceil(1 - v[0] - 1e-4));
		}
		int k = 0;
		for (; k < (int)parts.size(); k++)
			if (parts[k].base == p.base && parts[k].emis == p.emis && std::equal(p.ef, p.ef + 3, parts[k].ef)) break;
		if (k == (int)parts.size()) parts.push_back(p);
		Part &q = parts[k];
		q.u0 = std::min(q.u0, p.u0);  q.u1 = std::max(q.u1, p.u1);
		q.v0 = std::min(q.v0, p.v0);  q.v1 = std::max(q.v1, p.v1);
		leaves.push_back({ pd, tc, k });
	}
	if (!any) return nullptr;

	// Rows of parts, the pictures halved until all of it fits what any graphics card takes.
	const int pad = 8, side = 8192;
	int W = 0, H = 0;
	for (int lim = 4096; lim >= 1; lim /= 2) {
		int x = 0, y = 0, rowh = 0;
		W = 0;
		for (Part &p : parts) {
			int d[3] = { 4, 4, 1 };
			if (vtkImageData *im = image(p.base)) im->GetDimensions(d);
			p.w = std::clamp(lim / (p.u1 - p.u0), 1, d[0]);
			p.h = std::clamp(lim / (p.v1 - p.v0), 1, d[1]);
			const int cw = p.w * (p.u1 - p.u0) + 2 * pad, ch = p.h * (p.v1 - p.v0) + 2 * pad;
			if (x > 0 && x + cw > side) { y += rowh;  x = rowh = 0; }
			p.x = x + pad;  p.y = y + pad;
			x += cw;  rowh = std::max(rowh, ch);  W = std::max(W, x);
		}
		H = y + rowh;
		if (W <= side && H <= side) break;
	}
	if (W > side || H > side) return nullptr;

	auto pixels = [&image](int i, int w, int h) {
		QImage q(w, h, QImage::Format_RGB888);
		q.fill(Qt::white);
		vtkImageData *im = image(i);
		if (!im) return q;
		int d[3];
		im->GetDimensions(d);
		const int nc = im->GetNumberOfScalarComponents(), type = im->GetScalarType();
		vtkDataArray *a = im->GetPointData()->GetScalars();
		if (!a || (type != VTK_UNSIGNED_CHAR && type != VTK_UNSIGNED_SHORT)) return q;
		const unsigned char  *b8  = static_cast<unsigned char*>(a->GetVoidPointer(0));
		const unsigned short *b16 = static_cast<unsigned short*>(a->GetVoidPointer(0));
		QImage full(d[0], d[1], QImage::Format_RGB888);
		for (int y = 0; y < d[1]; y++) {
			uchar *o = full.scanLine(y);
			for (int x = 0; x < d[0]; x++)
				for (int c = 0; c < 3; c++) {
					const size_t at = ((size_t)y * d[0] + x) * nc + (nc >= 3 ? c : 0);
					o[3*x + c] = (type == VTK_UNSIGNED_CHAR) ? b8[at] : (uchar)(b16[at] >> 8);
				}
		}
		return (w == d[0] && h == d[1]) ? full
		       : full.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB888);
	};
	vtkSmartPointer<vtkImageData> pic = vtkSmartPointer<vtkImageData>::New();
	pic->SetDimensions(W, H, 1);
	pic->AllocateScalars(VTK_UNSIGNED_CHAR, 3);
	unsigned char *dst = static_cast<unsigned char*>(pic->GetScalarPointer());
	std::memset(dst, 255, (size_t)W * H * 3);
	for (const Part &p : parts) {
		QImage base = pixels(p.base, p.w, p.h);
		if (p.emis >= 0) {
			const QImage em = pixels(p.emis, p.w, p.h);
			for (int y = 0; y < p.h; y++) {
				uchar *o = base.scanLine(y);
				const uchar *e = em.constScanLine(y);
				for (int k = 0; k < 3 * p.w; k++) o[k] = (uchar)std::clamp((int)(o[k] + e[k] * p.ef[k % 3]), 0, 255);
			}
		}
		for (int y = -pad; y < p.h * (p.v1 - p.v0) + pad; y++) {
			const uchar *row = base.constScanLine((y + pad * p.h) % p.h);
			unsigned char *o = dst + ((size_t)(p.y + y) * W + p.x - pad) * 3;
			for (int x = -pad; x < p.w * (p.u1 - p.u0) + pad; x++, o += 3) std::memcpy(o, row + 3 * ((x + pad * p.w) % p.w), 3);
		}
	}

	for (const Leaf &l : leaves) {
		const Part &p = parts[l.part];
		const vtkIdType np = l.pd->GetNumberOfPoints();
		vtkNew<vtkFloatArray> tc;                      // same names in every block: the merge keeps only those
		tc->SetName("TCoords");  tc->SetNumberOfComponents(2);  tc->SetNumberOfTuples(np);
		vtkNew<vtkUnsignedCharArray> col;              // the picture is multiplied by these
		col->SetName("vertexcolors");  col->SetNumberOfComponents(3);  col->SetNumberOfTuples(np);
		const std::vector<unsigned char> own = vtkioColorArray(l.pd->GetPointData()->GetScalars(), np);
		double f[3];                                   // the material's colour factor is linear light
		for (int c = 0; c < 3; c++) f[c] = std::pow(std::clamp(field(l.pd, "BaseColorMultiplier", c, 1), 0.0, 1.0), 1 / 2.2);
		for (vtkIdType i = 0; i < np; i++) {
			const double u = l.tc ? l.tc->GetComponent(i, 0) - p.u0 : 0.5;
			const double v = l.tc ? 1 - l.tc->GetComponent(i, 1) - p.v0 : 0.5;
			tc->SetTuple2(i, (p.x + u * p.w) / W, (p.y + v * p.h) / H);
			for (int c = 0; c < 3; c++)
				col->SetValue(3*i + c, (unsigned char)std::lround((own.empty() ? 255 : own[3*i + c]) * f[c]));
		}
		l.pd->GetPointData()->SetTCoords(tc);
		l.pd->GetPointData()->SetScalars(col);
	}
	return pic;
}

// Pull the scalar the file marks active, falling back to the first point array. Null when the
// dataset carries no point data at all (pure geometry) -> the caller uses the mesh path.
static vtkDataArray *vtkioPointScalars(vtkDataSet *ds) {
	if (!ds || !ds->GetPointData()) return nullptr;
	if (vtkDataArray *a = ds->GetPointData()->GetScalars()) return a;
	for (int i = 0; i < ds->GetPointData()->GetNumberOfArrays(); ++i)
		if (vtkDataArray *a = ds->GetPointData()->GetArray(i)) return a;
	return nullptr;
}

// Try to read `ds` as an iGMT GRID: 2-D, axis-aligned, uniformly spaced, carrying a point scalar.
// vtkImageData is uniform by construction; a rectilinear grid must pass the spacing test; a
// structured grid is curvilinear in general and is left to the mesh path. false -> not a grid.
static bool vtkioAsGrid(vtkDataSet *ds, VtkIoLoad &out) {
	int dims[3] = { 0, 0, 0 };
	double coordX[2] = { 0, 1 }, coordY[2] = { 0, 1 };
	std::vector<double> cx, cy;
	if (vtkImageData *im = vtkImageData::SafeDownCast(ds)) {
		im->GetDimensions(dims);
		double org[3], sp[3];
		im->GetOrigin(org); im->GetSpacing(sp);
		if (dims[2] != 1 || dims[0] < 2 || dims[1] < 2) return false;
		coordX[0] = org[0]; coordX[1] = org[0] + sp[0] * (dims[0] - 1);
		coordY[0] = org[1]; coordY[1] = org[1] + sp[1] * (dims[1] - 1);
	}
	else if (vtkRectilinearGrid *rg = vtkRectilinearGrid::SafeDownCast(ds)) {
		rg->GetDimensions(dims);
		if (dims[2] != 1 || dims[0] < 2 || dims[1] < 2) return false;
		vtkDataArray *ax = rg->GetXCoordinates(), *ay = rg->GetYCoordinates();
		if (!ax || !ay) return false;
		cx.resize(dims[0]); cy.resize(dims[1]);
		for (int i = 0; i < dims[0]; ++i) cx[i] = ax->GetComponent(i, 0);
		for (int j = 0; j < dims[1]; ++j) cy[j] = ay->GetComponent(j, 0);
		if (!vtkioAxisUniform(cx.data(), dims[0]) || !vtkioAxisUniform(cy.data(), dims[1]))
			return false;                       // genuinely non-uniform -> mesh, never a fake resample
		coordX[0] = cx.front(); coordX[1] = cx.back();
		coordY[0] = cy.front(); coordY[1] = cy.back();
	}
	else {
		return false;                            // structured (curvilinear) / unstructured -> mesh
	}
	vtkDataArray *sc = vtkioPointScalars(ds);
	if (!sc || sc->GetNumberOfTuples() < (vtkIdType)dims[0] * dims[1]) return false;

	out.kind = VtkIoLoad::Grid;
	out.nx = dims[0]; out.ny = dims[1];
	out.x0 = coordX[0]; out.x1 = coordX[1];
	out.y0 = coordY[0]; out.y1 = coordY[1];
	// iGMT's grid z is column-major z[i*ny + j] (GMT layout); a VTK structured point id runs x
	// fastest, so id = i + j*nx.
	out.z.resize((size_t)out.nx * out.ny);
	for (int j = 0; j < out.ny; ++j)
		for (int i = 0; i < out.nx; ++i)
			out.z[(size_t)i * out.ny + j] = (float)sc->GetComponent((vtkIdType)j * out.nx + i, 0);
	out.detail = QString("%1 grid %2x%3, scalar \"%4\"")
	             .arg(vtkImageData::SafeDownCast(ds) ? "image" : "rectilinear")
	             .arg(out.nx).arg(out.ny)
	             .arg(sc->GetName() ? sc->GetName() : "(unnamed)").toStdString();
	return true;
}

// The value a volume is coloured by: a ONE-component point array, the active scalars first, else the
// first such array that is not a colour. Null = none.
static vtkDataArray *vtkioVolumeValues(vtkDataSet *ds) {
	vtkPointData *pd = ds ? ds->GetPointData() : nullptr;
	if (!pd) return nullptr;
	if (vtkDataArray *a = pd->GetScalars())
		if (a->GetNumberOfComponents() == 1) return a;
	for (int i = 0; i < pd->GetNumberOfArrays(); ++i)
		if (vtkDataArray *a = pd->GetArray(i))
			if (a->GetNumberOfComponents() == 1) return a;
	return nullptr;
}

// Is an axis strictly increasing? A vtkRectilinearGrid slice plane is a node plane only when it is.
static bool vtkioAxisIncreasing(vtkDataArray *c) {
	if (!c || c->GetNumberOfTuples() < 2) return false;
	for (vtkIdType i = 1; i < c->GetNumberOfTuples(); ++i)
		if (!(c->GetTuple1(i) > c->GetTuple1(i - 1))) return false;
	return true;
}

// Try to read `ds` as a 3-D VOLUME, to be shown as a volume layer with its three slice planes
// (88_volume.cpp) instead of being reduced to its outer skin:
//   * a LATTICE -- vtkImageData (axis-aligned, positive spacing) or vtkRectilinearGrid with three axes
//     of >= 2 increasing nodes. The image's axes are written out as coordinates and its value array is
//     SHARED, not copied: the volume reads the reader's own buffer.
//   * anything else with 3-D cells (a curvilinear .vts, an unstructured .vtu, a rotated image): sliced by
//     axis-aligned CUT planes, values interpolated on the cut, nothing resampled.
// The values are a one-component POINT array; a volume that only carries cell values gets them as point
// values first (vtkCellDataToPointData, VTK's own averaging -- a cut interpolates point values).
// false = not a volume (2-D, no 3-D cells, or no value to colour by) -> the caller's skin path.
static bool vtkioAsVolume(vtkDataSet *ds, VtkIoLoad &out) {
	if (!ds || vtkPolyData::SafeDownCast(ds) || ds->GetNumberOfCells() == 0) return false;
	int dims[3] = { 0, 0, 0 };
	vtkImageData *im = vtkImageData::SafeDownCast(ds);
	vtkRectilinearGrid *rg = vtkRectilinearGrid::SafeDownCast(ds);
	vtkStructuredGrid *sg = vtkStructuredGrid::SafeDownCast(ds);
	if (im) im->GetDimensions(dims);
	else if (rg) rg->GetDimensions(dims);
	else if (sg) sg->GetDimensions(dims);
	if (im || rg || sg) {
		if (dims[0] < 2 || dims[1] < 2 || dims[2] < 2) return false;
	}
	else {
		bool solid = false;                       // an unstructured dataset: any 3-D cell makes it a volume
		for (vtkIdType i = 0; i < ds->GetNumberOfCells() && !solid; ++i)
			solid = vtkCellTypes::GetDimension((unsigned char)ds->GetCellType(i)) == 3;
		if (!solid) return false;
	}
	vtkSmartPointer<vtkDataSet> src = ds;
	vtkDataArray *val = vtkioVolumeValues(ds);
	if (!val) {
		vtkCellData *cd = ds->GetCellData();
		bool any = false;
		for (int i = 0; cd && i < cd->GetNumberOfArrays() && !any; ++i)
			any = cd->GetArray(i) && cd->GetArray(i)->GetNumberOfComponents() == 1;
		if (!any) return false;
		vtkNew<vtkCellDataToPointData> c2p;
		c2p->SetInputData(ds);
		c2p->Update();
		src = vtkDataSet::SafeDownCast(c2p->GetOutputDataObject(0));
		val = vtkioVolumeValues(src);
		if (!val) return false;
		im = vtkImageData::SafeDownCast(src);
		rg = vtkRectilinearGrid::SafeDownCast(src);
	}
	src->GetPointData()->SetScalars(val);         // THE value: the one the cut interpolates and colours by
	out.kind = VtkIoLoad::Volume;
	out.vval = val;
	double sp[3] = { 1, 1, 1 };
	if (im) im->GetSpacing(sp);
	const bool imLattice = im && sp[0] > 0 && sp[1] > 0 && sp[2] > 0 &&
	                       (!im->GetDirectionMatrix() || im->GetDirectionMatrix()->IsIdentity());
	const bool rgLattice = rg && vtkioAxisIncreasing(rg->GetXCoordinates()) &&
	                       vtkioAxisIncreasing(rg->GetYCoordinates()) && vtkioAxisIncreasing(rg->GetZCoordinates());
	if (imLattice) {
		double org[3];
		im->GetOrigin(org);
		auto lat = vtkSmartPointer<vtkRectilinearGrid>::New();
		lat->SetDimensions(dims);
		vtkNew<vtkDoubleArray> ax[3];
		for (int a = 0; a < 3; ++a) {
			for (int i = 0; i < dims[a]; ++i) ax[a]->InsertNextValue(org[a] + i * sp[a]);
		}
		lat->SetXCoordinates(ax[0]);  lat->SetYCoordinates(ax[1]);  lat->SetZCoordinates(ax[2]);
		lat->GetPointData()->SetScalars(val);         // the reader's own array: same point order (x fastest)
		out.vds = lat;
		out.lattice = true;
	}
	else if (rgLattice) {
		out.vds = rg;
		out.lattice = true;
	}
	else {
		out.vds = src;
		out.lattice = false;
	}
	double b[6];
	out.vds->GetBounds(b);
	out.x0 = b[0]; out.x1 = b[1]; out.y0 = b[2]; out.y1 = b[3]; out.z0 = b[4]; out.z1 = b[5];
	out.detail = QString("%1 volume, %2 points, value \"%3\"%4")
	             .arg(QString::fromLatin1(ds->GetClassName()))
	             .arg((long long)ds->GetNumberOfPoints())
	             .arg(val->GetName() ? val->GetName() : "(unnamed)")
	             .arg(out.lattice ? "" : ", sliced by cut planes").toStdString();
	return true;
}

// Reduce any dataset to the polydata every mesh/line/point path speaks. A polydata passes through
// (triangulated only when it carries strips, which the flat sides/indices encoding cannot express).
static vtkSmartPointer<vtkPolyData> vtkioAsPolyData(vtkDataSet *ds) {
	vtkSmartPointer<vtkPolyData> pd = vtkPolyData::SafeDownCast(ds);
	if (!pd) {
		vtkNew<vtkDataSetSurfaceFilter> surf;   // volume / unstructured / curvilinear -> its skin
		surf->SetInputData(ds);
		surf->Update();
		pd = surf->GetOutput();
	}
	if (pd && pd->GetNumberOfStrips() > 0) {
		vtkNew<vtkTriangleFilter> tri;
		tri->SetInputData(pd);
		tri->Update();
		pd = tri->GetOutput();
	}
	return pd;
}

// glTF's scene convention is Y-UP (+Y up, +Z toward the viewer); iGMT — and every VTK scene it
// builds, the axes cube and the gizmo included — is Z-UP. A model read straight in therefore lies on
// its side. +90 degrees about X is the whole conversion: (x, y, z) -> (x, -z, y).
//
// Applied ONCE, here, to the polydata the display paths receive — never inside a builder and never
// as a camera trick. A rotation living at the read door is a property of the FORMAT; the same
// rotation living further in would have to be remembered by every builder a mesh can reach, which is
// the shape SACRED_LAW.md's preference-application law names as the violation.
static vtkSmartPointer<vtkPolyData> vtkioYUpToZUp(vtkPolyData *pd) {
	if (!pd) return nullptr;
	vtkNew<vtkTransform> t;
	t->RotateX(90.0);
	vtkNew<vtkTransformPolyDataFilter> f;
	f->SetTransform(t);
	f->SetInputData(pd);
	f->Update();
	vtkSmartPointer<vtkPolyData> out = f->GetOutput();
	return (out && out->GetNumberOfPoints() > 0) ? out : vtkSmartPointer<vtkPolyData>(pd);
}

// The dataset to display, out of whatever the reader produced.
//
// A plain dataset is itself. A COMPOSITE is where the two file families genuinely disagree, so this
// is the one place that decides between them:
//
//   * a glTF file is a SCENE — many separate meshes that together ARE the model. Taking the first
//     leaf would put one chair of a room on screen, so every leaf is reduced to polydata and
//     APPENDED into one. `merged` says so, and the caller reports it.
//   * a .vtm whose first leaf is a RASTER (vtkImageData / vtkRectilinearGrid) keeps the old answer,
//     that first leaf: those blocks are a grid, and appending a grid into a polydata soup would
//     throw away the very structure `vtkioAsGrid` exists to recognise.
//
// Either way `nblocks` is the number of non-empty leaves, so the detail line can say what was in
// the file rather than what happened to be shown.
static vtkSmartPointer<vtkDataSet> vtkioResolveDataSet(vtkDataObject *obj, int &nblocks, bool &merged) {
	nblocks = 0;
	merged = false;
	if (!obj) return nullptr;
	if (vtkDataSet *ds = vtkDataSet::SafeDownCast(obj)) { nblocks = 1; return ds; }
	vtkCompositeDataSet *cds = vtkCompositeDataSet::SafeDownCast(obj);
	if (!cds) return nullptr;
	std::vector<vtkSmartPointer<vtkDataSet>> leaves;
	auto it = vtk::TakeSmartPointer(cds->NewIterator());
	for (it->InitTraversal(); !it->IsDoneWithTraversal(); it->GoToNextItem())
		if (vtkDataSet *ds = vtkDataSet::SafeDownCast(it->GetCurrentDataObject()))
			if (ds->GetNumberOfPoints() > 0) leaves.push_back(ds);
	nblocks = (int)leaves.size();
	if (leaves.empty()) return nullptr;
	if (nblocks == 1) return leaves[0];
	if (vtkImageData::SafeDownCast(leaves[0]) || vtkRectilinearGrid::SafeDownCast(leaves[0]))
		return leaves[0];                        // a raster composite: the grid path owns this
	vtkNew<vtkAppendPolyData> app;
	int nin = 0;
	for (auto &ds : leaves) {
		vtkSmartPointer<vtkPolyData> pd = vtkioAsPolyData(ds);
		if (!pd || pd->GetNumberOfPoints() == 0) continue;
		app->AddInputData(pd);
		++nin;
	}
	if (nin == 0) return leaves[0];
	app->Update();
	vtkSmartPointer<vtkPolyData> out = app->GetOutput();
	if (!out || out->GetNumberOfPoints() == 0) return leaves[0];
	merged = true;
	return out;
}

// Fill `out` from a polydata: polygon cells -> Mesh, else line cells -> Lines, else -> Points.
static bool vtkioFromPolyData(vtkPolyData *pd, VtkIoLoad &out, std::string &err) {
	if (!pd || pd->GetNumberOfPoints() == 0) { err = "dataset has no points"; return false; }
	const vtkIdType np = pd->GetNumberOfPoints();
	out.xyz.resize((size_t)np * 3);
	for (vtkIdType i = 0; i < np; ++i) {
		double p[3];
		pd->GetPoint(i, p);
		out.xyz[(size_t)i * 3 + 0] = p[0];
		out.xyz[(size_t)i * 3 + 1] = p[1];
		out.xyz[(size_t)i * 3 + 2] = p[2];
	}
	double b[6];
	pd->GetBounds(b);
	out.x0 = b[0]; out.x1 = b[1];            // the grid fields double as the mesh/overlay bbox
	out.y0 = b[2]; out.y1 = b[3];
	out.z0 = b[4]; out.z1 = b[5];
	// A flat sheet (a plane of quads at constant x, a mesh with no relief) has a zero-span axis; give
	// the DECLARED data range one so the axis annotates sensibly. The axes CUBE has its own guard for
	// the same case at the one box setter every caller shares (axesSetBounds, 10_geometry.cpp).
	if (!(out.x1 > out.x0)) { out.x0 -= 0.5; out.x1 += 0.5; }
	if (!(out.y1 > out.y0)) { out.y0 -= 0.5; out.y1 += 0.5; }
	if (!(out.z1 > out.z0)) { out.z0 -= 0.5; out.z1 += 0.5; }

	if (pd->GetNumberOfPolys() > 0) {
		auto it = vtk::TakeSmartPointer(pd->GetPolys()->NewIterator());
		for (it->GoToFirstCell(); !it->IsDoneWithTraversal(); it->GoToNextCell()) {
			vtkIdList *ids = it->GetCurrentCell();
			const int n = (int)ids->GetNumberOfIds();
			if (n < 3) continue;
			out.sides.push_back(n);
			for (int k = 0; k < n; ++k) out.indices.push_back((int)ids->GetId(k));
		}
	}
	if (!out.sides.empty()) {
		out.kind = VtkIoLoad::Mesh;
		// The mesh's OWN colours. Per-VERTEX first: point ids are global and stable, so a colour
		// array indexes the vertices this function just emitted, whatever else the polydata holds.
		out.vrgb = vtkioColors(pd->GetPointData(), np);
		if (out.vrgb.empty()) {
			// Per-FACE only when a cell id IS a face id -- cell data is numbered over verts, then
			// lines, then polys, then strips, and the loop above also drops any degenerate cell. If
			// either is true the array does not line up with `sides`, and colouring faces by a
			// shifted index paints the wrong triangles rather than failing, so it is not attempted.
			const vtkIdType npoly = pd->GetNumberOfPolys();
			if (pd->GetNumberOfCells() == npoly && (vtkIdType)out.sides.size() == npoly)
				out.frgb = vtkioColors(pd->GetCellData(), npoly);
		}
		out.detail = QString("polygon mesh: %1 vertices, %2 faces%3")
		             .arg((long long)np).arg((long long)out.sides.size())
		             .arg(out.vrgb.empty() ? (out.frgb.empty() ? "" : ", per-face colours")
		                                   : ", per-vertex colours").toStdString();
		return true;
	}
	if (pd->GetNumberOfLines() > 0) {
		// The overlay encoding is one flat point list + segment start offsets, so the points are
		// RE-EMITTED in cell order (a VTK line cell indexes shared points in any order).
		std::vector<double> lx;
		auto it = vtk::TakeSmartPointer(pd->GetLines()->NewIterator());
		for (it->GoToFirstCell(); !it->IsDoneWithTraversal(); it->GoToNextCell()) {
			vtkIdList *ids = it->GetCurrentCell();
			if (ids->GetNumberOfIds() < 2) continue;
			out.segoff.push_back((int)(lx.size() / 3));
			for (vtkIdType k = 0; k < ids->GetNumberOfIds(); ++k) {
				double p[3];
				pd->GetPoint(ids->GetId(k), p);
				lx.push_back(p[0]); lx.push_back(p[1]); lx.push_back(p[2]);
			}
		}
		if (!out.segoff.empty()) {
			out.segoff.push_back((int)(lx.size() / 3));      // trailing sentinel: addOverlay's contract
			out.xyz.swap(lx);
			out.kind = VtkIoLoad::Lines;
			out.detail = QString("%1 polylines, %2 vertices")
			             .arg((long long)out.segoff.size() - 1)
			             .arg((long long)(out.xyz.size() / 3)).toStdString();
			return true;
		}
	}
	out.kind = VtkIoLoad::Points;
	out.detail = QString("point cloud: %1 points").arg((long long)np).toStdString();
	return true;
}

// Read `path` and classify it. false + `err` on any failure.
static bool vtkioLoad(const std::string &path, VtkIoLoad &out, std::string &err) {
	if (QString::fromStdString(path).endsWith(".splat", Qt::CaseInsensitive)) return vtkioReadSplat(path, out, err);
	if (QString::fromStdString(path).endsWith(".spz", Qt::CaseInsensitive)) return vtkioReadSpz(path, out, err);
	bool yUp = false;
	vtkSmartPointer<vtkDataObject> obj = vtkioReadFile(path, err, yUp, &out);
	if (!obj) return false;
	int nblocks = 0;
	bool merged = false;
	vtkSmartPointer<vtkDataSet> ds = vtkioResolveDataSet(obj, nblocks, merged);
	if (!ds || ds->GetNumberOfPoints() == 0) { err = "VTK file holds no point data"; return false; }
	// What the composite turned into, said once so both branches below read the same: either every
	// block IS on screen, or only the first one is.
	const std::string blocks = nblocks <= 1 ? std::string()
	                         : QString(merged ? " (%1 blocks merged)" : " (block 1 of %1)")
	                           .arg(nblocks).toStdString();
	if (!yUp && vtkioAsGrid(ds, out)) {           // a Y-up SCENE is never an iGMT grid
		out.detail += blocks;
		return true;
	}
	if (!yUp && !merged && vtkioAsVolume(ds, out)) {   // a 3-D volume: its slices, not its skin
		out.detail += blocks;
		return true;
	}
	vtkSmartPointer<vtkPolyData> pd = vtkioAsPolyData(ds);
	if (yUp) pd = vtkioYUpToZUp(pd);
	if (!vtkioFromPolyData(pd, out, err)) return false;
	if (out.pic && pd->GetPointData()->GetTCoords()) out.picPD = pd;
	out.detail += blocks;
	if (out.picPD) out.detail += ", with its texture";
	if (yUp) out.detail += " (glTF Y-up rotated to Z-up)";
	return true;
}

// Is an animated model on screen? Models whose layer was removed are dropped here.
static bool meshAnimShown(Scene *s) {
	auto &v = s->anims;
	v.erase(std::remove_if(v.begin(), v.end(), [](const MeshAnim &a) { return !a.actor; }), v.end());
	return std::any_of(v.begin(), v.end(), [](const MeshAnim &a) { return a.actor->GetVisibility() != 0; });
}

// Move the animated models on screen `dt` seconds on, round and round. A pose moves points and nothing
// else, so it goes through the same steps the file did at the open and lands in the mesh being drawn.
static void meshAnimStep(Scene *s, double dt) {
	for (MeshAnim &a : s->anims) {
		auto *m = (a.actor && a.actor->GetVisibility()) ? vtkPolyDataMapper::SafeDownCast(a.actor->GetMapper()) : nullptr;
		if (!m) continue;
		a.t = std::fmod(a.t + dt, a.dur);
		a.reader->ApplyDeformationsToGeometryOff();   // off and on: drops the last pose. VTK writes the new one
		a.reader->ApplyDeformationsToGeometryOn();    // of EVERY part of a mesh over its first part
		a.reader->UpdateTimeStep(a.t);
		int nblocks = 0;
		bool merged = false;
		vtkSmartPointer<vtkDataSet> ds = vtkioResolveDataSet(a.reader->GetOutputDataObject(0), nblocks, merged);
		if (!ds) continue;
		vtkSmartPointer<vtkPolyData> pose = vtkioYUpToZUp(vtkioAsPolyData(ds));
		auto *norms = vtkPolyDataNormals::SafeDownCast(m->GetInputAlgorithm());   // computes them itself
		vtkPolyData *mesh = vtkPolyData::SafeDownCast(norms ? norms->GetInput() : m->GetInput());
		if (!pose || !mesh || pose->GetNumberOfPoints() != mesh->GetNumberOfPoints()) continue;
		mesh->SetPoints(pose->GetPoints());
		if (!norms && pose->GetPointData()->GetNormals()) mesh->GetPointData()->SetNormals(pose->GetPointData()->GetNormals());
		mesh->Modified();
	}
	s->ren->ResetCameraClippingRange();
	if (s->widget && s->widget->renderWindow()) s->widget->renderWindow()->Render();
}

// Read a mesh file as a SYMBOL GLYPH source ("Symbol > Load 3-D model…", 50_scene.cpp). Same readers
// as vtkioLoad above — this is not a second loader, it is the mesh half of the same one aimed at a
// different consumer — plus the two things a glyph source must satisfy that a scene mesh need not:
//
//   * ONE cell type, with normals. vtkGlyph3DMapper instances the source as it stands, and a mixed
//     polygon/strip soup with no normals shades in flat patches, which on a small body reads as a
//     corrupt model rather than as a lighting problem.
//   * THE UNIT CONTRACT. Every glyph in this app is centred on the origin and one unit across, which
//     is what makes the size rules (sizePx, worldSize) mean the same thing for all of them. A model
//     arrives in whatever units its author used — millimetres, metres, or an arbitrary modelling
//     grid — so it is centred and scaled by its LONGEST side here, once, rather than every size
//     consumer downstream learning about model units.
static vtkSmartPointer<vtkPolyData> vtkioReadGlyphModel(const std::string &path, std::string &err) {
	bool yUp = false;
	vtkSmartPointer<vtkDataObject> obj = vtkioReadFile(path, err, yUp);
	if (!obj) return nullptr;
	int nblocks = 0;
	bool merged = false;
	vtkSmartPointer<vtkDataSet> ds = vtkioResolveDataSet(obj, nblocks, merged);
	if (!ds || ds->GetNumberOfPoints() == 0) { err = "that file holds no geometry"; return nullptr; }
	vtkSmartPointer<vtkPolyData> pd = vtkioAsPolyData(ds);
	if (yUp) pd = vtkioYUpToZUp(pd);
	if (!pd || pd->GetNumberOfPolys() + pd->GetNumberOfStrips() == 0) {
		err = "that file holds no SURFACE geometry (a glyph needs faces, not points or lines)";
		return nullptr;
	}
	vtkNew<vtkTriangleFilter> tri;
	tri->SetInputData(pd);
	vtkNew<vtkPolyDataNormals> nrm;
	nrm->SetInputConnection(tri->GetOutputPort());
	nrm->ComputePointNormalsOn(); nrm->ComputeCellNormalsOff(); nrm->SplittingOn();
	nrm->Update();
	vtkPolyData *lit = nrm->GetOutput();
	if (!lit || lit->GetNumberOfPoints() == 0) { err = "that model could not be triangulated"; return nullptr; }
	double b[6];
	lit->GetBounds(b);
	const double span = std::max(std::max(b[1] - b[0], b[3] - b[2]), b[5] - b[4]);
	const double k = (span > 1e-12) ? 1.0 / span : 1.0;
	vtkNew<vtkTransform> t;                     // PreMultiply: the translate runs first, then the scale
	t->Scale(k, k, k);
	t->Translate(-(b[0] + b[1]) * 0.5, -(b[2] + b[3]) * 0.5, -(b[4] + b[5]) * 0.5);
	vtkNew<vtkTransformPolyDataFilter> xf;
	xf->SetInputData(lit);
	xf->SetTransform(t);
	xf->Update();
	vtkSmartPointer<vtkPolyData> out = vtkSmartPointer<vtkPolyData>::New();
	out->DeepCopy(xf->GetOutput());             // owned outright: the filter chain dies with this call
	return out;
}

// ── writing ────────────────────────────────────────────────────────────────────────────────────
// The Save dialog's VTK entries (kGridFmts / kImageFmts, 30_app.cpp) never reach Julia: GMT and GDAL
// cannot write these, so saveObjectDialog routes the vtk* format codes straight here.

// The grid layer the Save request names: empty name = the window's base relief, otherwise the
// matching extra. Fills the caller's pointers with that layer's own data. false = no such grid.
static bool vtkioResolveGrid(Scene *s, const std::string &name, const GridZ *&z,
                             int &nx, int &ny, double &x0, double &x1, double &y0, double &y1) {
	if (!s) return false;
	if (name.empty() || name == s->surfName) {
		if (s->gridZ.empty()) return false;
		z = &s->gridZ; nx = s->gnx; ny = s->gny;
		x0 = s->gx0; x1 = s->gx1; y0 = s->gy0; y1 = s->gy1;
		return true;
	}
	for (auto &ex : s->extras) {
		if (ex.name != name || ex.gridZ.empty()) continue;
		z = &ex.gridZ; nx = ex.gnx; ny = ex.gny;
		x0 = ex.gx0; x1 = ex.gx1; y0 = ex.gy0; y1 = ex.gy1;
		return true;
	}
	return false;
}

// A grid layer as a vtkImageData: one float point-scalar array named after the layer, x fastest.
static vtkSmartPointer<vtkImageData> vtkioGridToImage(const GridZ &z, int nx, int ny,
                                                      double x0, double x1, double y0, double y1,
                                                      const std::string &name) {
	vtkNew<vtkImageData> im;
	im->SetDimensions(nx, ny, 1);
	im->SetOrigin(x0, y0, 0.0);
	im->SetSpacing(nx > 1 ? (x1 - x0) / (nx - 1) : 1.0, ny > 1 ? (y1 - y0) / (ny - 1) : 1.0, 1.0);
	vtkNew<vtkFloatArray> arr;
	arr->SetName(name.empty() ? "z" : name.c_str());
	arr->SetNumberOfComponents(1);
	arr->SetNumberOfTuples((vtkIdType)nx * ny);
	for (int j = 0; j < ny; ++j)
		for (int i = 0; i < nx; ++i)
			arr->SetValue((vtkIdType)j * nx + i, z.at(i, j));   // the layer, read where it lies -> VTK x-fastest
	im->GetPointData()->SetScalars(arr);
	return im;
}

// The polydata actually being rendered for the named object — what a .vtp save must write. Uses the
// SAME name resolution as the grid case above, then the actor's mapper input (the mesh/cloud/surface
// as built, so what lands on disk is what is on screen).
static vtkSmartPointer<vtkPolyData> volumeSlicesPD(const VolumeSlices &v);       // 88_volume.cpp
static vtkSmartPointer<vtkPolyData> vtkioResolvePolyData(Scene *s, const std::string &name) {
	if (!s) return nullptr;
	vtkActor *a = nullptr;
	if (name.empty() || name == s->surfName) {
		if (!s->tiles.empty()) a = s->tiles.front();     // tiled base: only the resident tiles exist
		else if (s->surf)      a = s->surf;
	}
	else {
		for (auto &ex : s->extras)
			if (ex.name == name && ex.actor) {
				if (ex.vol && ex.vol->solid) {               // the true volume view has no surface: its planes are written
					VolumeSlices v = *ex.vol;
					v.solid = false;
					return volumeSlicesPD(v);
				}
				a = ex.actor;
				break;
			}
	}
	if (!a || !a->GetMapper()) return nullptr;
	return vtkPolyData::SafeDownCast(a->GetMapper()->GetInput());
}

// An IMAGE is never written from here: its texture is the SCREEN copy (capped at kImageTexMax, without
// georeference), not the image. Image VTK saves go to Julia (saveObjectDialog), which holds the image at
// full resolution and writes it through gmtvtk_write_vtk_image below.
//
// `buf` is w*h pixels of nb bytes, row 0 = SOUTH, x fastest (VTK's own order); point (i, j) sits at
// (ox + i*dx, oy + j*dy) — the pixel centres. code "vtk_vti" = XML ImageData, "vtk_legacy" = legacy .vtk.
// Returns 1 when written.
extern "C" __declspec(dllexport) int gmtvtk_write_vtk_image(const char *path, const char *code,
                                                          const unsigned char *buf, int w, int h, int nb,
                                                          double ox, double oy, double dx, double dy) {
	if (!path || !code || !buf || w < 1 || h < 1 || nb < 1 || nb > 4) return 0;
	vtkNew<vtkImageData> im;
	im->SetDimensions(w, h, 1);
	im->SetOrigin(ox, oy, 0.0);
	im->SetSpacing(dx, dy, 1.0);
	vtkNew<vtkUnsignedCharArray> arr;
	arr->SetName("image");
	arr->SetNumberOfComponents(nb);
	arr->SetNumberOfTuples((vtkIdType)w * h);
	memcpy(arr->GetPointer(0), buf, (size_t)w * h * nb);
	im->GetPointData()->SetScalars(arr);
	if (std::strcmp(code, "vtk_vti") == 0) {
		vtkNew<vtkXMLImageDataWriter> wr;
		wr->SetFileName(path);
		wr->SetInputData(im);
		wr->SetDataModeToBinary();
		return wr->Write() != 0 ? 1 : 0;
	}
	if (std::strcmp(code, "vtk_legacy") == 0) {
		vtkNew<vtkDataSetWriter> wr;
		wr->SetFileName(path);
		wr->SetFileTypeToBinary();
		wr->SetInputData(im);
		return wr->Write() != 0 ? 1 : 0;
	}
	return 0;
}

// Write the named GRID or MESH in the requested VTK format. `code` is the Save dialog's format code
// ("vtk_vti" / "vtk_vtp" / "vtk_legacy"). false + `err` when there is nothing of that shape to write.
static bool vtkioSaveObject(Scene *s, const std::string &name, const std::string &code,
                            const std::string &path, std::string &err) {
	const GridZ *z = nullptr;
	int nx = 0, ny = 0;
	double x0 = 0, x1 = 0, y0 = 0, y1 = 0;
	const bool haveGrid = vtkioResolveGrid(s, name, z, nx, ny, x0, x1, y0, y1);

	if (code == "vtk_vti") {
		// A grid layer writes its z as a float scalar (an image is written by Julia: see above).
		if (!haveGrid) { err = "no grid in this layer (a mesh saves as .vtp)"; return false; }
		vtkSmartPointer<vtkImageData> im = vtkioGridToImage(*z, nx, ny, x0, x1, y0, y1, name);
		vtkNew<vtkXMLImageDataWriter> w;
		w->SetFileName(path.c_str());
		w->SetInputData(im);
		w->SetDataModeToBinary();
		return w->Write() != 0 ? true : (err = "vtkXMLImageDataWriter failed", false);
	}
	if (code == "vtk_vtp") {
		vtkSmartPointer<vtkPolyData> pd = vtkioResolvePolyData(s, name);
		if (!pd) { err = "this layer has no renderable polydata to write"; return false; }
		vtkNew<vtkXMLPolyDataWriter> w;
		w->SetFileName(path.c_str());
		w->SetInputData(pd);
		w->SetDataModeToBinary();
		return w->Write() != 0 ? true : (err = "vtkXMLPolyDataWriter failed", false);
	}
	if (code == "vtk_legacy") {
		vtkNew<vtkDataSetWriter> w;                       // legacy .vtk takes either dataset kind
		w->SetFileName(path.c_str());
		w->SetFileTypeToBinary();
		if (haveGrid) w->SetInputData(vtkioGridToImage(*z, nx, ny, x0, x1, y0, y1, name));
		else {
			vtkSmartPointer<vtkPolyData> pd = vtkioResolvePolyData(s, name);
			if (!pd) { err = "nothing renderable in this layer to write"; return false; }
			w->SetInputData(pd);
		}
		return w->Write() != 0 ? true : (err = "vtkDataSetWriter failed", false);
	}
	err = "unknown VTK format code";
	return false;
}

// Does this Save format code belong to us (rather than Julia's GMT/GDAL writers)?
static bool vtkioIsVtkSaveCode(const QString &code) { return code.startsWith(QLatin1String("vtk_")); }

// File > Save Image on a window that is SHOWING A GRID (a plain grid, a cube layer, a tsunami layer):
// the picture that grid displays, gmtvtk_grid_picture_h (90_c_api.cpp) — one pixel per node, on the
// grid's own geometry. Same format dialog as every image save. The GMT/GDAL formats go to Julia as
// "gridimage;<fmt>;<path>;<name>" (_on_save fetches the same picture and writes it georeferenced);
// the VTK formats are written here, as a 3-band vtkImageData over the grid's own nodes.
extern "C" __declspec(dllexport) int gmtvtk_grid_picture_h(void*, const char*, unsigned char**, int*, int*);
extern "C" __declspec(dllexport) void gmtvtk_free_rgb(unsigned char*);
static void saveGridPictureDialog(Scene *s, const QString &name) {
	SaveFormatDialog dlg(s ? s->win : nullptr, false, name);
	if (dlg.exec() != QDialog::Accepted || dlg.path.isEmpty()) return;
	if (!vtkioIsVtkSaveCode(dlg.code)) {
		if (!g_juliaSave) {
			if (s && s->win) s->win->statusBar()->showMessage("Save: callback not registered", 3000);
			return;
		}
		const QString req = QString("gridimage;%1;%2;%3").arg(dlg.code).arg(dlg.path).arg(name);
		g_juliaSave(s, req.toUtf8().constData());
		return;
	}
	const std::string nm = name.toStdString();
	const GridZ *z = nullptr;
	int nx = 0, ny = 0, w = 0, h = 0;
	double x0 = 0, x1 = 0, y0 = 0, y1 = 0;
	unsigned char *rgb = nullptr;
	std::string err;
	if (!vtkioResolveGrid(s, nm, z, nx, ny, x0, x1, y0, y1) ||
	    !gmtvtk_grid_picture_h(s, nm.c_str(), &rgb, &w, &h) || w != nx || h != ny)
		err = "this grid has no displayed picture to write";
	else {
		vtkNew<vtkImageData> im;
		im->SetDimensions(nx, ny, 1);
		im->SetOrigin(x0, y0, 0.0);
		im->SetSpacing((x1 - x0) / (nx - 1), (y1 - y0) / (ny - 1), 1.0);
		im->AllocateScalars(VTK_UNSIGNED_CHAR, 3);
		auto *dst = static_cast<unsigned char*>(im->GetScalarPointer());
		for (int j = 0; j < ny; ++j)                   // picture row 0 = north, VTK row 0 = south
			memcpy(dst + (size_t)j * nx * 3, rgb + (size_t)(ny - 1 - j) * nx * 3, (size_t)nx * 3);
		bool ok;
		if (dlg.code == QLatin1String("vtk_vti")) {
			vtkNew<vtkXMLImageDataWriter> wr;
			wr->SetFileName(dlg.path.toStdString().c_str());
			wr->SetInputData(im);
			wr->SetDataModeToBinary();
			ok = wr->Write() != 0;
		}
		else {
			vtkNew<vtkDataSetWriter> wr;
			wr->SetFileName(dlg.path.toStdString().c_str());
			wr->SetFileTypeToBinary();
			wr->SetInputData(im);
			ok = wr->Write() != 0;
		}
		if (!ok) err = "the VTK writer failed";
	}
	if (rgb) gmtvtk_free_rgb(rgb);
	if (!s || !s->win) return;
	if (err.empty()) s->win->statusBar()->showMessage("Saved " + dlg.path, 4000);
	else QMessageBox::warning(s->win, "Save failed", "Could not write " + dlg.path + "\n\n" + QString::fromStdString(err));
}

// Put WHAT IS ON SCREEN on the system clipboard as a bitmap — the rendered frame, not the source
// raster. A picture wrapped on the globe (or tilted in 3-D, or exaggerated) is displayed by the
// PROJECTION, which lives in the render, so copying the texture's own rows handed back a flat
// Cartesian image that the user is not looking at. Saving to a FILE is the other job and keeps the
// data (georeferenced, full precision); the clipboard is the picture.
// Captured at scale 2 through captureViewRGBA (50_scene.cpp) — the SAME capture the GMT.jl script
// export's globe/cube view uses — so it arrives WITHOUT the window background: the planet, the map
// and its annotation over transparent pixels, ready to paste onto a slide. VTK image rows run
// bottom-up, QImage top-down, hence the vertical mirror.
static bool sceneCopyViewToClipboard(Scene *s, std::string &err) {
	vtkSmartPointer<vtkImageData> im = captureViewRGBA(s, 2);   // the ONE capture (50_scene.cpp)
	if (!im) { err = "the frame could not be captured"; return false; }
	int dims[3] = {0, 0, 0};
	im->GetDimensions(dims);
	const int w = dims[0], h = dims[1];
	const int comps = im->GetNumberOfScalarComponents();
	if (w <= 0 || h <= 0 || im->GetScalarType() != VTK_UNSIGNED_CHAR || (comps != 3 && comps != 4)) {
		err = "unsupported frame format (need 8-bit RGB or RGBA)";
		return false;
	}
	const unsigned char *src = (const unsigned char *)im->GetScalarPointer();
	if (!src) { err = "the captured frame has no pixels"; return false; }
	QImage qi(w, h, comps == 4 ? QImage::Format_RGBA8888 : QImage::Format_RGB888);
	const size_t rowBytes = (size_t)w * comps;
	for (int y = 0; y < h; ++y)                       // row 0 of a VTK frame is the BOTTOM scanline
		memcpy(qi.scanLine(h - 1 - y), src + (size_t)y * rowBytes, rowBytes);

	// PNG ON THE CLIPBOARD, not just a bitmap. A plain setImage() publishes Windows' CF_DIB, which
	// has no alpha channel: the receiving application then pastes the RGB underneath, and the RGB
	// under a transparent pixel is still the viewer's background colour — so a capture that really
	// IS transparent (alpha 0 over the whole backdrop) pastes as a rectangle of window background.
	// PowerPoint, Word, browsers and image editors all prefer the PNG flavour when it is offered,
	// and that one carries the alpha. The bitmap stays on as the fallback for anything that only
	// speaks CF_DIB.
	QByteArray png;
	{
		QBuffer buf(&png);
		buf.open(QIODevice::WriteOnly);
		qi.save(&buf, "PNG");
	}
	// THE BITMAP FLAVOUR MUST BE OPAQUE. Microsoft Word (and Office generally) takes the bitmap, not
	// the PNG, and a 32-bit DIB that carries an alpha channel is read there as premultiplied — an
	// image whose background alpha is 0 then pastes as NOTHING AT ALL, the whole picture invisible.
	// So the DIB is handed over already composited on white, in a format with no alpha channel to
	// misread (Format_RGB32), while the PNG below keeps the real transparency for everything that
	// understands it. One capture, two flavours, each in the form its consumer can actually render.
	QImage flat(qi.size(), QImage::Format_RGB32);
	flat.fill(Qt::white);
	{
		QPainter p(&flat);
		p.drawImage(0, 0, qi);
	}
	QMimeData *md = new QMimeData();                  // the clipboard takes ownership
	md->setImageData(flat);
	if (!png.isEmpty()) {
		md->setData(QStringLiteral("PNG"), png);       // the Windows "PNG" registered clipboard format
		md->setData(QStringLiteral("image/png"), png); // the MIME name, for X11/Wayland hosts
	}
	QApplication::clipboard()->setMimeData(md);
	return true;
}
