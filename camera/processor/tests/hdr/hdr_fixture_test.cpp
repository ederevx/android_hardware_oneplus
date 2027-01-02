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
#include "hdr_vendor.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

using namespace opcamera::hdr;

int g_passed = 0;
int g_failed = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);      \
            return false;                                                    \
        }                                                                    \
    } while (0)

constexpr uint32_t kFullFrameBytes =
        static_cast<uint32_t>(abi::kWidth) * abi::kHeight * 3 / 2;

abi::RequestV1 MakeRequest(Route route) {
    abi::RequestV1 request = {};
    request.size = sizeof(request);
    request.version = abi::kVersion;
    request.cameraId = route == Route::RearArcSoft ? 0 : 1;
    request.facing = route == Route::RearArcSoft ?
            abi::kFacingBack : abi::kFacingFront;
    request.width = abi::kWidth;
    request.height = abi::kHeight;
    request.format = abi::kRequestFormatProjectCandidate;
    request.yStride = abi::kWidth;
    request.yScanlines = abi::kHeight;
    request.uvStride = abi::kWidth;
    request.uvScanlines = abi::kHeight / 2;
    request.frameCount = abi::kFrameCount;
    request.exposureNs[0] = 1000000;
    request.exposureNs[1] = 4000000;
    request.exposureNs[2] = 16000000;
    request.sensitivity[0] = 100;
    request.sensitivity[1] = 400;
    request.sensitivity[2] = 1600;
    request.aeCompIndex[0] = -2;
    request.aeCompIndex[1] = 0;
    request.aeCompIndex[2] = 2;
    request.aeLocked = 1;
    request.awbLocked = 1;
    request.flashFired = 0;
    request.rotation = 0;
    request.outputMaxBytes = kFullFrameBytes;
    memcpy(request.sensorName,
           route == Route::RearArcSoft ?
                   abi::kRearSensor : abi::kFrontSensor,
           abi::kSensorBytes);
    memcpy(request.nativeModuleSha256, abi::kNativeModuleSha256,
           sizeof(request.nativeModuleSha256));
    request.reserved = 0;
    return request;
}

Geometry SmallGeometry() {
    Geometry geometry = {};
    geometry.yBytes = 3072;
    geometry.uvBytes = 1536;
    geometry.frameBytes = 4608;
    geometry.totalBytes = 4608 * 4;
    return geometry;
}

Geometry FullGeometry() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    if (RequestValidator::Validate(request, Route::RearArcSoft,
                                   &geometry) != Result::Pass) {
        return Geometry{};
    }
    return geometry;
}

struct FakeCalibration {
    bool exists = false;
    bool readable = false;
    bool regular = false;
    uint64_t size = 0;
    uint64_t inode = 0;
    uint64_t device = 0;
    uint8_t digest[32] = {};
    bool split_iso617 = false;
    bool iso617_exists = false;
    bool iso617_readable = false;
    bool iso617_regular = false;
    uint64_t iso617_size = 0;
    uint8_t iso617_digest[32] = {};
    int probes = 0;
    char last_path[128] = {};
};

bool FakeProbe(void* ctx, const char* path,
               CalibrationFileEvidence* evidence) {
    FakeCalibration* fake = static_cast<FakeCalibration*>(ctx);
    if (fake == nullptr || evidence == nullptr || path == nullptr) {
        return false;
    }
    ++fake->probes;
    snprintf(fake->last_path, sizeof(fake->last_path), "%s", path);
    memset(evidence, 0, sizeof(*evidence));
    const bool iso617 = fake->split_iso617 &&
            strstr(path, "iso617") != nullptr;
    evidence->exists = iso617 ? fake->iso617_exists : fake->exists;
    evidence->readable = iso617 ? fake->iso617_readable : fake->readable;
    evidence->regular = iso617 ? fake->iso617_regular : fake->regular;
    evidence->size = iso617 ? fake->iso617_size : fake->size;
    evidence->inode = fake->inode;
    evidence->device = fake->device;
    memcpy(evidence->sha256,
           iso617 ? fake->iso617_digest : fake->digest,
           sizeof(evidence->sha256));
    return true;
}

CalibrationContext MakeContext(FakeCalibration* fake) {
    CalibrationContext context = {FakeProbe, fake};
    return context;
}

void FillSamples(ResourceSnapshot samples[100],
                 uint64_t rss, uint32_t threads,
                 uint32_t fds, uint32_t mappings) {
    for (size_t i = 0; i < 100; ++i) {
        samples[i].rss_bytes = rss;
        samples[i].hwm_bytes = rss;
        samples[i].threads = threads;
        samples[i].fds = fds;
        samples[i].mappings = mappings;
        samples[i].valid = true;
    }
}

bool AbiLayoutsMatchObservedOffsets() {
    CHECK(sizeof(abi::Plane32) == 0x1c);
    CHECK(sizeof(abi::Frame32) == 0x48);
    CHECK(sizeof(abi::JobPrefix32) == 0xacf8);
    CHECK(sizeof(abi::VdMessage32) == 0xb4);
    CHECK(sizeof(abi::ArcMessage32) == 0xabe4);
    CHECK(sizeof(abi::RequestV1) == 176);
    CHECK(offsetof(abi::RequestV1, sensorName) == 132);
    CHECK(offsetof(abi::ArcMessage32, metadata) == 0xbc);
    return true;
}

bool RequestSizeAndVersionAreRequired() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::Pass);
    request.size = 0;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::InvalidRequest);
    request = MakeRequest(Route::RearArcSoft);
    request.version = abi::kVersion + 1;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::InvalidRequest);
    return true;
}

bool UnknownBlobHashRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    request.nativeModuleSha256[0] ^= 0x01;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::UnknownAbi);
    return true;
}

bool SensorExactlyEightBytes() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    CHECK(memcmp(request.sensorName, abi::kRearSensor, 8) == 0);
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::Pass);
    return true;
}

bool UnterminatedSensorRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    memset(request.sensorName, 0, sizeof(request.sensorName));
    memcpy(request.sensorName, "imx398X", 7);
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::UnsupportedSensor);
    return true;
}

bool SensorWithTrailingGarbageRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    memset(request.sensorName, 0, sizeof(request.sensorName));
    memcpy(request.sensorName, "imx398", 6);
    request.sensorName[7] = 'X';
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::UnsupportedSensor);
    return true;
}

bool RearFrontSensorMismatchRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    memcpy(request.sensorName, abi::kFrontSensor, 8);
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::UnsupportedSensor);
    return true;
}

bool UnknownSensorRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    memset(request.sensorName, 0, sizeof(request.sensorName));
    memcpy(request.sensorName, "ov13855", 7);
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::UnsupportedSensor);
    return true;
}

bool UnknownFormatSelectorRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    request.format = abi::kRequestFormatProjectCandidate + 1;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::InvalidRequest);
    return true;
}

bool FormatProfileMappingIsSeparate() {
    FormatMapping zero = {};
    FormatMapping one = {};
    CHECK(FormatPolicy::Resolve(FormatProfile::SelectorZero, &zero) ==
          Result::Pass);
    CHECK(FormatPolicy::Resolve(FormatProfile::SelectorOne, &one) ==
          Result::Pass);
    CHECK(zero.descriptorSelector == abi::kDescriptorSelectorZero);
    CHECK(zero.arcFormat == abi::kArcFormatSelectorZero);
    CHECK(one.descriptorSelector == abi::kDescriptorSelectorOne);
    CHECK(one.arcFormat == abi::kArcFormatSelectorOne);
    CHECK(zero.arcFormat != abi::kRequestFormatProjectCandidate);
    CHECK(zero.descriptorSelector != abi::kRequestFormatProjectCandidate);
    CHECK(FormatPolicy::Resolve(static_cast<FormatProfile>(7), &zero) ==
          Result::UnknownAbi);
    return true;
}

bool WrongFrameOrderRejected() {
    size_t rear[abi::kFrameCount] = {};
    size_t front[abi::kFrameCount] = {};
    CHECK(FrameOrder::DescriptorOrder(Route::RearArcSoft, rear) ==
          Result::Pass);
    CHECK(rear[0] == 0 && rear[1] == 2 && rear[2] == 1);
    CHECK(FrameOrder::DescriptorOrder(Route::FrontVisidon, front) ==
          Result::Pass);
    CHECK(front[0] == 0 && front[1] == 1 && front[2] == 2);
    CHECK(!(rear[1] == 1 && rear[2] == 2));
    CHECK(FrameOrder::DescriptorOrder(static_cast<Route>(9), rear) ==
          Result::UnknownAbi);
    return true;
}

bool FullResolutionGeometryAccepted() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::FrontVisidon);
    CHECK(RequestValidator::Validate(request, Route::FrontVisidon,
                                     &geometry) == Result::Pass);
    CHECK(geometry.yBytes == 15925248);
    CHECK(geometry.uvBytes == 7962624);
    CHECK(geometry.frameBytes == 23887872);
    CHECK(geometry.totalBytes == 95551488);
    return true;
}

bool UhdGeometryRejectedBeforeAllocation() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    request.width = 3840;
    request.height = 2160;
    request.yStride = 3840;
    request.yScanlines = 2160;
    request.uvStride = 3840;
    request.uvScanlines = 1080;
    request.outputMaxBytes = 3840u * 2160u * 3 / 2;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) ==
          Result::UnsupportedResolution);
    CHECK(geometry.frameBytes == 0 && geometry.totalBytes == 0);
    return true;
}

bool OddGeometryRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    request.width = 4607;
    request.yStride = 4607;
    request.uvStride = 4607;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) ==
          Result::UnsupportedResolution);
    return true;
}

bool StrideUnderflowRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    request.yStride = 4607;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::InvalidRequest);
    return true;
}

bool ScanlineUnderflowRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    request.yScanlines = 3455;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::InvalidRequest);
    return true;
}

bool SizeOverflowRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    request.outputMaxBytes = UINT32_MAX;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::InvalidRequest);
    return true;
}

bool ShortOutputRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    request.outputMaxBytes = kFullFrameBytes - 1;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::InvalidRequest);
    return true;
}

bool WrongFrameCountRejected() {
    Geometry geometry = {};
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    request.frameCount = 2;
    CHECK(RequestValidator::Validate(request, Route::RearArcSoft,
                                     &geometry) == Result::InvalidRequest);
    return true;
}

bool AddressNarrowingRejected() {
    abi::Address32 value = 0;
    CHECK(!SyntheticFrames::NarrowAddress(0x100000000ULL, &value));
    CHECK(!SyntheticFrames::NarrowAddress(0, &value));
    CHECK(SyntheticFrames::NarrowAddress(0x1234, &value));
    CHECK(value == 0x1234);
    return true;
}

bool FrameSpansDoNotOverlap() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    const uint8_t* data[4] = {};
    data[0] = frames.InputData(0);
    data[1] = frames.InputData(1);
    data[2] = frames.InputData(2);
    data[3] = frames.OutputData();
    const size_t frame_bytes = frames.FrameBytes();
    for (size_t i = 0; i < 4; ++i) {
        CHECK(data[i] != nullptr);
        for (size_t j = i + 1; j < 4; ++j) {
            CHECK(reinterpret_cast<uintptr_t>(data[i]) !=
                  reinterpret_cast<uintptr_t>(data[j]));
            const uintptr_t a_begin = reinterpret_cast<uintptr_t>(data[i]);
            const uintptr_t a_end = a_begin + frame_bytes;
            const uintptr_t b_begin = reinterpret_cast<uintptr_t>(data[j]);
            const uintptr_t b_end = b_begin + frame_bytes;
            CHECK(a_end <= b_begin || b_end <= a_begin);
        }
    }
    return true;
}

bool GuardCorruptionDetected() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(3) == Result::Pass);
    frames.OutputData()[frames.FrameBytes()] = 0x00;
    CHECK(frames.CheckGuards() == Result::Corruption);
    return true;
}

bool MemoryBudgetRejectsInsufficientFront() {
    const Geometry geometry = FullGeometry();
    CHECK(geometry.totalBytes == 95551488);
    CHECK(MemoryBudget::RequiredBytes(Route::FrontVisidon, geometry) ==
          350355456ULL);
    CHECK(MemoryBudget::Check(Route::FrontVisidon, geometry,
                              350355456ULL) == Result::Pass);
    CHECK(MemoryBudget::Check(Route::FrontVisidon, geometry,
                              350355456ULL - 1) == Result::ResourceFailure);
    CHECK(MemoryBudget::Check(Route::RearArcSoft, geometry,
                              MemoryBudget::kRearBudgetBytes) == Result::Pass);
    CHECK(MemoryBudget::Check(Route::RearArcSoft, geometry,
                              MemoryBudget::kRearBudgetBytes - 1) ==
          Result::ResourceFailure);
    return true;
}

bool MissingRearPackFallsBackToPinnedIso617() {
    FakeCalibration fake;
    fake.split_iso617 = true;
    fake.iso617_exists = true;
    fake.iso617_readable = true;
    fake.iso617_regular = true;
    fake.iso617_size = 4096;
    memcpy(fake.iso617_digest, kIso617Sha256, sizeof(fake.iso617_digest));
    const CalibrationContext context = MakeContext(&fake);
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    char path[128] = {};
    CHECK(CalibrationPolicy::Resolve(
            request, Route::RearArcSoft, CalibrationMode::SensorPack,
            path, sizeof(path), &context) == Result::Pass);
    CHECK(strstr(path, "iso617_4608x3456.ncf") != nullptr);
    CHECK(fake.probes == 2);
    CHECK(strstr(fake.last_path, "iso617") != nullptr);
    return true;
}

bool MissingRearPackAndIso617FailsClosed() {
    FakeCalibration fake;
    fake.split_iso617 = true;
    const CalibrationContext context = MakeContext(&fake);
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    char path[128] = {};
    CHECK(CalibrationPolicy::Resolve(
            request, Route::RearArcSoft, CalibrationMode::SensorPack,
            path, sizeof(path), &context) == Result::MissingCalibration);
    CHECK(strstr(path, "iso617_4608x3456.ncf") != nullptr);
    CHECK(fake.probes == 2);
    return true;
}

bool UnpinnedRearPackRejected() {
    FakeCalibration fake;
    fake.exists = true;
    fake.readable = true;
    fake.regular = true;
    fake.size = 1024;
    const CalibrationContext context = MakeContext(&fake);
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    char path[128] = {};
    CHECK(CalibrationPolicy::Resolve(
            request, Route::RearArcSoft, CalibrationMode::SensorPack,
            path, sizeof(path), &context) == Result::CalibrationMismatch);
    CHECK(strstr(path, "ncf_pack_imx398.ncf") != nullptr);
    CHECK(fake.probes == 1);
    return true;
}

bool IncorrectCalibrationHashRejected() {
    FakeCalibration fake;
    fake.exists = true;
    fake.readable = true;
    fake.regular = true;
    fake.size = 1024;
    const CalibrationContext context = MakeContext(&fake);
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    char path[128] = {};
    CHECK(CalibrationPolicy::Resolve(
            request, Route::RearArcSoft, CalibrationMode::Iso617Control,
            path, sizeof(path), &context) == Result::CalibrationMismatch);
    return true;
}

bool UnreadableCalibrationRejected() {
    FakeCalibration fake;
    fake.exists = true;
    fake.readable = false;
    fake.regular = true;
    fake.size = 1024;
    memcpy(fake.digest, kIso617Sha256, sizeof(fake.digest));
    const CalibrationContext context = MakeContext(&fake);
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    char path[128] = {};
    CHECK(CalibrationPolicy::Resolve(
            request, Route::RearArcSoft, CalibrationMode::Iso617Control,
            path, sizeof(path), &context) == Result::CalibrationMismatch);
    CHECK(fake.last_path[0] != '\0');
    return true;
}

bool Iso617ControlRequiresExplicitSelection() {
    FakeCalibration missing;
    const CalibrationContext missing_context = MakeContext(&missing);
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    char path[128] = {};
    CHECK(CalibrationPolicy::Resolve(
            request, Route::RearArcSoft, CalibrationMode::SensorPack,
            path, sizeof(path), &missing_context) ==
          Result::MissingCalibration);
    FakeCalibration present;
    present.exists = true;
    present.readable = true;
    present.regular = true;
    present.size = 1024;
    memcpy(present.digest, kIso617Sha256, sizeof(present.digest));
    const CalibrationContext present_context = MakeContext(&present);
    CHECK(CalibrationPolicy::Resolve(
            request, Route::RearArcSoft, CalibrationMode::Iso617Control,
            path, sizeof(path), &present_context) == Result::Pass);
    CHECK(strstr(path, "iso617_4608x3456.ncf") != nullptr);
    return true;
}

bool Sha256KnownVector() {
    static const uint8_t kExpectedAbc[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };
    static const uint8_t kExpectedEmpty[32] = {
        0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14,
        0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
        0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c,
        0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55
    };
    uint8_t digest[32] = {};
    Sha256Digest(reinterpret_cast<const uint8_t*>("abc"), 3, digest);
    CHECK(memcmp(digest, kExpectedAbc, 32) == 0);
    Sha256Context context;
    Sha256Init(&context);
    Sha256Update(&context, reinterpret_cast<const uint8_t*>("a"), 1);
    Sha256Update(&context, reinterpret_cast<const uint8_t*>("bc"), 2);
    Sha256Final(&context, digest);
    CHECK(memcmp(digest, kExpectedAbc, 32) == 0);
    Sha256Digest(nullptr, 0, digest);
    CHECK(memcmp(digest, kExpectedEmpty, 32) == 0);
    return true;
}

bool JsonStringFormattingEscapes() {
    char buffer[128] = {};
    CHECK(FormatJsonString("a\"b", buffer, sizeof(buffer)));
    CHECK(strcmp(buffer, "\"a\\\"b\"") == 0);
    CHECK(FormatJsonString("", buffer, sizeof(buffer)));
    CHECK(strcmp(buffer, "\"\"") == 0);
    CHECK(FormatJsonString("a\nb", buffer, sizeof(buffer)));
    CHECK(strcmp(buffer, "\"a\\u000ab\"") == 0);
    CHECK(!FormatJsonString("abc", buffer, 2));
    CHECK(!FormatJsonString(nullptr, buffer, sizeof(buffer)));
    return true;
}

bool WorkerCalibrationAuthorizationRejectsUnqualifiedRear() {
    CHECK(CalibrationPolicy::ValidateWorkerCalibration(
            Route::RearArcSoft, CalibrationMode::Iso617Control) ==
          Result::Pass);
    CHECK(CalibrationPolicy::ValidateWorkerCalibration(
            Route::RearArcSoft, CalibrationMode::SensorPack) ==
          Result::CalibrationMismatch);
    CHECK(CalibrationPolicy::ValidateWorkerCalibration(
            Route::RearArcSoft, CalibrationMode::NotApplicable) ==
          Result::CalibrationMismatch);
    CHECK(CalibrationPolicy::ValidateWorkerCalibration(
            Route::FrontVisidon, CalibrationMode::NotApplicable) ==
          Result::Pass);
    return true;
}

bool Iso617ControlRejectsWrongSensor() {
    FakeCalibration fake;
    fake.exists = true;
    fake.readable = true;
    fake.regular = true;
    fake.size = 1024;
    memcpy(fake.digest, kIso617Sha256, sizeof(fake.digest));
    const CalibrationContext context = MakeContext(&fake);
    abi::RequestV1 request = MakeRequest(Route::RearArcSoft);
    memcpy(request.sensorName, abi::kFrontSensor, abi::kSensorBytes);
    char path[128] = {};
    CHECK(CalibrationPolicy::Resolve(
            request, Route::RearArcSoft, CalibrationMode::Iso617Control,
            path, sizeof(path), &context) == Result::UnsupportedSensor);
    CHECK(fake.probes == 0);
    return true;
}


bool WaitForThreadBaselineAcceptsCurrent() {
    ResourceSnapshot snapshot = {};
    CHECK(CollectResources(&snapshot) == Result::Pass);
    uint32_t final_threads = 0;
    CHECK(WaitForThreadBaseline(snapshot.threads, 1000, &final_threads) ==
          Result::Pass);
    CHECK(final_threads <= snapshot.threads);
    return true;
}

bool WaitForThreadBaselineRejectsNull() {
    CHECK(WaitForThreadBaseline(0, 10, nullptr) == Result::InvalidRequest);
    return true;
}

bool WaitForThreadBaselineDetectsGrowth() {
    uint32_t final_threads = 0;
    CHECK(WaitForThreadBaseline(0, 10, &final_threads) ==
          Result::EvidenceMissing);
    CHECK(final_threads >= 1);
    return true;
}

bool FrontPackInventoryDoesNotImplyVisidonUse() {
    FakeCalibration fake;
    fake.exists = true;
    fake.readable = true;
    fake.regular = true;
    fake.size = 1024;
    memcpy(fake.digest, kFrontPackSha256, sizeof(fake.digest));
    const CalibrationContext context = MakeContext(&fake);
    abi::RequestV1 request = MakeRequest(Route::FrontVisidon);
    char path[128] = {};
    CHECK(CalibrationPolicy::Resolve(
            request, Route::FrontVisidon, CalibrationMode::SensorPack,
            path, sizeof(path), &context) == Result::Pass);
    CHECK(strstr(path, "ncf_pack_imx371.ncf") != nullptr);
    CHECK(CalibrationPolicy::Resolve(
            request, Route::FrontVisidon, CalibrationMode::NotApplicable,
            path, sizeof(path), &context) == Result::Pass);
    CHECK(path[0] == '\0');
    return true;
}

bool UnverifiedAbiCannotDispatch() {
    CHECK(DispatchPolicy::Check(Route::RearArcSoft, false,
                                "u:r:vendor_test:s0", true,
                                "u:r:vendor_test:s0") ==
          Result::UnknownAbi);
    return true;
}

bool WrongDomainCannotDispatch() {
    const char* approved = "u:r:vendor_test:s0";
    CHECK(DispatchPolicy::Check(Route::RearArcSoft, true,
                                "u:r:untrusted_app:s0", true,
                                approved) == Result::WrongDomain);
    CHECK(DispatchPolicy::Check(Route::RearArcSoft, true,
                                "u:r:shell:s0", true,
                                approved) == Result::WrongDomain);
    CHECK(DispatchPolicy::Check(Route::RearArcSoft, true,
                                "", true, approved) == Result::WrongDomain);
    CHECK(DispatchPolicy::Check(Route::RearArcSoft, true,
                                approved, true, "") == Result::WrongDomain);
    CHECK(DispatchPolicy::Check(Route::RearArcSoft, true,
                                approved, true, approved) == Result::Pass);
    return true;
}

bool SyntheticFramesDeterministic() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(7) == Result::Pass);
    const uint32_t first = frames.InputChecksum(0);
    CHECK(frames.Prepare(7) == Result::Pass);
    CHECK(frames.InputChecksum(0) == first);
    CHECK(frames.Prepare(8) == Result::Pass);
    CHECK(frames.InputChecksum(0) != first);
    return true;
}

bool AsymmetricChromaDetectsSwap() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(11) == Result::Pass);
    const Geometry& geometry = frames.GetGeometry();
    const uint8_t* input = frames.InputData(0);
    const uint8_t* chroma = input + geometry.yBytes;
    CHECK(chroma[0] >= 176 && chroma[0] <= 239);
    CHECK(chroma[1] >= 64 && chroma[1] <= 127);
    memcpy(frames.OutputData(), input, geometry.frameBytes);
    OutputObservation observation = {};
    CHECK(frames.ObserveOutput(&observation) == Result::Pass);
    CHECK(observation.chroma_asymmetric);
    uint8_t* output_chroma = frames.OutputData() + geometry.yBytes;
    for (size_t i = 0; i + 1 < geometry.uvBytes; i += 2) {
        const uint8_t v = output_chroma[i];
        output_chroma[i] = output_chroma[i + 1];
        output_chroma[i + 1] = v;
    }
    CHECK(frames.ObserveOutput(&observation) == Result::Pass);
    CHECK(!observation.chroma_asymmetric);
    CHECK(frames.ValidateOutput(&observation) == Result::OutputUnproven);
    return true;
}

bool PoisonOutputRejected() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(13) == Result::Pass);
    CHECK(frames.ValidateOutput(nullptr) == Result::OutputUnproven);
    return true;
}

bool SparseOutputRejected() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(15) == Result::Pass);
    memset(frames.OutputData(), 0x33, 32);
    OutputObservation observation = {};
    CHECK(frames.ValidateOutput(&observation) == Result::OutputUnproven);
    CHECK(observation.changed_total == 32);
    CHECK(observation.y_tiles_changed < observation.y_tiles_total);
    return true;
}

bool InputMutationRejected() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(16) == Result::Pass);
    memcpy(frames.OutputData(), frames.InputData(0), frames.FrameBytes());
    uint8_t* input = const_cast<uint8_t*>(frames.InputData(0));
    input[0] ^= 0xff;
    OutputObservation observation = {};
    CHECK(frames.ValidateOutput(&observation) == Result::Corruption);
    CHECK(!observation.inputs_intact);
    return true;
}

bool WorkingCopyIsolationKeepsSourcesIntact() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(19) == Result::Pass);
    CHECK(frames.WorkingInputData(0) != nullptr);
    CHECK(frames.WorkingInputData(0) != frames.InputData(0));
    memcpy(const_cast<uint8_t*>(frames.WorkingInputData(0)),
           frames.InputData(1), frames.FrameBytes());
    OutputObservation observation = {};
    CHECK(frames.ObserveOutput(&observation) == Result::Pass);
    CHECK(observation.inputs_intact);
    CHECK(observation.guards_intact);
    return true;
}

bool ReferenceCopyRejected() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(17) == Result::Pass);
    memcpy(frames.OutputData(), frames.InputData(0), frames.FrameBytes());
    CHECK(frames.ValidateOutput(nullptr) == Result::OutputUnproven);
    return true;
}

bool UniformOutputWithOneVuPairRejected() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(18) == Result::Pass);
    const Geometry& geometry = frames.GetGeometry();
    memset(frames.OutputData(), 0, geometry.frameBytes);
    uint8_t* chroma = frames.OutputData() + geometry.yBytes;
    chroma[0] = 239;
    chroma[1] = 64;
    OutputObservation observation = {};
    CHECK(frames.ValidateOutput(&observation) == Result::OutputUnproven);
    CHECK(!observation.chroma_layout_valid);
    return true;
}

bool PartialChromaPoisonRejected() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(19) == Result::Pass);
    const Geometry& geometry = frames.GetGeometry();
    memset(frames.OutputData(), 0x11, geometry.yBytes + geometry.uvBytes / 2);
    OutputObservation observation = {};
    CHECK(frames.ValidateOutput(&observation) == Result::OutputUnproven);
    CHECK(!observation.coverage_valid);
    return true;
}

bool ReferenceCopyWithSingleByteChangeRejected() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(20) == Result::Pass);
    memcpy(frames.OutputData(), frames.InputData(1), frames.FrameBytes());
    frames.OutputData()[frames.FrameBytes() / 2] ^= 0xff;
    OutputObservation observation = {};
    CHECK(frames.ValidateOutput(&observation) == Result::OutputUnproven);
    CHECK(!observation.reference_copy_rejected);
    return true;
}

bool UnchangedOutputUnderExposurePerturbationUnproven() {
    SyntheticFrames frames;
    CHECK(frames.Allocate(SmallGeometry()) == Result::Pass);
    CHECK(frames.Prepare(21) == Result::Pass);
    uint8_t* candidate = static_cast<uint8_t*>(
            malloc(frames.FrameBytes()));
    CHECK(candidate != nullptr);
    if (candidate == nullptr) {
        return false;
    }
    const Geometry& geometry = frames.GetGeometry();
    memcpy(candidate, frames.InputData(0), frames.FrameBytes());
    for (size_t i = 0; i < geometry.yBytes; ++i) {
        candidate[i] ^= 0x5a;
    }
    memcpy(frames.OutputData(), candidate, frames.FrameBytes());
    const uint32_t dark_before = frames.InputChecksum(0);
    const uint32_t reference_before = frames.InputChecksum(1);
    const uint32_t light_before = frames.InputChecksum(2);
    OutputObservation first = {};
    CHECK(frames.ValidateOutput(&first) == Result::Pass);
    CHECK(first.coverage_valid);
    CHECK(first.chroma_layout_valid);
    CHECK(first.reference_copy_rejected);
    CHECK(!OutputValidationPolicy::ProcessingConfirmed(first));
    CHECK(frames.PerturbExposure(77) == Result::Pass);
    CHECK(frames.InputChecksum(1) == reference_before);
    CHECK(frames.InputChecksum(0) != dark_before);
    CHECK(frames.InputChecksum(2) != light_before);
    memcpy(frames.OutputData(), candidate, frames.FrameBytes());
    OutputObservation second = {};
    CHECK(frames.ValidateOutput(&second) == Result::Pass);
    CHECK(second.coverage_valid);
    CHECK(second.chroma_layout_valid);
    CHECK(second.reference_copy_rejected);
    CHECK(first.output_checksum == second.output_checksum);
    CHECK(!OutputValidationPolicy::ProcessingConfirmed(second));
    free(candidate);
    return true;
}

bool OutputObservationAloneCannotConfirmProcessing() {
    OutputObservation observation = {};
    observation.guards_intact = true;
    observation.inputs_intact = true;
    observation.output_changed = true;
    observation.coverage_valid = true;
    observation.chroma_layout_valid = true;
    observation.reference_copy_rejected = true;
    CHECK(!observation.processing_stage_confirmed);
    CHECK(!OutputValidationPolicy::ProcessingConfirmed(observation));
    return true;
}

bool FirstVendorFailurePreserved() {
    CHECK(FailurePolicy::Preserve(5, 0) == Result::VendorFailure);
    CHECK(FailurePolicy::Preserve(0, 0) == Result::Pass);
    return true;
}

bool ReleaseSuccessCannotMaskProcessFailure() {
    CHECK(FailurePolicy::Preserve(7, 0) == Result::VendorFailure);
    CHECK(FailurePolicy::Preserve(0, 3) == Result::VendorFailure);
    return true;
}

bool TimeoutDoesNotInvokeTeardownInFlight() {
    CHECK(!SupervisionPolicy::AllowsTeardownInFlight());
    CHECK(SupervisionPolicy::RequiresKillOnTimeout());
    return true;
}

bool ThreadGrowthRejected() {
    ResourceSnapshot baseline = {};
    baseline.valid = true;
    baseline.rss_bytes = 1000000;
    baseline.threads = 10;
    baseline.fds = 20;
    baseline.mappings = 40;
    ResourceSnapshot warmup = baseline;
    ResourceSnapshot samples[100] = {};
    FillSamples(samples, 1000000, 10, 20, 40);
    samples[50].threads = 12;
    int64_t drift = 0;
    CHECK(LifecycleAcceptance::Evaluate(
            baseline, &warmup, samples, 100, 100, &drift) ==
          Result::ResourceFailure);
    return true;
}

bool RssExactTwoMiBRejected() {
    ResourceSnapshot baseline = {};
    baseline.valid = true;
    baseline.rss_bytes = 1000000;
    baseline.threads = 10;
    baseline.fds = 20;
    baseline.mappings = 40;
    ResourceSnapshot warmup = baseline;
    ResourceSnapshot samples[100] = {};
    FillSamples(samples, 1000000, 10, 20, 40);
    samples[99].rss_bytes =
            1000000ULL + static_cast<uint64_t>(
                    LifecycleAcceptance::kMaxRssDriftBytes);
    int64_t drift = 0;
    CHECK(LifecycleAcceptance::Evaluate(
            baseline, &warmup, samples, 100, 100, &drift) ==
          Result::ResourceFailure);
    CHECK(drift == LifecycleAcceptance::kMaxRssDriftBytes);
    return true;
}

bool LoaderReferenceGrowthRejected() {
    LoaderLedger ledger;
    ledger.RecordOpen(true);
    CHECK(ledger.outstanding() == 1);
    CHECK(!ledger.Balanced());
    ledger.RecordOpen(true);
    ledger.RecordClose(true);
    CHECK(ledger.outstanding() == 1);
    CHECK(!ledger.Balanced());
    ledger.RecordClose(true);
    CHECK(ledger.outstanding() == 0);
    CHECK(ledger.Balanced());
    ledger.RecordOpen(false);
    CHECK(!ledger.Balanced());
    ResourceSnapshot baseline = {};
    baseline.valid = true;
    baseline.rss_bytes = 1000000;
    baseline.threads = 10;
    baseline.fds = 20;
    baseline.mappings = 40;
    ResourceSnapshot warmup = baseline;
    ResourceSnapshot samples[100] = {};
    FillSamples(samples, 1000000, 10, 20, 40);
    samples[10].mappings = 41;
    int64_t drift = 0;
    CHECK(LifecycleAcceptance::Evaluate(
            baseline, &warmup, samples, 100, 100, &drift) ==
          Result::ResourceFailure);
    return true;
}

bool OneHundredSettledJobsRequired() {
    ResourceSnapshot baseline = {};
    baseline.valid = true;
    baseline.rss_bytes = 1000000;
    baseline.threads = 10;
    baseline.fds = 20;
    baseline.mappings = 40;
    ResourceSnapshot warmup = baseline;
    ResourceSnapshot samples[100] = {};
    FillSamples(samples, 1000000, 10, 20, 40);
    int64_t drift = 0;
    CHECK(LifecycleAcceptance::Evaluate(
            baseline, &warmup, samples, 100, 100, &drift) == Result::Pass);
    CHECK(LifecycleAcceptance::Evaluate(
            baseline, &warmup, samples, 99, 100, &drift) ==
          Result::ResourceFailure);
    return true;
}

bool ElfHasSymbol(const char* path, const char* name) {
    char command[1024] = {};
    snprintf(command, sizeof(command),
             "readelf --dyn-syms -W \"%s\" 2>/dev/null", path);
    FILE* pipe = popen(command, "r");
    if (pipe == nullptr) {
        return false;
    }
    char line[2048];
    bool found = false;
    const size_t name_length = strlen(name);
    while (fgets(line, sizeof(line), pipe) != nullptr) {
        if (strstr(line, "GLOBAL") == nullptr ||
            strstr(line, " DEFAULT ") == nullptr ||
            (strstr(line, " FUNC ") == nullptr &&
             strstr(line, " OBJECT ") == nullptr)) {
            continue;
        }
        const char* hit = strstr(line, name);
        while (hit != nullptr) {
            const bool left_ok = hit == line || hit[-1] == ' ' ||
                                 hit[-1] == '\t';
            const char after = hit[name_length];
            const bool right_ok = after == '\0' || after == ' ' ||
                                  after == '\n' || after == '\t' ||
                                  after == '\r';
            if (left_ok && right_ok) {
                found = true;
                break;
            }
            hit = strstr(hit + 1, name);
        }
        if (found) {
            break;
        }
    }
    pclose(pipe);
    return found;
}

bool NativeSymbolNamesMatchPinnedElf() {
    CHECK(kRequiredSymbolCount == 14);
    const char* directory = getenv("OP_HDR_VENDOR_LIB_DIR");
    if (directory == nullptr || directory[0] == '\0') {
        directory = "../../../../../vendor/oneplus/msm8998-common/"
                    "proprietary/vendor/lib";
    }
    for (size_t i = 0; i < kRequiredSymbolCount; ++i) {
        const char* library = kRequiredSymbols[i].library;
        const char* slash = strrchr(library, '/');
        const char* basename = slash == nullptr ? library : slash + 1;
        char path[1024] = {};
        snprintf(path, sizeof(path), "%s/%s", directory, basename);
        FILE* file = fopen(path, "rb");
        CHECK(file != nullptr);
        fclose(file);
        CHECK(ElfHasSymbol(path, kRequiredSymbols[i].name));
    }
    return true;
}

bool RearAndFrontResolveDistinctWrappers() {
    CHECK(strcmp(InitModuleSymbol(Route::RearArcSoft),
                 "init_op_hdr_module") == 0);
    CHECK(strcmp(InitModuleSymbol(Route::FrontVisidon),
                 "init_op_vdhdr_module") == 0);
    CHECK(strcmp(WrapperSymbol(Route::RearArcSoft), "do_hdr") == 0);
    CHECK(strcmp(WrapperSymbol(Route::FrontVisidon), "do_vdhdr") == 0);
    CHECK(strcmp(InitModuleSymbol(Route::RearArcSoft),
                 InitModuleSymbol(Route::FrontVisidon)) != 0);
    CHECK(strcmp(WrapperSymbol(Route::RearArcSoft),
                 WrapperSymbol(Route::FrontVisidon)) != 0);
    return true;
}

struct FakeWrapperCall {
    int calls = 0;
    void* job = nullptr;
    void* output = nullptr;
    void* context = nullptr;
};

FakeWrapperCall g_wrapper_call;

void FakeWrapperFn(abi::JobPrefix32* job,
                   abi::Frame32* output,
                   void* context) {
    ++g_wrapper_call.calls;
    g_wrapper_call.job = job;
    g_wrapper_call.output = output;
    g_wrapper_call.context = context;
}

bool WrapperReceivesNonNullContext() {
    g_wrapper_call = FakeWrapperCall{};
    VendorSymbols symbols = {};
    symbols.run_wrapper = FakeWrapperFn;
    abi::JobPrefix32 job = {};
    abi::Frame32 output = {};
    CompletionEvidence evidence = {};
    WrapperProbe probe(symbols);
    int context = 0;
    CHECK(probe.RunJob(Route::RearArcSoft, &job, &output,
                       &context, &evidence) == Result::EvidenceMissing);
    CHECK(g_wrapper_call.calls == 1);
    CHECK(g_wrapper_call.job == &job);
    CHECK(g_wrapper_call.output == &output);
    CHECK(g_wrapper_call.context == &context);
    CHECK(g_wrapper_call.context != nullptr);
    CHECK(evidence.call_returned);
    CHECK(!evidence.processing_succeeded);
    CHECK(probe.RunJob(Route::RearArcSoft, &job, &output,
                       nullptr, &evidence) == Result::InvalidRequest);
    CHECK(g_wrapper_call.calls == 1);
    return true;
}

struct FakeArcCall {
    int calls = 0;
    void* image = nullptr;
    int32_t minimum_ev = 0;
    int32_t maximum_ev = 0;
    int32_t ev_step = 0;
    int32_t status = 0;
    int32_t count = 3;
    int32_t shots[3] = {0, -2, 2};
    bool corrupt_guard = false;
};

FakeArcCall g_arc_call;

int32_t FakeArcFn(abi::ArcImage32* image,
                  int32_t minimum_ev,
                  int32_t maximum_ev,
                  int32_t ev_step,
                  int32_t* count,
                  int32_t* shots) {
    ++g_arc_call.calls;
    g_arc_call.image = image;
    g_arc_call.minimum_ev = minimum_ev;
    g_arc_call.maximum_ev = maximum_ev;
    g_arc_call.ev_step = ev_step;
    if (count != nullptr) {
        *count = g_arc_call.count;
    }
    if (shots != nullptr) {
        shots[0] = g_arc_call.shots[0];
        shots[1] = g_arc_call.shots[1];
        shots[2] = g_arc_call.shots[2];
        if (g_arc_call.corrupt_guard) {
            shots[3] = 0x12345678;
        }
    }
    return g_arc_call.status;
}

bool ArcDetectUsesObservedEvArguments() {
    g_arc_call = FakeArcCall{};
    VendorSymbols symbols = {};
    symbols.arc_detect = FakeArcFn;
    abi::ArcImage32 image = {};
    image.format = abi::kArcFormatSelectorZero;
    image.width = abi::kWidth;
    image.height = abi::kHeight;
    int32_t raw_status = -99;
    int32_t shot_count = -99;
    int32_t shots[3] = {};
    ArcSoftProbe probe(symbols);
    CHECK(probe.RunDetect(image, &raw_status, &shot_count, shots) ==
          Result::Pass);
    CHECK(g_arc_call.calls == 1);
    CHECK(g_arc_call.image != nullptr);
    CHECK(g_arc_call.minimum_ev == -3);
    CHECK(g_arc_call.maximum_ev == 3);
    CHECK(g_arc_call.ev_step == 1);
    CHECK(raw_status == 0);
    CHECK(shot_count == 3);
    CHECK(shots[0] == 0 && shots[1] == -2 && shots[2] == 2);
    return true;
}

bool ArcDetectRejectsInvalidShotCount() {
    VendorSymbols symbols = {};
    symbols.arc_detect = FakeArcFn;
    abi::ArcImage32 image = {};
    int32_t raw_status = 0;
    int32_t shot_count = 0;
    int32_t shots[3] = {};
    ArcSoftProbe probe(symbols);
    g_arc_call = FakeArcCall{};
    g_arc_call.count = -1;
    CHECK(probe.RunDetect(image, &raw_status, &shot_count, shots) ==
          Result::UnknownAbi);
    g_arc_call = FakeArcCall{};
    g_arc_call.count = 4;
    CHECK(probe.RunDetect(image, &raw_status, &shot_count, shots) ==
          Result::UnknownAbi);
    g_arc_call = FakeArcCall{};
    g_arc_call.count = 2;
    CHECK(probe.RunDetect(image, &raw_status, &shot_count, shots) ==
          Result::EvidenceMissing);
    g_arc_call = FakeArcCall{};
    g_arc_call.status = 7;
    CHECK(probe.RunDetect(image, &raw_status, &shot_count, shots) ==
          Result::VendorFailure);
    CHECK(raw_status == 7);
    g_arc_call = FakeArcCall{};
    g_arc_call.corrupt_guard = true;
    CHECK(probe.RunDetect(image, &raw_status, &shot_count, shots) ==
          Result::Corruption);
    return true;
}

bool InitRequiresApprovedContext() {
    EnvironmentState env = {};
    snprintf(env.context, sizeof(env.context), "u:r:shell:s0");
    env.context_ok = true;
    env.control_prop_readable = true;
    env.props_readable = true;
    env.props_disabled = true;
    CHECK(CheckVendorGate(Route::RearArcSoft, true, true, env, "") ==
          Result::WrongDomain);
    CHECK(CheckVendorGate(Route::RearArcSoft, true, true, env,
                          "u:r:vendor_test:s0") == Result::WrongDomain);
    snprintf(env.context, sizeof(env.context), "u:r:vendor_test:s0");
    CHECK(CheckVendorGate(Route::RearArcSoft, true, true, env,
                          "u:r:vendor_test:s0") == Result::Pass);
    CHECK(CheckVendorGate(Route::RearArcSoft, true, true, env, "") ==
          Result::WrongDomain);
    return true;
}

bool UnreadablePropertyBlocksVendorLoad() {
    EnvironmentState env = {};
    snprintf(env.context, sizeof(env.context), "u:r:vendor_test:s0");
    env.context_ok = true;
    env.control_prop_readable = true;
    env.props_readable = true;
    env.props_disabled = true;
    env.control_prop_readable = false;
    CHECK(CheckVendorGate(Route::RearArcSoft, true, true, env,
                          "u:r:vendor_test:s0") == Result::EvidenceMissing);
    env.control_prop_readable = true;
    env.props_readable = false;
    CHECK(CheckVendorGate(Route::RearArcSoft, true, true, env,
                          "u:r:vendor_test:s0") == Result::EvidenceMissing);
    env.props_readable = true;
    env.props_disabled = false;
    CHECK(CheckVendorGate(Route::RearArcSoft, true, true, env,
                          "u:r:vendor_test:s0") == Result::EvidenceMissing);
    return true;
}

bool MissingCompletionStopsBeforeReuse() {
    CompletionEvidence evidence = {};
    evidence.call_returned = true;
    bool may_reuse = true;
    CHECK(LifecyclePolicy::AfterJob(evidence, &may_reuse) ==
          Result::EvidenceMissing);
    CHECK(!may_reuse);
    evidence.processing_succeeded = true;
    evidence.worker_quiescent = true;
    may_reuse = false;
    CHECK(LifecyclePolicy::AfterJob(evidence, &may_reuse) ==
          Result::EvidenceMissing);
    CHECK(!may_reuse);
    evidence.ownership_released = true;
    CHECK(LifecyclePolicy::AfterJob(evidence, &may_reuse) == Result::Pass);
    CHECK(may_reuse);
    return true;
}

bool RestoredBaselineCannotAuthorizeBufferInspection() {
    CompletionEvidence evidence = {};
    evidence.call_returned = true;
    evidence.processing_succeeded = true;
    CompletionPolicy::RecordThreadBaseline(&evidence, true);
    CHECK(evidence.thread_baseline_restored);
    CHECK(!CompletionPolicy::MayInspectBuffers(evidence));
    bool may_reuse = true;
    CHECK(LifecyclePolicy::AfterJob(evidence, &may_reuse) ==
          Result::EvidenceMissing);
    CHECK(!may_reuse);
    return true;
}

bool UnreleasedOwnershipStopsBeforeGuardInspection() {
    CompletionEvidence evidence = {};
    evidence.call_returned = true;
    evidence.processing_succeeded = true;
    evidence.worker_quiescent = true;
    evidence.ownership_released = false;
    CHECK(!CompletionPolicy::MayInspectBuffers(evidence));
    return true;
}

bool ReleasedOwnershipAllowsStructuralInspection() {
    CompletionEvidence evidence = {};
    evidence.call_returned = true;
    evidence.worker_quiescent = true;
    evidence.ownership_released = true;
    CHECK(CompletionPolicy::MayInspectBuffers(evidence));
    evidence.call_returned = false;
    CHECK(!CompletionPolicy::MayInspectBuffers(evidence));
    return true;
}

bool MissingCompletionDoesNotEmitPass() {
    CompletionEvidence evidence = {};
    CHECK(CompletionPolicy::Check(evidence) == Result::EvidenceMissing);
    ResourceEvidence resources = {};
    CHECK(LifecyclePolicy::FinalResult(resources, false, 0, 100) ==
          Result::EvidenceMissing);
    return true;
}

bool ResourceFailureObservableDespiteIncompleteCompletion() {
    ResourceEvidence resources = {};
    resources.loader_balanced = ResourceState::Fail;
    CHECK(LifecyclePolicy::FinalResult(resources, false, 0, 100) ==
          Result::ResourceFailure);
    return true;
}

bool ThreadBaselineAloneCannotReleaseOwnership() {
    CompletionEvidence evidence = {};
    evidence.call_returned = true;
    evidence.processing_succeeded = true;
    CompletionPolicy::RecordThreadBaseline(&evidence, true);
    CHECK(evidence.thread_baseline_restored);
    CHECK(!evidence.worker_quiescent);
    CHECK(!evidence.ownership_released);
    CHECK(CompletionPolicy::Check(evidence) == Result::EvidenceMissing);
    bool may_reuse = true;
    CHECK(LifecyclePolicy::AfterJob(evidence, &may_reuse) ==
          Result::EvidenceMissing);
    CHECK(!may_reuse);
    return true;
}

bool BaselineRestorationCannotSetQuiescence() {
    CompletionEvidence evidence = {};
    evidence.call_returned = true;
    evidence.processing_succeeded = true;
    CompletionPolicy::RecordThreadBaseline(&evidence, true);
    CHECK(!evidence.worker_quiescent);
    CHECK(!evidence.ownership_released);
    bool may_reuse = true;
    CHECK(LifecyclePolicy::AfterJob(evidence, &may_reuse) ==
          Result::EvidenceMissing);
    CHECK(!may_reuse);
    return true;
}

bool MissingReleaseEvidenceStopsLifecycleReuse() {
    CompletionEvidence evidence = {};
    evidence.call_returned = true;
    evidence.processing_succeeded = true;
    CompletionPolicy::RecordThreadBaseline(&evidence, true);
    evidence.worker_quiescent = true;
    CHECK(!evidence.ownership_released);
    bool may_reuse = true;
    CHECK(LifecyclePolicy::AfterJob(evidence, &may_reuse) ==
          Result::EvidenceMissing);
    CHECK(!may_reuse);
    return true;
}

void BuildSyntheticVdConfig(abi::VdConfig32* config,
                            uint32_t width,
                            uint32_t height,
                            uint32_t frame_count) {
    for (size_t i = 0; i < 15; ++i) {
        config->words[i] = VisidonDefaultsPolicy::kSentinel;
    }
    config->words[0] = 8;
    config->words[1] = width;
    config->words[2] = height;
    config->words[3] = 0;
    config->words[4] = 0;
    config->words[5] = frame_count;
    // word[6] remains kSentinel (unresolved/unwritten).
    config->words[7] = 1;
    config->words[8] = 2;
    config->words[9] = 1;
    config->words[10] = 1;
    config->words[11] = 5;
    config->words[12] = 1;
    config->words[13] = 2;
    config->words[14] = 1;
}

bool VisidonDefaultsValidatesRequest() {
    abi::VdConfig32 config = {};
    BuildSyntheticVdConfig(&config, abi::kWidth, abi::kHeight,
                           abi::kFrameCount);
    VisidonDefaultsObservation observation = {};
    VisidonDefaultsPolicy::Observe(config, &observation);
    CHECK(observation.write_mask ==
          VisidonDefaultsPolicy::kExpectedWriteMask);
    CHECK(observation.unresolved_mask ==
          VisidonDefaultsPolicy::kExpectedUnresolvedMask);
    CHECK(VisidonDefaultsPolicy::Validate(
                  config, abi::kWidth, abi::kHeight, abi::kFrameCount,
                  observation) == Result::Pass);
    config.words[1] = abi::kWidth - 1;
    CHECK(VisidonDefaultsPolicy::Validate(
                  config, abi::kWidth, abi::kHeight, abi::kFrameCount,
                  observation) == Result::EvidenceMissing);
    config.words[1] = abi::kWidth;
    config.words[2] = abi::kHeight - 1;
    CHECK(VisidonDefaultsPolicy::Validate(
                  config, abi::kWidth, abi::kHeight, abi::kFrameCount,
                  observation) == Result::EvidenceMissing);
    config.words[2] = abi::kHeight;
    config.words[5] = abi::kFrameCount - 1;
    CHECK(VisidonDefaultsPolicy::Validate(
                  config, abi::kWidth, abi::kHeight, abi::kFrameCount,
                  observation) == Result::EvidenceMissing);
    return true;
}

bool VisidonDefaultsRejectsIncompleteWrites() {
    abi::VdConfig32 config = {};
    BuildSyntheticVdConfig(&config, abi::kWidth, abi::kHeight,
                           abi::kFrameCount);
    config.words[11] = VisidonDefaultsPolicy::kSentinel;
    VisidonDefaultsObservation observation = {};
    VisidonDefaultsPolicy::Observe(config, &observation);
    CHECK((observation.write_mask & (1u << 11)) == 0);
    CHECK(VisidonDefaultsPolicy::Validate(
                  config, abi::kWidth, abi::kHeight, abi::kFrameCount,
                  observation) == Result::EvidenceMissing);
    config.words[11] = 5;
    config.words[6] = 0;
    VisidonDefaultsPolicy::Observe(config, &observation);
    CHECK(observation.unresolved_mask == 0);
    CHECK(VisidonDefaultsPolicy::Validate(
                  config, abi::kWidth, abi::kHeight, abi::kFrameCount,
                  observation) == Result::EvidenceMissing);
    return true;
}

bool UnevaluatedResourcesCannotPass() {
    ResourceEvidence resources = {};
    resources.loader_balanced = ResourceState::Pass;
    resources.module_released = ResourceState::Pass;
    resources.context_released = ResourceState::Pass;
    resources.gpu_handles_released = ResourceState::Pass;
    resources.per_job_buffers_released = ResourceState::Pass;
    resources.runtime_sampling_passed = ResourceState::Pass;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::Pass);
    CHECK(LifecyclePolicy::FinalResult(resources, false, 100, 100) ==
          Result::EvidenceMissing);
    CHECK(LifecyclePolicy::FinalResult(resources, true, 99, 100) ==
          Result::EvidenceMissing);
    resources.gpu_handles_released = ResourceState::NotEvaluated;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::Pass);
    resources.runtime_sampling_passed = ResourceState::NotEvaluated;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::EvidenceMissing);
    return true;
}

bool MixedResourceFailuresRemainObservable() {
    ResourceEvidence resources = {};
    resources.loader_balanced = ResourceState::Pass;
    resources.module_released = ResourceState::Pass;
    resources.context_released = ResourceState::Pass;
    resources.gpu_handles_released = ResourceState::Pass;
    resources.per_job_buffers_released = ResourceState::Pass;
    resources.runtime_sampling_passed = ResourceState::Pass;
    resources.loader_balanced = ResourceState::Fail;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::ResourceFailure);
    resources.loader_balanced = ResourceState::Pass;
    resources.module_released = ResourceState::Fail;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::ResourceFailure);
    resources.module_released = ResourceState::Pass;
    resources.context_released = ResourceState::Fail;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::ResourceFailure);
    resources.context_released = ResourceState::Pass;
    resources.gpu_handles_released = ResourceState::Fail;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::ResourceFailure);
    resources.gpu_handles_released = ResourceState::Pass;
    resources.per_job_buffers_released = ResourceState::Fail;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::ResourceFailure);
    resources.loader_balanced = ResourceState::Fail;
    resources.gpu_handles_released = ResourceState::NotEvaluated;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::ResourceFailure);
    resources.loader_balanced = ResourceState::Pass;
    resources.gpu_handles_released = ResourceState::Pass;
    resources.per_job_buffers_released = ResourceState::Pass;
    resources.runtime_sampling_passed = ResourceState::Fail;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::ResourceFailure);
    resources.runtime_sampling_passed = ResourceState::Pass;
    resources.loader_balanced = ResourceState::NotEvaluated;
    resources.module_released = ResourceState::NotEvaluated;
    resources.context_released = ResourceState::NotEvaluated;
    resources.gpu_handles_released = ResourceState::NotEvaluated;
    resources.per_job_buffers_released = ResourceState::NotEvaluated;
    resources.runtime_sampling_passed = ResourceState::Pass;
    CHECK(LifecyclePolicy::FinalResult(resources, true, 100, 100) ==
          Result::Pass);
    return true;
}

template <typename Test>
void Run(const char* name, Test test) {
    if (test()) {
        printf("PASS %s\n", name);
        ++g_passed;
    } else {
        printf("FAIL %s\n", name);
        ++g_failed;
    }
}

}  // namespace

int main() {
    Run("AbiLayoutsMatchObservedOffsets", AbiLayoutsMatchObservedOffsets);
    Run("RequestSizeAndVersionAreRequired", RequestSizeAndVersionAreRequired);
    Run("UnknownBlobHashRejected", UnknownBlobHashRejected);
    Run("SensorExactlyEightBytes", SensorExactlyEightBytes);
    Run("UnterminatedSensorRejected", UnterminatedSensorRejected);
    Run("SensorWithTrailingGarbageRejected", SensorWithTrailingGarbageRejected);
    Run("RearFrontSensorMismatchRejected", RearFrontSensorMismatchRejected);
    Run("UnknownSensorRejected", UnknownSensorRejected);
    Run("UnknownFormatSelectorRejected", UnknownFormatSelectorRejected);
    Run("FormatProfileMappingIsSeparate", FormatProfileMappingIsSeparate);
    Run("WrongFrameOrderRejected", WrongFrameOrderRejected);
    Run("FullResolutionGeometryAccepted", FullResolutionGeometryAccepted);
    Run("UhdGeometryRejectedBeforeAllocation",
        UhdGeometryRejectedBeforeAllocation);
    Run("OddGeometryRejected", OddGeometryRejected);
    Run("StrideUnderflowRejected", StrideUnderflowRejected);
    Run("ScanlineUnderflowRejected", ScanlineUnderflowRejected);
    Run("SizeOverflowRejected", SizeOverflowRejected);
    Run("ShortOutputRejected", ShortOutputRejected);
    Run("WrongFrameCountRejected", WrongFrameCountRejected);
    Run("AddressNarrowingRejected", AddressNarrowingRejected);
    Run("FrameSpansDoNotOverlap", FrameSpansDoNotOverlap);
    Run("GuardCorruptionDetected", GuardCorruptionDetected);
    Run("MemoryBudgetRejectsInsufficientFront",
        MemoryBudgetRejectsInsufficientFront);
    Run("MissingRearPackFallsBackToPinnedIso617",
        MissingRearPackFallsBackToPinnedIso617);
    Run("MissingRearPackAndIso617FailsClosed",
        MissingRearPackAndIso617FailsClosed);
    Run("UnpinnedRearPackRejected", UnpinnedRearPackRejected);
    Run("IncorrectCalibrationHashRejected", IncorrectCalibrationHashRejected);
    Run("UnreadableCalibrationRejected", UnreadableCalibrationRejected);
    Run("Iso617ControlRequiresExplicitSelection",
        Iso617ControlRequiresExplicitSelection);
    Run("WorkerCalibrationAuthorizationRejectsUnqualifiedRear",
        WorkerCalibrationAuthorizationRejectsUnqualifiedRear);
    Run("Iso617ControlRejectsWrongSensor", Iso617ControlRejectsWrongSensor);
    Run("WaitForThreadBaselineAcceptsCurrent",
        WaitForThreadBaselineAcceptsCurrent);
    Run("WaitForThreadBaselineRejectsNull",
        WaitForThreadBaselineRejectsNull);
    Run("WaitForThreadBaselineDetectsGrowth",
        WaitForThreadBaselineDetectsGrowth);
    Run("Sha256KnownVector", Sha256KnownVector);
    Run("JsonStringFormattingEscapes", JsonStringFormattingEscapes);
    Run("FrontPackInventoryDoesNotImplyVisidonUse",
        FrontPackInventoryDoesNotImplyVisidonUse);
    Run("UnverifiedAbiCannotDispatch", UnverifiedAbiCannotDispatch);
    Run("WrongDomainCannotDispatch", WrongDomainCannotDispatch);
    Run("SyntheticFramesDeterministic", SyntheticFramesDeterministic);
    Run("AsymmetricChromaDetectsSwap", AsymmetricChromaDetectsSwap);
    Run("PoisonOutputRejected", PoisonOutputRejected);
    Run("SparseOutputRejected", SparseOutputRejected);
    Run("InputMutationRejected", InputMutationRejected);
    Run("WorkingCopyIsolationKeepsSourcesIntact",
        WorkingCopyIsolationKeepsSourcesIntact);
    Run("ReferenceCopyRejected", ReferenceCopyRejected);
    Run("UniformOutputWithOneVuPairRejected",
        UniformOutputWithOneVuPairRejected);
    Run("PartialChromaPoisonRejected", PartialChromaPoisonRejected);
    Run("ReferenceCopyWithSingleByteChangeRejected",
        ReferenceCopyWithSingleByteChangeRejected);
    Run("UnchangedOutputUnderExposurePerturbationUnproven",
        UnchangedOutputUnderExposurePerturbationUnproven);
    Run("OutputObservationAloneCannotConfirmProcessing",
        OutputObservationAloneCannotConfirmProcessing);
    Run("FirstVendorFailurePreserved", FirstVendorFailurePreserved);
    Run("ReleaseSuccessCannotMaskProcessFailure",
        ReleaseSuccessCannotMaskProcessFailure);
    Run("TimeoutDoesNotInvokeTeardownInFlight",
        TimeoutDoesNotInvokeTeardownInFlight);
    Run("ThreadGrowthRejected", ThreadGrowthRejected);
    Run("RssExactTwoMiBRejected", RssExactTwoMiBRejected);
    Run("LoaderReferenceGrowthRejected", LoaderReferenceGrowthRejected);
    Run("OneHundredSettledJobsRequired", OneHundredSettledJobsRequired);
    Run("NativeSymbolNamesMatchPinnedElf", NativeSymbolNamesMatchPinnedElf);
    Run("RearAndFrontResolveDistinctWrappers",
        RearAndFrontResolveDistinctWrappers);
    Run("WrapperReceivesNonNullContext", WrapperReceivesNonNullContext);
    Run("ArcDetectUsesObservedEvArguments",
        ArcDetectUsesObservedEvArguments);
    Run("ArcDetectRejectsInvalidShotCount",
        ArcDetectRejectsInvalidShotCount);
    Run("InitRequiresApprovedContext", InitRequiresApprovedContext);
    Run("UnreadablePropertyBlocksVendorLoad",
        UnreadablePropertyBlocksVendorLoad);
    Run("MissingCompletionStopsBeforeReuse",
        MissingCompletionStopsBeforeReuse);
    Run("MissingCompletionDoesNotEmitPass",
        MissingCompletionDoesNotEmitPass);
    Run("ResourceFailureObservableDespiteIncompleteCompletion",
        ResourceFailureObservableDespiteIncompleteCompletion);
    Run("RestoredBaselineCannotAuthorizeBufferInspection",
        RestoredBaselineCannotAuthorizeBufferInspection);
    Run("UnreleasedOwnershipStopsBeforeGuardInspection",
        UnreleasedOwnershipStopsBeforeGuardInspection);
    Run("ReleasedOwnershipAllowsStructuralInspection",
        ReleasedOwnershipAllowsStructuralInspection);
    Run("ThreadBaselineAloneCannotReleaseOwnership",
        ThreadBaselineAloneCannotReleaseOwnership);
    Run("BaselineRestorationCannotSetQuiescence",
        BaselineRestorationCannotSetQuiescence);
    Run("MissingReleaseEvidenceStopsLifecycleReuse",
        MissingReleaseEvidenceStopsLifecycleReuse);
    Run("VisidonDefaultsValidatesRequest",
        VisidonDefaultsValidatesRequest);
    Run("VisidonDefaultsRejectsIncompleteWrites",
        VisidonDefaultsRejectsIncompleteWrites);
    Run("UnevaluatedResourcesCannotPass", UnevaluatedResourcesCannotPass);
    Run("MixedResourceFailuresRemainObservable",
        MixedResourceFailuresRemainObservable);
    printf("SUMMARY passed=%d failed=%d\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
