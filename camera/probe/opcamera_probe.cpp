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

#include <android/log.h>
#include <dlfcn.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace {

constexpr const char *kLogTag = "opcamera_probe";
constexpr const char *kCoreLibrary = "libopcamera_native_modules.so";
constexpr const char *kWatermarkLibrary = "lib_oneplus_watermark.so";

constexpr const char *kDependencies[] = {
    "libVDSuperPhotoAPI.so",
    "libVDBlurlessAPI_v2.so",
    "libstblur_capture_api.so",
    "libVDHDRAPI.so",
    "lib_oneplus_facebeauty.so",
    "lib_oneplus_watermark.so",
    "libmpbase.so",
    "libmmjpeg_interface.so",
    "libarcsoft_hdr_denoise_api.so",
    "libcamera_oneplus_bokeh_wrapper.so",
    "libarcsoft_dualcam_bokeh_api.so",
};

constexpr const char *kRequiredSymbols[] = {
    "do_single_bokeh",
    "do_face_beauty",
    "do_hdr",
    "do_superphoto",
    "do_still_denoise",
    "do_blurless",
    "init_op_camera_module",
    "init_op_superphoto_module",
    "init_op_single_bokeh_module",
    "init_op_blurless_module",
    "init_op_hdr_module",
    "init_op_face_beauty_module",
    "init_op_watermark_module",
    "init_op_jpeg_module",
};

constexpr const char *kInformationalSymbols[] = {
    "do_bokeh",
    "do_vdhdr",
    "do_relight",
    "do_image_refiner",
    "do_eagleeye",
    "do_post_process",
    "init_op_service_module",
    "init_op_sfb_module",
    "init_op_temp_module",
    "init_op_vdhdr_module",
    "op_module_dump_frame",
};

constexpr const char *kWatermarkSymbols[] = {
    "op_watermark",
    "_Z16op_watermark_yuvPv",
    "_Z16op_watermark_rgbPv",
};

constexpr const char *kHardcodedPaths[] = {
    "/vendor/lib/libop_jpeg.so",
    "/system/vendor/lib/libmmjpeg_interface.so",
    "/system/vendor/lib/libmpbase.so",
    "/vendor/lib/libarcsoft_hdr_denoise_api.so",
};

constexpr const char *kMapFilters[] = {
    "libbinder",
    "libutils",
    "libcutils",
    "libc++",
    "liblog",
};

class Probe {
  public:
    int Run();

  private:
    bool ReportEnvironment();
    void LoadDependencies();
    void *LoadCoreLibrary();
    void CheckCoreSymbols(void *core);
    void CheckWatermarkSymbols();
    void CheckPaths();
    void ReportMaps();
    bool ResolveSymbol(void *handle, const char *name, const char *expected_source);
    void CheckExpectedAbsent(void *core, const char *name);

    void *watermark_handle_ = nullptr;
    bool library_failed_ = false;
    bool symbol_failed_ = false;

    static const char *BaseName(const char *path);
    static void StripNewline(char *line);
};

const char *Probe::BaseName(const char *path) {
    if (path == nullptr) {
        return "unknown";
    }
    const char *slash = strrchr(path, '/');
    return slash == nullptr ? path : slash + 1;
}

void Probe::StripNewline(char *line) {
    const size_t length = strlen(line);
    if (length > 0 && line[length - 1] == '\n') {
        line[length - 1] = '\0';
    }
}

bool Probe::ReportEnvironment() {
    const size_t pointer_size = sizeof(void *);
    printf("PTR_SIZE %zu\n", pointer_size);

    char executable[PATH_MAX];
    const ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (length > 0) {
        executable[length] = '\0';
        printf("EXE %s\n", executable);
    } else {
        printf("EXE UNKNOWN\n");
    }

    char context[256] = "UNKNOWN";
    FILE *context_file = fopen("/proc/self/attr/current", "r");
    if (context_file != nullptr) {
        if (fgets(context, sizeof(context), context_file) != nullptr) {
            StripNewline(context);
        }
        fclose(context_file);
    }
    printf("SELINUX %s\n", context);

    return pointer_size == 4;
}

void Probe::LoadDependencies() {
    for (const char *name : kDependencies) {
        void *handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            const char *error = dlerror();
            printf("LIB %s FAIL\n", name);
            if (error != nullptr) {
                printf("DETAIL %s: %s\n", name, error);
                __android_log_print(ANDROID_LOG_WARN, kLogTag, "LIB %s FAIL: %s", name, error);
            }
            library_failed_ = true;
            continue;
        }
        printf("LIB %s OK\n", name);
        if (strcmp(name, kWatermarkLibrary) == 0) {
            watermark_handle_ = handle;
        }
    }
}

void *Probe::LoadCoreLibrary() {
    void *core = dlopen(kCoreLibrary, RTLD_NOW);
    if (core == nullptr) {
        const char *error = dlerror();
        printf("LIB %s FAIL\n", kCoreLibrary);
        if (error != nullptr) {
            printf("DETAIL %s: %s\n", kCoreLibrary, error);
            __android_log_print(ANDROID_LOG_WARN, kLogTag, "LIB %s FAIL: %s", kCoreLibrary, error);
        }
        library_failed_ = true;
        return nullptr;
    }
    printf("LIB %s OK\n", kCoreLibrary);
    return core;
}

bool Probe::ResolveSymbol(void *handle, const char *name, const char *expected_source) {
    if (handle == nullptr) {
        return false;
    }
    void *symbol = dlsym(handle, name);
    if (symbol == nullptr) {
        return false;
    }
    Dl_info info;
    if (dladdr(symbol, &info) == 0 || info.dli_fname == nullptr) {
        return false;
    }
    const char *source = BaseName(info.dli_fname);
    if (strcmp(source, expected_source) != 0) {
        printf("WARN %s resolved from %s expected %s\n", name, source, expected_source);
        return false;
    }
    printf("SYM %s OK %s\n", name, source);
    return true;
}

void Probe::CheckCoreSymbols(void *core) {
    for (const char *name : kRequiredSymbols) {
        if (!ResolveSymbol(core, name, kCoreLibrary)) {
            printf("SYM %s MISSING\n", name);
            symbol_failed_ = true;
        }
    }
    for (const char *name : kInformationalSymbols) {
        if (!ResolveSymbol(core, name, kCoreLibrary)) {
            printf("SYM %s MISSING\n", name);
        }
    }
    CheckExpectedAbsent(core, "do_watermark");
}

void Probe::CheckExpectedAbsent(void *core, const char *name) {
    void *symbol = core == nullptr ? nullptr : dlsym(core, name);
    if (symbol == nullptr) {
        printf("SYM %s ABSENT expected\n", name);
        return;
    }
    Dl_info info;
    const char *source = "unknown";
    if (dladdr(symbol, &info) != 0 && info.dli_fname != nullptr) {
        source = BaseName(info.dli_fname);
    }
    printf("SYM %s PRESENT unexpected %s\n", name, source);
}

void Probe::CheckWatermarkSymbols() {
    for (const char *name : kWatermarkSymbols) {
        if (!ResolveSymbol(watermark_handle_, name, kWatermarkLibrary)) {
            printf("SYM %s MISSING\n", name);
        }
    }
}

void Probe::CheckPaths() {
    for (const char *path : kHardcodedPaths) {
        void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            const char *error = dlerror();
            printf("PATH %s FAIL\n", path);
            if (error != nullptr) {
                printf("DETAIL %s: %s\n", path, error);
            }
            continue;
        }
        printf("PATH %s OK\n", path);
    }
}

void Probe::ReportMaps() {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == nullptr) {
        printf("MAPS UNREADABLE\n");
        return;
    }
    bool found = false;
    char line[4096];
    while (fgets(line, sizeof(line), maps) != nullptr) {
        StripNewline(line);
        for (const char *filter : kMapFilters) {
            if (strstr(line, filter) != nullptr) {
                printf("MAPS %s\n", line);
                found = true;
                break;
            }
        }
    }
    fclose(maps);
    if (!found) {
        printf("MAPS none\n");
    }
}

int Probe::Run() {
    printf("== opcamera_probe G0a ==\n");
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "G0a start ptr=%zu", sizeof(void *));

    if (!ReportEnvironment()) {
        printf("RESULT FAIL EXIT=2\n");
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "G0a end exit=2 ptr_size");
        return 2;
    }

    LoadDependencies();
    void *core = LoadCoreLibrary();
    CheckCoreSymbols(core);
    CheckWatermarkSymbols();
    CheckPaths();
    ReportMaps();

    const int exit_code = library_failed_ ? 2 : (symbol_failed_ ? 3 : 0);
    printf("RESULT %s EXIT=%d\n", exit_code == 0 ? "PASS" : "FAIL", exit_code);
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "G0a end exit=%d", exit_code);
    return exit_code;
}

}  // namespace

int main() {
    Probe probe;
    return probe.Run();
}
