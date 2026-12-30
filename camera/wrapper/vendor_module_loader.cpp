/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vendor_module_loader.h"

#include <cstring>
#include <dlfcn.h>
#include <sys/stat.h>

namespace opcamera {

namespace {

bool SameFile(const char* lhs, const char* rhs) noexcept {
    struct stat a {};
    struct stat b {};
    return lhs != nullptr && rhs != nullptr &&
           stat(lhs, &a) == 0 && stat(rhs, &b) == 0 &&
           a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

ModuleLoadStatus ValidateModule(const camera_module_t* module,
                                void* handle,
                                LoadedVendorModule* result) noexcept {
    const auto fail = [handle](ModuleLoadStatus status) noexcept {
        dlclose(handle);
        return status;
    };

    if (module->common.tag != HARDWARE_MODULE_TAG) {
        return fail(ModuleLoadStatus::InvalidTag);
    }
    if (module->common.id == nullptr ||
        std::strcmp(module->common.id, CAMERA_HARDWARE_MODULE_ID) != 0) {
        return fail(ModuleLoadStatus::InvalidId);
    }
    const uint16_t api = module->common.module_api_version;
    if (api != CAMERA_MODULE_API_VERSION_2_4 &&
        api != CAMERA_MODULE_API_VERSION_2_5) {
        return fail(ModuleLoadStatus::UnsupportedApi);
    }
    if (module->common.methods == nullptr ||
        module->common.methods->open == nullptr ||
        module->get_number_of_cameras == nullptr ||
        module->get_camera_info == nullptr ||
        module->set_callbacks == nullptr) {
        return fail(ModuleLoadStatus::MissingOperation);
    }
    result->handle = handle;
    result->module = module;
    return ModuleLoadStatus::Ok;
}

}  // namespace

ModuleLoadStatus LoadVendorCameraModule(
    const char* path,
    const camera_module_t* public_module,
    LoadedVendorModule* result) noexcept {
    if (path == nullptr || path[0] == '\0' || public_module == nullptr ||
        result == nullptr || result->handle != nullptr ||
        result->module != nullptr) {
        return ModuleLoadStatus::InvalidArgument;
    }

    void* handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        return ModuleLoadStatus::OpenFailed;
    }
    const auto fail = [handle](ModuleLoadStatus status) noexcept {
        dlclose(handle);
        return status;
    };

    dlerror();
    void* symbol = dlsym(handle, HAL_MODULE_INFO_SYM_AS_STR);
    const char* error = dlerror();
    if (error != nullptr || symbol == nullptr) {
        return fail(ModuleLoadStatus::MissingSymbol);
    }
    if (symbol == public_module) {
        return fail(ModuleLoadStatus::RecursiveModule);
    }

    Dl_info vendor_info{};
    Dl_info public_info{};
    if (dladdr(symbol, &vendor_info) == 0 ||
        dladdr(public_module, &public_info) == 0 ||
        vendor_info.dli_fbase == nullptr ||
        public_info.dli_fbase == nullptr ||
        vendor_info.dli_fname == nullptr ||
        public_info.dli_fname == nullptr) {
        return fail(ModuleLoadStatus::OriginMismatch);
    }
    if (vendor_info.dli_fbase == public_info.dli_fbase ||
        SameFile(vendor_info.dli_fname, public_info.dli_fname)) {
        return fail(ModuleLoadStatus::RecursiveModule);
    }
    if (!SameFile(path, vendor_info.dli_fname)) {
        return fail(ModuleLoadStatus::OriginMismatch);
    }

    const auto* module = static_cast<const camera_module_t*>(symbol);
    return ValidateModule(module, handle, result);
}

}  // namespace opcamera
