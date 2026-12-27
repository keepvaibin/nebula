/* 2971-player-stage-change and 2972-player-takeout. CASE 1 (pl-stage): at MR::getRandom(0, 4410) fifteen extra players
   ("made"), driven, with pvp on and one tuned; 4411 the stage is loaded again with them standing; 4412 in the new scene:
   the old handle is no player ("old": LUMA_E_HANDLE) and fifteen are made again ("again"). CASE 2 (pl-fault): the same
   fifteen, then at 4413 the mod faults and is taken out; pl-after (CASE 3) at 4414 makes fifteen of its own
   ("after": 15, so the fault's were given back) and reads that the game's player is alive ("alive"). */
#include "../loader/lt.h"
#include <luma_player.h>

static const LumaPlayerService* player;
static const LumaFunction* f_player;
#if CASE == 1
static const LumaFunction* f_change;
#endif
static int32_t f_pos, f_gravity;
static LumaActor made[LUMA_PLAYER_MOST_EXTRA];

static void* game_player(void) {
    void* actor = 0;
    void* args[1] = {0};
    f_player->invoke(args, &actor);
    return actor;
}

static int32_t fill(void) {
    const float* const pos = (const float*)((const char*)game_player() + f_pos);
    const float* const down = (const float*)((const char*)game_player() + f_gravity);
    const float side[3] = {down[1], -down[0], 0.0f};
    int32_t count = 0;
    for (int32_t i = 0; i < (int32_t)LUMA_PLAYER_MOST_EXTRA; i++) {
        LumaPlayerInit init = {0};
        init.size = sizeof(init);
        init.input = LUMA_PLAYER_INPUT_NONE;
        const float by = (float)((i % 2 ? 1 : -1) * (i / 2 + 1)) * 110.0f;
        for (int k = 0; k < 3; k++) init.pos[k] = pos[k] + side[k] * by;
        if (player->make(lt_mod, &init, &made[i]) != LUMA_OK) continue;
        count++;
        LumaPlayerInputState state = {0};
        state.size = sizeof(state);
        state.stick[1] = 0.5f;
        state.buttons = i % 2 ? LUMA_PLAYER_BUTTON_JUMP : 0;
        player->set_input(lt_mod, made[i], &state);
    }
    static const LumaPlayerConstant high[1] = {{"mJumpHeight", 0, 30.0f}};
    LumaPlayerTuning tuning = {(uint32_t)sizeof(tuning), high, 1u};
    player->set_tuning(lt_mod, made[0], &tuning);
    player->set_pvp(lt_mod, LUMA_PLAYER_PVP_ALL);
    return count;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) != 0) return 0;
    const int32_t k = LUMA_ARG(call, 2, int32_t);
#if CASE == 3
    if (k == 4414) {
        lt_fact("after", fill());
        lt_fact("alive", game_player() != 0);
    }
#else
    if (k == 4410) lt_fact("made", fill());
#if CASE == 1
    if (k == 4411) {
        const char* stage = "EggStarGalaxy";
        int32_t scenario = 1;
        void* args[3] = {0, &stage, &scenario};
        f_change->invoke(args, 0);
    }
    if (k == 4412) {
        lt_fact("old", player->remove(lt_mod, made[3]));
        lt_fact("again", fill());
    }
#else
    if (k == 4413) {
        lt_fact("faulting", 1);
        *(volatile int32_t*)0 = 1;
    }
#endif
#endif
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(player, LUMA_PLAYER_NAME, "1.2"),
    LUMA_FUNCTION(f_player, "MarioAccess::getPlayerActor", "MarioActor *()"),
    LUMA_FIELD(f_pos, "LiveActor.mPosition", "Vec3f"),
    LUMA_FIELD(f_gravity, "LiveActor.mGravity", "Vec3f"),
#if CASE == 1
    LUMA_FUNCTION(f_change, "MR::requestChangeStageInGameMoving", "void(const char *, s32)"),
#endif
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
