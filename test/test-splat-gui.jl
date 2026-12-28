# .splat (3-D Gaussian splats): the blobs are drawn in their own colours, the right way up, and the near
# ones hide the far ones from whichever side they are seen.
@testitem "splat: blobs in their colours, near over far" tags=[:gui, :mesh] begin
	IG = InteractiveGMT
	include(joinpath(@__DIR__, "ve_helpers.jl"))
	using InteractiveGMT.GMT
	# A red wall and a blue one behind each other (x, y DOWN, z), and a green strip on top of both
	function make_splat(path)
		open(path, "w") do io
			blob(x, y, z, c) = write(io, Float32[x, y, z, 0.06, 0.06, 0.06], UInt8[c..., 255], UInt8[255, 128, 128, 128])
			for (z, c) in ((-1, (255, 0, 0)), (1, (0, 0, 255))), x in -1:0.1:1, y in -1:0.1:1
				blob(x, y, z, y < -0.7 ? (0, 255, 0) : c)
			end
		end
		return path
	end
	# sampled pixels clearly red, green, blue, and the mean row of the green ones (0 = top)
	function look(fig, png)
		IG.save_png(fig, png)
		I = gmtread(png, layout = "TRBa");  A = I.image;  n = [0, 0, 0];  rows = Int[]
		nx, ny = size(A, 1), size(A, 2)
		for j in 1:5:ny, i in 1:5:nx
			c = Int.((A[i, j, 1], A[i, j, 2], A[i, j, 3]));  m = argmax(c)
			c[m] > 90 && all(c[k] < 0.5 * c[m] for k in 1:3 if k != m) || continue
			n[m] += 1;  m == 2 && push!(rows, j)
		end
		return n, isempty(rows) ? 1.0 : sum(rows) / length(rows) / ny
	end
	mktempdir() do dir
		for (name, open_window) in (("a.splat", () -> iview()), ("b.splat", () -> iview(GMT.peaks())))
			f = open_window()
			try
				ve_pump();  IG._on_drop(f.h, make_splat(joinpath(dir, name)));  ve_pump()
				seen = Int[]
				for az in (0.0, 180.0)
					ccall(IG._fn(:gmtvtk_set_view_azel_h), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble, Cdouble, Cdouble),
					      f.h, az, 5.0, 4.0, 0.0, 0, 0.0, 0.0, 0.0);  ve_pump()
					n, top = look(f, joinpath(dir, "$name$az.png"))
					@test n[2] > 20 && top < 0.5                        # y down in the file: the strip is on top
					@test max(n[1], n[3]) > 20 * max(1, min(n[1], n[3]))   # one wall hides the other
					push!(seen, argmax((n[1], n[3])))
				end
				@test seen[1] != seen[2]                                # ...the other one from behind
			finally
				ve_close(f.h)
			end
		end
		bad = joinpath(dir, "bad.splat");  write(bad, zeros(UInt8, 33))
		f = iview()
		try
			ve_pump()
			@test !IG._open_vtk_into(f.h, bad, "bad", true)
			@test any(e -> occursin("32 bytes per blob", e), IG._take_tool_errors!())    # the refusal, claimed
		finally
			ve_close(f.h)
		end
	end
end

# .spz packs the same blobs: every version of it must draw what the .splat of the same scene draws. The blobs
# are long and turned, off centre and in several colours, so a wrong axis, turn, size or colour shows.
@testitem "splat: .spz draws what the same .splat draws" tags=[:gui, :mesh] begin
	IG = InteractiveGMT
	include(joinpath(@__DIR__, "ve_helpers.jl"))
	using InteractiveGMT.GMT
	turns = [Float64[cosd(a / 2), (sind(a / 2) .* v)...] for (a, v) in ((50, (0, 0, 1)), (200, (0.6, 0, 0.8)), (130, (0, 1, 0)), (90, (1, 0, 0)))]
	# x, y DOWN, z; three size codes; three colour codes; quaternion w,x,y,z
	blobs = [(Float64[0.3i, 0.2j - 0.1i, 0.25k + 0.05j], (120, 72, 80), (50 + 40i, 200 - 45j, 60 + 60k), turns[1 + (i + 2j + 3k) % 4])
	         for i in 0:3 for j in 0:3 for k in 0:2]
	function write_splat(path)
		open(path, "w") do io
			for (p, s, c, q) in blobs
				rgb = [round(UInt8, 255clamp(0.5 + 0.28209479177387814 / 0.15 * (v / 255 - 0.5), 0, 1)) for v in c]
				write(io, Float32.(p), Float32[exp(v / 16 - 10) for v in s], rgb, 0xff, [round(UInt8, clamp(128 + 128v, 0, 255)) for v in q])
			end
		end
	end
	i24(v) = reinterpret(UInt8, [htol(round(Int32, 4096v))])[1:3]
	function pack_turn(q, ver)                       # q = w,x,y,z in the y UP axes of a .spz
		v = [q[2], q[3], q[4], q[1]]
		if ver == 2
			v .*= v[4] < 0 ? -1 : 1
			return [round(UInt8, clamp(127.5v[k] + 127.5, 0, 255)) for k in 1:3]
		end
		m = argmax(abs.(v));  v .*= sign(v[m]);  bits = UInt32(m - 1)
		for k in 1:4
			k == m && continue
			bits = bits << 10 | UInt32(v[k] < 0) << 9 | round(UInt32, 511 * min(1, abs(v[k]) * sqrt(2)))
		end
		return collect(reinterpret(UInt8, [htol(bits)]))
	end
	function crc32(d)
		c = 0xffffffff
		for b in d
			c ⊻= b
			for _ in 1:8;  c = c & 1 == 1 ? c >> 1 ⊻ 0xedb88320 : c >> 1;  end
		end
		return ~c
	end
	le(x) = collect(reinterpret(UInt8, [htol(x)]))
	# gzip and zstd frames that store the bytes as they are
	gzip(d) = UInt8[0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0xff, 1, le(UInt16(length(d)))..., le(~UInt16(length(d)))..., d..., le(crc32(d))..., le(UInt32(length(d)))...]
	zstd(d) = UInt8[0x28, 0xb5, 0x2f, 0xfd, 0xa0, le(UInt32(length(d)))..., le(UInt32(length(d) << 3 | 1))[1:3]..., d...]
	function write_spz(path, ver)
		parts = [UInt8[], UInt8[], UInt8[], UInt8[], UInt8[], UInt8[]]
		for (p, s, c, q) in blobs
			foreach(v -> append!(parts[1], i24(v)), (p[1], -p[2], -p[3]))
			push!(parts[2], 0xff);  append!(parts[3], c);  append!(parts[4], s)
			append!(parts[5], pack_turn([q[1], q[2], -q[3], -q[4]], ver))
			append!(parts[6], fill(0x80, 9))              # colour by viewing angle, degree 1: there, and skipped
		end
		head = UInt8[codeunits("NGSP")..., le(UInt32(ver))..., le(UInt32(length(blobs)))..., 1, 12, 0]
		ver < 4 && return write(path, gzip(UInt8[head; 0; reduce(vcat, parts)]))
		frames = zstd.(parts)
		toc = reduce(vcat, [le(UInt64(length(z))); le(UInt64(length(p)))] for (z, p) in zip(frames, parts))
		return write(path, UInt8[head; 6; le(UInt32(32)); zeros(UInt8, 12); toc; reduce(vcat, frames)])
	end
	mktempdir() do dir
		function shots(path)
			f = iview()
			try
				ve_pump();  IG._on_drop(f.h, path);  ve_pump()
				return map((20.0, 250.0)) do az
					ccall(IG._fn(:gmtvtk_set_view_azel_h), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble, Cdouble, Cdouble),
					      f.h, az, 25.0, 3.0, 0.0, 1, 0.5, 0.3, -0.2);  ve_pump()
					png = joinpath(dir, "$(basename(path))$az.png");  IG.save_png(f, png)
					return Int.(gmtread(png, layout = "TRBa").image[:, :, 1:3])
				end
			finally
				ve_close(f.h)
			end
		end
		mean_diff(A, B) = sum(abs, A .- B) / length(A)
		ref = joinpath(dir, "ref.splat");  write_splat(ref);  want = shots(ref)
		@test mean_diff(want[1], want[2]) > 3             # there is something to compare
		for ver in 2:4
			path = joinpath(dir, "v$ver.spz");  write_spz(path, ver);  got = shots(path)
			for k in 1:2;  @test mean_diff(got[k], want[k]) < 0.5;  end
		end
		whole = read(joinpath(dir, "v3.spz"))
		for (name, bytes, why) in (("cut.spz", whole[1:length(whole) ÷ 3], "ends too soon"), ("no.spz", zeros(UInt8, 64), "not a .spz file"))
			bad = joinpath(dir, name);  write(bad, bytes)
			f = iview()
			try
				ve_pump()
				@test !IG._open_vtk_into(f.h, bad, "bad", true)
				@test any(e -> occursin(why, e), IG._take_tool_errors!())       # the refusal, claimed
			finally
				ve_close(f.h)
			end
		end
	end
end

# The far-to-near order is made on the graphics card where it can (OpenGL 4.3), else on the processor. Both
# must give the same picture; INTERACTIVEGMT_SPLAT_CPU=1 forces the processor. Without the check of who sorted,
# a machine where the card never does would compare the processor with itself.
@testitem "splat: card and processor sort alike" tags=[:gui, :mesh] setup=[GmtvtkTest] begin
	IG = InteractiveGMT
	include(joinpath(@__DIR__, "ve_helpers.jl"))
	using InteractiveGMT.GMT
	# the C runtime's own copy of the environment, which is the one the viewer reads
	on_cpu(yes) = Sys.iswindows() ? ccall((:_putenv_s, "ucrtbase"), Cint, (Cstring, Cstring), "INTERACTIVEGMT_SPLAT_CPU", yes ? "1" : "") :
	              yes ? (ENV["INTERACTIVEGMT_SPLAT_CPU"] = "1") : delete!(ENV, "INTERACTIVEGMT_SPLAT_CPU")     # Unix: ENV is that copy
	mktempdir() do dir
		path = joinpath(dir, "cloud.splat");  r = UInt32(7)
		rnd() = (r = r * 0x0019660d + 0x3c6ef35f;  Float32((r >> 8) / 2^24))
		open(path, "w") do io                              # more blobs than one run or one block of counts holds
			for _ in 1:30_000
				write(io, Float32[2rnd() - 1, 2rnd() - 1, 2rnd() - 1, 0.05, 0.05, 0.05], UInt8[floor(255rnd()), floor(255rnd()), floor(255rnd()), 120], UInt8[255, 128, 128, 128])
			end
		end
		f = iview()
		try
			ve_pump();  IG._on_drop(f.h, path);  ve_pump()
			function shot(az, name)
				ccall(IG._fn(:gmtvtk_set_view_azel_h), Cint, (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble, Cint, Cdouble, Cdouble, Cdouble),
				      f.h, az, 20.0, 4.0, 0.0, 1, 0.0, 0.0, 0.0);  ve_pump()
				png = joinpath(dir, name);  IG.save_png(f, png)
				return Int.(gmtread(png, layout = "TRBa").image[:, :, 1:3])
			end
			function sorter()                              # 1 = the card, 2 = the processor; and the OpenGL version, 43 = 4.3
				o = zeros(Cint, 2)
				@test ccall(GmtvtkTest._test_fn(:gmtvtk_splat_sort_test), Cint, (Ptr{Cvoid}, Ptr{Cint}), f.h, o) == 1
				return o
			end
			card = [shot(az, "g$az.png") for az in (0.0, 100.0, 215.0)]
			who, gl = sorter()
			@info "Gaussian splats: OpenGL $(gl / 10), sorted on the $(who == 1 ? "card" : "processor")"
			@test who == (gl >= 43 ? 1 : 2)
			on_cpu(true)
			cpu = try  [shot(az, "c$az.png") for az in (0.0, 100.0, 215.0)]  finally  on_cpu(false)  end
			@test sorter()[1] == 2
			mean_diff(A, B) = sum(abs, A .- B) / length(A)
			@test mean_diff(card[1], card[2]) > 3
			for k in 1:3;  @test mean_diff(card[k], cpu[k]) < 0.5;  end
		finally
			ve_close(f.h)
		end
	end
end
