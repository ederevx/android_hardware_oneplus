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

constexpr char kNativePath[] =
        "/vendor/lib/libopcamera_native_modules.so";
constexpr char kArcPath[] =
        "/vendor/lib/libarcsoft_hdr_denoise_api.so";
constexpr char kVdPath[] =
        "/vendor/lib/libVDHDRAPI.so";
constexpr size_t kMaxHashBytes = 128 * 1024 * 1024;
constexpr size_t kGuardCanaryBytes = 16;
constexpr uint8_t kGuardCanary = 0x6b;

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

struct Sha256 {
    uint32_t state[8];
    uint64_t total;
    uint8_t buffer[64];
    size_t used;

    void Init() {
        state[0] = 0x6a09e667u;
        state[1] = 0xbb67ae85u;
        state[2] = 0x3c6ef372u;
        state[3] = 0xa54ff53au;
        state[4] = 0x510e527fu;
        state[5] = 0x9b05688cu;
        state[6] = 0x1f83d9abu;
        state[7] = 0x5be0cd19u;
        total = 0;
        used = 0;
    }

    void Transform(const uint8_t block[64]) {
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
        uint32_t a = state[0];
        uint32_t b = state[1];
        uint32_t c = state[2];
        uint32_t d = state[3];
        uint32_t e = state[4];
        uint32_t f = state[5];
        uint32_t g = state[6];
        uint32_t h = state[7];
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
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        state[5] += f;
        state[6] += g;
        state[7] += h;
    }

    void Update(const uint8_t* data, size_t size) {
        total += size;
        while (size > 0) {
            const size_t chunk = size < 64 - used ? size : 64 - used;
            memcpy(buffer + used, data, chunk);
            used += chunk;
            data += chunk;
            size -= chunk;
            if (used == 64) {
                Transform(buffer);
                used = 0;
            }
        }
    }

    void Final(uint8_t out[32]) {
        const uint64_t bits = total * 8;
        const uint8_t pad = 0x80;
        Update(&pad, 1);
        const uint8_t zero = 0;
        while (used != 56) {
            Update(&zero, 1);
        }
        uint8_t length[8];
        for (size_t i = 0; i < 8; ++i) {
            length[i] = static_cast<uint8_t>(bits >> (56 - i * 8));
        }
        Update(length, 8);
        for (size_t i = 0; i < 8; ++i) {
            out[i * 4] = static_cast<uint8_t>(state[i] >> 24);
            out[i * 4 + 1] = static_cast<uint8_t>(state[i] >> 16);
            out[i * 4 + 2] = static_cast<uint8_t>(state[i] >> 8);
            out[i * 4 + 3] = static_cast<uint8_t>(state[i]);
        }
    }
};

bool ShaFile(const char* path,
             uint64_t* size_out,
             uint8_t digest_out[32]) {
    FILE* file = fopen(path, "rb");
    if (file == nullptr) {
        return false;
    }
    Sha256 sha;
    sha.Init();
    uint64_t size = 0;
    uint8_t buffer[8192];
    for (;;) {
        const size_t read_bytes = fread(buffer, 1, sizeof(buffer), file);
        if (read_bytes > 0) {
            if (size + read_bytes > kMaxHashBytes) {
                fclose(file);
                return false;
            }
            sha.Update(buffer, read_bytes);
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
    sha.Final(digest_out);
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
    Sha256 sha;
    sha.Init();
    uint8_t buffer[8192];
    uint64_t total = 0;
    bool read_ok = true;
    for (;;) {
        const size_t read_bytes = fread(buffer, 1, sizeof(buffer), file);
        if (read_bytes > 0) {
            if (total + read_bytes > 16 * 1024 * 1024 + 8192) {
                read_ok = false;
                break;
            }
            sha.Update(buffer, read_bytes);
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
    sha.Final(evidence->sha256);
    return true;
}

Result VendorLibraries::VerifyFiles() const {
    const char* paths[] = {kNativePath, kArcPath, kVdPath};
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
    if (route != Route::RearArcSoft && route != Route::FrontVisidon) {
        return Result::UnknownAbi;
    }
    symbols_ = VendorSymbols{};
    route_ = route;
    opened_ = false;
    resolved_ = false;
    quiescent_ = false;
    ledger_ = LoaderLedger{};
    void* native = dlopen(kNativePath, RTLD_NOW | RTLD_LOCAL);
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
    const char* route_path = route == Route::RearArcSoft ? kArcPath : kVdPath;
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
    Result result = Result::Pass;
    result = ResolveSymbol(symbols_.native_handle, kNativePath,
                           "oneplus_hdr_init_module",
                           reinterpret_cast<void**>(
                                   &symbols_.init_module));
    if (result != Result::Pass) {
        return result;
    }
    result = ResolveSymbol(symbols_.native_handle, kNativePath,
                           "oneplus_hdr_release_module",
                           reinterpret_cast<void**>(
                                   &symbols_.release_module));
    if (result != Result::Pass) {
        return result;
    }
    result = ResolveSymbol(symbols_.native_handle, kNativePath,
                           "oneplus_hdr_do_hdr",
                           reinterpret_cast<void**>(
                                   &symbols_.run_wrapper));
    if (result != Result::Pass) {
        return result;
    }
    if (symbols_.route_opened) {
        if (route == Route::RearArcSoft) {
            result = ResolveSymbol(symbols_.route_handle, kArcPath,
                                   "arcsoft_hdr_init",
                                   reinterpret_cast<void**>(
                                           &symbols_.arc_init));
            if (result == Result::Pass) {
                result = ResolveSymbol(symbols_.route_handle, kArcPath,
                                       "arcsoft_hdr_detect",
                                       reinterpret_cast<void**>(
                                               &symbols_.arc_detect));
            }
            if (result == Result::Pass) {
                result = ResolveSymbol(symbols_.route_handle, kArcPath,
                                       "arcsoft_hdr_process",
                                       reinterpret_cast<void**>(
                                               &symbols_.arc_process));
            }
            if (result == Result::Pass) {
                result = ResolveSymbol(symbols_.route_handle, kArcPath,
                                       "arcsoft_hdr_uninit",
                                       reinterpret_cast<void**>(
                                               &symbols_.arc_uninit));
            }
        } else {
            result = ResolveSymbol(symbols_.route_handle, kVdPath,
                                   "vdhdr_get_defaults",
                                   reinterpret_cast<void**>(
                                           &symbols_.vd_defaults));
            if (result == Result::Pass) {
                result = ResolveSymbol(symbols_.route_handle, kVdPath,
                                       "vdhdr_init",
                                       reinterpret_cast<void**>(
                                               &symbols_.vd_init));
            }
            if (result == Result::Pass) {
                result = ResolveSymbol(symbols_.route_handle, kVdPath,
                                       "vdhdr_add_frame",
                                       reinterpret_cast<void**>(
                                               &symbols_.vd_add_frame));
            }
            if (result == Result::Pass) {
                result = ResolveSymbol(symbols_.route_handle, kVdPath,
                                       "vdhdr_set_reference",
                                       reinterpret_cast<void**>(
                                               &symbols_.vd_set_reference));
            }
            if (result == Result::Pass) {
                result = ResolveSymbol(symbols_.route_handle, kVdPath,
                                       "vdhdr_process",
                                       reinterpret_cast<void**>(
                                               &symbols_.vd_process));
            }
            if (result == Result::Pass) {
                result = ResolveSymbol(symbols_.route_handle, kVdPath,
                                       "vdhdr_release",
                                       reinterpret_cast<void**>(
                                               &symbols_.vd_release));
            }
        }
        if (result != Result::Pass) {
            return result;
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
        !AddressInExecutableModule(module->dispatch, kNativePath) ||
        !AddressInExecutableModule(module->release, kNativePath)) {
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
                            CompletionEvidence* evidence) {
    if (route != Route::RearArcSoft && route != Route::FrontVisidon) {
        return Result::UnknownAbi;
    }
    if (job == nullptr || output == nullptr || evidence == nullptr) {
        return Result::InvalidRequest;
    }
    *evidence = CompletionEvidence{};
    if (symbols_.run_wrapper == nullptr) {
        return Result::SymbolMismatch;
    }
    symbols_.run_wrapper(job, output, nullptr);
    evidence->call_returned = true;
    // Wrapper return type is void and no processing status, worker
    // quiescence, or ownership release evidence is exposed.
    evidence->processing_succeeded = false;
    evidence->worker_quiescent = false;
    evidence->ownership_released = false;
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
            160, 120, 0, &out->count, out->shots);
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
    return status == 0 ? Result::Pass : Result::VendorFailure;
}

Result ArcSoftProbe::RunProcessing() {
    // Direct arcsoft_hdr_process record layout remains unverified; do not
    // call the export.
    return Result::UnknownAbi;
}

VisidonProbe::VisidonProbe(const VendorSymbols& symbols) : symbols_(symbols) {}

Result VisidonProbe::RunDefaults(abi::VdConfig32* config) {
    if (config == nullptr) {
        return Result::InvalidRequest;
    }
    memset(config, 0, sizeof(*config));
    (void)symbols_;
    // Direct call/return sequence for get_defaults is not yet inspected
    // against compiled ARM code.
    return Result::UnknownAbi;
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
