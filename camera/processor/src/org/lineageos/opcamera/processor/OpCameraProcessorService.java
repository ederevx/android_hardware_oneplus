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

package org.lineageos.opcamera.processor;

import android.app.Service;
import android.content.Intent;
import android.os.Binder;
import android.os.IBinder;
import android.os.Process;
import android.util.Log;

public final class OpCameraProcessorService extends Service {
    private static final String TAG = "OpCameraProcessor";
    private static final String PERMISSION =
            "org.lineageos.opcamera.processor.permission.BIND_PROCESSOR";

    private final IOpCameraProcessor.Stub binder =
            new IOpCameraProcessor.Stub() {
                @Override
                public int getApiVersion() {
                    enforceCallingPermission(PERMISSION, "getApiVersion");
                    Log.i(TAG, "callerUid=" + Binder.getCallingUid()
                            + " callerPid=" + Binder.getCallingPid());
                    return IOpCameraProcessor.API_VERSION;
                }

                @Override
                public int getLoaderStatus() {
                    enforceCallingPermission(PERMISSION, "getLoaderStatus");
                    return loader().getStatus();
                }
            };

    @Override
    public IBinder onBind(Intent intent) {
        Log.i(TAG, "bind pid=" + Process.myPid()
                + " uid=" + Process.myUid()
                + " is64Bit=" + Process.is64Bit()
                + " source=" + getApplicationInfo().sourceDir);
        loader().start();
        return binder;
    }

    private NativeLoader loader() {
        return ((OpCameraProcessorApplication) getApplication()).getLoader();
    }
}
