/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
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

package android.content

import android.os.IBinder
import java.util.concurrent.Executor

data class ComponentName(
    val packageName: String,
    val className: String
)

class Intent(val action: String) {
    var component: ComponentName? = null
        private set

    fun setComponent(value: ComponentName): Intent = apply {
        component = value
    }
}

interface ServiceConnection {
    fun onServiceConnected(name: ComponentName, binder: IBinder)
    fun onServiceDisconnected(name: ComponentName)
    fun onBindingDied(name: ComponentName)
    fun onNullBinding(name: ComponentName)
}

abstract class Context {
    open val applicationContext: Context? get() = this

    abstract fun bindService(
        intent: Intent,
        flags: Int,
        executor: Executor,
        connection: ServiceConnection
    ): Boolean

    open fun bindService(
        intent: Intent,
        connection: ServiceConnection,
        flags: Int
    ): Boolean = bindService(intent, flags, Executor { it.run() }, connection)

    abstract fun unbindService(connection: ServiceConnection)

    companion object {
        const val BIND_AUTO_CREATE = 1
    }
}
