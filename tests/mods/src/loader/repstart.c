/* lt-rep3: the replace of MR::getPlayerLeft rep.c lists, taken from its start instead (300). No listed import says so,
   so a mod that lists the same replace begins beside it and is refused at its own start, with L805 naming this one. */
#include "lt.h"

static const LumaFunction* left;

static int32_t replace(LumaCall* call, void* user) {
    (void)user;
    LUMA_RESULT(call, int32_t) = 300;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_FUNCTION(left, "MR::getPlayerLeft", "s32()"),
};

LT_START({ lt_fact("hook", core->hook(lt_mod, left, LUMA_REPLACE, replace, 0)); })
LUMA_MOD(imports, start, 0);
