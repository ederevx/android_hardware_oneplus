/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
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

package org.lineageos.opcamera.processor

import java.nio.ByteBuffer
import org.lineageos.opcamera.processing.FrameBuffers
import org.lineageos.opcamera.processing.FrameFormat
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.PlaneSpec
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingStatus

private const val PAD = 0xEE.toByte()

private fun specOf(
    width: Int,
    height: Int,
    lumaStride: Int,
    chromaStride: Int,
    lumaLength: Int = lumaStride * height,
    chromaLength: Int = chromaStride * ((height + 1) / 2)
): FrameSpec = FrameSpec(
    width,
    height,
    FrameFormat.YUV420_PLANAR,
    listOf(
        PlaneSpec(0, lumaStride, lumaLength),
        PlaneSpec(lumaLength, chromaStride, chromaLength),
        PlaneSpec(lumaLength + chromaLength, chromaStride, chromaLength)
    )
)

private fun smallSpec(
    width: Int = 4,
    height: Int = 3,
    lumaStride: Int = 8,
    chromaStride: Int = 2
): FrameSpec = specOf(width, height, lumaStride, chromaStride)

private fun regionBytes(spec: FrameSpec): Int {
    val last = spec.planes.last()
    return last.offset + last.length
}

private fun frameOf(spec: FrameSpec, bytes: ByteArray): FrameBuffers =
    FrameBuffers.of(spec, ByteBuffer.wrap(bytes))

private fun paddedInput(spec: FrameSpec): ByteArray {
    val bytes = ByteArray(regionBytes(spec)) { PAD }
    for (row in 0 until spec.height) {
        val base = row * spec.planes[0].stride
        for (column in 0 until spec.width) {
            bytes[base + column] = (10 + row * 40 + column * 10).toByte()
        }
    }
    return bytes
}

private fun outputLuma(buffers: FrameBuffers, length: Int): ByteArray {
    val plane = buffers.plane(0)
    val out = ByteArray(length)
    plane.position(0)
    plane.get(out)
    return out
}

private fun outputChroma(buffers: FrameBuffers, plane: Int, length: Int): ByteArray {
    val buffer = buffers.plane(plane)
    val out = ByteArray(length)
    buffer.position(0)
    buffer.get(out)
    return out
}

private fun testSmoothsLumaAndCopiesChroma() {
    val spec = smallSpec()
    val input = paddedInput(spec)
    val chromaOffset = spec.planes[1].offset
    for (index in 0 until 8) {
        input[chromaOffset + index] = (index + 1).toByte()
    }
    val outputBytes = ByteArray(regionBytes(spec)) { PAD }
    val output = frameOf(spec, outputBytes)
    val processor = LumaSmoothFrameProcessor()
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(frameOf(spec, input)),
            output
        ) == ProcessingStatus.OK
    )
    val expectedRows = listOf(
        byteArrayOf(13, 20, 30, 38),
        byteArrayOf(53, 60, 70, 78),
        byteArrayOf(93, 100, 110, 118)
    )
    val luma = outputLuma(output, spec.planes[0].length)
    for (row in 0 until 3) {
        for (column in 0 until 4) {
            check(luma[row * 8 + column] == expectedRows[row][column]) {
                "row=$row column=$column"
            }
        }
    }
    check(
        outputChroma(output, 1, 4).contentEquals(input.copyOfRange(chromaOffset, chromaOffset + 4))
    )
    check(
        outputChroma(output, 2, 4).contentEquals(input.copyOfRange(chromaOffset + 4, chromaOffset + 8))
    )
}

private fun testPreservesStridePadding() {
    val spec = smallSpec()
    val input = paddedInput(spec)
    val outputBytes = ByteArray(regionBytes(spec)) { PAD }
    val processor = LumaSmoothFrameProcessor()
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(frameOf(spec, input)),
            frameOf(spec, outputBytes)
        ) == ProcessingStatus.OK
    )
    for (row in 0 until 3) {
        val base = row * 8
        for (column in 4 until 8) {
            check(outputBytes[base + column] == PAD) {
                "row=$row column=$column"
            }
        }
    }
}

private fun testRejectsMismatchedDimensions() {
    val sourceSpec = smallSpec()
    val targetSpec = smallSpec(width = 5)
    val outputBytes = ByteArray(regionBytes(targetSpec)) { PAD }
    val processor = LumaSmoothFrameProcessor()
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(frameOf(sourceSpec, paddedInput(sourceSpec))),
            frameOf(targetSpec, outputBytes)
        ) == ProcessingStatus.INVALID_FRAME
    )
}

private fun testRejectsNonYuv420Format() {
    val sourceSpec = smallSpec()
    val badSource = FrameSpec(
        4,
        3,
        0x22,
        sourceSpec.planes
    )
    val targetSpec = smallSpec()
    val processor = LumaSmoothFrameProcessor()
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(frameOf(badSource, paddedInput(sourceSpec))),
            frameOf(targetSpec, ByteArray(regionBytes(targetSpec)) { PAD })
        ) == ProcessingStatus.INVALID_FRAME
    )
}

private fun testRejectsStrideBelowWidth() {
    val badSource = specOf(width = 8, height = 2, lumaStride = 4, chromaStride = 4)
    val targetSpec = specOf(width = 8, height = 2, lumaStride = 8, chromaStride = 4)
    val processor = LumaSmoothFrameProcessor()
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(frameOf(badSource, ByteArray(regionBytes(badSource)) { PAD })),
            frameOf(targetSpec, ByteArray(regionBytes(targetSpec)) { PAD })
        ) == ProcessingStatus.INVALID_FRAME
    )
}

private fun testRejectsShortPlaneLength() {
    val badSource = specOf(
        width = 4,
        height = 3,
        lumaStride = 8,
        chromaStride = 2,
        lumaLength = 16,
        chromaLength = 4
    )
    val targetSpec = smallSpec()
    val processor = LumaSmoothFrameProcessor()
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(frameOf(badSource, ByteArray(regionBytes(badSource)) { PAD })),
            frameOf(targetSpec, ByteArray(regionBytes(targetSpec)) { PAD })
        ) == ProcessingStatus.INVALID_FRAME
    )
}

private fun testRejectsChromaStrideBelowHalfWidth() {
    val badSource = specOf(
        width = 8,
        height = 2,
        lumaStride = 8,
        chromaStride = 1,
        lumaLength = 16,
        chromaLength = 1
    )
    val targetSpec = specOf(width = 8, height = 2, lumaStride = 8, chromaStride = 4)
    val processor = LumaSmoothFrameProcessor()
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(frameOf(badSource, ByteArray(regionBytes(badSource)) { PAD })),
            frameOf(targetSpec, ByteArray(regionBytes(targetSpec)) { PAD })
        ) == ProcessingStatus.INVALID_FRAME
    )
}

private fun testClosedBackendReturnsNotOpen() {
    val spec = smallSpec()
    val processor = LumaSmoothFrameProcessor()
    processor.close()
    processor.close()
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(frameOf(spec, paddedInput(spec))),
            frameOf(spec, ByteArray(regionBytes(spec)) { PAD })
        ) == ProcessingStatus.NOT_OPEN
    )
}

private fun selfCheckSpec(): FrameSpec {
    val frame = ProcessingSelfCheckFrame
    val chromaWidth = (frame.WIDTH + 1) / 2
    val chromaRows = (frame.HEIGHT + 1) / 2
    val chromaBytes = chromaWidth * chromaRows
    return FrameSpec(
        frame.WIDTH,
        frame.HEIGHT,
        FrameFormat.YUV420_PLANAR,
        listOf(
            PlaneSpec(0, frame.LUMA_STRIDE, frame.LUMA_BYTES),
            PlaneSpec(frame.LUMA_BYTES, chromaWidth, chromaBytes),
            PlaneSpec(frame.LUMA_BYTES + chromaBytes, chromaWidth, chromaBytes)
        )
    )
}

private fun runSelfCheck(spec: FrameSpec): ByteArray {
    val frame = ProcessingSelfCheckFrame
    val inputBytes = ByteArray(regionBytes(spec)) { frame.PAD }
    val luma = frame.luma()
    luma.copyInto(inputBytes, 0)
    val outputBytes = ByteArray(regionBytes(spec)) { frame.PAD }
    val output = frameOf(spec, outputBytes)
    val processor = LumaSmoothFrameProcessor()
    val status = processor.process(
        ProcessingMetadata.EMPTY,
        listOf(frameOf(spec, inputBytes)),
        output
    )
    check(status == ProcessingStatus.OK)
    val result = outputLuma(output, frame.LUMA_BYTES)
    processor.close()
    return result
}

private fun testSelfCheckFrameIsDeterministic() {
    val spec = selfCheckSpec()
    val first = runSelfCheck(spec)
    val second = runSelfCheck(spec)
    check(first.contentEquals(second))
    check(ProcessingSelfCheckFrame.paddingIntact(first))
    val inputDigest = ProcessingSelfCheckFrame.activeDigest(ProcessingSelfCheckFrame.luma())
    val outputDigest = ProcessingSelfCheckFrame.activeDigest(first)
    val line = "selfcheck-in=${java.lang.Long.toHexString(inputDigest)}" +
        " selfcheck-out=${java.lang.Long.toHexString(outputDigest)}"
    println(line)
    println(line)
}

private fun testSelfCheckOutputRejectsCorruptedPadding() {
    val output = runSelfCheck(selfCheckSpec())
    check(ProcessingSelfCheckFrame.paddingIntact(output))
    output[ProcessingSelfCheckFrame.WIDTH] =
        (output[ProcessingSelfCheckFrame.WIDTH].toInt() xor 1).toByte()
    check(!ProcessingSelfCheckFrame.paddingIntact(output))
}

private fun testSelfCheckOutputRejectsTruncation() {
    val output = runSelfCheck(selfCheckSpec())
    check(ProcessingSelfCheckFrame.paddingIntact(output))
    check(!ProcessingSelfCheckFrame.paddingIntact(output.copyOf(output.size - 1)))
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
        "smoothsLumaAndCopiesChroma" to ::testSmoothsLumaAndCopiesChroma,
        "preservesStridePadding" to ::testPreservesStridePadding,
        "rejectsMismatchedDimensions" to ::testRejectsMismatchedDimensions,
        "rejectsNonYuv420Format" to ::testRejectsNonYuv420Format,
        "rejectsStrideBelowWidth" to ::testRejectsStrideBelowWidth,
        "rejectsShortPlaneLength" to ::testRejectsShortPlaneLength,
        "rejectsChromaStrideBelowHalfWidth" to ::testRejectsChromaStrideBelowHalfWidth,
        "closedBackendReturnsNotOpen" to ::testClosedBackendReturnsNotOpen,
        "selfCheckFrameIsDeterministic" to ::testSelfCheckFrameIsDeterministic,
        "selfCheckOutputRejectsCorruptedPadding" to ::testSelfCheckOutputRejectsCorruptedPadding,
        "selfCheckOutputRejectsTruncation" to ::testSelfCheckOutputRejectsTruncation
    )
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
