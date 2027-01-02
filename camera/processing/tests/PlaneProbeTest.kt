/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.opcamera.processing

import java.nio.ByteBuffer

private const val PLANE_BYTES = 15_925_248

private fun check(condition: Boolean, message: String) {
    if (!condition) error(message)
}

private fun testZeroYFails() {
    val bytes = ByteArray(PLANE_BYTES)
    val stats = PlaneProbe.sample(bytes, 0, bytes.size)
    check(!PlaneProbe.hasEvidence(stats), "all-zero Y must fail")
    check(stats.evidence == 0 && stats.zero == stats.samples, "zero counts")
}

private fun testPoisonYFails() {
    val bytes = ByteArray(PLANE_BYTES) { 0xa5.toByte() }
    val stats = PlaneProbe.sample(bytes, 0, bytes.size)
    check(!PlaneProbe.hasEvidence(stats), "poison Y must fail")
    check(stats.poison == stats.samples, "poison counts")
}

private fun testNeutralPasses() {
    val bytes = ByteArray(PLANE_BYTES) { 0x80.toByte() }
    val stats = PlaneProbe.sample(bytes, 0, bytes.size)
    check(PlaneProbe.hasEvidence(stats), "0x80 is not poison and is evidence")
}

private fun testFlatBrightPasses() {
    val bytes = ByteArray(PLANE_BYTES) { 0x20.toByte() }
    val stats = PlaneProbe.sample(bytes, 0, bytes.size)
    check(PlaneProbe.hasEvidence(stats), "flat 0x20 must pass")
}

private fun testSparseFails() {
    val bytes = ByteArray(PLANE_BYTES)
    bytes[0] = 1
    bytes[bytes.size - 1] = 1
    val stats = PlaneProbe.sample(bytes, 0, bytes.size)
    check(!PlaneProbe.hasEvidence(stats), "two nonzero bytes must fail")
    check(stats.evidence == 2, "sparse evidence count")
}

private fun testOnePercentFails() {
    val bytes = ByteArray(PLANE_BYTES)
    val count = bytes.size / 100
    for (index in 0 until count) {
        bytes[index] = 0x30
    }
    val stats = PlaneProbe.exact(bytes, 0, bytes.size)
    check(!PlaneProbe.hasEvidence(stats), "1% evidence must fail 1.5% threshold")
}

private fun testFivePercentPasses() {
    val bytes = ByteArray(PLANE_BYTES)
    val count = bytes.size / 20
    for (index in 0 until count) {
        bytes[index] = 0x30
    }
    val stats = PlaneProbe.exact(bytes, 0, bytes.size)
    check(PlaneProbe.hasEvidence(stats), "5% evidence must pass")
}

private fun testOffsetHonored() {
    val bytes = ByteArray(64) { 0x10.toByte() }
    val sub = PlaneProbe.exact(bytes, 32, 32)
    check(sub.length == 32 && sub.first == 0x10 && sub.last == 0x10, "offset")
    for (index in 32 until 64) {
        bytes[index] = 0
    }
    check(!PlaneProbe.hasEvidence(PlaneProbe.exact(bytes, 32, 32)), "offset zero")
}

private fun testBufferMatchesArray() {
    val bytes = ByteArray(64) { (it + 1).toByte() }
    val arrayStats = PlaneProbe.exact(bytes, 0, bytes.size)
    val bufferStats = PlaneProbe.exact(ByteBuffer.wrap(bytes), 0, bytes.size)
    check(arrayStats == bufferStats, "buffer and array stats must match")
    check(arrayStats.samples == 64, "exact sample count")
}

private fun testChecksumDeterministic() {
    val bytes = ByteArray(4096) { (it and 0xff).toByte() }
    val first = PlaneProbe.sample(bytes, 0, bytes.size)
    val second = PlaneProbe.sample(bytes, 0, bytes.size)
    check(first.checksum == second.checksum, "checksum must be deterministic")
    bytes[0] = (bytes[0] + 1).toByte()
    val changed = PlaneProbe.sample(bytes, 0, bytes.size)
    check(first.checksum != changed.checksum, "checksum must react to data")
}

fun main() {
    val cases = listOf(
        "zeroYFails" to ::testZeroYFails,
        "poisonYFails" to ::testPoisonYFails,
        "neutralPasses" to ::testNeutralPasses,
        "flatBrightPasses" to ::testFlatBrightPasses,
        "sparseFails" to ::testSparseFails,
        "onePercentFails" to ::testOnePercentFails,
        "fivePercentPasses" to ::testFivePercentPasses,
        "offsetHonored" to ::testOffsetHonored,
        "bufferMatchesArray" to ::testBufferMatchesArray,
        "checksumDeterministic" to ::testChecksumDeterministic,
    )
    var failed = 0
    for ((name, block) in cases) {
        try {
            block()
            println("PASS $name")
        } catch (error: Throwable) {
            println("FAIL $name: ${error.javaClass.name}: ${error.message}")
            failed += 1
        }
    }
    if (failed != 0) {
        kotlin.system.exitProcess(1)
    }
    println("${cases.size} passed")
}
