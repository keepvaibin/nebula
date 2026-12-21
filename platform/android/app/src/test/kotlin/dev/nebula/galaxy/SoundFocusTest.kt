// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.media.AudioManager
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SoundFocusTest {
    @Test
    fun aCallOrAnotherAppSilencesTheGame() {
        assertTrue(SoundFocus.silences(AudioManager.AUDIOFOCUS_LOSS))
        assertTrue(SoundFocus.silences(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT))
    }

    @Test
    fun aShortSoundIsTheSystemsToLowerTheGameUnder() {
        assertFalse(SoundFocus.silences(AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK))
        assertFalse(SoundFocus.silences(AudioManager.AUDIOFOCUS_GAIN))
    }
}
