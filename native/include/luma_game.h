/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's game service: rules of the game a mod sets by name for the session: a comet dome's schedule, a comet
   mission's time limit and the player's constants. These are what a converted mod's pre_standard comet_schedule,
   comet_time_limits and player_constants rows set. No permission. Import: LUMA_SERVICE(slot, "game", "1.0"). Every
   call is the game thread's; strings are UTF-8 with a NUL. */
#ifndef LUMA_GAME_H
#define LUMA_GAME_H

#include <stdint.h>

#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_GAME_NAME "game"
#define LUMA_GAME_MAJOR 1u
#define LUMA_GAME_MINOR 0u

/* The most comets one dome's schedule lists. */
#define LUMA_GAME_COMETS_MOST 64u
/* The game's own comet domes are 1 to 6; a mod's own follow from 7. */
#define LUMA_GAME_DOMES_MOST 64u

/* One comet of a dome's schedule. */
typedef struct LumaGameComet {
    uint32_t size;        /* sizeof(LumaGameComet) as the mod was built */
    char galaxy[64];      /* the galaxy it lands on: its stage name, the game's or a mod's ("EggStarGalaxy") */
    uint32_t purple_coins; /* 1: the purple coin comet; 0: the dome's next comet of the other kinds */
} LumaGameComet;          /* 1.0: 72 bytes */

typedef struct LumaGameService {
    LumaServiceTable base;
    /* 1.0. Dome `dome`'s comets, in the order they come, for the session: domes 1 to 6 are the game's (their own
       schedule is replaced), and a mod adds dome 7 and up, each after the one before it. The game reads the
       schedules once, as it starts; set them in the mod's start. The last mod to set a dome wins.
       LUMA_OK; after the game read them: LUMA_E_STATE, reported (Game.TooLate); a galaxy the game and its mods do
       not have: LUMA_E_NOT_FOUND, reported (Game.NoGalaxy); a dome past 7 whose dome before it has no schedule:
       LUMA_E_ARGUMENT, reported (Game.DomeGap); dome 0 or past LUMA_GAME_DOMES_MOST, count 0 or past
       LUMA_GAME_COMETS_MOST, a null comets, a size below 1.0's, a galaxy "": LUMA_E_ARGUMENT, reported. */
    int32_t (*set_comet_schedule)(const LumaMod* mod, uint32_t dome, const LumaGameComet* comets, uint32_t count);
    /* 1.0. The time limit of mission `mission` (1 to 8) of `galaxy`, in seconds (1 to 3600), from the next time that
       comet mission starts. The last set for a galaxy and mission wins. LUMA_OK; a null or "" galaxy, a mission or a
       time out of range: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_comet_time_limit)(const LumaMod* mod, const char* galaxy, uint32_t mission, uint32_t seconds);
    /* 1.0. The player's constant `name` as the game's constants table names it ("mJumpHeight"), entry `index` of it
       (0 for one that is a single number), for `character` (0 Mario, 1 Luigi), set to `value` at once, for the
       session. A whole-number constant takes the value rounded toward 0 and held to its type's range. LUMA_OK; no
       such constant or entry: LUMA_E_NOT_FOUND (an answer, not reported); a null name, a character past 1, a value
       not finite: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_player_constant)(const LumaMod* mod, uint32_t character, const char* name, uint32_t index, float value);
    /* 1.0. The value the player's constant has now into *out, as set_player_constant names it. LUMA_OK; no such
       constant or entry: LUMA_E_NOT_FOUND (an answer, not reported); a null name or out, a character past 1:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*player_constant)(const LumaMod* mod, uint32_t character, const char* name, uint32_t index, float* out);
} LumaGameService;

#ifdef __cplusplus
}
#endif

#endif /* LUMA_GAME_H */
