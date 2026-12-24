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
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace {

constexpr const char *kLogTag = "OpCameraProcessor";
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
    "libopcamera_native_modules.so",
    "lib_oneplus_watermark.so",
};

class StatusBuilder {
  public:
    StatusBuilder(char *buffer, size_t capacity)
        : buffer_(buffer), capacity_(capacity), length_(0) {
        buffer_[0] = '\0';
    }

    void Append(const char *format, ...) {
        if (length_ >= capacity_ - 1) {
            return;
        }
        va_list args;
        va_start(args, format);
        const int written =
                vsnprintf(buffer_ + length_, capacity_ - length_, format, args);
        va_end(args);
        if (written < 0) {
            return;
        }
        if (static_cast<size_t>(written) >= capacity_ - length_) {
            length_ = capacity_ - 1;
        } else {
            length_ += written;
        }
    }

    const char *c_str() const {
        return buffer_;
    }

  private:
    char *buffer_;
    size_t capacity_;
    size_t length_;
};

class BlobLoader {
  public:
    void Run(StatusBuilder &status);

  private:
    void ReportEnvironment(StatusBuilder &status);
    void LoadDependencies(StatusBuilder &status);
    void *LoadCoreLibrary(StatusBuilder &status);
    void CheckCoreSymbols(StatusBuilder &status, void *core);
    void CheckWatermarkSymbols(StatusBuilder &status);
    void CheckPaths(StatusBuilder &status);
    void ReportMaps(StatusBuilder &status);
    bool ResolveSymbol(StatusBuilder &status, void *handle, const char *name,
                       const char *expected_source);
    void CheckExpectedAbsent(StatusBuilder &status, void *core, const char *name);

    void *watermark_handle_ = nullptr;
    bool library_failed_ = false;
    bool symbol_failed_ = false;
    bool pointer_failed_ = false;

    static const char *BaseName(const char *path);
    static void StripNewline(char *line);
};

const char *BlobLoader::BaseName(const char *path) {
    if (path == nullptr) {
        return "unknown";
    }
    const char *slash = strrchr(path, '/');
    return slash == nullptr ? path : slash + 1;
}

void BlobLoader::StripNewline(char *line) {
    const size_t length = strlen(line);
    if (length > 0 && line[length - 1] == '\n') {
        line[length - 1] = '\0';
    }
}

void BlobLoader::ReportEnvironment(StatusBuilder &status) {
    const size_t pointer_size = sizeof(void *);
    status.Append("PTR_SIZE %zu\n", pointer_size);
    pointer_failed_ = pointer_size != 4;

    char executable[PATH_MAX];
    const ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (length > 0) {
        executable[length] = '\0';
        status.Append("EXE %s\n", executable);
    } else {
        status.Append("EXE UNKNOWN\n");
    }

    char context[256] = "UNKNOWN";
    FILE *context_file = fopen("/proc/self/attr/current", "r");
    if (context_file != nullptr) {
        if (fgets(context, sizeof(context), context_file) != nullptr) {
            StripNewline(context);
        }
        fclose(context_file);
    }
    status.Append("SELINUX %s\n", context);
}

void BlobLoader::LoadDependencies(StatusBuilder &status) {
    for (const char *name : kDependencies) {
        void *handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            const char *error = dlerror();
            status.Append("LIB %s FAIL\n", name);
            if (error != nullptr) {
                status.Append("DETAIL %s: %s\n", name, error);
                __android_log_print(ANDROID_LOG_WARN, kLogTag, "LIB %s FAIL: %s", name, error);
            }
            library_failed_ = true;
            continue;
        }
        status.Append("LIB %s OK\n", name);
        if (strcmp(name, kWatermarkLibrary) == 0) {
            watermark_handle_ = handle;
        }
    }
}

void *BlobLoader::LoadCoreLibrary(StatusBuilder &status) {
    void *core = dlopen(kCoreLibrary, RTLD_NOW);
    if (core == nullptr) {
        const char *error = dlerror();
        status.Append("LIB %s FAIL\n", kCoreLibrary);
        if (error != nullptr) {
            status.Append("DETAIL %s: %s\n", kCoreLibrary, error);
            __android_log_print(ANDROID_LOG_WARN, kLogTag, "LIB %s FAIL: %s", kCoreLibrary, error);
        }
        library_failed_ = true;
        return nullptr;
    }
    status.Append("LIB %s OK\n", kCoreLibrary);
    return core;
}

bool BlobLoader::ResolveSymbol(StatusBuilder &status, void *handle, const char *name,
                               const char *expected_source) {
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
        status.Append("WARN %s resolved from %s expected %s\n", name, source, expected_source);
        return false;
    }
    status.Append("SYM %s OK %s\n", name, source);
    return true;
}

void BlobLoader::CheckExpectedAbsent(StatusBuilder &status, void *core, const char *name) {
    void *symbol = core == nullptr ? nullptr : dlsym(core, name);
    if (symbol == nullptr) {
        status.Append("SYM %s ABSENT expected\n", name);
        return;
    }
    Dl_info info;
    const char *source = "unknown";
    if (dladdr(symbol, &info) != 0 && info.dli_fname != nullptr) {
        source = BaseName(info.dli_fname);
    }
    status.Append("SYM %s PRESENT unexpected %s\n", name, source);
}

void BlobLoader::CheckCoreSymbols(StatusBuilder &status, void *core) {
    for (const char *name : kRequiredSymbols) {
        if (!ResolveSymbol(status, core, name, kCoreLibrary)) {
            status.Append("SYM %s MISSING\n", name);
            symbol_failed_ = true;
        }
    }
    for (const char *name : kInformationalSymbols) {
        if (!ResolveSymbol(status, core, name, kCoreLibrary)) {
            status.Append("SYM %s MISSING\n", name);
        }
    }
    CheckExpectedAbsent(status, core, "do_watermark");
}

void BlobLoader::CheckWatermarkSymbols(StatusBuilder &status) {
    for (const char *name : kWatermarkSymbols) {
        if (!ResolveSymbol(status, watermark_handle_, name, kWatermarkLibrary)) {
            status.Append("SYM %s MISSING\n", name);
        }
    }
}

void BlobLoader::CheckPaths(StatusBuilder &status) {
    for (const char *path : kHardcodedPaths) {
        void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            const char *error = dlerror();
            status.Append("PATH %s FAIL\n", path);
            if (error != nullptr) {
                status.Append("DETAIL %s: %s\n", path, error);
            }
            continue;
        }
        status.Append("PATH %s OK\n", path);
    }
}

void BlobLoader::ReportMaps(StatusBuilder &status) {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == nullptr) {
        status.Append("MAPS UNREADABLE\n");
        return;
    }
    bool found = false;
    char line[512];
    while (fgets(line, sizeof(line), maps) != nullptr) {
        StripNewline(line);
        for (const char *filter : kMapFilters) {
            if (strstr(line, filter) != nullptr) {
                status.Append("MAPS %s\n", line);
                found = true;
                break;
            }
        }
    }
    fclose(maps);
    if (!found) {
        status.Append("MAPS none\n");
    }
}

void BlobLoader::Run(StatusBuilder &status) {
    status.Append("== OpCameraProcessor loader ==\n");
    ReportEnvironment(status);
    if (pointer_failed_) {
        status.Append("RESULT FAIL EXIT=2\n");
        return;
    }

    LoadDependencies(status);
    void *core = LoadCoreLibrary(status);
    CheckCoreSymbols(status, core);
    CheckWatermarkSymbols(status);
    CheckPaths(status);
    ReportMaps(status);

    const int exit_code = library_failed_ ? 2 : (symbol_failed_ ? 3 : 0);
    status.Append("RESULT %s EXIT=%d\n", exit_code == 0 ? "PASS" : "FAIL", exit_code);
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_org_lineageos_camera_opcamera_OpCameraNative_loaderStatus(JNIEnv *env, jclass /*clazz*/) {
    static char cached_status[16384];
    static bool loaded = false;
    if (!loaded) {
        StatusBuilder status(cached_status, sizeof(cached_status));
        BlobLoader loader;
        loader.Run(status);
        loaded = true;
    }
    return env->NewStringUTF(cached_status);
}
