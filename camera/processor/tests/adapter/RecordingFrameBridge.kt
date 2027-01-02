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

internal class RecordingFrameBridge : NativeFrameBridge {
    var openResult: Long = 1L
    var openError: LinkageError? = null
    var processResult: Int = 0
    var openCalls = 0
    var processCalls = 0
    var closeCount = 0
    var lastHandle = 0L
    var lastGeometry: IntArray? = null
    var lastPlanes: Array<ByteBuffer>? = null

    override fun open(): Long {
        openCalls += 1
        openError?.let { throw it }
        return openResult
    }

    override fun process(
        handle: Long,
        geometry: IntArray,
        planes: Array<ByteBuffer>
    ): Int {
        processCalls += 1
        lastHandle = handle
        lastGeometry = geometry.copyOf()
        lastPlanes = planes.copyOf()
        return processResult
    }

    override fun close(handle: Long) {
        closeCount += 1
        lastHandle = handle
    }
}
