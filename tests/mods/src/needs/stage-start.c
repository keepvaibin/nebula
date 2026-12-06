/* needs-stage-start (6802): LumaCore.holds("stage") in a handler after GameScene::startStagePlayFirst, the hook a mod
   places its stage's objects and gravities from (LumaKit kit.stage). GameScene::start runs in the scene controller's
   ReadyToStartScene nerve, before startScene asks for the normal one: the scene is made there, so the set holds.
   Before the fix it read 0 there and every LumaKit gravity field was refused ("a gravity field of ... was not made").
   Facts: "at_start" (holds("stage") in the handler, last start), "starts" (handlers run); run step
   MR::getRandom(0, 6802) in play: "in_play" (holds("stage") then). */
#include "../loader/lt.h"

static int32_t starts;

static int32_t stage_start(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    lt_fact("starts", ++starts);
    lt_fact("at_start", lt_core->holds("stage"));
    return 0;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 6802) return 0;
    lt_fact("in_play", lt_core->holds("stage"));
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_HOOK_ON("GameScene::startStagePlayFirst", "void()", LUMA_AFTER, stage_start),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({ lt_fact("hooked", 1); })
LUMA_MOD(imports, start, 0);
