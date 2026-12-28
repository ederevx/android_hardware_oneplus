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

enum class FrameFormat(val code: Int, val planeCount: Int) {
    YUV420_PLANAR(0x23, 3);

    companion object {
        fun fromCode(code: Int): FrameFormat? =
            values().firstOrNull { it.code == code }

        fun minimumPlaneLength(
            width: Int,
            height: Int,
            plane: Int,
            stride: Int
        ): Long {
            val rows = if (plane == 0) {
                height.toLong()
            } else {
                (height.toLong() + 1L) / 2L
            }
            return stride.toLong() * rows
        }
    }
}
