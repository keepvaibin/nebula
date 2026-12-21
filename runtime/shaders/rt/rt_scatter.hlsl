// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Light in the air (High): sunlight and lamplight scattered toward the eye by the air between
// it and what it sees: shafts of sun between Honeyhive's trees, a glow in dusty air about a fire, nothing in space
// (no air: the pass does not run). Single scattering integrated through the light volume front to back (Wronski 2014,
// Hillaire 2015: the froxel integration of Frostbite and Unreal's volumetric fog), so each pixel takes the air in
// front of it with one trilinear fetch at its own depth (program.hlsli traced_scatter), blended things at theirs.
// Each thread one column of froxels; through the slices, from the eye to each slice's middle:
//   source = kAirSky A / (A + K) s + K / (A + K) V hg(cos) / 4 + local / 4
//            (in units of a white ground, the air returns kAirSky of the sky's light and scatters
//            pi p of the sun's, p Henyey-Greenstein's normalised over the sphere (g = kForward): hg4pi / 4; a local
//            light reaches the air as E_v / (4 pi) against the ground's E_v / pi: a quarter. s and local from
//            the lights' part of the volume (its rgb local, a s), V from the volume's a: each part from its own
//            channel, no part taken back out of a sum)
//   L += T source (1 - e^(-sigma d)),  T *= e^(-sigma d)
// Stored (Rgba16f 3D, as the volume) rgb L in the unit traced_scatter adds it in (white air under the
// stage's full light, every way alike: 1), a T. sigma: g_pass_value[0].x (the stage's air, per unit), A and K
// the stage's (the shading frame). The source times the air's colour, g_pass_value[0].yzw (the stage's air colour:
// the share of each colour its particles scatter, the rest taken in: a desert's dust takes blue, its haze golden;
// white air 1 1 1); what it lets through stays grey (its extinction).
// Binds: t4 the shading frame, t9 this frame's volume, t10 its lights' part, u0 the integral. Dispatch: 12 x 7 groups
// of 8 x 8.
#include "rt_shade.hlsli"
#include "rt_air.hlsli"

Texture3D<float4> g_air : register(t9);
Texture3D<float4> g_air_lamps : register(t10);
RT_FORMAT(rgba16f) RWTexture3D<float4> g_scatter : register(u0);

static const float kForward = 0.6f;  // Henyey-Greenstein's g for the sun: air scatters forward
static const float kAirReach = 6000.0f;  // how far the air goes (a volumetric fog's view distance)
// What of the sky's light the air scatters toward the eye, in units of a white ground's. Air scatters what comes from
// every way, (1 / 4 pi) times all of it: the sky over half the sphere gives half of what a white ground facing it
// returns, and the ground under it the sky's light again by the ground's albedo (kAirGround, a stage's mean), over the
// other half. The sky's light whole was half again too much: a shaded wall a few metres off took a flat haze of the
// sky's colour (Surfing's rock wall, 1.39 of the picture with no air; RTQA-027).
static const float kAirGround = 0.25f;
static const float kAirSky = 0.5f * (1.0f + kAirGround);

// Henyey-Greenstein times 4 pi: 1 for light that goes every way alike.
float hg4pi(float cosine, float g) {
    const float d = 1.0f + g * g - 2.0f * g * cosine;
    return (1.0f - g * g) / (d * sqrt(d));
}
// Its mean over a cone about the forward way (cosine mu0 to 1): Henyey-Greenstein's integral over the cone over the
// cone's solid angle. Under water the forward peak (g kUnderForward 0.75: 28 times the mean) is a few degrees wide,
// narrower than a froxel column (a cell spans degrees of the view); taken at the column's middle it laid the whole peak
// over the column. Held to its mean over kBeamPhaseCone (as rt_volume.hlsl holds a lamp's), the sun's beam seen through
// Snell's window stays a glow about its way, not a white disc over the view.
static const float kBeamPhaseCone = 0.766f;  // cos 40 degrees, as rt_volume.hlsl kLampPhaseCone
float hg_cone_mean(float g, float mu0) {
    const float d1 = 1.0f / (1.0f - g), d0 = rsqrt(max(1.0f + g * g - 2.0f * g * mu0, 1e-6f));
    return (1.0f - g * g) / g * (d1 - d0) / max(1.0f - mu0, 1e-4f);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= kAirCells.x || id.y >= kAirCells.y) {
        return;
    }
    rt_shade_begin(g_pass.w);
    // The air's extinction (the eye under water takes the water's below: one medium on the eye's way).
    const float sigma = g_pass_value[0].x;
    const float2 pixel = g_viewport.xy + (float2(id.xy) + 0.5f) / float2(kAirCells.xy) * g_viewport.zw;
    const float3 look = normalize(rt_eye_ray(g_ray, pixel));
    const float phase = hg4pi(dot(look, g_sun.xyz), kForward);
    const bool sun = rt_sun_traced() && (g_more.z & 128u) == 0u;  // the emitters alone: no sun
    // The stage's light (the sky's and the sun's parts, rt_air_share's) is there unless the emitters alone:
    // without a traced sun the sun's part goes every way alike (hg4pi 1), still a quarter of it scattered.
    const float stage = (g_more.z & 128u) == 0u ? 1.0f : 0.0f;
    const float3 sky_share = rt_air_share(1.0f, float3(0.0f, 0.0f, 0.0f)) * (kAirSky * stage);  // the sky's part at s = 1
    const float3 sun_share = rt_air_sun() * (0.25f * (sun ? phase : 1.0f)) * stage;  // the sun's at V = 1, by pi p
    // The ground under the air lit by the sun as well as the sky: over the lower half of the sphere it sends
    // kAirGround of the sun's light on a level face (by the sun's height over the player's ground), half of it every
    // way alike. By the sky alone the air past a few metres was short of the paths' by a near-constant 0.017 to 0.03
    // linear over all of Surfing's ground (C-RTP). By the froxel's sky share as the sky's part (s; 0 in the paths'
    // air, whose paths meet the ground themselves).
    const float rise = sun && dot(g_up.xyz, g_up.xyz) > 0.25f ? saturate(dot(g_sun.xyz, normalize(g_up.xyz))) : 0.0f;
    const float3 ground_share = rt_air_sun() * (0.5f * kAirGround * rise) * stage;
    const float3 colour = saturate(g_pass_value[0].yzw);  // the air's colour (rt_stages.tsv "air colour")
    if ((g_more.z & 4096u) != 0u) {
        // The eye under water: the water is the medium (rt_water_view, rt_water_cover). Over each slice the share of
        // the picture the water takes away, cover(t1) - cover(t0), comes back as the water's own light: its colour
        // (kWaterBody) under the stage's light, the sun by the froxel's visibility (a cave's water dark, open water
        // lit), so the deep limit is rt_water_scattered's and no seam runs where the clear layer's deep water meets
        // it; and as the air takes a lamp's quarter (a light reaches the medium as E / 4 pi, a ground as E / pi), the
        // lamps' light the froxel holds (rt_volume.hlsl: every light of its cell, a vent's, lava's, a lamp's) by the
        // same share: the glow about a light under water. What it lets through is by colour, so the reader takes
        // rt_water_view at its own way (rt_eye_medium); a here its luminance.
        // The medium (rt_common.hlsli kUnderBackscatter, kUnderForward): the sky's light every way alike at
        // kUnderBackscatter of kWaterBody by the share the slice takes of the picture; the sun's beam (refracted down
        // through the surface: water_sun) and the lamps' (rt_volume.hlsl: each by its own phase toward the eye) by the
        // particles' scatter over the slice (1 - e^(-sigma d)), a quarter as the air takes a light, the sun's by its
        // phase toward the look, both seen through the water before the slice (rt_water_view at its middle). By the
        // cover share alone the lamps' glow came to nothing in clear water (a slice takes a few thousandths of the
        // picture), and the sun's light every way alike at kWaterBody's 0.24 was the milky veil.
        float3 water_light = float3(0.0f, 0.0f, 0.0f);
        float t_from = 0.0f, cover_from = 0.0f;
        const float3 sky_body = rt_water_body() * kUnderBackscatter * stage;
        const float sigma_under = rt_under_sigma();
        const float3 beam_hue = rt_water_body() / max(dot(rt_water_body(), float3(0.2126f, 0.7152f, 0.0722f)), 1e-4f);
        float3 sun_in = g_sun.xyz;  // toward the sun in the water: refracted through a level surface over the eye
        if (dot(g_up.xyz, g_up.xyz) > 0.25f) {
            const float3 up = normalize(g_up.xyz);
            const float mu = dot(g_sun.xyz, up);
            if (mu > 0.0f) {
                const float3 across = (g_sun.xyz - up * mu) / kRtWaterIor;
                sun_in = across + up * sqrt(saturate(1.0f - dot(across, across)));
            }
        }
        const float sun_phase = 0.25f * min(rt_hg4pi(dot(look, sun_in), kUnderForward), hg_cone_mean(kUnderForward, kBeamPhaseCone)) * stage;
        for (uint w = 0u; w < kAirCells.z; ++w) {
            const float t_to = air_slice_depth(float(w) + 0.5f) / max(-look.z, 0.05f);
            const float cover_to = rt_water_cover(t_to);
            const float share = max(cover_to - cover_from, 0.0f);
            const float caught = 1.0f - exp(-sigma_under * max(t_to - t_from, 0.0f));
            const float3 before = rt_water_view(0.5f * (t_from + t_to));
            const float air_v = g_air.Load(int4(id.xy, w, 0)).a;
            const float4 lamps = g_air_lamps.Load(int4(id.xy, w, 0));
            // The sky by the froxel's share of it (rt_volume.hlsl: its way down through the water), the sun by its
            // visibility (the same way, and what stands toward it), or by that share where it is not traced.
            water_light += share * sky_body * g_sky_light.rgb * lamps.a +
                           before * caught * (beam_hue * g_sun_light.rgb * ((sun ? air_v : lamps.a) * sun_phase) + 0.25f * lamps.rgb);
            t_from = t_to;
            cover_from = cover_to;
            g_scatter[uint3(id.xy, w)] = rt_finite(float4(water_light, 1.0f - cover_to));
        }
        return;
    }
    float3 light = float3(0.0f, 0.0f, 0.0f);
    float through = 1.0f, from = 0.0f;
    for (uint z = 0u; z < kAirCells.z; ++z) {
        const float to = min(air_slice_depth(float(z) + 0.5f), kAirReach);
        // The eye ray's length in the slice (its distances are along the view's axis); 0 past the air's reach.
        const float d = max(to - from, 0.0f) / max(-look.z, 0.05f);
        const float air_v = g_air.Load(int4(id.xy, z, 0)).a;
        const float4 lamps = g_air_lamps.Load(int4(id.xy, z, 0));
        const float3 source = ((sky_share + ground_share) * lamps.a + sun_share * air_v + 0.25f * lamps.rgb) * colour;  // a lamp's quarter
        const float kept = exp(-sigma * d);
        light += through * source * (1.0f - kept);
        through *= kept;
        from = to;
        g_scatter[uint3(id.xy, z)] = rt_finite(float4(light, through));
    }
}
