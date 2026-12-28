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

#include <iostream>

namespace {

constexpr uint32_t kSyntheticInput0 = 0x10000000u;
constexpr uint32_t kSyntheticInput1 = 0x20000000u;
constexpr uint32_t kSyntheticOutput = 0x30000000u;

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
            SyntheticPointer(kSyntheticInput0),
            SyntheticPointer(kSyntheticInput1),
            SyntheticPointer(kSyntheticOutput));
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
            ReadWord(context, opcamera::kFrameCountOffset) ==
                    opcamera::SuperPhotoFixture::kFrames &&
            ReadWord(context, opcamera::kFramePointersOffset) ==
                    kSyntheticInput0 &&
            ReadWord(context,
                     opcamera::kFramePointersOffset +
                             sizeof(uint32_t)) ==
                    kSyntheticInput1 &&
            ReadWord(descriptor, 0) == kSyntheticOutput &&
            ReadWord(argument, 0) == kSyntheticOutput;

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
    call.input0_data = fixture.InputBuffer(0).Data();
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
            fixture.ContextBuffer().Size() ==
                    opcamera::kContextBytes &&
            ReadWord(context, opcamera::kFrameCountOffset) ==
                    opcamera::SuperPhotoFixture::kFrames &&
            ReadWord(context, opcamera::kFramePointersOffset) ==
                    kSyntheticInput0 &&
            ReadWord(context,
                     opcamera::kFramePointersOffset +
                             sizeof(uint32_t)) ==
                    kSyntheticInput1;
    ExpectCase("BuildsTwoFrameContext", ok);
}

void BuildsDistinctOutputDescriptor() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    const bool ok =
            prepared &&
            fixture.Descriptor() != nullptr &&
            fixture.Descriptor() != fixture.Context() &&
            fixture.Descriptor() != fixture.Argument() &&
            fixture.DescriptorBuffer().Size() ==
                    opcamera::kDescriptorBytes &&
            ReadWord(fixture.Descriptor(), 0) ==
                    kSyntheticOutput;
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
            fixture.ArgumentBuffer().Size() ==
                    opcamera::kArgumentBytes &&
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
            AllZero(context, 0, opcamera::kFrameCountOffset) &&
            AllZero(context,
                    opcamera::kFrameCountOffset + sizeof(uint32_t),
                    opcamera::kFramePointersOffset -
                            opcamera::kFrameCountOffset -
                            sizeof(uint32_t)) &&
            AllZero(context,
                    opcamera::kFramePointersOffset +
                            2 * sizeof(uint32_t),
                    opcamera::kParameterOffset -
                            opcamera::kFramePointersOffset -
                            2 * sizeof(uint32_t)) &&
            ReadWord(context, opcamera::kParameterOffset) == 0 &&
            ReadWord(context, opcamera::kBufferArgumentOffset) == 0 &&
            AllZero(context,
                    opcamera::kParameterOffset + sizeof(uint32_t),
                    opcamera::kBufferArgumentOffset -
                            opcamera::kParameterOffset -
                            sizeof(uint32_t)) &&
            AllZero(context,
                    opcamera::kBufferArgumentOffset +
                            sizeof(uint32_t),
                    opcamera::kContextBytes -
                            opcamera::kBufferArgumentOffset -
                            sizeof(uint32_t)) &&
            AllZero(fixture.Descriptor(), sizeof(uint32_t),
                    opcamera::kDescriptorBytes - sizeof(uint32_t)) &&
            AllZero(fixture.Argument(), sizeof(uint32_t),
                    opcamera::kArgumentBytes - sizeof(uint32_t));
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

void ProducesDeterministicPlanarFrames() {
    opcamera::SuperPhotoFixture first;
    opcamera::SuperPhotoFixture second;
    const bool prepared =
            first.PrepareBuffers() && second.PrepareBuffers();
    const uint8_t *input0 = first.InputBuffer(0).Data();
    const uint8_t *input1 = first.InputBuffer(1).Data();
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
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    FakeCall call;
    call.output_write_bytes = 8;
    call.input_mutate_offset = 0;
    const int status = RunFake(fixture, call);
    const int code = fixture.Report(status);
    ExpectCase("DetectsInputMutation",
               prepared && call.layout_ok && code == 12);
}

void DetectsPaddingDamage() {
    opcamera::SuperPhotoFixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    FakeCall call;
    call.output_write_bytes = 8;
    const int status = RunFake(fixture, call);
    const long page_value = sysconf(_SC_PAGESIZE);
    const size_t page = page_value > 0
            ? static_cast<size_t>(page_value) : 0;
    const size_t rounded = page == 0 ? 0 :
            ((opcamera::kDescriptorBytes + page - 1) / page) *
                    page;
    const size_t slack = rounded - opcamera::kDescriptorBytes;
    if (slack > 0) {
        fixture.DescriptorBuffer().Data()[-1] ^= 0x01u;
    }
    const int code = fixture.Report(status);
    ExpectCase("DetectsPaddingDamage",
               prepared && call.layout_ok && slack > 0 &&
                       code == 12);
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

}  // namespace

int main() {
    BuildsTwoFrameContext();
    BuildsDistinctOutputDescriptor();
    BuildsNonNullArgumentStorage();
    LeavesUnknownWordsZero();
    RejectsOutOfRangeWrite();
    RejectsUnrepresentableAddress();
    ProducesDeterministicPlanarFrames();
    ReportsNonzeroReturn();
    DetectsUnchangedOutput();
    DetectsInputMutation();
    DetectsPaddingDamage();
    AcceptsChangedOutput();

    if (failures != 0) {
        std::cerr << failures << " failed\n";
        return 1;
    }
    std::cout << "12 passed\n";
    return 0;
}
