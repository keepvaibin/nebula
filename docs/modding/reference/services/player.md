---
title: player service
shortTitle: player
intro: Add extra players to the running scene.
contentType: reference
---

## About the player service

The `player` service adds extra players to the running scene. Each is one of the game's own player actors, driven by the second controller or by nothing. The game's own player keeps the camera, the HUD, the lives and the end of the level.

From 1.2 there can be 15 extra players, and a mod can drive them, move their respawn point, change how a player moves and let players touch each other.

An extra player is the same brother as the game's player, since the scene loaded only that one's files. From 1.1, `set_drawn` chooses which parts of a player are drawn, for example to hide the body under a first-person camera.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `player` | 1.2 | None | `LUMA_SERVICE(slot, "player", "1.2")` | `use svc.player` |

The header is `native/include/luma_player.h`. In LumaScript, a service is called by the last part of its name, such as `player.` for `player`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

The game's camera follows its own player, so a `stick` taken from another computer goes the wrong way. To drive a player from the network, send a direction in the world (or positions) and set `LUMA_PLAYER_STICK_WORLD` in `set_input`'s state.

### Example

A second Mario that walks in a circle and hops, and players that push each other apart and bounce off each other.

```lumascript
use svc.player

var other: ref<LiveActor>? = none
var ticks = 0

on frame {
    ticks += 1
    if ticks == 120 {
        let at = vec3(0.0, 0.0, 0.0)
        if let made = player.make(player.Init { input: player.Input.None, pad: 0, pos: at, rot: vec3(0.0, 0.0, 0.0) }) {
            other = ref(made)
        }
        player.set_pvp(player.PVP_PUSH | player.PVP_BOUNCE)
    }
    if let handle = other, let actor = handle.get() {
        let buttons = if ticks % 90 == 0 { player.BUTTON_JUMP } else { 0 }
        let angle = ticks as f32 * 0.02
        player.set_input(actor, player.InputState { buttons: buttons, stick: vec2(cos(angle), sin(angle)), flags: 0, direction: vec3(0.0, 0.0, 0.0) })
    }
}
```

### Cost of extra players

Measured on a desktop PC (RTX 5090) in Good Egg Galaxy with no frame limit, the extra players walking: the time one frame of the game takes, and the memory each player takes of the scene's. Other programs ran on the PC, so take the times as about half a millisecond exact. A slower PC pays more.

| Extra players | Frame time | Memory each |
|---|---|---|
| 0 | 0.9 ms | |
| 4 | 1.9 ms | 1.4 MB |
| 8 | 2.0 ms | 1.4 MB |
| 15 | 2.8 ms | 1.5 MB |

A phone has far less to give. On a Samsung Galaxy M32 the game keeps 60 frames a second with 4 extra players, and runs at about a third of its speed with 8.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_PLAYER_MOST_EXTRA` | `15` | Extra players standing at once, across mods (the game's own player not counted). |
| `LUMA_PLAYER_TUNING_MOST` | `256` | 1.2. Numbers of the player's table set_tuning takes at once. |
| `LUMA_PLAYER_STICK_WORLD` | `1` | `direction` is read, a direction in the world, instead of `stick`. |

## Enumerations

### `LUMA_PLAYER_DRAWN_` constants

1.1. What of a player set_drawn draws (bits).

| Name | Description |
|---|---|
| `LUMA_PLAYER_DRAWN_BODY = 1u << 0` | His model in every form, his hands, the Bee's fur and wings, the Rainbow's glow, what he carries, his silhouette behind walls, his blur. |
| `LUMA_PLAYER_DRAWN_SHADOW = 1u << 1` | His shadow on the ground. |
| `LUMA_PLAYER_DRAWN_ALL = (1u << 2) - 1u` | Every part: body and shadow. |

### `LumaPlayerInput`

What drives an extra player (`LumaPlayerInit`.input).

| Name | Description |
|---|---|
| `LUMA_PLAYER_INPUT_PAD = 0` | The controller `pad`: its stick, buttons and shakes drive it as player 1's drive player 1. |
| `LUMA_PLAYER_INPUT_NONE = 1` | None: it stands, falls and is pushed as the game moves it; a mod moves it by the game's calls on it. |

### `LUMA_PLAYER_BUTTON_` constants

1.2. The buttons of set_input's state (bits).

| Name | Description |
|---|---|
| `LUMA_PLAYER_BUTTON_JUMP = 1u << 0` | A. |
| `LUMA_PLAYER_BUTTON_CROUCH = 1u << 1` | Z: crouch, long jump, ground pound. |
| `LUMA_PLAYER_BUTTON_FIRE = 1u << 2` | B. |
| `LUMA_PLAYER_BUTTON_CAMERA = 1u << 3` | C. |
| `LUMA_PLAYER_BUTTON_SPIN = 1u << 4` | A shake: one spin each time it goes from up to down. |
| `LUMA_PLAYER_BUTTON_ALL = (1u << 5) - 1u` |  |

### `LUMA_PLAYER_PVP_` constants

1.2. How players touch each other (bits of set_pvp).

| Name | Description |
|---|---|
| `LUMA_PLAYER_PVP_PUSH = 1u << 0` | Players keep a body's width (120 units) apart. |
| `LUMA_PLAYER_PVP_BOUNCE = 1u << 1` | One that falls on another bounces off its head. |
| `LUMA_PLAYER_PVP_FRIENDLY_FIRE = 1u << 2` | A spin hits the others it touches, as an enemy's hit does. |
| `LUMA_PLAYER_PVP_ALL = (1u << 3) - 1u` |  |

## Structures

### `LumaPlayerInit`

An extra player as make makes it.

Its size in version 1.0 is 36 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaPlayerInit)` as the mod was built. |
| `LumaPlayerInput input` | 4 bytes, a C enum. |
| `uint32_t pad` | `LUMA_PLAYER_INPUT_PAD`: 1, the game's second controller (input's `LUMA_INPUT_PAD_CO_STAR`); NONE: 0. |
| `float pos[3]` | Where it stands, in the main stage's space; also where it comes back after a fall or a death. |
| `float rot[3]` | Its turn in degrees, as a placement's. |

### `LumaPlayerInputState`

1.2. What an extra player's controller holds, until the next set_input.

Its size in version 1.2 is 32 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaPlayerInputState)` as the mod was built. |
| `uint32_t buttons` | `LUMA_PLAYER_BUTTON_`* held. |
| `float stick[2]` | The move stick, -1 to 1: right, forward, as seen by the game's camera. |
| `uint32_t flags` | `LUMA_PLAYER_STICK_WORLD`. |
| `float direction[3]` | With `LUMA_PLAYER_STICK_WORLD`: where to go, in the world; its length (at most 1) is how far the stick leans. |

### `LumaPlayerRespawn`

1.2. Where an extra player comes back.

Its size in version 1.2 is 28 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaPlayerRespawn)`. |
| `float pos[3]` | In the main stage's space. |
| `float rot[3]` | Degrees, as a placement's. |

### `LumaPlayerConstant`

1.2. One number of the player's table, by the name the game gives it (mJumpHeight, mGravityAirWalk, ... lists them).

| Name | Description |
|---|---|
| `const char* name` |  |
| `uint32_t index` | 0 for a number that is one. |
| `float value` |  |

### `LumaPlayerTuning`

1.2. A player's own movement numbers.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaPlayerTuning)`. |
| `const LumaPlayerConstant* constants` | Count of them (null with 0). |
| `uint32_t count` | 0 to `LUMA_PLAYER_TUNING_MOST`. |

## `player` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `make`

```lumascript
player.make(init: player.Init) -> LiveActor?
```

```c
int32_t make(const LumaMod* mod, const LumaPlayerInit* init, LumaActor* out);
```

Game thread, while a scene with a player runs. An extra player standing at `init`'s place: `LUMA_OK` and `*out`, the MarioActor (LumaCore's class_of and is_a, the game's calls and hooks take it; a hook on MarioActor's code runs for it too: `this` tells them apart). Its own reads of the controller take init's (none: nothing pressed). It is hurt, falls and dies as the game's player does, but its death ends nothing: it comes back at init's place with its life full. While it rides, hangs on or is held by one of the game's objects, that object runs for it: what the object asks of the player, and what it reads of controller 1, is this player's. No camera of the object's starts for it, and the restart place and the music stay the game's player's. It goes when the mod removes it, when the mod goes, or with its scene. A null init or out: `LUMA_E_ARGUMENT` (reported); an init smaller than 1.0's: `LUMA_E_ARGUMENT` (reported) (`Service.StructSize`); an input outside the enum, a pad other than 1 for PAD or other than 0 for NONE, a place or turn that is not finite: `LUMA_E_ARGUMENT` (reported); `LUMA_PLAYER_MOST_EXTRA` standing: `LUMA_E_LIMIT` (reported); no scene with a player running: `LUMA_E_STATE`. Off the game thread: `LUMA_E_THREAD` (reported); while the game takes the mod out: `LUMA_E_CANCELLED`.

### `remove`

```lumascript
player.remove(player: LiveActor)
```

```c
int32_t remove(const LumaMod* mod, LumaActor player);
```

Call it on the game thread. The mod's extra player goes: it is no longer moved, drawn or touched (MR::isDead on it is true). `LUMA_OK`; not one of the mod's standing extra players: `LUMA_E_HANDLE` (reported). Off the game thread: `LUMA_E_THREAD` (reported); while the game takes the mod out: `LUMA_E_CANCELLED`.

### `set_drawn`

```lumascript
player.set_drawn(player: LiveActor, parts: u32)
```

```c
int32_t set_drawn(const LumaMod* mod, LumaActor player, uint32_t parts);
```

Needs `player` 1.1 or later.

Call it on the game thread. Of `player` (the game's own player, or any standing extra player) only `parts` (`LUMA_PLAYER_DRAWN_`*) drawn from the next frame; the rest is not drawn while everything else of him goes on: his animation and joints (a camera on his eye), sounds, effects, collision, his reflection in mirrors and water. A first-person camera's body: `LUMA_PLAYER_DRAWN_SHADOW`. The newest mod's call holds; `LUMA_PLAYER_DRAWN_ALL` gives him back whole. Until then, the mod's end, or his scene's end. `LUMA_OK`. A null `player` or one that is not a player standing in the scene, parts outside ALL: `LUMA_E_ARGUMENT` (reported). Off the game thread: `LUMA_E_THREAD` (reported); while the game takes the mod out: `LUMA_E_CANCELLED`.

### `set_input`

```lumascript
player.set_input(player: LiveActor, state: player.InputState)
```

```c
int32_t set_input(const LumaMod* mod, LumaActor player, const LumaPlayerInputState* state);
```

Needs `player` 1.2 or later.

Call it on the game thread. What drives `player`, one of the mod's extra players made with `LUMA_PLAYER_INPUT_NONE`, from the next game frame until the next call: the game moves it as it moves a player with a controller (jumps, wall jumps, rides, spins). `state` null: nothing held. A press is a button up in the frame before and down in this one. `LUMA_OK`. Not one of the mod's standing extra players: `LUMA_E_HANDLE` (reported); one a controller drives, a state smaller than 1.2's, buttons or flags outside those above, a stick or direction that is not finite: `LUMA_E_ARGUMENT` (reported).

### `set_respawn`

```lumascript
player.set_respawn(player: LiveActor, at: player.Respawn)
```

```c
int32_t set_respawn(const LumaMod* mod, LumaActor player, const LumaPlayerRespawn* at);
```

Needs `player` 1.2 or later.

Call it on the game thread. Where the mod's extra player comes back after a fall or a death, from now on. `LUMA_OK`. Not one of the mod's standing extra players: `LUMA_E_HANDLE` (reported); a null or short `at` or a number that is not finite: `LUMA_E_ARGUMENT` (reported).

### `set_tuning`

```lumascript
player.set_tuning(player: LiveActor, tuning: player.Tuning) -> bool
```

```c
int32_t set_tuning(const LumaMod* mod, LumaActor player, const LumaPlayerTuning* tuning);
```

Needs `player` 1.2 or later.

Call it on the game thread. `player` (the game's own or a standing extra one) moves by its own copy of the game's player table with these numbers in it; every number not named is the game's. Each call takes the place of the one before; `tuning` null or of count 0 gives the game's numbers back, as the mod's end does. `LUMA_OK`. A name or index the table has not: `LUMA_E_NOT_FOUND` (reported), and nothing changes; a null or dead player, a value that is not finite, a short struct: `LUMA_E_ARGUMENT` (reported); another mod has tuned this player: `LUMA_E_BUSY`; count past `LUMA_PLAYER_TUNING_MOST`: `LUMA_E_LIMIT` (reported).

### `set_pvp`

```lumascript
player.set_pvp(flags: u32)
```

```c
int32_t set_pvp(const LumaMod* mod, uint32_t flags);
```

Needs `player` 1.2 or later.

Call it on the game thread. How the players of the scene touch each other (`LUMA_PLAYER_PVP_`*; 0 adds nothing: only the game's own body contact, which lets two stand closer and never hurts or bounces). What any mod asks holds; a mod's asking ends with it. `LUMA_OK`; bits outside ALL: `LUMA_E_ARGUMENT` (reported).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
