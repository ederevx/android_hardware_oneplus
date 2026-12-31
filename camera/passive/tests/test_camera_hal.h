/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef OPCAMERA_TEST_CAMERA_HAL_H
#define OPCAMERA_TEST_CAMERA_HAL_H

#include <atomic>
#include <cstddef>
#include <cstdint>

#include <hardware/camera.h>
#include <hardware/camera3.h>
#include <hardware/camera_common.h>
#include <hardware/hardware.h>

#include "opcamera/camera_forwarder.h"
#include "opcamera/output_accounting.h"

namespace test_hal {

using opcamera::OutputAccounting;
using opcamera::OutputSnapshot;
using opcamera::OutputKind;

struct Recorder {
    hw_module_methods_t vendor_methods{};
    hw_device_t* next_device = nullptr;
    int next_open_rc = 0;
    int next_open_legacy_rc = 0;
    int open_calls = 0;
    int open_legacy_calls = 0;
    const hw_module_t* last_open_module = nullptr;
    const hw_module_t* last_open_legacy_module = nullptr;
    const char* last_open_id = nullptr;
    uint32_t last_open_legacy_version = 0;
};

inline Recorder g_recorder;

inline int FakeVendorOpen(const hw_module_t* module, const char* id,
                          hw_device_t** device) {
    ++g_recorder.open_calls;
    g_recorder.last_open_module = module;
    g_recorder.last_open_id = id;
    if (device != nullptr) {
        *device = g_recorder.next_device;
    }
    return g_recorder.next_open_rc;
}

inline int FakeVendorOpenLegacy(const hw_module_t* module, const char* id,
                                uint32_t hal_version, hw_device_t** device) {
    ++g_recorder.open_legacy_calls;
    g_recorder.last_open_legacy_module = module;
    g_recorder.last_open_id = id;
    g_recorder.last_open_legacy_version = hal_version;
    if (device != nullptr) {
        *device = g_recorder.next_device;
    }
    return g_recorder.next_open_legacy_rc;
}

inline int FakeGetNumber() { return 2; }
inline int FakeGetCameraInfo(int, camera_info*) { return 0; }
inline int FakeSetCallbacks(const camera_module_callbacks_t*) { return 0; }
inline void FakeGetVendorTagOps(vendor_tag_ops_t*) {}
inline int FakeSetTorchMode(const char*, bool) { return 0; }
inline int FakeInit() { return 0; }
inline int FakeGetPhysicalCameraInfo(int, camera_metadata_t**) { return 0; }
inline int FakeIsStreamCombinationSupported(
    int, const camera_stream_combination_t*) { return 0; }
inline void FakeNotifyDeviceStateChange(uint64_t) {}

inline void InitVendorModule(camera_module_t* module,
                             bool with_open_legacy = true,
                             bool with_open = true) {
    *module = camera_module_t{};
    module->common.tag = HARDWARE_MODULE_TAG;
    module->common.module_api_version = CAMERA_MODULE_API_VERSION_2_4;
    module->common.hal_api_version = HARDWARE_HAL_API_VERSION;
    module->common.id = "camera";
    module->common.name = "test-camera-module";
    module->common.author = "test";
    module->common.dso = reinterpret_cast<void*>(static_cast<uintptr_t>(0x501));
    g_recorder.vendor_methods = {};
    g_recorder.vendor_methods.open = with_open ? &FakeVendorOpen : nullptr;
    module->common.methods = &g_recorder.vendor_methods;
    module->open_legacy = with_open_legacy ? &FakeVendorOpenLegacy : nullptr;
    module->get_number_of_cameras = &FakeGetNumber;
    module->get_camera_info = &FakeGetCameraInfo;
    module->set_callbacks = &FakeSetCallbacks;
    module->get_vendor_tag_ops = &FakeGetVendorTagOps;
    module->set_torch_mode = &FakeSetTorchMode;
    module->init = &FakeInit;
    module->get_physical_camera_info = &FakeGetPhysicalCameraInfo;
    module->is_stream_combination_supported = &FakeIsStreamCombinationSupported;
    module->notify_device_state_change = &FakeNotifyDeviceStateChange;
    for (void*& value : module->reserved) {
        value = reinterpret_cast<void*>(static_cast<uintptr_t>(0x601));
    }
}

struct FakeDevice {
    camera3_device_t device{};
    camera3_device_ops_t ops{};
    const camera3_callback_ops_t* callbacks = nullptr;

    int initialize_calls = 0;
    int configure_calls = 0;
    camera3_stream_configuration_t* last_stream_list = nullptr;
    uint32_t last_operation_mode = 0;
    int register_calls = 0;
    const camera3_stream_buffer_set_t* last_buffer_set = nullptr;
    int construct_calls = 0;
    int last_type = 0;
    const camera_metadata_t* settings_ptr = nullptr;
    int process_calls = 0;
    camera3_capture_request_t* last_request = nullptr;
    const camera_metadata_t* last_request_settings = nullptr;
    uint32_t last_request_frame_number = 0;
    int vendor_tag_calls = 0;
    vendor_tag_query_ops_t* last_vendor_tag_ops = nullptr;
    int dump_calls = 0;
    int last_fd = 0;
    int flush_calls = 0;
    int signal_calls = 0;
    uint32_t last_signal_num = 0;
    const camera3_stream_t* const* last_signal_streams = nullptr;
    int reconfig_calls = 0;
    const camera_metadata_t* last_old_params = nullptr;
    const camera_metadata_t* last_new_params = nullptr;
    int close_calls = 0;
    int initialize_rc = 0;
    int configure_rc = 0;
    int register_rc = 0;
    int process_rc = 0;
    int flush_rc = 0;
    int reconfig_rc = 0;
    int close_rc = 0;
    bool notify_on_close = false;
    camera3_notify_msg_t close_notify_msg{};

    void Init(uint32_t version, bool with_optional_ops) {
        device = camera3_device_t{};
        ops = camera3_device_ops_t{};
        device.common.tag = HARDWARE_DEVICE_TAG;
        device.common.version = version;
        device.common.module = nullptr;
        device.common.close = &FakeClose;
        device.priv = reinterpret_cast<void*>(static_cast<uintptr_t>(0x700));
        device.ops = &ops;
        ops.initialize = &FakeInitialize;
        ops.configure_streams = &FakeConfigureStreams;
        ops.construct_default_request_settings = &FakeConstructSettings;
        ops.process_capture_request = &FakeProcessRequest;
        ops.get_metadata_vendor_tag_ops = &FakeGetMetadataVendorTagOps;
        ops.dump = &FakeDump;
        ops.flush = &FakeFlush;
        if (with_optional_ops) {
            ops.register_stream_buffers = &FakeRegisterStreamBuffers;
            ops.signal_stream_flush = &FakeSignalStreamFlush;
            ops.is_reconfiguration_required = &FakeIsReconfigurationRequired;
        }
        for (size_t i = 0; i < 6; ++i) {
            ops.reserved[i] = reinterpret_cast<void*>(
                static_cast<uintptr_t>(0x800 + i));
        }
    }

    static FakeDevice* FromDevice(const camera3_device_t* dev) {
        return reinterpret_cast<FakeDevice*>(const_cast<camera3_device_t*>(dev));
    }

    static int FakeInitialize(const camera3_device_t* dev,
                              const camera3_callback_ops_t* cb) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->initialize_calls;
        fake->callbacks = cb;
        return fake->initialize_rc;
    }

    static int FakeConfigureStreams(const camera3_device_t* dev,
                                    camera3_stream_configuration_t* list) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->configure_calls;
        fake->last_stream_list = list;
        fake->last_operation_mode = list != nullptr ? list->operation_mode : 0;
        return fake->configure_rc;
    }

    static int FakeRegisterStreamBuffers(
        const camera3_device_t* dev,
        const camera3_stream_buffer_set_t* set) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->register_calls;
        fake->last_buffer_set = set;
        return fake->register_rc;
    }

    static const camera_metadata_t* FakeConstructSettings(
        const camera3_device_t* dev, int type) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->construct_calls;
        fake->last_type = type;
        return fake->settings_ptr;
    }

    static int FakeProcessRequest(const camera3_device_t* dev,
                                  camera3_capture_request_t* request) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->process_calls;
        fake->last_request = request;
        fake->last_request_settings =
            request != nullptr ? request->settings : nullptr;
        fake->last_request_frame_number =
            request != nullptr ? request->frame_number : 0;
        return fake->process_rc;
    }

    static void FakeGetMetadataVendorTagOps(const camera3_device_t* dev,
                                            vendor_tag_query_ops_t* ops) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->vendor_tag_calls;
        fake->last_vendor_tag_ops = ops;
    }

    static void FakeDump(const camera3_device_t* dev, int fd) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->dump_calls;
        fake->last_fd = fd;
    }

    static int FakeFlush(const camera3_device_t* dev) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->flush_calls;
        return fake->flush_rc;
    }

    static void FakeSignalStreamFlush(const camera3_device_t* dev,
                                      uint32_t num_streams,
                                      const camera3_stream_t* const* streams) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->signal_calls;
        fake->last_signal_num = num_streams;
        fake->last_signal_streams = streams;
    }

    static int FakeIsReconfigurationRequired(
        const camera3_device_t* dev,
        const camera_metadata_t* old_params,
        const camera_metadata_t* new_params) {
        FakeDevice* fake = FromDevice(dev);
        ++fake->reconfig_calls;
        fake->last_old_params = old_params;
        fake->last_new_params = new_params;
        return fake->reconfig_rc;
    }

    static int FakeClose(hw_device_t* hw) {
        FakeDevice* fake = reinterpret_cast<FakeDevice*>(hw);
        ++fake->close_calls;
        if (fake->notify_on_close && fake->callbacks != nullptr &&
            fake->callbacks->notify != nullptr) {
            fake->callbacks->notify(fake->callbacks, &fake->close_notify_msg);
        }
        return fake->close_rc;
    }
};

struct FakeHalDevice {
    hw_device_t common{};
};

inline int FakeHalClose(hw_device_t*) { return 0; }

inline void InitHalDevice(FakeHalDevice* device, uint32_t version) {
    device->common = hw_device_t{};
    device->common.tag = HARDWARE_DEVICE_TAG;
    device->common.version = version;
    device->common.close = &FakeHalClose;
}

struct FrameworkRecorder {
    camera3_callback_ops_t ops{};
    std::atomic<int> result_calls{0};
    std::atomic<int> notify_calls{0};
    const camera3_capture_result_t* last_result = nullptr;
    const camera3_notify_msg_t* last_msg = nullptr;
    const camera3_notify_msg_t* notify_history[32] = {};
    int notify_history_count = 0;
    int request_calls = 0;
    uint32_t last_request_num = 0;
    const camera3_buffer_request_t* last_request_reqs = nullptr;
    uint32_t* last_request_returned = nullptr;
    camera3_stream_buffer_ret_t* last_request_returned_bufs = nullptr;
    int return_calls = 0;
    uint32_t last_return_num = 0;
    const camera3_stream_buffer_t* const* last_return_buffers = nullptr;
    camera3_buffer_request_status_t request_status = CAMERA3_BUF_REQ_OK;
    bool close_on_result = false;
    hw_device_t* reentrant_close_device = nullptr;
    int reentrant_close_rc = 0;
    OutputAccounting* accounting = nullptr;
    uint32_t accounting_result_callbacks_at_downstream = 0;
    uint32_t accounting_output_buffers_at_downstream = 0;

    void Init(bool include_buffer_management = true) {
        ops = camera3_callback_ops_t{};
        ops.process_capture_result = &FakeFrameworkResult;
        ops.notify = &FakeFrameworkNotify;
        if (include_buffer_management) {
            ops.request_stream_buffers = &FakeFrameworkRequestBuffers;
            ops.return_stream_buffers = &FakeFrameworkReturnBuffers;
        }
    }

    static FrameworkRecorder* FromOps(const camera3_callback_ops_t* ops) {
        return reinterpret_cast<FrameworkRecorder*>(
            const_cast<camera3_callback_ops_t*>(ops));
    }

    static void FakeFrameworkResult(const camera3_callback_ops_t* ops,
                                    const camera3_capture_result_t* result) {
        FrameworkRecorder* rec = FromOps(ops);
        rec->result_calls.fetch_add(1, std::memory_order_relaxed);
        rec->last_result = result;
        if (rec->accounting != nullptr) {
            rec->accounting_result_callbacks_at_downstream =
                rec->accounting->Snapshot().result_callbacks;
            rec->accounting_output_buffers_at_downstream =
                rec->accounting->Snapshot().output_buffers;
        }
        if (rec->close_on_result && rec->reentrant_close_device != nullptr) {
            rec->close_on_result = false;
            rec->reentrant_close_rc =
                rec->reentrant_close_device->close(rec->reentrant_close_device);
        }
    }

    static void FakeFrameworkNotify(const camera3_callback_ops_t* ops,
                                    const camera3_notify_msg_t* msg) {
        FrameworkRecorder* rec = FromOps(ops);
        rec->notify_calls.fetch_add(1, std::memory_order_relaxed);
        rec->last_msg = msg;
        if (rec->notify_history_count < 32) {
            rec->notify_history[rec->notify_history_count++] = msg;
        }
    }

    static camera3_buffer_request_status_t FakeFrameworkRequestBuffers(
        const camera3_callback_ops_t* ops,
        uint32_t num_buffer_reqs,
        const camera3_buffer_request_t* buffer_reqs,
        uint32_t* num_returned_buf_reqs,
        camera3_stream_buffer_ret_t* returned_buf_reqs) {
        FrameworkRecorder* rec = FromOps(ops);
        ++rec->request_calls;
        rec->last_request_num = num_buffer_reqs;
        rec->last_request_reqs = buffer_reqs;
        rec->last_request_returned = num_returned_buf_reqs;
        rec->last_request_returned_bufs = returned_buf_reqs;
        if (num_returned_buf_reqs != nullptr) {
            *num_returned_buf_reqs = 7;
        }
        return rec->request_status;
    }

    static void FakeFrameworkReturnBuffers(
        const camera3_callback_ops_t* ops,
        uint32_t num_buffers,
        const camera3_stream_buffer_t* const* buffers) {
        FrameworkRecorder* rec = FromOps(ops);
        ++rec->return_calls;
        rec->last_return_num = num_buffers;
        rec->last_return_buffers = buffers;
    }
};

static_assert(offsetof(FrameworkRecorder, ops) == 0,
              "FrameworkRecorder must start with callback ops");

}  // namespace test_hal

#endif  // OPCAMERA_TEST_CAMERA_HAL_H
