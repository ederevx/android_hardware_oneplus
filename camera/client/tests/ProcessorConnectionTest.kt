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

package org.lineageos.opcamera.client

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.IBinder
import android.os.RemoteException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executor
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import org.lineageos.opcamera.processor.IOpCameraProcessor

private const val WAIT_SECONDS = 5L

private class FakeContext(
    private val bindResult: Boolean = true,
    private val bindFailure: RuntimeException? = null,
    private val blockBind: Boolean = false
) : Context() {
    private val bindEntered = CountDownLatch(1)
    private val releaseBind = CountDownLatch(if (blockBind) 1 else 0)
    private val unbound = CountDownLatch(1)

    val bindCount = AtomicInteger()
    val unbindCount = AtomicInteger()

    @Volatile
    var executor: Executor? = null
        private set

    @Volatile
    var connection: ServiceConnection? = null
        private set

    @Volatile
    var intent: Intent? = null
        private set

    val component = ComponentName(
        "org.lineageos.opcamera.processor",
        "org.lineageos.opcamera.processor.OpCameraProcessorService"
    )

    override fun bindService(
        intent: Intent,
        flags: Int,
        executor: Executor,
        connection: ServiceConnection
    ): Boolean {
        this.intent = intent
        this.executor = executor
        this.connection = connection
        bindCount.incrementAndGet()
        bindEntered.countDown()

        if (blockBind) {
            awaitIgnoringInterrupts(releaseBind, WAIT_SECONDS)
        }

        bindFailure?.let { throw it }
        return bindResult
    }

    override fun unbindService(connection: ServiceConnection) {
        unbindCount.incrementAndGet()
        unbound.countDown()
    }

    fun awaitBindEntered() {
        check(bindEntered.await(WAIT_SECONDS, TimeUnit.SECONDS)) {
            "bindService was not called"
        }
    }

    fun awaitBindWorkerDone() {
        val target = checkNotNull(executor) { "no bind executor captured" }
        val done = CountDownLatch(1)
        target.execute { done.countDown() }
        check(done.await(WAIT_SECONDS, TimeUnit.SECONDS)) {
            "bind worker did not finish"
        }
    }

    fun releaseBlockedBind() {
        releaseBind.countDown()
    }

    fun awaitUnbound() {
        check(unbound.await(WAIT_SECONDS, TimeUnit.SECONDS)) {
            "unbindService was not called"
        }
    }

    fun dispatch(action: ServiceConnection.() -> Unit) {
        val target = checkNotNull(executor) { "no bind executor captured" }
        val callback = checkNotNull(connection) { "no connection captured" }
        target.execute { callback.action() }
    }
}

private class FakeRemote(
    private val apiVersion: Int = 1,
    private val statuses: List<Int> = listOf(0),
    private val apiError: Throwable? = null,
    private val statusError: Throwable? = null,
    private val apiGate: CountDownLatch? = null,
    private val apiEntered: CountDownLatch? = null,
    private val apiReturned: CountDownLatch? = null
) : IBinder, IOpCameraProcessor {
    val statusCalls = AtomicInteger()
    private val statusIndex = AtomicInteger()

    override fun getApiVersion(): Int {
        apiEntered?.countDown()
        try {
            apiGate?.let { awaitIgnoringInterrupts(it, WAIT_SECONDS) }
            apiError?.let { throw it }
            return apiVersion
        } finally {
            apiReturned?.countDown()
        }
    }

    override fun getLoaderStatus(): Int {
        statusCalls.incrementAndGet()
        statusError?.let { throw it }
        val index = statusIndex.getAndIncrement()
        return statuses[minOf(index, statuses.lastIndex)]
    }
}

private class RecordingCallback : ProcessorConnection.Callback {
    private val results = LinkedBlockingQueue<Pair<Int, Int>>()
    private val failures = LinkedBlockingQueue<String>()
    private val resultLatch = CountDownLatch(1)
    private val failureLatch = CountDownLatch(1)
    val count = AtomicInteger()

    override fun onResult(apiVersion: Int, loaderStatus: Int) {
        count.incrementAndGet()
        results.add(apiVersion to loaderStatus)
        resultLatch.countDown()
    }

    override fun onFailure(reason: String) {
        count.incrementAndGet()
        failures.add(reason)
        failureLatch.countDown()
    }

    fun awaitResult(): Pair<Int, Int> {
        check(resultLatch.await(WAIT_SECONDS, TimeUnit.SECONDS)) {
            "callback did not report a result"
        }
        return checkNotNull(results.poll()) { "missing result" }
    }

    fun awaitFailure(): String {
        check(failureLatch.await(WAIT_SECONDS, TimeUnit.SECONDS)) {
            "callback did not report a failure"
        }
        return checkNotNull(failures.poll()) { "missing failure" }
    }
}

private class QueuedExecutor : Executor {
    private val tasks = LinkedBlockingQueue<Runnable>()

    override fun execute(command: Runnable) {
        tasks.add(command)
    }

    fun awaitTask(): Runnable =
        checkNotNull(tasks.poll(WAIT_SECONDS, TimeUnit.SECONDS)) {
            "callback was not queued"
        }
}

private fun awaitIgnoringInterrupts(latch: CountDownLatch, timeoutSeconds: Long) {
    val deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(timeoutSeconds)
    while (latch.count > 0 && System.nanoTime() < deadline) {
        try {
            latch.await(10, TimeUnit.MILLISECONDS)
        } catch (_: InterruptedException) {
            // close() interrupts the worker while it is inside a blocked call.
        }
    }
}

private fun boundClient(
    context: FakeContext,
    callback: RecordingCallback,
    callbackExecutor: Executor = Executor { it.run() },
    timeoutSeconds: Long = WAIT_SECONDS,
    pendingPollMillis: Long = 10L
): ProcessorConnection {
    val client = ProcessorConnection(
        context,
        callbackExecutor,
        timeoutSeconds,
        pendingPollMillis
    )
    client.probe(callback)
    context.awaitBindEntered()
    context.awaitBindWorkerDone()
    return client
}

private fun testReady() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val client = boundClient(context, callback)
    try {
        context.dispatch {
            onServiceConnected(
                context.component,
                FakeRemote(apiVersion = 1, statuses = listOf(0))
            )
        }
        check(callback.awaitResult() == 1 to 0)
        check(callback.count.get() == 1)
        context.awaitUnbound()
        check(context.unbindCount.get() == 1)
    } finally {
        client.close()
    }
}

private fun testPendingThenReady() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val remote = FakeRemote(apiVersion = 1, statuses = listOf(1, 1, 0))
    val client = boundClient(context, callback, pendingPollMillis = 10L)
    try {
        context.dispatch { onServiceConnected(context.component, remote) }
        check(callback.awaitResult() == 1 to 0)
        check(remote.statusCalls.get() == 3)
        check(callback.count.get() == 1)
        context.awaitUnbound()
    } finally {
        client.close()
    }
}

private fun testLoaderFailures() {
    for (status in 2..5) {
        val context = FakeContext()
        val callback = RecordingCallback()
        val client = boundClient(context, callback)
        try {
            context.dispatch {
                onServiceConnected(
                    context.component,
                    FakeRemote(statuses = listOf(status))
                )
            }
            check(callback.awaitResult() == 1 to status)
            check(callback.count.get() == 1)
            context.awaitUnbound()
        } finally {
            client.close()
        }
    }
}

private fun testVersionMismatch() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val remote = FakeRemote(apiVersion = 2)
    val client = boundClient(context, callback)
    try {
        context.dispatch { onServiceConnected(context.component, remote) }
        check(callback.awaitFailure() == "VERSION_MISMATCH")
        check(remote.statusCalls.get() == 0)
        check(callback.count.get() == 1)
        context.awaitUnbound()
    } finally {
        client.close()
    }
}

private fun testBindFailure(
    expected: String,
    context: FakeContext
) {
    val callback = RecordingCallback()
    val client = ProcessorConnection(
        context,
        Executor { it.run() },
        WAIT_SECONDS,
        10L
    )
    try {
        client.probe(callback)
        check(callback.awaitFailure() == expected)
        check(callback.count.get() == 1)
        context.awaitUnbound()
        check(context.unbindCount.get() == 1)
    } finally {
        client.close()
    }
}

private fun testNullBinding() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val client = boundClient(context, callback)
    try {
        context.dispatch { onNullBinding(context.component) }
        check(callback.awaitFailure() == "NULL_BINDING")
        context.awaitUnbound()
    } finally {
        client.close()
    }
}

private fun testServiceDisconnected() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val client = boundClient(context, callback)
    try {
        context.dispatch { onServiceDisconnected(context.component) }
        check(callback.awaitFailure() == "SERVICE_DIED")
        context.awaitUnbound()
    } finally {
        client.close()
    }
}

private fun testBindingDied() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val client = boundClient(context, callback)
    try {
        context.dispatch { onBindingDied(context.component) }
        check(callback.awaitFailure() == "SERVICE_DIED")
        context.awaitUnbound()
    } finally {
        client.close()
    }
}

private fun testRemoteFailure(
    expected: String,
    remote: FakeRemote
) {
    val context = FakeContext()
    val callback = RecordingCallback()
    val client = boundClient(context, callback)
    try {
        context.dispatch { onServiceConnected(context.component, remote) }
        check(callback.awaitFailure() == expected)
        check(callback.count.get() == 1)
        context.awaitUnbound()
    } finally {
        client.close()
    }
}

private fun testCloseBeforeProbe() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val client = ProcessorConnection(
        context,
        Executor { it.run() },
        WAIT_SECONDS,
        10L
    )
    try {
        client.close()
        client.probe(callback)
        check(context.bindCount.get() == 0)
        check(callback.count.get() == 0)
    } finally {
        client.close()
    }
}

private fun testDoubleProbe() {
    val context = FakeContext(blockBind = true)
    val callback = RecordingCallback()
    val client = ProcessorConnection(
        context,
        Executor { it.run() },
        WAIT_SECONDS,
        10L
    )
    try {
        client.probe(callback)
        context.awaitBindEntered()
        val thrown = runCatching { client.probe(RecordingCallback()) }.exceptionOrNull()
        check(thrown is IllegalStateException) {
            "second probe should throw IllegalStateException, got $thrown"
        }
        context.releaseBlockedBind()
        context.awaitBindWorkerDone()
        client.close()
        context.awaitUnbound()
        check(context.unbindCount.get() == 1)
    } finally {
        context.releaseBlockedBind()
        client.close()
    }
}

private fun testDoubleClose() {
    val context = FakeContext(blockBind = true)
    val callback = RecordingCallback()
    val client = ProcessorConnection(
        context,
        Executor { it.run() },
        WAIT_SECONDS,
        10L
    )
    try {
        client.probe(callback)
        context.awaitBindEntered()
        context.releaseBlockedBind()
        context.awaitBindWorkerDone()
        client.close()
        context.awaitUnbound()
        check(context.unbindCount.get() == 1)
        client.close()
        check(context.unbindCount.get() == 1)
    } finally {
        context.releaseBlockedBind()
        client.close()
    }
}

private fun testCloseWithQueuedCallback() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val callbacks = QueuedExecutor()
    val client = boundClient(context, callback, callbackExecutor = callbacks)
    try {
        context.dispatch {
            onServiceConnected(
                context.component,
                FakeRemote(apiVersion = 1, statuses = listOf(0))
            )
        }
        val terminal = callbacks.awaitTask()
        client.close()
        terminal.run()
        check(callback.count.get() == 0)
        context.awaitUnbound()
        check(context.unbindCount.get() == 1)
    } finally {
        client.close()
    }
}

private fun testLateDispatchAfterClose() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val client = boundClient(context, callback)
    try {
        client.close()
        context.awaitUnbound()
        context.executor!!.execute {
            context.connection!!.onServiceDisconnected(context.component)
        }
        check(callback.count.get() == 0)
        check(context.unbindCount.get() == 1)
    } finally {
        client.close()
    }
}

private fun testCloseDuringBind() {
    val context = FakeContext(blockBind = true)
    val callback = RecordingCallback()
    val client = ProcessorConnection(
        context,
        Executor { it.run() },
        WAIT_SECONDS,
        10L
    )
    try {
        client.probe(callback)
        context.awaitBindEntered()
        client.close()
        context.executor!!.execute {
            context.connection!!.onServiceDisconnected(context.component)
        }
        check(callback.count.get() == 0)
        context.releaseBlockedBind()
        context.awaitUnbound()
        check(context.unbindCount.get() == 1)
    } finally {
        context.releaseBlockedBind()
        client.close()
    }
}

private fun testLateDispatchAfterResult() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val client = boundClient(context, callback)
    try {
        context.dispatch {
            onServiceConnected(
                context.component,
                FakeRemote(apiVersion = 1, statuses = listOf(0))
            )
        }
        check(callback.awaitResult() == 1 to 0)
        context.awaitUnbound()
        check(context.unbindCount.get() == 1)
        context.executor!!.execute {
            context.connection!!.onServiceDisconnected(context.component)
        }
        check(callback.count.get() == 1)
    } finally {
        client.close()
    }
}

private fun testTimeoutDuringBlockedRpc() {
    val apiGate = CountDownLatch(1)
    val apiEntered = CountDownLatch(1)
    val apiReturned = CountDownLatch(1)
    val remote = FakeRemote(
        statuses = listOf(0),
        apiGate = apiGate,
        apiEntered = apiEntered,
        apiReturned = apiReturned
    )
    val context = FakeContext()
    val callback = RecordingCallback()
    val client = boundClient(context, callback, timeoutSeconds = 1L)
    try {
        context.dispatch { onServiceConnected(context.component, remote) }
        check(apiEntered.await(WAIT_SECONDS, TimeUnit.SECONDS))
        check(callback.awaitFailure() == "TIMEOUT")
        context.awaitUnbound()
        apiGate.countDown()
        check(apiReturned.await(WAIT_SECONDS, TimeUnit.SECONDS))
        check(callback.count.get() == 1)
    } finally {
        apiGate.countDown()
        client.close()
    }
}

private fun testCallbackExecutorRejected() {
    val context = FakeContext()
    val callback = RecordingCallback()
    val rejecting = Executor { throw RejectedExecutionException("rejected") }
    val client = boundClient(context, callback, callbackExecutor = rejecting)
    try {
        context.dispatch {
            onServiceConnected(
                context.component,
                FakeRemote(apiVersion = 1, statuses = listOf(0))
            )
        }
        context.awaitUnbound()
        check(callback.count.get() == 0)
        check(context.unbindCount.get() == 1)
    } finally {
        client.close()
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
    val failures = mutableListOf<String>()
    fun run(name: String, block: () -> Unit) {
        if (!runCase(name, block)) {
            failures.add(name)
        }
    }

    run("ready") { testReady() }
    run("pendingThenReady") { testPendingThenReady() }
    run("loaderFailures") { testLoaderFailures() }
    run("versionMismatch") { testVersionMismatch() }
    run("bindRejected") { testBindFailure("BIND_REJECTED", FakeContext(bindResult = false)) }
    run("bindPermissionDenied") {
        testBindFailure("PERMISSION_DENIED", FakeContext(bindFailure = SecurityException("denied")))
    }
    run("bindRuntimeFailure") {
        testBindFailure("BIND_ERROR", FakeContext(bindFailure = IllegalStateException("boom")))
    }
    run("nullBinding") { testNullBinding() }
    run("serviceDisconnected") { testServiceDisconnected() }
    run("bindingDied") { testBindingDied() }
    run("remoteExceptionApi") { testRemoteFailure("SERVICE_DIED", FakeRemote(apiError = RemoteException())) }
    run("remoteExceptionStatus") {
        testRemoteFailure("SERVICE_DIED", FakeRemote(statusError = RemoteException()))
    }
    run("remotePermissionDeniedApi") {
        testRemoteFailure("PERMISSION_DENIED", FakeRemote(apiError = SecurityException("denied")))
    }
    run("remotePermissionDeniedStatus") {
        testRemoteFailure("PERMISSION_DENIED", FakeRemote(statusError = SecurityException("denied")))
    }
    run("closeBeforeProbe") { testCloseBeforeProbe() }
    run("doubleProbe") { testDoubleProbe() }
    run("doubleClose") { testDoubleClose() }
    run("closeWithQueuedCallback") { testCloseWithQueuedCallback() }
    run("lateDispatchAfterClose") { testLateDispatchAfterClose() }
    run("closeDuringBind") { testCloseDuringBind() }
    run("lateDispatchAfterResult") { testLateDispatchAfterResult() }
    run("timeoutDuringBlockedRpc") { testTimeoutDuringBlockedRpc() }
    run("callbackExecutorRejected") { testCallbackExecutorRejected() }

    if (failures.isNotEmpty()) {
        println("${failures.size} failed: ${failures.joinToString()}")
        kotlin.system.exitProcess(1)
    }
    println("23 passed")
}
