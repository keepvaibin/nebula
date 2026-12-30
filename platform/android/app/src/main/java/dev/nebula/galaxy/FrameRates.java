// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy;

import java.io.BufferedReader;
import java.io.IOException;

/**
 * The frame-rate setting as the activity reads it before the game does, by the game's step rate (the library's
 * nativeStepRate: one number, galaxy/game_step.h). Free of Android's classes, under FrameRatesTest.
 */
final class FrameRates {
    private FrameRates() {}

    /** galaxy/game_step.h kOwnFrameRateAllowance: a setting up to the step rate and this is the game's own frames. */
    static final float OWN_RATE_ALLOWANCE = 1.0f;

    /**
     * config.ini's max_fps (0: the display's own; "unlimited": infinite). With no max_fps line, or one that does not
     * read, the step rate (the game's own default).
     */
    static float saved(BufferedReader config, float stepRate) {
        float maxFps = stepRate;
        try {
            for (String line; (line = config.readLine()) != null; ) {
                if (line.startsWith("max_fps=")) {
                    final String value = line.substring("max_fps=".length()).trim();
                    maxFps = value.equals("unlimited") ? Float.POSITIVE_INFINITY : Float.parseFloat(value);
                }
            }
        } catch (IOException | NumberFormatException e) {
            return stepRate;
        }
        return maxFps;
    }

    /** A display rate that shows each step on a whole number of refreshes, to 0.2% (galaxy/step_lock.h kStepLockNear). */
    static boolean even(float displayRate, float stepRate) {
        final int refreshes = Math.round(displayRate / stepRate);
        return refreshes >= 1 && Math.abs(refreshes * stepRate / displayRate - 1.0f) <= 0.002f;
    }

    /**
     * The refresh rate whose display mode a frame-rate setting asks for, of the panel's rates at its resolution; 0: none,
     * the system chooses. The game's own frames take the slowest rate that shows each step evenly (60 on a 60/120 Hz
     * panel) and hold the panel there: left to the system, a variable-rate panel went from 60 to 120 and back every
     * second. A panel with no even rate is left alone. Other rates take the slowest rate that shows them, and 0 (the
     * display's own) or a rate above every one the fastest.
     */
    static float modeRate(float[] rates, float maxFps, float stepRate) {
        final boolean own = own(maxFps, stepRate);
        float fastest = 0.0f;
        float best = 0.0f;
        for (final float rate : rates) {
            fastest = Math.max(fastest, rate);
            final boolean shows = own ? even(rate, stepRate) : maxFps > 0.0f && rate + 0.5f >= maxFps;
            if (shows && (best == 0.0f || rate < best)) {
                best = rate;
            }
        }
        return best != 0.0f || own ? best : fastest;
    }

    /** The game's own frames: each step shown as it is. */
    static boolean own(float maxFps, float stepRate) {
        return maxFps > 0.0f && maxFps <= stepRate + OWN_RATE_ALLOWANCE;
    }
}
