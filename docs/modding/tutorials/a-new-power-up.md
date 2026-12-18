---
title: Adding a new power-up
shortTitle: A new power-up
intro: Create a Gold Flower power-up that transforms Mario into Gold Mario and lets him spin-throw bouncing gold balls.
contentType: tutorials
example: a-new-power-up
---

## Introduction

In this tutorial, you will build a custom power-up—the Gold Flower—and place it near the starting point of Good Egg Galaxy. Touching the flower transforms Mario into glowing Gold Mario. Spinning throws a bouncing gold ball that makes defeated enemies flash gold, drop three coins, and disappear. Taking damage ends the form.

You will learn how to:

* Bind a custom character model to Mario's skeleton with `lumalink add character`.
* Customize built-in particle effects and add positioned sound effects.
* Register a custom player form (`kit.player.form`) and collectible item (`kit.item`).
* Spawn bouncing projectiles (`kit.projectile`), handle collision responses, and tint defeated actors over multiple frames.

The finished mod download includes placeholder models for Gold Mario, the flower, and the ball. You can replace any of those `.glb` files with custom models of the same names.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* A character model in glTF binary format (`.glb`) for Gold Mario, or the placeholder models from the finished mod download.

## Target folder layout

When finished, your mod directory will look like this:

```text
a-new-power-up/
  luma.json
  source/main.lum
  layers/base/assets/GoldFlower.glb        the collectible flower
  layers/base/assets/GoldBall.glb          the projectile
  layers/base/assets/GoldMario.glb         Gold Mario bound to Mario's skeleton
  layers/base/assets/effects.json          aura, shine, trail, and burst particle effects
  layers/base/assets/GetGold.wav, GetGold.sound.json
  layers/base/assets/ThrowGold.wav, ThrowGold.sound.json
  layers/base/patches/StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo.json
  tests/gold/test.json
```

## Step 1: Create the mod, dependencies, and options

1. Scaffold the project, add LumaKit as a dependency, and define two player-configurable numeric options:

   ```sh
   lumalink new a-new-power-up --id gold-flower --name "Gold Flower" --summary "A flower that turns Mario gold; a spin throws a gold ball." --author YOUR-NAME
   lumalink add need lumakit a-new-power-up
   lumalink add option balls_at_once a-new-power-up --kind number --default 2 --min 1 --max 4 --step 1 --name "Balls at once"
   lumalink add option flash_frames a-new-power-up --kind number --default 20 --min 5 --max 60 --step 5 --name "Flash frames"
   ```

   Replace `YOUR-NAME` with your name or handle.

1. Optionally, localize the mod's name, summary, and option labels for all 14 game languages. You can run `lumalink add text LANGUAGE a-new-power-up --name NAME --summary SUMMARY` for each language, then add option labels under `"options"` in `luma.json`:

   ```json luma.json
   {
     "format": "1.0",
     "id": "gold-flower",
     "version": "1.0.0",
     "name": "Gold Flower",
     "summary": "A flower that turns Mario gold; a spin throws a gold ball.",
     "text": {
       "UsEnglish": {"name": "Gold Flower", "summary": "A flower that turns Mario gold; a spin throws a gold ball.", "options": {"balls_at_once": {"name": "Balls at once"}, "flash_frames": {"name": "Flash frames"}}},
       "EuEnglish": {"name": "Gold Flower", "summary": "A flower that turns Mario gold; a spin throws a gold ball.", "options": {"balls_at_once": {"name": "Balls at once"}, "flash_frames": {"name": "Flash frames"}}},
       "UsFrench": {"name": "Fleur d'or", "summary": "Une fleur qui rend Mario doré ; une toupie lance une boule d'or.", "options": {"balls_at_once": {"name": "Boules à la fois"}, "flash_frames": {"name": "Durée de l'éclat (images)"}}},
       "EuFrench": {"name": "Fleur d'or", "summary": "Une fleur qui rend Mario doré ; une toupie lance une boule d'or.", "options": {"balls_at_once": {"name": "Boules à la fois"}, "flash_frames": {"name": "Durée de l'éclat (images)"}}},
       "UsSpanish": {"name": "Flor dorada", "summary": "Una flor que vuelve dorado a Mario; un giro lanza una bola de oro.", "options": {"balls_at_once": {"name": "Bolas a la vez"}, "flash_frames": {"name": "Duración del destello (fotogramas)"}}},
       "EuSpanish": {"name": "Flor dorada", "summary": "Una flor que vuelve dorado a Mario; un giro lanza una bola de oro.", "options": {"balls_at_once": {"name": "Bolas a la vez"}, "flash_frames": {"name": "Duración del destello (fotogramas)"}}},
       "EuGerman": {"name": "Goldblume", "summary": "Eine Blume, die Mario golden macht; eine Drehung wirft eine Goldkugel.", "options": {"balls_at_once": {"name": "Kugeln gleichzeitig"}, "flash_frames": {"name": "Blitzdauer (Bilder)"}}},
       "EuItalian": {"name": "Fiore d'oro", "summary": "Un fiore che rende Mario d'oro; una piroetta lancia una palla d'oro.", "options": {"balls_at_once": {"name": "Palle alla volta"}, "flash_frames": {"name": "Durata del lampo (fotogrammi)"}}},
       "EuDutch": {"name": "Goudbloem", "summary": "Een bloem die Mario goud maakt; een draai gooit een gouden bal.", "options": {"balls_at_once": {"name": "Ballen tegelijk"}, "flash_frames": {"name": "Flitsduur (beelden)"}}},
       "UsPortuguese": {"name": "Flor Dourada", "summary": "Uma flor que deixa Mario dourado; um giro lança uma bola de ouro.", "options": {"balls_at_once": {"name": "Bolas ao mesmo tempo"}, "flash_frames": {"name": "Duração do brilho (quadros)"}}},
       "JpJapanese": {"name": "ゴールドフラワー", "summary": "マリオが金色になる花。スピンで金のボールを投げます。", "options": {"balls_at_once": {"name": "同時に出せるボール"}, "flash_frames": {"name": "光る長さ(フレーム)"}}},
       "KrKorean": {"name": "골드 플라워", "summary": "마리오를 금색으로 바꾸는 꽃. 스핀으로 금 공을 던집니다.", "options": {"balls_at_once": {"name": "동시에 던지는 공"}, "flash_frames": {"name": "번쩍임 길이(프레임)"}}},
       "CnSimpChinese": {"name": "黄金花", "summary": "让马力欧变成金色的花，旋转可投出金球。", "options": {"balls_at_once": {"name": "同时存在的球数"}, "flash_frames": {"name": "闪光时长（帧）"}}},
       "TwTradChinese": {"name": "黃金花", "summary": "讓瑪利歐變成金色的花，旋轉可投出金球。", "options": {"balls_at_once": {"name": "同時存在的球數"}, "flash_frames": {"name": "閃光時長（格）"}}}
     },
     "authors": ["you"],
     "game": { "id": "RMG" },
     "options": [
       {"key": "balls_at_once", "kind": "number", "name": "Balls at once", "min": 1, "max": 4, "step": 1, "default": 2},
       {"key": "flash_frames", "kind": "number", "name": "Flash frames", "min": 5, "max": 60, "step": 5, "default": 20}
     ],
     "needs": [{ "id": "lumakit", "version": ">=1.0.0" }],
     "layers": [{ "name": "base" }],
     "code": { "platforms": ["windows-x64", "linux-x64", "linux-arm64", "macos-arm64", "macos-x64", "android-arm64", "android-x64"]}
   }
   ```

## Step 2: Import the models

1. Bind your Gold Mario character model to Mario's skeleton:

   ```sh
   lumalink add character figure.glb a-new-power-up --as GoldMario
   ```

   LumaLink maps the source joints to Mario's skeleton, scales the mesh to match Mario's height (1 glTF meter = 100 game units), and outputs `layers/base/assets/GoldMario.glb`. Base Mario remains unmodified—LumaKit swaps in `GoldMario` only while the power-up form is active.

1. Copy `GoldFlower.glb` and `GoldBall.glb` into `a-new-power-up/layers/base/assets/`.

## Step 3: Add particle effects and sounds

1. Create `a-new-power-up/layers/base/assets/effects.json`. Each entry clones a base game particle emitter (`"like"`) and overrides its primary color in `RRGGBBAA` hex format:

   ```json
   {
     "effects": {
       "gold_aura": { "particles": [ { "like": "CoinFlowerGlow00", "shape": { "primary": "ffd040ff" } } ] },
       "gold_flower_shine": { "particles": [ { "like": "CommonGlow00", "shape": { "primary": "ffe070ff" } } ] },
       "gold_ball_trail": { "particles": [ { "like": "FireBall00", "shape": { "primary": "ffc830ff" } } ] },
       "gold_ball_burst": { "particles": [ { "like": "FireBallBreak00", "shape": { "primary": "ffd040ff" } } ] }
     }
   }
   ```

1. Copy `GetGold.wav` and `ThrowGold.wav` into `a-new-power-up/layers/base/assets/`.

1. Create `GetGold.sound.json` for the pickup sound (non-positional, full volume anywhere):

   ```json
   { "kind": "effect", "file": "GetGold.wav", "volume": 0.9, "positioned": false }
   ```

1. Create `ThrowGold.sound.json` for the throw sound (3D positioned at the projectile origin with subtle random pitch variation):

   ```json
   { "kind": "effect", "file": "ThrowGold.wav", "volume": 0.8, "pitch": [0.95, 1.05], "distance": [300, 3000] }
   ```

For more details, see [Adding particle effects](../how-tos/adding-particle-effects.md) and [Adding sounds and music](../how-tos/adding-sounds-and-music.md).

## Step 4: Place the Gold Flower in Good Egg Galaxy

Create `a-new-power-up/layers/base/patches/StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo.json` to spawn the flower a few steps ahead of Mario's starting position:

```json
{
  "patch": 1,
  "key": ["l_id"],
  "add": [
    {
      "name": "gold-flower/GoldFlower",
      "l_id": 9411,
      "pos_x": -3439.8, "pos_y": -13081.3, "pos_z": -15575.5,
      "dir_x": 0.0, "dir_y": 0.0, "dir_z": 0.0,
      "scale_x": 1.0, "scale_y": 1.0, "scale_z": 1.0,
      "Obj_arg0": -1, "Obj_arg1": -1, "Obj_arg2": -1, "Obj_arg3": -1,
      "Obj_arg4": -1, "Obj_arg5": -1, "Obj_arg6": -1, "Obj_arg7": -1
    }
  ]
}
```

## Step 5: Implement the form, item, and projectile logic

The script in `a-new-power-up/source/main.lum` ties four parts together:

1. **Form and item registration (`on start`)**: Defines the `gold` form with `form.define` and links it to the `GoldFlower` collectible via `item.define`.
2. **Spin throwing (`throw_ball`)**: Prunes despawned balls, enforces the `balls_at_once` cap, and launches a bouncing projectile ahead of Mario.
3. **Collision resolution (`hit`)**: Bounces off terrain, passes through Mario and immune objects, sends the standard fireball attack message to enemies, triggers the gold flash, and pops three coins.
4. **Hit flash animation (`flash`)**: A frame-by-frame task that tints the defeated enemy gold and fades the tint over `flash_frames` frames.

Create `a-new-power-up/source/main.lum` with this code:

```lumascript
use kit.player.form
use kit.item
use kit.projectile
use svc.draw.inst as inst

option balls_at_once: int
option flash_frames: int

let BALL_SPEED: f32 = 35.0          // game units per frame
let BALL_LIFE: u32 = 180            // frames
let BALL_RADIUS: f32 = 20.0         // the ball model is 40 units across

var balls: list<ref<LiveActor>> = []

fn became_gold(player: MarioActor) {
    log fact "gold" true
}

fn ended(player: MarioActor, why: form.Ended) {
    log fact "gold" false
}

fn throw_ball(player: MarioActor) {
    balls = balls.filter(fn(b: ref<LiveActor>) -> bool { return b.get() != none })
    if balls.len() >= balls_at_once { return }
    var front = vec3(0.0, 0.0, 0.0)
    MR::getPlayerFrontVec(var front)
    let up = player.mGravity * -1.0
    let ball = projectile.throw(projectile.Shot {
        look: model "GoldBall"
        from: player.mPosition + front * 80.0 + up * 60.0
        velocity: front * BALL_SPEED
        falls: true                              // it bounces along the ground, as a fireball does
        bounces: 3
        life_frames: BALL_LIFE
        radius: BALL_RADIUS
        trail: effect "gold_ball_trail"
        burst: effect "gold_ball_burst"
        sound_throw: sound "ThrowGold"
        on_hit: hit
    })
    if let b = ball { balls.push(b) }
    log fact "balls_out" balls.len()
}

fn hit(h: projectile.Hit, mine: HitSensor, other: HitSensor) -> projectile.Then {
    if h.map { return projectile.Then.Bounce }
    if MR::isSensorPlayer(other) { return projectile.Then.Pass }   // the ball starts beside the player: pass by
    if not MR::sendArbitraryMsg(ACTMES_FIREBALL_ATTACK as u32, other, mine) {   // what Fire Mario's ball sends
        return projectile.Then.Pass                       // what a fireball does not hurt: flies on through
    }
    if let enemy = other.mHost {
        start flash(ref(enemy))
        if can(MR::appearCoinPop) {                       // callback arguments do not prove stage preconditions
            MR::appearCoinPop(enemy, enemy.mPosition, 3)
        }
        log fact "defeated" true
    }
    return projectile.Then.Burst
}

task flash(e: ref<LiveActor>) {
    for f in 0..flash_frames {
        let fade = 1.0 - f as f32 / flash_frames as f32
        if let a = e.get() {
            let i = inst.of(a)
            inst.set_colour(i, color(1.0, 1.0 - 0.16 * fade, 1.0 - fade, 1.0))
            inst.release(i)
        } else { return }
        wait 1 frames
    }
}

on start {
    let gold = form.define(form.Form {
        id: "gold"
        look: model "GoldMario"                  // drawn on Mario's skeleton
        aura: effect "gold_aura"
        ends_on_damage: true
        on_spin: throw_ball
        on_start: became_gold
        on_end: ended
    })
    item.define(item.Item {
        id: "GoldFlower"                         // placed in a stage as "gold-flower/GoldFlower"
        look: model "GoldFlower"
        shine: effect "gold_flower_shine"
        sound_get: sound "GetGold"
        gives: item.Gives.Form(gold)
    })
}
```

Key implementation details:

* **Active projectile cap**: `balls.filter(...)` removes references whose actors have burst or expired, keeping active projectiles at or below `balls_at_once`.
* **Launch offset**: `player.mPosition + front * 80.0 + up * 60.0` spawns each ball ahead of and above Mario's feet, using `player.mGravity * -1.0` so the offset works at any spherical planet orientation.
* **Fireball attack message**: `MR::sendArbitraryMsg(ACTMES_FIREBALL_ATTACK as u32, other, mine)` reuses the same damage channel as Fire Mario's fireballs. Returning `projectile.Then.Pass` lets the ball fly through objects that ignore fireballs, while returning `projectile.Then.Burst` destroys the ball on a successful hit.
* **Runtime capability check**: Because `hit` is passed as a callback value, LumaLink cannot statically prove stage preconditions inside it. Checking `can(MR::appearCoinPop)` verifies those preconditions safely before spawning coins.
* **Releasing draw handles**: Every `inst.of(a)` handle acquired inside `flash` is released with `inst.release(i)` before `wait 1 frames`.

## Step 6: Build, validate, and test the mod

Run the full check, build, test, and pack sequence:

```sh
lumalink check a-new-power-up
lumalink build a-new-power-up
lumalink test a-new-power-up
lumalink pack a-new-power-up
```

* `lumalink check` validates all assets, JSON patches, and LumaScript types (`Errors: 0`).
* `lumalink build` compiles native code for every platform listed in `luma.json`.
* `lumalink test` runs `tests/gold/test.json`: Mario picks up the Gold Flower, spins to hit a spawned Goomba, spins three more times (confirming at most 2 active balls), and takes damage from a second Goomba to end the form. Confirm it prints `pass`.
* `lumalink pack` writes `gold-flower-1.0.0.luma` beside the mod folder.

## Step 7: Play the mod in Nebula

1. Drag `gold-flower-1.0.0.luma` onto the Nebula window and enable **Gold Flower** on the **Mods** page.
1. Enter Good Egg Galaxy and walk into the Gold Flower ahead of Mario. Confirm Mario turns gold and emits a golden aura.
1. Spin to throw gold balls at enemies and confirm they flash gold and drop three coins.
1. Take damage from an enemy and confirm Mario returns to normal.

## Quick check

Why does `hit` check `if can(MR::appearCoinPop)` before calling `MR::appearCoinPop(enemy, enemy.mPosition, 3)`?

- **A.** Because `MR::appearCoinPop` is only available on Windows and Linux builds.
- **B.** Because `hit` is passed as a callback function value, so LumaLink requires a runtime proof (`can(...)`) before allowing calls with stage preconditions.
- **C.** Because Goombas cannot drop coins unless the player has at least one coin.

<details><summary>Check your answer</summary>

**Answer: B.** When a function is passed as a callback (like `on_hit: hit`), the compiler cannot statically prove which scene state holds when it runs. Wrapping the call in `if can(MR::appearCoinPop)` checks its preconditions safely at runtime.

</details>

### Try it yourself

Open the **Mods** page while playing and raise **Balls at once** from `2` to `4`, then spin rapidly in Good Egg Galaxy to verify the live option limit without restarting.

## Next steps

* [Making a game mode: Balloon World](balloon-world.md)
* [LumaKit: player.form](../reference/lumakit/player-form.md)
* [LumaKit: item](../reference/lumakit/item.md)
* [LumaKit: projectile](../reference/lumakit/projectile.md)
