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

#if !defined(__arm__) || defined(__aarch64__)
#error "SuperPhoto smoke requires 32-bit ARM"
#endif
#if !defined(__BYTE_ORDER__) || \
        (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "SuperPhoto smoke requires little-endian ARM32"
#endif

#include "opcamera_loader.h"
#include "superphoto_fixture.h"

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

static_assert(sizeof(void *) == 4,
              "SuperPhoto smoke requires ARM32");
static_assert(sizeof(uint32_t) == 4);

namespace {

constexpr const char *kCoreLibraryPath =
        "/vendor/lib/libopcamera_native_modules.so";
constexpr rlim_t kAddressSpaceBudget =
        static_cast<rlim_t>(384) * 1024 * 1024;

void *SmokeOpen(void *, const char *name, int flags) {
    return dlopen(name, flags);
}

void *SmokeSym(void *, void *handle, const char *name) {
    return dlsym(handle, name);
}

const char *SmokeError(void *) {
    return dlerror();
}

const char *SmokeSymbolSource(void *, void *symbol) {
    Dl_info info{};
    if (dladdr(symbol, &info) == 0 ||
        info.dli_fname == nullptr) {
        return nullptr;
    }
    return info.dli_fname;
}

void SmokeLog(void *, int level, const char *message) {
    printf("LOADER %s %s\n",
           level == opcamera::kLogError ? "ERROR" : "INFO",
           message);
    fflush(stdout);
}

const opcamera::LoaderOps kLoaderOps = {
    SmokeOpen,
    SmokeSym,
    SmokeError,
    SmokeSymbolSource,
    SmokeLog,
};

void StripNewline(char *line) {
    const size_t length = strlen(line);
    if (length > 0 && line[length - 1] == '\n') {
        line[length - 1] = '\0';
    }
}

bool ReportEnvironment() {
    char context[256] = "UNKNOWN";
    FILE *context_file = fopen("/proc/self/attr/current", "r");
    if (context_file != nullptr) {
        if (fgets(context, sizeof(context), context_file) != nullptr) {
            StripNewline(context);
        }
        fclose(context_file);
    }

    const uint32_t endian_probe = 1;
    const bool little_endian =
            *reinterpret_cast<const uint8_t *>(&endian_probe) == 1;
    const size_t pointer_size = sizeof(void *);
    printf("SUPERPHOTO ENV pid=%d uid=%u pointer_size=%zu "
           "little_endian=%d selinux=%s\n",
           static_cast<int>(getpid()),
           static_cast<unsigned>(getuid()),
           pointer_size, little_endian ? 1 : 0, context);
    return pointer_size == 4 && little_endian;
}

bool ApplyAddressSpaceLimit() {
#ifdef RLIMIT_AS
    struct rlimit limit;
    limit.rlim_cur = kAddressSpaceBudget;
    limit.rlim_max = kAddressSpaceBudget;
    if (setrlimit(RLIMIT_AS, &limit) != 0) {
        printf("SUPERPHOTO ENVIRONMENT rlimit_as=FAIL "
               "budget_bytes=%llu error=%s\n",
               static_cast<unsigned long long>(kAddressSpaceBudget),
               strerror(errno));
        return false;
    }
    printf("SUPERPHOTO ENVIRONMENT rlimit_as=OK "
           "budget_bytes=%llu\n",
           static_cast<unsigned long long>(kAddressSpaceBudget));
    return true;
#else
    printf("SUPERPHOTO ENVIRONMENT rlimit_as=UNSUPPORTED "
           "budget_bytes=%llu\n",
           static_cast<unsigned long long>(kAddressSpaceBudget));
    return false;
#endif
}

bool VerifyCoreSource(const void *symbol, char *source,
                      size_t source_size) {
    Dl_info info{};
    if (dladdr(symbol, &info) == 0 ||
        info.dli_fname == nullptr) {
        snprintf(source, source_size, "unknown");
        return false;
    }

    char resolved[PATH_MAX];
    char expected[PATH_MAX];
    if (realpath(info.dli_fname, resolved) == nullptr) {
        snprintf(source, source_size, "%s", info.dli_fname);
        return false;
    }
    snprintf(source, source_size, "%s", resolved);
    if (realpath(kCoreLibraryPath, expected) == nullptr) {
        return false;
    }
    return strcmp(resolved, expected) == 0;
}

}  // namespace

int main(int argc, char **) {
    if (argc != 1) {
        return 64;
    }

    setvbuf(stdout, nullptr, _IONBF, 0);

    if (!ReportEnvironment()) {
        printf("SUPERPHOTO RESULT environment-mismatch EXIT=5\n");
        return 5;
    }
    if (!ApplyAddressSpaceLimit()) {
        printf("SUPERPHOTO RESULT environment-mismatch EXIT=5\n");
        return 5;
    }

    opcamera::Loader loader(kLoaderOps, nullptr);
    loader.RunChecks();

    if (loader.Result() != 0) {
        return loader.Result();
    }

    void *symbol = loader.ResolveCoreSymbol("do_superphoto");
    if (symbol == nullptr) {
        return 3;
    }

    char source[PATH_MAX] = "unknown";
    if (!VerifyCoreSource(symbol, source, sizeof(source))) {
        printf("SUPERPHOTO SOURCE invalid=%s\n", source);
        return 3;
    }
    printf("SUPERPHOTO SOURCE %s\n", source);

    opcamera::SuperPhotoFixture fixture;
    if (!fixture.Prepare()) {
        printf("SUPERPHOTO RESULT fixture-failed EXIT=4\n");
        return 4;
    }

    printf("SUPERPHOTO OWNERSHIP source_isolated=1 "
           "working_bytes=%zu\n",
           opcamera::SuperPhotoFixture::kFrameBytes *
                   opcamera::SuperPhotoFixture::kFrames);
    printf("SUPERPHOTO FIXTURE id=vga-yuv420p-spatial-map-vu-submit-g2l "
           "frames=%zu width=%zu height=%zu frame_bytes=%zu "
           "input_bytes=%zu output_bytes=%zu\n",
           opcamera::SuperPhotoFixture::kFrames,
           opcamera::SuperPhotoFixture::kWidth,
           opcamera::SuperPhotoFixture::kHeight,
           opcamera::SuperPhotoFixture::kFrameBytes,
           opcamera::SuperPhotoFixture::kInputBytes,
           opcamera::SuperPhotoFixture::kOutputBytes);
    printf("SUPERPHOTO ABI context=0x%zx count_at=0x%zx "
           "pointers_at=0x%zx record_bytes=0x%zx "
           "descriptor=0x%zx argument=0x%zx mode_at=0x%zx\n",
           opcamera::kContextBytes,
           opcamera::kFrameCountOffset,
           opcamera::kFramePointersOffset,
           opcamera::kFrameRecordBytes,
           opcamera::kDescriptorBytes,
           opcamera::kArgumentBytes,
           opcamera::kModeOffset);
    printf("SUPERPHOTO GEOMETRY hypothesis=width-height "
           "offset8=%zu offset12=%zu mirrored_output=1\n",
           opcamera::SuperPhotoFixture::kWidth,
           opcamera::SuperPhotoFixture::kHeight);
    printf("SUPERPHOTO CHECKSUM input0=0x%08x input1=0x%08x "
           "output=0x%08x\n",
           static_cast<unsigned>(fixture.Input0Checksum()),
           static_cast<unsigned>(fixture.Input1Checksum()),
           static_cast<unsigned>(fixture.OutputChecksum()));
    printf("SUPERPHOTO PACKING version=G2L "
           "source=PLANAR submitted=VU_INTERLEAVED "
           "expected=ODD_EVEN format=0x23\n");

    if (!fixture.VerifyAndReportSubmission()) {
        printf("SUPERPHOTO RESULT submission-failed EXIT=13\n");
        return 13;
    }
    printf("SUPERPHOTO FIXTURE ok=1\n");

    opcamera::SuperPhotoEntry entry =
            reinterpret_cast<opcamera::SuperPhotoEntry>(symbol);
    const uint32_t mode = fixture.BufferArgument();
    printf("SUPERPHOTO CALL_BEGIN pid=%d frames=%zu "
           "width=%zu height=%zu bytes=%zu "
           "mode=0x%08x\n",
           static_cast<int>(getpid()),
           opcamera::SuperPhotoFixture::kFrames,
           opcamera::SuperPhotoFixture::kWidth,
           opcamera::SuperPhotoFixture::kHeight,
           opcamera::SuperPhotoFixture::kFrameBytes,
           static_cast<unsigned>(mode));

    const int status = entry(
            fixture.Context(),
            fixture.Descriptor(),
            fixture.Argument(),
            nullptr);

    return fixture.Report(status);
}
