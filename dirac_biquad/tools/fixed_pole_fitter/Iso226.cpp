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

// ISO 226:2003, clause 4: the tabulated parameters and the two equations they feed.
#include "Iso226.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace diracfit {

namespace {

// Table 1 of ISO 226:2003(E): frequency in Hz, alpha_f, L_U in dB, T_f in dB.
constexpr double kFrequencies[Iso226::kPoints] = {20.0,  25.0,  31.5,  40.0,  50.0,  63.0,
                                                  80.0,  100.0, 125.0, 160.0, 200.0, 250.0,
                                                  315.0, 400.0, 500.0, 630.0, 800.0, 1000.0,
                                                  1250.0, 1600.0, 2000.0, 2500.0, 3150.0,
                                                  4000.0, 5000.0, 6300.0, 8000.0, 10000.0,
                                                  12500.0};
constexpr double kAlpha[Iso226::kPoints] = {0.532, 0.506, 0.480, 0.455, 0.432, 0.409, 0.387,
                                            0.367, 0.349, 0.330, 0.315, 0.301, 0.288, 0.276,
                                            0.267, 0.259, 0.253, 0.250, 0.246, 0.244, 0.243,
                                            0.243, 0.243, 0.242, 0.242, 0.245, 0.254, 0.271,
                                            0.301};
constexpr double kLower[Iso226::kPoints] = {-31.6, -27.2, -23.0, -19.1, -15.9, -13.0, -10.3,
                                            -8.1,  -6.2,  -4.5,  -3.1,  -2.0,  -1.1,  -0.4,
                                            0.0,   0.3,   0.5,   0.0,   -2.7,  -4.1,  -1.0,
                                            1.7,   2.5,   1.2,   -2.1,  -7.1,  -11.2, -10.7,
                                            -3.1};
constexpr double kThreshold[Iso226::kPoints] = {78.5, 68.7, 59.5, 51.1, 44.0, 37.5, 31.5,
                                                 26.5, 22.1, 17.9, 14.4, 11.4, 8.6,  6.2,
                                                 4.4,  3.0,  2.2,  2.4,  3.5,  1.7,  -1.3,
                                                 -4.2, -6.0, -5.4, -1.5, 6.0,  12.6, 13.9,
                                                 12.3};

// The band that carries f: the tabulated frequency at or below it, and the nearest band
// outside the table so the ends stay weighted.
int band(double f) {
    int i = 0;
    while (i + 1 < Iso226::kPoints && kFrequencies[i + 1] <= f) ++i;
    return i;
}

// The 10^(x/10) form both equations use, written once.
double decade(double x) { return std::pow(10.0, x / 10.0); }

}  // namespace

double Iso226::spl(double phon, double f) {
    if (!(phon > 0.0) || !std::isfinite(phon) || !(f > 0.0) || !std::isfinite(f))
        throw std::runtime_error("iso226: a loudness level and a frequency must be positive");
    const int i = band(f);
    const double alpha = kAlpha[i];
    const double af = 4.47e-3 * (std::pow(10.0, 0.025 * phon) - 1.15) +
                      std::pow(0.4 * decade(kThreshold[i] + kLower[i]) / 1e9, alpha);
    if (!(af > 0.0)) throw std::runtime_error("iso226: Equation (1) left its domain");
    return (10.0 / alpha) * std::log10(af) - kLower[i] + 94.0;
}

double Iso226::loudness_level(double spl_db, double f) {
    if (!std::isfinite(spl_db) || !(f > 0.0) || !std::isfinite(f))
        throw std::runtime_error("iso226: a level and a frequency must be finite and positive");
    const int i = band(f);
    const double alpha = kAlpha[i];
    const double b = std::pow(0.4 * decade(spl_db + kLower[i]) / 1e9, alpha) -
                     std::pow(0.4 * decade(kThreshold[i] + kLower[i]) / 1e9, alpha) + 0.005135;
    if (!(b > 0.0)) throw std::runtime_error("iso226: Equation (2) left its domain");
    return 40.0 * std::log10(b) + 94.0;
}

// d L_N / d L_p from Equation (2): B = u^alpha - c + 0.005135 with u = 0.4 10^((L_p+L_U)/10-9),
// so dL_N/dL_p = 40 * (1/(B ln10)) * d(u^alpha)/dL_p = 4 * alpha * u^alpha / B. One owner: both
// the single-frequency query and the band table above the fold read it.
static double slope_at(double level, int i) {
    const double alpha = kAlpha[i];
    const double u = std::pow(0.4 * decade(level + kLower[i]) / 1e9, alpha);
    const double b =
        u - std::pow(0.4 * decade(kThreshold[i] + kLower[i]) / 1e9, alpha) + 0.005135;
    if (!(b > 0.0)) throw std::runtime_error("iso226: the sensitivity left its domain");
    return 4.0 * alpha * u / b;
}

double Iso226::sensitivity(double f, double phon) {
    const double at_f = slope_at(spl(phon, f), band(f));
    const double at_anchor = slope_at(spl(phon, kAnchorHz), band(kAnchorHz));
    if (!(at_anchor > 0.0)) throw std::runtime_error("iso226: the anchor slope is not positive");
    return at_f / at_anchor;
}

std::vector<double> Iso226::weights(const std::vector<double>& f, double phon) {
    // One slope per band, then the anchor's own, so the derivative and its normalisation are
    // formed 30 times for a 20040-row grid instead of twice per row.
    std::array<double, kPoints> slope{};
    for (int i = 0; i < kPoints; ++i)
        slope[size_t(i)] = slope_at(spl(phon, band_centre(i)), i);
    const double anchor = slope[size_t(band(kAnchorHz))];
    if (!(anchor > 0.0)) throw std::runtime_error("iso226: the anchor slope is not positive");
    std::vector<double> w;
    w.reserve(f.size());
    for (double x : f) w.push_back(slope[size_t(band(x))] / anchor);
    return w;
}

double Iso226::band_centre(int band) {
    if (band < 0 || band >= kPoints) throw std::runtime_error("iso226: no such band");
    return kFrequencies[band];
}

}  // namespace diracfit
