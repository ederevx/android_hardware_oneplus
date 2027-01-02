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

#include "hdr_vendor.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace opcamera {
namespace hdr {

namespace {

constexpr size_t kMaxHashBytes = 128 * 1024 * 1024;
constexpr size_t kGuardCanaryBytes = 16;
constexpr uint8_t kGuardCanary = 0x6b;
constexpr int32_t kArcDetectMinimumEv = -3;
constexpr int32_t kArcDetectMaximumEv = 3;
constexpr int32_t kArcDetectEvStep = 1;

bool ShaFile(const char* path,
             uint64_t* size_out,
             uint8_t digest_out[32]) {
    FILE* file = fopen(path, "rb");
    if (file == nullptr) {
        return false;
    }
    Sha256Context sha;
    Sha256Init(&sha);
    uint64_t size = 0;
    uint8_t buffer[8192];
    for (;;) {
        const size_t read_bytes = fread(buffer, 1, sizeof(buffer), file);
        if (read_bytes > 0) {
            if (size + read_bytes > kMaxHashBytes) {
                fclose(file);
                return false;
            }
            Sha256Update(&sha, buffer, read_bytes);
            size += read_bytes;
        }
        if (read_bytes < sizeof(buffer)) {
            if (ferror(file)) {
                fclose(file);
                return false;
            }
            break;
        }
    }
    fclose(file);
    Sha256Final(&sha, digest_out);
    if (size_out != nullptr) {
        *size_out = size;
    }
    return true;
}

bool CanonicalPath(const char* path, char* out, size_t capacity) {
    if (path == nullptr || out == nullptr || capacity == 0) {
        return false;
    }
    char resolved[PATH_MAX];
    if (realpath(path, resolved) == nullptr) {
        return false;
    }
    const size_t length = strlen(resolved);
    if (length + 1 > capacity) {
        return false;
    }
    memcpy(out, resolved, length + 1);
    return true;
}

Result VerifyFile(const char* path,
                  const uint8_t expected[32],
                  uint64_t* size_out) {
    struct stat info = {};
    if (stat(path, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size <= 0 ||
        static_cast<uint64_t>(info.st_size) > kMaxHashBytes) {
        return Result::MissingCalibration;
    }
    uint64_t size = 0;
    uint8_t digest[32] = {};
    if (!ShaFile(path, &size, digest) || size == 0) {
        return Result::ResourceFailure;
    }
    if (size_out != nullptr) {
        *size_out = size;
    }
    if (memcmp(digest, expected, 32) != 0) {
        return Result::CalibrationMismatch;
    }
    return Result::Pass;
}

Result ResolveSymbol(void* handle,
                     const char* expected_path,
                     const char* symbol,
                     void** out) {
    if (handle == nullptr || expected_path == nullptr ||
        symbol == nullptr || out == nullptr) {
        return Result::InvalidRequest;
    }
    *out = nullptr;
    void* address = dlsym(handle, symbol);
    if (address == nullptr) {
        return Result::SymbolMismatch;
    }
    Dl_info info = {};
    if (dladdr(address, &info) == 0 || info.dli_fname == nullptr) {
        return Result::SymbolMismatch;
    }
    char expected_canonical[PATH_MAX];
    char actual_canonical[PATH_MAX];
    if (!CanonicalPath(expected_path, expected_canonical,
                       sizeof(expected_canonical)) ||
        !CanonicalPath(info.dli_fname, actual_canonical,
                       sizeof(actual_canonical)) ||
        strcmp(expected_canonical, actual_canonical) != 0) {
        return Result::SymbolMismatch;
    }
    *out = address;
    return Result::Pass;
}

bool AddressInExecutableModule(uint32_t address, const char* expected_path) {
    if (address == 0 || expected_path == nullptr) {
        return false;
    }
    const uint32_t target = address & ~1u;
    FILE* maps = fopen("/proc/self/maps", "r");
    if (maps == nullptr) {
        return false;
    }
    char expected_canonical[PATH_MAX];
    if (!CanonicalPath(expected_path, expected_canonical,
                       sizeof(expected_canonical))) {
        fclose(maps);
        return false;
    }
    char line[4096];
    bool found = false;
    while (fgets(line, sizeof(line), maps) != nullptr) {
        unsigned long start = 0;
        unsigned long end = 0;
        char perms[8] = {};
        char path[PATH_MAX] = {};
        const int fields = sscanf(line, "%lx-%lx %7s %*s %*s %*s %4095[^\n]",
                                  &start, &end, perms, path);
        if (fields != 4 || target < start || target >= end ||
            strlen(perms) < 3 || perms[2] != 'x') {
            continue;
        }
        char* name = path;
        while (*name == ' ' || *name == '\t') {
            ++name;
        }
        char actual_canonical[PATH_MAX];
        if (CanonicalPath(name, actual_canonical, sizeof(actual_canonical)) &&
            strcmp(expected_canonical, actual_canonical) == 0) {
            found = true;
            break;
        }
    }
    fclose(maps);
    return found;
}

class GuardedRecord final {
  public:
    GuardedRecord() = default;
    ~GuardedRecord() { Release(); }

    GuardedRecord(const GuardedRecord&) = delete;
    GuardedRecord& operator=(const GuardedRecord&) = delete;

    bool Allocate(size_t size) {
        Release();
        if (size == 0) {
            return false;
        }
        const long page_value = sysconf(_SC_PAGESIZE);
        if (page_value <= 0 || page_value > 65536) {
            return false;
        }
        page_size_ = static_cast<size_t>(page_value);
        if (size > SIZE_MAX - kGuardCanaryBytes) {
            return false;
        }
        const size_t padded = size + kGuardCanaryBytes;
        if (padded > SIZE_MAX - (page_size_ - 1)) {
            return false;
        }
        accessible_ = (padded + page_size_ - 1) & ~(page_size_ - 1);
        if (accessible_ == 0 || accessible_ > SIZE_MAX - page_size_ * 2) {
            return false;
        }
        mapping_bytes_ = page_size_ + accessible_ + page_size_;
        mapping_ = mmap(nullptr, mapping_bytes_,
                        PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapping_ == MAP_FAILED) {
            mapping_ = nullptr;
            return false;
        }
        uint8_t* base = static_cast<uint8_t*>(mapping_);
        if (mprotect(base, page_size_, PROT_NONE) != 0 ||
            mprotect(base + page_size_ + accessible_, page_size_,
                     PROT_NONE) != 0) {
            Release();
            return false;
        }
        data_ = base + page_size_;
        size_ = size;
        memset(data_, 0, accessible_);
        memset(data_ + size_, kGuardCanary, accessible_ - size_);
        return true;
    }

    void* data() { return data_; }
    const void* data() const { return data_; }

    bool Intact() const {
        if (data_ == nullptr || accessible_ < size_ + kGuardCanaryBytes) {
            return false;
        }
        for (size_t i = size_; i < accessible_; ++i) {
            if (data_[i] != kGuardCanary) {
                return false;
            }
        }
        return true;
    }

    void Release() {
        if (mapping_ != nullptr) {
            munmap(mapping_, mapping_bytes_);
        }
        mapping_ = nullptr;
        mapping_bytes_ = 0;
        data_ = nullptr;
        size_ = 0;
        accessible_ = 0;
        page_size_ = 0;
    }

  private:
    void* mapping_ = nullptr;
    size_t mapping_bytes_ = 0;
    uint8_t* data_ = nullptr;
    size_t size_ = 0;
    size_t accessible_ = 0;
    size_t page_size_ = 0;
};

}  // namespace

const char* InitModuleSymbol(Route route) {
    switch (route) {
        case Route::RearArcSoft: return "init_op_hdr_module";
        case Route::FrontVisidon: return "init_op_vdhdr_module";
    }
    return nullptr;
}

const char* WrapperSymbol(Route route) {
    switch (route) {
        case Route::RearArcSoft: return "do_hdr";
        case Route::FrontVisidon: return "do_vdhdr";
    }
    return nullptr;
}

Result VerifyFileHash(const char* path,
                      const uint8_t expected[32],
                      uint64_t* size_out,
                      uint8_t digest_out[32]) {
    if (path == nullptr || expected == nullptr) {
        return Result::InvalidRequest;
    }
    struct stat info = {};
    if (stat(path, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size <= 0 ||
        static_cast<uint64_t>(info.st_size) > kMaxHashBytes) {
        return Result::MissingCalibration;
    }
    uint64_t size = 0;
    uint8_t digest[32] = {};
    if (!ShaFile(path, &size, digest) || size == 0) {
        return Result::ResourceFailure;
    }
    if (size_out != nullptr) {
        *size_out = size;
    }
    if (digest_out != nullptr) {
        memcpy(digest_out, digest, 32);
    }
    if (memcmp(digest, expected, 32) != 0) {
        return Result::CalibrationMismatch;
    }
    return Result::Pass;
}

bool ProbeCalibrationFile(void* ctx,
                          const char* path,
                          CalibrationFileEvidence* evidence) {
    (void)ctx;
    if (path == nullptr || evidence == nullptr) {
        return false;
    }
    *evidence = CalibrationFileEvidence{};
    struct stat info = {};
    if (stat(path, &info) != 0) {
        return true;
    }
    evidence->exists = true;
    evidence->regular = S_ISREG(info.st_mode);
    evidence->size = info.st_size > 0 ?
            static_cast<uint64_t>(info.st_size) : 0;
    evidence->inode = static_cast<uint64_t>(info.st_ino);
    evidence->device = static_cast<uint64_t>(info.st_dev);
    if (!evidence->regular || access(path, R_OK) != 0) {
        return true;
    }
    FILE* file = fopen(path, "rb");
    if (file == nullptr) {
        return true;
    }
    Sha256Context sha;
    Sha256Init(&sha);
    uint8_t buffer[8192];
    uint64_t total = 0;
    bool read_ok = true;
    for (;;) {
        const size_t read_bytes = fread(buffer, 1, sizeof(buffer), file);
        if (read_bytes > 0) {
            if (total + read_bytes > kMaxCalibrationBytes + 8192) {
                read_ok = false;
                break;
            }
            Sha256Update(&sha, buffer, read_bytes);
            total += read_bytes;
        }
        if (read_bytes < sizeof(buffer)) {
            if (ferror(file)) {
                read_ok = false;
            }
            break;
        }
    }
    fclose(file);
    if (!read_ok) {
        return true;
    }
    evidence->readable = true;
    Sha256Final(&sha, evidence->sha256);
    return true;
}

Result VendorLibraries::VerifyFiles() const {
    const char* paths[] = {kVendorNativePath, kArcLibraryPath,
                           kVdLibraryPath};
    const uint8_t* hashes[] = {
        abi::kNativeModuleSha256,
        kArcSoftLibrarySha256,
        kVdLibrarySha256,
    };
    for (size_t i = 0; i < 3; ++i) {
        const Result result = VerifyFile(paths[i], hashes[i], nullptr);
        if (result != Result::Pass) {
            return result;
        }
    }
    return Result::Pass;
}

Result VendorLibraries::OpenForRoute(Route route,
                                     bool include_route_library) {
    if (opened_) {
        return Result::InvalidRequest;
    }
    if (route != Route::RearArcSoft && route != Route::FrontVisidon) {
        return Result::UnknownAbi;
    }
    symbols_ = VendorSymbols{};
    route_ = route;
    opened_ = false;
    resolved_ = false;
    quiescent_ = false;
    ledger_ = LoaderLedger{};
    void* native = dlopen(kVendorNativePath, RTLD_NOW | RTLD_LOCAL);
    ledger_.RecordOpen(native != nullptr);
    if (native == nullptr) {
        return Result::SymbolMismatch;
    }
    symbols_.native_handle = native;
    symbols_.native_opened = true;
    if (!include_route_library) {
        opened_ = true;
        return Result::Pass;
    }
    const char* route_path = route == Route::RearArcSoft ?
            kArcLibraryPath : kVdLibraryPath;
    void* route_handle = dlopen(route_path, RTLD_NOW | RTLD_LOCAL);
    ledger_.RecordOpen(route_handle != nullptr);
    if (route_handle == nullptr) {
        dlclose(native);
        ledger_.RecordClose(true);
        symbols_ = VendorSymbols{};
        return Result::SymbolMismatch;
    }
    symbols_.route_handle = route_handle;
    symbols_.route_opened = true;
    opened_ = true;
    return Result::Pass;
}

Result VendorLibraries::ResolveForRoute(Route route) {
    if (!opened_ || route != route_) {
        return Result::InvalidRequest;
    }
    const char* init_symbol = InitModuleSymbol(route);
    const char* wrapper_symbol = WrapperSymbol(route);
    if (init_symbol == nullptr || wrapper_symbol == nullptr) {
        return Result::UnknownAbi;
    }
    Result result = ResolveSymbol(symbols_.native_handle, kVendorNativePath,
                                  init_symbol,
                                  reinterpret_cast<void**>(
                                          &symbols_.init_module));
    if (result != Result::Pass) {
        return result;
    }
    result = ResolveSymbol(symbols_.native_handle, kVendorNativePath,
                           wrapper_symbol,
                           reinterpret_cast<void**>(
                                   &symbols_.run_wrapper));
    if (result != Result::Pass) {
        return result;
    }
    if (symbols_.route_opened) {
        if (route == Route::RearArcSoft) {
            void** destinations[] = {
                reinterpret_cast<void**>(&symbols_.arc_init),
                reinterpret_cast<void**>(&symbols_.arc_detect),
                reinterpret_cast<void**>(&symbols_.arc_process),
                reinterpret_cast<void**>(&symbols_.arc_uninit),
            };
            for (size_t i = 0; i < sizeof(destinations) /
                                        sizeof(destinations[0]); ++i) {
                result = ResolveSymbol(symbols_.route_handle,
                                       kArcLibraryPath,
                                       kArcRequiredSymbols[i],
                                       destinations[i]);
                if (result != Result::Pass) {
                    return result;
                }
            }
        } else {
            void** destinations[] = {
                reinterpret_cast<void**>(&symbols_.vd_defaults),
                reinterpret_cast<void**>(&symbols_.vd_init),
                reinterpret_cast<void**>(&symbols_.vd_add_frame),
                reinterpret_cast<void**>(&symbols_.vd_set_reference),
                reinterpret_cast<void**>(&symbols_.vd_process),
                reinterpret_cast<void**>(&symbols_.vd_release),
            };
            for (size_t i = 0; i < sizeof(destinations) /
                                        sizeof(destinations[0]); ++i) {
                result = ResolveSymbol(symbols_.route_handle,
                                       kVdLibraryPath,
                                       kVdRequiredSymbols[i],
                                       destinations[i]);
                if (result != Result::Pass) {
                    return result;
                }
            }
        }
    }
    resolved_ = true;
    return Result::Pass;
}

Result VendorLibraries::CloseAfterQuiescence() {
    if (!opened_) {
        return Result::Pass;
    }
    if (!quiescent_) {
        return Result::EvidenceMissing;
    }
    bool ok = true;
    if (symbols_.route_opened) {
        if (dlclose(symbols_.route_handle) != 0) {
            ok = false;
        }
        ledger_.RecordClose(ok);
        symbols_.route_handle = nullptr;
        symbols_.route_opened = false;
    }
    if (symbols_.native_opened) {
        if (dlclose(symbols_.native_handle) != 0) {
            ok = false;
        }
        ledger_.RecordClose(ok);
        symbols_.native_handle = nullptr;
        symbols_.native_opened = false;
    }
    opened_ = false;
    resolved_ = false;
    quiescent_ = false;
    return ok ? Result::Pass : Result::ResourceFailure;
}

void VendorLibraries::MarkQuiescent() {
    quiescent_ = true;
}

const VendorSymbols& VendorLibraries::Symbols() const {
    return symbols_;
}

const LoaderLedger& VendorLibraries::Ledger() const {
    return ledger_;
}

bool VendorLibraries::quiescent() const {
    return quiescent_;
}

WrapperProbe::WrapperProbe(const VendorSymbols& symbols) : symbols_(symbols) {}

Result WrapperProbe::RunInitOnly(Route route) {
    if (route != Route::RearArcSoft && route != Route::FrontVisidon) {
        return Result::UnknownAbi;
    }
    if (symbols_.init_module == nullptr) {
        return Result::SymbolMismatch;
    }
    abi::Module32* module = symbols_.init_module();
    if (module == nullptr) {
        return Result::VendorFailure;
    }
    if (module->dispatch == 0 || module->release == 0 ||
        !AddressInExecutableModule(module->dispatch, kVendorNativePath) ||
        !AddressInExecutableModule(module->release, kVendorNativePath)) {
        return Result::SymbolMismatch;
    }
    // Initialization was observed; release calling convention and ownership
    // are not yet established, so do not invoke release and do not claim
    // successful initialization.
    return Result::EvidenceMissing;
}

Result WrapperProbe::RunJob(Route route,
                            abi::JobPrefix32* job,
                            abi::Frame32* output,
                            void* service_context,
                            CompletionEvidence* evidence) {
    if (route != Route::RearArcSoft && route != Route::FrontVisidon) {
        return Result::UnknownAbi;
    }
    if (job == nullptr || output == nullptr || service_context == nullptr ||
        evidence == nullptr) {
        return Result::InvalidRequest;
    }
    *evidence = CompletionEvidence{};
    if (symbols_.run_wrapper == nullptr) {
        return Result::SymbolMismatch;
    }
    symbols_.run_wrapper(job, output, service_context);
    evidence->call_returned = true;
    return Result::EvidenceMissing;
}

ArcSoftProbe::ArcSoftProbe(const VendorSymbols& symbols) : symbols_(symbols) {}

Result ArcSoftProbe::RunDetect(const abi::ArcImage32& image,
                               int32_t* raw_status,
                               int32_t* shot_count,
                               int32_t shots[3]) {
    if (raw_status == nullptr || shot_count == nullptr || shots == nullptr) {
        return Result::InvalidRequest;
    }
    *raw_status = -1;
    *shot_count = -1;
    shots[0] = 0;
    shots[1] = 0;
    shots[2] = 0;
    if (symbols_.arc_detect == nullptr) {
        return Result::SymbolMismatch;
    }
    struct DetectOutput {
        int32_t count;
        int32_t shots[3];
    };
    GuardedRecord image_record;
    GuardedRecord output_record;
    if (!image_record.Allocate(sizeof(abi::ArcImage32)) ||
        !output_record.Allocate(sizeof(DetectOutput))) {
        return Result::ResourceFailure;
    }
    memcpy(image_record.data(), &image, sizeof(image));
    DetectOutput* out = static_cast<DetectOutput*>(output_record.data());
    const int32_t status = symbols_.arc_detect(
            static_cast<abi::ArcImage32*>(image_record.data()),
            kArcDetectMinimumEv, kArcDetectMaximumEv, kArcDetectEvStep,
            &out->count, out->shots);
    const bool intact =
            image_record.Intact() && output_record.Intact();
    *raw_status = status;
    *shot_count = out->count;
    shots[0] = out->shots[0];
    shots[1] = out->shots[1];
    shots[2] = out->shots[2];
    if (!intact) {
        return Result::Corruption;
    }
    if (status != 0) {
        return Result::VendorFailure;
    }
    if (out->count < 0 ||
        out->count > static_cast<int32_t>(abi::kFrameCount)) {
        return Result::UnknownAbi;
    }
    if (out->count != static_cast<int32_t>(abi::kFrameCount)) {
        return Result::EvidenceMissing;
    }
    return Result::Pass;
}

Result ArcSoftProbe::RunProcessing() {
    // Direct arcsoft_hdr_process record layout remains unverified; do not
    // call the export.
    return Result::UnknownAbi;
}

VisidonProbe::VisidonProbe(const VendorSymbols& symbols) : symbols_(symbols) {}

Result VisidonProbe::RunDefaults(abi::VdConfig32* config,
                                 uint32_t width,
                                 uint32_t height,
                                 uint32_t frame_count,
                                 VisidonDefaultsObservation* observation) {
    if (config == nullptr || observation == nullptr ||
        width == 0 || height == 0 || frame_count == 0) {
        return Result::InvalidRequest;
    }
    memset(config, 0, sizeof(*config));
    *observation = VisidonDefaultsObservation{};
    if (symbols_.vd_defaults == nullptr) {
        return Result::SymbolMismatch;
    }
    GuardedRecord record;
    if (!record.Allocate(sizeof(*config))) {
        return Result::ResourceFailure;
    }
    constexpr uint32_t kSentinel = 0xa5a5a5a5u;
    memset(record.data(), 0xa5, sizeof(*config));
    symbols_.vd_defaults(static_cast<abi::VdConfig32*>(record.data()),
                         width, height);
    const bool intact = record.Intact();
    memcpy(config, record.data(), sizeof(*config));
    if (!intact) {
        return Result::Corruption;
    }
    uint32_t write_mask = 0;
    for (size_t i = 0; i < 15; ++i) {
        if (config->words[i] != kSentinel) {
            write_mask |= 1u << i;
        }
    }
    observation->write_mask = write_mask;
    observation->unresolved_mask = (~write_mask) & 0x7fffu;
    return VisidonDefaultsPolicy::Validate(
            *config, width, height, frame_count, *observation);
}

Result VisidonProbe::RunProcessing(SyntheticFrames* frames,
                                   uint32_t cores,
                                   VdStageResults* stages) {
    if (frames == nullptr || stages == nullptr || cores == 0) {
        return Result::InvalidRequest;
    }
    *stages = VdStageResults{};
    (void)symbols_;
    // Direct Visidon calls remain disabled until the compiled ARM call
    // sequence for pixel buffers and stage arguments has been inspected.
    return Result::UnknownAbi;
}

}  // namespace hdr
}  // namespace opcamera
