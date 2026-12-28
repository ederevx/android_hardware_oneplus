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

package org.lineageos.opcamera.processor;

import android.os.IBinder;
import android.os.SharedMemory;
import org.lineageos.opcamera.processing.FrameSpec;
import org.lineageos.opcamera.processing.ProcessingRequest;

interface IProcessingSession {
    const int API_VERSION = 2;

    int begin(in FrameSpec inputSpec, in SharedMemory inputMemory, in FrameSpec outputSpec, in SharedMemory outputMemory, in IBinder clientToken);
    int process();
    void close();
    int beginRequest(in ProcessingRequest request, in SharedMemory inputMemory, in SharedMemory outputMemory, in IBinder clientToken);
}
