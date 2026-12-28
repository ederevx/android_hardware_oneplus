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
            frame[y * kWidth + x] =
                    static_cast<uint8_t>(
                            16 + ((x + y + index * 3) % 220));
        }
    }

    memset(frame + kYBytes, kChromaU, kChromaBytes);
    memset(frame + kYBytes + kChromaBytes,
           kChromaV, kChromaBytes);
}

bool SuperPhotoFixture::PrepareBuffers() {
    prepared_ = false;
    if (!input0_.Allocate(kFrameBytes) ||
        !input1_.Allocate(kFrameBytes) ||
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

bool SuperPhotoFixture::BuildAbi(const void *input0,
                                 const void *input1,
                                 const void *output,
                                 const void *record0,
                                 const void *record1) {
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

    if (!WriteFrameRecord(input_records_[0], input0) ||
        !WriteFrameRecord(input_records_[1], input1) ||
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
    return true;
}

bool SuperPhotoFixture::Prepare() {
    if (!PrepareBuffers()) {
        return false;
    }
    return BuildAbi(input0_.Data(), input1_.Data(), output_.Data(),
                    input_records_[0].Data(),
                    input_records_[1].Data());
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

int SuperPhotoFixture::Report(int status) {
    printf("SUPERPHOTO CALL_RETURN status=%d\n", status);

    if (!prepared_) {
        printf("SUPERPHOTO RESULT fixture-failed EXIT=4\n");
        return 4;
    }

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
            Checksum(input0_.Data(), kFrameBytes) !=
                    input0_checksum_ ||
            Checksum(input1_.Data(), kFrameBytes) !=
                    input1_checksum_;
    const bool guards =
            input0_.PaddingIntact() &&
            input1_.PaddingIntact() &&
            output_.PaddingIntact() &&
            context_.PaddingIntact() &&
            descriptor_.PaddingIntact() &&
            argument_.PaddingIntact() &&
            input_records_[0].PaddingIntact() &&
            input_records_[1].PaddingIntact();

    printf("SUPERPHOTO OUTPUT changed=%zu y=%zu u=%zu v=%zu\n",
           changed, y_changed, u_changed, v_changed);
    printf("SUPERPHOTO INPUT mutated=%d\n", mutated ? 1 : 0);
    printf("SUPERPHOTO GUARDS intact=%d\n", guards ? 1 : 0);

    int code = 0;
    const char *classification = "success";
    if (!guards || mutated) {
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
