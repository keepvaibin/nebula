// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.hardware.SensorManager
import android.view.InputDevice
import android.view.Surface
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test

/** When the device's sensors are read, and their axes on a screen turned each way. */
class DeviceMotionTest {
    @Test
    fun whoTheSensorsAreReadFor() {
        // Every state: out of sight or the settings open, nothing; the touch controls before a controller.
        for (inSight in listOf(false, true)) {
            for (touch in listOf(false, true)) {
                for (wanted in 0..7) {
                    val read = when {
                        !inSight || wanted >= DeviceMotion.WANTS_NOTHING -> DeviceMotion.OFF
                        touch && wanted and DeviceMotion.WANTS_AIM != 0 -> DeviceMotion.TOUCH_AIM
                        touch -> DeviceMotion.TOUCH
                        wanted and DeviceMotion.WANTS_CONTROLLER != 0 -> DeviceMotion.CONTROLLER
                        else -> DeviceMotion.OFF
                    }
                    assertEquals("$inSight $touch $wanted", read, DeviceMotion.listen(inSight, touch, wanted))
                }
            }
        }
    }

    /** The calls on the sensor service as the activity moves through (in sight, touch controls wanted, libmain.so's word). */
    private fun calls(steps: List<Triple<Boolean, Boolean, Int>>): List<String> {
        val calls = mutableListOf<String>()
        var read = DeviceMotion.OFF
        val sensors = object : DeviceMotion.Sensors {
            override fun stop() {
                calls += "stop"
            }

            override fun start(period: Int) {
                calls += "start $period"
            }
        }
        for ((inSight, touch, wanted) in steps) {
            val next = DeviceMotion.listen(inSight, touch, wanted)
            DeviceMotion.change(read, next, sensors)
            read = next
        }
        return calls
    }

    @Test
    fun withTheSettingOffTheCallsAreThoseOfBefore() {
        // 2.0.0: registered at SENSOR_DELAY_GAME while in sight with the touch controls wanted, else not, a call a change.
        // Every walk of five states, libmain.so never wanting the sensors.
        for (walk in 0 until (1 shl 10)) {
            val steps = (0 until 5).map { Triple(walk shr (2 * it) and 1 == 1, walk shr (2 * it + 1) and 1 == 1, 0) }
            val before = mutableListOf<String>()
            var listened = false
            for ((inSight, touch, _) in steps) {
                if ((inSight && touch) != listened) {
                    listened = inSight && touch
                    before += if (listened) "start ${SensorManager.SENSOR_DELAY_GAME}" else "stop"
                }
            }
            assertEquals("$steps", before, calls(steps))
        }
    }

    @Test
    fun aControllerOrTheAimWantsThemFasterAndLetsThemGo() {
        val play = listOf(Triple(true, false, 1), Triple(true, false, 1), Triple(true, false, 0))
        assertEquals(listOf("start 5000", "stop"), calls(play))
        val game = SensorManager.SENSOR_DELAY_GAME
        val touched = listOf(Triple(true, true, 0), Triple(true, false, 1), Triple(true, true, 1), Triple(false, true, 1))
        assertEquals(listOf("start $game", "stop", "start 5000", "stop", "start $game", "stop"), calls(touched))
        // The gyro pointer on: faster; the settings open: nothing; closed again: back.
        val aimed = listOf(Triple(true, true, 0), Triple(true, true, 2), Triple(true, true, 4), Triple(true, true, 2), Triple(true, true, 0))
        assertEquals(listOf("start $game", "stop", "start 5000", "stop", "start 5000", "stop", "start $game"), calls(aimed))
    }

    @Test
    fun whichControllersArePartOfTheDevice() {
        val pad = InputDevice.SOURCE_GAMEPAD or InputDevice.SOURCE_JOYSTICK
        // Android version, virtual, external, sources -> built in; in doubt no.
        val table = listOf(
            listOf(36, 0, 0, pad) to true,
            listOf(29, 0, 0, InputDevice.SOURCE_GAMEPAD) to true,
            listOf(36, 0, 1, pad) to false,   // a USB or Bluetooth controller
            listOf(36, 1, 0, pad) to false,   // a virtual device never counts
            listOf(28, 0, 0, pad) to false,   // Android 9 and before cannot say
            listOf(36, 0, 0, InputDevice.SOURCE_JOYSTICK) to false,
            listOf(36, 0, 0, InputDevice.SOURCE_KEYBOARD) to false,
        )
        for ((given, builtIn) in table) {
            assertEquals("$given", builtIn, DeviceMotion.builtIn(given[0], given[1] == 1, given[2] == 1, given[3]))
        }
    }

    @Test
    fun anIdAnOuterControllerSharesIsNotBuiltIn() {
        assertArrayEquals(intArrayOf(7), DeviceMotion.builtInIds(intArrayOf(7, 9), booleanArrayOf(true, false)))
        assertArrayEquals(intArrayOf(), DeviceMotion.builtInIds(intArrayOf(7, 7), booleanArrayOf(true, false)))
        assertArrayEquals(intArrayOf(), DeviceMotion.builtInIds(intArrayOf(), booleanArrayOf()))
    }

    private fun axes(rotation: Int) = FloatArray(3).also { DeviceMotion.screenAxes(rotation, 1.0f, 2.0f, 3.0f, it) }

    @Test
    fun theFourTurnsOfTheScreen() {
        assertArrayEquals(floatArrayOf(1.0f, 2.0f, 3.0f), axes(Surface.ROTATION_0), 0.0f)
        assertArrayEquals(floatArrayOf(-2.0f, 1.0f, 3.0f), axes(Surface.ROTATION_90), 0.0f)
        assertArrayEquals(floatArrayOf(-1.0f, -2.0f, 3.0f), axes(Surface.ROTATION_180), 0.0f)
        assertArrayEquals(floatArrayOf(2.0f, -1.0f, 3.0f), axes(Surface.ROTATION_270), 0.0f)
    }
}
