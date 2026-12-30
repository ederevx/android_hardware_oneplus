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

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <initializer_list>
#include <iostream>
#include <string>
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

void SplitSubmittedChroma(uint8_t *working,
                          const uint8_t *source,
                          bool reverse) {
    using Fixture = opcamera::SuperPhotoFixture;
    const size_t n = Fixture::kChromaBytes;
    const uint8_t *c = source + Fixture::kYBytes;
    uint8_t *w = working + Fixture::kYBytes;
    memcpy(working, source, Fixture::kYBytes);
    for (size_t i = 0; i < n; ++i) {
        const size_t pair = 2 * i;
        w[i] = c[pair + (reverse ? 1 : 0)];
        w[n + i] = c[pair + (reverse ? 0 : 1)];
    }
}

bool SameChromaWindow(const opcamera::ChromaWindow &a,
                      const opcamera::ChromaWindow &b) {
    return a.u == b.u && a.v == b.v &&
           a.other == b.other;
}

bool SameChromaMap(const opcamera::ChromaMap &a,
                   const opcamera::ChromaMap &b) {
    if (a.u != b.u || a.v != b.v ||
        a.other != b.other ||
        a.transitions != b.transitions ||
        a.exceptions != b.exceptions ||
        a.first_exception != b.first_exception ||
        a.last_exception != b.last_exception ||
        a.pure_u != b.pure_u ||
        a.pure_v != b.pure_v ||
        a.mixed != b.mixed ||
        a.other_windows != b.other_windows ||
        a.run_count != b.run_count) {
        return false;
    }
    for (size_t i = 0; i < opcamera::ChromaMap::kMaxRuns; ++i) {
        if (a.runs[i].start != b.runs[i].start ||
            a.runs[i].length != b.runs[i].length ||
            !SameChromaWindow(a.runs[i].population,
                              b.runs[i].population)) {
            return false;
        }
    }
    return true;
}

bool SameChromaStatistics(const opcamera::ChromaStatistics &a,
                          const opcamera::ChromaStatistics &b) {
    return a.distinct == b.distinct &&
           a.minimum == b.minimum &&
           a.maximum == b.maximum &&
           a.fill == b.fill &&
           a.even_u == b.even_u &&
           a.even_v == b.even_v &&
           a.odd_u == b.odd_u &&
           a.odd_v == b.odd_v &&
           a.uu == b.uu &&
           a.vv == b.vv &&
           a.uv == b.uv &&
           a.vu == b.vu &&
           a.other == b.other &&
           SameChromaMap(a.map, b.map);
}

bool HasRun(const opcamera::ChromaMap &map,
            size_t index,
            size_t start,
            size_t length,
            size_t u,
            size_t v,
            size_t other) {
    if (index >= opcamera::ChromaMap::kMaxRuns ||
        index >= map.run_count) {
        return false;
    }
    const opcamera::ChromaRun &run = map.runs[index];
    return run.start == start &&
           run.length == length &&
           run.population.u == u &&
           run.population.v == v &&
           run.population.other == other;
}

bool AllPaddingIntact(
        const opcamera::SuperPhotoFixture &fixture) {
    return fixture.InputBuffer(0).PaddingIntact() &&
           fixture.InputBuffer(1).PaddingIntact() &&
           fixture.WorkingInputBuffer(0).PaddingIntact() &&
           fixture.WorkingInputBuffer(1).PaddingIntact() &&
           fixture.SubmittedInputBuffer(0).PaddingIntact() &&
           fixture.SubmittedInputBuffer(1).PaddingIntact() &&
           fixture.OutputBuffer().PaddingIntact() &&
           fixture.ContextBuffer().PaddingIntact() &&
           fixture.DescriptorBuffer().PaddingIntact() &&
           fixture.ArgumentBuffer().PaddingIntact() &&
           fixture.InputRecord(0).PaddingIntact() &&
           fixture.InputRecord(1).PaddingIntact();
}

size_t CountOccurrences(const std::string &text,
                        const std::string &needle) {
    size_t count = 0;
    size_t offset = 0;
    while ((offset = text.find(needle, offset)) !=
           std::string::npos) {
        ++count;
        offset += needle.size();
    }
    return count;
}

std::string CaptureReport(opcamera::SuperPhotoFixture &fixture,
                          int status,
                          int *code) {
    if (code != nullptr) {
        *code = -1;
    }
    std::cout.flush();
    if (fflush(stdout) != 0) {
        return std::string();
    }
    const int fd = memfd_create("superphoto-report", MFD_CLOEXEC);
    if (fd < 0) {
        return std::string();
    }
    FILE *capture = fdopen(fd, "w+");
    if (capture == nullptr) {
        close(fd);
        return std::string();
    }
    const int saved = dup(STDOUT_FILENO);
    if (saved < 0) {
        fclose(capture);
        return std::string();
    }
    if (dup2(fileno(capture), STDOUT_FILENO) < 0) {
        close(saved);
        fclose(capture);
        return std::string();
    }
    const int result = fixture.Report(status);
    const bool flush_ok = fflush(stdout) == 0;
    if (dup2(saved, STDOUT_FILENO) < 0) {
        close(saved);
        fclose(capture);
        return std::string();
    }
    close(saved);
    if (!flush_ok) {
        fclose(capture);
        return std::string();
    }
    rewind(capture);
    std::string output;
    char buffer[4096];
    for (;;) {
        const size_t count =
                fread(buffer, 1, sizeof(buffer), capture);
        if (count == 0) {
            break;
        }
        output.append(buffer, count);
    }
    const bool read_ok = ferror(capture) == 0;
    fclose(capture);
    if (!read_ok) {
        return std::string();
    }
    if (code != nullptr) {
        *code = result;
    }
    return output;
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
    std::vector<uint8_t> expected0(
            opcamera::SuperPhotoFixture::kFrameBytes);
    std::vector<uint8_t> expected1(
            opcamera::SuperPhotoFixture::kFrameBytes);
    PackFrame(expected0.data(), input0,
              opcamera::ChromaLayout::VU_INTERLEAVED);
    PackFrame(expected1.data(), input1,
              opcamera::ChromaLayout::VU_INTERLEAVED);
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
            first.SubmittedInputBuffer(0).Size() ==
                    opcamera::SuperPhotoFixture::kFrameBytes &&
            first.SubmittedInputBuffer(1).Size() ==
                    opcamera::SuperPhotoFixture::kFrameBytes &&
            memcmp(working0, expected0.data(),
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            memcmp(working1, expected1.data(),
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            memcmp(first.SubmittedInputBuffer(0).Data(),
                   expected0.data(),
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            memcmp(first.SubmittedInputBuffer(1).Data(),
                   expected1.data(),
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            memcmp(working0, input0,
                   opcamera::SuperPhotoFixture::kYBytes) == 0 &&
            memcmp(working1, input1,
                   opcamera::SuperPhotoFixture::kYBytes) == 0 &&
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

    std::vector<uint8_t> expected0(
            opcamera::SuperPhotoFixture::kFrameBytes);
    std::vector<uint8_t> expected1(
            opcamera::SuperPhotoFixture::kFrameBytes);
    PackFrame(expected0.data(), input0,
              opcamera::ChromaLayout::VU_INTERLEAVED);
    PackFrame(expected1.data(), input1,
              opcamera::ChromaLayout::VU_INTERLEAVED);
    const bool copies_ok =
            working0 != nullptr && working1 != nullptr &&
            memcmp(working0, expected0.data(),
                   opcamera::SuperPhotoFixture::kFrameBytes) == 0 &&
            memcmp(working1, expected1.data(),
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
            stats.uu != 0 || stats.vv != 0 ||
            stats.uv != 0 || stats.vu != 76800 ||
            stats.other != 0 ||
            stats.even_u != 0 || stats.even_v != 76800 ||
            stats.odd_u != 76800 || stats.odd_v != 0 ||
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
        fill_stats.map.u != 0 || fill_stats.map.v != 0 ||
        fill_stats.map.other != 2 * chroma_bytes ||
        fill_stats.map.pure_u != 0 || fill_stats.map.pure_v != 0 ||
        fill_stats.map.mixed != 0 ||
        fill_stats.map.other_windows != 480 ||
        fill_stats.map.transitions != 0 ||
        fill_stats.map.exceptions != 2 * chroma_bytes ||
        fill_stats.map.first_exception != 0 ||
        fill_stats.map.last_exception != 2 * chroma_bytes - 1 ||
        fill_stats.map.run_count != 1 ||
        !HasRun(fill_stats.map, 0, 0, 480, 0, 0, 320) ||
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
            obs0.submitted_intact && obs1.submitted_intact &&
            obs0.working_changes.Total() > 0 &&
            obs1.working_changes.Total() == 0 &&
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
    const opcamera::ChromaDifference &good_working_vu =
            ChromaForLayout(good_working,
                            opcamera::ChromaLayout::VU_INTERLEAVED);
    const opcamera::InputObservation obs0 =
            fixture.ObserveInput(0);
    const opcamera::InputObservation obs1 =
            fixture.ObserveInput(1);
    int report_code = -1;
    const std::string report =
            CaptureReport(fixture, 0, &report_code);
    const opcamera::InputObservation missing =
            fixture.ObserveInput(
                    opcamera::SuperPhotoFixture::kFrames);
    opcamera::SuperPhotoFixture unprepared;
    const opcamera::InputObservation unready =
            unprepared.ObserveInput(0);
    const bool ok =
            !bad_output.reference_valid &&
            !bad_working.reference_valid &&
            invalid_predicates_false &&
            good_output.reference_valid &&
            good_working.reference_valid &&
            good_output.y == 0 && good_working.y == 0 &&
            FrameEqual(good_output, good_output_planar) &&
            FrameEqual(good_working, good_working_vu) &&
            MatchCount(good_working) == 1 &&
            good_output_planar.u == 0 &&
            good_output_planar.v == 0 &&
            good_working_vu.u == 0 &&
            good_working_vu.v == 0 &&
            good_working.planar.u != 0 &&
            good_working.planar.v != 0 &&
            memcmp(working0, working0_before.data(),
                   frame_bytes) == 0 &&
            obs0.source_mutated && !obs1.source_mutated &&
            !obs0.split.reference_valid &&
            obs1.split.reference_valid &&
            CountOccurrences(report,
                    "SUPERPHOTO SPLIT buffer=working0 source=0 "
                    "reference=SUBMITTED reference_valid=0\n") == 1 &&
            CountOccurrences(report,
                    "SUPERPHOTO SPLIT buffer=working0 source=0 "
                    "reference=SUBMITTED order=") == 0 &&
            CountOccurrences(report,
                    "SUPERPHOTO SPLIT buffer=working1 source=1 "
                    "reference=SUBMITTED order=") == 2 &&
            CountOccurrences(report,
                    "SUPERPHOTO RECOVERY frame=0 source=0 "
                    "reference_valid=0\n") == 1 &&
            CountOccurrences(report,
                    "SUPERPHOTO LAYOUT buffer=working0 source=0 "
                    "reference_valid=0\n") == 1 &&
            !missing.split.reference_valid &&
            !unready.split.reference_valid &&
            report_code == 12;
    ExpectCase("RejectsInvalidLayoutReferences", ok);
}

void RecoversSubmittedChromaSplits() {
    using Fixture = opcamera::SuperPhotoFixture;
    bool ok = true;
    for (size_t source_index = 0;
         source_index < Fixture::kFrames;
         ++source_index) {
        for (int reverse_value = 0; reverse_value < 2;
             ++reverse_value) {
            const bool reverse = reverse_value != 0;
            Fixture fixture;
            if (!PrepareHostFixture(fixture)) {
                ok = false;
                continue;
            }
            const uint8_t *source =
                    fixture.InputBuffer(source_index).Data();
            const uint8_t *submitted =
                    fixture.SubmittedInputBuffer(source_index).Data();
            uint8_t *working =
                    fixture.WorkingInputBuffer(source_index).Data();
            const uint8_t *output =
                    fixture.OutputBuffer().Data();
            if (source == nullptr || submitted == nullptr ||
                working == nullptr || output == nullptr) {
                ok = false;
                continue;
            }
            const std::vector<uint8_t> source_before(
                    source, source + Fixture::kFrameBytes);
            const std::vector<uint8_t> submitted_before(
                    submitted, submitted + Fixture::kFrameBytes);
            const std::vector<uint8_t> output_before(
                    output, output + Fixture::kFrameBytes);
            SplitSubmittedChroma(working, submitted, reverse);
            const std::vector<uint8_t> working_before(
                    working, working + Fixture::kFrameBytes);
            const opcamera::InputObservation observation =
                    fixture.ObserveInput(source_index);
            const opcamera::ChromaStatistics stats =
                    fixture.AnalyzeWorkingChroma(source_index);

            const bool storage_unchanged =
                    memcmp(source, source_before.data(),
                           Fixture::kFrameBytes) == 0 &&
                    memcmp(submitted, submitted_before.data(),
                           Fixture::kFrameBytes) == 0 &&
                    memcmp(output, output_before.data(),
                           Fixture::kFrameBytes) == 0 &&
                    memcmp(working, working_before.data(),
                           Fixture::kFrameBytes) == 0 &&
                    observation.record_intact &&
                    AllPaddingIntact(fixture);
            if (!storage_unchanged) {
                ok = false;
            }

            const opcamera::SplitDifference &matched =
                    reverse
                            ? observation.split.odd_even
                            : observation.split.even_odd;
            const opcamera::SplitDifference &opposite =
                    reverse
                            ? observation.split.even_odd
                            : observation.split.odd_even;
            const bool split_ok =
                    observation.split.reference_valid &&
                    !observation.source_mutated &&
                    observation.submitted_intact &&
                    observation.working_changes.y == 0 &&
                    matched.Total() == 0 &&
                    opposite.first == Fixture::kChromaBytes &&
                    opposite.second == Fixture::kChromaBytes;
            if (!split_ok) {
                ok = false;
            }
            if (reverse) {
                const bool canonical_ok =
                        observation.canonical_equal &&
                        observation.canonical_changes.y == 0 &&
                        observation.canonical_changes.u == 0 &&
                        observation.canonical_changes.v == 0 &&
                        observation.working_changes.y == 0 &&
                        observation.working_changes.u == 76201 &&
                        observation.working_changes.v == 76200 &&
                        memcmp(working, source,
                               Fixture::kFrameBytes) == 0;
                if (!canonical_ok) {
                    ok = false;
                }
            } else {
                const bool reversed_ok =
                        !observation.canonical_equal &&
                        observation.canonical_changes.y == 0 &&
                        observation.canonical_changes.u == 76800 &&
                        observation.canonical_changes.v == 76800 &&
                        fixture.CompareWorkingToSource(source_index)
                                .planar_vu.u == 0 &&
                        fixture.CompareWorkingToSource(source_index)
                                .planar_vu.v == 0;
                if (!reversed_ok) {
                    ok = false;
                }
            }

            const opcamera::ChromaMap &map = stats.map;
            bool map_ok = StatsInvariants(stats) &&
                    map.u == 76800 && map.v == 76800 &&
                    map.other == 0 &&
                    map.pure_u == 240 && map.pure_v == 240 &&
                    map.mixed == 0 &&
                    map.other_windows == 0 &&
                    map.transitions == 1 &&
                    map.run_count == 2;
            if (reverse) {
                map_ok = map_ok &&
                        map.exceptions == 0 &&
                        map.first_exception == 0 &&
                        map.last_exception == 0 &&
                        HasRun(map, 0, 0, 240, 320, 0, 0) &&
                        HasRun(map, 1, 240, 240, 0, 320, 0);
            } else {
                map_ok = map_ok &&
                        map.exceptions == 153600 &&
                        map.first_exception == 0 &&
                        map.last_exception == 153599 &&
                        HasRun(map, 0, 0, 240, 0, 320, 0) &&
                        HasRun(map, 1, 240, 240, 320, 0, 0);
            }
            if (!map_ok) {
                ok = false;
            }

            working[0] ^= 0x01u;
            const opcamera::InputObservation luma_observation =
                    fixture.ObserveInput(source_index);
            const opcamera::SplitDifference &luma_matched =
                    reverse
                            ? luma_observation.split.odd_even
                            : luma_observation.split.even_odd;
            if (!luma_observation.split.reference_valid ||
                luma_matched.Total() != 0 ||
                luma_observation.working_changes.y != 1 ||
                luma_observation.canonical_equal) {
                ok = false;
            }
        }
    }
    ExpectCase("RecoversSubmittedChromaSplits", ok);
}

void LocalizesDisplacedPlanarBoundary() {
    using Fixture = opcamera::SuperPhotoFixture;
    Fixture fixture;
    if (!PrepareHostFixture(fixture)) {
        ExpectCase("LocalizesDisplacedPlanarBoundary", false);
        return;
    }
    uint8_t *output = fixture.OutputBuffer().Data();
    const uint8_t *source =
            fixture.InputBuffer(0).Data();
    if (output == nullptr || source == nullptr) {
        ExpectCase("LocalizesDisplacedPlanarBoundary", false);
        return;
    }
    const size_t y_bytes = Fixture::kYBytes;
    const size_t chroma_bytes = Fixture::kChromaBytes;
    memcpy(output, source, Fixture::kFrameBytes);

    int base_code = -1;
    const std::string base_report =
            CaptureReport(fixture, 0, &base_code);
    const opcamera::ChromaStatistics base =
            fixture.AnalyzeOutputChroma();
    bool ok =
            base_code == 0 &&
            base.map.u == 76800 && base.map.v == 76800 &&
            base.map.other == 0 &&
            base.map.pure_u == 240 && base.map.pure_v == 240 &&
            base.map.mixed == 0 &&
            base.map.other_windows == 0 &&
            base.map.transitions == 1 &&
            base.map.exceptions == 0 &&
            base.map.run_count == 2 &&
            HasRun(base.map, 0, 0, 240, 320, 0, 0) &&
            HasRun(base.map, 1, 240, 240, 0, 320, 0) &&
            base_report.find(
                    "SUPERPHOTO MAP buffer=output "
                    "window_bytes=320 windows=480 "
                    "u=76800 v=76800 other=0 "
                    "pure_u=240 pure_v=240 mixed=0 "
                    "other_windows=0 transitions=1 "
                    "exceptions=0 first=-1 last=-1 "
                    "runs=2 emitted=2 truncated=0\n") !=
                    std::string::npos &&
            base_report.find(
                    "SUPERPHOTO RUN buffer=output index=0 "
                    "start=0 length=240 u=320 v=0 other=0\n") !=
                    std::string::npos &&
            base_report.find(
                    "SUPERPHOTO RUN buffer=output index=1 "
                    "start=240 length=240 u=0 v=320 other=0\n") !=
                    std::string::npos;

    memcpy(output + y_bytes + chroma_bytes,
           source + y_bytes, 640);
    const opcamera::ChromaStatistics stats =
            fixture.AnalyzeOutputChroma();
    const opcamera::LayoutComparison layout =
            fixture.CompareOutputToSource(0);
    int report_code = -1;
    const std::string report =
            CaptureReport(fixture, 0, &report_code);
    ok = ok &&
         StatsInvariants(stats) &&
         stats.uu == 38720 && stats.vv == 38080 &&
         stats.uv == 0 && stats.vu == 0 &&
         stats.other == 0 &&
         stats.even_u == 38720 && stats.even_v == 38080 &&
         stats.odd_u == 38720 && stats.odd_v == 38080 &&
         stats.map.u == 77440 && stats.map.v == 76160 &&
         stats.map.other == 0 &&
         stats.map.pure_u == 242 && stats.map.pure_v == 238 &&
         stats.map.mixed == 0 &&
         stats.map.other_windows == 0 &&
         stats.map.transitions == 1 &&
         stats.map.exceptions == 640 &&
         stats.map.first_exception == 76800 &&
         stats.map.last_exception == 77439 &&
         stats.map.run_count == 2 &&
         HasRun(stats.map, 0, 0, 242, 320, 0, 0) &&
         HasRun(stats.map, 1, 242, 238, 0, 320, 0) &&
         layout.reference_valid && layout.y == 0 &&
         layout.planar.u == 0 && layout.planar.v == 640 &&
         layout.planar.u_in_range == 76800 &&
         layout.planar.v_in_range == 76160 &&
         report_code == 0 &&
         report.find(
                 "SUPERPHOTO MAP buffer=output "
                 "window_bytes=320 windows=480 "
                 "u=77440 v=76160 other=0 "
                 "pure_u=242 pure_v=238 mixed=0 "
                 "other_windows=0 transitions=1 "
                 "exceptions=640 first=76800 last=77439 "
                 "runs=2 emitted=2 truncated=0\n") !=
                 std::string::npos &&
         report.find(
                 "SUPERPHOTO RUN buffer=output index=0 "
                 "start=0 length=242 u=320 v=0 other=0\n") !=
                 std::string::npos &&
         report.find(
                 "SUPERPHOTO RUN buffer=output index=1 "
                 "start=242 length=238 u=0 v=320 other=0\n") !=
                 std::string::npos;
    ExpectCase("LocalizesDisplacedPlanarBoundary", ok);
}

void DistinguishesDistributedChromaExceptions() {
    using Fixture = opcamera::SuperPhotoFixture;
    Fixture fixture;
    if (!PrepareHostFixture(fixture)) {
        ExpectCase("DistinguishesDistributedChromaExceptions",
                   false);
        return;
    }
    uint8_t *output = fixture.OutputBuffer().Data();
    const uint8_t *source =
            fixture.InputBuffer(0).Data();
    if (output == nullptr || source == nullptr) {
        ExpectCase("DistinguishesDistributedChromaExceptions",
                   false);
        return;
    }
    const size_t y_bytes = Fixture::kYBytes;
    const size_t window_bytes = Fixture::kMapWindowBytes;
    memcpy(output, source, Fixture::kFrameBytes);
    uint8_t *chroma = output + y_bytes;
    const uint8_t *source_u = source + y_bytes;
    memcpy(chroma + 241 * window_bytes, source_u,
           window_bytes);
    memcpy(chroma + 478 * window_bytes, source_u,
           window_bytes);

    const opcamera::ChromaStatistics stats =
            fixture.AnalyzeOutputChroma();
    const opcamera::LayoutComparison layout =
            fixture.CompareOutputToSource(0);
    bool ok =
            StatsInvariants(stats) &&
            stats.uu == 38720 && stats.vv == 38080 &&
            stats.uv == 0 && stats.vu == 0 &&
            stats.other == 0 &&
            stats.even_u == 38720 && stats.even_v == 38080 &&
            stats.odd_u == 38720 && stats.odd_v == 38080 &&
            stats.map.u == 77440 && stats.map.v == 76160 &&
            stats.map.other == 0 &&
            stats.map.pure_u == 242 && stats.map.pure_v == 238 &&
            stats.map.mixed == 0 &&
            stats.map.other_windows == 0 &&
            stats.map.transitions == 5 &&
            stats.map.exceptions == 640 &&
            stats.map.first_exception == 77120 &&
            stats.map.last_exception == 153279 &&
            stats.map.run_count == 6 &&
            HasRun(stats.map, 0, 0, 240, 320, 0, 0) &&
            HasRun(stats.map, 1, 240, 1, 0, 320, 0) &&
            HasRun(stats.map, 2, 241, 1, 320, 0, 0) &&
            HasRun(stats.map, 3, 242, 236, 0, 320, 0) &&
            HasRun(stats.map, 4, 478, 1, 320, 0, 0) &&
            HasRun(stats.map, 5, 479, 1, 0, 320, 0) &&
            layout.reference_valid && layout.y == 0 &&
            layout.planar.u == 0 && layout.planar.v == 640 &&
            layout.planar.u_in_range == 76800 &&
            layout.planar.v_in_range == 76160;

    for (size_t window = 0;
         window < Fixture::kMapWindows; ++window) {
        const int value = (window % 2 == 0)
                ? opcamera::kChromaURangeMin
                : opcamera::kChromaVRangeMin;
        memset(chroma + window * window_bytes,
               value, window_bytes);
    }
    const opcamera::ChromaStatistics alternating =
            fixture.AnalyzeOutputChroma();
    const bool alternating_ok =
            alternating.map.u == 76800 &&
            alternating.map.v == 76800 &&
            alternating.map.other == 0 &&
            alternating.map.pure_u == 240 &&
            alternating.map.pure_v == 240 &&
            alternating.map.mixed == 0 &&
            alternating.map.other_windows == 0 &&
            alternating.map.transitions == 479 &&
            alternating.map.exceptions == 76800 &&
            alternating.map.first_exception == 320 &&
            alternating.map.last_exception == 153279 &&
            alternating.map.run_count == 480 &&
            opcamera::ChromaMap::kMaxRuns == 16;
    bool prefix_ok = alternating_ok;
    for (size_t index = 0;
         index < opcamera::ChromaMap::kMaxRuns; ++index) {
        const size_t u = (index % 2 == 0) ? 320 : 0;
        const size_t v = (index % 2 == 0) ? 0 : 320;
        if (!HasRun(alternating.map, index, index,
                    1, u, v, 0)) {
            prefix_ok = false;
        }
    }
    ok = ok && prefix_ok;

    memcpy(output, source, Fixture::kFrameBytes);
    memset(chroma, opcamera::kChromaURangeMin, 100);
    memset(chroma + 100, opcamera::kChromaVRangeMin, 100);
    memset(chroma + 200, 0, 120);
    const opcamera::ChromaStatistics mixed_other =
            fixture.AnalyzeOutputChroma();
    ok = ok &&
         mixed_other.map.u == 76580 &&
         mixed_other.map.v == 76900 &&
         mixed_other.map.other == 120 &&
         mixed_other.map.pure_u == 239 &&
         mixed_other.map.pure_v == 240 &&
         mixed_other.map.mixed == 0 &&
         mixed_other.map.other_windows == 1 &&
         mixed_other.map.transitions == 4 &&
         mixed_other.map.exceptions == 220 &&
         mixed_other.map.first_exception == 100 &&
         mixed_other.map.last_exception == 319 &&
         mixed_other.map.run_count == 3 &&
         HasRun(mixed_other.map, 0, 0, 1, 100, 100, 120) &&
         HasRun(mixed_other.map, 1, 1, 239, 320, 0, 0) &&
         HasRun(mixed_other.map, 2, 240, 240, 0, 320, 0);

    memcpy(output, source, Fixture::kFrameBytes);
    memset(chroma, opcamera::kChromaURangeMin, 160);
    memset(chroma + 160,
           opcamera::kChromaVRangeMin, 160);
    const opcamera::ChromaStatistics mixed_only =
            fixture.AnalyzeOutputChroma();
    ok = ok &&
         mixed_only.map.u == 76640 &&
         mixed_only.map.v == 76960 &&
         mixed_only.map.other == 0 &&
         mixed_only.map.pure_u == 239 &&
         mixed_only.map.pure_v == 240 &&
         mixed_only.map.mixed == 1 &&
         mixed_only.map.other_windows == 0 &&
         mixed_only.map.transitions == 3 &&
         mixed_only.map.exceptions == 160 &&
         mixed_only.map.first_exception == 160 &&
         mixed_only.map.last_exception == 319 &&
         mixed_only.map.run_count == 3 &&
         HasRun(mixed_only.map, 0, 0, 1, 160, 160, 0) &&
         HasRun(mixed_only.map, 1, 1, 239, 320, 0, 0) &&
         HasRun(mixed_only.map, 2, 240, 240, 0, 320, 0);
    ExpectCase("DistinguishesDistributedChromaExceptions", ok);
}

void RejectsRangePreservingSplitPermutation() {
    using Fixture = opcamera::SuperPhotoFixture;
    Fixture fixture;
    if (!PrepareHostFixture(fixture)) {
        ExpectCase("RejectsRangePreservingSplitPermutation",
                   false);
        return;
    }
    const uint8_t *submitted =
            fixture.SubmittedInputBuffer(0).Data();
    uint8_t *working =
            fixture.WorkingInputBuffer(0).Data();
    if (submitted == nullptr || working == nullptr) {
        ExpectCase("RejectsRangePreservingSplitPermutation",
                   false);
        return;
    }
    SplitSubmittedChroma(working, submitted, true);
    uint8_t *chroma = working + Fixture::kYBytes;
    const uint8_t byte0 = chroma[0];
    const uint8_t byte2 = chroma[2];
    const bool selected_differ = byte0 != byte2;
    const opcamera::ChromaStatistics before =
            fixture.AnalyzeWorkingChroma(0);
    if (selected_differ) {
        chroma[0] = byte2;
        chroma[2] = byte0;
    }
    const opcamera::ChromaStatistics after =
            fixture.AnalyzeWorkingChroma(0);
    const opcamera::InputObservation observation =
            fixture.ObserveInput(0);
    const opcamera::SplitDifference &difference =
            observation.split.odd_even;
    const bool chroma_equal = difference.Total() == 0;
    const bool frame_equal =
            chroma_equal && observation.working_changes.y == 0;
    const bool ok =
            selected_differ &&
            SameChromaStatistics(before, after) &&
            observation.split.reference_valid &&
            difference.first == 2 &&
            difference.second == 0 &&
            difference.Total() == 2 &&
            observation.working_changes.y == 0 &&
            !chroma_equal && !frame_equal &&
            AllPaddingIntact(fixture);
    ExpectCase("RejectsRangePreservingSplitPermutation", ok);
}

void PacksAndVerifiesVUWorkingFrames() {
    using Fixture = opcamera::SuperPhotoFixture;
    Fixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    if (!prepared) {
        ExpectCase("PacksAndVerifiesVUWorkingFrames", false);
        return;
    }

    const uint32_t canonical_checksums[2] = {
            0x90f07075u, 0x145bc989u,
    };
    const uint32_t submission_checksums[2] = {
            0xafa7ba75u, 0xbfa4c289u,
    };
    bool ok = fixture.Input0Checksum() == canonical_checksums[0] &&
              fixture.Input1Checksum() == canonical_checksums[1] &&
              fixture.OutputChecksum() == 0x671945c5u &&
              fixture.BufferArgument() == 0;

    for (size_t frame = 0; frame < Fixture::kFrames; ++frame) {
        const uint8_t *source =
                fixture.InputBuffer(frame).Data();
        const uint8_t *working =
                fixture.WorkingInputBuffer(frame).Data();
        const uint8_t *submitted =
                fixture.SubmittedInputBuffer(frame).Data();
        if (source == nullptr || working == nullptr ||
            submitted == nullptr) {
            ok = false;
            continue;
        }
        std::vector<uint8_t> expected(Fixture::kFrameBytes);
        PackFrame(expected.data(), source,
                  opcamera::ChromaLayout::VU_INTERLEAVED);
        if (memcmp(working, expected.data(), Fixture::kFrameBytes) !=
                    0 ||
            memcmp(submitted, expected.data(),
                   Fixture::kFrameBytes) != 0 ||
            memcmp(working, source, Fixture::kYBytes) != 0 ||
            memcmp(submitted, source, Fixture::kYBytes) != 0 ||
            working == source || working == submitted ||
            submitted == source) {
            ok = false;
        }
        const opcamera::SubmissionObservation submission =
                fixture.ObserveSubmission(frame);
        const opcamera::InputObservation observation =
                fixture.ObserveInput(frame);
        if (!submission.Valid() ||
            submission.checksum != submission_checksums[frame] ||
            submission.y_diff != 0 || submission.even_v_diff != 0 ||
            submission.odd_u_diff != 0 ||
            observation.source_checksum != canonical_checksums[frame] ||
            observation.working_checksum !=
                    submission_checksums[frame] ||
            !observation.submitted_intact ||
            !observation.split.reference_valid ||
            observation.canonical_equal ||
            observation.canonical_changes.y != 0 ||
            observation.canonical_changes.u != 76201 ||
            observation.canonical_changes.v != 76200 ||
            observation.canonical_changes.Total() != 152401 ||
            observation.working_changes.Total() != 0 ||
            memcmp(submitted, expected.data(),
                   Fixture::kFrameBytes) != 0 ||
            !fixture.SubmittedInputBuffer(frame).PaddingIntact()) {
            ok = false;
        }
    }
    const bool verified = fixture.VerifyAndReportSubmission();
    ExpectCase("PacksAndVerifiesVUWorkingFrames",
               ok && verified && AllPaddingIntact(fixture));
}

void RecoversCanonicalFramesFromVUOddEven() {
    using Fixture = opcamera::SuperPhotoFixture;
    bool ok = true;
    for (size_t frame = 0; frame < Fixture::kFrames; ++frame) {
        Fixture fixture;
        if (!PrepareHostFixture(fixture)) {
            ok = false;
            continue;
        }
        const uint8_t *source =
                fixture.InputBuffer(frame).Data();
        const uint8_t *submitted =
                fixture.SubmittedInputBuffer(frame).Data();
        uint8_t *working =
                fixture.WorkingInputBuffer(frame).Data();
        if (source == nullptr || submitted == nullptr ||
            working == nullptr) {
            ok = false;
            continue;
        }
        SplitSubmittedChroma(working, submitted, true);
        const opcamera::InputObservation observation =
                fixture.ObserveInput(frame);
        const opcamera::ChromaStatistics stats =
                fixture.AnalyzeWorkingChroma(frame);
        const opcamera::ChromaMap &map = stats.map;
        const bool frame_ok =
                memcmp(working, source, Fixture::kFrameBytes) == 0 &&
                observation.submitted_intact &&
                observation.canonical_equal &&
                observation.canonical_changes.Total() == 0 &&
                observation.working_changes.y == 0 &&
                observation.working_changes.u == 76201 &&
                observation.working_changes.v == 76200 &&
                observation.split.reference_valid &&
                observation.split.odd_even.Total() == 0 &&
                observation.split.even_odd.first ==
                        Fixture::kChromaBytes &&
                observation.split.even_odd.second ==
                        Fixture::kChromaBytes &&
                StatsInvariants(stats) &&
                map.u == 76800 && map.v == 76800 &&
                map.other == 0 && map.pure_u == 240 &&
                map.pure_v == 240 && map.mixed == 0 &&
                map.other_windows == 0 && map.transitions == 1 &&
                map.exceptions == 0 && map.run_count == 2 &&
                HasRun(map, 0, 0, 240, 320, 0, 0) &&
                HasRun(map, 1, 240, 240, 0, 320, 0);
        if (!frame_ok) {
            ok = false;
        }
    }
    ExpectCase("RecoversCanonicalFramesFromVUOddEven", ok);
}

void RejectsPlanarBaselineAndUVSubmission() {
    using Fixture = opcamera::SuperPhotoFixture;
    bool ok = true;
    {
        Fixture fixture;
        if (!PrepareHostFixture(fixture)) {
            ok = false;
        } else {
            const uint8_t *source =
                    fixture.InputBuffer(0).Data();
            uint8_t *working =
                    fixture.WorkingInputBuffer(0).Data();
            std::vector<uint8_t> planar(
                    source, source + Fixture::kFrameBytes);
            std::vector<uint8_t> result(Fixture::kFrameBytes);
            SplitSubmittedChroma(result.data(), planar.data(),
                                 true);
            memcpy(working, result.data(), Fixture::kFrameBytes);
            const opcamera::InputObservation observation =
                    fixture.ObserveInput(0);
            const opcamera::SubmissionObservation submission =
                    fixture.ObserveSubmission(0);
            ok = ok &&
                 memcmp(result.data(), source,
                        Fixture::kFrameBytes) != 0 &&
                 !observation.canonical_equal &&
                 observation.canonical_changes.Total() > 0 &&
                 !submission.Valid() &&
                 !submission.snapshot_equal &&
                 !fixture.VerifyAndReportSubmission();
        }
    }
    {
        Fixture fixture;
        if (!PrepareHostFixture(fixture)) {
            ok = false;
        } else {
            const uint8_t *source =
                    fixture.InputBuffer(0).Data();
            uint8_t *working =
                    fixture.WorkingInputBuffer(0).Data();
            std::vector<uint8_t> uv(Fixture::kFrameBytes);
            std::vector<uint8_t> result(Fixture::kFrameBytes);
            PackFrame(uv.data(), source,
                      opcamera::ChromaLayout::UV_INTERLEAVED);
            SplitSubmittedChroma(result.data(), uv.data(), true);
            memcpy(working, result.data(), Fixture::kFrameBytes);
            const opcamera::InputObservation observation =
                    fixture.ObserveInput(0);
            const opcamera::LayoutComparison comparison =
                    fixture.CompareWorkingToSource(0);
            const opcamera::ChromaDifference &vu =
                    ChromaForLayout(
                            comparison,
                            opcamera::ChromaLayout::PLANAR_VU);
            const opcamera::SubmissionObservation submission =
                    fixture.ObserveSubmission(0);
            ok = ok &&
                 !observation.canonical_equal &&
                 observation.canonical_changes.y == 0 &&
                 observation.canonical_changes.u == 76800 &&
                 observation.canonical_changes.v == 76800 &&
                 comparison.reference_valid &&
                 FrameEqual(comparison, vu) &&
                 !FrameEqual(comparison, comparison.planar) &&
                 !submission.Valid() &&
                 !submission.snapshot_equal &&
                 !fixture.VerifyAndReportSubmission();
        }
    }
    ExpectCase("RejectsPlanarBaselineAndUVSubmission", ok);
}

void RejectsCorruptOrUnchangedRecovery() {
    using Fixture = opcamera::SuperPhotoFixture;
    bool ok = true;
    {
        Fixture fixture;
        if (!PrepareHostFixture(fixture)) {
            ok = false;
        } else {
            SplitSubmittedChroma(
                    fixture.WorkingInputBuffer(0).Data(),
                    fixture.SubmittedInputBuffer(0).Data(), true);
            fixture.WorkingInputBuffer(0).Data()[Fixture::kYBytes] ^=
                    0x01u;
            const opcamera::InputObservation observation =
                    fixture.ObserveInput(0);
            const opcamera::SplitDifference &diff =
                    observation.split.odd_even;
            ok = ok && !observation.canonical_equal &&
                 observation.canonical_changes.y == 0 &&
                 observation.canonical_changes.u == 1 &&
                 observation.canonical_changes.v == 0 &&
                 diff.first == 1 && diff.second == 0;
        }
    }
    {
        Fixture fixture;
        if (!PrepareHostFixture(fixture)) {
            ok = false;
        } else {
            SplitSubmittedChroma(
                    fixture.WorkingInputBuffer(0).Data(),
                    fixture.SubmittedInputBuffer(0).Data(), true);
            fixture.WorkingInputBuffer(0).Data()[0] ^= 0x01u;
            const opcamera::InputObservation observation =
                    fixture.ObserveInput(0);
            const opcamera::SplitDifference &diff =
                    observation.split.odd_even;
            ok = ok && !observation.canonical_equal &&
                 observation.canonical_changes.y == 1 &&
                 observation.canonical_changes.u == 0 &&
                 observation.canonical_changes.v == 0 &&
                 diff.Total() == 0;
        }
    }
    {
        Fixture fixture;
        if (!PrepareHostFixture(fixture)) {
            ok = false;
        } else {
            const opcamera::InputObservation observation =
                    fixture.ObserveInput(0);
            const opcamera::SplitDifference &diff =
                    observation.split.odd_even;
            ok = ok && observation.submitted_intact &&
                 !observation.canonical_equal &&
                 observation.working_changes.Total() == 0 &&
                 observation.canonical_changes.Total() == 152401 &&
                 diff.Total() > 0;
        }
    }
    ExpectCase("RejectsCorruptOrUnchangedRecovery", ok);
}

void RejectsWrongFrameRecovery() {
    using Fixture = opcamera::SuperPhotoFixture;
    Fixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    if (!prepared) {
        ExpectCase("RejectsWrongFrameRecovery", false);
        return;
    }
    uint8_t *working0 = fixture.WorkingInputBuffer(0).Data();
    uint8_t *working1 = fixture.WorkingInputBuffer(1).Data();
    const uint8_t *source0 = fixture.InputBuffer(0).Data();
    const uint8_t *source1 = fixture.InputBuffer(1).Data();
    uint8_t *output = fixture.OutputBuffer().Data();
    if (working0 == nullptr || working1 == nullptr ||
        source0 == nullptr || source1 == nullptr ||
        output == nullptr) {
        ExpectCase("RejectsWrongFrameRecovery", false);
        return;
    }
    memcpy(working0, source1, Fixture::kFrameBytes);
    memcpy(working1, source0, Fixture::kFrameBytes);
    output[0] ^= 0x01u;
    const opcamera::InputObservation obs0 =
            fixture.ObserveInput(0);
    const opcamera::InputObservation obs1 =
            fixture.ObserveInput(1);
    int report_code = -1;
    const std::string report =
            CaptureReport(fixture, 0, &report_code);
    const bool ok =
            report_code == 0 &&
            !obs0.canonical_equal && !obs1.canonical_equal &&
            obs0.canonical_changes.Total() > 0 &&
            obs1.canonical_changes.Total() > 0 &&
            CountOccurrences(report,
                    "frame_equal=0 other_frame_equal=1\n") == 2 &&
            CountOccurrences(report,
                    "SUPERPHOTO RECOVERY frame=0 source=0 ") == 1 &&
            CountOccurrences(report,
                    "SUPERPHOTO RECOVERY frame=1 source=1 ") == 1;
    ExpectCase("RejectsWrongFrameRecovery", ok);
}

void RejectsInvalidSubmissionAndReferenceIntegrity() {
    using Fixture = opcamera::SuperPhotoFixture;
    bool ok = true;
    {
        Fixture fixture;
        if (!PrepareHostFixture(fixture)) {
            ok = false;
        } else {
            fixture.WorkingInputBuffer(0).Data()[Fixture::kYBytes] ^=
                    0x01u;
            const opcamera::SubmissionObservation observation =
                    fixture.ObserveSubmission(0);
            ok = ok && !observation.Valid() &&
                 !observation.snapshot_equal &&
                 !fixture.VerifyAndReportSubmission();
        }
    }
    {
        Fixture fixture;
        const bool prepared = PrepareHostFixture(fixture);
        if (!prepared) {
            ok = false;
        } else {
            FakeCall call;
            call.output_write_bytes = 8;
            const int status = RunFake(fixture, call);
            fixture.SubmittedInputBuffer(0).Data()[Fixture::kYBytes] ^=
                    0x01u;
            const opcamera::InputObservation observation =
                    fixture.ObserveInput(0);
            const int code = fixture.Report(status);
            ok = ok && !observation.submitted_intact && code == 12;
        }
    }
    {
        Fixture fixture;
        const bool prepared = PrepareHostFixture(fixture);
        if (!prepared) {
            ok = false;
        } else {
            FakeCall call;
            call.output_write_bytes = 8;
            const int status = RunFake(fixture, call);
            fixture.InputBuffer(0).Data()[0] ^= 0x01u;
            const int code = fixture.Report(status);
            ok = ok && code == 12;
        }
    }
    {
        Fixture fixture;
        const bool prepared = PrepareHostFixture(fixture);
        if (!prepared) {
            ok = false;
        } else {
            FakeCall call;
            call.output_write_bytes = 8;
            const int status = RunFake(fixture, call);
            fixture.InputRecord(0).Data()[0x4] ^= 0x01u;
            const int code = fixture.Report(status);
            ok = ok && code == 12;
        }
    }
    {
        Fixture fixture;
        const bool prepared = PrepareHostFixture(fixture);
        const long page_value = sysconf(_SC_PAGESIZE);
        if (!prepared || page_value <= 0) {
            ok = false;
        } else {
            FakeCall call;
            call.output_write_bytes = 8;
            const int status = RunFake(fixture, call);
            const size_t page = static_cast<size_t>(page_value);
            const size_t rounded =
                    ((Fixture::kFrameBytes + page - 1) / page) *
                    page;
            const size_t slack = rounded - Fixture::kFrameBytes;
            if (slack > 0) {
                fixture.WorkingInputBuffer(0).Data()[-1] ^= 0x01u;
            }
            const int code = fixture.Report(status);
            ok = ok && slack > 0 && code == 12;
        }
    }
    ExpectCase("RejectsInvalidSubmissionAndReferenceIntegrity", ok);
}

void SeparatesWorkingRecoveryFromOutput() {
    using Fixture = opcamera::SuperPhotoFixture;
    Fixture fixture;
    const bool prepared = PrepareHostFixture(fixture);
    if (!prepared) {
        ExpectCase("SeparatesWorkingRecoveryFromOutput", false);
        return;
    }
    for (size_t frame = 0; frame < Fixture::kFrames; ++frame) {
        SplitSubmittedChroma(
                fixture.WorkingInputBuffer(frame).Data(),
                fixture.SubmittedInputBuffer(frame).Data(), true);
    }
    auto working_recovered = [&fixture]() {
        const opcamera::InputObservation obs0 =
                fixture.ObserveInput(0);
        const opcamera::InputObservation obs1 =
                fixture.ObserveInput(1);
        return obs0.canonical_equal && obs1.canonical_equal &&
               obs0.split.odd_even.Total() == 0 &&
               obs1.split.odd_even.Total() == 0;
    };
    uint8_t *output = fixture.OutputBuffer().Data();
    const uint8_t *source0 = fixture.InputBuffer(0).Data();
    const uint8_t *source1 = fixture.InputBuffer(1).Data();
    if (output == nullptr || source0 == nullptr ||
        source1 == nullptr) {
        ExpectCase("SeparatesWorkingRecoveryFromOutput", false);
        return;
    }
    bool ok = true;
    memcpy(output, source0, Fixture::kFrameBytes);
    const opcamera::LayoutComparison out0 =
            fixture.CompareOutputToSource(0);
    ok = ok && working_recovered() && out0.reference_valid &&
         out0.y == 0 && out0.planar.u == 0 && out0.planar.v == 0;
    memcpy(output, source1, Fixture::kFrameBytes);
    const opcamera::LayoutComparison out1 =
            fixture.CompareOutputToSource(1);
    ok = ok && working_recovered() && out1.reference_valid &&
         out1.y == 0 && out1.planar.u == 0 && out1.planar.v == 0;
    memcpy(output, source0, Fixture::kFrameBytes);
    memcpy(output + Fixture::kYBytes + Fixture::kChromaBytes,
           source0 + Fixture::kYBytes, 640);
    const opcamera::ChromaStatistics displaced =
            fixture.AnalyzeOutputChroma();
    const opcamera::LayoutComparison out_displaced =
            fixture.CompareOutputToSource(0);
    ok = ok && working_recovered() &&
         displaced.map.exceptions == 640 &&
         displaced.map.first_exception == 76800 &&
         displaced.map.last_exception == 77439 &&
         out_displaced.planar.v == 640 &&
         out_displaced.planar.u == 0;
    memset(output, 0x3c, Fixture::kFrameBytes);
    const opcamera::LayoutComparison out_unknown0 =
            fixture.CompareOutputToSource(0);
    const opcamera::LayoutComparison out_unknown1 =
            fixture.CompareOutputToSource(1);
    ok = ok && working_recovered() &&
         out_unknown0.reference_valid && out_unknown1.reference_valid &&
         out_unknown0.y > 0 && out_unknown1.y > 0;
    ExpectCase("SeparatesWorkingRecoveryFromOutput", ok);
}

void PreservesSubmissionAcrossWorkingMutation() {
    using Fixture = opcamera::SuperPhotoFixture;
    bool ok = true;
    for (size_t frame = 0; frame < Fixture::kFrames; ++frame) {
        Fixture fixture;
        if (!PrepareHostFixture(fixture)) {
            ok = false;
            continue;
        }
        const uint8_t *submitted =
                fixture.SubmittedInputBuffer(frame).Data();
        const uint8_t *source =
                fixture.InputBuffer(frame).Data();
        uint8_t *working =
                fixture.WorkingInputBuffer(frame).Data();
        if (submitted == nullptr || source == nullptr ||
            working == nullptr) {
            ok = false;
            continue;
        }
        const std::vector<uint8_t> submitted_before(
                submitted, submitted + Fixture::kFrameBytes);
        const std::vector<uint8_t> source_before(
                source, source + Fixture::kFrameBytes);
        SplitSubmittedChroma(working, submitted, true);
        const opcamera::InputObservation first =
                fixture.ObserveInput(frame);
        const opcamera::InputObservation second =
                fixture.ObserveInput(frame);
        const bool repeated_ok =
                first.canonical_equal && second.canonical_equal &&
                first.canonical_changes.Total() ==
                        second.canonical_changes.Total() &&
                first.working_changes.Total() ==
                        second.working_changes.Total() &&
                first.split.odd_even.Total() ==
                        second.split.odd_even.Total() &&
                first.submitted_intact && second.submitted_intact;
        working[Fixture::kYBytes + 10] ^= 0x01u;
        const opcamera::InputObservation after =
                fixture.ObserveInput(frame);
        const opcamera::InputObservation after_again =
                fixture.ObserveInput(frame);
        const bool ok_frame =
                repeated_ok &&
                !after.canonical_equal &&
                after.canonical_changes.y == 0 &&
                after.canonical_changes.u == 1 &&
                after.canonical_changes.v == 0 &&
                after.split.odd_even.first == 1 &&
                after.split.odd_even.second == 0 &&
                after.canonical_changes.Total() ==
                        after_again.canonical_changes.Total() &&
                after.split.odd_even.Total() ==
                        after_again.split.odd_even.Total() &&
                memcmp(submitted, submitted_before.data(),
                       Fixture::kFrameBytes) == 0 &&
                memcmp(source, source_before.data(),
                       Fixture::kFrameBytes) == 0 &&
                AllPaddingIntact(fixture);
        if (!ok_frame) {
            ok = false;
        }
    }
    ExpectCase("PreservesSubmissionAcrossWorkingMutation", ok);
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
            RecoversSubmittedChromaSplits,
            LocalizesDisplacedPlanarBoundary,
            DistinguishesDistributedChromaExceptions,
            RejectsRangePreservingSplitPermutation,
            PacksAndVerifiesVUWorkingFrames,
            RecoversCanonicalFramesFromVUOddEven,
            RejectsPlanarBaselineAndUVSubmission,
            RejectsCorruptOrUnchangedRecovery,
            RejectsWrongFrameRecovery,
            RejectsInvalidSubmissionAndReferenceIntegrity,
            SeparatesWorkingRecoveryFromOutput,
            PreservesSubmissionAcrossWorkingMutation,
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
