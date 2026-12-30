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
constexpr uint8_t kChromaURangeMin = 64;
constexpr uint8_t kChromaURangeMax = 127;
constexpr uint8_t kChromaVRangeMin = 176;
constexpr uint8_t kChromaVRangeMax = 239;
constexpr uint8_t kSlackCanary = 0x5a;

static_assert(kOutputFill < kChromaURangeMin ||
                      kOutputFill > kChromaURangeMax,
              "output fill must be outside the U range");
static_assert(kOutputFill < kChromaVRangeMin ||
                      kOutputFill > kChromaVRangeMax,
              "output fill must be outside the V range");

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

enum class ChromaLayout : uint8_t {
    PLANAR,
    PLANAR_VU,
    UV_INTERLEAVED,
    VU_INTERLEAVED,
};

struct PlaneView {
    const uint8_t *data = nullptr;
    size_t step = 0;
};

struct DecodedChroma {
    PlaneView u;
    PlaneView v;
};

struct ChromaDifference {
    size_t u = 0;
    size_t v = 0;
    size_t u_in_range = 0;
    size_t v_in_range = 0;
};

struct LayoutComparison {
    bool reference_valid = false;
    size_t y = 0;
    ChromaDifference planar;
    ChromaDifference planar_vu;
    ChromaDifference uv;
    ChromaDifference vu;
};

struct ChromaWindow {
    size_t u = 0;
    size_t v = 0;
    size_t other = 0;

    bool SamePopulation(const ChromaWindow &other_window) const {
        return u == other_window.u &&
               v == other_window.v &&
               other == other_window.other;
    }
};

struct ChromaRun {
    size_t start = 0;
    size_t length = 0;
    ChromaWindow population;
};

struct ChromaMap {
    // Bound the diagnostic report independently of image contents.
    static constexpr size_t kMaxRuns = 16;

    size_t u = 0;
    size_t v = 0;
    size_t other = 0;
    size_t transitions = 0;
    size_t exceptions = 0;
    size_t first_exception = 0;
    size_t last_exception = 0;
    size_t pure_u = 0;
    size_t pure_v = 0;
    size_t mixed = 0;
    size_t other_windows = 0;
    size_t run_count = 0;
    ChromaRun runs[kMaxRuns] = {};

    void AddWindow(size_t index,
                   const ChromaWindow &window,
                   bool new_run);
};

struct ChromaStatistics {
    size_t distinct = 0;
    uint8_t minimum = 0;
    uint8_t maximum = 0;
    size_t fill = 0;
    size_t even_u = 0;
    size_t even_v = 0;
    size_t odd_u = 0;
    size_t odd_v = 0;
    size_t uu = 0;
    size_t vv = 0;
    size_t uv = 0;
    size_t vu = 0;
    size_t other = 0;
    ChromaMap map;
};

struct SplitDifference {
    size_t first = 0;
    size_t second = 0;

    size_t Total() const {
        return first + second;
    }
};

struct WorkingSplitComparison {
    bool reference_valid = false;
    SplitDifference even_odd;
    SplitDifference odd_even;
};

struct SubmissionObservation {
    bool reference_valid = false;
    bool source_intact = false;
    bool record_intact = false;
    bool padding_intact = false;
    bool snapshot_equal = false;
    uint32_t checksum = 0;
    size_t y_diff = 0;
    size_t even_v_diff = 0;
    size_t odd_u_diff = 0;

    bool Valid() const {
        return reference_valid && source_intact &&
               record_intact && padding_intact &&
               snapshot_equal && y_diff == 0 &&
               even_v_diff == 0 && odd_u_diff == 0;
    }
};

struct InputObservation {
    uint32_t source_checksum = 0;
    uint32_t working_checksum = 0;
    bool source_mutated = false;
    bool record_intact = false;
    bool output_equals_source = false;
    bool submitted_intact = false;
    bool canonical_equal = false;
    FrameChanges working_changes;
    FrameChanges canonical_changes;
    WorkingSplitComparison split;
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
    static constexpr size_t kMapWindowBytes = kUStride;
    static constexpr size_t kMapWindows =
            2 * kChromaBytes / kMapWindowBytes;

    static_assert(kMapWindowBytes % 2 == 0,
                  "analysis windows must contain complete pairs");
    static_assert(kChromaBytes % kMapWindowBytes == 0,
                  "planar boundary must align with an analysis window");
    static_assert(kMapWindows * kMapWindowBytes ==
                          2 * kChromaBytes,
                  "analysis windows must cover the chroma region");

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
    const GuardedBuffer &SubmittedInputBuffer(size_t index) const;
    const GuardedBuffer &InputRecord(size_t index) const;
    const GuardedBuffer &OutputBuffer() const;
    const GuardedBuffer &ContextBuffer() const;
    const GuardedBuffer &DescriptorBuffer() const;
    const GuardedBuffer &ArgumentBuffer() const;

    SubmissionObservation ObserveSubmission(size_t index) const;
    bool VerifyAndReportSubmission() const;
    InputObservation ObserveInput(size_t index) const;
    ChromaStatistics AnalyzeOutputChroma() const;
    ChromaStatistics AnalyzeWorkingChroma(size_t index) const;
    LayoutComparison CompareOutputToSource(size_t source_index) const;
    LayoutComparison CompareWorkingToSource(size_t index) const;
    int Report(int status);

  private:
    static DecodedChroma DecodeChroma(const uint8_t *chroma,
                                      ChromaLayout layout);
    static ChromaDifference CompareChroma(
            const DecodedChroma &actual,
            const uint8_t *source_u,
            const uint8_t *source_v);
    static WorkingSplitComparison CompareWorkingSplit(
            const uint8_t *working,
            const uint8_t *submitted);
    static LayoutComparison CompareLayouts(
            const uint8_t *actual,
            const uint8_t *source,
            bool reference_valid);
    static ChromaStatistics AnalyzeChroma(const uint8_t *chroma);
    LayoutComparison CompareFrameToSource(
            const uint8_t *actual, size_t source_index) const;
    static void PackWorkingVU(uint8_t *working,
                              const uint8_t *source);
    bool SourceIntact(size_t index) const;
    bool SubmittedIntact(size_t index) const;
    bool GuardsIntact() const;
    void GenerateFrame(uint8_t *frame, size_t index) const;
    bool WriteFrameRecord(GuardedBuffer &record,
                          const void *pixels);

    GuardedBuffer input0_;
    GuardedBuffer input1_;
    GuardedBuffer working_inputs_[kFrames];
    GuardedBuffer submitted_inputs_[kFrames];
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
