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

namespace {

void *UnavailableOpen() {
    return nullptr;
}

int UnavailableProcess(void *, const FrameSet *) {
    return kFrameUnavailable;
}

void UnavailableClose(void *) {}

const EngineOps kUnavailableEngine = {
    UnavailableOpen,
    UnavailableProcess,
    UnavailableClose,
};

}  // namespace

const EngineOps &ProductionEngineOps() {
    return kUnavailableEngine;
}

}  // namespace opcamera
