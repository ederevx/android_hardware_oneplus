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

#include "opcamera_loader.h"

namespace {

constexpr const char *kLogTag = "OpCameraLoader";

constexpr const char *kMapFilters[] = {
    "libbinder",
    "libutils",
    "libcutils",
    "libc++",
    "liblog",
    "libopcamera_native_modules.so",
    "lib_oneplus_watermark.so",
};

void *AndroidOpen(void *, const char *name, int flags) {
    return dlopen(name, flags);
}

void *AndroidSym(void *, void *handle, const char *name) {
    return dlsym(handle, name);
}

const char *AndroidError(void *) {
    return dlerror();
}

const char *AndroidSymbolSource(void *, void *symbol) {
    Dl_info info{};
    if (dladdr(symbol, &info) == 0 || info.dli_fname == nullptr) {
        return nullptr;
    }
    return info.dli_fname;
}

void AndroidLog(void *, int level, const char *message) {
    __android_log_print(level, kLogTag, "%s", message);
}

const opcamera::LoaderOps kAndroidLoaderOps = {
    AndroidOpen,
    AndroidSym,
    AndroidError,
    AndroidSymbolSource,
    AndroidLog,
};

class Probe {
  public:
    int Run();

  private:
    bool ReportEnvironment();
    void ReportMaps();

    static void StripNewline(char *line);
};

static_assert(sizeof(void *) == 4, "OpCameraProcessor requires ARM32");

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

    opcamera::Loader loader(kAndroidLoaderOps, nullptr);
    loader.RunChecks();
    ReportMaps();

    const int result = loader.Result();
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
