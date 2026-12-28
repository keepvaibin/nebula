---
title: state service
shortTitle: state
intro: Take save states of the running stage and go back to them.
contentType: reference
---

## About the state service

The `state` service keeps save states of the stage being played, for practice tools, challenges and mods that need to go back a few moments. Each mod has 8 slots for its states. `capture` takes the stage into a slot and `restore` puts the stage back as it was. Both happen between two frames, so their answer comes as an event at the start of the next frame.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `state` | 1.0 | None | `LUMA_SERVICE(slot, "state", "1.0")` | `use svc.state` |

The header is `native/include/luma_state.h`. In LumaScript, a service is called by the last part of its name, such as `state.` for `state`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

A state is the game's own memory. It holds the player, the camera, every actor, switches, coins, star bits, timers and the random numbers. It works only in the same run of the game and the same loading of the stage: after you leave the stage, or the stage loads again after a miss, `restore` answers `LUMA_E_STATE`. A restore while the player is down, before the stage loads again, takes the miss back.

One rule covers what mods do: the world goes back, and what your mod asks for now stays asked.

- Extra players, attached models, mod screens, effects, animations, Mii heads, `game.add_collider` colliders and `draw.inst` overrides made after the capture end at the restore.
- Those that were there at the capture and still are stay. They look as your mod last asked: `player.set_drawn`, an attached model's `show`, `set_place`, `set_param`, `set_material_visible` and `set_texture`, `content.fx.tint`, `draw.inst`'s colour and hidden parts, a pane's text, visibility, scale and place, `ui.show`, a screen's menu and looping animations.
- What has no handle of its own stays as asked too: `player.set_tuning`, `player.set_input`'s controller, `player.set_respawn` and `set_pvp`, a collider's place from `game.move_collider`, a joint pose from `content.model.set_joint_pose`, `ui.set_pane_texture`, `draw.light.set_sun` and `set_fog`, and `game.set_event_flag` and `set_comet_schedule`.
- Those that ended after the capture stay ended, so make them again when the `RESTORED` event comes.
- `set_number`, `set_table` and `game.set_player_constant` keep the value set last. A number your mod gave back stays the game's own.
- A `LumaCore.weak` reference made since the capture, to an object no mod had a reference to at the capture, reads null after the restore: the object's memory may have held another object in between, so you need to make the reference again. References made before the capture work as before.
- An animation your mod started, stopped or changed with `anim` goes back with the world: a looping one you stopped since the capture plays again.

A restore does not put these back:

- Your mod's own variables, which you can reset when the `RESTORED` event comes.
- The save file, and what your mod keeps with the `save` service. When the game writes the save file (a Power Star, the pause menu's save), older states can no longer be restored.
- Music keeps playing, except for the music of a power-up, which goes back with the power-up. Sound effects stop.
- Raw pointers your mod keeps to the game's objects may point at another object after a restore, so keep `LumaCore.weak` references instead.

The states of all mods together stay within a share of the device's memory: an eighth on a computer, a sixteenth on a phone or tablet, and never less than 128 MB. A capture that would go past it answers `LUMA_STATE_WHY_MEMORY` and leaves the slot as it was, so release the states you no longer need.

`export_bytes` only writes a checkpoint with the stage, the scenario, and the place and direction of the player. Restoring an imported checkpoint moves the player there and changes nothing else.

This example keeps one state. Press Down on the D-pad to take it, and press Up to go back.

```lumascript
use svc.state
use svc.input

let DOWN: u32 = 1 << 8     // LUMA_INPUT_BUTTON_DOWN
let UP: u32 = 1 << 7       // LUMA_INPUT_BUTTON_UP

var saved: state.State? = none
var before: u32 = 0

fn told(e: state.Event) {
    match e {
        state.Event.Restored(status, value) => {
            if let why = status { log "not restored: {why} {value}" }
        }
        else => return
    }
}

hook after MarioActor::movement() {
    guard let pad = input.game(0) else { return }
    let pressed = pad.buttons & (before ^ 0xFFFFFFFF)
    before = pad.buttons
    if pressed & DOWN != 0 {
        saved = state.capture(0, told)
    } else if pressed & UP != 0 {
        guard let s = saved else { return }
        state.restore(s, told)
    }
}
```

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_STATE_SLOTS` | `8` | A mod's slots are 0 to `LUMA_STATE_SLOTS` - 1; the game holds 16 states over all mods. |
| `LUMA_STATE_EXPORT_BYTES` | `160` | The size of the bytes export_bytes writes. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaState` | `typedef LumaHandle LumaState;` | The state in one of the mod's slots: made by capture or import_bytes, ended by release or the mod's end. |

## Enumerations

### `LumaStateWhy`

Why a capture or a restore is not done.

| Name | Description |
|---|---|
| `LUMA_STATE_WHY_NONE = 0` | It is done. |
| `LUMA_STATE_WHY_UNSUPPORTED = 1` | This build of the game cannot. |
| `LUMA_STATE_WHY_LOADING = 2` | No stage runs: boot, title, file select, a scene loading or asked for. |
| `LUMA_STATE_WHY_MENU = 3` | A pause menu, the galaxy map, the HOME Menu or the settings. |
| `LUMA_STATE_WHY_MOVIE = 4` | A movie or a skipped cutscene. |
| `LUMA_STATE_WHY_CUTSCENE = 5` | A cutscene, or a stage's opening. |
| `LUMA_STATE_WHY_MISS = 6` | Capture only: the player is down. |
| `LUMA_STATE_WHY_WIPE = 7` | The screen wipes. |
| `LUMA_STATE_WHY_SCENE = 8` | The state is of another scene, stage or scenario. |
| `LUMA_STATE_WHY_SAVED = 9` | The game wrote the save file since the state was taken. |
| `LUMA_STATE_WHY_FILES = 10` | The game loaded or dropped files since the state was taken. |
| `LUMA_STATE_WHY_ARENAS = 11` | The game made or dropped a part of its memory since the state was taken. |
| `LUMA_STATE_WHY_MEMORY = 12` | No memory. |
| `LUMA_STATE_WHY_EMPTY = 13` | The state holds nothing. |

### `LUMA_STATE_KIND_` constants

What a state holds (`LumaStateInfo`.kind).

| Name | Description |
|---|---|
| `LUMA_STATE_KIND_NONE = 0` | Nothing. |
| `LUMA_STATE_KIND_WORLD = 1` | Captured: the whole stage. |
| `LUMA_STATE_KIND_CHECKPOINT = 2` | Imported: the stage, and where the player stood and faced. |

### `LUMA_STATE_EVENT_` constants

The events a state gives (`LumaEvent`.kind; handle: the state). status: `LUMA_OK`, or why it was not done as the call would return it; value: a `LUMA_STATE_WHY_`.

| Name | Description |
|---|---|
| `LUMA_STATE_EVENT_CAPTURED = 1` | A capture was done, or refused. |
| `LUMA_STATE_EVENT_RESTORED = 2` | A restore was done, or refused. |

## Structures

### `LumaStateInfo`

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaStateInfo)`. |
| `uint32_t kind` | `LUMA_STATE_KIND_`. |
| `uint32_t why` | `LUMA_STATE_WHY_` of the last capture or restore of this state that was not done; 0 after one that was. |
| `uint32_t pending` | 1 while a capture or restore waits for the next frame. |
| `uint64_t bytes` | The memory the state holds. |
| `int32_t scenario` | The stage's scenario; 0 for a state that holds nothing. |
| `uint32_t reserved` | 0. |
| `char stage[64]` | "" for a state that holds nothing. |

## `state` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `capture`

```lumascript
state.capture(slot: u32, fn(e: state.Event)?) -> state.State?
```

```c
int32_t capture(const LumaMod* mod, uint32_t slot, LumaEventFn fn, void* user, LumaState* out);
```

Call it on the game thread. Asks for the running stage to be captured before the next frame runs, into the mod's slot `slot` (0 to 7; what the slot held is replaced, its handle stays); `*out`: the slot's handle. With `fn` (may be null), `LUMA_STATE_EVENT_CAPTURED` comes to fn(user, event) at that frame's start. `LUMA_OK`: asked. A moment that cannot be captured: `LUMA_E_BUSY` (check_capture says why), `LUMA_E_ABSENT` in a build that cannot; a slot that already waits: `LUMA_E_BUSY`. A capture that turns out impossible when its frame comes leaves the slot as it was, and the event's status and value say why. A slot past 7, a null out: `LUMA_E_ARGUMENT` (reported); 16 states held by all mods: `LUMA_E_LIMIT` (reported). Off the game thread: `LUMA_E_THREAD` (reported); while the game takes the mod out: `LUMA_E_CANCELLED`.

Events: `CAPTURED(socket, status, value)`.

### `restore`

```lumascript
state.restore(state: state.State, fn(e: state.Event)?) -> bool
```

```c
int32_t restore(const LumaMod* mod, LumaState state, LumaEventFn fn, void* user);
```

Call it on the game thread. Asks for the stage to be put back as `state` holds it, before the next frame runs. With `fn` (may be null), `LUMA_STATE_EVENT_RESTORED` at that frame's start. `LUMA_OK`: asked. A state of another scene, or one the game can no longer put back (`LumaStateWhy`): `LUMA_E_STATE`; a moment that cannot: `LUMA_E_BUSY`. A checkpoint moves the player and nothing else. The mod's own variables are never put back. Handle, thread and taking out as capture.

Events: `RESTORED(status, value)`.

### `release`

```lumascript
state.release(state: state.State)
```

```c
int32_t release(const LumaMod* mod, LumaState state);
```

Call it on the game thread. The state and its memory are given back; its events still on the way are not given. `LUMA_OK`; a handle that is not the mod's: `LUMA_E_HANDLE` (reported); thread and taking out as capture.

### `check_capture`

```lumascript
state.check_capture() -> u32
```

```c
int32_t check_capture(const LumaMod* mod, uint32_t* why);
```

Call it on the game thread. *why is `LUMA_STATE_WHY_NONE` when a capture would be done now, else it says why not. `LUMA_OK`; a null why: `LUMA_E_ARGUMENT` (reported).

### `check_restore`

```lumascript
state.check_restore(state: state.State) -> u32
```

```c
int32_t check_restore(const LumaMod* mod, LumaState state, uint32_t* why);
```

Call it on the game thread. *why is `LUMA_STATE_WHY_NONE` when a restore of `state` would be done now, else it says why not. `LUMA_OK`; a null why: `LUMA_E_ARGUMENT` (reported); handle as release.

### `info`

```lumascript
state.info(state: state.State) -> state.Info
```

```c
int32_t info(const LumaMod* mod, LumaState state, LumaStateInfo* info);
```

Call it on the game thread. What `state` holds, into *info (set info-&gt;size first). `LUMA_OK`; a null info or a size under 16: `LUMA_E_ARGUMENT` (reported); handle as release.

### `export_bytes`

```lumascript
state.export_bytes(state: state.State) -> bytes?
```

```c
int32_t export_bytes(const LumaMod* mod, LumaState state, void* buf, uint64_t size, uint64_t* length);
```

Call it on the game thread. The state's checkpoint (stage, scenario, the player's place and facing: not the whole stage) as `LUMA_STATE_EXPORT_BYTES` bytes into buf; *length their count. The bytes hold no address and nothing about the computer. `LUMA_OK`; `LUMA_E_TOO_LARGE` when size is below *length (an answer, not reported; nothing written); a state that holds nothing: `LUMA_E_STATE`; a null length, or a null buf with size above 0: `LUMA_E_ARGUMENT` (reported); handle as release.

### `import_bytes`

```lumascript
state.import_bytes(slot: u32, bytes: bytes) -> state.State?
```

```c
int32_t import_bytes(const LumaMod* mod, uint32_t slot, const void* bytes, uint64_t length, LumaState* out);
```

Call it on the game thread. A state of kind CHECKPOINT in the mod's slot `slot` from export_bytes' `length` bytes; `*out`: the slot's handle. All of it is checked before anything changes: `LUMA_E_FORMAT` (not such bytes, another version, or changed), `LUMA_E_ARGUMENT` (a slot past 7, a null pointer, or bytes that cannot be read), `LUMA_E_BUSY` (the slot waits), `LUMA_E_LIMIT`. restore of it works only in the same stage and scenario (`LUMA_E_STATE`).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
