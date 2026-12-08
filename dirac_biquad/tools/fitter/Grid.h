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

#ifndef DIRACFIT_GRID_H
#define DIRACFIT_GRID_H

#include <complex>
#include <cstddef>
#include <vector>

namespace diracfit {

constexpr double kAnchor = 1000.0;
constexpr int kGridSize = 20040;

using Complex = std::complex<double>;

struct Grid {
    std::vector<double> f;      // Hz
    std::vector<Complex> q;     // z^-1
    std::vector<Complex> q2;    // z^-2, the same on every sweep
    std::vector<Complex> h;     // the target response
    std::vector<double> rhs;    // the target, packed for the fixed-pole solve
    std::vector<double> ref;    // its anchored dB level
    size_t anchor = 0;
    int rate = 44100;           // the rate the response was sampled at

};

}  // namespace diracfit

#endif  // DIRACFIT_GRID_H
