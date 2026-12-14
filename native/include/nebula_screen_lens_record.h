/* SPDX-License-Identifier: GPL-3.0-only */
/* What the game's screen effects ask of the enhanced and traced pictures' lens (runtime/shaders/pbr/hdr_lens.hlsli), in
   place of the copies of the frame the original look draws them with: one record a game step, written by the effects'
   draw code (native/petari/include/Game/Screen/ScreenLens.hpp) and turned into a PostLens by post_lens_of
   (galaxy/render/pbr/screen_lens.h). Plain C, the same in the game's module and in the host. All zero: no effect.

   It lives with the frame list that carries it (nebula_frame_list.h), among the game's headers: a copy of native/include
   alone builds, with no path into runtime/ (tools/check_sdk_headers.py holds that).

   Distances are the game's own units in the eye's space of the scene's camera (x right, y up, the look down -z). */
#ifndef NEBULA_SCREEN_LENS_RECORD_H
#define NEBULA_SCREEN_LENS_RECORD_H

#include <stdint.h>

#define NEBULA_SCREEN_LENS_SHAPES 8u
#define NEBULA_SCREEN_LENS_BEAMS 4u

enum {
    NEBULA_LENS_SHAPE_SPHERE = 1,    /* ClipAreaShapeSphere: |p| < radius */
    NEBULA_LENS_SHAPE_BOX = 2,       /* ClipAreaShapeBox, origin 0: |x|, |y|, |z| < radius */
    NEBULA_LENS_SHAPE_BOX_BASE = 3,  /* origin 1: 0 < y < 2 radius */
    NEBULA_LENS_SHAPE_CONE = 4,      /* ClipAreaShapeCone, origin 0: 0 < y < height, the radius radius y / height */
    NEBULA_LENS_SHAPE_CONE_DOWN = 5, /* origin 1: the radius radius (1 - y / height) */
};

/* A clip volume: `rows` take the eye's space to the shape's own units, its scale divided out (ClipAreaShape::isInArea's
   inverse matrix over the scale); `least_scale` the least of the three scales. */
typedef struct NebulaLensShape {
    float rows[3][4];
    float radius, height, least_scale;
    uint32_t kind; /* NEBULA_LENS_SHAPE_* */
} NebulaLensShape;

/* A beam of light (VolumeModelDrawer: a lamp's cone, an eye beamer's sweep): a cone cut square at both ends along its
   own y, from radius `radius_from` at y 0 (the lamp's end) to `radius_to` at y `height`. `rows` take the eye's space to
   the beam's own units (its model's, the scale kept: the chord along the eye's ray is measured in the eye's space);
   `least_scale` the least of the model's three scales. `colour` the game's (sRGB 0 to 1) and its alpha, 0 to 1. */
typedef struct NebulaLensBeam {
    float rows[3][4];
    float radius_from, radius_to, height, least_scale;
    float colour[4];
} NebulaLensBeam;

typedef struct NebulaScreenLens {
    /* DepthOfFieldBlur: the eye's distances where the blur starts and where it is whole, its whole radius in picture
       heights (0: none). */
    float focus_near, focus_far, focus_most;
    /* FullScreenBlur, CenterScreenBlur, ScreenBlurEffect: the centre (-1 to 1, across and down), the share of each
       pixel's way to it its light is swept along (0: none), the share of each frame's blur the next keeps, and the eye's
       distance from which on alone it sweeps (0: everything). */
    float sweep_centre[2];
    float sweep_length, sweep_keep, sweep_beyond;
    /* HeatHazeEffect: the shimmer's reach in picture heights (0: none), the eye's distance of its board. */
    float haze_strength, haze_near;
    /* Frost at the picture's edges, 0 to 1. */
    float frost;
    /* GalaxyCometScreenFilter: the comet's light (linear, any brightness: only its hue counts) and its share, 0 to 1. */
    float grade_tint[3];
    float grade_share;
    /* LensFlare: the game's flare, 0 to 1, on the sun's own. */
    float flare;
    /* FallOutFieldDraw: the edge's colour (sRGB 0 to 1) and alpha, the glow's reach in picture heights, 1 if the shapes'
       insides are filled (else their outsides), and the shapes. */
    float field_edge[4];
    float field_width;
    uint32_t field_inside;
    uint32_t field_count;
    NebulaLensShape field_shapes[NEBULA_SCREEN_LENS_SHAPES];
    /* VolumeModelDrawer: the beams the enhanced and traced pictures light in the air and on what stands in them, in
       place of its stencil volumes. */
    uint32_t beam_count;
    NebulaLensBeam beams[NEBULA_SCREEN_LENS_BEAMS];
} NebulaScreenLens;

#endif
