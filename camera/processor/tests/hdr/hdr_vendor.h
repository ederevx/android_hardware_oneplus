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

#ifndef OPCAMERA_HDR_VENDOR_H_
#define OPCAMERA_HDR_VENDOR_H_

#include "hdr_fixture.h"
#include "op_hdr_abi.h"

#include <stddef.h>
#include <stdint.h>

namespace opcamera {
namespace hdr {
constexpr char kVendorNativePath[] =
        "/vendor/lib/libopcamera_native_modules.so";
constexpr char kArcLibraryPath[] =
        "/vendor/lib/libarcsoft_hdr_denoise_api.so";
constexpr char kVdLibraryPath[] =
        "/vendor/lib/libVDHDRAPI.so";

namespace candidate {

using InitModule = abi::Module32* (*)();
using RunWrapper = void (*)(abi::JobPrefix32*,
                            abi::Frame32*,
                            void*);

using ArcInit = int32_t (*)(void**, int32_t, int32_t);
using ArcDetect = int32_t (*)(abi::ArcImage32*,
                              int32_t,
                              int32_t,
                              int32_t,
                              int32_t*,
                              int32_t*);
using ArcProcess = int32_t (*)(void*, void*, void*, void*);
using ArcUninit = void (*)(void**);

using VdDefaults = void (*)(abi::VdConfig32*, uint32_t, uint32_t);
using VdInit = int32_t (*)(abi::VdConfig32, uint32_t, void**);
using VdAddFrame = int32_t (*)(void*, void*);
using VdSetReference = int32_t (*)(int32_t, void*);
using VdProcess = int32_t (*)(void*, void*);
using VdRelease = int32_t (*)(void**);

}  // namespace candidate

constexpr uint8_t kArcSoftLibrarySha256[32] = {
    0x38, 0x87, 0x63, 0x78, 0xea, 0x62, 0x6d, 0xe3,
    0x11, 0xe9, 0xf7, 0x1b, 0x4c, 0x67, 0x89, 0x90,
    0x3e, 0x37, 0x24, 0x60, 0x33, 0xb6, 0x31, 0xed,
    0x8b, 0x43, 0x90, 0x60, 0x8e, 0x3e, 0x2e, 0xc9
};

constexpr uint8_t kVdLibrarySha256[32] = {
    0x30, 0xca, 0x7d, 0xe7, 0xbe, 0xeb, 0x55, 0x96,
    0xaf, 0xb4, 0xe3, 0x57, 0x81, 0x82, 0xb3, 0x44,
    0xbf, 0x1a, 0x5d, 0xbb, 0x9b, 0x7b, 0x73, 0x5d,
    0x51, 0x51, 0x8a, 0x30, 0xc7, 0x35, 0x6f, 0xbb
};

constexpr uint32_t kVdStageInitialize = 1u << 0;
constexpr uint32_t kVdStageAddFrame = 1u << 1;
constexpr uint32_t kVdStageReference = 1u << 2;
constexpr uint32_t kVdStageProcess = 1u << 3;
constexpr uint32_t kVdStageRelease = 1u << 4;

struct SymbolRequirement {
    const char* library;
    const char* name;
};

constexpr const char* kArcRequiredSymbols[] = {
    "hdrApiInit",
    "hdrApiParameterDetect",
    "hdrApiProcess",
    "hdrApiUninit",
};

constexpr const char* kVdRequiredSymbols[] = {
    "VDHDRGetDefaultParams",
    "VDInitializeHDRWithCores",
    "VDHDR_AddFrame",
    "VDHDR_SetFaceProcessingReferenceFrameMode",
    "VDHDR_Process",
    "VDReleaseHDR",
};

constexpr SymbolRequirement kRequiredSymbols[] = {
    {kVendorNativePath, "init_op_hdr_module"},
    {kVendorNativePath, "init_op_vdhdr_module"},
    {kVendorNativePath, "do_hdr"},
    {kVendorNativePath, "do_vdhdr"},
    {kArcLibraryPath, "hdrApiInit"},
    {kArcLibraryPath, "hdrApiParameterDetect"},
    {kArcLibraryPath, "hdrApiProcess"},
    {kArcLibraryPath, "hdrApiUninit"},
    {kVdLibraryPath, "VDHDRGetDefaultParams"},
    {kVdLibraryPath, "VDInitializeHDRWithCores"},
    {kVdLibraryPath, "VDHDR_AddFrame"},
    {kVdLibraryPath, "VDHDR_SetFaceProcessingReferenceFrameMode"},
    {kVdLibraryPath, "VDHDR_Process"},
    {kVdLibraryPath, "VDReleaseHDR"},
};

constexpr size_t kRequiredSymbolCount =
        sizeof(kRequiredSymbols) / sizeof(kRequiredSymbols[0]);

const char* InitModuleSymbol(Route route);
const char* WrapperSymbol(Route route);

struct VendorSymbols {
    void* native_handle = nullptr;
    void* route_handle = nullptr;
    bool native_opened = false;
    bool route_opened = false;
    candidate::InitModule init_module = nullptr;
    candidate::RunWrapper run_wrapper = nullptr;
    candidate::ArcInit arc_init = nullptr;
    candidate::ArcDetect arc_detect = nullptr;
    candidate::ArcProcess arc_process = nullptr;
    candidate::ArcUninit arc_uninit = nullptr;
    candidate::VdDefaults vd_defaults = nullptr;
    candidate::VdInit vd_init = nullptr;
    candidate::VdAddFrame vd_add_frame = nullptr;
    candidate::VdSetReference vd_set_reference = nullptr;
    candidate::VdProcess vd_process = nullptr;
    candidate::VdRelease vd_release = nullptr;
};

struct VdStageResults {
    int32_t initialize = 0;
    int32_t add_frame[abi::kFrameCount] = {};
    int32_t reference_mode = 0;
    int32_t process = 0;
    int32_t release = 0;
    uint32_t attempted_mask = 0;
    uint32_t successful_mask = 0;
};

class VendorLibraries final {
  public:
    VendorLibraries() = default;
    ~VendorLibraries() = default;

    VendorLibraries(const VendorLibraries&) = delete;
    VendorLibraries& operator=(const VendorLibraries&) = delete;

    Result VerifyFiles() const;
    Result OpenForRoute(Route route, bool include_route_library);
    Result ResolveForRoute(Route route);
    Result CloseAfterQuiescence();
    void MarkQuiescent();
    const VendorSymbols& Symbols() const;
    const LoaderLedger& Ledger() const;
    bool quiescent() const;

  private:
    VendorSymbols symbols_ = {};
    Route route_ = Route::RearArcSoft;
    bool opened_ = false;
    bool resolved_ = false;
    bool quiescent_ = false;
    LoaderLedger ledger_ = {};
};

class WrapperProbe final {
  public:
    explicit WrapperProbe(const VendorSymbols& symbols);

    Result RunInitOnly(Route route);
    Result RunJob(Route route,
                  abi::JobPrefix32* job,
                  abi::Frame32* output,
                  void* service_context,
                  CompletionEvidence* evidence);

  private:
    const VendorSymbols& symbols_;
};

class ArcSoftProbe final {
  public:
    explicit ArcSoftProbe(const VendorSymbols& symbols);

    Result RunDetect(const abi::ArcImage32& image,
                     int32_t* raw_status,
                     int32_t* shot_count,
                     int32_t shots[3]);
    Result RunProcessing();

  private:
    const VendorSymbols& symbols_;
};

class VisidonProbe final {
  public:
    explicit VisidonProbe(const VendorSymbols& symbols);

    Result RunDefaults(abi::VdConfig32* config,
                       uint32_t width,
                       uint32_t height,
                       uint32_t frame_count,
                       VisidonDefaultsObservation* observation);
    Result RunProcessing(SyntheticFrames* frames,
                         uint32_t cores,
                         VdStageResults* stages);

  private:
    const VendorSymbols& symbols_;
};

bool ProbeCalibrationFile(void* ctx,
                          const char* path,
                          CalibrationFileEvidence* evidence);
Result VerifyFileHash(const char* path,
                      const uint8_t expected[32],
                      uint64_t* size_out = nullptr,
                      uint8_t digest_out[32] = nullptr);

}  // namespace hdr
}  // namespace opcamera

#endif  // OPCAMERA_HDR_VENDOR_H_
