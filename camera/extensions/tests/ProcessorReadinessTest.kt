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
        "androidProbeCloseBeforeProbeDoesNotBind" to ::testAndroidProbeCloseBeforeProbeDoesNotBind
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
