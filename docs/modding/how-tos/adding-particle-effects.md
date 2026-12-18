---
title: Adding particle effects
shortTitle: Add particle effects
intro: Create custom particle effects, override base game particles, and spawn effects on actors and joints from code.
contentType: how-tos
---

## About particle effects

Sparkles, smoke, glows, and trails are driven by particle effects. Each effect consists of one or more emitters that spawn textured particles with animated motion, scale, alpha, and color.

You define all particle effects for a mod layer in a single `effects.json` file. Nebula cooks this file into the native particle format so custom effects run through the game's particle system across all graphics backends with no runtime overhead.

With `effects.json`, you can:

* Create new particle effects from scratch or by inheriting from an existing game particle.
* Override base game particles so every instance in the game uses your modified appearance.
* Trigger custom or game effects from LumaScript on any actor or joint.

## Prerequisites

* LumaLink and an installed copy of Nebula. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* An existing mod folder. For more information, see [Creating a mod](creating-a-mod.md).

## Looking at the game's particles

Every base game particle has a unique name (such as `CommonGlow00`) and shares the same JSON schema used by mods. Extract the game's particle bank to inspect existing settings or use them as a starting point:

```shell
lumalink extract ParticleData/Effect.arc/Particles.jpc --output game-particles
```

LumaLink writes `Particles.jpc.json` next to the extracted archive file, containing every base game particle and all of its properties in the exact format accepted by `effects.json`.

## Writing the effects file

Create `layers/base/assets/effects.json`:

```json
{
  "textures": { "Spark": "textures/spark.png" },
  "effects": {
    "sparkle": {
      "draw": "3D",
      "particles": [
        {
          "like": "CommonGlow00",
          "textures": { "sprite": "Spark" },
          "emitter": { "rate": 4.0, "life": 40 },
          "shape": { "primary": "ffd040ff" }
        }
      ]
    }
  },
  "replace": {
    "CommonGlow00": { "shape": { "primary": "80c0ffff" } }
  }
}
```

The file has three optional top-level sections:

| Section | Purpose |
|---|---|
| `textures` | Maps custom texture names to PNG or JPEG paths relative to `assets/` |
| `effects` | Defines new named effects owned by your mod |
| `replace` | Overrides properties of existing base game particles by name |

### New effects

Effect names must start with a lowercase letter and use only lowercase letters, digits, and `_` (up to 64 characters, and not ending in two digits). Each effect object defines:

* `particles`: An ordered array of 1 to 16 particle emitter definitions.
* `draw`: The render pass where the effect draws.

| `draw` value | Render pass |
|---|---|
| `3D` | Standard 3D scene pass; pauses with gameplay (default) |
| `PAUSE_IGNORE` | 3D scene pass that continues animating while the game is paused |
| `INDIRECT` | Screen-warp refraction pass (such as heat haze) |
| `AFTER_INDIRECT` | Drawn after screen-warp passes, over refracted water |
| `BLOOM_EFFECT` | Drawn into the bloom buffer for additive glow |
| `AFTER_IMAGE_EFFECT` | Drawn into the after-image trail pass |

Nebula namespaces custom effects as `MOD-ID:NAME`, preventing collisions with base game effects or other mods.

### A particle

Each particle entry either inherits from a base game particle specified by `like`, or starts from a plain glowing dot if `like` is omitted. Only the properties you specify are overridden:

```json
{
  "like": "CommonGlow00",
  "emitter": { "rate": 4.0, "life": 40 },
  "shape": { "primary": "ffd040ff", "size": [5.0, 5.0] }
}
```

Particle properties are organized into the same groups shown in the extracted `Particles.jpc.json`:

| Group | Controls |
|---|---|
| `emitter` | Emission `rate`, particle `life`, spawn `volume`, velocity, and spread |
| `shape` | Particle `size`, `primary` and `environment` colors, blend mode, billboard facing, and texture animation |
| `extra` | Over-lifetime fade-in, fade-out, scaling, and rotation |
| `child` | Secondary child particles emitted by each parent particle |
| `second_texture` | Secondary texture overlay and indirect screen-warp texture flags |
| `fields` | Physical forces (`type`: `gravity`, `air`, `magnet`, `newton`, `vortex`, `random`, `drag`, `convection`, or `spin`) |
| `keys` | Keyframe animation tracks specifying a target `value`, `keys`, and loop flag |
| `primary_colors`, `environment_colors` | Color gradients over each particle's lifetime |

Write colors as 8-digit lowercase or uppercase hex strings in `rrggbbaa` order (for example, `ffd040ff`). To strip an inherited `extra`, `child`, or `second_texture` block, set it to `null`. Unknown keys are rejected with a list of valid field names.

### Textures

Assign textures to a particle by role:

```json
"textures": { "sprite": "Spark", "second": "mr_noise00_i" }
```

| Role | Purpose |
|---|---|
| `sprite` | Primary particle sprite texture |
| `child` | Sprite texture for child particles |
| `second` | Secondary blended texture (enable via `second_texture.second_on`) |
| `indirect` | Screen-warp distortion texture (enable via `second_texture.indirect_on`) |

Each texture value can reference either a custom texture declared in `textures` or a base game particle texture name. When inheriting via `like`, specifying a role overrides only that role.

To animate a particle's sprite across multiple frames, list them in `texture_frames` (playback starts at the first entry):

```json
"texture_frames": ["Spark0", "Spark1", "Spark2"]
```

## Changing a game particle

To modify an existing game particle everywhere it appears, list it under `replace` with only the fields you want to change:

```json
"replace": {
  "CommonGlow00": { "shape": { "primary": "80c0ffff" } }
}
```

The overridden particle retains its internal ID so all base game tables continue referencing it. Replacements always apply against the original base game particle rather than stacking across mods. If two mods replace the same particle, the mod higher in the load order wins and Nebula logs both mod IDs.

## Starting an effect from code

Use the `svc.content.fx` service to spawn effects on actors. No special permissions are required. Reference your mod's effects with `effect "NAME"` so the compiler verifies at build time that the effect exists in `effects.json`.

```lumascript
use svc.content.fx

on stage "EggStarGalaxy" {
    guard let mario = MarioAccess::getPlayerActor() else {
        return
    }
    let sparkle = fx.start(mario, effect "sparkle", "HandR", none, true)
    fx.tint(sparkle, 1.5, #FFFFFFFF)
}
```

`fx.start` accepts five arguments:

1. The target actor.
1. The effect reference (`effect "NAME"` for your mod's effects, or a string name for base game effects).
1. The joint name to spawn at, or `none` to spawn at the actor's root.
1. An optional `LumaPlace` specifying an offset (in game units) and rotation (in degrees) in joint space, or `none`.
1. A boolean: `true` to follow the joint every frame, or `false` to remain at the spawn position.

`fx.start` returns an effect handle. The effect stops when you call `fx.stop(handle, now)`, or automatically when the actor is destroyed, the stage unloads, or the mod stops. Passing `false` for `now` lets existing particles fade out naturally; passing `true` clears them immediately.

Call `fx.tint(handle, scale, colour)` to multiply an active effect's scale and tint color at runtime.

To spawn effects on joints or sockets of an attached custom model, use `fx.start_on_model`. For details on defining sockets, see [Adding models](adding-models.md#sockets).

> [!TIP]
> LumaKit manages effect lifecycles automatically for custom actors, items, and power-up forms through their `aura`, `shine`, and `trail` fields. For more information, see [About LumaKit](../concepts/lumakit.md).

## Troubleshooting

`lumalink check` halts on the first error in `effects.json` and prints the exact JSON pointer to the offending field (for example, `/effects/sparkle/particles/0/emitter/rate`).

| Error or note | Resolution |
|---|---|
| `A value that is not one of its group's names` | Use a valid property name listed in the error message or in `Particles.jpc.json`. |
| `A value out of its range, or not one of its choices` | Adjust the value to fall within the allowed range or enum options. |
| `A color that is not rrggbbaa` | Format colors as 8 hexadecimal digits (`rrggbbaa`). |
| `A texture that is neither the file's nor the game's` | Declare the texture under `textures`, or verify the base game texture name. |
| `A game particle to start from, or to replace, that the game doesn't have` | Check the exact spelling against the extracted `Particles.jpc.json`. |
| `A role is named but the record does not draw it` | Informational note: enable `second_texture.second_on` or `indirect_on`, or remove the unused role. |

At runtime, check the mod log for particle diagnostics:

* `Content.EffectEmpty`: An effect started but emitted no particles for one second.
* `Content.MissingEffect`: The requested effect name does not exist.
* `Content.MissingJoint`: The specified joint was not found on the actor.

For more information, see [Reading the mod log](reading-the-mod-log.md).

## Further reading

* [Adding models](adding-models.md)
* [About LumaKit](../concepts/lumakit.md)
* [Services](../concepts/services.md)
