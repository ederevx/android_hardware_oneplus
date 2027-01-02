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

}  // namespace hdr
}  // namespace opcamera

#endif  // OPCAMERA_HDR_LUMA_H_
