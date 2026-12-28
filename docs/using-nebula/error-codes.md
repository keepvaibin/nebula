---
title: Error codes
shortTitle: Error codes
intro: Look up what an error code means when Nebula stops and learn how to resolve it.
contentType: reference
---

## About error codes

When Nebula stops unexpectedly, it displays an error code and writes a crash report. Where it goes depends on the system:

* **Windows:** `%LOCALAPPDATA%\Nebula\crashes` (a portable copy: `data\crashes` in its folder). Each report consists of two files:
  * A `.txt` file containing the error code, enabled mods, and technical details.
  * A `.dmp` minidump file for developer analysis.

  Attach both files whenever you file a bug report.
* **Linux:** the report is written into the log, `~/.local/share/Nebula/logs/game.log` (or `$XDG_DATA_HOME/Nebula/logs/game.log`; a portable copy: `logs/game.log` in its data folder). The run before it is kept as `game.previous.log`. Attach the log.
* **macOS:** the same, in `~/Library/Application Support/Nebula/logs/game.log`.
* **Android:** the report is written into the game's log. In the Nebula app, open **Settings** and choose **Share the game's log**, or choose **Share the log** on the message shown after the game stops.
* **iPhone and iPad:** the report is written into the game's log inside the app's private folder, which the Files app does not show.

A folder given with `--data` replaces the data folder in each of these paths.

Report filenames include the timestamp (down to the millisecond), process ID, and a sequence counter so reports never overwrite each other.

### What a dump holds

A `.dmp` file captures only the data needed to diagnose where Nebula stopped: thread call stacks, memory referenced by those stacks, and the list of loaded modules. Full directory paths are stripped from module names so your Windows username is not exposed.

If a crash occurs inside a graphics driver or third-party overlay rather than Nebula, the root cause often resides in that module's private memory. Nebula excludes that memory by default because it may contain session data. To capture full dumps when requested by developers, create an empty file named `full-dumps.txt` in the `crashes` folder. Delete `full-dumps.txt` afterward to return to smaller, scrubbed dumps.

> [!WARNING]
> Full dumps created with `full-dumps.txt` are significantly larger and may contain personal data from your session. Only enable them when diagnosing driver or third-party crashes.

## Game errors

| Code | Meaning | What to do |
|---|---|---|
| NEB-C01 | Game code crashed with no mods modifying the game. | Restart Nebula. If the crash repeats at the same point, submit a bug report with both report files. |
| NEB-C02 | The game triggered an internal assertion. The report quotes the assertion message. | Restart Nebula. If the crash repeats at the same point, submit a bug report with both report files. |
| NEB-C03 | Game code overflowed its call stack. | Restart Nebula. If the crash repeats at the same point, submit a bug report with both report files. |

## Mod errors

| Code | Meaning | What to do |
|---|---|---|
| NEB-M01 | The game crashed while mods were replacing files or running code (such as Riivolution or file mods). Active mods are listed in the report. | Disable your mods and retry. If the crash stops, re-enable mods one at a time to isolate the cause. |
| NEB-M02 | The game crashed within 15 seconds of reading a file supplied by a mod. The report identifies the mod and file. | Disable that mod, or verify that it supports your disc's region and game version. |
| NEB-M03 | The crash occurred inside mod code or inside game code called by a mod. The report identifies the mod (Windows only). | Disable that mod and send both report files to the mod author. |
| NEB-T01 | A texture pack image caused Nebula to stop while loading. The report names the file. | Remove the image from the texture pack, or re-export it as a valid PNG. |
| NEB-V01 | A replacement video file caused Nebula to stop during playback. The report names the file. | Remove the video file, or re-encode it as an H.264 MP4. |

> [!NOTE]
> Texture packs and replacement movies do not modify game code. A game crash when only texture packs or movies are active reports `NEB-C01` or `NEB-C02`, not `NEB-M01`.

## Graphics and memory errors

| Code | Meaning | What to do |
|---|---|---|
| NEB-G01 | The graphics driver reset the GPU (device removed, hung, or lost). | Update your graphics driver, disable frame generation, or lower the internal resolution. |
| NEB-G02 | The renderer encountered an unrecoverable error. The report quotes the error details. | Update your graphics driver. If the issue persists, submit a bug report with both report files. |
| NEB-G03 | An overlay, a recording program, or the graphics driver crashed inside the game's process (Windows only). The report names the file that failed. | Turn off overlays and recording programs, then update your graphics driver. If the crash repeats, submit a bug report with both report files. |
| NEB-R01 | Nebula ran out of memory. | Close background applications, change texture packs from **Preload** to **On**, or lower the internal resolution. |

> [!NOTE]
> With the Vulkan renderer on Windows, Nebula turns off the Vulkan layers of Mirillis Action!, Overwolf, Bandicam, Medal, Fraps, and Plays.tv for its own process, because they are known to crash games. These programs may not be able to record or draw over the game with this renderer. To keep their layers on, set the environment variable `NEBULA_KEEP_VK_LAYERS` to `1` before you start Nebula.

## Nebula errors

| Code | Meaning | What to do |
|---|---|---|
| NEB-N01 | Nebula's host runtime crashed (outside game code). | Restart Nebula. If the crash repeats, submit a bug report with both report files. |
| NEB-N02 | Nebula stopped on an unexpected runtime error. The report quotes the error. | Restart Nebula. If the crash repeats, submit a bug report with both report files. |
| NEB-N03 | Nebula terminated via an internal abort. | Restart Nebula. If the crash repeats, submit a bug report with both report files. |
| NEB-N04 | Nebula encountered an internal initialization error during startup. | Restart Nebula. If the crash repeats, submit a bug report with both report files. |
| NEB-N05 | Nebula stopped responding: no new frame was presented for 10 seconds while the window was visible. Nebula saves a `nebula-hang` dump and report and asks whether to restart. Minimized windows, system sleep, and attached debuggers do not trigger this check. | Select **Yes** to restart; progress up to your last save is preserved. If the hang repeats at the same point, submit a bug report with both report files. |

## Start-up errors

| Code | Meaning | What to do |
|---|---|---|
| NEB-S01 | Nebula could not find or open the prepared game archive (`game.pak`). | Open Nebula Setup and select **Repair**. |
| NEB-S02 | The prepared game archive (`game.pak`) is corrupted. | Run Nebula Setup again to rebuild `game.pak` from your disc image. |
| NEB-S03 | The game module is missing, blocked by the OS, or mismatched with this version of Nebula. The error title indicates the specific condition (`"A part of Nebula is missing"`, `"The system refused a part of Nebula"`, `"Windows Smart App Control blocked a part of Nebula"`, or `"Nebula's files do not match"`), and **Technical details** in the report lists the filename and OS error message. | Reinstall or update Nebula from the official download. On macOS, see `How to open Nebula.txt` in the download. If the OS still blocks it, report it with the `.txt` file. **Smart App Control (Windows error 4551):** Windows 11 Smart App Control only allows Authenticode-signed binaries, and this build is unsigned, so reinstalling will not clear the error. Either wait for a signed release or review Microsoft's warning before deciding whether to disable Smart App Control in **Windows Security** > **App & browser control** > **Smart App Control settings** (re-enabling it may require resetting Windows). On managed organization PCs, contact your IT administrator about App Control policies. |
| NEB-S04 | The selected GPU failed to initialize the renderer. | Update your graphics driver. On multi-GPU systems, switch GPUs in **Settings** > **SYSTEM** > **GRAPHICS CARD**. |
| NEB-S05 | Nebula could not parse its settings file. | Rename `config.ini` in Nebula's settings folder and restart Nebula to regenerate defaults. |
| NEB-S06 | Nebula received unrecognized command-line arguments. | Launch Nebula from its Start menu shortcut or application menu entry. |
| NEB-S07 | The game window failed to appear within 10 seconds, typically because an overlay, screen recorder, or graphics driver blocked window creation. | Update your graphics driver, close overlays and recording tools, and relaunch Nebula. |
| NEB-S08 | Windows failed to read `game.pak` from disk during gameplay (the drive may have disconnected, spun down, or developed faults). Nebula retries each failed read once before showing this error. | Verify the drive containing `game.pak` is healthy and connected, then restart Nebula. If it recurs, run **Repair** in Nebula Setup or move the game files to another drive. |

## Further reading

* [Diagnostics](diagnostics.md)
* [Command-line arguments](command-line-arguments.md)
