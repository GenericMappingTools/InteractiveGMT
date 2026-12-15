```@meta
CurrentModule = InteractiveGMT
```

# Tutorial: A Polar Cross Section of the Earth

Seismic-tomography papers draw a vertical cross section of the mantle as a **wedge of the globe**: the
surface on the outer arc, the bottom of the model on the inner one, with a small map of the surface above
it that shows where on Earth the section runs. iGMT draws exactly that from any 3-D Earth model, lets you
move it with sliders, light it, and writes it out as **GMT.jl code** you can edit and run.

The model here is the EarthScope Earth Model Collaboration (EMC) model *3DLGL-TPESv*, a global
shear-wave velocity anomaly (`dvs`, in percent) on a 2° grid from 40 to 1000 km deep. Any EMC netCDF
works the same way; the page [A Tomography Model from netCDF](69e-netcdf-tomography.md) shows how to get
one.

## 1. Open the model

An Earth model opens as a **volume**: three slice planes (a longitude, a latitude and a depth) coloured by
the model, in a window of their own. `add_volume!` adds one to any viewer window; opening the file with
**File > Open**, or dropping it on a window, does the same:

```julia
using InteractiveGMT

fig = iview()
add_volume!(fig, "3DLGL-TPESv-depth.v2022-11.r0.0-n4c.nc"; var="dvs", name="3DLGL dvs")
```

`var` picks the variable when the file holds several. The model is read straight from the netCDF file, in
whatever order its author wrote the axes, and the window shows it with depth downwards in km.

## 2. The Volume slices dialog

The dialog that opens with the volume holds one row per plane:

![The Volume slices dialog](assets/polar_section_dialog.png)

- **Longitude**, **Latitude** and **Depth**: the checkbox shows or hides the plane, the slider moves it, and
  the value on the right is where it stands.
- The small **wedge button** at the right end of the Longitude and Latitude rows opens that slice as a
  polar section. It is offered for **Earth models only**: a geographic volume whose vertical axis is a depth
  in km.
- **Surface**: the surface map of the polar section, described in section 4.

To keep the polar section on a region, drag the two **pink dots** at the ends of its outer arc (section 3);
the sliders then stay inside the range you left.

## 3. The polar section

Press the wedge button on the **Latitude** row. The 3-D view narrows to the left of the window and a panel
of its own opens on the right. Here the latitude is 35° N, the longitude runs from 61° E to 161° E, and the
depth is drawn three times its true size because the model only reaches 1000 km:

![The polar section with its surface map](assets/polar_section_panel.png)

- The **outer arc** is the surface and the **inner arc** is the bottom of the model. A model that reaches
  the core-mantle boundary fills the whole wedge.
- The **depth** in km is labelled along the left edge, and the **coordinate along the section** (the
  longitude for a latitude slice, the latitude for a longitude slice) along the outer arc.
- **Which slice it shows** is the one whose wedge button is pressed. Its own slider moves the section; the
  other slider moves nothing in the panel. Press the other row's button to switch, or the same button again
  to close it.
- **Radial scale.** The mouse wheel over the panel, or a vertical drag in it, draws the depth larger or
  smaller against the arc. The panel's readout says "radial scale x 3.00"; 1 is true size.
- The **pink dots** limit the section's extent: drag one along the arc. The labelled numbers (61° and 161°
  here) say where each end stands.

## 4. The surface map

Above the wedge stands a **map of the real surface**: the picture the Base Map tool draws (the etopo4
relief) for the region of the model, in the perspective of someone standing at the section looking at the
ground behind it. Its near edge sits exactly on the wedge's outer arc, so the section line is the map's
front edge, and its far edge is shorter, which is what makes it look like a surface receding behind the
section. The longitude labels stand above its far edge, never on the picture.

It is **on by default** and it is **optional and adjustable**:

- the **Surface** checkbox of the dialog turns it on and off;
- the **slider** next to it is how wide the map is, behind the section, as a percentage of the section's
  length: from 2 to 150 %, 8 % by default. A thin strip is usually all a section needs;
- **Ctrl + mouse wheel** over the panel moves the same slider;
- the polar button's **right-click menu** has the same two controls: **Show surface map on top**, and
  **Surface map depth** with five steps (Very thin 4 %, Thin 8 %, Medium 15 %, Thick 30 %, Thicker 50 %).

Where the map goes:

- behind a **latitude** slice it lies **north** of the section, so north is up; behind a **longitude**
  slice it lies **west** of it;
- the map covers the model's own region and no more, so a section standing at the edge of that region has
  little room behind it. The map then goes to the other side of the section instead of vanishing, and the
  slider cannot make it reach past the picture;
- a section wider than 120° (a global model) wraps round as a ring, and its labels stand outside it.

## 5. The Cartesian view

The window that holds the model is the **Cartesian** (3-D) view, the one it opens in: the three slice
planes stand in a box whose axes are longitude, latitude and depth in km, with depth downwards and drawn
four times its true size (the label says *height x 4.00*). The polar section of section 3 is a second
picture of one of these planes, not a replacement for it.

![The model in the Cartesian view](assets/polar_section_cartesian.png)

- The **Longitude**, **Latitude** and **Depth** sliders of the dialog move the three planes and the
  checkboxes hide them. Turn the view with the left mouse button and zoom with the wheel, as in any 3-D
  window.
- The **pink dots** at the two ends of the box limit the model to a region, the same dots as on the polar
  section's arc.
- The blue **height cone** sets the vertical exaggeration.
- The colour bar at the right is the model's own scale, the one the polar section and its GMT.jl figure use.

## 6. The Globe view

Pick **Globe (orthographic)** from the arrow of the toolbar's 2D/3D button. The same model is put on the
planet. The **Depth** plane becomes a shell at its depth (here 40 km, so the surface layer wraps the whole
Earth) and the longitude and latitude planes stand inside it, along a meridian and a parallel, reaching down
towards the core.

![The model in the Globe view](assets/polar_section_globe.png)

- Drag the planet to turn it; the graticule round it gives the longitude and the latitude.
- Depth is drawn at the Earth's own scale, so the 1000 km of this model is a thin skin on the 6371 km
  radius. The vertical exaggeration makes it thicker.
- The **Depth** slider moves the shell radially. The vertical sections are inside it: lower the shell, or hide
  it with its checkbox, to see them.

The globe shows **where** on the planet a section runs; the polar section of section 3 is where to read it.

## 7. Light the section

A fresh volume is drawn as its plain colours. The **Illumination** button of the toolbar opens the
Illumination dialog; pick **Shade (PBR)** (method 7) and the slice planes and the wedge are lit by the sun
you aim in the dialog, as a grid is. The panel above is lit that way: the relief of the model's values shows
in the colours. Method 1, **VTK (PBR)**, lights the planes the same way; the other methods work as they do
on a grid. The [Shading](15-shading.md) page says what each method is.

## 8. Plot with GMT.jl

Right-click the polar button and choose **Plot with GMT.jl…** (or **File > Plot with GMT.jl** while the
panel is open). The window's editor opens with the figure as GMT.jl code, ready to **Run** or **Save**:

![The same section drawn by GMT.jl](assets/polar_section_gmtjl.png)

The figure is the panel's: the same palette over the same range, the same radial scale, the same
annotations, the same **light** (as a GMT intensity grid, `grdimage -I`), and the **surface map** when the
panel shows it. It adds a colour bar, which a figure needs. The frame encloses the **data** (the wedge) and
never the map.

The code starts with the knobs, and the part that matters looks like this:

```julia
S0 = InteractiveGMT._volume_section_grid(Ptr{Nothing}(UInt(2164912592368)), "3DLGL dvs", 1, 63, true)

const KR = 3.0       # RADIAL SCALE: the depth drawn KR times its true size, 1 = true
const RS = 6371.0    # the surface's radius, km
S = GMT.mat2grid(S0.z; x = S0.x, y = RS .+ KR .* (S0.y .- RS), layout = "BCB", title = S0.title, z_unit = S0.z_unit)

const FIGSIZE = 15                       # width in cm
const RANGE   = (-5.81, 5.81)            # colour range
C = makecpt(cmap = :polar, range = RANGE, inverse = :c, D = true)    # blue = fast, red = slow

const PROJ = "P" * string(FIGSIZE) * "c+a"           # GMT's polar projection
grdimage(S, shade = I, region = REG2, proj = PROJ, cmap = C, frame = :none)
IM, CIM = InteractiveGMT._volume_polar_map_grid(...)    # the surface map, seen in perspective
grdimage!(IM, region = REG2, proj = PROJ, cmap = CIM, Q = true, n = "n")
```

- The section is fetched from the **live window**, so the script runs while that window is open. Edit
  the knobs (`KR`, `FIGSIZE`, `RANGE`, the font sizes) and press **Run**; **Save** writes the file.
- GMT's polar projection cannot carry an RGB picture, so the map goes as a grid of colour indices with a
  palette of 4096 colours (4 bits per channel). It is drawn with the nearest pixel and is transparent
  outside the patch. The map is a raster of the etopo4 picture, so it is as coarse as that picture.
- The wedge is drawn first and the map over it, with `Q = true` so that nothing else is painted.

## 9. Summary

| To do this | Do this |
|---|---|
| Open a model | `add_volume!(fig, path; var="dvs")`, File > Open, or drop the file |
| See the model in 3-D, or on the planet | Cartesian is the default; toolbar 2D/3D arrow > **Globe (orthographic)** |
| Show a section as a wedge | The wedge button on the Longitude or Latitude row |
| Move the section | Its own slider; the other slider does not move it |
| Make the wedge thicker or thinner | Mouse wheel, or a vertical drag, over the panel |
| Limit the section to a region | Drag the pink dots along the outer arc |
| Show or hide the surface map | **Surface** checkbox, or right-click > **Show surface map on top** |
| Make the surface map wider or thinner | **Surface** slider, **Ctrl + wheel**, or right-click > **Surface map depth** |
| Light the section | Toolbar Illumination button > **Shade (PBR)** |
| Get the figure as code | Right-click the wedge button > **Plot with GMT.jl…** |
