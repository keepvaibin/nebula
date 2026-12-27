/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's state service (docs/modding/reference/services/state.md): save states of the running stage, held in memory,
   for practice, challenge and rollback mods. A state is the game's own memory between two frames. It lasts as long as the
   stage's scene: leaving the stage, or loading it again after a miss, ends what it can do.
   Import: LUMA_SERVICE(slot, "state", "1.0"). */
#ifndef LUMA_STATE_H
#define LUMA_STATE_H
#include <stdbool.h>
#include <stdint.h>
#include "luma_services.h"
#ifdef __cplusplus
extern "C" {
#endif
#define LUMA_STATE_NAME "state"
#define LUMA_STATE_MAJOR 1u
#define LUMA_STATE_MINOR 0u

/* The state in one of the mod's slots: made by capture or import_bytes, ended by release or the mod's end. */
typedef LumaHandle LumaState;

/* A mod's slots are 0 to LUMA_STATE_SLOTS - 1; the game holds 16 states over all mods. */
#define LUMA_STATE_SLOTS 8u
/* The size of the bytes export_bytes writes. */
#define LUMA_STATE_EXPORT_BYTES 160u

/* Why a capture or a restore is not done. */
typedef enum LumaStateWhy {
    LUMA_STATE_WHY_NONE = 0,        /* it is done */
    LUMA_STATE_WHY_UNSUPPORTED = 1, /* this build of the game cannot */
    LUMA_STATE_WHY_LOADING = 2,     /* no stage runs: boot, title, file select, a scene loading or asked for */
    LUMA_STATE_WHY_MENU = 3,        /* a pause menu, the galaxy map, the HOME Menu or the settings */
    LUMA_STATE_WHY_MOVIE = 4,       /* a movie or a skipped cutscene */
    LUMA_STATE_WHY_CUTSCENE = 5,    /* a cutscene, or a stage's opening */
    LUMA_STATE_WHY_MISS = 6,        /* capture only: the player is down */
    LUMA_STATE_WHY_WIPE = 7,        /* the screen wipes */
    LUMA_STATE_WHY_SCENE = 8,       /* the state is of another scene, stage or scenario */
    LUMA_STATE_WHY_SAVED = 9,       /* the game wrote the save file since the state was taken */
    LUMA_STATE_WHY_FILES = 10,      /* the game loaded or dropped files since the state was taken */
    LUMA_STATE_WHY_ARENAS = 11,     /* the game made or dropped a part of its memory since the state was taken */
    LUMA_STATE_WHY_MEMORY = 12,     /* no memory */
    LUMA_STATE_WHY_EMPTY = 13       /* the state holds nothing */
} LumaStateWhy;

/* What a state holds (LumaStateInfo.kind). */
enum {
    LUMA_STATE_KIND_NONE = 0,      /* nothing */
    LUMA_STATE_KIND_WORLD = 1,     /* captured: the whole stage */
    LUMA_STATE_KIND_CHECKPOINT = 2 /* imported: the stage, and where the player stood and faced */
};

/* The events a state gives (LumaEvent.kind; handle: the state). status: LUMA_OK, or why it was not done as the call
   would return it; value: a LUMA_STATE_WHY_. */
enum {
    LUMA_STATE_EVENT_CAPTURED = 1, /* a capture was done, or refused */
    LUMA_STATE_EVENT_RESTORED = 2  /* a restore was done, or refused */
};

typedef struct LumaStateInfo {
    uint32_t size; /* sizeof(LumaStateInfo) */
    uint32_t kind; /* LUMA_STATE_KIND_ */
    uint32_t why;  /* LUMA_STATE_WHY_ of the last capture or restore of this state that was not done; 0 after one that was */
    uint32_t pending; /* 1 while a capture or restore waits for the next frame */
    uint64_t bytes;   /* the memory the state holds */
    int32_t scenario; /* the stage's scenario; 0 for a state that holds nothing */
    uint32_t reserved;
    char stage[64]; /* "" for a state that holds nothing */
} LumaStateInfo;

typedef struct LumaStateService {
    LumaServiceTable base;
    /* 1.0. Game thread. Asks for the running stage to be captured before the next frame runs, into the mod's slot
       `slot` (0 to 7; what the slot held is replaced, its handle stays); *out: the slot's handle. With `fn` (may be
       null), LUMA_STATE_EVENT_CAPTURED comes to fn(user, event) at that frame's start. LUMA_OK: asked. A moment that
       cannot be captured: LUMA_E_BUSY (check_capture says why), LUMA_E_ABSENT in a build that cannot; a slot that
       already waits: LUMA_E_BUSY. A capture that turns out impossible when its frame comes leaves the slot as it was,
       and the event's status and value say why. A slot past 7, a null out: LUMA_E_ARGUMENT, reported; 16 states held
       by all mods: LUMA_E_LIMIT, reported. Off the game thread: LUMA_E_THREAD, reported; while the game takes the mod
       out: LUMA_E_CANCELLED. */
    /* events: CAPTURED(socket, status, value) */
    int32_t (*capture)(const LumaMod* mod, uint32_t slot, LumaEventFn fn, void* user, LumaState* out);
    /* 1.0. Game thread. Asks for the stage to be put back as `state` holds it, before the next frame runs. With `fn`
       (may be null), LUMA_STATE_EVENT_RESTORED at that frame's start. LUMA_OK: asked. A state of another scene, or one
       the game can no longer put back (LumaStateWhy): LUMA_E_STATE; a moment that cannot: LUMA_E_BUSY. A checkpoint
       moves the player and nothing else. The mod's own variables are never put back. Handle, thread and taking out as
       capture. */
    /* events: RESTORED(status, value) */
    int32_t (*restore)(const LumaMod* mod, LumaState state, LumaEventFn fn, void* user);
    /* 1.0. Game thread. The state and its memory are given back; its events still on the way are not given. LUMA_OK;
       a handle that is not the mod's: LUMA_E_HANDLE, reported; thread and taking out as capture. */
    int32_t (*release)(const LumaMod* mod, LumaState state);
    /* 1.0. Game thread. *why is LUMA_STATE_WHY_NONE when a capture would be done now, else it says why not. LUMA_OK; a null why:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*check_capture)(const LumaMod* mod, uint32_t* why);
    /* 1.0. Game thread. *why is LUMA_STATE_WHY_NONE when a restore of `state` would be done now, else it says why not. LUMA_OK;
       a null why: LUMA_E_ARGUMENT, reported; handle as release. */
    int32_t (*check_restore)(const LumaMod* mod, LumaState state, uint32_t* why);
    /* 1.0. Game thread. What `state` holds, into *info (set info->size first). LUMA_OK; a null info or a size under 16:
       LUMA_E_ARGUMENT, reported; handle as release. */
    int32_t (*info)(const LumaMod* mod, LumaState state, LumaStateInfo* info);
    /* 1.0. Game thread. The state's checkpoint (stage, scenario, the player's place and facing: not the whole stage) as
       LUMA_STATE_EXPORT_BYTES bytes into buf; *length their count. The bytes hold no address and nothing about the
       computer. LUMA_OK; LUMA_E_TOO_LARGE when size is below *length (an answer, not reported; nothing written); a
       state that holds nothing: LUMA_E_STATE; a null length, or a null buf with size above 0: LUMA_E_ARGUMENT,
       reported; handle as release. */
    int32_t (*export_bytes)(const LumaMod* mod, LumaState state, void* buf, uint64_t size, uint64_t* length);
    /* 1.0. Game thread. A state of kind CHECKPOINT in the mod's slot `slot` from export_bytes' `length` bytes; *out:
       the slot's handle. All of it is checked before anything changes: LUMA_E_FORMAT (not such bytes, another version,
       or changed), LUMA_E_ARGUMENT (a slot past 7, a null pointer, or bytes that cannot be read), LUMA_E_BUSY (the slot
       waits), LUMA_E_LIMIT. restore of it works only in the same stage and scenario (LUMA_E_STATE). */
    int32_t (*import_bytes)(const LumaMod* mod, uint32_t slot, const void* bytes, uint64_t length, LumaState* out);
} LumaStateService;

#ifdef __cplusplus
}
#endif
#endif
