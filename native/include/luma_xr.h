/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's xr service (docs/modding/reference/services/xr.md): the scene in stereo from a tracked head, and the
   hands' controllers. Import: LUMA_SERVICE(slot, "xr", "1.0").

   The headset is the player's OpenXR runtime (the system's active one), loaded only when a mod calls start: on Windows
   with each of Nebula's renderers (Direct3D 12, Vulkan, Direct3D 11), on Linux with Vulkan. On macOS, iPad and Android,
   or with no runtime registered, available and start answer LUMA_E_ABSENT.

   Each eye gets the whole picture of the game drawn for it, as a viewport view is (luma_viewport.h; the same things are
   off while a session runs), from the game's camera moved and turned by the head, with that eye's own off-centre field of
   view. The game's 2D (HUD and screens) is a panel in the room before the player, seen by both eyes (set_hud).
   The window shows the left eye's picture in its left half and the right eye's in its right half. Lengths the runtime
   gives are metres; meters_per_unit turns them into the game's units. The game's frame rate and VSync settings still
   pace it: set the frame rate to the headset's or higher and turn VSync off.

   Positions and directions are the game world's. Every function is for the game thread (off it: LUMA_E_THREAD, reported);
   while the game takes the mod out: LUMA_E_CANCELLED. The session is one mod's and ends with it. */
#ifndef LUMA_XR_H
#define LUMA_XR_H

#include <stdint.h>

#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_XR_NAME "xr"
#define LUMA_XR_MAJOR 1u
#define LUMA_XR_MINOR 0u

#define LUMA_XR_LEFT 0u  /* the left hand or eye */
#define LUMA_XR_RIGHT 1u /* the right hand or eye */
/* A hand's buttons (LumaXrHand.buttons). */
#define LUMA_XR_BUTTON_PRIMARY 1u   /* A or X */
#define LUMA_XR_BUTTON_SECONDARY 2u /* B or Y */
#define LUMA_XR_BUTTON_STICK 4u     /* the thumbstick pressed */
#define LUMA_XR_BUTTON_MENU 8u      /* the menu button */
#define LUMA_XR_SCALE_LEAST 0.001f /* the least meters per game unit */
#define LUMA_XR_SCALE_MOST 1.0f    /* the most meters per game unit */
#define LUMA_XR_SCALE_FIRST 0.01f  /* the meters per game unit a session starts with */
#define LUMA_XR_HUD_WORLD 0u /* set_hud's panel stands in the room and follows the head when it turns far */
#define LUMA_XR_HUD_HEAD 1u  /* set_hud's panel is fixed to the head */
#define LUMA_XR_HUD_FOLLOW_LEAST 10.0f /* the least follow_angle, in degrees; 180 is never */
#define LUMA_XR_HAPTIC_MOST 5.0f /* the longest haptic pulse, in seconds */

/* Where a thing is and how it is turned, in the world. */
typedef struct LumaXrPose {
    float position[3];
    float forward[3]; /* a unit vector */
    float up[3];      /* a unit vector */
} LumaXrPose;

/* A hand's controller. */
typedef struct LumaXrHand {
    float position[3];
    float forward[3];
    float up[3];
    float stick_x; /* -1 left to 1 right */
    float stick_y; /* -1 back to 1 forward */
    float trigger; /* 0 to 1 */
    float grip;    /* 0 to 1 */
    uint32_t buttons; /* LUMA_XR_BUTTON_* */
} LumaXrHand;

/* An eye: its place, and how far its picture reaches to each side from straight ahead, in degrees. */
typedef struct LumaXrEye {
    float position[3];
    float forward[3];
    float up[3];
    float fov_left;
    float fov_right;
    float fov_up;
    float fov_down;
} LumaXrEye;

typedef struct LumaXrService {
    LumaServiceTable base;
    /* 1.0. Game thread. LUMA_OK when a runtime can be started here; LUMA_E_ABSENT, not reported, when there is none. */
    int32_t (*available)(const LumaMod* mod);
    /* 1.0. Starts the session (LUMA_OK; already this mod's: LUMA_OK). No runtime, or one that cannot use Nebula's
       graphics device: LUMA_E_ABSENT, not reported; another mod's session, or viewport views open: LUMA_E_STATE, not
       reported. */
    int32_t (*start)(const LumaMod* mod);
    /* 1.0. Ends this mod's session: the window shows the game's own picture again. LUMA_OK, also with none. */
    int32_t (*stop)(const LumaMod* mod);
    /* 1.0. LUMA_OK while this mod's session runs; LUMA_E_ABSENT when none does (stopped, or lost by the runtime). */
    int32_t (*running)(const LumaMod* mod);
    /* 1.0. The head's place and heading now become the game camera's, and the panel comes before them. LUMA_OK; no session: LUMA_E_STATE, not reported. */
    int32_t (*recenter)(const LumaMod* mod);
    /* 1.0. Metres a game unit stands for, LUMA_XR_SCALE_LEAST to LUMA_XR_SCALE_MOST: larger makes the world bigger to the
       player. LUMA_OK; out of range: LUMA_E_ARGUMENT, reported; no session: LUMA_E_STATE. */
    int32_t (*set_world_scale)(const LumaMod* mod, float meters_per_unit);
    /* 1.0. A comfort vignette: each eye's edges darkened by `strength`, 0 (none, as at start) to 1. LUMA_OK; out of
       range: LUMA_E_ARGUMENT, reported; no session: LUMA_E_STATE. */
    int32_t (*set_vignette)(const LumaMod* mod, float strength);
    /* 1.0. The panel that shows the game's 2D (HUD, menus, maps, loading screens, movies) in the headset: `distance`
       metres away (0.5 to 10) and `width` metres wide (0.2 to 10), bent by `curve` (0 flat, 1 a cylinder around the
       player), hung in the room (LUMA_XR_HUD_WORLD) or on the head (LUMA_XR_HUD_HEAD). In the room it follows smoothly
       once the head turns more than `follow_angle` degrees from it (LUMA_XR_HUD_FOLLOW_LEAST to 180, which is never) or
       moves half a metre. A session starts with 2, 1.6, 0.5, world, 40. LUMA_OK; out of range: LUMA_E_ARGUMENT,
       reported; no session: LUMA_E_STATE. */
    int32_t (*set_hud)(const LumaMod* mod, float distance, float width, float curve, uint32_t anchor, float follow_angle);
    /* 1.0. The head's pose. LUMA_OK and *out; no session: LUMA_E_ABSENT, not reported, *out zeroed; a null out:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*head)(const LumaMod* mod, LumaXrPose* out);
    /* 1.0. A hand's controller (LUMA_XR_LEFT, RIGHT). LUMA_OK and *out; no session or the hand not tracked:
       LUMA_E_ABSENT, not reported, *out zeroed; another hand number or a null out: LUMA_E_ARGUMENT, reported. */
    int32_t (*hand)(const LumaMod* mod, uint32_t hand, LumaXrHand* out);
    /* 1.0. An eye (LUMA_XR_LEFT, RIGHT). Errors as hand: LUMA_OK, LUMA_E_ABSENT, LUMA_E_ARGUMENT. */
    int32_t (*eye)(const LumaMod* mod, uint32_t eye, LumaXrEye* out);
    /* 1.0. A haptic pulse on a hand: `amplitude` 0 to 1 for `seconds` (above 0, at most LUMA_XR_HAPTIC_MOST). LUMA_OK;
       out of range: LUMA_E_ARGUMENT, reported; no session: LUMA_E_STATE. */
    int32_t (*haptic)(const LumaMod* mod, uint32_t hand, float amplitude, float seconds);
} LumaXrService;

#ifdef __cplusplus
}
#endif

#endif
