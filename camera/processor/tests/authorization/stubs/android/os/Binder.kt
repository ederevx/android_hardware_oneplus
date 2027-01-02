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

package android.os

open class Binder : IBinder {
    companion object {
        @Volatile
        var currentUid: Int = 0

        @Volatile
        var identityCleared: Boolean = false

        @Volatile
        var clearCount: Int = 0

        @Volatile
        var restoreCount: Int = 0

        @JvmStatic
        fun getCallingUid(): Int = currentUid

        @JvmStatic
        fun getCallingPid(): Int = 1

        @JvmStatic
        fun clearCallingIdentity(): Long {
            clearCount += 1
            identityCleared = true
            return 7L
        }

        @JvmStatic
        fun restoreCallingIdentity(token: Long) {
            check(token == 7L) { "unexpected binder identity token" }
            restoreCount += 1
            identityCleared = false
        }
    }
}
