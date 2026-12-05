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

#ifndef DIRACFIT_RESULT_H
#define DIRACFIT_RESULT_H

#include <limits>
#include <string>
#include <vector>

namespace diracfit {

// The bank as the generator emits it: a direct term and one real second-order row
// per section, in binary64, sharing no coordinate with the parameter vector.
struct Section {
    double e0 = 0.0;
    double e1 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;
};

struct Payload {
    double direct = 0.0;
    std::vector<Section> terms;
};

struct PayloadScore {
    double peak = 0.0;
    double signed_at_peak = 0.0;
    double at = 0.0;
    double rms = 0.0;
    double sigma = 0.0;   // the population standard deviation of the signed error
    double mean = 0.0;    // its mean, which rms and sigma differ by
    double pole_max = 0.0;
    double unity = 0.0;
    double reload_delta = 0.0;
    // The blend's first term: the error at the criterion's percentile rank, under this
    // record's own row factors.
    double p80 = 0.0;
    // The same curve under a per-row weighting, when the run asked for one: the largest
    // weighted error, its location, and the weighted spread the reports still print.
    double weighted_peak = 0.0;
    double weighted_at = 0.0;
    double weighted_sigma = 0.0;
    double weighted_mean = 0.0;
    double criterion = 0.0;
};

struct Score {
    double peak = 0.0;
    double signed_at_peak = 0.0;
    double at = 0.0;
    double rms = 0.0;
    double sigma = 0.0;
    // The error at the criterion's percentile rank, under the run's weighting: the first term
    // of the blend, so a stubborn band cannot hide inside a quieter majority.
    double p80 = 0.0;
    // The same pair under the run's weighting, so a criterion can rank a model residual the
    // way it ranks the exported payload.
    double weighted_peak = 0.0;
    double weighted_at = 0.0;
};

// Everything one pass over a residual vector yields: the score a run ranks by, the loss a
// step is accepted on, and whether every row it read was finite.
struct ResidualScore {
    Score score;
    double loss = 0.0;
    bool finite = false;
};

struct Result {
    int start = 0;
    double seed_peak = 0.0;
    Score score;
    PayloadScore payload;
    Payload bytes;
    std::vector<double> params;
    double pole_max = 0.0;
    // The provenance row: the exported score at the seed, the polish's own
    // accounting, and why it stopped.
    double initial_export = 0.0;
    // The seed this start actually used, in the route's own words.
    std::string seed;
    long long trials = 0;
    int last_model_improving_round = 0;
    const char* stop = "rounds-exhausted";
};

}  // namespace diracfit

#endif  // DIRACFIT_RESULT_H
