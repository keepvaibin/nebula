/* 7101-inspect-look. insp-look: run step MR::getRandom(0, 7101) on EggStarGalaxy 1: where the game is, its stages,
   the scene's actors, a pick from inside a body sensor, the collision and gravity at the player, the Grand Stars;
   and each call's planted mistakes answered LUMA_E_ARGUMENT (reported) or LUMA_E_NOT_FOUND, set_grand_stars refused
   outside Dev Mode without inspect.progress. */
#include "../loader/lt.h"
#include "../loader/lt_bad.h"
#include <luma_inspect.h>

static const LumaInspectService* inspect;

static LumaInspectStage stages[128];
static LumaInspectActor actors[1024];
static LumaInspectTri tris[64];
static LumaInspectGravity fields[16];

static int same(const char* a, const char* b) {
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void look_stages(void) {
    uint32_t count = 0;
    lt_fact("list_count_only", inspect->stage_list(lt_mod, 0, 0, &count));
    lt_fact("list_count", count);
    for (int i = 0; i < 128; i++) stages[i].size = (uint32_t)sizeof(LumaInspectStage);
    uint32_t listed = 0;
    lt_fact("list", inspect->stage_list(lt_mod, stages, 128, &listed));
    lt_fact("list_same_count", listed == count);
    int egg = 0;
    for (uint32_t i = 0; i < listed && i < 128; i++) {
        if (same(stages[i].name, "EggStarGalaxy")) {
            egg = 1;
            lt_fact("egg_scenarios", stages[i].scenarios);
            lt_fact("egg_display", stages[i].display[0] != 0);
            lt_fact("egg_star_named", stages[i].stars[0][0] != 0);
            lt_fact("egg_modded", stages[i].modded);
        }
    }
    lt_fact("egg_listed", egg);
    /* Planted: an out of null with room, a struct of an old size, a count that cannot be written. */
    lt_fact("list_null_out", inspect->stage_list(lt_mod, 0, 4, &count));
    stages[0].size = 100;
    lt_fact("list_small", inspect->stage_list(lt_mod, stages, 1, &count));
    lt_fact("list_count_unmapped", inspect->stage_list(lt_mod, 0, 0, (uint32_t*)LT_UNMAPPED));
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 7101) return 0;

    LumaInspectNow now = {0};
    now.size = (uint32_t)sizeof(now);
    lt_fact("now", inspect->stage_current(lt_mod, &now));
    lt_fact("now_stage", same(now.stage, "EggStarGalaxy"));
    lt_fact("now_scenario", now.scenario);
    lt_fact("now_zones", now.zone_count >= 1);
    lt_fact("now_unmapped", inspect->stage_current(lt_mod, (LumaInspectNow*)LT_UNMAPPED));

    look_stages();

    for (int i = 0; i < 1024; i++) actors[i].size = (uint32_t)sizeof(LumaInspectActor);
    uint32_t total = 0;
    lt_fact("actors", inspect->scene_actors(lt_mod, actors, 1024, &total));
    lt_fact("actors_count", total);
    int mario = -1;
    int named = 0;
    int nerved = 0;
    int picked = 0;
    for (uint32_t i = 0; i < total && i < 1024; i++) {
        if (mario < 0 && same(actors[i].klass, "MarioActor")) mario = (int)i;
        named += actors[i].name[0] != 0 && actors[i].klass[0] != 0;
        nerved += actors[i].nerve[0] != 0;
        /* A ray from the actor's own place: inside its body sensor for most, met at once. */
        if (picked < 8 && actors[i].alive && actors[i].sensor_radius > 0.0f) {
            const float up[3] = {0.0f, 1.0f, 0.0f};
            LumaInspectActor met = {0};
            met.size = (uint32_t)sizeof(met);
            picked += inspect->pick_actor(lt_mod, actors[i].pos, up, 1.0f, &met) == LUMA_OK && met.handle != 0;
        }
    }
    lt_fact("actors_player", mario >= 0);
    lt_fact("actors_named", named);
    lt_fact("actors_nerve", nerved);
    lt_fact("picked", picked);

    const float far_away[3] = {1.0e7f, 1.0e7f, 1.0e7f};
    const float east[3] = {1.0f, 0.0f, 0.0f};
    const float none[3] = {0.0f, 0.0f, 0.0f};
    LumaInspectActor out = {0};
    out.size = (uint32_t)sizeof(out);
    lt_fact("pick_nothing", inspect->pick_actor(lt_mod, far_away, east, 1000.0f, &out));
    lt_fact("pick_zero_dir", inspect->pick_actor(lt_mod, far_away, none, 1000.0f, &out));
    lt_fact("pick_zero_dist", inspect->pick_actor(lt_mod, far_away, east, 0.0f, &out));

    if (mario >= 0) {
        const float* at = actors[mario].pos;
        for (int i = 0; i < 64; i++) tris[i].size = (uint32_t)sizeof(LumaInspectTri);
        uint32_t near = 0;
        lt_fact("collision", inspect->collision_near(lt_mod, at, 400.0f, tris, 64, &near));
        lt_fact("collision_count", near);
        lt_fact("collision_first_floor", near > 0 && tris[0].surface == LUMA_INSPECT_FLOOR);
        lt_fact("collision_too_many", inspect->collision_near(lt_mod, at, 400.0f, tris, LUMA_INSPECT_TRIS_MOST + 1u, &near));
        lt_fact("collision_no_radius", inspect->collision_near(lt_mod, at, 0.0f, tris, 64, &near));
        lt_fact("collision_huge", inspect->collision_near(lt_mod, at, 200000.0f, tris, 64, &near));

        for (int i = 0; i < 16; i++) fields[i].size = (uint32_t)sizeof(LumaInspectGravity);
        uint32_t pulling = 0;
        lt_fact("gravity", inspect->gravity_fields(lt_mod, at, 10.0f, fields, 16, &pulling));
        lt_fact("gravity_count", pulling);
        int pulls = 0;
        for (uint32_t i = 0; i < pulling && i < 16; i++) {
            pulls += fields[i].sample[0] != 0.0f || fields[i].sample[1] != 0.0f || fields[i].sample[2] != 0.0f;
        }
        lt_fact("gravity_pulls", pulls);
    }

    uint32_t stars = 99;
    lt_fact("grand_stars", inspect->grand_stars(lt_mod, &stars));
    lt_fact("grand_stars_in_range", stars <= LUMA_INSPECT_GRAND_STARS_MOST);
    lt_fact("set_seven", inspect->set_grand_stars(lt_mod, 7));
    lt_fact("set_denied", inspect->set_grand_stars(lt_mod, 3));
    uint32_t after = 99;
    (void)inspect->grand_stars(lt_mod, &after);
    lt_fact("grand_stars_unchanged", after == stars);
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(inspect, LUMA_INSPECT_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
