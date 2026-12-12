// SPDX-License-Identifier: GPL-3.0-only
// The sky and bounce light from half to full resolution: each pixel takes the four nearest
// half-res values (the filter's last step: rgb in r, g, b), weighed by where they lie and by how surely they are its
// own surface: the same object, the same distance, facing the same way (joint bilateral upsampling, Kopf et al.
// 2007), so I stays inside the edges the picture has. Where none of the four is its surface, any of them by where they
// lie (bilinear over the taps that hold a surface).
// I in light units (irradiance / pi: what a white Lambert surface shows), as the gather wrote it: what the compose
// step, the reflections' fallback and the second layer read. Where the near field ran (High; g_pass_value[0].z 1),
// I_far * V_near + the near light, both over three by three pixels of the same object at the same depth
// (rt_near_time.hlsl): the contact occlusion the half-size gather misses, and the light the near things send in its
// place (a wall's colour on the floor by it).
// Pass constants: g_pass_value[0].z 1: the near field ran.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"

Texture2D<float4> g_half : register(t9);         // the filtered I (half res)
Texture2D<float4> g_half_guide : register(t10);  // its receivers' guide (half res)
Texture2D<float4> g_guide : register(t11);       // the pixel's own
Texture2D<float2> g_near : register(t12);        // V_near over time (rt_near_time.hlsl), x
Texture2D<float4> g_near_light : register(t13);  // the near light over time (rt_near_time.hlsl), rgb
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

// V_near (x) and the near light (yzw) over three by three pixels of the pixel's object at its depth.
float4 near_seen(int2 pixel, float4 guide, uint width, uint height) {
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const int2 at = clamp(pixel + int2(x, y), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            if (rt_same_surface_now(guide, near) && abs(near.r - guide.r) < 0.02f * guide.r + 1.0f) {
                const float w = (x == 0 ? 2.0f : 1.0f) * (y == 0 ? 2.0f : 1.0f);  // the 1 2 1 tent
                sum += float4(g_near.Load(int3(at, 0)).x, g_near_light.Load(int3(at, 0)).rgb) * w;
                weight += w;
            }
        }
    }
    return weight > 0.0f ? sum / weight : float4(1.0f, 0.0f, 0.0f, 0.0f);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height, half_width, half_height;
    g_out.GetDimensions(width, height);
    g_half.GetDimensions(half_width, half_height);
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
        const float facing = pow(saturate(dot(normal, rt_unpack_normal(near.a))), 8.0f);
        const float w = place * same_object * depth * facing;
        sum += value * w;
        weight += w;
    }
    float3 light = weight > 1e-4f ? sum / weight : any_weight > 0.0f ? any_sum / any_weight : g_sky_light.rgb;
    light = max(light, 0.0f);
    if (g_pass_value[0].z > 0.5f) {
        const float4 near = near_seen(int2(id.xy), guide, width, height);
        light = light * saturate(near.x) + max(near.yzw, 0.0f);  // I_far * V_near + the near light
    }
    g_out[id.xy] = rt_finite(float4(light, 1.0f));
}
