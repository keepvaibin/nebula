---
title: draw.inst service
shortTitle: draw-inst
intro: Change how one actor's model draws, without changing other actors of the same model.
contentType: reference
---

## About the draw.inst service

The `draw.inst` service puts overrides on one actor's drawn model: a color over every material, one material's color, a picture on a map (1.1), a hidden part, or a scale. Other actors of the same model draw as the game made them.

An override applies only to the actor's own model, not to models attached to it ([content.model](content-model.md) has its own calls for those). On Mario and Luigi it is on whichever model is drawn: a power-up that changes their model keeps the change, and so does going back. A material or a part the other model does not have is left as the game made it. Their hands and face are models of their own: the color and the scale go to them too, and hiding `HandL`, `HandR` or `Face0` (or a part that holds one) hides that hand or the face. Their materials take their color from the light they stand in, so the color is put on that light, and `set_material_param`'s `material0` and `ambient0` do not show on their body. It is applied each frame after the game animates the model and before the model is drawn. It lasts until you release it, your mod stops, the actor dies or its scene ends; then the model draws as the game made it.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `draw.inst` | 1.1 | None | `LUMA_SERVICE(slot, "draw.inst", "1.1")` | `use svc.draw.inst` |

The header is `native/include/luma_draw_inst.h`. In LumaScript, a service is called by the last part of its name, such as `inst.` for `draw.inst`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Example

The player's model reads a picture of the mod's on the base map of its materials (draw.inst 1.1).

```lumascript
// The player's own model reads a red picture on the base map of every material.
use svc.draw
use svc.draw.inst

var done = false

on frame {
    guard holds("player"), not done else {
        return
    }
    guard let who = MR::getPlayerDemoActor() else {
        return
    }
    var red: bytes = b"\xFF\x20\x20\xFF"
    if let picture = draw.texture_from_pixels(1, 1, red, 0) {
        let mine = inst.of(who)
        inst.set_texture(mine, none, 0, picture)
        done = true
    }
}
```

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_DRAW_INSTS_MOST` | `64` | Overrides one mod has at once, and all mods together. One actor has at most one of each mod. |
| `LUMA_DRAW_INSTS_ALL_MOST` | `512` | Overrides all mods have at once, together. |
| `LUMA_DRAW_INST_TEXTURES_MOST` | `8` | 1.1. Textures one override holds on maps at once. |
| `LUMA_DRAW_INST_SCALE_MOST` | `100.0f` | A scale's component: above 0, at most this. |
| `LUMA_DRAW_INST_PARAM_MATERIAL0` | `"material0"` | `set_material_param`'s names: a material's colors as its data has them (GX's): the material and ambient colors of channels 0 and 1, the four constant colors (0 to 1 each, RGBA), and the four color registers (-4 to 4 each). |
| `LUMA_DRAW_INST_PARAM_MATERIAL1` | `"material1"` | A `set_material_param` name: the material color of channel 1. |
| `LUMA_DRAW_INST_PARAM_AMBIENT0` | `"ambient0"` | A `set_material_param` name: the ambient color of channel 0. |
| `LUMA_DRAW_INST_PARAM_AMBIENT1` | `"ambient1"` | A `set_material_param` name: the ambient color of channel 1. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaDrawInst` | `typedef LumaHandle LumaDrawInst;` | An override of one actor's model: owned by the mod until release or its end. |

## `draw.inst` functions

"constant0" .. "constant3", "register0" .. "register3" alike.

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `of`

```lumascript
inst.of(actor: LiveActor) -> inst.Inst
```

```c
int32_t of(const LumaMod* mod, LumaActor actor, LumaDrawInst* out);
```

Call it on the game thread. The override of `actor`'s model for this mod: a new one, or the one the mod has on it already (the same handle). Nothing changes until a set_ call. It returns `LUMA_OK` and sets `*out`. A null, dead or non-actor `actor`, one with no model, a null out: `LUMA_E_ARGUMENT` (reported); `LUMA_DRAW_INSTS_MOST` of the mod's or ALL_MOST of all: `LUMA_E_LIMIT` (reported). Off the game thread: `LUMA_E_THREAD`; while the game takes the mod out: `LUMA_E_CANCELLED`.

### `set_colour`

```lumascript
inst.set_colour(inst: inst.Inst, colour: color)
```

```c
int32_t set_colour(const LumaMod* mod, LumaDrawInst inst, LumaColor colour);
```

Call it on the game thread. Every material's colors times `colour` (0xRRGGBBAA; 0xFFFFFFFF: as the game draws them): the material and ambient colors of both channels, the constant colors and the color registers, alpha with them. `LUMA_OK`; an ended override or another mod's: `LUMA_E_HANDLE` (reported). Thread and taking out as of.

### `set_material_param`

```lumascript
inst.set_material_param(inst: inst.Inst, material: text?, name: text, value: vec4) -> bool
```

```c
int32_t set_material_param(const LumaMod* mod, LumaDrawInst inst, const char* material, const char* name, const float value[4]);
```

Call it on the game thread. The color `name` (`LUMA_DRAW_INST_PARAM_`*) of the material named `material` (the model data's name; null: every material) set to `value` (4 floats, RGBA), in place of the game's, from the next frame; set_colour multiplies over it. A name not of the list, a value out of its range or not finite: `LUMA_E_ARGUMENT` (reported); no material of that name: `LUMA_E_NOT_FOUND` (reported). Handle as set_colour.

### `set_texture`

```lumascript
inst.set_texture(inst: inst.Inst, material: text?, map: u32, texture: draw.Texture) -> bool
```

```c
int32_t set_texture(const LumaMod* mod, LumaDrawInst inst, const char* material, uint32_t map, LumaDrawTexture texture);
```

Call it on the game thread. From 1.1 (the slot is 1.0's, which answered `LUMA_E_ABSENT`): the material named `material` (null: every material that reads the map) reads `texture` (a texture of the draw service that is this mod's; a draw.view picture too) in map `map`, 0 to 7 (0: the base color of most materials), on this actor's model only; texture 0: the game's own again for that material and map. A clip that moves that map's picture wins while it plays another. The override keeps the texture alive, also past draw.texture_free, and lets it go at its end. With several overrides of one model the newest override's holds. `LUMA_OK`. No material of that name, or none that reads the map: `LUMA_E_NOT_FOUND` (reported); a map above 7: `LUMA_E_ARGUMENT` (reported); a texture that is not the mod's: `LUMA_E_HANDLE` (reported); `LUMA_DRAW_INST_TEXTURES_MOST` held: `LUMA_E_LIMIT` (reported). In 1.0's game: `LUMA_E_ABSENT`.

### `set_visible`

```lumascript
inst.set_visible(inst: inst.Inst, part: text, on: i32) -> bool
```

```c
int32_t set_visible(const LumaMod* mod, LumaDrawInst inst, const char* part, int32_t on);
```

Call it on the game thread. The joint named `part` and every joint under it shown (`on` 1) or hidden (0); null `part`: the whole model. Hidden by the mod is hidden whatever the game shows; shown gives the game its own choice back. No joint of that name: `LUMA_E_NOT_FOUND` (reported). Handle as set_colour.

### `set_scale`

```lumascript
inst.set_scale(inst: inst.Inst, scale: vec3)
```

```c
int32_t set_scale(const LumaMod* mod, LumaDrawInst inst, const float scale[3]);
```

Call it on the game thread. The drawn model scaled by `scale` (3 floats, x y z of the actor's own axes, above 0 and at most `LUMA_DRAW_INST_SCALE_MOST`) about the actor's base, after the game's own scale; 1, 1, 1: as the game. Only the picture: the actor's collision and logic stay the game's. Out of range: `LUMA_E_ARGUMENT` (reported). Handle as set_colour.

### `release`

```lumascript
inst.release(inst: inst.Inst)
```

```c
int32_t release(const LumaMod* mod, LumaDrawInst inst);
```

Call it on the game thread. The override ended: the model draws as the game made it from the next frame. `LUMA_OK`; an ended override or another mod's: `LUMA_E_HANDLE` (reported).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
