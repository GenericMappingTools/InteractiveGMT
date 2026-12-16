# Tutorial: HLS time series

*Satellite → Remote sensing → HLS time series…* — the **Tutorial** button at the bottom of the dialog
opens this page; the green **?** beside it opens the reference for every field, the
[HLS time series](74d-hls.md) page.

This tutorial follows the vegetation of a block of farmland through the seasons, using Landsat and
Sentinel-2 together. The place is the irrigated farmland around Ferreira do Alentejo, in southern
Portugal: dry-farmed cereals and pastures beside fields watered by centre pivots, which makes the
difference between the two kinds of field easy to see.

What you need: a free **NASA Earthdata** account. Open the dialog's **Account** tab, type the login
and the password, and press **Save login** — once, ever: the same login serves the MODIS scenes and
SWOT dialogs too.

## Example 1 — The last three months, every clear date as a layer of one cube

1. Open *Satellite → Remote sensing → HLS time series…* on an empty window.
2. **Region**: W −8.16, E −8.06, S 38.02, N 38.09 (about 9 × 8 km). Keep the default period (the
   last 90 days), **Index** *NDVI*, **Sensor** *Landsat 8/9 and Sentinel-2*, and the two cloud limits
   at 80 %.

   ![The dialog, filled in](assets/hls_dialog_filled.png)

3. Press **Get the series**. A progress bar follows the work: the search (NASA's catalogue found the
   region on MGRS tile T29SNC), the cloud masks of every date, then the red and NIR bands of the
   dates that are clear. Here it took about a minute.

   ![The series, listed in the dialog](assets/hls_dialog_series.png)

   24 dates out of the 90 days were at least 80 % clear over the region, a mix of Sentinel-2 (S30)
   and Landsat (L30) — a clear look every 3 to 4 days. Each one is listed with the mean NDVI of the
   region and how much of it was clear.

4. The series is now ONE cube in the window, one layer per date in time order, under one handle in
   Scene Objects named for the index, the tile and the period. The first date is showing, and a
   **layer slider** opens with it: step it to go from date to date — the window title names the
   date and satellite of the layer on screen. The cube's handle offers **Cube layers…** to bring the
   slider back if it was closed.

   ![NDVI on 4 November 2026](assets/hls_window.png)

   The map is in the tile's own UTM coordinates (metres), 30 m pixels. The dark red disks are
   centre-pivot fields, still green at the start of November, so most likely watered; the field
   mosaic in orange and green is irrigated and dry-farmed land in between; the blue patches (NDVI
   below 0) are farm reservoirs. Pixels a date's cloud mask flagged are left empty (NaN).

## Example 2 — A whole year, and what the curve says

Change **From** to 2025-11-01 and **To** to 2026-11-10 and press **Get the series** again. The
catalogue has 165 HLS scenes over the region in that year, cloudy or not; 73 of them were clear
enough (41 Sentinel-2, 32 Landsat), read in about 2.5 minutes. Their means, drawn against time:

![A year of mean NDVI over the region](assets/hls_series_plot.png)

- **November to March**: the autumn rains green the pastures and the winter cereals; NDVI climbs from
  0.45 to its peak, 0.64, at the end of March.
- **April and May**: the cereals ripen and are harvested, the pastures dry: NDVI falls from 0.58 in
  late April to 0.42 by early June.
- **June to November**: a long, flat 0.38–0.44. The dry-farmed land is bare or straw; what keeps the
  mean up is the irrigated fields — compare a centre pivot with its neighbours in any summer date of
  Example 1.
- **The dip on 4 March (0.38)**: one Sentinel-2 date far below the dates either side of it (0.60 and
  0.61), although its cloud mask called the region 100 % clear. No crop changes that much in a week:
  most likely thin cloud or haze the mask missed. Step the slider to that date's layer and compare it
  with its neighbours'.
  Leaving such a date out is the analyst's call; the dialog keeps every date the mask accepts.

Landsat and Sentinel-2 points fall on the same curve: that is what *harmonized* buys — the two
sensors' bands are adjusted to each other, so their dates can be mixed in one series.

### The same curve in the X,Y tool

The plot above was made with GMT (the code is further down), but the curve is one click away inside
iGMT. In **Scene Objects**, open the cube's group: under the cube is a row **Time series (73 dates)**.
Click it and choose **Plot in the X,Y tool**. The *X,Y Plot* window opens with two curves against the
date: the mean NDVI of the region (`ndvi_mean`) and the clear share of each date (`clear_fraction`,
1 = no pixel masked):

![The year's series in the X,Y tool](assets/hls_xy_year.png)

The X axis is a real date axis. Zoom on any stretch (the 4 March dip, the May fall) with the mouse, read
a point's date and value under the cursor, and use the X,Y tool's own menus — *File → Plot with
GMT.jl…* turns the page into a GMT script, the way the figure above was made. Asking for the plot again
brings back the same page, never a second copy.

**One field instead of the whole region**: the region mean mixes dry-farmed and irrigated land. The
companion tutorial [HLS: one field through the year](74j-hls-parcel-tutorial.md) runs the same year over a
single centre-pivot field and reads its crops from the curve.

## Keeping the results

The series is one cube, one layer per date, opened in the window with a slider to step through the
dates; no file per date is ever written. With **Save files** empty, nothing goes to disk: the cube and
the numbers (date, mean, clear share, satellite) live in memory. The numbers are the **Time series**
row under the cube in Scene Objects; click it for:

- **Show table** — the dates and their numbers in the Data Viewer;
- **Plot in the X,Y tool** — the mean and the clear share against the date (asking again brings back
  the same plot, never a second copy);
- **Save as…** — the same CSV a run writes.

Give a file name, e.g. `D:/hls/ferreira`, and run again: the cube is written as `ferreira.nc` (.nc is
added when no extension is given) and beside it `ferreira_series.csv` — the numbers behind the plot
above, ready for a spreadsheet. Give just a folder, e.g. `D:/hls`, and they are `cube.nc` and
`series.csv`. A name without a folder makes the dialog ask where.

**A movie of the dates**: the layer slider's **Make movie…** button (also in the cube handle's menu)
opens *Tools → Make movie* on its layers source — one frame per date.

The plot itself was drawn from Julia with the function the dialog runs:

```julia
using InteractiveGMT.RemoteS, GMT
S = hls_series([-8.16, -8.06, 38.02, 38.09]; from = "2025-11-01", to = "2026-11-10", index = "NDVI")
s2 = S.product .== "S30"
x = yeardecimal.(S.time)
basemap(region = (2025.85, 2026.88, 0.3, 0.7), figsize = (14, 6), frame = (axes = :WSen,),
        xaxis = (annot = 0.1, label = "Year"), yaxis = (annot = 0.1, label = "Mean NDVI of the region"))
plot!(x, S.mean, pen = (0.75, :gray50))
plot!(x[s2], S.mean[s2], marker = :circle, ms = 0.2, fill = :seagreen, label = "Sentinel-2 (S30)")
plot!(x[.!s2], S.mean[.!s2], marker = :square, ms = 0.2, fill = :orange, label = "Landsat (L30)",
      legend = (pos = :TR, box = :none), show = true)
```

## Try next

- **Ten times the pixels**: set **Sensor** to *Sentinel-2 L2A, 10 m (Earth Search, no login)* and run
  Example 1 again. The same fields at 10 m instead of 30 m (no account needed): nine pixels where HLS
  has one, so small fields and their edges come out.
- **One field only** (worked through in [HLS: one field through the year](74j-hls-parcel-tutorial.md)):
*Draw → Circle* (or *Polygon*) around a single centre pivot in the window, then
  **Pick in window** beside **Field polygon** and click it, and **Get the series**. Only the pivot's
  own pixels count, so its curve stays high all summer, unlike the region's. A field boundary file
  (GeoJSON, shapefile) goes in the same box through its **...** button.
- **True colour**: set **Index** to *RGB*. The clear dates arrive as one image element, stepped by
  the same layer slider (it shows no colour scale or palette: a picture has none), with the same
  **Make movie…**. Run an index (NDVI) in the same window too, and the slider drives whichever of the
  two you turn on in Scene Objects, each kept on its own date.
- **NDMI** (water in the leaves) over the same year: it drops as soon as a crop goes short of
  water, so the watered fields should stand apart from the rest through the summer.
- **NDWI** on the reservoirs: follow their water area through the summer as they are drawn down.
- **Sentinel-2 only** with **NDREI1**: the red-edge bands Landsat lacks, more sensitive to chlorophyll
  late in the season.
