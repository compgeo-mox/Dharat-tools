// SPDX-License-Identifier: GPL-3.0-or-later
#include "dharat/dharat.hpp"

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace fs = std::filesystem;
namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct TemporaryDirectory {
    fs::path path = fs::temp_directory_path() / ("dharat-library-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TemporaryDirectory() { require(fs::create_directory(path), "Cannot create temporary directory"); }
    ~TemporaryDirectory() { std::error_code error; fs::remove_all(path, error); }
};
struct DatasetCloser {
    void operator()(GDALDataset* dataset) const { if (dataset) GDALClose(dataset); }
};
using Dataset = std::unique_ptr<GDALDataset, DatasetCloser>;

void fixture(const fs::path& directory, bool fill = false, bool flat = false) {
    fs::create_directories(directory);
    constexpr int rows = 9, cols = 11;
    std::vector<double> elevations(rows * cols);
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const double bump = flat ? 0 : 12 * std::exp(-((c - 5) * (c - 5) + (r - 4) * (r - 4)) / 3.5);
            elevations[r * cols + c] = 100 + c * 0.3 + r * 0.2 + (fill ? -bump : bump);
        }
    }
    OGRSpatialReference crs;
    require(crs.importFromEPSG(32632) == OGRERR_NONE, "Cannot create fixture CRS");
    crs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    Dataset dem(GetGDALDriverManager()->GetDriverByName("GTiff")->Create(
        (directory / "terrain.tif").string().c_str(), cols, rows, 1, GDT_Float64, nullptr));
    require(bool(dem), "Cannot create DEM fixture");
    double gt[] = {500000, 10, 0, 5100000, 0, -10};
    require(dem->SetGeoTransform(gt) == CE_None && dem->SetSpatialRef(&crs) == CE_None,
            "Cannot set fixture georeferencing");
    require(dem->GetRasterBand(1)->RasterIO(GF_Write, 0, 0, cols, rows, elevations.data(),
                cols, rows, GDT_Float64, 0, 0) == CE_None, "Cannot write DEM fixture");
    dem.reset();
    Dataset boundary(GetGDALDriverManager()->GetDriverByName("ESRI Shapefile")->Create(
        (directory / "boundary.shp").string().c_str(), 0, 0, 0, GDT_Unknown, nullptr));
    require(bool(boundary), "Cannot create boundary fixture");
    auto* layer = boundary->CreateLayer("boundary", &crs, wkbPolygon, nullptr);
    require(layer != nullptr, "Cannot create boundary layer");
    OGRLinearRing ring;
    ring.addPoint(500020, 5099980); ring.addPoint(500090, 5099980);
    ring.addPoint(500090, 5099930); ring.addPoint(500020, 5099930);
    ring.addPoint(500020, 5099980);
    OGRPolygon polygon;
    polygon.addRing(&ring);
    std::unique_ptr<OGRFeature, decltype(&OGRFeature::DestroyFeature)>
        feature(OGRFeature::CreateFeature(layer->GetLayerDefn()), OGRFeature::DestroyFeature);
    require(feature->SetGeometry(&polygon) == OGRERR_NONE &&
            layer->CreateFeature(feature.get()) == OGRERR_NONE, "Cannot write boundary fixture");
}

void check_outputs(const dharat::Options& options, const dharat::Result& result) {
    for (const auto* name : {"output_files/dem_resampled.tif", "output_files/DEM_clip.tif",
             "output_files/box_xyz.xyz", "output_files/inn_xyz.xyz", "results/original.xlsx",
             "results/interpolated_final.xlsx", "results/DEM/final_interpolated.tif", "run.log"})
        require(fs::is_regular_file(options.output_directory / name), "Missing library output");
    Dataset thickness(static_cast<GDALDataset*>(GDALOpen(
        (options.output_directory / "results/DEM/thickness.tif").string().c_str(), GA_ReadOnly)));
    require(bool(thickness), "Cannot read thickness output");
    std::vector<double> values(thickness->GetRasterXSize() * thickness->GetRasterYSize());
    require(thickness->GetRasterBand(1)->RasterIO(GF_Read, 0, 0,
        thickness->GetRasterXSize(), thickness->GetRasterYSize(), values.data(),
        thickness->GetRasterXSize(), thickness->GetRasterYSize(), GDT_Float64, 0, 0) == CE_None,
        "Cannot read thickness pixels");
    double sum = 0, depth = 0;
    for (double value : values) {
        require(std::isfinite(value), "Nonfinite thickness output");
        require(options.fill ? value <= 0 : value >= 0, "Incorrect thickness sign");
        sum += value;
        depth = std::max(depth, std::abs(value));
    }
    require(std::abs(result.volume - std::abs(sum * options.resolution * options.resolution)) < 0.01,
            "Returned volume disagrees with exported surface");
    require(std::abs(result.max_depth - depth) < 1e-5,
            "Returned maximum depth disagrees with exported surface");
}

template <typename Change>
void rejects(dharat::Options options, Change change) {
    change(options);
    try { dharat::run(options); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Invalid library option was accepted");
}
} // namespace

int main() {
    try {
        TemporaryDirectory temporary;
        const auto working_directory = fs::current_path();
        dharat::Options options;
        options.dem = "terrain.tif";
        options.boundary = "boundary.shp";
        options.resolution = 10;
        options.input_directory = temporary.path / "input with spaces";
        options.output_directory = temporary.path / "excavation";
        rejects(options, [](auto& o) { o.dem.clear(); });
        rejects(options, [](auto& o) { o.boundary.clear(); });
        rejects(options, [](auto& o) { o.resolution = 0; });
        rejects(options, [](auto& o) { o.resolution = std::numeric_limits<double>::quiet_NaN(); });
        rejects(options, [](auto& o) { o.delta_volume = -1; });
        rejects(options, [](auto& o) { o.delta_volume = std::numeric_limits<double>::infinity(); });
        rejects(options, [](auto& o) { o.max_depth = 0; });
        rejects(options, [](auto& o) { o.max_depth = std::numeric_limits<double>::infinity(); });
        rejects(options, [](auto& o) { o.save_interval = 0; });
        rejects(options, [](auto& o) { o.output_directory.clear(); });
        require(!fs::exists(options.output_directory), "Validation created output files");

        GDALAllRegister();
        fixture(options.input_directory);
        unsigned messages = 0;
        const auto result = dharat::run(options, [&](const std::string& line) {
            require(!line.empty() && line.back() == '\n', "Invalid callback message");
            ++messages;
        });
        require(result.converged() && result.iterations > 0 && result.volume > 0 && messages > 0,
                "Library excavation did not converge or report diagnostics");
        check_outputs(options, result);

        // Absolute inputs must bypass input_directory, and a second run must use its own root.
        options.dem = options.input_directory / options.dem;
        options.boundary = options.input_directory / options.boundary;
        options.input_directory = temporary.path / "unused";
        options.output_directory = temporary.path / "limited";
        options.max_iterations = 1;
        options.delta_volume = 0;
        const auto limited = dharat::run(options);
        require(!limited.converged() && limited.stop_reason == dharat::StopReason::iteration_limit &&
                limited.iterations == 1, "Iteration limit was not reported");
        check_outputs(options, limited);

        options.output_directory = temporary.path / "depth";
        options.max_depth = 0.1;
        // A very large delta tolerance must not override depth mode.
        options.delta_volume = 1e20;
        const auto depth = dharat::run(options);
        require(depth.converged() && depth.max_depth >= 0.1, "Depth criterion was not met");

        options.input_directory = temporary.path / "fill inputs";
        fixture(options.input_directory, true);
        options.dem = "terrain.tif"; options.boundary = "boundary.shp";
        options.output_directory = temporary.path / "fill";
        options.fill = true;
        options.max_depth.reset(); options.max_iterations = 100000; options.delta_volume = 0.001;
        const auto fill = dharat::run(options);
        require(fill.converged() && fill.volume > 0, "Fill mode did not converge");
        check_outputs(options, fill);

        options.input_directory = temporary.path / "flat inputs";
        fixture(options.input_directory, false, true);
        options.output_directory = temporary.path / "stagnation";
        options.fill = false; options.max_depth = 1e6;
        const auto stagnated = dharat::run(options);
        require(!stagnated.converged() && stagnated.stop_reason == dharat::StopReason::stagnation,
                "Stagnation was not reported");
        check_outputs(options, stagnated);
        require(fs::current_path() == working_directory, "Library changed process working directory");

        options.dem = "missing.tif";
        options.output_directory = temporary.path / "missing";
        try { dharat::run(options); throw std::logic_error("Missing DEM was accepted"); }
        catch (const std::runtime_error&) {}
        std::cout << "Library API checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
