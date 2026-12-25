# Synthetic Landscape

**Grid Tools > Synthetic landscape** makes a scene with a terrain, a house and a forest. Everything is
computed from a few numbers and a seed: no models are downloaded.

| Menu entry | What it does |
|---|---|
| auto | A landscape with the default settings and a new seed, no questions asked |
| params… | The dialog described below |
| real terrain, known trees… | Your terrain model and your list of trees: see [below](#Real-terrain,-known-trees) |
| One tree | One tree of the chosen species, on its own |
| One house | One house, on its own |

The result is a grid plus two mesh layers, **House** and **Trees**, each with its own row in Scene
Objects: show or hide it, or right-click it to save it to a mesh file or to remove it.

## Terrain

| Setting | Default | Meaning |
|---|---|---|
| New terrain | on | Make a terrain with the river-erosion model of [Synthetic Terrain](70-tools.md) |
| The grid on display | off | Build on the grid the window shows. It must be in metres, or lon/lat with heights in metres, and at most 20 km across |
| East, North | 300, 300 | Size of the new terrain, in metres |
| Spacing | 1 | Distance between grid nodes, in metres |
| Relief | 25 | Height between the lowest and the highest point, in metres |
| Natural ground colours | on | Grass, rock on steep slopes, bare earth round the house. Off = coloured by height |
| True vertical scale | on | Heights and distances are drawn alike. Off = the terrain keeps the vertical scale it has, and trees and house are stretched with it |

If you change the vertical exaggeration later, the house and the trees follow the terrain.

## House

| Setting | Default | Meaning |
|---|---|---|
| Length, Width | 12, 8 | In metres. The door is in a long side |
| Floors | 1 | 1 to 20 |
| Roof | Gable | Gable (two slopes), Hip (four), Shed (one) or Flat |
| Pitch | 30 | Roof slope, 5 to 65 degrees |
| Turned | 0 | Turn of the house, counter-clockwise. At 0 the door looks south |
| At x, y | empty | Place of the house in the terrain's coordinates. Empty = the flattest place |
| Chimney | on | |

The ground under the house is levelled. On a grid of yours this is done in a new grid, **Terrain with
house**; your grid is not changed.

## Trees

| Setting | Default | Meaning |
|---|---|---|
| Oak … Palm | 40, 20, 25, 15, 0… | Share of each species. They need not add up to 100 |
| Per hectare | 60 | Trees on each hectare (100 x 100 m) of ground that suits them |
| Spacing | 5 | No two trunks are closer than this, in metres |
| Max slope | 35 | No trees on steeper ground, in degrees |
| Height | 100 | Percentage of the usual height of the species. Each tree also varies by 25 % |
| Groves | 40 | 0 = trees everywhere, 100 = only in groves |
| Clearing | 15 | Free ground round the house, in metres |
| Heights from … to | 0, 100 | Trees only between these heights, in percent of the relief |
| Detail | Auto | How finely each tree is drawn. Auto takes the finest one the number of trees allows |

The limit is 30 000 trees. A dense forest may get fewer trees than asked for when the spacing leaves no
room for more.

**Seed**: the same seed with the same settings always gives the same landscape.

## Real terrain, known trees

**Grid Tools > Synthetic landscape > real terrain, known trees…** builds on a terrain model of yours and plants each
tree at the coordinates you give, with its species when you know it.

| Setting | Default | Meaning |
|---|---|---|
| Grid file | on | The terrain model: GeoTIFF, netCDF or any grid iGMT opens. Heights in metres, on metres or on lon/lat |
| The grid on display | off | Use the grid the window shows. It is not changed |
| Keep only the ground round the trees | on, 50 m | Cut the terrain to the trees plus this margin. What is left can be at most 20 km across |
| Natural ground colours | on | For a grid file: colours invented from slope and height. Off = coloured by height |
| True vertical scale | on | As in the other dialog |
| Places file | | The list of trees, see below |
| Shares | 40, 20, 25, 0… | Trees with no species, or one not known here, are drawn from these |
| Height | 100 | Percentage of the usual height. Not used for trees whose height is in the file |
| Detail, House, Seed | House off | As in the other dialog. A house with no x, y goes to the flattest place clear of the trees, which on a real terrain can be water |

Trees outside the terrain, and trees where the house stands, are left out. The dialog says how many.

### The places file

A text file with one tree a line: x, y and, optionally, the species. Columns are split by commas, semicolons, tabs
or blanks.

```
# EPSG:3763
x,y,species,height
-8012.5,-164250.0,Quercus suber,11
-7990.1,-164238.4,Pinus pinea,
-7985.0,-164260.7,,
```

- **Column names** are optional. With them, columns may be in any order: `x`, `lon` or `easting`; `y`, `lat` or
  `northing`; `species`, `tree` or `type`; `height` or `h` (of the tree, in metres). Other columns are ignored.
- **Without names** the first two columns are x and y, and the first column after them that is not a number is the
  species. Other numbers are ignored.
- **Coordinate system**: the terrain's, unless a first line such as `# EPSG:3763` or `# +proj=utm +zone=29` names
  another one. Longitudes and latitudes on a projected terrain are recognised by themselves. For any conversion the
  terrain itself must have a known system.

Point layers (shapefile, GeoPackage, GeoJSON, KML) work too. Species and height come from their attributes, under
the same names, and the coordinate system from the layer.

### Species names

Common and Latin names are accepted, in English and Portuguese. There are eight tree shapes, so each name goes to the
nearest one:

| Shape | Some of the names |
|---|---|
| oak | Quercus, sobreiro, azinheira, beech, maple, chestnut, plane, ash, elm, olive, carob |
| birch | Betula, alder, willow, eucalyptus |
| poplar | Populus, choupo, aspen |
| fir | Abies, spruce, Douglas, larch, cedar |
| pine | Pinus, pinheiro: always the umbrella shape of the stone pine |
| cypress | Cupressus, thuja, juniper, yew |
| palm | Phoenix, Washingtonia, palmeira |
| bush | shrub, hedge, Arbutus, Cistus |

## How the trees are made

The trees follow the model of Weber and Penn (1995): a trunk carries branches, branches carry twigs, twigs
carry leaves, and a table of numbers per species sets the length, angle, curvature and taper of each. A drawn
leaf stands for a tuft of real ones.

## From Julia

```julia
using InteractiveGMT
const land = InteractiveGMT.landscape

land.synth_landscape(size = (400, 300), relief = 40, trees = ["fir" => 80, "birch" => 20], per_ha = 150)

L = land.make_landscape(seed = 7, roof = "hip", floors = 2)    # the pieces only, nothing shown
L.terrain                                                      # the grid
land.synth_tree("oak"; height = 18, seed = 3)                  # one tree, as a mesh
land.synth_house(roof = "shed", pitch = 12)                    # one house, as a mesh
```

To build on the grid a window shows: `land.synth_landscape(fig; on_window_grid = true)`.

A real terrain and known trees:

```julia
land.synth_landscape(terrain = "dem.tif", tree_places = "trees.csv", margin = 50, house = false)
land.synth_landscape(fig; on_window_grid = true, tree_places = [x y], house = false)   # x, y: vectors
```

Keywords of `make_landscape` (and of `synth_landscape`):

| Keyword | Default |
|---|---|
| `size`, `inc`, `relief`, `natural` | `(300, 300)`, `1`, `25`, `true` on a new terrain |
| `house`, `house_at`, `house_turn` | `true`, `nothing` (the flattest place), `0` |
| `length`, `width`, `floors`, `roof`, `pitch`, `chimney` | `12`, `8`, `1`, `"gable"`, `30`, `true` |
| `trees` | `["oak" => 40, "birch" => 20, "pine" => 25, "bush" => 15]` |
| `per_ha`, `spacing`, `max_slope`, `clearing` | `60`, `5`, `35`, `15` |
| `zband`, `clump` | `(0, 1)`, `0.4` (fractions) |
| `tree_height` | `1` (multiplies every height) |
| `detail` | `0` (auto), or `1` to `3` |
| `seed` | `1` |
| `tree_places` | `nothing`, or a file name, a GMTdataset or a matrix of x and y |
| `margin` | `nothing` (keep all the terrain), or metres kept round `tree_places` |
| `srs` | `""`, or the coordinate system of a grid that does not name its own |

`synth_landscape` also takes `terrain` (`nothing`, a grid or its file name), `on_window_grid` (`false`) and `true_scale` (`true`).

Species names: `"oak"`, `"birch"`, `"poplar"`, `"fir"`, `"pine"` (stone pine), `"cypress"`, `"palm"`, `"bush"`.

## Unplugging the tool

The tool is self-contained. Remove the folder `src/landscape` and the files `deps/ui/landscape*.ui`, and the
menu entry is gone at the next start. Removing `deps/src/landscape` too leaves it out of the next build of
the viewer library. Put them back to plug it in again.

## Reference

- Weber, J., & Penn, J. (1995). Creation and rendering of realistic trees. *Proceedings of SIGGRAPH '95*,
  119–128.
