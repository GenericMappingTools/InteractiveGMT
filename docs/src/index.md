```@meta
CurrentModule = InteractiveGMT
```

# InteractiveGMT

Interactive 3-D viewing of [GMT.jl](https://github.com/GenericMappingTools/GMT.jl) data — grids, point clouds, and GMTfv solids — in a self-contained **Qt6 + VTK** window.

## Features

- **3-D Grid Viewer** — Hillshade, drape, overlays, tiled LOD
- **Point Clouds** — Coloured points with rubber-band selection
- **Solids** — GMTfv meshes and named geometric solids
- **X,Y Plot Tool** — 2-D plotting with time axes, log axes, analysis
- **Geography Tools** — Coastlines, volcanoes, tide download
- **Web Tiles** — Satellite/road/terrain map downloader
- **In-Window Console** — Type Julia commands directly

## Quick Start

```julia
using InteractiveGMT

# View a grid
G = GMT.peaks()
fig = viz(G)

# View points
D = GMT.mat2ds(rand(100,3))
fig = viz(D; color="red")

# X,Y plot
t = 0:0.1:10
y = sin.(t)
fig = plot([t y])
```

## Documentation

The documentation has two separate parts, each ordered by the menus of the window (File, Geography,
Geophysics, Satellite, Tools, Grid Tools, T & L):

- **Manual** — what every dialog and control does. Start with [Getting Started](01-getting-started.md)
  and the [User Manual overview](90-user-manual.md); the [API Reference](95-reference.md) is at its end.
- **Tutorials** — step-by-step worked examples on real data, from
  [Running NSWING](66-nswing.md) to [Landsat bands to NDVI](74g-remote-sensing-tutorial.md) and
  [The Earth-Moon System](82-earth-moon.md).

To get a region from a place name, for any tool that asks for one, see the
[Geocoder](71c-geocoder.md) (*Tools → Geocoder…*).

## Public API

```@index
Modules = [InteractiveGMT]
```
