/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vendor_module_loader.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <new>
#include <unistd.h>

#include <hardware/camera.h>
#include <hardware/camera3.h>
#include <hardware/camera_common.h>
#include <hardware/hardware.h>

#include "opcamera/camera_forwarder.h"
#include "opcamera/output_accounting.h"

#if defined(__ANDROID__)
#include <log/log.h>
#endif

#if defined(OPCAMERA_VARIANT_DUMPLING) == \
    defined(OPCAMERA_VARIANT_CHEESEBURGER)
#error "Exactly one camera variant must be selected"
#endif

#if defined(OPCAMERA_WRAPPER_TEST_VENDOR_PATH)
#if defined(__ANDROID__)
#error "Test vendor path override is forbidden on Android"
#endif
constexpr char kVendorPath[] = OPCAMERA_WRAPPER_TEST_VENDOR_PATH;
#elif defined(OPCAMERA_VARIANT_DUMPLING)
// Matches the prebuilt install path hw/oneplus/dumpling.
constexpr char kVendorPath[] =
    "/vendor/lib/hw/oneplus/dumpling/camera.msm8998.so";
#else
// Matches the prebuilt install path hw/oneplus/cheeseburger.
constexpr char kVendorPath[] =
    "/vendor/lib/hw/oneplus/cheeseburger/camera.msm8998.so";
#endif

extern "C" {
__attribute__((visibility("default")))
camera_module_t HAL_MODULE_INFO_SYM{};
}

namespace {

using opcamera::CameraForwarder;
using opcamera::LoadedVendorModule;
using opcamera::OutputAccounting;

struct WrapperStorage {
    LoadedVendorModule vendor{};
    hw_module_methods_t methods{};

    alignas(OutputAccounting)
        unsigned char accounting_storage[sizeof(OutputAccounting)];

    alignas(CameraForwarder)
        unsigned char forwarder_storage[sizeof(CameraForwarder)];

    CameraForwarder* forwarder = nullptr;
};

WrapperStorage storage{};

void Diagnostic(const char* message, int value) noexcept {
#if defined(__ANDROID__)
    __android_log_print(ANDROID_LOG_ERROR, "OpCameraHAL", "%s (%d)",
                        message, value);
#else
    std::fprintf(stderr, "OpCameraHAL %s (%d)\n", message, value);
#endif
}

int PublicOpen(const hw_module_t* module, const char* id,
               hw_device_t** device) noexcept;
int PublicOpenLegacy(const hw_module_t* module, const char* id,
                     uint32_t version, hw_device_t** device) noexcept;

void AppendCoverageDump(int fd,
                        const opcamera::DumpSnapshot& snapshot,
                        void*) noexcept {
    const auto& out = snapshot.output;
    char line[512];
    const int length = std::snprintf(
        line, sizeof(line),
        "OpCameraHAL coverage: result_callbacks=%u metadata_only=%u "
        "output=%u error=%u input=%u invalid=%u yuv420=%u "
        "implementation_defined=%u blob=%u raw=%u other=%u "
        "wrapped_devices=%u unsupported_version_passthroughs=%u "
        "session_capacity_passthroughs=%u stream_config_overflow=%u\n",
        out.result_callbacks, out.metadata_only_callbacks, out.output_buffers,
        out.error_buffers, out.input_buffers, out.invalid_results,
        out.kinds[static_cast<size_t>(opcamera::OutputKind::Yuv420)],
        out.kinds[static_cast<size_t>(
            opcamera::OutputKind::ImplementationDefined)],
        out.kinds[static_cast<size_t>(opcamera::OutputKind::Blob)],
        out.kinds[static_cast<size_t>(opcamera::OutputKind::Raw)],
        out.kinds[static_cast<size_t>(opcamera::OutputKind::Other)],
        snapshot.wrapped_devices, snapshot.unsupported_version_passthroughs,
        snapshot.session_capacity_passthroughs,
        snapshot.stream_config_overflow);
    if (fd < 0 || length <= 0) {
        return;
    }
    const size_t count = static_cast<size_t>(length) < sizeof(line)
                             ? static_cast<size_t>(length)
                             : sizeof(line) - 1;
    size_t offset = 0;
    unsigned int interruptions = 0;
    // Deliberate diagnostic retry budget for EINTR before giving up.
    constexpr unsigned int kMaxInterruptions = 3;
    while (offset < count) {
        const ssize_t written = ::write(fd, line + offset, count - offset);
        if (written > 0) {
            offset += static_cast<size_t>(written);
            continue;
        }
        if (written < 0 && errno == EINTR &&
            interruptions < kMaxInterruptions) {
            ++interruptions;
            continue;
        }
        break;
    }
}

__attribute__((constructor))
void InitializeCameraWrapper() noexcept {
    auto& public_module = HAL_MODULE_INFO_SYM;
    public_module.common.id = "opcamera-invalid";

    const auto status = opcamera::LoadVendorCameraModule(
        kVendorPath, &public_module, &storage.vendor);
    if (status != opcamera::ModuleLoadStatus::Ok) {
        Diagnostic("Camera module initialization failed",
                   static_cast<int>(status));
        return;
    }

    auto* accounting =
        ::new (storage.accounting_storage) OutputAccounting();

    storage.forwarder =
        ::new (storage.forwarder_storage) CameraForwarder(
            *storage.vendor.module, *accounting, &public_module.common,
            &AppendCoverageDump, nullptr);

    const camera_module_t& internal = storage.forwarder->module();
    storage.methods = *internal.common.methods;
    storage.methods.open = &PublicOpen;

    camera_module_t published = internal;
    published.common.methods = &storage.methods;
    published.common.dso = nullptr;
    published.open_legacy =
        internal.open_legacy != nullptr ? &PublicOpenLegacy : nullptr;

    public_module = published;
}

int PublicOpen(const hw_module_t* module, const char* id,
               hw_device_t** device) noexcept {
    if (module != &HAL_MODULE_INFO_SYM.common || device == nullptr) {
        return -EINVAL;
    }
    if (storage.forwarder == nullptr) {
        return -ENODEV;
    }

    const camera_module_t& internal = storage.forwarder->module();
    return internal.common.methods->open(&internal.common, id, device);
}

int PublicOpenLegacy(const hw_module_t* module, const char* id,
                     uint32_t version, hw_device_t** device) noexcept {
    if (module != &HAL_MODULE_INFO_SYM.common || device == nullptr) {
        return -EINVAL;
    }
    if (storage.forwarder == nullptr) {
        return -ENODEV;
    }

    const camera_module_t& internal = storage.forwarder->module();
    if (internal.open_legacy == nullptr) {
        return -ENOSYS;
    }
    return internal.open_legacy(&internal.common, id, version, device);
}

}  // namespace
