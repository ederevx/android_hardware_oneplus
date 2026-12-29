/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.opcamera.processor

import android.os.IBinder
import android.os.SharedMemory
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.ProcessingRequest

interface IProcessingSession {
    fun begin(
        inputSpec: FrameSpec,
        inputMemory: SharedMemory,
        outputSpec: FrameSpec,
        outputMemory: SharedMemory,
        clientToken: IBinder
    ): Int

    fun process(): Int

    fun close()

    fun beginRequest(
        request: ProcessingRequest,
        inputMemory: SharedMemory,
        outputMemory: SharedMemory,
        clientToken: IBinder
    ): Int
}
