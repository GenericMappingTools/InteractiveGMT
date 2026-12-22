# :gui scenario for Geophysics > GMTSAR > Sentinel-1 orbits (src/s1orbits.jl, deps/ui/remotes_s1orbits.ui):
# the menu entry, which exists only once the GMTSAR page of the Geophysics menu is shown, builds the
# dialog from its .ui, and the dialog asks Julia for its prefill.

@testitem "Sentinel-1 orbits: the GMTSAR menu entry builds its dialog" tags=[:gui, :s1orbits] setup=[RemoteSGui, GmtvtkTest] begin
	IG = InteractiveGMT
	_test_fn = GmtvtkTest._test_fn
	f = viz(IG.GMT.peaks())
	real = IG._RS_TOOLS["s1orbits"]
	asked = String[]
	IG._RS_TOOLS["s1orbits"] = (s, d, io) -> (push!(asked, get(d, "what", "")); true)
	try
		@test ccall(_test_fn(:gmtvtk_menu_trigger_test), Cint, (Ptr{Cvoid}, Cstring), f.h, "GMTSAR/Sentinel-1 orbits") == 2
		# Showing the GMTSAR page re-pops the Geophysics menu (`reopen`), and openRemoteSDialog waits for
		# a popup to be gone — ~1 s at most, then opens anyway. A user's click closes the popup; here
		# nothing does, so wait out that second instead of a fixed few pumps.
		t0 = time()
		while !("init" in asked) && time() - t0 < 4
			IG._pump_once()
			sleep(0.02)
		end
		@test "init" in asked                                   # built from remotes_s1orbits.ui and talking
		@test ccall(_test_fn(:gmtvtk_window_owned_test), Cint, (Cstring,), "RemoteSS1Orbits") == 1
	finally
		IG._RS_TOOLS["s1orbits"] = real
		ccall(IG._fn(:gmtvtk_close), Cvoid, (Ptr{Cvoid},), f.h)
	end
end

@testitem "Sentinel-1 orbits: init and refresh through the Remote sensing callback" tags=[:gui, :s1orbits] setup=[RemoteSGui] begin
	IG = InteractiveGMT
	h = RemoteSGui.open_empty("s1orbits")
	try
		ok, r = RemoteSGui.rs(h, ["tool=s1orbits", "what=init", "p_names="])
		@test ok == 1 && occursin("items:p_kind=Precise (POEORB), else restituted (RESORB)", r)
		dir = mktempdir()
		p = joinpath(dir, "S1A_IW_SLC__1SDV_20240302T182502_20240302T182529_052789_06637E_8C3B.zip")
		ok, r = RemoteSGui.rs(h, ["tool=s1orbits", "what=refresh", "p_names=$p", "p_outdir="])
		@test ok == 1 && occursin("set:p_outdir=$(dir)", r) && occursin("status=1 scene(s), S1A", r)
		ok, r = RemoteSGui.rs(h, ["tool=s1orbits", "what=download", "p_names=foo.zip", "p_kind_idx=0"])
		@test ok == 0 && occursin("No Sentinel-1 scene in the list", r)
		IG._take_tool_errors!()
	finally
		RemoteSGui.close_win(h)
	end
end
