// SPDX-License-Identifier: GPL-3.0-only
// The sky's arithmetic, one text for the shaders (celestial_sky.hlsl, sky_stars.hlsl, rt/rt_sky.hlsli) and for C++
// (galaxy/render/pbr/sky_cube.h): where a direction lies on the stage's cube and in the tracer's picture of the sky, a
// star's spot and a body's disc.
#ifndef NEBULA_PBR_SKY_CORE_HLSLI
#define NEBULA_PBR_SKY_CORE_HLSLI

#include "surface_closure.hlsli"

static const uint kSkyStarCells = 64u;  // a cube face's cells of stars a side (crates/nebula-import/src/cook/sky_hdr.rs)

// A place on six faces: which, and across and down it from 0 to 1.
struct SkyPlace {
    uint face;
    float u;
    float v;
};

// ---- The cube, its faces as D3D and Vulkan have them (+x -x +y -y +z -z).
inline SkyPlace sky_cube_place(float3 d) {
    const float ax = abs(d.x), ay = abs(d.y), az = abs(d.z);
    const bool x = ax >= ay && ax >= az;
    const bool y = !x && ay >= az;
    const float along = x ? d.x : y ? d.y : d.z;
    const float way = along > 0.0f ? 1.0f : -1.0f;
    const float over = 0.5f / max(abs(along), 1e-20f);
    const float across = x ? -way * d.z : y ? d.x : way * d.x;
    const float down = y ? way * d.z : -d.y;
    SkyPlace p;
    p.face = (x ? 0u : y ? 2u : 4u) + (along > 0.0f ? 0u : 1u);
    p.u = across * over + 0.5f;
    p.v = down * over + 0.5f;
    return p;
}
inline float3 sky_cube_direction(SkyPlace p) {
    const float a = 2.0f * p.u - 1.0f, b = 2.0f * p.v - 1.0f;
    const float way = (p.face & 1u) == 0u ? 1.0f : -1.0f;
    const uint axis = p.face >> 1u;
    const float3 on_x = float3(way, -b, -way * a), on_y = float3(a, way, way * b), on_z = float3(way * a, -b, way);
    return normalize(axis == 0u ? on_x : axis == 1u ? on_y : on_z);
}
// The cell that holds the stars about a direction of the sky's own space.
inline uint sky_star_cell(float3 d) {
    const SkyPlace p = sky_cube_place(d);
    const float cells = float(kSkyStarCells);
    const uint across = min(uint(saturate(p.u) * cells), kSkyStarCells - 1u);
    const uint down = min(uint(saturate(p.v) * cells), kSkyStarCells - 1u);
    return (p.face * kSkyStarCells + down) * kSkyStarCells + across;
}

// ---- The tracer's picture: the six faces about the eye side by side, three across and two down, face n at column n % 3
// and row n / 3, its right forward x up.
inline SkyPlace sky_picture_place(float3 d) {
    const float ax = abs(d.x), ay = abs(d.y), az = abs(d.z);
    const bool x = ax >= ay && ax >= az;
    const bool y = !x && ay >= az;
    const float along = x ? d.x : y ? d.y : d.z;
    const float way = along >= 0.0f ? 1.0f : -1.0f;
    const float over = 0.5f / max(abs(along), 1e-6f);
    const float right = x ? way * d.z : y ? d.x : -way * d.x;
    const float up = y ? way * d.z : d.y;
    SkyPlace p;
    p.face = (x ? 0u : y ? 2u : 4u) + (along >= 0.0f ? 0u : 1u);
    p.u = 0.5f + right * over;
    p.v = 0.5f - up * over;
    return p;
}
inline float3 sky_picture_direction(SkyPlace p) {
    const float right = 2.0f * p.u - 1.0f, up = 1.0f - 2.0f * p.v;
    const float way = (p.face & 1u) == 0u ? 1.0f : -1.0f;
    const uint axis = p.face >> 1u;
    const float3 on_x = float3(way, up, way * right), on_y = float3(right, way, way * up), on_z = float3(-way * right, up, way);
    return normalize(axis == 0u ? on_x : axis == 1u ? on_y : on_z);
}
// The radians a texel of the picture covers at a place, `side` texels a face: less toward a face's corners.
inline float sky_picture_angle(SkyPlace p, float side) {
    const float a = 2.0f * p.u - 1.0f, b = 2.0f * p.v - 1.0f;
    const float r2 = 1.0f + a * a + b * b;
    return 2.0f / side * pow(r2, -0.75f);  // the root of its solid angle
}

// ---- A star: a point with a colour and an illuminance and no texel. It is drawn as a spot half a pixel about its exact
// place whose light over the sky sums to its illuminance, so it is as sharp and as bright at every resolution.
// `off2`: the square of the chord from the star to the look, the angle itself at these sizes; `pixel`: radians.
inline float sky_star_spot(float off2, float pixel) {
    const float over = 4.0f / (pixel * pixel);  // one over the square of half a pixel
    const float near_ = off2 * over < 16.0f ? 1.0f : 0.0f;
    return near_ * over / (2.0f * kPbrPi) * exp(-0.5f * min(off2 * over, 64.0f));
}

// ---- A body's disc: how much of a pixel it covers (its rim filtered over one), and its radiance there for an
// illuminance of 1. `off`: the chord from its middle to the look. A sun is darker toward its edge (Eddington's limb, 0.4
// + 0.6 mu over its mean of 0.8).
inline float sky_disc_cover(float off, float radius, float pixel) {
    return saturate((radius - off) / pixel + 0.5f);
}
inline float sky_disc_radiance(float off, float radius, bool limb) {
    const float solid = 2.0f * kPbrPi * (1.0f - cos(radius));
    const float x = saturate(off / max(radius, 1e-6f));
    const float shade = limb ? (0.4f + 0.6f * sqrt(1.0f - x * x)) / 0.8f : 1.0f;
    return shade / max(solid, 1e-9f);
}

#endif
