/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl.advanced

import android.content.Context
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.CaptureResult
import android.util.Pair

interface SessionProcessorImpl {
    fun initSession(
        cameraId: String?,
        cameraCharacteristicsMap: Map<String, CameraCharacteristics>?,
        context: Context?,
        surfaceConfigs: OutputSurfaceConfigurationImpl?,
        sessionParameters: Map<CaptureRequest.Key<*>, Any?>?
    ): Camera2SessionConfigImpl

    fun initSession(
        cameraId: String?,
        cameraCharacteristicsMap: Map<String, CameraCharacteristics>?,
        context: Context?,
        surfaceConfigs: OutputSurfaceConfigurationImpl?
    ): Camera2SessionConfigImpl

    fun initSession(
        cameraId: String?,
        cameraCharacteristicsMap: Map<String, CameraCharacteristics>?,
        context: Context?,
        previewSurfaceConfig: OutputSurfaceImpl?,
        imageCaptureSurfaceConfig: OutputSurfaceImpl?,
        imageAnalysisSurfaceConfig: OutputSurfaceImpl?
    ): Camera2SessionConfigImpl

    fun deInitSession()
    fun setParameters(parameters: Map<CaptureRequest.Key<*>, Any?>?)
    fun startTrigger(
        triggers: Map<CaptureRequest.Key<*>, Any?>?,
        callback: CaptureCallback?
    ): Int

    fun onCaptureSessionStart(requestProcessor: RequestProcessorImpl?)
    fun onCaptureSessionEnd()
    fun startRepeating(callback: CaptureCallback?): Int
    fun stopRepeating()
    fun startCaptureWithPostview(callback: CaptureCallback?): Int
    fun startCapture(callback: CaptureCallback?): Int
    fun abortCapture(captureSequenceId: Int)
    fun getRealtimeCaptureLatency(): Pair<Long, Long>?

    interface CaptureCallback {
        fun onCaptureStarted(captureSequenceId: Int, timestamp: Long)
        fun onCaptureProcessStarted(captureSequenceId: Int)
        fun onCaptureFailed(captureSequenceId: Int)
        fun onCaptureSequenceCompleted(captureSequenceId: Int)
        fun onCaptureSequenceAborted(captureSequenceId: Int)
        fun onCaptureCompleted(
            timestamp: Long,
            captureSequenceId: Int,
            result: Map<CaptureResult.Key<*>, Any>
        )

        fun onCaptureProcessProgressed(progress: Int)
        fun onCaptureFailed(captureSequenceId: Int, reason: Int)
    }
}
