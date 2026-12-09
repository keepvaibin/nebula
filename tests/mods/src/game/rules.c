/* 7201-game-rules. game-rules: in its start, a progression row, an object swap, dome 1's comets and a comet
   mission's time limit set, and each planted mistake refused (a galaxy with no scenario file, a galaxy name the game
   has, a galaxy struct of an old size, a flag kind 0, a swap's where out of range, a dome after a gap, a galaxy no one
   has, dome 0, no comets, an old struct size, a mission 0, a time too long, an empty galaxy); then at run step
   MR::getRandom(0, 7201) on EggStarGalaxy 1 each start-only call refused as too late, and a player constant read,
   set, read again and set back, with its planted mistakes. */
#include "../loader/lt.h"
#include <luma_game.h>

static const LumaGameService* game;

static LumaGameComet comets[2];
static LumaGameGalaxy galaxy;
static LumaGameFlag flag;

static void copy(char* to, const char* from, int room) {
    int n = 0;
    while (from[n] != 0 && n < room - 1) {
        to[n] = from[n];
        n++;
    }
    to[n] = 0;
}

static void tables(void) {
    galaxy.size = (uint32_t)sizeof(LumaGameGalaxy);
    copy(galaxy.name, "GameRulesNoFilesGalaxy", 64);
    galaxy.dome = 1;
    galaxy.hungry_slot = -1;
    lt_fact("galaxy_no_scenario", game->add_galaxy(lt_mod, &galaxy));
    copy(galaxy.name, "EggStarGalaxy", 64);
    lt_fact("galaxy_taken", game->add_galaxy(lt_mod, &galaxy));
    galaxy.size = 12;
    lt_fact("galaxy_small", game->add_galaxy(lt_mod, &galaxy));
    galaxy.size = (uint32_t)sizeof(LumaGameGalaxy);
    galaxy.hungry_slot = 300;
    lt_fact("galaxy_slot", game->add_galaxy(lt_mod, &galaxy));
    lt_fact("galaxy_null", game->add_galaxy(lt_mod, 0));

    flag.size = (uint32_t)sizeof(LumaGameFlag);
    copy(flag.name, "GameRulesFlag", 64);
    flag.kind = LUMA_GAME_FLAG_STARS;
    flag.a = 1;
    lt_fact("flag", game->set_event_flag(lt_mod, &flag));
    flag.kind = 0;
    lt_fact("flag_kind", game->set_event_flag(lt_mod, &flag));
    flag.kind = LUMA_GAME_FLAG_STARS;
    flag.b = 70000;
    lt_fact("flag_b", game->set_event_flag(lt_mod, &flag));
    flag.b = 0;

    lt_fact("swap", game->set_object_change(lt_mod, LUMA_GAME_OBJECTS_PLACED, "GameRulesNoSuchObject", "Kuribo"));
    lt_fact("swap_where", game->set_object_change(lt_mod, 3, "Kuribo", 0));
    lt_fact("swap_empty", game->set_object_change(lt_mod, LUMA_GAME_OBJECTS_PLACED, "", 0));
}

static void fill(void) {
    const char* names[2] = {"EggStarGalaxy", "HoneyBeeKingdomGalaxy"};
    for (int i = 0; i < 2; i++) {
        comets[i].size = (uint32_t)sizeof(LumaGameComet);
        const char* from = names[i];
        int n = 0;
        while (from[n] != 0 && n < 63) {
            comets[i].galaxy[n] = from[n];
            n++;
        }
        comets[i].galaxy[n] = 0;
        comets[i].purple_coins = (uint32_t)i;
    }
}

static void in_start(void) {
    tables();
    fill();
    lt_fact("sched", game->set_comet_schedule(lt_mod, 1, comets, 2));
    lt_fact("sched_gap", game->set_comet_schedule(lt_mod, 9, comets, 2));
    LumaGameComet nowhere = comets[0];
    const char* name = "NoSuchGalaxy";
    for (int n = 0; n < 13; n++) nowhere.galaxy[n] = name[n];
    lt_fact("sched_no_galaxy", game->set_comet_schedule(lt_mod, 2, &nowhere, 1));
    lt_fact("sched_dome_zero", game->set_comet_schedule(lt_mod, 0, comets, 2));
    lt_fact("sched_count_zero", game->set_comet_schedule(lt_mod, 2, comets, 0));
    LumaGameComet small = comets[0];
    small.size = 8;
    lt_fact("sched_small", game->set_comet_schedule(lt_mod, 2, &small, 1));
    lt_fact("limit", game->set_comet_time_limit(lt_mod, "EggStarGalaxy", 2, 120));
    lt_fact("limit_mission_zero", game->set_comet_time_limit(lt_mod, "EggStarGalaxy", 0, 120));
    lt_fact("limit_too_long", game->set_comet_time_limit(lt_mod, "EggStarGalaxy", 2, 3601));
    lt_fact("limit_empty", game->set_comet_time_limit(lt_mod, "", 2, 120));
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 7201) return 0;
    lt_fact("late", game->set_comet_schedule(lt_mod, 1, comets, 2));
    copy(galaxy.name, "GameRulesNoFilesGalaxy", 64);
    galaxy.hungry_slot = -1;
    lt_fact("late_galaxy", game->add_galaxy(lt_mod, &galaxy));
    lt_fact("late_flag", game->set_event_flag(lt_mod, &flag));
    lt_fact("late_swap", game->set_object_change(lt_mod, LUMA_GAME_OBJECTS_PLACED, "GameRulesNoSuchObject", 0));
    float before = 0.0f;
    lt_fact("const_read", game->player_constant(lt_mod, 0, "mJumpHeight", 0, &before));
    lt_fact("const_set", game->set_player_constant(lt_mod, 0, "mJumpHeight", 0, before + 1.0f));
    float after = 0.0f;
    (void)game->player_constant(lt_mod, 0, "mJumpHeight", 0, &after);
    lt_fact("const_after", after == before + 1.0f);
    lt_fact("const_restored", game->set_player_constant(lt_mod, 0, "mJumpHeight", 0, before));
    float unused = 0.0f;
    lt_fact("const_none", game->player_constant(lt_mod, 0, "mNoSuchConstant", 0, &unused));
    lt_fact("const_index", game->player_constant(lt_mod, 0, "mJumpHeight", 99, &unused));
    lt_fact("const_character", game->set_player_constant(lt_mod, 2, "mJumpHeight", 0, before));
    const float zero = 0.0f;
    lt_fact("const_nan", game->set_player_constant(lt_mod, 0, "mJumpHeight", 0, zero / zero));
    lt_fact("const_null_out", game->player_constant(lt_mod, 0, "mJumpHeight", 0, 0));
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(game, LUMA_GAME_NAME, "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({ in_start(); })
LUMA_MOD(imports, start, 0);
