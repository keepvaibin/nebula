---
title: mii service
shortTitle: mii
intro: Read the player's Miis, put a Mii's head on an actor, change its face and draw its picture.
contentType: reference
---

## About the mii service

The `mii` service gives a mod the Miis the player imported into Nebula. A mod can list them, find one by its ID, put its head on any actor, change the head's expression or face parts, get its face as a picture, and learn when the library changes.

A head follows the actor's base or one of its joints (moving and turning as the joint does), is lit by the scene's lights as the game's own Mii characters are, and blinks by itself. Without ray tracing it adds no shadow of its own to the actor's. It is shown while its actor is, and ends with its actor, its scene or its mod.

With the Ray Traced look the head is part of the traced scene like any other object: it casts its shadow, water and mirrors show it, and it can be seen through glass and water. The lenses of sunglasses are solid in this look. Your mod does not need to do anything for ray tracing.

A Mii's ID is 16 lower-case hex digits and stays the same for as long as the Mii is in the library. An empty ID (`""`) means no Mii. A head whose Mii is removed keeps its face until you detach it.

| | |
|---|---|
| Name | `mii` |
| Version | 1.1 |
| Permission | None |
| C import | `LUMA_SERVICE(slot, "mii", "1.1")` |
| Header | `native/include/luma_mii.h` |
| LumaScript | `use svc.mii` |

## Example

This script puts the first Mii's head over the player and makes it smile. A whole mod with a model, a life counter picture and a test is in `docs/modding/examples/mii-character`.

```lumascript
use svc.mii

var head: mii.Head? = none

on frame {
    guard let player = MarioAccess::getPlayerActor() else { return }
    guard let who = mii.at(0) else { return } // no Mii imported
    if head == none {
        head = mii.attach_head(player, who.id, "Head", mii.Place { offset: vec3(0.0, 120.0, 0.0), turn: vec3(0.0, 0.0, 0.0) })
        if let h = head {
            mii.set_expression(h, mii.Expression.Smile)
        }
    }
}
```

A head handle ends with its scene. To put the head on again in the next scene, set your variable to `none` when the player is made anew, for example in a `hook after MarioActor::init2(pos, rot, anim)`.

## Placing a head

A place's offset is in the game's units and its turn in degrees, in the model's own axes as the model stands in its rest pose: +Y is up and +Z is the way the model faces, on every joint. A head with no turn on the joint `"Head"` is upright, faces the way the player does and nods as the joint nods. A turn of `vec3(0.0, 180.0, 0.0)` faces it the other way.

## Height, build and the body

The head and the picture take everything a Mii's face has from the Mii itself: skin tone, face shape and wrinkles or make-up, hair and its color and flip, eyebrows, eyes and their color, nose, mouth and its color, mustache and beard, glasses, mole, and every size, place and turn of those. An expression or a face override changes only the parts it names; a part's lift, turn and size are changed from the Mii's own values, and stop at the end of their range.

The game has no Mii body, so height and build show nowhere on their own. `mii.Info` gives both as numbers from 0 to 1 (`height`: 0 shortest, 1 tallest; `build`: 0 slightest, 1 heaviest), for a mod to size its own body:

```lumascript
use kit.player.character
use svc.content.model as cm
use svc.mii

// The character's model in the height and build of `who`, and `head`, on the player's joint "Head", at its new height.
fn size_body(player: MarioActor, who: mii.Info, head: mii.Head) {
    guard let body = character.current_model() else { return } // the game's own Mario
    let tall = 0.8 + 0.4 * who.height
    let wide = 0.8 + 0.4 * who.build
    cm.set_place(body, cm.Pose { pos: vec3(0.0, 0.0, 0.0), rot: vec3(0.0, 0.0, 0.0), scale: vec3(wide, tall, wide) })
    if let neck = cm.joint_pose(player, "Head") {
        let up = (tall - 1.0) * length(neck.pos - player.mPosition)
        mii.set_place(head, mii.Place { offset: vec3(0.0, up, 0.0), turn: vec3(0.0, 0.0, 0.0) })
    }
}
```

`content.model`'s [`set_place`](content-model.md#set_place) sizes the model as a whole from the character's feet, on top of the animation it plays. The player's own joints stay where they were, so a head on one of them does not rise with the body: the last lines raise it by as much as the body grew. Call this once when the character or the Mii changes, with the player standing. Both places last until they are set again.

## Miis from newer consoles

The library holds Wii Miis. A Mii imported from a 3DS, a Wii U, a Switch or a Mii maker is converted when it is imported, and a mod sees the converted Mii:

* Parts the Wii has stay, with their colors, sizes, places and turns.
* A hair, eye, eyebrow, nose, mouth or glasses the Wii lacks becomes the Wii's nearest one, and so does a color outside the Wii's list.
* The Wii has one facial feature where the newer consoles have wrinkles and make-up: the Mii keeps the wrinkles where the Wii has them, else the make-up, else the nearest.
* A size past the Wii's largest becomes the Wii's largest.

## Expressions

| Name | Face |
|---|---|
| `Normal` | The Mii's own face. |
| `Smile` (also `Happy`) | `^ ^` eyes. |
| `Anger` (also `Angry`) | Angled brows and eyes, a cross mouth. |
| `Sorrow` | Drooped brows and eyes, a turned-down mouth. |
| `Surprise` (also `Surprised`) | Raised brows, wide eyes. |
| `Blink` | Eyes shut. |
| `OpenMouth` | An open O mouth. |
| `Excited` | `^ ^` eyes and a big toothy smile. |
| `Shocked` | Raised brows, wide eyes, an open O mouth. |
| `Hurt` | Wincing eyes and a grimace. |
| `Sleep` | Eyes shut and a gentle smile. |
| `Determined` | Angled brows and a sure smirk. |

Automatic blinking shuts the eyes of any expression for a tenth of a second, then gives the expression back. `Blink` and `Sleep` have them shut already.

## Face parts

`set_face_override` changes single parts over any expression. The part numbers are the Wii's own. These are the ones most often wanted:

| `eye_type` | Eyes | `mouth_type` | Mouth |
|---|---|---|---|
| 48 | Happy `^ ^` | 14 | Big toothy grin |
| 49 | Wide, surprised | 22 | Open cheering grin |
| 26 | Shut, a line (blink) | 24 | Big open O |
| 47 | Wince `> <` | 2 | Small o |
| 23 | Shut, with lashes | 16 | Gritted teeth, a grimace |
| 14 | Dashes | 8 | Wavy |
| | | 10 | Angry |
| | | 12 | Sorrow, a zigzag |
| | | 19 | Gentle smile |
| | | 15 | Sure smirk |
| | | 23 | Flat |

Eyes run from 0 to 49, eyebrows from 0 to 23 (23 is no eyebrow) and mouths from 0 to 24. A number outside its range is refused and the face stays as it was.

Each head keeps up to 16 faces made, so changing back and forth shows in the same frame. Past 16, the face used longest ago is made again when you next show it.

## `mii` functions

### `count`

```lumascript
mii.count() -> u32
```

```c
int32_t (*count)(const LumaMod* mod, uint32_t* out);
```

How many Miis the library has now.

### `at`

```lumascript
mii.at(index: u32) -> mii.Info?
```

```c
int32_t (*at)(const LumaMod* mod, uint32_t index, LumaMiiInfo* out);
```

The Mii at `index`, from 0 to `count() - 1`, in the library's order. Past the end it is `none`.

A `mii.Info` holds `id`, `name`, `is_female`, `favorite_color_rgba`, `favorite_color_hex` (`"#RRGGBB"`), `height` and `build`.

### `find`

```lumascript
mii.find(id: text) -> mii.Info?
```

```c
int32_t (*find)(const LumaMod* mod, const char* id, LumaMiiInfo* out);
```

The Mii with the ID `id`. `""`, or an ID no Mii has, is `none`.

### `attach_head`

```lumascript
mii.attach_head(actor: LiveActor, id: text, joint: text, place: mii.Place?) -> mii.Head?
```

```c
int32_t (*attach_head)(const LumaMod* mod, LumaActor actor, const char* id, const char* joint, const LumaPlace* place,
                       LumaMiiHead* out);
```

Puts the Mii's head on the joint `joint` of `actor`; `""` is the actor's base. The head moves and turns with the joint, blinks by itself and is shown while its actor is, from the next frame on. An unknown ID or a joint the model lacks gives `none`. A mod has at most 32 heads at once.

### `set_expression`

```lumascript
mii.set_expression(head: mii.Head, expr: mii.Expression)
```

```c
int32_t (*set_expression)(const LumaMod* mod, LumaMiiHead head, LumaMiiExpression expr);
```

The head's expression from now on. See [Expressions](#expressions).

### `set_face_override`

```lumascript
mii.set_face_override(head: mii.Head, face: mii.FaceOverride?)
```

```c
int32_t (*set_face_override)(const LumaMod* mod, LumaMiiHead head, const LumaMiiFaceOverride* face);
```

Replaces parts of the face over every expression until set again; `none` gives the expression's own face back. See [Face parts](#face-parts).

| Field | Values |
|---|---|
| `eye_type` | 0 to 49, or -1 to keep |
| `eye_rotate_delta` | -7 to 7 |
| `eyebrow_type` | 0 to 23, or -1 to keep |
| `eyebrow_y_delta` | -15 to 15, positive is lower |
| `eyebrow_rotate_delta` | -11 to 11 |
| `mouth_type` | 0 to 24, or -1 to keep |
| `mouth_scale_delta` | -8 to 8 |

A value outside its range is refused and nothing changes.

### `set_auto_blink`

```lumascript
mii.set_auto_blink(head: mii.Head, on: bool)
```

```c
int32_t (*set_auto_blink)(const LumaMod* mod, LumaMiiHead head, bool on);
```

Blinking by itself, on (as attached) or off.

### `show`

```lumascript
mii.show(head: mii.Head, on: bool)
```

```c
int32_t (*show)(const LumaMod* mod, LumaMiiHead head, bool on);
```

Shows or hides the head.

### `set_place`

```lumascript
mii.set_place(head: mii.Head, place: mii.Place)
```

```c
int32_t (*set_place)(const LumaMod* mod, LumaMiiHead head, const LumaPlace* place);
```

Moves the head on its joint. See [Placing a head](#placing-a-head).

### `set_scale`

```lumascript
mii.set_scale(head: mii.Head, scale: f32)
```

```c
int32_t (*set_scale)(const LumaMod* mod, LumaMiiHead head, float scale);
```

The head's size, 1 as attached; above 0 and at most 100.

### `detach_head`

```lumascript
mii.detach_head(head: mii.Head)
```

```c
int32_t (*detach_head)(const LumaMod* mod, LumaMiiHead head);
```

Takes the head away. Its handle ends.

### `icon`

```lumascript
mii.icon(id: text) -> draw.Texture?
```

```c
int32_t (*icon)(const LumaMod* mod, const char* id, LumaDrawTexture* out);
```

The Mii's face, 256 by 256 over nothing, as a `draw` texture of your mod. Pictures are made a few a frame, so it can be `none` for a frame or two: ask again. The same Mii gives the same texture.

### `icon_of`

```lumascript
mii.icon_of(id: text, expr: mii.Expression) -> draw.Texture?
```

```c
int32_t (*icon_of)(const LumaMod* mod, const char* id, LumaMiiExpression expr, LumaDrawTexture* out);
```

`icon` with an expression.

### `watch`

```lumascript
mii.watch(fn(e: mii.Event)?)
```

```c
int32_t (*watch)(const LumaMod* mod, LumaEventFn fn, void* user);
```

`fn` is called on the game thread once after the library changes; `e.kind` is `Changed` and `e.value` the number of Miis. A mod has one such function; `none` stops it.

### `export_bytes`

```lumascript
mii.export_bytes(id: text) -> bytes?
```

```c
int32_t (*export_bytes)(const LumaMod* mod, const char* id, const void** data, uint64_t* bytes);
```

1.1. The Wii Mii record of the Mii `id`: `LUMA_MII_RECORD_BYTES` (74) bytes, as a `.mii` file holds, good until the next call of `export_bytes`. Use it to send the player's Mii to other players, or to store it with a ghost.

The record holds the Mii's name, its creator's name, its birthday and its ID, which names the console that made it. It leaves this computer only if your mod sends it, which needs a `net` permission.

`LUMA_OK`; `""` or an ID no Mii has: `LUMA_E_NOT_FOUND` (not reported); a null id, data or bytes: `LUMA_E_ARGUMENT` (reported).

### `attach_head_bytes`

```lumascript
mii.attach_head_bytes(actor: LiveActor, data: bytes, joint: text, place: mii.Place?) -> mii.Head?
```

```c
int32_t (*attach_head_bytes)(const LumaMod* mod, LumaActor actor, const void* data, uint32_t size,
                             const char* joint, const LumaPlace* place, LumaMiiHead* out);
```

1.1. `attach_head` with the Mii given as a record, such as another player's. The record is not added to the library. Every head function works on the handle.

Bytes from a network can be anything. Bytes that are no Mii: `LUMA_E_FORMAT` (not reported). A null data or a size that is not 74: `LUMA_E_ARGUMENT` (reported). The other answers are `attach_head`'s.

### `icon_bytes`

```lumascript
mii.icon_bytes(data: bytes, expr: mii.Expression) -> draw.Texture?
```

```c
int32_t (*icon_bytes)(const LumaMod* mod, const void* data, uint32_t size, LumaMiiExpression expr,
                      LumaDrawTexture* out);
```

1.1. `icon_of` with the Mii given as a record. Call it in each frame that draws the picture, and do not keep the texture: a mod has at most `LUMA_MII_BYTE_ICONS_MOST` (64) of these pictures, and past that the one asked for longest ago is drawn over.

`LUMA_OK`; `LUMA_E_NOT_FOUND` until the picture is drawn; bytes that are no Mii: `LUMA_E_FORMAT`; a null data or out, a size that is not 74 or an unknown expression: `LUMA_E_ARGUMENT` (reported); no room for another picture this frame: `LUMA_E_LIMIT`.

This script draws the first Mii's face from its record, as a game with other players would draw theirs.

```lumascript
use svc.mii
use svc.draw

on draw draw.Point.HudAfter {
    guard let who = mii.at(0) else { return }
    if let record = mii.export_bytes(who.id), let face = mii.icon_bytes(record, mii.Expression.Smile) {
        draw.image(face, draw.Rect { x: 40.0, y: 40.0, w: 128.0, h: 128.0 }, none, color(1.0, 1.0, 1.0, 1.0))
    }
}
```

## Further reading

* [model service](content-model.md)
* [draw service](draw.md)
