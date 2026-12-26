// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy;

import android.hardware.SensorManager;
import android.view.InputDevice;
import android.view.Surface;

/** When the device's own sensors are read (GameActivity), for whom, and which way round. */
final class DeviceMotion {
    static final int OFF = 0;
    /** The touch controls' remote: tilt and shake while the screen is the way the game is played. */
    static final int TOUCH = 1;
    /** A controller's motion: "Use device motion with controller", its controller having no gyroscope. */
    static final int CONTROLLER = 2;
    /** The touch controls' remote with the phone's gyroscope aiming too (runtime_settings phone_gyro_pointer). */
    static final int TOUCH_AIM = 3;

    // libmain.so's word (nativeDeviceMotionWanted), as bits.
    static final int WANTS_CONTROLLER = 1;
    static final int WANTS_AIM = 2;
    /** The settings are open: nothing moves by the sensors there. */
    static final int WANTS_NOTHING = 4;

    /** Aiming by hand: 200 a second, the fastest Android gives without asking for a permission. */
    static final int AIM_PERIOD_US = 5000;

    static int listen(boolean inSight, boolean touchControlsWanted, int wanted) {
        if (!inSight || (wanted & WANTS_NOTHING) != 0) {
            return OFF;
        }
        if (touchControlsWanted) {
            return (wanted & WANTS_AIM) != 0 ? TOUCH_AIM : TOUCH;
        }
        return (wanted & WANTS_CONTROLLER) != 0 ? CONTROLLER : OFF;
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
            sensors.start(to == TOUCH ? SensorManager.SENSOR_DELAY_GAME : AIM_PERIOD_US);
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

    /**
     * Whether a controller is part of the device, for "Use device motion with controller" on Auto: Android says it is not
     * external (so no USB or Bluetooth device), it is a gamepad and it is not a virtual device. Android says this from
     * version 10; before, and in doubt, no: the player turns the setting on.
     */
    static boolean builtIn(int sdk, boolean virtual, boolean external, int sources) {
        return sdk >= 29 && !virtual && !external && (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD;
    }

    /**
     * The built-in controllers among those connected, by id (vendor &lt;&lt; 16 | product, what libmain.so can tell them
     * apart by). An id that a controller which is not built in shares is left out: in doubt, no.
     */
    static int[] builtInIds(int[] ids, boolean[] builtIn) {
        return java.util.stream.IntStream.range(0, ids.length)
                .filter(i -> builtIn[i])
                .map(i -> ids[i])
                .filter(id -> java.util.stream.IntStream.range(0, ids.length).noneMatch(j -> !builtIn[j] && ids[j] == id))
                .toArray();
    }

    private DeviceMotion() {
    }
}
