# seisstations.jl — Geophysics > Seismology > "Seismic stations & waveforms…": GMT.jl's FDSN client
# (GMT.fdsn_stations / GMT.fdsn_waveforms, a port of MathWorks' "MATLAB Tools for EarthScope") behind a
# dialog (deps/src/72_seisstations.cpp).
#
# Every request goes through ONE door: a newline-separated "key=value" block in, text out. The callback
# returns the reply's full length (negative = failure); a reply longer than the buffer is fetched again
# whole with "what=again" (the two-phase protocol of mbprocess.jl).
#
#   what=stations  service, net, sta, loc, cha, start, end, region=W/E/S/N (empty = whole world)
#                  -> the channel epochs found, one per line, tab-separated:
#                     net sta loc cha lon lat samplerate start end
#                  and the stations are plotted on the window as ONE symbol layer (one row in Scene
#                  Objects, the station codes in its data table). On an empty window a base map is
#                  laid first, framed to the stations' own extent (as Focal mechanisms does).
#   what=fetch     service, start, end, format (miniseed|sac), savedir (empty = keep nothing),
#                  ids = NET.STA.LOC.CHA[,NET.STA.LOC.CHA...]
#                  -> a report; the traces go to the X,Y plot tool (a new page when one is open), time on
#                     X as calendar time, one series per continuous trace.

const _SS_LAST = Ref((true, ""))    # the last reply, for what=again

function _ss_reply(out::Ptr{UInt8}, cap::Cint, ok::Bool, s::String)::Cint
	_SS_LAST[] = (ok, s)
	n = ncodeunits(s)
	if cap > 0
		k = min(n, Int(cap) - 1)
		k > 0 && GC.@preserve s unsafe_copyto!(out, pointer(s), k)
		unsafe_store!(out, 0x00, k + 1)
	end
	return Cint(ok ? n : -n)
end

# The SEED code filters and the time window, as fdsn_stations / fdsn_waveforms take them.
_ss_str(d::Dict{String,String}, k::String)::String = String(strip(get(d, k, "")))

# W/E/S/N as fdsn_stations' region; EMPTY = the whole world (fdsn_stations reads an empty vector as "no region").
function _ss_region(d::Dict{String,String})::Vector{Float64}
	r = _ss_str(d, "region")
	isempty(r) && return Float64[]
	v = [tryparse(Float64, s) for s in split(r, '/')]
	(length(v) != 4 || any(isnothing, v)) && error("Region must be W/E/S/N, got \"$r\"")
	W, E, S, N = Float64.(v)
	(W >= E || S >= N) && error("Region: West must be < East and South < North (got $r)")
	return [W, E, S, N]
end

const _SS_TABLE_COLS = ["Network", "Station", "Lon", "Lat", "Elevation (m)", "Channels"]

function _ss_stations(scene::Ptr{Cvoid}, d::Dict{String,String})::String
	service = _ss_str(d, "service")
	region = _ss_region(d)
	C = GMT.fdsn_stations(; network=_ss_str(d, "net"), station=_ss_str(d, "sta"), location=_ss_str(d, "loc"),
	                      channel=_ss_str(d, "cha"), starttime=_ss_str(d, "start"), endtime=_ss_str(d, "end"),
	                      level="channel", service=isempty(service) ? "earthscope" : service, region=region)
	nr = size(C.data, 1)
	nr == 0 && error("No station channel matches those filters in that region and time window.")
	cn = C.colnames
	ic(name) = findfirst(==(name), cn)
	ilon, ilat, iele, isps = ic("Longitude"), ic("Latitude"), ic("Elevation"), ic("SampleRate")
	# The text column: Network|Station|Location|Channel|SensorDescription|ScaleUnits|StartTime|EndTime
	tnames = split(cn[end], '|')
	it(name) = findfirst(==(name), tnames)
	inet, ista, iloc, icha, it0, it1 = it("Network"), it("Station"), it("Location"), it("Channel"), it("StartTime"), it("EndTime")
	any(isnothing, (ilon, ilat, inet, ista, iloc, icha)) && error("The station service answered columns this tool does not know: $(join(cn, ", "))")

	rows = String[]
	# One symbol per STATION (not per channel epoch): its position, and the channels it has, for the table.
	stas = Dict{String,Tuple{Float64,Float64,Float64,Vector{String}}}()
	order = String[]
	for r in 1:nr
		f = strip.(split(C.text[r], " | "))
		net, sta, loc, cha = f[inet], f[ista], f[iloc], f[icha]
		lon, lat = C.data[r, ilon], C.data[r, ilat]
		sps = isps === nothing ? NaN : C.data[r, isps]
		t0 = it0 === nothing ? "" : f[it0]
		t1 = it1 === nothing ? "" : f[it1]
		push!(rows, join((net, sta, loc, cha, string(lon), string(lat), isnan(sps) ? "" : string(sps), t0, t1), '\t'))
		key = net * "." * sta
		if !haskey(stas, key)
			stas[key] = (lon, lat, iele === nothing ? NaN : C.data[r, iele], String[])
			push!(order, key)
		end
		ch = (isempty(loc) ? "" : loc * ".") * cha
		ch in stas[key][4] || push!(stas[key][4], ch)
	end

	lon = [stas[k][1] for k in order]
	lat = [stas[k][2] for k in order]
	if ccall(_fn(:gmtvtk_has_surface), Cint, (Ptr{Cvoid},), scene) == 0
		# An empty window: the base map is framed to where the stations ARE, never to a placeholder.
		pad(lo, hi) = (hi - lo) < 1e-6 ? (lo - 1.0, hi + 1.0) : (lo - 0.05 * (hi - lo), hi + 0.05 * (hi - lo))
		Wd, Ed = pad(extrema(lon)...)
		Sd, Nd = pad(extrema(lat)...)
		_on_basemap(scene, "$(max(Wd, -180.0))/$(min(Ed, 180.0))/$(max(Sd, -90.0))/$(min(Nd, 90.0))/0/region")
	end
	infos = [k * "\n" * join(stas[k][4], ", ") for k in order]
	datarows = Vector{String}[String[String(split(k, '.')[1]), String(split(k, '.')[2]), string(round(stas[k][1]; digits=4)),
	                          string(round(stas[k][2]; digits=4)), isnan(stas[k][3]) ? "" : string(stas[k][3]),
	                          join(stas[k][4], " ")] for k in order]
	_add_symbols!(scene, lon, lat; symbol=:itriangle, size=11.0, fill=:red, edge=:black, edgewidth=1.0,
	              name="Seismic stations (" * (isempty(service) ? "earthscope" : service) * ")",
	              info=infos, srs=_LONLAT, datanames=_SS_TABLE_COLS, datarows=datarows)
	_viewer_log_info(scene, "Seismic stations: $(length(order)) station(s), $nr channel epoch(s)")
	return join(rows, '\n')
end

function _ss_fetch(scene::Ptr{Cvoid}, d::Dict{String,String})::String
	ids = [String(strip(s)) for s in split(get(d, "ids", ""), ',') if !isempty(strip(s))]
	isempty(ids) && error("Select one or more channels in the list first.")
	t0, t1 = _ss_str(d, "start"), _ss_str(d, "end")
	(isempty(t0) || isempty(t1)) && error("Waveforms need both a Start and an End time.")
	service = _ss_str(d, "service")
	isempty(service) && (service = "earthscope")
	fmt = _ss_str(d, "format")
	savedir = _ss_str(d, "savedir")
	traces = GMT.GMTdataset{Float64,2}[]
	nodata = String[]
	for id in unique(ids)
		c = String.(split(id, '.'))
		length(c) == 4 || error("Bad channel id \"$id\" (expected NET.STA.LOC.CHA)")
		D = GMT.fdsn_waveforms(; network=c[1], station=c[2], location=isempty(c[3]) ? "--" : c[3], channel=c[4],
		                       starttime=t0, endtime=t1, service, format=isempty(fmt) ? "miniseed" : fmt,
		                       save=savedir)		# "" = keep nothing
		isempty(D) ? push!(nodata, id) : append!(traces, D)
	end
	isempty(traces) && error("The data centre has no samples for the selected channel(s) between $t0 and $t1.")

	title = "Waveforms " * replace(t0, 'T' => ' ')
	local p::QtXYPlot
	for (k, D) in enumerate(traces)
		x, y = view(D.data, :, 1), view(D.data, :, 2)
		if k == 1
			p = _xyplot(x, y; name=D.header, title, xtime=:date, ylabel="counts")
		else
			_xy_add(p, x, y; name=D.header, color=nothing, linewidth=0)
		end
	end
	msg = "$(length(traces)) trace(s) from $(length(ids) - length(nodata)) channel(s) sent to the X,Y plot"
	isempty(nodata) || (msg *= "\nNo data for: " * join(nodata, ", "))
	isempty(savedir) || (msg *= "\nFiles kept in " * savedir)
	_viewer_log_info(scene, "Seismic waveforms: " * replace(msg, '\n' => "; "))
	return msg
end

function _ss_request(scene::Ptr{Cvoid}, d::Dict{String,String})::String
	what = get(d, "what", "")
	what == "stations" && return _ss_stations(scene, d)
	what == "fetch"    && return _ss_fetch(scene, d)
	error("Seismic stations: unknown request \"$what\"")
end

# THE C ENTRY POINT NEVER THROWS (an exception through the Qt pump stops the window's event loop).
function _on_seisstations(scene::Ptr{Cvoid}, params::Cstring, out::Ptr{UInt8}, cap::Cint)::Cint
	try
		d = _nswing_parse(unsafe_string(params))
		get(d, "what", "") == "again" && return _ss_reply(out, cap, _SS_LAST[]...)
		return _ss_reply(out, cap, true, _ss_request(scene, d))
	catch e
		s = sprint(showerror, e)
		return _ss_reply(out, cap, false, isempty(s) ? "Seismic stations: failed." : s)
	end
end

# NOTHING OF THIS TOOL RUNS AT START-UP: the menu entry fires warmupTool("seisstations") and waits for
# the callback; seisstations_dialog() wires it itself. The warm_register entry is a Dict insertion only.
const _SS_WIRED = Ref(false)
function _register_seisstations()
	_SS_WIRED[] && return
	haskey(_LIB_FNS, :gmtvtk_set_seisstations_callback) || return   # a DLL built before this tool
	f = @cfunction((s, p, o, n) -> Base.invokelatest(_on_seisstations, s, p, o, n)::Cint,
	               Cint, (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Cint))
	ccall(_fn(:gmtvtk_set_seisstations_callback), Cvoid, (Ptr{Cvoid},), f)
	_SS_WIRED[] = true
	return
end
warm_register("seisstations", _register_seisstations)

"""
    seisstations_dialog(fig) -> Bool

Open Geophysics > Seismology > "Seismic stations & waveforms…" on viewer window `fig`: search an FDSN
data centre (EarthScope by default) for seismic stations by codes, time window and region, plot them on
the window, and download the selected channels' waveforms into the X,Y plot tool. Closing or minimising
the dialog parks it in the window's Scene Objects.
"""
function seisstations_dialog(fig)::Bool
	_register_seisstations()
	ok = ccall(_fn(:gmtvtk_seisstations_open_h), Cint, (Ptr{Cvoid},), fig.h)
	_start_pump()
	return ok == 1
end
export seisstations_dialog

# The open dialog, for tests: is it parked in `fig` (1), showing (0), or gone (-1); press its X (6) or
# its parked row's Delete (5).
_seisstations_parked(fig)::Int = Int(ccall(_fn(:gmtvtk_seisstations_parked_test), Cint, (Ptr{Cvoid},), fig.h))
_seisstations_do(action::Int)::Int = Int(ccall(_fn(:gmtvtk_seisstations_test), Cint, (Cint,), action))
