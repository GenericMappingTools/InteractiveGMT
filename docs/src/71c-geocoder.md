# Geocoder

*Tools → Geocoder…*

The Geocoder turns a place name into a region: type "Faro, Portugal", "Azores", "Mont Blanc" or a
street address, press **Find**, and the four limits of the place's bounding box (W/E/S/N, degrees)
fill the dialog. From there the region can be drawn on a map, opened in the Tiles Tool, or handed to
any tool that asks for a region.

The answer comes from [OpenStreetMap Nominatim](https://nominatim.openstreetmap.org), through
GMT.jl's `geocoder` (GDAL's geocoding service). It needs an internet connection and no account.

## The dialog

* **Place**: a city, a region, a country, a mountain, an address. **Enter** does the same as
  **Find**.
* **Find** asks Nominatim where the place is. Only the best match is used. The **status line** shows
  the full name the service matched and its box, for example
  *Faro, Algarve, Portugal: -7.9965/-7.8758/36.9817/37.0806*, so a wrong match (a Faro in another
  country) is seen at once. Add a region or a country to the name to get the one you mean.
* **N / W / E / S**: the place's bounding box in degrees. A country or a region gives a large box, a
  street address a tiny one. The four boxes can be edited by hand.
* **Plot the region on a map** draws the region as a rectangle (see below).
* **Tiles Tool…** opens the [Tiles Tool](70-tools.md#Tiles-Tool) zoomed to the region, with the
  tiles that cover it already selected: choose the provider and press **GO**. The four limits must be
  a valid region (W < E, S < N, inside ±180/±90); if they are not, the dialog says so.

A place that is not found, or a service that cannot be reached, is reported as an error: the
dialog never fills the boxes with a silent empty answer.

## Plot the region on a map

**Plot the region on a map** draws the four limits as a rectangle:

* **In an empty window**, a geographic map of the region is made first: the region plus a margin
  around it, with its coastline (the coastline resolution follows the size of the map). The
  rectangle is drawn on it.
* **In a window that already shows something** (a grid, a Base Map, a Tiles Tool mosaic, a
  satellite scene), the rectangle is drawn on that map, reprojected to its coordinate system. A
  window whose coordinate system is not known cannot place a longitude/latitude rectangle, and the
  dialog says so.

The rectangle is named after the place found (or *Region W/E/S/N* when the boxes were edited by
hand). Like any line, it has its row in Scene Objects, its properties and its Remove. Its menu (right
click on the rectangle or on its row) adds **Tiles Tool on this area…**, which opens the Tiles Tool
on the rectangle, zoomed in and with its tiles selected.

## The Geocoder of other tools

Every dialog that asks for a region has a **Geocoder…** button next to its region limits:
[Landsat scenes](73d-landsat.md), [Sentinel-1 SAR products](73b-sentinel1.md),
[Sentinel-2 MSI products](73c-sentinel2.md), and the [Tiles Tool](70-tools.md#Tiles-Tool).

The button opens the same Geocoder, linked to that tool. Its title says which:
*Geocoder — region of Landsat scenes*. Every place it finds then fills the Geocoder's own boxes
**and** the region of the tool that opened it. For the Tiles Tool, every place found zooms the tile
map to the place's box, centres the zoom anchor on it and selects the tiles that cover it.

Opening the Geocoder from *Tools → Geocoder…* again unlinks it: it serves no other tool until a
**Geocoder…** button links it again. There is one Geocoder per window.

## The cache

Nominatim asks its users not to repeat the same question. Every answer is kept in a cache,
`~/.gmt/iGMT/geocode/ogr_geocode_cache.sqlite`, so finding the same place again does not ask the
service a second time. The folder can be moved with the `IGMT_GEOCODE_DIR` environment variable.

## Where the work happens

The dialog is `deps/ui/remotes_geocoder.ui`, run by the generic Remote sensing dialog
(`RemoteSDialog`). The place-to-box query is `_geocode_place` (`src/geocode.jl`), the one door every
tool uses to find a place; the rectangle is drawn by `_geocode_plot_box!` in the same file.
