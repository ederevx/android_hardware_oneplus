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

internal object ProxyCallerPolicy {
    const val PROXY_PACKAGE = "com.android.cameraextensions"
    const val APERTURE_PACKAGE = "org.lineageos.aperture"

    val ALLOWED_PACKAGES: Set<String> = setOf(
        PROXY_PACKAGE,
        APERTURE_PACKAGE
    )

    fun allows(
        callingUid: Int,
        expectedUid: Int,
        packages: Array<String>?,
        systemApplication: Boolean,
        signatureMatches: Boolean,
        allowedPackages: Set<String> = ALLOWED_PACKAGES
    ): Boolean {
        return callingUid >= 0 &&
            callingUid == expectedUid &&
            packages != null &&
            packages.size == 1 &&
            packages[0] in allowedPackages &&
            systemApplication &&
            signatureMatches
    }
}
