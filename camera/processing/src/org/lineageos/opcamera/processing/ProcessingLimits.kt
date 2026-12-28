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
    const val MAX_INPUT_FRAMES = 4
    const val MAX_METADATA_ENTRIES = 8
    const val MAX_METADATA_INTS = 64
    const val MAX_METADATA_TOTAL_INTS = 128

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
        for ((planeIndex, plane) in spec.planes.withIndex()) {
            if (plane.offset < 0 ||
                plane.stride <= 0 ||
                plane.length <= 0
            ) {
                return ProcessingStatus.INVALID_FRAME
            }
            val minimumLength = FrameFormat.minimumPlaneLength(
                spec.width,
                spec.height,
                planeIndex,
                plane.stride
            )
            if (plane.length.toLong() < minimumLength) {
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

    fun checkRequest(
        request: ProcessingRequest,
        inputRegionBytes: Int,
        outputRegionBytes: Int
    ): ProcessingStatus {
        val frames = request.inputs.frames
        if (frames.isEmpty()) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (frames.size > MAX_INPUT_FRAMES) {
            return ProcessingStatus.LIMIT_EXCEEDED
        }
        val metadataStatus = checkMetadata(request.metadata, frames.size)
        if (metadataStatus != ProcessingStatus.OK) {
            return metadataStatus
        }
        for (frame in frames) {
            val frameStatus = check(frame, inputRegionBytes)
            if (frameStatus != ProcessingStatus.OK) {
                return frameStatus
            }
        }
        val outputStatus = check(request.output, outputRegionBytes)
        if (outputStatus != ProcessingStatus.OK) {
            return outputStatus
        }
        return checkInputLayout(frames, inputRegionBytes)
    }

    private fun checkMetadata(
        metadata: ProcessingMetadata,
        frameCount: Int
    ): ProcessingStatus {
        val entries = metadata.entries
        if (entries.size > MAX_METADATA_ENTRIES) {
            return ProcessingStatus.LIMIT_EXCEEDED
        }
        var totalInts = 0L
        for (entry in entries) {
            totalInts += entry.ints.size.toLong()
        }
        if (totalInts > MAX_METADATA_TOTAL_INTS) {
            return ProcessingStatus.LIMIT_EXCEEDED
        }
        val seenKeys = HashSet<Int>()
        for (entry in entries) {
            val status = checkMetadataEntry(entry, frameCount, seenKeys)
            if (status != ProcessingStatus.OK) {
                return status
            }
        }
        return ProcessingStatus.OK
    }

    private fun checkMetadataEntry(
        entry: MetadataEntry,
        frameCount: Int,
        seenKeys: MutableSet<Int>
    ): ProcessingStatus {
        val expectedType = when (entry.key) {
            ProcessingMetadata.KEY_STRENGTH -> ProcessingMetadata.TYPE_FLOAT
            ProcessingMetadata.KEY_FRAME_ROLES -> ProcessingMetadata.TYPE_INT_ARRAY
            ProcessingMetadata.KEY_FACE_RECTS -> ProcessingMetadata.TYPE_INT_ARRAY
            else -> return ProcessingStatus.INVALID_FRAME
        }
        if (entry.type != expectedType || !seenKeys.add(entry.key)) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (entry.type != ProcessingMetadata.TYPE_INT_ARRAY &&
            entry.ints.isNotEmpty()
        ) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (entry.type != ProcessingMetadata.TYPE_INT && entry.intValue != 0) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (entry.type != ProcessingMetadata.TYPE_FLOAT && entry.floatValue != 0f) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (entry.type == ProcessingMetadata.TYPE_INT_ARRAY) {
            if (entry.ints.size !in 1..MAX_METADATA_INTS) {
                return ProcessingStatus.INVALID_FRAME
            }
            when (entry.key) {
                ProcessingMetadata.KEY_FRAME_ROLES -> {
                    if (entry.ints.size != frameCount ||
                        entry.ints.any { !isValidRole(it) }
                    ) {
                        return ProcessingStatus.INVALID_FRAME
                    }
                }
                ProcessingMetadata.KEY_FACE_RECTS -> {
                    if (entry.ints.size % 4 != 0) {
                        return ProcessingStatus.INVALID_FRAME
                    }
                }
            }
        }
        return ProcessingStatus.OK
    }

    private fun isValidRole(value: Int): Boolean =
        value == ProcessingMetadata.ROLE_DEFAULT ||
            value == ProcessingMetadata.ROLE_DARK ||
            value == ProcessingMetadata.ROLE_LIGHT ||
            value == ProcessingMetadata.ROLE_REFERENCE

    private fun checkInputLayout(
        frames: List<FrameSpec>,
        regionBytes: Int
    ): ProcessingStatus {
        var previousOffset = -1
        var previousEnd = 0L
        for (frame in frames) {
            for (plane in frame.planes) {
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
        }
        return ProcessingStatus.OK
    }
}
