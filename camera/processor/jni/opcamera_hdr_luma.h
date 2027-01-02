/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OPCAMERA_HDR_LUMA_H_
#define OPCAMERA_HDR_LUMA_H_

#include <stddef.h>
#include <stdint.h>

namespace opcamera {
namespace hdr {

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

    for (uint32_t row = 0; row < height; row += 16) {
        const uint32_t start = (row / 16u * 7u) % 16u;

        for (uint32_t col = start; col < width; col += 16) {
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

inline HdrLumaComparison CompareHdrLuma(const uint8_t *input,
                                        const uint8_t *output,
                                        uint32_t width,
                                        uint32_t height) {
    HdrLumaComparison stats = {};
    if (input == nullptr || output == nullptr ||
        width == 0 || height == 0) {
        return stats;
    }

    for (uint32_t row = 0; row < height; row += 16) {
        const uint32_t start = (row / 16u * 7u) % 16u;

        for (uint32_t col = start; col < width; col += 16) {
            const size_t offset = static_cast<size_t>(row) * width + col;
            const uint32_t a = input[offset];
            const uint32_t b = output[offset];

            ++stats.samples;
            stats.input_sum += a;
            stats.output_sum += b;
            stats.absolute_difference_sum += a > b ? a - b : b - a;
            if (b < a) ++stats.output_below_input;
            if (b == a) ++stats.output_equal_input;

            uint32_t band = 0;
            if (a >= 128) {
                band = 4;
            } else if (a >= 64) {
                band = 3;
            } else if (a >= 32) {
                band = 2;
            } else if (a >= 16) {
                band = 1;
            }
            ++stats.bands[band].count;
            stats.bands[band].input_sum += a;
            stats.bands[band].output_sum += b;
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
    for (uint32_t row = 0; row < height; row += 16) {
        uint32_t start = (row / 16u * 7u) % 16u;
        start &= ~1u;

        for (uint32_t col = start; col + 1u < width; col += 16) {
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

}  // namespace hdr
}  // namespace opcamera

#endif  // OPCAMERA_HDR_LUMA_H_
