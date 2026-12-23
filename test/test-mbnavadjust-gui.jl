# :gui scenario for Geophysics > MB-System > "MBnavadjust" (deps/src/mbnavadjust/: MB-System's own mbnavadjust-qt,
# its map libmbview's). Opens the REAL tool (its Julia side wired first, as the menu entry does), quits and opens
# again: the windows, the MBIO and MBaux glue (the forwarders of deps/src/mbview/mbevq_mbio.cpp) on one path.
#
# Needs MB-System's MBIO library (ENV["INTERACTIVEGMT_MBIO"], with mbaux beside it). Without it the item is
# skipped, visibly: CI has none. Opt in with INTERACTIVEGMT_TEST_GUI=1.

@testitem "mbnavadjust: MB-System's mbnavadjust-qt opens, quits and opens again" tags=[:gui] begin
	IG = InteractiveGMT
	mbio = get(ENV, "INTERACTIVEGMT_MBIO", "")
	if !isdefined(IG, :mbnavadjust) || !haskey(IG._LIB_FNS, :gmtvtk_mbnavadjust_open)
		@test_skip "the experimental navigation adjustment tool is not built into this library / package"
	elseif isempty(mbio) || !isfile(mbio)
		@test_skip "MB-System MBIO library (INTERACTIVEGMT_MBIO) not available"
	else
		function gone(t=10.0)
			t0 = time()
			while time() - t0 < t
				IG._mbnavadjust_state().open || return true
				sleep(0.05)
			end
			return false
		end
		try
			@test IG.mbnavadjust()
			for _ in 1:10; sleep(0.05); end
			s = IG._mbnavadjust_state()
			@test s.open && !s.project_open && !s.busy
			@test IG._mbnavadjust_close()
			@test gone()
			@test IG.mbnavadjust()
			for _ in 1:10; sleep(0.05); end
			@test IG._mbnavadjust_state().open
		finally
			IG._mbnavadjust_close()
			gone()
		end
	end
end
