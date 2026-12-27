/* 2967-player-driven (contract services-player 1.2). pl-drive, by run steps MR::getRandom(0, k):
   4360 two extra players with no input, A and B, beside the start; B's mJumpHeight raised (set_tuning). The refusals:
   set_input on the game's player ("own": LUMA_E_HANDLE), a stick that is not a number ("nan"), set_tuning with an
   unknown name ("unknown": LUMA_E_NOT_FOUND) and with too many ("many": LUMA_E_LIMIT).
   4361 "still": neither moved; A's stick forward. 4362 "walked": A moved more than 100, B did not; A let go.
   4363 both hold jump. 4364 (several) the height of each above where it stood; 4365 "jumped": A rose more than 60;
   "higher": B rose a fifth more than A; let go. 4366 A and B made again at one place, pvp off. 4367 "overlap": they
   stand in each other; set_pvp(PUSH). 4368 "pushed": they stand more than 80 apart; pvp off.
   4369 set_respawn for A, then MarioActor::forceKill on it. 4370 "back": A stands within 200 of the respawn place. */
#include "../loader/lt.h"
#include <luma_player.h>

static const LumaPlayerService* player;
static const LumaFunction* f_player;
static const LumaFunction* f_kill;
static int32_t f_pos, f_gravity, f_health;
static uint32_t health_b;
static float top, low;

static LumaActor a, b;
static float stood_a[3], stood_b[3], rise_a, rise_b, respawn[3];

static void* scene_player(void) {
    void* actor = 0;
    void* args[1] = {0};
    f_player->invoke(args, &actor);
    return actor;
}

static float* at(const void* actor, int32_t field) { return (float*)((char*)actor + field); }

static float apart2(const float* x, const float* y) {
    float sum = 0.0f;
    for (int i = 0; i < 3; i++) sum += (x[i] - y[i]) * (x[i] - y[i]);
    return sum;
}

static void keep(float* to, const float* from) {
    for (int i = 0; i < 3; i++) to[i] = from[i];
}

static float risen(const void* actor, const float* from) {
    const float* const down = at(actor, f_gravity);
    float height = 0.0f;
    for (int i = 0; i < 3; i++) height -= (at(actor, f_pos)[i] - from[i]) * down[i];
    return height;
}

static int32_t drive(LumaActor who, uint32_t buttons, float forward) {
    LumaPlayerInputState state = {0};
    state.size = (uint32_t)sizeof(state);
    state.buttons = buttons;
    state.stick[1] = forward;
    return player->set_input(lt_mod, who, &state);
}

static int32_t make_at(float side_by, LumaActor* out) {
    const float* const pos = at(scene_player(), f_pos);
    const float* const down = at(scene_player(), f_gravity);
    const float side[3] = {down[1], -down[0], 0.0f};
    LumaPlayerInit init = {0};
    init.size = (uint32_t)sizeof(init);
    init.input = LUMA_PLAYER_INPUT_NONE;
    for (int i = 0; i < 3; i++) init.pos[i] = pos[i] + side[i] * side_by;
    return player->make(lt_mod, &init, out);
}

static void first(void) {
    lt_fact("made", (make_at(200.0f, &a) == LUMA_OK) + (make_at(-200.0f, &b) == LUMA_OK));
    static const LumaPlayerConstant high[2] = {{"mJumpHeight", 0, 40.0f}, {"mJumpHeight", 1, 40.0f}};
    LumaPlayerTuning tuning = {(uint32_t)sizeof(tuning), 2u, high};
    lt_fact("tune", player->set_tuning(lt_mod, b, &tuning));
    static const LumaPlayerConstant wrong[1] = {{"mNoSuchNumber", 0, 1.0f}};
    LumaPlayerTuning bad = {(uint32_t)sizeof(bad), 1u, wrong};
    lt_fact("unknown", player->set_tuning(lt_mod, a, &bad));
    bad.count = LUMA_PLAYER_TUNING_MOST + 1u;
    lt_fact("many", player->set_tuning(lt_mod, a, &bad));
    lt_fact("own", drive(scene_player(), 0, 0.0f));
    const float zero = 0.0f;
    lt_fact("nan", drive(a, 0, zero / zero));
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) != 0) return 0;
    switch (LUMA_ARG(call, 2, int32_t)) {
    case 4360: first(); break;
    case 4361:
        keep(stood_a, at(a, f_pos));
        keep(stood_b, at(b, f_pos));
        lt_fact("go", drive(a, 0, 1.0f));
        break;
    case 4362:
        lt_fact("walked", apart2(at(a, f_pos), stood_a) > 100.0f * 100.0f);
        lt_fact("b_moved", (long long)apart2(at(b, f_pos), stood_b));
        lt_fact("a_moved", (long long)apart2(at(a, f_pos), stood_a));
        lt_fact("b_stayed", apart2(at(b, f_pos), stood_b) < apart2(at(a, f_pos), stood_a) / 16.0f);
        drive(a, 0, 0.0f);
        break;
    case 4363:
        keep(stood_a, at(a, f_pos));
        keep(stood_b, at(b, f_pos));
        drive(a, LUMA_PLAYER_BUTTON_JUMP, 0.0f);
        drive(b, LUMA_PLAYER_BUTTON_JUMP, 0.0f);
        break;
    case 4364:
        if (risen(a, stood_a) > rise_a) rise_a = risen(a, stood_a);
        if (risen(b, stood_b) > rise_b) rise_b = risen(b, stood_b);
        break;
    case 4365:
        lt_fact("rise_a", (long long)rise_a);
        lt_fact("rise_b", (long long)rise_b);
        lt_fact("jumped", rise_a > 60.0f);
        lt_fact("higher", rise_b > rise_a * 1.2f);
        drive(a, 0, 0.0f);
        drive(b, 0, 0.0f);
        break;
    case 4366:
        lt_fact("gone", (player->remove(lt_mod, a) == LUMA_OK) + (player->remove(lt_mod, b) == LUMA_OK));
        lt_fact("again", (make_at(250.0f, &a) == LUMA_OK) + (make_at(251.0f, &b) == LUMA_OK));
        lt_fact("apart0", (long long)apart2(at(a, f_pos), at(b, f_pos)));
        break;
    case 4367:
        lt_fact("apart", (long long)apart2(at(a, f_pos), at(b, f_pos)));
        lt_fact("overlap", apart2(at(a, f_pos), at(b, f_pos)) < 40.0f * 40.0f);
        lt_fact("pvp", player->set_pvp(lt_mod, LUMA_PLAYER_PVP_PUSH));
        lt_fact("pvp_bad", player->set_pvp(lt_mod, 64u));
        break;
    case 4368:
        lt_fact("apart_push", (long long)apart2(at(a, f_pos), at(b, f_pos)));
        lt_fact("pushed", apart2(at(a, f_pos), at(b, f_pos)) > 110.0f * 110.0f);
        player->set_pvp(lt_mod, 0);
        break;
    case 4369: {
        const float* const down = at(scene_player(), f_gravity);
        const float side[3] = {down[1], -down[0], 0.0f};
        LumaPlayerRespawn to = {0};
        to.size = (uint32_t)sizeof(to);
        for (int i = 0; i < 3; i++) respawn[i] = to.pos[i] = at(scene_player(), f_pos)[i] - side[i] * 600.0f;
        lt_fact("set_respawn", player->set_respawn(lt_mod, a, &to));
        uint32_t type = 0;
        void* args[2] = {(void*)a, &type};
        f_kill->invoke(args, 0);
        break;
    }
    case 4370:
        lt_fact("back_far", (long long)apart2(at(a, f_pos), respawn));
        {
            const float* const down = at(scene_player(), f_gravity);
            float d[3], along = 0.0f, flat = 0.0f;
            for (int i = 0; i < 3; i++) d[i] = at(a, f_pos)[i] - respawn[i], along += d[i] * down[i];
            for (int i = 0; i < 3; i++) d[i] -= down[i] * along, flat += d[i] * d[i];
            lt_fact("back_flat", (long long)flat);
            lt_fact("back_down", (long long)along);
            lt_fact("back", flat < 100.0f * 100.0f);
        }
        break;
    case 4371: /* friendly fire: two players 130 apart */
        player->remove(lt_mod, a);
        player->remove(lt_mod, b);
        make_at(300.0f, &a);
        make_at(430.0f, &b);
        break;
    case 4372:
        keep(stood_b, at(b, f_pos));
        health_b = *(const uint32_t*)((const char*)b + f_health);
        drive(a, LUMA_PLAYER_BUTTON_SPIN, 0.0f);
        break;
    case 4373:
        lt_fact("ff_off_moved", (long long)apart2(at(b, f_pos), stood_b));
        lt_fact("ff_off_hurt", (long long)health_b - (long long)*(const uint32_t*)((const char*)b + f_health));
        drive(a, 0, 0.0f);
        break;
    case 4374:
        keep(stood_b, at(b, f_pos));
        health_b = *(const uint32_t*)((const char*)b + f_health);
        lt_fact("ff_set", player->set_pvp(lt_mod, LUMA_PLAYER_PVP_FRIENDLY_FIRE));
        drive(a, LUMA_PLAYER_BUTTON_SPIN, 0.0f);
        break;
    case 4375:
        lt_fact("ff_on_moved", (long long)apart2(at(b, f_pos), stood_b));
        lt_fact("ff_on_hurt", (long long)health_b - (long long)*(const uint32_t*)((const char*)b + f_health));
        drive(a, 0, 0.0f);
        player->set_pvp(lt_mod, 0);
        break;
    case 4376: { /* bounce: A made above B */
        player->remove(lt_mod, a);
        player->remove(lt_mod, b);
        make_at(350.0f, &b);
        const float* const down = at(scene_player(), f_gravity);
        LumaPlayerInit init = {0};
        init.size = (uint32_t)sizeof(init);
        init.input = LUMA_PLAYER_INPUT_NONE;
        const float side[3] = {down[1], -down[0], 0.0f};
        for (int i = 0; i < 3; i++) init.pos[i] = at(scene_player(), f_pos)[i] + side[i] * 350.0f - down[i] * 500.0f;
        lt_fact("above", player->make(lt_mod, &init, &a));
        player->set_pvp(lt_mod, LUMA_PLAYER_PVP_BOUNCE);
        low = 100000.0f;
        top = 0.0f;
        break;
    }
    case 4377: { /* many times: the lowest A came above B, then the highest after it */
        const float height = risen(a, at(b, f_pos));
        if (height < low) low = height, top = height;
        if (height > top) top = height;
        break;
    }
    case 4378:
        lt_fact("low", (long long)low);
        lt_fact("rebound", (long long)(top - low));
        lt_fact("bounced", top - low > 150.0f);
        player->set_pvp(lt_mod, 0);
        break;
    default: break;
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(player, LUMA_PLAYER_NAME, "1.2"),
    LUMA_FUNCTION(f_player, "MarioAccess::getPlayerActor", "MarioActor *()"),
    LUMA_FUNCTION(f_kill, "MarioActor::forceKill", "void(u32)"),
    LUMA_FIELD(f_pos, "LiveActor.mPosition", "Vec3f"),
    LUMA_FIELD(f_gravity, "LiveActor.mGravity", "Vec3f"),
    LUMA_FIELD(f_health, "MarioActor.mHealth", "u32"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
