// SPDX-License-Identifier: GPL-3.0-or-later
// C++ port of Dharat-tools.py. See README_CPP.md for numerical conventions.
#include "cpp_spline.hpp"

#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogrsf_frmts.h>
#include <cpl_string.h>
#include <xlsxwriter.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

namespace fs = std::filesystem;
namespace {
constexpr double nan = std::numeric_limits<double>::quiet_NaN();
const fs::path data_dir = "input_data", output_dir = "output_files";
const fs::path results_dir = "results", dem_dir = results_dir / "DEM";
double round3(double value) { return std::nearbyint(value * 1000) / 1000; }

struct DatasetCloser {
    void operator()(GDALDataset* dataset) const { if (dataset) GDALClose(dataset); }
};
using Dataset = std::unique_ptr<GDALDataset, DatasetCloser>;

class Logger {
    std::ofstream file_;
public:
    Logger() : file_("run.log", std::ios::app) {
        if (!file_) throw std::runtime_error("Cannot open run.log for writing");
    }
    void write(const std::string& message) {
        const auto now = std::time(nullptr);
        std::ostringstream line;
        line << std::put_time(std::localtime(&now), "%Y-%m-%d %H:%M:%S")
             << " - " << message << '\n';
        std::cerr << line.str();
        file_ << line.str();
        file_.flush();
    }
};

struct Options {
    bool fill = false;
    std::string dem, boundary;
    double resolution = 0, delta_volume = 0.001;
    std::optional<double> max_depth;
    std::uint64_t save_interval = 1000, max_iterations = 100000;
};

void usage(std::ostream& out) {
    out << "Dharat-tools C++: spline-based landslide failure surface estimation\n\n"
        << "Usage: Dharat-tools-cpp --dem DEM --resolution RESOLUTION --boundary BOUNDARY\n"
        << "       [--fill] [--save-interval N]\n"
        << "       [--stop-delta-vol V | --stop-max-depth D] [--max-iterations N]\n\n"
        << "  --dem FILE             DEM in input_data/ (absolute paths also accepted)\n"
        << "  --resolution METRES    Positive square target pixel size; bilinear resampling\n"
        << "  --boundary FILE        Polygon/multipolygon .shp in input_data/\n"
        << "  --fill                 Raise the surface instead of lowering it\n"
        << "  --save-interval N      Save intermediate Excel matrix every N iterations (1000)\n"
        << "  --stop-delta-vol V     Stop at volume change <= V cubic metres (0.001)\n"
        << "  --stop-max-depth D     Stop at absolute depth >= D metres; disables delta criterion\n"
        << "  --max-iterations N     Safety limit (100000); zero disables the limit\n"
        << "  -h, --help             Show this help\n";
}

double number(const std::string& text, const std::string& name) {
    std::size_t end = 0;
    double value;
    try { value = std::stod(text, &end); }
    catch (const std::exception&) { throw std::runtime_error("Invalid number for " + name); }
    if (end != text.size() || !std::isfinite(value))
        throw std::runtime_error("Expected a finite number for " + name);
    return value;
}

std::uint64_t integer(const std::string& text, const std::string& name, bool allow_zero) {
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
        throw std::runtime_error("Expected a nonnegative integer for " + name);
    std::size_t end = 0;
    std::uint64_t value;
    try { value = std::stoull(text, &end); }
    catch (const std::exception&) { throw std::runtime_error("Integer out of range for " + name); }
    if (end != text.size() || (!allow_zero && value == 0))
        throw std::runtime_error("Expected a positive integer for " + name);
    return value;
}

Options parse_options(int argc, char** argv) {
    Options result;
    bool resolution_given = false, delta_given = false;
    for (int i = 1; i < argc; ++i) {
        std::string key = argv[i], value;
        if (key == "--fill") { result.fill = true; continue; }
        const auto equals = key.find('=');
        if (equals != std::string::npos) {
            value = key.substr(equals + 1);
            key.resize(equals);
        } else {
            if (i + 1 >= argc) throw std::runtime_error("Missing value for " + key);
            value = argv[++i];
        }
        if (key == "--dem") result.dem = value;
        else if (key == "--boundary") result.boundary = value;
        else if (key == "--resolution") {
            result.resolution = number(value, key);
            resolution_given = true;
        } else if (key == "--save-interval") result.save_interval = integer(value, key, false);
        else if (key == "--max-iterations") result.max_iterations = integer(value, key, true);
        else if (key == "--stop-delta-vol") {
            result.delta_volume = number(value, key);
            delta_given = true;
        } else if (key == "--stop-max-depth") result.max_depth = number(value, key);
        else throw std::runtime_error("Unknown option: " + key);
    }
    if (result.dem.empty() || result.boundary.empty() || !resolution_given)
        throw std::runtime_error("--dem, --resolution and --boundary are required");
    if (result.resolution <= 0 || result.delta_volume < 0 ||
        (result.max_depth && *result.max_depth <= 0))
        throw std::runtime_error("Resolution and maximum depth must be positive; delta volume must be nonnegative");
    if (delta_given && result.max_depth)
        throw std::runtime_error("Choose either --stop-delta-vol or --stop-max-depth");
    return result;
}

Dataset open_dataset(const fs::path& path, unsigned flags) {
    Dataset ds(static_cast<GDALDataset*>(GDALOpenEx(path.string().c_str(), flags,
                                                  nullptr, nullptr, nullptr)));
    if (!ds) throw std::runtime_error("Could not open " + path.string());
    return ds;
}

void flush_dataset(GDALDataset* dataset) {
    // FlushCache returned void before GDAL 3.7; the error state works on both APIs.
    CPLErrorReset();
    dataset->FlushCache();
    if (CPLGetLastErrorType() >= CE_Failure)
        throw std::runtime_error("Could not flush GDAL dataset");
}

Dataset warp(GDALDataset* source, const fs::path& path,
             const std::vector<std::string>& arguments) {
    CPLStringList args;
    for (const auto& arg : arguments) args.AddString(arg.c_str());
    std::unique_ptr<GDALWarpAppOptions, decltype(&GDALWarpAppOptionsFree)>
        options(GDALWarpAppOptionsNew(args.List(), nullptr), GDALWarpAppOptionsFree);
    if (!options) throw std::runtime_error("Invalid GDAL warp options");
    auto handle = GDALDataset::ToHandle(source);
    int usage_error = 0;
    Dataset result(static_cast<GDALDataset*>(GDALWarp(path.string().c_str(), nullptr,
                         1, &handle, options.get(), &usage_error)));
    if (!result || usage_error) throw std::runtime_error("GDAL warp failed: " + path.string());
    flush_dataset(result.get());
    return result;
}

std::array<double, 6> transform(GDALDataset* ds) {
    std::array<double, 6> gt{};
    if (ds->GetGeoTransform(gt.data()) != CE_None)
        throw std::runtime_error("DEM has no geotransform");
    if (!(gt[1] > 0) || !(gt[5] < 0) || gt[2] != 0 || gt[4] != 0)
        throw std::runtime_error("Expected a north-up raster after resampling");
    return gt;
}

std::vector<double> read_band(GDALDataset* ds) {
    if (ds->GetRasterCount() < 1) throw std::runtime_error("DEM has no raster bands");
    const int cols = ds->GetRasterXSize(), rows = ds->GetRasterYSize();
    if (cols <= 0 || rows <= 0) throw std::runtime_error("Empty DEM");
    std::vector<double> data(static_cast<std::size_t>(cols) * rows);
    if (ds->GetRasterBand(1)->RasterIO(GF_Read, 0, 0, cols, rows, data.data(),
                        cols, rows, GDT_Float64, 0, 0) != CE_None)
        throw std::runtime_error("Could not read DEM pixels");
    return data;
}

void export_xyz(GDALDataset* ds, const fs::path& path) {
    CPLStringList args;
    args.AddString("-of"); args.AddString("XYZ");
    args.AddString("-b"); args.AddString("1");
    std::unique_ptr<GDALTranslateOptions, decltype(&GDALTranslateOptionsFree)>
        options(GDALTranslateOptionsNew(args.List(), nullptr), GDALTranslateOptionsFree);
    if (!options) throw std::runtime_error("Invalid GDAL XYZ options");
    int usage_error = 0;
    Dataset xyz(static_cast<GDALDataset*>(GDALTranslate(path.string().c_str(), ds,
                                                       options.get(), &usage_error)));
    if (!xyz || usage_error) throw std::runtime_error("Could not export " + path.string());
}

struct Samples {
    std::vector<double> x, y, z;
};

Samples read_xyz(const fs::path& path, int rows, int cols) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Cannot read " + path.string());
    Samples result;
    result.x.resize(cols); result.y.resize(rows);
    result.z.resize(static_cast<std::size_t>(rows) * cols);
    std::string sx, sy, sz;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            if (!(file >> sx >> sy >> sz)) throw std::runtime_error("Incomplete XYZ file: " + path.string());
            if (r == 0) result.x[c] = round3(std::stod(sx));
            if (c == 0) result.y[r] = round3(std::stod(sy));
            result.z[static_cast<std::size_t>(r) * cols + c] = std::stod(sz);
        }
    }
    return result;
}

std::string validate_boundary(const fs::path& path, Logger& log) {
    if (path.extension() != ".shp") throw std::runtime_error("Boundary must be a .shp file");
    auto ds = open_dataset(path, GDAL_OF_VECTOR | GDAL_OF_READONLY);
    auto* layer = ds->GetLayer(0);
    if (!layer) throw std::runtime_error("Boundary has no layers");
    layer->ResetReading();
    std::size_t count = 0;
    while (auto* raw = layer->GetNextFeature()) {
        std::unique_ptr<OGRFeature, decltype(&OGRFeature::DestroyFeature)>
            feature(raw, OGRFeature::DestroyFeature);
        auto* geometry = feature->GetGeometryRef();
        if (!geometry || geometry->IsEmpty()) throw std::runtime_error("Empty boundary geometry");
        const auto type = wkbFlatten(geometry->getGeometryType());
        if (type != wkbPolygon && type != wkbMultiPolygon)
            throw std::runtime_error("Boundary must contain only polygons/multipolygons");
        ++count;
    }
    if (!count) throw std::runtime_error("Boundary contains no features");
    log.write("Validated boundary: " + std::to_string(count) + " polygon feature(s)");
    return layer->GetName();
}

void xlsx_check(lxw_error error) {
    if (error != LXW_NO_ERROR) throw std::runtime_error(lxw_strerror(error));
}

void save_excel(const fs::path& path, const std::vector<double>& matrix, int rows, int cols) {
    if (rows > 1048575 || cols > 16384)
        throw std::runtime_error("Matrix exceeds Excel limits (1048575 data rows, 16384 columns)");
    lxw_workbook_options options{};
    options.constant_memory = LXW_TRUE;
    options.use_zip64 = LXW_TRUE;
    auto* workbook = workbook_new_opt(path.string().c_str(), &options);
    if (!workbook) throw std::runtime_error("Cannot create " + path.string());
    try {
        auto* sheet = workbook_add_worksheet(workbook, "Sheet1");
        auto* header = workbook_add_format(workbook);
        if (!sheet || !header) throw std::runtime_error("Cannot allocate Excel worksheet");
        format_set_bold(header);
        // Match pandas DataFrame.to_excel(index=False): numbered column header.
        for (int c = 0; c < cols; ++c)
            xlsx_check(worksheet_write_number(sheet, 0, static_cast<lxw_col_t>(c), c, header));
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                const double value = matrix[static_cast<std::size_t>(r) * cols + c];
                if (std::isfinite(value))
                    xlsx_check(worksheet_write_number(sheet, static_cast<lxw_row_t>(r + 1),
                                                      static_cast<lxw_col_t>(c), value, nullptr));
            }
        }
    } catch (...) {
        workbook_close(workbook);
        throw;
    }
    xlsx_check(workbook_close(workbook));
}

void save_tiff(const fs::path& path, const std::vector<double>& matrix, int rows, int cols,
               const std::array<double, 6>& gt, const std::string& projection) {
    auto* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (!driver) throw std::runtime_error("GDAL GTiff driver is unavailable");
    Dataset ds(driver->Create(path.string().c_str(), cols, rows, 1, GDT_Float32, nullptr));
    if (!ds) throw std::runtime_error("Cannot create " + path.string());
    auto gt_copy = gt;
    if (ds->SetGeoTransform(gt_copy.data()) != CE_None ||
        ds->SetProjection(projection.c_str()) != CE_None ||
        ds->GetRasterBand(1)->SetNoDataValue(nan) != CE_None ||
        ds->GetRasterBand(1)->RasterIO(GF_Write, 0, 0, cols, rows,
            const_cast<double*>(matrix.data()), cols, rows, GDT_Float64, 0, 0) != CE_None)
        throw std::runtime_error("Cannot write " + path.string());
    flush_dataset(ds.get());
}

struct Metrics { double volume = 0, depth = 0; };
Metrics measure(const std::vector<double>& original, const std::vector<double>& surface,
                double pixel_area) {
    Metrics result;
    double sum = 0;
    for (std::size_t i = 0; i < original.size(); ++i) {
        const double difference = surface[i] - original[i];
        if (!std::isfinite(difference)) throw std::runtime_error("Nonfinite interpolated elevation");
        sum += difference;
        result.depth = std::max(result.depth, std::abs(difference));
    }
    result.volume = std::abs(sum * pixel_area);
    if (!std::isfinite(result.volume)) throw std::runtime_error("Volume overflow");
    return result;
}

std::string metrics_text(const Metrics& m) {
    std::ostringstream out;
    out << std::setprecision(15) << "Volume = " << m.volume
        << " m^3; Max Depth = " << m.depth << " metres";
    return out.str();
}

// Returns false if a safety guard stops a run before its selected criterion.
bool process(const Options& options, Logger& log) {
    fs::create_directories(output_dir);
    fs::create_directories(dem_dir);
    const auto dem_path = data_dir / options.dem, boundary_path = data_dir / options.boundary;
    const auto layer_name = validate_boundary(boundary_path, log);
    auto source = open_dataset(dem_path, GDAL_OF_RASTER | GDAL_OF_READONLY);
    if (const auto* crs = source->GetSpatialRef()) {
        if (!crs->IsProjected() || std::abs(crs->GetLinearUnits() - 1) > 1e-8)
            log.write("WARNING: metres require a projected CRS with metre units; GDAL does not reproject here");
    } else log.write("WARNING: DEM has no CRS; confirm coordinates/elevations are in metres");
    std::ostringstream resolution;
    resolution << std::setprecision(17) << options.resolution;
    log.write("Resampling DEM: " + dem_path.string());
    auto resampled = warp(source.get(), output_dir / "dem_resampled.tif",
                          {"-of", "GTiff", "-tr", resolution.str(), resolution.str(), "-r", "bilinear"});
    source.reset();
    const int rows = resampled->GetRasterYSize(), cols = resampled->GetRasterXSize();
    if (rows > 1048575 || cols > 16384) throw std::runtime_error("Resampled DEM exceeds Excel matrix limits");
    const auto gt = transform(resampled.get());
    const std::string projection = resampled->GetProjectionRef();
    const auto raster_values = read_band(resampled.get());
    int has_nodata = 0;
    const double nodata = resampled->GetRasterBand(1)->GetNoDataValue(&has_nodata);
    for (const auto value : raster_values) {
        if (!std::isfinite(value) || (has_nodata && value == nodata))
            throw std::runtime_error("Resampled DEM contains NoData/nonfinite pixels; supply a complete rectangular DEM");
    }
    log.write("Clipping DEM to " + boundary_path.string());
    auto clipped = warp(resampled.get(), output_dir / "DEM_clip.tif",
        {"-of", "GTiff", "-cutline", boundary_path.string(), "-cl", layer_name,
         "-crop_to_cutline", "-dstnodata", "nan", "-ot", "Float64"});
    export_xyz(resampled.get(), output_dir / "box_xyz.xyz");
    export_xyz(clipped.get(), output_dir / "inn_xyz.xyz");

    // The Python dataframes are read from XYZ, whose driver can convert
    // Float64 elevations to Float32. Use the same exported samples, not the
    // higher precision raster values, before rounding to three decimals.
    auto samples = read_xyz(output_dir / "box_xyz.xyz", rows, cols);
    auto original = std::move(samples.z);
    for (auto& value : original) {
        if (!std::isfinite(value)) throw std::runtime_error("Nonfinite XYZ elevation");
        value = round3(value);
    }
    const auto& x = samples.x;
    const auto& y = samples.y;
    std::map<double, int> x_indices, y_indices;
    for (int c = 0; c < cols; ++c) {
        if (!x_indices.emplace(x[c], c).second)
            throw std::runtime_error("Rounding coordinates to 0.001 merges DEM columns; use a coarser resolution");
    }
    for (int r = 0; r < rows; ++r) {
        if (!y_indices.emplace(y[r], r).second)
            throw std::runtime_error("Rounding coordinates to 0.001 merges DEM rows; use a coarser resolution");
    }
    const int clip_cols = clipped->GetRasterXSize(), clip_rows = clipped->GetRasterYSize();
    const auto clip_samples = read_xyz(output_dir / "inn_xyz.xyz", clip_rows, clip_cols);
    std::vector<bool> inside(original.size(), false), active_x(cols, false), active_y(rows, false);
    std::size_t unmatched = 0;
    for (int r = 0; r < clip_rows; ++r) {
        for (int c = 0; c < clip_cols; ++c) {
            const double elevation = clip_samples.z[static_cast<std::size_t>(r) * clip_cols + c];
            if (!(elevation > 0) || !std::isfinite(elevation)) continue;
            auto xi = x_indices.find(clip_samples.x[c]);
            auto yi = y_indices.find(clip_samples.y[r]);
            if (xi == x_indices.end() || yi == y_indices.end()) { ++unmatched; continue; }
            inside[static_cast<std::size_t>(yi->second) * cols + xi->second] = true;
            active_x[xi->second] = true; active_y[yi->second] = true;
        }
    }
    if (unmatched) throw std::runtime_error("Clipped pixel centres do not match resampled DEM; align the boundary/grid");
    std::vector<std::pair<int, int>> indices;
    // Exactly the Python sort order: x ascending, then y descending.
    for (int c = 0; c < cols; ++c)
        for (int r = 0; r < rows; ++r)
            if (inside[static_cast<std::size_t>(r) * cols + c]) indices.emplace_back(r, c);
    if (indices.empty()) throw std::runtime_error("No positive-elevation DEM centres inside the boundary");
    log.write("Found " + std::to_string(indices.size()) + " inside cells; preparing cubic spline weights");
    std::vector<dharat::SplineWeights> x_weights(cols), y_weights(rows);
    for (int c = 0; c < cols; ++c) if (active_x[c]) x_weights[c] = dharat::spline_weights(x, c);
    for (int r = 0; r < rows; ++r) if (active_y[r]) y_weights[r] = dharat::spline_weights(y, r);
    save_excel(results_dir / "original.xlsx", original, rows, cols);
    auto surface = original;
    const auto start = std::chrono::steady_clock::now();
    log.write(options.max_depth ? "Stopping criterion: maximum depth " + std::to_string(*options.max_depth)
                                : "Stopping criterion: delta volume " + std::to_string(options.delta_volume));
    Metrics current;
    std::uint64_t iteration = 0;
    bool converged = false;
    std::string reason;
    while (true) {
        ++iteration;
        const double previous_volume = current.volume;
        double largest_change = 0;
        for (const auto& [r, c] : indices) {
            const auto index = static_cast<std::size_t>(r) * cols + c;
            const double current_z = original[index];
            const double zx = x_weights[c].evaluate(surface.data() + static_cast<std::size_t>(r) * cols, 1, current_z);
            const double zy = y_weights[r].evaluate(surface.data() + c, cols, current_z);
            const double average = 0.5 * (zx + zy);
            if (std::isfinite(average) && (options.fill ? average > current_z : average < current_z)) {
                largest_change = std::max(largest_change, std::abs(surface[index] - average));
                surface[index] = average;
            }
        }
        current = measure(original, surface, gt[1] * gt[1]);
        const double delta = std::abs(current.volume - previous_volume);
        if (iteration % 500 == 0)
            log.write("Iteration " + std::to_string(iteration) + ": Delta Volume = " +
                      std::to_string(delta) + "; " + metrics_text(current));
        if (iteration % options.save_interval == 0) {
            const auto path = results_dir / ("interpolated" + std::to_string(iteration) + ".xlsx");
            save_excel(path, surface, rows, cols);
            log.write("Saved " + path.string());
        }
        if (options.max_depth ? current.depth >= *options.max_depth : delta <= options.delta_volume) {
            converged = true;
            reason = "Selected stopping criterion met";
            break;
        }
        if (options.max_iterations && iteration >= options.max_iterations) {
            reason = "Maximum iteration limit reached before selected criterion";
            break;
        }
        if (options.max_depth && largest_change <= 1e-12) {
            reason = "Surface stagnated before requested maximum depth was reached";
            break;
        }
    }
    save_excel(results_dir / "interpolated_final.xlsx", surface, rows, cols);
    save_tiff(dem_dir / "dem_resampled.tif", original, rows, cols, gt, projection);
    save_tiff(dem_dir / "final_interpolated.tif", surface, rows, cols, gt, projection);
    std::vector<double> thickness(original.size());
    for (std::size_t i = 0; i < original.size(); ++i) thickness[i] = original[i] - surface[i];
    save_tiff(dem_dir / "thickness.tif", thickness, rows, cols, gt, projection);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    log.write(reason + "; iterations = " + std::to_string(iteration));
    log.write("Final " + metrics_text(current));
    log.write("Seconds per iteration = " + std::to_string(seconds / iteration));
    return converged;
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "-h" || std::string(argv[i]) == "--help") {
            usage(std::cout);
            return 0;
        }
    }
    try {
        const auto options = parse_options(argc, argv);
        Logger log;
        GDALAllRegister();
        log.write("Dharat-tools C++: landslide failure surface estimation");
        log.write("Reference: Singh & Sepulveda (2025), doi:10.1016/j.enggeo.2025.108319");
        try { return process(options, log) ? 0 : 2; }
        catch (const std::exception& error) { log.write(std::string("ERROR: ") + error.what()); return 1; }
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\nUse --help for usage.\n";
        return 1;
    }
}
