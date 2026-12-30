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

import java.nio.ByteBuffer
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock
import org.lineageos.opcamera.processing.FrameBuffers
import org.lineageos.opcamera.processing.FrameProcessor
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingStatus

/**
 * Forwards frame geometry and plane buffers to a native engine through
 * [NativeFrameBridge]. Metadata is not forwarded.
 */
internal class NativeFrameProcessor private constructor(
    private val bridge: NativeFrameBridge,
    private var handle: Long
) : FrameProcessor {
    private val lock = ReentrantLock()

    override fun process(
        metadata: ProcessingMetadata,
        inputs: List<FrameBuffers>,
        output: FrameBuffers
    ): ProcessingStatus = lock.withLock {
        if (handle == 0L) {
            return@withLock ProcessingStatus.NOT_OPEN
        }
        if (inputs.isEmpty()) {
            return@withLock ProcessingStatus.INVALID_FRAME
        }
        if (inputs.size > ProcessingLimits.MAX_INPUT_FRAMES) {
            return@withLock ProcessingStatus.LIMIT_EXCEEDED
        }
        val frames = inputs + output
        if (frames.any { it.spec.planes.size != PLANES }) {
            return@withLock ProcessingStatus.INVALID_FRAME
        }
        statusOf(bridge.process(handle, geometry(frames, inputs.size), planes(frames)))
    }

    override fun close() = lock.withLock {
        val current = handle
        handle = 0L
        if (current != 0L) {
            bridge.close(current)
        }
    }

    private fun geometry(frames: List<FrameBuffers>, inputCount: Int): IntArray {
        val values = IntArray(1 + frames.size * FRAME_FIELDS)
        values[0] = inputCount
        var index = 1
        for (frame in frames) {
            val spec = frame.spec
            values[index++] = spec.width
            values[index++] = spec.height
            values[index++] = spec.formatCode
            for (plane in spec.planes) {
                values[index++] = plane.stride
                values[index++] = plane.length
            }
        }
        return values
    }

    private fun planes(frames: List<FrameBuffers>): Array<ByteBuffer> =
        Array(frames.size * PLANES) { frames[it / PLANES].plane(it % PLANES) }

    private fun statusOf(code: Int): ProcessingStatus = when (code) {
        NATIVE_OK -> ProcessingStatus.OK
        NATIVE_INVALID -> ProcessingStatus.INVALID_FRAME
        NATIVE_UNAVAILABLE -> ProcessingStatus.BACKEND_UNAVAILABLE
        else -> ProcessingStatus.BACKEND_FAILURE
    }

    internal companion object {
        const val NATIVE_OK = 0
        const val NATIVE_INVALID = 1
        const val NATIVE_UNAVAILABLE = 2
        private const val PLANES = 3
        private const val FRAME_FIELDS = 3 + 2 * PLANES

        fun open(bridge: NativeFrameBridge): NativeFrameProcessor? {
            val handle = try {
                bridge.open()
            } catch (_: LinkageError) {
                0L
            }
            return if (handle == 0L) null else NativeFrameProcessor(bridge, handle)
        }
    }
}
