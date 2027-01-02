/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OPCAMERA_HDR_LUMA_H_
#define OPCAMERA_HDR_LUMA_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace opcamera {
namespace hdr {

constexpr uint32_t kProbeStep = 16u;
constexpr uint32_t kProbeRowPhase = 7u;

inline uint32_t ProbeColumnStart(uint32_t row) {
    return (row / kProbeStep * kProbeRowPhase) % kProbeStep;
}

struct LumaStats {
    uint32_t count;
    uint64_t sum;
    uint32_t below8;
    uint32_t below16;
    uint32_t clipped;
    uint32_t histogram[256];
    uint8_t minimum;
    uint8_t maximum;
};

inline LumaStats MeasureLuma(const uint8_t *data,
                             uint32_t width,
                             uint32_t height) {
    LumaStats stats = {};
    stats.minimum = 255;

    if (data == nullptr || width == 0 || height == 0) {
        stats.minimum = 0;
        return stats;
    }

    for (uint32_t row = 0; row < height; row += kProbeStep) {
        const uint32_t start = ProbeColumnStart(row);

        for (uint32_t col = start; col < width; col += kProbeStep) {
            const uint8_t value =
                    data[static_cast<size_t>(row) * width + col];

            ++stats.count;
            stats.sum += value;
            ++stats.histogram[value];

            if (value < 8) ++stats.below8;
            if (value < 16) ++stats.below16;
            if (value >= 250) ++stats.clipped;

            if (value < stats.minimum) stats.minimum = value;
            if (value > stats.maximum) stats.maximum = value;
        }
    }

    return stats;
}

inline uint32_t LumaPercentile(const LumaStats &stats, uint32_t percent) {
    if (stats.count == 0) return 0;

    const uint64_t threshold =
            (static_cast<uint64_t>(stats.count) * percent + 99u) / 100u;

    uint64_t cumulative = 0;
    for (uint32_t i = 0; i < 256; ++i) {
        cumulative += stats.histogram[i];
        if (cumulative >= threshold) return i;
    }
    return 255;
}

inline uint32_t Permille(uint32_t part, uint32_t total) {
    if (total == 0) return 0;
    return static_cast<uint32_t>(
            (static_cast<uint64_t>(part) * 1000u + total / 2u) / total);
}

inline uint32_t RatioScaled(uint64_t numerator, uint64_t denominator,
                            uint64_t scale) {
    if (denominator == 0) return 0;
    return static_cast<uint32_t>(
            (numerator * scale + denominator / 2u) / denominator);
}

inline bool RangesOverlap(uintptr_t a, uintptr_t b, size_t bytes) {
    if (bytes == 0) return false;
    return a <= b ? b - a < bytes : a - b < bytes;
}

constexpr uint32_t kLumaBandCount = 5;

struct LumaBandComparison {
    uint32_t count;
    uint64_t input_sum;
    uint64_t output_sum;
};

struct HdrLumaComparison {
    uint32_t samples;
    uint64_t input_sum;
    uint64_t output_sum;
    uint64_t absolute_difference_sum;
    uint32_t output_below_input;
    uint32_t output_equal_input;
    LumaBandComparison bands[kLumaBandCount];
};

inline void AddLumaComparison(HdrLumaComparison *stats,
                              uint32_t input,
                              uint32_t output) {
    ++stats->samples;
    stats->input_sum += input;
    stats->output_sum += output;
    stats->absolute_difference_sum +=
            input > output ? input - output : output - input;
    if (output < input) ++stats->output_below_input;
    if (output == input) ++stats->output_equal_input;

    uint32_t band = 0;
    if (input >= 128) {
        band = 4;
    } else if (input >= 64) {
        band = 3;
    } else if (input >= 32) {
        band = 2;
    } else if (input >= 16) {
        band = 1;
    }
    ++stats->bands[band].count;
    stats->bands[band].input_sum += input;
    stats->bands[band].output_sum += output;
}

inline HdrLumaComparison CompareHdrLuma(const uint8_t *input,
                                        const uint8_t *output,
                                        uint32_t width,
                                        uint32_t height) {
    HdrLumaComparison stats = {};
    if (input == nullptr || output == nullptr ||
        width == 0 || height == 0) {
        return stats;
    }

    for (uint32_t row = 0; row < height; row += kProbeStep) {
        const uint32_t start = ProbeColumnStart(row);

        for (uint32_t col = start; col < width; col += kProbeStep) {
            const size_t offset = static_cast<size_t>(row) * width + col;
            AddLumaComparison(&stats, input[offset], output[offset]);
        }
    }
    return stats;
}

struct ChromaComponentStats {
    uint32_t count;
    uint64_t sum;
    uint64_t absolute_deviation_sum;
    uint32_t histogram[256];
    uint8_t minimum;
    uint8_t maximum;
};

struct ChromaStats {
    ChromaComponentStats c0;
    ChromaComponentStats c1;
};

inline ChromaStats MeasureChroma(const uint8_t *data,
                                 uint32_t width,
                                 uint32_t height) {
    ChromaStats stats = {};
    stats.c0.minimum = 255;
    stats.c1.minimum = 255;
    if (data == nullptr || width == 0 || height < 2 ||
        (width & 1u) != 0 || (height & 1u) != 0) {
        stats.c0.minimum = 0;
        stats.c1.minimum = 0;
        return stats;
    }

    const size_t uv_bytes = static_cast<size_t>(width) * (height / 2);
    for (uint32_t row = 0; row < height; row += kProbeStep) {
        uint32_t start = ProbeColumnStart(row);
        start &= ~1u;

        for (uint32_t col = start; col + 1u < width; col += kProbeStep) {
            const size_t offset =
                    static_cast<size_t>(row / 2u) * width + col;
            if (offset + 1u >= uv_bytes) continue;
            const uint8_t c0 = data[offset];
            const uint8_t c1 = data[offset + 1u];
            ChromaComponentStats *components[2] = {&stats.c0, &stats.c1};
            const uint8_t values[2] = {c0, c1};
            for (uint32_t i = 0; i < 2; ++i) {
                ChromaComponentStats &component = *components[i];
                const uint8_t value = values[i];
                ++component.count;
                component.sum += value;
                component.absolute_deviation_sum +=
                        value > 128 ? value - 128 : 128 - value;
                ++component.histogram[value];
                if (value < component.minimum) component.minimum = value;
                if (value > component.maximum) component.maximum = value;
            }
        }
    }
    if (stats.c0.count == 0) stats.c0.minimum = 0;
    if (stats.c1.count == 0) stats.c1.minimum = 0;
    return stats;
}

inline uint32_t ChromaPercentile(const ChromaComponentStats &stats,
                                 uint32_t percent) {
    if (stats.count == 0) return 0;

    const uint64_t threshold =
            (static_cast<uint64_t>(stats.count) * percent + 99u) / 100u;

    uint64_t cumulative = 0;
    for (uint32_t i = 0; i < 256; ++i) {
        cumulative += stats.histogram[i];
        if (cumulative >= threshold) return i;
    }
    return 255;
}

struct HdrProbePixel {
    uint8_t y;
    uint8_t c0;
    uint8_t c1;
};

static_assert(sizeof(HdrProbePixel) == 3,
              "HDR probe samples must remain packed");

inline bool ValidProbeFrame(const uint8_t *frame, size_t frame_bytes,
                            uint32_t width, uint32_t height) {
    if (frame == nullptr || width == 0 || height == 0 ||
        (width & 1u) != 0 || (height & 1u) != 0) {
        return false;
    }
    const uint64_t y_bytes = static_cast<uint64_t>(width) * height;
    const uint64_t uv_bytes = y_bytes / 2u;
    return y_bytes <= frame_bytes && uv_bytes <= frame_bytes - y_bytes;
}

inline size_t CaptureHdrProbe(const uint8_t *frame, size_t frame_bytes,
                              uint32_t width, uint32_t height,
                              HdrProbePixel *samples, size_t capacity) {
    if (samples == nullptr ||
        !ValidProbeFrame(frame, frame_bytes, width, height)) {
        return 0;
    }
    const size_t y_bytes = static_cast<size_t>(width) * height;
    const uint8_t *chroma = frame + y_bytes;
    size_t count = 0;
    for (uint32_t row = 0; row < height; row += kProbeStep) {
        const uint32_t start = ProbeColumnStart(row);
        for (uint32_t col = start; col < width; col += kProbeStep) {
            if (count >= capacity) return 0;
            const size_t y_offset = static_cast<size_t>(row) * width + col;
            const size_t c_offset =
                    static_cast<size_t>(row / 2u) * width + (col & ~1u);
            samples[count].y = frame[y_offset];
            samples[count].c0 = chroma[c_offset];
            samples[count].c1 = chroma[c_offset + 1u];
            ++count;
        }
    }
    return count;
}

struct ProbePlaneDelta {
    uint32_t changed;
    uint32_t before_checksum;
    uint32_t after_checksum;
    uint64_t before_sum;
    uint64_t after_sum;
    uint64_t absolute_difference_sum;
};

struct HdrProbeDelta {
    uint32_t samples;
    ProbePlaneDelta y;
    ProbePlaneDelta c0;
    ProbePlaneDelta c1;
};

inline void AddProbeDelta(ProbePlaneDelta *delta,
                          uint8_t before,
                          uint8_t after) {
    if (before != after) ++delta->changed;
    delta->before_sum += before;
    delta->after_sum += after;
    delta->absolute_difference_sum +=
            before > after ? before - after : after - before;
    delta->before_checksum = (delta->before_checksum ^ before) * 16777619u;
    delta->after_checksum = (delta->after_checksum ^ after) * 16777619u;
}

inline void InitProbeDelta(HdrProbeDelta *delta) {
    *delta = {};
    delta->y.before_checksum = 2166136261u;
    delta->y.after_checksum = 2166136261u;
    delta->c0.before_checksum = 2166136261u;
    delta->c0.after_checksum = 2166136261u;
    delta->c1.before_checksum = 2166136261u;
    delta->c1.after_checksum = 2166136261u;
}

inline bool CompareHdrProbe(const HdrProbePixel *before,
                            size_t before_count,
                            const uint8_t *current,
                            size_t frame_bytes,
                            uint32_t width,
                            uint32_t height,
                            HdrProbeDelta *result) {
    if (before == nullptr || result == nullptr ||
        !ValidProbeFrame(current, frame_bytes, width, height)) {
        return false;
    }
    InitProbeDelta(result);
    const size_t y_bytes = static_cast<size_t>(width) * height;
    const uint8_t *chroma = current + y_bytes;
    size_t index = 0;
    for (uint32_t row = 0; row < height; row += kProbeStep) {
        const uint32_t start = ProbeColumnStart(row);
        for (uint32_t col = start; col < width; col += kProbeStep) {
            if (index >= before_count) return false;
            const size_t y_offset = static_cast<size_t>(row) * width + col;
            const size_t c_offset =
                    static_cast<size_t>(row / 2u) * width + (col & ~1u);
            AddProbeDelta(&result->y, before[index].y, current[y_offset]);
            AddProbeDelta(&result->c0, before[index].c0, chroma[c_offset]);
            AddProbeDelta(&result->c1, before[index].c1,
                          chroma[c_offset + 1u]);
            ++index;
            ++result->samples;
        }
    }
    return index == before_count;
}

struct HdrProbePairDelta {
    uint32_t samples;
    uint32_t equal_y;
    uint32_t equal_c0;
    uint32_t equal_c1;
    uint64_t y_absolute_difference_sum;
    uint64_t c0_absolute_difference_sum;
    uint64_t c1_absolute_difference_sum;
};

inline HdrProbePairDelta CompareHdrProbePair(const HdrProbePixel *a,
                                             const HdrProbePixel *b,
                                             size_t count) {
    HdrProbePairDelta result = {};
    if (a == nullptr || b == nullptr) return result;
    for (size_t i = 0; i < count; ++i) {
        ++result.samples;
        if (a[i].y == b[i].y) ++result.equal_y;
        if (a[i].c0 == b[i].c0) ++result.equal_c0;
        if (a[i].c1 == b[i].c1) ++result.equal_c1;
        result.y_absolute_difference_sum +=
                a[i].y > b[i].y ? a[i].y - b[i].y : b[i].y - a[i].y;
        result.c0_absolute_difference_sum +=
                a[i].c0 > b[i].c0 ? a[i].c0 - b[i].c0 : b[i].c0 - a[i].c0;
        result.c1_absolute_difference_sum +=
                a[i].c1 > b[i].c1 ? a[i].c1 - b[i].c1 : b[i].c1 - a[i].c1;
    }
    return result;
}

inline bool CompareHdrFramesPair(const uint8_t *a,
                                 const uint8_t *b,
                                 size_t frame_bytes,
                                 uint32_t width,
                                 uint32_t height,
                                 HdrProbePairDelta *result) {
    if (result == nullptr ||
        !ValidProbeFrame(a, frame_bytes, width, height) ||
        !ValidProbeFrame(b, frame_bytes, width, height)) {
        return false;
    }
    *result = {};
    const size_t y_bytes = static_cast<size_t>(width) * height;
    const uint8_t *ca = a + y_bytes;
    const uint8_t *cb = b + y_bytes;
    for (uint32_t row = 0; row < height; row += kProbeStep) {
        const uint32_t start = ProbeColumnStart(row);
        for (uint32_t col = start; col < width; col += kProbeStep) {
            const size_t y_offset = static_cast<size_t>(row) * width + col;
            const size_t c_offset =
                    static_cast<size_t>(row / 2u) * width + (col & ~1u);
            const uint32_t ay = a[y_offset], by = b[y_offset];
            const uint32_t ac0 = ca[c_offset], bc0 = cb[c_offset];
            const uint32_t ac1 = ca[c_offset + 1u], bc1 = cb[c_offset + 1u];
            ++result->samples;
            if (ay == by) ++result->equal_y;
            if (ac0 == bc0) ++result->equal_c0;
            if (ac1 == bc1) ++result->equal_c1;
            result->y_absolute_difference_sum +=
                    ay > by ? ay - by : by - ay;
            result->c0_absolute_difference_sum +=
                    ac0 > bc0 ? ac0 - bc0 : bc0 - ac0;
            result->c1_absolute_difference_sum +=
                    ac1 > bc1 ? ac1 - bc1 : bc1 - ac1;
        }
    }
    return true;
}

struct HdrBufferDiff {
    uint32_t y_changed;
    uint32_t uv_changed;
    uint32_t first_changed;
};

constexpr size_t kBufferDiffChunk = 4096u;

inline bool CompareHdrBuffers(const uint8_t *a, const uint8_t *b,
                              size_t y_bytes, size_t uv_bytes,
                              HdrBufferDiff *out) {
    if (a == nullptr || b == nullptr || out == nullptr ||
        y_bytes > UINT32_MAX || uv_bytes > UINT32_MAX - y_bytes) {
        return false;
    }
    *out = HdrBufferDiff{0u, 0u, UINT32_MAX};
    const size_t total = y_bytes + uv_bytes;
    for (size_t chunk = 0; chunk < total; chunk += kBufferDiffChunk) {
        const size_t n = total - chunk < kBufferDiffChunk ?
                total - chunk : kBufferDiffChunk;
        if (memcmp(a + chunk, b + chunk, n) == 0) {
            continue;
        }
        for (size_t i = chunk; i < chunk + n; ++i) {
            if (a[i] == b[i]) {
                continue;
            }
            if (out->first_changed == UINT32_MAX) {
                out->first_changed = static_cast<uint32_t>(i);
            }
            if (i < y_bytes) {
                ++out->y_changed;
            } else {
                ++out->uv_changed;
            }
        }
    }
    return true;
}

constexpr uint32_t kArcResultIndexNone = 3u;
constexpr uint32_t kArcResultIndexAmbiguous = 4u;

// Engine role bits: 0=dark, 1=reference, 2=light. CHdrDenoise passes
// images as [reference, dark, light]; ARC_HDR_Process copies
// images[result] into images[count-1] (light) when result != 2.
inline uint32_t InferArcResultIndex(uint32_t changed_mask,
                                    bool dark_equals_light,
                                    bool reference_equals_light) {
    switch (changed_mask & 7u) {
        case 0u: return kArcResultIndexNone;
        case 4u: return 2u;
        case 5u: return dark_equals_light ? 1u : kArcResultIndexAmbiguous;
        case 6u: return reference_equals_light ? 0u :
                kArcResultIndexAmbiguous;
        default: return kArcResultIndexAmbiguous;
    }
}

inline bool CompareOriginalHdrLuma(const HdrProbePixel *original,
                                   size_t count,
                                   const uint8_t *output,
                                   size_t output_bytes,
                                   uint32_t width,
                                   uint32_t height,
                                   HdrLumaComparison *result) {
    if (original == nullptr || result == nullptr || output == nullptr ||
        width == 0 || height == 0) {
        return false;
    }
    const uint64_t y_bytes = static_cast<uint64_t>(width) * height;
    if (y_bytes > output_bytes) return false;
    HdrLumaComparison stats = {};
    size_t index = 0;
    for (uint32_t row = 0; row < height; row += kProbeStep) {
        const uint32_t start = ProbeColumnStart(row);
        for (uint32_t col = start; col < width; col += kProbeStep) {
            if (index >= count) return false;
            const size_t y_offset = static_cast<size_t>(row) * width + col;
            AddLumaComparison(&stats, original[index].y, output[y_offset]);
            ++index;
        }
    }
    if (index != count) return false;
    *result = stats;
    return true;
}

struct ChromaComparison {
    uint32_t samples;
    uint64_t direct_error_sum;
    uint64_t swapped_error_sum;
};

inline bool CompareOriginalHdrChroma(const HdrProbePixel *original,
                                     size_t count,
                                     const uint8_t *output,
                                     size_t output_bytes,
                                     uint32_t width,
                                     uint32_t height,
                                     ChromaComparison *result) {
    if (original == nullptr || result == nullptr || output == nullptr ||
        !ValidProbeFrame(output, output_bytes, width, height)) {
        return false;
    }
    const size_t y_bytes = static_cast<size_t>(width) * height;
    const uint8_t *chroma = output + y_bytes;
    ChromaComparison stats = {};
    size_t index = 0;
    for (uint32_t row = 0; row < height; row += kProbeStep) {
        const uint32_t start = ProbeColumnStart(row);
        for (uint32_t col = start; col < width; col += kProbeStep) {
            if (index >= count) return false;
            const size_t c_offset =
                    static_cast<size_t>(row / 2u) * width + (col & ~1u);
            const uint32_t c0 = chroma[c_offset];
            const uint32_t c1 = chroma[c_offset + 1u];
            const uint32_t a0 = original[index].c0;
            const uint32_t a1 = original[index].c1;
            stats.direct_error_sum +=
                    (a0 > c0 ? a0 - c0 : c0 - a0) +
                    (a1 > c1 ? a1 - c1 : c1 - a1);
            stats.swapped_error_sum +=
                    (a0 > c1 ? a0 - c1 : c1 - a0) +
                    (a1 > c0 ? a1 - c0 : c0 - a1);
            ++stats.samples;
            ++index;
        }
    }
    if (index != count) return false;
    *result = stats;
    return true;
}

struct OutputLayoutStats {
    uint32_t samples;
    uint32_t row_pairs;
    uint64_t row0_sum;
    uint64_t row1_sum;
    uint64_t horizontal_difference_sum;
    uint32_t horizontal_pairs;
    uint64_t vertical_difference_sum;
    uint32_t vertical_pairs;
};

inline OutputLayoutStats MeasureOutputLayout(const uint8_t *y,
                                             size_t y_bytes,
                                             uint32_t width,
                                             uint32_t height) {
    OutputLayoutStats stats = {};
    if (y == nullptr || width == 0 || height == 0 ||
        static_cast<uint64_t>(width) * height > y_bytes) {
        return stats;
    }
    for (uint32_t row = 0; row < height; row += kProbeStep) {
        const uint32_t start = ProbeColumnStart(row);
        for (uint32_t col = start; col < width; col += kProbeStep) {
            const size_t offset = static_cast<size_t>(row) * width + col;
            const uint8_t value = y[offset];
            ++stats.samples;
            if (row + 1u < height) {
                const uint8_t next_row = y[offset + width];
                stats.row0_sum += value;
                stats.row1_sum += next_row;
                ++stats.row_pairs;
                stats.vertical_difference_sum +=
                        value > next_row ? value - next_row
                                         : next_row - value;
                ++stats.vertical_pairs;
            }
            if (col + 1u < width) {
                const uint8_t next_col = y[offset + 1u];
                stats.horizontal_difference_sum +=
                        value > next_col ? value - next_col
                                         : next_col - value;
                ++stats.horizontal_pairs;
            }
        }
    }
    return stats;
}

}  // namespace hdr
}  // namespace opcamera

#endif  // OPCAMERA_HDR_LUMA_H_
