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
            input0[opcamera::SuperPhotoFixture::kYBytes] ==
                    opcamera::kChromaU &&
            input0[opcamera::SuperPhotoFixture::kYBytes +
                   opcamera::SuperPhotoFixture::kChromaBytes -
                   1] == opcamera::kChromaU &&
            input0[opcamera::SuperPhotoFixture::kYBytes +
                   opcamera::SuperPhotoFixture::kChromaBytes] ==
                    opcamera::kChromaV &&
            input0[opcamera::SuperPhotoFixture::kFrameBytes - 1] ==
                    opcamera::kChromaV &&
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
