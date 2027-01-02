#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
# Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
# SPDX-License-Identifier: Apache-2.0

import argparse
import hashlib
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


def extract_module_block(text: str, name: str) -> str:
    marker = f'name: "{name}"'
    name_index = text.find(marker)
    if name_index < 0:
        return ""
    brace = text.rfind("{", 0, name_index)
    if brace < 0:
        return ""
    depth = 0
    for index in range(brace, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                return text[brace + 1:index]
    return ""


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", text)


def implements_frame_contract(code: str) -> bool:
    target = r"\bFrameProcessor(?:Provider)?\b"
    if re.search(
        rf"\bimplements\b[^{{}};]*?{target}"
        rf"|\bnew\s+(?:[\w.]+\.)?{target}\s*\(",
        code,
    ):
        return True

    for declaration in re.finditer(r"\b(?:class|object)\b", code):
        depth = 0
        for index in range(declaration.end(), len(code)):
            char = code[index]
            if char == "(":
                depth += 1
            elif char == ")":
                depth = max(0, depth - 1)
            elif depth == 0 and char in "{};":
                break
            elif depth == 0 and char == ":":
                header = re.split(r"[{};]", code[index + 1:], 1)[0]
                if re.search(target, header):
                    return True
                break
    return False


def exact_sources(block: str, expected: list[str]) -> bool:
    if re.search(r"\b(?:defaults|generated_sources)\s*:", block):
        return False
    if len(re.findall(r"\bsrcs\s*:", block)) != 1:
        return False
    values = r"\s*,\s*".join(re.escape(f'"{value}"') for value in expected)
    return re.search(
        r"\bsrcs\s*:\s*\[\s*" + values + r"\s*,?\s*\]\s*(?:,|$)",
        block,
    ) is not None


def provider_reaches_factory(code: str) -> bool:
    constructor = r"\bProcessingSessionFactoryBinder\s*\("
    expected = (
        constructor +
        r"\s*authorizer\s*,\s*registry\s*,\s*backends\s*,?\s*\)"
    )
    return (
        len(re.findall(constructor, code)) == 1 and
        len(re.findall(expected, code)) == 1
    )


PROCESSOR_SRC = "hardware/oneplus/camera/processor/src/org/lineageos/opcamera/processor"
APPROVED_IMPLEMENTORS = [
    f"{PROCESSOR_SRC}/NativeFrameProcessor.kt",
    f"{PROCESSOR_SRC}/HdrFrameProcessor.kt",
]
ADAPTER_CLASSES = ("NativeFrameProcessor", "JniFrameBridge")
JNI_FILES = [
    "opcamera_frame_adapter.cpp",
    "opcamera_frame_adapter.h",
    "opcamera_frame_engine.cpp",
    "opcamera_frame_jni.cpp",
    "opcamera_hdr_engine.cpp",
    "opcamera_hdr_engine.h",
    "opcamera_hdr_jni.cpp",
    "opcamera_hdr_luma.h",
    "opcamera_loader.cpp",
    "opcamera_loader.h",
    "opcamera_processor_jni.cpp",
]
JNI_EXPORTS = {
    "opcamera_processor_jni.cpp": [
        "Java_org_lineageos_opcamera_processor_NativeLoader_nativeProbe",
    ],
    "opcamera_frame_jni.cpp": [
        "Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeOpen",
        "Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeProcess",
        "Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeClose",
    ],
    "opcamera_hdr_jni.cpp": [
        "Java_org_lineageos_opcamera_processor_HdrFrameBridge_nativeOpen",
        "Java_org_lineageos_opcamera_processor_HdrFrameBridge_nativeProcess",
        "Java_org_lineageos_opcamera_processor_HdrFrameBridge_nativeClose",
        "Java_org_lineageos_opcamera_processor_HdrFrameBridge_nativeCapabilities",
    ],
}
ADAPTER_NATIVE_FILES = JNI_FILES[:4]
ADAPTER_NATIVE_FORBIDDEN = re.compile(
    r"dlfcn|\bdl(?:open|sym|error|addr)\b|\b(?:do_|init_op_)\w*|\bblob\w*|"
    r"libopcamera_native_modules|opcamera_loader|\bLoader\b|\b(?:new|delete)\b"
)
ENGINE_SHA256 = "548be5158da83eef0de6deddab7fefc7a5ae4fca158a423a515de959d4aedadf"


def approved_implementors(found: list[str]) -> bool:
    return sorted(found) == sorted(APPROVED_IMPLEMENTORS)


def adapter_unselected(codes: dict[str, str]) -> bool:
    for relative, code in codes.items():
        stem = Path(relative).stem
        for name in ADAPTER_CLASSES:
            if stem != name and re.search(rf"\b{name}\b", code):
                return False
    return True


def jni_exports_match(sources: dict[str, str]) -> bool:
    for name, code in sources.items():
        exports = re.findall(r"JNIEXPORT[^;]*?\b(Java_\w+)\s*\(", code)
        if exports != JNI_EXPORTS.get(name, []):
            return False
    return True


def run_self_test() -> int:
    service = (
        "private val backends = FrameProcessorProvider { null }\n"
        "private val factory by lazy {\n"
        "    ProcessingSessionFactoryBinder(authorizer, registry, backends)\n"
        "}\n"
    )
    multiline = (
        "private val backends = FrameProcessorProvider { null }\n"
        "private val factory by lazy {\n"
        "    ProcessingSessionFactoryBinder(\n"
        "        authorizer,\n"
        "        registry,\n"
        "        backends\n"
        "    )\n"
        "}\n"
    )
    substituted = service.replace(
        "ProcessingSessionFactoryBinder(authorizer, registry, backends)",
        "ProcessingSessionFactoryBinder(authorizer, registry, alternate)",
    )
    duplicate = service + (
        "private val other = ProcessingSessionFactoryBinder(authorizer, registry, backends)\n"
    )
    spaced_duplicate = service + (
        "private val other = ProcessingSessionFactoryBinder "
        "(authorizer, registry, alternate)\n"
    )
    cases = [
        (
            "accepts null provider wired once to factory",
            provider_reaches_factory(service),
        ),
        (
            "accepts multiline null provider wiring",
            provider_reaches_factory(multiline),
        ),
        (
            "rejects alternate provider reference with null provider retained",
            not provider_reaches_factory(substituted),
        ),
        (
            "rejects duplicate factory construction",
            not provider_reaches_factory(duplicate),
        ),
        (
            "rejects duplicate factory construction with whitespace",
            not provider_reaches_factory(spaced_duplicate),
        ),
    ]
    adapter = APPROVED_IMPLEMENTORS[0]
    hdr_adapter = APPROVED_IMPLEMENTORS[1]
    service_rel = f"{PROCESSOR_SRC}/OpCameraProcessingService.kt"
    selected = service.replace(
        "FrameProcessorProvider { null }",
        "FrameProcessorProvider { NativeFrameProcessor.open(JniFrameBridge()) }",
    )
    request_service = service.replace(
        "FrameProcessorProvider { null }",
        "RequestFrameProcessorProvider { request -> null }",
    )
    frame_jni = (
        'extern "C" JNIEXPORT jlong JNICALL\n'
        "Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeOpen(JNIEnv *, jclass) {}\n"
        'extern "C" JNIEXPORT jint JNICALL\n'
        "Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeProcess(JNIEnv *, jclass) {}\n"
        'extern "C" JNIEXPORT void JNICALL\n'
        "Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeClose(JNIEnv *, jclass) {}\n"
    )
    extra_export = frame_jni + (
        'extern "C" JNIEXPORT jint JNICALL\n'
        "Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeRun(JNIEnv *, jclass) {}\n"
    )
    cases += [
        ("accepts request-aware provider wired once to factory",
         provider_reaches_factory(request_service)),
        ("accepts only the approved native and HDR adapters",
         approved_implementors([adapter, hdr_adapter])),
        ("rejects an additional production implementor",
         not approved_implementors([adapter, hdr_adapter, f"{PROCESSOR_SRC}/Other.kt"])),
        ("accepts the unselected native adapter",
         adapter_unselected({adapter: "class NativeFrameProcessor", service_rel: service})),
        ("rejects a provider selecting the native adapter",
         not adapter_unselected({service_rel: selected})),
        ("accepts the frame adapter JNI exports",
         jni_exports_match({"opcamera_frame_jni.cpp": frame_jni})),
        ("rejects an additional frame adapter JNI export",
         not jni_exports_match({"opcamera_frame_jni.cpp": extra_export})),
        ("rejects heap operators in frame adapter native sources",
         ADAPTER_NATIVE_FORBIDDEN.search("return new opcamera::FrameAdapter();") is not None),
    ]
    failures = 0
    for name, passed in cases:
        print(f"{'PASS' if passed else 'FAIL'} {name}")
        if not passed:
            failures += 1
    if failures:
        print(f"{failures} failed")
        return 1
    print("ALL PASS")
    return 0


def service_actions(service: ET.Element) -> set[str]:
    return {
        action.attrib[ANDROID + "name"]
        for action in service.findall("./intent-filter/action")
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom-root", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return run_self_test()
    if args.rom_root is None:
        parser.error("--rom-root is required unless --self-test is used")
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
    require(
        "com.android.cameraextensions" in processor_queries and
        "org.lineageos.aperture" in processor_queries,
        "processor queries proxy and Aperture packages",
    )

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
    require(
        re.search(r"\.start\s*\(", on_bind) is None and
        re.search(r"\.start\s*\(", api_version) is None and
        "NativeLoader" not in on_bind and
        "NativeLoader" not in api_version,
        "getApiVersion and onBind cannot start the native loader",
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
    require(
        re.search(
            r"ProcessorReadiness|probeProcessor|ProcessorConnection|"
            r"IOpCameraProcessor|NativeLoader|\bprobe\w*\s*\(",
            available,
        ) is None,
        "advanced extender availability performs no readiness probe",
    )
    advanced_dir = (
        root / "hardware/oneplus/camera/extensions/src/java/androidx/camera/extensions/impl/advanced"
    )
    creator = (advanced_dir / "AdvancedExtenderCreator.java").read_text(encoding="utf-8")
    availability_paths = (
        ("EXTENSION_AUTOMATIC", "AutoAdvancedExtenderImpl"),
        ("EXTENSION_FACE_RETOUCH", "BeautyAdvancedExtenderImpl"),
        ("EXTENSION_BOKEH", "BokehAdvancedExtenderImpl"),
        ("EXTENSION_HDR", "HdrAdvancedExtenderImpl"),
        ("EXTENSION_NIGHT", "NightAdvancedExtenderImpl"),
    )
    availability_ok = True
    for mode, name in availability_paths:
        subclass_path = advanced_dir / f"{name}.java"
        subclass = subclass_path.read_text(encoding="utf-8") if subclass_path.is_file() else ""
        if (
            re.search(
                rf"case\s+CameraExtensionCharacteristics\.{mode}\s*->\s*new\s+{name}\s*\(\s*\)",
                creator,
            ) is None or
            f"class {name} extends BaseAdvancedExtenderImpl" not in subclass or
            "isExtensionAvailable" in subclass
        ):
            availability_ok = False
    require(
        availability_ok and "return false;" in available and "return true;" not in available,
        "all five extension availability paths remain hard-false",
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

    jni_dir = root / "hardware/oneplus/camera/processor/jni"
    jni_sources = {
        path.name: strip_comments(path.read_text(encoding="utf-8"))
        for path in sorted(jni_dir.iterdir())
        if path.is_file()
    }
    require(
        sorted(jni_sources) == JNI_FILES and
        jni_exports_match(jni_sources) and
        "libopcamera_native_modules" not in processor_bp,
        "JNI exports only the native probe and three frame adapter entry points, with no direct vendor linkage",
    )

    smoke_block = extract_module_block(
        processor_bp, "opcamera_superphoto_smoke"
    )

    require(
        bool(smoke_block) and
        'compile_multilib: "32"' in smoke_block and
        "vendor: true" in smoke_block and
        "gtest: false" in smoke_block and
        '"jni/opcamera_loader.cpp"' in smoke_block and
        '"tests/superphoto/superphoto_smoke.cpp"' in smoke_block and
        '"tests/superphoto/superphoto_fixture.cpp"' in smoke_block,
        "SuperPhoto smoke is a standalone ARM32 vendor native test",
    )

    require(
        "superphoto_smoke" not in app_block and
        "tests/superphoto/" not in app_block and
        "tests/superphoto/" not in jni_block and
        "opcamera_superphoto_smoke" not in common_mk,
        "SuperPhoto smoke is excluded from production packaging",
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
        "ProcessorReadiness.startForInitialization(context, finish)" in initializer and
        "ProcessorReadiness.stop()" in initializer and
        "probeProcessor" not in session and
        (root / "hardware/oneplus/camera/extensions/src/java/androidx/camera/extensions/impl/ProcessorReadiness.kt").is_file(),
        "readiness is owned by InitializerImpl and no duplicate session probe helper remains",
    )
    init_body = extract_block(initializer, "public static void init")
    require(
        re.search(
            r"\.get\s*\(|\.join\s*\(|Thread\.sleep\s*\(|CountDownLatch|\.await\s*\(",
            init_body,
        ) is None and
        "ProcessorReadiness.startForInitialization(context, finish)" in init_body,
        "InitializerImpl.init has no synchronous wait and starts asynchronous readiness",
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

    processing_session_aidl = (
        root / "hardware/oneplus/camera/processor/aidl/org/lineageos/opcamera/processor/IProcessingSession.aidl"
    ).read_text(encoding="utf-8")
    session_code = strip_comments(processing_session_aidl)
    session_match = re.search(
        r"interface\s+IProcessingSession\s*\{(.*?)\}",
        session_code,
        re.DOTALL,
    )
    normalized_session = " ".join(session_match.group(1).split()) if session_match else ""
    expected_session = (
        "const int API_VERSION = 2; "
        "int begin(in FrameSpec inputSpec, in SharedMemory inputMemory, "
        "in FrameSpec outputSpec, in SharedMemory outputMemory, "
        "in IBinder clientToken); "
        "int process(); void close(); "
        "int beginRequest(in ProcessingRequest request, in SharedMemory inputMemory, "
        "in SharedMemory outputMemory, in IBinder clientToken);"
    )
    frame_spec_aidl = (
        root / "hardware/oneplus/camera/processor/aidl/org/lineageos/opcamera/processing/FrameSpec.aidl"
    ).read_text(encoding="utf-8")
    plane_spec_aidl = (
        root / "hardware/oneplus/camera/processor/aidl/org/lineageos/opcamera/processing/PlaneSpec.aidl"
    ).read_text(encoding="utf-8")
    frame_spec_code = strip_comments(frame_spec_aidl)
    plane_spec_code = strip_comments(plane_spec_aidl)
    require(
        normalized_session == expected_session and
        "import android.os.IBinder;" in session_code and
        "import android.os.SharedMemory;" in session_code and
        "import org.lineageos.opcamera.processing.FrameSpec;" in session_code and
        "import org.lineageos.opcamera.processing.ProcessingRequest;" in session_code and
        re.search(
            r"^\s*package\s+org\.lineageos\.opcamera\.processing\s*;",
            frame_spec_code,
            re.MULTILINE,
        ) is not None and
        re.search(r"^\s*parcelable\s+FrameSpec\s*;", frame_spec_code, re.MULTILINE) is not None and
        re.search(
            r"^\s*package\s+org\.lineageos\.opcamera\.processing\s*;",
            plane_spec_code,
            re.MULTILINE,
        ) is not None and
        re.search(r"^\s*parcelable\s+PlaneSpec\s*;", plane_spec_code, re.MULTILINE) is not None and
        re.search(r"\blong\b|byte\s*\[\s*\]", session_code) is None,
        "IProcessingSession keeps begin/process/close order and appends beginRequest, and parcelables are declared",
    )

    processing_aidl_dir = (
        root / "hardware/oneplus/camera/processor/aidl/org/lineageos/opcamera/processing"
    )
    new_parcelables = (
        "FrameSetSpec", "MetadataEntry", "ProcessingMetadata",
        "ProcessingRequest", "HdrCapability",
    )
    new_parcelable_ok = True
    for name in new_parcelables:
        path = processing_aidl_dir / f"{name}.aidl"
        if not path.is_file():
            new_parcelable_ok = False
            continue
        code = strip_comments(path.read_text(encoding="utf-8"))
        if (
            re.search(
                r"^\s*package\s+org\.lineageos\.opcamera\.processing\s*;",
                code,
                re.MULTILINE,
            ) is None or
            re.search(rf"^\s*parcelable\s+{name}\s*;", code, re.MULTILINE) is None
        ):
            new_parcelable_ok = False
    require(
        new_parcelable_ok,
        "new processing parcelable AIDL declarations are present",
    )

    processing_limits = (
        root / "hardware/oneplus/camera/processing/src/org/lineageos/opcamera/processing/ProcessingLimits.kt"
    ).read_text(encoding="utf-8")
    require(
        all(token in processing_limits for token in (
            "const val MAX_INPUT_FRAMES = 4",
            "const val MAX_METADATA_ENTRIES = 8",
            "const val MAX_METADATA_INTS = 64",
            "const val MAX_METADATA_TOTAL_INTS = 128",
            "fun checkRequest(",
        )),
        "ProcessingLimits defines bounded multi-frame and metadata limits",
    )

    frame_format_code = strip_comments(
        (
            root / "hardware/oneplus/camera/processing/src/org/lineageos/opcamera/processing/FrameFormat.kt"
        ).read_text(encoding="utf-8")
    )
    format_match = re.search(
        r"enum\s+class\s+FrameFormat\b[^{]*\{(.*?)\}",
        frame_format_code,
        re.DOTALL,
    )
    format_values = (
        re.findall(r"\b([A-Z][A-Z0-9_]*)\s*\(", format_match.group(1))
        if format_match else []
    )
    require(
        format_values == ["YUV420_PLANAR"],
        "FrameFormat keeps only YUV420_PLANAR",
    )

    services = processor_root.findall("./application/service")
    processing_service = next(
        (
            item for item in services
            if item.attrib.get(ANDROID + "name") == ".OpCameraProcessingService"
        ),
        None,
    )
    processing_actions = (
        service_actions(processing_service) if processing_service is not None else set()
    )
    vendor_services = [item for item in services if vendor_action in service_actions(item)]
    processing_service_source = (
        root / "hardware/oneplus/camera/processor/src/org/lineageos/opcamera/processor/OpCameraProcessingService.kt"
    ).read_text(encoding="utf-8")
    processing_service_code = strip_comments(processing_service_source)
    processing_bind = extract_block(processing_service_code, "override fun onBind")
    factory_aidl = (
        root / "hardware/oneplus/camera/processor/aidl/org/lineageos/opcamera/processor/IProcessingSessionFactory.aidl"
    ).read_text(encoding="utf-8")
    factory_aidl_code = strip_comments(factory_aidl)
    factory_source = (
        root / "hardware/oneplus/camera/processor/src/org/lineageos/opcamera/processor/ProcessingSessionFactoryBinder.kt"
    ).read_text(encoding="utf-8")
    factory_source_code = strip_comments(factory_source)
    bind_permission = "org.lineageos.opcamera.processor.permission.BIND_SESSION"
    bind_declarations = [
        item for item in processor_root.findall("./permission")
        if item.attrib.get(ANDROID + "name") == bind_permission
    ]
    require(
        len(bind_declarations) == 1 and
        bind_declarations[0].attrib.get(ANDROID + "protectionLevel") == "signature" and
        processing_service is not None and
        processing_service.attrib.get(ANDROID + "permission") == bind_permission,
        "HDR session binding requires the processor signature permission",
    )
    authorizer_source = (
        root / "hardware/oneplus/camera/processor/src/org/lineageos/opcamera/processor/ProxyCallerAuthorizer.kt"
    ).read_text(encoding="utf-8")
    authorizer_code = strip_comments(authorizer_source)
    require(
        "setOf(ProxyCallerPolicy.APERTURE_PACKAGE)" in processing_service_code and
        'ProxyCallerPolicy.APERTURE_PACKAGE -> processorPackage' in authorizer_code and
        'ProxyCallerPolicy.PROXY_PACKAGE -> "android"' in authorizer_code,
        "HDR factory restricts callers to Aperture with per-caller signer checks",
    )
    require(
        processing_service is not None and
        processing_service.attrib.get(ANDROID + "exported") == "true" and
        processing_actions == {"org.lineageos.opcamera.processor.action.BIND_SESSION"} and
        vendor_action not in processing_actions and
        len(vendor_services) == 1 and
        vendor_services[0].attrib.get(ANDROID + "name") == ".OpCameraProcessorService" and
        "intent?.action != ACTION_BIND_SESSION" in processing_bind and
        "return null" in processing_bind and
        "return factory" in processing_bind and
        "const val ACTION_BIND_SESSION =" in processing_service_code and
        '"org.lineageos.opcamera.processor.action.BIND_SESSION"' in processing_service_code and
        "package org.lineageos.opcamera.processor;" in factory_aidl_code and
        "import org.lineageos.opcamera.processing.HdrCapability;" in factory_aidl_code and
        "import org.lineageos.opcamera.processor.IProcessingSession;" in factory_aidl_code and
        re.search(
            r"interface\s+IProcessingSessionFactory\s*\{\s*"
            r"const\s+int\s+API_VERSION\s*=\s*2\s*;\s*"
            r"IProcessingSession\s+createSession\(\)\s*;\s*"
            r"HdrCapability\[\]\s+getHdrCapabilities\(\)\s*;\s*\}\s*",
            factory_aidl_code,
        ) is not None and
        'authorizer.enforce("createSession")' in factory_source_code and
        'authorizer.enforce("getHdrCapabilities")' in factory_source_code and
        "return ProcessingSessionBinder(authorizer, registry, backends)" in factory_source_code,
        "OpCameraProcessingService is exported with BIND_SESSION only, no VENDOR_ACTION, factory onBind gate, and independent session creation",
    )

    camera = root / "hardware/oneplus/camera"
    production_roots = [
        camera / "processing/src",
        camera / "processor/src",
        camera / "extensions/src",
        camera / "client/src",
    ]
    for source_root in production_roots:
        require(
            source_root.is_dir(),
            f"production source root exists: {source_root.relative_to(root)}",
        )
    production_sources = sorted(
        path
        for source_root in production_roots
        for path in source_root.rglob("*")
        if path.is_file() and path.suffix in (".kt", ".java")
    )
    offending_names: list[str] = []
    frame_implementors: list[str] = []
    forbidden_tokens: list[str] = []
    provider_sites: list[str] = []
    synthetic_names: list[str] = []
    frame_aliases: list[str] = []
    production_codes: dict[str, str] = {}
    synthetic = re.compile(r"LumaSmoothFrameProcessor|ProcessingSelfCheck")
    provider_use = re.compile(r"\b(?:Request)?FrameProcessorProvider\s*(?=[{(])")
    frame_alias = re.compile(
        r"\btypealias\s+\w+\s*=\s*[^\n]*\bFrameProcessor(?:Provider)?\b"
        r"|\bimport\s+[^\n]*\bFrameProcessor(?:Provider)?\b[^\n]*\bas\b"
    )
    forbidden_token = re.compile(r"\b(?:do_|init_op_)\w*|\bblob\w*\b")
    for path in production_sources:
        raw_text = path.read_text(encoding="utf-8")
        text = strip_comments(raw_text)
        relative = str(path.relative_to(root))
        production_codes[relative] = text
        if re.search(
            r"\b(?:Synthetic|Mock|Fake|Failing|Throwing)\w*",
            text,
            flags=re.IGNORECASE,
        ):
            offending_names.append(relative)
        if implements_frame_contract(text):
            frame_implementors.append(relative)
        if forbidden_token.search(text):
            forbidden_tokens.append(relative)
        if synthetic.search(relative) or synthetic.search(raw_text):
            synthetic_names.append(relative)
        if frame_alias.search(text):
            frame_aliases.append(relative)
        provider_code = text
        if path == (
            camera / "processor/src/org/lineageos/opcamera/"
            "processor/FrameProcessorProvider.kt"
        ):
            provider_code = re.sub(
                r"\bfun\s+interface\s+FrameProcessorProvider\b",
                "",
                text,
                count=1,
            )
        provider_sites.extend(
            relative for _ in provider_use.finditer(provider_code)
        )
    synthetic_names = sorted(set(synthetic_names))
    service_path = (
        "hardware/oneplus/camera/processor/src/org/lineageos/opcamera/processor/"
        "OpCameraProcessingService.kt"
    )
    null_provider = re.compile(
        r"\bprivate\s+val\s+backends\s*=\s*"
        r"FrameProcessorProvider\s*\{\s*null\s*\}"
    )
    request_provider = re.compile(
        r"\bprivate\s+val\s+backends\s*=\s*"
        r"RequestFrameProcessorProvider\s*\{"
    )
    approved_code = production_codes.get(APPROVED_IMPLEMENTORS[0], "")
    require(
        not offending_names and
        approved_implementors(frame_implementors) and
        re.search(
            r"\binternal\s+class\s+NativeFrameProcessor\s+private\s+constructor\s*\(",
            approved_code,
        ) is not None and
        re.search(r"\bFrameProcessorProvider\b", approved_code) is None and
        adapter_unselected(production_codes) and
        not synthetic_names and
        not frame_aliases and
        provider_sites == [service_path] and
        (
            len(null_provider.findall(processing_service_code)) == 1 or
            len(request_provider.findall(processing_service_code)) == 1
        ) and
        provider_reaches_factory(processing_service_code),
        "production FrameProcessor implementors are only the approved native adapter and request-aware HDR adapter, with exactly one provider wired once into ProcessingSessionFactoryBinder",
    )

    require(
        not forbidden_tokens and
        all(
            name in jni_sources and ADAPTER_NATIVE_FORBIDDEN.search(jni_sources[name]) is None
            for name in ADAPTER_NATIVE_FILES
        ) and
        hashlib.sha256((jni_dir / "opcamera_frame_engine.cpp").read_bytes()).hexdigest() == ENGINE_SHA256,
        "production sources add no do_/init_op_/blob tokens; frame adapter native sources are loader-free and the engine is the pinned unavailable engine",
    )

    require(
        hashlib.sha256(
            (root / "hardware/oneplus/camera/extensions/Android.bp").read_bytes()
        ).hexdigest() ==
        "1d4f1111e4832f1f89b2c64bc120cc3104e0d2ea8ac2b3fba72191cdbea1bf07" and
        hashlib.sha256(
            (root / "hardware/oneplus/camera/extensions/jarjar-rules.txt").read_bytes()
        ).hexdigest() ==
        "bb4c2ae2f4d00e27182471be4c651c4f3176c395a67cda307e9a40e192480923",
        "extension Android.bp and jarjar-rules.txt keep recorded G2b hashes",
    )
    jarjar_rules = (root / "hardware/oneplus/camera/extensions/jarjar-rules.txt").read_text(encoding="utf-8")
    require(
        "rule kotlin.** org.lineageos.opcamera.internal.kotlin.@1" in jarjar_rules,
        "extension Kotlin runtime relocation rule is present",
    )

    extensions_root = root / "hardware/oneplus/camera/extensions"
    processing_refs = [
        str(path.relative_to(root))
        for path in extensions_root.rglob("*")
        if path.is_file() and b"opcamera-processing" in path.read_bytes()
    ]
    client_bp = (root / "hardware/oneplus/camera/client/Android.bp").read_text(encoding="utf-8")
    client_bp_block = extract_module_block(client_bp, "opcamera-processor-client")
    new_client_token = re.compile(
        r"\b(?:ProcessingRequest|beginRequest|ProcessingMetadata|FrameSetSpec)\b"
    )
    service_class_token = re.compile(r"\bOpCameraProcessingService\b")
    extension_refs: list[str] = []
    service_class_refs: list[str] = []
    for source_root in (
        root / "hardware/oneplus/camera/client/src",
        root / "hardware/oneplus/camera/extensions/src",
    ):
        is_extension = "extensions" in source_root.parts
        for path in source_root.rglob("*"):
            if not path.is_file() or path.suffix not in (".kt", ".java"):
                continue
            text = strip_comments(path.read_text(encoding="utf-8"))
            if is_extension and new_client_token.search(text):
                extension_refs.append(str(path.relative_to(root)))
            service_text = text
            if path == (
                root / "hardware/oneplus/camera/client/src/org/lineageos/"
                "opcamera/client/ProcessingSessionClient.kt"
            ) or path == (
                root / "hardware/oneplus/camera/client/src/org/lineageos/"
                "opcamera/client/HdrCapabilityClient.kt"
            ):
                service_text = text.replace(
                    '"$PACKAGE.OpCameraProcessingService"', '""', 1
                )
            if service_class_token.search(service_text):
                service_class_refs.append(str(path.relative_to(root)))
    legacy_aidl_block = extract_module_block(processor_bp, "opcamera-processor-aidl")
    processing_aidl_block = extract_module_block(processor_bp, "opcamera-processing-aidl")
    require(
        'name: "opcamera-processor-aidl"' in processor_bp and
        "IOpCameraProcessor.aidl" in legacy_aidl_block and
        "aidl/**/*.aidl" not in legacy_aidl_block and
        "opcamera-processing" not in legacy_aidl_block and
        all(
            f'"{name}"' in app_block
            for name in (
                "opcamera-processing",
                "opcamera-processing-aidl",
                "opcamera-processor-aidl",
            )
        ) and
        re.search(
            r'^\s*libs\s*:\s*\[\s*"opcamera-processing"\s*,?\s*\]\s*,',
            processing_aidl_block,
            re.MULTILINE,
        ) is not None and
        "IProcessingSessionFactory.aidl" in processing_aidl_block and
        all(
            f"{name}.aidl" in processing_aidl_block
            for name in new_parcelables
        ) and
        re.search(
            r'static_libs\s*:\s*\[\s*"opcamera-processor-aidl"\s*,\s*'
            r'"opcamera-processing-aidl"\s*,\s*"opcamera-processing"\s*,?\s*\]',
            client_bp_block,
        ) is not None and
        not processing_refs and
        not extension_refs and
        not service_class_refs,
        "the client library alone bridges the processing contract and no source directly references the service class",
    )

    aidl_base = "aidl/org/lineageos/opcamera"
    require(
        exact_sources(
            legacy_aidl_block,
            [f"{aidl_base}/processor/IOpCameraProcessor.aidl"],
        ) and
        exact_sources(
            processing_aidl_block,
            [
                f"{aidl_base}/processing/FrameSetSpec.aidl",
                f"{aidl_base}/processing/FrameSpec.aidl",
                f"{aidl_base}/processing/MetadataEntry.aidl",
                f"{aidl_base}/processing/PlaneSpec.aidl",
                f"{aidl_base}/processing/ProcessingMetadata.aidl",
                f"{aidl_base}/processing/ProcessingRequest.aidl",
                f"{aidl_base}/processing/HdrCapability.aidl",
                f"{aidl_base}/processor/IProcessingSession.aidl",
                f"{aidl_base}/processor/IProcessingSessionFactory.aidl",
            ],
        ),
        "production AIDL modules contain only their declared interfaces",
    )

    require(
        exact_sources(
            extract_module_block(processor_bp, "OpCameraProcessor"),
            ["src/**/*.kt"],
        ) and
        exact_sources(
            extract_module_block(
                (camera / "processing/Android.bp").read_text(encoding="utf-8"),
                "opcamera-processing",
            ),
            ["src/**/*.kt"],
        ) and
        exact_sources(
            client_bp_block,
            ["src/**/*.kt"],
        ) and
        exact_sources(
            extract_module_block(
                (camera / "extensions/Android.bp").read_text(encoding="utf-8"),
                "androidx.camera.extensions.impl.oneplus",
            ),
            ["src/java/**/*.java", "src/java/**/*.kt"],
        ),
        "production modules keep exact source lists with no defaults or generated sources",
    )

    require(
        exact_sources(jni_block, [
            "jni/opcamera_frame_adapter.cpp",
            "jni/opcamera_frame_engine.cpp",
            "jni/opcamera_frame_jni.cpp",
            "jni/opcamera_hdr_engine.cpp",
            "jni/opcamera_hdr_jni.cpp",
            "jni/opcamera_loader.cpp",
            "jni/opcamera_processor_jni.cpp",
        ]) and
        re.search(r'\bshared_libs\s*:\s*\[\s*"libdl"\s*,\s*"liblog"\s*,?\s*\]', jni_block) is not None and
        re.search(r"\b(?:static_libs|whole_static_libs|ldflags)\s*:", jni_block) is None and
        "tests/adapter/" not in processor_bp,
        "JNI library keeps an exact source list and libdl/liblog only, and excludes adapter test sources",
    )

    if failures:
        print(f"{len(failures)} failed")
        return 1
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
