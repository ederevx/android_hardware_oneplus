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

#include "Ladder.h"

#include <cmath>

#include "Fitter.h"

namespace diracfit {

namespace {

// Criterion resolution for ladder continuation.
constexpr double kImprovement = 1e-6;

}  // namespace

void Ladder::continue_from_record(const std::string& path) {
    // The seed is this ladder's own record at this run's cap, so whatever seeded the first
    // stage no longer applies; a donor of another order seeds stage 0 only.
    options_.clear_seed();
    options_.init = path;
}

bool Ladder::note_stage(double previous, double now) {
    if (!(std::isfinite(previous) && std::isfinite(now) && previous > 0.0 && now > 0.0))
        return false;
    return now < previous - kImprovement;
}

}  // namespace diracfit
