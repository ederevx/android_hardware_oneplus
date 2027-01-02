/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef OPCAMERA_VENDOR_MODULE_LOADER_H
#define OPCAMERA_VENDOR_MODULE_LOADER_H

#include <hardware/camera_common.h>
#include <hardware/hardware.h>

namespace opcamera {

enum class ModuleLoadStatus {
    Ok,
    InvalidArgument,
    OpenFailed,
    MissingSymbol,
    RecursiveModule,
    OriginMismatch,
    InvalidTag,
    InvalidId,
    UnsupportedApi,
    MissingOperation,
};

struct LoadedVendorModule {
    void* handle = nullptr;
    const camera_module_t* module = nullptr;
};

// The caller owns a successful handle and must keep it loaded while any module,
// device or callback pointer can remain reachable.
ModuleLoadStatus LoadVendorCameraModule(
    const char* path,
    const camera_module_t* public_module,
    LoadedVendorModule* result) noexcept;

}  // namespace opcamera

#endif  // OPCAMERA_VENDOR_MODULE_LOADER_H
