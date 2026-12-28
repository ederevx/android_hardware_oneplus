/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl.advanced

import android.util.Size
import android.view.Surface

interface OutputSurfaceImpl {
    fun getSurface(): Surface?
    fun getSize(): Size
    fun getImageFormat(): Int
    fun getDataspace(): Int
    fun getUsage(): Long
    fun getDynamicRangeProfile(): Long = 1L
}
