---
title: ui service
shortTitle: ui
intro: Show your mod's screens and layouts, and read and change their parts.
contentType: reference
---

## About the ui service

The `ui` service shows your mod's cooked screens and lets your code read and change their parts. For how screens are made, see [Adding screens and fonts](../../how-tos/adding-screens-and-fonts.md).

Screens are drawn by the game's own layout drawer, with its picture and text panes, its fonts and its 16:9 widening. From 1.4, the service also reaches Nebula's own corner panels and the title screen's version badge.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `ui` | 1.5 | None | `LUMA_SERVICE(slot, "ui", "1.5")` | `use svc.ui` |

The header is `native/include/luma_ui.h`. In LumaScript, a service is called by the last part of its name, such as `ui.` for `ui`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Where screens and panels show

| Screen of the game | `open` | Corner panels |
|---|---|---|
| A stage, the Observatory included | Works. The game draws your screen with the stage's layouts. | Shown |
| The title screen and File Select | Works, as in a stage. | Shown. File Select's window is drawn over a panel where they meet. |
| Star Select, where you choose a galaxy's star | Works | Shown |
| Loading, and the start before the game's fonts are read | `LUMA_E_BUSY` | `panel_open` works, and the panel shows with the next screen above |

On Star Select:

- Your screens are drawn over the game's: the HUD layer first, then the corner panels, then the pause layer. Nothing pauses there, so screens of both layers move.
- A screen opened there ends when Star Select does, as at the end of a scene: `alive` gives false and its panes give `LUMA_E_HANDLE`. Open it again if you want it in the stage. A corner panel stays.
- While Star Select fades into the stage, its screens are no longer drawn and take no input, though they are still open.
- The stage behind Star Select loads while you watch. `open` called from inside that load, for example from a hook on an object of the stage, gives `LUMA_E_BUSY`.
- The player's presses reach Star Select as well as your mod. A screen with buttons should use `menu_rows`, so that A takes your row and not a star.

### Notices, the HUD and pictures

This mod tells the player a lap time, hides the coin counter and puts a picture of its own into a layout.

```lumascript
use svc.ui
use svc.draw

fn lap_done(icon: draw.Texture, seconds: f32) {
    ui.toast("Lap saved", "{seconds} seconds", icon, 4.0)
    ui.toast("Next lap", "", none, 3.0)
}

on start {
    ui.set_vanilla_hud_visible(ui.HudPart.Coins, false)
    if let screen = ui.open("CoinCounter", ui.Layer.Hud) {
        if let pane = ui.pane(screen, "PicCoin") {
            ui.set_pane_texture(pane, none)
        }
    }
}
```

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_UI_MOST_SCREENS` | `16` | Screens one mod has open at once, and panes it has found across them. |
| `LUMA_UI_MOST_PANES` | `256` | Panes a mod has found across its open screens, at most. |
| `LUMA_UI_MENU_ROWS_MOST` | `32` | The rows one screen's menu takes (menu_rows). |
| `LUMA_UI_TEXT_MOST` | `255` | A text pane's text: at most this many UTF-16 units (a longer text is shown cut, with a note). |
| `LUMA_UI_PANELS_MOST` | `4` | Panels one mod has open at once (one a corner). |
| `LUMA_UI_PANEL_ROWS_MOST` | `24` | The rows one panel takes (panel_rows). |
| `LUMA_UI_BADGE_MOST` | `64` | The title badge: at most this many UTF-16 units. |
| `LUMA_UI_TOAST_TITLE_MOST` | `64` | 1.5. A toast's title and body: at most this many UTF-16 units (longer: cut with an ellipsis); the toasts one mod has waiting or showing at once. |
| `LUMA_UI_TOAST_BODY_MOST` | `160` | 1.5. A toast's title and body: at most this many UTF-16 units (longer: cut with an ellipsis); the toasts one mod has waiting or showing at once. |
| `LUMA_UI_TOASTS_MOST` | `8` | 1.5. A toast's title and body: at most this many UTF-16 units (longer: cut with an ellipsis); the toasts one mod has waiting or showing at once. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaUiScreen` | `typedef LumaHandle LumaUiScreen;` | An open screen: owned by the mod, ended by close, by its scene's end (Star Select's for one opened there), or by the mod's. |
| `LumaUiPane` | `typedef LumaHandle LumaUiPane;` | A pane of an open screen: ends with its screen. |
| `LumaUiPanel` | `typedef LumaHandle LumaUiPanel;` | 1.4. A corner panel: owned by the mod, ended by panel_close or the mod's end (not by a scene's end). |

## Enumerations

### `LUMA_UI_EVENT_ANIMATION_END`

The events a screen's animation gives (`LumaEvent`.kind; handle: the screen, or the pane for play_pane).

| Name | Description |
|---|---|
| `LUMA_UI_EVENT_ANIMATION_END = 1` | Status `LUMA_OK`: it played to its end; `LUMA_E_CANCELLED`: another play, stop, close, the scene's end or the mod's stopped it first. |

### `LumaUiCorner`

1.4. The corner of the window a panel stands in, inside the safe area.

| Name | Description |
|---|---|
| `LUMA_UI_TOP_LEFT = 0` |  |
| `LUMA_UI_TOP_RIGHT = 1` |  |
| `LUMA_UI_BOTTOM_LEFT = 2` |  |
| `LUMA_UI_BOTTOM_RIGHT = 3` |  |

### `LumaUiRowKind`

1.4. What a panel row shows.

| Name | Description |
|---|---|
| `LUMA_UI_ROW_TITLE = 0` | Label: the panel's title; value: an accent value at its right (may be null). |
| `LUMA_UI_ROW_VALUE = 1` | Label at the left, value at the right. |
| `LUMA_UI_ROW_BAR = 2` | Label at the left, a pill bar filled to `fill`, value (may be null) at the right. |
| `LUMA_UI_ROW_SEPARATOR = 3` | A thin line; label and value unused. |
| `LUMA_UI_ROW_KEYS = 4` | `keys` as keycaps (keyboard) or button glyphs (a pad), then label as the hint. |
| `LUMA_UI_ROW_TEXT = 5` | Label as one line of plain text. |

### `LumaUiLayer`

Where a screen is drawn.

| Name | Description |
|---|---|
| `LUMA_UI_HUD = 0` | With the game's HUD: drawn and moving while the game runs, stopped under its pause menu. |
| `LUMA_UI_PAUSE = 1` | Drawn and moving while the game is paused as well, over its pause menu. |

### `LumaUiHudPart`

1.5. A part of the game's own HUD (set_vanilla_hud_visible).

| Name | Description |
|---|---|
| `LUMA_UI_HUD_HEALTH = 0` | The health wheel. |
| `LUMA_UI_HUD_AIR = 1` | The air and Bee flight meter beside Mario. |
| `LUMA_UI_HUD_STAR_BITS = 2` | The Star Bit counter. |
| `LUMA_UI_HUD_COINS = 3` | The coin counter. |
| `LUMA_UI_HUD_LIVES = 4` | The lives counter. |
| `LUMA_UI_HUD_STARS = 5` | The Power Star counter. |
| `LUMA_UI_HUD_PURPLE_COINS = 6` | The Purple Coin counter. |
| `LUMA_UI_HUD_NOTES = 7` | The note counter of a note-collecting mission. |
| `LUMA_UI_HUD_ALL = 8` | Every part above. |

## Structures

### `LumaUiMenuRow`

A row of a screen's menu (menu_rows, 1.2): its pane and whether it can be taken.

16 bytes.

| Name | Description |
|---|---|
| `LumaUiPane pane` | A pane of the screen. |
| `bool enabled` | False: shown at half its alpha, skipped by up and down, never taken. |

### `LumaUiPanelRow`

1.4. One row of a corner panel. Strings are UTF-8, copied by panel_rows.

Its size in version 1.4 is 40 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaUiPanelRow)` as the mod was built. |
| `LumaUiRowKind kind` | 4 bytes, a C enum. |
| `const char* label` | TITLE: the title; VALUE, BAR: the left text; KEYS: the hint; TEXT: the line. |
| `const char* value` | The right-hand text (TITLE: accent value; VALUE: value; BAR: may be null). |
| `float fill` | BAR: 0 to 1. |
| `LumaColor accent` | 0: the panel's own (gold for a TITLE value, cyan for a BAR's fill); else 0xRRGGBBAA. |
| `const char* keys` | KEYS: "key:f5", "key:w,key:a,key:s,key:d", "mouse:middle", "pad:a", "minus+plus" (1.5), or "action:&lt;option key&gt;" (the mod's own action, drawn as the player bound it); null otherwise. |

## `ui` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `open`

```lumascript
ui.open(layout: text, layer: ui.Layer) -> ui.Screen?
```

```c
int32_t open(const LumaMod* mod, const char* layout, LumaUiLayer layer, LumaUiScreen* out);
```

Game thread, in a scene or on Star Select ([Where screens and panels show](#where-screens-and-panels-show)). The layout `layout` (LayoutData/&lt;layout&gt;.arc: the mod's cooked one, 3.8, or the game's) opened on `layer`, shown. It returns `LUMA_OK` and sets `*out`. A layout in no store: `LUMA_E_NOT_FOUND`, `Ui.MissingLayout` in the mod log. No scene running and Star Select not showing (the game is loading, or at boot its fonts), or a call from inside the load of the stage behind Star Select: `LUMA_E_BUSY` (reported) (`Ui.NoScene`). An empty or null name, a layer outside the enum, a null out: `LUMA_E_ARGUMENT` (reported); `LUMA_UI_MOST_SCREENS` open: `LUMA_E_LIMIT` (reported); the scene's memory full: `LUMA_E_MEMORY`. Off the game thread: `LUMA_E_THREAD` (reported); while the game takes the mod out: `LUMA_E_CANCELLED`. A layout opened again on the layer after this mod closed it may be that screen again: its panes' visibility is the layout's again, their text as the mod left it.

### `pane`

```lumascript
ui.pane(screen: ui.Screen, name: text) -> ui.Pane?
```

```c
int32_t pane(const LumaMod* mod, LumaUiScreen screen, const char* name, LumaUiPane* out);
```

Call it on the game thread. The pane named `name` (exactly, the first in the tree's order) of `screen`. `LUMA_OK` and `*out` (the same handle for the same pane). No pane of that name: `LUMA_E_NOT_FOUND`, `Ui.MissingPane` in the mod log. An ended screen: `LUMA_E_HANDLE` (reported); an empty or null name, a null out: `LUMA_E_ARGUMENT` (reported); `LUMA_UI_MOST_PANES` found: `LUMA_E_LIMIT` (reported). Thread and taking out as open.

### `set_text`

```lumascript
ui.set_text(pane: ui.Pane, text: text)
```

```c
int32_t set_text(const LumaMod* mod, LumaUiPane pane, const char* text);
```

Call it on the game thread. The text of the pane's text boxes, UTF-8 (copied; "" empties it), as the game sets its own: the pane itself when it holds text, and every text box under it (a counter's number and its shadow are two boxes under one pane), each drawn in its font, size and alignment. A game layout's boxes grow to the text as the game's own do; a mod's own layout keeps each box's `length` (its cook's). Longer than `LUMA_UI_TEXT_MOST` units (or, in a mod's own layout, the smallest box's length): cut there, `LUMA_OK`, `Ui.TextCut` in the mod log. No text box in or under the pane: `LUMA_E_ARGUMENT` (reported) (`Ui.NotText`); not UTF-8: `LUMA_E_ARGUMENT` (reported) (Ui.NotUtf8); null: `LUMA_E_ARGUMENT` (reported); an ended pane: `LUMA_E_HANDLE` (reported). Thread and taking out as open.

### `set_visible`

```lumascript
ui.set_visible(pane: ui.Pane, on: bool)
```

```c
int32_t set_visible(const LumaMod* mod, LumaUiPane pane, bool on);
```

Call it on the game thread. The pane shown (`on` true) or hidden, with the panes under it. `LUMA_OK`; an ended pane: `LUMA_E_HANDLE` (reported). Thread and taking out as open.

### `show`

```lumascript
ui.show(screen: ui.Screen, on: bool)
```

```c
int32_t show(const LumaMod* mod, LumaUiScreen screen, bool on);
```

Call it on the game thread. The whole screen shown or hidden (its panes keep their own visibility). `LUMA_OK`; an ended screen: `LUMA_E_HANDLE` (reported). Thread and taking out as open.

### `close`

```lumascript
ui.close(screen: ui.Screen)
```

```c
int32_t close(const LumaMod* mod, LumaUiScreen screen);
```

Call it on the game thread. The screen is no longer drawn; it and its panes' handles end. `LUMA_OK`; an ended screen: `LUMA_E_HANDLE` (reported). Thread and taking out as open.

### `play`

```lumascript
ui.play(screen: ui.Screen, animation: text, loop: bool, fn(e: ui.Event)?) -> bool
```

```c
int32_t play(const LumaMod* mod, LumaUiScreen screen, const char* animation, bool loop, LumaEventFn fn, void* user);
```

Call it on the game thread. The layout's animation `animation` (its BRLAN, or a mod layout's named track set, 3.8) played on the whole screen from its first frame: once (`loop` false, then it stays on its last frame) or looping. With `fn`, the screen's `LUMA_UI_EVENT_ANIMATION_END` comes to fn(user, event) at the frame's start after its last frame (never for a loop), or `LUMA_E_CANCELLED` when it is stopped first. `LUMA_OK`; no animation of that name: `LUMA_E_NOT_FOUND`, `Ui.MissingAnimation` in the mod log; an ended screen: `LUMA_E_HANDLE` (reported); a null or empty name: `LUMA_E_ARGUMENT` (reported). Thread and taking out as open.

Events: `ANIMATION_END(status)`.

### `stop`

```lumascript
ui.stop(screen: ui.Screen)
```

```c
int32_t stop(const LumaMod* mod, LumaUiScreen screen);
```

Call it on the game thread. The playing animation stops where it is (its end event: `LUMA_E_CANCELLED`). `LUMA_OK`, also with none playing; an ended screen: `LUMA_E_HANDLE` (reported). Thread and taking out as open.

### `alive`

```lumascript
ui.alive(screen: ui.Screen) -> bool
```

```c
int32_t alive(const LumaMod* mod, LumaUiScreen screen, bool* out);
```

Needs `ui` 1.1 or later.

Call it on the game thread. Whether `screen` is still open: `*out` true until close, its scene's end (Star Select's) or the mod's end ended it (then false: open it again). `LUMA_OK`; a handle this run never gave: `LUMA_E_HANDLE` (reported); a null out: `LUMA_E_ARGUMENT` (reported). Thread and taking out as open.

### `set_scale`

```lumascript
ui.set_scale(pane: ui.Pane, x: f32, y: f32)
```

```c
int32_t set_scale(const LumaMod* mod, LumaUiPane pane, float x, float y);
```

Needs `ui` 1.1 or later.

Call it on the game thread. The pane drawn scaled by x across and y down about its own origin, with the panes under it (1 is the layout's own size; a meter's bar at 0.3 is three tenths of it; a negative one mirrors it), until it is set again or an animation that moves its scale plays. `LUMA_OK`; a number not finite or past 64 either way: `LUMA_E_ARGUMENT` (reported); an ended pane: `LUMA_E_HANDLE` (reported). Thread and taking out as open.

### `menu_rows`

```lumascript
ui.menu_rows(screen: ui.Screen, rows: list<ui.MenuRow>)
```

```c
int32_t menu_rows(const LumaMod* mod, LumaUiScreen screen, const LumaUiMenuRow* rows, uint32_t count);
```

Needs `ui` 1.2 or later.

Call it on the game thread. The screen's panes `rows` (count of them, top first, at most `LUMA_UI_MENU_ROWS_MOST`, each a pane of this screen and whether it can be taken) made a menu the player moves through and takes a row of as the game's own menus: up and down move the focus over the rows that are on, wrapping at the ends; the pointer (and touch, which is the pointer) on a row that is on focuses it; A takes the focused row, once a press. The focused row is drawn a tenth larger, a row that is off at half its alpha (the pane's own scale and alpha given back when the menu changes or the screen ends). A second call on the screen replaces the menu and keeps the focus on the same row when it is still on (else the first that is on). count 0 takes the menu away. One screen's menu moves at a time: the newest screen with one. `LUMA_OK`; an ended screen or a pane that is not one of the screen's: `LUMA_E_HANDLE` (reported); null rows with a count, or a count past the most: `LUMA_E_ARGUMENT` (reported). Thread and taking out as open.

### `menu_chosen`

```lumascript
ui.menu_chosen(screen: ui.Screen) -> i32
```

```c
int32_t menu_chosen(const LumaMod* mod, LumaUiScreen screen, int32_t* row);
```

Needs `ui` 1.2 or later.

Call it on the game thread. The row of the screen's menu taken at the last reading of the controls into *row (0 the top), -1 when none was: no press, a host menu open (Settings, the HOME menu), or no menu. The controls are read once a frame after the mods' frame handlers, and a row taken stays until the next reading, so the next frame's handlers see it. `LUMA_OK`; an ended screen: `LUMA_E_HANDLE` (reported); a null row: `LUMA_E_ARGUMENT` (reported). Thread and taking out as open.

### `set_position`

```lumascript
ui.set_position(pane: ui.Pane, x: f32, y: f32)
```

```c
int32_t set_position(const LumaMod* mod, LumaUiPane pane, float x, float y);
```

Needs `ui` 1.3 or later.

Call it on the game thread. The pane placed with its origin at x across and y up from its parent's origin, in layout units in the parent's space (the parent's scale and turn apply), with the panes under it: the layout's own place of the pane is replaced, not added to, so copies of one pane stand where the mod puts each. Kept until it is set again or an animation that moves the pane's place plays; such an animation places it every frame from then, stopped or ended too, until a play of another animation on the screen (set it again after that play). `LUMA_OK`; a number not finite or past 4096 either way: `LUMA_E_ARGUMENT` (reported); an ended pane: `LUMA_E_HANDLE` (reported). Thread and taking out as open.

### `share_rows`

```lumascript
ui.share_rows(rows: list<ui.MenuRow>)
```

```c
int32_t share_rows(const LumaMod* mod, const LumaUiMenuRow* rows, uint32_t count);
```

Needs `ui` 1.3 or later.

Call it on the game thread. The panes `rows` (count of them, at most `LUMA_UI_MENU_ROWS_MOST`, each a pane of any of this mod's open screens and whether it can be taken) join the game's own menu focus, beside the game's buttons, instead of covering it as menu_rows does: each frame each row that is on, shown (its screen and the pane with its parents) and drawn is offered at its center on screen; up, down, left and right move the one highlight to the nearest button or row that way, as between the game's buttons; the pointer (and touch) on a row that is on highlights it while the pointer leads. A (the game's own decide press) on the highlighted row takes it. The pad's presses stay the game's (nothing is taken from it), so the game's buttons keep working beside the rows; a row left over the HUD while the game plays takes the pad's directions into the ring, so share the rows of pause screens. The rows' look is the mod's: shared_focus says which row has the highlight. A second call replaces the mod's rows; count 0 takes them away. A row's screen ending ends the row (the highlight it had leaves at the next frame, to nothing until the next press). Nothing moves or is taken while menu_rows's menu covers the game's or a host menu is open. `LUMA_OK`; a pane that is not one of this mod's open screens': `LUMA_E_HANDLE` (reported); null rows with a count, or a count past the most: `LUMA_E_ARGUMENT` (reported). Thread and taking out as open.

### `shared_focus`

```lumascript
ui.shared_focus() -> (ui.Pane, ui.Pane)
```

```c
int32_t shared_focus(const LumaMod* mod, LumaUiPane* focused, LumaUiPane* chosen);
```

Needs `ui` 1.3 or later.

Call it on the game thread. The mod's shared row (share_rows) with the highlight at the last reading into *focused, and the row taken then into *chosen, each 0 when none. The reading is made once a frame after the mods' frame handlers, so the next frame's handlers see it, and a row taken stays until the next reading (as menu_chosen). `LUMA_OK`; a null focused or chosen: `LUMA_E_ARGUMENT` (reported). Thread and taking out as open.

### `play_pane`

```lumascript
ui.play_pane(screen: ui.Screen, pane: ui.Pane, animation: text, loop: bool, fn(e: ui.Event)?) -> bool
```

```c
int32_t play_pane(const LumaMod* mod, LumaUiScreen screen, LumaUiPane pane, const char* animation, bool loop, LumaEventFn fn, void* user);
```

Needs `ui` 1.3 or later.

Call it on the game thread. The layout's animation `animation` played from its first frame on the pane `pane` of `screen` and the panes under it only, as the game plays a button's own (its ButtonSelectIn, ButtonSelectOut): two buttons of one screen light one at a time. Once (`loop` false, then it stays on its last frame) or looping. With `fn`, `LUMA_UI_EVENT_ANIMATION_END` comes to fn(user, event) as play's does, its handle the pane; another play_pane on the pane, the screen's end or the mod's give `LUMA_E_CANCELLED`. On the screen's root pane it is the screen's play (each cancels the other). `LUMA_OK`; no animation of that name: `LUMA_E_NOT_FOUND`, `Ui.MissingAnimation` in the mod log; an ended screen or pane, or a pane not of that screen: `LUMA_E_HANDLE` (reported); a null or empty name: `LUMA_E_ARGUMENT` (reported). Thread and taking out as open.

Events: `ANIMATION_END(status)`.

### `panel_open`

```lumascript
ui.panel_open(corner: ui.Corner) -> ui.Panel
```

```c
int32_t panel_open(const LumaMod* mod, LumaUiCorner corner, LumaUiPanel* out);
```

Needs `ui` 1.4 or later.

Call it on the game thread. A corner panel in `corner`, empty and shown, drawn by Nebula in its own panel style (a rounded dark frame with a shadow, pill bars, keycaps) at the window's full resolution inside its safe area, over the HUD (and over Star Select), and hidden while Settings or the HOME menu is open. Panels of several mods in one corner stack toward the window's middle in the Mods list's order. It returns `LUMA_OK` and sets `*out`. A corner outside the enum, a null out: `LUMA_E_ARGUMENT` (reported); this mod already has a panel in that corner, or `LUMA_UI_PANELS_MOST` open: `LUMA_E_LIMIT` (reported). Off the game thread: `LUMA_E_THREAD` (reported).

### `panel_rows`

```lumascript
ui.panel_rows(panel: ui.Panel, rows: list<ui.PanelRow>)
```

```c
int32_t panel_rows(const LumaMod* mod, LumaUiPanel panel, const LumaUiPanelRow* rows, uint32_t count);
```

Needs `ui` 1.4 or later.

Call it on the game thread. The panel's rows, top first (count of them, at most `LUMA_UI_PANEL_ROWS_MOST`; 0 empties it), copied: shown from the next drawn frame until the next call. The panel's height follows its rows; its width is one for all. `LUMA_OK`; an ended panel: `LUMA_E_HANDLE` (reported); null rows with a count, a count past the most, a row's size below 1.4's, a kind outside the enum, a fill not finite, a label or value not UTF-8, a keys string not of the form above: `LUMA_E_ARGUMENT` (reported) (nothing changed).

### `panel_visible`

```lumascript
ui.panel_visible(panel: ui.Panel, on: bool)
```

```c
int32_t panel_visible(const LumaMod* mod, LumaUiPanel panel, bool on);
```

Needs `ui` 1.4 or later.

Call it on the game thread. The panel shown (`on` true) or hidden: a 120 ms fade, at once when called again within it. `LUMA_OK`; an ended panel: `LUMA_E_HANDLE` (reported).

### `panel_close`

```lumascript
ui.panel_close(panel: ui.Panel)
```

```c
int32_t panel_close(const LumaMod* mod, LumaUiPanel panel);
```

Needs `ui` 1.4 or later.

Call it on the game thread. The panel is no longer drawn; its handle ends. `LUMA_OK`; an ended panel: `LUMA_E_HANDLE` (reported).

### `set_title_badge`

```lumascript
ui.set_title_badge(suffix: text, colour: color)
```

```c
int32_t set_title_badge(const LumaMod* mod, const char* suffix, LumaColor colour);
```

Needs `ui` 1.4 or later.

Call it on the game thread. The title screen's version line reads "v&lt;Nebula's version&gt; &lt;suffix&gt;" in `colour` (0: the line's own color; else 0xRRGGBBAA), until the mod stops or calls again; "" takes its badge away. One badge shows at a time: the latest call of any mod; a mod's stop gives the line back to the badge before it. `LUMA_OK`; a null suffix, not UTF-8, a line break or control character, or past `LUMA_UI_BADGE_MOST` UTF-16 units: `LUMA_E_ARGUMENT` (reported).

### `toast`

```lumascript
ui.toast(title: text, body: text?, icon: draw.Texture?, seconds: f32)
```

```c
int32_t toast(const LumaMod* mod, const char* title, const char* body, LumaDrawTexture icon, float seconds);
```

Needs `ui` 1.5 or later.

Call it on the game thread. A banner that slides in at the screen's right, under the HUD's top row, over the title, the file select, the Observatory and every stage, for `seconds` (1 to 15) and then leaves by itself; it takes no input and pauses nothing. `body` (null: none) may also be ""; `icon` (0: none) is a texture of svc.draw. Toasts wait their turn: three show at once, and the mods that have some waiting take turns. One that would reach the counters at the bottom right waits for a banner above it to leave. `LUMA_OK`. A null or "" title, a text not UTF-8, seconds out of range or not finite: `LUMA_E_ARGUMENT` (reported); an icon that is no texture of the mod's: `LUMA_E_HANDLE` (reported); `LUMA_UI_TOASTS_MOST` of the mod's already waiting or showing: `LUMA_E_LIMIT`, not reported. Off the game thread: `LUMA_E_THREAD` (reported).

### `set_vanilla_hud_visible`

```lumascript
ui.set_vanilla_hud_visible(part: ui.HudPart, on: bool)
```

```c
int32_t set_vanilla_hud_visible(const LumaMod* mod, LumaUiHudPart part, bool on);
```

Needs `ui` 1.5 or later.

Call it on the game thread. Shows (`on` true) or hides one part of the game's own HUD (a `LumaUiHudPart`). A part stays hidden while any mod hides it; a mod's stop gives its parts back. The game keeps counting as before: only the drawing stops. `LUMA_OK`. A part outside the enum: `LUMA_E_ARGUMENT` (reported).

### `set_pane_texture`

```lumascript
ui.set_pane_texture(pane: ui.Pane, texture: draw.Texture?)
```

```c
int32_t set_pane_texture(const LumaMod* mod, LumaUiPane pane, LumaDrawTexture texture);
```

Needs `ui` 1.5 or later.

Call it on the game thread. Shows `texture` (0: the layout's own picture back; else a texture of svc.draw: a picture of the mod's, a draw.view, a Mii's face) in the picture pane `pane`, in place of the layout's picture, stretched to the pane. Closing the screen puts the layout's picture back too. The texture is kept while the pane shows it, even once the mod frees it. `LUMA_OK`; an ended pane: `LUMA_E_HANDLE` (reported); a pane that is not a picture, or a texture that is none of the mod's: `LUMA_E_ARGUMENT` (reported).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
