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

#include "Criterion.h"

#include <cmath>
#include <stdexcept>

#include "Iso226.h"

namespace diracfit {

namespace {

// The loudness level a run weights at unless it names another.
constexpr double kDefaultPhon = 70.0;

// The retired spellings: each one still names what replaced it, so a stored campaign recipe
// fails with its migration instead of reading as a typo.
struct Retired {
    std::string_view name;
    std::string_view message;
};

constexpr Retired kRetired[] = {
    {"--weighting",
     " is gone: loudness weighting is the default and --unweighted fits without it"},
    {"--variance-weight", " is gone: --percentile-weight names the blend"},
    {"--spread-weight",
     " is gone: the criterion blends the error's 80th percentile, so --percentile-weight "
     "names that term"},
    {"--reference-sigma",
     " is gone: both terms are dB on one grid, so a blend needs no reference scale"},
    {"--reference-peak",
     " is gone: both terms are dB on one grid, so a blend needs no reference scale"},
};

// The position of one option's own name, stepping over every operand: a value that happens to
// spell an option is still a value, so `--out --unweighted` names a file rather than asking for
// an unweighted fit. A repeated flag is refused by the caller's scan before this runs; the last
// occurrence is what this returns if it ever sees one.
int option_index(int argc, char** argv, std::string_view name) {
    int found = 0;
    for (int i = 1; i < argc;) {
        const std::string_view option(argv[i]);
        if (option == name) found = i;
        i += option == "--unweighted" ? 1 : 2;
    }
    return found;
}

// Whether a flag stands in the argument list at all, which is how a criterion tells a supplied
// value from its default.
bool supplied(int argc, char** argv, std::string_view name) {
    return option_index(argc, argv, name) != 0;
}

// One complete number beside a flag, or the default when the flag was never given: a partial
// parse would silently move every score in a campaign, so the whole argument has to land.
double number_beside(int argc, char** argv, std::string_view name, double def) {
    const int index = option_index(argc, argv, name);
    if (index == 0) return def;
    const std::string text(index + 1 < argc ? argv[index + 1] : "");
    size_t end = 0;
    double value = 0.0;
    try {
        value = std::stod(text, &end);
    } catch (const std::exception&) {
        end = 0;
    }
    if (text.empty() || end != text.size() || !std::isfinite(value))
        throw std::runtime_error(std::string(name) + " wants one finite number, not \"" + text +
                                 "\"");
    return value;
}

}  // namespace

bool Criterion::retired(std::string_view name) {
    for (const Retired& each : kRetired)
        if (each.name == name) return true;
    return false;
}

Criterion Criterion::from_cli(int argc, char** argv) {
    for (const Retired& each : kRetired)
        if (supplied(argc, argv, each.name))
            throw std::runtime_error(std::string(each.name) + std::string(each.message));
    const bool unweighted = supplied(argc, argv, "--unweighted");
    const double percentile = number_beside(argc, argv, "--percentile-weight", 0.0);
    // An explicit peak stands on its own; without one the peak takes the rest of the blend.
    const double peak = number_beside(argc, argv, "--peak-weight", 1.0 - percentile);
    return spec(unweighted ? "none" : "iso226",
                number_beside(argc, argv, "--phon", kDefaultPhon), percentile, peak);
}

Criterion Criterion::spec(const std::string& kind, double phon, double percentile_weight,
                          double peak_weight) {
    if (!(percentile_weight >= 0.0 && peak_weight >= 0.0 && percentile_weight <= 1.0 &&
          peak_weight <= 1.0))
        throw std::runtime_error("criterion: the blend weights must lie in 0..1");
    if (!(std::abs(percentile_weight + peak_weight - 1.0) <= 1e-9))
        throw std::runtime_error("criterion: the blend weights must sum to one");
    if (kind != "none" && kind != "iso226")
        throw std::runtime_error("criterion: unknown weighting " + kind);
    // A criterion spanning the whole grid stays inside the range every tabulated band
    // supports: 20 to 80 phon.
    if (kind == "iso226" && !(phon >= 20.0 && phon <= 80.0))
        throw std::runtime_error("criterion: ISO 226 spans the whole grid only within 20 to 80 phon");
    Criterion c;
    c.kind_ = kind;
    c.phon_ = phon;
    c.percentile_weight_ = percentile_weight;
    c.peak_weight_ = peak_weight;
    return c;
}

Criterion Criterion::with_weights(const std::vector<double>& frequencies) const {
    Criterion c = *this;
    c.weights_ = kind_ == "iso226" ? factors(frequencies) : std::vector<double>();
    return c;
}

std::vector<double> Criterion::factors(const std::vector<double>& frequencies) const {
    if (kind_ == "iso226") return Iso226::weights(frequencies, phon_);
    return std::vector<double>(frequencies.size(), 1.0);
}

double Criterion::of(const PayloadScore& s) const {
    return weighted() ? blend(s.p80, s.weighted_peak) : blend(s.p80, s.peak);
}

double Criterion::of(const Score& s) const {
    return weighted() ? blend(s.p80, s.weighted_peak) : blend(s.p80, s.peak);
}

double Criterion::factor(double frequency) const {
    return kind_ == "iso226" ? Iso226::sensitivity(frequency, phon_) : 1.0;
}

std::string Criterion::describe() const {
    if (is_bare_peak()) return "peak";
    const std::string blend_text = std::to_string(percentile_weight_) + "/" +
                                   std::to_string(peak_weight_);
    return kind_ + "@" + std::to_string(phon_) + " phon P80/peak " + blend_text;
}

}  // namespace diracfit
