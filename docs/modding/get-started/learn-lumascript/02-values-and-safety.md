---
title: "Chapter 2: Values and safety"
shortTitle: 2. Values and safety
intro: Keep values in let and var, work with vectors and text, and handle values that might be missing.
contentType: get-started
---

## What you make

A distance meter. At the top of the screen, a line shows how many metres Mario is from where he appeared in the stage. Walk away and the number goes up; come back and it goes down.

## How it works

Some values are always there: a number you wrote, the result of `length`. Others might be missing: Mario's position doesn't exist on the title screen. LumaScript writes a value that might be missing with a `?` after its type, and it makes you look before you use it:

```text
 player.pos()  gives  vec3?      a vec3, or none
                         │
          ┌──────────────┴──────────────┐
      if let p = ...                guard let p = ... else { return }
      the block runs with p         the rest of the block runs with p
      only when it is there         and leaves early when it is not
```

A LumaScript mod can't read a missing value by mistake. LumaLink refuses to build it.

## The script

1. Make the mod and add LumaKit:

   ```shell
   lumalink new distance-meter --id distance-meter --name "Distance Meter" --summary "Shows how far Mario is from where he appeared." --author YOUR-NAME
   lumalink add need lumakit distance-meter
   ```

1. Create `distance-meter/source/main.lum`:

   <!-- sample file: source/main.lum -->
   ```lumascript source/main.lum
   use kit.hud
   use kit.player

   var origin: vec3? = none        // where Mario appeared; none until then
   var line: hud.Text? = none      // the line at the top of the screen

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

* `var` makes a value you can change; `let` makes one you can't. Use `let` unless you need to change it.
* `vec3?` means "a `vec3` or `none`". Both variables start as `none`.
* `on player ready` runs once in each stage, when Mario is there. `on play` runs on every frame of play.
* `guard let` takes three values at once. If any one is `none`, the `else` block runs and leaves `on play` for this frame.
* `here - from` subtracts two vectors, and `length` gives the distance between them in game units. 100 units is about a metre.
* `metres as i64` turns the decimal number into a whole number. LumaScript never changes a number's type unless you write `as`.

## Try it

1. Run the mod:

   ```shell
   lumalink run distance-meter
   ```

1. Enter a galaxy and walk away from the start. The number at the top goes up.

1. While the game runs, change `/ 100.0` to `/ 30.0` and save. Now the meter counts in feet. Walk a few steps to see the change.

## Challenge

Show the farthest distance too: "12 m (best 31 m)". The best distance should start again in each stage.

<details><summary>Show a solution</summary>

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

**Using a value that might be missing.** `player.pos()` gives a `vec3?`, so you can't read its parts straight away:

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

Take the value first with `if let p = player.pos() { ... }`, or give a value to use instead with `??`: `let p = player.pos() ?? vec3()`.

**Changing a `let`.** A `let` never changes:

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

Make it a `var`.

## Next

In [Chapter 3: Events and time](03-events-and-time.md), you build a clock that keeps the right time at any frame rate.
