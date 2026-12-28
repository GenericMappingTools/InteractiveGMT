# A glTF's colour pictures are drawn on its mesh (vtkioGltfPicture, 87_vtkio.cpp), whichever door the
# file came in by: an empty window (promoted) or a window that already shows a grid (an added layer).
# Three flat strips side by side, together three times taller than wide: a red picture, a green picture laid 2 x 2 times, and no picture but a
# blue material. All three colours must be on screen: a lost picture is white, a wrong place is the
# neighbour's colour.

@testmodule GltfFixture begin
	import InteractiveGMT.GMT
	function make_gltf(dir, name; animated = false)
		for (f, c) in (("red.png", (220, 0, 0)), ("green.png", (0, 200, 0)))
			GMT.gmtwrite(joinpath(dir, f), GMT.mat2img(UInt8[c[k] for i in 1:16, j in 1:16, k in 1:3]))
		end
		pos = Float32[];  uv = Float32[]
		for q in 0:2, (x, z) in ((0, 0), (1, 0), (1, 1), (0, 1))
			append!(pos, (2q - 3 + 2x, 0, 18z - 9));  append!(uv, q == 1 ? (2x, 2z) : (x, z))
		end
		idx = UInt16[0, 2, 1, 0, 3, 2]
		open(joinpath(dir, "m.bin"), "w") do io;  write(io, pos, uv, idx, Float32[0, 1], Float32[0, 0, 0, 0, 2, 0]);  end
		acc = String[];  prim = String[]
		for q in 0:2
			push!(acc, """{"bufferView":0,"byteOffset":$(48q),"componentType":5126,"count":4,"type":"VEC3","min":[$(2q-3),0,-9],"max":[$(2q-1),0,9]}""")
			push!(acc, """{"bufferView":1,"byteOffset":$(32q),"componentType":5126,"count":4,"type":"VEC2"}""")
			push!(prim, """{"attributes":{"POSITION":$(2q),"TEXCOORD_0":$(2q+1)},"indices":6,"material":$q}""")
		end
		# the animation: the whole model rises 2 in one second
		anim = !animated ? "" : ""","animations":[{"name":"rise","samplers":[{"input":7,"output":8,"interpolation":"LINEAR"}],
			"channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]}]"""
		path = joinpath(dir, name)
		write(path, """{"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
			"meshes":[{"primitives":[$(join(prim, ','))]}],
			"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}},
			             {"pbrMetallicRoughness":{"baseColorTexture":{"index":1}}},
			             {"pbrMetallicRoughness":{"baseColorFactor":[0,0,0.8,1]}}],
			"textures":[{"source":0,"sampler":0},{"source":1,"sampler":0}],"samplers":[{"wrapS":10497,"wrapT":10497}],
			"images":[{"uri":"red.png"},{"uri":"green.png"}],
			"buffers":[{"uri":"m.bin","byteLength":284}],
			"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":144},{"buffer":0,"byteOffset":144,"byteLength":96},
			               {"buffer":0,"byteOffset":240,"byteLength":12},
			               {"buffer":0,"byteOffset":252,"byteLength":8},{"buffer":0,"byteOffset":260,"byteLength":24}],
			"accessors":[$(join(acc, ',')),{"bufferView":2,"componentType":5123,"count":6,"type":"SCALAR"},
			               {"bufferView":3,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]},
			               {"bufferView":4,"componentType":5126,"count":2,"type":"VEC3"}]$anim}""")
		return path
	end
end

@testitem "glTF: the mesh wears the file's own pictures" tags=[:gui, :mesh] setup=[GltfFixture] begin
	IG = InteractiveGMT
	include(joinpath(@__DIR__, "ve_helpers.jl"))
	using InteractiveGMT.GMT
	# How many sampled pixels are clearly red, green, blue, and the same in the picture's top and bottom 2%
	function rgb_count(fig, png)
		IG.save_png(fig, png)
		A = gmtread(png);  v = vec(A.image);  n = [0, 0, 0];  edge = 0
		for k in 1:3*7:length(v)-2
			c = Int.((v[k], v[k+1], v[k+2]));  m = argmax(c)
			c[m] > 60 && all(c[j] < 0.5 * c[m] for j in 1:3 if j != m) || continue
			n[m] += 1;  min(k, length(v) - k) < 0.02 * length(v) && (edge += 1)
		end
		return n, edge
	end
	mktempdir() do dir
		for (name, open_window) in (("empty.gltf", () -> iview()), ("grid.gltf", () -> iview(GMT.peaks())))
			f = open_window()
			try
				ve_pump();  IG._on_drop(f.h, GltfFixture.make_gltf(dir, name));  ve_pump()
				n, edge = rgb_count(f, joinpath(dir, name * ".png"))
				@test all(n .> 500)
				@test edge == 0                                     # the whole model is in the view
			finally
				ve_close(f.h)
			end
		end
	end
end

# The Play button of the status bar: there only while a model with an animation is on screen, a click
# plays (the mesh moves), another stops it where it is, and it goes when the model is hidden.
@testitem "glTF: the Play button plays the model's animation" tags=[:gui, :mesh] setup=[GmtvtkTest, GltfFixture] begin
	IG = InteractiveGMT
	include(joinpath(@__DIR__, "ve_helpers.jl"))
	function play(h, click = false)
		o = zeros(4)
		@test ccall(GmtvtkTest._test_fn(:gmtvtk_play_test), Cint, (Ptr{Cvoid}, Cint, Ptr{Cdouble}), h, click, o) == 1
		return (shown = o[1] == 1, playing = o[2] == 1, t = o[3], sum = o[4])
	end
	mktempdir() do dir
		f = iview()
		try
			ve_pump()
			@test !play(f.h).shown                                  # an empty window
			IG._on_drop(f.h, GltfFixture.make_gltf(dir, "still.gltf"));  ve_pump()
			@test !play(f.h).shown                                  # a model with no animation
		finally
			ve_close(f.h)
		end
		for (name, open_window) in (("a.gltf", () -> iview()), ("b.gltf", () -> iview(IG.GMT.peaks())))
			f = open_window()
			try
				path = GltfFixture.make_gltf(dir, name; animated = true)
				ve_pump();  IG._on_drop(f.h, name == "b.gltf" ? lowercasefirst(path) : path);  ve_pump()   # c:\ is C:\
				rest = play(f.h)
				@test rest.shown && !rest.playing && rest.t == 0
				play(f.h, true);  ve_pump(15)
				o = play(f.h, true)                                 # stopped
				@test 0 < o.t < 1
				@test isapprox(o.sum - rest.sum, 12 * 2 * o.t; atol = 1e-3)   # 12 vertices, up in z by 2t
				ve_pump(10)
				@test play(f.h) == o && !o.playing
				ccall(IG._fn(:gmtvtk_set_object_visible), Cint, (Ptr{Cvoid}, Cstring, Cint), f.h, name, 0);  ve_pump()
				@test !play(f.h).shown
			finally
				ve_close(f.h)
			end
		end
	end
end
