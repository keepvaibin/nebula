// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.pm.ActivityInfo;
import android.graphics.Bitmap;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.util.Log;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.PixelCopy;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.Callable;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;

/**
 * The touch controls' test in a harness run (--diagnostics overlay-probe, G10.12). For each window shape (ASPECTS at the
 * largest size the screen holds, SIZES, UPRIGHT) the probe sizes the game's window, turning the screen for the upright
 * ones, writes where every control is in the window and copies what the window shows (capture: PNGs in the run folder):
 * still, with three fingers down, and while arranging. It touches every control through the system's input (an app may
 * inject into its own window), one finger and three at once, and checks what the controls hold; while it runs
 * the controls keep their holds for it and give the game nothing (TouchControlsView.probe). Its lines go to the system log
 * under NebulaProbe and to probe.txt in the run folder; the last says how many checks were right.
 */
final class OverlayProbe extends Thread {
    private static final String TAG = "NebulaProbe";
    private static final long START_MS = 30000;   // the game in play (the test's stage loaded) before the first shape
    private static final long SETTLE_MS = 3000;   // a new window size reaches the swap chain and the controls' layout
    private static final long TURN_MS = 3500;     // the screen turned
    // {width, height} of the aspects, landscape: the whole screen is the first, {0, 0}.
    private static final int[][] ASPECTS = {{0, 0}, {16, 9}, {4, 3}, {39, 18}, {21, 9}, {32, 9}, {48, 9}};
    // Smaller sizes in pixels, landscape.
    private static final int[][] SIZES = {{1280, 720}, {1024, 768}, {640, 360}};
    // Upright: the whole screen, 9:16 and a phone's 9:19.5, at the largest size the screen holds.
    private static final int[][] UPRIGHT = {{0, 0}, {9, 16}, {18, 39}};
    private static final String[] NAMES = {"A", "B", "SHAKE", "Z", "C", "MINUS", "HOME", "PLUS", "ONE", "TWO"};
    private static final int UP = 1 << 10, DOWN = 1 << 11, LEFT = 1 << 12, RIGHT = 1 << 13;

    private final Activity activity;
    private final TouchControlsView controls;
    private final SurfaceView surface;  // SDL's: the picture's own layer with the window above, hidden in one layer
    private HandlerThread copyThread;
    private final File folder;
    private final Instrumentation instrumentation = new Instrumentation();
    private final List<String> lines = new ArrayList<>();
    private boolean injectRefused;
    private int right, checks;
    private int shape;
    private int originX, originY;  // the controls view's place on the screen
    private int windowX, windowY;  // and in its window

    OverlayProbe(Activity activity, TouchControlsView controls, SurfaceView surface, File folder) {
        super("Nebula overlay probe");
        setDaemon(true);
        this.activity = activity;
        this.controls = controls;
        this.surface = surface;
        this.folder = folder;
    }

    @Override
    public void run() {
        try {
            SystemClock.sleep(START_MS);
            onUi(() -> {
                controls.probe = new float[3];
                return null;
            });
            final List<int[]> shapes = new ArrayList<>();  // {width or aspect, height or aspect, upright, pixels}
            for (int[] a : ASPECTS) shapes.add(new int[] {a[0], a[1], 0, 0});
            for (int[] s : SIZES) shapes.add(new int[] {s[0], s[1], 0, 1});
            for (int[] a : UPRIGHT) shapes.add(new int[] {a[0], a[1], 1, 0});
            int turned = -1;
            for (int[] s : shapes) {
                if (s[2] != turned) {
                    turned = s[2];
                    final int orientation = turned == 1 ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT
                                                        : ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
                    onUi(() -> {
                        setWindow(0, 0);
                        activity.setRequestedOrientation(orientation);
                        return null;
                    });
                    SystemClock.sleep(TURN_MS);
                }
                try {
                    probeShape(s);
                } catch (RuntimeException failed) {  // one shape's fault is written down and counted; the others still run
                    ++checks;
                    say("shape " + shape + " failed: " + failed);
                    onUi(() -> {
                        if (controls.isArranging()) {
                            controls.finishArranging(false);
                        }
                        return null;
                    });
                }
                ++shape;
            }
        } catch (RuntimeException failed) {
            say("probe failed: " + failed);
        } finally {
            try {
                onUi(() -> {
                    controls.probe = null;
                    setWindow(0, 0);
                    activity.setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_FULL_USER);
                    return null;
                });
            } catch (RuntimeException ignored) {
                // the activity is gone
            }
            say(String.format(Locale.ROOT, "probe done: %d of %d checks right, %d shapes%s", right, checks, shape,
                    injectRefused ? " (events given to the window's views: the system refused the injection)" : ""));
        }
    }

    private void probeShape(int[] s) {
        // The screen's whole area as it is turned now (the largest window), not the window's present size: each shape is
        // made from the screen, not from the shape before (B-004: 4:3 came out 2100x1575 after 16:9, 1280x720 as 1280x394).
        final int[] whole = onUi(() -> {
            final android.graphics.Rect bounds = activity.getWindowManager().getMaximumWindowMetrics().getBounds();
            return new int[] {bounds.width(), bounds.height()};
        });
        int width = whole[0], height = whole[1];
        if (s[3] == 1) {
            width = Math.min(s[0], whole[0]);
            height = Math.min(s[1], whole[1]);
        } else if (s[0] > 0) {
            // The largest size of that aspect the screen holds.
            if ((long) whole[0] * s[1] <= (long) whole[1] * s[0]) {
                height = Math.round((float) whole[0] * s[1] / s[0]);
            } else {
                width = Math.round((float) whole[1] * s[0] / s[1]);
            }
        }
        final int w = width, h = height;
        onUi(() -> {
            setWindow(s[0] == 0 && s[3] == 0 ? 0 : w, s[0] == 0 && s[3] == 0 ? 0 : h);
            return null;
        });
        SystemClock.sleep(SETTLE_MS);
        final float[] places = onUi(() -> {
            controls.setControlsShown(true);
            final int[] at = new int[2];
            controls.getLocationOnScreen(at);
            originX = at[0];
            originY = at[1];
            controls.getLocationInWindow(at);
            windowX = at[0];
            windowY = at[1];
            return controls.places();
        });
        final int[] size = onUi(() -> new int[] {controls.getWidth(), controls.getHeight()});
        final StringBuilder line = new StringBuilder(String.format(Locale.ROOT, "shape %d asked %dx%d view %d %d %d %d screen %d %d places",
                shape, w, h, windowX, windowY, size[0], size[1], originX, originY));
        for (int i = 0; i < places.length / 3; ++i) {
            final String name = i < NAMES.length ? NAMES[i] : i == NAMES.length ? "DPAD" : "STICK";
            line.append(String.format(Locale.ROOT, " %s %.1f %.1f %.1f", name, windowX + places[i * 3], windowY + places[i * 3 + 1],
                    places[i * 3 + 2]));
        }
        say(line.toString());
        capture("idle");
        touchEvery(places);
        readers(places);
        sizes();
        onUi(() -> {
            controls.startArranging();
            return null;
        });
        SystemClock.sleep(600);
        capture("arrange");
        onUi(() -> {
            controls.finishArranging(false);
            controls.setControlsShown(true);
            return null;
        });
        SystemClock.sleep(300);
    }

    private void touchEvery(float[] p) {
        final Fingers f = new Fingers();
        for (int i = 0; i < NAMES.length; ++i) {
            final int bit = buttonBit(i);
            f.down(0, p[i * 3], p[i * 3 + 1]);
            expect(NAMES[i] + " held", bit, 0, 0);
            f.up(0);
            expect(NAMES[i] + " let go", 0, 0, 0);
        }
        final int d = NAMES.length * 3;
        final float dx = p[d], dy = p[d + 1], dr = p[d + 2];
        final int[][] arms = {{RIGHT, 1, 0}, {LEFT, -1, 0}, {UP, 0, -1}, {DOWN, 0, 1}};
        final String[] armNames = {"RIGHT", "LEFT", "UP", "DOWN"};
        for (int a = 0; a < arms.length; ++a) {
            f.down(0, dx + arms[a][1] * 0.65f * dr, dy + arms[a][2] * 0.65f * dr);
            expect("D-pad " + armNames[a], arms[a][0], 0, 0);
            f.up(0);
            expect("D-pad " + armNames[a] + " let go", 0, 0, 0);
        }
        // The stick: a thumb at its rest, pushed right by 0.6 of its reach: 0.574 after the dead zone.
        final float sx = p[d + 3], sy = p[d + 4], sr = p[d + 5];
        final float push = (0.6f - 0.06f) / 0.94f;
        f.down(0, sx, sy);
        f.move(0, sx + 0.6f * sr, sy);
        expect("stick right", 0, push, 0);
        f.up(0);
        expect("stick let go", 0, 0, 0);
        // Three fingers: the stick pushed up, then A, then B held with it.
        final int a = buttonBit(0), b = buttonBit(1);
        f.down(0, sx, sy);
        f.move(0, sx, sy - 0.6f * sr);
        expect("stick up", 0, 0, push);
        f.down(1, p[0], p[1]);
        expect("stick up and A", a, 0, push);
        f.down(2, p[3], p[4]);
        expect("stick up, A and B", a | b, 0, push);
        capture("held");
        f.up(2);
        expect("B let go of three", a, 0, push);
        f.up(1);
        expect("A let go of two", 0, 0, push);
        f.up(0);
        expect("all let go", 0, 0, 0);
    }

    // What a screen reader gets (C-35): a named node for every control, each name once, its bounds around the control as drawn; a
    // double tap (ACTION_CLICK) presses a button and lets it go, and the stick and the D-pad take none.
    private void readers(float[] p) {
        final android.view.accessibility.AccessibilityNodeProvider nodes = onUi(controls::getAccessibilityNodeProvider);
        final android.view.accessibility.AccessibilityNodeInfo host =
                onUi(() -> nodes.createAccessibilityNodeInfo(android.view.accessibility.AccessibilityNodeProvider.HOST_VIEW_ID));
        check(host != null && host.getChildCount() == p.length / 3, "reader: one node for each control");
        final java.util.Set<String> names = new java.util.HashSet<>();
        for (int i = 0; i < p.length / 3; ++i) {
            final int id = i;
            final String name = i < NAMES.length ? NAMES[i] : i == NAMES.length ? "DPAD" : "STICK";
            // places() gives the ten buttons, the D-pad and the stick; the nodes go by the place in a saved layout.
            final int node = i < NAMES.length ? i : i == NAMES.length ? TouchControlsView.ITEM_DPAD : TouchControlsView.ITEM_STICK;
            final android.view.accessibility.AccessibilityNodeInfo info = onUi(() -> nodes.createAccessibilityNodeInfo(node));
            if (info == null) {
                check(false, "reader: " + name + " has a node");
                continue;
            }
            final CharSequence said = info.getContentDescription();
            check(said != null && said.length() > 0 && names.add(said.toString()), "reader: " + name + " has a name of its own: " + said);
            final android.graphics.Rect at = new android.graphics.Rect();
            info.getBoundsInScreen(at);
            check(Math.abs(at.exactCenterX() - originX - p[id * 3]) <= 1.5f && Math.abs(at.exactCenterY() - originY - p[id * 3 + 1]) <= 1.5f
                    && at.width() >= 2 * p[id * 3 + 2] - 2 && at.width() <= 2 * p[id * 3 + 2] + 4, "reader: " + name + " is where it is drawn: " + at);
            final boolean button = i < NAMES.length;
            final boolean pressed = onUi(() -> nodes.performAction(node, android.view.accessibility.AccessibilityNodeInfo.ACTION_CLICK, null));
            check(pressed == button && info.isClickable() == button, "reader: " + name + (button ? " can be pressed" : " takes no press"));
            if (button) {
                expect("reader: " + name + " pressed", buttonBit(i), 0, 0);
                SystemClock.sleep(250);
            }
            expect("reader: " + name + " let go", 0, 0, 0);
        }
    }

    // At General's sizes the controls at their own places stand clear of each other, however small the window is.
    private void sizes() {
        final float opacity = onUi(() -> (Float) field("opacity"));
        final boolean haptics = onUi(() -> (Boolean) field("haptics"));
        for (int percent : new int[] {80, 100, 150, 200, 0}) {  // 0, the screen's own size, last: the shape's next steps have it
            final float[] p = onUi(() -> {
                controls.applySettings(percent, Math.round(opacity * 100.0f), haptics);
                return controls.places();
            });
            final StringBuilder over = new StringBuilder();
            for (int i = 0; i < p.length; i += 3) {
                for (int j = i + 3; j < p.length; j += 3) {
                    final double apart = Math.hypot(p[i] - p[j], p[i + 1] - p[j + 1]);
                    if (apart < p[i + 2] + p[j + 2] - 1.0f) {
                        over.append(String.format(Locale.ROOT, " %d on %d by %.0f;", i / 3, j / 3, p[i + 2] + p[j + 2] - apart));
                    }
                }
            }
            say(String.format(Locale.ROOT, "shape %d size %d: A %.1f across", shape, percent, 2 * p[2]));
            check(over.length() == 0, "size " + percent + ":" + over);
        }
    }

    private Object field(String name) throws ReflectiveOperationException {
        final java.lang.reflect.Field f = TouchControlsView.class.getDeclaredField(name);
        f.setAccessible(true);
        return f.get(controls);
    }

    private void check(boolean ok, String what) {
        ++checks;
        if (ok) {
            ++right;
        } else {
            say("shape " + shape + " wrong: " + what);
        }
    }

    private int buttonBit(int index) {
        return onUi(() -> controls.buttonBit(index));
    }

    private void expect(String what, int bits, float x, float y) {
        // The events are handled on the UI thread before this read runs there (an app's own Instrumentation has no
        // message queue to wait on: waitForIdleSync threw a NullPointerException on the tablet, B-004 p_new_120).
        final float[] held = onUi(() -> controls.probe.clone());
        final boolean ok = (int) held[0] == bits && Math.abs(held[1] - x) <= 0.05f && Math.abs(held[2] - y) <= 0.05f;
        ++checks;
        if (ok) {
            ++right;
        } else {
            say(String.format(Locale.ROOT, "shape %d wrong: %s: held %d stick %.3f %.3f, wanted %d stick %.3f %.3f", shape, what,
                    (int) held[0], held[1], held[2], bits, x, y));
        }
    }

    // The pictures the screen shows, as the app's own copies (a screen capture from adb sees the game's layers filled: the
    // device keeps them from other processes): the window's surface, probe_N_WHAT_window.png, which in one layer is the
    // whole picture with the controls drawn in; and with the old window above (sf-window-above) also SDL's SurfaceView
    // under it, probe_N_WHAT_surface.png, the window's copy then holding the controls over clear pixels. PNGs in the run
    // folder; the runner lays the old two over each other as SurfaceFlinger does (premultiplied source-over).
    private void capture(String what) {
        SystemClock.sleep(250);  // the change drawn and shown
        final String stem = "probe_" + shape + "_" + what;
        final Window window = activity.getWindow();
        final int[] size = onUi(() -> new int[] {window.getDecorView().getWidth(), window.getDecorView().getHeight()});
        final String w = copy(stem + "_window", size[0], size[1], (bitmap, done) -> PixelCopy.request(window, bitmap, done, copies()));
        String s = "-";
        if (surface != null && surface.getVisibility() == View.VISIBLE && surface.getWidth() > 0) {
            s = copy(stem + "_surface", surface.getWidth(), surface.getHeight(),
                    (bitmap, done) -> PixelCopy.request(surface, bitmap, done, copies()));
        }
        say("captured " + shape + " " + what + " window " + w + " surface " + s);
    }

    private interface Copier {
        void request(Bitmap bitmap, PixelCopy.OnPixelCopyFinishedListener done);
    }

    private String copy(String name, int width, int height, Copier copier) {
        if (width <= 0 || height <= 0) {
            return "no size";
        }
        final Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        final int[] result = {-1};
        final CountDownLatch done = new CountDownLatch(1);
        try {
            copier.request(bitmap, code -> {
                result[0] = code;
                done.countDown();
            });
            if (!done.await(10, TimeUnit.SECONDS)) {
                return "timed out";
            }
            if (result[0] != PixelCopy.SUCCESS) {
                return "failed " + result[0];
            }
            try (FileOutputStream out = new FileOutputStream(new File(folder, name + ".png"))) {
                bitmap.compress(Bitmap.CompressFormat.PNG, 100, out);
            }
            return name + ".png " + width + "x" + height;
        } catch (InterruptedException | IOException | IllegalArgumentException failed) {
            return "failed " + failed;
        } finally {
            bitmap.recycle();
        }
    }

    private Handler copies() {
        if (copyThread == null) {
            copyThread = new HandlerThread("Nebula probe copies");
            copyThread.start();
        }
        return new Handler(copyThread.getLooper());
    }

    private void setWindow(int width, int height) {
        final Window window = activity.getWindow();
        final WindowManager.LayoutParams attributes = window.getAttributes();
        attributes.gravity = Gravity.CENTER;
        window.setAttributes(attributes);
        window.setLayout(width > 0 ? width : ViewGroup.LayoutParams.MATCH_PARENT,
                height > 0 ? height : ViewGroup.LayoutParams.MATCH_PARENT);
    }

    private void say(String line) {
        Log.i(TAG, line);
        lines.add(line);
        try {
            Files.write(new File(folder, "probe.txt").toPath(), lines, StandardCharsets.UTF_8);
        } catch (IOException ignored) {
            // the log has it
        }
    }

    private <T> T onUi(Callable<T> work) {
        final FutureTask<T> task = new FutureTask<>(work);
        activity.runOnUiThread(task);
        try {
            return task.get();
        } catch (Exception failed) {
            throw new IllegalStateException("probe: " + failed, failed);
        }
    }

    // Fingers on the screen, in the controls view's pixels, as the touch screen gives them (screen pixels, injected).
    private final class Fingers {
        private final List<Integer> ids = new ArrayList<>();
        private final List<float[]> at = new ArrayList<>();
        private long downTime;

        void down(int id, float x, float y) {
            if (ids.isEmpty()) {
                downTime = SystemClock.uptimeMillis();
            }
            ids.add(id);
            at.add(new float[] {x, y});
            final int index = ids.size() - 1;
            send(ids.size() == 1 ? MotionEvent.ACTION_DOWN
                                 : MotionEvent.ACTION_POINTER_DOWN | (index << MotionEvent.ACTION_POINTER_INDEX_SHIFT));
        }

        void move(int id, float x, float y) {
            at.set(ids.indexOf(id), new float[] {x, y});
            send(MotionEvent.ACTION_MOVE);
        }

        void up(int id) {
            final int index = ids.indexOf(id);
            send(ids.size() == 1 ? MotionEvent.ACTION_UP
                                 : MotionEvent.ACTION_POINTER_UP | (index << MotionEvent.ACTION_POINTER_INDEX_SHIFT));
            ids.remove(index);
            at.remove(index);
        }

        private void send(int action) {
            final int n = ids.size();
            final MotionEvent.PointerProperties[] properties = new MotionEvent.PointerProperties[n];
            final MotionEvent.PointerCoords[] coords = new MotionEvent.PointerCoords[n];
            for (int i = 0; i < n; ++i) {
                properties[i] = new MotionEvent.PointerProperties();
                properties[i].id = ids.get(i);
                properties[i].toolType = MotionEvent.TOOL_TYPE_FINGER;
                coords[i] = new MotionEvent.PointerCoords();
                coords[i].x = originX + at.get(i)[0];
                coords[i].y = originY + at.get(i)[1];
                coords[i].pressure = 1.0f;
                coords[i].size = 0.1f;
            }
            final MotionEvent event = MotionEvent.obtain(downTime, SystemClock.uptimeMillis(), action, n, properties, coords, 0, 0,
                    1.0f, 1.0f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
            try {
                if (!injectRefused) {
                    try {
                        instrumentation.sendPointerSync(event);
                        return;
                    } catch (SecurityException refused) {
                        injectRefused = true;
                        say("injection refused (" + refused.getMessage() + "): events go to the window's views");
                    }
                }
                final int[] window = onUi(() -> {
                    final int[] w = new int[2];
                    activity.getWindow().getDecorView().getLocationOnScreen(w);
                    return w;
                });
                event.offsetLocation(-window[0], -window[1]);
                onUi(() -> activity.getWindow().getDecorView().dispatchTouchEvent(event));
            } finally {
                event.recycle();
            }
        }
    }
}
