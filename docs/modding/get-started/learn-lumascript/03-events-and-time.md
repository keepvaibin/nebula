---
title: "Chapter 3: Events and time"
shortTitle: 3. Events and time
intro: Understand world steps versus display frames, react to specific stages by name, and add a live toggle option to Nebula's Mods menu.
contentType: get-started
---

## What you make

You will build a **Stage Clock** in the top-right corner that displays both elapsed stage time (in seconds) and how many frames Nebula has rendered since the stage loaded. Players can toggle the clock on or off directly from **Settings** > **Mods** without restarting the game.

## How it works

Super Mario Galaxy's simulation always advances in fixed **world steps** at exactly **60 steps per second**. Meanwhile, Nebula can render at any display refresh rate—60, 120, 144, or 360 FPS—using frame interpolation or frame generation:

```text
 time    ─────────────────────────────────────────────►
 steps   │         │         │         │               60 per second (always)
 frames  │    │    │    │    │    │    │    │          matches display / frame limit
```

Pick the right event handler for the job:

| Handler | When it runs | Best used for |
| --- | --- | --- |
| `on step` | Every simulation tick (60/sec, pauses with the game) | Timers, physics, cooldowns, gameplay counters |
| `on frame` | Every rendered frame | HUD updates, reading player inputs |
| `on play` | Every rendered frame of active gameplay (skipped in menus/cutscenes) | Live HUD readouts tied to Mario |

> [!WARNING]
> Never build a gameplay timer by counting `on frame` calls—on a 120 Hz display, it will run twice as fast! Always count `on step` (or use a `task` with `wait`, covered in Chapter 5).

## The script

### Step 1: Scaffold the mod and declare a toggle option

Create the mod, add LumaKit, and register a `toggle` option named `show_clock`:

```shell
lumalink new stage-clock --id stage-clock --name "Stage Clock" --summary "Shows how long you have been in a stage." --author YOUR-NAME
lumalink add need lumakit stage-clock
lumalink add option show_clock stage-clock --kind toggle --default true --name "Show the clock"
```

LumaLink adds the option to `stage-clock/luma.json`:

<!-- sample file: luma.json -->
```json luma.json
{
  "format": "1.1",
  "id": "stage-clock",
  "version": "0.1.0",
  "name": "Stage Clock",
  "summary": "Shows how long you have been in a stage.",
  "authors": [
    "YOUR-NAME"
  ],
  "game": {
    "id": "RMG",
    "regions": [
      "RMGE01",
      "RMGP01",
      "RMGJ01"
    ]
  },
  "nebula": ">=2.0.0",
  "needs": [
    {
      "id": "lumakit",
      "version": "*"
    }
  ],
  "options": [
    {
      "default": true,
      "key": "show_clock",
      "kind": "toggle",
      "name": "Show the clock"
    }
  ]
}
```

### Step 2: Write `source/main.lum`

Create `stage-clock/source/main.lum`. The script is organized into three parts:

1. **Declare state and the option:** `option show_clock: bool` binds directly to the `toggle` option in `luma.json` (verified at compile time), alongside `steps`, `frames`, and the optional `clock` HUD handle.
2. **Add a `show(shown: bool)` helper:** Creates the top-right HUD label when turned on, and removes it cleanly when turned off.
3. **Wire up the event handlers:** Reset counters in `on stage ready`, log when entering Good Egg Galaxy in `on stage "EggStarGalaxy"`, count simulation ticks in `on step`, update the HUD in `on frame`, and react live in `on option show_clock`.

<!-- sample file: source/main.lum -->
```lumascript source/main.lum
use kit.hud

option show_clock: bool

var steps: u64 = 0              // world steps: always 60 per second
var frames: u64 = 0             // rendered frames: scales with refresh rate
var clock: hud.Text? = none

fn show(shown: bool) {
    if shown and clock == none {
        clock = hud.text(hud.Corner.TopRight, "")
    }
    if not shown {
        if let c = clock {
            hud.remove_text(c)
        }
        clock = none
    }
}

on start {
    show(show_clock)
}

on stage ready {
    steps = 0
    frames = 0
}

on stage "EggStarGalaxy" {
    log "Good Egg Galaxy is ready"
}

on step {
    steps += 1
}

on frame {
    frames += 1
    if let c = clock {
        hud.set_text(c, "{steps / 60} s, {frames} frames")
    }
}

on option show_clock {
    show(show_clock)
}
```

Notice how cleanly everything fits together:

* **`on stage "EggStarGalaxy"`** targets one specific galaxy by its internal stage name (the `s.name` value you logged in [Chapter 1](01-hello-observatory.md)).
* **`on option show_clock`** fires live the instant the player toggles **Show the clock** in **Settings** > **Mods**—no restart required.
* **`steps / 60`** uses integer division, giving whole seconds cleanly.

## Try it

1. Launch the mod with `lumalink run stage-clock` and enter Good Egg Galaxy.
2. Watch the top-right readout: seconds tick up once every 60 steps. If you enable 120 FPS or higher in **Settings** > **Graphics**, the frame count climbs faster while seconds remain exact.
3. Open **Settings** > **Mods** > **Stage Clock** and toggle **Show the clock** off. Return to the game—the clock disappears immediately.

## Quick check

Suppose a player enables Frame Interpolation and plays at 180 FPS for 10 seconds without pausing. Roughly what will the Stage Clock display?

* **A.** `10 s, 600 frames`
* **B.** `30 s, 1800 frames`
* **C.** `10 s, 1800 frames`

<details><summary>Check your answer</summary>

**Answer: C.** `on step` always ticks 60 times per second (600 steps = 10 seconds), while `on frame` runs once per rendered frame (180 × 10 = 1,800 frames).

</details>

## Challenge

Format the timer to show tenths of a second—for example, `"12.3 s"` (remember: 6 world steps equal 0.1 seconds).

<details><summary>Need a hint?</summary>

Write a helper `fn seconds(steps: u64) -> text`. Whole seconds are `steps / 60`, remaining steps are `steps % 60`, and tenths of a second are `(steps % 60) / 6`.

</details>

<details><summary>Show solution</summary>

```lumascript
fn seconds(steps: u64) -> text {
    return "{steps / 60}.{steps % 60 / 6} s"
}
```

Then update `on frame` to call `hud.set_text(c, seconds(steps))`. The modulo operator `%` gives the remainder after division: 75 steps is `1` second with `15` steps left over, and `15 / 6` is `2` tenths (`1.2 s`).

</details>

## Watch out

### Calling `wait` inside `on frame` or `on step`

`on frame` and `on step` must complete immediately on the current tick. Placing `wait` inside either fails at compile time:

<!-- sample: S0105 -->
```lumascript
var count = 0

on frame {
    count += 1
    wait 1 frames
}
```

```text
error S0105: `wait` cannot be here: only a task, a state's body or `enter`, a handler of start, a stage, an option or an event, and a game test can wait; make this a task (source/main.lum:5:5)
```

**Fix:** Move timed sequences into a `task`—you will build one in [Chapter 5](05-tasks-and-waiting.md).

### Defining duplicate `on step` handlers

A mod can have only one `on step` handler across its files. Adding a second fails with `S0109` and points to the first definition. Combine both pieces of logic inside one `on step` block (or extract helper functions and call them from it).

## Next

In [Chapter 4: Services and the HUD](04-services-and-hud.md), you will add a rebindable custom control, read button presses through the `input` service, and build a live speedometer panel.
