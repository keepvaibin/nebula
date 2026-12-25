// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The light volume: the light in the air over the scene camera's view, for what is drawn
// unlit in it (smoke, dust, steam: particles that are not lights themselves) as Unreal's translucency lighting
// volume and the froxel volumetrics of Frostbite and others. Froxels: 96 x 54 across the scene's viewport, 48 slices
// in depth at z = 50 (20000 / 50)^(k / 48). Each frame each froxel takes a point of its cell (the blue noise, a new one
// each frame) and there:
//   - V: one ray to a point of the sun's disc (everything solid stops it, as the sun pass takes a lit surface's);
//   - the local lights: 4 candidates of the world light grid's cell by resampled importance (the grid lists every
//     light whose reach touches the cell; the screen tiles list only those of the surfaces seen), each as all of its
//     light (the air faces every light, as a particle's colour takes the sun's whole key); one shadow ray on High;
//   - s, the sky: 1 on Medium and Low; on High one ray of 4000 units about the player's up, kept at kSkyHidden when it
//     meets something solid or cut out.
// Stored (Rgba16f 3D) as the programs take it: rgb what of the stage's light reaches the air, a channel at a time, as
// a share of its full light (A s + K V) / (A + K) plus the local lights' share, so a drawn colour times it is lit;
// a V (the light shafts' sun, 15.4). Beside it (VolumeLights, Rgba16f 3D) the parts the light in the air takes apart
// (rt_scatter.hlsl): rgb the local lights' share alone, a s. Averaged over frames, both by one weight and one test: the
// froxel's centre is found in the frame before's volumes (the camera's move undone), and the new values take 0.1 of the
// sum; out of those volumes, or with no frame before, the new values alone. Below High half of the froxels cast rays a frame, in turn (volume_turns). What
// the lamps' part held of lamps no longer there is let go (air_lights `most`), and a spike meets the limit of every signal.
// Binds: t4 the shading frame (rt_shade.hlsli), t9 the frame before's volume, t10 its lights' part, t11 the opaque
// layer's material (on which side of the sea its pixels are), u0 this frame's volume, u1 its lights' part. Pass constants:
// g_pass.y the preset (0 Medium, 1 High, 2 Low), g_pass.z bit 0 a frame before to read, g_pass.w the shading frame's
// first byte. Dispatch: 12 x (7 x 48) groups of 8 x 8 (a slice is 7 group rows).
#include "rt_shade.hlsli"
#include "rt_air.hlsli"
#include "rt_sample.hlsli"
#include "rt_history.hlsli"
#if defined(RT_VOLUME_REFERENCE)
#include "rt_reference_paths.hlsli"
// The reference's paths at a froxel's point each walk, and what of the sum over walks stays each walk (about 60 walks).
static const uint kRefAirPaths = 2u;
static const float kRefAirKeep = 0.983f;
#endif

Texture3D<float4> g_before_volume : register(t9);
Texture3D<float4> g_before_lights : register(t10);
Texture2D<float4> g_sides : register(t11);  // rt_air.hlsli rt_eye_side_column
RT_FORMAT(rgba16f) RWTexture3D<float4> g_volume : register(u0);
RT_FORMAT(rgba16f) RWTexture3D<float4> g_lights : register(u1);

static const float kKeep = 0.9f;          // what of the sum over frames stays each frame
// Below High every second froxel casts its rays a frame, those of the other colour of a board of cells in the next (the temporal supersampling of
// Hillaire's "Physically Based and Unified Volumetric Rendering in Frostbite", 2015, spread over the cells): the others keep what the frame before
// held at their place. One the frame before does not hold (a cut, the view's new edge) casts its own whatever its turn, so none is ever empty.
uint volume_turns() {
#if defined(RT_VOLUME_REFERENCE)
    return 1u;
#else
    return g_pass.y != 1u ? 2u : 1u;
#endif
}
static const float kSkyReach = 4000.0f;   // the sky ray's reach (High)
static const float kSkyHidden = 0.25f;    // what of the sky's light a froxel keeps whose sky ray meets something

// The eye-space place of a point of the volume (cell units).
float3 volume_place(float3 cell) {
    const float2 pixel = g_viewport.xy + cell.xy / float2(kAirCells.xy) * g_viewport.zw;
    return rt_eye_ray(g_ray, pixel) * air_slice_depth(cell.z);
}

// Under water a lamp's light reaches the eye through the water's forward phase (kUnderForward), whose peak (28 times
// the mean at g 0.75) is a few degrees wide: narrower than a froxel, which takes the phase at one point. A froxel's
// phase is held to the peak's mean over a cone kLampPhaseCone about it (Henyey-Greenstein's integral over the cone,
// hg_cone_mean): the halo about a lamp seen past it keeps its shape, and a lamp just in front of the eye no longer
// lays its whole peak over every cell between (the held Koopa shell's searchlight bleached the view and Mario a mint
// white at 2.11 of RT off, L-MTL-shell).
static const float kLampPhaseCone = 0.766f;  // cos 40 degrees
float hg_cone_mean(float g, float mu0) {
    const float d1 = 1.0f / (1.0f - g), d0 = rsqrt(max(1.0f + g * g - 2.0f * g * mu0, 1e-6f));
    return (1.0f - g * g) / g * (d1 - d0) / max(1.0f - mu0, 1e-4f);
}
// A lamp's light in the water's air is the light about it, never more: past kLampAirMost of the stage's full light (the
// volume's unit) a froxel takes it by a smooth knee (x / (1 + x / most): whole where faint, eased toward most where
// bright), so the cells next to a lamp at the eye (the shell's lamp a hand's width in front of the camera's subject)
// cannot outshine the scene behind them, while a vent's halo a way off keeps its colour and its falloff (L-VOLC).
static const float kLampAirMost = 3.0f;
float3 lamp_knee(float3 light) {
    return light / (1.0f + rt_lum(light) / kLampAirMost);
}

// The local lights in the air: 4 candidates of the grid's cell by RIS (a cell of up to 4 lists each of them once, none by
// chance), one kept. `most`: what all of them would bring with nothing in their way (its luminance), where each was looked at; below 0
// where they were drawn by chance. Under water each candidate by its
// beam's cone (emitter_light: a beam lights only ahead of its disc) and the one kept by its shadow ray on every preset:
// a lamp's light reaches the water behind what holds it only round it (the shell's searchlight shines ahead of the
// shell, never back through Mario onto the water between him and the eye).
float3 air_lights(float3 at, bool shadowed, inout uint seed, out float most) {
    most = 0.0f;
    shadowed = shadowed || rt_eye_under();
    if (g_shade.grid.z == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const int3 cell = int3(floor(float3(dot(at, g_shade.axis[0].xyz) + g_shade.axis[0].w, dot(at, g_shade.axis[1].xyz) + g_shade.axis[1].w,
                                        dot(at, g_shade.axis[2].xyz) + g_shade.axis[2].w)));
    if (any(cell < int3(0, 0, 0)) || any(cell >= int3(32, 16, 32))) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const uint2 run = g_tiles.Load2(g_shade.grid.x + uint((cell.z * 16 + cell.y) * 32 + cell.x) * 8u);
    if (run.y == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float sum = 0.0f, kept_target = 0.0f;
    float3 kept = float3(0.0f, 0.0f, 0.0f);
    float4 kept_place = float4(0.0f, 0.0f, 0.0f, 0.0f);
    uint kept_slot = 0u;
    const bool each = run.y <= 4u;
    const uint looks = min(run.y, 4u);
    for (uint k = 0u; k < looks; ++k) {
        const uint entry = g_tiles.Load(g_shade.grid.y + (run.x + (each ? k : min(uint(rt_random(seed) * float(run.y)), run.y - 1u))) * 4u);
        const uint emitter = g_glow.x + (entry & 0xFFFFu) * 48u;
        float3 toward;
        float4 place;
        uint slot;
        float3 light = emitter_light_in_air(emitter, at, toward, place, slot) * float(max(entry >> 16u, 1u));
        const float far2 = dot(toward, toward);
        const float3 facing = far2 > 1e-8f ? toward * rsqrt(far2) : float3(0.0f, 0.0f, 0.0f);
        // Under water: the light the froxel sends toward the eye by the water's forward phase (from the lamp through
        // the froxel on to the eye: a halo where the eye looks toward the lamp), and what the water takes of its beam
        // on the way from the lamp (rt_water_absorb, as the lamp's light on a surface under water: rt_lights.hlsl).
        if (rt_eye_under() && far2 > 1e-8f && dot(at, at) > 1e-8f) {
            const float phase = min(rt_hg4pi(dot(-facing, -normalize(at)), kUnderForward), hg_cone_mean(kUnderForward, kLampPhaseCone));
            light *= phase * rt_water_absorb(sqrt(far2));
        }
        const float target = rt_lum(light);
        if (!(target > 0.0f)) {
            continue;
        }
        const float weight = target * (each ? float(looks) : float(run.y));
        sum += weight;
        if (rt_random(seed) * sum < weight) {
            kept = light;
            kept_target = target;
            kept_place = place;
            kept_slot = slot;
        }
    }
    most = each ? sum / float(looks) : -1.0f;
    if (!(kept_target > 0.0f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float3 estimate = kept * (sum / (float(looks) * kept_target));
    if (shadowed) {
        float reach;
        const float3 toward = rt_toward_light(kept_place, at, rt_random2(seed), reach);
        if (reach > 1.0f) {
            estimate *= rt_through(at, toward, reach, kept_slot);
        }
    }
    return estimate;
}

// A way to a point of the sun's disc; of a body that fills a part of the sky, to any part of it alike.
float3 air_sun_way(float2 u) {
    return rt_body_wide(g_sun.w) ? rt_body_any(g_sun.xyz, g_sun.w, u) : rt_within(g_sun.xyz, g_sun.w, u);
}

// What the frame before held at the froxel's centre, in its own volumes: false where its view did not reach there, or it held no numbers.
bool volume_before(uint3 froxel, out float4 kept, out float4 kept_lamps) {
    kept = kept_lamps = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float3 centre = volume_place(float3(froxel) + 0.5f);
    const float3 before = float3(dot(g_before[0].xyz, centre) + g_before[0].w, dot(g_before[1].xyz, centre) + g_before[1].w,
                                 dot(g_before[2].xyz, centre) + g_before[2].w);
    const float away = -before.z;
    if ((g_pass.z & 1u) == 0u || !(away > 1.0f)) {
        return false;
    }
    const float2 pixel = float2((before.x / away - g_ray_before.y) / g_ray_before.x, (before.y / away - g_ray_before.w) / g_ray_before.z);
    const float3 cell = float3((pixel - g_viewport.xy) / g_viewport.zw * float2(kAirCells.xy), air_depth_slice(away));
    if (!(all(cell >= 0.0f) && all(cell <= float3(kAirCells)))) {
        return false;
    }
    const float3 inner = clamp(cell, 0.5f, float3(kAirCells) - 0.5f) / float3(kAirCells);
    kept = g_before_volume.SampleLevel(g_wrap, inner, 0.0f);
    kept_lamps = g_before_lights.SampleLevel(g_wrap, inner, 0.0f);
    return all(kept == kept) && all(kept_lamps == kept_lamps);
}

[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID) {
    const uint3 froxel = uint3(group.x * 8u + thread.x, (group.y % 7u) * 8u + thread.y, group.y / 7u);
    if (any(froxel >= kAirCells)) {
        return;
    }
    rt_eye_side_column(g_sides, froxel.xy);
    float4 kept, kept_lamps;
    const bool known = volume_before(froxel, kept, kept_lamps);
    const uint turns = volume_turns();
    if (known && (froxel.x + froxel.y + froxel.z + g_more.y) % turns != 0u) {
        g_volume[froxel] = kept;
        g_lights[froxel] = kept_lamps;
        return;
    }
    rt_shade_begin(g_pass.w);
    const uint frame = g_more.y / turns;  // (its own turns, one after the other in the noise)
    const uint2 noise_at = froxel.xy + uint2(froxel.z * 37u, froxel.z * 71u);
    const float2 u = rt_sample(noise_at, frame, kSampleVolume);
    const float2 u2 = rt_sample(noise_at, frame, kSampleVolume | kSampleSecond);
    const float3 at = volume_place(float3(froxel) + float3(u, u2.x));
    uint seed = rt_seed(noise_at, g_more.y, 8u);
    const bool high = g_pass.y == 1u;

    // The sun: toward a point of its disc, a new one each frame (the sun pass's disc, so a shaft's edge is as soft as
    // the shadow it continues; the history averages the disc).
    float3 v = float3(1.0f, 1.0f, 1.0f);
    if (rt_sun_traced()) {
        v = rt_through_of(at, air_sun_way(rt_random2(seed)), kRtFarAway, 0xFFFFFFFFu, rt_sun_mask(true));
        if (rt_part_ultra(kPartVolume)) {  // Ultra: a second point of the disc, the two averaged
            v = 0.5f * (v + rt_through_of(at, air_sun_way(rt_random2(seed)), kRtFarAway, 0xFFFFFFFFu, rt_sun_mask(true)));
        }
    }
    // The sky: what stops a gathered ray stops it (solid and cut-out things: rt_gather's mask; a crown of leaves hides
    // the sky from the air under it as from the ground).
    // The air scatters every way alike, so the sky's part is the mean of the lighting sky over the upper half of the
    // sphere, each way alike (not by the cosine, which is a face's), where it is open: a way met keeps kSkyHidden, an
    // open one the lighting sky along it over its mean (rt_sky_lighting: a brighter part of the dome, the clouds by
    // the horizon, more). As the paths' air takes it (rt_volume_ref.hlsl). Counted as the mean alone, by the cosine
    // about up, Surfing's air was short of the paths' by a blue-heavy 0.006 0.013 0.020 linear under open sky (C-RTP).
    float s = 1.0f;
    if (high && dot(g_up.xyz, g_up.xyz) > 0.25f) {
        const float3 up = normalize(g_up.xyz);
        float3 t_, b_;
        rt_basis(up, t_, b_);
        const float rise_ = u2.y, round_ = sqrt(max(1.0f - rise_ * rise_, 0.0f)), turn_ = 2.0f * kRtPi * rt_random(seed);
        const float3 way = normalize(t_ * (round_ * cos(turn_)) + b_ * (round_ * sin(turn_)) + up * rise_);
        if (rt_through_of(at, way, kSkyReach, 0xFFFFFFFFu, kMaskSolid | kMaskCutout).r < 0.5f) {
            s = kSkyHidden;
        } else if (rt_sky_drawn()) {
            s = rt_lum(rt_sky_lighting(rt_sky_light(way))) / max(rt_lum(rt_sky_mean()), 1e-4f);
        }
    }
    // The eye under water (g_more.z bit 12): the sun's and the sky's light reach the froxel down through the water over
    // it, its way up to the surface (the nearest water face toward the sun, else up: rt_water_nearest, water's class
    // alone) taking what rt_water_absorb takes of a beam (by its luminance: the volume holds one visibility). Whole at
    // every depth, Bonefin's ball of water 1500 units over the fortress read as a bright teal haze where the game paints
    // deep blue, and the light about its vents was lost in it. By the nearest blended thing a bubble rising 50 units
    // over the point (a Kingfin's swim bubbles, an air bubble) stood for the surface 1500 units up: bright spikes in
    // the water's light and a mottled ceiling (RTAAA-028).
    if (rt_eye_under()) {
        const float3 toward = rt_sun_traced() ? rt_sun_axis() : dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : float3(0.0f, 0.0f, 0.0f);
        if (dot(toward, toward) > 0.25f) {
            uint met;
            uint surface_item, surface_triangle;
            float2 surface_where;
            float surface_t;
            float up_way = rt_water_nearest(at, toward, 0.0f, kRtFarAway, surface_item, surface_triangle, surface_where, surface_t) ? surface_t : -1.0f;
            // No surface over it (inside an enclosed body, Bonefin's ball, whose surface the ray leaves by no sheet): the
            // water reaches the wall or what stands over it, two clear ways at most. Whole there, the ball's light came
            // in untinted.
            if (!(up_way > 0.0f)) {
                const float wall = occluder_at(at, toward, kRtFarAway, kMaskSolid | kMaskCutout, false, met);
                up_way = wall > 0.0f ? min(wall, 2.0f * rt_water_clear()) : 2.0f * rt_water_clear();
            }
            // Its colour kept (red taken first): by the luminance alone the light in the water came down grey.
            const float3 kept = rt_water_absorb(up_way);
            v *= kept;
            s *= dot(kept, float3(0.2126f, 0.7152f, 0.0722f));
        }
    }
    // The emitters alone (--diagnostics rt-added, g_more.z bit 7): no sun, no sky in the air either. Else the
    // stage's light's share in linear light, the model's under the relight.
    const float3 share = (g_more.z & 128u) != 0u ? float3(0.0f, 0.0f, 0.0f) : rt_air_share(s, v);
    float lamps_most = 0.0f;
    float3 lamps = g_pass.y != 2u ? air_lights(at, high, seed, lamps_most) : float3(0.0f, 0.0f, 0.0f);  // Low: the sun and the sky alone
    if (rt_eye_under()) {
        lamps = lamp_knee(lamps);
    }
    float4 now = float4(share + lamps, (v.r + v.g + v.b) * (1.0f / 3.0f));
    float4 now_lamps = float4(lamps, s);
    const float3 lamps_traced = lamps;
#if defined(RT_VOLUME_REFERENCE)
    // The reference's air (rt_volume_ref.hlsl): the light that reaches the point every way, by the path tracer's paths
    // drawn uniformly over the sphere (ref_path: the sky as the lighting sky shows it where a path leaves, every surface
    // it meets lit by the sun's ray, a lamp's and the bounce, the listed glows by the list alone), their mean the light
    // the air scatters every way alike. rt_scatter.hlsl takes the lamps' part by a quarter: stored x 4, with the sky's
    // share 0, so the sky and the bounce are the paths' alone and not the real-time estimate's (one ray up, kSkyHidden,
    // a fixed ground). The sun's part by its own ray (V), the lamps' straight to the air (air_lights), as above. Under
    // water, and with the emitters alone, the real-time volume's as it is.
    if (!rt_eye_under() && (g_more.z & 128u) == 0u) {
        float3 around = float3(0.0f, 0.0f, 0.0f);
        [loop] for (uint k = 0u; k < kRefAirPaths; ++k) {
            const float2 w = rt_random2(seed);
            const float z = 1.0f - 2.0f * w.x, r = sqrt(saturate(1.0f - z * z)), turn = 6.2831853f * w.y;
            around += ref_path(at, float3(r * cos(turn), r * sin(turn), z), 1.0f, true, 0.0f, seed);
        }
        now_lamps = float4(lamps + around * (4.0f / float(kRefAirPaths)), 0.0f);
    }
#endif

    if (known) {
#if !defined(RT_VOLUME_REFERENCE)
        // A point of the froxel a hand from a lamp brings hundreds of times its air's light: held to what a ray
        // brings there (rt_history.hlsli rt_outlier, every signal's limit), in the open as under water.
        const float lum_kept = rt_lum(kept_lamps.rgb), lum_now = rt_lum(lamps_traced);
        const float limit = rt_outlier(lum_kept);
        if (lum_now > limit) {
            const float3 cut = lamps_traced * (1.0f - limit / lum_now);
            now.rgb -= cut;
            now_lamps.rgb -= cut;
        }
        // What the froxel held of lamps that are gone or have moved off goes at once: it holds no more than twice what
        // the lamps there now would bring with nothing in their way.
        if (lamps_most >= 0.0f && lum_kept > 2.0f * lamps_most + 0.02f) {
            const float3 gone = kept_lamps.rgb * (1.0f - (2.0f * lamps_most + 0.02f) / lum_kept);
            kept.rgb = max(kept.rgb - gone, 0.0f);
            kept_lamps.rgb -= gone;
        }
#endif
        // Where V moved (a caster passed, the sun turned) the history gives way: kKeep to a move of 0.25,
        // 0.6 from 0.5 on. The lights' part by the same weight: the two stay one light.
        const float keep = lerp(kKeep, 0.6f, saturate((abs(now.a - kept.a) - 0.25f) / 0.25f));
#if defined(RT_VOLUME_REFERENCE)
        const float held = kRefAirKeep;
#else
        const float held = pow(clamp(keep, 0.6f, 0.92f), float(turns) / rt_history_scale());  // the same share gone in a second at any rate
#endif
        now = lerp(now, kept, held);
        now_lamps = lerp(now_lamps, kept_lamps, held);
    }
    g_volume[froxel] = rt_finite(now);
    g_lights[froxel] = rt_finite(now_lamps);
}
