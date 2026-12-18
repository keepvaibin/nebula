---
title: Adding a new galaxy
shortTitle: A new galaxy
intro: Build an original galaxy—Orb King Galaxy—complete with generated models, collision, enemies, a multi-phase boss, a cutscene, custom music, and localized text.
contentType: tutorials
example: a-new-galaxy
---

## Introduction

In this tutorial, you will create Orb King Galaxy from scratch—a custom stage with no assets copied from the base game. It features a mossy planet with spherical gravity, three rolling Spikeroll enemies, and the Orb King boss, which wakes with a custom cutscene, switches to boss music, displays a top-right health meter, and spawns a Power Star after three stomps.

You will learn how to:

* Generate glTF models, collision meshes, and looping music tracks programmatically with Python.
* Assemble a minimal standalone galaxy from stage data tables.
* Register a galaxy, planet, gravity field, and enemies with `kit.stage`, `kit.gravity`, and `kit.actor`.
* Direct a boss introduction cutscene (`kit.cutscene`), render a boss health meter (`kit.hud`), and crossfade music (`svc.audio`).

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* Python 3 to run the content generator script (uses only the Python standard library—no extra packages required).

## Step 1: Create the mod and add LumaKit

Create the `orb-galaxy` project and declare a dependency on LumaKit:

```sh
lumalink new orb-galaxy --id orb-galaxy --name "Orb King Galaxy" --summary "A new galaxy: a mossy planet, rolling Spikerolls and the Orb King, who guards its star." --author YOUR-NAME
lumalink add need lumakit orb-galaxy
```

Replace `YOUR-NAME` with your name or handle.

## Step 2: Generate the models, collision, and music

The finished mod download includes `source/content/make_content.py`, which procedurally generates every model, collision mesh, and audio track for the galaxy. Copy `source/content/make_content.py` into `orb-galaxy/source/content/` and run it from the mod root:

```sh
python source/content/make_content.py
```

The script writes these assets into `orb-galaxy/layers/base/assets/`:

| File | Description |
|---|---|
| `NebulaPlanet.glb` | Visual planet mesh: a 20 m diameter bumpy sphere with normals, UVs, and a generated moss texture. |
| `NebulaPlanet.kcl.glb` | Walkable collision surface: a lower-resolution sphere converted automatically into KCL collision on import. |
| `Spikeroll.glb` | Enemy model: purple body with gold spikes and eyes on a two-joint skeleton, with `Wait`, `Roll`, and `Down` animations. |
| `OrbKing.glb` | Boss model: blue sphere with red eyes and a separately rigged gold crown, with `Wait`, `Slam`, `Dizzy`, `Hurt`, and `Down` animations. |
| `NebulaTheme.wav`, `BossTheme.wav` | Stereo 32 kHz looping tracks: a calm major-key planet theme and a minor-key boss theme. |
| `NebulaTheme.sound.json` | Streamed background track (`"kind": "stream"`, `"loop": true`), read from disk during playback so tracks can be several minutes long. |
| `BossTheme.sound.json` | In-memory music loop (`"kind": "effect"`, `"bus": "music"`, `"loop": true`), suitable for tracks up to 60 seconds. |

> [!NOTE]
> glTF uses meters and Nebula converts 1 meter to 100 game units, so the 20 m sphere becomes a 2000-unit-diameter planet (radius 1000). Animation clip names in the `.glb` match the action strings passed to `MR::tryStartAction`.

## Step 3: Build the stage tables and localized text

A custom galaxy lives under `layers/base/files/StageData/` as JSON representations of the game's stage archives. Copy the stage tables from the finished mod into `orb-galaxy/layers/base/files/StageData/`:

| File | Purpose |
|---|---|
| `OrbKingGalaxyScenario.arc/zonelist.bcsv.json` | Lists the galaxy's zones (one zone: `OrbKingGalaxy`). |
| `OrbKingGalaxyScenario.arc/scenariodata.bcsv.json` | Defines Scenario 1 and links it to the star's message key. |
| `OrbKingGalaxy.arc/jmp/start/common/startinfo.json` | Places Mario's spawn point at `(0, 1150, 0)`, right above the north pole of the planet. |
| `OrbKingGalaxy.arc/jmp/placement/common/planetobjinfo.json` | Adds a `GlobalPointGravity` centered at `(0, 0, 0)` so Mario and actors fall toward the planet center. |
| `OrbKingGalaxy.arc/jmp/placement/common/objinfo.json` | Empty—our LumaScript `stage.build` callback places the planet, Spikerolls, and Orb King at load time. |
| `OrbKingGalaxy.arc/camera/cameraparam.bcam.json` | Empty camera table so Nebula uses the default spherical planet camera. |
| Other tables under `jmp/` | Empty. Omitting a rail in `path/commonpathinfo` skips the opening flight cutscene (no `ScenarioStarter` needed). |

> [!TIP]
> To inspect how base-game galaxies structure these tables, extract any galaxy with `lumalink extract --game GAME-PAK -o OUTPUT-FOLDER StageData/GALAXY-NAME`. See [lumalink extract](../reference/lumalink-commands/extract.md).

Copy `layers/base/merge/MessageData/messages.json` from the finished mod to provide `OrbKingGalaxy` and `OrbKingGalaxy_Star1` in all 14 supported languages.

## Step 4: Script the galaxy, enemies, and Orb King boss

Create `orb-galaxy/source/main.lum` with the complete galaxy and boss script:

```lumascript
use kit.stage
use kit.actor
use kit.cutscene
use kit.hud
use kit.item
use kit.gravity
use svc.audio

let galaxy = "OrbKingGalaxy"
let king_most: i32 = 3

// The Orb King's fight: its health, the meter showing it, what it is doing and for how many frames.
var health: i32 = 3
var meter: hud.Meter? = none
var awake = false
var mood = "Wait"
var mood_frames: u32 = 0

on start {
    stage.define_galaxy(stage.Galaxy { name: galaxy, title: text "OrbKingGalaxy", dome: stage.Dome.Terrace,
        stars: [stage.Star { scenario: 1, title: text "OrbKingGalaxy_Star1" }] })
    stage.music(galaxy, none, sound "NebulaTheme")
    actor.define(actor.Kind { name: "Spikeroll", look: model "Spikeroll", idle_action: "Wait",
        sensors: [actor.Sensor.Body(70.0), actor.Sensor.Attack(85.0)],
        defeated_by: [actor.Attack.Spin, actor.Attack.Trample, actor.Attack.HipDrop, actor.Attack.StarBit],
        drops: item.Gives.Coins(3), on_frame: roll })
    actor.define(actor.Kind { name: "OrbKing", look: model "OrbKing", idle_action: "Wait",
        sensors: [actor.Sensor.Body(240.0), actor.Sensor.Attack(250.0)],
        defeated_by: [actor.Attack.Trample, actor.Attack.HipDrop], on_frame: king_step, on_attacked: king_hit })
    stage.build(galaxy, fn(b: stage.Builder) {
        stage.planet(b, model "NebulaPlanet", model "NebulaPlanet", vec3(0.0, 0.0, 0.0))
        stage.field(b, gravity.Field.Point { at: vec3(0.0, 0.0, 0.0) })   // everything falls toward the planet's centre
        stage.place(b, "orb-galaxy/Spikeroll", vec3(800.0, 600.0, 0.0))
        stage.place(b, "orb-galaxy/Spikeroll", vec3(-800.0, 600.0, 0.0))
        stage.place(b, "orb-galaxy/Spikeroll", vec3(0.0, 600.0, -800.0))
        stage.place(b, "orb-galaxy/OrbKing", vec3(0.0, -1000.0, 0.0), vec3(180.0, 0.0, 0.0))
    })
}

// A Spikeroll rolls at Mario once he is near.
fn roll(a: LiveActor) {
    if not holds("stage") { return }   // callback values do not prove stage preconditions
    if actor.near_player(a, 900.0) {
        MR::tryStartAction(a, "Roll")
        actor.move_toward_player(a, 0.4)
    } else {
        MR::tryStartAction(a, "Wait")
    }
}

fn set_mood(k: LiveActor, to: text) {
    mood = to
    mood_frames = 0
    MR::tryStartAction(k, to)
}

// The Orb King wakes when Mario comes near: its scene, then the fight with its own music and meter.
task wake(k: ref<LiveActor>) {
    log "the Orb King wakes"
    let watched = wait cutscene.play(cutscene.Scene { shots: [
        cutscene.Shot.Look(k, vec3(0.0, 500.0, 1400.0), 90),
        cutscene.Shot.Action(k, "Slam"),
        cutscene.Shot.Wait(40)] })
    let m = hud.meter(hud.Corner.TopRight, king_most)
    hud.set_meter(m, health)
    meter = m
    audio.music("BossTheme", 500)
    mood_frames = 0
}

// It walks toward Mario, charges at him, then sits dizzy: the time to stomp it.
fn king_step(k: LiveActor) {
    if not holds("stage") { return }
    if not awake {
        if actor.near_player(k, 1500.0) {
            awake = true
            start wake(ref(k))
        }
        return
    }
    if cutscene.active() {
        return
    }
    mood_frames += 1
    if mood == "Wait" {
        actor.move_toward_player(k, 0.3)
        if mood_frames >= 180 {
            set_mood(k, "Slam")
        }
    } else if mood == "Slam" {
        actor.move_toward_player(k, 1.6)
        if mood_frames >= 60 {
            set_mood(k, "Dizzy")
        }
    } else if mood == "Dizzy" {
        if mood_frames >= 150 {
            set_mood(k, "Wait")
        }
    } else if mood_frames >= 40 {
        set_mood(k, "Wait")
    }
}

// A stomp while it is dizzy costs it one health; the third beats it and its star appears.
fn king_hit(k: LiveActor, attack: actor.Attack) -> bool {
    if not holds("stage") or mood != "Dizzy" {
        return true
    }
    health -= 1
    log fact "king_health" health
    if let m = meter {
        hud.set_meter(m, health)
    }
    if health > 0 {
        set_mood(k, "Hurt")
        return true
    }
    if let m = meter {
        hud.remove_meter(m)
    }
    meter = none
    audio.music("NebulaTheme", 1000)
    stage.appear_star(k.mPosition, 1)
    log "the Orb King is beaten"
    return false
}
```

### How the code works

* **Galaxy registration and builder (`on start`)**: `stage.define_galaxy` registers Orb King Galaxy in the Terrace dome with one star and assigns `NebulaTheme`. Each time the stage loads, `stage.build` spawns `NebulaPlanet` with both its visual model and collision mesh, attaches a point gravity field at the origin, places three Spikerolls on the northern hemisphere, and places the Orb King inverted (`dir = (180, 0, 0)`) at the south pole `(0, -1000, 0)` so it stands upright on the far side of the planet.
* **Spikeroll AI (`roll`)**: Checks `holds("stage")` (required because `roll` is passed as a callback value, preventing `S0154`), then rolls toward Mario whenever he comes within 900 units.
* **Boss wake sequence (`wake`)**: When Mario approaches within 1500 units, `king_step` starts the `wake` task. `cutscene.play` pans the camera to the Orb King for 90 frames, triggers its `Slam` animation, waits 40 frames, creates a 3-segment meter in `hud.Corner.TopRight`, and crossfades to `BossTheme` over 500 ms.
* **Attack cycle (`king_step`)**: While awake and outside cutscenes, the boss cycles through three timed states: stalking (`Wait`, 180 frames at speed `0.3`), charging (`Slam`, 60 frames at speed `1.6`), and vulnerable (`Dizzy`, 150 frames).
* **Damage and victory (`king_hit`)**: Returning `true` from `on_attacked` tells LumaKit that the hit was handled without defeating the actor yet. Any attack outside `Dizzy` is ignored. Stomping during `Dizzy` decrements `health`, updates the HUD meter, and transitions to `Hurt`. On the third stomp, the script removes the meter, fades back to `NebulaTheme`, calls `stage.appear_star(k.mPosition, 1)`, and returns `false` so LumaKit plays the Orb King's `Down` defeat sequence.

## Step 5: Build and validate the mod

Compile and run LumaLink's full content validator:

```sh
lumalink build orb-galaxy
lumalink check orb-galaxy
```

`lumalink check` validates every `.glb` model, `.kcl.glb` collision mesh, `.sound.json` audio asset, BCSV/JMP stage table, and `messages.json` file using the same pipeline Nebula runs at import time. Confirm that the output ends with `Errors: 0`.

## Step 6: Run the automated tests

The finished mod includes two tests:

| Test | What it verifies |
|---|---|
| `tests/visit` | Enters Orb King Galaxy and captures a screenshot. Passes when the stage loads, `NebulaTheme` streams, and the ground beneath Mario matches the planet's moss-green surface. |
| `tests/boss` | Starts Mario near the Orb King on the south pole. Passes when the Orb King wakes, plays its cutscene, and displays its top-right health meter. |

Copy the `tests/` folder from the finished mod into `orb-galaxy/`, then run:

```sh
lumalink test orb-galaxy
```

Confirm that both tests report `pass`.

## Step 7: Pack and explore your galaxy

1. Package the mod:

   ```sh
   lumalink pack orb-galaxy
   ```

1. Drag the `.luma` file onto the Nebula window and enable **Orb King Galaxy** on the **Mods** page.
1. Visit the Terrace dome in the Comet Observatory, enter Orb King Galaxy, defeat the Spikerolls, walk around to the south pole to wake the Orb King, and stomp it three times while dizzy to spawn the Power Star.

## Quick check

Why does `king_hit` return `true` on the first two dizzy stomps and `false` on the third stomp?

- **A.** Returning `true` increases the boss's speed; returning `false` resets it.
- **B.** Returning `true` tells LumaKit the attack was handled and keeps the boss alive; returning `false` lets LumaKit finish defeating the actor with its `Down` animation.
- **C.** Returning `false` skips `stage.appear_star`.

<details><summary>Check your answer</summary>

**Answer: B.** In `kit.actor`, an `on_attacked` callback returns `true` when the actor absorbs or handles the hit without dying, and `false` when LumaKit should run its standard defeat sequence.

</details>

### Try it yourself

Increase `king_most` and `health` from `3` to `5` in `source/main.lum`, rebuild, and verify that the top-right boss meter automatically displays five segments.

## Next steps

* [Playing a video inside a galaxy](a-video-in-a-galaxy.md)
* [LumaKit: stage](../reference/lumakit/stage.md)
* [LumaKit: cutscene](../reference/lumakit/cutscene.md)
* [Placing objects in stages](../how-tos/placing-objects-in-stages.md)
