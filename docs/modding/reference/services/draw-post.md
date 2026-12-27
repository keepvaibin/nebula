---
title: draw.post service
shortTitle: draw-post
intro: Run full-screen pixel programs over the frame.
contentType: reference
---

## About the draw.post service

The `draw.post` service runs your mod's full-screen pixel programs over the picture. You write a program in `assets/post/<name>.hlsl` with a `post/<name>.json`, and LumaLink cooks it into `<name>.post`.

A program's code has the same rules as a material shader's ([What a shader can't do](../../how-tos/writing-material-shaders.md)). Loops are counted before the shader is compiled, because the GPU runs it for every pixel and a loop that never ends stops the game. A loop is a `for` that counts its own counter from a whole number written in it to another, by a written step: `for (int i = 0; i < 16; i++)`, or with `<=`, `>`, `>=`, `--`, `+= 2`, `-= 2`. Nothing else in the loop may change the counter, and it is never given alone as an `out` or `inout` argument. The counter's type must hold every value it takes, one past the end too: `for (uint i = 3; i >= 0; i--)` never ends, so it is refused, and so is a counter declared before the loop that would go past 2048 (a `half` stops counting there). `while` and `do` are refused, and so is a loop in a `#define` or a `#define`d name in a loop or its head. `##` and the marks `%:`, `<%` and `%>` are refused anywhere: they build words the check can't read. A loop turns at most 256 times, and all the loops of a program together, counting the loops around each one and the functions it calls, at most 1024 times a pixel. The game checks a program again when `program` loads it, before compiling it, and a compile that takes more than 30 seconds is refused.

The `.hlsl` file defines `float4 post(PostIn i)`. It reads the picture so far with `scene(uv)` and `scene_texel(pixel)`. When the program's json lists them under `reads`, it can also read `depth(uv)`, the distance from the eye along the view axis in game units, and `motion(uv)`, where that surface was the frame before, minus `uv`. Its parameters are globals of the same names, set from the stage's 16 floats. A program runs at one of two stages: `WORLD`, after the 3-D scene and the game's bloom and before the HUD, or `FRAME`, after the HUD. A mod has up to four passes at each stage (1.1; `set` is pass 0), run in order of their number, each reading the picture the pass before it left. Within a stage, mods' programs run in Mods-list order, bottom first, each reading the picture the mod before it left, and they run for every picture drawn, in-between pictures included.

From 1.1, a pass also reads up to four pictures of your mod's, such as a color table or noise: `set_texture` gives a `draw.Texture` to a slot, and the program reads it with `post_image(slot, uv)`, its size in pixels with `post_image_size(slot)` (0 for an empty slot). A view's picture cannot be given. A program that declares a function or variable of its own named `post_image`, `post_image_size` or `post_image_texel` compiles without the built-in ones, so a program written for 1.0 behaves as before.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `draw.post` | 1.1 | None | `LUMA_SERVICE(slot, "draw.post", "1.1")` | `use svc.draw.post` |

The header is `native/include/luma_draw_post.h`. In LumaScript, a service is called by the last part of its name, such as `post.` for `draw.post`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Example

Two passes at the FRAME stage, the first reading a picture of the mod's (draw.post 1.1). The programs `post/shade` and `post/grade` are files of the mod's own.

```lumascript
// Two passes on the finished picture: post/shade reads a 2 x 2 picture of the mod's, post/grade the result.
use svc.draw
use svc.draw.post

var ready = false

on frame {
    guard not ready else {
        return
    }
    ready = true
    guard let shade = post.program("shade"), let grade = post.program("grade") else {
        return
    }
    post.set_pass(post.Stage.Frame, 0, shade)
    post.set_pass(post.Stage.Frame, 1, grade)
    post.params_pass(post.Stage.Frame, 1, [0.5])
    var px: bytes = b"\xFF\x00\x00\xFF\x00\xFF\x00\xFF\x00\x00\xFF\xFF\xFF\xFF\xFF\xFF"
    if let picture = draw.texture_from_pixels(2, 2, px, 0) {
        post.set_texture(post.Stage.Frame, 0, 0, picture)
    }
}
```

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_DRAW_POST_PROGRAMS_MOST` | `8` | Programs one mod holds at once. |
| `LUMA_DRAW_POST_PARAMS_MOST` | `16` | A stage's parameter floats (four rows of four). |
| `LUMA_DRAW_POST_PASSES_MOST` | `4` | Needs service version 1.1 or later. A mod's passes in one stage, and the pictures of one pass. |
| `LUMA_DRAW_POST_TEXTURES_MOST` | `4` | Needs service version 1.1 or later. A mod's passes in one stage, and the pictures of one pass. |
| `LUMA_DRAW_POST_STAGES` | `2` | The number of stages, `LUMA_DRAW_POST_WORLD` and `LUMA_DRAW_POST_FRAME`. |
| `LUMA_DRAW_POST_FILE_MAGIC` | `"NBPOST01"` | &lt;name&gt;.post in a mod's store, written by LumaLink's cook: little-endian, unaligned. `LUMA_DRAW_POST_FILE_MAGIC`, then u32 version (1), u32 reads (`LUMA_DRAW_POST_READS_`*), u32 param count, u32 text bytes, then each param (`LUMA_DRAW_POST_PARAM_BYTES`: char name[32] NUL-padded, u32 floats 1 to 4, u32 row 0 to 3, u32 column 0 to 3, float default[4]), then the text (UTF-8, the part LumaLink writes: the params mapped onto post_params and the mod's code; the host adds its prelude and entry). |
| `LUMA_DRAW_POST_FILE_VERSION` | `1` | The version in a `.post` file (the u32 after the magic). |
| `LUMA_DRAW_POST_HEADER_BYTES` | `24` | The bytes of a `.post` file's header: the magic and four u32. |
| `LUMA_DRAW_POST_PARAM_BYTES` | `60` | The bytes of one param in a `.post` file. |
| `LUMA_DRAW_POST_READS_DEPTH` | `1` | A bit of a `.post` file's `reads`: the program reads depth. |
| `LUMA_DRAW_POST_READS_MOTION` | `2` | A bit of a `.post` file's `reads`: the program reads motion vectors. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaDrawPostProgram` | `typedef LumaHandle LumaDrawPostProgram;` | A program: the mod's until program_free or its end. |

## Enumerations

### `LumaDrawPostStage`

| Name | Description |
|---|---|
| `LUMA_DRAW_POST_WORLD = 0` | After the 3-D scene and the game's bloom, before 2-D. |
| `LUMA_DRAW_POST_FRAME = 1` | After the HUD (draw point hud.after), before the present point. |

## `draw.post` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `program`

```lumascript
post.program(name: text) -> post.Program?
```

```c
int32_t program(const LumaMod* mod, const char* name, LumaDrawPostProgram* out);
```

Call it on the game thread. The mod's cooked post program `name` (&lt;name&gt;.post in its store), compiled by the host for this device. It returns `LUMA_OK` and sets `*out`. A null or empty name or out, a name from the store's root ('/'), with "..", '\\' or ':' (another mod's programs are not the mod's): `LUMA_E_ARGUMENT` (reported); no such program: `LUMA_E_NOT_FOUND`, `Draw.Post.Missing` (540); the device's compiler refused it: `LUMA_E_ARGUMENT`, `Draw.Post.Compile` (541) with the compiler's first error; it reads motion and this frame has no motion vectors (temporal upscaling off): `LUMA_E_ABSENT`, `Draw.Post.NoMotion` (542); `LUMA_DRAW_POST_PROGRAMS_MOST` held: `LUMA_E_LIMIT` (reported).

### `set`

```lumascript
post.set(stage: post.Stage, program: post.Program)
```

```c
int32_t set(const LumaMod* mod, LumaDrawPostStage stage, LumaDrawPostProgram program);
```

Call it on the game thread. The mod's slot in `stage` runs `program` from the next frame on (0: the slot empty). Its params are the program's defaults until `params`. `LUMA_OK`. A stage past FRAME: `LUMA_E_ARGUMENT` (reported); a program that is not the mod's: `LUMA_E_HANDLE` (reported).

### `params`

```lumascript
post.params(stage: post.Stage, values: list<f32>) -> bool
```

```c
int32_t params(const LumaMod* mod, LumaDrawPostStage stage, const float* values, uint32_t count);
```

Call it on the game thread. The slot's parameters from the next frame on: `count` floats (0 to `LUMA_DRAW_POST_PARAMS_MOST`) in the program's params order (four rows of four, a param never crossing a row); the rest keep theirs. `LUMA_OK`. A count past 16, a null values with a count, a value not finite: `LUMA_E_ARGUMENT` (reported); an empty slot: `LUMA_E_STATE`, `Draw.Post.Empty` (543).

### `program_free`

```lumascript
post.program_free(program: post.Program)
```

```c
int32_t program_free(const LumaMod* mod, LumaDrawPostProgram program);
```

Call it on the game thread. The program freed (a slot running it empties). `LUMA_OK`; a program that is not the mod's: `LUMA_E_HANDLE` (reported).

### `set_pass`

```lumascript
post.set_pass(stage: post.Stage, pass: u32, program: post.Program)
```

```c
int32_t set_pass(const LumaMod* mod, LumaDrawPostStage stage, uint32_t pass, LumaDrawPostProgram program);
```

Needs `draw.post` 1.1 or later.

Call it on the game thread. The mod's pass `pass` (0 to 3) of `stage` runs `program` from the next frame on (0: the pass empty, its pictures let go). Its params are the program's defaults until `params_pass`; its pictures stay. As `set`, which is pass 0; a pass past 3: `LUMA_E_ARGUMENT` (reported).

### `params_pass`

```lumascript
post.params_pass(stage: post.Stage, pass: u32, values: list<f32>) -> bool
```

```c
int32_t params_pass(const LumaMod* mod, LumaDrawPostStage stage, uint32_t pass, const float* values, uint32_t count);
```

Needs `draw.post` 1.1 or later.

Call it on the game thread. `params` for pass `pass`, with its errors; a pass past 3: `LUMA_E_ARGUMENT` (reported); an empty pass: `LUMA_E_STATE`, `Draw.Post.Empty` (543).

### `set_texture`

```lumascript
post.set_texture(stage: post.Stage, pass: u32, slot: u32, texture: draw.Texture) -> bool
```

```c
int32_t set_texture(const LumaMod* mod, LumaDrawPostStage stage, uint32_t pass, uint32_t slot, LumaDrawTexture texture);
```

Needs `draw.post` 1.1 or later.

Call it on the game thread. Pass `pass` reads `texture`, the mod's draw.Texture (from pixels or by name), as its picture `slot` (0 to 3) from the next frame on; 0 takes the picture back. The pass keeps it, also past texture_free, until it is replaced, taken back or the pass is emptied. `LUMA_OK`. A stage, pass or slot past its range, a view's picture (draw.view): `LUMA_E_ARGUMENT` (reported); a texture that is not the mod's: `LUMA_E_HANDLE` (reported); an empty pass: `LUMA_E_STATE`, `Draw.Post.Empty` (543).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
