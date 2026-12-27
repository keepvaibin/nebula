/* FB's draw.post conformance mod fp-post (plan 2.4 layer 8, 3.4 layer 4; native/include/luma_draw_post.h), with its
   programs in layers/base/assets/post (post/, cooked at install). Run steps call MR::getRandom(0, 2480 + k) and the
   hook gives 1. Each call's status is the fact mod.fp-post.<name>.
   2481: k 1 program fp_tint ("tint"), in WORLD ("set_world"): the 3-D picture red. k 2 its params (0, 1, 0) ("params"):
   green. k 3 program fp_left ("left"), in FRAME ("set_frame"): the frame's left half blue, HUD included. k 4 both slots
   empty ("world_empty", "frame_empty"), params on the empty slot ("params_empty": E_STATE); program fp_depth
   ("depth"), in WORLD ("set_depth"). k 5 the refusals, each reported: a null name ("null_name"), an empty one
   ("empty_name": E_ARGUMENT), a null out ("null_out"), fp_none ("missing": E_NOT_FOUND), fp_bad ("bad": E_ARGUMENT,
   the compiler's error), fp_motion ("motion": E_ABSENT, no motion vectors with temporal upscaling off), stage 2
   ("stage": E_ARGUMENT), program 999 ("set_bad": E_HANDLE), 17 params ("params_many"), a null values with a count
   ("params_null"), a NaN ("params_nan"), program_free 999 ("free_bad": E_HANDLE); fp_tint five more times
   ("more": how many came LUMA_OK, 5) and a ninth ("ninth": E_LIMIT). k 6 program_free of fp_depth ("free_depth"):
   the WORLD slot running it empties.
   CASE 2, fp-many-1 to fp-many-9 (2482, M-071): k 7 makes LUMA_DRAW_POST_PROGRAMS_MOST programs of fp_tint ("made":
   how many came LUMA_OK) and sets the first in WORLD ("set"): nine mods hold 72 programs at once, each mod refused
   only at its own most.
   CASE 3, fp-passes (2484, draw.post 1.1, steps 2490 + k): k 1 WORLD pass 1 fp_swap ("set1") before pass 0 fp_tint
   ("set0"): pass 0 makes the picture red, pass 1 swaps red and green on the right half only, so left red, right green.
   k 2 pass 2 fp_lut ("set2") with a 2x2 blue picture in its slot 0 ("pic", "give"): top half blue; pass 0's params
   green ("params0"): bottom left green, bottom right red. k 3 the picture freed ("free"): the pass keeps it. Pass 3
   fp_depthq ("set3"): the right quarter grey by distance. k 4 the slot's picture taken back ("back"): the top half
   black. k 5 the refusals: a pass of 4 ("pass4"), slot 4 ("slot4"), stage 2 ("stage2"), a texture that is none
   ("handle": E_HANDLE), a view's picture ("view": E_ARGUMENT), params_pass of an empty pass ("empty_params": E_STATE),
   set_texture of an empty pass ("empty_tex": E_STATE), params_pass pass 4 ("pparams4"). k 6 passes 0 to 3 emptied
   ("clear"): the game's picture. */
#include "../loader/lt.h"
#include <luma_draw_post.h>
#if CASE == 3
#include <luma_draw.h>
#include <luma_draw_view.h>
#define RGBA(r, g, b, a) (((uint32_t)(r) << 24) | ((uint32_t)(g) << 16) | ((uint32_t)(b) << 8) | (uint32_t)(a))
#endif

#ifndef CASE
#error CASE
#endif

static const LumaDrawPostService* post;
#if CASE == 3
static const LumaDrawService* draw;
static const LumaDrawViewService* view;
static LumaDrawPostProgram tint, swap, lut, deep;
static LumaDrawTexture picture;

static int32_t passes(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 2490;
    if (k < 1 || k > 9) return 0;
    if (k == 1) {
        lt_fact("tint", post->program(lt_mod, "fp_tint", &tint));
        lt_fact("swap", post->program(lt_mod, "fp_swap", &swap));
        lt_fact("lut", post->program(lt_mod, "fp_lut", &lut));
        lt_fact("deep", post->program(lt_mod, "fp_depthq", &deep));
        lt_fact("set1", post->set_pass(lt_mod, LUMA_DRAW_POST_WORLD, 1, swap));
        lt_fact("set0", post->set_pass(lt_mod, LUMA_DRAW_POST_WORLD, 0, tint));
    }
    if (k == 2) {
        uint8_t blue[16];
        for (int i = 0; i < 16; i++) blue[i] = (i % 4 >= 2) ? 255 : 0;
        lt_fact("set2", post->set_pass(lt_mod, LUMA_DRAW_POST_WORLD, 2, lut));
        lt_fact("pic", draw->texture_from_pixels(lt_mod, 2, 2, blue, 0, &picture));
        lt_fact("give", post->set_texture(lt_mod, LUMA_DRAW_POST_WORLD, 2, 0, picture));
        const float green[3] = {0.0f, 1.0f, 0.0f};
        lt_fact("params0", post->params_pass(lt_mod, LUMA_DRAW_POST_WORLD, 0, green, 3));
    }
    if (k == 3) {
        lt_fact("free", draw->texture_free(lt_mod, picture));
        lt_fact("set3", post->set_pass(lt_mod, LUMA_DRAW_POST_WORLD, 3, deep));
    }
    if (k == 4) lt_fact("back", post->set_texture(lt_mod, LUMA_DRAW_POST_WORLD, 2, 0, 0));
    if (k == 5) {
        const float one[1] = {1.0f};
        LumaDrawViewRegion region = 0;
        LumaDrawTexture shown = 0;
        lt_fact("pass4", post->set_pass(lt_mod, LUMA_DRAW_POST_WORLD, 4, tint));
        lt_fact("slot4", post->set_texture(lt_mod, LUMA_DRAW_POST_WORLD, 2, 4, 0));
        lt_fact("stage2", post->set_texture(lt_mod, (LumaDrawPostStage)2, 0, 0, 0));
        lt_fact("handle", post->set_texture(lt_mod, LUMA_DRAW_POST_WORLD, 2, 1, 999999));
        lt_fact("make_view", view->create(lt_mod, 64, 64, RGBA(0, 0, 0, 255), &region));
        (void)view->texture(lt_mod, region, &shown);
        lt_fact("view", post->set_texture(lt_mod, LUMA_DRAW_POST_WORLD, 2, 1, shown));
        lt_fact("drop_view", view->release(lt_mod, region));
        lt_fact("empty_params", post->params_pass(lt_mod, LUMA_DRAW_POST_FRAME, 2, one, 1));
        lt_fact("empty_tex", post->set_texture(lt_mod, LUMA_DRAW_POST_FRAME, 2, 0, 0));
        lt_fact("pparams4", post->params_pass(lt_mod, LUMA_DRAW_POST_WORLD, 4, one, 1));
    }
    if (k == 6) {
        long long clear = 0;
        for (uint32_t i = 0; i < LUMA_DRAW_POST_PASSES_MOST; i++) {
            clear += post->set_pass(lt_mod, LUMA_DRAW_POST_WORLD, i, 0) != LUMA_OK;
        }
        lt_fact("clear", clear);
    }
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}
#endif
#if CASE == 1
static LumaDrawPostProgram tint, left, depth;
#endif

#if CASE != 3
static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 2480;
    if (k < 1 || k > 9) return 0;
#if CASE == 1
    if (k == 1) {
        lt_fact("tint", post->program(lt_mod, "fp_tint", &tint));
        lt_fact("set_world", post->set(lt_mod, LUMA_DRAW_POST_WORLD, tint));
    }
    if (k == 2) {
        const float green[3] = {0.0f, 1.0f, 0.0f};
        lt_fact("params", post->params(lt_mod, LUMA_DRAW_POST_WORLD, green, 3));
    }
    if (k == 3) {
        lt_fact("left", post->program(lt_mod, "fp_left", &left));
        lt_fact("set_frame", post->set(lt_mod, LUMA_DRAW_POST_FRAME, left));
    }
    if (k == 4) {
        lt_fact("world_empty", post->set(lt_mod, LUMA_DRAW_POST_WORLD, 0));
        lt_fact("frame_empty", post->set(lt_mod, LUMA_DRAW_POST_FRAME, 0));
        const float one[1] = {1.0f};
        lt_fact("params_empty", post->params(lt_mod, LUMA_DRAW_POST_WORLD, one, 1));
        lt_fact("depth", post->program(lt_mod, "fp_depth", &depth));
        lt_fact("set_depth", post->set(lt_mod, LUMA_DRAW_POST_WORLD, depth));
    }
    if (k == 5) {
        LumaDrawPostProgram none = 0;
        lt_fact("null_name", post->program(lt_mod, 0, &none));
        lt_fact("empty_name", post->program(lt_mod, "", &none));
        lt_fact("root_name", post->program(lt_mod, "/Luma/fp-post/post/fp_tint", &none));
        lt_fact("up_name", post->program(lt_mod, "../post/fp_tint", &none));
        lt_fact("null_out", post->program(lt_mod, "fp_tint", 0));
        lt_fact("missing", post->program(lt_mod, "fp_none", &none));
        lt_fact("bad", post->program(lt_mod, "fp_bad", &none));
        lt_fact("motion", post->program(lt_mod, "fp_motion", &none));
        lt_fact("stage", post->set(lt_mod, (LumaDrawPostStage)2, tint));
        lt_fact("set_bad", post->set(lt_mod, LUMA_DRAW_POST_FRAME, 999));
        const float many[LUMA_DRAW_POST_PARAMS_MOST + 1] = {0};
        lt_fact("params_many", post->params(lt_mod, LUMA_DRAW_POST_WORLD, many, LUMA_DRAW_POST_PARAMS_MOST + 1));
        lt_fact("params_null", post->params(lt_mod, LUMA_DRAW_POST_WORLD, 0, 2));
        const float zero = 0.0f;
        const float nan_[1] = {zero / zero};
        lt_fact("params_nan", post->params(lt_mod, LUMA_DRAW_POST_WORLD, nan_, 1));
        lt_fact("free_bad", post->program_free(lt_mod, 999));
        long long more = 0;
        for (int i = 0; i < 5; i++) {
            LumaDrawPostProgram again = 0;
            more += post->program(lt_mod, "fp_tint", &again) == LUMA_OK && again != 0;
        }
        lt_fact("more", more);
        LumaDrawPostProgram ninth = 0;
        lt_fact("ninth", post->program(lt_mod, "fp_tint", &ninth));
    }
    if (k == 6) lt_fact("free_depth", post->program_free(lt_mod, depth));
#elif CASE == 2
    if (k == 7) {
        LumaDrawPostProgram first = 0;
        long long made = 0;
        for (unsigned i = 0; i < LUMA_DRAW_POST_PROGRAMS_MOST; i++) {
            LumaDrawPostProgram p = 0;
            if (post->program(lt_mod, "fp_tint", &p) == LUMA_OK && p != 0) {
                made++;
                if (first == 0) first = p;
            }
        }
        lt_fact("made", made);
        lt_fact("set", post->set(lt_mod, LUMA_DRAW_POST_WORLD, first));
    }
#endif
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

#endif

static const LumaImport imports[] = {
#if CASE == 3
    LUMA_SERVICE(post, LUMA_DRAW_POST_NAME, "1.1"),
    LUMA_SERVICE(draw, LUMA_DRAW_NAME, "1.0"),
    LUMA_SERVICE(view, LUMA_DRAW_VIEW_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, passes),
#else
    LUMA_SERVICE(post, LUMA_DRAW_POST_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
#endif
};

LT_START({})
LUMA_MOD(imports, start, 0);
