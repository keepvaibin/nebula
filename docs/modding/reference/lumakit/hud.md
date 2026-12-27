---
title: kit.hud
shortTitle: hud
intro: "Counters, timers, meters, text, pictures in corners; text in 3D; popups; subtitles; the game's own HUD parts hidden."
contentType: reference
---

## About kit.hud

The `kit.hud` module of LumaKit gives you counters, timers, meters, text, pictures in corners; text in 3D; popups; subtitles; the game's own HUD parts hidden.

To use the module, add `lumakit` to the `needs` of your mod's `luma.json` and write:

```lumascript
use kit.hud
```

### How the module works

Text, counters, meters and timers in the screen's corners, and a popup, drawn by the game's own layout drawer through svc.ui on LumaKit's layout LumaKitHud (layers/base: eight corners and a popup). Pictures in the corners, text standing in the world and subtitles are drawn over the HUD by svc.draw; hide_game takes the game's own HUD off. Elements in one corner stack in the order made; one more in a full corner is not shown and its handle is empty (slot 0), which every call takes and does nothing with. A corner holds the rows that fit beside the game's HUD: the top and the bottom six each; on the left edge the top left, the left and the bottom left three each; on the right edge, under the life meter and over the coins, the top right two, the right three and the bottom right two. A meter is a bar scaled to its share (ui set_scale). The screen ends with each scene (ui alive says so); the kit opens it again and puts every element back. The corners keep clear of the game's own HUD: the top left starts below the star count, the top right below the life meter, the bottom left above the lives, the bottom right above the coins and star bits. An element belongs to the mod that made it, and its handle names it alone (its slot and its id, kit.owned): a handle to an element that went (removed, timed out, or its mod stopped) changes nothing, though another element took its place; another mod's handle changes nothing either.

The module's source is `lumakit/source/hud.lum`.

## Declarations

| Name | Kind | Description |
|---|---|---|
| [`Corner`](#corner) | Enum | Where an element stands (in one corner, in the order made: top first for the top corners, bottom first for the bottom ones). |
| [`Text`](#text) | Struct | The handles: the element's slot, 0 when it was not shown, and its id. Their functions are also module functions (`hud.set_text(t, s)`). |
| [`Counter`](#counter) | Struct |  |
| [`Meter`](#meter) | Struct |  |
| [`Timer`](#timer) | Struct |  |
| [`text`](#text) | Function | `s` in the corner; with `frames`, it removes itself after that many frames. |
| [`set_text`](#set_text) | Function |  |
| [`remove_text`](#remove_text) | Function |  |
| [`counter`](#counter) | Function | A number in the corner. |
| [`set_counter`](#set_counter) | Function |  |
| [`remove_counter`](#remove_counter) | Function |  |
| [`meter`](#meter) | Function | A bar of 0 to `max` (less than 1 is taken as 1), empty at first. |
| [`set_meter`](#set_meter) | Function | The meter's value, held between 0 and its max. |
| [`remove_meter`](#remove_meter) | Function |  |
| [`timer`](#timer) | Function | A timer counting up from `frames`, one each frame, shown as minutes, seconds and hundredths. |
| [`set_timer`](#set_timer) | Function | The timer shows `frames` and counts on from there. |
| [`run_timer`](#run_timer) | Function | The timer held (`counting` false) or counting again. |
| [`remove_timer`](#remove_timer) | Function |  |
| [`Picture`](#picture) | Struct | A picture's, a world text's handle: its number, 0 when none was made. Their functions are also module functions. |
| [`WorldText`](#worldtext) | Struct |  |
| [`picture`](#picture) | Function | `tex` in the corner, `size` layout units, stacked with the corner's other pictures from the edge inward. A corner holds three; one more is not shown and its handle is empty (id 0), which every call takes and does nothing with. |
| [`set_picture`](#set_picture) | Function |  |
| [`remove_picture`](#remove_picture) | Function |  |
| [`text3d`](#text3d) | Function | `s` standing at `pos` in the world: drawn over the picture where that place is seen, centered on it, the same size at any distance, hidden while the place is behind the camera. With `frames`, it removes itself after that many. |
| [`set_text3d`](#set_text3d) | Function |  |
| [`move_text3d`](#move_text3d) | Function |  |
| [`remove_text3d`](#remove_text3d) | Function |  |
| [`subtitle`](#subtitle) | Function | A subtitle low in the middle of the screen for `frames` (three seconds), in the game's font over a shadow; a new one replaces the one shown, and an empty text takes it away. |
| [`hide_game`](#hide_game) | Function | The game's own HUD (life meter, counters, star count) off while any mod asks, and back when the last one lets go or stops. The kit's own elements stay. |
| [`popup`](#popup) | Function | The popup, over the middle of the screen for three seconds; a new one replaces the one shown. |

### `Corner`

```lumascript
pub enum Corner { TopLeft, Top, TopRight, Left, Right, BottomLeft, Bottom, BottomRight }
```

Where an element stands (in one corner, in the order made: top first for the top corners, bottom first for the bottom ones).

### `Text`

```lumascript
pub struct Text {
    slot: u32
    id: u64 = 0
    fn set(self, s: text) { set_text(self, s) }
    fn remove(self) { remove_text(self) }
}
```

The handles: the element's slot, 0 when it was not shown, and its id. Their functions are also module functions (`hud.set_text(t, s)`).

### `Counter`

```lumascript
pub struct Counter {
    slot: u32
    id: u64 = 0
    fn set(self, value: i64) { set_counter(self, value) }
    fn remove(self) { remove_counter(self) }
}
```

### `Meter`

```lumascript
pub struct Meter {
    slot: u32
    max: i32
    id: u64 = 0
    fn set(self, value: i32) { set_meter(self, value) }
    fn remove(self) { remove_meter(self) }
}
```

### `Timer`

```lumascript
pub struct Timer {
    slot: u32
    id: u64 = 0
    fn set(self, frames: u64) { set_timer(self, frames) }
    fn run(self, counting: bool) { run_timer(self, counting) }
    fn remove(self) { remove_timer(self) }
}
```

### `text`

```lumascript
pub fn text(at: Corner, s: text, frames: u32? = none) -> Text
```

`s` in the corner; with `frames`, it removes itself after that many frames.

### `set_text`

```lumascript
pub fn set_text(t: Text, s: text)
```

### `remove_text`

```lumascript
pub fn remove_text(t: Text)
```

### `counter`

```lumascript
pub fn counter(at: Corner, value: i64) -> Counter
```

A number in the corner.

### `set_counter`

```lumascript
pub fn set_counter(c: Counter, value: i64)
```

### `remove_counter`

```lumascript
pub fn remove_counter(c: Counter)
```

### `meter`

```lumascript
pub fn meter(at: Corner, max: i32) -> Meter
```

A bar of 0 to `max` (less than 1 is taken as 1), empty at first.

### `set_meter`

```lumascript
pub fn set_meter(m: Meter, value: i32)
```

The meter's value, held between 0 and its max.

### `remove_meter`

```lumascript
pub fn remove_meter(m: Meter)
```

### `timer`

```lumascript
pub fn timer(at: Corner, frames: u64 = 0) -> Timer
```

A timer counting up from `frames`, one each frame, shown as minutes, seconds and hundredths.

### `set_timer`

```lumascript
pub fn set_timer(t: Timer, frames: u64)
```

The timer shows `frames` and counts on from there.

### `run_timer`

```lumascript
pub fn run_timer(t: Timer, counting: bool)
```

The timer held (`counting` false) or counting again.

### `remove_timer`

```lumascript
pub fn remove_timer(t: Timer)
```

### `Picture`

```lumascript
pub struct Picture {
    id: u64 = 0
    fn set(self, tex: draw.Texture) { set_picture(self, tex) }
    fn remove(self) { remove_picture(self) }
}
```

A picture's, a world text's handle: its number, 0 when none was made. Their functions are also module functions.

### `WorldText`

```lumascript
pub struct WorldText {
    id: u64 = 0
    fn set(self, s: text) { set_text3d(self, s) }
    fn move(self, pos: vec3) { move_text3d(self, pos) }
    fn remove(self) { remove_text3d(self) }
}
```

### `picture`

```lumascript
pub fn picture(at: Corner, tex: draw.Texture, size: vec2 = vec2(64.0, 64.0)) -> Picture
```

`tex` in the corner, `size` layout units, stacked with the corner's other pictures from the edge inward. A corner holds three; one more is not shown and its handle is empty (id 0), which every call takes and does nothing with.

### `set_picture`

```lumascript
pub fn set_picture(p: Picture, tex: draw.Texture)
```

### `remove_picture`

```lumascript
pub fn remove_picture(p: Picture)
```

### `text3d`

```lumascript
pub fn text3d(pos: vec3, s: text, frames: u32? = none) -> WorldText
```

`s` standing at `pos` in the world: drawn over the picture where that place is seen, centered on it, the same size at any distance, hidden while the place is behind the camera. With `frames`, it removes itself after that many.

### `set_text3d`

```lumascript
pub fn set_text3d(t: WorldText, s: text)
```

### `move_text3d`

```lumascript
pub fn move_text3d(t: WorldText, pos: vec3)
```

### `remove_text3d`

```lumascript
pub fn remove_text3d(t: WorldText)
```

### `subtitle`

```lumascript
pub fn subtitle(s: text, frames: u32 = 180)
```

A subtitle low in the middle of the screen for `frames` (three seconds), in the game's font over a shadow; a new one replaces the one shown, and an empty text takes it away.

### `hide_game`

```lumascript
pub fn hide_game(enabled: bool = true)
```

The game's own HUD (life meter, counters, star count) off while any mod asks, and back when the last one lets go or stops. The kit's own elements stay.

### `popup`

```lumascript
pub fn popup(title: text, line: text)
```

The popup, over the middle of the screen for three seconds; a new one replaces the one shown.

## Further reading

* [LumaKit reference](index.md)
* [About LumaKit](../../concepts/lumakit.md)
