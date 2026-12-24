// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The scene's picture into light and back, around a denoiser that takes light (DLSS Ray Reconstruction, which denoises and
// upscales linear HDR alone: Streamline's DLSS-RR guide). The scene's target holds one encoding (rt_tone.hlsli), the traced
// picture's and the raster's: all of it becomes light at once here, right before the denoiser, and its answer takes that
// encoding once, right after. The picture without the denoiser goes through no pass of these and shows the same.
// Light goes through in Rec.2020 (display_transform.hlsli), as the albedo guides do (rt_rr_guides.hlsl). A denoiser that asks
// for Rec.709 (rt_denoiser.h GuideForm) gets both so; a colour outside it is brought in, and taken out again of the answer (rt_light_wide.hlsli).
// g_pass.x: 0 the target to light (u0), 1 the light to the output target (u7). g_pass.y: bit 0 the targets hold the wide
// encoding (HDR output), else the display's; bit 1 the clear layer's picture is bound (t10); bit 2 the light is in Rec.709;
// bit 3 the guides' diffuse albedo is bound (u1); bit 4 the light before what is drawn over the traced picture is asked for (u2).
// g_pass.zw: the part drawn, in pixels from the corner.
// What the raster's effects add ends at the display's white, as in the display's own target: a blue glow over a blue sky, 1.1
// in the blue, took a red of 137 of 255 for its 66 on the way through light. The tracer's own light keeps what it has past
// white (t9 what it put in the picture, t10 the clear layer's over it): its noise averages to its own colour only so
// (display_transform.hlsli). The wide target has no white to end at: what is added stays, as without the denoiser
// (rt_light_wide.hlsli).
// The sky, and a surface that shows itself, is a finished picture with no noise in it: stars, bolts, haze. Given as white, the
// denoiser took its fine detail for noise and smoothed it over whole regions of a sky. So its albedo is the picture itself, brought
// under 1, as NVIDIA's own sample does for its sky (nvpro-samples/vk_denoise_dlssrr, "Sky"): made here, where all that is drawn over
// it is in. The guides pass marks those pixels (rt_rr_guides.hlsl, an alpha of 0).
// What is drawn over the traced picture (sparks, glows) is no light its surface sends back: over a black wall, an albedo of 0, the
// denoiser took a whole shower of sparks for noise. So there the picture less the traced one is in the albedo too, brought under 1 by it. There
// alone (rt_laid_share): over a ground that sends light back it is not needed, and glitter changed the albedo of ground that stood still. Less
// the traced one in the target's own encoding, where the raster adds. The difference of the two lights holds the traced one's noise, and the
// denoiser kept that as the surface's own detail: grit round every lamp in a turn.
// And the light without it goes along (u2), DLSS-RR's Color Before Transparency, which tells it what is a spark and what the ground under it: the very
// same half floats as the light wherever nothing is laid over, and where what lies under it is not the traced picture's (the sky behind a glass).
// Dispatched around the upscaler (core/rt_walk.h RtWalk::light_to_denoiser, light_to_scene).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "../pbr/display_transform.hlsli"
#include "rt_light_wide.hlsli"

Texture2D<float4> g_from : register(t5);
Texture2D<float4> g_added : register(t9);   // to light: the traced picture (rt_apply.hlsl), 0 where the scene's colour stayed
Texture2D<float4> g_clear : register(t10);  // to light: the clear layer's, laid over it by its alpha; g_pass.y bit 1
RT_FORMAT(rgba16f) RWTexture2D<float4> g_light : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_albedo : register(u1);  // to light: the guides' diffuse albedo, a 0 where the picture is its own; g_pass.y bit 3
RT_FORMAT(rgba16f) RWTexture2D<float4> g_light_before : register(u2);  // to light: g_light without what is drawn over; g_pass.y bit 4
RT_FORMAT(unknown) RWTexture2D<float4> g_shown : register(u7);  // the scene's output target, ten bits or half floats

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_pass.z || id.y >= g_pass.w) {
        return;
    }
    float3 c = g_from.Load(int3(id.xy, 0)).rgb;
    const bool wide = (g_pass.y & 1u) != 0u;
    const bool rec709 = (g_pass.y & 4u) != 0u;
    if (g_pass.x == 0u) {
        float3 traced = g_added.Load(int3(id.xy, 0)).rgb;
        if ((g_pass.y & 2u) != 0u) {
            const float4 clear = g_clear.Load(int3(id.xy, 0));
            traced = lerp(traced, clear.rgb, saturate(clear.a));
        }
        if (!wide) {
            c = min(c, max(traced, 1.0f));
        }
        const float3 light = wide ? rt_wide_to_light(c) : pbr_scene_2020(c, 1.0f);
        const float4 given = rt_finite(float4(rec709 ? rt_light_given(light) : light, 1.0f));
        g_light[id.xy] = given;
        const float3 drawn = g_from.Load(int3(id.xy, 0)).rgb;
        float mark = 1.0f;  // whose picture it is (rt_rr_guides.hlsl): 0 its own, up to 1 the tracer's by how much its surface sends back, 2 the clear layer's alone
        [branch] if ((g_pass.y & 8u) != 0u) {
            mark = g_albedo[id.xy].a;
            if (mark == 0.0f) {
                g_albedo[id.xy] = float4(given.rgb / (1.0f + max(given.r, max(given.g, given.b))), 1.0f);
            } else {
                // The target's own steps are no light laid over: a 4096th is let go.
                const float3 over = max(drawn - traced, 0.0f);
                const float3 glow = wide ? rt_wide_to_light(over) : pbr_scene_2020(min(over, 1.0f), 1.0f);
                const float3 laid = max((rec709 ? rt_light_given(glow) : glow) - 1.0f / 4096.0f, 0.0f) * rt_laid_share(mark);
                g_albedo[id.xy] = rt_finite(float4((g_albedo[id.xy].rgb + laid) / (1.0f + max(laid.r, max(laid.g, laid.b))), 1.0f));
            }
        }
        [branch] if ((g_pass.y & 16u) != 0u) {
            // Smoke darkens, a glow lightens. A step of the target's own is neither.
            const bool over = mark > 0.0f && mark <= 1.0f && any(abs(drawn - traced) > (1.0f + max(traced, 0.0f)) / 256.0f);
            const float3 under = wide ? rt_wide_to_light(traced) : pbr_scene_2020(traced, 1.0f);
            g_light_before[id.xy] = over ? rt_finite(float4(rec709 ? rt_light_given(under) : under, 1.0f)) : given;
        }
        return;
    }
    const float3 light = rec709 ? rt_light_answered(c) : max(c, 0.0f);
    const float3 shown = wide ? rt_light_to_wide(light) : pbr_encode_sdr(pbr_display_2020(light, 1.0f));
    g_shown[id.xy] = rt_finite(float4(shown, 1.0f));
}
