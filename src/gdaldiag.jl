# gdaldiag.jl — when GDAL cannot open a REMOTE file (a /vsicurl/ COG behind a login): say exactly what
# was asked of GDAL, what GDAL answered, what was checked on this machine, and how to repeat it by hand.
#
# Why (2026-12-10): students whose HLS "Get the series" failed EVERY time with "GDAL could not open
# https://…" although their .netrc held a valid Earthdata login and a browser fetched the same URL. The
# message said nothing more, so there was nothing to go on. Now a failed open throws a `GdalOpenError`
# that carries the whole call (address + every configuration option in force + GDAL's own last error),
# and the dialog that ran it opens a REPORT window (`_gdal_open_report!`) with:
#   1. the failed call, verbatim;
#   2. the machine: GDAL version, home folder, proxy and certificate settings;
#   3. the login file and the cookie file, as GDAL is handed them (path, encoding, entries; the password
#      is never printed, only its length);
#   4. two LIVE tests of the same address: GDAL again with its HTTP conversation recorded
#      (CPL_CURL_VERBOSE), and Julia's own HTTP client with the same .netrc — which of the two works
#      tells a GDAL-side problem from a login/network one;
#   5. how to repeat it by hand: curl.exe, iGMT's own gdalinfo, and one line for the Julia console.
# Authorization headers and cookie values are blanked in everything recorded.

"""
    GdalOpenError(src, config, gdal_msg, gdal_no)

GDAL returned no dataset for `src` (what `GDALOpenEx` was given, e.g. `"/vsicurl/https://…"`).
`config` are the configuration options that were in force for the call, `gdal_msg`/`gdal_no` GDAL's own
last error right after it.
"""
struct GdalOpenError <: Exception
	src::String
	config::Vector{Pair{String,String}}
	gdal_msg::String
	gdal_no::Int
end

function Base.showerror(io::IO, e::GdalOpenError)
	print(io, "GDAL could not open ", e.src)
	isempty(e.gdal_msg) ? print(io, "\nGDAL gave no reason.") : print(io, "\nGDAL said: ", e.gdal_msg)
end

_gdal_lib()::String = String(GMT.Gdal.libgdal)      # its file, for the report (ccall names GMT.Gdal.libgdal itself)

# GDAL's own last error on THIS thread, as (message, number). Read right after the failing call.
function _gdal_last_error()::Tuple{String,Int}
	p = ccall((:CPLGetLastErrorMsg, GMT.Gdal.libgdal),Cstring, ())
	m = p == C_NULL ? "" : strip(unsafe_string(p))
	n = Int(ccall((:CPLGetLastErrorNo, GMT.Gdal.libgdal),Cint, ()))
	return String(m), n
end
_gdal_error_reset() = ccall((:CPLErrorReset, GMT.Gdal.libgdal),Cvoid, ())

"""
    ds = _gdal_open_remote(src, config)

THE open of a remote raster: `GDALOpenEx(src, read-only raster)` with GDAL's error state cleared first,
so a failure is a `GdalOpenError` carrying GDAL's OWN reason for THIS call (never a stale one) and the
`config` the caller set. The caller sets `config` on its thread and closes `ds`.
"""
function _gdal_open_remote(src::String, config::Vector{Pair{String,String}})::Ptr{Cvoid}
	G = GMT.Gdal
	_gdal_error_reset()
	ds = G.GDALOpenEx(src, G.GDAL_OF_READONLY | G.GDAL_OF_RASTER, C_NULL, C_NULL, C_NULL)
	if ds == C_NULL
		m, n = _gdal_last_error()
		throw(GdalOpenError(src, config, m, n))
	end
	return ds
end

# The GdalOpenError inside whatever came out of a run: parallel reads wrap it in TaskFailedException
# (and a CompositeException when several failed). `nothing` when the failure was something else.
function _gdal_open_error(e)::Union{GdalOpenError,Nothing}
	for _ in 1:16
		e isa GdalOpenError && return e
		if e isa TaskFailedException
			e = e.task.exception
		elseif e isa CompositeException && !isempty(e.exceptions)
			e = first(e.exceptions)
		else
			return nothing
		end
	end
	return nothing
end

# --- what is recorded is never a secret --------------------------------------------------------------
# Authorization (Basic = base64 of login:password), cookies, bearer tokens and user:password@ in proxy
# addresses are blanked; the rest of the line stays, so the header is still seen to have been sent.
function _gdaldiag_redact(s::AbstractString)::String
	t = String(s)
	t = replace(t, r"(?i)(authorization\s*:\s*\w+\s+)\S+" => s"\1<hidden>")
	t = replace(t, r"(?i)((?:set-)?cookie\s*:\s*)[^\r\n]*" => s"\1<hidden>")
	t = replace(t, r"(?i)(bearer\s+)[A-Za-z0-9\-\._~\+/=]+" => s"\1<hidden>")
	t = replace(t, r"(?i)(://)[^/@\s:]+:[^/@\s]+@" => s"\1<user>:<hidden>@")
	t = replace(t, r"(?i)([?&](?:code|token|access_token|X-Amz-Signature|X-Amz-Credential|X-Amz-Security-Token)=)[^&\s]+" => s"\1<hidden>")
	# A signed redirect address runs to thousands of characters of opaque parameters: its host and path
	# are what matter, and a line that long buries the conversation around it.
	t = join((length(l) > 300 ? first(l, 300) * " …[$(length(l) - 300) more characters]" : l for l in split(t, '\n')), '\n')
	return t
end

_gdaldiag_ascii(s::AbstractString)::Bool = all(c -> isascii(c) && isprint(c), s)
_gdaldiag_network(p::AbstractString)::Bool = startswith(p, "\\\\") || startswith(p, "//")
_gdaldiag_yes(b::Bool)::String = b ? "yes" : "no"

function _gdaldiag_flags(p::AbstractString)::String
	f = String[]
	_gdaldiag_ascii(p) || push!(f, "NON-ASCII characters in the path")
	occursin(' ', p) && push!(f, "spaces in the path")
	_gdaldiag_network(p) && push!(f, "a NETWORK path")
	return isempty(f) ? "" : "   <-- " * join(f, ", ")
end

# --- the report ------------------------------------------------------------------------------------
"""
    txt = gdal_open_diagnosis(url; config)
    txt = gdal_open_diagnosis(e::GdalOpenError)

The full diagnosis of a remote raster GDAL could not open: the call, the machine, the login and cookie
files, two live tests of the address (GDAL with its HTTP conversation recorded, and Julia's own HTTP
client with the same .netrc) and how to repeat it by hand. `url` is the https address (a `/vsicurl/`
prefix is accepted); `config` the GDAL configuration options of the read, by default the ones the HLS
time series uses. Prints nothing; returns the report. From iGMT's Julia console:

    print(InteractiveGMT.gdal_open_diagnosis("https://data.lpdaac.earthdatacloud.nasa.gov/…"))
"""
function gdal_open_diagnosis(url::AbstractString; config::Vector{Pair{String,String}} = RemoteS._hls_gdal_opts())::String
	u = String(url)
	src = startswith(u, "/vsicurl/") ? u : "/vsicurl/" * u
	m, n = "", 0
	try
		_gdal_with_config(config) do
			ds = _gdal_open_remote(src, config)
			GMT.Gdal.GDALClose(ds)
		end
	catch e
		e isa GdalOpenError || rethrow()
		m, n = e.gdal_msg, e.gdal_no
	end
	return gdal_open_diagnosis(GdalOpenError(src, config, m, n))
end

function gdal_open_diagnosis(e::GdalOpenError)::String
	io = IOBuffer()
	url = startswith(e.src, "/vsicurl/") ? e.src[10:end] : e.src
	cfg = Dict{String,String}(e.config)
	netrc = get(cfg, "GDAL_HTTP_NETRC_FILE", "")
	cookies = get(cfg, "GDAL_HTTP_COOKIEFILE", "")

	println(io, "GDAL COULD NOT OPEN A REMOTE FILE — diagnosis made $(GMT.Dates.format(GMT.Dates.now(), "yyyy-mm-dd HH:MM:SS"))")
	println(io, "Select all (Ctrl+A), copy (Ctrl+C) and send this text: the password is never in it.")
	println(io)
	println(io, "=== 1. The call that failed ===")
	println(io, "GDALOpenEx(\"$(e.src)\", GDAL_OF_READONLY | GDAL_OF_RASTER)")
	println(io, "with these GDAL configuration options set on the reading thread:")
	for (k, v) in e.config
		println(io, "    ", rpad(k, 30), " = ", v, (k in ("GDAL_HTTP_NETRC_FILE", "GDAL_HTTP_COOKIEFILE", "GDAL_HTTP_COOKIEJAR")) ? _gdaldiag_flags(v) : "")
	end
	println(io, "GDAL's own error: ", isempty(e.gdal_msg) ? "(none: GDAL gave no reason)" : "[$(e.gdal_no)] $(_gdaldiag_redact(e.gdal_msg))")
	println(io)

	println(io, "=== 2. This machine ===")
	gv = try unsafe_string(ccall((:GDALVersionInfo, GMT.Gdal.libgdal),Cstring, (Cstring,), "--version")) catch; "?" end
	println(io, "GDAL:            ", gv, "  (", _gdal_lib(), ")")
	println(io, "Julia:           ", VERSION, ", ", Sys.iswindows() ? "Windows" : string(Sys.KERNEL), " ", Sys.MACHINE)
	h = homedir()
	println(io, "home folder:     ", h, _gdaldiag_flags(h))
	for k in ("HOME", "USERPROFILE", "NETRC", "CURL_HOME", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "NO_PROXY",
	          "http_proxy", "https_proxy", "CURL_CA_BUNDLE", "SSL_CERT_FILE", "GDAL_HTTP_PROXY", "GDAL_HTTPS_PROXY")
		haskey(ENV, k) && println(io, "env ", rpad(k, 13), "= ", _gdaldiag_redact(ENV[k]))
	end
	for k in ("GDAL_HTTP_PROXY", "GDAL_HTTPS_PROXY", "GDAL_HTTP_PROXYUSERPWD", "GDAL_HTTP_USERPWD", "GDAL_HTTP_AUTH",
	          "GDAL_HTTP_HEADERS", "GDAL_HTTP_UNSAFESSL", "GDAL_CURL_CA_BUNDLE", "CURL_CA_BUNDLE", "GDAL_HTTP_TIMEOUT",
	          "CPL_VSIL_CURL_USE_HEAD", "GDAL_HTTP_VERSION")
		p = ccall((:CPLGetConfigOption, GMT.Gdal.libgdal),Cstring, (Cstring, Ptr{Cchar}), k, C_NULL)
		p == C_NULL && continue
		v = unsafe_string(p)
		occursin(r"PWD|HEADERS", k) && (v = "<set, hidden>")
		println(io, "GDAL global ", rpad(k, 22), "= ", v)
	end
	println(io)

	println(io, "=== 3. The login file (.netrc) ===")
	_gdaldiag_netrc!(io, netrc)
	println(io)
	println(io, "=== 4. The cookie file ===")
	_gdaldiag_cookie!(io, cookies)
	println(io)

	println(io, "=== 5. Live test A: GDAL again, its HTTP conversation recorded ===")
	okA = _gdaldiag_test_gdal!(io, e.src, e.config)
	println(io)
	# A session cookie answers the login on its own (the .netrc is then never read): a stale or unreadable
	# cookie file can fail every open while the login itself is good. A2 = A with a fresh, empty one.
	okA2 = false
	hascookie = !isempty(cookies)
	if !okA && hascookie
		println(io, "=== 5b. Live test A2: GDAL again, with a FRESH cookie file instead of the one above ===")
		fresh = tempname()
		try
			fresh = joinpath(_gmt_safe_path(dirname(fresh); quoted = false), basename(fresh))
			cfg2 = [k in ("GDAL_HTTP_COOKIEFILE", "GDAL_HTTP_COOKIEJAR") ? (k => fresh) : (k => v) for (k, v) in e.config]
			okA2 = _gdaldiag_test_gdal!(io, e.src, cfg2)
		finally
			try rm(fresh; force = true) catch end
		end
		println(io)
	end
	println(io, "=== 6. Live test B: Julia's own HTTP client, the same address and the same .netrc ===")
	okB = _gdaldiag_test_julia!(io, url, netrc)
	println(io)

	println(io, "=== 7. What the two tests say ===")
	# Verified 2026-12-10: GDAL's curl on Windows opens the .netrc by its ANSI name, so a path with
	# non-ASCII characters (C:\Users\João\.netrc) is "not found" — the login is never sent, every open
	# fails, and Julia (wide-character paths) reads the very same file without trouble.
	if !okA && !isempty(netrc) && !_gdaldiag_ascii(netrc)
		println(io, "KNOWN CAUSE: the .netrc path handed to GDAL has non-ASCII characters (section 1). GDAL's curl")
		println(io, "cannot open such a path on Windows, so it never sends the Earthdata login. The 8.3 short name")
		println(io, "iGMT asks Windows for was not available on this disk (typical of a network or roaming profile).")
	end
	if okA
		println(io, "GDAL opened it this time: the failure was not permanent (network or server hiccup). Try again.")
	elseif okA2
		println(io, "GDAL failed with the cookie file of section 4 and OPENED with a fresh one: that cookie file holds a")
		println(io, "stale or unreadable Earthdata session, which is offered instead of the login and refused.")
		println(io, "Rename it (", cookies, ") and run again: a new one is written at the next login.")
	elseif okB
		println(io, "Julia's client READ the file with the same .netrc, GDAL did NOT: the login and the network are fine,")
		println(io, "the fault is on GDAL's side. Most likely GDAL's curl could not READ the .netrc or cookie file at the path")
		println(io, "it was given (section 1: a path with non-ASCII characters or on a network share is the first suspect),")
		println(io, "or GDAL's curl uses a different proxy / certificate store (section 2). Section 5 shows where it stopped.")
	else
		println(io, "Neither client read the file. Look at section 6's last HTTP status:")
		println(io, "  401 / 403 on urs.earthdata.nasa.gov  -> the login was refused (wrong login/password, or the account has not")
		println(io, "                                         approved the 'LP DAAC Data Pool' application at urs.earthdata.nasa.gov)")
		println(io, "  no status, a timeout, 'Could not resolve host' -> no route to the Internet from here (proxy / firewall)")
		println(io, "  'SSL certificate problem'              -> an institutional proxy that intercepts HTTPS (its certificate is unknown)")
	end
	println(io)

	println(io, "=== 8. Repeat it by hand ===")
	nf = isempty(netrc) ? "%USERPROFILE%\\.netrc" : netrc
	println(io, "a) Windows command prompt (curl.exe comes with Windows 10 and 11). A good answer ends with \"HTTP/1.1 206\";")
	println(io, "   401 = the login was refused:")
	println(io, "   curl.exe -v -L --netrc-file \"$(nf)\" -c \"%TEMP%\\urs_test_cookies\" -b \"%TEMP%\\urs_test_cookies\" -r 0-1023 -o NUL \"$(url)\"")
	println(io)
	gi = _gdaldiag_gdalinfo()
	println(io, "b) GDAL alone, iGMT's own gdalinfo", isempty(gi) ? " (not found beside $(_gdal_lib()); use any gdalinfo)" : "", ":")
	cf = join(("--config $(k) \"$(v)\"" for (k, v) in e.config), " ")
	println(io, "   \"$(isempty(gi) ? "gdalinfo" : gi)\" --debug on --config CPL_CURL_VERBOSE YES $(cf) \"$(e.src)\"")
	println(io)
	println(io, "c) In iGMT's Julia console (this same report):")
	println(io, "   print(InteractiveGMT.gdal_open_diagnosis(\"$(url)\"))")
	return String(take!(io))
end

function _gdaldiag_netrc!(io::IO, path::String)
	if isempty(path)
		println(io, "No .netrc was given to GDAL (GDAL_HTTP_NETRC_FILE unset): curl looks in its own default place.")
		return
	end
	println(io, "path handed to GDAL: ", path, _gdaldiag_flags(path))
	if !isfile(path)
		println(io, "THE FILE DOES NOT EXIST at that path (as Julia sees it).")
		return
	end
	println(io, "exists: yes, $(filesize(path)) bytes, modified $(GMT.Dates.unix2datetime(mtime(path))) UTC")
	b = try read(path) catch err; println(io, "CANNOT BE READ: ", sprint(showerror, err)); return end
	if length(b) >= 3 && b[1:3] == UInt8[0xef, 0xbb, 0xbf]
		println(io, "ENCODING: starts with a UTF-8 byte-order mark (BOM) <-- curl does not skip it: the first 'machine' is unreadable")
	elseif length(b) >= 2 && (b[1:2] == UInt8[0xff, 0xfe] || b[1:2] == UInt8[0xfe, 0xff])
		println(io, "ENCODING: UTF-16 (saved as 'Unicode' by an editor) <-- curl cannot read it at all")
	end
	any(x -> x >= 0x80, b) && println(io, "the file holds NON-ASCII bytes <-- curl reads them as-is; a non-ASCII password may not match")
	occursin('\r', String(copy(b))) && println(io, "line ends: Windows (CR LF) — fine")
	ents = try _rs_netrc_read(path) catch err; println(io, "could not be parsed: ", sprint(showerror, err)); return end
	println(io, "entries: ", isempty(ents) ? "(none)" : join((m for (m, _) in ents), ", "))
	urs = [kv for (m, kv) in ents if m == _RS_URS]
	if isempty(urs)
		println(io, "NO 'machine $(_RS_URS)' ENTRY <-- the Earthdata login is not in this file")
	else
		length(urs) > 1 && println(io, "$(length(urs)) entries for $(_RS_URS): curl uses the FIRST")
		d = Dict{String,String}(urs[1])
		lg, pw = get(d, "login", ""), get(d, "password", "")
		println(io, "$(_RS_URS): login \"$(lg)\", password of $(length(pw)) characters",
		        isempty(pw) ? "  <-- EMPTY" : "",
		        any(c -> c in "#\"'\\", pw) ? "  <-- has # \" ' or \\, which some netrc readers take as comment/quote/escape" : "",
		        _gdaldiag_ascii(pw) ? "" : "  <-- NON-ASCII characters")
	end
	Sys.iswindows() && isfile(joinpath(dirname(path), "_netrc")) &&
		println(io, "there is ALSO a _netrc beside it (only used when no file is named)")
end

function _gdaldiag_cookie!(io::IO, path::String)
	if isempty(path)
		println(io, "No cookie file was given to GDAL.")
		return
	end
	println(io, "path handed to GDAL: ", path, _gdaldiag_flags(path))
	d = dirname(path)
	println(io, "its folder exists: ", _gdaldiag_yes(isdir(d)))
	if isfile(path)
		println(io, "exists: yes, $(filesize(path)) bytes, modified $(GMT.Dates.unix2datetime(mtime(path))) UTC")
	else
		println(io, "does not exist yet (curl creates it after a first successful login)")
	end
	had = isfile(path)
	w = try (open(path, "a") do f; end; true) catch; false end
	(w && !had) && try rm(path) catch end             # the probe leaves nothing behind
	println(io, "can be written: ", _gdaldiag_yes(w), w ? "" : "  <-- curl cannot keep the Earthdata session cookie")
end

# GDAL error/debug messages of THIS thread go here while a test runs.
const _GDALDIAG_LOG = String[]
function _gdaldiag_handler(cls::Cint, no::Cint, msg::Cstring)::Cvoid
	try
		s = msg == C_NULL ? "" : unsafe_string(msg)
		length(_GDALDIAG_LOG) < 4000 && push!(_GDALDIAG_LOG, (cls == 1 ? "debug: " : cls >= 3 ? "ERROR $(no): " : "warning: ") * s)
	catch
	end
	return nothing
end

# The thread-local GDAL configuration of a read, set for `f()` only.
function _gdal_with_config(f::F, opts::Vector{Pair{String,String}}) where {F}
	for (k, v) in opts
		ccall((:CPLSetThreadLocalConfigOption, GMT.Gdal.libgdal),Cvoid, (Cstring, Cstring), k, v)
	end
	try
		return f()
	finally
		for (k, _) in opts
			ccall((:CPLSetThreadLocalConfigOption, GMT.Gdal.libgdal),Cvoid, (Cstring, Ptr{Cchar}), k, C_NULL)
		end
	end
end

function _gdaldiag_test_gdal!(io::IO, src::String, config::Vector{Pair{String,String}})::Bool
	empty!(_GDALDIAG_LOG)
	ok = false
	opts = vcat(config, ["CPL_DEBUG" => "ON", "CPL_CURL_VERBOSE" => "YES"])
	h = @cfunction(_gdaldiag_handler, Cvoid, (Cint, Cint, Cstring))
	try
		ccall((:VSICurlClearCache, GMT.Gdal.libgdal),Cvoid, ())       # a cached failure would not be asked again
	catch
	end
	ccall((:CPLPushErrorHandler, GMT.Gdal.libgdal),Cvoid, (Ptr{Cvoid},), h)
	try
		ccall((:CPLSetCurrentErrorHandlerCatchDebug, GMT.Gdal.libgdal),Cvoid, (Cint,), 1)
	catch
	end
	t0 = time()
	try
		_gdal_with_config(opts) do
			ds = try _gdal_open_remote(src, config) catch; C_NULL end
			ok = ds != C_NULL
			ok && GMT.Gdal.GDALClose(ds)
		end
	finally
		ccall((:CPLPopErrorHandler, GMT.Gdal.libgdal),Cvoid, ())
	end
	println(io, "result: ", ok ? "OPENED" : "FAILED again", " after $(round(time() - t0, digits = 1)) s")
	lines = copy(_GDALDIAG_LOG)
	if isempty(lines)
		println(io, "(GDAL recorded nothing)")
	else
		for l in lines, x in split(_gdaldiag_redact(l), r"\r?\n")
			isempty(strip(x)) || println(io, "  ", rstrip(x))
		end
		any(l -> occursin(r"(?i)curl|HTTP/", l), lines) ||
			println(io, "(no HTTP lines: this GDAL writes curl's conversation to the console, not to its log)")
	end
	return ok
end

function _gdaldiag_test_julia!(io::IO, url::String, netrc::String)::Bool
	lines = String[]
	dbg = (type, msg) -> (type in ("TEXT", "HEADER IN", "HEADER OUT") && length(lines) < 2000 &&
	                      push!(lines, rpad(type, 10) * " " * rstrip(_gdaldiag_redact(msg))))
	C = Downloads.Curl
	dl = Downloads.Downloader()
	dl.easy_hook = (easy, info) -> begin
		C.setopt(easy, C.CURLOPT_NETRC, 1)                      # CURL_NETRC_OPTIONAL
		isempty(netrc) || C.setopt(easy, C.CURLOPT_NETRC_FILE, netrc)
		C.setopt(easy, C.CURLOPT_COOKIEFILE, "")                 # cookies kept in memory across the redirects
	end
	t0 = time()
	r = try
		Downloads.request(url; method = "GET", headers = ["Range" => "bytes=0-1023"], output = devnull,
		                  timeout = 60, throw = false, debug = dbg, downloader = dl)
	catch err
		err
	end
	ok = false
	if r isa Downloads.Response
		ok = r.status in (200, 206)
		println(io, "result: HTTP $(r.status) $(r.message) after $(round(time() - t0, digits = 1)) s — ", ok ? "READ" : "NOT read")
		println(io, "final address: ", _gdaldiag_redact(r.url))
	else
		println(io, "result: no answer — ", _gdaldiag_redact(sprint(showerror, r)))
	end
	for l in lines, x in split(l, r"\r?\n")
		isempty(strip(x)) || println(io, "  ", rstrip(x))
	end
	return ok
end

function _gdaldiag_gdalinfo()::String
	d = dirname(String(_gdal_lib()))
	for n in ("gdalinfo.exe", "gdalinfo")
		p = joinpath(d, n)
		isfile(p) && return p
	end
	return ""
end

"""
    _gdal_open_report!(scene, e::GdalOpenError)

Open the diagnosis of `e` (`gdal_open_diagnosis`) in a read-only text window of `scene`, under the
app's busy notice while the live tests run. When the viewer has no such window (an older DLL), the
report goes to the Messages log instead. Never throws: it runs while another failure is reported.
"""
function _gdal_open_report!(scene::Ptr{Cvoid}, e::GdalOpenError)
	txt = try
		ccall(_fn(:gmtvtk_progress_show_async), Cint, (Cint, Cstring), Cint(100), "GDAL could not open the file: finding out why…")
		try
			gdal_open_diagnosis(e)
		finally
			ccall(_fn(:gmtvtk_progress_close), Cvoid, ())
		end
	catch err
		"The diagnosis itself failed: $(sprint(showerror, err))\n\n$(sprint(showerror, e))"
	end
	try
		p = get(_LIB_FNS, :gmtvtk_show_text_h, C_NULL)
		if p != C_NULL
			ccall(p, Cint, (Ptr{Cvoid}, Cstring, Cstring), scene, "GDAL could not open a remote file — diagnosis", txt)
		else
			ccall(_fn(:gmtvtk_log_error), Cvoid, (Ptr{Cvoid}, Cstring), scene, txt)
		end
	catch
	end
	return nothing
end
