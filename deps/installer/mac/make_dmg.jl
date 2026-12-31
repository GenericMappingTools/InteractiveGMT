# make_dmg.jl -- build iGMT-macos-<arch>.dmg. Runs on a Mac (the MacDmg.yml runner), with the julia
# that goes into the app:
#
#   julia make_dmg.jl <output folder>
#
# iGMT.app/Contents
#   MacOS/igmt         the launcher (deps/src/launcher.c), the one of every other install
#   Resources/julia    this julia, as it comes (its own signatures stay)
#   Resources/setup    iview_app.jl + setup_mac.jl: first run installs iGMT in ~/Library/iGMT, out of
#                      depot.tar.xz = GMT.jl, iGMT (GitHub's master) and VTK/Qt, installed here
#
# The first run downloads nothing. What changed since the DMG was built comes with Check for Updates.
# Signed ad-hoc: the user has to allow it once in Settings > Privacy & Security.

using Pkg
Pkg.activate(; temp=true)
Pkg.add(name="DmgPack", version="0.2.1")
import DmgPack

const DEPS = normpath(joinpath(@__DIR__, "..", ".."))
const ARCH = Sys.ARCH === :aarch64 ? "arm64" : "x86_64"
const OUT  = joinpath(abspath(ARGS[1]), "iGMT-macos-$ARCH.dmg")

volume   = mktempdir()
app      = joinpath(volume, "iGMT.app")
macos    = joinpath(app, "Contents", "MacOS")
res      = joinpath(app, "Contents", "Resources")
setupdir = joinpath(res, "setup")
foreach(mkpath, (macos, setupdir, dirname(OUT)))

run(`ditto $(dirname(Sys.BINDIR)) $(joinpath(res, "julia"))`)
# Same flags as deps/CMakeLists.txt's igmt target
run(`clang -x objective-c -O2 -mmacosx-version-min=14.0 $(joinpath(DEPS, "src", "launcher.c"))
     -framework Cocoa -framework QuartzCore -o $(joinpath(macos, "igmt"))`)

icon = joinpath(DEPS, "assets", "igmt.icns")
cp(icon, joinpath(res, "igmt.icns"))
for f in (icon, joinpath(DEPS, "assets", "crystalball.jpg"), joinpath(@__DIR__, "iview_app.jl"), joinpath(@__DIR__, "setup_mac.jl"))
	cp(f, joinpath(setupdir, basename(f)))
end

# The depot, installed by the script the first run uses (setup_mac.jl). The compiled packages go along,
# for any Apple Silicon, except GMT.jl and iGMT: those keep absolute paths of the machine that compiled
# them (GMT.jl even the user's ~/.gmt), so they are compiled at first run.
depot = joinpath(realpath(mktempdir()), "depot")      # realpath: /var is a link, and Pkg writes relative paths
withenv("JULIA_DEPOT_PATH" => depot * ":", "JULIA_LOAD_PATH" => nothing, "JULIA_PROJECT" => nothing,
        "JULIA_CPU_TARGET" => Sys.ARCH === :aarch64 ? "generic;apple-m1,clone_all" : "generic",
        "IGMT_APP" => joinpath(macos, "igmt")) do         # IGMT_APP: no desktop icon
	run(`$(joinpath(res, "julia", "bin", "julia")) --startup-file=no $(joinpath(@__DIR__, "setup_mac.jl")) $(joinpath(mktempdir(), "done.txt"))`)
end
compiled = joinpath(depot, "compiled", "v$(VERSION.major).$(VERSION.minor)")
for d in (joinpath(compiled, "GMT"), joinpath(compiled, "InteractiveGMT"), joinpath(depot, "logs"))
	rm(d; force=true, recursive=true)
end
let env = joinpath(depot, "environments", "v$(VERSION.major).$(VERSION.minor)")
	for f in ("Project.toml", "Manifest.toml")
		occursin(depot, read(joinpath(env, f), String)) && error("$f has a path of this machine")
	end
end
# COPYFILE_DISABLE: no ._ files in the archive
run(addenv(`/usr/bin/tar -cJf $(joinpath(setupdir, "depot.tar.xz")) -C $depot .`, "COPYFILE_DISABLE" => "1"))

# macOS 15: the floor of the VTK/Qt bundle MacBinaries.yml builds
write(joinpath(app, "Contents", "Info.plist"), """
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>iGMT</string>
  <key>CFBundleDisplayName</key><string>iGMT</string>
  <key>CFBundleIdentifier</key><string>org.generic-mapping-tools.igmt</string>
  <key>CFBundleVersion</key><string>0.1.0</string>
  <key>CFBundleShortVersionString</key><string>0.1.0</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleExecutable</key><string>igmt</string>
  <key>CFBundleIconFile</key><string>igmt.icns</string>
  <key>LSMinimumSystemVersion</key><string>15.0</string>
  <key>NSHighResolutionCapable</key><true/>
</dict></plist>
""")

run(`codesign --force --sign - $app`)
run(`codesign --verify --strict --verbose=2 $app`)

DmgPack.stage(DmgPack.VolumeLayout(; icon), volume)
DmgPack.pack(volume, OUT; volume_name = "iGMT")
println("done: ", OUT, "  ", round(filesize(OUT) / 2^20; digits=1), " MB")
