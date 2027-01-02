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

internal class JniFrameBridge : NativeFrameBridge {
    override fun open(): Long = nativeOpen()

    override fun process(handle: Long, geometry: IntArray, planes: Array<ByteBuffer>): Int =
        nativeProcess(handle, geometry, planes)

    override fun close(handle: Long) = nativeClose(handle)

    private companion object {
        @JvmStatic
        private external fun nativeOpen(): Long

        @JvmStatic
        private external fun nativeProcess(
            handle: Long,
            geometry: IntArray,
            planes: Array<ByteBuffer>
        ): Int

        @JvmStatic
        private external fun nativeClose(handle: Long)
    }
}
