/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package androidx.camera.extensions.impl.advanced

import android.annotation.SuppressLint
import android.content.Context
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CaptureRequest
import android.util.Pair

@SuppressLint("UnknownNullness")
class OnePlusSessionProcessor : SessionProcessorImpl {
    private val lifecycle = SessionLifecycle(TAG)

    override fun initSession(
        cameraId: String?,
        cameraCharacteristicsMap: Map<String, CameraCharacteristics>?,
        context: Context?,
        surfaceConfigs: OutputSurfaceConfigurationImpl?,
        sessionParameters: Map<CaptureRequest.Key<*>, Any?>?
    ): Camera2SessionConfigImpl =
        lifecycle.initSession(cameraId, surfaceConfigs, sessionParameters)

    override fun initSession(
        cameraId: String?,
        cameraCharacteristicsMap: Map<String, CameraCharacteristics>?,
        context: Context?,
        surfaceConfigs: OutputSurfaceConfigurationImpl?
    ): Camera2SessionConfigImpl =
        lifecycle.initSession(cameraId, surfaceConfigs, null)

    override fun initSession(
        cameraId: String?,
        cameraCharacteristicsMap: Map<String, CameraCharacteristics>?,
        context: Context?,
        previewSurfaceConfig: OutputSurfaceImpl?,
        imageCaptureSurfaceConfig: OutputSurfaceImpl?,
        imageAnalysisSurfaceConfig: OutputSurfaceImpl?
    ): Camera2SessionConfigImpl =
        lifecycle.initSession(
            cameraId,
            previewSurfaceConfig,
            imageCaptureSurfaceConfig,
            imageAnalysisSurfaceConfig
        )

    override fun deInitSession() {
        lifecycle.deInitSession()
    }

    override fun setParameters(
        parameters: Map<CaptureRequest.Key<*>, Any?>?
    ) {
        lifecycle.setParameters(parameters)
    }

    override fun startTrigger(
        triggers: Map<CaptureRequest.Key<*>, Any?>?,
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int = lifecycle.startTrigger(triggers, callback)

    override fun onCaptureSessionStart(
        requestProcessor: RequestProcessorImpl?
    ) {
        lifecycle.onCaptureSessionStart(requestProcessor)
    }

    override fun onCaptureSessionEnd() {
        lifecycle.onCaptureSessionEnd()
    }

    override fun startRepeating(
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int = lifecycle.startRepeating(callback)

    override fun stopRepeating() {
        lifecycle.stopRepeating()
    }

    override fun startCaptureWithPostview(
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int = lifecycle.startCaptureWithPostview(callback)

    override fun startCapture(
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int = lifecycle.startCapture(callback)

    override fun abortCapture(captureSequenceId: Int) {
        lifecycle.abortCapture(captureSequenceId)
    }

    override fun getRealtimeCaptureLatency(): Pair<Long, Long>? =
        lifecycle.getRealtimeCaptureLatency()

    private companion object {
        const val TAG = "OpCameraExt"
    }
}
