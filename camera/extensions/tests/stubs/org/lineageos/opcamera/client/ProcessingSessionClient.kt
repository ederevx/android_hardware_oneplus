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

package org.lineageos.opcamera.client

import android.content.Context
import java.util.concurrent.CountDownLatch

class ProcessingSessionClient(context: Context) : AutoCloseable {
    sealed class Outcome {
        class Completed(val statusCode: Int, val output: ByteArray) : Outcome()
        class Failed(val reason: String) : Outcome()
    }

    var closed: Boolean = false
        private set

    val roundTripStarted = CountDownLatch(1)
    val roundTripFinished = CountDownLatch(1)

    @Volatile
    var roundTripCount: Int = 0
        private set

    @Volatile
    var width: Int = 0
        private set

    @Volatile
    var height: Int = 0
        private set

    @Volatile
    var lumaLength: Int = 0
        private set

    @Volatile
    var lumaStride: Int = 0
        private set

    @Volatile
    var timeoutMillis: Long = 0L
        private set

    @Volatile
    var worker: Thread? = null
        private set

    init {
        synchronized(instances) {
            instances.add(this)
        }
        created.countDown()
    }

    fun roundTrip(
        width: Int,
        height: Int,
        luma: ByteArray,
        lumaStride: Int,
        timeoutMillis: Long
    ): Outcome {
        this.width = width
        this.height = height
        this.lumaLength = luma.size
        this.lumaStride = lumaStride
        this.timeoutMillis = timeoutMillis
        roundTripCount += 1
        worker = Thread.currentThread()
        roundTripStarted.countDown()
        holdRoundTrip?.await()
        roundTripFinished.countDown()
        return nextOutcome
    }

    override fun close() {
        closed = true
    }

    companion object {
        val instances = mutableListOf<ProcessingSessionClient>()

        @Volatile
        var nextOutcome: Outcome = Outcome.Completed(0, ByteArray(0))

        @Volatile
        var holdRoundTrip: CountDownLatch? = null

        @Volatile
        var created = CountDownLatch(1)

        fun reset() {
            val existing = synchronized(instances) {
                instances.toList()
            }
            for (client in existing) {
                client.worker?.join(2000)
            }
            val deadline = System.currentTimeMillis() + 2000
            while (
                Thread.getAllStackTraces().keys.any {
                    it.name == "opcamera-selfcheck" && it.isAlive
                } &&
                System.currentTimeMillis() < deadline
            ) {
                Thread.sleep(5)
            }
            synchronized(instances) {
                instances.clear()
            }
            nextOutcome = Outcome.Completed(0, ByteArray(0))
            holdRoundTrip = null
            created = CountDownLatch(1)
        }
    }
}
