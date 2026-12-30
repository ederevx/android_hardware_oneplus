#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
# Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
# SPDX-License-Identifier: Apache-2.0

import argparse
import hashlib
import os
import re
import shutil
import struct
import sys
import tempfile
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
ALLOWED_ELF_NEEDED = {
    "liblog.so", "libc++.so", "libc.so", "libm.so", "libdl.so",
}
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
EXPECTED_WRAPPER_NAMES = [
    "libopcamera_hal_cheeseburger.so",
    "libopcamera_hal_dumpling.so",
]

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
    ("process-wide SIGPIPE policy",
     r"signal\s*\(\s*SIGPIPE|sigaction\s*\(\s*SIGPIPE"),
]

ELF_HEADER = struct.Struct("<16sHHIIIIIHHHHHH")
ELF_SECTION = struct.Struct("<10I")
ELF_SYMBOL = struct.Struct("<IIIBBH")
ELF_DYNAMIC = struct.Struct("<II")
ELF_DYN_SYMTAB = 11
ELF_DYNAMIC_SECTION = 6
ELF_STRTAB = 3
DT_NEEDED = 1
DT_SONAME = 14
STB_GLOBAL = 1
STT_OBJECT = 1
STV_DEFAULT = 0


class ElfError(ValueError):
    pass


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
        "WriteCoverageLine",
        "while (offset < count)",
        "EINTR",
        "SIGPIPE",
        "pthread_sigmask",
        "SIG_BLOCK",
        "sigpending",
        "EPIPE",
        "sigtimedwait",
        "SIG_UNBLOCK",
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


def _cstring(data: bytes, offset: int) -> str:
    if offset < 0 or offset >= len(data):
        raise ElfError("string table offset out of range")
    end = data.find(b"\0", offset)
    if end < 0:
        raise ElfError("unterminated string table entry")
    try:
        return data[offset:end].decode("utf-8")
    except UnicodeDecodeError as error:
        raise ElfError("non-UTF-8 string table entry") from error


def parse_wrapper_elf(path: Path) -> dict:
    data = path.read_bytes()
    if len(data) < 16:
        raise ElfError("file is too short")
    if data[:4] != b"\x7fELF":
        raise ElfError("not an ELF file")
    if data[4] != 1:
        raise ElfError("class is not ELF32")
    if data[5] != 1:
        raise ElfError("data encoding is not little-endian")
    if len(data) < 52:
        raise ElfError("ELF header is truncated")
    (_, e_type, e_machine, _, _, _, e_shoff, _, _, _, _,
     e_shentsize, e_shnum, e_shstrndx) = ELF_HEADER.unpack_from(data, 0)
    if e_type != 3:
        raise ElfError("type is not DYN")
    if e_machine != 40:
        raise ElfError("machine is not ARM")
    if e_shentsize != 40 or e_shoff == 0 or e_shnum == 0:
        raise ElfError("section table is missing or invalid")
    sections = []
    for index in range(e_shnum):
        offset = e_shoff + index * e_shentsize
        if offset + 40 > len(data):
            raise ElfError("section header is truncated")
        sections.append(ELF_SECTION.unpack_from(data, offset))
    if e_shstrndx >= len(sections):
        raise ElfError("section name table index is invalid")
    shstr = sections[e_shstrndx]
    if shstr[4] + shstr[5] > len(data):
        raise ElfError("section name table is truncated")
    names = [_cstring(data[shstr[4]:shstr[4] + shstr[5]], sh[0])
             for sh in sections]

    def section_data(index: int) -> bytes:
        if index < 0 or index >= len(sections):
            raise ElfError("section index is invalid")
        header = sections[index]
        if header[4] + header[5] > len(data):
            raise ElfError("section data is truncated")
        return data[header[4]:header[4] + header[5]]

    def find_section(name: str) -> int | None:
        return names.index(name) if name in names else None

    dynstr_index = find_section(".dynstr")
    dynsym_index = find_section(".dynsym")
    dynamic_index = find_section(".dynamic")
    if dynsym_index is None or dynamic_index is None:
        raise ElfError("dynamic symbol or dynamic section is missing")
    if dynstr_index is None:
        dynstr_index = sections[dynsym_index][6]
    if sections[dynstr_index][1] != ELF_STRTAB:
        raise ElfError("dynamic string table is invalid")
    dynstr = section_data(dynstr_index)

    dynsym_data = section_data(dynsym_index)
    entsize = sections[dynsym_index][9] or ELF_SYMBOL.size
    if entsize != ELF_SYMBOL.size or len(dynsym_data) % entsize != 0:
        raise ElfError("dynamic symbol table has invalid layout")
    defined = []
    for offset in range(0, len(dynsym_data), entsize):
        st_name, _, _, st_info, st_other, st_shndx = \
            ELF_SYMBOL.unpack_from(dynsym_data, offset)
        name = _cstring(dynstr, st_name) if st_name else ""
        if name and st_shndx != 0:
            defined.append((
                name,
                st_info >> 4,
                st_other & 3,
                st_info & 0xf,
            ))

    dynamic_data = section_data(dynamic_index)
    dyn_entsize = sections[dynamic_index][9] or ELF_DYNAMIC.size
    if dyn_entsize != ELF_DYNAMIC.size or len(dynamic_data) % dyn_entsize != 0:
        raise ElfError("dynamic section has invalid layout")
    needed = []
    soname = None
    for offset in range(0, len(dynamic_data), dyn_entsize):
        tag, value = ELF_DYNAMIC.unpack_from(dynamic_data, offset)
        if tag == 0:
            break
        if tag == DT_NEEDED:
            needed.append(_cstring(dynstr, value))
        elif tag == DT_SONAME:
            soname = _cstring(dynstr, value)
    return {
        "defined": defined,
        "needed": needed,
        "soname": soname,
    }


def check_wrapper_elf(path: Path, variant: str,
                      failures: list[str]) -> None:
    if not path.is_file():
        failures.append(f"wrapper ELF missing: {path}")
        return
    try:
        info = parse_wrapper_elf(path)
    except (ElfError, OSError) as error:
        failures.append(f"wrapper ELF {path} is invalid: {error}")
        return
    expected_soname = f"libopcamera_hal_{variant}.so"
    if info["soname"] != expected_soname:
        failures.append(
            f"wrapper ELF {path} SONAME mismatch: {info['soname']!r}")
    for needed in info["needed"]:
        if needed not in ALLOWED_ELF_NEEDED:
            failures.append(
                f"wrapper ELF {path} has disallowed NEEDED {needed}")
    hmi = [entry for entry in info["defined"] if entry[0] == "HMI"]
    if not hmi:
        failures.append(f"wrapper ELF {path} does not define HMI")
    elif len(hmi) != 1:
        failures.append(f"wrapper ELF {path} has duplicate HMI definitions")
    else:
        _, bind, visibility, symbol_type = hmi[0]
        if bind != STB_GLOBAL or visibility != STV_DEFAULT:
            failures.append(
                f"wrapper ELF {path} HMI is not a default-visible global")
        if symbol_type != STT_OBJECT:
            failures.append(f"wrapper ELF {path} HMI is not an object")
    public = [entry[0] for entry in info["defined"]
              if entry[1] in (STB_GLOBAL, 2)]
    extras = sorted({name for name in public if name != "HMI"})
    if extras:
        failures.append(
            f"wrapper ELF {path} exports additional public symbols: "
            + ", ".join(extras))
    if public.count("HMI") != 1:
        failures.append(f"wrapper ELF {path} must export only HMI")


def check_product_out(product_out: Path, failures: list[str]) -> None:
    if not product_out.is_dir():
        failures.append(f"product output {product_out} is missing")
        return
    vendor = product_out / "vendor"
    if not vendor.is_dir():
        vendor = product_out
    wrapper_dir = vendor / "lib/hw/opcamera"
    if not wrapper_dir.is_dir():
        failures.append(f"installed wrapper directory is missing: {wrapper_dir}")
        return
    found = sorted(path.name for path in wrapper_dir.iterdir())
    if found != EXPECTED_WRAPPER_NAMES:
        failures.append(
            "installed hw/opcamera directory entries differ from the two wrappers: "
            + ", ".join(found))
    for variant in ("dumpling", "cheeseburger"):
        wrapper = wrapper_dir / f"libopcamera_hal_{variant}.so"
        check_wrapper_elf(wrapper, variant, failures)
        selector = (
            vendor / f"oneplus/{variant}/lib/hw/camera.msm8998.so"
        )
        expected_target = (
            f"/vendor/lib/hw/opcamera/libopcamera_hal_{variant}.so"
        )
        if not selector.is_symlink():
            failures.append(f"installed selector is not a symlink: {selector}")
        else:
            target = os.readlink(selector)
            if target != expected_target:
                failures.append(
                    f"installed selector {selector} points to {target}")
            relative = (
                target[len("/vendor/"):]
                if target.startswith("/vendor/") else target.lstrip("/")
            )
            resolved = vendor / relative
            if not resolved.is_file() or resolved.resolve() != wrapper.resolve():
                failures.append(
                    f"installed selector {selector} does not resolve under "
                    "the product vendor root to its wrapper")
        original_relative, size, digest = ORIGINALS[variant]
        original = vendor / f"lib/hw/oneplus/{variant}/camera.msm8998.so"
        if not original.is_file():
            failures.append(f"installed original camera module missing: {original}")
        else:
            if original.stat().st_size != size:
                failures.append(f"installed original {variant} size changed")
            if hashlib.sha256(original.read_bytes()).hexdigest() != digest:
                failures.append(f"installed original {variant} digest changed")
    known_originals = {
        Path(f"lib/hw/oneplus/{variant}/camera.msm8998.so")
        for variant in ORIGINALS
    }
    known_selectors = {
        Path(f"oneplus/{variant}/lib/hw/camera.msm8998.so")
        for variant in ORIGINALS
    }
    for path in vendor.rglob("camera.msm8998.so"):
        rel = path.relative_to(vendor)
        if rel in known_originals:
            continue
        if rel in known_selectors:
            if not path.is_symlink():
                failures.append(f"installed selector is not a symlink: {path}")
            continue
        failures.append(f"duplicate or unexpected installed camera output: {path}")


def check_existing_checker(root: Path, failures: list[str]) -> None:
    path = root / EXISTING_CHECKER
    if not path.is_file():
        failures.append("existing check_camera_contract.py is missing")
        return
    if hashlib.sha256(path.read_bytes()).hexdigest() != EXISTING_CHECKER_SHA256:
        failures.append("existing check_camera_contract.py hash changed")


def check_contract(root: Path, diagnostic: bool = False,
                   product_out: Path | None = None,
                   wrapper_dir: Path | None = None) -> list[str]:
    failures: list[str] = []
    check_bp(root, failures)
    check_map(root, failures)
    check_sources(root, failures)
    check_selection(root, failures)
    check_originals(root, failures)
    check_selectors(root, diagnostic, failures)
    check_existing_checker(root, failures)
    if wrapper_dir is not None:
        for variant in ("dumpling", "cheeseburger"):
            check_wrapper_elf(
                wrapper_dir / f"libopcamera_hal_{variant}.so",
                variant, failures,
            )
    if product_out is not None:
        check_product_out(product_out, failures)
    return failures


def build_fixture(temp_root: Path, source_script: Path) -> Path:
    fixture = temp_root / "fixture"
    repo_root = source_script.resolve().parents[5]
    for relative in (
        WRAPPER_BP, WRAPPER_MAP, WRAPPER_SRC, LOADER_H, LOADER_SRC,
        EXISTING_CHECKER,
    ):
        target = fixture / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(repo_root / relative, target)
    owner = fixture / SELECTOR_OWNER
    owner.parent.mkdir(parents=True, exist_ok=True)
    owner.write_text(
        "cc_prebuilt_library_shared {\n"
        '    name: "oneplus5_cheeseburger_camera.msm8998",\n'
        '    stem: "camera.msm8998",\n'
        '    compile_multilib: "32",\n'
        '    relative_install_path: "hw/oneplus/cheeseburger",\n'
        "    target: {\n"
        "        android_arm: {\n"
        '            srcs: ["//vendor/oneplus/msm8998-common/proprietary/vendor/'
        'oneplus5/cheeseburger:camera.msm8998{unstripped}"],\n'
        "        },\n"
        "    },\n"
        "}\n\n"
        'install_symlink {\n'
        '    name: "oneplus5_cheeseburger_camera.msm8998_stage",\n'
        '    installed_location: "oneplus/cheeseburger/lib/hw/camera.msm8998.so",\n'
        '    symlink_target: "/vendor/lib/hw/opcamera/libopcamera_hal_cheeseburger.so",\n'
        '    required: ["oneplus5_cheeseburger_camera.msm8998"],\n'
        "}\n\n"
        "cc_prebuilt_library_shared {\n"
        '    name: "oneplus5_dumpling_camera.msm8998",\n'
        '    stem: "camera.msm8998",\n'
        '    compile_multilib: "32",\n'
        '    relative_install_path: "hw/oneplus/dumpling",\n'
        "    target: {\n"
        "        android_arm: {\n"
        '            srcs: ["//vendor/oneplus/msm8998-common/proprietary/vendor/'
        'oneplus5/dumpling:camera.msm8998{unstripped}"],\n'
        "        },\n"
        "    },\n"
        "}\n\n"
        'install_symlink {\n'
        '    name: "oneplus5_dumpling_camera.msm8998_stage",\n'
        '    installed_location: "oneplus/dumpling/lib/hw/camera.msm8998.so",\n'
        '    symlink_target: "/vendor/lib/hw/opcamera/libopcamera_hal_dumpling.so",\n'
        '    required: ["oneplus5_dumpling_camera.msm8998"],\n'
        "}\n",
        encoding="utf-8",
    )
    product_owner = fixture / PRODUCT_OWNER
    product_owner.parent.mkdir(parents=True, exist_ok=True)
    product_owner.write_text(
        "ONEPLUS5_VARIANT_LIBRARIES := \\\n"
        "    oneplus5_cheeseburger_camera.msm8998 \\\n"
        "    oneplus5_dumpling_camera.msm8998\n\n"
        "PRODUCT_PACKAGES += \\\n"
        "    $(ONEPLUS5_VARIANT_LIBRARIES) \\\n"
        "    $(addsuffix _stage,$(ONEPLUS5_VARIANT_LIBRARIES))\n\n"
        "PRODUCT_PACKAGES += \\\n"
        "    libopcamera_hal_dumpling \\\n"
        "    libopcamera_hal_cheeseburger\n",
        encoding="utf-8",
    )
    common = fixture / COMMON_MK
    common.parent.mkdir(parents=True, exist_ok=True)
    common.write_text("PRODUCT_PACKAGES += OpCameraProcessor\n", encoding="utf-8")
    for relative, _, _ in ORIGINALS.values():
        target = fixture / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.symlink_to(repo_root / relative)
    return fixture


def build_elf32(path: Path, soname: str, needed: list[str],
                exports: list[tuple[str, int, int, int]],
                machine: int = 40) -> None:
    dynstr = bytearray(b"\0")

    def add_string(value: str) -> int:
        offset = len(dynstr)
        dynstr.extend(value.encode("utf-8") + b"\0")
        return offset

    needed_offsets = [add_string(name) for name in needed]
    soname_offset = add_string(soname)
    symbol_entries = [bytes(ELF_SYMBOL.size)]
    for name, bind, visibility, symbol_type in exports:
        symbol_entries.append(ELF_SYMBOL.pack(
            add_string(name), 0x1000, 4,
            (bind << 4) | (symbol_type & 0xf),
            visibility, 1,
        ))
    dynamic_entries = [ELF_DYNAMIC.pack(DT_NEEDED, offset)
                       for offset in needed_offsets]
    dynamic_entries.append(ELF_DYNAMIC.pack(DT_SONAME, soname_offset))
    dynamic_entries.append(ELF_DYNAMIC.pack(0, 0))
    shstr = bytearray(b"\0")
    sh_names = []
    for name in (".dynstr", ".dynsym", ".dynamic", ".shstrtab"):
        sh_names.append(len(shstr))
        shstr.extend(name.encode("utf-8") + b"\0")
    layout = bytearray(52)

    def align() -> None:
        while len(layout) % 4:
            layout.append(0)

    align()
    dynstr_offset = len(layout)
    layout.extend(dynstr)
    align()
    dynsym_offset = len(layout)
    layout.extend(b"".join(symbol_entries))
    align()
    dynamic_offset = len(layout)
    layout.extend(b"".join(dynamic_entries))
    align()
    shstr_offset = len(layout)
    layout.extend(shstr)
    align()
    shoff = len(layout)
    sections = [
        bytes(40),
        ELF_SECTION.pack(sh_names[0], ELF_STRTAB, 2, 0, dynstr_offset,
                         len(dynstr), 0, 0, 1, 0),
        ELF_SECTION.pack(sh_names[1], ELF_DYN_SYMTAB, 2, 0, dynsym_offset,
                         ELF_SYMBOL.size * len(symbol_entries), 1, 1, 4,
                         ELF_SYMBOL.size),
        ELF_SECTION.pack(sh_names[2], ELF_DYNAMIC_SECTION, 2, 0,
                         dynamic_offset,
                         ELF_DYNAMIC.size * len(dynamic_entries), 1, 0, 4,
                         ELF_DYNAMIC.size),
        ELF_SECTION.pack(sh_names[3], ELF_STRTAB, 0, 0, shstr_offset,
                         len(shstr), 0, 0, 1, 0),
    ]
    layout.extend(b"".join(sections))
    ident = b"\x7fELF" + bytes([1, 1, 1, 0]) + bytes(8)
    header = ELF_HEADER.pack(
        ident, 3, machine, 1, 0, 0, shoff, 0, 52, 0, 0, 40, len(sections), 4,
    )
    layout[:52] = header
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(layout)


def build_product_fixture(temp_root: Path, source_script: Path) -> Path:
    repo_root = source_script.resolve().parents[5]
    product = temp_root / "product"
    vendor = product / "vendor"
    wrapper_dir = vendor / "lib/hw/opcamera"
    wrapper_dir.mkdir(parents=True, exist_ok=True)
    for variant in ("dumpling", "cheeseburger"):
        build_elf32(
            wrapper_dir / f"libopcamera_hal_{variant}.so",
            f"libopcamera_hal_{variant}.so",
            ["liblog.so", "libc++.so", "libc.so", "libm.so", "libdl.so"],
            [("HMI", STB_GLOBAL, STV_DEFAULT, STT_OBJECT)],
        )
        selector = vendor / f"oneplus/{variant}/lib/hw/camera.msm8998.so"
        selector.parent.mkdir(parents=True, exist_ok=True)
        selector.symlink_to(
            f"/vendor/lib/hw/opcamera/libopcamera_hal_{variant}.so")
        original = (
            vendor / f"lib/hw/oneplus/{variant}/camera.msm8998.so"
        )
        original.parent.mkdir(parents=True, exist_ok=True)
        relative = ORIGINALS[variant][0]
        original.symlink_to(repo_root / relative)
    return product


def run_self_test() -> int:
    script = Path(__file__).resolve()
    cases: list[tuple[str, bool]] = []
    with tempfile.TemporaryDirectory() as tmp:
        base = build_fixture(Path(tmp), script)
        cases.append(("accepts the valid wrapper contract fixture",
                      not check_contract(base, diagnostic=True)))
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
                      strip_comments("int/**/do_op();") == "int do_op();"))

        def mutation_case(name: str, mutate) -> None:
            target = Path(tmp) / ("case-" + str(len(cases)))
            shutil.copytree(base, target, symlinks=True)
            mutate(target)
            cases.append((name, bool(check_contract(target, diagnostic=True))))

        def replace(target: Path, relative: str, old: str, new: str) -> None:
            path = target / relative
            path.write_text(path.read_text(encoding="utf-8").replace(old, new, 1),
                            encoding="utf-8")

        mutation_case(
            "rejects an extra wrapper shared dependency",
            lambda t: replace(t, WRAPPER_BP, '"liblog",', '"liblog", "libbinder",'),
        )
        mutation_case(
            "rejects direct accounting static dependency",
            lambda t: replace(
                t, WRAPPER_BP,
                'static_libs: ["libopcamera_hal_forwarder"],',
                'static_libs: ["libopcamera_hal_forwarder", '
                '"libopcamera_output_accounting"],',
            ),
        )
        mutation_case(
            "rejects extra static dependency",
            lambda t: replace(
                t, WRAPPER_BP,
                'static_libs: ["libopcamera_hal_forwarder"],',
                'static_libs: ["libopcamera_hal_forwarder", "libextra"],',
            ),
        )
        mutation_case(
            "rejects concatenated static dependency",
            lambda t: replace(
                t, WRAPPER_BP,
                'static_libs: ["libopcamera_hal_forwarder"],',
                'static_libs: ["libopcamera_hal_forwarder"] + '
                '["libextra"],',
            ),
        )
        mutation_case(
            "rejects variable static dependency",
            lambda t: (
                replace(
                    t, WRAPPER_BP, "cc_defaults {",
                    'extra_dep = "libopcamera_output_accounting"\n\n'
                    "cc_defaults {",
                ),
                replace(
                    t, WRAPPER_BP,
                    'static_libs: ["libopcamera_hal_forwarder"],',
                    'static_libs: ["libopcamera_hal_forwarder", extra_dep],',
                ),
            ),
        )
        mutation_case(
            "rejects concatenated variant defaults",
            lambda t: replace(
                t, WRAPPER_BP,
                'defaults: ["opcamera_hal_wrapper_defaults"],',
                'defaults: ["opcamera_hal_wrapper_defaults"] + '
                '["extra_defaults"],',
            ),
        )
        mutation_case(
            "rejects product selection of a static module",
            lambda t: (t / "device/oneplus").mkdir(parents=True, exist_ok=True) or
            (t / "device/oneplus/common.mk").write_text(
                "PRODUCT_PACKAGES += libopcamera_hal_forwarder\n",
                encoding="utf-8"),
        )
        mutation_case(
            "rejects exporting a second symbol",
            lambda t: replace(t, WRAPPER_MAP, "HMI;", "HMI;\n        extra;"),
        )
        mutation_case(
            "rejects RTLD_GLOBAL loading",
            lambda t: replace(t, LOADER_SRC, "RTLD_LOCAL", "RTLD_GLOBAL"),
        )
        mutation_case(
            "rejects missing SIGPIPE block",
            lambda t: replace(t, WRAPPER_SRC, "pthread_sigmask(SIG_BLOCK",
                              "pthread_sigmask(SIG_UNBLOCK"),
        )
        mutation_case(
            "rejects missing SIGPIPE consume",
            lambda t: replace(t, WRAPPER_SRC, "errno == EPIPE", "errno == EIO"),
        )
        mutation_case(
            "rejects missing signal mask restoration",
            lambda t: replace(
                t, WRAPPER_SRC,
                "::pthread_sigmask(SIG_UNBLOCK, &pipe_set, nullptr);",
                ";",
            ),
        )
        mutation_case(
            "rejects process-wide SIGPIPE disposition",
            lambda t: replace(t, WRAPPER_SRC, "void WriteCoverageLine",
                              "void ProcessPolicy() { signal(SIGPIPE, SIG_IGN); }\n"
                              "void WriteCoverageLine"),
        )
        mutation_case(
            "rejects JNI linkage in wrapper",
            lambda t: replace(t, WRAPPER_SRC, "OutputAccounting",
                              "JNIEnv; OutputAccounting"),
        )
        mutation_case(
            "rejects a missing public failure id",
            lambda t: replace(t, WRAPPER_SRC, "opcamera-invalid", "camera"),
        )
        mutation_case(
            "rejects tampered existing checker",
            lambda t: (t / EXISTING_CHECKER).write_text(
                (t / EXISTING_CHECKER).read_text(encoding="utf-8") + "\n# tampered\n",
                encoding="utf-8"),
        )
        mutation_case(
            "rejects a swapped selector target",
            lambda t: replace(
                t, SELECTOR_OWNER,
                'symlink_target: "/vendor/lib/hw/opcamera/'
                'libopcamera_hal_cheeseburger.so"',
                'symlink_target: "/vendor/lib/hw/opcamera/'
                'libopcamera_hal_dumpling.so"',
            ),
        )
        mutation_case(
            "rejects an unauthorized selector owner",
            lambda t: (
                (t / "device/oneplus/msm8998-common/prebuilts/other").mkdir(
                    parents=True, exist_ok=True) or
                (t / "device/oneplus/msm8998-common/prebuilts/other/Android.bp")
                .write_text(
                    'install_symlink {\n'
                    '    name: "other_stage",\n'
                    '    installed_location: "oneplus/dumpling/lib/hw/'
                    'camera.msm8998.so",\n'
                    '    symlink_target: "/vendor/lib/hw/opcamera/'
                    'libopcamera_hal_dumpling.so",\n'
                    '}\n', encoding="utf-8")
            ),
        )
        mutation_case(
            "rejects wrapper packaging outside the variant owner",
            lambda t: (t / COMMON_MK).write_text(
                (t / COMMON_MK).read_text(encoding="utf-8")
                + "PRODUCT_PACKAGES += libopcamera_hal_dumpling\n",
                encoding="utf-8"),
        )
        mutation_case(
            "rejects an unauthorized product owner",
            lambda t: (t / PRODUCT_OWNER).write_text(
                (t / PRODUCT_OWNER).read_text(encoding="utf-8")
                + "PRODUCT_PACKAGES += libopcamera_hal_dumpling\n",
                encoding="utf-8"),
        )
        def original_mutation(t: Path) -> None:
            path = t / ORIGINALS["dumpling"][0]
            path.unlink()
            path.write_bytes(b"replaced original")
        mutation_case("rejects a modified original digest", original_mutation)
        mutation_case(
            "rejects duplicate installed output",
            lambda t: (
                (t / "device/oneplus/msm8998-common/prebuilts/oneplus5/dup.bp")
                .write_text(
                    'cc_library_shared {\n'
                    '    name: "duplicate_camera",\n'
                    '    relative_install_path: "hw/opcamera",\n'
                    '}\n', encoding="utf-8")
            ),
        )
        mutation_case(
            "rejects init/overlay intervention",
            lambda t: (
                (t / "device/oneplus/msm8998-common/rootdir/etc").mkdir(
                    parents=True, exist_ok=True) or
                (t / "device/oneplus/msm8998-common/rootdir/etc/init.test.rc")
                .write_text("on boot\n    setprop x libopcamera_hal_dumpling\n",
                            encoding="utf-8")
            ),
        )
        mutation_case(
            "rejects forbidden token inside quoted // string",
            lambda t: replace(
                t, WRAPPER_SRC, "using opcamera::OutputAccounting;",
                'using opcamera::OutputAccounting;\nstatic const char* p = '
                '"// JNIEnv";'),
        )
        mutation_case(
            "rejects forbidden token inside quoted /* */ string",
            lambda t: replace(
                t, WRAPPER_SRC, "using opcamera::OutputAccounting;",
                'using opcamera::OutputAccounting;\nstatic const char* p = '
                '"/* JNIEnv */";'),
        )
        mutation_case(
            "rejects forbidden declaration after comments",
            lambda t: replace(
                t, WRAPPER_SRC, "using opcamera::OutputAccounting;",
                "// comment\n/* block */\nstatic const char* p = JNIEnv;\n"
                "using opcamera::OutputAccounting;"),
        )
        mutation_case(
            "rejects forbidden declaration split by block comment",
            lambda t: replace(
                t, WRAPPER_SRC, "using opcamera::OutputAccounting;",
                "int/**/do_op();\nusing opcamera::OutputAccounting;"),
        )
        mutation_case(
            "rejects wrapper package reference in hardware/oneplus",
            lambda t: (
                (t / "hardware/oneplus").mkdir(parents=True, exist_ok=True) or
                (t / "hardware/oneplus/other.mk").write_text(
                    "PRODUCT_PACKAGES += libopcamera_hal_dumpling\n",
                    encoding="utf-8")
            ),
        )
        mutation_case(
            "rejects wrapper module redefinition",
            lambda t: (
                (t / "hardware/oneplus").mkdir(parents=True, exist_ok=True) or
                (t / "hardware/oneplus/dup.bp").write_text(
                    'cc_library_shared { name: "libopcamera_hal_dumpling" }\n',
                    encoding="utf-8")
            ),
        )
        comments_only = Path(tmp) / "comments-only"
        shutil.copytree(base, comments_only, symlinks=True)
        replace(
            comments_only, WRAPPER_SRC,
            "using opcamera::OutputAccounting;",
            "// JNIEnv dlopen\nusing opcamera::OutputAccounting;")
        cases.append(("ignores forbidden words in real comments",
                      not check_contract(comments_only, diagnostic=True)))

        elf_dir = Path(tmp) / "elf"
        build_elf32(
            elf_dir / "good.so", "libopcamera_hal_dumpling.so",
            ["liblog.so", "libc.so"],
            [("HMI", STB_GLOBAL, STV_DEFAULT, STT_OBJECT)],
        )
        failures: list[str] = []
        check_wrapper_elf(elf_dir / "good.so", "dumpling", failures)
        cases.append(("accepts a valid synthetic wrapper ELF", not failures))
        build_elf32(
            elf_dir / "wrong_arch.so", "libopcamera_hal_dumpling.so",
            ["liblog.so"], [("HMI", STB_GLOBAL, STV_DEFAULT, STT_OBJECT)],
            machine=3,
        )
        failures = []
        check_wrapper_elf(elf_dir / "wrong_arch.so", "dumpling", failures)
        cases.append(("rejects wrong ELF architecture", bool(failures)))
        build_elf32(
            elf_dir / "hidden_hmi.so", "libopcamera_hal_dumpling.so",
            ["liblog.so"], [("HMI", STB_GLOBAL, 2, STT_OBJECT)],
        )
        failures = []
        check_wrapper_elf(elf_dir / "hidden_hmi.so", "dumpling", failures)
        cases.append(("rejects non-default HMI visibility", bool(failures)))
        build_elf32(
            elf_dir / "extra_export.so", "libopcamera_hal_dumpling.so",
            ["liblog.so"],
            [("HMI", STB_GLOBAL, STV_DEFAULT, STT_OBJECT),
             ("extra", STB_GLOBAL, STV_DEFAULT, STT_OBJECT)],
        )
        failures = []
        check_wrapper_elf(elf_dir / "extra_export.so", "dumpling", failures)
        cases.append(("rejects additional public export", bool(failures)))
        build_elf32(
            elf_dir / "soname_collision.so", "libopcamera_hal_dumpling.so",
            ["liblog.so"], [("HMI", STB_GLOBAL, STV_DEFAULT, STT_OBJECT)],
        )
        failures = []
        check_wrapper_elf(elf_dir / "soname_collision.so", "cheeseburger", failures)
        cases.append(("rejects SONAME collision", bool(failures)))
        build_elf32(
            elf_dir / "proprietary_needed.so",
            "libopcamera_hal_dumpling.so",
            ["camera.msm8998.so"],
            [("HMI", STB_GLOBAL, STV_DEFAULT, STT_OBJECT)],
        )
        failures = []
        check_wrapper_elf(elf_dir / "proprietary_needed.so", "dumpling", failures)
        cases.append(("rejects proprietary HAL dependency", bool(failures)))

        product = build_product_fixture(Path(tmp), script)
        failures = []
        check_product_out(product, failures)
        cases.append(("accepts valid product output fixture", not failures))
        swapped = Path(tmp) / "product-swapped"
        shutil.copytree(product, swapped, symlinks=True)
        selector = swapped / "vendor/oneplus/dumpling/lib/hw/camera.msm8998.so"
        selector.unlink()
        selector.symlink_to("/vendor/lib/hw/opcamera/libopcamera_hal_cheeseburger.so")
        failures = []
        check_product_out(swapped, failures)
        cases.append(("rejects swapped installed selector", bool(failures)))
        duplicate = Path(tmp) / "product-duplicate"
        shutil.copytree(product, duplicate, symlinks=True)
        (duplicate / "vendor/lib/hw/opcamera/libopcamera_hal_extra.so").write_bytes(
            b"x")
        failures = []
        check_product_out(duplicate, failures)
        cases.append(("rejects duplicate installed wrapper output", bool(failures)))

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


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom-root", type=Path)
    parser.add_argument("--diagnostic-selection", action="store_true")
    parser.add_argument("--product-out", type=Path)
    parser.add_argument("--wrapper-dir", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return run_self_test()
    if args.rom_root is None and args.product_out is None and \
            args.wrapper_dir is None:
        parser.error("--rom-root, --product-out, or --wrapper-dir is required")
    failures: list[str] = []
    if args.rom_root is not None:
        failures.extend(check_contract(
            args.rom_root,
            diagnostic=args.diagnostic_selection,
            wrapper_dir=args.wrapper_dir,
        ))
    else:
        if args.wrapper_dir is not None:
            for variant in ("dumpling", "cheeseburger"):
                check_wrapper_elf(
                    args.wrapper_dir / f"libopcamera_hal_{variant}.so",
                    variant, failures,
                )
        if args.product_out is not None:
            check_product_out(args.product_out, failures)
    if args.product_out is not None and args.rom_root is not None:
        check_product_out(args.product_out, failures)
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
