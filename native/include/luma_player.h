/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's player service: extra players in the running scene, each a MarioActor of the
   game's own (the same brother as the game's player: the scene loaded only that one's files), driven by the second
   controller or by nothing. The game's own player stays the scene's: its camera, its HUD, its lives, the level's end.
   What of a player is drawn (1.1, set_drawn): a first-person camera's body.
   1.2: up to 15 extra players; a mod drives one that no controller drives (set_input), says where it comes back
   (set_respawn), changes how a player moves (set_tuning) and lets players touch each other (set_pvp).
   Import: LUMA_SERVICE(slot, "player", "1.2"). */
#ifndef LUMA_PLAYER_H
#define LUMA_PLAYER_H

#include <stdint.h>

#include "luma_content.h"
#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_PLAYER_NAME "player"
#define LUMA_PLAYER_MAJOR 1u
#define LUMA_PLAYER_MINOR 2u

/* Extra players standing at once, across mods (the game's own player not counted). */
#define LUMA_PLAYER_MOST_EXTRA 15u
/* 1.2. Numbers of the player's table set_tuning takes at once. */
#define LUMA_PLAYER_TUNING_MOST 256u

/* 1.1. What of a player set_drawn draws (bits). */
enum {
    LUMA_PLAYER_DRAWN_BODY = 1u << 0,   /* his model in every form, his hands, the Bee's fur and wings, the Rainbow's glow,
                                           what he carries, his silhouette behind walls, his blur */
    LUMA_PLAYER_DRAWN_SHADOW = 1u << 1, /* his shadow on the ground */
    LUMA_PLAYER_DRAWN_ALL = (1u << 2) - 1u
};

/* What drives an extra player (LumaPlayerInit.input). */
typedef enum LumaPlayerInput {
    LUMA_PLAYER_INPUT_PAD = 0, /* the controller `pad`: its stick, buttons and shakes drive it as player 1's drive player 1 */
    LUMA_PLAYER_INPUT_NONE = 1 /* none: it stands, falls and is pushed as the game moves it; a mod moves it by the
                                  game's calls on it */
} LumaPlayerInput;

/* An extra player as make makes it. */
typedef struct LumaPlayerInit {
    uint32_t size;         /* sizeof(LumaPlayerInit) as the mod was built */
    LumaPlayerInput input; /* 4 bytes, a C enum */
    uint32_t pad;          /* LUMA_PLAYER_INPUT_PAD: 1, the game's second controller (input's LUMA_INPUT_PAD_CO_STAR); NONE: 0 */
    float pos[3];          /* where it stands, in the main stage's space; also where it comes back after a fall or a
                              death */
    float rot[3];          /* its turn in degrees, as a placement's */
} LumaPlayerInit; /* 1.0: 36 bytes */

/* 1.2. The buttons of set_input's state (bits). */
enum {
    LUMA_PLAYER_BUTTON_JUMP = 1u << 0,   /* A */
    LUMA_PLAYER_BUTTON_CROUCH = 1u << 1, /* Z: crouch, long jump, ground pound */
    LUMA_PLAYER_BUTTON_FIRE = 1u << 2,   /* B */
    LUMA_PLAYER_BUTTON_CAMERA = 1u << 3, /* C */
    LUMA_PLAYER_BUTTON_SPIN = 1u << 4,   /* a shake: one spin each time it goes from up to down */
    LUMA_PLAYER_BUTTON_ALL = (1u << 5) - 1u
};

/* 1.2. LumaPlayerInputState.flags. */
#define LUMA_PLAYER_STICK_WORLD 1u /* `direction` is read, a direction in the world, instead of `stick` */

/* 1.2. What an extra player's controller holds, until the next set_input. */
typedef struct LumaPlayerInputState {
    uint32_t size;      /* sizeof(LumaPlayerInputState) as the mod was built */
    uint32_t buttons;   /* LUMA_PLAYER_BUTTON_* held */
    float stick[2];     /* the move stick, -1 to 1: right, forward, as seen by the game's camera */
    uint32_t flags;     /* LUMA_PLAYER_STICK_WORLD */
    float direction[3]; /* with LUMA_PLAYER_STICK_WORLD: where to go, in the world; its length (at most 1) is how far the
                           stick leans */
} LumaPlayerInputState; /* 1.2: 32 bytes */

/* 1.2. Where an extra player comes back. */
typedef struct LumaPlayerRespawn {
    uint32_t size; /* sizeof(LumaPlayerRespawn) */
    float pos[3];  /* in the main stage's space */
    float rot[3];  /* degrees, as a placement's */
} LumaPlayerRespawn; /* 1.2: 28 bytes */

/* 1.2. One number of the player's table, by the name the game gives it (mJumpHeight, mGravityAirWalk, ...;
   docs/modding/reference/player-constants.md lists them). */
typedef struct LumaPlayerConstant {
    const char* name;
    uint32_t index; /* 0 for a number that is one */
    float value;
} LumaPlayerConstant;

/* 1.2. A player's own movement numbers. */
typedef struct LumaPlayerTuning {
    uint32_t size;                       /* sizeof(LumaPlayerTuning) */
    uint32_t count;                      /* 0 to LUMA_PLAYER_TUNING_MOST */
    const LumaPlayerConstant* constants; /* count of them (null with 0) */
} LumaPlayerTuning;

/* 1.2. How players touch each other (bits of set_pvp). */
enum {
    LUMA_PLAYER_PVP_PUSH = 1u << 0,          /* players keep a body's width (120 units) apart */
    LUMA_PLAYER_PVP_BOUNCE = 1u << 1,        /* one that falls on another bounces off its head */
    LUMA_PLAYER_PVP_FRIENDLY_FIRE = 1u << 2, /* a spin hits the others it touches, as an enemy's hit does */
    LUMA_PLAYER_PVP_ALL = (1u << 3) - 1u
};

typedef struct LumaPlayerService {
    LumaServiceTable base;
    /* 1.0. Game thread, while a scene with a player runs. An extra player standing at `init`'s place: LUMA_OK and *out,
       the MarioActor (LumaCore's class_of and is_a, the game's calls and hooks take it; a hook on MarioActor's code
       runs for it too: `this` tells them apart). Its own reads of the controller take init's (none: nothing pressed).
       It is hurt, falls and dies as the game's player does, but its death ends nothing: it comes back at init's place
       with its life full. While it rides, hangs on or is held by one of the game's objects, that object runs for it: what
       the object asks of the player, and what it reads of controller 1, is this player's. No camera of the object's
       starts for it, and the restart place and the music stay the game's player's. It goes when the mod removes it, when the mod goes, or with its scene. A null init or out:
       LUMA_E_ARGUMENT, reported; an init smaller than 1.0's: LUMA_E_ARGUMENT, reported (Service.StructSize); an input
       outside the enum, a pad other than 1 for PAD or other than 0 for NONE, a place or turn that is not finite:
       LUMA_E_ARGUMENT, reported; LUMA_PLAYER_MOST_EXTRA standing: LUMA_E_LIMIT, reported; no scene with a player
       running: LUMA_E_STATE. Off the game thread: LUMA_E_THREAD, reported; while the game takes the mod out:
       LUMA_E_CANCELLED. */
    int32_t (*make)(const LumaMod* mod, const LumaPlayerInit* init, LumaActor* out);
    /* 1.0. Game thread. The mod's extra player goes: it is no longer moved, drawn or touched (MR::isDead on it is
       true). LUMA_OK; not one of the mod's standing extra players: LUMA_E_HANDLE, reported. Off the game thread:
       LUMA_E_THREAD, reported; while the game takes the mod out: LUMA_E_CANCELLED. */
    int32_t (*remove)(const LumaMod* mod, LumaActor player);
    /* 1.1. Game thread. Of `player` (the game's own player, or any standing extra player) only `parts`
       (LUMA_PLAYER_DRAWN_*) drawn from the next frame; the rest is not drawn while everything else of him goes on: his
       animation and joints (a camera on his eye), sounds, effects, collision, his reflection in mirrors and water. A
       first-person camera's body: LUMA_PLAYER_DRAWN_SHADOW. The newest mod's call holds; LUMA_PLAYER_DRAWN_ALL gives
       him back whole. Until then, the mod's end, or his scene's end. LUMA_OK. A null `player` or one that is not a
       player standing in the scene, parts outside ALL: LUMA_E_ARGUMENT, reported. Off the game thread: LUMA_E_THREAD,
       reported; while the game takes the mod out: LUMA_E_CANCELLED. */
    int32_t (*set_drawn)(const LumaMod* mod, LumaActor player, uint32_t parts);
    /* 1.2. Game thread. What drives `player`, one of the mod's extra players made with LUMA_PLAYER_INPUT_NONE, from the
       next game frame until the next call: the game moves it as it moves a player with a controller (jumps, wall
       jumps, rides, spins). `state` null: nothing held. A press is a button up in the frame before and down in this
       one. LUMA_OK. Not one of the mod's standing extra players: LUMA_E_HANDLE, reported; one a controller drives, a
       state smaller than 1.2's, buttons or flags outside those above, a stick or direction that is not finite:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*set_input)(const LumaMod* mod, LumaActor player, const LumaPlayerInputState* state);
    /* 1.2. Game thread. Where the mod's extra player comes back after a fall or a death, from now on. LUMA_OK. Not one
       of the mod's standing extra players: LUMA_E_HANDLE, reported; a null or short `at` or a number that is not
       finite: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_respawn)(const LumaMod* mod, LumaActor player, const LumaPlayerRespawn* at);
    /* 1.2. Game thread. `player` (the game's own or a standing extra one) moves by its own copy of the game's player
       table with these numbers in it; every number not named is the game's. Each call takes the place of the one
       before; `tuning` null or of count 0 gives the game's numbers back, as the mod's end does. LUMA_OK. A name or index
       the table has not: LUMA_E_NOT_FOUND, reported, and nothing changes; a null or dead player, a value that is not
       finite, a short struct: LUMA_E_ARGUMENT, reported; another mod has tuned this player: LUMA_E_BUSY; count past
       LUMA_PLAYER_TUNING_MOST: LUMA_E_LIMIT, reported. */
    int32_t (*set_tuning)(const LumaMod* mod, LumaActor player, const LumaPlayerTuning* tuning);
    /* 1.2. Game thread. How the players of the scene touch each other (LUMA_PLAYER_PVP_*; 0 adds nothing: only the
       game's own body contact, which lets two stand closer and never hurts or bounces). What any mod asks holds; a mod's asking ends with it. LUMA_OK; bits outside ALL: LUMA_E_ARGUMENT,
       reported. */
    int32_t (*set_pvp)(const LumaMod* mod, uint32_t flags);
} LumaPlayerService;

#ifdef __cplusplus
}
#endif

#endif
