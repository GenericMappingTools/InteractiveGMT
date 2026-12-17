# Landsat scenes

*Satellite → Landsat scenes…*

The Landsat scenes (Landsat 4-5, 7, 8 and 9, USGS Collection 2) found over a region, in a period and
under a cloud limit. Each scene comes with its browse picture. You can download the whole scene, or
only the bands you tick, cut to your region, as one band cube shown in the window.

Two sources serve the same USGS archive:

* **Microsoft Planetary Computer**: the Collection 2 **Level-2** files (surface reflectance and
  surface temperature), the whole globe, with **no account**.
* **USGS EarthExplorer**: the same archive plus **Level-1** and the whole-scene `.tar`, through
  USGS's M2M service. It needs a USGS account (see [The account](#The-account)).

What to do with the bands afterwards (calibration, spectral indices, true colour) is in
[Spectral indices and Band cube](74f-remote-sensing.md) and the tutorial
[Landsat bands to NDVI](74g-remote-sensing-tutorial.md).

## Search

* **Region**: W/E/S/N in degrees. A window that already shows something fills it on opening.
  **Window limits** does it again. **Draw rectangle**: click two opposite corners on the window's
  map (a Base Map, a Tiles Tool mosaic, a grid — whatever its projection) and the Region becomes
  that rectangle in degrees; press it again to cancel. **Geocoder…** opens the
  [Geocoder](71c-geocoder.md) linked to this dialog: type a place name, press **Find**, and its
  bounding box fills the Region.
* **Source**: Planetary Computer or USGS EarthExplorer, as above.
* **Product**:
    * **Level-2**: surface reflectance (the `SR` bands) and surface temperature (the `ST` band),
      corrected for the atmosphere by USGS.
    * **Level-1**: top-of-atmosphere digital numbers, with the 15 m panchromatic band and both
      thermal bands (USGS EarthExplorer only).

  A scene is about 185 x 180 km, in 30 m pixels.
* **From / To**: the period, both days included (UTC).
* **Clouds**: the largest cloud cover accepted, in percent of the whole scene (the scene's own
  figure, not computed over your region). 100 keeps every scene.

**Find the scenes** lists the scenes newest first: date, satellite (LC08, LC09, LE07, LT05...),
WRS-2 path/row and cloud cover. It draws each scene's footprint. In an empty window the footprints
are drawn over a map with coastlines made for them. A new search replaces the previous footprints.

To choose a scene, pick it in the **Scene** list, or click inside its footprint in the window.
Clicking the same place again steps to the next scene that covers it. A footprint's own menu item
*Choose this scene (Landsat)* does the same. The chosen scene's footprint is highlighted and its
browse picture appears in **Browse picture**, so the clouds and the coverage can be judged before
downloading.

Clicks in the window choose scenes only while you are searching. Once **Download the bands and show
the cube** has put data in the window, a click is an ordinary click again. The next **Find the
scenes** turns scene picking back on.

## Quicklooks 3-D

**Quicklooks 3-D** lays the browse picture of every scene found on the ground it covers, one level
per pass (the rows of one path on one day side by side), oldest at the bottom, newest on top, in a
3-D view of the window. The parts with no data are see-through. Drag the knob of the axis at the
map's upper-left corner to hide the levels above it. Click a picture to choose its scene.

Press **Quicklooks 3-D** again to remove the stack and go back to the view the window had before.
The stack is also removed when the bands are put in the window, so the data never opens under
floating pictures.

## Download

* **Folder**: where everything goes (made if it does not exist): a whole scene, single bands in a
  sub-folder named for the scene, browse pictures in `quicklooks`. A file already there is not
  downloaded again; a scene whose whole product is already in the folder is marked *(on disk)* in
  the list.
* **Download the whole scene**: every band plus its metadata. Planetary Computer: every file, one by
  one, no account. USGS: the `.tar`, with the login of the **Account** tab.

The bands are stored as USGS delivers them, in digital numbers:

* Level-2 reflectance = DN x 0.0000275 - 0.2, valid for DN > 0 only: DN = 0 is no-data (it would give -0.2)
  and saturated pixels exceed 1. *Landsat calibration* sets those to NaN; use it rather than the bare formula.
* Level-2 surface temperature (kelvin) = DN x 0.00341802 + 149
* Level-1: the MTL file of the scene has the factors to radiance and reflectance.

`QA_PIXEL` flags clouds, cloud shadow, water and snow.

## Bands

The band boxes list the bands the chosen product really has (for Level-2: SR B1 to SR B7, ST B10,
QA PIXEL, QA RADSAT, QA AEROSOL).

**Cut to the region** downloads only the Region of the Search tab, converted to the scene's own UTM
system: GDAL reads just that window of each band's cloud-optimised GeoTIFF over the internet, never
the whole file. Unticked, the whole scene is downloaded (about 80 MB per band, 7700 x 7800 pixels).

**Download the bands and show the cube** gets the ticked bands of the chosen scene (a band file
already in the folder is not downloaded again), cuts them to the region and puts the 30 m bands in
ONE band cube, a GeoTIFF in the scene's UTM system written beside the band files. The cube is named
with the shortest name that tells the scene apart plus `_cube`: `LC09_L2SP_203034_20261031_cube.tiff`
(sensor and satellite, level, path/row, day). Getting the bands of the same scene again makes the
cube afresh under the same name and replaces that file and its layers in the window: a scene never
has two cubes, and the window never shows the same cube twice.

The 15 m panchromatic band and the 8-bit quality layers that cannot be layers of the 30 m cube
(QA AEROSOL) are shown as grids of their own.

## The bands in the window

The cube opens like any multi-band file: band 1 is shown, and its Scene Objects group lists a
**file** row (the `.tiff`; **Load file** opens it again) and one **band** row per band. The bands
are not in memory, they are in the file: **Load band** reads one and adds it to the window as a
layer of its own. *Image → Load Bands* makes colour compositions from the same file, added beside the
bands, never replacing them.

## The account

Only USGS EarthExplorer needs one, and only for Level-1 and the whole-scene `.tar`: the Planetary
Computer serves the Level-2 files to anyone.

* **User**: your ERS (USGS EarthExplorer) user name.
  [Register here](https://ers.cr.usgs.gov/register) if you have none.
* **Token**: an M2M *application token*, made on your ERS profile. It is not your password.
  Searching works with the user name and token; downloading also needs M2M download access,
  requested once on your ERS profile (*Request Access*).
* **Save USGS login** writes both to the `machine m2m.cr.usgs.gov` entry of `~/.netrc`. Every
  other entry of the file is kept. Without saving, the two boxes are used for this session only.

## Where the work happens

The dialog is `deps/ui/remotes_landsat.ui`, run by the generic Remote sensing dialog
(`RemoteSDialog`). The search, footprints, browse pictures, quicklook stack and band download are in
`src/landsat.jl`.
