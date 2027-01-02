/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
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

#include "opcamera_hdr_engine.h"
#include "opcamera_hdr_luma.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __ANDROID__
#include <android/log.h>
#include <sys/system_properties.h>
#endif

#include "include/op_hdr_abi.h"

namespace opcamera {
namespace hdr {

namespace abi = ::oneplus::hdr::abi;

namespace {

constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

constexpr uint8_t kIso617Sha256[32] = {
    0x23, 0x0f, 0x0b, 0xdf, 0x1a, 0x9f, 0xce, 0x04,
    0xc1, 0x75, 0x60, 0xf6, 0x42, 0x27, 0x4d, 0x99,
    0xaf, 0xc6, 0xb3, 0xd9, 0xfd, 0x21, 0x9e, 0x8b,
    0x60, 0xd7, 0x5a, 0x8d, 0x29, 0xe9, 0x2d, 0xca
};

constexpr uint8_t kFrontPackSha256[32] = {
    0x3a, 0x8a, 0x69, 0x75, 0x55, 0xca, 0x20, 0x2c,
    0x0e, 0xb9, 0x11, 0xc8, 0x56, 0xa0, 0x2b, 0x7c,
    0xfe, 0x0c, 0x18, 0x85, 0xe5, 0x25, 0x2f, 0xe3,
    0x14, 0xcd, 0xa4, 0x89, 0xbe, 0xf9, 0xf6, 0x76
};

constexpr size_t kMaxHashBytes = 32u * 1024u * 1024u;
constexpr uint32_t kOpaqueContextBytes = 256;
constexpr uint8_t kOutputPoison = 0xa5;
constexpr size_t kScratchAlignment = 64u;
static_assert(static_cast<uint64_t>(kHdrFrameBytes) * kHdrFrameCount <=
                      static_cast<uint64_t>(SIZE_MAX),
              "scratch frames must fit size_t");
constexpr uint32_t kMinEvidenceDivisor = 64;
constexpr uint8_t kOutputNeutral = 0x80;
constexpr size_t kReferenceFrameIndex = 1u;
constexpr uint32_t kMaxMetadataSensitivity = 100000000u;
// The qualified IMX398 installation provides the raw ISO617 NCF.
// Nonzero worker ISO requires a separately qualified sensor-pack path.
constexpr uint32_t kRearRawCalibrationIso = 0u;
constexpr size_t kProbeCapacity =
        ((kMaxHdrWidth + kProbeStep - 1u) / kProbeStep) *
        ((kMaxHdrHeight + kProbeStep - 1u) / kProbeStep);

struct RearInputSnapshot {
    HdrProbePixel samples[kHdrFrameCount][kProbeCapacity];
    size_t count[kHdrFrameCount];
};

const char *const kRearRoles[kHdrFrameCount] = {
    "dark", "reference", "light"
};

struct PlaneSample {
    uint32_t changed;
    uint32_t evidence;
    uint32_t neutral;
    uint32_t first_changed;
    uint8_t first;
    uint8_t last;
    uint32_t checksum;
    uint64_t sum;
    uint32_t below16;
};

PlaneSample SamplePlane(const uint8_t *data, uint32_t size) {
    PlaneSample sample = {};
    sample.first_changed = UINT32_MAX;
    if (data == nullptr || size == 0) {
        return sample;
    }
    uint32_t hash = 2166136261u;
    for (uint32_t i = 0; i < size; ++i) {
        const uint8_t value = data[i];
        sample.sum += value;
        if (value < 16u) ++sample.below16;
        if ((i & 0x3ffu) == 0) {
            hash = (hash ^ value) * 16777619u;
        }
        if (value == kOutputNeutral) {
            ++sample.neutral;
        }
        if (value != kOutputPoison) {
            if (sample.first_changed == UINT32_MAX) {
                sample.first_changed = i;
            }
            ++sample.changed;
            if (value != 0) {
                ++sample.evidence;
            }
        }
    }
    sample.first = data[0];
    sample.last = data[size - 1];
    sample.checksum = hash;
    return sample;
}

void LogOutputDescriptor(const abi::Frame32 &out, uint32_t y_bytes,
                         uint32_t uv_bytes) {
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "out desc y=%08x chroma=%08x yOff=%u cOff=%u yBytes=%u uvBytes=%u "
            "yStride=%u cStride=%u yScan=%u cScan=%u yW=%u cW=%u selector=%u",
            out.y.data, out.chroma.data, out.y.offset, out.chroma.offset,
            y_bytes, uv_bytes, out.y.stride, out.chroma.stride,
            out.y.scanlines, out.chroma.scanlines, out.y.width,
            out.chroma.width, out.formatSelector);
#else
    (void)out; (void)y_bytes; (void)uv_bytes;
#endif
}

void LogOutputPlanes(const PlaneSample &y, const PlaneSample &uv) {
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "out y changed=%u evidence=%u neutral=%u firstChanged=%u first=%u "
            "last=%u ck=%08x | uv changed=%u evidence=%u neutral=%u "
            "firstChanged=%u first=%u last=%u ck=%08x",
            y.changed, y.evidence, y.neutral, y.first_changed,
            static_cast<uint32_t>(y.first),
            static_cast<uint32_t>(y.last), y.checksum,
            uv.changed, uv.evidence, uv.neutral, uv.first_changed,
            static_cast<uint32_t>(uv.first),
            static_cast<uint32_t>(uv.last), uv.checksum);
#else
    (void)y; (void)uv;
#endif
}

bool HasValidRearSensitivity(const HdrJob &job) {
    for (size_t i = 0; i < kHdrFrameCount; ++i) {
        if (job.sensitivity[i] == 0u ||
            job.sensitivity[i] > kMaxMetadataSensitivity) {
            return false;
        }
    }
    return true;
}

void LogRearInvocation(const HdrJob &job,
                       const abi::JobPrefix32 &prefix,
                       uint32_t reference_iso,
                       const abi::Frame32 (&descriptors)[4]) {
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "rear invocation iso=[%u,%u,%u] "
            "referenceIso=%u workerIso=%u "
            "calibration=raw_iso617 "
            "expNs=[%llu,%llu,%llu] "
            "aeComp=[%d,%d,%d] "
            "order=dark,light,reference "
            "hdrType=%u rotation=%u selector=%u",
            job.sensitivity[0],
            job.sensitivity[1],
            job.sensitivity[2],
            reference_iso,
            prefix.isoCandidate,
            static_cast<unsigned long long>(job.exposureNs[0]),
            static_cast<unsigned long long>(job.exposureNs[1]),
            static_cast<unsigned long long>(job.exposureNs[2]),
            job.aeComp[0],
            job.aeComp[1],
            job.aeComp[2],
            prefix.word1c4,
            prefix.rotationCandidate,
            abi::kDescriptorSelectorZero);
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "rear fields word1bc=%u word1c0=%u word1c4=%u "
            "unknown40=[%u,%u,%u,%u] selector=[%u,%u,%u,%u]",
            prefix.word1bc,
            prefix.word1c0,
            prefix.word1c4,
            descriptors[0].unknown40,
            descriptors[1].unknown40,
            descriptors[2].unknown40,
            descriptors[3].unknown40,
            descriptors[0].formatSelector,
            descriptors[1].formatSelector,
            descriptors[2].formatSelector,
            descriptors[3].formatSelector);
#else
    (void)job;
    (void)prefix;
    (void)reference_iso;
    (void)descriptors;
#endif
}

void LogLuma(const char *role,
             const uint8_t *data,
             uint32_t width,
             uint32_t height) {
    const LumaStats stats = MeasureLuma(data, width, height);
#ifdef __ANDROID__
    const uint32_t mean_x100 = stats.count == 0 ? 0u :
            static_cast<uint32_t>(
                    (stats.sum * 100u + stats.count / 2u) / stats.count);
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "luma role=%s samples=%u meanY_x100=%u min=%u "
            "p05=%u p50=%u p90=%u p95=%u p99=%u max=%u "
            "below8_permille=%u below16_permille=%u clip250_permille=%u",
            role, stats.count, mean_x100,
            static_cast<uint32_t>(stats.minimum),
            LumaPercentile(stats, 5u),
            LumaPercentile(stats, 50u),
            LumaPercentile(stats, 90u),
            LumaPercentile(stats, 95u),
            LumaPercentile(stats, 99u),
            static_cast<uint32_t>(stats.maximum),
            Permille(stats.below8, stats.count),
            Permille(stats.below16, stats.count),
            Permille(stats.clipped, stats.count));
#else
    (void)role;
    (void)stats;
#endif
}

void LogLumaComparison(const char *role,
                       const char *source,
                       const HdrLumaComparison &stats) {
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "luma_compare role=%s source=%s samples=%u mae_x100=%u "
            "gain_x1000=%u belowInputPermille=%u equalPermille=%u",
            role, source, stats.samples,
            RatioScaled(stats.absolute_difference_sum, stats.samples, 100u),
            RatioScaled(stats.output_sum, stats.input_sum, 1000u),
            Permille(stats.output_below_input, stats.samples),
            Permille(stats.output_equal_input, stats.samples));
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "luma_bands role=%s source=%s b0=%u/%u/%u b1=%u/%u/%u "
            "b2=%u/%u/%u b3=%u/%u/%u b4=%u/%u/%u",
            role, source,
            stats.bands[0].count,
            RatioScaled(stats.bands[0].input_sum, stats.bands[0].count, 100u),
            RatioScaled(stats.bands[0].output_sum, stats.bands[0].count, 100u),
            stats.bands[1].count,
            RatioScaled(stats.bands[1].input_sum, stats.bands[1].count, 100u),
            RatioScaled(stats.bands[1].output_sum, stats.bands[1].count, 100u),
            stats.bands[2].count,
            RatioScaled(stats.bands[2].input_sum, stats.bands[2].count, 100u),
            RatioScaled(stats.bands[2].output_sum, stats.bands[2].count, 100u),
            stats.bands[3].count,
            RatioScaled(stats.bands[3].input_sum, stats.bands[3].count, 100u),
            RatioScaled(stats.bands[3].output_sum, stats.bands[3].count, 100u),
            stats.bands[4].count,
            RatioScaled(stats.bands[4].input_sum, stats.bands[4].count, 100u),
            RatioScaled(stats.bands[4].output_sum, stats.bands[4].count, 100u));
#else
    (void)role;
    (void)source;
    (void)stats;
#endif
}

void LogChroma(const char *role,
               const uint8_t *data,
               uint32_t width,
               uint32_t height) {
    const ChromaStats stats = MeasureChroma(data, width, height);
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "chroma role=%s samples=%u c0Mean_x100=%u c0P05=%u c0P50=%u "
            "c0P95=%u c0Min=%u c0Max=%u c0Mad_x100=%u "
            "c1Mean_x100=%u c1P05=%u c1P50=%u c1P95=%u c1Min=%u "
            "c1Max=%u c1Mad_x100=%u",
            role, stats.c0.count,
            RatioScaled(stats.c0.sum, stats.c0.count, 100u),
            ChromaPercentile(stats.c0, 5u),
            ChromaPercentile(stats.c0, 50u),
            ChromaPercentile(stats.c0, 95u),
            static_cast<uint32_t>(stats.c0.minimum),
            static_cast<uint32_t>(stats.c0.maximum),
            RatioScaled(stats.c0.absolute_deviation_sum, stats.c0.count, 100u),
            RatioScaled(stats.c1.sum, stats.c1.count, 100u),
            ChromaPercentile(stats.c1, 5u),
            ChromaPercentile(stats.c1, 50u),
            ChromaPercentile(stats.c1, 95u),
            static_cast<uint32_t>(stats.c1.minimum),
            static_cast<uint32_t>(stats.c1.maximum),
            RatioScaled(stats.c1.absolute_deviation_sum, stats.c1.count, 100u));
#else
    (void)role;
    (void)stats;
#endif
}

void LogProbeDelta(const char *role, const HdrProbeDelta &delta) {
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "input_delta role=%s samples=%u yChanged=%u yChangedPermille=%u "
            "yPreMean_x100=%u yPostMean_x100=%u yMae_x100=%u "
            "yPreCk=%08x yPostCk=%08x "
            "c0Changed=%u c0PreCk=%08x c0PostCk=%08x "
            "c1Changed=%u c1PreCk=%08x c1PostCk=%08x",
            role, delta.samples,
            delta.y.changed,
            Permille(delta.y.changed, delta.samples),
            RatioScaled(delta.y.before_sum, delta.samples, 100u),
            RatioScaled(delta.y.after_sum, delta.samples, 100u),
            RatioScaled(delta.y.absolute_difference_sum, delta.samples, 100u),
            delta.y.before_checksum, delta.y.after_checksum,
            delta.c0.changed, delta.c0.before_checksum,
            delta.c0.after_checksum,
            delta.c1.changed, delta.c1.before_checksum,
            delta.c1.after_checksum);
#else
    (void)role;
    (void)delta;
#endif
}

void LogPairDelta(const char *pair, const char *stage,
                  const HdrProbePairDelta &delta) {
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "input_pair pair=%s stage=%s samples=%u "
            "yEqual=%u yEqualPermille=%u yMae_x100=%u "
            "c0Equal=%u c0EqualPermille=%u "
            "c1Equal=%u c1EqualPermille=%u",
            pair, stage, delta.samples,
            delta.equal_y,
            Permille(delta.equal_y, delta.samples),
            RatioScaled(delta.y_absolute_difference_sum, delta.samples,
                        100u),
            delta.equal_c0,
            Permille(delta.equal_c0, delta.samples),
            delta.equal_c1,
            Permille(delta.equal_c1, delta.samples));
#else
    (void)pair;
    (void)stage;
    (void)delta;
#endif
}

void LogOriginalChromaComparison(const char *role,
                                 const ChromaComparison &comparison) {
#ifdef __ANDROID__
    const uint64_t total = static_cast<uint64_t>(comparison.samples) * 2u;
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "chroma_compare role=%s source=pre_wrapper samples=%u "
            "directMae_x100=%u swappedMae_x100=%u",
            role, comparison.samples,
            RatioScaled(comparison.direct_error_sum, total, 100u),
            RatioScaled(comparison.swapped_error_sum, total, 100u));
#else
    (void)role;
    (void)comparison;
#endif
}

void LogOutputLayout(const char *role,
                     const uint8_t *y,
                     size_t y_bytes,
                     uint32_t width,
                     uint32_t height) {
    const OutputLayoutStats stats =
            MeasureOutputLayout(y, y_bytes, width, height);
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "output_layout role=%s samples=%u row0_x100=%u row1_x100=%u "
            "horizontalMae_x100=%u verticalMae_x100=%u",
            role, stats.samples,
            RatioScaled(stats.row0_sum, stats.row_pairs, 100u),
            RatioScaled(stats.row1_sum, stats.row_pairs, 100u),
            RatioScaled(stats.horizontal_difference_sum,
                        stats.horizontal_pairs, 100u),
            RatioScaled(stats.vertical_difference_sum,
                        stats.vertical_pairs, 100u));
#else
    (void)role;
    (void)stats;
#endif
}

void LogBufferIdentity(uint32_t frame_ptr_changed,
                       uint32_t descriptor_changed,
                       uint32_t prefix_order_changed,
                       uint32_t overlap) {
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "buffer_identity framePtrChangedMask=%u descriptorChangedMask=%u "
            "prefixOrderChangedMask=%u overlapMask=%u",
            frame_ptr_changed, descriptor_changed,
            prefix_order_changed, overlap);
#else
    (void)frame_ptr_changed;
    (void)descriptor_changed;
    (void)prefix_order_changed;
    (void)overlap;
#endif
}

void LogScratchAllocation(bool ok, uint32_t failed_index, uint32_t bytes) {
#ifdef __ANDROID__
    __android_log_print(ANDROID_LOG_INFO, "OpCameraHdr",
            "input_scratch ok=%u failedIndex=%u bytesEach=%u count=%u",
            ok ? 1u : 0u, failed_index, bytes, kHdrFrameCount);
#else
    (void)ok;
    (void)failed_index;
    (void)bytes;
#endif
}

void LogInputOwnership(const uint8_t *const caller[kHdrFrameCount],
                       uint8_t *const scratch[kHdrFrameCount],
                       uint32_t y_bytes, uint32_t uv_bytes) {
    const uint32_t frame_bytes = y_bytes + uv_bytes;
    HdrBufferDiff diff[kHdrFrameCount] = {};
    uint32_t compare_mask = 0;
    uint32_t changed_mask = 0;
    for (size_t i = 0; i < kHdrFrameCount; ++i) {
        if (CompareHdrBuffers(scratch[i], caller[i], y_bytes, uv_bytes,
                              &diff[i])) {
            compare_mask |= 1u << i;
            if (diff[i].y_changed != 0 || diff[i].uv_changed != 0) {
                changed_mask |= 1u << i;
            }
        }
    }
    HdrBufferDiff dark_light = {};
    HdrBufferDiff reference_light = {};
    const bool dl_ok = CompareHdrBuffers(scratch[0], scratch[2], y_bytes,
                                         uv_bytes, &dark_light);
    const bool rl_ok = CompareHdrBuffers(scratch[1], scratch[2], y_bytes,
                                         uv_bytes, &reference_light);
    const bool dark_equals_light = dl_ok &&
            dark_light.y_changed == 0 && dark_light.uv_changed == 0;
    const bool reference_equals_light = rl_ok &&
            reference_light.y_changed == 0 &&
            reference_light.uv_changed == 0;
    uint32_t caller_overlap = 0;
    for (size_t a = 0; a < kHdrFrameCount; ++a) {
        for (size_t b = 0; b < kHdrFrameCount; ++b) {
            if (RangesOverlap(reinterpret_cast<uintptr_t>(scratch[a]),
                              reinterpret_cast<uintptr_t>(caller[b]),
                              frame_bytes)) {
                caller_overlap |= 1u << (a * kHdrFrameCount + b);
            }
        }
    }
    const uint32_t index = compare_mask == 7u ?
            InferArcResultIndex(changed_mask, dark_equals_light,
                                reference_equals_light) :
            kArcResultIndexAmbiguous;
#ifdef __ANDROID__
    __android_log_print(ANDROID_LOG_INFO, "OpCameraHdr",
            "input_ownership mode=private scratchCallerOverlapMask=%u "
            "compareMask=%u scratchChangedMask=%u darkY=%u darkUv=%u "
            "refY=%u refUv=%u lightY=%u lightUv=%u darkFirst=%u refFirst=%u "
            "lightFirst=%u",
            caller_overlap, compare_mask, changed_mask,
            diff[0].y_changed, diff[0].uv_changed,
            diff[1].y_changed, diff[1].uv_changed,
            diff[2].y_changed, diff[2].uv_changed,
            diff[0].first_changed, diff[1].first_changed,
            diff[2].first_changed);
    __android_log_print(ANDROID_LOG_INFO, "OpCameraHdr",
            "scratch_result vendorIndex=%u darkLightYDiff=%u "
            "darkLightUvDiff=%u refLightYDiff=%u refLightUvDiff=%u",
            index, dark_light.y_changed, dark_light.uv_changed,
            reference_light.y_changed, reference_light.uv_changed);
#else
    (void)index;
#endif
}

void LogOutputExactY(const PlaneSample &y, uint32_t y_bytes) {
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "output_y_exact bytes=%u meanY_x100=%u below16Permille=%u",
            y_bytes, RatioScaled(y.sum, y_bytes, 100u),
            Permille(y.below16, y_bytes));
#else
    (void)y;
    (void)y_bytes;
#endif
}

void LogRearSnapshot(bool valid, const char *reason, uint32_t samples) {
#ifdef __ANDROID__
    __android_log_print(
            ANDROID_LOG_INFO, "OpCameraHdr",
            "rear_snapshot valid=%u reason=%s samples=%u",
            valid ? 1u : 0u, reason, samples);
#else
    (void)valid;
    (void)reason;
    (void)samples;
#endif
}

static int g_in_flight = 0;

struct Sha256 {
    uint32_t state[8];
    uint64_t total;
    uint8_t buffer[64];
    size_t used;
};

uint32_t RotateRight(uint32_t value, uint32_t count) {
    return (value >> count) | (value << (32 - count));
}

void ShaInit(Sha256 *context) {
    context->state[0] = 0x6a09e667u;
    context->state[1] = 0xbb67ae85u;
    context->state[2] = 0x3c6ef372u;
    context->state[3] = 0xa54ff53au;
    context->state[4] = 0x510e527fu;
    context->state[5] = 0x9b05688cu;
    context->state[6] = 0x1f83d9abu;
    context->state[7] = 0x5be0cd19u;
    context->total = 0;
    context->used = 0;
}

void ShaTransform(Sha256 *context, const uint8_t block[64]) {
    uint32_t words[64];
    for (size_t i = 0; i < 16; ++i) {
        words[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (size_t i = 16; i < 64; ++i) {
        const uint32_t s0 = RotateRight(words[i - 15], 7) ^
                            RotateRight(words[i - 15], 18) ^
                            (words[i - 15] >> 3);
        const uint32_t s1 = RotateRight(words[i - 2], 17) ^
                            RotateRight(words[i - 2], 19) ^
                            (words[i - 2] >> 10);
        words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    uint32_t a = context->state[0];
    uint32_t b = context->state[1];
    uint32_t c = context->state[2];
    uint32_t d = context->state[3];
    uint32_t e = context->state[4];
    uint32_t f = context->state[5];
    uint32_t g = context->state[6];
    uint32_t h = context->state[7];
    for (size_t i = 0; i < 64; ++i) {
        const uint32_t s1 = RotateRight(e, 6) ^
                            RotateRight(e, 11) ^
                            RotateRight(e, 25);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t temp1 = h + s1 + ch + kSha256K[i] + words[i];
        const uint32_t s0 = RotateRight(a, 2) ^
                            RotateRight(a, 13) ^
                            RotateRight(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    context->state[0] += a;
    context->state[1] += b;
    context->state[2] += c;
    context->state[3] += d;
    context->state[4] += e;
    context->state[5] += f;
    context->state[6] += g;
    context->state[7] += h;
}

void ShaUpdate(Sha256 *context, const uint8_t *data, size_t size) {
    context->total += size;
    while (size > 0) {
        const size_t space = sizeof(context->buffer) - context->used;
        const size_t take = size < space ? size : space;
        memcpy(context->buffer + context->used, data, take);
        context->used += take;
        data += take;
        size -= take;
        if (context->used == sizeof(context->buffer)) {
            ShaTransform(context, context->buffer);
            context->used = 0;
        }
    }
}

void ShaFinal(Sha256 *context, uint8_t out[32]) {
    const uint64_t bits = context->total * 8;
    const uint8_t one = 0x80;
    const uint8_t zero = 0;
    ShaUpdate(context, &one, 1);
    while (context->used != 56) {
        ShaUpdate(context, &zero, 1);
    }
    uint8_t length[8];
    for (size_t i = 0; i < 8; ++i) {
        length[i] = static_cast<uint8_t>(bits >> (56 - i * 8));
    }
    ShaUpdate(context, length, sizeof(length));
    for (size_t i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<uint8_t>(context->state[i] >> 24);
        out[i * 4 + 1] = static_cast<uint8_t>(context->state[i] >> 16);
        out[i * 4 + 2] = static_cast<uint8_t>(context->state[i] >> 8);
        out[i * 4 + 3] = static_cast<uint8_t>(context->state[i]);
    }
}

bool ShaFile(const char *path, uint8_t out[32]) {
    if (path == nullptr) {
        return false;
    }
    FILE *file = fopen(path, "rb");
    if (file == nullptr) {
        return false;
    }
    Sha256 context;
    ShaInit(&context);
    uint8_t buffer[8192];
    uint64_t total = 0;
    bool ok = true;
    for (;;) {
        const size_t count = fread(buffer, 1, sizeof(buffer), file);
        if (count > 0) {
            if (total + count > kMaxHashBytes) {
                ok = false;
                break;
            }
            ShaUpdate(&context, buffer, count);
            total += count;
        }
        if (count < sizeof(buffer)) {
            if (ferror(file) != 0) {
                ok = false;
            }
            break;
        }
    }
    fclose(file);
    if (!ok || total == 0) {
        return false;
    }
    ShaFinal(&context, out);
    return true;
}

void *PlatformOpen(void *, const char *name, int flags) {
    return dlopen(name, flags);
}

void PlatformClose(void *, void *handle) {
    if (handle != nullptr) {
        dlclose(handle);
    }
}

void *PlatformSym(void *, void *handle, const char *name) {
    return dlsym(handle, name);
}

const char *PlatformError(void *) {
    return dlerror();
}

const char *PlatformSymbolSource(void *, void *symbol) {
    Dl_info info = {};
    if (dladdr(symbol, &info) == 0 || info.dli_fname == nullptr) {
        return nullptr;
    }
    return info.dli_fname;
}

uint64_t PlatformMonotonicMs(void *) {
    struct timespec now = {};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(now.tv_sec) * 1000u +
           static_cast<uint64_t>(now.tv_nsec) / 1000000u;
}

bool PlatformVerifyFile(void *, const char *path,
                        const uint8_t expected[32]) {
    uint8_t digest[32] = {};
    if (!ShaFile(path, digest)) {
        return false;
    }
    return memcmp(digest, expected, 32) == 0;
}

bool PlatformNarrowAddress(void *, const void *ptr, uint32_t *out) {
    const uintptr_t value = reinterpret_cast<uintptr_t>(ptr);
    if (value > 0xffffffffu || out == nullptr) {
        return false;
    }
    *out = static_cast<uint32_t>(value);
    return true;
}

bool PlatformIs32Bit(void *) {
    return sizeof(void *) == 4;
}

bool PlatformDebugPropsClear(void *) {
#ifdef __ANDROID__
    static const char *const kDebugProps[] = {
        "persist.camera.ashdr.debug",
        "persist.camera.ashdrdump",
        "persist.camera.vdhdrdump",
        "persist.camera.hdrdump",
    };
    char value[PROP_VALUE_MAX] = {};
    for (size_t i = 0; i < sizeof(kDebugProps) / sizeof(kDebugProps[0]); ++i) {
        value[0] = '\0';
        if (__system_property_get(kDebugProps[i], value) > 0 &&
            strcmp(value, "0") != 0) {
            return false;
        }
    }
    return true;
#else
    return false;
#endif
}

HdrDeviceVariant PlatformReadDeviceVariant(void *) {
#ifdef __ANDROID__
    char project_name[PROP_VALUE_MAX] = {};
    char variant[PROP_VALUE_MAX] = {};
    char status[PROP_VALUE_MAX] = {};
    __system_property_get("ro.boot.project_name", project_name);
    __system_property_get("ro.vendor.oneplus.variant", variant);
    __system_property_get("ro.vendor.oneplus.variant_status", status);
    const HdrDeviceVariant result =
            ClassifyHdrDeviceVariant(project_name, variant, status);
    __android_log_print(ANDROID_LOG_INFO, "OpCameraHdr",
                        "variant project='%s' variant='%s' status='%s' "
                        "classified=%d",
                        project_name, variant, status,
                        static_cast<int>(result));
    return result;
#else
    return HdrDeviceVariant::Unknown;
#endif
}

void *PlatformAllocScratch(void *, size_t bytes) {
    void *ptr = nullptr;
    if (bytes == 0 || posix_memalign(&ptr, kScratchAlignment, bytes) != 0) {
        return nullptr;
    }
    return ptr;
}

void PlatformFreeScratch(void *, void *ptr) {
    free(ptr);
}

const HdrEngineOps kPlatformOps = {
    PlatformOpen,
    PlatformClose,
    PlatformSym,
    PlatformError,
    PlatformSymbolSource,
    PlatformMonotonicMs,
    PlatformVerifyFile,
    PlatformNarrowAddress,
    PlatformIs32Bit,
    PlatformDebugPropsClear,
    PlatformReadDeviceVariant,
    PlatformAllocScratch,
    PlatformFreeScratch,
};

// Dumpling rear ArcSoft is qualified by wrapper completion, ownership
// release, output validation, and correlated process PASS evidence. Front
// Visidon remains disabled until VDHDR_Process=2 success semantics are
// independently established. Cheeseburger uses the same stock binary and
// calibration digests but remains unqualified until physical OnePlus 5
// completion/output evidence exists.
constexpr HdrQualificationRecord MakeCandidate(
        HdrDeviceVariant variant,
        uint32_t route,
        bool wrapper_completion_proven,
        bool output_validated) {
    const bool rear = route == kRouteRearArcSoft;
    const auto &sensor = rear ? abi::kRearSensor : abi::kFrontSensor;
    const auto &calibration = rear ? kIso617Sha256 : kFrontPackSha256;

    HdrQualificationRecord record{};
    record.variant = variant;
    record.route = route;
    record.cameraId = rear ? 0u : 1u;
    record.facing = record.cameraId;
    record.width = kMaxHdrWidth;
    record.height = kMaxHdrHeight;
    for (size_t i = 0; i < sizeof(record.sensorName); ++i) {
        record.sensorName[i] = sensor[i];
    }
    for (size_t i = 0; i < sizeof(record.nativeModuleSha256); ++i) {
        record.nativeModuleSha256[i] = abi::kNativeModuleSha256[i];
        record.calibrationSha256[i] = calibration[i];
    }
    record.wrapperCompletionProven = wrapper_completion_proven;
    record.outputValidated = output_validated;
    return record;
}

constexpr HdrQualificationRecord kCandidateRecords[] = {
    MakeCandidate(HdrDeviceVariant::Dumpling,
                  kRouteRearArcSoft, true, true),
    MakeCandidate(HdrDeviceVariant::Dumpling,
                  kRouteFrontVisidon, false, false),
    MakeCandidate(HdrDeviceVariant::Cheeseburger,
                  kRouteRearArcSoft, false, false),
    MakeCandidate(HdrDeviceVariant::Cheeseburger,
                  kRouteFrontVisidon, false, false),
};

const char *BaseName(const char *path) {
    if (path == nullptr) {
        return "";
    }
    const char *slash = strrchr(path, '/');
    return slash == nullptr ? path : slash + 1;
}

}  // namespace

const HdrEngineOps &PlatformHdrEngineOps() {
    return kPlatformOps;
}

HdrDeviceVariant ReadHdrDeviceVariant() {
    if (kPlatformOps.read_device_variant == nullptr) {
        return HdrDeviceVariant::Unknown;
    }
    return kPlatformOps.read_device_variant(nullptr);
}

HdrDeviceVariant ClassifyHdrDeviceVariant(const char *project_name,
                                          const char *variant,
                                          const char *status) {
    const bool has_project_name =
            project_name != nullptr && project_name[0] != '\0';
    const char *expected_name = nullptr;
    HdrDeviceVariant expected = HdrDeviceVariant::Unknown;
    if (has_project_name) {
        if (strcmp(project_name, "17801") == 0) {
            expected = HdrDeviceVariant::Dumpling;
            expected_name = "dumpling";
        } else if (strcmp(project_name, "16859") == 0) {
            expected = HdrDeviceVariant::Cheeseburger;
            expected_name = "cheeseburger";
        } else {
            return HdrDeviceVariant::Unknown;
        }
        if (variant != nullptr && variant[0] != '\0' &&
            strcmp(variant, expected_name) != 0) {
            return HdrDeviceVariant::Unknown;
        }
        if (status != nullptr && status[0] != '\0' &&
            strcmp(status, "ok") != 0) {
            return HdrDeviceVariant::Unknown;
        }
        return expected;
    }
    // App domains may not be able to read ro.boot.project_name even when
    // vendor_init has already derived the exact variant and status from it.
    // Accept only an exact, complete, vendor-derived pair; never a partial or
    // non-ok status.
    if (variant == nullptr || status == nullptr ||
        strcmp(status, "ok") != 0) {
        return HdrDeviceVariant::Unknown;
    }
    if (strcmp(variant, "dumpling") == 0) {
        return HdrDeviceVariant::Dumpling;
    }
    if (strcmp(variant, "cheeseburger") == 0) {
        return HdrDeviceVariant::Cheeseburger;
    }
    return HdrDeviceVariant::Unknown;
}

bool IsQualifiedHdrRecord(const HdrQualificationRecord &record,
                          HdrDeviceVariant runtime_variant) {
    if ((runtime_variant != HdrDeviceVariant::Dumpling &&
         runtime_variant != HdrDeviceVariant::Cheeseburger) ||
        record.variant != runtime_variant) {
        return false;
    }
    if (!record.wrapperCompletionProven || !record.outputValidated) {
        return false;
    }
    if (record.cameraId > 1 || record.facing != record.cameraId) {
        return false;
    }
    const uint32_t expected_route = record.cameraId == 0
            ? kRouteRearArcSoft : kRouteFrontVisidon;
    if (record.route != expected_route) {
        return false;
    }
    const auto &expected_sensor = record.cameraId == 0
            ? abi::kRearSensor : abi::kFrontSensor;
    if (memcmp(record.sensorName, expected_sensor,
               sizeof(record.sensorName)) != 0) {
        return false;
    }
    return record.width == kMaxHdrWidth && record.height == kMaxHdrHeight;
}

const HdrQualificationRecord *HdrCandidateRecords() {
    return kCandidateRecords;
}

size_t HdrCandidateRecordCount() {
    return sizeof(kCandidateRecords) / sizeof(kCandidateRecords[0]);
}

void HdrEngine::Init(const HdrEngineOps &ops, void *ctx,
                     const HdrQualificationRecord *records,
                     size_t record_count) {
    ops_ = ops;
    ctx_ = ctx;
    records_ = records;
    record_count_ = record_count;
    native_handle_ = nullptr;
    init_rear_ = nullptr;
    wrapper_rear_ = nullptr;
    init_front_ = nullptr;
    wrapper_front_ = nullptr;
    opened_ = false;
    in_flight_ = false;
    memset(opened_module_sha256_, 0, sizeof(opened_module_sha256_));
}

void *HdrEngine::Resolve(const char *name) {
    if (native_handle_ == nullptr || name == nullptr) {
        return nullptr;
    }
    void *symbol = ops_.sym(ctx_, native_handle_, name);
    if (symbol == nullptr) {
        return nullptr;
    }
    const char *source = ops_.symbol_source(ctx_, symbol);
    if (source == nullptr ||
        strcmp(BaseName(source), "libopcamera_native_modules.so") != 0) {
        return nullptr;
    }
    return symbol;
}

int HdrEngine::Open() {
    if (opened_) {
        return kHdrOk;
    }
    if (ops_.is_32bit == nullptr || !ops_.is_32bit(ctx_)) {
        return kHdrWrongDomain;
    }
    if (record_count_ == 0 || records_ == nullptr) {
        return kHdrUnqualified;
    }
    bool native_hash_ok = false;
    const HdrDeviceVariant runtime_variant =
            ops_.read_device_variant == nullptr
            ? HdrDeviceVariant::Unknown
            : ops_.read_device_variant(ctx_);
    bool eligible = false;
    for (size_t i = 0; i < record_count_; ++i) {
        const HdrQualificationRecord &record = records_[i];
        if (!IsQualifiedHdrRecord(record, runtime_variant)) {
            continue;
        }
        eligible = true;
        if (ops_.verify_file != nullptr &&
            ops_.verify_file(ctx_, kNativeModulePath,
                             record.nativeModuleSha256)) {
            memcpy(opened_module_sha256_,
                   record.nativeModuleSha256,
                   sizeof(opened_module_sha256_));
            native_hash_ok = true;
            break;
        }
    }
    if (!eligible) {
        return kHdrUnqualified;
    }
    if (!native_hash_ok) {
        return kHdrDigestMismatch;
    }
    native_handle_ = ops_.open(ctx_, kNativeModulePath, RTLD_NOW | RTLD_LOCAL);
    if (native_handle_ == nullptr) {
        return kHdrFailure;
    }
    init_rear_ = Resolve("init_op_hdr_module");
    wrapper_rear_ = Resolve("do_hdr");
    init_front_ = Resolve("init_op_vdhdr_module");
    wrapper_front_ = Resolve("do_vdhdr");
    if (init_rear_ == nullptr || wrapper_rear_ == nullptr ||
        init_front_ == nullptr || wrapper_front_ == nullptr) {
        if (ops_.close != nullptr) {
            ops_.close(ctx_, native_handle_);
        }
        native_handle_ = nullptr;
        init_rear_ = nullptr;
        wrapper_rear_ = nullptr;
        init_front_ = nullptr;
        wrapper_front_ = nullptr;
        return kHdrFailure;
    }
    opened_ = true;
    return kHdrOk;
}

const HdrQualificationRecord *HdrEngine::FindRecord(const HdrJob &job) const {
    if (records_ == nullptr) {
        return nullptr;
    }
    const HdrDeviceVariant runtime_variant =
            ops_.read_device_variant == nullptr
            ? HdrDeviceVariant::Unknown
            : ops_.read_device_variant(ctx_);
    const uint32_t route = job.cameraId == 0 ? kRouteRearArcSoft
                                              : kRouteFrontVisidon;
    for (size_t i = 0; i < record_count_; ++i) {
        const HdrQualificationRecord &record = records_[i];
        if (IsQualifiedHdrRecord(record, runtime_variant) &&
            record.route == route &&
            record.cameraId == job.cameraId &&
            record.facing == job.facing &&
            record.width == job.width &&
            record.height == job.height &&
            memcmp(record.sensorName, job.sensorName, 8) == 0) {
            return &record;
        }
    }
    return nullptr;
}

bool HdrEngine::VerifyCalibration(const HdrQualificationRecord &record) const {
    const char *path = nullptr;
    const uint8_t *pin = nullptr;
    if (record.route == kRouteRearArcSoft) {
        path = kRearCalibrationPath;
        pin = kIso617Sha256;
    } else {
        path = kFrontCalibrationPath;
        pin = kFrontPackSha256;
    }
    if (memcmp(record.calibrationSha256, pin, 32) != 0) {
        return false;
    }
    if (ops_.verify_file == nullptr) {
        return false;
    }
    return ops_.verify_file(ctx_, path, record.calibrationSha256);
}

int HdrEngine::Process(const HdrJob &job, const uint8_t *const frames[3],
                       uint8_t *out) {
    if (!opened_) {
        return kHdrFailure;
    }
    if (frames == nullptr || out == nullptr ||
        frames[0] == nullptr || frames[1] == nullptr || frames[2] == nullptr) {
        return kHdrInvalid;
    }
    if (job.cameraId > 1 || job.facing != job.cameraId ||
        job.width != kMaxHdrWidth || job.height != kMaxHdrHeight ||
        job.frameCount != kHdrFrameCount ||
        job.outMaxBytes < kHdrFrameBytes ||
        (job.flags & 0xfffffff8u) != 0) {
        return kHdrInvalid;
    }
    const HdrQualificationRecord *record = FindRecord(job);
    if (record == nullptr || !record->wrapperCompletionProven ||
        !record->outputValidated) {
        return kHdrUnqualified;
    }
    if (record->route == kRouteRearArcSoft &&
        !HasValidRearSensitivity(job)) {
        return kHdrInvalid;
    }
    if (memcmp(job.digest, record->nativeModuleSha256, 32) != 0 ||
        memcmp(opened_module_sha256_, record->nativeModuleSha256, 32) != 0) {
        return kHdrDigestMismatch;
    }
    if (!VerifyCalibration(*record)) {
        return kHdrCalibrationMissing;
    }
    if (ops_.debug_props_clear == nullptr ||
        !ops_.debug_props_clear(ctx_)) {
        return kHdrUnqualified;
    }
    if (!__sync_bool_compare_and_swap(&g_in_flight, 0, 1)) {
        return kHdrBusy;
    }
    in_flight_ = true;

    int result = kHdrFailure;
    abi::JobPrefix32 *prefix =
            static_cast<abi::JobPrefix32 *>(calloc(1, sizeof(abi::JobPrefix32)));
    uint8_t *opaque = static_cast<uint8_t *>(calloc(1, kOpaqueContextBytes));
    if (prefix == nullptr || opaque == nullptr) {
        free(prefix);
        free(opaque);
        in_flight_ = false;
        __sync_lock_test_and_set(&g_in_flight, 0);
        return kHdrFailure;
    }
    abi::Frame32 descriptors[4];
    memset(descriptors, 0, sizeof(descriptors));
    const uint32_t y_bytes = job.width * job.height;
    const uint32_t uv_bytes = job.width * (job.height / 2);
    const uint32_t frame_bytes = y_bytes + uv_bytes;
    bool valid = job.outMaxBytes >= frame_bytes;
    uint8_t *scratch[kHdrFrameCount] = {nullptr, nullptr, nullptr};
    bool scratch_ok = valid && frame_bytes == kHdrFrameBytes &&
            ops_.alloc_scratch != nullptr && ops_.free_scratch != nullptr;
    uint32_t scratch_failed = kHdrFrameCount;
    for (size_t i = 0; i < kHdrFrameCount && scratch_ok; ++i) {
        scratch[i] = static_cast<uint8_t *>(
                ops_.alloc_scratch(ctx_, frame_bytes));
        if (scratch[i] == nullptr) {
            scratch_ok = false;
            scratch_failed = static_cast<uint32_t>(i);
            break;
        }
        memcpy(scratch[i], frames[i], frame_bytes);
    }
    LogScratchAllocation(scratch_ok, scratch_failed, frame_bytes);
    for (size_t i = 0; i < 4 && valid && scratch_ok; ++i) {
        const uint8_t *data = i < 3 ? scratch[i] : out;
        abi::Address32 base = 0;
        abi::Address32 chroma = 0;
        if (data == nullptr ||
            ops_.narrow_address == nullptr ||
            !ops_.narrow_address(ctx_, data, &base) ||
            !ops_.narrow_address(ctx_, data + y_bytes, &chroma)) {
            valid = false;
            break;
        }
        abi::Frame32 &frame = descriptors[i];
        frame.y.data = base;
        frame.y.offset = 0;
        frame.y.stride = job.width;
        frame.y.scanlines = job.height;
        frame.y.width = job.width;
        frame.y.height = job.height;
        frame.y.bytes = y_bytes;
        frame.chroma.data = chroma;
        frame.chroma.offset = 0;
        frame.chroma.stride = job.width;
        frame.chroma.scanlines = job.height / 2;
        frame.chroma.width = job.width / 2;
        frame.chroma.height = job.height / 2;
        frame.chroma.bytes = uv_bytes;
        frame.base = base;
        frame.bytes = frame_bytes;
        frame.unknown40 = 0;
        frame.formatSelector = abi::kDescriptorSelectorZero;
    }
    RearInputSnapshot *snapshot = nullptr;
    bool snapshot_valid = false;
    uint32_t snapshot_samples = 0;
    const uint8_t *original_frames[kHdrFrameCount] = {
        nullptr, nullptr, nullptr
    };
    abi::Frame32 original_descriptors[4] = {};
    abi::Address32 original_order[kHdrFrameCount] = {};
    if (!valid) {
        result = kHdrInvalid;
    } else if (!scratch_ok) {
        result = kHdrFailure;
    } else {
        const uint32_t route = record->route;
        memcpy(prefix->name04, job.sensorName, 8);
        memcpy(prefix->name24, job.sensorName, 8);
        prefix->frameCount = kHdrFrameCount;
        const size_t order[3] = {
            route == kRouteRearArcSoft ? 0u : 0u,
            route == kRouteRearArcSoft ? 2u : 1u,
            route == kRouteRearArcSoft ? 1u : 2u,
        };
        for (size_t i = 0; i < kHdrFrameCount; ++i) {
            abi::Address32 address = 0;
            if (!ops_.narrow_address(ctx_, &descriptors[order[i]], &address)) {
                valid = false;
                break;
            }
            prefix->frames[i] = address;
        }
        if (!valid) {
            result = kHdrInvalid;
        } else {
            prefix->rotationCandidate = 0u;
            prefix->word1c4 = route == kRouteRearArcSoft ? 2u : 0u;
            prefix->isoCandidate =
                    route == kRouteRearArcSoft ? kRearRawCalibrationIso : 0u;
            const uint32_t reference_iso =
                    job.sensitivity[kReferenceFrameIndex];
            memset(out, kOutputPoison, frame_bytes);
            const uint64_t now = ops_.monotonic_ms == nullptr ?
                    0 : ops_.monotonic_ms(ctx_);
            const uint64_t budget = job.deadlineMs == 0 ?
                    kDefaultDeadlineMs : job.deadlineMs;
            const uint64_t deadline = now > UINT64_MAX - budget ?
                    UINT64_MAX : now + budget;
            using WrapperFn = void (*)(abi::JobPrefix32 *, abi::Frame32 *, void *);
            void *entry = route == kRouteRearArcSoft ?
                    wrapper_rear_ : wrapper_front_;
            if (entry == nullptr) {
                result = kHdrFailure;
            } else {
                if (route == kRouteRearArcSoft) {
                    for (size_t i = 0; i < kHdrFrameCount; ++i) {
                        original_frames[i] = frames[i];
                    }
                    memcpy(original_descriptors, descriptors,
                           sizeof(original_descriptors));
                    memcpy(original_order, prefix->frames,
                           sizeof(original_order));
                    snapshot = static_cast<RearInputSnapshot *>(
                            calloc(1, sizeof(RearInputSnapshot)));
                    if (snapshot == nullptr) {
                        LogRearSnapshot(false, "allocation", 0);
                    } else {
                        bool complete = true;
                        for (size_t i = 0; i < kHdrFrameCount; ++i) {
                            snapshot->count[i] = CaptureHdrProbe(
                                    original_frames[i], frame_bytes,
                                    job.width, job.height,
                                    snapshot->samples[i], kProbeCapacity);
                            if (snapshot->count[i] != kProbeCapacity) {
                                complete = false;
                            }
                        }
                        if (complete) {
                            snapshot_valid = true;
                            snapshot_samples = kProbeCapacity;
                            LogRearSnapshot(true, "ok", snapshot_samples);
                        } else {
                            LogRearSnapshot(false, "incomplete", 0);
                        }
                    }
                    LogLuma("dark", original_frames[0],
                            job.width, job.height);
                    LogLuma("reference", original_frames[1],
                            job.width, job.height);
                    LogLuma("light", original_frames[2],
                            job.width, job.height);
                    LogChroma("dark", original_frames[0] + y_bytes,
                              job.width, job.height);
                    LogChroma("reference", original_frames[1] + y_bytes,
                              job.width, job.height);
                    LogChroma("light", original_frames[2] + y_bytes,
                              job.width, job.height);
                    LogOutputLayout("reference", original_frames[1],
                                    y_bytes, job.width, job.height);
                    LogRearInvocation(job, *prefix, reference_iso,
                                      descriptors);
                    if (snapshot_valid) {
                        const HdrProbePairDelta pair = CompareHdrProbePair(
                                snapshot->samples[0], snapshot->samples[2],
                                snapshot_samples);
                        LogPairDelta("dark_light", "pre", pair);
                    }
                }
                WrapperFn wrapper = reinterpret_cast<WrapperFn>(entry);
                LogOutputDescriptor(descriptors[3], y_bytes, uv_bytes);
                wrapper(prefix, &descriptors[3], opaque);
                const uint64_t after = ops_.monotonic_ms == nullptr ?
                        0 : ops_.monotonic_ms(ctx_);
                if (route == kRouteRearArcSoft) {
                    uint32_t frame_ptr_changed = 0;
                    for (size_t i = 0; i < kHdrFrameCount; ++i) {
                        if (frames[i] != original_frames[i]) {
                            frame_ptr_changed |= 1u << i;
                        }
                    }
                    uint32_t descriptor_changed = 0;
                    for (size_t i = 0; i < 4; ++i) {
                        if (memcmp(&descriptors[i], &original_descriptors[i],
                                   sizeof(abi::Frame32)) != 0) {
                            descriptor_changed |= 1u << i;
                        }
                    }
                    uint32_t prefix_order_changed = 0;
                    for (size_t i = 0; i < kHdrFrameCount; ++i) {
                        if (prefix->frames[i] != original_order[i]) {
                            prefix_order_changed |= 1u << i;
                        }
                    }
                    uint32_t overlap = 0;
                    uint32_t pair_bit = 0;
                    const abi::Address32 bases[4] = {
                        original_descriptors[0].base,
                        original_descriptors[1].base,
                        original_descriptors[2].base,
                        original_descriptors[3].base,
                    };
                    for (size_t a = 0; a < 4; ++a) {
                        for (size_t b = a + 1; b < 4; ++b) {
                            if (RangesOverlap(
                                        static_cast<uintptr_t>(bases[a]),
                                        static_cast<uintptr_t>(bases[b]),
                                        frame_bytes)) {
                                overlap |= 1u << pair_bit;
                            }
                            ++pair_bit;
                        }
                    }
                    LogBufferIdentity(frame_ptr_changed, descriptor_changed,
                                      prefix_order_changed, overlap);
                    LogInputOwnership(frames, scratch, y_bytes, uv_bytes);
                }
                if (after > deadline) {
                    result = kHdrDeadline;
                } else {
                    if (route == kRouteRearArcSoft) {
                        LogLuma("output", out, job.width, job.height);
                        LogChroma("output", out + y_bytes,
                                  job.width, job.height);
                        LogOutputLayout("output", out, y_bytes,
                                        job.width, job.height);
                        for (size_t i = 0; i < kHdrFrameCount; ++i) {
                            const char *role = kRearRoles[i];
                            char post_role[24] = {};
                            snprintf(post_role, sizeof(post_role), "%s_post",
                                     role);
                            LogLuma(post_role, original_frames[i],
                                    job.width, job.height);
                            LogChroma(post_role, original_frames[i] + y_bytes,
                                      job.width, job.height);
                            if (snapshot_valid) {
                                HdrProbeDelta delta = {};
                                if (CompareHdrProbe(
                                            snapshot->samples[i],
                                            snapshot->count[i],
                                            original_frames[i], frame_bytes,
                                            job.width, job.height, &delta)) {
                                    LogProbeDelta(role, delta);
                                }
                                HdrLumaComparison original_stats = {};
                                if (CompareOriginalHdrLuma(
                                            snapshot->samples[i],
                                            snapshot->count[i], out,
                                            frame_bytes, job.width,
                                            job.height, &original_stats)) {
                                    LogLumaComparison(role, "pre_wrapper",
                                                      original_stats);
                                }
                                ChromaComparison chroma_compare = {};
                                if (CompareOriginalHdrChroma(
                                            snapshot->samples[i],
                                            snapshot->count[i], out,
                                            frame_bytes, job.width,
                                            job.height, &chroma_compare)) {
                                    LogOriginalChromaComparison(
                                            role, chroma_compare);
                                }
                            }
                            const HdrLumaComparison live_stats =
                                    CompareHdrLuma(original_frames[i], out,
                                                   job.width, job.height);
                            LogLumaComparison(role, "post_wrapper",
                                              live_stats);
                        }
                        static const char *const kScratchRoles[kHdrFrameCount] = {
                            "dark_scratch", "reference_scratch", "light_scratch"
                        };
                        for (size_t i = 0; i < kHdrFrameCount; ++i) {
                            LogLuma(kScratchRoles[i], scratch[i],
                                    job.width, job.height);
                            LogLumaComparison(kScratchRoles[i], "scratch_vs_output",
                                    CompareHdrLuma(scratch[i], out,
                                                   job.width, job.height));
                        }
                        if (snapshot_valid) {
                            HdrProbePairDelta pair = {};
                            if (CompareHdrFramesPair(
                                        original_frames[0],
                                        original_frames[2], frame_bytes,
                                        job.width, job.height, &pair)) {
                                LogPairDelta("dark_light", "post", pair);
                            }
                        }
                    }
                    const PlaneSample y = SamplePlane(out, y_bytes);
                    const PlaneSample uv = SamplePlane(out + y_bytes, uv_bytes);
                    if (route == kRouteRearArcSoft) {
                        LogOutputExactY(y, y_bytes);
                    }
                    LogOutputPlanes(y, uv);
                    const bool any_change =
                            y.changed != 0 || uv.changed != 0;
                    const bool y_evidence =
                            y.evidence >= y_bytes / kMinEvidenceDivisor;
                    result = (any_change && y_evidence) ?
                            kHdrOk : kHdrOutputInvalid;
                }
            }
        }
    }
    for (size_t i = 0; i < kHdrFrameCount; ++i) {
        if (scratch[i] != nullptr) {
            ops_.free_scratch(ctx_, scratch[i]);
        }
    }
    free(snapshot);
    free(opaque);
    free(prefix);
    in_flight_ = false;
    __sync_lock_test_and_set(&g_in_flight, 0);
    return result;
}

bool HdrEngine::Close() {
    if (!opened_) {
        return true;
    }
    if (in_flight_ || __sync_add_and_fetch(&g_in_flight, 0) != 0) {
        return false;
    }
    if (native_handle_ != nullptr && ops_.close != nullptr) {
        ops_.close(ctx_, native_handle_);
    }
    native_handle_ = nullptr;
    init_rear_ = nullptr;
    wrapper_rear_ = nullptr;
    init_front_ = nullptr;
    wrapper_front_ = nullptr;
    memset(opened_module_sha256_, 0, sizeof(opened_module_sha256_));
    opened_ = false;
    return true;
}

}  // namespace hdr
}  // namespace opcamera
