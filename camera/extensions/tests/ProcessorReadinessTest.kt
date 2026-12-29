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
import java.util.concurrent.CompletableFuture
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executor
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicReference
import org.lineageos.opcamera.client.ProcessingSelfCheckFrame
import org.lineageos.opcamera.client.ProcessingSessionClient
import org.lineageos.opcamera.client.ProcessorConnection
import org.lineageos.opcamera.processor.IOpCameraProcessor

private const val PROXY_PACKAGE = "com.android.cameraextensions"

private class FakeProbe(
    private val throwOnProbe: Boolean = false
) : ReadinessProbe {
    var started = 0
    var closeCount = 0
    var callback: ReadinessProbe.Callback? = null

    override fun probe(callback: ReadinessProbe.Callback) {
        if (throwOnProbe) {
            throw IllegalStateException("probe failed")
        }
        started += 1
        this.callback = callback
    }

    override fun close() {
        closeCount += 1
    }

    fun result(apiVersion: Int, loaderStatus: Int) {
        checkNotNull(callback).onResult(apiVersion, loaderStatus)
    }

    fun failure(reason: String) {
        checkNotNull(callback).onFailure(reason)
    }
}

private class ProbeFactory(
    private val throwOnProbe: Boolean = false
) {
    val probes = mutableListOf<FakeProbe>()
    val contexts = mutableListOf<Context>()

    fun create(context: Context): ReadinessProbe {
        contexts.add(context)
        val probe = FakeProbe(throwOnProbe)
        probes.add(probe)
        return probe
    }
}

private fun newCoordinator(factory: ProbeFactory): ProcessorReadinessCoordinator =
    ProcessorReadinessCoordinator(factory::create)

private fun proxyContext(application: Context? = null): Context =
    Context(packageName = PROXY_PACKAGE, applicationContext = application)

private fun testStartRejectsInvalidContexts() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    coordinator.start(null)
    coordinator.start(Context(packageName = "org.lineageos.aperture"))
    coordinator.start(Context(packageName = "androidx.camera.extensions.impl"))
    check(factory.probes.isEmpty())
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
}

private fun testStartUsesApplicationContextAndSingleProbe() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val application = Context(packageName = PROXY_PACKAGE)
    val context = proxyContext(application)
    coordinator.start(context)
    coordinator.start(context)
    check(factory.probes.size == 1)
    check(factory.contexts.single() === application)
    check(factory.probes.single().started == 1)
    val snapshot = coordinator.snapshot()
    check(snapshot.generation == 1L)
    check(snapshot.state == ProcessorReadinessCoordinator.State.PROBING)
}

private fun testReadyStatus() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    coordinator.start(proxyContext())
    factory.probes.single().result(1, IOpCameraProcessor.STATUS_READY)
    val snapshot = coordinator.snapshot()
    check(snapshot.state == ProcessorReadinessCoordinator.State.READY)
    check(snapshot.apiVersion == 1)
    check(snapshot.loaderStatus == IOpCameraProcessor.STATUS_READY)
    check(snapshot.failure == null)
    check(factory.probes.single().closeCount == 1)
}

private fun testTerminalLoaderStatusesAreFailures() {
    for (status in 2..5) {
        val factory = ProbeFactory()
        val coordinator = newCoordinator(factory)
        coordinator.start(proxyContext())
        factory.probes.single().result(1, status)
        val snapshot = coordinator.snapshot()
        check(snapshot.state == ProcessorReadinessCoordinator.State.FAILED)
        check(snapshot.apiVersion == 1)
        check(snapshot.loaderStatus == status)
        check(snapshot.failure == "LOADER_STATUS_$status")
        check(factory.probes.single().closeCount == 1)
    }
}

private fun testFailureReasonsAreDistinct() {
    for (reason in listOf("PERMISSION_DENIED", "TIMEOUT", "SERVICE_DIED")) {
        val factory = ProbeFactory()
        val coordinator = newCoordinator(factory)
        coordinator.start(proxyContext())
        factory.probes.single().failure(reason)
        val snapshot = coordinator.snapshot()
        check(snapshot.state == ProcessorReadinessCoordinator.State.FAILED)
        check(snapshot.apiVersion == null)
        check(snapshot.loaderStatus == null)
        check(snapshot.failure == reason)
        check(factory.probes.single().closeCount == 1)
    }
}

private fun testStopClosesAndResets() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    coordinator.start(proxyContext())
    coordinator.stop()
    val snapshot = coordinator.snapshot()
    check(snapshot.generation == 2L)
    check(snapshot.state == ProcessorReadinessCoordinator.State.IDLE)
    check(snapshot.apiVersion == null)
    check(snapshot.loaderStatus == null)
    check(snapshot.failure == null)
    check(factory.probes.single().closeCount == 1)
    coordinator.stop()
    check(factory.probes.single().closeCount == 1)
}

private fun testStaleCallbackAfterStopIsIgnored() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    coordinator.start(proxyContext())
    val probe = factory.probes.single()
    coordinator.stop()
    probe.result(1, IOpCameraProcessor.STATUS_READY)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
    check(probe.closeCount == 1)
}

private fun testReinitializationAndStaleGeneration() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    coordinator.start(proxyContext())
    val first = factory.probes[0]
    coordinator.stop()
    coordinator.start(proxyContext())
    val second = factory.probes[1]
    check(coordinator.snapshot().generation == 3L)
    first.result(1, IOpCameraProcessor.STATUS_READY)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.PROBING)
    second.result(1, IOpCameraProcessor.STATUS_READY)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.READY)
    check(first.closeCount == 1)
    check(second.closeCount == 1)
}

private fun testLateCallbackAfterCompletionIsIgnored() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    coordinator.start(proxyContext())
    val probe = factory.probes.single()
    probe.result(1, IOpCameraProcessor.STATUS_READY)
    probe.failure("LATE_FAILURE")
    val snapshot = coordinator.snapshot()
    check(snapshot.state == ProcessorReadinessCoordinator.State.READY)
    check(snapshot.failure == null)
    check(probe.closeCount == 1)
}

private fun testProbeExceptionFailsClosed() {
    val factory = ProbeFactory(throwOnProbe = true)
    val coordinator = newCoordinator(factory)
    coordinator.start(proxyContext())
    val snapshot = coordinator.snapshot()
    check(snapshot.state == ProcessorReadinessCoordinator.State.FAILED)
    check(snapshot.failure == "PROBE_ERROR")
    check(factory.probes.single().closeCount == 1)
}

private fun testProbeFactoryExceptionFailsClosed() {
    val coordinator = ProcessorReadinessCoordinator {
        throw IllegalStateException("factory failed")
    }

    coordinator.start(proxyContext())

    val snapshot = coordinator.snapshot()
    check(snapshot.state == ProcessorReadinessCoordinator.State.FAILED)
    check(snapshot.failure == "PROBE_ERROR")
    check(snapshot.apiVersion == null)
    check(snapshot.loaderStatus == null)

    coordinator.stop()
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
}

private fun testAndroidProbeCloseBeforeProbeDoesNotBind() {
    ProcessorConnection.reset()
    val probe = AndroidReadinessProbe(proxyContext())
    probe.close()
    probe.probe(object : ReadinessProbe.Callback {
        override fun onResult(apiVersion: Int, loaderStatus: Int) {
        }

        override fun onFailure(reason: String) {
        }
    })
    val connection = ProcessorConnection.instances.single()
    check(connection.closed)
    check(connection.bindCount == 0)
}

private fun resetReadinessSingleton() {
    ProcessorReadiness.stop()
    ProcessingSessionClient.reset()
    ProcessorConnection.reset()
}

private class InitializedCallback : InitializerImpl.OnExtensionsInitializedCallback {
    val success = AtomicInteger()
    val failure = AtomicInteger()

    override fun onSuccess() {
        success.incrementAndGet()
    }

    override fun onFailure(error: Int) {
        failure.incrementAndGet()
    }
}

private class DeinitializedCallback : InitializerImpl.OnExtensionsDeinitializedCallback {
    val success = AtomicInteger()
    val failure = AtomicInteger()

    override fun onSuccess() {
        success.incrementAndGet()
    }

    override fun onFailure(error: Int) {
        failure.incrementAndGet()
    }
}

private fun testInitializationWaitsForReady() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val attempt = coordinator.start(proxyContext())
    val observed = coordinator.observeInitialization(attempt, 5000L)
    check(!observed.isDone)
    check(factory.probes.single().started == 1)
    factory.probes.single().result(1, IOpCameraProcessor.STATUS_READY)
    check(observed.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.READY)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.READY)
    check(factory.probes.single().closeCount == 1)
}

private fun testInitializationReleasesOnTerminalLoaderFailure() {
    for (status in 2..5) {
        val factory = ProbeFactory()
        val coordinator = newCoordinator(factory)
        val attempt = coordinator.start(proxyContext())
        val observed = coordinator.observeInitialization(attempt, 5000L)
        factory.probes.single().result(1, status)
        check(observed.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.FAILED)
        val snapshot = coordinator.snapshot()
        check(snapshot.state == ProcessorReadinessCoordinator.State.FAILED)
        check(snapshot.failure == "LOADER_STATUS_$status")
    }
}

private fun testInitializationReleasesOnProbeFailureWithReason() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val attempt = coordinator.start(proxyContext())
    val observed = coordinator.observeInitialization(attempt, 5000L)
    factory.probes.single().failure("PERMISSION_DENIED")
    check(observed.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.FAILED)
    val snapshot = coordinator.snapshot()
    check(snapshot.state == ProcessorReadinessCoordinator.State.FAILED)
    check(snapshot.failure == "PERMISSION_DENIED")
    check(factory.probes.single().closeCount == 1)
}

private fun testInvalidContextCompletesSkippedWithoutBinding() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val nullAttempt = coordinator.start(null)
    check(nullAttempt.generation == 0L)
    check(nullAttempt.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.SKIPPED)
    val wrongAttempt = coordinator.start(Context(packageName = "org.lineageos.aperture"))
    check(wrongAttempt.generation == 0L)
    check(wrongAttempt.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.SKIPPED)
    check(factory.probes.isEmpty())
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)

    resetReadinessSingleton()
    try {
        val releases = AtomicInteger()
        ProcessorReadiness.startForInitialization(null, Runnable { releases.incrementAndGet() })
        ProcessorReadiness.startForInitialization(
            Context(packageName = "org.lineageos.aperture"),
            Runnable { releases.incrementAndGet() }
        )
        check(releases.get() == 2)
        check(ProcessorConnection.instances.isEmpty())
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
    } finally {
        ProcessorReadiness.stop()
    }
}

private fun testDuplicateInitSharesOneProbe() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val context = proxyContext()
    val first = coordinator.start(context)
    val second = coordinator.start(context)
    check(first === second)
    check(coordinator.snapshot().generation == 1L)
    check(factory.probes.size == 1)
    check(factory.probes.single().started == 1)
    check(!first.completion.isDone)
}

private fun testAfterReadyDoesNotRebindUntilDeinit() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val context = proxyContext()
    val first = coordinator.start(context)
    val probe = factory.probes.single()
    probe.result(1, IOpCameraProcessor.STATUS_READY)
    check(first.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.READY)
    val duplicate = coordinator.start(context)
    check(duplicate === first)
    check(factory.probes.size == 1)
    check(probe.started == 1)
    check(probe.closeCount == 1)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.READY)
    coordinator.stop()
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
    check(first.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.READY)
    val restarted = coordinator.start(context)
    check(restarted !== first)
    check(restarted.generation == 3L)
    check(factory.probes.size == 2)
    check(factory.probes[1].started == 1)
}

private fun testDeadlineDoesNotSetReady() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val attempt = coordinator.start(proxyContext())
    val probe = factory.probes.single()
    val observed = coordinator.observeInitialization(attempt, 10L)
    check(observed.get(2, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.DEADLINE)
    val snapshot = coordinator.snapshot()
    check(snapshot.state == ProcessorReadinessCoordinator.State.PROBING)
    check(probe.closeCount == 0)
    coordinator.stop()
    check(probe.closeCount == 1)
}

private fun testLateReadyAfterDeadlineDoesNotRedispatch() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val attempt = coordinator.start(proxyContext())
    val probe = factory.probes.single()
    val releases = AtomicInteger()
    val observed = coordinator.observeInitialization(attempt, 10L)
        .whenComplete { _, _ -> releases.incrementAndGet() }
    check(observed.get(2, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.DEADLINE)
    check(releases.get() == 1)
    probe.result(1, IOpCameraProcessor.STATUS_READY)
    check(releases.get() == 1)
    check(attempt.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.READY)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.READY)
}

private fun testDeinitImmediatelyClosesPendingProbe() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val attempt = coordinator.start(proxyContext())
    val probe = factory.probes.single()
    check(probe.closeCount == 0)
    coordinator.stop()
    check(probe.closeCount == 1)
    check(attempt.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.CANCELLED)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
    probe.result(1, IOpCameraProcessor.STATUS_READY)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
    check(probe.closeCount == 1)
}

private fun testDeinitInvalidatesOldGeneration() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val first = coordinator.start(proxyContext())
    val firstProbe = factory.probes.single()
    coordinator.stop()
    check(coordinator.snapshot().generation == 2L)
    check(first.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.CANCELLED)
    val second = coordinator.start(proxyContext())
    check(second.generation == 3L)
    val secondProbe = factory.probes[1]
    firstProbe.result(1, IOpCameraProcessor.STATUS_READY)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.PROBING)
    check(!second.completion.isDone)
    secondProbe.result(1, IOpCameraProcessor.STATUS_READY)
    check(second.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.READY)
    check(firstProbe.closeCount == 1)
    check(secondProbe.closeCount == 1)
}

private fun testFactoryFailureReleasesInitWithProbeError() {
    val coordinator = ProcessorReadinessCoordinator {
        throw IllegalStateException("factory failed")
    }
    val attempt = coordinator.start(proxyContext())
    check(attempt.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.FAILED)
    val observed = coordinator.observeInitialization(attempt, 5000L)
    check(observed.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.FAILED)
    val snapshot = coordinator.snapshot()
    check(snapshot.state == ProcessorReadinessCoordinator.State.FAILED)
    check(snapshot.failure == "PROBE_ERROR")
    check(snapshot.apiVersion == null)
    check(snapshot.loaderStatus == null)

    val nullCoordinator = ProcessorReadinessCoordinator { null }
    val nullAttempt = nullCoordinator.start(proxyContext())
    check(nullAttempt.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.FAILED)
    check(nullCoordinator.snapshot().state == ProcessorReadinessCoordinator.State.FAILED)
    check(nullCoordinator.snapshot().failure == "PROBE_ERROR")
}

private fun testProbeExceptionReleasesInitAndClosesOnce() {
    val factory = ProbeFactory(throwOnProbe = true)
    val coordinator = newCoordinator(factory)
    val attempt = coordinator.start(proxyContext())
    val probe = factory.probes.single()
    check(attempt.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.FAILED)
    check(coordinator.observeInitialization(attempt, 5000L).get(1, TimeUnit.SECONDS) ==
        ProcessorReadinessCoordinator.Outcome.FAILED)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.FAILED)
    check(coordinator.snapshot().failure == "PROBE_ERROR")
    check(probe.closeCount == 1)
    coordinator.stop()
    check(probe.closeCount == 1)
}

private fun testCompletionStopRaceAtMostOneTerminalSignal() {
    for (iteration in 0 until 32) {
        val factory = ProbeFactory()
        val coordinator = newCoordinator(factory)
        val attempt = coordinator.start(proxyContext())
        val probe = factory.probes.single()
        val signals = AtomicInteger()
        val completed = CompletableFuture<ProcessorReadinessCoordinator.Outcome>()
        attempt.completion.whenComplete { outcome, error ->
            if (error != null) {
                completed.completeExceptionally(error)
                return@whenComplete
            }
            val value = outcome ?: return@whenComplete
            signals.incrementAndGet()
            completed.complete(value)
        }
        val gate = CountDownLatch(1)
        val threadError = AtomicReference<Throwable?>()
        val resultThread = Thread {
            try {
                gate.await(1, TimeUnit.SECONDS)
                probe.result(1, IOpCameraProcessor.STATUS_READY)
            } catch (error: Throwable) {
                threadError.compareAndSet(null, error)
            }
        }
        val stopThread = Thread {
            try {
                gate.await(1, TimeUnit.SECONDS)
                coordinator.stop()
            } catch (error: Throwable) {
                threadError.compareAndSet(null, error)
            }
        }
        resultThread.start()
        stopThread.start()
        gate.countDown()
        resultThread.join(2000)
        stopThread.join(2000)
        check(!resultThread.isAlive)
        check(!stopThread.isAlive)
        check(threadError.get() == null)
        val outcome = completed.get(1, TimeUnit.SECONDS)
        check(
            outcome == ProcessorReadinessCoordinator.Outcome.READY ||
                outcome == ProcessorReadinessCoordinator.Outcome.CANCELLED
        )
        check(signals.get() == 1)
        check(probe.closeCount == 1)
        val snapshot = coordinator.snapshot()
        check(snapshot.state == ProcessorReadinessCoordinator.State.IDLE)
        check(snapshot.generation == 2L)
        probe.result(1, IOpCameraProcessor.STATUS_READY)
        check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
        check(signals.get() == 1)
        check(probe.closeCount == 1)
    }
}

private fun testNormalAvailabilityLifecycleReachesReadyBeforeStop() {
    resetReadinessSingleton()
    try {
        val releases = AtomicInteger()
        ProcessorReadiness.startForInitialization(proxyContext(), Runnable { releases.incrementAndGet() })
        val connection = ProcessorConnection.instances.single()
        check(connection.bindCount == 1)
        check(!connection.closed)
        check(releases.get() == 0)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(releases.get() == 1)
        check(connection.closed)
        val snapshot = ProcessorReadiness.snapshot()
        check(snapshot.state == ProcessorReadinessCoordinator.State.READY)
        check(snapshot.apiVersion == IOpCameraProcessor.API_VERSION)
        check(snapshot.loaderStatus == IOpCameraProcessor.STATUS_READY)
        ProcessorReadiness.stop()
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(releases.get() == 1)
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
    } finally {
        ProcessorReadiness.stop()
        ProcessorConnection.reset()
    }
}

private fun testDeadlineThenDeinitCancelsPendingProbe() {
    val factory = ProbeFactory()
    val coordinator = newCoordinator(factory)
    val attempt = coordinator.start(proxyContext())
    val probe = factory.probes.single()
    val observed = coordinator.observeInitialization(attempt, 10L)
    check(observed.get(2, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.DEADLINE)
    check(probe.closeCount == 0)
    coordinator.stop()
    check(probe.closeCount == 1)
    check(attempt.completion.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.CANCELLED)
    check(observed.get(1, TimeUnit.SECONDS) == ProcessorReadinessCoordinator.Outcome.DEADLINE)
    check(coordinator.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
}

private fun testInitializationDeadlineDoesNotSetReadyAndLateReadyDoesNotRedispatch() {
    resetReadinessSingleton()
    try {
        val releases = AtomicInteger()
        val released = CountDownLatch(1)
        ProcessorReadiness.startForInitialization(proxyContext(), Runnable {
            releases.incrementAndGet()
            released.countDown()
        })
        val connection = ProcessorConnection.instances.single()
        check(released.await(2, TimeUnit.SECONDS))
        check(releases.get() == 1)
        check(!connection.closed)
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.PROBING)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(releases.get() == 1)
        check(connection.closed)
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.READY)
    } finally {
        ProcessorReadiness.stop()
        ProcessorConnection.reset()
    }
}

private fun testInitializerInitWaitsForReadyAndDeliversOnce() {
    resetReadinessSingleton()
    try {
        val callback = InitializedCallback()
        val executor = Executor { it.run() }
        InitializerImpl.init("1.0", proxyContext(), callback, executor)
        val connection = ProcessorConnection.instances.single()
        check(connection.bindCount == 1)
        check(!connection.closed)
        check(callback.success.get() == 0)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(callback.success.get() == 1)
        check(callback.failure.get() == 0)
        check(connection.closed)
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.READY)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(callback.success.get() == 1)
        val deinit = DeinitializedCallback()
        InitializerImpl.deinit(deinit, executor)
        check(deinit.success.get() == 1)
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
    } finally {
        ProcessorReadiness.stop()
        ProcessorConnection.reset()
    }
}

private fun testInitializerDuplicateInitSharesProbeAndBothCallbacksOnce() {
    resetReadinessSingleton()
    try {
        val first = InitializedCallback()
        val second = InitializedCallback()
        val executor = Executor { it.run() }
        InitializerImpl.init("1.0", proxyContext(), first, executor)
        InitializerImpl.init("1.0", proxyContext(), second, executor)
        val connection = ProcessorConnection.instances.single()
        check(connection.bindCount == 1)
        check(first.success.get() == 0)
        check(second.success.get() == 0)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(first.success.get() == 1)
        check(second.success.get() == 1)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(first.success.get() == 1)
        check(second.success.get() == 1)
        InitializerImpl.deinit(DeinitializedCallback(), executor)
    } finally {
        ProcessorReadiness.stop()
        ProcessorConnection.reset()
    }
}

private fun testInitializerDeinitCancelsPendingProbeOnce() {
    resetReadinessSingleton()
    try {
        val callback = InitializedCallback()
        val executor = Executor { it.run() }
        InitializerImpl.init("1.0", proxyContext(), callback, executor)
        val connection = ProcessorConnection.instances.single()
        check(connection.bindCount == 1)
        check(callback.success.get() == 0)
        val deinit = DeinitializedCallback()
        InitializerImpl.deinit(deinit, executor)
        check(connection.closed)
        check(callback.success.get() == 1)
        check(callback.failure.get() == 0)
        check(deinit.success.get() == 1)
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(callback.success.get() == 1)
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
    } finally {
        ProcessorReadiness.stop()
        ProcessorConnection.reset()
    }
}

private fun testInitializerReleasesOnTerminalLoaderFailure() {
    resetReadinessSingleton()
    try {
        val callback = InitializedCallback()
        val executor = Executor { it.run() }
        InitializerImpl.init("1.0", proxyContext(), callback, executor)
        val connection = ProcessorConnection.instances.single()
        check(callback.success.get() == 0)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_LIBRARY_FAILED)
        check(callback.success.get() == 1)
        check(callback.failure.get() == 0)
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.FAILED)
        InitializerImpl.deinit(DeinitializedCallback(), executor)
    } finally {
        ProcessorReadiness.stop()
        ProcessorConnection.reset()
    }
}

private fun testInitializerRejectingExecutorDoesNotReportSuccess() {
    resetReadinessSingleton()
    try {
        val callback = InitializedCallback()
        val rejecting = Executor { throw RejectedExecutionException("rejected") }
        InitializerImpl.init("1.0", proxyContext(), callback, rejecting)
        val connection = ProcessorConnection.instances.single()
        check(callback.success.get() == 0)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(callback.success.get() == 0)
        check(callback.failure.get() == 0)
        check(connection.closed)
    } finally {
        ProcessorReadiness.stop()
        ProcessorConnection.reset()
    }
}

private fun testSelfCheckRunsOnceAfterReady() {
    resetReadinessSingleton()
    try {
        val frame = ProcessingSelfCheckFrame
        val output = frame.luma()
        val expected = "OK_IN_" + java.lang.Long.toHexString(frame.activeDigest(frame.luma())) +
            "_OUT_" + java.lang.Long.toHexString(frame.activeDigest(output)) +
            "_PAD_" + frame.paddingIntact(output)
        ProcessingSessionClient.nextOutcome =
            ProcessingSessionClient.Outcome.Completed(0, output)
        val releases = AtomicInteger()
        ProcessorReadiness.startForInitialization(proxyContext(), Runnable {
            releases.incrementAndGet()
        })
        val connection = ProcessorConnection.instances.single()
        check(connection.bindCount == 1)
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(releases.get() == 1)
        check(ProcessingSessionClient.created.await(2, TimeUnit.SECONDS))
        val client = ProcessingSessionClient.instances.single()
        check(client.roundTripFinished.await(2, TimeUnit.SECONDS))
        client.worker?.join(2000)
        check(ProcessingSessionClient.instances.size == 1)
        check(client.roundTripCount == 1)
        check(client.width == 64)
        check(client.height == 64)
        check(client.lumaLength == 4608)
        check(client.lumaStride == 72)
        check(client.timeoutMillis == 2000L)
        val snapshot = ProcessorReadiness.snapshot()
        check(snapshot.state == ProcessorReadinessCoordinator.State.READY)
        check(snapshot.selfCheck == expected)
    } finally {
        ProcessorReadiness.stop()
        ProcessingSessionClient.reset()
        ProcessorConnection.reset()
    }
}

private fun testSelfCheckSkippedWhenReadinessFails() {
    resetReadinessSingleton()
    try {
        val releases = AtomicInteger()
        ProcessorReadiness.startForInitialization(proxyContext(), Runnable {
            releases.incrementAndGet()
        })
        val connection = ProcessorConnection.instances.single()
        connection.result(
            IOpCameraProcessor.API_VERSION,
            IOpCameraProcessor.STATUS_LIBRARY_FAILED
        )
        check(releases.get() == 1)
        check(ProcessingSessionClient.instances.isEmpty())
        val snapshot = ProcessorReadiness.snapshot()
        check(snapshot.state == ProcessorReadinessCoordinator.State.FAILED)
        check(snapshot.selfCheck == null)
    } finally {
        ProcessorReadiness.stop()
        ProcessingSessionClient.reset()
        ProcessorConnection.reset()
    }
}

private fun testStaleSelfCheckIsDropped() {
    resetReadinessSingleton()
    val gate = CountDownLatch(1)
    try {
        ProcessingSessionClient.holdRoundTrip = gate
        ProcessingSessionClient.nextOutcome =
            ProcessingSessionClient.Outcome.Failed("LATE")
        val releases = AtomicInteger()
        ProcessorReadiness.startForInitialization(proxyContext(), Runnable {
            releases.incrementAndGet()
        })
        val connection = ProcessorConnection.instances.single()
        connection.result(IOpCameraProcessor.API_VERSION, IOpCameraProcessor.STATUS_READY)
        check(releases.get() == 1)
        check(ProcessingSessionClient.created.await(2, TimeUnit.SECONDS))
        val client = ProcessingSessionClient.instances.single()
        check(client.roundTripStarted.await(2, TimeUnit.SECONDS))
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.READY)
        ProcessorReadiness.stop()
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
        check(ProcessorReadiness.snapshot().selfCheck == null)
        gate.countDown()
        check(client.roundTripFinished.await(2, TimeUnit.SECONDS))
        client.worker?.join(2000)
        check(ProcessorReadiness.snapshot().state == ProcessorReadinessCoordinator.State.IDLE)
        check(ProcessorReadiness.snapshot().selfCheck == null)
    } finally {
        gate.countDown()
        ProcessingSessionClient.holdRoundTrip = null
        ProcessorReadiness.stop()
        ProcessingSessionClient.reset()
        ProcessorConnection.reset()
    }
}

private fun runCase(name: String, block: () -> Unit): Boolean {
    return try {
        block()
        println("PASS $name")
        true
    } catch (error: Throwable) {
        println("FAIL $name: ${error.javaClass.name}: ${error.message}")
        false
    }
}

fun main() {
    val cases = listOf(
        "startRejectsInvalidContexts" to ::testStartRejectsInvalidContexts,
        "startUsesApplicationContextAndSingleProbe" to ::testStartUsesApplicationContextAndSingleProbe,
        "readyStatus" to ::testReadyStatus,
        "terminalLoaderStatusesAreFailures" to ::testTerminalLoaderStatusesAreFailures,
        "failureReasonsAreDistinct" to ::testFailureReasonsAreDistinct,
        "stopClosesAndResets" to ::testStopClosesAndResets,
        "staleCallbackAfterStopIsIgnored" to ::testStaleCallbackAfterStopIsIgnored,
        "reinitializationAndStaleGeneration" to ::testReinitializationAndStaleGeneration,
        "lateCallbackAfterCompletionIsIgnored" to ::testLateCallbackAfterCompletionIsIgnored,
        "probeExceptionFailsClosed" to ::testProbeExceptionFailsClosed,
        "probeFactoryExceptionFailsClosed" to ::testProbeFactoryExceptionFailsClosed,
        "androidProbeCloseBeforeProbeDoesNotBind" to ::testAndroidProbeCloseBeforeProbeDoesNotBind,
        "initializationWaitsForReady" to ::testInitializationWaitsForReady,
        "initializationReleasesOnTerminalLoaderFailure" to ::testInitializationReleasesOnTerminalLoaderFailure,
        "initializationReleasesOnProbeFailureWithReason" to ::testInitializationReleasesOnProbeFailureWithReason,
        "invalidContextCompletesSkippedWithoutBinding" to ::testInvalidContextCompletesSkippedWithoutBinding,
        "duplicateInitSharesOneProbe" to ::testDuplicateInitSharesOneProbe,
        "afterReadyDoesNotRebindUntilDeinit" to ::testAfterReadyDoesNotRebindUntilDeinit,
        "deadlineDoesNotSetReady" to ::testDeadlineDoesNotSetReady,
        "lateReadyAfterDeadlineDoesNotRedispatch" to ::testLateReadyAfterDeadlineDoesNotRedispatch,
        "deinitImmediatelyClosesPendingProbe" to ::testDeinitImmediatelyClosesPendingProbe,
        "deinitInvalidatesOldGeneration" to ::testDeinitInvalidatesOldGeneration,
        "factoryFailureReleasesInitWithProbeError" to ::testFactoryFailureReleasesInitWithProbeError,
        "probeExceptionReleasesInitAndClosesOnce" to ::testProbeExceptionReleasesInitAndClosesOnce,
        "completionStopRaceAtMostOneTerminalSignal" to ::testCompletionStopRaceAtMostOneTerminalSignal,
        "normalAvailabilityLifecycleReachesReadyBeforeStop" to ::testNormalAvailabilityLifecycleReachesReadyBeforeStop,
        "deadlineThenDeinitCancelsPendingProbe" to ::testDeadlineThenDeinitCancelsPendingProbe,
        "initializationDeadlineDoesNotSetReadyAndLateReadyDoesNotRedispatch" to
            ::testInitializationDeadlineDoesNotSetReadyAndLateReadyDoesNotRedispatch,
        "initializerInitWaitsForReadyAndDeliversOnce" to ::testInitializerInitWaitsForReadyAndDeliversOnce,
        "initializerDuplicateInitSharesProbeAndBothCallbacksOnce" to
            ::testInitializerDuplicateInitSharesProbeAndBothCallbacksOnce,
        "initializerDeinitCancelsPendingProbeOnce" to ::testInitializerDeinitCancelsPendingProbeOnce,
        "initializerReleasesOnTerminalLoaderFailure" to ::testInitializerReleasesOnTerminalLoaderFailure,
        "initializerRejectingExecutorDoesNotReportSuccess" to
            ::testInitializerRejectingExecutorDoesNotReportSuccess,
        "selfCheckRunsOnceAfterReady" to ::testSelfCheckRunsOnceAfterReady,
        "selfCheckSkippedWhenReadinessFails" to ::testSelfCheckSkippedWhenReadinessFails,
        "staleSelfCheckIsDropped" to ::testStaleSelfCheckIsDropped
    ) + onePlusSessionConfigCases() + sessionLifecycleStateCases() +
        sessionLifecycleRequestCases() + sessionLifecycleCallbackCases()
    var passed = 0
    var failed = 0
    for ((name, block) in cases) {
        if (runCase(name, block)) {
            passed += 1
        } else {
            failed += 1
        }
    }
    if (failed != 0) {
        println("$failed failed")
        kotlin.system.exitProcess(1)
    }
    println("$passed passed")
}
