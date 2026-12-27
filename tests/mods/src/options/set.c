/* mods 1.3 set_option (native/include/luma_mods.h). One mod, two tests: run steps call MR::getRandom(0, 4400 + k).
   2256-option-set  k 1: the first sets and every refusal. k 2: the second set of the slider, a few frames later: the game
                    ends right after it. k 3: how many OPTION events came.
   2257-option-kept continues from 2256 (the same player's next start). k 4: the values as read now. */
#include "../loader/lt.h"
#include <luma_mods.h>

static const LumaModsService* mods;
static int32_t events;

static int32_t is(const char* key, const char* want) {
    char buf[32];
    const int64_t n = mods->option(lt_mod, key, buf, sizeof(buf));
    int64_t i = 0;
    for (; want[i] != 0; i++) {
        if (i >= n || buf[i] != want[i]) return 0;
    }
    return i == n;
}

static void changed(void* user, const LumaEvent* event) {
    (void)event;
    (void)user;
    events++;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 4400;
    if (k == 1) {
        lt_fact("watch", mods->watch_options(lt_mod, changed, 0));
        lt_fact("set_first", mods->set_option(lt_mod, "speed", "1"));
        lt_fact("set_same", mods->set_option(lt_mod, "speed", "1"));
        lt_fact("first_read", is("speed", "1"));
        lt_fact("set_color", mods->set_option(lt_mod, "shirt", "#abcdef"));
        lt_fact("color_read", is("shirt", "#ABCDEF"));
        lt_fact("unknown", mods->set_option(lt_mod, "nope", "1"));
        lt_fact("button", mods->set_option(lt_mod, "go", "1"));
        lt_fact("bad_value", mods->set_option(lt_mod, "shirt", "blue"));
        lt_fact("bad_number", mods->set_option(lt_mod, "speed", "7"));
        lt_fact("not_own", mods->set_option(lt_mod, "opt-set/speed", "1"));
        lt_fact("null_value", mods->set_option(lt_mod, "speed", 0));
        lt_fact("unchanged", is("shirt", "#ABCDEF") && is("speed", "1"));
    } else if (k == 2) {
        lt_fact("set_second", mods->set_option(lt_mod, "speed", "0.5"));
        lt_fact("second_read", is("speed", "0.5"));
    } else if (k == 3) {
        lt_fact("events", events);
    } else if (k == 5 || k == 6) {
        mods->set_option(lt_mod, "speed", k == 5 ? "1" : "0.5"); /* a slider set every frame */
    } else if (k == 4) {
        lt_fact("kept_speed", is("speed", "0.5"));
        lt_fact("kept_color", is("shirt", "#ABCDEF"));
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(mods, LUMA_MODS_NAME, "1.3"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
