// SPDX-License-Identifier: GPL-3.0-or-later
/** @file Dharat-tools.cpp
 * @brief Command-line client of the DharatTools C++ library.
 */
#include "dharat/dharat.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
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

dharat::Options parse_options(int argc, char** argv) {
    dharat::Options result;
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
        const auto result = dharat::run(options, [](const std::string& line) {
            std::cerr << line;
        });
        return result.converged() ? 0 : 2;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\nUse --help for usage.\n";
        return 1;
    }
}
