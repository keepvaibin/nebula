---
title: viewport service
shortTitle: viewport
intro: Split the screen into two to four views, each with its own camera.
contentType: reference
---

## About the viewport service

The `viewport` service splits the screen. A mod can have up to four views, each in its own part of the screen and each with its own camera. While a view is open, the screen shows the views and black where there is none.

Each view is the whole game picture drawn again for its camera: the map, objects, players, particles, shadows, lights, water, sky, the mirror, the game's screen effects and the world points of [draw](draw.md). No object, planet or view group is left out because only one view can see it. The game's rules keep using the player's own camera, so enemies and switches act as they do on one screen.

The game's HUD is drawn once over the whole screen. `set_hud` puts it inside one view instead. For a HUD of your own in each view, draw at the view's `area`.

Each view costs about as much as the whole picture, so two views take about twice the graphics time of one.

While views are open:

* Ray tracing is not drawn. The views show the Enhanced or Original picture.
* Frame generation and in-between pictures are off.
* A temporal upscaler gets no history, so fine edges can shimmer.

HDR and the lens flare stay: each view's picture keeps its highlights, and each view measures and draws the flare for its own camera.

All of these come back when the last view is removed. While a [xr](xr.md) session runs, the eyes are the screen and no view can be opened. The views belong to one mod at a time, and they end when that mod stops. They stay open when a scene ends or the player is defeated. A camera that followed an actor of the old scene stays where it last was, so set the rig again when the player starts.

### Example

Press A to split the screen in two: the game's camera on the left, a camera high over the player on the right. Press A again for one screen.

```lumascript
use svc.viewport
use svc.draw.view

var left: viewport.Region? = none
var right: viewport.Region? = none

fn split(player: LiveActor) {
    left = viewport.add(viewport.Rect { x: 0.0, y: 0.0, w: 0.5, h: 1.0 })
    right = viewport.add(viewport.Rect { x: 0.5, y: 0.0, w: 0.5, h: 1.0 })
    if let v = right {
        let zero = vec3(0.0, 0.0, 0.0)
        viewport.set_rig(v, view.Camera { rig: view.Rig.Follow, eye: zero, at: zero, up: zero, fov_y: 45.0, actor: player,
                                          offset: vec3(0.0, 2500.0, -800.0), joint: "", near_z: 0.0 })
    }
}

fn join() {
    if let v = left {
        viewport.remove(v)
    }
    if let v = right {
        viewport.remove(v)
    }
    left = none
    right = none
}

// A new scene: the actor the camera followed is gone.
hook after MarioActor::init2(pos, rot, anim) {
    join()
}

hook after MarioActor::movement() {
    guard let player = MarioAccess::getPlayerActor() else { return }
    if MR::testSystemTriggerA() {
        if left == none {
            split(player)
        } else {
            join()
        }
    }
}
```

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `viewport` | 1.0 | None | `LUMA_SERVICE(slot, "viewport", "1.0")` | `use svc.viewport` |

The header is `native/include/luma_viewport.h`. In LumaScript, a service is called by the last part of its name, such as `viewport.` for `viewport`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_VIEWPORTS_MOST` | `4` | Views open at once. |
| `LUMA_VIEWPORT_SIDE_LEAST` | `0.1f` | A view's rect: each side at least this part of the screen. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaViewportRegion` | `typedef LumaHandle LumaViewportRegion;` | A view (the script's viewport.Region). |

## Structures

### `LumaViewportRect`

A part of the screen, in parts of it: (0, 0) the top left, (1, 1) the bottom right.

| Name | Description |
|---|---|
| `float x, y` | Top left, 0 or more. |
| `float w, h` | At least `LUMA_VIEWPORT_SIDE_LEAST`; x + w and y + h at most 1. |

### `LumaViewportArea`

A view's part of the screen in draw's 2-D units (its screen(): 456 high), as draw.Rect's.

| Name | Description |
|---|---|
| `float x, y` | Top left. |
| `float w, h` |  |

## `viewport` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `add`

```lumascript
viewport.add(rect: viewport.Rect) -> viewport.Region?
```

```c
int32_t add(const LumaMod* mod, const LumaViewportRect* rect, LumaViewportRegion* out);
```

Call it on the game thread. A new view in `rect`, from the game's camera. It returns `LUMA_OK` and sets `*out`. A rect not finite, outside the screen or too small, a null out: `LUMA_E_ARGUMENT` (reported); `LUMA_VIEWPORTS_MOST` open: `LUMA_E_LIMIT` (reported); another mod's views open: `LUMA_E_STATE`, not reported.

### `set_rect`

```lumascript
viewport.set_rect(view: viewport.Region, rect: viewport.Rect)
```

```c
int32_t set_rect(const LumaMod* mod, LumaViewportRegion view, const LumaViewportRect* rect);
```

The view's part of the screen from now on. `LUMA_OK`; a rect not finite, outside the screen or too small: `LUMA_E_ARGUMENT` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `set_eye`

```lumascript
viewport.set_eye(view: viewport.Region, eye: view.Eye)
```

```c
int32_t set_eye(const LumaMod* mod, LumaViewportRegion view, const LumaDrawViewEye* eye);
```

The view's camera from now on: at `eye`. `fov_y` is the view's own vertical field of view; the width follows the rect's shape. `LUMA_OK`; no eye, a value not finite, `at` at the eye, `up` along the look or zero, fov out of draw.view's range: `LUMA_E_ARGUMENT` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `set_rig`

```lumascript
viewport.set_rig(view: viewport.Region, camera: view.Camera)
```

```c
int32_t set_rig(const LumaMod* mod, LumaViewportRegion view, const LumaDrawViewCamera* camera);
```

The view's camera on `camera` (draw.view's rig), worked out each frame. A rig's actor that dies or leaves the game: the view keeps the camera it last had. `LUMA_OK`; no camera, or one draw.view's rig refuses (a dead or missing actor, a missing joint, a value out of range): `LUMA_E_ARGUMENT` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `game_camera`

```lumascript
viewport.game_camera(view: viewport.Region)
```

```c
int32_t game_camera(const LumaMod* mod, LumaViewportRegion view);
```

The view follows the game's camera again, as a new view does. `LUMA_OK`; an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `set_hud`

```lumascript
viewport.set_hud(view: viewport.Region, on: i32)
```

```c
int32_t set_hud(const LumaMod* mod, LumaViewportRegion view, int32_t on);
```

The game's HUD inside this view (`on` 1; the last view asked has it), or over the whole screen (`on` 0 on the view that had it: as before any call). `LUMA_OK`; an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `area`

```lumascript
viewport.area(view: viewport.Region) -> viewport.Area
```

```c
int32_t area(const LumaMod* mod, LumaViewportRegion view, LumaViewportArea* out);
```

The view's part of the screen in draw's 2-D units, for the mod's own HUD of this view. It returns `LUMA_OK` and sets `*out`; a null out: `LUMA_E_ARGUMENT` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `current`

```lumascript
viewport.current() -> viewport.Region?
```

```c
int32_t current(const LumaMod* mod, LumaViewportRegion* out);
```

In a draw point's function at a world point: the view being drawn. It returns `LUMA_OK` and sets `*out`; none (or another mod's): `LUMA_E_ABSENT`, not reported, `*out` 0; a null out: `LUMA_E_ARGUMENT` (reported).

### `remove`

```lumascript
viewport.remove(view: viewport.Region)
```

```c
int32_t remove(const LumaMod* mod, LumaViewportRegion view);
```

The view's end: with the last one the screen is the game's own again. `LUMA_OK`; an ended view or another mod's: `LUMA_E_HANDLE` (reported).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
