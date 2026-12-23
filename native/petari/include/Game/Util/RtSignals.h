/* SPDX-License-Identifier: GPL-3.0-only */
/* What the game tells a ray tracer, in a record of its own: the world's lights, where the player stands, the fake drop
   shadows the game drew, and how many camera cuts there have been. Plain C, one definition shared by the game module (which
   fills it, Game/Util/GameLightSignal.cpp) and the runtime (which reads it, runtime/src/rt_game_bridge.cpp).

   The record is not the frame list and the game never reads it: filling it changes nothing the game does, with a
   tracer or without one. The game module exports it as `nebula_rt_signals`:

       const NebulaRtSignals* nebula_rt_signals(void);

   The game publishes the record once a frame drawn, at the end of the scene's draw (GameScene::draw3D), from the game
   thread. A reader on another thread takes a whole record with the sequence number: it reads `sequence`, copies, reads
   it again, and keeps the copy only if both reads gave the same even number (rt_game_bridge.h rt_game_read does this).

   The one thing the runtime tells the game is whether ray tracing is drawing this frame, through a second export:

       void nebula_rt_set_tracing(uint32_t on);

   No game code reads it (W3/T11): the game draws the same pictures with the tracer as without, and what a tracer shows
   itself the renderer leaves out on its side. The record only echoes the value the game had when the frame opened, in
   `tracing`.

   A third export says what the host's picture takes from the frame list itself, so that draw code hands over one form of
   a thing and never two, nor none:

       void nebula_picture_takes(uint32_t bits);

   NEBULA_PICTURE_TAKES_DECALS: the surfaces' decals (NebulaFrameList.surface_decals: the footprints pressed into the
   ground), which a picture puts on itself; without it the game draws its own quads. NEBULA_PICTURE_TAKES_LENS: the screen
   effects' record (NebulaFrameList.screen_lens), which the picture's lens (hdr_lens.hlsl) turns into the effects; without
   it the game draws its own (the depth of field, the blurs, the lens flare, the comet's tint, the heat haze, the fall-out
   field). Only draw code reads it, to choose the form; no game state follows from it. 0 (both drawn by the game) is what
   every run starts with. */
#ifndef NEBULA_RT_SIGNALS_H
#define NEBULA_RT_SIGNALS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEBULA_RT_SIGNALS_VERSION 2u
#define NEBULA_RT_SIGNALS_EXPORT "nebula_rt_signals"
#define NEBULA_RT_SET_TRACING_EXPORT "nebula_rt_set_tracing"
#define NEBULA_PICTURE_TAKES_EXPORT "nebula_picture_takes"
#define NEBULA_PICTURE_TAKES_DECALS 1u
#define NEBULA_PICTURE_TAKES_LENS 2u
/* The picture darkens what stands close to a surface itself (the enhanced look's ambient occlusion running; the traced
   light always does): the player's wall shade, which stands in for it, is left out. */
#define NEBULA_PICTURE_TAKES_OCCLUSION 4u

/* Capacities. A frame with more lights, drop shadows or dark parts keeps the first ones and counts the rest in *_overflow. */
#define NEBULA_RT_MAX_LIGHTS 512u
#define NEBULA_RT_MAX_DROP_SHADOWS 128u
#define NEBULA_RT_MAX_DARK_PARTS 64u

/* What a light is. */
enum {
    NEBULA_RT_LIGHT_NONE = 0,
    NEBULA_RT_LIGHT_SUN = 1,       /* the visible sun: `position` its place in the world, `reach` 0, white */
    NEBULA_RT_LIGHT_STAR_CORE = 2, /* the Comet Observatory's star core: its place; `radius` its scale */
    NEBULA_RT_LIGHT_ACTOR = 3,     /* an actor's lamp (a fireball, a star bit, a Luma's glow): any actor asking for the game's one point light */
    NEBULA_RT_LIGHT_MOD = 4,       /* a mod's draw.light */
    NEBULA_RT_LIGHT_PLAYER = 5,    /* the player's form's own light (Fire, the Red Star's flying form): `candela` its intensity,
                                      `radius` his body's, at his body's middle */
};

/* Light flags. */
enum {
    NEBULA_RT_LIGHT_CASTS = 1u << 0, /* a mod asked for shadows (LUMA_DRAW_LIGHT_CASTS) */
};

/* A light of the world, in the world's own units and axes. `id` names it from frame to frame (its owner's address, 0 for
   none). `reach`: the distance where its light halves (the game's lamp falloff; 0 when it has none). `candela`: a mod's
   own intensity, 0 for the game's lamps. `radius`: the glowing body's size, 0 for a point. Colour 0 to 1 (sRGB). */
typedef struct NebulaRtLight {
    uint64_t id;
    uint32_t kind;  /* NEBULA_RT_LIGHT_* */
    uint32_t flags; /* NEBULA_RT_LIGHT_* flags */
    float position[3];
    float reach;
    float color[3];
    float radius;
    float candela;
    uint32_t reserved[3];
} NebulaRtLight;

/* A fake drop shadow the game drew this frame (a stencil volume under an actor, ShadowVolumeDrawer): it falls from
   `position` along `direction` (unit length) for `length`. `caster` and `volume` are the draw slots of the model that casts
   it and of the volume's own draws in the frame's list (the item's `slot`): a tracer that traces the shadow hides
   `volume`; a frame with no tracer draws it as the game does. */
typedef struct NebulaRtDropShadow {
    float position[3];
    float length;
    float direction[3];
    uint32_t caster;
    uint32_t volume;
    uint32_t reserved[3];
} NebulaRtDropShadow;

/* A part of the world the game holds switched off: the Comet Observatory's, until the clip that gives it its light back
   has played. `slot` the draw slot of its model (the frame list items' `slot`); `dark` how much of it is still off, 1 the
   whole of it, falling to 0 as that clip plays. The tracer takes that share off everything the part shows: its colour, its
   shine and its own light. */
typedef struct NebulaRtDarkPart {
    uint32_t slot;
    float dark;
} NebulaRtDarkPart;

/* The landing cue's input: where the player's feet are and which way gravity pulls on them. `valid` 0: no player now. */
typedef struct NebulaRtLanding {
    uint32_t valid;
    float feet[3];
    float gravity[3]; /* the player's gravity vector, as the game has it (unit length) */
    uint32_t flags;   /* NEBULA_RT_LANDING_ON_GROUND: the player stands on ground this frame (MR::isOnGroundPlayer) */
} NebulaRtLanding;
#define NEBULA_RT_LANDING_ON_GROUND 1u

typedef struct NebulaRtSignals {
    uint32_t version;  /* NEBULA_RT_SIGNALS_VERSION: fixed when the module starts */
    uint32_t size;     /* sizeof(NebulaRtSignals) as the module was built */
    uint32_t sequence; /* odd while the game writes it, even when whole; it grows by 2 at each publish */
    uint32_t frame;    /* records published so far */
    uint32_t camera_epoch;  /* the camera cuts so far (the frame list's camera_epoch): a tracer's history from before a cut is stale */
    uint32_t scene_serial;  /* scenes started so far (LightDirector's construction) */
    uint32_t steady_frames; /* published frames since the last camera cut or scene start: a measure waits for it to settle */
    uint32_t light_count;   /* lights[0 .. light_count) */
    uint32_t light_overflow;       /* lights this frame that did not fit */
    uint32_t drop_shadow_count;    /* drop_shadows[0 .. drop_shadow_count) */
    uint32_t drop_shadow_overflow; /* drop shadows this frame that did not fit */
    uint32_t tracing;              /* 1: nebula_rt_set_tracing(1) was in force when this frame opened; 0 otherwise (a word that was reserved, 0, so the layout and version 1 stand) */
    uint32_t dark_part_count;    /* dark_parts[0 .. dark_part_count) */
    uint32_t dark_part_overflow; /* dark parts this frame that did not fit */
    NebulaRtLanding landing;
    NebulaRtLight lights[NEBULA_RT_MAX_LIGHTS];
    NebulaRtDropShadow drop_shadows[NEBULA_RT_MAX_DROP_SHADOWS];
    NebulaRtDarkPart dark_parts[NEBULA_RT_MAX_DARK_PARTS];
} NebulaRtSignals;

#ifdef __cplusplus
static_assert(sizeof(NebulaRtLight) == 64, "NebulaRtLight layout");
static_assert(sizeof(NebulaRtDropShadow) == 48, "NebulaRtDropShadow layout");
static_assert(sizeof(NebulaRtLanding) == 32, "NebulaRtLanding layout");
static_assert(sizeof(NebulaRtSignals) == 56 + 32 + 64 * NEBULA_RT_MAX_LIGHTS + 48 * NEBULA_RT_MAX_DROP_SHADOWS + 8 * NEBULA_RT_MAX_DARK_PARTS,
              "NebulaRtSignals layout");
static_assert(sizeof(NebulaRtLight) % 8 == 0 && sizeof(NebulaRtSignals) % 8 == 0, "NebulaRtSignals alignment");
#else
_Static_assert(sizeof(NebulaRtLight) == 64, "NebulaRtLight layout");
_Static_assert(sizeof(NebulaRtDropShadow) == 48, "NebulaRtDropShadow layout");
_Static_assert(sizeof(NebulaRtLanding) == 32, "NebulaRtLanding layout");
_Static_assert(sizeof(NebulaRtSignals) == 56 + 32 + 64 * NEBULA_RT_MAX_LIGHTS + 48 * NEBULA_RT_MAX_DROP_SHADOWS + 8 * NEBULA_RT_MAX_DARK_PARTS,
               "NebulaRtSignals layout");
#endif

#ifdef __cplusplus
}
#endif

#endif
