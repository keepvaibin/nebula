/* Two mods' first-person looks (input 1.4 look_mode; M-059), one source, one case each (-DCASE=n). Run steps call
   MR::getRandom(0, 2520 + k) and the hook gives 1.
   in-look-a (1): k 1 look on at scale 2 ("on"); k 5 off ("off").
   in-look-b (2): k 2 look on at scale 1 ("on"); k 4 off ("off").
   2515: a's look holds from k 1; b's from k 2 (the newest); b's off at k 4 gives the look back to a, at a's scale 2,
   not to no one; a's off at k 5 ends it. The fact input.look names the holder each time. */
#include "../loader/lt.h"
#include <luma_input.h>

#ifndef CASE
#error CASE
#endif

static const LumaInputService* in;

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 2520;
#if CASE == 1
    if (k == 1) lt_fact("on", in->look_mode(lt_mod, LUMA_INPUT_PAD_MAIN, 1, 2.0f));
    if (k == 5) lt_fact("off", in->look_mode(lt_mod, LUMA_INPUT_PAD_MAIN, 0, 0.0f));
#else
    if (k == 2) lt_fact("on", in->look_mode(lt_mod, LUMA_INPUT_PAD_MAIN, 1, 1.0f));
    if (k == 4) lt_fact("off", in->look_mode(lt_mod, LUMA_INPUT_PAD_MAIN, 0, 0.0f));
#endif
    if (k >= 1 && k <= 5) LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(in, LUMA_INPUT_NAME, "1.4"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
