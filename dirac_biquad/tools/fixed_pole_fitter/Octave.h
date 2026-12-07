/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The fractional-octave average a measurement takes before it reads a curve's shape.
//
// One owner for the window, so a smoother that reads a power spectrum and one that reads a dB
// residual average the same neighbours and neither carries its own copy of the arithmetic.
#ifndef DIRACFIT_OCTAVE_H
#define DIRACFIT_OCTAVE_H

#include <cmath>
#include <cstddef>
#include <vector>

#include "Grid.h"

namespace diracfit {

// Each row's value replaced by the mean of the rows within `octaves` of it. The grid's
// frequencies are taken as they come, so a window holds whatever rows the grid actually has; a
// row whose window is empty keeps its own value.
inline std::vector<double> octave_average(const Grid& g, const std::vector<double>& values,
                                          double octaves) {
    if (!(octaves > 0.0) || values.size() < 3 || g.f.size() != values.size()) return values;
    const std::size_t n = values.size();
    const double half = std::pow(2.0, 0.5 * octaves);
    std::vector<double> prefix(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) prefix[i + 1] = prefix[i] + values[i];
    std::vector<double> out(values);
    std::size_t lo = 0;
    std::size_t hi = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double low = g.f[i] / half;
        const double high = g.f[i] * half;
        while (lo < n && g.f[lo] < low) ++lo;
        while (hi < n && g.f[hi] <= high) ++hi;
        if (hi > lo) out[i] = (prefix[hi] - prefix[lo]) / double(hi - lo);
    }
    return out;
}

}  // namespace diracfit

#endif  // DIRACFIT_OCTAVE_H
