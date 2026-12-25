# SphModel Earth models (src/sphglltools.jl, src/sphglltools/sphmodel.jl), with small models whose values are known:
# v = 5 + sin(lat). The code was also checked against the C library of the sphglltools repository with a real model.

@testmodule SphModelUnit begin
	function model(dir; prm="vs", mean=true, crust=nothing)
		foreach(d -> mkpath(joinpath(dir, d)), ("mantle", "1D_mean", "crust"))
		a00, a01 = 5 * sqrt(4pi), sqrt(4pi / 3)
		for (z, r1, r2) in ((2, 0.9356458, 0.9874431), (3, 0.8979751, 0.9356458), (4, 0.5462085, 0.8979751))
			write(joinpath(dir, "mantle", "knots_Z$z.dat"), "#header\n2\n1\n$r1\n$r2\n")
			open(joinpath(dir, "mantle", "mns_Z$(z)_$prm.dat"), "w") do io
				println(io, "#coefficients  Nmax = 1  NS = 2")
				for s in 0:1, (n, m, a) in ((0, 0, a00), (1, 0, a01), (1, 1, 0.0))
					println(io, " (A^$(m)_$n)_$s = $a\n (B^$(m)_$n)_$s = 0.0")
				end
			end
		end
		mean && write(joinpath(dir, "1D_mean", "$prm.dat"), "#ndep: 2\n#header\n-5 5 5\n2891 5 5\n")
		crust === nothing || write(joinpath(dir, "crust", "$prm.bin"), crust)
		return dir
	end
end

@testitem "sphglltools: evaluation and iview recipes" tags=[:unit, :fast] setup=[SphModelUnit] begin
	IG, S = InteractiveGMT, InteractiveGMT.SphGLLTools
	mktempdir() do tmp
		dir = SphModelUnit.model(joinpath(tmp, "modèle"))
		m = SphModel(dir, "vs")
		@test m.info.has_mean && !m.info.has_crust && m.info.zone_nmax == (1, 1, 1)
		g = depthslice(m, 300; inc=30)
		@test g.z ≈ [5 + sind(lat) for lat in g.lat, _ in g.lon]
		G = iview_recipe(g)
		@test G isa IG.GMTgrid && size(G.z) == (7, 13) && G.geog != 0
		@test G.z[end, 1] ≈ 6 && G.range[1:4] == [-180, 180, -90, 90]		# North is the last row

		C = iview_recipe(depthcube(m, [100, 500, 2000]; inc=30, pert=true))
		@test size(C.z) == (7, 13, 3) && C.v == [100, 500, 2000] && C.v_unit == "km"
		@test C.z[end, 1, 2] ≈ 100 * log(6 / 5)

		s = iview_recipe(section(m, (0, 0), (0, 90), 100:100:2800; inc=10))
		@test size(s.z) == (28, 10) && s.range[1:4] ≈ [0, 6371pi/2, -2800, -100]	# km, km
		@test s.z[1, end] ≈ 6 && s.z[1, 1] ≈ 5

		# Every way in gives the same values, also with more places than a block of a thread
		c = depthcube(m, -180:5:180, -90:5:90, [150, 700]; nmax=1)
		@test S.columns(m, fill(20, 37), -90:5:90, [150, 700]) ≈ permutedims(c.z[:, 41, :])
		@test S.points(m, [20, 380], [-35, -35], [150, 700]) ≈ c.z[12, 41, :]
		@test S.profile(m, 20, -35, [150, 700]) ≈ c.z[12, 41, :]
		@test depthslice(m, 300; inc=30, nmax=0).z ≈ fill(5, 7, 13)
		@test all(isnan, S.points(m, zeros(4), zeros(4), [10, 3000, -10, NaN]))		# No crust, core, sky
		@test S.meanmodel(m, [300]).geometric ≈ [5]
		@test S.powerspectrum(m, 2, [300]) ≈ [100pi; 4pi / 9; 0;;]
		vol = sum(diff([0.5462085, 0.8979751] .^ 3)) + sum(diff([0.8979751, 0.9356458] .^ 3)) + sum(diff([0.9356458, 0.9874431] .^ 3))
		@test S.powerspectrum(m, 1) ≈ [100pi, 4pi / 9] .* vol ./ 3

		@test_throws "mns_Z2_vp.dat" SphModel(dir, "vp")
		@test_throws "invalid" SphModel(dir, "../vs")
		@test_throws "invalid" S.points(m, [0], [91], [100])
		@test_throws "invalid" S.greatcircle((0, 0), (180, 0), 5)
		@test_throws DimensionMismatch S.points(m, [0, 1], [0], [100])
		for f in ("mns_Z3_vs.dat", "knots_Z4.dat")								# Truncated files
			bad = SphModelUnit.model(joinpath(tmp, "bad" * f[1:4]))
			p = joinpath(bad, "mantle", f)
			write(p, read(p)[1:end-20])
			@test_throws f SphModel(bad, "vs")
		end
		close(m)
		@test !isopen(m)
		@test_throws "closed" S.points(m, [0], [0], [100])
	end
end

@testitem "sphglltools: blocks of the crust" tags=[:unit, :fast] setup=[SphModelUnit] begin
	S = InteractiveGMT.SphGLLTools
	B = Float32[1 + 0.01k + 0.1j + 0.02i for k in 0:85, j in 0:4, i in 0:8]		# radius, colatitude, longitude
	B[end-1:end, :, :] .= 0														# Air on top
	mktempdir() do tmp
		v = map((false, true)) do swap											# Both byte orders
			io, f = IOBuffer(), swap ? bswap : identity
			write(io, xor(ENDIAN_BOM == 0x04030201, swap) ? '<' : '>', f.(UInt32.(reverse(size(B))))..., f.(B))
			bytes = take!(io)
			dir = SphModelUnit.model(joinpath(tmp, "c$swap"); mean=false, crust=bytes)
			m = SphModel(dir, "vs")
			@test m.info.has_crust && !m.info.has_mean
			@test_throws "mean model" S.points(m, [0], [0], [10]; pert=true)
			write(joinpath(dir, "crust", "vs.bin"), bytes[1:end-4])
			@test_throws "vs.bin" SphModel(dir, "vs")
			# the archives of the models, read without unpacking them to the disk
			z = S.Pkg.PlatformEngines.exe7z()
			bin, tar, arc = (joinpath(dir, "crust", "vs" * e) for e in (".bin", ".tar", swap ? ".xz" : ".tar.xz"))
			write(bin, bytes)
			run(pipeline(`$z a -ttar $tar $bin`; stdout=devnull));  run(pipeline(`$z a -txz $arc $tar`; stdout=devnull))
			rm(bin);  rm(tar)
			@test SphModel(dir, "vs").crust == m.crust
			@test readdir(joinpath(dir, "crust")) == [basename(arc)]
			good = read(arc)
			write(arc, good[1:end÷2]);          @test_throws basename(arc) SphModel(dir, "vs")
			write(arc, "this is no archive");   @test_throws basename(arc) SphModel(dir, "vs")
			S.points(m, [0, -180, 180, 45, 45], [0, 90, -90, 45, 45], [80, 80, 80, 80, -5])
		end
		@test v[1][1:4] ≈ [1 + 0.2 + 0.08, 1, 1 + 0.4 + 0.16, 1 + 0.1 + 0.1] rtol=1e-5
		@test isnan(v[1][5]) && isequal(v[1], v[2])
	end
end

@testitem "sphglltools: red is slow for every seismic velocity" tags=[:unit, :fast] begin
	slow = InteractiveGMT._volume_slow_red
	@test all(v -> slow("%", v), ("dvs", "dvp", "dvsv", "dvsh", "dvpv", "dvph", "dlnvs"))		# GLAD-M25 has vsv, vsh, vpv and vph
	@test !any(v -> slow("%", v), ("drho", "deta")) && !slow("g/cm3", "rho")
	# maps, stacks and sections wear the same colours as the volumes: turbo run the other way
	IG, S = InteractiveGMT, InteractiveGMT.SphGLLTools
	z = [1.0 2 3; 4 5 6]
	for (name, cmap) in (("dvsv", :turbo_r), ("vp", :turbo_r), ("drho", :turbo))
		G = IG.iview_recipe(S.ModelGrid{2}(z, [0.0, 1, 2], [0.0, 1], [100.0], name))
		@test IG._default_cmap(G) == cmap
		@test IG.GMT.grdimage(G; img_out=true) isa IG.GMT.GMTimage		# GMT.jl reads the grid's palette too
		C = IG.iview_recipe(S.ModelGrid{3}(cat(z, z; dims=3), [0.0, 1, 2], [0.0, 1], [100.0, 200], name))
		@test IG._default_cmap(IG._cube_layer_view(C, 2)) == cmap
	end
	cz, c, n = IG._cpt_nodes_range(-3.0, 5.0, :turbo_r)
	_, t, nt = IG._cpt_nodes_range(-3.0, 5.0, :turbo)
	@test n == nt == 256 && cz[1] == -3 && cz[end] ≈ 5
	@test maximum(abs, reshape(c, 3, n) .- reshape(t, 3, n)[:, end:-1:1]) < 0.04		# one step of the 256: the last node repeats its colour
end

@testitem "sphglltools: harmonics of high degree" tags=[:unit, :fast] begin
	S = InteractiveGMT.SphGLLTools
	N, lat = 200, [-90.0, -45.3, -0.1, 0.0, 12.0, 60.0, 89.9]
	P = S._legendre!(zeros(length(lat), S._ncoef(N)), lat, N)
	for n in (0, 1, 2, 86, 120, N)												# Addition theorem
		@test vec(sum(abs2, P[:, S._n2i(n, 0):S._n2i(n, n)]; dims=2)) ≈ fill((2n + 1) / 4pi, length(lat))
	end
	x, s = sind.(lat), cosd.(lat)											# Real harmonics: sqrt(2) times the complex ones for m > 0
	@test P[:, S._n2i(2, 0)] ≈ sqrt(5 / 16pi) .* (3 .* x .^ 2 .- 1)
	@test P[:, S._n2i(2, 1)] ≈ -sqrt(15 / 4pi) .* x .* s
	@test P[:, S._n2i(2, 2)] ≈ sqrt(15 / 16pi) .* s .^ 2
end
