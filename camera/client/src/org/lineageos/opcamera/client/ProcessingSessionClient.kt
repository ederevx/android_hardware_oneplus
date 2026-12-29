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
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference
import org.lineageos.opcamera.processing.FrameFormat
import org.lineageos.opcamera.processing.FrameSetSpec
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.PlaneSpec
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingRequest
import org.lineageos.opcamera.processing.ProcessingStatus
import org.lineageos.opcamera.processor.IProcessingSessionFactory

class ProcessingSessionClient(context: Context) : AutoCloseable {
    sealed class Outcome {
        class Completed(val statusCode: Int, val output: ByteArray) : Outcome()
        class Failed(val reason: String) : Outcome()
    }

    private enum class Registration {
        NONE,
        BINDING,
        ATTEMPTED,
        RELEASED
    }

    private val context: Context = context.applicationContext ?: context
    private val closed = AtomicBoolean(false)
    private val cancelled = AtomicBoolean(false)
    private val lock = Any()
    private var registration = Registration.NONE
    private var bindFinished = false
    private var bindFailure: String? = null
    private var factory: IProcessingSessionFactory? = null
    private var connection: ServiceConnection? = null
    private var bindWaiter: CountDownLatch? = null

    @Volatile
    private var lastBindFailure = "CLIENT_STOPPED"

    /**
     * Exactly one bind, one session, one request, one process call. Blocking;
     * every wait is bounded by [timeoutMillis]. Output region reuses the input
     * layout.
     */
    fun roundTrip(
        width: Int,
        height: Int,
        luma: ByteArray,
        lumaStride: Int,
        timeoutMillis: Long
    ): Outcome {
        if (closed.get()) {
            return Outcome.Failed("CLIENT_CLOSED")
        }
        if (timeoutMillis <= 0) {
            return Outcome.Failed("TIMEOUT")
        }
        if (width <= 0 || height <= 0 ||
            width > ProcessingLimits.MAX_DIMENSION ||
            height > ProcessingLimits.MAX_DIMENSION
        ) {
            return Outcome.Failed("INVALID_SIZE")
        }
        if (lumaStride < width) {
            return Outcome.Failed("INVALID_STRIDE")
        }
        val lumaBytes = lumaStride * height
        if (luma.size != lumaBytes) {
            return Outcome.Failed("INVALID_BUFFER")
        }
        val chromaWidth = (width + 1) / 2
        val chromaRows = (height + 1) / 2
        val chromaBytes = chromaWidth * chromaRows
        val regionBytes = lumaBytes + 2 * chromaBytes
        if (regionBytes > ProcessingLimits.MAX_REGION_BYTES) {
            return Outcome.Failed("LIMIT")
        }

        val now = SystemClock.elapsedRealtime()
        val deadlineMillis = if (timeoutMillis > Long.MAX_VALUE - now) {
            Long.MAX_VALUE
        } else {
            now + timeoutMillis
        }
        val result = AtomicReference<Outcome?>(null)
        val worker = Thread(
            {
                result.set(
                    execute(
                        width,
                        height,
                        luma,
                        lumaStride,
                        lumaBytes,
                        chromaWidth,
                        chromaBytes,
                        regionBytes,
                        deadlineMillis
                    )
                )
            },
            "opcamera-processing-roundtrip"
        )
        worker.isDaemon = true
        worker.start()
        try {
            val remaining = deadlineMillis - SystemClock.elapsedRealtime()
            if (remaining > 0) {
                worker.join(remaining)
            }
        } catch (error: InterruptedException) {
            Thread.currentThread().interrupt()
            cancelPendingBind()
            return Outcome.Failed("INTERRUPTED")
        }
        val outcome = result.get()
        if (outcome != null) {
            return outcome
        }
        cancelPendingBind()
        return Outcome.Failed("TIMEOUT")
    }

    override fun close() {
        if (!closed.compareAndSet(false, true)) {
            return
        }
        cancelPendingBind()
    }

    private fun execute(
        width: Int, height: Int, luma: ByteArray, lumaStride: Int,
        lumaBytes: Int, chromaWidth: Int, chromaBytes: Int, regionBytes: Int,
        deadlineMillis: Long
    ): Outcome {
        var input: SharedMemory? = null
        var output: SharedMemory? = null
        try {
            val factory = bind(deadlineMillis) ?: return Outcome.Failed(lastBindFailure)
            if (isStopped()) {
                return Outcome.Failed("CLIENT_STOPPED")
            }
            val session = try {
                factory.createSession()
            } catch (error: SecurityException) {
                return Outcome.Failed("PERMISSION_DENIED")
            } catch (error: RemoteException) {
                return Outcome.Failed("SERVICE_DIED")
            }
            try {
                if (isStopped()) {
                    return Outcome.Failed("CLIENT_STOPPED")
                }
                val planes = listOf(
                    PlaneSpec(0, lumaStride, lumaBytes),
                    PlaneSpec(lumaBytes, chromaWidth, chromaBytes),
                    PlaneSpec(lumaBytes + chromaBytes, chromaWidth, chromaBytes)
                )
                val spec = FrameSpec(width, height, FrameFormat.YUV420_PLANAR, planes)
                val request = ProcessingRequest(
                    FrameSetSpec(listOf(spec)),
                    spec,
                    ProcessingMetadata.EMPTY
                )
                input = try {
                    SharedMemory.create("opcamera-in", regionBytes)
                } catch (error: SecurityException) {
                    throw error
                } catch (error: Exception) {
                    Log.w(TAG, "input shared memory unavailable", error)
                    return Outcome.Failed("SHARED_MEMORY")
                }
                output = try {
                    SharedMemory.create("opcamera-out", regionBytes)
                } catch (error: SecurityException) {
                    throw error
                } catch (error: Exception) {
                    Log.w(TAG, "output shared memory unavailable", error)
                    return Outcome.Failed("SHARED_MEMORY")
                }
                val buffer = try {
                    input.mapReadWrite()
                } catch (error: SecurityException) {
                    throw error
                } catch (error: Exception) {
                    Log.w(TAG, "input shared memory mapping failed", error)
                    return Outcome.Failed("SHARED_MEMORY")
                }
                try {
                    buffer.position(0)
                    buffer.put(luma, 0, lumaBytes)
                    // Chroma planes stay zeroed.
                } finally {
                    SharedMemory.unmap(buffer)
                }
                if (isStopped()) {
                    return Outcome.Failed("CLIENT_STOPPED")
                }
                val status = session.beginRequest(request, input, output, Binder())
                if (status != ProcessingStatus.OK.code) {
                    return Outcome.Completed(status, ByteArray(0))
                }
                if (isStopped()) {
                    return Outcome.Failed("CLIENT_STOPPED")
                }
                val processed = try {
                    session.process()
                } catch (error: SecurityException) {
                    return Outcome.Failed("PERMISSION_DENIED")
                } catch (error: RemoteException) {
                    return Outcome.Failed("SERVICE_DIED")
                }
                if (processed != ProcessingStatus.OK.code) {
                    return Outcome.Completed(processed, ByteArray(0))
                }
                val outBuffer = try {
                    output.mapReadWrite()
                } catch (error: SecurityException) {
                    throw error
                } catch (error: Exception) {
                    Log.w(TAG, "output shared memory mapping failed", error)
                    return Outcome.Failed("SHARED_MEMORY")
                }
                val result = ByteArray(lumaBytes)
                try {
                    outBuffer.position(0)
                    outBuffer.get(result, 0, lumaBytes)
                } finally {
                    SharedMemory.unmap(outBuffer)
                }
                return Outcome.Completed(processed, result)
            } finally {
                try {
                    session.close()
                } catch (error: RemoteException) {
                    Log.w(TAG, "session close failed", error)
                } catch (error: RuntimeException) {
                    Log.w(TAG, "session close failed", error)
                } finally {
                    input?.let { closeQuietly(it) }
                    output?.let { closeQuietly(it) }
                }
            }
        } catch (error: SecurityException) {
            return Outcome.Failed("PERMISSION_DENIED")
        } catch (error: RemoteException) {
            return Outcome.Failed("SERVICE_DIED")
        } catch (error: RuntimeException) {
            Log.w(TAG, "round trip failed", error)
            return Outcome.Failed("ERROR")
        } finally {
            unbind()
        }
    }

    private fun bind(deadlineMillis: Long): IProcessingSessionFactory? {
        if (isStopped()) {
            lastBindFailure = "CLIENT_STOPPED"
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
                    if (remote == null) {
                        finishBindLocked("NULL_BINDING")
                    } else {
                        finishBindLocked(null, remote)
                    }
                }
            }

            override fun onServiceDisconnected(name: ComponentName) {
                synchronized(lock) {
                    finishBindLocked("SERVICE_DIED")
                }
            }

            override fun onBindingDied(name: ComponentName) {
                synchronized(lock) {
                    finishBindLocked("SERVICE_DIED")
                }
            }

            override fun onNullBinding(name: ComponentName) {
                synchronized(lock) {
                    finishBindLocked("NULL_BINDING")
                }
            }
        }
        synchronized(lock) {
            if (isStopped()) {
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
            if (failure != null) {
                finishBindLocked(failure)
            } else if (!accepted) {
                finishBindLocked("BIND_REJECTED")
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
                    finishBindLocked("TIMEOUT")
                }
                break
            }
            val signalled = try {
                latch.await(remaining, TimeUnit.MILLISECONDS)
            } catch (error: InterruptedException) {
                Thread.currentThread().interrupt()
                synchronized(lock) {
                    finishBindLocked("CLIENT_STOPPED")
                }
                true
            }
            if (signalled) {
                break
            }
        }
        var ready: IProcessingSessionFactory? = null
        synchronized(lock) {
            if (bindFailure == null && failure == null && !isStopped()) {
                ready = factory
                if (ready == null) {
                    lastBindFailure = "NULL_BINDING"
                }
            } else if (bindFailure == null) {
                lastBindFailure = "CLIENT_STOPPED"
            }
        }
        return ready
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
                connection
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

    private fun closeQuietly(memory: SharedMemory) {
        try {
            memory.close()
        } catch (error: RuntimeException) {
            Log.w(TAG, "shared memory close failed", error)
        }
    }

    private fun isStopped(): Boolean = closed.get() || cancelled.get()

    private fun cancelPendingBind() {
        cancelled.set(true)
        synchronized(lock) {
            if (!bindFinished) {
                finishBindLocked("CLIENT_STOPPED")
            }
        }
    }

    private companion object {
        const val TAG = "OpCameraClient"
        const val PACKAGE = "org.lineageos.opcamera.processor"
        const val ACTION = "$PACKAGE.action.BIND_SESSION"
        val COMPONENT = ComponentName(PACKAGE, "$PACKAGE.OpCameraProcessingService")
    }
}
