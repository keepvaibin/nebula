---
title: Adding animations
shortTitle: Add animations
intro: Replace existing game animations, author animations for custom models, trigger frame events, and control playback from code.
contentType: how-tos
---

## About animations in a mod

Nebula imports animations from glTF 2.0 files exported by Blender or another 3D editor. During cooking, Nebula converts each glTF clip into native game animation data so clips play with full sound, effect, and blending support with no runtime overhead.

Animations can drive the following targets:

| Animated property | glTF representation |
|---|---|
| Joint transforms | `translation`, `rotation`, and `scale` channels on skeleton joint nodes |
| Material color | `KHR_animation_pointer` targeting `baseColorFactor` |
| Material UV transform | `KHR_animation_pointer` targeting `KHR_texture_transform` offset, scale, or rotation on the base color texture |
| Material texture swaps | `extras.nebula.texture_swaps` (see [Swapping textures](#swapping-textures)) |

You can add animations in three ways:

* **Embedded in a model file:** Every animation clip inside a model's `.glb` or `.gltf` is cooked automatically with that model. See [Adding models](adding-models.md).
* **Standalone animation file (`.anim.glb`):** Overrides or adds animations for an existing game model without replacing its mesh.
* **Runtime playback from code:** Your scripts can play any clip on a model at custom speeds, configure blending and looping, and respond to frame events.

## Prerequisites

* LumaLink and an installed copy of Nebula. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* An existing mod folder. For more information, see [Creating a mod](creating-a-mod.md).

## Replacing a game animation

To override animations on a base game model without replacing its geometry, add a `.anim.glb` file to that model's archive.

1. Look up the target model archive and check its animation count:

   ```shell
   lumalink list models Kuribo
   ```

1. In your 3D editor, recreate the target model's skeleton using the exact same joint names and parent-child hierarchy, then animate it.
1. Name each animation clip to match the game animation you want to replace (for example, `Walk`). Clip matching is case-insensitive, so `Walk` replaces `walk`.
1. Export the skeleton and animations as `NAME.anim.glb`. You can choose any prefix before `.anim.glb`.
1. Add the file to the model's archive:

   ```shell
   lumalink add file GoombaWalk.anim.glb my-mod --at ObjectData/Kuribo.arc/GoombaWalk.anim.glb
   ```

1. Validate the mod:

   ```shell
   lumalink check my-mod
   ```

Each clip in your `.anim.glb` replaces the matching game clip while leaving all other clips in the archive unchanged. Any joint not keyed by your clip remains in the rest pose exported in your file.

> [!NOTE]
> LumaLink validates `.anim.glb` files against the target game model's skeleton. If LumaLink cannot detect your installed Nebula automatically, pass `--game PATH` to `lumalink check`.

### Which model an animation file moves

A `.anim.glb` file targets the sole model in its archive. If the archive contains multiple models, Nebula targets the model whose name matches the archive name (for example, `Kuribo.bdl` inside `Kuribo.arc`). If no model matches the archive name, validation fails.

### Materials in an animation file

A `.anim.glb` file can also animate materials on the base game model. Name your glTF material identically to the game material, then animate its color, texture transform, or texture swaps.

To swap textures in an animation file, name each glTF image after the base game texture you want to reference (for example, `KuriboAll.2`).

## How an animation plays

Clips loop by default. To change the playback mode, add a `nebula.play` property to the animation's glTF `extras`:

```json
"extras": { "nebula": { "play": "once" } }
```

| Value | Playback behavior |
|---|---|
| `once` | Plays once and holds on the final frame |
| `once_then_first` | Plays once and resets to the first frame |
| `loop` | Loops continuously (default) |
| `there_and_back` | Plays forward to the end, then reverses to the start once |
| `loop_there_and_back` | Loops forward and backward continuously (ping-pong) |

The game updates animations at 60 frames per second. A single clip can be up to 65,535 frames long (approximately 18 minutes).

## Swapping textures

To switch a material's base color texture at specific timestamps (for example, blinking eyes), declare `texture_swaps` in the animation's glTF `extras`. Each entry specifies a glTF `material` index and a list of `[time_seconds, texture_index]` keyframes. Each texture stays active from its timestamp until the next keyframe.

```json
"extras": {
  "nebula": {
    "texture_swaps": [
      { "material": 0, "keys": [[0.0, 1], [2.5, 2], [2.6, 1]] }
    ]
  }
}
```

> [!NOTE]
> The target material must already have a base color texture assigned in the glTF file.

## Naming events at frames

To notify your scripts when an animation reaches specific frames (for example, to trigger footstep sounds), add a `CLIP.anim.json` file to the model's archive where `CLIP` matches the animation name:

```json
{
  "events": [
    { "frame": 12, "event": "step_left" },
    { "frame": 30, "event": "step_right" }
  ]
}
```

Add the file to the model's archive:

```shell
lumalink add file Walk.anim.json my-mod --at ObjectData/Kuribo.arc/Walk.anim.json
```

Event constraints:

* `frame` must be an integer between `0` and the clip's final frame.
* `event` must be 1 to 63 characters using `A-Z`, `a-z`, `0-9`, `_`, and `.`.
* A file can define 1 to 64 events. Multiple events can fire on the same frame.

When your code plays the clip, each event fires as a `Mark` callback carrying the event name. For details, see [Playing an animation from code](#playing-an-animation-from-code).

## Playing an animation from code

Use the `svc.anim` service to play animations on any actor that has a model. This service requires no special permissions.

```lumascript
use svc.anim

var steps: u32 = 0

on stage "EggStarGalaxy" {
    guard let mario = MarioAccess::getPlayerActor() else {
        return
    }
    let how = anim.How { rate: 0.5, blend: 0, loop: 2, start: 0.0, marks: [10.0] }
    let play = anim.play(mario, "Walk", how, fn(e: anim.Event) {
        match e {
            anim.Event.Mark(socket, value, data) => { steps = steps + 1 }
            anim.Event.End(socket, status, value) => { log "the walk ended" }
        }
    })
}
```

Configure playback options with `anim.How`:

| Field | Description |
|---|---|
| `rate` | Playback speed in animation frames per game frame (`1` is normal speed, `0.5` is half speed, up to `16`; `0` defaults to `1`) |
| `blend` | Joint blend duration in frames from the previous pose (`0` uses the clip's default blend; `-1` disables blending) |
| `loop` | `0` uses the clip's authored mode, `1` forces play-once, `2` forces looping |
| `start` | Starting frame |
| `marks` | Up to 16 frame numbers that emit a `Mark` event each time playback crosses them |

Your callback receives events at the start of each frame:

* `anim.Event.Mark` fires when playback crosses a frame listed in `marks` or defined in the clip's `.anim.json` file. For `.anim.json` events, `data` contains the event name.
* `anim.Event.End` fires when playback stops—either because a non-looping clip finished, your code called `anim.stop`, another animation replaced it, or the actor or stage unloaded.

Additional playback helpers:

* `anim.play_on_model` plays a clip on a custom model you attached to an actor.
* `anim.stop(play)` stops an active playback immediately.
* `anim.frame(play)` returns the current frame of an active playback.

Starting a clip automatically plays all matching track types (joints, material colors, UV transforms, and texture swaps) together.

## Troubleshooting

| Error message | Resolution |
|---|---|
| `Joint NAME hangs from FOUND here but from PARENT in the game's model` | Re-parent the joint under `PARENT` to match the base game skeleton hierarchy. |
| `Animation NAME moves NODE, which is no joint of the game's model` | Remove animation tracks for `NODE` or rename it to match an existing joint in the base game model. |
| `An animation file goes in the archive of the model it moves` | Place the `.anim.glb` file inside `ObjectData/NAME.arc/`. |
| `An animation file is made from the game's model, which is not known here` | Install Nebula or pass `--game PATH` to `lumalink check`. |
| `Two animations are named NAME` | Give every animation clip in the file a unique name. |
| `Frame FRAME is past the end of clip CLIP` | Set `frame` to a value between `0` and the clip's final frame reported in the error. |

At runtime, attempting to play a clip that does not exist on the target model logs a `Content.MissingAnimation` entry in the mod log. For more information, see [Reading the mod log](reading-the-mod-log.md).

## Further reading

* [Adding models](adding-models.md)
* [Adding sounds and music](adding-sounds-and-music.md)
* [Services](../concepts/services.md)
