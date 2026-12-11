// SPDX-License-Identifier: GPL-3.0-or-later
/** @file dharat.hpp
 * @brief Public C++17 API for landslide failure surface estimation.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

/** @brief Landslide failure surface estimation and diagnostics. */
namespace dharat {

/** @brief Inputs, output location, and stopping controls for run().
 *
 * Coordinates and elevations should be in metres. Only band 1 is used, and
 * the resampled DEM must be finite and free of NoData throughout its extent.
 * Only positive-elevation cells inside the polygon are eligible for updates.
 */
struct Options {
    bool fill = false; ///< Raise the surface instead of lowering it.
    std::filesystem::path dem; ///< DEM path; relative to input_directory unless absolute.
    std::filesystem::path boundary; ///< Polygon/multipolygon .shp path, resolved like dem.
    double resolution = 0; ///< Required finite, positive square pixel size in DEM CRS units.
    double delta_volume = 0.001; ///< Finite, nonnegative volume change tolerance, in m³.
    std::optional<double> max_depth; ///< Finite positive depth threshold in m; overrides delta_volume.
    std::uint64_t save_interval = 1000; ///< Positive interval between intermediate Excel exports.
    std::uint64_t max_iterations = 100000; ///< Iteration guard; zero disables this guard.
    std::filesystem::path input_directory = "input_data"; ///< Base directory for relative inputs.
    std::filesystem::path output_directory = "."; ///< Root for output_files/, results/, and run.log.
};

/** @brief Why an estimation run stopped. Safety guards still save final outputs. */
enum class StopReason {
    criterion_met, ///< The selected volume change or depth criterion was reached.
    iteration_limit, ///< max_iterations was reached before the selected criterion.
    stagnation ///< Depth mode made no cell change larger than 1e-12 m in a sweep.
};

/** @brief Diagnostics returned after final output files have been written. */
struct Result {
    StopReason stop_reason = StopReason::criterion_met; ///< Termination status.
    std::uint64_t iterations = 0; ///< Number of complete interpolation sweeps.
    double volume = 0; ///< Absolute net volume between original and final surfaces, in m³.
    double max_depth = 0; ///< Maximum absolute elevation difference, in m.

    /** @brief Whether the selected stopping criterion was reached.
     * @return True for StopReason::criterion_met; false for either safety guard.
     */
    bool converged() const noexcept { return stop_reason == StopReason::criterion_met; }
};

/** @brief Optional synchronous receiver for timestamped progress messages.
 *
 * Called on the calling thread with a newline-terminated message. Messages are
 * also appended to output_directory/run.log. The library itself does not write
 * progress to stdout/stderr; native GDAL diagnostics use GDAL's error handler.
 * Exceptions from the callback propagate to the caller; callbacks should not throw.
 */
using LogCallback = std::function<void(const std::string&)>;

/** @brief Resample and clip a DEM, estimate a failure surface, and export results.
 *
 * Uses cached not-a-knot cubic splines and sequential cell updates, matching
 * the numerical conventions documented in README_CPP.md. When max_depth is
 * set, only the depth criterion is used; otherwise delta_volume is used.
 * Depth is checked after a complete sweep and may exceed the requested value.
 *
 * Creates output_directory and its output_files/ and results/DEM/ subdirectories.
 * Existing output files are overwritten and run.log is appended. The process
 * working directory is never changed. GDAL drivers are registered automatically;
 * the library never destroys the application's GDAL driver manager.
 *
 * @param options Input files, processing controls, and output root.
 * @param log Optional progress receiver; empty by default.
 * @return Final metrics and termination status, including when a safety guard stops the run.
 * @throws std::invalid_argument If required paths or numeric controls are invalid.
 * @throws std::runtime_error On invalid input data, GDAL, export, or numerical failures.
 * @throws std::filesystem::filesystem_error If output directory creation fails.
 * @note Failures may leave partial output files. Concurrent runs must use distinct
 *       output directories and must not modify the same input datasets.
 */
Result run(const Options& options, LogCallback log = {});

} // namespace dharat
