/* SPDX-License-Identifier: GPL-3.0-only */
/* The mii service 1.3 (docs/modding/reference/services/mii.md): the player's Miis as a mod reads them, a Mii's head on
   any actor with its expressions and face parts, a Mii's face as a picture, and the Mii of the save file played. Import:
   LUMA_SERVICE(slot, "mii", "1.1"), "1.2" for the parts, or "1.3" for the save file's Mii.

   A Mii's ID is its create ID as 16 lower-case hex digits; "" is no Mii. The ID of a Mii that was removed stays a good
   text: find answers that there is none, and no other Mii ever takes it.

   Every function is for the game thread (off it: LUMA_E_THREAD, reported); while the game takes the mod out:
   LUMA_E_CANCELLED. A head's handle ends with detach_head, with its actor (dead or gone with its scene) and with its
   mod; a call with an ended handle is LUMA_E_HANDLE, reported. A value that is not a number is LUMA_E_ARGUMENT,
   reported. */
#ifndef LUMA_MII_H
#define LUMA_MII_H

#include <stdbool.h>
#include <stdint.h>

#include "luma.h"
#include "luma_content.h"
#include "luma_draw.h"
#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_MII_NAME "mii"
#define LUMA_MII_MAJOR 1u
#define LUMA_MII_MINOR 3u

/* A head on an actor. */
typedef LumaHandle LumaMiiHead;

/* A head's expression. The first seven are the Wii's; the other five are made of its parts. */
typedef enum LumaMiiExpression {
    LUMA_MII_EXPRESSION_NORMAL = 0,     /* the Mii's own face */
    LUMA_MII_EXPRESSION_SMILE = 1,      /* ^ ^ eyes */
    LUMA_MII_EXPRESSION_ANGER = 2,
    LUMA_MII_EXPRESSION_SORROW = 3,
    LUMA_MII_EXPRESSION_SURPRISE = 4,
    LUMA_MII_EXPRESSION_BLINK = 5,      /* eyes shut */
    LUMA_MII_EXPRESSION_OPEN_MOUTH = 6,
    LUMA_MII_EXPRESSION_EXCITED = 7,    /* ^ ^ eyes and a wide open smile */
    LUMA_MII_EXPRESSION_SHOCKED = 8,    /* raised brows, wide eyes, an open O mouth */
    LUMA_MII_EXPRESSION_HURT = 9,       /* wincing eyes and a grimace */
    LUMA_MII_EXPRESSION_SLEEP = 10,     /* eyes shut and a peaceful mouth */
    LUMA_MII_EXPRESSION_DETERMINED = 11, /* angled brows and a sure mouth */
    LUMA_MII_EXPRESSION_HAPPY = 1,       /* the same as SMILE */
    LUMA_MII_EXPRESSION_SURPRISED = 4,   /* the same as SURPRISE */
    LUMA_MII_EXPRESSION_ANGRY = 2        /* the same as ANGER */
} LumaMiiExpression;

/* Parts in place of the face's own, for one head. A type of -1 keeps the face's; a delta of 0 changes nothing. */
typedef struct LumaMiiFaceOverride {
    uint32_t size;                 /* sizeof(LumaMiiFaceOverride) as the mod was built */
    int32_t eye_type;              /* 0 to 49, or -1 */
    int32_t eye_rotate_delta;      /* -7 to 7 steps of 11.25 degrees; the sum is held to 0..7 */
    int32_t eyebrow_type;          /* 0 to 23, or -1 */
    int32_t eyebrow_y_delta;       /* -15 to 15; positive is lower; the sum is held to 3..18 */
    int32_t eyebrow_rotate_delta;  /* -11 to 11 steps of 11.25 degrees; the sum is held to 0..11 */
    int32_t mouth_type;            /* 0 to 24, or -1 */
    int32_t mouth_scale_delta;     /* -8 to 8; the sum is held to 0..8 */
} LumaMiiFaceOverride; /* 1.0: 32 bytes */

/* 1.2. The parts of a head. */
typedef enum LumaMiiPart {
    LUMA_MII_PART_ALL = -1,      /* every part */
    LUMA_MII_PART_BEARD = 0,
    LUMA_MII_PART_NOSE = 1,
    LUMA_MII_PART_FOREHEAD = 2,
    LUMA_MII_PART_HAIR = 3,
    LUMA_MII_PART_CAP = 4,
    LUMA_MII_PART_FACE = 5,      /* the head's own surface, its skin and make-up */
    LUMA_MII_PART_MASK = 6,      /* the drawn eyes, brows, mouth, mustache and mole */
    LUMA_MII_PART_NOSE_LINE = 7,
    LUMA_MII_PART_GLASSES = 8,
    LUMA_MII_PART_COUNT = 9
} LumaMiiPart;

/* 1.2. How one part is shown. Colours are 0 to 1 in the values the screen shows. */
typedef struct LumaMiiPartLook {
    uint32_t size;       /* sizeof(LumaMiiPartLook) as the mod was built */
    bool visible;        /* true: shown */
    float tint[4];       /* red, green, blue and opacity, each 0 to 1; 1, 1, 1, 1 changes nothing */
    float tint_mix;      /* 0 to 1: 0 multiplies the part's colour by the tint, 1 replaces it with the tint */
    float emissive[3];   /* red, green and blue added after the light, 0 or more */
} LumaMiiPartLook; /* 1.2: 40 bytes */

/* A Mii of the library. */
typedef struct LumaMiiInfo {
    uint32_t size;                  /* sizeof(LumaMiiInfo) as the mod was built */
    char id[17];                    /* its ID */
    char name[31];                  /* its name, UTF-8 */
    bool is_female;
    LumaColor favorite_color_rgba;  /* 0xRRGGBBAA, alpha 255 */
    char favorite_color_hex[8];     /* "#RRGGBB" */
    float height;                   /* 0 shortest, 1 tallest */
    float build;                    /* 0 slightest, 1 heaviest */
} LumaMiiInfo; /* 1.0: 76 bytes */

/* Events of mii (LumaEvent.kind) to watch's fn; `handle` is 0. */
typedef enum LumaMiiEvent {
    LUMA_MII_EVENT_CHANGED = 1 /* the library changed; value: the Miis it has now */
} LumaMiiEvent;

/* Heads one mod has at once, at most. */
#define LUMA_MII_HEADS_MOST 32u
/* Faces one head keeps made (expressions and overrides); past it the face used longest ago goes. */
#define LUMA_MII_FACES_A_HEAD 16u
/* 1.1. A Wii Mii record, as a .mii file holds it. */
#define LUMA_MII_RECORD_BYTES 74u
/* 1.1. Pictures icon_bytes keeps for one mod; past it the one asked longest ago is drawn over. */
#define LUMA_MII_BYTE_ICONS_MOST 64u

typedef struct LumaMiiService {
    LumaServiceTable base;
    /* *out: how many Miis the library has now. LUMA_OK; a null out: LUMA_E_ARGUMENT, reported. */
    int32_t (*count)(const LumaMod* mod, uint32_t* out);
    /* The Mii at `index`, 0 to count - 1, in the library's order. LUMA_OK and *out (its size set by the mod); an index
       past the end: LUMA_E_NOT_FOUND, not reported; a null out or one below 1.0's size: LUMA_E_ARGUMENT, reported. */
    int32_t (*at)(const LumaMod* mod, uint32_t index, LumaMiiInfo* out);
    /* The Mii of `id`. LUMA_OK and *out; "" or an ID no Mii has: LUMA_E_NOT_FOUND, not reported; a null id, out or an
       out below 1.0's size: LUMA_E_ARGUMENT, reported. */
    int32_t (*find)(const LumaMod* mod, const char* id, LumaMiiInfo* out);
    /* The head of the Mii `id` on the joint `joint` of `actor`, placed by `place` (null: on the joint);
       `joint` "" is the actor's base. The head moves and turns as the joint does, and its axes are the model's own as
       it stands in its rest pose: on any joint an unturned head is upright and faces the way the model does. The head is lit as the game's Mii characters are, blinks by itself and is
       shown while its actor is. It is drawn from the next frame on. LUMA_OK and *out. "" or an ID no Mii has, or a joint
       the actor's model lacks: LUMA_E_NOT_FOUND, not reported. A null or dead actor, an actor that is not one, a joint
       asked of an actor with no model, a null id, joint or out, or a place below its size: LUMA_E_ARGUMENT, reported.
       LUMA_MII_HEADS_MOST heads already: LUMA_E_LIMIT, reported. */
    int32_t (*attach_head)(const LumaMod* mod, LumaActor actor, const char* id, const char* joint, const LumaPlace* place,
                           LumaMiiHead* out);
    /* The head's expression from now on. LUMA_OK. A value that is none of LumaMiiExpression: LUMA_E_ARGUMENT, reported; an ended handle: LUMA_E_HANDLE,
       reported. */
    int32_t (*set_expression)(const LumaMod* mod, LumaMiiHead head, LumaMiiExpression expr);
    /* Parts in place of those of the head's expression, over every expression, until set again; `face` (null: none)
       gives the expression's own face back. A type outside its range or a delta outside its: LUMA_E_ARGUMENT, reported,
       and nothing changes. LUMA_OK; an ended handle: LUMA_E_HANDLE, reported. */
    int32_t (*set_face_override)(const LumaMod* mod, LumaMiiHead head, const LumaMiiFaceOverride* face);
    /* Blinking by itself, on (as attached) or off. The eyes of BLINK and SLEEP are shut already. LUMA_OK; an ended handle:
       LUMA_E_HANDLE, reported. */
    int32_t (*set_auto_blink)(const LumaMod* mod, LumaMiiHead head, bool on);
    /* Shown or hidden. LUMA_OK; an ended handle: LUMA_E_HANDLE, reported. */
    int32_t (*show)(const LumaMod* mod, LumaMiiHead head, bool on);
    /* The head's place on its joint from now on, in attach_head's axes (+Y up, +Z the way the model faces); the offset is in the game's units, the turn in degrees. A null
       place or one below its size: LUMA_E_ARGUMENT, reported. LUMA_OK. */
    int32_t (*set_place)(const LumaMod* mod, LumaMiiHead head, const LumaPlace* place);
    /* The head's size, 1 as attached; above 0 and at most 100, else LUMA_E_ARGUMENT, reported. LUMA_OK. */
    int32_t (*set_scale)(const LumaMod* mod, LumaMiiHead head, float scale);
    /* The head goes; its handle ends. LUMA_OK; an ended handle: LUMA_E_HANDLE, reported. */
    int32_t (*detach_head)(const LumaMod* mod, LumaMiiHead head);
    /* The face of the Mii `id`, its own expression, over nothing (alpha 0), 256 by 256, as a texture of the draw
       service that is this mod's (draw.texture_free releases it). The same face asked again is the same texture. A
       picture is made at the start of a frame, a few a frame: until then LUMA_E_NOT_FOUND, so ask again the next frame.
       "" or an ID no Mii has: LUMA_E_NOT_FOUND, not reported. A null id or out: LUMA_E_ARGUMENT, reported; the mod's
       textures full: LUMA_E_LIMIT, reported. */
    int32_t (*icon)(const LumaMod* mod, const char* id, LumaDrawTexture* out);
    /* The same with the expression `expr`. LUMA_OK and *out, or LUMA_E_NOT_FOUND as icon, not reported; a value that is none of LumaMiiExpression: LUMA_E_ARGUMENT, reported. */
    int32_t (*icon_of)(const LumaMod* mod, const char* id, LumaMiiExpression expr, LumaDrawTexture* out);
    /* `fn` is called on the game thread after the library changed (Miis imported while the game runs), once a change:
       events: CHANGED(value) value: the Miis the library has now. One function a mod; a second takes its place and a
       null fn stops the events. LUMA_OK; a function that is not the mod's code: LUMA_E_ARGUMENT, reported. */
    int32_t (*watch)(const LumaMod* mod, LumaEventFn fn, void* user);
    /* 1.1. The Wii Mii record of the Mii `id`: *data and *bytes (LUMA_MII_RECORD_BYTES), good until the next call of
       export_bytes. The record holds what a .mii file does: the Mii's name, its creator's name, its birthday and its ID,
       which names the console that made it. It leaves this computer only if your mod sends it, which needs a net
       permission. LUMA_OK; "" or an ID no Mii has: LUMA_E_NOT_FOUND, not reported; a null id, data or bytes:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*export_bytes)(const LumaMod* mod, const char* id, const void** data, uint64_t* bytes);
    /* 1.1. As attach_head, the Mii given as a record (from export_bytes, perhaps another player's) in place of an ID of
       the library. The record is not kept in the library. Bytes that are no Mii: LUMA_E_FORMAT, not reported (they may
       come from the network); a null data or a size that is not LUMA_MII_RECORD_BYTES: LUMA_E_ARGUMENT, reported; the
       rest as attach_head. */
    int32_t (*attach_head_bytes)(const LumaMod* mod, LumaActor actor, const void* data, uint32_t size,
                                 const char* joint, const LumaPlace* place, LumaMiiHead* out);
    /* 1.1. As icon_of, the Mii given as a record. Ask in each frame that draws it: past LUMA_MII_BYTE_ICONS_MOST
       pictures, the one asked longest ago is drawn over, and its texture then shows the newer Mii. LUMA_OK;
       LUMA_E_NOT_FOUND until it is drawn; bytes that are no Mii: LUMA_E_FORMAT, not reported; a null data or out, a
       size that is not LUMA_MII_RECORD_BYTES or an unknown expression: LUMA_E_ARGUMENT, reported; no room for another
       picture this frame: LUMA_E_LIMIT. */
    int32_t (*icon_bytes)(const LumaMod* mod, const void* data, uint32_t size, LumaMiiExpression expr,
                          LumaDrawTexture* out);
    /* 1.2. A part of the head shown (as attached) or hidden; `part` LUMA_MII_PART_ALL: every part. The same flag as
       LumaMiiPartLook.visible. LUMA_OK; a part that is none of LumaMiiPart: LUMA_E_ARGUMENT, reported; an ended handle:
       LUMA_E_HANDLE, reported. */
    int32_t (*set_part_visible)(const LumaMod* mod, LumaMiiHead head, int32_t part, bool visible);
    /* 1.2. How a part (or, with LUMA_MII_PART_ALL, each part) is shown from now on; `look` (null: none) gives it back
       as attached. The whole struct is taken, its visible too. LUMA_OK; a part that is none of LumaMiiPart, a struct
       below its size, a tint or tint_mix outside 0 to 1, a negative emissive or a value that is not a finite number:
       LUMA_E_ARGUMENT, reported, and nothing changes; an ended handle: LUMA_E_HANDLE, reported. */
    int32_t (*set_part_look)(const LumaMod* mod, LumaMiiHead head, int32_t part, const LumaMiiPartLook* look);
    /* 1.2. The whole head's opacity, 1 as attached, 0 to 1, times each part's tint[3]. LUMA_OK; outside 0 to 1 or not a
       number: LUMA_E_ARGUMENT, reported; an ended handle: LUMA_E_HANDLE, reported. */
    int32_t (*set_opacity)(const LumaMod* mod, LumaMiiHead head, float opacity);
    /* 1.3. The ID of the Mii that is the icon of the loaded save file, into buf with its NUL (17 bytes). It can be read
       from the start of the first scene after File Select, before that scene's objects are made, for a new file too.
       Returns its length, 16, without the NUL; a null buf with size 0 asks the length only. No file is loaded (the title,
       File Select), or the file's icon is a character of the game: LUMA_E_NOT_FOUND (an answer, not reported). A Mii that
       is no longer in the library still has its ID here, and find answers that there is none. A buf too short:
       LUMA_E_TOO_LARGE (an answer; nothing written); a null buf with size above 0: LUMA_E_ARGUMENT, reported. */
    int64_t (*active_save_mii)(const LumaMod* mod, char* buf, uint64_t size);
} LumaMiiService;

#ifdef __cplusplus
}
#endif

#endif
