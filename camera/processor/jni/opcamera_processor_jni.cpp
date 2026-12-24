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
#include <jni.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace {

constexpr const char *kLogTag = "OpCameraLoader";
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
    "libopcamera_native_modules.so",
    "lib_oneplus_watermark.so",
};

class Probe {
  public:
    int Run();

  private:
    bool ReportEnvironment();
    void LoadDependencies();
    void *LoadCoreLibrary();
    bool ResolveSymbol(void *handle, const char *name, const char *expected_source);
    void CheckCoreSymbols(void *core);
    void CheckWatermarkSymbols();
    void CheckExpectedAbsent(void *core, const char *name);
    void CheckPaths();
    void ReportMaps();

    bool library_failed_ = false;
    bool symbol_failed_ = false;
    void *watermark_handle_ = nullptr;

    static const char *BaseName(const char *path);
    static void StripNewline(char *line);
};

static_assert(sizeof(void *) == 4, "OpCameraProcessor requires ARM32");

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
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "PTR_SIZE %zu", pointer_size);
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "PID %d", getpid());
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "UID %d", getuid());

    char executable[PATH_MAX];
    const ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (length > 0) {
        executable[length] = '\0';
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "EXE %s", executable);
    } else {
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "EXE UNKNOWN");
    }

    char context[256] = "UNKNOWN";
    FILE *context_file = fopen("/proc/self/attr/current", "r");
    if (context_file != nullptr) {
        if (fgets(context, sizeof(context), context_file) != nullptr) {
            StripNewline(context);
        }
        fclose(context_file);
    }
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "SELINUX %s", context);

    return pointer_size == 4;
}

void Probe::LoadDependencies() {
    for (const char *name : kDependencies) {
        void *handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            const char *error = dlerror();
            __android_log_print(ANDROID_LOG_ERROR, kLogTag, "LIB %s FAIL", name);
            if (error != nullptr) {
                __android_log_print(ANDROID_LOG_ERROR, kLogTag, "DETAIL %s: %s", name, error);
            }
            library_failed_ = true;
            continue;
        }
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "LIB %s OK", name);
        if (strcmp(name, kWatermarkLibrary) == 0) {
            watermark_handle_ = handle;
        }
    }
}

void *Probe::LoadCoreLibrary() {
    void *core = dlopen(kCoreLibrary, RTLD_NOW);
    if (core == nullptr) {
        const char *error = dlerror();
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "LIB %s FAIL", kCoreLibrary);
        if (error != nullptr) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag, "DETAIL %s: %s", kCoreLibrary, error);
        }
        library_failed_ = true;
        return nullptr;
    }
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "LIB %s OK", kCoreLibrary);
    return core;
}

bool Probe::ResolveSymbol(void *handle, const char *name, const char *expected_source) {
    if (handle == nullptr) {
        return false;
    }

    dlerror();
    void *symbol = dlsym(handle, name);
    const char *error = dlerror();

    if (error != nullptr || symbol == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "SYM %s MISSING %s", name,
                            error != nullptr ? error : "null");
        return false;
    }

    Dl_info info{};
    if (dladdr(symbol, &info) == 0 || info.dli_fname == nullptr) {
        return false;
    }

    const char *source = BaseName(info.dli_fname);
    if (strcmp(source, expected_source) != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "SYM %s WRONG_SOURCE %s", name, source);
        return false;
    }

    __android_log_print(ANDROID_LOG_INFO, kLogTag, "SYM %s OK %s", name, source);
    return true;
}

void Probe::CheckExpectedAbsent(void *core, const char *name) {
    void *symbol = core == nullptr ? nullptr : dlsym(core, name);
    if (symbol == nullptr) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "SYM %s ABSENT expected", name);
        return;
    }
    Dl_info info{};
    const char *source = "unknown";
    if (dladdr(symbol, &info) != 0 && info.dli_fname != nullptr) {
        source = BaseName(info.dli_fname);
    }
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "SYM %s PRESENT unexpected %s", name, source);
}

void Probe::CheckCoreSymbols(void *core) {
    for (const char *name : kRequiredSymbols) {
        if (!ResolveSymbol(core, name, kCoreLibrary)) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag, "SYM %s MISSING", name);
            symbol_failed_ = true;
        }
    }
    for (const char *name : kInformationalSymbols) {
        if (!ResolveSymbol(core, name, kCoreLibrary)) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag, "SYM %s MISSING", name);
        }
    }
    CheckExpectedAbsent(core, "do_watermark");
}

void Probe::CheckWatermarkSymbols() {
    for (const char *name : kWatermarkSymbols) {
        if (!ResolveSymbol(watermark_handle_, name, kWatermarkLibrary)) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag, "SYM %s MISSING", name);
        }
    }
}

void Probe::CheckPaths() {
    for (const char *path : kHardcodedPaths) {
        void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            const char *error = dlerror();
            __android_log_print(ANDROID_LOG_INFO, kLogTag, "PATH %s FAIL", path);
            if (error != nullptr) {
                __android_log_print(ANDROID_LOG_INFO, kLogTag, "DETAIL %s: %s", path, error);
            }
            continue;
        }
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "PATH %s OK", path);
    }
}

void Probe::ReportMaps() {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == nullptr) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "MAPS UNREADABLE");
        return;
    }
    bool found = false;
    char line[512];
    while (fgets(line, sizeof(line), maps) != nullptr) {
        StripNewline(line);
        for (const char *filter : kMapFilters) {
            if (strstr(line, filter) != nullptr) {
                __android_log_print(ANDROID_LOG_INFO, kLogTag, "MAPS %s", line);
                found = true;
                break;
            }
        }
    }
    fclose(maps);
    if (!found) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "MAPS none");
    }
}

int Probe::Run() {
    if (!ReportEnvironment()) {
        return 5;
    }

    LoadDependencies();
    void *core = LoadCoreLibrary();
    CheckCoreSymbols(core);
    CheckWatermarkSymbols();
    CheckPaths();
    ReportMaps();

    const int result = library_failed_ ? 2 : symbol_failed_ ? 3 : 0;
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "RESULT %s EXIT=%d",
                        result == 0 ? "PASS" : "FAIL", result);
    return result;
}

}  // namespace

extern "C" JNIEXPORT jint JNICALL
Java_org_lineageos_opcamera_processor_NativeLoader_nativeProbe(JNIEnv *, jclass) {
    Probe probe;
    return probe.Run();
}
