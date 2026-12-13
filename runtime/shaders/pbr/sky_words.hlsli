// SPDX-License-Identifier: GPL-3.0-only
// The constants of the sky's two passes, one text for the shaders (sky_frame.hlsli) and for C++ (galaxy/render/pbr/
// sky_post_gpu.h, which fills them).
#ifndef NEBULA_PBR_SKY_WORDS_HLSLI
#define NEBULA_PBR_SKY_WORDS_HLSLI

static const uint kBodiesMost = 4u;

struct SkyBody {
    float3 toward;
    float angular_radius;
    float3 illuminance;  // lux / 100: what a white face square to it shows, times pi
    uint kind;
};

struct SkyFrame {
    // The camera's right, up and forward in the stage: for the view times half its size at a distance of one, for the
    // picture unit ones.
    float3 right;
    float pixel_angle;  // radians a pixel covers at the middle of the view
    float3 up;
    uint body_count;
    float3 forward;
    float sky_scale;    // cd/m2 / 100 a unit of the cube, and of its stars
    float3 turn_x;      // the rows of the stage-to-sky turn (the record's sky_rotation, transposed)
    uint star_count;
    float3 turn_y;
    float far_depth;    // the depth buffer's value where nothing was drawn
    float3 turn_z;
    float spare;
    uint2 size;
    float2 jitter;      // pixels
    SkyBody body[kBodiesMost];
};

#endif
