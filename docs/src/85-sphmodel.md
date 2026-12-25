# Earth models (SphModel)

*Geophysics → Seismology → Earth models (SphModel)…*

This dialog shows global tomography models in the **SphModel** format: seismic velocities and density of the crust
and mantle, stored as blocks in the crust and as B-splines in depth times spherical harmonics in the mantle. It makes
a **3-D volume**, a **map** at one depth, a **stack of maps**, or a **vertical section** between two points.

## The model folder

**Folder** is the one that holds these three folders:

| Folder | Files | Needed |
|---|---|---|
| `mantle` | `knots_Z2.dat`, `knots_Z3.dat`, `knots_Z4.dat` and, for each parameter, `mns_Z2_vs.dat`, `mns_Z3_vs.dat`, `mns_Z4_vs.dat` | always |
| `crust` | the block model (the first 80 km): `vs.bin`, or the archive as downloaded, `vs.tar.xz`. It is read as it is, there is no need to unpack it | without it there are no values above 80 km |
| `1D_mean` | the mean model, `vs.dat` | for differences from the mean |

**Parameter** lists what the folder has: `vs`, `vp` (km/s), `rho` (g/cm³)…

**Values** is what the picture shows: the **difference from the mean** of the model at each depth, `100 ln(v / mean)`, in %,
or the **absolute values**.

**Max degree** stops the spherical harmonics of the mantle at that degree. A lower number gives a smoother picture.
Empty uses everything the model has. The crust is not affected.

## The result

- **3-D volume**: the depths **from** … **to** … **every** … km, added to this window in 3-D: a longitude plane, a latitude
  plane and a depth plane, moved with the *Volume slices* dialog that opens with it. Red is slow and blue is fast for
  velocities, as in every Earth model iGMT opens.
- **Map**: a flat grid at **Depth**, added to this window.
- **Stack of maps**: the same depths as the volume, one flat map at a time, changed with the layer slider.
- **Vertical section**: the same depths, along the great circle between the two points given in **Vertical section: from where to where**. It opens in a
  window of its own. Both axes are in km: distance along the surface, and depth, negative downwards.

Depths are in km, positive down.

## Region of the volume or maps

**W**, **E**, **S** and **N** in degrees, and the **Step** between nodes. **Draw rectangle** takes the limits from a
rectangle you draw in the window, and **Whole Earth** puts back the full range.

## Vertical section: from where to where

Only for the result *Vertical section*: the longitude and latitude of the points where the section starts and ends. The
other results do not use them. **Pick a line** takes them from a line in the window: click it, and its first and
last points are used. The points between them are not.

## Get a model: GLAD-M25

**Download** gets [GLAD-M25](https://github.com/caiociardelli/gladm25), a global model of the crust and mantle with the
parameters `vsv`, `vsh`, `vpv`, `vph`, `eta` and `rho` (310 MB). It goes to a folder `gladm25` inside the one in
**Save in**; when that is empty you are asked for it. The model then becomes the **Folder** of this dialog, in this
session and the next ones.

Every file is checked. Files that are already there are kept, so after an interruption **Download** goes on with the
missing ones. To stop a download, close its progress window.

If you use the model, cite Lei et al., 2020, *Geophysical Journal International* 223, 1–21,
[doi:10.1093/gji/ggaa253](https://doi.org/10.1093/gji/ggaa253).

## Illumination

Every result is born with method 7, *Shade (PBR)*, with a matte material and a high sun. To change or remove it use the
Illumination tool.

## From Julia

```julia
m = SphModel("path/to/model", "vs")
iview(depthslice(m, 100; pert=true))
iview(depthcube(m, 100:50:2850; inc=2, pert=true))      # a 3-D volume
iview(section(m, (-25.1, -1.4), (51.3, 23.7), 80:10:2890; pert=true))
```

## Credits

The computation is based on SphGLLTools/SphModel by Caio Ciardelli (GPL v3 or later),
<https://github.com/caiociardelli/sphglltools>. Please cite Ciardelli et al., 2022, *Computers & Geosciences* 159, 105007,
[doi:10.1016/j.cageo.2021.105007](https://doi.org/10.1016/j.cageo.2021.105007).
