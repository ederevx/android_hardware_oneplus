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

#include <utility>

namespace diracfit::fixed {

Options options_for(int rate, std::string out, std::string inputs_digest) {
    Options o;
    o.rate = rate;
    o.k = kSections;
    o.cap = kPoleCap;
    o.target = kTarget;
    o.starts = kStarts;
    o.rounds = kRounds;
    o.iters = kIters;
    o.out = std::move(out);
    o.criterion = Criterion::spec(kCriterionKind, kCriterionPhon, kCriterionPercentileWeight,
                                 kCriterionPeakWeight);
    o.init_cap = kPoleCap;
    o.ranked = false;
    o.route = "fixed-pole";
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
    return o;
}

}  // namespace diracfit::fixed
