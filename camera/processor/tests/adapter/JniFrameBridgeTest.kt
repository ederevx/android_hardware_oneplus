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

private fun specOf(): FrameSpec {
    val lumaLength = 24
    val chromaLength = 8
    return FrameSpec(
        4,
        3,
        FrameFormat.YUV420_PLANAR,
        listOf(
            PlaneSpec(0, 8, lumaLength),
            PlaneSpec(lumaLength, 4, chromaLength),
            PlaneSpec(lumaLength + chromaLength, 4, chromaLength)
        )
    )
}

private fun regionBytes(spec: FrameSpec): Int {
    val last = spec.planes.last()
    return last.offset + last.length
}

private fun directRegion(size: Int): ByteBuffer {
    val buffer = ByteBuffer.allocateDirect(size)
    val bytes = ByteArray(size) { PAD }
    buffer.put(bytes)
    buffer.flip()
    return buffer
}

private fun writeLuma(buffer: ByteBuffer, spec: FrameSpec, base: Int) {
    for (row in 0 until spec.height) {
        val offset = row * spec.planes[0].stride
        for (column in 0 until spec.width) {
            buffer.put(offset + column, (base + row * 16 + column).toByte())
        }
    }
}

private fun writeChroma(buffer: ByteBuffer, spec: FrameSpec, plane: Int, base: Int) {
    val width = (spec.width + 1) / 2
    val rows = (spec.height + 1) / 2
    for (row in 0 until rows) {
        val offset = row * spec.planes[plane].stride
        for (column in 0 until width) {
            buffer.put(offset + column, (base + row * 8 + column).toByte())
        }
    }
}

private fun frameGeometry(spec: FrameSpec, inputs: Int): IntArray {
    val fields = listOf(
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
    return (listOf(inputs) + List(inputs + 1) { fields }.flatten()).toIntArray()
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

private fun testOpensProductionEngine() {
    val processor = NativeFrameProcessor.open(JniFrameBridge())
    check(processor != null)
    processor.close()
}

private fun testProcessesDirectBuffers() {
    val spec = specOf()
    val size = regionBytes(spec)
    val in0 = directRegion(size)
    val in1 = directRegion(size)
    val out = directRegion(size)
    writeLuma(in0, spec, 10)
    writeChroma(in1, spec, 1, 40)
    writeChroma(in1, spec, 2, 70)
    val inputs = listOf(
        FrameBuffers.of(spec, in0),
        FrameBuffers.of(spec, in1)
    )
    val output = FrameBuffers.of(spec, out)
    val processor = NativeFrameProcessor.open(JniFrameBridge())
    check(processor != null)
    val status = processor.process(ProcessingMetadata.EMPTY, inputs, output)
    check(status == ProcessingStatus.OK)
    val luma = output.plane(0)
    val u = output.plane(1)
    val v = output.plane(2)
    for (row in 0 until spec.height) {
        for (column in 0 until spec.width) {
            val index = row * spec.planes[0].stride + column
            check(luma.get(index) == inputs[0].plane(0).get(index))
        }
        for (column in spec.width until spec.planes[0].stride) {
            check(luma.get(row * spec.planes[0].stride + column) == PAD)
        }
    }
    val chromaWidth = (spec.width + 1) / 2
    val chromaRows = (spec.height + 1) / 2
    for (row in 0 until chromaRows) {
        for (column in 0 until chromaWidth) {
            val uIndex = row * spec.planes[1].stride + column
            val vIndex = row * spec.planes[2].stride + column
            check(u.get(uIndex) == inputs[1].plane(1).get(uIndex))
            check(v.get(vIndex) == inputs[1].plane(2).get(vIndex))
        }
        for (column in chromaWidth until spec.planes[1].stride) {
            check(u.get(row * spec.planes[1].stride + column) == PAD)
            check(v.get(row * spec.planes[2].stride + column) == PAD)
        }
    }
    processor.close()
}

private fun testRejectsHeapBuffers() {
    val spec = specOf()
    val size = regionBytes(spec)
    val input = FrameBuffers.of(spec, ByteBuffer.wrap(ByteArray(size) { PAD }))
    val output = FrameBuffers.of(spec, ByteBuffer.wrap(ByteArray(size) { PAD }))
    val processor = NativeFrameProcessor.open(JniFrameBridge())
    check(processor != null)
    check(
        processor.process(ProcessingMetadata.EMPTY, listOf(input), output) ==
            ProcessingStatus.INVALID_FRAME
    )
    processor.close()
}

private fun testRejectsShortGeometryAndPlanes() {
    val bridge = JniFrameBridge()
    val handle = bridge.open()
    check(handle != 0L)
    val spec = specOf()
    val direct = directRegion(regionBytes(spec))
    val planes = Array(6) { direct }
    check(bridge.process(handle, IntArray(1), planes) == NativeFrameProcessor.NATIVE_INVALID)
    check(
        bridge.process(handle, frameGeometry(spec, 1), emptyArray()) ==
            NativeFrameProcessor.NATIVE_INVALID
    )
    bridge.close(handle)
}

private fun testCloseTwiceAndProcessAfterClose() {
    val spec = specOf()
    val size = regionBytes(spec)
    val input = FrameBuffers.of(spec, directRegion(size))
    val output = FrameBuffers.of(spec, directRegion(size))
    val processor = NativeFrameProcessor.open(JniFrameBridge())
    check(processor != null)
    processor.close()
    processor.close()
    check(
        processor.process(ProcessingMetadata.EMPTY, listOf(input), output) ==
            ProcessingStatus.NOT_OPEN
    )
}

fun main() {
    val library = System.getProperty("opcamera.adapter.lib")
    if (library == null) {
        error("opcamera.adapter.lib is required")
    }
    System.load(library)
    val cases = listOf(
        "opensProductionEngine" to ::testOpensProductionEngine,
        "processesDirectBuffers" to ::testProcessesDirectBuffers,
        "rejectsHeapBuffers" to ::testRejectsHeapBuffers,
        "rejectsShortGeometryAndPlanes" to ::testRejectsShortGeometryAndPlanes,
        "closeTwiceAndProcessAfterClose" to ::testCloseTwiceAndProcessAfterClose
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
