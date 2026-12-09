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

#pragma once

#include <stddef.h>

#include "Biquad.h"

// The frequency grid a band plan is built and verified on: uniform in Omega, so
// its resolution is the same at every frequency and at every rate.
//
// The grid is a function of the sample rate and the resolution alone, so the plan
// builder and the generator of the signature samples it reads both take it from
// here rather than each deriving it, and a sampled signature is always indexed by
// the points this method produces.
class DiracBandGrid {
  public:
    // Fills `points` with the grid for `sampleRateHz` at `pointsPerOctave`, and
    // `hz`, when that is not null, with the same points in Hz. Returns the point
    // count, clamped to at least two and to `capacity`. `points` must hold
    // `capacity` points.
    static size_t Fill(unsigned sampleRateHz, double pointsPerOctave, size_t capacity,
                       BiquadPoint *points, double *hz);
};
