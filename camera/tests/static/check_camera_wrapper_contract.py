#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
# Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
# SPDX-License-Identifier: Apache-2.0

import argparse
import hashlib
import re
import sys
from pathlib import Path

from camera_source_text import strip_comments

WRAPPER_DIR = "hardware/oneplus/camera/wrapper"
WRAPPER_BP = WRAPPER_DIR + "/Android.bp"
WRAPPER_MAP = WRAPPER_DIR + "/camera_wrapper.map.txt"
WRAPPER_SRC = WRAPPER_DIR + "/camera_wrapper.cpp"
LOADER_H = WRAPPER_DIR + "/vendor_module_loader.h"
LOADER_SRC = WRAPPER_DIR + "/vendor_module_loader.cpp"
PASSIVE_BP = "hardware/oneplus/camera/passive/Android.bp"
EXISTING_CHECKER = (
    "hardware/oneplus/camera/tests/static/check_camera_contract.py"
)
EXISTING_CHECKER_SHA256 = (
    "0dd4472560f0f1108c4c60fe8b5a12a30a05945755cf987d81c88f06f58c50bb"
)
SELECTOR_OWNER = (
    "device/oneplus/msm8998-common/prebuilts/oneplus5/Android.bp"
)
PRODUCT_OWNER = (
    "device/oneplus/msm8998-common/configs/oneplus5/vendor-modules.mk"
)
COMMON_MK = "device/oneplus/msm8998-common/common.mk"
STATIC_MODULES = [
    "libopcamera_output_accounting",
    "libopcamera_hal_forwarder",
]
WRAPPER_MODULES = [
    "libopcamera_hal_dumpling",
    "libopcamera_hal_cheeseburger",
]
ALLOWED_SHARED = {"libdl", "liblog"}
ALLOWED_STATIC = {"libopcamera_hal_forwarder"}
ORIGINALS = {
    "dumpling": (
        "vendor/oneplus/msm8998-common/proprietary/vendor/oneplus5/"
        "dumpling/lib/hw/camera.msm8998.so",
        1330168,
        "9372ff57651bb05aa46d3707f35b0fe4cf012157f7fad8c745b1eb3374360d85",
    ),
    "cheeseburger": (
        "vendor/oneplus/msm8998-common/proprietary/vendor/oneplus5/"
        "cheeseburger/lib/hw/camera.msm8998.so",
        1330156,
        "1e50afa573e28cd398700b3783c8b64d315c08048c45e4c7aebc16f769c91c26",
    ),
}

BANNED = [
    ("processing/JNI/Binder linkage",
     r"opcamera-processing|androidx\.camera|libopcamera_processor_jni|"
     r"libopcamera_native_modules|\bdo_|\binit_op_|JNIEnv|jni\.h|"
     r"JNIEXPORT|binder|Binder"),
    ("direct pixel/metadata access",
     r"GraphicBufferMapper|IMapper|gralloc_module_t|->lock\(|sync_wait|"
     r"find_camera_metadata|get_camera_metadata|camera_metadata_ro_entry"),
    ("recursive HAL loading",
     r"hw_get_module|LD_PRELOAD|RTLD_GLOBAL"),
    ("extension enablement",
     r"EXTENSION_MODE_|CameraExtensions|setExtensionMode|enableExtension"),
]

def extract_block(text: str, name: str) -> str:
    marker = f'name: "{name}"'
    index = text.find(marker)
    if index < 0:
        return ""
    brace = text.rfind("{", 0, index)
    if brace < 0:
        return ""
    depth = 0
    in_string = False
    escaped = False
    for position in range(brace, len(text)):
        char = text[position]
        if in_string:
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                in_string = False
            continue
        if char == '"':
            in_string = True
            continue
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return text[brace + 1:position]
    return ""


def exact_list(block: str, key: str, expected: set[str]) -> bool:
    prop = rf"\b{re.escape(key)}\s*:"
    if len(re.findall(prop, block)) != 1:
        return False

    match = re.search(
        rf"{prop}\s*\[([^\[\]]*)\]\s*(?:,|$)",
        block,
    )
    if match is None:
        return False

    body = match.group(1)
    item = r'"[^"\\]+"'
    if re.fullmatch(
        rf"\s*{item}(?:\s*,\s*{item})*\s*,?\s*", body
    ) is None:
        return False

    values = re.findall(r'"([^"\\]+)"', body)
    return len(values) == len(expected) and set(values) == expected


def check_bp(root: Path, failures: list[str]) -> None:
    path = root / WRAPPER_BP
    if not path.is_file():
        failures.append("wrapper Android.bp is missing")
        return
    code = strip_comments(path.read_text(encoding="utf-8"))
    if re.search(r"\b(?:cc_binary|cc_test|cc_prebuilt_library_shared)\b", code):
        failures.append("wrapper Android.bp contains forbidden module types")
    if len(re.findall(r"\bcc_defaults\b", code)) != 1:
        failures.append("wrapper Android.bp must define one defaults block")
    if len(re.findall(r"\bcc_library_shared\b", code)) != 2:
        failures.append("wrapper Android.bp must define exactly two shared libraries")
    defaults = extract_block(code, "opcamera_hal_wrapper_defaults")
    if not defaults:
        failures.append("wrapper defaults block is missing")
    else:
        if "vendor: true" not in defaults:
            failures.append("wrapper defaults must be vendor")
        if 'compile_multilib: "32"' not in defaults:
            failures.append("wrapper defaults must be 32-bit multilib")
        if 'relative_install_path: "hw/opcamera"' not in defaults:
            failures.append("wrapper install path must be hw/opcamera")
        if not exact_list(defaults, "srcs",
                          {"camera_wrapper.cpp", "vendor_module_loader.cpp"}):
            failures.append("wrapper srcs must be the exact approved source list")
        if not exact_list(defaults, "static_libs", ALLOWED_STATIC):
            failures.append("wrapper static_libs must contain only the approved static modules")
        if not exact_list(defaults, "shared_libs", ALLOWED_SHARED):
            failures.append("wrapper shared_libs must contain only libdl and liblog")
        if 'version_script: "camera_wrapper.map.txt"' not in defaults:
            failures.append("wrapper must use camera_wrapper.map.txt")
        if "-fvisibility=hidden" not in defaults:
            failures.append("wrapper must hide non-exported symbols")
        if re.search(r"\b(?:whole_static_libs|jni_libs|ldflags|defaults|stem|"
                     r"installable|prebuilt)\s*:", defaults):
            failures.append("wrapper defaults contain forbidden module properties")
    for module, define in (
        ("libopcamera_hal_dumpling", "OPCAMERA_VARIANT_DUMPLING"),
        ("libopcamera_hal_cheeseburger", "OPCAMERA_VARIANT_CHEESEBURGER"),
    ):
        block = extract_block(code, module)
        if not block:
            failures.append(f"wrapper Android.bp missing module {module}")
            continue
        if not exact_list(block, "defaults",
                          {"opcamera_hal_wrapper_defaults"}):
            failures.append(f"{module} must use only the approved defaults")
        if define not in block:
            failures.append(f"{module} must select its variant define")
        if re.search(
            r"\b(?:srcs|static_libs|whole_static_libs|shared_libs|"
            r"version_script|ldflags|relative_install_path|stem|"
            r"installable|prebuilt|required|compile_multilib)\s*:",
            block,
        ):
            failures.append(f"{module} contains unexpected module properties")


def check_map(root: Path, failures: list[str]) -> None:
    path = root / WRAPPER_MAP
    if not path.is_file():
        failures.append("wrapper version script is missing")
        return
    text = strip_comments(path.read_text(encoding="utf-8"))
    global_section = re.search(r"global\s*:\s*(.*?)\blocal\s*:", text, re.DOTALL)
    if global_section is None or \
       re.sub(r"\s+", "", global_section.group(1)) != "HMI;":
        failures.append("version script must export only HMI")
    if re.search(r"local\s*:\s*\*\s*;", text, re.DOTALL) is None:
        failures.append("version script must hide all other symbols")


def check_sources(root: Path, failures: list[str]) -> None:
    required = [WRAPPER_SRC, LOADER_H, LOADER_SRC]
    for relative in required:
        if not (root / relative).is_file():
            failures.append(f"{relative} is missing")
    if failures:
        return
    wrapper = strip_comments((root / WRAPPER_SRC).read_text(encoding="utf-8"))
    loader = strip_comments((root / LOADER_SRC).read_text(encoding="utf-8"))
    for token in (
        "HAL_MODULE_INFO_SYM",
        "LoadVendorCameraModule",
        "CameraForwarder",
        "OutputAccounting",
        "PublicOpen",
        "PublicOpenLegacy",
        "opcamera-invalid",
        "&AppendCoverageDump",
        "common.dso = nullptr",
        "vendor_module_loader.h",
        "while (offset < count)",
        "EINTR",
    ):
        if token not in wrapper:
            failures.append(f"wrapper source missing required construct {token}")
    for path, code in ((WRAPPER_SRC, wrapper), (LOADER_SRC, loader)):
        for label, pattern in BANNED:
            if re.search(pattern, code):
                failures.append(f"{path} contains banned {label}")
    for token in ("RTLD_NOW", "RTLD_LOCAL", "dladdr", "dlsym",
                  "LoadVendorCameraModule"):
        if token not in loader:
            failures.append(f"loader source missing required construct {token}")
    if "RTLD_NOW | RTLD_LOCAL" not in loader and "RTLD_NOW|RTLD_LOCAL" not in loader:
        failures.append("loader must use RTLD_NOW|RTLD_LOCAL")


def _scan_roots(root: Path):
    for relative in ("device/oneplus", "vendor/oneplus", "hardware/oneplus"):
        base = root / relative
        if base.is_dir():
            yield base


def check_selection(root: Path, failures: list[str]) -> None:
    for scan_root in _scan_roots(root):
        for path in scan_root.rglob("*"):
            if not path.is_file() or path.suffix not in (".mk", ".bp"):
                continue
            if path in (root / PASSIVE_BP, root / WRAPPER_BP):
                continue
            text = strip_comments(path.read_text(encoding="utf-8"))
            for name in STATIC_MODULES:
                if name in text:
                    failures.append(
                        f"{path.relative_to(root)} directly selects static module {name}")
            if path.suffix == ".bp":
                for name in WRAPPER_MODULES:
                    if re.search(rf'name\s*:\s*"{re.escape(name)}"', text):
                        failures.append(
                            f"{path.relative_to(root)} redefines wrapper module {name}")


def check_originals(root: Path, failures: list[str]) -> None:
    owner = root / SELECTOR_OWNER
    owner_code = ""
    if not owner.is_file():
        failures.append(f"selector owner {SELECTOR_OWNER} is missing")
    else:
        owner_code = strip_comments(owner.read_text(encoding="utf-8"))
    for variant, (relative, size, digest) in ORIGINALS.items():
        path = root / relative
        if not path.is_file():
            failures.append(f"original {variant} camera module is missing: {relative}")
        else:
            if path.stat().st_size != size:
                failures.append(f"original {variant} camera module size changed")
            if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
                failures.append(f"original {variant} camera module digest changed")
        if owner_code:
            block = extract_block(
                owner_code, f"oneplus5_{variant}_camera.msm8998")
            if not block:
                failures.append(
                    f"selector owner misses original prebuilt module for {variant}")
            else:
                expected_source = (
                    "//vendor/oneplus/msm8998-common/proprietary/vendor/"
                    f"oneplus5/{variant}:camera.msm8998{{unstripped}}"
                )
                for token in (
                    'stem: "camera.msm8998"',
                    'compile_multilib: "32"',
                    f'relative_install_path: "hw/oneplus/{variant}"',
                    expected_source,
                ):
                    if token not in block:
                        failures.append(
                            f"original prebuilt module {variant} missing {token}")


def check_selectors(root: Path, diagnostic: bool,
                    failures: list[str]) -> None:
    owner = root / SELECTOR_OWNER
    if not owner.is_file():
        failures.append(f"selector owner {SELECTOR_OWNER} is missing")
        owner_code = ""
    else:
        owner_code = strip_comments(owner.read_text(encoding="utf-8"))

    wrapper_bp = root / WRAPPER_BP
    owner_abs = owner.resolve() if owner.exists() else owner
    product_owner = root / PRODUCT_OWNER
    common_mk = root / COMMON_MK
    for scan_root in _scan_roots(root):
        for path in scan_root.rglob("*"):
            if not path.is_file() or path.suffix not in (".mk", ".bp"):
                continue
            if path.resolve() == wrapper_bp.resolve():
                continue
            text = strip_comments(path.read_text(encoding="utf-8"))
            rel = path.relative_to(root)
            if (path.resolve() != owner_abs and
                    re.search(r'installed_location\s*:\s*"[^"]*'
                              r'camera\.msm8998\.so"', text)):
                failures.append(
                    f"{rel} defines an unauthorized camera selector owner")
            if re.search(r'relative_install_path\s*:\s*"hw/opcamera"', text):
                failures.append(
                    f"{rel} installs a duplicate hw/opcamera output")
            if path != product_owner and path.resolve() != owner_abs and \
                    path != common_mk:
                for name in WRAPPER_MODULES:
                    if name in text:
                        failures.append(
                            f"{rel} references wrapper module {name} outside "
                            "the variant product package owner")
            if path.suffix == ".bp":
                for variant in ORIGINALS:
                    stage = f"oneplus5_{variant}_camera.msm8998_stage"
                    if path.resolve() == owner_abs:
                        continue
                    if re.search(rf'name\s*:\s*"{re.escape(stage)}"', text):
                        failures.append(
                            f"{rel} defines a duplicate camera selector {stage}")

    if owner_code:
        for variant in ORIGINALS:
            stage = f"oneplus5_{variant}_camera.msm8998_stage"
            block = extract_block(owner_code, stage)
            if not block:
                failures.append(f"selector owner misses {stage}")
                continue
            if len(re.findall(r'\bname\s*:\s*"', block)) != 1:
                failures.append(f"{stage} contains duplicate module declarations")
            if ('installed_location: "oneplus/'
                    f'{variant}/lib/hw/camera.msm8998.so"') not in block:
                failures.append(f"{stage} installed_location changed")
            if len(re.findall(r'\bsymlink_target\s*:', block)) != 1:
                failures.append(f"{stage} must have one symlink_target")
            match = re.search(r'\bsymlink_target\s*:\s*"([^"]+)"', block)
            wrapper_target = (
                f"/vendor/lib/hw/opcamera/libopcamera_hal_{variant}.so"
            )
            original_target = (
                f"/vendor/lib/hw/oneplus/{variant}/camera.msm8998.so"
            )
            if match is None:
                failures.append(f"{stage} missing symlink_target")
            else:
                if diagnostic and match.group(1) != wrapper_target:
                    failures.append(
                        f"{stage} must target the diagnostic wrapper {variant}")
                if not diagnostic and match.group(1) not in (
                        wrapper_target, original_target):
                    failures.append(f"{stage} targets an unauthorized HAL path")
            original_module = f"oneplus5_{variant}_camera.msm8998"
            if not exact_list(block, "required", {original_module}):
                failures.append(
                    f"{stage} required list must name only {original_module}")

    if common_mk.is_file():
        common_text = strip_comments(common_mk.read_text(encoding="utf-8"))
        for name in WRAPPER_MODULES:
            if name in common_text:
                failures.append(
                    f"{COMMON_MK} must not package wrapper {name}")

    for scan_root in (root / "device/oneplus", root / "vendor/oneplus"):
        if not scan_root.is_dir():
            continue
        for path in scan_root.rglob("*"):
            if not path.is_file():
                continue
            rel = path.relative_to(root)
            if path.suffix != ".rc" and not any(
                    part in ("rootdir", "overlay", "overlays")
                    for part in rel.parts):
                continue
            text = strip_comments(path.read_text(encoding="utf-8", errors="ignore"))
            if re.search(r"libopcamera_hal|hw/opcamera|camera\.msm8998", text):
                failures.append(f"{rel} adds init/overlay intervention")

    if diagnostic:
        if not product_owner.is_file():
            failures.append(f"variant product package owner {PRODUCT_OWNER} is missing")
        else:
            text = strip_comments(product_owner.read_text(encoding="utf-8"))
            expected_block = re.compile(
                r"PRODUCT_PACKAGES\s*\+=\s*\\\s*\n\s*"
                r"libopcamera_hal_dumpling\s*\\\s*\n\s*"
                r"libopcamera_hal_cheeseburger\s*",
            )
            if expected_block.search(text) is None:
                failures.append(
                    "variant product packages must append the two diagnostic "
                    "wrappers in the approved block")
            variable_part = text.split("PRODUCT_PACKAGES += ", 1)[0]
            for name in WRAPPER_MODULES:
                if text.count(name) != 1:
                    failures.append(
                        f"{name} must appear exactly once in variant packages")
                if name in variable_part:
                    failures.append(
                        f"{name} must not be in ONEPLUS5_VARIANT_LIBRARIES")


def check_existing_checker(root: Path, failures: list[str]) -> None:
    path = root / EXISTING_CHECKER
    if not path.is_file():
        failures.append("existing check_camera_contract.py is missing")
        return
    if hashlib.sha256(path.read_bytes()).hexdigest() != EXISTING_CHECKER_SHA256:
        failures.append("existing check_camera_contract.py hash changed")


def check_contract(root: Path, diagnostic: bool = False) -> list[str]:
    failures: list[str] = []
    check_bp(root, failures)
    check_map(root, failures)
    check_sources(root, failures)
    check_selection(root, failures)
    check_originals(root, failures)
    check_selectors(root, diagnostic, failures)
    check_existing_checker(root, failures)
    return failures


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom-root", type=Path)
    parser.add_argument("--diagnostic-selection", action="store_true")
    args = parser.parse_args()
    if args.rom_root is None:
        parser.error("--rom-root is required")
    failures = check_contract(
        args.rom_root, diagnostic=args.diagnostic_selection)
    if failures:
        for failure in failures:
            print(f"FAIL {failure}")
        print(f"{len(failures)} failed")
        return 1
    print("PASS wrapper camera contract")
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
