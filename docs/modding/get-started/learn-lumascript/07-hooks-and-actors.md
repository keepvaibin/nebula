---
title: "Chapter 7: Hooks and your own objects"
shortTitle: 7. Hooks and objects
intro: Intercept game functions with hooks, subclass an existing enemy into a custom actor, and drive its behavior with a state machine.
contentType: get-started
---

## What you make

You will modify real Super Mario Galaxy gameplay in two ways:

1. **Double Star Bits:** Every Star Bit Mario collects counts for two.
2. **Sleepy Goomba:** A custom enemy subclassed from `Kuribo` (Goomba) that spawns near Mario in every stage, walks for 5 seconds, takes a 3-second nap, and wakes right back up.

## How it works

Super Mario Galaxy's gameplay is built out of C++ functions like `Mario::tryJump` and `MR::addStarPiece`. **Hooks** attach your LumaScript code directly to those functions:

```text
 game calls MR::addStarPiece(1)
        │
        ├── hook before ...   runs first; can call skip to cancel the original call
        │
        ├── wrap ...          surrounds the call: inspect/modify arguments, then call
        │     proceed() ────► original MR::addStarPiece runs here
        │
        └── hook after ...    runs last; can inspect or modify the return value
```

To create a new actor, you subclass any game class (like `Kuribo`), override methods such as `control()`, and attach a **state machine** (`states`) that transitions between timed or condition-driven states:

```text
 states Nap for SleepyGoomba:   Awake ──5 s──► Asleep ──3 s──► Awake ...
```

## The script

### Step 1: Create the mod

```shell
lumalink new sleepy-goombas --id sleepy-goombas --name "Sleepy Goombas" --summary "Goombas nap now and then, and star bits count twice." --author YOUR-NAME
lumalink add need lumakit sleepy-goombas
```

### Step 2: Hook Star Bit collection and jumps

Create `sleepy-goombas/source/main.lum`. Use `wrap` on `MR::addStarPiece(num)` so you can double `num` before calling `proceed()`, and add a `hook before` on `Mario::tryJump()` to log progress:

```lumascript
use kit.actor
use kit.player

var doubled: u32 = 0

wrap MR::addStarPiece(num) {
    num *= 2
    doubled += 1
    proceed()
}

hook before Mario::tryJump() {
    log "jump ({doubled} star bits doubled so far)"
}
```

### Step 3: Subclass `Kuribo`, attach a state machine, and spawn it

Extend `Kuribo` into `SleepyGoomba`, override `control()` to freeze movement while `is_state(Nap.Asleep)` is true (and delegate to `base.control()` otherwise), define `states Nap for SleepyGoomba`, and spawn one beside Mario in `on player ready`.

Here is the complete `sleepy-goombas/source/main.lum`:

<!-- sample file: source/main.lum -->
```lumascript source/main.lum
use kit.actor
use kit.player

var doubled: u32 = 0

// Double every Star Bit Mario collects.
wrap MR::addStarPiece(num) {
    num *= 2
    doubled += 1
    proceed()
}

hook before Mario::tryJump() {
    log "jump ({doubled} star bits doubled so far)"
}

// Custom Goomba subclass that pauses every few seconds to nap.
class SleepyGoomba : Kuribo {
    var naps: int = 0

    override fn control() {
        if is_state(Nap.Asleep) {
            return                          // asleep: skip normal movement
        }
        base.control()
    }
}

states Nap for SleepyGoomba {
    state Awake {
        wait 5 seconds
        go Asleep
    }
    state Asleep {
        enter {
            naps += 1
            log "nap {naps}"
        }
        wait 3 seconds
        go Awake
    }
    start Awake
}

// Spawn one SleepyGoomba beside Mario in every stage.
on player ready {
    guard let at = player.pos() else { return }
    if actor.spawn_game("SleepyGoomba", at + vec3(300.0, 0.0, 0.0)) == none {
        log "no SleepyGoomba here"
    }
}
```

> [!TIP]
> LumaLink verifies every game symbol (`Kuribo`, `control`, `MR::addStarPiece`) against the game description at compile time. Browse all available classes and methods in [Classes](../../reference/classes.md).

## Try it

1. Launch with `lumalink run sleepy-goombas` and enter Good Egg Galaxy.
2. Spot your Sleepy Goomba standing near Mario: watch it march for 5 seconds, stop dead for a 3-second nap, then resume walking. Check **Settings** > **Mods** > **Log** to see each `nap` entry.
3. Grab a Star Bit—the HUD counter jumps by 2 instead of 1!
4. **Live-edit experiment:** Change `wait 3 seconds` inside `Asleep` to `wait 10 seconds`, save, and re-enter the stage to give your Goomba a longer nap.

## Quick check

What happens if you delete `base.control()` from `SleepyGoomba`'s `override fn control()`?

* **A.** LumaLink automatically calls `base.control()` at the end of the override.
* **B.** The Goomba never runs `Kuribo::control()`, so it freezes in place even while `Awake`.
* **C.** The game crashes with a script error.

<details><summary>Check your answer</summary>

**Answer: B.** Overriding `control()` replaces the base class behavior unless you explicitly call `base.control()`. Returning early while `Asleep` skips movement on purpose; omitting `base.control()` entirely skips it all the time.

</details>

## Challenge

Turn Sleepy Goomba into a **Dozy Goomba** that only falls asleep when Mario walks within `1000.0` units of it. Use `wait until` inside `Awake` and compare `player.pos()` against the Goomba's position (`self.mPosition`).

<details><summary>Need a hint?</summary>

Write a helper `fn near_mario(at: vec3) -> bool` that unwraps `player.pos()` and returns `length(mario - at) < 1000.0`. Inside `state Awake`, replace `wait 5 seconds` with `wait until near_mario(self.mPosition)`.

</details>

<details><summary>Show solution</summary>

```lumascript
use kit.player

class DozyGoomba : Kuribo {
    override fn control() {
        if is_state(Doze.Asleep) {
            return
        }
        base.control()
    }
}

fn near_mario(at: vec3) -> bool {
    guard let mario = player.pos() else { return false }
    return length(mario - at) < 1000.0
}

states Doze for DozyGoomba {
    state Awake {
        wait until near_mario(self.mPosition)
        go Asleep
    }
    state Asleep {
        wait 3 seconds
        go Awake
    }
    start Awake
}
```

Inside a state machine attached to a class, `self` refers to the actor instance running that state machine, and `mPosition` is the world-space position field inherited from `LiveActor`.

</details>

## Watch out

### Calling `proceed()` more than once in a `wrap`

A `wrap` hook may invoke `proceed()` at most once along any execution path:

<!-- sample: S0122 -->
```lumascript
wrap MR::addStarPiece(num) {
    proceed()
    proceed()
}
```

```text
error S0122: `proceed()` may run a second time on one path (the first is on line 2), and the game function would run twice (source/main.lum:3:5)
```

### Calling `proceed()` inside `hook before`

Only `wrap` controls when the original function executes via `proceed()`. In `hook before`, the original function runs automatically afterward unless you execute `skip`. Calling `proceed()` in `hook before` stops the build with `S0121`.

## Next

In [Chapter 8: Final project: photo mode](08-final-project.md), you will combine inputs, hooks, tasks, panels, and LumaKit's free camera into a polished Photo Mode—and write an automated in-game test to verify it.
