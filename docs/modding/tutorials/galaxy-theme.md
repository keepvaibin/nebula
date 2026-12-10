---
title: Giving a galaxy new music
shortTitle: New music for a galaxy
intro: Play your own music in Good Egg Galaxy, and only there, with one sound file and three lines of code.
contentType: tutorials
example: galaxy-theme
---

## Introduction

In this tutorial, you give Good Egg Galaxy a new theme. Most of the work is the music itself: the mod is a sound file, a short description of how it plays, and three lines of code.

You learn how to:

* Add a sound to a mod and say how it plays.
* Make music loop without a gap.
* Set the music of one galaxy with LumaKit.
* Choose between replacing a game track and setting a galaxy's music.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* A piece of music as a WAV, FLAC or Ogg Vorbis file, up to 60 seconds long, made to loop. The finished mod includes an 8-second loop, `GoodEggTheme.wav`, if you want to start with that.

## Two ways to change music

A mod can change the game's music in two ways:

* **Replace a game track.** Your music plays everywhere the game plays that track. This needs no code. For more information, see [Adding sounds and music](../how-tos/adding-sounds-and-music.md#replacing-the-games-music).
* **Set a galaxy's music.** Your music plays in that galaxy, or in one of its stars, and nowhere else. This takes LumaKit's `stage.music`, and is what this tutorial does.

The game plays some tracks in more than one place, so replacing a track can change more than you meant. Setting a galaxy's music changes only that galaxy.

## Creating the mod

Create the mod, and add LumaKit to its needs:

```sh
lumalink new galaxy-theme --id galaxy-theme --name "Good Egg Theme" --summary "Plays new music in Good Egg Galaxy." --author YOUR-NAME
lumalink add need lumakit galaxy-theme --version ">=1.2.0"
```

## Adding the music

1. Put your music in `galaxy-theme/layers/base/assets/GoodEggTheme.wav`.
1. Beside it, create `GoodEggTheme.sound.json`:

   ```json
   {
     "kind": "effect",
     "file": "GoodEggTheme.wav",
     "bus": "music",
     "positioned": false,
     "loop": true
   }
   ```

* `"bus": "music"` makes it follow the player's **Music** volume, not **Sound effects**.
* `"positioned": false` plays it at full volume wherever the camera is, as music should.
* `"loop": true` starts it again from the beginning when it ends. If your file has loop points of its own, leave `loop` out and Nebula uses them. To loop a part of the file, give the two sample frames: `"loop": {"start": 64000, "end": 256000}`.

The sound's name is its path in `assets/` without `.sound.json`: here, `GoodEggTheme`.

### Making a clean loop

A loop is heard as one piece of music when its end leads straight back into its start. Two things help:

* Make the length a whole number of bars. At 120 beats a minute, 4 bars of 4 beats is exactly 8 seconds.
* Let every note die away before the end, or carry it over the loop point on purpose. A note cut off at the end clicks.

## Writing the code

Create `galaxy-theme/source/main.lum`:

```lumascript
use kit.stage

on start {
    stage.music("EggStarGalaxy", none, sound "GoodEggTheme")
}
```

* `use kit.stage` brings in LumaKit's stage module.
* `stage.music` says which music plays in a galaxy while the mod is on. The first argument is the galaxy's stage name, `EggStarGalaxy` for Good Egg Galaxy. The second is a star number, or `none` for every star. The third is your sound.
* `sound "GoodEggTheme"` names a sound of your mod. LumaLink checks that it exists when it builds the mod.

When the player leaves Good Egg Galaxy, the game's own music plays again. When they turn the mod off, Good Egg Galaxy has its own music back the next time they enter it.

To give one star its own music, add a second sound and call `stage.music` again with that star's number in place of `none`. A call for a single star wins over the call for the whole galaxy.

## Building and checking the mod

```sh
lumalink build galaxy-theme
lumalink check galaxy-theme
```

`check` cooks the sound as the game will, so a sound file the game couldn't read is an error here, before you play. The last line of the `check` output starts with `Errors: 0`.

## Testing the mod

The finished mod includes one test, `tests/theme`. It enters Good Egg Galaxy and passes when LumaKit logs that your music plays over the galaxy, and the game reports that the music playing loops.

To run the test, copy the `tests` folder from the finished mod into `galaxy-theme`, then run:

```sh
lumalink test galaxy-theme
```

## Playing the mod

1. Pack the mod:

   ```sh
   lumalink pack galaxy-theme
   ```

1. Drag the `.luma` file onto the game's window, and turn the mod on in the **Mods** page.
1. Enter Good Egg Galaxy. Your theme plays. Enter another galaxy, and its own music plays.

## Troubleshooting

* **No music in the galaxy**: check the stage name. Stage names are the galaxy's file names, not their titles. To find one, see [Hello Observatory](../get-started/learn-lumascript/01-hello-observatory.md), which logs the name of each stage you enter.
* **The game's music plays instead**: check that the mod is on in the **Mods** page, and that LumaKit is in its `needs`.
* **A click at the loop point**: a note is cut off at the end of the file. Let it fade out before the end, or set `loop` to the part that loops cleanly.

## Next steps

* [Adding sounds and music](../how-tos/adding-sounds-and-music.md)
* [Adding a new galaxy](a-new-galaxy.md), which gives a galaxy of your own its music the same way
* [Writing part of a mod in C](jump-stats-in-c.md)
