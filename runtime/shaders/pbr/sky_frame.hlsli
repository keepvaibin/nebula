// SPDX-License-Identifier: GPL-3.0-only
// What the two passes of the sky are given, the same for both: the view or the tracer's picture, the sky's turn and the
// stage's bodies, all from the one celestial record (galaxy/render/pbr/celestial.h). Nothing here knows the player or an
// area.
#ifndef NEBULA_PBR_SKY_FRAME_HLSLI
#define NEBULA_PBR_SKY_FRAME_HLSLI

#include "sky_core.hlsli"

#ifdef __spirv__
#define PBR_RGBA16F [[vk::image_format("rgba16f")]]
#else
#define PBR_RGBA16F
#endif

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

ConstantBuffer<SkyFrame> frame_ : register(b0);

// What a pixel looks at.
struct SkyLook {
    float3 in_stage;
    float3 in_sky;
    float pixel;  // radians it covers
};
SkyLook sky_look(float3 in_stage, float pixel) {
    SkyLook l;
    l.in_stage = in_stage;
    l.in_sky = float3(dot(frame_.turn_x, in_stage), dot(frame_.turn_y, in_stage), dot(frame_.turn_z, in_stage));
    l.pixel = pixel;
    return l;
}
SkyLook sky_view_look(uint2 at) {
    const float2 p = (float2(at) + 0.5f + frame_.jitter) / float2(frame_.size) * 2.0f - 1.0f;
    return sky_look(normalize(frame_.forward + frame_.right * p.x - frame_.up * p.y), frame_.pixel_angle);
}
SkyLook sky_picture_look(uint2 at) {
    const uint side = frame_.size.y / 2u;
    const uint2 face = at / side;
    SkyPlace place;
    place.face = face.y * 3u + face.x;
    place.u = (float(at.x % side) + 0.5f) / float(side);
    place.v = (float(at.y % side) + 0.5f) / float(side);
    const float3 d = sky_picture_direction(place);  // the eye looks down its -z
    return sky_look(normalize(frame_.right * d.x + frame_.up * d.y - frame_.forward * d.z), sky_picture_angle(place, float(side)));
}
// A kind whose body the cube holds already (a planet's lit face, a lava sun, a galaxy's core: sky_hdr.rs
// in_the_picture): it lights, and is not drawn again.
bool sky_in_the_cube(uint kind) {
    return kind == 1u || kind == 2u || kind == 3u;
}
// How much of a pixel the stage's drawn bodies cover, and the light they show there.
float4 sky_bodies(SkyLook look) {
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    for (uint i = 0u; i < min(frame_.body_count, kBodiesMost); ++i) {
        const SkyBody b = frame_.body[i];
        const float off = length(look.in_stage - b.toward);
        const float cover = sky_in_the_cube(b.kind) ? 0.0f : sky_disc_cover(off, b.angular_radius, look.pixel);
        sum += float4(b.illuminance * (sky_disc_radiance(off, b.angular_radius, b.kind == 0u) * cover), cover);
    }
    return sum;
}

#endif
