---
title: "Chapter 2: Values and safety"
shortTitle: 2. Values and safety
intro: Store data with let and var, compute 3D distances with vectors, and safely unwrap optional values without crashing.
contentType: get-started
---

## What you make

You will build a live **Distance Meter** displayed at the top of the screen. As soon as Mario spawns in a galaxy, the mod records his starting point and updates how many meters away he has traveled in real time.

## How it works

Some values always exist—like the number `100.0` or the result of `length(...)`. Others can legitimately be absent: Mario has no 3D position on the title screen or during a loading transition.

LumaScript encodes this right in the type with a `?` suffix (for example, `vec3?` means "either a 3D vector or `none`"). The compiler forces you to check before reading inside:

```text
 player.pos() returns vec3?   (a vec3, or none)
                        │
         ┌──────────────┴──────────────┐
     if let p = ...                guard let p = ... else { return }
     runs the block only           exits early if none; keeps p in scope
     when p has a value            for the rest of the function or handler
```

Because every optional must be unwrapped explicitly, null-pointer crashes are caught at compile time before you ever launch the game.

## The script

### Step 1: Create the mod

```shell
lumalink new distance-meter --id distance-meter --name "Distance Meter" --summary "Shows how far Mario is from where he appeared." --author YOUR-NAME
lumalink add need lumakit distance-meter
```

### Step 2: Declare your state and record Mario's spawn point

Create `distance-meter/source/main.lum`. You need two module-level variables: one for Mario's starting position (`vec3?`) and one for the HUD text label (`hud.Text?`). Both start as `none` because neither exists until you enter a stage.

In `on player ready`—which fires once Mario spawns in a stage—save `player.pos()` and create the HUD label if it does not exist yet:

```lumascript
use kit.hud
use kit.player

var origin: vec3? = none
var line: hud.Text? = none

on player ready {
    origin = player.pos()
    if line == none {
        line = hud.text(hud.Corner.Top, "0 m")
    }
}
```

### Step 3: Compute and display distance every frame

Add an `on play` block (which runs every frame during active gameplay, pausing automatically during cutscenes and menus). Use `guard let` to unwrap all three optionals on a single line, compute the Euclidean distance in meters (`100.0` game units ≈ 1 meter), and update the HUD:

<!-- sample file: source/main.lum -->
```lumascript source/main.lum
use kit.hud
use kit.player

var origin: vec3? = none        // where Mario spawned; none before a stage loads
var line: hud.Text? = none      // HUD label at the top of the screen

on player ready {
    origin = player.pos()
    if line == none {
        line = hud.text(hud.Corner.Top, "0 m")
    }
}

on play {
    guard let here = player.pos(), let from = origin, let l = line else { return }
    let metres = length(here - from) / 100.0
    hud.set_text(l, "{metres as i64} m")
}
```

Key ideas in this script:

* **`let` vs. `var`:** `let` declares an immutable value; `var` declares a mutable variable. Prefer `let` unless you plan to reassign it.
* **Multi-unwrap `guard let`:** If *any* of `player.pos()`, `origin`, or `line` is `none`, the `else` block returns early. Otherwise `here`, `from`, and `l` are guaranteed non-null for the rest of `on play`.
* **Explicit conversions (`as`):** `metres` is a floating-point number (`f32`). Writing `metres as i64` truncates it to a whole integer—LumaScript never performs silent lossy numeric conversions.

## Try it

1. Launch Nebula with live reload:

   ```shell
   lumalink run distance-meter
   ```

2. Enter Good Egg Galaxy and run around the starting planetoid. Watch the counter climb as you move away from your spawn point and drop back toward `0 m` when you return.
3. **Live-edit experiment:** Keep the game running, change `/ 100.0` to `/ 30.0` and `" m"` to `" ft"`, then save. Within a second, your meter switches to feet without restarting the stage!

## Quick check

Why do we use `guard let` instead of `if let` inside `on play`?

* **A.** `if let` does not work inside `on play`.
* **B.** `guard let` exits early when values are `none`, avoiding deeply nested indentation for the rest of the block.
* **C.** `guard let` automatically creates a default `vec3(0, 0, 0)` when a value is `none`.

<details><summary>Check your answer</summary>

**Answer: B.** Both `if let` and `guard let` safely unwrap optionals. `guard let` keeps your main logic flat at the top indentation level by handling the `none` case up front with an early `return`. (To supply a fallback default instead, use the `??` operator.)

</details>

## Challenge

Track and display Mario's **farthest** distance in the current stage alongside the live reading:

`"12 m (best 31 m)"`

Make sure the best distance resets to `0.0` whenever you enter a new stage.

<details><summary>Need a hint?</summary>

Add `var best = 0.0` at the top of `main.lum`, reset `best = 0.0` inside `on player ready`, and compare `if metres > best { best = metres }` in `on play` before calling `hud.set_text`.

</details>

<details><summary>Show solution</summary>

```lumascript
use kit.hud
use kit.player

var origin: vec3? = none
var line: hud.Text? = none
var best = 0.0

on player ready {
    origin = player.pos()
    best = 0.0
    if line == none {
        line = hud.text(hud.Corner.Top, "0 m")
    }
}

on play {
    guard let here = player.pos(), let from = origin, let l = line else { return }
    let metres = length(here - from) / 100.0
    if metres > best {
        best = metres
    }
    hud.set_text(l, "{metres as i64} m (best {best as i64} m)")
}
```

</details>

## Watch out

### Reading fields directly from an optional

Because `player.pos()` returns `vec3?`, accessing `.x` directly without unwrapping fails to compile:

<!-- sample: S0067 -->
```lumascript
use kit.player

fn show() {
    let p = player.pos()
    log "x is {p.x}"
}
```

```text
error S0067: a `vec3?` where a `vec3` goes: take its value first with `if let`, `guard let` or `??` (source/main.lum:5:16)
```

**Fix:** Unwrap with `if let p = player.pos() { ... }`, `guard let`, or provide a default with `let p = player.pos() ?? vec3()`.

### Reassigning a `let` binding

Values declared with `let` are immutable:

<!-- sample: S0064 -->
```lumascript
fn count() {
    let n = 1
    n = 2
}
```

```text
error S0064: this cannot be written: it is a `let`, which never changes (`var` makes one that does) (source/main.lum:3:5)
```

**Fix:** Change `let n = 1` to `var n = 1`.

## Next

In [Chapter 3: Events and time](03-events-and-time.md), you will build a stage timer that stays accurate at 60 FPS, 120 FPS, or 360 FPS—and let players toggle it from Nebula's **Mods** menu.
