---
title: Playing a video inside a galaxy
shortTitle: A video in a galaxy
intro: Place an interactive screen in Good Egg Galaxy that plays a full-screen AV1 movie with audio when Mario walks up to it.
contentType: tutorials
example: a-video-in-a-galaxy
---

## Introduction

In this tutorial, you will place a screen object just ahead of Mario's starting point in Good Egg Galaxy. When Mario touches the screen, Nebula plays your mod's movie full screen with synchronized audio. Pressing <kbd>+</kbd> skips playback and resumes the game immediately where Mario left off.

You will learn how to:

* Transcode video and audio into Nebula's AV1/WebM + Ogg Vorbis movie format with FFmpeg.
* Register a movie asset using a `.movie.json` descriptor.
* Trigger full-screen playback with `svc.movie` and handle completion callbacks.
* Prevent repeated retriggers while Mario remains inside the trigger radius.

The finished mod download includes a placeholder `Screen.glb` model and a test video with an audio tone. You can swap in your own `.glb` and video files using the same names.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* [FFmpeg](https://ffmpeg.org/) installed if you want to convert your own video file.

## Target folder layout

When finished, your mod folder will contain these files:

```text
a-video-in-a-galaxy/
  luma.json
  source/main.lum
  layers/base/assets/Screen.glb
  layers/base/assets/movies/Trailer.webm         video stream: AV1 in WebM
  layers/base/assets/movies/Trailer.ogg          audio stream: Ogg Vorbis
  layers/base/assets/movies/Trailer.movie.json
  layers/base/patches/StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo.json
  tests/movie/test.json
```

## Step 1: Create the mod and add LumaKit

1. Scaffold the mod folder and add LumaKit to `needs`:

   ```sh
   lumalink new a-video-in-a-galaxy --id galaxy-screen --name "Galaxy Screen" --summary "A screen in a galaxy that plays the mod's movie when Mario walks up to it." --author YOUR-NAME
   lumalink add need lumakit a-video-in-a-galaxy
   ```

   Replace `YOUR-NAME` with your name or handle.

1. Optionally, localize the mod's name and summary across all 14 languages in `luma.json`:

   ```json luma.json
   {
     "format": "1.0",
     "id": "galaxy-screen",
     "version": "1.0.0",
     "name": "Galaxy Screen",
     "summary": "A screen in a galaxy that plays the mod's movie when Mario walks up to it.",
     "text": {
       "UsEnglish": {"name": "Galaxy Screen", "summary": "A screen in a galaxy that plays the mod's movie when Mario walks up to it."},
       "EuEnglish": {"name": "Galaxy Screen", "summary": "A screen in a galaxy that plays the mod's movie when Mario walks up to it."},
       "UsFrench": {"name": "Écran galactique", "summary": "Un écran dans une galaxie qui passe la vidéo du mod quand Mario s'en approche."},
       "EuFrench": {"name": "Écran galactique", "summary": "Un écran dans une galaxie qui passe la vidéo du mod quand Mario s'en approche."},
       "UsSpanish": {"name": "Pantalla galáctica", "summary": "Una pantalla en una galaxia que reproduce el vídeo del mod cuando Mario se acerca."},
       "EuSpanish": {"name": "Pantalla galáctica", "summary": "Una pantalla en una galaxia que reproduce el vídeo del mod cuando Mario se acerca."},
       "EuGerman": {"name": "Galaxie-Bildschirm", "summary": "Ein Bildschirm in einer Galaxie, der das Video der Mod zeigt, wenn Mario hingeht."},
       "EuItalian": {"name": "Schermo galattico", "summary": "Uno schermo in una galassia che riproduce il video della mod quando Mario si avvicina."},
       "EuDutch": {"name": "Melkwegscherm", "summary": "Een scherm in een sterrenstelsel dat de video van de mod speelt als Mario erheen loopt."},
       "UsPortuguese": {"name": "Tela galáctica", "summary": "Uma tela numa galáxia que passa o vídeo do mod quando Mario se aproxima."},
       "JpJapanese": {"name": "ギャラクシースクリーン", "summary": "マリオが近づくと、MODのムービーを流すギャラクシーのスクリーン。"},
       "KrKorean": {"name": "갤럭시 스크린", "summary": "마리오가 다가가면 모드의 영상을 틀어 주는 갤럭시 안의 스크린."},
       "CnSimpChinese": {"name": "银河屏幕", "summary": "马力欧走近时播放模组影片的银河屏幕。"},
       "TwTradChinese": {"name": "銀河螢幕", "summary": "瑪利歐走近時播放模組影片的銀河螢幕。"}
     },
     "authors": ["you"],
     "game": { "id": "RMG" },
     "needs": [{ "id": "lumakit", "version": ">=1.0.0" }],
     "layers": [{ "name": "base" }],
     "code": { "platforms": ["windows-x64", "linux-x64", "linux-arm64", "macos-arm64", "macos-x64", "android-arm64", "android-x64"]}
   }
   ```

## Step 2: Prepare the movie and screen assets

Nebula plays movies split into two streams—AV1 video in WebM (`.webm`) and Ogg Vorbis audio (`.ogg`)—linked together by a `.movie.json` descriptor.

1. Convert your source video with FFmpeg (or copy the pre-built trailer files from the finished mod):

   ```sh
   ffmpeg -i trailer.mp4 -c:v libsvtav1 -an Trailer.webm
   ffmpeg -i trailer.mp4 -vn -c:a libvorbis Trailer.ogg
   ```

1. Copy `Trailer.webm` and `Trailer.ogg` into `a-video-in-a-galaxy/layers/base/assets/movies/`.
1. Create `a-video-in-a-galaxy/layers/base/assets/movies/Trailer.movie.json`:

   ```json
   { "file": "Trailer.webm", "audio": "Trailer.ogg", "skip": true }
   ```

   Setting `"skip": true` lets players skip the movie at any time by pressing <kbd>+</kbd>.

1. Copy `Screen.glb` from the finished mod (or your custom model) into `a-video-in-a-galaxy/layers/base/assets/`.

## Step 3: Place the screen in Good Egg Galaxy

Create `a-video-in-a-galaxy/layers/base/patches/StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo.json` to place `galaxy-screen/LumaScreen` in front of Mario's starting point:

```json
{
  "patch": 1,
  "key": ["l_id"],
  "add": [
    {
      "name": "galaxy-screen/LumaScreen",
      "l_id": 9413,
      "pos_x": -3439.8, "pos_y": -13081.3, "pos_z": -15575.5,
      "dir_x": 0.0, "dir_y": 0.0, "dir_z": 0.0,
      "scale_x": 1.0, "scale_y": 1.0, "scale_z": 1.0,
      "Obj_arg0": -1, "Obj_arg1": -1, "Obj_arg2": -1, "Obj_arg3": -1,
      "Obj_arg4": -1, "Obj_arg5": -1, "Obj_arg6": -1, "Obj_arg7": -1
    }
  ]
}
```

## Step 4: Trigger movie playback on contact

Start by registering `LumaScreen` with a 150-unit body sensor and launching the movie when Mario touches it. Create `a-video-in-a-galaxy/source/main.lum`:

```lumascript
use kit.actor
use svc.movie

var playing: movie.Movie? = none

fn ended(e: movie.Event) {
    playing = none
    log fact "playing" false
}

fn near(screen: LiveActor) {
    if playing != none { return }
    // Full screen with its sound; + skips it.
    playing = movie.play((movie "movies/Trailer").name(), ended)
    log fact "playing" playing != none
}

on start {
    actor.define(actor.Kind {
        name: "LumaScreen"                     // placed in a stage as "galaxy-screen/LumaScreen"
        look: model "Screen"
        sensors: [actor.Sensor.Body(150.0)]
        on_touch_player: near
    })
}
```

Notice the compile-time asset check: `movie "movies/Trailer"` tells LumaLink to verify that `layers/base/assets/movies/Trailer.movie.json` exists during the build, so a typo fails at build time rather than failing silently in-game.

## Step 5: Re-arm playback only after Mario steps away

The version in Step 4 has one practical flaw: when the movie finishes or is skipped, Mario is still standing inside the 150-unit sensor, so `on_touch_player` fires again on the very next frame and traps the player in an endless replay loop.

Update `a-video-in-a-galaxy/source/main.lum` to add a `ready` flag and an `on_frame: watch` callback that re-arms the screen once Mario moves at least 300 units away:

```lumascript
use kit.actor
use svc.movie

var playing: movie.Movie? = none
var ready = true   // false from the start of a movie until Mario steps away from the screen

fn ended(e: movie.Event) {
    playing = none
    log fact "playing" false
}

fn near(screen: LiveActor) {
    if not ready or playing != none { return }
    ready = false
    // Full screen with its sound; + skips it.
    playing = movie.play((movie "movies/Trailer").name(), ended)
    log fact "playing" playing != none
}

// Once Mario has stepped away from the screen, touching it plays the movie again.
fn watch(screen: LiveActor) {
    if not ready and playing == none and not actor.near_player(screen, 300.0) {
        ready = true
    }
}

on start {
    actor.define(actor.Kind {
        name: "LumaScreen"                     // placed in a stage as "galaxy-screen/LumaScreen"
        look: model "Screen"
        sensors: [actor.Sensor.Body(150.0)]
        on_touch_player: near
        on_frame: watch
    })
}
```

Here is how the state transitions work:

1. Mario touches the screen (`ready == true`, `playing == none`). `near` sets `ready = false` and starts playback.
2. When the movie ends or the player presses <kbd>+</kbd>, `ended` clears `playing = none`, while `ready` stays `false`.
3. `watch` runs every frame until `not actor.near_player(screen, 300.0)` becomes `true`, then sets `ready = true` so Mario can touch the screen again to rewatch.

## Step 6: Build, test, and play the mod

Run the full verification pipeline:

```sh
lumalink check a-video-in-a-galaxy
lumalink build a-video-in-a-galaxy
lumalink test a-video-in-a-galaxy
lumalink pack a-video-in-a-galaxy
```

* Confirm `lumalink check` reports `Errors: 0`.
* `lumalink test` launches Nebula hidden with your mod and LumaKit, walks Mario into the screen, verifies that the movie's audio plays, presses <kbd>+</kbd> to skip, and prints `pass`.
* Drag the `.luma` file onto the Nebula window, enable **Galaxy Screen** on the **Mods** page, and enter Good Egg Galaxy. Walk up to the screen to play the video, press <kbd>+</kbd> to skip, walk away, and touch it again to verify it replays cleanly.

## Quick check

What happens if you remove the `ready` flag and `watch` callback from `source/main.lum`?

- **A.** The movie fails to compile with a missing asset error.
- **B.** As soon as the movie finishes or is skipped, `on_touch_player` fires again because Mario is still inside the screen's 150-unit sensor, restarting the movie immediately.
- **C.** Pressing <kbd>+</kbd> no longer skips the movie.

<details><summary>Check your answer</summary>

**Answer: B.** Mario's position does not change during full-screen video playback. Without `ready` and the 300-unit exit check in `watch`, `near` immediately restarts the video on the next frame after `ended` clears `playing`.

</details>

### Try it yourself

Set `"skip": false` in `Trailer.movie.json` to make an unskippable cutscene trigger, or shrink the reset distance in `watch` from `300.0` to `200.0` and feel how close Mario can turn around to retrigger playback.

## Next steps

* [Adding a new galaxy](a-new-galaxy.md)
* [Movie service](../reference/services/movie.md)
* [LumaKit: actor](../reference/lumakit/actor.md)
