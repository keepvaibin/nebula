---
title: Diagnostics
shortTitle: Diagnostics
intro: Record runtime data—from frame times to file reads—to diagnose performance bottlenecks or faults.
contentType: reference
---

## About diagnostics

You do not need diagnostics for normal play. To capture diagnostic data, launch Nebula with `--diagnostics` followed by one or more comma-separated recorder names from the tables below (for example, `--diagnostics frames,gpu`).

Recorded files are written to the `diagnostics` directory inside Nebula's data directory and tagged with the process ID. Text summaries are written to the log. Without any recorder, Nebula keeps only the last 16,384 frame pipeline events in memory. It writes them to `slow-frame-PROCESS-ID-N.bin` when a frame takes over a second during play or the game stops responding, and keeps the newest eight of these files. For data directory paths, see [Command-line arguments](command-line-arguments.md).

## Recordings

| Name | Behavior and recorded data |
|---|---|
| `arbiter-late` | Pacing test flag (records nothing): reverts the dynamic resolution controller to reacting only to late frames and hard thermal limits, rather than tight frame budgets and rising thermal forecasts. Used for before/after comparisons. |
| `battery-ignored` | Android test flag (records nothing): reads the OS game mode without lowering render resolution in battery saver mode; battery-mode resolution checks must reject it. |
| `cold-store` | Linux and Android test flag: evicts `game.pak` pages from the OS page cache on open to simulate a cold boot. Combined with `loads`, page reads reflect real storage I/O. Has no effect on Windows. |
| `constants-watch` | Direct3D 11 test flag: runs a small per-frame compute pass to verify a numbered slice of the constant ring buffer. Mismatches log `[constants] watch` with expected and read values and fail the test run (enabled by the Direct3D 11 gate, ledger P-332). |
| `detail-steps` | Test flag (records nothing): steps the far scenery governor through its four levels and back, from all far scenery to none under 16 pixels (fading over 0.2 seconds), independent of GPU time. |
| `device-faults` | Captures GPU device-lost diagnostics: Direct3D 12 DRED breadcrumbs and page faults, or Vulkan vendor fault data written to `logs/device_fault_<vendor>_<device>.bin` next to settings. |
| `file-reads` | Logs every read and memory map of game files and the audio clock with its frame number. On Linux and Android, also reports cold page counts (`cold N of M pages`) requiring disk reads. |
| `frame-tails` | Logs a histogram of frame intervals every 2 seconds. |
| `frame-times` | Records individual frame times. |
| `gpu-passes` | Records per-pass GPU time and shader invocation counts (`gpu-pass-ms` and `gpu-stats` in present stats). Every 120 frame lists, logs draw-walk statistics (`[draw-counts]`): submitted items, draws, triangles, refined curved-surface triangles, pipeline/material/texture switches, and non-faded LOD/tessellation transitions by cause (`[pop]`). On Vulkan, logs framebuffer tile properties under `VK_QCOM_tile_properties` (`[vk-tiles]`), scene-target pass splits (`[vk-pass-split]` alongside `[vk-gpu]`), and driver-exposed GPU counters (`[vk-counters]`). |
| `gpu-ramp` | Pacing test flag (records nothing): injects synthetic GPU work scaling linearly from 0 ms to 24 ms at full resolution over 40 seconds before resetting, scaled proportionally by render area to test dynamic resolution response. |
| `hdr-highlights` | When HDR output is enabled, overlays brightness heatmaps on screenshots and test captures: grayscale base with pixels above reference white colored yellow (up to 2×), orange (up to 4×), red (up to 8×), and magenta (above 8×). |
| `heaps` | Records everything included in `memory` plus process heap allocations grouped by block size. |
| `hint-share-N` | Android test flag (records nothing): sets the Android Performance Hint Session target to `N` percent (`10`–`100`) of the frame or step cycle. Default is `100`. |
| `images-min` | Android pacing test flag (records nothing): requests the minimum swapchain image count permitted by the display instead of adding one extra buffer, for latency A/B measurements. |
| `material-rows` | Cooked-model verification test: compares precomputed float material rows written by the importer against runtime values filled by the game, logging `[material-rows]` counts and `[material-rows] differ` on mismatches. |
| `memory` | Logs renderer resource usage every 600 frames: upload rings, texture tables, and a `[vram] breakdown` summary. |
| `old-governors` | Pacing test flag: restores separate frame-generation and dynamic-resolution governors for A/B comparison against the unified controller. |
| `pace-fault` | Pacing test flag: sleeps the render thread for 4 display refreshes (67 ms at 60 Hz, 33 ms at 120 Hz) every 2 seconds, logging `[pace-fault] firing N` to verify that `tools/gate/pace.py` catches stutters. |
| `pace-depth` | Pacing test flag (records nothing): on Vulkan with display timing (such as Android), schedules every present one refresh later than normal so `tools/gate/frametimeline.py` verifies detection of a 3-refresh queue depth at 60 Hz. |
| `pipelines` | Writes all created graphics pipelines on exit to `pipelines-PROCESS-ID.bin` (read by `tools/dev/site_pipelines.py`). |
| `pointer-latency` | Measures latency from a pointer selection event to the rendered frame displaying it. |
| `present-records` | On Vulkan with display timing (Android): writes per-present scheduling, presentation timestamps, and GPU/acquire/wait timings to `present-records-<process ID>.txt`. |
| `present-stats` | Logs presented frames, new game frames, and GPU/CPU times once per second. |
| `frame-plans` | Captures every 60th frame list's structure (pass types, targets, read/write keys, and pipeline state runs) into `frame-plans-<process>.txt`, reporting any mismatch between declared and host-derived keys on stderr. Contains no game assets; used as fixtures for `runtime/src/render/core/testdata/frame-plans`. |
| `programs-drawn` | Logs each unique shader program pair requested by a draw call once, with the number of textures the draw sets. |
| `profile` | Samples call stacks on the game and render threads every millisecond (up to 10 minutes) using the timeline clock, writing `game-profile-PROCESS-ID.txt` and `render-profile-PROCESS-ID.txt`. Symbolize with `tools/perf/game_profile.py` (use `--ranges` to filter by timeline interval). |
| `queue-past` | Android pacing test flag: applies `queue-two` throttling but treats frames as in-flight until delayed OS presentation reports arrive (5+ frames late), verifying tablet checks reject stalled queues. Logs `[platform] queue-bound` every 10 seconds. |
| `queue-two` | Android pacing test flag: holds submission while two earlier frames remain queued for presentation, logging `[platform] queue-bound` wait counts every 10 seconds for latency comparisons. |
| `rt-dropped-pictures` | Test flag (records nothing): with ray tracing on, leaves out one picture of every 120 and three in a row halfway between, as a machine short of time does. `rt-lamps` then counts the histories begun anew. |
| `ring-stress` | Test flag: recreates upload ring buffers every 5 frames to verify lifetime safety for in-flight frames. |
| `resolution-steps` | Test flag: enables dynamic resolution and steps through every resolution tier from full size to minimum upscaler scale and back (120 frames per step), logging each transition. |
| `scene-loads` | Logs scene transition phases, inputs, and placed objects. Any phase taking 1 ms or more includes disk page-read counts (Linux/Android), model/image registration time, and loaded file names. |
| `scene-pixels-off` | Profiling flag: clips 3D scene draws to a single pixel so remaining GPU time isolates vertex and draw-call overhead (output image is intentionally corrupted). |
| `first-start` | Test flag: simulates first-launch GPU calibration even when a settings file exists, timing the first 3D scene at two internal resolutions and logging `[settings] first start`. |
| `tight-whole` | Test flag: evaluates frame tightness against total queue completion time (pre-G10.14 behavior) rather than remaining GPU budget, for dynamic resolution A/B tests. |
| `frame-pass-split` | Vulkan profiling flag: ends and reopens the post-frame render pass after blitting the previous frame back into the scene target so `gpu-passes` times the blit separately from bloom, effects, and 2D UI (adds one image store/load). |
| `slot-spin` | Pacing test flag: enables spin-waiting at the end of render-thread frame waits even when display timing paces presentation, for CPU time comparisons. |
| `telemetry` | Publishes per-second frame counts to shared memory for `tools/telemetry`. |
| `timing-every` | Android pacing test flag (records nothing): queries OS present-timing history after every frame instead of every fourth frame. |
| `thread-cpu` | Logs per-thread CPU time and context switches every second. |
| `timeline` | Writes frame pipeline events on exit to `timeline-PROCESS-ID.bin` (or the path passed to `--timeline`), readable by `tools/perf/timeline_digest.py`, as are the `slow-frame` files. |
| `vote-always` | Android pacing test flag (records nothing): requests immediate display refresh-rate switches at 60 Hz and below even when visible mode switching occurs. |
| `vote-default` | Android pacing test flag (records nothing): submits refresh-rate hints as default game content rather than fixed-rate video content for A/B testing. |
| `vote-late` | Android pacing test flag: delays the refresh-rate request until 3 seconds after startup to verify tablet checks catch late mode votes. |

## Sets

Predefined sets enable multiple recorders at once:

| Set | Enabled recordings |
|---|---|
| `0` | None |
| `1` | `timeline`, `frame-tails`, `pointer-latency`, `present-stats`, and `gpu-passes` (identical to **Settings** > **SYSTEM** > **Record**) |
| `frames` | `timeline`, `frame-tails`, `pointer-latency`, `present-stats`, and `frame-times` |
| `gpu` | `gpu-passes` |
| `loads` | `scene-loads` and `file-reads` |
| `threads` | `thread-cpu` and `profile` |

> [!TIP]
> To dump textures while playing, enable **Dump textures** under **Settings** > **Graphics**. Dumped textures are written to `TextureDumps` next to `config.ini`.

## Start-up lines in the log

Every launch logs startup milestones as `boot:` lines measured in milliseconds since process creation—covering game data, module loading, renderer initialization, game boot, first frame, and title screen. Renderer sub-steps are logged as `[boot] renderer` lines in milliseconds.

## Pacing

Every 10 seconds during gameplay, Nebula writes a `[pace]` summary line to the log on all platforms and renderers:

| Field | Description |
|---|---|
| `steps_per_second` | Simulation rate: game steps divided by elapsed window time. |
| `pictures`, `displayed`, `unreported`, `generated` | Total presented frames, frames confirmed displayed by the OS/renderer, frames lacking a timing report (normal when Android drops older timing entries), and interpolated/generated frames. |
| `on_time`, `missed`, `doubled` | Frames displayed at the requested refresh interval, refreshes held longer than requested, and frames dropped before display. |
| `animation_within_1ms`, `animation_p99_us` | Consistency between simulated game time and actual display time relative to the window's baseline offset. |
| `delay_avg_us`, `delay_p99_us` | Latency from the start of a game step to its presentation on the display. |
| `render_*`, `generated_render_*` | Render-thread work time per standard or generated frame. |
| `step_work_*` | Game-thread work time per step before waiting for the next step. |

Display timestamps come from swapchain frame statistics on Direct3D 12/11, present or display timing on Vulkan, and drawable presentation times on Metal. On backends without display timestamps, `displayed` stays lower than `pictures`. Run `tools/gate/pace.py run` to execute the real-time pacing suite (`tests/pace`) against target thresholds.

## Testing

Automated game tests use the harness format (`test.json`), executed via `tools/lumacore/luma_test.py` with the test extension (`--extension`), a hidden window, and muted audio. Test steps drive inputs, menu navigation, screenshots, window resizes, and device losses, validating facts and log output against `expect` rules. Run the full suite with `tools/gate/gate.py`. None of these tools are required to play Nebula.

| Path | Scope |
|---|---|
| `tests/engine` | Core engine tests: startup, device loss, window sizing and live resizing, sequential frame captures, Luigi stage loads, and save files. |
| `tools/gate/gate_tour.py` | Runs the galaxy tour (`tools/verify/tours/tour_enterable.txt`) as harness tests. |
| `tests/mods` | Mod engine tests (`tools/lumacore/mod_tests.py`). |
| `tools/gate/pictures.py` | Manages and compares approved reference screenshots per test and renderer. |

On Android, run tests on a connected device with `luma_test.py run ... --device <adb serial>`. Tests execute inside a separate package (`dev.nebula.galaxy.test`, built with `platform/android/build_apk.ps1 -Debuggable -Harness ...`) managed by `tools/lumacore/luma_test_android.py prepare` and `remove`, leaving your regular Nebula installation untouched.

A test's `settings` array accepts any setting key listed in `tools/verify/settings_args.py` (for example, `GALAXY_MAX_FPS=30`). Six additional test hooks are passed through environment variables read by the host at startup:

| Environment variable | Effect |
|---|---|
| `GALAXY_TEST_VRAM_BUDGET_MB` | Overrides the renderer's VRAM budget in MB regardless of reported GPU memory. |
| `GALAXY_TEST_DISC_DELAY_US` | Adds a fixed delay in microseconds before every game-file read to simulate slow storage. |
| `GALAXY_TEST_UNREADABLE` | Semicolon-separated list of case-insensitive filename suffixes whose reads always fail (for example, `.ast` fails all music streams). Logs the first failed read per suffix. |
| `GALAXY_TEST_READ_DELAY_STEPS` | Delays asynchronous stream read-ahead completions by `N` game steps for deterministic latency testing. |
| `GALAXY_TEST_MODS_SCREEN` | Forces the mod preparation screen and post-preparation restart even in hidden mode. |
| `GALAXY_TEST_MODS_CHANGED` | Treats installed mods as modified so preparation re-runs. |

Unrecognized environment variable names fail the test. Test audio output is written to `audio.wav` in the run directory (`GALAXY_AUDIO_WAV_DUMP`) without opening an audio device.

## Test tools

These utility scripts analyze artifacts produced by Nebula runs or the importer. Run any script without arguments to view its usage.

| Tool | Purpose |
|---|---|
| `tools/verify/compare_snapshots.py` | Compares two screenshot directories frame by frame. |
| `tools/verify/audio_compare.py`, `audio_bands.py`, `wavdiff.py`, `wavdrift.py`, `wavlag.py`, `wavshift.py` | Compare audio output across two runs. |
| `tools/verify/store_check.py`, `pakfiles.py`, `pak_compressed.py`, `audiocheck.py`, `moviecheck.py`, `gstcheck.py` | Validate a `game.pak` against another archive or original disc source. |
| `tools/verify/objdiff.py`, `pe_sections.py` | Compare compiled object files or DLLs across builds. |
| `tools/verify/step_hash.py` | Compares deterministic simulation state across builds (`replay`) or logs (`compare`). Enabling `"hash": "on"` records a per-step `hash.step` digest of every live actor's name, transform, velocity, gravity, and nerve step (`"hash": "detail"` also logs `hash.actor`). Gate tours verify that Direct3D 12 matches `tests/replays` and that all other renderers and Android match Direct3D 12 (`check`; update baselines with `record`). |
| `tools/perf/threadprof.py` | Externally samples hot functions on a target thread using its PDB symbols. |

Fatal errors log stack frames—and thread dumps log each thread's stack at its last wait—as module-relative offsets. Resolve them using the game module's link map.

## Further reading

* [Command-line arguments](command-line-arguments.md)
* [Error codes](error-codes.md)
