/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's viewport service (docs/modding/reference/services/viewport.md): split-screen. Two to four views of the scene
   on the one screen, each in its own part of it, each from its own camera. Import: LUMA_SERVICE(slot, "viewport", "1.0"); shapes, masks,
   style and lens shift (1.1): "1.1".

   While any view is open the screen shows the views and nothing else of the 3-D scene (black where no view is). Each view
   is the whole picture of the game drawn again for its camera (the map, objects, players, particles, shadows, lights,
   water, sky, the mirror, the game's screen effects and draw's world points), then placed into its rect. The game's HUD
   is drawn once over the whole screen, or inside one view (set_hud). draw.post's "world" programs run in every view,
   its "frame" programs once over the whole screen.

   A view's camera is the game's own (as made), a fixed eye, or a rig on an actor (draw.view's), worked out each frame.
   The game's rules keep the player's camera: the views change what is drawn, not what the game does, except that no
   actor, planet or view group is left out because only one view can see it.

   While views are open, ray tracing is not drawn (the views show the Enhanced or Original picture), frame generation and
   in-between pictures are off and a temporal upscaler gets no history. All come back with the last view's end. HDR and
   the lens flare stay: each view keeps its highlights and draws the flare of its own camera.

   Every function is for the game thread (off it: LUMA_E_THREAD, reported); while the game takes the mod out:
   LUMA_E_CANCELLED. An ended view or another mod's: LUMA_E_HANDLE, reported. The views are one mod's at a time and end
   with it.

   1.1. A view has a shape (its rect, a convex polygon or a rounded rectangle inside the rect), a mask, a style (order,
   opacity, border) and a lens shift. Shapes are in the whole screen's 0 to 1 as the rect is; what lies outside the rect
   is not shown. A length in px is 1/1080 of the screen's height (a pixel at 1080 lines); every edge is smoothed over one
   pixel of the screen. Two shapes that share an edge leave no line between them. */
#ifndef LUMA_VIEWPORT_H
#define LUMA_VIEWPORT_H

#include <stdint.h>

#include "luma_draw.h"
#include "luma_draw_view.h"
#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_VIEWPORT_NAME "viewport"
#define LUMA_VIEWPORT_MAJOR 1u
#define LUMA_VIEWPORT_MINOR 1u

/* Views open at once. */
#define LUMA_VIEWPORTS_MOST 4u
/* A view's rect: each side at least this part of the screen. */
#define LUMA_VIEWPORT_SIDE_LEAST 0.1f
/* A clip polygon's corners. */
#define LUMA_VIEWPORT_POINTS_MOST 8u
/* A border's width, in px. */
#define LUMA_VIEWPORT_BORDER_MOST 64.0f
/* A lens shift each way, in parts of the view's rect. */
#define LUMA_VIEWPORT_SHIFT_MOST 0.5f

/* A view (the script's viewport.Region). */
typedef LumaHandle LumaViewportRegion;

/* A part of the screen, in parts of it: (0, 0) the top left, (1, 1) the bottom right. */
typedef struct LumaViewportRect {
    float x, y; /* top left, 0 or more */
    float w, h; /* at least LUMA_VIEWPORT_SIDE_LEAST; x + w and y + h at most 1 */
} LumaViewportRect;

/* A view's part of the screen in draw's 2-D units (its screen(): 456 high), as draw.Rect's. */
typedef struct LumaViewportArea {
    float x, y; /* top left */
    float w, h;
} LumaViewportArea;

/* 1.1. How a view is put on the screen. A new view's: z_order 0, opacity 1, no border. */
typedef struct LumaViewportStyle {
    uint32_t size;          /* sizeof(LumaViewportStyle) as the mod was built */
    int32_t z_order;        /* the higher lies in front; equal: the view opened later */
    float opacity;          /* 0 to 1; a view of opacity 0 is not drawn and costs nothing */
    float border_px;        /* 0 (none) to LUMA_VIEWPORT_BORDER_MOST */
    LumaColor border_color; /* 0xRRGGBBAA */
} LumaViewportStyle;

typedef struct LumaViewportService {
    LumaServiceTable base;
    /* 1.0. Game thread. A new view in `rect`, from the game's camera. LUMA_OK and *out. A rect not finite, outside the
       screen or too small, a null out: LUMA_E_ARGUMENT, reported; LUMA_VIEWPORTS_MOST open: LUMA_E_LIMIT, reported;
       another mod's views open: LUMA_E_STATE, not reported. */
    int32_t (*add)(const LumaMod* mod, const LumaViewportRect* rect, LumaViewportRegion* out);
    /* 1.0. The view's part of the screen from now on. LUMA_OK; a rect not finite, outside the screen or too small:
       LUMA_E_ARGUMENT, reported; an ended view or another mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set_rect)(const LumaMod* mod, LumaViewportRegion view, const LumaViewportRect* rect);
    /* 1.0. The view's camera from now on: at `eye`. `fov_y` is the view's own vertical field of view; the width follows
       the rect's shape. LUMA_OK; no eye, a value not finite, `at` at the eye, `up` along the look or zero, fov out of
       draw.view's range: LUMA_E_ARGUMENT, reported; an ended view or another mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set_eye)(const LumaMod* mod, LumaViewportRegion view, const LumaDrawViewEye* eye);
    /* 1.0. The view's camera on `camera` (draw.view's rig), worked out each frame. A rig's actor that dies or leaves
       the game: the view keeps the camera it last had. LUMA_OK; no camera, or one draw.view's rig refuses (a dead or
       missing actor, a missing joint, a value out of range): LUMA_E_ARGUMENT, reported; an ended view or another mod's:
       LUMA_E_HANDLE, reported. */
    int32_t (*set_rig)(const LumaMod* mod, LumaViewportRegion view, const LumaDrawViewCamera* camera);
    /* 1.0. The view follows the game's camera again, as a new view does. LUMA_OK; an ended view or another mod's:
       LUMA_E_HANDLE, reported. */
    int32_t (*game_camera)(const LumaMod* mod, LumaViewportRegion view);
    /* 1.0. The game's HUD inside this view (`on` 1; the last view asked has it), or over the whole screen (`on` 0 on the
       view that had it: as before any call). LUMA_OK; an ended view or another mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set_hud)(const LumaMod* mod, LumaViewportRegion view, int32_t on);
    /* 1.0. The view's part of the screen in draw's 2-D units, for the mod's own HUD of this view. LUMA_OK and *out; a
       null out: LUMA_E_ARGUMENT, reported; an ended view or another mod's: LUMA_E_HANDLE, reported. */
    int32_t (*area)(const LumaMod* mod, LumaViewportRegion view, LumaViewportArea* out);
    /* 1.0. In a draw point's function at a world point: the view being drawn. LUMA_OK and *out; none (or another
       mod's): LUMA_E_ABSENT, not reported, *out 0; a null out: LUMA_E_ARGUMENT, reported. */
    int32_t (*current)(const LumaMod* mod, LumaViewportRegion* out);
    /* 1.0. The view's end: with the last one the screen is the game's own again. LUMA_OK; an ended view or another
       mod's: LUMA_E_HANDLE, reported. */
    int32_t (*remove)(const LumaMod* mod, LumaViewportRegion view);
    /* 1.1. The view's shape from now on: the convex polygon of `count` (3 to LUMA_VIEWPORT_POINTS_MOST) corners in the
       whole screen's 0 to 1, either winding; repeated corners and corners in one line are fine, and a polygon of no area
       shows nothing. Its edges are smooth, soft over `feather_px` centred on each edge; an edge on the screen's own edge
       stays hard. `count` 0 (points may be null): the plain rect again. LUMA_OK; a count of 1, 2 or too many, a polygon
       not convex, a corner not finite or off the screen, a feather negative or not finite: LUMA_E_ARGUMENT, reported; an
       ended view or another mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set_clip_polygon)(const LumaMod* mod, LumaViewportRegion view, const LumaDrawVec2* points, uint32_t count,
                                float feather_px);
    /* 1.1. The view's shape from now on: its rect with corners of `radius_px`, soft over `feather_px` inward from the
       edge. A radius of half the rect's smaller side or more gives the ellipse in the rect (a square rect's: a circle).
       Radius 0 and feather 0: the plain rect again. The last shape set, this or a polygon, is the view's. LUMA_OK; a value
       negative or not finite: LUMA_E_ARGUMENT, reported; an ended view or another mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set_clip_rounded)(const LumaMod* mod, LumaViewportRegion view, float radius_px, float feather_px);
    /* 1.1. The view's mask from now on: `texture` (0: none) of svc.draw, stretched over the view's rect; the view shows
       where the texture is bright and opaque (its alpha times its luminance), inside its shape. The border does not follow
       the mask. A texture freed while it is a mask: the view goes on without one. LUMA_OK; a texture that is none of the
       mod's: LUMA_E_HANDLE, reported; an ended view or another mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set_clip_mask)(const LumaMod* mod, LumaViewportRegion view, LumaDrawTexture texture);
    /* 1.1. The view's order, opacity and border from now on. The border lies inside the view's shape along its edge, over
       its picture and with its opacity; two views' borders on a shared edge make one bar; an edge on the screen's own edge
       has none. LUMA_OK; no style, a size below 20, an opacity outside 0 to 1 or a border outside 0 to
       LUMA_VIEWPORT_BORDER_MOST: LUMA_E_ARGUMENT, reported; an ended view or another mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set_style)(const LumaMod* mod, LumaViewportRegion view, const LumaViewportStyle* style);
    /* 1.1. The centre of the view's projection moved by (shift_x, shift_y) of its rect, +x right and +y down: what its
       camera looks at stands at (0.5 + shift_x, 0.5 + shift_y) of the rect, at the same size and shape. LUMA_OK; a value
       outside -LUMA_VIEWPORT_SHIFT_MOST to LUMA_VIEWPORT_SHIFT_MOST or not finite: LUMA_E_ARGUMENT, reported; an ended
       view or another mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set_lens_shift)(const LumaMod* mod, LumaViewportRegion view, float shift_x, float shift_y);
} LumaViewportService;

#ifdef __cplusplus
}
#endif

#endif
