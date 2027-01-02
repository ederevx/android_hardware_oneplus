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

private fun frameSetOf(count: Int): FrameSetSpec =
    FrameSetSpec((0 until count).map { frameAt(it * REGION_BYTES) })

private fun superPhotoFrame(base: Int): FrameSpec {
    val width = 640
    val height = 480
    val y = width * height
    val chroma = y / 4

    return FrameSpec(
        width,
        height,
        FrameFormat.YUV420_PLANAR,
        listOf(
            PlaneSpec(base, width, y),
            PlaneSpec(base + y, width / 2, chroma),
            PlaneSpec(base + y + chroma, width / 2, chroma)
        )
    )
}

private fun requestWithMetadata(metadata: ProcessingMetadata): ProcessingRequest =
    ProcessingRequest(
        FrameSetSpec(listOf(validSpec())),
        validSpec(),
        metadata
    )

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

private fun testFrameSetSpecParcelRoundTrip() {
    for (count in listOf(1, 2, ProcessingLimits.MAX_INPUT_FRAMES)) {
        val set = frameSetOf(count)
        val parcel = Parcel()
        set.writeToParcel(parcel, 0)
        parcel.reset()
        val copy = FrameSetSpec.CREATOR.createFromParcel(parcel)
        check(copy.frames.size == count)
        for (index in 0 until count) {
            check(copy.frames[index] !== set.frames[index])
            check(copy.frames[index].width == 4)
            check(copy.frames[index].height == 4)
            check(copy.frames[index].format == FrameFormat.YUV420_PLANAR)
            check(
                copy.frames[index].planes.map { Triple(it.offset, it.stride, it.length) } ==
                    set.frames[index].planes.map { Triple(it.offset, it.stride, it.length) }
            )
        }
    }

    val mutable = ArrayList<FrameSpec>()
    mutable.add(validSpec())
    val immutable = FrameSetSpec(mutable)
    mutable.clear()
    check(immutable.frames.size == 1)

    for (count in listOf(ProcessingLimits.MAX_INPUT_FRAMES + 1, -1)) {
        val parcel = Parcel()
        parcel.writeInt(count)
        parcel.reset()
        expectBadParcelable {
            FrameSetSpec.CREATOR.createFromParcel(parcel)
        }
    }
}

private fun testMetadataParcelRoundTrip() {
    val sourceInts = intArrayOf(1, 2, 3, 4)
    val arrayEntry = MetadataEntry(
        ProcessingMetadata.KEY_FACE_RECTS,
        ProcessingMetadata.TYPE_INT_ARRAY,
        0,
        0f,
        sourceInts
    )
    sourceInts[0] = 99
    check(arrayEntry.ints.contentEquals(intArrayOf(1, 2, 3, 4)))

    val entries = listOf(
        MetadataEntry(42, ProcessingMetadata.TYPE_INT, 123, 0f, intArrayOf()),
        MetadataEntry(
            ProcessingMetadata.KEY_STRENGTH,
            ProcessingMetadata.TYPE_FLOAT,
            0,
            1.5f,
            intArrayOf()
        ),
        arrayEntry
    )
    val mutableEntries = entries.toMutableList()
    val metadata = ProcessingMetadata(mutableEntries)
    mutableEntries.clear()
    check(metadata.entries.size == 3)
    check(metadata.entries[2].ints.contentEquals(intArrayOf(1, 2, 3, 4)))
    check(ProcessingMetadata.EMPTY.entries.isEmpty())

    val parcel = Parcel()
    metadata.writeToParcel(parcel, 0)
    parcel.reset()
    val copy = ProcessingMetadata.CREATOR.createFromParcel(parcel)
    check(copy.entries.size == 3)
    check(copy.entries[0].key == 42)
    check(copy.entries[0].type == ProcessingMetadata.TYPE_INT)
    check(copy.entries[0].intValue == 123)
    check(copy.entries[0].floatValue == 0f)
    check(copy.entries[0].ints.isEmpty())
    check(copy.entries[1].key == ProcessingMetadata.KEY_STRENGTH)
    check(copy.entries[1].type == ProcessingMetadata.TYPE_FLOAT)
    check(copy.entries[1].intValue == 0)
    check(copy.entries[1].floatValue == 1.5f)
    check(copy.entries[1].ints.isEmpty())
    check(copy.entries[2].key == ProcessingMetadata.KEY_FACE_RECTS)
    check(copy.entries[2].type == ProcessingMetadata.TYPE_INT_ARRAY)
    check(copy.entries[2].ints.contentEquals(intArrayOf(1, 2, 3, 4)))

    val overInts = Parcel()
    overInts.writeInt(ProcessingMetadata.KEY_FACE_RECTS)
    overInts.writeInt(ProcessingMetadata.TYPE_INT_ARRAY)
    overInts.writeInt(0)
    overInts.writeFloat(0f)
    overInts.writeInt(ProcessingLimits.MAX_METADATA_INTS + 1)
    overInts.reset()
    expectBadParcelable {
        MetadataEntry.CREATOR.createFromParcel(overInts)
    }

    val overEntries = Parcel()
    overEntries.writeInt(ProcessingLimits.MAX_METADATA_ENTRIES + 1)
    overEntries.reset()
    expectBadParcelable {
        ProcessingMetadata.CREATOR.createFromParcel(overEntries)
    }
}

private fun testProcessingRequestParcelRoundTrip() {
    val metadata = ProcessingMetadata(listOf(
        MetadataEntry(
            ProcessingMetadata.KEY_STRENGTH,
            ProcessingMetadata.TYPE_FLOAT,
            0,
            0.75f,
            intArrayOf()
        ),
        MetadataEntry(
            ProcessingMetadata.KEY_FACE_RECTS,
            ProcessingMetadata.TYPE_INT_ARRAY,
            0,
            0f,
            intArrayOf(1, 2, 3, 4)
        )
    ))
    val request = ProcessingRequest(
        FrameSetSpec(listOf(frameAt(0), frameAt(REGION_BYTES))),
        validSpec(),
        metadata
    )
    val parcel = Parcel()
    request.writeToParcel(parcel, 0)
    parcel.reset()
    val copy = ProcessingRequest.CREATOR.createFromParcel(parcel)
    check(copy.inputs.frames.size == 2)
    check(copy.inputs.frames[1].planes[0].offset == REGION_BYTES)
    check(copy.output.width == 4)
    check(copy.output.height == 4)
    check(copy.output.planes.size == 3)
    check(copy.metadata.entries.size == 2)
    check(copy.metadata.entries[0].floatValue == 0.75f)
    check(copy.metadata.entries[1].ints.contentEquals(intArrayOf(1, 2, 3, 4)))
}

private fun testMinimumPlaneLengthEvenAndOdd() {
    check(FrameFormat.minimumPlaneLength(4, 4, 0, 4) == 16L)
    check(FrameFormat.minimumPlaneLength(4, 4, 1, 2) == 4L)
    check(FrameFormat.minimumPlaneLength(4, 4, 2, 2) == 4L)
    check(FrameFormat.minimumPlaneLength(5, 5, 0, 8) == 40L)
    check(FrameFormat.minimumPlaneLength(5, 5, 1, 8) == 24L)
    check(FrameFormat.minimumPlaneLength(5, 5, 2, 8) == 24L)
    check(
        FrameFormat.minimumPlaneLength(
            Int.MAX_VALUE,
            Int.MAX_VALUE,
            0,
            Int.MAX_VALUE
        ) == Int.MAX_VALUE.toLong() * Int.MAX_VALUE.toLong()
    )
    check(
        FrameFormat.minimumPlaneLength(
            Int.MAX_VALUE,
            Int.MAX_VALUE,
            1,
            Int.MAX_VALUE
        ) == (Int.MAX_VALUE.toLong() + 1L) / 2L * Int.MAX_VALUE.toLong()
    )
}

private fun testCheckRequestMatchesSingleFrameCheck() {
    val inputSpecs = listOf(
        validSpec(),
        specWith(width = 0),
        specWith(width = ProcessingLimits.MAX_DIMENSION + 1),
        specWith(formatCode = 0x22),
        specWith(planes = validPlanes().take(2)),
        specWith(planes = listOf(PlaneSpec(0, 4, 15)) + validPlanes().drop(1))
    )
    for (spec in inputSpecs) {
        val expected = ProcessingLimits.check(spec, REGION_BYTES)
        val actual = ProcessingLimits.checkRequest(
            ProcessingRequest(
                FrameSetSpec(listOf(spec)),
                validSpec(),
                ProcessingMetadata.EMPTY
            ),
            REGION_BYTES,
            REGION_BYTES
        )
        check(actual == expected)
    }
    val outputSpecs = listOf(
        validSpec(),
        specWith(width = ProcessingLimits.MAX_DIMENSION + 1),
        specWith(planes = listOf(PlaneSpec(0, 4, 15)) + validPlanes().drop(1))
    )
    for (spec in outputSpecs) {
        val expected = ProcessingLimits.check(spec, REGION_BYTES)
        val actual = ProcessingLimits.checkRequest(
            ProcessingRequest(
                FrameSetSpec(listOf(validSpec())),
                spec,
                ProcessingMetadata.EMPTY
            ),
            REGION_BYTES,
            REGION_BYTES
        )
        check(actual == expected)
    }
    check(
        ProcessingLimits.checkRequest(
            ProcessingRequest(
                FrameSetSpec(listOf(validSpec())),
                validSpec(),
                ProcessingMetadata.EMPTY
            ),
            REGION_BYTES,
            REGION_BYTES - 1
        ) == ProcessingStatus.INVALID_FRAME
    )
}

private fun testCheckRequestAcceptsFourFrames() {
    val metadata = ProcessingMetadata(listOf(
        MetadataEntry(
            ProcessingMetadata.KEY_STRENGTH,
            ProcessingMetadata.TYPE_FLOAT,
            0,
            0.5f,
            intArrayOf()
        ),
        MetadataEntry(
            ProcessingMetadata.KEY_FRAME_ROLES,
            ProcessingMetadata.TYPE_INT_ARRAY,
            0,
            0f,
            intArrayOf(
                ProcessingMetadata.ROLE_DEFAULT,
                ProcessingMetadata.ROLE_DARK,
                ProcessingMetadata.ROLE_LIGHT,
                ProcessingMetadata.ROLE_REFERENCE
            )
        ),
        MetadataEntry(
            ProcessingMetadata.KEY_FACE_RECTS,
            ProcessingMetadata.TYPE_INT_ARRAY,
            0,
            0f,
            intArrayOf(1, 2, 3, 4)
        )
    ))
    val request = ProcessingRequest(
        frameSetOf(ProcessingLimits.MAX_INPUT_FRAMES),
        validSpec(),
        metadata
    )
    check(
        ProcessingLimits.checkRequest(
            request,
            ProcessingLimits.MAX_INPUT_FRAMES * REGION_BYTES,
            REGION_BYTES
        ) == ProcessingStatus.OK
    )
}

private fun testCheckRequestRejectsCrossFrameLayout() {
    val overlapFrames = FrameSetSpec(listOf(
        frameAt(0),
        FrameSpec(
            4,
            4,
            FrameFormat.YUV420_PLANAR,
            listOf(
                PlaneSpec(20, 4, 16),
                PlaneSpec(36, 2, 4),
                PlaneSpec(40, 2, 4)
            )
        )
    ))
    check(
        ProcessingLimits.checkRequest(
            ProcessingRequest(overlapFrames, validSpec(), ProcessingMetadata.EMPTY),
            48,
            REGION_BYTES
        ) == ProcessingStatus.INVALID_FRAME
    )
    val descendingFrames = FrameSetSpec(listOf(
        frameAt(REGION_BYTES),
        frameAt(0)
    ))
    check(
        ProcessingLimits.checkRequest(
            ProcessingRequest(descendingFrames, validSpec(), ProcessingMetadata.EMPTY),
            48,
            REGION_BYTES
        ) == ProcessingStatus.INVALID_FRAME
    )
}

private fun testCheckRequestRejectsLimitsAndEmptyInputs() {
    check(
        ProcessingLimits.checkRequest(
            ProcessingRequest(
                FrameSetSpec(emptyList()),
                validSpec(),
                ProcessingMetadata.EMPTY
            ),
            REGION_BYTES,
            REGION_BYTES
        ) == ProcessingStatus.INVALID_FRAME
    )
    check(
        ProcessingLimits.checkRequest(
            ProcessingRequest(
                frameSetOf(ProcessingLimits.MAX_INPUT_FRAMES + 1),
                validSpec(),
                ProcessingMetadata.EMPTY
            ),
            (ProcessingLimits.MAX_INPUT_FRAMES + 1) * REGION_BYTES,
            REGION_BYTES
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
    check(
        ProcessingLimits.checkRequest(
            ProcessingRequest(
                FrameSetSpec(listOf(validSpec())),
                validSpec(),
                ProcessingMetadata.EMPTY
            ),
            ProcessingLimits.MAX_REGION_BYTES + 1,
            REGION_BYTES
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
    check(
        ProcessingLimits.checkRequest(
            ProcessingRequest(
                FrameSetSpec(listOf(validSpec())),
                validSpec(),
                ProcessingMetadata.EMPTY
            ),
            REGION_BYTES,
            ProcessingLimits.MAX_REGION_BYTES + 1
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
    val tooManyEntries = ProcessingMetadata(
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
    check(
        ProcessingLimits.checkRequest(
            requestWithMetadata(tooManyEntries),
            REGION_BYTES,
            REGION_BYTES
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
    val tooManyInts = ProcessingMetadata(listOf(
        MetadataEntry(
            ProcessingMetadata.KEY_STRENGTH,
            ProcessingMetadata.TYPE_FLOAT,
            0,
            0f,
            IntArray(ProcessingLimits.MAX_METADATA_INTS)
        ),
        MetadataEntry(
            ProcessingMetadata.KEY_FRAME_ROLES,
            ProcessingMetadata.TYPE_INT_ARRAY,
            0,
            0f,
            IntArray(ProcessingLimits.MAX_METADATA_INTS)
        ),
        MetadataEntry(
            ProcessingMetadata.KEY_FACE_RECTS,
            ProcessingMetadata.TYPE_INT_ARRAY,
            0,
            0f,
            IntArray(ProcessingLimits.MAX_METADATA_INTS)
        )
    ))
    check(
        ProcessingLimits.checkRequest(
            requestWithMetadata(tooManyInts),
            REGION_BYTES,
            REGION_BYTES
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
}

private fun testCheckRequestRejectsMalformedMetadata() {
    val valid = ProcessingMetadata(listOf(
        MetadataEntry(
            ProcessingMetadata.KEY_STRENGTH,
            ProcessingMetadata.TYPE_FLOAT,
            0,
            0f,
            intArrayOf()
        ),
        MetadataEntry(
            ProcessingMetadata.KEY_FRAME_ROLES,
            ProcessingMetadata.TYPE_INT_ARRAY,
            0,
            0f,
            intArrayOf(ProcessingMetadata.ROLE_DEFAULT)
        ),
        MetadataEntry(
            ProcessingMetadata.KEY_FACE_RECTS,
            ProcessingMetadata.TYPE_INT_ARRAY,
            0,
            0f,
            intArrayOf(1, 2, 3, 4)
        )
    ))
    check(
        ProcessingLimits.checkRequest(
            requestWithMetadata(valid),
            REGION_BYTES,
            REGION_BYTES
        ) == ProcessingStatus.OK
    )
    val invalid = listOf(
        ProcessingMetadata(listOf(
            MetadataEntry(99, ProcessingMetadata.TYPE_INT, 0, 0f, intArrayOf())
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_STRENGTH,
                ProcessingMetadata.TYPE_INT,
                0,
                0f,
                intArrayOf()
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FRAME_ROLES,
                ProcessingMetadata.TYPE_INT,
                0,
                0f,
                intArrayOf()
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_STRENGTH,
                ProcessingMetadata.TYPE_FLOAT,
                0,
                0f,
                intArrayOf()
            ),
            MetadataEntry(
                ProcessingMetadata.KEY_STRENGTH,
                ProcessingMetadata.TYPE_FLOAT,
                0,
                1f,
                intArrayOf()
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_STRENGTH,
                ProcessingMetadata.TYPE_FLOAT,
                1,
                0f,
                intArrayOf()
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_STRENGTH,
                ProcessingMetadata.TYPE_FLOAT,
                0,
                0f,
                intArrayOf(1)
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FACE_RECTS,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                1f,
                intArrayOf(1, 2, 3, 4)
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FACE_RECTS,
                ProcessingMetadata.TYPE_INT_ARRAY,
                1,
                0f,
                intArrayOf(1, 2, 3, 4)
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FACE_RECTS,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                0f,
                intArrayOf(1, 2, 3)
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FACE_RECTS,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                0f,
                intArrayOf()
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FACE_RECTS,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                0f,
                IntArray(ProcessingLimits.MAX_METADATA_INTS + 1)
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FRAME_ROLES,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                0f,
                intArrayOf(0, 1)
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FRAME_ROLES,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                0f,
                intArrayOf(4)
            )
        )),
        ProcessingMetadata(listOf(
            MetadataEntry(
                ProcessingMetadata.KEY_FRAME_ROLES,
                ProcessingMetadata.TYPE_INT_ARRAY,
                0,
                0f,
                intArrayOf(-1)
            )
        ))
    )
    for (metadata in invalid) {
        check(
            ProcessingLimits.checkRequest(
                requestWithMetadata(metadata),
                REGION_BYTES,
                REGION_BYTES
            ) == ProcessingStatus.INVALID_FRAME
        )
    }
}

private fun testSuperPhotoSmokeRequestIsValid() {
    val frameBytes = 640 * 480 * 3 / 2
    val request = ProcessingRequest(
        FrameSetSpec(
            listOf(
                superPhotoFrame(0),
                superPhotoFrame(frameBytes)
            )
        ),
        superPhotoFrame(0),
        ProcessingMetadata.EMPTY
    )

    check(
        ProcessingLimits.checkRequest(
            request,
            frameBytes * 2,
            frameBytes
        ) == ProcessingStatus.OK
    )
    check(
        ProcessingLimits.checkRequest(
            request,
            frameBytes * 2,
            frameBytes - 1
        ) == ProcessingStatus.INVALID_FRAME
    )

    val inputMemory = ByteArray(frameBytes * 2)
    val first = FrameBuffers.of(
        request.inputs.frames[0],
        ByteBuffer.wrap(inputMemory)
    )
    val second = FrameBuffers.of(
        request.inputs.frames[1],
        ByteBuffer.wrap(inputMemory)
    )
    val output = FrameBuffers.of(
        request.output,
        ByteBuffer.wrap(ByteArray(frameBytes))
    )
    try {
        for (buffers in listOf(first, second, output)) {
            val planes = buffers.spec.planes
            for (index in planes.indices) {
                val plane = buffers.plane(index)
                check(plane.position() == 0)
                check(plane.limit() == planes[index].length)
                check(plane.capacity() == planes[index].length)
            }
            check(buffers.plane(0).capacity() == 640 * 480)
            check(buffers.plane(1).capacity() == 320 * 240)
            check(buffers.plane(2).capacity() == 320 * 240)
        }
        check(first.spec.planes[0].offset == 0)
        check(first.spec.planes[2].offset +
            first.spec.planes[2].length == frameBytes)
        check(second.spec.planes[0].offset == frameBytes)
        check(second.spec.planes[0].offset ==
            first.spec.planes[0].offset + frameBytes)
    } finally {
        first.close()
        second.close()
        output.close()
    }
}


private const val HDR_FRAME_BYTES = 4608 * 3456 * 3 / 2

private fun hdrFrame(base: Int): FrameSpec = FrameSpec(
    4608,
    3456,
    FrameFormat.YUV420_PLANAR,
    listOf(
        PlaneSpec(base, 4608, 4608 * 3456),
        PlaneSpec(base + 4608 * 3456, 2304, 2304 * 1728),
        PlaneSpec(base + 4608 * 3456 + 2304 * 1728, 2304, 2304 * 1728)
    )
)

private fun hdrJobValues(cameraId: Int = 0): IntArray {
    val values = IntArray(ProcessingMetadata.HDR_JOB_INTS)
    values[0] = cameraId
    values[1] = cameraId
    values[2] = ProcessingLimits.HDR_WIDTH
    values[3] = ProcessingLimits.HDR_HEIGHT
    values[4] = HDR_FRAME_BYTES
    values[5] = 0x0003
    values[6] = 0x696d7833
    values[7] = if (cameraId == 0) 0x39380000 else 0x37310000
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
    values[20] = ProcessingMetadata.HDR_FRAME_COUNT
    values[21] = 0
    return values
}

private fun hdrRequest(
    job: IntArray = hdrJobValues(),
    roles: IntArray = intArrayOf(
        ProcessingMetadata.ROLE_REFERENCE,
        ProcessingMetadata.ROLE_DARK,
        ProcessingMetadata.ROLE_LIGHT
    ),
    digest: IntArray = IntArray(8) { it + 1 }
): ProcessingRequest = ProcessingRequest(
    FrameSetSpec(listOf(hdrFrame(0), hdrFrame(HDR_FRAME_BYTES), hdrFrame(2 * HDR_FRAME_BYTES))),
    hdrFrame(0),
    ProcessingMetadata(listOf(
        MetadataEntry(
            ProcessingMetadata.KEY_FRAME_ROLES,
            ProcessingMetadata.TYPE_INT_ARRAY,
            0,
            0f,
            roles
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
            digest
        )
    ))
)

private fun testHdrRequestValidation() {
    val request = hdrRequest()
    val inputBytes = 3 * HDR_FRAME_BYTES
    check(
        ProcessingLimits.checkRequest(request, inputBytes, HDR_FRAME_BYTES) ==
            ProcessingStatus.OK
    )
    check(
        ProcessingLimits.checkRequest(
            request,
            ProcessingLimits.HDR_MAX_REGION_BYTES + 1,
            HDR_FRAME_BYTES
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
    check(
        ProcessingLimits.checkRequest(
            hdrRequest(job = hdrJobValues().also { it[7] = 0x37310000 }),
            inputBytes,
            HDR_FRAME_BYTES
        ) == ProcessingStatus.INVALID_FRAME
    )
    check(
        ProcessingLimits.checkRequest(
            hdrRequest(job = hdrJobValues().also { it[5] = 0x0103 }),
            inputBytes,
            HDR_FRAME_BYTES
        ) == ProcessingStatus.INVALID_FRAME
    )
    check(
        ProcessingLimits.checkRequest(
            hdrRequest(roles = intArrayOf(
                ProcessingMetadata.ROLE_DARK,
                ProcessingMetadata.ROLE_DARK,
                ProcessingMetadata.ROLE_LIGHT
            )),
            inputBytes,
            HDR_FRAME_BYTES
        ) == ProcessingStatus.INVALID_FRAME
    )
    check(
        ProcessingLimits.checkRequest(
            hdrRequest(digest = IntArray(8)),
            inputBytes,
            HDR_FRAME_BYTES
        ) == ProcessingStatus.INVALID_FRAME
    )
}

private fun testHdrCapabilityParcelRoundTrip() {
    val capability = HdrCapability(
        "hdr",
        "0",
    4608,
        3456,
        "YUV_420_888",
        "af31ff17eface3edfa9768ae841a3367a354472e944935c7c5db5ce294dd9a90"
    )
    val parcel = Parcel()
    capability.writeToParcel(parcel, 0)
    parcel.reset()
    val copy = HdrCapability.CREATOR.createFromParcel(parcel)
    check(copy.feature == capability.feature)
    check(copy.cameraId == capability.cameraId)
    check(copy.width == capability.width)
    check(copy.height == capability.height)
    check(copy.format == capability.format)
    check(copy.digestSha256 == capability.digestSha256)
    check(ProcessingStatus.BUSY.code == 7)
    check(ProcessingStatus.UNQUALIFIED.code == 8)
    check(ProcessingStatus.METADATA_INVALID.code == 9)
    check(ProcessingStatus.DEADLINE_EXCEEDED.code == 10)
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
        "frameSpecRejectsInvalidPlaneCount" to ::testFrameSpecRejectsInvalidPlaneCount,
        "frameSetSpecParcelRoundTrip" to ::testFrameSetSpecParcelRoundTrip,
        "metadataParcelRoundTrip" to ::testMetadataParcelRoundTrip,
        "processingRequestParcelRoundTrip" to ::testProcessingRequestParcelRoundTrip,
        "minimumPlaneLengthEvenAndOdd" to ::testMinimumPlaneLengthEvenAndOdd,
        "checkRequestMatchesSingleFrameCheck" to ::testCheckRequestMatchesSingleFrameCheck,
        "checkRequestAcceptsFourFrames" to ::testCheckRequestAcceptsFourFrames,
        "checkRequestRejectsCrossFrameLayout" to ::testCheckRequestRejectsCrossFrameLayout,
        "checkRequestRejectsLimitsAndEmptyInputs" to
            ::testCheckRequestRejectsLimitsAndEmptyInputs,
        "checkRequestRejectsMalformedMetadata" to
            ::testCheckRequestRejectsMalformedMetadata,
        "superPhotoSmokeRequestIsValid" to
            ::testSuperPhotoSmokeRequestIsValid,
        "hdrRequestValidation" to ::testHdrRequestValidation,
        "hdrCapabilityParcelRoundTrip" to ::testHdrCapabilityParcelRoundTrip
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
