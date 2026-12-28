/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package androidx.camera.extensions.impl

import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CaptureRequest
import android.view.Surface
import androidx.camera.extensions.impl.advanced.Camera2OutputConfigImpl
import androidx.camera.extensions.impl.advanced.OnePlusOutputConfig
import androidx.camera.extensions.impl.advanced.OnePlusOutputRole
import androidx.camera.extensions.impl.advanced.OnePlusSessionConfig
import androidx.camera.extensions.impl.advanced.SessionLifecycle

private fun sessionConfigKey(name: String): CaptureRequest.Key<Int> = CaptureRequest.Key(name)

private fun testOutputsUseDirectSurfacesStableIdsAndDefaults() {
    val surfaces = listOf(
        Surface("preview"),
        Surface("capture"),
        Surface("analysis"),
        Surface("postview")
    )
    val roles = listOf(
        OnePlusOutputRole.PREVIEW,
        OnePlusOutputRole.IMAGE_CAPTURE,
        OnePlusOutputRole.IMAGE_ANALYSIS,
        OnePlusOutputRole.POSTVIEW
    )
    val outputs = roles.mapIndexed { index, role ->
        OnePlusOutputConfig(role, surfaces[index])
    }
    val expectedIds = listOf(0, 1, 2, 3)
    for ((index, output) in outputs.withIndex()) {
        check(output.role == roles[index])
        check(output.role.configId == expectedIds[index])
        check(output.getId() == expectedIds[index])
        check(output.getSurfaceGroupId() == -1)
        check(output.getPhysicalCameraId() == null)
        check(output.getSurfaceSharingOutputConfigs().isEmpty())
        check(output.getDynamicRangeProfile() == 1L)
        check(output.getSurface() === surfaces[index])
    }
    check(outputs[0].toString().contains("PREVIEW"))
    check(outputs[0].toString().contains("0"))
    check(!outputs[0].toString().contains("preview"))
}

private fun testSessionTemplateTypeAndParameterCopy() {
    val key = sessionConfigKey("key")
    val nullKey = sessionConfigKey("null")
    val original = mutableMapOf<CaptureRequest.Key<*>, Any?>(key to "value", nullKey to null)
    val outputsList = mutableListOf(OnePlusOutputConfig(OnePlusOutputRole.PREVIEW, Surface()))
    val config = OnePlusSessionConfig(outputsList, 7, original)

    check(config.getSessionTemplateId() == 7)
    check(config.getSessionType() == -1)
    check(config.getColorSpace() == -1)
    check(config.getSessionParameters() == original)
    check(config.baseParameters() === config.baseParameters())

    original[key] = "changed"
    check(config.getSessionParameters()[key] == "value")
    val firstCopy = config.getSessionParameters()
    val secondCopy = config.getSessionParameters()
    check(firstCopy !== secondCopy)
    check(firstCopy == secondCopy)

    outputsList.clear()
    check(config.getOutputConfigs().size == 1)
    val outputList = config.getOutputConfigs()
    @Suppress("UNCHECKED_CAST")
    val mutableOutputs = outputList as MutableList<Camera2OutputConfigImpl>
    var threw = false
    try {
        mutableOutputs.add(outputList.first())
    } catch (_: UnsupportedOperationException) {
        threw = true
    }
    check(threw)
}

private fun testRoleLookupAndAbsentRoleReturnsNull() {
    val preview = OnePlusOutputConfig(OnePlusOutputRole.PREVIEW, Surface("preview"))
    val analysis = OnePlusOutputConfig(OnePlusOutputRole.IMAGE_ANALYSIS, Surface("analysis"))
    val config = OnePlusSessionConfig(listOf(preview, analysis), 1, emptyMap())

    check(config.outputFor(OnePlusOutputRole.PREVIEW) === preview)
    check(config.idFor(OnePlusOutputRole.PREVIEW) == 0)
    check(config.outputFor(OnePlusOutputRole.IMAGE_ANALYSIS) === analysis)
    check(config.idFor(OnePlusOutputRole.IMAGE_ANALYSIS) == 2)
    check(config.outputFor(OnePlusOutputRole.IMAGE_CAPTURE) == null)
    check(config.idFor(OnePlusOutputRole.IMAGE_CAPTURE) == null)
    check(config.outputFor(OnePlusOutputRole.POSTVIEW) == null)
    check(config.idFor(OnePlusOutputRole.POSTVIEW) == null)
    check(config.roles() == setOf(OnePlusOutputRole.PREVIEW, OnePlusOutputRole.IMAGE_ANALYSIS))
}

private fun testThreeInitSessionOverloadsNormalizeEquivalently() {
    val previewSurface = Surface("preview")
    val captureSurface = Surface("capture")
    val analysisSurface = Surface("analysis")
    val preview = FakeOutputSurface(previewSurface)
    val capture = FakeOutputSurface(captureSurface)
    val analysis = FakeOutputSurface(analysisSurface)
    val key = sessionConfigKey("key")

    val withConfig = SessionLifecycle("config").initSession(
        "0",
        FakeSurfaceConfig(preview, capture, analysis, null),
        mapOf<CaptureRequest.Key<*>, Any?>(key to 9)
    )
    val noParams = SessionLifecycle("noParams").initSession(
        "0",
        FakeSurfaceConfig(preview, capture, analysis, null),
        null
    )
    val legacy = SessionLifecycle("legacy").initSession("0", preview, capture, analysis)

    for (config in listOf(withConfig, noParams, legacy)) {
        check(config.getOutputConfigs().map { it.getId() } == listOf(0, 1, 2))
        check(config.outputFor(OnePlusOutputRole.PREVIEW)?.getSurface() === previewSurface)
        check(config.outputFor(OnePlusOutputRole.IMAGE_CAPTURE)?.getSurface() === captureSurface)
        check(config.outputFor(OnePlusOutputRole.IMAGE_ANALYSIS)?.getSurface() === analysisSurface)
        check(config.outputFor(OnePlusOutputRole.POSTVIEW) == null)
        check(config.getSessionTemplateId() == CameraDevice.TEMPLATE_PREVIEW)
        check(config.getSessionTemplateId() == 1)
        check(config.getSessionType() == -1)
    }
    check(withConfig.getSessionParameters()[key] == 9)
    check(noParams.getSessionParameters().isEmpty())
    check(legacy.getSessionParameters().isEmpty())
}

private fun testInitSessionSkipsNullOutputsAndNullSurfaces() {
    val analysisSurface = Surface("analysis")
    val postviewSurface = Surface("postview")
    val lifecycle = SessionLifecycle("skip")
    val config = lifecycle.initSession(
        "0",
        FakeSurfaceConfig(
            null,
            FakeOutputSurface(null),
            FakeOutputSurface(analysisSurface),
            FakeOutputSurface(postviewSurface)
        ),
        emptyMap()
    )

    check(config.roles() == setOf(
        OnePlusOutputRole.IMAGE_ANALYSIS,
        OnePlusOutputRole.POSTVIEW
    ))
    check(config.outputFor(OnePlusOutputRole.IMAGE_ANALYSIS)?.getSurface() === analysisSurface)
    check(config.idFor(OnePlusOutputRole.IMAGE_ANALYSIS) == 2)
    check(config.outputFor(OnePlusOutputRole.POSTVIEW)?.getSurface() === postviewSurface)
    check(config.idFor(OnePlusOutputRole.POSTVIEW) == 3)

    val legacy = SessionLifecycle("skipLegacy").initSession(
        "0",
        null,
        FakeOutputSurface(null),
        FakeOutputSurface(analysisSurface)
    )
    check(legacy.roles() == setOf(OnePlusOutputRole.IMAGE_ANALYSIS))
    check(legacy.idFor(OnePlusOutputRole.IMAGE_ANALYSIS) == 2)
}

private fun testNoOutputsThrowsIllegalArgumentException() {
    val lifecycle = SessionLifecycle("empty")
    var threw = false
    try {
        lifecycle.initSession(
            "0",
            FakeSurfaceConfig(null, null, null, null),
            emptyMap()
        )
    } catch (_: IllegalArgumentException) {
        threw = true
    }
    check(threw)
    check(lifecycle.stateSnapshot == SessionLifecycle.State.IDLE)

    val legacy = SessionLifecycle("emptyLegacy")
    var legacyThrew = false
    try {
        legacy.initSession("0", null, null, null)
    } catch (_: IllegalArgumentException) {
        legacyThrew = true
    }
    check(legacyThrew)
    check(legacy.stateSnapshot == SessionLifecycle.State.IDLE)
}

fun onePlusSessionConfigCases(): List<Pair<String, () -> Unit>> = listOf(
    "outputsUseDirectSurfacesStableIdsAndDefaults" to
        ::testOutputsUseDirectSurfacesStableIdsAndDefaults,
    "sessionTemplateTypeAndParameterCopy" to
        ::testSessionTemplateTypeAndParameterCopy,
    "roleLookupAndAbsentRoleReturnsNull" to
        ::testRoleLookupAndAbsentRoleReturnsNull,
    "threeInitSessionOverloadsNormalizeEquivalently" to
        ::testThreeInitSessionOverloadsNormalizeEquivalently,
    "initSessionSkipsNullOutputsAndNullSurfaces" to
        ::testInitSessionSkipsNullOutputsAndNullSurfaces,
    "noOutputsThrowsIllegalArgumentException" to
        ::testNoOutputsThrowsIllegalArgumentException
)
