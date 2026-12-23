# InteractiveGMT

[![Documentation](https://img.shields.io/badge/docs-blue.svg)](https://www.generic-mapping-tools.org/InteractiveGMT/dev)
[![Test workflow status](https://github.com/GenericMappingTools/InteractiveGMT.jl/actions/workflows/Test.yml/badge.svg?branch=main)](https://github.com/GenericMappingTools/InteractiveGMT.jl/actions/workflows/Test.yml?query=branch%3Amain)
[![Coverage](https://codecov.io/gh/GenericMappingTools/InteractiveGMT.jl/branch/main/graph/badge.svg)](https://codecov.io/gh/GenericMappingTools/InteractiveGMT.jl)
[![Docs workflow Status](https://github.com/GenericMappingTools/InteractiveGMT/actions/workflows/documentation.yml/badge.svg?branch=master)](https://github.com/GenericMappingTools/InteractiveGMT/actions/workflows/documentation.yml?query=branch%3Amaster)


Interactive 3-D viewing of [GMT.jl](https://github.com/GenericMappingTools/GMT.jl) data —
grids, point clouds, and `GMTfv` solids / polygon meshes — in a **self-contained Qt6 + VTK** window.
Its own Qt window, VTK render pipeline, interaction gizmo, cube axes, colour bar, shading, vertical curtains,
in-window Julia console and data viewer. Works on Windows, MacOS and Linux.

<h2 align="center">
  🌍 <a href="https://www.generic-mapping-tools.org/InteractiveGMT/dev/assets/announcement/">Take the illustrated tour of i'GMT →</a>
</h2>
<p align="center">
  <a href="https://www.generic-mapping-tools.org/InteractiveGMT/dev/assets/announcement/">
    <img src="docs/src/assets/announcement/web/01_hero_canaries.jpg" alt="The illustrated tour of i'GMT" width="640">
  </a>
  <br>
  <sub>Multibeam, tsunamis, potential fields, seismology, satellites, the sky — one window. Click to see it all.</sub>
</p>

## Install

- ### For Windows only and no Julia

    If you don't have Julia installed (or have but want to use this anyway), use this
    [installer](https://github.com/GenericMappingTools/InteractiveGMT/releases/download/installer-latest/iGMT-setup-win64.exe).
    It will install everything for you (Julia 1.14, GMT.jl and GMT CLI), it is faster to load and saves about
    a 1 GB of disk space (all, but Julia, is build with MSVC and will have a rolling GMT update system).

- ### For Mac (Apple Silicon, macOS 15 or newer) and no Julia

    Download this [DMG](https://github.com/GenericMappingTools/InteractiveGMT/releases/download/installer-latest/iGMT-macos-arm64.dmg),
    open it and drag iGMT to Applications. The first time you open it macOS blocks it, because it is not signed with a
    paid Apple certificate: go to System Settings → Privacy & Security and click **Open Anyway**. The first start
    downloads and installs everything else (GMT.jl and i'GMT), which takes a few minutes and needs internet.

- ### From Julia

    ```julia
    using GMT
    iGMTinstall()
    ```

- ### If you do not have Julia, do this:

    1- Install Julia:
    - On Mac or Linux install it via [juliaup](https://github.com/julialang/juliaup). Use version 1.14
    (a release candidate at the time of this writting) or above.

    2- Open the Julia console (the three colored dots icon) and type `] add GMT`

    3- When it finishes (it takes time), hit backscpace and do
    ```julia
      - using GMT
      - iGMTinstall()
    ```

At the end of the install process, use `i'GMT` via the desktop icon that was just created

Skip points 1 and 2 if you already have [GMT.jl](https://github.com/GenericMappingTools/GMT.jl) installed
(but it must be at least the 1.43.2 version)

Example of `i'GMT` in action:

![i'GMT example](docs/assets/example.jpg)

## Quick start

Use the `i'GMT` icon that you now have on your desktop. Or, from a Julia REPL

```julia
using InteractiveGMT               # re-exports GMT.jl; no `using GMT` needed
G   = GMT.peaks()
fig = viz(G)                       # opens a window, returns a QtFigure handle
```

The call is **non-blocking**: it returns immediately and a Julia `Timer` pumps the Qt loop
(~50 Hz) so the REPL stays usable while the window is open. (In a `julia script.jl` run with no
REPL, end the script with `wait_windows()` to keep the process alive until the window closes.)

## API (some functions)

| function | shows |
|----------|-------|
| `viz(G; …)`         | a `GMTgrid` surface (CPT colour or image `drape`, `vcurtain`, overlays) |
| `viz(D; …)`         | a coloured point cloud (Ctrl+right-drag rubber-band selection) |
| `viz(fv; …)` / `viz("torus"; …)` | a `GMTfv` solid / named solid / polygon mesh |
| `viz(x; …)`         | front-door dispatch over all of the above (`iview` is an alias) |
| `add!(fig, D; …)`   | add line/point overlays to a live grid window |
| `curtain!(fig, path; …)` | hang a vertical image curtain (seismic / midwater profile) |
| `show_table(fig, D)` | display tabular data in the window's Data Viewer tab |
| `selection(fig)`     | read back the rubber-band-selected point rows |
| `isalive(fig)` · `save_png(path)` · `wait_windows()` | window utilities |

The functions are documented in their docstrings (and, in depth, in `QTVTK_PLAN.md`). Each
overlay/curtain is interactive: right-click for a context menu; the **Scene Objects** dock lists
every element with a show/hide checkbox.

## In-window Julia console

A **Julia Console** dock runs commands straight in the host session (the viewer is in-process),
with `fig` pre-bound to that window — so `add!(fig, [x y z]; mode=:points)` works with no handle
typed. See the docstrings / `QTVTK_PLAN.md` for the C++↔Julia callback mechanism.
