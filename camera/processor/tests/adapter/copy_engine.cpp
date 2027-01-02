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

#include <string.h>

namespace opcamera {

namespace {

int g_context = 0;

void *CopyOpen() {
    return &g_context;
}

int CopyProcess(void *, const FrameSet *frames) {
    if (frames == nullptr || frames->input_count < 1) {
        return kFrameInvalid;
    }
    const Frame &luma_source = frames->inputs[0];
    const Frame &chroma_source = frames->inputs[frames->input_count - 1];
    const Frame &output = frames->output;
    const int chroma_width = (output.width + 1) / 2;
    const int chroma_rows = (output.height + 1) / 2;
    for (int row = 0; row < output.height; ++row) {
        memcpy(
            output.planes[0].data + row * output.planes[0].stride,
            luma_source.planes[0].data + row * luma_source.planes[0].stride,
            static_cast<size_t>(output.width)
        );
    }
    for (int row = 0; row < chroma_rows; ++row) {
        memcpy(
            output.planes[1].data + row * output.planes[1].stride,
            chroma_source.planes[1].data + row * chroma_source.planes[1].stride,
            static_cast<size_t>(chroma_width)
        );
        memcpy(
            output.planes[2].data + row * output.planes[2].stride,
            chroma_source.planes[2].data + row * chroma_source.planes[2].stride,
            static_cast<size_t>(chroma_width)
        );
    }
    return kFrameOk;
}

void CopyClose(void *) {}

const EngineOps kCopyEngine = {
    CopyOpen,
    CopyProcess,
    CopyClose,
};

}  // namespace

const EngineOps &ProductionEngineOps() {
    return kCopyEngine;
}

}  // namespace opcamera
