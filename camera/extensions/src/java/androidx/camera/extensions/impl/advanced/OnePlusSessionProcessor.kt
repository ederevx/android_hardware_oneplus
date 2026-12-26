/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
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
    override fun initSession(
        cameraId: String?,
        cameraCharacteristicsMap: Map<String, CameraCharacteristics>?,
        context: Context?,
        surfaceConfigs: OutputSurfaceConfigurationImpl?,
        sessionParameters: Map<CaptureRequest.Key<*>, Any?>?
    ): Camera2SessionConfigImpl = unsupported()

    override fun initSession(
        cameraId: String?,
        cameraCharacteristicsMap: Map<String, CameraCharacteristics>?,
        context: Context?,
        surfaceConfigs: OutputSurfaceConfigurationImpl?
    ): Camera2SessionConfigImpl = unsupported()

    override fun initSession(
        cameraId: String?,
        cameraCharacteristicsMap: Map<String, CameraCharacteristics>?,
        context: Context?,
        previewSurfaceConfig: OutputSurfaceImpl?,
        imageCaptureSurfaceConfig: OutputSurfaceImpl?,
        imageAnalysisSurfaceConfig: OutputSurfaceImpl?
    ): Camera2SessionConfigImpl = unsupported()

    override fun deInitSession() {}

    override fun setParameters(
        parameters: Map<CaptureRequest.Key<*>, Any?>?
    ) {}

    override fun startTrigger(
        triggers: Map<CaptureRequest.Key<*>, Any?>?,
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int = unsupported()

    override fun onCaptureSessionStart(
        requestProcessor: RequestProcessorImpl?
    ) {}

    override fun onCaptureSessionEnd() {}

    override fun startRepeating(
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int = unsupported()

    override fun stopRepeating() {}

    override fun startCaptureWithPostview(
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int = unsupported()

    override fun startCapture(
        callback: SessionProcessorImpl.CaptureCallback?
    ): Int = unsupported()

    override fun abortCapture(captureSequenceId: Int) {}

    override fun getRealtimeCaptureLatency(): Pair<Long, Long>? = null

    private fun unsupported(): Nothing {
        throw UnsupportedOperationException(
            "OnePlus camera extension processing is unavailable"
        )
    }
}
