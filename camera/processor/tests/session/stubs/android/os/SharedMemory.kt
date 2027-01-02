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

package android.os

import java.io.Closeable
import java.nio.ByteBuffer

open class SharedMemory(
    open val size: Int,
    val buffer: ByteBuffer = ByteBuffer.allocate(size)
) : Closeable {
    var closeCount: Int = 0
        private set
    var mapCount: Int = 0
        private set
    var mapFailure: RuntimeException? = null

    open fun mapReadWrite(): ByteBuffer {
        mapCount += 1
        mapFailure?.let { throw it }
        return buffer.duplicate()
    }

    override fun close() {
        closeCount += 1
    }

    companion object {
        var unmapCount: Int = 0
            private set

        fun unmap(buffer: ByteBuffer) {
            unmapCount += 1
        }

        fun resetUnmapCount() {
            unmapCount = 0
        }
    }
}
