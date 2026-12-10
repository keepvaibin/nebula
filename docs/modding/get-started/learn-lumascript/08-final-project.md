---
title: "Chapter 8: Final project: photo mode"
shortTitle: 8. Final project
intro: Put the course together in a photo mode with a free camera, a time limit and a panel, and write a test that checks it in the game for you.
contentType: get-started
---

## What you make

A photo mode. Press a button and the camera comes loose: fly it around with the stick and buttons 1 and 2 while Mario holds still. A panel in the corner shows the time left, and after a minute, or when you press the button again, the camera goes back to Mario.

Then you write a test. `lumalink test` starts the game hidden, presses the button for you, and checks that photo mode started and ended.

## How it works

The project uses a part of each chapter:

```text
 key option + input service  ──►  press to start or end        (chapter 4)
 camera.free                 ──►  the loose camera              (LumaKit camera)
 hook before ... skip        ──►  Mario holds still             (chapter 7)
 task + wait 1 seconds       ──►  the minute counts down        (chapter 5)
 panel                       ──►  time left and the key to end  (chapter 4)
 log fact                    ──►  what the test checks          (this chapter)
```

## The script

1. Make the mod, add LumaKit, and add the photo mode key. Its default is up on the +Control Pad:

   ```shell
   lumalink new photo-mode --id photo-mode --name "Photo Mode" --summary "Frees the camera and holds Mario still, for a minute at most." --author YOUR-NAME
   lumalink add need lumakit photo-mode
   lumalink add option photo_mode photo-mode --kind key --default dpad_up --name "Start or end photo mode"
   ```

   <!-- sample file: luma.json -->
   ```json luma.json
   {
     "format": "1.1",
     "id": "photo-mode",
     "version": "0.1.0",
     "name": "Photo Mode",
     "summary": "Frees the camera and holds Mario still, for a minute at most.",
     "authors": [
       "YOUR-NAME"
     ],
     "game": {
       "id": "RMG",
       "regions": [
         "RMGE01",
         "RMGP01",
         "RMGJ01",
         "RMGK01"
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

1. Create `photo-mode/source/main.lum`:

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

   // Mario holds still while the camera is free.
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

* `camera.free(30.0)` takes the camera from where the game had it and lets the player fly it, 30 units a frame at full stick. `camera.end` gives it back.
* `panel.keys(["action:photo_mode"], ...)` shows the key the player bound to your option, whatever it is.
* `holds("player")` is true when Mario is in a stage, so photo mode can't start on the title screen.
* `skip` in a `hook before` means the game's own `MarioActor::control` doesn't run: Mario doesn't move, and his controls do nothing.
* The countdown is a task kept in `countdown`, so the button and the end of the stage can stop it. When it runs out, it ends photo mode itself.
* `log fact "photo" true` and `log fact "photo" false` say when photo mode starts and ends. Tests read facts; nothing shows on the screen.

## Try it

1. Run the mod with `lumalink run photo-mode`, and enter a galaxy.
1. Press up on the +Control Pad. Move the camera with the stick, and raise and lower it with buttons 1 and 2. Mario doesn't move.
1. Wait for the countdown, or press up again. The camera goes back to Mario.

## Testing it

A test plays the game for you, the same way each time. Add one, so you know photo mode still works after each change.

1. `lumalink new` made `photo-mode/tests/smoke/test.json`, a test that enters Good Egg Galaxy with your mod on. Add a second one: create `photo-mode/tests/photo/test.json`:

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

   * `at` counts frames from the first frame Mario can move. The test presses up at frame 30 and again at frame 120.
   * `"picture": "photo"` keeps a picture of frame 90, with the camera loose, for you to look at.
   * The checks read your mod's facts as `mod.photo-mode.photo`. The first write must be `true` and the last `false`.

1. Run the tests:

   ```shell
   lumalink test photo-mode
   ```

   LumaLink builds the mod and runs each test in a hidden, silent game. Each check prints `pass` or `fail` with what it found, and the last line says how many tests passed. The pictures are in `photo-mode-tests`.

1. Try a failing test. Change `"is": false` to `"is": true` in the second check and run the tests again. The check fails and names the value it found. Change it back.

For every step and check a test can have, see [Testing a mod](../../how-tos/testing-a-mod.md) and [Test files](../../reference/test-files.md).

## Challenge

Make it your own. Some ideas, from small to large:

* Hide the game's HUD while photo mode is on. The tutorial [Hiding the HUD](../../tutorials/hide-the-hud.md) shows how.
* Let the player change the camera's speed with an option of kind `number`.
* Count the photo mode sessions in the stage diary from [Chapter 6](06-data-and-reloads.md), and keep the count across reloads.
* Add a third test step that holds the stick and checks that Mario's position didn't change, with a `read` step of `Mario.mPosition`.

There is no single solution. When your mod builds, its tests pass and it does what you meant, you are done.

## Watch out

**A key that does nothing.** If pressing the key does nothing, check that the option's `key` in `luma.json` and the name in `input.action("...")` are the same. `input.action` gives `none` for a key the mod doesn't have, and the `guard` in `on frame` then leaves every frame.

**Facts with another mod's name.** The fact name is `mod.` followed by your mod's `id` from `luma.json`, not its folder name. If you change the id, change the test.

## What's next

You have finished the course. From here:

* Build a complete mod step by step in the [Tutorials](../../tutorials/index.md).
* Look up any part of the language in the [LumaScript reference](../../reference/lumascript/index.md), and every module in the [LumaKit reference](../../reference/lumakit/index.md).
* Share your mod. For more information, see [Packing and sharing a mod](../../how-tos/packing-and-sharing-a-mod.md).
