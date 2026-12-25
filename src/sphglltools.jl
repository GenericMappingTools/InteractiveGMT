# sphglltools.jl: SphModel Earth models (block crust + B-splines x spherical harmonics mantle) and how they are
# shown. The models are evaluated in sphglltools/sphmodel.jl, based on SphGLLTools: that file is GPL v3 or later.
#
#   m = SphModel("path/to/model", "vs")                 # directory with crust/, mantle/ and 1D_mean/
#   iview(depthslice(m, 100; pert=true))                # a map
#   iview(depthcube(m, 100:50:2850; inc=2, pert=true))  # a 3-D volume
#   iview(section(m, (-25.1, -1.4), (51.3, 23.7), 80:10:2890; pert=true))
#
# The results are shown by recipes (recipes.jl), so they go through iview's own doors like any other grid.

"""
Evaluate SphModel Earth models. See `SphModel`, `depthslice`, `depthcube` and `section`; not exported are
`SphGLLTools.profile`, `points`, `columns`, `meanmodel`, `greatcircle` and `powerspectrum`.
"""
module SphGLLTools
include("sphglltools/sphmodel.jl")
end

using .SphGLLTools: SphModel, depthslice, depthcube, section
export SphGLLTools, SphModel, depthslice, depthcube, section

function _sphgll_title(name::String)::String
	unit = startswith(name, "d") ? "%" : name == "rho" ? "g/cm3" : name == "eta" ? "" : "km/s"
	return isempty(unit) ? name : "$name [$unit]"
end

# A model at many depths is an Earth model, and opens as one: a volume layer (volume.jl), as an EMC file does
function _push_volume(scene::Ptr{Cvoid}, g::SphGLLTools.ModelGrid{3}, name::String)
	k = sortperm(g.depth; rev=true)					# deepest first: z = -depth increases
	v = vec([Float32(g.z[i, j, d]) for j in axes(g.z, 2), i in axes(g.z, 1), d in k])		# longitude fastest, then latitude, then depth
	m = match(r"^(.*?)(?: \[(.*)\])?$", _sphgll_title(g.name))
	M = (x=g.lon, y=g.lat, depth=g.depth[k], v=v, var=g.name, long_name=g.name, units=String(something(m[2], "")),
	     depth_units="km", title="SphModel")
	return _push_volume(scene, M, name)
end

"""
	volume!(fig, g; name="")

Add a model at many depths (`g = depthcube(m, depths)`) to the window `fig` as a volume layer. `iview(g)` does it in a new window.
"""
function volume!(fig::Union{QtFigure,QtFV,QtImage,QtEmpty}, g::SphGLLTools.ModelGrid{3}; name::AbstractString="")
	_push_volume(getfield(fig, :h), g, isempty(name) ? _sphgll_title(g.name) : String(name))
	return fig
end

function viz(g::SphGLLTools.ModelGrid{3}; name::AbstractString="")
	h = getfield(viz(), :h)
	volume!(QtEmpty(h), g; name)
	return something(get(_FIGREG, h, nothing), QtEmpty(h))
end

# Red = slow for the velocities, in the maps, stacks and sections as in the volumes (volume.jl)
function _sphgll_cpt(G::GMTgrid, name::String)::GMTgrid
	_volume_slow_red("", name) && (G.cpt = _cmap_arg("turbo_r"))
	return G
end

iview_recipe(g::SphGLLTools.ModelGrid{2}) =
	_sphgll_cpt(mat2grid(Float32.(g.z); x=g.lon, y=g.lat, title="$(_sphgll_title(g.name)) at $(g.depth[1]) km", proj4=GMT.prj4WGS84), g.name)

# The third axis in km is what says that this is an Earth model, with depths growing downwards (volume.jl)
function iview_recipe(g::SphGLLTools.ModelGrid{3})
	G = mat2grid(Float32.(g.z); x=g.lon, y=g.lat, v=g.depth, title=_sphgll_title(g.name), proj4=GMT.prj4WGS84)
	G.v_unit = "km"
	return _sphgll_cpt(G, g.name)
end

# Both axes in km, so that the picture has true proportions: distance along the surface, and depth as a negative
# height so that the surface is at the top
function iview_recipe(s::SphGLLTools.ModelSection)
	k = sortperm(s.depth; rev=true)
	return _sphgll_cpt(mat2grid(Float32.(s.z[k, :]); x=deg2rad.(s.dist) .* 6371, y=-s.depth[k], title="$(_sphgll_title(s.name)) section"), s.name)
end
