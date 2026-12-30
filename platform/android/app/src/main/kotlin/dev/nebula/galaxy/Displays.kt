// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.app.Activity
import android.app.Presentation
import android.content.Context
import android.hardware.display.DisplayManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.DisplayMetrics
import android.util.Log
import android.view.Display
import android.view.InputDevice
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager

/** libmain.so (platform/sdl/display_backend_android.cpp). Called on the activity's thread. */
object DisplayNative {
    /** Per screen: width, height, orientation, primary, touch; hz, density scale, safe left, top, right, bottom. */
    @JvmStatic external fun nativeScreens(keys: LongArray, whole: IntArray, real: FloatArray, names: Array<String>)
    @JvmStatic external fun nativeSurface(output: Int, serial: Long, surface: Surface, key: Long)
    /** Does not return while the renderer still draws on the output's surface (with a limit). */
    @JvmStatic external fun nativeSurfaceLost(output: Int, serial: Long)
    @JvmStatic external fun nativeResized(output: Int, serial: Long, width: Int, height: Int)
    @JvmStatic external fun nativeFailed(output: Int, serial: Long)
    @JvmStatic external fun nativePointer(output: Int, serial: Long, kind: Int, finger: Int, x: Float, y: Float,
                                          pressure: Float, buttons: Int, flags: Int, value: Int, wheelX: Float, wheelY: Float)
}

/**
 * svc.display's second screens on Android: a Presentation with a SurfaceView on the chosen display for each open output.
 * The presentations never take the focus, so controllers and keys stay with the game's activity, and their touches,
 * mouse and stylus go to the mod alone. What shows when is DisplayLogic's to say. All of it on the activity's thread.
 */
class Displays(private val activity: Activity) : DisplayLogic.Port, DisplayManager.DisplayListener {
    private val manager = activity.getSystemService(Context.DISPLAY_SERVICE) as DisplayManager
    private val handler = Handler(Looper.getMainLooper())
    private val outputs = DisplayLogic.Outputs(this)
    private val shown = HashMap<Int, Shown>()
    private var released = false

    fun start() {
        manager.registerDisplayListener(this, handler)
        read()
    }

    fun started(now: Boolean) {
        if (now) {
            read()
        }
        outputs.started(now)
    }

    fun release() {
        released = true
        manager.unregisterDisplayListener(this)
        outputs.closeAll()
    }

    // From libmain.so through the activity, on any thread.
    fun open(output: Int, serial: Long, key: Long) {
        handler.post { if (!released) outputs.open(output, serial, key) }
    }

    fun close(output: Int, serial: Long) {
        handler.post { outputs.close(output, serial) }
    }

    override fun onDisplayAdded(displayId: Int) = read()

    override fun onDisplayRemoved(displayId: Int) = read()

    override fun onDisplayChanged(displayId: Int) = read()

    private fun gameDisplayId(): Int {
        @Suppress("DEPRECATION")
        val display = if (Build.VERSION.SDK_INT >= 30) activity.display else activity.windowManager.defaultDisplay
        return display?.displayId ?: Display.DEFAULT_DISPLAY
    }

    private var last: List<DisplayLogic.Offered>? = null

    private fun read() {
        if (released) {
            return
        }
        val presentation = manager.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION).map { it.displayId }.toSet()
        // More than one touch screen: the second screens of handhelds and folding devices are among them. The system
        // does not say which display a touch screen is on.
        val touchScreens = InputDevice.getDeviceIds().count { id ->
            InputDevice.getDevice(id)?.let { !it.isVirtual && it.supportsSource(InputDevice.SOURCE_TOUCHSCREEN) } == true
        }
        val game = gameDisplayId()
        val all = manager.displays.map { display ->
            describe(display, display.displayId in presentation,
                if (display.displayId == game) touchScreens >= 1 else touchScreens >= 2)
        }
        val now = DisplayLogic.offered(all, game)
        if (now != last) {
            last = now
            tell(now)
        }
        outputs.screens(now)
    }

    @Suppress("DEPRECATION")
    private fun describe(display: Display, presentation: Boolean, touch: Boolean): DisplayLogic.Screen {
        val size = DisplayMetrics()
        display.getRealMetrics(size)
        val cutout = if (Build.VERSION.SDK_INT >= 29) display.cutout else null
        return DisplayLogic.Screen(
            androidId = display.displayId,
            name = display.name ?: "",
            width = size.widthPixels,
            height = size.heightPixels,
            hz = display.refreshRate,
            densityDpi = size.densityDpi,
            rotation = display.rotation,
            safe = if (cutout == null) listOf(0, 0, 0, 0)
                else listOf(cutout.safeInsetLeft, cutout.safeInsetTop, cutout.safeInsetRight, cutout.safeInsetBottom),
            touch = touch,
            presentation = presentation,
            off = display.state == Display.STATE_OFF,
        )
    }

    private fun tell(now: List<DisplayLogic.Offered>) {
        val whole = IntArray(now.size * 5)
        val real = FloatArray(now.size * 6)
        now.forEachIndexed { i, one ->
            val s = one.screen
            intArrayOf(s.width, s.height, one.orientation, if (one.game) 1 else 0, if (s.touch) 1 else 0).copyInto(whole, i * 5)
            floatArrayOf(s.hz, s.densityDpi / 160.0f, s.safe[0].toFloat(), s.safe[1].toFloat(), s.safe[2].toFloat(),
                s.safe[3].toFloat()).copyInto(real, i * 6)
        }
        DisplayNative.nativeScreens(LongArray(now.size) { now[it].key }, whole, real, Array(now.size) { now[it].screen.name })
    }

    override fun show(output: Int, serial: Long, screen: DisplayLogic.Offered): Boolean {
        val display = manager.getDisplay(screen.screen.androidId) ?: return false
        val presentation = Shown(output, serial, screen.key, display)
        return try {
            presentation.show()
            shown[output] = presentation
            true
        } catch (e: WindowManager.InvalidDisplayException) {
            Log.w("Nebula", "output $output: no presentation on \"${screen.screen.name}\"", e)
            false
        }
    }

    override fun dismiss(output: Int) {
        val presentation = shown.remove(output) ?: return
        presentation.setOnDismissListener(null)
        presentation.lose()
        presentation.dismiss()
    }

    override fun failed(output: Int, serial: Long) = DisplayNative.nativeFailed(output, serial)

    private inner class Shown(private val output: Int, private val serial: Long, private val key: Long, display: Display) :
        Presentation(activity, display, android.R.style.Theme_Black_NoTitleBar_Fullscreen), SurfaceHolder.Callback {
        private val router = DisplayLogic.Router()
        private var held = false  // libmain.so has this surface

        override fun onCreate(savedInstanceState: Bundle?) {
            super.onCreate(savedInstanceState)
            window?.let { window ->
                // Not focusable: keys and controllers stay with the game. The screen stays on, as with the game's window.
                window.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                    or WindowManager.LayoutParams.FLAG_FULLSCREEN or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN)
                if (Build.VERSION.SDK_INT >= 28) {
                    window.attributes = window.attributes.also {
                        it.layoutInDisplayCutoutMode = if (Build.VERSION.SDK_INT >= 30)
                            WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                        else WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
                    }
                }
            }
            val view = SurfaceView(context)
            view.holder.addCallback(this)
            view.setOnTouchListener { v, event -> pointers(v, event) }
            view.setOnGenericMotionListener { v, event ->
                event.isFromSource(InputDevice.SOURCE_CLASS_POINTER) && pointers(v, event)
            }
            view.setOnHoverListener { v, event -> pointers(v, event) }
            setContentView(view)
            immersive()
            setOnDismissListener {
                // The system took it down: its display changed or went.
                if (shown[output] === this) {
                    shown.remove(output)
                    lose()
                    handler.post { outputs.gone(output) }
                }
            }
        }

        @Suppress("DEPRECATION")
        private fun immersive() {
            val window = window ?: return
            if (Build.VERSION.SDK_INT >= 30) {
                window.decorView.windowInsetsController?.let {
                    it.hide(WindowInsets.Type.systemBars())
                    it.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                }
            } else {
                window.decorView.systemUiVisibility = (View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or View.SYSTEM_UI_FLAG_FULLSCREEN
                    or View.SYSTEM_UI_FLAG_LAYOUT_STABLE or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                    or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN)
            }
        }

        private fun pointers(view: View, event: MotionEvent): Boolean {
            val motion = DisplayLogic.Motion(
                action = event.actionMasked,
                actionIndex = event.actionIndex,
                pointers = List(event.pointerCount) { i ->
                    DisplayLogic.Pointer(event.getPointerId(i), event.getToolType(i), event.getX(i), event.getY(i),
                        event.getPressure(i))
                },
                buttons = event.buttonState,
                scrollX = event.getAxisValue(MotionEvent.AXIS_HSCROLL),
                scrollY = event.getAxisValue(MotionEvent.AXIS_VSCROLL),
            )
            for (r in router.route(motion, view.width, view.height)) {
                DisplayNative.nativePointer(output, serial, r.kind, r.finger, r.x, r.y, r.pressure, r.buttons, r.flags,
                    r.value, r.wheelX, r.wheelY)
            }
            return true
        }

        fun lose() {
            if (held) {
                held = false
                DisplayNative.nativeSurfaceLost(output, serial)
            }
        }

        override fun surfaceCreated(holder: SurfaceHolder) {}

        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
            if (!held) {
                held = true
                DisplayNative.nativeSurface(output, serial, holder.surface, key)
            } else {
                DisplayNative.nativeResized(output, serial, width, height)
            }
        }

        override fun surfaceDestroyed(holder: SurfaceHolder) = lose()
    }
}
