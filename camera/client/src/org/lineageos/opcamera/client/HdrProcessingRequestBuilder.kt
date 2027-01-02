/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.opcamera.client

import org.lineageos.opcamera.processing.FrameFormat
import org.lineageos.opcamera.processing.FrameSetSpec
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.MetadataEntry
import org.lineageos.opcamera.processing.PlaneSpec
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingRequest
import org.lineageos.opcamera.processing.ProcessingStatus

/**
 * Builds the Aperture-side vendor HDR request. It only packs caller-owned
 * frames and protocol metadata; all vendor format and processing work stays
 * inside OpCameraProcessor.
 */
object HdrProcessingRequestBuilder {
    const val WIDTH = ProcessingLimits.HDR_WIDTH
    const val HEIGHT = ProcessingLimits.HDR_HEIGHT
    const val Y_BYTES = WIDTH * HEIGHT
    const val UV_BYTES = Y_BYTES / 4
    const val FRAME_BYTES = ProcessingLimits.HDR_FRAME_BYTES
    const val INPUT_BYTES = FRAME_BYTES * ProcessingMetadata.HDR_FRAME_COUNT

    private val DIGEST_PATTERN = Regex("^[0-9a-f]{64}$")
    private val VALID_ROLES = setOf(
        ProcessingMetadata.ROLE_DARK,
        ProcessingMetadata.ROLE_REFERENCE,
        ProcessingMetadata.ROLE_LIGHT,
    )

    data class FrameInput(
        val role: Int,
        val y: ByteArray,
        val u: ByteArray,
        val v: ByteArray,
        val exposureTimeNs: Long,
        val sensitivity: Int,
        val evOffset: Int,
    )

    fun frameSpec(base: Int): FrameSpec = FrameSpec(
        WIDTH,
        HEIGHT,
        FrameFormat.YUV420_PLANAR,
        listOf(
            PlaneSpec(base, WIDTH, Y_BYTES),
            PlaneSpec(base + Y_BYTES, WIDTH / 2, UV_BYTES),
            PlaneSpec(base + Y_BYTES + UV_BYTES, WIDTH / 2, UV_BYTES),
        ),
    )

    fun outputFrameSpec(): FrameSpec = frameSpec(0)

    fun inputFrameSetSpec(): FrameSetSpec = FrameSetSpec(
        (0 until ProcessingMetadata.HDR_FRAME_COUNT).map { index ->
            frameSpec(index * FRAME_BYTES)
        }
    )

    fun build(
        cameraId: Int,
        digestSha256: String,
        frames: List<FrameInput>,
    ): ProcessingRequest? {
        if (cameraId !in 0..1) {
            return null
        }
        if (!DIGEST_PATTERN.matches(digestSha256)) {
            return null
        }
        if (frames.size != ProcessingMetadata.HDR_FRAME_COUNT) {
            return null
        }
        if (frames.map { it.role }.toSet() != VALID_ROLES) {
            return null
        }
        for (frame in frames) {
            if (frame.y.size != Y_BYTES ||
                frame.u.size != UV_BYTES ||
                frame.v.size != UV_BYTES
            ) {
                return null
            }
            if (frame.evOffset !in -12..12 ||
                frame.exposureTimeNs <= 0L ||
                frame.exposureTimeNs > ProcessingLimits.HDR_MAX_EXPOSURE_NS ||
                frame.sensitivity <= 0 ||
                frame.sensitivity > 100_000_000
            ) {
                return null
            }
        }
        val job = IntArray(ProcessingMetadata.HDR_JOB_INTS)
        job[0] = cameraId
        job[1] = cameraId
        job[2] = WIDTH
        job[3] = HEIGHT
        job[4] = FRAME_BYTES
        job[5] = 0
        job[6] = ProcessingLimits.HDR_SENSOR_REAR_FIRST
        job[7] = if (cameraId == 0) {
            ProcessingLimits.HDR_SENSOR_REAR_SECOND
        } else {
            ProcessingLimits.HDR_SENSOR_FRONT_SECOND
        }
        for ((index, frame) in frames.withIndex()) {
            job[8 + index] = frame.evOffset
            job[11 + index] = frame.exposureTimeNs.toInt()
            job[14 + index] = (frame.exposureTimeNs ushr 32).toInt()
            job[17 + index] = frame.sensitivity
        }
        job[20] = ProcessingMetadata.HDR_FRAME_COUNT
        job[21] = 0

        val roles = IntArray(frames.size) { frames[it].role }
        val digest = IntArray(ProcessingMetadata.HDR_DIGEST_INTS) { index ->
            digestSha256.substring(index * 8, index * 8 + 8).toLong(16).toInt()
        }
        val metadata = ProcessingMetadata(
            listOf(
                entry(ProcessingMetadata.KEY_FRAME_ROLES, roles),
                entry(ProcessingMetadata.KEY_HDR_JOB, job),
                entry(ProcessingMetadata.KEY_HDR_DIGEST, digest),
            )
        )
        val request = ProcessingRequest(
            inputFrameSetSpec(),
            outputFrameSpec(),
            metadata,
        )
        return if (ProcessingLimits.checkRequest(
                request,
                INPUT_BYTES,
                FRAME_BYTES,
            ) == ProcessingStatus.OK
        ) {
            request
        } else {
            null
        }
    }

    private fun entry(key: Int, values: IntArray): MetadataEntry =
        MetadataEntry(
            key,
            ProcessingMetadata.TYPE_INT_ARRAY,
            0,
            0f,
            values,
        )
}
