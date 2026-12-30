/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "opcamera/output_accounting.h"

#include <system/graphics.h>

namespace opcamera {

OutputKind ClassifyFormat(int32_t format) noexcept {
    switch (format) {
        case HAL_PIXEL_FORMAT_YCbCr_420_888:
            return OutputKind::Yuv420;
        case HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED:
            return OutputKind::ImplementationDefined;
        case HAL_PIXEL_FORMAT_BLOB:
            return OutputKind::Blob;
        case HAL_PIXEL_FORMAT_RAW16:
        case HAL_PIXEL_FORMAT_RAW10:
        case HAL_PIXEL_FORMAT_RAW12:
        case HAL_PIXEL_FORMAT_RAW_OPAQUE:
            return OutputKind::Raw;
        default:
            return OutputKind::Other;
    }
}

OutputAccounting::OutputAccounting() noexcept {
    Counter* counters[] = {
        &result_callbacks_,
        &metadata_only_callbacks_,
        &output_buffers_,
        &error_buffers_,
        &input_buffers_,
        &invalid_results_,
    };
    for (Counter* counter : counters) {
        counter->store(0, std::memory_order_relaxed);
    }
    for (auto& kind : kinds_) {
        kind.store(0, std::memory_order_relaxed);
    }
}

OutputAccounting::OutputAccounting(const OutputSnapshot& initial) noexcept {
    result_callbacks_.store(initial.result_callbacks, std::memory_order_relaxed);
    metadata_only_callbacks_.store(initial.metadata_only_callbacks,
                                   std::memory_order_relaxed);
    output_buffers_.store(initial.output_buffers, std::memory_order_relaxed);
    error_buffers_.store(initial.error_buffers, std::memory_order_relaxed);
    input_buffers_.store(initial.input_buffers, std::memory_order_relaxed);
    invalid_results_.store(initial.invalid_results, std::memory_order_relaxed);
    for (size_t i = 0; i < kOutputKindCount; ++i) {
        kinds_[i].store(initial.kinds[i], std::memory_order_relaxed);
    }
}

void OutputAccounting::ObserveResult(uint32_t output_buffer_count,
                                     bool has_metadata,
                                     bool has_input_buffer) noexcept {
    result_callbacks_.fetch_add(1, std::memory_order_relaxed);
    if (has_metadata && output_buffer_count == 0 && !has_input_buffer) {
        metadata_only_callbacks_.fetch_add(1, std::memory_order_relaxed);
    }
    if (has_input_buffer) {
        input_buffers_.fetch_add(1, std::memory_order_relaxed);
    }
}

void OutputAccounting::ObserveOutput(OutputKind kind, bool error) noexcept {
    if (static_cast<size_t>(kind) >= kOutputKindCount) {
        kind = OutputKind::Other;
    }
    output_buffers_.fetch_add(1, std::memory_order_relaxed);
    kinds_[static_cast<size_t>(kind)].fetch_add(1, std::memory_order_relaxed);
    if (error) {
        error_buffers_.fetch_add(1, std::memory_order_relaxed);
    }
}

void OutputAccounting::ObserveInvalidResult() noexcept {
    invalid_results_.fetch_add(1, std::memory_order_relaxed);
}

OutputSnapshot OutputAccounting::Snapshot() const noexcept {
    OutputSnapshot snapshot;
    snapshot.result_callbacks =
        result_callbacks_.load(std::memory_order_relaxed);
    snapshot.metadata_only_callbacks =
        metadata_only_callbacks_.load(std::memory_order_relaxed);
    snapshot.output_buffers =
        output_buffers_.load(std::memory_order_relaxed);
    snapshot.error_buffers =
        error_buffers_.load(std::memory_order_relaxed);
    snapshot.input_buffers =
        input_buffers_.load(std::memory_order_relaxed);
    snapshot.invalid_results =
        invalid_results_.load(std::memory_order_relaxed);
    for (size_t i = 0; i < kOutputKindCount; ++i) {
        snapshot.kinds[i] = kinds_[i].load(std::memory_order_relaxed);
    }
    return snapshot;
}

}  // namespace opcamera
