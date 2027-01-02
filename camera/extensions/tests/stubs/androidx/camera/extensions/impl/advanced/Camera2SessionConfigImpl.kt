/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl.advanced

import android.hardware.camera2.CaptureRequest

interface Camera2SessionConfigImpl {
    fun getOutputConfigs(): List<Camera2OutputConfigImpl>
    fun getSessionParameters(): Map<CaptureRequest.Key<*>, Any?>
    fun getSessionTemplateId(): Int
    fun getSessionType(): Int
    fun getColorSpace(): Int = -1
}
