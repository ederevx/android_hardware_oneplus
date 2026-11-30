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

#include "DiracLimiter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>

namespace {

// ln(10)/20: gain = 10^(-attenuationDb/20).
constexpr float kLn10Over20 = 0.115129254758358f;

// log2 to dB, for an amplitude and for a power respectively.
constexpr float kAmplitudeKdbPerLog2 = 6.020599913279624f;
constexpr float kPowerKdbPerLog2 = 3.010299956639812f;

// The law's time base: a configured time constant is expressed per second and
// the smoothing updates once per detector window.
constexpr double kRatePerSecond = 1000.0;

constexpr float kLevelFloorDb = -120.0f;

// One-pole coefficient for a windowed update, a = 1 - exp(-1000 / (Q * tau)),
// where Q is the number of updates per second (rate / window).
float TimeConstantCoef(unsigned sampleRateHz, unsigned window, float tauMs) {
    if (sampleRateHz == 0 || window == 0) {
        return 0.0f;
    }
    // tau -> 0 is the limit that follows the input immediately; returning 0
    // here would freeze the pole instead (a zero coefficient keeps the state),
    // and a stage with one zero and one positive time constant would then be
    // stuck.
    if (tauMs <= 0.0f) {
        return 1.0f;
    }
    const double updatesPerSecond = static_cast<double>(sampleRateHz) / static_cast<double>(window);
    return static_cast<float>(1.0 - std::exp(-kRatePerSecond / (updatesPerSecond * tauMs)));
}

unsigned SamplesForMs(float milliseconds, unsigned sampleRateHz) {
    return static_cast<unsigned>(
            std::lround(static_cast<double>(sampleRateHz) * milliseconds / 1000.0));
}

}  // namespace

bool DiracLimiter::Configure(unsigned sampleRateHz, unsigned channelCount,
                             const Params &params) {
    configured_ = false;
    if (sampleRateHz == 0 || channelCount == 0 || channelCount > kMaxChannels ||
        params.window == 0 || params.slope == 0.0f) {
        return false;
    }

    const unsigned delaySamples = SamplesForMs(params.lookaheadMs, sampleRateHz);
    size_t delayCount;
    if (__builtin_mul_overflow(static_cast<size_t>(kMaxChannels),
                               static_cast<size_t>(delaySamples), &delayCount) ||
        delayCount > std::numeric_limits<size_t>::max() / sizeof(float)) {
        return false;
    }
    delay_.reset(delayCount != 0 ? new (std::nothrow) float[delayCount] : nullptr);
    if (delayCount != 0 && delay_ == nullptr) {
        return false;
    }

    params_ = params;
    kdbPerLog2_ = params.energyDetector ? kPowerKdbPerLog2 : kAmplitudeKdbPerLog2;
    levelMemoryCoef_ = TimeConstantCoef(sampleRateHz, params.window, params.levelMemoryMs);
    releaseCoef_ = TimeConstantCoef(sampleRateHz, params.window, params.releaseMs);
    attackCoef_ = TimeConstantCoef(sampleRateHz, params.window, params.attackMs);
    holdSamples_ = SamplesForMs(params.peakHoldMs, sampleRateHz);
    delaySamples_ = delaySamples;

    // The ceiling's law and the detector's law are the same one, so a slope of
    // one lets the ceiling's level-to-dB-to-gain round trip be precomputed as a
    // division; see BoundGain. A config the collapse does not cover keeps the dB
    // form.
    boundLinear_ = params.hardBound && params.slope == 1.0f && params.kneeDb >= 0.0f;
    if (boundLinear_) {
        const float halfKnee = 0.5f * params.kneeDb;
        boundThresholdLinear_ =
                static_cast<float>(std::exp((params.thresholdDb + halfKnee) * kLn10Over20));
        boundFloorGain_ = static_cast<float>(std::exp(-params.maxAttenuationDb * kLn10Over20));
        boundKneeGain_ = static_cast<float>(std::exp(halfKnee * kLn10Over20));
        boundKneeInverse_ = 1.0f / boundKneeGain_;
    }

    // The true-peak detector evaluates (P-1) fractional phases at p/P between
    // samples with a windowed-sinc of L = 2*taps coefficients, so it estimates
    // the reconstruction between samples and not the samples alone. The window
    // is a Hann of half-width 64 samples, which is nearly flat over the support
    // and so approaches the truncated ideal sinc; every phase is normalised to
    // unit DC gain, so a constant input is reproduced at every phase.
    truePeakTaps_ = params.truePeakTaps;
    if (truePeakTaps_ > kMaxTruePeakTaps) {
        truePeakTaps_ = kMaxTruePeakTaps;
    }
    truePeakPhases_ = params.truePeakPhases;
    if (truePeakPhases_ > kMaxTruePeakPhases) {
        truePeakPhases_ = kMaxTruePeakPhases;
    }
    if (truePeakPhases_ < 2) {
        truePeakPhases_ = 0;
    }
    // An interpolation computed at sample n spans n-L+1..n, which the delay
    // line must still hold when the estimate is logged: L-1 <= delaySamples_.
    // Clamp rather than bypass, so a config that asks for a longer kernel than
    // the look-ahead keeps a (shallower) ceiling.
    if (params.hardBound && truePeakTaps_ > 0 && delaySamples_ > 0 &&
        2 * truePeakTaps_ - 1 > delaySamples_) {
        truePeakTaps_ = (delaySamples_ + 1) / 2;
        if (truePeakTaps_ == 0) {
            truePeakTaps_ = 1;
        }
    }
    truePeakLength_ = truePeakPhases_ != 0 ? 2 * truePeakTaps_ : 0;
    std::fill(truePeakCoef_, truePeakCoef_ + kMaxTruePeakPhases * 2 * kMaxTruePeakTaps,
              0.0f);
    // One coefficient set per fractional phase p/P, p = 1..P-1; the sample
    // itself is covered by |x| in the caller. Every phase is normalised to unit
    // DC gain, so a constant input is reproduced at every phase.
    if (truePeakLength_ > 0) {
        double unnormalised[2 * kMaxTruePeakTaps] = {};
        for (unsigned phase = 1; phase < truePeakPhases_; ++phase) {
            const double fraction = static_cast<double>(phase) / truePeakPhases_;
            const double center = static_cast<double>(truePeakTaps_ - 1) + fraction;
            double sum = 0.0;
            for (unsigned k = 0; k < truePeakLength_; ++k) {
                const double t = center - static_cast<double>(k);
                const double sinc = (t == 0.0) ? 1.0
                                               : std::sin(M_PI * t) / (M_PI * t);
                const double window = 0.5 * (1.0 + std::cos(M_PI * t / 64.0));
                unnormalised[k] = sinc * window;
                sum += unnormalised[k];
            }
            float *phaseCoef = truePeakCoef_ + (phase - 1) * truePeakLength_;
            if (sum != 0.0) {
                for (unsigned k = 0; k < truePeakLength_; ++k) {
                    phaseCoef[k] = static_cast<float>(unnormalised[k] / sum);
                }
            }
        }
    }

    // Fold the table for evaluation: the phases mirror each other, because a
    // phase and its mirror weight the same sample pairs with the same
    // coefficients in the opposite order. A pair's larger magnitude is then the
    // sum of its two half-kernel dot products over two, and the middle phase of
    // an even count is symmetric with itself and needs only one. Deriving the
    // folded sets from one side of each pair makes the mirror exact instead of
    // leaving it to two independently rounded tables.
    truePeakPairs_ = 0;
    truePeakMiddlePhase_ = false;
    std::fill(truePeakEven_, truePeakEven_ + kMaxTruePeakPairs * kMaxTruePeakTaps, 0.0f);
    std::fill(truePeakOdd_, truePeakOdd_ + kMaxTruePeakPairs * kMaxTruePeakTaps, 0.0f);
    std::fill(truePeakMiddle_, truePeakMiddle_ + kMaxTruePeakTaps, 0.0f);
    if (truePeakLength_ > 0) {
        const unsigned half = truePeakLength_ / 2;
        const unsigned pairs = (truePeakPhases_ - 1) / 2;
        for (unsigned pair = 0; pair < pairs; ++pair) {
            const float *phaseCoef = truePeakCoef_ + pair * truePeakLength_;
            float *even = truePeakEven_ + pair * half;
            float *odd = truePeakOdd_ + pair * half;
            for (unsigned k = 0; k < half; ++k) {
                even[k] = phaseCoef[k] + phaseCoef[truePeakLength_ - 1 - k];
                odd[k] = phaseCoef[k] - phaseCoef[truePeakLength_ - 1 - k];
            }
        }
        if (truePeakPhases_ % 2 == 0) {
            truePeakMiddlePhase_ = true;
            const float *phaseCoef = truePeakCoef_ + (truePeakPhases_ / 2 - 1) * truePeakLength_;
            for (unsigned k = 0; k < half; ++k) {
                truePeakMiddle_[k] = phaseCoef[k];
            }
        }
        truePeakPairs_ = pairs;
    }

    channelCount_ = channelCount;
    Reset();
    configured_ = true;
    return true;
}

void DiracLimiter::SetMaxAttenuationDb(float maxAttenuationDb) {
    params_.maxAttenuationDb = maxAttenuationDb;
    if (boundLinear_) {
        // The ceiling's linear-domain floor is the same cap, so it moves with
        // it. The dB form reads the cap from params_ on every evaluation.
        boundFloorGain_ = static_cast<float>(std::exp(-maxAttenuationDb * kLn10Over20));
    }
}

void DiracLimiter::Reset() {
    for (unsigned ch = 0; ch < kMaxChannels; ++ch) {
        channels_[ch] = Envelope{};
    }
    if (delay_ != nullptr) {
        std::fill_n(delay_.get(), static_cast<size_t>(kMaxChannels) * delaySamples_, 0.0f);
    }
}

float DiracLimiter::TargetDb(float levelDb) const {
    const float excess = std::max(0.0f, params_.slope * (levelDb - params_.thresholdDb));
    float attenuation;
    if (excess <= 0.0f) {
        attenuation = 0.0f;
    } else if (params_.kneeDb > 0.0f && excess < params_.kneeDb) {
        attenuation = (excess * excess) / (2.0f * params_.kneeDb);
    } else {
        attenuation = excess - 0.5f * params_.kneeDb;
    }
    return std::min(attenuation, params_.maxAttenuationDb);
}

float DiracLimiter::BoundGain(double level) const {
    if (!boundLinear_) {
        const float levelDb = level > 0.0
                                      ? kdbPerLog2_ * static_cast<float>(std::log2(level))
                                      : kLevelFloorDb;
        return std::exp(-TargetDb(levelDb) * kLn10Over20);
    }
    if (level <= 0.0) {
        return 1.0f;
    }
    const double ratio = static_cast<double>(boundThresholdLinear_) / level;
    if (ratio >= static_cast<double>(boundKneeGain_)) {
        return 1.0f;
    }
    if (ratio > static_cast<double>(boundKneeInverse_)) {
        // The knee is quadratic in dB, not in the level, so this kneeDb-wide band
        // keeps the dB form; everywhere else the law is the linear ratio.
        const float levelDb = kdbPerLog2_ * static_cast<float>(std::log2(level));
        return std::exp(-TargetDb(levelDb) * kLn10Over20);
    }
    return static_cast<float>(std::max(ratio, static_cast<double>(boundFloorGain_)));
}

float DiracLimiter::Gain(unsigned channel) const {
    if (!configured_ || channel >= channelCount_) {
        return 1.0f;
    }
    return channels_[channel].gain;
}

float DiracLimiter::ProcessSample(float x, unsigned channel) {
    // A non-finite input poisons the detector, hold and smoothing state; the
    // level memory and the attack pole would then keep it forever. Flush it
    // before the bypass return and before any update. ACCUMULATE can hand one
    // in from the destination buffer after the cascade.
    if (!std::isfinite(x)) {
        x = 0.0f;
    }
    if (!configured_ || channel >= channelCount_) {
        return x;
    }

    Envelope &env = channels_[channel];
    float *delay = delaySamples_ > 0
            ? delay_.get() + static_cast<size_t>(channel) * delaySamples_
            : nullptr;

    // Look-ahead: emit the input written delaySamples_ ago, then store this one.
    float delayed = x;
    if (delay != nullptr) {
        delayed = delay[env.write];
        delay[env.write] = x;
        if (++env.write == delaySamples_) {
            env.write = 0;
        }
    }

    // The ceiling a bounding stage applies. Its own detector cannot be the source:
    // a hold keeps a maximum for a fixed time and then drops to the current input,
    // so a peak that never became the maximum is forgotten while it is still
    // inside the look-ahead, which is how a sample leaves the delay line
    // unattended. Two block maxima do span it: the sample about to leave the
    // delay line always lies in the block before the current one, and the maximum
    // is read before the boundary closes the current block, because once the
    // boundary has passed, the block that sample lives in is the one just
    // dropped and the sample would leave with whatever the law alone allowed.
    float boundGain = 1.0f;
    if (params_.hardBound) {
        const unsigned boundWindow = std::max(delaySamples_, 1u);
        double localPeak = static_cast<double>(std::fabs(x));
        if (truePeakLength_ > 0) {
            // Interpolate every fractional phase and let the ceiling see the
            // largest, so the estimate is of the reconstruction and not only of
            // the samples. The history ring is mirrored so the tap loop has no
            // wrap branch. Coverage needs 2*taps-1 <= delaySamples_ (enforced in
            // Configure): every phase of the interval after x[m] is logged at
            // the same sample, no later than x[m] leaves the delay line.
            const unsigned length = truePeakLength_;
            env.truePeakHistory[env.truePeakWrite] = x;
            env.truePeakHistory[env.truePeakWrite + length] = x;
            unsigned write = env.truePeakWrite + 1;
            if (write == length) {
                write = 0;
            }
            env.truePeakWrite = write;
            const float *history = env.truePeakHistory;
            const unsigned half = length / 2;
            // One phase and its mirror share the sums and differences of the
            // samples they weight, so a pair is two half-kernel dot products and
            // the pair's larger magnitude is half their magnitudes' sum; the
            // middle phase of an even count is symmetric and needs the sums
            // alone.
            double sums[kMaxTruePeakTaps];
            double differences[kMaxTruePeakTaps];
            for (unsigned k = 0; k < half; ++k) {
                const double low = history[write + k];
                const double high = history[write + length - 1 - k];
                sums[k] = low + high;
                differences[k] = low - high;
            }
            for (unsigned pair = 0; pair < truePeakPairs_; ++pair) {
                const float *even = truePeakEven_ + pair * half;
                const float *odd = truePeakOdd_ + pair * half;
                double evenPart = 0.0;
                double oddPart = 0.0;
                for (unsigned k = 0; k < half; ++k) {
                    evenPart += static_cast<double>(even[k]) * sums[k];
                    oddPart += static_cast<double>(odd[k]) * differences[k];
                }
                localPeak =
                        std::max(localPeak, 0.5 * (std::fabs(evenPart) + std::fabs(oddPart)));
            }
            if (truePeakMiddlePhase_) {
                double middlePart = 0.0;
                for (unsigned k = 0; k < half; ++k) {
                    middlePart += static_cast<double>(truePeakMiddle_[k]) * sums[k];
                }
                localPeak = std::max(localPeak, std::fabs(middlePart));
            }
        }
        env.boundAccumulator = std::max(env.boundAccumulator, localPeak);
        const double boundLevel = std::max(env.boundPrevious, env.boundAccumulator);
        if (++env.boundFill >= boundWindow) {
            env.boundPrevious = env.boundAccumulator;
            env.boundAccumulator = 0.0;
            env.boundFill = 0;
        }
        boundGain = BoundGain(boundLevel);
    }

    // Detect over the window. The gain ramps across it, one step per sample, so
    // only a window boundary recomputes it.
    if (params_.energyDetector) {
        env.accumulator += static_cast<double>(x) * static_cast<double>(x);
    } else {
        env.accumulator = std::max(env.accumulator, static_cast<double>(std::fabs(x)));
    }
    if (++env.fill < params_.window) {
        env.gain += env.rampStep;
        return delayed * std::min(env.gain, boundGain);
    }
    env.fill = 0;

    double windowed = env.accumulator;
    env.accumulator = 0.0;
    if (params_.energyDetector) {
        windowed /= static_cast<double>(params_.window);
    }

    // Hold the largest detected value, when the stage asks for a hold.
    if (holdSamples_ > 0) {
        if (!env.heldValid || windowed >= env.held) {
            env.held = windowed;
            env.heldValid = true;
            env.holdCount = holdSamples_;
        } else if (env.holdCount > 0) {
            --env.holdCount;
        } else {
            env.held = windowed;
        }
        windowed = env.held;
    }

    // Follow the detected level with a one-pole, when the stage asks for one.
    if (levelMemoryCoef_ > 0.0f) {
        if (!env.levelValid || !std::isfinite(env.level)) {
            env.level = windowed;
            env.levelValid = true;
        } else {
            env.level += static_cast<double>(levelMemoryCoef_) * (windowed - env.level);
        }
        windowed = env.level;
    }

    const float levelValue = static_cast<float>(windowed);
    const float levelDb = levelValue > 0.0f ? kdbPerLog2_ * std::log2(levelValue) : kLevelFloorDb;
    const float target = TargetDb(levelDb);

    // A zero release or attack time constant is the tau -> 0 limit: that pole
    // follows its input on the same update. Branch explicitly so a stage with
    // one zero and one positive constant still runs the other pole.
    const float released = releaseCoef_ >= 1.0f
                                   ? target
                                   : (1.0f - releaseCoef_) * env.s1 + releaseCoef_ * target;
    env.s1 = params_.instantAttack ? std::max(target, released) : released;
    env.s2 = attackCoef_ >= 1.0f ? env.s1 : env.s2 + attackCoef_ * (env.s1 - env.s2);
    const float appliedDb = env.s2;

    const float newGain = std::exp(-appliedDb * kLn10Over20);
    env.rampStep = (newGain - env.gain) / static_cast<float>(params_.window);
    env.gain += env.rampStep;
    // Whatever the law asks for, the ceiling wins.
    return delayed * std::min(env.gain, boundGain);
}
