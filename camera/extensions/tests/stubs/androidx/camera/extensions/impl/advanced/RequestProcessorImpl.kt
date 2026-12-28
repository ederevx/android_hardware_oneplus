/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl.advanced

import android.hardware.camera2.CaptureFailure
import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.CaptureResult
import android.hardware.camera2.TotalCaptureResult

interface ImageProcessorImpl

interface RequestProcessorImpl {
    fun setImageProcessor(outputconfigId: Int, imageProcessor: ImageProcessorImpl)
    fun submit(request: Request, callback: Callback): Int
    fun submit(requests: List<Request>, callback: Callback): Int
    fun setRepeating(request: Request, callback: Callback): Int
    fun abortCaptures()
    fun stopRepeating()

    interface Request {
        fun getTargetOutputConfigIds(): List<Int>
        fun getParameters(): Map<CaptureRequest.Key<*>, Any>
        fun getTemplateId(): Int
    }

    interface Callback {
        fun onCaptureStarted(request: Request?, frameNumber: Long, timestamp: Long)
        fun onCaptureProgressed(request: Request?, partialResult: CaptureResult?)
        fun onCaptureCompleted(request: Request?, totalCaptureResult: TotalCaptureResult?)
        fun onCaptureFailed(request: Request?, captureFailure: CaptureFailure?)
        fun onCaptureBufferLost(request: Request?, frameNumber: Long, outputStreamId: Int)
        fun onCaptureSequenceCompleted(sequenceId: Int, frameNumber: Long)
        fun onCaptureSequenceAborted(sequenceId: Int)
    }
}
