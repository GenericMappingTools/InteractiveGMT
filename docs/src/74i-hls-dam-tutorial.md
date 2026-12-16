# Tutorial: the water of a dam lake, from the NIR band

*Satellite → Remote sensing → HLS time series…* — reference: [HLS time series](74d-hls.md); the first
HLS tutorial: [HLS time series](74e-hls-tutorial.md).

This tutorial measures the water surface of the **Roxo** reservoir (Aljustrel, Alentejo, southern
Portugal) through one year, from a single band: the near infrared (NIR). It builds a water mask with
the condition **NIR < 0.06**, traces the shore of the mask with **Digitize whites**, measures the area
inside it, and makes a movie of the lake's surface date by date.

What you need: a free **NASA Earthdata** account saved in the dialog's **Account** tab (see the first
HLS tutorial), and the area to work on, here a polygon around the lake in Google Earth's KMZ format,
`roxo.kmz`.

## Step 1 — The NIR band of every clear date

1. Open *Satellite → Remote sensing → HLS time series…* on an empty window.
2. **Field polygon**: press **...** and pick `roxo.kmz`. The polygon becomes the working area: the four
   limits fill with its box (W −8.091, E −7.978, S 37.892, N 37.970, about 10 × 8.7 km), and only the
   pixels inside it are read and counted.
3. **From** 2025-12-01, **To** 2026-11-30. **Index**: *NIR* — not an index: the NIR reflectance itself,
   one value per pixel and date (band B05 of Landsat, B8A of Sentinel-2; the dialog asks for the band by
   what it is). Keep **Sensor** *Landsat 8/9 and Sentinel-2* and both cloud limits at 80 %.
4. **Get the series**. Here it took about two minutes: 59 dates were at least 80 % clear over the
   polygon (a mix of Sentinel-2 S30 and Landsat L30), all on MGRS tile T29SNC.

The dates arrive as ONE cube, *NIR HLS T29SNC 2025-12-14…2026-11-29*, one layer per date, with its
layer slider. Step it to layer 9, **24 March 2026**, the lake at its fullest:

![NIR reflectance on 24 March 2026](assets/roxo_nir.png)

The lake is the dark blue branching shape: NIR reflectance close to 0. Everything around it — fields,
pastures, scrub, bare soil — is between 0.15 and 0.5. The white corners are outside the polygon (NaN).
Coordinates are the tile's UTM zone 29 N, in metres, 30 m pixels.

## Step 2 — Why NIR < 0.06 is water: the histogram

With the layer of 24 March on screen, *Image → Show Histogram → Grid*, bin width **0.01**. The
histogram of that layer opens in the X,Y tool:

![The histogram of the layer, as the X,Y tool shows it](assets/roxo_gui_hist.png)

Two populations, far apart:

![NIR histogram of two dates, and the threshold](assets/roxo_hist.png)

- **Water**, the narrow peak at 0.01–0.03. Water absorbs near-infrared light within its first
  centimetres, so almost nothing comes back to the sensor from a clear, deep water body.
- **Land**, the wide peak at 0.20–0.30 and its tail to 0.5. Green leaves scatter NIR strongly (the
  cell structure of the leaf), and dry soil and straw still reflect a good part of it.
- **The valley between them**, 0.06 to about 0.12, holds only a few hundred pixels per bin: shoreline
  pixels that are part water, part land (30 m pixels straddle the shore), and wet or flooded ground.

A threshold placed in that valley, right after the water peak ends, separates the two: **NIR < 0.06**.
The same valley is there on 18 August (orange), when the lake is smaller (its peak is lower) and the
land is drier and brighter (its peak moves right) — so the same number serves the whole year. On 24
March, 14 739 pixels are below 0.06; on 18 August, 9 694.

## Step 3 — The mask of the lake, for every date at once

*Grid Tools → Grid calculator…*. Double-click the cube's name in the list (it goes into the expression; the result will call it `A`), press
**<**, then **0**, **.**, **0**, **6**: the expression is *cube < 0.06*. A comparison gives a **mask**,
and because the expression uses a cube, a small **cube icon** box appears beside **Compute**: tick it,
so that the comparison is made on **every layer** of the cube, not only on the one showing. **Compute**.

The result, *A < 0.06 (3D)*, is a cube of 59 masks — white where the NIR is below 0.06, black elsewhere
— with its own layer slider, one mask per date, in the same window and on the same pixels.

## Step 4 — Digitize whites, and the area of the water

Step the mask's slider to 24 March. In **Scene Objects**, right-click the mask's row *A < 0.06 (3D)* and
choose **Digitize whites**. GDAL traces the boundary of every white region (holes included) and draws it
as a red line, a new row *A < 0.06 (3D) boundary*:

![The mask of 24 March and its digitized outline](assets/roxo_mask_digit.png)

The outline is a set of closed rings: the lake itself, a few islands inside it (holes), and a handful
of small farm ponds within the polygon. Its **Area under polygon…** has two answers:

- **right-click the boundary's row in Scene Objects** → *Area under polygon…*: every ring, the holes
  taken off — on 24 March **13.27 km²** (28 polygons, 3 holes). It is exactly the 14 739 pixels of the
  mask × 900 m²: the outline follows the pixel edges.
- **right-click ON the lake itself** in the window → *Area under polygon…*: that polygon only, minus its
  own islands — **13.11 km²**; the ponds are the 0.16 km² difference.

The window is in UTM metres, so the area comes in m² (*data units²*). Repeat at any date: step the
slider, **Digitize whites** again, **Area under polygon…**. On 18 August the lake measures 8.65 km², on
29 November 6.47 km².

## Step 5 — A year of water

The mask's area at every date (all the polygon's water, the count of mask pixels × 900 m²):

![Water area at each date](assets/roxo_area.png)

- **December to January**: the lake at 6–7 km², the level left by the dry season of 2025.
- **February**: the winter rains fill it; by 22 February it is at 13.5 km², and stays near that
  through March and early April — the reservoir full.
- **April to September**: irrigation and evaporation draw it down, from 13 to about 8 km².
- **October and November**: 6.4–6.8 km², back where the year started.

The points far below the curve are not the lake. On **4 March** the mask is empty: on that date the
whole region is brighter in NIR (the polygon's mean NIR is 0.32, against 0.21–0.22 on the dates either
side), the lake included — the water's NIR is 0.22, so most likely haze or thin cloud the cloud mask
missed (the same date stands out in the first HLS tutorial's NDVI curve). On several summer dates (30
May; 7, 17 and 19 June; 9, 22 and 27 July; 1 and 8 August — mostly Sentinel-2, Landsat's 27 July too)
the water itself reads 0.07–0.09 in NIR, above the threshold, so the mask misses part of it, while a date
a few days away (Landsat on 19 July: 10.2 km²) gives the lake again. The data alone do not tell which cause: haze, sun glint on the water, or algae at the surface (a
summer bloom raises the water's NIR) are all candidates. Step the NIR cube to those dates and compare
them with their neighbours; leaving such dates out is the analyst's call.

## Step 6 — The movie of the water surface

With the mask cube showing, its layer slider's **Make movie…** button (also in the mask handle's menu)
opens *Tools → Make movie* with **Cube layers** as the source, 1 to 59. Choose **Format** *webm*, a few
**Frames / s** (3 gives a year in 20 seconds), a **Movie file**, and **Make movie**:

```@raw html
<video src="../assets/roxo_masks.webm" controls loop muted width="520"></video>
```

([the movie file](assets/roxo_masks.webm))

The date in its corner comes from the Julia form of the same tool (below); the dialog's own **Label**
offers frame number, elapsed time or percent.

## From Julia

The numbers and the area plot above came from the function the dialog runs:

```julia
using InteractiveGMT, GMT
const RS = InteractiveGMT.RemoteS
poly = gmtread("/vsizip/C:/v/DRstress/2026/roxo.kmz")      # a KMZ is a zipped KML
S = RS.hls_series(; polygon = poly, from = "2025-12-01", to = "2026-11-30", index = "NIR")
area = [count(<(0.06), filter(!isnan, vec(S.cube.z[:, :, k]))) * 900 / 1e6 for k in eachindex(S.time)]
```

and the movie, with the date of each frame (the cube's layers are `S.time`, in order), from the window
holding the mask cube (`fig`):

```julia
using Dates
add_label!(fig; kind = :word, column = 1, justify = "TR", fontsize = 14, fill = :white)
movie(fig; frames = [(k, string(Date(S.time[k])), S.product[k]) for k in eachindex(S.time)],
      name = "roxo_masks", format = :webm, frame_rate = 3, clean = true) do fg, f
    set_layer!(fg, f.value[1])
end
```

## Try next

- **NDWI instead of NIR**: *Index* NDWI and the mask *cube > 0*. A ratio of two bands is less sensitive
  to haze than one band alone; compare its curve with this one on 4 March.
- **Only the lake**: draw a polygon tight around the reservoir (*Draw → Polygon*) and use it as the
  **Field polygon** (**Pick in window**): the farm ponds drop out of the count.
- **The other side**: *cube >= 0.06* gives the land, and its digitized outline the same shore.
