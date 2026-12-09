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

// The fitted order the plan runs at; the exported peak ceiling decides whether it holds.
// The phase lane's budget is the owner's, stated in phase-plan.json beside the measurement:
// nothing here derives it, and the plan refuses to run without a valid file.
struct PhasePlan {
    // Which lane the run publishes: the ladder's magnitude winner, or the phase lane's model when
    // one qualifies. The name travels in the plan file so a gate can require the lane it got.
    enum class Selection { kMagnitude, kPhase };
    Selection selection = Selection::kMagnitude;
    double peak_db = 0.0;   // the exported peak the lane may spend, in dB
    double sigma_db = 0.0;  // the ISO-weighted spread it may spend, zero meaning "pinned"
    int sweep = 0;          // halvings of one phase step the plan pays for
};

PhasePlan read_phase_plan(const std::string& path);

inline constexpr int kSections = 24;

// The pole radius the export gate admits; the fit runs at the cap it will be published at.
inline constexpr double kPoleCap = 0.9995;

// The one start the plan runs: the fixed logarithmic bank at offset 0, which is where the
// published coefficients came from.
inline constexpr int kLadderStarts = 1;

// The base rung: eight rounds of two hundred iterations, then seven further rungs for the
// ladder to walk.
inline constexpr int kRounds = 8;
inline constexpr int kIters = 200;
inline constexpr int kLadderStages = 7;

// Auto-max 2 escalates a rung's budget only on a stall, which is what the qualified
// records were fitted under; auto-max 1 doubles it at every paying stage instead.
inline constexpr int kAutoMax = 2;

// One colder retry if the export gate refuses the model at this cap.
inline constexpr int kExportCapRetries = 1;

// The random stream the higher starts draw from, and the start index this tool runs. The
// start-0 bank reads neither, but both are part of the record it publishes.
inline constexpr std::uint32_t kBaseSeed = 1234u;
inline constexpr int kStartOffset = 0;

// The DAR FIR stage summed with the captured hdsound bank, which the module drives from
// that stage's delayed input; the sum is what the signature bank is fitted to.
inline constexpr char kTarget[] = "sum";

// The one route the plan runs: RKFIT places its poles by rational relocation, which is the
// placement that carried every rate's exported peak under the ceiling.
inline constexpr char kRoute[] = "rkfit";

// The error budget the signature is published under: an export whose peak exceeds it is not
// this plan's answer, whatever its spread.
inline constexpr double kPeakCeiling = 0.1;

// The measurement the published coefficients were fitted to, by content: inputs.json, the
// captured DAR FIR taps and hdsound bank curves, 1825970 bytes, provisioned beside the
// binary and not tracked (.gitignore). Verify with `sha256sum inputs.json`; the fitter
// refuses any other bytes, so a substituted measurement cannot reach the bank.
inline constexpr char kInputsSha256[] =
    "8633163045c6db6ba7f5f34f861acf63410931cb73b50d6bb2c0e366e49d4d8b";

// A record this tool writes for one rate. The caller supplies the path and the
// measurement digest; everything else is the plan above.
Options options_for(int rate, std::string out, std::string inputs_digest, const PhasePlan& phase);

}  // namespace diracfit::fixed
