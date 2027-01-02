/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.opcamera.client

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.IBinder
import android.os.RemoteException
import android.os.SharedMemory
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executor
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicReference
import org.lineageos.opcamera.processing.FrameFormat
import org.lineageos.opcamera.processing.FrameSetSpec
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.MetadataEntry
import org.lineageos.opcamera.processing.PlaneSpec
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingRequest
import org.lineageos.opcamera.processing.ProcessingStatus
import org.lineageos.opcamera.processor.IProcessingSession
import org.lineageos.opcamera.processor.IProcessingSessionFactory

private fun requiredPositiveLong(property: String): Long {
    val raw = System.getProperty(property)
        ?: throw IllegalStateException("Missing required system property: $property")
    val value = raw.toLongOrNull()
        ?: throw IllegalStateException("Invalid $property: $raw")
    if (value <= 0L) {
        throw IllegalStateException("Invalid $property: $raw (must be positive)")
    }
    return value
}

private val TEST_TIMEOUT_SECONDS: Long =
    requiredPositiveLong("opcamera.test.timeoutSeconds")
private val TEST_TIMEOUT_MILLIS: Long =
    Math.multiplyExact(TEST_TIMEOUT_SECONDS, 1_000L)
// The outer harness timeout is whole seconds; the short Binder timeout is
// intentionally milliseconds because it bounds brief in-flight transactions.
private val TIMEOUT_MILLIS: Long =
    requiredPositiveLong("opcamera.request.timeoutMillis")
private val WAIT_MILLIS: Long = TEST_TIMEOUT_MILLIS.also { testMillis ->
    check(TIMEOUT_MILLIS < testMillis) {
        "opcamera.request.timeoutMillis ($TIMEOUT_MILLIS) must be less than " +
            "opcamera.test.timeoutSeconds (${testMillis}ms)"
    }
}
private const val REGION_BYTES = 24

private class FixtureFailures {
    private val failure = AtomicReference<Throwable?>()

    fun record(error: Throwable) {
        failure.compareAndSet(null, error)
    }

    fun take(): Throwable? = failure.getAndSet(null)

    fun assertNone() {
        val error = take()
        if (error != null) {
            throw error
        }
    }
}

private fun awaitGate(
    latch: CountDownLatch,
    operation: String,
    timeoutMillis: Long,
    failures: FixtureFailures
) {
    val deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(timeoutMillis)
    while (true) {
        val remaining = deadline - System.nanoTime()
        if (remaining <= 0L) {
            val error = IllegalStateException("$operation timed out")
            failures.record(error)
            throw error
        }
        try {
            if (latch.await(remaining, TimeUnit.NANOSECONDS)) {
                return
            }
        } catch (_: InterruptedException) {
            // Gate release must survive caller interruption; recheck remaining time.
        }
    }
}

private class EventLog {
    private val events = mutableListOf<String>()

    @Synchronized
    fun add(event: String) {
        events.add(event)
    }

    @Synchronized
    fun snapshot(): List<String> = events.toList()
}

private class TransportContext(
    private val failures: FixtureFailures,
    private val bindResult: Boolean = true,
    private val bindFailure: RuntimeException? = null,
    private val blockBind: Boolean = false,
    private val events: EventLog? = null,
    private val onBind: (ServiceConnection, ComponentName) -> Unit = { _, _ -> },
    private val gateTimeoutMillis: Long = WAIT_MILLIS
) : Context() {
    val bindEntered = CountDownLatch(1)
    val releaseBind = CountDownLatch(if (blockBind) 1 else 0)
    val bindCount = AtomicInteger()
    val unbindCount = AtomicInteger()

    @Volatile
    var intent: Intent? = null
        private set

    @Volatile
    var connection: ServiceConnection? = null
        private set

    val component = ComponentName(
        "org.lineageos.opcamera.processor",
        "org.lineageos.opcamera.processor.OpCameraProcessingService"
    )

    override fun bindService(
        intent: Intent,
        flags: Int,
        executor: Executor,
        connection: ServiceConnection
    ): Boolean = bindService(intent, connection, flags)

    override fun bindService(
        intent: Intent,
        connection: ServiceConnection,
        flags: Int
    ): Boolean {
        this.intent = intent
        this.connection = connection
        events?.add("bind")
        bindCount.incrementAndGet()
        bindEntered.countDown()
        if (blockBind) {
            awaitGate(releaseBind, "bindService", gateTimeoutMillis, failures)
        }
        bindFailure?.let { throw it }
        onBind(connection, component)
        return bindResult
    }

    override fun unbindService(connection: ServiceConnection) {
        events?.add("unbind")
        unbindCount.incrementAndGet()
    }

    fun releaseBlockedBind() {
        releaseBind.countDown()
    }
}

private class FakeSessionFactory(
    private val failures: FixtureFailures,
    private val session: IProcessingSession,
    private val createError: Throwable? = null,
    private val createGate: CountDownLatch? = null,
    val createEntered: CountDownLatch? = null,
    val createReturned: CountDownLatch? = null,
    private val events: EventLog? = null,
    private val gateTimeoutMillis: Long = WAIT_MILLIS
) : IBinder, IProcessingSessionFactory {
    val createCount = AtomicInteger()

    override fun createSession(): IProcessingSession {
        createCount.incrementAndGet()
        events?.add("create")
        createEntered?.countDown()
        try {
            createGate?.let {
                awaitGate(it, "createSession", gateTimeoutMillis, failures)
            }
            createError?.let { throw it }
            return session
        } finally {
            createReturned?.countDown()
        }
    }

    override fun getHdrCapabilities(): Array<org.lineageos.opcamera.processing.HdrCapability>? =
        emptyArray()
}

private class FakeSession(
    private val failures: FixtureFailures,
    private val beginStatus: Int = ProcessingStatus.OK.code,
    private val processStatus: Int = ProcessingStatus.OK.code,
    private val beginError: Throwable? = null,
    private val processError: Throwable? = null,
    private val closeError: Throwable? = null,
    private val beginGate: CountDownLatch? = null,
    val beginEntered: CountDownLatch? = null,
    val beginReturned: CountDownLatch? = null,
    private val processGate: CountDownLatch? = null,
    val processEntered: CountDownLatch? = null,
    val processReturned: CountDownLatch? = null,
    private val closeGate: CountDownLatch? = null,
    val closeEntered: CountDownLatch? = null,
    val closeReturned: CountDownLatch? = null,
    private val events: EventLog? = null,
    private val gateTimeoutMillis: Long = WAIT_MILLIS
) : IProcessingSession {
    val beginCalls = AtomicInteger()
    val processCalls = AtomicInteger()
    val closeCalls = AtomicInteger()

    @Volatile
    var lastRequest: ProcessingRequest? = null
        private set

    @Volatile
    var lastInput: SharedMemory? = null
        private set

    @Volatile
    var lastOutput: SharedMemory? = null
        private set

    @Volatile
    var lastToken: IBinder? = null
        private set

    override fun begin(
        inputSpec: FrameSpec,
        inputMemory: SharedMemory,
        outputSpec: FrameSpec,
        outputMemory: SharedMemory,
        clientToken: IBinder
    ): Int = throw UnsupportedOperationException("begin is not used by the client")

    override fun process(): Int {
        processCalls.incrementAndGet()
        events?.add("process")
        processEntered?.countDown()
        try {
            processGate?.let { awaitGate(it, "process", gateTimeoutMillis, failures) }
            processError?.let { throw it }
            return processStatus
        } finally {
            processReturned?.countDown()
        }
    }

    override fun close() {
        closeCalls.incrementAndGet()
        events?.add("close")
        closeEntered?.countDown()
        try {
            closeGate?.let { awaitGate(it, "close", gateTimeoutMillis, failures) }
            closeError?.let { throw it }
        } finally {
            closeReturned?.countDown()
        }
    }

    override fun beginRequest(
        request: ProcessingRequest,
        inputMemory: SharedMemory,
        outputMemory: SharedMemory,
        clientToken: IBinder
    ): Int {
        beginCalls.incrementAndGet()
        events?.add("begin")
        lastRequest = request
        lastInput = inputMemory
        lastOutput = outputMemory
        lastToken = clientToken
        beginEntered?.countDown()
        try {
            beginGate?.let { awaitGate(it, "beginRequest", gateTimeoutMillis, failures) }
            beginError?.let { throw it }
            return beginStatus
        } finally {
            beginReturned?.countDown()
        }
    }
}

private fun connectedContext(
    failures: FixtureFailures,
    factory: FakeSessionFactory,
    events: EventLog? = null
): TransportContext = TransportContext(failures, events = events, onBind = { connection, component ->
    connection.onServiceConnected(component, factory)
})

private fun validPlanes(): List<PlaneSpec> = listOf(
    PlaneSpec(0, 4, 16),
    PlaneSpec(16, 2, 4),
    PlaneSpec(20, 2, 4)
)

private fun validSpec(): FrameSpec =
    FrameSpec(4, 4, FrameFormat.YUV420_PLANAR, validPlanes())

private fun frameAt(base: Int): FrameSpec = FrameSpec(
    4,
    4,
    FrameFormat.YUV420_PLANAR,
    listOf(
        PlaneSpec(base, 4, 16),
        PlaneSpec(base + 16, 2, 4),
        PlaneSpec(base + 20, 2, 4)
    )
)

private fun sampleMetadata(): ProcessingMetadata = ProcessingMetadata(listOf(
    MetadataEntry(
        ProcessingMetadata.KEY_FRAME_ROLES,
        ProcessingMetadata.TYPE_INT_ARRAY,
        0,
        0f,
        intArrayOf(
            ProcessingMetadata.ROLE_DARK,
            ProcessingMetadata.ROLE_LIGHT,
            ProcessingMetadata.ROLE_REFERENCE
        )
    )
))

private fun multiFrameRequest(): ProcessingRequest = ProcessingRequest(
    FrameSetSpec(listOf(frameAt(0), frameAt(REGION_BYTES), frameAt(2 * REGION_BYTES))),
    validSpec(),
    sampleMetadata()
)

private fun singleFrameRequest(): ProcessingRequest = ProcessingRequest(
    FrameSetSpec(listOf(validSpec())),
    validSpec(),
    ProcessingMetadata.EMPTY
)

private class UnreadableMemory : SharedMemory(REGION_BYTES) {
    override val size: Int
        get() = throw IllegalStateException("unreadable")
}

private fun expectFailed(
    outcome: ProcessingSessionClient.Outcome?,
    reason: String
) {
    check(outcome is ProcessingSessionClient.Outcome.Failed)
    check(outcome.reason == reason) { "expected $reason, got ${outcome.reason}" }
}

private fun expectCompleted(
    outcome: ProcessingSessionClient.Outcome?,
    statusCode: Int
) {
    check(outcome is ProcessingSessionClient.Outcome.Completed)
    check(outcome.statusCode == statusCode) {
        "expected status $statusCode, got ${outcome.statusCode}"
    }
}

private fun testForwardsMultiFrameRequest(failures: FixtureFailures) {
    val session = FakeSession(failures)
    val factory = FakeSessionFactory(failures, session)
    val context = connectedContext(failures, factory)
    val client = ProcessingSessionClient(context)
    val request = multiFrameRequest()
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectCompleted(client.process(request, input, output, WAIT_MILLIS), ProcessingStatus.OK.code)
        check(factory.createCount.get() == 1)
        check(session.beginCalls.get() == 1)
        check(session.lastRequest === request)
        check(session.lastInput === input)
        check(session.lastOutput === output)
        check(session.lastToken is IBinder)
        check(session.processCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(input.closeCount == 0)
        check(output.closeCount == 0)
        check(client.awaitReleased(WAIT_MILLIS))
    } finally {
        client.close()
    }
}

private fun testUnavailableBackendStatus(failures: FixtureFailures) {
    val session = FakeSession(
        failures,
        beginStatus = ProcessingStatus.BACKEND_UNAVAILABLE.code
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectCompleted(
            client.process(multiFrameRequest(), input, output, WAIT_MILLIS),
            ProcessingStatus.BACKEND_UNAVAILABLE.code
        )
        check(session.processCalls.get() == 0)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(input.closeCount == 0)
        check(output.closeCount == 0)
        check(client.awaitReleased(WAIT_MILLIS))
    } finally {
        client.close()
    }
}

private fun testInvalidRequestDoesNotBind(failures: FixtureFailures) {
    val overMetadata = ProcessingMetadata(
        (0 until ProcessingLimits.MAX_METADATA_ENTRIES + 1).map {
            MetadataEntry(
                ProcessingMetadata.KEY_STRENGTH,
                ProcessingMetadata.TYPE_FLOAT,
                0,
                0f,
                intArrayOf()
            )
        }
    )
    val cases = listOf(
        Triple(
            ProcessingRequest(
                FrameSetSpec(emptyList()),
                validSpec(),
                ProcessingMetadata.EMPTY
            ),
            SharedMemory(3 * REGION_BYTES),
            SharedMemory(REGION_BYTES)
        ) to ProcessingStatus.INVALID_FRAME.name,
        Triple(
            ProcessingRequest(
                FrameSetSpec(listOf(validSpec(), validSpec())),
                validSpec(),
                ProcessingMetadata.EMPTY
            ),
            SharedMemory(3 * REGION_BYTES),
            SharedMemory(REGION_BYTES)
        ) to ProcessingStatus.INVALID_FRAME.name,
        Triple(
            singleFrameRequest(),
            SharedMemory(REGION_BYTES - 1),
            SharedMemory(REGION_BYTES)
        ) to ProcessingStatus.INVALID_FRAME.name,
        Triple(
            ProcessingRequest(
                FrameSetSpec(listOf(frameAt(0), frameAt(REGION_BYTES), frameAt(2 * REGION_BYTES))),
                validSpec(),
                overMetadata
            ),
            SharedMemory(3 * REGION_BYTES),
            SharedMemory(REGION_BYTES)
        ) to ProcessingStatus.LIMIT_EXCEEDED.name
    )
    for ((scenario, expectedReason) in cases) {
        val (request, input, output) = scenario
        val context = connectedContext(
            failures,
            FakeSessionFactory(failures, FakeSession(failures))
        )
        val client = ProcessingSessionClient(context)
        try {
            expectFailed(client.process(request, input, output, WAIT_MILLIS), expectedReason)
            check(context.bindCount.get() == 0)
            check(input.closeCount == 0)
            check(output.closeCount == 0)
            check(client.awaitReleased(0L))
        } finally {
            client.close()
        }
    }
}

private fun testSameMemoryRejected(failures: FixtureFailures) {
    val context = connectedContext(
        failures,
        FakeSessionFactory(failures, FakeSession(failures))
    )
    val client = ProcessingSessionClient(context)
    val memory = SharedMemory(REGION_BYTES)
    try {
        expectFailed(client.process(singleFrameRequest(), memory, memory, WAIT_MILLIS), "SAME_MEMORY")
        check(context.bindCount.get() == 0)
        check(memory.closeCount == 0)
        check(client.awaitReleased(0L))
    } finally {
        client.close()
    }
}

private fun testUnreadableMemoryRejected(failures: FixtureFailures) {
    val context = connectedContext(
        failures,
        FakeSessionFactory(failures, FakeSession(failures))
    )
    val client = ProcessingSessionClient(context)
    val input = UnreadableMemory()
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(client.process(singleFrameRequest(), input, output, WAIT_MILLIS), "SHARED_MEMORY")
        check(context.bindCount.get() == 0)
        check(output.closeCount == 0)
        check(client.awaitReleased(0L))
    } finally {
        client.close()
    }
}

private fun testSuccessCleanup(failures: FixtureFailures) {
    val events = EventLog()
    val session = FakeSession(failures, events = events)
    val factory = FakeSessionFactory(failures, session, events = events)
    val context = connectedContext(failures, factory, events)
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectCompleted(client.process(singleFrameRequest(), input, output, WAIT_MILLIS), ProcessingStatus.OK.code)
        check(
            events.snapshot() == listOf(
                "bind",
                "create",
                "begin",
                "process",
                "close",
                "unbind"
            )
        ) { "unexpected events ${events.snapshot()}" }
        check(input.closeCount == 0)
        check(output.closeCount == 0)
        check(input.mapCount == 0)
        check(output.mapCount == 0)
        check(client.awaitReleased(WAIT_MILLIS))
    } finally {
        client.close()
    }
}

private fun testNonOkBeginSkipsProcess(failures: FixtureFailures) {
    val session = FakeSession(failures, beginStatus = ProcessingStatus.INVALID_FRAME.code)
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectCompleted(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            ProcessingStatus.INVALID_FRAME.code
        )
        check(session.processCalls.get() == 0)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(client.awaitReleased(WAIT_MILLIS))
    } finally {
        client.close()
    }
}

private fun testUnknownBeginStatusSuccessfulClose(failures: FixtureFailures) {
    val status = 99
    val session = FakeSession(failures, beginStatus = status)
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectCompleted(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            status
        )
        check(session.processCalls.get() == 0)
        check(session.beginCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(client.awaitReleased(WAIT_MILLIS))
        check(input.closeCount == 0)
        check(output.closeCount == 0)
    } finally {
        client.close()
    }
}

private fun testUnknownBeginStatusFailedClose(failures: FixtureFailures) {
    val status = 99
    val session = FakeSession(
        failures,
        beginStatus = status,
        closeError = RemoteException("close failed")
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            "RELEASE_UNCONFIRMED"
        )
        check(session.processCalls.get() == 0)
        check(session.beginCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(!client.awaitReleased(0L))
        check(input.closeCount == 0)
        check(output.closeCount == 0)
    } finally {
        client.close()
    }
}

private fun testNonOkProcessPreservesStatus(failures: FixtureFailures) {
    val session = FakeSession(
        failures,
        processStatus = ProcessingStatus.BACKEND_FAILURE.code
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectCompleted(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            ProcessingStatus.BACKEND_FAILURE.code
        )
        check(session.processCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(client.awaitReleased(WAIT_MILLIS))
    } finally {
        client.close()
    }
}

private fun testPermissionDenied(failures: FixtureFailures) {
    val bindContext = TransportContext(
        failures,
        bindFailure = SecurityException("denied")
    )
    val bindClient = ProcessingSessionClient(bindContext)
    val bindInput = SharedMemory(REGION_BYTES)
    val bindOutput = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            bindClient.process(singleFrameRequest(), bindInput, bindOutput, WAIT_MILLIS),
            "PERMISSION_DENIED"
        )
        check(bindContext.unbindCount.get() == 1)
        check(bindClient.awaitReleased(WAIT_MILLIS))
    } finally {
        bindClient.close()
    }

    for (stage in listOf("create", "begin", "process")) {
        val session = FakeSession(
            failures,
            beginError = if (stage == "begin") SecurityException("denied") else null,
            processError = if (stage == "process") SecurityException("denied") else null
        )
        val factory = FakeSessionFactory(
            failures,
            session,
            createError = if (stage == "create") SecurityException("denied") else null
        )
        val context = connectedContext(failures, factory)
        val client = ProcessingSessionClient(context)
        val input = SharedMemory(REGION_BYTES)
        val output = SharedMemory(REGION_BYTES)
        try {
            expectFailed(
                client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
                "PERMISSION_DENIED"
            )
            check(context.unbindCount.get() == 1)
            check(client.awaitReleased(WAIT_MILLIS))
        } finally {
            client.close()
        }
    }
}

private fun testServiceDied(failures: FixtureFailures) {
    for (failureStage in listOf("disconnect", "bindingDied", "create", "begin", "process")) {
        val session = FakeSession(
            failures,
            beginError = if (failureStage == "begin") RemoteException("dead") else null,
            processError = if (failureStage == "process") RemoteException("dead") else null
        )
        val factory = FakeSessionFactory(
            failures,
            session,
            createError = if (failureStage == "create") RemoteException("dead") else null
        )
        val context = when (failureStage) {
            "disconnect" -> TransportContext(failures, onBind = { connection, component ->
                connection.onServiceDisconnected(component)
            })
            "bindingDied" -> TransportContext(failures, onBind = { connection, component ->
                connection.onBindingDied(component)
            })
            else -> connectedContext(failures, factory)
        }
        val client = ProcessingSessionClient(context)
        val input = SharedMemory(REGION_BYTES)
        val output = SharedMemory(REGION_BYTES)
        try {
            expectFailed(
                client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
                "SERVICE_DIED"
            )
            check(context.unbindCount.get() == 1)
            check(client.awaitReleased(WAIT_MILLIS))
        } finally {
            client.close()
        }
    }
}

private fun testNullBinding(failures: FixtureFailures) {
    val contexts = listOf(
        TransportContext(failures, onBind = { connection, component ->
            connection.onNullBinding(component)
        }),
        TransportContext(failures, onBind = { connection, component ->
            connection.onServiceConnected(component, object : IBinder {})
        })
    )
    for (context in contexts) {
        val client = ProcessingSessionClient(context)
        val input = SharedMemory(REGION_BYTES)
        val output = SharedMemory(REGION_BYTES)
        try {
            expectFailed(
                client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
                "NULL_BINDING"
            )
            check(context.unbindCount.get() == 1)
            check(client.awaitReleased(WAIT_MILLIS))
        } finally {
            client.close()
        }
    }
}

private fun testRejectedBind(failures: FixtureFailures) {
    val session = FakeSession(failures)
    val factory = FakeSessionFactory(failures, session)
    val context = TransportContext(
        failures,
        bindResult = false,
        onBind = { connection, component ->
            connection.onServiceConnected(component, factory)
        }
    )
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            "BIND_REJECTED"
        )
        check(factory.createCount.get() == 0)
        check(context.unbindCount.get() == 1)
        check(client.awaitReleased(WAIT_MILLIS))
    } finally {
        client.close()
    }
}

private fun testTimeoutWaitingForBinding(failures: FixtureFailures) {
    val session = FakeSession(failures)
    val factory = FakeSessionFactory(failures, session)
    val context = TransportContext(failures)
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, TIMEOUT_MILLIS),
            "TIMEOUT"
        )
        check(client.awaitReleased(WAIT_MILLIS))
        val connection = checkNotNull(context.connection)
        connection.onServiceConnected(context.component, factory)
        check(factory.createCount.get() == 0)
        check(session.beginCalls.get() == 0)
        check(context.unbindCount.get() == 1)
        check(input.closeCount == 0)
        check(output.closeCount == 0)
    } finally {
        client.close()
    }
}

private fun testTimeoutDuringBindCall(failures: FixtureFailures) {
    val context = TransportContext(failures, blockBind = true)
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, TIMEOUT_MILLIS),
            "TIMEOUT"
        )
        check(context.bindEntered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        check(!client.awaitReleased(0L))
        check(context.unbindCount.get() == 0)
        context.releaseBlockedBind()
        check(client.awaitReleased(WAIT_MILLIS))
        check(context.unbindCount.get() == 1)
        check(input.closeCount == 0)
        check(output.closeCount == 0)
    } finally {
        context.releaseBlockedBind()
        client.close()
    }
}

private fun testTimeoutDuringCreate(failures: FixtureFailures) {
    val gate = CountDownLatch(1)
    val entered = CountDownLatch(1)
    val returned = CountDownLatch(1)
    val session = FakeSession(failures)
    val factory = FakeSessionFactory(
        failures,
        session,
        createGate = gate,
        createEntered = entered,
        createReturned = returned
    )
    val context = connectedContext(failures, factory)
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, TIMEOUT_MILLIS),
            "TIMEOUT"
        )
        check(entered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        check(!client.awaitReleased(0L))
        gate.countDown()
        check(client.awaitReleased(WAIT_MILLIS))
        check(factory.createCount.get() == 1)
        check(session.beginCalls.get() == 0)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
    } finally {
        gate.countDown()
        client.close()
    }
}

private fun testTimeoutDuringBegin(failures: FixtureFailures) {
    val gate = CountDownLatch(1)
    val entered = CountDownLatch(1)
    val returned = CountDownLatch(1)
    val session = FakeSession(
        failures,
        beginGate = gate,
        beginEntered = entered,
        beginReturned = returned
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(multiFrameRequest(), input, output, TIMEOUT_MILLIS),
            "TIMEOUT"
        )
        check(entered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        check(!client.awaitReleased(0L))
        gate.countDown()
        check(client.awaitReleased(WAIT_MILLIS))
        check(session.beginCalls.get() == 1)
        check(session.processCalls.get() == 0)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
    } finally {
        gate.countDown()
        client.close()
    }
}

private fun testTimeoutDuringProcess(failures: FixtureFailures) {
    val gate = CountDownLatch(1)
    val entered = CountDownLatch(1)
    val returned = CountDownLatch(1)
    val session = FakeSession(
        failures,
        processGate = gate,
        processEntered = entered,
        processReturned = returned
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, TIMEOUT_MILLIS),
            "TIMEOUT"
        )
        check(entered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        check(!client.awaitReleased(0L))
        check(session.closeCalls.get() == 0)
        check(context.unbindCount.get() == 0)
        check(input.closeCount == 0)
        check(output.closeCount == 0)
        gate.countDown()
        check(client.awaitReleased(WAIT_MILLIS))
        check(session.processCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
    } finally {
        gate.countDown()
        client.close()
    }
}

private fun testCloseDuringProcess(failures: FixtureFailures) {
    val gate = CountDownLatch(1)
    val entered = CountDownLatch(1)
    val returned = CountDownLatch(1)
    val session = FakeSession(
        failures,
        processGate = gate,
        processEntered = entered,
        processReturned = returned
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val result = AtomicReference<ProcessingSessionClient.Outcome?>()
    val callerFinished = CountDownLatch(1)
    val caller = Thread {
        try {
            result.set(client.process(singleFrameRequest(), input, output, WAIT_MILLIS))
        } finally {
            callerFinished.countDown()
        }
    }
    try {
        caller.start()
        check(entered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        client.close()
        check(callerFinished.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        expectFailed(result.get(), "CLIENT_CLOSED")
        check(!client.awaitReleased(0L))
        check(session.closeCalls.get() == 0)
        check(context.unbindCount.get() == 0)
        check(input.closeCount == 0)
        check(output.closeCount == 0)
        gate.countDown()
        caller.join(WAIT_MILLIS)
        check(!caller.isAlive)
        check(client.awaitReleased(WAIT_MILLIS))
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
    } finally {
        gate.countDown()
        client.close()
    }
}

private fun testTimeoutDuringSessionClose(failures: FixtureFailures) {
    val gate = CountDownLatch(1)
    val entered = CountDownLatch(1)
    val returned = CountDownLatch(1)
    val session = FakeSession(
        failures,
        closeGate = gate,
        closeEntered = entered,
        closeReturned = returned
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, TIMEOUT_MILLIS),
            "TIMEOUT"
        )
        check(entered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        check(!client.awaitReleased(0L))
        check(context.unbindCount.get() == 0)
        gate.countDown()
        check(client.awaitReleased(WAIT_MILLIS))
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
    } finally {
        gate.countDown()
        client.close()
    }
}

private fun testConcurrentSecondAttempt(failures: FixtureFailures) {
    val gate = CountDownLatch(1)
    val entered = CountDownLatch(1)
    val returned = CountDownLatch(1)
    val session = FakeSession(
        failures,
        processGate = gate,
        processEntered = entered,
        processReturned = returned
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val firstResult = AtomicReference<ProcessingSessionClient.Outcome?>()
    val caller = Thread {
        firstResult.set(client.process(singleFrameRequest(), input, output, WAIT_MILLIS))
    }
    try {
        caller.start()
        check(entered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        val secondInput = SharedMemory(REGION_BYTES)
        val secondOutput = SharedMemory(REGION_BYTES)
        expectFailed(
            client.process(singleFrameRequest(), secondInput, secondOutput, WAIT_MILLIS),
            "ALREADY_STARTED"
        )
        check(secondInput.closeCount == 0)
        check(secondOutput.closeCount == 0)
        gate.countDown()
        caller.join(WAIT_MILLIS)
        check(!caller.isAlive)
        expectCompleted(firstResult.get(), ProcessingStatus.OK.code)
        check(client.awaitReleased(WAIT_MILLIS))
        check(session.beginCalls.get() == 1)
        check(session.processCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
    } finally {
        gate.countDown()
        client.close()
    }
}

private fun testSecondAttemptAfterCompletion(failures: FixtureFailures) {
    val session = FakeSession(failures)
    val factory = FakeSessionFactory(failures, session)
    val context = connectedContext(failures, factory)
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectCompleted(client.process(singleFrameRequest(), input, output, WAIT_MILLIS), ProcessingStatus.OK.code)
        expectFailed(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            "ALREADY_STARTED"
        )
        check(context.bindCount.get() == 1)
        check(factory.createCount.get() == 1)
        check(session.beginCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(client.awaitReleased(WAIT_MILLIS))
    } finally {
        client.close()
    }
}

private fun testClosedBeforeProcess(failures: FixtureFailures) {
    val context = connectedContext(
        failures,
        FakeSessionFactory(failures, FakeSession(failures))
    )
    val client = ProcessingSessionClient(context)
    client.close()
    try {
        check(client.awaitReleased(0L))
        val input = SharedMemory(REGION_BYTES)
        val output = SharedMemory(REGION_BYTES)
        expectFailed(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            "CLIENT_CLOSED"
        )
        check(context.bindCount.get() == 0)
        check(input.closeCount == 0)
        check(output.closeCount == 0)
        check(client.awaitReleased(0L))
    } finally {
        client.close()
    }
}

private fun testInvalidAttemptConsumesClient(failures: FixtureFailures) {
    val context = connectedContext(
        failures,
        FakeSessionFactory(failures, FakeSession(failures))
    )
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        val empty = ProcessingRequest(
            FrameSetSpec(emptyList()),
            validSpec(),
            ProcessingMetadata.EMPTY
        )
        expectFailed(client.process(empty, input, output, WAIT_MILLIS), ProcessingStatus.INVALID_FRAME.name)
        check(client.awaitReleased(0L))
        expectFailed(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            "ALREADY_STARTED"
        )
        check(context.bindCount.get() == 0)
    } finally {
        client.close()
    }
}

private fun testWorkerStartFailure(failures: FixtureFailures) {
    val context = connectedContext(
        failures,
        FakeSessionFactory(failures, FakeSession(failures))
    )
    val client = ProcessingSessionClient(context) {
        throw IllegalStateException("worker start")
    }
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            "WORKER_START_FAILED"
        )
        check(context.bindCount.get() == 0)
        check(input.closeCount == 0)
        check(output.closeCount == 0)
        check(client.awaitReleased(0L))
    } finally {
        client.close()
    }
}

private fun testCallerInterrupted(failures: FixtureFailures) {
    val gate = CountDownLatch(1)
    val entered = CountDownLatch(1)
    val returned = CountDownLatch(1)
    val session = FakeSession(
        failures,
        processGate = gate,
        processEntered = entered,
        processReturned = returned
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val result = AtomicReference<ProcessingSessionClient.Outcome?>()
    val interruptedFlag = AtomicReference(false)
    val caller = Thread {
        result.set(client.process(singleFrameRequest(), input, output, WAIT_MILLIS))
        interruptedFlag.set(Thread.currentThread().isInterrupted)
    }
    try {
        caller.start()
        check(entered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        caller.interrupt()
        caller.join(WAIT_MILLIS)
        check(!caller.isAlive)
        expectFailed(result.get(), "INTERRUPTED")
        check(interruptedFlag.get())
        check(!client.awaitReleased(0L))
        gate.countDown()
        check(client.awaitReleased(WAIT_MILLIS))
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(input.closeCount == 0)
        check(output.closeCount == 0)
    } finally {
        gate.countDown()
        client.close()
    }
}

private fun testReleaseWaitInterrupted(failures: FixtureFailures) {
    val gate = CountDownLatch(1)
    val entered = CountDownLatch(1)
    val returned = CountDownLatch(1)
    val session = FakeSession(
        failures,
        processGate = gate,
        processEntered = entered,
        processReturned = returned
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val callerResult = AtomicReference<ProcessingSessionClient.Outcome?>()
    val caller = Thread {
        callerResult.set(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS)
        )
    }
    val waiterResult = AtomicReference<Boolean>()
    val waiterInterrupted = AtomicReference(false)
    val waiterStarted = CountDownLatch(1)
    val waiter = Thread {
        waiterStarted.countDown()
        waiterResult.set(client.awaitReleased(WAIT_MILLIS))
        waiterInterrupted.set(Thread.currentThread().isInterrupted)
    }
    try {
        caller.start()
        check(entered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        waiter.start()
        check(waiterStarted.await(WAIT_MILLIS, TimeUnit.MILLISECONDS))
        waiter.interrupt()
        waiter.join(WAIT_MILLIS)
        check(!waiter.isAlive)
        check(waiterResult.get() == false)
        check(waiterInterrupted.get())
        check(!client.awaitReleased(0L))
        gate.countDown()
        caller.join(WAIT_MILLIS)
        check(!caller.isAlive)
        val result = callerResult.get()
        check(result is ProcessingSessionClient.Outcome.Completed)
        check(result.statusCode == ProcessingStatus.OK.code)
        check(session.processCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(client.awaitReleased(WAIT_MILLIS))
    } finally {
        gate.countDown()
        waiter.interrupt()
        caller.join(WAIT_MILLIS)
        waiter.join(WAIT_MILLIS)
        client.close()
    }
}

private fun testAmbiguousCloseFailure(failures: FixtureFailures) {
    val session = FakeSession(failures, closeError = RemoteException("close failed"))
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            "RELEASE_UNCONFIRMED"
        )
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(!client.awaitReleased(0L))
        check(input.closeCount == 0)
        check(output.closeCount == 0)

        val secondInput = SharedMemory(REGION_BYTES)
        val secondOutput = SharedMemory(REGION_BYTES)
        expectFailed(
            client.process(singleFrameRequest(), secondInput, secondOutput, WAIT_MILLIS),
            "ALREADY_STARTED"
        )
        check(secondInput.closeCount == 0)
        check(secondOutput.closeCount == 0)
    } finally {
        client.close()
    }
}

private fun testAmbiguousBeginAndCloseFailure(failures: FixtureFailures) {
    val session = FakeSession(
        failures,
        beginError = RemoteException("begin dead"),
        closeError = RemoteException("close failed")
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            "RELEASE_UNCONFIRMED"
        )
        check(session.beginCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(!client.awaitReleased(0L))
        check(input.closeCount == 0)
        check(output.closeCount == 0)
    } finally {
        client.close()
    }
}

private fun testCloseFailureBeforeMemoryTransfer(failures: FixtureFailures) {
    val createGate = CountDownLatch(1)
    val createEntered = CountDownLatch(1)
    val createReturned = CountDownLatch(1)
    val session = FakeSession(failures, closeError = RemoteException("close failed"))
    val factory = FakeSessionFactory(
        failures,
        session,
        createGate = createGate,
        createEntered = createEntered,
        createReturned = createReturned
    )
    val context = connectedContext(failures, factory)
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val result = AtomicReference<ProcessingSessionClient.Outcome?>()
    val callerFinished = CountDownLatch(1)
    val caller = Thread {
        try {
            result.set(client.process(singleFrameRequest(), input, output, WAIT_MILLIS))
        } finally {
            callerFinished.countDown()
        }
    }
    try {
        caller.start()
        check(createEntered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS)) { "createEntered" }
        client.close()
        check(callerFinished.await(WAIT_MILLIS, TimeUnit.MILLISECONDS)) { "callerFinished" }
        createGate.countDown()
        caller.join(WAIT_MILLIS)
        check(!caller.isAlive) { "caller alive" }
        expectFailed(result.get(), "CLIENT_CLOSED")
        check(client.awaitReleased(WAIT_MILLIS)) { "not released" }
        check(session.beginCalls.get() == 0) { "beginCalls=${session.beginCalls.get()}" }
        check(session.closeCalls.get() == 1) { "closeCalls=${session.closeCalls.get()}" }
        check(context.unbindCount.get() == 1) { "unbindCount=${context.unbindCount.get()}" }
        check(input.closeCount == 0) { "input closed" }
        check(output.closeCount == 0) { "output closed" }
    } finally {
        createGate.countDown()
        client.close()
    }
}

private fun testGateExpiryMessages(failures: FixtureFailures) {
    for (operation in listOf(
        "bindService",
        "createSession",
        "beginRequest",
        "process",
        "close"
    )) {
        val latch = CountDownLatch(1)
        try {
            awaitGate(latch, operation, TIMEOUT_MILLIS, failures)
            error("expected $operation gate expiration")
        } catch (error: IllegalStateException) {
            check(error.message == "$operation timed out")
        }
        val recorded = failures.take()
        check(recorded is IllegalStateException)
        check(recorded.message == "$operation timed out")
    }
    failures.assertNone()
}

private fun testGateExpiryPropagatesFromWorker(failures: FixtureFailures) {
    val gate = CountDownLatch(1)
    val entered = CountDownLatch(1)
    val returned = CountDownLatch(1)
    val session = FakeSession(
        failures,
        processGate = gate,
        processEntered = entered,
        processReturned = returned,
        gateTimeoutMillis = TIMEOUT_MILLIS
    )
    val context = connectedContext(failures, FakeSessionFactory(failures, session))
    val client = ProcessingSessionClient(context)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    try {
        expectFailed(
            client.process(singleFrameRequest(), input, output, WAIT_MILLIS),
            "ERROR"
        )
        check(entered.await(WAIT_MILLIS, TimeUnit.MILLISECONDS)) { "processEntered" }
        val failure = failures.take()
        check(failure is IllegalStateException) { "gate failure not recorded" }
        check(failure.message == "process timed out")
        failures.assertNone()
        check(returned.await(WAIT_MILLIS, TimeUnit.MILLISECONDS)) { "processReturned" }
        check(session.processCalls.get() == 1)
        check(session.closeCalls.get() == 1)
        check(context.unbindCount.get() == 1)
        check(client.awaitReleased(WAIT_MILLIS))
    } finally {
        gate.countDown()
        client.close()
    }
}

private fun runCase(name: String, block: (FixtureFailures) -> Unit): Boolean {
    val failures = FixtureFailures()
    return try {
        block(failures)
        failures.assertNone()
        println("PASS $name")
        true
    } catch (error: Throwable) {
        val fixtureError = failures.take()
        val report = if (fixtureError != null && fixtureError !== error) {
            IllegalStateException(
                "${error.message}; fixture: ${fixtureError.message}",
                error
            )
        } else {
            error
        }
        println("FAIL $name: ${report.javaClass.name}: ${report.message}")
        false
    }
}

fun main() {
    val failures = mutableListOf<String>()
    var passed = 0
    fun run(name: String, block: (FixtureFailures) -> Unit) {
        if (runCase(name, block)) {
            passed += 1
        } else {
            failures.add(name)
        }
    }

    run("forwardsMultiFrameRequest") { testForwardsMultiFrameRequest(it) }
    run("unavailableBackendStatus") { testUnavailableBackendStatus(it) }
    run("invalidRequestDoesNotBind") { testInvalidRequestDoesNotBind(it) }
    run("sameMemoryRejected") { testSameMemoryRejected(it) }
    run("unreadableMemoryRejected") { testUnreadableMemoryRejected(it) }
    run("successCleanup") { testSuccessCleanup(it) }
    run("nonOkBeginSkipsProcess") { testNonOkBeginSkipsProcess(it) }
    run("unknownBeginStatusSuccessfulClose") { testUnknownBeginStatusSuccessfulClose(it) }
    run("unknownBeginStatusFailedClose") { testUnknownBeginStatusFailedClose(it) }
    run("nonOkProcessPreservesStatus") { testNonOkProcessPreservesStatus(it) }
    run("permissionDenied") { testPermissionDenied(it) }
    run("serviceDied") { testServiceDied(it) }
    run("nullBinding") { testNullBinding(it) }
    run("rejectedBind") { testRejectedBind(it) }
    run("timeoutWaitingForBinding") { testTimeoutWaitingForBinding(it) }
    run("timeoutDuringBindCall") { testTimeoutDuringBindCall(it) }
    run("timeoutDuringCreate") { testTimeoutDuringCreate(it) }
    run("timeoutDuringBegin") { testTimeoutDuringBegin(it) }
    run("timeoutDuringProcess") { testTimeoutDuringProcess(it) }
    run("closeDuringProcess") { testCloseDuringProcess(it) }
    run("timeoutDuringSessionClose") { testTimeoutDuringSessionClose(it) }
    run("concurrentSecondAttempt") { testConcurrentSecondAttempt(it) }
    run("secondAttemptAfterCompletion") { testSecondAttemptAfterCompletion(it) }
    run("closedBeforeProcess") { testClosedBeforeProcess(it) }
    run("invalidAttemptConsumesClient") { testInvalidAttemptConsumesClient(it) }
    run("workerStartFailure") { testWorkerStartFailure(it) }
    run("callerInterrupted") { testCallerInterrupted(it) }
    run("releaseWaitInterrupted") { testReleaseWaitInterrupted(it) }
    run("ambiguousCloseFailure") { testAmbiguousCloseFailure(it) }
    run("ambiguousBeginAndCloseFailure") { testAmbiguousBeginAndCloseFailure(it) }
    run("closeFailureBeforeMemoryTransfer") { testCloseFailureBeforeMemoryTransfer(it) }
    run("gateExpiryMessages") { testGateExpiryMessages(it) }
    run("gateExpiryPropagatesFromWorker") { testGateExpiryPropagatesFromWorker(it) }

    if (failures.isNotEmpty()) {
        println("${failures.size} failed: ${failures.joinToString()}")
        kotlin.system.exitProcess(1)
    }
    println("$passed passed")
}
