// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * The game's restart (P-020, P-099): the launcher's process starts the new game once the old game's process has ended,
 * in the same task (no CLEAR_TASK: the launcher stays under the game).
 */
class RestartTest {
    @Test
    fun theRestartWaitsForTheOldProcessToEnd() {
        var asked = 0
        var clock = 0L
        val ended = ProcessEnd.waitFor(4321, { asked++ < 3 }, { clock }, { clock += it })
        assertTrue(ended)
        assertEquals("alive three times, then gone", 4, asked)
        assertEquals(3 * ProcessEnd.POLL_MS, clock)
    }

    @Test
    fun aProcessThatNeverEndsIsWaitedForUpToTheLimit() {
        var clock = 0L
        val ended = ProcessEnd.waitFor(4321, { true }, { clock }, { clock += it })
        assertFalse(ended)
        assertTrue(clock >= ProcessEnd.TIMEOUT_MS && clock < ProcessEnd.TIMEOUT_MS + 2 * ProcessEnd.POLL_MS)
    }

    @Test
    fun theRestartIsTheLaunchersAndKeepsTheTask() {
        val manifest = File("src/main/AndroidManifest.xml").readText()
        val restart = Regex("""<activity\b[^>]*android:name="\.RestartActivity"[^>]*>""").find(manifest)?.value
        assertTrue("RestartActivity is in the manifest", restart != null)
        assertTrue("RestartActivity is the app's own", restart!!.contains("""android:exported="false""""))
        assertFalse("RestartActivity runs in the launcher's process", restart.contains("android:process"))
        val game = File("src/main/java/dev/nebula/galaxy/GameActivity.java").readText()
        assertTrue("the game asks the launcher's process", game.contains(".putExtra(RestartActivity.EXTRA_PID, Process.myPid())"))
        assertFalse("no new task", game.contains("FLAG_ACTIVITY_CLEAR_TASK") || game.contains("FLAG_ACTIVITY_NEW_TASK"))
    }
}
