# globestream.jl — the VIEW -> TILES half of the streaming globe (GE_REPLACEMENT_PLAN.md, phase A2).
#
# Pure functions, no window, no network: given where the globe is looked at and how big it is on screen,
# say WHICH tiles are needed. The fetcher (governed, cache-first) and the patch display come after; this
# part decides the level of detail and is testable on its own.
#
# The globe view is a PARALLEL camera on a sphere, so the whole view is described by three numbers: the
# point looked at (lon0, lat0) and `ppd`, screen pixels per degree of arc at that point. Nothing here
# computes a projection beyond what is needed to ask "how big would this tile be on screen".
#
# A tile is wanted at the level where one of its pixels is about one screen pixel (screen-space error):
#   needed px/deg  = ppd * foreshortening   (a tile near the limb is seen edge-on: cos of its angular
#                                            distance from the view centre, floored)
#   tile px/deg    = tilepx / (degrees of arc the tile spans in latitude)
# A tile too coarse is split into its four children, as long as it is inside the visible cap; the total
# is capped (`maxtiles`), coarsening the far field first, never dropping the centre.
#
# Two tilings: :plate (Google Earth's plate carree quadtree, root spans -180..180 in BOTH lon and lat, row
# counted from the SOUTH) and :mercator (Web Mercator, row counted from the NORTH, ±85.0511 lat).

const _GS_LIMB_FLOOR = 0.15
const _GS_DETAIL = 1.0        # a tile is split as soon as it would be magnified: texels never bigger than screen pixels (0.7 = 1.4x blurrier, halves the tiles: tried, too soft)

# The flat 2-D map: the view is a RECTANGLE in (lon * xfac, lat), half-sizes `hw` (in lon*xfac degrees) and
# `hh` (lat degrees), centred on (lon0, lat0). (distance from the centre to the tile's box in those units,
# 1.0 when the box lies wholly outside the rectangle else 0.0).
function _gs_flat_near(lon0, lat0, xf, hw, hh, W, E, S, N)::Tuple{Float64, Float64}
	dx = max(W - lon0, 0.0, lon0 - E) * xf
	dy = max(S - lat0, 0.0, lat0 - N)
	return hypot(dx, dy), (dx > hw || dy > hh) ? 1.0 : 0.0
end

# Great-circle distance in degrees.
function _gs_dist(lon1, lat1, lon2, lat2)::Float64
	p1 = deg2rad(lat1);  p2 = deg2rad(lat2);  dl = deg2rad(lon2 - lon1)
	c = sin(p1) * sin(p2) + cos(p1) * cos(p2) * cos(dl)
	return rad2deg(acos(clamp(c, -1.0, 1.0)))
end

# Bounds (W, E, S, N) of tile (level L, row, col) of `scheme`.
function _gs_bounds(scheme::Symbol, L::Int, row::Int, col::Int)
	n = 1 << L
	d = 360 / n
	W = col * d - 180;  E = W + d
	if scheme === :plate
		S = row * d - 180;  N = S + d
	else
		lat(y) = rad2deg(atan(sinh(pi * (1 - 2 * y / n))))
		N = lat(row);  S = lat(row + 1)
	end
	return W, E, S, N
end

# Lower bound on the distance from the view centre to the tile's box: the centre clamped into the box
# (the longitude taken on the branch nearest to lon0), less a margin for the box's own curvature.
function _gs_near(lon0, lat0, W, E, S, N)::Float64
	lo = lon0
	while lo < W - 180
		lo += 360
	end
	while lo > E + 180
		lo -= 360
	end
	cx = clamp(lo, W, E);  cy = clamp(lat0, max(S, -90.0), min(N, 90.0))
	d = _gs_dist(lon0, lat0, cx, cy)
	return max(0.0, d - 0.1 * max(E - W, N - S))
end

# Does tile W/E/S/N touch the screen rectangle (`w` x `h` px, centred on the view centre)? The globe is seen
# orthographically: a point at (lon, lat) lands at `Rpx` * (cos(lat) sin(dlon), cos(lat0) sin(lat) - sin(lat0) cos(lat)
# cos(dlon)) east/north of the centre, then turned by where north points on the screen, `north` = (nx, ny).
# A 7x7 sample of the box; those past the horizon are dropped; the tile touches when the box round the rest does.
function _gs_touches_screen(lon0, lat0, Rpx, north, w, h, W, E, S, N)::Bool
	(W <= lon0 <= E && S <= lat0 <= N) && return true
	nx, ny = north
	phi0 = deg2rad(lat0);  sp0 = sin(phi0);  cp0 = cos(phi0)
	xmin = ymin = Inf;  xmax = ymax = -Inf
	for i in 0:6, j in 0:6
		lo = W + (E - W) * i / 6
		la = clamp(S + (N - S) * j / 6, -90.0, 90.0)
		phi = deg2rad(la);  lam = deg2rad(lo - lon0)
		(sp0 * sin(phi) + cp0 * cos(phi) * cos(lam)) > 0 || continue          # beyond the horizon
		xe = Rpx * cos(phi) * sin(lam)
		yn = Rpx * (cp0 * sin(phi) - sp0 * cos(phi) * cos(lam))
		sx = xe * ny + yn * nx;  sy = -xe * nx + yn * ny
		xmin = min(xmin, sx);  xmax = max(xmax, sx);  ymin = min(ymin, sy);  ymax = max(ymax, sy)
	end
	xmax < xmin && return false
	return xmax >= -w / 2 && xmin <= w / 2 && ymax >= -h / 2 && ymin <= h / 2
end

"""
    globe_select_tiles(lon0, lat0, ppd, width, height; scheme=:plate, tilepx=256, maxlevel=20,
                       maxtiles=400, minlevel=0, flat_xfac=0, north=(0,1)) -> Vector{NamedTuple{(:level,:row,:col,:dist)}}

The tiles that cover a globe view centred on (`lon0`, `lat0`) with `ppd` screen pixels per degree of arc
at the centre, in a `width` x `height` pixel window, at the level of detail the screen needs. Nearest to the
centre first. `scheme` is `:plate` (Google Earth) or `:mercator`. The result never exceeds `maxtiles`.
"""
function globe_select_tiles(lon0::Real, lat0::Real, ppd::Real, width::Real, height::Real;
                            scheme::Symbol = :plate, tilepx::Int = 256, maxlevel::Int = 20,
                            maxtiles::Int = 400, minlevel::Int = 0, flat_xfac::Real = 0.0,
                            north::Tuple{Float64, Float64} = (0.0, 1.0))
	(scheme === :plate || scheme === :mercator) || error("globe_select_tiles: scheme must be :plate or :mercator")
	ppd > 0 || error("globe_select_tiles: ppd must be positive")
	flat = flat_xfac > 0                                        # the flat 2-D map: a rectangle in lon/lat, no horizon
	capr = min(90.0, 0.5 * hypot(width, height) / ppd)          # visible cap, degrees of arc from the centre
	Rpx = ppd * 180 / pi                                         # the globe's radius in pixels
	hw = 0.5 * width / ppd;  hh = 0.5 * height / ppd             # flat view half-size in (lon * xfac, lat) degrees
	lon0 = Float64(lon0);  lat0 = clamp(Float64(lat0), -90.0, 90.0)
	leaves = NamedTuple{(:level, :row, :col, :dist), Tuple{Int, Int, Int, Float64}}[]
	level_now = [(0, 0, 0)]
	for L in 0:maxlevel
		isempty(level_now) && break
		nxt = Tuple{Int, Int, Int}[]
		# Split candidates nearest-first, so a tile budget coarsens the far field, never the centre.
		ranked = sort!([(t, flat ? _gs_flat_near(lon0, lat0, flat_xfac, hw, hh, _gs_bounds(scheme, t[1], t[2], t[3])...) :
		                        (_gs_near(lon0, lat0, _gs_bounds(scheme, t[1], t[2], t[3])...), 0.0)) for t in level_now];
		               by = x -> x[2][1])
		for (k, (t, nr)) in enumerate(ranked)
			near, nrb = nr
			_, row, col = t
			W, E, S, N = _gs_bounds(scheme, L, row, col)
			(flat && nrb > 0) && continue                                         # outside the view rectangle
			(!flat && (near > capr || near > 90.0)) && continue                   # off screen / beyond the horizon
			(!flat && !_gs_touches_screen(lon0, lat0, Rpx, north, width, height, W, E, S, N)) && continue   # the screen is a RECTANGLE
			(scheme === :plate && (S >= 90 || N <= -90)) && continue              # the empty part of the plate root
			cx = 0.5 * (W + E);  cy = clamp(0.5 * (S + N), -90.0, 90.0)
			fore = flat ? 1.0 : max(cos(deg2rad(near)), _GS_LIMB_FLOOR)   # the tile's NEAREST part sets the detail (its centre may be edge-on)
			tile_ppd = tilepx / max(N - S, 1e-9)                                  # px per degree of latitude arc
			wants_split = L < maxlevel && (L < minlevel || tile_ppd < ppd * fore * _GS_DETAIL)
			# Splitting turns 1 tile into 4: only while the tiles already chosen, the ones still to be
			# looked at on this level (each at least one) and these 4 stay within the budget.
			room = length(leaves) + length(nxt) + (length(ranked) - k) + 4 <= maxtiles
			if wants_split && room
				for dr in 0:1, dc in 0:1
					push!(nxt, (L + 1, 2row + dr, 2col + dc))
				end
			else
				push!(leaves, (level = L, row = row, col = col, dist = _gs_dist(lon0, lat0, cx, cy)))   # order: by tile CENTRE
			end
		end
		level_now = nxt
	end
	sort!(leaves; by = t -> t.dist)
	length(leaves) > maxtiles && resize!(leaves, maxtiles)
	return leaves
end
