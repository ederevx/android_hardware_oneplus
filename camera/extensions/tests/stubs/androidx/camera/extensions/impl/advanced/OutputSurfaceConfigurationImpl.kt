/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl.advanced

interface OutputSurfaceConfigurationImpl {
    fun getPreviewOutputSurface(): OutputSurfaceImpl?
    fun getImageCaptureOutputSurface(): OutputSurfaceImpl?
    fun getImageAnalysisOutputSurface(): OutputSurfaceImpl?
    fun getPostviewOutputSurface(): OutputSurfaceImpl?
    fun getColorSpace(): Int = -1
}
