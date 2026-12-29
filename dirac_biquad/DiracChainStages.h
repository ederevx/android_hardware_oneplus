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

#include "DiracLimiter.h"

// The host chain's shared stage definitions and response-grid geometry.
//
// These are the constants both the filter that runs the chain and the planner
// that reasons about its response must agree on - the two limiter laws, the
// magnitude limit and the grids the plan is read from and verified against - so
// they live in one place and the plan builder can read the law's floor and the
// limit without depending on the filter. Constants only; no state.

namespace dirac_chain {

// The level stage: the recovered safelimiter law at its recovered values -- a
// 64-sample mean square, a symmetric one-pole in linear power (tau 2000 ms),
// the dB law at a -12.5 dBFS threshold and up to 9 dB of attenuation, shaped
// by release and attack poles (both tau 1000 ms). This chain owns the law's
// actuator, not the law: the band shaper applies the attenuation through the
// bend plan, so where the plan covers the response the law lands as that plan
// and where it finds nothing to bend it applies nothing; with no plan in force
// the stage is the law's own output, bit for bit.
//
// The DAR's 941 record stores max attenuation (9.0 dB) in key 1
// and threshold (-12.5 dBFS) in key 2.
inline constexpr DiracLimiter::Params kLevelStage = {
        -12.5f, 9.0f, 1.0f, 1.0e-4f, 64, true, 2000.0f, 0.0f,
        1000.0f, 1000.0f, true, 0.0f, false, 0u, 0u};

// The band detector: the recovered pslimiter's peak detector as each planned
// section runs it on its own band -- per-sample peak, 10 ms hold, 25 ms release
// pole, instant attack, 6 ms attack pole, and the -0.5 dBFS threshold the 503
// record carries. It only asks for a section's crossfade, so it carries neither
// look-ahead nor output bound, and its attenuation cap is the level law's own
// depth so a band can never ask for more than the chain may apply. The final
// ceiling owns the look-ahead, the reconstruction and the sample-peak bound, and
// the band-ask comparison found the module's 20 ms detector memory weakens the
// ask enough to credit no burst transfer.
inline constexpr DiracLimiter::Params kBandDetectorStage = {
        -0.5f, 50.0f, 1.0f, 1.0e-4f, 1, false, 0.0f, 10.0f,
        25.0f, 6.0000005f, true, 0.0f, false, 0u, 0u};

inline const DiracLimiter::Params &LevelStage() {
    return kLevelStage;
}

inline const DiracLimiter::Params &BandDetectorStage() {
    return kBandDetectorStage;
}

// No static headroom margin sits in front of the stages. The shaper bends only
// the bands in which the configured response violates the magnitude limit, and
// the final ceiling bounds its own output, so nothing the signature and the
// curve ask for can carry the chain past that ceiling; a fixed attenuation here
// would only take level away from a chain that is already bounded.
//
// The limit the response may not exceed: digital full scale, so with the shaper
// fully engaged no frequency it bends has a composite gain above unity.
inline constexpr double kMagnitudeLimit = 1.0;

// The 50 ms every fade in this chain runs over, so the sites cannot drift apart.
inline constexpr double kFadeMs = 50.0;
inline constexpr unsigned FadeSamples(unsigned sampleRateHz) { return sampleRateHz / 20; }

// The response grids the bend plan is read from and verified against, log-spaced
// in Omega = tan(pi*f/fs) from below the lowest band the voicing lifts to just
// under Nyquist. Omega is the coordinate an RBJ section's shape is uniform in, so
// 24 points per Omega-octave resolve a bend section's own curvature at every
// frequency, and 96 verify what the coarse grid placed between its points.
inline constexpr double kBendGridLowHz = 10.0;
inline constexpr double kBendGridHighFactor = 0.49;
inline constexpr double kBendGridPerOctave = 24.0;
inline constexpr double kBendCheckPerOctave = 96.0;

}  // namespace dirac_chain
