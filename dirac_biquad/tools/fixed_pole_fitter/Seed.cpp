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

#include "Seed.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <string_view>

namespace diracfit {

void RandomSeed::configure(int k, int rate, double cap, std::uint32_t base_seed, int start_offset,
                           Mode mode) {
    k_ = k;
    rate_ = rate;
    cap_ = cap;
    base_seed_ = base_seed;
    start_offset_ = start_offset;
    mode_ = mode;
}

// The deterministic start: k geometric frequencies at a radius just under the cap.
std::vector<Pole> RandomSeed::geometric() const {
    const double lo = 30.0;
    const double hi = std::min(0.45 * double(rate_), 20000.0);
    const double radius = std::min(cap_ * 0.99, 0.99);
    std::vector<Pole> poles(static_cast<size_t>(k_));
    for (int i = 0; i < k_; ++i) {
        const double t = (k_ == 1) ? 0.0 : double(i) / double(k_ - 1);
        const double f = lo * std::pow(hi / lo, t);
        poles[size_t(i)] = {2.0 * M_PI * f / rate_, radius};
    }
    return poles;
}

// One random placement: a band, a radius, and the spacing variants the earlier ladder
// used, all drawn from this start's own stream.
std::vector<Pole> RandomSeed::poles_for(int start) const {
    if (mode_ == Mode::kGeometric) return geometric();
    if (mode_ == Mode::kDc) return dc_anchored();
    std::mt19937 rng(base_seed_ + std::uint32_t(start_offset_) + std::uint32_t(start));
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    const double nyq = 0.45 * rate_;
    const double lo = std::exp(std::log(5.0) + uni(rng) * (std::log(300.0) - std::log(5.0)));
    const double hi = std::exp(std::log(2000.0) + uni(rng) * (std::log(nyq) - std::log(2000.0)));
    const double radius = cap_ * (0.35 + 0.649 * uni(rng));
    std::vector<Pole> poles(static_cast<size_t>(k_));
    for (int i = 0; i < k_; ++i) {
        const double t = (k_ == 1) ? 0.0 : double(i) / double(k_ - 1);
        double f = lo * std::pow(hi / lo, t);
        if (start % 4 == 2) f *= std::exp(0.20 * (uni(rng) - 0.5));
        if (start % 3 == 1 && i < k_ / 4) f = 1.0 + (lo - 1.0) * (i + 1.0) / (k_ / 4.0);
        poles[size_t(i)] = {2.0 * M_PI * std::clamp(f, 0.5, nyq) / rate_, radius};
    }
    return poles;
}

// The DC-anchored start: one section carries a double real pole on the cap, at DC, where
// the response's steepest low-frequency slope sits. A geometric ladder starts at 30 Hz and
// no amount of polishing invents a pole that far below its lowest section, so the region
// that dominates the peak error is placed, not searched for. The rest stay geometric.
std::vector<Pole> RandomSeed::dc_anchored() const {
    std::vector<Pole> poles = geometric();
    if (!poles.empty()) poles.front() = {0.0, cap_};
    return poles;
}

bool RandomSeed::place(int start, Placement& out) const {
    if (k_ < 1) return false;
    // A fixed placement is one start, which the engine says up front; a caller that asks it for a
    // later start would run the same chain again, so it is refused here too.
    if (start > 0 && mode_ != Mode::kRandom) return false;
    out.sections = Bank::sections_of(poles_for(start));
    return int(out.sections.size()) == k_;
}

std::string RandomSeed::label() const {
    switch (mode_) {
        case Mode::kGeometric: return "geometric";
        case Mode::kDc: return "dc";
        case Mode::kRandom: break;
    }
    return "random";
}

RecordSeed::RecordSeed(const Eigen::VectorXd& params, int k, double cap)
    : params_(params), cap_(cap), sections_(Bank(k, cap).sections(params)) {}

bool RecordSeed::place(int, Placement& out) const {
    out.sections = sections_;
    return !sections_.empty();
}

bool RecordSeed::model(int k, double cap, Eigen::VectorXd& out) const {
    if (cap != cap_ || params_.size() != Eigen::Index(4 * k + 1)) return false;
    out = params_;
    return true;
}

std::string RecordSeed::label() const { return "init"; }

RandomSeed::Mode baseline_mode(std::string_view name) {
    if (name == "geometric") return RandomSeed::Mode::kGeometric;
    if (name == "dc") return RandomSeed::Mode::kDc;
    return RandomSeed::Mode::kRandom;
}

}  // namespace diracfit
