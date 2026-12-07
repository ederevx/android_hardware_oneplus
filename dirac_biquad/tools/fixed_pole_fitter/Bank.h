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

#ifndef DIRACFIT_BANK_H
#define DIRACFIT_BANK_H

#include <complex>
#include <span>
#include <vector>

#include <Eigen/Core>

#include "Result.h"

namespace diracfit {

// One section's pole, in the terms a placement is described in.
struct Pole {
    double angle = 0.0;
    double radius = 0.0;
};

// The shipped bank's parameter coordinates, owned in one place. Every seed - geometric,
// random, rational, folded - is placed through this class, so the mapping between a
// section's denominator and the stored parameters exists once and cannot drift apart
// between callers.
class Bank {
  public:
    Bank(int sections, double cap);

    int sections() const noexcept { return k_; }
    double cap() const noexcept { return cap_; }

    // A zero coefficient vector of the bank's shape.
    Eigen::VectorXd zeros() const;

    // One section, from its own denominator 1 + a1 q + a2 q^2.
    void place(int s, double a1, double a2, Eigen::VectorXd& p) const;

    // A whole pole set, each section's denominators built from its radius and angle.
    void place(const std::vector<Pole>& poles, Eigen::VectorXd& p) const;

    // A whole section list, taken as the denominators they are: only a1 and a2 are read
    // (the emitted numerators e0 and e1 are re-solved), and a2 may be negative for two
    // real poles of opposite sign.
    void place(const std::vector<Section>& sections, Eigen::VectorXd& p) const;

    // The sections a pole set describes, for callers that work in sections.
    static std::vector<Section> sections_of(const std::vector<Pole>& poles);

    // The sections a set of z-plane roots describes: each conjugate pair one section, the real
    // roots paired after sorting. A root outside the unit circle is reflected into it and a
    // radius beyond this bank's cap is pulled inside, the number of both counted through
    // `stabilised` for the caller's report. A set this bank cannot hold fails rather than
    // being patched, so a realization never hands the polish a bank it does not describe.
    bool sections_of(std::span<const std::complex<double>> poles, std::vector<Section>& out,
                     int* stabilised = nullptr) const;

    // The physical denominators a parameter vector holds under this bank's cap; the
    // numerators are not read.
    std::vector<Section> sections(const Eigen::VectorXd& p) const;

  private:
    int k_;
    double cap_;
};

// The stored coordinates sit strictly inside [-1, 1]; this is the single clamp the
// mapping applies.
constexpr double kBankDelta = 1e-8;

}  // namespace diracfit

#endif  // DIRACFIT_BANK_H
