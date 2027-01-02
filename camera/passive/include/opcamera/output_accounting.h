/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef OPCAMERA_OUTPUT_ACCOUNTING_H
#define OPCAMERA_OUTPUT_ACCOUNTING_H

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace opcamera {

enum class OutputKind : uint8_t {
    Yuv420 = 0,
    ImplementationDefined,
    Blob,
    Raw,
    Other,
    Count,
};

constexpr size_t kOutputKindCount = static_cast<size_t>(OutputKind::Count);

// All counters are uint32_t and wrap modulo 2^32. A snapshot is consistent
// per counter, not across counters (relaxed loads).
struct OutputSnapshot {
    uint32_t result_callbacks = 0;
    uint32_t metadata_only_callbacks = 0;
    uint32_t output_buffers = 0;
    uint32_t error_buffers = 0;
    uint32_t input_buffers = 0;
    uint32_t invalid_results = 0;
    uint32_t kinds[kOutputKindCount] = {};
};

class OutputAccounting {
  public:
    OutputAccounting() noexcept;
    explicit OutputAccounting(const OutputSnapshot& initial) noexcept;
    OutputAccounting(const OutputAccounting&) = delete;
    OutputAccounting& operator=(const OutputAccounting&) = delete;

    // Each observation increments relaxed 32-bit atomics. Unsigned overflow
    // wraps modulo 2^32 by design; callers must not expect saturation.
    void ObserveResult(uint32_t output_buffer_count, bool has_metadata,
                       bool has_input_buffer) noexcept;
    // kind >= Count is normalized to Other.
    void ObserveOutput(OutputKind kind, bool error) noexcept;
    void ObserveInvalidResult() noexcept;
    OutputSnapshot Snapshot() const noexcept;

  private:
    using Counter = std::atomic<uint32_t>;

    Counter result_callbacks_{0};
    Counter metadata_only_callbacks_{0};
    Counter output_buffers_{0};
    Counter error_buffers_{0};
    Counter input_buffers_{0};
    Counter invalid_results_{0};
    Counter kinds_[kOutputKindCount] = {};

    static_assert(
        std::atomic<uint32_t>::is_always_lock_free,
        "ARM32 needs lock-free 32-bit atomics");
    static_assert(ATOMIC_INT_LOCK_FREE == 2, "int atomics must be always lock-free");
    static_assert(sizeof(std::atomic<uint32_t>) == sizeof(uint32_t),
                  "no hidden lock word in 32-bit counters");
};

OutputKind ClassifyFormat(int32_t hal_pixel_format) noexcept;

}  // namespace opcamera

#endif  // OPCAMERA_OUTPUT_ACCOUNTING_H
