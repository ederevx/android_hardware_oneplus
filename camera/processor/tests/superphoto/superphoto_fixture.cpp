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

namespace opcamera {

namespace {

uint32_t Checksum(const uint8_t *data, size_t size) {
    uint32_t hash = 2166136261u;
    for (size_t index = 0; index < size; ++index) {
        hash ^= data[index];
        hash *= 16777619u;
    }
    return hash;
}

size_t CountChanged(const uint8_t *data, size_t begin, size_t end) {
    size_t count = 0;
    for (size_t index = begin; index < end; ++index) {
        if (data[index] != kOutputFill) {
            ++count;
        }
    }
    return count;
}

size_t CountDifferences(const uint8_t *data,
                        const uint8_t *reference,
                        size_t begin, size_t end) {
    size_t count = 0;
    for (size_t index = begin; index < end; ++index) {
        count += data[index] != reference[index];
    }
    return count;
}

uint8_t LumaValue(size_t x, size_t y, size_t frame) {
    return static_cast<uint8_t>(
            16 + ((x + y + frame * 3) % 220));
}

bool IsChromaU(uint8_t value) {
    return value >= kChromaURangeMin &&
           value <= kChromaURangeMax;
}

bool IsChromaV(uint8_t value) {
    return value >= kChromaVRangeMin &&
           value <= kChromaVRangeMax;
}

enum class ChromaChannel : uint8_t {
    U,
    V,
    OTHER,
};

void ObserveChromaByte(ChromaMap &map,
                       ChromaWindow &window,
                       ChromaChannel &previous_channel,
                       size_t offset,
                       bool is_u,
                       bool is_v) {
    const ChromaChannel channel = is_u ? ChromaChannel::U :
            (is_v ? ChromaChannel::V : ChromaChannel::OTHER);
    window.u += is_u ? 1 : 0;
    window.v += is_v ? 1 : 0;
    window.other += (!is_u && !is_v) ? 1 : 0;

    if (offset != 0 && channel != previous_channel) {
        ++map.transitions;
    }
    previous_channel = channel;

    const bool expected =
            offset < SuperPhotoFixture::kChromaBytes ? is_u : is_v;
    if (!expected) {
        if (map.exceptions == 0) {
            map.first_exception = offset;
        }
        map.last_exception = offset;
        ++map.exceptions;
    }
}

// Spatial chroma stimulus: 320 columns cover five complete 64-value
// cycles per row, with odd column coefficients. The pattern is periodic
// and non-injective; coordinate shifts can preserve values, so layout
// comparisons remain bounded tightly packed VGA evidence.
uint8_t ChromaU(size_t col, size_t row, size_t frame) {
    return static_cast<uint8_t>(
            kChromaURangeMin +
            ((col + 3 * row + 7 * frame) % 64));
}

uint8_t ChromaV(size_t col, size_t row, size_t frame) {
    return static_cast<uint8_t>(
            kChromaVRangeMin +
            ((5 * col + row + 11 * frame) % 64));
}

const char *LayoutName(ChromaLayout layout) {
    switch (layout) {
        case ChromaLayout::PLANAR:
            return "PLANAR";
        case ChromaLayout::PLANAR_VU:
            return "PLANAR_VU";
        case ChromaLayout::UV_INTERLEAVED:
            return "UV_INTERLEAVED";
        case ChromaLayout::VU_INTERLEAVED:
            return "VU_INTERLEAVED";
    }
    return "UNKNOWN";
}

ChromaDifference DifferenceForLayout(
        const LayoutComparison &comparison,
        ChromaLayout layout) {
    switch (layout) {
        case ChromaLayout::PLANAR:
            return comparison.planar;
        case ChromaLayout::PLANAR_VU:
            return comparison.planar_vu;
        case ChromaLayout::UV_INTERLEAVED:
            return comparison.uv;
        case ChromaLayout::VU_INTERLEAVED:
            return comparison.vu;
    }
    return ChromaDifference{};
}

void PrintChromaStatistics(const char *buffer,
                           const ChromaStatistics &stats) {
    printf("SUPERPHOTO CHROMA buffer=%s distinct=%zu "
           "min=%u max=%u fill=%zu even_u=%zu even_v=%zu "
           "odd_u=%zu odd_v=%zu\n",
           buffer, stats.distinct,
           static_cast<unsigned>(stats.minimum),
           static_cast<unsigned>(stats.maximum),
           stats.fill, stats.even_u, stats.even_v,
           stats.odd_u, stats.odd_v);
    printf("SUPERPHOTO PAIRS buffer=%s uu=%zu vv=%zu "
           "uv=%zu vu=%zu other=%zu\n",
           buffer, stats.uu, stats.vv,
           stats.uv, stats.vu, stats.other);
    const ChromaMap &map = stats.map;
    const size_t emitted = map.run_count < ChromaMap::kMaxRuns
            ? map.run_count : ChromaMap::kMaxRuns;
    const bool has_exceptions = map.exceptions != 0;
    printf("SUPERPHOTO MAP buffer=%s window_bytes=%zu "
           "windows=%zu u=%zu v=%zu other=%zu "
           "pure_u=%zu pure_v=%zu mixed=%zu other_windows=%zu "
           "transitions=%zu exceptions=%zu first=%lld last=%lld "
           "runs=%zu emitted=%zu truncated=%d\n",
           buffer, SuperPhotoFixture::kMapWindowBytes,
           SuperPhotoFixture::kMapWindows,
           map.u, map.v, map.other,
           map.pure_u, map.pure_v, map.mixed,
           map.other_windows, map.transitions,
           map.exceptions,
           has_exceptions
                   ? static_cast<long long>(map.first_exception)
                   : -1LL,
           has_exceptions
                   ? static_cast<long long>(map.last_exception)
                   : -1LL,
           map.run_count, emitted,
           map.run_count > ChromaMap::kMaxRuns ? 1 : 0);
    for (size_t index = 0; index < emitted; ++index) {
        const ChromaRun &run = map.runs[index];
        printf("SUPERPHOTO RUN buffer=%s index=%zu start=%zu "
               "length=%zu u=%zu v=%zu other=%zu\n",
               buffer, index, run.start, run.length,
               run.population.u, run.population.v,
               run.population.other);
    }
}

void PrintWorkingSplit(size_t frame,
                       const InputObservation &observation) {
    if (!observation.split.reference_valid) {
        printf("SUPERPHOTO SPLIT buffer=working%zu source=%zu "
               "reference=SUBMITTED reference_valid=0\n",
               frame, frame);
        return;
    }

    const char *orders[] = {"EVEN_ODD", "ODD_EVEN"};
    const SplitDifference *differences[] = {
        &observation.split.even_odd,
        &observation.split.odd_even,
    };
    for (size_t index = 0; index < 2; ++index) {
        const SplitDifference &difference = *differences[index];
        const size_t chroma_diff = difference.Total();
        const bool chroma_equal = chroma_diff == 0;
        const bool frame_equal =
                chroma_equal && observation.working_changes.y == 0;
        printf("SUPERPHOTO SPLIT buffer=working%zu source=%zu "
               "reference=SUBMITTED order=%s reference_valid=1 "
               "y_diff=%zu first_diff=%zu second_diff=%zu "
               "chroma_diff=%zu chroma_equal=%d frame_equal=%d\n",
               frame, frame, orders[index],
               observation.working_changes.y,
               difference.first, difference.second,
               chroma_diff, chroma_equal ? 1 : 0,
               frame_equal ? 1 : 0);
    }
}

void PrintLayoutComparisons(const char *buffer,
                            size_t source,
                            const LayoutComparison &comparison) {
    if (!comparison.reference_valid) {
        printf("SUPERPHOTO LAYOUT buffer=%s source=%zu "
               "reference_valid=0\n",
               buffer, source);
        return;
    }

    const ChromaLayout layouts[] = {
        ChromaLayout::PLANAR,
        ChromaLayout::PLANAR_VU,
        ChromaLayout::UV_INTERLEAVED,
        ChromaLayout::VU_INTERLEAVED,
    };
    for (ChromaLayout layout : layouts) {
        const ChromaDifference difference =
                DifferenceForLayout(comparison, layout);
        const bool y_equal =
                comparison.reference_valid && comparison.y == 0;
        const bool chroma_equal =
                comparison.reference_valid &&
                difference.u == 0 && difference.v == 0;
        const bool frame_equal = y_equal && chroma_equal;
        const size_t chroma_diff =
                difference.u + difference.v;
        const size_t frame_diff =
                comparison.y + chroma_diff;
        printf("SUPERPHOTO LAYOUT buffer=%s source=%zu "
               "layout=%s reference_valid=1 "
               "y_diff=%zu u_diff=%zu v_diff=%zu "
               "chroma_diff=%zu frame_diff=%zu "
               "y_equal=%d chroma_equal=%d frame_equal=%d "
               "u_in_range=%zu v_in_range=%zu\n",
               buffer, source, LayoutName(layout),
               comparison.y, difference.u, difference.v,
               chroma_diff, frame_diff,
               y_equal ? 1 : 0, chroma_equal ? 1 : 0,
               frame_equal ? 1 : 0,
               difference.u_in_range,
               difference.v_in_range);
    }
}

size_t PageSize() {
    const long page = sysconf(_SC_PAGESIZE);
    return page > 0 ? static_cast<size_t>(page) : 0;
}

}  // namespace

bool WriteWord(uint8_t *base, size_t size,
               size_t offset, uint32_t value) {
    if (base == nullptr || offset > size ||
        sizeof(value) > size - offset) {
        return false;
    }

    memcpy(base + offset, &value, sizeof(value));
    return true;
}

bool WritePointer(uint8_t *base, size_t size,
                  size_t offset, const void *pointer) {
    if (pointer == nullptr) {
        return false;
    }

    const uintptr_t address =
            reinterpret_cast<uintptr_t>(pointer);
#if UINTPTR_MAX > UINT32_MAX
    if (address > UINT32_MAX) {
        return false;
    }
#endif

    return WriteWord(base, size, offset,
                     static_cast<uint32_t>(address));
}

void ChromaMap::AddWindow(size_t index,
                          const ChromaWindow &window,
                          bool new_run) {
    u += window.u;
    v += window.v;
    other += window.other;

    if (window.other != 0) {
        ++other_windows;
    } else if (window.v == 0) {
        ++pure_u;
    } else if (window.u == 0) {
        ++pure_v;
    } else {
        ++mixed;
    }

    if (new_run) {
        ++run_count;
        if (run_count <= kMaxRuns) {
            ChromaRun &run = runs[run_count - 1];
            run.start = index;
            run.length = 1;
            run.population = window;
        }
    } else if (run_count != 0 && run_count <= kMaxRuns) {
        ++runs[run_count - 1].length;
    }
}

GuardedBuffer::~GuardedBuffer() {
    if (mapping_ != nullptr) {
        munmap(mapping_, mapping_bytes_);
    }
}

bool GuardedBuffer::Allocate(size_t bytes) {
    if (mapping_ != nullptr) {
        munmap(mapping_, mapping_bytes_);
        mapping_ = nullptr;
        mapping_bytes_ = 0;
        data_ = nullptr;
        size_ = 0;
    }

    const size_t page = PageSize();
    if (page == 0 || bytes == 0) {
        return false;
    }
    if (bytes > SIZE_MAX - (page - 1)) {
        return false;
    }
    const size_t rounded = ((bytes + page - 1) / page) * page;
    if (rounded > SIZE_MAX - 2 * page) {
        return false;
    }
    const size_t mapping_bytes = rounded + 2 * page;

    void *mapping = mmap(nullptr, mapping_bytes, PROT_NONE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) {
        return false;
    }

    uint8_t *writable =
            static_cast<uint8_t *>(mapping) + page;
    if (mprotect(writable, rounded,
                 PROT_READ | PROT_WRITE) != 0) {
        munmap(mapping, mapping_bytes);
        return false;
    }

    const size_t slack = rounded - bytes;
    if (slack > 0) {
        memset(writable, kSlackCanary, slack);
    }

    mapping_ = mapping;
    mapping_bytes_ = mapping_bytes;
    data_ = writable + slack;
    size_ = bytes;
    return true;
}

uint8_t *GuardedBuffer::Data() const {
    return data_;
}

size_t GuardedBuffer::Size() const {
    return size_;
}

bool GuardedBuffer::PaddingIntact() const {
    if (mapping_ == nullptr || data_ == nullptr) {
        return false;
    }
    const size_t page = PageSize();
    if (page == 0 || size_ == 0) {
        return false;
    }
    const size_t rounded =
            ((size_ + page - 1) / page) * page;
    const size_t slack = rounded - size_;
    const uint8_t *padding = data_ - slack;
    for (size_t index = 0; index < slack; ++index) {
        if (padding[index] != kSlackCanary) {
            return false;
        }
    }
    return true;
}

void SuperPhotoFixture::GenerateFrame(uint8_t *frame,
                                      size_t index) const {
    for (size_t y = 0; y < kHeight; ++y) {
        for (size_t x = 0; x < kWidth; ++x) {
            frame[y * kWidth + x] = LumaValue(x, y, index);
        }
    }

    const size_t chroma_width = kWidth / 2;
    const size_t chroma_height = kHeight / 2;
    uint8_t *u = frame + kYBytes;
    uint8_t *v = u + kChromaBytes;
    for (size_t row = 0; row < chroma_height; ++row) {
        for (size_t col = 0; col < chroma_width; ++col) {
            const size_t i = row * chroma_width + col;
            u[i] = ChromaU(col, row, index);
            v[i] = ChromaV(col, row, index);
        }
    }
}

void SuperPhotoFixture::PackWorkingVU(
        uint8_t *working, const uint8_t *source) {
    memcpy(working, source, kYBytes);

    const uint8_t *u = source + kYBytes;
    const uint8_t *v = u + kChromaBytes;
    uint8_t *chroma = working + kYBytes;

    for (size_t i = 0; i < kChromaBytes; ++i) {
        chroma[2 * i] = v[i];
        chroma[2 * i + 1] = u[i];
    }
}

bool SuperPhotoFixture::PrepareBuffers() {
    prepared_ = false;
    abi_ready_ = false;
    memset(record_snapshots_, 0, sizeof(record_snapshots_));
    memset(working_checksums_, 0, sizeof(working_checksums_));
    if (!input0_.Allocate(kFrameBytes) ||
        !input1_.Allocate(kFrameBytes) ||
        !working_inputs_[0].Allocate(kFrameBytes) ||
        !working_inputs_[1].Allocate(kFrameBytes) ||
        !submitted_inputs_[0].Allocate(kFrameBytes) ||
        !submitted_inputs_[1].Allocate(kFrameBytes) ||
        !output_.Allocate(kOutputBytes) ||
        !context_.Allocate(kContextBytes) ||
        !descriptor_.Allocate(kDescriptorBytes) ||
        !argument_.Allocate(kArgumentBytes) ||
        !input_records_[0].Allocate(kFrameRecordBytes) ||
        !input_records_[1].Allocate(kFrameRecordBytes)) {
        return false;
    }

    GenerateFrame(input0_.Data(), 0);
    GenerateFrame(input1_.Data(), 1);
    for (size_t i = 0; i < kFrames; ++i) {
        const uint8_t *source = InputBuffer(i).Data();
        uint8_t *working = working_inputs_[i].Data();
        uint8_t *submitted = submitted_inputs_[i].Data();

        if (source == nullptr || working == nullptr ||
            submitted == nullptr) {
            return false;
        }
        PackWorkingVU(working, source);

        if (memcmp(working, source, kYBytes) != 0) {
            return false;
        }
        const uint8_t *source_u = source + kYBytes;
        const uint8_t *source_v = source_u + kChromaBytes;
        const uint8_t *working_chroma = working + kYBytes;
        for (size_t j = 0; j < kChromaBytes; ++j) {
            if (working_chroma[2 * j] != source_v[j] ||
                working_chroma[2 * j + 1] != source_u[j]) {
                return false;
            }
        }

        memcpy(submitted, working, kFrameBytes);
        if (memcmp(submitted, working, kFrameBytes) != 0) {
            return false;
        }
        working_checksums_[i] = Checksum(submitted, kFrameBytes);
    }
    memset(output_.Data(), kOutputFill, kOutputBytes);
    memset(context_.Data(), 0, kContextBytes);
    memset(descriptor_.Data(), 0, kDescriptorBytes);
    memset(argument_.Data(), 0, kArgumentBytes);

    input0_checksum_ = Checksum(input0_.Data(), kFrameBytes);
    input1_checksum_ = Checksum(input1_.Data(), kFrameBytes);
    prepared_ = true;
    return true;
}

bool SuperPhotoFixture::WriteFrameRecord(GuardedBuffer &record,
                                         const void *pixels) {
    if (record.Data() == nullptr ||
        record.Size() < kFrameRecordBytes) {
        return false;
    }

    uint8_t *data = record.Data();
    memset(data, 0, kFrameRecordBytes);
    return WritePointer(data, kFrameRecordBytes,
                        kFrameDataOffset, pixels) &&
           WriteWord(data, kFrameRecordBytes,
                     kGeometry0Offset,
                     static_cast<uint32_t>(kWidth)) &&
           WriteWord(data, kFrameRecordBytes,
                     kGeometry1Offset,
                     static_cast<uint32_t>(kHeight));
}

bool SuperPhotoFixture::BuildAbi(const void *working0,
                                 const void *working1,
                                 const void *output,
                                 const void *record0,
                                 const void *record1) {
    abi_ready_ = false;
    if (!prepared_) {
        return false;
    }
    if (context_.Size() < kContextBytes ||
        descriptor_.Size() < kDescriptorBytes ||
        argument_.Size() < kArgumentBytes) {
        return false;
    }
    if (record0 == nullptr || record1 == nullptr ||
        record0 == record1) {
        return false;
    }

    uint8_t *context = context_.Data();
    uint8_t *argument = argument_.Data();
    memset(context, 0, kContextBytes);
    memset(argument, 0, kArgumentBytes);

    if (!WriteFrameRecord(input_records_[0], working0) ||
        !WriteFrameRecord(input_records_[1], working1) ||
        !WriteFrameRecord(descriptor_, output) ||
        !WriteWord(context, kContextBytes,
                   kFrameCountOffset,
                   static_cast<uint32_t>(kFrames)) ||
        !WritePointer(context, kContextBytes,
                      kFramePointersOffset, record0) ||
        !WritePointer(context, kContextBytes,
                      kFramePointersOffset + sizeof(uint32_t),
                      record1) ||
        !WriteWord(context, kContextBytes,
                   kParameterOffset, 0) ||
        !WriteWord(context, kContextBytes,
                   kModeOffset, 0) ||
        !WritePointer(argument, kArgumentBytes,
                      0, output)) {
        return false;
    }
    for (size_t i = 0; i < kFrames; ++i) {
        memcpy(record_snapshots_[i],
               input_records_[i].Data(),
               kFrameRecordBytes);
    }
    abi_ready_ = true;
    return true;
}

bool SuperPhotoFixture::Prepare() {
    if (!PrepareBuffers()) {
        return false;
    }
    if (!BuildAbi(working_inputs_[0].Data(),
                  working_inputs_[1].Data(),
                  output_.Data(),
                  input_records_[0].Data(),
                  input_records_[1].Data())) {
        return false;
    }

    const uint8_t *working0 = working_inputs_[0].Data();
    const uint8_t *working1 = working_inputs_[1].Data();
    const uint8_t *submitted0 = submitted_inputs_[0].Data();
    const uint8_t *submitted1 = submitted_inputs_[1].Data();
    const uint8_t *source0 = input0_.Data();
    const uint8_t *source1 = input1_.Data();
    const uint8_t *output = output_.Data();
    if (working0 == nullptr || working1 == nullptr ||
        submitted0 == nullptr || submitted1 == nullptr ||
        source0 == nullptr || source1 == nullptr ||
        output == nullptr ||
        working0 == working1 ||
        working0 == source0 || working0 == source1 ||
        working0 == output ||
        working1 == source0 || working1 == source1 ||
        working1 == output ||
        submitted0 == submitted1 ||
        submitted0 == source0 || submitted0 == source1 ||
        submitted0 == working0 || submitted0 == working1 ||
        submitted0 == output ||
        submitted1 == source0 || submitted1 == source1 ||
        submitted1 == working0 || submitted1 == working1 ||
        submitted1 == output) {
        abi_ready_ = false;
        return false;
    }
    const void *occupied[] = {
            source0, source1, working0, working1, output,
            context_.Data(), descriptor_.Data(), argument_.Data(),
            input_records_[0].Data(), input_records_[1].Data(),
    };
    for (const void *pointer : occupied) {
        if (pointer == submitted0 || pointer == submitted1) {
            abi_ready_ = false;
            return false;
        }
    }

    for (size_t i = 0; i < kFrames; ++i) {
        const GuardedBuffer &record = InputRecord(i);
        const uint8_t *expected = i == 0 ? working0 : working1;
        const uintptr_t expected_address =
                reinterpret_cast<uintptr_t>(expected);
#if UINTPTR_MAX > UINT32_MAX
        if (expected_address > UINT32_MAX) {
            abi_ready_ = false;
            return false;
        }
#endif
        if (record.Data() == nullptr ||
            record.Size() < kFrameRecordBytes) {
            abi_ready_ = false;
            return false;
        }
        uint32_t serialized = 0;
        memcpy(&serialized,
               record.Data() + kFrameDataOffset,
               sizeof(serialized));
        if (serialized !=
            static_cast<uint32_t>(expected_address)) {
            abi_ready_ = false;
            return false;
        }
    }
    return true;
}

void *SuperPhotoFixture::Context() const {
    return context_.Data();
}

void *SuperPhotoFixture::Descriptor() const {
    return descriptor_.Data();
}

void *SuperPhotoFixture::Argument() const {
    return argument_.Data();
}

uint32_t SuperPhotoFixture::BufferArgument() const {
    uint32_t value = 0;
    if (context_.Data() == nullptr ||
        kModeOffset + sizeof(value) > kContextBytes) {
        return value;
    }
    memcpy(&value, context_.Data() + kModeOffset,
           sizeof(value));
    return value;
}

uint32_t SuperPhotoFixture::Input0Checksum() const {
    return Checksum(input0_.Data(), kFrameBytes);
}

uint32_t SuperPhotoFixture::Input1Checksum() const {
    return Checksum(input1_.Data(), kFrameBytes);
}

uint32_t SuperPhotoFixture::OutputChecksum() const {
    return Checksum(output_.Data(), kOutputBytes);
}

const GuardedBuffer &SuperPhotoFixture::InputBuffer(
        size_t index) const {
    return index == 0 ? input0_ : input1_;
}

const GuardedBuffer &SuperPhotoFixture::WorkingInputBuffer(
        size_t index) const {
    return working_inputs_[index == 0 ? 0 : 1];
}

const GuardedBuffer &SuperPhotoFixture::SubmittedInputBuffer(
        size_t index) const {
    return submitted_inputs_[index == 0 ? 0 : 1];
}

const GuardedBuffer &SuperPhotoFixture::InputRecord(
        size_t index) const {
    return index == 0 ? input_records_[0] : input_records_[1];
}

const GuardedBuffer &SuperPhotoFixture::OutputBuffer() const {
    return output_;
}

const GuardedBuffer &SuperPhotoFixture::ContextBuffer() const {
    return context_;
}

const GuardedBuffer &SuperPhotoFixture::DescriptorBuffer() const {
    return descriptor_;
}

const GuardedBuffer &SuperPhotoFixture::ArgumentBuffer() const {
    return argument_;
}

bool SuperPhotoFixture::SourceIntact(size_t index) const {
    if (index >= kFrames) {
        return false;
    }
    const GuardedBuffer &source = InputBuffer(index);
    const uint8_t *data = source.Data();
    if (data == nullptr || source.Size() < kFrameBytes) {
        return false;
    }
    for (size_t y = 0; y < kHeight; ++y) {
        for (size_t x = 0; x < kWidth; ++x) {
            if (data[y * kWidth + x] !=
                LumaValue(x, y, index)) {
                return false;
            }
        }
    }
    const size_t chroma_width = kWidth / 2;
    const size_t chroma_height = kHeight / 2;
    const uint8_t *u = data + kYBytes;
    const uint8_t *v = u + kChromaBytes;
    for (size_t row = 0; row < chroma_height; ++row) {
        for (size_t col = 0; col < chroma_width; ++col) {
            const size_t i = row * chroma_width + col;
            if (u[i] != ChromaU(col, row, index) ||
                v[i] != ChromaV(col, row, index)) {
                return false;
            }
        }
    }
    return true;
}

bool SuperPhotoFixture::SubmittedIntact(size_t index) const {
    if (index >= kFrames || !prepared_ ||
        !SourceIntact(index)) {
        return false;
    }
    const GuardedBuffer &source_buffer = InputBuffer(index);
    const GuardedBuffer &submitted_buffer = submitted_inputs_[index];
    const uint8_t *source = source_buffer.Data();
    const uint8_t *submitted = submitted_buffer.Data();
    if (source == nullptr || submitted == nullptr ||
        source_buffer.Size() < kFrameBytes ||
        submitted_buffer.Size() < kFrameBytes) {
        return false;
    }
    if (memcmp(submitted, source, kYBytes) != 0) {
        return false;
    }
    const uint8_t *source_u = source + kYBytes;
    const uint8_t *source_v = source_u + kChromaBytes;
    const uint8_t *chroma = submitted + kYBytes;
    for (size_t i = 0; i < kChromaBytes; ++i) {
        if (chroma[2 * i] != source_v[i] ||
            chroma[2 * i + 1] != source_u[i]) {
            return false;
        }
    }
    return true;
}

bool SuperPhotoFixture::GuardsIntact() const {
    return input0_.PaddingIntact() &&
           input1_.PaddingIntact() &&
           working_inputs_[0].PaddingIntact() &&
           working_inputs_[1].PaddingIntact() &&
           submitted_inputs_[0].PaddingIntact() &&
           submitted_inputs_[1].PaddingIntact() &&
           output_.PaddingIntact() &&
           context_.PaddingIntact() &&
           descriptor_.PaddingIntact() &&
           argument_.PaddingIntact() &&
           input_records_[0].PaddingIntact() &&
           input_records_[1].PaddingIntact();
}

SubmissionObservation SuperPhotoFixture::ObserveSubmission(
        size_t index) const {
    SubmissionObservation result;
    if (index >= kFrames || !prepared_ || !abi_ready_) {
        return result;
    }
    const GuardedBuffer &source_buffer = InputBuffer(index);
    const GuardedBuffer &working_buffer = working_inputs_[index];
    const GuardedBuffer &submitted_buffer = submitted_inputs_[index];
    const uint8_t *source = source_buffer.Data();
    const uint8_t *working = working_buffer.Data();
    const uint8_t *submitted = submitted_buffer.Data();
    if (source == nullptr || working == nullptr ||
        submitted == nullptr ||
        source_buffer.Size() < kFrameBytes ||
        working_buffer.Size() < kFrameBytes ||
        submitted_buffer.Size() < kFrameBytes) {
        return result;
    }

    result.reference_valid = true;
    result.source_intact = SourceIntact(index);
    result.record_intact =
            input_records_[index].Data() != nullptr &&
            memcmp(input_records_[index].Data(),
                   record_snapshots_[index],
                   kFrameRecordBytes) == 0;
    result.padding_intact =
            working_buffer.PaddingIntact() &&
            submitted_buffer.PaddingIntact();
    result.snapshot_equal =
            memcmp(working, submitted, kFrameBytes) == 0;
    result.checksum = Checksum(working, kFrameBytes);
    result.y_diff = CountDifferences(
            working, source, 0, kYBytes);

    const uint8_t *chroma = working + kYBytes;
    const uint8_t *source_u = source + kYBytes;
    const uint8_t *source_v = source_u + kChromaBytes;
    for (size_t i = 0; i < kChromaBytes; ++i) {
        result.even_v_diff += chroma[2 * i] != source_v[i];
        result.odd_u_diff += chroma[2 * i + 1] != source_u[i];
    }
    return result;
}

bool SuperPhotoFixture::VerifyAndReportSubmission() const {
    bool all_valid = prepared_ && abi_ready_ && GuardsIntact() &&
                     BufferArgument() == 0;
    for (size_t i = 0; i < kFrames; ++i) {
        const SubmissionObservation observation =
                ObserveSubmission(i);
        const bool verified =
                observation.Valid() &&
                observation.checksum == working_checksums_[i] &&
                SubmittedIntact(i);
        all_valid = all_valid && verified;
        printf("SUPERPHOTO SUBMIT frame=%zu checksum=0x%08x "
               "y_diff=%zu even_v_diff=%zu odd_u_diff=%zu "
               "source_intact=%d record_intact=%d "
               "padding_intact=%d snapshot_equal=%d "
               "verified=%d\n",
               i, static_cast<unsigned>(observation.checksum),
               observation.y_diff, observation.even_v_diff,
               observation.odd_u_diff,
               observation.source_intact ? 1 : 0,
               observation.record_intact ? 1 : 0,
               observation.padding_intact ? 1 : 0,
               observation.snapshot_equal ? 1 : 0,
               verified ? 1 : 0);
    }
    return all_valid;
}

InputObservation SuperPhotoFixture::ObserveInput(
        size_t index) const {
    InputObservation observation;
    if (index >= kFrames || !prepared_) {
        return observation;
    }
    const GuardedBuffer &source = InputBuffer(index);
    const GuardedBuffer &working = working_inputs_[index];
    const uint8_t *source_data = source.Data();
    const uint8_t *working_data = working.Data();
    if (source_data == nullptr || working_data == nullptr ||
        source.Size() < kFrameBytes ||
        working.Size() < kFrameBytes) {
        return observation;
    }

    const bool source_intact = SourceIntact(index);
    observation.source_mutated = !source_intact;
    observation.source_checksum =
            Checksum(source_data, kFrameBytes);
    observation.working_checksum =
            Checksum(working_data, kFrameBytes);
    observation.record_intact =
            abi_ready_ &&
            input_records_[index].Data() != nullptr &&
            memcmp(input_records_[index].Data(),
                   record_snapshots_[index],
                   kFrameRecordBytes) == 0;
    observation.submitted_intact = SubmittedIntact(index);
    if (source_intact) {
        const size_t y_end = kYBytes;
        const size_t u_end = kYBytes + kChromaBytes;
        const size_t v_end = kFrameBytes;
        observation.output_equals_source =
                output_.Data() != nullptr &&
                output_.Size() >= kFrameBytes &&
                memcmp(output_.Data(), source_data,
                       kFrameBytes) == 0;
        if (observation.submitted_intact) {
            const uint8_t *submitted =
                    submitted_inputs_[index].Data();
            if (submitted != nullptr) {
                observation.working_changes.y =
                        CountDifferences(working_data, submitted,
                                         0, y_end);
                observation.working_changes.u =
                        CountDifferences(working_data, submitted,
                                         y_end, u_end);
                observation.working_changes.v =
                        CountDifferences(working_data, submitted,
                                         u_end, v_end);
                observation.canonical_changes.y =
                        CountDifferences(working_data, source_data,
                                         0, y_end);
                observation.canonical_changes.u =
                        CountDifferences(working_data, source_data,
                                         y_end, u_end);
                observation.canonical_changes.v =
                        CountDifferences(working_data, source_data,
                                         u_end, v_end);
                observation.canonical_equal =
                        observation.canonical_changes.Total() == 0;
                observation.split = CompareWorkingSplit(
                        working_data, submitted);
            }
        }
    }
    return observation;
}

DecodedChroma SuperPhotoFixture::DecodeChroma(
        const uint8_t *chroma, ChromaLayout layout) {
    switch (layout) {
        case ChromaLayout::PLANAR:
            return {{chroma, 1}, {chroma + kChromaBytes, 1}};
        case ChromaLayout::PLANAR_VU:
            return {{chroma + kChromaBytes, 1}, {chroma, 1}};
        case ChromaLayout::UV_INTERLEAVED:
            return {{chroma, 2}, {chroma + 1, 2}};
        case ChromaLayout::VU_INTERLEAVED:
            return {{chroma + 1, 2}, {chroma, 2}};
    }
    return {{nullptr, 0}, {nullptr, 0}};
}

ChromaDifference SuperPhotoFixture::CompareChroma(
        const DecodedChroma &actual,
        const uint8_t *source_u,
        const uint8_t *source_v) {
    ChromaDifference difference;
    if (actual.u.data == nullptr ||
        actual.v.data == nullptr ||
        actual.u.step == 0 || actual.v.step == 0 ||
        source_u == nullptr || source_v == nullptr) {
        return difference;
    }

    for (size_t i = 0; i < kChromaBytes; ++i) {
        const uint8_t u_value =
                actual.u.data[i * actual.u.step];
        const uint8_t v_value =
                actual.v.data[i * actual.v.step];
        difference.u += u_value != source_u[i];
        difference.v += v_value != source_v[i];
        if (IsChromaU(u_value)) {
            ++difference.u_in_range;
        }
        if (IsChromaV(v_value)) {
            ++difference.v_in_range;
        }
    }
    return difference;
}

WorkingSplitComparison SuperPhotoFixture::CompareWorkingSplit(
        const uint8_t *working,
        const uint8_t *submitted) {
    WorkingSplitComparison result;
    if (working == nullptr || submitted == nullptr) {
        return result;
    }

    const uint8_t *chroma = submitted + kYBytes;
    const uint8_t *first = working + kYBytes;
    const uint8_t *second = first + kChromaBytes;

    const ChromaDifference even_odd = CompareChroma(
            DecodeChroma(chroma, ChromaLayout::UV_INTERLEAVED),
            first, second);
    const ChromaDifference odd_even = CompareChroma(
            DecodeChroma(chroma, ChromaLayout::VU_INTERLEAVED),
            first, second);

    result.reference_valid = true;
    result.even_odd.first = even_odd.u;
    result.even_odd.second = even_odd.v;
    result.odd_even.first = odd_even.u;
    result.odd_even.second = odd_even.v;
    return result;
}

LayoutComparison SuperPhotoFixture::CompareLayouts(
        const uint8_t *actual,
        const uint8_t *source,
        bool reference_valid) {
    LayoutComparison comparison;
    comparison.reference_valid = reference_valid;
    if (!reference_valid || actual == nullptr || source == nullptr) {
        return comparison;
    }

    comparison.y = CountDifferences(actual, source, 0, kYBytes);
    const uint8_t *actual_chroma = actual + kYBytes;
    const uint8_t *source_u = source + kYBytes;
    const uint8_t *source_v = source_u + kChromaBytes;
    comparison.planar = CompareChroma(
            DecodeChroma(actual_chroma, ChromaLayout::PLANAR),
            source_u, source_v);
    comparison.planar_vu = CompareChroma(
            DecodeChroma(actual_chroma, ChromaLayout::PLANAR_VU),
            source_u, source_v);
    comparison.uv = CompareChroma(
            DecodeChroma(actual_chroma,
                         ChromaLayout::UV_INTERLEAVED),
            source_u, source_v);
    comparison.vu = CompareChroma(
            DecodeChroma(actual_chroma,
                         ChromaLayout::VU_INTERLEAVED),
            source_u, source_v);
    return comparison;
}

ChromaStatistics SuperPhotoFixture::AnalyzeChroma(
        const uint8_t *chroma) {
    ChromaStatistics stats;
    if (chroma == nullptr) {
        return stats;
    }

    bool seen[256] = {};
    uint8_t minimum = 255;
    uint8_t maximum = 0;
    ChromaWindow window;
    ChromaWindow previous;
    ChromaChannel previous_channel = ChromaChannel::OTHER;
    for (size_t i = 0; i < 2 * kChromaBytes; i += 2) {
        const uint8_t a = chroma[i];
        const uint8_t b = chroma[i + 1];

        seen[a] = true;
        seen[b] = true;
        if (a < minimum) {
            minimum = a;
        }
        if (a > maximum) {
            maximum = a;
        }
        if (b < minimum) {
            minimum = b;
        }
        if (b > maximum) {
            maximum = b;
        }
        if (a == kOutputFill) {
            ++stats.fill;
        }
        if (b == kOutputFill) {
            ++stats.fill;
        }

        const bool a_u = IsChromaU(a);
        const bool a_v = IsChromaV(a);
        const bool b_u = IsChromaU(b);
        const bool b_v = IsChromaV(b);
        ObserveChromaByte(stats.map, window, previous_channel,
                          i, a_u, a_v);
        ObserveChromaByte(stats.map, window, previous_channel,
                          i + 1, b_u, b_v);
        if ((i + 2) % kMapWindowBytes == 0) {
            const size_t index =
                    (i + 2) / kMapWindowBytes - 1;
            const bool new_run =
                    index == 0 ||
                    !window.SamePopulation(previous);
            stats.map.AddWindow(index, window, new_run);
            previous = window;
            window = ChromaWindow{};
        }
        if (a_u) {
            ++stats.even_u;
        }
        if (a_v) {
            ++stats.even_v;
        }
        if (b_u) {
            ++stats.odd_u;
        }
        if (b_v) {
            ++stats.odd_v;
        }

        if (a_u && b_u) {
            ++stats.uu;
        } else if (a_v && b_v) {
            ++stats.vv;
        } else if (a_u && b_v) {
            ++stats.uv;
        } else if (a_v && b_u) {
            ++stats.vu;
        } else {
            ++stats.other;
        }
    }

    for (size_t value = 0; value < 256; ++value) {
        stats.distinct += seen[value];
    }
    stats.minimum = minimum;
    stats.maximum = maximum;
    return stats;
}

ChromaStatistics SuperPhotoFixture::AnalyzeOutputChroma() const {
    if (!prepared_ || output_.Data() == nullptr ||
        output_.Size() < kFrameBytes) {
        return ChromaStatistics{};
    }
    return AnalyzeChroma(output_.Data() + kYBytes);
}

ChromaStatistics SuperPhotoFixture::AnalyzeWorkingChroma(
        size_t index) const {
    if (index >= kFrames || !prepared_ ||
        working_inputs_[index].Data() == nullptr ||
        working_inputs_[index].Size() < kFrameBytes) {
        return ChromaStatistics{};
    }
    return AnalyzeChroma(
            working_inputs_[index].Data() + kYBytes);
}

LayoutComparison SuperPhotoFixture::CompareFrameToSource(
        const uint8_t *actual, size_t source_index) const {
    if (!prepared_ || source_index >= kFrames || actual == nullptr) {
        return LayoutComparison{};
    }
    const GuardedBuffer &source = InputBuffer(source_index);
    const uint8_t *source_data = source.Data();
    if (source_data == nullptr || source.Size() < kFrameBytes) {
        return LayoutComparison{};
    }
    const bool reference_valid = SourceIntact(source_index);
    return CompareLayouts(actual, source_data, reference_valid);
}

LayoutComparison SuperPhotoFixture::CompareOutputToSource(
        size_t source_index) const {
    return CompareFrameToSource(output_.Data(), source_index);
}

LayoutComparison SuperPhotoFixture::CompareWorkingToSource(
        size_t index) const {
    if (index >= kFrames) {
        return LayoutComparison{};
    }
    return CompareFrameToSource(
            working_inputs_[index].Data(), index);
}

int SuperPhotoFixture::Report(int status) {
    printf("SUPERPHOTO CALL_RETURN status=%d\n", status);

    if (!prepared_ || !abi_ready_) {
        printf("SUPERPHOTO RESULT fixture-failed EXIT=4\n");
        return 4;
    }

    const InputObservation observations[kFrames] = {
        ObserveInput(0),
        ObserveInput(1),
    };
    const uint8_t *output = output_.Data();
    const size_t y_changed =
            CountChanged(output, 0, kYBytes);
    const size_t u_changed =
            CountChanged(output, kYBytes,
                         kYBytes + kChromaBytes);
    const size_t v_changed =
            CountChanged(output, kYBytes + kChromaBytes,
                         kFrameBytes);
    const size_t changed = y_changed + u_changed + v_changed;

    const bool mutated =
            observations[0].source_mutated ||
            observations[1].source_mutated;
    const bool records_intact =
            observations[0].record_intact &&
            observations[1].record_intact;
    const bool guards = GuardsIntact();

    printf("SUPERPHOTO OUTPUT changed=%zu y=%zu u=%zu v=%zu\n",
           changed, y_changed, u_changed, v_changed);
    printf("SUPERPHOTO OUTPUT checksum=0x%08x "
           "equals_input0=%d equals_input1=%d\n",
           static_cast<unsigned>(OutputChecksum()),
           observations[0].source_mutated
                   ? -1
                   : (observations[0].output_equals_source ? 1 : 0),
           observations[1].source_mutated
                   ? -1
                   : (observations[1].output_equals_source ? 1 : 0));
    printf("SUPERPHOTO SOURCE_INPUT frame=0 "
           "before=0x%08x after=0x%08x mutated=%d\n",
           static_cast<unsigned>(input0_checksum_),
           static_cast<unsigned>(observations[0].source_checksum),
           observations[0].source_mutated ? 1 : 0);
    printf("SUPERPHOTO SOURCE_INPUT frame=1 "
           "before=0x%08x after=0x%08x mutated=%d\n",
           static_cast<unsigned>(input1_checksum_),
           static_cast<unsigned>(observations[1].source_checksum),
           observations[1].source_mutated ? 1 : 0);
    for (size_t i = 0; i < kFrames; ++i) {
        printf("SUPERPHOTO WORK_INPUT frame=%zu "
               "before=0x%08x after=0x%08x "
               "changed=%zu y=%zu first=%zu second=%zu "
               "reference_valid=%d padding_intact=%d "
               "submitted_intact=%d\n",
               i,
               static_cast<unsigned>(working_checksums_[i]),
               static_cast<unsigned>(
                       observations[i].working_checksum),
               observations[i].working_changes.Total(),
               observations[i].working_changes.y,
               observations[i].working_changes.u,
               observations[i].working_changes.v,
               observations[i].split.reference_valid ? 1 : 0,
               working_inputs_[i].PaddingIntact() ? 1 : 0,
               observations[i].submitted_intact ? 1 : 0);
    }
    for (size_t i = 0; i < kFrames; ++i) {
        const bool reference_valid =
                observations[i].split.reference_valid;
        if (!reference_valid) {
            printf("SUPERPHOTO RECOVERY frame=%zu source=%zu "
                   "reference_valid=0\n",
                   i, i);
            continue;
        }
        const size_t chroma_diff =
                observations[i].canonical_changes.u +
                observations[i].canonical_changes.v;
        const size_t frame_diff =
                observations[i].canonical_changes.y + chroma_diff;
        const bool chroma_equal = chroma_diff == 0;
        const bool frame_equal =
                chroma_equal &&
                observations[i].canonical_changes.y == 0;
        bool other_frame_equal = false;
        const GuardedBuffer &other_buffer =
                InputBuffer(1 - i);
        const uint8_t *working_data =
                working_inputs_[i].Data();
        if (SourceIntact(1 - i) &&
            other_buffer.Data() != nullptr &&
            working_data != nullptr) {
            other_frame_equal =
                    memcmp(working_data, other_buffer.Data(),
                           kFrameBytes) == 0;
        }
        printf("SUPERPHOTO RECOVERY frame=%zu source=%zu "
               "reference_valid=1 y_diff=%zu u_diff=%zu "
               "v_diff=%zu chroma_diff=%zu frame_diff=%zu "
               "chroma_equal=%d frame_equal=%d "
               "other_frame_equal=%d\n",
               i, i,
               observations[i].canonical_changes.y,
               observations[i].canonical_changes.u,
               observations[i].canonical_changes.v,
               chroma_diff, frame_diff,
               chroma_equal ? 1 : 0,
               frame_equal ? 1 : 0,
               other_frame_equal ? 1 : 0);
    }
    printf("SUPERPHOTO INPUT_RECORD intact=%d "
           "frame0=%d frame1=%d\n",
           records_intact ? 1 : 0,
           observations[0].record_intact ? 1 : 0,
           observations[1].record_intact ? 1 : 0);
    printf("SUPERPHOTO INPUT mutated=%d\n", mutated ? 1 : 0);
    printf("SUPERPHOTO GUARDS intact=%d\n", guards ? 1 : 0);

    PrintChromaStatistics("output", AnalyzeOutputChroma());
    PrintChromaStatistics("working0", AnalyzeWorkingChroma(0));
    PrintChromaStatistics("working1", AnalyzeWorkingChroma(1));
    PrintLayoutComparisons("output", 0, CompareOutputToSource(0));
    PrintLayoutComparisons("output", 1, CompareOutputToSource(1));
    PrintLayoutComparisons("working0", 0,
                           CompareWorkingToSource(0));
    PrintLayoutComparisons("working1", 1,
                           CompareWorkingToSource(1));
    PrintWorkingSplit(0, observations[0]);
    PrintWorkingSplit(1, observations[1]);

    int code = 0;
    const char *classification = "success";
    if (!guards || mutated || !records_intact ||
        !observations[0].submitted_intact ||
        !observations[1].submitted_intact) {
        code = 12;
        classification = "integrity-failed";
    } else if (status != 0) {
        code = 10;
        classification = "blob-returned-nonzero";
    } else if (changed == 0) {
        code = 11;
        classification = "output-unchanged";
    }
    printf("SUPERPHOTO RESULT %s EXIT=%d\n",
           classification, code);
    return code;
}

}  // namespace opcamera
