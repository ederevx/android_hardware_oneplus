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

class CallbackLease final {
  public:
    static bool IsActive(const CallbackShim* shim) noexcept {
        for (const CallbackLease* current = Active();
             current != nullptr; current = current->previous_) {
            if (current->shim_ == shim) {
                return true;
            }
        }
        return false;
    }

    explicit CallbackLease(CallbackShim* shim) noexcept : shim_(shim) {
        uint32_t value = shim_->gate.load(std::memory_order_seq_cst);
        for (;;) {
            if ((value & kCallbackClosed) != 0 ||
                (value & kCallbackCountMask) == kCallbackCountMask) {
                return;
            }
            if (shim_->gate.compare_exchange_weak(
                    value, value + 1, std::memory_order_seq_cst,
                    std::memory_order_seq_cst)) {
                break;
            }
        }
        admitted_ = true;
        previous_ = Active();
        Active() = this;
        downstream_ = shim_->downstream.load(std::memory_order_seq_cst);
    }

    ~CallbackLease() noexcept {
        if (!admitted_) {
            return;
        }
        Active() = previous_;
        const uint32_t old =
            shim_->gate.fetch_sub(1, std::memory_order_seq_cst);
        if ((old & kCallbackDeferred) != 0 &&
            (old & kCallbackCountMask) == 1) {
            ReleaseClosedSlot(shim_);
        }
    }

    const camera3_callback_ops_t* downstream() const noexcept {
        return downstream_;
    }

  private:
    static CallbackLease*& Active() noexcept {
        static thread_local CallbackLease* current = nullptr;
        return current;
    }

    CallbackLease(const CallbackLease&);
    CallbackLease& operator=(const CallbackLease&);

    CallbackShim* shim_;
    CallbackLease* previous_ = nullptr;
    const camera3_callback_ops_t* downstream_ = nullptr;
    bool admitted_ = false;
};

CallbackShim* CallbackShimFromOps(
    const camera3_callback_ops_t* callbacks) noexcept {
    if (callbacks == nullptr) {
        return nullptr;
    }
    return reinterpret_cast<CallbackShim*>(
        const_cast<camera3_callback_ops_t*>(callbacks));
}

void ObserveBounded(CallbackShim& shim,
                    const camera3_capture_result_t* result) noexcept {
    OutputAccounting* accounting =
        shim.forwarder != nullptr ? shim.forwarder->accounting : nullptr;
    if (accounting == nullptr) {
        return;
    }
    if (result == nullptr) {
        accounting->ObserveInvalidResult();
        return;
    }
    const uint32_t stream_count =
        shim.stream_count.load(std::memory_order_acquire);
    const bool overflow =
        shim.stream_overflow.load(std::memory_order_acquire);
    const bool has_input_stream =
        shim.has_input_stream.load(std::memory_order_acquire);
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
                    shim.streams[j].stream.load(std::memory_order_relaxed);
                if (stream != nullptr && stream == buffer.stream) {
                    matched_formats[i] =
                        shim.streams[j].format.load(std::memory_order_relaxed);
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

bool IsCallbackActiveOnThisThread(const CallbackShim* shim) noexcept {
    return CallbackLease::IsActive(shim);
}

void ForwardProcessCaptureResult(const camera3_callback_ops_t* callbacks,
                                 const camera3_capture_result_t* result) noexcept {
    CallbackShim* shim = CallbackShimFromOps(callbacks);
    if (shim == nullptr) {
        return;
    }
    CallbackLease lease(shim);
    const camera3_callback_ops_t* downstream = lease.downstream();
    if (downstream == nullptr ||
        downstream->process_capture_result == nullptr) {
        return;
    }
    ObserveBounded(*shim, result);
    downstream->process_capture_result(downstream, result);
}

void ForwardNotify(const camera3_callback_ops_t* callbacks,
                   const camera3_notify_msg_t* msg) noexcept {
    CallbackShim* shim = CallbackShimFromOps(callbacks);
    if (shim == nullptr) {
        return;
    }
    CallbackLease lease(shim);
    const camera3_callback_ops_t* downstream = lease.downstream();
    if (downstream == nullptr || downstream->notify == nullptr) {
        return;
    }
    downstream->notify(downstream, msg);
}

camera3_buffer_request_status_t ForwardRequestStreamBuffers(
    const camera3_callback_ops_t* callbacks,
    uint32_t num_buffer_reqs,
    const camera3_buffer_request_t* buffer_reqs,
    uint32_t* num_returned_buf_reqs,
    camera3_stream_buffer_ret_t* returned_buf_reqs) noexcept {
    CallbackShim* shim = CallbackShimFromOps(callbacks);
    if (shim == nullptr) {
        return CAMERA3_BUF_REQ_FAILED_ILLEGAL_ARGUMENTS;
    }
    CallbackLease lease(shim);
    const camera3_callback_ops_t* downstream = lease.downstream();
    if (downstream == nullptr ||
        downstream->request_stream_buffers == nullptr) {
        if (num_returned_buf_reqs != nullptr) {
            *num_returned_buf_reqs = 0;
        }
        return CAMERA3_BUF_REQ_FAILED_UNKNOWN;
    }
    return downstream->request_stream_buffers(
        downstream, num_buffer_reqs, buffer_reqs,
        num_returned_buf_reqs, returned_buf_reqs);
}

void ForwardReturnStreamBuffers(
    const camera3_callback_ops_t* callbacks,
    uint32_t num_buffers,
    const camera3_stream_buffer_t* const* buffers) noexcept {
    CallbackShim* shim = CallbackShimFromOps(callbacks);
    if (shim == nullptr) {
        return;
    }
    CallbackLease lease(shim);
    const camera3_callback_ops_t* downstream = lease.downstream();
    if (downstream == nullptr ||
        downstream->return_stream_buffers == nullptr) {
        return;
    }
    downstream->return_stream_buffers(downstream, num_buffers, buffers);
}

}  // namespace opcamera
