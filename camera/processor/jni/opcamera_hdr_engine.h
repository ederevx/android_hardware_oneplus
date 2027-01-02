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

#ifndef OPCAMERA_HDR_ENGINE_H_
#define OPCAMERA_HDR_ENGINE_H_

#include <stddef.h>
#include <stdint.h>

namespace opcamera {
namespace hdr {

constexpr uint32_t kRouteRearArcSoft = 0;
constexpr uint32_t kRouteFrontVisidon = 1;
constexpr uint32_t kMaxHdrWidth = 4608;
constexpr uint32_t kMaxHdrHeight = 3456;
constexpr uint32_t kHdrFrameCount = 3;
constexpr uint32_t kHdrFrameBytes = kMaxHdrWidth * kMaxHdrHeight * 3 / 2;
constexpr uint64_t kDefaultDeadlineMs = 30000;

constexpr char kNativeModulePath[] = "/vendor/lib/libopcamera_native_modules.so";
constexpr char kRearCalibrationPath[] =
        "/vendor/etc/camera/ashdr/iso617_4608x3456.ncf";
constexpr char kFrontCalibrationPath[] =
        "/vendor/etc/camera/ashdr/ncf_pack_imx371.ncf";

enum HdrResult : int {
    kHdrOk = 0,
    kHdrInvalid = 1,
    kHdrUnqualified = 2,
    kHdrDigestMismatch = 3,
    kHdrCalibrationMissing = 4,
    kHdrBusy = 5,
    kHdrFailure = 6,
    kHdrOutputInvalid = 7,
    kHdrDeadline = 8,
    kHdrWrongDomain = 9,
};

enum class HdrDeviceVariant : uint32_t {
    Unknown = 0,
    Dumpling = 1,
    Cheeseburger = 2,
};

struct HdrQualificationRecord {
    HdrDeviceVariant variant;
    uint32_t route;
    uint32_t cameraId;
    uint32_t facing;
    uint32_t width;
    uint32_t height;
    char sensorName[8];
    uint8_t nativeModuleSha256[32];
    uint8_t calibrationSha256[32];
    bool wrapperCompletionProven;
    bool outputValidated;
};

struct HdrJob {
    uint32_t cameraId;
    uint32_t facing;
    uint32_t width;
    uint32_t height;
    uint32_t outMaxBytes;
    uint32_t flags;
    uint32_t frameCount;
    int32_t aeComp[3];
    uint64_t exposureNs[3];
    uint32_t sensitivity[3];
    // Canonical role order: dark, reference, light.
    char sensorName[8];
    uint8_t digest[32];
    uint64_t deadlineMs;
};

struct HdrEngineOps {
    void *(*open)(void *ctx, const char *name, int flags);
    void (*close)(void *ctx, void *handle);
    void *(*sym)(void *ctx, void *handle, const char *name);
    const char *(*error)(void *ctx);
    const char *(*symbol_source)(void *ctx, void *symbol);
    uint64_t (*monotonic_ms)(void *ctx);
    bool (*verify_file)(void *ctx, const char *path,
                        const uint8_t expected[32]);
    bool (*narrow_address)(void *ctx, const void *ptr, uint32_t *out);
    bool (*is_32bit)(void *ctx);
    bool (*debug_props_clear)(void *ctx);
    HdrDeviceVariant (*read_device_variant)(void *ctx);
    // Engine-owned vendor scratch. Vendor HDR APIs treat input images as
    // writable scratch/result storage; callers' buffers are never passed.
    void *(*alloc_scratch)(void *ctx, size_t bytes);
    void (*free_scratch)(void *ctx, void *ptr);
};

const HdrEngineOps &PlatformHdrEngineOps();
HdrDeviceVariant ReadHdrDeviceVariant();
HdrDeviceVariant ClassifyHdrDeviceVariant(const char *project_name,
                                          const char *variant,
                                          const char *status);
bool IsQualifiedHdrRecord(const HdrQualificationRecord &record,
                          HdrDeviceVariant runtime_variant);
const HdrQualificationRecord *HdrCandidateRecords();
size_t HdrCandidateRecordCount();

class HdrEngine {
  public:
    void Init(const HdrEngineOps &ops, void *ctx,
              const HdrQualificationRecord *records, size_t record_count);
    int Open();
    int Process(const HdrJob &job, const uint8_t *const frames[3],
                uint8_t *out);
    bool Close();

  private:
    void *Resolve(const char *name);
    const HdrQualificationRecord *FindRecord(const HdrJob &job) const;
    bool VerifyCalibration(const HdrQualificationRecord &record) const;

    HdrEngineOps ops_;
    void *ctx_;
    const HdrQualificationRecord *records_;
    size_t record_count_;
    void *native_handle_;
    void *init_rear_;
    void *wrapper_rear_;
    void *init_front_;
    void *wrapper_front_;
    bool opened_;
    bool in_flight_;
    uint8_t opened_module_sha256_[32];
};

}  // namespace hdr
}  // namespace opcamera

#endif  // OPCAMERA_HDR_ENGINE_H_
