// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.view.MotionEvent
import dev.nebula.galaxy.DisplayLogic.Motion
import dev.nebula.galaxy.DisplayLogic.Offered
import dev.nebula.galaxy.DisplayLogic.Pointer
import dev.nebula.galaxy.DisplayLogic.Report
import dev.nebula.galaxy.DisplayLogic.Screen
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Test

class DisplayLogicTest {
    private fun screen(id: Int, name: String, presentation: Boolean = true, off: Boolean = false, width: Int = 1920,
                       height: Int = 1080, rotation: Int = 0) =
        Screen(id, name, width, height, 60.0f, 320, rotation, presentation = presentation, off = off)

    private val phone = screen(0, "Built-in Screen", presentation = false)
    private val tv = screen(2, "HDMI Screen")

    @Test
    fun theGamesScreenComesFirstAndOnlyPresentationScreensFollow() {
        val private = screen(3, "Private", presentation = false)
        val offered = DisplayLogic.offered(listOf(tv, private, phone), 0)
        assertEquals(listOf(0, 2), offered.map { it.screen.androidId })
        assertEquals(listOf(true, false), offered.map { it.game })
        // The game on the external screen: that is its own, and the phone's is not offered for presentation.
        assertEquals(listOf(2), DisplayLogic.offered(listOf(tv, phone), 2).map { it.screen.androidId })
    }

    @Test
    fun aScreenKeepsItsNumberWhenItComesBackUnderANewId() {
        val first = DisplayLogic.offered(listOf(phone, tv), 0)[1].key
        val again = DisplayLogic.offered(listOf(phone, tv.copy(androidId = 7)), 0)[1].key
        assertEquals(first, again)
        val two = DisplayLogic.offered(listOf(phone, tv, tv.copy(androidId = 5)), 0)
        assertNotEquals(two[1].key, two[2].key)
        assertNotEquals(0L, first)
    }

    @Test
    fun orientationFollowsShapeAndRotation() {
        fun of(s: Screen) = Offered(1L, s, false).orientation
        assertEquals(0, of(screen(1, "a")))
        assertEquals(1, of(screen(1, "a", width = 1080, height = 1920, rotation = 1)))
        assertEquals(2, of(screen(1, "a", rotation = 2)))
        assertEquals(3, of(screen(1, "a", width = 1080, height = 1920, rotation = 3)))
    }

    private class Fake : DisplayLogic.Port {
        val log = ArrayList<String>()
        var refuse = false
        override fun show(output: Int, serial: Long, screen: Offered): Boolean {
            log.add("show $output on ${screen.screen.androidId}")
            return !refuse
        }
        override fun dismiss(output: Int) {
            log.add("dismiss $output")
        }
        override fun failed(output: Int, serial: Long) {
            log.add("failed $output $serial")
        }
        fun take(): List<String> = log.toList().also { log.clear() }
    }

    private fun offered(vararg screens: Screen) = DisplayLogic.offered(screens.toList(), 0)

    @Test
    fun anOutputShowsWhileTheActivityIsStartedAndItsScreenIsThereAndOn() {
        val port = Fake()
        val outputs = DisplayLogic.Outputs(port)
        val screens = offered(phone, tv)
        val key = screens[1].key
        outputs.screens(screens)
        outputs.open(0, 10L, key)
        assertEquals(emptyList<String>(), port.take())  // not started yet
        outputs.started(true)
        assertEquals(listOf("show 0 on 2"), port.take())
        outputs.screens(screens)
        assertEquals(emptyList<String>(), port.take())  // nothing changed
        // Stopped and started: taken down and put up again (sleep and wake come this way, and a fold).
        outputs.started(false)
        assertEquals(listOf("dismiss 0"), port.take())
        outputs.started(true)
        assertEquals(listOf("show 0 on 2"), port.take())
        // A closed lid turns the screen off; opening it brings the picture back.
        outputs.screens(offered(phone, tv.copy(off = true)))
        assertEquals(listOf("dismiss 0"), port.take())
        outputs.screens(screens)
        assertEquals(listOf("show 0 on 2"), port.take())
        // Unplugged, then plugged in again under a new id.
        outputs.screens(offered(phone))
        assertEquals(listOf("dismiss 0"), port.take())
        outputs.screens(offered(phone, tv.copy(androidId = 9)))
        assertEquals(listOf("show 0 on 9"), port.take())
        // The system took it down (a rotation): it is put up again.
        outputs.gone(0)
        assertEquals(listOf("show 0 on 9"), port.take())
        outputs.close(0, 99L)  // another output's number
        assertEquals(emptyList<String>(), port.take())
        outputs.close(0, 10L)
        assertEquals(listOf("dismiss 0"), port.take())
        outputs.screens(screens)
        assertEquals(emptyList<String>(), port.take())
    }

    @Test
    fun theGamesOwnScreenIsNeverCovered() {
        val port = Fake()
        val outputs = DisplayLogic.Outputs(port)
        outputs.screens(offered(phone, tv))
        outputs.started(true)
        outputs.open(1, 3L, offered(phone, tv)[1].key)
        assertEquals(listOf("show 1 on 2"), port.take())
        outputs.screens(DisplayLogic.offered(listOf(phone, tv), 2))  // the game moved there
        assertEquals(listOf("dismiss 1"), port.take())
    }

    @Test
    fun anOutputThatNeverShowedFailsAndOneThatDidWaits() {
        val port = Fake()
        val outputs = DisplayLogic.Outputs(port)
        val screens = offered(phone, tv)
        outputs.screens(screens)
        outputs.started(true)
        port.refuse = true
        outputs.open(0, 4L, screens[1].key)
        assertEquals(listOf("show 0 on 2", "failed 0 4"), port.take())
        port.refuse = false
        outputs.open(0, 5L, screens[1].key)
        port.take()
        outputs.started(false)
        port.take()
        port.refuse = true
        outputs.started(true)
        assertEquals(listOf("show 0 on 2"), port.take())  // no failure: the screen may be going
        port.refuse = false
        outputs.screens(screens)
        assertEquals(listOf("show 0 on 2"), port.take())
    }

    private fun finger(id: Int, x: Float, y: Float, tool: Int = MotionEvent.TOOL_TYPE_FINGER, pressure: Float = 1.0f) =
        Pointer(id, tool, x, y, pressure)

    private fun DisplayLogic.Router.send(action: Int, index: Int, vararg pointers: Pointer, buttons: Int = 0): List<Report> =
        route(Motion(action, index, pointers.toList(), buttons), 100, 200)

    @Test
    fun fingersKeepTheirNumbersFromDownToUp() {
        val router = DisplayLogic.Router()
        val a = finger(7, 50.0f, 100.0f)
        val b = finger(3, 0.0f, 0.0f)
        val first = router.send(MotionEvent.ACTION_DOWN, 0, a)
        assertEquals(listOf(Report(DisplayLogic.TOUCH_DOWN, finger = 0, x = 0.5f, y = 0.5f)), first)
        assertEquals(1, router.send(MotionEvent.ACTION_POINTER_DOWN, 1, a, b)[0].finger)
        assertEquals(listOf(0), router.send(MotionEvent.ACTION_POINTER_UP, 0, a, b).map { it.finger })
        assertEquals(listOf(1), router.send(MotionEvent.ACTION_MOVE, 0, b).map { it.finger })
        // The lowest free number again, for another of Android's ids.
        assertEquals(0, router.send(MotionEvent.ACTION_POINTER_DOWN, 1, b, finger(12, 1.0f, 1.0f))[0].finger)
        val cancelled = router.send(MotionEvent.ACTION_CANCEL, 0, b, finger(12, 1.0f, 1.0f))
        assertEquals(listOf(DisplayLogic.TOUCH_UP, DisplayLogic.TOUCH_UP), cancelled.map { it.kind })
        assertEquals(listOf(DisplayLogic.CANCELLED, DisplayLogic.CANCELLED), cancelled.map { it.flags })
        assertEquals(emptyList<Report>(), router.send(MotionEvent.ACTION_MOVE, 0, b))
    }

    @Test
    fun anEleventhFingerIsNobodys() {
        val router = DisplayLogic.Router()
        val all = (0 until 11).map { finger(it, 1.0f, 1.0f) }
        val downs = all.indices.flatMap {
            router.send(if (it == 0) MotionEvent.ACTION_DOWN else MotionEvent.ACTION_POINTER_DOWN, it,
                *all.subList(0, it + 1).toTypedArray())
        }
        assertEquals((0 until 10).toList(), downs.map { it.finger })
        assertEquals(10, router.send(MotionEvent.ACTION_MOVE, 0, *all.toTypedArray()).size)
    }

    @Test
    fun aMousesButtonsAreToldOneAtATime() {
        val router = DisplayLogic.Router()
        val at = finger(0, 25.0f, 50.0f, MotionEvent.TOOL_TYPE_MOUSE)
        val down = router.send(MotionEvent.ACTION_DOWN, 0, at, buttons = 1 or 2)
        assertEquals(listOf(DisplayLogic.MOUSE_MOVE, DisplayLogic.MOUSE_DOWN, DisplayLogic.MOUSE_DOWN), down.map { it.kind })
        assertEquals(listOf(1, 2), down.drop(1).map { it.value })
        assertEquals(listOf(1, 3), down.drop(1).map { it.buttons })
        val up = router.send(MotionEvent.ACTION_UP, 0, at)
        assertEquals(listOf(DisplayLogic.MOUSE_MOVE, DisplayLogic.MOUSE_UP, DisplayLogic.MOUSE_UP), up.map { it.kind })
        assertEquals(0, up.last().buttons)
        val wheel = router.route(Motion(MotionEvent.ACTION_SCROLL, 0, listOf(at), scrollY = -1.0f), 100, 200)
        assertEquals(-1.0f, wheel.single().wheelY)
        assertEquals(0, router.send(MotionEvent.ACTION_HOVER_EXIT, 0, at).single().flags)
    }

    @Test
    fun aPressThatNamesNoButtonIsThePrimaryOnes() {
        val router = DisplayLogic.Router()
        val at = finger(0, 25.0f, 50.0f, MotionEvent.TOOL_TYPE_MOUSE)
        val down = router.send(MotionEvent.ACTION_DOWN, 0, at)
        assertEquals(listOf(DisplayLogic.MOUSE_MOVE, DisplayLogic.MOUSE_DOWN), down.map { it.kind })
        assertEquals(1, down.last().value)
        assertEquals(listOf(DisplayLogic.MOUSE_MOVE), router.send(MotionEvent.ACTION_MOVE, 0, at).map { it.kind })
        val up = router.send(MotionEvent.ACTION_UP, 0, at)
        assertEquals(listOf(DisplayLogic.MOUSE_MOVE, DisplayLogic.MOUSE_UP), up.map { it.kind })
        assertEquals(0, up.last().buttons)
        assertEquals(listOf(DisplayLogic.MOUSE_MOVE), router.send(MotionEvent.ACTION_HOVER_MOVE, 0, at).map { it.kind })
    }

    @Test
    fun aStylusIsAPenWithPressureEraserAndButtons() {
        val router = DisplayLogic.Router()
        val tip = finger(0, 10.0f, 20.0f, MotionEvent.TOOL_TYPE_STYLUS, 0.25f)
        val hover = router.send(MotionEvent.ACTION_HOVER_MOVE, 0, tip).single()
        assertEquals(DisplayLogic.PEN_HOVER, hover.kind)
        assertEquals(DisplayLogic.INSIDE, hover.flags)
        val down = router.send(MotionEvent.ACTION_DOWN, 0, tip, buttons = MotionEvent.BUTTON_STYLUS_PRIMARY).single()
        assertEquals(Report(DisplayLogic.PEN_DOWN, x = 0.1f, y = 0.1f, pressure = 0.25f, buttons = 2,
            flags = DisplayLogic.INSIDE or DisplayLogic.DOWN), down)
        assertEquals(DisplayLogic.PEN_UP, router.send(MotionEvent.ACTION_UP, 0, tip).single().kind)
        val eraser = finger(0, 10.0f, 20.0f, MotionEvent.TOOL_TYPE_ERASER)
        assertEquals(DisplayLogic.ERASER, router.send(MotionEvent.ACTION_DOWN, 0, eraser).single().flags and DisplayLogic.ERASER)
    }
}
