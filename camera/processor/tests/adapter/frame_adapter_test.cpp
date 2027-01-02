/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "opcamera_frame_adapter.h"

#include <cstdint>
#include <iostream>

namespace {

using opcamera::FrameAdapter;

struct FakeState {
    void *open_result = reinterpret_cast<void *>(static_cast<uintptr_t>(0x1234));
    void *seen_engine = nullptr;
    void *closed_engine = nullptr;
    int open_calls = 0;
    int process_calls = 0;
    int close_calls = 0;
    int status = opcamera::kFrameOk;
};

FakeState *g_state = nullptr;

void *FakeOpen() {
    ++g_state->open_calls;
    return g_state->open_result;
}

int FakeProcess(void *engine, const opcamera::FrameSet *) {
    ++g_state->process_calls;
    g_state->seen_engine = engine;
    return g_state->status;
}

void FakeClose(void *engine) {
    ++g_state->close_calls;
    g_state->closed_engine = engine;
}

opcamera::EngineOps FakeOps() {
    return {FakeOpen, FakeProcess, FakeClose};
}

void FillFrame(
    opcamera::Frame *frame,
    uint8_t *luma,
    uint8_t *u,
    uint8_t *v,
    int width = 4,
    int height = 3,
    int luma_stride = 8,
    int chroma_stride = 2
) {
    const int chroma_rows = (height + 1) / 2;
    frame->width = width;
    frame->height = height;
    frame->format = opcamera::kFormatYuv420Planar;
    frame->planes[0] = {
        luma,
        static_cast<int64_t>(luma_stride) * height,
        luma_stride,
        luma_stride * height,
    };
    frame->planes[1] = {
        u,
        static_cast<int64_t>(chroma_stride) * chroma_rows,
        chroma_stride,
        chroma_stride * chroma_rows,
    };
    frame->planes[2] = {
        v,
        static_cast<int64_t>(chroma_stride) * chroma_rows,
        chroma_stride,
        chroma_stride * chroma_rows,
    };
}

struct TestFrames {
    uint8_t luma[2][64]{};
    uint8_t u[2][64]{};
    uint8_t v[2][64]{};
    uint8_t output_luma[64]{};
    uint8_t output_u[64]{};
    uint8_t output_v[64]{};
    opcamera::FrameSet frames{};

    TestFrames() {
        frames.input_count = 2;
        for (int index = 0; index < 2; ++index) {
            FillFrame(&frames.inputs[index], luma[index], u[index], v[index]);
        }
        FillFrame(&frames.output, output_luma, output_u, output_v);
    }
};

int failures = 0;

void Expect(const char *name, bool condition) {
    std::cout << (condition ? "PASS " : "FAIL ") << name << "\n";
    if (!condition) {
        ++failures;
    }
}

void TestOpenUnavailable() {
    FakeState state;
    state.open_result = nullptr;
    g_state = &state;
    FrameAdapter adapter{};
    const bool opened = adapter.Open(FakeOps());
    adapter.Close();
    Expect(
        "openUnavailable",
        !opened && state.open_calls == 1 && state.close_calls == 0
    );
}

void TestValidTwoInputDispatch() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    const bool opened = adapter.Open(FakeOps());
    const int status = opened ? adapter.Process(test.frames) : opcamera::kFrameUnavailable;
    adapter.Close();
    Expect(
        "validTwoInputDispatch",
        opened && status == opcamera::kFrameOk && state.process_calls == 1 &&
            state.seen_engine == state.open_result &&
            state.close_calls == 1 && state.closed_engine == state.open_result
    );
}

void TestRejectsInvalidInputCount() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    adapter.Open(FakeOps());
    test.frames.input_count = 0;
    const int zero = adapter.Process(test.frames);
    test.frames.input_count = 5;
    const int five = adapter.Process(test.frames);
    adapter.Close();
    Expect(
        "rejectsInvalidInputCount",
        zero == opcamera::kFrameInvalid && five == opcamera::kFrameInvalid &&
            state.process_calls == 0
    );
}

void TestRejectsInvalidFormat() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    adapter.Open(FakeOps());
    test.frames.inputs[0].format = 0x22;
    const int status = adapter.Process(test.frames);
    adapter.Close();
    Expect(
        "rejectsInvalidFormat",
        status == opcamera::kFrameInvalid && state.process_calls == 0
    );
}

void TestRejectsNullPlane() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    adapter.Open(FakeOps());
    test.frames.inputs[0].planes[0].data = nullptr;
    const int status = adapter.Process(test.frames);
    adapter.Close();
    Expect(
        "rejectsNullPlane",
        status == opcamera::kFrameInvalid && state.process_calls == 0
    );
}

void TestRejectsLengthOverCapacity() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    adapter.Open(FakeOps());
    test.frames.inputs[1].planes[1].length =
        static_cast<int32_t>(test.frames.inputs[1].planes[1].capacity) + 1;
    const int status = adapter.Process(test.frames);
    adapter.Close();
    Expect(
        "rejectsLengthOverCapacity",
        status == opcamera::kFrameInvalid && state.process_calls == 0
    );
}

void TestRejectsLumaStride() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    adapter.Open(FakeOps());
    FillFrame(
        &test.frames.inputs[0],
        test.luma[0],
        test.u[0],
        test.v[0],
        8,
        2,
        4,
        4
    );
    const int status = adapter.Process(test.frames);
    adapter.Close();
    Expect(
        "rejectsLumaStride",
        status == opcamera::kFrameInvalid && state.process_calls == 0
    );
}

void TestRejectsChromaStride() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    adapter.Open(FakeOps());
    FillFrame(
        &test.frames.output,
        test.output_luma,
        test.output_u,
        test.output_v,
        8,
        2,
        8,
        1
    );
    const int status = adapter.Process(test.frames);
    adapter.Close();
    Expect(
        "rejectsChromaStride",
        status == opcamera::kFrameInvalid && state.process_calls == 0
    );
}

void TestRejectsShortPlane() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    adapter.Open(FakeOps());
    FillFrame(
        &test.frames.inputs[0],
        test.luma[0],
        test.u[0],
        test.v[0],
        4,
        4,
        8,
        2
    );
    test.frames.inputs[0].planes[0].length = 16;
    const int status = adapter.Process(test.frames);
    adapter.Close();
    Expect(
        "rejectsShortPlane",
        status == opcamera::kFrameInvalid && state.process_calls == 0
    );
}

void TestMapsUnknownStatus() {
    FakeState state;
    state.status = 42;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    adapter.Open(FakeOps());
    const int status = adapter.Process(test.frames);
    adapter.Close();
    Expect(
        "mapsUnknownStatus",
        status == opcamera::kFrameFailure && state.process_calls == 1
    );
}

void TestCloseClosesOnce() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    const bool opened = adapter.Open(FakeOps());
    adapter.Close();
    adapter.Close();
    Expect(
        "closeClosesOnce",
        opened && state.close_calls == 1 && state.closed_engine == state.open_result
    );
}

void TestProductionEngineUnavailable() {
    const opcamera::EngineOps &ops = opcamera::ProductionEngineOps();
    FrameAdapter adapter{};
    const bool opened = adapter.Open(ops);
    adapter.Close();
    Expect(
        "productionEngineUnavailable",
        ops.open() == nullptr && !opened
    );
}

void TestProcessBeforeOpenUnavailable() {
    FakeState state;
    g_state = &state;
    FrameAdapter adapter{};
    TestFrames test;
    const int status = adapter.Process(test.frames);
    adapter.Close();
    Expect(
        "processBeforeOpenUnavailable",
        status == opcamera::kFrameUnavailable && state.process_calls == 0
    );
}

}  // namespace

int main() {
    TestOpenUnavailable();
    TestValidTwoInputDispatch();
    TestRejectsInvalidInputCount();
    TestRejectsInvalidFormat();
    TestRejectsNullPlane();
    TestRejectsLengthOverCapacity();
    TestRejectsLumaStride();
    TestRejectsChromaStride();
    TestRejectsShortPlane();
    TestMapsUnknownStatus();
    TestCloseClosesOnce();
    TestProductionEngineUnavailable();
    TestProcessBeforeOpenUnavailable();
    if (failures != 0) {
        std::cout << failures << " failed\n";
        return 1;
    }
    std::cout << "13 passed\n";
    return 0;
}
