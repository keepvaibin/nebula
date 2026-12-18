---
title: "Chapter 5: Tasks and waiting"
shortTitle: 5. Tasks and waiting
intro: Run multi-frame sequences cleanly with tasks, pause-aware timers, and automatic defer cleanup.
contentType: get-started
---

## What you make

You will build **Coin Rush**, a 30-second minigame that starts every time you enter a galaxy. A `3, 2, 1, Go!` countdown kicks things off, a live timer ticks in the top-right corner while you grab coins, and your final score pops up when time expires—even if you pause mid-run or exit early.

## How it works

Event handlers like `on step` and `on frame` must return immediately on the same tick. Writing multi-step sequences by juggling manual state variables and frame counters quickly gets messy.

A **task** solves this directly. You write straight-line code from top to bottom and pause whenever you want with `wait`. Nebula suspends the task at that line, remembers every local variable, and resumes right where it left off on the game thread:

```text
 start coin_rush()
   │
   ├─ "3" ── wait 1 seconds ─► "2" ── wait 1 seconds ─► "1" ── wait 1 seconds
   │
   ├─ "Go!" ── wait 30 seconds ─────────────────────────────────►
   │
   └─ "12 coins" ── wait 3 seconds ── task ends, all defer cleanups run
```

Because `wait N seconds` tracks simulation time (world steps), it pauses automatically whenever the player opens the pause menu.

## The script

### Step 1: Create the mod

```shell
lumalink new coin-rush --id coin-rush --name "Coin Rush" --summary "Collect as many coins as you can in 30 seconds." --author YOUR-NAME
lumalink add need lumakit coin-rush
```

### Step 2: Write the `coin_rush` task with `defer` cleanup

Create `coin-rush/source/main.lum`. Start by defining `task coin_rush()` with a `3, 2, 1` loop and a `defer` statement right after creating each HUD element.

`defer` guarantees that cleanup runs when the task exits—whether it finishes naturally *or* gets canceled early when you leave the stage:

```lumascript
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
        got = now - first           // guard against underflow on u32
    }
    hud.set_text(line, "{got} coins")
    log fact "coins" got
    wait 3 seconds
}
```

### Step 3: Start and cancel the task on stage transitions

Keep the running task handle in `var rush: task? = none`. Start a fresh rush in `on player ready` (stopping any previous one first) and cancel it cleanly in `on stage ended` so HUD widgets never linger on the Observatory map.

Here is the complete `coin-rush/source/main.lum`:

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
        got = now - first           // guard against underflow on u32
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

Key pieces to notice:

* **`start coin_rush()`** launches the task and returns a `task` handle you can cancel with `.stop()`.
* **`0..3`** is a half-open range producing `0`, `1`, and `2` (so `3 - n` counts down `3`, `2`, `1`).
* **`log fact "coins" got`** emits a structured test fact that `lumalink test` can assert on—you will write your own fact assertions in [Chapter 8](08-final-project.md).

## Try it

1. Launch with `lumalink run coin-rush` and enter a coin-rich stage like Good Egg Galaxy or Honeyhive Galaxy.
2. Wait for `Go!`, race to collect as many coins as possible before 30 seconds are up, and see your score.
3. Pause mid-run and wait ten real-world seconds—notice the countdown stays frozen until you resume.
4. **Live-edit experiment:** Change `wait 30 seconds` to `wait 10 seconds`, save, and re-enter the stage to play a 10-second blitz!

## Quick check

If the player quits back to the Observatory 12 seconds into Coin Rush, what happens to `line` and `clock` on the HUD?

* **A.** They stay stuck on screen until you restart Nebula.
* **B.** `on stage ended` calls `r.stop()`, which runs both `defer` statements and removes `line` and `clock` automatically.
* **C.** Only `line` is removed because `clock` was declared later.

<details><summary>Check your answer</summary>

**Answer: B.** Stopping a task runs every `defer` that has already been reached (in reverse order), so both `hud.remove_timer(clock)` and `hud.remove_text(line)` execute cleanly.

</details>

## Challenge

Hold off on starting the 30-second clock until Mario grabs his **first coin**, so exploration time before you find coins does not eat into your run. Use `wait until CONDITION` to suspend until an expression becomes true.

<details><summary>Need a hint?</summary>

Right after `hud.set_text(line, "Go!")`, add `wait until player.coins() > first`, then update the text to `"Collect!"` and create `hud.timer(...)` *after* that wait finishes.

</details>

<details><summary>Show solution</summary>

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
    wait until player.coins() > first        // wait for the first coin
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

Because `wait until player.coins() > first` guarantees `player.coins()` is strictly greater than `first`, you can subtract without risking `u32` underflow (assuming no coins were spent in between).

</details>

## Watch out

### Using `wait` outside a task or one-shot handler

`wait` is valid inside tasks, state machines, game tests, and one-shot handlers (`on start`, `on stage ready`, `on option`). Writing `wait` inside `on frame`, `on step`, or a plain `fn` fails with `S0105`. Move the logic into a `task` and launch it with `start`.

### Calling game functions after a `wait`

After a `wait`, the player may have left the stage. LumaKit functions handle this safely by returning empty/optional results, whereas raw game functions require an active stage. Always stop stage-bound tasks in `on stage ended`, and wrap direct game calls after a `wait` in `if holds("stage") { ... }`.

## Next

In [Chapter 6: Data that lasts](06-data-and-reloads.md), you will organize mod state with structs, enums, `match`, and maps—and keep it intact across live code reloads.
