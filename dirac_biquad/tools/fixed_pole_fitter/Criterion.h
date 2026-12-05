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

// What a run optimises: the per-row weighting and the blend of the error's percentile against
// its worst sample. One owner for both halves of the criterion, so the score a record carries,
// the key a run promotes on and the figure the harness checks cannot drift apart.
#ifndef DIRACFIT_CRITERION_H
#define DIRACFIT_CRITERION_H

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "Result.h"

namespace diracfit {

class Criterion {
public:
    Criterion() = default;

    // A criterion named on the command line, validated but not yet weighted: the grid the
    // weights apply to belongs to the caller, so it arrives with with_weights().
    static Criterion spec(const std::string& kind, double phon, double percentile_weight,
                          double peak_weight);

    // The criterion a run is named by on the command line, defaults included: loudness
    // weighting at the tabulated operating point, ranked on the weighted peak, unless
    // --unweighted says otherwise. One owner for the flags, so the fitter and the scorer
    // cannot drift apart on what a run optimises.
    static Criterion from_cli(int argc, char** argv);

    // Whether a spelling this criterion retired was used, so a caller's own argument scan can
    // skip its operand and let from_cli report the migration instead of a bare typo.
    static bool retired(std::string_view name);

    // The same criterion with one factor per row, built here so no caller forms its own.
    Criterion with_weights(const std::vector<double>& frequencies) const;

    // The percentile rank the blend's first term selects, and the formula name every record
    // this criterion scores carries: both fixed here, so neither is restated by a caller.
    static constexpr size_t kPercentileRank = 80;
    static constexpr const char* blend_formula() { return "p80_nearest_rank_peak_v1"; }

    // One factor per supplied frequency, 1.0 everywhere when this criterion is unweighted, so
    // a caller never indexes an empty vector or repeats the fallback.
    std::vector<double> factors(const std::vector<double>& frequencies) const;

    // Empty when every row counts equally.
    const std::vector<double>& weights() const { return weights_; }
    bool weighted() const { return !weights_.empty(); }
    const std::string& kind() const { return kind_; }
    double phon() const { return phon_; }
    double percentile_weight() const { return percentile_weight_; }
    double peak_weight() const { return peak_weight_; }
    // The bare peak criterion every record before the weighting used.
    bool is_bare_peak() const {
        return kind_ == "none" && percentile_weight_ == 0.0 && peak_weight_ == 1.0;
    }

    // The scalar, from the score a payload or a model residual produced.
    double of(const PayloadScore& s) const;
    double of(const Score& s) const;

    // The one blend both overloads use: the weighted error at the percentile rank against the
    // weighted peak when a weighting is active, the plain pair when it is not. Both terms are
    // dB on the same grid, so the weights state the tradeoff they name directly.
    double blend(double p80, double peak) const {
        return percentile_weight_ * p80 + peak_weight_ * peak;
    }

    // One line for a run's own report: the weighting, its level and the blend.
    std::string describe() const;

    // The factor this criterion gives one frequency, for callers that score off the grid.
    double factor(double frequency) const;

private:
    std::string kind_ = "none";
    double phon_ = 0.0;
    double percentile_weight_ = 0.0;
    double peak_weight_ = 1.0;
    std::vector<double> weights_;
};

}  // namespace diracfit

#endif
