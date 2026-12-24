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

package org.lineageos.camera.opcamera;

import android.app.Service;
import android.content.Intent;
import android.os.IBinder;
import android.os.Process;
import android.util.Log;

public class OpCameraProcessorService extends Service {
    private static final String TAG = "OpCameraProcessor";
    private static final String VERSION = "1.0";

    private final IOpCameraProcessor.Stub mBinder = new IOpCameraProcessor.Stub() {
        @Override
        public String getVersion() {
            return VERSION;
        }

        @Override
        public String getLoaderStatus() {
            return OpCameraNative.loaderStatus();
        }
    };

    @Override
    public void onCreate() {
        super.onCreate();
        Log.i(TAG, "service pid=" + Process.myPid() + " uid=" + Process.myUid());
        logLoaderStatus();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return mBinder;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        logLoaderStatus();
        return START_NOT_STICKY;
    }

    private void logLoaderStatus() {
        String status = OpCameraNative.loaderStatus();
        for (String line : status.split("\n")) {
            Log.i(TAG, "loader: " + line);
        }
    }
}
