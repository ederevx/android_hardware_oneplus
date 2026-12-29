/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
package androidx.camera.extensions.impl

import android.content.Context
import android.util.Log
import java.util.concurrent.Executors
import java.util.concurrent.ThreadFactory
import java.util.concurrent.atomic.AtomicBoolean
import org.lineageos.opcamera.client.ProcessingSelfCheckFrame
import org.lineageos.opcamera.client.ProcessingSessionClient

internal object ProcessingSelfCheck {
    private const val TAG = "OpCameraExtensions"
    private const val TIMEOUT_MILLIS = 2000L

    private val running = AtomicBoolean(false)

    fun run(context: Context, onResult: (String) -> Unit) {
        if (!running.compareAndSet(false, true)) {
            onResult("SKIPPED_BUSY")
            return
        }
        val executor = Executors.newSingleThreadExecutor(
            ThreadFactory { runnable ->
                Thread(runnable, "opcamera-selfcheck").apply { isDaemon = true }
            }
        )
        try {
            executor.execute {
                val result = try {
                    attempt(context)
                } catch (error: Throwable) {
                    Log.w(TAG, "ready-selfcheck failure", error)
                    "ERROR"
                } finally {
                    running.set(false)
                    executor.shutdown()
                }
                Log.i(TAG, "ready-selfcheck result=$result")
                onResult(result)
            }
        } catch (error: RuntimeException) {
            running.set(false)
            Log.w(TAG, "ready-selfcheck rejected", error)
            onResult("REJECTED")
        }
    }

    private fun attempt(context: Context): String {
        val frame = ProcessingSelfCheckFrame
        val client = ProcessingSessionClient(context)
        return try {
            val outcome = client.roundTrip(
                frame.WIDTH,
                frame.HEIGHT,
                frame.luma(),
                frame.LUMA_STRIDE,
                TIMEOUT_MILLIS
            )
            when (outcome) {
                is ProcessingSessionClient.Outcome.Failed -> "FAILED_${outcome.reason}"
                is ProcessingSessionClient.Outcome.Completed ->
                    if (outcome.statusCode != 0) {
                        "STATUS_${outcome.statusCode}"
                    } else {
                        "OK_IN_" + java.lang.Long.toHexString(frame.activeDigest(frame.luma())) +
                            "_OUT_" + java.lang.Long.toHexString(frame.activeDigest(outcome.output)) +
                            "_PAD_" + frame.paddingIntact(outcome.output)
                    }
            }
        } finally {
            try {
                client.close()
            } catch (error: RuntimeException) {
                Log.w(TAG, "client close failed", error)
            }
        }
    }
}
