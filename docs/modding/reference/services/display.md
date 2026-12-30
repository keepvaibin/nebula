---
title: display service
shortTitle: display
intro: Open your own windows and use a second screen, with the game's 3D scene, 2D drawing, screens, touch, mouse and pen.
contentType: reference
---

## About the display service

The `display` service gives a mod more places to draw than the main screen. It can open:

* A **window** on Windows, macOS and Linux. It works with a single monitor, and the player can move it like any other window.
* A **second screen**, filled completely. This can be another monitor, a TV, the second panel of a dual-screen handheld, or a screen connected to a phone or tablet.

Up to three can be open at once, for all mods together. The first Nebula with this service is 2.1.0, so set `"nebula": ">=2.1.0"` in `luma.json`. To support older versions as well, use `use optional svc.display` and test it before each call.

For a guide that builds a map step by step, see [Adding a second screen or window](../../how-tos/adding-a-second-screen.md).

### What a display shows

A display is drawn in its own size and shape. These are its parts, from back to front, and you can use any of them alone or together:

1. The background color (`set_clear`).
1. The game's 3D scene, from your own camera or the game's (`set_eye`, `set_rig`, `set_camera`, `game_camera`).
1. A texture, such as one from [draw.view](draw-view.md) (`set_texture`).
1. What you draw under everything else (`draw_at` with `display.Layer.Under`).
1. The game's HUD (`set_game_hud`).
1. Your [ui](ui.md) screens (`attach_ui`).
1. What you draw on top (`draw_at` with `display.Layer.Over`).

The full 3D scene is drawn again for that camera, with shadows, particles, mirrors, screen effects, lens flare and anything your mod draws in the world. Objects that only the second camera can see are drawn too. It uses the game's normal lighting. Ray tracing, DLSS, FSR and frame generation stay on the main screen. A mod's [draw.post](draw.md) program over the world is included, and one over the whole frame stays on the main screen.

The 2D units are the same as on the main screen: every display is 456 units high, and its width depends on its shape. `state` and the function you give to `draw_at` have the size in `units_w` and `units_h`.

### Speed

A display with a 3D scene costs about as much as drawing the game a second time at that size. There are three ways to make it cheaper:

* `resolution_scale` draws the 3D scene with fewer pixels. 2D stays sharp.
* `display.Update.HalfRate` draws every second step of the game.
* `display.Update.OnDemand` draws only after `invalidate` or `present_now`. This is a good choice for a map or an inventory, because it costs nothing while the picture stays the same.

A display never waits for its own screen, so the main screen keeps its frame rate even when the second one runs at a different refresh rate. Nothing is loaded or drawn until a mod opens a display.

### Input

Touches, the mouse and pens on a display only go to the mod that opened it. They don't move the player, the camera or the Star Pointer. The keyboard and controllers keep working for the game while your window is in front.

### When a display ends

A display closes when you call `close`, when the player closes the window (`Closed`), and when your mod stops. When a screen is unplugged or put to sleep, its display stays open and gets `SurfaceLost`, then `SurfaceRestored` once it is back. Displays stay open when a scene ends, but a camera that followed an actor of the old scene has to be set again.

No display can be opened while an [xr](xr.md) session runs.

### Example: a map

This opens a map with a camera high above the player. It goes on the second screen if there is one, or in a window.

```lumascript
use svc.display
use svc.draw
use svc.draw.view

var map: display.Display? = none

fn open_map() {
    guard let font = draw.font("MessageFont26") else { return }
    map = display.open(display.Desc {
        kind: if display.count() > 1 { display.Kind.Secondary } else { display.Kind.Window },
        screen: 0,
        w: 640, h: 640,
        flags: display.RESIZABLE,
        update: display.Update.EveryFrame,
        resolution_scale: 1.0,
        clear: #101828,
        title: "Map",
    }, fn(e: display.Event) {
        match e {
            display.Event.Closed(d) => { map = none }
            else => return
        }
    })
    guard let d = map else { return }
    display.draw_at(d, display.Layer.Over, fn(s: display.State) {
        draw.rect(draw.Rect { x: 0.0, y: s.units_h - 44.0, w: s.units_w, h: 44.0 }, #000000A0)
        draw.text(font, "Map", 16.0, s.units_h - 36.0, 26.0, #FFFFFF, draw.Align.Left, 0.0)
    })
}

on start {
    open_map()
}

// The player is there: the camera follows them.
hook after MarioActor::init2(pos, rot, anim) {
    if let d = map {
        let zero = vec3(0.0, 0.0, 0.0)
        display.set_rig(d, view.Camera { rig: view.Rig.Follow, eye: zero, at: zero, up: zero, fov_y: 45.0, actor: self,
                                         offset: vec3(0.0, 4000.0, -10.0), joint: "", near_z: 0.0 })
    }
}
```

### Example: drawing with fingers

This turns the second screen into a drawing board for fingers, a pen or the mouse. It uses `OnDemand`, so it is only drawn again when something changes.

```lumascript
use svc.display
use svc.draw

struct Dot { x: f32, y: f32, size: f32 }

var board: display.Display? = none
var dots: list<Dot> = []

fn add(x: f32, y: f32, size: f32) {
    if dots.len() >= 500 {
        dots.remove(0)
    }
    dots.push(Dot { x: x, y: y, size: size })
    if let d = board {
        display.invalidate(d)
    }
}

on start {
    if display.count() < 2 {
        return
    }
    board = display.open(display.Desc {
        kind: display.Kind.Secondary,
        screen: 0, w: 0, h: 0, flags: 0,
        update: display.Update.OnDemand,
        resolution_scale: 1.0,
        clear: #FFFFFF,
    }, fn(e: display.Event) {
        match e {
            display.Event.TouchDown(d, t) => add(t.x, t.y, 12.0)
            display.Event.TouchMove(d, t) => add(t.x, t.y, 12.0)
            display.Event.PenMove(d, p) => add(p.x, p.y, 2.0 + 14.0 * p.pressure)
            display.Event.MouseDown(d, button, m) => add(m.x, m.y, 12.0)
            else => return
        }
    })
    guard let d = board else { return }
    display.draw_at(d, display.Layer.Over, fn(s: display.State) {
        for p in dots {
            draw.rect(draw.Rect { x: p.x * s.units_w - p.size / 2.0, y: p.y * s.units_h - p.size / 2.0, w: p.size, h: p.size }, #2060FF)
        }
    })
}
```

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `display` | 1.0 | None | `LUMA_SERVICE(slot, "display", "1.0")` | `use svc.display` |

The header is `native/include/luma_display.h`. In LumaScript, a service is called by the last part of its name, such as `display.` for `display`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_DISPLAYS_MOST` | `3` | Displays open at once, all mods together. |
| `LUMA_DISPLAY_TOUCHES_MOST` | `10` | Fingers one display tells apart. |
| `LUMA_DISPLAY_TITLE_MOST` | `128` | A window's title and a screen's name, UTF-8, with the NUL. |
| `LUMA_DISPLAY_SIDE_LEAST` | `64` | A window's least width and height, pixels. |
| `LUMA_DISPLAY_SIDE_MOST` | `8192` | A window's most, where the graphics card goes that far. |
| `LUMA_DISPLAY_SCALE_LEAST` | `0.25f` | `resolution_scale`. |
| `LUMA_DISPLAY_SCALE_MOST` | `2.0f` | `resolution_scale`'s most. |
| `LUMA_DISPLAY_SHIFT_MOST` | `2.0f` | `set_lens_shift`, either way. |
| `LUMA_DISPLAY_RESIZABLE` | `1` | The player can change its size. |
| `LUMA_DISPLAY_BORDERLESS` | `2` | No title bar and no edges. |
| `LUMA_DISPLAY_ON_TOP` | `4` | Stays over other windows. |
| `LUMA_DISPLAY_BUTTON_PRIMARY` | `1` | The left one, as most people have it set. |
| `LUMA_DISPLAY_BUTTON_SECONDARY` | `2` | The right one; a pen's first side button. |
| `LUMA_DISPLAY_BUTTON_MIDDLE` | `4` | The middle one or the wheel; a pen's second side button. |
| `LUMA_DISPLAY_BUTTON_BACK` | `8` | Back. |
| `LUMA_DISPLAY_BUTTON_FORWARD` | `16` | Forward. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaDisplay` | `typedef LumaHandle LumaDisplay;` | An open display: the mod's until close, the window's close button or the mod's end. |
| `LumaDisplayDrawFn` | `typedef void (*LumaDisplayDrawFn)(void* user, const LumaDisplayState* display);` | A function that draws on a display (draw_at): `display` is the display now (its units_w and units_h the picture's size in the 2-D units), good for the call. |

## Enumerations

### `LumaDisplayKind`

What open opens.

| Name | Description |
|---|---|
| `LUMA_DISPLAY_SECONDARY = 0` | A second screen, filled. |
| `LUMA_DISPLAY_WINDOW = 1` | A window the player can move. |

### `LumaDisplayUpdate`

When a display draws (set_update).

| Name | Description |
|---|---|
| `LUMA_DISPLAY_EVERY_FRAME = 0` | Each step of the game. |
| `LUMA_DISPLAY_HALF_RATE = 1` | Every second one. |
| `LUMA_DISPLAY_ON_DEMAND = 2` | After invalidate or present_now, and when its size or surface is new. |

### `LumaDisplayHud`

Where the game's HUD shows (set_game_hud).

| Name | Description |
|---|---|
| `LUMA_DISPLAY_HUD_MAIN = 0` | Only on the main screen (the default). |
| `LUMA_DISPLAY_HUD_BOTH = 1` | On both. |
| `LUMA_DISPLAY_HUD_HERE = 2` | On this display alone. |

### `LumaDisplayLayer`

`draw_at`'s place in the picture.

| Name | Description |
|---|---|
| `LUMA_DISPLAY_UNDER = 0` | Over the scene and the texture, under the HUD and the screens. |
| `LUMA_DISPLAY_OVER = 1` | Over everything. |

### `LumaDisplayFit`

How set_texture fits its picture.

| Name | Description |
|---|---|
| `LUMA_DISPLAY_FIT_WHOLE = 0` | All of it, with the display's color around it. |
| `LUMA_DISPLAY_FIT_FILL = 1` | Fills the display, cropping what does not fit. |
| `LUMA_DISPLAY_FIT_STRETCH = 2` | Fills the display, stretched to its shape. |

### `LumaDisplayOrientation`

A screen's orientation, as the system turns it.

| Name | Description |
|---|---|
| `LUMA_DISPLAY_LANDSCAPE = 0` | The usual way round. |
| `LUMA_DISPLAY_PORTRAIT = 1` | Turned a quarter clockwise. |
| `LUMA_DISPLAY_LANDSCAPE_FLIPPED = 2` | Upside down. |
| `LUMA_DISPLAY_PORTRAIT_FLIPPED = 3` | Turned a quarter the other way. |

### `LumaDisplayEvent`

Events (`LumaEvent`.kind). The first two go to watch's fn; the others to the fn given to open, and `handle` is the display.

| Name | Description |
|---|---|
| `LUMA_DISPLAY_EVENT_CONNECTED = 1` | A screen came; value: its id; data, a `LumaDisplayInfo` (valid during the call). |
| `LUMA_DISPLAY_EVENT_DISCONNECTED = 2` | A screen went; value: its id; data: none. A display on it gets SURFACE_LOST too. |
| `LUMA_DISPLAY_EVENT_RESIZED = 3` | Value: width &lt;&lt; 32 \| height, pixels; also for a new scale or a turned screen. |
| `LUMA_DISPLAY_EVENT_CLOSED = 4` | The player closed the window: the handle has ended. |
| `LUMA_DISPLAY_EVENT_FOCUS_CHANGED = 5` | Value: 1 the display has the focus, 0 not. |
| `LUMA_DISPLAY_EVENT_SURFACE_LOST = 6` | It shows nothing now (lid closed, sleep, unplugged); it stays open. |
| `LUMA_DISPLAY_EVENT_SURFACE_RESTORED = 7` | It shows, for the first time or again. |
| `LUMA_DISPLAY_EVENT_TOUCH_DOWN = 16` | Data, a `LumaDisplayTouch` (valid during the call). |
| `LUMA_DISPLAY_EVENT_TOUCH_MOVE = 17` | Data, a `LumaDisplayTouch` (valid during the call). |
| `LUMA_DISPLAY_EVENT_TOUCH_UP = 18` | Data, a `LumaDisplayTouch` (valid during the call); its canceled 1: taken away, not lifted. |
| `LUMA_DISPLAY_EVENT_MOUSE_DOWN = 32` | Value: the button (`LUMA_DISPLAY_BUTTON_PRIMARY` and the like); data, a `LumaDisplayMouse` (valid during the call). |
| `LUMA_DISPLAY_EVENT_MOUSE_UP = 33` | Value: the button (`LUMA_DISPLAY_BUTTON_PRIMARY` and the like); data, a `LumaDisplayMouse` (valid during the call). |
| `LUMA_DISPLAY_EVENT_MOUSE_WHEEL = 34` | Data, a `LumaDisplayMouse` (valid during the call), whose wheel is this event's alone. |
| `LUMA_DISPLAY_EVENT_PEN_DOWN = 48` | Data, a `LumaDisplayPen` (valid during the call). |
| `LUMA_DISPLAY_EVENT_PEN_MOVE = 49` | Data, a `LumaDisplayPen` (valid during the call). |
| `LUMA_DISPLAY_EVENT_PEN_UP = 50` | Data, a `LumaDisplayPen` (valid during the call). |

## Structures

### `LumaDisplayInfo`

A screen of the system (info).

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaDisplayInfo)` as the mod was built. |
| `uint32_t w, h` | Pixels, as it is turned now. |
| `float hz` | Its refresh rate; 0: not known. |
| `float dpi_scale` | 1: 96 dots an inch (Windows, Linux), 160 (Android), one pixel a point (Apple). |
| `LumaDisplayOrientation orientation` | How the system turns it. |
| `float safe_left, safe_top, safe_right, safe_bottom` | Pixels a cutout or a rounded corner takes at each side. |
| `uint32_t is_primary` | 1: the game's own screen (the main window's). |
| `uint32_t is_touch` | 1: it takes touches. |
| `uint64_t id` | The same while the screen stays connected; never 0. |
| `char name[LUMA_DISPLAY_TITLE_MOST]` | UTF-8; may be empty. |

### `LumaDisplayDesc`

What open opens. Every field left at zero uses its default.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaDisplayDesc)` as the mod was built. |
| `LumaDisplayKind kind` | A second screen or a window. |
| `uint64_t screen` | `LumaDisplayInfo`.id; 0: SECONDARY the first that is not the game's own, WINDOW the game's. |
| `uint32_t w, h` | WINDOW: the picture's pixels, `LUMA_DISPLAY_SIDE_LEAST` to _MOST, made smaller where the screen is too small; 0, 0: half the screen's width and height. |
| `uint32_t flags` | WINDOW: `LUMA_DISPLAY_RESIZABLE`, _BORDERLESS, _ON_TOP. |
| `LumaDisplayUpdate update` | When it draws. |
| `float resolution_scale` | `LUMA_DISPLAY_SCALE_LEAST` to _MOST; 0: 1. |
| `LumaColor clear` | 0xRRGGBBAA; the alpha is ignored. |
| `const char* title` | WINDOW: UTF-8, NUL-terminated, `LUMA_DISPLAY_TITLE_MOST` with it; null: the mod's name. |

### `LumaDisplayState`

A display now (state).

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaDisplayState)` as the mod was built. |
| `LumaDisplayKind kind` | A second screen or a window. |
| `uint32_t w, h` | Its picture, pixels; 0, 0 before it first shows. |
| `float units_w, units_h` | Its 2-D units across and down (units_h 456). |
| `float hz` | Its screen's refresh rate; 0: not known. |
| `float dpi_scale` | As `LumaDisplayInfo`'s. |
| `LumaDisplayOrientation orientation` | Its screen's. |
| `float safe_left, safe_top, safe_right, safe_bottom` | Pixels, as `LumaDisplayInfo`'s; 0 for a window. |
| `float resolution_scale` | As set_resolution_scale's. |
| `LumaDisplayUpdate update` | When it draws. |
| `uint32_t showing` | 1: it has a surface and shows pictures; 0: lost, minimized or not up yet. |
| `uint32_t focused` | 1: it has the system's focus. |
| `uint64_t screen` | The id of the screen it is on. |
| `uint64_t pictures` | Pictures it has been given since it opened. |

### `LumaDisplayTouch`

A finger on a display.

| Name | Description |
|---|---|
| `uint32_t finger` | Stays the same from down to up, unique among the fingers down. |
| `float x, y` | 0 to 1 across and down the picture. |
| `float px, py` | The same in pixels. |
| `float pressure` | 0 to 1; 1 where the screen does not measure it. |
| `uint32_t cancelled` | In TOUCH_UP: the system took the finger away, it was not lifted. |

### `LumaDisplayMouse`

The mouse over a display.

| Name | Description |
|---|---|
| `float x, y` | 0 to 1 across and down the picture. |
| `float px, py` | The same in pixels. |
| `uint32_t inside` | 1: over this display (or pressed there and not yet let go). |
| `uint32_t buttons` | The `LUMA_DISPLAY_BUTTON_PRIMARY` to FORWARD down now. |
| `float wheel_x, wheel_y` | Notches since the step before: right and up are more. |

### `LumaDisplayPen`

A pen on or over a display.

| Name | Description |
|---|---|
| `float x, y` | 0 to 1 across and down the picture. |
| `float px, py` | The same in pixels. |
| `float pressure` | 0 to 1. |
| `uint32_t inside` | 1: in reach of this display. |
| `uint32_t down` | 1: touching. |
| `uint32_t eraser` | 1: its eraser end. |
| `uint32_t buttons` | `LUMA_DISPLAY_BUTTON_SECONDARY`, _MIDDLE: its side buttons down now. |

## `display` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `count`

```lumascript
display.count() -> u32
```

```c
uint32_t count(const LumaMod* mod);
```

How many screens the system has now, the game's own among them (index 0): 1 or more; 0 for a call that is refused.

### `info`

```lumascript
display.info(index: u32) -> display.Info?
```

```c
int32_t info(const LumaMod* mod, uint32_t index, LumaDisplayInfo* out);
```

Screen `index` (0 to count - 1; 0 the game's own). It returns `LUMA_OK` and sets `*out`; past the last: `LUMA_E_NOT_FOUND`, not reported; a null out or a struct too small: `LUMA_E_ARGUMENT` (reported).

### `watch`

```lumascript
display.watch(fn(e: display.Event)?)
```

```c
int32_t watch(const LumaMod* mod, LumaEventFn fn, void* user);
```

`fn` is called at a frame's start each time a screen comes or goes (one function a mod: a second replaces the first; a null fn stops the events). `LUMA_OK`.

Events: `CONNECTED(value, data)`, `DISCONNECTED(value)`.

### `open`

```lumascript
display.open(desc: display.Desc, fn(e: display.Event)?) -> display.Display?
```

```c
int32_t open(const LumaMod* mod, const LumaDisplayDesc* desc, LumaEventFn fn, void* user, LumaDisplay* out);
```

Opens a display; `fn` gets its events, each at a frame's start (`fn` null: none). `LUMA_OK` and `*out`: it shows a few frames later (SURFACE_RESTORED; the state's `showing`). SECONDARY without a second screen, or a screen another display has: `LUMA_E_NOT_FOUND`, `LUMA_E_BUSY`; WINDOW where the system has no windows (Android, iPhone, iPad): `LUMA_E_ABSENT`; none of these reported. `LUMA_DISPLAYS_MOST` open: `LUMA_E_LIMIT` (reported). A field out of range or a null out: `LUMA_E_ARGUMENT` (reported). While svc.xr's session runs: `LUMA_E_STATE`, not reported.

Events: `RESIZED(socket, value)`, `CLOSED(socket)`, `FOCUS_CHANGED(socket, value)`, `SURFACE_LOST(socket)`, `SURFACE_RESTORED(socket)`, `TOUCH_DOWN(socket, data)`, `TOUCH_MOVE(socket, data)`, `TOUCH_UP(socket, data)`, `MOUSE_DOWN(socket, value, data)`, `MOUSE_UP(socket, value, data)`, `MOUSE_WHEEL(socket, data)`, `PEN_DOWN(socket, data)`, `PEN_MOVE(socket, data)`, `PEN_UP(socket, data)`.

### `close`

```lumascript
display.close(display: display.Display)
```

```c
int32_t close(const LumaMod* mod, LumaDisplay display);
```

Closes it and frees its memory: the window, or its picture on the second screen, disappears. `LUMA_OK`.

### `state`

```lumascript
display.state(display: display.Display) -> display.State
```

```c
int32_t state(const LumaMod* mod, LumaDisplay display, LumaDisplayState* out);
```

It returns `LUMA_OK` and sets `*out`; a null out or a struct too small: `LUMA_E_ARGUMENT` (reported).

### `set_title`

```lumascript
display.set_title(display: display.Display, title: text) -> bool
```

```c
int32_t set_title(const LumaMod* mod, LumaDisplay display, const char* title);
```

A window's title (as `LumaDisplayDesc`.title). `LUMA_OK`; a second screen's: `LUMA_E_STATE`, not reported.

### `set_size`

```lumascript
display.set_size(display: display.Display, w: u32, h: u32) -> bool
```

```c
int32_t set_size(const LumaMod* mod, LumaDisplay display, uint32_t w, uint32_t h);
```

A window's picture made w x h pixels (as `LumaDisplayDesc`'s w, h). `LUMA_OK` (RESIZED follows); a second screen's: `LUMA_E_STATE`, not reported; out of range: `LUMA_E_ARGUMENT` (reported).

### `set_flags`

```lumascript
display.set_flags(display: display.Display, flags: u32) -> bool
```

```c
int32_t set_flags(const LumaMod* mod, LumaDisplay display, uint32_t flags);
```

A window's flags from now on (as `LumaDisplayDesc`.flags). `LUMA_OK`; a second screen's: `LUMA_E_STATE`, not reported; another bit: `LUMA_E_ARGUMENT` (reported).

### `set_resolution_scale`

```lumascript
display.set_resolution_scale(display: display.Display, scale: f32)
```

```c
int32_t set_resolution_scale(const LumaMod* mod, LumaDisplay display, float scale);
```

The 3-D scene's pixels as a share of the display's own, `LUMA_DISPLAY_SCALE_LEAST` to _MOST. 2-D keeps the display's own. `LUMA_OK`; out of range: `LUMA_E_ARGUMENT` (reported).

### `set_clear`

```lumascript
display.set_clear(display: display.Display, clear: color)
```

```c
int32_t set_clear(const LumaMod* mod, LumaDisplay display, LumaColor clear);
```

The color behind everything. `LUMA_OK`.

### `set_update`

```lumascript
display.set_update(display: display.Display, update: display.Update)
```

```c
int32_t set_update(const LumaMod* mod, LumaDisplay display, LumaDisplayUpdate update);
```

When it draws. `LUMA_OK`; none of `LumaDisplayUpdate`: `LUMA_E_ARGUMENT` (reported).

### `invalidate`

```lumascript
display.invalidate(display: display.Display)
```

```c
int32_t invalidate(const LumaMod* mod, LumaDisplay display);
```

ON_DEMAND: its picture is out of date and is drawn again with a coming frame, at most once each 100 ms. Several calls ask for one picture. `LUMA_OK`.

### `present_now`

```lumascript
display.present_now(display: display.Display)
```

```c
int32_t present_now(const LumaMod* mod, LumaDisplay display);
```

Its picture is drawn again with this frame, whatever set_update says. `LUMA_OK`.

### `game_camera`

```lumascript
display.game_camera(display: display.Display)
```

```c
int32_t game_camera(const LumaMod* mod, LumaDisplay display);
```

The scene through the game's own camera, in the display's shape. `LUMA_OK`.

### `set_eye`

```lumascript
display.set_eye(display: display.Display, eye: view.Eye)
```

```c
int32_t set_eye(const LumaMod* mod, LumaDisplay display, const LumaDrawViewEye* eye);
```

The scene from an eye, until another camera call. `LUMA_OK`; as viewport.set_eye's arguments: `LUMA_E_ARGUMENT` (reported).

### `set_rig`

```lumascript
display.set_rig(display: display.Display, rig: view.Camera)
```

```c
int32_t set_rig(const LumaMod* mod, LumaDisplay display, const LumaDrawViewCamera* rig);
```

The scene from a rig, worked out each frame (luma_draw_view.h; the player's for a null actor). `LUMA_OK`; as viewport.set_rig's arguments: `LUMA_E_ARGUMENT` (reported).

### `set_camera`

```lumascript
display.set_camera(display: display.Display, view: (f32, f32, f32, f32, f32, f32, f32, f32, f32, f32, f32, f32), fov_y: f32, near_z: f32)
```

```c
int32_t set_camera(const LumaMod* mod, LumaDisplay display, const float view[12], float fov_y, float near_z);
```

The scene through a camera given whole: `view`, three rows of four, takes the world to the eye (x right, y up, looking along -z; turning and moving only), `fov_y` degrees high as `LumaDrawViewEye`'s, `near_z` the near plane in game units (0: the game's). `LUMA_OK`; not finite, not a turn, fov out of range: `LUMA_E_ARGUMENT` (reported).

### `no_camera`

```lumascript
display.no_camera(display: display.Display)
```

```c
int32_t no_camera(const LumaMod* mod, LumaDisplay display);
```

No 3-D scene: 2-D alone, as at open. `LUMA_OK`.

### `set_lens_shift`

```lumascript
display.set_lens_shift(display: display.Display, x: f32, y: f32)
```

```c
int32_t set_lens_shift(const LumaMod* mod, LumaDisplay display, float x, float y);
```

The scene's middle moved off the picture's, in halves of its width and height, as viewport.set_lens_shift (screens side by side showing one wide view). `LUMA_OK`; past `LUMA_DISPLAY_SHIFT_MOST`: `LUMA_E_ARGUMENT` (reported).

### `set_game_hud`

```lumascript
display.set_game_hud(display: display.Display, hud: display.Hud)
```

```c
int32_t set_game_hud(const LumaMod* mod, LumaDisplay display, LumaDisplayHud hud);
```

Where the game's HUD shows. The newest display given HERE has it. `LUMA_OK`.

### `draw_at`

```lumascript
display.draw_at(display: display.Display, layer: display.Layer, fn: fn(display.State))
```

```c
int32_t draw_at(const LumaMod* mod, LumaDisplay display, LumaDisplayLayer layer, LumaDisplayDrawFn fn, void* user);
```

`fn` is called each time the display draws, at `layer` (one function each; a null fn: none). The 2-D calls of draw hold in it as in a function set with draw.at at a 2-D point, draw.view's textures and draw's limits too, and draw.screen is this display's. `LUMA_OK`.

### `set_texture`

```lumascript
display.set_texture(display: display.Display, texture: draw.Texture?, fit: display.Fit)
```

```c
int32_t set_texture(const LumaMod* mod, LumaDisplay display, LumaDrawTexture texture, LumaDisplayFit fit);
```

The display's picture from now on over the scene: `texture` (0: none) of draw, a draw.view's too, fitted as `fit` says. `LUMA_OK`; a texture that is none of the mod's: `LUMA_E_HANDLE` (reported).

### `attach_ui`

```lumascript
display.attach_ui(display: display.Display, screen: ui.Screen)
```

```c
int32_t attach_ui(const LumaMod* mod, LumaDisplay display, LumaUiScreen screen);
```

A screen of the mod's (ui.open) shows on this display alone, laid out for its shape, until detach_ui, its own close or the display's end (then it is back on the main screen, hidden). Its pointer is this display's mouse or first finger. `LUMA_OK`; not a screen of the mod's: `LUMA_E_HANDLE` (reported).

### `detach_ui`

```lumascript
display.detach_ui(screen: ui.Screen)
```

```c
int32_t detach_ui(const LumaMod* mod, LumaUiScreen screen);
```

The screen shows on the main screen again. `LUMA_OK`, also for one that does.

### `touches`

```lumascript
display.touches(display: display.Display) -> list<display.Touch>
```

```c
int32_t touches(const LumaMod* mod, LumaDisplay display, LumaDisplayTouch* out, uint32_t capacity, uint32_t* count);
```

The fingers down now, oldest first, up to `capacity` into out[], and how many are down into *count (at most `LUMA_DISPLAY_TOUCHES_MOST`). `LUMA_OK`; a null count, or a null out with a capacity: `LUMA_E_ARGUMENT` (reported).

### `mouse`

```lumascript
display.mouse(display: display.Display) -> display.Mouse
```

```c
int32_t mouse(const LumaMod* mod, LumaDisplay display, LumaDisplayMouse* out);
```

The mouse. `LUMA_OK` and `*out` (inside 0: elsewhere); a null out: `LUMA_E_ARGUMENT` (reported).

### `pen`

```lumascript
display.pen(display: display.Display) -> display.Pen
```

```c
int32_t pen(const LumaMod* mod, LumaDisplay display, LumaDisplayPen* out);
```

The pen. As mouse.

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
