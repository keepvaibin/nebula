// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Predictive back (Android 13+): the callback hands the game a back press and release; while arranging, back cancels. */
class BackGestureTest {
    private class Recorder : BackGesture.Sink {
        val events = mutableListOf<String>()
        override fun finishArranging() {
            events.add("cancel arranging")
        }

        override fun key(keyCode: Int, down: Boolean) {
            events.add("$keyCode ${if (down) "down" else "up"}")
        }
    }

    @Test
    fun backIsTheBackKeyPressedAndReleased() {
        val sink = Recorder()
        BackGesture.deliver(false, sink)
        assertEquals(listOf("4 down", "4 up"), sink.events)
    }

    @Test
    fun arrangingTakesBackAsCancel() {
        val sink = Recorder()
        BackGesture.deliver(true, sink)
        assertEquals(listOf("cancel arranging"), sink.events)
    }

    @Test
    fun theCallbackFromAndroid13() {
        assertFalse(BackGesture.predictive(32))
        assertTrue(BackGesture.predictive(33))
        assertEquals(android.view.KeyEvent.KEYCODE_BACK, BackGesture.KEYCODE_BACK)
    }
}
