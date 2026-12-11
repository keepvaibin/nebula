---
title: "Chapter 5: Tasks and waiting"
shortTitle: 5. Tasks and waiting
intro: Write code that runs over many frames, waits for time to pass, and cleans up after itself.
contentType: get-started
---

## What you make

Coin Rush. Each time you enter a stage, the screen counts down 3, 2, 1, then gives you 30 seconds to collect as many coins as you can. A timer runs in the corner, and at the end you see how many coins you got.

## How it works

`on` blocks finish in one go: the frame waits for them. To do something over time, you could count frames in `on step` and keep track of where you are with a few variables. A task does that for you. It runs until it reaches a `wait`, and the next frame it carries on from that line, with its values as it left them:

```text
 start coin_rush()
   │
   ├─ "3" ── wait 1 seconds ─► "2" ── wait 1 seconds ─► "1" ── wait 1 seconds
   │
   ├─ "Go!" ── wait 30 seconds ─────────────────────────────────►
   │
   └─ "12 coins" ── wait 3 seconds ── the task ends, its defer statements run
```

A task runs on the game's thread at the start of a frame, so it is as safe as an `on` block. `wait N seconds` counts game time: it stops while the game is paused.

## The script

1. Make the mod and add LumaKit:

   ```shell
   lumalink new coin-rush --id coin-rush --name "Coin Rush" --summary "Collect as many coins as you can in 30 seconds." --author YOUR-NAME
   lumalink add need lumakit coin-rush
   ```

1. Create `coin-rush/source/main.lum`:

   <!-- sample file: source/main.lum -->
   ```lumascript source/main.lum
   use kit.hud
   use kit.player

   var rush: task? = none

   task coin_rush() {
       let line = hud.text(hud.Corner.Top, "Get ready")
       defer hud.remove_text(line)
       for n in 0..3 {
           hud.set_text(line, "{3 - n}")
           wait 1 seconds
       }
       let first = player.coins()
       let clock = hud.timer(hud.Corner.TopRight)
       defer hud.remove_timer(clock)
       hud.set_text(line, "Go!")
       wait 30 seconds
       hud.run_timer(clock, false)
       let now = player.coins()
       var got: u32 = 0
       if now > first {
           got = now - first           // a u32 below 0 would be a script error
       }
       hud.set_text(line, "{got} coins")
       log fact "coins" got
       wait 3 seconds
   }

   on player ready {
       if let r = rush {
           r.stop()
       }
       rush = start coin_rush()
   }

   on stage ended {
       if let r = rush {
           r.stop()
       }
       rush = none
   }
   ```

* `task coin_rush()` is written like a function, but it can `wait`. `start coin_rush()` starts it and gives back a handle of type `task`, which you can keep and stop.
* `defer` runs its statement when the task ends, however it ends: at its last line, or stopped from outside. Here it takes the text and the timer off the screen even when you leave the stage in the middle.
* `for n in 0..3` runs with `n` at 0, 1 and 2. `0..3` doesn't include 3.
* `hud.timer` counts up from 0, and `hud.run_timer(clock, false)` holds it.
* `log fact "coins" got` writes a value that a test can check. [Chapter 8](08-final-project.md) uses one.
* A stage that ends stops the rush, and a new stage starts a new one.

## Try it

1. Run the mod with `lumalink run coin-rush`, and enter a galaxy with coins.
1. Collect coins until the timer reaches 30 seconds, and read your score.
1. Pause during the rush. The countdown waits for you.
1. While the game runs, change `wait 30 seconds` to `wait 10 seconds` and save. Leave the stage and enter it again to play the shorter rush.

## Challenge

Wait for the player to collect the first coin before the clock starts, so the time doesn't run while you look for coins. `wait until CONDITION` waits until the condition is true, checking once a frame.

<details><summary>Show a solution</summary>

The task, with the two new lines after "Go!":

```lumascript
use kit.hud
use kit.player

task coin_rush() {
    let line = hud.text(hud.Corner.Top, "Get ready")
    defer hud.remove_text(line)
    for n in 0..3 {
        hud.set_text(line, "{3 - n}")
        wait 1 seconds
    }
    let first = player.coins()
    hud.set_text(line, "Go!")
    wait until player.coins() > first        // the first coin
    hud.set_text(line, "Collect!")
    let clock = hud.timer(hud.Corner.TopRight)
    defer hud.remove_timer(clock)
    wait 30 seconds
    hud.run_timer(clock, false)
    let got = player.coins() - first
    hud.set_text(line, "{got} coins")
    log fact "coins" got
    wait 3 seconds
}
```

`player.coins() - first` is safe here without the `if`: the wait made sure there are more coins than at the start.

</details>

## Watch out

**Waiting outside a task.** `wait` works only in a task, a state machine, and the `on` blocks that run once, such as `on start` and `on stage ready`. In `on frame`, `on step` or a function it stops the build with S0105. Move the code into a task and `start` it.

**A task that outlives its stage.** After a `wait`, the stage may be gone. LumaKit's functions are safe then and give empty answers, but the game's own functions are not, and LumaLink makes you check before you call them after a wait. Stop a stage's tasks in `on stage ended`, as this script does, and `if holds("stage") { ... }` before you call the game in a task.

## Next

In [Chapter 6: Data that lasts](06-data-and-reloads.md), you keep a diary of your stages in structs and maps, and keep it when your code reloads.
