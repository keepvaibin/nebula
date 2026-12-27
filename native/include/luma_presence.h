/* SPDX-License-Identifier: GPL-3.0-only */
/* The presence service 1.0 (docs/modding/reference/services/presence.md): the mod's own status on the player's Discord
   profile (Rich Presence), a party others can ask to join, and the join events. Import:
   LUMA_SERVICE(slot, "presence", "1.0").

   One mod holds presence at a time: the first that sets a status or watches, until it clears the status and stops
   watching, or stops. Another gets LUMA_E_BUSY. While it holds no status, the game's own (galaxy and star) is shown.
   The player's DISCORD STATUS setting decides: off, nothing is sent to Discord and no event comes, and the calls still
   answer LUMA_OK. On a system without Discord's desktop app (Android, iOS) set, watch and reply answer LUMA_E_ABSENT.

   Every function is for the game thread (off it: LUMA_E_THREAD, reported); while the game takes the mod out:
   LUMA_E_CANCELLED. */
#ifndef LUMA_PRESENCE_H
#define LUMA_PRESENCE_H

#include <stdint.h>

#include "luma.h"
#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_PRESENCE_NAME "presence"
#define LUMA_PRESENCE_MAJOR 1u
#define LUMA_PRESENCE_MINOR 0u

#define LUMA_PRESENCE_TEXT_MOST 128u  /* bytes of details, state, party_id, join_secret, large_text and small_text */
#define LUMA_PRESENCE_IMAGE_MOST 256u /* bytes of small_image */

/* A status. Every text is UTF-8 without control characters, 2 bytes or more (Discord takes no shorter one), or null or
   "" to leave it out. */
typedef struct LumaPresenceActivity {
    uint32_t size;             /* sizeof(LumaPresenceActivity) */
    uint32_t party_size;       /* players in the party, 1 to party_max; 0 with party_max 0 */
    uint32_t party_max;        /* places in the party; 0: no count shown */
    uint32_t reserved;         /* 0 */
    const char* details;       /* the first line */
    const char* state;         /* the second line */
    const char* party_id;      /* the party's name, the same for everyone in it */
    const char* join_secret;   /* what a joining player's game is given; with it, Discord offers to ask to join. Needs
                                  party_id (not equal to it) and party_max. Never written to a log */
    const char* large_text;    /* the large picture's words; left out: the game's name */
    const char* small_image;   /* a small picture: an https:// address, or an image of Nebula's Discord application */
    const char* small_text;    /* its words; needs small_image */
    int64_t start_seconds;     /* Unix seconds the party's time started; 0: when the game started */
    int64_t end_seconds;       /* Unix seconds it ends (Discord counts down); 0: none */
} LumaPresenceActivity;

/* What a join event gives. Every text is 0-terminated; the ones the event has not are "". */
typedef struct LumaPresenceJoin {
    uint32_t size;    /* sizeof(LumaPresenceJoin) */
    uint32_t reserved;
    char secret[132]; /* JOIN: the party's join_secret */
    char id[32];      /* JOIN_REQUEST: Discord's number of the account, digits: what reply takes */
    char name[128];   /* JOIN_REQUEST: their name in UTF-8 */
} LumaPresenceJoin;

typedef enum LumaPresenceEvent {
    LUMA_PRESENCE_EVENT_JOIN = 1,        /* the player joined a party from Discord: data, a LumaPresenceJoin (valid
                                            during the call) with its secret */
    LUMA_PRESENCE_EVENT_JOIN_REQUEST = 2 /* someone asks to join the party: data, a LumaPresenceJoin (valid during the
                                            call) with their id and name; answer with reply */
} LumaPresenceEvent;

/* What status() writes. */
typedef enum LumaPresenceStatus {
    LUMA_PRESENCE_OFF = 0,     /* the player's DISCORD STATUS is off, or this system has no Discord */
    LUMA_PRESENCE_WAITING = 1, /* on; Discord is not running or has not answered (tried every 15 s) */
    LUMA_PRESENCE_SHOWN = 2    /* connected to Discord */
} LumaPresenceStatus;

typedef struct LumaPresenceService {
    LumaServiceTable base;
    /* Shows `activity` in place of the game's status until clear or the mod stops. Everything is copied before it
       returns. Discord takes 5 changes in 20 s; past that the last one is sent when it may be. LUMA_OK; another mod
       holds presence: LUMA_E_BUSY; no Discord on this system: LUMA_E_ABSENT; a struct smaller than 1.0's, a text too
       long, too short, not UTF-8 or with a control character, a party count out of range, a join_secret without
       party_id and party_max, a time below 0: LUMA_E_ARGUMENT, reported. */
    int32_t (*set)(const LumaMod* mod, const LumaPresenceActivity* activity);
    /* The game's own status again. LUMA_OK, also when the mod shows none; another mod holds presence: LUMA_E_BUSY. */
    int32_t (*clear)(const LumaMod* mod);
    /* Hears the two events at frames' starts; a null fn stops them. LUMA_OK; another mod holds presence: LUMA_E_BUSY;
       no Discord on this system: LUMA_E_ABSENT; an fn outside the mod's code: LUMA_E_ARGUMENT, reported. */
    /* events: JOIN(data), JOIN_REQUEST(data) */
    int32_t (*watch)(const LumaMod* mod, LumaEventFn fn, void* user);
    /* Answers a join request: accept 1 sends the invite (the other player's game then gets the join_secret), 0 turns it
       down. LUMA_OK; no unanswered request of that user_id: LUMA_E_ABSENT; not connected to Discord now: LUMA_E_STATE;
       accept not 0 or 1, a null user_id: LUMA_E_ARGUMENT, reported; another mod holds presence: LUMA_E_BUSY. */
    int32_t (*reply)(const LumaMod* mod, const char* user_id, uint32_t accept);
    /* Where presence stands, a LumaPresenceStatus. LUMA_OK; a null out: LUMA_E_ARGUMENT, reported. */
    int32_t (*status)(const LumaMod* mod, uint32_t* out);
} LumaPresenceService;

#ifdef __cplusplus
}
#endif

#endif
