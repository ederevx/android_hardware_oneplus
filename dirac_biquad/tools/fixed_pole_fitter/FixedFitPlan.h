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

#include <cstdint>
#include <string>

#include "Criterion.h"
#include "Fitter.h"

// The one plan this fitter runs, with every choice the round that produced the HAL's
// signature made, fixed here and nowhere else. A value is a literal because the
// measurement fixed it, not because a caller left it unset: the tool exists to reproduce
// those coefficients, and a knob would let it stop being that.
namespace diracfit::fixed {

// The two sample rates the HAL's table carries, in the order the table is generated in.
inline constexpr int kRates[] = {44100, 48000};

// The fitted order: 24 sections put every route's exported peak under the 1 dB gate and
// was the best of the three orders the round measured.
inline constexpr int kSections = 24;

// The pole radius the export gate admits; the fit runs at the cap it will be published at.
inline constexpr double kPoleCap = 0.9995;

// One start: start 0 is the fixed logarithmic bank, and the jittered starts above it were
// measured separately, not needed for the published model.
inline constexpr int kStarts = 1;

// The base rung: eight rounds of two hundred iterations, then seven further rungs for the
// ladder to walk.
inline constexpr int kRounds = 8;
inline constexpr int kIters = 200;
inline constexpr int kLadderStages = 7;

// Auto-max 2 holds each rung at the budget it last escalated to and doubles only the axis
// a stalled rung chose: iterations first, then rounds.
inline constexpr int kAutoMax = 2;

// One colder retry if the export gate refuses the model at this cap.
inline constexpr int kExportCapRetries = 1;

// The random stream the higher starts draw from, and the start index this tool runs. The
// start-0 bank reads neither, but both are part of the record it publishes.
inline constexpr std::uint32_t kBaseSeed = 1234u;
inline constexpr int kStartOffset = 0;

// The product of the DAR FIR stage and the captured hdsound curve, which is what the
// signature bank is fitted to.
inline constexpr char kTarget[] = "product";

// Unweighted: the blend is the plain peak, with no loudness weighting.
inline constexpr char kCriterionKind[] = "none";
inline constexpr double kCriterionPhon = 70.0;
inline constexpr double kCriterionPercentileWeight = 0.0;
inline constexpr double kCriterionPeakWeight = 1.0;

// The measurement the published coefficients were fitted to, by content.
inline constexpr char kInputsSha256[] =
    "b27a507cc8b1fb794da27e846ddff95ed365d870414b41cf394387b97b8a2365";

// A record this tool writes for one rate. The caller supplies the path and the
// measurement digest; everything else is the plan above.
Options options_for(int rate, std::string out, std::string inputs_digest);

}  // namespace diracfit::fixed
