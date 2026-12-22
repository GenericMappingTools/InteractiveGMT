# :gui + :net scenario for the Tiles Tool's provider "Google Earth history" (src/gehistory.jl,
# TilesPicker in deps/src/70_window.cpp): the REAL picker, driven as a user does — provider box, an area,
# the date box Google's dates fill, a date picked, GO — over a small piece of Faro.

@testitem "gehistory: Tiles Tool, Google Earth history: dates under the view, a dated GO" tags=[:gui, :net] begin
	IG = InteractiveGMT
	if !haskey(IG._LIB_FNS, :gmtvtk_tiles_test)
		@test_skip "this library has no Tiles Tool test hook"
	else
		pump() = for _ in 1:10; sleep(0.05); end
		td(h, a, t = "") = begin
			buf = zeros(UInt8, 1 << 16)
			n = ccall(IG._fn(:gmtvtk_tiles_test), Cint, (Ptr{Cvoid}, Cint, Cstring, Ptr{UInt8}, Cint), h, a, t, buf, length(buf))
			(n, unsafe_string(pointer(buf)))
		end
		G = IG.GMT.mat2grid(Float32[i + j for j in 1:20, i in 1:20], x = collect(1.0:20.0), y = collect(1.0:20.0))
		fig = IG.viz(G; title = "tiles")
		pump()
		h = fig.h
		try
			@test td(h, 0)[1] == 1
			pump()
			@test td(h, 1, "Google Earth history")[1] == 1
			# the date box is filled at ONCE, at the picker's opening (world) zoom, where there is no
			# background: it once came only with the background, so a coarse view showed an empty box
			box0 = split(td(h, 3)[2], '\n')
			@test length(box0) >= 2 && box0[1] == "0|Latest"
			@test td(h, 2, "-7.935/-7.930/37.015/37.018")[1] == 1
			pump()
			box = split(td(h, 3)[2], '\n')
			@test box[1] == "0|Latest"
			k = findfirst(l -> occursin("2007-06-22", l), box)
			@test k !== nothing
			@test td(h, 4, string(k - 1))[1] == 1        # the 2007 date: the background follows
			pump()
			@test td(h, 5)[1] == 1                       # GO
			pump()
			log = td(h, 6)[2]
			@test occursin("mosaic ready", log)
			@test occursin("Imagery in this mosaic", log)
			@test occursin("2007-06-22", log)
			@test !occursin("ERROR", log)
			# another dated provider empties Google's dates: the box holds Esri's releases instead
			@test td(h, 1, "Esri Wayback")[1] == 1
			pump()
			box2 = split(td(h, 3)[2], '\n')
			@test !isempty(box2) && box2[1] != "0|Latest"
		finally
			close(fig)
			pump()
		end
	end
end

@testitem "gehistory: Tiles Tool, a picked Google Earth date survives every refresh of the date box" tags=[:gui] begin
	IG = InteractiveGMT
	if !haskey(IG._LIB_FNS, :gmtvtk_tiles_test)
		@test_skip "this library has no Tiles Tool test hook"
	else
		pump() = for _ in 1:10; sleep(0.05); end
		td(h, a, t = "") = begin
			buf = zeros(UInt8, 1 << 16)
			n = ccall(IG._fn(:gmtvtk_tiles_test), Cint, (Ptr{Cvoid}, Cint, Cstring, Ptr{UInt8}, Cint), h, a, t, buf, length(buf))
			(n, unsafe_string(pointer(buf)))
		end
		G = IG.GMT.mat2grid(Float32[i + j for j in 1:20, i in 1:20], x = collect(1.0:20.0), y = collect(1.0:20.0))
		fig = IG.viz(G; title = "tiles")
		pump()
		h = fig.h
		d2007 = IG._ge_pack(2007, 6, 22)
		try
			@test td(h, 0)[1] == 1
			pump()
			@test td(h, 1, "Google Earth history")[1] == 1
			@test td(h, 7, "0|Latest\n$(IG._ge_pack(2011, 4, 16))|2011-04-16\n$d2007|2007-06-22")[1] == 1
			@test td(h, 4, "2")[1] == 1
			@test td(h, 8)[1] == d2007
			# the view moved / Google refused: a list without 2007 — the pick stays, put back in its place
			@test td(h, 7, "0|Latest\n0|(no dates: Google refused, see Downloads info)")[1] == 1
			@test td(h, 8)[1] == d2007
			@test occursin("$d2007|2007-06-22  (not under this view)", td(h, 3)[2])
			@test td(h, 7, "0|Latest\n$(IG._ge_pack(2020, 1, 1))|2020-01-01\n$(IG._ge_pack(2005, 1, 1))|2005-01-01")[1] == 1
			@test td(h, 8)[1] == d2007
			@test split(td(h, 3)[2], '\n')[3] == "$d2007|2007-06-22  (not under this view)"   # newest first
			# the GO request carries it, never Latest
			@test td(h, 8)[1] != 0
		finally
			close(fig)
			pump()
		end
	end
end
