// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The path-traced reference's means (rt_reference.hlsl, --diagnostics rt-paths) as the images the real-time passes
// leave for the composite, in their own encodings, so the reference picture is the real-time composite (rt_reflect_out,
// rt_apply's lit form) over the truth of each signal and differs from a preset's by its estimates alone:
//   SunOut       rgb V, the sun's visibility (rt_sun_blur's last step's), 1 where no surface is;
//   DiffuseOut   rgb D + I, every local light shadowed with the sky and bounce light, the open sky where no surface is;
//   SpecularOut  rgb the radiance the pixel's lobe sees; where it has none, I (rt_denoise_postblur.hlsl's two).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"

Texture2D<float4> g_v : register(t9);       // rgb V, a the samples
Texture2D<float4> g_d : register(t10);      // rgb D
Texture2D<float4> g_i : register(t11);      // rgb I, a 1 where a surface is
Texture2D<float4> g_r : register(t12);      // rgb R, a 1 where the pixel mirrors
Texture2D<float4> g_guide : register(t13);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_sun_out : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular : register(u2);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_sun_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 here = int3(id.xy, 0);
    const float4 i = g_i.Load(here);
    if (g_guide.Load(here).a == 0.0f || i.a == 0.0f) {
        g_sun_out[id.xy] = float4(1.0f, 1.0f, 1.0f, 1.0f);
        g_diffuse[id.xy] = rt_finite(float4(g_sky_light.rgb, 1.0f));
        g_specular[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const float4 r = g_r.Load(here);
    g_sun_out[id.xy] = rt_finite(float4(saturate(g_v.Load(here).rgb), 1.0f));
    g_diffuse[id.xy] = rt_finite(float4(max(g_d.Load(here).rgb, 0.0f) + max(i.rgb, 0.0f), 1.0f));
    g_specular[id.xy] = rt_finite(float4(max(r.a > 0.0f ? r.rgb : i.rgb, 0.0f), 1.0f));
}
