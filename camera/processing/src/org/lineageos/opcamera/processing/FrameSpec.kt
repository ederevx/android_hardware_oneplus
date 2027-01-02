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

class FrameSpec(
    val width: Int,
    val height: Int,
    val formatCode: Int,
    val planes: List<PlaneSpec>
) : Parcelable {
    constructor(
        width: Int,
        height: Int,
        format: FrameFormat,
        planes: List<PlaneSpec>
    ) : this(width, height, format.code, planes)

    val format: FrameFormat?
        get() = FrameFormat.fromCode(formatCode)

    override fun describeContents(): Int = 0

    override fun writeToParcel(dest: Parcel, flags: Int) {
        dest.writeInt(width)
        dest.writeInt(height)
        dest.writeInt(formatCode)
        dest.writeInt(planes.size)
        for (plane in planes) {
            plane.writeToParcel(dest, flags)
        }
    }

    companion object {
        @JvmField
        val CREATOR: Parcelable.Creator<FrameSpec> =
            object : Parcelable.Creator<FrameSpec> {
                override fun createFromParcel(source: Parcel): FrameSpec {
                    val width = source.readInt()
                    val height = source.readInt()
                    val formatCode = source.readInt()
                    val planeCount = source.readInt()
                    if (planeCount < 0 || planeCount > ProcessingLimits.MAX_PLANES) {
                        throw BadParcelableException(
                            "Invalid plane count: $planeCount"
                        )
                    }
                    val planes = ArrayList<PlaneSpec>(planeCount)
                    for (index in 0 until planeCount) {
                        planes.add(PlaneSpec.CREATOR.createFromParcel(source))
                    }
                    return FrameSpec(width, height, formatCode, planes)
                }

                override fun newArray(size: Int): Array<FrameSpec?> =
                    arrayOfNulls(size)
            }
    }
}
