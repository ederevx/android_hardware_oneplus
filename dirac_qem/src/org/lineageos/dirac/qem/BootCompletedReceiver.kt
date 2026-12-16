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

package org.lineageos.dirac.qem

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.media.audiofx.AudioEffect

class BootCompletedReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        when (intent.action) {
            // Before unlock the effect can be driven directly, and after unlock
            // the route needs the process that hears the jack event; a player
            // opening an effect session needs that same process for what it
            // plays. The effect is global, so a session close needs nothing.
            Intent.ACTION_LOCKED_BOOT_COMPLETED -> DiracQemEffect.apply(context)
            Intent.ACTION_BOOT_COMPLETED,
            AudioEffect.ACTION_OPEN_AUDIO_EFFECT_CONTROL_SESSION -> DiracRouteService.start(context)
        }
    }
}
