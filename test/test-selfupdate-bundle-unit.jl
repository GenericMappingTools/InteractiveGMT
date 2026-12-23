# Help > Check for Updates on an UNPACKED full bundle (no git checkout): src/selfupdate.jl,
# `_update_bundle!`. Such an install used to get nothing at all (update! errored on the missing .git),
# so students ran September code for months (2026-12-03). These pin what it does now, against GitHub:
# only the source files that differ from master are fetched, a user's own file is left alone, the
# dll-only zip is fetched only when the published one is newer, and the VTK/Qt runtime bundle is
# never fetched because of a source change.

@testitem "Check for Updates (bundle): only the source files that differ from master are fetched" tags=[:unit, :selfupdate] begin
	using InteractiveGMT
	const IG = InteractiveGMT
	repo = pkgdir(InteractiveGMT)
	root = mktempdir()
	# An unpacked bundle: the source tree's src/ data/ deps/ui plus the loose files it ships.
	for p in ("src", "data", joinpath("deps", "ui"))
		mkpath(dirname(joinpath(root, p)));  cp(joinpath(repo, p), joinpath(root, p))
	end
	for f in ("Project.toml", "iview_app.jl", joinpath("deps", "RUNTIME_VERSION"))
		mkpath(dirname(joinpath(root, f)));  cp(joinpath(repo, f), joinpath(root, f))
	end

	commit, list = IG._bundle_source_list()
	@test occursin(r"^[0-9a-f]{40}$", commit)
	paths = first.(list)
	@test "src/RemoteS/spectral_indices.jl" in paths && "deps/ui/remotes_indices.ui" in paths
	@test all(p -> any(d -> startswith(p, d), IG._BUNDLE_SOURCE_DIRS) || p in IG._BUNDLE_SOURCE_FILES, paths)

	pkg = Base.require(IG._PKG_ID)
	blob(f) = bytes2hex(Base.invokelatest(pkg.GitTools.blob_hash, f))
	stale(r) = sort([p for (p, s) in list if !(isfile(joinpath(r, p)) && blob(joinpath(r, p)) == s)])
	run_update(r) = mktemp() do path, io
		redirect_stdout(io) do
			IG._update_bundle_source!(r, "test")
		end
		flush(io)
		read(path, String)
	end

	run_update(root)                     # line endings / local edits: the copy now equals master
	@test isempty(stale(root))
	@test occursin("already up to date", run_update(root))

	# An old copy: a file with old content, a file missing, and a file of the user's own.
	write(joinpath(root, "src", "RemoteS", "spectral_indices.jl"), "# September code\n")
	rm(joinpath(root, "deps", "ui", "remotes_indices.ui"))
	write(joinpath(root, "data", "my_own_file.txt"), "mine\n")
	@test stale(root) == ["deps/ui/remotes_indices.ui", "src/RemoteS/spectral_indices.jl"]
	msg = run_update(root)
	@test occursin("downloading 2 changed file(s)", msg)
	@test isempty(stale(root))
	@test read(joinpath(root, "data", "my_own_file.txt"), String) == "mine\n"
	@test !any(f -> occursin(".new-", f), [f for (_, _, fs) in walkdir(root) for f in fs])
	rm(root; recursive=true, force=true)
end

@testitem "Check for Updates (bundle): the dll zip only when newer, never the VTK/Qt runtime" tags=[:unit, :selfupdate] begin
	using InteractiveGMT
	const IG = InteractiveGMT
	if Sys.iswindows()
		# Unauthenticated GitHub API = 60 calls/h: spent, the release can't be asked and the zip is re-fetched.
		isempty(get(ENV, "GITHUB_TOKEN", "")) && Sys.which("gh") !== nothing &&
			(t = try readchomp(`gh auth token`) catch; "" end; isempty(t) || (ENV["GITHUB_TOKEN"] = t))
		root = mktempdir()
		bdir = joinpath(root, "deps", "build")
		mkpath(bdir)
		cp(joinpath(pkgdir(InteractiveGMT), "deps", "RUNTIME_VERSION"), joinpath(root, "deps", "RUNTIME_VERSION"))
		pin = IG._read_pin(joinpath(root, "deps", "RUNTIME_VERSION"))
		capture(f) = mktemp() do path, io
			redirect_stdout(f, io);  flush(io);  read(path, String)
		end

		# The extraction layout: the dll zip lands in deps/build, with its module manifest.
		IG._bundle_fetch!(root, "dll-latest", IG._BUNDLE_LIB_ASSET, "t0")
		@test isfile(joinpath(bdir, "gmtvtk.dll"))
		@test isfile(joinpath(bdir, IG._BUNDLE_REQUIRES))
		# Stand-ins for the runtime an unpacked bundle already carries (the module check is by name).
		for n in readlines(joinpath(bdir, IG._BUNDLE_REQUIRES))
			n = strip(n);  (isempty(n) || startswith(n, "#")) && continue
			isfile(joinpath(bdir, n)) || touch(joinpath(bdir, n))
		end
		@test isempty(IG._bundle_missing_modules(bdir))

		# No signature yet: the dll zip is fetched (over the existing gmtvtk.dll), never the runtime.
		msg = capture(() -> IG._update_bundle_binaries!(root, "t1", pin))
		@test occursin(IG._BUNDLE_LIB_ASSET, msg)
		@test !occursin(IG._BUNDLE_FULL_ASSET, msg)
		sig = IG._asset_updated_at("dll-latest", IG._BUNDLE_LIB_ASSET)
		@test sig !== nothing && IG._read_pin(joinpath(bdir, ".dll_release_sig")) == sig
		@test IG._read_pin(joinpath(bdir, ".full_runtime_installed")) == pin

		# Same published dll: nothing is downloaded, the file is not touched.
		t = mtime(joinpath(bdir, "gmtvtk.dll"))
		msg = capture(() -> IG._update_bundle_binaries!(root, "t2", pin))
		@test occursin("already up to date", msg)
		@test !occursin("downloading", msg)
		@test mtime(joinpath(bdir, "gmtvtk.dll")) == t
		rm(root; recursive=true, force=true)
	else
		@test IG._BUNDLE_LIB_ASSET != IG._BUNDLE_FULL_ASSET
	end
end
