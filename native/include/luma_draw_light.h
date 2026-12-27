/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's draw.light service (docs/modding/reference/services/draw.md): a mod's own lights in the world. A light is a
   point at a place, of a colour and an intensity in candela (the intensity sets how far it reaches). It joins the game's own light set as the game's
   lamps do (a Luma's glow, a fireball's): every such lamp lights the scene, fading in over half a second when it is
   added and out when it is removed. A light lives until remove or
   the mod's end; it is in whatever scene runs, and in none while the game loads one. Import:
   LUMA_SERVICE(slot, "draw.light", "1.1").

   1.1: a light with a cone is a spotlight; set_sun and set_fog replace the scene's sun and fog while they are set.

   Units: the game's world units (centimetres) and axes; colour 0 to 1 as the game's own lights give it (sRGB). */
#ifndef LUMA_DRAW_LIGHT_H
#define LUMA_DRAW_LIGHT_H

#include <stdint.h>

#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_DRAW_LIGHT_NAME "draw.light"
#define LUMA_DRAW_LIGHT_MAJOR 1u
#define LUMA_DRAW_LIGHT_MINOR 1u

/* Lights one mod has at once, and all mods together. */
#define LUMA_DRAW_LIGHTS_MOST 16u
#define LUMA_DRAW_LIGHTS_ALL_MOST 256u
/* A light's intensity, candela: above 0, at most this (a bright lamp at 1 m; the sun is no draw.light). */
#define LUMA_DRAW_LIGHT_CANDELA_MOST 5000.0f
/* A light's body, world units: 0 takes LUMA_DRAW_LIGHT_RADIUS_DEFAULT; else from LEAST to MOST. */
#define LUMA_DRAW_LIGHT_RADIUS_DEFAULT 25.0f
#define LUMA_DRAW_LIGHT_RADIUS_LEAST 5.0f
#define LUMA_DRAW_LIGHT_RADIUS_MOST 400.0f
/* A light's centre: each coordinate within this of the world's origin (the game's worlds lie well inside it). */
#define LUMA_DRAW_LIGHT_FAR 10000000.0f
/* 1.1: a spotlight's cone, degrees from its axis to its edge: 0 (all round), else from LEAST to MOST. */
#define LUMA_DRAW_LIGHT_CONE_LEAST 1.0f
#define LUMA_DRAW_LIGHT_CONE_MOST 89.0f
/* 1.1: fog's distances from the eye along the view, world units: 0 <= start < end <= this. */
#define LUMA_DRAW_LIGHT_FOG_FAR 10000000.0f

/* LumaDrawLightDesc.flags. */
enum {
    LUMA_DRAW_LIGHT_CASTS = 1u << 0 /* asks for the lamp's shadows. The game's lamps cast none, so without ray tracing
                                       it changes nothing; with ray tracing the tracer decides a lamp's shadows itself */
};

/* A light: owned by the mod until remove or its end. */
typedef LumaHandle LumaDrawLight;

typedef struct LumaDrawLightDesc {
    uint32_t size;     /* sizeof(LumaDrawLightDesc) as the mod was built */
    float position[3]; /* its centre in the world: each within LUMA_DRAW_LIGHT_FAR */
    float colour[3];   /* 0 to 1 each (sRGB, as the game's lights); all 0 is dark */
    float candela;     /* its intensity: above 0, at most LUMA_DRAW_LIGHT_CANDELA_MOST */
    float radius;      /* its body's radius: 0 for the default, else LEAST to MOST. Kept for a renderer that draws a
                          lamp's body; the game's lamps are points, so today it changes nothing (M-073) */
    uint32_t flags;    /* LUMA_DRAW_LIGHT_* */
    /* 1.1, read when `size` covers them. */
    float direction[3]; /* a spotlight's axis, the way it shines, in the world: any length above 0 */
    float cone;         /* degrees from the axis to the edge: 0 for a light all round (direction then unread), else
                           CONE_LEAST to CONE_MOST. Brightest on the axis, dark from the edge out. Surfaces the game
                           lights with distance falloff show it (the player, not the ground of the stage); with ray tracing the light
                           shines all round */
} LumaDrawLightDesc;

/* 1.1: the sun while set_sun holds: the first directional light of everything the game lights as it lights actors and
   the map's models. */
typedef struct LumaDrawSun {
    uint32_t size;      /* sizeof(LumaDrawSun) */
    float direction[3]; /* the way its light travels, in the world: any length above 0 */
    float colour[3];    /* 0 to 1 each (sRGB, as the game's lights) */
    float ambient[3];   /* 0 to 1 each: the light on every side of those surfaces */
} LumaDrawSun;

/* 1.1: the fog while set_fog holds, over the whole 3-D picture. */
typedef struct LumaDrawFog {
    uint32_t size;   /* sizeof(LumaDrawFog) */
    float begin;     /* where it begins, units from the eye: 0 or more */
    float full;      /* where it is wholly the fog's colour: past begin, at most LUMA_DRAW_LIGHT_FOG_FAR */
    float colour[3]; /* 0 to 1 each */
} LumaDrawFog;

typedef struct LumaDrawLightService {
    LumaServiceTable base;
    /* 1.0. Game thread. A light as `desc` says, lit from the next frame the game draws. LUMA_OK and *out. A null desc
       or out, a value outside its range or not finite (the argument named: position, colour, candela, radius,
       flags: a bit this version does not know): LUMA_E_ARGUMENT, reported; a desc's size under
       sizeof(LumaDrawLightDesc) 1.0: LUMA_E_ARGUMENT, Service.StructSize in the mod log (a larger one, a later
       version's, is read up to 1.0's fields); LUMA_DRAW_LIGHTS_MOST of the mod's, or LUMA_DRAW_LIGHTS_ALL_MOST of all
       mods': LUMA_E_LIMIT, reported. Off the game thread: LUMA_E_THREAD, reported; while the game takes the mod out:
       LUMA_E_CANCELLED. */
    int32_t (*add)(const LumaMod* mod, const LumaDrawLightDesc* desc, LumaDrawLight* out);
    /* 1.0. Game thread. The light's centre to `position` (3 floats, each within LUMA_DRAW_LIGHT_FAR), from the next
       frame drawn. LUMA_OK; an ended light or another mod's: LUMA_E_HANDLE, reported; null, not finite or farther:
       LUMA_E_ARGUMENT, reported. Thread and taking out as add. */
    int32_t (*move)(const LumaMod* mod, LumaDrawLight light, const float position[3]);
    /* 1.0. Game thread. Everything of the light as `desc` says (its handle stays). LUMA_OK; answers as add, and as
       move for the handle. */
    int32_t (*set)(const LumaMod* mod, LumaDrawLight light, const LumaDrawLightDesc* desc);
    /* 1.0. Game thread. The light is gone from the next frame drawn (the game's lamp fades out from it as from any
       lamp that goes). LUMA_OK; an ended light or another mod's: LUMA_E_HANDLE, reported. Thread and taking
       out as add. */
    int32_t (*remove)(const LumaMod* mod, LumaDrawLight light);
    /* 1.1. Game thread. The scene's sun is `sun` (null: the mod's given back) from the next frame drawn. Of several mods
       the one highest in the Mods list wins. It stays across scenes until given back or the mod's end. LUMA_OK; a value
       outside its range or not finite (the argument named: direction, colour, ambient), a size under
       sizeof(LumaDrawSun): LUMA_E_ARGUMENT, reported. Ray tracing's sun and sky are not changed. */
    int32_t (*set_sun)(const LumaMod* mod, const LumaDrawSun* sun);
    /* 1.1. Game thread. The 3-D picture is fogged with `fog` (null: the mod's given back) from the next frame drawn: each
       point by its distance from the eye, the sky (the farthest) included, over the scene's own fog. The game's HUD,
       menus and screens drawn over the picture keep their colors. LUMA_OK; a renderer that builds no post programs:
       LUMA_E_ABSENT. Mods, scenes and errors as set_sun (named: begin, full, colour). */
    int32_t (*set_fog)(const LumaMod* mod, const LumaDrawFog* fog);
} LumaDrawLightService;

#ifdef __cplusplus
}
#endif

#endif
