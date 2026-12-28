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

package org.lineageos.opcamera.processing

import android.os.BadParcelableException
import android.os.Parcel
import android.os.SharedMemory
import java.nio.ByteBuffer

private const val REGION_BYTES = 24

private fun validPlanes(): List<PlaneSpec> = listOf(
    PlaneSpec(0, 4, 16),
    PlaneSpec(16, 2, 4),
    PlaneSpec(20, 2, 4)
)

private fun validSpec(): FrameSpec =
    FrameSpec(4, 4, FrameFormat.YUV420_PLANAR, validPlanes())

private fun specWith(
    width: Int = 4,
    height: Int = 4,
    formatCode: Int = FrameFormat.YUV420_PLANAR.code,
    planes: List<PlaneSpec> = validPlanes()
): FrameSpec = FrameSpec(width, height, formatCode, planes)

private fun expectBadParcelable(block: () -> Unit) {
    try {
        block()
    } catch (_: BadParcelableException) {
        return
    }
    error("expected BadParcelableException")
}

private fun testLimitsAcceptsValidFrame() {
    check(ProcessingLimits.check(validSpec(), REGION_BYTES) == ProcessingStatus.OK)
    check(
        ProcessingLimits.check(validSpec(), ProcessingLimits.MAX_REGION_BYTES) ==
            ProcessingStatus.OK
    )
}

private fun testLimitsRejectsZeroDimensions() {
    for (spec in listOf(
        specWith(width = 0),
        specWith(width = -1),
        specWith(height = 0),
        specWith(height = -1)
    )) {
        check(ProcessingLimits.check(spec, REGION_BYTES) == ProcessingStatus.INVALID_FRAME)
    }
}

private fun testLimitsRejectsUnknownFormat() {
    check(
        ProcessingLimits.check(specWith(formatCode = 0x22), REGION_BYTES) ==
            ProcessingStatus.INVALID_FRAME
    )
}

private fun testLimitsRejectsPlaneCountMismatch() {
    val twoPlanes = validPlanes().take(2)
    val fourPlanes = validPlanes() + PlaneSpec(24, 2, 4)
    check(
        ProcessingLimits.check(specWith(planes = twoPlanes), REGION_BYTES) ==
            ProcessingStatus.INVALID_FRAME
    )
    check(
        ProcessingLimits.check(specWith(planes = fourPlanes), REGION_BYTES) ==
            ProcessingStatus.INVALID_FRAME
    )
}

private fun testLimitsRejectsZeroOrNegativeStrideLength() {
    val rest = validPlanes().drop(1)
    val invalidFirstPlanes = listOf(
        PlaneSpec(0, 0, 16),
        PlaneSpec(0, -1, 16),
        PlaneSpec(0, 4, 0),
        PlaneSpec(0, 4, -1)
    )
    for (first in invalidFirstPlanes) {
        val spec = specWith(planes = listOf(first) + rest)
        check(ProcessingLimits.check(spec, REGION_BYTES) == ProcessingStatus.INVALID_FRAME)
    }
}

private fun testLimitsRejectsNegativeOffset() {
    val rest = validPlanes().drop(1)
    val spec = specWith(planes = listOf(PlaneSpec(-1, 4, 16)) + rest)
    check(ProcessingLimits.check(spec, REGION_BYTES) == ProcessingStatus.INVALID_FRAME)
}

private fun testLimitsRejectsOverlappingPlanes() {
    val planes = listOf(
        PlaneSpec(0, 4, 16),
        PlaneSpec(8, 2, 4),
        PlaneSpec(20, 2, 4)
    )
    check(ProcessingLimits.check(specWith(planes = planes), REGION_BYTES) ==
        ProcessingStatus.INVALID_FRAME)

    val reversed = listOf(
        PlaneSpec(16, 2, 4),
        PlaneSpec(0, 4, 16),
        PlaneSpec(20, 2, 4)
    )
    check(ProcessingLimits.check(specWith(planes = reversed), REGION_BYTES) ==
        ProcessingStatus.INVALID_FRAME)
}

private fun testLimitsRejectsPlaneEndBeyondRegion() {
    check(
        ProcessingLimits.check(validSpec(), REGION_BYTES - 1) ==
            ProcessingStatus.INVALID_FRAME
    )
}

private fun testLimitsRejectsIntOverflowAtOffsetMax() {
    val planes = listOf(
        PlaneSpec(0, 4, 16),
        PlaneSpec(16, 2, 4),
        PlaneSpec(Int.MAX_VALUE, 2, 1)
    )
    check(
        ProcessingLimits.check(specWith(planes = planes), REGION_BYTES) ==
            ProcessingStatus.INVALID_FRAME
    )
}

private fun testLimitsRejectsDimensionAboveMax() {
    check(
        ProcessingLimits.check(
            specWith(width = ProcessingLimits.MAX_DIMENSION + 1),
            REGION_BYTES
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
    check(
        ProcessingLimits.check(
            specWith(height = ProcessingLimits.MAX_DIMENSION + 1),
            REGION_BYTES
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
}

private fun testLimitsValidatesRegionBounds() {
    check(ProcessingLimits.check(validSpec(), 0) == ProcessingStatus.INVALID_FRAME)
    check(ProcessingLimits.check(validSpec(), -1) == ProcessingStatus.INVALID_FRAME)
    check(
        ProcessingLimits.check(validSpec(), ProcessingLimits.MAX_REGION_BYTES + 1) ==
            ProcessingStatus.LIMIT_EXCEEDED
    )
}

private fun testFrameBuffersOfSlicesPlanes() {
    val bytes = ByteArray(REGION_BYTES) { (it + 1).toByte() }
    val spec = validSpec()
    val buffers = FrameBuffers.of(spec, ByteBuffer.wrap(bytes))
    try {
        check(buffers.spec === spec)
        for ((index, planeSpec) in spec.planes.withIndex()) {
            val plane = buffers.plane(index)
            check(plane.position() == 0)
            check(plane.limit() == planeSpec.length)
            check(plane.capacity() == planeSpec.length)
            for (offset in 0 until planeSpec.length) {
                check(plane.get(offset) == bytes[planeSpec.offset + offset])
            }
        }
        val first = buffers.plane(0)
        val second = buffers.plane(0)
        check(first !== second)
        first.position(1)
        check(buffers.plane(0).position() == 0)
    } finally {
        buffers.close()
    }
}

private fun testFrameBuffersCloseIsIdempotent() {
    var releases = 0
    val buffers = FrameBuffers.of(validSpec(), ByteBuffer.allocate(REGION_BYTES)) {
        releases += 1
    }
    buffers.close()
    buffers.close()
    check(releases == 1)
}

private fun testFrameBuffersMapCleansUpAfterSliceFailure() {
    SharedMemory.resetUnmapCount()
    val memory = SharedMemory(REGION_BYTES)
    val spec = specWith(
        planes = listOf(
            PlaneSpec(0, 4, 16),
            PlaneSpec(16, 2, 4),
            PlaneSpec(20, 2, 10)
        )
    )
    try {
        FrameBuffers.map(spec, memory)
        error("expected slice failure")
    } catch (_: IllegalArgumentException) {
    }
    check(memory.mapCount == 1)
    check(memory.closeCount == 1)
    check(SharedMemory.unmapCount == 1)
}

private fun testFrameSpecParcelRoundTrip() {
    val spec = FrameSpec(4, 4, FrameFormat.YUV420_PLANAR, validPlanes())
    val parcel = Parcel()
    spec.writeToParcel(parcel, 0)
    parcel.reset()
    val copy = FrameSpec.CREATOR.createFromParcel(parcel)
    check(copy.width == spec.width)
    check(copy.height == spec.height)
    check(copy.formatCode == spec.formatCode)
    check(copy.format == FrameFormat.YUV420_PLANAR)
    check(copy.planes.size == spec.planes.size)
    for (index in spec.planes.indices) {
        val expectedPlane = spec.planes[index]
        val actualPlane = copy.planes[index]
        check(actualPlane !== expectedPlane)
        check(actualPlane.offset == expectedPlane.offset)
        check(actualPlane.stride == expectedPlane.stride)
        check(actualPlane.length == expectedPlane.length)
    }
    check(PlaneSpec(1, 2, 3) != PlaneSpec(1, 2, 3))
}

private fun testPlaneSpecUnmarshalIsTotal() {
    val parcel = Parcel()
    parcel.writeInt(-1)
    parcel.writeInt(0)
    parcel.writeInt(-7)
    parcel.reset()
    val plane = PlaneSpec.CREATOR.createFromParcel(parcel)
    check(plane.offset == -1)
    check(plane.stride == 0)
    check(plane.length == -7)
}

private fun testFrameSpecRejectsInvalidPlaneCount() {
    for (count in listOf(ProcessingLimits.MAX_PLANES + 1, -1)) {
        val parcel = Parcel()
        parcel.writeInt(4)
        parcel.writeInt(4)
        parcel.writeInt(FrameFormat.YUV420_PLANAR.code)
        parcel.writeInt(count)
        parcel.reset()
        expectBadParcelable {
            FrameSpec.CREATOR.createFromParcel(parcel)
        }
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
        "limitsAcceptsValidFrame" to ::testLimitsAcceptsValidFrame,
        "limitsRejectsZeroDimensions" to ::testLimitsRejectsZeroDimensions,
        "limitsRejectsUnknownFormat" to ::testLimitsRejectsUnknownFormat,
        "limitsRejectsPlaneCountMismatch" to ::testLimitsRejectsPlaneCountMismatch,
        "limitsRejectsZeroOrNegativeStrideLength" to
            ::testLimitsRejectsZeroOrNegativeStrideLength,
        "limitsRejectsNegativeOffset" to ::testLimitsRejectsNegativeOffset,
        "limitsRejectsOverlappingPlanes" to ::testLimitsRejectsOverlappingPlanes,
        "limitsRejectsPlaneEndBeyondRegion" to ::testLimitsRejectsPlaneEndBeyondRegion,
        "limitsRejectsIntOverflowAtOffsetMax" to ::testLimitsRejectsIntOverflowAtOffsetMax,
        "limitsRejectsDimensionAboveMax" to ::testLimitsRejectsDimensionAboveMax,
        "limitsValidatesRegionBounds" to ::testLimitsValidatesRegionBounds,
        "frameBuffersOfSlicesPlanes" to ::testFrameBuffersOfSlicesPlanes,
        "frameBuffersCloseIsIdempotent" to ::testFrameBuffersCloseIsIdempotent,
        "frameBuffersMapCleansUpAfterSliceFailure" to
            ::testFrameBuffersMapCleansUpAfterSliceFailure,
        "frameSpecParcelRoundTrip" to ::testFrameSpecParcelRoundTrip,
        "planeSpecUnmarshalIsTotal" to ::testPlaneSpecUnmarshalIsTotal,
        "frameSpecRejectsInvalidPlaneCount" to ::testFrameSpecRejectsInvalidPlaneCount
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
