#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
# Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
# SPDX-License-Identifier: Apache-2.0

"""Static contract for the Aperture -> OpCameraProcessor vendor HDR bridge.

This contract is deliberately split into two trust domains:

* Aperture may only own the capture-only bracket, preference/readiness state
  and UI. It must not load/reference proprietary vendor libraries, call vendor
  symbols, request scene-mode/auto HDR, or perform its own HDR processing.
* OpCameraProcessor owns the vendor symbols and must only call the pinned HDR
  dispatcher/ArcSoft/Visidon allowlist. It must not add private tone-map,
  alignment, weight, blend or fusion math. Until its production engine calls the
  vendor bridge it must stay explicitly unavailable (fail-closed).
"""

import argparse
import re
import sys
import tempfile
from pathlib import Path

from camera_source_text import strip_comments

APERTURE_DIR = "packages/apps/Aperture"
PROCESSOR_DIR = "hardware/oneplus/camera/processor"
AIDL_DIR = PROCESSOR_DIR + "/aidl"

HDR_VENDOR_SYMBOLS = {
    "init_op_hdr_module",
    "do_hdr",
    "init_op_vdhdr_module",
    "do_vdhdr",
    "hdrApiInit",
    "hdrApiParameterDetect",
    "hdrApiProcess",
    "hdrApiUninit",
    "VDHDRGetDefaultParams",
    "VDInitializeHDRWithCores",
    "VDHDR_AddFrame",
    "VDHDR_SetFaceProcessingReferenceFrameMode",
    "VDHDR_Process",
    "VDReleaseHDR",
}
ARC_REQUIRED_SYMBOLS = (
    "hdrApiInit",
    "hdrApiParameterDetect",
    "hdrApiProcess",
    "hdrApiUninit",
)
VD_REQUIRED_SYMBOLS = (
    "VDHDRGetDefaultParams",
    "VDInitializeHDRWithCores",
    "VDHDR_AddFrame",
    "VDHDR_SetFaceProcessingReferenceFrameMode",
    "VDHDR_Process",
    "VDReleaseHDR",
)
DISPATCHER_SYMBOLS = (
    "init_op_hdr_module",
    "do_hdr",
    "init_op_vdhdr_module",
    "do_vdhdr",
)

VENDOR_SYMBOL_PATTERN = re.compile(
    r"\b(do_hdr|do_vdhdr|init_op_hdr_module|init_op_vdhdr_module|"
    r"hdrApi[A-Za-z0-9_]*|VDHDR[A-Za-z0-9_]*|VDInitialize[A-Za-z0-9_]*|"
    r"VDRelease[A-Za-z0-9_]*)\b"
)
# Library/file names naturally contain the library prefix, not a vendor API.
VENDOR_SYMBOL_ALLOWED_NAME_FRAGMENTS = {"VDHDRAPI"}

APERTURE_BANNED = (
    (
        "residual application-owned HDR fusion/native wiring",
        r"\bHdrFusionPolicy\b|\bHdrFusion\b|\bHdrBurstPolicy\b|"
        r"\bHdrProcessingConfig\b|\bHdrBracketPipeline\b|"
        r"\bHdrBurstCollector\b|\bHdrCamera2Session\b|"
        r"\bHdrPhotoSession\b|\bHdrPhotoRequest\b|"
        r"\bHdrPhotoCaptureHandler\b|\bHdrPreviewRestoration\b|"
        r"hdr_fusion_|libaperturehdr",
    ),
    (
        "direct vendor library/symbol access",
        r"libarcsoft_hdr_denoise_api|libVDHDRAPI|"
        r"libopcamera_native_modules|libopcamera_native_modules\.so|"
        r"System\.loadLibrary|android_dlopen_ext|\bdlopen\b|"
        r"\bdo_hdr\b|\bdo_vdhdr\b|\binit_op_hdr_module\b|"
        r"\binit_op_vdhdr_module\b|\bhdrApi[A-Za-z0-9_]*\b|"
        r"\bVDHDR[A-Za-z0-9_]*\b|\bVDInitializeHDRWithCores\b|"
        r"\bVDReleaseHDR\b",
    ),
    (
        "scene-mode/AutoHDR request",
        r"SCENE_MODE_HDR|CONTROL_SCENE_MODE_HDR|"
        r"CONTROL_SCENE_MODE\s*[=,.(]\s*18\b|"
        r"enable_AutoHDR|AutoHdrScene|"
        r"org\.oneplus\.camera2\.parameters\.AutoHDR",
    ),
)

OWN_PROCESSING_MATH = re.compile(
    r"\b(tone.?map|gamma|weight.?map|align.?image|image.?align|"
    r"blend|fusion|fuseFrames|hdrFuse)\b",
    re.IGNORECASE,
)

APERTURE_TEXT_SUFFIXES = {
    ".kt", ".java", ".xml", ".bp", ".pro", ".kts", ".gradle",
    ".cpp", ".cc", ".c", ".h", ".aidl",
}
PROCESSOR_TEXT_SUFFIXES = {".h", ".hpp", ".cpp", ".cc", ".c", ".kt", ".java", ".aidl"}
PROCESSOR_SKIP_PARTS = {"build", ".gradle", ".git", "__pycache__"}

APERTURE_REQUIRED_FILES = (
    APERTURE_DIR
    + "/app/src/main/java/org/lineageos/aperture/models/PhotoHdrReadinessPolicy.kt",
    APERTURE_DIR
    + "/app/src/main/java/org/lineageos/aperture/models/HdrCapturePolicy.kt",
    APERTURE_DIR
    + "/app/src/main/java/org/lineageos/aperture/models/HdrCaptureState.kt",
    APERTURE_DIR
    + "/app/src/main/java/org/lineageos/aperture/utils/HdrBracketCaptureSession.kt",
    APERTURE_DIR
    + "/app/src/main/java/org/lineageos/aperture/utils/HdrCaptureController.kt",
    APERTURE_DIR
    + "/app/src/main/java/org/lineageos/aperture/viewmodels/CameraViewModel.kt",
    APERTURE_DIR
    + "/app/src/main/java/org/lineageos/aperture/repositories/PreferencesRepository.kt",
    APERTURE_DIR + "/app/src/main/res/values/strings.xml",
    APERTURE_DIR + "/app/src/main/res/layout/activity_camera.xml",
)

HANDSHAKE_FIELDS = (
    "feature",
    "cameraId",
    "width",
    "height",
    "format",
    "blobSha256",
)


def _is_under_tests(path: Path, base: Path) -> bool:
    return "tests" in path.relative_to(base).parts


def _read_code(path: Path) -> str:
    return strip_comments(path.read_text(encoding="utf-8", errors="replace"))


def _aperture_files(root: Path):
    base = root / APERTURE_DIR
    if not base.is_dir():
        return
    for path in sorted(base.rglob("*")):
        if not path.is_file():
            continue
        if path.suffix not in APERTURE_TEXT_SUFFIXES and path.name != "Makefile":
            continue
        relative = path.relative_to(base).parts
        if any(part in {".git", ".gradle", "build", "__pycache__"}
               for part in relative):
            continue
        yield path


def check_aperture_residuals(root: Path, failures: list[str]) -> None:
    for path in _aperture_files(root):
        code = _read_code(path)
        relative = path.relative_to(root).as_posix()
        for name, pattern in APERTURE_BANNED:
            if re.search(pattern, code):
                failures.append(f"{relative} contains forbidden {name}")


def check_aperture_processing(root: Path, failures: list[str]) -> None:
    base = root / APERTURE_DIR / "app/src/main/java"
    if not base.is_dir():
        return
    for path in sorted(base.rglob("*.kt")):
        name = path.name
        if not (name.startswith("Hdr") or name.startswith("PhotoHdr")):
            continue
        code = _read_code(path)
        relative = path.relative_to(root).as_posix()
        match = OWN_PROCESSING_MATH.search(code)
        if match:
            failures.append(
                f"{relative} contains forbidden own HDR processing math: "
                f"{match.group(0)}")


def check_aperture_readiness(root: Path, failures: list[str]) -> None:
    for relative in APERTURE_REQUIRED_FILES:
        if not (root / relative).is_file():
            failures.append(f"{relative} is missing")

    policy_path = root / APERTURE_REQUIRED_FILES[0]
    if policy_path.is_file():
        code = _read_code(policy_path)
        for field in HANDSHAKE_FIELDS:
            if not re.search(rf"\b{re.escape(field)}\b", code):
                failures.append(
                    f"{policy_path.relative_to(root)} missing handshake field "
                    f"{field}")
        for name in ("isReady", "effectiveRequested",
                     "migrationVersionAfterUiShown"):
            if name not in code:
                failures.append(
                    f"{policy_path.relative_to(root)} missing policy method "
                    f"{name}")

    prefs = root / APERTURE_REQUIRED_FILES[6]
    if prefs.is_file():
        code = _read_code(prefs)
        for key in ("use_photo_hdr", "pref_migration_version"):
            if f'key = "{key}"' not in code:
                failures.append(
                    f"{prefs.relative_to(root)} missing preference key {key}")

    viewmodel = root / APERTURE_REQUIRED_FILES[5]
    if viewmodel.is_file():
        code = _read_code(viewmodel)
        for token in (
            "PhotoHdrReadinessPolicy.isReady",
            "PhotoHdrReadinessPolicy.effectiveRequested",
            "photoHdrUiState",
            "vendorHdrCapability",
        ):
            if token not in code:
                failures.append(
                    f"{viewmodel.relative_to(root)} missing readiness gate "
                    f"{token}")
        if "MutableStateFlow<VendorHdrCapability?>(null)" not in code:
            failures.append(
                f"{viewmodel.relative_to(root)} vendor HDR must default to "
                "unavailable (null capability)")

    strings = root / APERTURE_REQUIRED_FILES[7]
    if strings.is_file():
        text = strings.read_text(encoding="utf-8")
        for name in ("photo_hdr_on_description", "photo_hdr_off_description"):
            match = re.search(
                rf'<string name="{name}">(.*?)</string>', text, re.DOTALL)
            if match is None:
                failures.append(
                    f"{strings.relative_to(root)} missing {name}")
            elif re.search(r"fusion", match.group(1), re.IGNORECASE):
                failures.append(
                    f"{strings.relative_to(root)} {name} still mentions "
                    "application fusion")

    layout = root / APERTURE_REQUIRED_FILES[8]
    if layout.is_file():
        text = layout.read_text(encoding="utf-8")
        if "hdrPreviewSurface" in text:
            failures.append(
                f"{layout.relative_to(root)} still contains HDR preview "
                "surface")

    capture = (
        root / APERTURE_DIR
        / "app/src/main/java/org/lineageos/aperture/utils/HdrBracketCaptureSession.kt"
    )
    if capture.is_file():
        code = _read_code(capture)
        for token in ("ImageReader", "YUV_420_888"):
            if token not in code:
                failures.append(
                    f"{capture.relative_to(root)} missing capture-only token "
                    f"{token}")

    # Authorized integration points: processor capability query, request
    # construction, submission, saving and the fail-closed processor link.
    required_integration = {
        "app/src/main/java/org/lineageos/aperture/utils/"
        "VendorHdrCapabilityRepository.kt": ("HdrCapabilityClient", "query"),
        "app/src/main/java/org/lineageos/aperture/utils/"
        "HdrProcessingCoordinator.kt": ("ProcessingSessionClient", "awaitReleased"),
        "app/src/main/java/org/lineageos/aperture/utils/HdrPhotoSaver.kt":
            ("compressToJpeg", "ExifInterface"),
        "app/src/main/java/org/lineageos/aperture/utils/HdrCaptureSupport.kt":
            ("HdrCapturePolicy.plan", "openCamera"),
    }
    for relative, tokens in required_integration.items():
        path = root / APERTURE_DIR / relative
        if not path.is_file():
            failures.append(f"{path.relative_to(root)} is missing")
            continue
        code = _read_code(path)
        for token in tokens:
            if token not in code:
                failures.append(
                    f"{path.relative_to(root)} missing integration token {token}")

    bp = root / APERTURE_DIR / "app/Android.bp"
    if bp.is_file() and "opcamera-processor-client" not in bp.read_text(
            encoding="utf-8", errors="replace"):
        failures.append(
            f"{bp.relative_to(root)} missing opcamera-processor-client dependency")

    processor_variant = {
        PROCESSOR_DIR + "/jni/opcamera_hdr_engine.h":
            ("HdrDeviceVariant", "IsQualifiedHdrRecord",
             "HdrCandidateRecords", "read_device_variant"),
        PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp":
            ("ro.vendor.oneplus.variant", "ro.vendor.oneplus.variant_status",
             "strcmp(status, \"ok\")", "HdrDeviceVariant::Dumpling",
             "HdrDeviceVariant::Cheeseburger",
             "MakeCandidate(HdrDeviceVariant::Cheeseburger",
             "record.variant != runtime_variant",
             "if (!IsQualifiedHdrRecord(record, runtime_variant))",
             "persist.camera.ashdr.debug",
             "pre_wrapper",
             "input_delta",
             "rear_snapshot",
             "buffer_identity",
             "output_y_exact",
             "CaptureHdrProbe(",
             "CompareOriginalHdrLuma(",
             "LogLumaComparison(role, \"pre_wrapper\"",
             "input_ownership",
             "scratch_result",
             "alloc_scratch(",
             "free_scratch(",
             "IsQualifiedHdrRecord"),
    }
    for relative, tokens in processor_variant.items():
        path = root / relative
        if not path.is_file():
            failures.append(f"{path.relative_to(root)} is missing")
            continue
        code = _read_code(path)
        for token in tokens:
            if token not in code:
                failures.append(
                    f"{path.relative_to(root)} missing device-variant token "
                    f"{token}")


def check_processor_vendor_symbols(root: Path, failures: list[str]) -> None:
    base = root / PROCESSOR_DIR
    if not base.is_dir():
        failures.append(f"{PROCESSOR_DIR} is missing")
        return
    production_texts: list[tuple[Path, str]] = []
    all_texts: list[tuple[Path, str]] = []
    for path in sorted(base.rglob("*")):
        if not path.is_file():
            continue
        relative_parts = path.relative_to(base).parts
        if any(part in PROCESSOR_SKIP_PARTS for part in relative_parts):
            continue
        if path.suffix not in PROCESSOR_TEXT_SUFFIXES:
            continue
        code = _read_code(path)
        all_texts.append((path, code))
        if not _is_under_tests(path, base):
            production_texts.append((path, code))
        for match in VENDOR_SYMBOL_PATTERN.finditer(code):
            symbol = match.group(1)
            if symbol in VENDOR_SYMBOL_ALLOWED_NAME_FRAGMENTS:
                continue
            if symbol not in HDR_VENDOR_SYMBOLS:
                failures.append(
                    f"{path.relative_to(root)} uses non-allowlisted HDR vendor "
                    f"symbol {symbol}")
        if not _is_under_tests(path, base):
            processing = OWN_PROCESSING_MATH.search(code)
            if processing:
                failures.append(
                    f"{path.relative_to(root)} contains forbidden own HDR "
                    f"processing math: {processing.group(0)}")

    combined_production = "\n".join(code for _, code in production_texts)
    for symbol in DISPATCHER_SYMBOLS:
        if symbol not in combined_production:
            failures.append(
                f"{PROCESSOR_DIR} production code missing required HDR "
                f"vendor dispatcher symbol {symbol}")
    combined_all = "\n".join(code for _, code in all_texts)
    for symbol in ARC_REQUIRED_SYMBOLS + VD_REQUIRED_SYMBOLS:
        if symbol not in combined_all:
            failures.append(
                f"{PROCESSOR_DIR} vendor HDR fixture missing required symbol "
                f"{symbol}")

    engine = base / "jni/opcamera_frame_engine.cpp"
    if not engine.is_file():
        failures.append(f"{engine.relative_to(root)} is missing")
    else:
        code = _read_code(engine)
        calls_vendor = any(
            match.group(1) in HDR_VENDOR_SYMBOLS
            for match in VENDOR_SYMBOL_PATTERN.finditer(code))
        if "kUnavailableEngine" not in code and not calls_vendor:
            failures.append(
                f"{engine.relative_to(root)} is not fail-closed and does "
                "not call an allowlisted vendor HDR symbol")


def check_contract(root: Path) -> list[str]:
    failures: list[str] = []
    check_aperture_residuals(root, failures)
    check_aperture_processing(root, failures)
    check_aperture_readiness(root, failures)
    check_processor_vendor_symbols(root, failures)
    return failures


def _write(root: Path, relative: str, text: str = "") -> None:
    target = root / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text, encoding="utf-8")


def _clean_fixture(root: Path) -> None:
    policy = (
        "package org.lineageos.aperture.models\n"
        "data class VendorHdrCapability(val feature: String, "
        "val cameraId: String, val width: Int, val height: Int, "
        "val format: String, val blobSha256: String)\n"
        "internal object PhotoHdrReadinessPolicy {\n"
        " fun isReady(capability: VendorHdrCapability?, cameraId: String): Boolean = false\n"
        " fun effectiveRequested(stored: Boolean, uiAvailable: Boolean, "
        "migrationVersion: Int): Boolean = false\n"
        " fun migrationVersionAfterUiShown(currentVersion: Int, uiAvailable: Boolean): Int = 0\n"
        "}\n"
    )
    _write(root, APERTURE_REQUIRED_FILES[0], policy)
    _write(root, APERTURE_REQUIRED_FILES[1],
           "internal object HdrCapturePolicy { const val OUTPUT_FORMAT = \"YUV_420_888\" }\n")
    _write(root, APERTURE_REQUIRED_FILES[2], "enum class HdrCapturePhase { IDLE }\n")
    _write(root, APERTURE_REQUIRED_FILES[3],
           "internal class HdrBracketCaptureSession { "
           "val format = \"YUV_420_888\"; val reader = ImageReader() }\n")
    _write(root, APERTURE_REQUIRED_FILES[4],
           "internal class HdrCaptureController\n")
    _write(
        root,
        APERTURE_REQUIRED_FILES[5],
        "val vendorHdrCapability = MutableStateFlow<VendorHdrCapability?>(null)\n"
        "val photoHdrUiState = combine(vendorHdrCapability) { }\n"
        "fun ready() = PhotoHdrReadinessPolicy.isReady(vendorHdrCapability.value, \"0\")\n"
        "fun selected() = PhotoHdrReadinessPolicy.effectiveRequested(true, true, 1)\n",
    )
    _write(
        root,
        APERTURE_REQUIRED_FILES[6],
        'val usePhotoHdr = primitivePreference(key = "use_photo_hdr", defaultValue = false)\n'
        'val prefMigrationVersion = primitivePreference(key = "pref_migration_version", defaultValue = 0)\n',
    )
    _write(
        root,
        APERTURE_REQUIRED_FILES[7],
        '<resources><string name="photo_hdr_on_description">Vendor HDR enabled.</string>'
        '<string name="photo_hdr_off_description">Vendor HDR disabled.</string></resources>\n',
    )
    _write(root, APERTURE_REQUIRED_FILES[8], "<layout />\n")
    _write(
        root,
        APERTURE_DIR + "/app/Android.bp",
        'static_libs: ["opcamera-processor-client"],\n',
    )
    _write(
        root,
        APERTURE_DIR + "/app/src/main/java/org/lineageos/aperture/utils/"
        "VendorHdrCapabilityRepository.kt",
        'val a = "HdrCapabilityClient"; val b = "query"\n',
    )
    _write(
        root,
        APERTURE_DIR + "/app/src/main/java/org/lineageos/aperture/utils/"
        "HdrProcessingCoordinator.kt",
        'val a = "ProcessingSessionClient"; val b = "awaitReleased"\n',
    )
    _write(
        root,
        APERTURE_DIR + "/app/src/main/java/org/lineageos/aperture/utils/"
        "HdrPhotoSaver.kt",
        'val a = "compressToJpeg"; val b = "ExifInterface"\n',
    )
    _write(
        root,
        APERTURE_DIR + "/app/src/main/java/org/lineageos/aperture/utils/"
        "HdrCaptureSupport.kt",
        'val a = "HdrCapturePolicy.plan"; val b = "openCamera"\n',
    )
    _write(
        root,
        PROCESSOR_DIR + "/jni/opcamera_hdr_engine.h",
        "enum class HdrDeviceVariant { Unknown, Dumpling, Cheeseburger };\n"
        "struct HdrQualificationRecord { HdrDeviceVariant variant; };\n"
        "struct HdrEngineOps { HdrDeviceVariant (*read_device_variant)(void*); };\n"
        "bool IsQualifiedHdrRecord(const HdrQualificationRecord&, HdrDeviceVariant);\n"
        "const HdrQualificationRecord* HdrCandidateRecords();\n",
    )
    _write(
        root,
        PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp",
        'const char* a = "ro.vendor.oneplus.variant";\n'
        'const char* b = "ro.vendor.oneplus.variant_status";\n'
        'bool ok() { return strcmp(status, "ok") == 0; }\n'
        'const char* c = "HdrDeviceVariant::Dumpling";\n'
        'const char* d = "HdrDeviceVariant::Cheeseburger";\n'
        'const char* e = "IsQualifiedHdrRecord";\n'
        'const char* f = "MakeCandidate(HdrDeviceVariant::Cheeseburger";\n'
        'const char* g = "record.variant != runtime_variant";\n'
        'const char* h = "if (!IsQualifiedHdrRecord(record, runtime_variant))";\n'
        'const char* i = "persist.camera.ashdr.debug";\n'
        'const char* j = "pre_wrapper";\n'
        'const char* k = "input_delta";\n'
        'const char* l = "rear_snapshot";\n'
        'const char* m = "buffer_identity";\n'
        'const char* n = "output_y_exact";\n'
        'const char* o = "input_ownership";\n'
        'const char* p = "scratch_result";\n'
        'void diagCheck() { CaptureHdrProbe(); CompareOriginalHdrLuma(); '
        'LogLumaComparison(role, "pre_wrapper", stats); '
        'ops_.alloc_scratch(ctx_, 1); ops_.free_scratch(ctx_, 0); }\n',
    )
    _write(
        root,
        PROCESSOR_DIR + "/jni/opcamera_loader.cpp",
        'const char* a = "init_op_hdr_module";\n'
        'const char* b = "do_hdr";\n'
        'const char* c = "init_op_vdhdr_module";\n'
        'const char* d = "do_vdhdr";\n',
    )
    _write(
        root,
        PROCESSOR_DIR + "/jni/opcamera_frame_engine.cpp",
        "const EngineOps &ProductionEngineOps() { return kUnavailableEngine; }\n",
    )
    _write(
        root,
        PROCESSOR_DIR + "/tests/hdr/hdr_vendor.h",
        "const char* kSymbols[] = {\n"
        + "".join(f'  "{s}",\n' for s in ARC_REQUIRED_SYMBOLS + VD_REQUIRED_SYMBOLS)
        + "};\n",
    )


def run_self_test(verbose: bool = True) -> bool:
    cases: list[tuple[str, bool]] = []

    def case(name: str, mutate) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _clean_fixture(root)
            mutate(root)
            cases.append((name, bool(check_contract(root))))

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        _clean_fixture(root)
        cases.append(("accepts clean capture-only bridge contract",
                      not check_contract(root)))

    def add_old_file(root: Path) -> None:
        _write(root, APERTURE_DIR
               + "/app/src/main/java/org/lineageos/aperture/utils/HdrFusion.kt",
               "internal object HdrFusion\n")

    def add_scene18(root: Path) -> None:
        _write(root, APERTURE_DIR
               + "/app/src/main/java/org/lineageos/aperture/CameraActivity.kt",
               "val mode = CONTROL_SCENE_MODE_HDR\n")

    def add_auto_hdr(root: Path) -> None:
        _write(root, APERTURE_REQUIRED_FILES[5],
               (root / APERTURE_REQUIRED_FILES[5]).read_text(encoding="utf-8")
               + 'val key = "org.oneplus.camera2.parameters.enable_AutoHDR"\n')

    def add_vendor_access(root: Path) -> None:
        _write(root, APERTURE_DIR
               + "/app/src/main/java/org/lineageos/aperture/Test.kt",
               'fun x() = System.loadLibrary("VDHDR")\n')

    def add_own_math(root: Path) -> None:
        _write(root, APERTURE_DIR
               + "/app/src/main/java/org/lineageos/aperture/utils/HdrProcessingX.kt",
               "fun blend(a: Int, b: Int) = a + b\n")

    def remove_handshake_field(root: Path) -> None:
        path = root / APERTURE_REQUIRED_FILES[0]
        path.write_text(
            path.read_text(encoding="utf-8").replace("blobSha256", "hash"),
            encoding="utf-8",
        )

    def remove_migration_key(root: Path) -> None:
        path = root / APERTURE_REQUIRED_FILES[6]
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                "pref_migration_version", "other_key"),
            encoding="utf-8",
        )

    def add_fusion_string(root: Path) -> None:
        path = root / APERTURE_REQUIRED_FILES[7]
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                "Vendor HDR enabled.", "Photo HDR fusion enabled."),
            encoding="utf-8",
        )

    def add_unknown_processor_symbol(root: Path) -> None:
        _write(root, PROCESSOR_DIR + "/jni/opcamera_extra.cpp",
               'const char* x = "hdrApiPrivateBlend";\n')

    def add_processor_math(root: Path) -> None:
        _write(root, PROCESSOR_DIR + "/jni/opcamera_extra.cpp",
               "int f(int a, int b) { return a + b; } int gamma(int x) { return x; }\n")

    def remove_dispatcher_symbol(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_loader.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace('"do_vdhdr"', '"nope"'),
            encoding="utf-8",
        )

    def non_fail_closed_engine(root: Path) -> None:
        _write(root, PROCESSOR_DIR + "/jni/opcamera_frame_engine.cpp",
               "const EngineOps &ProductionEngineOps() { return CustomEngine(); }\n")

    def remove_engine(root: Path) -> None:
        (root / (PROCESSOR_DIR + "/jni/opcamera_frame_engine.cpp")).unlink()

    case("rejects residual fusion file", add_old_file)
    case("rejects scene-mode HDR request", add_scene18)
    case("rejects AutoHDR key", add_auto_hdr)
    case("rejects direct vendor library access", add_vendor_access)
    case("rejects own processing math", add_own_math)
    case("rejects missing readiness handshake field", remove_handshake_field)
    case("rejects missing migration preference key", remove_migration_key)
    case("rejects fusion wording in HDR strings", add_fusion_string)
    case("rejects non-allowlisted processor symbol", add_unknown_processor_symbol)
    case("rejects own processor processing math", add_processor_math)
    def remove_variant_check(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'ro.vendor.oneplus.variant_status', 'other.property'),
            encoding="utf-8",
        )

    def remove_ashdr_debug_gate(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'persist.camera.ashdr.debug', 'other.property'),
            encoding="utf-8",
        )

    def remove_pre_wrapper_provenance(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'pre_wrapper', 'post_wrapper'),
            encoding="utf-8",
        )

    def remove_snapshot_capture(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'CaptureHdrProbe(', 'OtherProbe('),
            encoding="utf-8",
        )

    def remove_original_comparison(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'CompareOriginalHdrLuma(', 'OtherComparison('),
            encoding="utf-8",
        )

    def remove_luma_pre_wrapper_provenance(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'LogLumaComparison(role, "pre_wrapper"',
                'LogLumaComparison(role, "post_wrapper"'),
            encoding="utf-8",
        )

    def remove_input_ownership(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'input_ownership', 'other_log'),
            encoding="utf-8",
        )

    def remove_scratch_alloc(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'alloc_scratch(', 'malloc('),
            encoding="utf-8",
        )

    def remove_cheeseburger_record(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'MakeCandidate(HdrDeviceVariant::Cheeseburger',
                'MakeCandidate(HdrDeviceVariant::Unknown'),
            encoding="utf-8",
        )

    def bypass_open_qualification(root: Path) -> None:
        path = root / (PROCESSOR_DIR + "/jni/opcamera_hdr_engine.cpp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'if (!IsQualifiedHdrRecord(record, runtime_variant))',
                'if (false)'),
            encoding="utf-8",
        )

    def remove_processor_client(root: Path) -> None:
        path = root / (APERTURE_DIR + "/app/Android.bp")
        path.write_text(
            path.read_text(encoding="utf-8").replace(
                'opcamera-processor-client', 'other-client'),
            encoding="utf-8",
        )

    case("rejects missing dispatcher vendor symbol", remove_dispatcher_symbol)
    case("rejects missing variant status check", remove_variant_check)
    case("rejects missing ashdr debug gate", remove_ashdr_debug_gate)
    case("rejects missing pre-wrapper provenance",
         remove_pre_wrapper_provenance)
    case("rejects missing snapshot capture", remove_snapshot_capture)
    case("rejects missing original comparison", remove_original_comparison)
    case("rejects missing original luma provenance",
         remove_luma_pre_wrapper_provenance)
    case("rejects missing input ownership", remove_input_ownership)
    case("rejects missing scratch allocator", remove_scratch_alloc)
    case("rejects missing Cheeseburger candidate record",
         remove_cheeseburger_record)
    case("rejects Open bypassing qualification predicate",
         bypass_open_qualification)
    case("rejects missing processor client link", remove_processor_client)
    case("rejects non-fail-closed engine without vendor call",
         non_fail_closed_engine)
    case("rejects missing production engine", remove_engine)

    failed = 0
    for name, passed in cases:
        if verbose:
            print(f"{'PASS' if passed else 'FAIL'} {name}")
        if not passed:
            failed += 1
    if verbose:
        if failed:
            print(f"{failed} failed")
        else:
            print("ALL PASS")
    return failed == 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom-root", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return 0 if run_self_test() else 1
    if args.rom_root is None:
        parser.error("--rom-root is required unless --self-test is used")
    failures = check_contract(args.rom_root)
    if failures:
        for failure in failures:
            print(f"FAIL {failure}")
        print(f"{len(failures)} failed")
        return 1
    print("PASS OpCameraProcessor HDR bridge contract")
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
