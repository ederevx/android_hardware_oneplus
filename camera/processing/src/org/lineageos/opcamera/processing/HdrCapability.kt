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

/**
 * A qualified vendor HDR capability reported by OpCameraProcessor.
 *
 * [digestSha256] is the lowercase hex SHA-256 of the pinned native vendor
 * module that backs this capability. An empty capability list means vendor
 * HDR is not qualified for this device.
 */
class HdrCapability(
    val feature: String,
    val cameraId: String,
    val width: Int,
    val height: Int,
    val format: String,
    val digestSha256: String
) : Parcelable {
    override fun describeContents(): Int = 0

    override fun writeToParcel(dest: Parcel, flags: Int) {
        dest.writeString(feature)
        dest.writeString(cameraId)
        dest.writeInt(width)
        dest.writeInt(height)
        dest.writeString(format)
        dest.writeString(digestSha256)
    }

    companion object {
        const val MAX_STRING = 128

        @JvmField
        val CREATOR: Parcelable.Creator<HdrCapability> =
            object : Parcelable.Creator<HdrCapability> {
                override fun createFromParcel(source: Parcel): HdrCapability =
                    HdrCapability(
                        source.readBoundedString(),
                        source.readBoundedString(),
                        source.readInt(),
                        source.readInt(),
                        source.readBoundedString(),
                        source.readBoundedString()
                    )

                override fun newArray(size: Int): Array<HdrCapability?> =
                    arrayOfNulls(size)
            }

        private fun Parcel.readBoundedString(): String {
            val value = readString()
                ?: throw BadParcelableException("Missing capability string")
            if (value.length > MAX_STRING) {
                throw BadParcelableException("Capability string too long")
            }
            return value
        }
    }
}
