/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's draw.post service (docs/modding/reference/services/draw.md): a mod's full-screen pixel programs over the frame.
   Import: LUMA_SERVICE(slot, "draw.post", "1.1"). No permission.

   A post program is cooked from the mod's assets/post/<name>.hlsl and post/<name>.json into <name>.post (LumaLink's
   `post` kind). The file defines `float4 post(PostIn i)`; it reads the frame so far with
   scene(uv) and scene_texel(pixel), and, when its json `reads` lists them, depth(uv) (the distance from the eye along the
   view axis, game units) and motion(uv) (where that surface was the frame before, minus uv). Its parameters are globals
   of their names, set from the stage's params (16 floats). With 1.1 it also reads the pictures given to its pass:
   post_image(slot, uv) (linear, held at the edges; repeat one with frac(uv)), post_image_texel(slot, texel) and
   post_image_size(slot); a slot with no picture reads 0 and has size 0. A
   program that declares one of these names itself compiles without them, as it did before 1.1.

   Stages: WORLD, after the 3-D scene and the game's bloom, before 2-D; FRAME, after the HUD, before the present point.
   A mod has LUMA_DRAW_POST_PASSES_MOST passes in each (1.1; set and params are pass 0), each a program with its own
   params and pictures. In a stage the mods run in Mods-list order, bottom first, a mod's passes from 0 up, each pass
   reading the one before. Every picture the host draws runs them, interpolated pictures too. */
#ifndef LUMA_DRAW_POST_H
#define LUMA_DRAW_POST_H

#include <stdint.h>

#include "luma_draw.h"
#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_DRAW_POST_NAME "draw.post"
#define LUMA_DRAW_POST_MAJOR 1u
#define LUMA_DRAW_POST_MINOR 1u

/* Programs one mod holds at once. */
#define LUMA_DRAW_POST_PROGRAMS_MOST 8u
/* A stage's parameter floats (four rows of four). */
#define LUMA_DRAW_POST_PARAMS_MOST 16u
/* 1.1: a mod's passes in one stage, and the pictures of one pass. */
#define LUMA_DRAW_POST_PASSES_MOST 4u
#define LUMA_DRAW_POST_TEXTURES_MOST 4u

typedef enum LumaDrawPostStage {
    LUMA_DRAW_POST_WORLD = 0, /* after the 3-D scene and the game's bloom, before 2-D */
    LUMA_DRAW_POST_FRAME = 1  /* after the HUD (draw point hud.after), before the present point */
} LumaDrawPostStage;
#define LUMA_DRAW_POST_STAGES 2u

/* A program: the mod's until program_free or its end. */
typedef LumaHandle LumaDrawPostProgram;

typedef struct LumaDrawPostService {
    LumaServiceTable base;
    /* 1.0. Game thread. The mod's cooked post program `name` (<name>.post in its store), compiled by the host for this
       device. LUMA_OK and *out. A null or empty name or out, a name from the store's root ('/'), with "..", '\\' or
       ':' (another mod's programs are not the mod's): LUMA_E_ARGUMENT, reported; no such program: LUMA_E_NOT_FOUND,
       Draw.Post.Missing (540); the device's compiler refused it: LUMA_E_ARGUMENT, Draw.Post.Compile (541) with the
       compiler's first error; it reads motion and this frame has no motion vectors (temporal upscaling off):
       LUMA_E_ABSENT, Draw.Post.NoMotion (542); LUMA_DRAW_POST_PROGRAMS_MOST held: LUMA_E_LIMIT, reported. */
    int32_t (*program)(const LumaMod* mod, const char* name, LumaDrawPostProgram* out);
    /* 1.0. Game thread. The mod's slot in `stage` runs `program` from the next frame on (0: the slot empty). Its
       params are the program's defaults until `params`. LUMA_OK. A stage past FRAME: LUMA_E_ARGUMENT, reported; a
       program that is not the mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set)(const LumaMod* mod, LumaDrawPostStage stage, LumaDrawPostProgram program);
    /* 1.0. Game thread. The slot's parameters from the next frame on: `count` floats (0 to LUMA_DRAW_POST_PARAMS_MOST)
       in the program's params order (four rows of four, a param never crossing a row); the rest keep theirs. LUMA_OK. A
       count past 16, a null values with a count, a value not finite: LUMA_E_ARGUMENT, reported; an empty slot:
       LUMA_E_STATE, Draw.Post.Empty (543). */
    int32_t (*params)(const LumaMod* mod, LumaDrawPostStage stage, const float* values, uint32_t count);
    /* 1.0. Game thread. The program freed (a slot running it empties). LUMA_OK; a program that is not the mod's:
       LUMA_E_HANDLE, reported. */
    int32_t (*program_free)(const LumaMod* mod, LumaDrawPostProgram program);
    /* 1.1. Game thread. The mod's pass `pass` (0 to 3) of `stage` runs `program` from the next frame on (0: the pass
       empty, its pictures let go). Its params are the program's defaults until `params_pass`; its pictures stay. As
       `set`, which is pass 0; a pass past 3: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_pass)(const LumaMod* mod, LumaDrawPostStage stage, uint32_t pass, LumaDrawPostProgram program);
    /* 1.1. Game thread. `params` for pass `pass`, with its errors; a pass past 3: LUMA_E_ARGUMENT, reported; an empty
       pass: LUMA_E_STATE, Draw.Post.Empty (543). */
    int32_t (*params_pass)(const LumaMod* mod, LumaDrawPostStage stage, uint32_t pass, const float* values,
                           uint32_t count);
    /* 1.1. Game thread. Pass `pass` reads `texture`, the mod's draw.Texture (from pixels or by name), as its picture
       `slot` (0 to 3) from the next frame on; 0 takes the picture back. The pass keeps it, also past texture_free,
       until it is replaced, taken back or the pass is emptied. LUMA_OK. A stage, pass or slot past its range, a
       view's picture (draw.view): LUMA_E_ARGUMENT, reported; a texture that is not the mod's: LUMA_E_HANDLE,
       reported; an empty pass: LUMA_E_STATE, Draw.Post.Empty (543). */
    int32_t (*set_texture)(const LumaMod* mod, LumaDrawPostStage stage, uint32_t pass, uint32_t slot,
                           LumaDrawTexture texture);
} LumaDrawPostService;

/* <name>.post in a mod's store, written by LumaLink's cook: little-endian, unaligned.
   LUMA_DRAW_POST_FILE_MAGIC, then u32 version (1), u32 reads (LUMA_DRAW_POST_READS_*), u32 param count, u32 text bytes,
   then each param (LUMA_DRAW_POST_PARAM_BYTES: char name[32] NUL-padded, u32 floats 1 to 4, u32 row 0 to 3, u32 column
   0 to 3, float default[4]), then the text (UTF-8, G's part of the program: the params mapped onto post_params and the
   mod's code; the host adds its prelude and entry). */
#define LUMA_DRAW_POST_FILE_MAGIC "NBPOST01"
#define LUMA_DRAW_POST_FILE_VERSION 1u
#define LUMA_DRAW_POST_HEADER_BYTES 24u
#define LUMA_DRAW_POST_PARAM_BYTES 60u
#define LUMA_DRAW_POST_READS_DEPTH 1u
#define LUMA_DRAW_POST_READS_MOTION 2u

#ifdef __cplusplus
}
#endif

#endif
