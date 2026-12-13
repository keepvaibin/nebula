// SPDX-License-Identifier: GPL-3.0-only
// The sky behind everything, in scene-linear light: the stage's HDR cube with its sun, moons and planets. The stars come
// after it (sky_stars.hlsl). The light on the ground, the shadows, the flare and the disc drawn here read the same
// `toward` of the stage's one celestial record.
//
// Two programs: `main` fills what the view shows behind its last surface; `picture` draws the six faces about the eye
// that the tracer's rays read (rt/rt_sky.hlsli). The sun's disc is not in the picture: a ray that reaches it takes its
// light from the highlight, once.
#include "sky_frame.hlsli"

TextureCube<float4> cube_ : register(t0);
Texture2D<float> depth_ : register(t1);
SamplerState linear_ : register(s0);
PBR_RGBA16F RWTexture2D<float4> scene_ : register(u0);

// The cube's level for the radians a pixel covers: one texel a pixel, so that nothing in it flickers where it is small.
float3 sky_cube(SkyLook look) {
    uint width, height, levels;
    cube_.GetDimensions(0u, width, height, levels);
    const float level = clamp(log2(max(look.pixel * float(width) * (2.0f / kPbrPi), 1e-6f)), 0.0f, float(levels - 1u));
    return cube_.SampleLevel(linear_, look.in_sky, level).rgb * frame_.sky_scale;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size) && depth_.Load(int3(id.xy, 0)) == frame_.far_depth) {
        const SkyLook look = sky_view_look(id.xy);
        // A body hides the sky behind it.
        const float4 bodies = sky_bodies(look);
        const float3 light = sky_cube(look) * saturate(1.0f - bodies.a) + bodies.rgb;
        scene_[id.xy] = float4(min(light, 65000.0f), 1.0f);
    }
}

[numthreads(8, 8, 1)]
void picture(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size)) {
        scene_[id.xy] = float4(min(sky_cube(sky_picture_look(id.xy)), 65000.0f), 1.0f);
    }
}
