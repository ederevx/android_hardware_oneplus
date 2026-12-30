/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "opcamera/camera_forwarder.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <pthread.h>
#include <signal.h>
#include <time.h>

namespace opcamera {

namespace {

// Bounds wrapper close waiting for a stalled callback without blocking camera availability.
constexpr std::chrono::milliseconds kCallbackDrainBudget{100};

DeviceSlot* SlotFromDevice(const camera3_device_t* device) noexcept {
    return reinterpret_cast<DeviceSlot*>(const_cast<camera3_device_t*>(device));
}

int InitializeTrampoline(const camera3_device_t* device,
                         const camera3_callback_ops_t* callback_ops) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    CallbackShim* shim = slot != nullptr ? slot->callbacks : nullptr;
    if (slot == nullptr || shim == nullptr || slot->vendor == nullptr ||
        slot->vendor->ops == nullptr ||
        slot->vendor->ops->initialize == nullptr) {
        return -EINVAL;
    }
    if (callback_ops == nullptr) {
        shim->downstream.store(nullptr, std::memory_order_seq_cst);
        return slot->vendor->ops->initialize(slot->vendor, nullptr);
    }
    shim->ops.process_capture_result = &ForwardProcessCaptureResult;
    shim->ops.notify = &ForwardNotify;
    shim->ops.request_stream_buffers =
        callback_ops->request_stream_buffers != nullptr
            ? &ForwardRequestStreamBuffers
            : nullptr;
    shim->ops.return_stream_buffers =
        callback_ops->return_stream_buffers != nullptr
            ? &ForwardReturnStreamBuffers
            : nullptr;
    shim->downstream.store(callback_ops, std::memory_order_seq_cst);
    return slot->vendor->ops->initialize(slot->vendor, &shim->ops);
}

int ConfigureStreamsTrampoline(const camera3_device_t* device,
                               camera3_stream_configuration_t* stream_list) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    CallbackShim* shim = slot != nullptr ? slot->callbacks : nullptr;
    if (slot == nullptr || shim == nullptr || slot->vendor == nullptr ||
        slot->vendor->ops == nullptr ||
        slot->vendor->ops->configure_streams == nullptr) {
        return -EINVAL;
    }
    const int rc = slot->vendor->ops->configure_streams(slot->vendor, stream_list);
    if (rc != 0) {
        return rc;
    }
    uint32_t num_streams = 0;
    camera3_stream_t* const* streams = nullptr;
    if (stream_list != nullptr) {
        num_streams = stream_list->num_streams;
        streams = stream_list->streams;
    }
    const uint32_t stored = num_streams > kMaxStreams ? kMaxStreams : num_streams;
    bool has_input = false;
    for (uint32_t i = 0; i < stored; ++i) {
        const camera3_stream_t* stream =
            (streams != nullptr) ? streams[i] : nullptr;
        shim->streams[i].stream.store(stream, std::memory_order_relaxed);
        if (stream != nullptr) {
            shim->streams[i].format.store(stream->format,
                                          std::memory_order_relaxed);
            shim->streams[i].stream_type.store(stream->stream_type,
                                               std::memory_order_relaxed);
            if (stream->stream_type == CAMERA3_STREAM_INPUT ||
                stream->stream_type == CAMERA3_STREAM_BIDIRECTIONAL) {
                has_input = true;
            }
        } else {
            shim->streams[i].format.store(0, std::memory_order_relaxed);
            shim->streams[i].stream_type.store(0, std::memory_order_relaxed);
        }
    }
    shim->stream_overflow.store(num_streams > kMaxStreams,
                                std::memory_order_relaxed);
    if (num_streams > kMaxStreams && shim->forwarder != nullptr) {
        shim->forwarder->stream_config_overflow.fetch_add(
            1, std::memory_order_relaxed);
    }
    shim->has_input_stream.store(has_input, std::memory_order_relaxed);
    shim->stream_count.store(stored, std::memory_order_release);
    return rc;
}

int RegisterStreamBuffersTrampoline(
    const camera3_device_t* device,
    const camera3_stream_buffer_set_t* buffer_set) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    if (slot == nullptr || slot->vendor == nullptr ||
        slot->vendor->ops == nullptr ||
        slot->vendor->ops->register_stream_buffers == nullptr) {
        return -EINVAL;
    }
    return slot->vendor->ops->register_stream_buffers(slot->vendor, buffer_set);
}

const camera_metadata_t* ConstructDefaultRequestSettingsTrampoline(
    const camera3_device_t* device, int type) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    if (slot == nullptr || slot->vendor == nullptr ||
        slot->vendor->ops == nullptr ||
        slot->vendor->ops->construct_default_request_settings == nullptr) {
        return nullptr;
    }
    return slot->vendor->ops->construct_default_request_settings(slot->vendor,
                                                                  type);
}

int ProcessCaptureRequestTrampoline(
    const camera3_device_t* device,
    camera3_capture_request_t* request) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    if (slot == nullptr || slot->vendor == nullptr ||
        slot->vendor->ops == nullptr ||
        slot->vendor->ops->process_capture_request == nullptr) {
        return -EINVAL;
    }
    return slot->vendor->ops->process_capture_request(slot->vendor, request);
}

void GetMetadataVendorTagOpsTrampoline(const camera3_device_t* device,
                                       vendor_tag_query_ops_t* ops) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    if (slot == nullptr || slot->vendor == nullptr ||
        slot->vendor->ops == nullptr ||
        slot->vendor->ops->get_metadata_vendor_tag_ops == nullptr) {
        return;
    }
    slot->vendor->ops->get_metadata_vendor_tag_ops(slot->vendor, ops);
}

class DumpSigpipeGuard {
  public:
    DumpSigpipeGuard() noexcept {
        const int saved_errno = errno;
        sigset_t pipe_set;
        if (BuildPipeSet(pipe_set)) {
            sigset_t previous;
            if (::pthread_sigmask(SIG_BLOCK, &pipe_set, &previous) == 0) {
                installed_ = true;
                was_blocked_ = ::sigismember(&previous, SIGPIPE) == 1;
                sigset_t pending;
                was_pending_ = ::sigpending(&pending) != 0 ||
                               ::sigismember(&pending, SIGPIPE) == 1;
            }
        }
        errno = saved_errno;
    }

    ~DumpSigpipeGuard() noexcept {
        const int saved_errno = errno;
        if (installed_) {
            if (!was_pending_) {
                ConsumePending();
            }
            if (!was_blocked_) {
                sigset_t pending;
                const bool still_pending =
                    ::sigpending(&pending) != 0 ||
                    ::sigismember(&pending, SIGPIPE) == 1;
                sigset_t pipe_set;
                if (!still_pending && BuildPipeSet(pipe_set)) {
                    (void)::pthread_sigmask(SIG_UNBLOCK, &pipe_set, nullptr);
                }
            }
        }
        errno = saved_errno;
    }

    DumpSigpipeGuard(const DumpSigpipeGuard&) = delete;
    DumpSigpipeGuard& operator=(const DumpSigpipeGuard&) = delete;

  private:
    static bool BuildPipeSet(sigset_t& set) noexcept {
        return ::sigemptyset(&set) == 0 &&
               ::sigaddset(&set, SIGPIPE) == 0;
    }

    static void ConsumePending() noexcept {
        sigset_t pipe_set;
        if (!BuildPipeSet(pipe_set)) {
            return;
        }
        const timespec zero{0, 0};
        for (;;) {
            const int signal_number =
                ::sigtimedwait(&pipe_set, nullptr, &zero);
            if (signal_number == SIGPIPE) {
                return;
            }
            if (signal_number < 0 && errno == EINTR) {
                continue;
            }
            return;
        }
    }

    bool installed_ = false;
    bool was_blocked_ = false;
    bool was_pending_ = false;
};

void DumpTrampoline(const camera3_device_t* device, int fd) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    if (slot == nullptr) {
        return;
    }
    DumpSigpipeGuard sigpipe_guard;
    if (slot->vendor != nullptr && slot->vendor->ops != nullptr &&
        slot->vendor->ops->dump != nullptr) {
        slot->vendor->ops->dump(slot->vendor, fd);
    }
    ForwarderState* forwarder = slot->forwarder;
    if (forwarder == nullptr || forwarder->dump_observer == nullptr) {
        return;
    }
    DumpSnapshot snapshot{};
    if (forwarder->accounting != nullptr) {
        snapshot.output = forwarder->accounting->Snapshot();
    }
    snapshot.wrapped_devices =
        forwarder->wrapped_devices.load(std::memory_order_relaxed);
    snapshot.unsupported_version_passthroughs =
        forwarder->unsupported_version_passthroughs.load(
            std::memory_order_relaxed);
    snapshot.session_capacity_passthroughs =
        forwarder->session_capacity_passthroughs.load(
            std::memory_order_relaxed);
    snapshot.stream_config_overflow =
        forwarder->stream_config_overflow.load(std::memory_order_relaxed);
    forwarder->dump_observer(fd, snapshot, forwarder->dump_context);
}

int FlushTrampoline(const camera3_device_t* device) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    if (slot == nullptr || slot->vendor == nullptr ||
        slot->vendor->ops == nullptr ||
        slot->vendor->ops->flush == nullptr) {
        return -EINVAL;
    }
    return slot->vendor->ops->flush(slot->vendor);
}

void SignalStreamFlushTrampoline(const camera3_device_t* device,
                                 uint32_t num_streams,
                                 const camera3_stream_t* const* streams) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    if (slot == nullptr || slot->vendor == nullptr ||
        slot->vendor->ops == nullptr ||
        slot->vendor->ops->signal_stream_flush == nullptr) {
        return;
    }
    slot->vendor->ops->signal_stream_flush(slot->vendor, num_streams, streams);
}

int IsReconfigurationRequiredTrampoline(
    const camera3_device_t* device,
    const camera_metadata_t* old_session_params,
    const camera_metadata_t* new_session_params) noexcept {
    DeviceSlot* slot = SlotFromDevice(device);
    if (slot == nullptr || slot->vendor == nullptr ||
        slot->vendor->ops == nullptr ||
        slot->vendor->ops->is_reconfiguration_required == nullptr) {
        return -EINVAL;
    }
    return slot->vendor->ops->is_reconfiguration_required(
        slot->vendor, old_session_params, new_session_params);
}

CallbackShim* ReserveCallbackShim(ForwarderState& state) noexcept {
    uint32_t index = state.next_shim.load(std::memory_order_relaxed);
    while (index < static_cast<uint32_t>(kMaxCallbackShims)) {
        if (state.next_shim.compare_exchange_weak(
                index, index + 1, std::memory_order_relaxed,
                std::memory_order_relaxed)) {
            return &state.shims[index];
        }
    }
    return nullptr;
}

void DeferClosedSlot(CallbackShim* shim) noexcept {
    const uint32_t old =
        shim->gate.fetch_or(kCallbackDeferred, std::memory_order_seq_cst);
    if ((old & kCallbackCountMask) == 0) {
        ReleaseClosedSlot(shim);
    }
}

bool DrainCallbacks(ForwarderState* forwarder, CallbackShim* shim) noexcept {
#if defined(OPCAMERA_HOST_TEST)
    const std::chrono::milliseconds budget(
        forwarder != nullptr ? forwarder->drain_budget_ms : 100);
#else
    const std::chrono::milliseconds budget = kCallbackDrainBudget;
#endif
    bool hook_ran = false;
    std::chrono::steady_clock::time_point deadline{};
    for (;;) {
        if ((shim->gate.load(std::memory_order_seq_cst) &
             kCallbackCountMask) == 0) {
            return true;
        }
        if (!hook_ran) {
            hook_ran = true;
#if defined(OPCAMERA_HOST_TEST)
            if (forwarder != nullptr && forwarder->on_drain_wait != nullptr) {
                forwarder->on_drain_wait(forwarder->drain_context);
            }
#endif
            deadline = std::chrono::steady_clock::now() + budget;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        const timespec pause{0, 1000000};
        ::nanosleep(&pause, nullptr);
    }
}

int WrapperClose(hw_device_t* hw_device) noexcept {
    if (hw_device == nullptr) {
        return -EINVAL;
    }
    DeviceSlot* slot = reinterpret_cast<DeviceSlot*>(hw_device);
    uint8_t expected = static_cast<uint8_t>(SlotState::Live);
    if (!slot->state.compare_exchange_strong(
            expected, static_cast<uint8_t>(SlotState::Closing),
            std::memory_order_acq_rel, std::memory_order_acquire)) {
        return -EBUSY;
    }
    CallbackShim* shim = slot->callbacks;
    camera3_device_t* vendor = slot->vendor;
    int rc = -ENOSYS;
    if (vendor != nullptr && vendor->common.close != nullptr) {
        rc = vendor->common.close(&vendor->common);
    }
    if (shim != nullptr) {
        shim->gate.fetch_or(kCallbackClosed, std::memory_order_seq_cst);
        shim->downstream.exchange(nullptr, std::memory_order_seq_cst);
        if (IsCallbackActiveOnThisThread(shim)) {
            DeferClosedSlot(shim);
        } else if (DrainCallbacks(slot->forwarder, shim)) {
            ReleaseClosedSlot(shim);
        } else {
            DeferClosedSlot(shim);
        }
    } else {
        slot->vendor = nullptr;
        slot->forwarder = nullptr;
        slot->state.store(static_cast<uint8_t>(SlotState::Free),
                          std::memory_order_release);
    }
    return rc;
}

}  // namespace

void ReleaseClosedSlot(CallbackShim* shim) noexcept {
    if (shim == nullptr) {
        return;
    }
    DeviceSlot* slot = shim->owner;
    if (slot == nullptr) {
        return;
    }
    slot->vendor = nullptr;
    slot->callbacks = nullptr;
    slot->forwarder = nullptr;
    slot->state.store(static_cast<uint8_t>(SlotState::Free),
                      std::memory_order_release);
}

bool IsWrappableDevice(const hw_device_t* device,
                       ForwarderState* state) noexcept {
    if (device == nullptr || device->tag != HARDWARE_DEVICE_TAG ||
        device->close == nullptr) {
        return false;
    }
    if (device->version < CAMERA_DEVICE_API_VERSION_3_2 ||
        device->version > CAMERA_DEVICE_API_VERSION_3_6) {
        if (state != nullptr) {
            state->unsupported_version_passthroughs.fetch_add(
                1, std::memory_order_relaxed);
        }
        return false;
    }
    const camera3_device_t* device3 =
        reinterpret_cast<const camera3_device_t*>(device);
    return device3->ops != nullptr;
}

const camera3_device_t* UnwrapVendorDevice(
    const hw_device_t* maybe_wrapper) noexcept {
    if (maybe_wrapper == nullptr || maybe_wrapper->close != &WrapperClose) {
        return nullptr;
    }
    const DeviceSlot* slot = reinterpret_cast<const DeviceSlot*>(maybe_wrapper);
    return slot->vendor;
}

hw_device_t* MaybeWrapOpenedDevice(ForwarderState* state,
                                   hw_device_t* device) noexcept {
    if (state == nullptr || !IsWrappableDevice(device, state)) {
        return nullptr;
    }
    DeviceSlot* slot = nullptr;
    for (DeviceSlot& candidate : state->slots) {
        uint8_t expected = static_cast<uint8_t>(SlotState::Free);
        if (candidate.state.compare_exchange_strong(
                expected, static_cast<uint8_t>(SlotState::Claimed),
                std::memory_order_acq_rel, std::memory_order_acquire)) {
            slot = &candidate;
            break;
        }
    }
    if (slot == nullptr) {
        state->session_capacity_passthroughs.fetch_add(
            1, std::memory_order_relaxed);
        return nullptr;
    }
    camera3_device_t* vendor = reinterpret_cast<camera3_device_t*>(device);
    const camera3_device_ops_t* vendor_ops = vendor->ops;
    if (vendor_ops == nullptr) {
        slot->state.store(static_cast<uint8_t>(SlotState::Free),
                          std::memory_order_release);
        return nullptr;
    }
    CallbackShim* shim = ReserveCallbackShim(*state);
    if (shim == nullptr) {
        slot->state.store(static_cast<uint8_t>(SlotState::Free),
                          std::memory_order_release);
        state->session_capacity_passthroughs.fetch_add(
            1, std::memory_order_relaxed);
        return nullptr;
    }
    slot->callbacks = shim;
    slot->vendor = vendor;
    slot->forwarder = state;
    shim->owner = slot;
    shim->forwarder = state;
    shim->downstream.store(nullptr, std::memory_order_relaxed);
    shim->gate.store(0, std::memory_order_relaxed);
    shim->stream_count.store(0, std::memory_order_relaxed);
    shim->stream_overflow.store(false, std::memory_order_relaxed);
    shim->has_input_stream.store(false, std::memory_order_relaxed);
    shim->ops = {};
    for (StreamEntry& entry : shim->streams) {
        entry.stream.store(nullptr, std::memory_order_relaxed);
        entry.format.store(0, std::memory_order_relaxed);
        entry.stream_type.store(0, std::memory_order_relaxed);
    }
    camera3_device_ops_t* wrapper_ops = &slot->ops;
    *wrapper_ops = *vendor_ops;
    wrapper_ops->initialize =
        vendor_ops->initialize != nullptr ? &InitializeTrampoline : nullptr;
    wrapper_ops->configure_streams =
        vendor_ops->configure_streams != nullptr
            ? &ConfigureStreamsTrampoline
            : nullptr;
    wrapper_ops->register_stream_buffers =
        vendor_ops->register_stream_buffers != nullptr
            ? &RegisterStreamBuffersTrampoline
            : nullptr;
    wrapper_ops->construct_default_request_settings =
        vendor_ops->construct_default_request_settings != nullptr
            ? &ConstructDefaultRequestSettingsTrampoline
            : nullptr;
    wrapper_ops->process_capture_request =
        vendor_ops->process_capture_request != nullptr
            ? &ProcessCaptureRequestTrampoline
            : nullptr;
    wrapper_ops->get_metadata_vendor_tag_ops =
        vendor_ops->get_metadata_vendor_tag_ops != nullptr
            ? &GetMetadataVendorTagOpsTrampoline
            : nullptr;
    wrapper_ops->dump =
        vendor_ops->dump != nullptr ? &DumpTrampoline : nullptr;
    wrapper_ops->flush =
        vendor_ops->flush != nullptr ? &FlushTrampoline : nullptr;
    wrapper_ops->signal_stream_flush =
        vendor_ops->signal_stream_flush != nullptr
            ? &SignalStreamFlushTrampoline
            : nullptr;
    wrapper_ops->is_reconfiguration_required =
        vendor_ops->is_reconfiguration_required != nullptr
            ? &IsReconfigurationRequiredTrampoline
            : nullptr;
    slot->device = *vendor;
    slot->device.common.module = state->public_module;
    slot->device.common.close = &WrapperClose;
    slot->device.ops = wrapper_ops;
    state->wrapped_devices.fetch_add(1, std::memory_order_relaxed);
    slot->state.store(static_cast<uint8_t>(SlotState::Live),
                      std::memory_order_release);
    return &slot->device.common;
}

}  // namespace opcamera
