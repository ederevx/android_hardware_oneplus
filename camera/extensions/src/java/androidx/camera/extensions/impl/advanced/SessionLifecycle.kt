/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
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

package androidx.camera.extensions.impl.advanced

import android.annotation.SuppressLint
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CaptureFailure
import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.CaptureResult
import android.hardware.camera2.TotalCaptureResult
import android.util.Log
import android.util.Pair
import android.view.Surface
import java.util.ArrayDeque
import java.util.IdentityHashMap
import java.util.LinkedHashMap
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock

@SuppressLint("UnknownNullness")
internal class SessionLifecycle(private val logTag: String) {
    internal enum class State {
        IDLE,
        CONFIGURED,
        STARTED,
        ENDED,
        DEINIT
    }

    internal enum class SequenceKind {
        REPEATING,
        STILL_CAPTURE,
        POSTVIEW_CAPTURE
    }

    internal enum class BindOutcome {
        BOUND,
        REJECTED,
        ALREADY_TERMINAL
    }

    internal class SequenceEntry(
        val internalId: Int,
        val kind: SequenceKind,
        val request: OnePlusRequest,
        val callback: SessionProcessorImpl.CaptureCallback?
    ) {
        var frameworkSequenceId: Int? = null
        var startedEmitted: Boolean = false
        var processStartedEmitted: Boolean = false
        var completedEmitted: Boolean = false
        var failedEmitted: Boolean = false
        var abortedEmitted: Boolean = false
        var terminal: Boolean = false
        var startedTimestamp: Long? = null
        var progressedCount: Int = 0
    }

    private sealed class TerminalEvent {
        class Completed(val frameNumber: Long) : TerminalEvent()
        object Aborted : TerminalEvent()
    }

    private data class BindResult(
        val outcome: BindOutcome,
        val pending: List<TerminalEvent>
    )

    private data class ConfiguredOutput(
        val role: OnePlusOutputRole,
        val surface: Surface
    )

    private class CallbackDispatcher(private val logTag: String) {
        private val queue = ArrayDeque<() -> Unit>()
        private val queueLock = Any()
        private var draining = false

        fun enqueue(action: () -> Unit) {
            synchronized(queueLock) {
                queue.addLast(action)
            }
        }

        fun drain() {
            synchronized(queueLock) {
                if (draining) {
                    return
                }
                draining = true
            }
            while (true) {
                val action = synchronized(queueLock) {
                    if (queue.isEmpty()) {
                        draining = false
                        return
                    }
                    queue.removeFirst()
                }
                try {
                    action()
                } catch (t: Throwable) {
                    Log.w(logTag, "callback failure", t)
                }
            }
        }
    }

    private val lock = ReentrantLock()
    private val dispatcher = CallbackDispatcher(logTag)
    private val entries = LinkedHashMap<Int, SequenceEntry>()
    private val entriesByRequest =
        IdentityHashMap<RequestProcessorImpl.Request, SequenceEntry>()
    private val entriesByFrameworkId = LinkedHashMap<Int, SequenceEntry>()
    private val orphanTerminalEvents = LinkedHashMap<Int, ArrayDeque<TerminalEvent>>()
    private var state = State.IDLE
    private var sessionConfig: OnePlusSessionConfig? = null
    private var sessionParametersBase: Map<CaptureRequest.Key<*>, Any?> = emptyMap()
    private var parameterOverlay = LinkedHashMap<CaptureRequest.Key<*>, Any?>()
    private var repeatingEntry: SequenceEntry? = null
    private var repeatingActive = false
    private var stillCaptureEntry: SequenceEntry? = null
    private var requestProcessor: RequestProcessorImpl? = null
    private var nextSequenceId = 1

    internal val stateSnapshot: State
        get() = lock.withLock { state }

    private val frameworkCallback = object : RequestProcessorImpl.Callback {
        override fun onCaptureStarted(
            request: RequestProcessorImpl.Request?,
            frameNumber: Long,
            timestamp: Long
        ) {
            handleCaptureStarted(request, frameNumber, timestamp)
        }

        override fun onCaptureProgressed(
            request: RequestProcessorImpl.Request?,
            partialResult: CaptureResult?
        ) {
            handleCaptureProgressed(request, partialResult)
        }

        override fun onCaptureCompleted(
            request: RequestProcessorImpl.Request?,
            totalCaptureResult: TotalCaptureResult?
        ) {
            handleCaptureCompleted(request, totalCaptureResult)
        }

        override fun onCaptureFailed(
            request: RequestProcessorImpl.Request?,
            captureFailure: CaptureFailure?
        ) {
            handleCaptureFailed(request, captureFailure)
        }

        override fun onCaptureBufferLost(
            request: RequestProcessorImpl.Request?,
            frameNumber: Long,
            outputStreamId: Int
        ) {
            handleCaptureBufferLost(request, frameNumber, outputStreamId)
        }

        override fun onCaptureSequenceCompleted(sequenceId: Int, frameNumber: Long) {
            handleCaptureSequenceCompleted(sequenceId, frameNumber)
        }

        override fun onCaptureSequenceAborted(sequenceId: Int) {
            handleCaptureSequenceAborted(sequenceId)
        }
    }

    internal fun initSession(
        cameraId: String?,
        surfaceConfigs: OutputSurfaceConfigurationImpl?,
        sessionParameters: Map<CaptureRequest.Key<*>, Any?>?
    ): OnePlusSessionConfig {
        val outputs = ArrayList<ConfiguredOutput>(4)
        addOutput(outputs, OnePlusOutputRole.PREVIEW, surfaceConfigs?.getPreviewOutputSurface())
        addOutput(
            outputs,
            OnePlusOutputRole.IMAGE_CAPTURE,
            surfaceConfigs?.getImageCaptureOutputSurface()
        )
        addOutput(
            outputs,
            OnePlusOutputRole.IMAGE_ANALYSIS,
            surfaceConfigs?.getImageAnalysisOutputSurface()
        )
        addOutput(outputs, OnePlusOutputRole.POSTVIEW, surfaceConfigs?.getPostviewOutputSurface())
        return configureSession(cameraId, outputs, sessionParameters ?: emptyMap())
    }

    internal fun initSession(
        cameraId: String?,
        preview: OutputSurfaceImpl?,
        capture: OutputSurfaceImpl?,
        analysis: OutputSurfaceImpl?
    ): OnePlusSessionConfig {
        val outputs = ArrayList<ConfiguredOutput>(3)
        addOutput(outputs, OnePlusOutputRole.PREVIEW, preview)
        addOutput(outputs, OnePlusOutputRole.IMAGE_CAPTURE, capture)
        addOutput(outputs, OnePlusOutputRole.IMAGE_ANALYSIS, analysis)
        return configureSession(cameraId, outputs, emptyMap())
    }

    private fun addOutput(
        outputs: MutableList<ConfiguredOutput>,
        role: OnePlusOutputRole,
        output: OutputSurfaceImpl?
    ) {
        if (output == null) {
            return
        }
        val surface = output.getSurface() ?: return
        outputs.add(ConfiguredOutput(role, surface))
    }

    private fun configureSession(
        cameraId: String?,
        inputs: List<ConfiguredOutput>,
        sessionParameters: Map<CaptureRequest.Key<*>, Any?>
    ): OnePlusSessionConfig {
        val config = lock.withLock {
            if (state == State.STARTED) {
                throw IllegalStateException("Cannot configure session while started")
            }
            clearEntriesLocked()
            val outputs = ArrayList<OnePlusOutputConfig>(inputs.size)
            for (input in inputs) {
                outputs.add(OnePlusOutputConfig(input.role, input.surface))
            }
            if (outputs.isEmpty()) {
                throw IllegalArgumentException("At least one output surface is required")
            }
            val newConfig = OnePlusSessionConfig(
                outputs,
                CameraDevice.TEMPLATE_PREVIEW,
                sessionParameters
            )
            sessionConfig = newConfig
            sessionParametersBase = newConfig.baseParameters()
            parameterOverlay = LinkedHashMap()
            state = State.CONFIGURED
            newConfig
        }
        Log.i(
            logTag,
            "configureSession cameraId=$cameraId outputs=${config.getOutputConfigs().size} " +
                "template=${config.getSessionTemplateId()}"
        )
        return config
    }

    internal fun onCaptureSessionStart(processor: RequestProcessorImpl?) {
        lock.withLock {
            if (state != State.CONFIGURED && state != State.ENDED) {
                throw IllegalStateException(
                    "Cannot start capture session in state $state"
                )
            }
            clearEntriesLocked()
            requestProcessor = processor
            state = State.STARTED
        }
        Log.i(logTag, "onCaptureSessionStart processor=${processor != null}")
    }

    internal fun onCaptureSessionEnd() {
        var shouldDrain = false
        lock.withLock {
            if (state != State.STARTED) {
                Log.w(logTag, "onCaptureSessionEnd ignored in state $state")
                return
            }
            abortPendingStillLocked()
            val repeatingCount = entries.values.count { it.kind == SequenceKind.REPEATING }
            if (repeatingCount > 0) {
                Log.i(logTag, "onCaptureSessionEnd dropping $repeatingCount repeating sequence(s)")
            }
            clearEntriesLocked()
            requestProcessor = null
            state = State.ENDED
            shouldDrain = true
        }
        if (shouldDrain) {
            dispatcher.drain()
        }
    }

    internal fun deInitSession() {
        var shouldDrain = false
        lock.withLock {
            if (state == State.DEINIT) {
                return
            }
            abortPendingStillLocked()
            val repeatingCount = entries.values.count { it.kind == SequenceKind.REPEATING }
            if (repeatingCount > 0) {
                Log.i(logTag, "deInitSession dropping $repeatingCount repeating sequence(s)")
            }
            clearEntriesLocked()
            requestProcessor = null
            sessionConfig = null
            sessionParametersBase = emptyMap()
            parameterOverlay = LinkedHashMap()
            state = State.DEINIT
            shouldDrain = true
        }
        if (shouldDrain) {
            dispatcher.drain()
        }
    }

    private fun abortPendingStillLocked() {
        for (entry in entries.values) {
            if (entry.kind == SequenceKind.REPEATING || entry.terminal) {
                continue
            }
            entry.terminal = true
            entry.abortedEmitted = true
            enqueueEntryLocked(entry) { it.onCaptureSequenceAborted(entry.internalId) }
        }
    }

    internal fun setParameters(parameters: Map<CaptureRequest.Key<*>, Any?>?) {
        if (parameters == null) {
            return
        }
        lock.withLock {
            when (state) {
                State.IDLE,
                State.CONFIGURED,
                State.STARTED -> parameterOverlay.putAll(parameters)
                State.ENDED,
                State.DEINIT -> Log.w(logTag, "setParameters ignored in state $state")
            }
        }
    }

    private fun composeParametersLocked(): Map<CaptureRequest.Key<*>, Any> {
        val composed = LinkedHashMap<CaptureRequest.Key<*>, Any?>()
        composed.putAll(sessionParametersBase)
        composed.putAll(parameterOverlay)
        val result = LinkedHashMap<CaptureRequest.Key<*>, Any>()
        for ((key, value) in composed) {
            if (value != null) {
                result[key] = value
            }
        }
        return result
    }

    internal fun startRepeating(callback: SessionProcessorImpl.CaptureCallback?): Int {
        var internalId = 0
        var entry: SequenceEntry? = null
        var request: OnePlusRequest? = null
        var processor: RequestProcessorImpl? = null
        var rejection: String? = null
        lock.withLock {
            internalId = nextSequenceId++
            val config = sessionConfig
            val previewId = config?.idFor(OnePlusOutputRole.PREVIEW)
            val analysisId = config?.idFor(OnePlusOutputRole.IMAGE_ANALYSIS)
            val targets = listOfNotNull(previewId, analysisId)
            if (state != State.STARTED) {
                rejection = "state=$state"
            } else if (requestProcessor == null) {
                rejection = "processor=null"
            } else if (repeatingActive) {
                rejection = "repeatingActive"
            } else if (targets.isEmpty()) {
                rejection = "no repeating target"
            } else {
                val newRequest = OnePlusRequest(
                    targets,
                    CameraDevice.TEMPLATE_PREVIEW,
                    composeParametersLocked()
                )
                val newEntry = SequenceEntry(
                    internalId,
                    SequenceKind.REPEATING,
                    newRequest,
                    callback
                )
                entries[internalId] = newEntry
                entriesByRequest[newRequest] = newEntry
                repeatingEntry = newEntry
                repeatingActive = true
                entry = newEntry
                request = newRequest
                processor = requestProcessor
            }
            if (entry == null) {
                enqueueCallbackLocked(callback) { it.onCaptureFailed(internalId) }
            }
        }
        val startedEntry = entry
        if (startedEntry == null) {
            dispatcher.drain()
            Log.w(logTag, "startRepeating rejected id=$internalId reason=$rejection")
            return internalId
        }
        val frameworkId = try {
            processor!!.setRepeating(request!!, frameworkCallback)
        } catch (t: Throwable) {
            Log.w(logTag, "setRepeating threw", t)
            -1
        }
        bindFrameworkSequence(startedEntry, frameworkId, "setRepeating")
        return internalId
    }

    internal fun startCapture(callback: SessionProcessorImpl.CaptureCallback?): Int =
        startStillCapture(SequenceKind.STILL_CAPTURE, callback)

    internal fun startCaptureWithPostview(
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int = startStillCapture(SequenceKind.POSTVIEW_CAPTURE, callback)

    private fun startStillCapture(
        kind: SequenceKind,
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int {
        var internalId = 0
        var entry: SequenceEntry? = null
        var request: OnePlusRequest? = null
        var processor: RequestProcessorImpl? = null
        var rejection: String? = null
        lock.withLock {
            internalId = nextSequenceId++
            val config = sessionConfig
            val captureId = config?.idFor(OnePlusOutputRole.IMAGE_CAPTURE)
            val postviewId = config?.idFor(OnePlusOutputRole.POSTVIEW)
            val targets = when {
                captureId == null -> emptyList()
                kind == SequenceKind.POSTVIEW_CAPTURE && postviewId != null ->
                    listOf(captureId, postviewId)
                else -> listOf(captureId)
            }
            if (state != State.STARTED) {
                rejection = "state=$state"
            } else if (requestProcessor == null) {
                rejection = "processor=null"
            } else if (stillCaptureEntry != null) {
                rejection = "stillCaptureActive"
            } else if (captureId == null) {
                rejection = "no image capture target"
            } else if (kind == SequenceKind.POSTVIEW_CAPTURE && postviewId == null) {
                rejection = "no postview target"
            } else {
                val newRequest = OnePlusRequest(
                    targets,
                    CameraDevice.TEMPLATE_STILL_CAPTURE,
                    composeParametersLocked()
                )
                val newEntry = SequenceEntry(internalId, kind, newRequest, callback)
                entries[internalId] = newEntry
                entriesByRequest[newRequest] = newEntry
                stillCaptureEntry = newEntry
                entry = newEntry
                request = newRequest
                processor = requestProcessor
            }
            if (entry == null) {
                enqueueCallbackLocked(callback) { it.onCaptureFailed(internalId) }
            }
        }
        val startedEntry = entry
        if (startedEntry == null) {
            dispatcher.drain()
            Log.w(logTag, "startCapture rejected id=$internalId kind=$kind reason=$rejection")
            return internalId
        }
        val frameworkId = try {
            processor!!.submit(request!!, frameworkCallback)
        } catch (t: Throwable) {
            Log.w(logTag, "submit threw", t)
            -1
        }
        bindFrameworkSequence(startedEntry, frameworkId, "submit")
        return internalId
    }

    internal fun stopRepeating() {
        val activeProcessor = lock.withLock {
            if (state == State.STARTED && repeatingActive) {
                repeatingActive = false
                requestProcessor
            } else {
                null
            }
        } ?: return
        try {
            activeProcessor.stopRepeating()
        } catch (t: Throwable) {
            Log.w(logTag, "stopRepeating threw", t)
        }
    }

    internal fun abortCapture(captureSequenceId: Int) {
        var processor: RequestProcessorImpl? = null
        var action: ((RequestProcessorImpl) -> Unit)? = null
        lock.withLock {
            if (state != State.STARTED) {
                return
            }
            val entry = entries[captureSequenceId] ?: return
            if (entry.terminal) {
                return
            }
            if (entry === repeatingEntry && repeatingActive) {
                repeatingActive = false
                processor = requestProcessor
                action = { it.stopRepeating() }
            } else if (stillCaptureEntry === entry) {
                processor = requestProcessor
                action = { it.abortCaptures() }
            } else {
                return
            }
        }
        val activeProcessor = processor ?: return
        val activeAction = action ?: return
        try {
            activeAction(activeProcessor)
        } catch (t: Throwable) {
            Log.w(logTag, "abortCapture failed", t)
        }
    }

    internal fun startTrigger(
        triggers: Map<CaptureRequest.Key<*>, Any?>?,
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int {
        throw UnsupportedOperationException(
            "OnePlus camera extension triggers are unavailable"
        )
    }

    internal fun getRealtimeCaptureLatency(): Pair<Long, Long>? = null

    internal fun bindFrameworkSequence(
        entry: SequenceEntry,
        frameworkId: Int,
        operation: String
    ): BindOutcome {
        val result = lock.withLock {
            when {
                entry.terminal -> {
                    if (frameworkId >= 0) {
                        orphanTerminalEvents.remove(frameworkId)
                    }
                    releaseAllSlotsLocked(entry)
                    removeEntryLocked(entry)
                    BindResult(BindOutcome.ALREADY_TERMINAL, emptyList())
                }
                frameworkId < 0 -> {
                    val alreadyReported = entry.completedEmitted ||
                        entry.failedEmitted ||
                        entry.abortedEmitted
                    entry.terminal = true
                    releaseAllSlotsLocked(entry)
                    removeEntryLocked(entry)
                    if (!alreadyReported) {
                        entry.failedEmitted = true
                        enqueueEntryLocked(entry) { it.onCaptureFailed(entry.internalId) }
                    }
                    BindResult(BindOutcome.REJECTED, emptyList())
                }
                else -> {
                    entry.frameworkSequenceId = frameworkId
                    entriesByFrameworkId[frameworkId] = entry
                    val pending = orphanTerminalEvents.remove(frameworkId)?.toList()
                        ?: emptyList()
                    BindResult(BindOutcome.BOUND, pending)
                }
            }
        }
        dispatcher.drain()
        Log.i(
            logTag,
            "$operation frameworkId=$frameworkId outcome=${result.outcome} id=${entry.internalId}"
        )
        if (result.outcome == BindOutcome.BOUND) {
            for (event in result.pending) {
                when (event) {
                    is TerminalEvent.Completed ->
                        finishSequence(entry, aborted = false, frameNumber = event.frameNumber)
                    TerminalEvent.Aborted ->
                        finishSequence(entry, aborted = true, frameNumber = -1L)
                }
            }
        }
        return result.outcome
    }

    private fun handleCaptureStarted(
        request: RequestProcessorImpl.Request?,
        frameNumber: Long,
        timestamp: Long
    ) {
        val entry = lock.withLock {
            val found = request?.let { entriesByRequest[it] } ?: return@withLock null
            val perFrame = found.kind == SequenceKind.REPEATING
            if (!found.terminal && (perFrame || !found.startedEmitted)) {
                found.startedEmitted = true
                found.startedTimestamp = timestamp
                enqueueEntryLocked(found) { it.onCaptureStarted(found.internalId, timestamp) }
            }
            found
        }
        if (entry == null) {
            Log.w(logTag, "onCaptureStarted for unknown request frame=$frameNumber")
            return
        }
        dispatcher.drain()
    }

    private fun handleCaptureProgressed(
        request: RequestProcessorImpl.Request?,
        partialResult: CaptureResult?
    ) {
        val entry = lock.withLock {
            val found = request?.let { entriesByRequest[it] }
            if (found != null) {
                found.progressedCount += 1
            }
            found
        }
        if (entry == null) {
            Log.w(logTag, "onCaptureProgressed for unknown request")
        }
    }

    private fun handleCaptureCompleted(
        request: RequestProcessorImpl.Request?,
        total: TotalCaptureResult?
    ) {
        if (total == null) {
            Log.w(logTag, "onCaptureCompleted with null result")
            return
        }
        val entry = lock.withLock {
            val found = request?.let { entriesByRequest[it] } ?: return@withLock null
            if (found.terminal) {
                return@withLock found
            }
            if (found.kind != SequenceKind.REPEATING) {
                if (found.completedEmitted || found.failedEmitted) {
                    return@withLock found
                }
            }
            val resultMap = LinkedHashMap<CaptureResult.Key<*>, Any>()
            for (key in total.getKeys()) {
                @Suppress("UNCHECKED_CAST")
                val value = total.get(key as CaptureResult.Key<Any>)
                if (value != null) {
                    resultMap[key] = value
                }
            }
            val sensorTimestamp = total.get(CaptureResult.SENSOR_TIMESTAMP) as? Long
            var timestamp = sensorTimestamp ?: found.startedTimestamp
            if (timestamp == null) {
                timestamp = 0L
                Log.w(logTag, "onCaptureCompleted without timestamp; using 0")
            } else if (timestamp == 0L) {
                Log.w(logTag, "onCaptureCompleted timestamp is 0")
            }
            if (!found.processStartedEmitted) {
                found.processStartedEmitted = true
                enqueueEntryLocked(found) { it.onCaptureProcessStarted(found.internalId) }
            }
            found.completedEmitted = true
            val finalTimestamp = timestamp
            enqueueEntryLocked(found) {
                it.onCaptureCompleted(finalTimestamp, found.internalId, resultMap)
            }
            found
        }
        if (entry == null) {
            Log.w(logTag, "onCaptureCompleted for unknown request")
            return
        }
        dispatcher.drain()
    }

    private fun handleCaptureFailed(
        request: RequestProcessorImpl.Request?,
        failure: CaptureFailure?
    ) {
        val entry = lock.withLock {
            val found = request?.let { entriesByRequest[it] } ?: return@withLock null
            if (found.terminal) {
                return@withLock found
            }
            if (found.kind == SequenceKind.REPEATING) {
                found.failedEmitted = true
                enqueueEntryLocked(found) { it.onCaptureFailed(found.internalId) }
            } else if (!found.failedEmitted) {
                // A still entry can emit completed and then failed if the framework reports both.
                found.failedEmitted = true
                releaseStillSlotLocked(found)
                enqueueEntryLocked(found) { it.onCaptureFailed(found.internalId) }
            }
            found
        }
        if (entry == null) {
            Log.w(logTag, "onCaptureFailed for unknown request")
            return
        }
        Log.w(
            logTag,
            "onCaptureFailed id=${entry.internalId} kind=${entry.kind} " +
                "reason=${failure?.getReason()} frame=${failure?.getFrameNumber()}"
        )
        dispatcher.drain()
    }

    private fun handleCaptureBufferLost(
        request: RequestProcessorImpl.Request?,
        frameNumber: Long,
        outputStreamId: Int
    ) {
        val entry = lock.withLock {
            val found = request?.let { entriesByRequest[it] } ?: return@withLock null
            if (found.kind == SequenceKind.REPEATING) {
                return@withLock found
            }
            if (!found.request.getTargetOutputConfigIds().contains(outputStreamId)) {
                return@withLock found
            }
            if (found.terminal || found.failedEmitted) {
                return@withLock found
            }
            found.failedEmitted = true
            releaseStillSlotLocked(found)
            enqueueEntryLocked(found) { it.onCaptureFailed(found.internalId) }
            found
        }
        if (entry == null) {
            Log.w(
                logTag,
                "onCaptureBufferLost for unknown request frame=$frameNumber " +
                    "stream=$outputStreamId"
            )
            return
        }
        Log.w(
            logTag,
            "onCaptureBufferLost id=${entry.internalId} kind=${entry.kind} " +
                "frame=$frameNumber stream=$outputStreamId"
        )
        dispatcher.drain()
    }

    private fun handleCaptureSequenceCompleted(sequenceId: Int, frameNumber: Long) {
        val entry = lock.withLock {
            val found = entriesByFrameworkId[sequenceId]
            if (found == null) {
                bufferOrphanLocked(sequenceId, TerminalEvent.Completed(frameNumber))
                null
            } else {
                found
            }
        }
        if (entry == null) {
            Log.i(logTag, "buffered orphan sequenceCompleted id=$sequenceId frame=$frameNumber")
            return
        }
        finishSequence(entry, aborted = false, frameNumber = frameNumber)
    }

    private fun handleCaptureSequenceAborted(sequenceId: Int) {
        val entry = lock.withLock {
            val found = entriesByFrameworkId[sequenceId]
            if (found == null) {
                bufferOrphanLocked(sequenceId, TerminalEvent.Aborted)
                null
            } else {
                found
            }
        }
        if (entry == null) {
            Log.i(logTag, "buffered orphan sequenceAborted id=$sequenceId")
            return
        }
        finishSequence(entry, aborted = true, frameNumber = -1L)
    }

    private fun bufferOrphanLocked(sequenceId: Int, event: TerminalEvent) {
        if (!orphanTerminalEvents.containsKey(sequenceId) &&
            orphanTerminalEvents.size >= ORPHAN_TERMINAL_LIMIT
        ) {
            val oldestKey = orphanTerminalEvents.keys.first()
            orphanTerminalEvents.remove(oldestKey)
        }
        val queue = orphanTerminalEvents[sequenceId]
            ?: ArrayDeque<TerminalEvent>().also { orphanTerminalEvents[sequenceId] = it }
        if (queue.size >= ORPHAN_TERMINAL_LIMIT) {
            queue.removeFirst()
        }
        queue.addLast(event)
    }

    private fun finishSequence(
        entry: SequenceEntry,
        aborted: Boolean,
        frameNumber: Long
    ) {
        var shouldDrain = false
        lock.withLock {
            if (entry.terminal) {
                return
            }
            entry.terminal = true
            if (aborted) {
                entry.abortedEmitted = true
                enqueueEntryLocked(entry) { it.onCaptureSequenceAborted(entry.internalId) }
            } else {
                if (!entry.processStartedEmitted && !entry.failedEmitted) {
                    entry.failedEmitted = true
                    enqueueEntryLocked(entry) { it.onCaptureFailed(entry.internalId) }
                }
                enqueueEntryLocked(entry) { it.onCaptureSequenceCompleted(entry.internalId) }
            }
            releaseAllSlotsLocked(entry)
            removeEntryLocked(entry)
            shouldDrain = true
        }
        if (!shouldDrain) {
            return
        }
        dispatcher.drain()
        Log.i(logTag, "finishSequence id=${entry.internalId} aborted=$aborted frame=$frameNumber")
    }

    private fun releaseStillSlotLocked(entry: SequenceEntry) {
        if (stillCaptureEntry === entry) {
            stillCaptureEntry = null
        }
    }

    private fun releaseAllSlotsLocked(entry: SequenceEntry) {
        releaseStillSlotLocked(entry)
        if (repeatingEntry === entry) {
            repeatingEntry = null
            repeatingActive = false
        }
    }

    private fun removeEntryLocked(entry: SequenceEntry) {
        if (entries[entry.internalId] === entry) {
            entries.remove(entry.internalId)
        }
        entriesByRequest.remove(entry.request)
        val frameworkId = entry.frameworkSequenceId
        if (frameworkId != null && entriesByFrameworkId[frameworkId] === entry) {
            entriesByFrameworkId.remove(frameworkId)
        }
    }

    private fun clearEntriesLocked() {
        for (entry in entries.values) {
            entry.terminal = true
        }
        entries.clear()
        entriesByRequest.clear()
        entriesByFrameworkId.clear()
        orphanTerminalEvents.clear()
        repeatingEntry = null
        repeatingActive = false
        stillCaptureEntry = null
    }

    private fun enqueueEntryLocked(
        entry: SequenceEntry,
        action: (SessionProcessorImpl.CaptureCallback) -> Unit
    ) {
        val callback = entry.callback ?: return
        dispatcher.enqueue { action(callback) }
    }

    private fun enqueueCallbackLocked(
        callback: SessionProcessorImpl.CaptureCallback?,
        action: (SessionProcessorImpl.CaptureCallback) -> Unit
    ) {
        if (callback == null) {
            return
        }
        dispatcher.enqueue { action(callback) }
    }

    private companion object {
        const val ORPHAN_TERMINAL_LIMIT = 16
    }
}
