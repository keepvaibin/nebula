// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy;

/**
 * What the game is doing, told to the system (GameManager.setGameState, API 33): its menus and title screen are content
 * the player may leave at any moment, its play can be paused at any moment (one player, the game stops while out of
 * sight), and out of sight it is doing nothing. The system schedules and tunes the game by it (Game Dashboard, power).
 * Free of Android's classes, under GameStatesTest; the modes are android.app.GameState's.
 */
final class GameStates {
    private GameStates() {}

    /** android.app.GameState.MODE_NONE: nothing going on (out of sight, the game waits). */
    static final int MODE_NONE = 1;
    /** android.app.GameState.MODE_GAMEPLAY_INTERRUPTIBLE: play that a pause stops at no cost. */
    static final int MODE_GAMEPLAY_INTERRUPTIBLE = 2;
    /** android.app.GameState.MODE_CONTENT: menus, the title screen. */
    static final int MODE_CONTENT = 4;
    /** The API level GameState came with. */
    static final int FIRST_SDK = 33;

    static int mode(boolean inSight, boolean titleScreen, boolean menu) {
        if (!inSight) {
            return MODE_NONE;
        }
        return titleScreen || menu ? MODE_CONTENT : MODE_GAMEPLAY_INTERRUPTIBLE;
    }

    /** Whether the system takes a game state at this API level. */
    static boolean offered(int sdk) {
        return sdk >= FIRST_SDK;
    }
}
