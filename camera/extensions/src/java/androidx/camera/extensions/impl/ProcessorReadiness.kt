/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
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

package androidx.camera.extensions.impl

import android.content.Context
import org.lineageos.opcamera.client.ProcessorConnection
import org.lineageos.opcamera.processor.IOpCameraProcessor

internal interface ReadinessProbe {
    interface Callback {
        fun onResult(apiVersion: Int, loaderStatus: Int)
        fun onFailure(reason: String)
    }

    fun probe(callback: Callback)
    fun close()
}

internal class ProcessorReadinessCoordinator(
    private val probeFactory: (Context) -> ReadinessProbe
) {
    enum class State {
        IDLE,
        PROBING,
        READY,
        FAILED
    }

    data class Snapshot(
        val generation: Long,
        val state: State,
        val apiVersion: Int?,
        val loaderStatus: Int?,
        val failure: String?
    )

    private val lock = Any()
    private var generation = 0L
    private var state = State.IDLE
    private var apiVersion: Int? = null
    private var loaderStatus: Int? = null
    private var failure: String? = null
    private var activeProbe: ReadinessProbe? = null

    fun start(context: Context?) {
        if (context == null || context.packageName != PROXY_PACKAGE) {
            return
        }
        val bindContext = context.applicationContext ?: context

        val probe: ReadinessProbe
        val startedGeneration: Long
        synchronized(lock) {
            if (state != State.IDLE) {
                return
            }
            generation += 1
            startedGeneration = generation
            state = State.PROBING
            apiVersion = null
            loaderStatus = null
            failure = null
            probe = try {
                probeFactory(bindContext)
            } catch (_: RuntimeException) {
                state = State.FAILED
                failure = "PROBE_ERROR"
                activeProbe = null
                return
            }
            activeProbe = probe
        }

        try {
            probe.probe(object : ReadinessProbe.Callback {
                override fun onResult(apiVersion: Int, loaderStatus: Int) {
                    complete(startedGeneration, probe, apiVersion, loaderStatus)
                }

                override fun onFailure(reason: String) {
                    fail(startedGeneration, probe, reason)
                }
            })
        } catch (_: RuntimeException) {
            fail(startedGeneration, probe, "PROBE_ERROR")
        }
    }

    fun stop() {
        val probe = synchronized(lock) {
            generation += 1
            state = State.IDLE
            apiVersion = null
            loaderStatus = null
            failure = null
            val current = activeProbe
            activeProbe = null
            current
        }
        if (probe != null) {
            closeQuietly(probe)
        }
    }

    fun snapshot(): Snapshot = synchronized(lock) {
        Snapshot(generation, state, apiVersion, loaderStatus, failure)
    }

    private fun complete(
        startedGeneration: Long,
        probe: ReadinessProbe,
        apiVersion: Int,
        loaderStatus: Int
    ) {
        synchronized(lock) {
            if (generation != startedGeneration ||
                activeProbe !== probe
            ) {
                return
            }
            activeProbe = null
            this.apiVersion = apiVersion
            this.loaderStatus = loaderStatus
            if (loaderStatus == IOpCameraProcessor.STATUS_READY) {
                state = State.READY
                failure = null
            } else {
                state = State.FAILED
                failure = "LOADER_STATUS_$loaderStatus"
            }
        }
        closeQuietly(probe)
    }

    private fun fail(
        startedGeneration: Long,
        probe: ReadinessProbe,
        reason: String
    ) {
        synchronized(lock) {
            if (generation != startedGeneration ||
                activeProbe !== probe
            ) {
                return
            }
            activeProbe = null
            state = State.FAILED
            apiVersion = null
            loaderStatus = null
            failure = reason
        }
        closeQuietly(probe)
    }

    private fun closeQuietly(probe: ReadinessProbe) {
        try {
            probe.close()
        } catch (_: RuntimeException) {
        }
    }

    companion object {
        const val PROXY_PACKAGE = "com.android.cameraextensions"
    }
}

object ProcessorReadiness {
    private val coordinator = ProcessorReadinessCoordinator { context ->
        AndroidReadinessProbe(context)
    }

    @JvmStatic
    fun start(context: Context?) {
        coordinator.start(context)
    }

    @JvmStatic
    fun stop() {
        coordinator.stop()
    }

    internal fun snapshot(): ProcessorReadinessCoordinator.Snapshot = coordinator.snapshot()
}

internal class AndroidReadinessProbe(
    context: Context
) : ReadinessProbe {
    private val connection = ProcessorConnection(
        context,
        context.mainExecutor
    )

    override fun probe(callback: ReadinessProbe.Callback) {
        connection.probe(object : ProcessorConnection.Callback {
            override fun onResult(apiVersion: Int, loaderStatus: Int) {
                callback.onResult(apiVersion, loaderStatus)
            }

            override fun onFailure(reason: String) {
                callback.onFailure(reason)
            }
        })
    }

    override fun close() {
        connection.close()
    }
}
