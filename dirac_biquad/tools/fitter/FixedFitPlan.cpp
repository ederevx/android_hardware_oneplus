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

#include "FixedFitPlan.h"

#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

namespace diracfit::fixed {

PhasePlan read_phase_plan(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("phase plan: cannot read " + path);
    nlohmann::json plan;
    try {
        file >> plan;
    } catch (const std::exception& e) {
        throw std::runtime_error("phase plan: " + path + " is not readable JSON: " + e.what());
    }
    PhasePlan out;
    if (!plan.contains("selection") || !plan["selection"].is_string())
        throw std::runtime_error("phase plan: " + path + " does not state a selection");
    const auto selection = plan["selection"].get<std::string>();
    if (selection == "magnitude") {
        out.selection = PhasePlan::Selection::kMagnitude;
    } else if (selection == "phase") {
        out.selection = PhasePlan::Selection::kPhase;
    } else {
        throw std::runtime_error("phase plan: " + path + " states an unknown selection " +
                                 selection);
    }
    const auto number = [&plan, &path](const char* key) {
        if (!plan.contains(key) || !plan[key].is_number())
            throw std::runtime_error("phase plan: " + path + " does not state a numeric " + key);
        const double value = plan[key].get<double>();
        if (!std::isfinite(value) || value < 0.0)
            throw std::runtime_error("phase plan: " + path + " states a negative or non-finite " +
                                     key);
        return value;
    };
    out.peak_db = number("peak_db");
    out.sigma_db = number("sigma_db");
    if (!plan.contains("sweep") || !plan["sweep"].is_number_unsigned())
        throw std::runtime_error("phase plan: " + path +
                                 " does not state a whole, non-negative sweep");
    // The bound is checked on the value as stated, before it narrows: a JSON integer wider than
    // this target's int would otherwise truncate into a sweep the plan never asked for.
    const auto sweep = plan["sweep"].get<std::uint64_t>();
    if (sweep < 1u || sweep > std::uint64_t(std::numeric_limits<int>::max()))
        throw std::runtime_error("phase plan: " + path + " states a sweep outside 1.." +
                                 std::to_string(std::numeric_limits<int>::max()));
    out.sweep = int(sweep);
    return out;
}

}  // namespace diracfit::fixed

namespace diracfit::fixed {

Options options_for(int rate, std::string out, std::string inputs_digest, const PhasePlan& phase) {
    Options o;
    o.rate = rate;
    o.k = kSections;
    o.cap = kPoleCap;
    o.target = kTarget;
    o.starts = 1;  // one start per offset ladder: kLadderStarts owns how many the plan runs
    o.rounds = kRounds;
    o.iters = kIters;
    o.out = std::move(out);
    o.criterion = Criterion{};
    o.init_cap = kPoleCap;
    o.ranked = false;
    o.route = kRoute;
    o.start_mode = "random";
    o.inputs_digest = std::move(inputs_digest);
    o.stage = 0;
    o.ladder_stages = kLadderStages;
    o.start_offset = kStartOffset;
    o.base_seed = kBaseSeed;
    o.grow = false;
    o.auto_max = kAutoMax;
    o.freeze_poles = false;
    o.export_cap_retries = kExportCapRetries;
    o.phase_peak_db = phase.peak_db;
    o.phase_sigma_db = phase.sigma_db;
    o.phase_sweep = phase.sweep;
    o.phase_enabled = phase.selection == PhasePlan::Selection::kPhase;
    return o;
}

}  // namespace diracfit::fixed
