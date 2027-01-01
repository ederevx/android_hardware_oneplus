#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
# Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
# SPDX-License-Identifier: Apache-2.0

import argparse
import hashlib
import re
import shutil
import sys
import tempfile
from pathlib import Path

from camera_source_text import strip_comments

EXISTING_CHECKER = (
    "hardware/oneplus/camera/tests/static/check_camera_contract.py"
)
EXISTING_CHECKER_SHA256 = (
    "0dd4472560f0f1108c4c60fe8b5a12a30a05945755cf987d81c88f06f58c50bb"
)
ENGINE_SHA256 = (
    "548be5158da83eef0de6deddab7fefc7a5ae4fca158a423a515de959d4aedadf"
)

PASSIVE_DIR = "hardware/oneplus/camera/passive"
WRAPPER_DIR = "hardware/oneplus/camera/wrapper"
PROCESSOR_DIR = "hardware/oneplus/camera/processor"
EXTENSIONS_DIR = "hardware/oneplus/camera/extensions"
ENGINE_FILE = PROCESSOR_DIR + "/jni/opcamera_frame_engine.cpp"
PROVIDER_FILE = (
    PROCESSOR_DIR
    + "/src/org/lineageos/opcamera/processor/OpCameraProcessingService.kt"
)
FRAME_PROVIDER_FILE = (
    PROCESSOR_DIR
    + "/src/org/lineageos/opcamera/processor/FrameProcessorProvider.kt"
)
EXTENDER_FILE = (
    EXTENSIONS_DIR
    + "/src/java/androidx/camera/extensions/impl/advanced/"
    "BaseAdvancedExtenderImpl.java"
)
EXTENSION_CREATOR = (
    EXTENSIONS_DIR
    + "/src/java/androidx/camera/extensions/impl/advanced/"
    "AdvancedExtenderCreator.java"
)
EXTENSION_AVAILABILITY_PATHS = (
    ("EXTENSION_AUTOMATIC", "AutoAdvancedExtenderImpl"),
    ("EXTENSION_FACE_RETOUCH", "BeautyAdvancedExtenderImpl"),
    ("EXTENSION_BOKEH", "BokehAdvancedExtenderImpl"),
    ("EXTENSION_HDR", "HdrAdvancedExtenderImpl"),
    ("EXTENSION_NIGHT", "NightAdvancedExtenderImpl"),
)
APPROVED_AVAILABILITY_BODY = (
    'Log.i(TAG,getClass().getSimpleName()+" camera="+cameraId+" '
    'available=false");returnfalse;'
)
CAMERA_DIR = "hardware/oneplus/camera"
SCAN_SUFFIXES = (".h", ".cpp", ".java", ".kt", ".aidl")

# Tokens that turn HDR on. Only the preserved extension availability wiring may
# name any of them; every other source under CAMERA_DIR must stay HDR-free.
# `DynamicRangeProfiles.X` is flagged for every member except the STANDARD
# default that the extension output-config stubs return.
HDR_ENABLEMENT = (
    r"SCENE_MODE_HDR|EXTENSION_MODE_HDR|EXTENSION_HDR|"
    r"HdrAdvancedExtender|setDynamicRangeProfile|"
    r"DynamicRangeProfiles?\s*\.\s*(?!\s*STANDARD\b)|"
    r"getSupportedDynamicRangeProfiles|"
    r"REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES|DYNAMIC_RANGE_TEN_BIT|"
    r"\bHDR10\b|\bHLG\b|\bDOLBY_VISION\b|"
    r"\bHDR_MODE\b|\bhdr_mode\b|\bHdrMode\b|"
    r"\benableHdr\b|\bsetHdr\b|\buseHdr\b|\bhdrMode\b|"
    r"HDRLive|hdr_live"
)
HDR_TOKEN_ALLOWED_PATHS = (
    EXTENDER_FILE,
    EXTENSION_CREATOR,
) + tuple(
    EXTENSIONS_DIR
    + "/src/java/androidx/camera/extensions/impl/advanced/"
    + f"{name}.java"
    for _, name in EXTENSION_AVAILABILITY_PATHS
)

# Routes describe processing ownership, not runtime availability.
# Vendor controls pass through unchanged.
# `passive` is the default-on correction family; `dedicated_hdr_api` is the
# only route HDR may take and it is reached solely through a platform HDR
# API; `deferred` features have no OpCamera backend.
FEATURE_ROUTING = {
    "deterministic_single_frame_corrections": "passive",
    "calibrated_single_frame_color_lut": "passive",
    "measured_dotfix": "passive_deferred",
    "sensor_fpn_color_shading_noise": "passive",
    "video_frame_corrections": "passive",
    "portrait_bokeh": "camerax_extensions",
    "beauty": "camerax_extensions",
    "hdr": "dedicated_hdr_api",
    "photo_hdr_fusion": "aperture_hdr_fusion",
    "nightscape": "camerax_extensions",
    "superphoto_clear_image": "camerax_extensions",
    "multi_frame_denoise": "camerax_extensions",
    "deblur_burst": "camerax_extensions",
    "computational_auto": "camerax_extensions",
    "pro_manual": "camera2_ui",
    "raw": "deferred",
    "eis": "deferred",
    "general_color_lut": "passive",
    "protected": "bypass",
}

# How a feature may become active, independent of who owns the processing.
# `default_on` is the passive correction family with no API opt-in; `api_only`
# requires an explicit platform API request; `withheld` has no active path;
# `never` passes through untouched.
FEATURE_ENABLEMENT = {
    "deterministic_single_frame_corrections": "default_on",
    "calibrated_single_frame_color_lut": "default_on",
    "measured_dotfix": "withheld",
    "sensor_fpn_color_shading_noise": "default_on",
    "video_frame_corrections": "default_on",
    "portrait_bokeh": "api_only",
    "beauty": "api_only",
    "hdr": "api_only",
    "photo_hdr_fusion": "api_only",
    "nightscape": "api_only",
    "superphoto_clear_image": "api_only",
    "multi_frame_denoise": "api_only",
    "deblur_burst": "api_only",
    "computational_auto": "api_only",
    "pro_manual": "api_only",
    "raw": "withheld",
    "eis": "withheld",
    "general_color_lut": "default_on",
    "protected": "never",
}

BANNED = [
    ("processing/JNI/Binder dependency",
     r"opcamera-processing|androidx\.camera|libopcamera_processor_jni|"
     r"libopcamera_native_modules|JNIEnv|jni\.h|JNIEXPORT|binder|Binder"),
    ("pixel/metadata access",
     r"GraphicBufferMapper|IMapper|gralloc_module_t|->lock\(|sync_wait|"
     r"find_camera_metadata|get_camera_metadata|camera_metadata_ro_entry"),
    ("algorithm or extension enablement",
     r"\bdo_|\binit_op_|dotfix|setExtensionMode|enableExtension|"
     r"EXTENSION_MODE_|CameraExtensions"),
]
STATIC_MODULES = [
    "libopcamera_output_accounting",
    "libopcamera_hal_forwarder",
]


ROUTING_CATEGORIES = {
    "passive",
    "passive_deferred",
    "camerax_extensions",
    "camera2_ui",
    "dedicated_hdr_api",
    "aperture_hdr_fusion",
    "deferred",
    "bypass",
}

ENABLEMENT_CATEGORIES = {"default_on", "api_only", "withheld", "never"}


def check_matrix(
    routing: dict[str, str],
    enablement: dict[str, str],
    failures: list[str],
) -> None:
    required_passive = {
        "deterministic_single_frame_corrections",
        "calibrated_single_frame_color_lut",
        "general_color_lut",
        "sensor_fpn_color_shading_noise",
        "video_frame_corrections",
    }
    required_extension = {
        "portrait_bokeh", "beauty", "nightscape",
        "superphoto_clear_image", "multi_frame_denoise", "deblur_burst",
        "computational_auto",
    }
    required_deferred = {"raw", "eis"}
    required_features = required_passive | required_extension | \
        required_deferred | {"hdr", "photo_hdr_fusion", "measured_dotfix", "pro_manual",
                             "protected"}
    unknown = sorted(set(routing.values()) - ROUTING_CATEGORIES)
    if unknown:
        failures.append(
            "unknown feature routing category: " + ", ".join(unknown))
    if set(routing) != required_features:
        failures.append("feature routing matrix entries changed")
    passive = {k for k, v in routing.items() if v == "passive"}
    extensions = {k for k, v in routing.items()
                  if v == "camerax_extensions"}
    deferred = {k for k, v in routing.items() if v == "deferred"}
    if passive != required_passive:
        failures.append("passive correction feature matrix changed")
    if extensions != required_extension:
        failures.append("CameraX Extensions feature matrix changed")
    if deferred != required_deferred:
        failures.append("deferred feature matrix changed")
    if routing.get("measured_dotfix") != "passive_deferred":
        failures.append("measured dotfix routing must remain passive_deferred")
    if routing.get("pro_manual") != "camera2_ui" or \
       routing.get("protected") != "bypass":
        failures.append("pro/manual or protected routing changed")
    if routing.get("hdr") != "dedicated_hdr_api":
        failures.append("HDR must route only through the dedicated HDR API")
    fusion = {k for k, v in routing.items()
              if v == "aperture_hdr_fusion"}
    if fusion != {"photo_hdr_fusion"}:
        failures.append("Aperture photo HDR fusion route changed")
    if routing.get("photo_hdr_fusion") != "aperture_hdr_fusion":
        failures.append("photo HDR fusion must remain application-owned")

    unknown_enablement = sorted(
        set(enablement.values()) - ENABLEMENT_CATEGORIES)
    if unknown_enablement:
        failures.append(
            "unknown feature enablement category: " +
            ", ".join(unknown_enablement))
    if set(enablement) != set(routing):
        failures.append("feature enablement matrix entries changed")
    default_on = {k for k, v in enablement.items() if v == "default_on"}
    if default_on != required_passive:
        failures.append(
            "default-on feature matrix must stay the passive correction set")
    if enablement.get("hdr") != "api_only":
        failures.append("HDR enablement must remain explicit API only")
    if enablement.get("photo_hdr_fusion") != "api_only":
        failures.append("photo HDR fusion enablement must remain explicit API only")
    for feature in ("measured_dotfix", "raw", "eis"):
        if enablement.get(feature) != "withheld":
            failures.append(f"{feature} enablement must remain withheld")
    if enablement.get("protected") != "never":
        failures.append("protected enablement must remain never")
    for feature in sorted(required_extension | {"pro_manual"}):
        if enablement.get(feature) != "api_only":
            failures.append(
                f"{feature} enablement must remain explicit API only")


def check_sources(root: Path, failures: list[str]) -> None:
    for directory, label in ((PASSIVE_DIR, "passive"), (WRAPPER_DIR, "wrapper")):
        base = root / directory
        if not base.is_dir():
            failures.append(f"{label} directory is missing")
            continue
        files = [path for path in base.rglob("*")
                 if path.is_file() and path.suffix in (".h", ".cpp") and
                 "tests" not in path.relative_to(base).parts]
        for path in files:
            code = strip_comments(path.read_text(encoding="utf-8"))
            for name, pattern in BANNED:
                if re.search(pattern, code):
                    failures.append(f"{path.relative_to(root)} contains {name}")


def check_hdr_enablement(root: Path, failures: list[str]) -> None:
    base = root / CAMERA_DIR
    if not base.is_dir():
        failures.append("camera directory is missing")
        return
    for path in sorted(base.rglob("*")):
        if not path.is_file() or path.suffix not in SCAN_SUFFIXES:
            continue
        if "tests" in path.relative_to(base).parts:
            continue
        relative = path.relative_to(root).as_posix()
        if relative in HDR_TOKEN_ALLOWED_PATHS:
            continue
        code = strip_comments(path.read_text(encoding="utf-8"))
        if re.search(HDR_ENABLEMENT, code):
            failures.append(
                f"{relative} enables HDR outside the dedicated HDR API")


def check_dependency_selection(root: Path, failures: list[str]) -> None:
    for directory in ("device/oneplus", "vendor/oneplus"):
        base = root / directory
        if not base.is_dir():
            continue
        for path in base.rglob("*"):
            if not path.is_file() or path.suffix not in (".mk", ".bp"):
                continue
            text = strip_comments(path.read_text(encoding="utf-8"))
            for name in STATIC_MODULES:
                if name in text:
                    failures.append(
                        f"{path.relative_to(root)} directly selects static module {name}")
    for path in (root / WRAPPER_DIR).rglob("Android.bp"):
        code = strip_comments(path.read_text(encoding="utf-8"))
        for token in ("OpCameraProcessor", "opcamera_processing",
                      "androidx.camera", "processor_jni", "binder",
                      "Binder", "jni"):
            if token in code:
                failures.append(
                    f"{path.relative_to(root)} depends on forbidden component {token}")


def extract_method_body(text: str, method_name: str) -> str | None:
    signature = re.search(
        rf"public\s+final\s+boolean\s+{re.escape(method_name)}\s*"
        r"\([^)]*\)\s*\{",
        text,
        re.DOTALL,
    )
    if signature is None:
        return None
    brace = signature.end() - 1
    depth = 0
    for position in range(brace, len(text)):
        if text[position] == "{":
            depth += 1
        elif text[position] == "}":
            depth -= 1
            if depth == 0:
                return text[brace + 1:position]
    return None


def normalize_java_body(text: str) -> str:
    out = []
    in_string = False
    escaped = False
    for char in text:
        if in_string:
            out.append(char)
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                in_string = False
            continue
        if char == '"':
            in_string = True
            out.append(char)
        elif not char.isspace():
            out.append(char)
    return "".join(out)


def check_preserved_contracts(root: Path, failures: list[str]) -> None:
    checker = root / EXISTING_CHECKER
    if not checker.is_file():
        failures.append("existing check_camera_contract.py is missing")
    elif hashlib.sha256(checker.read_bytes()).hexdigest() != EXISTING_CHECKER_SHA256:
        failures.append("existing check_camera_contract.py hash changed")

    engine = root / ENGINE_FILE
    if not engine.is_file():
        failures.append("G2n engine source is missing")
    elif hashlib.sha256(engine.read_bytes()).hexdigest() != ENGINE_SHA256:
        failures.append("G2n engine digest changed")

    frame_provider = root / FRAME_PROVIDER_FILE
    if not frame_provider.is_file():
        failures.append("FrameProcessorProvider source is missing")
    elif "fun interface FrameProcessorProvider" not in strip_comments(
            frame_provider.read_text(encoding="utf-8")):
        failures.append("FrameProcessorProvider interface changed")

    service = root / PROVIDER_FILE
    if not service.is_file():
        failures.append("processor service source is missing")
    else:
        service_code = strip_comments(service.read_text(encoding="utf-8"))
        if re.search(
            r"\bprivate\s+val\s+backends\s*=\s*"
            r"FrameProcessorProvider\s*\{\s*null\s*\}",
            service_code,
        ) is None or len(re.findall(
            r"\bFrameProcessorProvider\b", service_code)) != 1:
            failures.append("processor provider is not the null placeholder")

    extensions = root / EXTENSIONS_DIR
    if not extensions.is_dir():
        failures.append("extensions directory is missing")
    else:
        extender = root / EXTENDER_FILE
        if not extender.is_file():
            failures.append("extension availability source is missing")
        else:
            code = strip_comments(extender.read_text(encoding="utf-8"))
            if len(re.findall(
                r"\bpublic\s+final\s+boolean\s+isExtensionAvailable\s*\(",
                code,
            )) != 1:
                failures.append(
                    "extension availability must be one final implementation")
            body = extract_method_body(code, "isExtensionAvailable")
            if body is None or normalize_java_body(body) != \
                    APPROVED_AVAILABILITY_BODY:
                failures.append(
                    "extension availability is not unconditional false")
            for path in extensions.rglob("*.java"):
                if path == extender or path.name == "AdvancedExtenderImpl.java":
                    continue
                other = strip_comments(path.read_text(encoding="utf-8"))
                if re.search(r"\bboolean\s+isExtensionAvailable\s*\(", other):
                    failures.append(
                        f"{path.relative_to(root)} adds alternate "
                        "extension availability")

        creator_path = root / EXTENSION_CREATOR
        if not creator_path.is_file():
            failures.append("AdvancedExtenderCreator.java is missing")
            creator = ""
        else:
            creator = creator_path.read_text(encoding="utf-8")
        advanced_dir = extensions / (
            "src/java/androidx/camera/extensions/impl/advanced"
        )
        availability_ok = True
        for mode, name in EXTENSION_AVAILABILITY_PATHS:
            subclass_path = advanced_dir / f"{name}.java"
            subclass = (
                subclass_path.read_text(encoding="utf-8")
                if subclass_path.is_file() else ""
            )
            if (
                re.search(
                    rf"case\s+CameraExtensionCharacteristics\.{mode}\s*->\s*"
                    rf"new\s+{name}\s*\(\s*\)",
                    creator,
                ) is None or
                f"class {name} extends BaseAdvancedExtenderImpl" not in subclass or
                "isExtensionAvailable" in subclass
            ):
                availability_ok = False
        if not availability_ok:
            failures.append(
                "all five extension availability paths remain hard-false")



APERTURE_FUSION_FILES = (
    "packages/apps/Aperture/app/src/main/java/org/lineageos/aperture/"
    "models/HdrFusionPolicy.kt",
    "packages/apps/Aperture/app/src/main/java/org/lineageos/aperture/"
    "utils/HdrFusion.kt",
    "packages/apps/Aperture/app/src/main/java/org/lineageos/aperture/"
    "utils/HdrPhotoSession.kt",
)
APERTURE_FUSION_BANNED = (
    ("vendor or scene HDR key",
     r"QcCamera3VendorTags|vhdr|video_hdr_mode|CONTROL_SCENE_MODE|"
     r"SCENE_MODE_HDR"),
    ("hidden property", r"SystemProperties|SetProperties|persist\."),
    ("extension or dynamic-range dependency",
     r"ExtensionMode|CameraExtensions|setDynamicRangeProfile|"
     r"DynamicRangeProfiles|DYNAMIC_RANGE_TEN_BIT"),
)


def check_aperture_hdr_fusion(root: Path, failures: list[str]) -> None:
    paths = [root / relative for relative in APERTURE_FUSION_FILES]
    if not any(path.exists() for path in paths):
        return
    for path, relative in zip(paths, APERTURE_FUSION_FILES):
        if not path.is_file():
            failures.append(f"{relative} is missing")
            continue
        code = strip_comments(path.read_text(encoding="utf-8"))
        for name, pattern in APERTURE_FUSION_BANNED:
            if re.search(pattern, code):
                failures.append(
                    f"{relative} uses forbidden {name}")


def check_contract(root: Path) -> list[str]:
    failures: list[str] = []
    check_matrix(FEATURE_ROUTING, FEATURE_ENABLEMENT, failures)
    check_sources(root, failures)
    check_hdr_enablement(root, failures)
    check_dependency_selection(root, failures)
    check_preserved_contracts(root, failures)
    check_aperture_hdr_fusion(root, failures)
    return failures


def run_self_test() -> int:
    cases = []

    def matrix_case(
        routing: dict[str, str],
        enablement: dict[str, str] | None = None,
    ) -> bool:
        failures: list[str] = []
        check_matrix(
            routing,
            dict(FEATURE_ENABLEMENT) if enablement is None else enablement,
            failures,
        )
        return bool(failures)

    cases.append(("accepts the routing matrix",
                  not matrix_case(dict(FEATURE_ROUTING))))
    mutated = dict(FEATURE_ROUTING)
    mutated["hdr"] = "passive"
    cases.append(("rejects HDR routed to passive", matrix_case(mutated)))
    for category in ("passive_deferred", "camerax_extensions",
                     "deferred", "bypass", "camera2_ui"):
        mutated = dict(FEATURE_ROUTING)
        mutated["hdr"] = category
        cases.append((f"rejects {category} hdr", matrix_case(mutated)))
    mutated = dict(FEATURE_ROUTING)
    mutated["deterministic_single_frame_corrections"] = "camerax_extensions"
    cases.append(("rejects deterministic corrections routed to CameraX",
                  matrix_case(mutated)))
    mutated = dict(FEATURE_ROUTING)
    mutated["measured_dotfix"] = "passive"
    cases.append(("rejects measured dotfix availability", matrix_case(mutated)))
    mutated = dict(FEATURE_ROUTING)
    mutated["raw"] = "passive"
    cases.append(("rejects RAW activation", matrix_case(mutated)))
    mutated = dict(FEATURE_ROUTING)
    mutated["protected"] = "passive"
    cases.append(("rejects protected activation", matrix_case(mutated)))
    mutated = dict(FEATURE_ROUTING)
    del mutated["hdr"]
    cases.append(("rejects missing feature", matrix_case(mutated)))
    mutated = dict(FEATURE_ROUTING)
    mutated["raw"] = "unclassified"
    cases.append(("rejects unknown routing category", matrix_case(mutated)))
    for feature in (
        "deterministic_single_frame_corrections",
        "calibrated_single_frame_color_lut",
        "general_color_lut",
        "sensor_fpn_color_shading_noise",
        "video_frame_corrections",
    ):
        mutated = dict(FEATURE_ROUTING)
        mutated[feature] = "passive_deferred"
        cases.append((f"rejects deferred {feature}", matrix_case(mutated)))
    for feature, category in (
        ("eis", "passive"),
        ("eis", "passive_deferred"),
        ("eis", "camerax_extensions"),
        ("general_color_lut", "deferred"),
        ("general_color_lut", "passive_deferred"),
        ("general_color_lut", "camerax_extensions"),
        ("calibrated_single_frame_color_lut", "camerax_extensions"),
    ):
        mutated = dict(FEATURE_ROUTING)
        mutated[feature] = category
        cases.append((f"rejects {category} {feature}", matrix_case(mutated)))
    for feature in (
        "calibrated_single_frame_color_lut",
        "eis",
        "general_color_lut",
    ):
        mutated = dict(FEATURE_ROUTING)
        del mutated[feature]
        cases.append((f"rejects missing {feature}", matrix_case(mutated)))

    def enablement_case(enablement: dict[str, str]) -> bool:
        failures: list[str] = []
        check_matrix(dict(FEATURE_ROUTING), enablement, failures)
        return bool(failures)

    cases.append(("accepts the enablement matrix",
                  not enablement_case(dict(FEATURE_ENABLEMENT))))
    for value in ("default_on", "withheld", "never"):
        mutated = dict(FEATURE_ENABLEMENT)
        mutated["hdr"] = value
        cases.append((f"rejects {value} hdr enablement",
                      enablement_case(mutated)))
    for feature, value in (
        ("general_color_lut", "withheld"),
        ("general_color_lut", "api_only"),
        ("measured_dotfix", "default_on"),
        ("eis", "default_on"),
        ("portrait_bokeh", "default_on"),
        ("protected", "api_only"),
    ):
        mutated = dict(FEATURE_ENABLEMENT)
        mutated[feature] = value
        cases.append((f"rejects {value} {feature} enablement",
                      enablement_case(mutated)))
    mutated = dict(FEATURE_ENABLEMENT)
    del mutated["hdr"]
    cases.append(("rejects missing enablement feature",
                  enablement_case(mutated)))
    mutated = dict(FEATURE_ENABLEMENT)
    mutated["raw"] = "unclassified"
    cases.append(("rejects unknown enablement category",
                  enablement_case(mutated)))
    mutated = dict(FEATURE_ROUTING)
    mutated["photo_hdr_fusion"] = "passive"
    cases.append(("rejects photo HDR fusion routed to passive",
                  matrix_case(mutated)))
    mutated = dict(FEATURE_ROUTING)
    del mutated["photo_hdr_fusion"]
    cases.append(("rejects missing photo HDR fusion feature",
                  matrix_case(mutated)))
    for value in ("default_on", "withheld", "never"):
        mutated = dict(FEATURE_ENABLEMENT)
        mutated["photo_hdr_fusion"] = value
        cases.append((f"rejects {value} photo HDR fusion enablement",
                      enablement_case(mutated)))
    mutated = dict(FEATURE_ENABLEMENT)
    del mutated["photo_hdr_fusion"]
    cases.append(("rejects missing photo HDR fusion enablement",
                  enablement_case(mutated)))
    quoted_line = 'const char* p = "// keep";\n'
    cases.append(("preserves quoted // comments",
                  strip_comments(quoted_line) == quoted_line))
    quoted_block = 'const char* p = "/* keep */";\n'
    cases.append(("preserves quoted /* */ comments",
                  strip_comments(quoted_block) == quoted_block))
    escaped = 'const char* p = "escaped \\\" // keep";\n'
    cases.append(("preserves escaped quotes before comment text",
                  strip_comments(escaped) == escaped))
    real_comments = 'int x; // gone\nint y; /* gone */\n'
    cases.append(("strips real line and block comments",
                  strip_comments(real_comments) == 'int x; \nint y;  \n'))
    cases.append(("preserves token separation across block comments",
                  strip_comments("int/**/do_filter();") ==
                  "int do_filter();"))
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        base = root / PASSIVE_DIR
        base.mkdir(parents=True)
        (base / "camera_device.cpp").write_text("int x;\n", encoding="utf-8")
        wrapper = root / WRAPPER_DIR
        wrapper.mkdir(parents=True)
        (wrapper / "camera_wrapper.cpp").write_text("int y;\n", encoding="utf-8")
        failures = []
        check_sources(root, failures)
        cases.append(("accepts clean passive source", not failures))
        (base / "camera_device.cpp").write_text(
            'const char* p = "// do_dotfix";\n', encoding="utf-8")
        failures = []
        check_sources(root, failures)
        cases.append(("rejects forbidden token inside quoted // string",
                      failures == [
                          f"{PASSIVE_DIR}/camera_device.cpp contains "
                          "algorithm or extension enablement"]))
        (base / "camera_device.cpp").write_text("int x;\n", encoding="utf-8")
        (wrapper / "camera_wrapper.cpp").write_text(
            'const char* p = "/* JNIEnv */";\n', encoding="utf-8")
        failures = []
        check_sources(root, failures)
        cases.append(("rejects forbidden token inside quoted /* */ string",
                      failures == [
                          f"{WRAPPER_DIR}/camera_wrapper.cpp contains "
                          "processing/JNI/Binder dependency"]))
        (wrapper / "camera_wrapper.cpp").write_text("int y;\n", encoding="utf-8")
        (base / "camera_device.cpp").write_text(
            "// note\n/* block */\nint do_dotfix();\n", encoding="utf-8")
        failures = []
        check_sources(root, failures)
        cases.append(("rejects forbidden declaration after comments",
                      failures == [
                          f"{PASSIVE_DIR}/camera_device.cpp contains "
                          "algorithm or extension enablement"]))
        (base / "camera_device.cpp").write_text(
            "int/**/do_filter();\n", encoding="utf-8")
        failures = []
        check_sources(root, failures)
        cases.append(("rejects forbidden declaration split by block comment",
                      failures == [
                          f"{PASSIVE_DIR}/camera_device.cpp contains "
                          "algorithm or extension enablement"]))
        (base / "camera_device.cpp").write_text("int x;\n", encoding="utf-8")
        (wrapper / "camera_wrapper.cpp").write_text("int y;\n", encoding="utf-8")
        (base / "camera_device.cpp").write_text(
            "int do_dotfix(); int x;\n", encoding="utf-8")
        failures = []
        check_sources(root, failures)
        cases.append(("rejects algorithm enablement", bool(failures)))
        (base / "camera_device.cpp").write_text("int x;\n", encoding="utf-8")
        device = root / "device/oneplus"
        device.mkdir(parents=True)
        (device / "common.mk").write_text(
            "PRODUCT_PACKAGES += libopcamera_hal_forwarder\n", encoding="utf-8")
        failures = []
        check_dependency_selection(root, failures)
        cases.append(("rejects product static-module selection", bool(failures)))

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        camera = root / CAMERA_DIR
        passive = camera / "passive"
        passive.mkdir(parents=True)
        (passive / "camera_device.cpp").write_text("int x;\n", encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append(("accepts passive source without HDR", not failures))
        (passive / "camera_device.cpp").write_text(
            "int mode = CONTROL_SCENE_MODE_HDR;\n", encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append((
            "rejects passive scene-mode HDR activation",
            failures == [
                f"{PASSIVE_DIR}/camera_device.cpp enables HDR outside the "
                "dedicated HDR API"],
        ))
        (passive / "camera_device.cpp").write_text(
            'const char* p = "// HDR10";\n', encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append(("rejects quoted HDR token outside the API",
                      bool(failures)))
        (passive / "camera_device.cpp").write_text(
            "// SCENE_MODE_HDR\nint x;\n", encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append(("ignores commented HDR token", not failures))
        (passive / "camera_device.cpp").write_text("int x;\n", encoding="utf-8")
        advanced = camera / (
            "extensions/src/java/androidx/camera/extensions/impl/advanced")
        advanced.mkdir(parents=True)
        (advanced / "AdvancedExtenderCreator.java").write_text(
            "case CameraExtensionCharacteristics.EXTENSION_HDR ->\n"
            "    new HdrAdvancedExtenderImpl();\n",
            encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append(("allows the extension HDR availability wiring",
                      not failures))
        (camera / "tests").mkdir()
        (camera / "tests" / "fixture.cpp").write_text(
            "int mode = SCENE_MODE_HDR;\n", encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append(("ignores test fixtures", not failures))
        (passive / "camera_device.cpp").write_text(
            "long profile = DynamicRangeProfiles.STANDARD;\n",
            encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append(("accepts the STANDARD dynamic range default",
                      not failures))
        (passive / "camera_device.cpp").write_text(
            "long profile = DynamicRangeProfiles . STANDARD;\n",
            encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append(("accepts spaced STANDARD dynamic range default",
                      not failures))
        (passive / "camera_device.cpp").write_text(
            "import android.hardware.camera2.params.DynamicRangeProfiles;\n",
            encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append(("accepts the DynamicRangeProfiles import", not failures))
        (passive / "camera_device.cpp").write_text(
            "long profile = DynamicRangeProfiles.PUBLIC_MAX;\n",
            encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append((
            "rejects an unlisted dynamic range profile member",
            failures == [
                f"{PASSIVE_DIR}/camera_device.cpp enables HDR outside the "
                "dedicated HDR API"],
        ))
        (passive / "camera_device.cpp").write_text(
            "config->setDynamicRangeProfile(DynamicRangeProfiles.STANDARD);\n",
            encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append((
            "rejects a setDynamicRangeProfile call",
            failures == [
                f"{PASSIVE_DIR}/camera_device.cpp enables HDR outside the "
                "dedicated HDR API"],
        ))
        (passive / "camera_device.cpp").write_text(
            "auto profiles = info->getSupportedDynamicRangeProfiles();\n",
            encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append((
            "rejects a supported dynamic range profile query",
            failures == [
                f"{PASSIVE_DIR}/camera_device.cpp enables HDR outside the "
                "dedicated HDR API"],
        ))
        (passive / "camera_device.cpp").write_text("int x;\n", encoding="utf-8")
        advanced.mkdir(parents=True, exist_ok=True)
        (advanced / "Camera2OutputConfigImpl.java").write_text(
            "import android.hardware.camera2.params.DynamicRangeProfiles;\n"
            "class Camera2OutputConfigImpl {\n"
            "    public long getDynamicRangeProfile() {\n"
            "        return DynamicRangeProfiles.STANDARD;\n"
            "    }\n"
            "}\n",
            encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append(("accepts the STANDARD output config default",
                      not failures))
        (advanced / "Camera2OutputConfigImpl.java").write_text(
            "import android.hardware.camera2.params.DynamicRangeProfiles;\n"
            "class Camera2OutputConfigImpl {\n"
            "    public long getDynamicRangeProfile() {\n"
            "        return DynamicRangeProfiles.HDR10;\n"
            "    }\n"
            "}\n",
            encoding="utf-8")
        failures = []
        check_hdr_enablement(root, failures)
        cases.append((
            "rejects an HDR10 output config default",
            failures == [
                f"{CAMERA_DIR}/extensions/src/java/androidx/camera/extensions/"
                "impl/advanced/Camera2OutputConfigImpl.java enables HDR "
                "outside the dedicated HDR API"],
        ))

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for relative in APERTURE_FUSION_FILES:
            target = root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(
                "class Clean { val offsets = intArrayOf(-2, 0, 2) }\n",
                encoding="utf-8",
            )
        failures = []
        check_aperture_hdr_fusion(root, failures)
        cases.append(("accepts clean Aperture fusion sources", not failures))
        dirty = root / APERTURE_FUSION_FILES[2]
        dirty.write_text(
            "val mode = CONTROL_SCENE_MODE_HDR\n", encoding="utf-8")
        failures = []
        check_aperture_hdr_fusion(root, failures)
        cases.append(("rejects scene HDR in Aperture fusion",
                      bool(failures)))
        dirty.write_text(
            "val p = SystemProperties.get(\"persist.x\")\n", encoding="utf-8")
        failures = []
        check_aperture_hdr_fusion(root, failures)
        cases.append(("rejects hidden property in Aperture fusion",
                      bool(failures)))
        dirty.write_text(
            "val e = ExtensionMode.HDR\n", encoding="utf-8")
        failures = []
        check_aperture_hdr_fusion(root, failures)
        cases.append(("rejects extension dependency in Aperture fusion",
                      bool(failures)))
        dirty.unlink()
        failures = []
        check_aperture_hdr_fusion(root, failures)
        cases.append(("rejects missing Aperture fusion source",
                      bool(failures)))

    repo_root = Path(__file__).resolve().parents[5]
    preserved_files = (
        EXISTING_CHECKER, ENGINE_FILE, PROVIDER_FILE, FRAME_PROVIDER_FILE,
        EXTENDER_FILE, EXTENSION_CREATOR,
        EXTENSIONS_DIR + "/src/java/androidx/camera/extensions/impl/advanced/"
        "AdvancedExtenderImpl.java",
    ) + tuple(
        EXTENSIONS_DIR
        + "/src/java/androidx/camera/extensions/impl/advanced/"
        + f"{name}.java"
        for _, name in EXTENSION_AVAILABILITY_PATHS
    )
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp) / "preserved"
        for relative in preserved_files:
            target = base / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(repo_root / relative, target)
        failures = []
        check_preserved_contracts(base, failures)
        cases.append(("accepts preserved routing contracts", not failures))

        mutated = Path(tmp) / "conditional-extension"
        shutil.copytree(base, mutated)
        extender = mutated / EXTENDER_FILE
        text = extender.read_text(encoding="utf-8")
        text = text.replace(
            "        return false;\n    }\n\n    @Override\n"
            "    public void init",
            "        if (cameraId != null) {\n"
            "            return cameraId.isEmpty();\n"
            "        }\n"
            "        return false;\n    }\n\n    @Override\n"
            "    public void init",
            1,
        )
        extender.write_text(text, encoding="utf-8")
        failures = []
        check_preserved_contracts(mutated, failures)
        cases.append(("rejects conditional extension availability", bool(failures)))

        mutated = Path(tmp) / "engine-changed"
        shutil.copytree(base, mutated)
        engine = mutated / ENGINE_FILE
        engine.write_text(
            engine.read_text(encoding="utf-8") + "\n// changed\n",
            encoding="utf-8",
        )
        failures = []
        check_preserved_contracts(mutated, failures)
        cases.append(("rejects changed engine digest", bool(failures)))

        mutated = Path(tmp) / "provider-changed"
        shutil.copytree(base, mutated)
        service = mutated / PROVIDER_FILE
        service.write_text(
            service.read_text(encoding="utf-8").replace(
                "FrameProcessorProvider { null }",
                "FrameProcessorProvider { backend }",
                1,
            ),
            encoding="utf-8",
        )
        failures = []
        check_preserved_contracts(mutated, failures)
        cases.append(("rejects non-null processor provider", bool(failures)))
    failed = 0
    for name, passed in cases:
        print(f"{'PASS' if passed else 'FAIL'} {name}")
        if not passed:
            failed += 1
    if failed:
        print(f"{failed} failed")
        return 1
    print("ALL PASS")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom-root", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return run_self_test()
    if args.rom_root is None:
        parser.error("--rom-root is required unless --self-test is used")
    failures = check_contract(args.rom_root)
    if failures:
        for failure in failures:
            print(f"FAIL {failure}")
        print(f"{len(failures)} failed")
        return 1
    print("PASS passive feature routing contract")
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
