/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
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

package androidx.camera.extensions.impl.advanced

import android.annotation.SuppressLint
import android.hardware.camera2.CaptureRequest
import java.util.Collections

@SuppressLint("UnknownNullness")
internal class OnePlusRequest(
    targetOutputConfigIds: List<Int>,
    private val templateId: Int,
    parameters: Map<CaptureRequest.Key<*>, Any>
) : RequestProcessorImpl.Request {
    private val targetIds: List<Int> =
        Collections.unmodifiableList(ArrayList(targetOutputConfigIds))

    private val requestParameters: Map<CaptureRequest.Key<*>, Any> =
        Collections.unmodifiableMap(LinkedHashMap(parameters))

    override fun getTargetOutputConfigIds(): List<Int> = targetIds

    override fun getParameters(): Map<CaptureRequest.Key<*>, Any> = requestParameters

    override fun getTemplateId(): Int = templateId

    override fun toString(): String =
        "OnePlusRequest(targets=${targetIds.size}, " +
            "parameters=${requestParameters.size})"
}
