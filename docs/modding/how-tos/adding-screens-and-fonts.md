---
title: Adding screens and fonts
shortTitle: Add screens and fonts
intro: Build custom HUD screens such as timers and counters, patch existing game screens, bundle TrueType or OpenType fonts, and control layouts from code.
contentType: how-tos
---

## About screens in a mod

In-game UI screens—such as the coin counter, star counter, and pause menu—are layouts composed of animated image and text panes. You author custom layouts in JSON, and Nebula cooks them into the game's native layout format so they render and scale for widescreen displays identically to base game UI.

A mod can:

* Create custom screens and open or animate them from code.
* Patch base game screens by pane name to move, hide, resize, recolor, or rewrite text.
* Bundle custom TrueType or OpenType fonts.

## Prerequisites

* LumaLink and an installed copy of Nebula. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* An existing mod folder. For more information, see [Creating a mod](creating-a-mod.md).

## Adding a screen

Place a `.layout.json` file inside a `LayoutData` archive directory, with any PNG images stored in its `timg/` subdirectory:

```text
layers/base/files/LayoutData/Timer.arc/Timer.layout.json
layers/base/files/LayoutData/Timer.arc/timg/Clock.png
```

Example `Timer.layout.json`:

```json
{
  "panes": [
    { "name": "Timer", "type": "pane", "position": [220, 180], "widen": true, "children": [
      { "name": "Clock", "type": "picture", "texture": "Clock", "size": [32, 32], "anchor": "right" },
      { "name": "Time", "type": "text", "size": [160, 32], "text": "0:00.00", "length": 16,
        "font": "NumberFont", "font_size": 28, "place": "left", "colour": "ffffffff" }
    ]}
  ]
}
```

The default layout canvas is `608 × 456` units, centered at `(0, 0)` with `+X` pointing right and `+Y` pointing up. To override the canvas dimensions, set `"size": [WIDTH, HEIGHT]` at the root of the JSON file.

### Panes

Every pane requires a unique `name` (1 to 16 letters, digits, or `_`) and a `type`:

| Type | Description |
|---|---|
| `pane` | Invisible container that groups and transforms its `children` together |
| `picture` | Displays a texture, a solid color, or a 4-corner gradient |
| `text` | Renders text using a game or custom font |
| `window` | 9-slice frame that stretches without distorting its corners |
| `bounding` | Invisible hit-test region for pointer and touch input |

Common properties available on all pane types:

| Field | Description | Default |
|---|---|---|
| `position` | `[x, y]` offset of the pane's anchor relative to its parent | `[0, 0]` |
| `size` | `[width, height]` (required for all types except `pane`) | None |
| `anchor` | Origin point on the pane: `top_left`, `top`, `top_right`, `left`, `center`, `right`, `bottom_left`, `bottom`, or `bottom_right` | `center` |
| `scale` | Uniform float or `[x, y]` scale pair | `1` |
| `rotation` | Z-axis angle in degrees, or `[x, y, z]` Euler angles | `0` |
| `alpha` | Opacity from `0` (transparent) to `255` (opaque) | `255` |
| `alpha_to_children` | Multiplies child pane opacity by this pane's `alpha` | `true` |
| `visible` | Initial visibility | `true` |
| `widen` | Shifts the pane outward toward widescreen edges, matching base HUD counters | `false` |
| `children` | Array of nested child panes | None |

### Pictures

A `picture` pane's `texture` references a PNG file in the archive's `timg/` folder without the `.png` extension. Use `colour` (`rrggbbaa`) to tint the image uniformly, or `corners` with an array of four `rrggbbaa` colors (`[top_left, top_right, bottom_left, bottom_right]`) for a gradient. If `texture` is omitted, the pane renders the solid color or gradient directly.

### Text

| Field | Description | Default |
|---|---|---|
| `text` | Initial UTF-8 string (`\n` inserts a line break) | Empty |
| `length` | Maximum character capacity (`1`–`255`); runtime updates truncate at this limit | `255` |
| `font` | Base game font (`MessageFont26`, `NumberFont`, `MenuFont64`, `PictureFont`, `CinemaFont26`) or custom font path (see [Adding a font](#adding-a-font)) | `MessageFont26` |
| `font_size` | Uniform size or `[width, height]` | `26` |
| `place` | Text block placement within the pane (same values as `anchor`) | `center` |
| `align` | Line justification: `as_place`, `left`, `center`, or `right` | `as_place` |
| `colour` / `colours` | Single `rrggbbaa` color or `[top, bottom]` vertical gradient | White |
| `char_space`, `line_space` | Additional tracking between characters and leading between lines | `0` |

> [!WARNING]
> Initial `text` in a `.layout.json` file must fit inside its pane bounds at the configured `font_size`. Overflowing text fails `lumalink check` with the offending line and available space.

### Windows

A `window` pane specifies its frame texture in `frame`. Use `inflation` (`[left, right, top, bottom]`) to expand the interior fill beyond the pane bounds, and `colour` or `corners` to tint the interior.

### Groups

Define named pane sets in `groups` to reference multiple panes from code:

```json
"groups": [ { "name": "Counter", "panes": ["Clock", "Time"] } ]
```

## Animating a screen

Define keyframe animations under `animations` at 60 frames per second:

```json
"animations": [
  { "name": "In", "frames": 20, "loop": false, "tracks": [
    { "pane": "Timer", "what": "alpha", "keys": [[0, 0], [20, 255]] },
    { "pane": "Timer", "what": "position_y", "keys": [[0, -40], [20, 0]] }
  ]}
]
```

Each track animates one property on a single pane:

| `what` | Animated property |
|---|---|
| `position_x`, `position_y`, `position_z` | Position coordinates |
| `rotation_x`, `rotation_y`, `rotation_z` | Rotation angles in degrees |
| `scale_x`, `scale_y` | Scale axes |
| `width`, `height` | Pane dimensions |
| `alpha` | Opacity (`0`–`255`) |
| `colour` | Tint color |
| `visible` | Visibility (`0` or `1`) |

Write keyframes as `[frame, value]` or `[frame, value, slope]`. When slopes are omitted, Nebula interpolates smoothly between keys.

## Showing a screen from code

Use the `svc.ui` service to open layouts, update panes, and trigger animations. No special permissions are required.

```lumascript
use svc.ui

on stage "EggStarGalaxy" {
    guard let screen = ui.open("Timer", ui.Layer.Hud) else {
        return
    }
    if let time = ui.pane(screen, "Time") {
        ui.set_text(time, "1:23.45")
    }
    ui.play(screen, "In", false, none)
}
```

Core UI operations:

* `ui.open(layout, layer)` opens `LayoutData/LAYOUT.arc` from your mod or the base game. `ui.Layer.Hud` draws in the HUD layer and freezes under the pause menu; `ui.Layer.Pause` remains active over the pause menu.
* `ui.pane(screen, name)` looks up a pane handle for updates via `ui.set_text`, `ui.set_visible`, `ui.set_position`, and `ui.set_scale`.
* `ui.play(screen, animation, loop, function)` plays a named layout animation and optionally invokes a callback when it completes.
* `ui.show(screen, false)` hides a screen without closing it; `ui.close(screen)` destroys it.

Screens can only be opened while a stage is active. Nebula closes all screens opened by your mod automatically when the stage unloads or the mod stops.

> [!TIP]
> For higher-level HUD counters, menus, and dialog boxes, see [About LumaKit](../concepts/lumakit.md).

## Changing a game screen

To modify a base game layout without replacing the entire archive, write a pane patch. Because patches specify only changed panes and properties, multiple mods can safely modify different panes on the same screen.

1. Extract the target layout archive (for example, the coin counter):

   ```shell
   lumalink extract LayoutData/CoinCounter.arc --output game-files
   ```

   LumaLink writes `blyt/coincounter.brlyt.json` next to the extracted layout, listing every pane name and patchable property with its base game values.

1. Create a patch file in `patches/` at the layout's path with `.json` appended:

   ```text
   layers/base/patches/LayoutData/CoinCounter.arc/blyt/coincounter.brlyt.json
   ```

1. Include only the panes and properties you want to override:

   ```json
   {
     "patch": 1,
     "panes": {
       "CoinCounter": { "position": [276, -120] },
       "PicCoin": { "visible": false },
       "TxtNumber": { "colors": ["ffd040ff", "ffa020ff"] }
     }
   }
   ```

1. Validate the patch against the game layout:

   ```shell
   lumalink check my-mod
   ```

   LumaLink tests applying the patch and reports any nonexistent pane names or invalid property values.

Patchable properties by pane type:

* **All panes:** `position`, `size`, `scale`, `rotation`, `alpha`, `visible`
* **Text panes:** `text` (must not exceed the base pane's character capacity), `colour` or `colours`
* **Picture panes:** `colour` or `corners`

When multiple mods patch the same screen, each property resolves from the highest-priority mod in the load order that sets it.

## Adding a font

Bundle a TrueType or OpenType font in `assets/` alongside a `.font.json` descriptor:

```text
layers/base/assets/fonts/Title.ttf
layers/base/assets/fonts/Title.font.json
```

Example `Title.font.json`:

```json
{ "file": "Title.ttf", "size": 48, "glyphs": { "chars": "★♥" }, "fallback": "MessageFont26" }
```

| Field | Description | Default |
|---|---|---|
| `file` | Font filename in the same directory (`.ttf`, `.otf`, `.ttc`, or `.otc`) | Required |
| `size` | Rasterization detail from `8` to `96` pixels (text scales sharply on screen) | `48` |
| `glyphs` | Extra characters beyond basic Latin, punctuation, and the euro sign: `chars` string, `ranges` array of `["U+0400", "U+04FF"]` pairs, or `"all": true` | Latin |
| `fallback` | Base game font used for characters missing from your font | `MessageFont26` |

Reference a custom font in a text pane using `Luma/MOD-ID/PATH` (relative to `assets/`, without `.font.json`):

```json
{ "name": "Title", "type": "text", "size": [400, 60], "text": "Gold Rush", "font": "Luma/my-mod/fonts/Title" }
```

Kerning metrics are read from the font file automatically. If any requested glyphs are missing from the font, `lumalink check` logs a note and Nebula falls back to the configured `fallback` font at runtime.

## Troubleshooting

| Error or note | Resolution |
|---|---|
| `A layout goes in an archive` | Place `.layout.json` inside `LayoutData/NAME.arc/`. |
| `The texture NAME is not in the archive` | Add `timg/NAME.png` inside the same layout archive directory. |
| `... names the pane "NAME", which the layout does not have` | Check the exact pane name in the extracted `.brlyt.json`. |
| `The text is longer, wider or taller than its pane` | Increase the pane `size`, reduce `font_size`, or shorten the initial `text`. |
| `The font has no glyph for some characters` | Informational note: the fallback font renders those glyphs. Switch to a font containing them if needed. |

At runtime, opening a layout that does not exist logs `Ui.MissingLayout` in the mod log. For more information, see [Reading the mod log](reading-the-mod-log.md).

## Further reading

* [Changing Nebula's text](changing-nebulas-text.md)
* [About LumaKit](../concepts/lumakit.md)
* [Services](../concepts/services.md)
