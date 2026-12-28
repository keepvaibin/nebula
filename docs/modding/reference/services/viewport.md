---
title: viewport service
shortTitle: viewport
intro: Split the screen into two to four views, each with its own camera and shape.
contentType: reference
---

## About the viewport service

The `viewport` service splits the screen. A mod can have up to four views, each in its own part of the screen and each with its own camera. While a view is open, the screen shows the views and black where there is none.

Each view is the whole game picture drawn again for its camera: the map, objects, players, particles, shadows, lights, water, sky, the mirror, the game's screen effects and the world points of [draw](draw.md). No object, planet or view group is left out because only one view can see it. The game's rules keep using the player's own camera, so enemies and switches act as they do on one screen.

The game's HUD is drawn once over the whole screen, unless you put it inside one view with `set_hud`. For a HUD of your own in each view, draw at the view's `area`.

Each view costs about as much as the whole picture, so two views take about twice the graphics time of one.

While views are open:

* Ray tracing is not drawn, so the views show the Enhanced or Original picture.
* Frame generation and in-between pictures are off.
* A temporal upscaler gets no history, so fine edges can shimmer.

HDR and the lens flare stay: each view's picture keeps its highlights, and each view measures and draws the flare for its own camera.

All of these come back when the last view is removed. While a [xr](xr.md) session runs, the eyes are the screen and no view can be opened. The views belong to one mod at a time, and they end when that mod stops. They stay open when a scene ends or the player is defeated. A camera that followed an actor of the old scene stays where it last was, so set the rig again when the player starts.

### Example

Press A to split the screen in two, with the game's camera on the left and a camera high over the player on the right. Pressing A again goes back to one screen.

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

## Shapes, masks and style

From 1.1, a view is more than a rectangle. All of it is applied when the views are put on the screen; each view's camera draws as before.

| What | Function | Use it for |
|---|---|---|
| A convex polygon of 3 to 8 corners | `set_clip_polygon` | Slanted splits, Voronoi splits for three and four players. |
| A rounded rectangle, ellipse or circle | `set_clip_rounded` | Pictures in picture, mirrors, scopes. |
| A mask from a texture | `set_clip_mask` | Stars, jagged splits, portals, vignettes. |
| Order, opacity and border | `set_style` | Overlapping views, fades, divider bars. |
| The projection's center | `set_lens_shift` | Keeping each player in the middle of an odd part of the screen. |

* A polygon's corners are in the whole screen's 0 to 1, as the rect is. Give each view the whole screen as its rect and cut it with its polygon: its camera then draws the whole picture, and two views on one camera make one picture again.
* A px is 1/1080 of the screen's height, so a bar looks alike on a phone, at 1080p and in 4K. Every edge is smoothed over one pixel of the screen.
* Two shapes that share an edge leave no line between them, and two feathered neighbors blend into each other. Borders on a shared edge make one bar. There is no border on the screen's own edge.
* A view over the whole screen that has had a 1.1 call draws with the screen's own field of view, so it is the picture without views, apart from what views turn off (above).
* A radius of half the rect's smaller side or more gives the ellipse in the rect, so a rect that is not square changes shape at that radius.
* A view of opacity 0 is not drawn and costs nothing.

### Example: a split that turns with two players

Two players share one screen while they stand together. When they part, the screen splits along a line that turns with where they stand, with a bar that widens, and each camera moves from the middle to its own player. Back together, it is one screen again, drawn once.

```lumascript
// Two players on one screen while they stand together; a split that turns with them, a bar between, when they part.
use svc.viewport
use svc.player
use svc.draw
use svc.draw.view

let NEAR = 250.0   // closer than this: one screen
let FAR = 550.0    // farther than this: split whole

var other: ref<LiveActor>? = none
var one: viewport.Region? = none
var two: viewport.Region? = none
var ticks = 0
var opened = false

// Where the cameras stand from what they look at, and the screen's right and up in the world from there.
let FROM = vec3(0.0, 900.0, -1600.0)

fn side_of(p: draw.Vec2, n: vec2, aspect: f32, side: f32) -> f32 {
    return side * ((p.x - 0.5) * aspect * n.x + (p.y - 0.5) * n.y)
}

// The part of the screen on one side of the line through its middle whose normal is n (in pixels).
fn half_screen(n: vec2, aspect: f32, side: f32) -> list<draw.Vec2> {
    var corners: list<draw.Vec2> = []
    corners.push(draw.Vec2 { x: 0.0, y: 0.0 })
    corners.push(draw.Vec2 { x: 1.0, y: 0.0 })
    corners.push(draw.Vec2 { x: 1.0, y: 1.0 })
    corners.push(draw.Vec2 { x: 0.0, y: 1.0 })
    var out: list<draw.Vec2> = []
    for i in 0..4 {
        let p = corners[i]
        let q = corners[(i + 1) % 4]
        let dp = side_of(p, n, aspect, side)
        let dq = side_of(q, n, aspect, side)
        if dp <= 0.0 {
            out.push(p)
        }
        if (dp < 0.0 and dq > 0.0) or (dp > 0.0 and dq < 0.0) {
            let t = dp / (dp - dq)
            out.push(draw.Vec2 { x: p.x + (q.x - p.x) * t, y: p.y + (q.y - p.y) * t })
        }
    }
    return out
}

// The middle of a polygon's area.
fn centroid(points: list<draw.Vec2>) -> vec2 {
    var area = 0.0
    var x = 0.0
    var y = 0.0
    for i in 0..points.len() {
        let p = points[i]
        let q = points[(i + 1) % points.len()]
        let cross = p.x * q.y - q.x * p.y
        area += cross
        x += (p.x + q.x) * cross
        y += (p.y + q.y) * cross
    }
    return vec2(x / (3.0 * area), y / (3.0 * area))
}

// One view: its camera on `focus`, its part of the screen, shifted so that the focus stands in that part's middle.
fn place(v: viewport.Region, focus: vec3, part: list<draw.Vec2>, apart: f32) {
    viewport.set_eye(v, view.Eye { eye: focus + FROM, at: focus, up: vec3(0.0, 1.0, 0.0), fov_y: 45.0 })
    viewport.set_clip_polygon(v, part, 0.0)
    viewport.set_style(v, viewport.Style { z_order: 0, opacity: 1.0, border_px: 4.0 * apart, border_color: #101010 })
    let middle = centroid(part)
    viewport.set_lens_shift(v, (middle.x - 0.5) * apart, (middle.y - 0.5) * apart)
}

fn unit(v: vec3) -> vec3 {
    return v * (1.0 / length(v))
}

fn split(p1: vec3, p2: vec3) {
    guard let a = one, let b = two else { return }
    let between = p2 - p1
    // 0 together, 1 apart, smooth between.
    var apart = (length(between) - NEAR) / (FAR - NEAR)
    apart = if apart < 0.0 { 0.0 } else if apart > 1.0 { 1.0 } else { apart }
    apart = apart * apart * (3.0 - 2.0 * apart)
    let middle = (p1 + p2) * 0.5
    if apart == 0.0 {
        // One screen from one camera; the other view is not drawn and costs nothing.
        viewport.set_eye(a, view.Eye { eye: middle + FROM, at: middle, up: vec3(0.0, 1.0, 0.0), fov_y: 45.0 })
        viewport.set_clip_polygon(a, [], 0.0)
        viewport.set_style(a, viewport.Style { z_order: 0, opacity: 1.0, border_px: 0.0, border_color: #101010 })
        viewport.set_lens_shift(a, 0.0, 0.0)
        viewport.set_style(b, viewport.Style { z_order: 0, opacity: 0.0, border_px: 0.0, border_color: #101010 })
        return
    }
    // Where each stands on the screen, seen from the cameras: the line between the parts crosses the line between them.
    let forward = unit(FROM * -1.0)
    let right = unit(cross(forward, vec3(0.0, 1.0, 0.0)))
    let up = cross(right, forward)
    let n = vec2(dot(between, right), -dot(between, up))
    let screen = draw.screen()
    let aspect = screen.w / screen.h
    // Each camera moves from the middle to its own player as they part.
    place(a, middle + (p1 - middle) * apart, half_screen(n, aspect, 1.0), apart)
    place(b, middle + (p2 - middle) * apart, half_screen(n, aspect, -1.0), apart)
}

on frame {
    guard holds("player"), holds("stage"), let p1 = MR::getPlayerPos() else { return }
    // The second player goes with its scene, and is made again in the next one once the game has settled.
    guard let handle = other, let second = handle.get() else {
        // Five seconds on the ground, so that the game is past the stage's opening scenes.
        ticks = if MR::isOnGroundPlayer() and not MR::isDemoActive() { ticks + 1 } else { 0 }
        if ticks == 300 {
            ticks = 0
            let beside = p1 + vec3(200.0, 0.0, 0.0)
            if let made = player.make(player.Init { input: player.Input.None, pad: 0, pos: beside, rot: vec3(0.0, 0.0, 0.0) }) {
                other = ref(made)
            }
            if not opened {
                opened = true
                one = viewport.add(viewport.Rect { x: 0.0, y: 0.0, w: 1.0, h: 1.0 })
                two = viewport.add(viewport.Rect { x: 0.0, y: 0.0, w: 1.0, h: 1.0 })
            }
        }
        return
    }
    ticks += 1
    // The second Mario walks away from the first, stands, walks back and stands. Give him the second controller instead
    // (player.Input.Pad, pad 1) for two people.
    let leg = (ticks / 80) % 4
    let walking = if leg == 0 { vec3(0.4, 0.0, 0.0) } else if leg == 2 { vec3(-0.4, 0.0, 0.0) } else { vec3(0.0, 0.0, 0.0) }
    player.set_input(second, player.InputState { buttons: 0, stick: vec2(0.0, 0.0), flags: player.STICK_WORLD, direction: walking })
    split(p1, second.mPosition)
}
```

### Example: a round picture in picture

A circle at the top right that looks at the player from the side, with a white rim.

```lumascript
use svc.viewport
use svc.draw.view

var opened = false
var full: viewport.Region? = none
var round: viewport.Region? = none

hook after MarioActor::movement() {
    guard let head = MR::getPlayerPos() else { return }
    if not opened {
        opened = true
        full = viewport.add(viewport.Rect { x: 0.0, y: 0.0, w: 1.0, h: 1.0 })
        // A square on a 16:9 screen, so the ellipse in it is a circle.
        round = viewport.add(viewport.Rect { x: 0.77, y: 0.04, w: 0.2, h: 0.3556 })
        if let v = round {
            viewport.set_clip_rounded(v, 1000.0, 0.0)
            viewport.set_style(v, viewport.Style { z_order: 1, opacity: 1.0, border_px: 6.0, border_color: #FFFFFF })
        }
    }
    if let v = round {
        viewport.set_eye(v, view.Eye { eye: head + vec3(900.0, 300.0, 0.0), at: head, up: vec3(0.0, 1.0, 0.0), fov_y: 40.0 })
    }
}
```

### Example: a star mask

The second view shows where a picture is white and opaque. Here the picture is a diamond made from pixels; a PNG your mod has at `layers/base/assets/star.dat` (the PNG's bytes) works the same: take them with `assets.bytes("<id>:star.dat", 0)`, cook them with `assets.cook("Luma/<id>/star.png", ...)`, and read the texture with `draw.texture("Luma/<id>/star.bti")`.

```lumascript
use svc.viewport
use svc.draw
use svc.draw.view

var opened = false
var full: viewport.Region? = none
var window: viewport.Region? = none

fn diamond() -> draw.Texture? {
    var px = b""
    for y in 0..64 {
        for x in 0..64 {
            let across = if x < 32 { 31 - x } else { x - 32 }
            let down = if y < 32 { 31 - y } else { y - 32 }
            let alpha = if across + down < 30 { 255 } else { 0 }
            px.push(255 as u8)
            px.push(255 as u8)
            px.push(255 as u8)
            px.push(alpha as u8)
        }
    }
    return draw.texture_from_pixels(64, 64, px, 0)
}

hook after MarioActor::movement() {
    guard let head = MR::getPlayerPos() else { return }
    if not opened {
        opened = true
        full = viewport.add(viewport.Rect { x: 0.0, y: 0.0, w: 1.0, h: 1.0 })
        window = viewport.add(viewport.Rect { x: 0.25, y: 0.1, w: 0.45, h: 0.8 })
        if let v = window {
            viewport.set_clip_mask(v, diamond())
        }
    }
    if let v = window {
        viewport.set_eye(v, view.Eye { eye: head + vec3(0.0, 2000.0, -200.0), at: head, up: vec3(0.0, 1.0, 0.0), fov_y: 40.0 })
    }
}
```

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `viewport` | 1.1 | None | `LUMA_SERVICE(slot, "viewport", "1.1")` | `use svc.viewport` |

The header is `native/include/luma_viewport.h`. In LumaScript, a service is called by the last part of its name, such as `viewport.` for `viewport`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_VIEWPORTS_MOST` | `4` | Views open at once. |
| `LUMA_VIEWPORT_SIDE_LEAST` | `0.1f` | A view's rect: each side at least this part of the screen. |
| `LUMA_VIEWPORT_POINTS_MOST` | `8` | A clip polygon's corners. |
| `LUMA_VIEWPORT_BORDER_MOST` | `64.0f` | A border's width, in px. |
| `LUMA_VIEWPORT_SHIFT_MOST` | `0.5f` | A lens shift each way, in parts of the view's rect. |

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

### `LumaViewportStyle`

1.1. How a view is put on the screen. A new view's: z_order 0, opacity 1, no border.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaViewportStyle)` as the mod was built. |
| `int32_t z_order` | The higher lies in front; equal: the view opened later. |
| `float opacity` | 0 to 1; a view of opacity 0 is not drawn and costs nothing. |
| `float border_px` | 0 (none) to `LUMA_VIEWPORT_BORDER_MOST`. |
| `LumaColor border_color` | 0xRRGGBBAA. |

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

### `set_clip_polygon`

```lumascript
viewport.set_clip_polygon(view: viewport.Region, points: list<draw.Vec2>, feather_px: f32)
```

```c
int32_t set_clip_polygon(const LumaMod* mod, LumaViewportRegion view, const LumaDrawVec2* points, uint32_t count, float feather_px);
```

Needs `viewport` 1.1 or later.

The view's shape from now on: the convex polygon of `count` (3 to `LUMA_VIEWPORT_POINTS_MOST`) corners in the whole screen's 0 to 1, either winding; repeated corners and corners in one line are fine, and a polygon of no area shows nothing. Its edges are smooth, soft over `feather_px` centered on each edge; an edge on the screen's own edge stays hard. `count` 0 (points may be null): the plain rect again. `LUMA_OK`; a count of 1, 2 or too many, a polygon not convex, a corner not finite or off the screen, a feather negative or not finite: `LUMA_E_ARGUMENT` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `set_clip_rounded`

```lumascript
viewport.set_clip_rounded(view: viewport.Region, radius_px: f32, feather_px: f32)
```

```c
int32_t set_clip_rounded(const LumaMod* mod, LumaViewportRegion view, float radius_px, float feather_px);
```

Needs `viewport` 1.1 or later.

The view's shape from now on: its rect with corners of `radius_px`, soft over `feather_px` inward from the edge. A radius of half the rect's smaller side or more gives the ellipse in the rect (a square rect's: a circle). Radius 0 and feather 0: the plain rect again. The last shape set, this or a polygon, is the view's. `LUMA_OK`; a value negative or not finite: `LUMA_E_ARGUMENT` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `set_clip_mask`

```lumascript
viewport.set_clip_mask(view: viewport.Region, texture: draw.Texture?)
```

```c
int32_t set_clip_mask(const LumaMod* mod, LumaViewportRegion view, LumaDrawTexture texture);
```

Needs `viewport` 1.1 or later.

The view's mask from now on: `texture` (0: none) of svc.draw, stretched over the view's rect; the view shows where the texture is bright and opaque (its alpha times its luminance), inside its shape. The border does not follow the mask. A texture freed while it is a mask: the view goes on without one. `LUMA_OK`; a texture that is none of the mod's: `LUMA_E_HANDLE` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `set_style`

```lumascript
viewport.set_style(view: viewport.Region, style: viewport.Style)
```

```c
int32_t set_style(const LumaMod* mod, LumaViewportRegion view, const LumaViewportStyle* style);
```

Needs `viewport` 1.1 or later.

The view's order, opacity and border from now on. The border lies inside the view's shape along its edge, over its picture and with its opacity; two views' borders on a shared edge make one bar; an edge on the screen's own edge has none. `LUMA_OK`; no style, a size below 20, an opacity outside 0 to 1 or a border outside 0 to `LUMA_VIEWPORT_BORDER_MOST`: `LUMA_E_ARGUMENT` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

### `set_lens_shift`

```lumascript
viewport.set_lens_shift(view: viewport.Region, shift_x: f32, shift_y: f32)
```

```c
int32_t set_lens_shift(const LumaMod* mod, LumaViewportRegion view, float shift_x, float shift_y);
```

Needs `viewport` 1.1 or later.

The center of the view's projection moved by (shift_x, shift_y) of its rect, +x right and +y down: what its camera looks at stands at (0.5 + shift_x, 0.5 + shift_y) of the rect, at the same size and shape. `LUMA_OK`; a value outside -`LUMA_VIEWPORT_SHIFT_MOST` to `LUMA_VIEWPORT_SHIFT_MOST` or not finite: `LUMA_E_ARGUMENT` (reported); an ended view or another mod's: `LUMA_E_HANDLE` (reported).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
