/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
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

import android.os.Process
import android.util.Log
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

internal class NativeLoader {
    private val started = AtomicBoolean()

    @Volatile
    var status = IOpCameraProcessor.STATUS_PENDING
        private set

    fun start() {
        if (!started.compareAndSet(false, true)) {
            return
        }

        val executor = Executors.newSingleThreadExecutor()
        executor.execute(::load)
        executor.shutdown()
    }

    private fun load() {
        if (Process.is64Bit()) {
            status = IOpCameraProcessor.STATUS_WRONG_ABI
            Log.e(TAG, "RESULT FAIL wrong process ABI")
            return
        }

        try {
            System.loadLibrary("opcamera_processor_jni")
            status = nativeProbe()
        } catch (e: LinkageError) {
            reportJniFailure(e)
        } catch (e: SecurityException) {
            reportJniFailure(e)
        }

        Log.i(TAG, "loaderStatus=$status")
    }

    private fun reportJniFailure(error: Throwable) {
        status = IOpCameraProcessor.STATUS_JNI_FAILED
        Log.e(TAG, "JNI loader failed", error)
    }

    private companion object {
        const val TAG = "OpCameraProcessor"

        @JvmStatic
        private external fun nativeProbe(): Int
    }
}
