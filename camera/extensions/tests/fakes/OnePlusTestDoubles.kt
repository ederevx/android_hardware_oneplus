/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl

import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.CaptureResult
import android.hardware.camera2.TotalCaptureResult
import android.util.Size
import android.view.Surface
import androidx.camera.extensions.impl.advanced.ImageProcessorImpl
import androidx.camera.extensions.impl.advanced.OutputSurfaceConfigurationImpl
import androidx.camera.extensions.impl.advanced.OutputSurfaceImpl
import androidx.camera.extensions.impl.advanced.RequestProcessorImpl
import androidx.camera.extensions.impl.advanced.SessionLifecycle
import androidx.camera.extensions.impl.advanced.SessionProcessorImpl

class FakeOutputSurface(
    private val surfaceValue: Surface? = Surface("fake-surface")
) : OutputSurfaceImpl {
    override fun getSurface(): Surface? = surfaceValue
    override fun getSize(): Size = Size(640, 480)
    override fun getImageFormat(): Int = 35
    override fun getDataspace(): Int = 0
    override fun getUsage(): Long = 0L
}

class FakeSurfaceConfig(
    private val preview: OutputSurfaceImpl? = null,
    private val capture: OutputSurfaceImpl? = null,
    private val analysis: OutputSurfaceImpl? = null,
    private val postview: OutputSurfaceImpl? = null
) : OutputSurfaceConfigurationImpl {
    override fun getPreviewOutputSurface(): OutputSurfaceImpl? = preview
    override fun getImageCaptureOutputSurface(): OutputSurfaceImpl? = capture
    override fun getImageAnalysisOutputSurface(): OutputSurfaceImpl? = analysis
    override fun getPostviewOutputSurface(): OutputSurfaceImpl? = postview
}

class FakeRequestProcessor : RequestProcessorImpl {
    private val recordLock = Any()
    private val submitted = mutableListOf<RequestProcessorImpl.Request>()
    private val submittedLists = mutableListOf<List<RequestProcessorImpl.Request>>()
    private val repeating = mutableListOf<RequestProcessorImpl.Request>()
    private val submitCallbacks = mutableListOf<RequestProcessorImpl.Callback>()
    private val repeatingCallbacks = mutableListOf<RequestProcessorImpl.Callback>()
    private var stopRepeatingCalls = 0
    private var abortCapturesCalls = 0

    @Volatile
    var submitResult: Int = 1

    @Volatile
    var repeatingResult: Int = 1

    @Volatile
    var submitError: Throwable? = null

    @Volatile
    var repeatingError: Throwable? = null

    @Volatile
    var submitHandler: ((RequestProcessorImpl.Request, RequestProcessorImpl.Callback) -> Int)? = null

    @Volatile
    var repeatingHandler: ((RequestProcessorImpl.Request, RequestProcessorImpl.Callback) -> Int)? =
        null

    val submitCount: Int
        get() = synchronized(recordLock) { submitted.size }

    val repeatingCount: Int
        get() = synchronized(recordLock) { repeating.size }

    val stopRepeatingCount: Int
        get() = synchronized(recordLock) { stopRepeatingCalls }

    val abortCapturesCount: Int
        get() = synchronized(recordLock) { abortCapturesCalls }

    override fun setImageProcessor(
        outputconfigId: Int,
        imageProcessor: ImageProcessorImpl
    ) {
    }

    override fun submit(request: RequestProcessorImpl.Request, callback: RequestProcessorImpl.Callback): Int {
        synchronized(recordLock) {
            submitted.add(request)
            submitCallbacks.add(callback)
        }
        val handler = submitHandler
        if (handler != null) {
            return handler(request, callback)
        }
        submitError?.let { throw it }
        return submitResult
    }

    override fun submit(
        requests: List<RequestProcessorImpl.Request>,
        callback: RequestProcessorImpl.Callback
    ): Int {
        synchronized(recordLock) {
            submittedLists.add(requests.toList())
            submitCallbacks.add(callback)
        }
        submitError?.let { throw it }
        return submitResult
    }

    override fun setRepeating(
        request: RequestProcessorImpl.Request,
        callback: RequestProcessorImpl.Callback
    ): Int {
        synchronized(recordLock) {
            repeating.add(request)
            repeatingCallbacks.add(callback)
        }
        val handler = repeatingHandler
        if (handler != null) {
            return handler(request, callback)
        }
        repeatingError?.let { throw it }
        return repeatingResult
    }

    override fun abortCaptures() {
        synchronized(recordLock) {
            abortCapturesCalls += 1
        }
    }

    override fun stopRepeating() {
        synchronized(recordLock) {
            stopRepeatingCalls += 1
        }
    }

    fun submittedSnapshot(): List<RequestProcessorImpl.Request> =
        synchronized(recordLock) { submitted.toList() }

    fun repeatingSnapshot(): List<RequestProcessorImpl.Request> =
        synchronized(recordLock) { repeating.toList() }

    fun lastSubmitted(): RequestProcessorImpl.Request =
        synchronized(recordLock) { submitted.last() }

    fun lastRepeating(): RequestProcessorImpl.Request =
        synchronized(recordLock) { repeating.last() }

    fun lastSubmitCallback(): RequestProcessorImpl.Callback =
        synchronized(recordLock) { submitCallbacks.last() }

    fun lastRepeatingCallback(): RequestProcessorImpl.Callback =
        synchronized(recordLock) { repeatingCallbacks.last() }
}

sealed class RecordedEvent {
    data class Started(val id: Int, val timestamp: Long) : RecordedEvent()
    data class ProcessStarted(val id: Int) : RecordedEvent()
    data class Failed(val id: Int, val reason: Int? = null) : RecordedEvent()
    data class Completed(
        val timestamp: Long,
        val id: Int,
        val result: Map<CaptureResult.Key<*>, Any>
    ) : RecordedEvent()

    data class SequenceCompleted(val id: Int) : RecordedEvent()
    data class SequenceAborted(val id: Int) : RecordedEvent()
    data class ProcessProgressed(val progress: Int) : RecordedEvent()
}

class RecordingCaptureCallback(
    private val handler: ((RecordedEvent) -> Unit)? = null
) : SessionProcessorImpl.CaptureCallback {
    private val lock = Any()
    private val recorded = mutableListOf<RecordedEvent>()
    private var activeCallbacks = 0
    private var maxConcurrentCallbacks = 0

    private fun record(event: RecordedEvent) {
        synchronized(lock) {
            activeCallbacks += 1
            if (activeCallbacks > maxConcurrentCallbacks) {
                maxConcurrentCallbacks = activeCallbacks
            }
            recorded.add(event)
        }
        try {
            handler?.invoke(event)
        } finally {
            synchronized(lock) {
                activeCallbacks -= 1
            }
        }
    }

    fun events(): List<RecordedEvent> = synchronized(lock) { recorded.toList() }

    fun maxConcurrency(): Int = synchronized(lock) { maxConcurrentCallbacks }

    fun clear() {
        synchronized(lock) {
            recorded.clear()
            maxConcurrentCallbacks = 0
        }
    }

    override fun onCaptureStarted(captureSequenceId: Int, timestamp: Long) {
        record(RecordedEvent.Started(captureSequenceId, timestamp))
    }

    override fun onCaptureProcessStarted(captureSequenceId: Int) {
        record(RecordedEvent.ProcessStarted(captureSequenceId))
    }

    override fun onCaptureFailed(captureSequenceId: Int) {
        record(RecordedEvent.Failed(captureSequenceId))
    }

    override fun onCaptureSequenceCompleted(captureSequenceId: Int) {
        record(RecordedEvent.SequenceCompleted(captureSequenceId))
    }

    override fun onCaptureSequenceAborted(captureSequenceId: Int) {
        record(RecordedEvent.SequenceAborted(captureSequenceId))
    }

    override fun onCaptureCompleted(
        timestamp: Long,
        captureSequenceId: Int,
        result: Map<CaptureResult.Key<*>, Any>
    ) {
        record(RecordedEvent.Completed(timestamp, captureSequenceId, result))
    }

    override fun onCaptureProcessProgressed(progress: Int) {
        record(RecordedEvent.ProcessProgressed(progress))
    }

    override fun onCaptureFailed(captureSequenceId: Int, reason: Int) {
        record(RecordedEvent.Failed(captureSequenceId, reason))
    }
}

internal fun configuredLifecycle(
    preview: OutputSurfaceImpl? = FakeOutputSurface(Surface("preview")),
    capture: OutputSurfaceImpl? = FakeOutputSurface(Surface("capture")),
    analysis: OutputSurfaceImpl? = FakeOutputSurface(Surface("analysis")),
    postview: OutputSurfaceImpl? = null,
    parameters: Map<CaptureRequest.Key<*>, Any?> = emptyMap()
): SessionLifecycle {
    val lifecycle = SessionLifecycle("OpCameraExtTest")
    lifecycle.initSession(
        "0",
        FakeSurfaceConfig(preview, capture, analysis, postview),
        parameters
    )
    return lifecycle
}

fun captureMap(
    timestamp: Long? = null,
    vararg entries: Pair<CaptureResult.Key<*>, Any?>
): TotalCaptureResult {
    val values = LinkedHashMap<CaptureResult.Key<*>, Any?>()
    if (timestamp != null) {
        values[CaptureResult.SENSOR_TIMESTAMP] = timestamp
    }
    for ((key, value) in entries) {
        values[key] = value
    }
    return TotalCaptureResult(values)
}
