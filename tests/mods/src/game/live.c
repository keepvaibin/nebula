/* The game service 1.2 (native/include/luma_game.h): one source, one case each (-DCASE=n):
   game-live      (1) 7220: without save.game. At k 1 the running changes and their readbacks (object, progression row,
                      comet schedule), the progress read, a star not given (denied), warp's refusals, the random state.
                      At k 2 the random state some frames after a seed.
   game-progress  (2) 7221: with save.game. Stars, Grand and Green Stars, domes, a story flag and Luigi, each given,
                      read back and taken back.
   game-colliders (3) 7222: a box in the air added, moved and taken out, read back with the inspect service's
                      collision_near; a sphere and a mesh; the refusals and the 128 limit; then a box under Mario's
                      feet, which carries them up, and its removal, which drops them.
   game-takeout   (4) 7223: at k 1 an object change, a row change, a comet schedule and a box; the run then takes the
                      mod out.
   game-after     (5) 7223: beside it, reads each at k 0 (before), k 1 (changed) and k 2 (after the take-out: as before).
   game-warp      (6) 7224: at k 1 a box and a warp to the same stage; at k 2, in the new scene, the box is gone, its
                      handle stale, and a new one stands.
   Run steps call MR::getRandom(0, 4240 + k) and the hook gives 1. */
#include "../loader/lt.h"
#include <luma_game.h>
#include <luma_inspect.h>

#ifndef CASE
#error CASE
#endif

__attribute__((unused)) static const LumaGameService* game;
__attribute__((unused)) static const LumaInspectService* inspect;

__attribute__((unused)) static int32_t same(const char* a, const char* b) {
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

__attribute__((unused)) static void copy(char* to, const char* from) {
    while ((*to++ = *from++) != 0) {
    }
}

#if CASE >= 3
__attribute__((unused)) static float mario[3];
__attribute__((unused)) static LumaGameCollider box, floorBox, sphere, mesh;

/* Mario's place; 0 while there is none. */
__attribute__((unused)) static int32_t find_mario(float out[3]) {
    static LumaInspectActor actors[4096];
    uint32_t count = 0;
    for (unsigned i = 0; i < 4096; i++) actors[i].size = sizeof(LumaInspectActor);
    if (inspect->scene_actors(lt_mod, actors, 4096, &count) != LUMA_OK) return 0;
    for (uint32_t i = 0; i < count && i < 4096; i++) {
        if (same(actors[i].klass, "MarioActor")) {
            for (int k = 0; k < 3; k++) out[k] = actors[i].pos[k];
            return 1;
        }
    }
    return 0;
}

/* The collision triangles within `radius` of a point 3000 above `mario`, x to the side. */
__attribute__((unused)) static long long near_count(float x, float radius) {
    static LumaInspectTri tris[512];
    const float at[3] = {mario[0] + x, mario[1] + 3000.0f, mario[2]};
    uint32_t count = 0;
    for (unsigned i = 0; i < 512; i++) tris[i].size = sizeof(LumaInspectTri);
    const int32_t status = inspect->collision_near(lt_mod, at, radius, tris, 512, &count);
    return status == LUMA_OK ? (long long)count : status;
}

__attribute__((unused)) static LumaGameColliderDesc box_at(float x, float y, float z, float hx, float hy, float hz) {
    LumaGameColliderDesc d = {.size = sizeof(LumaGameColliderDesc), .shape = LUMA_GAME_COLLIDER_BOX};
    d.position[0] = x;
    d.position[1] = y;
    d.position[2] = z;
    d.half_size[0] = hx;
    d.half_size[1] = hy;
    d.half_size[2] = hz;
    return d;
}

__attribute__((unused)) static int32_t add(const LumaGameColliderDesc* d, LumaGameCollider* out) {
    return game->add_collider(lt_mod, d, out);
}
#endif

/* The Kuribo swap, the row's kind and dome 1's comet count, as facts named with `when`. */
#if CASE == 4 || CASE == 5
__attribute__((unused)) static void read_rules(const char* when) {
    char key[64];
    char text[96];
    game->object_change(lt_mod, LUMA_GAME_OBJECTS_PLACED, "Kuribo", text, sizeof(text));
    *lt_put(lt_put(key, "kuribo_"), when) = 0;
    lt_fact(key, same(text, "Coin"));
    LumaGameFlag flag = {.size = sizeof(LumaGameFlag)};
    game->event_flag(lt_mod, "AppearSurfingLv1Galaxy", &flag);
    *lt_put(lt_put(key, "row_"), when) = 0;
    lt_fact(key, flag.kind == LUMA_GAME_FLAG_STARS && flag.a == 3);
    static LumaGameComet comets[LUMA_GAME_COMETS_MOST];
    uint32_t count = 0;
    game->comet_schedule(lt_mod, 1, comets, LUMA_GAME_COMETS_MOST, &count);
    *lt_put(lt_put(key, "comets_"), when) = 0;
    lt_fact(key, count == 1);
}
#endif

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 4240;
    if (k < 0 || k > 9) return 0;
#if CASE == 1
    if (k == 1) {
        char text[96];
        lt_fact("object_before", game->object_change(lt_mod, LUMA_GAME_OBJECTS_PLACED, "Kuribo", text, sizeof(text)));
        lt_fact("object_before_same", same(text, "Kuribo"));
        lt_fact("change", game->change_object(lt_mod, LUMA_GAME_OBJECTS_PLACED, "Kuribo", "Coin"));
        lt_fact("object_after", game->object_change(lt_mod, LUMA_GAME_OBJECTS_PLACED, "kuribo", text, sizeof(text)));
        lt_fact("object_after_coin", same(text, "Coin"));
        lt_fact("change_none", game->change_object(lt_mod, LUMA_GAME_OBJECTS_PLACED, "Kuribo", 0));
        lt_fact("object_none", game->object_change(lt_mod, LUMA_GAME_OBJECTS_PLACED, "Kuribo", text, sizeof(text)));
        lt_fact("change_where", game->change_object(lt_mod, 99, "Kuribo", "Coin"));
        lt_fact("change_null", game->change_object(lt_mod, LUMA_GAME_OBJECTS_PLACED, 0, "Coin"));
        lt_fact("read_short", game->object_change(lt_mod, LUMA_GAME_OBJECTS_PLACED, "Koopa", text, 3));
        lt_fact("read_short_cut", same(text, "Ko"));

        LumaGameFlag flag = {.size = sizeof(LumaGameFlag)};
        lt_fact("flag", game->event_flag(lt_mod, "AppearSurfingLv1Galaxy", &flag));
        flag.kind = LUMA_GAME_FLAG_STARS;
        flag.a = 3;
        flag.b = 0;
        flag.first[0] = 0;
        flag.second[0] = 0;
        lt_fact("flag_change", game->change_event_flag(lt_mod, &flag));
        LumaGameFlag after = {.size = sizeof(LumaGameFlag)};
        lt_fact("flag_read", game->event_flag(lt_mod, "AppearSurfingLv1Galaxy", &after));
        lt_fact("flag_read_a", after.a);
        copy(flag.name, "NoSuchRow");
        lt_fact("flag_missing", game->change_event_flag(lt_mod, &flag));
        copy(flag.name, "SpecialStarGrand1");
        lt_fact("flag_special", game->change_event_flag(lt_mod, &flag));

        static LumaGameComet comets[LUMA_GAME_COMETS_MOST];
        uint32_t count = 0;
        lt_fact("comets", game->comet_schedule(lt_mod, 1, comets, LUMA_GAME_COMETS_MOST, &count));
        lt_fact("comets_some", count > 1);
        LumaGameComet one = {.size = sizeof(LumaGameComet)};
        copy(one.galaxy, "EggStarGalaxy");
        one.purple_coins = 1;
        lt_fact("comet_change", game->change_comet_schedule(lt_mod, 1, &one, 1));
        lt_fact("comet_read", game->comet_schedule(lt_mod, 1, comets, LUMA_GAME_COMETS_MOST, &count));
        lt_fact("comet_count", count);
        lt_fact("comet_galaxy", same(comets[0].galaxy, "EggStarGalaxy"));
        lt_fact("comet_purple", comets[0].purple_coins);
        lt_fact("comet_zero", game->change_comet_schedule(lt_mod, 1, &one, 0));
        lt_fact("comet_dome", game->comet_schedule(lt_mod, 40, comets, 1, &count));
        copy(one.galaxy, "NoSuchGalaxy");
        lt_fact("comet_missing", game->change_comet_schedule(lt_mod, 1, &one, 1));

        LumaGameProgress p = {.size = sizeof(LumaGameProgress)};
        lt_fact("progress", game->progress(lt_mod, &p));
        lt_fact("protected", p.protected_save);
        p.size = 8;
        lt_fact("progress_small", game->progress(lt_mod, &p));
        uint32_t has = 9;
        lt_fact("star", game->power_star(lt_mod, "EggStarGalaxy", 1, &has));
        lt_fact("star_missing", game->power_star(lt_mod, "EggStarGalaxy", 99, &has));
        lt_fact("star_denied", game->set_power_star(lt_mod, "EggStarGalaxy", 1, 1));
        lt_fact("grand_denied", game->set_grand_star(lt_mod, 1, 1));
        lt_fact("luigi_denied", game->set_luigi_unlocked(lt_mod, 1));
        lt_fact("warp_stage", game->warp(lt_mod, "NoSuchStage", 1, 0));
        lt_fact("warp_scenario", game->warp(lt_mod, "EggStarGalaxy", 0, 0));
        lt_fact("warp_spawn", game->warp(lt_mod, "EggStarGalaxy", 1, 999));
        lt_fact("warp_null", game->warp(lt_mod, 0, 1, 0));

        uint32_t state = 0;
        lt_fact("seed", game->seed_random(lt_mod, 12345));
        lt_fact("state", game->random_state(lt_mod, &state));
        lt_fact("state_is_seed", state == 12345);
        lt_fact("state_null", game->random_state(lt_mod, 0));
    }
    if (k == 2) {
        uint32_t state = 0;
        game->random_state(lt_mod, &state);
        lt_fact("state_later", state);
    }
#elif CASE == 2
    if (k == 1) {
        LumaGameProgress p = {.size = sizeof(LumaGameProgress)};
        game->progress(lt_mod, &p);
        const uint32_t stars = p.power_stars;
        uint32_t has = 9;
        lt_fact("give", game->set_power_star(lt_mod, "EggStarGalaxy", 1, 1));
        game->power_star(lt_mod, "EggStarGalaxy", 1, &has);
        lt_fact("given", has);
        game->progress(lt_mod, &p);
        lt_fact("one_more", p.power_stars == stars + 1);
        lt_fact("revoke", game->set_power_star(lt_mod, "EggStarGalaxy", 1, 0));
        game->power_star(lt_mod, "EggStarGalaxy", 1, &has);
        lt_fact("revoked", has);
        lt_fact("domes", game->set_open_domes(lt_mod, 3));
        game->progress(lt_mod, &p);
        lt_fact("domes_open", p.open_domes);
        lt_fact("domes_grand", p.grand_stars);
        lt_fact("domes_none", game->set_open_domes(lt_mod, 0));
        game->progress(lt_mod, &p);
        lt_fact("domes_after", p.grand_stars);
        lt_fact("domes_past", game->set_open_domes(lt_mod, 7));
        lt_fact("grand", game->set_grand_star(lt_mod, 2, 1));
        lt_fact("grand_number", game->set_grand_star(lt_mod, 8, 1));
        lt_fact("green", game->set_green_star(lt_mod, 3, 1));
        game->progress(lt_mod, &p);
        lt_fact("grand_bits", p.grand_stars);
        lt_fact("green_bits", p.green_stars);
        game->set_grand_star(lt_mod, 2, 0);
        game->set_green_star(lt_mod, 3, 0);
        uint32_t on = 9;
        lt_fact("story", game->story_flag(lt_mod, "RosettaTalkAfterNormalEnding", &on));
        lt_fact("story_off", on);
        lt_fact("story_set", game->set_story_flag(lt_mod, "RosettaTalkAfterNormalEnding", 1));
        game->story_flag(lt_mod, "RosettaTalkAfterNormalEnding", &on);
        lt_fact("story_on", on);
        game->set_story_flag(lt_mod, "RosettaTalkAfterNormalEnding", 0);
        lt_fact("story_derived", game->set_story_flag(lt_mod, "AppearSurfingLv1Galaxy", 1));
        lt_fact("story_missing", game->set_story_flag(lt_mod, "NoSuchRow", 1));
        lt_fact("story_two", game->set_story_flag(lt_mod, "RosettaTalkAfterNormalEnding", 2));
        lt_fact("luigi", game->set_luigi_unlocked(lt_mod, 1));
        game->progress(lt_mod, &p);
        lt_fact("luigi_unlocked", p.luigi_unlocked);
        game->set_luigi_unlocked(lt_mod, 0);
    }
#elif CASE == 3
    if (k == 1) {
        lt_fact("mario", find_mario(mario));
        lt_fact("air_before", near_count(0, 600));
        LumaGameColliderDesc d = box_at(mario[0], mario[1] + 3000.0f, mario[2], 200, 50, 200);
        lt_fact("add", add(&d, &box));
        d = box_at(mario[0] + 2000.0f, mario[1] + 3000.0f, mario[2], 0, 0, 0);
        d.shape = LUMA_GAME_COLLIDER_SPHERE;
        d.radius = 150;
        lt_fact("add_sphere", add(&d, &sphere));
        d.shape = LUMA_GAME_COLLIDER_MESH;
        d.radius = 0;
        d.position[0] = mario[0] + 4000.0f;
        const float points[12] = {0, 0, 0, 200, 0, 0, 0, 200, 0, 0, 0, 200};
        const uint32_t faces[12] = {0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3};
        d.coords = points;
        d.coord_count = 12;
        d.corners = faces;
        d.corner_count = 12;
        lt_fact("add_mesh", game->add_collider(lt_mod, &d, &mesh));
        const uint32_t past[3] = {0, 1, 9};
        const uint32_t line[3] = {0, 1, 1};
        LumaGameCollider none;
        d.coords = points;
        d.coord_count = 12;
        d.corners = past;
        d.corner_count = 3;
        lt_fact("mesh_index", game->add_collider(lt_mod, &d, &none));
        d.coords = points;
        d.coord_count = 12;
        d.corners = line;
        d.corner_count = 3;
        lt_fact("mesh_line", game->add_collider(lt_mod, &d, &none));
        d.coords = points;
        d.coord_count = 12;
        d.corners = faces;
        d.corner_count = 0;
        lt_fact("mesh_empty", game->add_collider(lt_mod, &d, &none));
        d.coords = points;
        d.coord_count = 12;
        d.corners = faces;
        d.corner_count = 3 * 3000;
        lt_fact("mesh_many", game->add_collider(lt_mod, &d, &none));
        d.shape = LUMA_GAME_COLLIDER_SPHERE;
        d.radius = 150;
        lt_fact("sphere_with_points", add(&d, &none));
        d.coords = 0;
        d.coord_count = 0;
        d.corners = 0;
        d.corner_count = 0;
        d.radius = 0;
        lt_fact("sphere_zero", add(&d, &none));
        d.radius = 150;
        d.position[1] = __builtin_nanf("");
        lt_fact("sphere_nan", add(&d, &none));
        d.shape = 7;
        lt_fact("bad_shape", add(&d, &none));
        lt_fact("null_desc", add(0, &none));
        lt_fact("bad_handle", game->remove_collider(lt_mod, 12345));
    }
    if (k == 2) {
        lt_fact("box_tris", near_count(0, 600));
        lt_fact("sphere_tris", near_count(2000, 600));
        lt_fact("mesh_tris", near_count(4000, 600));
        const float to[3] = {mario[0], mario[1] + 3000.0f, mario[2] + 2500.0f};
        const float turn[3] = {0, 45, 0};
        lt_fact("move", game->move_collider(lt_mod, box, to, turn));
    }
    if (k == 3) {
        lt_fact("moved_from", near_count(0, 600));
        lt_fact("remove", game->remove_collider(lt_mod, box));
        lt_fact("remove_again", game->remove_collider(lt_mod, box));
        lt_fact("remove_sphere", game->remove_collider(lt_mod, sphere));
        lt_fact("remove_mesh", game->remove_collider(lt_mod, mesh));
    }
    if (k == 4) {
        lt_fact("sphere_gone", near_count(2000, 600));
        static LumaGameCollider many[LUMA_GAME_COLLIDERS_MOST + 1];
        long long added = 0;
        int32_t status = LUMA_OK;
        LumaGameColliderDesc d = box_at(mario[0] - 9000.0f, mario[1] + 3000.0f, mario[2], 10, 10, 10);
        for (unsigned i = 0; i <= LUMA_GAME_COLLIDERS_MOST && status == LUMA_OK; i++) {
            d.position[2] = mario[2] + 40.0f * (float)i;
            status = add(&d, &many[i]);
            if (status == LUMA_OK) added++;
        }
        lt_fact("most", added);
        lt_fact("one_more", status);
        for (long long i = 0; i < added; i++) game->remove_collider(lt_mod, many[i]);
    }
    if (k == 5) {
        float at[3] = {0, 0, 0};
        find_mario(at);
        lt_fact("stand_from", (long long)at[1]);
        const LumaGameColliderDesc d = box_at(at[0], at[1] + 10.0f, at[2], 300, 20, 300);
        lt_fact("add_floor", add(&d, &floorBox));
    }
    if (k == 6) {
        float at[3] = {0, 0, 0};
        find_mario(at);
        lt_fact("stand_on", (long long)at[1]);
        lt_fact("lifted", at[1] > mario[1] + 20.0f);
        lt_fact("remove_floor", game->remove_collider(lt_mod, floorBox));
    }
    if (k == 7) {
        float at[3] = {0, 0, 0};
        find_mario(at);
        lt_fact("stand_after", (long long)at[1]);
        lt_fact("fell", at[1] < mario[1] + 10.0f);
    }
#elif CASE == 4
    if (k == 1) {
        find_mario(mario);
        lt_fact("change", game->change_object(lt_mod, LUMA_GAME_OBJECTS_PLACED, "Kuribo", "Coin"));
        LumaGameFlag flag = {.size = sizeof(LumaGameFlag)};
        game->event_flag(lt_mod, "AppearSurfingLv1Galaxy", &flag);
        flag.kind = LUMA_GAME_FLAG_STARS;
        flag.a = 3;
        flag.b = 0;
        flag.first[0] = 0;
        flag.second[0] = 0;
        lt_fact("flag_change", game->change_event_flag(lt_mod, &flag));
        LumaGameComet one = {.size = sizeof(LumaGameComet)};
        copy(one.galaxy, "EggStarGalaxy");
        lt_fact("comet_change", game->change_comet_schedule(lt_mod, 1, &one, 1));
        const LumaGameColliderDesc d = box_at(mario[0], mario[1] + 3000.0f, mario[2], 200, 50, 200);
        lt_fact("add", add(&d, &box));
    }
#elif CASE == 5
    if (k == 0) {
        find_mario(mario);
        read_rules("before");
    }
    if (k == 2) {
        /* A step after game-takeout's changes, whose hook on the same call may run after this one. */
        read_rules("changed");
        lt_fact("tris_changed", near_count(0, 600));
    }
    if (k == 3) {
        read_rules("after");
        lt_fact("tris_after", near_count(0, 600));
    }
#elif CASE == 6
    if (k == 1) {
        lt_fact("mario", find_mario(mario));
        const LumaGameColliderDesc d = box_at(mario[0], mario[1] + 3000.0f, mario[2], 200, 50, 200);
        lt_fact("add", add(&d, &box));
    }
    if (k == 2) {
        lt_fact("tris_before", near_count(0, 600));
        lt_fact("warp", game->warp(lt_mod, "EggStarGalaxy", 1, 0));
        lt_fact("warp_twice", game->warp(lt_mod, "EggStarGalaxy", 1, 0));
    }
    if (k == 3) {
        lt_fact("mario_after", find_mario(mario));
        lt_fact("tris_after", near_count(0, 600));
        lt_fact("old_handle", game->remove_collider(lt_mod, box));
        const LumaGameColliderDesc d = box_at(mario[0], mario[1] + 3000.0f, mario[2], 200, 50, 200);
        lt_fact("add_again", add(&d, &box));
    }
    if (k == 4) {
        lt_fact("tris_again", near_count(0, 600));
    }
#elif CASE == 7
    /* 7225: a randomizer's run. Seeded at frame 60; at frame 3000 the random numbers' state and where everything in the
       stage is, which a second run with the same inputs must give again. */
    static LumaInspectActor all[4096];
    if (k == 1) {
        lt_fact("seed", game->seed_random(lt_mod, 20261227u));
    }
    if (k == 2) {
        uint32_t state = 0;
        lt_fact("state", game->random_state(lt_mod, &state));
        lt_fact("state_at_3000", state);
        uint32_t count = 0;
        for (unsigned i = 0; i < 4096; i++) all[i].size = sizeof(LumaInspectActor);
        lt_fact("actors", inspect->scene_actors(lt_mod, all, 4096, &count));
        uint64_t hash = 14695981039346656037ull;
        for (uint32_t i = 0; i < count && i < 4096; i++) {
            const unsigned char* bytes = (const unsigned char*)all[i].pos;
            for (unsigned b = 0; b < sizeof(all[i].pos); b++) hash = (hash ^ bytes[b]) * 1099511628211ull;
        }
        lt_fact("actor_count", count);
        lt_fact("positions_hash", (long long)(hash >> 1));
        float at[3] = {0, 0, 0};
        find_mario(at);
        lt_fact("mario_x", (long long)(at[0] * 1000.0f));
        lt_fact("mario_y", (long long)(at[1] * 1000.0f));
        lt_fact("mario_z", (long long)(at[2] * 1000.0f));
    }
#endif
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(game, LUMA_GAME_NAME, "1.2"),
#if CASE >= 3
    LUMA_SERVICE(inspect, LUMA_INSPECT_NAME, "1.0"),
#endif
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
static void stop(void) {}

LUMA_MOD(imports, start, stop);
