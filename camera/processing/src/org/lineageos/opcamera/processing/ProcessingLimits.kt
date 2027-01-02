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

    // Qualified HDR source geometry: 3 x 4608x3456 YUV420 frames.
    const val HDR_WIDTH = 4608
    const val HDR_HEIGHT = 3456
    const val HDR_FRAME_BYTES = 4608 * 3456 * 3 / 2
    const val HDR_MAX_REGION_BYTES = 72_000_000 // 3 * HDR_FRAME_BYTES + margin
    const val HDR_MAX_EXPOSURE_NS = 250_000_000L
    const val HDR_SENSOR_REAR_FIRST = 0x696d7833 // "imx3"
    const val HDR_SENSOR_REAR_SECOND = 0x39380000 // "98\0\0"
    const val HDR_SENSOR_FRONT_SECOND = 0x37310000 // "71\0\0"

    fun check(spec: FrameSpec, regionBytes: Int): ProcessingStatus =
        check(spec, regionBytes, MAX_REGION_BYTES)

    private fun check(
        spec: FrameSpec,
        regionBytes: Int,
        maxRegionBytes: Int
    ): ProcessingStatus {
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
        if (regionBytes > maxRegionBytes) {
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
        val hdr = hasHdrMetadata(request.metadata)
        if (hdr) {
            val hdrStatus = checkHdrRequest(request)
            if (hdrStatus != ProcessingStatus.OK) {
                return hdrStatus
            }
        }
        val maxRegion = if (hdr) HDR_MAX_REGION_BYTES else MAX_REGION_BYTES
        for (frame in frames) {
            val frameStatus = check(frame, inputRegionBytes, maxRegion)
            if (frameStatus != ProcessingStatus.OK) {
                return frameStatus
            }
        }
        val outputStatus = check(request.output, outputRegionBytes, maxRegion)
        if (outputStatus != ProcessingStatus.OK) {
            return outputStatus
        }
        return checkInputLayout(frames, inputRegionBytes)
    }

    private fun hasHdrMetadata(metadata: ProcessingMetadata): Boolean =
        metadata.entries.any {
            it.key == ProcessingMetadata.KEY_HDR_JOB ||
                it.key == ProcessingMetadata.KEY_HDR_DIGEST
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
            ProcessingMetadata.KEY_FRAME_ROLES,
            ProcessingMetadata.KEY_FACE_RECTS,
            ProcessingMetadata.KEY_HDR_JOB,
            ProcessingMetadata.KEY_HDR_DIGEST ->
                ProcessingMetadata.TYPE_INT_ARRAY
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
                ProcessingMetadata.KEY_HDR_JOB -> {
                    if (!checkHdrJob(entry.ints)) {
                        return ProcessingStatus.INVALID_FRAME
                    }
                }
                ProcessingMetadata.KEY_HDR_DIGEST -> {
                    if (entry.ints.size != ProcessingMetadata.HDR_DIGEST_INTS ||
                        entry.ints.all { it == 0 }
                    ) {
                        return ProcessingStatus.INVALID_FRAME
                    }
                }
            }
        }
        return ProcessingStatus.OK
    }

    private fun checkHdrRequest(request: ProcessingRequest): ProcessingStatus {
        val entries = request.metadata.entries
        val jobEntry = entries.firstOrNull {
            it.key == ProcessingMetadata.KEY_HDR_JOB
        } ?: return ProcessingStatus.INVALID_FRAME
        val digestEntry = entries.firstOrNull {
            it.key == ProcessingMetadata.KEY_HDR_DIGEST
        } ?: return ProcessingStatus.INVALID_FRAME
        val rolesEntry = entries.firstOrNull {
            it.key == ProcessingMetadata.KEY_FRAME_ROLES
        } ?: return ProcessingStatus.INVALID_FRAME
        if (jobEntry.ints.size != ProcessingMetadata.HDR_JOB_INTS ||
            digestEntry.ints.size != ProcessingMetadata.HDR_DIGEST_INTS ||
            rolesEntry.ints.size != ProcessingMetadata.HDR_FRAME_COUNT
        ) {
            return ProcessingStatus.INVALID_FRAME
        }
        val frames = request.inputs.frames
        if (frames.size != ProcessingMetadata.HDR_FRAME_COUNT) {
            return ProcessingStatus.INVALID_FRAME
        }
        val roles = rolesEntry.ints
        if (roles.toSet() != setOf(
                ProcessingMetadata.ROLE_DARK,
                ProcessingMetadata.ROLE_LIGHT,
                ProcessingMetadata.ROLE_REFERENCE
            )
        ) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (request.output.width != HDR_WIDTH ||
            request.output.height != HDR_HEIGHT ||
            request.output.formatCode != FrameFormat.YUV420_PLANAR.code
        ) {
            return ProcessingStatus.INVALID_FRAME
        }
        for (frame in frames) {
            if (frame.width != HDR_WIDTH ||
                frame.height != HDR_HEIGHT ||
                frame.formatCode != FrameFormat.YUV420_PLANAR.code
            ) {
                return ProcessingStatus.INVALID_FRAME
            }
        }
        return ProcessingStatus.OK
    }

    private fun checkHdrJob(values: IntArray): Boolean {
        if (values.size != ProcessingMetadata.HDR_JOB_INTS) {
            return false
        }
        val cameraId = values[0]
        val facing = values[1]
        if (cameraId != 0 && cameraId != 1) {
            return false
        }
        if (facing != cameraId) {
            return false
        }
        if (values[2] != HDR_WIDTH || values[3] != HDR_HEIGHT) {
            return false
        }
        if (values[4] != HDR_FRAME_BYTES) {
            return false
        }
        val flags = values[5]
        if ((flags and 0xffff00f8.toInt()) != 0) {
            return false
        }
        val rotation = (flags ushr 8) and 0xff
        if (rotation > 359) {
            return false
        }
        if (values[6] != HDR_SENSOR_REAR_FIRST) {
            return false
        }
        val expectedSecond = if (cameraId == 0) {
            HDR_SENSOR_REAR_SECOND
        } else {
            HDR_SENSOR_FRONT_SECOND
        }
        if (values[7] != expectedSecond) {
            return false
        }
        for (index in 8..10) {
            if (values[index] !in -12..12) {
                return false
            }
        }
        for (index in 0 until ProcessingMetadata.HDR_FRAME_COUNT) {
            val low = values[11 + index].toLong() and 0xffffffffL
            val high = values[14 + index].toLong() and 0xffffffffL
            val exposure = (high shl 32) or low
            if (exposure <= 0L || exposure > HDR_MAX_EXPOSURE_NS) {
                return false
            }
            val sensitivity = values[17 + index]
            if (sensitivity <= 0 || sensitivity > 100_000_000) {
                return false
            }
        }
        return values[20] == ProcessingMetadata.HDR_FRAME_COUNT &&
            values[21] == 0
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
