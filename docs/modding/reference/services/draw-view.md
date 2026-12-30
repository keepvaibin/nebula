---
title: draw.view service
shortTitle: draw-view
intro: Render the scene from another camera into a texture.
contentType: reference
---

## About the draw.view service

The `draw.view` service renders the scene from another camera into a texture of your mod. Use it for mirrors, picture-in-picture, replay cameras and minimaps.

A view shows the scene's models (map, objects, the player, enemies and the sky) with this frame's poses and the game's lights, cleared first to the view's color. It leaves out particles, the game's shadows, lines and shapes drawn by mods, the HUD, and anything the game culled for its own camera this frame. Views are drawn once a frame before the scene, so a view's texture used in the world or on the HUD shows this frame. A view with no camera draws nothing, and its texture keeps the last picture (black at first).

The main camera calls (`main_eye`, and `main_rig` from 1.1) set the picture's own camera. The game's camera still works out its own pose each frame, then your camera replaces it before anything reads it, so the stick directions, culling, the pointer and sound all follow your camera. Nothing blends across a cut, neither the picture between two frames nor the player's animation. Taking over the view, another mod taking it, a new scene and giving the view back are cuts; a turn or a move of the camera never is, however fast. Call `main_cut` (1.2) for a jump of your own, such as a cutscene's next shot.

A mod has up to four views at once (1.4), each up to 4096 by 4096 pixels (1.5). A view's pixels count in your mod's 64 MiB of textures, so one view of 4096 by 4096 fills it, as four of 2048 by 2048 do. A view that does not fit in the graphics memory is refused with `LUMA_E_LIMIT`. Each view draws the scene once more, so use the smallest size and count that look right.

A staged view (`stage`, 1.3) shows one model alone, not the scene: a model preview. The model is drawn in the middle of the picture in white light, with the camera fitted to its size.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `draw.view` | 1.5 | None | `LUMA_SERVICE(slot, "draw.view", "1.5")` | `use svc.draw.view` |

The header is `native/include/luma_draw_view.h`. In LumaScript, a service is called by the last part of its name, such as `view.` for `draw.view`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Example

A wide view from above the player, shown in the top right corner.

```lumascript
// A wide picture from above the player, in the top right corner.
use svc.draw
use svc.draw.view

var sky: view.Region? = none

on frame {
    guard holds("player"), let who = MR::getPlayerDemoActor() else {
        return
    }
    if sky == none {
        sky = view.create(1024, 512, #000000)
        if let v = sky {
            view.follow(v, who, draw.Vec3 { x: 0.0, y: 1500.0, z: -800.0 }, 45.0)
        }
    }
}

on draw draw.Point.HudAfter {
    if let v = sky {
        let s = draw.screen()
        draw.image(view.texture(v), draw.Rect { x: s.w - 248.0, y: 8.0, w: 240.0, h: 120.0 }, none, #FFFFFF)
    }
}
```

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_DRAW_VIEWS_MOST` | `4` | Views one mod has at once, and all mods together. |
| `LUMA_DRAW_VIEWS_ALL_MOST` | `8` | Views all mods have at once, together. |
| `LUMA_DRAW_VIEW_SIDE_MOST` | `4096` | 1024 before 1.4, 2048 before 1.5. |
| `LUMA_DRAW_VIEW_AHEAD_MOST` | `1000.0f` | The farthest main_rig moves the eye along its look (`LumaDrawViewLook`.ahead), game units. |
| `LUMA_DRAW_VIEW_FOV_LEAST` | `1.0f` | A camera's vertical field of view: above 1 degree, under 179. |
| `LUMA_DRAW_VIEW_FOV_MOST` | `179.0f` | A camera's vertical field of view: under this, in degrees. |
| `LUMA_DRAW_VIEW_ZOOM_LEAST` | `0.1f` | A staged view's zoom (`LumaDrawViewStage`.zoom), the least: 1 fits the model, more is nearer. |
| `LUMA_DRAW_VIEW_ZOOM_MOST` | `10.0f` | A staged view's zoom, the most. |
| `LUMA_DRAW_VIEW_MODEL_NAME_MOST` | `248` | A staged model's name, with its NUL: draw.mesh's names fit. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaDrawViewRegion` | `typedef LumaHandle LumaDrawViewRegion;` | A view (the script's view.Region): owned by the mod until release or its end. |

## Enumerations

### `LumaDrawViewRig`

What a rig's eye follows.

| Name | Description |
|---|---|
| `LUMA_DRAW_VIEW_RIG_FIXED = 0` | Eye, at, up as given. |
| `LUMA_DRAW_VIEW_RIG_FOLLOW = 1` | The eye at `offset` from `actor` in its own axes (x side, y its gravity's up, z front), looking at its place, its up as up. |
| `LUMA_DRAW_VIEW_RIG_JOINT = 2` | The eye at `actor`'s joint `joint`, looking along the actor's front, its up as up (first person); `near` the near plane. |
| `LUMA_DRAW_VIEW_RIG_WORLD = 3` | The eye at `offset` from `actor` in world axes, looking at its place, its up as up (side cameras). |

## Structures

### `LumaDrawViewEye`

Where a camera is and how it looks (a script's view.Eye): world units and axes.

| Name | Description |
|---|---|
| `float eye[3]` | Where the camera is. |
| `float at[3]` | The point looked at; not at the eye. |
| `float up[3]` | Not along the look, not zero. |
| `float fov_y` | Degrees high, above `LUMA_DRAW_VIEW_FOV_LEAST`, under `LUMA_DRAW_VIEW_FOV_MOST`. |

### `LumaDrawViewCamera`

A camera rig (a script's view.Camera): the same rig drives a view (rig) or, through eye_of, the main camera (LumaKit camera).

| Name | Description |
|---|---|
| `LumaDrawViewRig rig` |  |
| `float eye[3]` | FIXED. |
| `float at[3]` | FIXED. |
| `float up[3]` | FIXED. |
| `float fov_y` | Every rig, as `LumaDrawViewEye`'s. |
| `LumaActor actor` | FOLLOW, JOINT, WORLD: a live actor. |
| `float offset[3]` | FOLLOW, WORLD: not of length 0. |
| `char joint[32]` | JOINT: a joint of the actor's model, NUL-terminated. |
| `float near_z` | JOINT: the near plane in game units, above 0; 0 elsewhere: the game's. |

### `LumaDrawViewLook`

1.1. The way the main camera looks on a rig (main_rig): the mod turns the view, the rig places the eye.

| Name | Description |
|---|---|
| `float look[3]` | The way the eye looks, world axes, not zero (any length). |
| `float up[3]` | The picture's up, world axes, not zero, not along look. |
| `float ahead` | The eye moved this far along look from the rig's eye, 0 to `LUMA_DRAW_VIEW_AHEAD_MOST`. |

### `LumaDrawViewStage`

1.3. What a staged view shows (stage).

Its size in version 1.3 is 276 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaDrawViewStage)` as the mod was built. |
| `char model[LUMA_DRAW_VIEW_MODEL_NAME_MOST]` | As draw.mesh names one: the mod's "Luma/&lt;id&gt;/&lt;path&gt;" or the game's object model name ("Kuribo"); NUL-terminated. |
| `float turn[3]` | Degrees about X, Y and Z, composed as the game composes a joint's (MR::makeMtxRotate), about the model's middle; all 0 shows its front. |
| `float zoom` | 1: the model's bound fills the picture's height; `LUMA_DRAW_VIEW_ZOOM_LEAST` to _MOST. |
| `float fov_y` | Degrees high, as `LumaDrawViewEye`'s; 0: 30. |
| `LumaColor colour` | Times the model's own colors (0xFFFFFFFF: as it is), as draw.mesh's. |

## `draw.view` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `create`

```lumascript
view.create(w: u32, h: u32, clear: color) -> view.Region
```

```c
int32_t create(const LumaMod* mod, uint32_t w, uint32_t h, LumaColor clear, LumaDrawViewRegion* out);
```

Call it on the game thread. A view of w x h pixels (1 to `LUMA_DRAW_VIEW_SIDE_MOST`) with no camera yet, cleared to `clear` (0xRRGGBBAA). Its texture is one of the mod's draw textures (counted in `LUMA_DRAW_TEXTURES_MOST` and w x h x 4 in its bytes). It returns `LUMA_OK` and sets `*out`. A size out of range, a null out: `LUMA_E_ARGUMENT` (reported); `LUMA_DRAW_VIEWS_MOST` of the mod's or ALL_MOST of all, or no texture room: `LUMA_E_LIMIT` (reported). 1.4: a view wider or higher than 1024, or a mod's third or fourth, where the graphics card has not the memory left (28 bytes a pixel): `LUMA_E_LIMIT` (reported); nothing is made. Off the game thread: `LUMA_E_THREAD`; while the game takes the mod out: `LUMA_E_CANCELLED`.

### `camera`

```lumascript
view.camera(view: view.Region, eye: draw.Vec3, at: draw.Vec3, up: draw.Vec3, fov_y: f32)
```

```c
int32_t camera(const LumaMod* mod, LumaDrawViewRegion view, const LumaDrawVec3* eye, const LumaDrawVec3* at, const LumaDrawVec3* up, float fov_y);
```

Call it on the game thread. The view's camera from now on: at `eye`, looking at `at`, `up` its up (world units and axes), `fov_y` degrees high, the picture's shape the view's w / h; it stops following. `LUMA_OK`. Not finite, `at` at the eye, `up` along the look or zero, fov out of range: `LUMA_E_ARGUMENT` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `follow`

```lumascript
view.follow(view: view.Region, actor: LiveActor, offset: draw.Vec3, fov_y: f32)
```

```c
int32_t follow(const LumaMod* mod, LumaDrawViewRegion view, LumaActor actor, const LumaDrawVec3* offset, float fov_y);
```

Call it on the game thread. The view's camera follows `actor` each frame: the eye at `offset` from its place in the actor's own axes (its gravity's up as y), looking at the actor's place, the actor's up as up, `fov_y` degrees. Until camera, another follow, or the actor's death (the camera stays where it was last). A null, dead or non-actor `actor`, an offset not finite or of length 0, fov out of range: `LUMA_E_ARGUMENT` (reported). Handle as camera.

### `texture`

```lumascript
view.texture(view: view.Region) -> draw.Texture
```

```c
int32_t texture(const LumaMod* mod, LumaDrawViewRegion view, LumaDrawTexture* out);
```

Call it on the game thread. The view's texture (a draw texture: draw.image, draw.billboard; not texture_update), the same handle each call; texture_free on it: `LUMA_E_ARGUMENT`. It returns `LUMA_OK` and sets `*out`. Handle as camera; a null out: `LUMA_E_ARGUMENT`.

### `set_on`

```lumascript
view.set_on(view: view.Region, on: i32)
```

```c
int32_t set_on(const LumaMod* mod, LumaDrawViewRegion view, int32_t on);
```

Call it on the game thread. The view drawn each frame (`on` 1, as made) or not (0: no cost; its texture keeps its last picture). `LUMA_OK`; handle as camera.

### `release`

```lumascript
view.release(view: view.Region)
```

```c
int32_t release(const LumaMod* mod, LumaDrawViewRegion view);
```

Call it on the game thread. The view ended and its texture freed (a draw of it after: the checker and `LUMA_E_HANDLE`). `LUMA_OK`; an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `rig`

```lumascript
view.rig(view: view.Region, camera: view.Camera)
```

```c
int32_t rig(const LumaMod* mod, LumaDrawViewRegion view, const LumaDrawViewCamera* camera);
```

Call it on the game thread. The view's camera follows `camera` each frame from now on (a FIXED rig is `camera` once), until camera, follow, another rig, or the rig's actor's death (the camera stays where it was last). `LUMA_OK`. A null camera, an unknown rig, a rig's field out of its range (named): `LUMA_E_ARGUMENT` (reported); a joint the actor's model lacks: `LUMA_E_ARGUMENT` naming "joint". Handle as camera.

### `eye_of`

```lumascript
view.eye_of(camera: view.Camera) -> view.Eye?
```

```c
int32_t eye_of(const LumaMod* mod, const LumaDrawViewCamera* camera, LumaDrawViewEye* out);
```

Call it on the game thread. Where `camera`'s eye is this frame (the main camera's for LumaKit camera): It returns `LUMA_OK` and sets `*out`. Arguments as rig, a null out: `LUMA_E_ARGUMENT` (reported). The rig's actor dead: `LUMA_E_STATE`, not reported (the caller keeps its last eye). Never needs a view.

### `main_eye`

```lumascript
view.main_eye(eye: view.Eye?)
```

```c
int32_t main_eye(const LumaMod* mod, const LumaDrawViewEye* eye);
```

Call it on the game thread. The main camera at `eye` (null: the game's own again) from now on: each frame, right after the game's camera moves and again before the scene's models take their poses, the scene's view, field of view and watch point (MR::getCameraWatchPos: `at`) are set from it (the header's first comment), so everything that reads the camera reads it: the player's stick directions, clipping, the pointer, sound, the picture. It holds while the scene's update is held (a pause, a cutscene's hold); the game's camera keeps working out its own pose underneath and has it back at once on null. The newest mod to call main_eye or main_rig holds it; one mod's null gives back only its own. `LUMA_OK`. An eye not finite, `at` at the eye, `up` along the look or zero, fov out of range: `LUMA_E_ARGUMENT` (reported). Ends with the mod.

### `main_rig`

```lumascript
view.main_rig(camera: view.Camera?, look: view.Look?)
```

```c
int32_t main_rig(const LumaMod* mod, const LumaDrawViewCamera* camera, const LumaDrawViewLook* look);
```

Needs `draw.view` 1.1 or later.

Call it on the game thread. The main camera on `camera` (null: the game's own again) from now on, as main_eye, its eye worked out by LumaCore at both of main_eye's times: right after the game's camera moves (the rig on the poses the frame starts with) and before the picture (on this frame's poses, so an eye on a joint never lags it). `look` (null: the rig's own look and up) turns the view to its `look` and `up` (a first-person mod's turn from input's look) and moves the eye `ahead` along the look. The field of view is camera's fov_y; a JOINT rig's near_z is the main camera's near plane (the game's again on null). Calling it each frame with a new look is the way to turn the view. When the rig's actor dies or leaves the game (its scene ends) the game's own camera shows again, as on null. `LUMA_OK`. A rig's field out of range, a dead actor, a joint the actor's model lacks: `LUMA_E_ARGUMENT` naming it (reported); a look or up not finite or zero, an up along the look, an ahead out of range: `LUMA_E_ARGUMENT` naming it (reported). Ends with the mod.

### `main_cut`

```lumascript
view.main_cut() -> bool
```

```c
int32_t main_cut(const LumaMod* mod);
```

Needs `draw.view` 1.2 or later.

Call it on the game thread. The main camera's next view is a cut (the header's first comment): nothing blends into it. `LUMA_OK`. The mod does not hold the main camera: `LUMA_E_STATE`, not reported (the view it would cut is the game's own or another mod's).

### `stage`

```lumascript
view.stage(view: view.Region, stage: view.Stage) -> bool
```

```c
int32_t stage(const LumaMod* mod, LumaDrawViewRegion view, const LumaDrawViewStage* stage);
```

Needs `draw.view` 1.3 or later.

Call it on the game thread. The view shows `stage`'s model alone from now on (the header's first comment), until another stage, camera, follow or rig (each shows the scene again), or a null stage (the view keeps the camera it had before, or draws nothing without one). Calling it each frame with a new turn turns the model. `LUMA_OK`. A size below 1.3's, a model "" or not ended in its room, a turn not finite, a zoom or a fov out of range: `LUMA_E_ARGUMENT` naming it (reported); a model neither the mod nor the game has: `LUMA_E_NOT_FOUND` (`Content.MissingModel`, once a scene); no scene (while one ends): `LUMA_E_STATE` (reported). Handle as camera.

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
