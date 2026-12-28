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

import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock

internal class ProcessingSessionRegistry {
    private val lock = ReentrantLock()
    private val binders = HashSet<ProcessingSessionBinder>()

    fun add(binder: ProcessingSessionBinder) {
        lock.withLock {
            binders.add(binder)
        }
    }

    fun remove(binder: ProcessingSessionBinder) {
        lock.withLock {
            binders.remove(binder)
        }
    }

    fun closeAll() {
        val snapshot = lock.withLock { binders.toList() }
        for (binder in snapshot) {
            binder.release()
        }
    }
}
