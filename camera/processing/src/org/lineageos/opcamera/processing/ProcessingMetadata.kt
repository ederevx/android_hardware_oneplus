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

class ProcessingMetadata(entries: List<MetadataEntry>) : Parcelable {
    val entries: List<MetadataEntry> = entries.toList()

    override fun describeContents(): Int = 0

    override fun writeToParcel(dest: Parcel, flags: Int) {
        dest.writeInt(entries.size)
        for (entry in entries) {
            entry.writeToParcel(dest, flags)
        }
    }

    companion object {
        const val TYPE_INT = 1
        const val TYPE_FLOAT = 2
        const val TYPE_INT_ARRAY = 3

        const val KEY_STRENGTH = 1
        const val KEY_FRAME_ROLES = 2
        const val KEY_FACE_RECTS = 3
        const val KEY_HDR_JOB = 4
        const val KEY_HDR_DIGEST = 5

        const val HDR_JOB_INTS = 22
        const val HDR_DIGEST_INTS = 8
        const val HDR_FRAME_COUNT = 3

        const val ROLE_DEFAULT = 0
        const val ROLE_DARK = 1
        const val ROLE_LIGHT = 2
        const val ROLE_REFERENCE = 3

        @JvmField
        val EMPTY: ProcessingMetadata = ProcessingMetadata(emptyList())

        @JvmField
        val CREATOR: Parcelable.Creator<ProcessingMetadata> =
            object : Parcelable.Creator<ProcessingMetadata> {
                override fun createFromParcel(source: Parcel): ProcessingMetadata {
                    val entryCount = source.readInt()
                    if (entryCount < 0 ||
                        entryCount > ProcessingLimits.MAX_METADATA_ENTRIES
                    ) {
                        throw BadParcelableException(
                            "Invalid metadata entry count: $entryCount"
                        )
                    }
                    val entries = ArrayList<MetadataEntry>(entryCount)
                    for (index in 0 until entryCount) {
                        entries.add(MetadataEntry.CREATOR.createFromParcel(source))
                    }
                    return ProcessingMetadata(entries)
                }

                override fun newArray(size: Int): Array<ProcessingMetadata?> =
                    arrayOfNulls(size)
            }
    }
}
