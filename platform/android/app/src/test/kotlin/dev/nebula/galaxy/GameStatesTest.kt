// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** The game state told to the system (GameManager.setGameState): menus are content, play is interruptible, out of sight none. */
class GameStatesTest {
    @Test
    fun playIsInterruptibleGameplay() {
        assertEquals(GameStates.MODE_GAMEPLAY_INTERRUPTIBLE, GameStates.mode(true, false, false))
    }

    @Test
    fun menusAndTheTitleAreContent() {
        assertEquals(GameStates.MODE_CONTENT, GameStates.mode(true, true, false))
        assertEquals(GameStates.MODE_CONTENT, GameStates.mode(true, false, true))
    }

    @Test
    fun outOfSightIsNothing() {
        assertEquals(GameStates.MODE_NONE, GameStates.mode(false, false, false))
        assertEquals(GameStates.MODE_NONE, GameStates.mode(false, true, true))
    }

    @Test
    fun theModesAreAndroidsOwn() {
        // android.app.GameState: MODE_NONE 1, MODE_GAMEPLAY_INTERRUPTIBLE 2, MODE_CONTENT 4.
        assertEquals(1, GameStates.MODE_NONE)
        assertEquals(2, GameStates.MODE_GAMEPLAY_INTERRUPTIBLE)
        assertEquals(4, GameStates.MODE_CONTENT)
    }

    @Test
    fun offeredFromAndroid13() {
        assertFalse(GameStates.offered(32))
        assertTrue(GameStates.offered(33))
        assertTrue(GameStates.offered(36))
    }
}
