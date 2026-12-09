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
// Generates the signature's sampled magnitude for a set of sample rates: stage
// three of the plan's precomputation, kept apart from the signature coefficients
// (stage one) and from the grid geometry the samples are indexed by (stage two).
//
// The samples are the signature's own |H| at DiracBandGrid's points, which is
// what DiracBandPlanner multiplies the seven user bands into. A rate the header
// carries skips evaluating the signature at every grid point; a rate it does not
// carry evaluates it as before.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "Biquad.h"
#include "DiracBandGrid.h"
#include "DiracBandPlanner.h"
#include "DiracChainStages.h"
#include "DiracCurveDesign.h"
#include "DiracSignatureBank.h"

namespace {

struct Rate {
    unsigned rateHz = 0;
    size_t planCount = 0;
    size_t checkCount = 0;
    std::vector<double> plan;
    std::vector<double> check;
};

struct Digest {
    std::string name;
    std::string value;
};

bool FillRate(unsigned rateHz, Rate *rate) {
    DiracSignatureCoefficients signature;
    if (!DiracCurveDesign::Signature(rateHz, &signature)) {
        std::fprintf(stderr, "emit_signature_samples: no signature for %u Hz\n", rateHz);
        return false;
    }
    rate->rateHz = rateHz;
    rate->plan.resize(DiracBandPlanner::kMaxGridPoints);
    rate->check.resize(DiracBandPlanner::kMaxCheckPoints);
    std::vector<BiquadPoint> points;

    // The plan grid, at the resolution the planner builds on.
    points.resize(DiracBandPlanner::kMaxGridPoints);
    rate->planCount = DiracBandGrid::Fill(rateHz, dirac_chain::kBendGridPerOctave,
                                          DiracBandPlanner::kMaxGridPoints, points.data(), nullptr);
    for (size_t index = 0; index < rate->planCount; ++index) {
        rate->plan[index] = DiracSignatureBank::MagnitudeAt(signature, points[index]);
    }

    // The check grid, at the resolution the plan is verified and repaired on.
    points.resize(DiracBandPlanner::kMaxCheckPoints);
    rate->checkCount = DiracBandGrid::Fill(rateHz, dirac_chain::kBendCheckPerOctave,
                                           DiracBandPlanner::kMaxCheckPoints, points.data(), nullptr);
    for (size_t index = 0; index < rate->checkCount; ++index) {
        rate->check[index] = DiracSignatureBank::MagnitudeAt(signature, points[index]);
    }

    // Emit exactly the samples that were filled: the vectors were grown to the
    // grids' capacity, and an array declared at capacity would pad the artifact.
    if (rate->planCount < 2 || rate->checkCount < 2) {
        std::fprintf(stderr, "emit_signature_samples: %u Hz filled no grid\n", rateHz);
        return false;
    }
    rate->plan.resize(rate->planCount);
    rate->check.resize(rate->checkCount);
    for (const double value : rate->plan) {
        if (!std::isfinite(value)) {
            std::fprintf(stderr, "emit_signature_samples: non-finite sample at %u Hz\n", rateHz);
            return false;
        }
    }
    for (const double value : rate->check) {
        if (!std::isfinite(value)) {
            std::fprintf(stderr, "emit_signature_samples: non-finite sample at %u Hz\n", rateHz);
            return false;
        }
    }
    return true;
}

void EmitArray(FILE *out, const char *name, const std::vector<double> &samples) {
    std::fprintf(out, "inline constexpr double %s[%zu] = {\n", name, samples.size());
    for (size_t index = 0; index < samples.size(); ++index) {
        // Hexadecimal so the reader runs the generated doubles bit for bit.
        std::fprintf(out, "        %a,%s", samples[index], (index % 4 == 3) ? "\n" : " ");
    }
    if (samples.size() % 4 != 0) {
        std::fprintf(out, "\n");
    }
    std::fprintf(out, "};\n\n");
}

}  // namespace

int main(int argc, char **argv) {
    const char *outPath = nullptr;
    const char *toolchain = nullptr;
    const char *flags = nullptr;
    std::vector<unsigned> rates;
    std::vector<Digest> digests;
    for (int index = 1; index < argc; ++index) {
        if (std::strcmp(argv[index], "--out") == 0 && index + 1 < argc) {
            outPath = argv[++index];
        } else if (std::strcmp(argv[index], "--toolchain") == 0 && index + 1 < argc) {
            toolchain = argv[++index];
        } else if (std::strcmp(argv[index], "--flags") == 0 && index + 1 < argc) {
            flags = argv[++index];
        } else if (std::strcmp(argv[index], "--digest") == 0 && index + 1 < argc) {
            const char *pair = argv[++index];
            const char *equals = std::strchr(pair, '=');
            if (equals == nullptr) {
                std::fprintf(stderr, "emit_signature_samples: --digest wants name=value\n");
                return 2;
            }
            digests.push_back({std::string(pair, static_cast<size_t>(equals - pair)),
                               std::string(equals + 1)});
        } else if (argv[index][0] == '-') {
            std::fprintf(stderr, "emit_signature_samples: unknown option %s\n", argv[index]);
            return 2;
        } else {
            rates.push_back(static_cast<unsigned>(std::strtoul(argv[index], nullptr, 10)));
        }
    }
    if (outPath == nullptr || rates.empty()) {
        std::fprintf(stderr, "usage: emit_signature_samples --out <path> [--digest name=value ...] "
                             "<rate> [<rate> ...]\n");
        return 2;
    }
    std::sort(rates.begin(), rates.end());
    rates.erase(std::unique(rates.begin(), rates.end()), rates.end());
    for (const unsigned rate : rates) {
        if (rate == 0) {
            std::fprintf(stderr, "emit_signature_samples: a rate of zero has no signature\n");
            return 1;
        }
    }

    std::vector<Rate> filled;
    for (const unsigned rateHz : rates) {
        Rate rate;
        if (!FillRate(rateHz, &rate)) {
            return 1;
        }
        filled.push_back(std::move(rate));
    }

    FILE *out = std::fopen(outPath, "w");
    if (out == nullptr) {
        std::fprintf(stderr, "emit_signature_samples: cannot write %s\n", outPath);
        return 1;
    }

    std::fprintf(out, "// GENERATED by tools/band_grid/emit_signature_samples.cpp -- do not edit.\n");
    std::fprintf(out, "// Regenerate: make -C tools/band_grid generate RATES='");
    for (size_t index = 0; index < rates.size(); ++index) {
        std::fprintf(out, "%s%u", index ? " " : "", rates[index]);
    }
    std::fprintf(out, "' OUT=../../DiracBandGridSignatureTable.h\n");
    std::fprintf(out, "//\n");
    std::fprintf(out, "// The Dirac signature's magnitude at the band grid's own points, one pair of\n");
    std::fprintf(out, "// arrays per rate: the plan builder multiplies the seven user bands into these\n");
    std::fprintf(out, "// instead of evaluating the signature at every point of every build. The grid\n");
    std::fprintf(out, "// is DiracBandGrid's, so the samples are indexed by the points the builder reads;\n");
    std::fprintf(out, "// a rate no row carries evaluates the signature as before.\n");
    std::fprintf(out, "//\n");
    if (toolchain != nullptr) {
        std::fprintf(out, "// toolchain %s\n", toolchain);
    }
    if (flags != nullptr) {
        std::fprintf(out, "// flags %s\n", flags);
    }
    for (const Digest &digest : digests) {
        std::fprintf(out, "// input %s %s\n", digest.name.c_str(), digest.value.c_str());
    }
    for (const Rate &rate : filled) {
        std::fprintf(out, "// %u Hz: plan %zu points, check %zu points\n", rate.rateHz,
                     rate.planCount, rate.checkCount);
    }
    std::fprintf(out, "\n#pragma once\n\n#include <stddef.h>\n\n");
    std::fprintf(out, "namespace dirac_band_grid_signature {\n\n");
    std::fprintf(out, "struct Row {\n");
    std::fprintf(out, "    unsigned rateHz;\n");
    std::fprintf(out, "    size_t planCount;\n");
    std::fprintf(out, "    size_t checkCount;\n");
    std::fprintf(out, "    const double *plan;\n");
    std::fprintf(out, "    const double *check;\n");
    std::fprintf(out, "};\n\n");
    for (const Rate &rate : filled) {
        char name[64];
        std::snprintf(name, sizeof(name), "kPlan%u", rate.rateHz);
        EmitArray(out, name, rate.plan);
        std::snprintf(name, sizeof(name), "kCheck%u", rate.rateHz);
        EmitArray(out, name, rate.check);
    }
    std::fprintf(out, "inline constexpr Row kRows[] = {\n");
    for (const Rate &rate : filled) {
        std::fprintf(out, "        {%uu, %zu, %zu, kPlan%u, kCheck%u},\n", rate.rateHz,
                     rate.planCount, rate.checkCount, rate.rateHz, rate.rateHz);
    }
    std::fprintf(out, "};\n\n}  // namespace dirac_band_grid_signature\n");

    const bool ok = std::fclose(out) == 0;
    if (!ok) {
        std::fprintf(stderr, "emit_signature_samples: cannot finish %s\n", outPath);
        return 1;
    }
    std::printf("emit_signature_samples: wrote %s (%zu rates)\n", outPath, filled.size());
    return 0;
}
