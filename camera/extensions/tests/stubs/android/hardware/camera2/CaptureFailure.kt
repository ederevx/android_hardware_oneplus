/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package android.hardware.camera2

class CaptureFailure(
    private val reasonValue: Int = 0,
    private val frameNumberValue: Long = 0L
) {
    fun getReason(): Int = reasonValue

    fun getFrameNumber(): Long = frameNumberValue
}
