```@meta
CurrentModule = InteractiveGMT
```

# Tutorial: A Tomography Model from netCDF

This is the GeophysicalModelGenerator.jl tutorial
[*3D tomography model in netCDF format*](https://juliageodynamics.github.io/GeophysicalModelGenerator.jl/dev/man/tutorial_loadregular3DSeismicData_netCDF/)
redone with iGMT: no NetCDF.jl, no GMG, no ParaView.

The model is MeRE2020, the shear-wave velocity of the Mediterranean upper mantle by El-Sharkawy et
al. (2020, [*The Slab Puzzle of the Alpine-Mediterranean Region*](https://doi.org/10.1029/2020GC008993),
G³), from the EarthScope (formerly IRIS) Earth Model Collaboration.

## 1. Get the model

The netCDF file has one variable, `Vs` in km/s, on 100 longitudes, 100 latitudes and 301 depths
from 50 to 350 km:

```julia
using InteractiveGMT

download("https://data.earthscope.org/archive/seismology/products/emc/netcdf/El-Sharkawy-etal-G3.2020-MeRE2020-Mediterranean.r0.0-n4c.nc",
         "MeRE2020.nc")
```

## 2. Open it in the slicer

An Earth model opens as a **volume**: three slice planes (a longitude, a latitude and a depth) coloured
by Vs, with depth downwards in km. `volume!` adds it to a window; **File > Open** on the file, or dropping
it on a window, does the same:

```julia
fig = viz()
volume!(fig, "MeRE2020.nc")
```

The **Volume slices** dialog opens with it: a checkbox and a slider per plane. Drag the *Depth* slider to
walk down the model, and the *Longitude* and *Latitude* ones to cut it across. The
[polar section](69g-polar-section.md) tutorial describes the dialog, the wedge panel and the lighting.

What to look for:

- **At 50 km** the slowest mantle (3.91 km/s) is under eastern Anatolia (42.5° E, 39.4° N) and the
  fastest (4.85 km/s) at 28.1° E, 47.4° N, on the edge of the East European platform.
- **The vertical planes** show Vs rising with depth. The blank bands are where the model has no values
  along its edges.
- **At 200 km** the fastest mantle (4.81 km/s) is south of Crete (25.8° E, 35.4° N), where the African
  plate sinks under the Hellenic arc. The fastest 5 % of the layer lies there, under the Alps and north
  of the Black Sea.

## 3. Run it as a notebook

The same steps are in a notebook, with the cells ready to run:
[`mere_tomography.ipynb`](assets/mere_tomography.ipynb) (right-click, *Save link as*). A web page cannot
open a notebook by itself, so open it in iGMT:

1. **Tools > Notebook > Jupyter**, then **Open** (Ctrl+O), and pick the file. The file sits in the
   `assets` folder of the documentation, local or online.
2. Run the cells in order (Shift+Enter). The model downloads on the first run and opens in the iGMT window
   the notebook was opened from, which the notebook calls `fig`; GMT.jl figures appear under their cell.

Any Jupyter with a Julia kernel opens the same file.
