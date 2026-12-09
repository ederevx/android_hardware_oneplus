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
#include "DiracBandGrid.h"

#include <cmath>

#include "DiracChainStages.h"

size_t DiracBandGrid::Fill(unsigned sampleRateHz, double pointsPerOctave, size_t capacity,
                           BiquadPoint *points, double *hz) {
    if (sampleRateHz == 0 || points == nullptr || capacity < 2) {
        return 0;
    }
    const double lowOmega =
            std::tan(M_PI * dirac_chain::kBendGridLowHz / static_cast<double>(sampleRateHz));
    const double highOmega = std::tan(M_PI * dirac_chain::kBendGridHighFactor);
    const double rateOverPi = static_cast<double>(sampleRateHz) / M_PI;

    size_t pointsCount = static_cast<size_t>(std::log2(highOmega / lowOmega) * pointsPerOctave) + 1;
    if (pointsCount > capacity) {
        pointsCount = capacity;
    }
    if (pointsCount < 2) {
        pointsCount = 2;
    }

    // The unit-circle point is computed once per frequency, and the point itself
    // is the grid's own output: both grids are read at the same coordinates, so
    // nothing downstream has to agree on a rounding of its own.
    const double span = highOmega / lowOmega;
    for (size_t index = 0; index < pointsCount; ++index) {
        const double fraction = static_cast<double>(index) / static_cast<double>(pointsCount - 1);
        const double omega = lowOmega * std::pow(span, fraction);
        const double frequency = rateOverPi * std::atan(omega);
        if (hz != nullptr) {
            hz[index] = frequency;
        }
        points[index] = Biquad::PointAt(sampleRateHz, frequency);
    }
    return pointsCount;
}
