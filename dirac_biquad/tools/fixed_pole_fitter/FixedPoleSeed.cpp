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

#include "FixedPoleSeed.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace diracfit {

void FixedPoleSeed::configure(int k, int rate, double cap, double lowest_hz, double highest_hz,
                             std::uint32_t base_seed, int start_offset, double band_jitter) {
    k_ = k;
    rate_ = rate;
    cap_ = cap;
    lowest_ = lowest_hz;
    highest_ = highest_hz;
    base_seed_ = base_seed;
    start_offset_ = start_offset;
    band_jitter_ = band_jitter;
}

std::vector<Section> FixedPoleSeed::band(double low_scale, double high_scale) const {
    std::vector<Section> sections;
    if (k_ < 1) return sections;
    const double nyquist = 0.5 * double(rate_);
    const double low = lowest_ * low_scale;
    const double high = std::min(highest_ * high_scale, nyquist);
    if (!(low > 0.0) || !(high > low)) return sections;
    const double lo = std::log(low);
    const double hi = std::log(high);
    // The centre frequencies, logarithmically spaced across the band that is actually fitted.
    std::vector<double> angles(static_cast<size_t>(k_));
    for (int s = 0; s < k_; ++s) {
        const double at = k_ == 1 ? 0.0 : double(s) / double(k_ - 1);
        const double f = std::exp(lo + (hi - lo) * at);
        angles[size_t(s)] = 2.0 * M_PI * f / double(rate_);
    }
    sections.reserve(size_t(k_));
    for (int s = 0; s < k_; ++s) {
        const double here = angles[size_t(s)];
        // Each section's radius follows its own share of the band: a section one bandwidth
        // wide earns the memory that bandwidth needs, which is why the low end gets longer.
        const double left = s > 0
                                ? here - angles[size_t(s - 1)]
                                : (k_ > 1 ? angles[1] - angles[0] : M_PI / double(k_));
        const double right = s + 1 < k_
                                 ? angles[size_t(s + 1)] - here
                                 : (k_ > 1 ? angles[size_t(k_ - 1)] - angles[size_t(k_ - 2)]
                                           : left);
        const double dtheta = 0.5 * (left + right);
        const double radius = std::min(cap_, std::exp(-0.5 * dtheta));
        Section section;
        section.a1 = -2.0 * radius * std::cos(here);
        section.a2 = radius * radius;
        sections.push_back(section);
    }
    return sections;
}

std::string FixedPoleSeed::label() const { return "fixed-pole"; }

bool FixedPoleSeed::place(int start, Placement& out) const {
    // The offset shifts which start this is, so a single-start run at an offset above 0 places
    // that start's jittered band instead of repeating start 0's fixed one.
    if (start_offset_ + start <= 0) {
        out.sections = band(1.0, 1.0);
        return !out.sections.empty();
    }
    std::mt19937 rng(0x9e3779b9u * (base_seed_ + 0x165667b1u) +
                     0x85ebca6bu * std::uint32_t(start_offset_ + start));
    std::uniform_real_distribution<double> uni(-1.0, 1.0);
    out.sections = band(std::exp(band_jitter_ * uni(rng)), std::exp(band_jitter_ * uni(rng)));
    return !out.sections.empty();
}

}  // namespace diracfit
