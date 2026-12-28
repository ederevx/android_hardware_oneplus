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

#ifndef OPCAMERA_SUPERPHOTO_FIXTURE_H_
#define OPCAMERA_SUPERPHOTO_FIXTURE_H_

#include <stddef.h>
#include <stdint.h>

namespace opcamera {

using SuperPhotoEntry = int (*)(void *context,
                                void *descriptor,
                                void *argument,
                                void *unused);

constexpr size_t kContextBytes = 0xb000;
constexpr size_t kFrameCountOffset = 0xa4;
constexpr size_t kFramePointersOffset = 0xac;
constexpr size_t kParameterOffset = 0x1bc;
constexpr size_t kModeOffset = 0xacf4;
constexpr size_t kFrameRecordBytes = 0x10;
constexpr size_t kFrameDataOffset = 0x00;
constexpr size_t kGeometry0Offset = 0x08;
constexpr size_t kGeometry1Offset = 0x0c;
constexpr size_t kDescriptorBytes = 0x100;
constexpr size_t kArgumentBytes = 0x100;
constexpr uint8_t kOutputFill = 0xa5;
constexpr uint8_t kChromaU = 96;
constexpr uint8_t kChromaV = 160;
constexpr uint8_t kSlackCanary = 0x5a;

bool WriteWord(uint8_t *base, size_t size,
               size_t offset, uint32_t value);

bool WritePointer(uint8_t *base, size_t size,
                  size_t offset, const void *pointer);

class GuardedBuffer {
  public:
    GuardedBuffer() = default;
    ~GuardedBuffer();

    GuardedBuffer(const GuardedBuffer &) = delete;
    GuardedBuffer &operator=(const GuardedBuffer &) = delete;

    bool Allocate(size_t bytes);
    uint8_t *Data() const;
    size_t Size() const;
    bool PaddingIntact() const;

  private:
    void *mapping_ = nullptr;
    size_t mapping_bytes_ = 0;
    uint8_t *data_ = nullptr;
    size_t size_ = 0;
};

struct FrameChanges {
    size_t y = 0;
    size_t u = 0;
    size_t v = 0;

    size_t Total() const {
        return y + u + v;
    }
};

struct InputObservation {
    uint32_t source_checksum = 0;
    uint32_t working_checksum = 0;
    bool source_mutated = false;
    bool record_intact = false;
    bool output_equals_source = false;
    FrameChanges working_changes;
};

struct SuperPhotoFixture {
    static constexpr size_t kWidth = 640;
    static constexpr size_t kHeight = 480;
    static constexpr size_t kFrames = 2;
    static constexpr size_t kYBytes = kWidth * kHeight;
    static constexpr size_t kChromaBytes = kYBytes / 4;
    static constexpr size_t kFrameBytes =
            kYBytes + 2 * kChromaBytes;
    static constexpr size_t kInputBytes = kFrameBytes * kFrames;
    static constexpr size_t kOutputBytes = kFrameBytes;
    static constexpr size_t kYStride = kWidth;
    static constexpr size_t kUStride = kWidth / 2;
    static constexpr size_t kVStride = kWidth / 2;
    static constexpr uint32_t kFormat = 0x23;

    static_assert(kWidth % 2 == 0, "width must be even");
    static_assert(kHeight % 2 == 0, "height must be even");
    static_assert(kFrames > 0, "frame count must be positive");
    static_assert(kFrames == 2,
                  "The diagnostic fixture owns two input records");
    static_assert(kGeometry1Offset + sizeof(uint32_t) <=
                          kFrameRecordBytes,
                  "geometry must fit in a frame record");
    static_assert(kFrameRecordBytes <= kDescriptorBytes,
                  "frame record must fit in descriptor storage");
    static_assert(kFramePointersOffset +
                          kFrames * sizeof(uint32_t) <=
                          kContextBytes,
                  "frame pointers must fit in context");
    static_assert(kFormat == 0x23, "fixture must use G2e YUV420_PLANAR");
    static_assert(kYStride * kHeight == kYBytes,
                  "Y plane size must match dimensions");
    static_assert(kUStride * (kHeight / 2) == kChromaBytes,
                  "U plane size must match dimensions");
    static_assert(kVStride * (kHeight / 2) == kChromaBytes,
                  "V plane size must match dimensions");
    static_assert(kFrameBytes == kWidth * kHeight * 3 / 2,
                  "frame size must match YUV420 geometry");
    static_assert(kInputBytes <= UINT32_MAX,
                  "input region must fit in a 32-bit address space");
    static_assert(kFrameBytes <= UINT32_MAX,
                  "frame size must fit in a 32-bit address space");
    static_assert(kContextBytes <= UINT32_MAX,
                  "context size must fit in a 32-bit address space");

    bool Prepare();
    bool PrepareBuffers();
    bool BuildAbi(const void *working0,
                  const void *working1,
                  const void *output,
                  const void *record0,
                  const void *record1);

    void *Context() const;
    void *Descriptor() const;
    void *Argument() const;

    uint32_t BufferArgument() const;
    uint32_t Input0Checksum() const;
    uint32_t Input1Checksum() const;
    uint32_t OutputChecksum() const;

    const GuardedBuffer &InputBuffer(size_t index) const;
    const GuardedBuffer &WorkingInputBuffer(size_t index) const;
    const GuardedBuffer &InputRecord(size_t index) const;
    const GuardedBuffer &OutputBuffer() const;
    const GuardedBuffer &ContextBuffer() const;
    const GuardedBuffer &DescriptorBuffer() const;
    const GuardedBuffer &ArgumentBuffer() const;

    InputObservation ObserveInput(size_t index) const;
    int Report(int status);

  private:
    bool SourceIntact(size_t index) const;
    void GenerateFrame(uint8_t *frame, size_t index) const;
    bool WriteFrameRecord(GuardedBuffer &record,
                          const void *pixels);

    GuardedBuffer input0_;
    GuardedBuffer input1_;
    GuardedBuffer working_inputs_[kFrames];
    GuardedBuffer output_;
    GuardedBuffer context_;
    GuardedBuffer descriptor_;
    GuardedBuffer argument_;
    GuardedBuffer input_records_[kFrames];
    uint32_t input0_checksum_ = 0;
    uint32_t input1_checksum_ = 0;
    uint32_t working_checksums_[kFrames] = {};
    uint8_t record_snapshots_[kFrames][kFrameRecordBytes] = {};
    bool prepared_ = false;
    bool abi_ready_ = false;
};

}  // namespace opcamera

#endif  // OPCAMERA_SUPERPHOTO_FIXTURE_H_
