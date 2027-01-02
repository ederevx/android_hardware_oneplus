/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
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

package org.lineageos.opcamera.processor

import android.content.Context
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.os.Binder
import android.os.IBinder
import android.os.RemoteException
import android.os.SharedMemory
import java.nio.ByteBuffer
import org.lineageos.opcamera.processing.FrameFormat
import org.lineageos.opcamera.processing.FrameProcessor
import org.lineageos.opcamera.processing.FrameSetSpec
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.MetadataEntry
import org.lineageos.opcamera.processing.PlaneSpec
import org.lineageos.opcamera.processing.ProcessingLimits
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingRequest
import org.lineageos.opcamera.processing.ProcessingStatus

private const val PROXY_UID = 10100
private const val PROXY_PACKAGE = "com.android.cameraextensions"
private const val APERTURE_UID = 10201
private const val APERTURE_PACKAGE = "org.lineageos.aperture"
private const val PROCESSOR_PACKAGE = "org.lineageos.opcamera.processor"
private const val REGION_BYTES = 24

private class FakePackageManager(
    private val proxyInfo: ApplicationInfo = ApplicationInfo().apply {
        uid = PROXY_UID
        flags = ApplicationInfo.FLAG_SYSTEM
    },
    private val packages: Array<String>? = arrayOf(PROXY_PACKAGE),
    private val signatureResult: Int = PackageManager.SIGNATURE_MATCH,
    private val signerPackages: Map<String, String> = mapOf(
        PROXY_PACKAGE to "android",
        APERTURE_PACKAGE to PROCESSOR_PACKAGE
    )
) : PackageManager() {
    override fun getApplicationInfo(packageName: String, flags: Int): ApplicationInfo =
        proxyInfo

    override fun getPackagesForUid(uid: Int): Array<String>? =
        if (uid == proxyInfo.uid) packages else null

    override fun checkSignatures(packageName: String, otherPackageName: String): Int {
        if (signerPackages[packageName] != otherPackageName) {
            return PackageManager.SIGNATURE_NO_MATCH
        }
        return signatureResult
    }
}

private fun aperturePackageManager(): FakePackageManager =
    FakePackageManager(
        proxyInfo = ApplicationInfo().apply {
            uid = APERTURE_UID
            flags = ApplicationInfo.FLAG_SYSTEM
        },
        packages = arrayOf(APERTURE_PACKAGE)
    )

private class FakeToken(
    private val linkFailure: RemoteException? = null
) : IBinder {
    var linkCount: Int = 0
        private set
    var unlinkCount: Int = 0
        private set
    var recipient: IBinder.DeathRecipient? = null
        private set
    var unlinkFailure: RuntimeException? = null

    override fun linkToDeath(recipient: IBinder.DeathRecipient, flags: Int) {
        linkCount += 1
        linkFailure?.let { throw it }
        this.recipient = recipient
    }

    override fun unlinkToDeath(recipient: IBinder.DeathRecipient, flags: Int): Boolean {
        unlinkCount += 1
        unlinkFailure?.let { throw it }
        check(this.recipient === recipient) { "unexpected death recipient" }
        return true
    }

    fun fireDeath() {
        recipient?.binderDied()
    }
}

private fun validPlanes(): List<PlaneSpec> = listOf(
    PlaneSpec(0, 4, 16),
    PlaneSpec(16, 2, 4),
    PlaneSpec(20, 2, 4)
)

private fun validSpec(): FrameSpec =
    FrameSpec(4, 4, FrameFormat.YUV420_PLANAR, validPlanes())

private fun frameAt(base: Int): FrameSpec = FrameSpec(
    4,
    4,
    FrameFormat.YUV420_PLANAR,
    listOf(
        PlaneSpec(base, 4, 16),
        PlaneSpec(base + 16, 2, 4),
        PlaneSpec(base + 20, 2, 4)
    )
)

private fun threeFrameRequest(
    metadata: ProcessingMetadata = sampleMetadata()
): ProcessingRequest = ProcessingRequest(
    FrameSetSpec(listOf(
        frameAt(0),
        frameAt(REGION_BYTES),
        frameAt(2 * REGION_BYTES)
    )),
    validSpec(),
    metadata
)

private fun sampleMetadata(): ProcessingMetadata = ProcessingMetadata(listOf(
    MetadataEntry(
        ProcessingMetadata.KEY_STRENGTH,
        ProcessingMetadata.TYPE_FLOAT,
        0,
        2.5f,
        intArrayOf()
    ),
    MetadataEntry(
        ProcessingMetadata.KEY_FRAME_ROLES,
        ProcessingMetadata.TYPE_INT_ARRAY,
        0,
        0f,
        intArrayOf(
            ProcessingMetadata.ROLE_DARK,
            ProcessingMetadata.ROLE_LIGHT,
            ProcessingMetadata.ROLE_REFERENCE
        )
    ),
    MetadataEntry(
        ProcessingMetadata.KEY_FACE_RECTS,
        ProcessingMetadata.TYPE_INT_ARRAY,
        0,
        0f,
        intArrayOf(1, 2, 3, 4)
    )
))

private class OomMapMemory(size: Int) : SharedMemory(size) {
    override fun mapReadWrite(): ByteBuffer {
        throw OutOfMemoryError("map oom")
    }
}

private fun newSession(
    provider: FrameProcessorProvider,
    onClosed: () -> Unit = {}
): ProcessingSession = ProcessingSession(provider, onClosed)

private fun newAuthorizer(): ProxyCallerAuthorizer {
    val context = Context()
    context.packageManager = FakePackageManager()
    return ProxyCallerAuthorizer(context)
}

private fun resetBinder(callingUid: Int) {
    Binder.currentUid = callingUid
    Binder.identityCleared = false
    Binder.clearCount = 0
    Binder.restoreCount = 0
}

private fun newBinder(
    provider: FrameProcessorProvider,
    authorizer: ProxyCallerAuthorizer = newAuthorizer()
): ProcessingSessionBinder {
    return ProcessingSessionBinder(
        authorizer,
        ProcessingSessionRegistry(),
        provider
    )
}

private fun newFactory(
    provider: FrameProcessorProvider,
    authorizer: ProxyCallerAuthorizer = newAuthorizer()
): ProcessingSessionFactoryBinder {
    return ProcessingSessionFactoryBinder(
        authorizer,
        ProcessingSessionRegistry(),
        provider
    )
}

private fun fill(memory: SharedMemory, seed: Int) {
    for (index in 0 until memory.size) {
        memory.buffer.put(index, (seed + index).toByte())
    }
}

private fun checkPlanesCopied(input: SharedMemory, output: SharedMemory) {
    for (plane in validPlanes()) {
        for (offset in 0 until plane.length) {
            check(
                output.buffer.get(plane.offset + offset) ==
                    input.buffer.get(plane.offset + offset)
            )
        }
    }
}

private fun expectSecurityException(block: () -> Unit) {
    try {
        block()
    } catch (_: SecurityException) {
        return
    }
    error("expected SecurityException")
}

private fun testBeginNoBackendReturnsUnavailableAndClosesHandles() {
    resetBinder(PROXY_UID)
    var createCount = 0
    val binder = newBinder(FrameProcessorProvider {
        createCount += 1
        null
    })
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.BACKEND_UNAVAILABLE.code
    )
    check(createCount == 1)
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(token.linkCount == 0)
    check(binder.process() == ProcessingStatus.NOT_OPEN.code)
}

private fun testBeginProviderFailureClosesHandles() {
    resetBinder(PROXY_UID)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    val binder = newBinder(FrameProcessorProvider {
        throw IllegalStateException("provider failure")
    })
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.BACKEND_FAILURE.code
    )
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(token.linkCount == 0)
    check(input.mapCount == 0)
    check(output.mapCount == 0)
}

private fun testBeginRejectsInvalidAndOverLimitBeforeCreate() {
    resetBinder(PROXY_UID)
    var createCount = 0
    val binder = newBinder(FrameProcessorProvider {
        createCount += 1
        SyntheticFrameProcessor()
    })

    val invalidInput = SharedMemory(REGION_BYTES)
    val invalidOutput = SharedMemory(REGION_BYTES)
    val invalidSpec = FrameSpec(
        0,
        4,
        FrameFormat.YUV420_PLANAR,
        validPlanes()
    )
    check(
        binder.begin(invalidSpec, invalidInput, validSpec(), invalidOutput, FakeToken()) ==
            ProcessingStatus.INVALID_FRAME.code
    )
    check(createCount == 0)
    check(invalidInput.closeCount == 1)
    check(invalidOutput.closeCount == 1)

    val overLimitInput = SharedMemory(REGION_BYTES)
    val overLimitOutput = SharedMemory(REGION_BYTES)
    val overLimitSpec = FrameSpec(
        ProcessingLimits.MAX_DIMENSION + 1,
        4,
        FrameFormat.YUV420_PLANAR,
        validPlanes()
    )
    check(
        binder.begin(overLimitSpec, overLimitInput, validSpec(), overLimitOutput, FakeToken()) ==
            ProcessingStatus.LIMIT_EXCEEDED.code
    )
    check(createCount == 0)
    check(overLimitInput.closeCount == 1)
    check(overLimitOutput.closeCount == 1)

    val outInvalidInput = SharedMemory(REGION_BYTES)
    val outInvalidOutput = SharedMemory(REGION_BYTES)
    check(
        binder.begin(
            validSpec(),
            outInvalidInput,
            overLimitSpec,
            outInvalidOutput,
            FakeToken()
        ) == ProcessingStatus.LIMIT_EXCEEDED.code
    )
    check(createCount == 0)
    check(outInvalidInput.closeCount == 1)
    check(outInvalidOutput.closeCount == 1)
}

private fun testBeginMappingFailureClosesResources() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()

    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    val input = SharedMemory(REGION_BYTES).apply {
        mapFailure = IllegalStateException("input map")
    }
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.INVALID_FRAME.code
    )
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(SharedMemory.unmapCount == 0)
    check(token.linkCount == 0)

    SharedMemory.resetUnmapCount()
    val backend2 = SyntheticFrameProcessor()
    val binder2 = newBinder(FrameProcessorProvider { backend2 })
    val input2 = SharedMemory(REGION_BYTES)
    val output2 = SharedMemory(REGION_BYTES).apply {
        mapFailure = IllegalStateException("output map")
    }
    val token2 = FakeToken()
    check(
        binder2.begin(validSpec(), input2, validSpec(), output2, token2) ==
            ProcessingStatus.INVALID_FRAME.code
    )
    check(input2.closeCount == 1)
    check(output2.closeCount == 1)
    check(backend2.closeCount == 1)
    check(SharedMemory.unmapCount == 1)
    check(token2.linkCount == 0)
}

private fun testBeginTwiceReturnsAlreadyOpenAndClosesSecondHandles() {
    resetBinder(PROXY_UID)
    val backend = SyntheticFrameProcessor()
    var createCount = 0
    val binder = newBinder(FrameProcessorProvider {
        createCount += 1
        backend
    })
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.OK.code
    )
    check(createCount == 1)

    val secondInput = SharedMemory(REGION_BYTES)
    val secondOutput = SharedMemory(REGION_BYTES)
    val secondToken = FakeToken()
    check(
        binder.begin(validSpec(), secondInput, validSpec(), secondOutput, secondToken) ==
            ProcessingStatus.ALREADY_OPEN.code
    )
    check(createCount == 1)
    check(secondInput.closeCount == 1)
    check(secondOutput.closeCount == 1)
    check(secondToken.linkCount == 0)
    check(input.closeCount == 0)
    check(output.closeCount == 0)

    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
}

private fun testProcessCopiesInputPlanesToOutput() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    fill(input, 10)
    val token = FakeToken()
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.OK.code
    )
    check(binder.process() == ProcessingStatus.OK.code)
    check(backend.processCount == 1)
    checkPlanesCopied(input, output)
    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(SharedMemory.unmapCount == 2)
}

private fun testProcessWithoutBeginOrBeginAfterCloseReturnsNotOpen() {
    resetBinder(PROXY_UID)
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    check(binder.process() == ProcessingStatus.NOT_OPEN.code)

    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    check(
        binder.begin(validSpec(), input, validSpec(), output, FakeToken()) ==
            ProcessingStatus.OK.code
    )
    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(binder.process() == ProcessingStatus.NOT_OPEN.code)

    val input2 = SharedMemory(REGION_BYTES)
    val output2 = SharedMemory(REGION_BYTES)
    val token2 = FakeToken()
    check(
        binder.begin(validSpec(), input2, validSpec(), output2, token2) ==
            ProcessingStatus.NOT_OPEN.code
    )
    check(input2.closeCount == 1)
    check(output2.closeCount == 1)
    check(token2.linkCount == 0)
}

private fun testCloseReleasesBuffersAndBackendOnce() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.OK.code
    )
    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(token.unlinkCount == 1)
    check(SharedMemory.unmapCount == 2)

    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(token.unlinkCount == 1)
    check(SharedMemory.unmapCount == 2)
}

private fun testCloseReleasesWhenUnlinkThrowsNoSuchElement() {
    resetBinder(PROXY_UID)
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    token.unlinkFailure = NoSuchElementException("not linked")
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.OK.code
    )
    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(token.unlinkCount == 1)
}

private fun testCloseReleasesWhenUnlinkThrowsUnexpected() {
    resetBinder(PROXY_UID)
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    token.unlinkFailure = IllegalStateException("unlink failed")
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.OK.code
    )
    try {
        binder.close()
        error("expected unlink failure")
    } catch (_: IllegalStateException) {
    }
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(token.unlinkCount == 1)
}

private fun testClientDeathReleasesBuffersAndBackendOnce() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.OK.code
    )
    token.fireDeath()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(SharedMemory.unmapCount == 2)
    check(token.unlinkCount == 0)

    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(SharedMemory.unmapCount == 2)
}

private fun testCloseAndDeathEitherOrderNoDoubleRelease() {
    resetBinder(PROXY_UID)
    val backend1 = SyntheticFrameProcessor()
    val binder1 = newBinder(FrameProcessorProvider { backend1 })
    val input1 = SharedMemory(REGION_BYTES)
    val output1 = SharedMemory(REGION_BYTES)
    val token1 = FakeToken()
    check(
        binder1.begin(validSpec(), input1, validSpec(), output1, token1) ==
            ProcessingStatus.OK.code
    )
    binder1.close()
    token1.fireDeath()
    check(input1.closeCount == 1)
    check(output1.closeCount == 1)
    check(backend1.closeCount == 1)

    val backend2 = SyntheticFrameProcessor()
    val binder2 = newBinder(FrameProcessorProvider { backend2 })
    val input2 = SharedMemory(REGION_BYTES)
    val output2 = SharedMemory(REGION_BYTES)
    val token2 = FakeToken()
    check(
        binder2.begin(validSpec(), input2, validSpec(), output2, token2) ==
            ProcessingStatus.OK.code
    )
    token2.fireDeath()
    binder2.close()
    check(input2.closeCount == 1)
    check(output2.closeCount == 1)
    check(backend2.closeCount == 1)
}

private fun testBeginDeadTokenReleasesAllAndReturnsNotOpen() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken(RemoteException("dead"))
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.NOT_OPEN.code
    )
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(SharedMemory.unmapCount == 2)
    check(token.linkCount == 1)
    check(token.unlinkCount == 0)
    check(binder.process() == ProcessingStatus.NOT_OPEN.code)
}

private fun testProcessFailureReturnsBackendFailureAndKeepsSessionOpen() {
    resetBinder(PROXY_UID)
    val failingBackend = FailingFrameProcessor()
    val failingBinder = newBinder(FrameProcessorProvider { failingBackend })
    val failingInput = SharedMemory(REGION_BYTES)
    val failingOutput = SharedMemory(REGION_BYTES)
    check(
        failingBinder.begin(
            validSpec(),
            failingInput,
            validSpec(),
            failingOutput,
            FakeToken()
        ) == ProcessingStatus.OK.code
    )
    check(failingBinder.process() == ProcessingStatus.BACKEND_FAILURE.code)
    check(failingBinder.process() == ProcessingStatus.BACKEND_FAILURE.code)
    check(failingBackend.processCount == 2)
    failingBinder.close()
    check(failingInput.closeCount == 1)
    check(failingOutput.closeCount == 1)
    check(failingBackend.closeCount == 1)

    val throwingBackend = ThrowingFrameProcessor()
    val throwingBinder = newBinder(FrameProcessorProvider { throwingBackend })
    val throwingInput = SharedMemory(REGION_BYTES)
    val throwingOutput = SharedMemory(REGION_BYTES)
    check(
        throwingBinder.begin(
            validSpec(),
            throwingInput,
            validSpec(),
            throwingOutput,
            FakeToken()
        ) == ProcessingStatus.OK.code
    )
    check(throwingBinder.process() == ProcessingStatus.BACKEND_FAILURE.code)
    check(throwingBinder.process() == ProcessingStatus.BACKEND_FAILURE.code)
    check(throwingBackend.processCount == 2)
    check(throwingInput.closeCount == 0)
    check(throwingOutput.closeCount == 0)
    throwingBinder.close()
    check(throwingBackend.closeCount == 1)
    check(throwingInput.closeCount == 1)
    check(throwingOutput.closeCount == 1)
}

private fun testRegistryCloseAllReleasesOnce() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val authorizer = newAuthorizer()
    val registry = ProcessingSessionRegistry()
    val backend = SyntheticFrameProcessor()
    val binder = ProcessingSessionBinder(
        authorizer,
        registry,
        FrameProcessorProvider { backend }
    )
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.OK.code
    )
    registry.closeAll()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(token.unlinkCount == 1)
    check(SharedMemory.unmapCount == 2)
    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
}

private fun testFactorySessionsAreIndependent() {
    resetBinder(PROXY_UID)
    val firstBackend = SyntheticFrameProcessor()
    val secondBackend = SyntheticFrameProcessor()
    val backends = ArrayDeque(
        listOf<FrameProcessor>(firstBackend, secondBackend)
    )
    val factory = newFactory(FrameProcessorProvider { backends.removeFirst() })
    val first = factory.createSession()
    val second = factory.createSession()
    check(first !== second)

    val firstInput = SharedMemory(REGION_BYTES)
    val firstOutput = SharedMemory(REGION_BYTES)
    val firstToken = FakeToken()
    check(
        first.begin(validSpec(), firstInput, validSpec(), firstOutput, firstToken) ==
            ProcessingStatus.OK.code
    )
    val secondInput = SharedMemory(REGION_BYTES)
    val secondOutput = SharedMemory(REGION_BYTES)
    val secondToken = FakeToken()
    check(
        second.begin(validSpec(), secondInput, validSpec(), secondOutput, secondToken) ==
            ProcessingStatus.OK.code
    )

    first.close()
    check(firstInput.closeCount == 1)
    check(firstOutput.closeCount == 1)
    check(firstBackend.closeCount == 1)
    check(secondInput.closeCount == 0)
    check(secondOutput.closeCount == 0)
    check(secondBackend.closeCount == 0)
    check(first.process() == ProcessingStatus.NOT_OPEN.code)
    check(second.process() == ProcessingStatus.OK.code)

    second.close()
    check(secondInput.closeCount == 1)
    check(secondOutput.closeCount == 1)
    check(secondBackend.closeCount == 1)
}

private fun testServiceReturnsFactoryAndGatesAction() {
    resetBinder(APERTURE_UID)
    val service = OpCameraProcessingService()
    service.applicationContext.packageManager = aperturePackageManager()

    check(
        service.onBind(Intent("androidx.camera.extensions.action.VENDOR_ACTION")) == null
    )
    val firstBind = service.onBind(
        Intent("org.lineageos.opcamera.processor.action.BIND_SESSION")
    )
    val secondBind = service.onBind(
        Intent("org.lineageos.opcamera.processor.action.BIND_SESSION")
    )
    check(firstBind is IProcessingSessionFactory)
    check(firstBind === secondBind)
    val factory = firstBind as IProcessingSessionFactory
    val firstSession = factory.createSession()
    val secondSession = factory.createSession()
    check(firstSession !== secondSession)
    val firstInput = SharedMemory(REGION_BYTES)
    val firstOutput = SharedMemory(REGION_BYTES)
    val firstToken = FakeToken()
    check(
        firstSession.begin(
            validSpec(),
            firstInput,
            validSpec(),
            firstOutput,
            firstToken
        ) == ProcessingStatus.BACKEND_UNAVAILABLE.code
    )
    val secondInput = SharedMemory(3 * REGION_BYTES)
    val secondOutput = SharedMemory(REGION_BYTES)
    val secondToken = FakeToken()
    check(
        secondSession.beginRequest(
            threeFrameRequest(),
            secondInput,
            secondOutput,
            secondToken
        ) == ProcessingStatus.BACKEND_UNAVAILABLE.code
    )
    check(firstInput.closeCount == 1)
    check(firstOutput.closeCount == 1)
    check(secondInput.closeCount == 1)
    check(secondOutput.closeCount == 1)
    check(firstInput.mapCount == 0)
    check(firstOutput.mapCount == 0)
    check(secondInput.mapCount == 0)
    check(secondOutput.mapCount == 0)
    check(firstToken.linkCount == 0)
    check(secondToken.linkCount == 0)
    check(secondSession.process() == ProcessingStatus.NOT_OPEN.code)

    firstSession.close()
    secondSession.close()
    check(firstInput.closeCount == 1)
    check(firstOutput.closeCount == 1)
    check(secondInput.closeCount == 1)
    check(secondOutput.closeCount == 1)
    service.onUnbind(null)
}

private fun testServiceUnbindDoesNotCloseFactorySessions() {
    resetBinder(APERTURE_UID)
    val service = OpCameraProcessingService()
    service.applicationContext.packageManager = aperturePackageManager()
    val bindIntent = Intent("org.lineageos.opcamera.processor.action.BIND_SESSION")
    val factory = service.onBind(bindIntent) as IProcessingSessionFactory
    val firstSession = factory.createSession()
    val secondSession = factory.createSession()
    check(firstSession !== secondSession)

    service.onUnbind(null)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    check(
        secondSession.begin(validSpec(), input, validSpec(), output, FakeToken()) ==
            ProcessingStatus.BACKEND_UNAVAILABLE.code
    )
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    firstSession.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    secondSession.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
}

private fun testServiceDeniesProxyIdentity() {
    resetBinder(PROXY_UID)
    val service = OpCameraProcessingService()
    service.applicationContext.packageManager = FakePackageManager()
    val factory = service.onBind(
        Intent("org.lineageos.opcamera.processor.action.BIND_SESSION")
    ) as IProcessingSessionFactory
    expectSecurityException { factory.createSession() }
    expectSecurityException { factory.getHdrCapabilities() }
}

private fun testServiceAllowsProcessorSignedApertureCapabilities() {
    resetBinder(APERTURE_UID)
    val service = OpCameraProcessingService()
    service.applicationContext.packageManager = aperturePackageManager()
    val factory = service.onBind(
        Intent("org.lineageos.opcamera.processor.action.BIND_SESSION")
    ) as IProcessingSessionFactory
    factory.getHdrCapabilities()
    check(!Binder.identityCleared)
    check(Binder.clearCount == 1)
    check(Binder.restoreCount == 1)
}

private fun testUnauthorizedBeginProcessCloseThrowSecurityException() {
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    resetBinder(PROXY_UID)
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.OK.code
    )

    resetBinder(10001)
    expectSecurityException { binder.process() }
    expectSecurityException { binder.close() }
    check(input.closeCount == 0)
    check(output.closeCount == 0)
    check(backend.closeCount == 0)

    val secondBackend = SyntheticFrameProcessor()
    val secondBinder = newBinder(FrameProcessorProvider { secondBackend })
    val secondInput = SharedMemory(REGION_BYTES)
    val secondOutput = SharedMemory(REGION_BYTES)
    val secondToken = FakeToken()
    expectSecurityException {
        secondBinder.begin(
            validSpec(),
            secondInput,
            validSpec(),
            secondOutput,
            secondToken
        )
    }
    check(secondInput.closeCount == 1)
    check(secondOutput.closeCount == 1)
    check(secondToken.linkCount == 0)

    resetBinder(PROXY_UID)
    check(binder.process() == ProcessingStatus.OK.code)
    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    secondBinder.close()
}

private fun testBeginRequestDeliversMetadataAndFrames() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val backend = SyntheticFrameProcessor()
    val session = newSession(FrameProcessorProvider { backend })
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    val metadata = sampleMetadata()
    fill(input, 10)
    check(
        session.beginRequest(threeFrameRequest(metadata), input, output, token) ==
            ProcessingStatus.OK
    )
    check(session.process() == ProcessingStatus.OK)
    check(backend.processCount == 1)
    check(backend.lastMetadata === metadata)
    check(backend.lastMetadata?.entries?.size == 3)
    check(backend.lastInputCount == 3)
    check(
        backend.lastInputPlaneLengths ==
            listOf(
                listOf(16, 4, 4),
                listOf(16, 4, 4),
                listOf(16, 4, 4)
            )
    )
    check(backend.lastOutputPlaneLengths == listOf(16, 4, 4))
    check(backend.lastInputSpecs[1].planes[0].offset == REGION_BYTES)
    check(backend.lastInputSpecs[2].planes[0].offset == 2 * REGION_BYTES)
    check(backend.lastOutputSpec?.width == 4)
    checkPlanesCopied(input, output)
    check(input.mapCount == 1)
    check(output.mapCount == 1)
    session.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(token.unlinkCount == 1)
    check(SharedMemory.unmapCount == 2)
}

private fun testOldBeginDeliversSingleFrameAndEmptyMetadata() {
    resetBinder(PROXY_UID)
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    val input = SharedMemory(REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    fill(input, 20)
    val token = FakeToken()
    check(
        binder.begin(validSpec(), input, validSpec(), output, token) ==
            ProcessingStatus.OK.code
    )
    check(binder.process() == ProcessingStatus.OK.code)
    check(backend.lastInputCount == 1)
    check(backend.lastMetadata === ProcessingMetadata.EMPTY)
    check(backend.lastInputPlaneLengths == listOf(listOf(16, 4, 4)))
    check(backend.lastOutputPlaneLengths == listOf(16, 4, 4))
    checkPlanesCopied(input, output)
    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
}

private fun testBeginRequestInvalidLeavesClosedAndNeverCreatesBackend() {
    resetBinder(PROXY_UID)
    var createCount = 0
    val session = newSession(FrameProcessorProvider {
        createCount += 1
        SyntheticFrameProcessor()
    })
    val emptyRequest = ProcessingRequest(
        FrameSetSpec(emptyList()),
        validSpec(),
        ProcessingMetadata.EMPTY
    )
    val emptyInput = SharedMemory(REGION_BYTES)
    val emptyOutput = SharedMemory(REGION_BYTES)
    val emptyToken = FakeToken()
    check(
        session.beginRequest(emptyRequest, emptyInput, emptyOutput, emptyToken) ==
            ProcessingStatus.INVALID_FRAME
    )
    check(createCount == 0)
    check(emptyInput.closeCount == 1)
    check(emptyOutput.closeCount == 1)
    check(emptyToken.linkCount == 0)
    check(session.process() == ProcessingStatus.NOT_OPEN)

    val overMetadata = ProcessingMetadata(
        (0 until ProcessingLimits.MAX_METADATA_ENTRIES + 1).map {
            MetadataEntry(
                ProcessingMetadata.KEY_STRENGTH,
                ProcessingMetadata.TYPE_FLOAT,
                0,
                0f,
                intArrayOf()
            )
        }
    )
    val overInput = SharedMemory(3 * REGION_BYTES)
    val overOutput = SharedMemory(REGION_BYTES)
    val overToken = FakeToken()
    check(
        session.beginRequest(
            threeFrameRequest(overMetadata),
            overInput,
            overOutput,
            overToken
        ) == ProcessingStatus.LIMIT_EXCEEDED
    )
    check(createCount == 0)
    check(overInput.closeCount == 1)
    check(overOutput.closeCount == 1)
    check(overToken.linkCount == 0)
    check(session.process() == ProcessingStatus.NOT_OPEN)
}

private fun testBeginRequestMappingFailureReleasesOnce() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val backend = SyntheticFrameProcessor()
    val session = newSession(FrameProcessorProvider { backend })
    val input = SharedMemory(3 * REGION_BYTES).apply {
        mapFailure = IllegalStateException("input map")
    }
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        session.beginRequest(threeFrameRequest(), input, output, token) ==
            ProcessingStatus.INVALID_FRAME
    )
    check(input.mapCount == 1)
    check(input.closeCount == 1)
    check(output.mapCount == 0)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(backend.processCount == 0)
    check(token.linkCount == 0)
    check(SharedMemory.unmapCount == 0)
    check(session.process() == ProcessingStatus.NOT_OPEN)
}

private fun testBeginRequestMappingOomReleasesOnce() {
    resetBinder(PROXY_UID)
    val backend = SyntheticFrameProcessor()
    val session = newSession(FrameProcessorProvider { backend })
    val input = OomMapMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        session.beginRequest(threeFrameRequest(), input, output, token) ==
            ProcessingStatus.INVALID_FRAME
    )
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(backend.processCount == 0)
    check(token.linkCount == 0)
    check(session.process() == ProcessingStatus.NOT_OPEN)
}

private fun testBeginRequestReleaseOnCloseAndDeathOnce() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val backend = SyntheticFrameProcessor()
    val session = newSession(FrameProcessorProvider { backend })
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        session.beginRequest(threeFrameRequest(), input, output, token) ==
            ProcessingStatus.OK
    )
    session.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(token.unlinkCount == 1)
    check(SharedMemory.unmapCount == 2)
    check(session.process() == ProcessingStatus.NOT_OPEN)
    session.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(SharedMemory.unmapCount == 2)

    SharedMemory.resetUnmapCount()
    val dyingBackend = SyntheticFrameProcessor()
    val dyingSession = newSession(FrameProcessorProvider { dyingBackend })
    val dyingInput = SharedMemory(3 * REGION_BYTES)
    val dyingOutput = SharedMemory(REGION_BYTES)
    val dyingToken = FakeToken()
    check(
        dyingSession.beginRequest(
            threeFrameRequest(),
            dyingInput,
            dyingOutput,
            dyingToken
        ) == ProcessingStatus.OK
    )
    dyingToken.fireDeath()
    check(dyingInput.closeCount == 1)
    check(dyingOutput.closeCount == 1)
    check(dyingBackend.closeCount == 1)
    check(SharedMemory.unmapCount == 2)
    check(dyingSession.process() == ProcessingStatus.NOT_OPEN)
    dyingSession.close()
    check(dyingInput.closeCount == 1)
    check(dyingOutput.closeCount == 1)
    check(dyingBackend.closeCount == 1)
    check(SharedMemory.unmapCount == 2)
}

private fun testBeginRequestBackendExceptionKeepsSessionOpen() {
    resetBinder(PROXY_UID)
    val backend = ThrowingFrameProcessor()
    val session = newSession(FrameProcessorProvider { backend })
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        session.beginRequest(threeFrameRequest(), input, output, token) ==
            ProcessingStatus.OK
    )
    check(session.process() == ProcessingStatus.BACKEND_FAILURE)
    check(session.process() == ProcessingStatus.BACKEND_FAILURE)
    check(backend.processCount == 2)
    check(input.closeCount == 0)
    check(output.closeCount == 0)
    session.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
}

private fun testBeginRequestAlreadyOpenForBothBeginForms() {
    resetBinder(PROXY_UID)
    val backend = SyntheticFrameProcessor()
    val session = newSession(FrameProcessorProvider { backend })
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        session.beginRequest(threeFrameRequest(), input, output, token) ==
            ProcessingStatus.OK
    )
    val oldInput = SharedMemory(REGION_BYTES)
    val oldOutput = SharedMemory(REGION_BYTES)
    val oldToken = FakeToken()
    check(
        session.begin(validSpec(), oldInput, validSpec(), oldOutput, oldToken) ==
            ProcessingStatus.ALREADY_OPEN
    )
    check(oldInput.closeCount == 1)
    check(oldOutput.closeCount == 1)
    check(oldToken.linkCount == 0)
    val secondInput = SharedMemory(3 * REGION_BYTES)
    val secondOutput = SharedMemory(REGION_BYTES)
    val secondToken = FakeToken()
    check(
        session.beginRequest(
            threeFrameRequest(),
            secondInput,
            secondOutput,
            secondToken
        ) == ProcessingStatus.ALREADY_OPEN
    )
    check(secondInput.closeCount == 1)
    check(secondOutput.closeCount == 1)
    check(secondToken.linkCount == 0)
    session.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)

    val secondBackend = SyntheticFrameProcessor()
    val secondSession = newSession(FrameProcessorProvider { secondBackend })
    val firstInput = SharedMemory(REGION_BYTES)
    val firstOutput = SharedMemory(REGION_BYTES)
    val firstToken = FakeToken()
    check(
        secondSession.begin(
            validSpec(),
            firstInput,
            validSpec(),
            firstOutput,
            firstToken
        ) == ProcessingStatus.OK
    )
    val requestInput = SharedMemory(3 * REGION_BYTES)
    val requestOutput = SharedMemory(REGION_BYTES)
    val requestToken = FakeToken()
    check(
        secondSession.beginRequest(
            threeFrameRequest(),
            requestInput,
            requestOutput,
            requestToken
        ) == ProcessingStatus.ALREADY_OPEN
    )
    check(requestInput.closeCount == 1)
    check(requestOutput.closeCount == 1)
    check(requestToken.linkCount == 0)
    secondSession.close()
    check(firstInput.closeCount == 1)
    check(firstOutput.closeCount == 1)
    check(secondBackend.closeCount == 1)
}

private fun testBeginRequestNullProviderReturnsUnavailable() {
    resetBinder(PROXY_UID)
    var createCount = 0
    val session = newSession(FrameProcessorProvider {
        createCount += 1
        null
    })
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        session.beginRequest(threeFrameRequest(), input, output, token) ==
            ProcessingStatus.BACKEND_UNAVAILABLE
    )
    check(createCount == 1)
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(input.mapCount == 0)
    check(output.mapCount == 0)
    check(token.linkCount == 0)
    check(session.process() == ProcessingStatus.NOT_OPEN)
}

private fun testAuthorizedBeginRequestThroughBinder() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider { backend })
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    val metadata = sampleMetadata()
    fill(input, 15)
    check(
        binder.beginRequest(threeFrameRequest(metadata), input, output, token) ==
            ProcessingStatus.OK.code
    )
    check(binder.process() == ProcessingStatus.OK.code)
    check(backend.processCount == 1)
    check(backend.lastMetadata?.entries?.size == 3)
    check(backend.lastInputCount == 3)
    check(backend.lastInputPlaneLengths == listOf(
        listOf(16, 4, 4),
        listOf(16, 4, 4),
        listOf(16, 4, 4)
    ))
    check(backend.lastOutputPlaneLengths == listOf(16, 4, 4))
    checkPlanesCopied(input, output)
    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(token.unlinkCount == 1)
    check(SharedMemory.unmapCount == 2)
}

private fun testUnauthorizedBeginRequestThroughBinderDeniedWithoutStateChange() {
    var createCount = 0
    val backend = SyntheticFrameProcessor()
    val binder = newBinder(FrameProcessorProvider {
        createCount += 1
        backend
    })
    resetBinder(10001)
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    expectSecurityException {
        binder.beginRequest(threeFrameRequest(), input, output, token)
    }
    check(createCount == 0)
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(token.linkCount == 0)
    resetBinder(PROXY_UID)
    check(binder.process() == ProcessingStatus.NOT_OPEN.code)
    check(createCount == 0)
    val allowedInput = SharedMemory(3 * REGION_BYTES)
    val allowedOutput = SharedMemory(REGION_BYTES)
    val allowedToken = FakeToken()
    check(
        binder.beginRequest(
            threeFrameRequest(),
            allowedInput,
            allowedOutput,
            allowedToken
        ) == ProcessingStatus.OK.code
    )
    check(createCount == 1)
    binder.close()
    check(allowedInput.closeCount == 1)
    check(allowedOutput.closeCount == 1)
    check(backend.closeCount == 1)
}

private fun testRegistryCloseAllReleasesBeginRequestSessionOnce() {
    resetBinder(PROXY_UID)
    SharedMemory.resetUnmapCount()
    val authorizer = newAuthorizer()
    val registry = ProcessingSessionRegistry()
    val backend = SyntheticFrameProcessor()
    val binder = ProcessingSessionBinder(
        authorizer,
        registry,
        FrameProcessorProvider { backend }
    )
    val input = SharedMemory(3 * REGION_BYTES)
    val output = SharedMemory(REGION_BYTES)
    val token = FakeToken()
    check(
        binder.beginRequest(threeFrameRequest(), input, output, token) ==
            ProcessingStatus.OK.code
    )
    registry.closeAll()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(token.unlinkCount == 1)
    check(SharedMemory.unmapCount == 2)
    binder.close()
    check(input.closeCount == 1)
    check(output.closeCount == 1)
    check(backend.closeCount == 1)
    check(SharedMemory.unmapCount == 2)
}

private fun runCase(name: String, block: () -> Unit): Boolean {
    return try {
        block()
        println("PASS $name")
        true
    } catch (error: Throwable) {
        println("FAIL $name: ${error.javaClass.name}: ${error.message}")
        false
    }
}

fun main() {
    val cases = listOf(
        "beginNoBackendReturnsUnavailableAndClosesHandles" to
            ::testBeginNoBackendReturnsUnavailableAndClosesHandles,
        "beginProviderFailureClosesHandles" to
            ::testBeginProviderFailureClosesHandles,
        "beginRejectsInvalidAndOverLimitBeforeCreate" to
            ::testBeginRejectsInvalidAndOverLimitBeforeCreate,
        "beginMappingFailureClosesResources" to
            ::testBeginMappingFailureClosesResources,
        "beginTwiceReturnsAlreadyOpenAndClosesSecondHandles" to
            ::testBeginTwiceReturnsAlreadyOpenAndClosesSecondHandles,
        "processCopiesInputPlanesToOutput" to
            ::testProcessCopiesInputPlanesToOutput,
        "processWithoutBeginOrBeginAfterCloseReturnsNotOpen" to
            ::testProcessWithoutBeginOrBeginAfterCloseReturnsNotOpen,
        "closeReleasesBuffersAndBackendOnce" to
            ::testCloseReleasesBuffersAndBackendOnce,
        "closeReleasesWhenUnlinkThrowsNoSuchElement" to
            ::testCloseReleasesWhenUnlinkThrowsNoSuchElement,
        "closeReleasesWhenUnlinkThrowsUnexpected" to
            ::testCloseReleasesWhenUnlinkThrowsUnexpected,
        "clientDeathReleasesBuffersAndBackendOnce" to
            ::testClientDeathReleasesBuffersAndBackendOnce,
        "closeAndDeathEitherOrderNoDoubleRelease" to
            ::testCloseAndDeathEitherOrderNoDoubleRelease,
        "beginDeadTokenReleasesAllAndReturnsNotOpen" to
            ::testBeginDeadTokenReleasesAllAndReturnsNotOpen,
        "processFailureReturnsBackendFailureAndKeepsSessionOpen" to
            ::testProcessFailureReturnsBackendFailureAndKeepsSessionOpen,
        "registryCloseAllReleasesOnce" to
            ::testRegistryCloseAllReleasesOnce,
        "factorySessionsAreIndependent" to ::testFactorySessionsAreIndependent,
        "serviceReturnsFactoryAndGatesAction" to
            ::testServiceReturnsFactoryAndGatesAction,
        "serviceDeniesProxyIdentity" to ::testServiceDeniesProxyIdentity,
        "serviceAllowsProcessorSignedApertureCapabilities" to
            ::testServiceAllowsProcessorSignedApertureCapabilities,
        "serviceUnbindDoesNotCloseFactorySessions" to
            ::testServiceUnbindDoesNotCloseFactorySessions,
        "unauthorizedBeginProcessCloseThrowSecurityException" to
            ::testUnauthorizedBeginProcessCloseThrowSecurityException,
        "beginRequestDeliversMetadataAndFrames" to
            ::testBeginRequestDeliversMetadataAndFrames,
        "oldBeginDeliversSingleFrameAndEmptyMetadata" to
            ::testOldBeginDeliversSingleFrameAndEmptyMetadata,
        "beginRequestInvalidLeavesClosedAndNeverCreatesBackend" to
            ::testBeginRequestInvalidLeavesClosedAndNeverCreatesBackend,
        "beginRequestMappingFailureReleasesOnce" to
            ::testBeginRequestMappingFailureReleasesOnce,
        "beginRequestMappingOomReleasesOnce" to
            ::testBeginRequestMappingOomReleasesOnce,
        "beginRequestReleaseOnCloseAndDeathOnce" to
            ::testBeginRequestReleaseOnCloseAndDeathOnce,
        "beginRequestBackendExceptionKeepsSessionOpen" to
            ::testBeginRequestBackendExceptionKeepsSessionOpen,
        "beginRequestAlreadyOpenForBothBeginForms" to
            ::testBeginRequestAlreadyOpenForBothBeginForms,
        "beginRequestNullProviderReturnsUnavailable" to
            ::testBeginRequestNullProviderReturnsUnavailable,
        "authorizedBeginRequestThroughBinder" to
            ::testAuthorizedBeginRequestThroughBinder,
        "unauthorizedBeginRequestThroughBinderDeniedWithoutStateChange" to
            ::testUnauthorizedBeginRequestThroughBinderDeniedWithoutStateChange,
        "registryCloseAllReleasesBeginRequestSessionOnce" to
            ::testRegistryCloseAllReleasesBeginRequestSessionOnce
    )
    var passed = 0
    var failed = 0
    for ((name, block) in cases) {
        if (runCase(name, block)) {
            passed += 1
        } else {
            failed += 1
        }
    }
    if (failed != 0) {
        println("$failed failed")
        kotlin.system.exitProcess(1)
    }
    println("$passed passed")
}
