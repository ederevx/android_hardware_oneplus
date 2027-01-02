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

PASSIVE_BP = "hardware/oneplus/camera/passive/Android.bp"
PASSIVE_DIR = "hardware/oneplus/camera/passive"
WRAPPER_BP = "hardware/oneplus/camera/wrapper/Android.bp"
EXISTING_CHECKER = "hardware/oneplus/camera/tests/static/check_camera_contract.py"
EXISTING_CHECKER_SHA256 = "9aae5e67f694ffc5a528431b4833862d5d187a4d6ac219e76d59d5e89d50c068"

ACCOUNTING_SRCS = ["output_accounting.cpp"]
FORWARDER_SRCS = [
    "camera_callbacks.cpp",
    "camera_device.cpp",
    "camera_module.cpp",
]
MODULE_NAMES = ["libopcamera_output_accounting", "libopcamera_hal_forwarder"]
DEVICE_OPS = [
    "initialize",
    "configure_streams",
    "register_stream_buffers",
    "construct_default_request_settings",
    "process_capture_request",
    "get_metadata_vendor_tag_ops",
    "dump",
    "flush",
    "signal_stream_flush",
    "is_reconfiguration_required",
]
BANNED = [
    ("HAL entry point", r"HAL_MODULE_INFO_SYM|hw_get_module"),
    ("dynamic loading", r"dlfcn|\bdl(?:open|sym|error|addr)\b"),
    ("Binder/JNI", r"binder|Binder|JNIEnv|jni\.h|JNIEXPORT"),
    ("mapper/gralloc/fences",
     r"IMapper|GraphicBufferMapper|gralloc_module_t|->lock\(|sync_wait|"
     r"<android/sync\.h>|release_fence|acquire_fence|\.buffer\b|->buffer\b"),
    ("metadata reads",
     r"find_camera_metadata|get_camera_metadata|camera_metadata_ro_entry"),
    ("dotfix", r"dotfix"),
    ("threads", r"std::thread|pthread_create"),
    ("logging", r"ALOG|__android_log|printf"),
    ("heap", r"\bnew\b|(?<!= )\bdelete\b|malloc|calloc|realloc"),
    ("G2n/extension linkage",
     r"opcamera-processing|androidx\.camera|libopcamera_processor_jni|"
     r"libopcamera_native_modules|\bdo_|\binit_op_"),
]
BANNED_HAL_PATH = re.compile(r"/vendor/lib/hw|\blib/hw\b|camera\.msm8998|camera\.[a-z0-9_]+")
PROCESS_SIGNAL_POLICY = re.compile(
    r"\b(?:signal|sigaction|sigprocmask|pthread_kill|raise|kill|sigqueue|"
    r"sigwait|sigwaitinfo)\s*\("
)


def extract_module_block(text: str, name: str) -> str:
    marker = f'name: "{name}"'
    index = text.find(marker)
    if index < 0:
        return ""
    brace = text.rfind("{", 0, index)
    if brace < 0:
        return ""
    depth = 0
    for position in range(brace, len(text)):
        if text[position] == "{":
            depth += 1
        elif text[position] == "}":
            depth -= 1
            if depth == 0:
                return text[brace + 1:position]
    return ""


def exact_srcs(block: str, expected: list[str]) -> bool:
    if re.search(r"\b(?:defaults|generated_sources)\s*:", block):
        return False
    if len(re.findall(r"\bsrcs\s*:", block)) != 1:
        return False
    values = r"\s*,\s*".join(re.escape(f'"{value}"') for value in expected)
    return re.search(
        r"\bsrcs\s*:\s*\[\s*" + values + r"\s*,?\s*\]\s*(?:,|$)",
        block,
    ) is not None


def check_bp(bp_text: str, failures: list[str]) -> None:
    code = strip_comments(bp_text)
    if re.search(r"\b(?:cc_library_shared|cc_binary|cc_test|cc_prebuilt_library_shared)\b", code):
        failures.append("passive Android.bp must contain only static library modules")
    if len(re.findall(r"\bcc_library_static\b", code)) != 2:
        failures.append("passive Android.bp must define exactly two static library modules")
    for name in MODULE_NAMES:
        block = extract_module_block(code, name)
        if not block:
            failures.append(f"passive Android.bp missing module {name}")
            continue
        if "vendor: true" not in block:
            failures.append(f"{name} must be a vendor module")
        if 'compile_multilib: "32"' not in block:
            failures.append(f"{name} must be 32-bit multilib")
        if re.search(
            r"\b(?:defaults|generated_sources|shared_libs|ldflags|"
            r"relative_install_path|stem|prebuilt)\s*:",
            block,
        ):
            failures.append(f"{name} contains forbidden module properties")
        if name == "libopcamera_output_accounting":
            if not exact_srcs(block, ACCOUNTING_SRCS):
                failures.append("output accounting srcs are not the exact source list")
            if re.search(r"\b(?:static_libs|whole_static_libs)\s*:", block):
                failures.append(
                    "output accounting must not depend on static libraries")
        else:
            if not exact_srcs(block, FORWARDER_SRCS):
                failures.append("hal forwarder srcs are not the exact source list")
            if re.search(r"\bstatic_libs\s*:", block):
                failures.append("hal forwarder must not use static_libs directly")
            if re.search(
                r'\bwhole_static_libs\s*:\s*\[\s*"libopcamera_output_accounting"\s*,?\s*\]\s*(?:,|$)',
                block,
            ) is None:
                failures.append(
                    "hal forwarder whole-links only libopcamera_output_accounting")
            if len(re.findall(r"\bwhole_static_libs\s*:", block)) != 1:
                failures.append(
                    "hal forwarder has duplicate whole_static_libs keys")


def check_product_selection(root: Path, failures: list[str]) -> None:
    hardware_root = root / "hardware/oneplus"
    for path in hardware_root.rglob("Android.bp"):
        if path == root / PASSIVE_BP or path == root / WRAPPER_BP:
            continue
        text = path.read_text(encoding="utf-8")
        for name in MODULE_NAMES:
            if name in text:
                failures.append(f"{path.relative_to(root)} references unselected module {name}")
    device_root = root / "device/oneplus"
    if device_root.is_dir():
        for path in device_root.rglob("*"):
            if not path.is_file() or path.suffix not in (".mk", ".bp"):
                continue
            text = path.read_text(encoding="utf-8")
            for name in MODULE_NAMES:
                if name in text:
                    failures.append(f"{path.relative_to(root)} references unselected module {name}")


def brace_depth(text: str, index: int) -> int:
    depth = 0
    for char in text[:index]:
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
    return depth


def extract_method_block(text: str, signature: str) -> str:
    index = text.find(signature)
    if index < 0:
        return ""
    brace = text.find("{", index)
    if brace < 0:
        return ""
    depth = 0
    for position in range(brace, len(text)):
        if text[position] == "{":
            depth += 1
        elif text[position] == "}":
            depth -= 1
            if depth == 0:
                return text[index:position + 1]
    return ""


def check_sources(root: Path, failures: list[str]) -> None:
    passive_root = root / PASSIVE_DIR
    production_files = [
        path for path in sorted(passive_root.rglob("*"))
        if path.is_file() and path.suffix in (".h", ".cpp") and
        "tests" not in path.relative_to(passive_root).parts
    ]
    if not production_files:
        failures.append("passive production sources are missing")
        return
    for path in production_files:
        code = strip_comments(path.read_text(encoding="utf-8"))
        relative = path.relative_to(root)
        for label, pattern in BANNED:
            if re.search(pattern, code):
                failures.append(f"{relative} contains banned {label} construct")
        if PROCESS_SIGNAL_POLICY.search(code):
            failures.append(
                f"{relative} contains process-wide or external signal policy"
            )
    bp_text = (root / PASSIVE_BP).read_text(encoding="utf-8")
    if BANNED_HAL_PATH.search(strip_comments(bp_text)):
        failures.append("passive Android.bp contains a public HAL path or module name")
    for path in production_files:
        if BANNED_HAL_PATH.search(strip_comments(path.read_text(encoding="utf-8"))):
            failures.append(f"{path.relative_to(root)} contains a public HAL path or module name")


def check_structure(root: Path, failures: list[str]) -> None:
    header = (
        root / PASSIVE_DIR / "include/opcamera/camera_forwarder.h"
    ).read_text(encoding="utf-8")
    accounting_header = (
        root / PASSIVE_DIR / "include/opcamera/output_accounting.h"
    ).read_text(encoding="utf-8")
    if "is_always_lock_free" not in accounting_header:
        failures.append("output_accounting.h missing lock-free static assertion")
    required_header = (
        "offsetof(CallbackShim, ops) == 0",
        "offsetof(DeviceSlot, device) == 0",
        "offsetof(ForwarderState, module) == 0",
        "CallbackShim shims[kMaxCallbackShims]",
        "std::atomic<uint32_t> gate",
    )
    for token in required_header:
        if token not in header:
            failures.append(f"camera_forwarder.h missing layout guard {token}")
    if re.search(r"\bCallbackShim\s+callbacks\s*\{", header):
        failures.append("DeviceSlot embeds a reusable CallbackShim")
    device_code = strip_comments(
        (root / PASSIVE_DIR / "camera_device.cpp").read_text(encoding="utf-8")
    )
    configure_code = extract_method_block(
        device_code, "int ConfigureStreamsTrampoline("
    )
    request_code = extract_method_block(
        device_code, "int ProcessCaptureRequestTrampoline("
    )
    configure_call = (
        "slot->vendor->ops->configure_streams(slot->vendor, stream_list)"
    )
    configure_assignment = (
        "const int rc = "
        "slot->vendor->ops->configure_streams(slot->vendor, stream_list);"
    )
    request_call = (
        "return slot->vendor->ops->process_capture_request(slot->vendor, request);"
    )
    if (configure_code.count(configure_call) != 1 or
            len(re.findall(r"\bconfigure_streams\s*\(", configure_code)) != 1):
        failures.append(
            "ConfigureStreamsTrampoline must forward one vendor configure call"
        )
    if configure_code.count(configure_assignment) != 1:
        failures.append(
            "ConfigureStreamsTrampoline must preserve the vendor configure result"
        )
    if re.search(r"\breturn rc;\s*\}\s*$", configure_code) is None:
        failures.append(
            "ConfigureStreamsTrampoline must return the vendor configure result"
        )
    if re.search(
        r"(?:(?:\+\+|--)\s*stream_list\s*->\s*operation_mode\b|"
        r"\bstream_list\s*->\s*operation_mode\s*"
        r"(?:(?:[+\-*/%&|^]|<<|>>)?=(?!=)|\+\+|--))",
        configure_code,
    ):
        failures.append(
            "ConfigureStreamsTrampoline must not write stream_list->operation_mode"
        )
    if (request_code.count(request_call) != 1 or
            len(re.findall(r"\bprocess_capture_request\s*\(", request_code)) != 1):
        failures.append(
            "ProcessCaptureRequestTrampoline must return one vendor request result"
        )
    if re.search(r"\brequest\s*->", request_code):
        failures.append(
            "ProcessCaptureRequestTrampoline must not access request fields"
        )
    callbacks_code = strip_comments(
        (root / PASSIVE_DIR / "camera_callbacks.cpp").read_text(encoding="utf-8")
    )
    if callbacks_code.count("CallbackLease lease(shim);") != 4:
        failures.append("all four callback forwarders must hold a CallbackLease")
    if "in_flight" in callbacks_code:
        failures.append("callback admission must not use detached in_flight accounting")
    if "thread_local CallbackLease* active_callback" in callbacks_code:
        failures.append("callback chain state must remain owned by CallbackLease")
    for token in ("static thread_local CallbackLease* current",
                  "IsCallbackActiveOnThisThread", "ReleaseClosedSlot",
                  "kCallbackClosed", "kCallbackDeferred"):
        if token not in callbacks_code and token not in device_code:
            failures.append(f"callback lifetime guard missing {token}")
    close_index = device_code.find("vendor->common.close(&vendor->common);")
    closed_index = device_code.find("shim->gate.fetch_or(kCallbackClosed")
    if close_index < 0 or closed_index < 0 or close_index > closed_index:
        failures.append("callback retirement must follow vendor close")
    if "ReserveCallbackShim" not in device_code:
        failures.append("wrapped sessions must reserve a fresh CallbackShim")
    if "SIG_SETMASK" in device_code:
        failures.append("dump SIGPIPE guard must not restore the full signal mask")
    dump_index = device_code.find("void DumpTrampoline(")
    guard_index = device_code.find(
        "DumpSigpipeGuard sigpipe_guard;", dump_index
    )
    vendor_dump_index = device_code.find(
        "slot->vendor->ops->dump(slot->vendor, fd);", dump_index
    )
    observer_index = device_code.find(
        "forwarder->dump_observer(fd, snapshot, forwarder->dump_context);",
        dump_index,
    )
    if (dump_index < 0 or guard_index < 0 or vendor_dump_index < 0 or
            observer_index < 0 or not (
                guard_index < vendor_dump_index < observer_index)):
        failures.append(
            "DumpTrampoline must guard vendor dump and observer with DumpSigpipeGuard"
        )
    else:
        dump_open = device_code.find("{", dump_index)
        if (dump_open < 0 or
                brace_depth(device_code, guard_index) !=
                brace_depth(device_code, dump_open + 1)):
            failures.append(
                "DumpSigpipeGuard must be declared at DumpTrampoline top level"
            )
    guard_class_index = device_code.find("class DumpSigpipeGuard")
    guard_class_end = device_code.find("\n};", guard_class_index)
    if guard_class_index < 0 or guard_class_end < 0:
        failures.append("DumpSigpipeGuard implementation is missing")
    else:
        guard_code = device_code[guard_class_index:guard_class_end]
        for token in ("pthread_sigmask(SIG_BLOCK", "sigpending(",
                      "sigtimedwait(", "pthread_sigmask(SIG_UNBLOCK",
                      "was_blocked_", "was_pending_"):
            if token not in guard_code:
                failures.append(f"DumpSigpipeGuard missing {token}")
    for op in DEVICE_OPS:
        condition = rf"vendor_ops->{op}\s*!=\s*nullptr"
        pattern = (
            rf"wrapper_ops->{op}\s*=\s*"
            rf"(?:{condition}|\(\s*{condition}\s*\))"
            rf"\s*\?\s*&\w+Trampoline\s*:\s*nullptr\s*;"
        )
        if re.search(pattern, device_code, re.DOTALL) is None:
            failures.append(f"camera_device.cpp does not mirror optional pointer for {op}")
    module_code = strip_comments(
        (root / PASSIVE_DIR / "camera_module.cpp").read_text(encoding="utf-8")
    )
    if re.search(
        r"state_\.module\.open_legacy\s*=\s*vendor\.open_legacy\s*!=\s*nullptr"
        r"\s*\?\s*&OpenLegacyTrampoline\s*:\s*nullptr\s*;",
        module_code,
        re.DOTALL,
    ) is None:
        failures.append("camera_module.cpp does not mirror optional open_legacy pointer")


def check_existing_checker(root: Path, failures: list[str]) -> None:
    path = root / EXISTING_CHECKER
    if not path.is_file():
        failures.append("existing check_camera_contract.py is missing")
        return
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    text = path.read_text(encoding="utf-8")
    if digest != EXISTING_CHECKER_SHA256:
        failures.append("existing check_camera_contract.py hash changed")
    if "def run_self_test" not in text or "def main" not in text:
        failures.append("existing check_camera_contract.py entry points changed")


def check_contract(root: Path) -> list[str]:
    failures: list[str] = []
    bp_path = root / PASSIVE_BP
    if not bp_path.is_file():
        return ["passive Android.bp is missing"]
    check_bp(bp_path.read_text(encoding="utf-8"), failures)
    check_product_selection(root, failures)
    check_sources(root, failures)
    check_structure(root, failures)
    check_existing_checker(root, failures)
    return failures


def build_fixture(temp_root: Path, source_script: Path) -> Path:
    fixture = temp_root / "fixture"
    passive = fixture / PASSIVE_DIR
    (passive / "include/opcamera").mkdir(parents=True)
    repo_root = source_script.resolve().parents[5]
    for relative in (
        "hardware/oneplus/camera/passive/Android.bp",
        "hardware/oneplus/camera/passive/camera_callbacks.cpp",
        "hardware/oneplus/camera/passive/camera_device.cpp",
        "hardware/oneplus/camera/passive/camera_module.cpp",
        "hardware/oneplus/camera/passive/output_accounting.cpp",
        "hardware/oneplus/camera/passive/include/opcamera/camera_forwarder.h",
        "hardware/oneplus/camera/passive/include/opcamera/output_accounting.h",
        EXISTING_CHECKER,
    ):
        source = repo_root / relative
        target = fixture / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    device = fixture / "device/oneplus/msm8998-common"
    device.mkdir(parents=True)
    (device / "common.mk").write_text(
        "PRODUCT_PACKAGES += \\\n    OpCameraProcessor\n", encoding="utf-8"
    )
    return fixture


def run_self_test() -> int:
    script = Path(__file__).resolve()
    cases: list[tuple[str, bool]] = []
    with tempfile.TemporaryDirectory() as tmp:
        base = build_fixture(Path(tmp), script)
        cases.append(("accepts the valid passive contract fixture", not check_contract(base)))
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
                      strip_comments("int/**/do_dotfix();") ==
                      "int do_dotfix();"))

        def mutation_case(name: str, mutate, expected: str = "") -> None:
            target = Path(tmp) / ("case-" + str(len(cases)))
            shutil.copytree(base, target)
            mutate(target)
            failures = check_contract(target)
            cases.append((name, bool(failures) and
                          (not expected or
                           any(expected in failure for failure in failures))))

        def append_file(target: Path, relative: str, text: str) -> None:
            path = target / relative
            path.write_text(path.read_text(encoding="utf-8") + text, encoding="utf-8")

        def replace_file(target: Path, relative: str, old: str, new: str) -> None:
            path = target / relative
            path.write_text(path.read_text(encoding="utf-8").replace(old, new, 1),
                            encoding="utf-8")

        mutation_case(
            "rejects a shared library module",
            lambda t: append_file(t, PASSIVE_BP, "\ncc_library_shared { name: \"bad\" }\n"),
        )
        mutation_case(
            "rejects compile_multilib both",
            lambda t: replace_file(t, PASSIVE_BP, 'compile_multilib: "32"',
                                   'compile_multilib: "both"'),
        )
        mutation_case(
            "rejects a missing vendor flag",
            lambda t: replace_file(t, PASSIVE_BP, "vendor: true,", ""),
        )
        mutation_case(
            "rejects an install path property",
            lambda t: replace_file(t, PASSIVE_BP, 'owner: "oneplus",',
                                   'owner: "oneplus",\n    relative_install_path: "hw",'),
        )
        mutation_case(
            "rejects PRODUCT_PACKAGES selection",
            lambda t: append_file(t, "device/oneplus/msm8998-common/common.mk",
                                  "\nPRODUCT_PACKAGES += libopcamera_hal_forwarder\n"),
        )
        mutation_case(
            "rejects HAL_MODULE_INFO_SYM",
            lambda t: append_file(t, "hardware/oneplus/camera/passive/camera_module.cpp",
                                  "\nint HAL_MODULE_INFO_SYM();\n"),
        )
        mutation_case(
            "rejects dlopen",
            lambda t: append_file(t, "hardware/oneplus/camera/passive/camera_module.cpp",
                                  "\nstatic int bad_load() { return dlopen(\"x\", 0) != 0; }\n"),
        )
        mutation_case(
            "rejects heap new",
            lambda t: append_file(t, "hardware/oneplus/camera/passive/camera_device.cpp",
                                  "\nstatic void bad_alloc() { new DeviceSlot(); }\n"),
        )
        mutation_case(
            "rejects fence field access",
            lambda t: append_file(t, "hardware/oneplus/camera/passive/camera_callbacks.cpp",
                                  "\nstatic int bad_fence(const camera3_stream_buffer_t* b) "
                                  "{ return b->release_fence; }\n"),
        )
        mutation_case(
            "rejects std::thread",
            lambda t: append_file(t, "hardware/oneplus/camera/passive/camera_module.cpp",
                                  "\nstatic void bad_thread() { std::thread(); }\n"),
        )
        mutation_case(
            "rejects logging",
            lambda t: append_file(t, "hardware/oneplus/camera/passive/camera_device.cpp",
                                  "\nstatic void bad_log() { ALOGD(\"x\"); }\n"),
        )
        mutation_case(
            "rejects JNI include",
            lambda t: append_file(t, "hardware/oneplus/camera/passive/camera_module.cpp",
                                  "\n#include <jni.h>\n"),
        )
        mutation_case(
            "rejects unmirrored device op",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    wrapper_ops->flush =\n"
                "        vendor_ops->flush != nullptr ? &FlushTrampoline : nullptr;",
                "    wrapper_ops->flush = &FlushTrampoline;",
            ),
        )
        mutation_case(
            "rejects observer-only dump publication",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    wrapper_ops->dump =\n"
                "        vendor_ops->dump != nullptr ? &DumpTrampoline : nullptr;",
                "    wrapper_ops->dump =\n"
                "        (vendor_ops->dump != nullptr || "
                "state->dump_observer != nullptr)\n"
                "            ? &DumpTrampoline\n"
                "            : nullptr;",
            ),
        )
        mutation_case(
            "rejects unparenthesized observer-only dump publication",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    wrapper_ops->dump =\n"
                "        vendor_ops->dump != nullptr ? &DumpTrampoline : nullptr;",
                "    wrapper_ops->dump =\n"
                "        vendor_ops->dump != nullptr || "
                "state->dump_observer != nullptr\n"
                "            ? &DumpTrampoline\n"
                "            : nullptr;",
            ),
        )
        parenthesized = Path(tmp) / "parenthesized-vendor-dump"
        shutil.copytree(base, parenthesized)
        replace_file(
            parenthesized, "hardware/oneplus/camera/passive/camera_device.cpp",
            "    wrapper_ops->dump =\n"
            "        vendor_ops->dump != nullptr ? &DumpTrampoline : nullptr;",
            "    wrapper_ops->dump =\n"
            "        (vendor_ops->dump != nullptr)\n"
            "            ? &DumpTrampoline\n"
            "            : nullptr;",
        )
        cases.append(("accepts parenthesized vendor-only dump",
                      not check_contract(parenthesized)))
        mutation_case(
            "rejects an embedded reusable shim",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/include/opcamera/camera_forwarder.h",
                "struct DeviceSlot {\n",
                "struct DeviceSlot {\n    CallbackShim callbacks{};\n",
            ),
        )
        mutation_case(
            "rejects a callback missing its lease",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_callbacks.cpp",
                "    CallbackLease lease(shim);\n",
                "",
            ),
        )
        mutation_case(
            "rejects full dump without SIGPIPE guard",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    DumpSigpipeGuard sigpipe_guard;\n",
                "",
            ),
        )
        mutation_case(
            "rejects replacement stream-list pointer",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);",
                "    camera3_stream_configuration_t replacement = *stream_list;\n"
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, &replacement);",
            ),
            "must forward one vendor configure call",
        )
        mutation_case(
            "rejects duplicate configure invocation",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);",
                "    (void)slot->vendor->ops->configure_streams(slot->vendor, nullptr);\n"
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);",
            ),
            "must forward one vendor configure call",
        )
        mutation_case(
            "rejects discarded configure status",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    shim->stream_count.store(stored, std::memory_order_release);\n"
                "    return rc;\n",
                "    shim->stream_count.store(stored, std::memory_order_release);\n"
                "    return 0;\n",
            ),
            "must return the vendor configure result",
        )
        mutation_case(
            "rejects setting operation mode before vendor configure",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);",
                "    stream_list->operation_mode = CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE;\n"
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);",
            ),
            "must not write stream_list->operation_mode",
        )
        mutation_case(
            "rejects prefix incrementing operation mode",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);",
                "    ++stream_list->operation_mode;\n"
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);",
            ),
            "must not write stream_list->operation_mode",
        )
        mutation_case(
            "rejects prefix decrementing operation mode",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);",
                "    --stream_list->operation_mode;\n"
                "    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);",
            ),
            "must not write stream_list->operation_mode",
        )
        mutation_case(
            "rejects replacement capture request",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    return slot->vendor->ops->process_capture_request(slot->vendor, request);",
                "    camera3_capture_request_t replacement = *request;\n"
                "    return slot->vendor->ops->process_capture_request(slot->vendor, &replacement);",
            ),
            "must return one vendor request result",
        )
        mutation_case(
            "rejects duplicate capture invocation",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    return slot->vendor->ops->process_capture_request(slot->vendor, request);",
                "    (void)slot->vendor->ops->process_capture_request(slot->vendor, nullptr);\n"
                "    return slot->vendor->ops->process_capture_request(slot->vendor, request);",
            ),
            "must return one vendor request result",
        )
        mutation_case(
            "rejects clearing request settings",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    return slot->vendor->ops->process_capture_request(slot->vendor, request);",
                "    if (request != nullptr) {\n"
                "        request->settings = nullptr;\n"
                "    }\n"
                "    return slot->vendor->ops->process_capture_request(slot->vendor, request);",
            ),
            "must not access request fields",
        )
        mutation_case(
            "rejects discarding vendor request return value",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    return slot->vendor->ops->process_capture_request(slot->vendor, request);",
                "    (void)slot->vendor->ops->process_capture_request(slot->vendor, request);\n"
                "    return 0;",
            ),
            "must return one vendor request result",
        )
        mutation_case(
            "rejects callback retirement before vendor close",
            lambda t: replace_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "    CallbackShim* shim = slot->callbacks;\n",
                "    CallbackShim* shim = slot->callbacks;\n"
                "    if (shim != nullptr) {\n"
                "        shim->gate.fetch_or(kCallbackClosed, std::memory_order_seq_cst);\n"
                "    }\n",
            ),
        )
        mutation_case(
            "rejects extra whole-static library dependency",
            lambda t: replace_file(
                t, PASSIVE_BP,
                'whole_static_libs: ["libopcamera_output_accounting"],',
                'whole_static_libs: ["libopcamera_output_accounting", "libextra"],',
            ),
        )
        mutation_case(
            "rejects concatenated whole-static library list",
            lambda t: replace_file(
                t, PASSIVE_BP,
                'whole_static_libs: ["libopcamera_output_accounting"],',
                'whole_static_libs: ["libopcamera_output_accounting"] + '
                '["libextra"],',
            ),
        )
        mutation_case(
            "rejects direct static_libs forwarder dependency",
            lambda t: replace_file(
                t, PASSIVE_BP,
                'whole_static_libs: ["libopcamera_output_accounting"],',
                'static_libs: ["libopcamera_output_accounting"],',
            ),
        )
        mutation_case(
            "rejects tampered existing checker",
            lambda t: append_file(t, EXISTING_CHECKER, "\n# tampered\n"),
        )
        mutation_case(
            "rejects forbidden token inside quoted // string",
            lambda t: append_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                '\nstatic const char* p = "// do_dotfix";\n'),
        )
        mutation_case(
            "rejects forbidden token inside quoted /* */ string",
            lambda t: append_file(
                t, "hardware/oneplus/camera/passive/camera_module.cpp",
                '\nstatic const char* p = "/* dlopen */";\n'),
        )
        mutation_case(
            "rejects forbidden declaration after comments",
            lambda t: append_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "\n// note\n/* block */\nint do_dotfix();\n"),
        )
        mutation_case(
            "rejects forbidden declaration split by block comment",
            lambda t: append_file(
                t, "hardware/oneplus/camera/passive/camera_device.cpp",
                "\nint/**/do_filter();\n"),
        )
        comments_only = Path(tmp) / "comments-only"
        shutil.copytree(base, comments_only)
        append_file(
            comments_only, "hardware/oneplus/camera/passive/camera_module.cpp",
            "\n// do_dotfix dlopen\n/* do_dotfix dlopen */\n")
        cases.append(("ignores banned words in real comments",
                      not check_contract(comments_only)))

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
    print("PASS passive camera contract")
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
