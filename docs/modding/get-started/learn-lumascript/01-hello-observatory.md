---
title: "Chapter 1: Hello, Observatory"
shortTitle: 1. Hello, Observatory
intro: Write your first script, play it in the game, and change it while the game runs.
contentType: get-started
---

## What you make

A mod that greets you in every galaxy you enter. When a stage is ready, a message with the galaxy's name and the star number appears in the middle of the screen, and a line goes into the mod log.

## How it works

The game runs, and your mod waits for things to happen. Each `on` block in your script is a piece of code the game runs at one moment:

```text
 game starts ──► on start          (once)
     │
 you pick a star
     │
 stage loads ──► on stage ready    (once a stage, when you can play)
     │
 you play ...
```

You never call these blocks yourself. You say when they run, and the game calls them.

## The script

1. Make the mod's folder, and add LumaKit to its needs. LumaKit is a library of ready-made parts, such as the message on the screen.

   ```shell
   lumalink new hello-observatory --id hello-observatory --name "Hello Observatory" --summary "Says hello in every galaxy you enter." --author YOUR-NAME
   lumalink add need lumakit hello-observatory
   ```

   LumaLink writes `hello-observatory/luma.json`, the file that describes your mod:

   <!-- sample file: luma.json -->
   ```json luma.json
   {
     "format": "1.1",
     "id": "hello-observatory",
     "version": "0.1.0",
     "name": "Hello Observatory",
     "summary": "Says hello in every galaxy you enter.",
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
     ]
   }
   ```

1. Create `hello-observatory/source/main.lum` with this code:

   <!-- sample file: source/main.lum -->
   ```lumascript source/main.lum
   use kit.hud
   use kit.stage

   on start {
       log "Hello from my first mod"
   }

   on stage ready {
       if let s = stage.current() {
           hud.popup("Welcome", "{s.title}, star {s.scenario}")
           log "entered {s.name}"
       }
   }
   ```

* `use kit.hud` and `use kit.stage` let the script use two LumaKit modules by their short names, `hud` and `stage`.
* `log` writes a line to the mod log. Text in quotes can hold values in braces: `"entered {s.name}"`.
* `stage.current()` gives the stage you are in. It might give nothing, for example on the title screen, so `if let s = ...` runs the block only when there is a stage, with the stage in `s`. [Chapter 2](02-values-and-safety.md) explains this.
* `hud.popup` shows a title and a line over the middle of the screen for three seconds.

## Try it

1. Start the game with your mod in Dev Mode:

   ```shell
   lumalink run hello-observatory
   ```

   LumaLink builds the mod, adds it to the game and starts the game. Dev Mode plays on saves of its own, so your own saves are never written.

1. Choose a file and enter Good Egg Galaxy. When the stage is ready, "Welcome" and "Good Egg Galaxy, star 1" appear.

1. Leave the game running. In `main.lum`, change `"Welcome"` to `"Welcome back"` and save the file. LumaLink builds the change and the game reloads your code. Enter another galaxy to see the new title.

1. Read the mod log. In the game, open **Settings**, select **Mods**, then **Log** and **Open**. Under your mod's name you see `Hello from my first mod` and an `entered` line for each stage.

You can also click **Play in Nebula** in the LumaLink window instead of running `lumalink run`. For more about Dev Mode, see [Reloading a mod while playing](../../how-tos/reloading-a-mod-while-playing.md).

## Challenge

Count the stages you have entered since the game started, and show the count in the message: "Good Egg Galaxy, star 1 (stage 3 today)".

Hint: a `var` outside every block keeps its value between runs of the blocks.

<details><summary>Show a solution</summary>

```lumascript
use kit.hud
use kit.stage

var entered = 0

on stage ready {
    if let s = stage.current() {
        entered += 1
        hud.popup("Welcome", "{s.title}, star {s.scenario} (stage {entered} today)")
    }
}
```

`entered` lives as long as your mod's code does. When you save a change and the code reloads, it starts again at 0. [Chapter 6](06-data-and-reloads.md) shows how to keep it.

</details>

## Watch out

**A module you did not `use`.** Each LumaKit module needs its `use` line. This script uses `kit.player` without one:

<!-- sample: S0047 -->
```lumascript
on stage ready {
    if let p = player.pos() {
        log "Mario is at {p}"
    }
}
```

```text
error S0047: `player` names nothing here: no local, no name of the module or its uses, no standard name, nothing of the game (source/main.lum:2:16)
```

Add `use kit.player` at the top of the file.

**A name the language keeps for itself.** Words such as `start`, `stop`, `task`, `wait` and `state` are part of the language, so they can't name your values. `var start = 0` stops with `error S0001: found 'start', expected a name`. Choose another name, such as `first`.

## Next

In [Chapter 2: Values and safety](02-values-and-safety.md), you show how far Mario is from where he started.
