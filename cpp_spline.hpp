// SPDX-License-Identifier: GPL-3.0-or-later
/** @file cpp_spline.hpp
 * @brief Internal cached interpolation weights for not-a-knot cubic splines.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace dharat {

/** @brief Internal linear functional for a spline with one sample removed.
 * Coordinates stay fixed throughout the iteration, so weights are reusable.
 */
struct SplineWeights {
    /** @brief Whether evaluation falls back, fails bounds checking, or interpolates. */
    enum class Mode {
        original, ///< Return the original elevation when interpolation is unavailable.
        missing, ///< Return NaN when the omitted sample would require extrapolation.
        weighted ///< Apply cached interpolation weights.
    };
    Mode mode = Mode::original; ///< Evaluation strategy.
    std::size_t removed = 0; ///< Index of the omitted sample.
    std::vector<double> weights; ///< Coefficients in original sample order.

    /** @brief Evaluate against a row or column of the evolving surface.
     * @param values Pointer to the first sample; must cover all weighted samples.
     * @param stride Sample spacing in doubles (one for a row, column count for a column).
     * @param original Original DEM elevation to use in fallback mode.
     * @return Interpolated elevation, original elevation, or NaN according to mode.
     */
    double evaluate(const double* values, std::size_t stride, double original) const {
        if (mode == Mode::original) return original;
        if (mode == Mode::missing) return std::numeric_limits<double>::quiet_NaN();
        double result = 0;
        for (std::size_t i = 0; i < weights.size(); ++i) {
            if (i != removed) result += weights[i] * values[i * stride];
        }
        return result;
    }
};

/** @brief Prepare an internal not-a-knot spline for one omitted sample.
 * @param coordinates Fixed sample coordinates, in either ascending or descending order.
 * @param removed Index to omit and at which to evaluate the spline.
 * @return Cached weights, an original-value fallback for too few/duplicate samples,
 *         or a missing-value mode for an out-of-bounds query.
 * @throws std::out_of_range If removed is not a valid sample index.
 */
inline SplineWeights spline_weights(const std::vector<double>& coordinates,
                                    std::size_t removed) {
    if (removed >= coordinates.size()) throw std::out_of_range("Spline sample index");
    SplineWeights result;
    result.removed = removed;
    // scipy interp1d(kind='cubic') needs at least four retained samples;
    // the Python caller falls back to the ORIGINAL elevation on failure.
    if (coordinates.size() < 5) return result;
    std::vector<std::size_t> order(coordinates.size());
    std::iota(order.begin(), order.end(), 0);
    order.erase(order.begin() + static_cast<std::ptrdiff_t>(removed));
    std::sort(order.begin(), order.end(), [&](auto a, auto b) {
        return coordinates[a] < coordinates[b];
    });
    const std::size_t n = order.size(), m = n - 2;
    std::vector<double> x(n), h(n - 1);
    for (std::size_t i = 0; i < n; ++i) x[i] = coordinates[order[i]];
    for (std::size_t i = 0; i + 1 < n; ++i) {
        h[i] = x[i + 1] - x[i];
        if (!(h[i] > 0) || !std::isfinite(h[i])) return result;
    }
    const double query = coordinates[removed];
    if (query < x.front() || query > x.back()) {
        result.mode = SplineWeights::Mode::missing;
        return result;
    }

    // Interior second derivatives satisfy A M = B z. Eliminate the two
    // endpoint derivatives using continuity of third derivatives at x[1]
    // and x[n-2] (not-a-knot). A is tridiagonal but not symmetric.
    std::vector<double> lower(m, 0), diagonal(m), upper(m, 0), v(m, 0);
    for (std::size_t k = 0; k < m; ++k) {
        const auto i = k + 1;
        diagonal[k] = 2 * (h[i - 1] + h[i]);
        if (k > 0) lower[k] = h[i - 1];
        if (k + 1 < m) upper[k] = h[i];
    }
    diagonal[0] += h[0] * (h[0] + h[1]) / h[1];
    upper[0] -= h[0] * h[0] / h[1];
    diagonal[m - 1] += h[n - 2] * (h[n - 3] + h[n - 2]) / h[n - 3];
    lower[m - 1] -= h[n - 2] * h[n - 2] / h[n - 3];

    const auto right = std::upper_bound(x.begin(), x.end(), query);
    const std::size_t b = std::min(static_cast<std::size_t>(right - x.begin()), n - 1);
    const std::size_t a = b - 1;
    const double interval = x[b] - x[a];
    const double wa = (x[b] - query) / interval, wb = (query - x[a]) / interval;
    auto add_second_derivative = [&](std::size_t i, double coefficient) {
        if (i == 0) {
            v[0] += coefficient * (h[0] + h[1]) / h[1];
            v[1] -= coefficient * h[0] / h[1];
        } else if (i == n - 1) {
            v[m - 1] += coefficient * (h[n - 3] + h[n - 2]) / h[n - 3];
            v[m - 2] -= coefficient * h[n - 2] / h[n - 3];
        } else {
            v[i - 1] += coefficient;
        }
    };
    add_second_derivative(a, (wa * wa * wa - wa) * interval * interval / 6);
    add_second_derivative(b, (wb * wb * wb - wb) * interval * interval / 6);

    // Solve A^T lambda = v. Then spline(query) = linear(z) + lambda^T B z.
    std::vector<double> transpose_lower(m, 0), transpose_upper(m, 0);
    for (std::size_t k = 1; k < m; ++k) transpose_lower[k] = upper[k - 1];
    for (std::size_t k = 0; k + 1 < m; ++k) transpose_upper[k] = lower[k + 1];
    for (std::size_t k = 1; k < m; ++k) {
        const double factor = transpose_lower[k] / diagonal[k - 1];
        diagonal[k] -= factor * transpose_upper[k - 1];
        v[k] -= factor * v[k - 1];
    }
    v[m - 1] /= diagonal[m - 1];
    for (std::size_t k = m - 1; k > 0; --k)
        v[k - 1] = (v[k - 1] - transpose_upper[k - 1] * v[k]) / diagonal[k - 1];

    result.mode = SplineWeights::Mode::weighted;
    result.weights.assign(coordinates.size(), 0);
    result.weights[order[a]] += wa;
    result.weights[order[b]] += wb;
    for (std::size_t k = 0; k < m; ++k) {
        const auto i = k + 1;
        result.weights[order[i - 1]] += 6 * v[k] / h[i - 1];
        result.weights[order[i]] -= 6 * v[k] * (1 / h[i - 1] + 1 / h[i]);
        result.weights[order[i + 1]] += 6 * v[k] / h[i];
    }
    return result;
}
} // namespace dharat
