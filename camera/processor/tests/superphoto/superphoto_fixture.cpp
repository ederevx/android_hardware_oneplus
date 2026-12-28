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

    memset(frame + kYBytes, kChromaU, kChromaBytes);
    memset(frame + kYBytes + kChromaBytes,
           kChromaV, kChromaBytes);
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

        if (source == nullptr || working == nullptr) {
            return false;
        }
        memcpy(working, source, kFrameBytes);
        working_checksums_[i] = Checksum(working, kFrameBytes);

        if (memcmp(working, source, kFrameBytes) != 0) {
            return false;
        }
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
    const uint8_t *source0 = input0_.Data();
    const uint8_t *source1 = input1_.Data();
    const uint8_t *output = output_.Data();
    if (working0 == nullptr || working1 == nullptr ||
        source0 == nullptr || source1 == nullptr ||
        output == nullptr ||
        working0 == working1 ||
        working0 == source0 || working0 == source1 ||
        working0 == output ||
        working1 == source0 || working1 == source1 ||
        working1 == output) {
        abi_ready_ = false;
        return false;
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
    const size_t u_end = kYBytes + kChromaBytes;
    for (size_t i = kYBytes; i < u_end; ++i) {
        if (data[i] != kChromaU) {
            return false;
        }
    }
    for (size_t i = u_end; i < kFrameBytes; ++i) {
        if (data[i] != kChromaV) {
            return false;
        }
    }
    return true;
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
    if (source_data == nullptr || working_data == nullptr) {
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
    if (source_intact) {
        const size_t y_end = kYBytes;
        const size_t u_end = kYBytes + kChromaBytes;
        const size_t v_end = kFrameBytes;
        observation.working_changes.y =
                CountDifferences(working_data, source_data,
                                 0, y_end);
        observation.working_changes.u =
                CountDifferences(working_data, source_data,
                                 y_end, u_end);
        observation.working_changes.v =
                CountDifferences(working_data, source_data,
                                 u_end, v_end);
        observation.output_equals_source =
                output_.Data() != nullptr &&
                memcmp(output_.Data(), source_data,
                       kFrameBytes) == 0;
    }
    return observation;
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
    const bool guards =
            input0_.PaddingIntact() &&
            input1_.PaddingIntact() &&
            working_inputs_[0].PaddingIntact() &&
            working_inputs_[1].PaddingIntact() &&
            output_.PaddingIntact() &&
            context_.PaddingIntact() &&
            descriptor_.PaddingIntact() &&
            argument_.PaddingIntact() &&
            input_records_[0].PaddingIntact() &&
            input_records_[1].PaddingIntact();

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
               "changed=%zu y=%zu u=%zu v=%zu "
               "reference_valid=%d padding_intact=%d\n",
               i,
               static_cast<unsigned>(working_checksums_[i]),
               static_cast<unsigned>(
                       observations[i].working_checksum),
               observations[i].working_changes.Total(),
               observations[i].working_changes.y,
               observations[i].working_changes.u,
               observations[i].working_changes.v,
               observations[i].source_mutated ? 0 : 1,
               working_inputs_[i].PaddingIntact() ? 1 : 0);
    }
    printf("SUPERPHOTO INPUT_RECORD intact=%d "
           "frame0=%d frame1=%d\n",
           records_intact ? 1 : 0,
           observations[0].record_intact ? 1 : 0,
           observations[1].record_intact ? 1 : 0);
    printf("SUPERPHOTO INPUT mutated=%d\n", mutated ? 1 : 0);
    printf("SUPERPHOTO GUARDS intact=%d\n", guards ? 1 : 0);

    int code = 0;
    const char *classification = "success";
    if (!guards || mutated || !records_intact) {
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
