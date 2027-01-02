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

package android.content

import android.content.pm.PackageManager

class Intent(val action: String)

open class Context {
    private val preferences = mutableMapOf<String, SharedPreferences>()
    var sharedPreferencesFailure: RuntimeException? = null

    open var packageManager: PackageManager = PackageManager()
    open val packageName: String = "org.lineageos.opcamera.processor"
    open val applicationContext: Context? get() = this

    open fun getSharedPreferences(
        name: String,
        mode: Int
    ): SharedPreferences {
        sharedPreferencesFailure?.let { throw it }
        return preferences.getOrPut(name) { SharedPreferences() }
    }

    companion object {
        const val MODE_PRIVATE = 0
    }
}
