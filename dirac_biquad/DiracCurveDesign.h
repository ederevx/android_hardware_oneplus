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

#include <stddef.h>
#include <stdint.h>

#include "Biquad.h"
#include "DiracLimiter.h"
#include "DiracSignatureTable.h"

// The fixed signature as the chain runs it: a direct term plus one real
// second-order term per pole, as generated. At a designed rate these are the
// generated doubles; at any other rate they are those terms mapped onto it.
struct DiracSignatureCoefficients {
    double direct = 1.0;
    size_t termCount = 0;
    DiracSignatureTerm terms[DiracSignatureTable::kMaxTermCount] = {};
};

// The dynamics a signature runs with: the level-law parameters it engages the
// shaper through, and the profile they came from. A profile can only move when
// that law engages, how far it pulls down and how much work reaches the peak
// stage; it cannot move the signature's own response, which is the fixed
// transfer function the coefficients above describe.
//
// The default is the recovered stage unchanged, so a design that names no
// profile runs vendor parity. The peak stage stays chain-wide and has no field
// here for the same reason: nothing measured it as a function of the design.
struct DiracSignatureDynamics {
    DiracLimiter::Params level;
    uint32_t profileId = 0;  // 0 is the recovered level law with no overrides
};

// The chain's designed response: the fixed Dirac signature followed by the seven
// user EQ bands, built for a stream rate and a set of half-dB band gains.
//
// One owner, so the response a plan is read from is the response the chain runs.
// Stateless: every method is static, the same shape as the generated table.
//
// The band shape is the Dirac equalizer's own model: the app's EqCurveView
// reduces each band to the small-signal limit of the RBJ peaking response, a
// rational Lorentzian in (cos w - cos w0), and builds it with
// alpha = sin(w0)/2. In RBJ terms alpha = sin(w0)/(2Q), so the Dirac bands are
// Q = 1.0, which is exactly what this design uses. It is therefore the same
// second-order peaking bank, at the same centres and the same Q, in the same
// low-to-high order.
class DiracCurveDesign {
  public:
    static constexpr size_t kBandCount = 7;

    static constexpr double kBandCenterHz[kBandCount] = {
            68.0, 165.0, 400.0, 972.0, 2000.0, 6000.0, 14000.0};

    // The fixed signature for the stream rate, ready for the bank. At a designed
    // rate these are the generated term doubles unchanged; at any other rate they
    // are those terms carried onto it. False for a rate the map cannot realise.
    //
    // The dynamics that design runs with come back through `dynamics` when the
    // caller asks for them, resolved from the same nearest design, so the law the
    // shaper applies and the response the bank runs cannot come from two
    // different designs.
    static bool Signature(unsigned sampleRateHz, DiracSignatureCoefficients *out,
                          DiracSignatureDynamics *dynamics = nullptr);

    // The dynamics alone, for the planner, which needs the law's floor far more
    // often than the coefficients. False for a rate no design can serve.
    static bool Dynamics(unsigned sampleRateHz, DiracSignatureDynamics *out);

    // The seven user EQ sections from the half-dB band gains.
    static void UserBands(unsigned sampleRateHz, const int gainsHalfDb[kBandCount],
                          Biquad out[kBandCount]);
};
