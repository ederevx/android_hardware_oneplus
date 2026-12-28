/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package android.hardware.camera2

open class CaptureResult(
    private val values: Map<Key<*>, Any?> = emptyMap()
) {
    class Key<T>(val name: String = "")

    fun getKeys(): List<Key<*>> = values.keys.toList()

    @Suppress("UNCHECKED_CAST")
    fun <T> get(key: Key<T>): T? = values[key] as T?

    companion object {
        @JvmField
        val SENSOR_TIMESTAMP: Key<Long> = Key("SENSOR_TIMESTAMP")
    }
}
