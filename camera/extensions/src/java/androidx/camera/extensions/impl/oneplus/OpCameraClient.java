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

package androidx.camera.extensions.impl.oneplus;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.IBinder;
import android.os.RemoteException;
import android.util.Log;

import org.lineageos.camera.opcamera.IOpCameraProcessor;

public final class OpCameraClient {
    private static final String TAG = "OpCameraClient";
    private static final String SERVICE_PACKAGE = "org.lineageos.camera.opcamera";
    private static final String SERVICE_CLASS =
            "org.lineageos.camera.opcamera.OpCameraProcessorService";

    private static final Object LOCK = new Object();
    private static boolean sBinding;
    private static boolean sBound;

    private OpCameraClient() {
    }

    public static void bind(Context context) {
        if (context == null) {
            Log.w(TAG, "bind skipped: null context");
            return;
        }
        final Context appContext = context.getApplicationContext();
        final Context bindContext = appContext != null ? appContext : context;
        synchronized (LOCK) {
            if (sBound || sBinding) {
                return;
            }
            sBinding = true;
        }
        final ServiceConnection connection = new ServiceConnection() {
            @Override
            public void onServiceConnected(ComponentName name, IBinder binder) {
                IOpCameraProcessor service = IOpCameraProcessor.Stub.asInterface(binder);
                synchronized (LOCK) {
                    sBound = true;
                    sBinding = false;
                }
                Log.i(TAG, "service connected: " + name);
                try {
                    Log.i(TAG, "service version=" + service.getVersion());
                    String status = service.getLoaderStatus();
                    if (status != null) {
                        for (String line : status.split("\n")) {
                            Log.i(TAG, "service loader: " + line);
                        }
                    }
                } catch (RemoteException e) {
                    Log.w(TAG, "service call failed", e);
                }
            }

            @Override
            public void onServiceDisconnected(ComponentName name) {
                synchronized (LOCK) {
                    sBound = false;
                    sBinding = false;
                }
                Log.w(TAG, "service disconnected: " + name);
            }
        };
        Intent intent = new Intent();
        intent.setClassName(SERVICE_PACKAGE, SERVICE_CLASS);
        try {
            boolean ok = bindContext.bindService(intent, connection, Context.BIND_AUTO_CREATE);
            Log.i(TAG, "bindService returned " + ok);
            if (!ok) {
                synchronized (LOCK) {
                    sBinding = false;
                }
            }
        } catch (SecurityException e) {
            synchronized (LOCK) {
                sBinding = false;
            }
            Log.w(TAG, "bindService denied", e);
        }
    }
}
