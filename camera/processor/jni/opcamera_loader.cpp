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

#include "opcamera_loader.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace opcamera {

namespace {

constexpr const char *kCoreLibrary = "libopcamera_native_modules.so";
constexpr const char *kWatermarkLibrary = "lib_oneplus_watermark.so";
constexpr int kDependencyFlags = RTLD_NOW | RTLD_LOCAL;
constexpr int kCoreFlags = RTLD_NOW;

struct Dependency {
    const char *name;
    int flags;
    DependencyKind kind;
};

constexpr Dependency kRequiredDependencies[] = {
    {"libVDSuperPhotoAPI.so", kDependencyFlags, DependencyKind::kRequired},
    {"libVDBlurlessAPI_v2.so", kDependencyFlags, DependencyKind::kRequired},
    {"libstblur_capture_api.so", kDependencyFlags, DependencyKind::kRequired},
    {"libVDHDRAPI.so", kDependencyFlags, DependencyKind::kRequired},
    {"lib_oneplus_facebeauty.so", kDependencyFlags, DependencyKind::kRequired},
    {"lib_oneplus_watermark.so", kDependencyFlags, DependencyKind::kRequired},
    {"libmpbase.so", kDependencyFlags, DependencyKind::kRequired},
    {"libarcsoft_hdr_denoise_api.so", kDependencyFlags, DependencyKind::kRequired},
    {"libarcsoft_dualcam_bokeh_api.so", kDependencyFlags, DependencyKind::kRequired},
};

constexpr Dependency kDiagnosticDependencies[] = {
    {"libmmjpeg_interface.so", kDependencyFlags, DependencyKind::kDiagnostic},
    {"libcamera_oneplus_bokeh_wrapper.so", kDependencyFlags, DependencyKind::kDiagnostic},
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
    "/system/vendor/lib/libmpbase.so",
    "/vendor/lib/libarcsoft_hdr_denoise_api.so",
};

const char *BaseName(const char *path) {
    if (path == nullptr) {
        return "unknown";
    }
    const char *slash = strrchr(path, '/');
    return slash == nullptr ? path : slash + 1;
}

}  // namespace

Loader::Loader(const LoaderOps &ops, void *ctx) : ops_(ops), ctx_(ctx) {}

void Loader::Log(int level, const char *format, ...) const {
    char message[512];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    ops_.log(ctx_, level, message);
}

void *Loader::LoadDependency(const char *name, int flags, DependencyKind kind) {
    void *handle = ops_.open(ctx_, name, flags);
    if (handle == nullptr) {
        const char *error = ops_.error(ctx_);
        if (kind == DependencyKind::kRequired) {
            Log(kLogError, "LIB %s FAIL error=%s", name, error != nullptr ? error : "unknown");
            library_failed_ = true;
        } else {
            Log(kLogError, "PROBE %s FAIL error=%s", name, error != nullptr ? error : "unknown");
        }
        return nullptr;
    }
    Log(kLogInfo, "LIB %s OK", name);
    if (strcmp(name, kWatermarkLibrary) == 0) {
        watermark_handle_ = handle;
    }
    return handle;
}

void Loader::RunChecks() {
    for (const Dependency &dependency : kRequiredDependencies) {
        LoadDependency(dependency.name, dependency.flags, dependency.kind);
    }
    LoadCoreLibrary();
    CheckCoreSymbols();
    CheckWatermarkSymbols();
    CheckPaths();
}

// Diagnostic-only inventory probe; normal readiness never invokes it.
void Loader::LoadDiagnosticDependencies() {
    for (const Dependency &dependency : kDiagnosticDependencies) {
        LoadDependency(dependency.name, dependency.flags, dependency.kind);
    }
}

void Loader::LoadCoreLibrary() {
    core_handle_ = LoadDependency(kCoreLibrary, kCoreFlags, DependencyKind::kRequired);
}

void *Loader::ResolveSymbol(void *handle, const char *name,
                            const char *expected_source) const {
    if (handle == nullptr) {
        Log(kLogError, "SYM %s MISSING", name);
        return nullptr;
    }

    ops_.error(ctx_);
    void *symbol = ops_.sym(ctx_, handle, name);
    const char *error = ops_.error(ctx_);

    if (error != nullptr || symbol == nullptr) {
        Log(kLogError, "SYM %s MISSING %s", name, error != nullptr ? error : "null");
        return nullptr;
    }

    const char *path = ops_.symbol_source(ctx_, symbol);
    if (path == nullptr) {
        Log(kLogError, "SYM %s NO_SOURCE", name);
        return nullptr;
    }

    const char *source = BaseName(path);
    if (strcmp(source, expected_source) != 0) {
        Log(kLogError, "SYM %s WRONG_SOURCE %s", name, source);
        return nullptr;
    }

    Log(kLogInfo, "SYM %s OK %s", name, source);
    return symbol;
}

void *Loader::ResolveCoreSymbol(const char *name) const {
    if (name == nullptr || core_handle_ == nullptr || Result() != 0) {
        return nullptr;
    }
    return ResolveSymbol(core_handle_, name, kCoreLibrary);
}

void Loader::CheckExpectedAbsent(const char *name) {
    void *symbol = core_handle_ == nullptr ? nullptr : ops_.sym(ctx_, core_handle_, name);
    if (symbol == nullptr) {
        Log(kLogInfo, "SYM %s ABSENT expected", name);
        return;
    }
    const char *path = ops_.symbol_source(ctx_, symbol);
    const char *source = BaseName(path);
    Log(kLogInfo, "SYM %s PRESENT unexpected %s", name, source);
}

void Loader::CheckCoreSymbols() {
    for (const char *name : kRequiredSymbols) {
        if (!ResolveSymbol(core_handle_, name, kCoreLibrary)) {
            symbol_failed_ = true;
        }
    }
    for (const char *name : kInformationalSymbols) {
        ResolveSymbol(core_handle_, name, kCoreLibrary);
    }
    CheckExpectedAbsent("do_watermark");
}

void Loader::CheckWatermarkSymbols() {
    for (const char *name : kWatermarkSymbols) {
        if (!ResolveSymbol(watermark_handle_, name, kWatermarkLibrary)) {
            symbol_failed_ = true;
        }
    }
}

void Loader::CheckPaths() {
    for (const char *path : kHardcodedPaths) {
        void *handle = ops_.open(ctx_, path, kDependencyFlags);
        if (handle == nullptr) {
            const char *error = ops_.error(ctx_);
            Log(kLogInfo, "PATH %s FAIL", path);
            if (error != nullptr) {
                Log(kLogInfo, "DETAIL %s: %s", path, error);
            }
            continue;
        }
        Log(kLogInfo, "PATH %s OK", path);
    }
}

int Loader::Result() const {
    return library_failed_ ? 2 : symbol_failed_ ? 3 : 0;
}

}  // namespace opcamera
