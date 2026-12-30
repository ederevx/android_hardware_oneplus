/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "opcamera/camera_forwarder.h"

#include <atomic>
#include <cerrno>
#include <cstdint>

namespace opcamera {

namespace {

ForwarderState* StateFromModule(const hw_module_t* module) noexcept {
    return reinterpret_cast<ForwarderState*>(const_cast<hw_module_t*>(module));
}

int OpenTrampoline(const hw_module_t* module, const char* id,
                   hw_device_t** device) noexcept {
    if (module == nullptr || device == nullptr) {
        return -EINVAL;
    }
    ForwarderState* state = StateFromModule(module);
    if (state == nullptr || state->vendor == nullptr) {
        return -EINVAL;
    }
    const hw_module_methods_t* methods = state->vendor->common.methods;
    if (methods == nullptr || methods->open == nullptr) {
        return -ENOSYS;
    }
    const int rc = methods->open(&state->vendor->common, id, device);
    if (rc != 0 || device == nullptr || *device == nullptr) {
        return rc;
    }
    hw_device_t* wrapped = MaybeWrapOpenedDevice(state, *device);
    if (wrapped != nullptr) {
        *device = wrapped;
    }
    return rc;
}

int OpenLegacyTrampoline(const hw_module_t* module, const char* id,
                         uint32_t hal_version, hw_device_t** device) noexcept {
    if (module == nullptr || device == nullptr) {
        return -EINVAL;
    }
    ForwarderState* state = StateFromModule(module);
    if (state == nullptr || state->vendor == nullptr ||
        state->vendor->open_legacy == nullptr) {
        return -ENOSYS;
    }
    const int rc = state->vendor->open_legacy(
        &state->vendor->common, id, hal_version, device);
    if (rc != 0 || device == nullptr || *device == nullptr) {
        return rc;
    }
    hw_device_t* wrapped = MaybeWrapOpenedDevice(state, *device);
    if (wrapped != nullptr) {
        *device = wrapped;
    }
    return rc;
}

}  // namespace

CameraForwarder::CameraForwarder(const camera_module_t& vendor,
                                 OutputAccounting& accounting,
                                 hw_module_t* public_module,
                                 DumpObserver dump_observer,
                                 void* dump_context) noexcept {
    state_.module = vendor;
    state_.vendor = &vendor;
    state_.accounting = &accounting;
    state_.public_module =
        public_module != nullptr ? public_module : &state_.module.common;
    state_.dump_observer = dump_observer;
    state_.dump_context = dump_context;
    state_.wrapped_devices.store(0, std::memory_order_relaxed);
    state_.unsupported_version_passthroughs.store(0, std::memory_order_relaxed);
    state_.session_capacity_passthroughs.store(0, std::memory_order_relaxed);
    state_.stream_config_overflow.store(0, std::memory_order_relaxed);
    state_.methods = {};
    if (vendor.common.methods != nullptr) {
        state_.methods = *vendor.common.methods;
    }
    state_.methods.open = (vendor.common.methods != nullptr &&
                           vendor.common.methods->open != nullptr)
                              ? &OpenTrampoline
                              : nullptr;
    state_.module.common.methods = &state_.methods;
    state_.module.open_legacy =
        vendor.open_legacy != nullptr ? &OpenLegacyTrampoline : nullptr;
#if defined(OPCAMERA_HOST_TEST)
    state_.on_drain_wait = nullptr;
    state_.drain_context = nullptr;
    state_.drain_budget_ms = kCallbackDrainBudgetMs;
#endif
    state_.next_shim.store(0, std::memory_order_relaxed);
    for (CallbackShim& shim : state_.shims) {
        shim.owner = nullptr;
        shim.forwarder = nullptr;
        shim.downstream.store(nullptr, std::memory_order_relaxed);
        shim.gate.store(0, std::memory_order_relaxed);
        shim.stream_count.store(0, std::memory_order_relaxed);
        shim.stream_overflow.store(false, std::memory_order_relaxed);
        shim.has_input_stream.store(false, std::memory_order_relaxed);
        shim.ops = {};
        for (StreamEntry& entry : shim.streams) {
            entry.stream.store(nullptr, std::memory_order_relaxed);
            entry.format.store(0, std::memory_order_relaxed);
            entry.stream_type.store(0, std::memory_order_relaxed);
        }
    }
    for (DeviceSlot& slot : state_.slots) {
        slot.callbacks = nullptr;
        slot.vendor = nullptr;
        slot.state.store(static_cast<uint8_t>(SlotState::Free),
                         std::memory_order_relaxed);
        slot.forwarder = &state_;
    }
}

size_t CameraForwarder::live_sessions() const noexcept {
    size_t count = 0;
    for (const DeviceSlot& slot : state_.slots) {
        if (slot.state.load(std::memory_order_acquire) ==
            static_cast<uint8_t>(SlotState::Live)) {
            ++count;
        }
    }
    return count;
}

#if defined(OPCAMERA_HOST_TEST)
void CameraForwarder::SetDrainWait(void (*observer)(void*),
                                   void* context) noexcept {
    state_.on_drain_wait = observer;
    state_.drain_context = context;
}

void CameraForwarder::SetDrainBudgetMs(uint32_t budget_ms) noexcept {
    state_.drain_budget_ms = budget_ms;
}
#endif

}  // namespace opcamera
