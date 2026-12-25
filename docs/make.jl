using InteractiveGMT
using Documenter

DocMeta.setdocmeta!(InteractiveGMT, :DocTestSetup, :(using InteractiveGMT); recursive = true)

# The navigation: the MANUAL and the TUTORIALS are two separate trees, each ordered by the menu of the
# window its pages serve (File, Image, Geography, Geophysics, Satellite, Tools, Grid Tools, T & L).
#
# The page FILES stay flat in docs/src and keep their names: a page's URL is /dev/<file>/, and that
# URL is what the app's green "?" disks, "Tutorial" buttons and Help menu open (openManualPage,
# 30_app.cpp, and the `page` property of the .ui dialogs). Only the menu tree below decides where a
# page shows in the sidebar; moving a file into a folder would break every button pointing at it.

const xyplot_types = ["plot", "scatter", "errorbar", "bubblechart", "feather", "area", "fill_between",
                      "stairs", "stem", "bar", "bar-stack", "barh", "barh-stack", "histogram", "density",
                      "ecdfplot", "boxplot", "violin", "qqnorm", "qqplot", "marginalhist", "cornerplot",
                      "biplot", "parallelplot", "plotyy", "loglog", "semilogx", "semilogy", "polarplot",
                      "polarscatter", "compassplot", "rose", "radar", "piechart", "donutchart", "comet",
                      "waterfall"]

const manual = [
    "Introduction" => [
        "Vision"           => "00-vision.md",
        "Getting Started"  => "01-getting-started.md",
        "User Manual (overview)" => "90-user-manual.md",
    ],
    "The window" => [
        "Grid Viewer"       => "10-grid-viewer.md",
        "Shading Dock"      => "15-shading.md",
        "Point Clouds"      => "20-point-clouds.md",
        "Solids and Meshes" => "30-solids.md",
    ],
    "File" => [
        "Preferences" => "05-preferences.md",
    ],
    "Geography" => [
        "Geography Tools" => "60-geography.md",
    ],
    "Geophysics" => [
        "Tsunamis" => [
            "Catalina Benchmark 1" => "80-benchmark1.md",
        ],
        "Seismology" => [
            "Seismic stations & waveforms" => "84-seisstations.md",
            "Earth models (SphModel)"      => "85-sphmodel.md",
        ],
        "MB-System" => [
            "mbgrid"                          => "75-mbgrid.md",
            "CUBE"                            => "76-cube.md",
            "mbprocess"                       => "78-mbprocess.md",
            "MBnavadjust"                     => "79-mbnavadjust.md",
            "3-D mesh (mbmesh)"               => "77b-mbmesh.md",
            "MB-System plugin (Linux, macOS)" => "77-mbplugin.md",
        ],
        "GMTSAR" => [
            "GMTSAR plugin"              => "81-gmtsarplugin.md",
            "Sentinel-1 orbits (GMTSAR)" => "81b-sentinel1-orbits.md",
        ],
    ],
    "Satellite" => [
        "Copernicus" => [
            "ERA5 / ECMWF"            => "72-ecmwf.md",
            "Sentinel Hub"            => "73-sentinelhub.md",
            "Sentinel-1 SAR products" => "73b-sentinel1.md",
            "Sentinel-2 MSI products" => "73c-sentinel2.md",
        ],
        "SWOT"           => "74b-swot.md",
        "Landsat scenes" => "73d-landsat.md",
        "Remote sensing" => [
            "Spectral indices and Band cube" => "74f-remote-sensing.md",
            "HLS time series"                => "74d-hls.md",
            "MODIS scenes (Terra / Aqua)"    => "74-modis-scenes.md",
        ],
    ],
    "Tools" => [
        "Tiles Tool, Base Map and more" => "70-tools.md",
        "Earth Regions"                 => "71-earthregions.md",
        "Geocoder"                      => "71c-geocoder.md",
        "EMODNET"                       => "71b-emodnet.md",
    ],
    "Grid Tools" => [
        "Drainage analysis" => "83-drainage.md",
        "Synthetic landscape" => "83b-landscape.md",
    ],
    "X,Y Plot Tool" => [
        "X,Y Plot Tool" => "40-xyplot.md",
        "Plot types"    => ["$t" => "41-xyplot-$t.md" for t in xyplot_types],
    ],
    "Julia API" => [
        "Utilities"               => "50-utilities.md",
        "Recipes (experimental)"  => "96-recipes.md",
        "API Reference"           => "95-reference.md",
        "Hillshade (internals)"   => "hillshade.md",
    ],
]

const tutorials = [
    "Geophysics" => [
        "Tsunamis" => [
            "Nested Grids"           => "64-nested-grids.md",
            "Running NSWING"         => "66-nswing.md",
            "Virtual Tide Gauges"    => "66b-tide-gauges.md",
            "Tsunami Travel Times"   => "66c-travel-times.md",
        ],
        "Seismology" => [
            "Elastic Deformation"          => "62-elastic-deformation.md",
            "Seismic stations & waveforms" => "84b-seisstations-tutorial.md",
            "Polar cross section of the Earth" => "69g-polar-section.md",
        ],
    ],
    "Satellite" => [
        "SWOT"                         => "74c-swot-tutorial.md",
        "HLS time series"              => "74e-hls-tutorial.md",
        "HLS: one field through the year" => "74j-hls-parcel-tutorial.md",
        "HLS: a dam lake's water"      => "74i-hls-dam-tutorial.md",
        "Landsat bands to NDVI"        => "74g-remote-sensing-tutorial.md",
        "(PT) RGB, NDVI e máscara"     => "74h-tutorial-rgb-ndvi-mascara.md",
    ],
    "Grid Tools" => [
        "Drainage analysis" => "83b-drainage-tutorial.md",
    ],
    "T & L" => [
        "The Earth-Moon System" => "82-earth-moon.md",
    ],
    "Julia scripting (GeophysicalModelGenerator)" => [
        "Moho Topography"                => "67-moho-spada.md",
        "GPS Velocities of the Alps"     => "68-gps-sanchez.md",
        "Jura Mountains 3-D Model"       => "69-jura.md",
        "Alpine Data Integration"        => "69b-alpine-data.md",
        "La Palma Volcano"               => "69c-lapalma.md",
        "Slicing a Tomography Model"     => "69d-visualise.md",
        "A Tomography Model from netCDF" => "69e-netcdf-tomography.md",
        "A Tomography Model from ASCII"  => "69f-ascii-tomography.md",
    ],
]

const pages = ["Home" => "index.md", "Manual" => manual, "Tutorials" => tutorials]

# Every page of docs/src is in the tree exactly once: a new page that nobody placed would be built but
# reachable from nowhere, and one placed twice would show in two menus.
function nav_files(x, acc = String[])
    x isa AbstractString && return push!(acc, x)
    x isa Pair && return nav_files(x.second, acc)
    foreach(y -> nav_files(y, acc), x)
    return acc
end
let listed = nav_files(pages), onDisk = filter(f -> endswith(f, ".md"), readdir(joinpath(@__DIR__, "src")))
    dups = unique(filter(f -> count(==(f), listed) > 1, listed))
    isempty(dups) || error("docs/make.jl: page(s) listed more than once: $(join(dups, ", "))")
    gone = setdiff(listed, onDisk)
    isempty(gone) || error("docs/make.jl: page(s) listed but not in docs/src: $(join(gone, ", "))")
    left = setdiff(onDisk, listed)
    isempty(left) || error("docs/make.jl: page(s) in docs/src missing from the Manual/Tutorials tree: $(join(left, ", "))")
end

makedocs(;
    modules = [InteractiveGMT],
    checkdocs = :none,      # API reference (95-reference.md) is hand-curated -- don't require every docstring to appear
    authors = "Joaquim Luis <jluis@ualg.pt>",
    repo = Documenter.Remotes.GitHub("GenericMappingTools", "InteractiveGMT"),
    sitename = "InteractiveGMT.jl",
    # The API reference is one long page: allow it past Documenter's 200 KiB default
    format = Documenter.HTML(; canonical = "https://www.generic-mapping-tools.org/InteractiveGMT",
                             size_threshold = 500 * 2^10),
    pages = pages,
)

deploydocs(; repo = "github.com/GenericMappingTools/InteractiveGMT.git", devbranch = "master")
