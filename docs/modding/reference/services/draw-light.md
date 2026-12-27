---
title: draw.light service
shortTitle: draw-light
intro: Add lights to the scene.
contentType: reference
---

## About the draw.light service

The `draw.light` service adds your mod's own lights to the world. A light has a place, a color and an intensity in candela. From 1.1 a light can be a spotlight with a direction and a cone, and your mod can replace the scene's sun and fog while it runs.

The cone and the sun change the raster picture: with ray tracing on, a spotlight shines all round, and the sun and the sky are the tracer's own. Without ray tracing, your lights reach what the game's own lamps light, such as the player, and not the stage's ground and walls, so a cone shows only faintly there. The fog is drawn over the finished 3-D picture, so it shows with or without ray tracing. The `LUMA_DRAW_LIGHT_CASTS` flag adds no shadows without ray tracing, because the game's lamps cast none.

Your lights join the game's own light set, the way a Luma's glow or a fireball's light does. A light fades in over half a second when you add it and fades out when you remove it. It lasts until you remove it or your mod stops, in whatever scene is running, and lights nothing while the game loads a scene. Places are in the game's world units (centimeters). A color is 0 to 1 per channel, in sRGB, as the game's own lights give it.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `draw.light` | 1.1 | None | `LUMA_SERVICE(slot, "draw.light", "1.1")` | `use svc.draw.light` |

The header is `native/include/luma_draw_light.h`. In LumaScript, a service is called by the last part of its name, such as `light.` for `draw.light`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Example

A spotlight over the player, a low sun and a near fog (draw.light 1.1).

```lumascript
// A spotlight straight down over the player, a low orange sun and a near fog.
use svc.draw.light

var done = false

on frame {
    guard holds("player"), not done, let p = MR::getPlayerPos() else {
        return
    }
    done = true
    light.add(light.Desc {
        position: vec3(p.x, p.y + 600.0, p.z), colour: vec3(1.0, 1.0, 1.0), candela: 400.0, radius: 0.0, flags: 0,
        direction: vec3(0.0, -1.0, 0.0), cone: 25.0
    })
    light.set_sun(light.Sun { direction: vec3(1.0, -0.3, 0.0), colour: vec3(1.0, 0.6, 0.3), ambient: vec3(0.2, 0.2, 0.3) })
    light.set_fog(light.Fog { begin: 500.0, full: 8000.0, colour: vec3(0.6, 0.7, 0.9) })
}
```

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_DRAW_LIGHTS_MOST` | `16` | Lights one mod has at once, and all mods together. |
| `LUMA_DRAW_LIGHTS_ALL_MOST` | `256` | Lights all mods have at once, together. |
| `LUMA_DRAW_LIGHT_CANDELA_MOST` | `5000.0f` | A light's intensity, candela: above 0, at most this (a bright lamp at 1 m; the sun is no draw.light). |
| `LUMA_DRAW_LIGHT_RADIUS_DEFAULT` | `25.0f` | A light's body, world units: 0 takes `LUMA_DRAW_LIGHT_RADIUS_DEFAULT`; else from LEAST to MOST. |
| `LUMA_DRAW_LIGHT_RADIUS_LEAST` | `5.0f` | A light's body, world units: the least. |
| `LUMA_DRAW_LIGHT_RADIUS_MOST` | `400.0f` | A light's body, world units: the most. |
| `LUMA_DRAW_LIGHT_FAR` | `10000000.0f` | A light's center: each coordinate within this of the world's origin (the game's worlds lie well inside it). |
| `LUMA_DRAW_LIGHT_CONE_LEAST` | `1.0f` | Needs service version 1.1 or later. A spotlight's cone, degrees from its axis to its edge: 0 (all round), else from LEAST to MOST. |
| `LUMA_DRAW_LIGHT_CONE_MOST` | `89.0f` | Needs service version 1.1 or later. A spotlight's cone, degrees from its axis to its edge: 0 (all round), else from LEAST to MOST. |
| `LUMA_DRAW_LIGHT_FOG_FAR` | `10000000.0f` | Needs service version 1.1 or later. Fog's distances from the eye along the view, world units: 0 &lt;= start &lt; end &lt;= this. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaDrawLight` | `typedef LumaHandle LumaDrawLight;` | A light: owned by the mod until remove or its end. |

## Enumerations

### `LUMA_DRAW_LIGHT_CASTS`

`LumaDrawLightDesc`.flags.

| Name | Description |
|---|---|
| `LUMA_DRAW_LIGHT_CASTS = 1u << 0` | Asks for the lamp's shadows. The game's lamps cast none, so without ray tracing it changes nothing; with ray tracing the tracer decides a lamp's shadows itself. |

## Structures

### `LumaDrawLightDesc`

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaDrawLightDesc)` as the mod was built. |
| `float position[3]` | Its center in the world: each within `LUMA_DRAW_LIGHT_FAR`. |
| `float colour[3]` | 0 to 1 each (sRGB, as the game's lights); all 0 is dark. |
| `float candela` | Its intensity: above 0, at most `LUMA_DRAW_LIGHT_CANDELA_MOST`. |
| `float radius` | Its body's radius: 0 for the default, else LEAST to MOST. Kept for a renderer that draws a lamp's body; the game's lamps are points, so today it changes nothing. |
| `uint32_t flags` | `LUMA_DRAW_LIGHT_`*. |
| `float direction[3]` | 1.1, read when `size` covers them. a spotlight's axis, the way it shines, in the world: any length above 0. |
| `float cone` | Degrees from the axis to the edge: 0 for a light all round (direction then unread), else CONE_LEAST to CONE_MOST. Brightest on the axis, dark from the edge out. Surfaces the game lights with distance falloff show it (the player, not the ground of the stage); with ray tracing the light shines all round. |

### `LumaDrawSun`

Needs service version 1.1 or later. The sun while set_sun holds: the first directional light of everything the game lights as it lights actors and the map's models.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaDrawSun)`. |
| `float direction[3]` | The way its light travels, in the world: any length above 0. |
| `float colour[3]` | 0 to 1 each (sRGB, as the game's lights). |
| `float ambient[3]` | 0 to 1 each: the light on every side of those surfaces. |

### `LumaDrawFog`

Needs service version 1.1 or later. The fog while set_fog holds, over the whole 3-D picture.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaDrawFog)`. |
| `float begin` | Where it begins, units from the eye: 0 or more. |
| `float full` | Where it is wholly the fog's color: past begin, at most `LUMA_DRAW_LIGHT_FOG_FAR`. |
| `float colour[3]` | 0 to 1 each. |

## `draw.light` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `add`

```lumascript
light.add(desc: light.Desc) -> light.Light
```

```c
int32_t add(const LumaMod* mod, const LumaDrawLightDesc* desc, LumaDrawLight* out);
```

Call it on the game thread. A light as `desc` says, lit from the next frame the game draws. It returns `LUMA_OK` and sets `*out`. A null desc or out, a value outside its range or not finite (the argument named: position, color, candela, radius, flags: a bit this version does not know): `LUMA_E_ARGUMENT` (reported); a desc's size under `sizeof(LumaDrawLightDesc)` 1.0: `LUMA_E_ARGUMENT`, `Service.StructSize` in the mod log (a larger one, a later version's, is read up to 1.0's fields); `LUMA_DRAW_LIGHTS_MOST` of the mod's, or `LUMA_DRAW_LIGHTS_ALL_MOST` of all mods': `LUMA_E_LIMIT` (reported). Off the game thread: `LUMA_E_THREAD` (reported); while the game takes the mod out: `LUMA_E_CANCELLED`.

### `move`

```lumascript
light.move(light: light.Light, position: vec3)
```

```c
int32_t move(const LumaMod* mod, LumaDrawLight light, const float position[3]);
```

Call it on the game thread. The light's center to `position` (3 floats, each within `LUMA_DRAW_LIGHT_FAR`), from the next frame drawn. `LUMA_OK`; an ended light or another mod's: `LUMA_E_HANDLE` (reported); null, not finite or farther: `LUMA_E_ARGUMENT` (reported). Thread and taking out as add.

### `set`

```lumascript
light.set(light: light.Light, desc: light.Desc)
```

```c
int32_t set(const LumaMod* mod, LumaDrawLight light, const LumaDrawLightDesc* desc);
```

Call it on the game thread. Everything of the light as `desc` says (its handle stays). `LUMA_OK`; answers as add, and as move for the handle.

### `remove`

```lumascript
light.remove(light: light.Light)
```

```c
int32_t remove(const LumaMod* mod, LumaDrawLight light);
```

Call it on the game thread. The light is gone from the next frame drawn (the game's lamp fades out from it as from any lamp that goes). `LUMA_OK`; an ended light or another mod's: `LUMA_E_HANDLE` (reported). Thread and taking out as add.

### `set_sun`

```lumascript
light.set_sun(sun: light.Sun?)
```

```c
int32_t set_sun(const LumaMod* mod, const LumaDrawSun* sun);
```

Needs `draw.light` 1.1 or later.

Call it on the game thread. The scene's sun is `sun` (null: the mod's given back) from the next frame drawn. Of several mods the one highest in the Mods list wins. It stays across scenes until given back or the mod's end. `LUMA_OK`; a value outside its range or not finite (the argument named: direction, color, ambient), a size under `sizeof(LumaDrawSun)`: `LUMA_E_ARGUMENT` (reported). Ray tracing's sun and sky are not changed.

### `set_fog`

```lumascript
light.set_fog(fog: light.Fog?) -> bool
```

```c
int32_t set_fog(const LumaMod* mod, const LumaDrawFog* fog);
```

Needs `draw.light` 1.1 or later.

Call it on the game thread. The 3-D picture is fogged with `fog` (null: the mod's given back) from the next frame drawn: each point by its distance from the eye, the sky (the farthest) included, over the scene's own fog. The game's HUD, menus and screens drawn over the picture keep their colors. `LUMA_OK`; a renderer that builds no post programs: `LUMA_E_ABSENT`. Mods, scenes and errors as set_sun (named: begin, full, color).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
