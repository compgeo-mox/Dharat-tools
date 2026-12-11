# Dharat-tools C++

The C++17 library ports the landslide failure surface estimator in
`Dharat-tools.py`; `Dharat-tools.cpp` is its command-line client. It reads a DEM and polygon shapefile, resamples and
clips the DEM, iteratively estimates a spline surface, and exports elevation,
thickness, volume/depth diagnostics, and Excel matrices. The Python source is
unchanged. Python is **not required to build or run the C++ program**.

For use from another program, see [README_LIBRARY.md](README_LIBRARY.md). The
public API is in `include/dharat/dharat.hpp`, with implementation in `src/dharat.cpp`.
CMake builds `dharat_tools` and links the CLI to it. Static/shared builds, installation,
`find_package(DharatTools)`, and Doxygen HTML documentation are supported.

## Dependencies and compilation

Required: a C++17 compiler (for example GCC 9 or newer), CMake 3.16 or newer,
GDAL 3.0 or newer with its development headers and GTiff/XYZ/ESRI Shapefile
drivers, and libxlsxwriter. Zlib development files are needed when building
libxlsxwriter. GDAL includes the OGR vector API.

### Ubuntu / Debian

```bash
sudo apt update
sudo apt install build-essential cmake pkg-config libgdal-dev libxlsxwriter-dev zlib1g-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
./build/Dharat-tools-cpp --help
```

### macOS (Homebrew)

Install Apple's command line tools if necessary (`xcode-select --install`), then:

```bash
brew install cmake pkgconf gdal libxlsxwriter
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
./build/Dharat-tools-cpp --help
```

### Library download and offline builds

CMake first looks for an installed libxlsxwriter using pkg-config or its
headers/library. If it is absent, CMake downloads and builds the official
[libxlsxwriter v1.2.2 release](https://github.com/jmcnamara/libxlsxwriter/releases/tag/v1.2.2)
under `build/_deps/`. Its archive is pinned with SHA-256
`8ab0aced8a6e82f12f567b48d2cb3ca7b925893126607a619666da467e9ac14f`.
GDAL and zlib must already be installed; CMake does not download them.

For a build that must not download dependencies:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DDHARAT_FETCH_XLSXWRITER=OFF
cmake --build build --parallel
```

Alternatively, download and extract libxlsxwriter v1.2.2 separately, then point
CMake at that source directory:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DFETCHCONTENT_SOURCE_DIR_LIBXLSXWRITER=/absolute/path/to/libxlsxwriter-1.2.2
cmake --build build --parallel
```

For libraries installed in a custom prefix, pass `-DCMAKE_PREFIX_PATH=/path/to/prefix`
and, if needed, set `PKG_CONFIG_PATH` to its `lib/pkgconfig` directory.

On Windows, install a C++17 toolchain and GDAL, libxlsxwriter, and zlib through
your dependency manager, configure CMake with its toolchain file, and build
with `cmake --build build --config Release`. With Visual Studio generators the
executable is normally `build/Release/Dharat-tools-cpp.exe`. Windows and macOS
builds have not been tested here.

If both libraries are installed with pkg-config metadata, a direct Linux/macOS
build is also possible:

```bash
c++ -O3 -std=c++17 -Wall -Wextra -Wpedantic -Iinclude -I. \
  Dharat-tools.cpp src/dharat.cpp \
  $(pkg-config --cflags --libs gdal xlsxwriter) -o Dharat-tools-cpp
```

## Inputs and usage

Run from the repository directory, or another working directory containing
`input_data/`. File names are relative to `input_data/`; absolute input paths
are also accepted. All output paths are relative to the **working directory**.
Repeated runs overwrite output files with the same names and append to `run.log`.
Use a fresh working directory when you need to keep separate runs.

Put the DEM and all shapefile components together, for example:

```text
input_data/
  terrain.tif
  landslide.shp
  landslide.shx
  landslide.dbf
  landslide.prj
```

Use a DEM in a projected CRS with horizontal units in metres and elevations in
metres. `--resolution` uses the DEM's coordinate units; the program does not
reproject it to metres. GDAL transforms the boundary cutline using its CRS
metadata. Supply correct CRS metadata for both inputs and retain terrain
outside the landslide to constrain interpolation.

The resampled DEM must be a complete rectangular raster with finite elevations
and no NoData cells, including outside the landslide. Fill missing terrain or
choose a complete rectangular subset before running. Only band 1 is used.
As in the Python code, only clipped cells whose original elevation is **greater
than zero** are eligible for updates; zero/negative terrain is not interpolated.
The clipping mask uses GDAL's default pixel selection, without `ALL_TOUCHED`.
Polygon holes, multiple features, and polygon/multipolygon Z/M variants are
supported.

Estimate a lower failure surface using the default volume tolerance:

```bash
./build/Dharat-tools-cpp --dem terrain.tif --resolution 10 --boundary landslide.shp
```

Set a volume tolerance and save every 100 iterations:

```bash
./build/Dharat-tools-cpp --dem terrain.tif --resolution 10 --boundary landslide.shp \
  --stop-delta-vol 0.01 --save-interval 100
```

Stop when the absolute maximum depth first reaches 25 metres:

```bash
./build/Dharat-tools-cpp --dem terrain.tif --resolution 10 --boundary landslide.shp \
  --stop-max-depth 25
```

Reverse the method to fill depressions:

```bash
./build/Dharat-tools-cpp --fill --dem terrain.tif --resolution 10 --boundary landslide.shp
```

| Option | Meaning / default |
| --- | --- |
| `--dem FILE` | Required DEM file |
| `--resolution R` | Required positive target square pixel size |
| `--boundary FILE` | Required `.shp` polygon boundary |
| `--fill` | Raise elevations instead of lowering them; off by default |
| `--save-interval N` | Positive number of iterations between Excel snapshots; `1000` |
| `--stop-delta-vol V` | Nonnegative absolute volume change tolerance, m³; `0.001` |
| `--stop-max-depth D` | Positive absolute depth threshold, m; disables the volume criterion |
| `--max-iterations N` | Safety limit; `100000`; `0` disables this limit |
| `-h`, `--help` | Print usage |

The two stopping options are mutually exclusive. Depth is checked after a
complete iteration, so the resulting depth may exceed the requested threshold.
The target may also be unreachable. Start with a coarse DEM to assess runtime.

## Outputs

| File | Contents |
| --- | --- |
| `output_files/dem_resampled.tif` | Bilinearly resampled input, before rounding |
| `output_files/DEM_clip.tif` | DEM clipped to the boundary; Float64 with NaN outside |
| `output_files/box_xyz.xyz` | Resampled DEM pixel centres and elevations |
| `output_files/inn_xyz.xyz` | Clipped DEM pixel centres and elevations |
| `results/original.xlsx` | Original resampled elevation matrix rounded to three decimals |
| `results/interpolatedN.xlsx` | Surface after iteration N, at the save interval |
| `results/interpolated_final.xlsx` | Final surface matrix |
| `results/DEM/dem_resampled.tif` | Rounded original elevation matrix |
| `results/DEM/final_interpolated.tif` | Final interpolated surface |
| `results/DEM/thickness.tif` | Original elevation minus final elevation |
| `run.log` | Progress, termination reason, final volume and maximum depth |

The three final GeoTIFFs have the full resampled extent, its geotransform and
CRS, Float32 pixels, and NaN NoData metadata, matching the Python outputs.
Cells outside the eligible interior retain their elevations and have zero
thickness. Thickness is positive for excavation and negative for fill.
Excel sheets have numeric column headers and no row index, like
`DataFrame.to_excel(index=False)`. Their precision is higher than Float32 TIFFs.
Excel's limits impose at most 16,384 columns and 1,048,575 data rows plus a header.

Exit status is `0` when the selected criterion is met, `1` on an input/I/O/numerical
error, or `2` when the iteration limit or depth stagnation guard stops the run.
For status `2`, final Excel/GeoTIFF outputs are saved and the reason is logged;
the requested criterion has **not** been reached.

## Algorithm and compatibility

1. GDAL resamples the DEM with bilinear interpolation and clips it to the boundary.
2. Read the exported XYZ samples, just as the Python code does. The GDAL XYZ
   driver can reduce elevation precision (including Float64 to Float32); using
   these samples preserves that conversion. Pixel coordinates and original
   elevations are then rounded to three decimal places.
   Eligible cells are traversed by increasing x, then decreasing y.
3. For each eligible cell, omit it from its row and column, evaluate independent
   cubic splines at its location, and average the two estimates. Updates are
   immediate, so later cells see earlier updates in the same iteration.
4. Accept an estimate only below the **original** elevation for excavation, or
   above it for fill. This comparison is against the original DEM, not the last
   iteration; an eligible cell can move back toward its original height.
5. After a sweep, calculate volume as `abs(sum(surface - original) * resolution²)`
   and maximum depth as `max(abs(surface - original))`. Check the selected criterion.

The spline implementation in `cpp_spline.hpp` uses the same not-a-knot boundary
conditions as SciPy's cubic `interp1d`, rather than a natural cubic spline.
See the [SciPy interpolation documentation](https://docs.scipy.org/doc/scipy/tutorial/interpolate/1D.html).
It solves a tridiagonal system once for each active row/column omission and
stores interpolation weights. Each subsequent evaluation is a dot product;
the cell update loop remains sequential to preserve the method's behavior.
With fewer than four retained samples, that axis falls back to the original
cell elevation, as the Python exception handler does. An omitted endpoint
cannot be interpolated without extrapolation, so it produces NaN and prevents
that cell's update, matching the Python bounds behavior.

For R rows, C columns, and P interior cells, each sweep costs approximately
`O(P*(R+C) + R*C)`. Matrix storage is `O(R*C)`; cached weights require up to
`O(R²+C²)` additional doubles, reduced when only some rows/columns are active.
The port avoids pandas and repeated spline construction, but very large DEMs
can still require substantial time and memory. No bit-for-bit equivalence is
promised: rounding and floating point summation can affect a stopping decision
very close to a threshold.

Deliberate differences from the Python implementation:

- `--stop-max-depth` truly selects depth alone. Python's argparse default leaves
  `stop_delta_vol=0.001` active even in depth mode, potentially ending it early.
- A finite default iteration limit and a depth stagnation guard prevent endless
  runs. Stagnation means no accepted cell change larger than `1e-12` metres in a sweep.
- Missing/nonfinite DEM values, empty eligible interiors, invalid thresholds,
  and coordinate collisions after rounding produce clear errors. A positive
  clipped cell with no matching resampled centre also produces an error.
- All boundary features are validated, rather than only feature ID zero.
- The clipped raster uses Float64 so NaN masking also works with integer inputs.
- Final GeoTIFF NoData metadata is set before writing pixels. With GDAL 3.8,
  the Python writer's opposite ordering can replace an all-zero thickness
  raster with NaNs; the C++ writer preserves zero thickness.

Neither implementation currently accepts borehole constraints or additional
3D surfaces mentioned as future work in the original README.

## Verification

The included C++ checks run without Python:

```bash
ctest --test-dir build --output-on-failure
```

The build was verified on Linux with GCC 13.3, GDAL 3.8.4, and libxlsxwriter 1.2.2.

For end-to-end comparisons with the original Python code, install its dependencies
(`numpy`, `pandas`, `scipy`, `openpyxl`, and GDAL's Python bindings matching the native
GDAL installation), then run:

```bash
python3 tests/compare_cpp_python.py --executable build/Dharat-tools-cpp
```

This creates temporary synthetic DEMs/shapefiles and compares excavation, fill,
resampling, small-grid fallback, holes/multiple polygons, raster-edge behavior,
the positive-elevation filter, XYZ elevation precision, and depth-only runs.
It checks Excel matrices, stopping iterations, logged volume/depth, XYZ files,
GeoTIFF pixels, geotransforms, CRS and metadata, plus input rejection
and guarded termination. For depth-only comparisons it calls the Python
processing function with `stop_delta_vol=None`, bypassing the CLI default bug.
Matrix tolerance is `2e-9` metres; TIFF tolerance is `2e-6` metres on these fixtures.
If the Python writer produces all-NaN thickness for an unchanged surface,
the check instead requires zero thickness from the reference Excel matrices
and the C++ GeoTIFF, accounting for the GDAL write-order issue described above.
These are implementation regression checks, not independent validation of the
landslide model. See the repository's research-code notice in `README.md`.

## References and licenses

- Singh, J. and Sepúlveda, S.A. (2025), *Assessing the landslide failure surface
  depth and volume: A new spline interpolation method*, Engineering Geology.
  [DOI: 10.1016/j.enggeo.2025.108319](https://doi.org/10.1016/j.enggeo.2025.108319).
- [GDAL utilities C/C++ API](https://gdal.org/en/stable/api/gdal_utils.html).
- [libxlsxwriter build documentation](https://libxlsxwriter.github.io/getting_started.html).

The C++ port follows the repository's GPL license in `LICENSE`. GDAL and
libxlsxwriter retain their own licenses; downloaded libxlsxwriter sources
include their license files. No third-party library source is committed here.
