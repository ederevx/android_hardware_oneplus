/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl

import android.hardware.camera2.CaptureRequest
import android.view.Surface
import androidx.camera.extensions.impl.advanced.SessionLifecycle

private fun stateKey(name: String): CaptureRequest.Key<Int> = CaptureRequest.Key(name)

private fun testReinitResetsOverlay() {
    val key = stateKey("key")
    val lifecycle = configuredLifecycle(
        parameters = mapOf<CaptureRequest.Key<*>, Any?>(key to 1)
    )
    lifecycle.setParameters(mapOf<CaptureRequest.Key<*>, Any?>(key to 2))
    lifecycle.onCaptureSessionStart(FakeRequestProcessor())
    lifecycle.onCaptureSessionEnd()
    lifecycle.initSession(
        "0",
        FakeSurfaceConfig(
            FakeOutputSurface(Surface("preview")),
            FakeOutputSurface(Surface("capture"))
        ),
        mapOf<CaptureRequest.Key<*>, Any?>(key to 1)
    )
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val id = lifecycle.startCapture(null)
    check(id > 0)
    check(processor.lastSubmitted().getParameters()[key] == 1)
}

private fun testInitWhileStartedThrows() {
    val lifecycle = configuredLifecycle()
    lifecycle.onCaptureSessionStart(FakeRequestProcessor())
    var threw = false
    try {
        lifecycle.initSession(
            "0",
            FakeSurfaceConfig(FakeOutputSurface(Surface("preview"))),
            emptyMap()
        )
    } catch (_: IllegalStateException) {
        threw = true
    }
    check(threw)
    var legacyThrew = false
    try {
        lifecycle.initSession(
            "0",
            FakeOutputSurface(Surface("preview")),
            null,
            null
        )
    } catch (_: IllegalStateException) {
        legacyThrew = true
    }
    check(legacyThrew)
    check(lifecycle.stateSnapshot == SessionLifecycle.State.STARTED)
}

private fun testOnCaptureSessionStartWithoutInitThrows() {
    val lifecycle = SessionLifecycle("uninitialized")
    var threw = false
    try {
        lifecycle.onCaptureSessionStart(FakeRequestProcessor())
    } catch (_: IllegalStateException) {
        threw = true
    }
    check(threw)
    check(lifecycle.stateSnapshot == SessionLifecycle.State.IDLE)
}

private fun testDoubleStartThrows() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    var threw = false
    try {
        lifecycle.onCaptureSessionStart(processor)
    } catch (_: IllegalStateException) {
        threw = true
    }
    check(threw)
    check(lifecycle.stateSnapshot == SessionLifecycle.State.STARTED)
}

private fun testSessionEndReopenKeepsConfig() {
    val lifecycle = configuredLifecycle()
    val firstProcessor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(firstProcessor)
    lifecycle.onCaptureSessionEnd()
    check(lifecycle.stateSnapshot == SessionLifecycle.State.ENDED)
    val secondProcessor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(secondProcessor)
    check(lifecycle.stateSnapshot == SessionLifecycle.State.STARTED)
    val id = lifecycle.startCapture(null)
    check(id > 0)
    check(secondProcessor.submitCount == 1)
    check(secondProcessor.lastSubmitted().getTargetOutputConfigIds() == listOf(1))
}

private fun testCaptureBeforeStartAndAfterEndRejectsViaCallbackWithoutSubmit() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    val beforeCallback = RecordingCaptureCallback()
    val beforeId = lifecycle.startCapture(beforeCallback)
    check(beforeId > 0)
    check(processor.submitCount == 0)
    check(beforeCallback.events() == listOf(RecordedEvent.Failed(beforeId)))

    lifecycle.onCaptureSessionStart(processor)
    val activeCallback = RecordingCaptureCallback()
    val activeId = lifecycle.startCapture(activeCallback)
    check(activeId > beforeId)
    check(processor.submitCount == 1)

    lifecycle.onCaptureSessionEnd()
    val afterCallback = RecordingCaptureCallback()
    val afterId = lifecycle.startCapture(afterCallback)
    check(afterId > activeId)
    check(processor.submitCount == 1)
    check(afterCallback.events() == listOf(RecordedEvent.Failed(afterId)))
}

private fun testDeInitIsIdempotentClears() {
    val key = stateKey("key")
    val lifecycle = configuredLifecycle(
        parameters = mapOf<CaptureRequest.Key<*>, Any?>(key to 1)
    )
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    lifecycle.setParameters(mapOf<CaptureRequest.Key<*>, Any?>(key to 2))
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startCapture(callback)
    check(processor.submitCount == 1)

    lifecycle.deInitSession()
    check(lifecycle.stateSnapshot == SessionLifecycle.State.DEINIT)
    check(callback.events() == listOf(RecordedEvent.SequenceAborted(id)))
    lifecycle.deInitSession()
    check(lifecycle.stateSnapshot == SessionLifecycle.State.DEINIT)

    lifecycle.setParameters(mapOf<CaptureRequest.Key<*>, Any?>(key to 3))
    val afterCallback = RecordingCaptureCallback()
    val afterId = lifecycle.startCapture(afterCallback)
    check(afterId > id)
    check(processor.submitCount == 1)
    check(afterCallback.events() == listOf(RecordedEvent.Failed(afterId)))

    var startThrew = false
    try {
        lifecycle.onCaptureSessionStart(processor)
    } catch (_: IllegalStateException) {
        startThrew = true
    }
    check(startThrew)

    val config = lifecycle.initSession(
        "0",
        FakeSurfaceConfig(
            FakeOutputSurface(Surface("preview")),
            FakeOutputSurface(Surface("capture"))
        ),
        mapOf<CaptureRequest.Key<*>, Any?>(key to 5)
    )
    check(lifecycle.stateSnapshot == SessionLifecycle.State.CONFIGURED)
    check(config.getSessionParameters()[key] == 5)
}

private fun testSetParametersMergeAndNullUnset() {
    val keyA = stateKey("A")
    val keyB = stateKey("B")
    val keyC = stateKey("C")
    val lifecycle = configuredLifecycle(
        parameters = mapOf<CaptureRequest.Key<*>, Any?>(keyA to 1, keyB to 2)
    )
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    lifecycle.setParameters(
        mapOf<CaptureRequest.Key<*>, Any?>(keyC to 3, keyA to null)
    )
    val firstId = lifecycle.startCapture(null)
    val firstParams = processor.lastSubmitted().getParameters()
    check(firstParams[keyB] == 2)
    check(firstParams[keyC] == 3)
    check(!firstParams.containsKey(keyA))

    processor.lastSubmitCallback().onCaptureSequenceCompleted(processor.submitResult, 0L)

    lifecycle.setParameters(
        mapOf<CaptureRequest.Key<*>, Any?>(keyA to 4, keyB to null)
    )
    val secondId = lifecycle.startCapture(null)
    check(secondId > firstId)
    val secondParams = processor.lastSubmitted().getParameters()
    check(secondParams[keyA] == 4)
    check(secondParams[keyC] == 3)
    check(!secondParams.containsKey(keyB))
}

private fun testSetParametersNullOrAfterDeInitIgnored() {
    val key = stateKey("key")
    val lifecycle = configuredLifecycle(
        parameters = mapOf<CaptureRequest.Key<*>, Any?>(key to 1)
    )
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    lifecycle.setParameters(mapOf<CaptureRequest.Key<*>, Any?>(key to 2))
    lifecycle.setParameters(null)
    lifecycle.onCaptureSessionEnd()
    lifecycle.setParameters(mapOf<CaptureRequest.Key<*>, Any?>(key to 3))

    val reopened = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(reopened)
    lifecycle.startCapture(null)
    check(reopened.lastSubmitted().getParameters()[key] == 2)

    lifecycle.deInitSession()
    val state = lifecycle.stateSnapshot
    lifecycle.setParameters(mapOf<CaptureRequest.Key<*>, Any?>(key to 4))
    check(lifecycle.stateSnapshot == state)
    check(state == SessionLifecycle.State.DEINIT)
}

private fun testAbortUnknownIsNoOp() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    lifecycle.abortCapture(0)
    lifecycle.abortCapture(999)
    check(processor.abortCapturesCount == 0)
    check(processor.stopRepeatingCount == 0)
    check(lifecycle.stateSnapshot == SessionLifecycle.State.STARTED)
    lifecycle.onCaptureSessionEnd()
    lifecycle.abortCapture(1)
    check(processor.abortCapturesCount == 0)
    check(processor.stopRepeatingCount == 0)
}

private fun testStartTriggerThrowsInEveryState() {
    val lifecycle = SessionLifecycle("trigger")
    fun assertTriggerThrows() {
        var threw = false
        try {
            lifecycle.startTrigger(null, null)
        } catch (error: UnsupportedOperationException) {
            threw = true
            check(error.message == "OnePlus camera extension triggers are unavailable")
        }
        check(threw)
    }

    assertTriggerThrows()
    lifecycle.initSession(
        "0",
        FakeSurfaceConfig(FakeOutputSurface(Surface("preview"))),
        emptyMap()
    )
    check(lifecycle.stateSnapshot == SessionLifecycle.State.CONFIGURED)
    assertTriggerThrows()
    lifecycle.onCaptureSessionStart(FakeRequestProcessor())
    check(lifecycle.stateSnapshot == SessionLifecycle.State.STARTED)
    assertTriggerThrows()
    lifecycle.onCaptureSessionEnd()
    check(lifecycle.stateSnapshot == SessionLifecycle.State.ENDED)
    assertTriggerThrows()
    lifecycle.deInitSession()
    check(lifecycle.stateSnapshot == SessionLifecycle.State.DEINIT)
    assertTriggerThrows()
}

private fun testLatencyIsNull() {
    val lifecycle = SessionLifecycle("latency")
    check(lifecycle.getRealtimeCaptureLatency() == null)
    lifecycle.initSession(
        "0",
        FakeSurfaceConfig(FakeOutputSurface(Surface("preview"))),
        emptyMap()
    )
    check(lifecycle.getRealtimeCaptureLatency() == null)
    lifecycle.onCaptureSessionStart(FakeRequestProcessor())
    check(lifecycle.getRealtimeCaptureLatency() == null)
}

private fun testStopRepeatingNoSynthesizedCallbacks() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startRepeating(callback)
    check(id > 0)
    check(processor.repeatingCount == 1)
    lifecycle.stopRepeating()
    check(processor.stopRepeatingCount == 1)
    check(callback.events().isEmpty())
    lifecycle.stopRepeating()
    check(processor.stopRepeatingCount == 1)
    check(callback.events().isEmpty())
    check(lifecycle.stateSnapshot == SessionLifecycle.State.STARTED)
}

fun sessionLifecycleStateCases(): List<Pair<String, () -> Unit>> = listOf(
    "reinitResetsOverlay" to ::testReinitResetsOverlay,
    "initWhileStartedThrows" to ::testInitWhileStartedThrows,
    "onCaptureSessionStartWithoutInitThrows" to
        ::testOnCaptureSessionStartWithoutInitThrows,
    "doubleStartThrows" to ::testDoubleStartThrows,
    "sessionEndReopenKeepsConfig" to ::testSessionEndReopenKeepsConfig,
    "captureBeforeStartAndAfterEndRejectsViaCallbackWithoutSubmit" to
        ::testCaptureBeforeStartAndAfterEndRejectsViaCallbackWithoutSubmit,
    "deInitIsIdempotentClears" to ::testDeInitIsIdempotentClears,
    "setParametersMergeAndNullUnset" to ::testSetParametersMergeAndNullUnset,
    "setParametersNullOrAfterDeInitIgnored" to
        ::testSetParametersNullOrAfterDeInitIgnored,
    "abortUnknownIsNoOp" to ::testAbortUnknownIsNoOp,
    "startTriggerThrowsInEveryState" to ::testStartTriggerThrowsInEveryState,
    "latencyIsNull" to ::testLatencyIsNull,
    "stopRepeatingNoSynthesizedCallbacks" to ::testStopRepeatingNoSynthesizedCallbacks
)
