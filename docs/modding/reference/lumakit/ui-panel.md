---
title: kit.ui.panel
shortTitle: ui.panel
intro: "Panels in a corner of the screen in Nebula's own style: a title, values, bars, separators, key hints and text lines, shown over the HUD."
contentType: reference
---

## About kit.ui.panel

The `kit.ui.panel` module of LumaKit gives you panels in a corner of the screen in Nebula's own style: a title, values, bars, separators, key hints and text lines, shown over the HUD.

To use the module, add `lumakit` to the `needs` of your mod's `luma.json` and write:

```lumascript
use kit.ui.panel
```

### How the module works

Nebula's own corner panels (ui 1.4): a rounded dark frame in a corner of the window, inside its safe area and over the HUD, drawn by the game at the window's full resolution and hidden while Settings or the HOME menu is open. A panel's rows are a title (with an accent value at its right), values, bars, thin lines, key hints (drawn as keycaps on a keyboard, as the pad's buttons on a pad) and plain lines. Its height follows them; its width never changes. Each corner shows one panel at a time: the newest one shown there. When it is hidden, closed or its mod stops, the one before it shows again. A mod that wants its own frame beside the others' opens it with svc.ui itself (ui.panel_open): the game stacks the panels of several mods in one corner.

The module's source is `lumakit/source/ui/panel.lum`.

### How wide a panel is

Every corner panel has the same steady width, 285 units or 32% of the screen's width, whichever is less, so it never shifts as its rows change. A row that is wider is fitted inside the frame: a text is narrowed to 60% of its width at most, then cut short with an ellipsis; a value keeps up to half the panel; keycaps narrow in the same way, and a keycap that still doesn't fit isn't drawn. Nothing is drawn outside the frame. To show a whole text, keep it short or split it over two `line` rows.

## Declarations

| Name | Kind | Description |
|---|---|---|
| [`Corner`](#corner) | Enum |  |
| [`Row`](#row) | Struct | One row. Make rows with title(), value(), bar(), separator(), keys() and line(). |
| [`title`](#title) | Function | The panel's title, with an accent value at its right ("" for none). |
| [`value`](#value) | Function | A label at the left and its value at the right. |
| [`bar`](#bar) | Function | A label and a bar filled from 0 to 1 (outside that, the nearest end), with a value at its right ("" for none). |
| [`separator`](#separator) | Function | A thin line between groups of rows. |
| [`keys`](#keys) | Function | Keys and what they do: `keys` as "key:f5", "key:w", "mouse:middle", or "action:<option key>" for one of the mod's own key options, drawn as the player bound it (the kit names the mod for the game: "action:<mod id>/<option key>"). |
| [`line`](#line) | Function | One line of plain text. |
| [`Panel`](#panel) | Struct | A panel's handle. Its functions are also module functions (`panel.set_rows(p, rows)`). |
| [`open`](#open) | Function | A panel in `corner` with `rows`, shown: it is the corner's newest, so it shows over any other there. |
| [`set_rows`](#set_rows) | Function | The panel's rows, top first, from the next frame. |
| [`show`](#show) | Function | The panel shown or hidden; hidden, the corner's panel before it shows (or none). |
| [`close`](#close) | Function |  |
| [`alive`](#alive) | Function | Whether the panel is still open (not closed, its mod running). |

### `Corner`

```lumascript
pub enum Corner { TopLeft, TopRight, BottomLeft, BottomRight }
```

### `Row`

```lumascript
pub struct Row {
    kind: ui.RowKind
    label: text = ""
    value: text = ""
    fill: f32 = 0.0
    // color(0.0, 0.0, 0.0, 0.0): the panel's own (gold for a title's value, cyan for a bar).
    accent: color = color(0.0, 0.0, 0.0, 0.0)
    keys: text = ""
}
```

One row. Make rows with title(), value(), bar(), separator(), keys() and line().

### `title`

```lumascript
pub fn title(label: text, value: text = "", accent: color = color(0.0, 0.0, 0.0, 0.0)) -> Row
```

The panel's title, with an accent value at its right ("" for none).

### `value`

```lumascript
pub fn value(label: text, value: text) -> Row
```

A label at the left and its value at the right.

### `bar`

```lumascript
pub fn bar(label: text, fill: f32, value: text = "", accent: color = color(0.0, 0.0, 0.0, 0.0)) -> Row
```

A label and a bar filled from 0 to 1 (outside that, the nearest end), with a value at its right ("" for none).

### `separator`

```lumascript
pub fn separator() -> Row
```

A thin line between groups of rows.

### `keys`

```lumascript
pub fn keys(keys: list<text>, hint: text) -> Row
```

Keys and what they do: `keys` as "key:f5", "key:w", "mouse:middle", or "action:<option key>" for one of the mod's own key options, drawn as the player bound it (the kit names the mod for the game: "action:<mod id>/<option key>").

### `line`

```lumascript
pub fn line(t: text) -> Row
```

One line of plain text.

### `Panel`

```lumascript
pub struct Panel {
    id: u64
    fn set_rows(self, rows: list<Row>) { set_rows(self, rows) }
    fn show(self, shown: bool) { show(self, shown) }
    fn close(self) { close(self) }
    fn alive(self) -> bool { return alive(self) }
}
```

A panel's handle. Its functions are also module functions (`panel.set_rows(p, rows)`).

### `open`

```lumascript
pub fn open(corner: Corner, rows: list<Row> = []) -> Panel
```

A panel in `corner` with `rows`, shown: it is the corner's newest, so it shows over any other there.

### `set_rows`

```lumascript
pub fn set_rows(p: Panel, rows: list<Row>)
```

The panel's rows, top first, from the next frame.

### `show`

```lumascript
pub fn show(p: Panel, shown: bool)
```

The panel shown or hidden; hidden, the corner's panel before it shows (or none).

### `close`

```lumascript
pub fn close(p: Panel)
```

### `alive`

```lumascript
pub fn alive(p: Panel) -> bool
```

Whether the panel is still open (not closed, its mod running).

## Further reading

* [LumaKit reference](index.md)
* [About LumaKit](../../concepts/lumakit.md)
