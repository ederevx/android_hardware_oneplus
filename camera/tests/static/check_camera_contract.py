#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
# Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
# SPDX-License-Identifier: Apache-2.0

import argparse
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

ANDROID = "{http://schemas.android.com/apk/res/android}"


def extract_block(text: str, marker: str) -> str:
    start = text.index(marker)
    brace = text.index("{", start)
    depth = 0
    for index in range(brace, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                return text[brace + 1:index]
    raise ValueError(f"unclosed block after {marker}")


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", text)


def service_actions(service: ET.Element) -> set[str]:
    return {
        action.attrib[ANDROID + "name"]
        for action in service.findall("./intent-filter/action")
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom-root", type=Path, required=True)
    args = parser.parse_args()
    root = args.rom_root
    failures: list[str] = []

    def require(condition: bool, message: str) -> None:
        if condition:
            print(f"PASS {message}")
        else:
            failures.append(message)
            print(f"FAIL {message}")

    proxy_manifest = root / "frameworks/base/packages/services/CameraExtensionsProxy/AndroidManifest.xml"
    processor_manifest = root / "hardware/oneplus/camera/processor/AndroidManifest.xml"
    proxy_root = ET.parse(proxy_manifest).getroot()
    processor_root = ET.parse(processor_manifest).getroot()

    require(proxy_root.attrib.get("package") == "com.android.cameraextensions",
            "proxy package is com.android.cameraextensions")

    uses_library = [
        item for item in proxy_root.iter("uses-library")
        if item.attrib.get(ANDROID + "name") == "androidx.camera.extensions.impl"
    ]
    require(
        len(uses_library) == 1 and
        uses_library[0].attrib.get(ANDROID + "required") == "false",
        "proxy requests optional androidx.camera.extensions.impl",
    )

    vendor_action = "androidx.camera.extensions.action.VENDOR_ACTION"
    proxy_query = any(
        action.attrib.get(ANDROID + "name") == vendor_action
        for action in proxy_root.findall("./queries/intent/action")
    )
    service = processor_root.find("./application/service")
    require(service is not None, "processor service exists")
    require(proxy_query, "proxy queries the vendor action")
    require(
        service is not None and
        service.attrib.get(ANDROID + "exported") == "true" and
        vendor_action in service_actions(service),
        "exported processor service matches proxy visibility query",
    )

    processor_queries = [
        item.attrib.get(ANDROID + "name")
        for item in processor_root.findall("./queries/package")
    ]
    require("com.android.cameraextensions" in processor_queries,
            "processor queries the proxy package")

    manifest_text = processor_manifest.read_text(encoding="utf-8")
    require(
        "BIND_PROCESSOR" not in manifest_text and
        service is not None and
        ANDROID + "permission" not in service.attrib,
        "processor no longer requires the absent custom bind permission",
    )

    client = (root / "hardware/oneplus/camera/client/src/org/lineageos/opcamera/client/ProcessorConnection.kt").read_text(encoding="utf-8")
    require(
        "Intent(ACTION).setComponent(COMPONENT)" in client and
        '"org.lineageos.opcamera.processor"' in client and
        '"$PACKAGE.OpCameraProcessorService"' in client,
        "explicit processor component binding remains intact",
    )

    service_source = (root / "hardware/oneplus/camera/processor/src/org/lineageos/opcamera/processor/OpCameraProcessorService.kt").read_text(encoding="utf-8")
    on_bind = extract_block(service_source, "override fun onBind")
    loader_status = extract_block(service_source, "override fun getLoaderStatus")
    api_version = extract_block(service_source, "override fun getApiVersion")
    require(
        ".start(" not in on_bind and
        "nativeLoader.start()" in loader_status and
        'authorizer.enforce("getLoaderStatus")' in loader_status and
        'authorizer.enforce("getApiVersion")' in api_version,
        "onBind cannot start the loader; every service transaction authorizes before loading",
    )

    aidl = (root / "hardware/oneplus/camera/processor/aidl/org/lineageos/opcamera/processor/IOpCameraProcessor.aidl").read_text(encoding="utf-8")
    methods = re.findall(r"^\s*(?:int|void|boolean|String)\s+(\w+)\s*\(", aidl, re.MULTILINE)
    require(
        set(methods) == {"getApiVersion", "getLoaderStatus"} and
        "const int API_VERSION = 1;" in aidl,
        "AIDL v1 remains getApiVersion/getLoaderStatus only",
    )
    require(
        all(f'authorizer.enforce("{name}")' in service_source for name in methods),
        "every current AIDL method passes through transaction authorization",
    )

    extender = (root / "hardware/oneplus/camera/extensions/src/java/androidx/camera/extensions/impl/advanced/BaseAdvancedExtenderImpl.java").read_text(encoding="utf-8")
    available = extract_block(extender, "public final boolean isExtensionAvailable")
    require(
        "return false;" in available and "return true;" not in available,
        "extension availability remains hard-disabled",
    )

    permissions = ET.parse(
        root / "hardware/oneplus/camera/extensions/oneplus_camera_extensions.xml"
    ).getroot()
    libraries = permissions.findall("./library")
    require(
        any(
            library.attrib.get("name") == "androidx.camera.extensions.impl" and
            library.attrib.get("file") == "/vendor/framework/androidx.camera.extensions.impl.oneplus.jar"
            for library in libraries
        ),
        "shared library XML names the vendor extension jar",
    )

    common_mk = (root / "device/oneplus/msm8998-common/common.mk").read_text(encoding="utf-8")
    require(
        all(name in common_mk for name in (
            "OpCameraProcessor",
            "androidx.camera.extensions.impl.oneplus",
            "oneplus_camera_extensions.xml",
        )),
        "diagnostic product packages the processor, extension library and XML",
    )

    processor_bp = (root / "hardware/oneplus/camera/processor/Android.bp").read_text(encoding="utf-8")
    app_block = extract_block(processor_bp, "android_app {")
    jni_block = extract_block(processor_bp, "cc_library_shared {")
    require(
        'name: "OpCameraProcessor"' in app_block and
        "vendor: true" in app_block and
        'compile_multilib: "32"' in app_block and
        "use_embedded_native_libs: true" in app_block and
        'name: "libopcamera_processor_jni"' in jni_block and
        "vendor: true" in jni_block and
        'compile_multilib: "32"' in jni_block,
        "processor and JNI remain 32-bit embedded vendor modules",
    )

    jni_source = (root / "hardware/oneplus/camera/processor/jni/opcamera_processor_jni.cpp").read_text(encoding="utf-8")
    jni_exports = re.findall(r"JNIEXPORT[^;]*?\b(Java_\w+)\s*\(", jni_source)
    require(
        jni_exports == ["Java_org_lineageos_opcamera_processor_NativeLoader_nativeProbe"] and
        "libopcamera_native_modules" not in processor_bp,
        "only the existing native probe JNI entry point remains and no direct vendor linkage was added",
    )

    held_probe = root / "hardware/oneplus/camera/probe"
    probe_references = [
        path for path in (root / "hardware/oneplus/camera").rglob("Android.bp")
        if "opcamera_probe" in path.read_text(encoding="utf-8")
    ]
    require(
        not held_probe.exists() and
        not probe_references and
        "opcamera_probe" not in common_mk,
        "held probe source is outside the camera build graph",
    )

    initializer = (root / "hardware/oneplus/camera/extensions/src/java/androidx/camera/extensions/impl/InitializerImpl.java").read_text(encoding="utf-8")
    session = (root / "hardware/oneplus/camera/extensions/src/java/androidx/camera/extensions/impl/advanced/OnePlusSessionProcessor.kt").read_text(encoding="utf-8")
    require(
        "ProcessorReadiness.start(context)" in initializer and
        "ProcessorReadiness.stop()" in initializer and
        "probeProcessor" not in session and
        (root / "hardware/oneplus/camera/extensions/src/java/androidx/camera/extensions/impl/ProcessorReadiness.kt").is_file(),
        "readiness is owned by InitializerImpl and no duplicate session probe helper remains",
    )

    advanced_src = root / "hardware/oneplus/camera/extensions/src/java/androidx/camera/extensions/impl/advanced"
    g2b_names = (
        "OnePlusOutputConfig.kt",
        "OnePlusSessionConfig.kt",
        "OnePlusRequest.kt",
        "SessionLifecycle.kt",
        "OnePlusSessionProcessor.kt",
    )
    g2b_texts: dict[str, str] = {}
    g2b_header_failures: list[str] = []
    for name in g2b_names:
        path = advanced_src / name
        if not path.is_file():
            g2b_header_failures.append(name)
            continue
        text = path.read_text(encoding="utf-8")
        g2b_texts[name] = text
        if (
            "SPDX-License-Identifier: Apache-2.0" not in text
            or "Copyright (C) 2026 The LineageOS Project" not in text
            or "Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>" not in text
        ):
            g2b_header_failures.append(name)
    require(
        not g2b_header_failures and len(g2b_texts) == len(g2b_names),
        "G2b Kotlin sources exist with Apache-2.0 SPDX and copyright headers",
    )

    forbidden = re.compile(
        r"probeProcessor|IOpCameraProcessor|ProcessorReadiness|NativeLoader|"
        r"nativeProbe|opcamera_probe|loadLibrary|System\.load|dlopen|dlsym|"
        r"external\s+fun|ImageReader|ImageReaderOutputConfigImpl"
    )
    g2b_code = "\n".join(strip_comments(text) for text in g2b_texts.values())
    require(
        len(g2b_texts) == len(g2b_names) and forbidden.search(g2b_code) is None,
        "G2b Kotlin sources contain no forbidden proprietary or probe symbols",
    )

    surface_config_java = (advanced_src / "SurfaceOutputConfigImpl.java").read_text(encoding="utf-8")
    camera2_config_java = (advanced_src / "Camera2OutputConfigImpl.java").read_text(encoding="utf-8")
    mirror_src = root / "hardware/oneplus/camera/extensions/tests/stubs/androidx/camera/extensions/impl/advanced"
    surface_config_kt = (mirror_src / "SurfaceOutputConfigImpl.kt").read_text(encoding="utf-8")
    camera2_config_kt = (mirror_src / "Camera2OutputConfigImpl.kt").read_text(encoding="utf-8")
    require(
        "public interface SurfaceOutputConfigImpl extends Camera2OutputConfigImpl" in surface_config_java
        and "public interface Camera2OutputConfigImpl" in camera2_config_java
        and "default long getDynamicRangeProfile()" in camera2_config_java
        and "interface SurfaceOutputConfigImpl : Camera2OutputConfigImpl" in surface_config_kt
        and "class SurfaceOutputConfigImpl" not in surface_config_kt
        and "interface Camera2OutputConfigImpl" in camera2_config_kt
        and "fun getDynamicRangeProfile(): Long = 1L" in camera2_config_kt,
        "SurfaceOutputConfigImpl and Camera2OutputConfigImpl stay interfaces with the Java defaults mirrored",
    )

    makefile = (root / "hardware/oneplus/camera/extensions/tests/Makefile").read_text(encoding="utf-8")
    ext_srcs: list[str] = []
    collecting = False
    for raw_line in makefile.splitlines():
        line = raw_line.strip()
        if line.startswith("EXT_KOTLIN_SRCS :="):
            collecting = True
            remainder = line.split(":=", 1)[1].strip()
        elif collecting:
            remainder = line
        else:
            continue
        if remainder.endswith("\\"):
            item = remainder[:-1].strip()
            if item:
                ext_srcs.append(item)
        else:
            if remainder:
                ext_srcs.append(remainder)
            break
    src_java = root / "hardware/oneplus/camera/extensions/src/java"
    actual_kotlin = sorted(
        "../src/java/" + str(path.relative_to(src_java))
        for path in src_java.rglob("*.kt")
    )
    require(
        len(ext_srcs) == len(actual_kotlin) and sorted(ext_srcs) == actual_kotlin,
        "Makefile EXT_KOTLIN_SRCS matches every Kotlin source under extensions/src/java",
    )

    if failures:
        print(f"{len(failures)} failed")
        return 1
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
