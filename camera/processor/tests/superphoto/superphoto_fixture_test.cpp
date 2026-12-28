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

#include "superphoto_fixture.h"

#include <string.h>
#include <unistd.h>

#include <initializer_list>
#include <iostream>
#include <vector>

namespace {

constexpr uint32_t kSyntheticWorking0 = 0x10000000u;
constexpr uint32_t kSyntheticWorking1 = 0x20000000u;
constexpr uint32_t kSyntheticOutput = 0x30000000u;
constexpr uint32_t kSyntheticRecord0 = 0x40000000u;
constexpr uint32_t kSyntheticRecord1 = 0x50000000u;

uint32_t ReadWord(const void *base, size_t offset) {
    uint32_t value = 0;
    memcpy(&value,
           static_cast<const uint8_t *>(base) + offset,
           sizeof(value));
    return value;
}

const void *SyntheticPointer(uint32_t address) {
    return reinterpret_cast<const void *>(
            static_cast<uintptr_t>(address));
}

bool AllZero(const void *base, size_t offset, size_t length) {
    const uint8_t *bytes = static_cast<const uint8_t *>(base);
    for (size_t index = 0; index < length; ++index) {
        if (bytes[offset + index] != 0) {
            return false;
        }
    }
    return true;
}

const opcamera::ChromaLayout kLayouts[] = {
    opcamera::ChromaLayout::PLANAR,
    opcamera::ChromaLayout::PLANAR_VU,
    opcamera::ChromaLayout::UV_INTERLEAVED,
    opcamera::ChromaLayout::VU_INTERLEAVED,
};

const opcamera::ChromaDifference &ChromaForLayout(
        const opcamera::LayoutComparison &comparison,
        opcamera::ChromaLayout layout) {
    switch (layout) {
        case opcamera::ChromaLayout::PLANAR:
            return comparison.planar;
        case opcamera::ChromaLayout::PLANAR_VU:
            return comparison.planar_vu;
        case opcamera::ChromaLayout::UV_INTERLEAVED:
            return comparison.uv;
        case opcamera::ChromaLayout::VU_INTERLEAVED:
            return comparison.vu;
    }
    return comparison.planar;
}

opcamera::ChromaLayout OppositeLayout(
        opcamera::ChromaLayout layout) {
    switch (layout) {
        case opcamera::ChromaLayout::PLANAR:
            return opcamera::ChromaLayout::PLANAR_VU;
        case opcamera::ChromaLayout::PLANAR_VU:
            return opcamera::ChromaLayout::PLANAR;
        case opcamera::ChromaLayout::UV_INTERLEAVED:
            return opcamera::ChromaLayout::VU_INTERLEAVED;
        case opcamera::ChromaLayout::VU_INTERLEAVED:
            return opcamera::ChromaLayout::UV_INTERLEAVED;
    }
    return opcamera::ChromaLayout::PLANAR;
}

void PackFrame(uint8_t *target, const uint8_t *source,
               opcamera::ChromaLayout layout) {
    const size_t y_bytes = opcamera::SuperPhotoFixture::kYBytes;
    const size_t chroma_bytes =
            opcamera::SuperPhotoFixture::kChromaBytes;
    memcpy(target, source, y_bytes);
    const uint8_t *source_u = source + y_bytes;
    const uint8_t *source_v = source_u + chroma_bytes;
    uint8_t *target_chroma = target + y_bytes;
    switch (layout) {
        case opcamera::ChromaLayout::PLANAR:
            memcpy(target_chroma, source_u, chroma_bytes);
            memcpy(target_chroma + chroma_bytes,
                   source_v, chroma_bytes);
            break;
        case opcamera::ChromaLayout::PLANAR_VU:
            memcpy(target_chroma, source_v, chroma_bytes);
            memcpy(target_chroma + chroma_bytes,
                   source_u, chroma_bytes);
            break;
        case opcamera::ChromaLayout::UV_INTERLEAVED:
            for (size_t i = 0; i < chroma_bytes; ++i) {
                target_chroma[2 * i] = source_u[i];
                target_chroma[2 * i + 1] = source_v[i];
            }
            break;
        case opcamera::ChromaLayout::VU_INTERLEAVED:
            for (size_t i = 0; i < chroma_bytes; ++i) {
                target_chroma[2 * i] = source_v[i];
                target_chroma[2 * i + 1] = source_u[i];
            }
            break;
    }
}

bool YEqual(const opcamera::LayoutComparison &comparison) {
    return comparison.reference_valid && comparison.y == 0;
}

bool ChromaEqual(const opcamera::LayoutComparison &comparison,
                 const opcamera::ChromaDifference &difference) {
    return comparison.reference_valid &&
           difference.u == 0 && difference.v == 0;
}

bool FrameEqual(const opcamera::LayoutComparison &comparison,
                const opcamera::ChromaDifference &difference) {
    return YEqual(comparison) &&
           ChromaEqual(comparison, difference);
}

size_t MatchCount(const opcamera::LayoutComparison &comparison) {
    if (!comparison.reference_valid) {
        return 0;
    }
    size_t matches = 0;
    for (opcamera::ChromaLayout layout : kLayouts) {
        const opcamera::ChromaDifference &difference =
                ChromaForLayout(comparison, layout);
        if (comparison.y == 0 &&
            difference.u == 0 && difference.v == 0) {
            ++matches;
        }
    }
    return matches;
}

bool StatsInvariants(const opcamera::ChromaStatistics &stats) {
    const size_t pairs = opcamera::SuperPhotoFixture::kChromaBytes;
    return stats.uu + stats.vv + stats.uv +
                   stats.vu + stats.other == pairs &&
           stats.even_u + stats.even_v <= pairs &&
           stats.odd_u + stats.odd_v <= pairs &&
           stats.fill <= 2 * pairs &&
           stats.distinct <= 256;
}

bool SameChromaDifference(
        const opcamera::ChromaDifference &a,
        const opcamera::ChromaDifference &b) {
    return a.u == b.u && a.v == b.v &&
           a.u_in_range == b.u_in_range &&
           a.v_in_range == b.v_in_range;
}

bool SameLayoutComparison(
        const opcamera::LayoutComparison &a,
        const opcamera::LayoutComparison &b) {
    return a.reference_valid == b.reference_valid &&
           a.y == b.y &&
           SameChromaDifference(a.planar, b.planar) &&
           SameChromaDifference(a.planar_vu, b.planar_vu) &&
           SameChromaDifference(a.uv, b.uv) &&
           SameChromaDifference(a.vu, b.vu);
}

bool PrepareHostFixture(opcamera::SuperPhotoFixture &fixture) {
    if (!fixture.PrepareBuffers()) {
        return false;
    }
    return fixture.BuildAbi(
            SyntheticPointer(kSyntheticWorking0),
            SyntheticPointer(kSyntheticWorking1),
            SyntheticPointer(kSyntheticOutput),
            SyntheticPointer(kSyntheticRecord0),
            SyntheticPointer(kSyntheticRecord1));
}

struct FakeCall {
    int status = 0;
    size_t output_write_bytes = 0;
    size_t input_mutate_offset = static_cast<size_t>(-1);
    uint8_t *output_data = nullptr;
    uint8_t *input0_data = nullptr;
    bool layout_ok = false;
};

int FakeSuperPhoto(void *context, void *descriptor,
                   void *argument, void *unused) {
    FakeCall *call = static_cast<FakeCall *>(unused);
    if (call == nullptr || context == nullptr ||
        descriptor == nullptr || argument == nullptr) {
        return -99;
    }

    call->layout_ok =
            ReadWord(context, 0xa4) == 2 &&
            ReadWord(context, 0xac) == kSyntheticRecord0 &&
            ReadWord(context, 0xb0) == kSyntheticRecord1 &&
            ReadWord(context, 0x1bc) == 0 &&
            ReadWord(context, 0xacf4) == 0 &&
            ReadWord(descriptor, 0x0) == kSyntheticOutput &&
            ReadWord(descriptor, 0x4) == 0 &&
            ReadWord(descriptor, 0x8) == 640 &&
            ReadWord(descriptor, 0xc) == 480 &&
            ReadWord(argument, 0x0) == kSyntheticOutput;

    if (call->output_write_bytes > 0 &&
        call->output_data != nullptr) {
        memset(call->output_data, 0x3c,
               call->output_write_bytes);
    }
    if (call->input_mutate_offset !=
                static_cast<size_t>(-1) &&
        call->input0_data != nullptr &&
        call->input_mutate_offset <
                opcamera::SuperPhotoFixture::kFrameBytes) {
        call->input0_data[call->input_mutate_offset] ^= 0x01u;
    }
    return call->status;
}

int RunFake(opcamera::SuperPhotoFixture &fixture,
            FakeCall &call) {
    call.output_data = fixture.OutputBuffer().Data();
    call.input0_data = fixture.WorkingInputBuffer(0).Data();
    return FakeSuperPhoto(fixture.Context(),
                          fixture.Descriptor(),
                          fixture.Argument(), &call);
}

int failures = 0;

void ExpectCase(const char *name, bool ok) {
    if (ok) {
        std::cout << "PASS " << name << "\n";
        return;
    }
    ++failures;
    std::cerr << "FAIL " << name << "\n";
}

void BuildsTwoFrameContext() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    const void *context = fixture.Context();

    const bool ok =
            prepared && context != nullptr &&
            fixture.ContextBuffer().Size() == 0xb000 &&
            ReadWord(context, 0xa4) == 2 &&
            ReadWord(context, 0xac) == kSyntheticRecord0 &&
            ReadWord(context, 0xb0) == kSyntheticRecord1 &&
            ReadWord(context, 0x1bc) == 0 &&
            ReadWord(context, 0xacf4) == 0;

    ExpectCase("BuildsTwoFrameContext", ok);
}

void BuildsInputFrameRecords() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    const void *record0 = fixture.InputRecord(0).Data();
    const void *record1 = fixture.InputRecord(1).Data();
    const bool ok =
            prepared &&
            record0 != nullptr && record1 != nullptr &&
            record0 != record1 &&
            fixture.InputRecord(0).Size() == 0x10 &&
            fixture.InputRecord(1).Size() == 0x10 &&
            ReadWord(record0, 0x0) == kSyntheticWorking0 &&
            ReadWord(record0, 0x4) == 0 &&
            ReadWord(record0, 0x8) == 640 &&
            ReadWord(record0, 0xc) == 480 &&
            ReadWord(record1, 0x0) == kSyntheticWorking1 &&
            ReadWord(record1, 0x4) == 0 &&
            ReadWord(record1, 0x8) == 640 &&
            ReadWord(record1, 0xc) == 480;
    ExpectCase("BuildsInputFrameRecords", ok);
}

void BuildsDistinctOutputDescriptor() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    const bool ok =
            prepared &&
            fixture.Descriptor() != nullptr &&
            fixture.Descriptor() != fixture.Context() &&
            fixture.Descriptor() != fixture.Argument() &&
            fixture.DescriptorBuffer().Size() == 0x100 &&
            ReadWord(fixture.Descriptor(), 0x0) ==
                    kSyntheticOutput &&
            ReadWord(fixture.Descriptor(), 0x4) == 0 &&
            ReadWord(fixture.Descriptor(), 0x8) == 640 &&
            ReadWord(fixture.Descriptor(), 0xc) == 480;
    ExpectCase("BuildsDistinctOutputDescriptor", ok);
}

void BuildsNonNullArgumentStorage() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    const bool ok =
            prepared &&
            fixture.Argument() != nullptr &&
            fixture.Argument() != fixture.Context() &&
            fixture.Argument() != fixture.Descriptor() &&
            fixture.ArgumentBuffer().Size() == 0x100 &&
            ReadWord(fixture.Argument(), 0) ==
                    kSyntheticOutput;
    ExpectCase("BuildsNonNullArgumentStorage", ok);
}

void LeavesUnknownWordsZero() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    const void *context = fixture.Context();
    const bool ok =
            prepared &&
            AllZero(context, 0x04, 32) &&
            AllZero(context, 0x24, 128) &&
            AllZero(context, 0, 0xa4) &&
            AllZero(context, 0xa8, 0xac - 0xa4 - 4) &&
            AllZero(context, 0xb4, 0x1bc - 0xac - 8) &&
            ReadWord(context, 0x1bc) == 0 &&
            ReadWord(context, 0xacf4) == 0 &&
            AllZero(context, 0x1c0, 0xacf4 - 0x1bc - 4) &&
            AllZero(context, 0xacf8, 0xb000 - 0xacf4 - 4) &&
            ReadWord(fixture.Descriptor(), 0x4) == 0 &&
            AllZero(fixture.Descriptor(), 0x10, 0x100 - 0x10) &&
            AllZero(fixture.Argument(), 4, 0x100 - 4);
    ExpectCase("LeavesUnknownWordsZero", ok);
}

void RejectsOutOfRangeWrite() {
    uint8_t buffer[8];
    memset(buffer, 0xaa, sizeof(buffer));
    const bool ok =
            !opcamera::WriteWord(buffer, sizeof(buffer), 6,
                                 0x11223344u) &&
            !opcamera::WriteWord(nullptr, sizeof(buffer), 0,
                                 0x11223344u) &&
            !opcamera::WriteWord(buffer, sizeof(buffer), 9,
                                 0x11223344u) &&
            !opcamera::WritePointer(buffer, sizeof(buffer), 6,
                                    SyntheticPointer(0x1000u));
    bool unchanged = true;
    for (uint8_t value : buffer) {
        if (value != 0xaa) {
            unchanged = false;
        }
    }
    ExpectCase("RejectsOutOfRangeWrite", ok && unchanged);
}

void RejectsUnrepresentableAddress() {
    uint8_t buffer[4] = {0, 0, 0, 0};
#if UINTPTR_MAX > UINT32_MAX
    const uintptr_t wide =
            static_cast<uintptr_t>(UINT32_MAX) + 1;
    const bool rejected =
            !opcamera::WritePointer(
                    buffer, sizeof(buffer), 0,
                    reinterpret_cast<const void *>(wide));
    const bool ok = rejected &&
                    buffer[0] == 0 && buffer[1] == 0 &&
                    buffer[2] == 0 && buffer[3] == 0;
#else
    const bool ok = true;
#endif
    ExpectCase("RejectsUnrepresentableAddress", ok);
}

void RejectsInvalidFrameRecordAddresses() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = fixture.PrepareBuffers();
    const void *input0 = SyntheticPointer(kSyntheticWorking0);
    const void *input1 = SyntheticPointer(kSyntheticWorking1);
    const void *output = SyntheticPointer(kSyntheticOutput);
    const void *record0 = SyntheticPointer(kSyntheticRecord0);
    const void *record1 = SyntheticPointer(kSyntheticRecord1);
    const bool null0 =
            prepared &&
            !fixture.BuildAbi(input0, input1, output,
                              nullptr, record1);
    const bool null1 =
            prepared &&
            !fixture.BuildAbi(input0, input1, output,
                              record0, nullptr);
    const bool duplicate =
            prepared &&
            !fixture.BuildAbi(input0, input1, output,
                              record0, record0);
#if UINTPTR_MAX > UINT32_MAX
    const void *wide = reinterpret_cast<const void *>(
            static_cast<uintptr_t>(UINT32_MAX) + 1);
    const bool unrepresentable =
            prepared &&
            !fixture.BuildAbi(input0, input1, output,
                              wide, record1) &&
            !fixture.BuildAbi(input0, input1, output,
                              record0, wide);
#else
    const bool unrepresentable = true;
#endif
    ExpectCase("RejectsInvalidFrameRecordAddresses",
               prepared && null0 && null1 && duplicate &&
                       unrepresentable);
}

void ProducesDeterministicPlanarFrames() {
    opcamera::SuperPhotoFixture first;
    opcamera::SuperPhotoFixture second;
    const bool prepared =
            first.PrepareBuffers() && second.PrepareBuffers();
    if (!prepared) {
        ExpectCase("ProducesDeterministicPlanarFrames", false);
        return;
    }
    const uint8_t *input0 = first.InputBuffer(0).Data();
    const uint8_t *input1 = first.InputBuffer(1).Data();
    const uint8_t *working0 =
            first.WorkingInputBuffer(0).Data();
    const uint8_t *working1 =
            first.WorkingInputBuffer(1).Data();
    const uint8_t *output = first.OutputBuffer().Data();
    bool outputFilled = true;
    for (size_t index = 0;
         index < opcamera::SuperPhotoFixture::kOutputBytes;
         ++index) {
        if (output[index] != opcamera::kOutputFill) {
            outputFilled = false;
        }
    }
    const bool ok =
            prepared &&
            opcamera::SuperPhotoFixture::kWidth == 640 &&
            opcamera::SuperPhotoFixture::kHeight == 480 &&
            opcamera::SuperPhotoFixture::kFrames == 2 &&
            opcamera::SuperPhotoFixture::kYBytes == 307200 &&
            opcamera::SuperPhotoFixture::kChromaBytes == 76800 &&
            opcamera::SuperPhotoFixture::kFrameBytes == 460800 &&
            opcamera::SuperPhotoFixture::kInputBytes == 921600 &&
            opcamera::SuperPhotoFixture::kOutputBytes == 460800 &&
            first.InputBuffer(0).Size() ==
                    opcamera::SuperPhotoFixture::kFrameBytes &&
            first.InputBuffer(1).Size() ==
                    opcamera::SuperPhotoFixture::kFrameBytes &&
            working0 != nullptr && working1 != nullptr &&
            working0 != input0 && working1 != input1 &&
            working0 != working1 &&
            first.WorkingInputBuffer(0).Size() ==
                    opcamera::SuperPhotoFixture::kFrameBytes &&
            first.WorkingInputBuffer(1).Size() ==
                    opcamera::SuperPhotoFixture::kFrameBytes &&
            memcmp(working0, input0,
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            memcmp(working1, input1,
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            input0[0] == 16 &&
            input0[1] == 17 &&
            input0[opcamera::SuperPhotoFixture::kWidth] == 17 &&
            input1[0] == 19 &&
            input0[opcamera::SuperPhotoFixture::kYBytes] == 64 &&
            input0[opcamera::SuperPhotoFixture::kYBytes +
                   opcamera::SuperPhotoFixture::kChromaBytes -
                   1] == 76 &&
            input0[opcamera::SuperPhotoFixture::kYBytes +
                   opcamera::SuperPhotoFixture::kChromaBytes] ==
                    176 &&
            input0[opcamera::SuperPhotoFixture::kFrameBytes - 1] ==
                    218 &&
            memcmp(first.InputBuffer(0).Data(),
                   second.InputBuffer(0).Data(),
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            memcmp(first.InputBuffer(1).Data(),
                   second.InputBuffer(1).Data(),
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            first.Input0Checksum() == second.Input0Checksum() &&
            first.Input1Checksum() == second.Input1Checksum() &&
            outputFilled;
    ExpectCase("ProducesDeterministicPlanarFrames", ok);
}

void ReportsNonzeroReturn() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    FakeCall call;
    call.status = -1;
    call.output_write_bytes = 16;
    const int status = RunFake(fixture, call);
    const int code = fixture.Report(status);
    ExpectCase("ReportsNonzeroReturn",
               prepared && call.layout_ok && status == -1 &&
                       code == 10);
}

void DetectsUnchangedOutput() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    FakeCall call;
    const int status = RunFake(fixture, call);
    const int code = fixture.Report(status);
    ExpectCase("DetectsUnchangedOutput",
               prepared && call.layout_ok && code == 11);
}

void DetectsInputMutation() {
    bool ok = true;
    for (size_t frame = 0;
         frame < opcamera::SuperPhotoFixture::kFrames;
         ++frame) {
        opcamera::SuperPhotoFixture fixture;
        const bool prepared = PrepareHostFixture(fixture);
        if (!prepared) {
            ok = false;
            continue;
        }
        FakeCall call;
        call.output_write_bytes = 8;
        const int status = RunFake(fixture, call);
        fixture.InputBuffer(frame).Data()[0] ^= 0x01u;
        const int code = fixture.Report(status);
        ok = ok && call.layout_ok && status == 0 && code == 12;
    }
    ExpectCase("DetectsInputMutation", ok);
}

void DetectsPaddingDamage() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    const long page_value = sysconf(_SC_PAGESIZE);
    if (!prepared || page_value <= 0) {
        ExpectCase("DetectsPaddingDamage", false);
        return;
    }
    FakeCall call;
    call.output_write_bytes = 8;
    const int status = RunFake(fixture, call);
    const size_t page = static_cast<size_t>(page_value);
    const size_t rounded =
            ((opcamera::kDescriptorBytes + page - 1) / page) *
                    page;
    const size_t slack = rounded - opcamera::kDescriptorBytes;
    if (slack > 0) {
        fixture.DescriptorBuffer().Data()[-1] ^= 0x01u;
    }
    const int code = fixture.Report(status);
    ExpectCase("DetectsPaddingDamage",
               call.layout_ok && slack > 0 && code == 12);
}

void DetectsFrameRecordPaddingDamage() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    const long page_value = sysconf(_SC_PAGESIZE);
    if (!prepared || page_value <= 0) {
        ExpectCase("DetectsFrameRecordPaddingDamage", false);
        return;
    }
    FakeCall call;
    call.output_write_bytes = 8;
    const int status = RunFake(fixture, call);
    const size_t page = static_cast<size_t>(page_value);
    const size_t rounded = ((0x10 + page - 1) / page) * page;
    const size_t slack = rounded - 0x10;
    if (slack > 0) {
        fixture.InputRecord(0).Data()[-1] ^= 0x01u;
    }
    const int code = fixture.Report(status);
    ExpectCase("DetectsFrameRecordPaddingDamage",
               call.layout_ok && slack > 0 && code == 12);
}

void AcceptsChangedOutput() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    FakeCall call;
    call.output_write_bytes = 16;
    const int status = RunFake(fixture, call);
    const int code = fixture.Report(status);
    ExpectCase("AcceptsChangedOutput",
               prepared && call.layout_ok && code == 0);
}

void AcceptsWorkingInputMutation() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    FakeCall call;
    call.output_write_bytes = 8;
    call.input_mutate_offset = 0;
    const int status = RunFake(fixture, call);
    uint8_t *working0 = fixture.WorkingInputBuffer(0).Data();
    uint8_t *working1 = fixture.WorkingInputBuffer(1).Data();
    if (!prepared || working0 == nullptr || working1 == nullptr) {
        ExpectCase("AcceptsWorkingInputMutation", false);
        return;
    }
    const size_t kYBytes = opcamera::SuperPhotoFixture::kYBytes;
    const size_t kChromaBytes =
            opcamera::SuperPhotoFixture::kChromaBytes;
    working0[kYBytes] ^= 0x01u;
    working0[kYBytes + kChromaBytes] ^= 0x01u;
    working1[0] ^= 0x01u;
    working1[kYBytes] ^= 0x01u;
    working1[kYBytes + kChromaBytes] ^= 0x01u;
    const opcamera::InputObservation first =
            fixture.ObserveInput(0);
    const opcamera::InputObservation second =
            fixture.ObserveInput(1);
    const int code = fixture.Report(status);
    const bool ok =
            prepared && call.layout_ok && status == 0 && code == 0 &&
            !first.source_mutated && !second.source_mutated &&
            first.record_intact && second.record_intact &&
            first.working_changes.y == 1 &&
            first.working_changes.u == 1 &&
            first.working_changes.v == 1 &&
            first.working_changes.Total() == 3 &&
            second.working_changes.y == 1 &&
            second.working_changes.u == 1 &&
            second.working_changes.v == 1 &&
            second.working_changes.Total() == 3 &&
            memcmp(fixture.InputBuffer(0).Data(), working0,
                   opcamera::SuperPhotoFixture::kFrameBytes) != 0 &&
            memcmp(fixture.InputBuffer(1).Data(), working1,
                   opcamera::SuperPhotoFixture::kFrameBytes) != 0;
    ExpectCase("AcceptsWorkingInputMutation", ok);
}

void DetectsWorkingPaddingDamage() {
    const long page_value = sysconf(_SC_PAGESIZE);
    bool ok = page_value > 0;
    for (size_t frame = 0;
         frame < opcamera::SuperPhotoFixture::kFrames;
         ++frame) {
        opcamera::SuperPhotoFixture fixture;
        const bool prepared = PrepareHostFixture(fixture);
        if (!prepared || page_value <= 0) {
            ok = false;
            continue;
        }
        FakeCall call;
        call.output_write_bytes = 8;
        const int status = RunFake(fixture, call);
        const size_t page = static_cast<size_t>(page_value);
        const size_t rounded =
                ((opcamera::SuperPhotoFixture::kFrameBytes +
                  page - 1) / page) * page;
        const size_t slack =
                rounded - opcamera::SuperPhotoFixture::kFrameBytes;
        if (slack == 0) {
            ok = false;
            continue;
        }
        fixture.WorkingInputBuffer(frame).Data()[-1] ^= 0x01u;
        const int code = fixture.Report(status);
        ok = ok && call.layout_ok && code == 12;
    }
    ExpectCase("DetectsWorkingPaddingDamage", ok);
}

void ReportsOutputEquality() {
    bool ok = true;
    for (size_t source = 0;
         source < opcamera::SuperPhotoFixture::kFrames;
         ++source) {
        opcamera::SuperPhotoFixture fixture;
        const bool prepared = PrepareHostFixture(fixture);
        if (!prepared) {
            ok = false;
            continue;
        }
        FakeCall call;
        const int status = RunFake(fixture, call);
        uint8_t *working0 = fixture.WorkingInputBuffer(0).Data();
        uint8_t *working1 = fixture.WorkingInputBuffer(1).Data();
        if (working0 == nullptr || working1 == nullptr) {
            ok = false;
            continue;
        }
        working0[0] ^= 0x01u;
        working1[0] ^= 0x01u;
        memcpy(fixture.OutputBuffer().Data(),
               fixture.InputBuffer(source).Data(),
               opcamera::SuperPhotoFixture::kFrameBytes);
        const opcamera::InputObservation first =
                fixture.ObserveInput(0);
        const opcamera::InputObservation second =
                fixture.ObserveInput(1);
        const int code = fixture.Report(status);
        const bool expect0 = source == 0;
        const bool expect1 = source == 1;
        ok = ok && call.layout_ok && status == 0 && code == 0 &&
             first.output_equals_source == expect0 &&
             second.output_equals_source == expect1 &&
             !first.source_mutated && !second.source_mutated &&
             first.record_intact && second.record_intact;
    }
    ExpectCase("ReportsOutputEquality", ok);
}

void DetectsInputRecordMutation() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    if (!prepared) {
        ExpectCase("DetectsInputRecordMutation", false);
        return;
    }
    FakeCall call;
    call.output_write_bytes = 8;
    const int status = RunFake(fixture, call);
    fixture.InputRecord(0).Data()[0x4] ^= 0x01u;
    const opcamera::InputObservation first =
            fixture.ObserveInput(0);
    const opcamera::InputObservation second =
            fixture.ObserveInput(1);
    const int code = fixture.Report(status);
    const bool ok =
            call.layout_ok && status == 0 && code == 12 &&
            fixture.InputRecord(0).PaddingIntact() &&
            fixture.InputRecord(1).PaddingIntact() &&
            !first.record_intact && second.record_intact &&
            !first.source_mutated && !second.source_mutated;
    ExpectCase("DetectsInputRecordMutation", ok);
}

void GeneratesSpatialChromaPattern() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    if (!prepared) {
        ExpectCase("GeneratesSpatialChromaPattern", false);
        return;
    }

    const uint8_t *input0 = fixture.InputBuffer(0).Data();
    const uint8_t *input1 = fixture.InputBuffer(1).Data();
    const uint8_t *working0 =
            fixture.WorkingInputBuffer(0).Data();
    const uint8_t *working1 =
            fixture.WorkingInputBuffer(1).Data();
    const uint8_t *inputs[opcamera::SuperPhotoFixture::kFrames] = {
        input0, input1,
    };
    struct Sample {
        size_t col;
        size_t row;
        uint8_t u[opcamera::SuperPhotoFixture::kFrames];
        uint8_t v[opcamera::SuperPhotoFixture::kFrames];
    };
    const Sample samples[] = {
        {0, 0, {64, 71}, {176, 187}},
        {1, 0, {65, 72}, {181, 192}},
        {0, 1, {67, 74}, {177, 188}},
        {63, 0, {127, 70}, {235, 182}},
        {64, 0, {64, 71}, {176, 187}},
        {319, 239, {76, 83}, {218, 229}},
    };
    const size_t y_bytes =
            opcamera::SuperPhotoFixture::kYBytes;
    const size_t chroma_bytes =
            opcamera::SuperPhotoFixture::kChromaBytes;
    const size_t u_stride =
            opcamera::SuperPhotoFixture::kUStride;
    const size_t v_stride =
            opcamera::SuperPhotoFixture::kVStride;
    bool samples_ok = true;
    for (const Sample &sample : samples) {
        for (size_t frame = 0;
             frame < opcamera::SuperPhotoFixture::kFrames;
             ++frame) {
            const size_t u_index =
                    y_bytes + sample.row * u_stride + sample.col;
            const size_t v_index =
                    y_bytes + chroma_bytes +
                    sample.row * v_stride + sample.col;
            if (inputs[frame][u_index] != sample.u[frame] ||
                inputs[frame][v_index] != sample.v[frame]) {
                samples_ok = false;
            }
        }
    }

    bool ranges_ok = true;
    bool histograms_ok = true;
    bool distinct_ok = true;
    bool fill_ok = true;
    for (size_t frame = 0;
         frame < opcamera::SuperPhotoFixture::kFrames;
         ++frame) {
        size_t u_count[256] = {};
        size_t v_count[256] = {};
        bool region_seen[256] = {};
        for (size_t i = 0; i < chroma_bytes; ++i) {
            const uint8_t u = inputs[frame][y_bytes + i];
            const uint8_t v =
                    inputs[frame][y_bytes + chroma_bytes + i];
            if (u < opcamera::kChromaURangeMin ||
                u > opcamera::kChromaURangeMax) {
                ranges_ok = false;
            }
            if (v < opcamera::kChromaVRangeMin ||
                v > opcamera::kChromaVRangeMax) {
                ranges_ok = false;
            }
            if (u == opcamera::kOutputFill ||
                v == opcamera::kOutputFill) {
                fill_ok = false;
            }
            ++u_count[u];
            ++v_count[v];
            region_seen[u] = true;
            region_seen[v] = true;
        }
        size_t u_distinct = 0;
        size_t v_distinct = 0;
        size_t region_distinct = 0;
        for (size_t value = 0; value < 256; ++value) {
            if (u_count[value] > 0) {
                ++u_distinct;
                if (u_count[value] != 1200) {
                    histograms_ok = false;
                }
            }
            if (v_count[value] > 0) {
                ++v_distinct;
                if (v_count[value] != 1200) {
                    histograms_ok = false;
                }
            }
            if (region_seen[value]) {
                ++region_distinct;
            }
            if (value >= opcamera::kChromaURangeMin &&
                value <= opcamera::kChromaURangeMax &&
                u_count[value] != 1200) {
                histograms_ok = false;
            }
            if (value >= opcamera::kChromaVRangeMin &&
                value <= opcamera::kChromaVRangeMax &&
                v_count[value] != 1200) {
                histograms_ok = false;
            }
        }
        if (u_distinct != 64 || v_distinct != 64 ||
            region_distinct != 128) {
            distinct_ok = false;
        }
    }

    bool frames_differ = true;
    for (size_t i = 0; i < y_bytes; ++i) {
        if (input0[i] == input1[i]) {
            frames_differ = false;
        }
    }
    for (size_t i = 0; i < chroma_bytes; ++i) {
        if (input0[y_bytes + i] == input1[y_bytes + i] ||
            input0[y_bytes + chroma_bytes + i] ==
                    input1[y_bytes + chroma_bytes + i]) {
            frames_differ = false;
        }
    }

    const bool copies_ok =
            working0 != nullptr && working1 != nullptr &&
            memcmp(working0, input0,
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            memcmp(working1, input1,
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0;
    const opcamera::InputObservation obs0 =
            fixture.ObserveInput(0);
    const opcamera::InputObservation obs1 =
            fixture.ObserveInput(1);
    fixture.InputBuffer(0).Data()[y_bytes + chroma_bytes + 10] ^=
            0x01u;
    const bool rejects_chroma_mutation =
            fixture.ObserveInput(0).source_mutated;
    const bool ok =
            prepared && samples_ok && ranges_ok &&
            histograms_ok && distinct_ok && fill_ok &&
            frames_differ && copies_ok &&
            !obs0.source_mutated && !obs1.source_mutated &&
            rejects_chroma_mutation;
    ExpectCase("GeneratesSpatialChromaPattern", ok);
}

void DecodesKnownChromaLayouts() {
    bool ok = true;
    for (size_t source_index = 0;
         source_index < opcamera::SuperPhotoFixture::kFrames;
         ++source_index) {
        opcamera::SuperPhotoFixture fixture;
        if (!PrepareHostFixture(fixture)) {
            ok = false;
            continue;
        }
        const size_t frame_bytes =
                opcamera::SuperPhotoFixture::kFrameBytes;
        uint8_t *output = fixture.OutputBuffer().Data();
        const uint8_t *source =
                fixture.InputBuffer(source_index).Data();
        const uint8_t *source0 =
                fixture.InputBuffer(0).Data();
        const uint8_t *source1 =
                fixture.InputBuffer(1).Data();
        const uint8_t *working0 =
                fixture.WorkingInputBuffer(0).Data();
        const uint8_t *working1 =
                fixture.WorkingInputBuffer(1).Data();
        if (output == nullptr || source == nullptr ||
            source0 == nullptr || source1 == nullptr ||
            working0 == nullptr || working1 == nullptr) {
            ok = false;
            continue;
        }
        const std::vector<uint8_t> source0_before(
                source0, source0 + frame_bytes);
        const std::vector<uint8_t> source1_before(
                source1, source1 + frame_bytes);
        const std::vector<uint8_t> working0_before(
                working0, working0 + frame_bytes);
        const std::vector<uint8_t> working1_before(
                working1, working1 + frame_bytes);
        const void *context_ptr = fixture.Context();
        const void *descriptor_ptr = fixture.Descriptor();
        const void *argument_ptr = fixture.Argument();
        const void *record0_ptr =
                fixture.InputRecord(0).Data();
        const void *record1_ptr =
                fixture.InputRecord(1).Data();

        for (opcamera::ChromaLayout layout : kLayouts) {
            PackFrame(output, source, layout);
            const std::vector<uint8_t> candidate_before(
                    output, output + frame_bytes);
            const opcamera::LayoutComparison comparison =
                    fixture.CompareOutputToSource(source_index);
            const opcamera::ChromaStatistics stats =
                    fixture.AnalyzeOutputChroma();
            const opcamera::ChromaDifference &correct =
                    ChromaForLayout(comparison, layout);
            const opcamera::ChromaLayout opposite =
                    OppositeLayout(layout);
            const opcamera::ChromaDifference &opposite_diff =
                    ChromaForLayout(comparison, opposite);
            if (!comparison.reference_valid ||
                comparison.y != 0 ||
                correct.u != 0 || correct.v != 0 ||
                correct.u_in_range != 76800 ||
                correct.v_in_range != 76800) {
                ok = false;
            }
            if (opposite_diff.u != 76800 ||
                opposite_diff.v != 76800 ||
                opposite_diff.u_in_range != 0 ||
                opposite_diff.v_in_range != 0) {
                ok = false;
            }
            if (MatchCount(comparison) != 1 ||
                !FrameEqual(comparison, correct)) {
                ok = false;
            }
            if (stats.distinct != 128 ||
                stats.minimum != 64 || stats.maximum != 239 ||
                stats.fill != 0) {
                ok = false;
            }
            for (opcamera::ChromaLayout candidate : kLayouts) {
                if (candidate == layout || candidate == opposite) {
                    continue;
                }
                const opcamera::ChromaDifference &difference =
                        ChromaForLayout(comparison, candidate);
                if (difference.u_in_range != 38400 ||
                    difference.v_in_range != 38400) {
                    ok = false;
                }
            }
            if (memcmp(output, candidate_before.data(),
                       frame_bytes) != 0 ||
                memcmp(source0, source0_before.data(),
                       frame_bytes) != 0 ||
                memcmp(source1, source1_before.data(),
                       frame_bytes) != 0 ||
                memcmp(working0, working0_before.data(),
                       frame_bytes) != 0 ||
                memcmp(working1, working1_before.data(),
                       frame_bytes) != 0) {
                ok = false;
            }
            if (fixture.Context() != context_ptr ||
                fixture.Descriptor() != descriptor_ptr ||
                fixture.Argument() != argument_ptr ||
                fixture.OutputBuffer().Data() != output ||
                fixture.InputBuffer(0).Data() != source0 ||
                fixture.InputBuffer(1).Data() != source1 ||
                fixture.WorkingInputBuffer(0).Data() != working0 ||
                fixture.WorkingInputBuffer(1).Data() != working1 ||
                fixture.InputRecord(0).Data() != record0_ptr ||
                fixture.InputRecord(1).Data() != record1_ptr) {
                ok = false;
            }
        }
    }
    ExpectCase("DecodesKnownChromaLayouts", ok);
}

void ReportsPhysicalChromaStatistics() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    if (!prepared) {
        ExpectCase("ReportsPhysicalChromaStatistics", false);
        return;
    }
    uint8_t *output = fixture.OutputBuffer().Data();
    const uint8_t *source0 =
            fixture.InputBuffer(0).Data();
    const size_t y_bytes =
            opcamera::SuperPhotoFixture::kYBytes;
    const size_t chroma_bytes =
            opcamera::SuperPhotoFixture::kChromaBytes;
    if (output == nullptr || source0 == nullptr) {
        ExpectCase("ReportsPhysicalChromaStatistics", false);
        return;
    }

    bool ok = true;
    for (opcamera::ChromaLayout layout : kLayouts) {
        PackFrame(output, source0, layout);
        const opcamera::ChromaStatistics stats =
                fixture.AnalyzeOutputChroma();
        if (stats.distinct != 128 || stats.minimum != 64 ||
            stats.maximum != 239 || stats.fill != 0 ||
            !StatsInvariants(stats)) {
            ok = false;
        }
        switch (layout) {
            case opcamera::ChromaLayout::PLANAR:
            case opcamera::ChromaLayout::PLANAR_VU:
                if (stats.uu != 38400 || stats.vv != 38400 ||
                    stats.uv != 0 || stats.vu != 0 ||
                    stats.other != 0 ||
                    stats.even_u != 38400 ||
                    stats.even_v != 38400 ||
                    stats.odd_u != 38400 ||
                    stats.odd_v != 38400) {
                    ok = false;
                }
                break;
            case opcamera::ChromaLayout::UV_INTERLEAVED:
                if (stats.uu != 0 || stats.vv != 0 ||
                    stats.uv != 76800 || stats.vu != 0 ||
                    stats.other != 0 ||
                    stats.even_u != 76800 || stats.even_v != 0 ||
                    stats.odd_u != 0 || stats.odd_v != 76800) {
                    ok = false;
                }
                break;
            case opcamera::ChromaLayout::VU_INTERLEAVED:
                if (stats.uu != 0 || stats.vv != 0 ||
                    stats.uv != 0 || stats.vu != 76800 ||
                    stats.other != 0 ||
                    stats.even_u != 0 || stats.even_v != 76800 ||
                    stats.odd_u != 76800 || stats.odd_v != 0) {
                    ok = false;
                }
                break;
        }
    }

    for (size_t frame = 0;
         frame < opcamera::SuperPhotoFixture::kFrames;
         ++frame) {
        const opcamera::ChromaStatistics stats =
                fixture.AnalyzeWorkingChroma(frame);
        if (stats.distinct != 128 || stats.minimum != 64 ||
            stats.maximum != 239 || stats.fill != 0 ||
            stats.uu != 38400 || stats.vv != 38400 ||
            stats.uv != 0 || stats.vu != 0 ||
            stats.other != 0 ||
            stats.even_u != 38400 || stats.even_v != 38400 ||
            stats.odd_u != 38400 || stats.odd_v != 38400 ||
            !StatsInvariants(stats)) {
            ok = false;
        }
    }

    memset(output, opcamera::kOutputFill,
           opcamera::SuperPhotoFixture::kFrameBytes);
    const opcamera::ChromaStatistics fill_stats =
            fixture.AnalyzeOutputChroma();
    if (fill_stats.distinct != 1 ||
        fill_stats.minimum != opcamera::kOutputFill ||
        fill_stats.maximum != opcamera::kOutputFill ||
        fill_stats.fill != 2 * chroma_bytes ||
        fill_stats.even_u != 0 || fill_stats.even_v != 0 ||
        fill_stats.odd_u != 0 || fill_stats.odd_v != 0 ||
        fill_stats.uu != 0 || fill_stats.vv != 0 ||
        fill_stats.uv != 0 || fill_stats.vu != 0 ||
        fill_stats.other != chroma_bytes ||
        !StatsInvariants(fill_stats)) {
        ok = false;
    }

    PackFrame(output, source0, opcamera::ChromaLayout::PLANAR);
    const opcamera::ChromaStatistics before =
            fixture.AnalyzeOutputChroma();
    output[y_bytes + 1] = opcamera::kOutputFill;
    const opcamera::ChromaStatistics after =
            fixture.AnalyzeOutputChroma();
    if (before.uu != 38400 || before.other != 0 ||
        after.uu != before.uu - 1 ||
        after.other != before.other + 1 ||
        after.odd_u != before.odd_u - 1 ||
        after.fill != before.fill + 1 ||
        after.distinct != before.distinct + 1 ||
        !StatsInvariants(after)) {
        ok = false;
    }
    ExpectCase("ReportsPhysicalChromaStatistics", ok);
}

void SeparatesLumaChromaAndSpatialDifferences() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    if (!prepared) {
        ExpectCase("SeparatesLumaChromaAndSpatialDifferences", false);
        return;
    }
    uint8_t *output = fixture.OutputBuffer().Data();
    const uint8_t *source0 =
            fixture.InputBuffer(0).Data();
    const size_t frame_bytes =
            opcamera::SuperPhotoFixture::kFrameBytes;
    const size_t y_bytes =
            opcamera::SuperPhotoFixture::kYBytes;
    const size_t chroma_bytes =
            opcamera::SuperPhotoFixture::kChromaBytes;
    if (output == nullptr || source0 == nullptr) {
        ExpectCase("SeparatesLumaChromaAndSpatialDifferences", false);
        return;
    }
    memcpy(output, source0, frame_bytes);

    const opcamera::LayoutComparison base =
            fixture.CompareOutputToSource(0);
    const opcamera::ChromaDifference &base_planar = base.planar;
    bool ok =
            base.reference_valid && base.y == 0 &&
            base_planar.u == 0 && base_planar.v == 0 &&
            base_planar.u_in_range == 76800 &&
            base_planar.v_in_range == 76800 &&
            FrameEqual(base, base_planar);

    output[0] ^= 0x01u;
    const opcamera::LayoutComparison luma =
            fixture.CompareOutputToSource(0);
    const opcamera::ChromaDifference &luma_planar = luma.planar;
    ok = ok && luma.reference_valid && luma.y == 1 &&
         luma_planar.u == 0 && luma_planar.v == 0 &&
         luma_planar.u_in_range == 76800 &&
         luma_planar.v_in_range == 76800 &&
         !YEqual(luma) && ChromaEqual(luma, luma_planar) &&
         !FrameEqual(luma, luma_planar);

    output[y_bytes + 10] ^= 0x01u;
    const opcamera::LayoutComparison u_change =
            fixture.CompareOutputToSource(0);
    const opcamera::ChromaDifference &u_planar = u_change.planar;
    ok = ok && u_change.reference_valid && u_change.y == 1 &&
         u_planar.u == 1 && u_planar.v == 0 &&
         u_planar.u_in_range == 76800 &&
         u_planar.v_in_range == 76800 &&
         !ChromaEqual(u_change, u_planar);

    output[y_bytes + chroma_bytes + 10] ^= 0x01u;
    const opcamera::LayoutComparison v_change =
            fixture.CompareOutputToSource(0);
    const opcamera::ChromaDifference &v_planar = v_change.planar;
    ok = ok && v_change.reference_valid && v_change.y == 1 &&
         v_planar.u == 1 && v_planar.v == 1 &&
         v_planar.u_in_range == 76800 &&
         v_planar.v_in_range == 76800;

    memcpy(output, source0, frame_bytes);
    const uint8_t temporary = output[y_bytes];
    output[y_bytes] = output[y_bytes + 1];
    output[y_bytes + 1] = temporary;
    const opcamera::LayoutComparison swapped =
            fixture.CompareOutputToSource(0);
    const opcamera::ChromaDifference &swapped_planar = swapped.planar;
    ok = ok && swapped.reference_valid && swapped.y == 0 &&
         swapped_planar.u == 2 && swapped_planar.v == 0 &&
         swapped_planar.u_in_range == 76800 &&
         swapped_planar.v_in_range == 76800 &&
         YEqual(swapped) && !ChromaEqual(swapped, swapped_planar) &&
         !FrameEqual(swapped, swapped_planar);
    ExpectCase("SeparatesLumaChromaAndSpatialDifferences", ok);
}

void IdentifiesWorkingFrameRepacking() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    if (!prepared) {
        ExpectCase("IdentifiesWorkingFrameRepacking", false);
        return;
    }
    FakeCall call;
    call.output_write_bytes = 8;
    const int status = RunFake(fixture, call);
    const size_t frame_bytes =
            opcamera::SuperPhotoFixture::kFrameBytes;
    const uint8_t *source0 =
            fixture.InputBuffer(0).Data();
    const uint8_t *source1 =
            fixture.InputBuffer(1).Data();
    uint8_t *working0 =
            fixture.WorkingInputBuffer(0).Data();
    uint8_t *working1 =
            fixture.WorkingInputBuffer(1).Data();
    if (!prepared || status != 0 || !call.layout_ok ||
        source0 == nullptr || source1 == nullptr ||
        working0 == nullptr || working1 == nullptr) {
        ExpectCase("IdentifiesWorkingFrameRepacking", false);
        return;
    }

    const std::vector<uint8_t> source0_before(
            source0, source0 + frame_bytes);
    const std::vector<uint8_t> source1_before(
            source1, source1 + frame_bytes);
    const opcamera::LayoutComparison output_before0 =
            fixture.CompareOutputToSource(0);
    const opcamera::LayoutComparison output_before1 =
            fixture.CompareOutputToSource(1);

    PackFrame(working0, source0,
              opcamera::ChromaLayout::UV_INTERLEAVED);
    PackFrame(working1, source1,
              opcamera::ChromaLayout::VU_INTERLEAVED);

    const opcamera::LayoutComparison working_compare0 =
            fixture.CompareWorkingToSource(0);
    const opcamera::LayoutComparison working_compare1 =
            fixture.CompareWorkingToSource(1);
    const opcamera::ChromaDifference &uv0 =
            ChromaForLayout(working_compare0,
                            opcamera::ChromaLayout::UV_INTERLEAVED);
    const opcamera::ChromaDifference &vu1 =
            ChromaForLayout(working_compare1,
                            opcamera::ChromaLayout::VU_INTERLEAVED);
    const opcamera::ChromaDifference &opposite0 =
            ChromaForLayout(working_compare0,
                            opcamera::ChromaLayout::VU_INTERLEAVED);
    const opcamera::ChromaDifference &opposite1 =
            ChromaForLayout(working_compare1,
                            opcamera::ChromaLayout::UV_INTERLEAVED);
    const opcamera::InputObservation obs0 =
            fixture.ObserveInput(0);
    const opcamera::InputObservation obs1 =
            fixture.ObserveInput(1);
    const opcamera::LayoutComparison output_after0 =
            fixture.CompareOutputToSource(0);
    const opcamera::LayoutComparison output_after1 =
            fixture.CompareOutputToSource(1);
    const int code = fixture.Report(status);

    const bool ok =
            working_compare0.reference_valid &&
            working_compare1.reference_valid &&
            working_compare0.y == 0 && working_compare1.y == 0 &&
            FrameEqual(working_compare0, uv0) &&
            MatchCount(working_compare0) == 1 &&
            uv0.u == 0 && uv0.v == 0 &&
            uv0.u_in_range == 76800 &&
            uv0.v_in_range == 76800 &&
            opposite0.u == 76800 && opposite0.v == 76800 &&
            opposite0.u_in_range == 0 &&
            opposite0.v_in_range == 0 &&
            FrameEqual(working_compare1, vu1) &&
            MatchCount(working_compare1) == 1 &&
            vu1.u == 0 && vu1.v == 0 &&
            vu1.u_in_range == 76800 &&
            vu1.v_in_range == 76800 &&
            opposite1.u == 76800 && opposite1.v == 76800 &&
            opposite1.u_in_range == 0 &&
            opposite1.v_in_range == 0 &&
            memcmp(source0, source0_before.data(),
                   frame_bytes) == 0 &&
            memcmp(source1, source1_before.data(),
                   frame_bytes) == 0 &&
            !obs0.source_mutated && !obs1.source_mutated &&
            obs0.working_changes.Total() > 0 &&
            obs1.working_changes.Total() > 0 &&
            obs0.record_intact && obs1.record_intact &&
            fixture.WorkingInputBuffer(0).PaddingIntact() &&
            fixture.WorkingInputBuffer(1).PaddingIntact() &&
            SameLayoutComparison(output_before0, output_after0) &&
            SameLayoutComparison(output_before1, output_after1) &&
            output_after0.reference_valid &&
            output_after1.reference_valid &&
            output_after0.y > 0 &&
            status == 0 && code == 0;
    ExpectCase("IdentifiesWorkingFrameRepacking", ok);
}

void RejectsInvalidLayoutReferences() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    if (!prepared) {
        ExpectCase("RejectsInvalidLayoutReferences", false);
        return;
    }
    const size_t frame_bytes =
            opcamera::SuperPhotoFixture::kFrameBytes;
    uint8_t *output = fixture.OutputBuffer().Data();
    const uint8_t *source1 =
            fixture.InputBuffer(1).Data();
    uint8_t *working0 =
            fixture.WorkingInputBuffer(0).Data();
    if (output == nullptr || source1 == nullptr ||
        working0 == nullptr) {
        ExpectCase("RejectsInvalidLayoutReferences", false);
        return;
    }
    memcpy(output, source1, frame_bytes);
    const std::vector<uint8_t> working0_before(
            working0, working0 + frame_bytes);
    fixture.InputBuffer(0).Data()[0] ^= 0x01u;

    const opcamera::LayoutComparison bad_output =
            fixture.CompareOutputToSource(0);
    const opcamera::LayoutComparison good_output =
            fixture.CompareOutputToSource(1);
    const opcamera::LayoutComparison bad_working =
            fixture.CompareWorkingToSource(0);
    const opcamera::LayoutComparison good_working =
            fixture.CompareWorkingToSource(1);
    bool invalid_predicates_false = true;
    for (opcamera::ChromaLayout layout : kLayouts) {
        const opcamera::ChromaDifference &bad_output_diff =
                ChromaForLayout(bad_output, layout);
        if (YEqual(bad_output) ||
            ChromaEqual(bad_output, bad_output_diff) ||
            FrameEqual(bad_output, bad_output_diff)) {
            invalid_predicates_false = false;
        }
        const opcamera::ChromaDifference &bad_working_diff =
                ChromaForLayout(bad_working, layout);
        if (YEqual(bad_working) ||
            ChromaEqual(bad_working, bad_working_diff) ||
            FrameEqual(bad_working, bad_working_diff)) {
            invalid_predicates_false = false;
        }
    }
    const opcamera::ChromaDifference &good_output_planar =
            good_output.planar;
    const opcamera::ChromaDifference &good_working_planar =
            good_working.planar;
    const opcamera::InputObservation obs0 =
            fixture.ObserveInput(0);
    const opcamera::InputObservation obs1 =
            fixture.ObserveInput(1);
    const int code = fixture.Report(0);
    const bool ok =
            !bad_output.reference_valid &&
            !bad_working.reference_valid &&
            invalid_predicates_false &&
            good_output.reference_valid &&
            good_working.reference_valid &&
            good_output.y == 0 && good_working.y == 0 &&
            FrameEqual(good_output, good_output_planar) &&
            FrameEqual(good_working, good_working_planar) &&
            good_output_planar.u == 0 &&
            good_output_planar.v == 0 &&
            good_working_planar.u == 0 &&
            good_working_planar.v == 0 &&
            memcmp(working0, working0_before.data(),
                   frame_bytes) == 0 &&
            obs0.source_mutated && !obs1.source_mutated &&
            code == 12;
    ExpectCase("RejectsInvalidLayoutReferences", ok);
}

}  // namespace

int main() {
    const std::initializer_list<void (*)()> tests = {
            BuildsTwoFrameContext,
            BuildsInputFrameRecords,
            BuildsDistinctOutputDescriptor,
            BuildsNonNullArgumentStorage,
            LeavesUnknownWordsZero,
            RejectsOutOfRangeWrite,
            RejectsUnrepresentableAddress,
            RejectsInvalidFrameRecordAddresses,
            ProducesDeterministicPlanarFrames,
            ReportsNonzeroReturn,
            DetectsUnchangedOutput,
            DetectsInputMutation,
            DetectsPaddingDamage,
            DetectsFrameRecordPaddingDamage,
            AcceptsChangedOutput,
            AcceptsWorkingInputMutation,
            DetectsWorkingPaddingDamage,
            ReportsOutputEquality,
            DetectsInputRecordMutation,
            GeneratesSpatialChromaPattern,
            DecodesKnownChromaLayouts,
            ReportsPhysicalChromaStatistics,
            SeparatesLumaChromaAndSpatialDifferences,
            IdentifiesWorkingFrameRepacking,
            RejectsInvalidLayoutReferences,
    };
    for (void (*test)() : tests) {
        test();
    }

    if (failures != 0) {
        std::cerr << failures << " failed\n";
        return 1;
    }
    std::cout << tests.size() << " passed\n";
    return 0;
}
