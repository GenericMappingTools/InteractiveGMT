# :gui scenario for Tools > Notebook basic (deps/src/86_notebook_basic.cpp): a .jl file cut into `# %%`
# cells, each run through THE window's Julia console (ReplConsole) with `fig` bound to that window.
# Opens the REAL basic notebook window from a viewer window, runs cells as its ▶ / Shift+Enter / Run all
# do, reads what the console shows, and parks / restores / deletes it.
# Opt in with INTERACTIVEGMT_TEST_GUI=1 (or `Pkg.test(test_args=["gui"])`).

@testitem "notebook basic: cells run in the window's console, Shift+Enter moves on, it parks" tags=[:gui] begin
	IG = InteractiveGMT
	if !haskey(IG._LIB_FNS, :gmtvtk_notebook_basic_open_h)
		@test_skip "this library was built without the basic notebook"
	else
		pump() = for _ in 1:10; sleep(0.05); end
		nbdo(h, a, t = "") = begin
			buf = zeros(UInt8, 1 << 16)
			n = ccall(IG._fn(:gmtvtk_notebook_basic_test), Cint, (Ptr{Cvoid}, Cint, Cstring, Ptr{UInt8}, Cint),
			          h, a, t, buf, length(buf))
			(n, unsafe_string(pointer(buf)))
		end
		nbvar(s) = Base.invokelatest(getglobal, Main, s)   # cells define globals at runtime (newer world)
		parked(h) = ccall(IG._fn(:gmtvtk_notebook_basic_parked_test), Cint, (Ptr{Cvoid},), h)
		G = IG.GMT.mat2grid(Float32[i + j for j in 1:20, i in 1:20], x = collect(1.0:20.0), y = collect(1.0:20.0))
		fig = IG.viz(G; title = "notebook basic")
		pump()
		h = fig.h
		@test parked(h) == -1
		@test ccall(IG._fn(:gmtvtk_notebook_basic_open_h), Cint, (Ptr{Cvoid},), h) == 1
		pump()
		try
			@test parked(h) == 0
			# the STARTER TEMPLATE a new notebook shows runs clean, every cell (it once called a name
			# iGMT does not export)
			before = Set(keys(IG._FIGREG))
			@test occursin("# %%", nbdo(h, 4)[2])
			@test nbdo(h, 2)[1] == 1
			pump()
			con = nbdo(h, 3)[2]
			@test !occursin("Error", con)
			@test !occursin("ERROR", con)
			foreach(close, [IG._FIGREG[k] for k in keys(IG._FIGREG) if !(k in before)])   # its coast figure
			pump()
			src = join(["# header comment only",          # 1  the cell above the first marker
			            "# %%",                           # 2
			            "nb_a = 40",                      # 3
			            "# %%",                           # 4
			            "nb_b = nb_a + 2",                # 5
			            "nb_fig = fig",                   # 6
			            "# %%",                           # 7
			            "nb_c = 3nb_b"], "\n")            # 8
			@test nbdo(h, 0, src)[1] == 1
			@test nbdo(h, 4)[2] == src

			# ▶ on cell 1 (line 3): runs `nb_a = 40`, its value shows in the console
			@test nbdo(h, 1, "3")[1] == 1
			pump()
			@test nbvar(:nb_a) == 40
			@test occursin("nb_a = 40", nbdo(h, 3)[2])
			# the comment-only cell above the first marker has nothing to run
			@test nbdo(h, 1, "1")[1] == 0

			# a TEXT cell (`# %% [markdown]`): never run (▶ and Shift+Enter), Shift+Enter still moves on
			src_t = join(["# %% [markdown]", "# # Title", "# some **text**", "# %%", "nb_after_text = 9"], "\n")
			@test nbdo(h, 0, src_t)[1] == 1
			@test nbdo(h, 1, "2")[1] == 0                # ▶ on a text line
			@test nbdo(h, 7, "2")[1] == 5                # Shift+Enter: on to the code cell's first line
			pump()
			@test !Base.invokelatest(isdefined, Main, :nb_after_text)
			@test nbdo(h, 0, src)[1] == 1                # the text the rest of the test expects

			# Shift+Enter on line 5: runs the 2-line cell, cursor moves to the next cell's first line (8)
			@test nbdo(h, 7, "5")[1] == 8
			pump()
			@test nbvar(:nb_b) == 42
			@test nbvar(:nb_fig) === fig                 # `fig` = the window the notebook was opened from
			@test !Base.invokelatest(isdefined, Main, :nb_c)             # the next cell did NOT run

			# Run all: every cell, top to bottom
			Core.eval(Main, :(nb_a = 0))
			@test nbdo(h, 2)[1] == 1
			pump()
			@test nbvar(:nb_c) == 126
			@test occursin("126", nbdo(h, 3)[2])

			# an error shows in the console, the notebook stays usable
			@test nbdo(h, 0, "# %%\nnb_err_undefined_thing + 1\n# %%\nnb_d = 7")[1] == 1
			@test nbdo(h, 1, "2")[1] == 1
			pump()
			@test occursin("UndefVarError", nbdo(h, 3)[2])
			@test nbdo(h, 1, "4")[1] == 1
			pump()
			@test nbvar(:nb_d) == 7

			# Run all STOPS at the first failing cell: the cells after it do not run
			@test nbdo(h, 0, "# %%\nnb_e = 1\n# %%\nnb_err_undefined_thing + 1\n# %%\nnb_f = 2")[1] == 1
			@test nbdo(h, 2)[1] == 1
			pump()
			@test nbvar(:nb_e) == 1
			@test !Base.invokelatest(isdefined, Main, :nb_f)
			@test nbdo(h, 0, "# %%\nnb_d = 7")[1] == 1   # leave the editor holding nb_d for the park check

			# a classic GMT.jl figure (show=true) goes to the Figures pane, through GMT.SHOW_HOOK set for
			# THAT cell only: outside a cell the hook is back to what it was
			if isdefined(IG.GMT, :SHOW_HOOK)
				@test IG.GMT.SHOW_HOOK[] === nothing
				before = Set(keys(IG._FIGREG))
				@test nbdo(h, 0, "# %%\nnb_hook = GMT.SHOW_HOOK[]\nGMT.basemap(region=(0,10,0,10), proj=:linear, figsize=5, frame=:a, show=true)")[1] == 1
				@test nbdo(h, 1, "2")[1] == 1
				pump()
				@test nbvar(:nb_hook) === IG._nb_show_figure
				@test IG.GMT.SHOW_HOOK[] === nothing
				# the figure is shown in the notebook's Figures pane, not in a new iGMT window
				@test nbdo(h, 8)[1] == 1
				@test isempty([k for k in keys(IG._FIGREG) if !(k in before)])
			else
				@test_skip "this GMT.jl has no SHOW_HOOK"
			end
			@test nbdo(h, 0, "# %%\nnb_d = 7")[1] == 1

			# X parks it in Scene Objects; the menu brings back the SAME one, text intact
			nbdo(h, 5)
			pump()
			@test parked(h) == 1
			@test ccall(IG._fn(:gmtvtk_notebook_basic_open_h), Cint, (Ptr{Cvoid},), h) == 1
			pump()
			@test parked(h) == 0
			@test occursin("nb_d = 7", nbdo(h, 4)[2])
		finally
			nbdo(h, 6)                                # Delete: gone for good, row and all
			pump()
		end
		@test parked(h) == -1
	end
end
