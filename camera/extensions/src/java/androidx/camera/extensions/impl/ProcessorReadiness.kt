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
import android.util.Log
import java.util.concurrent.CompletableFuture
import java.util.concurrent.TimeUnit
import org.lineageos.opcamera.client.ProcessorConnection
import org.lineageos.opcamera.processor.IOpCameraProcessor

private const val TAG = "OpCameraExtensions"

internal interface ReadinessProbe {
    interface Callback {
        fun onResult(apiVersion: Int, loaderStatus: Int)
        fun onFailure(reason: String)
    }

    fun probe(callback: Callback)
    fun close()
}

internal class ProcessorReadinessCoordinator(
    private val probeFactory: (Context) -> ReadinessProbe?
) {
    enum class State {
        IDLE,
        PROBING,
        READY,
        FAILED
    }

    enum class Outcome {
        READY,
        FAILED,
        CANCELLED,
        SKIPPED,
        DEADLINE
    }

    data class Attempt(
        val generation: Long,
        val completion: CompletableFuture<Outcome>
    )

    data class Snapshot(
        val generation: Long,
        val state: State,
        val apiVersion: Int?,
        val loaderStatus: Int?,
        val failure: String?,
        val selfCheck: String?
    )

    private val lock = Any()
    private var generation = 0L
    private var state = State.IDLE
    private var apiVersion: Int? = null
    private var loaderStatus: Int? = null
    private var failure: String? = null
    private var selfCheck: String? = null
    private var activeProbe: ReadinessProbe? = null
    private var activeAttempt: Attempt? = null

    fun start(context: Context?): Attempt {
        val bindContext = context
            ?.takeIf { it.packageName == PROXY_PACKAGE }
            ?.let { it.applicationContext ?: it }
            ?: return synchronized(lock) {
                Attempt(
                    generation,
                    CompletableFuture.completedFuture(Outcome.SKIPPED)
                )
            }

        var attempt: Attempt? = null
        var probe: ReadinessProbe? = null
        synchronized(lock) {
            activeAttempt?.let { return it }
            check(state == State.IDLE)
            generation += 1
            attempt = Attempt(generation, CompletableFuture())
            activeAttempt = attempt
            state = State.PROBING
            apiVersion = null
            loaderStatus = null
            failure = null
            selfCheck = null
            probe = try {
                probeFactory(bindContext)
            } catch (_: RuntimeException) {
                null
            }
            if (probe == null) {
                state = State.FAILED
                failure = "PROBE_ERROR"
                activeProbe = null
            } else {
                activeProbe = probe
            }
        }

        val startedAttempt = checkNotNull(attempt)
        if (probe == null) {
            startedAttempt.completion.complete(Outcome.FAILED)
            return startedAttempt
        }

        val startedProbe = checkNotNull(probe)
        try {
            startedProbe.probe(object : ReadinessProbe.Callback {
                override fun onResult(apiVersion: Int, loaderStatus: Int) {
                    complete(startedAttempt.generation, startedProbe, apiVersion, loaderStatus)
                }

                override fun onFailure(reason: String) {
                    fail(startedAttempt.generation, startedProbe, reason)
                }
            })
        } catch (_: RuntimeException) {
            fail(startedAttempt.generation, startedProbe, "PROBE_ERROR")
        }
        return startedAttempt
    }

    fun stop() {
        var attempt: Attempt? = null
        var probe: ReadinessProbe? = null
        var stoppedGeneration = 0L
        synchronized(lock) {
            attempt = activeAttempt
            probe = activeProbe
            generation += 1
            stoppedGeneration = generation
            activeAttempt = null
            activeProbe = null
            state = State.IDLE
            apiVersion = null
            loaderStatus = null
            failure = null
            selfCheck = null
        }
        if (probe != null) {
            closeQuietly(probe)
        }
        attempt?.completion?.complete(Outcome.CANCELLED)
        Log.i(
            TAG,
            "ready-stop generation=$stoppedGeneration activeProbe=${probe != null}"
        )
    }

    fun snapshot(): Snapshot = synchronized(lock) {
        Snapshot(generation, state, apiVersion, loaderStatus, failure, selfCheck)
    }

    fun recordSelfCheck(generation: Long, result: String) {
        synchronized(lock) {
            if (this.generation != generation) {
                return
            }
            selfCheck = result
        }
    }

    internal fun observeInitialization(
        attempt: Attempt,
        waitMillis: Long
    ): CompletableFuture<Outcome> =
        attempt.completion.thenApply { it }.completeOnTimeout(
            Outcome.DEADLINE,
            waitMillis,
            TimeUnit.MILLISECONDS
        )

    private fun complete(
        startedGeneration: Long,
        probe: ReadinessProbe,
        apiVersion: Int,
        loaderStatus: Int
    ) {
        var attempt: Attempt? = null
        var outcome: Outcome? = null
        synchronized(lock) {
            if (generation != startedGeneration ||
                activeProbe !== probe
            ) {
                return
            }
            val currentAttempt = activeAttempt
            if (currentAttempt == null || currentAttempt.generation != startedGeneration) {
                return
            }
            activeProbe = null
            this.apiVersion = apiVersion
            this.loaderStatus = loaderStatus
            if (loaderStatus == IOpCameraProcessor.STATUS_READY) {
                state = State.READY
                failure = null
                outcome = Outcome.READY
            } else {
                state = State.FAILED
                failure = "LOADER_STATUS_$loaderStatus"
                outcome = Outcome.FAILED
            }
            attempt = currentAttempt
        }
        closeQuietly(probe)
        val completedAttempt = checkNotNull(attempt)
        val finalOutcome = checkNotNull(outcome)
        Log.i(
            TAG,
            "ready-result generation=${completedAttempt.generation}" +
                " apiVersion=$apiVersion loaderStatus=$loaderStatus outcome=$finalOutcome"
        )
        completedAttempt.completion.complete(finalOutcome)
    }

    private fun fail(
        startedGeneration: Long,
        probe: ReadinessProbe,
        reason: String
    ) {
        var attempt: Attempt? = null
        synchronized(lock) {
            if (generation != startedGeneration ||
                activeProbe !== probe
            ) {
                return
            }
            val currentAttempt = activeAttempt
            if (currentAttempt == null || currentAttempt.generation != startedGeneration) {
                return
            }
            activeProbe = null
            state = State.FAILED
            apiVersion = null
            loaderStatus = null
            failure = reason
            attempt = currentAttempt
        }
        closeQuietly(probe)
        val failedAttempt = checkNotNull(attempt)
        Log.i(TAG, "ready-failure generation=${failedAttempt.generation} reason=$reason")
        failedAttempt.completion.complete(Outcome.FAILED)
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
    // Bounded wait below the framework's 1000 ms extension initialization timeout.
    private const val INIT_WAIT_MILLIS = 500L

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

    @JvmStatic
    fun startForInitialization(context: Context?, completion: Runnable) {
        val attempt = coordinator.start(context)
        Log.i(TAG, "ready-start generation=${attempt.generation}")
        coordinator.observeInitialization(attempt, INIT_WAIT_MILLIS)
            .whenComplete { outcome, exception ->
                Log.i(
                    TAG,
                    "ready-init-release generation=${attempt.generation}" +
                        " outcome=$outcome exception=$exception"
                )
                val bindContext = context?.let { it.applicationContext ?: it }
                if (outcome == ProcessorReadinessCoordinator.Outcome.READY &&
                    bindContext != null
                ) {
                    ProcessingSelfCheck.run(bindContext) { result ->
                        coordinator.recordSelfCheck(attempt.generation, result)
                    }
                }
                completion.run()
            }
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
