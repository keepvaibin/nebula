// SPDX-License-Identifier: GPL-3.0-only
// What the traced light changes in the frame's own picture: a factor a pixel the renderer multiplies the scene's colour
// by (its multiply blend over the scene, the occlusion's way), so the game's materials, painted light and colours stay
// the game's and the tracer adds what a raster cannot know. Today the sun: the light a surface takes is the lighting
// sky's and the sun's on a face square to it (g_sky_light, g_sun_light) by its facing; the factor is that light with the
// sun's traced visibility (the sun filter's V) and the sky's by its near field's openness (O) over it without, so a
// pixel in full sun and open sky keeps its colour, one in a traced shadow the sky's share, a contact under a foot less.
// A pixel with no surface the tracer named keeps 1.
// On a frame with the game's lamps (rt_lights.hlsl), also what they add: their light D, a share of the surface's
// colour, on that colour (S.base): the renderer adds it after the multiply (out = scene x factor + base x D).
// Under the player, the landing cue: the game's drop shadow under him (drawn by the raster no more) as a soft disc of
// shade along his drop, so where he will land shows as it does in the game.
#include "rt_common.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_sun_v : register(t11);     // rgb V filtered (rt_sun_blur's last step)
Texture2D<float4> g_material : register(t12);
Texture2D<float2> g_near : register(t13);      // x V_near over time (rt_near_time.hlsl); bound where g_pass.w bit 0
Texture2D<float4> g_lamps : register(t14);     // rgb D, the lamps' light filtered (rt_lights_space.hlsl's last step); bit 1
Texture2D<float4> g_base : register(t15);      // S.base: rgb the surface's colour under full light; bit 1
RT_FORMAT(rgba16f) RWTexture2D<float4> g_factor : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_added : register(u1);  // bit 1: rgb what the lamps add, base x D

// How much of the light the landing cue takes at its middle.
static const float kLandingCue = 0.30f;

// The landing cue (g_more.z bit 13; its line in g_pass_value, core::RtFrameInput::cue): on a face looking up against the
// drop, from above the feet to the drop's end, a disc as wide as the body, its edge widening with the fall as the drop
// light's (g_stage.w) and its shade fading toward the end. 1: no cue there.
float landing_cue(int2 pixel, float3 normal) {
    const float3 place = place_at(pixel);
    const float4 feet = g_pass_value[0], way = g_pass_value[1];
    const float start = g_pass_value[2].x;
    const float3 off = place - feet.xyz;
    const float along = dot(off, way.xyz);
    if (place.z == 0.0f || along <= start || along > way.w || dot(normal, way.xyz) >= 0.0f) {
        return 1.0f;
    }
    const float height = along - start;
    const float aside = length(off - along * way.xyz);
    const float wide = max(height * g_stage.w, 1.0f);
    const float under = 1.0f - smoothstep(feet.w - wide, feet.w + wide, aside);
    const float fade = 1.0f - saturate(height / max(way.w - start, 1.0f));
    return lerp(1.0f, 1.0f - under * fade, kLandingCue);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_factor.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 pixel = int3(id.xy, 0);
    const float4 guide = g_guide.Load(pixel);
    if (guide.a == 0.0f) {
        g_factor[id.xy] = float4(1.0f, 1.0f, 1.0f, 1.0f);
        if ((g_pass.w & 2u) != 0u) {
            g_added[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        return;
    }
    const float3 smooth_ = rt_unoct(g_normals.Load(pixel).rg);
    const uint flags = uint(g_material.Load(pixel).b * 255.0f + 0.5f);
    const float turned = dot(smooth_, g_sun.xyz);
    // A sheet drawn from both sides takes the sun on either (rt_sun.hlsl's facing).
    const float facing = saturate((flags & kSurfaceTwoSided) != 0u ? abs(turned) : turned);
    const float3 v = saturate(g_sun_v.Load(pixel).rgb);
    // The sky's light by how open the surface is to it near by (O: a foot's contact, a corner; 1 in the reference).
    const float open_ = (g_pass.w & 1u) != 0u ? saturate(g_near.Load(pixel).x) : 1.0f;
    const float3 sky = max(g_sky_light.rgb, 0.0f), sun = max(g_sun_light.rgb, 0.0f) * facing;
    const float3 whole = sky + sun;
    const float3 lit = step(1e-5f, whole);  // a channel with no light at all keeps 1
    // The raster clamps its channel at 1 (GX: ambient + key x facing, saturated): a face lit past white keeps white
    // until the traced light takes it under 1.
    // No sun traced (a stage without one): the scene keeps its own light; the lamps still add theirs.
    float3 factor = (g_more.z & 1u) == 0u ? float3(1.0f, 1.0f, 1.0f)
                                          : lit * min(sky * open_ + sun * v, 1.0f) / max(min(whole, 1.0f), 1e-5f) + (1.0f - lit);
    if ((g_more.z & 8192u) != 0u) {
        const float cue = landing_cue(pixel.xy, smooth_);
        rt_count_sum(33u, cue < 1.0f ? 1u : 0u);  // pixels under the landing cue
        factor *= cue;
    }
    rt_count_sum(32u, dot(factor, float3(0.2126f, 0.7152f, 0.0722f)) < 0.98f ? 1u : 0u);  // pixels the traced sun darkens
    g_factor[id.xy] = float4(saturate(factor), 1.0f);
    if ((g_pass.w & 2u) != 0u) {
        // The lamps' light, a share of the surface's colour (emitter_light), on that colour: added over the scene's.
        const float3 d = max(g_lamps.Load(pixel).rgb, 0.0f);
        g_added[id.xy] = float4(g_base.Load(pixel).rgb * d, 0.0f);
    }
}
