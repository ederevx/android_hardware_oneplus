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

package androidx.camera.extensions.impl.advanced;

import android.annotation.SuppressLint;
import android.content.Context;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CaptureRequest;
import android.util.Log;
import android.util.Pair;

import org.lineageos.opcamera.client.ProcessorConnection;

import java.util.Map;

@SuppressLint("UnknownNullness")
public final class OnePlusSessionProcessor implements SessionProcessorImpl {
    private static final String TAG = "OpCameraExtensions";

    private ProcessorConnection connection;

    public static void probeProcessor(Context context, ProcessorConnection.Callback callback) {
        Context application = context.getApplicationContext();
        Context bindContext = application != null ? application : context;
        ProcessorConnection probeConnection =
                new ProcessorConnection(bindContext, bindContext.getMainExecutor());
        probeConnection.probe(new ProcessorConnection.Callback() {
            @Override
            public void onResult(int apiVersion, int loaderStatus) {
                probeConnection.close();
                callback.onResult(apiVersion, loaderStatus);
            }

            @Override
            public void onFailure(String reason) {
                probeConnection.close();
                callback.onFailure(reason);
            }
        });
    }

    @Override
    public Camera2SessionConfigImpl initSession(
            String cameraId,
            Map<String, CameraCharacteristics> cameraCharacteristicsMap,
            Context context,
            OutputSurfaceConfigurationImpl surfaceConfigs,
            Map<CaptureRequest.Key<?>, Object> sessionParameters) {
        return initSessionInternal(context);
    }

    @Override
    public Camera2SessionConfigImpl initSession(
            String cameraId,
            Map<String, CameraCharacteristics> cameraCharacteristicsMap,
            Context context,
            OutputSurfaceConfigurationImpl surfaceConfigs) {
        return initSessionInternal(context);
    }

    @Override
    public Camera2SessionConfigImpl initSession(
            String cameraId,
            Map<String, CameraCharacteristics> cameraCharacteristicsMap,
            Context context,
            OutputSurfaceImpl previewSurfaceConfig,
            OutputSurfaceImpl imageCaptureSurfaceConfig,
            OutputSurfaceImpl imageAnalysisSurfaceConfig) {
        return initSessionInternal(context);
    }

    @Override
    public void deInitSession() {
        if (connection != null) {
            connection.close();
            connection = null;
        }
    }

    @Override
    public void setParameters(Map<CaptureRequest.Key<?>, Object> parameters) {
    }

    @Override
    public int startTrigger(Map<CaptureRequest.Key<?>, Object> triggers,
            CaptureCallback callback) {
        throw unsupported();
    }

    @Override
    public void onCaptureSessionStart(RequestProcessorImpl requestProcessor) {
    }

    @Override
    public void onCaptureSessionEnd() {
    }

    @Override
    public int startRepeating(CaptureCallback callback) {
        throw unsupported();
    }

    @Override
    public void stopRepeating() {
    }

    @Override
    public int startCaptureWithPostview(CaptureCallback callback) {
        throw unsupported();
    }

    @Override
    public int startCapture(CaptureCallback callback) {
        throw unsupported();
    }

    @Override
    public void abortCapture(int captureSequenceId) {
    }

    @Override
    public Pair<Long, Long> getRealtimeCaptureLatency() {
        return null;
    }

    private Camera2SessionConfigImpl initSessionInternal(Context context) {
        bindProcessor(context);
        throw unsupported();
    }

    private void bindProcessor(Context context) {
        Context application = context.getApplicationContext();
        Context bindContext = application != null ? application : context;
        if (connection != null) {
            connection.close();
        }
        connection = new ProcessorConnection(bindContext, bindContext.getMainExecutor());
        connection.probe(new ProcessorConnection.Callback() {
            @Override
            public void onResult(int apiVersion, int loaderStatus) {
                Log.i(TAG, "processor version=" + apiVersion + " status=" + loaderStatus);
            }

            @Override
            public void onFailure(String reason) {
                Log.w(TAG, "processor unavailable " + reason);
            }
        });
    }

    private static UnsupportedOperationException unsupported() {
        return new UnsupportedOperationException(
                "OnePlus camera extension processing is unavailable");
    }
}
