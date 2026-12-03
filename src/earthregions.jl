# earthregions.jl — Tools > "Earth regions": pick a named geographic region out of GMT.jl's own
# collections and either bring its topography/imagery into the window or just learn where it is.
#
# The C++ dialog is EarthRegionsDialog (70_window.cpp, loads deps/ui/earthregions_dialog.ui).
#
# EVERYTHING about what a region IS comes from `GMT.earthregions` (GMT.jl, src/pscoast.jl): the
# collection tables, which codes exist, the rounded-versus-exact boundaries, the dataset/resolution
# rules. None of that is restated here — this file only chooses which of the function's three
# outcomes to ask for and puts the answer where this window can show it:
#
#   list    `earthregions(<collection>)` PRINTS its table. There is no dataset to return (the
#           function's own answer is the printout), so the printout is captured and written to the
#           window's message pane — the same text a REPL user reads, in the one place a window has
#           for text.
#   raster  `earthregions(code, dataset=…, res=…, registration=…)` returns a GMTgrid or a GMTimage.
#           That is a new raster, so it goes in through the SAME doors a dropped file uses:
#           `_gm3d_deliver` for a grid, `_place_image_in_window` for an image — both of which honour
#           the raster-own-axes law. Never a private display path.
#   limits  a code -> its four boundaries, so the dialog can show them in its Region boxes. The
#           function's other outcome is a `coast` call, and what this window wants out of it is the
#           REGION it resolved, so the run is made with `Vd=2` (the function's own dry run, which
#           hands back the coast command it would have issued) and the -R is read out of that.
#           Deliberate: it keeps the collection lookup, the rounding and the exact/rounded choice in
#           GMT.jl, where they live.
#
# THE REGION IS THE REQUEST. The collections, the codes and the listing exist only to fill the four
# Region boxes; whatever stands in them is what the data are fetched over. The country tick is the
# one thing that is neither raster nor number, and it is NOT a plotting problem: `coast` with -M
# (`dump=true`) hands the same shoreline/border polygons back as VECTORS — only its default branch
# draws PostScript — so they go on as an ordinary line overlay over what was fetched.

# The collections `earthregions` knows, in the order its own no-argument call prints them.
const _ER_COLLECTIONS = ("DCW", "NatEarth", "UN", "Mainlands", "IHO", "Wiki", "Lakes")

# The remote datasets and resolutions, from the function's own two lists. Kept here only so the
# dialog can OFFER them; every rule about which pairs are legal stays in GMT.jl, which refuses the
# impossible ones with its own message.
const _ER_DATASETS = ("earth_relief", "earth_synbath", "earth_gebco", "earth_mask", "earth_day",
                      "earth_night", "earth_geoid", "earth_faa", "earth_dist", "earth_mss",
                      "earth_vgg", "earth_wdmam", "earth_age", "mars_relief", "moon_relief",
                      "mercury_relief", "venus_relief", "pluto_relief")
const _ER_RESOLUTIONS = ("01d", "30m", "20m", "15m", "10m", "06m", "05m", "04m", "03m", "02m",
                         "01m", "30s", "15s", "03s", "01s")

# `round` travels as text: a bare number, a slash-separated list, or one of GMT's own +r/+R/+e
# strings. The function itself validates the string form; what is checked here is only that a
# non-string is really a number, so a typo does not reach GMT as a silent 0.
function _er_round(s::String)
	t = String(strip(s))
	isempty(t) && return 0
	startswith(t, "+") && return t                    # +r / +R / +e — GMT's own syntax, passed whole
	# A bare number, or a slash-separated list of them, travels as a NUMBER (or a vector of them):
	# GMT.jl builds the "+r…" itself from a Real/tuple/vector, and REJECTS a numeric string outright
	# ("must start with one of +r, +R or +e"), so "1" reaching it as text is an error, not a step.
	v = Float64[]
	for p in split(t, '/')
		x = tryparse(Float64, p)
		(x === nothing) &&
			error("the rounding step is a number, inc/inc, or four incs — or a +r/+R/+e string, not '$s'")
		push!(v, x)
	end
	return length(v) == 1 ? v[1] : v
end

# Where GMT.jl keeps the collection tables. This mirrors `_earthregions`'s own `pato`, and it is the
# ONE thing about the collections known on this side — because the function itself only ever PRINTS
# them, through GMT.jl's pretty-dataset `show`, and that printer throws on the two biggest:
#     The number of columns in the header (7) must be equal to that of the table (5).
# for DCW (255 regions) and IHO (104), while the five smaller collections print fine. Those two are
# exactly the ones a user most needs listed, so the rows are read and laid out here instead. That is
# FORMATTING, which is this window's job; nothing about which regions exist is restated.
_er_dir() = joinpath(dirname(pathof(GMT))[1:end-4], "share", "named_regions", "")

# One collection as a plain aligned listing: code, name, then the four boundaries. The file's text
# column is "CODE,Name,Reference"; the reference is the collection itself and adds nothing here.
function _er_listing(coll::AbstractString)::String
	f = _er_dir() * String(coll) * "_collection.txt"
	isfile(f) || error("the '$coll' collection table is not there: $f")
	D = _gmtread(f)
	isa(D, GMTdataset) || error("the '$coll' collection came back as a $(typeof(D))")
	m = D.data
	(size(m, 1) == 0 || size(m, 2) < 4) && error("the '$coll' collection has no regions in it")
	io = IOBuffer()
	println(io, rpad("Code", 10), rpad("Region", 40),
	            lpad("West", 11), lpad("East", 11), lpad("South", 11), lpad("North", 11))
	for k in 1:size(m, 1)
		t = k <= length(D.text) ? String(D.text[k]) : ""
		p = split(t, ',')
		code = isempty(p) ? "" : String(p[1])
		name = length(p) >= 3 ? join(p[2:end-1], ',') : (length(p) == 2 ? String(p[2]) : "")
		println(io, rpad(code, 10), rpad(name, 40),
		            lpad(string(round(m[k, 1]; digits = 4)), 11),
		            lpad(string(round(m[k, 2]; digits = 4)), 11),
		            lpad(string(round(m[k, 3]; digits = 4)), 11),
		            lpad(string(round(m[k, 4]; digits = 4)), 11))
	end
	return String(take!(io))
end

# The Region block's four boxes -> "W/E/S/N". Empty is empty (the code is used instead); anything
# else must be four numbers that make a box, because a region typed by hand is the one input nobody
# else checks — the collections' own limits are already known good.
function _er_region(s::AbstractString)::String
	t = strip(String(s))
	isempty(t) && return ""
	p = split(t, '/')
	length(p) == 4 || error("the region takes four numbers, West/East/South/North, not '$s'")
	v = tryparse.(Float64, p)
	any(x -> x === nothing, v) && error("the region takes four NUMBERS, not '$s'")
	# West == East is GMT's own way of saying "all 360 degrees of longitude", and it is what the
	# collections hand back for a polar region: AQ (Antarctica) resolves to -R0/0/-90/-63. The
	# dialog SHOWS those limits in its boxes, so refusing them here refused Antarctica itself.
	(v[1] <= v[2]) || error("West must be smaller than East (or equal, for the whole 360°)")
	(v[3] < v[4]) || error("South must be smaller than North")
	(-90 <= v[3] && v[4] <= 90) || error("South and North are latitudes, between -90 and 90")
	return t
end

# "0/0" LONGITUDES -> "-180/180". The collections give a polar region the whole planet in longitude
# written as West == East: AQ (Antarctica) comes back as -R0/0/-90/-63. GMT's own modules then refuse
# that -R ("Offending option -R0/0/-90/-63") on the Polyconic projection the same call selects, so
# `GMT.earthregions("AQ")` fails on its own — plot and grid alike. Spelling the same 360 degrees out
# as -180/180 is accepted everywhere and is the identical region, so every -R that leaves this file
# goes through here first. Anything that is not four plain numbers is passed through untouched.
function _er_fix_global_lon(R::AbstractString)::String
	p = split(strip(String(R)), '/')
	length(p) == 4 || return String(R)
	v = tryparse.(Float64, p)
	any(x -> x === nothing, v) && return String(R)
	return (v[1] == v[2]) ? string("-180/180/", p[3], "/", p[4]) : String(R)
end

# The W/E/S/N `earthregions` resolved for a code, taken from its OWN dry run: with Vd=2 the `coast`
# call at the end of the map branch returns the command string instead of drawing, and that string
# carries the -R the whole collection lookup just produced.
function _er_limits(code::AbstractString, country::Bool, rnd, exact::Bool)::String
	cmd = GMT.earthregions(String(code); country = country, round = rnd, exact = exact,
	                       show = false, Vd = 2)
	isa(cmd, AbstractString) || error("could not resolve the region '$code'")
	m = match(r"-R(\S+)", String(cmd))
	m === nothing && error("no region came back for '$code'")
	return _er_fix_global_lon(String(m.captures[1]))
end

# The country / region outline, as VECTORS — the one thing about a region that is neither a raster
# nor a number. `coast`'s -M dump gives the polygons the map version would have drawn in PostScript,
# and they go on as an ordinary line overlay, on top of whatever the window already shows.
# Only the DCW collection has border polygons, and only a CODE names one: four coordinates are a box,
# and a box has no country in it.
function _er_draw_border(scene::Ptr{Cvoid}, code::AbstractString, name::AbstractString)
	isempty(code) &&
		error("the border lines need a country code (a DCW code such as PT, or PT,ES), not just a region")
	# The pen goes to GMT in the SAME points the line is drawn with here (_GEO_LINE_PT, geography.jl),
	# so the outline is the thickness a coastline is — one number, not two that drift apart.
	D = GMT.coast(DCW = String(code) * "+p" * string(_GEO_LINE_PT), dump = true)
	(D === nothing || (isa(D, AbstractVector) && isempty(D))) &&
		error("no border came back for '$code' — only the DCW collection has country polygons")
	# A border is a LINE: no "Convert to points" on its handle.
	_add_geo_overlay(scene, D; color = (0.0, 0.0, 0.0), name = String(name) * " (border)",
	                 noConvertToPoints = true) ||
		error("could not draw the border of '$code' in this window")
	return nothing
end

# The region as a MAP — `earthregions`'s map branch, rendered to a PNG this window can show.
#
# THE COMMAND IS THE FUNCTION'S OWN. Asked with Vd=2 the map branch returns the `pscoast` command it
# would have issued instead of drawing it (the same dry run `_er_limits` reads the -R out of), and
# that string carries every choice GMT.jl makes for a region map: the projection it guessed, the
# land and sea fills, the frame, and the DCW outline when the country tick is on. Those options are
# turned back into keywords one by one and handed to `coast` with `savefig`, so what is drawn is the
# function's own map — not a second opinion here about how a region should look.
#
# Returns the path of the PNG.
function _er_plot(code_or_region::AbstractString, country::Bool, rnd, exact::Bool)::Tuple{String,String}
	cmd = GMT.earthregions(String(code_or_region); country = country, round = rnd, exact = exact,
	                       show = false, Vd = 2)
	isa(cmd, AbstractString) || error("could not resolve the region '$code_or_region'")
	opts = strip(replace(String(cmd), r"^\s*ps?coast\s*" => ""))
	isempty(opts) && error("no coast command came back for '$code_or_region'")
	kw = Dict{Symbol,Any}()
	for tok in split(opts)
		(startswith(tok, "-") && length(tok) >= 2) || continue
		# -J goes in as `proj`, NOT as `J`. Same value either way, but the keyword is what makes
		# GMT.jl parse the projection and remember its width (CTRL.pocket_J) — and the nested inset
		# below is built from that memory. Passed as a bare `J` string it is handed straight to the
		# module, the pocket stays empty, and the inset dies with "Found no history for option -J1".
		k = tok[2] == 'J' ? :proj : Symbol(tok[2])
		v = String(tok[3:end])
		# -B comes twice in that command (the ticks, then the sides). GMT.jl reads them as one
		# space-separated string, which is how a repeated option survives becoming a keyword.
		kw[k] = haskey(kw, k) ? string(kw[k], " ", v) : v
	end
	# NATIONAL BOUNDARIES on top of the fills — the one thing added to the function's own command,
	# because a land/sea map of a region says nothing about who is in it. -N1 is the national level
	# (not the state/province ones), at the same 0.5p the DCW outline uses. Only if the command did
	# not already carry an -N, so the function stays the authority wherever it has an opinion.
	haskey(kw, :N) || (kw[:N] = "1/0.5p")
	haskey(kw, :R) && (kw[:R] = _er_fix_global_lon(kw[:R]))   # AQ's 0/0 longitudes, see the helper
	# A POLAR CAP GETS A POLAR PROJECTION. `earthregions` guesses Polyconic for Antarctica
	# (-JPoly0.0/-76.5/15c) and GMT then refuses the pair: a polyconic map cannot hold all 360
	# degrees of longitude ("Offending option -R-180/180/-90/-63"), so AQ fails inside GMT.jl itself,
	# before this file is in the picture. A region that reaches a pole is exactly what polar
	# stereographic is for, so that is what it gets — centred on the pole it touches, at the width
	# the guessed projection was going to use.
	rv = tryparse.(Float64, split(get(kw, :R, "")::AbstractString, '/'))
	if length(rv) == 4 && !any(x -> x === nothing, rv) && (rv[3] <= -89.9 || rv[4] >= 89.9)
		w = match(r"([0-9.]+)c\b", string(get(kw, :proj, "")))
		kw[:proj] = string("S", (rv[1] + rv[2]) / 2, "/", rv[3] <= -89.9 ? -90 : 90)
		kw[:figsize] = w === nothing ? 15.0 : parse(Float64, w.captures[1])
	end
	# LOCATOR GLOBE, top-right: an orthographic hemisphere centred on the region, with the region's
	# own box drawn on it in red (`rect` takes that box from the main map's -R, so the two can never
	# disagree). A region map answers "what does it look like"; this answers "where on Earth is it",
	# which for a code out of a collection is the question a reader actually has.
	#
	# Only when the -R is four plain numbers: a centre has to come from somewhere, and "+r" or global
	# forms give none. No inset then — a map without a locator beats a locator pointing anywhere.
	c = tryparse.(Float64, split(get(kw, :R, "")::AbstractString, '/'))
	if length(c) == 4 && !any(x -> x === nothing, c)
		lonc, latc = (c[1] + c[2]) / 2, (c[3] + c[4]) / 2
		# TR, AT THE CORNER: anchor TR with NO offset. A square 1.8 cm panel — both numbers given
		# because a globe is round, and with only a width GMT.jl derives the height from the MAIN
		# map's aspect ratio, which on a tall figure gives a panel taller than the corner it sits in.
		#
		# No `F`: the white panel with its 1p clearance is what the inset machinery already gives.
		kw[:inset] = (GMT.coast, R = "d", proj = (name = :ortho, center = (lonc, latc)),
		              land = :gray, water = :white, area = 5000, rect = (:red, 1.0),
		              pos = (anchor = :TR, offset = 0, width = "1.8/1.8"))
	end
	png = tempname() * ".png"
	GMT.coast(; show = false, savefig = png, kw...)
	isfile(png) || error("the map was drawn but no PNG came out of it")
	return png, _er_plot_script(code_or_region, country, rnd, exact, String(cmd), kw, png)
end

# The GMT.jl that made the figure, written out so it can be READ, copied into a REPL and re-run. Not
# a log of what happened: the same keywords, in a form that is a working script — which is the only
# version worth showing, since the reason to look is to take the map further than this dialog can.
function _er_plot_script(what, country::Bool, rnd, exact::Bool, drycmd::AbstractString,
                         kw::Dict{Symbol,Any}, png::AbstractString)::String
	# Values come back as Julia literals: a string keeps its quotes, the inset tuple prints as the
	# tuple it is. `repr` on the function `GMT.coast` inside that tuple prints as "GMT.coast", which
	# is exactly what a reader would type.
	lit(v) = isa(v, AbstractString) ? repr(String(v)) : repr(v)
	order = [:R, :proj, :figsize, :B, :G, :S, :N, :E, :D, :A, :V, :inset]   # the readable order
	keys_sorted = vcat([k for k in order if haskey(kw, k)],
	                   sort!([k for k in keys(kw) if !(k in order)], by = string))
	io = IOBuffer()
	println(io, "# 1. The region, and the coast command GMT.jl itself would issue for it")
	println(io, "#    (its own dry run — nothing about a region is decided here):")
	println(io, "#")
	println(io, "cmd = GMT.earthregions(", repr(String(what)), "; country = ", country,
	            ", round = ", lit(rnd), ", exact = ", exact, ", show = false, Vd = 2)")
	println(io, "#  -> ", strip(String(drycmd)))
	println(io, "#")
	println(io, "# 2. That command's options, as keywords, plus the national boundaries (-N1) and the")
	println(io, "#    locator globe. This is the call that produced the figure:")
	println(io, "#")
	println(io, "coast(")
	for k in keys_sorted
		println(io, "    ", k, " = ", lit(kw[k]), ",")
	end
	println(io, "    show = false, savefig = ", repr(String(png)))
	println(io, ")")
	return String(take!(io))
end

# THE FETCH, SHOWING THE DOWNLOAD ADVANCE (no-dead-time law). GMT downloads a remote dataset's tiles
# itself (libcurl, into its own cache, `<GMT user dir>/server/<planet>/…`), and says nothing while it
# does. So the fetch runs on a worker thread and the UI thread, holding the busy notice, measures that
# cache folder once a second: the bytes of every file written since the fetch began are what has come
# down, and the notice says how much, how fast, and when the transfer ended and the grid is being cut.
# The launcher starts Julia with `-t auto`; a session with ONE thread cannot measure anything while
# GMT holds it, and the notice says that instead of standing still in silence.
const _ER_PROGRESS = String[]   # every line the last fetch showed (what the test reads)
function _er_fetch_with_progress(f::Function, dataset::AbstractString;
                                 root::String = joinpath(GMT.GMTuserdir[1], "server", first(split(String(dataset), '_'))))
	title = "Fetching $dataset…"
	empty!(_ER_PROGRESS)
	busy(txt) = (push!(_ER_PROGRESS, txt);
	             ccall(_fn(:gmtvtk_busy_text), Cvoid, (Cstring, Cstring), title, txt))
	if Threads.nthreads() < 2
		busy("Downloading… (this Julia runs on one thread, so the amount cannot be shown;\n" *
		     "the iGMT launcher starts it with -t auto)")
		return f()
	end
	t0 = time()
	# A file GMT renames or removes mid-walk is skipped, never a failure of the fetch.
	arrived() = begin
		n = 0
		isdir(root) || return 0
		for (d, _, fs) in walkdir(root; onerror = _ -> nothing), fn in fs
			st = stat(joinpath(d, fn))
			st.mtime >= t0 - 1 && (n += st.size)
		end
		n
	end
	MB(b) = round(b / 1048576; digits = 1)
	out = Ref{Any}(nothing);  err = Ref{Any}(nothing)
	task = Threads.@spawn begin
		try
			out[] = f()
		catch e
			err[] = e
		end
	end
	busy("Asking the GMT server…")
	lastT, lastB, said_end = t0, 0, false
	while !istaskdone(task)
		Libc.systemsleep(0.25)              # no yield: this runs inside a Qt callback
		now = time()
		now - lastT < 1.0 && continue
		b = arrived()
		if b > lastB
			rate = (b - lastB) / (now - lastT)
			busy("Downloading: $(MB(b)) MB so far, $(MB(rate)) MB/s ($(round(Int, now - t0)) s)")
			said_end = false
		elseif b > 0 && !said_end
			busy("Downloaded $(MB(b)) MB in $(round(Int, now - t0)) s — cutting the region…")
			said_end = true
		elseif b == 0
			busy("Waiting for the GMT server… ($(round(Int, now - t0)) s; the files may already be cached)")
		end
		lastT, lastB = now, b
	end
	err[] === nothing || throw(err[])
	return out[]
end

# C callback (Get button): `cparams` is the newline-separated "key=value" block described in
# 30_app.cpp's JuliaEarthRegionsFn. Returns Cint 1 on success, 0 on failure.
function _on_earthregions(scene::Ptr{Cvoid}, dlg::Ptr{Cvoid}, cparams::Cstring)::Cint
	try
		d = _nswing_parse(unsafe_string(cparams))
		mode = _get(d, "mode", "raster")

		# ---- List a collection, laid out for the message pane (see `_er_listing`).
		if mode == "list"
			coll = _get(d, "collection")
			(coll in _ER_COLLECTIONS) || error("unknown collection '$coll'")
			txt = _er_listing(coll)
			isempty(strip(txt)) && error("the '$coll' collection came back empty")
			# Back to the DIALOG that asked, not to the Errors console: this is output to read and
			# CHOOSE from — the popup it opens fills the code box on a double-click — and the console
			# is where failures land, which would bury a 255-row listing and be buried by it.
			ccall(_fn(:gmtvtk_earthregions_set_listing), Cvoid, (Ptr{Cvoid}, Cstring, Cstring),
			      dlg, "Earth regions — the $coll collection", txt)
			return Cint(1)
		end

		region = _er_region(_get(d, "region"))
		# ---- Just resolve a code to its boundaries, so the dialog can SHOW them in its Region boxes.
		# Nothing is fetched and nothing is added to the window: this is the lookup a user would
		# otherwise do by reading the listing, done for them the moment they finish typing a code.
		if mode == "limits"
			c = strip(_get(d, "code"))
			isempty(c) && error("no code to look up")
			lim = _er_limits(c, _on(d, "country"), _er_round(_get(d, "round")), _on(d, "exact"))
			p = split(lim, '/')
			v = length(p) == 4 ? tryparse.(Float64, p) : nothing
			# A composite code, or a +r rounding form, is not four plain numbers — then there is
			# nothing to put in four boxes, and saying so beats filling them with something else.
			(v === nothing || any(x -> x === nothing, v)) &&
				error("'$c' resolves to '$lim', which is not a plain West/East/South/North box")
			ccall(_fn(:gmtvtk_earthregions_set_region), Cvoid,
			      (Ptr{Cvoid}, Cdouble, Cdouble, Cdouble, Cdouble), dlg, v[1], v[2], v[3], v[4])
			return Cint(1)
		end

		# ---- The region as a PICTURE (see `_er_plot`). A figure, not a layer: nothing is downloaded
		# and nothing is added to the window, so this branch never touches `scene`.
		#
		# THE CODE GOES WHOLE when there is one. Not the four boxes, even though they are filled:
		# typing a code fills them FROM it (`lookupLimits`), so preferring them would send the
		# function its own answer back as a name — "Could not find the code '112/160/-56/-8' in any
		# of the collections", which is what AU did. The code is also what picks the projection and
		# what the DCW outline is drawn from. Four coordinates are used only when there is no code,
		# and then exactly as the raster branch uses them: `exact` so they are read as limits and not
		# looked up, and no `round`, which belongs to turning a code into numbers.
		if mode == "plot"
			c = strip(_get(d, "code"))
			png, script = if !isempty(c)
				_er_plot(String(c), _on(d, "country"), _er_round(_get(d, "round")), _on(d, "exact"))
			else
				isempty(region) &&
					error("give a region code, or the four Region boxes, to plot — press \"List its regions\" to see the codes")
				_on(d, "country") &&
					error("the border lines need a country code — four coordinates name no country")
				_er_plot(region, false, 0, true)
			end
			ccall(_fn(:gmtvtk_earthregions_set_plot), Cvoid, (Ptr{Cvoid}, Cstring, Cstring, Cstring),
			      dlg, "Earth regions — " * (isempty(c) ? region : String(c)), png, script)
			return Cint(1)
		end

		# THE REGION IS THE REQUEST. The collections, the codes and the listing exist only to fill the
		# four Region boxes; whatever stands in them is what the data are fetched over. A code with
		# the boxes still empty (nothing has looked it up yet) is resolved to its four numbers right
		# here — `exact` and `round` belong to THAT resolution, because turning a code into numbers
		# is the only thing they do.
		rnd = _er_round(_get(d, "round"))
		exact = _on(d, "exact")
		country = _on(d, "country")
		code = strip(_get(d, "code"))
		if isempty(region)
			isempty(code) &&
				error("give the four Region boxes, or a code to fill them — press \"List its regions\" to see the codes")
			region = _er_limits(code, country, rnd, exact)
		end
		# The border lines are drawn FROM A CODE (_er_draw_border refuses an empty one), so a request
		# that ticks them with only four coordinates cannot be honoured. Refused HERE, before the
		# fetch: the old order downloaded the whole raster first and only then discovered the border
		# it was asked for was impossible -- and on a machine with no network that came back as
		# "Something went wrong when calling the module. GMT error number = 72", a download failure
		# wearing the clothes of a validation refusal.
		(country && isempty(code)) &&
			error("the border lines need a country code — four coordinates name no country")
		# The layer's name IS the region's code. A box WITHOUT a code carries its four numbers instead:
		# calling every coordinate request "Region" made them all share one title, and the
		# already-in-this-window check below matches on that title — so a second, completely different
		# box was recognised as the first one and silently NOT downloaded. The numbers are what was
		# asked for, so they are what the layer is called. Renaming one is the Scene Objects row's job.
		name = isempty(code) ? "Region " * String(region) : String(code)

		(mode == "raster") || error("unknown mode '$mode'")

		# ---- The region's grid or image. Every rule about which dataset/resolution pairs exist is
		# GMT.jl's; an impossible one comes back as its own error, which lands in the same console.
		dataset = _get(d, "dataset", "earth_relief")
		(dataset in _ER_DATASETS) || error("unknown dataset '$dataset'")
		res = _get(d, "res")
		reg = _get(d, "registration")
		(!isempty(reg) && isempty(res)) &&
			error("a registration can only be asked for together with a resolution")
		# The layer's identity is what was ASKED FOR — the region's name, the dataset and the
		# resolution — so the same request twice is recognisable BEFORE anything is downloaded.
		title = name * " (" * dataset * (isempty(res) ? "" : " " * res) * ")"
		if _find_object_exact(scene, :grid, title) !== nothing ||
		   _find_object_exact(scene, :image, title) !== nothing
			# Already here. Downloading it again would cost the transfer and then either pile up a
			# duplicate layer or silently replace an identical one.
			_viewer_log_info(scene, "Earth regions — \"$title\" is already in this window; " *
			                  "nothing was downloaded.")
			country && _er_draw_border(scene, code, name)   # the border was still asked for
			return Cint(1)
		end

		# `region` is already the four numbers, so it goes to the module as the region it is: `exact`
		# stops it being looked up in a collection, and `round` is NOT passed again — it was applied
		# when the code became these numbers, and would otherwise be applied a second time.
		R = _er_fetch_with_progress(dataset) do
			GMT.earthregions(String(region); dataset = dataset, res = res, registration = reg,
			                 exact = true, show = false)
		end
		R === nothing && error("no data came back for $region")

		if isa(R, GMTimage)
			# An image is not a grid: it goes in by the image door, which is the same one a dropped
			# .tif uses (and which reframes the axes to it, per the raster-own-axes law).
			_place_image_in_window(scene, R, title; geographic = true)
			country && _er_draw_border(scene, code, name)
			return Cint(1)
		end
		isa(R, GMTgrid) || error("got a $(typeof(R)), not a grid or an image")
		ok = _gm3d_deliver(scene, R, title, "", false,
		                   "earthregions $code dataset=$dataset res=$res"; geographic = true)
		# The border goes on AFTER the raster: a vector overlay drawn first would be the only thing
		# left if the download failed, and it belongs on top of what was fetched anyway.
		(ok == Cint(1) && country) && _er_draw_border(scene, code, name)
		return ok
	catch e
		_tool_failed(scene, "Earth regions", e)
		return Cint(0)
	end
end

function _register_earthregions()
	fptr = @cfunction((s, w, c) -> Base.invokelatest(_on_earthregions, s, w, c)::Cint,
	                  Cint, (Ptr{Cvoid}, Ptr{Cvoid}, Cstring))
	ccall(_fn(:gmtvtk_set_earthregions_callback), Cvoid, (Ptr{Cvoid},), fptr)
	return
end
