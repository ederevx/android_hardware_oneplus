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

import org.lineageos.opcamera.processing.FrameBuffers
import org.lineageos.opcamera.processing.FrameFormat
import org.lineageos.opcamera.processing.FrameProcessor
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingStatus

internal class SyntheticFrameProcessor : FrameProcessor {
    var processCount: Int = 0
        private set
    var closeCount: Int = 0
        private set
    var lastMetadata: ProcessingMetadata? = null
        private set
    var lastInputCount: Int = 0
        private set
    var lastInputSpecs: List<FrameSpec> = emptyList()
        private set
    var lastInputPlaneLengths: List<List<Int>> = emptyList()
        private set
    var lastOutputSpec: FrameSpec? = null
        private set
    var lastOutputPlaneLengths: List<Int> = emptyList()
        private set

    override fun process(
        metadata: ProcessingMetadata,
        inputs: List<FrameBuffers>,
        output: FrameBuffers
    ): ProcessingStatus {
        processCount += 1
        lastMetadata = metadata
        lastInputCount = inputs.size
        lastInputSpecs = inputs.map { it.spec }
        lastInputPlaneLengths = inputs.map { frame ->
            (0 until frame.spec.planes.size).map { index ->
                frame.plane(index).limit()
            }
        }
        lastOutputSpec = output.spec
        lastOutputPlaneLengths = (0 until output.spec.planes.size).map { index ->
            output.plane(index).limit()
        }
        if (inputs.isNotEmpty()) {
            val source = inputs[0]
            for (index in 0 until FrameFormat.YUV420_PLANAR.planeCount) {
                val sourcePlane = source.plane(index)
                val target = output.plane(index)
                target.put(sourcePlane)
            }
        }
        return ProcessingStatus.OK
    }

    override fun close() {
        closeCount += 1
    }
}

internal class FailingFrameProcessor : FrameProcessor {
    var processCount: Int = 0
        private set
    var closeCount: Int = 0
        private set

    override fun process(
        metadata: ProcessingMetadata,
        inputs: List<FrameBuffers>,
        output: FrameBuffers
    ): ProcessingStatus {
        processCount += 1
        return ProcessingStatus.BACKEND_FAILURE
    }

    override fun close() {
        closeCount += 1
    }
}

internal class ThrowingFrameProcessor : FrameProcessor {
    var processCount: Int = 0
        private set
    var closeCount: Int = 0
        private set

    override fun process(
        metadata: ProcessingMetadata,
        inputs: List<FrameBuffers>,
        output: FrameBuffers
    ): ProcessingStatus {
        processCount += 1
        throw IllegalStateException("backend failure")
    }

    override fun close() {
        closeCount += 1
    }
}
