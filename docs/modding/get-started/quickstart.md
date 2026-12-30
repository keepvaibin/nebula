---
title: Quickstart for Nebula mods
shortTitle: Quickstart
intro: Build a working Nebula mod that counts Mario's jumps on screen, test it automatically in the game, and pack it into a .luma file.
contentType: get-started
example: first-mod
---

## Introduction

In this quickstart, you will create a complete Nebula mod from scratch. Your mod will display a live jump counter in the top-left corner of the screen, increment it each time Mario jumps, pass an automated in-game test, and package cleanly into a shareable `.luma` archive.

## Prerequisites

* **LumaLink** installed on Windows, Linux, or macOS. See [Installing LumaLink](installing-lumalink.md).
* **Nebula 2.1.0 or newer** installed via Nebula Setup if you want to run tests or play your mod locally. (`new`, `build`, `check`, and `pack` work without Nebula installed.)

## Creating the mod

1. Open a terminal and scaffold a new mod folder with `lumalink new`:

   ```shell
   lumalink new jump-counter --id jump-counter --name "Jump Counter" --summary "Counts Mario's jumps in the top left corner." --author YOUR-NAME
   ```

   Replace `YOUR-NAME` with your name or handle. This generates `jump-counter/luma.json` targeting Nebula `>=2.0.0` along with an empty `layers/base/` directory.

2. Add **LumaKit** as a dependency so your mod can draw HUD widgets:

   ```shell
   lumalink add need lumakit jump-counter
   ```

3. *(Optional)* Add localized metadata for another language. For example, to add German:

   ```shell
   lumalink add text EuGerman jump-counter --name "Sprungzähler" --summary "Zählt Marios Sprünge oben links."
   ```

   Nebula's interface supports 14 languages, while in-game dialogue uses the languages present on the player's disc. The downloadable example includes translations for every Nebula UI language.

## Writing the code

Create `jump-counter/source/main.lum` and add the following LumaScript module. Let's walk through its three parts:

1. **Import LumaKit's HUD module and declare module state** to hold the jump count and the HUD counter handle.
2. **Create the counter in `on start`** so it appears as soon as the mod initializes.
3. **Hook `Mario::tryJump()`** so every jump increments the counter, updates the HUD, and writes a line to the mod log.

```lumascript
use kit.hud

var jumps: i64 = 0
var counter: hud.Counter? = none

on start {
    counter = hud.counter(hud.Corner.TopLeft, 0)
}

hook before Mario::tryJump() {
    jumps += 1
    if let c = counter {
        hud.set_counter(c, jumps)
    }
    log "jump {jumps}"
}
```

> [!TIP]
> `counter` has type `hud.Counter?` (an optional value) because it starts as `none` before `on start` runs. `if let c = counter` safely unwraps it before calling `hud.set_counter`.

## Building and checking the mod

1. Compile your LumaScript code into native binaries:

   ```shell
   lumalink build jump-counter
   ```

   LumaLink compiles `source/main.lum` for every supported platform under `code/PLATFORM`. If there is a type or syntax error, the compiler stops and prints the exact file, line, and column.

2. Run the mod validator to verify the manifest, dependencies, and layout:

   ```shell
   lumalink check jump-counter
   ```

   LumaLink applies the exact checks Nebula runs on startup. Confirm that the summary ends with `Errors: 0`.

## Testing the mod

Automated tests launch Nebula hidden and silent, enter a stage, send scripted controller inputs, and check the mod log and screenshots.

1. Create `jump-counter/tests/jump/test.json`:

   ```json
   {
     "harness": 1,
     "name": "jump-counter",
     "about": "One jump in a galaxy shows 1 in the top left corner",
     "proves": ["script.build", "kit.hud"],
     "mods": ["../.."],
     "stage": { "name": "EggStarGalaxy", "scenario": 1 },
     "steps": [
       { "at": 20, "picture": "before" },
       { "at": 30, "hold": ["A"], "frames": 8 },
       { "at": 120, "picture": "after" },
       { "at": 130, "end": true }
     ],
     "expect": [
       { "log": "jump 1" }
     ]
   }
   ```

2. Run the test suite:

   ```shell
   lumalink test jump-counter
   ```

   LumaLink loads Good Egg Galaxy, captures a `before` screenshot at frame 20, holds <kbd>A</kbd> for 8 frames at frame 30, captures an `after` screenshot at frame 120, and checks that `jump 1` appears in the mod log. Open the printed run directory to inspect the captured screenshots.

For more information on writing test cases, see [Testing a mod](../how-tos/testing-a-mod.md).

## Playing the mod

1. Package your mod into a single `.luma` file:

   ```shell
   lumalink pack jump-counter
   ```

   LumaLink writes `jump-counter-<version>.luma` beside your mod directory.

2. Drag the `.luma` file onto the Nebula window, open **Settings** > **Mods**, enable **Jump Counter**, select **Apply**, and restart Nebula.
3. Load any galaxy and press <kbd>A</kbd> to jump. The counter in the top-left corner increments on every jump.

## Next steps

* [Learn LumaScript](learn-lumascript/index.md) for a step-by-step course covering variables, events, tasks, and hooks.
* [Making a small tweak](../tutorials/a-small-tweak.md) to build your next mod.
* [About LumaScript](../concepts/lumascript.md) and [About mod files and layers](../concepts/mod-files-and-layers.md) to understand the architecture.
