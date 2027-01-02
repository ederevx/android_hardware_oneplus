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

#ifndef OPCAMERA_HDR_LOG_CAPTURE_H_
#define OPCAMERA_HDR_LOG_CAPTURE_H_

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Installs the executable's __android_log_print interposer before the vendor
// wrapper is invoked and records only processing-relevant vendor log lines.
void opcamera_log_capture_start(void);
void opcamera_log_capture_stop(void);
void opcamera_log_capture_reset(void);
int opcamera_log_capture_count(void);
bool opcamera_log_capture_contains(const char* tag, const char* text);
bool opcamera_log_capture_find_int(const char* tag, const char* needle,
                                   int* value);
bool opcamera_log_capture_has_any(const char* tag, const char* text);

#ifdef __cplusplus
}
#endif

#endif  // OPCAMERA_HDR_LOG_CAPTURE_H_
