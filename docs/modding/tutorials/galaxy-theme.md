---
title: Giving a galaxy new music
shortTitle: New music for a galaxy
intro: Play custom looping music in Good Egg Galaxy—and only there—with one audio file and three lines of LumaScript.
contentType: tutorials
example: galaxy-theme
---

## Introduction

In this tutorial, you will assign a custom looping music track to Good Egg Galaxy without affecting any other stage in the game. Most of the work is preparing the audio file; the mod itself consists of a sound asset, a short JSON descriptor, and three lines of LumaScript.

You will learn how to:

* Decide between replacing a game track and assigning music per galaxy.
* Add a looping audio asset and configure its `.sound.json` metadata.
* Set a galaxy's background music with LumaKit's `stage.music`.
* Validate audio cooking with `lumalink check` and verify playback in-game.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* A looping music track in WAV, FLAC, or Ogg Vorbis format, up to 60 seconds long. You can use the 8-second loop `GoodEggTheme.wav` included in the finished mod download.

## Choosing how to change music

Nebula supports two ways to customize background music:

| Approach | Scope | Code required | When to use it |
|---|---|---|---|
| **Replace a game track** | Plays everywhere the game uses that original track. | None | When you want a global remix across every stage that shares the track. See [Adding sounds and music](../how-tos/adding-sounds-and-music.md#replacing-the-games-music). |
| **Set a galaxy's music** | Plays only in the target galaxy (or a single star within it). | `stage.music` via LumaKit | When you want music scoped to one galaxy without altering other stages that share the original track. |

Because Super Mario Galaxy reuses several tracks across multiple stages, this tutorial uses `stage.music` so only Good Egg Galaxy changes.

## Step 1: Create the mod and add LumaKit

Create the mod folder and declare a dependency on LumaKit:

```sh
lumalink new galaxy-theme --id galaxy-theme --name "Good Egg Theme" --summary "Plays new music in Good Egg Galaxy." --author YOUR-NAME
lumalink add need lumakit galaxy-theme --version ">=1.2.0"
```

Replace `YOUR-NAME` with your name or handle.

## Step 2: Add the music file and sound descriptor

1. Copy your audio file to `galaxy-theme/layers/base/assets/GoodEggTheme.wav`.
1. In the same folder, create `galaxy-theme/layers/base/assets/GoodEggTheme.sound.json`:

   ```json
   {
     "kind": "effect",
     "file": "GoodEggTheme.wav",
     "bus": "music",
     "positioned": false,
     "loop": true
   }
   ```

Here is what each field configures:

* `"kind": "effect"` loads the track into memory (supported up to 60 seconds; use `"stream"` for multi-minute tracks).
* `"bus": "music"` routes the audio through the player's **Music** volume slider instead of **Sound effects**.
* `"positioned": false` plays the track at full stereo volume regardless of camera position.
* `"loop": true` restarts from the beginning when playback finishes. If your audio file already embeds loop points, omit `"loop"` so Nebula uses them. To loop a specific sample range, pass sample frames: `"loop": {"start": 64000, "end": 256000}`.

A sound's identifier is its path relative to `assets/` without `.sound.json`—in this case, `GoodEggTheme`.

> [!TIP]
> To avoid an audible click at the loop boundary, make the track length an exact number of musical bars (for example, 4 bars of 4 beats at 120 BPM equals exactly 8 seconds) and let notes fade cleanly before the end—or carry reverb tails smoothly across the loop point.

## Step 3: Assign the track to Good Egg Galaxy

Create `galaxy-theme/source/main.lum`:

```lumascript
use kit.stage

on start {
    stage.music("EggStarGalaxy", none, sound "GoodEggTheme")
}
```

Here is how each piece works:

* `use kit.stage` imports LumaKit's stage module.
* `stage.music` binds a custom track to a galaxy while the mod is enabled:
  * `"EggStarGalaxy"` is the internal stage name for Good Egg Galaxy.
  * `none` applies the track to every star in that galaxy. Pass a star number (such as `1`) to override only a single star—per-star calls take precedence over galaxy-wide calls.
  * `sound "GoodEggTheme"` is a checked asset reference. LumaLink verifies that `GoodEggTheme.sound.json` exists during the build.

When Mario leaves Good Egg Galaxy, the default music resumes for every other stage. When the player disables the mod, Good Egg Galaxy reverts to its original track on the next visit.

## Step 4: Build and validate the mod

Compile the script and validate the sound asset:

```sh
lumalink build galaxy-theme
lumalink check galaxy-theme
```

`lumalink check` cooks your audio file using the same pipeline the game uses, catching unsupported formats or malformed JSON before you launch Nebula. Confirm that the last line starts with `Errors: 0`.

## Step 5: Run the automated test

The finished mod includes `tests/theme`, which enters Good Egg Galaxy and verifies both that LumaKit reports your custom music playing and that the game marks the active track as looping.

Copy the `tests/` folder from the finished mod into `galaxy-theme/`, then run:

```sh
lumalink test galaxy-theme
```

Confirm that `tests/theme` reports `pass`.

## Step 6: Pack and play the mod

1. Pack the mod into a `.luma` file:

   ```sh
   lumalink pack galaxy-theme
   ```

1. Drag the `.luma` file onto the Nebula window and enable **Good Egg Theme** on the **Mods** page.
1. Enter Good Egg Galaxy and confirm that your track plays and loops cleanly.
1. Travel to another galaxy and confirm that its original music plays unchanged.

## Troubleshooting

* **No music plays in the galaxy**: Verify the stage name. `stage.music` expects internal stage file names (`EggStarGalaxy`), not display titles. To log stage names as you enter them, see [Hello Observatory](../get-started/learn-lumascript/01-hello-observatory.md).
* **The original galaxy music still plays**: Confirm that **Good Egg Theme** is enabled on the **Mods** page and that `lumakit` appears in `needs` inside `luma.json`.
* **Audible click at the loop point**: A note or waveform is cut off at the end of the file. Fade the tail before the end or specify explicit sample frames with `"loop": {"start": ..., "end": ...}`.

## Quick check

How do you assign a different track to Star 2 of Good Egg Galaxy while keeping `GoodEggTheme` on every other star?

- **A.** Replace the game's original track file directly in `layers/base/files/`.
- **B.** Add a second sound asset and call `stage.music("EggStarGalaxy", 2, sound "SECOND-TRACK")` alongside the `none` call.
- **C.** Remove `none` and call `stage.music` separately for stars 1 through 6 only.

<details><summary>Check your answer</summary>

**Answer: B.** A `stage.music` call with a specific star number takes precedence over a galaxy-wide `none` call, so you only need to override Star 2.

</details>

### Try it yourself

Change `"bus": "music"` to `"bus": "sfx"` in `GoodEggTheme.sound.json` or adjust the **Music** volume slider in Nebula's settings to verify how audio bus routing affects your custom track.

## Next steps

* [Adding sounds and music](../how-tos/adding-sounds-and-music.md)
* [Adding a new galaxy](a-new-galaxy.md)
* [Writing part of a mod in C](jump-stats-in-c.md)
