# Remote sensing: Spectral indices and Band cube

*Satellite → Remote sensing → Spectral indices…* and *Satellite → Remote sensing → Band cube (cut)…*
— the green **?** at the bottom of either dialog opens this page; the **Tutorial** button beside it
opens a worked example, [Tutorial: Landsat bands to NDVI and a water mask](74g-remote-sensing-tutorial.md).

Both tools work on a **band stack**: the bands of one satellite scene, one raster per band. A stack
comes in one of two shapes:

- a **.vrt** that points at the scene's own band files (one GeoTIFF per band, as USGS ships a Landsat
  scene) — nothing is copied, the .vrt only lists them;
- a **cube**: one multi-band GeoTIFF holding the bands themselves, cut to a region. *Band cube* makes
  one from a scene's band files.

## Band names

Wherever a tool lists the bands of a stack — the band pickers of every *Remote sensing* dialog, and the
rows in Scene Objects — a band goes by its real name, never "Layer 3":

- its **description**, when the file carries one. A cube made by *Band cube* does:
  `Band4 - Red [0.64-0.67]`;
- otherwise the **name of its file**, cut to the part that tells the bands apart: a .vrt of
  `LC08_L1TP_204033_20210728_20210804_02_T1_B2.TIF` … `_B5.TIF` lists `B2` … `B5`;
- and, for a scene whose sensor is recognised from its product name, the band's **role** after it:
  `B4 (red)`, `B5 (nir)`. Recognised are Landsat 8/9 OLI (`LC08_`, `LC09_`), Landsat 4/5/7 TM/ETM+
  (`LT04`, `LT05`, `LE07` — their bands are numbered differently), Sentinel-2 MSI (`S2A_`…, `MSIL2A`,
  tile names such as `T29SNC_…_B04_10m`) and HLS (`HLS.L30`, `HLS.S30`).

The role is what an index's band slots are filled by: NDVI's *red* slot takes `B4 (red)` on Landsat 8
and `B3 (red)` on Landsat 7, and never a band whose name merely contains the word (`B5 (redEdge1)`).

## Spectral indices

![The Spectral indices dialog, NDVI on a Landsat .vrt](assets/rs_indices_ndvi.png)

**File** — the band stack (a .vrt, a cube, any multi-band raster). Opened from a window that shows
one, it is already filled in.

**Index** — the index to compute. Picking one names its band slots below and fills them. Every
formula is written for reflectance (ρ, 0 to 1); see *Reflectance* below for when the bands are one:

**Vegetation**

| Index | Name | Formula | What it shows | Source |
|:------|:-----|:--------|:--------------|:-------|
| NDVI  | Normalized difference vegetation index | (ρnir − ρred) / (ρnir + ρred) | green vegetation, −1 to 1: water < 0, bare soil ≈ 0.1–0.2, dense vegetation > 0.6 | Rouse et al. 1974 |
| EVI   | Enhanced vegetation index | 2.5 (ρnir − ρred) / (ρnir + 6 ρred − 7.5 ρblue + 1) | like NDVI, but does not saturate over dense canopies; the blue band corrects for aerosols | Huete et al. 2002 |
| EVI2  | Two-band enhanced vegetation index | 2.5 (ρnir − ρred) / (ρnir + 2.4 ρred + 1) | EVI without the blue band, for sensors that lack it | Jiang et al. 2008 |
| SAVI  | Soil adjusted vegetation index | (1 + L)(ρnir − ρred) / (ρnir + ρred + L), L = 0.5 | sparse vegetation: removes most of the soil's brightness | Huete 1988 |
| MSAVI | Modified soil adjusted vegetation index | (2ρnir + 1 − √((2ρnir + 1)² − 8(ρnir − ρred))) / 2 | SAVI with L adapted to each pixel, no constant to choose | Qi et al. 1994 |
| SATVI | Soil adjusted total vegetation index | (1 + L)(ρswir1 − ρred) / (ρswir1 + ρred + L) − ρswir2 / 2, L = 0.5 | green AND dry (senescent) vegetation, for rangelands | Marsett et al. 2006 |
| SLAVI | Specific leaf area vegetation index | ρnir / (ρred + ρswir2) | leaf area per unit of leaf mass | Lymburner et al. 2000 |
| GNDVI | Green normalized difference vegetation index | (ρnir − ρgreen) / (ρnir + ρgreen) | chlorophyll: more sensitive to it than NDVI | Gitelson et al. 1996 |

**Vegetation from a colour (RGB) picture** — they need only red, green and blue, so they work on a
drone or camera image too:

| Index | Name | Formula | What it shows | Source |
|:------|:-----|:--------|:--------------|:-------|
| GLI   | Green leaf index | (2ρgreen − ρred − ρblue) / (2ρgreen + ρred + ρblue) | green leaves against soil, −1 to 1 | Louhaichi et al. 2001 |
| TGI   | Triangular greenness index | ρgreen − 0.39 ρred − 0.61 ρblue | leaf chlorophyll | Hunt et al. 2013 |
| VARI  | Visible atmospherically resistant index | (ρgreen − ρred) / (ρgreen + ρred − ρblue) | vegetation fraction, little affected by the atmosphere | Gitelson et al. 2002 |

**Chlorophyll, from the red edge** — these need Sentinel-2: Landsat has no red-edge bands
(redEdge1 = B05 705 nm, redEdge2 = B06 740 nm, redEdge3 = B07 783 nm):

| Index | Name | Formula | What it shows | Source |
|:------|:-----|:--------|:--------------|:-------|
| CLG    | Green chlorophyll index | ρredEdge3 / ρgreen − 1 | canopy chlorophyll content | Gitelson et al. 2003 |
| CLRE   | Red-edge chlorophyll index | ρredEdge3 / ρredEdge1 − 1 | canopy chlorophyll content, does not saturate in dense crops | Gitelson et al. 2003; Clevers & Gitelson 2013 |
| MTCI   | MERIS terrestrial chlorophyll index | (ρredEdge2 − ρredEdge1) / (ρredEdge1 − ρred) | chlorophyll content | Dash & Curran 2004 |
| MCARI  | Modified chlorophyll absorption ratio index | ((ρredEdge1 − ρred) − 0.2 (ρredEdge1 − ρgreen)) · (ρredEdge1 / ρred) | depth of the chlorophyll absorption | Daughtry et al. 2000 |
| NDREI1 | Normalized difference red edge index | (ρredEdge2 − ρredEdge1) / (ρredEdge2 + ρredEdge1) | chlorophyll, in mid to late season crops | Gitelson & Merzlyak 1994 |
| NDREI2 | Normalized difference red edge index 2 | (ρredEdge3 − ρredEdge1) / (ρredEdge3 + ρredEdge1) | the same, with the longer red edge | Barnes et al. 2000 |

**Water, moisture and burns**

| Index | Name | Formula | What it shows | Source |
|:------|:-----|:--------|:--------------|:-------|
| NDWI  | Normalized difference water index | (ρgreen − ρnir) / (ρgreen + ρnir) | open water: > 0 on water, < 0 on land | McFeeters 1996 |
| NDWI2 | Normalized difference water index (Gao) | (ρnir − ρswir2) / (ρnir + ρswir2) | water held in leaves. Gao defined it at 1240 nm, a band neither Landsat nor Sentinel-2 has; with SWIR2 it gives the same values as NBRI | Gao 1996 |
| MNDWI | Modified normalized difference water index | (ρgreen − ρswir1) / (ρgreen + ρswir1) | open water, better than NDWI next to built-up land | Xu 2006 |
| NBRI  | Normalized burn ratio | (ρnir − ρswir2) / (ρnir + ρswir2) | burnt areas: low after a fire; before minus after (dNBR) maps severity | Key & Benson 2006 |
| NDMI  | Normalized difference moisture index | (ρnir − ρswir1) / (ρnir + ρswir1) | water content of the vegetation | Gao 1996; Wilson & Sader 2002 |

The bands: blue ≈ 490 nm, green ≈ 560 nm, red ≈ 660 nm, nir ≈ 840–865 nm, swir1 ≈ 1610 nm,
swir2 ≈ 2200 nm (Landsat 8/9: B2, B3, B4, B5, B6, B7; Sentinel-2: B02, B03, B04, B08, B11, B12).

Two entries at the end of the list are colour pictures, not indices. Each gives an RGB image with an
automatic histogram stretch, the same image *True color…* makes:

| Entry | Red channel | Green channel | Blue channel |
|:------|:------------|:--------------|:-------------|
| True color  | red | green | blue |
| False color | nir | red   | green |

In the false colour image, vegetation shows bright red, because healthy leaves reflect NIR strongly.
*Output* and *Reflectance* do not apply to these two and are greyed out.

**Bands the index takes** — one picker per band the index needs, labelled with its role. Each is
pre-selected by the wavelength its band name states (`B5 near infrared 865 nm`, `Band6 - SWIR 1 [1.57-1.65]`:
nir = 800–900 nm, swir1 = 1550–1750 nm, …), or else by its role word; change it when your stack
is ordered differently. Changing the *Output* never re-picks them — only a new file or a new index does.

**Reflectance (from the MTL)** — compute the index on reflectance instead of on the raw digital
numbers: each band is calibrated with the scene's **MTL**, the same calibration *Landsat calibration…*
applies. What the box computes, and what it says, follows the scene's level:

| Scene | The box reads | Each band becomes |
|:------|:--------------|:------------------|
| Level-1 (`…_L1TP_…_B4.TIF`) | Top of atmosphere reflectance (from the MTL) | DN x gain + offset, divided by sin(sun elevation) |
| Level-2 (`…_L2SP_…_SR_B4.TIF`) | Surface reflectance (from the MTL) | its surface reflectance, DN x 0.0000275 − 0.2 |

A Level-2 band has had the atmosphere removed already: it cannot give a top-of-atmosphere value, and
the dialog never calls its result one. It can be ticked only when the MTL is at hand, and is ticked by
default when it is:

- a .vrt of Landsat band files, with the scene's `…_MTL.txt` beside them;
- a cube made by *Band cube* from Landsat bands — it keeps the MTL in its own metadata, and with it
  the scene's level.

Indices are meant to be computed on reflectance: on raw numbers each band's own gain skews the ratio.

**Output** — what the index is turned into:

| Output | Result |
|:-------|:-------|
| Index values (grid) | the index itself, a grid (NDVI runs from −1 to 1) |
| Threshold: NaN below it (grid) | the same grid, every pixel below *Threshold* left empty |
| Mask (≥ threshold) | a black/white image: white where the index ≥ *Threshold* |
| Mask (< threshold) | the reverse: white where the index < *Threshold* |
| Classes (up to 3 separators) | an image of classes 0–3, cut at the *Class separators* |

**Threshold** — the index value that splits the pixels; used by the Threshold and the two Mask
outputs (greyed out otherwise). E.g. 0.2 for NDVI vegetation, 0 for an NDWI water mask.

**Class separators** — up to three increasing values, comma-separated; used by *Classes* only. With
`0.2, 0.4, 0.6`: below 0.2 → class 0, from 0.2 → 1, from 0.4 → 2, from 0.6 → 3 (bare, sparse, moderate,
dense vegetation for NDVI).

**Compute** — the result joins the window as a new layer of its own, with its own axes and colour bar,
named after the index, the calibration and the output: `NDVI TOA — stack` (Level-1),
`NDVI SR — lisbon_sr`, `NDWI SR mask ≥ 0.0 — lisbon_sr` (Level-2).
A pixel where any band the index takes has no data (the fill around a satellite swath, DN 0) has no
index either: it stays empty, it is never "NDVI 0".

## Band cube

![The Band cube dialog over a Landsat .vrt](assets/rs_cutcube.png)

Cuts the bands of one scene to a region and stacks them into one multi-band GeoTIFF, which then opens
in the window. Landsat bands get their descriptions (`Band4 - Red [0.64-0.67]`) and the scene's MTL is
kept in the cube's metadata, so *Spectral indices* and *Landsat calibration* can calibrate it later.

**Band files** — the band files, in the order they go into the cube. Only the **checked** ones are
used. Opened from a window that shows a .vrt, the list holds that .vrt's band files, all checked.
Otherwise, when this session already holds band files (any window; a file whose name ends in a band
number, `…_B4.TIF`, `…_B04_10m.jp2`, `….B8A.tif` — a DEM or a cube opened beside them is not one),
the dialog asks, as *Load Bands* does: **Use the N loaded bands** (they fill the list, all checked)
or **Pick band files…** (the **...** file picker).
- **...** adds files (several at once; press it again to add more, from another folder too). A file
  already listed is not added twice.
- **Drop** files from Explorer onto the list to add them, the same way.
- **Right-click** the list → *Add the bands loaded in this session*: the session's band files not
  yet listed are added; what is already there stays as it is.
- **Remove** a file: right-click it → *Remove <file>*, or select it and press **Delete**.
  *Remove all* empties the list.
- **Drag** a file up or down to change its place in the cube.
- The cube keeps the MTL of the **first** band file. With Landsat bands whose MTL (`…_MTL.txt`) is
  not beside that first file, the status line warns: the cube will build, but *Landsat calibration*
  and reflectance will not be available on it.
- Hover a file for its full path.

**Region** — W / E / S / N in the band files' own coordinates (UTM metres for Landsat and Sentinel-2).
All four empty: the whole scene. Three ways to fill it besides typing:
- **OR Ref file** — pick a grid or image: its extent becomes the region, converted to the bands'
  coordinates when it is in another system. Limits you typed are left alone until you pick a new one.
- **OR Draw rectangle** — draw it now: the window's Rectangle tool switches on; click one corner, then
  the opposite one. The region becomes THAT rectangle (whatever other rectangles the window holds),
  converted to the bands' coordinates when the window is in another system. Press again to cancel.
- **Use last drawn rectangle** — the last rectangle already drawn in the window (*Draw → Rectangle*).
- **Use the first band's extent** — the whole scene's extent, to trim by hand.

**Sentinel-2** — Sentinel-2 file names do not say which band set they are; say whether these are the
10 m, 20 m or 60 m bands so their descriptions can be assigned. *No* for Landsat and anything else.

**Save as** — the GeoTIFF to write. It is opened in the window when it is done.

**Build cube** — cuts, stacks, writes and opens.

## Landsat calibration

*Satellite → Remote sensing → Landsat calibration…* turns one Landsat 8/9 band (a band file, or a
band of a cube made by *Band cube*) into a physical quantity, with the scene's **MTL**. The **Quantity**
list depends on what the band is.

A **Level-1** band (`…_L1TP_…_B4.TIF`) holds the sensor's raw counts:

| Quantity | Result |
|:---------|:-------|
| Radiance at top of atmosphere | DN x `RADIANCE_MULT` + `RADIANCE_ADD`, W/(m² sr µm) |
| Reflectance at top of atmosphere | DN x `REFLECTANCE_MULT` + `REFLECTANCE_ADD`, divided by sin(sun elevation) |
| Surface reflectance (COST model) | an estimate with the atmosphere removed (Chavez dark-object correction) |
| Brightness temperature (bands 10, 11) | from the thermal radiance, with `K1`/`K2` |

A **Level-2** band (`…_L2SP_…_SR_B4.TIF`, `…_ST_B10.TIF`) has had the atmosphere removed already, and
its integers are codes for surface quantities. Top-of-atmosphere values cannot be made from it, so
the list offers only what it holds:

| Quantity | Result |
|:---------|:-------|
| Surface reflectance | DN x 0.0000275 − 0.2 (the scale of `LEVEL2_SURFACE_REFLECTANCE_PARAMETERS`), 0–1 |
| Radiance at the surface | surface reflectance x sin(sun elevation) x `RADIANCE_MULT` / Level-1 `REFLECTANCE_MULT`, W/(m² sr µm) |
| Surface temperature (band 10) | the ST band's own scale, from `LEVEL2_SURFACE_TEMPERATURE_PARAMETERS` |

The last ratio in *Radiance at the surface* is the band's solar irradiance divided by π d² (Landsat
8/9 MTLs do not give the irradiance itself). It is the radiance of a matt surface under the full
top-of-atmosphere sun: the product carries no measure of the light actually reaching the ground.

A band is Level-2 when its MTL has the `LEVEL2_SURFACE_REFLECTANCE_PARAMETERS` group, or, without an
MTL at hand, when its name says so (`_L2SP_`, `_SR_B`, `_ST_B`).

The result joins the window as a new grid on exactly the band's own geometry (same pixels, same
registration, same limits), so the *Grid calculator* offers it beside the band and any other product
of the same scene.

## In Scene Objects

A band stack's group lists what it is made of, below its usual rows:

| A .vrt lists its band files | A cube lists its bands |
|:---:|:---:|
| ![A .vrt's group with its band files](assets/rs_vrt_objects.png) | ![A cube's group with its bands](assets/rs_cube_objects.png) |

These rows have no checkbox — they are not on screen, they are what the stack holds. Click one:
- a **file** row offers **Load file**: that band file opens in the window, as *File → Open* would open it;
- a **band** row offers **Load band**: that band joins the window as a layer of its own, named
  `<cube> — <band>`.

A multi-band file of 8 or 16-bit pixels (a Sentinel-2 or Landsat band download, for instance) opens
showing its first band only. Its group then lists the **file** the bands are stored in, as a row of
its own, above the band rows. The bands are not in memory: hover a band row and it names that file
and its folder, and **Load band** reads the band from it.

Hover a row for the file's full path, or the band's number and full name.

## From Julia

The dialogs run InteractiveGMT's RemoteS functions, which work on their own too:

```julia
using InteractiveGMT.RemoteS
# a cube of bands 2-5, cut to a block of the scene (UTM metres), MTL kept in its metadata
cutcube(names = ["…_B2.TIF", "…_B3.TIF", "…_B4.TIF", "…_B5.TIF"],
        region = [470000, 510000, 4270000, 4310000], save = "lisbon_cube.tif")
# NDVI on reflectance: the cube's band 4 (red) and band 5 (nir), calibrated with its MTL
# (top-of-atmosphere reflectance for a Level-1 scene, surface reflectance for a Level-2 one)
R = dn2reflectance("lisbon_cube.tif", band = 4)
N = dn2reflectance("lisbon_cube.tif", band = 5)
G = ndvi(R, N)
```

Every index has its function of the same name (`evi`, `ndwi`, `mndwi`, …), and `threshold=`,
`mask=` and `classes=` give the other outputs.
