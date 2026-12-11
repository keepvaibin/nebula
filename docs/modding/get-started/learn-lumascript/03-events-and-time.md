---
title: "Chapter 3: Events and time"
shortTitle: 3. Events and time
intro: Choose between frames and steps, react to one stage by name, and let players turn a part of your mod on and off.
contentType: get-started
---

## What you make

A stage clock in the top-right corner that shows how long you have been in the stage, and how many frames the game drew in that time. Players can hide it from the game's **Mods** page.

## How it works

The game world moves in steps, always 60 a second. Nebula draws 60 frames a second by default, one for each step, but players can raise the frame rate to match a faster screen: 120, 144 or more. At 120, the game draws two frames for each step. On a slow computer it can take two steps in one frame.

```text
 time ─────────────────────────────────────────────►
 steps   │         │         │         │            60 a second, always
 frames  │    │    │    │    │    │    │    │       as many as the screen shows
```

* `on step` runs once for each step. Use it for anything about the game's time: timers, speeds, counting.
* `on frame` runs once for each frame. Use it for what you draw and for reading buttons.
* `on play` runs on each frame of play, but not in the pause menu or a cutscene.

A timer that counts frames runs twice as fast at 120 frames a second. A timer that counts steps is right everywhere.

## The script

1. Make the mod, add LumaKit, and add an option that players can switch on the **Mods** page:

   ```shell
   lumalink new stage-clock --id stage-clock --name "Stage Clock" --summary "Shows how long you have been in a stage." --author YOUR-NAME
   lumalink add need lumakit stage-clock
   lumalink add option show_clock stage-clock --kind toggle --default true --name "Show the clock"
   ```

   The option is added to `luma.json`:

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
         "default": true,
         "key": "show_clock",
         "kind": "toggle",
         "name": "Show the clock"
       }
     ]
   }
   ```

1. Create `stage-clock/source/main.lum`:

   <!-- sample file: source/main.lum -->
   ```lumascript source/main.lum
   use kit.hud

   option show_clock: bool

   var steps: u64 = 0              // world steps in this stage: 60 a second at any frame rate
   var frames: u64 = 0             // frames drawn in this stage: more each second on a faster screen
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

* `option show_clock: bool` reads the option you added. LumaLink checks that `luma.json` has an option of that name and kind.
* `fn show` is a function of your own. Both `on start` and `on option show_clock` call it.
* `on stage "EggStarGalaxy"` runs only when that stage is ready. Stages are named by their files, not their titles. To find a stage's name, enter it with the mod from [Chapter 1](01-hello-observatory.md) and read its `entered` line in the mod log.
* `on option show_clock` runs when the player changes the option, while the game runs.
* `steps / 60` divides two whole numbers, so it gives whole seconds.

## Try it

1. Run the mod with `lumalink run stage-clock`, and enter Good Egg Galaxy.
1. Watch the clock. The seconds go up by one each second, and the frames by 60. If you raised the game's frame rate, the frames go up faster, and the seconds stay right.
1. Open **Settings**, select **Mods**, then your mod, and turn **Show the clock** off. When you go back to the game, the clock is gone.

## Challenge

Show tenths of a second: "12.3 s". There are 6 steps in a tenth of a second.

<details><summary>Show a solution</summary>

```lumascript
fn seconds(steps: u64) -> text {
    return "{steps / 60}.{steps % 60 / 6} s"
}
```

In `on frame`, use it as `hud.set_text(c, seconds(steps))`. `%` gives what is left after a division: 75 steps are 1 second and 15 steps, and 15 steps are 2 tenths.

</details>

## Watch out

**Waiting where you can't.** `on step` and `on frame` must finish in one go. A `wait` there stops the build:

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

[Chapter 5](05-tasks-and-waiting.md) shows how to wait in a task.

**Two of the same `on step`.** A mod has one `on step`. A second one, in the same file or another, stops the build with S0109 and names the line of the first. Put both bits of code in one block.

## Next

In [Chapter 4: Services and the HUD](04-services-and-hud.md), you read a button and build a speedometer panel.
