---
title: 'Racing a ghost: a time trial with a replay viewer'
shortTitle: Ghost time trial
intro: Time every star attempt deterministically, save your fastest run to disk, race a Cosmic Mario ghost, and inspect replays with a free camera.
contentType: tutorials
example: ghost-time-trial
---

## Introduction

In this tutorial, you will build a complete time trial mod that records and replays Mario's runs on every star:

* **Deterministic timer**: A top-right timer starts when gameplay begins and stops the moment Mario collects the Power Star.
* **Persistent personal bests**: The fastest run for each star is saved inside the mod's private data folder so it persists across restarts.
* **Ghost racing**: On every subsequent attempt at that star, a Cosmic Mario ghost (`ObjectData/GhostMario`) traces your personal-best route step by step beside you.
* **Pause-menu replay viewer**: A **Replays** entry in the pause menu lists all saved runs and lets you watch any run with a free camera at speeds from `1/8x` to `8x`.

You will learn how to:

* Time attempts using simulation world steps (`on step`) so pause menus and differing monitor refresh rates never skew results.
* Record, encode, decode, and pose player tracks with `kit.replay`.
* Persist binary replay files and JSON metadata with `svc.fs`.
* Take over the camera with `kit.camera` and build playback controls.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* Completion of [Making a game mode: Balloon World](balloon-world.md) is recommended.

## Target folder layout

When finished, your mod folder will contain these files:

```text
ghost-time-trial/
  luma.json
  source/main.lum
  layers/base/merge/MessageData/messages.json   four UI lines across all 14 game languages
  tests/run/test.json                           records a run, saves best, and races the ghost
  tests/run-kept/test.json                      verifies the saved ghost persists after restart
  tests/viewer/test.json                        opens Replays from pause menu, changes speed, exits
```

This mod requires no custom models—it reuses the base game's `GhostMario` model directly.

## Step 1: Create the mod and add LumaKit

Create the project folder and add LumaKit to `needs`:

```sh
lumalink new ghost-time-trial --id ghost-time-trial --name "Ghost Time Trial" --summary "Times each star; a ghost runs your best time beside you. Replays in the pause menu." --author YOUR-NAME
lumalink add need lumakit ghost-time-trial
```

Replace `YOUR-NAME` with your name or handle. Optionally, add localized names and summaries for other languages with `lumalink add text LANGUAGE ghost-time-trial --name NAME --summary SUMMARY`.

## Step 2: Add localized UI text

Create `ghost-time-trial/layers/base/merge/MessageData/messages.json` (or copy the full 14-language file from the finished mod):

```json
{
  "lines": {
    "GhostTrial_Replays": { "default": "Replays", "fr": "Rediffusions", "ja": "リプレイ", "...": "..." },
    "GhostTrial_Title": { "default": "Saved runs", "...": "..." },
    "GhostTrial_None": { "default": "No saved runs yet.", "...": "..." },
    "GhostTrial_Unreadable": { "default": "This run cannot be read.", "...": "..." }
  }
}
```

In LumaScript, expressions such as `text "GhostTrial_Replays"` automatically resolve to the player's active game language (`fr` and `es` cover both North American and European regions).

## Step 3: Implement the time trial and replay viewer

`ghost-time-trial/source/main.lum` combines four subsystems:

1. **Attempt timing**: Hooks `startStagePlayFirst`, `startStagePlayRetry`, `exeSceneAction`, `requestPowerStarGetDemo`, and `requestStartGameOverDemo` to measure only active star gameplay.
2. **Recording and persistence**: Records Mario's pose via `replay.record(replay.What.Player)`, encodes finished tracks to `runs/<stage> <scenario>/<timestamp> <steps>.replay`, and updates `bests.json` whenever you beat a personal best.
3. **Ghost playback**: Loads the saved personal-best track at the start of an attempt and updates a `GhostMario` puppet on every `on step`.
4. **Interactive replay viewer**: Lists saved `.replay` files from the pause menu, hides Mario, activates `camera.free()`, and steps playback forward with D-pad speed controls.

Create `ghost-time-trial/source/main.lum` with this code:

```lumascript
use kit.replay
use kit.hud
use kit.menu
use kit.screen
use kit.camera
use svc.fs
use svc.time

// A star's best run: its length in world steps and the file that holds it.
struct Best { steps: u32, file: text }

var bests: map<text, Best> = {}            // "<stage> <scenario>" -> the best run
var armed = false                          // a stage started: the attempt begins with its play
var running = false                        // an attempt is being timed
var steps: u32 = 0                         // world steps since the attempt began
var star = ""                              // the attempt's star
var recorder: replay.Recorder? = none
var ghost: replay.Puppet? = none
var ghost_track: replay.Track? = none
var timer: hud.Timer? = none
var in_pause = false
var watching = false                       // a run is being played back
var watch_no: u32 = 0                      // the playback that is on; a new one or a stage start ends it
var view_puppet: replay.Puppet? = none
var view_camera: camera.Control? = none
var view_bar: hud.Text? = none
var view_track: replay.Track? = none

// The viewer's speeds, slowest first, and how the bar shows them.
let speeds: list<f32> = [0.125, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0]
let speed_names: list<text> = ["1/8x", "1/4x", "1/2x", "1x", "2x", "4x", "8x"]

fn star_now() -> text {
    return "{MR::getCurrentStageName() ?? ""} {MR::getCurrentScenarioNo()}"
}

fn two(n: u32) -> text {
    if n < 10 {
        return "0{n}"
    }
    return "{n}"
}

// World steps as minutes, seconds and hundredths, at 60 steps a second.
fn clock(n: u32) -> text {
    let seconds = n / 60
    return "{seconds / 60}:{two(seconds % 60)}.{two((n % 60) * 100 / 60)}"
}

on start {
    menu.add_pause_entry(text "GhostTrial_Replays", open_viewer)
    start load_bests()
}

task load_bests() {
    if let data = wait fs.read("bests.json") {
        bests = json.decode<map<text, Best>>(data) ?? {}
    }
}

// The attempt left behind: its recording thrown away, its ghost and timer gone.
fn end_attempt() {
    if let r = recorder {
        replay.discard(r)
    }
    recorder = none
    if let p = ghost {
        replay.remove(p)
    }
    ghost = none
    if let t = ghost_track {
        replay.free(t)
    }
    ghost_track = none
    if let t = timer {
        hud.remove_timer(t)
    }
    timer = none
    running = false
    armed = false
}

// A stage starts, or starts again after a miss: the attempt begins when its play does (after the opening camera and
// the star's start), so a skipped opening changes nothing.
hook after GameScene::startStagePlayFirst() {
    end_watch()
    end_attempt()
    armed = a_star_stage()
}

hook after GameScene::startStagePlayRetry() {
    end_watch()
    end_attempt()
    armed = a_star_stage()
}

// A galaxy with a player in it: not the file select, not the observatory.
fn a_star_stage() -> bool {
    if watching or MR::isStageFileSelect() or MR::isStageAstroLocation() {
        return false
    }
    return MarioAccess::getPlayerActor() != none
}

hook before GameScene::exeSceneAction() {
    if armed {
        armed = false
        begin_attempt()
    }
}

fn begin_attempt() {
    star = star_now()
    recorder = replay.record(replay.What.Player)        // the player's pose, every world step
    steps = 0
    running = true
    let t = hud.timer(hud.Corner.TopRight)
    hud.run_timer(t, false)                             // it shows the attempt's steps, set each step
    timer = t
    log fact "attempt" star
    if let best = bests.get(star) {
        start load_ghost(best.file)
    }
}

task load_ghost(file: text) {
    guard let data = wait fs.read(file), let track = replay.decode(data) else {
        return
    }
    if not running {
        replay.free(track)
        return
    }
    ghost_track = track
    ghost = replay.puppet(model "GhostMario")           // the game's Cosmic Mario model (ObjectData/GhostMario)
    log fact "ghost" track.frames
}

// One step of the world's play: the ghost at the step the player is at, the timer on by one. The steps the game runs
// with the pause menu open are not counted.
on step(now: time.Now) {
    if not running or now.state != time.State.Play {
        return
    }
    if let p = ghost, let t = ghost_track {
        replay.pose(p, t, steps)                        // hidden past the end of the best run
    }
    steps += 1
    if let t = timer {
        hud.set_timer(t, steps as u64)
    }
}

hook before GameSceneFunction::requestPowerStarGetDemo() {
    guard let r = recorder else {
        return
    }
    let track = replay.stop_recording(r)
    recorder = none
    running = false
    log fact "time" steps
    start keep(star, track, steps)
}

hook before GameScene::requestStartGameOverDemo() {
    end_attempt()
}

// The finished run written to disk; updates the star's best when faster than the stored record.
task keep(of: text, track: replay.Track, taken: u32) {
    let w = time.wall()
    let file = "runs/{of}/{w.year}-{two(w.month as u32)}-{two(w.day as u32)} {two(w.hour as u32)}.{two(w.minute as u32)}.{two(w.second as u32)} {taken}.replay"
    let data = replay.encode(track)
    replay.free(track)
    guard let written = wait fs.write(file, data) else {
        log "could not write {file}"
        return
    }
    log fact "kept" file
    if let old = bests.get(of) {
        if old.steps <= taken {
            return
        }
    }
    bests[of] = Best { steps: taken, file: file }
    guard let saved = wait fs.write("bests.json", json.encode(bests).bytes()) else {
        log "could not write bests.json"
        return
    }
    log fact "best" taken
}

hook after PauseMenu::appear() {
    in_pause = true
    log fact "paused" true
}

hook before PauseMenu::kill() {
    in_pause = false
    log fact "paused" false
}

fn open_viewer() {
    start choose_run()
}

// One row of the list: the star, the time, the day and hour it was run.
fn row_of(path: text) -> text {
    let parts = path.split("/")
    if parts.len() != 2 {
        return path
    }
    let name = parts[1].split(" ")
    if name.len() != 3 {
        return path
    }
    let taken = name[2].slice(0, name[2].len() - 7).parse_int() ?? 0
    let hour = name[1].split(".")
    if hour.len() != 3 {
        return path
    }
    return "{parts[0]}   {clock(taken as u32)}   {name[0]} {hour[0]}:{hour[1]}:{hour[2]}"
}

task choose_run() {
    let listing = wait fs.list("runs", 1) ?? ""
    var files: list<text> = []
    var rows: list<text> = []
    for line in listing.split("\n") {
        if line.ends_with(".replay") {
            files.push(line)
            rows.push(row_of(line))
        }
    }
    log fact "runs_listed" files.len()
    if files.len() == 0 {
        wait screen.message(text "GhostTrial_None")
        return
    }
    guard let i = wait screen.choose(text "GhostTrial_Title", rows) else {
        return
    }
    guard let data = wait fs.read("runs/{files[i]}"), let track = replay.decode(data) else {
        wait screen.message(text "GhostTrial_Unreadable")
        return
    }
    log fact "chosen" files[i]
    menu.close_pause()
    wait until not in_pause
    end_watch()
    start watch(track)
}

// The run played back: the camera free (the stick moves and turns it, 1 and 2 raise and lower it), right and left
// change the speed, B ends it. Watching ends the attempt in progress. While the pause menu is open it holds still.
task watch(track: replay.Track) {
    end_attempt()
    watch_no += 1
    let mine = watch_no
    watching = true
    if holds("player") {   // a task does not statically prove player preconditions
        MR::offPlayerControl()
        MR::hidePlayer()
    }
    let p = replay.puppet(model "GhostMario")
    let bar = hud.text(hud.Corner.Bottom, "")
    view_puppet = p
    view_camera = camera.free()
    view_bar = bar
    view_track = track
    var at: f32 = 0.0
    var speed = 3
    log fact "watching" true
    while watch_no == mine and at < track.frames as f32 {
        if not in_pause {
            if MR::isPressedFire(0) {
                break
            }
            if MR::isPressedRight(0) and speed < speeds.len() - 1 {
                speed += 1
                log fact "speed" speed_names[speed]
            }
            if MR::isPressedLeft(0) and speed > 0 {
                speed -= 1
                log fact "speed" speed_names[speed]
            }
            replay.pose(p, track, at as u32)
            hud.set_text(bar, "{speed_names[speed]}   {clock(at as u32)} / {clock(track.frames)}")
            at += speeds[speed]
        }
        wait 1 frames
    }
    if watch_no == mine {
        end_watch()
    }
}

// The playback ended: its figure, camera and bar gone, the player back. Nothing when none is on.
fn end_watch() {
    if not watching {
        return
    }
    watching = false
    watch_no += 1
    if let b = view_bar {
        hud.remove_text(b)
    }
    view_bar = none
    if let c = view_camera {
        camera.end(c)
    }
    view_camera = none
    if let p = view_puppet {
        replay.remove(p)
    }
    view_puppet = none
    if let t = view_track {
        replay.free(t)
    }
    view_track = none
    if holds("player") {   // verified here so any caller can end playback safely
        MR::showPlayer()
        MR::onPlayerControl(true)
    }
    log fact "watching" false
}
```

### Timing an attempt

`startStagePlayFirst` and `startStagePlayRetry` arm a new attempt whenever Mario enters a galaxy or retries after losing a life—ignoring the file select screen and Comet Observatory. Actual timing begins on the first call to `GameScene::exeSceneAction()`, after any opening camera flyover, so skipping intro cameras does not affect your time.

`on step(now: time.Now)` ticks only when `now.state == time.State.Play`, excluding pause time and keeping step counts identical across hardware. Collecting the star (`requestPowerStarGetDemo`) stops recording and saves the track, whereas `requestStartGameOverDemo` discards the attempt.

### Recording and saving runs

`replay.record(replay.What.Player)` captures Mario's transform every world step. When the run completes, `replay.stop_recording` yields a `replay.Track` and `replay.encode` serializes it into portable bytes. `fs.write` stores every completed run under `runs/STAGE STAR/DATE TIME STEPS.replay` and updates `bests.json` whenever a new record is set.

> [!NOTE]
> `svc.fs` operates exclusively inside your mod's isolated data directory, so this mod requires no user permissions.

### Showing the ghost

`replay.puppet(model "GhostMario")` spawns the base game's Cosmic Mario model as a puppet, and `replay.pose(p, track, steps)` places it at the recorded position and orientation for each step. Note that `replay.puppet` renders the model in a fixed static pose without playing Mario's animation clips, and automatically hides the puppet once `steps` passes the end of the track.

### Watching saved runs

Selecting **Replays** from the pause menu lists saved `.replay` files via `fs.list` and opens a modal picker (`screen.choose`). Choosing a run closes the pause menu, locks and hides Mario, spawns a free camera (`camera.free()`), and displays a playback bar at the bottom of the screen.

| Control | Action |
|---|---|
| Control stick | Move and turn the free camera |
| <kbd>1</kbd> / <kbd>2</kbd> | Raise or lower the free camera |
| D-pad Right / Left | Double or halve playback speed (`1/8x` through `8x`) |
| <kbd>B</kbd> | Stop replay playback and restore player control |

## Step 4: Build and validate the mod

```sh
lumalink build ghost-time-trial
lumalink check ghost-time-trial
```

Confirm that `lumalink check` finishes with `Errors: 0`.

## Step 5: Run the automated tests

The finished mod includes three automated tests:

| Test | What it verifies |
|---|---|
| `tests/run` | Walks Mario in Good Egg Galaxy Star 1, triggers the star cutscene at frame 300, verifies the saved time (`389` steps, `0:06.48`) and `bests.json`, then re-enters the galaxy and verifies the ghost tracks within 20 units of the recorded path. |
| `tests/run-kept` | Restarts Nebula with the files generated by `tests/run` and confirms the saved ghost loads on the first attempt. |
| `tests/viewer` | Opens **Replays** from the pause menu, plays the saved run, steps speed to `2x`, `4x`, and back to `2x`, and confirms <kbd>B</kbd> exits playback cleanly. |

Copy the `tests/` folder from the finished mod into `ghost-time-trial/`, then run:

```sh
lumalink test ghost-time-trial
```

Confirm that all three tests print `pass`.

## Step 6: Pack and play the mod

1. Package the mod:

   ```sh
   lumalink pack ghost-time-trial
   ```

1. Drag the `.luma` file onto the Nebula window and enable **Ghost Time Trial** on the **Mods** page.
1. Enter any galaxy and complete a star. Notice the top-right timer running from the moment you gain control.
1. Re-enter the same star and race alongside your Cosmic Mario ghost.
1. Press <kbd>+</kbd> and choose **Replays** to inspect your saved runs with the free camera.

## Quick check

Why does `ghost-time-trial` wait for `GameScene::exeSceneAction()` instead of starting the timer immediately inside `GameScene::startStagePlayFirst()`?

- **A.** `hud.timer` cannot be created inside `startStagePlayFirst()`.
- **B.** `exeSceneAction()` fires after the opening flyover and star intro, so skipping or watching the opening camera never changes a player's recorded time.
- **C.** `replay.record` only records while `in_pause` is `true`.

<details><summary>Check your answer</summary>

**Answer: B.** Arming in `startStagePlayFirst()` and starting the clock on the first `exeSceneAction()` excludes intro cameras, making every attempt directly comparable whether or not the player skips the opening.

</details>

### Try it yourself

Add `"16x"` (`16.0`) to both `speeds` and `speed_names` in `source/main.lum`, rebuild the mod, and fast-forward through a saved replay in the viewer.

## Next steps

* [Connecting to LiveSplit](livesplit-link.md)
* [LumaKit: replay](../reference/lumakit/replay.md)
* [File system service](../reference/services/fs.md)
