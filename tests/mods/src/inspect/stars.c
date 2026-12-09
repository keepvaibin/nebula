/* 7102-inspect-grand-stars. insp-stars, granted inspect.progress: run step MR::getRandom(0, 7102) on EggStarGalaxy 1:
   set_grand_stars(4) shows 4 for the session (grand_stars and stage_current say it), 0 shows none, and a count past
   6 is a mistake that changes nothing. */
#include "../loader/lt.h"
#include <luma_inspect.h>

static const LumaInspectService* inspect;

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 7102) return 0;
    uint32_t stars = 99;
    lt_fact("set_four", inspect->set_grand_stars(lt_mod, 4));
    (void)inspect->grand_stars(lt_mod, &stars);
    lt_fact("four", stars);
    LumaInspectNow now = {0};
    now.size = (uint32_t)sizeof(now);
    (void)inspect->stage_current(lt_mod, &now);
    lt_fact("now_four", now.grand_stars);
    lt_fact("set_seven", inspect->set_grand_stars(lt_mod, 7));
    (void)inspect->grand_stars(lt_mod, &stars);
    lt_fact("still_four", stars);
    lt_fact("set_none", inspect->set_grand_stars(lt_mod, 0));
    (void)inspect->grand_stars(lt_mod, &stars);
    lt_fact("none", stars);
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(inspect, LUMA_INSPECT_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
