/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.opcamera.processor

import android.os.IBinder
import org.lineageos.opcamera.processing.HdrCapability

interface IProcessingSessionFactory {
    fun createSession(): IProcessingSession
    fun getHdrCapabilities(): Array<HdrCapability>?

    object Stub {
        fun asInterface(binder: IBinder): IProcessingSessionFactory? =
            binder as? IProcessingSessionFactory
    }
}
