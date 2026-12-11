---
title: kit.debug
shortTitle: debug
intro: "What the game holds, read for tools: the scene's actors, the actor under the pointer, collision and gravity near a point, and wire shapes drawn in the world for a frame."
contentType: reference
---

## About kit.debug

The `kit.debug` module of LumaKit gives you what the game holds, read for tools: the scene's actors, the actor under the pointer, collision and gravity near a point, and wire shapes drawn in the world for a frame.

To use the module, add `lumakit` to the `needs` of your mod's `luma.json` and write:

```lumascript
use kit.debug
```

### How the module works

What the game holds, read for tools (svc.inspect 1.0): the scene's actors, the actor a ray meets or the pointer points at, collision triangles and gravity fields near a point; and wire shapes drawn in the world for one frame (lines, spheres, boxes, arrows, triangles) over svc.draw's line3, at the point after the world (draw.Point.WorldAfter), depth tested. Reading needs no permission; outside a stage (the title, the file select, a loading screen) the reads give nothing. A shape asked for in a frame is drawn in that frame only: call it each frame from `on frame` to keep it. Shapes of a mod that stopped are drawn no more.

The module's source is `lumakit/source/debug.lum`.

## Declarations

| Name | Kind | Description |
|---|---|---|
| [`Actor`](#actor) | Struct | An actor of the scene. |
| [`Surface`](#surface) | Enum | What a collision triangle is. |
| [`Tri`](#tri) | Struct | A collision triangle. |
| [`Shape`](#shape) | Enum | The shape of a gravity field. |
| [`Gravity`](#gravity) | Struct | A gravity field. |
| [`scene_actors`](#scene_actors) | Function | The scene's actors in the scene's order, the first `most` of them; empty outside a stage. |
| [`pick_actor`](#pick_actor) | Function | The first actor whose body the ray from `origin` along `dir` meets within `max_dist`; none when it meets none, outside a stage, or for a `dir` of length 0. |
| [`pick_at_pointer`](#pick_at_pointer) | Function | The actor under the star pointer, along the camera's look through it; none when the pointer is off screen or meets no actor. |
| [`collision_near`](#collision_near) | Function | The collision triangles touching the sphere at `center` of `radius` (above 0, at most 100000), nearest first, the first `most` of them (the service gives at most 4096); empty outside a stage. |
| [`gravity_fields`](#gravity_fields) | Function | The gravity fields whose reach meets the sphere at `center` of `radius`, highest priority first; empty outside a stage. |
| [`surface_colour`](#surface_colour) | Function | The color a tool shows a surface in: floors green, walls blue, ceilings gray, water cyan, hazards red, ice white, sand yellow, lava orange. |
| [`line`](#line) | Function | A line from `a` to `b`, `thickness` world units wide, this frame. |
| [`wire_sphere`](#wire_sphere) | Function | A sphere at `center` of `radius` as three rings (one around each axis) of `sides` lines each, this frame. |
| [`wire_box`](#wire_box) | Function | A box at `center` reaching `half` along each axis (its 12 edges), this frame. |
| [`arrow`](#arrow) | Function | An arrow from `from` to `to` with a head a fifth of its length (at most `head`), this frame. |
| [`wire_tri`](#wire_tri) | Function | A collision triangle's three edges in its surface's color (surface_colour), this frame. |
| [`wire_actor`](#wire_actor) | Function | An actor's body as a sphere of its sensor's radius (a small cross when it has none), and its velocity as an arrow eight steps long, this frame. |

### `Actor`

```lumascript
pub struct Actor {
    // Stable while the actor lives: for pick_actor's answer and a tool's own bookkeeping.
    handle: u64
    // Its placement name (the object's name in the stage's tables).
    name: text
    // The kind of actor it is, as the game names it.
    kind: text
    // Its nerve: the state it is in now, as the game names it ("" when it has none).
    nerve: text
    pos: vec3
    // Degrees.
    rot: vec3
    scale: vec3
    // World units a step.
    velocity: vec3
    alive: bool
    // Not drawn this frame: out of view or out of range.
    clipped: bool
    // Its body sensor's radius; 0 without one.
    radius: f32
}
```

An actor of the scene.

### `Surface`

```lumascript
pub enum Surface { Floor, Wall, Ceiling, Water, Hazard, Ice, Sand, Lava }
```

What a collision triangle is.

### `Tri`

```lumascript
pub struct Tri {
    a: vec3
    b: vec3
    c: vec3
    normal: vec3
    surface: Surface
    // The collision file's own attribute bits.
    attribute: u32
}
```

A collision triangle.

### `Shape`

```lumascript
pub enum Shape { Parallel, Sphere, Cube, Disk, Cone, Cylinder, Wire, Other }
```

The shape of a gravity field.

### `Gravity`

```lumascript
pub struct Gravity {
    shape: Shape
    // The kind of field as the game names it.
    kind: text
    pos: vec3
    // Its reach around pos; 0: everywhere.
    range: f32
    // The higher wins where fields overlap.
    priority: i32
    // The pull it gives at the point asked about (a unit vector), zero when it does not reach it.
    pull: vec3
}
```

A gravity field.

### `scene_actors`

```lumascript
pub fn scene_actors(most: u32 = 256) -> list<Actor>
```

The scene's actors in the scene's order, the first `most` of them; empty outside a stage.

### `pick_actor`

```lumascript
pub fn pick_actor(origin: vec3, dir: vec3, max_dist: f32 = 100000.0) -> Actor?
```

The first actor whose body the ray from `origin` along `dir` meets within `max_dist`; none when it meets none, outside a stage, or for a `dir` of length 0.

### `pick_at_pointer`

```lumascript
pub fn pick_at_pointer() -> Actor?
```

The actor under the star pointer, along the camera's look through it; none when the pointer is off screen or meets no actor.

### `collision_near`

```lumascript
pub fn collision_near(center: vec3, radius: f32, most: u32 = 1024) -> list<Tri>
```

The collision triangles touching the sphere at `center` of `radius` (above 0, at most 100000), nearest first, the first `most` of them (the service gives at most 4096); empty outside a stage.

### `gravity_fields`

```lumascript
pub fn gravity_fields(center: vec3, radius: f32 = 1.0) -> list<Gravity>
```

The gravity fields whose reach meets the sphere at `center` of `radius`, highest priority first; empty outside a stage.

### `surface_colour`

```lumascript
pub fn surface_colour(s: Surface) -> color
```

The color a tool shows a surface in: floors green, walls blue, ceilings gray, water cyan, hazards red, ice white, sand yellow, lava orange.

### `line`

```lumascript
pub fn line(a: vec3, b: vec3, colour: color, thickness: f32 = 2.0)
```

A line from `a` to `b`, `thickness` world units wide, this frame.

### `wire_sphere`

```lumascript
pub fn wire_sphere(center: vec3, radius: f32, colour: color, thickness: f32 = 2.0, sides: u32 = 24)
```

A sphere at `center` of `radius` as three rings (one around each axis) of `sides` lines each, this frame.

### `wire_box`

```lumascript
pub fn wire_box(center: vec3, half: vec3, colour: color, thickness: f32 = 2.0)
```

A box at `center` reaching `half` along each axis (its 12 edges), this frame.

### `arrow`

```lumascript
pub fn arrow(from: vec3, to: vec3, colour: color, thickness: f32 = 2.0, head: f32 = 60.0)
```

An arrow from `from` to `to` with a head a fifth of its length (at most `head`), this frame.

### `wire_tri`

```lumascript
pub fn wire_tri(t: Tri, thickness: f32 = 1.5)
```

A collision triangle's three edges in its surface's color (surface_colour), this frame.

### `wire_actor`

```lumascript
pub fn wire_actor(a: Actor, colour: color, thickness: f32 = 2.0)
```

An actor's body as a sphere of its sensor's radius (a small cross when it has none), and its velocity as an arrow eight steps long, this frame.

## Further reading

* [LumaKit reference](index.md)
* [About LumaKit](../../concepts/lumakit.md)
