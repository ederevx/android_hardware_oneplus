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

package org.lineageos.opcamera.processing

enum class ProcessingStatus(val code: Int) {
    OK(0),
    INVALID_FRAME(1),
    LIMIT_EXCEEDED(2),
    NOT_OPEN(3),
    ALREADY_OPEN(4),
    BACKEND_UNAVAILABLE(5),
    BACKEND_FAILURE(6),
    BUSY(7),
    UNQUALIFIED(8),
    METADATA_INVALID(9),
    DEADLINE_EXCEEDED(10),
    OUTPUT_INVALID(11);

    companion object {
        fun fromCode(code: Int): ProcessingStatus =
            values().firstOrNull { it.code == code } ?: BACKEND_FAILURE
    }
}
