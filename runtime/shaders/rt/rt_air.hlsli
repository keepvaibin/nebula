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

static const float kUnderNear = 0.45f;  // of the water's hue and light over what stands near (rt_eye_medium)
// The sun's beams under water: the waves overhead gather its light into bundles that stand along its way down, and a look crosses them at a few
// ways off its own line to the sun (kBeamOff units; a bundle kBeamWide of that wide). What they add to the water's light along `way` units of
// `look` and take from it, as a share of rt_under_far, none on balance. By the place in the water, so they stand still as the eye swims past.
static const uint kBeams = 4u;
static const float kBeamOff[kBeams] = {420.0f, 1100.0f, 2700.0f, 6500.0f};
static const float kBeamWide = 0.26f, kBeamStrength = 1.1f, kBeamMean = 0.39f;
static const float kBeamDriftTime = 240.0f, kBeamDrift = 1700.0f;  // seconds round, units out, two fields against each other: 45 units a second
float beam_noise(float2 p) {
    const float2 cell = floor(p);
    float2 f = p - cell;
    f = f * f * (3.0f - 2.0f * f);
    const int2 c = int2(cell);
    float corner[4];
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        uint h = uint(c.x + int(k & 1u)) * 0x8DA6B343u ^ uint(c.y + int(k >> 1u)) * 0xD8163841u;
        h ^= h >> 15u;
        h *= 0x2C1B3C6Du;
        h ^= h >> 12u;
        corner[k] = float(h & 0xFFFFu) / 65535.0f;
    }
    return lerp(lerp(corner[0], corner[1], f.x), lerp(corner[2], corner[3], f.x), f.y);
}
float under_beams(float3 look, float way) {
    const float3 sun = rt_sun_axis();
    const float toward = dot(look, sun);
    const float off = sqrt(max(1.0f - toward * toward, 0.0f));
    if (!rt_sun_traced() || off < 1e-3f) {
        return 0.0f;
    }
    const float3 axis = rt_world_dir(sun), side = normalize(abs(axis.y) < 0.9f ? cross(axis, float3(0.0f, 1.0f, 0.0f)) : cross(axis, float3(1.0f, 0.0f, 0.0f)));
    const float3 front = cross(axis, side);
    const float turn = 6.2831853f * frac(g_stage.z / kBeamDriftTime);
    const float2 drift = kBeamDrift * float2(cos(turn), sin(turn));
    float sum = 0.0f;
    [unroll] for (uint k = 0u; k < kBeams; ++k) {
        const float t = kBeamOff[k] / off;
        const float share = rt_under_sight(t) * smoothstep(0.9f * t, 1.3f * t, way) * saturate(t / (kUnderSight * rt_water_clear()) * 1.5f);
        [branch] if (share > 1e-3f) {
            const float3 p = rt_wave_world(look * t);
            const float wide = kBeamWide * kBeamOff[k];
            const float2 q = float2(dot(p, side), dot(p, front));
            const float both = 0.5f * beam_noise((q + drift) / wide + 17.3f * float(k)) + 0.5f * beam_noise(1.9f * (q - drift) / wide + 41.7f);
            sum += share * (smoothstep(0.35f, 0.75f, both) - kBeamMean);
        }
    }
    const float rise = dot(g_up.xyz, g_up.xyz) > 0.25f ? dot(look, normalize(g_up.xyz)) : 0.0f;
    return kBeamStrength * (1.0f - kUnderDown * rise) * sum;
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
        // Near by, his eye is used to the water (kUnderUsed): what he looks at keeps its colours, and the water before it is all but clear.
        const float3 near_ = colour * pow(rt_water_view(way), kUnderNear) + kUnderNear * (traced ? max(air.rgb, 0.0f) : rt_under_scattered(way, float3(1.0f, 1.0f, 1.0f)));
        // Past a swimmer's sight the water's own light (rt_under_far), as far as the stage's light comes down to the water on the way: the light the
        // integral found over what its share of the water gives in the open (a cave's far water stays dark).
        const float3 weight = float3(0.2126f, 0.7152f, 0.0722f);
        const float open_ = dot(rt_water_body() * g_sky_light.rgb, weight) * kUnderBackscatter * (1.0f - saturate(air.a));
        const float lit = traced ? saturate(dot(max(air.rgb, 0.0f), weight) / max(open_, 1e-6f)) : 1.0f;
        const float3 look = at / max(way, 1e-3f);
        const float sight = rt_under_sight(way);
        return near_ * sight + rt_under_far(float3(1.0f, 1.0f, 1.0f), look) * (lit * max(rt_under_sent(sight, look) + under_beams(look, way), 0.0f));
    }
    return traced ? colour * saturate(air.a) + max(air.rgb, 0.0f) : colour;
}

#endif
