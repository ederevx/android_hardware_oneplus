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

#ifndef OPCAMERA_FRAME_ADAPTER_H_
#define OPCAMERA_FRAME_ADAPTER_H_

#include <stdint.h>

namespace opcamera {

constexpr int kFrameOk = 0;
constexpr int kFrameInvalid = 1;
constexpr int kFrameUnavailable = 2;
constexpr int kFrameFailure = 3;

constexpr int kMaxInputFrames = 4;
constexpr int kFramePlanes = 3;
constexpr int kMaxDimension = 8192;
constexpr int kFormatYuv420Planar = 0x23;

struct Plane {
    uint8_t *data;
    int64_t capacity;
    int32_t stride;
    int32_t length;
};

struct Frame {
    int32_t width;
    int32_t height;
    int32_t format;
    Plane planes[kFramePlanes];
};

struct FrameSet {
    int32_t input_count;
    Frame inputs[kMaxInputFrames];
    Frame output;
};

struct EngineOps {
    void *(*open)();
    int (*process)(void *engine, const FrameSet *frames);
    void (*close)(void *engine);
};

const EngineOps &ProductionEngineOps();

// Zero-initialize before Open: calloc in JNI, FrameAdapter adapter{} in tests.
class FrameAdapter {
  public:
    bool Open(const EngineOps &ops);
    int Process(const FrameSet &frames) const;
    void Close();

  private:
    static bool ValidFrame(const Frame &frame);
    static bool ValidPlane(const Plane &plane, int64_t columns, int64_t rows);

    EngineOps ops_;
    void *engine_;
};

}  // namespace opcamera

#endif  // OPCAMERA_FRAME_ADAPTER_H_
