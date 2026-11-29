# Unit tests for savefile.jl writers that need no window.

# An image saved in a VTK format is the image ITSELF at full resolution, on its own pixel centres —
# never the viewer's screen texture (capped at kImageTexMax = 4096 px, 10_geometry.cpp, without
# georeference). 5000 px wide is over that cap, so a texture-sourced save would come out smaller.
@testitem "save: an image in VTK format is written at full resolution, georeferenced" tags=[:unit, :fast] begin
	IG = InteractiveGMT; GMT = IG.GMT
	if get(IG._LIB_FNS, :gmtvtk_write_vtk_image, C_NULL) == C_NULL
		@test_skip "viewer library not built"
	else
		nx, ny = 5000, 300
		A = zeros(UInt8, ny, nx, 3)
		A[:, 1:nx÷2, 1] .= 0xff;  A[:, nx÷2+1:end, 3] .= 0xff
		A[ny - 29:end, :, :] .= 0xff                        # white strip on the SOUTH 30 rows
		Img = GMT.mat2img(A; x = [0.0, 50.0], y = [0.0, 3.0])
		d = mktempdir()
		p = IG._save_image_vtk(Img, "vtk_legacy", joinpath(d, "rgb.vtk"))
		raw = read(p);  s = String(copy(raw[1:min(end, 1000)]))
		@test occursin("DIMENSIONS 5000 300 1", s)
		@test occursin("SPACING 0.01 0.01 1", s) && occursin("ORIGIN 0.005 0.005 0", s)
		off = last(findfirst("COLOR_SCALARS image 3\n", s))
		px(ix, iy) = Int.(raw[off + 3 * ((iy - 1) * nx + (ix - 1)) .+ (1:3)])   # iy from the south
		@test px(1, 1) == [255, 255, 255]                     # south strip
		@test px(2500, 100) == [255, 0, 0] && px(2501, 100) == [0, 0, 255]   # the edge, to the pixel
		@test px(10, 30) == [255, 255, 255] && px(10, 31) == [255, 0, 0]

		# a Bool mask: one byte per pixel, 0/1
		M = falses(ny, nx);  M[:, 1:100] .= true
		Mi = GMT.mat2img(collect(M); x = [0.0, 50.0], y = [0.0, 3.0])
		q = IG._save_image_vtk(Mi, "vtk_legacy", joinpath(d, "mask.vtk"))
		rq = read(q);  sq = String(copy(rq[1:min(end, 1000)]))
		k = findfirst(r"(COLOR_)?SCALARS image[^\n]*\n(LOOKUP_TABLE default\n)?", sq)
		@test k !== nothing && occursin("DIMENSIONS 5000 300 1", sq)
		o = last(k)
		@test filesize(q) - o - 1 == nx * ny                  # one byte per pixel (+ the writer's closing '\n')
		@test rq[o + 100] != rq[o + 101]                      # x = 100 | 101: true | false

		v = IG._save_image_vtk(Img, "vtk_vti", joinpath(d, "rgb.vti"))
		hv = String(read(v, 2000))
		@test occursin("WholeExtent=\"0 4999 0 299 0 0\"", hv) && occursin("Spacing=\"0.01 0.01 1\"", hv)
	end
end
