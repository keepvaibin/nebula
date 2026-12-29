/* poihana-again: a Cataquack throws Mario, and meets him again while he is still in the air. A test's steps give it its
   codes through MR::getRandom(0, CODE):
   7630  the first Cataquack stays under Mario from now on, but for the steps its own throw keeps its hold shut
   7631  it is left alone
   7632  as 7630, and Mario counts as standing on the ground with the hold open (as a trample opens it) from the throw's
         launch on
   Facts: throws, how often Mario was taken; longest, the most steps running he was held; held, whether he is held now;
   taken_at, the step of its throw the Cataquack was at when it took him. */
#include "../loader/lt.h"

#include <luma_inspect.h>

typedef struct Vec3 {
    float x, y, z;
} Vec3;

static const LumaInspectService* inspect;
static const LumaFunction *f_pos, *f_gravity, *f_in_rush, *f_open;
static int32_t at_pos;

static LumaInspectActor actors[6000];
static char* cataquack;
static int code;
static int throw_step; /* of the throw that runs, 0: none */
static int throws, held_steps, longest;

static int in_rush(void) {
    unsigned char now = 0;
    void* none[] = {0};
    f_in_rush->invoke(none, &now);
    return now != 0;
}

static void find(void) {
    uint32_t count = 0;
    for (int i = 0; i < 6000; i++) actors[i].size = (uint32_t)sizeof(LumaInspectActor);
    if (inspect->scene_actors(lt_mod, actors, 6000, &count) != LUMA_OK) return;
    int found = 0;
    for (uint32_t i = 0; i < count && i < 6000; i++) {
        const char *a = actors[i].klass, *b = "Poihana";
        while (*a != 0 && *a == *b) a++, b++;
        if (*a != *b) continue;
        if (found++ == 0) cataquack = (char*)(uintptr_t)actors[i].handle;
    }
    lt_fact("cataquacks", found);
}

static int32_t each_step(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    if (cataquack == 0) return 0;
    if (in_rush()) {
        if (held_steps++ == 0) {
            lt_fact("throws", ++throws);
            lt_fact("taken_at", throw_step);
        }
        if (held_steps > longest) lt_fact("longest", longest = held_steps);
    } else {
        held_steps = 0;
    }
    if (code != 7630 && code != 7632) return 0;
    if (code == 7630 && throw_step > 0 && throw_step <= 30) return 0;
    const Vec3 *p = 0, *g = 0;
    void* none[] = {0};
    f_pos->invoke(none, &p);
    f_gravity->invoke(none, &g);
    if (p == 0 || g == 0) return 0;
    *(Vec3*)(cataquack + at_pos) = (Vec3){p->x + g->x * 130.0f, p->y + g->y * 130.0f, p->z + g->z * 130.0f};
    if (code == 7632 && throw_step >= 3) {
        const char* name = "binder";
        void* args[3] = {0, &cataquack, &name};
        f_open->invoke(args, 0);
    }
    return 0;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t);
    if (k < 7630 || k > 7632) return 0;
    LUMA_RESULT(call, int32_t) = 1;
    if (cataquack == 0) find();
    code = k;
    if (k != 7631) throws = held_steps = longest = 0;
    return 0;
}

static int32_t report(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) == 7633) {
        LUMA_RESULT(call, int32_t) = 1;
        lt_fact("held", in_rush());
    }
    return 0;
}

static int32_t throwing(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_THIS(call, char) == cataquack) throw_step++;
    return 0;
}
static int32_t thrown(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_THIS(call, char) != cataquack) return 0;
    lt_fact("thrown_after", throw_step);
    throw_step = 0;
    return 0;
}
static int32_t on_ground(LumaCall* call, void* user) {
    (void)user;
    if (code != 7632 || throw_step < 3) return 0;
    LUMA_RESULT(call, unsigned char) = 1;
    return 1;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(inspect, LUMA_INSPECT_NAME, "1.0"),
    LUMA_FUNCTION(f_pos, "MR::getPlayerPos", "Vec3f *()"),
    LUMA_FUNCTION(f_gravity, "MR::getPlayerGravity", "const Vec3f *()"),
    LUMA_FUNCTION(f_in_rush, "MR::isPlayerInRush", "bool()"),
    LUMA_FUNCTION(f_open, "MR::validateHitSensor", "void(LiveActor *, const char *)"),
    LUMA_FIELD(at_pos, "LiveActor.mPosition", "Vec3f"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, report),
    LUMA_HOOK_ON("SceneFunction::executeMovementList", "void()", LUMA_AFTER, each_step),
    LUMA_HOOK_ON("Poihana::exeShootUp", "void()", LUMA_AFTER, throwing),
    LUMA_HOOK_ON("Poihana::endShootUp", "void()", LUMA_AFTER, thrown),
    LUMA_HOOK_ON("MR::isOnGroundPlayer", "bool()", LUMA_BEFORE, on_ground),
};

LT_START({})
LUMA_MOD(imports, start, 0);
