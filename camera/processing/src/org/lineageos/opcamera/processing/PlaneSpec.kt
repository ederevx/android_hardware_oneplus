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

import android.os.Parcel
import android.os.Parcelable

class PlaneSpec(
    val offset: Int,
    val stride: Int,
    val length: Int
) : Parcelable {
    override fun describeContents(): Int = 0

    override fun writeToParcel(dest: Parcel, flags: Int) {
        dest.writeInt(offset)
        dest.writeInt(stride)
        dest.writeInt(length)
    }

    companion object {
        @JvmField
        val CREATOR: Parcelable.Creator<PlaneSpec> =
            object : Parcelable.Creator<PlaneSpec> {
                override fun createFromParcel(source: Parcel): PlaneSpec =
                    PlaneSpec(
                        source.readInt(),
                        source.readInt(),
                        source.readInt()
                    )

                override fun newArray(size: Int): Array<PlaneSpec?> =
                    arrayOfNulls(size)
            }
    }
}
