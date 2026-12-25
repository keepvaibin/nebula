// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The four raw signals another denoiser is given (rt_walk.h RtPlan::raw: the lamps' light and their highlights, the glowing lines' in both; the bounce; the
// reflections), each lone bright ray held to its surroundings where it was cast, before the composite gives any pixel the checkerboards left out a ray of its
// neighbours (rt_denoise_common.hlsli denoise_raw). Handed on whole, such a ray was copied into the pixels beside it, and that denoiser made a speck of the five.
// A ray is judged by the 5 x 5 about it on its own surface (by item and facing), itself left out of the sums: rt_held_to. Where fewer than two of them are the
// surface's (a wire, a leaf's edge) by those of its item. Every ray is, at any brightness and on every face, but for a steady light in an exact mirror (rt_mirror_steady:
// a bulb, a star), which is no chance: it stays whole, and nothing of it goes to the pixels about it. What is cut off a ray goes to the window's rays in even
// shares, as far as none of them shows it (kRtLoneGives): about each of them the same window finds the same ray.
// The window is read once for a group: 32 bytes a pixel, 4.6 KB.
// Writes the four, a word a pixel (rt_light_words.hlsli): kNoLight where the pixel had no ray this frame, kNoLobe where its faces mirror nothing a ray was cast for.
// And LightSeen, the light on what the screen shows, the lamps' and the bounce's in one: the next frame's rays that meet a thing this one showed take it from
// there (rt_shade.hlsli rt_screen_cache_before), and so do its rays through glass and water (rt_transmit.hlsl). Where the built-in denoiser runs, the specular picture's pass writes it
// (rt_reflect_out.hlsl). Of this frame alone, no mean over frames: the denoiser that follows averages over time, and light it has met before is a
// pattern to it, not grain. A pixel left out takes the mean of those beside it on its own surface; kNoLight where there is none (the sky, a surface that shows
// itself, no ray about): a hit there asks the light cache.
// Pass constants: g_pass.w bit 0 the lamps' rays ran, bit 1 the bounce's (else the open sky's mean stands for it, as on the picture), bit 2 the reflections'; g_pass.y:
// rt_surface_groups.hlsli.
#include "rt_denoise_common.hlsli"
#include "rt_tile.hlsli"
#include "rt_surface_groups.hlsli"

Texture2D<float4> g_lamps : register(t9);      // rgb D, a its way; -1 no ray this frame, in each
Texture2D<float4> g_shine : register(t10);     // rgb the lamps' highlights
Texture2D<float4> g_bounce : register(t11);    // rgb I
Texture2D<float4> g_mirror : register(t12);    // rgb R; a 0: no lobe a ray was cast for
Texture2D<float4> g_guide : register(t13);
Texture2D<float4> g_hit_info : register(t14);  // rt_reflect.hlsl ReflectHitInfo: z whether the mirrors' ray brought a steady light
RT_FORMAT(r32ui) RWTexture2D<uint> g_lamps_held : register(u0);
RT_FORMAT(r32ui) RWTexture2D<uint> g_shine_held : register(u1);
RT_FORMAT(r32ui) RWTexture2D<uint> g_bounce_held : register(u2);
RT_FORMAT(r32ui) RWTexture2D<uint> g_mirror_held : register(u3);
RT_FORMAT(r32ui) RWTexture2D<uint> g_seen : register(u4);

static const uint kLamps = 0u, kShine = 1u, kBounce = 2u, kMirror = 3u;
static const int kTileGroup = 8, kTileSide = kTileGroup + 4;
static const uint kSteady = 1u << 16u;
groupshared uint s_slot[kTileSide * kTileSide];    // the item (the guide's g, b)
groupshared uint s_facing[kTileSide * kTileSide];  // its packed normal's bits, bit 16 its mirror's light is steady; 0: no surface, or past the picture's edge
groupshared uint4 s_rays[kTileSide * kTileSide];   // the four signals' words
groupshared uint2 s_lumas[kTileSide * kTileSide];  // and their perceived lumas, halves; -1 no ray

uint ray_word(float4 ray, bool lobes) {
    return ray.a < 0.0f ? kNoLight : lobes && ray.a == 0.0f ? kNoLobe : denoise_packed(max(ray.rgb, 0.0f));
}
float ray_luma(float4 ray, bool lobes) {
    return ray.a < 0.0f || (lobes && ray.a == 0.0f) ? -1.0f : rt_perceived(rt_ycocg_luma(max(rt_finite(ray.rgb), 0.0f)));
}
void tile_read(uint2 group, uint flat, int2 size) {
    const float4 none = float4(0.0f, 0.0f, 0.0f, -1.0f);
    [loop] for (int e = int(flat); e < kTileSide * kTileSide; e += kTileGroup * kTileGroup) {
        const int3 at = int3(int2(group) * kTileGroup - 2 + int2(e % kTileSide, e / kTileSide), 0);
        const bool there = all(at.xy >= 0) && all(at.xy < size);
        const float4 guide = there ? g_guide.Load(at) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        float4 lamps = none, shine = none, bounce = none, mirror = none;
        bool steady = false;
        [branch] if (guide.a != 0.0f) {
            if ((g_pass.w & 1u) != 0u) {
                lamps = g_lamps.Load(at);
                shine = g_shine.Load(at);
            }
            if ((g_pass.w & 2u) != 0u) {
                bounce = g_bounce.Load(at);
            }
            if ((g_pass.w & 4u) != 0u) {
                mirror = g_mirror.Load(at);
                steady = rt_met_steady(g_hit_info.Load(at).z);
            }
        }
        s_slot[e] = rt_halves(guide.g, guide.b);
        s_facing[e] = guide.a != 0.0f ? f32tof16(guide.a) | (steady ? kSteady : 0u) : 0u;
        s_rays[e] = uint4(ray_word(lamps, false), ray_word(shine, false), ray_word(bounce, false), ray_word(mirror, true));
        s_lumas[e] = rt_halves4(float4(ray_luma(lamps, false), ray_luma(shine, false), ray_luma(bounce, false), ray_luma(mirror, true)));
    }
}
float tile_luma(int at, uint signal) {
    return f16tof32(s_lumas[at][signal >> 1u] >> (16u * (signal & 1u)));
}
bool tile_steady(int at, uint signal) {
    return signal == kMirror && (s_facing[at] & kSteady) != 0u;
}

// A signal at the group's pixel at `middle`: the pixel's word as it goes on. `own` the pixels of the 5 x 5 of its surface, `item` of its item, a bit each.
// `about`, of the lamps' light and the bounce where the pixel has no ray: rgb the sum of the 3 x 3 on its surface that have one, each held, a their count.
uint held_ray(uint signal, int middle, uint own, uint item, out float4 about) {
    const uint word = s_rays[middle][signal];
    const bool cast_ = word < kNoLobe;
    float2 first = float2(0.0f, 0.0f), square = first, count = first, top = first;  // of the rays of its surface, and of its item
    [loop] for (int k = 0; k < 25; ++k) {
        const float luma = tile_luma(middle + (k / 5 - 2) * kTileSide + k % 5 - 2, signal);
        const float2 counts = luma >= 0.0f ? float2(float(own >> uint(k) & 1u), float(item >> uint(k) & 1u)) : float2(0.0f, 0.0f);
        first += counts * luma;
        square += counts * luma * luma;
        count += counts;
        top = max(top, counts * luma);
    }
    const uint kind = count.x > 2.5f ? 0u : 1u;
    const uint those = kind == 0u ? own : item;
    const RtRays rays = rt_rays(first[kind], square[kind], count[kind]);
    about = float4(0.0f, 0.0f, 0.0f, 0.0f);
    uint held = word;
    // The sky's light on Low is all or nothing in each ray (rt_indirect_sky.hlsl): a dark ray alone among light ones is no thing of the scene, and the denoiser that
    // follows kept it as a black dot. There every pixel, with a ray or without, is given the mean of the rays about it.
    const bool sky = signal == kBounce && rt_part(kPartIndirect) == 1u;
    [branch] if (sky ? rays.count > 0.0f : cast_ ? !tile_steady(middle, signal) && rt_ray_kept(rays, top[kind]) < 1.0f : signal == kLamps || signal == kBounce) {
        float3 light = float3(0.0f, 0.0f, 0.0f);
        [loop] for (int n = 0; n < 25; ++n) {
            const int at = middle + (n / 5 - 2) * kTileSide + n % 5 - 2;
            const float luma = tile_luma(at, signal);
            if (luma < 0.0f || (those >> uint(n) & 1u) == 0u) {
                continue;
            }
            const float3 ray = denoise_light(s_rays[at][signal]);
            if (sky) {
                light += ray / rays.count;
                about += float4(ray, 1.0f);
                continue;
            }
            const float kept = rt_mirror_kept(rays, luma, tile_steady(at, signal));
            light += (n == 12 ? kept : 0.0f) * ray + ray * (rt_ray_given(rays, luma, kept) / rays.count);
            const bool beside = abs(n % 5 - 2) <= 1 && abs(n / 5 - 2) <= 1 && (own >> uint(n) & 1u) != 0u;
            about += beside ? float4(ray * kept, 1.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        held = cast_ || sky ? denoise_packed(light) : word;
    }
    return held;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_seen.GetDimensions(width, height);
    const bool live = surface_group(group.xy);
    [branch] if (live) {
        tile_read(group.xy, flat, int2(width, height));
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (live && id.x < width && id.y < height) {
        const int middle = (int(local.y) + 2) * kTileSide + int(local.x) + 2;
        uint4 held = uint4(kNoLight, kNoLight, kNoLight, kNoLight);
        uint seen = kNoLight;
        [branch] if (s_facing[middle] != 0u) {
            const uint facing = s_facing[middle] & 0xFFFFu;
            const float3 normal = rt_unpack_normal(f16tof32(facing));
            uint own = 0u, item = 0u;
            [loop] for (int k = 0; k < 25; ++k) {
                const int at = middle + (k / 5 - 2) * kTileSide + k % 5 - 2;
                const bool same = s_facing[at] != 0u && s_slot[at] == s_slot[middle];
                item |= same ? 1u << uint(k) : 0u;
                own |= same && rt_tile_faces(s_facing[at] & 0xFFFFu, facing, normal) ? 1u << uint(k) : 0u;
            }
            float4 lamps = float4(0.0f, 0.0f, 0.0f, 1.0f), bounce = float4(max(g_sky_light.rgb, 0.0f), 1.0f), none;
            [branch] if ((g_pass.w & 1u) != 0u) {
                held[kLamps] = held_ray(kLamps, middle, own, item, lamps);
                held[kShine] = held_ray(kShine, middle, own, item, none);
                lamps = held[kLamps] != kNoLight ? float4(denoise_light(held[kLamps]), 1.0f) : lamps;
            }
            [branch] if ((g_pass.w & 2u) != 0u) {
                held[kBounce] = held_ray(kBounce, middle, own, item, bounce);
                bounce = held[kBounce] != kNoLight ? float4(denoise_light(held[kBounce]), 1.0f) : bounce;
            }
            [branch] if ((g_pass.w & 4u) != 0u) {
                held[kMirror] = held_ray(kMirror, middle, own, item, none);
            }
            if ((g_pass.w & 3u) != 0u && lamps.a > 0.0f && bounce.a > 0.0f) {
                seen = denoise_packed(lamps.rgb / lamps.a + bounce.rgb / bounce.a);
            }
        }
        g_lamps_held[id.xy] = held[kLamps];
        g_shine_held[id.xy] = held[kShine];
        g_bounce_held[id.xy] = held[kBounce];
        g_mirror_held[id.xy] = held[kMirror];
        g_seen[id.xy] = seen;
    }
}
