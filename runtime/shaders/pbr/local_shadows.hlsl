// SPDX-License-Identifier: GPL-3.0-only
// The lamps of the enhanced picture (a torch, a star bit, a fireball, a boss's flames) and their shadows, added to the
// light the surfaces already have. Up to sixteen lamps have a shadow of their own, those that show the most
// (galaxy/render/pbr/enhanced_pbr.h LampMaps), in an atlas of their six sides each (shadow_core.hlsli); the rest light
// without one. Run over the part of the picture that lamps reach and not at all in a picture with none.
//
// Beside enhanced_surface.hlsli's: t12-t14 the surface's images, t30 the atlas, u0 the light. g_pass.xy the first pixel.
#include "enhanced_surface.hlsli"

Texture2D<float4> colour_ : register(t12);
Texture2D<uint> face_ : register(t13);
Texture2D<float4> numbers_ : register(t14);
Texture2D<float> atlas_ : register(t30);
SamplerState near_ : register(s1);
SamplerComparisonState no_nearer_ : register(s2);
PBR_IMAGE(rgba16f) RWTexture2D<float4> light_ : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const PbrFrame f = pbr_frame();
    const uint2 pixel = id.xy + g_pass.xy;
    if (all(pixel < f.size.xy)) {
        const uint2 tile = pixel / kPbrLampTile;
        [branch] if (any(g_tiles.Load4(f.lamp_tiles.w + (tile.y * f.lamp_tiles.x + tile.x) * 16u) != 0u)) {
            const int3 at = int3(pixel, 0);
            PbrImages i;
            i.colour = colour_.Load(at);
            i.face = face_.Load(at);
            i.numbers = numbers_.Load(at);
            i.light = float3(0.0f, 0.0f, 0.0f);
            const PbrPixel p = pbr_pixel_back(f, at.xy, i, g_depth_map);
            [branch] if (p.there) {
                const PbrLook look = pbr_look(p.s, dot(p.n, p.view), p.thickness, p.bend);
                PbrLampAtlas atlas;
                atlas.atlas = atlas_;
                atlas.near_ = near_;
                atlas.no_nearer = no_nearer_;
                const float3 sum = rt_finite(float4(pbr_lamps(f, at.xy, p, look, pbr_axes(p), atlas), 0.0f)).rgb;
                const float4 before = light_[pixel];
                light_[pixel] = float4(min(before.rgb + sum, 65000.0f), before.a);
            }
        }
    }
}
