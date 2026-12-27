/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's achievements service (docs/modding/reference/services/achievements.md): a mod's own achievements, the
   game's, and holding the game's back while a mod's way of playing is on. */
#ifndef LUMA_ACHIEVEMENTS_H
#define LUMA_ACHIEVEMENTS_H

#include <luma_services.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_ACHIEVEMENTS_NAME "achievements"
#define LUMA_ACHIEVEMENTS_MAJOR 1u
#define LUMA_ACHIEVEMENTS_MINOR 0u

#define LUMA_ACHIEVEMENT_ID_MOST 64u           /* bytes of a mod's achievement id: a-z, 0-9 and - */
#define LUMA_ACHIEVEMENT_NAME_MOST 96u         /* bytes of its name */
#define LUMA_ACHIEVEMENT_DESCRIPTION_MOST 200u /* bytes of its description */
#define LUMA_ACHIEVEMENT_BY_MOST 64u           /* bytes of unlock's "by" */

typedef struct LumaAchievement {
    uint32_t size;          /* the mod sets sizeof(LumaAchievement) */
    char id[144];           /* the game's ("first_star"), the mod's own ("gold-run"), another mod's "mod:<mod>/<id>" */
    char name[128];         /* in the played language for the game's */
    char description[256];  /* what it is for; empty when it has none */
    int32_t date;           /* 0 locked; year * 10000 + month * 100 + day unlocked; 1 unlocked on an unreadable day */
    uint32_t vanilla;       /* 1: the game's */
    uint32_t hidden;        /* 1: not listed on the board while locked */
} LumaAchievement;

typedef struct LumaAchievementsService {
    LumaServiceTable base;
    /* 1.0. Game thread. Lists an achievement of this mod's on the achievement board, from now to the game's end; the
       same id again takes the new words. Its unlock is kept with the player's, as one from luma.json is (the same id
       is the same achievement). name: 1 to 96 bytes; description: up to 200, or null; hidden: 1 lists it only once
       unlocked. LUMA_OK; a wrong id or text: LUMA_E_ARGUMENT, reported; past 256 of this mod's: LUMA_E_LIMIT,
       reported; LUMA_E_ABSENT: a host that keeps none. */
    int32_t (*add)(const LumaMod* mod, const char* id, const char* name, const char* description, uint32_t hidden);
    /* 1.0. Game thread. Unlocks an achievement: this mod's own by its id, else the game's by its id. by: null, or who
       or what gave it (a room, a match), kept with the unlock after the mod's id. LUMA_OK, newly or already;
       LUMA_E_NOT_FOUND: no such achievement, not reported; LUMA_E_DENIED: one of the game's while they are held (by
       any mod) or a session save is on, not reported; a wrong id or by: LUMA_E_ARGUMENT, reported; LUMA_E_BUSY: a
       benchmark runs. */
    int32_t (*unlock)(const LumaMod* mod, const char* id, const char* by);
    /* 1.0. Game thread. 1 unlocked, 0 locked, LUMA_E_NOT_FOUND no such achievement. id: as unlock's, or another mod's
       "mod:<mod>/<id>" (locked and never unlocked read the same: 0). */
    int64_t (*unlocked)(const LumaMod* mod, const char* id);
    /* 1.0. Game thread. The day it was unlocked, as LumaAchievement.date; LUMA_E_NOT_FOUND as unlocked. */
    int64_t (*unlocked_date)(const LumaMod* mod, const char* id);
    /* 1.0. Game thread. How many achievements there are: the game's, then every mod's. A call off the game's
       thread: LUMA_E_THREAD. */
    int64_t (*count)(const LumaMod* mod);
    /* 1.0. Game thread. The one at `index`, 0 to count - 1. LUMA_OK; LUMA_E_NOT_FOUND past the end; an unwritable out
       or a wrong out->size: LUMA_E_ARGUMENT, reported. */
    int32_t (*at)(const LumaMod* mod, uint32_t index, LumaAchievement* out);
    /* 1.0. Game thread. on 1: no achievement of the game's unlocks, and nothing is counted toward one, until this mod
       calls with 0 or stops (held while any mod holds). What the save meets then unlocks at the next check; a goal met
       only at one moment (beating a boss a certain way) is not given later. Mods' own achievements still unlock. LUMA_OK. */
    int32_t (*hold_vanilla)(const LumaMod* mod, uint32_t on);
} LumaAchievementsService;

#ifdef __cplusplus
}
#endif

#endif /* LUMA_ACHIEVEMENTS_H */
