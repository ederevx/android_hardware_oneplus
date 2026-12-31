/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include <cstdint>
#include <cstring>
#include <unistd.h>

#include <hardware/camera.h>
#include <hardware/camera3.h>
#include <hardware/camera_common.h>
#include <hardware/hardware.h>

namespace {

camera3_device_t g_device{};
camera3_device_ops_t g_ops{};
const camera3_callback_ops_t* g_callbacks = nullptr;
int g_open_calls = 0;
int g_close_calls = 0;

struct ProcessState {
    int process_calls = 0;
    camera3_capture_request_t* last_request = nullptr;
    const camera_metadata_t* settings = nullptr;
    uint32_t frame_number = 0;
    int result = 0;
};

ProcessState g_process;
// Kept static so callback assertions can inspect the result after dispatch.
camera3_capture_result_t g_result{};
camera3_stream_buffer_t g_output_buffer{};
const camera_metadata_t* g_settings =
    reinterpret_cast<const camera_metadata_t*>(static_cast<uintptr_t>(0x2100));

int FixtureOpen(const hw_module_t* module, const char* id, hw_device_t** device);
int FixtureOpenLegacy(const hw_module_t* module, const char* id,
                      uint32_t version, hw_device_t** device);
int FixtureGetNumber() { return 2; }
int FixtureGetInfo(int, camera_info*) { return 0; }
int FixtureSetCallbacks(const camera_module_callbacks_t*) { return 0; }
void FixtureGetVendorTagOps(vendor_tag_ops_t*) {}
int FixtureSetTorchMode(const char*, bool) { return 0; }
int FixtureInit() { return 0; }
int FixtureGetPhysicalCameraInfo(int, camera_metadata_t**) { return 0; }
int FixtureIsStreamCombinationSupported(int, const camera_stream_combination_t*) {
    return 0;
}
void FixtureNotifyDeviceStateChange(uint64_t) {}

int DevInitialize(const camera3_device_t* device,
                  const camera3_callback_ops_t* callbacks) {
    if (device == nullptr || device->common.tag != HARDWARE_DEVICE_TAG) {
        return -22;
    }
    g_callbacks = callbacks;
    return 0;
}

class ConfigureFixture final {
  public:
    static ConfigureFixture& Instance() noexcept {
        static ConfigureFixture fixture;
        return fixture;
    }

    int Configure(camera3_stream_configuration_t* config) noexcept {
        ++calls_;
        last_config_ = config;
        last_operation_mode_ = config != nullptr ? config->operation_mode : 0;
        return result_;
    }

    int Calls() const noexcept { return calls_; }
    camera3_stream_configuration_t* LastConfig() const noexcept {
        return last_config_;
    }
    uint32_t LastOperationMode() const noexcept {
        return last_operation_mode_;
    }
    void SetResult(int result) noexcept { result_ = result; }

  private:
    int calls_ = 0;
    int result_ = 0;
    camera3_stream_configuration_t* last_config_ = nullptr;
    uint32_t last_operation_mode_ = 0;
};

int DevConfigure(const camera3_device_t*, camera3_stream_configuration_t* config) {
    return ConfigureFixture::Instance().Configure(config);
}

const camera_metadata_t* DevSettings(const camera3_device_t*, int) {
    return g_settings;
}

int DevProcess(const camera3_device_t*, camera3_capture_request_t* request) {
    ++g_process.process_calls;
    g_process.last_request = request;
    g_process.settings =
        request != nullptr ? request->settings : nullptr;
    g_process.frame_number =
        request != nullptr ? request->frame_number : 0;
    if (g_process.result != 0) {
        return g_process.result;
    }
    if (g_callbacks != nullptr && g_callbacks->process_capture_result != nullptr) {
        const camera3_stream_t* output_stream = nullptr;
        camera3_stream_configuration_t* last_config =
            ConfigureFixture::Instance().LastConfig();
        if (last_config != nullptr && last_config->num_streams > 0 &&
            last_config->streams != nullptr) {
            output_stream = last_config->streams[0];
        }
        g_output_buffer = camera3_stream_buffer_t{};
        g_output_buffer.stream = const_cast<camera3_stream_t*>(output_stream);
        g_output_buffer.status = CAMERA3_BUFFER_STATUS_OK;
        g_result = camera3_capture_result_t{};
        g_result.frame_number = request != nullptr ? request->frame_number : 0;
        g_result.result = reinterpret_cast<const camera_metadata_t*>(
            static_cast<uintptr_t>(0x2200));
        g_result.partial_result = 1;
        g_result.num_output_buffers = 1;
        g_result.output_buffers = &g_output_buffer;
        g_callbacks->process_capture_result(g_callbacks, &g_result);
    }
    return 0;
}

void DevVendorTagOps(const camera3_device_t*, vendor_tag_query_ops_t*) {}

class DumpFixture final {
  public:
    static DumpFixture& Instance() noexcept {
        static DumpFixture fixture;
        return fixture;
    }

    void Dump(int fd) noexcept {
        ++calls_;
        if (fd >= 0 && !skip_write_) {
            ++write_calls_;
            const char marker[] = "VENDOR_DUMP\n";
            const ssize_t ignored =
                ::write(fd, marker, sizeof(marker) - 1);
            (void)ignored;
        }
    }

    int Calls() const noexcept { return calls_; }
    int WriteCalls() const noexcept { return write_calls_; }
    void SetSkipWrite(bool skip) noexcept { skip_write_ = skip; }

  private:
    int calls_ = 0;
    int write_calls_ = 0;
    bool skip_write_ = false;
};

void DevDump(const camera3_device_t*, int fd) {
    DumpFixture::Instance().Dump(fd);
}

int DevFlush(const camera3_device_t*) { return 0; }

int DevClose(hw_device_t* hw) {
    if (hw == nullptr || hw != &g_device.common) {
        return -22;
    }
    ++g_close_calls;
    g_callbacks = nullptr;
    return 0;
}

hw_module_methods_t g_methods{};

}  // namespace

extern "C" {

__attribute__((visibility("default")))
camera_module_t HAL_MODULE_INFO_SYM = {};

__attribute__((visibility("default")))
int WrapperFixtureOpenCalls() { return g_open_calls; }

__attribute__((visibility("default")))
int WrapperFixtureConfigureCalls() {
    return ConfigureFixture::Instance().Calls();
}

__attribute__((visibility("default")))
int WrapperFixtureProcessCalls() { return g_process.process_calls; }

__attribute__((visibility("default")))
const camera_metadata_t* WrapperFixtureLastRequestSettings() {
    return g_process.settings;
}

__attribute__((visibility("default")))
uint32_t WrapperFixtureLastRequestFrameNumber() {
    return g_process.frame_number;
}

__attribute__((visibility("default")))
void WrapperFixtureSetConfigureResult(int result) {
    ConfigureFixture::Instance().SetResult(result);
}

__attribute__((visibility("default")))
void WrapperFixtureSetProcessResult(int result) {
    g_process.result = result;
}

__attribute__((visibility("default")))
int WrapperFixtureCloseCalls() { return g_close_calls; }

__attribute__((visibility("default")))
int WrapperFixtureDumpCalls() { return DumpFixture::Instance().Calls(); }

__attribute__((visibility("default")))
int WrapperFixtureDumpWriteCalls() {
    return DumpFixture::Instance().WriteCalls();
}

__attribute__((visibility("default")))
void WrapperFixtureSetSkipDumpWrite(int skip) {
    DumpFixture::Instance().SetSkipWrite(skip != 0);
}

__attribute__((visibility("default")))
camera3_stream_configuration_t* WrapperFixtureLastConfig() {
    return ConfigureFixture::Instance().LastConfig();
}

__attribute__((visibility("default")))
uint32_t WrapperFixtureLastOperationMode() {
    return ConfigureFixture::Instance().LastOperationMode();
}

__attribute__((visibility("default")))
camera3_capture_request_t* WrapperFixtureLastRequest() {
    return g_process.last_request;
}

__attribute__((visibility("default")))
const camera3_capture_result_t* WrapperFixtureLastResult() {
    return &g_result;
}

__attribute__((visibility("default")))
const camera3_stream_buffer_t* WrapperFixtureOutputBuffers() {
    return &g_output_buffer;
}

}  // extern "C"

namespace {

int FixtureOpen(const hw_module_t* module, const char*,
                hw_device_t** device) {
    if (module != &HAL_MODULE_INFO_SYM.common || device == nullptr) {
        return -22;
    }
    ++g_open_calls;
    *device = &g_device.common;
    return 0;
}

int FixtureOpenLegacy(const hw_module_t* module, const char*,
                      uint32_t, hw_device_t** device) {
    if (module != &HAL_MODULE_INFO_SYM.common || device == nullptr) {
        return -22;
    }
    ++g_open_calls;
    *device = &g_device.common;
    return 0;
}

}  // namespace

__attribute__((constructor))
void InitializeWrapperFixture() {
    g_ops = {};
    g_ops.initialize = &DevInitialize;
    g_ops.configure_streams = &DevConfigure;
    g_ops.construct_default_request_settings = &DevSettings;
    g_ops.process_capture_request = &DevProcess;
    g_ops.get_metadata_vendor_tag_ops = &DevVendorTagOps;
    g_ops.dump = &DevDump;
    g_ops.flush = &DevFlush;

    g_device = camera3_device_t{};
    g_device.common.tag = HARDWARE_DEVICE_TAG;
    g_device.common.version = CAMERA_DEVICE_API_VERSION_3_5;
    g_device.common.module = &HAL_MODULE_INFO_SYM.common;
    g_device.common.close = &DevClose;
    g_device.priv = reinterpret_cast<void*>(static_cast<uintptr_t>(0x700));
    g_device.ops = &g_ops;

    g_methods = {};
    g_methods.open = &FixtureOpen;

    HAL_MODULE_INFO_SYM = camera_module_t{};
    HAL_MODULE_INFO_SYM.common.tag = HARDWARE_MODULE_TAG;
    HAL_MODULE_INFO_SYM.common.module_api_version =
#if defined(WRAPPER_FIXTURE_API_25)
        CAMERA_MODULE_API_VERSION_2_5;
#else
        CAMERA_MODULE_API_VERSION_2_4;
#endif
    HAL_MODULE_INFO_SYM.common.hal_api_version = HARDWARE_HAL_API_VERSION;
    HAL_MODULE_INFO_SYM.common.id = CAMERA_HARDWARE_MODULE_ID;
    HAL_MODULE_INFO_SYM.common.name =
#if defined(WRAPPER_FIXTURE_B)
        "wrapper-fixture-B";
#else
        "wrapper-fixture-A";
#endif
    HAL_MODULE_INFO_SYM.common.author = "test";
    HAL_MODULE_INFO_SYM.common.methods = &g_methods;
    HAL_MODULE_INFO_SYM.open_legacy = &FixtureOpenLegacy;
    HAL_MODULE_INFO_SYM.get_number_of_cameras = &FixtureGetNumber;
    HAL_MODULE_INFO_SYM.get_camera_info = &FixtureGetInfo;
    HAL_MODULE_INFO_SYM.set_callbacks = &FixtureSetCallbacks;
    HAL_MODULE_INFO_SYM.get_vendor_tag_ops = &FixtureGetVendorTagOps;
    HAL_MODULE_INFO_SYM.set_torch_mode = &FixtureSetTorchMode;
    HAL_MODULE_INFO_SYM.init = &FixtureInit;
    HAL_MODULE_INFO_SYM.get_physical_camera_info = &FixtureGetPhysicalCameraInfo;
    HAL_MODULE_INFO_SYM.is_stream_combination_supported =
        &FixtureIsStreamCombinationSupported;
    HAL_MODULE_INFO_SYM.notify_device_state_change =
        &FixtureNotifyDeviceStateChange;
}
