// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The light volume's froxels (core/rt_walk.h kRtFroxels): 96 x 54 across the scene's viewport, 48 slices in depth at
// z = kAirNear (kAirFar / kAirNear)^(k / 48), z the distance along the view's axis. rt_volume.hlsl fills them,
// rt_scatter.hlsl integrates the air front to back, and the apply and the clear layer read that integral at their own
// depth (rt_air_seen): rgb the light the air in front scatters toward the eye, in light units; a what it lets through.
#ifndef NEBULA_RT_AIR_HLSLI
#define NEBULA_RT_AIR_HLSLI

static const uint3 kAirCells = uint3(96u, 54u, 48u);
static const float kAirNear = 50.0f, kAirFar = 20000.0f;

float air_slice_depth(float k) {
    return kAirNear * pow(kAirFar / kAirNear, k / float(kAirCells.z));
}

float air_depth_slice(float depth) {
    return log(max(depth, 1.0f) / kAirNear) / log(kAirFar / kAirNear) * float(kAirCells.z);
}

// The air in front of a point `depth` units along the view's axis at `pixel` (the scene's pixels, g_viewport): the
// integral trilinearly between the froxels' centres. The slice integral is kept at each slice's middle, so a depth
// nearer than the first middle blends from no air at all (rgb 0, a 1) at the eye.
float4 rt_air_seen(Texture3D<float4> scatter, SamplerState linear_, float2 pixel, float depth) {
    const float2 across = clamp((pixel - g_viewport.xy) / g_viewport.zw, 0.0f, 1.0f);
    const float slice = air_depth_slice(depth) - 0.5f;
    if (slice <= 0.0f) {
        const float4 first = scatter.SampleLevel(linear_, float3(across, 0.5f / float(kAirCells.z)), 0.0f);
        const float share = saturate(depth / max(air_slice_depth(0.5f), 1.0f));
        return lerp(float4(0.0f, 0.0f, 0.0f, 1.0f), first, share);
    }
    // Inside the volume's texel centres on every axis, so the sampler never wraps.
    const float3 inner = float3(clamp(across, 0.5f / float2(kAirCells.xy), 1.0f - 0.5f / float2(kAirCells.xy)),
                                (min(slice, float(kAirCells.z) - 1.0f) + 0.5f) / float(kAirCells.z));
    return scatter.SampleLevel(linear_, inner, 0.0f);
}

// The medium on the eye's way to what a pixel shows, `way` units off along the ray (`air`: rt_air_seen's at its depth,
// `traced` whether the integral ran). In air the integral's light over what it lets through. With the camera under
// water (g_more.z bit 12) the water: what it lets through of the picture by colour (rt_water_view: red taken first,
// Beer-Lambert over the way) and the light it scatters toward the eye, the integral's (the stage's light and every
// lamp in it: rt_scatter.hlsl), else its own over the way with the stage's whole light (rt_water_scattered; no
// volume on Low). Under water the raster's water draws are left out (the clear layer's), so this is all of its look.
float3 rt_eye_medium(float3 colour, float4 air, bool traced, float3 at) {
    const float way = length(at);
    if ((g_more.z & 4096u) != 0u) {
        const float3 near_ = colour * rt_water_view(way) + (traced ? max(air.rgb, 0.0f) : rt_under_scattered(way, float3(1.0f, 1.0f, 1.0f)));
        // Past a swimmer's sight the water's own light (rt_under_far), as far as the stage's light comes down to the water on the way: the light the
        // integral found over what its share of the water gives in the open (a cave's far water stays dark).
        const float3 weight = float3(0.2126f, 0.7152f, 0.0722f);
        const float open_ = dot(rt_water_body() * g_sky_light.rgb, weight) * kUnderBackscatter * (1.0f - saturate(air.a));
        const float lit = traced ? saturate(dot(max(air.rgb, 0.0f), weight) / max(open_, 1e-6f)) : 1.0f;
        return lerp(rt_under_far(float3(1.0f, 1.0f, 1.0f), at / max(way, 1e-3f)) * lit, near_, rt_under_sight(way));
    }
    return traced ? colour * saturate(air.a) + max(air.rgb, 0.0f) : colour;
}

#endif
