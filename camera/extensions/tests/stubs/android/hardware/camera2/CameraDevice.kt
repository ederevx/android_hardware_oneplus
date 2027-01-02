/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package android.hardware.camera2

class CameraDevice private constructor() {
    companion object {
        const val TEMPLATE_PREVIEW = 1
        const val TEMPLATE_STILL_CAPTURE = 2
        const val TEMPLATE_RECORD = 3
        const val TEMPLATE_VIDEO_SNAPSHOT = 4
        const val TEMPLATE_ZERO_SHUTTER_LAG = 5
        const val TEMPLATE_MANUAL = 6
    }
}
