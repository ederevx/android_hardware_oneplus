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
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingStatus

internal class ProcessingSession(
    private val backends: FrameProcessorProvider,
    private val onClosed: () -> Unit
) : IBinder.DeathRecipient {
    private class Opened(
        val backend: FrameProcessor,
        val input: FrameBuffers,
        val output: FrameBuffers,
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

            val inputStatus = checkMemory(inputSpec, inputMemory)
            if (inputStatus != ProcessingStatus.OK) {
                status = inputStatus
                cleanup = { closeHandles(inputMemory, outputMemory) }
                return@withLock
            }

            val outputStatus = checkMemory(outputSpec, outputMemory)
            if (outputStatus != ProcessingStatus.OK) {
                status = outputStatus
                cleanup = { closeHandles(inputMemory, outputMemory) }
                return@withLock
            }

            val backend = try {
                backends.create()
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

            val input = try {
                FrameBuffers.map(inputSpec, inputMemory)
            } catch (error: RuntimeException) {
                Log.w(TAG, "input mapping failed", error)
                status = ProcessingStatus.INVALID_FRAME
                cleanup = {
                    try {
                        outputMemory.close()
                    } finally {
                        backend.close()
                    }
                }
                return@withLock
            }

            val output = try {
                FrameBuffers.map(outputSpec, outputMemory)
            } catch (error: RuntimeException) {
                Log.w(TAG, "output mapping failed", error)
                status = ProcessingStatus.INVALID_FRAME
                cleanup = {
                    try {
                        input.close()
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
                cleanup = { closeResources(input, output, backend) }
                return@withLock
            } catch (error: RuntimeException) {
                Log.w(TAG, "token link failed", error)
                status = ProcessingStatus.NOT_OPEN
                cleanup = { closeResources(input, output, backend) }
                return@withLock
            }

            opened = Opened(backend, input, output, clientToken, this)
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
            current.backend.process(current.input, current.output)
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

    private fun checkMemory(
        spec: FrameSpec,
        memory: SharedMemory
    ): ProcessingStatus {
        val regionBytes = try {
            memory.size
        } catch (error: RuntimeException) {
            Log.w(TAG, "shared memory unavailable", error)
            return ProcessingStatus.INVALID_FRAME
        }
        return ProcessingLimits.check(spec, regionBytes)
    }

    private fun closeResources(
        input: FrameBuffers,
        output: FrameBuffers,
        backend: FrameProcessor
    ) {
        try {
            try {
                input.close()
            } finally {
                output.close()
            }
        } finally {
            backend.close()
        }
    }

    private fun recycle(current: Opened) {
        try {
            closeResources(current.input, current.output, current.backend)
        } finally {
            onClosed()
        }
    }

    internal companion object {
        private const val TAG = "OpCameraProcessor"

        fun closeHandles(input: SharedMemory, output: SharedMemory) {
            try {
                input.close()
            } finally {
                output.close()
            }
        }
    }
}
