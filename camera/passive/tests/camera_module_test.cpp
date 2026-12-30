/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "test_camera_hal.h"

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL %s\n", message);
        ++g_failures;
    } else {
        std::printf("PASS %s\n", message);
    }
}

using opcamera::CameraForwarder;
using opcamera::kMaxDevices;
using opcamera::OutputAccounting;
using test_hal::FakeDevice;
using test_hal::FakeHalDevice;
using test_hal::FrameworkRecorder;
using test_hal::g_recorder;
using test_hal::InitHalDevice;
using test_hal::InitVendorModule;

int CallOpen(CameraForwarder& forwarder, hw_device_t** out,
             const char* id = "0") {
    return forwarder.module().common.methods->open(
        &forwarder.module().common, id, out);
}

void TestCopiedModule() {
    g_recorder = test_hal::Recorder{};
    camera_module_t vendor;
    InitVendorModule(&vendor, true, true);
    OutputAccounting accounting;
    CameraForwarder forwarder(vendor, accounting);
    const camera_module_t& module = forwarder.module();
    Check(module.common.tag == vendor.common.tag &&
              module.common.module_api_version == vendor.common.module_api_version &&
              module.common.hal_api_version == vendor.common.hal_api_version &&
              module.common.id == vendor.common.id &&
              module.common.name == vendor.common.name &&
              module.common.author == vendor.common.author &&
              module.common.dso == vendor.common.dso,
          "module common metadata is preserved");
    Check(module.get_number_of_cameras == vendor.get_number_of_cameras &&
              module.get_camera_info == vendor.get_camera_info &&
              module.set_callbacks == vendor.set_callbacks &&
              module.get_vendor_tag_ops == vendor.get_vendor_tag_ops &&
              module.set_torch_mode == vendor.set_torch_mode &&
              module.init == vendor.init &&
              module.get_physical_camera_info == vendor.get_physical_camera_info &&
              module.is_stream_combination_supported ==
                  vendor.is_stream_combination_supported &&
              module.notify_device_state_change ==
                  vendor.notify_device_state_change,
          "optional module operation pointers are preserved");
    Check(module.reserved[0] == vendor.reserved[0] &&
              module.reserved[1] == vendor.reserved[1],
          "module reserved pointers are preserved");
    Check(module.common.methods != vendor.common.methods &&
              module.common.methods->open != vendor.common.methods->open,
          "module open is intercepted without changing vendor methods");
    Check(module.open_legacy != nullptr &&
              module.open_legacy != vendor.open_legacy,
          "open_legacy is intercepted when present");

    camera_module_t vendor_no_legacy;
    InitVendorModule(&vendor_no_legacy, false, true);
    OutputAccounting accounting2;
    CameraForwarder forwarder2(vendor_no_legacy, accounting2);
    Check(forwarder2.module().open_legacy == nullptr,
          "null optional open_legacy stays null");

    camera_module_t vendor_no_open;
    InitVendorModule(&vendor_no_open, true, false);
    OutputAccounting accounting3;
    CameraForwarder forwarder3(vendor_no_open, accounting3);
    Check(forwarder3.module().common.methods->open == nullptr,
          "null vendor open stays null");
}

void TestOpenAndClose() {
    g_recorder = test_hal::Recorder{};
    camera_module_t vendor;
    InitVendorModule(&vendor);
    OutputAccounting accounting;
    CameraForwarder forwarder(vendor, accounting);
    FakeDevice fake;
    fake.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    g_recorder.next_device = &fake.device.common;
    hw_device_t* out = nullptr;
    const int rc = CallOpen(forwarder, &out);
    Check(rc == 0, "open success preserves return code");
    Check(g_recorder.open_calls == 1 &&
              g_recorder.last_open_module == &vendor.common &&
              std::strcmp(g_recorder.last_open_id, "0") == 0,
          "vendor open receives original module pointer and id");
    Check(out != nullptr && out != &fake.device.common,
          "HAL3 device is wrapped");
    Check(opcamera::UnwrapVendorDevice(out) == &fake.device,
          "wrapper unwraps to original vendor device");
    const camera3_device_t* wrapped = reinterpret_cast<const camera3_device_t*>(out);
    Check(wrapped->common.version == fake.device.common.version &&
              wrapped->common.module == &forwarder.module().common &&
              wrapped->priv == fake.device.priv,
          "wrapped device preserves version, priv and names wrapper module");
    Check(forwarder.live_sessions() == 1, "live session counted");
    fake.close_rc = -EIO;
    const int close_rc = out->close(out);
    Check(close_rc == -EIO && fake.close_calls == 1,
          "close forwards vendor return code");
    Check(forwarder.live_sessions() == 0, "close frees slot");
}

void TestOpenErrorsAndPassthrough() {
    g_recorder = test_hal::Recorder{};
    camera_module_t vendor;
    InitVendorModule(&vendor);
    OutputAccounting accounting;
    CameraForwarder forwarder(vendor, accounting);
    FakeHalDevice sentinel;
    InitHalDevice(&sentinel, CAMERA_DEVICE_API_VERSION_1_0);
    g_recorder.next_device = &sentinel.common;
    g_recorder.next_open_rc = -EBUSY;
    hw_device_t* out = nullptr;
    const int rc = CallOpen(forwarder, &out);
    Check(rc == -EBUSY && g_recorder.open_calls == 1,
          "vendor open error code is preserved");
    Check(out == &sentinel.common && forwarder.live_sessions() == 0,
          "vendor out-pointer on error is preserved");

    g_recorder = test_hal::Recorder{};
    InitVendorModule(&vendor);
    FakeHalDevice hal1;
    InitHalDevice(&hal1, CAMERA_DEVICE_API_VERSION_1_0);
    g_recorder.next_device = &hal1.common;
    out = nullptr;
    Check(CallOpen(forwarder, &out) == 0 && out == &hal1.common,
          "HAL1 device passes through unchanged");
    Check(opcamera::UnwrapVendorDevice(out) == nullptr,
          "HAL1 device is not a wrapper");

    FakeHalDevice old31;
    InitHalDevice(&old31, CAMERA_DEVICE_API_VERSION_3_1);
    g_recorder.next_device = &old31.common;
    out = nullptr;
    Check(CallOpen(forwarder, &out) == 0 && out == &old31.common,
          "HAL3.1 unsupported device passes through unchanged");

    FakeHalDevice future37;
    InitHalDevice(&future37, HARDWARE_DEVICE_API_VERSION(3, 7));
    g_recorder.next_device = &future37.common;
    out = nullptr;
    Check(CallOpen(forwarder, &out) == 0 && out == &future37.common,
          "HAL3.7 unsupported device passes through unchanged");
}

void TestAllocationFailureAndReuse() {
    g_recorder = test_hal::Recorder{};
    camera_module_t vendor;
    InitVendorModule(&vendor);
    OutputAccounting accounting;
    CameraForwarder forwarder(vendor, accounting);
    FakeDevice fakes[kMaxDevices + 1];
    for (FakeDevice& fake : fakes) {
        fake.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    }
    hw_device_t* devices[kMaxDevices + 1] = {};
    for (size_t i = 0; i < kMaxDevices; ++i) {
        g_recorder.next_device = &fakes[i].device.common;
        Check(CallOpen(forwarder, &devices[i]) == 0 &&
                  devices[i] != &fakes[i].device.common,
              "HAL3 session gets a wrapper slot");
    }
    Check(forwarder.live_sessions() == kMaxDevices,
          "all fixed slots are occupied");
    g_recorder.next_device = &fakes[kMaxDevices].device.common;
    hw_device_t* passthrough = nullptr;
    Check(CallOpen(forwarder, &passthrough) == 0 &&
              passthrough == &fakes[kMaxDevices].device.common,
          "allocation failure returns original vendor device unchanged");
    Check(forwarder.live_sessions() == kMaxDevices,
          "allocation failure does not claim a slot");
    Check(devices[0]->close(devices[0]) == 0 &&
              forwarder.live_sessions() == kMaxDevices - 1,
          "closing one wrapped session frees a slot");
    g_recorder.next_device = &fakes[kMaxDevices].device.common;
    hw_device_t* reused = nullptr;
    Check(CallOpen(forwarder, &reused) == 0 &&
              reused != &fakes[kMaxDevices].device.common,
          "freed slot is reused by a later open");
    for (size_t i = 1; i < kMaxDevices; ++i) {
        devices[i]->close(devices[i]);
    }
    reused->close(reused);
    Check(forwarder.live_sessions() == 0, "all wrapped sessions close");
}

void TestOpenLegacy() {
    g_recorder = test_hal::Recorder{};
    camera_module_t vendor;
    InitVendorModule(&vendor, true, true);
    OutputAccounting accounting;
    CameraForwarder forwarder(vendor, accounting);
    FakeDevice fake;
    fake.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    g_recorder.next_device = &fake.device.common;
    hw_device_t* out = nullptr;
    const int rc = forwarder.module().open_legacy(
        &forwarder.module().common, "1", CAMERA_DEVICE_API_VERSION_3_2, &out);
    Check(rc == 0 && g_recorder.open_legacy_calls == 1,
          "open_legacy forwards vendor call");
    Check(g_recorder.last_open_legacy_module == &vendor.common &&
              g_recorder.last_open_legacy_version ==
                  CAMERA_DEVICE_API_VERSION_3_2,
          "open_legacy receives original module and version");
    Check(out != nullptr && out != &fake.device.common &&
              opcamera::UnwrapVendorDevice(out) == &fake.device,
          "open_legacy HAL3 device is wrapped");
    out->close(out);

    FakeHalDevice hal1;
    InitHalDevice(&hal1, CAMERA_DEVICE_API_VERSION_1_0);
    g_recorder.next_device = &hal1.common;
    out = nullptr;
    Check(forwarder.module().open_legacy(
              &forwarder.module().common, "0",
              CAMERA_DEVICE_API_VERSION_1_0, &out) == 0 &&
              out == &hal1.common,
          "open_legacy HAL1 device passes through unchanged");
}

}  // namespace

int main() {
    TestCopiedModule();
    TestOpenAndClose();
    TestOpenErrorsAndPassthrough();
    TestAllocationFailureAndReuse();
    TestOpenLegacy();
    if (g_failures != 0) {
        std::printf("%d failed\n", g_failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
