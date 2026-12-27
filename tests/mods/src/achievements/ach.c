/* achievements 1.0 (docs/modding/reference/services/achievements.md): the conformance mod. A test's step calls
   MR::getRandom(0, 6100 + k) and the hook answers 1.
     1 add, unlock, read and list a mod achievement, and each mistake    2 hold the game's, then give them back
     3 the game's while a session save is on    4 the most a mod may add */
#include "../loader/lt.h"
#include <luma_achievements.h>
#include <luma_save.h>

static const LumaAchievementsService* ach;
static const LumaSaveSessionService* session;

static int same(const char* a, const char* b) {
    while (*a != 0 && *a == *b) ++a, ++b;
    return *a == *b;
}

/* The game's achievement at `n` (they come first). */
static const char* game_id(uint32_t n) {
    static LumaAchievement one;
    one.size = sizeof(one);
    return ach->at(lt_mod, n, &one) == LUMA_OK && one.vanilla == 1 ? one.id : "";
}

static void mine(void) {
    LumaAchievement one;
    const int32_t before = ach->count(lt_mod);
    lt_fact("add", ach->add(lt_mod, "gold-run", "Gold run", "Finish with every coin.", 0));
    lt_fact("added", ach->count(lt_mod) - before);
    lt_fact("again", ach->add(lt_mod, "gold-run", "Gold run", "Finish with every coin.", 0));
    lt_fact("added_once", ach->count(lt_mod) - before);
    lt_fact("bad_id", ach->add(lt_mod, "Bad Id", "x", 0, 0));
    lt_fact("bad_name", ach->add(lt_mod, "no-name", 0, 0, 0));
    lt_fact("locked", ach->unlocked(lt_mod, "gold-run"));
    lt_fact("locked_date", ach->unlocked_date(lt_mod, "gold-run"));
    lt_fact("unlock", ach->unlock(lt_mod, "gold-run", "room 7"));
    lt_fact("unlock_again", ach->unlock(lt_mod, "gold-run", 0));
    lt_fact("unlocked", ach->unlocked(lt_mod, "gold-run"));
    lt_fact("dated", ach->unlocked_date(lt_mod, "gold-run") > 20000000);
    lt_fact("unknown", ach->unlock(lt_mod, "no-such", 0));
    lt_fact("unknown_read", ach->unlocked(lt_mod, "no-such"));
    lt_fact("bad_by", ach->unlock(lt_mod, "gold-run", "two\nlines"));
    int found = 0;
    const int32_t count = ach->count(lt_mod);
    for (int32_t i = 0; i < count; ++i) {
        one.size = sizeof(one);
        if (ach->at(lt_mod, (uint32_t)i, &one) != LUMA_OK) break;
        if (same(one.id, "gold-run")) {
            found = one.vanilla == 0 && one.hidden == 0 && one.date > 20000000 && same(one.name, "Gold run") &&
                    same(one.description, "Finish with every coin.");
        }
    }
    lt_fact("listed", found);
    one.size = sizeof(one);
    lt_fact("past", ach->at(lt_mod, (uint32_t)count, &one));
    one.size = 4;
    lt_fact("bad_size", ach->at(lt_mod, 0, &one));
    lt_fact("bad_out", ach->at(lt_mod, 0, 0));
    lt_fact("game_first", game_id(0)[0] != 0);
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 6100;
    if (k < 0 || k > 9) return 0;
    if (k == 1) {
        mine();
    } else if (k == 2) {
        lt_fact("game_locked", ach->unlocked(lt_mod, game_id(0)));
        lt_fact("hold", ach->hold_vanilla(lt_mod, 1));
        lt_fact("held", ach->unlock(lt_mod, game_id(0), 0));
        lt_fact("held_locked", ach->unlocked(lt_mod, game_id(0)));
        lt_fact("held_mine", ach->add(lt_mod, "in-hold", "In hold", 0, 1) + ach->unlock(lt_mod, "in-hold", 0));
        lt_fact("release", ach->hold_vanilla(lt_mod, 0));
        lt_fact("given", ach->unlock(lt_mod, game_id(0), "a test"));
        lt_fact("given_read", ach->unlocked(lt_mod, game_id(0)));
    } else if (k == 3) {
        lt_fact("session", session->begin(lt_mod));
    } else if (k == 5) {
        lt_fact("in_session_state", session->state(lt_mod));
        lt_fact("in_session", ach->unlock(lt_mod, game_id(1), 0));
        lt_fact("in_session_locked", ach->unlocked(lt_mod, game_id(1)));
        lt_fact("session_end", session->end(lt_mod));
    } else if (k == 4) {
        char id[8] = "n000";
        int added = 0, last = 0;
        for (int i = 0; i < 300; ++i) {
            id[1] = (char)('0' + i / 100);
            id[2] = (char)('0' + i / 10 % 10);
            id[3] = (char)('0' + i % 10);
            last = ach->add(lt_mod, id, "Many", 0, 1);
            if (last != LUMA_OK) break;
            ++added;
        }
        lt_fact("most", added);
        lt_fact("past_most", last);
    }
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(ach, LUMA_ACHIEVEMENTS_NAME, "1.0"),
    LUMA_SERVICE(session, LUMA_SAVE_SESSION_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
