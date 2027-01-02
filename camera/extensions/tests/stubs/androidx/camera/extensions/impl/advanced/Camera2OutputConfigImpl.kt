/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl.advanced

interface Camera2OutputConfigImpl {
    fun getId(): Int
    fun getSurfaceGroupId(): Int
    fun getPhysicalCameraId(): String?
    fun getDynamicRangeProfile(): Long = 1L
    fun getSurfaceSharingOutputConfigs(): List<Camera2OutputConfigImpl>
}
