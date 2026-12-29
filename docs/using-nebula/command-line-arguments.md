---
title: Command-line arguments
shortTitle: Command-line arguments
intro: Launch Nebula from a terminal or shortcut with arguments that configure files, renderers, mods, benchmarks, and diagnostics.
contentType: reference
---

## About command-line arguments

Every Nebula executable accepts the same command-line arguments: `Nebula.exe` (Direct3D 12), `NebulaD11.exe` (Direct3D 11), `NebulaVk.exe` (Vulkan), and the SDL builds on Linux and macOS. Each argument consists of a flag followed by its value.

On Windows, the Start menu shortcut passes `--pak` and `--saves` automatically; on Linux, `nebula-launch` does the same. On Android, the app launcher also passes `--data` and `--module`.

Run `Nebula.exe --help` to print player and modder options and exit, or `Nebula.exe --version` to print the Nebula version, LumaCore version, and build commit (for example, `Nebula 2.0.0, LumaCore 1.5 (commit 0da99ff706)`) and exit. Neither flag starts the game or writes a log file.

## Files and folders

| Argument | Value | Default |
|---|---|---|
| `--pak FILE` | Path to the prepared game archive (`game.pak`). Required. | None |
| `--saves FOLDER` | Path to the saves directory. Required unless `--benchmark 1` is set. | None |
| `--module FILE` | Path to the game module library. | `smg_game.dll` (`libsmg_game.so` on Linux/Android, `libsmg_game.dylib` on macOS) next to the executable (or in `Contents/Frameworks` on macOS). In builds without mod support, only the plain module (`smg_game_plain`) is shipped beside the expected module path. |
| `--data FOLDER` | Nebula's data directory for shader caches, crash dumps, downloaded libraries (`vendor`), and settings (unless overridden with `--settings`). | `%LOCALAPPDATA%\Nebula` on Windows (a portable copy: `data` in its folder); `~/Library/Application Support/Nebula` on macOS and iOS; `$XDG_DATA_HOME/Nebula` or `~/.local/share/Nebula` on Linux (a [portable AppImage](installing-nebula.md#making-the-appimage-portable): the folder beside it); the app's private folder on Android |
| `--settings FOLDER` | Directory storing `config.ini` and `runtime_settings.ini`, alongside `Movies`, `TextureDumps`, and `mods`. | Same as `--data` |
| `--crash-dumps FOLDER` | Directory for crash dumps and crash reports. | `crashes` inside `--data` |
| `--shipped-mods FOLDER` | Directory containing bundled `.luma` files installed automatically at startup. Passed by the Android app after unpacking. | `luma/mods` in the program directory (`Contents/Resources/luma/mods` on macOS) |
| `--luma-facts FILE` | Placement facts file (`smg_game.luma-placement.json`) used by stage patches that reference object arguments by name. Passed by the Android app after unpacking. | `luma/smg_game.luma-placement.json` in the program directory, falling back to the file next to the cooker |

## Starting and renderer

| Argument | Value |
|---|---|
| `--renderer d3d12`, `--renderer vulkan`, or `--renderer d3d11` | Windows (`Nebula.exe`) only. Overrides the renderer configured in **Settings** for this session. Passing `vulkan` launches `NebulaVk.exe` and `d3d11` launches `NebulaD11.exe` (matching the CPU level) without initializing Direct3D 12. An explicit `--renderer` never falls back to another backend and persists across in-game restarts; the **Renderer** setting becomes read-only while active. |
| `--home 1` or `--home 0` | `1` displays the home screen (**Play**, **Settings**, **Benchmark**, **Quit**, and update notices) before the title screen. `0` (default) boots directly into the game. |
| `--safe-start 1` | Disables all mods for this launch only without changing your selections on the **Mods** page. Holding <kbd>Shift</kbd> during launch has the same effect. |
| `--seconds N` | Exits the game automatically after `N` seconds. |
| `--start-check N` | Verifies startup without requiring `--pak` or `--saves`. Opens the window and renderer, presents `N` blank frames, and exits: `0` if at least one frame presented, `3` if the renderer failed to start, `4` if no frame presented, `5` if the renderer stopped accepting frames, `6` (macOS) if the display clock failed, or `7` (Linux) if the final swapchain size does not match the window pixel size. This is the only mode that may fall back to a software renderer when no hardware GPU is available. |
| `--start-check-resize WxH` | Linux only, used with `--start-check`. Resizes the window to `W` × `H` points at the midpoint frame so exit code `7` validates live resizing. |
| `--module-check 1` | Verifies that Nebula can locate and load the game module without opening a window, renderer, or game files. Prints `module check: FILE loaded (...)` and exits `0`, or exits `3` with the system error (matching `NEB-S03`). Used by packaging checks (`platform/apple/check_module.sh`). |
| `--hidden 1` | Linux and macOS. Launches without showing a window and ignores keyboard, mouse, and controller input. Used by automated tests (equivalent to launching with a hidden window on Windows). |
| `--no-focus 1` | Windows only (ignored on other platforms). Shows the window without requesting keyboard focus and keeps the game running as if focused (without pausing, muting, or throttling). Used by automated tests that require a visible window. |

To select a GPU, use **Settings** or set `gpu=` in `config.ini`. Leaving `gpu=` empty selects the system's high-performance GPU.

To select a renderer persistently on Windows, open **Settings** > **System** > **Renderer** or set `renderer=` in `config.ini` to `d3d12`, `vulkan`, or `d3d11`. When set to `auto` or empty, Nebula tries Direct3D 12, then Vulkan, then Direct3D 11 in order. Switching GPUs resets the renderer to the newest backend supported by that GPU. If no GPU supports the chosen renderer, Nebula restarts with the next available backend and resets the saved setting to `auto`.

### About ray tracing presets

The **Ray Traced** look needs a GPU that supports ray tracing, with Direct3D 12 or Vulkan on Windows, Vulkan on Linux, or Metal on macOS 14 or later. It is not available with Direct3D 11 or on Android. It uses a denoiser that Nebula downloads once: see [The ray tracing denoiser](installing-nebula.md#the-ray-tracing-denoiser). With it, **Settings** > **Graphics** > **Ray tracing preset** chooses how much light is traced. The six parts of the tracer are listed right below it, each with its own level: **Sun shadows**, **Local and emissive lights**, **Sky and indirect lighting**, **Reflections**, **Water, glass and crystals** and **Volumetrics**. Each part can be Off, Low, Medium, High or Ultra.

In `config.ini`, `rt_preset=` takes a name, or a number for the four named presets:

| Number | Name | Sun | Lights | Sky | Reflections | Water and glass | Volumetrics |
|---|---|---|---|---|---|---|---|
| 0 | `low` | Medium | Low | Low | Low | Low | Off |
| 1 | `medium` | Medium | Medium | Medium | Medium | Medium | Medium |
| 2 | `high` | High | High | High | High | High | High |
| 3 | `ultra` | Ultra | Ultra | Ultra | Ultra | Ultra | Ultra |
| — | `custom` | `rt_sun` | `rt_lights` | `rt_sky` | `rt_reflections` | `rt_clear` | `rt_volumetrics` |

High is the default. Changing any part on the menu switches the preset to **Custom**, starting from the levels shown, and keeps the other five parts as they were. The preset stays Custom until you choose a named preset, even when the levels match one. The six `rt_` keys (`off`, `low`, `medium`, `high` or `ultra`) hold your custom levels. They are kept while a named preset is chosen, so choosing Custom again brings them back.

Any other `rt_preset=` value, including a number above 3, reads as High. A part level that is not one of the five names is ignored, and the part keeps its previous level. If a key appears twice, the last line Nebula can read wins.

Custom levels saved by Nebula 2.0.0 (`ray_tracing_custom=1` with `ray_tracing_sun=`, `ray_tracing_lights=`, `ray_tracing_gi=`, `ray_tracing_reflections=`, `ray_tracing_clear=` and `ray_tracing_volume=`) load as Custom, with each level kept exactly. A part with no line loads as High, as it did in 2.0.0. Nebula still writes those keys and `ray_tracing_quality=`, so an earlier version that reads the file runs the same levels.

### About safe starts

If Nebula crashes while mods are enabled, the next launch enters safe start automatically. If only mod code was active, only mod code is disabled. A safe start loads the plain game module without mod-code hooks and logs `game module: plain (safe start: REASON)`.

## Mods

| Argument | Value |
|---|---|
| `--import FILE-OR-FOLDER` | Imports a mod (`.luma`) or modpack (`.lumas`) identically to dragging it onto the game window and displays validator findings. Invalid packages are rejected. Repeat the flag to import multiple files. Used by **Open with** and `.luma` file associations. If Nebula is already running with the same settings folder, the running instance handles the import and comes to the foreground. A `nebula:` link passes only one mod's name: a letter or digit, then letters, digits, `-`, `_` and `.`, 64 characters at most. A link can also name a mod to download: `nebula:https://gamebanana.com/mmdl/FILE` (GameBanana's 1-Click Install, with or without `,TYPE,ITEM` after it) or a `.luma` in a release of one of Nebula's own GitHub repositories. Nebula shows the site and file, and downloads nothing until you choose **Install**. It then checks the file like any other import. A link with anything else in it opens nothing. |
| `--invite TEXT` | An invitation for a mod, kept until a mod asks for it (`system.take_launch_payload`), up to 4096 bytes. If Nebula is already running with the same settings folder, the text goes to the running game. Nebula never opens or runs the text. A `nebula:` link is kept the same way. Nebula does not register the `nebula:` link type with the system. |
| `--import-mod FOLDER-OR-ARCHIVE` | Imports one or more mods into the `mods` directory inside `--settings` after validating each package, printing JSON results containing `checked`, `refused`, and `findings` (`code`, `error`, `file`, and `text`). Rejects packages with validator errors. |
| `--remove-mod MOD-ID` | Removes an imported mod matching the `id` in its `luma.json`. |
| `--list-mods` | Prints all imported mods as JSON. |

## Dev Mode

LumaLink passes these flags automatically when you run `lumalink run`; you do not need to pass them manually. See [Reloading a mod while playing](../modding/how-tos/reloading-a-mod-while-playing.md).

| Argument | Value |
|---|---|
| `--dev-mode 1` | Enables Dev Mode. Requires `--dev-session`. |
| `--dev-session FILE` | Session file generated by LumaLink describing active test mods and the IPC connection back to LumaLink. |
| `--mandatory-mod FILE` | Keeps a `.luma` mod enabled at the top of the load order for the session (such as the dev toolkit). Repeatable. |
| `--dev-save NAME` | Selects session save handling: `isolated` (default; temporary session saves that leave your saves untouched), `main` (your regular saves), or `preset:120stars` (a 120-star save for testing late-game stages). |
| `--mod-dev MOD-ID` | Enables live hot-reload requests for `MOD-ID`. Repeatable. |

## Achievements

| Argument | Value |
|---|---|
| `--achievement-hook TARGET` | Streams each earned achievement as a JSON line to `jsonl:FILE`, `pipe:NAME`, or `socket:PORT` (`127.0.0.1` only). See [Achievements hook](../achievements-hook.md). |
| `--prepare --game FILE-OR-FOLDER` | Linux AppImage and Mac app only, as the first argument: prepares the game from your disc image without a window, then ends. RecompLauncher's setup screen uses it. See [RecompLauncher](recomplauncher.md#preparing-the-game). |
| `--rl-session SESSION` | Internal, Android only: RecompLauncher's session, handed from the app to the game. Elsewhere the launcher sets `RL_SESSION`. See [RecompLauncher](recomplauncher.md). |

## Diagnostics

| Argument | Value |
|---|---|
| `--diagnostics WHAT` | Comma-separated list of diagnostic recorders written to the log and `<data>/diagnostics`. Passing `1` enables the same set as **Settings** > **SYSTEM** > **Record** (frame timeline, frame and pointer monitors, present statistics, and per-pass GPU timings). See [Diagnostics](diagnostics.md). |
| `--timeline FILE` | Output path for the recorded frame timeline. Defaults to `diagnostics/timeline-PROCESS-ID.bin` inside `--data`. |
| `--version` | Prints the Nebula version, LumaCore version, and commit hash, then exits. |
| `--help` | Prints player and modder command-line options, then exits. |
| `--console-log 1` | Streams log output to the launching terminal (or opens a console window) instead of writing `logs/latest.log` in `--settings`. Automatically preserved if stdout is already redirected to a pipe or file. |
| `--gpu-validation 1` or `--gpu-validation 2` | Enables graphics API validation layers. `1` enables the Direct3D 12 debug layer or Khronos Vulkan validation layer (if installed). `2` additionally enables Direct3D 12 GPU-based validation. After a Direct3D 12 device loss, surviving objects are logged under `[D3D12-LIVE-OBJECT]`. Significantly reduces performance. |
| `--software-device 1` | Forces a software graphics adapter (Microsoft WARP on Direct3D 12/11, or a CPU Vulkan device). Exits non-zero with `[gpu] --software-device: no software device for RENDERER` if unavailable, without falling back to another renderer. Metal has no software device and always exits with this error. Intended for headless replay testing without a GPU; runs much slower than hardware rendering. |

## Benchmark

| Argument | Value |
|---|---|
| `--benchmark 1` | Runs the automated benchmark and exits. Plays stages listed in `benchmark.tsv` next to `game.pak` (or the built-in stage list), then profiles internal resolutions and optional passes using an in-memory blank save. Reads settings without modifying them, loads no mods, and does not read or write saves, Miis, achievements, or stats. |
| `--benchmark-out FILE` | Output JSON path when running `--benchmark 1`. Defaults to `diagnostics/benchmarks/benchmark-UTC-TIME.json` inside `--data` (with a companion `.frames` file). Nebula retains the 5 most recent runs. |

Completed benchmark runs exit with code `0` and write `"status":"complete"` alongside measurements, hardware details, and recommended settings.

You can also run benchmarks from **Settings** > **System** > **Benchmark**:

* **Run benchmark:** Returns to the title screen and measures eight built-in stages at your settings, frame rate limit and V-Sync included, on a blank in-memory save (unsaved progress in the current session is discarded). It does not read `benchmark.tsv` and recommends no settings; `--benchmark 1` does both. A top-left overlay displays the stage, step, and frame rate. Press <kbd>Esc</kbd>, **B** on a controller, or **Back** on Android to abort. When finished, Nebula returns to the title screen with your saves intact and opens the results.
* **Benchmark** (on the `--home 1` home screen): Runs the same benchmark flow.
* **Last result:** Displays the summary, frame-rate graph, per-stage breakdown, timing breakdown, hardware info, the settings you chose and what ran, and previous runs. Two runs of the same test can be compared.
* **Apply recommended:** Stages the recommended settings for you to apply, when the last run was a `--benchmark 1` run.
* **Send to developer:** Submits the latest result once (available in builds with reporting enabled).

## Diagnostics reports

| Argument | Value |
|---|---|
| `--report-enabled 1` | Exits `0` if this build supports sending diagnostic reports, or `2` otherwise. UI builds hide the send option when unsupported. |
| `--send-report FILE` | Encrypts a benchmark result to the developer public key and sends it once. Add `--with-log 1` to attach the tail of the latest log with file paths and usernames scrubbed. |
| `--send-report FILE --preview 1` | Prints the exact payload that would be encrypted without sending anything. |
| `--send-report FILE --save-sealed OUT` | Writes the encrypted report to `OUT` instead of uploading it. Pass `--public-key HEX` to encrypt to a custom public key. |

`--send-report` exit codes:

| Code | Meaning |
|---|---|
| `0` | Report sent. |
| `2` | Reporting is disabled in this build. |
| `3` | Input file rejected. |
| `4` | No internet connection. |
| `5` | Server rejected the report. |
| `8` | Report was already sent. |

## Internal restart arguments

Nebula passes these arguments internally when relaunching. Do not pass them manually.

| Argument | Value |
|---|---|
| `--gpu-start-retry N` | Retry counter when restarting after GPU memory exhaustion (maximum 5 attempts). |
| `--started-again N` | Total count of self-restarts for the current session. |
| `--start-again-of ID-TIME` | Windows only. Identifies the previous process being replaced. |
| `--imports-taken 1` | Marks `--import` arguments as already processed before restarting so they are not imported twice. |
| `--crash-report FILE` | Displays the crash report dialog for a terminated instance. |
| `--check-renderers` | Windows only. Probes supported renderers per GPU for the **Renderer** setting, prints results, and exits. |

## Arguments for building Nebula

These build-time flags must appear as the first argument and do not require `--pak`:

| Argument | Value |
|---|---|
| `--luma-describe FILE` | Loads the game module, exports its type rows as JSON to `FILE`, and exits (`0` on success, `2` if `FILE` cannot be written). Accepts `--module FILE`. Validated against `luma_types.json` by `tools/lumacore/compare_types.py`. |
| `--luma-services FILE` | Loads the game module, exports available mod services (name, version, and required permission) as JSON to `FILE`, and exits (`0` on success, `2` if `FILE` cannot be written). Accepts `--module FILE`. Built as `luma_services.json` alongside `luma_types.json` and validated by `tools/lumacore/check_services.py`. |
| `--report-keygen FOLDER` | Generates a diagnostic-report private key file in `FOLDER` and prints the matching public key for `diag_endpoint.h`. |
| `--open-report FILE --key KEY-FILE` | Decrypts and prints a sealed diagnostic report. Exits `7` if the file is invalid, encrypted for another key, or tampered with. |

## Further reading

* [Diagnostics](diagnostics.md)
* [Error codes](error-codes.md)
