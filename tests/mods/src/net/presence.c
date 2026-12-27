/* presence-off: the presence service with the player's DISCORD STATUS off (a test run's settings: the default), so
   nothing leaves the game. Run steps call MR::getRandom(0, 4500 + k) and the hook gives 1. k 1: the calls answer as
   with it on (LUMA_OK), status is OFF, the mistakes are refused, nobody is invited unasked. */
#include "../loader/lt.h"
#include <luma_presence.h>

static const LumaPresenceService* presence;

static void on_event(void* user, const LumaEvent* event) {
    (void)user;
    lt_fact("event", (long long)event->kind);
}

static void step(int32_t k) {
    static char long_text[200];
    uint32_t status = 99u;
    LumaPresenceActivity a = {sizeof(a)};
    a.details = "Race night";
    a.state = "Waiting";
    a.party_id = "race-42";
    a.party_size = 1u;
    a.party_max = 4u;
    a.join_secret = "race-42-code";
    if (k == 1) {
        lt_fact("status_call", presence->status(lt_mod, &status));
        lt_fact("status", status);
        lt_fact("set", presence->set(lt_mod, &a));
        a.party_id = 0;
        lt_fact("set_secret_without_party", presence->set(lt_mod, &a));
        a.party_id = "race-42";
        a.details = "x";
        lt_fact("set_one_byte", presence->set(lt_mod, &a));
        for (int i = 0; i < 199; i++) long_text[i] = 'a';
        a.details = long_text;
        lt_fact("set_long", presence->set(lt_mod, &a));
        a.details = "two\nlines";
        lt_fact("set_control", presence->set(lt_mod, &a));
        a.details = "\xC0\xAF";
        lt_fact("set_bad_utf8", presence->set(lt_mod, &a));
        lt_fact("set_null", presence->set(lt_mod, 0));
        lt_fact("watch", presence->watch(lt_mod, on_event, 0));
        lt_fact("reply_unasked", presence->reply(lt_mod, "123", 1u));
        lt_fact("reply_two", presence->reply(lt_mod, "123", 2u));
        lt_fact("reply_null", presence->reply(lt_mod, 0, 1u));
        lt_fact("watch_stop", presence->watch(lt_mod, 0, 0));
        lt_fact("clear", presence->clear(lt_mod));
        lt_fact("clear_again", presence->clear(lt_mod));
        a.details = "Race night";
        lt_fact("set_and_keep", presence->set(lt_mod, &a));
    }
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 4500;
    if (k >= 1 && k <= 9) step(k);
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(presence, LUMA_PRESENCE_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
