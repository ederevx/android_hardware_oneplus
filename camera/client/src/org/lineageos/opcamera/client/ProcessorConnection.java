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

package org.lineageos.opcamera.client;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.IBinder;
import android.os.RemoteException;
import android.util.Log;

import org.lineageos.opcamera.processor.IOpCameraProcessor;

import java.util.concurrent.Executor;
import java.util.concurrent.Executors;
import java.util.concurrent.RejectedExecutionException;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

public final class ProcessorConnection implements AutoCloseable {
    private static final String TAG = "OpCameraClient";
    private static final String PACKAGE = "org.lineageos.opcamera.processor";
    private static final String ACTION = PACKAGE + ".action.BIND";
    private static final ComponentName COMPONENT =
            new ComponentName(PACKAGE, PACKAGE + ".OpCameraProcessorService");
    private static final int API_VERSION = IOpCameraProcessor.API_VERSION;
    private static final long DEFAULT_PENDING_POLL_MILLIS = 100; // Binder diagnostic sampling interval
    private static final long DEFAULT_TIMEOUT_SECONDS = 5;

    private enum Registration {
        NONE,
        BINDING,
        ATTEMPTED,
        RELEASED
    }

    public interface Callback {
        void onResult(int apiVersion, int loaderStatus);

        void onFailure(String reason);
    }

    private final Context context;
    private final Executor callbackExecutor;
    private final long timeoutSeconds;
    private final long pendingPollMillis;
    private final ScheduledExecutorService workerExecutor =
            Executors.newSingleThreadScheduledExecutor();
    private final ScheduledExecutorService deadlineExecutor =
            Executors.newSingleThreadScheduledExecutor();
    private final Object lock = new Object();
    private final AtomicBoolean closed = new AtomicBoolean();

    private Callback callback;
    private boolean started;
    private Registration registration = Registration.NONE;
    private boolean finished;
    private IOpCameraProcessor service;
    private ScheduledFuture<?> pendingPoll;
    private ScheduledFuture<?> timeout;

    private final ServiceConnection connection = new ServiceConnection() {
        @Override
        public void onServiceConnected(ComponentName name, IBinder binder) {
            onConnected(name, binder);
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            finishFailure("SERVICE_DIED");
        }

        @Override
        public void onBindingDied(ComponentName name) {
            finishFailure("SERVICE_DIED");
        }

        @Override
        public void onNullBinding(ComponentName name) {
            finishFailure("NULL_BINDING");
        }
    };

    public ProcessorConnection(Context context, Executor callbackExecutor) {
        this(context, callbackExecutor, DEFAULT_TIMEOUT_SECONDS, DEFAULT_PENDING_POLL_MILLIS);
    }

    public ProcessorConnection(Context context, Executor callbackExecutor,
            long timeoutSeconds, long pendingPollMillis) {
        if (timeoutSeconds <= 0) {
            throw new IllegalArgumentException("timeoutSeconds must be positive");
        }
        if (pendingPollMillis <= 0) {
            throw new IllegalArgumentException("pendingPollMillis must be positive");
        }
        Context application = context.getApplicationContext();
        this.context = application != null ? application : context;
        this.callbackExecutor = callbackExecutor;
        this.timeoutSeconds = timeoutSeconds;
        this.pendingPollMillis = pendingPollMillis;
    }

    public void probe(Callback callback) {
        boolean scheduled = true;
        synchronized (lock) {
            if (closed.get()) {
                return;
            }
            if (started) {
                throw new IllegalStateException("probe() already called");
            }
            started = true;
            this.callback = callback;
            try {
                timeout = deadlineExecutor.schedule(
                        () -> finishFailure("TIMEOUT"), timeoutSeconds, TimeUnit.SECONDS);
            } catch (RejectedExecutionException e) {
                Log.d(TAG, "deadline executor already stopped", e);
                scheduled = false;
            }
        }
        if (!scheduled) {
            finishFailure("CLIENT_STOPPED");
            return;
        }
        try {
            workerExecutor.execute(this::bindOnWorker);
        } catch (RejectedExecutionException e) {
            Log.d(TAG, "worker already stopped", e);
            finishFailure("CLIENT_STOPPED");
        }
    }

    @Override
    public void close() {
        if (!closed.compareAndSet(false, true)) {
            return;
        }
        final boolean doUnbind;
        synchronized (lock) {
            finished = true;
            cancelTimersLocked();
            callback = null;
            service = null;
            doUnbind = claimReleaseLocked();
        }
        try {
            if (doUnbind) {
                unbindSafely();
            }
        } finally {
            workerExecutor.shutdownNow();
            deadlineExecutor.shutdownNow();
        }
    }

    private static Intent createIntent() {
        return new Intent(ACTION).setComponent(COMPONENT);
    }

    private void bindOnWorker() {
        synchronized (lock) {
            if (closed.get() || finished || registration != Registration.NONE) {
                return;
            }
            registration = Registration.BINDING;
        }

        boolean accepted = false;
        String failure = null;
        boolean doUnbind = false;
        try {
            accepted = context.bindService(
                    createIntent(), Context.BIND_AUTO_CREATE, workerExecutor, connection);
        } catch (SecurityException e) {
            failure = "PERMISSION_DENIED";
        } catch (RuntimeException e) {
            Log.w(TAG, "bind failed", e);
            failure = "BIND_ERROR";
        } finally {
            synchronized (lock) {
                if (registration == Registration.BINDING) {
                    registration = Registration.ATTEMPTED;
                    if (closed.get() || finished) {
                        doUnbind = claimReleaseLocked();
                    }
                }
            }
            if (doUnbind) {
                unbindSafely();
            }
        }
        if (failure != null) {
            finishFailure(failure);
            return;
        }
        if (!accepted) {
            finishFailure("BIND_REJECTED");
        }
    }

    private void onConnected(ComponentName name, IBinder binder) {
        if (closed.get()) {
            return;
        }
        IOpCameraProcessor remote = IOpCameraProcessor.Stub.asInterface(binder);
        if (remote == null) {
            finishFailure("NULL_BINDING");
            return;
        }
        synchronized (lock) {
            if (closed.get() || finished) {
                return;
            }
            service = remote;
        }
        try {
            int version = remote.getApiVersion();
            if (version != API_VERSION) {
                finishFailure("VERSION_MISMATCH");
                return;
            }
        } catch (SecurityException e) {
            finishFailure("PERMISSION_DENIED");
            return;
        } catch (RemoteException e) {
            finishFailure("SERVICE_DIED");
            return;
        }
        synchronized (lock) {
            if (closed.get() || finished) {
                return;
            }
        }
        pollStatus();
    }

    private void pollStatus() {
        final IOpCameraProcessor remote;
        synchronized (lock) {
            if (closed.get() || finished) {
                return;
            }
            remote = service;
        }
        if (remote == null) {
            finishFailure("SERVICE_DIED");
            return;
        }
        final int status;
        try {
            status = remote.getLoaderStatus();
        } catch (SecurityException e) {
            finishFailure("PERMISSION_DENIED");
            return;
        } catch (RemoteException e) {
            finishFailure("SERVICE_DIED");
            return;
        }
        boolean scheduleFailed = false;
        synchronized (lock) {
            if (closed.get() || finished) {
                return;
            }
            if (status == IOpCameraProcessor.STATUS_PENDING) {
                try {
                    pendingPoll = workerExecutor.schedule(
                            this::pollStatus, pendingPollMillis, TimeUnit.MILLISECONDS);
                } catch (RejectedExecutionException e) {
                    Log.d(TAG, "worker already stopped", e);
                    scheduleFailed = true;
                }
                if (!scheduleFailed) {
                    return;
                }
            }
        }
        if (scheduleFailed) {
            finishFailure("CLIENT_STOPPED");
            return;
        }
        finishResult(API_VERSION, status);
    }

    private void finishResult(int apiVersion, int loaderStatus) {
        finish(apiVersion, loaderStatus, null);
    }

    private void finishFailure(String reason) {
        finish(0, 0, reason);
    }

    private void finish(int apiVersion, int loaderStatus, String failure) {
        final Callback callback;
        final boolean doUnbind;
        synchronized (lock) {
            if (finished || closed.get()) {
                return;
            }
            finished = true;
            cancelTimersLocked();
            callback = this.callback;
            this.callback = null;
            service = null;
            doUnbind = claimReleaseLocked();
        }
        try {
            if (callback != null) {
                try {
                    callbackExecutor.execute(() -> {
                        if (closed.get()) {
                            return;
                        }
                        if (failure != null) {
                            callback.onFailure(failure);
                        } else {
                            callback.onResult(apiVersion, loaderStatus);
                        }
                    });
                } catch (RejectedExecutionException e) {
                    Log.w(TAG, "callback rejected", e);
                }
            }
        } finally {
            try {
                if (doUnbind) {
                    unbindSafely();
                }
            } finally {
                workerExecutor.shutdownNow();
                deadlineExecutor.shutdownNow();
            }
        }
    }

    private boolean claimReleaseLocked() {
        if (registration != Registration.ATTEMPTED) {
            return false;
        }
        registration = Registration.RELEASED;
        return true;
    }

    private void unbindSafely() {
        try {
            context.unbindService(connection);
        } catch (RuntimeException e) {
            Log.w(TAG, "unbind failed", e);
        }
    }

    private void cancelTimersLocked() {
        if (pendingPoll != null) {
            pendingPoll.cancel(false);
            pendingPoll = null;
        }
        if (timeout != null) {
            timeout.cancel(false);
            timeout = null;
        }
    }
}
