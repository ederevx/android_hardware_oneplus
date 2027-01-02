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

package org.lineageos.opcamera.processor

import org.lineageos.opcamera.processing.HdrCapability
import org.lineageos.opcamera.processing.ProcessingLimits

internal object HdrCapabilityProvider {
    private val SHA256_PATTERN = Regex("^[0-9a-f]{64}$")

    fun capabilities(): Array<HdrCapability> {
        if (!HdrNativeLoader.ensureLoaded()) {
            return emptyArray()
        }
        val lines = try {
            HdrFrameBridge().capabilities()
        } catch (_: LinkageError) {
            return emptyArray()
        } catch (_: RuntimeException) {
            return emptyArray()
        }
        return parse(lines)
    }

    fun parse(lines: Array<String>): Array<HdrCapability> {
        val result = ArrayList<HdrCapability>()
        val seen = HashSet<String>()
        for (line in lines) {
            val parts = line.split('|')
            if (parts.size != 6) {
                continue
            }
            val feature = parts[0]
            val cameraId = parts[1]
            val width = parts[2].toIntOrNull() ?: continue
            val height = parts[3].toIntOrNull() ?: continue
            val format = parts[4]
            val digest = parts[5]
            if (feature != HdrJobMetadata.FEATURE ||
                (cameraId != "0" && cameraId != "1") ||
                width != ProcessingLimits.HDR_WIDTH ||
                height != ProcessingLimits.HDR_HEIGHT ||
                format != HdrJobMetadata.FORMAT ||
                !SHA256_PATTERN.matches(digest)
            ) {
                continue
            }
            if (!seen.add("$cameraId|$digest")) {
                continue
            }
            result.add(HdrCapability(feature, cameraId, width, height, format, digest))
        }
        return result.toTypedArray()
    }
}
