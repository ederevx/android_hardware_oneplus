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
internal class OnePlusSessionConfig(
    outputs: List<OnePlusOutputConfig>,
    private val sessionTemplateId: Int,
    sessionParameters: Map<CaptureRequest.Key<*>, Any?>
) : Camera2SessionConfigImpl {
    private val orderedOutputs: List<OnePlusOutputConfig> =
        Collections.unmodifiableList(ArrayList(outputs))

    private val byRole: Map<OnePlusOutputRole, OnePlusOutputConfig> =
        Collections.unmodifiableMap(
            LinkedHashMap<OnePlusOutputRole, OnePlusOutputConfig>().apply {
                for (output in orderedOutputs) {
                    put(output.role, output)
                }
            }
        )

    private val parametersBase: Map<CaptureRequest.Key<*>, Any?> =
        Collections.unmodifiableMap(LinkedHashMap(sessionParameters))

    internal fun outputFor(role: OnePlusOutputRole): OnePlusOutputConfig? = byRole[role]

    internal fun idFor(role: OnePlusOutputRole): Int? = byRole[role]?.getId()

    internal fun roles(): Set<OnePlusOutputRole> = Collections.unmodifiableSet(byRole.keys)

    internal fun baseParameters(): Map<CaptureRequest.Key<*>, Any?> = parametersBase

    override fun getOutputConfigs(): List<Camera2OutputConfigImpl> = orderedOutputs

    override fun getSessionParameters(): Map<CaptureRequest.Key<*>, Any?> =
        LinkedHashMap(parametersBase)

    override fun getSessionTemplateId(): Int = sessionTemplateId

    override fun getSessionType(): Int = -1

    override fun toString(): String =
        "OnePlusSessionConfig(outputs=${orderedOutputs.size}, " +
            "parameters=${parametersBase.size})"
}
