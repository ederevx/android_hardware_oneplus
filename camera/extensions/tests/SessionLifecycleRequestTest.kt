/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl

import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CaptureRequest
import android.view.Surface
import androidx.camera.extensions.impl.advanced.OnePlusRequest
import androidx.camera.extensions.impl.advanced.SessionLifecycle
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

private fun requestKey(name: String): CaptureRequest.Key<Int> = CaptureRequest.Key(name)

private fun testRepeatingTargetsPreviewAnalysisAndTemplate() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startRepeating(callback)
    check(id > 0)
    check(processor.repeatingCount == 1)
    val request = processor.lastRepeating()
    check(request.getTargetOutputConfigIds() == listOf(0, 2))
    check(request.getTemplateId() == CameraDevice.TEMPLATE_PREVIEW)
    check(request.getTemplateId() == 1)
    check(callback.events().isEmpty())

    val previewOnly = configuredLifecycle(analysis = null)
    val previewProcessor = FakeRequestProcessor()
    previewOnly.onCaptureSessionStart(previewProcessor)
    previewOnly.startRepeating(null)
    check(previewProcessor.lastRepeating().getTargetOutputConfigIds() == listOf(0))
}

private fun testRepeatingNoTargetsRejects() {
    val lifecycle = configuredLifecycle(preview = null, analysis = null)
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startRepeating(callback)
    check(id > 0)
    check(processor.repeatingCount == 0)
    check(callback.events() == listOf(RecordedEvent.Failed(id)))
    check(lifecycle.stateSnapshot == SessionLifecycle.State.STARTED)
}

private fun testStillTargetsImageCaptureAndTemplate() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startCapture(callback)
    check(id > 0)
    check(processor.submitCount == 1)
    val request = processor.lastSubmitted()
    check(request.getTargetOutputConfigIds() == listOf(1))
    check(request.getTemplateId() == CameraDevice.TEMPLATE_STILL_CAPTURE)
    check(request.getTemplateId() == 2)
    check(callback.events().isEmpty())
}

private fun testPostviewWithoutPostviewRejectsAndNeverDowngrades() {
    val lifecycle = configuredLifecycle(postview = null)
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startCaptureWithPostview(callback)
    check(id > 0)
    check(processor.submitCount == 0)
    check(callback.events() == listOf(RecordedEvent.Failed(id)))
    check(lifecycle.stateSnapshot == SessionLifecycle.State.STARTED)
}

private fun testPostviewTargetsCaptureAndPostview() {
    val lifecycle = configuredLifecycle(postview = FakeOutputSurface(Surface("postview")))
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startCaptureWithPostview(callback)
    check(id > 0)
    check(processor.submitCount == 1)
    val request = processor.lastSubmitted()
    check(request.getTargetOutputConfigIds() == listOf(1, 3))
    check(request.getTemplateId() == CameraDevice.TEMPLATE_STILL_CAPTURE)
}

private fun testStillDoesNotRequireRepeating() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startCapture(callback)
    check(id > 0)
    check(processor.repeatingCount == 0)
    check(processor.submitCount == 1)
}

private fun testSecondStillRejectsAndPreservesFirst() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val firstCallback = RecordingCaptureCallback()
    val firstId = lifecycle.startCapture(firstCallback)
    val secondCallback = RecordingCaptureCallback()
    val secondId = lifecycle.startCapture(secondCallback)
    check(secondId > firstId)
    check(processor.submitCount == 1)
    check(secondCallback.events() == listOf(RecordedEvent.Failed(secondId)))
    check(firstCallback.events().isEmpty())
    processor.lastSubmitCallback().onCaptureStarted(
        processor.lastSubmitted(),
        0L,
        123L
    )
    check(firstCallback.events() == listOf(RecordedEvent.Started(firstId, 123L)))
}

private fun testTwoThreadConcurrentStartCaptureExactlyOneSubmit() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val firstCallback = RecordingCaptureCallback()
    val secondCallback = RecordingCaptureCallback()
    val gate = CountDownLatch(1)
    val done = CountDownLatch(2)
    val ids = ConcurrentLinkedQueue<Int>()
    val errors = ConcurrentLinkedQueue<Throwable>()

    fun launch(callback: RecordingCaptureCallback) {
        Thread {
            try {
                gate.await()
                ids.add(lifecycle.startCapture(callback))
            } catch (t: Throwable) {
                errors.add(t)
            } finally {
                done.countDown()
            }
        }.start()
    }

    launch(firstCallback)
    launch(secondCallback)
    gate.countDown()
    check(done.await(5, TimeUnit.SECONDS))
    check(errors.isEmpty())
    check(ids.size == 2)
    check(ids.toSet().size == 2)
    check(ids.all { it > 0 })
    check(processor.submitCount == 1)
    val failures = listOf(firstCallback, secondCallback).count { callback ->
        callback.events().size == 1 &&
            callback.events().single() is RecordedEvent.Failed
    }
    check(failures == 1)
}

private fun testSecondRepeatingRejects() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    lifecycle.onCaptureSessionStart(processor)
    val firstCallback = RecordingCaptureCallback()
    val firstId = lifecycle.startRepeating(firstCallback)
    val secondCallback = RecordingCaptureCallback()
    val secondId = lifecycle.startRepeating(secondCallback)
    check(secondId > firstId)
    check(processor.repeatingCount == 1)
    check(secondCallback.events() == listOf(RecordedEvent.Failed(secondId)))
    check(firstCallback.events().isEmpty())
}

private fun testSubmitMinusOneReportsFailureAndFreesSlot() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = -1
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startCapture(callback)
    check(processor.submitCount == 1)
    check(callback.events() == listOf(RecordedEvent.Failed(id)))

    processor.submitResult = 2
    val nextCallback = RecordingCaptureCallback()
    val nextId = lifecycle.startCapture(nextCallback)
    check(nextId > id)
    check(processor.submitCount == 2)
    check(nextCallback.events().isEmpty())
}

private fun testSubmitThrowingReportsFailureAndFreesSlot() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitError = RuntimeException("submit failed")
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startCapture(callback)
    check(processor.submitCount == 1)
    check(callback.events() == listOf(RecordedEvent.Failed(id)))

    processor.submitError = null
    processor.submitResult = 3
    val nextCallback = RecordingCaptureCallback()
    val nextId = lifecycle.startCapture(nextCallback)
    check(nextId > id)
    check(processor.submitCount == 2)
    check(nextCallback.events().isEmpty())
}

private fun testRequestIdentityEqualityAndImmutability() {
    val key = requestKey("key")
    val targets = mutableListOf(1, 2)
    val parameters = mutableMapOf<CaptureRequest.Key<*>, Any>(key to "value")
    val first = OnePlusRequest(targets, CameraDevice.TEMPLATE_PREVIEW, parameters)
    val second = OnePlusRequest(
        listOf(1, 2),
        CameraDevice.TEMPLATE_PREVIEW,
        mapOf<CaptureRequest.Key<*>, Any>(key to "value")
    )
    check(first != second)
    check(first == first)
    check(first.hashCode() == first.hashCode())
    check(first.getTargetOutputConfigIds() == listOf(1, 2))
    check(first.getTemplateId() == CameraDevice.TEMPLATE_PREVIEW)
    check(first.getParameters()[key] == "value")
    check(first.toString().contains("targets=2"))
    check(first.toString().contains("parameters=1"))
    check(!first.toString().contains("value"))

    targets.add(3)
    parameters[key] = "changed"
    check(first.getTargetOutputConfigIds() == listOf(1, 2))
    check(first.getParameters()[key] == "value")

    @Suppress("UNCHECKED_CAST")
    val mutableTargets = first.getTargetOutputConfigIds() as MutableList<Int>
    var targetsThrew = false
    try {
        mutableTargets.add(4)
    } catch (_: UnsupportedOperationException) {
        targetsThrew = true
    }
    check(targetsThrew)

    @Suppress("UNCHECKED_CAST")
    val mutableParameters =
        first.getParameters() as MutableMap<CaptureRequest.Key<*>, Any>
    var parametersThrew = false
    try {
        mutableParameters[key] = 5
    } catch (_: UnsupportedOperationException) {
        parametersThrew = true
    }
    check(parametersThrew)
}

private fun testSequenceIdsPositiveUniqueNeverReused() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 1
    lifecycle.onCaptureSessionStart(processor)
    val ids = mutableSetOf<Int>()

    val firstId = lifecycle.startCapture(RecordingCaptureCallback())
    ids.add(firstId)
    val busyId = lifecycle.startCapture(RecordingCaptureCallback())
    ids.add(busyId)
    check(busyId > firstId)
    processor.lastSubmitCallback().onCaptureSequenceCompleted(1, 0L)
    val thirdId = lifecycle.startCapture(RecordingCaptureCallback())
    ids.add(thirdId)
    check(thirdId > busyId)
    lifecycle.onCaptureSessionEnd()
    val afterEndId = lifecycle.startCapture(RecordingCaptureCallback())
    ids.add(afterEndId)
    check(afterEndId > thirdId)
    lifecycle.deInitSession()
    lifecycle.initSession(
        "0",
        FakeSurfaceConfig(
            FakeOutputSurface(Surface("preview")),
            FakeOutputSurface(Surface("capture")),
            FakeOutputSurface(Surface("analysis"))
        ),
        emptyMap()
    )
    lifecycle.onCaptureSessionStart(FakeRequestProcessor())
    val afterDeInitId = lifecycle.startCapture(RecordingCaptureCallback())
    ids.add(afterDeInitId)
    check(afterDeInitId > afterEndId)
    check(ids.all { it > 0 })
    check(ids.size == 5)
}

private fun testFrameworkSequenceIdMapClearedBetweenSessions() {
    val lifecycle = configuredLifecycle()
    val firstProcessor = FakeRequestProcessor()
    firstProcessor.submitResult = 5
    lifecycle.onCaptureSessionStart(firstProcessor)
    val firstCallback = RecordingCaptureCallback()
    val firstId = lifecycle.startCapture(firstCallback)
    lifecycle.onCaptureSessionEnd()
    check(firstCallback.events() == listOf(RecordedEvent.SequenceAborted(firstId)))

    val secondProcessor = FakeRequestProcessor()
    secondProcessor.submitResult = 5
    lifecycle.onCaptureSessionStart(secondProcessor)
    val secondCallback = RecordingCaptureCallback()
    val secondId = lifecycle.startCapture(secondCallback)
    check(secondId > firstId)
    secondProcessor.lastSubmitCallback().onCaptureSequenceCompleted(5, 100L)
    check(secondCallback.events() == listOf(
        RecordedEvent.Failed(secondId),
        RecordedEvent.SequenceCompleted(secondId)
    ))
    check(firstCallback.events() == listOf(RecordedEvent.SequenceAborted(firstId)))
}

fun sessionLifecycleRequestCases(): List<Pair<String, () -> Unit>> = listOf(
    "repeatingTargetsPreviewAnalysisAndTemplate" to
        ::testRepeatingTargetsPreviewAnalysisAndTemplate,
    "repeatingNoTargetsRejects" to ::testRepeatingNoTargetsRejects,
    "stillTargetsImageCaptureAndTemplate" to
        ::testStillTargetsImageCaptureAndTemplate,
    "postviewWithoutPostviewRejectsAndNeverDowngrades" to
        ::testPostviewWithoutPostviewRejectsAndNeverDowngrades,
    "postviewTargetsCaptureAndPostview" to ::testPostviewTargetsCaptureAndPostview,
    "stillDoesNotRequireRepeating" to ::testStillDoesNotRequireRepeating,
    "secondStillRejectsAndPreservesFirst" to ::testSecondStillRejectsAndPreservesFirst,
    "twoThreadConcurrentStartCaptureExactlyOneSubmit" to
        ::testTwoThreadConcurrentStartCaptureExactlyOneSubmit,
    "secondRepeatingRejects" to ::testSecondRepeatingRejects,
    "submitMinusOneReportsFailureAndFreesSlot" to
        ::testSubmitMinusOneReportsFailureAndFreesSlot,
    "submitThrowingReportsFailureAndFreesSlot" to
        ::testSubmitThrowingReportsFailureAndFreesSlot,
    "requestIdentityEqualityAndImmutability" to
        ::testRequestIdentityEqualityAndImmutability,
    "sequenceIdsPositiveUniqueNeverReused" to
        ::testSequenceIdsPositiveUniqueNeverReused,
    "frameworkSequenceIdMapClearedBetweenSessions" to
        ::testFrameworkSequenceIdMapClearedBetweenSessions
)
