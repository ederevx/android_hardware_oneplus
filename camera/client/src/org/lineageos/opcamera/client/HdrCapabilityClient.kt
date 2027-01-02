/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.opcamera.client

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.IBinder
import android.os.RemoteException
import android.os.SystemClock
import android.util.Log
import java.util.concurrent.Executor
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import org.lineageos.opcamera.processing.HdrCapability
import org.lineageos.opcamera.processor.IProcessingSessionFactory

/**
 * Queries the qualified vendor HDR capabilities from OpCameraProcessor.
 *
 * A single instance performs at most one query. Call [query] off the main
 * thread; [query] itself bounds the caller's wait and closes the binding on
 * every path. Any failure returns [Result.Failed] and the caller must treat
 * HDR as unavailable.
 */
class HdrCapabilityClient(
    context: Context
) : AutoCloseable {

    sealed interface Result {
        data class Available(
            val capabilities: List<HdrCapability>
        ) : Result

        data class Failed(val reason: String) : Result
    }

    private enum class Registration {
        NONE,
        BINDING,
        ATTEMPTED,
        RELEASED
    }

    private val context: Context = context.applicationContext ?: context
    private val lock = Any()
    private val closed = AtomicBoolean()
    private val worker: ScheduledExecutorService =
        Executors.newSingleThreadScheduledExecutor { runnable ->
            Thread(runnable, "HdrCapabilityQuery").apply {
                isDaemon = true
            }
        }
    private var started = false
    private var finished = false
    private var registration = Registration.NONE
    private var result: Result? = null
    private var connection: ServiceConnection? = null

    private val connectionExecutor = Executor { command ->
        try {
            worker.execute(command)
        } catch (e: RejectedExecutionException) {
            if (!worker.isShutdown) {
                throw e
            }
        }
    }

    fun query(timeoutMillis: Long): Result {
        if (timeoutMillis <= 0L) {
            return Result.Failed("TIMEOUT")
        }
        synchronized(lock) {
            if (closed.get()) {
                return Result.Failed("CLIENT_CLOSED")
            }
            if (started) {
                return Result.Failed("ALREADY_STARTED")
            }
            started = true
        }
        try {
            worker.execute(::bindOnWorker)
        } catch (e: RejectedExecutionException) {
            Log.w(TAG, "query worker rejected", e)
            return complete(Result.Failed("CLIENT_STOPPED"))
        }
        val now = SystemClock.elapsedRealtime()
        val deadline = now + minOf(timeoutMillis, Long.MAX_VALUE - now)
        while (true) {
            val completed = synchronized(lock) { result }
            if (completed != null) {
                close()
                return completed
            }
            val remaining = deadline - SystemClock.elapsedRealtime()
            if (remaining <= 0L) {
                close()
                return Result.Failed("TIMEOUT")
            }
            try {
                Thread.sleep(minOf(remaining, 10L))
            } catch (e: InterruptedException) {
                Thread.currentThread().interrupt()
                close()
                return Result.Failed("INTERRUPTED")
            }
        }
    }

    override fun close() {
        if (!closed.compareAndSet(false, true)) {
            return
        }
        val doUnbind: Boolean
        synchronized(lock) {
            finished = true
            result = result ?: Result.Failed("CLIENT_CLOSED")
            doUnbind = registration == Registration.ATTEMPTED
            if (doUnbind) {
                registration = Registration.RELEASED
            }
        }
        if (doUnbind) {
            unbindSafely()
        }
        worker.shutdownNow()
    }

    private fun bindOnWorker() {
        if (closed.get()) {
            complete(Result.Failed("CLIENT_CLOSED"))
            return
        }
        val connection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName, binder: IBinder) {
                onConnected(binder)
            }

            override fun onServiceDisconnected(name: ComponentName) {
                complete(Result.Failed("SERVICE_DIED"))
            }

            override fun onBindingDied(name: ComponentName) {
                complete(Result.Failed("SERVICE_DIED"))
            }

            override fun onNullBinding(name: ComponentName) {
                complete(Result.Failed("NULL_BINDING"))
            }
        }
        synchronized(lock) {
            if (closed.get() || finished) {
                return
            }
            if (registration != Registration.NONE) {
                return
            }
            registration = Registration.BINDING
            this.connection = connection
        }
        var accepted = false
        var failure: String? = null
        try {
            accepted = context.bindService(
                Intent(ACTION).setComponent(COMPONENT),
                Context.BIND_AUTO_CREATE,
                connectionExecutor,
                connection
            )
        } catch (e: SecurityException) {
            failure = "PERMISSION_DENIED"
        } catch (e: RuntimeException) {
            Log.w(TAG, "bind failed", e)
            failure = "BIND_ERROR"
        }
        if (failure != null) {
            complete(Result.Failed(failure))
            return
        }
        if (!accepted) {
            complete(Result.Failed("BIND_REJECTED"))
            return
        }
        val doUnbind: Boolean
        synchronized(lock) {
            if (registration == Registration.BINDING) {
                registration = Registration.ATTEMPTED
            }
            doUnbind = closed.get() || finished
            if (doUnbind && registration == Registration.ATTEMPTED) {
                registration = Registration.RELEASED
            }
        }
        if (doUnbind) {
            unbindSafely()
        }
    }

    private fun onConnected(binder: IBinder) {
        if (closed.get()) {
            return
        }
        val factory = IProcessingSessionFactory.Stub.asInterface(binder)
        if (factory == null) {
            complete(Result.Failed("NULL_BINDING"))
            return
        }
        val capabilities = try {
            factory.getHdrCapabilities()
        } catch (e: SecurityException) {
            complete(Result.Failed("PERMISSION_DENIED"))
            return
        } catch (e: RemoteException) {
            complete(Result.Failed("SERVICE_DIED"))
            return
        } catch (e: RuntimeException) {
            Log.w(TAG, "capability query failed", e)
            complete(Result.Failed("CAPABILITY_ERROR"))
            return
        }
        if (capabilities == null) {
            complete(Result.Failed("MALFORMED_CAPABILITY"))
            return
        }
        val seen = HashSet<String>()
        val list = ArrayList<HdrCapability>(capabilities.size)
        for (capability in capabilities) {
            if (capability == null) {
                complete(Result.Failed("MALFORMED_CAPABILITY"))
                return
            }
            if (!seen.add(capability.cameraId)) {
                complete(Result.Failed("DUPLICATE_CAPABILITY"))
                return
            }
            list.add(capability)
        }
        complete(Result.Available(list))
    }

    private fun complete(value: Result): Result {
        val doUnbind: Boolean
        synchronized(lock) {
            if (result != null) {
                return result!!
            }
            result = value
            finished = true
            doUnbind = registration == Registration.ATTEMPTED
            if (doUnbind) {
                registration = Registration.RELEASED
            }
        }
        if (doUnbind) {
            unbindSafely()
        }
        return value
    }

    private fun unbindSafely() {
        val active = synchronized(lock) { connection }
        if (active == null) {
            return
        }
        try {
            context.unbindService(active)
        } catch (e: RuntimeException) {
            Log.w(TAG, "unbind failed", e)
        }
        synchronized(lock) {
            if (connection === active) {
                connection = null
            }
        }
    }

    private companion object {
        const val TAG = "OpCameraHdrClient"
        const val PACKAGE = "org.lineageos.opcamera.processor"
        const val ACTION = "$PACKAGE.action.BIND_SESSION"
        val COMPONENT = ComponentName(
            PACKAGE,
            "$PACKAGE.OpCameraProcessingService"
        )
    }
}
