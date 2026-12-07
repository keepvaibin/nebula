# Linux verification on bare metal (Track B, branch linux/track-b-verify)

One laptop, run 2026-12-06 to 2026-12-07 (night and morning) from origin/main 0533e2f72. Every verdict below comes from a run on this machine; its
log lines are quoted. What this machine cannot show is listed at the end, and the ledger rows stay open for it.

## The machine

| Part | What it is |
|---|---|
| System | CachyOS (Arch), kernel 7.3.7-2-cachyos, glibc 2.44, KDE Plasma 6.8.4 on Wayland (kwin_wayland 6.8.4), Xwayland 24.1.15 |
| Processor | Intel Core Ultra 9 185H, 22 threads, 15 GB |
| GPU 1 | Intel Arc (Meteor Lake) 0x8086:0x7d55, Mesa 26.3.1 (ANV, DRIVER_ID_INTEL_OPEN_SOURCE_MESA); drives the panel |
| GPU 2 | NVIDIA GeForce RTX 4070 Laptop GPU 0x10de:0x2860, NVIDIA 620.85.02 (Vulkan 1.4.357), by PRIME render offload; Nebula's default (the discrete GPU first) |
| Software GPU | Mesa 26.3.1 lavapipe (llvmpipe, LLVM 23.1.5, 256 bits), the validation layer of the same packages (both unpacked in user space) |
| Display | eDP-1, Samsung panel 2560 x 1600 at 240.000 Hz, KDE scale 150 % (1707 x 1067 points); EDID Adaptive Sync 48 to 240 Hz; KDE's VRR policy "Never" as found |
| Audio | PipeWire 1.6.12, WirePlumber 0.5.19, pipewire-pulse; Built-in Audio Analog Stereo (s32le, 2 channels, 48 kHz) both ways |
| Camera | USB2.0 FHD UVC WebCam 3277:0051 (/dev/video0 to 3, USB port 3-7), V4L2; PipeWire's V4L2 nodes beside it |
| FUSE | fusermount 2.9.9 and fusermount3 3.18.3 |
| Build | clang 23.1.5 and lld (system), CMake 4.5.1, Ninja; tools/fetch_build_deps.sh's SDL 3.4.18; FSR 3's shader headers from check run 47755936833's ffx-vk-shaders artifact; NEBULA_REQUIRE_FSR3=ON |

## The bugs found, each fixed with a test that refuses the old code

| Commit | What was wrong on this machine | Test (planted fault refused) |
|---|---|---|
| 72f296db3 | The game module did not build: glibc 2.43+ makes strchr, strrchr and strstr _Generic macros (nebula_libc.c), clang 23 refuses a set-but-unread global (LumaUi.cpp) | The build itself |
| 763108d9d | The start check ended with exit 7 at every start at KDE's 150 %: SDL gives the full-screen window as 2561 x 1601 pixels, the swap chain is the panel's 2560 x 1600 | desktop_display_tests start_check_window_pixels |
| 8d897ef18 | P-363: every [pace] line on NVIDIA under Wayland read refresh_ms=0.000 on_time=0: the driver's present timing gives refreshDuration 0 and refreshInterval 0 | galaxy_vk_present_refresh_tests |
| b526270cd | M-012: a camera closed and opened again at the next frame ended ABSENT on every second open (the old thread still held the V4L2 device) | galaxy_capture_handover_tests |
| 1765a829c | Crash reports went to the working directory (~/crashes from the menu), not the data folder | galaxy_crash_folder_tests |
| d1daae3ce | M-012: an unplugged camera never ended: SDL keeps it listed while open and makes blank frames (its zombie) | galaxy_capture_removals_tests |
| 23dd2d3a8 | P-353: install.sh stopped at sed when the data folder's name held a # (a & or a quote broke the menu entry); uninstall.sh --all left the folder (logs/game.log and the game's own files) | tools/test_driver/tests/linux_install_paths_test.py |
| 17252f776 | linux_install_windows_test failed its two KDE progress cases on any Plasma 6 desktop (the real qdbus6 answered, not the stand-in) | The test itself, now passing here |
| 1162761fa | Vulkan validation errors in Beach Bowl (VUID-vkCmdDraw-None-08608): pipelines linked from graphics-pipeline-library parts held a fixed stencil reference, so the detail levels' fade could not work | galaxy_pipeline_part_state_tests |
| 1d796179a | Vulkan validation errors in the same place (VUID-VkDescriptorBufferInfo-buffer-02998): set 0 written with null constant buffers after the encoder's bindings were reset | galaxy_constants_standin_tests |
| ac3570c37 | P-353: the AppImage kept import.log after an import that went well (nebula-launch deletes it) | linux_appimage_test.py |
| 35414264e | P-366: the test gains Intel Arc's memory types as this machine gives them (no code change) | galaxy_ffx_memory_type_tests |
| 2b791b5ac | P-363: under X11 at 240 Hz with VSync on the game ran 61 to 62 steps a second: a step the host's clock ran was run again when the display's grid came back | galaxy_vsync_grid_tests (a grid that comes and goes) |
| 38958cea9 | P-344: de38a10e1 had bounded NVIDIA's present-wait quirk at 620.85.02; under X11 that driver's wait returns 3.3 ms after the present, not at a refresh, and the display clock built on it ran 61.2 steps a second. The quirk is kept at every version | driver_key_tests (built and run by hand: Windows-only in the unit build) |
| d89e677c9 | P-363: on NVIDIA (no present wait, no present timing) the presents' proof never heard a present, never counted one, and held every present at its probe rate for the whole run: 47 to 48 steps a second on a 60 Hz panel | galaxy_frame_schedule_tests |
| 97eb97d59 | P-363: the display clock kept the steps on the vsync grid while the proof held the presents at 48 a second: steps dropped after the first load at 60 Hz | galaxy_vsync_grid_tests |
| cca20d45a | P-363: KWin at 60 Hz shows a picture 31 to 33 ms after its present: one picture in flight gave 30 pictures and about 30 steps a second while the proof ran (its first 20 s), and the proof never answered | galaxy_present_in_flight_tests |
| ec079cf90 | P-363: the proof held presents at 48 a second on a 60 Hz mode, under the game's 60 steps: the steps fell behind and the host's clock dropped a quarter second every 1.3 s while it ran (5 to 15 s at each start) | galaxy_frame_schedule_tests |
| fcc0f4356 | P-363: Intel's present wait under X11 returns anywhere in a refresh; the grid fitted to those stamps wandered and the game ran 59.6 to 59.8 steps a second at 240 Hz | galaxy_vsync_grid_tests (stamps off refreshes) |
| efb110b33 | P-366: FSR 3 failed (0x8000000d) on lavapipe and, found here, on Intel's integrated GPUs: FidelityFX's memory search finds no type where device-local memory is all host-visible | galaxy_ffx_memory_type_tests |
| b9fb36419 | An option the game does not know, given before --data, sent last_error.txt and the crash report to the player's own data folder: the options are read in pairs and --data was missed | galaxy_launch_args_tests |
| 35c36a332 | While a fatal error's message box was up (NEB-S06 and the like) SIGTERM, SIGINT and SIGHUP were never heard (SDL makes them a quit event the box does not read): only SIGKILL ended the game | galaxy_crash_log_tests |
| 564cb974d | P-363: every [pace] line under X11 read refresh_ms=0.000 (no present timing, so no period reported); now the display's stated period, pictures left unjudged | galaxy_pacing_tests |
| 021e9d4eb | P-363: Intel's present wait stamps under X11 at 239.94 Hz still gave the grid now and then (runs of tight stamps that echoed the presents), 59.92 to 59.98 in those windows; a load's loose stamps cost Intel's at 60 Hz its grid for a whole run | galaxy_vsync_grid_tests (nine planted faults) |
| a9cf96bcd | P-363: while KWin showed fewer pictures than the steps made (NVIDIA by PRIME on the scaled 59.96 Hz mode; NVIDIA under Wayland at 60 Hz), every queued picture waited its own turn to be presented and the steps, which wait for the render thread to take their lists, followed: 44 to 45 steps a second and 22 to 26 drops a run. Linux now presents only the newest picture made, its lists all walked | galaxy_render_queue_tests (seven planted faults) |

## Per row

### M-012, the microphone and camera on Linux: Linux verified; the row stays open for macOS and iOS

The backend (luma_capture.cpp on SDL3) was run on this machine by nebula_capture_probe (platform/sdl/capture_probe.cpp, which runs
it as the SDL host does: SDL's events pumped on the main thread, the calls and deliveries on a game thread).

- Microphone: the default recording device (PipeWire's Built-in Audio Analog Stereo) at 48 kHz mono, 48 kHz stereo and 44.1 kHz
  mono, 1024-frame blocks, each opened and closed again; the threads counted after are the threads before.
- Camera (V4L2, the default): 640 x 480, its own size (1920 x 1080 MJPG) and 1280 x 720 at 30, converted to RGBA, under Wayland
  and under X11 (`SDL_VIDEODRIVER=x11`), with and without a window, with the main thread busy.
- Close and open again at the next frame: 5 of 11 opens ended ABSENT before b526270cd; 11 of 11 after, on Wayland and X11.
- Unplugged while open (the port's `authorized` switch, 3 s in): before d1daae3ce, blank frames to the end of the run and no
  ENDED; after, ENDED LUMA_E_IO 14 to 17 ms after SDL's removal event, on Wayland and X11, and the camera plugged in again opens
  at the next open.
- No camera (SDL_CAMERA_DRIVER=dummy): ENDED LUMA_E_ABSENT at once.
- Not working, and not Nebula's: SDL's PipeWire camera (see "Smaller findings").

### P-353, the AppImage and the install scripts: verified here; the release's own dry run stays the release's proof

- Built by installer/package-linux.sh on this machine: the tar.gz, the AppImage and its manifest. tools/check_fsr3_package.py
  passes on both.
- The AppImage started by a double click's way (FUSE 2, `./Nebula-Linux-x86_64.AppImage`) and with
  `--appimage-extract-and-run`, from a folder named with spaces, `&`, `#`, quotes, `$`, a backtick, a backslash and
  山田_🎮: the first start asks for the disc image in a window, prepares the game from RMGE01.iso into
  ~/.local/share/Nebula/content (isolated by XDG_DATA_HOME here) and starts it; the second start prepares nothing.
- AppRun kept import.log after an import that went well (nebula-launch deletes it): fixed in ac3570c37, tested by
  linux_appimage_test.py.
- tar.gz: install.sh for the account and portable, the menu entry started through KDE (`kioclient exec`) and read by Gio,
  nebula-launch's import of the same disc image, and uninstall.sh and uninstall.sh --all, under such folder names and a home
  folder of that kind: two bugs, fixed in 23dd2d3a8 (above).
- The updater replaces the file $APPIMAGE names without a shell (update_install_linux.cpp read; its tests pass here).
- `ldd` of every binary in the image: only libc, libm, libgcc_s and libstdc++ come from the system; Vulkan's loader and the
  driver are the system's, as they must be.
- linux_install_paths_test.py, linux_install_windows_test.py and linux_appimage_test.py pass here.

### P-344, NVIDIA's present-wait quirk on Linux: run both ways on 620.85.02; the quirk stays at every version (38958cea9)

The quirk keeps VK_KHR_present_wait (version 1) from NVIDIA's own driver outside Windows. Present wait is used only by a FIFO
swap chain without frame generation (renderer_vk.cpp `ids`), so only with VSync on (vsync_interval=1; off by default on Linux,
which makes the swap chain IMMEDIATE). A first A/B with frame generation on never called the wait and decided nothing; it is not
counted. The A/B that counts: FSR 3 Quality, VSync on, frame generation off, 200 s of play, the window taken out of full screen,
resized twice, put back, minimised, restored, unfocused and refocused twice (KWin scripts), under the validation layer. A is the
build as it was (the quirk on); B is the same tree built six minutes later with the quirk off. CPU is the process's own (utime +
stime over the run). Steps a second are the [pace] lines' after the first (the load's catch-up).

| Run | Frame latency by | Present waits past 100 ms | CPU (a core) | Longest render-thread frame | Steps a second | Validation errors |
|---|---|---|---|---|---|---|
| A, X11 (Xwayland) | the frame fences | 0 | 11 % | 16.7 ms | 60.0000 (21.9 in the window minimised) | 0 |
| B, X11 (Xwayland) | present wait (v1) | 0 | 12 % | 12.4 ms | 60.16 to 61.28, mostly 61.1 to 61.3 | 0 |
| A, Wayland | present wait (present timing's ids) | 2 (both at a minimise) | 11 % | 15.1 ms | 59.99 to 60.10 | 0 |
| B, Wayland | present wait | 0 | 10 % | 12.7 ms | 60.00 | 0 |
| B, X11, 600 s | present wait (v1) | 0 | 11 % | 11.8 ms | 60.18 to 61.96, mostly 61.1 to 61.3 | 0 |
| B, Wayland, 600 s | present wait | 0 | 10 % | 7.4 ms | 60.00 | 0 |

On Wayland the quirk changes little: present timing gives the swap chain its present ids (`ids2`), and the wait goes through
them with or without it. On X11, where the reported freezes were (the DRI3 present path), B waits on every frame and was neither
frozen nor spinning: no wait reached its 100 ms bound, and the processor time is the quirk's. On that ground de38a10e1 bounded
the quirk at 620.85.02. The steps a second, read after it, overturned it: under X11 B ran 61.2 steps a second where A ran 60.
NVIDIA's present wait there returns a fixed 3.27 ms (standard deviation 0.29 ms) after its present's call, not at a refresh
(Intel's driver spreads 1.3 to 17 ms); Linux's display clock fits its grid to those returns. Part of the over-run was the
clock's own (2b791b5ac); with 2b791b5ac in and the quirk still off the run read 60.21 to 60.27 steps a second, with the quirk on
60.0000 ("frame latency by the frame fences", 0 drops). So 38958cea9 keeps the quirk on every version of NVIDIA's Linux driver.
The quirk's first ground, freezes and spins, did not happen on 620.85.02; a second ground, no display clock under X11, did.
driver_key_tests.cpp is built on Windows only (it needs the Vulkan headers, which the Linux unit build does not fetch); it was
built and run here by hand: it passes, and a bound at any version is refused.

The quirk left a second bug in reach: with no present wait and no present timing no present carries an id, so the presents'
proof (variable refresh, G2.3.5 point 7) never heard a present and never stopped. It held every present at 48 Hz for the whole
run on a 60 Hz panel: 47.2 to 48.8 steps a second under X11 (240 Hz hid it: its probe there is 192 Hz). Fixed in d89e677c9
(P-363, below).

### P-366, FSR 3 on Linux: verified on NVIDIA, Intel and lavapipe (after efb110b33)

Built with NEBULA_REQUIRE_FSR3=ON. Each run: Beach Bowl under the validation layer, `upscaler=fsr3` at the quality named, 30 s
or more of play; "validation errors" counts the layer's error lines (VK-LIVE-ERR).

| Device | Session | Quality | What the log says | Validation errors |
|---|---|---|---|---|
| RTX 4070 Laptop, 620.85.02 | Wayland | native | `[fsr3] context made: render 2560x1600, output 2560x1600` | 0 |
| RTX 4070 Laptop | Wayland | quality | `[fsr3] context made: render 1707x1067, output 2560x1600` | 0 |
| RTX 4070 Laptop | Wayland | balanced | `[fsr3] context made: render 1506x941, output 2560x1600` | 0 |
| RTX 4070 Laptop | X11 | performance, frame generation 2 | `[fsr3] context made: render 1280x800, output 2560x1600` | 0 |
| Intel Arc, Mesa 26.3.1 | Wayland | performance, frame generation 2 | before efb110b33: `[fsr3] context creation failed: -2147483635` (0x8000000d), "the game goes on without it"; after: `[fsr3] context made: render 1280x800, output 2560x1600` | 0 |
| Intel Arc | X11 | quality | before: the same failure; after: `[fsr3] context made: render 1707x1067, output 2560x1600` | 0 |
| lavapipe, Mesa 26.3.1 | Wayland | performance | before: the same failure; after: `[fsr3] context made: render 640x360, output 1280x720` | 0 |

The failure: FidelityFX's findMemoryTypeIndex asks for a device-local type that is not host-visible, and on lavapipe and on
Intel's integrated GPUs every device-local type is host-visible. ffx_memory_type.h keeps the SDK's rule and falls back to a
host-visible device-local type; cmake/fidelityfx_android.cmake puts it into the SDK's source and stops the build if the SDK's
text changes. galaxy_ffx_memory_type_tests holds lavapipe's and Intel Arc's memory types as this machine gives them.

### P-363, the refresh rate and variable refresh on Linux: verified on this panel at 240, 60 and 59.96 Hz; open for Android and Mac

Each run: Beach Bowl, VSync on (vsync_interval=1), 50 s, isolated data folders; "steps a second" are the [pace] lines (each
10 s; the first holds the load's catch-up and is left out here); "drops" counts both clocks' lines: the display clock's ("the
game's steps were N ms behind the display's vsync: those steps are dropped") and the host clock's ("host: the steps were N ms
behind their due moments ... they are dropped"). The panel's own modes were used (KWin cannot add a mode to the eDP panel): 1
is 2560x1600 at 240.000 Hz, 2 is 2560x1600 at 60.000 Hz, 13 is 2560x1440 at 59.96 Hz (scaled by KWin). Before is the branch
before d89e677c9 (and, for Intel under X11 at 240 Hz, 38958cea9); after is fcc0f4356, and 021e9d4eb for the rows under X11
and on the 59.96 Hz mode, run again 12-07 morning.

| Mode | GPU, session | Before: steps a second, drops | After: steps a second, drops, pictures in flight |
|---|---|---|---|
| 60.000 Hz | Intel, Wayland | 31.9 30.7, 69 (30 s) | 59.9999 59.9999 59.9998, 0, two |
| 60.000 Hz | NVIDIA, Wayland | not run before the change; 12-07 midday, a9cf96bcd's rule off, two runs: 58.30 to 58.50, 4 and 2 | 59.9993 60.0003 60.0002, 0, two; a9cf96bcd, three runs: 59.7986 to 60.0007, 0 |
| 60.000 Hz | Intel, X11 | 59.985, 1 (30 s) | 021e9d4eb, three runs: 59.985 to 59.994 then 59.997 to 60.0003 (the display's 59.99 on the grid), 0, one |
| 60.000 Hz | NVIDIA, X11 | 47.2 48.8 47.1, 33 | 60.0000 60.0000 60.0000, 0, one |
| 59.96 Hz | Intel, Wayland | 29.5 29.8 30.7 30.8, 109 | 60.0000 60.0000 60.0000, 0, three |
| 59.96 Hz | NVIDIA, Wayland | 30.4 30.1 30.8 30.8, 108; at 021e9d4eb, six runs of 30 s: 0, 3, 1, 5, 2, 5 drops in the 1 to 2 s after the first scene; 12-07 midday, a9cf96bcd's rule off, five runs: 43.6 to 45.2, 22 to 26 | a9cf96bcd, eleven runs: 59.9990 to 60.0018, 0, three (459 of 601 pictures a window presented: what KWin took) |
| 59.91 Hz (that mode under X11) | Intel, X11 | not run before | 021e9d4eb, one run: 59.985 59.995 60.0000, 2 (during the first scene's start), one |
| 59.91 Hz (that mode under X11) | NVIDIA, X11 | at 021e9d4eb, seven runs: six 60.0000 past the load's window with 0 to 3 at its end; one 48.5 45.1 60.0000 60.0000 with 24; a9cf96bcd's rule off, three runs: 60.0000, 1, 0, 5 | a9cf96bcd, four runs: 60.0000, 0, one |
| 240.000 Hz | Intel, Wayland | not run before with VSync on | 59.996 60.0012 60.0012, 0, one |
| 240.000 Hz | NVIDIA, Wayland | 59.99 to 60.10 (P-344's run A) | 59.994 60.0011 60.0011, 0, one |
| 239.94 Hz | Intel, X11 | 61 to 62 before 2b791b5ac; 59.6 to 59.8 at 38958cea9; at fcc0f4356 59.994 59.975 60.0000 and 59.944 60.0000 59.921 | 021e9d4eb: nine runs and two of 180 s, every window 60.0000, 0, one |
| 239.94 Hz | NVIDIA, X11 | 61.2 with de38a10e1 | 60.0000 60.0000 60.0000, 0, one |

0 validation errors in every run. At 240 Hz under Wayland every step runs on the display's vsync (601 of 601 a window); the
60.001 there is the panel's own refresh as fitted (16.666 ms for four), which the steps follow. What each fix did:

- 8d897ef18: NVIDIA's present timing under Wayland gives refreshDuration 0 and refreshInterval 0; [pace] read
  refresh_ms=0.000 on_time=0. It now judges by the display's own rate there (refresh_ms=4.167 at 240 Hz, 16.667 at 60 Hz).
- 2b791b5ac: under X11 present wait's stamps hold the display clock's grid only now and then; a step the host's clock ran was
  run again when the grid came back (61 to 62 steps a second at 240 Hz).
- d89e677c9: with no present wait and no present timing (NVIDIA, its quirk; P-344) the presents' proof never heard a present
  and held every present at 48 Hz to the end: 47 to 48 steps a second at 60 Hz.
- 97eb97d59: while the proof holds the presents at its probe rate the steps leave the vsync grid for the host's clock, as
  Direct3D's schedule does. (Its runs counted the display clock's drops only; the host clock's went on, which ec079cf90 ends.)
- cca20d45a: KWin at 60 Hz shows a picture 31 to 33 ms after its present (its present timing there is refused: its times fall
  ahead of the presents, "present timing refused after 9 reports"). Waiting for the last picture shown before queuing the next
  made 30 pictures a second and the display clock dropped the steps left behind. The pictures in flight now follow the waits'
  cadence: two at 60 Hz, three on the scaled 59.96 Hz mode, one at 240 Hz. (The figures marked "before" in its message are
  from the change's first version; the table above has the branch before it.)
- ec079cf90: the proof held presents at 1.25 mode periods, 48 a second on a 60 Hz mode, under the game's 60 steps; a step waits
  for the render thread to take the picture before it, so the steps were held to 48 a second and the host's clock dropped a
  quarter second every 1.3 s for as long as the proof ran (5 s where it answered, 12 to 15 s where it did not). On Vulkan the
  proof now runs only on modes of 75 Hz or more. It also ended two faults seen only while it ran at 60 Hz: an answer of
  "variable" on the fixed 59.96 Hz mode (one Intel run of two) and NVIDIA's first 20 s there at 50 steps a second.
- fcc0f4356: Intel's present wait under X11 returns anywhere in a 240 Hz refresh (0.75 to 3.5 ms after the earliest, 10th to
  90th percentile; 38 % of the gaps off the grid); the grid fitted to such stamps wandered and the steps followed it. Stamps
  off refreshes now give no grid and the host's clock runs the steps. NVIDIA's stamps on the scaled 59.96 Hz mode (PRIME) are
  of the same kind and now run on the host's clock too (60.0000).
- 021e9d4eb: some runs of Intel's stamps under X11 at 239.94 Hz passed that judgement: a wait that returns at once gives no
  stamp, so they came in short runs between pauses, and some runs echoed the presents' own cadence. When the grid came on, the
  steps moved 1.2 to 1.5 ms later onto it and the stamps went with them (every fourth gap off once the steps followed): 59.92
  to 59.98 in those windows. Measured (debug build, every stamp), 90 % of present wait's gaps within 0.12 to 0.14 ms under
  Wayland at 60 Hz, 0.33 ms under X11 at 60 Hz, 1.0 to 1.7 ms under X11 at 239.94 Hz. Present wait's stamps (not present
  timing's) now give a grid only after 64 gaps in a row within an eighth of a period (one loose at most), only where the
  mode's whole history holds that share too, with a probation of 32 gaps after; lost, it stays lost on the mode; a load's
  stamps are a pause. Steps taken one rule at a time, each tried on the hardware: the first judgement alone still let 1 run
  in 5 take the grid for 20 to 36 steps, then 1 in 8 for 65; the probation cut that to 15 steps in 3 runs of 8; the history
  ended it (0 in 11). Intel at 60 Hz under X11 lost its grid for a whole run once with a load's stamps judged (in the runs
  whose stamps were recorded, the only loose ones at 60 Hz were a load's); with them a pause, on it in every run.
- 564cb974d: under X11 no picture's moment is reported (no present timing), so [pace] had no period: refresh_ms=0.000. It now
  gives the display's stated period (4.168 at 239.94 Hz) with displayed=0, so the gate can hold the pictures shown against the
  rate asked; on_time, missed and doubled stay unjudged there, as nothing on X11 says when a picture was shown.
- a9cf96bcd: each present waits for the one as many back as are in flight to be shown (present_in_flight.h), and each step
  waits for the render thread to take its list (render_queue.h). On the scaled 59.96 Hz mode KWin showed NVIDIA's (PRIME)
  pictures 30 a second for 1 to 2 s after the first scene (the debug build's trace: each present wait at three in flight
  blocked 32.8 ms, the presents 33.3 ms apart, the display clock's slots 16.7 ms apart), so every queued picture took its
  own wait, the steps fell 16.7 ms further behind each and a quarter second was dropped at 262 ms: 0 to 5 times a run, and
  once under X11 45 steps a second for 12 s. Not the GPUs (NVIDIA at 1605 MHz and 10 to 20 % busy, Intel's mostly asleep,
  sampled every 100 to 250 ms), not the processor (97 % idle from the first scene on), not the depth (a depth that jumps to
  three at once, 6 runs each, gave 11 and 16 drops: not kept). By midday the compositor took about 46 of NVIDIA's pictures
  a second at that mode throughout, and the build before the change ran 44 to 45 steps a second there. Now, on desktop
  Linux only (render_queue.h kPresentNewestOnly), a picture whose present would come before another present already queued
  is not presented; its list is walked (its operations, the pictures' history) and the present behind it shows the newest
  picture made. Not with in-between pictures, frame generation or a black present. Same build, the rule off against on:
  NVIDIA at 59.96 Hz under Wayland 43.6 to 45.2 steps a second and 22 to 26 drops a run (5 runs) against 59.999 to 60.002
  and 0 (11 runs), the compositor taking 459 of 601 pictures a window either way; under X11 1, 0 and 5 drops against 0 (4
  runs); NVIDIA at 60 Hz under Wayland 58.3 to 58.5 and 2 to 4 drops against 60.00 and 0. Elsewhere it takes pictures only
  while the render thread is behind, the load's catch-up above all: Intel at 59.96 and 60 Hz, both GPUs at 60 and 240 Hz
  under Wayland and X11, the default settings and FSR 3's frame generation, 0 drops and every picture of a steady window
  presented. Under Wayland at 240 Hz the pictures KWin shows a refresh late vary from run to run either way (Intel 95 to
  114 a window with the rule off, 38 to 116 on; NVIDIA 3 to 19 off, 19 to 45 on), with no picture left by the rule there.

The window after the load (the first one counted) varies under Wayland at 240 Hz: 59.991 to 60.012 on both GPUs, at
9ff536262 as now; later windows read 59.9998.

Variable refresh (run at cca20d45a): the panel's EDID gives Adaptive Sync 48 to 240 Hz. With KDE's VRR policy set to Automatic (and back to Never
after), windowed and full screen, Intel and NVIDIA at 240 Hz: 60 steps a second, 600 of 600 pictures on the vsync, 0 drops;
KWin's present timing gives refreshInterval 0 ("not known") and the presents' proof gives no answer (the game makes 60 pictures
a second, under the 192 Hz probe; presents under the probe rate are not counted). So variable refresh is not proved either way
here: no "[pacing] vrr" line, and nothing went wrong.

Open, found here, not fixed in this branch:

- [pace] under X11 judges no picture on time (564cb974d gives its period only): Vulkan on X11 reports no picture's moment,
  and present wait's return there is not one (above).

## Smaller findings, not fixed

- The package built on this machine needs glibc 2.44 (GLIBC_2.44, GLIBCXX_3.4.35): it is the build machine's. The release job builds
  on Ubuntu 24.04 (glibc 2.39). The AppImage holds no system library: outside it the program needs libc, libm, libgcc_s and
  libstdc++ only (ldd of every binary in the image).
- SDL 3.4.18's PipeWire camera: on PipeWire 1.6.12 its stream fails buffer negotiation (`error use input buffers: -22`) and SDL
  never learns it: no frame comes, the permission stays pending, and SDL_CloseCamera then waits forever on its device thread (a
  stand-alone SDL program does the same, so it is not Nebula's). SDL reaches it only where V4L2 cannot start (a sandbox) or with
  SDL_CAMERA_DRIVER=pipewire; the default is V4L2. SDL 3.4.22 (this system's) no longer hangs on the close, frames still none.
  The host never calls SDL_Quit, so the game's exit is not held; a mod on that path sees no frame and no ENDED.

- tools/gate's plan_test (G3.7's row list wants P-260 among the rows it closes) and scope_test (two cases on the mods suites
  in a landing and the nightly) fail on origin/main 0533e2f72 itself, before any change of this branch; tools/gate is outside
  this track and was not touched.

## The tests at the end (this machine, branch tip)

- The unit build (cmake/unit_tests.cmake, clang 23): 109 of 109 pass, galaxy_present_in_flight_tests among them; at 021e9d4eb
  with galaxy_launch_args_tests, galaxy_crash_log_tests, galaxy_pacing_tests and galaxy_vsync_grid_tests grown for the four
  fixes of 12-07 morning, each run against its planted faults; at a9cf96bcd galaxy_render_queue_tests too (the newest
  picture's rule, seven planted faults). The game build's ctest: 59 of 59 at a9cf96bcd.
- The game build's native tests (ctest): 59 of 59 pass.
- cargo test --release --locked -p nebula-import -p luma-validate: every suite passes (382 in nebula-import's main suite).
- driver_key_tests, built by hand: pass.
- tools/test_driver/tests: linux_install_paths_test.py, linux_install_windows_test.py and linux_appimage_test.py pass.
- tools/gate/tests/landing_test.py passes; plan_test.py and scope_test.py fail as on origin/main (above).

## What needs other hardware

- macOS and iOS: M-012's microphone and camera (AVFoundation), and P-363's refresh and ProMotion. This machine has neither.
- Android: P-363 on a display that is not 60 Hz, and 97eb97d59's change, which reaches Android's display clock too
  (display_clock.cpp's Android branch) and was not run on a device.
- A display that proves variable refresh: KWin's present timing gives no refreshInterval here and the game's 60 pictures a second
  are under the 192 Hz probe, so neither the system nor the proof said "variable" on this panel. An external VRR monitor at a
  lower top rate (144 Hz or under, probe 115 Hz or under), or a compositor that reports refreshInterval, would.
- NVIDIA in a native X11 session (Xorg, not Xwayland): the freezes the quirk was made for were reported there; this machine runs
  X11 only through Xwayland. The quirk stays at every version until such a run says otherwise.
- NVIDIA's drivers from 610.43 to 620.85.01, the versions between the last forum fix and this machine's.
- An AMD GPU (RADV and AMDVLK): nothing here ran on AMD.
- GNOME (Mutter) and wlroots compositors: only KDE Plasma's KWin was run; KWin's 31 to 33 ms at 60 Hz is its own.
- The release workflow's dry run in CI (the Ubuntu 24.04 build, glibc 2.39), the release's own proof for P-353's packages: the
  packages here were built on this machine and need its glibc 2.44.
- driver_key_tests in the Linux unit build: it is Windows-only there and was run here by hand.
