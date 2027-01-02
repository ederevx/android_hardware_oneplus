/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.opcamera.processor

import android.content.Context
import java.nio.ByteBuffer
import org.lineageos.opcamera.processing.FrameBuffers
import org.lineageos.opcamera.processing.FrameFormat
import org.lineageos.opcamera.processing.FrameSetSpec
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.MetadataEntry
import org.lineageos.opcamera.processing.PlaneSpec
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingRequest
import org.lineageos.opcamera.processing.ProcessingStatus

private const val SMALL = 4
private const val SMALL_BYTES = SMALL * SMALL * 3 / 2

private fun smallSpec() = FrameSpec(
    SMALL,
    SMALL,
    FrameFormat.YUV420_PLANAR,
    listOf(
        PlaneSpec(0, SMALL, SMALL * SMALL),
        PlaneSpec(SMALL * SMALL, SMALL / 2, SMALL * SMALL / 4),
        PlaneSpec(SMALL * SMALL + SMALL * SMALL / 4, SMALL / 2, SMALL * SMALL / 4)
    )
)

private fun hdrSpec(): FrameSpec = FrameSpec(
    ProcessingLimits.HDR_WIDTH,
    ProcessingLimits.HDR_HEIGHT,
    FrameFormat.YUV420_PLANAR,
    listOf(
        PlaneSpec(0, ProcessingLimits.HDR_WIDTH,
            ProcessingLimits.HDR_WIDTH * ProcessingLimits.HDR_HEIGHT),
        PlaneSpec(
            ProcessingLimits.HDR_WIDTH * ProcessingLimits.HDR_HEIGHT,
            ProcessingLimits.HDR_WIDTH / 2,
            ProcessingLimits.HDR_WIDTH / 2 * (ProcessingLimits.HDR_HEIGHT / 2)
        ),
        PlaneSpec(
            ProcessingLimits.HDR_WIDTH * ProcessingLimits.HDR_HEIGHT +
                ProcessingLimits.HDR_WIDTH / 2 * (ProcessingLimits.HDR_HEIGHT / 2),
            ProcessingLimits.HDR_WIDTH / 2,
            ProcessingLimits.HDR_WIDTH / 2 * (ProcessingLimits.HDR_HEIGHT / 2)
        )
    )
)

private fun hdrJobValues(): IntArray {
    val values = IntArray(ProcessingMetadata.HDR_JOB_INTS)
    values[0] = 0
    values[1] = 0
    values[2] = ProcessingLimits.HDR_WIDTH
    values[3] = ProcessingLimits.HDR_HEIGHT
    values[4] = ProcessingLimits.HDR_FRAME_BYTES
    values[5] = 0x0003
    values[6] = ProcessingLimits.HDR_SENSOR_REAR_FIRST
    values[7] = ProcessingLimits.HDR_SENSOR_REAR_SECOND
    values[8] = -2
    values[9] = 0
    values[10] = 2
    values[11] = 1_000_000
    values[12] = 4_000_000
    values[13] = 16_000_000
    values[14] = 0
    values[15] = 0
    values[16] = 0
    values[17] = 100
    values[18] = 400
    values[19] = 1600
    values[20] = 3
    values[21] = 0
    return values
}

private fun hdrRequest(job: IntArray = hdrJobValues()): ProcessingRequest {
    val frame = hdrSpec()
    return ProcessingRequest(
        FrameSetSpec(listOf(frame, frame, frame)),
        frame,
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FRAME_ROLES,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                0f,
                intArrayOf(
                    ProcessingMetadata.ROLE_REFERENCE,
                    ProcessingMetadata.ROLE_DARK,
                    ProcessingMetadata.ROLE_LIGHT
                )
            ),
            MetadataEntry(
                ProcessingMetadata.KEY_HDR_JOB,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                0f,
                job
            ),
            MetadataEntry(
                ProcessingMetadata.KEY_HDR_DIGEST,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                0f,
                IntArray(8) { it + 1 }
            )
        ))
    )
}

private class TestHdrTransport(
    var openResult: Long = 7L,
    var processResult: Int = 0
) : HdrFrameTransport {
    var openCalls = 0
    var closeCalls = 0
    var processCalls = 0
    var lastJob: IntArray? = null

    override fun capabilities(): Array<String> = emptyArray()
    override fun open(): Long {
        openCalls += 1
        return openResult
    }

    override fun process(
        handle: Long,
        job: IntArray,
        inputs: Array<ByteBuffer>,
        output: ByteBuffer
    ): Int {
        processCalls += 1
        lastJob = job.copyOf()
        return processResult
    }

    override fun close(handle: Long) {
        closeCalls += 1
    }
}

private fun testCodecRoundTrip() {
    val spec = smallSpec()
    val bytes = ByteArray(SMALL_BYTES)
    for (index in 0 until SMALL * SMALL) {
        bytes[index] = (index + 1).toByte()
    }
    for (index in 0 until SMALL * SMALL / 4) {
        bytes[SMALL * SMALL + index] = (0x10 + index).toByte()
        bytes[SMALL * SMALL + SMALL * SMALL / 4 + index] = (0x80 + index).toByte()
    }
    val input = FrameBuffers.of(spec, ByteBuffer.wrap(bytes))
    val packed = ByteBuffer.allocateDirect(SMALL_BYTES)
    HdrFrameCodec.repack(input, SMALL, SMALL, packed)
    val out = ByteArray(SMALL_BYTES)
    packed.position(0)
    packed.get(out)
    for (index in 0 until SMALL * SMALL) {
        check(out[index] == bytes[index])
    }
    for (index in 0 until SMALL * SMALL / 4) {
        check(out[SMALL * SMALL + index * 2] ==
            bytes[SMALL * SMALL + SMALL * SMALL / 4 + index])
        check(out[SMALL * SMALL + index * 2 + 1] ==
            bytes[SMALL * SMALL + index])
    }
    val resultBytes = ByteArray(SMALL_BYTES)
    val output = FrameBuffers.of(spec, ByteBuffer.wrap(resultBytes))
    HdrFrameCodec.unpack(packed, output, SMALL, SMALL)
    check(resultBytes.contentEquals(bytes))
    input.close()
    output.close()
}

private fun testMetadataCanonicalOrder() {
    val request = hdrRequest()
    val spec = HdrJobMetadata.parse(
        request.metadata,
        request.inputs.frames,
        request.output
    )
    check(spec != null)
    check(spec!!.canonicalIndex.toList() == listOf(1, 0, 2))
    check(spec.exposureNs.toList() == listOf(4_000_000L, 1_000_000L, 16_000_000L))
    check(spec.sensitivity.toList() == listOf(400, 100, 1600))
    check(spec.aeComp.toList() == listOf(0, -2, 2))
    val native = spec.toNativeJob()
    check(native.size == HdrJobSpec.NATIVE_JOB_INTS)
    check(native[0] == 0)
    check(native[18] == 3)
    check(native[19] == ProcessingLimits.HDR_SENSOR_REAR_FIRST)
    check(native[20] == ProcessingLimits.HDR_SENSOR_REAR_SECOND)
}

private fun testProcessorOpenAndClose() {
    val request = hdrRequest()
    val closed = TestHdrTransport(openResult = 0L)
    check(HdrFrameProcessor.open(closed, request, Context()) == null)
    check(closed.openCalls == 1)

    val transport = TestHdrTransport(openResult = 9L)
    val processor = HdrFrameProcessor.open(transport, request, Context())
    check(processor != null)
    processor!!.close()
    processor.close()
    check(transport.closeCalls == 1)
    val spec = smallSpec()
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(FrameBuffers.of(spec, ByteBuffer.wrap(ByteArray(SMALL_BYTES)))),
            FrameBuffers.of(spec, ByteBuffer.wrap(ByteArray(SMALL_BYTES)))
        ) == ProcessingStatus.NOT_OPEN
    )
}

private fun testRotationRejected() {
    val request = hdrRequest(
        hdrJobValues().also { it[5] = 0x0103 }
    )
    check(
        HdrJobMetadata.parse(
            request.metadata,
            request.inputs.frames,
            request.output
        ) == null
    )
}

private fun testQuarantinePersistence() {
    val context = Context()
    check(HdrQuarantine.reconcile(context))
    check(!HdrQuarantine.isQuarantined(context))
    check(HdrQuarantine.beginJob(context))
    check(HdrQuarantine.reconcile(context))
    check(!HdrQuarantine.isQuarantined(context))
    check(HdrQuarantine.beginJob(context))
    check(HdrQuarantine.reconcile(context))
    check(HdrQuarantine.isQuarantined(context))
    HdrQuarantine.finishJob(context)
    check(!HdrQuarantine.isQuarantined(context))

    val failed = Context()
    failed.getSharedPreferences(
        "opcamera_hdr_quarantine",
        Context.MODE_PRIVATE
    ).failCommit = true
    check(!HdrQuarantine.beginJob(failed))

    val broken = Context()
    broken.sharedPreferencesFailure = RuntimeException("prefs")
    check(!HdrQuarantine.reconcile(broken))
    check(!HdrQuarantine.beginJob(broken))
    check(HdrQuarantine.isQuarantined(broken))
}

private fun testWatchdogScheduleFailure() {
    HdrJobGate.schedulerOverride = { throw RuntimeException("rejected") }
    try {
        check(HdrJobGate.startWatchdog() == null)
    } finally {
        HdrJobGate.schedulerOverride = null
    }
}

private fun testCapabilitiesParse() {
    val valid = "hdr|0|4608|3456|YUV_420_888|" +
        "af31ff17eface3edfa9768ae841a3367a354472e944935c7c5db5ce294dd9a90"
    val result = HdrCapabilityProvider.parse(arrayOf(
        valid,
        valid,
        "hdr|2|4608|3456|YUV_420_888|" +
            "af31ff17eface3edfa9768ae841a3367a354472e944935c7c5db5ce294dd9a90",
        "hdr|0|3840|2160|YUV_420_888|" +
            "af31ff17eface3edfa9768ae841a3367a354472e944935c7c5db5ce294dd9a90",
        "hdr|0|4608|3456|YUV_420_888|not-a-digest"
    ))
    check(result.size == 1)
    check(result[0].cameraId == "0")
    check(result[0].digestSha256.length == 64)
}

private fun runCase(name: String, block: () -> Unit): Boolean =
    try {
        block()
        println("PASS $name")
        true
    } catch (error: Throwable) {
        println("FAIL $name: ${error.javaClass.name}: ${error.message}")
        false
    }

fun main() {
    val cases = listOf(
        "codecRoundTrip" to ::testCodecRoundTrip,
        "metadataCanonicalOrder" to ::testMetadataCanonicalOrder,
        "rotationRejected" to ::testRotationRejected,
        "quarantinePersistence" to ::testQuarantinePersistence,
        "watchdogScheduleFailure" to ::testWatchdogScheduleFailure,
        "processorOpenAndClose" to ::testProcessorOpenAndClose,
        "capabilitiesParse" to ::testCapabilitiesParse
    )
    var failed = 0
    for ((name, block) in cases) {
        if (!runCase(name, block)) {
            failed += 1
        }
    }
    if (failed != 0) {
        kotlin.system.exitProcess(1)
    }
    println("${cases.size} passed")
}
