/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl

import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CaptureFailure
import android.hardware.camera2.CaptureResult
import androidx.camera.extensions.impl.advanced.OnePlusRequest
import androidx.camera.extensions.impl.advanced.RequestProcessorImpl
import androidx.camera.extensions.impl.advanced.SessionLifecycle
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference

private data class ActiveRequest(
    val id: Int,
    val request: RequestProcessorImpl.Request,
    val callback: RequestProcessorImpl.Callback
)

private fun startStill(
    lifecycle: SessionLifecycle,
    processor: FakeRequestProcessor,
    callback: RecordingCaptureCallback
): ActiveRequest {
    val id = lifecycle.startCapture(callback)
    return ActiveRequest(id, processor.lastSubmitted(), processor.lastSubmitCallback())
}

private fun startRepeating(
    lifecycle: SessionLifecycle,
    processor: FakeRequestProcessor,
    callback: RecordingCaptureCallback
): ActiveRequest {
    val id = lifecycle.startRepeating(callback)
    return ActiveRequest(id, processor.lastRepeating(), processor.lastRepeatingCallback())
}

private fun callbackKey(name: String): CaptureResult.Key<Int> = CaptureResult.Key(name)

private fun testHappyCallbackOrder() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 7
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)
    val timestamp = 1000L
    val resultKey = callbackKey("jpeg.quality")
    val nullKey = callbackKey("null")
    val total = captureMap(timestamp = timestamp, resultKey to 95, nullKey to null)

    active.callback.onCaptureStarted(active.request, 1L, timestamp)
    active.callback.onCaptureProgressed(active.request, CaptureResult())
    active.callback.onCaptureCompleted(active.request, total)
    active.callback.onCaptureSequenceCompleted(7, 1L)

    check(callback.events() == listOf(
        RecordedEvent.Started(active.id, timestamp),
        RecordedEvent.ProcessStarted(active.id),
        RecordedEvent.Completed(
            timestamp,
            active.id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to timestamp,
                resultKey to 95
            )
        ),
        RecordedEvent.SequenceCompleted(active.id)
    ))
}

private fun testCompletedWithoutStartedDoesNotFabricateStarted() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 8
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)
    val timestamp = 200L
    val resultKey = callbackKey("value")

    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = timestamp, resultKey to 5)
    )

    check(callback.events() == listOf(
        RecordedEvent.ProcessStarted(active.id),
        RecordedEvent.Completed(
            timestamp,
            active.id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to timestamp,
                resultKey to 5
            )
        )
    ))
}

private fun testDuplicateStartedAndCompletedDeduped() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 9
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)
    val timestamp = 300L
    val resultKey = callbackKey("value")
    val total = captureMap(timestamp = timestamp, resultKey to 6)

    active.callback.onCaptureStarted(active.request, 1L, timestamp)
    active.callback.onCaptureStarted(active.request, 2L, timestamp + 1)
    active.callback.onCaptureCompleted(active.request, total)
    active.callback.onCaptureCompleted(active.request, total)
    active.callback.onCaptureSequenceCompleted(9, 2L)

    check(callback.events() == listOf(
        RecordedEvent.Started(active.id, timestamp),
        RecordedEvent.ProcessStarted(active.id),
        RecordedEvent.Completed(
            timestamp,
            active.id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to timestamp,
                resultKey to 6
            )
        ),
        RecordedEvent.SequenceCompleted(active.id)
    ))
}

private fun testProgressedEmitsNothing() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 10
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)

    active.callback.onCaptureProgressed(active.request, CaptureResult())
    active.callback.onCaptureProgressed(active.request, CaptureResult())

    check(callback.events().isEmpty())
}

private fun testZeroFrameSequenceCompletedEmitsFailedThenCompleted() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 11
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)

    active.callback.onCaptureSequenceCompleted(11, 0L)

    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.SequenceCompleted(active.id)
    ))
}

private fun testFailureThenSequenceCompletedForwardsBothWithoutCompleted() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 12
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)

    active.callback.onCaptureFailed(active.request, CaptureFailure(1, 10L))
    check(callback.events() == listOf(RecordedEvent.Failed(active.id)))
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = 400L, callbackKey("value") to 1)
    )
    check(callback.events() == listOf(RecordedEvent.Failed(active.id)))
    active.callback.onCaptureSequenceCompleted(12, 10L)

    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.SequenceCompleted(active.id)
    ))
}

private fun testBufferLostOnStillCaptureStreamFailsOnceAndSuppressesCompleted() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 13
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)

    active.callback.onCaptureBufferLost(active.request, 50L, 1)
    active.callback.onCaptureBufferLost(active.request, 51L, 1)
    check(callback.events() == listOf(RecordedEvent.Failed(active.id)))
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = 500L, callbackKey("value") to 1)
    )
    check(callback.events() == listOf(RecordedEvent.Failed(active.id)))
    active.callback.onCaptureSequenceCompleted(13, 52L)

    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.SequenceCompleted(active.id)
    ))
}

private fun testAbortedAfterFailureForwardsAborted() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 14
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)

    active.callback.onCaptureFailed(active.request, CaptureFailure(2, 60L))
    active.callback.onCaptureSequenceAborted(14)

    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.SequenceAborted(active.id)
    ))
}

private fun testUnknownAndStaleRequestsEmitNothing() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 15
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)
    val unknown = OnePlusRequest(
        listOf(1),
        CameraDevice.TEMPLATE_STILL_CAPTURE,
        emptyMap()
    )

    active.callback.onCaptureStarted(unknown, 0L, 10L)
    active.callback.onCaptureProgressed(unknown, CaptureResult())
    active.callback.onCaptureCompleted(
        unknown,
        captureMap(timestamp = 10L, callbackKey("value") to 1)
    )
    active.callback.onCaptureFailed(unknown, CaptureFailure())
    active.callback.onCaptureBufferLost(unknown, 0L, 1)
    active.callback.onCaptureStarted(null, 0L, 10L)
    active.callback.onCaptureCompleted(
        null,
        captureMap(timestamp = 10L, callbackKey("value") to 1)
    )
    active.callback.onCaptureFailed(null, CaptureFailure())
    active.callback.onCaptureBufferLost(null, 0L, 1)
    active.callback.onCaptureCompleted(active.request, null)
    check(callback.events().isEmpty())

    active.callback.onCaptureSequenceCompleted(15, 0L)
    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.SequenceCompleted(active.id)
    ))
    active.callback.onCaptureStarted(active.request, 0L, 10L)
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = 10L, callbackKey("value") to 1)
    )
    active.callback.onCaptureFailed(active.request, CaptureFailure())
    active.callback.onCaptureBufferLost(active.request, 0L, 1)
    active.callback.onCaptureSequenceCompleted(15, 5L)
    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.SequenceCompleted(active.id)
    ))
}

private fun testCallbacksAfterDeInitIgnored() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 16
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)
    lifecycle.deInitSession()
    check(callback.events() == listOf(RecordedEvent.SequenceAborted(active.id)))

    active.callback.onCaptureStarted(active.request, 0L, 10L)
    active.callback.onCaptureProgressed(active.request, CaptureResult())
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = 10L, callbackKey("value") to 1)
    )
    active.callback.onCaptureFailed(active.request, CaptureFailure())
    active.callback.onCaptureBufferLost(active.request, 0L, 1)
    active.callback.onCaptureSequenceCompleted(16, 1L)
    active.callback.onCaptureSequenceAborted(16)
    check(callback.events() == listOf(RecordedEvent.SequenceAborted(active.id)))
}

private fun testSynchronousCallbacksBeforeSubmitReturnsOrdered() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    val resultKey = callbackKey("value")
    processor.submitHandler = { request, frameworkCallback ->
        frameworkCallback.onCaptureStarted(request, 0L, 700L)
        frameworkCallback.onCaptureCompleted(
            request,
            captureMap(timestamp = 700L, resultKey to 8)
        )
        frameworkCallback.onCaptureSequenceCompleted(7, 1L)
        7
    }
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startCapture(callback)

    check(callback.events() == listOf(
        RecordedEvent.Started(id, 700L),
        RecordedEvent.ProcessStarted(id),
        RecordedEvent.Completed(
            700L,
            id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to 700L,
                resultKey to 8
            )
        ),
        RecordedEvent.SequenceCompleted(id)
    ))
}

private fun testStartedAfterSequenceCompletedIgnored() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 17
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)
    active.callback.onCaptureSequenceCompleted(17, 0L)
    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.SequenceCompleted(active.id)
    ))
    active.callback.onCaptureStarted(active.request, 0L, 123L)
    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.SequenceCompleted(active.id)
    ))
}

private fun testEventsFromOtherThreadsSerializedInAcceptOrder() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.repeatingResult = 10
    processor.submitResult = 20
    lifecycle.onCaptureSessionStart(processor)
    val firstEntered = CountDownLatch(1)
    val releaseFirst = CountDownLatch(1)
    val blocked = AtomicBoolean(false)
    val callback = RecordingCaptureCallback { event ->
        if (event is RecordedEvent.Started && blocked.compareAndSet(false, true)) {
            firstEntered.countDown()
            releaseFirst.await(5, TimeUnit.SECONDS)
        }
    }
    val repeatingActive = startRepeating(lifecycle, processor, callback)
    val stillActive = startStill(lifecycle, processor, callback)
    val errors = ConcurrentLinkedQueue<Throwable>()
    val secondDone = CountDownLatch(1)

    val firstThread = Thread {
        try {
            repeatingActive.callback.onCaptureStarted(
                repeatingActive.request,
                0L,
                100L
            )
        } catch (t: Throwable) {
            errors.add(t)
        }
    }
    firstThread.start()
    check(firstEntered.await(5, TimeUnit.SECONDS))

    val secondThread = Thread {
        try {
            stillActive.callback.onCaptureStarted(stillActive.request, 0L, 200L)
        } catch (t: Throwable) {
            errors.add(t)
        } finally {
            secondDone.countDown()
        }
    }
    secondThread.start()
    check(secondDone.await(5, TimeUnit.SECONDS))
    releaseFirst.countDown()
    firstThread.join(5000)
    secondThread.join(5000)

    check(errors.isEmpty())
    check(!firstThread.isAlive)
    check(!secondThread.isAlive)
    check(callback.maxConcurrency() == 1)
    check(callback.events() == listOf(
        RecordedEvent.Started(repeatingActive.id, 100L),
        RecordedEvent.Started(stillActive.id, 200L)
    ))
}

private fun testReentrantStopRepeatingFromCallbackNoDeadlock() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.repeatingResult = 10
    lifecycle.onCaptureSessionStart(processor)
    val stopped = AtomicBoolean(false)
    val resultKey = callbackKey("value")
    val callback = RecordingCaptureCallback { event ->
        if (event is RecordedEvent.ProcessStarted &&
            stopped.compareAndSet(false, true)
        ) {
            lifecycle.stopRepeating()
        }
    }
    val active = startRepeating(lifecycle, processor, callback)
    val error = AtomicReference<Throwable?>(null)
    val thread = Thread {
        try {
            active.callback.onCaptureCompleted(
                active.request,
                captureMap(timestamp = 900L, resultKey to 1)
            )
        } catch (t: Throwable) {
            error.set(t)
        }
    }
    thread.start()
    thread.join(5000)

    check(!thread.isAlive)
    check(error.get() == null)
    check(processor.stopRepeatingCount == 1)
    check(callback.events() == listOf(
        RecordedEvent.ProcessStarted(active.id),
        RecordedEvent.Completed(
            900L,
            active.id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to 900L,
                resultKey to 1
            )
        )
    ))
}

private fun testInterleavedRepeatingAndStillRouteByRequestIdentity() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.repeatingResult = 10
    processor.submitResult = 20
    lifecycle.onCaptureSessionStart(processor)
    val repeatingCallback = RecordingCaptureCallback()
    val stillCallback = RecordingCaptureCallback()
    val repeatingActive = startRepeating(lifecycle, processor, repeatingCallback)
    val stillActive = startStill(lifecycle, processor, stillCallback)
    check(repeatingActive.id != stillActive.id)
    check(repeatingActive.request !== stillActive.request)

    repeatingActive.callback.onCaptureStarted(stillActive.request, 0L, 111L)
    repeatingActive.callback.onCaptureStarted(repeatingActive.request, 0L, 222L)

    check(stillCallback.events() == listOf(
        RecordedEvent.Started(stillActive.id, 111L)
    ))
    check(repeatingCallback.events() == listOf(
        RecordedEvent.Started(repeatingActive.id, 222L)
    ))
}

private fun testSessionEndAbortsPendingStillAndDropsRepeating() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.repeatingResult = 10
    processor.submitResult = 20
    lifecycle.onCaptureSessionStart(processor)
    val repeatingCallback = RecordingCaptureCallback()
    val stillCallback = RecordingCaptureCallback()
    val repeatingActive = startRepeating(lifecycle, processor, repeatingCallback)
    val stillActive = startStill(lifecycle, processor, stillCallback)

    lifecycle.onCaptureSessionEnd()
    check(lifecycle.stateSnapshot == SessionLifecycle.State.ENDED)
    check(repeatingCallback.events().isEmpty())
    check(stillCallback.events() == listOf(
        RecordedEvent.SequenceAborted(stillActive.id)
    ))
    check(processor.stopRepeatingCount == 0)
    repeatingActive.callback.onCaptureStarted(repeatingActive.request, 0L, 1L)
    stillActive.callback.onCaptureStarted(stillActive.request, 0L, 1L)
    check(repeatingCallback.events().isEmpty())
    check(stillCallback.events() == listOf(
        RecordedEvent.SequenceAborted(stillActive.id)
    ))
}

private fun testRepeatingForwardsEveryFrameStartedAndCompleted() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.repeatingResult = 10
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startRepeating(lifecycle, processor, callback)
    val resultKey = callbackKey("value")
    val t1 = 1000L
    val t2 = 2000L
    val t3 = 3000L

    active.callback.onCaptureStarted(active.request, 1L, t1)
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = t1, resultKey to 1)
    )
    active.callback.onCaptureStarted(active.request, 2L, t2)
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = t2, resultKey to 2)
    )
    active.callback.onCaptureStarted(active.request, 3L, t3)
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = t3, resultKey to 3)
    )
    active.callback.onCaptureSequenceCompleted(10, 3L)

    val events = callback.events()
    check(events == listOf(
        RecordedEvent.Started(active.id, t1),
        RecordedEvent.ProcessStarted(active.id),
        RecordedEvent.Completed(
            t1,
            active.id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to t1,
                resultKey to 1
            )
        ),
        RecordedEvent.Started(active.id, t2),
        RecordedEvent.Completed(
            t2,
            active.id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to t2,
                resultKey to 2
            )
        ),
        RecordedEvent.Started(active.id, t3),
        RecordedEvent.Completed(
            t3,
            active.id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to t3,
                resultKey to 3
            )
        ),
        RecordedEvent.SequenceCompleted(active.id)
    ))
    check(events.count { it is RecordedEvent.ProcessStarted } == 1)
}

private fun testRepeatingFailureForwardedPerEventAndRepeatingContinues() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.repeatingResult = 10
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startRepeating(lifecycle, processor, callback)
    val resultKey = callbackKey("value")

    active.callback.onCaptureFailed(active.request, CaptureFailure(1, 5L))
    active.callback.onCaptureFailed(active.request, CaptureFailure(2, 6L))
    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.Failed(active.id)
    ))
    check(processor.stopRepeatingCount == 0)
    val secondCallback = RecordingCaptureCallback()
    val secondId = lifecycle.startRepeating(secondCallback)
    check(secondId > active.id)
    check(secondCallback.events() == listOf(RecordedEvent.Failed(secondId)))
    check(processor.repeatingCount == 1)

    active.callback.onCaptureStarted(active.request, 3L, 777L)
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = 777L, resultKey to 3)
    )
    check(callback.events() == listOf(
        RecordedEvent.Failed(active.id),
        RecordedEvent.Failed(active.id),
        RecordedEvent.Started(active.id, 777L),
        RecordedEvent.ProcessStarted(active.id),
        RecordedEvent.Completed(
            777L,
            active.id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to 777L,
                resultKey to 3
            )
        )
    ))
    active.callback.onCaptureSequenceCompleted(10, 1L)
    check(callback.events().last() == RecordedEvent.SequenceCompleted(active.id))
}

private fun testRepeatingBufferLostLoggedWithoutStoppingRepeating() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.repeatingResult = 10
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startRepeating(lifecycle, processor, callback)

    active.callback.onCaptureBufferLost(active.request, 1L, 0)
    active.callback.onCaptureBufferLost(active.request, 2L, 2)
    check(callback.events().isEmpty())
    check(processor.stopRepeatingCount == 0)
    val secondCallback = RecordingCaptureCallback()
    val secondId = lifecycle.startRepeating(secondCallback)
    check(secondId > active.id)
    check(secondCallback.events() == listOf(RecordedEvent.Failed(secondId)))
    check(processor.repeatingCount == 1)
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = 800L, callbackKey("value") to 1)
    )
    check(callback.events().first() == RecordedEvent.ProcessStarted(active.id))
}

private fun testBufferLostOnPreviewDoesNotFailStill() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 20
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val active = startStill(lifecycle, processor, callback)
    val resultKey = callbackKey("value")

    active.callback.onCaptureBufferLost(active.request, 1L, 0)
    check(callback.events().isEmpty())
    active.callback.onCaptureCompleted(
        active.request,
        captureMap(timestamp = 900L, resultKey to 1)
    )
    check(callback.events() == listOf(
        RecordedEvent.ProcessStarted(active.id),
        RecordedEvent.Completed(
            900L,
            active.id,
            mapOf<CaptureResult.Key<*>, Any>(
                CaptureResult.SENSOR_TIMESTAMP to 900L,
                resultKey to 1
            )
        )
    ))
}

private fun testTeardownDuringSetRepeatingDropsRepeating() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.repeatingHandler = { _, _ ->
        lifecycle.onCaptureSessionEnd()
        10
    }
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    lifecycle.startRepeating(callback)

    check(lifecycle.stateSnapshot == SessionLifecycle.State.ENDED)
    processor.lastRepeatingCallback().onCaptureSequenceCompleted(10, 1L)
    check(callback.events().isEmpty())
}

private fun testTeardownDuringSubmitRemovesEntryAndIgnoresFrameworkId() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitHandler = { request, frameworkCallback ->
        frameworkCallback.onCaptureStarted(request, 0L, 100L)
        frameworkCallback.onCaptureSequenceCompleted(7, 0L)
        lifecycle.onCaptureSessionEnd()
        7
    }
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val id = lifecycle.startCapture(callback)

    check(lifecycle.stateSnapshot == SessionLifecycle.State.ENDED)
    check(callback.events() == listOf(
        RecordedEvent.Started(id, 100L),
        RecordedEvent.SequenceAborted(id)
    ))
    val frameworkCallback = processor.lastSubmitCallback()
    frameworkCallback.onCaptureStarted(processor.lastSubmitted(), 0L, 1L)
    frameworkCallback.onCaptureSequenceCompleted(7, 1L)
    check(callback.events() == listOf(
        RecordedEvent.Started(id, 100L),
        RecordedEvent.SequenceAborted(id)
    ))
}

private fun testSynchronousFailureDuringSubmitForwardedAndSlotReleased() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitHandler = { request, frameworkCallback ->
        frameworkCallback.onCaptureFailed(request, CaptureFailure(3, 1L))
        7
    }
    lifecycle.onCaptureSessionStart(processor)
    val callback = RecordingCaptureCallback()
    val firstId = lifecycle.startCapture(callback)
    check(callback.events() == listOf(RecordedEvent.Failed(firstId)))

    processor.submitHandler = null
    processor.submitResult = 8
    val secondCallback = RecordingCaptureCallback()
    val secondId = lifecycle.startCapture(secondCallback)
    check(secondId > firstId)
    check(processor.submitCount == 2)
    check(secondCallback.events().isEmpty())

    val secondLifecycle = configuredLifecycle()
    val secondProcessor = FakeRequestProcessor()
    secondProcessor.submitHandler = { request, frameworkCallback ->
        frameworkCallback.onCaptureFailed(request, CaptureFailure(4, 2L))
        -1
    }
    secondLifecycle.onCaptureSessionStart(secondProcessor)
    val thirdCallback = RecordingCaptureCallback()
    val thirdId = secondLifecycle.startCapture(thirdCallback)
    check(thirdCallback.events() == listOf(RecordedEvent.Failed(thirdId)))
    secondProcessor.submitHandler = null
    secondProcessor.submitResult = 9
    val fourthCallback = RecordingCaptureCallback()
    val fourthId = secondLifecycle.startCapture(fourthCallback)
    check(fourthId > thirdId)
    check(secondProcessor.submitCount == 2)
}

private fun testNewStillAllowedAfterFailureBeforeSequenceCompleted() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 10
    lifecycle.onCaptureSessionStart(processor)
    val firstCallback = RecordingCaptureCallback()
    val first = startStill(lifecycle, processor, firstCallback)
    first.callback.onCaptureFailed(first.request, CaptureFailure(1, 1L))
    check(firstCallback.events() == listOf(RecordedEvent.Failed(first.id)))

    processor.submitResult = 20
    val secondCallback = RecordingCaptureCallback()
    val second = startStill(lifecycle, processor, secondCallback)
    check(second.id > first.id)
    check(processor.submitCount == 2)
    check(secondCallback.events().isEmpty())

    first.callback.onCaptureSequenceCompleted(10, 5L)
    check(firstCallback.events() == listOf(
        RecordedEvent.Failed(first.id),
        RecordedEvent.SequenceCompleted(first.id)
    ))
    check(secondCallback.events().isEmpty())
}

private fun testAbortCaptureOfFailedStillDoesNotAbortNewerCapture() {
    val lifecycle = configuredLifecycle()
    val processor = FakeRequestProcessor()
    processor.submitResult = 10
    lifecycle.onCaptureSessionStart(processor)
    val firstCallback = RecordingCaptureCallback()
    val first = startStill(lifecycle, processor, firstCallback)
    first.callback.onCaptureFailed(first.request, CaptureFailure(1, 1L))
    check(firstCallback.events() == listOf(RecordedEvent.Failed(first.id)))

    processor.submitResult = 20
    val secondCallback = RecordingCaptureCallback()
    val second = startStill(lifecycle, processor, secondCallback)
    check(second.id > first.id)
    check(processor.submitCount == 2)

    lifecycle.abortCapture(first.id)
    check(processor.abortCapturesCount == 0)
    check(processor.stopRepeatingCount == 0)
    check(secondCallback.events().isEmpty())

    lifecycle.abortCapture(second.id)
    check(processor.abortCapturesCount == 1)
    check(secondCallback.events().isEmpty())
}

fun sessionLifecycleCallbackCases(): List<Pair<String, () -> Unit>> = listOf(
    "happyCallbackOrder" to ::testHappyCallbackOrder,
    "completedWithoutStartedDoesNotFabricateStarted" to
        ::testCompletedWithoutStartedDoesNotFabricateStarted,
    "duplicateStartedAndCompletedDeduped" to
        ::testDuplicateStartedAndCompletedDeduped,
    "progressedEmitsNothing" to ::testProgressedEmitsNothing,
    "zeroFrameSequenceCompletedEmitsFailedThenCompleted" to
        ::testZeroFrameSequenceCompletedEmitsFailedThenCompleted,
    "failureThenSequenceCompletedForwardsBothWithoutCompleted" to
        ::testFailureThenSequenceCompletedForwardsBothWithoutCompleted,
    "bufferLostOnStillCaptureStreamFailsOnceAndSuppressesCompleted" to
        ::testBufferLostOnStillCaptureStreamFailsOnceAndSuppressesCompleted,
    "abortedAfterFailureForwardsAborted" to
        ::testAbortedAfterFailureForwardsAborted,
    "unknownAndStaleRequestsEmitNothing" to
        ::testUnknownAndStaleRequestsEmitNothing,
    "callbacksAfterDeInitIgnored" to ::testCallbacksAfterDeInitIgnored,
    "synchronousCallbacksBeforeSubmitReturnsOrdered" to
        ::testSynchronousCallbacksBeforeSubmitReturnsOrdered,
    "startedAfterSequenceCompletedIgnored" to
        ::testStartedAfterSequenceCompletedIgnored,
    "eventsFromOtherThreadsSerializedInAcceptOrder" to
        ::testEventsFromOtherThreadsSerializedInAcceptOrder,
    "reentrantStopRepeatingFromCallbackNoDeadlock" to
        ::testReentrantStopRepeatingFromCallbackNoDeadlock,
    "interleavedRepeatingAndStillRouteByRequestIdentity" to
        ::testInterleavedRepeatingAndStillRouteByRequestIdentity,
    "sessionEndAbortsPendingStillAndDropsRepeating" to
        ::testSessionEndAbortsPendingStillAndDropsRepeating,
    "repeatingForwardsEveryFrameStartedAndCompleted" to
        ::testRepeatingForwardsEveryFrameStartedAndCompleted,
    "repeatingFailureForwardedPerEventAndRepeatingContinues" to
        ::testRepeatingFailureForwardedPerEventAndRepeatingContinues,
    "repeatingBufferLostLoggedWithoutStoppingRepeating" to
        ::testRepeatingBufferLostLoggedWithoutStoppingRepeating,
    "bufferLostOnPreviewDoesNotFailStill" to
        ::testBufferLostOnPreviewDoesNotFailStill,
    "teardownDuringSetRepeatingDropsRepeating" to
        ::testTeardownDuringSetRepeatingDropsRepeating,
    "teardownDuringSubmitRemovesEntryAndIgnoresFrameworkId" to
        ::testTeardownDuringSubmitRemovesEntryAndIgnoresFrameworkId,
    "synchronousFailureDuringSubmitForwardedAndSlotReleased" to
        ::testSynchronousFailureDuringSubmitForwardedAndSlotReleased,
    "newStillAllowedAfterFailureBeforeSequenceCompleted" to
        ::testNewStillAllowedAfterFailureBeforeSequenceCompleted,
    "abortCaptureOfFailedStillDoesNotAbortNewerCapture" to
        ::testAbortCaptureOfFailedStillDoesNotAbortNewerCapture
)
