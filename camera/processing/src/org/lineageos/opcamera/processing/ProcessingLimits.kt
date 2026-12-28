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

package org.lineageos.opcamera.processing

object ProcessingLimits {
    // YUV420 planar only.
    const val MAX_PLANES = 3
    // Next power of two above the 5168x3888 sensor.
    const val MAX_DIMENSION = 8192
    // Above a full 5168x3888 YUV420 frame (~29.8 MiB) with margin.
    const val MAX_REGION_BYTES = 64 * 1024 * 1024

    fun check(spec: FrameSpec, regionBytes: Int): ProcessingStatus {
        val format = FrameFormat.fromCode(spec.formatCode)
            ?: return ProcessingStatus.INVALID_FRAME
        if (spec.width <= 0 || spec.height <= 0) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (spec.width > MAX_DIMENSION || spec.height > MAX_DIMENSION) {
            return ProcessingStatus.LIMIT_EXCEEDED
        }
        if (spec.planes.size != format.planeCount) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (regionBytes <= 0) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (regionBytes > MAX_REGION_BYTES) {
            return ProcessingStatus.LIMIT_EXCEEDED
        }

        var previousOffset = -1
        var previousEnd = 0L
        for (plane in spec.planes) {
            if (plane.offset < 0 ||
                plane.stride <= 0 ||
                plane.length <= 0
            ) {
                return ProcessingStatus.INVALID_FRAME
            }
            if (plane.offset < previousOffset ||
                plane.offset.toLong() < previousEnd
            ) {
                return ProcessingStatus.INVALID_FRAME
            }
            val end = plane.offset.toLong() + plane.length.toLong()
            if (end > regionBytes.toLong()) {
                return ProcessingStatus.INVALID_FRAME
            }
            previousOffset = plane.offset
            previousEnd = end
        }
        return ProcessingStatus.OK
    }
}
