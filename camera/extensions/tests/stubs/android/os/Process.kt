/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package android.os

object Process {
    @JvmStatic
    fun myUid(): Int = 1000

    @JvmStatic
    fun is64Bit(): Boolean = false
}
