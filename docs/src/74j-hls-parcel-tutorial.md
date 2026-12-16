# Tutorial: one field through the year (HLS)

*Satellite → Remote sensing → HLS time series…* — this tutorial follows [Tutorial: HLS time
series](74e-hls-tutorial.md), whose Example 2 follows a whole 9 × 8 km region through a year. Here the
same year is followed over **one field**: a centre pivot near Ferreira do Alentejo, delimited by the
polygon file `parcela.dat`. Reference for every field of the dialog: [HLS time series](74d-hls.md).

## The parcel

`parcela.dat` is a plain GMT table: the polygon's vertices, in metres, in UTM zone 29 N — and the
coordinate system written in its header, so that any program reading it knows what the numbers are:

```
> "+proj=utm +zone=29 +datum=WGS84 +units=m +no_defs"
578787.646503	4209365.671078
578921.483932	4209650.075614
579256.077505	4209666.805293
579389.914934	4209482.778828
579339.725898	4209181.644612
579122.240076	4209131.455577
578854.565217	4209198.374291
578787.646503	4209365.671078
```

Eight vertices around a field about 600 m across. To see where it is, drop the file (or *File → Open*
it) onto the window of the first tutorial's Example 2: it lands as a line on top of the NDVI map, inside
that map's axes. Here on the layer of 1 August 2026, in the south of the region:

![The parcel on the region's NDVI map, 1 August 2026](assets/hls_parcel_region.png)

It sits inside a dark red disk — a centre pivot, green in the dry landscape of early August, with two
more pivots beside it.

## Step 1 — The series over the parcel only

In the HLS dialog, press **...** beside **Field polygon** and pick `parcela.dat`. Its CRS is read from
the header and the vertices are converted to longitude/latitude: the four limits become the parcel's
box, W −8.10228, E −8.09541, S 38.02643, N 38.03125. Keep the rest as in Example 2: **From**
2025-11-01, **To** 2026-11-10, **Index** *NDVI*, both cloud limits at 80 %. **Get the series**.

**85 clear dates**, against 73 for the whole region over the same year. The clear share that keeps or
drops a date is now measured over the field's own pixels: a cloud anywhere else in the region no longer
costs a date.

Each layer of the cube holds only the pixels whose **centre** falls inside the polygon; the rest are
empty (NaN, white). The mean of each date is taken over those pixels alone, so the field's edges — the
track around it, the neighbouring field — no longer pull its value. Here the layer of 2 July 2026, the
new crop coming up:

![The parcel's pixels on 2 July 2026, the polygon on top](assets/hls_parcel_pixels.png)

## Step 2 — The curve in the X,Y tool

As for the region: in **Scene Objects**, the cube's group has a row **Time series (85 dates)**; click it
and choose **Plot in the X,Y tool**:

![The parcel's year in the X,Y tool](assets/hls_parcel_xy.png)

## Step 3 — Reading the field from its curve

Side by side with the region's mean (the first tutorial's curve):

![Mean NDVI of the region and of the parcel](assets/hls_parcel_cmp.png)

The region drifts between 0.38 and 0.64; the parcel goes from 0.23 to 0.92, twice:

- **November to February — a winter crop, green and dense**: 0.84 on 11 November, then 0.89–0.92 until
  late February, while the region climbs from 0.45 to 0.60.
- **4 March (0.64)**: the hazy date the first tutorial already pointed at — the region dips with it.
- **Late March to early April — a cut**: from 0.91 on 13 March down to 0.55–0.62 between 24 March and
  5 April, then back up to 0.82 on 18 April. A crop that loses its green leaves and grows them back within
  three weeks looks like a forage crop mown once (the data say *cut and regrew*; what crop it is, the
  farmer knows).
- **Late April to May — harvest**: 0.80 on 23 April, 0.42 on 15 May, 0.25 on 28 May. Then bare ground or
  stubble, 0.23–0.33, until 19 June.
- **July and August — a summer crop under irrigation**: 0.61 on 2 July, 0.89 by 18 July, 0.82–0.90 through
  August. In the same weeks the region's mean is flat at 0.38–0.42: the dry-farmed land is straw. Only
  water makes this second crop.
- **September — second harvest**: 0.77 on 13 September, 0.29 on 17 September. Bare until 25 October.
- **End of October**: 0.64 on 31 October, 0.79 on 4 November — the next winter crop is up.

Two crops in one year, and a cut in between: the region's curve hides all of it. That is the reason to
work on the field, not the box around it.

The comparison figure was drawn from Julia with the function the dialog runs:

```julia
using InteractiveGMT, GMT
const RS = InteractiveGMT.RemoteS
yr  = (from = "2025-11-01", to = "2026-11-10", index = "NDVI")
Sr  = RS.hls_series([-8.16, -8.06, 38.02, 38.09]; yr...)
Sp  = RS.hls_series(; polygon = gmtread("C:/v/DRstress/2026/parcela.dat"), yr...)
basemap(region = (2025.83, 2026.88, 0.2, 1.0), figsize = (14, 6), frame = (axes = :WSen,),
        xaxis = (annot = 0.1, label = "Year"), yaxis = (annot = 0.1, label = "Mean NDVI"))
plot!(yeardecimal.(Sr.time), Sr.mean, pen = (0.75, :gray50))
plot!(yeardecimal.(Sp.time), Sp.mean, pen = (0.75, :seagreen))
plot!(yeardecimal.(Sr.time), Sr.mean, marker = :circle, ms = 0.12, fill = :gray40, label = "Region (9 x 8 km)")
plot!(yeardecimal.(Sp.time), Sp.mean, marker = :circle, ms = 0.15, fill = :seagreen,
      label = "Parcel (centre pivot)", legend = (pos = :BL, box = :none), show = true)
```

## Making your own parcel polygon

Any closed polygon will do; the dialog takes it in three ways.

### In iGMT, drawn on the map

1. Open a window that shows the place: the NDVI cube of the first tutorial, a Landsat or Sentinel-2
   image, or a background from the Tiles Tool or the streaming Earth.
2. *Draw → Polygon*: left-click each vertex along the field's edge (right-click undoes the last one),
   double-click to close it. For a centre pivot, *Draw → Circle* is quicker: click the centre, then a point
   on the edge. A polygon already drawn can be reshaped: double-click it to edit its vertices.
3. Use it directly: in the HLS dialog, press **Pick in window** beside **Field polygon** and click the
   polygon. No file is needed; the box shows the polygon's Scene Objects name.
4. Or keep it for later: right-click the polygon → **Save polygon…**. Choose **GeoPackage (.gpkg)** (the
   default): it stores the coordinate system with the vertices, so the file is read correctly in any
   window, by any program. A plain GMT table (*.txt* / *.dat*) works
   too: iGMT writes the window's coordinate system in its first header line, `> "+proj=…"`, exactly as in
   `parcela.dat` above, and reads that line back as the table's CRS.

### In Google Earth

1. In Google Earth Pro, fly to the field.
2. *Add → Polygon* (or the **Add Polygon** button of the toolbar). Give it a name, then click each vertex
   around the field in the map; in the *Style, Color* tab you can make it unfilled to see the field
   through it. **OK**.
3. In the *Places* panel, right-click the new polygon → **Save Place As…** → *Kmz* (or *Kml*).
4. In the HLS dialog, press **...** beside **Field polygon** and pick that file. Google Earth writes
   longitudes and latitudes (WGS84), which the dialog reads as they are. (The
   [dam-lake tutorial](74i-hls-dam-tutorial.md) uses a polygon made exactly this way, `roxo.kmz`.)

### Any other GIS file

GeoJSON, a shapefile, a GeoPackage, a KML from any source — through the same **...** button. A file in a
projected system is converted with its own CRS; a file with several polygons uses all of them (their
union).
