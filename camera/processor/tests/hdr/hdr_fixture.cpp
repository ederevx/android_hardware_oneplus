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

#include "hdr_fixture.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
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
constexpr uint64_t kMaxCalibrationFileBytes = kMaxCalibrationBytes;
constexpr size_t kTileCount = 16;

constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

uint32_t RotateRight(uint32_t value, uint32_t bits) {
    return (value >> bits) | (value << (32 - bits));
}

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

Result ValidateCalibrationEvidence(const CalibrationFileEvidence& evidence,
                                    const uint8_t expected[32]) {
    if (!evidence.exists) {
        return Result::MissingCalibration;
    }
    if (!evidence.readable || !evidence.regular || evidence.size == 0 ||
        evidence.size > kMaxCalibrationFileBytes) {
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
    return ValidateCalibrationEvidence(evidence, expected);
}

uint32_t CountExpectedUvPairs(const uint8_t* data, size_t size) {
    if (data == nullptr || size < 2 || (size & 1u) != 0) {
        return 0;
    }
    uint32_t pairs = 0;
    for (size_t i = 0; i < size; i += 2) {
        const uint8_t u = data[i];
        const uint8_t v = data[i + 1];
        if (v >= 176 && v <= 239 && u >= 64 && u <= 127) {
            ++pairs;
        }
    }
    return pairs;
}

uint32_t CountExpectedVuPairs(const uint8_t* data, size_t size) {
    if (data == nullptr || size < 2 || (size & 1u) != 0) {
        return 0;
    }
    uint32_t pairs = 0;
    for (size_t i = 0; i < size; i += 2) {
        const uint8_t v = data[i];
        const uint8_t u = data[i + 1];
        if (v >= 176 && v <= 239 && u >= 64 && u <= 127) {
            ++pairs;
        }
    }
    return pairs;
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

void Sha256Init(Sha256Context* context) {
    if (context == nullptr) {
        return;
    }
    context->state[0] = 0x6a09e667u;
    context->state[1] = 0xbb67ae85u;
    context->state[2] = 0x3c6ef372u;
    context->state[3] = 0xa54ff53au;
    context->state[4] = 0x510e527fu;
    context->state[5] = 0x9b05688cu;
    context->state[6] = 0x1f83d9abu;
    context->state[7] = 0x5be0cd19u;
    context->total = 0;
    context->used = 0;
}

namespace {

void Sha256Transform(Sha256Context* context, const uint8_t block[64]) {
    uint32_t words[64];
    for (size_t i = 0; i < 16; ++i) {
        words[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (size_t i = 16; i < 64; ++i) {
        const uint32_t s0 = RotateRight(words[i - 15], 7) ^
                            RotateRight(words[i - 15], 18) ^
                            (words[i - 15] >> 3);
        const uint32_t s1 = RotateRight(words[i - 2], 17) ^
                            RotateRight(words[i - 2], 19) ^
                            (words[i - 2] >> 10);
        words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    uint32_t a = context->state[0];
    uint32_t b = context->state[1];
    uint32_t c = context->state[2];
    uint32_t d = context->state[3];
    uint32_t e = context->state[4];
    uint32_t f = context->state[5];
    uint32_t g = context->state[6];
    uint32_t h = context->state[7];
    for (size_t i = 0; i < 64; ++i) {
        const uint32_t s1 = RotateRight(e, 6) ^
                            RotateRight(e, 11) ^
                            RotateRight(e, 25);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t temp1 = h + s1 + ch + kSha256K[i] + words[i];
        const uint32_t s0 = RotateRight(a, 2) ^
                            RotateRight(a, 13) ^
                            RotateRight(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    context->state[0] += a;
    context->state[1] += b;
    context->state[2] += c;
    context->state[3] += d;
    context->state[4] += e;
    context->state[5] += f;
    context->state[6] += g;
    context->state[7] += h;
}

}  // namespace

void Sha256Update(Sha256Context* context,
                  const uint8_t* data,
                  size_t size) {
    if (context == nullptr || (data == nullptr && size != 0)) {
        return;
    }
    context->total += size;
    while (size > 0) {
        const size_t chunk = size < 64 - context->used ?
                size : 64 - context->used;
        memcpy(context->buffer + context->used, data, chunk);
        context->used += chunk;
        data += chunk;
        size -= chunk;
        if (context->used == 64) {
            Sha256Transform(context, context->buffer);
            context->used = 0;
        }
    }
}

void Sha256Final(Sha256Context* context, uint8_t out[32]) {
    if (context == nullptr || out == nullptr) {
        return;
    }
    const uint64_t bits = context->total * 8;
    const uint8_t pad = 0x80;
    Sha256Update(context, &pad, 1);
    const uint8_t zero = 0;
    while (context->used != 56) {
        Sha256Update(context, &zero, 1);
    }
    uint8_t length[8];
    for (size_t i = 0; i < 8; ++i) {
        length[i] = static_cast<uint8_t>(bits >> (56 - i * 8));
    }
    Sha256Update(context, length, 8);
    for (size_t i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<uint8_t>(context->state[i] >> 24);
        out[i * 4 + 1] = static_cast<uint8_t>(context->state[i] >> 16);
        out[i * 4 + 2] = static_cast<uint8_t>(context->state[i] >> 8);
        out[i * 4 + 3] = static_cast<uint8_t>(context->state[i]);
    }
}

void Sha256Digest(const uint8_t* data, size_t size, uint8_t out[32]) {
    Sha256Context context;
    Sha256Init(&context);
    Sha256Update(&context, data, size);
    Sha256Final(&context, out);
}

bool FormatJsonString(const char* value, char* out, size_t capacity) {
    if (value == nullptr || out == nullptr || capacity == 0) {
        return false;
    }
    size_t position = 0;
    auto append = [&](char c) -> bool {
        if (position + 1 >= capacity) {
            return false;
        }
        out[position++] = c;
        return true;
    };
    if (!append('"')) {
        return false;
    }
    for (size_t i = 0; value[i] != '\0'; ++i) {
        const unsigned char c = static_cast<unsigned char>(value[i]);
        if (c == '"') {
            if (!append('\\') || !append('"')) return false;
        } else if (c == '\\') {
            if (!append('\\') || !append('\\')) return false;
        } else if (c < 0x20) {
            static const char kHex[] = "0123456789abcdef";
            if (!append('\\') || !append('u') ||
                !append('0') || !append('0') ||
                !append(kHex[(c >> 4) & 0xf]) ||
                !append(kHex[c & 0xf])) {
                return false;
            }
        } else if (!append(static_cast<char>(c))) {
            return false;
        }
    }
    if (!append('"')) {
        return false;
    }
    out[position] = '\0';
    return true;
}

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

Result CalibrationPolicy::ValidateWorkerCalibration(Route route,
                                                    CalibrationMode mode) {
    if (route == Route::RearArcSoft &&
        mode != CalibrationMode::Iso617Control) {
        // Nonzero rear worker ISO enters sensor-pack handling; the pinned raw
        // ISO617 fallback is not a qualified sensor pack.
        return Result::CalibrationMismatch;
    }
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
            if (evidence == nullptr || evidence->probe == nullptr) {
                return Result::EvidenceMissing;
            }
            if (!CopyPath(path, capacity, kRearPack)) {
                return Result::InvalidRequest;
            }
            CalibrationFileEvidence pack = {};
            if (!evidence->probe(evidence->ctx, path, &pack)) {
                return Result::MissingCalibration;
            }
            if (!pack.exists) {
                // The stock ArcSoft path retries iso617 when the per-sensor
                // pack cannot be opened; the pinned stock control is the
                // verified fallback, never an invented pack.
                if (!CopyPath(path, capacity, kIso617)) {
                    return Result::InvalidRequest;
                }
                return ResolveCalibration(kIso617, kIso617Sha256, evidence);
            }
            return ValidateCalibrationEvidence(pack, kNoApprovedPin);
        }
        if (mode == CalibrationMode::Iso617Control) {
            if (memcmp(request.sensorName, abi::kRearSensor,
                       abi::kSensorBytes) != 0) {
                return Result::UnsupportedSensor;
            }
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

Result CheckVendorGate(Route route,
                       bool abi_verified,
                       bool processing,
                       const EnvironmentState& environment,
                       const char* approved_context) {
    if (processing && !abi_verified) {
        return Result::UnknownAbi;
    }
    if (!environment.control_prop_readable ||
        !environment.props_readable) {
        return Result::EvidenceMissing;
    }
    if (!environment.props_disabled) {
        return Result::EvidenceMissing;
    }
    if (processing && !environment.context_ok) {
        return Result::WrongDomain;
    }
    if (processing && environment.context[0] == '\0') {
        return Result::WrongDomain;
    }
    return DispatchPolicy::Check(route, abi_verified, environment.context,
                                 processing, approved_context);
}

void CompletionPolicy::RecordThreadBaseline(CompletionEvidence* evidence,
                                             bool restored) {
    if (evidence == nullptr) {
        return;
    }
    // Thread-count convergence is a diagnostic signal only. It cannot be
    // promoted into worker quiescence or ownership release without independent
    // release-semantics evidence.
    evidence->thread_baseline_restored = restored;
}

bool CompletionPolicy::MayInspectBuffers(const CompletionEvidence& evidence) {
    return evidence.call_returned && evidence.worker_quiescent &&
           evidence.ownership_released;
}

Result CompletionPolicy::Check(const CompletionEvidence& evidence) {
    if (!evidence.call_returned || !evidence.processing_succeeded ||
        !evidence.worker_quiescent || !evidence.ownership_released) {
        return Result::EvidenceMissing;
    }
    return Result::Pass;
}

Result LifecyclePolicy::AfterJob(const CompletionEvidence& evidence,
                                 bool* may_reuse) {
    if (may_reuse == nullptr) {
        return Result::InvalidRequest;
    }
    *may_reuse = false;
    const Result completion = CompletionPolicy::Check(evidence);
    if (completion != Result::Pass) {
        return completion;
    }
    *may_reuse = true;
    return Result::Pass;
}

Result LifecyclePolicy::FinalResult(const ResourceEvidence& resources,
                                    bool completion_ok,
                                    uint32_t completed_jobs,
                                    uint32_t expected_jobs) {
    const ResourceState states[] = {
        resources.loader_balanced,
        resources.module_released,
        resources.context_released,
        resources.gpu_handles_released,
        resources.per_job_buffers_released,
        resources.runtime_sampling_passed,
    };
    bool failed = false;
    for (ResourceState state : states) {
        if (state == ResourceState::Fail) {
            failed = true;
        }
    }
    if (failed) {
        return Result::ResourceFailure;
    }
    if (!completion_ok || completed_jobs != expected_jobs ||
        resources.runtime_sampling_passed != ResourceState::Pass) {
        return Result::EvidenceMissing;
    }
    return Result::Pass;
}

void VisidonDefaultsPolicy::Observe(
        const abi::VdConfig32& config,
        VisidonDefaultsObservation* observation) {
    if (observation == nullptr) {
        return;
    }
    uint32_t write_mask = 0;
    for (size_t i = 0; i < 15; ++i) {
        if (config.words[i] != kSentinel) {
            write_mask |= 1u << i;
        }
    }
    observation->write_mask = write_mask;
    observation->unresolved_mask = (~write_mask) & 0x7fffu;
}

Result VisidonDefaultsPolicy::Validate(
        const abi::VdConfig32& config,
        uint32_t width,
        uint32_t height,
        uint32_t frame_count,
        const VisidonDefaultsObservation& observation) {
    if (observation.write_mask != kExpectedWriteMask ||
        observation.unresolved_mask != kExpectedUnresolvedMask) {
        return Result::EvidenceMissing;
    }
    if (config.words[0] != 8 || config.words[1] != width ||
        config.words[2] != height || config.words[5] != frame_count) {
        return Result::EvidenceMissing;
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
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        if (!AllocateBuffer(&work_[i], geometry.frameBytes,
                            page_size, static_cast<uint8_t>(0x70 + i))) {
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
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        ReleaseBuffer(&work_[i]);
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
        memcpy(work_[i].data, buffers_[i].data, geometry_.frameBytes);
        input_checksums_[i] = Checksum(buffers_[i].data,
                                       geometry_.frameBytes);
        const size_t chunks = geometry_.frameBytes / kInputChunkBytes;
        for (size_t chunk = 0; chunk < chunks && chunk < kMaxInputChunks;
             ++chunk) {
            input_chunk_checksums_[i][chunk] = Checksum(
                    buffers_[i].data + chunk * kInputChunkBytes,
                    kInputChunkBytes);
        }
    }
    memset(buffers_[abi::kFrameCount].data, kOutputPoison,
           geometry_.frameBytes);
    output_checksum_ = Checksum(buffers_[abi::kFrameCount].data,
                                geometry_.frameBytes);
    seed_ = seed;
    prepared_ = true;
    return CheckGuards();
}

Result SyntheticFrames::PerturbExposure(uint32_t seed) {
    if (!allocated_ || !prepared_) {
        return Result::ResourceFailure;
    }
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        if (i == 1) {
            continue;
        }
        FillFrame(buffers_[i].data, geometry_,
                  static_cast<uint32_t>(i), seed);
        memcpy(work_[i].data, buffers_[i].data, geometry_.frameBytes);
        input_checksums_[i] = Checksum(buffers_[i].data,
                                       geometry_.frameBytes);
    }
    seed_ = seed;
    return CheckGuards();
}

Result SyntheticFrames::QuarantineBuffers() {
    if (!allocated_) {
        return Result::InvalidRequest;
    }
    for (size_t i = 0; i < kBufferCount; ++i) {
        GuardedBuffer& buffer = buffers_[i];
        if (buffer.data == nullptr || buffer.accessible_bytes == 0 ||
            mprotect(buffer.data, buffer.accessible_bytes, PROT_NONE) != 0) {
            RestoreBuffers();
            return Result::ResourceFailure;
        }
    }
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        GuardedBuffer& buffer = work_[i];
        if (buffer.data == nullptr || buffer.accessible_bytes == 0 ||
            mprotect(buffer.data, buffer.accessible_bytes, PROT_NONE) != 0) {
            RestoreBuffers();
            return Result::ResourceFailure;
        }
    }
    return Result::Pass;
}

Result SyntheticFrames::RestoreBuffers() {
    if (!allocated_) {
        return Result::InvalidRequest;
    }
    bool ok = true;
    for (size_t i = 0; i < kBufferCount; ++i) {
        GuardedBuffer& buffer = buffers_[i];
        if (buffer.data == nullptr || buffer.accessible_bytes == 0 ||
            mprotect(buffer.data, buffer.accessible_bytes,
                     PROT_READ | PROT_WRITE) != 0) {
            ok = false;
        }
    }
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        GuardedBuffer& buffer = work_[i];
        if (buffer.data == nullptr || buffer.accessible_bytes == 0 ||
            mprotect(buffer.data, buffer.accessible_bytes,
                     PROT_READ | PROT_WRITE) != 0) {
            ok = false;
        }
    }
    return ok ? Result::Pass : Result::ResourceFailure;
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
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        if (!BufferIntact(work_[i])) {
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
    observation->processing_stage_confirmed = false;
    observation->guards_intact = true;
    for (size_t i = 0; i < kBufferCount; ++i) {
        if (!BufferIntact(buffers_[i])) {
            observation->guards_intact = false;
        }
    }
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        if (!BufferIntact(work_[i])) {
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
    const size_t chunks = frame_bytes / kInputChunkBytes;
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        observation->input_checksum[i] = input_checksums_[i];
        observation->input_checksum_post[i] =
                Checksum(buffers_[i].data, frame_bytes);
        if (observation->input_checksum_post[i] !=
            observation->input_checksum[i]) {
            observation->inputs_intact = false;
        }
        observation->input_changed_chunks[i] = 0;
        observation->input_first_changed_chunk[i] = 0;
        for (size_t chunk = 0; chunk < chunks &&
                                chunk < kMaxInputChunks; ++chunk) {
            const uint32_t digest = Checksum(
                    buffers_[i].data + chunk * kInputChunkBytes,
                    kInputChunkBytes);
            if (digest != input_chunk_checksums_[i][chunk]) {
                if (observation->input_changed_chunks[i] == 0) {
                    observation->input_first_changed_chunk[i] =
                            static_cast<uint32_t>(chunk);
                }
                ++observation->input_changed_chunks[i];
            }
        }
        observation->equals_input[i] =
                memcmp(output, buffers_[i].data, frame_bytes) == 0;
        uint64_t differences = 0;
        for (size_t byte = 0; byte < frame_bytes; ++byte) {
            if (output[byte] != buffers_[i].data[byte]) {
                ++differences;
            }
        }
        observation->changed_from_input[i] = differences;
    }
    const uint8_t* chroma = output + geometry_.yBytes;
    observation->chroma_pairs_total =
            static_cast<uint32_t>(geometry_.uvBytes / 2);
    observation->expected_vu_pairs =
            CountExpectedVuPairs(chroma, geometry_.uvBytes);
    observation->expected_uv_pairs =
            CountExpectedUvPairs(chroma, geometry_.uvBytes);
    observation->chroma_asymmetric =
            observation->expected_vu_pairs >=
                    observation->chroma_pairs_total / 20 &&
            observation->expected_vu_pairs > observation->expected_uv_pairs;
    // ArcSoft/Visidon HDR tone mapping changes chroma values, so only a
    // fraction of output pairs match the exact synthetic input ranges even
    // when the output is correct NV21 (VU) interleaved. Require a clear VU
    // orientation with enough matching pairs; swapped or planar layouts fail
    // this check. Keep the required fraction low because tone mapping and
    // synthetic exposure seeds shift chroma substantially.
    observation->chroma_layout_valid = observation->chroma_asymmetric;
    const uint64_t minimum_difference = frame_bytes / 16;
    observation->reference_copy_rejected = true;
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        if (observation->equals_input[i] ||
            observation->changed_from_input[i] <= minimum_difference) {
            observation->reference_copy_rejected = false;
        }
    }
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
    observation->coverage_valid =
            observation->changed_y > geometry_.yBytes * 3 / 4 &&
            observation->changed_chroma > geometry_.uvBytes * 3 / 4 &&
            observation->y_tiles_changed == observation->y_tiles_total;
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
        !target->coverage_valid || !target->chroma_layout_valid ||
        !target->reference_copy_rejected) {
        return Result::OutputUnproven;
    }
    return Result::Pass;
}

bool OutputValidationPolicy::ProcessingConfirmed(
        const OutputObservation& observation) {
    return observation.processing_stage_confirmed;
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
        // Input descriptors point at guarded working copies; the output
        // descriptor retains the dedicated output buffer.
        uint8_t* bytes = i < abi::kFrameCount ? work_[i].data :
                                                buffers_[i].data;
        if (!NarrowAddress(reinterpret_cast<uintptr_t>(bytes),
                           &base) ||
            !NarrowAddress(reinterpret_cast<uintptr_t>(
                    bytes + geometry_.yBytes), &chroma)) {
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

const uint8_t* SyntheticFrames::WorkingInputData(size_t index) const {
    if (!allocated_ || !prepared_ || index >= abi::kFrameCount) {
        return nullptr;
    }
    return work_[index].data;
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

uint64_t MonotonicMs() {
    timespec now = {};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(now.tv_sec) * 1000ULL +
           static_cast<uint64_t>(now.tv_nsec) / 1000000ULL;
}

Result WaitForThreadBaseline(uint32_t baseline_threads,
                             uint32_t timeout_ms,
                             uint32_t* final_threads) {
    if (final_threads == nullptr) {
        return Result::InvalidRequest;
    }
    *final_threads = 0;
    const uint64_t start_ms = MonotonicMs();
    for (;;) {
        const long threads = ReadStatusValue("Threads:");
        if (threads < 0) {
            return Result::ResourceFailure;
        }
        *final_threads = static_cast<uint32_t>(threads);
        if (*final_threads <= baseline_threads) {
            return Result::Pass;
        }
        if (MonotonicMs() - start_ms >= timeout_ms) {
            return Result::EvidenceMissing;
        }
        usleep(5000);
    }
}

bool ScanTasks(uint32_t* count, bool* named_worker) {
    if (count == nullptr || named_worker == nullptr) {
        return false;
    }
    *count = 0;
    *named_worker = false;
    DIR* directory = opendir("/proc/self/task");
    if (directory == nullptr) {
        return false;
    }
    struct dirent* entry = nullptr;
    while ((entry = readdir(directory)) != nullptr) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        ++(*count);
        char path[512] = {};
        snprintf(path, sizeof(path), "/proc/self/task/%s/comm",
                 entry->d_name);
        FILE* comm = fopen(path, "r");
        if (comm == nullptr) {
            continue;
        }
        char name[64] = {};
        if (fgets(name, sizeof(name), comm) != nullptr) {
            const size_t length = strlen(name);
            if (length > 0 && name[length - 1] == '\n') {
                name[length - 1] = '\0';
            }
            if (strcmp(name, "op_hdr") == 0 ||
                strcmp(name, "op_vdhdr") == 0) {
                *named_worker = true;
            }
        }
        fclose(comm);
    }
    closedir(directory);
    return true;
}

Result ProbeWorkerQuiescence(uint32_t baseline_threads,
                             uint32_t hold_ms,
                             WorkerQuiescenceObservation* observation) {
    if (observation == nullptr) {
        return Result::InvalidRequest;
    }
    *observation = WorkerQuiescenceObservation{};
    const uint64_t start_ms = MonotonicMs();
    const uint64_t deadline_ms = start_ms + static_cast<uint64_t>(hold_ms) +
            5000ULL;
    uint64_t stable_since_ms = 0;
    bool stable = false;
    for (;;) {
        uint32_t threads = 0;
        bool named = false;
        if (!ScanTasks(&threads, &named)) {
            return Result::ResourceFailure;
        }
        if (threads > observation->max_threads) {
            observation->max_threads = threads;
        }
        const bool ok = !named && threads <= baseline_threads;
        const uint64_t now_ms = MonotonicMs();
        if (ok) {
            if (!stable) {
                stable = true;
                stable_since_ms = now_ms;
            }
            if (now_ms - stable_since_ms >= hold_ms) {
                observation->named_workers_absent = true;
                observation->baseline_restored = true;
                observation->sustained = true;
                return Result::Pass;
            }
        } else {
            stable = false;
            observation->named_workers_absent = !named;
            observation->baseline_restored = threads <= baseline_threads;
        }
        if (now_ms >= deadline_ms) {
            return Result::EvidenceMissing;
        }
        usleep(20000);
    }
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
