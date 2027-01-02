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
import org.lineageos.opcamera.processing.FrameProcessor
import org.lineageos.opcamera.processing.ProcessingRequest

internal object HdrQuarantine {
    const val MAX_CONSECUTIVE_WATCHDOG_KILLS = 2
    private const val PREFS = "opcamera_hdr_quarantine"
    private const val KEY = "consecutive_watchdog_kills"
    private const val KEY_OUTSTANDING = "outstanding_job"

    private fun prefs(context: Context) =
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    fun reconcile(context: Context?): Boolean {
        if (context == null) {
            return false
        }
        if (HdrJobGate.inFlight()) {
            return true
        }
        return try {
            val preferences = prefs(context)
            // An outstanding marker is one abnormal termination, including
            // process death outside the watchdog.
            if (preferences.getInt(KEY_OUTSTANDING, 0) != 0) {
                val count = preferences.getInt(KEY, 0)
                val next = if (count >= MAX_CONSECUTIVE_WATCHDOG_KILLS) {
                    count
                } else {
                    count + 1
                }
                if (!preferences.edit()
                        .putInt(KEY, next)
                        .putInt(KEY_OUTSTANDING, 0)
                        .commit()
                ) {
                    return false
                }
            }
            true
        } catch (_: RuntimeException) {
            false
        }
    }

    fun isQuarantined(context: Context?): Boolean {
        if (context == null) {
            return true
        }
        return try {
            prefs(context).getInt(KEY, 0) >= MAX_CONSECUTIVE_WATCHDOG_KILLS
        } catch (_: RuntimeException) {
            true
        }
    }

    fun beginJob(context: Context?): Boolean {
        if (context == null) {
            return false
        }
        return try {
            prefs(context).edit().putInt(KEY_OUTSTANDING, 1).commit()
        } catch (_: RuntimeException) {
            false
        }
    }

    fun finishJob(context: Context?) {
        if (context == null) {
            return
        }
        try {
            val preferences = prefs(context)
            if (preferences.getInt(KEY_OUTSTANDING, 0) != 0 ||
                preferences.getInt(KEY, 0) != 0
            ) {
                preferences.edit()
                    .putInt(KEY_OUTSTANDING, 0)
                    .putInt(KEY, 0)
                    .commit()
            }
        } catch (_: RuntimeException) {
        }
    }
}

internal object HdrBackendFactory {
    fun create(context: Context?, request: ProcessingRequest): FrameProcessor? {
        if (!HdrJobMetadata.isHdr(request.metadata)) {
            return null
        }
        if (!HdrQuarantine.reconcile(context) ||
            HdrQuarantine.isQuarantined(context)
        ) {
            return null
        }
        if (!HdrNativeLoader.ensureLoaded()) {
            return null
        }
        return HdrFrameProcessor.open(HdrFrameBridge(), request, context)
    }
}
