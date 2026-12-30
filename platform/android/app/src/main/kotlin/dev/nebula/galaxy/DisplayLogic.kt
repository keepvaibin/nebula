// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.view.MotionEvent

/**
 * svc.display on Android, the part that needs no device (Displays.kt does the rest): which screens there are and their
 * lasting numbers, which output shows on which screen as screens and the activity come and go, and what a touch, mouse
 * or stylus event on an output's picture tells the game.
 */
object DisplayLogic {
    /** One screen as the system reports it now. */
    data class Screen(
        val androidId: Int,
        val name: String,
        val width: Int,
        val height: Int,
        val hz: Float,
        val densityDpi: Int,
        /** Surface.ROTATION_*: 0 to 3. */
        val rotation: Int,
        /** Pixels a cutout takes: left, top, right, bottom. */
        val safe: List<Int> = listOf(0, 0, 0, 0),
        val touch: Boolean = false,
        /** In DisplayManager.DISPLAY_CATEGORY_PRESENTATION. */
        val presentation: Boolean = false,
        /** Display.STATE_OFF: a closed lid, a screen put to sleep. */
        val off: Boolean = false,
    )

    /** A screen as the game sees it: [key] stays the same when the screen goes and comes back. */
    data class Offered(val key: Long, val screen: Screen, val game: Boolean) {
        /** LUMA_DISPLAY_LANDSCAPE 0, PORTRAIT 1, LANDSCAPE_FLIPPED 2, PORTRAIT_FLIPPED 3. */
        val orientation: Int
            get() = (if (screen.width >= screen.height) 0 else 1) + (if (screen.rotation >= 2) 2 else 0)
    }

    /** The lasting number of a screen: its name, and its place among screens of the same name. Never 0. */
    fun key(name: String, sameBefore: Int): Long {
        var key = -3750763034362895579L
        for (byte in name.toByteArray(Charsets.UTF_8)) {
            key = (key xor (byte.toLong() and 0xFF)) * 1099511628211L
        }
        key = (key xor sameBefore.toLong()) * 1099511628211L
        return if (key != 0L) key else 1L
    }

    /**
     * The screens offered to mods: the game's own first, then every other the system offers for presentation. [all] in
     * any order; [gameId] is the display the game's activity is on.
     */
    fun offered(all: List<Screen>, gameId: Int): List<Offered> {
        val seen = HashMap<String, Int>()
        val keyed = all.sortedBy { it.androidId }.map { screen ->
            val before = seen.getOrDefault(screen.name, 0)
            seen[screen.name] = before + 1
            Offered(key(screen.name, before), screen, screen.androidId == gameId)
        }
        return keyed.filter { it.game } + keyed.filter { !it.game && it.screen.presentation }
    }

    /** What shows and hides an output's presentation. */
    interface Port {
        /** False: it could not be shown. */
        fun show(output: Int, serial: Long, screen: Offered): Boolean
        fun dismiss(output: Int)
        /** The output could not be made at all. */
        fun failed(output: Int, serial: Long)
    }

    /**
     * The open outputs. An output shows while the activity is started and its screen is there, on, and not the game's;
     * it stays open otherwise, and shows again when all of that is true again.
     */
    class Outputs(private val port: Port) {
        private class Entry(val serial: Long, val key: Long) {
            /** The Android display it shows on; null: none. */
            var on: Int? = null
            var everShown = false
        }

        private val entries = HashMap<Int, Entry>()
        private var screens: List<Offered> = emptyList()
        private var started = false

        fun open(output: Int, serial: Long, key: Long) {
            close(output)
            entries[output] = Entry(serial, key)
            sync()
        }

        fun close(output: Int, serial: Long) {
            if (entries[output]?.serial == serial) {
                close(output)
            }
        }

        private fun close(output: Int) {
            val entry = entries.remove(output) ?: return
            if (entry.on != null) {
                port.dismiss(output)
            }
        }

        fun closeAll() = entries.keys.toList().forEach { close(it) }

        fun screens(now: List<Offered>) {
            screens = now
            sync()
        }

        fun started(now: Boolean) {
            started = now
            sync()
        }

        /** The system took a presentation down by itself (its display changed or went): it is shown again if it can be. */
        fun gone(output: Int) {
            val entry = entries[output] ?: return
            entry.on = null
            sync()
        }

        fun serial(output: Int): Long = entries[output]?.serial ?: 0L

        private fun sync() {
            for ((output, entry) in entries.entries.toList()) {
                val screen = screens.firstOrNull { it.key == entry.key && !it.game && !it.screen.off }
                if (!started || screen == null) {
                    if (entry.on != null) {
                        entry.on = null
                        port.dismiss(output)
                    }
                    continue
                }
                if (entry.on == screen.screen.androidId) {
                    continue
                }
                if (entry.on != null) {
                    entry.on = null
                    port.dismiss(output)
                }
                if (port.show(output, entry.serial, screen)) {
                    entry.on = screen.screen.androidId
                    entry.everShown = true
                } else if (!entry.everShown) {
                    entries.remove(output)
                    port.failed(output, entry.serial)
                }
            }
        }
    }

    /** One pointer of a MotionEvent. */
    data class Pointer(val id: Int, val tool: Int, val x: Float, val y: Float, val pressure: Float = 1.0f)

    /** What a MotionEvent says, taken out of it. */
    data class Motion(
        /** MotionEvent.getActionMasked. */
        val action: Int,
        val actionIndex: Int,
        val pointers: List<Pointer>,
        val buttons: Int = 0,
        val scrollX: Float = 0.0f,
        val scrollY: Float = 0.0f,
    )

    /** One NebulaOutputEvent (nebula_game_api.h); [x] and [y] are 0 to 1 across and down the picture. */
    data class Report(
        val kind: Int,
        val finger: Int = 0,
        val x: Float = 0.0f,
        val y: Float = 0.0f,
        val pressure: Float = 1.0f,
        val buttons: Int = 0,
        val flags: Int = 0,
        val value: Int = 0,
        val wheelX: Float = 0.0f,
        val wheelY: Float = 0.0f,
    )

    // LUMA_DISPLAY_EVENT_* and NEBULA_OUTPUT_EVENT_* (luma_display.h, nebula_game_api.h).
    const val TOUCH_DOWN = 16
    const val TOUCH_MOVE = 17
    const val TOUCH_UP = 18
    const val MOUSE_DOWN = 32
    const val MOUSE_UP = 33
    const val MOUSE_WHEEL = 34
    const val PEN_DOWN = 48
    const val PEN_MOVE = 49
    const val PEN_UP = 50
    const val MOUSE_MOVE = 256
    const val PEN_HOVER = 257
    const val INSIDE = 1
    const val DOWN = 2
    const val ERASER = 4
    const val CANCELLED = 8
    const val FINGERS_MOST = 10
    /** Primary, secondary, middle, back, forward: LUMA_DISPLAY_BUTTON_* have MotionEvent's values. */
    private const val MOUSE_BUTTONS = 31

    /**
     * The pointers of one output. Fingers are numbered 0 to 9 from down to up, the lowest free number first, whatever
     * ids Android gives them; a mouse's buttons are told one at a time, and a press that names none (a touch pad's tap)
     * is the primary button's; a stylus is a pen with its pressure and eraser.
     */
    class Router {
        private val fingers = HashMap<Int, Int>()
        private val pens = HashSet<Int>()
        private var mouseButtons = 0
        private var tap = false

        fun route(motion: Motion, width: Int, height: Int): List<Report> {
            val out = ArrayList<Report>()
            if (width <= 0 || height <= 0 || motion.pointers.isEmpty()) {
                return out
            }
            fun x(p: Pointer) = (p.x / width).coerceIn(0.0f, 1.0f)
            fun y(p: Pointer) = (p.y / height).coerceIn(0.0f, 1.0f)
            val acting = motion.pointers.getOrElse(motion.actionIndex) { motion.pointers[0] }
            when (acting.tool) {
                MotionEvent.TOOL_TYPE_MOUSE -> mouse(motion, x(acting), y(acting), out)
                else -> when (motion.action) {
                    MotionEvent.ACTION_MOVE -> motion.pointers.forEach { move(it, motion.buttons, x(it), y(it), out) }
                    MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> down(acting, motion.buttons, x(acting), y(acting), out)
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP ->
                        up(acting, motion.buttons, x(acting), y(acting), false, out)
                    MotionEvent.ACTION_CANCEL -> motion.pointers.forEach { up(it, 0, x(it), y(it), true, out) }
                    MotionEvent.ACTION_HOVER_ENTER, MotionEvent.ACTION_HOVER_MOVE, MotionEvent.ACTION_HOVER_EXIT ->
                        if (isPen(acting.tool)) {
                            val near = motion.action != MotionEvent.ACTION_HOVER_EXIT
                            out.add(Report(PEN_HOVER, x = x(acting), y = y(acting), pressure = 0.0f,
                                buttons = penButtons(motion.buttons),
                                flags = (if (near) INSIDE else 0) or eraser(acting.tool)))
                        }
                }
            }
            return out
        }

        private fun isPen(tool: Int) = tool == MotionEvent.TOOL_TYPE_STYLUS || tool == MotionEvent.TOOL_TYPE_ERASER

        private fun eraser(tool: Int) = if (tool == MotionEvent.TOOL_TYPE_ERASER) ERASER else 0

        /** The stylus's side buttons as LUMA_DISPLAY_BUTTON_SECONDARY and _MIDDLE. */
        private fun penButtons(buttons: Int) =
            (if (buttons and MotionEvent.BUTTON_STYLUS_PRIMARY != 0) 2 else 0) or
                (if (buttons and MotionEvent.BUTTON_STYLUS_SECONDARY != 0) 4 else 0)

        private fun pen(kind: Int, p: Pointer, buttons: Int, x: Float, y: Float, flags: Int) =
            Report(kind, x = x, y = y, pressure = if (kind == PEN_UP) 0.0f else p.pressure.coerceIn(0.0f, 1.0f),
                buttons = penButtons(buttons), flags = flags or INSIDE or eraser(p.tool))

        private fun touch(kind: Int, p: Pointer, finger: Int, x: Float, y: Float, flags: Int = 0) =
            Report(kind, finger = finger, x = x, y = y,
                pressure = if (p.pressure > 0.0f) p.pressure.coerceAtMost(1.0f) else 1.0f, flags = flags)

        private fun down(p: Pointer, buttons: Int, x: Float, y: Float, out: MutableList<Report>) {
            if (isPen(p.tool)) {
                if (pens.add(p.id)) {
                    out.add(pen(PEN_DOWN, p, buttons, x, y, DOWN))
                }
                return
            }
            if (p.id in fingers) {
                return
            }
            val free = (0 until FINGERS_MOST).firstOrNull { it !in fingers.values } ?: return
            fingers[p.id] = free
            out.add(touch(TOUCH_DOWN, p, free, x, y))
        }

        private fun move(p: Pointer, buttons: Int, x: Float, y: Float, out: MutableList<Report>) {
            if (p.id in pens) {
                out.add(pen(PEN_MOVE, p, buttons, x, y, DOWN))
            } else {
                fingers[p.id]?.let { out.add(touch(TOUCH_MOVE, p, it, x, y)) }
            }
        }

        private fun up(p: Pointer, buttons: Int, x: Float, y: Float, cancelled: Boolean, out: MutableList<Report>) {
            val flags = if (cancelled) CANCELLED else 0
            if (pens.remove(p.id)) {
                out.add(pen(PEN_UP, p, buttons, x, y, flags))
            } else {
                fingers.remove(p.id)?.let { out.add(touch(TOUCH_UP, p, it, x, y, flags)) }
            }
        }

        private fun mouse(motion: Motion, x: Float, y: Float, out: MutableList<Report>) {
            when (motion.action) {
                MotionEvent.ACTION_SCROLL -> out.add(Report(MOUSE_WHEEL, x = x, y = y, buttons = mouseButtons,
                    flags = INSIDE, wheelX = motion.scrollX, wheelY = motion.scrollY))
                MotionEvent.ACTION_HOVER_EXIT -> out.add(Report(MOUSE_MOVE, x = x, y = y, buttons = mouseButtons))
                else -> {
                    val named = motion.buttons and MOUSE_BUTTONS
                    when (motion.action) {
                        MotionEvent.ACTION_DOWN -> tap = named == 0
                        MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> tap = false
                    }
                    val now = if (motion.action == MotionEvent.ACTION_CANCEL) 0 else if (tap) 1 else named
                    out.add(Report(MOUSE_MOVE, x = x, y = y, buttons = mouseButtons, flags = INSIDE))
                    var button = 1
                    while (button <= MOUSE_BUTTONS) {
                        if ((now xor mouseButtons) and button != 0) {
                            val pressed = now and button != 0
                            mouseButtons = mouseButtons xor button
                            out.add(Report(if (pressed) MOUSE_DOWN else MOUSE_UP, x = x, y = y, buttons = mouseButtons,
                                value = button, flags = INSIDE or
                                    (if (motion.action == MotionEvent.ACTION_CANCEL) CANCELLED else 0)))
                        }
                        button = button shl 1
                    }
                }
            }
        }
    }
}
