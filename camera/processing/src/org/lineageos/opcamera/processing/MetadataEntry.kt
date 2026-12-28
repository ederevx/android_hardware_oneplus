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

class MetadataEntry(
    val key: Int,
    val type: Int,
    val intValue: Int,
    val floatValue: Float,
    ints: IntArray
) : Parcelable {
    val ints: IntArray = ints.copyOf()

    override fun describeContents(): Int = 0

    override fun writeToParcel(dest: Parcel, flags: Int) {
        dest.writeInt(key)
        dest.writeInt(type)
        dest.writeInt(intValue)
        dest.writeFloat(floatValue)
        dest.writeInt(ints.size)
        for (value in ints) {
            dest.writeInt(value)
        }
    }

    companion object {
        @JvmField
        val CREATOR: Parcelable.Creator<MetadataEntry> =
            object : Parcelable.Creator<MetadataEntry> {
                override fun createFromParcel(source: Parcel): MetadataEntry {
                    val key = source.readInt()
                    val type = source.readInt()
                    val intValue = source.readInt()
                    val floatValue = source.readFloat()
                    val intCount = source.readInt()
                    if (intCount < 0 || intCount > ProcessingLimits.MAX_METADATA_INTS) {
                        throw BadParcelableException(
                            "Invalid metadata int count: $intCount"
                        )
                    }
                    val ints = IntArray(intCount)
                    for (index in 0 until intCount) {
                        ints[index] = source.readInt()
                    }
                    return MetadataEntry(key, type, intValue, floatValue, ints)
                }

                override fun newArray(size: Int): Array<MetadataEntry?> =
                    arrayOfNulls(size)
            }
    }
}
