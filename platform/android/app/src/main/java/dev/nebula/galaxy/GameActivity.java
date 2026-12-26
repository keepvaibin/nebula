// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.hardware.display.DisplayManager;
import android.hardware.input.InputManager;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/**
 * The game: SDL's activity running libmain.so (native/host/host_main.cpp built by platform/sdl), with the touch
 * controls and the HOME Menu over the picture. It has its own process, which ends with the game.
 */
public class GameActivity extends SDLActivity implements SensorEventListener {
    private static final String TAG = "Nebula";
    private SensorManager sensors;
    private boolean started;          // between onStart and onStop
    private int motionListened;       // whom the phone's sensors are registered for (DeviceMotion, syncPhoneMotion)
    private android.widget.TextView recentre;
    private final float[] screenSample = new float[3];
    private final float[] phoneGyro = new float[3];
    private final float[] phoneAccel = new float[3];
    // Controllers' own motion sensors, every sample, to libmain.so.
    private final PadSensors padSensors = new PadSensors(this, new PadSensors.Sink() {
        @Override
        public void device(InputDevice device, Sensor gyroscope, Sensor accelerometer) {
            nativePadSensorDevice(device.getId(), device.getName(), device.getDescriptor(), device.getVendorId(),
                device.getProductId(), gyroscope != null, accelerometer != null);
        }

        @Override
        public void removed(int deviceId) {
            nativePadSensorRemoved(deviceId);
        }

        @Override
        public void sample(int deviceId, int type, long timeNs, float x, float y, float z) {
            nativePadSensor(deviceId, type, timeNs, x, y, z);
        }
    });

    // The game's place among the phone's sounds.
    private final SoundFocus soundFocus = new SoundFocus(this, new SoundFocus.Game() {
        @Override
        public void silent(boolean silent) {
            nativeSoundSilent(silent);
        }

        @Override
        public void stop() {
            nativeSoundStops();
        }
    });

    // libmain.so (platform/sdl/host_window_sdl.cpp).
    static native void nativeTouchControls(int buttons, float stickX, float stickY);
    static native void nativeTouchSettings(int sizePercent, int opacityPercent, boolean vibration);
    static native void nativeArrangingDone();
    static native int nativeTouchWanted(int which);
    static native void nativeInputDevices(boolean keyboard, boolean mouse);
    static native int nativeInputMode();
    // The touch controls asked for by a finger (Controller or a Wii Remote mode with nothing in hand).
    static native void nativeUseTouchControls();
    // As RuntimeInputMode.
    private static final int INPUT_AUTO = 0;
    private static final int INPUT_CONTROLLER = 2;
    private static final int INPUT_REAL_WIIMOTE = 3;
    private static final int INPUT_PHONE = 4;
    private static final int INPUT_WIIMOTE_MOTION = 5;
    static native void nativePointer(int action, int id, float x, float y);
    static native boolean nativeMenuContext();
    static native boolean nativeTitleScreen();
    static native boolean nativeTouchTargetAt(float x, float y);
    static native float nativeCornerButtonsFoot();
    static native void nativeSetVisible(boolean visible);
    static native void nativeSoundSilent(boolean silent);
    static native void nativeSoundStops();
    static native void nativeSurfaceWithdrawn();
    static native void nativeSurfaceReturned();
    static native void nativePhoneMotion(float ax, float ay, float az, float gx, float gy, float gz, long timeNs);
    static native void nativeDeviceSensors(boolean gyroscope, boolean accelerometer);
    static native int nativeDeviceMotionWanted();
    static native void nativeRecentre();
    static native void nativeBuiltInPads(int[] ids);
    static native void nativeDeviceMotion(int type, long timeNs, float x, float y, float z);
    static native void nativePanelRate(float hz, float evenHz);
    static native void nativeCutouts(int[] sides);
    static native boolean nativeEvenRefreshAsked();
    static native float nativeStepRate();
    static native void nativeDisplayVaries(int sdk, boolean hasArrSupport);
    static native void nativePlatformOffers(int gameMode, boolean powerKnown, boolean sustainedSupported);
    static native void nativeTouchSlop(float px);
    static native float nativeWantedFrameRate();
    static native void nativePadSensorDevice(int id, String name, String descriptor, int vendor, int product, boolean gyro, boolean accel);
    static native void nativePadSensorRemoved(int id);
    static native void nativePadSensor(int id, int type, long timeNs, float x, float y, float z);
    // The copies of the chosen documents; how many could not be copied, and whether one failed for want of room.
    static native void nativeFilesPicked(byte[][] paths, int failed, boolean storageLow);
    static native byte[] nativeSaveCopyFile();
    static native void nativeCopySaved(int result);
    static native void nativeTouchOverlay(java.nio.ByteBuffer sheet, int width, int height, int stride, int[] pieces, int count,
                                          int viewWidth, int viewHeight);

    // The settings' Import (pickFiles) and Export (saveCopy): request codes of their own beside SDL's.
    private static final int PICK_FILES_REQUEST = 0x4E42;
    private static final int SAVE_COPY_REQUEST = 0x4E43;

    private int pickKind;
    // A picker this activity opened and has not had the answer of. After Android ends the process behind the picker, the
    // activity made again has none: the game that asked is gone, and the answer is dropped (C-30).
    private boolean pickWaiting;
    private File saveCopyFile;

    private TouchControlsView controls;
    private boolean menuOpen;
    private boolean realWiimote;  // a real Wii Remote (WiimoteUsb) is in the player's hand
    private boolean controlsWanted = true;   // the player's choice in the HOME Menu
    // The game draws into the window's own surface (G10.12: one layer for SurfaceFlinger, the touch controls drawn into the
    // game's frame); false only for the A/B's old way (--diagnostics sf-window-above: SDL's SurfaceView under the window).
    private boolean oneLayer;

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "main"};
    }

    // A shell-launched profiling run uses copied saves/settings; never the player's writable data.
    // BuildConfig.DEBUG is false (and this path removed by R8) in distributable release builds.
    private boolean isProfileRun() {
        return BuildConfig.DEBUG && getIntent().getBooleanExtra("nebula.profile", false);
    }

    private File nativeData() {
        final File harness = Harness.data(this);
        if (harness != null) {
            return harness;
        }
        return isProfileRun() ? new File(GameFiles.data(this), "profiling") : GameFiles.data(this);
    }

    /** The game's language follows the device's where the disc has it (runtime_settings.cpp reads LANG). */
    private static void passLocale() {
        try {
            android.system.Os.setenv("LANG", java.util.Locale.getDefault().getLanguage(), true);
        } catch (android.system.ErrnoException ignored) {
            // No language passed: the game plays in English.
        }
    }

    @Override
    protected String[] getArguments() {
        passLocale();
        // A test runner's run (test builds only): its own command line.
        final String[] harness = Harness.arguments(this);
        if (harness != null) {
            return harness;
        }
        // Record diagnostics (the launcher's, or the game's restart for it): the next normal run only.
        final boolean record = isProfileRun() || GameFiles.recordNextRun(this);
        if (record && !isProfileRun()) {
            GameFiles.setRecordNextRun(this, false);
        }
        // The native game's settings, saves and log: the app's private storage. The mods that come with the app are
        // installed by the game from where they were unpacked.
        final List<String> args = new ArrayList<>(Arrays.asList(
            "--data", nativeData().getPath(),
            "--pak", GameFiles.pak(this).getPath(),
            "--saves", GameFiles.savesIn(nativeData()).getPath(),
            "--module", getApplicationInfo().nativeLibraryDir + "/libsmg_game.so",
            "--diagnostics", record ? "1" : "0"));
        final File shipped = GameFiles.shippedMods(this);
        if (shipped != null) {
            args.add("--shipped-mods");
            args.add(shipped.getPath());
        }
        final File facts = GameFiles.lumaFacts(this);
        if (facts != null) {
            args.add("--luma-facts");
            args.add(facts.getPath());
        }
        addDriver(args);
        return args.toArray(new String[0]);
    }

    // The graphics driver the player selected in the launcher (GpuDrivers.launchArguments, given with the start).
    private void addDriver(List<String> args) {
        final List<String> driver = getIntent().getStringArrayListExtra(GpuDrivers.EXTRA);
        if (driver != null) {
            args.addAll(driver);
        }
    }

    // The frame-rate setting saved last (config.ini max_fps; 0: the display's own; unlimited: infinite), before the
    // game has read it; with config.ini missing or unreadable, the game's step rate (FrameRates.saved).
    private float savedFrameRate() {
        final float stepRate = nativeStepRate();
        try (BufferedReader reader = new BufferedReader(new FileReader(new File(nativeData(), "config.ini")))) {
            return FrameRates.saved(reader, stepRate);
        } catch (Exception e) {
            return stepRate;
        }
    }

    // The display mode for a frame-rate setting (max_fps; 0: the display's own; infinite: unlimited, the fastest
    // mode). Interpolated rates take the mode that
    // shows them (DisplayRate.modeFor): without the request most variable-rate panels hold the game at 60 Hz. The
    // game's own frames (FrameRates.own: up to the step rate) leave the mode to the system, unless the game has seen it
    // stay at a rate that shows them unevenly (nativeEvenRefreshAsked): then the slowest even mode is asked for.
    private void applyDisplayRate(float maxFps) {
        final Display display = windowDisplay();
        if (display == null) {
            return;
        }
        final boolean own = FrameRates.own(maxFps, nativeStepRate());
        final Display.Mode mode = !own ? DisplayRate.modeFor(display, maxFps)
            : nativeEvenRefreshAsked() ? DisplayRate.evenMode(display, nativeStepRate()) : null;
        final int wanted = mode != null ? mode.getModeId() : 0;
        final WindowManager.LayoutParams attributes = getWindow().getAttributes();
        if (attributes.preferredDisplayModeId == wanted) {
            return;
        }
        attributes.preferredDisplayModeId = wanted;
        getWindow().setAttributes(attributes);
        Log.i(TAG, "display mode " + (mode != null ? mode.getRefreshRate() + " Hz" : "the system's") + " for frame rate " +
                maxFps + " (was " + display.getMode().getRefreshRate() + " Hz)");
    }

    // The panel's fastest rate, which the game's settings offer interpolation by, and whether the display varies its
    // refresh by itself (Display.hasArrSupport, API 36; not asked below it): the game's variable-refresh answer.
    private void reportPanelRate() {
        final Display display = windowDisplay();
        if (display != null) {
            final Display.Mode even = DisplayRate.evenMode(display, nativeStepRate());
            nativePanelRate(DisplayRate.fastestMode(display).getRefreshRate(), even != null ? even.getRefreshRate() : 0.0f);
            final int sdk = android.os.Build.VERSION.SDK_INT;
            nativeDisplayVaries(sdk, sdk >= 36 && display.hasArrSupport());
        }
        reportPlatformOffers();
    }

    // What the platform offers the game, for its log (G10.3), at start and on each display change: the game mode the player
    // or the system set (GameManager.getGameMode, API 31; -1 without a GameManager) and whether the device can hold
    // sustained-performance clocks (PowerManager.isSustainedPerformanceModeSupported). The game reads the mode from it
    // (G10.9: battery lowers the picture arbiter's resolution ceiling).
    private void reportPlatformOffers() {
        final android.os.PowerManager power = getSystemService(android.os.PowerManager.class);
        lastGameMode = gameMode();
        nativePlatformOffers(lastGameMode, power != null,
            power != null && power.isSustainedPerformanceModeSupported());
    }

    // The game mode as it changes while the game runs (G10.9). GameManager has no listener (android-36's API: getGameMode
    // and setGameState only), and a change from the shell (`cmd game mode`) moves no focus, so it is read once a second
    // while the game is in sight; a change is reported as at start. The Game Dashboard's change also comes with a focus
    // change (onWindowFocusChanged reports then).
    private int lastGameMode = -1;
    private final android.os.Handler gameModeHandler = new android.os.Handler(android.os.Looper.getMainLooper());
    private final Runnable gameModePoll = new Runnable() {
        @Override
        public void run() {
            final int mode = gameMode();
            if (mode != lastGameMode) {
                reportPlatformOffers();
            }
            reportGameState(true);
            gameModeHandler.postDelayed(this, 1000);
        }
    };

    // What the game is doing, told to the system when it changes (GameStates; GameManager.setGameState, API 33): its
    // menus and title screen, its play, nothing while out of sight. Read with the game mode, once a second in sight.
    private int lastGameState = -1;

    private void reportGameState(boolean inSight) {
        if (!GameStates.offered(android.os.Build.VERSION.SDK_INT)) {
            return;
        }
        final int state = GameStates.mode(inSight, inSight && nativeTitleScreen(), inSight && nativeMenuContext());
        if (state == lastGameState) {
            return;
        }
        final android.app.GameManager games = getSystemService(android.app.GameManager.class);
        if (games != null) {
            games.setGameState(new android.app.GameState(false, state));
            lastGameState = state;
        }
    }

    // Predictive back (BackGesture, Android 13+): the system sends no back key once the app says it takes back
    // (android:enableOnBackInvokedCallback), so this callback hands the game the key itself, or cancels arranging.
    private void takeBack() {
        if (!BackGesture.predictive(android.os.Build.VERSION.SDK_INT)) {
            return;
        }
        final android.window.OnBackInvokedCallback callback = () -> BackGesture.deliver(
            controls != null && controls.isArranging(), new BackGesture.Sink() {
                @Override
                public void finishArranging() {
                    controls.finishArranging(false);
                }

                @Override
                public void key(int keyCode, boolean down) {
                    if (down) {
                        SDLActivity.onNativeKeyDown(keyCode);
                    } else {
                        SDLActivity.onNativeKeyUp(keyCode);
                    }
                }
            });
        getOnBackInvokedDispatcher().registerOnBackInvokedCallback(android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT,
            callback);
    }

    // The game mode the player or the system set (GameManager, API 31); -1 below Android 12 or without a GameManager.
    private int gameMode() {
        if (android.os.Build.VERSION.SDK_INT < 31) {
            return -1;
        }
        final android.app.GameManager games = getSystemService(android.app.GameManager.class);
        return games != null ? games.getGameMode() : -1;
    }

    // The display the window is on: Context.getDisplay from API 30; below it the window manager's, the same display for
    // this full-screen activity.
    @SuppressWarnings("deprecation")
    private Display windowDisplay() {
        return android.os.Build.VERSION.SDK_INT >= 30 ? getDisplay() : getWindowManager().getDefaultDisplay();
    }

    private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
        @Override
        public void onDisplayAdded(int displayId) {}

        @Override
        public void onDisplayRemoved(int displayId) {}

        @Override
        public void onDisplayChanged(int displayId) {
            final Display display = windowDisplay();
            if (display != null && display.getDisplayId() == displayId) {
                reportPanelRate();
            }
        }
    };

    // Called by libmain.so when the frame-rate setting changes (on SDL's thread).
    public void displayRateChanged() {
        final float maxFps = nativeWantedFrameRate();
        runOnUiThread(() -> applyDisplayRate(maxFps));
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new GameSurface(context);
    }

    // SDL's main runs once in a process. GameActivity made again in this one (a change it does not handle, the system
    // ending only the activity) would end the game at SDL's start (SDLActivity.onCreate exits the process): it starts
    // again through the launcher's process instead (P-098).
    private static boolean created;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        if (created) {
            restartThroughLauncher();
        }
        created = true;
        GameFiles.lastError(this).delete();
        // The last run's picked copies were imported then.
        deleteTree(pickedFolder());
        super.onCreate(savedInstanceState);
        if (mBrokenLibraries || mLayout == null) {
            return;
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        takeBack();
        // A test run's named window (Harness.window): the game draws into its SurfaceView at that size, the screen
        // showing it stretched, as the window of the PC's run; the touch controls stay a view above it.
        final int[] fixed = Harness.window(this);
        oneLayer = fixed == null && !Harness.diagnosing(this, "sf-window-above");
        if (oneLayer) {
            ((GameSurface) mSurface).takeWindowSurface(this);
        } else if (fixed != null) {
            mSurface.getHolder().setFixedSize(fixed[0], fixed[1]);
        }
        // No touch boost (Android 15): a touch would raise the panel to its fastest rate and the idle timer drop it
        // again, a refresh-rate switch each time, while the game's rate is the frame-rate setting's either way.
        if (android.os.Build.VERSION.SDK_INT >= 35) {
            getWindow().setFrameRateBoostOnTouchEnabled(false);
        }
        WiimoteUsb.init(this);
        reportPanelRate();
        nativeTouchSlop(ViewConfiguration.get(this).getScaledTouchSlop());
        getSystemService(DisplayManager.class).registerDisplayListener(displayListener, null);
        applyDisplayRate(savedFrameRate());

        final SharedPreferences prefs = GameFiles.controls(this);
        controls = new TouchControlsView(this, new TouchControlsView.Listener() {
            @Override
            public void onControls(int buttons, float stickX, float stickY) {
                nativeTouchControls(buttons, stickX, stickY);
            }

            @Override
            public void onPointer(int action, int id, float x, float y) {
                if (action == 0) {
                    revealControls();
                }
                nativePointer(action, id, x, y);
            }

            @Override
            public boolean titleScreen() {
                return nativeTitleScreen();
            }

            @Override
            public boolean touchTarget(float x, float y) {
                return nativeTouchTargetAt(x, y);
            }

            @Override
            public float cornerButtonsFoot() {
                return nativeCornerButtonsFoot();
            }

            @Override
            public boolean menuContext() {
                return nativeMenuContext();
            }

            @Override
            public void arrangingDone() {
                nativeArrangingDone();
                applyControlsVisibility();
            }

            @Override
            public void touchSettings(int sizePercent, int opacityPercent, boolean haptics) {
                GameFiles.controls(GameActivity.this).edit().putFloat(GameFiles.CONTROLS_OPACITY, opacityPercent / 100.0f)
                        .putBoolean(GameFiles.CONTROLS_HAPTICS, haptics).apply();
                nativeTouchSettings(sizePercent, opacityPercent, haptics);
            }
        });
        controls.configure(prefs.getFloat(GameFiles.CONTROLS_OPACITY, 0.6f), prefs.getBoolean(GameFiles.CONTROLS_HAPTICS, true));
        if (oneLayer) {
            controls.drawIntoFrame(GameActivity::nativeTouchOverlay);
            takeSurfaceInput();
        }
        mLayout.addView(controls, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        Harness.probe(this, controls, mSurface);  // a test run's overlay probe (--diagnostics overlay-probe); nothing in a shipped build

        reportInputDevices();
        reportBuiltInPads();
        applyInputMode();
        getSystemService(InputManager.class).registerInputDeviceListener(inputDeviceListener, null);
    }

    // Controllers, keyboards and mice coming and going; unregistered with the activity (onDestroy).
    private final InputManager.InputDeviceListener inputDeviceListener = new InputManager.InputDeviceListener() {
        @Override
        public void onInputDeviceAdded(int deviceId) {
            reportInputDevices();
            reportBuiltInPads();
            if (nativeInputMode() == INPUT_AUTO && isController(InputDevice.getDevice(deviceId))) {
                hideControlsForController();
            }
        }

        @Override
        public void onInputDeviceRemoved(int deviceId) {
            reportInputDevices();
            reportBuiltInPads();
            if (nativeInputMode() == INPUT_AUTO && !controllerConnected()) {
                revealControls();
            }
        }

        @Override
        public void onInputDeviceChanged(int deviceId) {}
    };

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        // Focus gained or lost: the display's answer is read again (G2.3.5 point 5 (b)).
        reportPanelRate();
        if (hasFocus) {
            if (!mBrokenLibraries) {
                soundFocus.take();
            }
            // The whole display for the picture; the bars come back with a swipe from the edge.
            if (android.os.Build.VERSION.SDK_INT >= 30) {
                final WindowInsetsController insets = getWindow().getInsetsController();
                if (insets != null) {
                    insets.hide(WindowInsets.Type.systemBars());
                    insets.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                }
            } else {
                hideBarsBelow30();
            }
        }
    }

    // Android 8 to 10: the same, by the window's flags (sticky immersive: the bars show over the picture on a swipe).
    @SuppressWarnings("deprecation")
    private void hideBarsBelow30() {
        getWindow().getDecorView().setSystemUiVisibility(android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
            | android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | android.view.View.SYSTEM_UI_FLAG_FULLSCREEN
            | android.view.View.SYSTEM_UI_FLAG_LAYOUT_STABLE | android.view.View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
            | android.view.View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
    }

    // Out of sight, the game waits (the host stops its clocks); in multi-window it plays on while visible.
    @Override
    protected void onStart() {
        super.onStart();
        if (!mBrokenLibraries) {
            nativeSetVisible(true);
            soundFocus.start();
            started = true;
            reportDeviceSensors();
            syncPhoneMotion();
            padSensors.start();
            gameModeHandler.removeCallbacks(gameModePoll);
            gameModeHandler.postDelayed(gameModePoll, 1000);
        }
    }

    // The phone's own sensors are the touch controls' remote: read while the game is in sight and the touch controls are
    // the way it is played (Phone, or Auto with no controller in hand). While a controller is, only with "Use device
    // motion with controller" (off by default: a hand moving the phone beside a USB-C pad would shake Mario's spin) and
    // only for a controller with no gyroscope of its own; libmain.so says when.
    private void syncPhoneMotion() {
        final int wanted = started ? nativeDeviceMotionWanted() : 0;
        final int listen = DeviceMotion.listen(started, controlsWanted, wanted);
        if (listen != motionListened && sensorManager() != null) {
            DeviceMotion.change(motionListened, listen, motionSensors);
        }
        motionListened = listen;
        showRecentre(listen == DeviceMotion.TOUCH_AIM);
    }

    // The button that puts the gyro pointer back in the middle, shown while the phone's own gyroscope aims: a tap on the
    // picture presses A, so no tap can do it.
    private void showRecentre(boolean aiming) {
        if (recentre == null) {
            if (!aiming || mLayout == null) {
                return;
            }
            final float density = getResources().getDisplayMetrics().density;
            recentre = new android.widget.TextView(this);
            recentre.setText("\u25ce");
            recentre.setTextSize(30);
            recentre.setTextColor(0xCCFFFFFF);
            recentre.setGravity(android.view.Gravity.CENTER);
            recentre.setContentDescription(getString(R.string.TouchRecenter));
            final android.graphics.drawable.GradientDrawable circle = new android.graphics.drawable.GradientDrawable();
            circle.setShape(android.graphics.drawable.GradientDrawable.OVAL);
            circle.setColor(0x66000000);
            recentre.setBackground(circle);
            recentre.setOnClickListener(view -> nativeRecentre());
            final android.widget.RelativeLayout.LayoutParams place =
                new android.widget.RelativeLayout.LayoutParams(Math.round(56 * density), Math.round(56 * density));
            place.leftMargin = Math.round(56 * density);
            place.topMargin = Math.round(12 * density);
            mLayout.addView(recentre, place);
        }
        recentre.setVisibility(aiming ? android.view.View.VISIBLE : android.view.View.GONE);
    }

    // Called by libmain.so (host_window_sdl.cpp, on SDL's thread): a controller began or stopped wanting the sensors.
    public void deviceMotionChanged() {
        runOnUiThread(this::syncPhoneMotion);
    }

    private SensorManager sensorManager() {
        if (sensors == null) {
            sensors = (SensorManager) getSystemService(Context.SENSOR_SERVICE);
        }
        return sensors;
    }

    private void reportBuiltInPads() {
        final int[] all = InputDevice.getDeviceIds();
        final int[] ids = new int[all.length];
        final boolean[] builtIn = new boolean[all.length];
        int count = 0;
        for (int id : all) {
            final InputDevice device = InputDevice.getDevice(id);
            if (!isController(device)) {
                continue;
            }
            ids[count] = device.getVendorId() << 16 | device.getProductId();
            builtIn[count++] = DeviceMotion.builtIn(android.os.Build.VERSION.SDK_INT, device.isVirtual(),
                    android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.Q && device.isExternal(), device.getSources());
        }
        nativeBuiltInPads(DeviceMotion.builtInIds(Arrays.copyOf(ids, count), Arrays.copyOf(builtIn, count)));
    }

    private void reportDeviceSensors() {
        final SensorManager manager = sensorManager();
        nativeDeviceSensors(manager != null && manager.getDefaultSensor(Sensor.TYPE_GYROSCOPE) != null,
            manager != null && manager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER) != null);
    }

    // The phone's own sensors: tilt for the sections the game steers by tilting, a shake for the spin, and, for a
    // controller, the pointer.
    private final DeviceMotion.Sensors motionSensors = new DeviceMotion.Sensors() {
        @Override
        public void stop() {
            sensors.unregisterListener(GameActivity.this);
        }

        @Override
        public void start(int period) {
            final Sensor accelerometer = sensors.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
            final Sensor gyroscope = sensors.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
            if (accelerometer != null) {
                sensors.registerListener(GameActivity.this, accelerometer, period);
            }
            if (gyroscope != null) {
                sensors.registerListener(GameActivity.this, gyroscope, period);
            }
        }
    };

    @Override
    public void onSensorChanged(SensorEvent event) {
        final Display display = windowDisplay();
        DeviceMotion.screenAxes(display != null ? display.getRotation() : Surface.ROTATION_0, event.values[0],
            event.values[1], event.values[2], screenSample);
        final float x = screenSample[0];
        final float y = screenSample[1];
        final float z = screenSample[2];
        if (motionListened == DeviceMotion.CONTROLLER) {
            nativeDeviceMotion(event.sensor.getType(), event.timestamp, x, y, z);
        } else if (event.sensor.getType() == Sensor.TYPE_GYROSCOPE) {
            phoneGyro[0] = x;
            phoneGyro[1] = y;
            phoneGyro[2] = z;
            // Aiming: each turn as it comes, by the gyroscope's own times.
            if (motionListened == DeviceMotion.TOUCH_AIM) {
                nativePhoneMotion(phoneAccel[0], phoneAccel[1], phoneAccel[2], x, y, z, event.timestamp);
            }
        } else {
            phoneAccel[0] = x;
            phoneAccel[1] = y;
            phoneAccel[2] = z;
            if (motionListened == DeviceMotion.TOUCH) {
                nativePhoneMotion(x, y, z, phoneGyro[0], phoneGyro[1], phoneGyro[2], event.timestamp);
            }
        }
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {
    }

    @Override
    protected void onStop() {
        if (!mBrokenLibraries) {
            gameModeHandler.removeCallbacks(gameModePoll);
            started = false;
            syncPhoneMotion();
            padSensors.stop();
            nativeSetVisible(false);
            soundFocus.stop();
            reportGameState(false);
        }
        super.onStop();
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        // Another density (an external display, a desktop mode): its touch slop.
        if (!mBrokenLibraries) {
            nativeTouchSlop(ViewConfiguration.get(this).getScaledTouchSlop());
        }
    }

    @Override
    protected void onDestroy() {
        if (!mBrokenLibraries) {
            getSystemService(DisplayManager.class).unregisterDisplayListener(displayListener);
            getSystemService(InputManager.class).unregisterInputDeviceListener(inputDeviceListener);
        }
        super.onDestroy();
        // One game per process: the native game cannot start twice in it.
        if (isFinishing()) {
            Process.killProcess(Process.myPid());
        }
    }

    // Called by libmain.so (host_window_sdl.cpp, on SDL's thread).
    public void menuOpened() {
        runOnUiThread(() -> {
            menuOpen = true;
            applyControlsVisibility();
        });
    }

    // Keyboards and mice that are really attached: not the phone's own buttons, not the screen's virtual keyboard.
    private void reportInputDevices() {
        boolean keyboard = false;
        boolean mouse = false;
        for (int id : InputDevice.getDeviceIds()) {
            final InputDevice device = InputDevice.getDevice(id);
            // InputDevice.isExternal is API 29: below it every device that is not virtual counts (a phone's own
            // buttons are neither an alphabetic keyboard nor a mouse).
            if (device == null || device.isVirtual() || (android.os.Build.VERSION.SDK_INT >= 29 && !device.isExternal())) {
                continue;
            }
            keyboard |= device.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC;
            mouse |= (device.getSources() & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE;
        }
        nativeInputDevices(keyboard, mouse);
    }

    // What the input mode says of the on-screen controls: Phone always, Auto while no controller is in hand, others never.
    private void applyInputMode() {
        final int mode = nativeInputMode();
        controlsWanted = mode == INPUT_PHONE || (mode == INPUT_AUTO && !controllerConnected() && !realWiimote);
        applyControlsVisibility();
    }

    // Called by libmain.so: the player took up a real Wii Remote, or let it go (on its input thread).
    public void realWiimoteTaken() {
        runOnUiThread(() -> {
            realWiimote = true;
            hideControlsForController();
        });
    }

    public void realWiimoteLetGo() {
        runOnUiThread(() -> {
            realWiimote = false;
            applyInputMode();
        });
    }

    // Called by libmain.so when the player changes the input mode (on SDL's thread).
    public void inputModeChanged() {
        runOnUiThread(this::applyInputMode);
    }

    // Called by libmain.so: CONTROLS' Arrange (on SDL's thread). The game's settings window shows the editor's words
    // and its Save, Reset and Cancel until nativeArrangingDone.
    public void arrangeControls() {
        runOnUiThread(() -> {
            if (controls != null) {
                controls.startArranging();
            } else {
                nativeArrangingDone();
            }
        });
    }

    // Called by libmain.so: the editor's answers in the game's window (on SDL's thread).
    public void saveArrangedControls() {
        runOnUiThread(() -> {
            if (controls != null && controls.isArranging()) {
                controls.finishArranging(true);
            }
        });
    }

    public void cancelArrangedControls() {
        runOnUiThread(() -> {
            if (controls != null && controls.isArranging()) {
                controls.finishArranging(false);
            }
        });
    }

    public void resetArrangedControls() {
        runOnUiThread(() -> {
            if (controls != null && controls.isArranging()) {
                controls.resetArranged();
            }
        });
    }

    // Called by libmain.so: CONTROLS' on-screen control rows, applied (on SDL's thread).
    public void touchSettingsChanged() {
        final int size = nativeTouchWanted(0);
        final int opacity = nativeTouchWanted(1);
        final boolean vibration = nativeTouchWanted(2) != 0;
        runOnUiThread(() -> {
            if (controls != null) {
                controls.applySettings(size, opacity, vibration);
            }
        });
    }

    // Called by libmain.so: CONTROLS' BUTTON PLACES reset, applied (on SDL's thread).
    public void resetControlPlaces() {
        runOnUiThread(() -> {
            if (controls != null) {
                controls.resetPlaces();
            }
        });
    }

    // Called by libmain.so: the settings' Import, Miis (kind 0), mods and texture packs (1) or a save (2), on SDL's
    // thread. The chosen documents are copied where the game reads them by path, then handed over (nativeFilesPicked)
    // with the count of those that could not be copied; none when the picker is cancelled or cannot open.
    public void pickFiles(int kind) {
        runOnUiThread(() -> {
            pickKind = kind;
            pickWaiting = true;
            final Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("*/*");
            intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, kind != 2);
            try {
                startActivityForResult(intent, PICK_FILES_REQUEST);
            } catch (android.content.ActivityNotFoundException e) {
                Log.e(TAG, "no document picker", e);
                pickWaiting = false;
                nativeFilesPicked(new byte[0][], 0, false);
            }
        });
    }

    // Called by libmain.so: the settings' Export, on SDL's thread. The player creates a document (the system's own
    // dialog, under the file's name) and the file the game made is copied into it; nativeCopySaved answers 0 saved,
    // 1 cancelled, 2 failed.
    public void saveCopy() {
        runOnUiThread(() -> {
            final byte[] path = nativeSaveCopyFile();
            saveCopyFile = path == null || path.length == 0
                ? null : new File(new String(path, java.nio.charset.StandardCharsets.UTF_8));
            if (saveCopyFile == null || !saveCopyFile.isFile()) {
                nativeCopySaved(2);
                return;
            }
            final Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            // A modpack is no zip to a document app (it would add ".zip"): MODQA-044.
            intent.setType(saveCopyFile.getName().endsWith(".lumas") ? "application/octet-stream" : "application/zip");
            intent.putExtra(Intent.EXTRA_TITLE, saveCopyFile.getName());
            try {
                startActivityForResult(intent, SAVE_COPY_REQUEST);
            } catch (android.content.ActivityNotFoundException e) {
                Log.e(TAG, "no document creator", e);
                nativeCopySaved(2);
            }
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == SAVE_COPY_REQUEST) {
            final File file = saveCopyFile;
            saveCopyFile = null;
            if (file == null && resultCode == RESULT_OK && data != null && data.getData() != null) {
                // Made by a game this process no longer runs: the empty document it would have filled goes.
                Log.w(TAG, "an export's answer came to a game that did not ask for it: its document is removed");
                try {
                    android.provider.DocumentsContract.deleteDocument(getContentResolver(), data.getData());
                } catch (Exception e) {
                    Log.w(TAG, "the unwritten export could not be removed", e);
                }
                return;
            }
            if (resultCode != RESULT_OK || data == null || data.getData() == null || file == null) {
                nativeCopySaved(1);
                return;
            }
            final android.net.Uri uri = data.getData();
            new Thread(() -> {
                int result = 0;
                try (InputStream from = new java.io.FileInputStream(file);
                     OutputStream to = getContentResolver().openOutputStream(uri, "wt")) {
                    if (to == null) {
                        result = 2;
                    } else {
                        final byte[] buffer = new byte[1 << 16];
                        for (int read; (read = from.read(buffer)) >= 0; ) {
                            to.write(buffer, 0, read);
                        }
                    }
                } catch (Exception e) {
                    Log.e(TAG, "the export could not be written", e);
                    result = 2;
                }
                if (result != 0) {
                    try {
                        android.provider.DocumentsContract.deleteDocument(getContentResolver(), uri);
                    } catch (Exception e) {
                        Log.w(TAG, "the unwritten export could not be removed", e);
                    }
                }
                nativeCopySaved(result);
            }, "Nebula Save Copy").start();
            return;
        }
        if (requestCode != PICK_FILES_REQUEST) {
            super.onActivityResult(requestCode, resultCode, data);
            return;
        }
        if (!pickWaiting) {
            Log.w(TAG, "a picker's answer came to a game that did not ask for it: dropped");
            return;
        }
        pickWaiting = false;
        final java.util.ArrayList<android.net.Uri> uris = new java.util.ArrayList<>();
        if (resultCode == RESULT_OK && data != null) {
            if (data.getClipData() != null) {
                for (int i = 0; i < data.getClipData().getItemCount(); ++i) {
                    uris.add(data.getClipData().getItemAt(i).getUri());
                }
            } else if (data.getData() != null) {
                uris.add(data.getData());
            }
        }
        final File folder = new File(pickedFolder(), pickKind == 0 ? "miis" : pickKind == 2 ? "saves" : "mods");
        // Copied off the UI thread: a texture pack can be large.
        new Thread(() -> {
            deleteTree(folder);
            final java.util.ArrayList<byte[]> paths = new java.util.ArrayList<>();
            final boolean[] noRoom = {false};
            int failed = 0;
            for (int i = 0; i < uris.size(); ++i) {
                final File copy = copyDocument(uris.get(i), new File(folder, Integer.toString(i)), noRoom);
                if (copy != null) {
                    paths.add(copy.getPath().getBytes(java.nio.charset.StandardCharsets.UTF_8));
                } else {
                    failed++;
                }
            }
            nativeFilesPicked(paths.toArray(new byte[0][]), failed, noRoom[0]);
        }, "Nebula Picked Files").start();
    }

    private File pickedFolder() {
        return new File(nativeData(), ".picked");
    }

    // A document into `folder` under its own name; null when it cannot be read or written.
    // A chosen document copied into `folder`, or null when it cannot be; noRoom[0] set when the device was full.
    private File copyDocument(android.net.Uri uri, File folder, boolean[] noRoom) {
        String name = null;
        try (android.database.Cursor cursor = getContentResolver().query(uri,
                new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst() && !cursor.isNull(0)) {
                name = cursor.getString(0);
            }
        } catch (Exception e) {
            Log.w(TAG, "no name for a picked file", e);
        }
        name = name == null ? "" : name.replaceAll("[/\\\\:*?\"<>|]", "_").trim();
        if (name.isEmpty()) {
            name = "file";
        }
        if (!folder.mkdirs() && !folder.isDirectory()) {
            return null;
        }
        final File copy = new File(folder, name);
        try (InputStream from = getContentResolver().openInputStream(uri);
             OutputStream to = new FileOutputStream(copy)) {
            if (from == null) {
                return null;
            }
            final byte[] buffer = new byte[1 << 20];
            for (int read; (read = from.read(buffer)) >= 0; ) {
                to.write(buffer, 0, read);
            }
        } catch (Exception e) {
            Log.e(TAG, "a picked file could not be copied", e);
            if (GameSwap.isNoSpace(e)) {
                noRoom[0] = true;
            }
            copy.delete();
            return null;
        }
        return copy;
    }

    private static void deleteTree(File file) {
        final File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteTree(child);
            }
        }
        file.delete();
    }

    // Called by libmain.so (host_window.h Restart, on SDL's thread): the game starts again, straight back into the game, as
    // `kind` asks: 1 a normal start, 2 one that records diagnostics.
    public void restartGame(int kind) {
        runOnUiThread(() -> {
            if (kind == 2) {
                GameFiles.setRecordNextRun(this, true);
            }
            restartThroughLauncher();
        });
    }

    // One game per process: the launcher's process (RestartActivity) starts the new game in this task once this process
    // has ended, as Play does, so the launcher stays under it and watches the new run (P-020, P-099). Does not return.
    private void restartThroughLauncher() {
        startActivity(new Intent(this, RestartActivity.class)
            .putExtra(RestartActivity.EXTRA_PID, Process.myPid())
            .putExtra(RestartActivity.EXTRA_GAME, new Intent(getIntent())));
        overridePendingTransition(0, 0);
        finish();
        Process.killProcess(Process.myPid());
    }

    // Called by libmain.so (host_window_sdl.cpp, on SDL's thread).
    public void menuContextChanged() {
        runOnUiThread(() -> {
            if (controls != null) {
                controls.syncMenuContext();
            }
        });
    }

    // Called by libmain.so (host_window_sdl.cpp, on SDL's thread).
    public void menuClosed() {
        runOnUiThread(() -> {
            menuOpen = false;
            applyControlsVisibility();
        });
    }

    private void applyControlsVisibility() {
        if (controls != null) {
            controls.setControlsShown(controlsWanted && !menuOpen);
        }
        syncPhoneMotion();
    }

    private void revealControls() {
        final int mode = nativeInputMode();
        if (mode == INPUT_AUTO && !controlsWanted) {
            controlsWanted = true;
            applyControlsVisibility();
        }
        // Controller or a Wii Remote mode with nothing in hand: the finger asks for the touch controls, as the lost
        // controller's message says (the game applies and saves it, then inputModeChanged shows them).
        if ((mode == INPUT_CONTROLLER || mode == INPUT_REAL_WIIMOTE || mode == INPUT_WIIMOTE_MOTION)
                && !controllerConnected() && !realWiimote) {
            nativeUseTouchControls();
        }
    }

    private void hideControlsForController() {
        if (controlsWanted) {
            controlsWanted = false;
            applyControlsVisibility();
        }
    }

    private static boolean isController(InputDevice device) {
        if (device == null || device.isVirtual()) {
            return false;
        }
        final int sources = device.getSources();
        return (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private static boolean controllerConnected() {
        for (int id : InputDevice.getDeviceIds()) {
            if (isController(InputDevice.getDevice(id))) {
                return true;
            }
        }
        return false;
    }

    private static boolean fromController(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (source & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (controls != null && controls.isArranging() && event.getKeyCode() == KeyEvent.KEYCODE_BACK) {
            // Back is the phone's own Cancel; a keyboard's and a controller's keys reach the editor's window in the game.
            if (event.getAction() == KeyEvent.ACTION_UP) {
                controls.finishArranging(false);
            }
            return true;
        }
        if (fromController(event.getSource()) && nativeInputMode() == INPUT_AUTO) {
            hideControlsForController();
        }
        return super.dispatchKeyEvent(event);
    }

    // One layer: SDL's SurfaceView is not shown, so it can hold no focus; the content view takes its place for the input that
    // goes to the focused view: keys, controller motion and captured pointer motion go to SDL's own handlers as the
    // SurfaceView sent them (SDL captures the pointer on the content view already), and so do a mouse's presses, which the
    // touch controls pass on.
    private void takeSurfaceInput() {
        mLayout.setFocusable(true);
        mLayout.setFocusableInTouchMode(true);
        mLayout.setOnKeyListener(mSurface);
        mLayout.setOnTouchListener(mSurface);
        mLayout.setOnGenericMotionListener(SDLActivity.getMotionListener());
        mLayout.setOnCapturedPointerListener((view, event) -> mSurface.onCapturedPointerEvent(event));
        mLayout.requestFocus();
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (fromController(event.getSource()) && nativeInputMode() == INPUT_AUTO) {
            hideControlsForController();
        }
        return super.dispatchGenericMotionEvent(event);
    }

    /** SDL's surface, telling the renderer when it goes and comes back (host_window.h's surface withdrawal). */
    static final class GameSurface extends SDLSurface {
        GameSurface(Context context) {
            super(context);
        }

        // SDL's safe area holds the strips the system keeps for its gestures too; the game's corner displays keep clear of the
        // cutouts alone (ui/safe_area.h corner_insets), so it is told where those stand.
        @Override
        public WindowInsets onApplyWindowInsets(android.view.View view, WindowInsets insets) {
            if (android.os.Build.VERSION.SDK_INT >= 28) {
                final android.view.DisplayCutout cutout = insets.getDisplayCutout();
                final java.util.List<android.graphics.Rect> holes = cutout != null ? cutout.getBoundingRects() : new ArrayList<>();
                final int[] sides = new int[holes.size() * 4];
                for (int i = 0; i < holes.size(); ++i) {
                    final android.graphics.Rect hole = holes.get(i);
                    sides[i * 4] = hole.left;
                    sides[i * 4 + 1] = hole.top;
                    sides[i * 4 + 2] = hole.right;
                    sides[i * 4 + 3] = hole.bottom;
                }
                nativeCutouts(sides);
            }
            return super.onApplyWindowInsets(view, insets);
        }

        // The activity window's own surface once the game took it (one layer), else null: then SDL's own.
        private volatile SurfaceHolder windowHolder;

        /**
         * The game's pictures go into the activity window's own surface (Window.takeSurface: the window's views are no longer
         * drawn, input still reaches them), and this SurfaceView, kept INVISIBLE, makes no surface of its own: one layer of
         * ours for SurfaceFlinger, not a window above a SurfaceView (G10.12). The touch controls are drawn into the game's
         * frame (TouchControlsView.drawIntoFrame); keys and controller motion reach SDL through the activity.
         */
        void takeWindowSurface(android.app.Activity activity) {
            setVisibility(android.view.View.INVISIBLE);
            activity.getWindow().setFormat(android.graphics.PixelFormat.OPAQUE);
            activity.getWindow().takeSurface(new SurfaceHolder.Callback2() {
                @Override
                public void surfaceCreated(SurfaceHolder holder) {
                    windowHolder = holder;
                    GameSurface.this.surfaceCreated(holder);
                }

                @Override
                public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
                    windowHolder = holder;
                    GameSurface.this.surfaceChanged(holder, format, width, height);
                }

                @Override
                public void surfaceDestroyed(SurfaceHolder holder) {
                    GameSurface.this.surfaceDestroyed(holder);
                    windowHolder = null;
                }

                @Override
                public void surfaceRedrawNeeded(SurfaceHolder holder) {}
            });
            Log.i(TAG, "one layer: the game draws into the window's own surface");
        }

        @Override
        protected Surface getNativeSurface() {
            final SurfaceHolder holder = windowHolder;
            return holder != null ? holder.getSurface() : super.getNativeSurface();
        }

        @Override
        public void surfaceDestroyed(SurfaceHolder holder) {
            nativeSurfaceWithdrawn();
            super.surfaceDestroyed(holder);
        }

        @Override
        public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
            super.surfaceChanged(holder, format, width, height);
            if (mIsSurfaceReady) {
                nativeSurfaceReturned();
            }
        }
    }
}
