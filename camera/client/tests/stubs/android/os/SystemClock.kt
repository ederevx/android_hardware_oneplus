/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package android.os

object SystemClock {
    fun elapsedRealtime(): Long = System.nanoTime() / 1_000_000L
}
