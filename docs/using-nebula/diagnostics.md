---
title: Diagnostics
shortTitle: Diagnostics
intro: Record what a run of Nebula does, from frame times to file reads, to find the cause of a slowdown or a fault.
contentType: reference
---

## About diagnostics

You never need diagnostics to play. To record a run, start Nebula with `--diagnostics` and one or more names from the tables below, separated by commas. For example, `--diagnostics frames,gpu`.

Files go to the `diagnostics` folder in Nebula's data folder, named with the process ID. Lines go to the log. For more information about the data folder, see [Command-line arguments](command-line-arguments.md).

## Recordings

| Name | Records |
|---|---|
| `arbiter-late` | A test of pacing: the controller of the picture size acts only on late pictures and on a device at its heat limit, as it did before it acted on pictures close to their time and on a rising heat forecast. It is the old way beside the new, for a before and after measure. Records nothing. |
| `battery-ignored` | A test on Android, not a setting: the game reads the system's game mode but does not lower its picture size in battery mode; the checks of the picture size in battery mode must refuse it. Records nothing. |
| `cold-store` | A test on Linux and Android, not a setting: the game file's pages are dropped from the system's file cache as Nebula opens it, so the run loads as after a restart of the device (with `loads`, each load phase's page reads count the drive reads). Windows keeps its cache. |
| `constants-watch` | A test, on Direct3D 11: once a frame a small compute job reads a numbered piece of the constant ring and writes back what it saw; a wrong read prints one line starting `[constants] watch` with what was written and what was read, and the test runner fails the run. The gate turns it on for its Direct3D 11 runs (ledger P-332). |
| `detail-steps` | A test, not a setting: the detail Nebula draws past the console's picture (what the camera sees past an actor's distance in the level, and the finer triangles of curved surfaces) steps from all of it to the console's picture and back, a few seconds a level, whatever the graphics card's time; each change fades over a fifth of a second. Without it a run of fixed steps draws all of it. Records nothing. |
| `device-faults` | For a lost graphics device: the Direct3D 12 breadcrumbs and page faults (DRED), or the Vulkan vendor's fault data in `logs/device_fault_<vendor>_<device>.bin` beside the settings. |
| `file-reads` | Each read and map of the game's files, and the sound clock, with the frame it happened in; on Linux and Android each read and map on a step also says how many of its pages were not in memory (`cold N of M pages`: those a read waits for the drive for). |
| `frame-tails` | A histogram of frame intervals every 2 seconds. |
| `frame-times` | Each frame's time. |
| `gpu-passes` | GPU time for each pass, and shader invocation counts (`gpu-pass-ms` and `gpu-stats` in the present statistics). Every 120 frame lists, what the draw walks drew against what the lists asked: items, draws, triangles, refined triangles of curved surfaces, and pipeline, material and texture changes (`[draw-counts]`), with the far and curved items that switched between two pictures with no fade, by cause (a camera cut, a fading form not made yet, a level change, a held screen, or a pop), the first pops of a run each named (`[pop]`). On Vulkan with `VK_QCOM_tile_properties`, each framebuffer's tile size and count, once (`[vk-tiles]`). On Vulkan, the GPU time of each scene target pass by what opened it (`[vk-pass-split]`, beside `[vk-gpu]`), and the GPU's own counters the driver offers, named once (`[vk-counters]`). |
| `gpu-ramp` | A test of pacing, not a setting: each picture costs more, from nothing to 24 ms at the whole picture size over 40 seconds, then from nothing again; a smaller picture size costs less in proportion to its area, so the controller of the picture size can answer it. Records nothing. |
| `hdr-highlights` | With HDR output, screenshots and test captures show where the picture goes past the white level: the picture in grey, and each brighter pixel yellow up to 2 times the white level, orange up to 4, red up to 8, magenta above. |
| `heaps` | Everything `memory` records, plus the process heaps by block size. |
| `hint-share-N` | A test of the performance hint on Android, not a setting: the hint session's target is N per cent of its cycle (a picture's slot, or the game step without in-between pictures), a whole number from 10 to 100. Without it the target is the whole cycle (100), which the A/B on the tablet kept. Records nothing. |
| `images-min` | A test of pacing on Android: the swap chain asks for the fewest pictures the display allows, not one more, for a before and after measure of the delay its queue adds. Records nothing. |
| `material-rows` | A test of the cooked models, not a setting: as each model loads, every constant row the importer wrote in final floats is compared with the row the game fills for the same material. A line `[material-rows]` for each model gives its counts; a row that differs has a line `[material-rows] differ` with both values. |
| `memory` | What the renderer holds every 600 frames: rings, texture tables and a `[vram] breakdown` line. |
| `old-governors` | A test of pacing: the number of frames between the game's frames and the dynamic resolution budget are chosen the way they were before one controller chose both. It is the old way beside the new, for a before and after measure. |
| `pace-fault` | A test of the pace checks, not a setting: the render thread sleeps four refreshes of the display (67 ms at 60 Hz, 33 ms at 120 Hz) once every 2 seconds, a stutter the pace checks (`tools/gate/pace.py`) must refuse. Each firing is a `[pace-fault] firing N` line of the log. |
| `pace-depth` | A test of the pace checks, not a setting: where pictures ask the display for their time (Vulkan with display timing, as on Android), every picture asks to be shown one refresh later than the game's lead gives, a queue one refresh deeper that the tablet's frame timeline rows (`tools/gate/frametimeline.py`) must show as three refreshes at 60 Hz. Records nothing. |
| `pipelines` | The pipelines the run created, written at exit to `pipelines-PROCESS-ID.bin`. `tools/dev/site_pipelines.py` reads it. |
| `pointer-latency` | The time from the pointer selecting something to the picture that shows it. |
| `present-records` | On Vulkan with the display's timing (Android): each timed present, with its number, the time it asks to be shown and when it was made, and each shown time the system reports back, one line each in `present-records-<process ID>.txt`; and for each frame, when it was handed to the GPU, when the GPU started it, had the screen's image and finished it, and how long the game waited for the image and for the frame before it. |
| `present-stats` | Presented frames, new frames, and GPU and CPU times, each second. |
| `frame-plans` | Every 60th frame list's shape (each pass's kind, target and what it reads, the keys it states it reads and writes, each run of like draws' pipeline state); a pass whose stated keys differ from the ones the host derives is named on the error output and the plans the renderer made of it, in `frame-plans-<process>.txt`. No game content. A tour's file is a fixture of the walk plan test (`runtime/src/render/core/testdata/frame-plans`).
| `programs-drawn` | Each pair of shader programs a draw asks for, once. A stage compiles only those. |
| `profile` | The game thread and the render thread, each sampled each millisecond with its callers, until the run ends (10 minutes at most), in `game-profile-PROCESS-ID.txt` and `render-profile-PROCESS-ID.txt`. Each sample carries the timeline's clock. `tools/perf/game_profile.py` names the game module's functions from its link map; `--ranges` keeps the samples inside given stretches of the timeline. |
| `queue-past` | A test of the pace checks on Android, not a setting: the same hold as `queue-two`, but a picture counts as waiting until the system's report of it arrives, which comes 5 or more pictures late, so pictures are held where nothing waits and shown late; the tablet's rows must refuse it. One `[platform] queue-bound` line every ten seconds. |
| `queue-two` | A test of pacing on Android: a picture is not handed to the display while two pictures before it are still waiting there, by the refresh each asked for against the display's next one. For a before and after measure of the delay. One `[platform] queue-bound` line every ten seconds, with the waits. |
| `ring-stress` | A test: the upload rings are made again every 5 frames, so a test run proves that old rings outlive every frame that reads them. |
| `resolution-steps` | A test: dynamic resolution is on and walks every step from the whole render size to the smallest the upscaler allows and back, 120 pictures each, whatever the GPU's time. Each change is logged. |
| `scene-loads` | The phases, presses and placed objects of each scene change. A phase of 1 ms or more is logged with the pages the system read from the drive in it (Linux and Android), its time in model and image registration, and the files it loaded. |
| `scene-pixels-off` | A test, not a setting: the game's draws in the 3-D views are cut to one pixel, so the GPU time left is their vertex and draw work. For a measure of where a frame's GPU time goes; the picture is wrong. |
| `first-start` | A test, not a setting: the run starts as a first start does although its settings file is there. The game times the first 3-D scene at two internal resolutions, picks one and saves it, with `[settings] first start` lines. |
| `tight-whole` | A test, not a setting: a picture counts as close to its time when it was ready late in the whole queue, as before G10.14, not when the GPU used most of the time the queue leaves it. For the A/B of dynamic resolution's response. |
| `frame-pass-split` | A test, not a setting (Vulkan): the pass after the frame ends once the frame is drawn back into the scene's new image and opens again, so `gpu-passes` times the draw-back apart from the bloom, effects and 2D layer. The split adds one store and one load of the image. |
| `slot-spin` | A test of pacing: the render thread spins the end of its wait for each picture, as it did before, also where the display holds the picture to its asked time. It is the old way beside the new, for a before and after measure of the render thread's CPU time. |
| `telemetry` | Frame counts in shared memory each second, for `tools/telemetry`. |
| `timing-every` | A test of pacing on Android, not a setting: the game reads the system's reports of when pictures were shown after every picture, not after every fourth. Records nothing. |
| `thread-cpu` | Each thread's CPU time and context switches, each second. |
| `timeline` | The frame pipeline's events, written at exit to `timeline-PROCESS-ID.bin`, or to the file `--timeline` names. `tools/perf/timeline_digest.py` reads it. |
| `vote-always` | A test of pacing on Android: at the game's own rates (60 and under) the game's request for the display's rate asks the system to switch at once, even where the switch shows. For a before and after measure. Records nothing. |
| `vote-default` | A test of pacing on Android: at the game's own rates the request for the display's rate is marked as a game's, not as a fixed source such as a video. For a before and after measure. Records nothing. |
| `vote-late` | A test of the pace checks on Android, not a setting: the request for the display's rate is made 3 seconds after the start, not before the first picture; the tablet's rows of the first seconds must refuse it. |

## Sets

A set turns on several recordings at once.

| Set | Recordings |
|---|---|
| `0` | None |
| `1` | `timeline`, `frame-tails`, `pointer-latency`, `present-stats` and `gpu-passes`. This is what **Record** on the **SYSTEM** page of the settings records. |
| `frames` | `timeline`, `frame-tails`, `pointer-latency`, `present-stats` and `frame-times` |
| `gpu` | `gpu-passes` |
| `loads` | `scene-loads` and `file-reads` |
| `threads` | `thread-cpu` and `profile` |

To dump the game's textures, turn on **Dump textures** in the **Graphics** settings. Nebula writes them to `TextureDumps` beside `config.ini`.

## Start-up lines in the log

Every start logs its steps as `boot:` lines, in milliseconds since the process was created: the game's data, the module, the renderer, the game, its first frame and the title screen. The renderer logs its own steps as `[boot] renderer` lines, in milliseconds for each step.

## Pacing

Every ten seconds of play the log has a `[pace]` line, on every platform and renderer, from what the game knows of its steps and the pictures it shows:

| Field | What |
|---|---|
| `steps_per_second` | The game's speed: steps over the window's own time. |
| `pictures`, `displayed`, `unreported`, `generated` | Pictures presented, those the renderer reported reaching the display, those with no report (not known, not missed: Android's past timings lose some records of pictures it showed), and in-between ones. |
| `on_time`, `missed`, `doubled` | Pictures shown the number of refreshes after the one before that was asked for; refreshes a picture stayed on longer; pictures never seen. |
| `animation_within_1ms`, `animation_p99_us` | The game time each picture shows against the moment it reached the display, against the window's usual gap. |
| `delay_avg_us`, `delay_p99_us` | From the start of the step a picture shows to its moment on the display. |
| `render_*`, `generated_render_*` | The render thread's time on each picture. |
| `step_work_*` | Each step's own work, from its start until the game waits for the next. |

The display's moments come from the swap chain's frame statistics on Direct3D 12 and 11, from present timing (or display timing on Android) on Vulkan, and from each drawable's presented time on Metal. Where a renderer cannot tell, `displayed` stays below `pictures`. `tools/gate/pace.py run` runs the pacing tests (`tests/pace`) in real time and writes each measure against its target.

## Testing

Every check that starts the game is a harness test: a `test.json` that `tools/lumacore/luma_test.py` runs with the test extension (`--extension`), hidden and without sound. The steps give the input, menu keys, pictures, window sizes and device losses; the game's facts and log lines are checked against the test's `expect`. `tools/gate/gate.py` runs them all. None of this is needed to play.

| Where | What |
|---|---|
| `tests/engine` | The engine's own tests: the start, device loss, window shapes and live resizing, pictures on frames in a row, stage loads as Luigi, save files. |
| `tools/gate/gate_tour.py` | The galaxy tour (`tools/verify/tours/tour_enterable.txt`) as harness tests. |
| `tests/mods` | The mod engine's tests (`tools/lumacore/mod_tests.py`). |
| `tools/gate/pictures.py` | The approved pictures of each test and renderer, checked exactly, and approved after review. |

On Android the same tests run on a device with `luma_test.py run ... --device <adb serial>`, in a separate test app (`dev.nebula.galaxy.test`, from `platform/android/build_apk.ps1 -Debuggable -Harness ...`) that `tools/lumacore/luma_test_android.py prepare` installs with a game.pak and `remove` uninstalls. The installed game is never touched.

A test's `settings` names the game's settings the way `tools/verify/settings_args.py` lists them, for example `GALAXY_MAX_FPS=30`. Four test hooks go to the game's environment instead, because the host reads them when it starts:

| Hook | Effect |
|---|---|
| `GALAXY_TEST_VRAM_BUDGET_MB` | The graphics memory the renderer takes as its budget, in MB, whatever the card reports. |
| `GALAXY_TEST_DISC_DELAY_US` | Each read of the game's files waits this long first, in microseconds: a slow drive. |
| `GALAXY_TEST_UNREADABLE` | The game's files whose every read fails, as a failing drive's does: names separated by `;`, each matched at the end of a file's name in any case (`.ast`: every stream of music). The host logs the first read of each. |
| `GALAXY_TEST_READ_DELAY_STEPS` | Each read ahead (a stream's blocks) is done this many game steps after it was asked: a drive's latency on the game's clock, the same on any machine. |
| `GALAXY_TEST_MODS_SCREEN` | A hidden start still shows the mods' preparing screen, and starts again after it, as a player's start does. |
| `GALAXY_TEST_MODS_CHANGED` | The game takes its mods as changed and prepares them again, as the Mods page makes it. |

Any other name is an error. The run's sound goes to `audio.wav` in its folder (`GALAXY_AUDIO_WAV_DUMP`, without opening the sound device).

## Test tools

These scripts work on files a run or the importer left; each prints its arguments when started without them.

| Tool | Use |
|---|---|
| `tools/verify/compare_snapshots.py` | Compares two folders of pictures, picture by picture. |
| `tools/verify/audio_compare.py`, `audio_bands.py`, `wavdiff.py`, `wavdrift.py`, `wavlag.py`, `wavshift.py` | Compare two runs' sound. |
| `tools/verify/store_check.py`, `pakfiles.py`, `pak_compressed.py`, `audiocheck.py`, `moviecheck.py`, `gstcheck.py` | Check a game.pak against another or against its source. |
| `tools/verify/objdiff.py`, `pe_sections.py` | Compare two builds' objects or DLLs. |
| `tools/verify/step_hash.py` | Plays the tour on two builds with the step hash on and names the first step and actor where they differ (`replay`), or compares two runs' hashes (`compare`). A test turns the hash on with a step `"hash": "on"`: after every step the fact `hash.step` hashes every live actor's name, position, rotation, scale, velocity, gravity and state step. `"hash": "detail"` writes each actor's values at that step (`hash.actor`). The gate plays its tours with the hash on: Direct3D 12's 20 recorded stops must match `tests/replays`, and every other renderer's and the tablet's stops must match Direct3D 12's (`check`). A change meant to change what the game does is recorded again from a gate's Direct3D 12 tour (`record`). |
| `tools/perf/threadprof.py` | Samples one thread's busiest functions from outside the process, with its PDB file. |

A fatal error logs its stack, and a thread dump logs each thread's stack at its last wait, as module offsets. Use the game module's link map to name them.

## Further reading

* [Command-line arguments](command-line-arguments.md)
* [Error codes](error-codes.md)
