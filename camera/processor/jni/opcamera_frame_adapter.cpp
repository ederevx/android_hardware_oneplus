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

#include "opcamera_frame_adapter.h"

namespace opcamera {

bool FrameAdapter::Open(const EngineOps &ops) {
    if (engine_ != nullptr) {
        return true;
    }
    ops_ = ops;
    engine_ = ops_.open();
    return engine_ != nullptr;
}

void FrameAdapter::Close() {
    if (engine_ != nullptr) {
        ops_.close(engine_);
        engine_ = nullptr;
    }
}

int FrameAdapter::Process(const FrameSet &frames) const {
    if (engine_ == nullptr) {
        return kFrameUnavailable;
    }
    if (frames.input_count < 1 || frames.input_count > kMaxInputFrames) {
        return kFrameInvalid;
    }
    for (int index = 0; index < frames.input_count; ++index) {
        if (!ValidFrame(frames.inputs[index])) {
            return kFrameInvalid;
        }
    }
    if (!ValidFrame(frames.output)) {
        return kFrameInvalid;
    }
    const int status = ops_.process(engine_, &frames);
    return status >= kFrameOk && status <= kFrameFailure ? status : kFrameFailure;
}

bool FrameAdapter::ValidFrame(const Frame &frame) {
    if (frame.format != kFormatYuv420Planar || frame.width <= 0 || frame.height <= 0 ||
        frame.width > kMaxDimension || frame.height > kMaxDimension) {
        return false;
    }
    for (int plane = 0; plane < kFramePlanes; ++plane) {
        const int64_t columns = plane == 0 ? frame.width : (frame.width + 1) / 2;
        const int64_t rows = plane == 0 ? frame.height : (frame.height + 1) / 2;
        if (!ValidPlane(frame.planes[plane], columns, rows)) {
            return false;
        }
    }
    return true;
}

bool FrameAdapter::ValidPlane(const Plane &plane, int64_t columns, int64_t rows) {
    return plane.data != nullptr && plane.length > 0 && plane.stride >= columns &&
           static_cast<int64_t>(plane.length) <= plane.capacity &&
           static_cast<int64_t>(plane.stride) * rows <= plane.length;
}

}  // namespace opcamera
