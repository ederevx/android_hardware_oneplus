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

import android.content.Context
import android.os.Process
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

internal object HdrJobGate {
    const val MAX_HDR_JOBS = 1
    const val DEADLINE_MS = 30_000L

    private val inFlight = AtomicBoolean()
    private val scheduler = Executors.newSingleThreadScheduledExecutor { runnable ->
        Thread(runnable, "hdr-watchdog").apply { isDaemon = true }
    }

    fun tryAcquire(): Boolean = inFlight.compareAndSet(false, true)

    fun release() {
        inFlight.set(false)
    }

    fun startWatchdog(context: Context? = null): ScheduledFuture<*>? =
        try {
            scheduler.schedule(
                Runnable {
                    HdrQuarantine.recordWatchdogKill(context)
                    Process.killProcess(Process.myPid())
                },
                DEADLINE_MS,
                TimeUnit.MILLISECONDS
            )
        } catch (_: RuntimeException) {
            null
        }

    fun stopWatchdog(future: ScheduledFuture<*>?) {
        future?.cancel(false)
    }
}
