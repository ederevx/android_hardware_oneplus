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

#ifndef DIRACFIT_FIXED_POLE_SEED_H
#define DIRACFIT_FIXED_POLE_SEED_H

#include <cstdint>
#include <string>
#include <vector>

#include "Seed.h"

namespace diracfit {

// Bank's fixed-pole parallel design: the sections' centre frequencies are spread
// logarithmically over the fitted band and each section's radius follows its own share of
// the band, r = min(cap, exp(-dtheta/2)), so the bank's resolution follows the ear instead
// of the linear frequency axis. Only the placement is fixed here; the shared polish still
// moves the numerators and, unless the run freezes them, the poles.
//
// Bank, "Logarithmic Frequency Scale Parallel Filter Design With Complex and Magnitude-Only
// Specifications", IEEE Signal Processing Letters 18 (2011) 137-140.
class FixedPoleSeed final : public Seed {
  public:
    // `band_jitter` moves a later start's band edges by that many natural-log units either
    // way: 0.1 is about 0.144 octaves, which re-spaces the whole bank without leaving the
    // fitted band. It is configuration with the measured default, not a property of the law.
    void configure(int k, int rate, double cap, double lowest_hz, double highest_hz,
                   std::uint32_t base_seed, int start_offset, double band_jitter = 0.1);

    bool place(int start, Placement& out) const override;
    std::string label() const override;

  private:
    // The one band this route spreads its sections over: the run's own first and last row.
    std::vector<Section> band(double low_scale, double high_scale) const;

    int k_ = 16;
    int rate_ = 44100;
    double cap_ = 0.9976;
    double lowest_ = 1.0;
    double highest_ = 20000.0;
    double band_jitter_ = 0.1;
    std::uint32_t base_seed_ = 1234u;
    int start_offset_ = 0;
};

}  // namespace diracfit

#endif  // DIRACFIT_FIXED_POLE_SEED_H
