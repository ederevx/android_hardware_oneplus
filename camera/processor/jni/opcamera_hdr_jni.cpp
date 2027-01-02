/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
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

#include <jni.h>
#include <android/log.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "opcamera_hdr_engine.h"

namespace {

constexpr jsize kJobInts = 29;
constexpr jsize kFrameCount = 3;
constexpr int kMaxDeferredEngines = 32;

opcamera::hdr::HdrEngine *g_deferred[kMaxDeferredEngines] = {};
int g_deferred_count = 0;
volatile int g_deferred_lock = 0;

void LockDeferred() {
    while (__sync_lock_test_and_set(&g_deferred_lock, 1)) {
    }
}

void UnlockDeferred() {
    __sync_lock_release(&g_deferred_lock);
}

void SweepDeferredLocked() {
    for (int i = 0; i < g_deferred_count;) {
        if (g_deferred[i]->Close()) {
            free(g_deferred[i]);
            g_deferred[i] = g_deferred[--g_deferred_count];
            g_deferred[g_deferred_count] = nullptr;
        } else {
            ++i;
        }
    }
}

void CloseOrDefer(opcamera::hdr::HdrEngine *engine) {
    if (engine == nullptr) {
        return;
    }
    LockDeferred();
    SweepDeferredLocked();
    if (engine->Close()) {
        free(engine);
    } else if (g_deferred_count < kMaxDeferredEngines) {
        g_deferred[g_deferred_count++] = engine;
    } else {
        // Retain an engine that cannot close safely while native code may
        // still be in flight rather than freeing it into a use-after-free.
    }
    UnlockDeferred();
}

void SweepDeferred() {
    LockDeferred();
    SweepDeferredLocked();
    UnlockDeferred();
}

opcamera::hdr::HdrEngine *FromHandle(jlong handle) {
    return reinterpret_cast<opcamera::hdr::HdrEngine *>(
            static_cast<intptr_t>(handle));
}

uint32_t SensorWord(jint first, jint second, int offset) {
    if (offset == 0) {
        return static_cast<uint32_t>(first);
    }
    return static_cast<uint32_t>(second);
}

void PutWord(uint8_t *out, uint32_t word) {
    out[0] = static_cast<uint8_t>(word >> 24);
    out[1] = static_cast<uint8_t>(word >> 16);
    out[2] = static_cast<uint8_t>(word >> 8);
    out[3] = static_cast<uint8_t>(word);
}

bool FillJob(const jint values[29], opcamera::hdr::HdrJob *job) {
    if (values[18] != opcamera::hdr::kHdrFrameCount) {
        return false;
    }
    memset(job, 0, sizeof(*job));
    job->cameraId = static_cast<uint32_t>(values[0]);
    job->facing = static_cast<uint32_t>(values[1]);
    job->width = static_cast<uint32_t>(values[2]);
    job->height = static_cast<uint32_t>(values[3]);
    job->outMaxBytes = static_cast<uint32_t>(values[4]);
    job->flags = static_cast<uint32_t>(values[5]);
    for (int i = 0; i < 3; ++i) {
        job->aeComp[i] = values[6 + i];
        const uint32_t low = static_cast<uint32_t>(values[9 + i]);
        const uint32_t high = static_cast<uint32_t>(values[12 + i]);
        job->exposureNs[i] = (static_cast<uint64_t>(high) << 32) | low;
        job->sensitivity[i] = static_cast<uint32_t>(values[15 + i]);
    }
    job->frameCount = opcamera::hdr::kHdrFrameCount;
    PutWord(reinterpret_cast<uint8_t *>(job->sensorName), SensorWord(
            values[19], values[20], 0));
    PutWord(reinterpret_cast<uint8_t *>(job->sensorName) + 4,
            static_cast<uint32_t>(values[20]));
    for (int i = 0; i < 8; ++i) {
        PutWord(job->digest + i * 4, static_cast<uint32_t>(values[21 + i]));
    }
    job->deadlineMs = opcamera::hdr::kDefaultDeadlineMs;
    return true;
}

}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_org_lineageos_opcamera_processor_HdrFrameBridge_nativeOpen(
        JNIEnv *, jclass) {
    if (sizeof(void *) != 4) {
        return 0;
    }
    SweepDeferred();
    opcamera::hdr::HdrEngine *engine = static_cast<opcamera::hdr::HdrEngine *>(
            calloc(1, sizeof(opcamera::hdr::HdrEngine)));
    if (engine == nullptr) {
        return 0;
    }
    engine->Init(opcamera::hdr::PlatformHdrEngineOps(), nullptr,
                 opcamera::hdr::HdrCandidateRecords(),
                 opcamera::hdr::HdrCandidateRecordCount());
    if (engine->Open() != opcamera::hdr::kHdrOk) {
        free(engine);
        return 0;
    }
    return static_cast<jlong>(reinterpret_cast<intptr_t>(engine));
}

extern "C" JNIEXPORT jint JNICALL
Java_org_lineageos_opcamera_processor_HdrFrameBridge_nativeProcess(
        JNIEnv *env, jclass, jlong handle, jintArray jobArray,
        jobjectArray inputs, jobject output) {
    opcamera::hdr::HdrEngine *engine = FromHandle(handle);
    if (engine == nullptr || jobArray == nullptr || inputs == nullptr ||
        output == nullptr) {
        return opcamera::hdr::kHdrInvalid;
    }
    if (env->GetArrayLength(jobArray) != kJobInts ||
        env->GetArrayLength(inputs) != kFrameCount) {
        return opcamera::hdr::kHdrInvalid;
    }
    jint values[kJobInts];
    env->GetIntArrayRegion(jobArray, 0, kJobInts, values);
    opcamera::hdr::HdrJob job;
    if (!FillJob(values, &job)) {
        return opcamera::hdr::kHdrInvalid;
    }
    const uint8_t *frames[kFrameCount] = {nullptr, nullptr, nullptr};
    for (jsize i = 0; i < kFrameCount; ++i) {
        jobject buffer = env->GetObjectArrayElement(inputs, i);
        if (buffer == nullptr) {
            return opcamera::hdr::kHdrInvalid;
        }
        void *address = env->GetDirectBufferAddress(buffer);
        const jlong capacity = env->GetDirectBufferCapacity(buffer);
        env->DeleteLocalRef(buffer);
        if (address == nullptr || capacity < 0 ||
            static_cast<uint32_t>(capacity) <
                    opcamera::hdr::kHdrFrameBytes) {
            return opcamera::hdr::kHdrInvalid;
        }
        frames[i] = static_cast<const uint8_t *>(address);
    }
    void *outAddress = env->GetDirectBufferAddress(output);
    const jlong outCapacity = env->GetDirectBufferCapacity(output);
    if (outAddress == nullptr || outCapacity < 0 ||
        static_cast<uint32_t>(outCapacity) <
                opcamera::hdr::kHdrFrameBytes) {
        return opcamera::hdr::kHdrInvalid;
    }
    return engine->Process(job, frames, static_cast<uint8_t *>(outAddress));
}

extern "C" JNIEXPORT void JNICALL
Java_org_lineageos_opcamera_processor_HdrFrameBridge_nativeClose(
        JNIEnv *, jclass, jlong handle) {
    opcamera::hdr::HdrEngine *engine = FromHandle(handle);
    CloseOrDefer(engine);
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_lineageos_opcamera_processor_HdrFrameBridge_nativeCapabilities(
        JNIEnv *env, jclass) {
    jclass stringClass = env->FindClass("java/lang/String");
    if (stringClass == nullptr) {
        return nullptr;
    }
    const opcamera::hdr::HdrQualificationRecord *records =
            opcamera::hdr::HdrCandidateRecords();
    const size_t count = opcamera::hdr::HdrCandidateRecordCount();
    const opcamera::hdr::HdrDeviceVariant runtime_variant =
            opcamera::hdr::ReadHdrDeviceVariant();
    if (count == 0 || records == nullptr) {
        __android_log_print(ANDROID_LOG_INFO, "OpCameraHdr",
                            "nativeCapabilities records=%zu variant=%d",
                            count, static_cast<int>(runtime_variant));
        return env->NewObjectArray(0, stringClass, nullptr);
    }
    const opcamera::hdr::HdrQualificationRecord **eligible =
            static_cast<const opcamera::hdr::HdrQualificationRecord **>(
                    calloc(count, sizeof(*eligible)));
    if (eligible == nullptr) {
        return nullptr;
    }
    size_t qualified = 0;
    for (size_t i = 0; i < count; ++i) {
        if (opcamera::hdr::IsQualifiedHdrRecord(records[i], runtime_variant)) {
            eligible[qualified++] = &records[i];
        }
    }
    __android_log_print(ANDROID_LOG_INFO, "OpCameraHdr",
                        "nativeCapabilities records=%zu variant=%d qualified=%zu",
                        count, static_cast<int>(runtime_variant), qualified);
    jobjectArray result = env->NewObjectArray(
            static_cast<jsize>(qualified), stringClass, nullptr);
    if (result == nullptr) {
        free(eligible);
        return nullptr;
    }
    for (size_t i = 0; i < qualified; ++i) {
        const opcamera::hdr::HdrQualificationRecord &record = *eligible[i];
        char line[256];
        char digest[65];
        for (size_t byte = 0; byte < 32; ++byte) {
            snprintf(digest + byte * 2, 3, "%02x",
                     record.nativeModuleSha256[byte]);
        }
        digest[64] = '\0';
        snprintf(line, sizeof(line), "hdr|%u|%u|%u|YUV_420_888|%s",
                 record.cameraId, record.width, record.height, digest);
        jstring value = env->NewStringUTF(line);
        if (value == nullptr) {
            free(eligible);
            return nullptr;
        }
        env->SetObjectArrayElement(result, static_cast<jsize>(i), value);
        env->DeleteLocalRef(value);
    }
    free(eligible);
    return result;
}
