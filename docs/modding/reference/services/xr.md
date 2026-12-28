---
title: xr service
shortTitle: xr
intro: Show the game in stereo on a virtual reality headset, with tracked head and controllers, through OpenXR.
contentType: reference
---

## About the xr service

The `xr` service drives a virtual reality headset through the player's OpenXR runtime. A mod starts a session, and each eye sees the game from the game's camera, moved and turned by the player's head.

It works on Windows with each of Nebula's renderers, and on Linux with Vulkan. On macOS, iPad and Android, or with no OpenXR runtime installed, `available` and `start` answer that there is none. Nothing of OpenXR is loaded until a mod asks.

Each eye is the whole game picture drawn for that eye, as a [viewport](viewport.md) view is: the map, objects, players, particles, shadows, lights, water, sky and screen effects, with that eye's own off-center field of view. The game's HUD and screens are a panel in the room, seen by both eyes: see [The panel](#the-panel). The window shows the left eye on the left and the right eye on the right.

The same things are off as while views are open: ray tracing is not drawn, and frame generation and in-between pictures are off. Each eye has its own lens flare, and the headset's picture is SDR. A session and viewport views cannot be open at the same time.

The game's frame rate and VSync settings still pace the game. For a smooth picture in the headset, set the frame rate to the headset's or higher and turn VSync off. Each eye is drawn at the game's own resolution.

The controllers are read through `hand`. They do not play the game by themselves: a mod can turn them into the game's buttons with [input](input.md).

### The panel

Everything the game draws over its 3D picture is on the panel: the HUD, the pause, Settings and HOME menus, loading screens, movies and cutscene text. Where a scene has no 3D picture, the eyes are black around it. Frames go on to the headset while a stage loads.

The panel stands before the player and stays there while the head looks around it. When the head has turned further than the follow angle from it, or moved half a meter, it comes after the head. `recenter` puts it before the player again. With the anchor `LUMA_XR_HUD_HEAD` it stays in front of the head at all times. You can set all of these with `set_hud`, including the curve, where 0 is a flat panel and 1 is a part of a cylinder around the player.

### Vulkan

A runtime asks for Vulkan extensions before Nebula makes its graphics device. Nebula asks it then only when a mod that uses `xr` is on as the game starts, so turn such a mod on and restart. When the headset cannot be used, `start` returns `LUMA_E_ABSENT` and a notice says why: it is on another graphics card, the graphics card lacks something it needs, or Nebula must be restarted.

### Example

Press A on the game's controller to start. Pull the right trigger of the headset's controller to recenter; a short pulse answers.

```lumascript
use svc.xr

var held = false

hook after MarioActor::movement() {
    if MR::testSystemTriggerA() and not xr.running() and xr.available() {
        xr.start()
        xr.set_vignette(0.3)
    }
    guard let hand = xr.hand(xr.RIGHT) else { return }
    let pulled = hand.trigger > 0.8
    if pulled and not held {
        xr.recenter()
        xr.haptic(xr.RIGHT, 0.5, 0.1)
    }
    held = pulled
}
```

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `xr` | 1.0 | None | `LUMA_SERVICE(slot, "xr", "1.0")` | `use svc.xr` |

The header is `native/include/luma_xr.h`. In LumaScript, a service is called by the last part of its name, such as `xr.` for `xr`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_XR_LEFT` | `0` | The left hand or eye. |
| `LUMA_XR_RIGHT` | `1` | The right hand or eye. |
| `LUMA_XR_BUTTON_PRIMARY` | `1` | A or X. |
| `LUMA_XR_BUTTON_SECONDARY` | `2` | B or Y. |
| `LUMA_XR_BUTTON_STICK` | `4` | The thumbstick pressed. |
| `LUMA_XR_BUTTON_MENU` | `8` | The menu button. |
| `LUMA_XR_SCALE_LEAST` | `0.001f` | The least meters per game unit. |
| `LUMA_XR_SCALE_MOST` | `1.0f` | The most meters per game unit. |
| `LUMA_XR_SCALE_FIRST` | `0.01f` | The meters per game unit a session starts with. |
| `LUMA_XR_HUD_WORLD` | `0` | `set_hud`'s panel stands in the room and follows the head when it turns far. |
| `LUMA_XR_HUD_HEAD` | `1` | `set_hud`'s panel is fixed to the head. |
| `LUMA_XR_HUD_FOLLOW_LEAST` | `10.0f` | The least follow_angle, in degrees; 180 is never. |
| `LUMA_XR_HAPTIC_MOST` | `5.0f` | The longest haptic pulse, in seconds. |

## Structures

### `LumaXrPose`

Where a thing is and how it is turned, in the world.

| Name | Description |
|---|---|
| `float position[3]` |  |
| `float forward[3]` | A unit vector. |
| `float up[3]` | A unit vector. |

### `LumaXrHand`

A hand's controller.

| Name | Description |
|---|---|
| `float position[3]` |  |
| `float forward[3]` |  |
| `float up[3]` |  |
| `float stick_x` | -1 left to 1 right. |
| `float stick_y` | -1 back to 1 forward. |
| `float trigger` | 0 to 1. |
| `float grip` | 0 to 1. |
| `uint32_t buttons` | `LUMA_XR_BUTTON_`*. |

### `LumaXrEye`

An eye: its place, and how far its picture reaches to each side from straight ahead, in degrees.

| Name | Description |
|---|---|
| `float position[3]` |  |
| `float forward[3]` |  |
| `float up[3]` |  |
| `float fov_left` |  |
| `float fov_right` |  |
| `float fov_up` |  |
| `float fov_down` |  |

## `xr` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `available`

```lumascript
xr.available() -> bool
```

```c
int32_t available(const LumaMod* mod);
```

Call it on the game thread. `LUMA_OK` when a runtime can be started here; `LUMA_E_ABSENT`, not reported, when there is none.

### `start`

```lumascript
xr.start() -> bool
```

```c
int32_t start(const LumaMod* mod);
```

Starts the session (`LUMA_OK`; already this mod's: `LUMA_OK`). No runtime, or one that cannot use Nebula's graphics device: `LUMA_E_ABSENT`, not reported; another mod's session, or viewport views open: `LUMA_E_STATE`, not reported.

### `stop`

```lumascript
xr.stop()
```

```c
int32_t stop(const LumaMod* mod);
```

Ends this mod's session: the window shows the game's own picture again. `LUMA_OK`, also with none.

### `running`

```lumascript
xr.running() -> bool
```

```c
int32_t running(const LumaMod* mod);
```

`LUMA_OK` while this mod's session runs; `LUMA_E_ABSENT` when none does (stopped, or lost by the runtime).

### `recenter`

```lumascript
xr.recenter() -> bool
```

```c
int32_t recenter(const LumaMod* mod);
```

The head's place and heading now become the game camera's, and the panel comes before them. `LUMA_OK`; no session: `LUMA_E_STATE`, not reported.

### `set_world_scale`

```lumascript
xr.set_world_scale(meters_per_unit: f32) -> bool
```

```c
int32_t set_world_scale(const LumaMod* mod, float meters_per_unit);
```

Meters a game unit stands for, `LUMA_XR_SCALE_LEAST` to `LUMA_XR_SCALE_MOST`: larger makes the world bigger to the player. `LUMA_OK`; out of range: `LUMA_E_ARGUMENT` (reported); no session: `LUMA_E_STATE`.

### `set_vignette`

```lumascript
xr.set_vignette(strength: f32) -> bool
```

```c
int32_t set_vignette(const LumaMod* mod, float strength);
```

A comfort vignette: each eye's edges darkened by `strength`, 0 (none, as at start) to 1. `LUMA_OK`; out of range: `LUMA_E_ARGUMENT` (reported); no session: `LUMA_E_STATE`.

### `set_hud`

```lumascript
xr.set_hud(distance: f32, width: f32, curve: f32, anchor: u32, follow_angle: f32) -> bool
```

```c
int32_t set_hud(const LumaMod* mod, float distance, float width, float curve, uint32_t anchor, float follow_angle);
```

The panel that shows the game's 2D (HUD, menus, maps, loading screens, movies) in the headset: `distance` meters away (0.5 to 10) and `width` meters wide (0.2 to 10), bent by `curve` (0 flat, 1 a cylinder around the player), hung in the room (`LUMA_XR_HUD_WORLD`) or on the head (`LUMA_XR_HUD_HEAD`). In the room it follows smoothly once the head turns more than `follow_angle` degrees from it (`LUMA_XR_HUD_FOLLOW_LEAST` to 180, which is never) or moves half a meter. A session starts with 2, 1.6, 0.5, world, 40. `LUMA_OK`; out of range: `LUMA_E_ARGUMENT` (reported); no session: `LUMA_E_STATE`.

### `head`

```lumascript
xr.head() -> xr.Pose?
```

```c
int32_t head(const LumaMod* mod, LumaXrPose* out);
```

The head's pose. It returns `LUMA_OK` and sets `*out`; no session: `LUMA_E_ABSENT`, not reported, `*out` zeroed; a null out: `LUMA_E_ARGUMENT` (reported).

### `hand`

```lumascript
xr.hand(hand: u32) -> xr.Hand?
```

```c
int32_t hand(const LumaMod* mod, uint32_t hand, LumaXrHand* out);
```

A hand's controller (`LUMA_XR_LEFT`, RIGHT). It returns `LUMA_OK` and sets `*out`; no session or the hand not tracked: `LUMA_E_ABSENT`, not reported, `*out` zeroed; another hand number or a null out: `LUMA_E_ARGUMENT` (reported).

### `eye`

```lumascript
xr.eye(eye: u32) -> xr.Eye?
```

```c
int32_t eye(const LumaMod* mod, uint32_t eye, LumaXrEye* out);
```

An eye (`LUMA_XR_LEFT`, RIGHT). Errors as hand: `LUMA_OK`, `LUMA_E_ABSENT`, `LUMA_E_ARGUMENT`.

### `haptic`

```lumascript
xr.haptic(hand: u32, amplitude: f32, seconds: f32) -> bool
```

```c
int32_t haptic(const LumaMod* mod, uint32_t hand, float amplitude, float seconds);
```

A haptic pulse on a hand: `amplitude` 0 to 1 for `seconds` (above 0, at most `LUMA_XR_HAPTIC_MOST`). `LUMA_OK`; out of range: `LUMA_E_ARGUMENT` (reported); no session: `LUMA_E_STATE`.

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
