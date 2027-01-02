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

#include "hdr_log_capture.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

constexpr size_t kMaxEntries = 64;
constexpr size_t kTagBytes = 64;
constexpr size_t kMessageBytes = 512;

struct CapturedLog {
    char tag[kTagBytes];
    char message[kMessageBytes];
};

CapturedLog g_entries[kMaxEntries];
size_t g_count = 0;
bool g_capturing = false;
pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

typedef int (*LogVPrintFn)(int, const char*, const char*, va_list);
LogVPrintFn g_real_vprint = nullptr;

void ResolveRealVPrint() {
    if (g_real_vprint == nullptr) {
        // liblog may be loaded in the vendor library's local namespace; open
        // it directly so forwarding is independent of the caller's namespace.
        void* liblog = dlopen("liblog.so", RTLD_NOW | RTLD_GLOBAL);
        if (liblog != nullptr) {
            g_real_vprint = reinterpret_cast<LogVPrintFn>(
                    dlsym(liblog, "__android_log_vprint"));
        }
    }
}

bool Relevant(const char* tag, const char* message) {
    if (tag == nullptr || message == nullptr) {
        return false;
    }
    const bool interesting_tag =
            strstr(tag, "OPCAMERA_HDR") != nullptr ||
            strstr(tag, "OPCAMERA_VDHDR") != nullptr ||
            strstr(tag, "OPCAM_SERVICE_PROC") != nullptr ||
            strstr(tag, "Visidon") != nullptr;
    if (!interesting_tag) {
        return false;
    }
    return strstr(message, "process PASS") != nullptr ||
           strstr(message, "process error") != nullptr ||
           strstr(message, "VDHDR_Process=") != nullptr ||
           strstr(message, "VDHDR_SetFaceProcessingReferenceFrameMode=") != nullptr ||
           strstr(message, "hdrApiInit") != nullptr ||
           strstr(message, "VDInitializeHDRWithCores") != nullptr ||
           strstr(message, "process hdr failed") != nullptr ||
           strstr(message, "Error in release") != nullptr ||
           strstr(message, "process_image: X") != nullptr ||
           strstr(message, "deinit_module: X") != nullptr;
}

}  // namespace

extern "C" int __android_log_print(int prio, const char* tag,
                                   const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    char message[kMessageBytes] = {};
    if (fmt != nullptr) {
        vsnprintf(message, sizeof(message), fmt, copy);
    }
    va_end(copy);

    pthread_mutex_lock(&g_lock);
    if (g_capturing && Relevant(tag, message) && g_count < kMaxEntries) {
        CapturedLog& entry = g_entries[g_count++];
        snprintf(entry.tag, sizeof(entry.tag), "%s",
                 tag != nullptr ? tag : "");
        snprintf(entry.message, sizeof(entry.message), "%s", message);
    }
    pthread_mutex_unlock(&g_lock);

    ResolveRealVPrint();
    int result = 0;
    if (g_real_vprint != nullptr) {
        result = g_real_vprint(prio, tag, fmt, args);
    }
    va_end(args);
    return result;
}

extern "C" void opcamera_log_capture_start(void) {
    pthread_mutex_lock(&g_lock);
    g_count = 0;
    g_capturing = true;
    pthread_mutex_unlock(&g_lock);
}

extern "C" void opcamera_log_capture_stop(void) {
    pthread_mutex_lock(&g_lock);
    g_capturing = false;
    pthread_mutex_unlock(&g_lock);
}

extern "C" void opcamera_log_capture_reset(void) {
    pthread_mutex_lock(&g_lock);
    g_count = 0;
    pthread_mutex_unlock(&g_lock);
}

extern "C" int opcamera_log_capture_count(void) {
    pthread_mutex_lock(&g_lock);
    const int count = static_cast<int>(g_count);
    pthread_mutex_unlock(&g_lock);
    return count;
}

extern "C" bool opcamera_log_capture_contains(const char* tag,
                                              const char* text) {
    if (tag == nullptr || text == nullptr) {
        return false;
    }
    pthread_mutex_lock(&g_lock);
    bool found = false;
    for (size_t i = 0; i < g_count && !found; ++i) {
        if (strstr(g_entries[i].tag, tag) != nullptr &&
            strstr(g_entries[i].message, text) != nullptr) {
            found = true;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return found;
}

extern "C" bool opcamera_log_capture_has_any(const char* tag,
                                             const char* text) {
    return opcamera_log_capture_contains(tag, text);
}

extern "C" bool opcamera_log_capture_find_int(const char* tag,
                                              const char* needle,
                                              int* value) {
    if (tag == nullptr || needle == nullptr || value == nullptr) {
        return false;
    }
    pthread_mutex_lock(&g_lock);
    bool found = false;
    for (size_t i = 0; i < g_count; ++i) {
        if (strstr(g_entries[i].tag, tag) == nullptr) {
            continue;
        }
        const char* match = strstr(g_entries[i].message, needle);
        if (match == nullptr) {
            continue;
        }
        const char* number = match + strlen(needle);
        char* end = nullptr;
        const long parsed = strtol(number, &end, 10);
        if (end != number) {
            *value = static_cast<int>(parsed);
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return found;
}
