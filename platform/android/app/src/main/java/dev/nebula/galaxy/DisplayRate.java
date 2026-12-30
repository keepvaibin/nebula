// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy;

import android.view.Display;

/**
 * The display modes the game asks for, at the current resolution. Display.getRefreshRate() is no guide: it reports the
 * rate apps are held to (often 60) rather than what the panel can show.
 */
public final class DisplayRate {
    private DisplayRate() {}

    /**
     * The fastest mode. Any rate: interpolated pictures are timed by their moments on the display's vsyncs.
     */
    public static Display.Mode fastestMode(Display display) {
        final Display.Mode current = display.getMode();
        Display.Mode best = current;
        for (final Display.Mode mode : display.getSupportedModes()) {
            if (mode.getPhysicalWidth() == current.getPhysicalWidth() &&
                mode.getPhysicalHeight() == current.getPhysicalHeight() && mode.getRefreshRate() > best.getRefreshRate()) {
                best = mode;
            }
        }
        return best;
    }

    /** The slowest mode that shows the game's step on a whole number of refreshes (FrameRates.even), or null. */
    public static Display.Mode evenMode(Display display, float stepRate) {
        final Display.Mode current = display.getMode();
        Display.Mode best = null;
        for (final Display.Mode mode : display.getSupportedModes()) {
            if (mode.getPhysicalWidth() == current.getPhysicalWidth() &&
                mode.getPhysicalHeight() == current.getPhysicalHeight() && FrameRates.even(mode.getRefreshRate(), stepRate) &&
                (best == null || mode.getRefreshRate() < best.getRefreshRate())) {
                best = mode;
            }
        }
        return best;
    }

    /** The mode for a frame-rate setting (FrameRates.modeRate), or null to leave the mode to the system. */
    public static Display.Mode modeFor(Display display, float frameRate, float stepRate) {
        final Display.Mode current = display.getMode();
        final Display.Mode[] modes = display.getSupportedModes();
        final float[] rates = new float[modes.length];
        for (int i = 0; i < modes.length; i++) {
            final boolean sameSize = modes[i].getPhysicalWidth() == current.getPhysicalWidth() &&
                modes[i].getPhysicalHeight() == current.getPhysicalHeight();
            rates[i] = sameSize ? modes[i].getRefreshRate() : 0.0f;
        }
        final float rate = FrameRates.modeRate(rates, frameRate, stepRate);
        for (int i = 0; i < modes.length; i++) {
            if (rate > 0.0f && rates[i] == rate) {
                return modes[i];
            }
        }
        return null;
    }
}
