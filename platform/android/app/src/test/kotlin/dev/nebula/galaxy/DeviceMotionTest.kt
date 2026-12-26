// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.hardware.SensorManager
import android.view.Surface
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test

/** When the device's sensors are read, and their axes on a screen turned each way. */
class DeviceMotionTest {
    @Test
    fun whoTheSensorsAreReadFor() {
        // in sight, touch controls wanted, a controller wants them -> what is read
        val table = listOf(
            listOf(false, false, false) to DeviceMotion.OFF,
            listOf(false, true, true) to DeviceMotion.OFF,
            listOf(false, false, true) to DeviceMotion.OFF,
            listOf(true, true, false) to DeviceMotion.TOUCH,
            listOf(true, true, true) to DeviceMotion.TOUCH,
            listOf(true, false, false) to DeviceMotion.OFF,  // the setting off: as before it
            listOf(true, false, true) to DeviceMotion.CONTROLLER,
        )
        for ((given, read) in table) {
            assertEquals("$given", read, DeviceMotion.listen(given[0], given[1], given[2]))
        }
    }

    /** The calls on the sensor service as the activity moves through (in sight, touch controls wanted, controller wants). */
    private fun calls(steps: List<Triple<Boolean, Boolean, Boolean>>): List<String> {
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
        for ((inSight, touch, controller) in steps) {
            val next = DeviceMotion.listen(inSight, touch, controller)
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
            val steps = (0 until 5).map { Triple(walk shr (2 * it) and 1 == 1, walk shr (2 * it + 1) and 1 == 1, false) }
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
    fun aControllerWantsThemFasterAndLetsThemGo() {
        val play = listOf(Triple(true, false, true), Triple(true, false, true), Triple(true, false, false))
        assertEquals(listOf("start 5000", "stop"), calls(play))
        val touched = listOf(Triple(true, true, false), Triple(true, false, true), Triple(true, true, true), Triple(false, true, true))
        val game = SensorManager.SENSOR_DELAY_GAME
        assertEquals(listOf("start $game", "stop", "start 5000", "stop", "start $game", "stop"), calls(touched))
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
