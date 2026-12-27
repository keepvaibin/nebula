/* fp-old (2485): a 2.0.0 draw.post program that has functions of its own named post_image, post_image_size and
   post_image_texel (layers/base/assets/post/fp_old.hlsl). It registers and draws as it did: the left half magenta, the
   right half green. k 1 (MR::getRandom(0, 2491)): the program ("program"), in WORLD ("set"). */
#include "../loader/lt.h"
#include <luma_draw_post.h>

static const LumaDrawPostService* post;

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) == 2491) {
        LumaDrawPostProgram program = 0;
        lt_fact("program", post->program(lt_mod, "fp_old", &program));
        lt_fact("set", post->set(lt_mod, LUMA_DRAW_POST_WORLD, program));
    }
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(post, LUMA_DRAW_POST_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
