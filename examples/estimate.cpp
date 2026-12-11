// SPDX-License-Identifier: GPL-3.0-or-later
/** @file estimate.cpp
 * @brief Standalone example using an installed DharatTools library.
 */
#include <dharat/dharat.hpp>

#include <exception>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr << "Usage: estimate DEM BOUNDARY OUTPUT_DIRECTORY\n";
        return 1;
    }
    dharat::Options options;
    options.input_directory = ".";
    options.dem = argv[1];
    options.boundary = argv[2];
    options.output_directory = argv[3];
    options.resolution = 10;
    try {
        const auto result = dharat::run(options, [](const std::string& line) {
            std::clog << line;
        });
        std::cout << "Volume: " << result.volume << " m^3; maximum depth: "
                  << result.max_depth << " m; iterations: " << result.iterations << '\n';
        return result.converged() ? 0 : 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
