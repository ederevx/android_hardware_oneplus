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

#include <jni.h>
#include <stdint.h>
#include <stdlib.h>

#include "opcamera_frame_adapter.h"

namespace {

constexpr jsize kFrameFields = 3 + 2 * opcamera::kFramePlanes;
constexpr jsize kMaxGeometry = 1 + (opcamera::kMaxInputFrames + 1) * kFrameFields;

class FrameMarshaller {
  public:
    FrameMarshaller(JNIEnv *env, jintArray geometry, jobjectArray planes)
        : env_(env), geometry_(geometry), planes_(planes) {}
    bool Fill(opcamera::FrameSet *frames);

  private:
    bool ReadGeometry();
    bool FillFrame(jint index, opcamera::Frame *frame);
    bool FillPlane(jsize index, opcamera::Plane *plane);

    JNIEnv *env_;
    jintArray geometry_;
    jobjectArray planes_;
    jint values_[kMaxGeometry];
    jint input_count_ = 0;
};

bool FrameMarshaller::ReadGeometry() {
    const jsize length = env_->GetArrayLength(geometry_);
    if (length < 1 || length > kMaxGeometry) {
        return false;
    }
    env_->GetIntArrayRegion(geometry_, 0, length, values_);
    input_count_ = values_[0];
    if (input_count_ < 1 || input_count_ > opcamera::kMaxInputFrames) {
        return false;
    }
    const jsize frame_count = input_count_ + 1;
    return length == 1 + frame_count * kFrameFields &&
           env_->GetArrayLength(planes_) == frame_count * opcamera::kFramePlanes;
}

bool FrameMarshaller::Fill(opcamera::FrameSet *frames) {
    if (!ReadGeometry()) {
        return false;
    }
    frames->input_count = input_count_;
    for (jint index = 0; index < input_count_; ++index) {
        if (!FillFrame(index, &frames->inputs[index])) {
            return false;
        }
    }
    return FillFrame(input_count_, &frames->output);
}

bool FrameMarshaller::FillFrame(jint index, opcamera::Frame *frame) {
    const jint *values = values_ + 1 + index * kFrameFields;
    frame->width = values[0];
    frame->height = values[1];
    frame->format = values[2];
    for (int plane = 0; plane < opcamera::kFramePlanes; ++plane) {
        frame->planes[plane].stride = values[3 + 2 * plane];
        frame->planes[plane].length = values[4 + 2 * plane];
        if (!FillPlane(index * opcamera::kFramePlanes + plane, &frame->planes[plane])) {
            return false;
        }
    }
    return true;
}

bool FrameMarshaller::FillPlane(jsize index, opcamera::Plane *plane) {
    jobject buffer = env_->GetObjectArrayElement(planes_, index);
    if (buffer == nullptr) {
        return false;
    }
    plane->data = static_cast<uint8_t *>(env_->GetDirectBufferAddress(buffer));
    plane->capacity = env_->GetDirectBufferCapacity(buffer);
    env_->DeleteLocalRef(buffer);
    return plane->data != nullptr && plane->capacity >= 0;
}

static_assert(__is_trivial(opcamera::FrameAdapter),
              "FrameAdapter must be calloc-allocatable without C++ heap allocation");

opcamera::FrameAdapter *FromHandle(jlong handle) {
    return reinterpret_cast<opcamera::FrameAdapter *>(static_cast<intptr_t>(handle));
}

}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeOpen(JNIEnv *, jclass) {
    opcamera::FrameAdapter *adapter =
        static_cast<opcamera::FrameAdapter *>(calloc(1, sizeof(opcamera::FrameAdapter)));
    if (adapter == nullptr) {
        return 0;
    }
    if (!adapter->Open(opcamera::ProductionEngineOps())) {
        free(adapter);
        return 0;
    }
    return static_cast<jlong>(reinterpret_cast<intptr_t>(adapter));
}

extern "C" JNIEXPORT jint JNICALL
Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeProcess(
        JNIEnv *env, jclass, jlong handle, jintArray geometry, jobjectArray planes) {
    if (handle == 0 || geometry == nullptr || planes == nullptr) {
        return opcamera::kFrameInvalid;
    }
    opcamera::FrameSet frames{};
    FrameMarshaller marshaller(env, geometry, planes);
    if (!marshaller.Fill(&frames)) {
        return opcamera::kFrameInvalid;
    }
    return FromHandle(handle)->Process(frames);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lineageos_opcamera_processor_JniFrameBridge_nativeClose(JNIEnv *, jclass, jlong handle) {
    opcamera::FrameAdapter *adapter = FromHandle(handle);
    if (adapter == nullptr) {
        return;
    }
    adapter->Close();
    free(adapter);
}
