/* 2966-player-extra-rides (contract services-player). pl-ride makes a Fluff beside the game's player (run step
   MR::getRandom(0, 4350)), sends it up as a spin does (4351) and makes an extra player with no input on top of it
   (4352), who takes hold of it, floats down and is let off.
   In every updateRide of the Fluff: "rides", and "for_extra", those in which the game's player functions mean the extra
   player. At its endBind: "ended", and "end_for_extra". After it (4353), "scene_bound", the game's player held (0),
   "scene_moved", whether he moved more than 50 (0: the ride was never his), "extra_off", the extra player's place more
   than 100 from the made one (1: it rode), "outside", the player functions mean the game's player again (1), "camera",
   the view watches a point nearer the game's player than the extra's (1), and "done". */
#include "../loader/lt.h"
#include <luma_player.h>

static const LumaPlayerService* player;
static const LumaFunction* f_player;
static const LumaFunction* f_punch;
static const LumaFunction* f_bound;
static const LumaFunction* f_watch;
static int32_t f_pos, f_gravity;

static void* fluff;
static void* scene_player;
static LumaActor extra;
static float scene_pos[3], made_pos[3];
static int32_t rides, rides_for_extra, ended;

static void* acting(void) {
    void* actor = 0;
    void* args[1] = {0};
    f_player->invoke(args, &actor);
    return actor;
}

static const float* at(const void* actor, int32_t field) { return (const float*)((const char*)actor + field); }

static float apart(const float* a, const float* b) {
    float sum = 0.0f;
    for (int i = 0; i < 3; i++) sum += (a[i] - b[i]) * (a[i] - b[i]);
    return sum;
}

static void make_fluff(void) {
    scene_player = acting();
    const float* const pos = at(scene_player, f_pos);
    const float* const down = at(scene_player, f_gravity);
    LumaMakePlace place = {0};
    place.size = (uint32_t)sizeof(place);
    /* Across from him: at right angles to the pull. */
    const float side[3] = {down[1], -down[0], 0.0f};
    for (int i = 0; i < 3; i++) {
        scene_pos[i] = pos[i];
        place.pos[i] = pos[i] + side[i] * 400.0f - down[i] * 150.0f;
        place.scale[i] = 1.0f;
    }
    for (int i = 0; i < 8; i++) place.args[i] = -1;
    lt_fact("fluff", lt_core->make(lt_mod, "Fluff", 1, &place, 0, &fluff));
}

static void send_up(void) {
    if (fluff == 0) return;
    uint32_t punch = 1; /* ACTMES_PLAYER_PUNCH */
    void* none = 0;
    _Bool taken = 0;
    void* args[4] = {fluff, &punch, &none, &none};
    f_punch->invoke(args, &taken);
}

static void make_extra(void) {
    if (fluff == 0) return;
    const float* const pos = at(fluff, f_pos);
    const float* const down = at(scene_player, f_gravity);
    LumaPlayerInit init = {0};
    init.size = (uint32_t)sizeof(init);
    init.input = LUMA_PLAYER_INPUT_NONE;
    for (int i = 0; i < 3; i++) init.pos[i] = made_pos[i] = pos[i] - down[i] * 60.0f;
    lt_fact("extra", player->make(lt_mod, &init, &extra));
}

static void look(void) {
    if (extra == 0) return;
    _Bool bound = 1;
    void* none[1] = {0};
    f_bound->invoke(none, &bound);
    const float* watch = 0;
    f_watch->invoke(none, &watch);
    lt_fact("rides", rides > 0);
    lt_fact("for_extra", rides == rides_for_extra);
    lt_fact("scene_bound", bound);
    lt_fact("scene_moved", apart(at(scene_player, f_pos), scene_pos) > 50.0f * 50.0f);
    lt_fact("extra_off", apart(at(extra, f_pos), made_pos) > 100.0f * 100.0f);
    lt_fact("outside", acting() == scene_player);
    lt_fact("camera", apart(watch, at(scene_player, f_pos)) < apart(watch, at(extra, f_pos)));
    lt_fact("done", 1);
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) != 0) return 0;
    switch (LUMA_ARG(call, 2, int32_t)) {
    case 4350: make_fluff(); break;
    case 4351: send_up(); break;
    case 4352: make_extra(); break;
    case 4353: look(); break;
    default: return 0;
    }
    return 0;
}

static int32_t ride(LumaCall* call, void* user) {
    (void)user;
    (void)call;
    if (extra == 0 || call->args[0] != fluff) return 0;
    rides++;
    rides_for_extra += acting() == extra;
    return 0;
}

static int32_t end(LumaCall* call, void* user) {
    (void)user;
    if (extra == 0 || ended != 0 || call->args[0] != fluff) return 0;
    ended = 1;
    lt_fact("end_for_extra", acting() == extra);
    lt_fact("ended", 1);
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(player, LUMA_PLAYER_NAME, "1.0"),
    LUMA_FUNCTION(f_player, "MarioAccess::getPlayerActor", "MarioActor *()"),
    LUMA_FUNCTION(f_punch, "Fluff::receiveMsgPlayerAttack", "bool(u32, HitSensor *, HitSensor *)"),
    LUMA_FUNCTION(f_bound, "MR::isPlayerInBind", "bool()"),
    LUMA_FUNCTION(f_watch, "MR::getCameraWatchPos", "const Vec3f &()"),
    LUMA_FIELD(f_pos, "LiveActor.mPosition", "Vec3f"),
    LUMA_FIELD(f_gravity, "LiveActor.mGravity", "Vec3f"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
    LUMA_HOOK_ON("Fluff::updateRide", "bool()", LUMA_BEFORE, ride),
    LUMA_HOOK_ON("Fluff::endBind", "void(f32)", LUMA_BEFORE, end),
};

LT_START({})
LUMA_MOD(imports, start, 0);
