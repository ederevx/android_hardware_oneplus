/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef OPCAMERA_CAMERA_FORWARDER_H
#define OPCAMERA_CAMERA_FORWARDER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <hardware/camera3.h>
#include <hardware/camera_common.h>
#include <hardware/hardware.h>

#include "opcamera/output_accounting.h"

namespace opcamera {

inline constexpr size_t kMaxDevices = 4;
inline constexpr size_t kMaxStreams = 16;

enum class SlotState : uint8_t {
    Free = 0,
    Claimed = 1,
    Live = 2,
    Poisoned = 3,
};

struct StreamEntry {
    std::atomic<const camera3_stream_t*> stream{nullptr};
    std::atomic<int32_t> format{0};
    std::atomic<int32_t> stream_type{0};
};

struct DeviceSlot;

struct CallbackShim {
    camera3_callback_ops_t ops{};
    DeviceSlot* owner = nullptr;
};

struct DeviceSlot {
    camera3_device_t device{};
    camera3_device_ops_t ops{};
    CallbackShim callbacks{};
    camera3_device_t* vendor = nullptr;
    std::atomic<const camera3_callback_ops_t*> downstream{nullptr};
    std::atomic<uint32_t> stream_count{0};
    std::atomic<bool> stream_overflow{false};
    std::atomic<bool> has_input_stream{false};
    StreamEntry streams[kMaxStreams];
    std::atomic<uint32_t> in_flight{0};
    std::atomic<uint8_t> state{static_cast<uint8_t>(SlotState::Free)};
    struct ForwarderState* forwarder = nullptr;
};

struct ForwarderState {
    camera_module_t module{};
    hw_module_methods_t methods{};
    const camera_module_t* vendor = nullptr;
    OutputAccounting* accounting = nullptr;
    hw_module_t* public_module = nullptr;
    void (*dump_observer)(int fd, const struct DumpSnapshot& snapshot,
                          void* context) = nullptr;
    void* dump_context = nullptr;
    std::atomic<uint32_t> wrapped_devices{0};
    std::atomic<uint32_t> unsupported_version_passthroughs{0};
    std::atomic<uint32_t> session_capacity_passthroughs{0};
    std::atomic<uint32_t> stream_config_overflow{0};
    DeviceSlot slots[kMaxDevices];
};

struct DumpSnapshot {
    OutputSnapshot output{};
    uint32_t wrapped_devices = 0;
    uint32_t unsupported_version_passthroughs = 0;
    uint32_t session_capacity_passthroughs = 0;
    uint32_t stream_config_overflow = 0;
};

using DumpObserver = void (*)(int fd, const DumpSnapshot& snapshot,
                              void* context);

class CameraForwarder {
  public:
    // The vendor, accounting and optional public module must outlive this
    // forwarder and every outstanding device and callback.
    CameraForwarder(const camera_module_t& vendor,
                    OutputAccounting& accounting,
                    hw_module_t* public_module = nullptr,
                    DumpObserver dump_observer = nullptr,
                    void* dump_context = nullptr) noexcept;
    CameraForwarder(const CameraForwarder&) = delete;
    CameraForwarder& operator=(const CameraForwarder&) = delete;

    const camera_module_t& module() const noexcept { return state_.module; }
    const camera_module_t& vendor() const noexcept { return *state_.vendor; }
    size_t live_sessions() const noexcept;

  private:
    ForwarderState state_;
};

bool IsWrappableDevice(const hw_device_t* device,
                       ForwarderState* state = nullptr) noexcept;
const camera3_device_t* UnwrapVendorDevice(const hw_device_t* maybe_wrapper) noexcept;
hw_device_t* MaybeWrapOpenedDevice(ForwarderState* state, hw_device_t* device) noexcept;

void ForwardProcessCaptureResult(const camera3_callback_ops_t* callbacks,
                                 const camera3_capture_result_t* result) noexcept;
void ForwardNotify(const camera3_callback_ops_t* callbacks,
                   const camera3_notify_msg_t* msg) noexcept;
camera3_buffer_request_status_t ForwardRequestStreamBuffers(
    const camera3_callback_ops_t* callbacks,
    uint32_t num_buffer_reqs,
    const camera3_buffer_request_t* buffer_reqs,
    uint32_t* num_returned_buf_reqs,
    camera3_stream_buffer_ret_t* returned_buf_reqs) noexcept;
void ForwardReturnStreamBuffers(const camera3_callback_ops_t* callbacks,
                                uint32_t num_buffers,
                                const camera3_stream_buffer_t* const* buffers) noexcept;

static_assert(std::is_standard_layout_v<CallbackShim>,
              "CallbackShim must be standard layout");
static_assert(offsetof(CallbackShim, ops) == 0,
              "CallbackShim ops must be at offset zero");
static_assert(std::is_standard_layout_v<DeviceSlot>,
              "DeviceSlot must be standard layout");
static_assert(offsetof(DeviceSlot, device) == 0,
              "DeviceSlot device must be at offset zero");
static_assert(std::is_standard_layout_v<ForwarderState>,
              "ForwarderState must be standard layout");
static_assert(offsetof(ForwarderState, module) == 0,
              "ForwarderState module must be at offset zero");
static_assert(offsetof(camera_module_t, common) == 0,
              "camera_module_t common must be at offset zero");

}  // namespace opcamera

#endif  // OPCAMERA_CAMERA_FORWARDER_H
