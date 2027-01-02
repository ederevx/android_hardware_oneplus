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

import android.os.IBinder
import android.os.RemoteException
import android.os.SharedMemory
import android.util.Log
import java.util.NoSuchElementException
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock
import org.lineageos.opcamera.processing.FrameBuffers
import org.lineageos.opcamera.processing.FrameProcessor
import org.lineageos.opcamera.processing.FrameSetSpec
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingRequest
import org.lineageos.opcamera.processing.ProcessingStatus

internal class ProcessingSession(
    private val backends: FrameBackendFactory,
    private val onClosed: () -> Unit
) : IBinder.DeathRecipient {
    private class Opened(
        val backend: FrameProcessor,
        val inputs: List<FrameBuffers>,
        val output: FrameBuffers,
        val metadata: ProcessingMetadata,
        val token: IBinder,
        val recipient: IBinder.DeathRecipient
    )

    private class Detached(
        val current: Opened?,
        val transitioned: Boolean
    )

    private val lock = ReentrantLock()
    private var opened: Opened? = null
    private var closed = false

    fun begin(
        inputSpec: FrameSpec,
        inputMemory: SharedMemory,
        outputSpec: FrameSpec,
        outputMemory: SharedMemory,
        clientToken: IBinder
    ): ProcessingStatus =
        beginRequest(
            ProcessingRequest(
                FrameSetSpec(listOf(inputSpec)),
                outputSpec,
                ProcessingMetadata.EMPTY
            ),
            inputMemory,
            outputMemory,
            clientToken
        )

    fun beginRequest(
        request: ProcessingRequest,
        inputMemory: SharedMemory,
        outputMemory: SharedMemory,
        clientToken: IBinder
    ): ProcessingStatus {
        var status = ProcessingStatus.INVALID_FRAME
        var cleanup: (() -> Unit)? = null

        lock.withLock {
            if (closed) {
                status = ProcessingStatus.NOT_OPEN
                cleanup = { closeHandles(inputMemory, outputMemory) }
                return@withLock
            }
            if (opened != null) {
                status = ProcessingStatus.ALREADY_OPEN
                cleanup = { closeHandles(inputMemory, outputMemory) }
                return@withLock
            }

            val inputRegionBytes = regionBytes(inputMemory)
            if (inputRegionBytes == null) {
                status = ProcessingStatus.INVALID_FRAME
                cleanup = { closeHandles(inputMemory, outputMemory) }
                return@withLock
            }
            val outputRegionBytes = regionBytes(outputMemory)
            if (outputRegionBytes == null) {
                status = ProcessingStatus.INVALID_FRAME
                cleanup = { closeHandles(inputMemory, outputMemory) }
                return@withLock
            }

            val requestStatus = ProcessingLimits.checkRequest(
                request,
                inputRegionBytes,
                outputRegionBytes
            )
            if (requestStatus != ProcessingStatus.OK) {
                status = requestStatus
                cleanup = { closeHandles(inputMemory, outputMemory) }
                return@withLock
            }

            val backend = try {
                backends.create(request)
            } catch (error: RuntimeException) {
                Log.w(TAG, "processor provider failed", error)
                status = ProcessingStatus.BACKEND_FAILURE
                cleanup = { closeHandles(inputMemory, outputMemory) }
                return@withLock
            }
            if (backend == null) {
                status = ProcessingStatus.BACKEND_UNAVAILABLE
                cleanup = { closeHandles(inputMemory, outputMemory) }
                return@withLock
            }

            val inputs = ArrayList<FrameBuffers>(request.inputs.frames.size)
            for (frame in request.inputs.frames) {
                val buffers = try {
                    FrameBuffers.map(frame, inputMemory)
                } catch (error: RuntimeException) {
                    Log.w(TAG, "input mapping failed", error)
                    status = ProcessingStatus.INVALID_FRAME
                    cleanup = {
                        try {
                            closeInputs(inputs)
                        } finally {
                            try {
                                outputMemory.close()
                            } finally {
                                backend.close()
                            }
                        }
                    }
                    return@withLock
                }
                inputs.add(buffers)
            }

            val output = try {
                FrameBuffers.map(request.output, outputMemory)
            } catch (error: RuntimeException) {
                Log.w(TAG, "output mapping failed", error)
                status = ProcessingStatus.INVALID_FRAME
                cleanup = {
                    try {
                        closeInputs(inputs)
                    } finally {
                        backend.close()
                    }
                }
                return@withLock
            }

            try {
                clientToken.linkToDeath(this, 0)
            } catch (_: RemoteException) {
                status = ProcessingStatus.NOT_OPEN
                cleanup = { closeResources(inputs, output, backend) }
                return@withLock
            } catch (error: RuntimeException) {
                Log.w(TAG, "token link failed", error)
                status = ProcessingStatus.NOT_OPEN
                cleanup = { closeResources(inputs, output, backend) }
                return@withLock
            }

            opened = Opened(
                backend,
                inputs.toList(),
                output,
                request.metadata,
                clientToken,
                this
            )
            status = ProcessingStatus.OK
        }

        cleanup?.invoke()
        return status
    }

    fun process(): ProcessingStatus = lock.withLock {
        val current = opened
        if (closed || current == null) {
            return@withLock ProcessingStatus.NOT_OPEN
        }
        try {
            current.backend.process(current.metadata, current.inputs, current.output)
        } catch (error: RuntimeException) {
            Log.w(TAG, "processor failure", error)
            ProcessingStatus.BACKEND_FAILURE
        }
    }

    fun close() {
        val detached = detach()
        if (!detached.transitioned) {
            return
        }
        val current = detached.current
        if (current == null) {
            onClosed()
            return
        }
        try {
            try {
                current.token.unlinkToDeath(current.recipient, 0)
            } catch (_: NoSuchElementException) {
            }
        } finally {
            recycle(current)
        }
    }

    override fun binderDied() {
        val detached = detach()
        if (!detached.transitioned) {
            return
        }
        val current = detached.current
        if (current == null) {
            onClosed()
        } else {
            recycle(current)
        }
    }

    private fun detach(): Detached = lock.withLock {
        val transitioned = !closed
        closed = true
        val current = opened
        opened = null
        Detached(current, transitioned)
    }

    private fun regionBytes(memory: SharedMemory): Int? {
        return try {
            memory.size
        } catch (error: RuntimeException) {
            Log.w(TAG, "shared memory unavailable", error)
            null
        }
    }

    private fun closeInputs(inputs: List<FrameBuffers>) {
        var failure: Throwable? = null
        for (input in inputs) {
            try {
                input.close()
            } catch (error: Throwable) {
                if (failure == null) {
                    failure = error
                } else {
                    failure.addSuppressed(error)
                }
            }
        }
        failure?.let { throw it }
    }

    private fun closeResources(
        inputs: List<FrameBuffers>,
        output: FrameBuffers,
        backend: FrameProcessor
    ) {
        try {
            try {
                closeInputs(inputs)
            } finally {
                output.close()
            }
        } finally {
            backend.close()
        }
    }

    private fun recycle(current: Opened) {
        try {
            closeResources(current.inputs, current.output, current.backend)
        } finally {
            onClosed()
        }
    }

    internal companion object {
        private const val TAG = "OpCameraProcessor"

        fun closeHandles(inputMemory: SharedMemory, outputMemory: SharedMemory) {
            try {
                inputMemory.close()
            } finally {
                outputMemory.close()
            }
        }
    }
}
