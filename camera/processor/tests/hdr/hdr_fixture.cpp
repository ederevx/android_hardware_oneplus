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

#include "hdr_fixture.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

namespace opcamera {
namespace hdr {

namespace {

constexpr char kRearPack[] =
        "/vendor/etc/camera/ashdr/ncf_pack_imx398.ncf";
constexpr char kFrontPack[] =
        "/vendor/etc/camera/ashdr/ncf_pack_imx371.ncf";
constexpr char kIso617[] =
        "/vendor/etc/camera/ashdr/iso617_4608x3456.ncf";
constexpr uint64_t kMaxCalibrationBytes = 16 * 1024 * 1024;
constexpr size_t kFixedFrameCount = abi::kFrameCount;
constexpr size_t kTileCount = 16;

constexpr uint8_t kNoApprovedPin[32] = {};

bool IsZero(const uint8_t* bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        if (bytes[i] != 0) {
            return false;
        }
    }
    return true;
}

bool CopyPath(char* path, size_t capacity, const char* source) {
    if (path == nullptr || capacity == 0 || source == nullptr) {
        return false;
    }
    const size_t length = strlen(source);
    if (length + 1 > capacity) {
        return false;
    }
    memcpy(path, source, length + 1);
    return true;
}

Result ResolveCalibration(const char* path,
                          const uint8_t expected[32],
                          const CalibrationContext* context) {
    if (context == nullptr || context->probe == nullptr) {
        return Result::EvidenceMissing;
    }
    CalibrationFileEvidence evidence = {};
    if (!context->probe(context->ctx, path, &evidence)) {
        return Result::MissingCalibration;
    }
    if (!evidence.exists) {
        return Result::MissingCalibration;
    }
    if (!evidence.readable || !evidence.regular || evidence.size == 0 ||
        evidence.size > kMaxCalibrationBytes) {
        return Result::CalibrationMismatch;
    }
    if (IsZero(expected, sizeof(kNoApprovedPin))) {
        return Result::CalibrationMismatch;
    }
    if (memcmp(evidence.sha256, expected, sizeof(kNoApprovedPin)) != 0) {
        return Result::CalibrationMismatch;
    }
    return Result::Pass;
}

bool HasExpectedVuPairs(const uint8_t* data, size_t size) {
    if (data == nullptr || size < 2 || (size & 1u) != 0) {
        return false;
    }
    for (size_t i = 0; i < size; i += 2) {
        const uint8_t v = data[i];
        const uint8_t u = data[i + 1];
        if (v >= 176 && v <= 239 && u >= 64 && u <= 127) {
            return true;
        }
    }
    return false;
}

size_t RoundUp(size_t value, size_t alignment) {
    if (alignment == 0 || value > SIZE_MAX - (alignment - 1)) {
        return 0;
    }
    return (value + alignment - 1) & ~(alignment - 1);
}

long ReadStatusValue(const char* key) {
    FILE* file = fopen("/proc/self/status", "r");
    if (file == nullptr) {
        return -1;
    }
    char line[256];
    const size_t key_length = strlen(key);
    long value = -1;
    while (fgets(line, sizeof(line), file) != nullptr) {
        if (strncmp(line, key, key_length) != 0) {
            continue;
        }
        const char* cursor = line + key_length;
        while (*cursor == ' ' || *cursor == '\t') {
            ++cursor;
        }
        value = strtol(cursor, nullptr, 10);
        break;
    }
    fclose(file);
    return value;
}

bool CountDirectoryEntries(const char* path, uint32_t* count) {
    DIR* directory = opendir(path);
    if (directory == nullptr || count == nullptr) {
        return false;
    }
    uint32_t total = 0;
    struct dirent* entry = nullptr;
    while ((entry = readdir(directory)) != nullptr) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        ++total;
    }
    closedir(directory);
    *count = total;
    return true;
}

bool CountFileLines(const char* path, uint32_t* count) {
    FILE* file = fopen(path, "r");
    if (file == nullptr || count == nullptr) {
        return false;
    }
    uint32_t total = 0;
    char line[512];
    while (fgets(line, sizeof(line), file) != nullptr) {
        ++total;
    }
    const bool ok = !ferror(file);
    fclose(file);
    if (!ok) {
        return false;
    }
    *count = total;
    return true;
}

void FillLuma(uint8_t* data, size_t bytes, uint32_t frame, uint32_t seed) {
    for (size_t i = 0; i < bytes; ++i) {
        const uint32_t x = static_cast<uint32_t>(i % 64);
        const uint32_t y = static_cast<uint32_t>((i / 64) % 64);
        uint32_t base = 16 + ((x * 3 + y * 5 + seed) % 220);
        if ((x ^ y) & 1) {
            base = base > 200 ? 255 : base + 40;
        }
        if (x >= 8 && x < 16 && y >= 8 && y < 16) {
            base = 255;
        }
        if (x >= 24 && x < 32 && y >= 24 && y < 32) {
            base = 0;
        }
        if (frame == 0) {
            base /= 4;
        } else if (frame == 1) {
            base = (base * 2) / 3;
        }
        data[i] = static_cast<uint8_t>(base > 255 ? 255 : base);
    }
}

void FillChroma(uint8_t* data, size_t bytes, uint32_t frame, uint32_t seed) {
    for (size_t i = 0; i + 1 < bytes; i += 2) {
        const uint32_t pair = static_cast<uint32_t>(i / 2);
        const uint32_t patch = pair % 64;
        uint32_t v = 176 + ((pair + 3 * frame + seed) % 64);
        uint32_t u = 64 + ((pair * 5 + 7 * frame + seed) % 64);
        if (patch < 8) {
            v = 239;
            u = 64;
        } else if (patch >= 32 && patch < 40) {
            v = 176;
            u = 127;
        }
        data[i] = static_cast<uint8_t>(v);
        data[i + 1] = static_cast<uint8_t>(u);
    }
}

void FillFrame(uint8_t* data, const Geometry& geometry,
               uint32_t frame, uint32_t seed) {
    memset(data, 0, geometry.frameBytes);
    FillLuma(data, geometry.yBytes, frame, seed);
    FillChroma(data + geometry.yBytes, geometry.uvBytes, frame, seed);
}

}  // namespace

Result FormatPolicy::Resolve(FormatProfile profile, FormatMapping* mapping) {
    if (mapping == nullptr) {
        return Result::InvalidRequest;
    }
    switch (profile) {
        case FormatProfile::SelectorZero:
            mapping->descriptorSelector = abi::kDescriptorSelectorZero;
            mapping->arcFormat = abi::kArcFormatSelectorZero;
            return Result::Pass;
        case FormatProfile::SelectorOne:
            mapping->descriptorSelector = abi::kDescriptorSelectorOne;
            mapping->arcFormat = abi::kArcFormatSelectorOne;
            return Result::Pass;
    }
    return Result::UnknownAbi;
}

Result FrameOrder::DescriptorOrder(Route route,
                                   size_t order[abi::kFrameCount]) {
    if (order == nullptr) {
        return Result::InvalidRequest;
    }
    if (route == Route::RearArcSoft) {
        order[0] = 0;
        order[1] = 2;
        order[2] = 1;
        return Result::Pass;
    }
    if (route == Route::FrontVisidon) {
        order[0] = 0;
        order[1] = 1;
        order[2] = 2;
        return Result::Pass;
    }
    return Result::UnknownAbi;
}

Result RequestValidator::Validate(const abi::RequestV1& request,
                                  Route route,
                                  Geometry* geometry) {
    if (geometry == nullptr) {
        return Result::InvalidRequest;
    }
    memset(geometry, 0, sizeof(*geometry));
    if (request.size != sizeof(abi::RequestV1) ||
        request.version != abi::kVersion ||
        request.reserved != 0) {
        return Result::InvalidRequest;
    }
    if (route != Route::RearArcSoft && route != Route::FrontVisidon) {
        return Result::UnknownAbi;
    }
    if (route == Route::RearArcSoft) {
        if (request.cameraId != 0 || request.facing != abi::kFacingBack) {
            return Result::UnsupportedSensor;
        }
        if (memcmp(request.sensorName, abi::kRearSensor,
                   abi::kSensorBytes) != 0) {
            return Result::UnsupportedSensor;
        }
    } else {
        if (request.cameraId != 1 || request.facing != abi::kFacingFront) {
            return Result::UnsupportedSensor;
        }
        if (memcmp(request.sensorName, abi::kFrontSensor,
                   abi::kSensorBytes) != 0) {
            return Result::UnsupportedSensor;
        }
    }
    if (request.width != abi::kWidth || request.height != abi::kHeight) {
        return Result::UnsupportedResolution;
    }
    if (request.format != abi::kRequestFormatProjectCandidate ||
        request.frameCount != abi::kFrameCount ||
        request.yStride != request.width ||
        request.yScanlines != request.height ||
        request.uvStride != request.width ||
        request.uvScanlines != request.height / 2) {
        return Result::InvalidRequest;
    }
    const uint64_t y_bytes =
            static_cast<uint64_t>(request.yStride) * request.yScanlines;
    const uint64_t uv_bytes =
            static_cast<uint64_t>(request.uvStride) * request.uvScanlines;
    const uint64_t frame_bytes = y_bytes + uv_bytes;
    const uint64_t total_bytes = frame_bytes * 4;
    const uint64_t maximum = 128ULL * 1024 * 1024;
    if (y_bytes == 0 || uv_bytes == 0 || total_bytes > maximum ||
        total_bytes > UINT32_MAX) {
        return Result::ResourceFailure;
    }
    if (request.outputMaxBytes < frame_bytes ||
        request.outputMaxBytes > frame_bytes * 2) {
        return Result::InvalidRequest;
    }
    if (memcmp(request.nativeModuleSha256, abi::kNativeModuleSha256,
               sizeof(abi::kNativeModuleSha256)) != 0) {
        return Result::UnknownAbi;
    }
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        if (request.exposureNs[i] == 0 || request.sensitivity[i] == 0) {
            return Result::InvalidRequest;
        }
    }
    if (request.exposureNs[abi::kFrameCount] != 0 ||
        request.sensitivity[abi::kFrameCount] != 0 ||
        request.aeCompIndex[abi::kFrameCount] != 0 ||
        request.aeLocked != 1 || request.awbLocked != 1 ||
        request.flashFired != 0 || request.rotation != 0) {
        return Result::InvalidRequest;
    }
    geometry->yBytes = static_cast<uint32_t>(y_bytes);
    geometry->uvBytes = static_cast<uint32_t>(uv_bytes);
    geometry->frameBytes = static_cast<uint32_t>(frame_bytes);
    geometry->totalBytes = static_cast<uint32_t>(total_bytes);
    return Result::Pass;
}

Result CalibrationPolicy::Resolve(const abi::RequestV1& request,
                                  Route route,
                                  CalibrationMode mode,
                                  char* path,
                                  size_t capacity,
                                  const CalibrationContext* evidence) {
    if (path == nullptr || capacity == 0) {
        return Result::InvalidRequest;
    }
    path[0] = '\0';
    if (route == Route::RearArcSoft) {
        if (mode == CalibrationMode::SensorPack) {
            if (memcmp(request.sensorName, abi::kRearSensor,
                       abi::kSensorBytes) != 0) {
                return Result::UnsupportedSensor;
            }
            if (!CopyPath(path, capacity, kRearPack)) {
                return Result::InvalidRequest;
            }
            return ResolveCalibration(kRearPack, kNoApprovedPin, evidence);
        }
        if (mode == CalibrationMode::Iso617Control) {
            if (!CopyPath(path, capacity, kIso617)) {
                return Result::InvalidRequest;
            }
            return ResolveCalibration(kIso617, kIso617Sha256, evidence);
        }
        return Result::InvalidRequest;
    }
    if (route == Route::FrontVisidon) {
        if (mode == CalibrationMode::NotApplicable) {
            return Result::Pass;
        }
        if (mode == CalibrationMode::SensorPack) {
            if (memcmp(request.sensorName, abi::kFrontSensor,
                       abi::kSensorBytes) != 0) {
                return Result::UnsupportedSensor;
            }
            if (!CopyPath(path, capacity, kFrontPack)) {
                return Result::InvalidRequest;
            }
            return ResolveCalibration(kFrontPack, kFrontPackSha256, evidence);
        }
        return Result::InvalidRequest;
    }
    return Result::UnknownAbi;
}

Result DispatchPolicy::Check(Route route,
                             bool abi_verified,
                             const char* selinux_context,
                             bool processing,
                             const char* approved_context) {
    if (route != Route::RearArcSoft && route != Route::FrontVisidon) {
        return Result::UnknownAbi;
    }
    if (!abi_verified) {
        return Result::UnknownAbi;
    }
    if (selinux_context == nullptr || selinux_context[0] == '\0') {
        return Result::WrongDomain;
    }
    if (!processing) {
        return Result::Pass;
    }
    if (approved_context == nullptr || approved_context[0] == '\0' ||
        strcmp(selinux_context, approved_context) != 0) {
        return Result::WrongDomain;
    }
    return Result::Pass;
}

Result FailurePolicy::Preserve(int32_t first_failure, int32_t release) {
    if (first_failure != 0 || release != 0) {
        return Result::VendorFailure;
    }
    return Result::Pass;
}

bool SupervisionPolicy::AllowsTeardownInFlight() {
    return false;
}

bool SupervisionPolicy::RequiresKillOnTimeout() {
    return true;
}

void LoaderLedger::RecordOpen(bool ok) {
    if (ok) {
        ++opened_;
    } else {
        ++failed_;
    }
}

void LoaderLedger::RecordClose(bool ok) {
    if (ok) {
        ++closed_;
    } else {
        ++failed_;
    }
}

uint32_t LoaderLedger::opened() const {
    return opened_;
}

uint32_t LoaderLedger::closed() const {
    return closed_;
}

int32_t LoaderLedger::outstanding() const {
    return static_cast<int32_t>(opened_) - static_cast<int32_t>(closed_);
}

bool LoaderLedger::Balanced() const {
    return failed_ == 0 && opened_ == closed_;
}

uint64_t MemoryBudget::RequiredBytes(Route route, const Geometry& geometry) {
    if (route == Route::FrontVisidon) {
        return kFrontWorstCaseBytes;
    }
    const uint64_t base = geometry.totalBytes;
    return base > kRearBudgetBytes ? base : kRearBudgetBytes;
}

Result MemoryBudget::Check(Route route,
                           const Geometry& geometry,
                           uint64_t available_bytes) {
    if (route != Route::RearArcSoft && route != Route::FrontVisidon) {
        return Result::UnknownAbi;
    }
    if (geometry.frameBytes == 0 || geometry.totalBytes == 0) {
        return Result::InvalidRequest;
    }
    const uint64_t required = RequiredBytes(route, geometry);
    if (required < geometry.totalBytes || available_bytes < required) {
        return Result::ResourceFailure;
    }
    return Result::Pass;
}

bool SyntheticFrames::AllocateBuffer(GuardedBuffer* buffer,
                                     size_t payload_bytes,
                                     size_t page_size,
                                     uint8_t canary) {
    if (buffer == nullptr || payload_bytes == 0 || page_size == 0 ||
        page_size > 65536) {
        return false;
    }
    *buffer = GuardedBuffer{};
    const size_t padded = payload_bytes > SIZE_MAX - kCanaryBytes ?
            SIZE_MAX : payload_bytes + kCanaryBytes;
    const size_t accessible = RoundUp(padded, page_size);
    if (accessible == 0 || accessible < padded ||
        accessible > SIZE_MAX - page_size * 2) {
        return false;
    }
    const size_t mapping_bytes = page_size + accessible + page_size;
    void* mapping = mmap(nullptr, mapping_bytes,
                         PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) {
        return false;
    }
    uint8_t* base = static_cast<uint8_t*>(mapping);
    if (mprotect(base, page_size, PROT_NONE) != 0 ||
        mprotect(base + page_size + accessible, page_size,
                 PROT_NONE) != 0) {
        munmap(mapping, mapping_bytes);
        return false;
    }
    buffer->mapping = mapping;
    buffer->mapping_bytes = mapping_bytes;
    buffer->data = base + page_size;
    buffer->payload_bytes = payload_bytes;
    buffer->accessible_bytes = accessible;
    buffer->page_size = page_size;
    buffer->canary = canary;
    memset(buffer->data, canary, accessible);
    return true;
}

bool SyntheticFrames::BufferIntact(const GuardedBuffer& buffer) {
    if (buffer.mapping == nullptr || buffer.data == nullptr ||
        buffer.payload_bytes == 0 || buffer.page_size == 0 ||
        buffer.accessible_bytes < buffer.payload_bytes + kCanaryBytes) {
        return false;
    }
    for (size_t i = buffer.payload_bytes;
         i < buffer.accessible_bytes; ++i) {
        if (buffer.data[i] != buffer.canary) {
            return false;
        }
    }
    return true;
}

void SyntheticFrames::ReleaseBuffer(GuardedBuffer* buffer) {
    if (buffer == nullptr) {
        return;
    }
    if (buffer->mapping != nullptr) {
        munmap(buffer->mapping, buffer->mapping_bytes);
    }
    *buffer = GuardedBuffer{};
}

SyntheticFrames::~SyntheticFrames() {
    Release();
}

Result SyntheticFrames::Allocate(const Geometry& geometry) {
    Release();
    const uint64_t plane_bytes =
            static_cast<uint64_t>(geometry.yBytes) + geometry.uvBytes;
    const uint64_t total_bytes =
            static_cast<uint64_t>(geometry.frameBytes) * kBufferCount;
    if (geometry.yBytes == 0 || geometry.uvBytes == 0 ||
        plane_bytes != geometry.frameBytes ||
        total_bytes != geometry.totalBytes ||
        total_bytes > UINT32_MAX) {
        return Result::InvalidRequest;
    }
    const long page_size_value = sysconf(_SC_PAGESIZE);
    if (page_size_value <= 0 || page_size_value > 65536) {
        return Result::ResourceFailure;
    }
    const size_t page_size = static_cast<size_t>(page_size_value);
    for (size_t i = 0; i < kBufferCount; ++i) {
        if (!AllocateBuffer(&buffers_[i], geometry.frameBytes,
                            page_size, static_cast<uint8_t>(0x5a + i))) {
            Release();
            return Result::ResourceFailure;
        }
    }
    geometry_ = geometry;
    seed_ = 0;
    allocated_ = true;
    prepared_ = false;
    return Result::Pass;
}

void SyntheticFrames::Release() {
    for (size_t i = 0; i < kBufferCount; ++i) {
        ReleaseBuffer(&buffers_[i]);
    }
    geometry_ = {};
    input_checksums_[0] = 0;
    input_checksums_[1] = 0;
    input_checksums_[2] = 0;
    output_checksum_ = 0;
    seed_ = 0;
    allocated_ = false;
    prepared_ = false;
}

Result SyntheticFrames::Prepare(uint32_t seed) {
    if (!allocated_) {
        return Result::ResourceFailure;
    }
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        FillFrame(buffers_[i].data, geometry_,
                  static_cast<uint32_t>(i), seed);
        input_checksums_[i] = Checksum(buffers_[i].data,
                                       geometry_.frameBytes);
    }
    memset(buffers_[abi::kFrameCount].data, kOutputPoison,
           geometry_.frameBytes);
    output_checksum_ = Checksum(buffers_[abi::kFrameCount].data,
                                geometry_.frameBytes);
    seed_ = seed;
    prepared_ = true;
    return CheckGuards();
}

Result SyntheticFrames::CheckGuards() const {
    if (!allocated_ || !prepared_) {
        return Result::ResourceFailure;
    }
    for (size_t i = 0; i < kBufferCount; ++i) {
        if (!BufferIntact(buffers_[i])) {
            return Result::Corruption;
        }
    }
    return Result::Pass;
}

Result SyntheticFrames::ObserveOutput(OutputObservation* observation) const {
    if (observation == nullptr || !allocated_ || !prepared_) {
        return Result::ResourceFailure;
    }
    *observation = OutputObservation{};
    observation->guards_intact = true;
    for (size_t i = 0; i < kBufferCount; ++i) {
        if (!BufferIntact(buffers_[i])) {
            observation->guards_intact = false;
        }
    }
    const uint8_t* output = buffers_[abi::kFrameCount].data;
    const size_t frame_bytes = geometry_.frameBytes;
    for (size_t i = 0; i < frame_bytes; ++i) {
        if (output[i] != kOutputPoison) {
            ++observation->changed_total;
            if (i < geometry_.yBytes) {
                ++observation->changed_y;
            } else {
                ++observation->changed_chroma;
            }
        }
    }
    observation->y_checksum = Checksum(output, geometry_.yBytes);
    observation->chroma_checksum =
            Checksum(output + geometry_.yBytes, geometry_.uvBytes);
    observation->output_checksum = Checksum(output, frame_bytes);
    observation->output_changed = observation->changed_total != 0;
    observation->equals_poison = observation->changed_total == 0;
    observation->inputs_intact = true;
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        observation->input_checksum[i] = input_checksums_[i];
        observation->input_checksum_post[i] =
                Checksum(buffers_[i].data, frame_bytes);
        if (observation->input_checksum_post[i] !=
            observation->input_checksum[i]) {
            observation->inputs_intact = false;
        }
        observation->equals_input[i] =
                memcmp(output, buffers_[i].data, frame_bytes) == 0;
    }
    const uint8_t* chroma = output + geometry_.yBytes;
    observation->chroma_asymmetric =
            HasExpectedVuPairs(chroma, geometry_.uvBytes);
    observation->y_tiles_total = static_cast<uint32_t>(kTileCount);
    observation->y_tiles_changed = 0;
    for (size_t tile = 0; tile < kTileCount; ++tile) {
        const size_t begin = geometry_.yBytes * tile / kTileCount;
        const size_t end = geometry_.yBytes * (tile + 1) / kTileCount;
        bool changed = false;
        for (size_t i = begin; i < end && !changed; ++i) {
            changed = output[i] != kOutputPoison;
        }
        if (changed) {
            ++observation->y_tiles_changed;
        }
    }
    return observation->guards_intact ?
            Result::Pass : Result::Corruption;
}

Result SyntheticFrames::ValidateOutput(OutputObservation* observation) const {
    OutputObservation local = {};
    OutputObservation* target =
            observation == nullptr ? &local : observation;
    const Result observed = ObserveOutput(target);
    if (observed != Result::Pass) {
        return observed;
    }
    if (!target->guards_intact) {
        return Result::Corruption;
    }
    if (!target->inputs_intact) {
        return Result::Corruption;
    }
    if (target->equals_poison || !target->output_changed ||
        target->changed_y <= geometry_.yBytes / 2 ||
        target->changed_chroma <= geometry_.uvBytes / 2 ||
        target->y_tiles_changed != target->y_tiles_total ||
        !target->chroma_asymmetric) {
        return Result::OutputUnproven;
    }
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        if (target->equals_input[i]) {
            return Result::OutputUnproven;
        }
    }
    return Result::Pass;
}

Result SyntheticFrames::BuildDescriptors(abi::Frame32* descriptors) const {
    if (descriptors == nullptr || !allocated_ || !prepared_) {
        return Result::ResourceFailure;
    }
    if (geometry_.yBytes != abi::kWidth * abi::kHeight ||
        geometry_.uvBytes != abi::kWidth * (abi::kHeight / 2) ||
        geometry_.frameBytes != abi::kWidth * abi::kHeight * 3 / 2) {
        return Result::InvalidRequest;
    }
    FormatMapping mapping = {};
    if (FormatPolicy::Resolve(FormatProfile::SelectorZero, &mapping) !=
        Result::Pass) {
        return Result::UnknownAbi;
    }
    memset(descriptors, 0, sizeof(abi::Frame32) * kBufferCount);
    for (size_t i = 0; i < kBufferCount; ++i) {
        abi::Frame32& frame = descriptors[i];
        abi::Address32 base = 0;
        abi::Address32 chroma = 0;
        if (!NarrowAddress(reinterpret_cast<uintptr_t>(buffers_[i].data),
                           &base) ||
            !NarrowAddress(reinterpret_cast<uintptr_t>(
                    buffers_[i].data + geometry_.yBytes), &chroma)) {
            return Result::ResourceFailure;
        }
        frame.y.data = base;
        frame.y.offset = 0;
        frame.y.stride = abi::kWidth;
        frame.y.scanlines = abi::kHeight;
        frame.y.width = abi::kWidth;
        frame.y.height = abi::kHeight;
        frame.y.bytes = geometry_.yBytes;
        frame.chroma.data = chroma;
        frame.chroma.offset = 0;
        frame.chroma.stride = abi::kWidth;
        frame.chroma.scanlines = abi::kHeight / 2;
        frame.chroma.width = abi::kWidth / 2;
        frame.chroma.height = abi::kHeight / 2;
        frame.chroma.bytes = geometry_.uvBytes;
        frame.base = base;
        frame.bytes = geometry_.frameBytes;
        frame.unknown40 = 0;
        frame.formatSelector = mapping.descriptorSelector;
    }
    return Result::Pass;
}

const Geometry& SyntheticFrames::GetGeometry() const {
    return geometry_;
}

const uint8_t* SyntheticFrames::InputData(size_t index) const {
    if (!allocated_ || index >= abi::kFrameCount) {
        return nullptr;
    }
    return buffers_[index].data;
}

uint8_t* SyntheticFrames::OutputData() {
    if (!allocated_) {
        return nullptr;
    }
    return buffers_[abi::kFrameCount].data;
}

const uint8_t* SyntheticFrames::OutputData() const {
    if (!allocated_) {
        return nullptr;
    }
    return buffers_[abi::kFrameCount].data;
}

uint32_t SyntheticFrames::InputChecksum(size_t index) const {
    return index < abi::kFrameCount ? input_checksums_[index] : 0;
}

uint32_t SyntheticFrames::OutputChecksum() const {
    return output_checksum_;
}

size_t SyntheticFrames::FrameBytes() const {
    return geometry_.frameBytes;
}

bool SyntheticFrames::NarrowAddress(uintptr_t address,
                                    abi::Address32* narrowed) {
    if (address == 0 || address > UINT32_MAX || narrowed == nullptr) {
        return false;
    }
    *narrowed = static_cast<abi::Address32>(address);
    return true;
}

uint32_t SyntheticFrames::Checksum(const uint8_t* data, size_t size) {
    uint32_t hash = 2166136261u;
    if (data == nullptr) {
        return 0;
    }
    for (size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

Result CollectResources(ResourceSnapshot* snapshot) {
    if (snapshot == nullptr) {
        return Result::InvalidRequest;
    }
    *snapshot = ResourceSnapshot{};
    const long rss_kb = ReadStatusValue("VmRSS:");
    const long hwm_kb = ReadStatusValue("VmHWM:");
    const long threads = ReadStatusValue("Threads:");
    if (rss_kb < 0 || hwm_kb < 0 || threads < 0) {
        return Result::ResourceFailure;
    }
    snapshot->rss_bytes = static_cast<uint64_t>(rss_kb) * 1024;
    snapshot->hwm_bytes = static_cast<uint64_t>(hwm_kb) * 1024;
    snapshot->threads = static_cast<uint32_t>(threads);
    if (!CountDirectoryEntries("/proc/self/fd", &snapshot->fds) ||
        !CountFileLines("/proc/self/maps", &snapshot->mappings)) {
        return Result::ResourceFailure;
    }
    snapshot->valid = true;
    return Result::Pass;
}

Result LifecycleAcceptance::Evaluate(const ResourceSnapshot& baseline,
                                     const ResourceSnapshot* warmup,
                                     const ResourceSnapshot* samples,
                                     size_t count,
                                     size_t expected_jobs,
                                     int64_t* final_drift) {
    if (final_drift != nullptr) {
        *final_drift = 0;
    }
    if (baseline.valid == false || warmup == nullptr ||
        warmup->valid == false || samples == nullptr ||
        expected_jobs != 100 || count != expected_jobs) {
        return Result::ResourceFailure;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!samples[i].valid) {
            return Result::ResourceFailure;
        }
        const int64_t thread_delta =
                static_cast<int64_t>(samples[i].threads) -
                static_cast<int64_t>(warmup->threads);
        if (thread_delta > kMaxThreadDelta ||
            thread_delta < -kMaxThreadDelta) {
            return Result::ResourceFailure;
        }
        if (samples[i].fds > warmup->fds ||
            samples[i].mappings > warmup->mappings) {
            return Result::ResourceFailure;
        }
    }
    const int64_t drift =
            static_cast<int64_t>(samples[count - 1].rss_bytes) -
            static_cast<int64_t>(warmup->rss_bytes);
    if (final_drift != nullptr) {
        *final_drift = drift;
    }
    if (drift >= kMaxRssDriftBytes || drift <= -kMaxRssDriftBytes) {
        return Result::ResourceFailure;
    }
    return Result::Pass;
}

const char* ResultName(Result result) {
    switch (result) {
        case Result::Pass: return "pass";
        case Result::InvalidRequest: return "invalid_request";
        case Result::UnsupportedResolution: return "unsupported_resolution";
        case Result::UnsupportedSensor: return "unsupported_sensor";
        case Result::UnknownAbi: return "unknown_abi";
        case Result::MissingCalibration: return "missing_calibration";
        case Result::CalibrationMismatch: return "calibration_mismatch";
        case Result::WrongDomain: return "wrong_domain";
        case Result::SymbolMismatch: return "symbol_mismatch";
        case Result::VendorFailure: return "vendor_failure";
        case Result::OutputUnproven: return "output_unproven";
        case Result::Corruption: return "corruption";
        case Result::Timeout: return "timeout";
        case Result::ResourceFailure: return "resource_failure";
        case Result::EvidenceMissing: return "evidence_missing";
    }
    return "unknown";
}

const char* RouteName(Route route) {
    switch (route) {
        case Route::RearArcSoft: return "rear_arcsoft";
        case Route::FrontVisidon: return "front_visidon";
    }
    return "unknown";
}

const char* CalibrationModeName(CalibrationMode mode) {
    switch (mode) {
        case CalibrationMode::SensorPack: return "sensor_pack";
        case CalibrationMode::Iso617Control: return "iso617_control";
        case CalibrationMode::NotApplicable: return "not_applicable";
    }
    return "unknown";
}

}  // namespace hdr
}  // namespace opcamera
