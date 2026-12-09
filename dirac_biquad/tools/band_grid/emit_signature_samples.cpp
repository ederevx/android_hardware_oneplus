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
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <system_error>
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

// A point the grid returned with a usable unit-circle coordinate. An unwritten
// component stays NaN, and an all-zero pair is no unit-circle point at all.
bool IsDefinedPoint(const BiquadPoint &point) {
    return std::isfinite(point.cosW) && std::isfinite(point.sinW) &&
           std::isfinite(point.cos2W) && std::isfinite(point.sin2W) &&
           (point.cosW != 0.0 || point.sinW != 0.0) &&
           (point.cos2W != 0.0 || point.sin2W != 0.0);
}

// One grid's samples: every point the grid declares, evaluated. A point it left
// undefined is rebuilt at the frequency the grid gave for that index, so a
// recovered sample is the evaluation the planner itself would have made; a point
// whose frequency was withheld too is a defect in the grid, and fails the run
// rather than taking a neighbour's value.
bool FillSamples(unsigned rateHz, const char *grid, double pointsPerOctave, size_t capacity,
                 const DiracSignatureCoefficients &signature, std::vector<double> *samples) {
    const double undefined = std::numeric_limits<double>::quiet_NaN();
    std::vector<BiquadPoint> points(
            capacity, BiquadPoint{undefined, undefined, undefined, undefined});
    std::vector<double> hz(capacity, undefined);
    const size_t count =
            DiracBandGrid::Fill(rateHz, pointsPerOctave, capacity, points.data(), hz.data());
    if (count < 2 || count > capacity) {
        std::fprintf(stderr, "emit_signature_samples: invalid %s grid count at %u Hz\n", grid,
                     rateHz);
        return false;
    }

    samples->clear();
    samples->reserve(count);
    for (size_t index = 0; index < count; ++index) {
        BiquadPoint point = points[index];
        if (!IsDefinedPoint(point) && std::isfinite(hz[index]) && hz[index] > 0.0) {
            point = Biquad::PointAt(rateHz, hz[index]);
        }
        if (!IsDefinedPoint(point)) {
            std::fprintf(stderr, "emit_signature_samples: undefined %s point %zu at %u Hz\n",
                         grid, index, rateHz);
            return false;
        }
        // A zero magnitude is an evaluation like any other - a null in the
        // signature - and is written as the zero it is.
        const double value = DiracSignatureBank::MagnitudeAt(signature, point);
        if (!std::isfinite(value)) {
            std::fprintf(stderr, "emit_signature_samples: non-finite %s sample %zu at %u Hz\n",
                         grid, index, rateHz);
            return false;
        }
        samples->push_back(value);
    }
    return true;
}

bool FillRate(unsigned rateHz, Rate *rate) {
    DiracSignatureCoefficients signature;
    if (!DiracCurveDesign::Signature(rateHz, &signature)) {
        std::fprintf(stderr, "emit_signature_samples: no signature for %u Hz\n", rateHz);
        return false;
    }
    // The plan grid at the resolution the planner builds on, then the check grid
    // at the finer one the plan is verified and repaired on.
    if (!FillSamples(rateHz, "plan", dirac_chain::kBendGridPerOctave,
                     DiracBandPlanner::kMaxGridPoints, signature, &rate->plan) ||
        !FillSamples(rateHz, "check", dirac_chain::kBendCheckPerOctave,
                     DiracBandPlanner::kMaxCheckPoints, signature, &rate->check)) {
        return false;
    }
    rate->rateHz = rateHz;
    rate->planCount = rate->plan.size();
    rate->checkCount = rate->check.size();
    return true;
}

void EmitArray(FILE *out, const char *name, const std::vector<double> &samples) {
    std::fprintf(out, "inline constexpr double %s[%zu] = {\n", name, samples.size());
    for (size_t index = 0; index < samples.size(); ++index) {
        // Hexadecimal so the reader runs the generated doubles bit for bit.
        const bool endOfLine = index % 4 == 3 || index + 1 == samples.size();
        std::fprintf(out, "        %a,%s", samples[index], endOfLine ? "\n" : " ");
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
            const char *begin = argv[index];
            const char *end = begin + std::strlen(begin);
            unsigned rateHz = 0;
            const std::from_chars_result parsed = std::from_chars(begin, end, rateHz);
            // A rate whose band is empty has no grid to sample, so it is a
            // mistaken argument rather than a rate to skip.
            if (parsed.ec != std::errc{} || parsed.ptr != end ||
                dirac_chain::kBendGridLowHz >= dirac_chain::kBendGridHighFactor * rateHz) {
                std::fprintf(stderr, "emit_signature_samples: invalid band-grid rate '%s'\n",
                             begin);
                return 2;
            }
            rates.push_back(rateHz);
        }
    }
    if (outPath == nullptr || rates.empty()) {
        std::fprintf(stderr, "usage: emit_signature_samples --out <path> [--digest name=value ...] "
                             "<rate> [<rate> ...]\n");
        return 2;
    }
    std::sort(rates.begin(), rates.end());
    rates.erase(std::unique(rates.begin(), rates.end()), rates.end());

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
