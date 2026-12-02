/* save-gap: the longest wait between two of the game's frames once armed (M-078: a mod taken out while its save.global
   write runs on a slow drive must not stop the game until the drive is done). MR::getRandom(0, 4290) arms it and
   says so; (0, 4291) says the longest gap in milliseconds. Its test runs on the computer's own clock (time real). */
#include "../loader/lt.h"
#include <luma_time.h>

static const LumaTimeService* time_svc;
static int64_t last_ns, most_ns;
static int armed;

static void on_frame(void* user, const LumaTimeNow* now) {
    (void)user;
    (void)now;
    const int64_t t = time_svc->monotonic_ns(lt_mod);
    if (armed && last_ns > 0 && t - last_ns > most_ns) most_ns = t - last_ns;
    last_ns = t;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t);
    if (k == 4290) {
        armed = 1;
        last_ns = 0;
        most_ns = 0;
        lt_fact("armed", 1);
    } else if (k == 4291) {
        lt_fact("most_gap_ms", (long long)(most_ns / 1000000));
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(time_svc, LUMA_TIME_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({ lt_fact("frame_set", time_svc->on_frame(lt_mod, on_frame, 0)); })
LUMA_MOD(imports, start, 0);
