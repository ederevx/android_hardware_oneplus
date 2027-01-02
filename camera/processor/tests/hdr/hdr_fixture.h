/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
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

#ifndef OPCAMERA_HDR_FIXTURE_H_
#define OPCAMERA_HDR_FIXTURE_H_

#include "op_hdr_abi.h"

#include <stddef.h>
#include <stdint.h>

namespace opcamera {
namespace hdr {

namespace abi = ::oneplus::hdr::abi;

// Device-observed shell identity for the adb-executed standalone fixture.
// Production OpCameraProcessor runs in its app domain; this diagnostic binary
// is not launched from that identity and there is no CLI/env override.
constexpr const char* kApprovedVendorContext = "u:r:shell:s0";

enum class Route : uint32_t {
    RearArcSoft,
    FrontVisidon,
};

enum class CalibrationMode : uint32_t {
    SensorPack,
    Iso617Control,
    NotApplicable,
};

enum class FormatProfile : uint32_t {
    SelectorZero,
    SelectorOne,
};

enum class FrameRole : uint32_t {
    Dark,
    Reference,
    Light,
};

enum class Result : uint32_t {
    Pass,
    InvalidRequest,
    UnsupportedResolution,
    UnsupportedSensor,
    UnknownAbi,
    MissingCalibration,
    CalibrationMismatch,
    WrongDomain,
    SymbolMismatch,
    VendorFailure,
    OutputUnproven,
    Corruption,
    Timeout,
    ResourceFailure,
    EvidenceMissing,
};

struct Geometry {
    uint32_t yBytes;
    uint32_t uvBytes;
    uint32_t frameBytes;
    uint32_t totalBytes;
};

struct FormatMapping {
    uint32_t descriptorSelector;
    uint32_t arcFormat;
};

class FormatPolicy final {
  public:
    static Result Resolve(FormatProfile profile, FormatMapping* mapping);
};

class FrameOrder final {
  public:
    static Result DescriptorOrder(Route route,
                                  size_t order[abi::kFrameCount]);
};

constexpr uint8_t kIso617Sha256[32] = {
    0x23, 0x0f, 0x0b, 0xdf, 0x1a, 0x9f, 0xce, 0x04,
    0xc1, 0x75, 0x60, 0xf6, 0x42, 0x27, 0x4d, 0x99,
    0xaf, 0xc6, 0xb3, 0xd9, 0xfd, 0x21, 0x9e, 0x8b,
    0x60, 0xd7, 0x5a, 0x8d, 0x29, 0xe9, 0x2d, 0xca
};

constexpr uint8_t kFrontPackSha256[32] = {
    0x3a, 0x8a, 0x69, 0x75, 0x55, 0xca, 0x20, 0x2c,
    0x0e, 0xb9, 0x11, 0xc8, 0x56, 0xa0, 0x2b, 0x7c,
    0xfe, 0x0c, 0x18, 0x85, 0xe5, 0x25, 0x2f, 0xe3,
    0x14, 0xcd, 0xa4, 0x89, 0xbe, 0xf9, 0xf6, 0x76
};

constexpr uint64_t kMaxCalibrationBytes = 16ULL * 1024 * 1024;

struct Sha256Context {
    uint32_t state[8];
    uint64_t total;
    uint8_t buffer[64];
    size_t used;
};

void Sha256Init(Sha256Context* context);
void Sha256Update(Sha256Context* context,
                  const uint8_t* data,
                  size_t size);
void Sha256Final(Sha256Context* context, uint8_t out[32]);
void Sha256Digest(const uint8_t* data, size_t size, uint8_t out[32]);

bool FormatJsonString(const char* value, char* out, size_t capacity);

struct CalibrationFileEvidence {
    bool exists;
    bool readable;
    bool regular;
    uint64_t size;
    uint64_t inode;
    uint64_t device;
    uint8_t sha256[32];
};

using CalibrationProbe = bool (*)(void* ctx,
                                  const char* path,
                                  CalibrationFileEvidence* evidence);

struct CalibrationContext {
    CalibrationProbe probe;
    void* ctx;
};

class RequestValidator final {
  public:
    static Result Validate(const abi::RequestV1& request,
                           Route route,
                           Geometry* geometry);
};

class CalibrationPolicy final {
  public:
    static Result ValidateWorkerCalibration(Route route,
                                            CalibrationMode mode);
    static Result Resolve(const abi::RequestV1& request,
                          Route route,
                          CalibrationMode mode,
                          char* path,
                          size_t capacity,
                          const CalibrationContext* evidence = nullptr);
};

struct EnvironmentState {
    char context[256] = {};
    bool context_ok = false;
    bool control_prop_readable = false;
    bool props_readable = false;
    bool props_disabled = false;
};

struct CompletionEvidence {
    bool call_returned = false;
    bool processing_succeeded = false;
    bool worker_quiescent = false;
    bool ownership_released = false;
    // Thread-count restoration is diagnostic telemetry only. It never
    // establishes worker quiescence or ownership release.
    bool thread_baseline_restored = false;
};

class DispatchPolicy final {
  public:
    static Result Check(Route route,
                        bool abi_verified,
                        const char* selinux_context,
                        bool processing,
                        const char* approved_context);
};

Result CheckVendorGate(Route route,
                       bool abi_verified,
                       bool processing,
                       const EnvironmentState& environment,
                       const char* approved_context);

class CompletionPolicy final {
  public:
    static void RecordThreadBaseline(CompletionEvidence* evidence,
                                     bool restored);
    static bool MayInspectBuffers(const CompletionEvidence& evidence);
    static Result Check(const CompletionEvidence& evidence);
};

enum class ResourceState : uint32_t {
    NotEvaluated,
    Pass,
    Fail,
};

struct ResourceEvidence {
    ResourceState loader_balanced = ResourceState::NotEvaluated;
    ResourceState module_released = ResourceState::NotEvaluated;
    ResourceState context_released = ResourceState::NotEvaluated;
    ResourceState gpu_handles_released = ResourceState::NotEvaluated;
    ResourceState per_job_buffers_released = ResourceState::NotEvaluated;
    ResourceState runtime_sampling_passed = ResourceState::NotEvaluated;
};

class LifecyclePolicy final {
  public:
    static Result AfterJob(const CompletionEvidence& evidence,
                           bool* may_reuse);
    static Result FinalResult(const ResourceEvidence& resources,
                              bool completion_ok,
                              uint32_t completed_jobs,
                              uint32_t expected_jobs);
};

struct VisidonDefaultsObservation {
    uint32_t write_mask = 0;
    uint32_t unresolved_mask = 0;
};

class VisidonDefaultsPolicy final {
  public:
    static constexpr uint32_t kExpectedWriteMask = 0x7fbfu;
    static constexpr uint32_t kExpectedUnresolvedMask = 0x0040u;
    static constexpr uint32_t kSentinel = 0xa5a5a5a5u;

    static void Observe(const abi::VdConfig32& config,
                        VisidonDefaultsObservation* observation);
    static Result Validate(const abi::VdConfig32& config,
                           uint32_t width,
                           uint32_t height,
                           uint32_t frame_count,
                           const VisidonDefaultsObservation& observation);
};

class FailurePolicy final {
  public:
    static Result Preserve(int32_t first_failure, int32_t release);
};

class SupervisionPolicy final {
  public:
    static bool AllowsTeardownInFlight();
    static bool RequiresKillOnTimeout();
};

class LoaderLedger final {
  public:
    void RecordOpen(bool ok);
    void RecordClose(bool ok);
    uint32_t opened() const;
    uint32_t closed() const;
    int32_t outstanding() const;
    bool Balanced() const;

  private:
    uint32_t opened_ = 0;
    uint32_t closed_ = 0;
    uint32_t failed_ = 0;
};

class MemoryBudget final {
  public:
    static constexpr uint64_t kRearBudgetBytes = 256ULL * 1024 * 1024;
    static constexpr uint64_t kFrontWorstCaseBytes = 350355456ULL;

    static uint64_t RequiredBytes(Route route, const Geometry& geometry);
    static Result Check(Route route,
                        const Geometry& geometry,
                        uint64_t available_bytes);
};

struct OutputObservation {
    bool guards_intact;
    bool inputs_intact;
    bool output_changed;
    bool equals_poison;
    bool equals_input[abi::kFrameCount];
    bool chroma_asymmetric;
    bool coverage_valid;
    bool chroma_layout_valid;
    bool reference_copy_rejected;
    // Structural output inspection can never confirm the vendor processing
    // stage. This remains false unless independent processing evidence exists.
    bool processing_stage_confirmed;
    uint32_t input_checksum[abi::kFrameCount];
    uint32_t input_checksum_post[abi::kFrameCount];
    uint32_t input_changed_chunks[abi::kFrameCount];
    uint32_t input_first_changed_chunk[abi::kFrameCount];
    uint32_t output_checksum;
    uint32_t y_checksum;
    uint32_t chroma_checksum;
    uint64_t changed_total;
    uint64_t changed_y;
    uint64_t changed_chroma;
    uint64_t changed_from_input[abi::kFrameCount];
    uint32_t expected_vu_pairs;
    uint32_t expected_uv_pairs;
    uint32_t chroma_pairs_total;
    uint32_t y_tiles_changed;
    uint32_t y_tiles_total;
};

class OutputValidationPolicy final {
  public:
    static bool ProcessingConfirmed(const OutputObservation& observation);
};

class SyntheticFrames final {
  public:
    SyntheticFrames() = default;
    ~SyntheticFrames();

    SyntheticFrames(const SyntheticFrames&) = delete;
    SyntheticFrames& operator=(const SyntheticFrames&) = delete;

    Result Allocate(const Geometry& geometry);
    Result Prepare(uint32_t seed);
    Result PerturbExposure(uint32_t seed);
    Result CheckGuards() const;
    Result QuarantineBuffers();
    Result RestoreBuffers();
    Result ObserveOutput(OutputObservation* observation) const;
    Result ValidateOutput(OutputObservation* observation) const;
    Result BuildDescriptors(abi::Frame32* descriptors) const;
    void Release();

    const Geometry& GetGeometry() const;
    const uint8_t* InputData(size_t index) const;
    const uint8_t* WorkingInputData(size_t index) const;
    uint8_t* OutputData();
    const uint8_t* OutputData() const;
    uint32_t InputChecksum(size_t index) const;
    uint32_t OutputChecksum() const;
    size_t FrameBytes() const;

    static bool NarrowAddress(uintptr_t address, abi::Address32* narrowed);
    static uint32_t Checksum(const uint8_t* data, size_t size);

  private:
    struct GuardedBuffer {
        void* mapping = nullptr;
        size_t mapping_bytes = 0;
        uint8_t* data = nullptr;
        size_t payload_bytes = 0;
        size_t accessible_bytes = 0;
        size_t page_size = 0;
        uint8_t canary = 0;
    };

    static constexpr size_t kBufferCount = abi::kFrameCount + 1;
    static constexpr size_t kCanaryBytes = 16;
    static constexpr uint8_t kOutputPoison = 0xa5;
    static constexpr size_t kInputChunkBytes = 1u << 20;
    static constexpr size_t kMaxInputChunks = 32;

    static bool AllocateBuffer(GuardedBuffer* buffer,
                               size_t payload_bytes,
                               size_t page_size,
                               uint8_t canary);
    static bool BufferIntact(const GuardedBuffer& buffer);
    void ReleaseBuffer(GuardedBuffer* buffer);

    Geometry geometry_ = {};
    GuardedBuffer buffers_[kBufferCount] = {};
    // Vendor input descriptors point at these working copies, matching the
    // production processor's repacked buffers. Vendor APIs may modify their
    // inputs in place; source frames remain untouched for validation.
    GuardedBuffer work_[abi::kFrameCount] = {};
    uint32_t input_checksums_[abi::kFrameCount] = {};
    uint32_t input_chunk_checksums_[abi::kFrameCount][kMaxInputChunks] = {};
    uint32_t output_checksum_ = 0;
    uint32_t seed_ = 0;
    bool allocated_ = false;
    bool prepared_ = false;
};

struct ResourceSnapshot {
    uint64_t rss_bytes;
    uint64_t hwm_bytes;
    uint32_t threads;
    uint32_t fds;
    uint32_t mappings;
    bool valid;
};

class LifecycleAcceptance final {
  public:
    static constexpr int64_t kMaxRssDriftBytes = 2 * 1024 * 1024;
    static constexpr int32_t kMaxThreadDelta = 1;

    static Result Evaluate(const ResourceSnapshot& baseline,
                           const ResourceSnapshot* warmup,
                           const ResourceSnapshot* samples,
                           size_t count,
                           size_t expected_jobs,
                           int64_t* final_drift);
};

Result CollectResources(ResourceSnapshot* snapshot);
Result WaitForThreadBaseline(uint32_t baseline_threads,
                             uint32_t timeout_ms,
                             uint32_t* final_threads);

struct WorkerQuiescenceObservation {
    bool named_workers_absent = false;
    bool baseline_restored = false;
    bool sustained = false;
    uint32_t max_threads = 0;
};

// Requires the named vendor worker threads (op_hdr/op_vdhdr) to be absent
// and the total task count to remain at or below baseline for hold_ms.
Result ProbeWorkerQuiescence(uint32_t baseline_threads,
                             uint32_t hold_ms,
                             WorkerQuiescenceObservation* observation);

const char* ResultName(Result result);
const char* RouteName(Route route);
const char* CalibrationModeName(CalibrationMode mode);

}  // namespace hdr
}  // namespace opcamera

#endif  // OPCAMERA_HDR_FIXTURE_H_
