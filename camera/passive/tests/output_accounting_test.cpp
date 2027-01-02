/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "opcamera/output_accounting.h"

#include <climits>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <system/graphics.h>
#include <thread>
#include <vector>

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

using opcamera::ClassifyFormat;
using opcamera::OutputAccounting;
using opcamera::OutputKind;
using opcamera::OutputSnapshot;

void TestClassifyFormat() {
    Check(ClassifyFormat(HAL_PIXEL_FORMAT_YCbCr_420_888) == OutputKind::Yuv420,
          "YCbCr_420_888 maps to Yuv420");
    Check(ClassifyFormat(HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED) ==
              OutputKind::ImplementationDefined,
          "IMPLEMENTATION_DEFINED maps to ImplementationDefined");
    Check(ClassifyFormat(HAL_PIXEL_FORMAT_BLOB) == OutputKind::Blob,
          "BLOB maps to Blob");
    Check(ClassifyFormat(HAL_PIXEL_FORMAT_RAW16) == OutputKind::Raw,
          "RAW16 maps to Raw");
    Check(ClassifyFormat(HAL_PIXEL_FORMAT_RAW10) == OutputKind::Raw,
          "RAW10 maps to Raw");
    Check(ClassifyFormat(HAL_PIXEL_FORMAT_RAW12) == OutputKind::Raw,
          "RAW12 maps to Raw");
    Check(ClassifyFormat(HAL_PIXEL_FORMAT_RAW_OPAQUE) == OutputKind::Raw,
          "RAW_OPAQUE maps to Raw");
    Check(ClassifyFormat(HAL_PIXEL_FORMAT_RGBA_8888) == OutputKind::Other,
          "RGBA_8888 maps to Other");
    Check(ClassifyFormat(0) == OutputKind::Other, "zero format maps to Other");
    Check(ClassifyFormat(-1) == OutputKind::Other, "negative format maps to Other");
    Check(ClassifyFormat(INT32_MIN) == OutputKind::Other,
          "INT32_MIN format maps to Other");
}

void TestObservationAndSnapshot() {
    OutputAccounting accounting;
    accounting.ObserveResult(0, true, false);
    accounting.ObserveResult(0, false, false);
    accounting.ObserveResult(0, true, true);
    accounting.ObserveResult(2, true, false);
    accounting.ObserveOutput(OutputKind::Yuv420, false);
    accounting.ObserveOutput(OutputKind::ImplementationDefined, false);
    accounting.ObserveOutput(OutputKind::Blob, true);
    accounting.ObserveOutput(OutputKind::Raw, false);
    accounting.ObserveOutput(OutputKind::Other, true);
    accounting.ObserveOutput(static_cast<OutputKind>(99), false);
    accounting.ObserveInvalidResult();
    accounting.ObserveInvalidResult();
    const OutputSnapshot snapshot = accounting.Snapshot();
    Check(snapshot.result_callbacks == 4, "result callbacks count");
    Check(snapshot.metadata_only_callbacks == 1,
          "metadata-only count requires metadata, zero outputs and no input");
    Check(snapshot.input_buffers == 1, "input buffer count");
    Check(snapshot.output_buffers == 6, "output buffer count");
    Check(snapshot.error_buffers == 2, "error buffer count");
    Check(snapshot.invalid_results == 2, "invalid result count");
    Check(snapshot.kinds[static_cast<size_t>(OutputKind::Yuv420)] == 1,
          "Yuv420 kind count");
    Check(snapshot.kinds[static_cast<size_t>(OutputKind::ImplementationDefined)] == 1,
          "ImplementationDefined kind count");
    Check(snapshot.kinds[static_cast<size_t>(OutputKind::Blob)] == 1,
          "Blob kind count");
    Check(snapshot.kinds[static_cast<size_t>(OutputKind::Raw)] == 1,
          "Raw kind count");
    Check(snapshot.kinds[static_cast<size_t>(OutputKind::Other)] == 2,
          "Other kind count includes out-of-range kind");

    accounting.ObserveInvalidResult();
    const OutputSnapshot later = accounting.Snapshot();
    Check(later.invalid_results == 3, "new observations update snapshot");
    Check(snapshot.invalid_results == 2, "old snapshot remains unchanged");
}

void TestModuloOverflow() {
    OutputSnapshot initial;
    initial.result_callbacks = UINT32_MAX;
    initial.metadata_only_callbacks = UINT32_MAX;
    initial.output_buffers = UINT32_MAX;
    initial.error_buffers = UINT32_MAX;
    initial.input_buffers = UINT32_MAX;
    initial.invalid_results = UINT32_MAX;
    for (uint32_t& kind : initial.kinds) {
        kind = UINT32_MAX;
    }
    OutputAccounting accounting(initial);
    accounting.ObserveResult(0, true, true);
    accounting.ObserveOutput(OutputKind::Yuv420, true);
    accounting.ObserveInvalidResult();
    const OutputSnapshot first = accounting.Snapshot();
    Check(first.result_callbacks == 0, "result_callbacks wraps modulo 2^32");
    Check(first.output_buffers == 0, "output_buffers wraps modulo 2^32");
    Check(first.error_buffers == 0, "error_buffers wraps modulo 2^32");
    Check(first.input_buffers == 0, "input_buffers wraps modulo 2^32");
    Check(first.invalid_results == 0, "invalid_results wraps modulo 2^32");
    Check(first.kinds[static_cast<size_t>(OutputKind::Yuv420)] == 0,
          "output kind counter wraps modulo 2^32");
    accounting.ObserveResult(0, true, false);
    Check(accounting.Snapshot().metadata_only_callbacks == 0,
          "metadata_only_callbacks wraps modulo 2^32");
}

void TestConcurrentObservation() {
    OutputAccounting accounting;
    constexpr int kThreads = 4;
    constexpr int kIterations = 100000;
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&accounting]() {
            for (int j = 0; j < kIterations; ++j) {
                accounting.ObserveResult(1, false, false);
                accounting.ObserveOutput(OutputKind::Yuv420, false);
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    const OutputSnapshot snapshot = accounting.Snapshot();
    Check(snapshot.result_callbacks ==
              static_cast<uint32_t>(kThreads * kIterations),
          "concurrent result callbacks give exact total");
    Check(snapshot.output_buffers ==
              static_cast<uint32_t>(kThreads * kIterations),
          "concurrent output buffers give exact total");
    Check(snapshot.kinds[static_cast<size_t>(OutputKind::Yuv420)] ==
              static_cast<uint32_t>(kThreads * kIterations),
          "concurrent kind counts give exact total");
}

}  // namespace

int main() {
    TestClassifyFormat();
    TestObservationAndSnapshot();
    TestModuloOverflow();
    TestConcurrentObservation();
    if (g_failures != 0) {
        std::printf("%d failed\n", g_failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
