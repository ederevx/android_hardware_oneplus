/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
package org.lineageos.opcamera.processor

import java.util.concurrent.atomic.AtomicBoolean
import org.lineageos.opcamera.processing.FrameBuffers
import org.lineageos.opcamera.processing.FrameFormat
import org.lineageos.opcamera.processing.FrameProcessor
import org.lineageos.opcamera.processing.FrameSpec
import org.lineageos.opcamera.processing.ProcessingMetadata
import org.lineageos.opcamera.processing.ProcessingStatus

/**
 * First production backend. Three-tap horizontal luma smoothing with clamped
 * edges; chroma planes are copied verbatim from the first input frame.
 *
 * Deterministic and allocation-free. Writes only inside [0, width) of each
 * active row, so row padding is preserved. Rejects any input whose stride is
 * below the plane width, which the processing boundary does not check.
 */
internal class LumaSmoothFrameProcessor : FrameProcessor {
    private val closed = AtomicBoolean(false)

    override fun process(
        metadata: ProcessingMetadata,
        inputs: List<FrameBuffers>,
        output: FrameBuffers
    ): ProcessingStatus {
        if (closed.get()) {
            return ProcessingStatus.NOT_OPEN
        }
        if (inputs.isEmpty()) {
            return ProcessingStatus.INVALID_FRAME
        }
        val source = inputs[0]
        val status = checkSpec(source.spec, output.spec)
        if (status != ProcessingStatus.OK) {
            return status
        }
        smoothLuma(source, output)
        copyChroma(source, output, 1)
        copyChroma(source, output, 2)
        return ProcessingStatus.OK
    }

    override fun close() {
        closed.set(true)
    }

    private fun smoothLuma(source: FrameBuffers, output: FrameBuffers) {
        val width = source.spec.width
        val height = source.spec.height
        val sourceStride = source.spec.planes[0].stride
        val targetStride = output.spec.planes[0].stride
        val from = source.plane(0)
        val to = output.plane(0)
        for (row in 0 until height) {
            val sourceRow = row * sourceStride
            val targetRow = row * targetStride
            for (column in 0 until width) {
                val left = (from.get(sourceRow + if (column > 0) column - 1 else 0).toInt() and 0xFF)
                val center = (from.get(sourceRow + column).toInt() and 0xFF)
                val rightIndex = if (column + 1 < width) column + 1 else width - 1
                val right = (from.get(sourceRow + rightIndex).toInt() and 0xFF)
                val smoothed = (left + 2 * center + right + 2) shr 2
                to.put(targetRow + column, smoothed.coerceAtMost(0xFF).toByte())
            }
        }
    }

    private fun copyChroma(source: FrameBuffers, output: FrameBuffers, plane: Int) {
        val columns = (source.spec.width + 1) / 2
        val rows = (source.spec.height + 1) / 2
        val sourceStride = source.spec.planes[plane].stride
        val targetStride = output.spec.planes[plane].stride
        val from = source.plane(plane)
        val to = output.plane(plane)
        for (row in 0 until rows) {
            val sourceRow = row * sourceStride
            val targetRow = row * targetStride
            for (column in 0 until columns) {
                to.put(targetRow + column, from.get(sourceRow + column))
            }
        }
    }

    private fun checkSpec(source: FrameSpec, target: FrameSpec): ProcessingStatus {
        if (source.formatCode != FrameFormat.YUV420_PLANAR.code ||
            target.formatCode != FrameFormat.YUV420_PLANAR.code
        ) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (source.width != target.width || source.height != target.height) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (source.planes.size != 3 || target.planes.size != 3) {
            return ProcessingStatus.INVALID_FRAME
        }
        if (!planesUsable(source) || !planesUsable(target)) {
            return ProcessingStatus.INVALID_FRAME
        }
        return ProcessingStatus.OK
    }

    private fun planesUsable(spec: FrameSpec): Boolean {
        val chromaWidth = (spec.width + 1) / 2
        val chromaRows = (spec.height + 1) / 2
        val luma = spec.planes[0]
        if (luma.stride < spec.width) {
            return false
        }
        if (luma.length.toLong() < luma.stride.toLong() * spec.height.toLong()) {
            return false
        }
        for (index in 1..2) {
            val plane = spec.planes[index]
            if (plane.stride < chromaWidth) {
                return false
            }
            if (plane.length.toLong() < plane.stride.toLong() * chromaRows.toLong()) {
                return false
            }
        }
        return true
    }
}
