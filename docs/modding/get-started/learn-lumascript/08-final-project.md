---
title: "Chapter 8: Final project: photo mode"
shortTitle: 8. Final project
intro: Combine input options, free cameras, function hooks, tasks, HUD panels, and automated tests to build a complete Photo Mode mod.
contentType: get-started
---

## What you make

You will build a complete **Photo Mode** mod. Press a rebindable button at any time in a galaxy to freeze Mario in place and unlock a free-flying camera (fly with the stick and raise/lower with buttons <kbd>1</kbd> and <kbd>2</kbd>). A corner panel displays your remaining 60-second timer and exit shortcut—and pressing the button again (or letting the timer run out) snaps the camera right back to Mario.

Finally, you will write an automated test that launches Nebula headless, triggers Photo Mode, snaps a screenshot, and verifies your mod's state automatically.

## How it works

This capstone project pulls together every major skill from Chapters 1–7:

```text
 key option + svc.input      ──►  toggle Photo Mode on/off        (Chapter 4)
 kit.camera (camera.free)    ──►  detach and fly the camera       (LumaKit)
 hook before ... skip        ──►  freeze Mario while posing       (Chapter 7)
 task + wait 1 seconds       ──►  60-second countdown timer       (Chapter 5)
 kit.ui.panel                ──►  live timer and key prompt       (Chapter 4)
 log fact + test.json        ──►  automated in-game verification  (this chapter)
```

## The script

### Step 1: Create the mod with a rebindable hotkey

Scaffold the mod, add LumaKit, and register a `photo_mode` key option defaulting to <kbd>D-pad Up</kbd>:

```shell
lumalink new photo-mode --id photo-mode --name "Photo Mode" --summary "Frees the camera and freezes Mario for up to a minute." --author YOUR-NAME
lumalink add need lumakit photo-mode
lumalink add option photo_mode photo-mode --kind key --default dpad_up --name "Start or end photo mode"
```

This writes `photo-mode/luma.json`:

<!-- sample file: luma.json -->
```json luma.json
{
  "format": "1.1",
  "id": "photo-mode",
  "version": "0.1.0",
  "name": "Photo Mode",
  "summary": "Frees the camera and freezes Mario for up to a minute.",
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
      "default": "dpad_up",
      "key": "photo_mode",
      "kind": "key",
      "name": "Start or end photo mode"
    }
  ]
}
```

### Step 2: Implement Photo Mode in `source/main.lum`

Let's structure `photo-mode/source/main.lum` cleanly into four responsibilities:

1. **Panel rows (`rows`) & timer (`count_down`):** Renders the remaining seconds and the player's actual bound key via `panel.keys(["action:photo_mode"], ...)`, automatically ending Photo Mode when time hits zero.
2. **Start / stop helpers (`start_photo`, `end_photo`):** Detaches/restores the camera via `camera.free(30.0)` / `camera.end(c)`, opens/closes the panel, and emits `log fact "photo" true/false` for automated tests.
3. **Input toggle (`on frame`) & stage cleanup (`on stage ended`):** Guards against activating on the title screen with `holds("player")` and cancels the countdown if the player toggles off early or leaves the stage.
4. **Freeze Mario (`hook before MarioActor::control()`):** Calls `skip` while `cam != none` so Mario holds his pose.

<!-- sample file: source/main.lum -->
```lumascript source/main.lum
use svc.input
use kit.camera
use kit.ui.panel

let LIMIT_SECONDS = 60

var key: input.Action? = none
var cam: camera.Control? = none
var hint: panel.Panel? = none
var countdown: task? = none

on start {
    key = input.action("photo_mode")
}

fn rows(left: int) -> list<panel.Row> {
    return [
        panel.title("Photo mode", "{left} s"),
        panel.keys(["action:photo_mode"], "End photo mode")
    ]
}

task count_down() {
    var left = LIMIT_SECONDS
    while left > 0 {
        if let p = hint {
            panel.set_rows(p, rows(left))
        }
        wait 1 seconds
        left -= 1
    }
    end_photo()
}

fn start_photo() {
    cam = camera.free(30.0)
    hint = panel.open(panel.Corner.BottomLeft, rows(LIMIT_SECONDS))
    countdown = start count_down()
    log fact "photo" true
}

fn end_photo() {
    if let c = cam {
        camera.end(c)
    }
    if let p = hint {
        panel.close(p)
    }
    cam = none
    hint = none
    log fact "photo" false
}

on frame {
    guard let k = key else { return }
    if input.read(k).pressed == 0 {
        return
    }
    if cam != none {
        if let t = countdown {
            t.stop()
        }
        end_photo()
    } else if holds("player") {
        start_photo()
    }
}

// Hold Mario's pose while the free camera is active.
hook before MarioActor::control() {
    if cam != none {
        skip
    }
}

on stage ended {
    if let t = countdown {
        t.stop()
    }
    if cam != none {
        end_photo()
    }
}
```

## Try it

1. Run `lumalink run photo-mode` and jump into any galaxy.
2. Mid-jump or mid-spin, press <kbd>D-pad Up</kbd> to freeze the action and unlock the camera!
3. Fly around Mario with the stick and adjust altitude with <kbd>1</kbd> and <kbd>2</kbd>.
4. Press <kbd>D-pad Up</kbd> again (or let the 60-second timer expire) to snap back to normal gameplay.

## Testing it

Automated tests let you verify Photo Mode deterministically after every edit—no manual clicking required.

1. `lumalink new` already generated a basic `photo-mode/tests/smoke/test.json`. Add a dedicated Photo Mode test at `photo-mode/tests/photo/test.json`:

   ```json tests/photo/test.json
   {
     "harness": 1,
     "name": "photo",
     "about": "Up starts photo mode and up again ends it",
     "mods": ["../.."],
     "stage": { "name": "EggStarGalaxy", "scenario": 1 },
     "steps": [
       { "at": 30, "hold": ["UP"], "frames": 2 },
       { "at": 90, "picture": "photo" },
       { "at": 120, "hold": ["UP"], "frames": 2 },
       { "at": 150, "end": true }
     ],
     "expect": [
       { "fact": "mod.photo-mode.photo", "is": true, "when": "first" },
       { "fact": "mod.photo-mode.photo", "is": false, "when": "last" }
     ]
   }
   ```

   * `at` specifies frame numbers starting from the first playable frame in the stage.
   * `"picture": "photo"` captures a screenshot at frame 90 while Photo Mode is active.
   * `expect` asserts that `mod.photo-mode.photo` was logged as `true` first and `false` last.

2. Run the test suite:

   ```shell
   lumalink test photo-mode
   ```

   LumaLink compiles the mod, launches Nebula hidden and silent, runs both tests, prints `pass` or `fail` for every assertion, and saves captured screenshots in `photo-mode-tests`.

3. **Verify the test can catch regressions:** Temporarily change `"is": false` to `"is": true` in the second expectation and re-run `lumalink test photo-mode`. Confirm the test fails and prints the mismatched value, then change it back.

For every supported step and assertion, see [Testing a mod](../../how-tos/testing-a-mod.md) and [Test files](../../reference/test-files.md).

## Quick check

Why does `on frame` check `else if holds("player")` before calling `start_photo()`?

* **A.** `holds("player")` checks whether the player is currently holding down a button.
* **B.** It ensures Mario is actually spawned in a stage so Photo Mode cannot activate on the title screen or during loading.
* **C.** Without it, `camera.free` throws a compiler error.

<details><summary>Check your answer</summary>

**Answer: B.** `holds("player")` checks that the player actor exists in an active stage, preventing Photo Mode from detaching the camera on the title screen or file-select menu.

</details>

## Challenge

Make Photo Mode your own! Try adding one or more of these upgrades:

* **Clean screenshots:** Hide the game's HUD automatically while Photo Mode is active—see [Hiding the HUD](../../tutorials/hide-the-hud.md).
* **Custom fly speed:** Add a `number` option in `luma.json` so players can adjust camera speed from the **Mods** page.
* **Session counter:** Combine this mod with [Chapter 6](06-data-and-reloads.md) to count Photo Mode sessions and preserve the total across Dev Mode reloads.
* **Freeze verification:** Add a test step that holds the control stick while Photo Mode is active and uses a `read` step on `Mario.mPosition` to prove Mario never moved.

There is no single right answer—if your mod compiles cleanly, passes `lumalink check` and `lumalink test`, and feels great in-game, you nailed it.

## Watch out

### Keybind does nothing in-game

Double-check that the option `key` in `luma.json` (`"photo_mode"`) matches the string passed to `input.action("photo_mode")` character for character. If the key does not exist, `input.action` returns `none` and `guard let k = key else { return }` silently skips every frame.

### Fact assertions fail with a missing fact

Test facts are always prefixed with `mod.<MOD-ID>.` using the `id` from `luma.json`—not the folder name. If you change `"id"` in `luma.json`, update `mod.<MOD-ID>.photo` in `test.json` to match.

## What's next

You have completed **Learn LumaScript**! From here:

* Build full-featured mods step by step in the [Tutorials](../../tutorials/index.md).
* Keep the [LumaScript reference](../../reference/lumascript/index.md) and [LumaKit reference](../../reference/lumakit/index.md) handy while coding.
* Package and share your mod with other players—see [Packing and sharing a mod](../../how-tos/packing-and-sharing-a-mod.md).
