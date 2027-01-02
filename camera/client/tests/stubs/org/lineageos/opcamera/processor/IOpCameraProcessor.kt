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

import android.os.IBinder

interface IOpCameraProcessor {
    fun getApiVersion(): Int
    fun getLoaderStatus(): Int

    object Stub {
        fun asInterface(binder: IBinder): IOpCameraProcessor? =
            binder as? IOpCameraProcessor
    }

    companion object {
        const val API_VERSION = 1
        const val STATUS_READY = 0
        const val STATUS_PENDING = 1
        const val STATUS_LIBRARY_FAILED = 2
        const val STATUS_SYMBOL_FAILED = 3
        const val STATUS_JNI_FAILED = 4
        const val STATUS_WRONG_ABI = 5
    }
}
