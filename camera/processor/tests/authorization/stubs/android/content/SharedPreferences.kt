/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package android.content

class SharedPreferences {
    private val values = mutableMapOf<String, Int>()
    var failCommit: Boolean = false

    fun getInt(key: String, defaultValue: Int): Int =
        values[key] ?: defaultValue

    fun edit(): Editor = Editor()

    inner class Editor {
        private val pending = mutableMapOf<String, Int>()

        fun putInt(key: String, value: Int): Editor {
            pending[key] = value
            return this
        }

        fun commit(): Boolean {
            if (failCommit) {
                pending.clear()
                return false
            }
            values.putAll(pending)
            pending.clear()
            return true
        }
    }
}
