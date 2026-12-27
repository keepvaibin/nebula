---
title: input service
shortTitle: input
intro: Read your mod's own actions and what the game reads from the controller, ask for text, rumble the controller, inject input, and open raw devices.
contentType: reference
---

## About the input service

The `input` service gives your mod its own actions. An action is a `key` option in `luma.json`. The player binds it on the **Controls** page, and until they do, it follows the game control named in its `default`. Your mod reads an action's state once a frame with `read`.

The service also tells you what the game read from each controller this frame, which kind of device the player uses, and lets you ask the player for a line of text. `input.inject` lets a mod with the `input.inject` permission replace what the game reads. `input.dev` lets a mod with the `input.devices` permission open raw HID devices (Windows only).

While **Settings** or the HOME Menu is open, every action reads up, and nothing pressed there reaches your mod after the menu closes.

An action in `luma.json` looks like this:

```json
{"key": "jump2", "kind": "key", "name": "Second jump", "default": "a"}
```

The key is the action's id: 1 to 64 characters of `a-z`, `0-9`, `.`, `_` and `-`. A mod can declare at most 64 actions.

The player's bindings are saved in the game's settings, and they are kept while your mod is off or removed.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `input` | 1.6 | None | `LUMA_SERVICE(slot, "input", "1.6")` | `use svc.input` |
| `input.inject` | 1.0 | `input.inject` | `LUMA_SERVICE(slot, "input.inject", "1.0")` | `use svc.input.inject` |
| `input.dev` | 1.0 | `input.devices` | `LUMA_SERVICE(slot, "input.dev", "1.0")` | `use svc.input.dev` |

The header is `native/include/luma_input.h`. In LumaScript, a service is called by the last part of its name, such as `input.` for `input`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Example

This script writes a line to the log on Shift+F5. When a controller with a gyro is turned quickly, it turns the controller's light blue.

```lumascript
use svc.input

on frame {
    if let key = input.key_state("F5"), key.just_pressed != 0 {
        if (key.modifiers & input.MOD_SHIFT) != 0 {
            log "Shift+F5"
        }
    }
    if let motion = input.motion(0), (motion.has & input.MOTION_GYRO) != 0, motion.gyro.y > 3.0 {
        input.set_light(0, 0, 128, 255)
    }
}
```

The controller parts of `input` 1.6 (`set_light`, `rumble_ex`, `motion`, `touch` and `controller_info`) work with a controller on every system, as far as the system and the controller go: one without a light, a touchpad or sensors answers `LUMA_E_ABSENT`, and in LumaScript `none` or `false`. `controller_info` says what it can do. On a Mac both motors run together, at the stronger of the two strengths. `rumble_ex` uses its frequencies on a Switch Pro Controller only.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_INPUT_ACTIONS_MOST` | `64` | The most actions one mod has (its key options; luma.json allows 64 options of every kind). |
| `LUMA_INPUT_PLAYERS` | `4` | The players a call names: 0 the main player, 1 the co-star (the second player's pointer), and from 1.6 players 2 and 3, the third and fourth controllers (seats). A mod built for 1.5 or earlier knew 2. |
| `LUMA_INPUT_TEXT_MOST` | `4096` | The longest text a text request takes, in code points. |
| `LUMA_INPUT_MODEL_MOST` | `64` |  |
| `LUMA_INPUT_DEVICES_MOST` | `64` | The most devices `list` gives and the most a mod has open. |
| `LUMA_INPUT_DEV_OPEN_MOST` | `8` | The most devices a mod has open. |
| `LUMA_INPUT_REPORT_MOST` | `1024` | The longest report kept; a longer one is cut (flags 1 on its event). |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaInputAction` | `typedef LumaHandle LumaInputAction;` | One of the mod's actions, as `action` gives it. Never 0; the same for the session. |
| `LumaInputInject` | `typedef LumaHandle LumaInputInject;` | One mod's supply of one player's controller (begin to end). |

## Enumerations

### `LumaInputPad`

A controller port (1.2; `LUMA_INPUT_PLAYERS` of them). 4 bytes, a C enum.

| Name | Description |
|---|---|
| `LUMA_INPUT_PAD_MAIN = 0` | The main player's. |
| `LUMA_INPUT_PAD_CO_STAR = 1` | The co-star's, the second controller. |
| `LUMA_INPUT_PAD_THIRD = 2` | Needs service version 1.6 or later. The third controller (seats). |
| `LUMA_INPUT_PAD_FOURTH = 3` | Needs service version 1.6 or later. The fourth. |

### `LumaInputPointerSource`

What aims a player's pointer (1.2, pointer_source).

| Name | Description |
|---|---|
| `LUMA_INPUT_POINTER_SOURCE_PLAYER = 0` | The player's own controls: the source that moved last (the default). |
| `LUMA_INPUT_POINTER_SOURCE_INFRARED = 1` | A Wii Remote's camera, as the player aims it. |
| `LUMA_INPUT_POINTER_SOURCE_GYRO = 2` | A controller's gyro, turned `sensitivity` times as far as the setting. |
| `LUMA_INPUT_POINTER_SOURCE_MOUSE = 3` | The mouse, where it points on the picture. |
| `LUMA_INPUT_POINTER_SOURCE_STICK = 4` | The pointer stick (the right stick, as bound in Controls). |

### `LUMA_INPUT_BUTTON_A` to `LUMA_INPUT_BUTTONS_ALL`

The game's buttons, as `LumaInputGame`.buttons holds them (the Wii Remote's and the Nunchuk's).

| Name | Description |
|---|---|
| `LUMA_INPUT_BUTTON_A = 1u << 0` |  |
| `LUMA_INPUT_BUTTON_B = 1u << 1` |  |
| `LUMA_INPUT_BUTTON_1 = 1u << 2` |  |
| `LUMA_INPUT_BUTTON_2 = 1u << 3` |  |
| `LUMA_INPUT_BUTTON_PLUS = 1u << 4` |  |
| `LUMA_INPUT_BUTTON_MINUS = 1u << 5` |  |
| `LUMA_INPUT_BUTTON_HOME = 1u << 6` |  |
| `LUMA_INPUT_BUTTON_UP = 1u << 7` |  |
| `LUMA_INPUT_BUTTON_DOWN = 1u << 8` |  |
| `LUMA_INPUT_BUTTON_LEFT = 1u << 9` |  |
| `LUMA_INPUT_BUTTON_RIGHT = 1u << 10` |  |
| `LUMA_INPUT_BUTTON_C = 1u << 11` |  |
| `LUMA_INPUT_BUTTON_Z = 1u << 12` |  |
| `LUMA_INPUT_BUTTONS_ALL = (1u << 13) - 1u` |  |

### `LUMA_INPUT_DEVICE_` constants

The kind of device a player plays with.

| Name | Description |
|---|---|
| `LUMA_INPUT_DEVICE_NONE = 0` | Nobody plays this player, or the host samples no controls. |
| `LUMA_INPUT_DEVICE_KEYBOARD_MOUSE = 1` |  |
| `LUMA_INPUT_DEVICE_PAD = 2` | A controller: Xbox, PlayStation, Switch, Steam, a generic pad. |
| `LUMA_INPUT_DEVICE_TOUCH = 3` | A phone's on-screen controls. |
| `LUMA_INPUT_DEVICE_MOTION = 4` | A Wii Remote. |

### `LUMA_INPUT_MOTION_` constants

1.6. Which motion fields hold a value (bits).

| Name | Description |
|---|---|
| `LUMA_INPUT_MOTION_TILT = 1u << 0` |  |
| `LUMA_INPUT_MOTION_ROLL = 1u << 1` |  |
| `LUMA_INPUT_MOTION_DISTANCE = 1u << 2` |  |
| `LUMA_INPUT_MOTION_GYRO = 1u << 3` | Motion only: `LumaInputMotion`.gyro. |
| `LUMA_INPUT_MOTION_ACCEL = 1u << 4` | Motion only: `LumaInputMotion`.accel. |

### `LUMA_INPUT_MOUSE_` constants

| Name | Description |
|---|---|
| `LUMA_INPUT_MOUSE_LEFT = 1u << 0` |  |
| `LUMA_INPUT_MOUSE_RIGHT = 1u << 1` |  |
| `LUMA_INPUT_MOUSE_MIDDLE = 1u << 2` |  |
| `LUMA_INPUT_MOUSE_X1 = 1u << 3` |  |
| `LUMA_INPUT_MOUSE_X2 = 1u << 4` |  |

### `LUMA_INPUT_TEXT_` constants

What a text request takes.

| Name | Description |
|---|---|
| `LUMA_INPUT_TEXT_ANY = 0` |  |
| `LUMA_INPUT_TEXT_NUMBER = 1` | Digits, one leading minus and one point. |
| `LUMA_INPUT_TEXT_NAME = 2` | No line breaks, no tabs, no control characters (a file or a player's name). |

### `LUMA_INPUT_EVENT_` constants

The input events (`LumaEvent`.kind).

| Name | Description |
|---|---|
| `LUMA_INPUT_EVENT_DEVICE = 1` | A player's device kind changed (watch_device): `value` the new `LUMA_INPUT_DEVICE_`*, `flags` the player. |
| `LUMA_INPUT_EVENT_TEXT = 2` | A text request ended (text_request), `handle` the request: status `LUMA_OK` with `data` the UTF-8 text (no 0 at its end; `data_size` its bytes, `value` its code points), or `LUMA_E_CANCELLED` (the player canceled it, the mod did, another request took the keyboard, or the window lost the keyboard) with no data. |
| `LUMA_INPUT_EVENT_REPORT = 3` | A raw report from an open device (input.dev open): `handle` the device, `data` the report as the device sent it (its report id first), `value` the reports dropped before it (0 normally), `flags` 1 when it was cut to `LUMA_INPUT_REPORT_MOST`; or status `LUMA_E_CLOSED` once when the device went away (no event after). |

### `LUMA_INPUT_ICONS_` constants

1.6. The family a controller's button pictures belong to.

| Name | Description |
|---|---|
| `LUMA_INPUT_ICONS_KEYBOARD = 0` |  |
| `LUMA_INPUT_ICONS_XBOX = 1` |  |
| `LUMA_INPUT_ICONS_SWITCH = 2` |  |
| `LUMA_INPUT_ICONS_PLAYSTATION = 3` |  |
| `LUMA_INPUT_ICONS_STEAM = 4` |  |
| `LUMA_INPUT_ICONS_GENERIC = 5` |  |

### `LUMA_INPUT_CAN_` constants

1.6. What a controller has (bits).

| Name | Description |
|---|---|
| `LUMA_INPUT_CAN_RUMBLE = 1u << 0` |  |
| `LUMA_INPUT_CAN_HD_RUMBLE = 1u << 1` | `rumble_ex`'s frequencies reach it. |
| `LUMA_INPUT_CAN_LIGHT = 1u << 2` | `set_light` reaches it. |
| `LUMA_INPUT_CAN_GYRO = 1u << 3` |  |
| `LUMA_INPUT_CAN_TOUCH = 1u << 4` |  |

### `LUMA_INPUT_MOD_` constants

1.6. The modifiers held with a key (bits).

| Name | Description |
|---|---|
| `LUMA_INPUT_MOD_SHIFT = 1u << 0` |  |
| `LUMA_INPUT_MOD_CTRL = 1u << 1` |  |
| `LUMA_INPUT_MOD_ALT = 1u << 2` |  |

## Structures

### `LumaInputState`

An action this game frame. `pressed` and `released` hold for the one frame the action went down or up; a press and a release inside one frame give both, with `down` as the frame ends.

Its size in version 1.0 is 24 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputState)` as the mod was built. |
| `uint8_t down` | 1 while held. |
| `uint8_t pressed` | 1 the frame it went down. |
| `uint8_t released` | 1 the frame it went up. |
| `uint8_t bound` | 1: the player bound it in Controls; 0: it follows its game control. |
| `float value` | 0 to 1: a trigger or stick bound to it pressed this far; 1 or 0 for a key or button. |
| `uint64_t frames` | Game frames it has been down (0 while up). |

### `LumaInputGame`

A player's controller in one game frame, as the game reads it.

Its size in version 1.1 is 28 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputGame)` as the mod was built. |
| `uint32_t buttons` | `LUMA_INPUT_BUTTON_`* held. |
| `float stick_x` | The move stick, -1 to 1: right. |
| `float stick_y` | -1 to 1: up. |
| `float pointer_x` | Where the player points, -1 to 1 across the picture: right (pointer_on). |
| `float pointer_y` | -1 to 1: down. |
| `uint8_t pointer_on` | 1: the player points at the picture. |
| `uint8_t shake` | 1: a spin this read (a shake of either hand). |
| `uint8_t device` | `LUMA_INPUT_DEVICE_`*; read only (inject ignores it). |
| `uint8_t injected` | 1: a mod supplied it (input.inject); read only. |
| `uint32_t motion` | 1.6. `LUMA_INPUT_MOTION_`*: which of the fields below hold a measure (inject: which to use). |
| `float tilt[3]` | TILT: the main hand's lean from the player's neutral, a direction: right, forward, upright; (0, 0, 1) at rest. Star Ball and Manta Ray riding read it. |
| `float sub_tilt[3]` | TILT: the sub hand's. |
| `float roll[2]` | ROLL: the pointer's roll as the screen sees it, a unit vector, (1, 0) level. |
| `float distance` | DISTANCE: from the screen, in sensor bar widths. |

### `LumaInputLook`

1.4. The main player's look in one game frame (look).

Its size in version 1.4 is 20 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputLook)` as the mod was built. |
| `float yaw` | Radians turned right this frame (left negative), times the asking mod's look scale (1: none). |
| `float pitch` | Radians it turned up (down negative). |
| `uint32_t on` | 1: the look holds the controls this frame (look_mode on, in play, the window in front, no menu). |
| `uint32_t device` | `LUMA_INPUT_DEVICE_`* that turned it last; 0 before any. |

### `LumaInputMouse`

1.5. The mouse in one frame (mouse_state).

Its size in version 1.5 is 28 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputMouse)` as the mod was built. |
| `float x, y` | The cursor in layout units: the 16:9 screen space ui uses (0 to 1216 across, 0 to 684 down at 16:9; wider windows widen it as ui does). |
| `float dx, dy` | Window pixels it moved this frame. |
| `uint32_t buttons` | `LUMA_INPUT_MOUSE_`* held, a bit each. |
| `uint32_t over_window` | 1: the cursor is over the game's picture. |

### `LumaInputTextRequest`

Its size in version 1.1 is 24 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputTextRequest)` as the mod was built. |
| `uint32_t kind` | `LUMA_INPUT_TEXT_`*. |
| `uint32_t max_length` | Code points, 1 to `LUMA_INPUT_TEXT_MOST`. |
| `uint32_t reserved` | 0. |
| `const char* initial` | UTF-8 the field starts with (cut to max_length); null: empty. |

### `LumaInputRumble`

1.6. Rumble with each motor on its own (rumble_ex).

24 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputRumble)`. |
| `float low` | 0 to 1: the low (heavy, left) motor. |
| `float high` | 0 to 1: the high (light, right) motor. |
| `float low_hz` | HD rumble only: 41 to 626; 0: 160. |
| `float high_hz` | HD rumble only: 82 to 1252; 0: 320. |
| `float seconds` | 0 to 10 of game time; both motors 0 stops it. |

### `LumaInputMotion`

1.6. A player's motion sensors now (motion).

68 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputMotion)`. |
| `uint32_t has` | `LUMA_INPUT_MOTION_`*. |
| `float gyro[3]` | GYRO: turn rate in radians a second: pitch (about the pad's right), yaw (about up), roll. |
| `float accel[3]` | ACCEL: in g: right, up out of the face, toward the player. |
| `float tilt[3]` | TILT: as `LumaInputGame`.tilt. |
| `float sub_tilt[3]` | TILT. |
| `float roll[2]` | ROLL: a Wii Remote's pointer roll. |
| `float distance` | DISTANCE: a Wii Remote's, sensor bar widths. |

### `LumaInputTouch`

1.6. The touchpad of a PlayStation or Steam controller (touch).

16 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputTouch)`. |
| `uint32_t down` | 1: a finger is on it. |
| `float x, y` | Where, 0 to 1 across it, from the left and from the top; 0 while up. |

### `LumaInputController`

1.6. A player's controller (controller_info).

88 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputController)`. |
| `uint32_t icons` | `LUMA_INPUT_ICONS_`*. |
| `uint32_t capabilities` | `LUMA_INPUT_CAN_`*. |
| `int32_t battery` | Percent, 0 to 100; -1: it does not say. |
| `uint32_t charging` | 1: on its cable and charging. |
| `uint32_t wireless` | 1: Bluetooth or a radio receiver. |
| `char model[LUMA_INPUT_MODEL_MOST]` | The name the system gives it, to show; its kind is `icons`. UTF-8, ends in 0. |

### `LumaInputKey`

1.6. A keyboard key's state (key_state).

20 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputKey)`. |
| `uint32_t down` | 1: held. |
| `uint32_t just_pressed` | 1: went down this game frame. |
| `uint32_t released` | 1: went up this game frame. |
| `uint32_t modifiers` | `LUMA_INPUT_MOD_`* held. |

### `LumaInputDeviceInfo`

Its size in version 1.0 is 400 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaInputDeviceInfo)` as the mod was built. |
| `uint16_t vendor` | USB vendor id. |
| `uint16_t product` | USB product id. |
| `uint16_t usage_page` | Its top collection's HID usage page and usage (1/5: a game pad). |
| `uint16_t usage` |  |
| `uint16_t version` | Release number. |
| `uint16_t input_bytes` | Its longest input report, with the report id byte. |
| `char name[128]` | The product's name, UTF-8 (may be empty). |
| `char path[256]` | What `open` takes: valid while it stays plugged in. |

## `input` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `action`

```lumascript
input.action(id: text) -> input.Action?
```

```c
int32_t action(const LumaMod* mod, const char* id, LumaInputAction* out);
```

Call it on the game thread. The mod's action `id` (its key option's key) into `*out`. `LUMA_OK`; `LUMA_E_NOT_FOUND` when the mod's luma.json has no key option of that key (an answer, not reported); a null id or out: `LUMA_E_ARGUMENT` (reported) (`Service.Argument`).

### `read`

```lumascript
input.read(action: input.Action) -> input.State
```

```c
int32_t read(const LumaMod* mod, LumaInputAction action, LumaInputState* out);
```

Call it on the game thread. The action's state this game frame into `*out`. `LUMA_OK`; an action that is neither this mod's nor one of a mod that needs it (a library reads its users' actions): `LUMA_E_HANDLE` (reported) (`Service.Handle`); a null out: `LUMA_E_ARGUMENT`, a size below 1.0's: `LUMA_E_ARGUMENT` (`Service.StructSize`), both reported. While the player is in a menu of the host (Settings, the HOME menu) every action reads up.

### `game`

```lumascript
input.game(player: u32) -> input.Game?
```

```c
int32_t game(const LumaMod* mod, uint32_t player, LumaInputGame* out);
```

Needs `input` 1.1 or later.

Call it on the game thread. What the game got from `player`'s controller at its last read, after the player's bindings and any injection, into `*out` (`device` NONE: no device gives it, as in the headless host). `LUMA_OK`; `LUMA_E_ABSENT` when the game has not read that player (the co-star while nobody plays it): `*out` zeroed but its size; a player past `LUMA_INPUT_PLAYERS`, a null out or a size below 1.1's: `LUMA_E_ARGUMENT` (reported).

### `game_raw`

```lumascript
input.game_raw(player: u32) -> input.Game?
```

```c
int32_t game_raw(const LumaMod* mod, uint32_t player, LumaInputGame* out);
```

Needs `input` 1.1 or later.

Call it on the game thread. As `game`, but the player's own controller while a mod injects (what the player does, which the game does not get); the same as `game` otherwise.

### `device`

```lumascript
input.device(player: u32) -> u32
```

```c
int32_t device(const LumaMod* mod, uint32_t player, uint32_t* out);
```

Needs `input` 1.1 or later.

Call it on the game thread. The kind of device `player` plays with into `*out` (`LUMA_INPUT_DEVICE_`*; NONE when nobody does or the host samples no controls). `LUMA_OK`; a bad player or a null out: `LUMA_E_ARGUMENT` (reported).

### `watch_device`

```lumascript
input.watch_device(fn(e: input.Event)?)
```

```c
int32_t watch_device(const LumaMod* mod, LumaEventFn fn, void* user);
```

Needs `input` 1.1 or later.

Call it on the game thread. fn(user, event) at a frame's start each time a player's device kind changes (`LUMA_INPUT_EVENT_DEVICE`, the latest kind when it changed twice between frames); a null fn stops it. One watch a mod: a second replaces the first. `LUMA_OK`.

Events: `DEVICE(value, flags)`.

### `text_request`

```lumascript
input.text_request(request: input.TextRequest, fn(e: input.TextEvent)) -> input.Request?
wait input.text_request(request: input.TextRequest) -> text?
```

```c
int32_t text_request(const LumaMod* mod, const LumaInputTextRequest* request, LumaEventFn fn, void* user, LumaHandle* out);
```

Needs `input` 1.1 or later.

Call it on the game thread. Opens the system keyboard (and its input method: composition, candidates) for the player to type; the game's controls are held while it is open (the game reads a controller at rest, every action reads up). The text arrives as `LUMA_INPUT_EVENT_TEXT` through fn when the player confirms (Enter) or cancels (Escape). `*out`: the request. `LUMA_PENDING`; a TEXT event follows (to fn), closed after its event. One request open at once in the game: a new one ends the open one CANCELLED. `LUMA_E_ABSENT` where the host has no text entry ; a null request, fn or out, a size below 1.1's, a bad kind, max_length 0 or past `LUMA_INPUT_TEXT_MOST`, or an initial that is not UTF-8: `LUMA_E_ARGUMENT` (reported).

In a task, `wait` gives the `TEXT` event's result instead of calling a closure.

### `text_peek`

```lumascript
input.text_peek(request: input.Request) -> (text, u32)
```

```c
int32_t text_peek(const LumaMod* mod, LumaHandle request, char* buffer, uint32_t size, uint32_t* length, uint32_t* caret);
```

Needs `input` 1.1 or later.

Call it on the game thread. The open request's text so far (for the mod to draw the field): up to size - 1 bytes of UTF-8 and a 0 into buffer (cut on a code point), its whole length in bytes into *length and the caret in code points into *caret (each may be null). `LUMA_OK`; a request that is not this mod's open one: `LUMA_E_HANDLE` (reported); a null buffer with size above 0: `LUMA_E_ARGUMENT` (reported).

### `text_cancel`

```lumascript
input.text_cancel(request: input.Request)
```

```c
int32_t text_cancel(const LumaMod* mod, LumaHandle request);
```

Needs `input` 1.1 or later.

Call it on the game thread. Ends the mod's open request: its event comes CANCELLED. `LUMA_OK`; one that is not its open one: `LUMA_E_HANDLE` (reported).

### `rumble`

```lumascript
input.rumble(player: u32, strength: f32, seconds: f32) -> bool
```

```c
int32_t rumble(const LumaMod* mod, uint32_t player, float strength, float seconds);
```

Needs `input` 1.1 or later.

Call it on the game thread. Shakes `player`'s controller at `strength` (0 to 1) for `seconds` (at most 10) of game time, beside the game's own rumble (the stronger wins); a later call replaces the mod's earlier one, strength 0 stops it. The player's Vibration setting scales it as it does the game's. `LUMA_OK`; `LUMA_E_ABSENT` when the player's device has no motor (a keyboard, a phone's screen) or the host drives none; a bad player, a strength or seconds not a number, below 0 or past their most: `LUMA_E_ARGUMENT` (reported).

### `pointer_source`

```lumascript
input.pointer_source(pad: input.Pad, kind: input.PointerSource, sensitivity: f32) -> bool
```

```c
int32_t pointer_source(const LumaMod* mod, LumaInputPad pad, LumaInputPointerSource kind, float sensitivity);
```

Needs `input` 1.2 or later.

Call it on the game thread. What aims `pad`'s pointer from the next read: only `kind` moves it (the others are not read for it), until a mod sets another, `LUMA_INPUT_POINTER_SOURCE_PLAYER` gives it back to the player's controls, or the mod that set it stops. `sensitivity` (above 0, at most 8) for GYRO, else ignored. The player's settings (invert, speeds, recenter) still apply. `LUMA_OK`; `LUMA_E_ABSENT` when the player has no such device now (no Wii Remote for INFRARED, no controller with a gyro for GYRO, no mouse for MOUSE, no controller for STICK), or for pad 1 (the co-star's pointer follows its own controller); a pad past 1, an unknown kind or a GYRO sensitivity out of range: `LUMA_E_ARGUMENT` (reported).

### `user_action`

```lumascript
input.user_action(of: u64, id: text) -> input.Action?
```

```c
int32_t user_action(const LumaMod* mod, uint64_t of, const char* id, LumaInputAction* out);
```

Needs `input` 1.3 or later.

Call it on the game thread. As `action`, the action `id` of the mod `of` (a mod as LumaScript's caller() gives it: its `LumaMod` pointer as a number), so a library starts what a mod using it defines by that mod's own keys; `read` reads it. `of` must be running and be `mod` itself or name `mod` in its luma.json `needs`. `LUMA_OK`; `LUMA_E_NOT_FOUND` when `of` has no key option of that key (an answer, not reported); any other `of`: `LUMA_E_DENIED` (reported) (`Mods.KitNotNeeded`); a null id or out: `LUMA_E_ARGUMENT` (reported).

### `look_mode`

```lumascript
input.look_mode(pad: input.Pad, on: i32, scale: f32) -> bool
```

```c
int32_t look_mode(const LumaMod* mod, LumaInputPad pad, int32_t on, float scale);
```

Needs `input` 1.4 or later.

Call it on the game thread. A first-person look for `pad` (`LUMA_INPUT_PAD_MAIN`) on (`on` 1) or off (0). While on and the game is in play with its window in front and no menu over it (a pause, the HOME menu, the settings, text being typed): - the window holds the mouse: its cursor hidden and kept inside, its moves turning the view by their own counts; - the pointer stick and the pointer keys turn it at the player's pointer speed, a controller's gyro (when it points) as far as the controller turns, a controller's touch surface and a phone's finger by their travel; - the pointer stays at the picture's middle: the game's pointer is the crosshair (Star Bits are aimed by looking). A menu or the window losing focus gives the mouse back until play resumes. `scale` (above 0, at most 8) times every turn the mod reads: a mod's sensitivity option. Each mod's on is kept: the newest holds, and its off or its mod's end gives the look to the mod on before it. `LUMA_OK`; a pad other than `LUMA_INPUT_PAD_MAIN`, a scale out of range with on: `LUMA_E_ARGUMENT` (reported); no memory: `LUMA_E_MEMORY`.

### `look`

```lumascript
input.look(pad: input.Pad) -> input.Look
```

```c
int32_t look(const LumaMod* mod, LumaInputPad pad, LumaInputLook* out);
```

Needs `input` 1.4 or later.

Call it on the game thread. The main player's look this game frame (the turn the game's read of the controller carries): It returns `LUMA_OK` and sets `*out`; yaw and pitch 0 while no look is on or nothing turned it. A pad other than `LUMA_INPUT_PAD_MAIN`, a null out: `LUMA_E_ARGUMENT` (reported); an out smaller than 1.4's: `LUMA_E_ARGUMENT` (reported) (`Service.StructSize`).

### `mouse_wheel`

```lumascript
input.mouse_wheel() -> f32
```

```c
int32_t mouse_wheel(const LumaMod* mod, float* out);
```

Needs `input` 1.5 or later.

Call it on the game thread. The mouse wheel's notches this frame into `*out`, up and away positive (a touchpad's scroll in notches, fractions kept). 0 on a device without a mouse, or while a host menu is open. `LUMA_OK`; a null out: `LUMA_E_ARGUMENT` (reported).

### `mouse_state`

```lumascript
input.mouse_state() -> input.Mouse?
```

```c
int32_t mouse_state(const LumaMod* mod, LumaInputMouse* out);
```

Needs `input` 1.5 or later.

Call it on the game thread. The mouse this frame into `*out`. `LUMA_OK`; a device without a mouse: `LUMA_E_ABSENT` (an answer, not reported); a null out, an out smaller than 1.5's: `LUMA_E_ARGUMENT` (reported) (`Service.StructSize`). Buttons read 0 while a host menu is open.

### `capture_game_input`

```lumascript
input.capture_game_input(on: i32)
```

```c
int32_t capture_game_input(const LumaMod* mod, int32_t on);
```

Needs `input` 1.5 or later.

Call it on the game thread. `on` 1: the game (Mario, the camera, the game's menus) reads a controller at rest while this mod's own actions, game_raw, the mouse and look keep reading the player; 0 lets go. Each mod's on is kept: the newest holds, and its off or its mod's end gives it to the mod on before it (as look_mode). Let go while Settings or the HOME menu is open, held again after. `LUMA_OK`; `on` other than 0 or 1: `LUMA_E_ARGUMENT` (reported).

### `seats`

```lumascript
input.seats(players: u32)
```

```c
int32_t seats(const LumaMod* mod, uint32_t players);
```

Needs `input` 1.6 or later.

Call it on the game thread. How many players have a controller of their own: 1 (as without a mod: every controller drives player 0, co-star mode's aside) to 4. With 2 or more, the controllers attached after the first become players 1, 2, 3 and stop driving player 0; read them with game(1..3) and drive extra players with player.set_input. The newest mod's number holds; 1, or its mod's end, gives it back to the mod before it. `LUMA_OK`; 0 or above 4: `LUMA_E_ARGUMENT` (reported).

### `set_light`

```lumascript
input.set_light(player: u32, red: u32, green: u32, blue: u32) -> bool
```

```c
int32_t set_light(const LumaMod* mod, uint32_t player, uint32_t red, uint32_t green, uint32_t blue);
```

Needs `input` 1.6 or later.

Call it on the game thread. The color of the light bar of `player`'s controller (a DualSense's or DualShock 4's), each 0 to 255, until light_off or the mod's end; the newest mod's color holds. It shows while Nebula is in front. `LUMA_OK`; a controller without a light: `LUMA_E_ABSENT` (an answer; the color is kept for one that has it); a player of `LUMA_INPUT_PLAYERS` or more, a color above 255: `LUMA_E_ARGUMENT` (reported).

### `light_off`

```lumascript
input.light_off(player: u32)
```

```c
int32_t light_off(const LumaMod* mod, uint32_t player);
```

Needs `input` 1.6 or later.

Call it on the game thread. `player`'s light is the game's again. `LUMA_OK`.

### `rumble_ex`

```lumascript
input.rumble_ex(player: u32, rumble: input.Rumble) -> bool
```

```c
int32_t rumble_ex(const LumaMod* mod, uint32_t player, const LumaInputRumble* rumble);
```

Needs `input` 1.6 or later.

Call it on the game thread. As rumble, with the two motors (and HD rumble's frequencies) apart. It plays beside the game's own rumble, which stands back while this is stronger. `LUMA_OK`; a device without a motor: `LUMA_E_ABSENT`; a bad player, strength, frequency or time, a size below 24: `LUMA_E_ARGUMENT` (reported).

### `motion`

```lumascript
input.motion(player: u32) -> input.Motion?
```

```c
int32_t motion(const LumaMod* mod, uint32_t player, LumaInputMotion* out);
```

Needs `input` 1.6 or later.

Call it on the game thread. `player`'s motion now. `LUMA_OK`; nothing to measure with: `LUMA_E_ABSENT` (has 0).

### `touch`

```lumascript
input.touch(player: u32) -> input.Touch?
```

```c
int32_t touch(const LumaMod* mod, uint32_t player, LumaInputTouch* out);
```

Needs `input` 1.6 or later.

Call it on the game thread. `player`'s touchpad. `LUMA_OK`; no controller with one: `LUMA_E_ABSENT`.

### `controller_info`

```lumascript
input.controller_info(player: u32) -> input.Controller?
```

```c
int32_t controller_info(const LumaMod* mod, uint32_t player, LumaInputController* out);
```

Needs `input` 1.6 or later.

Call it on the game thread. The controller `player` plays with. `LUMA_OK`; keyboard, touch screen or nobody: `LUMA_E_ABSENT`.

### `key_state`

```lumascript
input.key_state(key: text) -> input.Key?
```

```c
int32_t key_state(const LumaMod* mod, const char* key, LumaInputKey* out);
```

Needs `input` 1.6 or later.

Call it on the game thread. The keyboard key named `key` (the names a key option takes: "A", "F5", "Space", "LeftShift"). While Settings or the HOME menu is open, text is being typed or Nebula is not in front, every key reads up. There is no history and no text. The first call asks Nebula to start reading, and can answer `LUMA_E_ABSENT` until the next frame (motion, touch and controller_info do the same). `LUMA_OK`; a device without a keyboard: `LUMA_E_ABSENT`; a name that is no key: `LUMA_E_NOT_FOUND`; a null argument or a size below 20: `LUMA_E_ARGUMENT` (reported).

## `input.inject` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `begin`

```lumascript
inject.begin(player: u32) -> inject.Inject?
```

```c
int32_t begin(const LumaMod* mod, uint32_t player, LumaInputInject* out);
```

Call it on the game thread. From the game's next read on, the mod supplies `player`'s controller: `*out` the injection. `LUMA_OK`; `LUMA_E_BUSY` when a mod injects that player already (an answer); a bad player or a null out: `LUMA_E_ARGUMENT` (reported).

### `set`

```lumascript
inject.set(injection: inject.Inject, state: input.Game)
```

```c
int32_t set(const LumaMod* mod, LumaInputInject injection, const LumaInputGame* state);
```

Call it on the game thread. What the game reads at its next read of that player: buttons (bits past `LUMA_INPUT_BUTTONS_ALL` are dropped), stick, pointer and shake; `device` and `injected` are not read. A read the mod set nothing for gets a controller at rest, not the last one (a mod that stops calling holds no button). A stick or pointer value that is not a number reads 0 and one past 1 reads 1, said once a call (`Service.Argument`), the call still `LUMA_OK`. `LUMA_OK`; an injection that is not this mod's open one: `LUMA_E_HANDLE`; a null state or a size below 1.1's `LumaInputGame`: `LUMA_E_ARGUMENT`; both reported.

### `end`

```lumascript
inject.end(injection: inject.Inject)
```

```c
int32_t end(const LumaMod* mod, LumaInputInject injection);
```

Call it on the game thread. The player's own controller again from the next read. `LUMA_OK`; `LUMA_E_HANDLE` as set. A mod taken out ends its injections.

## `input.dev` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `list`

```lumascript
dev.list() -> list<input.DeviceInfo>?
```

```c
int32_t list(const LumaMod* mod, LumaInputDeviceInfo* out, uint32_t capacity, uint32_t* found);
```

Call it on the game thread. The HID devices plugged in now, up to `capacity` into out[] (each with its size set by the mod), and how many there are into *found (may exceed capacity; at most `LUMA_INPUT_DEVICES_MOST`). The system's keyboards and mice are not listed (it keeps them). `LUMA_OK`; `LUMA_E_ABSENT` on a platform or host that gives no raw devices ; a null found, a null out with capacity above 0, or a size below 1.0's in an entry: `LUMA_E_ARGUMENT` (reported).

### `open`

```lumascript
dev.open(path: text, fn(e: dev.Event)) -> dev.Request?
```

```c
int32_t open(const LumaMod* mod, const char* path, LumaEventFn fn, void* user, LumaHandle* out);
```

Call it on the game thread. Opens the device at `path` (from list) to read: each input report it sends arrives through fn as `LUMA_INPUT_EVENT_REPORT` at a frame's start, in order (64 kept between frames; past that the oldest is dropped and counted on the next event). `*out` the device. `LUMA_OK`; `LUMA_E_NOT_FOUND` (unplugged, or not a HID path), `LUMA_E_BUSY` (another program holds it); `LUMA_E_LIMIT` (`LUMA_INPUT_DEV_OPEN_MOST` open) (reported); `LUMA_E_ABSENT` as list; a null or empty path, fn or out: `LUMA_E_ARGUMENT` (reported).

Events: `REPORT(socket, status, data, value, flags)`.

### `write`

```lumascript
dev.write(device: dev.Request, data: bytes) -> bool
```

```c
int32_t write(const LumaMod* mod, LumaHandle device, const void* data, uint32_t size);
```

Call it on the game thread. Sends an output report (its report id first, 0 when the device numbers none). `LUMA_OK`; `LUMA_E_IO` when the device refused it; `LUMA_E_HANDLE` (not this mod's open device), a null data, size 0 or past `LUMA_INPUT_REPORT_MOST`: `LUMA_E_ARGUMENT`; both reported.

### `close`

```lumascript
dev.close(device: dev.Request)
```

```c
int32_t close(const LumaMod* mod, LumaHandle device);
```

Call it on the game thread. Closes it; no event comes after. `LUMA_OK`; `LUMA_E_HANDLE` as write. A mod taken out closes its own.

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
