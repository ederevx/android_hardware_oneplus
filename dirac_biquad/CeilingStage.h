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

#include <memory>

// The chain's last stage: a look-ahead ring, two block maxima, a polyphase
// true-peak estimate of the input, and a ceiling that bounds what leaves it.
//
// The bound is |y| <= C on every native float sample of the fully wet leg, C
// being the greatest binary32 value at or below 10^(-0.5/20), computed once in
// Configure from the owner's requirement and independent of any law's threshold
// or cap. The ratio and the multiply stay in double and the product is
// converted once, so the guarantee rests on that conversion's rounding rather
// than on an earlier narrowing. The dry leg, partially wet output, accumulated
// destinations and any reconstructed inter-sample value are outside it.
//
// What the stage runs is the estimator and the clamp, not a gain law: no
// detector, hold, knee or cap, and no envelope between the level it measures and
// the multiply. Nothing upstream can change what it holds; changing the law that
// feeds it changes only the samples it sees.
//
// Two block maxima of one look-ahead span the ring: the sample about to leave
// the delay line came from the block before the current one, so the level it
// applies is the larger of the two, read before this sample's boundary closes
// the current block.
//
// The ceiling evaluates a true-peak estimate of the input, from a polyphase
// windowed-sinc detector (wide-Hann half-width 64, 16 taps per phase, 32-tap
// kernel, unit DC), because a converter reconstructs an overshoot between
// samples on broadband material. What it holds exactly, independent of any
// reconstruction kernel, is the sample-peak cap; the true (inter-sample) peak
// stays kernel-dependent and none is claimed. The interpolator carries about
// half its kernel length of group delay, so the effective look-ahead margin is
// below the full 8 ms, which bounds the kernel length as much as CPU does.
// Sixteen taps is the longest the 8 ms look-ahead allows, and a shorter
// truncated-sinc kernel over-reads near Nyquist (at 0 dBFS over 13-20 kHz:
// 0.29 dB at 12 taps, 0.79 at 8, 1.52 at 6, 1.30 at 4).
//
// The kernel is evaluated folded: a phase and its mirror are two half-kernel
// dot products over the sample sums and differences, so 16 taps cost 112
// multiply-accumulates per sample per channel instead of 224, with the same
// values.
class CeilingStage {
  public:
    static constexpr unsigned kMaxChannels = 8;
    // Fixed geometry: 16 taps per half-kernel, 32 coefficients per fractional
    // phase, and seven fractional phases beside the native sample.
    static constexpr unsigned kTaps = 16;
    static constexpr unsigned kPhases = 8;
    static constexpr unsigned kCoefficients = 2 * kTaps;
    static constexpr unsigned kPairs = (kPhases - 1) / 2;
    static constexpr float kCeilingDb = -0.5f;

    // Builds the ring, the kernel and the ceiling for the stream rate. Returns
    // false, leaving the stage bypassed, for an unsupported rate or channel
    // count, a look-ahead too short to hold the kernel (2*taps - 1 samples), or
    // a ring that cannot be allocated.
    bool Configure(unsigned sampleRateHz, unsigned channelCount);

    // Clears the ring, the histories and the block maxima, leaving the adopted
    // ceiling and kernel in place.
    void Reset();

    // One sample of one channel of an interleaved stream.
    float ProcessSample(float x, unsigned channel);

    // The output delay this stage's look-ahead imposes, so an owner can hold its
    // own output dry for exactly as long as the ring needs to fill.
    unsigned LatencySamples() const { return delaySamples_; }

  private:
    // The folded evaluation of one channel's tap span: four lanes per phase
    // part, reduced in a balanced sum, so the additions retire out of line.
    double EstimateSplit(const float *history, unsigned historyWrite) const;

    struct Channel {
        double blockAccumulator = 0.0;  // largest estimate in the current block
        double blockPrevious = 0.0;     // ... and in the one before it
        unsigned blockFill = 0;
        // The folded coefficient sets are read from this mirrored ring, whose
        // size is the largest read span.
        float history[2 * kCoefficients] = {};
        unsigned historyWrite = 0;
        unsigned write = 0;
    };

    Channel channels_[kMaxChannels];
    std::unique_ptr<float[]> delay_;
    float ceiling_ = 1.0f;
    unsigned delaySamples_ = 0;
    unsigned channelCount_ = 0;
    // The same sets folded for evaluation: an even and an odd half-kernel per
    // mirrored phase pair, and the symmetric middle phase of an even count.
    float truePeakEven_[kPairs * kTaps] = {};
    float truePeakOdd_[kPairs * kTaps] = {};
    float truePeakMiddle_[kTaps] = {};
    bool truePeakMiddlePhase_ = false;
    bool configured_ = false;
};
