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

#ifndef OPCAMERA_OP_HDR_ABI_H_
#define OPCAMERA_OP_HDR_ABI_H_

#include <stddef.h>
#include <stdint.h>

namespace oneplus {
namespace hdr {
namespace abi {

using Address32 = uint32_t;

constexpr uint32_t kVersion = 1;
constexpr uint32_t kWidth = 4608;
constexpr uint32_t kHeight = 3456;
constexpr uint32_t kFrameCount = 3;
constexpr size_t kSensorBytes = 8;
constexpr size_t kMetadataBytes = 0xab24;
constexpr uint32_t kRequestFormatProjectCandidate = 0x1001;
constexpr uint32_t kDescriptorSelectorZero = 0;
constexpr uint32_t kDescriptorSelectorOne = 1;
constexpr uint32_t kArcFormatSelectorZero = 0x802;
constexpr uint32_t kArcFormatSelectorOne = 0x801;
constexpr uint32_t kFacingBack = 0;
constexpr uint32_t kFacingFront = 1;

constexpr char kRearSensor[kSensorBytes] = {
    'i', 'm', 'x', '3', '9', '8', '\0', '\0'
};
constexpr char kFrontSensor[kSensorBytes] = {
    'i', 'm', 'x', '3', '7', '1', '\0', '\0'
};

constexpr uint8_t kNativeModuleSha256[32] = {
    0xaf, 0x31, 0xff, 0x17, 0xef, 0xac, 0xe3, 0xed,
    0xfa, 0x97, 0x68, 0xae, 0x84, 0x1a, 0x33, 0x67,
    0xa3, 0x54, 0x47, 0x2e, 0x94, 0x49, 0x35, 0xc7,
    0xc5, 0xdb, 0x5c, 0xe2, 0x94, 0xdd, 0x9a, 0x90
};

struct Plane32 {
    Address32 data;
    uint32_t offset;
    uint32_t stride;
    uint32_t scanlines;
    uint32_t width;
    uint32_t height;
    uint32_t bytes;
};

struct Frame32 {
    Plane32 y;
    Plane32 chroma;
    Address32 base;
    uint32_t bytes;
    uint32_t unknown40;
    uint32_t formatSelector;
};

struct Module32 {
    Address32 dispatch;
    Address32 release;
};

struct JobPrefix32 {
    uint32_t unknown00;
    char name04[0x20];
    char name24[0x80];
    uint32_t frameCount;
    uint32_t unknownA8;
    Address32 frames[kFrameCount];
    uint8_t reservedB8[0x118 - 0xb8];
    uint32_t rotationCandidate;
    uint8_t reserved11c[0x1bc - 0x11c];
    uint32_t word1bc;
    uint32_t word1c0;
    uint32_t word1c4;
    uint8_t reserved1c8[0x1d0 - 0x1c8];
    uint8_t metadata[kMetadataBytes];
    uint32_t isoCandidate;
};

struct VdMessage32 {
    char name00[0x80];
    char name80[0x20];
    Address32 framePointers;
    uint32_t frameCount;
    Address32 output;
    uint32_t cores;
    Address32 result;
};

struct ArcMessage32 {
    uint8_t prefix00[0x80];
    Address32 contiguousFrames;
    uint32_t frameCount;
    Address32 output;
    uint32_t word8c;
    uint32_t word90;
    Address32 result;
    uint32_t isoCandidate;
    char sensor9c[0x20];
    uint8_t metadata[kMetadataBytes];
    uint32_t rotationCandidate;
};

struct ArcImage32 {
    uint32_t format;
    uint32_t width;
    uint32_t height;
    Address32 planes[4];
    uint32_t pitches[4];
};

struct VdConfig32 {
    uint32_t words[15];
};

static_assert(sizeof(Address32) == 4, "address must be 32-bit");
static_assert(sizeof(Plane32) == 0x1c, "plane layout changed");
static_assert(sizeof(Frame32) == 0x48, "frame layout changed");
static_assert(offsetof(Frame32, chroma) == 0x1c, "frame chroma offset");
static_assert(offsetof(Frame32, base) == 0x38, "frame base offset");
static_assert(offsetof(Frame32, bytes) == 0x3c, "frame bytes offset");
static_assert(offsetof(Frame32, formatSelector) == 0x44,
              "frame selector offset");

static_assert(sizeof(Module32) == 8, "module layout changed");
static_assert(offsetof(JobPrefix32, name04) == 0x04, "name04 offset");
static_assert(offsetof(JobPrefix32, name24) == 0x24, "name24 offset");
static_assert(offsetof(JobPrefix32, frameCount) == 0xa4,
              "frame count offset");
static_assert(offsetof(JobPrefix32, frames) == 0xac, "frames offset");
static_assert(offsetof(JobPrefix32, rotationCandidate) == 0x118,
              "rotation offset");
static_assert(offsetof(JobPrefix32, word1bc) == 0x1bc, "word1bc offset");
static_assert(offsetof(JobPrefix32, word1c0) == 0x1c0, "word1c0 offset");
static_assert(offsetof(JobPrefix32, word1c4) == 0x1c4, "word1c4 offset");
static_assert(offsetof(JobPrefix32, metadata) == 0x1d0,
              "metadata offset");
static_assert(offsetof(JobPrefix32, isoCandidate) == 0xacf4,
              "iso offset");
static_assert(sizeof(JobPrefix32) == 0xacf8, "job layout changed");

static_assert(sizeof(VdMessage32) == 0xb4, "vd message layout changed");
static_assert(offsetof(VdMessage32, name00) == 0x00, "vd name00 offset");
static_assert(offsetof(VdMessage32, name80) == 0x80, "vd name80 offset");
static_assert(offsetof(VdMessage32, framePointers) == 0xa0,
              "vd frames offset");
static_assert(offsetof(VdMessage32, frameCount) == 0xa4,
              "vd count offset");
static_assert(offsetof(VdMessage32, output) == 0xa8, "vd output offset");
static_assert(offsetof(VdMessage32, cores) == 0xac, "vd cores offset");
static_assert(offsetof(VdMessage32, result) == 0xb0, "vd result offset");

static_assert(sizeof(ArcMessage32) == 0xabe4,
              "arc message layout changed");
static_assert(offsetof(ArcMessage32, prefix00) == 0x00,
              "arc prefix offset");
static_assert(offsetof(ArcMessage32, contiguousFrames) == 0x80,
              "arc frames offset");
static_assert(offsetof(ArcMessage32, frameCount) == 0x84,
              "arc count offset");
static_assert(offsetof(ArcMessage32, output) == 0x88,
              "arc output offset");
static_assert(offsetof(ArcMessage32, word8c) == 0x8c, "arc word8c offset");
static_assert(offsetof(ArcMessage32, word90) == 0x90, "arc word90 offset");
static_assert(offsetof(ArcMessage32, result) == 0x94, "arc result offset");
static_assert(offsetof(ArcMessage32, isoCandidate) == 0x98,
              "arc iso offset");
static_assert(offsetof(ArcMessage32, sensor9c) == 0x9c,
              "arc sensor offset");
static_assert(offsetof(ArcMessage32, metadata) == 0xbc,
              "arc metadata offset");
static_assert(offsetof(ArcMessage32, rotationCandidate) == 0xabe0,
              "arc rotation offset");

static_assert(sizeof(ArcImage32) == 0x2c, "arc image layout changed");
static_assert(offsetof(ArcImage32, planes) == 0x0c,
              "arc image planes offset");
static_assert(offsetof(ArcImage32, pitches) == 0x1c,
              "arc image pitches offset");
static_assert(sizeof(VdConfig32) == 0x3c, "vd config layout changed");

struct RequestV1 {
    uint32_t size;
    uint32_t version;
    uint32_t cameraId;
    uint32_t facing;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t yStride;
    uint32_t yScanlines;
    uint32_t uvStride;
    uint32_t uvScanlines;
    uint32_t frameCount;
    uint64_t exposureNs[4];
    uint32_t sensitivity[4];
    int32_t aeCompIndex[4];
    uint32_t aeLocked;
    uint32_t awbLocked;
    uint32_t flashFired;
    uint32_t rotation;
    uint32_t outputMaxBytes;
    char sensorName[8];
    uint8_t nativeModuleSha256[32];
    uint32_t reserved;
};

static_assert(offsetof(RequestV1, exposureNs) == 48,
              "request exposure offset");
static_assert(offsetof(RequestV1, sensorName) == 132,
              "request sensor offset");
static_assert(offsetof(RequestV1, nativeModuleSha256) == 140,
              "request hash offset");
static_assert(sizeof(RequestV1) == 176, "request layout changed");

}  // namespace abi
}  // namespace hdr
}  // namespace oneplus

#endif  // OPCAMERA_OP_HDR_ABI_H_
