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

package org.lineageos.opcamera.client

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.IBinder
import android.os.RemoteException
import android.util.Log
import java.util.concurrent.Executor
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import org.lineageos.opcamera.processor.IOpCameraProcessor

class ProcessorConnection(
    context: Context,
    private val callbackExecutor: Executor,
    private val timeoutSeconds: Long,
    private val pendingPollMillis: Long
) : AutoCloseable {
    constructor(context: Context, callbackExecutor: Executor) : this(
        context,
        callbackExecutor,
        DEFAULT_TIMEOUT_SECONDS,
        DEFAULT_PENDING_POLL_MILLIS
    )

    interface Callback {
        fun onResult(apiVersion: Int, loaderStatus: Int)
        fun onFailure(reason: String)
    }

    private enum class Registration {
        NONE,
        BINDING,
        ATTEMPTED,
        RELEASED
    }

    init {
        require(timeoutSeconds > 0) {
            "timeoutSeconds must be positive"
        }
        require(pendingPollMillis > 0) {
            "pendingPollMillis must be positive"
        }
    }

    private val context = context.applicationContext ?: context

    private val workerExecutor: ScheduledExecutorService =
        Executors.newSingleThreadScheduledExecutor()
    private val deadlineExecutor: ScheduledExecutorService =
        Executors.newSingleThreadScheduledExecutor()
    private val lock = Any()
    private val closed = AtomicBoolean()

    // Framework callbacks can arrive after unbind or while bind is returning.
    private val connectionExecutor = Executor { command ->
        try {
            workerExecutor.execute(command)
        } catch (e: RejectedExecutionException) {
            if (!workerExecutor.isShutdown) {
                throw e
            }
        }
    }

    private var callback: Callback? = null
    private var started = false
    private var registration = Registration.NONE
    private var finished = false
    private var service: IOpCameraProcessor? = null
    private var pendingPoll: ScheduledFuture<*>? = null
    private var timeout: ScheduledFuture<*>? = null

    private val connection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName, binder: IBinder) {
            onConnected(name, binder)
        }

        override fun onServiceDisconnected(name: ComponentName) {
            finishFailure("SERVICE_DIED")
        }

        override fun onBindingDied(name: ComponentName) {
            finishFailure("SERVICE_DIED")
        }

        override fun onNullBinding(name: ComponentName) {
            finishFailure("NULL_BINDING")
        }
    }

    fun probe(callback: Callback?) {
        var scheduled = true
        synchronized(lock) {
            if (closed.get()) {
                return
            }
            check(!started) { "probe() already called" }
            started = true
            this.callback = callback

            try {
                timeout = deadlineExecutor.schedule(
                    Runnable { finishFailure("TIMEOUT") },
                    timeoutSeconds,
                    TimeUnit.SECONDS
                )
            } catch (e: RejectedExecutionException) {
                Log.d(TAG, "deadline executor already stopped", e)
                scheduled = false
            }
        }

        if (!scheduled) {
            finishFailure("CLIENT_STOPPED")
            return
        }

        try {
            workerExecutor.execute(::bindOnWorker)
        } catch (e: RejectedExecutionException) {
            Log.d(TAG, "worker already stopped", e)
            finishFailure("CLIENT_STOPPED")
        }
    }

    override fun close() {
        if (!closed.compareAndSet(false, true)) {
            return
        }

        val doUnbind = synchronized(lock) {
            finished = true
            cancelTimersLocked()
            callback = null
            service = null
            claimReleaseLocked()
        }

        try {
            if (doUnbind) {
                unbindSafely()
            }
        } finally {
            workerExecutor.shutdownNow()
            deadlineExecutor.shutdownNow()
        }
    }

    private fun createIntent(): Intent =
        Intent(ACTION).setComponent(COMPONENT)

    private fun bindOnWorker() {
        synchronized(lock) {
            if (closed.get() || finished || registration != Registration.NONE) {
                return
            }
            registration = Registration.BINDING
        }

        var accepted = false
        var failure: String? = null

        try {
            accepted = context.bindService(
                createIntent(),
                Context.BIND_AUTO_CREATE,
                connectionExecutor,
                connection
            )
        } catch (e: SecurityException) {
            failure = "PERMISSION_DENIED"
        } catch (e: RuntimeException) {
            Log.w(TAG, "bind failed", e)
            failure = "BIND_ERROR"
        } finally {
            val doUnbind = synchronized(lock) {
                if (registration == Registration.BINDING) {
                    registration = Registration.ATTEMPTED
                    (closed.get() || finished) && claimReleaseLocked()
                } else {
                    false
                }
            }
            if (doUnbind) {
                unbindSafely()
            }
        }

        if (failure != null) {
            finishFailure(failure)
            return
        }
        if (!accepted) {
            finishFailure("BIND_REJECTED")
        }
    }

    private fun onConnected(name: ComponentName, binder: IBinder) {
        if (closed.get()) {
            return
        }
        val remote = IOpCameraProcessor.Stub.asInterface(binder)
        if (remote == null) {
            finishFailure("NULL_BINDING")
            return
        }
        synchronized(lock) {
            if (closed.get() || finished) {
                return
            }
            service = remote
        }
        try {
            val version = remote.getApiVersion()
            if (version != API_VERSION) {
                finishFailure("VERSION_MISMATCH")
                return
            }
        } catch (e: SecurityException) {
            finishFailure("PERMISSION_DENIED")
            return
        } catch (e: RemoteException) {
            finishFailure("SERVICE_DIED")
            return
        }
        synchronized(lock) {
            if (closed.get() || finished) {
                return
            }
        }
        pollStatus()
    }

    private fun pollStatus() {
        val remote = synchronized(lock) {
            if (closed.get() || finished) {
                return
            }
            service
        }

        if (remote == null) {
            finishFailure("SERVICE_DIED")
            return
        }

        val status = try {
            remote.getLoaderStatus()
        } catch (e: SecurityException) {
            finishFailure("PERMISSION_DENIED")
            return
        } catch (e: RemoteException) {
            finishFailure("SERVICE_DIED")
            return
        }

        var scheduleFailed = false
        synchronized(lock) {
            if (closed.get() || finished) {
                return
            }
            if (status == IOpCameraProcessor.STATUS_PENDING) {
                try {
                    pendingPoll = workerExecutor.schedule(
                        Runnable { pollStatus() },
                        pendingPollMillis,
                        TimeUnit.MILLISECONDS
                    )
                } catch (e: RejectedExecutionException) {
                    Log.d(TAG, "worker already stopped", e)
                    scheduleFailed = true
                }
                if (!scheduleFailed) {
                    return
                }
            }
        }
        if (scheduleFailed) {
            finishFailure("CLIENT_STOPPED")
            return
        }
        finishResult(API_VERSION, status)
    }

    private fun finishResult(apiVersion: Int, loaderStatus: Int) {
        finish(apiVersion, loaderStatus, null)
    }

    private fun finishFailure(reason: String) {
        finish(0, 0, reason)
    }

    private fun finish(apiVersion: Int, loaderStatus: Int, failure: String?) {
        val target: Callback?
        val doUnbind: Boolean

        synchronized(lock) {
            if (finished || closed.get()) {
                return
            }
            finished = true
            cancelTimersLocked()
            target = callback
            callback = null
            service = null
            doUnbind = claimReleaseLocked()
        }

        try {
            if (target != null) {
                try {
                    callbackExecutor.execute {
                        if (closed.get()) {
                            return@execute
                        }
                        if (failure != null) {
                            target.onFailure(failure)
                        } else {
                            target.onResult(apiVersion, loaderStatus)
                        }
                    }
                } catch (e: RejectedExecutionException) {
                    Log.w(TAG, "callback rejected", e)
                }
            }
        } finally {
            try {
                if (doUnbind) {
                    unbindSafely()
                }
            } finally {
                workerExecutor.shutdownNow()
                deadlineExecutor.shutdownNow()
            }
        }
    }

    private fun claimReleaseLocked(): Boolean {
        if (registration != Registration.ATTEMPTED) {
            return false
        }
        registration = Registration.RELEASED
        return true
    }

    private fun unbindSafely() {
        try {
            context.unbindService(connection)
        } catch (e: RuntimeException) {
            Log.w(TAG, "unbind failed", e)
        }
    }

    private fun cancelTimersLocked() {
        pendingPoll?.cancel(false)
        pendingPoll = null

        timeout?.cancel(false)
        timeout = null
    }

    private companion object {
        const val TAG = "OpCameraClient"
        const val PACKAGE = "org.lineageos.opcamera.processor"
        const val ACTION = "$PACKAGE.action.BIND"
        const val API_VERSION = IOpCameraProcessor.API_VERSION
        // Binder diagnostic sampling interval
        const val DEFAULT_PENDING_POLL_MILLIS = 100L
        const val DEFAULT_TIMEOUT_SECONDS = 5L

        val COMPONENT = ComponentName(
            PACKAGE,
            "$PACKAGE.OpCameraProcessorService"
        )
    }
}
