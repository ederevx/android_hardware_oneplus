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

import android.content.Context
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.os.Binder

internal class ProxyCallerAuthorizer(
    context: Context,
    private val allowedPackages: Set<String> = ProxyCallerPolicy.ALLOWED_PACKAGES
) {
    private val pm = context.packageManager
    private val processorPackage = context.packageName

    fun enforce(operation: String) {
        val uid = Binder.getCallingUid()

        val allowed = try {
            val token = Binder.clearCallingIdentity()
            try {
                val packages = pm.getPackagesForUid(uid)
                if (packages == null ||
                    packages.size != 1 ||
                    packages[0] !in ProxyCallerPolicy.ALLOWED_PACKAGES
                ) {
                    false
                } else {
                    val packageName = packages[0]
                    val info = pm.getApplicationInfo(packageName, 0)
                    val signerPackage = when (packageName) {
                        ProxyCallerPolicy.APERTURE_PACKAGE -> processorPackage
                        ProxyCallerPolicy.PROXY_PACKAGE -> "android"
                        else -> throw SecurityException()
                    }
                    ProxyCallerPolicy.allows(
                        callingUid = uid,
                        expectedUid = info.uid,
                        packages = packages,
                        systemApplication =
                            (info.flags and ApplicationInfo.FLAG_SYSTEM) != 0,
                        signatureMatches =
                            pm.checkSignatures(
                                packageName,
                                signerPackage
                            ) == PackageManager.SIGNATURE_MATCH,
                        allowedPackages = allowedPackages
                    )
                }
            } finally {
                Binder.restoreCallingIdentity(token)
            }
        } catch (_: PackageManager.NameNotFoundException) {
            false
        } catch (_: SecurityException) {
            false
        }

        if (!allowed) {
            throw SecurityException(
                "$operation denied for uid=$uid"
            )
        }
    }
}
