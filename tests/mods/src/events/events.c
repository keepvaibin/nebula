/* The events service (6901): the game's events told to the mods that watch them at the next frame's start.
   -DCASE=1, mod ev-watch: watches STAGE_START, COIN and ACTOR_APPEAR from its start. Facts: "watch_bit0",
   "watch_bit30" (watch with bit 0, with bit 30: -1 each), "watch_stop_unwatched" (kinds 0 before watching: 0),
   "watch" (0). STAGE_START: "stage_name" (1: the name is EggStarGalaxy), "stage_mission" (the value). ACTOR_APPEAR:
   "appear_actor" (1, once: an event with an object), "other_thread" (written for an event raised off the game
   thread: never, as stages load on the game thread). Its after hook on MR::getRandom(0, 6901) notes the frame and calls MR::incCoin(7). COIN: "coin"
   (the value), "coin_later" (frames from the raise to the event: 1), "coin_status" (0), "coin_actor" (0); at the
   first COIN its function calls MR::incCoin(1) itself (code at the frame's start may do anything), which is told at
   the next frame: a second "coin" of 1.
   -DCASE=2, mod ev-stop: watches COIN; at its first, "coin" (the value) and it stops watching (kinds 0): never a
   second "coin".
   -DCASE=3, mod ev-fault: watches COIN; its function writes through a null pointer: the guard takes it out, the
   others go on. */
#include "../loader/lt.h"
#include <luma_events.h>
#include <luma_time.h>

static const LumaEventsService* ev;
static const LumaTimeService* tm;

__attribute__((unused)) static uint64_t frame_now(void) {
    LumaTimeNow now;
    now.size = sizeof(now);
    return tm->now(lt_mod, &now) == LUMA_OK ? now.frame : 0;
}

#if CASE == 1
static const LumaFunction* inc_coin;
static uint64_t raised_frame;
static int32_t coins_told;
static int32_t appear_told;
static int32_t other_told;

static void add_coins(int32_t count) {
    void* args[2] = {0, &count};
    inc_coin->invoke(args, 0);
}

static int32_t same(const char* a, const char* b) {
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void told(void* user, const LumaEvent* event) {
    (void)user;
    const LumaEventsGame* game = (const LumaEventsGame*)event->data;
    if (event->kind == LUMA_EVENTS_EVENT_STAGE_START) {
        lt_fact("stage_name", same(game->name, "EggStarGalaxy") && game->name_size == 13u);
        lt_fact("stage_mission", game->value);
    } else if (event->kind == LUMA_EVENTS_EVENT_ACTOR_APPEAR) {
        if (game->actor != 0 && appear_told++ == 0) lt_fact("appear_actor", 1);
        if ((game->flags & LUMA_EVENTS_OTHER_THREAD) != 0 && other_told++ == 0) lt_fact("other_thread", 1);
    } else if (event->kind == LUMA_EVENTS_EVENT_COIN) {
        lt_fact("coin", game->value);
        lt_fact("coin_status", event->status);
        lt_fact("coin_actor", (long long)game->actor);
        if (coins_told++ == 0) {
            lt_fact("coin_later", (long long)(frame_now() - raised_frame));
            add_coins(1);
        }
    }
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 6901) return 0;
    raised_frame = frame_now();
    add_coins(7);
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(ev, LUMA_EVENTS_NAME, "1.0"),
    LUMA_SERVICE(tm, LUMA_TIME_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
    LUMA_FUNCTION(inc_coin, "MR::incCoin", "void(int)"),
};

LT_START({
    lt_fact("watch_bit0", ev->watch(lt_mod, 1u, told, 0));
    lt_fact("watch_bit30", ev->watch(lt_mod, 1u << 30, told, 0));
    lt_fact("watch_stop_unwatched", ev->watch(lt_mod, 0, told, 0));
    lt_fact("watch", ev->watch(lt_mod, (1u << LUMA_EVENTS_EVENT_STAGE_START) | (1u << LUMA_EVENTS_EVENT_COIN) |
                                           (1u << LUMA_EVENTS_EVENT_ACTOR_APPEAR),
                               told, 0));
})
LUMA_MOD(imports, start, 0);
#elif CASE == 2
static void told(void* user, const LumaEvent* event) {
    (void)user;
    lt_fact("coin", ((const LumaEventsGame*)event->data)->value);
    lt_fact("stopped", ev->watch(lt_mod, 0, 0, 0));
}

static const LumaImport imports[] = {
    LUMA_SERVICE(ev, LUMA_EVENTS_NAME, "1.0"),
    LUMA_SERVICE(tm, LUMA_TIME_NAME, "1.0"),
};

LT_START({ lt_fact("watch", ev->watch(lt_mod, 1u << LUMA_EVENTS_EVENT_COIN, told, 0)); })
LUMA_MOD(imports, start, 0);
#elif CASE == 4
/* ev-kinds (6903): watch_kinds at 1.1. At run step MR::getRandom(0, 6903) it calls the game's own: MR::incPurpleCoin
   (PURPLE_COIN), MR::setPlayerRestartIdInfo with a new place (CHECKPOINT, value 7) and again with the same (no second),
   setPlayerMode (POWER_UP) and decLife (PLAYER_DAMAGE) on the player; at 6904 forceKill (PLAYER_MISS). "actor_*": the
   event's actor is the player's. "old_bits": watch still refuses bit 29; "bad_kinds": watch_kinds refuses bit 37. */
#include <luma_player.h>
static const LumaFunction *f_player, *f_purple, *f_restart, *f_mode, *f_hurt, *f_kill;
static int32_t restarts_told;

static void* game_player(void) {
    void* actor = 0;
    void* args[1] = {0};
    f_player->invoke(args, &actor);
    return actor;
}

static void told(void* user, const LumaEvent* event) {
    (void)user;
    const LumaEventsGame* game = (const LumaEventsGame*)event->data;
    const long long mine = (void*)game->actor == game_player();
    switch (event->kind) {
    case LUMA_EVENTS_EVENT_PURPLE_COIN: lt_fact("purple", game->value); break;
    case LUMA_EVENTS_EVENT_CHECKPOINT: lt_fact("checkpoint", game->value); restarts_told++; break;
    case LUMA_EVENTS_EVENT_POWER_UP: lt_fact("actor_power", mine); break;
    case LUMA_EVENTS_EVENT_PLAYER_DAMAGE: lt_fact("actor_damage", mine); break;
    case LUMA_EVENTS_EVENT_PLAYER_MISS: lt_fact("actor_miss", mine); break;
    default: break;
    }
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) != 0) return 0;
    if (LUMA_ARG(call, 2, int32_t) == 6903) {
        void* none[1] = {0};
        f_purple->invoke(none, 0);
        static const int32_t place[2] = {7, 0};
        void* restart[2] = {0, (void*)place};
        f_restart->invoke(restart, 0);
        f_restart->invoke(restart, 0);
        uint16_t mode = 4;
        _Bool morph = 0;
        void* form[3] = {game_player(), &mode, &morph};
        f_mode->invoke(form, 0);
        uint16_t damage = 0; /* a hit: decLife(n) only counts down to one */
        void* hurt[2] = {game_player(), &damage};
        f_hurt->invoke(hurt, 0);
    } else if (LUMA_ARG(call, 2, int32_t) == 6904) {
        uint32_t type = 0;
        void* kill[2] = {game_player(), &type};
        f_kill->invoke(kill, 0);
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(ev, LUMA_EVENTS_NAME, "1.1"),
    LUMA_FUNCTION(f_player, "MarioAccess::getPlayerActor", "MarioActor *()"),
    LUMA_FUNCTION(f_purple, "MR::incPurpleCoin", "void()"),
    LUMA_FUNCTION(f_restart, "MR::setPlayerRestartIdInfo", "void(const PlacementId &)"),
    LUMA_FUNCTION(f_mode, "MarioActor::setPlayerMode", "void(u16, bool)"),
    LUMA_FUNCTION(f_hurt, "MarioActor::decLife", "void(u16)"),
    LUMA_FUNCTION(f_kill, "MarioActor::forceKill", "void(u32)"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({
    lt_fact("old_bits", ev->watch(lt_mod, 1u << 29, told, 0));
    lt_fact("bad_kinds", ev->watch_kinds(lt_mod, 1ull << 37, told, 0));
    lt_fact("watch", ev->watch_kinds(lt_mod, LUMA_EVENTS_ALL_KINDS, told, 0));
})
LUMA_MOD(imports, start, 0);
#else
static void told(void* user, const LumaEvent* event) {
    (void)user;
    (void)event;
    lt_fact("entered", 1);
    int32_t* volatile nowhere = 0;
    *nowhere = 1;
    lt_fact("survived", 1);
}

static const LumaImport imports[] = {
    LUMA_SERVICE(ev, LUMA_EVENTS_NAME, "1.0"),
    LUMA_SERVICE(tm, LUMA_TIME_NAME, "1.0"),
};

LT_START({ lt_fact("watch", ev->watch(lt_mod, 1u << LUMA_EVENTS_EVENT_COIN, told, 0)); })
LUMA_MOD(imports, start, 0);
#endif
