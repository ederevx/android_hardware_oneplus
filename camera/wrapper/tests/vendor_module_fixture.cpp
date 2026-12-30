/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include <cstdint>
#include <cstring>

#include <hardware/camera.h>
#include <hardware/camera3.h>
#include <hardware/camera_common.h>
#include <hardware/hardware.h>

namespace {

#if !defined(FIXTURE_MISSING_HMI)

int g_open_calls = 0;
const hw_module_t* g_open_module = nullptr;
hw_module_methods_t methods = {};

__attribute__((unused)) int FixtureGetNumber() { return 0; }
__attribute__((unused)) int FixtureGetInfo(int, camera_info*) { return 0; }
__attribute__((unused)) int FixtureSetCallbacks(
    const camera_module_callbacks_t*) { return 0; }

__attribute__((unused)) int FixtureOpen(const hw_module_t* module, const char*,
                                         hw_device_t**) {
    ++g_open_calls;
    g_open_module = module;
    return -33;
}

__attribute__((unused)) int FixtureOpenLegacy(const hw_module_t*, const char*,
                                               uint32_t, hw_device_t**) {
    return -34;
}

__attribute__((unused)) void InitModule(camera_module_t* module) {
    *module = camera_module_t{};
    module->common.tag = HARDWARE_MODULE_TAG;
#if defined(FIXTURE_BAD_TAG)
    module->common.tag = 0;
#endif
    module->common.module_api_version =
#if defined(FIXTURE_BAD_API)
        CAMERA_MODULE_API_VERSION_2_0;
#elif defined(FIXTURE_API_25)
        CAMERA_MODULE_API_VERSION_2_5;
#else
        CAMERA_MODULE_API_VERSION_2_4;
#endif
    module->common.hal_api_version = HARDWARE_HAL_API_VERSION;
#if defined(FIXTURE_NULL_ID)
    module->common.id = nullptr;
#elif defined(FIXTURE_OTHER_ID)
    module->common.id = "not-camera";
#else
    module->common.id = CAMERA_HARDWARE_MODULE_ID;
#endif
    module->common.name =
#if defined(FIXTURE_VARIANT_B)
        "fixture-B";
#else
        "fixture-A";
#endif
    module->common.author = "test";
    module->common.dso = reinterpret_cast<void*>(static_cast<uintptr_t>(0x501));
    module->common.methods =
#if defined(FIXTURE_MISSING_METHODS)
        nullptr;
#else
        &methods;
#endif
    module->open_legacy =
#if defined(FIXTURE_NO_LEGACY)
        nullptr;
#else
        &FixtureOpenLegacy;
#endif
    module->get_number_of_cameras =
#if defined(FIXTURE_MISSING_ENUM)
        nullptr;
#else
        &FixtureGetNumber;
#endif
    module->get_camera_info =
#if defined(FIXTURE_MISSING_INFO)
        nullptr;
#else
        &FixtureGetInfo;
#endif
    module->set_callbacks =
#if defined(FIXTURE_MISSING_CALLBACKS)
        nullptr;
#else
        &FixtureSetCallbacks;
#endif
}

#endif

}  // namespace

extern "C" {

#if !defined(FIXTURE_MISSING_HMI)
__attribute__((visibility("default")))
camera_module_t HAL_MODULE_INFO_SYM = {};

__attribute__((visibility("default")))
void FixtureReset() {
    g_open_calls = 0;
    g_open_module = nullptr;
}

__attribute__((visibility("default")))
int FixtureOpenCalls() {
    return g_open_calls;
}

__attribute__((visibility("default")))
const hw_module_t* FixtureOpenModule() {
    return g_open_module;
}

#if defined(FIXTURE_EXPORT_ANCHOR)
__attribute__((visibility("default")))
void* DependencyAnchor = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1234));
#endif
#endif

}  // extern "C"

#if !defined(FIXTURE_MISSING_HMI)
__attribute__((constructor))
void InitializeFixture() {
    methods = {};
    methods.open =
#if defined(FIXTURE_MISSING_OPEN)
        nullptr;
#else
        &FixtureOpen;
#endif
    InitModule(&HAL_MODULE_INFO_SYM);
}
#endif
