// SPDX-License-Identifier: GPL-3.0-or-later
#include "cpp_spline.hpp"
#include <iostream>

namespace {
void close(double actual, double expected, double tolerance = 1e-10) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > tolerance) {
        throw std::runtime_error("Expected " + std::to_string(expected) +
                                 ", got " + std::to_string(actual));
    }
}
double cubic(double x) { return 0.02 * x * x * x - 0.3 * x * x + 2 * x + 17; }
}

int main() {
    try {
        // A not-a-knot interpolant reproduces every cubic, including when
        // the omitted sample adjoins an endpoint and spacing is irregular.
        for (std::size_t n : {5u, 6u, 9u, 65u}) {
            for (bool reverse : {false, true}) {
                std::vector<double> x(n), z(n);
                for (std::size_t i = 0; i < n; ++i) x[i] = 0.1 * i + 0.001 * i * i;
                if (reverse) std::reverse(x.begin(), x.end());
                for (std::size_t i = 0; i < n; ++i) z[i] = cubic(x[i]);
                for (std::size_t i = 1; i + 1 < n; ++i) {
                    const auto weights = dharat::spline_weights(x, i);
                    close(weights.evaluate(z.data(), 1, -999), z[i]);
                    // The removed sample must never contribute, even if NaN.
                    auto strided = std::vector<double>(2 * n, 0);
                    for (std::size_t j = 0; j < n; ++j) strided[2 * j] = z[j];
                    strided[2 * i] = std::numeric_limits<double>::quiet_NaN();
                    close(weights.evaluate(strided.data(), 2, -999), z[i]);
                }
                if (!std::isnan(dharat::spline_weights(x, 0).evaluate(z.data(), 1, 123)) ||
                    !std::isnan(dharat::spline_weights(x, n - 1).evaluate(z.data(), 1, 123)))
                    throw std::runtime_error("Endpoints must return NaN, not extrapolate");
            }
        }
        const std::vector<double> small_x{0, 1, 2, 3}, small_z{9, 8, 7, 6};
        close(dharat::spline_weights(small_x, 1).evaluate(small_z.data(), 1, 123), 123);
        const std::vector<double> duplicate_x{0, 1, 1, 2, 3, 4};
        close(dharat::spline_weights(duplicate_x, 4).evaluate(small_z.data(), 1, 123), 123);
        // Independent SciPy interp1d(kind='cubic') reference values on a
        // non-polynomial signal, so natural-spline substitution cannot pass.
        const std::vector<double> x{0, .7, 2.1, 3.8, 4.2, 6.5, 9};
        const std::vector<double> z{1, -3, 2, 6, -1, 4, 7};
        const std::vector<double> expected{-7.744342668756882, 6.534189612296274,
            -0.25316678467729414, 6.052540523253996, -67.61625622703264};
        for (std::size_t i = 1; i + 1 < x.size(); ++i)
            close(dharat::spline_weights(x, i).evaluate(z.data(), 1, -999), expected[i - 1]);
        std::cout << "Cubic spline checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
