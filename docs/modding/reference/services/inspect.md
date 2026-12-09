---
title: inspect service
shortTitle: inspect
intro: Read what the game holds for your tools - the stage list, where the player is, the scene's actors, collision and gravity near a point - and reload the stage or set the Grand Stars the Observatory shows.
contentType: reference
---

## About the inspect service

The `inspect` service reads what the game has loaded, for tools such as a debug overlay or a level explorer: every galaxy with its stars, the stage and scenario the player is in, the actors of the scene, the actor a ray meets, and the collision triangles and gravity fields near a point. It also restarts the current scenario and sets how many Grand Stars the Comet Observatory shows.

Reading needs no permission. `set_grand_stars` works in dev mode, or for a mod the player granted the `inspect.progress` permission. It never changes the save: the count holds for the session, from the Observatory's next load.

Outside a stage (the title screen, the file select, a loading screen), the calls that read the scene answer `LUMA_E_STATE`, which is an answer and not a mistake.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `inspect` | 1.0 | None | `LUMA_SERVICE(slot, "inspect", "1.0")` | `use svc.inspect` |

The header is `native/include/luma_inspect.h`. In LumaScript, a service is called by the last part of its name, such as `inspect.` for `inspect`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Details from the header

LumaCore's inspect service: what the game has loaded, read for tools (a stage list, the scene's actors, collision and gravity near a point), and two dev conveniences (reload the scenario, set the Observatory's Grand Star count). No permission, except set_grand_stars outside Dev Mode (permission "inspect.progress"). Every call is the game thread's; strings are UTF-8 with a NUL, cut at a character's end to fit.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_INSPECT_TRIS_MOST` | `4096` | The most triangles one collision_near gives. |
| `LUMA_INSPECT_GRAND_STARS_MOST` | `6` | The Grand Stars the Observatory counts. |

## Enumerations

### `LumaInspectSurface`

A collision triangle's surface.

| Name | Description |
|---|---|
| `LUMA_INSPECT_FLOOR = 0` |  |
| `LUMA_INSPECT_WALL = 1` |  |
| `LUMA_INSPECT_CEILING = 2` |  |
| `LUMA_INSPECT_WATER = 3` |  |
| `LUMA_INSPECT_HAZARD = 4` |  |
| `LUMA_INSPECT_ICE = 5` |  |
| `LUMA_INSPECT_SAND = 6` |  |
| `LUMA_INSPECT_LAVA = 7` |  |

## Structures

### `LumaInspectStage`

A stage of the game, as the game's stage list has it, with the mods' stages added.

Its size in version 1.0 is 972 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInspectStage)` as the mod was built. |
| `char name[64]` | The stage's file name, e.g. "CosmosGardenGalaxy". |
| `char display[128]` | Its name in the player's language. |
| `uint32_t scenarios` | Its scenarios, 1 to 8. |
| `uint32_t modded` | 1: a running mod adds or changes it. |
| `char stars[8][96]` | Each scenario's star name in the player's language; "" past `scenarios`. |

### `LumaInspectNow`

Where the game is now.

Its size in version 1.0 is 80 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInspectNow)` as the mod was built. |
| `char stage[64]` | The stage's file name. |
| `uint32_t scenario` | 1 to 8. |
| `uint32_t zone_count` | Zones loaded. |
| `uint32_t grand_stars` | As grand_stars gives it. |

### `LumaInspectActor`

An actor of the scene.

Its size in version 1.0 is 264 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInspectActor)` as the mod was built. |
| `uint32_t alive` | 1: not dead or killed. |
| `uint64_t handle` | Stable while the actor lives; for pick_actor and the mod's own bookkeeping only. |
| `char name[64]` | Its placement name (the object's name in the stage's tables). |
| `char klass[64]` | The kind of actor it is, as the game names it. |
| `char nerve[64]` | The state it is in now; "" when it has none. |
| `float pos[3]` | World units. |
| `float rot[3]` | Degrees. |
| `float scale[3]` |  |
| `float velocity[3]` | World units a step. |
| `uint32_t clipped` | 1: not drawn this frame (out of view or out of range). |
| `float sensor_radius` | Its body sensor's radius; 0 without one. |

### `LumaInspectTri`

A collision triangle.

Its size in version 1.0 is 64 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInspectTri)` as the mod was built. |
| `LumaInspectSurface surface` | 4 bytes, a C enum. |
| `float v[3][3]` | Its corners, world units. |
| `float normal[3]` |  |
| `uint32_t attribute` | The collision file's own attribute bits. |
| `uint32_t reserved` | 0. |

### `LumaInspectGravity`

A gravity field.

Its size in version 1.0 is 92 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInspectGravity)` as the mod was built. |
| `uint32_t kind` | 0 parallel, 1 sphere, 2 cube, 3 disk, 4 cone, 5 cylinder, 6 wire, 7 other. |
| `float pos[3]` | Its center, world units. |
| `float range` | Its reach; 0: everywhere. |
| `int32_t priority` | The higher wins where fields overlap. |
| `float sample[3]` | The pull it gives at the asked center (a unit vector), 0 0 0 when it does not reach it. |
| `char klass[48]` | The kind of field as the game names it. |
| `uint32_t reserved` | 0. |

## `inspect` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `stage_list`

```lumascript
inspect.stage_list() -> list<inspect.Stage>
```

```c
int32_t stage_list(const LumaMod* mod, LumaInspectStage* out, uint32_t capacity, uint32_t* count);
```

The stages into out[] (up to capacity; each out[i].size set by the caller), in the game's order then the mods' stages, and how many there are into *count (may exceed capacity). `LUMA_OK`; a null count, a null out with capacity above 0, a size below 1.0's: `LUMA_E_ARGUMENT` (reported).

### `stage_current`

```lumascript
inspect.stage_current() -> inspect.Now?
```

```c
int32_t stage_current(const LumaMod* mod, LumaInspectNow* out);
```

Where the game is now into `*out`. `LUMA_OK`; outside a stage (the title, the file select, loading): `LUMA_E_STATE` (an answer, not reported); a null out or a size below 1.0's: `LUMA_E_ARGUMENT` (reported).

### `stage_reload`

```lumascript
inspect.stage_reload() -> bool
```

```c
int32_t stage_reload(const LumaMod* mod);
```

Starts the current scenario again at the next frame, as the game's own restart does (no save written). `LUMA_OK`; outside a stage: `LUMA_E_STATE` (an answer, not reported).

### `grand_stars`

```lumascript
inspect.grand_stars() -> u32
```

```c
int32_t grand_stars(const LumaMod* mod, uint32_t* out);
```

The Grand Stars the Observatory counts now (0 to 6) into `*out`: the save's, or the count set_grand_stars gave this session. `LUMA_OK`; a null out: `LUMA_E_ARGUMENT` (reported).

### `set_grand_stars`

```lumascript
inspect.set_grand_stars(count: u32) -> bool
```

```c
int32_t set_grand_stars(const LumaMod* mod, uint32_t count);
```

The Observatory shows `count` Grand Stars (its domes, beacon and light: Grand Stars 1 to `count`) for this session, from its next load; 0 shows none. The save never changes for it. `LUMA_OK`; a count past 6: `LUMA_E_ARGUMENT` (reported); outside Dev Mode without the permission "inspect.progress": `LUMA_E_DENIED` (reported) (`Inspect.ProgressDenied`).

### `scene_actors`

```lumascript
inspect.scene_actors() -> list<inspect.Actor>?
```

```c
int32_t scene_actors(const LumaMod* mod, LumaInspectActor* out, uint32_t capacity, uint32_t* count);
```

The scene's actors into out[] (up to capacity; each out[i].size set by the caller), in the scene's order, and how many there are into *count (may exceed capacity). `LUMA_OK`; outside a stage: `LUMA_E_STATE` (an answer, not reported); a null count, a null out with capacity above 0, a size below 1.0's: `LUMA_E_ARGUMENT` (reported).

### `pick_actor`

```lumascript
inspect.pick_actor(origin: vec3, dir: vec3, max_dist: f32) -> inspect.Actor?
```

```c
int32_t pick_actor(const LumaMod* mod, const float origin[3], const float dir[3], float max_dist, LumaInspectActor* out);
```

The first actor whose body sensor the ray from `origin` along `dir` (need not be of length 1) meets within `max_dist` into `*out`. `LUMA_OK`; nothing met: `LUMA_E_NOT_FOUND` (an answer, not reported); outside a stage: `LUMA_E_STATE`; a null origin, dir or out, a dir of length 0, a number not finite, max_dist not above 0: `LUMA_E_ARGUMENT` (reported).

### `collision_near`

```lumascript
inspect.collision_near(center: vec3, radius: f32) -> list<inspect.Tri>?
```

```c
int32_t collision_near(const LumaMod* mod, const float center[3], float radius, LumaInspectTri* out, uint32_t capacity, uint32_t* count);
```

The collision triangles touching the sphere at `center` of `radius` into out[] (up to capacity, at most `LUMA_INSPECT_TRIS_MOST`), nearest first, and how many touch it into *count (may exceed capacity). `LUMA_OK`; outside a stage: `LUMA_E_STATE`; a capacity past the most, a radius not above 0 or past 100000, a null center or count, a null out with capacity above 0, a size below 1.0's: `LUMA_E_ARGUMENT` (reported).

### `gravity_fields`

```lumascript
inspect.gravity_fields(center: vec3, radius: f32) -> list<inspect.Gravity>?
```

```c
int32_t gravity_fields(const LumaMod* mod, const float center[3], float radius, LumaInspectGravity* out, uint32_t capacity, uint32_t* count);
```

The gravity fields whose reach meets the sphere at `center` of `radius` into out[], highest priority first, and how many there are into *count (may exceed capacity). As collision_near for its answers.

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
