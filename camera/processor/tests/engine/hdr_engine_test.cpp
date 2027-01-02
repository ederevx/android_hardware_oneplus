/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

#include "opcamera_hdr_engine.h"
#include "opcamera_hdr_luma.h"
#include "include/op_hdr_abi.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

using namespace opcamera::hdr;
namespace abi = ::oneplus::hdr::abi;

constexpr uint8_t kIso617[32] = {
    0x23, 0x0f, 0x0b, 0xdf, 0x1a, 0x9f, 0xce, 0x04,
    0xc1, 0x75, 0x60, 0xf6, 0x42, 0x27, 0x4d, 0x99,
    0xaf, 0xc6, 0xb3, 0xd9, 0xfd, 0x21, 0x9e, 0x8b,
    0x60, 0xd7, 0x5a, 0x8d, 0x29, 0xe9, 0x2d, 0xca
};

constexpr uint8_t kFrontPack[32] = {
    0x3a, 0x8a, 0x69, 0x75, 0x55, 0xca, 0x20, 0x2c,
    0x0e, 0xb9, 0x11, 0xc8, 0x56, 0xa0, 0x2b, 0x7c,
    0xfe, 0x0c, 0x18, 0x85, 0xe5, 0x25, 0x2f, 0xe3,
    0x14, 0xcd, 0xa4, 0x89, 0xbe, 0xf9, 0xf6, 0x76
};

constexpr uint8_t kNativeHash[32] = {
    0xaf, 0x31, 0xff, 0x17, 0xef, 0xac, 0xe3, 0xed,
    0xfa, 0x97, 0x68, 0xae, 0x84, 0x1a, 0x33, 0x67,
    0xa3, 0x54, 0x47, 0x2e, 0x94, 0x49, 0x35, 0xc7,
    0xc5, 0xdb, 0x5c, 0xe2, 0x94, 0xdd, 0x9a, 0x90
};

struct FakeState {
    int open_calls = 0;
    int close_calls = 0;
    int sym_calls = 0;
    int wrapper_calls = 0;
    int init_calls = 0;
    bool verify_result = true;
    bool debug_props_clear = true;
    bool use_hash_allowlist = false;
    uint8_t allowed_hash[32] = {};
    HdrEngine *close_engine = nullptr;
    bool close_result = false;
    bool nested_busy = false;
    bool write_output = true;
    int write_mode = 0;
    int nested_result = -1;
    uint64_t now = 1000;
    uint64_t now_after = 1000;
    bool advanced = false;
    HdrDeviceVariant variant = HdrDeviceVariant::Dumpling;
    HdrEngine *engine = nullptr;
    HdrJob nested_job = {};
    uint8_t *out_ptr = nullptr;
    const uint8_t **nested_frames = nullptr;
    uint8_t *nested_out = nullptr;
    uint32_t wrapper_calls_bit = 0;
    uint32_t observed_iso = 0;
    int alloc_calls = 0;
    int free_calls = 0;
    int fail_alloc_at = -1;
    uint8_t *scratch[3] = {nullptr, nullptr, nullptr};
    const uint8_t *caller_frames[3] = {nullptr, nullptr, nullptr};
    bool descriptors_use_scratch = false;
    bool scratch_copy_exact = false;
    bool mutate_scratch_dark_light = false;
};

FakeState *g_state = nullptr;

void *FakeOpen(void *, const char *, int) {
    ++g_state->open_calls;
    return reinterpret_cast<void *>(0x1000);
}

void FakeClose(void *, void *) {
    ++g_state->close_calls;
}

void FakeInit() {
    ++g_state->init_calls;
}

void FakeWrapper(::oneplus::hdr::abi::JobPrefix32 *job,
                 ::oneplus::hdr::abi::Frame32 *output,
                 void *context) {
    ++g_state->wrapper_calls;
    if (job == nullptr || output == nullptr || context == nullptr) {
        return;
    }
    g_state->observed_iso = job->isoCandidate;
    // Record the observed descriptor order by comparing the low 32-bit
    // addresses of the four stack descriptors surrounding output.
    const ::oneplus::hdr::abi::Frame32 *base = output - 3;
    const uint32_t addresses[4] = {
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&base[0])),
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&base[1])),
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&base[2])),
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&base[3])),
    };
    uint32_t order[3] = {
        UINT32_MAX, UINT32_MAX, UINT32_MAX,
    };
    for (int i = 0; i < 3; ++i) {
        for (int index = 0; index < 4; ++index) {
            if (job->frames[i] == addresses[index]) {
                order[i] = static_cast<uint32_t>(index);
            }
        }
    }
    bool selectors_ok = true;
    for (size_t i = 0; i < 4; ++i) {
        selectors_ok = selectors_ok &&
                base[i].formatSelector ==
                        ::oneplus::hdr::abi::kDescriptorSelectorZero &&
                base[i].unknown40 == 0;
    }
    if (job->frameCount == 3 && job->word1bc == 0 &&
        job->word1c0 == 0 && job->word1c4 == 2 &&
        job->rotationCandidate == 0 && selectors_ok &&
        memcmp(job->name04, "imx398\0\0", 8) == 0 &&
        memcmp(job->name24, "imx398\0\0", 8) == 0 &&
        order[0] == 0 && order[1] == 2 && order[2] == 1) {
        g_state->wrapper_calls_bit = 1;
    }
    const uint32_t y_bytes_all = ::oneplus::hdr::abi::kWidth *
            ::oneplus::hdr::abi::kHeight;
    if (g_state->scratch[0] && g_state->scratch[1] &&
        g_state->scratch[2]) {
        bool uses = true;
        bool exact = true;
        for (int i = 0; i < 3; ++i) {
            const uint32_t s = static_cast<uint32_t>(
                    reinterpret_cast<uintptr_t>(g_state->scratch[i]));
            const uint32_t c = static_cast<uint32_t>(
                    reinterpret_cast<uintptr_t>(
                            g_state->scratch[i] + y_bytes_all));
            uses = uses && base[i].y.data == s && base[i].base == s &&
                    base[i].chroma.data == c;
            if (g_state->caller_frames[i] != nullptr) {
                uses = uses && base[i].y.data != static_cast<uint32_t>(
                        reinterpret_cast<uintptr_t>(
                                g_state->caller_frames[i]));
                exact = exact && memcmp(g_state->scratch[i],
                        g_state->caller_frames[i], kHdrFrameBytes) == 0;
            }
        }
        g_state->descriptors_use_scratch = uses;
        g_state->scratch_copy_exact = exact;
    }
    if (g_state->write_output && g_state->out_ptr != nullptr) {
        uint8_t *out = g_state->out_ptr;
        const uint32_t y_bytes = ::oneplus::hdr::abi::kWidth *
                ::oneplus::hdr::abi::kHeight;
        switch (g_state->write_mode) {
            case 1:
                memset(out, 0x00, kHdrFrameBytes);
                memset(out + y_bytes, 0x80, kHdrFrameBytes - y_bytes);
                break;
            case 2:
                memset(out + y_bytes, 0x3c, kHdrFrameBytes - y_bytes);
                break;
            case 3:
                memset(out, 0x00, kHdrFrameBytes);
                out[0] = 1;
                out[y_bytes - 1] = 1;
                memset(out + y_bytes, 0x80, kHdrFrameBytes - y_bytes);
                break;
            default:
                memset(out, 0x3c, kHdrFrameBytes);
                break;
        }
        if (g_state->mutate_scratch_dark_light &&
            g_state->scratch[0] != nullptr &&
            g_state->scratch[2] != nullptr) {
            memset(g_state->scratch[0], 6, kHdrFrameBytes);
            memcpy(g_state->scratch[2], g_state->scratch[0],
                   kHdrFrameBytes);
            memset(out, 6, y_bytes);
            memset(out + y_bytes, 0x80, kHdrFrameBytes - y_bytes);
        }
    }
    if (g_state->close_engine != nullptr) {
        g_state->close_result = g_state->close_engine->Close();
        g_state->close_engine = nullptr;
    }
    if (g_state->nested_busy && g_state->engine != nullptr &&
        g_state->nested_frames != nullptr) {
        g_state->nested_result = g_state->engine->Process(
                g_state->nested_job, g_state->nested_frames,
                g_state->nested_out);
    }
}

void *FakeSym(void *, void *, const char *name) {
    ++g_state->sym_calls;
    if (name != nullptr &&
        (strcmp(name, "do_hdr") == 0 ||
         strcmp(name, "do_vdhdr") == 0)) {
        return reinterpret_cast<void *>(&FakeWrapper);
    }
    return reinterpret_cast<void *>(&FakeInit);
}

const char *FakeError(void *) {
    return "fake";
}

const char *FakeSource(void *, void *) {
    return "/vendor/lib/libopcamera_native_modules.so";
}

uint64_t FakeMonotonic(void *) {
    if (!g_state->advanced) {
        g_state->advanced = true;
        return g_state->now;
    }
    return g_state->now_after;
}

bool FakeVerify(void *, const char *, const uint8_t expected[32]) {
    if (!g_state->verify_result) {
        return false;
    }
    if (!g_state->use_hash_allowlist) {
        return true;
    }
    return memcmp(expected, g_state->allowed_hash, 32) == 0;
}

bool FakeNarrow(void *, const void *ptr, uint32_t *out) {
    if (ptr == nullptr || out == nullptr) {
        return false;
    }
    *out = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ptr));
    return true;
}

bool FakeIs32Bit(void *) {
    return true;
}

bool FakeDebugPropsClear(void *) {
    return g_state->debug_props_clear;
}

HdrDeviceVariant FakeReadDeviceVariant(void *) {
    return g_state->variant;
}

void *FakeAllocScratch(void *, size_t bytes) {
    const int index = g_state->alloc_calls++;
    if (index == g_state->fail_alloc_at) {
        return nullptr;
    }
    uint8_t *ptr = static_cast<uint8_t *>(malloc(bytes));
    g_state->scratch[index % 3] = ptr;
    return ptr;
}

void FakeFreeScratch(void *, void *ptr) {
    if (ptr != nullptr) {
        ++g_state->free_calls;
    }
    free(ptr);
}

HdrEngineOps MakeOps() {
    HdrEngineOps ops = {};
    ops.open = FakeOpen;
    ops.close = FakeClose;
    ops.sym = FakeSym;
    ops.error = FakeError;
    ops.symbol_source = FakeSource;
    ops.monotonic_ms = FakeMonotonic;
    ops.verify_file = FakeVerify;
    ops.narrow_address = FakeNarrow;
    ops.is_32bit = FakeIs32Bit;
    ops.debug_props_clear = FakeDebugPropsClear;
    ops.read_device_variant = FakeReadDeviceVariant;
    ops.alloc_scratch = FakeAllocScratch;
    ops.free_scratch = FakeFreeScratch;
    return ops;
}

HdrQualificationRecord MakeRecord() {
    HdrQualificationRecord record = {};
    record.variant = HdrDeviceVariant::Dumpling;
    record.route = kRouteRearArcSoft;
    record.cameraId = 0;
    record.facing = 0;
    record.width = kMaxHdrWidth;
    record.height = kMaxHdrHeight;
    memcpy(record.sensorName, "imx398\0\0", 8);
    memcpy(record.nativeModuleSha256, kNativeHash, 32);
    memcpy(record.calibrationSha256, kIso617, 32);
    record.wrapperCompletionProven = true;
    record.outputValidated = true;
    return record;
}

void InitEngine(HdrEngine *engine, const HdrEngineOps &ops,
                const HdrQualificationRecord *records, size_t count) {
    memset(engine, 0, sizeof(*engine));
    engine->Init(ops, nullptr, records, count);
}

HdrJob MakeJob() {
    HdrJob job = {};
    job.cameraId = 0;
    job.facing = 0;
    job.width = kMaxHdrWidth;
    job.height = kMaxHdrHeight;
    job.outMaxBytes = kHdrFrameBytes;
    job.flags = 0x3;
    job.frameCount = 3;
    job.exposureNs[0] = 14995398u;
    job.exposureNs[1] = 59990824u;
    job.exposureNs[2] = 239990992u;
    job.sensitivity[0] = 400u;
    job.sensitivity[1] = 3200u;
    job.sensitivity[2] = 6400u;
    job.aeComp[0] = -2;
    job.aeComp[1] = 0;
    job.aeComp[2] = 2;
    memcpy(job.sensorName, "imx398\0\0", 8);
    memcpy(job.digest, kNativeHash, 32);
    job.deadlineMs = 5000;
    return job;
}

int Fail(const char *name) {
    printf("FAIL %s\n", name);
    return 1;
}

int Run() {
    int failures = 0;
    FakeState state;
    g_state = &state;
    HdrEngineOps ops = MakeOps();
    HdrQualificationRecord record = MakeRecord();
    HdrJob job = MakeJob();
    uint8_t *frames_storage[3] = {
        static_cast<uint8_t *>(malloc(kHdrFrameBytes)),
        static_cast<uint8_t *>(malloc(kHdrFrameBytes)),
        static_cast<uint8_t *>(malloc(kHdrFrameBytes)),
    };
    const uint8_t *frames[3] = {
        frames_storage[0], frames_storage[1], frames_storage[2]
    };
    uint8_t *output = static_cast<uint8_t *>(malloc(kHdrFrameBytes));
    if (output == nullptr || frames_storage[0] == nullptr ||
        frames_storage[1] == nullptr || frames_storage[2] == nullptr) {
        free(frames_storage[0]);
        free(frames_storage[1]);
        free(frames_storage[2]);
        free(output);
        return 1;
    }
    for (uint8_t *frame : frames_storage) {
        memset(frame, 0x3c, kHdrFrameBytes);
    }
    state.out_ptr = output;

    {
        FakeState empty_state;
        g_state = &empty_state;
        HdrEngine engine;
        InitEngine(&engine, ops, nullptr, 0);
        if (engine.Open() != kHdrUnqualified) {
            failures += Fail("unqualifiedOpen");
        }
        if (empty_state.open_calls != 0) {
            failures += Fail("unqualifiedDoesNotLoad");
        }
    }
    g_state = &state;
    {
        HdrQualificationRecord disabled = record;
        disabled.wrapperCompletionProven = false;
        FakeState disabled_state;
        disabled_state.out_ptr = output;
        g_state = &disabled_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &disabled, 1);
        if (engine.Open() != kHdrUnqualified ||
            disabled_state.open_calls != 0 ||
            disabled_state.wrapper_calls != 0) {
            failures += Fail("unprovenRecordRejected");
        }
    }
    g_state = &state;
    {
        FakeState success_state;
        success_state.out_ptr = output;
        for (size_t i = 0; i < 3; ++i) {
            success_state.caller_frames[i] = frames[i];
        }
        g_state = &success_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrOk) {
            failures += Fail("openSuccess");
        }
        const LumaStats input_before =
                MeasureLuma(frames[0], kMaxHdrWidth, kMaxHdrHeight);
        success_state.engine = &engine;
        if (engine.Process(job, frames, output) != kHdrOk) {
            failures += Fail("processSuccess");
        }
        if (success_state.wrapper_calls != 1 ||
            success_state.wrapper_calls_bit != 1 ||
            success_state.observed_iso != 0) {
            failures += Fail("wrapperLayout");
        }
        if (!success_state.descriptors_use_scratch ||
            !success_state.scratch_copy_exact ||
            success_state.alloc_calls != 3 ||
            success_state.free_calls != 3) {
            failures += Fail("scratchDescriptors");
        }
        const LumaStats input_after =
                MeasureLuma(frames[0], kMaxHdrWidth, kMaxHdrHeight);
        if (input_before.count != input_after.count ||
            input_before.sum != input_after.sum ||
            input_before.maximum != input_after.maximum ||
            input_before.minimum != input_after.minimum) {
            failures += Fail("lumaInputBuffersUnmodified");
        }
        engine.Close();
        if (success_state.close_calls != 1) {
            failures += Fail("successClose");
        }
    }
    {
        FakeState production_state;
        production_state.out_ptr = output;
        g_state = &production_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        HdrJob production_job = MakeJob();
        for (size_t i = 0; i < kHdrFrameCount; ++i) {
            production_job.sensitivity[i] = 3200u;
        }
        if (engine.Open() != kHdrOk ||
            engine.Process(production_job, frames, output) != kHdrOk ||
            production_state.wrapper_calls != 1 ||
            production_state.wrapper_calls_bit != 1 ||
            production_state.observed_iso != 0u) {
            failures += Fail("productionSensitivityAccepted");
        }
        engine.Close();
    }
    {
        FakeState state_no_write;
        state_no_write.out_ptr = output;
        state_no_write.write_output = false;
        g_state = &state_no_write;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrOk ||
            engine.Process(job, frames, output) != kHdrOutputInvalid) {
            failures += Fail("outputInvalid");
        }
        if (state_no_write.alloc_calls != 3 ||
            state_no_write.free_calls != 3) {
            failures += Fail("outputInvalidScratchFreed");
        }
        engine.Close();
    }
    {
        const int modes[] = {1, 2, 3};
        const char *names[] = {"zeroYRejected", "poisonYRejected",
                               "sparseYRejected"};
        for (size_t index = 0; index < 3; ++index) {
            FakeState mode_state;
            mode_state.out_ptr = output;
            mode_state.write_mode = modes[index];
            g_state = &mode_state;
            HdrEngine engine;
            InitEngine(&engine, ops, &record, 1);
            if (engine.Open() != kHdrOk ||
                engine.Process(job, frames, output) != kHdrOutputInvalid) {
                failures += Fail(names[index]);
            }
            if (mode_state.alloc_calls != 3 || mode_state.free_calls != 3) {
                failures += Fail("invalidModeScratchFreed");
            }
            engine.Close();
        }
    }
    {
        for (int fail_index = 0; fail_index < 3; ++fail_index) {
            FakeState fail_state;
            fail_state.out_ptr = output;
            fail_state.fail_alloc_at = fail_index;
            g_state = &fail_state;
            memset(output, 0x11, kHdrFrameBytes);
            HdrEngine engine;
            InitEngine(&engine, ops, &record, 1);
            if (engine.Open() != kHdrOk ||
                engine.Process(job, frames, output) != kHdrFailure ||
                fail_state.wrapper_calls != 0 ||
                fail_state.free_calls != fail_index ||
                output[0] != 0x11) {
                failures += Fail("scratchAllocFailure");
            }
            fail_state.fail_alloc_at = -1;
            if (engine.Process(job, frames, output) != kHdrOk ||
                fail_state.free_calls != fail_index + 3) {
                failures += Fail("scratchAllocRecovery");
            }
            engine.Close();
        }
    }
    {
        HdrEngineOps missing_alloc = ops;
        missing_alloc.alloc_scratch = nullptr;
        FakeState state_missing_alloc;
        state_missing_alloc.out_ptr = output;
        g_state = &state_missing_alloc;
        HdrEngine engine;
        InitEngine(&engine, missing_alloc, &record, 1);
        if (engine.Open() != kHdrOk ||
            engine.Process(job, frames, output) != kHdrFailure ||
            state_missing_alloc.wrapper_calls != 0) {
            failures += Fail("scratchMissingAllocHook");
        }
        engine.Close();
        HdrEngineOps missing_free = ops;
        missing_free.free_scratch = nullptr;
        FakeState state_missing_free;
        state_missing_free.out_ptr = output;
        g_state = &state_missing_free;
        InitEngine(&engine, missing_free, &record, 1);
        if (engine.Open() != kHdrOk ||
            engine.Process(job, frames, output) != kHdrFailure ||
            state_missing_free.wrapper_calls != 0) {
            failures += Fail("scratchMissingFreeHook");
        }
        engine.Close();
    }
    {
        FakeState busy_state;
        busy_state.out_ptr = output;
        busy_state.nested_busy = true;
        busy_state.nested_job = job;
        busy_state.nested_frames = frames;
        busy_state.nested_out = output;
        g_state = &busy_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrOk) {
            failures += Fail("busyOpen");
        }
        busy_state.engine = &engine;
        if (engine.Process(job, frames, output) != kHdrOk ||
            busy_state.nested_result != kHdrBusy) {
            failures += Fail("busyRejected");
        }
        engine.Close();
    }
    {
        FakeState digest_state;
        digest_state.out_ptr = output;
        g_state = &digest_state;
        HdrJob wrong = job;
        wrong.digest[0] ^= 0xff;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrOk ||
            engine.Process(wrong, frames, output) != kHdrDigestMismatch) {
            failures += Fail("digestMismatch");
        }
        engine.Close();
    }
    {
        FakeState verify_state;
        verify_state.out_ptr = output;
        verify_state.verify_result = false;
        g_state = &verify_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrDigestMismatch) {
            failures += Fail("nativeHashMismatch");
        }
    }
    {
        FakeState props_state;
        props_state.out_ptr = output;
        props_state.debug_props_clear = false;
        g_state = &props_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrOk ||
            engine.Process(job, frames, output) != kHdrUnqualified) {
            failures += Fail("debugPropsBlocked");
        }
        if (props_state.wrapper_calls != 0) {
            failures += Fail("debugPropsNoWrapper");
        }
        engine.Close();
    }
    {
        if (ClassifyHdrDeviceVariant("17801", "dumpling", "ok") !=
            HdrDeviceVariant::Dumpling ||
            ClassifyHdrDeviceVariant("17801", "", "") !=
            HdrDeviceVariant::Dumpling ||
            ClassifyHdrDeviceVariant("16859", "cheeseburger", "ok") !=
            HdrDeviceVariant::Cheeseburger ||
            ClassifyHdrDeviceVariant("17801", "cheeseburger", "ok") !=
            HdrDeviceVariant::Unknown ||
            ClassifyHdrDeviceVariant("17801", "dumpling", "partial:dumpling") !=
            HdrDeviceVariant::Unknown ||
            ClassifyHdrDeviceVariant("", "dumpling", "ok") !=
            HdrDeviceVariant::Dumpling ||
            ClassifyHdrDeviceVariant("", "cheeseburger", "ok") !=
            HdrDeviceVariant::Cheeseburger ||
            ClassifyHdrDeviceVariant("", "dumpling", "") !=
            HdrDeviceVariant::Unknown ||
            ClassifyHdrDeviceVariant("", "", "ok") !=
            HdrDeviceVariant::Unknown ||
            ClassifyHdrDeviceVariant("", "dumpling", "partial:dumpling") !=
            HdrDeviceVariant::Unknown ||
            ClassifyHdrDeviceVariant("", "unknown", "ok") !=
            HdrDeviceVariant::Unknown ||
            ClassifyHdrDeviceVariant("", nullptr, "ok") !=
            HdrDeviceVariant::Unknown ||
            ClassifyHdrDeviceVariant("", "dumpling", nullptr) !=
            HdrDeviceVariant::Unknown ||
            ClassifyHdrDeviceVariant(nullptr, "dumpling", "ok") !=
            HdrDeviceVariant::Dumpling ||
            ClassifyHdrDeviceVariant("99999", "dumpling", "ok") !=
            HdrDeviceVariant::Unknown) {
            failures += Fail("projectNameVariantClassification");
        }
    }
    {
        FakeState variant_state;
        variant_state.out_ptr = output;
        variant_state.variant = HdrDeviceVariant::Cheeseburger;
        g_state = &variant_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrUnqualified ||
            variant_state.open_calls != 0 ||
            variant_state.wrapper_calls != 0) {
            failures += Fail("cheeseburgerRejected");
        }
        engine.Close();
    }
    {
        FakeState variant_state;
        variant_state.out_ptr = output;
        variant_state.variant = HdrDeviceVariant::Unknown;
        g_state = &variant_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrUnqualified ||
            variant_state.open_calls != 0 ||
            variant_state.wrapper_calls != 0) {
            failures += Fail("unknownVariantRejected");
        }
        engine.Close();
    }
    {
        FakeState candidate_state;
        candidate_state.out_ptr = output;
        candidate_state.variant = HdrDeviceVariant::Dumpling;
        g_state = &candidate_state;
        const HdrQualificationRecord *candidates = HdrCandidateRecords();
        const size_t count = HdrCandidateRecordCount();
        if (candidates == nullptr || count != 4) {
            failures += Fail("candidateTableSize");
        } else {
            const HdrQualificationRecord *records[2][2] = {};
            bool unique = true;
            for (size_t i = 0; i < count; ++i) {
                const int v = static_cast<int>(candidates[i].variant);
                const int c = static_cast<int>(candidates[i].cameraId);
                if (v < 1 || v > 2 || c < 0 || c > 1 ||
                    records[v - 1][c] != nullptr ||
                    memcmp(candidates[i].nativeModuleSha256,
                           abi::kNativeModuleSha256, 32) != 0) {
                    unique = false;
                    continue;
                }
                records[v - 1][c] = &candidates[i];
            }
            if (!unique || records[0][0] == nullptr ||
                records[0][1] == nullptr || records[1][0] == nullptr ||
                records[1][1] == nullptr) {
                failures += Fail("candidateTableKeys");
            } else {
                const HdrQualificationRecord *dumpling_rear = records[0][0];
                const HdrQualificationRecord *dumpling_front = records[0][1];
                const HdrQualificationRecord *cheese_rear = records[1][0];
                const HdrQualificationRecord *cheese_front = records[1][1];
                if (!dumpling_rear->wrapperCompletionProven ||
                    !dumpling_rear->outputValidated ||
                    !IsQualifiedHdrRecord(*dumpling_rear,
                                          HdrDeviceVariant::Dumpling) ||
                    memcmp(dumpling_rear->calibrationSha256,
                           kIso617, 32) != 0) {
                    failures += Fail("rearCandidateMustBeQualified");
                }
                if (dumpling_front->wrapperCompletionProven ||
                    dumpling_front->outputValidated ||
                    IsQualifiedHdrRecord(*dumpling_front,
                                         HdrDeviceVariant::Dumpling)) {
                    failures += Fail("frontCandidateMustStayDisabled");
                }
                if (cheese_rear->wrapperCompletionProven ||
                    cheese_rear->outputValidated ||
                    IsQualifiedHdrRecord(*cheese_rear,
                                         HdrDeviceVariant::Cheeseburger) ||
                    memcmp(cheese_rear->calibrationSha256,
                           kIso617, 32) != 0 ||
                    memcmp(cheese_rear->sensorName,
                           abi::kRearSensor, 8) != 0) {
                    failures += Fail("cheeseburgerRearMustStayDisabled");
                }
                if (cheese_front->wrapperCompletionProven ||
                    cheese_front->outputValidated ||
                    IsQualifiedHdrRecord(*cheese_front,
                                         HdrDeviceVariant::Cheeseburger) ||
                    memcmp(cheese_front->calibrationSha256,
                           kFrontPack, 32) != 0 ||
                    memcmp(cheese_front->sensorName,
                           abi::kFrontSensor, 8) != 0) {
                    failures += Fail("cheeseburgerFrontMustStayDisabled");
                }
                FakeState cheese_state;
                cheese_state.out_ptr = output;
                cheese_state.variant = HdrDeviceVariant::Cheeseburger;
                g_state = &cheese_state;
                HdrEngine engine;
                InitEngine(&engine, ops, candidates, count);
                if (engine.Open() != kHdrUnqualified ||
                    cheese_state.open_calls != 0 ||
                    cheese_state.wrapper_calls != 0) {
                    failures += Fail("cheeseburgerCandidateNoLoad");
                }
            }
        }
    }
    {
        FakeState cheese_state;
        cheese_state.out_ptr = output;
        cheese_state.variant = HdrDeviceVariant::Cheeseburger;
        g_state = &cheese_state;
        HdrQualificationRecord cheese_record = record;
        cheese_record.variant = HdrDeviceVariant::Cheeseburger;
        HdrEngine engine;
        InitEngine(&engine, ops, &cheese_record, 1);
        if (engine.Open() != kHdrOk ||
            engine.Process(job, frames, output) != kHdrOk ||
            cheese_state.wrapper_calls != 1) {
            failures += Fail("qualifiedCheeseburgerReachable");
        }
        engine.Close();
    }
    {
        HdrQualificationRecord only_completion = record;
        only_completion.outputValidated = false;
        HdrQualificationRecord only_output = record;
        only_output.wrapperCompletionProven = false;
        HdrQualificationRecord bad_padding = record;
        bad_padding.sensorName[7] = 'X';
        HdrQualificationRecord bad_facing = record;
        bad_facing.facing = 1;
        HdrQualificationRecord bad_route = record;
        bad_route.route = kRouteFrontVisidon;
        HdrQualificationRecord bad_size = record;
        bad_size.width = kMaxHdrWidth - 1;
        HdrQualificationRecord bad_sensor = record;
        memcpy(bad_sensor.sensorName, "imx371\0\0", 8);
        HdrQualificationRecord unsupported = record;
        unsupported.variant = static_cast<HdrDeviceVariant>(3);
        if (IsQualifiedHdrRecord(only_completion,
                                 HdrDeviceVariant::Dumpling) ||
            IsQualifiedHdrRecord(only_output,
                                 HdrDeviceVariant::Dumpling) ||
            IsQualifiedHdrRecord(bad_padding,
                                 HdrDeviceVariant::Dumpling) ||
            IsQualifiedHdrRecord(bad_facing,
                                 HdrDeviceVariant::Dumpling) ||
            IsQualifiedHdrRecord(bad_route,
                                 HdrDeviceVariant::Dumpling) ||
            IsQualifiedHdrRecord(bad_size,
                                 HdrDeviceVariant::Dumpling) ||
            IsQualifiedHdrRecord(bad_sensor,
                                 HdrDeviceVariant::Dumpling) ||
            IsQualifiedHdrRecord(unsupported,
                                 HdrDeviceVariant::Dumpling) ||
            IsQualifiedHdrRecord(record,
                                 static_cast<HdrDeviceVariant>(3)) ||
            IsQualifiedHdrRecord(record,
                                 HdrDeviceVariant::Unknown)) {
            failures += Fail("qualificationNegativeMatrix");
        }
    }
    {
        FakeState rotation_state;
        rotation_state.out_ptr = output;
        g_state = &rotation_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        HdrJob rotated = job;
        rotated.flags |= 1u << 8;
        if (engine.Open() != kHdrOk ||
            engine.Process(rotated, frames, output) != kHdrInvalid ||
            rotation_state.wrapper_calls != 0) {
            failures += Fail("rotationRejected");
        }
        engine.Close();
    }
    {
        FakeState cross_state;
        cross_state.out_ptr = output;
        cross_state.use_hash_allowlist = true;
        memcpy(cross_state.allowed_hash, kNativeHash, 32);
        g_state = &cross_state;
        HdrQualificationRecord records[2] = {record, record};
        records[1].route = kRouteFrontVisidon;
        records[1].cameraId = 1;
        records[1].facing = 1;
        memcpy(records[1].sensorName, "imx371\0\0", 8);
        uint8_t other_hash[32];
        memcpy(other_hash, kNativeHash, 32);
        other_hash[0] ^= 0xff;
        memcpy(records[1].nativeModuleSha256, other_hash, 32);
        HdrJob front_job = job;
        front_job.cameraId = 1;
        front_job.facing = 1;
        memcpy(front_job.sensorName, "imx371\0\0", 8);
        memcpy(front_job.digest, other_hash, 32);
        HdrEngine engine;
        InitEngine(&engine, ops, records, 2);
        if (engine.Open() != kHdrOk ||
            engine.Process(front_job, frames, output) != kHdrDigestMismatch ||
            cross_state.wrapper_calls != 0) {
            failures += Fail("crossRecordDigestRejected");
        }
        engine.Close();
    }
    {
        FakeState close_state;
        close_state.out_ptr = output;
        g_state = &close_state;
        HdrEngine first;
        HdrEngine second;
        InitEngine(&first, ops, &record, 1);
        InitEngine(&second, ops, &record, 1);
        if (first.Open() != kHdrOk || second.Open() != kHdrOk) {
            failures += Fail("twoEngineOpen");
        }
        close_state.close_engine = &second;
        if (first.Process(job, frames, output) != kHdrOk ||
            close_state.close_result != false) {
            failures += Fail("closeInFlightRejected");
        }
        if (!second.Close() || close_state.close_calls != 1) {
            failures += Fail("deferredCloseAfterFlush");
        }
        if (!first.Close() || close_state.close_calls != 2) {
            failures += Fail("firstEngineClose");
        }
    }
    {
        FakeState deadline_state;
        deadline_state.out_ptr = output;
        deadline_state.now = 1000;
        deadline_state.now_after = 100000;
        g_state = &deadline_state;
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrOk ||
            engine.Process(job, frames, output) != kHdrDeadline) {
            failures += Fail("deadline");
        }
        if (deadline_state.alloc_calls != 3 ||
            deadline_state.free_calls != 3) {
            failures += Fail("deadlineScratchFreed");
        }
        engine.Close();
    }
    {
        const uint32_t bad_values[] = {
            0u, 0u, 0u, UINT32_MAX, 100000001u
        };
        const size_t indices[] = {1u, 0u, 2u, 1u, 1u};
        const char *names[] = {
            "rearZeroReferenceIsoRejected",
            "rearZeroDarkIsoRejected",
            "rearZeroLightIsoRejected",
            "rearWrappedNegativeIsoRejected",
            "rearSensitivityAboveMetadataLimitRejected",
        };
        for (size_t i = 0; i < 5; ++i) {
            FakeState invalid_iso_state;
            invalid_iso_state.out_ptr = output;
            g_state = &invalid_iso_state;
            HdrEngine engine;
            InitEngine(&engine, ops, &record, 1);
            HdrJob invalid = job;
            invalid.sensitivity[indices[i]] = bad_values[i];
            if (engine.Open() != kHdrOk ||
                engine.Process(invalid, frames, output) != kHdrInvalid ||
                invalid_iso_state.wrapper_calls != 0) {
                failures += Fail(names[i]);
            }
            engine.Close();
        }
    }
    {
        FakeState front_state;
        front_state.out_ptr = output;
        g_state = &front_state;
        HdrQualificationRecord front_record = record;
        front_record.route = kRouteFrontVisidon;
        front_record.cameraId = 1;
        front_record.facing = 1;
        memcpy(front_record.sensorName, "imx371\0\0", 8);
        memcpy(front_record.calibrationSha256, kFrontPack, 32);
        HdrJob front_job = job;
        front_job.cameraId = 1;
        front_job.facing = 1;
        memcpy(front_job.sensorName, "imx371\0\0", 8);
        HdrEngine engine;
        InitEngine(&engine, ops, &front_record, 1);
        if (engine.Open() != kHdrOk ||
            engine.Process(front_job, frames, output) != kHdrOk ||
            front_state.wrapper_calls != 1 ||
            front_state.observed_iso != 0) {
            failures += Fail("frontQualificationUnchanged");
        }
        engine.Close();
    }
    {
        const uint32_t width = 64;
        const uint32_t height = 64;
        uint8_t bytes[64 * 64];
        memset(bytes, 0, sizeof(bytes));
        LumaStats zero = MeasureLuma(bytes, width, height);
        if (zero.count != 16 || zero.sum != 0 || zero.below8 != 16 ||
            zero.below16 != 16 || zero.clipped != 0 ||
            zero.minimum != 0 || zero.maximum != 0 ||
            LumaPercentile(zero, 50) != 0) {
            failures += Fail("lumaAllZero");
        }
        memset(bytes, 128, sizeof(bytes));
        LumaStats mid = MeasureLuma(bytes, width, height);
        if (mid.count != 16 || mid.sum != 16u * 128u ||
            mid.minimum != 128 || mid.maximum != 128 ||
            mid.below8 != 0 || mid.below16 != 0 || mid.clipped != 0 ||
            LumaPercentile(mid, 5) != 128 ||
            LumaPercentile(mid, 50) != 128 ||
            LumaPercentile(mid, 99) != 128) {
            failures += Fail("lumaConstant128");
        }
        memset(bytes, 0xa5, sizeof(bytes));
        LumaStats poison_value = MeasureLuma(bytes, width, height);
        if (poison_value.count != 16 ||
            poison_value.sum != 16u * 0xa5u ||
            poison_value.minimum != 0xa5 ||
            poison_value.maximum != 0xa5 ||
            poison_value.clipped != 0) {
            failures += Fail("lumaConstant165");
        }
        memset(bytes, 255, sizeof(bytes));
        LumaStats clipped = MeasureLuma(bytes, width, height);
        if (clipped.count != 16 || clipped.clipped != 16 ||
            clipped.below8 != 0 || clipped.below16 != 0 ||
            clipped.minimum != 255 || clipped.maximum != 255 ||
            LumaPercentile(clipped, 99) != 255) {
            failures += Fail("lumaConstant255");
        }
        for (uint32_t row = 0; row < height; ++row) {
            const uint8_t value = row < 16 ? 0 :
                    (row < 32 ? 64 : (row < 48 ? 128 : 255));
            memset(bytes + row * width, value, width);
        }
        LumaStats mixed = MeasureLuma(bytes, width, height);
        if (mixed.count != 16 || mixed.sum != 1788u ||
            mixed.below8 != 4 || mixed.below16 != 4 ||
            mixed.clipped != 4 || mixed.minimum != 0 ||
            mixed.maximum != 255 ||
            LumaPercentile(mixed, 5) != 0 ||
            LumaPercentile(mixed, 50) != 64 ||
            LumaPercentile(mixed, 90) != 255 ||
            LumaPercentile(mixed, 95) != 255 ||
            LumaPercentile(mixed, 99) != 255 ||
            Permille(mixed.below8, mixed.count) != 250 ||
            Permille(mixed.clipped, mixed.count) != 250) {
            failures += Fail("lumaMixedDistribution");
        }
        if (MeasureLuma(nullptr, width, height).count != 0) {
            failures += Fail("lumaNull");
        }
    }
    {
        const uint32_t width = 64;
        const uint32_t height = 64;
        uint8_t input[64 * 64];
        uint8_t output[64 * 64];
        memset(input, 100, sizeof(input));
        memset(output, 100, sizeof(output));
        const HdrLumaComparison equal =
                CompareHdrLuma(input, output, width, height);
        if (equal.samples != 16 || equal.input_sum != 1600u ||
            equal.output_sum != 1600u ||
            equal.absolute_difference_sum != 0 ||
            equal.output_below_input != 0 ||
            equal.output_equal_input != 16 ||
            RatioScaled(equal.absolute_difference_sum, equal.samples, 100u) !=
                    0 ||
            RatioScaled(equal.output_sum, equal.input_sum, 1000u) != 1000 ||
            Permille(equal.output_equal_input, equal.samples) != 1000 ||
            equal.bands[3].count != 16) {
            failures += Fail("lumaCompareEqual");
        }
        memset(output, 50, sizeof(output));
        const HdrLumaComparison decreasing =
                CompareHdrLuma(input, output, width, height);
        if (decreasing.samples != 16 ||
            decreasing.input_sum != 1600u ||
            decreasing.output_sum != 800u ||
            decreasing.absolute_difference_sum != 800u ||
            decreasing.output_below_input != 16 ||
            decreasing.output_equal_input != 0 ||
            RatioScaled(decreasing.absolute_difference_sum,
                        decreasing.samples, 100u) != 5000 ||
            RatioScaled(decreasing.output_sum, decreasing.input_sum,
                        1000u) != 500) {
            failures += Fail("lumaCompareDecreasing");
        }
        for (uint32_t row = 0; row < height; ++row) {
            const uint8_t value = row < 16 ? 0 :
                    (row < 32 ? 64 : (row < 48 ? 128 : 255));
            memset(input + row * width, value, width);
        }
        memset(output, 0, sizeof(output));
        const HdrLumaComparison bands =
                CompareHdrLuma(input, output, width, height);
        if (bands.samples != 16 || bands.input_sum != 1788u ||
            bands.output_sum != 0 || bands.absolute_difference_sum != 1788u ||
            bands.output_below_input != 12 ||
            bands.output_equal_input != 4 ||
            RatioScaled(bands.absolute_difference_sum, bands.samples,
                        100u) != 11175 ||
            RatioScaled(bands.output_sum, bands.input_sum, 1000u) != 0 ||
            Permille(bands.output_below_input, bands.samples) != 750 ||
            Permille(bands.output_equal_input, bands.samples) != 250 ||
            bands.bands[0].count != 4 || bands.bands[0].input_sum != 0 ||
            bands.bands[1].count != 0 ||
            bands.bands[2].count != 0 ||
            bands.bands[3].count != 4 ||
            bands.bands[3].input_sum != 256u ||
            bands.bands[4].count != 8 ||
            bands.bands[4].input_sum != 1532u ||
            RatioScaled(bands.bands[4].input_sum, bands.bands[4].count,
                        100u) != 19150) {
            failures += Fail("lumaCompareBands");
        }
        memset(input, 0, sizeof(input));
        memset(output, 0, sizeof(output));
        const HdrLumaComparison zero =
                CompareHdrLuma(input, output, width, height);
        if (zero.samples != 16 || zero.input_sum != 0 ||
            zero.absolute_difference_sum != 0 ||
            RatioScaled(zero.output_sum, zero.input_sum, 1000u) != 0 ||
            CompareHdrLuma(nullptr, output, width, height).samples != 0 ||
            CompareHdrLuma(input, nullptr, width, height).samples != 0 ||
            CompareHdrLuma(input, output, 0, 0).samples != 0) {
            failures += Fail("lumaCompareZeroDenominator");
        }
    }
    {
        const uint32_t width = 64;
        const uint32_t height = 32;
        uint8_t chroma[64 * 16];
        uint8_t chroma_copy[64 * 16];
        memset(chroma, 10, sizeof(chroma));
        for (size_t i = 1; i < sizeof(chroma); i += 2) {
            chroma[i] = 200;
        }
        memcpy(chroma_copy, chroma, sizeof(chroma));
        const ChromaStats stats = MeasureChroma(chroma, width, height);
        if (memcmp(chroma, chroma_copy, sizeof(chroma)) != 0) {
            failures += Fail("chromaSamplingImmutable");
        }
        if (stats.c0.count != 8 || stats.c0.sum != 80u ||
            stats.c0.minimum != 10 || stats.c0.maximum != 10 ||
            stats.c0.absolute_deviation_sum != 8u * 118u ||
            ChromaPercentile(stats.c0, 5u) != 10 ||
            ChromaPercentile(stats.c0, 50u) != 10 ||
            ChromaPercentile(stats.c0, 95u) != 10 ||
            RatioScaled(stats.c0.sum, stats.c0.count, 100u) != 1000 ||
            RatioScaled(stats.c0.absolute_deviation_sum, stats.c0.count,
                        100u) != 11800 ||
            stats.c1.count != 8 || stats.c1.sum != 1600u ||
            stats.c1.minimum != 200 || stats.c1.maximum != 200 ||
            stats.c1.absolute_deviation_sum != 8u * 72u ||
            ChromaPercentile(stats.c1, 5u) != 200 ||
            ChromaPercentile(stats.c1, 50u) != 200 ||
            ChromaPercentile(stats.c1, 95u) != 200 ||
            RatioScaled(stats.c1.sum, stats.c1.count, 100u) != 20000 ||
            RatioScaled(stats.c1.absolute_deviation_sum, stats.c1.count,
                        100u) != 7200) {
            failures += Fail("chromaDistinctComponents");
        }
        memset(chroma, 128, sizeof(chroma));
        const ChromaStats neutral = MeasureChroma(chroma, width, height);
        if (neutral.c0.count != 8 || neutral.c1.count != 8 ||
            RatioScaled(neutral.c0.sum, neutral.c0.count, 100u) != 12800 ||
            RatioScaled(neutral.c1.sum, neutral.c1.count, 100u) != 12800 ||
            neutral.c0.minimum != 128 || neutral.c0.maximum != 128 ||
            neutral.c1.minimum != 128 || neutral.c1.maximum != 128 ||
            neutral.c0.absolute_deviation_sum != 0 ||
            neutral.c1.absolute_deviation_sum != 0) {
            failures += Fail("chromaNeutral");
        }
        if (MeasureChroma(nullptr, width, height).c0.count != 0 ||
            MeasureChroma(chroma, 0, height).c0.count != 0 ||
            MeasureChroma(chroma, width, 0).c0.count != 0) {
            failures += Fail("chromaNullAndZero");
        }
    }
    {
        const uint32_t width = 64;
        const uint32_t height = 64;
        uint8_t input[64 * 64];
        uint8_t output[64 * 64];
        uint8_t input_copy[64 * 64];
        uint8_t output_copy[64 * 64];
        for (size_t i = 0; i < sizeof(input); ++i) {
            input[i] = static_cast<uint8_t>(i);
            output[i] = static_cast<uint8_t>(255u - i);
        }
        memcpy(input_copy, input, sizeof(input));
        memcpy(output_copy, output, sizeof(output));
        (void)CompareHdrLuma(input, output, width, height);
        if (memcmp(input, input_copy, sizeof(input)) != 0 ||
            memcmp(output, output_copy, sizeof(output)) != 0) {
            failures += Fail("lumaComparisonImmutable");
        }
    }
    {
        const uint32_t width = kMaxHdrWidth;
        const uint32_t height = kMaxHdrHeight;
        const uint32_t y_bytes = width * height;
        const uint32_t uv_bytes = width * (height / 2);
        memset(frames_storage[0], 60, kHdrFrameBytes);
        memset(output, 60, kHdrFrameBytes);
        const HdrLumaComparison full =
                CompareHdrLuma(frames_storage[0], output, width, height);
        if (full.samples != 62208u || full.input_sum != 62208u * 60u ||
            full.output_sum != 62208u * 60u ||
            full.absolute_difference_sum != 0 ||
            full.output_equal_input != 62208u ||
            full.bands[2].count != 62208u) {
            failures += Fail("lumaCompareFullFrame");
        }
        memset(frames_storage[0] + y_bytes, 128, uv_bytes);
        const ChromaStats full_chroma = MeasureChroma(
                frames_storage[0] + y_bytes, width, height);
        if (full_chroma.c0.count != 62208u ||
            full_chroma.c1.count != 62208u ||
            full_chroma.c0.minimum != 128 ||
            full_chroma.c0.maximum != 128 ||
            full_chroma.c1.minimum != 128 ||
            full_chroma.c1.maximum != 128 ||
            RatioScaled(full_chroma.c0.sum, full_chroma.c0.count, 100u) !=
                    12800 ||
            RatioScaled(full_chroma.c1.sum, full_chroma.c1.count, 100u) !=
                    12800) {
            failures += Fail("chromaFullFrame");
        }
    }
    {
        const uint32_t width = 64;
        const uint32_t height = 64;
        const size_t y_bytes = width * height;
        uint8_t frame_a[64 * 64 * 3 / 2];
        uint8_t frame_b[64 * 64 * 3 / 2];
        memset(frame_a, 60, sizeof(frame_a));
        for (size_t i = 0; i < y_bytes; ++i) {
            frame_a[i] = static_cast<uint8_t>(i % 200);
        }
        for (size_t i = 0; i < y_bytes / 4; ++i) {
            frame_a[y_bytes + i * 2] = 10;
            frame_a[y_bytes + i * 2 + 1] = 200;
        }
        frame_a[0] = 100;
        HdrProbePixel samples[16] = {};
        const size_t count = CaptureHdrProbe(
                frame_a, sizeof(frame_a), width, height, samples, 16);
        const LumaStats luma = MeasureLuma(frame_a, width, height);
        const ChromaStats chroma = MeasureChroma(frame_a + y_bytes,
                                                  width, height);
        uint64_t y_sum = 0;
        uint64_t c0_sum = 0;
        uint64_t c1_sum = 0;
        for (size_t i = 0; i < count; ++i) {
            y_sum += samples[i].y;
            c0_sum += samples[i].c0;
            c1_sum += samples[i].c1;
        }
        if (count != 16 || y_sum != luma.sum ||
            c0_sum != chroma.c0.sum || c1_sum != chroma.c1.sum ||
            samples[0].y != 100 || samples[0].c0 != 10 ||
            samples[0].c1 != 200) {
            failures += Fail("probeSnapshotMatchesMeasurement");
        }
        if (CaptureHdrProbe(nullptr, sizeof(frame_a), width, height,
                            samples, 16) != 0 ||
            CaptureHdrProbe(frame_a, sizeof(frame_a) - 1, width, height,
                            samples, 16) != 0 ||
            CaptureHdrProbe(frame_a, sizeof(frame_a), width, height,
                            samples, 15) != 0 ||
            CaptureHdrProbe(frame_a, sizeof(frame_a), 63, height,
                            samples, 16) != 0 ||
            CaptureHdrProbe(frame_a, sizeof(frame_a), width, 0,
                            samples, 16) != 0) {
            failures += Fail("probeSnapshotInvalidInputs");
        }
        HdrProbeDelta delta = {};
        if (!CompareHdrProbe(samples, count, frame_a, sizeof(frame_a),
                             width, height, &delta) ||
            delta.samples != 16 || delta.y.changed != 0 ||
            delta.c0.changed != 0 || delta.c1.changed != 0 ||
            delta.y.before_checksum != delta.y.after_checksum ||
            delta.c0.before_checksum != delta.c0.after_checksum ||
            delta.c1.before_checksum != delta.c1.after_checksum) {
            failures += Fail("probeUnchanged");
        }
        memcpy(frame_b, frame_a, sizeof(frame_a));
        frame_b[0] = 101;
        if (!CompareHdrProbe(samples, count, frame_b, sizeof(frame_b),
                             width, height, &delta) ||
            delta.y.changed != 1 || delta.c0.changed != 0 ||
            delta.c1.changed != 0 || delta.y.absolute_difference_sum != 1) {
            failures += Fail("probeSingleYMutation");
        }
        memcpy(frame_b, frame_a, sizeof(frame_a));
        frame_b[y_bytes] = 11;
        if (!CompareHdrProbe(samples, count, frame_b, sizeof(frame_b),
                             width, height, &delta) ||
            delta.y.changed != 0 || delta.c0.changed != 1 ||
            delta.c1.changed != 0) {
            failures += Fail("probeSingleChromaMutation");
        }
        memcpy(frame_b, frame_a, sizeof(frame_a));
        frame_b[width + 1] = 255;
        if (!CompareHdrProbe(samples, count, frame_b, sizeof(frame_b),
                             width, height, &delta) ||
            delta.y.changed != 0 || delta.c0.changed != 0 ||
            delta.c1.changed != 0) {
            failures += Fail("probeUnsampledMutation");
        }
        if (CompareHdrProbe(samples, 15, frame_a, sizeof(frame_a),
                            width, height, &delta) ||
            CompareHdrProbe(samples, count, nullptr, sizeof(frame_a),
                            width, height, &delta) ||
            CompareHdrProbe(nullptr, count, frame_a, sizeof(frame_a),
                            width, height, &delta)) {
            failures += Fail("probeDeltaInvalid");
        }
        uint8_t out_swap[64 * 64 * 3 / 2];
        memcpy(out_swap, frame_a, sizeof(out_swap));
        for (size_t i = 0; i < y_bytes / 4; ++i) {
            out_swap[y_bytes + i * 2] = 200;
            out_swap[y_bytes + i * 2 + 1] = 10;
        }
        ChromaComparison chroma_compare = {};
        if (!CompareOriginalHdrChroma(samples, count, out_swap,
                                      sizeof(out_swap), width, height,
                                      &chroma_compare) ||
            chroma_compare.samples != 16 ||
            chroma_compare.swapped_error_sum != 0 ||
            RatioScaled(chroma_compare.direct_error_sum,
                        static_cast<uint64_t>(chroma_compare.samples) * 2u,
                        100u) != 19000) {
            failures += Fail("probeChromaDirectAndSwapped");
        }
    }
    {
        const uint32_t width = 64;
        const uint32_t height = 64;
        const size_t frame_bytes = width * height * 3 / 2;
        const size_t y_bytes = width * height;
        uint8_t dark[64 * 64 * 3 / 2];
        uint8_t reference[64 * 64 * 3 / 2];
        uint8_t light[64 * 64 * 3 / 2];
        uint8_t out[64 * 64 * 3 / 2];
        memset(dark, 8, sizeof(dark));
        memset(reference, 20, sizeof(reference));
        memset(light, 58, sizeof(light));
        memset(out, 6, sizeof(out));
        memset(dark + y_bytes, 128, sizeof(dark) - y_bytes);
        memset(reference + y_bytes, 128, sizeof(reference) - y_bytes);
        memset(light + y_bytes, 128, sizeof(light) - y_bytes);
        memset(out + y_bytes, 128, sizeof(out) - y_bytes);
        HdrProbePixel dark_probe[16] = {};
        HdrProbePixel reference_probe[16] = {};
        HdrProbePixel light_probe[16] = {};
        const size_t dark_count = CaptureHdrProbe(
                dark, sizeof(dark), width, height, dark_probe, 16);
        const size_t reference_count = CaptureHdrProbe(
                reference, sizeof(reference), width, height,
                reference_probe, 16);
        const size_t light_count = CaptureHdrProbe(
                light, sizeof(light), width, height, light_probe, 16);
        const HdrProbePairDelta pair_pre = CompareHdrProbePair(
                dark_probe, light_probe, dark_count);
        memset(dark, 6, frame_bytes);
        memset(light, 6, frame_bytes);
        HdrLumaComparison original_dark = {};
        HdrLumaComparison original_reference = {};
        HdrLumaComparison original_light = {};
        const bool original_dark_ok = CompareOriginalHdrLuma(
                dark_probe, dark_count, out, sizeof(out), width, height,
                &original_dark);
        const bool original_reference_ok = CompareOriginalHdrLuma(
                reference_probe, reference_count, out, sizeof(out),
                width, height, &original_reference);
        const bool original_light_ok = CompareOriginalHdrLuma(
                light_probe, light_count, out, sizeof(out), width, height,
                &original_light);
        if (!original_dark_ok || !original_reference_ok ||
            !original_light_ok) {
            failures += Fail("probeOriginalComparisonReturns");
        }
        if (dark_count != 16 || reference_count != 16 ||
            light_count != 16 ||
            pair_pre.samples != 16 || pair_pre.equal_y != 0 ||
            RatioScaled(original_dark.absolute_difference_sum,
                        original_dark.samples, 100u) != 200 ||
            RatioScaled(original_dark.output_sum,
                        original_dark.input_sum, 1000u) != 750 ||
            RatioScaled(original_reference.absolute_difference_sum,
                        original_reference.samples, 100u) != 1400 ||
            RatioScaled(original_reference.output_sum,
                        original_reference.input_sum, 1000u) != 300 ||
            RatioScaled(original_light.absolute_difference_sum,
                        original_light.samples, 100u) != 5200 ||
            RatioScaled(original_light.output_sum,
                        original_light.input_sum, 1000u) != 103) {
            failures += Fail("probeOriginalComparisonConvergence");
        }
        HdrProbeDelta dark_delta = {};
        HdrProbeDelta reference_delta = {};
        if (!CompareHdrProbe(dark_probe, dark_count, dark,
                             sizeof(dark), width, height, &dark_delta) ||
            !CompareHdrProbe(reference_probe, reference_count, reference,
                             sizeof(reference), width, height,
                             &reference_delta) ||
            dark_delta.y.changed != 16 ||
            reference_delta.y.changed != 0) {
            failures += Fail("probeDarkLightConvergence");
        }
        HdrProbePairDelta pair_post = {};
        if (!CompareHdrFramesPair(dark, light, sizeof(dark), width, height,
                                  &pair_post) ||
            pair_post.samples != 16 || pair_post.equal_y != 16 ||
            pair_post.y_absolute_difference_sum != 0) {
            failures += Fail("probePostPairIdentical");
        }
        const HdrLumaComparison live_dark =
                CompareHdrLuma(dark, out, width, height);
        const HdrLumaComparison live_light =
                CompareHdrLuma(light, out, width, height);
        const HdrLumaComparison live_reference =
                CompareHdrLuma(reference, out, width, height);
        if (live_dark.absolute_difference_sum != 0 ||
            RatioScaled(live_dark.output_sum, live_dark.input_sum, 1000u) !=
                    1000 ||
            live_light.absolute_difference_sum != 0 ||
            RatioScaled(live_light.output_sum, live_light.input_sum,
                        1000u) != 1000 ||
            RatioScaled(live_reference.absolute_difference_sum,
                        live_reference.samples, 100u) != 1400 ||
            RatioScaled(live_reference.output_sum,
                        live_reference.input_sum, 1000u) != 300) {
            failures += Fail("probeLiveComparisonChanged");
        }
    }
    {
        uint8_t rows[64 * 64];
        for (uint32_t row = 0; row < 64; ++row) {
            memset(rows + row * 64, (row & 1u) == 0 ? 100 : 10, 64);
        }
        const OutputLayoutStats layout =
                MeasureOutputLayout(rows, sizeof(rows), 64, 64);
        if (layout.samples != 16 || layout.row_pairs != 16 ||
            layout.row0_sum != 1600 || layout.row1_sum != 160 ||
            layout.vertical_difference_sum != 1440 ||
            layout.vertical_pairs != 16 ||
            layout.horizontal_difference_sum != 0 ||
            layout.horizontal_pairs != 16 ||
            RatioScaled(layout.row0_sum, layout.row_pairs, 100u) != 10000 ||
            RatioScaled(layout.row1_sum, layout.row_pairs, 100u) != 1000 ||
            RatioScaled(layout.vertical_difference_sum,
                        layout.vertical_pairs, 100u) != 9000) {
            failures += Fail("probeAlternatingRows");
        }
        if (RangesOverlap(0x1000u, 0x1000u + 6144u, 6144u) ||
            !RangesOverlap(0x1000u, 0x1800u, 6144u) ||
            RangesOverlap(0x1000u, 0x2000u, 0)) {
            failures += Fail("probePointerOverlap");
        }
    }
    {
        const uint32_t width = kMaxHdrWidth;
        const uint32_t height = kMaxHdrHeight;
        const uint32_t y_bytes = width * height;
        const uint32_t uv_bytes = width * (height / 2);
        const size_t capacity =
                ((kMaxHdrWidth + kProbeStep - 1u) / kProbeStep) *
                ((kMaxHdrHeight + kProbeStep - 1u) / kProbeStep);
        HdrProbePixel *full_samples = static_cast<HdrProbePixel *>(
                malloc(sizeof(HdrProbePixel) * capacity));
        if (full_samples == nullptr) {
            failures += Fail("probeFullAllocation");
        } else {
            memset(frames_storage[0], 60, kHdrFrameBytes);
            memset(frames_storage[0] + y_bytes, 128, uv_bytes);
            const size_t count = CaptureHdrProbe(
                    frames_storage[0], kHdrFrameBytes, width, height,
                    full_samples, capacity);
            const LumaStats full_luma =
                    MeasureLuma(frames_storage[0], width, height);
            const ChromaStats full_chroma = MeasureChroma(
                    frames_storage[0] + y_bytes, width, height);
            uint64_t y_sum = 0;
            uint64_t c0_sum = 0;
            uint64_t c1_sum = 0;
            for (size_t i = 0; i < count; ++i) {
                y_sum += full_samples[i].y;
                c0_sum += full_samples[i].c0;
                c1_sum += full_samples[i].c1;
            }
            if (count != 62208u || capacity != 62208u ||
                y_sum != full_luma.sum ||
                c0_sum != full_chroma.c0.sum ||
                c1_sum != full_chroma.c1.sum) {
                failures += Fail("probeSnapshotFullFrame");
            }
            free(full_samples);
        }
    }
    {
        const size_t count = 62208u;
        HdrProbePixel *pair_a = static_cast<HdrProbePixel *>(
                malloc(sizeof(HdrProbePixel) * count));
        HdrProbePixel *pair_b = static_cast<HdrProbePixel *>(
                malloc(sizeof(HdrProbePixel) * count));
        if (pair_a == nullptr || pair_b == nullptr) {
            failures += Fail("probeExactPairAllocation");
        } else {
            for (size_t i = 0; i < count; ++i) {
                pair_a[i] = HdrProbePixel{10, 20, 30};
                pair_b[i] = pair_a[i];
            }
            const HdrProbePairDelta equal =
                    CompareHdrProbePair(pair_a, pair_b, count);
            pair_b[count - 1u].y = 11;
            const HdrProbePairDelta diff =
                    CompareHdrProbePair(pair_a, pair_b, count);
            if (equal.samples != count || equal.equal_y != count ||
                diff.equal_y != count - 1u ||
                diff.y_absolute_difference_sum != 1 ||
                Permille(diff.equal_y, diff.samples) != 1000) {
                failures += Fail("probeExactPairCounts");
            }
        }
        free(pair_a);
        free(pair_b);
    }
    {
        const uint32_t y_bytes = 6000u;
        const uint32_t uv_bytes = 4000u;
        uint8_t *a = static_cast<uint8_t *>(malloc(y_bytes + uv_bytes));
        uint8_t *b = static_cast<uint8_t *>(malloc(y_bytes + uv_bytes));
        if (a == nullptr || b == nullptr) {
            failures += Fail("bufferDiffAllocation");
        } else {
            memset(a, 1, y_bytes + uv_bytes);
            memset(b, 1, y_bytes + uv_bytes);
            HdrBufferDiff diff = {};
            if (!CompareHdrBuffers(a, b, y_bytes, uv_bytes, &diff) ||
                diff.y_changed != 0 || diff.uv_changed != 0 ||
                diff.first_changed != UINT32_MAX) {
                failures += Fail("bufferDiffIdentical");
            }
            b[5] = 2;
            b[y_bytes + uv_bytes - 1u] = 3;
            if (!CompareHdrBuffers(a, b, y_bytes, uv_bytes, &diff) ||
                diff.y_changed != 1 || diff.uv_changed != 1 ||
                diff.first_changed != 5) {
                failures += Fail("bufferDiffCounts");
            }
            if (CompareHdrBuffers(nullptr, b, y_bytes, uv_bytes, &diff)) {
                failures += Fail("bufferDiffNull");
            }
        }
        free(a);
        free(b);
    }
    {
        if (InferArcResultIndex(5u, true, false) != 1u ||
            InferArcResultIndex(5u, false, false) !=
                    kArcResultIndexAmbiguous ||
            InferArcResultIndex(6u, false, true) != 0u ||
            InferArcResultIndex(4u, false, false) != 2u ||
            InferArcResultIndex(0u, false, false) !=
                    kArcResultIndexNone ||
            InferArcResultIndex(7u, true, true) !=
                    kArcResultIndexAmbiguous) {
            failures += Fail("inferArcResultIndex");
        }
    }
    {
        FakeState mutation_state;
        mutation_state.out_ptr = output;
        mutation_state.mutate_scratch_dark_light = true;
        for (size_t i = 0; i < 3; ++i) {
            mutation_state.caller_frames[i] = frames[i];
        }
        g_state = &mutation_state;
        memset(frames_storage[0], 8, kHdrFrameBytes);
        memset(frames_storage[1], 20, kHdrFrameBytes);
        memset(frames_storage[2], 58, kHdrFrameBytes);
        HdrEngine engine;
        InitEngine(&engine, ops, &record, 1);
        if (engine.Open() != kHdrOk ||
            engine.Process(job, frames, output) != kHdrOk ||
            mutation_state.wrapper_calls != 1 ||
            !mutation_state.descriptors_use_scratch ||
            !mutation_state.scratch_copy_exact ||
            mutation_state.alloc_calls != 3 ||
            mutation_state.free_calls != 3 ||
            output[0] != 6 ||
            frames_storage[0][0] != 8 ||
            frames_storage[1][kHdrFrameBytes / 2u] != 20 ||
            frames_storage[2][kHdrFrameBytes - 1u] != 58) {
            failures += Fail("scratchMutationIsolatedFromCaller");
        }
        engine.Close();
    }
    free(frames_storage[0]);
    free(frames_storage[1]);
    free(frames_storage[2]);
    free(output);
    if (failures == 0) {
        printf("PASS hdr_engine_test\n");
    }
    return failures == 0 ? 0 : 1;
}

}  // namespace

int main() {
    return Run();
}
