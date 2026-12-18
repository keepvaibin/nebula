---
title: "Chapter 1: Hello, Observatory"
shortTitle: 1. Hello, Observatory
intro: Write your first LumaScript mod, launch it in Nebula with live reload, and watch your edits appear in real time.
contentType: get-started
---

## What you make

You will build a welcome mod that greets you every time you land in a galaxy. As soon as a stage finishes loading, a banner pops up showing the galaxy's name and star number, and an entry is written to the mod log.

## How it works

Instead of running top-to-bottom like a command-line script, a Nebula mod reacts to moments in the game's lifecycle. Each `on` block tells Nebula *when* to run your code:

```text
 game launches ──► on start          (runs once when Nebula starts)
       │
 you choose a star
       │
 stage loads   ──► on stage ready    (runs once per stage when gameplay begins)
       │
 you play ...
```

You never call `on start` or `on stage ready` directly—Nebula invokes them automatically at the right moment.

## The script

Let's assemble the mod in three quick steps.

### Step 1: Scaffold the project

Create the mod folder and add **LumaKit** as a dependency (LumaKit provides ready-made helpers like `hud.popup` and `stage.current`):

```shell
lumalink new hello-observatory --id hello-observatory --name "Hello Observatory" --summary "Says hello in every galaxy you enter." --author YOUR-NAME
lumalink add need lumakit hello-observatory
```

Replace `YOUR-NAME` with your name. LumaLink creates `hello-observatory/luma.json`:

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
      "RMGJ01"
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

> [!NOTE]
> `RMGE01` (North America), `RMGP01` (Europe), and `RMGJ01` (Japan) are the verified disc regions. You can also include `"RMGK01"` if you want to opt into experimental Korean disc support.

### Step 2: Import LumaKit and log startup

Create `hello-observatory/source/main.lum`. Start by importing `kit.hud` and `kit.stage`, then add an `on start` block to confirm your mod loaded:

```lumascript
use kit.hud
use kit.stage

on start {
    log "Hello from my first mod"
}
```

* `use kit.hud` brings the module into scope under its short name `hud` (and `use kit.stage` brings in `stage`).
* `log` writes a message to Nebula's mod log—your best friend for debugging.

### Step 3: Greet the player in every galaxy

Now add an `on stage ready` handler that reads the active stage and displays a 3-second popup banner. Your complete `hello-observatory/source/main.lum` should look like this:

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

Notice two handy features here:

* **String interpolation:** Wrapping any expression in `{...}` inside a string—like `"{s.title}, star {s.scenario}"`—inserts its value automatically.
* **Safe optionals:** `stage.current()` might return `none` (for example, on the title screen). Writing `if let s = stage.current()` runs the block only when a stage exists, binding it to `s`. You will explore optionals in depth in [Chapter 2](02-values-and-safety.md).

## Try it

1. Launch Nebula with your mod in **Dev Mode**:

   ```shell
   lumalink run hello-observatory
   ```

   LumaLink compiles your script, loads it into Nebula, and watches your source folder for edits. Dev Mode uses isolated saves so your personal progress stays untouched.

2. Pick a save file and launch into Good Egg Galaxy. As soon as you can move Mario, the banner **"Welcome — Good Egg Galaxy, star 1"** appears on screen.
3. **Test hot reload:** Leave Nebula open! In `source/main.lum`, change `"Welcome"` to `"Welcome back"` and save the file. LumaLink rebuilds and reloads your code live—fly to another galaxy (or re-enter Good Egg) to see your new greeting immediately.
4. **Inspect the mod log:** Open **Settings** > **Mods** > **Log** > **Open**. Under **Hello Observatory**, you will see `Hello from my first mod` followed by `entered EggStarGalaxy`.

> [!TIP]
> Prefer a GUI? Open the folder in the **LumaLink** desktop app and click **Play in Nebula** instead of running `lumalink run`. See [Reloading a mod while playing](../../how-tos/reloading-a-mod-while-playing.md) for more Dev Mode tips.

## Quick check

What happens if you fly into **Honeyhive Galaxy** and then return to the **Comet Observatory**?

* **A.** Both `on start` and `on stage ready` run twice.
* **B.** `on start` ran once at launch; `on stage ready` runs each time a new stage finishes loading.
* **C.** Neither runs until you restart Nebula.

<details><summary>Check your answer</summary>

**Answer: B.** `on start` executes once when your mod initializes at launch (or after a Dev Mode hot reload). `on stage ready` fires every time a stage finishes loading and hands control to the player.

</details>

## Challenge

Upgrade your greeting to count how many stages you have visited during this session:

`"Good Egg Galaxy, star 1 (stage 3 today)"`

<details><summary>Need a hint?</summary>

Declare a mutable variable with `var entered = 0` at the top level of `main.lum` (outside every `on` block), increment it with `entered += 1` inside `on stage ready`, and insert `{entered}` into the `hud.popup` string.

</details>

<details><summary>Show solution</summary>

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

`entered` stays alive for the entire game session, but resets to `0` whenever you hot-reload your code. In [Chapter 6](06-data-and-reloads.md), you will learn how to preserve state across reloads.

</details>

## Watch out

### Forgetting a `use` import

Every LumaKit module must be imported before you reference it. Calling `player.pos()` without `use kit.player` fails to compile:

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

**Fix:** Add `use kit.player` at the top of `source/main.lum`.

### Using a reserved keyword as a variable name

Words like `start`, `stop`, `task`, `wait`, and `state` are reserved keywords in LumaScript. Writing `var start = 0` triggers `error S0001: found 'start', expected a name`. Pick a descriptive name instead, such as `var first = 0`.

## Next

In [Chapter 2: Values and safety](02-values-and-safety.md), you will build a live distance meter and master LumaScript's null-safe optional types.
