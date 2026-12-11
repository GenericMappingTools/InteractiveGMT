# :gui scenario for Tools > Notebook (deps/src/86_notebook.cpp): a Jupyter-style stack of cells, each
# code cell run through g_juliaEval (the console's door) with `fig` bound to the viewer window, its output
# (text, error, GMT.jl figures) kept UNDER it; text cells rendered; .ipynb (with outputs) and .jl files.
# Opens the REAL notebook window from a viewer window, runs cells as its ▶ / Shift+Enter / Run all do,
# reads each cell's output, saves / reopens, and parks / restores / deletes it.
# Opt in with INTERACTIVEGMT_TEST_GUI=1 (or `Pkg.test(test_args=["gui"])`).

@testitem "notebook: Jupyter cells with their own outputs, .ipynb/.jl files, it parks" tags=[:gui] begin
	IG = InteractiveGMT
	if !haskey(IG._LIB_FNS, :gmtvtk_notebook_open_h)
		@test_skip "this library was built without the notebook"
	else
		pump() = for _ in 1:10; sleep(0.05); end
		nbdo(h, a, t = "") = begin
			buf = zeros(UInt8, 1 << 16)
			n = ccall(IG._fn(:gmtvtk_notebook_test), Cint, (Ptr{Cvoid}, Cint, Cstring, Ptr{UInt8}, Cint),
			          h, a, t, buf, length(buf))
			(n, unsafe_string(pointer(buf)))
		end
		nbn(h, a, k) = nbdo(h, a, string(k))[1]
		nbout(h, k) = nbdo(h, 3, string(k))[2]
		nbvar(s) = Base.invokelatest(getglobal, Main, s)   # cells define globals at runtime (newer world)
		nbdef(s) = Base.invokelatest(isdefined, Main, s)
		parked(h) = ccall(IG._fn(:gmtvtk_notebook_parked_test), Cint, (Ptr{Cvoid},), h)
		hook = isdefined(IG.GMT, :SHOW_HOOK)
		G = IG.GMT.mat2grid(Float32[i + j for j in 1:20, i in 1:20], x = collect(1.0:20.0), y = collect(1.0:20.0))
		fig = IG.viz(G; title = "notebook")
		pump()
		h = fig.h
		dir = mktempdir()
		@test parked(h) == -1
		@test ccall(IG._fn(:gmtvtk_notebook_open_h), Cint, (Ptr{Cvoid},), h) == 1
		pump()
		try
			@test parked(h) == 0
			# the STARTER TEMPLATE: a rendered text cell + three code cells, all run clean
			before = Set(keys(IG._FIGREG))
			@test nbdo(h, 8)[1] == 4
			@test nbn(h, 16, 1) == 1                     # the text cell shows rendered
			@test nbdo(h, 2)[1] == 1
			pump()
			for k in 2:4
				@test nbn(h, 15, k) == 0                 # no cell failed
				@test nbn(h, 10, k) > 0                  # each has its In [n]
				@test !occursin("Error", nbout(h, k))
			end
			@test nbout(h, 2) == ""                      # `G = peaks();` -- a `;` shows no value
			if hook
				@test nbn(h, 9, 4) == 1                  # coast(...; show=true): its picture under its cell
				@test IG.GMT.SHOW_HOOK[] === nothing     # the hook lives for one cell only
			end
			foreach(close, [IG._FIGREG[k] for k in keys(IG._FIGREG) if !(k in before)])
			pump()

			# cells from a .jl: the text above the first marker is a cell of its own
			src = join(["# header comment only",
			            "# %%", "nbj_a = 40",
			            "# %%", "nbj_b = nbj_a + 2", "nbj_fig = fig",
			            "# %%", "nbj_c = 3nbj_b"], "\n")
			@test nbdo(h, 0, src)[1] == 1
			@test nbdo(h, 8)[1] == 4
			@test nbdo(h, 4)[2] == "# header comment only\n\n# %%\nnbj_a = 40\n\n# %%\nnbj_b = nbj_a + 2\nnbj_fig = fig\n\n# %%\nnbj_c = 3nbj_b\n"
			@test nbn(h, 1, 1) == 0                      # comments only: nothing to run
			@test nbn(h, 1, 2) == 1                      # ▶
			@test nbvar(:nbj_a) == 40
			@test occursin("40", nbout(h, 2))            # its value, under ITS cell
			n2 = nbn(h, 10, 2)
			@test n2 > 0
			# Shift+Enter in cell 3: runs it, the next cell is selected, and does NOT run
			@test nbn(h, 7, 3) == 4
			@test nbvar(:nbj_b) == 42
			@test nbvar(:nbj_fig) === fig                 # `fig` = the window the notebook was opened from
			@test !nbdef(:nbj_c)
			@test nbn(h, 10, 3) == n2 + 1                # Jupyter's counter
			@test nbn(h, 10, 4) == 0
			# Shift+Enter on the LAST cell runs it and adds a new cell after it
			@test nbn(h, 7, 4) == 5
			@test nbdo(h, 8)[1] == 5
			@test nbvar(:nbj_c) == 126
			@test occursin("126", nbout(h, 4))

			# a TEXT cell (`# %% [markdown]`): rendered, never run; Shift+Enter moves on; .jl round trip
			src_t = "# %% [markdown]\n# # Title\n# some **text**\n# %%\nnbj_after_text = 9"
			@test nbdo(h, 0, src_t)[1] == 1
			@test nbn(h, 16, 1) == 1
			@test nbn(h, 1, 1) == 0
			@test nbn(h, 7, 1) == 2
			@test !nbdef(:nbj_after_text)
			@test nbdo(h, 4)[2] == "# %% [markdown]\n# # Title\n# some **text**\n\n# %%\nnbj_after_text = 9\n"

			# what a cell prints AND its value, under it
			@test nbdo(h, 0, "# %%\nprintln(\"hello nb\")\n1 + 1")[1] == 1
			@test nbn(h, 1, 1) == 1
			@test occursin("hello nb", nbout(h, 1))
			@test occursin("2", nbout(h, 1))

			# an error shows under its cell; Run all STOPS there, the cell selected
			@test nbdo(h, 0, "# %%\nnbj_e = 1\n# %%\nnbj_err_undefined_thing + 1\n# %%\nnbj_f = 2")[1] == 1
			@test nbdo(h, 2)[1] == 1
			pump()
			@test nbvar(:nbj_e) == 1
			@test nbn(h, 15, 2) == 1
			@test occursin("UndefVarError", nbout(h, 2))
			@test !nbdef(:nbj_f)
			@test nbdo(h, 17)[1] == 2

			# .ipynb keeps code, text AND outputs (a figure among them); it opens back with them
			cmd = hook ? "GMT.basemap(region=(0,10,0,10), proj=:linear, figsize=5, frame=:a, show=true)" : "nothing"
			@test nbdo(h, 0, "# %% [markdown]\n# Map\n# %%\n$cmd\n# %%\nprintln(\"nb out x\")")[1] == 1
			before = Set(keys(IG._FIGREG))
			@test nbdo(h, 2)[1] == 1
			pump()
			hook && @test nbn(h, 9, 2) == 1                  # the figure is under its cell
			@test isempty(setdiff(Set(keys(IG._FIGREG)), before))   # a figure is NOT a window any more
			n3 = nbn(h, 10, 3)
			fipy = joinpath(dir, "nb test.ipynb")
			@test nbdo(h, 11, fipy)[1] == 1
			txt = read(fipy, String)
			@test occursin("\"nbformat\": 4", txt)
			@test occursin("\"language\": \"julia\"", txt)
			@test occursin("nb out x", txt)
			hook && @test occursin("image/png", txt)         # ...and is saved with it
			@test nbdo(h, 0, "# %%\n1")[1] == 1
			@test nbdo(h, 12, fipy)[1] == 1
			@test nbdo(h, 8)[1] == 3
			@test nbn(h, 16, 1) == 1
			hook && @test nbn(h, 9, 2) == 1                  # reopened with its picture
			@test occursin("nb out x", nbout(h, 3))
			@test nbn(h, 10, 3) == n3
			# ... and as .jl (no outputs): the file is the notebook's .jl text
			fjl = joinpath(dir, "nb test.jl")
			@test nbdo(h, 11, fjl)[1] == 1
			@test read(fjl, String) == nbdo(h, 4)[2]
			@test nbdo(h, 12, fjl)[1] == 1
			@test nbdo(h, 8)[1] == 3
			@test nbn(h, 9, 2) == 0

			# move / delete
			@test nbdo(h, 0, "# %%\nm1\n# %%\nm2\n# %%\nm3")[1] == 1
			@test nbn(h, 13, 1) == 1
			@test startswith(nbdo(h, 4)[2], "# %%\nm2\n\n# %%\nm1")
			@test nbn(h, 14, 3) == 1
			@test nbdo(h, 8)[1] == 2

			# X parks it in Scene Objects; the menu brings back the SAME one, cells intact
			@test nbdo(h, 0, "# %%\nnbj_d = 7")[1] == 1
			nbdo(h, 5)
			pump()
			@test parked(h) == 1
			@test ccall(IG._fn(:gmtvtk_notebook_open_h), Cint, (Ptr{Cvoid},), h) == 1
			pump()
			@test parked(h) == 0
			@test occursin("nbj_d = 7", nbdo(h, 4)[2])
		finally
			nbdo(h, 6)                                # Delete: gone for good, row and all
			pump()
			rm(dir; recursive = true, force = true)
		end
		@test parked(h) == -1
	end
end
