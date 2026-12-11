# DharatTools C++ library

DharatTools estimates a landslide failure surface from a DEM and polygon boundary
using iterative cubic spline interpolation. The C++17 library exposes the full
file-processing workflow, including resampling, clipping, interpolation, volume
and depth diagnostics, and GeoTIFF/Excel exports. It requires no Python runtime.

Include `<dharat/dharat.hpp>` and link the CMake target
`DharatTools::dharat_tools`. The command-line program in `Dharat-tools.cpp` is a
client of this same API; the implementation is in `src/dharat.cpp`.

## Build the library and command-line client

Required dependencies are CMake 3.16+, a C++17 compiler, GDAL 3.0+ development
files, libxlsxwriter, and zlib development files. See [README_CPP.md](README_CPP.md)
for platform-specific installation instructions and numerical conventions.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

This builds the static library `libdharat_tools.a` (or `dharat_tools.lib` on
Windows) and `Dharat-tools-cpp`. Pass `-DBUILD_SHARED_LIBS=ON` for a shared library
(`.so`, `.dylib`, or `.dll`), or `-DDHARAT_BUILD_CLI=OFF` to omit the CLI. To build
only the library and its required dependencies, use `cmake --build build
--target dharat_tools`; pass `-DBUILD_TESTING=OFF` to omit test executables.

CMake uses an installed libxlsxwriter when available and otherwise downloads
the pinned v1.2.2 archive. To prevent downloads, set
`-DDHARAT_FETCH_XLSXWRITER=OFF`. For a separately downloaded source tree, set
`-DFETCHCONTENT_SOURCE_DIR_LIBXLSXWRITER=/path/to/libxlsxwriter-1.2.2`.
For dependencies in a custom prefix, set `CMAKE_PREFIX_PATH` or `PKG_CONFIG_PATH`.

## Link from another CMake project

### Use a source checkout

```cmake
cmake_minimum_required(VERSION 3.16)
project(MyEstimator LANGUAGES CXX)

set(DHARAT_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(/path/to/Dharat-tools dharat-build)
add_executable(my_estimator main.cpp)
target_link_libraries(my_estimator PRIVATE DharatTools::dharat_tools)
```

The target supplies the public include path, C++17 requirement, and link
dependencies, including the dependencies needed for static linking. Application
code does not need to include GDAL or libxlsxwriter headers.

### Use an installed package

```bash
cmake --install build --prefix /path/to/dharat-install
cmake -S examples -B build-example -DCMAKE_PREFIX_PATH=/path/to/dharat-install
cmake --build build-example --parallel
./build-example/estimate /data/terrain.tif /data/landslide.shp /data/estimate-output
```

For a multi-configuration generator, add `--config Release` to build/install
commands. The example uses a resolution of 10 DEM coordinate units; edit
`examples/estimate.cpp` to choose another resolution.

An installed consumer uses:

```cmake
find_package(DharatTools 1 REQUIRED CONFIG)
add_executable(my_estimator main.cpp)
target_link_libraries(my_estimator PRIVATE DharatTools::dharat_tools)
```

The install includes the public header and the exported CMake package under
`lib/cmake/DharatTools` (or the platform's configured library directory).
Consumers must have GDAL, libxlsxwriter, and zlib installed and discoverable;
the installed package never downloads dependencies. When libxlsxwriter was
fetched during the build, its own install rules also install it with DharatTools.
For shared builds in a nonstandard prefix, make its library directory visible
to the runtime loader, e.g. `LD_LIBRARY_PATH` on Linux, `DYLD_LIBRARY_PATH` on
macOS, or `PATH` for DLLs on Windows. Downstream applications may instead
configure their own install RPATH on systems that support it.

## Call the API

```cpp
#include <dharat/dharat.hpp>
#include <exception>
#include <iostream>

int main() {
    dharat::Options options;
    options.input_directory = "/data/inputs";
    options.dem = "terrain.tif";
    options.boundary = "landslide.shp";
    options.output_directory = "/data/run-01";
    options.resolution = 10;
    options.delta_volume = 0.001;

    try {
        const auto result = dharat::run(options, [](const std::string& line) {
            std::clog << line;
        });
        std::cout << result.volume << " m^3; " << result.max_depth << " m\n";
        return result.converged() ? 0 : 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
```

The library never exits the process. `dharat::run` returns a `dharat::Result` on
normal completion or safety-guard termination. It throws `std::invalid_argument`
for invalid options and `std::runtime_error` for processing failures; filesystem
directory-creation failures can throw `std::filesystem::filesystem_error`.
Allocation failures and exceptions from a supplied callback also propagate.
Errors may leave partial output files. Processing errors are appended to the log
when possible before being rethrown.

The callback is optional, runs synchronously on the calling thread, and receives
timestamped, newline-terminated messages. It should not throw. Without a callback,
progress goes only to `run.log`; native GDAL diagnostics follow GDAL's error
handler. The API registers GDAL drivers automatically and does not destroy the
application's driver manager or change the process working directory.

## Options

| Member | Default | Meaning |
| --- | --- | --- |
| `dem` | Empty; required | DEM path, absolute or relative to `input_directory` |
| `boundary` | Empty; required | Polygon/multipolygon `.shp` path, resolved like `dem` |
| `resolution` | `0`; must be set | Finite positive square pixel size in DEM coordinate units |
| `fill` | `false` | Raise elevations to fill a depression instead of estimating a lower surface |
| `delta_volume` | `0.001` | Finite nonnegative absolute volume change tolerance, m³ |
| `max_depth` | Unset | Finite positive absolute depth threshold, m; selects depth mode |
| `save_interval` | `1000` | Positive number of sweeps between intermediate Excel exports |
| `max_iterations` | `100000` | Safety limit; `0` disables this limit |
| `input_directory` | `input_data` | Base for relative inputs; itself relative to the caller's working directory |
| `output_directory` | `.` | Root for all exported files and `run.log`; must not be empty |

Set `options.max_depth = 25.0` to stop at a maximum absolute depth of at least
25 metres. This overrides `delta_volume`; call `options.max_depth.reset()` to
return to volume change mode. Both supplied numeric values must still be valid.
The depth check follows a complete sweep, so the resulting depth may exceed the
threshold. Set `options.fill = true` for fill mode.

Use a projected DEM with horizontal coordinates and elevations in metres for
the documented m³/m diagnostics. The library does not reproject the DEM into
metres. Only band 1 is read. The resampled rectangular DEM must have no NoData
or nonfinite pixels, including outside the boundary. All shapefile components
and correct CRS metadata are required. Only positive-elevation clipped cells
are updated. Polygon holes and multiple polygon features are supported.

## Returned diagnostics and safety guards

| Result member | Meaning |
| --- | --- |
| `stop_reason` | `criterion_met`, `iteration_limit`, or `stagnation` from `dharat::StopReason` |
| `iterations` | Number of complete interpolation sweeps |
| `volume` | `abs(sum(surface - original) * pixel_area)`, in m³ |
| `max_depth` | `max(abs(surface - original))`, in m |
| `converged()` | True only when the selected stopping criterion was met |

`iteration_limit` means the requested criterion was not met before the iteration
guard. `stagnation` means that depth mode made no accepted cell change larger
than `1e-12` metres in a sweep before reaching the depth threshold. All normal
and guarded returns occur after final output files have been saved. The CLI maps
these outcomes to exit status `0` or `2`; errors produce exit status `1`.

## Files and repeated calls

All outputs are written below `output_directory`:

- `output_files/`: resampled/clipped GeoTIFFs and exported XYZ samples.
- `results/original.xlsx`, `results/interpolatedN.xlsx` (at each save interval),
  and `results/interpolated_final.xlsx`: elevation matrices.
- `results/DEM/dem_resampled.tif`, `results/DEM/final_interpolated.tif`, and
  `results/DEM/thickness.tif`: georeferenced Float32 rasters over the full extent.
- `run.log`: appended progress messages, termination reason, and diagnostics.

Thickness is original minus final elevation: positive for excavation, negative
for fill. Returned metrics use the internal double-precision surface; Float32
GeoTIFF rounding can produce small differences when recomputing metrics.

Existing output files are overwritten; old snapshots from earlier runs are not
removed. Use a fresh output directory to keep each run's files together. Multiple
calls can use separate output roots without changing the working directory.
Concurrent runs must use distinct output directories and must not modify the
same input datasets. The API does not provide cancellation or an in-memory-only
processing mode.

## Generate and publish HTML API documentation

Install Doxygen, then run from the repository root:

```bash
doxygen Doxyfile
```

If Doxygen was available when CMake configured the project, the equivalent is:

```bash
cmake --build build --target docs
```

Open `docs/html/index.html`. To publish online, copy the **entire**
`docs/html/` directory to a static web host, such as a GitHub Pages deployment
artifact or your institution's web server. The configuration generates HTML
with navigation, search, source browsing, and API links; it does not publish
anything automatically. Generated files are ignored by Git. Public declarations
in `include/dharat/dharat.hpp` carry Doxygen comments for every API member,
parameter, return value, and documented exception. Documentation warnings fail
the generation so missing or malformed comments can be caught during maintenance.

## License and method

The library follows the repository's GPL-3.0-or-later license. See `LICENSE` and
the research-code notice in [README.md](README.md). GDAL and libxlsxwriter retain
their own licenses. For the method and numerical compatibility details, see
[README_CPP.md](README_CPP.md) and Singh & Sepúlveda (2025),
*Assessing the landslide failure surface depth and volume: A new spline
interpolation method*, DOI: 10.1016/j.enggeo.2025.108319.
