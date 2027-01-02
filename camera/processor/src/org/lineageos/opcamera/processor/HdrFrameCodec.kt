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

internal object HdrFrameCodec {
    fun frameBytes(width: Int, height: Int): Int = width * height * 3 / 2

    fun repack(
        input: FrameBuffers,
        width: Int,
        height: Int,
        output: ByteBuffer
    ) {
        val y = input.plane(0)
        val u = input.plane(1)
        val v = input.plane(2)
        val yStride = input.spec.planes[0].stride
        val uStride = input.spec.planes[1].stride
        val vStride = input.spec.planes[2].stride
        val row = ByteArray(width)
        val out = output.duplicate()
        out.position(0)
        for (rowIndex in 0 until height) {
            val source = y.duplicate()
            source.position(rowIndex * yStride)
            source.get(row, 0, width)
            out.put(row, 0, width)
        }
        val uvRow = ByteArray(width)
        val uvWidth = width / 2
        val uvHeight = height / 2
        for (rowIndex in 0 until uvHeight) {
            val vSource = v.duplicate()
            vSource.position(rowIndex * vStride)
            val uSource = u.duplicate()
            uSource.position(rowIndex * uStride)
            for (column in 0 until uvWidth) {
                uvRow[column * 2] = vSource.get(rowIndex * vStride + column)
                uvRow[column * 2 + 1] = uSource.get(rowIndex * uStride + column)
            }
            out.put(uvRow, 0, width)
        }
    }

    fun unpack(
        input: ByteBuffer,
        output: FrameBuffers,
        width: Int,
        height: Int
    ) {
        val y = output.plane(0)
        val u = output.plane(1)
        val v = output.plane(2)
        val yStride = output.spec.planes[0].stride
        val uStride = output.spec.planes[1].stride
        val vStride = output.spec.planes[2].stride
        val row = ByteArray(width)
        val source = input.duplicate()
        for (rowIndex in 0 until height) {
            source.position(rowIndex * width)
            source.get(row, 0, width)
            val yRow = y.duplicate()
            yRow.position(rowIndex * yStride)
            yRow.put(row, 0, width)
        }
        val uvRow = ByteArray(width)
        val uvWidth = width / 2
        val uvHeight = height / 2
        val yBytes = width * height
        for (rowIndex in 0 until uvHeight) {
            source.position(yBytes + rowIndex * width)
            source.get(uvRow, 0, width)
            val vRow = v.duplicate()
            vRow.position(rowIndex * vStride)
            val uRow = u.duplicate()
            uRow.position(rowIndex * uStride)
            for (column in 0 until uvWidth) {
                vRow.put(uvRow[column * 2])
                uRow.put(uvRow[column * 2 + 1])
            }
        }
    }
}
