---
title: "Chapter 6: Data that lasts"
shortTitle: 6. Data that lasts
intro: Model structured state with structs, enums, exhaustive match expressions, and maps—and preserve it across Dev Mode hot reloads.
contentType: get-started
---

## What you make

You will build a **Stage Diary** that tracks every galaxy you enter, counts how many times you have visited each one, and records your highest coin count per stage. Even when you edit and save your code in Dev Mode, your diary survives the reload without losing a single visit.

## How it works

Three compound types handle almost all structured data in LumaScript:

```text
 struct Visit                 enum Mood                  map<text, Visit>
 ┌──────────────────┐         one of:                    "EggStarGalaxy"    ─► Visit
 │ title  "Good Egg"│           Calm                     "HoneyBeeGalaxy"   ─► Visit
 │ times  3         │           Busy                     "BattleShipGalaxy" ─► Visit
 │ best_coins  41   │           Rich
 └──────────────────┘
 grouped fields               fixed set of cases         key-to-value lookup
```

Normally, saving a code change in Dev Mode shuts down the old module and starts the new one with every `var` reset to its initial value. Calling `keep(...)` inside `on stop` hands a snapshot to Nebula, and calling `kept<T>()` inside `on start` restores it in the newly loaded build:

```text
 old module: on stop { keep(diary) } ──► Nebula stores snapshot ──► new module: on start { kept<Diary>() }
```

## The script

### Step 1: Create the mod

```shell
lumalink new stage-diary --id stage-diary --name "Stage Diary" --summary "Keeps a diary of the stages you play." --author YOUR-NAME
lumalink add need lumakit stage-diary
```

### Step 2: Define your types and formatting helpers

Create `stage-diary/source/main.lum`. Define a `Mood` enum, `Visit` and `Diary` structs (with sensible defaults for counters), and two pure helper functions using `match` to pick a message for each mood:

```lumascript
use kit.hud
use kit.player
use kit.stage

enum Mood { Calm, Busy, Rich }

struct Visit {
    title: text
    times: u32 = 0
    best_coins: u32 = 0
}

struct Diary {
    visits: map<text, Visit>
    total: u32 = 0
}

fn mood_of(v: Visit) -> Mood {
    if v.best_coins >= 50 {
        return Mood.Rich
    }
    if v.times >= 3 {
        return Mood.Busy
    }
    return Mood.Calm
}

fn line_for(v: Visit) -> text {
    return match mood_of(v) {
        Mood.Calm => "{v.title}: visit {v.times}"
        Mood.Busy => "{v.title} again! Visit {v.times}"
        Mood.Rich => "{v.title}: best {v.best_coins} coins"
    }
}
```

### Step 3: Track visits, update best coins, and survive reloads

Add `on stop` (`keep(diary)`), `on start` (`kept<Diary>()`), `on player ready`, `on play`, and `on stage ended`. Here is the complete `stage-diary/source/main.lum`:

<!-- sample file: source/main.lum -->
```lumascript source/main.lum
use kit.hud
use kit.player
use kit.stage

enum Mood { Calm, Busy, Rich }

struct Visit {
    title: text
    times: u32 = 0
    best_coins: u32 = 0
}

struct Diary {
    visits: map<text, Visit>
    total: u32 = 0
}

var diary = Diary { visits: {} }
var here: text? = none          // internal name of the active stage

fn mood_of(v: Visit) -> Mood {
    if v.best_coins >= 50 {
        return Mood.Rich
    }
    if v.times >= 3 {
        return Mood.Busy
    }
    return Mood.Calm
}

fn line_for(v: Visit) -> text {
    return match mood_of(v) {
        Mood.Calm => "{v.title}: visit {v.times}"
        Mood.Busy => "{v.title} again! Visit {v.times}"
        Mood.Rich => "{v.title}: best {v.best_coins} coins"
    }
}

on start {
    if let d = kept<Diary>() {
        diary = d
        log "diary kept: {diary.total} visits"
    }
}

on stop {
    keep(diary)
}

on player ready {
    guard let s = stage.current() else { return }
    var v = diary.visits.get(s.name) ?? Visit { title: s.title }
    v.times += 1
    diary.visits[s.name] = v
    diary.total += 1
    here = s.name
    hud.popup("Diary", line_for(v))
}

on play {
    guard let name = here, let seen = diary.visits.get(name) else { return }
    let coins = player.coins()
    if coins > seen.best_coins {
        var v = seen
        v.best_coins = coins
        diary.visits[name] = v
    }
}

on stage ended {
    here = none
}
```

Three important details to remember:

* **Exhaustive `match`:** When matching an enum, the compiler verifies every variant is handled. If you add a new variant later, LumaLink flags every `match` that needs updating.
* **Value semantics:** Structs copy by value. That is why `on play` copies `var v = seen`, modifies `v.best_coins`, and writes `v` back into `diary.visits[name]`.
* **What `keep`/`kept` can store:** Any combination of numbers, `bool`, `text`, vectors, lists, maps, optionals, and structs composed of those types.

## Try it

1. Run `lumalink run stage-diary` and visit two or three stages.
2. Leave the game open, change `"Diary"` to `"Stage diary"` in `hud.popup(...)`, and save.
3. Open **Settings** > **Mods** > **Log**—you will see `diary kept: 3 visits`. Enter a stage again and notice your visit count picks up right where it left off!

> [!TIP]
> `keep` and `kept` preserve data across Dev Mode reloads within one session. To persist data permanently across game restarts, use the `save` service—see [save](../../reference/services/save.md).

## Quick check

Why does `on play` write `diary.visits[name] = v` after updating `v.best_coins = coins`?

* **A.** `map` entries in LumaScript are read-only until overwritten with a new key.
* **B.** Structs are value types, so `var v = seen` is a copy—without assigning it back, the map entry would keep the old `best_coins`.
* **C.** `keep(diary)` only saves entries modified using `[]` indexing.

<details><summary>Check your answer</summary>

**Answer: B.** Assigning a struct creates a value copy. Mutating `v` changes only your local copy until you store it back in `diary.visits[name]`.

</details>

## Challenge

Add a fourth `Mood` variant—`Explorer`—triggered once you have visited a stage 10 or more times, with a custom diary message.

<details><summary>Need a hint?</summary>

Add `Explorer` to `enum Mood`, check `if v.times >= 10 { return Mood.Explorer }` *first* in `mood_of` so it takes priority over `Busy` and `Rich`, and add a `Mood.Explorer => ...` arm to `match`.

</details>

<details><summary>Show solution</summary>

```lumascript
enum Mood { Calm, Busy, Rich, Explorer }

struct Visit {
    title: text
    times: u32 = 0
    best_coins: u32 = 0
}

fn mood_of(v: Visit) -> Mood {
    if v.times >= 10 {
        return Mood.Explorer
    }
    if v.best_coins >= 50 {
        return Mood.Rich
    }
    if v.times >= 3 {
        return Mood.Busy
    }
    return Mood.Calm
}

fn line_for(v: Visit) -> text {
    return match mood_of(v) {
        Mood.Calm => "{v.title}: visit {v.times}"
        Mood.Busy => "{v.title} again! Visit {v.times}"
        Mood.Rich => "{v.title}: best {v.best_coins} coins"
        Mood.Explorer => "{v.title}: you know every corner"
    }
}
```

The order of `if` checks matters because `mood_of` returns on the first condition that matches.

</details>

## Watch out

### Missing an enum arm in `match`

Adding `Explorer` to `Mood` without updating `match` is caught immediately by the compiler:

<!-- sample: S0068 -->
```lumascript
enum Mood { Calm, Busy, Rich, Explorer }

fn word(m: Mood) -> text {
    return match m {
        Mood.Calm => "calm"
        Mood.Busy => "busy"
        Mood.Rich => "rich"
    }
}
```

```text
error S0068: this match does not cover Mood.Explorer and has no `else` (source/main.lum:4:12)
```

**Fix:** Add an explicit `Mood.Explorer => ...` arm, or add a catch-all `else => ...` arm.

### Using `_` instead of `else` in `match`

If you come from Rust or C#, you might reach for `_ =>`. LumaScript uses `else =>` instead and stops with `error S0021: '_' does not match every value here: write 'else =>'`.

### Changing a struct layout across hot reload

If you add or rename a field on `Diary` or `Visit` while hot-reloading, the stored snapshot no longer matches the new layout. `kept<Diary>()` safely returns `none`, logs a note explaining why, and starts fresh.

## Next

In [Chapter 7: Hooks and your own objects](07-hooks-and-actors.md), you will intercept real Super Mario Galaxy functions and subclass a Goomba with a custom state machine.
