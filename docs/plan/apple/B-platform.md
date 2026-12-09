# B — Apple platform audit and overhaul plan (everything except renderer internals)

Base: `origin/apple/track-b-100pct` at `743ef0fce`. Audit done 2026-12-06 by an Opus auditor plus three read-only
sub-auditors. Every finding is tagged:

- **[RUN]**: verified by running (Simulator, lldb or the built app). The evidence is quoted.
- **[READ]**: read in the source only. The implementer must confirm it before relying on it.

Scripts used (all in `/private/tmp/claude-294054/s/352689132164/scratchpad/`): `probe_touch.sh` with `probe.lldb`
(launch the Simulator app, attach lldb, dump the scene's windows and `recursiveDescription`, read the touch view's
ivars), and `probe2.sh` (launch with `--wait-for-debugger`, break on `UIKit_Metal_CreateView`, `touch_attach` and
`-[SDL_uikitview setSDLWindow:]`). They hold `gpu.lock` and shut the Simulator down. Reuse them for acceptance runs.

## 0. Which host each Apple target ships (this decides which file to change)

| Target | Host | Window / input | Sound | Evidence |
|---|---|---|---|---|
| macOS app (arm64, x86_64, universal) | native AppKit host, CMake target `nebula_native` (no SDL) | `platform/apple/host_window_apple.mm` | `platform/apple/audio_device_apple.mm` (Core Audio DefaultOutput AudioUnit) | `platform/apple/metal.cmake:163-183`, `build_macos.sh:111,138` [READ] |
| macOS `nebula_metal` | SDL host | development build only | — | `metal.cmake:135` [READ] |
| iOS / iPadOS app | SDL host, target `nebula_metal` | `platform/sdl/host_window_sdl.cpp` + `platform/ios/ios_host.mm`, `ios_setup.mm`, `ios_touch.mm` | `platform/sdl/audio_device_sdl.cpp` on SDL's Core Audio backend (AudioQueue) | `metal.cmake:134-161`, `build_ios.sh:98,106` [READ] |

So **Mac fixes go to `platform/apple/*`; iOS fixes go to `platform/sdl/*` (iOS `#if` branches) and `platform/ios/*`.**
The iOS branch inside `audio_device_apple.mm` (RemoteIO, lines 62-68, 82, 194-216) is dead code: no shipping
target builds it [READ].

The iOS threading model [RUN, lldb backtrace of thread 1]: `SDL_RunApp → UIApplicationMain → … → __NSFireDelayedPerform
→ -[SDLUIKitSceneDelegate postFinishLaunch] → SDL_main`. The whole game host (`SDL_main`, `RenderCore::initialize`,
`open_game_window`, `metal_layer`) runs **on the main thread, inside a run-loop timer callback**. UIKit (drawing,
`dispatch_async(main)`, touches, timers) runs only while `galaxy::sdl::pump_events` is inside
`SDL_WaitEventTimeoutNS`/`SDL_PumpEvents`. Any main-thread UIKit work therefore costs the game's SDL thread directly.

---

## 1. iOS touch overlay — status: **broken** in the committed code (`1a0439e3d`); the uncommitted keeper hack draws

### 1.1 Root cause [RUN]

The overlay is added to a view that SDL removes from the window a moment later.

1. `open_game_window` (`platform/sdl/host_window_sdl.cpp:2593`) calls `SDL_CreateWindow`. SDL's
   `UIKit_CreateWindow` makes an `SDL_uikitview` and calls `-[SDL_uikitview setSDLWindow:]`, which makes that view the
   view controller's view.
2. `host_window_sdl.cpp:2605` calls `galaxy::ios::touch_attach`, which adds `NebulaTouchView` as a subview of
   `uikit.rootViewController.view`, that is, of that first `SDL_uikitview` (`platform/ios/ios_touch.mm:975-990`).
3. `RendererMtl::configure_layer` (`runtime/src/render/mtl/renderer_mtl.mm:346`) calls `host_window::metal_layer`
   (`host_window_sdl.cpp:3125-3130`), which calls `SDL_Metal_CreateView`. SDL's `UIKit_Metal_CreateView`
   (`SDL3-3.4.18/src/video/uikit/SDL_uikitmetalview.m:108-115`) makes an `SDL_uikitmetalview` and calls
   `setSDLWindow:` on it. That does `[data.viewcontroller.view removeFromSuperview]; data.viewcontroller.view = self;
   data.uiwindow.rootViewController = nil; data.uiwindow.rootViewController = data.viewcontroller;`
   (`SDL_uikitview.m:155-170`).

   The first `SDL_uikitview` leaves the window, and `NebulaTouchView` goes with it. A view with no window never gets
   `drawRect:`. The `rootViewController = nil / = vc` pair is also what logs "Unbalanced calls to begin/end appearance
   transitions". That message is SDL's own and harmless; it is not the cause.

The order was proven with `probe2.sh` (breakpoints, all on the main thread `com.apple.main-thread`):

```
-[SDL_uikitview setSDLWindow:]   ← UIKit_CreateWindow ← SDL_CreateWindow ← open_game_window ← RendererMtl::initialize
galaxy::ios::touch_attach        ← open_game_window ← RendererMtl::initialize
UIKit_Metal_CreateView           ← host_window::metal_layer ← RendererMtl::configure_layer ← RendererMtl::initialize
-[SDL_uikitview setSDLWindow:]   ← UIKit_Metal_CreateView        (the swap that orphans the overlay)
```

The hierarchy afterwards (`probe_touch.sh`, app from the keeper attempt, iPhone 17 Pro Simulator, title screen):

```
UIWindow (0 0; 402 874)
 | UITransitionView
 |  | UIDropShadowView
 |  |  | SDL_uikitmetalview (layer = CAMetalLayer)            ← the view controller's view now
 |  |  |  | SDLUITextField (hidden)
 |  |  |  | NebulaTouchView (0 0; 402 874; opaque = NO)      ← only because the 0.5 s keeper re-parented it
_shown = 1, _pointerScreen = 0, _opacity = 0.6
```

The log of that run contains `[ios] touch controls drawn at 402x874 points`. The screenshot
(`scratchpad/probe_shot.png`) shows the HOME control in the top-right corner over the title screen. So the
re-parented view does draw. The original suspects are ruled out: `_shown` is true, the frame is not zero, the view is
not hidden, and the view's window is the scene's only window. The CAMetalLayer does not cover a subview, and timers do
fire (SDL pumps the default run-loop mode).

"Input works" in the earlier reports came from `NEBULA_IOS_TEST_PAD touch-a`. That calls
`-[NebulaTouchView testPress:]` directly (`ios_touch.mm:1037-1076`) and bypasses UIKit hit-testing. In the
committed build a real finger never reaches the overlay; it lands on SDL's Metal view as an SDL finger event.

### 1.2 Second structural problem: drawing [READ, plus arithmetic]

`drawRect:` repaints the whole full-screen view on the CPU: a 1206×2622 backing store, about 12.6 MB, on an
iPhone 17 Pro. It repaints on every `setNeedsDisplay`, and `-publish:` calls that on every stick movement
(`ios_touch.mm:655-668`), so up to 120 times a second while a thumb is on the stick. It runs on the main thread, which
is the game's SDL thread (§0). This is avoidable work in the input path. Android draws into a bitmap the renderer
composites (`TouchControlsView.java:439`); on iOS the right tool is Core Animation layers, which the render server
composites at no main-thread cost.

### 1.3 Design (the rewrite)

**Decision: keep a UIKit view, but put it in the right place at the right moment, and draw it with CALayers.**

Alternatives considered:

- **A separate overlay `UIWindow` above SDL's.** Rejected. It must forward status-bar, home-indicator, orientation and
  edge-gesture preferences to SDL's view controller. It must never become key, or it takes `SDLUITextField`'s
  keyboard and `UIPress` events. Worst, it would sit above modal presentations: `UIDocumentPickerViewController` for
  mod import and export, and SDL's message boxes are presented from SDL's root view controller inside SDL's window, so
  an overlay window would cover them and steal their touches.
- **`GCVirtualController`** (GameController, iOS 15+). Rejected. Its elements are a fixed gamepad set (thumbsticks,
  d-pad, A/B/X/Y, shoulders). It has no Wii Remote + Nunchuk layout (Spin, C, Z, 1, 2, −, HOME, +), no per-control
  dragging, no Android-matching look, and no edit mode. It would also make the game see a "controller", which breaks
  §2.

A subview of SDL's view controller's view sits below any modal presentation, rotates with it, and takes part in UIKit
hit-testing. A trackpad click that `hitTest:` refuses (`ios_touch.mm:470-476`) falls through to SDL's view as a mouse
click. The only defect was attaching it before SDL's final view existed.

### WP-B1 — iOS touch overlay rewrite

**Files (owner of all of these):** `platform/ios/ios_touch.h`, `platform/ios/ios_touch.mm`, and the iOS-only hunks of
`platform/sdl/host_window_sdl.cpp` (`metal_layer` at about :3125, `open_gamepad` at about :1155, and the block at
:1259-1330). No other package touches `host_window_sdl.cpp`.

Changes:

1. **Attachment.**
   - `touch_attach(sdl_window, host)` still creates the view and stores the host, but does **not** add it to any view.
   - Add `void touch_metal_view_made(void* metal_view);` to `ios_touch.h`. In `ios_touch.mm` it does: `UIView* parent =
     (__bridge UIView*)metal_view; g_view.frame = parent.bounds; [parent addSubview:g_view];`. Call it from
     `host_window_sdl.cpp` `metal_layer()` immediately after `SDL_Metal_CreateView` succeeds, inside
     `#if TARGET_OS_IPHONE`. That code runs on the main thread [RUN]. `SDL_MetalView` is the `SDL_uikitmetalview*`,
     which is the view controller's view from then on [RUN].
   - Delete: the `zPosition = 1000` line, the `dispatch_async bringSubviewToFront`, the `bringSubviewToFront` in
     `layoutSubviews` (`ios_touch.mm:197-199`), and the 0.5 s `NSTimer` keeper from the uncommitted attempt. None of
     them belongs in the final code.
   - Override `-didMoveToWindow`. Log `[ios] touch controls in the window (%gx%g points)` when `self.window != nil`.
     Log `[ios] touch controls LEFT the window` when it becomes nil while `g_view == self`; that would mean SDL swapped
     views again, and the log makes it visible.
   - Fix the wrong comment at `ios_touch.mm:984-985` ("The renderer adds SDL's Metal view to the same view").
2. **Drawing: CALayers, no `drawRect:`.**
   - Delete `drawRect:` and `contentMode = UIViewContentModeRedraw`.
   - Build a layer tree once in `initWithFrame:`. Each button is a `CAShapeLayer` circle (fill and stroke) with its
     label. The label is a `CATextLayer` with `contentsScale = window.screen.scale` and the bold system font. Spin and
     HOME are `CAShapeLayer` glyphs with the paths in `drawSpinX`/`drawHomeX`.
   - The d-pad is a `CAShapeLayer` cross plus four arm-highlight `CALayer`s.
   - The stick is a rim `CAShapeLayer` plus a knob `CAShapeLayer`.
   - The arranging selection ring is one `CAShapeLayer`, hidden unless `_arranging && _selected >= 0`.
   - `-layoutControls` rebuilds the paths and positions; it only runs on a size, safe-area or layout change.
   - A new `-applyState` sets `hidden`, `fillColor`, `strokeColor` and the knob `position`. It is wrapped in
     `[CATransaction begin]; [CATransaction setDisableActions:YES]; … [CATransaction commit];` so nothing animates.
   - Every `setNeedsDisplay` call becomes `[self applyState]`.
   - Colours and alphas stay exactly as now: `alpha(v) = clamp(v * _opacity)`, `ink_color(dark, a)`. These match
     Android `TouchControlsView.java:1024-1075`; keep the constants.
   - Pointer screen: only the HOME layer is visible. Hidden (`!_shown`): the container layer is hidden.
3. **Haptics.** Call `[_feedback prepare]` in `touchesBegan` before `-down:` when `_haptics`, so the first impact has
   no latency. Keep `UIImpactFeedbackStyleLight`, which matches Android's `VIRTUAL_KEY`.
4. **Simulator pad.**
   - In `open_gamepad` (`host_window_sdl.cpp:1155`), under `#if TARGET_OS_SIMULATOR`, close and skip a pad that
     `simulator_pad()` matches, and log `[ios] the Simulator's own "Gamepad" left closed`. Move `simulator_pad` above
     `open_gamepad`, or forward-declare it.
   - Today the pad is only filtered for showing the controls. It is still sampled as a connected pad
     (`host_window_sdl.cpp:1095-1104`), so the game treats the Simulator as "controller in hand": no phone motion, and
     controller pointer rules [READ].
   - The test pad (`NEBULA_IOS_TEST_PAD`'s SDL virtual gamepad) has a different VID/PID and is unaffected.
5. **A real-delivery test hook, inside `touch_test_press`.** `ios_host.mm` belongs to WP-B3; it already forwards
   `touch-<name>` here.
   - `"hit-<control>"`: compute the control's centre in window coordinates, call `[self.window hitTest:p withEvent:nil]`,
     and log `[ios] test hit <control>: <class of hit view>`. Passing means `NebulaTouchView`. This proves UIKit would
     deliver a real finger there.
   - `"arrange"` / `"arrange-done"`: call `startArranging` / `finishArranging:NO`, which show every control.
   - The hooks are available only when `NEBULA_IOS_TEST_PAD` is set.
6. **Android parity.** These already match and must stay unchanged; re-check them against `TouchControlsView.java`:
   - the layout constants (`ios_touch.mm:232-327`)
   - the per-screen-shape layout key and the `"size;i,x,y;…"` storage under `NSUserDefaults["touch_layouts"]`
   - opacity default 0.6, range 0.2-1.0
   - size range 0.4-2.0 (NaN is automatic)
   - HOME moving to the corner on pointer screens
   - the Z quick-slide
   - the floating stick

   The settings rows are present on iOS [READ]: CONTROLS → device "phone" → ARRANGE, SIZE, OPACITY, VIBRATION and
   RESET PLACES (`runtime/src/ui/native_settings.cpp:884-893`). `touch_controls_present()` returns true on iOS
   (`host_window_sdl.cpp:3423`). With `NEBULA_SETTINGS_PHONE` (`native_settings.cpp:37`) the input mode list includes
   Phone. No settings change is needed.

**Acceptance** (each one a screenshot plus log lines; run with `probe_touch.sh`-style scripts and a fresh build):

- (a) iPhone portrait title: log has `[ios] touch controls in the window (402x874 points)` and no `LEFT the window`.
  The screenshot shows HOME in the top-right corner.
- (b) `NEBULA_IOS_TEST_PAD="6:touch-arrange"`, screenshot at 10 s: all ten buttons, the d-pad and the stick are drawn,
  laid out as Android's portrait layout.
- (c) `NEBULA_IOS_ORIENTATION=landscape-left` with the same steps: the landscape layout.
- (d) `NEBULA_IOS_TEST_PAD="6:touch-hit-a,6:touch-hit-home"`: log `[ios] test hit a: NebulaTouchView`.
- (e) lldb `recursiveDescription` shows `NebulaTouchView` as the last subview of `SDL_uikitmetalview` and no
  `drawRect`-backed contents (its layer has sublayers, `contents == nil`).
- (f) No `[ios] controller "Gamepad"` slot opened in the Simulator: log `the Simulator's own "Gamepad" left closed`.
- (g) iPad Pro 13 landscape: same as (b).
- (h) Instruments is not required. With `NEBULA_IOS_TEST_PAD` holding the stick there must be no `drawRect` on the
  main thread: a `thread backtrace 1` sample during stick movement shows no `CGContext` frames.

**Depends on:** nothing. **Blocks:** WP-B2's Simulator acceptance.

---

## 2. Prompts on a touch-only device — status: **partial** (the same on Android) [READ]

Chain:

- `StarPointerGuidance::checkRequest1P` (`native/petari/src/Game/Screen/StarPointerGuidance.cpp:143-146`) shows
  "Move the pointer to select." when three things hold: the pointer is off screen, the game's own pad-driven menu
  highlight is not active, and the host's touch-pointer state is below 2.
- That state comes from `platform/sdl/native_game_host_sdl.cpp:640-648`. It is 2 or 3 only when
  `result.pointer_owner == PointerSource::Mouse` (the finger); on iOS it must also not be a real mouse.
- The owner starts as **none** and stays with whichever source moved last (`runtime/src/pointer_control.cpp:8-40`,
  `live_controls_engine.cpp:531-533`).
- The on-screen controls' show/hide (`ios_touch_input_mode_changed`, `touch_shown`) does not affect prompts.

| Case | Now | Wanted |
|---|---|---|
| No controller, before the first finger on the picture (title started with the on-screen A or +) | owner none, state 1, **prompt shows** | no prompt |
| No controller, after a finger on the picture | state 2 or 3, no prompt | ok |
| Controller connected | prompt when the stick or gyro owns the pointer | ok |
| Controller removed | owner stays stick or gyro, pointer off, **prompt shows** until the next touch | no prompt |
| iPad hardware keyboard or mouse | prompt (keys or mouse own the pointer) | ok |
| Simulator | the virtual "Gamepad" counts as a pad, so the game is in controller mode | fixed by WP-B1 item 4 |

### WP-B2 — touch-device pointer ownership

**Files:** `platform/sdl/native_game_host_sdl.cpp` only.

**Change.**
- At `:641-647`, on both the Android and iOS branches, compute `by_finger` like this:
  `(result.pointer_owner == Mouse && !state.mouse_pointer) || (no_pad && !state.mouse_pointer &&
  result.pointer_owner != Keys && !galaxy::host::real_wiimote_in_use())`.
- `no_pad` means no `state.pads[i].connected`. Check that `galaxy::host::real_wiimote_in_use()` is declared for this
  translation unit; it is used at `native/host/host_main.cpp:2984`.
- Keep Android's existing behaviour otherwise. This is shared SDL host code, so the Android build must still compile;
  only change logic, not Android files.

**Acceptance.**
- iPhone Simulator, after WP-B1. Log the value whenever `g_touch_pointer_state` changes, as
  `[input] touch pointer state N`. With no finger and no pad it must be 2 or 3 from the title onwards.
- Screenshot at the file-select screen (`NEBULA_IOS_TEST_PAD="8:touch-a"`): no "Move the pointer to select." frame.
- With `NEBULA_IOS_TEST_PAD="8:connect,14:remove"` the prompt may show between 8 and 14 s, and must be gone at 16 s.

**Depends on:** WP-B1 item 4, for the Simulator run only.

---

## 3. Controllers — iOS: **mostly complete**; macOS: **partial** [READ]

iOS (SDL):
- Hot-plug, slot reset, and families from `SDL_GetGamepadType` plus vendor work (`host_window_sdl.cpp:647-689,
  1155-1201, 2091-2111`).
- SDL's MFi backend maps Xbox, PS4/PS5, Switch Pro and Joy-Con (`SDL_mfijoystick.m:420-480`).
- The pointer can come from the gyro (`SDL_SetGamepadSensorEnabled`, `:1176-1179`), the DualShock/DualSense touchpad,
  or the right stick.
- Rumble goes `SDL_RumbleGamepad` → `IOS_JoystickRumble` → `CHHapticEngine` (`SDL_mfijoystick.m:1446-1467`).
- SDL sets the system-gesture state of controller buttons on iOS.
- Risk: SDL's haptic engine does not set `playsHapticsOnly`. The Mac host sets it deliberately so a DualSense rumble
  does not trigger a microphone prompt (`host_window_apple.mm:622-625`). Not verified on hardware; it would be a patch
  to deps, out of scope.

macOS (native GameController, `host_window_apple.mm`):
- Hot-plug (`:1156-1163`), families (`:318-340`), gyro (`:374-396`), touchpad (`:397-421`) and GCDeviceHaptics rumble
  (`:606-704`) are present.
- Gaps:
  - **C1:** `preferredSystemGestureState` is never set. The controller HOME button also opens Launchpad.
  - **C2:** `GCController.shouldMonitorBackgroundEvents` is never set. It defaults to NO from macOS 11.3, so there is
    no pad input when the app is not frontmost, unlike Windows.
  - **C3:** pads without `extendedGamepad` are dropped (`:529-531`); a single Joy-Con may be among them (not
    verified).
  - **C4:** the gyro is read once per pump instead of through `GCMotion.valueChangedHandler`.
- Real Wii Remote on the Mac: **missing**. `wii_remote_state` returns `{}` (`:2046-2049`), and `wiimote_hid.cpp` is
  built only for Android (`platform/sdl/CMakeLists.txt:324-327`).

These go into **WP-B5** (C1, C2, C4) and the optional **WP-B10** (Wii Remote).

---

## 4. Audio

### iOS (SDL Core Audio, AudioQueue)

| Topic | Status | Evidence |
|---|---|---|
| Sample rate | **broken** [RUN] | `audio_device_sdl.cpp:43` reads `SDL_GetAudioDeviceFormat(DEFAULT_PLAYBACK)` before the device is open. On iOS that is SDL's placeholder of 44100 (`SDL_sysaudio.h:43`). The run's log shows `jaudio rate=44100`. iPhone and iPad hardware runs at 48 kHz, so the system resamples. |
| Buffer and latency | partial [RUN: 1024-frame buffers] | `SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES` is unset, so it defaults to 1024 frames × 3 AudioQueue buffers, about 70 ms. `setPreferredIOBufferDuration` is never called. `queued_frames()` (`audio_device_sdl.cpp:135-138`) leaves out the queue and `AVAudioSession.outputLatency`, and Bluetooth adds 150-250 ms, so movie A/V sync drifts. |
| Category and silent switch | complete [READ] | The SoloAmbient hint is set before `SDL_Init` (`ios_host.mm:311`). SDL calls `setActive:YES` at open (`SDL_coreaudio.m:426-485`). |
| Microphone mods | **broken** [READ] | `runtime/src/luma_capture_apple.mm:256-260` switches to PlayAndRecord with MixWithOthers and never restores it. The silent switch is ignored from then on, and an SDL reopen would set SoloAmbient back with `setActive:NO` under a running capture. |
| Route change (headphones out) | partial [READ] | It presses HOME (`ios_host.mm:316-327`). It does nothing while a menu already holds input; the sound keeps playing aloud until then. |
| Interruption | partial [READ] | Nebula only logs it (`ios_host.mm:328-336`). SDL pauses and restarts the queue but ignores `ShouldResume`. A banner call leaves the app active, so the game runs on with no sound. |
| Media services reset | **missing** [READ] | Nobody observes `AVAudioSessionMediaServicesWereResetNotification`; the queue is dead until the app restarts. |
| Background | partial [RUN] | `set_paused` pauses only SDL's logical stream. The AudioQueue kept enqueueing about 43 buffers/s through 13 s in the background. The session is never deactivated with `NotifyOthersOnDeactivation`, so other apps' music does not resume. |

### macOS (`audio_device_apple.mm`, DefaultOutput AudioUnit)

- Following the default device is **complete**: the unit converts by itself, and the
  `kAudioHardwarePropertyDefaultOutputDevice` listener updates latency (`:171-191`) [READ].
- **Partial:**
  - There are no listeners on the current device's `kAudioDevicePropertyNominalSampleRate` or
    `kAudioDevicePropertyLatency`, for example AirPods switching to HFP.
  - There is no gain ramp on resume, so it clicks. The SDL host has `GainRamp` (`audio_device_sdl.cpp:140-146`).
  - It is stereo only, while the SDL host does up to 8 channels.
  - The dead iOS branch.

### WP-B3 — iOS audio session and device

**Files:** `platform/sdl/audio_device_sdl.cpp`, `platform/ios/ios_host.mm`, `platform/ios/ios_host.h` (additions
only), `runtime/src/luma_capture_apple.mm`. This package owns `ios_host.mm`, so it also does the iOS file-access items
8-10, which came from the mods sub-audit.

Changes:
1. `SdlAudioDevice()` under `TARGET_OS_IPHONE`: `rate_ = 48000`. Do not read the pre-open format.
2. In `set_audio_session`, which runs before `SDL_Init` and keeps its signature so `host_window_sdl.cpp` is untouched:
   - `SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512")` (about 10.7 ms at 48 kHz). Measure underruns with a
     45 s run, and fall back to 768 if `[sound]` underrun lines appear.
   - `[session setPreferredSampleRate:48000 error:]` and `setPreferredIOBufferDuration:0.010`.
3. Add `std::uint32_t galaxy::ios::output_latency_frames(std::uint32_t rate)` to `ios_host.h`. It returns
   `(outputLatency + IOBufferDuration) * rate`, is cached, and is refreshed on route change. Add it in `queued_frames()`
   under `TARGET_OS_IPHONE`.
4. `set_paused(true)` on iOS destroys the stream; SDL closes the queue and deactivates.
   - Then call a new `galaxy::ios::release_audio_session()`, which does
     `setActive:NO withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation`.
   - `set_paused(false)` reopens the stream at the same rate and channel count.
   - `set_paused` is called only for background and minimise (`host_main.cpp:7445, 7493`) [READ].
5. Interruption began: call the same `headphones_out` HOME callback, so the game pauses. Interruption ended with
   `AVAudioSessionInterruptionOptionShouldResume`: `setActive:YES`.
6. Observe `AVAudioSessionMediaServicesWereResetNotification`. Call a hook that `SdlAudioDevice` registers through a
   new `ios_host.h` function `set_audio_reset_hook(void(*)())`. The hook destroys and reopens the stream on the main
   queue.
7. `luma_capture_apple.mm`:
   - Before capture, `SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "AVAudioSessionCategoryPlayAndRecord")` and set the
     category with `DefaultToSpeaker | AllowBluetoothA2DP`, without MixWithOthers.
   - When the last capture stops, restore `AVAudioSessionCategorySoloAmbient` (hint and session) and reactivate.
8. **Folder pick leak** (`ios_host.mm:136-138`): `startAccessingSecurityScopedResource` is never stopped. On a
   background queue, inside the scope, copy the picked folder into `NSTemporaryDirectory()/picked-<uuid>/`, the way
   `lent_copy` does for files. Then call `stopAccessingSecurityScopedResource` and hand `done` the copy. The copy
   should use `NSFileCoordinator coordinateReadingItemAtURL:options:NSFileCoordinatorReadingWithoutChanges`.
9. **`lent_copy`** (`ios_host.mm:162-195`) runs synchronously on the main thread without a file coordinator. With
   `LSSupportsOpeningDocumentsInPlace = YES`, an iCloud Drive file that is not downloaded yet fails, and a large file
   freezes the UI.
   - Do a coordinated read (`coordinateReadingItemAtURL:options:0`, which downloads first) on a background queue.
   - Keep `@try/@finally` around start and stop.
   - Hand the copy to the same consumer when done.
10. **Files-app Documents imports** happen only once a run (`files_folder_imports`, `ios_host.mm:251-318`, `static
    bool taken`), and `fs::rename` errors are ignored, so a failed move re-imports the mod at the next start.
    - Observe `UIApplicationWillEnterForegroundNotification` inside `ios_host.mm`. Queue new Documents entries in a
      mutex-guarded list that `files_folder_imports()` drains. It is already called from `host_window_sdl.cpp:1879`;
      check that it is polled each frame and not once. If it is called only once, flag that to the WP-B1 owner rather
      than editing that file.
    - Log rename failures and skip those entries.

**Acceptance** (iPad Pro 13 Simulator, 45 s run):
- The log has `jaudio rate=48000`, a line `[sound] iOS session 48000 Hz, IO buffer N ms, output latency M ms`, and no
  underrun lines.
- Background with `xcrun simctl launch … ` then the Home gesture (`xcrun simctl ui` is not available, so use
  `xcrun simctl launch <dev> com.apple.Preferences` to put Nebula in the background): the log shows
  `[sound] stream closed for background` and `session released`. On return: `stream reopened`.
- Media reset cannot be triggered in the Simulator. Add a test step `NEBULA_IOS_TEST_PAD "N:audio-reset"`, which posts
  the notification by hand. `ios_host.mm` is this package's file, so the step goes there. Log
  `[sound] media services reset: stream reopened`.
- Files: copy `lumakit.luma` into the container's `Documents/` while the app is in the background (launch Preferences
  first), then bring Nebula back. The log shows `[mods] import …lumakit.luma` without a restart.
- The folder pick cannot be automated without UI scripting. Mark it [READ] in the PR, and test the copy helper with a
  `NEBULA_IOS_TEST_PAD "N:pick-folder-copy=<path>"` step that runs the same helper on a folder in tmp.

### WP-B4 — macOS audio device

**Files:** `platform/apple/audio_device_apple.mm` only.

Changes:
- Add property listeners for `kAudioDevicePropertyNominalSampleRate`, `kAudioDevicePropertyLatency` and
  `kAudioDevicePropertyDeviceIsAlive` on the current output device. Re-register them when the default device changes.
- Add a gain ramp of about 10 ms on start and resume, ported from `audio_device_sdl.cpp`'s `GainRamp`.
- Add `speakers()` and multichannel (`kAudioUnitProperty_AudioChannelLayout`) for parity with the SDL host's up to 8
  channels.
- Remove the dead `TARGET_OS_IPHONE` branch.

**Acceptance.**
- A Mac run (`build_macos.sh`, 60 s) logs `[sound] device <name> 48000 Hz latency N`.
- Switching the output in System Settings ▸ Sound during the run logs a device change without a stall (the clock
  continues).
- No click at resume: record with `--diagnostics` if available, otherwise check the log only.

---

## 5. macOS keyboard, mouse, window and menu bar — status: partial [READ]

Present:
- Keys map by physical position (`host_window_apple.mm:173-201, 1094-1147`).
- The mouse is converted to pixels with `convertPointToBacking` (`:249-274`).
- The cursor hides over the picture (`:278-314`).
- Mouse look uses `CGAssociateMouseAndMouseCursorPosition` plus `GCMouse` (`:290-301, 784-803`).
- Native full screen: the green button, Cmd-Ctrl-F, the setting kept in step (`:813-820, 965-985, 1546`).
- Retina `contentsScale` follows screen changes (`:901-904, 952-957`).
- Menus: About, Hide (Cmd-H), Hide Others, Show All, Quit (Cmd-Q), Minimize (Cmd-M), Zoom, Full Screen
  (`:1066-1088`).

Gaps:
- **D1 Text input missing.** The Mac host never calls `native_settings_handle_window_text`,
  `luma_input::text_utf8`/`text_key` or `luma_input::set_text_entry_available(true)`. The SDL host does at
  `:1814/2034/2625`. So the settings' text and number fields (mods' fields, `native_settings.cpp:3338,4303,5102`)
  cannot be typed into.
- **D2 No Edit menu.** Cmd-C, Cmd-V, Cmd-X and Cmd-A do nothing.
- **D3 Stuck keys.** `key_event` drops every event with Command held, key-ups included (`:1138-1140`). A key released
  while Command is held stays down in the game.
- **D4 Logout.** `applicationShouldTerminate` always returns `NSTerminateCancel` (`:1023-1032`), which cancels a
  system logout or restart.
- **D5 No Cmd-W.**
- **D6 Monitor setting.** It is applied only when the window is made; changing it in settings does not move the window.
- **D7 Cmd-H.** It leaves the game running with sound; only minimise pauses (`:987-996`).

### WP-B5 — macOS host input, window and lifecycle

**Files:** `platform/apple/host_window_apple.mm` only.

Changes:
1. **D1.** Make `NebulaView` conform to `NSTextInputClient`. In `keyDown:`, when
   `native_settings_text_wanted() || galaxy::luma_input::text_open()`, call `[self interpretKeyEvents:@[event]]`.
   - `insertText:` → `native_settings_handle_window_text(utf8)` and `luma_input::text_utf8`.
   - `doCommandBySelector:` maps `deleteBackward:`, `insertNewline:`, `cancelOperation:` and the arrows to
     `luma_input::text_key`.
   - Call `luma_input::set_text_entry_available(true)` at window creation, as the SDL host does at `:2625`.
   - Use the SDL host's calls as the reference for the exact API.
2. **D2.** Add an Edit menu: Undo, Cut, Copy, Paste, Select All with the standard selectors. Paste goes through the D1
   text path from `NSPasteboard.generalPasteboard`.
3. **D3.** Drop only key-**down** events with Command held; always pass key-ups.
4. **D4.** Return `NSTerminateLater` and set `quit_request`. Call `[NSApp replyToApplicationShouldTerminate:YES]`
   from this file's `close_game_window`, which the host calls during its normal shutdown after the loop ends
   (`host_main.cpp:7498` breaks). This needs no `host_main.cpp` or `host_window.h` change. Guard it with a flag so the
   reply is sent only when a terminate is pending.
5. **D5.** Add File ▸ Close Window (Cmd-W) → `performClose:`; the window's close already quits (`:941-944`).
6. **C1.** In `open_gamepad` (`:528`), for macOS 11+: for every `controller.physicalInputProfile.buttons` entry whose
   `isBoundToSystemGesture` is true, set `preferredSystemGestureState = GCSystemGestureStateDisabled`.
7. **C2.** In `start()` (`:1151`), set `GCController.shouldMonitorBackgroundEvents = YES`. While `!NSApp.active` and
   the setting "pause when unfocused" is on (if it exists), zero the pad samples.
8. **C4** (optional). Use `GCMotion.valueChangedHandler` to accumulate gyro samples.
9. **D7.** On `NSApplicationDidHideNotification`, treat the app like minimised (background pause); undo it on unhide.
10. **Mods A2: CLI `--import FILE` is ignored on the Mac** [RUN by the mods sub-audit: a run with `--import
    lumakit.luma` left `mods/` empty]. Only `host_window_sdl.cpp:1873` and `host_window_win32.cpp:683` call
    `galaxy::render::native_settings_take_launch_imports()`. Here, where `g_opened_early` is drained after the window
    is up (around :1565), append those paths to the same `files_opened` call.
11. **Mods A3:** `draggingEntered` (around :905) returns Copy for any drag. Return `NSDragOperationCopy` only when the
    pasteboard has `NSPasteboardTypeFileURL` items, otherwise `NSDragOperationNone`. File-promise drags (from Mail or
    Photos) are optional: `NSFilePromiseReceiver` into a tmp folder, then `files_opened`.

**Acceptance** (Mac build, 60 s runs):
- `open -n -a Nebula.app --args --data <tmp> --settings <tmp> --import <scratchpad>/modaudit/in/lumakit.luma` logs
  `[mods] import …lumakit.luma: IMPORTED: LumaKit` (item 10).
- Open Settings ▸ Mods ▸ a mod with a text field. Type "abc": the field shows it. A screenshot proves it.
  Alternatively use any text row reachable with `--home 1`.
- Hold W, press Cmd, release W, release Cmd: the log `[input]` shows W up (add a debug line for key up with modifiers).
- `osascript -e 'tell application "System Events" to log out'` cannot be run in the lab. Instead check that
  `applicationShouldTerminate` returns `NSTerminateLater` and that the app exits by itself within 2 s after Cmd-Q
  (`osascript -e 'tell application "Nebula" to quit'`). The log ends with the normal shutdown lines.
- Cmd-W closes and the game exits normally.
- With a controller attached, if available, HOME does not open Launchpad. Without hardware this is code review only;
  mark it [READ] in the PR.

---

## 6. Mods

Main facts from the mods sub-audit (it ran the Mac app with `.luma` files in
`scratchpad/modaudit/in/`):

| Topic | Status | Evidence |
|---|---|---|
| Mac `--import-mod` / `--list-mods` / `--remove-mod` | **broken** [RUN] | `host_main.cpp:6299-6307` fills `args` only under `_WIN32`; both commands printed `{"results":[],"ok":false}` and exited 1. `apple_host.mm:164-185` adds `--pak`, `--saves` and `--module` to argv, and `is_tool_folder_option` (`host_main.cpp:5898`) does not skip `--saves`/`--module`. `setup_apple.mm:331-336` opens the setup window for the mods tool with no game.pak; it hung for 3 minutes in `runModalForWindow`. |
| Mac CLI `--import FILE` | **broken** [RUN] | The Mac host never calls `native_settings_take_launch_imports()`. Fixed in WP-B5 item 10. |
| Mac Finder Open With | complete [RUN] | `open -a Nebula.app lumakit.luma` logged `IMPORTED: LumaKit (FILES, CODE) (47 files, 12 MB)`. |
| Mac drag and drop | complete [READ] | Same `files_opened` path. `draggingEntered` accepts non-file drags (WP-B5 item 11). |
| Mac code mods (dylib, hardened runtime) | complete [RUN] | Hardened runtime with `disable-library-validation` in both entitlements files. An imported ad-hoc-signed dylib started and ran. An unsigned one was refused by dyld. Quarantine is not carried over. |
| Mac code-load error text | partial [RUN] | `mod_plugins.cpp:347-361` `load_sentence` knows only ELF and Android messages, so the page says the generic "ITS CODE DID NOT LOAD". |
| iOS code mods | partial [READ] | They are not refused up front. The consent question is still asked (`native_settings.cpp:4193-4208`), and on a device dlopen fails with the generic text. Two docs lines are false: `docs/modding/reference/luma-file-format.md:194` and `lumascript/compiled-form.md:53` both say "the device signs it again". |
| iOS import paths | partial [READ] | The folder pick leaks its scope; `lent_copy` is uncoordinated and on the main thread; Documents imports happen once a run. All three are fixed in WP-B3 items 8-10. |
| iOS MODS page | broken [READ] | OPEN FOLDER and EXCHANGE FOLDER do nothing (§9). |

### WP-B8 — mods core, Mac mods CLI and iOS mod policy

**Files:** `native/host/host_main.cpp`, `platform/apple/setup_apple.mm`, `runtime/src/mod_plugins.cpp` (and its tests
in `mods_tests.cpp`), `runtime/src/mods.cpp`, `runtime/src/mod_consent.cpp`, `runtime/src/ui/native_settings.cpp`
(only the mods buttons row, about :4533-4590), and the docs `docs/using-nebula/ios.md`,
`docs/modding/reference/luma-file-format.md` and `docs/modding/reference/lumascript/compiled-form.md`.

Changes:
1. `run_mods_tool` takes `argc`/`argv`. Add an `#else` branch that fills `args` from `argv[1..]`. Add `--saves` and
   `--module` to `is_tool_folder_option`. In `setup_apple.mm` `ensure_game_data`, return true when
   `is_mods_tool(argv[1])`, or for `--luma-describe` and `--luma-services`.
2. In `host_main.cpp:7439`, when `away` turns true, call `flush_progress_bounded(500u)` (this is WP-B6 item 3).
3. In `load_sentence`, map `missing code signature`, `code signature invalid`, `not valid for use in process` and
   `library load disallowed by system policy` to a new sentence, "ITS CODE DID NOT START: IT IS NOT SIGNED". Map
   `incompatible architecture` to the existing "NOT FOR THIS KIND OF COMPUTER". Add test cases for both.
4. Under `TARGET_OS_IPHONE && !TARGET_OS_SIMULATOR`:
   - In the `mods.cpp` plan loop (around :2187), skip plugins with the note "its code isn't run: iOS runs only code
     signed with the app".
   - In `mod_consent.cpp` `consent_facts`, set `consent.code = false`, so the question is never asked. Open that file
     first; this was not read.
   - Correct the docs lines.
5. In `native_settings.cpp`, change `#if defined(__ANDROID__)` at :4533 and :5016 to
   `#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)`. On iOS keep IMPORT FOLDER, because the
   picker supports folders: the iOS set is IMPORT FILE, IMPORT FOLDER, DETAILS, RESCAN, LOG. Fix the `kButtons` map and
   `select_settings_button` index to match.

**Acceptance** (Mac):
- `Nebula.app/Contents/MacOS/Nebula --data <tmp> --settings <tmp> --import-mod
  scratchpad/modaudit/in/lumakit.luma` prints `"ok":true`.
- `--list-mods` lists lumakit.
- `--remove-mod lumakit` prints `"ok":true`.
- Importing `dn-unsigned` shows the new "NOT SIGNED" sentence on the Mods page (screenshot).
- On the iOS Simulator, the MODS page shows five buttons (screenshot).


---

## 7. App lifecycle and packaging

| Topic | Status | Evidence |
|---|---|---|
| UIScene | complete [RUN] | SDL's `SDLUIKitSceneDelegate` adopts it through `application:configurationForConnectingSceneSession:` (`SDL_uikitappdelegate.m:504-510`). There are no "does not adopt UIScene" warnings on iOS 26.5. Apple TN3187: required in the next major release after iOS 26. |
| Pause and GPU stopped in background | complete [RUN] | `hold_gpu` on WillResignActive (`host_window_sdl.cpp:1655-1683`). Every commit goes through the gate (`mtl_context.mm:318-345`). The log shows `GPU held … finished` → `host: suspended` → `GPU let go` → `resumed`. |
| Saves flushed in background | partial [READ] | Saves are written synchronously with fsync and rename. Achievements and stats are written after a 0.25 or 1.5 s delay (`stats.cpp:19,134`) and are only flushed on a crash. `SDL_EVENT_TERMINATING` is not handled. |
| First start, iOS | partial [READ] | `ios_setup.mm` works. The 4 GB import thread (`:273`) has no background task, so it is suspended or killed when the user leaves; the leftover `.partial` is cleaned at the next start. |
| First start, Mac | complete [READ] | `setup_apple.mm`: NSOpenPanel and `beginActivityWithOptions`. |
| Backup exclusion | **broken** [RUN] | `game/` (3.7 GB) in `Library/Application Support/Nebula` has no `NSURLIsExcludedFromBackupKey`; nothing in the tree sets it. That risks iCloud backup and an App Review storage rejection (guideline 2.23), and fills Time Machine on the Mac. The plist comment (`Info.ios.plist.in:88-89`) wrongly says saves and logs are in Documents. |
| `CADisableMinimumFrameDurationOnPhone` | **missing** [RUN: plutil; grep finds only the comment in `display_clock_apple.mm:338`] | ProMotion iPhones are capped at 60 Hz. |
| App icon | partial [RUN] | iOS has loose `AppIcon*.png` files and `CFBundleIconFiles`, but no `Assets.car` and no `CFBundleIconName`, which App Store upload requires. The Mac `.icns` is fine. |
| Launch screen | complete | `UILaunchScreen` is an empty dict. |
| Privacy manifest | **missing** [READ] | The app uses required-reason APIs: `mach_absolute_time`, `NSUserDefaults`, the disk-space key and file timestamps. |
| `ITSAppUsesNonExemptEncryption` | missing [RUN] | Whether `false` is right for TLS-only use is a legal decision; flag it to the owner. |
| iOS entitlements | missing [READ] | A 4 GB `mmap` (`asset_store.cpp:263`) on low-RAM devices likely needs `com.apple.developer.kernel.extended-virtual-addressing`, and possibly `increased-memory-limit`. Not verified on a device. |
| Mac signing | complete [RUN] | Hardened runtime; `disable-library-validation`, `audio-input` and `camera`; no sandbox. |
| Mac Info.plist | complete [RUN] | `NSHighResolutionCapable`, `LSMinimumSystemVersion 12.0`. |

### WP-B6 — data location and lifecycle robustness

**Files:** `platform/apple/apple_host.mm`, `platform/ios/ios_setup.mm`. Item 3 is done by WP-B8, which owns
`native/host/host_main.cpp`.

Changes:
1. `apple_host.mm` `launch_arguments`, after `create_directories(data/"game")`, on both OSes: `[[NSURL
   fileURLWithPath:… isDirectory:YES] setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:&e]`. Do the
   same for any shader or pipeline cache folder under Application Support; grep `cache` in `apple_host.mm` and
   `platform_paths`. Log `[host] game data excluded from backup`.
2. `ios_setup.mm`: wrap the import thread in `beginBackgroundTaskWithName:@"Nebula disc import"
   expirationHandler:` and end it in every exit path. On iOS 26+ (`@available(iOS 26.0, *)`) use
   `BGContinuedProcessingTask`, which needs `BGTaskSchedulerPermittedIdentifiers` in Info.plist. Coordinate with
   WP-B7: B7 adds the plist key, B6 writes the code.
3. Done in WP-B8: in `host_main.cpp:7439`, when `away` turns true (resign active, background), call
   `flush_progress_bounded(500u)` so achievements and stats are written before suspension.

**Acceptance.**
- `xattr -p com.apple.metadata:com_apple_backup_excludeItem` on the Simulator container's `game` folder prints the
  exclusion. Alternatively an lldb or `swift -e` check of `NSURLIsExcludedFromBackupKey` = 1.
- The log has `progress flushed` on background.
- Leaving the app during an import shows `[setup] background task granted N s` in the log.

### WP-B7 — iOS packaging

**Files:** `platform/ios/Info.ios.plist.in`, `platform/ios/build_ios.sh`, a new `platform/ios/PrivacyInfo.xcprivacy`,
and a new `platform/ios/Assets.xcassets/AppIcon.appiconset/` (from the existing PNGs).

Changes:
- Add `CADisableMinimumFrameDurationOnPhone = true`.
- Add `ITSAppUsesNonExemptEncryption = false`, behind a build flag, and flag it to the owner.
- Add a `UIApplicationSceneManifest` with `UIApplicationSupportsMultipleScenes = false` and
  `UISceneConfigurations/UIWindowSceneSessionRoleApplication/0/UISceneDelegateClassName = SDLUIKitSceneDelegate`.
  This makes adoption explicit for TN3187.
- Add `BGTaskSchedulerPermittedIdentifiers` for WP-B6.
- Fix the Documents comment.
- `build_ios.sh`:
  - Run `xcrun actool --compile <app> --platform iphoneos|iphonesimulator --minimum-deployment-target <same as the
    plist> --app-icon AppIcon --output-partial-info-plist <tmp> Assets.xcassets`, then merge the partial plist with
    `PlistBuddy -c "Merge"`.
  - Copy `PrivacyInfo.xcprivacy` into the app.
  - The reason codes: `NSPrivacyAccessedAPICategorySystemBootTime` 35F9.1, `NSPrivacyAccessedAPICategoryUserDefaults`
    CA92.1, `NSPrivacyAccessedAPICategoryDiskSpace` E174.1, `NSPrivacyAccessedAPICategoryFileTimestamp` C617.1.
    Confirm the codes against Apple's "Describing use of required reason API" page before committing.
- Document in `build_ios.sh`'s usage text that device builds need the extended-virtual-addressing capability in the
  provisioning profile.

**Acceptance.**
- `plutil -p Nebula.app/Info.plist` shows the new keys and `CFBundleIconName = AppIcon`.
- `Nebula.app/Assets.car` and `PrivacyInfo.xcprivacy` exist.
- `xcrun assetutil --info Nebula.app/Assets.car` lists AppIcon.
- On the iPhone 17 Pro Simulator, the log's display-clock line reports 120 Hz where the code reads
  `maximumFramesPerSecond`. The Simulator may report 60; if so, mark it [READ] and verify on a device.

---

## 8. Universal / Intel

From the Intel sub-audit:

- **x86_64 CPU code: complete** [RUN under Rosetta].
  - An `arch -x86_64` run of a fat build (`~/nebula-work/build-svc/Nebula.app`, not HEAD) played 40 s: boot → title →
    Game, 2890 frames, a clean end.
  - The earlier x86 crash (`-setMaximumDrawableCount should not be called when using CAMetalDisplayLink`) is not
    x86-specific and is already fixed at HEAD (`renderer_mtl.mm:383`).
  - AVX/FMA sits behind cpuid dispatch (`fused_multiply_add.h:127-135`); NEON and SSE paths have scalar fallbacks.
- **Metal feature gates: complete** [READ, plus `tools/check_apple_gpu_features.py` passing].
  - Apple family, tile, MetalFX, argument-buffer tier 2, BC, ASTC, read-write textures, 32-bit float filtering and
    MSAA sample counts are each checked (`mtl_context.mm:111-151`).
  - No memoryless textures are created.
  - Only D32Float_S8 depth is used.
  - Buffers are Shared. CPU-written textures are Managed on non-Apple GPUs, and their only write is `replaceRegion`,
    so no `didModifyRange` is needed.
  - GPU choice prefers non-low-power, non-removable devices; `NSSupportsAutomaticGraphicsSwitching` is set.
- **Gaps:**
  - The Intel/AMD paths have **never run**: under Rosetta the GPU is still the Apple M-series.
  - Apple silicon is logged as "(discrete)" (`mtl_context.mm:232`); it should use `hasUnifiedMemory`.
  - NOT DONE: a HEAD universal build and run.

### WP-B9 — Intel-path test switch (small; only GPU caps, not renderer internals)

**Files:** `runtime/src/render/mtl/mtl_context.mm` (`caps_of` and the device log line only).

Changes:
- Add env `NEBULA_METAL_AS_INTEL=1`. It forces `apple_family=0`, `apple_gpu=false`, MetalFX off, ASTC off and
  memoryless off, so the non-Apple paths run on this M-series Mac.
- Log "unified memory" instead of "discrete" when `hasUnifiedMemory`.

**Acceptance.**
- A HEAD universal build: `build_macos.sh -a "arm64 x86_64"`, then `lipo -archs` shows both.
- `arch -x86_64 … NEBULA_METAL_AS_INTEL=1 --seconds 40` reaches `initialize Scene: Game` with no Metal validation
  errors.
- A screenshot of the title.


---

## 9. Other glitches found

- **The iOS MODS page shows buttons that do nothing** [READ].
  - `native_settings.cpp:4533` limits the reduced button set to `#if defined(__ANDROID__)`, so iOS gets the desktop
    set: IMPORT FILE, IMPORT FOLDER, DETAILS, OPEN FOLDER, RESCAN, EXCHANGE FOLDER, LOG.
  - On iOS, `open_folder` is an empty function (`host_window_sdl.cpp:2924`, in the `TARGET_OS_IPHONE` branch). OPEN
    FOLDER and EXCHANGE FOLDER silently do nothing.
  - The fix is in WP-B8, which owns `native_settings.cpp`, below.
- **The folder picker's security-scoped access is never stopped** (`ios_host.mm:136-138`, "lent for the run")
  [READ].
  - Each folder import leaks one sandbox extension until the app exits. Apple: "you must balance each call to
    startAccessingSecurityScopedResource with stopAccessingSecurityScopedResource".
  - WP-B3 owns `ios_host.mm`: hand `PickedFiles` a release callback, or stop access after the import copy finishes.
    Add it to WP-B3 as item 8.
- **SDL's view-swap warning** "Unbalanced calls to begin/end appearance transitions" is SDL's own
  (`SDL_uikitview.m:140-141,164-165`) and harmless. Do not chase it. The `rootViewController = nil` re-set only
  happens twice at start.
- **SDL's `UIPinchGestureRecognizer` on the Metal view** sees the overlay's touches (gesture recognizers see
  descendants' touches) [READ, `SDL_uikitview.m:81-85`]. It has `cancelsTouchesInView = NO`, so it is harmless unless
  the host acts on `SDL_EVENT_PINCH_*`. WP-B1 should confirm the host ignores pinch events on iOS: `grep PINCH
  platform/sdl/host_window_sdl.cpp`.
- **Touch latency.** UIKit runs only during `pump_events(8)` → `SDL_WaitEventTimeoutNS`, which polls about once a
  millisecond in `SDL_SYS_DelayNS` [RUN: backtrace]. That is acceptable. With the CALayer rewrite, the touch path
  costs almost nothing on that thread.
- **Home indicator and edge gestures** are handled: `SDL_HINT_IOS_HIDE_HOME_INDICATOR "2"` (`ios_host.mm:378`) makes
  SDL defer all edges (`SDL_uikitviewcontroller.m:236-244`) [READ]. A thumb on the stick at the bottom edge needs a
  second swipe to go home, as games do.

---

## 10. Work-package summary and file ownership (no two packages share a file)

| WP | Area | Files (exclusive owner) | Depends on |
|---|---|---|---|
| WP-B1 | iOS touch overlay rewrite: attach after the Metal view, CALayers, Simulator pad, test hooks | `platform/ios/ios_touch.h`, `platform/ios/ios_touch.mm`, `platform/sdl/host_window_sdl.cpp` | — |
| WP-B2 | Prompts: finger owns the pointer with no pad | `platform/sdl/native_game_host_sdl.cpp` | WP-B1 item 4 (Simulator test only) |
| WP-B3 | iOS audio session and device, plus iOS file access | `platform/sdl/audio_device_sdl.cpp`, `platform/ios/ios_host.mm`, `platform/ios/ios_host.h`, `runtime/src/luma_capture_apple.mm` | — |
| WP-B4 | macOS audio device | `platform/apple/audio_device_apple.mm` | — |
| WP-B5 | macOS host: text input, Edit menu, keys, quit, controllers C1/C2/C4, launch imports, drag | `platform/apple/host_window_apple.mm` | — |
| WP-B6 | Backup exclusion, iOS import background task | `platform/apple/apple_host.mm`, `platform/ios/ios_setup.mm` | WP-B7 for the BGTask plist key |
| WP-B7 | iOS packaging: plist keys, asset-catalog icon, privacy manifest, scene manifest | `platform/ios/Info.ios.plist.in`, `platform/ios/build_ios.sh`, new `platform/ios/PrivacyInfo.xcprivacy`, new `platform/ios/Assets.xcassets/` | — |
| WP-B8 | Mods core: Mac CLI, load messages, iOS code-mod policy, iOS mods buttons, progress flush | `native/host/host_main.cpp`, `platform/apple/setup_apple.mm`, `runtime/src/mod_plugins.cpp`, `runtime/src/mods.cpp`, `runtime/src/mod_consent.cpp`, `runtime/src/ui/native_settings.cpp`, three docs files | — |
| WP-B9 | Intel-path test switch, universal build check | `runtime/src/render/mtl/mtl_context.mm` | — |
| WP-B10 (optional, later) | Real Wii Remote on Mac (IOHIDManager / DolphinBar, as `wiimote_link_android.cpp`) | new `platform/apple/wiimote_link_apple.mm`, `platform/apple/metal.cmake`, a hook in `host_window_apple.mm` | after WP-B5 |

WP-B1 to WP-B9 can run as 8 or 9 parallel agents: no two of them share a file. Each agent builds with its own `-w`
work folder (for example `~/nebula-work/ios-sim-B1`). Each holds `gpu.lock` for every run, at most 90 s, and shuts the
Simulator down afterwards.

### Not done or not verified in this audit
- An in-game (not title) screenshot of the overlay. The benchmark run at 50 s showed a black loading frame and no
  overlay draw log; whether benchmark mode hides the controls on purpose was not checked.
- Any on-device iOS run: code signing of mods, 120 Hz, memory entitlements.
- A real Intel/AMD GPU run; a HEAD universal build.
- Mac controller HOME/Launchpad (C1) and background input (C2) on hardware.
- The prompt analysis (§2) and most of the Mac input findings (§5) are [READ].

