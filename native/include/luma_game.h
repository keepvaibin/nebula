/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's game service: rules of the game a mod sets by name for the session: new galaxies, progression rows,
   object swaps, a comet dome's schedule, a comet mission's time limit and the player's constants. These are what a
   converted mod's pre_standard galaxies, event_flags, layers' object_changes, comet_schedule, comet_time_limits and
   player_constants rows set. From 1.1, words of the game's messages shown as a mod's words, the player's name among
   them. No permission. Import: LUMA_SERVICE(slot, "game", "1.0"), or "1.1" for the text replacements. Every call is
   the game thread's; strings are UTF-8 with a NUL.

   "In the mod's start": add_galaxy, set_event_flag, set_object_change and set_comet_schedule shape the game's tables,
   which the game builds once, after every mod's start. A call after that is LUMA_E_STATE, reported (Game.TooLate). */
#ifndef LUMA_GAME_H
#define LUMA_GAME_H

#include <stdint.h>

#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_GAME_NAME "game"
#define LUMA_GAME_MAJOR 1u
#define LUMA_GAME_MINOR 1u

/* The most comets one dome's schedule lists. */
#define LUMA_GAME_COMETS_MOST 64u
/* The game's own domes are 1 to 6; a mod's own follow from 7. */
#define LUMA_GAME_DOMES_MOST 64u
/* 1.1. The most bytes of a text replacement's target or replacement, its NUL not counted. */
#define LUMA_GAME_TEXT_BYTES_MOST 95u
/* 1.1. The most text replacements one mod has at once, its player name's among them. All mods together have at most 256. */
#define LUMA_GAME_TEXT_REPLACEMENTS_MOST 64u

/* 1.1. A text replacement (add_text_replacement). */
typedef LumaHandle LumaGameTextReplacement;

/* 1.1. How a text replacement matches (LumaGameTextOptions.flags). */
enum {
    LUMA_GAME_TEXT_MATCH_CASE = 1, /* the target's own capitals only, and the replacement as written */
    LUMA_GAME_TEXT_ANY_PART = 2    /* also inside a longer word */
};

/* 1.1. */
typedef struct LumaGameTextOptions {
    uint32_t size;  /* sizeof(LumaGameTextOptions) as the mod was built */
    uint32_t flags; /* LUMA_GAME_TEXT_MATCH_CASE, LUMA_GAME_TEXT_ANY_PART or both; 0: neither */
} LumaGameTextOptions; /* 1.1: 8 bytes */

/* A new galaxy. Its files go in the mod's StageData/<name>/ like any galaxy's. */
typedef struct LumaGameGalaxy {
    uint32_t size;               /* sizeof(LumaGameGalaxy) as the mod was built */
    char name[64];               /* its stage name; not one the game or a mod has */
    char map_pane[64];           /* its icon's pane in the map layout; "": from map_position, or not on the map */
    char open_conditions[3][64]; /* progression rows (set_event_flag's names) that open it; "" for none */
    uint32_t stars_to_open;      /* the Power Stars it needs, 0 to 255 */
    uint32_t dome;               /* its dome, 1 to LUMA_GAME_DOMES_MOST; 0 for none */
    uint32_t has_map_position;   /* 1: the game makes its icon's pane at map_position */
    float map_position[2];       /* right and up from the middle of the dome's page (the grand map with no dome), on a
                                    608 x 456 page */
    int32_t hungry_slot;         /* -1: none; 0 to 200: a hungry Luma placed as TicoGalaxy with Arg7 = slot opens it
                                    (0 to 6 are the game's: using one replaces the game's Luma) */
    uint32_t hungry_star_bits;   /* what that Luma is fed, 1 to 32767 */
} LumaGameGalaxy;                /* 1.0: 352 bytes */

/* The kinds of a progression row (set_event_flag), as the game's table has them. a, b, first and second mean what
   that table's rows of the kind mean: a star number or count, or a hungry Luma's slot and price; a galaxy's or another
   row's name. */
typedef enum LumaGameFlagKind {
    LUMA_GAME_FLAG_STARS = 1,
    LUMA_GAME_FLAG_GALAXY_STARS = 2,
    LUMA_GAME_FLAG_SPECIAL_STAR = 3,
    LUMA_GAME_FLAG_TWO_FLAGS = 4,
    LUMA_GAME_FLAG_STORY = 5,
    LUMA_GAME_FLAG_GALAXY = 6,
    LUMA_GAME_FLAG_COMET = 7,
    LUMA_GAME_FLAG_HUNGRY_LUMA = 8,
    LUMA_GAME_FLAG_VALUE_ZERO = 9,
    LUMA_GAME_FLAG_BOTH_PLAYERS = 10,
    LUMA_GAME_FLAG_STORY_SYNC = 11
} LumaGameFlagKind;

/* One progression row: what unlocks what. A name the game has changes its row; a new name adds one. */
typedef struct LumaGameFlag {
    uint32_t size;  /* sizeof(LumaGameFlag) as the mod was built */
    char name[64];
    uint32_t kind;  /* a LumaGameFlagKind */
    uint32_t a;     /* 0 to 65535, by kind */
    uint32_t b;     /* 0 to 65535, by kind */
    char first[64]; /* by kind; "" for none */
    char second[64];
} LumaGameFlag;     /* 1.0: 208 bytes */

/* Where an object swap applies (set_object_change). */
typedef enum LumaGameObjectsIn {
    LUMA_GAME_OBJECTS_PLACED = 0,        /* anything the game makes by name: a level's objects, its areas */
    LUMA_GAME_OBJECTS_DISPLAY_MODEL = 1, /* the still models shown before an item is collected */
    LUMA_GAME_OBJECTS_TREASURE_BOX = 2   /* what a treasure box holds */
} LumaGameObjectsIn;

/* One comet of a dome's schedule. */
typedef struct LumaGameComet {
    uint32_t size;         /* sizeof(LumaGameComet) as the mod was built */
    char galaxy[64];       /* the galaxy it lands on: its stage name, the game's or a mod's ("EggStarGalaxy") */
    uint32_t purple_coins; /* 1: the purple coin comet; 0: the dome's next comet of the other kinds */
} LumaGameComet;           /* 1.0: 72 bytes */

typedef struct LumaGameService {
    LumaServiceTable base;
    /* 1.0. In the mod's start. Adds a galaxy, and its hungry Luma when hungry_slot is not -1. LUMA_OK; after the
       mod's start: LUMA_E_STATE, reported (Game.TooLate); no StageData/<name>/<name>Scenario.arc in a mod:
       LUMA_E_NOT_FOUND, reported (Game.NoScenario); a name (or its hungry Luma's row) the game or a mod has already:
       LUMA_E_EXISTS, reported (Game.NameTaken); a null galaxy, a size below 1.0's, a name "", a number out of its
       range: LUMA_E_ARGUMENT, reported. Nothing is added unless all of it is. */
    int32_t (*add_galaxy)(const LumaMod* mod, const LumaGameGalaxy* galaxy);
    /* 1.0. In the mod's start. Changes or adds a progression row. The last set for a name wins. LUMA_OK; after the
       mod's start: LUMA_E_STATE, reported; a null flag, a size below 1.0's, a name "", a kind or number out of range:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*set_event_flag)(const LumaMod* mod, const LumaGameFlag* flag);
    /* 1.0. In the mod's start. Where `where` (a LumaGameObjectsIn) names `object`, the game makes `becomes` instead,
       or nothing for a null or "" becomes. The mod highest on the list wins. LUMA_OK; after the mod's start:
       LUMA_E_STATE, reported; a where out of range, a null or "" object: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_object_change)(const LumaMod* mod, uint32_t where, const char* object, const char* becomes);
    /* 1.0. In the mod's start. Dome `dome`'s comets, in the order they come, for the session: domes 1 to 6 are the
       game's (their own schedule is replaced), and a mod adds dome 7 and up, each after the one before it. The last
       mod to set a dome wins.
       LUMA_OK; after the mod's start: LUMA_E_STATE, reported (Game.TooLate); a galaxy the game and its mods do not
       have: LUMA_E_NOT_FOUND, reported (Game.NoGalaxy); a dome past 7 whose dome before it has no schedule:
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
    /* 1.1. Shows `target`, wherever a message of the game or of a mod says it, as `replacement`, from the next time a
       text is drawn or opened; only shown words change. `options` (null: whole words in any capitals). LUMA_OK and the
       handle into *out; a null or "" target or replacement, one of more than LUMA_GAME_TEXT_BYTES_MOST bytes or with a
       control character, a flag that is none, a size below 1.1's, a null out: LUMA_E_ARGUMENT, reported; past
       LUMA_GAME_TEXT_REPLACEMENTS_MOST for the mod, or 256 for all mods: LUMA_E_LIMIT, reported. *out is 0 unless
       LUMA_OK. */
    int32_t (*add_text_replacement)(const LumaMod* mod, const char* target, const char* replacement,
                                    const LumaGameTextOptions* options, LumaGameTextReplacement* out);
    /* 1.1. Takes a replacement of this mod away; texts show the game's words again from the next time they are drawn or
       opened. LUMA_OK; a handle that is not one of the mod's standing replacements: LUMA_E_HANDLE, reported. */
    int32_t (*remove_text_replacement)(const LumaMod* mod, LumaGameTextReplacement replacement);
    /* 1.1. Shows the player's names, Mario and Luigi in all their forms in the game's languages, as `replacement`
       (null: the game's names again, as ""). A second call changes it. LUMA_OK; more than LUMA_GAME_TEXT_BYTES_MOST
       bytes or a control character: LUMA_E_ARGUMENT, reported; past the limits of add_text_replacement: LUMA_E_LIMIT,
       reported. */
    int32_t (*set_player_name_replacement)(const LumaMod* mod, const char* replacement);
} LumaGameService;

#ifdef __cplusplus
}
#endif

#endif /* LUMA_GAME_H */
