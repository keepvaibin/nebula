// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's second pass: each signal over time, by two averages of fixed lengths (rt_history.hlsli rt_remember): the slow of
// up to half a second is the light shown, the fast of a twelfth says where the light has gone, in its luma and both chromas: as long at
// any frame rate. A memory still young goes on from what the frame before showed (rt_shown_for).
// The diffuse is found by its surface's move, the specular by its image's (rt_denoise_preblur.hlsl): one place each, tested for the same
// surface there (rt_footprint). Between its pixels the slow one is read by a cubic of twelve, each of the outer eight tested too: where one shows
// another surface the pixel's own beside it stands for it, so an edge stays as sharp as it was however long the picture moves. Never negative, and
// inside the inner four's range. Where the image's place shows another surface the surface's own place is read and its age cut short, so the light starts near what it was.
// The fast one is each pixel's own; what it is compared by is its mean over the 3 x 3 about the pixel, made here and not kept.
// A memory lasts for as long as the light about it stands: its two averages say when it no longer does (rt_history.hlsli rt_sure), and what changes by itself is
// held for a few frames alone (rt_denoise_preblur.hlsl).
// The memories, the averages and what is kept are rt_denoise_time.hlsli's, the short form's too (rt_denoise_short.hlsl).
// Writes the averages, and for the blurs how far each signal strays from frame to frame and pixel to pixel, both together: the variance
// about the pixel is never dropped, however old its history.
// Pass constants: g_pass.w bit 0 the frame before's averages are there; g_pass.y: rt_surface_groups.hlsli.
#include "rt_denoise_common.hlsli"
#include "rt_denoise_tile.hlsli"
#include "rt_surface_groups.hlsli"

Texture2D<uint2> g_signals : register(t9);
Texture2D<float4> g_guide : register(t10);
Texture2D<float4> g_guide_before : register(t11);
Texture2D<float4> g_motion : register(t12);
Texture2D<float2> g_move : register(t13);         // the specular image's move, pixels
Texture2D<uint2> g_slow_before : register(t14);
Texture2D<uint> g_diffuse_fast_before : register(t15);
Texture2D<uint> g_specular_fast_before : register(t16);
Texture2D<uint> g_diffuse_shown_before : register(t17);  // what the frame before showed of the two (rt_denoise_blur.hlsl)
Texture2D<uint> g_specular_shown_before : register(t18);
Texture2D<uint> g_traits : register(t19);                // denoise_traits
Texture2D<uint> g_ages_before : register(t20);           // denoise_age
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_slow : register(u0);
RT_FORMAT(r32ui) RWTexture2D<uint> g_diffuse_fast : register(u1);
RT_FORMAT(r32ui) RWTexture2D<uint> g_specular_fast : register(u2);
RT_FORMAT(r32ui) RWTexture2D<uint> g_ages : register(u3);
RT_FORMAT(r32ui) RWTexture2D<uint> g_told : register(u4);  // denoise_told

groupshared uint4 s_averages[kTileSide * kTileSide];  // the frame before's where each pixel of the tile stood (rt_denoise_time.hlsli)
float2 image_move_round(int2 pixel, int2 at) {
    return g_move.Load(int3(pixel, 0));
}
#include "rt_denoise_time.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_slow.GetDimensions(width, height);
    const int2 size = int2(width, height), pixel = int2(id.xy);
    const int middle = tile_at(int2(local.xy));
    const bool kept = (g_pass.w & 1u) != 0u && g_kept.z != 0u, live = surface_group(group.xy);
    const bool inside = live && all(pixel < size);
    float4 guide = float4(0.0f, 0.0f, 0.0f, 0.0f);
    uint traits = kTraitsNone;
    Before was = (Before)0;
    [branch] if (live) {
        tile_read(group.xy, flat, size, g_guide, g_signals);
        [loop] for (uint e = flat; e < uint(kLitSide * kLitSide); e += uint(kTileGroup * kTileGroup)) {
            s_eye[e] = eye_of(s_light[e]);
        }
        [branch] if (inside) {
            guide = g_guide.Load(int3(pixel, 0));
            traits = g_traits.Load(int3(pixel, 0));
        }
        [branch] if (kept && traits != kTraitsNone) {
            was = before_of(pixel, guide, size, g_move.Load(int3(pixel, 0)));
        }
        s_averages[middle] = averages_own(was);
        if (int(flat) < kRing) {
            const int2 at = ring_at(int(flat));
            uint4 averages = uint4(kNoLight, kNoLight, kNoLight, kNoLight);
            [branch] if (kept) {
                averages = averages_round(int2(group.xy) * kTileGroup + at, at, size);
            }
            s_averages[tile_at(at)] = averages;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (traits != kTraitsNone) {
        keep_pixel(pixel, guide, middle, lit_at(int2(local.xy)), traits, was);
    } else if (inside) {
        keep_nothing(pixel);
    }
}
