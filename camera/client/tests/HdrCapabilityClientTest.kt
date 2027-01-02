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
import android.os.Binder
import android.os.IBinder
import java.util.concurrent.Executor
import java.util.concurrent.atomic.AtomicInteger
import org.lineageos.opcamera.processing.HdrCapability
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingStatus
import org.lineageos.opcamera.processing.ProcessingLimits.checkRequest
import org.lineageos.opcamera.processing.ProcessingRequest
import org.lineageos.opcamera.processor.IProcessingSession
import org.lineageos.opcamera.processor.IProcessingSessionFactory

private class TestContext(
    private val bindResult: Boolean = true,
    private val respond: Boolean = true,
    private val factory: Array<HdrCapability>? = null,
) : Context() {
    val unbindCount = AtomicInteger()
    var connection: ServiceConnection? = null

    override fun bindService(
        intent: Intent,
        flags: Int,
        executor: Executor,
        connection: ServiceConnection
    ): Boolean {
        this.connection = connection
        if (bindResult && respond) {
            executor.execute {
                connection.onServiceConnected(
                    ComponentName("org.lineageos.opcamera.processor",
                        "org.lineageos.opcamera.processor.OpCameraProcessingService"),
                    FakeFactory(factory)
                )
            }
        }
        return bindResult
    }

    override fun unbindService(connection: ServiceConnection) {
        unbindCount.incrementAndGet()
    }
}

private class FakeFactory(
    private val capabilities: Array<HdrCapability>?
) : IProcessingSessionFactory, Binder() {
    override fun createSession(): IProcessingSession =
        throw UnsupportedOperationException("not used")

    override fun getHdrCapabilities(): Array<HdrCapability>? = capabilities
}

private fun cap(cameraId: String): HdrCapability = HdrCapability(
    "hdr", cameraId, 4608, 3456, "YUV_420_888",
    "af31ff17eface3edfa9768ae841a3367a354472e944935c7c5db5ce294dd9a90"
)

fun main() {
    var failed = 0
    fun check(name: String, block: () -> Unit) {
        try {
            block()
            println("PASS $name")
        } catch (error: Throwable) {
            failed += 1
            println("FAIL $name: ${error.javaClass.name}: ${error.message}")
        }
    }

    check("available") {
        val context = TestContext(factory = arrayOf(cap("0")))
        val result = HdrCapabilityClient(context).query(2000)
        check(result is HdrCapabilityClient.Result.Available)
        check((result as HdrCapabilityClient.Result.Available).capabilities.size == 1)
        check(context.unbindCount.get() == 1)
    }
    check("emptyAvailable") {
        val context = TestContext(factory = emptyArray())
        val result = HdrCapabilityClient(context).query(2000)
        check(result is HdrCapabilityClient.Result.Available)
        check(context.unbindCount.get() == 1)
    }
    check("duplicateRejected") {
        val context = TestContext(factory = arrayOf(cap("0"), cap("0")))
        val result = HdrCapabilityClient(context).query(2000)
        check(result is HdrCapabilityClient.Result.Failed)
        check((result as HdrCapabilityClient.Result.Failed).reason ==
            "DUPLICATE_CAPABILITY")
        check(context.unbindCount.get() == 1)
    }
    check("nullCapabilitiesRejected") {
        val context = TestContext(factory = null)
        val result = HdrCapabilityClient(context).query(2000)
        check(result is HdrCapabilityClient.Result.Failed)
        check(context.unbindCount.get() == 1)
    }
    check("bindRejected") {
        val context = TestContext(bindResult = false)
        val result = HdrCapabilityClient(context).query(2000)
        check(result is HdrCapabilityClient.Result.Failed)
        check((result as HdrCapabilityClient.Result.Failed).reason ==
            "BIND_REJECTED")
    }
    check("timeout") {
        val context = TestContext(respond = false)
        val result = HdrCapabilityClient(context).query(50)
        check(result is HdrCapabilityClient.Result.Failed)
        check((result as HdrCapabilityClient.Result.Failed).reason == "TIMEOUT")
        check(context.unbindCount.get() == 1)
    }
    check("requestBuilderRoundTrip") {
        val frames = listOf(
            HdrProcessingRequestBuilder.FrameInput(
                ProcessingMetadata.ROLE_DARK,
                ByteArray(HdrProcessingRequestBuilder.Y_BYTES),
                ByteArray(HdrProcessingRequestBuilder.UV_BYTES),
                ByteArray(HdrProcessingRequestBuilder.UV_BYTES),
                1_000_000L, 100, -2),
            HdrProcessingRequestBuilder.FrameInput(
                ProcessingMetadata.ROLE_REFERENCE,
                ByteArray(HdrProcessingRequestBuilder.Y_BYTES),
                ByteArray(HdrProcessingRequestBuilder.UV_BYTES),
                ByteArray(HdrProcessingRequestBuilder.UV_BYTES),
                4_000_000L, 100, 0),
            HdrProcessingRequestBuilder.FrameInput(
                ProcessingMetadata.ROLE_LIGHT,
                ByteArray(HdrProcessingRequestBuilder.Y_BYTES),
                ByteArray(HdrProcessingRequestBuilder.UV_BYTES),
                ByteArray(HdrProcessingRequestBuilder.UV_BYTES),
                16_000_000L, 100, 2),
        )
        val digest = "af31ff17eface3edfa9768ae841a3367a354472e944935c7c5db5ce294dd9a90"
        val request = HdrProcessingRequestBuilder.build(0, digest, frames)
        check(request != null)
        check(request!!.metadata.entries.size == 3)
        check(checkRequest(
            request,
            HdrProcessingRequestBuilder.INPUT_BYTES,
            HdrProcessingRequestBuilder.FRAME_BYTES
        ) == ProcessingStatus.OK)
        val job = request.metadata.entries.first {
            it.key == ProcessingMetadata.KEY_HDR_JOB
        }.ints
        check(job.size == ProcessingMetadata.HDR_JOB_INTS)
        check(job[0] == 0 && job[1] == 0)
        check(job[2] == ProcessingLimits.HDR_WIDTH && job[3] == ProcessingLimits.HDR_HEIGHT)
        check(job[6] == ProcessingLimits.HDR_SENSOR_REAR_FIRST)
        check(job[7] == ProcessingLimits.HDR_SENSOR_REAR_SECOND)
        check(job[8] == -2 && job[9] == 0 && job[10] == 2)
        check(job[11] == 1_000_000 && job[14] == 0)
        check(job[20] == 3 && job[21] == 0)
        val digestEntry = request.metadata.entries.first {
            it.key == ProcessingMetadata.KEY_HDR_DIGEST
        }.ints
        check(digestEntry.size == ProcessingMetadata.HDR_DIGEST_INTS)
        check(digestEntry[0] == 0xaf31ff17.toInt())
        check(digestEntry[7] == 0x94dd9a90.toInt())
    }
    if (failed != 0) {
        kotlin.system.exitProcess(1)
    }
}
