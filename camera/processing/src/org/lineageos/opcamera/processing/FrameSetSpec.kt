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

import android.os.BadParcelableException
import android.os.Parcel
import android.os.Parcelable

class FrameSetSpec(frames: List<FrameSpec>) : Parcelable {
    val frames: List<FrameSpec> = frames.toList()

    override fun describeContents(): Int = 0

    override fun writeToParcel(dest: Parcel, flags: Int) {
        dest.writeInt(frames.size)
        for (frame in frames) {
            frame.writeToParcel(dest, flags)
        }
    }

    companion object {
        @JvmField
        val CREATOR: Parcelable.Creator<FrameSetSpec> =
            object : Parcelable.Creator<FrameSetSpec> {
                override fun createFromParcel(source: Parcel): FrameSetSpec {
                    val frameCount = source.readInt()
                    if (frameCount < 0 || frameCount > ProcessingLimits.MAX_INPUT_FRAMES) {
                        throw BadParcelableException(
                            "Invalid frame count: $frameCount"
                        )
                    }
                    val frames = ArrayList<FrameSpec>(frameCount)
                    for (index in 0 until frameCount) {
                        frames.add(FrameSpec.CREATOR.createFromParcel(source))
                    }
                    return FrameSetSpec(frames)
                }

                override fun newArray(size: Int): Array<FrameSetSpec?> =
                    arrayOfNulls(size)
            }
    }
}
