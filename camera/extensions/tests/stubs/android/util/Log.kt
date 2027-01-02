/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package android.util

object Log {
    private fun enabled(): Boolean = System.getenv("OPCAMERA_TEST_LOG") == "1"

    @JvmStatic
    fun i(tag: String, message: String) {
        if (enabled()) println("I/$tag: $message")
    }

    @JvmStatic
    fun w(tag: String, message: String) {
        if (enabled()) println("W/$tag: $message")
    }

    @JvmStatic
    fun w(tag: String, message: String, throwable: Throwable?) {
        if (enabled()) println("W/$tag: $message: $throwable")
    }

    @JvmStatic
    fun e(tag: String, message: String) {
        if (enabled()) println("E/$tag: $message")
    }

    @JvmStatic
    fun d(tag: String, message: String) {
        if (enabled()) println("D/$tag: $message")
    }
}
