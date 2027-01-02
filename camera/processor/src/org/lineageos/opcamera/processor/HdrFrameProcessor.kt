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

import android.content.Context
import android.util.Log
import java.nio.ByteBuffer
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock
import org.lineageos.opcamera.processing.FrameBuffers
import org.lineageos.opcamera.processing.FrameProcessor
import org.lineageos.opcamera.processing.PlaneProbe
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingRequest
import org.lineageos.opcamera.processing.ProcessingStatus

internal class HdrFrameProcessor private constructor(
    private val transport: HdrFrameTransport,
    private var handle: Long,
    private val job: HdrJobSpec,
    private val context: Context?,
    private var packed: Array<ByteBuffer>?,
    private var nativeOutput: ByteBuffer?
) : FrameProcessor {
    private val lock = ReentrantLock()

    override fun process(
        metadata: ProcessingMetadata,
        inputs: List<FrameBuffers>,
        output: FrameBuffers
    ): ProcessingStatus = lock.withLock {
        val packedBuffers = packed
        val nativeOutputBuffer = nativeOutput
        if (handle == 0L || packedBuffers == null || nativeOutputBuffer == null) {
            return@withLock ProcessingStatus.NOT_OPEN
        }
        val parsed = HdrJobMetadata.parse(
            metadata,
            inputs.map { it.spec },
            output.spec
        ) ?: return@withLock ProcessingStatus.METADATA_INVALID
        if (!job.matches(parsed)) {
            return@withLock ProcessingStatus.METADATA_INVALID
        }
        if (!HdrJobGate.tryAcquire()) {
            return@withLock ProcessingStatus.BUSY
        }
        val watchdog = HdrJobGate.startWatchdog()
        if (watchdog == null) {
            HdrJobGate.release()
            return@withLock ProcessingStatus.BACKEND_FAILURE
        }
        if (!HdrQuarantine.beginJob(context)) {
            HdrJobGate.stopWatchdog(watchdog)
            HdrJobGate.release()
            return@withLock ProcessingStatus.BACKEND_FAILURE
        }
        try {
            val yBytes = job.width * job.height
            val uvBytes = yBytes / 2
            val chromaPlaneBytes = yBytes / 4
            for (slot in 0 until ProcessingMetadata.HDR_FRAME_COUNT) {
                val source = inputs[job.canonicalIndex[slot]]
                HdrFrameCodec.repack(
                    source,
                    job.width,
                    job.height,
                    packedBuffers[slot]
                )
            }
            if (!checkPacked(packedBuffers, yBytes, uvBytes)) {
                return@withLock ProcessingStatus.INVALID_FRAME
            }
            val code = transport.process(
                handle,
                job.toNativeJob(),
                packedBuffers,
                nativeOutputBuffer
            )
            if (code != RESULT_OK) {
                return@withLock statusOf(code)
            }
            val rawY = PlaneProbe.sample(nativeOutputBuffer, 0, yBytes)
            val rawUv = PlaneProbe.sample(nativeOutputBuffer, yBytes, uvBytes)
            if (!PlaneProbe.hasEvidence(rawY)) {
                Log.w(
                    TAG,
                    "native Y invalid sampled=[${rawY.describe()}] " +
                        "uv=[${rawUv.describe()}] exactY=[" +
                        PlaneProbe.exact(nativeOutputBuffer, 0, yBytes)
                            .describe() + "]"
                )
                return@withLock ProcessingStatus.OUTPUT_INVALID
            }
            HdrFrameCodec.unpack(
                nativeOutputBuffer,
                output,
                job.width,
                job.height
            )
            val finalY = PlaneProbe.sample(output.plane(0), 0, yBytes)
            val finalU = PlaneProbe.sample(output.plane(1), 0, chromaPlaneBytes)
            val finalV = PlaneProbe.sample(output.plane(2), 0, chromaPlaneBytes)
            Log.i(
                TAG,
                "hdr raw y=[${rawY.describe()}] uv=[${rawUv.describe()}] " +
                    "final y=[${finalY.describe()}] u=[${finalU.describe()}] " +
                    "v=[${finalV.describe()}]"
            )
            if (!PlaneProbe.hasEvidence(finalY)) {
                Log.w(
                    TAG,
                    "final Y invalid y=[${finalY.describe()}] exactY=[" +
                        PlaneProbe.exact(output.plane(0), 0, yBytes)
                            .describe() + "]"
                )
                return@withLock ProcessingStatus.OUTPUT_INVALID
            }
            ProcessingStatus.OK
        } catch (_: RuntimeException) {
            ProcessingStatus.BACKEND_FAILURE
        } catch (_: OutOfMemoryError) {
            ProcessingStatus.BACKEND_FAILURE
        } finally {
            HdrJobGate.stopWatchdog(watchdog)
            HdrQuarantine.finishJob(context)
            HdrJobGate.release()
        }
    }

    override fun close() = lock.withLock {
        val current = handle
        handle = 0L
        packed = null
        nativeOutput = null
        if (current != 0L) {
            transport.close(current)
        }
    }

    private fun checkPacked(
        packed: Array<ByteBuffer>,
        yBytes: Int,
        uvBytes: Int
    ): Boolean {
        var ok = true
        for (slot in packed.indices) {
            val y = PlaneProbe.sample(packed[slot], 0, yBytes)
            val uv = PlaneProbe.sample(packed[slot], yBytes, uvBytes)
            Log.i(
                TAG,
                "packed[$slot] y=[${y.describe()}] uv=[${uv.describe()}]"
            )
            if (!PlaneProbe.hasEvidence(y)) {
                Log.w(
                    TAG,
                    "packed[$slot] Y invalid exactY=[" +
                        PlaneProbe.exact(packed[slot], 0, yBytes)
                            .describe() + "]"
                )
                ok = false
            }
        }
        return ok
    }

    private fun statusOf(code: Int): ProcessingStatus = when (code) {
        RESULT_OK -> ProcessingStatus.OK
        RESULT_INVALID -> ProcessingStatus.INVALID_FRAME
        RESULT_UNQUALIFIED -> ProcessingStatus.UNQUALIFIED
        RESULT_DIGEST_MISMATCH -> ProcessingStatus.UNQUALIFIED
        RESULT_CALIBRATION -> ProcessingStatus.BACKEND_UNAVAILABLE
        RESULT_BUSY -> ProcessingStatus.BUSY
        RESULT_DEADLINE -> ProcessingStatus.DEADLINE_EXCEEDED
        RESULT_WRONG_DOMAIN -> ProcessingStatus.BACKEND_UNAVAILABLE
        RESULT_OUTPUT_INVALID -> ProcessingStatus.OUTPUT_INVALID
        else -> ProcessingStatus.BACKEND_FAILURE
    }

    internal companion object {
        private const val TAG = "OpCameraHdrProc"
        const val RESULT_OK = 0
        const val RESULT_INVALID = 1
        const val RESULT_UNQUALIFIED = 2
        const val RESULT_DIGEST_MISMATCH = 3
        const val RESULT_CALIBRATION = 4
        const val RESULT_BUSY = 5
        const val RESULT_FAILURE = 6
        const val RESULT_OUTPUT_INVALID = 7
        const val RESULT_DEADLINE = 8
        const val RESULT_WRONG_DOMAIN = 9

        fun open(
            transport: HdrFrameTransport,
            request: ProcessingRequest,
            context: Context?
        ): HdrFrameProcessor? {
            val job = HdrJobMetadata.parse(
                request.metadata,
                request.inputs.frames,
                request.output
            ) ?: return null
            val handle = try {
                transport.open()
            } catch (_: LinkageError) {
                0L
            } catch (_: RuntimeException) {
                0L
            }
            if (handle == 0L) {
                return null
            }
            val frameBytes = HdrFrameCodec.frameBytes(job.width, job.height)
            val packed = try {
                Array(ProcessingMetadata.HDR_FRAME_COUNT) {
                    ByteBuffer.allocateDirect(frameBytes)
                }
            } catch (_: OutOfMemoryError) {
                null
            }
            val nativeOutput = try {
                if (packed == null) null else ByteBuffer.allocateDirect(frameBytes)
            } catch (_: OutOfMemoryError) {
                null
            }
            if (packed == null || nativeOutput == null) {
                transport.close(handle)
                return null
            }
            return HdrFrameProcessor(
                transport,
                handle,
                job,
                context,
                packed,
                nativeOutput
            )
        }
    }
}
