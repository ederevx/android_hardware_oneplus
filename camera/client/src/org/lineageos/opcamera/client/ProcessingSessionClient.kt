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
import android.os.Binder
import android.os.IBinder
import android.os.RemoteException
import android.os.SharedMemory
import android.os.SystemClock
import android.util.Log
import java.lang.ref.Reference
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingRequest
import org.lineageos.opcamera.processing.ProcessingStatus
import org.lineageos.opcamera.processor.IProcessingSession
import org.lineageos.opcamera.processor.IProcessingSessionFactory

/**
 * Submits at most one request. Call off the main thread.
 *
 * The caller owns both distinct memory regions and must keep them open,
 * unchanged and exclusively reserved until [awaitReleased] returns true.
 * The request and its contents must also remain unchanged.
 *
 * A failed remote close can leave release unconfirmed indefinitely.
 * The client never closes the caller's handles.
 */
class ProcessingSessionClient internal constructor(
    context: Context,
    private val startWorker: (Runnable) -> Unit
) : AutoCloseable {
    constructor(context: Context) : this(context, ::startWorkerThread)

    sealed class Outcome {
        class Completed(val statusCode: Int) : Outcome()
        class Failed(val reason: String) : Outcome()
    }

    private enum class Registration {
        NONE,
        BINDING,
        ATTEMPTED,
        RELEASED
    }

    private val context: Context = context.applicationContext ?: context
    private val lock = Any()
    private var started = false
    private var closed = false
    private var cancelled = false
    private var outcome: Outcome? = null
    private var registration = Registration.NONE
    private var bindFinished = false
    private var bindFailure: String? = null
    private var factory: IProcessingSessionFactory? = null
    private var connection: ServiceConnection? = null
    private var bindWaiter: CountDownLatch? = null
    private val resultReady = CountDownLatch(1)
    private val released = CountDownLatch(1)

    @Volatile
    private var lastBindFailure = "CLIENT_STOPPED"

    /**
     * Submits the single request. [timeoutMillis] bounds the caller's wait.
     * A synchronous Binder call already in progress may finish after timeout,
     * interruption or [close]. Neither cancellation nor a returned outcome
     * establishes release.
     */
    fun process(
        request: ProcessingRequest,
        inputMemory: SharedMemory,
        outputMemory: SharedMemory,
        timeoutMillis: Long
    ): Outcome {
        synchronized(lock) {
            if (started) {
                return Outcome.Failed("ALREADY_STARTED")
            }
            if (closed) {
                return Outcome.Failed("CLIENT_CLOSED")
            }
            started = true
        }
        if (timeoutMillis <= 0L) {
            return finishWithoutWorker(Outcome.Failed("TIMEOUT"))
        }
        val now = SystemClock.elapsedRealtime()
        val deadline = if (timeoutMillis > Long.MAX_VALUE - now) {
            Long.MAX_VALUE
        } else {
            now + timeoutMillis
        }
        if (inputMemory === outputMemory) {
            return finishWithoutWorker(Outcome.Failed("SAME_MEMORY"))
        }
        val validation = try {
            ProcessingLimits.checkRequest(
                request,
                inputMemory.size,
                outputMemory.size
            )
        } catch (error: RuntimeException) {
            Log.w(TAG, "shared memory unavailable", error)
            return finishWithoutWorker(Outcome.Failed("SHARED_MEMORY"))
        }
        if (validation != ProcessingStatus.OK) {
            return finishWithoutWorker(Outcome.Failed(validation.name))
        }
        val early = synchronized(lock) {
            if (closed || cancelled || outcome != null) {
                outcome
            } else {
                null
            }
        }
        if (early != null) {
            return finishWithoutWorker(early)
        }
        try {
            startWorker(Runnable {
                runRequest(request, inputMemory, outputMemory, deadline)
            })
        } catch (error: RuntimeException) {
            Log.w(TAG, "worker start failed", error)
            return finishWithoutWorker(Outcome.Failed("WORKER_START_FAILED"))
        } catch (error: OutOfMemoryError) {
            Log.w(TAG, "worker start failed", error)
            return finishWithoutWorker(Outcome.Failed("WORKER_START_FAILED"))
        }
        return awaitOutcome(deadline)
    }

    fun awaitReleased(timeoutMillis: Long): Boolean {
        if (released.count == 0L) {
            return true
        }
        if (timeoutMillis <= 0L) {
            return false
        }
        return try {
            released.await(timeoutMillis, TimeUnit.MILLISECONDS)
        } catch (error: InterruptedException) {
            Thread.currentThread().interrupt()
            false
        }
    }

    override fun close() {
        synchronized(lock) {
            if (closed) {
                return
            }
            closed = true
            if (!started) {
                released.countDown()
            } else if (outcome == null) {
                cancelLocked("CLIENT_CLOSED")
            }
        }
    }

    private fun finishWithoutWorker(value: Outcome): Outcome =
        synchronized(lock) {
            released.countDown()
            publishLocked(value)
        }

    private fun publishLocked(value: Outcome): Outcome {
        val existing = outcome
        if (existing != null) {
            return existing
        }
        outcome = value
        resultReady.countDown()
        return value
    }

    private fun cancelLocked(reason: String): Outcome {
        val existing = outcome
        if (existing != null) {
            return existing
        }
        cancelled = true
        if (!bindFinished) {
            finishBindLocked(reason)
        }
        return publishLocked(Outcome.Failed(reason))
    }

    private fun isStopped(): Boolean =
        synchronized(lock) { closed || cancelled }

    private fun awaitOutcome(deadline: Long): Outcome {
        try {
            val remaining = deadline - SystemClock.elapsedRealtime()
            if (remaining > 0L) {
                resultReady.await(remaining, TimeUnit.MILLISECONDS)
            }
        } catch (error: InterruptedException) {
            Thread.currentThread().interrupt()
            return synchronized(lock) {
                cancelLocked("INTERRUPTED")
            }
        }
        return synchronized(lock) {
            outcome ?: cancelLocked("TIMEOUT")
        }
    }

    private fun runRequest(
        request: ProcessingRequest,
        inputMemory: SharedMemory,
        outputMemory: SharedMemory,
        deadline: Long
    ) {
        var session: IProcessingSession? = null
        var memoryMayBeHeld = false
        var result: Outcome = Outcome.Failed("ERROR")
        var token: Binder? = null
        try {
            token = Binder()
            val remote = bind(deadline)
            if (remote == null) {
                result = Outcome.Failed(lastBindFailure)
                return
            }
            stoppedReason(deadline)?.let { reason ->
                result = Outcome.Failed(reason)
                return
            }
            val active = remote.createSession()
            session = active
            stoppedReason(deadline)?.let { reason ->
                result = Outcome.Failed(reason)
                return
            }
            memoryMayBeHeld = true
            val status = active.beginRequest(
                request,
                inputMemory,
                outputMemory,
                token
            )
            if (status != ProcessingStatus.OK.code) {
                memoryMayBeHeld = !isDefinitiveRejection(status)
                result = Outcome.Completed(status)
                return
            }
            stoppedReason(deadline)?.let { reason ->
                result = Outcome.Failed(reason)
                return
            }
            result = Outcome.Completed(active.process())
        } catch (error: SecurityException) {
            result = Outcome.Failed("PERMISSION_DENIED")
        } catch (error: RemoteException) {
            result = Outcome.Failed("SERVICE_DIED")
        } catch (error: RuntimeException) {
            Log.w(TAG, "processing request failed", error)
            result = Outcome.Failed("ERROR")
        } finally {
            try {
                memoryMayBeHeld = releaseSession(session, memoryMayBeHeld)
            } finally {
                try {
                    unbind()
                } finally {
                    Reference.reachabilityFence(token)
                    finishWorker(result, memoryMayBeHeld, deadline)
                }
            }
        }
    }

    private fun isDefinitiveRejection(status: Int): Boolean =
        status == ProcessingStatus.INVALID_FRAME.code ||
            status == ProcessingStatus.LIMIT_EXCEEDED.code ||
            status == ProcessingStatus.NOT_OPEN.code ||
            status == ProcessingStatus.ALREADY_OPEN.code ||
            status == ProcessingStatus.BACKEND_UNAVAILABLE.code ||
            status == ProcessingStatus.BACKEND_FAILURE.code

    private fun releaseSession(
        session: IProcessingSession?,
        memoryMayBeHeld: Boolean
    ): Boolean {
        if (session == null) {
            return memoryMayBeHeld
        }
        return try {
            session.close()
            false
        } catch (error: RemoteException) {
            Log.w(TAG, "session close failed", error)
            memoryMayBeHeld
        } catch (error: RuntimeException) {
            Log.w(TAG, "session close failed", error)
            memoryMayBeHeld
        }
    }

    private fun stoppedReason(deadline: Long): String? =
        synchronized(lock) {
            when {
                closed -> "CLIENT_CLOSED"
                cancelled -> (outcome as? Outcome.Failed)?.reason
                    ?: "CLIENT_STOPPED"
                SystemClock.elapsedRealtime() >= deadline -> {
                    cancelLocked("TIMEOUT")
                    "TIMEOUT"
                }
                else -> null
            }
        }

    private fun finishWorker(
        result: Outcome,
        memoryMayBeHeld: Boolean,
        deadline: Long
    ) {
        synchronized(lock) {
            if (!memoryMayBeHeld) {
                released.countDown()
            }
            if (outcome != null) {
                return
            }
            when {
                SystemClock.elapsedRealtime() >= deadline ->
                    cancelLocked("TIMEOUT")
                memoryMayBeHeld ->
                    publishLocked(Outcome.Failed("RELEASE_UNCONFIRMED"))
                else ->
                    publishLocked(result)
            }
        }
    }

    private fun bind(deadlineMillis: Long): IProcessingSessionFactory? {
        stoppedReason(deadlineMillis)?.let {
            lastBindFailure = it
            return null
        }
        val latch = CountDownLatch(1)
        val serviceConnection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName, binder: IBinder) {
                if (isStopped()) {
                    synchronized(lock) {
                        finishBindLocked("CLIENT_STOPPED")
                    }
                    return
                }
                val remote = IProcessingSessionFactory.Stub.asInterface(binder)
                synchronized(lock) {
                    if (closed || cancelled || registration == Registration.RELEASED) {
                        return
                    }
                    if (remote == null) {
                        finishBindLocked("NULL_BINDING")
                    } else {
                        finishBindLocked(null, remote)
                    }
                }
            }

            override fun onServiceDisconnected(name: ComponentName) {
                synchronized(lock) {
                    if (!closed && !cancelled && registration != Registration.RELEASED) {
                        finishBindLocked("SERVICE_DIED")
                    }
                }
            }

            override fun onBindingDied(name: ComponentName) {
                synchronized(lock) {
                    if (!closed && !cancelled && registration != Registration.RELEASED) {
                        finishBindLocked("SERVICE_DIED")
                    }
                }
            }

            override fun onNullBinding(name: ComponentName) {
                synchronized(lock) {
                    if (!closed && !cancelled && registration != Registration.RELEASED) {
                        finishBindLocked("NULL_BINDING")
                    }
                }
            }
        }
        synchronized(lock) {
            if (closed || cancelled) {
                lastBindFailure = "CLIENT_STOPPED"
                return null
            }
            if (registration != Registration.NONE) {
                lastBindFailure = "BIND_ERROR"
                return null
            }
            registration = Registration.BINDING
            connection = serviceConnection
            bindFinished = false
            bindFailure = null
            factory = null
            bindWaiter = latch
        }
        var failure: String? = null
        var accepted = false
        try {
            accepted = context.bindService(
                Intent(ACTION).setComponent(COMPONENT),
                serviceConnection,
                Context.BIND_AUTO_CREATE
            )
        } catch (error: SecurityException) {
            failure = "PERMISSION_DENIED"
        } catch (error: RuntimeException) {
            Log.w(TAG, "bind failed", error)
            failure = "BIND_ERROR"
        }
        synchronized(lock) {
            if (registration == Registration.BINDING) {
                registration = Registration.ATTEMPTED
            }
            if (failure != null || !accepted) {
                val reason = failure ?: "BIND_REJECTED"
                bindFailure = reason
                lastBindFailure = reason
                factory = null
                if (!bindFinished) {
                    bindFinished = true
                    bindWaiter?.countDown()
                }
            } else if (isStopped()) {
                finishBindLocked("CLIENT_STOPPED")
            }
        }
        while (true) {
            val finished = synchronized(lock) { bindFinished }
            if (finished) {
                break
            }
            val remaining = deadlineMillis - SystemClock.elapsedRealtime()
            if (remaining <= 0) {
                synchronized(lock) {
                    cancelLocked("TIMEOUT")
                }
                break
            }
            val signalled = try {
                latch.await(remaining, TimeUnit.MILLISECONDS)
            } catch (error: InterruptedException) {
                Thread.currentThread().interrupt()
                synchronized(lock) {
                    cancelLocked("CLIENT_STOPPED")
                }
                true
            }
            if (signalled) {
                break
            }
        }
        return synchronized(lock) {
            when {
                failure != null -> {
                    lastBindFailure = failure
                    null
                }
                !accepted -> {
                    lastBindFailure = "BIND_REJECTED"
                    null
                }
                closed || cancelled -> {
                    lastBindFailure = "CLIENT_STOPPED"
                    null
                }
                bindFailure != null -> {
                    lastBindFailure = requireNotNull(bindFailure)
                    null
                }
                else -> factory
            }
        }
    }

    private fun finishBindLocked(
        failure: String?,
        readyFactory: IProcessingSessionFactory? = null
    ) {
        if (bindFinished) {
            return
        }
        bindFinished = true
        bindFailure = failure
        if (failure != null) {
            lastBindFailure = failure
            factory = null
        } else {
            factory = readyFactory
        }
        bindWaiter?.countDown()
    }

    private fun unbind() {
        val serviceConnection = synchronized(lock) {
            if (registration != Registration.ATTEMPTED) {
                null
            } else {
                registration = Registration.RELEASED
                val active = connection
                connection = null
                factory = null
                bindWaiter = null
                active
            }
        }
        if (serviceConnection == null) {
            return
        }
        try {
            context.unbindService(serviceConnection)
        } catch (error: RuntimeException) {
            Log.w(TAG, "unbind failed", error)
        }
    }

    private companion object {
        const val TAG = "OpCameraClient"
        const val PACKAGE = "org.lineageos.opcamera.processor"
        const val ACTION = "$PACKAGE.action.BIND_SESSION"
        val COMPONENT = ComponentName(
            PACKAGE,
            "$PACKAGE.OpCameraProcessingService"
        )
    }
}

private fun startWorkerThread(task: Runnable) {
    Thread(task, "opcamera-processing-session").apply {
        isDaemon = true
        start()
    }
}
