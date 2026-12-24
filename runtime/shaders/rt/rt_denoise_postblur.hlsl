// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's last pass: what the blur's turning disc leaves. A pixel past what the 3 x 3 of its own surface holds is drawn to their
// median (perceived, so in the dark as in the light), softly: a mirror's own small bright image has neighbours like it, a speck has none. Then
// a third of this frame over what was shown at the same place in the frame before, held within the 3 x 3's spread: the grain of the disc's
// turns stands still, and nothing is dragged that this frame does not hold.
// DiffuseOut (rgb the light on the body, a the frames) and SpecularOut (rgb what its faces see, a how far off its image stands) are what the
// composite takes (rt_apply.hlsl, rt_reflect_out.hlsl); the next frame's rays read DiffuseOut where they meet what the screen showed.
#include "rt_denoise_common.hlsli"
#include "rt_denoise_tile.hlsli"

Texture2D<uint2> g_signals : register(t9);     // the two after the blur (rt_denoise_packed.hlsli)
Texture2D<float4> g_guide : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_move : register(t12);      // xy the image's move
Texture2D<uint2> g_told : register(t13);       // the frames behind the two, and which pixels showed the surface where it and its image stood
Texture2D<float2> g_hits : register(t14);      // y how far off the specular's image stands
Texture2D<float4> g_diffuse_before : register(t15);
Texture2D<float4> g_specular_before : register(t16);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse_out : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular_out : register(u1);

static const float kSteadyFrames = 3.0f;

// The median of nine by Paeth's network of nineteen exchanges.
void sort2(inout float a, inout float b) {
    const float least = min(a, b);
    b = max(a, b);
    a = least;
}
float median9(float v[9]) {
    sort2(v[1], v[2]); sort2(v[4], v[5]); sort2(v[7], v[8]);
    sort2(v[0], v[1]); sort2(v[3], v[4]); sort2(v[6], v[7]);
    sort2(v[1], v[2]); sort2(v[4], v[5]); sort2(v[7], v[8]);
    v[3] = max(v[0], v[3]); v[5] = min(v[5], v[8]); sort2(v[4], v[7]);
    v[6] = max(v[3], v[6]); v[4] = max(v[1], v[4]); v[2] = min(v[2], v[5]);
    v[4] = min(v[4], v[7]); sort2(v[4], v[2]); v[4] = max(v[6], v[4]);
    return min(v[4], v[2]);
}

// The four of the frame before about a place on the pixel's surface, their mean. `taken`: rt_footprint's.
bool shown_at(Texture2D<float4> image, float2 centre, uint taken, out float3 light) {
    const float2 at = centre - 0.5f, corner = floor(at), part = at - corner;
    light = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    [unroll] for (int tap = 0; tap < 4; ++tap) {
        if ((taken >> uint(tap) & 1u) != 0u) {
            const int2 offset = int2(tap & 1, tap >> 1);
            const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
            light += image.Load(int3(int2(corner) + offset, 0)).rgb * w;
            weight += w;
        }
    }
    light /= max(weight, 1e-6f);
    return weight > 0.5f;
}

// One signal: its speck drawn in, then steadied. `keep` how much of what was shown may stay.
float3 settled(float3 own, float3 near[9], float3 shown, float keep) {
    float lumas[9];
    float first = 0.0f, square = 0.0f;  // of the perceived lumas
    float3 about = float3(0.0f, 0.0f, 0.0f), squares = about;
    [unroll] for (uint k = 0u; k < 9u; ++k) {
        lumas[k] = rt_perceived(rt_ycocg_luma(near[k]));
        about += near[k];
        squares += near[k] * near[k];
        first += lumas[k];
        square += lumas[k] * lumas[k];
    }
    const float middle = median9(lumas), has = rt_perceived(rt_ycocg_luma(own));
    // The others' spread: the pixel's own share of it taken out, or a speck would make its own room.
    const float rest = (first - has) / 8.0f, others = sqrt(max((square - has * has) / 8.0f - rest * rest, 0.0f));
    const float room = 2.0f * others + 0.06f * middle + 1e-3f;
    float3 light = own;
    if (abs(has - middle) > room) {
        const float aim = middle + clamp(has - middle, -room, room);
        const float3 hue = has > middle ? own : about / 9.0f;
        light = hue * ((exp2(aim) - 1.0f) / max(rt_ycocg_luma(hue), 1e-6f));
    }
    if (keep > 0.0f) {
        // As light, not perceived: there the few bright of the nine stand nearer to the rest, and what was shown was drawn to the dark side.
        const float3 mean = about / 9.0f, wide = 1.25f * sqrt(max(squares / 9.0f - mean * mean, 0.0f)) + 0.01f * mean + 5e-4f;
        light = lerp(light, clamp(shown, mean - wide, mean + wide), keep);
    }
    return light;
}

// A pixel of a surface.
void settle_pixel(uint2 id, int middle, int2 size) {
    const int2 pixel = int2(id);
    const int3 here = int3(pixel, 0);
    const float3 diffuse = denoise_light(s_light[middle].x), specular = denoise_light(s_light[middle].y), normal = rt_unpack_normal(f16tof32(s_facing[middle]));
    const uint2 told = g_told.Load(here);
    const float2 frames = told_frames(told);
    float3 near_d[9], near_s[9], others_d = float3(0.0f, 0.0f, 0.0f), others_s = others_d;
    bool there[9];
    float others = 0.0f;
    [unroll] for (int k = 0; k < 9; ++k) {
        const int at = middle + (k / 3 - 1) * kTileSide + k % 3 - 1;
        const bool own = k == 4 || !tile_same(middle, normal, at);
        near_d[k] = own ? diffuse : denoise_light(s_light[at].x);
        near_s[k] = own ? specular : denoise_light(s_light[at].y);
        there[k] = !own;
        if (!own) {
            others_d += near_d[k];
            others_s += near_s[k];
            others += 1.0f;
        }
    }
    // Where a neighbour is another surface the mean of those that are its own stands in: as copies of the pixel a speck beside an edge was its
    // own neighbour, and passed.
    [branch] if (others > 0.5f && others < 7.5f) {
        [unroll] for (int fill = 0; fill < 9; ++fill) {
            if (fill != 4 && !there[fill]) {
                near_d[fill] = others_d / others;
                near_s[fill] = others_s / others;
            }
        }
    }
    // Where the surface and the image stood in the frame before, by the pixels the pass over time found to show them (none where there is no frame before).
    float3 shown_d, shown_s;
    const float2 centre = float2(pixel) + 0.5f;
    const float most = 1.0f - 1.0f / rt_lasts(kSteadyFrames, rt_history_scale());
    const bool stood = shown_at(g_diffuse_before, centre + g_motion.Load(here).xy, told_stood(told), shown_d);
    const bool seen = shown_at(g_specular_before, centre + g_move.Load(here).xy, told_seen(told), shown_s);
    // One frame behind it is half of what may stay, not none: a mirror whose image slides holds one, and its picture was there the frame before.
    const float2 keep = min(most, 1.0f - 1.0f / (frames + 1.0f));
    g_diffuse_out[id] = rt_finite(float4(settled(diffuse, near_d, shown_d, stood ? keep.x : 0.0f), frames.x));
    g_specular_out[id] = rt_finite(float4(settled(specular, near_s, shown_s, seen ? keep.y : 0.0f), g_hits.Load(here).y));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_diffuse_out.GetDimensions(width, height);
    tile_read(group.xy, flat, int2(width, height), g_guide, g_signals);
    GroupMemoryBarrierWithGroupSync();
    if (id.x < width && id.y < height) {
        const int middle = tile_at(local.xy);
        if (s_facing[middle] != 0u) {
            settle_pixel(id.xy, middle, int2(width, height));
        } else {
            g_diffuse_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            g_specular_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
    }
}
