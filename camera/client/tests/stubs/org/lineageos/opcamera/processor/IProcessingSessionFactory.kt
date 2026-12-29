/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.opcamera.processor

import android.os.IBinder

interface IProcessingSessionFactory {
    fun createSession(): IProcessingSession

    object Stub {
        fun asInterface(binder: IBinder): IProcessingSessionFactory? =
            binder as? IProcessingSessionFactory
    }
}
