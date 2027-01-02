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

package org.lineageos.opcamera.processor

import org.lineageos.opcamera.processing.FrameFormat
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingMetadata

internal data class HdrJobSpec(
    val cameraId: Int,
    val facing: Int,
    val width: Int,
    val height: Int,
    val outMaxBytes: Int,
    val flags: Int,
    val sensor: ByteArray,
    val aeComp: IntArray,
    val exposureNs: LongArray,
    val sensitivity: IntArray,
    val digest: IntArray,
    val canonicalIndex: IntArray
) {
    val rotation: Int get() = (flags ushr 8) and 0xff

    fun toNativeJob(): IntArray {
        val values = IntArray(NATIVE_JOB_INTS)
        values[0] = cameraId
        values[1] = facing
        values[2] = width
        values[3] = height
        values[4] = outMaxBytes
        values[5] = flags
        for (index in 0 until 3) {
            values[6 + index] = aeComp[index]
            values[9 + index] = exposureNs[index].toInt()
            values[12 + index] = (exposureNs[index] ushr 32).toInt()
            values[15 + index] = sensitivity[index]
        }
        values[18] = ProcessingMetadata.HDR_FRAME_COUNT
        values[19] = sensorWord(0)
        values[20] = sensorWord(4)
        for (index in digest.indices) {
            values[21 + index] = digest[index]
        }
        return values
    }

    fun matches(other: HdrJobSpec): Boolean =
        cameraId == other.cameraId &&
            facing == other.facing &&
            width == other.width &&
            height == other.height &&
            outMaxBytes == other.outMaxBytes &&
            flags == other.flags &&
            sensor.contentEquals(other.sensor) &&
            aeComp.contentEquals(other.aeComp) &&
            exposureNs.contentEquals(other.exposureNs) &&
            sensitivity.contentEquals(other.sensitivity) &&
            digest.contentEquals(other.digest) &&
            canonicalIndex.contentEquals(other.canonicalIndex)

    private fun sensorWord(offset: Int): Int =
        ((sensor[offset].toInt() and 0xff) shl 24) or
            ((sensor[offset + 1].toInt() and 0xff) shl 16) or
            ((sensor[offset + 2].toInt() and 0xff) shl 8) or
            (sensor[offset + 3].toInt() and 0xff)

    companion object {
        const val NATIVE_JOB_INTS = 29
        const val ROLE_SLOTS = 3
    }
}

internal object HdrJobMetadata {
    const val FEATURE = "hdr"
    const val FORMAT = "YUV_420_888"

    fun isHdr(metadata: ProcessingMetadata): Boolean =
        metadata.entries.any {
            it.key == ProcessingMetadata.KEY_HDR_JOB ||
                it.key == ProcessingMetadata.KEY_HDR_DIGEST
        }

    fun parse(
        metadata: ProcessingMetadata,
        inputs: List<FrameSpec>,
        output: FrameSpec
    ): HdrJobSpec? {
        if (!isHdr(metadata) || inputs.size != ProcessingMetadata.HDR_FRAME_COUNT) {
            return null
        }
        if (!validFrame(output) || inputs.any { !validFrame(it) }) {
            return null
        }
        val entries = metadata.entries
        val jobEntry = entries.firstOrNull {
            it.key == ProcessingMetadata.KEY_HDR_JOB
        } ?: return null
        val digestEntry = entries.firstOrNull {
            it.key == ProcessingMetadata.KEY_HDR_DIGEST
        } ?: return null
        val rolesEntry = entries.firstOrNull {
            it.key == ProcessingMetadata.KEY_FRAME_ROLES
        } ?: return null
        val values = jobEntry.ints
        val digest = digestEntry.ints
        val roles = rolesEntry.ints
        if (values.size != ProcessingMetadata.HDR_JOB_INTS ||
            digest.size != ProcessingMetadata.HDR_DIGEST_INTS ||
            roles.size != ProcessingMetadata.HDR_FRAME_COUNT
        ) {
            return null
        }
        val cameraId = values[0]
        val facing = values[1]
        if (cameraId != 0 && cameraId != 1) {
            return null
        }
        if (facing != cameraId) {
            return null
        }
        if (values[2] != ProcessingLimits.HDR_WIDTH ||
            values[3] != ProcessingLimits.HDR_HEIGHT ||
            values[4] != ProcessingLimits.HDR_FRAME_BYTES
        ) {
            return null
        }
        val flags = values[5]
        if ((flags and 0xffff00f8.toInt()) != 0) {
            return null
        }
        if (((flags ushr 8) and 0xff) > 359) {
            return null
        }
        val sensor = ByteArray(8)
        putSensorWord(sensor, 0, values[6])
        putSensorWord(sensor, 4, values[7])
        val expectedSensor = if (cameraId == 0) {
            byteArrayOf('i'.code.toByte(), 'm'.code.toByte(),
                'x'.code.toByte(), '3'.code.toByte(), '9'.code.toByte(),
                '8'.code.toByte(), 0, 0)
        } else {
            byteArrayOf('i'.code.toByte(), 'm'.code.toByte(),
                'x'.code.toByte(), '3'.code.toByte(), '7'.code.toByte(),
                '1'.code.toByte(), 0, 0)
        }
        if (!sensor.contentEquals(expectedSensor)) {
            return null
        }
        val aeComp = IntArray(3) { values[8 + it] }
        val exposureNs = LongArray(3) {
            val low = values[11 + it].toLong() and 0xffffffffL
            val high = values[14 + it].toLong() and 0xffffffffL
            (high shl 32) or low
        }
        val sensitivity = IntArray(3) { values[17 + it] }
        if (aeComp.any { it !in -12..12 } ||
            exposureNs.any {
                it <= 0L || it > ProcessingLimits.HDR_MAX_EXPOSURE_NS
            } ||
            sensitivity.any { it <= 0 || it > 100_000_000 }
        ) {
            return null
        }
        if (values[20] != ProcessingMetadata.HDR_FRAME_COUNT ||
            values[21] != 0
        ) {
            return null
        }
        if (roles.toSet() != setOf(
                ProcessingMetadata.ROLE_DARK,
                ProcessingMetadata.ROLE_LIGHT,
                ProcessingMetadata.ROLE_REFERENCE
            )
        ) {
            return null
        }
        val indexByRole = IntArray(4) { -1 }
        for (index in roles.indices) {
            indexByRole[roles[index]] = index
        }
        val dark = indexByRole[ProcessingMetadata.ROLE_DARK]
        val reference = indexByRole[ProcessingMetadata.ROLE_REFERENCE]
        val light = indexByRole[ProcessingMetadata.ROLE_LIGHT]
        if (dark < 0 || reference < 0 || light < 0) {
            return null
        }
        val canonical = intArrayOf(dark, reference, light)
        val canonicalAe = IntArray(3) { aeComp[canonical[it]] }
        val canonicalExposure = LongArray(3) { exposureNs[canonical[it]] }
        val canonicalSensitivity = IntArray(3) { sensitivity[canonical[it]] }
        return HdrJobSpec(
            cameraId = cameraId,
            facing = facing,
            width = values[2],
            height = values[3],
            outMaxBytes = values[4],
            flags = flags,
            sensor = sensor,
            aeComp = canonicalAe,
            exposureNs = canonicalExposure,
            sensitivity = canonicalSensitivity,
            digest = digest.copyOf(),
            canonicalIndex = canonical
        )
    }

    private fun validFrame(spec: FrameSpec): Boolean =
        spec.width == ProcessingLimits.HDR_WIDTH &&
            spec.height == ProcessingLimits.HDR_HEIGHT &&
            spec.formatCode == FrameFormat.YUV420_PLANAR.code

    private fun putSensorWord(sensor: ByteArray, offset: Int, value: Int) {
        sensor[offset] = (value ushr 24).toByte()
        sensor[offset + 1] = (value ushr 16).toByte()
        sensor[offset + 2] = (value ushr 8).toByte()
        sensor[offset + 3] = value.toByte()
    }
}
