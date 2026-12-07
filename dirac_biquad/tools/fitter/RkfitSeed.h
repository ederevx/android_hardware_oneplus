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
#ifndef DIRACFIT_RKFIT_SEED_H
#define DIRACFIT_RKFIT_SEED_H

#include <cstdint>
#include <string>
#include <vector>

#include "Criterion.h"
#include "Seed.h"

namespace diracfit {

class RowPool;
struct Grid;

// RKFIT-style projected rational relocation: the poles a bank starts with are moved towards the
// poles that make the measured response a rational function of the lowest achievable degree,
// before the polish ever sees them.
//
// Each sweep builds the rational basis [1, q/d_s, q^2/d_s] from the current denominators, finds
// the denominator direction whose product with the measured response is most nearly inside that
// numerator space (the smallest singular vector of the projected response), and reads the new
// poles off a generalized eigenproblem whose finite roots are that direction's zeros. Row weights
// come from the criterion and, between sweeps, from Lawson's rule on the weighted residual, so a
// sweep spends its resolution where the last one left error.
//
// Berljafa and Guettel, "The RKFIT Algorithm for Nonlinear Rational Approximation", SIAM Journal
// on Scientific Computing 39 (2017) A2049-A2071.
class RkfitSeed final : public Seed {
  public:
    void configure(int k, int rate, double cap, std::uint32_t base_seed, int start_offset,
                   int sweeps, Criterion criterion);

    // Places every start, or refuses: a start whose relocation does not produce a usable bank is
    // never passed to the polish under this route's name.
    bool prepare(const Grid& g, int starts, RowPool* pool);

    bool place(int start, Placement& out) const override;
    std::string label() const override { return "rkfit"; }

    // Which stage refused, named, so a run says why rather than reporting an empty placement.
    const std::string& failure() const { return failure_; }

    // The relocation kernel itself: `from` supplies the starting denominators, `out` receives the
    // best relocated bank it reached. Exposed so the harness drives this kernel rather than a
    // copy of it, and so a relocation can be checked against poles that are known in advance.
    static bool relocate(const Grid& g, const std::vector<Section>& from, int k, double cap,
                         int sweeps, const Criterion& criterion, std::vector<Section>& out,
                         int& accepted, int* stabilised, const char** stage,
                         RowPool* pool = nullptr);

  private:
    std::vector<std::vector<Section>> placements_;
    std::string failure_;
    Criterion criterion_;
    int k_ = 16;
    int rate_ = 44100;
    double cap_ = 0.9976;
    std::uint32_t base_seed_ = 1234u;
    int start_offset_ = 0;
    int sweeps_ = 6;
};

}  // namespace diracfit

#endif  // DIRACFIT_RKFIT_SEED_H
