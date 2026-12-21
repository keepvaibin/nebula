// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The sky and bounce light from half to full resolution: each pixel takes the four nearest
// half-res values (the filter's last step: rgb in r, g, b), weighed by where they lie and by how surely they are its
// own surface: the same object, the same distance, facing the same way (joint bilateral upsampling, Kopf et al.
// 2007), so I stays inside the edges the picture has. Where none of the four is its surface, any of them by where they
// lie (bilinear over the taps that hold a surface).
// I in light units (irradiance / pi: what a white Lambert surface shows), as the gather wrote it: what the compose
// step, the reflections' fallback and the second layer read. Where the near field ran (High; g_pass_value[0].z 1),
// I_far * V_near + the near light, both over five by five pixels of the same object at the same depth (the 1 4 6 4 1 binomial: the
// three by three's tent left Medium's checkerboard of near rays as a grain of two pixels)
// (rt_near_time.hlsl): the contact occlusion the half-size gather misses, and the light the near things send in its
// place (a wall's colour on the floor by it).
// Pass constants: g_pass_value[0].z 1: the near field ran.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_tile.hlsli"

Texture2D<float4> g_half : register(t9);         // the filtered I (half res)
Texture2D<float4> g_half_guide : register(t10);  // its receivers' guide (half res)
Texture2D<float4> g_guide : register(t11);       // the pixel's own
Texture2D<float2> g_near : register(t12);        // V_near over time (rt_near_time.hlsl), x
Texture2D<float4> g_near_light : register(t13);  // the near light over time (rt_near_time.hlsl), rgb
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

// The near field's five by five about each pixel from the group's tile: its 16 x 16 pixels and two around (20 x 20, clamped at the
// picture's edge), packed as the images hold them (16 bytes a pixel), only where the near field found a thing about the group (s_near:
// all open and no near light is 1 and 0 whatever the taps' weights).
static const int kGroupSide = 16, kGroupThreads = kGroupSide * kGroupSide;  // (the walk's dispatch: RtGrid::Tiles)
static const int kTile = kGroupSide + 4;
groupshared uint2 s_guide[kTile * kTile];  // its distance and the object's slot, its packed normal (0 where no surface)
groupshared uint2 s_seen[kTile * kTile];   // V_near, the near light
groupshared uint s_near;

// V_near (x) and the near light (yzw) over five by five pixels of the pixel's object at its depth, each by how nearly it faces the
// same way (the eighth power, as the far field's below: 0 across a wall's 90-degree corner, 0.06 across a 45-degree bevel). Held to
// the same facing within 16 degrees, a curved glove or finger, its pixels 16 to 28 degrees apart, took its own pixel's near light
// alone, and the bounce off Mario's blue overalls and red sleeves stood on it as specks (the owner, 12-21: 17 a frame on him at
// the game's camera, 13 now).
float4 near_seen(int here, float4 guide, float3 normal) {
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    static const float kBinomial[3] = {6.0f, 4.0f, 1.0f};
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            const int e = here + y * kTile + x;
            const float4 near = rt_whole4(s_guide[e]);
            if (near.a != 0.0f && near.g == guide.g && near.b == guide.b && abs(near.r - guide.r) < 0.02f * guide.r + 1.0f) {
                float facing = near.a == guide.a ? 1.0f : saturate(dot(rt_unpack_normal(near.a), normal));
                facing *= facing;
                facing *= facing;
                facing *= facing;  // the eighth power
                const float w = kBinomial[abs(x)] * kBinomial[abs(y)] * facing;
                sum += rt_whole4(s_seen[e]) * w;
                weight += w;
            }
        }
    }
    return weight > 0.0f ? sum / weight : float4(1.0f, 0.0f, 0.0f, 0.0f);
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height, half_width, half_height;
    g_out.GetDimensions(width, height);
    g_half.GetDimensions(half_width, half_height);
    if (flat == 0u) {
        s_near = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (g_pass_value[0].z > 0.5f) {
        const int2 origin = int2(group.xy) * kGroupSide - 2;
        for (int e = int(flat); e < kTile * kTile; e += kGroupThreads) {
            const int2 at = clamp(origin + int2(e % kTile, e / kTile), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            const float4 seen = float4(g_near.Load(int3(at, 0)).x, g_near_light.Load(int3(at, 0)).rgb);
            s_guide[e] = rt_halves4(near);
            s_seen[e] = rt_halves4(seen);
            if (near.a != 0.0f && any(seen != float4(1.0f, 0.0f, 0.0f, 0.0f))) {
                s_near = 1u;  // any writer: the same value
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (id.x >= width || id.y >= height) {
        return;
    }
    const float4 guide = g_guide.Load(int3(id.xy, 0));
    if (guide.a == 0.0f) {
        g_out[id.xy] = rt_finite(float4(g_sky_light.rgb, 1.0f));
        return;
    }
    const float3 normal = rt_unpack_normal(guide.a);
    // The pixel's middle in half-res pixels, less the half a tap's middle stands at.
    const float2 at = (float2(id.xy) + 0.5f) * 0.5f - 0.5f;
    const float2 corner = floor(at);
    const float2 part = at - corner;
    float3 sum = float3(0.0f, 0.0f, 0.0f), any_sum = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f, any_weight = 0.0f;
    for (int tap = 0; tap < 4; ++tap) {
        const int2 offset = int2(tap & 1, tap >> 1);
        const int2 from = clamp(int2(corner) + offset, int2(0, 0), int2(half_width, half_height) - 1);
        const float4 near = g_half_guide.Load(int3(from, 0));
        if (near.a == 0.0f) {
            continue;
        }
        const float place = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y) + 1e-3f;
        const float3 value = g_half.Load(int3(from, 0)).rgb;
        any_sum += value * place;
        any_weight += place;
        const float same_object = near.g == guide.g && near.b == guide.b ? 1.0f : 0.05f;
        const float depth = exp(-abs(near.r - guide.r) / (0.01f * guide.r + 0.5f));
        float facing = saturate(dot(normal, rt_unpack_normal(near.a)));
        facing *= facing;
        facing *= facing;
        facing *= facing;  // the eighth power
        const float w = place * same_object * depth * facing;
        sum += value * w;
        weight += w;
    }
    float3 light = weight > 1e-4f ? sum / weight : any_weight > 0.0f ? any_sum / any_weight : g_sky_light.rgb;
    light = max(light, 0.0f);
    if (s_near != 0u) {
        const float4 near = near_seen((int(local.y) + 2) * kTile + int(local.x) + 2, guide, normal);
        light = light * saturate(near.x) + max(near.yzw, 0.0f);  // I_far * V_near + the near light
    }
    g_out[id.xy] = rt_finite(float4(light, 1.0f));
}
