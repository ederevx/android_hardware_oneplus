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

package org.lineageos.opcamera.processor

import android.content.Context
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.os.Binder
import android.os.Process

private const val PROXY_UID = 10100
private const val PROXY_PACKAGE = "com.android.cameraextensions"
private const val APERTURE_UID = 10201
private const val APERTURE_PACKAGE = "org.lineageos.aperture"
private const val PROCESSOR_PACKAGE = "org.lineageos.opcamera.processor"
private const val ACTION_BIND = "org.lineageos.opcamera.processor.action.BIND"
private const val ACTION_VENDOR = "androidx.camera.extensions.action.VENDOR_ACTION"
private val DEFAULT_SIGNER_PACKAGES = mapOf(
    PROXY_PACKAGE to "android",
    APERTURE_PACKAGE to PROCESSOR_PACKAGE
)

private fun systemInfo(uid: Int, system: Boolean = true): ApplicationInfo =
    ApplicationInfo().apply {
        this.uid = uid
        flags = if (system) ApplicationInfo.FLAG_SYSTEM else 0
    }

private class FakePackageManager(
    private val packageInfos: Map<String, ApplicationInfo> = mapOf(
        PROXY_PACKAGE to systemInfo(PROXY_UID)
    ),
    private val packagesByUid: Map<Int, Array<String>?> = mapOf(
        PROXY_UID to arrayOf(PROXY_PACKAGE)
    ),
    private val signatureResult: Int = PackageManager.SIGNATURE_MATCH,
    private val lookupFailure: Throwable? = null,
    private val signerPackages: Map<String, String> = DEFAULT_SIGNER_PACKAGES,
    private val signatureFailure: Throwable? = null
) : PackageManager() {
    constructor(
        packages: Array<String>?,
        signatureResult: Int = PackageManager.SIGNATURE_MATCH,
        lookupFailure: Throwable? = null,
        signerPackages: Map<String, String> = DEFAULT_SIGNER_PACKAGES
    ) : this(
        packageInfos = mapOf(PROXY_PACKAGE to systemInfo(PROXY_UID)),
        packagesByUid = mapOf(PROXY_UID to packages),
        signatureResult = signatureResult,
        lookupFailure = lookupFailure,
        signerPackages = signerPackages
    )

    override fun getApplicationInfo(packageName: String, flags: Int): ApplicationInfo {
        lookupFailure?.let { throw it }
        return packageInfos[packageName] ?: throw PackageManager.NameNotFoundException()
    }

    override fun getPackagesForUid(uid: Int): Array<String>? = packagesByUid[uid]

    override fun checkSignatures(packageName: String, otherPackageName: String): Int {
        signatureFailure?.let { throw it }
        if (signerPackages[packageName] != otherPackageName) {
            return PackageManager.SIGNATURE_NO_MATCH
        }
        return signatureResult
    }
}

private fun resetBinder(callingUid: Int) {
    Binder.currentUid = callingUid
    Binder.identityCleared = false
    Binder.clearCount = 0
    Binder.restoreCount = 0
}

private fun resetProcess() {
    Process.bitness64 = true
    Process.bitnessQueries = 0
}

private fun newService(pm: FakePackageManager): OpCameraProcessorService {
    val app = OpCameraProcessorApplication()
    app.packageManager = pm
    val service = OpCameraProcessorService()
    service.application = app
    return service
}

private fun newAuthorizer(
    pm: FakePackageManager = FakePackageManager()
): ProxyCallerAuthorizer {
    val context = Context()
    context.packageManager = pm
    return ProxyCallerAuthorizer(context)
}

private fun bindService(service: OpCameraProcessorService): IOpCameraProcessor {
    val binder = service.onBind(Intent(ACTION_BIND))
    check(binder != null) { "BIND action returned null binder" }
    return binder as IOpCameraProcessor
}

private fun expectDenied(block: () -> Unit) {
    try {
        block()
    } catch (_: SecurityException) {
        return
    }
    error("operation was not denied")
}

private fun waitForLoaderStatus(loader: NativeLoader) {
    val deadline = System.nanoTime() + 5_000_000_000L
    while (loader.status == IOpCameraProcessor.STATUS_PENDING &&
        System.nanoTime() < deadline
    ) {
        Thread.sleep(10)
    }
    check(loader.status != IOpCameraProcessor.STATUS_PENDING) {
        "loader did not settle"
    }
}

private fun testPolicyAllowsExactProxy() {
    check(
        ProxyCallerPolicy.allows(
            callingUid = PROXY_UID,
            expectedUid = PROXY_UID,
            packages = arrayOf(PROXY_PACKAGE),
            systemApplication = true,
            signatureMatches = true
        )
    )
}

private fun testPolicyAllowsAperture() {
    check(
        ProxyCallerPolicy.allows(
            callingUid = APERTURE_UID,
            expectedUid = APERTURE_UID,
            packages = arrayOf(APERTURE_PACKAGE),
            systemApplication = true,
            signatureMatches = true
        )
    )
}

private fun testPolicyRejectsOtherCallers() {
    val denied = listOf(
        Triple(10001, PROXY_UID, arrayOf(PROXY_PACKAGE)),
        Triple(10002, PROXY_UID, arrayOf(PROXY_PACKAGE)),
        Triple(2000, PROXY_UID, arrayOf(PROXY_PACKAGE)),
        Triple(1000, PROXY_UID, arrayOf(PROXY_PACKAGE)),
        Triple(PROXY_UID + 1, PROXY_UID, arrayOf(PROXY_PACKAGE)),
        Triple(PROXY_UID, PROXY_UID, arrayOf("org.lineageos.other")),
        Triple(PROXY_UID, PROXY_UID, arrayOf(PROXY_PACKAGE, APERTURE_PACKAGE)),
        Triple(PROXY_UID, PROXY_UID, emptyArray()),
        Triple(-1, PROXY_UID, arrayOf(PROXY_PACKAGE))
    )
    for ((callingUid, expectedUid, packages) in denied) {
        check(
            !ProxyCallerPolicy.allows(
                callingUid = callingUid,
                expectedUid = expectedUid,
                packages = packages,
                systemApplication = true,
                signatureMatches = true
            )
        ) { "unexpected allow for $callingUid/$expectedUid/${packages?.toList()}" }
    }
    check(
        !ProxyCallerPolicy.allows(
            callingUid = PROXY_UID,
            expectedUid = PROXY_UID,
            packages = null,
            systemApplication = true,
            signatureMatches = true
        )
    )
    check(
        !ProxyCallerPolicy.allows(
            callingUid = PROXY_UID,
            expectedUid = PROXY_UID,
            packages = arrayOf(PROXY_PACKAGE),
            systemApplication = false,
            signatureMatches = true
        )
    )
    check(
        !ProxyCallerPolicy.allows(
            callingUid = PROXY_UID,
            expectedUid = PROXY_UID,
            packages = arrayOf(PROXY_PACKAGE),
            systemApplication = true,
            signatureMatches = false
        )
    )
}

private fun testAuthorizerAllowsProxyAndRestoresIdentity() {
    resetBinder(PROXY_UID)
    val service = newService(FakePackageManager())
    val binder = bindService(service)
    check(binder.getApiVersion() == IOpCameraProcessor.API_VERSION)
    check(Binder.clearCount == 1)
    check(Binder.restoreCount == 1)
    check(!Binder.identityCleared)
}

private fun testAuthorizerAllowsApertureAndRestoresIdentity() {
    val pm = FakePackageManager(
        packageInfos = mapOf(APERTURE_PACKAGE to systemInfo(APERTURE_UID)),
        packagesByUid = mapOf(APERTURE_UID to arrayOf(APERTURE_PACKAGE))
    )
    resetBinder(APERTURE_UID)
    val binder = bindService(newService(pm))
    check(binder.getApiVersion() == IOpCameraProcessor.API_VERSION)
    check(Binder.clearCount == 1)
    check(Binder.restoreCount == 1)
    check(!Binder.identityCleared)
}

private fun testAuthorizerRejectsApertureWithWrongSigner() {
    for (signer in listOf("android", "other")) {
        val pm = FakePackageManager(
            packageInfos = mapOf(APERTURE_PACKAGE to systemInfo(APERTURE_UID)),
            packagesByUid = mapOf(APERTURE_UID to arrayOf(APERTURE_PACKAGE)),
            signerPackages = mapOf(APERTURE_PACKAGE to signer)
        )
        resetBinder(APERTURE_UID)
        expectDenied { bindService(newService(pm)).getApiVersion() }
        check(Binder.clearCount == 1)
        check(Binder.restoreCount == 1)
        check(!Binder.identityCleared)
    }
}

private fun testAuthorizerRejectsNonSystemAperture() {
    val pm = FakePackageManager(
        packageInfos = mapOf(APERTURE_PACKAGE to systemInfo(APERTURE_UID, system = false)),
        packagesByUid = mapOf(APERTURE_UID to arrayOf(APERTURE_PACKAGE))
    )
    resetBinder(APERTURE_UID)
    expectDenied { bindService(newService(pm)).getApiVersion() }
    check(Binder.restoreCount == 1)
}

private fun testAuthorizerRejectsProxyWithProcessorSigner() {
    val pm = FakePackageManager(
        packageInfos = mapOf(PROXY_PACKAGE to systemInfo(PROXY_UID)),
        packagesByUid = mapOf(PROXY_UID to arrayOf(PROXY_PACKAGE)),
        signerPackages = mapOf(PROXY_PACKAGE to PROCESSOR_PACKAGE)
    )
    resetBinder(PROXY_UID)
    expectDenied { bindService(newService(pm)).getApiVersion() }
    check(Binder.restoreCount == 1)
}

private fun testAuthorizerRejectsSignerLookupFailure() {
    val pm = FakePackageManager(signatureFailure = SecurityException())
    resetBinder(PROXY_UID)
    expectDenied { bindService(newService(pm)).getApiVersion() }
    check(Binder.restoreCount == 1)
}

private fun testAuthorizerDeniesUnauthorizedAndRestoresIdentity() {
    resetProcess()
    resetBinder(10001)
    val service = newService(FakePackageManager())
    val binder = bindService(service)
    Process.bitnessQueries = 0
    expectDenied { binder.getApiVersion() }
    check(Binder.clearCount == 1)
    check(Binder.restoreCount == 1)
    check(!Binder.identityCleared)
    expectDenied { binder.getLoaderStatus() }
    check(Process.bitnessQueries == 0)
}

private fun testAuthorizerFailuresAreClosed() {
    resetBinder(PROXY_UID)
    val failingLookup = newService(
        FakePackageManager(lookupFailure = PackageManager.NameNotFoundException())
    )
    expectDenied { bindService(failingLookup).getApiVersion() }
    check(Binder.restoreCount == 1)

    resetBinder(PROXY_UID)
    val wrongSignature = newService(FakePackageManager(signatureResult = -1))
    expectDenied { bindService(wrongSignature).getApiVersion() }
    check(Binder.restoreCount == 1)

    resetBinder(PROXY_UID)
    val wrongPackages = newService(
        FakePackageManager(packages = arrayOf(PROXY_PACKAGE, APERTURE_PACKAGE))
    )
    expectDenied { bindService(wrongPackages).getApiVersion() }
    check(Binder.restoreCount == 1)
}

private fun testOnBindRequiresBindAction() {
    resetProcess()
    val service = newService(FakePackageManager())
    val loader = (service.application as OpCameraProcessorApplication).loader
    check(service.onBind(Intent(ACTION_VENDOR)) == null)
    check(service.onBind(Intent(ACTION_BIND)) != null)
    Thread.sleep(100)
    check(loader.status == IOpCameraProcessor.STATUS_PENDING)
    check(Process.bitnessQueries == 1)
}

private fun testUnauthorizedLoaderStatusStartsNothing() {
    resetProcess()
    resetBinder(10001)
    val service = newService(FakePackageManager())
    val binder = bindService(service)
    Process.bitnessQueries = 0
    expectDenied { binder.getLoaderStatus() }
    check(Process.bitnessQueries == 0)
}

private fun testAuthorizedLoaderStatusStartsOnce() {
    resetProcess()
    resetBinder(PROXY_UID)
    val service = newService(FakePackageManager())
    val binder = bindService(service)
    Process.bitnessQueries = 0
    check(binder.getLoaderStatus() != IOpCameraProcessor.STATUS_READY)
    val loader = (service.application as OpCameraProcessorApplication).loader
    waitForLoaderStatus(loader)
    check(binder.getLoaderStatus() == IOpCameraProcessor.STATUS_WRONG_ABI)
    check(Process.bitnessQueries == 1)
    check(loader.status == IOpCameraProcessor.STATUS_WRONG_ABI)
}

private fun testForwardedBinderRechecksCaller() {
    resetProcess()
    resetBinder(PROXY_UID)
    val service = newService(FakePackageManager())
    val binder = bindService(service)
    Process.bitnessQueries = 0
    check(binder.getApiVersion() == IOpCameraProcessor.API_VERSION)
    Binder.currentUid = 10001
    expectDenied { binder.getLoaderStatus() }
    check(Process.bitnessQueries == 0)
}

private fun testAuthorizedBeginRequestForProxyIdentity() {
    resetBinder(PROXY_UID)
    val authorizer = newAuthorizer()
    authorizer.enforce("beginRequest")
    check(Binder.clearCount == 1)
    check(Binder.restoreCount == 1)
    check(!Binder.identityCleared)
}

private fun testUnauthorizedBeginRequestDeniedWithoutStateChange() {
    resetBinder(10001)
    val authorizer = newAuthorizer()
    expectDenied { authorizer.enforce("beginRequest") }
    check(Binder.clearCount == 1)
    check(Binder.restoreCount == 1)
    check(!Binder.identityCleared)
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
        "policyAllowsExactProxy" to ::testPolicyAllowsExactProxy,
        "policyAllowsAperture" to ::testPolicyAllowsAperture,
        "policyRejectsOtherCallers" to ::testPolicyRejectsOtherCallers,
        "authorizerAllowsProxyAndRestoresIdentity" to ::testAuthorizerAllowsProxyAndRestoresIdentity,
        "authorizerAllowsApertureAndRestoresIdentity" to ::testAuthorizerAllowsApertureAndRestoresIdentity,
        "authorizerRejectsApertureWithWrongSigner" to ::testAuthorizerRejectsApertureWithWrongSigner,
        "authorizerRejectsNonSystemAperture" to ::testAuthorizerRejectsNonSystemAperture,
        "authorizerRejectsProxyWithProcessorSigner" to ::testAuthorizerRejectsProxyWithProcessorSigner,
        "authorizerRejectsSignerLookupFailure" to ::testAuthorizerRejectsSignerLookupFailure,
        "authorizerDeniesUnauthorizedAndRestoresIdentity" to ::testAuthorizerDeniesUnauthorizedAndRestoresIdentity,
        "authorizerFailuresAreClosed" to ::testAuthorizerFailuresAreClosed,
        "onBindRequiresBindAction" to ::testOnBindRequiresBindAction,
        "unauthorizedLoaderStatusStartsNothing" to ::testUnauthorizedLoaderStatusStartsNothing,
        "authorizedLoaderStatusStartsOnce" to ::testAuthorizedLoaderStatusStartsOnce,
        "forwardedBinderRechecksCaller" to ::testForwardedBinderRechecksCaller,
        "authorizedBeginRequestForProxyIdentity" to
            ::testAuthorizedBeginRequestForProxyIdentity,
        "unauthorizedBeginRequestDeniedWithoutStateChange" to
            ::testUnauthorizedBeginRequestDeniedWithoutStateChange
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
