---
title: "Chapter 4: Services and the HUD"
shortTitle: 4. Services and the HUD
intro: Add a rebindable player control, read input every frame via LumaCore services, and build a live speedometer panel.
contentType: get-started
---

## What you make

You will build a **Speedometer** panel in the bottom-right corner that displays Mario's current speed in km/h, a dynamic fill bar, and his top speed. Players can show or hide the panel with a custom keybind that appears right alongside Nebula's standard controls in **Settings** > **Controls**.

## How it works

Your mod interacts with the game through three layers:

```text
 your script
   │
   ├── Game functions    Mario::tryJump, MR::addStarPiece ...   (Chapter 7)
   │
   ├── Services          use svc.NAME
   │                     Engine capabilities added by Nebula:
   │                     custom controls, saves, audio, networking ...
   │
   └── LumaKit           use kit.NAME
                         High-level building blocks built on top:
                         HUD panels, player helpers, stages, cameras ...
```

Use **LumaKit** first whenever it covers what you need; reach for a **service** (`use svc.*`) when you want direct access to Nebula features like custom input actions.

Declaring a `key` option in `luma.json` registers a brand-new rebindable action on Nebula's **Controls** page. Your script reads that action each frame through `svc.input`.

## The script

### Step 1: Create the mod with a rebindable `key` option

Scaffold the mod, add LumaKit, and register a `key` option defaulting to D-pad Left (`dpad_left`):

```shell
lumalink new speedometer --id speedometer --name "Speedometer" --summary "Shows Mario's speed in a corner of the screen." --author YOUR-NAME
lumalink add need lumakit speedometer
lumalink add option toggle_panel speedometer --kind key --default dpad_left --name "Show or hide the speedometer"
```

This produces `speedometer/luma.json`:

<!-- sample file: luma.json -->
```json luma.json
{
  "format": "1.1",
  "id": "speedometer",
  "version": "0.1.0",
  "name": "Speedometer",
  "summary": "Shows Mario's speed in a corner of the screen.",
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
      "default": "dpad_left",
      "key": "toggle_panel",
      "kind": "key",
      "name": "Show or hide the speedometer"
    }
  ]
}
```

### Step 2: Bind the action and open the panel

Create `speedometer/source/main.lum`. Look up your `toggle_panel` action in `on start`, open a bottom-right panel in `on player ready`, and toggle its visibility in `on frame`:

```lumascript
use svc.input
use kit.player
use kit.ui.panel

let TOP_SPEED: f32 = 80.0

var toggle: input.Action? = none
var meter: panel.Panel? = none
var shown = true
var best: f32 = 0.0

on start {
    toggle = input.action("toggle_panel")
}

on player ready {
    if meter == none {
        meter = panel.open(panel.Corner.BottomRight)
        if let p = meter {
            panel.show(p, shown)
        }
    }
}

on frame {
    guard let a = toggle, let p = meter else { return }
    if input.read(a).pressed != 0 {
        shown = not shown
        panel.show(p, shown)
    }
}
```

### Step 3: Calculate speed and update the panel rows

Now add `on play` to convert Mario's velocity vector (measured in units per simulation step) into km/h and render three stacked rows—a title, a progress bar, and the best speed:

<!-- sample file: source/main.lum -->
```lumascript source/main.lum
use svc.input
use kit.player
use kit.ui.panel

let TOP_SPEED: f32 = 80.0           // km/h that fills the bar to 100%

var toggle: input.Action? = none
var meter: panel.Panel? = none
var shown = true
var best: f32 = 0.0

on start {
    toggle = input.action("toggle_panel")
}

on player ready {
    if meter == none {
        meter = panel.open(panel.Corner.BottomRight)
        if let p = meter {
            panel.show(p, shown)
        }
    }
}

on frame {
    guard let a = toggle, let p = meter else { return }
    if input.read(a).pressed != 0 {
        shown = not shown
        panel.show(p, shown)
    }
}

on play {
    guard let p = meter, let v = player.velocity() else { return }
    // velocity is units/step: 60 steps/sec, 100 units/m, 3.6 (km/h)/(m/s)
    let kmh = length(v) * 60.0 / 100.0 * 3.6
    if kmh > best {
        best = kmh
    }
    panel.set_rows(p, [
        panel.title("Speed", "{kmh as i64} km/h"),
        panel.bar("", kmh / TOP_SPEED),
        panel.value("Best", "{best as i64} km/h")
    ])
}
```

Why split the work between `on frame` and `on play`?

* **Reading buttons in `on frame`** guarantees you never miss a quick tap at high frame rates—and lets you toggle the panel even while paused.
* **Updating speed in `on play`** avoids updating the bar during menus or cutscenes when Mario is not moving.

## Try it

1. Run `lumalink run speedometer` and enter any galaxy. The speedometer appears in the bottom-right corner.
2. Long-jump, spin, and launch from a Launch Star to watch the bar fill and your **Best** speed climb!
3. Press <kbd>D-pad Left</kbd> (or its keyboard binding) to hide the panel, then press it again to bring it back.
4. Open **Settings** > **Controls**. Scroll to find **Show or hide the speedometer** listed alongside the built-in controls—rebind it to any key or controller button and test it immediately.

## Quick check

What value does `input.read(a).pressed` return?

* **A.** `1` for every frame the button is held down.
* **B.** `1` only on the frame the button is newly pressed (and `0` otherwise).
* **C.** The number of seconds the button has been held.

<details><summary>Check your answer</summary>

**Answer: B.** `pressed` fires on the rising edge—the single frame the button transitions from released to pressed—making it ideal for toggles like showing or hiding a panel.

</details>

## Challenge

Turn the speed bar gold (`#ffcc33`) whenever Mario exceeds 50 km/h. `panel.bar` accepts an optional label and `#RRGGBB` color as its third and fourth arguments.

<details><summary>Need a hint?</summary>

Write a helper `fn speed_bar(kmh: f32, top: f32) -> panel.Row` that returns `panel.bar("", kmh / top, "", #ffcc33)` when `kmh > 50.0` and `panel.bar("", kmh / top)` otherwise.

</details>

<details><summary>Show solution</summary>

```lumascript
use kit.ui.panel

fn speed_bar(kmh: f32, top: f32) -> panel.Row {
    if kmh > 50.0 {
        return panel.bar("", kmh / top, "", #ffcc33)
    }
    return panel.bar("", kmh / top)
}
```

Replace `panel.bar("", kmh / TOP_SPEED)` inside `on play` with `speed_bar(kmh, TOP_SPEED)`. When no color is passed, the bar uses the panel's default accent color.

</details>

## Watch out

### Trailing commas in list literals

LumaScript separates list items with commas and does not allow a trailing comma after the final element:

<!-- sample: S0001 -->
```lumascript
let ROWS = [
    1,
    2,
]
```

```text
error S0001: found `]`, expected an expression (source/main.lum:4:1)
```

**Fix:** Remove the comma after the last item.

### Writing `const` instead of `let`

LumaScript has no `const` keyword. A top-level `let` (like `let TOP_SPEED: f32 = 80.0`) defines a module-wide constant.

## Next

In [Chapter 5: Tasks and waiting](05-tasks-and-waiting.md), you will build a 30-second Coin Rush minigame with countdowns and automatic cleanup using tasks.
