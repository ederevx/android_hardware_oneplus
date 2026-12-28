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

package org.lineageos.opcamera.client

import android.content.Context
import java.util.concurrent.Executor

class ProcessorConnection(context: Context, executor: Executor) {
    interface Callback {
        fun onResult(apiVersion: Int, loaderStatus: Int)
        fun onFailure(reason: String)
    }

    var closed: Boolean = false
        private set

    var bindCount: Int = 0
        private set

    private var callback: Callback? = null

    init {
        instances.add(this)
    }

    fun probe(callback: Callback?) {
        if (closed) {
            return
        }
        bindCount += 1
        this.callback = callback
    }

    fun result(apiVersion: Int, loaderStatus: Int) {
        callback?.onResult(apiVersion, loaderStatus)
    }

    fun failure(reason: String) {
        callback?.onFailure(reason)
    }

    fun close() {
        closed = true
    }

    companion object {
        val instances = mutableListOf<ProcessorConnection>()

        fun reset() {
            instances.clear()
        }
    }
}
