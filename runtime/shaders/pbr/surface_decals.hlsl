// SPDX-License-Identifier: GPL-3.0-only
// The enhanced picture's decals (surface_decal_core.hlsli), between `surface` and the light (enhanced_shade.hlsl): each
// pixel's surface images read, every decal over its place put on them, and the images written back, so that the mirrors
// and the light see the printed surface (its colour, its roughness, its normal) and nothing lights the print twice.
// `whole` puts the same decals on in its own pass (enhanced_shade.hlsl).
//
// Beside enhanced_surface.hlsli's: g_pass.x how many decals (the pass's constants, b1), t20 the decals, u1-u3 the
// surface's colour, face and numbers (read and written in place: each pixel by its own thread alone).
#include "enhanced_surface.hlsli"
#include "surface_decal_core.hlsli"

StructuredBuffer<PbrDecal> decals_ : register(t20);
PBR_IMAGE(rgba8) RWTexture2D<float4> colour_ : register(u1);
PBR_IMAGE(r32ui) RWTexture2D<uint> face_ : register(u2);
PBR_IMAGE(rgba8) RWTexture2D<float4> numbers_ : register(u3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const PbrFrame f = pbr_frame();
    if (any(id.xy >= f.size.xy) || pbr_drawn(int2(id.xy)).at == 0xFFFFFFFFu) {
        return;
    }
    const float3 at = pbr_place(g_depth_map, f, int2(id.xy)).at;
    const float4 colour = colour_[id.xy];
    const uint face = face_[id.xy];
    const float4 numbers = numbers_[id.xy];
    PbrDecalSurface s;
    s.albedo = pbr_srgb_decode(colour.rgb);
    s.roughness = pbr_rough_of(face);
    s.n = pbr_face_of(face);
    const PbrDecalSurface was = s;
    const uint count = min(g_pass.x, kPbrDecalsMost);
    [loop] for (uint k = 0u; k < count; ++k) {
        s = pbr_decal_apply(decals_[k], at, s);
    }
    if (all(s.n == was.n) && s.roughness == was.roughness && all(s.albedo == was.albedo)) {
        return;
    }
    const float3 along = pbr_way_of(was.n, numbers.g);
    // The sharpest mirror's roughness: the surface's own (its eight bits against the face's ten), or a coat's that is
    // sharper still.
    const float sharpest = abs(numbers.a - was.roughness) < 0.75f / 255.0f ? s.roughness : min(numbers.a, s.roughness);
    colour_[id.xy] = float4(pbr_srgb_encode(saturate(s.albedo)), colour.a);
    face_[id.xy] = pbr_pack_face(s.n, s.roughness);
    numbers_[id.xy] = float4(numbers.r, pbr_pack_way(s.n, along), numbers.b, sharpest);
}
