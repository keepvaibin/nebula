---
title: "Chapter 6: Data that lasts"
shortTitle: 6. Data that lasts
intro: Group values in structs, choose between cases with enums and match, look things up in maps, and keep your data when your code reloads.
contentType: get-started
---

## What you make

A stage diary. Each time you enter a stage, a message says how often you have been there, and, once you collect 50 coins in a stage, your best count. The diary survives every reload of your code while you work on it.

## How it works

Three kinds of data do most of the work in a mod:

```text
 struct Visit                 enum Mood                  map<text, Visit>
 ┌──────────────────┐         one of:                    "EggStarGalaxy"   ─► Visit
 │ title  "Good Egg"│           Calm                     "HoneyBeeGalaxy"  ─► Visit
 │ times  3         │           Busy                     "BattleShipGalaxy"─► Visit
 │ best_coins  41   │           Rich
 └──────────────────┘
 values that belong together  a choice of cases          values found by a key
```

When you save a change in Dev Mode, your old code stops and the new code starts from nothing: every `var` is back to its first value. To carry data across, hand it to `keep` in `on stop` and take it back with `kept` in `on start`.

```text
 old code: on stop { keep(diary) } ──► Nebula holds it ──► new code: on start { kept<Diary>() }
```

## The script

1. Make the mod and add LumaKit:

   ```shell
   lumalink new stage-diary --id stage-diary --name "Stage Diary" --summary "Keeps a diary of the stages you play." --author YOUR-NAME
   lumalink add need lumakit stage-diary
   ```

1. Create `stage-diary/source/main.lum`:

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
   var here: text? = none          // the stage you are in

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

* A struct's fields can have a first value (`times: u32 = 0`). When you make a struct, you give the fields that have none: `Visit { title: s.title }`.
* `match` chooses one of the cases of a value. With an enum, it must cover every case, so adding a case later shows you each `match` that needs it.
* `diary.visits.get(s.name)` gives a `Visit?`: the visit, or `none` when the stage has no entry yet. `?? Visit { title: s.title }` makes a new one in that case.
* Structs are values. `var v = seen` makes a copy, so after changing `v`, you put it back with `diary.visits[name] = v`.
* `keep` and `kept` take any value made of numbers, text, vectors, lists, maps, optionals and structs of those.

## Try it

1. Run the mod with `lumalink run stage-diary`, and enter two or three stages.
1. While the game runs, change `"Diary"` to `"Stage diary"` and save. The mod log shows `diary kept: 3 visits`: the new code started with the old diary.
1. Enter a stage again. The count goes on from where it was.

The diary lasts until you close the game. To keep data from one game to the next, a mod saves it with the `save` service. For more information, see [save](../../reference/services/save.md).

## Challenge

Add a fourth mood, `Explorer`, for a stage you have visited 10 times, with its own line.

<details><summary>Show a solution</summary>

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

The order of the `if`s matters: the first one that holds decides.

</details>

## Watch out

**A `match` that misses a case.** If you add `Explorer` to the enum and forget the `match`, LumaLink names the case that is missing:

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

Add an arm for it, or an `else => ...` arm for every case you don't name.

**A kept value of an old shape.** When you add a field to `Diary` or `Visit`, the kept diary no longer matches the new struct. `kept` gives `none`, the mod log says why, and the diary starts empty. Give a new field a first value so a new diary is easy to start.

**`_` in a match.** Other languages write the case for everything else as `_`. LumaScript stops with `error S0021: '_' does not match every value here: write 'else =>'`. Write `else =>`.

## Next

In [Chapter 7: Hooks and your own objects](07-hooks-and-actors.md), you change what the game's own functions do, and make a Goomba of your own.
