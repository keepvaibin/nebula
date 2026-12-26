// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy;

import android.hardware.SensorManager;
import android.view.Surface;

/** When the device's own sensors are read (GameActivity), for whom, and which way round. */
final class DeviceMotion {
    static final int OFF = 0;
    /** The touch controls' remote: tilt and shake while the screen is the way the game is played. */
    static final int TOUCH = 1;
    /** A controller's motion: "Use device motion with controller", its controller having no gyroscope. */
    static final int CONTROLLER = 2;

    /** Aiming by hand: 200 a second, the fastest Android gives without asking for a permission. */
    static final int AIM_PERIOD_US = 5000;

    static int listen(boolean inSight, boolean touchControlsWanted, boolean controllerWants) {
        if (!inSight) {
            return OFF;
        }
        return touchControlsWanted ? TOUCH : controllerWants ? CONTROLLER : OFF;
    }

    /** The sensor service, as a change of who is read for uses it. */
    interface Sensors {
        /** Nothing is read any more. */
        void stop();

        /** The accelerometer and the gyroscope, a sample each period. */
        void start(int period);
    }

    /** From reading for `from` to reading for `to`: with "Use device motion" off, the calls of 2.0.0. */
    static void change(int from, int to, Sensors sensors) {
        if (from == to) {
            return;
        }
        if (from != OFF) {
            sensors.stop();
        }
        if (to != OFF) {
            sensors.start(to == CONTROLLER ? AIM_PERIOD_US : SensorManager.SENSOR_DELAY_GAME);
        }
    }

    /**
     * A sensor's sample from the device's axes (its natural orientation's) to the screen's as it is turned (rotation as
     * Display.getRotation): x right, y up; z, out of the glass, is the same. In out[0..2].
     */
    static void screenAxes(int rotation, float x, float y, float z, float[] out) {
        out[0] = rotation == Surface.ROTATION_90 ? -y : rotation == Surface.ROTATION_180 ? -x : rotation == Surface.ROTATION_270 ? y : x;
        out[1] = rotation == Surface.ROTATION_90 ? x : rotation == Surface.ROTATION_180 ? -y : rotation == Surface.ROTATION_270 ? -x : y;
        out[2] = z;
    }

    private DeviceMotion() {
    }
}
