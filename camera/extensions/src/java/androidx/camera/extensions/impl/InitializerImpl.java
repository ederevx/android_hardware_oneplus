/*
 * Copyright 2019 The Android Open Source Project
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

package androidx.camera.extensions.impl;

import android.content.Context;
import android.os.Process;
import android.util.Log;

import java.util.concurrent.Executor;
import java.util.concurrent.atomic.AtomicBoolean;

public final class InitializerImpl {
    private static final String TAG = "OpCameraExtensions";
    private static final Executor FALLBACK_EXECUTOR = Runnable::run;
    public static final int ERROR_UNKNOWN = 0;
    public static final int ERROR_INITIALIZE_VERSION_INCOMPATIBLE = 1;

    private InitializerImpl() {
    }

    public static void init(String version, Context context,
            OnExtensionsInitializedCallback callback, Executor executor) {
        Log.i(TAG, "init package=" + (context == null ? "null" : context.getPackageName())
                + " uid=" + Process.myUid()
                + " is64Bit=" + Process.is64Bit());
        Executor callbackExecutor = chooseExecutor(executor, context);
        AtomicBoolean dispatched = new AtomicBoolean();
        Runnable finish = () -> {
            if (!dispatched.compareAndSet(false, true)) {
                return;
            }
            try {
                callbackExecutor.execute(() -> {
                    if (callback != null) {
                        callback.onSuccess();
                    }
                });
            } catch (RuntimeException e) {
                Log.w(TAG, "Initialization callback dispatch failed", e);
            }
        };
        try {
            ProcessorReadiness.startForInitialization(context, finish);
        } catch (RuntimeException e) {
            Log.w(TAG, "Processor readiness scheduling failed", e);
            finish.run();
        }
    }

    public static void deinit(OnExtensionsDeinitializedCallback callback, Executor executor) {
        ProcessorReadiness.stop();
        Executor callbackExecutor = chooseExecutor(executor, null);
        callbackExecutor.execute(() -> {
            if (callback != null) {
                callback.onSuccess();
            }
        });
    }

    private static Executor chooseExecutor(Executor executor, Context context) {
        if (executor != null) {
            return executor;
        }
        if (context != null) {
            return context.getMainExecutor();
        }
        return FALLBACK_EXECUTOR;
    }

    public interface OnExtensionsInitializedCallback {
        void onSuccess();

        void onFailure(int error);
    }

    public interface OnExtensionsDeinitializedCallback {
        void onSuccess();

        void onFailure(int error);
    }
}
