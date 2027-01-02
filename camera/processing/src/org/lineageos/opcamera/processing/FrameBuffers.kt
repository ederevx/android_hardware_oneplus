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

import android.os.SharedMemory
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

class FrameBuffers private constructor(
    val spec: FrameSpec,
    private val planes: List<ByteBuffer>,
    private val release: () -> Unit
) : AutoCloseable {
    private val closed = AtomicBoolean()

    fun plane(index: Int): ByteBuffer = planes[index].duplicate()

    override fun close() {
        if (closed.compareAndSet(false, true)) {
            release()
        }
    }

    companion object {
        fun of(
            spec: FrameSpec,
            region: ByteBuffer,
            release: () -> Unit = {}
        ): FrameBuffers {
            val planes = ArrayList<ByteBuffer>(spec.planes.size)
            for (plane in spec.planes) {
                planes.add(slice(region, plane))
            }
            return FrameBuffers(spec, planes, release)
        }

        // Takes ownership of memory; the returned buffers unmap and close it.
        fun map(spec: FrameSpec, memory: SharedMemory): FrameBuffers =
            mapAll(listOf(spec), memory).single()

        // Maps one shared region once and slices every frame from it. The
        // region is unmapped and the memory closed when the last view closes.
        fun mapAll(
            specs: List<FrameSpec>,
            memory: SharedMemory
        ): List<FrameBuffers> {
            val region = try {
                memory.mapReadWrite()
            } catch (error: Throwable) {
                memory.close()
                if (error is OutOfMemoryError) {
                    throw error
                }
                throw IllegalStateException("Unable to map shared memory", error)
            }

            val remaining = AtomicInteger(specs.size)
            val released = AtomicBoolean(false)
            val releaseRegion = {
                if (released.compareAndSet(false, true)) {
                    unmapAndClose(region, memory)
                }
            }
            if (specs.isEmpty()) {
                releaseRegion()
                return emptyList()
            }
            val release = {
                if (remaining.decrementAndGet() == 0) {
                    releaseRegion()
                }
            }
            val buffers = ArrayList<FrameBuffers>(specs.size)
            var transferred = false
            try {
                for (spec in specs) {
                    buffers.add(of(spec, region, release))
                }
                transferred = true
                return buffers
            } finally {
                if (!transferred) {
                    for (buffer in buffers) {
                        buffer.close()
                    }
                    releaseRegion()
                }
            }
        }

        private fun slice(region: ByteBuffer, plane: PlaneSpec): ByteBuffer {
            val duplicate = region.duplicate()
            duplicate.position(plane.offset)
            duplicate.limit(plane.offset + plane.length)
            return duplicate.slice()
        }

        private fun unmapAndClose(region: ByteBuffer, memory: SharedMemory) {
            try {
                SharedMemory.unmap(region)
            } finally {
                memory.close()
            }
        }
    }
}
