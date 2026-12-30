---
title: Adding a second screen or window
shortTitle: Add a second screen or window
intro: Show a map, a second camera, your own menus or touch controls on a second screen or in a window of their own.
contentType: how-tos
---

## About second screens and windows

With the [display](../reference/services/display.md) service, a mod can open up to three extra places to draw. Each one is either a second screen or a window:

| | Second screen | Window |
|---|---|---|
| What the player sees | Your picture fills the whole screen. | A normal window they can move, and resize if you allow it. |
| Works on | Windows, Linux, macOS, Android, iPhone and iPad | Windows, Linux and macOS |
| Needs | A second monitor, a TV, or a dual-screen handheld | Nothing else, one monitor is enough |

Each one can show the full 3D scene from its own camera, 2D drawing, your own screens, or any mix of them.

## Prerequisites

* Nebula 2.1.0 or newer, and LumaLink 1.1.0 or newer. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* An existing mod folder. For more information, see [Creating a mod](creating-a-mod.md).
* `"nebula": ">=2.1.0"` in your `luma.json`, since older versions don't have this service.

## Opening the display

Players have very different setups, so it's best to use the second screen when there is one and a window when there isn't. `display.count()` tells you how many screens there are, and the first one is always the game's own.

```lumascript
use svc.display
use svc.draw
use svc.draw.view

var map: display.Display? = none

fn open_map() {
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
}

on start {
    open_map()
}
```

* `screen: 0` lets Nebula choose. To pick one yourself, use the `id` from `display.info`.
* `w`, `h`, `flags` and `title` are only used for windows.
* `display.open` gives `none` when nothing could be opened. On a phone with no second screen that is normal, so your mod should keep working without it.

> [!TIP]
> Give players an option to turn your extra window off. Not everyone wants a second window on a small monitor.

## Showing the 3D scene

A display has no 3D scene until you give it a camera. This one stays high above the player:

```lumascript
hook after MarioActor::init2(pos, rot, anim) {
    if let d = map {
        let zero = vec3(0.0, 0.0, 0.0)
        display.set_rig(d, view.Camera { rig: view.Rig.Follow, eye: zero, at: zero, up: zero, fov_y: 45.0, actor: self,
                                         offset: vec3(0.0, 4000.0, -10.0), joint: "", near_z: 0.0 })
    }
}
```

The hook runs each time the player is made, so the camera also follows them in the next galaxy.

| To show | Call |
|---|---|
| The same view as the main screen, in the display's own shape | `display.game_camera(d)` |
| A camera you place yourself | `display.set_eye(d, eye)` |
| A camera that follows an actor | `display.set_rig(d, camera)` |
| A camera from your own matrix | `display.set_camera(d, view, fov_y, near_z)` |
| No 3D scene | `display.no_camera(d)` |

## Drawing over it

`draw_at` takes a function that Nebula calls each time the display is drawn. All the 2D calls of [draw](../reference/services/draw.md) work in it. Use `units_w` and `units_h` for your layout, because the player may resize the window or use a screen in portrait. On a Linux desktop with a scale such as 125 %, a window can also open a pixel wider or narrower than you asked, so read the size from `State` instead of assuming it.

```lumascript
fn draw_name(d: display.Display) {
    guard let font = draw.font("MessageFont26") else { return }
    display.draw_at(d, display.Layer.Over, fn(s: display.State) {
        draw.rect(draw.Rect { x: 0.0, y: s.units_h - 44.0, w: s.units_w, h: 44.0 }, #000000A0)
        draw.text(font, "Map", 16.0, s.units_h - 36.0, 26.0, #FFFFFF, draw.Align.Left, 0.0)
    })
}
```

You can also put these on a display:

* A screen you made with [ui](../reference/services/ui.md): `display.attach_ui(d, screen)`. The player can use it with the mouse or a finger on that display.
* The game's HUD: `display.set_game_hud(d, display.Hud.Here)` moves it there, and `display.Hud.Both` shows it on both.
* A picture: `display.set_texture(d, texture, display.Fit.Whole)`.

## Using touch, the mouse and pens

The function you gave to `display.open` gets the input of that display. Positions go from 0 to 1 across the picture, so they work at every size.

```lumascript
display.Event.TouchDown(d, t) => log "finger {t.finger} at {t.x}, {t.y}"
display.Event.MouseDown(d, button, m) => log "click at {m.x}, {m.y}"
display.Event.PenMove(d, p) => log "pen, pressure {p.pressure}"
```

To read them on your own schedule instead, use `display.touches(d)`, `display.mouse(d)` and `display.pen(d)`.

This input never reaches the game, so a tap on your map doesn't move the player or the Star Pointer.

## Handling a second screen that comes and goes

Players plug in monitors, close handhelds and put screens to sleep. Your display stays open through all of that and picks up again when the screen is back. If you want to open one as soon as a screen is connected, use `watch`:

```lumascript
display.watch(fn(e: display.Event) {
    match e {
        display.Event.Connected(id, info) => {
            if map == none {
                open_map()
            }
        }
        else => return
    }
})
```

## Keeping it fast

A second 3D scene is real work for the graphics card, and phones notice it the most.

* Use `display.Update.OnDemand` for anything that doesn't move all the time, and call `display.invalidate(d)` when it changes.
* Use `display.Update.HalfRate` for a map or a minimap. It's hard to see the difference there.
* Lower `resolution_scale` to `0.5` or `0.75` if you still need more speed. Text and other 2D stays sharp.

The main screen keeps its own timing either way. A display that can't keep up skips a picture instead of slowing the game down.

## Testing it

A mod test can take a picture of a display. `"display": 0` is the first one that was opened:

```json
{ "picture": "map", "display": 0 }
```

This works with a single monitor too. For more information, see [Testing a mod](testing-a-mod.md).

## Further reading

* [display service](../reference/services/display.md)
* [draw.view service](../reference/services/draw-view.md)
* [viewport service](../reference/services/viewport.md) for splitting the main screen
* [Adding screens and fonts](adding-screens-and-fonts.md)
