# Iso-surfaces of a 3-D cube (a tomography model, an earthquake-count volume). The C side extracts
# the surface (gmtvtk_add_isosurface_h -> VTK's contour filter) and hands it to the ONE mesh-layer
# door, gmtvtk_add_mesh_h, so an iso-surface is an ordinary mesh layer: Scene Objects row, properties,
# Remove, its own VE. The cube goes over WHERE IT LIES with its layout code — never transposed.

# The cube as the C side takes it: the buffer where it lies, plus NODE coordinates (a pixel-registered
# cube keeps its cell EDGES in x/y, so its nodes are the centres). ONE preparation for both doors.
function _iso_cube(C::GMTgrid, who::String)
	ndims(C.z) == 3 || error("$who: C must be a 3-D cube; its z has $(ndims(C.z)) dimensions")
	reg = Int(C.registration)
	nx, ny, nz = length(C.x) - reg, length(C.y) - reg, size(C.z, 3)
	nx * ny * nz == length(C.z) ||
		error("$who: cube dims $(nx)x$(ny)x$(nz) do not match its z buffer ($(length(C.z)) values)")
	length(C.v) == nz || error("$who: the cube has $nz layers but $(length(C.v)) layer heights in C.v")
	xc = reg == 1 ? Float64.(C.x[1:end-1]) .+ C.inc[1] / 2 : Float64.(C.x)
	yc = reg == 1 ? Float64.(C.y[1:end-1]) .+ C.inc[2] / 2 : Float64.(C.y)
	z  = eltype(C.z) === Float32 ? C.z : Float32.(C.z)   # no copy when it is already Float32
	return z, xc, yc, Float64.(C.v), nx, ny, nz
end

"""
	isosurface(C::GMTgrid; level) -> GMTfv

The surface where the 3-D cube `C` crosses `level`, as a triangle mesh (`GMTfv`). Same extraction as
[`isosurface!`](@ref) (VTK's contour filter), but it needs no window: the mesh comes back as a value to
view with `viz`, or to keep working on with GMT.jl.

- `C`: a 3-D `GMTgrid` cube. Its layers sit at the heights `C.v`, which may be irregular. The first
  array dimension is `y` (rows), the second `x`, the third the layer, as `GMT.mat2grid` expects.
- `level`: the value the surface passes through. Errors when the cube never crosses it.

Returns a `GMTfv` of triangles (1-based face indices) whose `bbox` is the mesh's extent. Its `proj4` is
lon/lat when the cube is geographic, empty otherwise.

Example: a gyroid, the surface `cos(x)sin(y) + cos(y)sin(z) + cos(z)sin(x) = 0`, thickened into a shell
(`max(g - 0.4, -g - 0.4)`) and sampled on a 50 x 50 x 50 cube. The outermost nodes are set far above 0 so
the surface closes on the cube's faces:

```julia
using GMT, InteractiveGMT

gyroid(v)       = cos(v[1])*sin(v[2]) + cos(v[2])*sin(v[3]) + cos(v[3])*sin(v[1])
gyroid_shell(v) = max(gyroid(v) - 0.4, -gyroid(v) - 0.4)
xr, yr, zr = ntuple(_ -> LinRange(0, pi*4, 50), 3)
A = Float32[gyroid_shell((x, y, z)) for y in yr, x in xr, z in zr]     # rows = y
A[1,:,:] .= 1e10; A[:,1,:] .= 1e10; A[:,:,1] .= 1e10
A[end,:,:] .= 1e10; A[:,end,:] .= 1e10; A[:,:,end] .= 1e10

C  = GMT.mat2grid(A, x=xr, y=yr, v=zr)             # a cube: 3-D array + its x, y and layer coordinates
FV = isosurface(C; level=0)                     # 45 072 vertices, 90 356 triangles
InteractiveGMT.viz(FV, cmap=makecpt(T="0/1", cmap="darkgreen,lightgreen"))
```

![The gyroid shell, the iso-surface at level 0](assets/isosurface_gyroid.jpg)

`viz` is exported by both GMT and InteractiveGMT, so with both loaded call it as `InteractiveGMT.viz`.
"""
function isosurface(C::GMTgrid; level::Real)::GMTfv
	z, xc, yc, zc, nx, ny, nz = _iso_cube(C, "isosurface")
	nv = Ref{Cint}(0);  nf = Ref{Cint}(0)
	ok = GC.@preserve z xc yc zc ccall(_fn(:gmtvtk_isosurface_count), Cint,
		(Ptr{Cfloat}, Cint, Cint, Cint, Cint, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cdouble}, Cdouble, Ptr{Cint}, Ptr{Cint}),
		z, nx, ny, nz, _grid_layout_code(C), xc, yc, zc, Float64(level), nv, nf)
	ok == -1 && error("isosurface: the cube never crosses level=$level")
	ok == 0  && error("isosurface: bad cube")
	V = Matrix{Float64}(undef, nv[], 3);  F = Matrix{Int32}(undef, nf[], 3)
	ccall(_fn(:gmtvtk_isosurface_take), Cint, (Ptr{Cdouble}, Ptr{Cint}), V, F)
	bb = Float64[extrema(@view V[:, 1])..., extrema(@view V[:, 2])..., extrema(@view V[:, 3])...]
	return GMTfv(verts = V, faces = [Matrix{Int}(F)], bbox = bb, proj4 = _isgeographic(C) ? _LONLAT : "")
end

"""
	isosurface!(fig::QtFigure, C::GMTgrid; level, color=:orange, opacity=1.0, name="",
	                samezscale=true)

Add to the window `fig` the surface where the 3-D cube `C` crosses the value `level` — an
iso-surface, as a mesh layer with its own Scene Objects row. `C` is a GMT cube (`ndims(C.z) == 3`)
whose layers sit at the heights `C.v`, which may be irregular. Give `C.v` in the same vertical
units as `fig`'s own grid.

`color` is the surface colour (a name or an (r,g,b)), `opacity` its opacity from 0 to 1.
`samezscale=true` draws it on the vertical scale of `fig`'s own grid, so it stands at its true depth
under the topography (see [`add!`](@ref)). Like every added layer it becomes the layer on display;
tick the others back on with [`setvisible!`](@ref). Returns `fig`.
"""
function isosurface!(fig::QtFigure, C::GMTgrid; level::Real, color=:orange, opacity::Real=1.0,
                         name::String="", samezscale::Bool=true)
	h = getfield(fig, :h)
	z, xc, yc, zc, nx, ny, nz = _iso_cube(C, "isosurface!")
	c  = _ovl_color(color, :points)
	rgb = UInt8[round(UInt8, 255 * c[1]), round(UInt8, 255 * c[2]), round(UInt8, 255 * c[3])]
	nm = isempty(name) ? "isosurf $(level)" : name
	ok = GC.@preserve z xc yc zc rgb ccall(_fn(:gmtvtk_add_isosurface_h), Cint,
		(Ptr{Cvoid}, Ptr{Cfloat}, Cint, Cint, Cint, Cint, Ptr{Cdouble}, Ptr{Cdouble}, Ptr{Cdouble},
		 Cdouble, Ptr{Cuchar}, Cdouble, Cint, Cstring),
		h, z, Cint(nx), Cint(ny), Cint(nz), _grid_layout_code(C), xc, yc, zc,
		Float64(level), rgb, Float64(opacity), Cint(_isgeographic(C)), nm)
	ok == -1 && error("isosurface!: the cube never crosses level=$level")
	ok == 0  && error("isosurface!: surface not added (window closed?)")
	# The scale BEFORE the adopt, which frames the camera on the layer as it is drawn (see add!).
	samezscale && ccall(_fn(:gmtvtk_grid_share_zscale_h), Cint, (Ptr{Cvoid}, Cstring, Cint), h, nm, Cint(1))
	# The layer's own frame is the cube's node box.
	_adopt_new_element(h, nm, GMT.mat2ds([xc[1] yc[1] zc[1]; xc[end] yc[end] zc[end]]))
	return fig
end
