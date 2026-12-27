/* 2968-player-cost. pl-cost-N (CASE N): at MR::getRandom(0, 4400) it starts averaging the real frame time (time.now's
   frame_ns) with the game's player alone; at 4401 "base_us" and it makes N extra players beside the start, each driven
   in a small circle; at 4402 it starts averaging again; at 4403 "us" and "made". */
#include "../loader/lt.h"
#include <luma_player.h>
#include <luma_time.h>

static const LumaPlayerService* player;
static const LumaTimeService* clock_of;
static const LumaFunction* f_player;
static int32_t f_pos, f_gravity, f_live;
static const LumaFunction* f_scene;
static unsigned long long bytes_before;

static unsigned long long scene_bytes(void) {
    void* arena = 0;
    void* args[1] = {0};
    f_scene->invoke(args, &arena);
    return arena ? *(const unsigned long long*)((const char*)arena + f_live) : 0;
}
static LumaActor made[LUMA_PLAYER_MOST_EXTRA];
static int32_t count, averaging, frames, turn;
static long long total;

static void* game_player(void) {
    void* actor = 0;
    void* args[1] = {0};
    f_player->invoke(args, &actor);
    return actor;
}

static int32_t moved(LumaCall* call, void* user) {
    (void)user;
    if (call->args[0] != game_player()) return 0;
    LumaTimeNow now = {0};
    now.size = sizeof(now);
    if (averaging && clock_of->now(lt_mod, &now) == LUMA_OK) {
        total += now.frame_ns;
        frames++;
    }
    turn++;
    for (int32_t i = 0; i < count; i++) {
        LumaPlayerInputState state = {0};
        state.size = sizeof(state);
        const int32_t side = (turn / 30 + i) % 4;
        state.stick[0] = side == 0 ? 0.6f : side == 2 ? -0.6f : 0.0f;
        state.stick[1] = side == 1 ? 0.6f : side == 3 ? -0.6f : 0.0f;
        player->set_input(lt_mod, made[i], &state);
    }
    return 0;
}

static void begin_average(void) {
    total = 0;
    frames = 0;
    averaging = 1;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) != 0) return 0;
    switch (LUMA_ARG(call, 2, int32_t)) {
    case 4400: lt_fact("t", 0); begin_average(); break;
    case 4401: {
        averaging = 0;
        lt_fact("base_us", frames ? total / frames / 1000 : 0);
        bytes_before = scene_bytes();
        const float* const pos = (const float*)((const char*)game_player() + f_pos);
        const float* const down = (const float*)((const char*)game_player() + f_gravity);
        const float side[3] = {down[1], -down[0], 0.0f};
        for (int32_t i = 0; i < CASE; i++) {
            LumaPlayerInit init = {0};
            init.size = sizeof(init);
            init.input = LUMA_PLAYER_INPUT_NONE;
            const float by = (float)((i % 2 ? 1 : -1) * (i / 2 + 1)) * 110.0f;
            for (int k = 0; k < 3; k++) init.pos[k] = pos[k] + side[k] * by;
            if (player->make(lt_mod, &init, &made[count]) == LUMA_OK) count++;
        }
        break;
    }
    case 4402: lt_fact("t", 2); begin_average(); break;
    case 4403:
        averaging = 0;
        lt_fact("us", frames ? total / frames / 1000 : 0);
        lt_fact("made", count);
        lt_fact("kb_each", count ? (long long)((scene_bytes() - bytes_before) / 1024u) / count : 0);
        break;
    default: break;
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(player, LUMA_PLAYER_NAME, "1.2"),
    LUMA_SERVICE(clock_of, LUMA_TIME_NAME, "1.0"),
    LUMA_FUNCTION(f_player, "MarioAccess::getPlayerActor", "MarioActor *()"),
    LUMA_FIELD(f_pos, "LiveActor.mPosition", "Vec3f"),
    LUMA_FIELD(f_gravity, "LiveActor.mGravity", "Vec3f"),
    LUMA_FUNCTION(f_scene, "Arenas::scene", "NebulaArena *()"),
    LUMA_FIELD(f_live, "NebulaArena.mLive", "u64"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
    LUMA_HOOK_ON("MarioActor::movement", "void()", LUMA_BEFORE, moved),
};

LT_START({})
LUMA_MOD(imports, start, 0);
