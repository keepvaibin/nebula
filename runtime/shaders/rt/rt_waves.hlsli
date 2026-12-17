// SPDX-License-Identifier: GPL-3.0-only
// Falling water's field and what every pass that meets water asks of its item.
#ifndef NEBULA_RT_WAVES_HLSLI
#define NEBULA_RT_WAVES_HLSLI

#include "rt_frame.hlsli"
// The water's shared optics (Fresnel, Beer-Lambert, Henyey-Greenstein, R1, the falls' flow and aeration): one model
// for the tracer and the raster's water (runtime/shaders/water).
#include "../water/water_optics.hlsli"

// The sea itself is rt_sea.hlsli's: the waves that raise the water's mesh.

// The body's calm (rt_water.tsv wave_scale: 1 the open sea, 0.25 to 0.45 a lagoon, a spring or a pool): its item's
// (word 15 bits 20-27, the record's byte 102 x 255), which the caller passes to the field; where the record gives none,
// the stage's (g_water.x; 0 unset: 1).
float sea_calm(uint word15) {
    const uint scale = word15 >> 20u & 255u;
    return scale != 0u ? float(scale) / 255.0f : (g_water.x > 0.0f ? g_water.x : 1.0f);
}

// Falling water's surface (a fall's sheet, WaterFoam): a falling sheet is never flat. Its face breaks into ribs along
// the flow, so what is seen through it wavers and its mirror is broken into streaks of sky. A height field of
// kFallWaves waves on the sheet, their crests along the flow (each wave's way within kFallSpread of the way across it:
// long ribs, not rings), their lengths a geometric step from kFallLongest down, their steepness each wave alike (the
// slopes sum to kFallSlope root mean square: rough, a fall's face is no calm sea's), in patches (kFallPatch units
// across the flow and along it: thick ropes and thin sheets), meandering across the flow by kFallMeander units over
// kFallMeanderLength of it, so no rib runs ruler-straight down the sheet, and braided by kFallBraid units over kFallBraidCell
// (across, along): ribs unbroken from lip to foot look alike wherever the water has carried them, and the fall stood still
// to the eye.
// The field is carried by the flow (Vlachos 2010, water_optics.hlsli flow_phases): two copies of it at rest, each
// pulled down the sheet at the water's speed (kFallFlowSpeed) for a period (kFallFlowPeriod) and started again when its
// weight is zero, half a period apart, blended so the slopes' variance stays the field's own. The ribs, the mirror's
// streaks and the view through the sheet (rt_transmit.hlsl fall_refract bends by this normal) all move down with the
// water, never drift by a clock that grows without bound, and never visibly restart.
// The footprint's filter as the sea's (at kFallFootprints): a wave shorter than its pixels fades and its slope goes to
// `variance` (the roughness), so a far fall shows no grain, its mirror blurred as aerated water's is. `at`, `n`, `down`:
// the point, the sheet's normal and the flow's way along it, in the world's space; the gradient in the world's space.
static const uint kFallWaves = 6u;
static const float kFallLongest = 240.0f, kFallStep = 0.7f, kFallSpread = 0.15f;
static const float kFallMeander = 24.0f, kFallMeanderWide = 180.0f, kFallMeanderLength = 420.0f;
// A rib is kept to kFallFootprints pixels' footprints, twice the sea's: the view through a fall and its mirror are
// one ray a pixel each, and at ten ribs to 8 units Beach Bowl's fall showed a fine grain of sparks over its rock.
static const float kFallFootprints = 8.0f;
static const float kFallSlope = 0.32f;
static const float2 kFallPatch = float2(60.0f, 190.0f);
static const float kFallBraid = 15.0f;
static const float2 kFallBraidCell = float2(42.0f, 100.0f);
// The second phase's copy of the field is another stretch of it (its restart never shows the first's ribs again).
static const float2 kFallPhaseSeed = float2(173.13f, 911.71f);

// The field at rest at `q` (across, down the sheet): its slope, the filter's lost variance in `variance`.
float fall_braided(float2 q) {
    return q.x + kFallMeander * (2.0f * sea_noise(float2(q.x / kFallMeanderWide, q.y / kFallMeanderLength) + 23.7f) - 1.0f) +
           kFallBraid * (2.0f * sea_noise(q / kFallBraidCell + 51.3f) - 1.0f);
}
float2 fall_rest_slope(float2 q, float pixel, out float variance) {
    variance = 0.0f;
    q.x = fall_braided(q);
    const float patch_ = 0.15f + 1.7f * sea_noise(q / kFallPatch);
    const float steep = kFallSlope * sqrt(2.0f / float(kFallWaves)) * patch_;
    float2 slope = float2(0.0f, 0.0f);
    float length_ = kFallLongest;
    [unroll] for (uint i = 0u; i < kFallWaves; ++i) {
        // In mirrored pairs about the flow (each pair's angle by the golden ratio's sequence, one wave to each side), so
        // the ribs run down the fall on balance; within kFallSpread of the flow (0.15 rad) a lattice cell is some eight
        // times longer than it is wide and reads as ribs down the fall.
        const float angle = ((i & 1u) != 0u ? 1.0f : -1.0f) * kFallSpread * frac(0.5f + 0.618034f * float(i >> 1u));
        const float2 way = float2(cos(angle), sin(angle));
        const float k = 6.2831853f / length_;
        const float kept = saturate(length_ / (kFallFootprints * max(pixel, 1e-3f)) - 1.0f);
        if (kept > 0.0f) {
            const float phase = k * dot(way, q) + 6.2831853f * frac(0.31f + 0.754878f * float(i));
            slope += kept * steep * cos(phase) * way;
        }
        variance += (1.0f - kept * kept) * 0.5f * steep * steep;
        length_ *= kFallStep;
    }
    return slope;
}

// The falls, in the passes that shade a fall's sheet (rt_surface.hlsl, rt_transmit.hlsl, rt_clear.hlsl: NEBULA_RT_FALLS).
#if defined(NEBULA_RT_FALLS)
// The stage's falls (NFLD v1 bodies with a ribbon: fluid_pack.rs PackFall), for a fall's frame and its aeration at a point
// `p` of the world (rt_wave_world): a(s) = 1 - exp(-s / L_a), s the point's way down from its lip, on the nearest fall's
// sheet (Vlachos 2010; audit 03 §6.3). core/rt_walk.cpp binds them at t8 of the surface pass and the clear layer's passes
// (RtFrameInput falls, galaxy/render/water/water_pak.h rt_fall_texels): three texels a row, one row a fall: (lip0, drop),
// (lip1, aeration length), (down, bow: how far the sheet stands out from its lip's plane). With none bound (a null view:
// its height 0) the stage has one frame, and a fall the aeration it has one aeration length down (1 - 1/e).
Texture2D<float4> g_falls : register(t8);
float3 rt_world_dir(float3 d);        // rt_common.hlsli
static const uint kFallsMost = 32u;   // water_pak.h kRtFallsMost

// A point's place on the nearest fall's sheet: the fall's own frame in the world (across its lip, out of the sheet, down) and
// where the point is in it, from its lip's middle. The ribs and the filaments are laid in this frame, which is the same
// for every pixel of the fall: laid by each pixel's own normal and way down from the world's origin, thousands of units
// off, a bend of the sheet packed them into lines that stood still however the water ran.
struct FallPlace {
    float3 across, out_, down;
    float3 at;               // along each of the three
    float aeration_length;
};
FallPlace fall_place(float3 p) {
    FallPlace f;
    uint width, count;
    g_falls.GetDimensions(width, count);
    if (count == 0u || width < 3u) {
        // None bound: one frame for the stage, its aeration one length down (1 - 1/e).
        const float3 up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(rt_world_dir(g_up.xyz)) : float3(0.0f, 1.0f, 0.0f);
        f.down = -up;
        f.across = normalize(abs(up.y) < 0.9f ? cross(up, float3(0.0f, 1.0f, 0.0f)) : cross(up, float3(1.0f, 0.0f, 0.0f)));
        f.out_ = cross(f.across, f.down);
        f.at = float3(dot(p, f.across), dot(p, f.out_), dot(p, f.down));
        f.aeration_length = 0.0f;
        return f;
    }
    float best = 3.0e38f;
    [loop] for (uint i = 0u; i < min(count, kFallsMost); ++i) {
        const float4 a = g_falls.Load(int3(0, int(i), 0));
        const float4 b = g_falls.Load(int3(1, int(i), 0));
        const float4 c = g_falls.Load(int3(2, int(i), 0));
        const float3 lip0 = a.xyz, lip1 = b.xyz, down = c.xyz;
        const float drop = a.w;
        const float3 rel = p - 0.5f * (lip0 + lip1);
        const float s = dot(rel, down);
        const float3 across_dir = lip1 - lip0;
        const float half_width = 0.5f * length(across_dir);
        const float3 across_unit = across_dir / max(2.0f * half_width, 1e-3f);
        const float across = abs(dot(rel, across_unit));
        // How far the point stands off the fall's sheet: past its lip's ends, above its lip or below its foot, and off
        // its plane (what is left of the way from the lip once along and across are taken out).
        // Within its bow it is on the sheet: a curtain round a planet's rim stands a whole radius off its lip's line, and
        // by that line alone Beach Bowl's took the water of the falls above it.
        const float off = max(across - half_width, 0.0f) + max(-s, 0.0f) + max(s - drop, 0.0f);
        const float3 sheet = rel - down * s;
        const float dist = off + max(length(sheet - across_unit * dot(sheet, across_unit)) - c.w, 0.0f);
        if (dist < best) {
            best = dist;
            f.down = down;
            f.out_ = normalize(cross(across_unit, down));
            f.across = cross(down, f.out_);
            f.at = float3(dot(rel, f.across), dot(rel, f.out_), s);
            f.aeration_length = b.w;
        }
    }
    return f;
}
// How much of a point's face looks out of the fall's plane, 0 to 1: the rest looks along its lip (a curtain's side), where
// the sheet runs out and not across. The two ways' fields are blended between.
float fall_faces_out(FallPlace f, float3 n) {
    const float out_ = dot(n, f.out_), side = dot(n, f.across);
    return smoothstep(0.2f, 0.8f, out_ * out_ / max(out_ * out_ + side * side, 1e-6f));
}

// The field at `q` (across, down the sheet), flowing.
float2 fall_flow_slope(float2 q, float pixel, out float variance) {
    const FlowPhases f = flow_phases(float2(0.0f, kFallFlowSpeed), g_stage.z, kFallFlowPeriod);
    float lost0, lost1;
    const float2 s0 = fall_rest_slope(q - f.offset0, pixel, lost0);
    const float2 s1 = fall_rest_slope(q - f.offset1 + kFallPhaseSeed, pixel, lost1);
    const float w0 = f.weight0, w1 = 1.0f - f.weight0;
    variance = lost0 * w0 + lost1 * w1;
    // Two uncorrelated copies blended keep their variance by the weights' root sum of squares.
    return (s0 * w0 + s1 * w1) * rsqrt(max(w0 * w0 + w1 * w1, 0.5f));
}
float3 fall_field(float3 at, float3 n, float pixel, out float variance) {
    const FallPlace f = fall_place(at);
    const float faces = fall_faces_out(f, n), side = 1.0f - faces;
    float3 slope = float3(0.0f, 0.0f, 0.0f);
    variance = 0.0f;
    float lost;
    [branch] if (faces > 0.0f) {
        const float2 s = fall_flow_slope(f.at.xz, pixel, lost);
        slope += faces * (s.x * f.across + s.y * f.down);
        variance += faces * lost;
    }
    [branch] if (side > 0.0f) {
        const float2 s = fall_flow_slope(f.at.yz + kFallPhaseSeed.yx, pixel, lost);
        slope += side * (s.x * f.out_ + s.y * f.down);
        variance += side * lost;
    }
    return slope * rsqrt(max(faces * faces + side * side, 0.5f));
}

// A fall is never evenly white: its air gathers in filaments down the flow with clear gaps between them, few at the lip
// and wide at the foot. `a` the sheet's mean aeration at `q` (across the sheet, down from its lip): a filament's is up to
// kFilamentWhite of the way to whole, a gap's kFilamentGap of the mean. Long narrow noise (kFilamentCell units across and
// along, a finer one at kFilamentFine of it), carried by the same two-phase flow as the ribs (fall_field), so the white
// water runs down with the sheet. No art of the game's is read.
static const float2 kFilamentCell = float2(46.0f, 340.0f);
static const float kFilamentFine = 0.37f, kFilamentGap = 0.3f, kFilamentWhite = 0.85f;
float fall_filament_rest(float2 q) {
    q.x = fall_braided(q);
    const float2 c = q / kFilamentCell;
    return 0.64f * sea_noise(c + 5.3f) + 0.36f * sea_noise(c / kFilamentFine + 71.9f);
}
float fall_filaments(float a, float2 q) {
    const FlowPhases f = flow_phases(float2(0.0f, kFallFlowSpeed), g_stage.z, kFallFlowPeriod);
    const float w0 = f.weight0, w1 = 1.0f - f.weight0;
    // The two copies' blend narrows their spread about the middle by the weights' root sum of squares: given back.
    const float field = 0.5f + ((fall_filament_rest(q - f.offset0) - 0.5f) * w0 + (fall_filament_rest(q - f.offset1 + kFallPhaseSeed) - 0.5f) * w1) *
                                   rsqrt(max(w0 * w0 + w1 * w1, 0.5f));
    const float white = smoothstep(0.24f, 0.54f, field);
    return lerp(kFilamentGap * a, lerp(a, 1.0f, kFilamentWhite * saturate(3.0f * a)), white);
}

// The sheet's aeration at `p`, its face `n`, both the world's: its mean a(s), gathered in the filaments.
float fall_aeration_at(float3 p, float3 n) {
    const FallPlace f = fall_place(p);
    const bool known = f.aeration_length > 0.0f;
    const float a = known ? fall_aeration(f.at.z, f.aeration_length) : fall_aeration(kFallAerationLength, kFallAerationLength);
    const float faces = fall_faces_out(f, n);
    float white = 0.0f;
    [branch] if (faces > 0.0f) {
        white += faces * fall_filaments(a, f.at.xz);
    }
    [branch] if (faces < 1.0f) {
        white += (1.0f - faces) * fall_filaments(a, f.at.yz + kFallPhaseSeed.yx);
    }
    return white;
}
#endif

#endif
