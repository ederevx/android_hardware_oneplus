/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
package org.lineageos.opcamera.client

object ProcessingSelfCheckFrame {
    const val WIDTH = 64
    const val HEIGHT = 64
    // Deliberately padded: exercises stride != width on device.
    const val LUMA_STRIDE = 72
    const val PAD: Byte = 0xEE.toByte()
    const val LUMA_BYTES = LUMA_STRIDE * HEIGHT

    private val FNV_OFFSET: Long = 0xcbf29ce484222325UL.toLong()
    private val FNV_PRIME: Long = 0x100000001b3UL.toLong()

    fun luma(): ByteArray {
        val out = ByteArray(LUMA_BYTES) { PAD }
        for (row in 0 until HEIGHT) {
            val base = row * LUMA_STRIDE
            for (column in 0 until WIDTH) {
                out[base + column] = ((column * 3 + row * 5 + 17) and 0xFF).toByte()
            }
        }
        return out
    }

    fun digest(bytes: ByteArray, size: Int): Long {
        var hash = FNV_OFFSET
        val limit = minOf(size, bytes.size)
        for (index in 0 until limit) {
            hash = hash xor (bytes[index].toLong() and 0xFF)
            hash *= FNV_PRIME
        }
        return hash
    }

    fun activeDigest(bytes: ByteArray): Long {
        var hash = FNV_OFFSET
        for (row in 0 until HEIGHT) {
            val base = row * LUMA_STRIDE
            for (column in 0 until WIDTH) {
                hash = hash xor (bytes[base + column].toLong() and 0xFF)
                hash *= FNV_PRIME
            }
        }
        return hash
    }

    fun paddingIntact(bytes: ByteArray): Boolean {
        if (bytes.size < LUMA_BYTES) {
            return false
        }
        for (row in 0 until HEIGHT) {
            val base = row * LUMA_STRIDE
            for (column in WIDTH until LUMA_STRIDE) {
                if (bytes[base + column] != PAD) {
                    return false
                }
            }
        }
        return true
    }
}
