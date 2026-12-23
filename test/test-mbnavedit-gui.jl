# :gui scenario for Geophysics > MB-System > "MBnavedit" (deps/src/mbnavedit/: MB-System's own mbnavedit-qt).
# Opens the REAL editor on a copy of MB-System's own test file, waits for its navigation read (a worker thread)
# to load every record, quits and opens again: the editor, the MBIO glue (the swath editor's run-time loader plus
# the forwarders of deps/src/mbview/mbevq_mbio.cpp) and the window on one path.
#
# Needs MB-System's MBIO library (ENV["INTERACTIVEGMT_MBIO"], or on the PATH, with mbaux beside it) and the test
# swath file (MB-System's test/utilities/testdata/mb57, or ENV["INTERACTIVEGMT_MBNAVEDIT_TESTFILE"]). Without
# either the item is skipped, visibly: CI has neither. Opt in with INTERACTIVEGMT_TEST_GUI=1.

@testitem "mbnavedit: MB-System's mbnavedit-qt loads a swath file's navigation, quits and opens again" tags=[:gui] begin
	IG = InteractiveGMT
	Libdl = Base.Libc.Libdl
	src = get(ENV, "INTERACTIVEGMT_MBNAVEDIT_TESTFILE",
	          raw"C:\progs_cygw\MB-System_take2\test\utilities\testdata\mb57\TN136HS.309.snipped.mb57")
	# the same places the tool looks, checked HERE first: with no library the tool would ask for one in a
	# modal dialog, and a test must never wait on a dialog
	mbio = get(ENV, "INTERACTIVEGMT_MBIO", "")
	isempty(mbio) && (mbio = Libdl.find_library(["mbio", "libmbio"]))
	if !isdefined(IG, :mbnavedit) || !haskey(IG._LIB_FNS, :gmtvtk_mbnavedit_open)
		@test_skip "the experimental navigation editor is not built into this library / package"
	elseif isempty(mbio) || !isfile(src)
		@test_skip "MB-System MBIO library or the mb57 test file not available"
	else
		# how many records the file really holds: MB-System's own mbinfo summary beside it says so
		inf  = src * ".inf"
		m    = isfile(inf) ? match(r"Number of Records:\s+(\d+)", read(inf, String)) : nothing
		nrec = m === nothing ? 0 : parse(Int, m[1])
		allread(n) = n >= 1 && (nrec == 0 || n == nrec)
		# the read runs in a thread: wait until it is done (a Quit while it runs is refused), never a fixed sleep
		function loaded(t=30.0)
			t0 = time()
			while time() - t0 < t
				s = IG._mbnavedit_state()
				s.file_open && s.nbuff > 0 && !s.busy && return s
				sleep(0.05)
			end
			return IG._mbnavedit_state()
		end
		function gone(t=10.0)
			t0 = time()
			while time() - t0 < t
				IG._mbnavedit_state().open || return true
				sleep(0.05)
			end
			return false
		end
		mktempdir() do d
			f = joinpath(d, basename(src))
			cp(src, f)
			try
				@test mbnavedit(f; browse=true)
				s = loaded()
				@test s.open && s.file_open
				@test allread(s.nbuff)
				@test IG._mbnavedit_close()
				@test gone()
				@test mbnavedit(f; browse=true)
				s = loaded()
				@test s.open && s.file_open && allread(s.nbuff)
			finally
				IG._mbnavedit_close()
				gone()
			end
		end
	end
end
