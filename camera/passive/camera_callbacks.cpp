/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "opcamera/camera_forwarder.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace opcamera {

namespace {

DeviceSlot* SlotFromCallbacks(const camera3_callback_ops_t* callbacks) noexcept {
    if (callbacks == nullptr) {
        return nullptr;
    }
    const CallbackShim* shim = reinterpret_cast<const CallbackShim*>(callbacks);
    return shim->owner;
}

void ObserveBounded(DeviceSlot& slot,
                    const camera3_capture_result_t* result) noexcept {
    OutputAccounting* accounting =
        slot.forwarder != nullptr ? slot.forwarder->accounting : nullptr;
    if (accounting == nullptr) {
        return;
    }
    if (result == nullptr) {
        accounting->ObserveInvalidResult();
        return;
    }
    const uint32_t stream_count =
        slot.stream_count.load(std::memory_order_acquire);
    const bool overflow =
        slot.stream_overflow.load(std::memory_order_acquire);
    const bool has_input_stream =
        slot.has_input_stream.load(std::memory_order_acquire);
    const uint32_t num_outputs = result->num_output_buffers;
    const bool has_metadata = result->result != nullptr;
    const bool has_input = result->input_buffer != nullptr;
    bool valid = true;
    if (num_outputs > stream_count || num_outputs > kMaxStreams) {
        valid = false;
    }
    if (valid && num_outputs > 0 && result->output_buffers == nullptr) {
        valid = false;
    }
    if (valid && !has_metadata && num_outputs == 0 && !has_input) {
        valid = false;
    }
    if (valid && (has_metadata != (result->partial_result != 0))) {
        valid = false;
    }
    if (valid && has_input && !has_input_stream) {
        valid = false;
    }
    if (valid && overflow && num_outputs > 0) {
        valid = false;
    }
    int32_t matched_formats[kMaxStreams] = {};
    bool error_flags[kMaxStreams] = {};
    if (valid) {
        for (uint32_t i = 0; i < num_outputs; ++i) {
            const camera3_stream_buffer_t& buffer = result->output_buffers[i];
            if (buffer.stream == nullptr) {
                valid = false;
                break;
            }
            bool found = false;
            for (uint32_t j = 0; j < stream_count; ++j) {
                const camera3_stream_t* stream =
                    slot.streams[j].stream.load(std::memory_order_relaxed);
                if (stream != nullptr && stream == buffer.stream) {
                    matched_formats[i] =
                        slot.streams[j].format.load(std::memory_order_relaxed);
                    found = true;
                    break;
                }
            }
            if (!found ||
                (buffer.status != CAMERA3_BUFFER_STATUS_OK &&
                 buffer.status != CAMERA3_BUFFER_STATUS_ERROR)) {
                valid = false;
                break;
            }
            error_flags[i] = buffer.status == CAMERA3_BUFFER_STATUS_ERROR;
        }
    }
    if (!valid) {
        accounting->ObserveInvalidResult();
        return;
    }
    accounting->ObserveResult(num_outputs, has_metadata, has_input);
    for (uint32_t i = 0; i < num_outputs; ++i) {
        accounting->ObserveOutput(ClassifyFormat(matched_formats[i]),
                                  error_flags[i]);
    }
}

}  // namespace

void ForwardProcessCaptureResult(const camera3_callback_ops_t* callbacks,
                                 const camera3_capture_result_t* result) noexcept {
    DeviceSlot* slot = SlotFromCallbacks(callbacks);
    if (slot == nullptr) {
        return;
    }
    slot->in_flight.fetch_add(1, std::memory_order_acquire);
    const camera3_callback_ops_t* downstream =
        slot->downstream.load(std::memory_order_acquire);
    ObserveBounded(*slot, result);
    slot->in_flight.fetch_sub(1, std::memory_order_release);
    if (downstream != nullptr && downstream->process_capture_result != nullptr) {
        downstream->process_capture_result(downstream, result);
    }
}

void ForwardNotify(const camera3_callback_ops_t* callbacks,
                   const camera3_notify_msg_t* msg) noexcept {
    DeviceSlot* slot = SlotFromCallbacks(callbacks);
    if (slot == nullptr) {
        return;
    }
    slot->in_flight.fetch_add(1, std::memory_order_acquire);
    const camera3_callback_ops_t* downstream =
        slot->downstream.load(std::memory_order_acquire);
    slot->in_flight.fetch_sub(1, std::memory_order_release);
    if (downstream != nullptr && downstream->notify != nullptr) {
        downstream->notify(downstream, msg);
    }
}

camera3_buffer_request_status_t ForwardRequestStreamBuffers(
    const camera3_callback_ops_t* callbacks,
    uint32_t num_buffer_reqs,
    const camera3_buffer_request_t* buffer_reqs,
    uint32_t* num_returned_buf_reqs,
    camera3_stream_buffer_ret_t* returned_buf_reqs) noexcept {
    DeviceSlot* slot = SlotFromCallbacks(callbacks);
    if (slot == nullptr) {
        return CAMERA3_BUF_REQ_FAILED_ILLEGAL_ARGUMENTS;
    }
    slot->in_flight.fetch_add(1, std::memory_order_acquire);
    const camera3_callback_ops_t* downstream =
        slot->downstream.load(std::memory_order_acquire);
    slot->in_flight.fetch_sub(1, std::memory_order_release);
    if (downstream != nullptr &&
        downstream->request_stream_buffers != nullptr) {
        return downstream->request_stream_buffers(
            downstream, num_buffer_reqs, buffer_reqs,
            num_returned_buf_reqs, returned_buf_reqs);
    }
    return CAMERA3_BUF_REQ_FAILED_UNKNOWN;
}

void ForwardReturnStreamBuffers(
    const camera3_callback_ops_t* callbacks,
    uint32_t num_buffers,
    const camera3_stream_buffer_t* const* buffers) noexcept {
    DeviceSlot* slot = SlotFromCallbacks(callbacks);
    if (slot == nullptr) {
        return;
    }
    slot->in_flight.fetch_add(1, std::memory_order_acquire);
    const camera3_callback_ops_t* downstream =
        slot->downstream.load(std::memory_order_acquire);
    slot->in_flight.fetch_sub(1, std::memory_order_release);
    if (downstream != nullptr &&
        downstream->return_stream_buffers != nullptr) {
        downstream->return_stream_buffers(downstream, num_buffers, buffers);
    }
}

}  // namespace opcamera
