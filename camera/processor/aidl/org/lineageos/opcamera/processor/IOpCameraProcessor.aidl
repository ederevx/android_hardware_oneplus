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

package org.lineageos.opcamera.processor;

interface IOpCameraProcessor {
    const int API_VERSION = 1;

    const int STATUS_READY = 0;
    const int STATUS_PENDING = 1;
    const int STATUS_LIBRARY_FAILED = 2;
    const int STATUS_SYMBOL_FAILED = 3;
    const int STATUS_JNI_FAILED = 4;
    const int STATUS_WRONG_ABI = 5;

    int getApiVersion();
    int getLoaderStatus();
}
