// SPDX-License-Identifier: GPL-3.0-only
// The stage's stars over its sky, for the enhanced raster picture and the traced one alike: the catalogue the importer
// cooked (crates/nebula-import/src/cook/sky_hdr.rs; galaxy/render/pbr/sky_cube.h), each a point with a place and an
// illuminance drawn one pixel wide where it stands (sky_core.hlsli sky_star_spot). At 480 lines and at 4320 a star is
// as sharp and gives the same light.
//
// Two programs, after celestial_sky.hlsl's: `main` adds them where the view shows the sky, `picture` to the faces about
// the eye, so that a mirror shows the stars the sky does. A cell holds the stars of its edges' neighbours as well.
#include "sky_frame.hlsli"

struct Star {
    float3 toward;      // in the sky's own space
    uint light;         // three of nine bits and an exponent of five; the art's white over a steradian is 1
};

StructuredBuffer<uint2> star_cells_ : register(t0);  // first star and count, by cell
StructuredBuffer<Star> stars_ : register(t1);
Texture2D<float> depth_ : register(t2);
Texture2D<float4> sky_ : register(t3);               // the light so far
PBR_RGBA16F RWTexture2D<float4> scene_ : register(u0);

float3 star_light(uint w) {
    return float3(float(w & 511u), float((w >> 9u) & 511u), float((w >> 18u) & 511u)) * exp2(float(w >> 27u) - 24.0f);
}

float3 stars(SkyLook look) {
    const uint2 cell = star_cells_[sky_star_cell(look.in_sky)];
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    for (uint i = 0u; i < cell.y; ++i) {
        const Star s = stars_[cell.x + i];
        const float3 off = look.in_sky - s.toward;
        sum += star_light(s.light) * sky_star_spot(dot(off, off), look.pixel);
    }
    return sum * frame_.sky_scale;
}

void add(uint2 at, float3 light) {
    const float4 before = sky_.Load(int3(at, 0));
    scene_[at] = float4(min(before.rgb + light, 65000.0f), before.a);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        const bool open = frame_.star_count != 0u && depth_.Load(int3(id.xy, 0)) == frame_.far_depth;
        const SkyLook look = sky_view_look(id.xy);
        // No star shows through a sun or a moon.
        add(id.xy, open ? stars(look) * saturate(1.0f - sky_bodies(look).a) : float3(0.0f, 0.0f, 0.0f));
    }
}

[numthreads(8, 8, 1)]
void picture(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        add(id.xy, frame_.star_count != 0u ? stars(sky_picture_look(id.xy)) : float3(0.0f, 0.0f, 0.0f));
    }
}
