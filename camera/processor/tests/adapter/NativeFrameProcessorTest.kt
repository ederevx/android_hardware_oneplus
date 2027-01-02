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

private fun specOf(
    width: Int = 4,
    height: Int = 3,
    lumaStride: Int = 8,
    chromaStride: Int = 2
): FrameSpec {
    val lumaLength = lumaStride * height
    val chromaLength = chromaStride * ((height + 1) / 2)
    return FrameSpec(
        width,
        height,
        FrameFormat.YUV420_PLANAR,
        listOf(
            PlaneSpec(0, lumaStride, lumaLength),
            PlaneSpec(lumaLength, chromaStride, chromaLength),
            PlaneSpec(lumaLength + chromaLength, chromaStride, chromaLength)
        )
    )
}

private fun regionBytes(spec: FrameSpec): Int {
    val last = spec.planes.last()
    return last.offset + last.length
}

private fun frameOf(spec: FrameSpec): FrameBuffers =
    FrameBuffers.of(spec, ByteBuffer.wrap(ByteArray(regionBytes(spec))))

private fun runCase(name: String, block: () -> Unit): Boolean =
    try {
        block()
        println("PASS $name")
        true
    } catch (error: Throwable) {
        println("FAIL $name: ${error.javaClass.name}: ${error.message}")
        false
    }

private fun testOpenReturnsNull() {
    val bridge = RecordingFrameBridge()
    bridge.openResult = 0L
    check(NativeFrameProcessor.open(bridge) == null)
    check(bridge.openCalls == 1)
}

private fun testOpenLinkageErrorReturnsNull() {
    val bridge = RecordingFrameBridge()
    bridge.openError = UnsatisfiedLinkError("missing")
    check(NativeFrameProcessor.open(bridge) == null)
    check(bridge.openCalls == 1)
}

private fun testForwardsGeometryAndPlanes() {
    val bridge = RecordingFrameBridge()
    bridge.openResult = 7L
    val processor = NativeFrameProcessor.open(bridge)
    check(processor != null)
    val spec = specOf()
    val status = processor.process(
        ProcessingMetadata.EMPTY,
        listOf(frameOf(spec), frameOf(spec)),
        frameOf(spec)
    )
    check(status == ProcessingStatus.OK)
    check(bridge.processCalls == 1)
    check(bridge.lastHandle == 7L)
    val frameFields = listOf(
        spec.width,
        spec.height,
        spec.formatCode,
        spec.planes[0].stride,
        spec.planes[0].length,
        spec.planes[1].stride,
        spec.planes[1].length,
        spec.planes[2].stride,
        spec.planes[2].length
    )
    check(bridge.lastGeometry!!.toList() == listOf(2) + frameFields + frameFields + frameFields)
    check(bridge.lastPlanes!!.size == 9)
    check(
        bridge.lastPlanes!!.map { it.capacity() }.toList() ==
            listOf(24, 4, 4, 24, 4, 4, 24, 4, 4)
    )
    processor.close()
}

private fun testMapsStatusCodes() {
    val bridge = RecordingFrameBridge()
    val processor = NativeFrameProcessor.open(bridge)
    check(processor != null)
    val spec = specOf()
    val cases = listOf(
        0 to ProcessingStatus.OK,
        1 to ProcessingStatus.INVALID_FRAME,
        2 to ProcessingStatus.BACKEND_UNAVAILABLE,
        3 to ProcessingStatus.BACKEND_FAILURE,
        99 to ProcessingStatus.BACKEND_FAILURE
    )
    for ((code, expected) in cases) {
        bridge.processResult = code
        check(processor.process(ProcessingMetadata.EMPTY, listOf(frameOf(spec)), frameOf(spec)) == expected)
    }
    check(bridge.processCalls == cases.size)
    processor.close()
}

private fun testCloseTwiceAndProcessAfterClose() {
    val bridge = RecordingFrameBridge()
    bridge.openResult = 9L
    val processor = NativeFrameProcessor.open(bridge)
    check(processor != null)
    processor.close()
    processor.close()
    check(bridge.closeCount == 1)
    check(bridge.lastHandle == 9L)
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            listOf(frameOf(specOf())),
            frameOf(specOf())
        ) == ProcessingStatus.NOT_OPEN
    )
    check(bridge.processCalls == 0)
}

private fun testEmptyAndTooManyInputs() {
    val bridge = RecordingFrameBridge()
    val processor = NativeFrameProcessor.open(bridge)
    check(processor != null)
    val spec = specOf()
    check(
        processor.process(ProcessingMetadata.EMPTY, emptyList(), frameOf(spec)) ==
            ProcessingStatus.INVALID_FRAME
    )
    check(
        processor.process(
            ProcessingMetadata.EMPTY,
            List(5) { frameOf(spec) },
            frameOf(spec)
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
    check(bridge.processCalls == 0)
    processor.close()
}

fun main() {
    val cases = listOf(
        "openReturnsNull" to ::testOpenReturnsNull,
        "openLinkageErrorReturnsNull" to ::testOpenLinkageErrorReturnsNull,
        "forwardsGeometryAndPlanes" to ::testForwardsGeometryAndPlanes,
        "mapsStatusCodes" to ::testMapsStatusCodes,
        "closeTwiceAndProcessAfterClose" to ::testCloseTwiceAndProcessAfterClose,
        "emptyAndTooManyInputs" to ::testEmptyAndTooManyInputs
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
