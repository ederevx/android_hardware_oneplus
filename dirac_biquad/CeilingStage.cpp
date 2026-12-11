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

#include "CeilingStage.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>

namespace {

// ln(10)/20: gain = 10^(-attenuationDb/20).
constexpr double kLn10Over20 = 0.115129254758358;

constexpr double kLookaheadMs = 8.0;

}  // namespace

bool CeilingStage::Configure(unsigned sampleRateHz, unsigned channelCount) {
    configured_ = false;
    if (sampleRateHz == 0 || channelCount == 0 || channelCount > kMaxChannels) {
        return false;
    }

    const unsigned delaySamples = static_cast<unsigned>(
            std::lround(static_cast<double>(sampleRateHz) * kLookaheadMs / 1000.0));
    // The phase evaluation spans 2*taps - 1 samples behind the newest one, which
    // the ring must still hold when the estimate is taken.
    if (delaySamples < 2 * kTaps - 1) {
        return false;
    }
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
    delaySamples_ = delaySamples;

    // The ceiling is the owner's requirement and nothing else: the greatest
    // binary32 value at or below 10^(-0.5/20), so a float comparison can never
    // call a sample inside the requirement an overflow.
    const double exact = std::exp(static_cast<double>(kCeilingDb) * kLn10Over20);
    float ceiling = static_cast<float>(exact);
    if (static_cast<double>(ceiling) > exact) {
        ceiling = std::nextafter(ceiling, 0.0f);
    }
    ceiling_ = ceiling;

    // One coefficient set per fractional phase p/P, p = 1..P-1: a windowed sinc
    // of 2*taps coefficients under a Hann half-width of 64 samples, normalised per
    // phase to unit DC gain, so a constant input is reproduced at every phase.
    constexpr unsigned kLength = 2 * kTaps;
    float phaseCoef[kPhases * kCoefficients] = {};
    double unnormalised[kLength] = {};
    for (unsigned phase = 1; phase < kPhases; ++phase) {
        const double fraction = static_cast<double>(phase) / kPhases;
        const double center = static_cast<double>(kTaps - 1) + fraction;
        double sum = 0.0;
        for (unsigned k = 0; k < kLength; ++k) {
            const double t = center - static_cast<double>(k);
            const double sinc = (t == 0.0) ? 1.0 : std::sin(M_PI * t) / (M_PI * t);
            const double window = 0.5 * (1.0 + std::cos(M_PI * t / 64.0));
            unnormalised[k] = sinc * window;
            sum += unnormalised[k];
        }
        if (sum != 0.0) {
            float *row = phaseCoef + (phase - 1) * kLength;
            for (unsigned k = 0; k < kLength; ++k) {
                row[k] = static_cast<float>(unnormalised[k] / sum);
            }
        }
    }

    // Fold the table for evaluation: a phase and its mirror weight the same
    // sample pairs with the same coefficients in the opposite order, so a pair's
    // larger magnitude is half the sum of its two half-kernel dot products, and
    // the middle phase of an even count is symmetric with itself.
    std::fill(truePeakEven_, truePeakEven_ + kPairs * kTaps, 0.0f);
    std::fill(truePeakOdd_, truePeakOdd_ + kPairs * kTaps, 0.0f);
    std::fill(truePeakMiddle_, truePeakMiddle_ + kTaps, 0.0f);
    for (unsigned pair = 0; pair < kPairs; ++pair) {
        const float *row = phaseCoef + pair * kLength;
        float *even = truePeakEven_ + pair * kTaps;
        float *odd = truePeakOdd_ + pair * kTaps;
        for (unsigned k = 0; k < kTaps; ++k) {
            even[k] = row[k] + row[kLength - 1 - k];
            odd[k] = row[k] - row[kLength - 1 - k];
        }
    }
    if (kPhases % 2 == 0) {
        truePeakMiddlePhase_ = true;
        const float *row = phaseCoef + (kPhases / 2 - 1) * kLength;
        for (unsigned k = 0; k < kTaps; ++k) {
            truePeakMiddle_[k] = row[k];
        }
    }

    channelCount_ = channelCount;
    Reset();
    configured_ = true;
    return true;
}

void CeilingStage::Reset() {
    for (unsigned ch = 0; ch < kMaxChannels; ++ch) {
        channels_[ch] = Channel{};
    }
    if (delay_ != nullptr) {
        std::fill_n(delay_.get(), static_cast<size_t>(kMaxChannels) * delaySamples_, 0.0f);
    }
}

float CeilingStage::ProcessSample(float x, unsigned channel) {
    // A non-finite sample would poison the ring, the history and a block maximum
    // for as long as they cover it; flush it before anything reads it. ACCUMULATE
    // can hand one in from the destination buffer.
    if (!std::isfinite(x)) {
        x = 0.0f;
    }
    if (!configured_ || channel >= channelCount_) {
        return x;
    }

    Channel &ch = channels_[channel];
    // Emit what was written one look-ahead ago, then store this sample. The
    // outgoing value is read before its slot is overwritten.
    const float delayed = delay_[static_cast<size_t>(channel) * delaySamples_ + ch.write];
    delay_[static_cast<size_t>(channel) * delaySamples_ + ch.write] = x;
    if (++ch.write == delaySamples_) {
        ch.write = 0;
    }

    // The reconstruction the ceiling has to see: the native sample, and every
    // fractional phase between samples. The history ring is mirrored so the tap
    // loop has no wrap branch.
    constexpr unsigned kLength = 2 * kTaps;
    ch.history[ch.historyWrite] = x;
    ch.history[ch.historyWrite + kLength] = x;
    unsigned historyWrite = ch.historyWrite + 1;
    if (historyWrite == kLength) {
        historyWrite = 0;
    }
    ch.historyWrite = historyWrite;

    const double nativePeak = static_cast<double>(std::fabs(x));
    const double fractionalPeak = EstimateSplit(ch.history, historyWrite);

    // Two blocks span the look-ahead: the sample leaving the ring came from the
    // block before the current one, so the level is the larger of the two, read
    // before this sample's boundary closes the current block.
    const double localPeak = std::max(nativePeak, fractionalPeak);
    ch.blockAccumulator = std::max(ch.blockAccumulator, localPeak);
    const double level = std::max(ch.blockPrevious, ch.blockAccumulator);
    if (++ch.blockFill >= delaySamples_) {
        ch.blockPrevious = ch.blockAccumulator;
        ch.blockAccumulator = 0.0;
        ch.blockFill = 0;
    }

    // The ratio and the multiply stay in double; the product is converted once.
    const double ceiling = static_cast<double>(ceiling_);
    if (level <= ceiling) {
        return delayed;
    }
    return static_cast<float>((ceiling / level) * static_cast<double>(delayed));
}

double CeilingStage::EstimateSplit(const float *history, unsigned historyWrite) const {
    constexpr unsigned kLanes = 4;
    static_assert(kTaps % kLanes == 0, "the lane loop reads whole groups of taps");
    constexpr unsigned kLength = 2 * kTaps;
    double sums[kTaps];
    double differences[kTaps];
    for (unsigned k = 0; k < kTaps; ++k) {
        const double low = history[historyWrite + k];
        const double high = history[historyWrite + kLength - 1 - k];
        sums[k] = low + high;
        differences[k] = low - high;
    }
    double fractionalPeak = 0.0;
    for (unsigned pair = 0; pair < kPairs; ++pair) {
        const float *even = truePeakEven_ + pair * kTaps;
        const float *odd = truePeakOdd_ + pair * kTaps;
        double evenPart[kLanes] = {};
        double oddPart[kLanes] = {};
        for (unsigned k = 0; k < kTaps; k += kLanes) {
            for (unsigned lane = 0; lane < kLanes; ++lane) {
                evenPart[lane] += static_cast<double>(even[k + lane]) * sums[k + lane];
                oddPart[lane] += static_cast<double>(odd[k + lane]) * differences[k + lane];
            }
        }
        const double evenSum = (evenPart[0] + evenPart[1]) + (evenPart[2] + evenPart[3]);
        const double oddSum = (oddPart[0] + oddPart[1]) + (oddPart[2] + oddPart[3]);
        fractionalPeak =
                std::max(fractionalPeak, 0.5 * (std::fabs(evenSum) + std::fabs(oddSum)));
    }
    if (truePeakMiddlePhase_) {
        double middlePart[kLanes] = {};
        for (unsigned k = 0; k < kTaps; k += kLanes) {
            for (unsigned lane = 0; lane < kLanes; ++lane) {
                middlePart[lane] +=
                        static_cast<double>(truePeakMiddle_[k + lane]) * sums[k + lane];
            }
        }
        fractionalPeak = std::max(fractionalPeak,
                                  std::fabs((middlePart[0] + middlePart[1]) +
                                            (middlePart[2] + middlePart[3])));
    }
    return fractionalPeak;
}
