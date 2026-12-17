# mvpp

A fast viewer for [MicroHH](https://github.com/microhh/microhh) NetCDF/HDF5 output, built on
SDL3 + Dear ImGui + ImPlot. It runs natively on Wayland/X11/macOS, and works well over `ssh -X`.

## Build

Requirements: a C++17 compiler, CMake ≥ 3.16 and netCDF-C. SDL3 comes from the system if it's
installed; otherwise CMake downloads and builds it. Dear ImGui and ImPlot are bundled.

```sh
git clone https://github.com/bartvstratum/mvpp.git
cd mvpp
cmake -S . -B build
cmake --build build -j
./build/mvpp output.nc
```

On HPC systems, load the netCDF module first (e.g. `module load cmake netcdf-c`). Install with
`cmake -S . -B build -DCMAKE_INSTALL_PREFIX=$HOME/.local && cmake --build build -j && cmake --install build`.

## Usage

```sh
mvpp thl.xy.cross.00.nc
mvpp thl.xy.cross.*.nc        # nested domains, overlaid coarsest first
mvpp case.default.0000000.nc  # statistics (groups)
```

Over ssh, mvpp switches to the software renderer automatically (`--renderer` overrides this).
Use `ssh -X -C` for compression.

Mouse: drag to pan, wheel to zoom, right-drag to zoom to a box, right double-click to fit, and
click to plot a time series or profile through a point. Keys: left/right to step, space to
play/pause.

## Config

`~/.config/mvpp/config.ini` holds the colormaps to show and the default colormap. It's created
on first run.
