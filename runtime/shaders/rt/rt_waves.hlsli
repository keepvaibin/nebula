// SPDX-FileCopyrightText: 2026 keepvaibin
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
// The field is carried by the flow (fall_launch: laid in the moment the water left its lip, so it runs down at the
// water's own speed, gathering speed as it falls). The ribs, the mirror's streaks and the view through the sheet
// (rt_transmit.hlsl fall_refract bends by this normal) all move down with the water and never restart.
// The footprint's filter as the sea's (at kFallFootprints): a wave shorter than its pixels fades and its slope goes to
// `variance` (the roughness), so a far fall shows no grain, its mirror blurred as aerated water's is. `at`, `n`, `down`:
// the point, the sheet's normal and the flow's way along it, in the world's space; the gradient in the world's space.
static const uint kFallWaves = 6u;
static const float kFallLongest = 240.0f, kFallStep = 0.7f, kFallSpread = 0.15f;
static const float kFallMeander = 24.0f, kFallMeanderWide = 180.0f, kFallMeanderLength = 420.0f;
// A rib is kept to kFallFootprints pixels' footprints, twice the sea's: the view through a fall and its mirror are
// one ray a pixel each, and at ten ribs to 8 units Beach Bowl's fall showed a fine grain of sparks over its rock.
// At 8 the ribs were blurred to soft blobs (owner 12-17: jelly); at 2.5 a fall's fine rivulets stay crisp, the filter's
// lost slope still its roughness.
static const float kFallFootprints = 2.5f;
// 0.18 root mean square: at 0.32 (and the lip's curve under it) the ribs turned the view through the sheet a third of a
// radian, enough to show the sky past the cliff in shards (owner 12-17).
static const float kFallSlope = 0.18f;
// A sheet leaves its lip glassy (its surface not yet disturbed: the nappe's smooth zone) and its ribs grow as it falls,
// whole over the first kFallRibGrowth of its way to the tear.
static const float kFallRibGrowth = 0.5f;
static const float kFallWholeShare = 0.4f;  // the share of its breakup length a sheet falls whole (fall_water_of)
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
// (RtFrameInput falls, galaxy/render/water/water_pak.h rt_fall_texels): four texels a row, one row a fall: (lip0, drop),
// (lip1, aeration length), (down, bow: how far the sheet stands out from its lip's plane), (v0, breakup length). With none
// bound (a null view: its height 0) the stage has one frame, and a fall is taken as broken one breakup length down.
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
    float v0;                // its speed over the lip, units/s
    float breakup;           // how far it falls whole (water_pak.h rt_fall_breakup), units
    float drop;              // lip to foot, units
    float thick;             // its sheet at its lip (water_pak.h rt_fall_thickness), units
    float half_width;        // half its lip's width, units (0 with no fall bound)
};
// With no fall bound: a fall leaving its lip at kFallFreeSpeed, broken at kFallFreeBreakup, kFallFreeDrop high.
static const float kFallFreeSpeed = 600.0f, kFallFreeBreakup = 600.0f, kFallFreeDrop = 2000.0f, kFallFreeThick = 18.0f;
static const float kFallOffSpan = 4.0f;
FallPlace fall_place(float3 p) {
    FallPlace f;
    uint width, count;
    g_falls.GetDimensions(width, count);
    if (count == 0u || width < 4u) {
        // None bound: one frame for the stage, its aeration one length down (1 - 1/e).
        const float3 up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(rt_world_dir(g_up.xyz)) : float3(0.0f, 1.0f, 0.0f);
        f.down = -up;
        f.across = normalize(abs(up.y) < 0.9f ? cross(up, float3(0.0f, 1.0f, 0.0f)) : cross(up, float3(1.0f, 0.0f, 0.0f)));
        f.out_ = cross(f.across, f.down);
        f.at = float3(dot(p, f.across), dot(p, f.out_), dot(p, f.down));
        f.aeration_length = 0.0f;
        f.half_width = 0.0f;
        f.v0 = kFallFreeSpeed;
        f.breakup = kFallFreeBreakup;
        f.drop = kFallFreeDrop;
        f.thick = kFallFreeThick;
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
        // Above its lip or below its foot a point is kFallOffSpan times as far off as it is out of that span: a curtain's
        // own lower corner, folded toward the eye and spread past its lip's ends, stood nearer the lip of the fall below
        // it (Honeyhive's outflow over its pool's rim) by the plain sum, and took that lip's clear water: a
        // wedge cut out of the sheet's foot along the line where the two were as near (owner 12-18). Where one fall's
        // foot meets the next one's lip, each keeps its own span to the meeting.
        const float off = max(across - half_width, 0.0f) + kFallOffSpan * (max(-s, 0.0f) + max(s - drop, 0.0f));
        const float3 sheet = rel - down * s;
        const float dist = off + max(length(sheet - across_unit * dot(sheet, across_unit)) - c.w, 0.0f);
        if (dist < best) {
            best = dist;
            f.down = down;
            f.out_ = normalize(cross(across_unit, down));
            f.across = cross(down, f.out_);
            f.at = float3(dot(rel, f.across), dot(rel, f.out_), s);
            f.aeration_length = b.w;
            f.half_width = half_width;
            const float4 d = g_falls.Load(int3(3, int(i), 0));
            f.v0 = max(d.x, 1.0f);
            f.breakup = max(d.y, 1.0f);
            f.drop = max(drop, 1.0f);
            f.thick = max(d.z, kFallFreeThick);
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

// The flow down a fall (Vlachos 2010's flow, carried whole): the water at `s` units below the lip left it fall_time(s) ago,
// gathering speed as a body falls, v(s) = sqrt(v0^2 + 2 g s) (water_optics.hlsli fall_speed). A thing the water carries
// keeps the moment it left the lip, so its place on the sheet is laid in launch: v0 x (clock - fall time), a way. It runs
// down at the water's own speed, faster the lower it is, stretched as it falls (a rib, a strand, a gap), and never
// starts again: two copies pulled at one speed for a second and blended (kFallFlowPeriod) slid every part of a fall at
// 1800 units/s, its lip as fast as its foot, and pulsed once a second as the copies traded places (owner 12-17).
float fall_time(float s, float v0) {
    return (sqrt(v0 * v0 + 2.0f * kWaterGravity * max(s, 0.0f)) - v0) / kWaterGravity;
}
float fall_launch(FallPlace f) {
    return f.v0 * (g_stage.z - fall_time(f.at.z, f.v0));
}
// The ribs' bend eases as the water breaks up: whole, sharp ribs over a few coarse facets turned what is seen through
// the sheet in hard angled folds all the way down.
static const float kFallRibCalm = 0.55f;
float3 fall_field(float3 at, float3 n, float pixel, out float variance) {
    const FallPlace f = fall_place(at);
    const float faces = fall_faces_out(f, n), side = 1.0f - faces;
    const float launch = fall_launch(f);
    float3 slope = float3(0.0f, 0.0f, 0.0f);
    variance = 0.0f;
    float lost;
    [branch] if (faces > 0.0f) {
        const float2 s = fall_rest_slope(float2(f.at.x, launch), pixel, lost);
        slope += faces * (s.x * f.across + s.y * f.down);
        variance += faces * lost;
    }
    [branch] if (side > 0.0f) {
        const float2 s = fall_rest_slope(float2(f.at.y, launch) + kFallPhaseSeed.yx, pixel, lost);
        slope += side * (s.x * f.out_ + s.y * f.down);
        variance += side * lost;
    }
    const float grown = smoothstep(0.0f, kFallRibGrowth * kFallWholeShare * f.breakup, f.at.z);
    variance *= grown * grown;
    const float calm = 1.0f - kFallRibCalm * (f.aeration_length > 0.0f ? 1.0f - exp(-max(f.at.z, 0.0f) / f.aeration_length) : 0.0f);
    return grown * calm * slope * rsqrt(max(faces * faces + side * side, 0.5f));
}

// What a fall is at a point, three things apart (owner 12-17: one aeration had set the white, the roughness and the mirror
// together, and its gaps were a third white water):
//   water   the share of the point the water covers. A sheet falls whole from its lip; past kFallWholeShare of its breakup
//           length (water_pak.h rt_fall_breakup, Horeni's nappe) it tears into strands down the flow, and past the length
//           the strands part and spread, the gaps between them open air (kFallCoverBroken, kFallCoverSpread of it water).
//   white   the share of that water that is whitewater, scattering light (foam_light): air drawn into the falling
//           water from its lip on, more the farther it has fallen (1 - exp(-s / L_a), the fall's own aeration length:
//           water_pak.h, Vlachos 2010), in ribbons of filaments that run down with it: glossy at the lip, white in the
//           drop (laid only past the tear and near the foot, a fall read as clear as glass).
//   broken  how far it is torn (0 a whole sheet, 1 strands): its face's roughness (fall_sheet_roughness), not its white.
// Where it strikes the water below (the last kFallImpactShare of its drop, kFallImpactLeast to kFallImpactMost units) the
// water churns whole: covered, its white the filaments at full churn (thickest threads, clear water between them), down
// to the water's surface where the sheet ends (rt_transmit.hlsl kFallFootTaper). A solid white over the impact read as
// a grey curtain 600 units high above Honeyhive's pool in its cave's light (owner 12-18). Strands are long narrow noise across the flow (kStrandWide units at the
// lip, wider by the foot) and along it in launch time (kStrandTime seconds a cell), so they stretch as they fall, and the
// field closes on itself over the clock's hour (kStrandCells): nothing in it ever restarts.
// A torn curtain is no one layer of strands: it is as deep as its sheet was, and deeper as it spreads (a broken jet
// grows kFallJetSpread a side for each unit it falls, Ervine and Falvey 1987), its strands kFallStrand thick. A look
// through it crosses its depth over a strand of layers, each covering kFallCoverBroken to kFallCoverSpread of the way,
// so it meets water on 1 - (1 - cover)^layers of it. One layer for every fall tore Honeyhive's 842-unit fall and Beach
// Bowl's 1990-unit curtain into the few strands of a trickle, open air between (owner 12-17: large falls substantial,
// narrow streams apart); the Astro Dome's well, a strand thick, keeps its gaps.
//   way     the water a straight look crosses where it meets the sheet, units: the sheet at its lip thinned as it
//           speeds up (continuity: thick x v0 / v), a strand's at least.
struct FallWater {
    float water, white, broken, way;
    float air;  // 0 to 1: how much air the sheet has taken up on its way down from the lip
};
static const float kFallCoverBroken = 0.65f, kFallCoverSpread = 0.45f;
static const float kFallJetSpread = 0.04f, kFallStrand = 18.0f;
static const float kFallRibbonWhite = 0.9f, kFallRibbonFrom = 0.25f, kFallRibbonRise = 0.40f, kFallRibbonWide = 70.0f,
                    kFallRibbonRate = 0.25f, kFallDeepWhite = 0.6f;  // the white between the filaments, the deepest aeration
// Threads of white over the whole sheet, not in its ribbons alone, as far as the water has taken up air: clear and
// polished at the lip, broken white and clear water lower down. And its mirror: the share of the sharp picture that the
// broken face scatters into the sky's mean light (a fall that mirrored whole palm trees read as polished glass).
static const float kFallSprayWhite = 0.75f, kFallMirrorBroken = 0.9f, kFallAirRough = 0.30f;
static const int kFallRibbonPeriods = 4;  // 1 / kFallRibbonRate: kStrandCells / 4 closes on itself at the hour
// White water's filaments (fall_filaments): kFilamentOctaves fields of thread, the first kFilamentWide units across,
// each kFilamentNarrow of the one before and kFilamentFade of its weight, faster down the fall as they narrow (launch
// time at 1, 2, 4 times the strands' rate: the finer threads tear and run on faster); a thread is a field's ridge
// (1 - |2n - 1|) to kFilamentSharp, so it is thin with soft sides, never a cut edge.
static const uint kFilamentOctaves = 3u;
static const float kFilamentWide = 22.0f, kFilamentNarrow = 0.42f, kFilamentFade = 0.62f, kFilamentSharp = 2.5f,
                   kFilamentSharpHeart = 1.0f;
static const float kFallImpactShare = 0.2f, kFallImpactLeast = 150.0f, kFallImpactMost = 600.0f;
static const float kStrandWide = 30.0f, kStrandTime = 0.4f, kStrandFine = 0.37f, kStrandSoft = 0.1f;
static const int kStrandCells = 9000;  // 3600 s (g_stage.z's hour) / kStrandTime
// Clumps: a torn strand is no even rope but lumps of water and air that ride down it, laid in launch time (kClumpTime
// seconds a cell, kClumpWide units across) so they run down at the water's speed and stretch as they fall. They swing a
// strand's cover by kClumpCover and its white by kClumpWhite: without them the strands were fixed vertical bars (owner
// 12-17: "vertically streaked").
static const float kClumpTime = 0.08f, kClumpWide = 90.0f, kClumpCover = 0.12f, kClumpWhite = 0.5f;
static const int kClumpCells = 45000;  // 3600 s / kClumpTime
// sea_noise with its second axis closing on itself every `period` cells.
float fall_strand_noise(float2 p, int period) {
    const float2 cell = floor(p);
    float2 f = p - cell;
    f = f * f * (3.0f - 2.0f * f);
    const int2 c = int2(cell);
    float corner[4];
    [loop] for (uint k = 0u; k < 4u; ++k) {
        const int y = ((c.y + int(k >> 1u)) % period + period) % period;
        uint h = uint(c.x + int(k & 1u)) * 0x8DA6B343u ^ uint(y) * 0xD8163841u;
        h ^= h >> 15u;
        h *= 0x2C1B3C6Du;
        h ^= h >> 12u;
        corner[k] = float(h & 0xFFFFu) / 65535.0f;
    }
    return lerp(lerp(corner[0], corner[1], f.x), lerp(corner[2], corner[3], f.x), f.y);
}
// The strands' field at `across` units over the sheet, its cells `cells` of launch time from the clock's start: 0 to 1.
float fall_strands(float across, float cells, float wide) {
    const float x = across / wide;
    return 0.64f * fall_strand_noise(float2(x + 5.3f, cells), kStrandCells) +
           0.36f * fall_strand_noise(float2(x / kStrandFine + 71.9f, 2.0f * cells + 3.0f), 2 * kStrandCells);
}
// The white water's threads at `x` units across the sheet, `cells` of launch time: 0 to 1. `band`, the ribbon's churn
// (0 to 1), thickens them, its ridges' power from kFilamentSharp to kFilamentSharpHeart: wider threads at a ribbon's
// heart, a few fine ones at its edge, clear water between them everywhere. The brightest octave's thread at a point
// (each octave a fainter, finer one), not their mean: a mean of the octaves blurred the threads into a grey, and threads
// thickened by a gain merged into solid white masses with clear holes between, dark blotches on Honeyhive's fall (12-17).
float fall_filaments(float x, float cells, float band) {
    const float sharp = lerp(kFilamentSharp, kFilamentSharpHeart, band);
    float threads = 0.0f, wide = kFilamentWide, amp = 1.0f, rate = 1.0f;
    [unroll] for (uint o = 0u; o < kFilamentOctaves; ++o) {
        const int period = kStrandCells * int(rate);  // closes on itself each hour at every rate
        const float n = fall_strand_noise(float2(x / wide + 13.3f * float(o + 1u), rate * cells + 7.1f * float(o)), period);
        threads = max(threads, amp * pow(saturate(1.0f - abs(2.0f * n - 1.0f)), sharp));
        wide *= kFilamentNarrow;
        amp *= kFilamentFade;
        rate *= 2.0f;
    }
    return threads;
}
// Where a fall strikes the water it falls into (its plunge): the share of a point of that water (`p`, rt_wave_world)
// its white water covers, 0 to 1. A plunging jet carries air under and the air rises about where it strikes (Ervine and
// Falvey 1987): white water densest along the foot's line (s = drop: the receiving water's surface, water_pak.cpp
// rt_fall_meets_water) on the receiving surface and broken into patches away from it, carried outward as it boils. Its
// reach out from the sheet is kFallPlungeReach of the jet's width at its foot (the sheet spread kFallJetSpread a side a
// unit past its tear, as fall_water_of's layers), kFallPlungeLeast at least; along the lip's width, rounded past its
// ends; within that reach of the foot's level. A plunge laid up the sheet's lower part to hide where a pool stood above
// the authored foot only spread foam over the pool (owner 12-18): the foot is the water's surface instead. Its density falls off as a
// Gaussian of the reach; a point is white where a field of two octaves (kFallPlungeCell, kFallPlungeFine units, drifting
// outward kFallPlungeDrift units a second, each closing on itself at the clock's hour) passes 1 less that density, so
// the foot's line is whole and its edge patches. Without it the receiving water met the sheet at a hard line where the
// sheet runs on under it, clear water over a dark bed: Honeyhive's diagonal cut at its foot (12-17). None where no fall
// is bound.
static const float kFallPlungeReach = 0.75f, kFallPlungeLeast = 24.0f, kFallPlungeEdge = 0.25f;
static const float kFallPlungeCell = 15.0f, kFallPlungeFine = 6.0f, kFallPlungeDrift = 25.0f;
static const int kFallPlungeCells = 6000, kFallPlungeFineCells = 15000;  // drift x 3600 s / each cell: whole periods
float fall_plunge(float3 p) {
    uint width, count;
    g_falls.GetDimensions(width, count);
    if (count == 0u || width < 4u) {
        return 0.0f;
    }
    const FallPlace f = fall_place(p);
    const float tear = kFallWholeShare * f.breakup;
    const float jet = f.thick + 2.0f * kFallJetSpread * max(f.drop - tear, 0.0f);
    const float reach = max(kFallPlungeReach * jet, kFallPlungeLeast);
    const float past_end = max(abs(f.at.x) - f.half_width, 0.0f);
    const float off = length(float2(f.at.y, past_end)) / reach;
    const float level = 1.0f - smoothstep(0.5f * reach, reach, abs(f.at.z - f.drop));
    const float dense = level * exp(-2.0f * off * off);
    // Carried away from the sheet: the field's second axis is the distance out less the drift.
    const float out_ = abs(f.at.y) - kFallPlungeDrift * g_stage.z;
    const float coarse = fall_strand_noise(float2(f.at.x / kFallPlungeCell, out_ / kFallPlungeCell), kFallPlungeCells);
    const float fine = fall_strand_noise(float2(f.at.x / kFallPlungeFine + 17.3f, out_ / kFallPlungeFine), kFallPlungeFineCells);
    const float field = 0.65f * coarse + 0.35f * fine;
    return dense > 0.0f ? saturate((field - (1.0f - dense)) / kFallPlungeEdge) : 0.0f;
}

FallWater fall_water_of(FallPlace f, float across) {
    const float s = f.at.z;
    const float tear = kFallWholeShare * f.breakup;
    const float broken = saturate((s - tear) / max(f.breakup - tear, 1.0f));
    const float spread = saturate((s - f.breakup) / (2.0f * f.breakup));
    const float layer = 1.0f - (1.0f - kFallCoverBroken) * broken - (kFallCoverBroken - kFallCoverSpread) * spread;
    const float layers = max((f.thick + 2.0f * kFallJetSpread * max(s - tear, 0.0f)) / kFallStrand, 1.0f);
    const float cover = 1.0f - pow(max(1.0f - layer, 0.0f), layers);
    // The field's value above which a point is in a strand, so `cover` of the sheet is (the field's spread about its
    // middle some 0.2): a whole sheet 0.08 (all of it), spread strands 0.54.
    const float edge = 0.5f - 0.84f * (cover - 0.5f);
    const float time = fall_time(s, f.v0);
    const float cells = (g_stage.z - time) / kStrandTime;
    const float x = fall_braided(float2(across, f.v0 * (g_stage.z - time)));
    const float n = fall_strands(x, cells, kStrandWide * (1.0f + s / f.drop));
    // The clumps grow as the sheet tears: none on a whole sheet.
    const float clump = (fall_strand_noise(float2(x / kClumpWide + 17.1f, (g_stage.z - time) / kClumpTime), kClumpCells) - 0.5f) * broken;
    const float lumped = n + kClumpCover * clump;
    FallWater w;
    w.water = smoothstep(edge - kStrandSoft, edge + kStrandSoft, lumped);
    // White water in ribbons of filaments: a ribbon (kFallRibbonWide units across, laid in launch time as the strands are,
    // swung by the clumps) is where the water churns, rising smoothly over kFallRibbonRise from kFallRibbonFrom, and
    // inside it the white is threads (fall_filaments), clear water between them. White water is water: it covers what is
    // behind (on a strand's thin edge alone it was half what is behind, grey slivers). Replaced (TO-PEER Batch A): one
    // band field over a hard threshold, streaked by a second, cut flat-edged ribbons and round grey blobs; and before
    // that a white haze over every strand read as grey soup (owner 12-17).
    // Laid at a quarter of the strands' launch time, so a ribbon runs long down the fall (at a half it was nearly round:
    // round clear holes in Honeyhive's white water), its period a quarter of the hour's cells, so it closes on itself
    // at the hour as the strands do (at kStrandCells it jumped from half its period back to 0 there, a seam each hour).
    const float ribbon = fall_strand_noise(float2(x / kFallRibbonWide + 41.7f, kFallRibbonRate * cells), kStrandCells / kFallRibbonPeriods);
    // Its air by its way down from the lip; with no fall bound, by how far it is torn.
    const float air = f.aeration_length > 0.0f ? 1.0f - exp(-max(s, 0.0f) / f.aeration_length) : broken;
    const float churn = air * (ribbon + kClumpWhite * clump);
    const float impact_height = clamp(kFallImpactShare * f.drop, kFallImpactLeast, kFallImpactMost);
    const float impact = smoothstep(f.drop - impact_height, f.drop, s);
    const float band = max(smoothstep(kFallRibbonFrom, kFallRibbonFrom + kFallRibbonRise, churn), impact);
    w.white = kFallRibbonWhite * band * max(fall_filaments(x, cells, band), kFallDeepWhite * air * air);
    w.white = max(w.white, kFallSprayWhite * air * air * fall_filaments(x, cells, air));
    w.air = air;
    w.water = max(w.water, w.white);
    w.water = lerp(w.water, 1.0f, 0.85f * impact);
    w.broken = max(broken, impact);
    w.way = max(f.thick * f.v0 / sqrt(f.v0 * f.v0 + 2.0f * kWaterGravity * max(s, 0.0f)), kFallStrand);
    return w;
}
// At `p`, its face `n`, both the world's: a curtain's face across its lip, its side along it, blended.
FallWater fall_water_at(float3 p, float3 n) {
    const FallPlace f = fall_place(p);
    const float faces = fall_faces_out(f, n);
    FallWater w;
    w.water = 0.0f;
    w.white = 0.0f;
    w.broken = 0.0f;
    w.air = 0.0f;
    w.way = kFallStrand;
    [branch] if (faces > 0.0f) {
        const FallWater a = fall_water_of(f, f.at.x);
        w.water += faces * a.water;
        w.white += faces * a.white;
        w.broken += faces * a.broken;
        w.air += faces * a.air;
        w.way = a.way;
    }
    [branch] if (faces < 1.0f) {
        const FallWater b = fall_water_of(f, f.at.y + kFallPhaseSeed.y);
        w.water += (1.0f - faces) * b.water;
        w.white += (1.0f - faces) * b.white;
        w.broken += (1.0f - faces) * b.broken;
        w.air += (1.0f - faces) * b.air;
        w.way = b.way;
    }
    return w;
}
// Its face's roughness: a whole sheet's polished water, a torn one's strands rougher, never its white water's (that
// scatters; it is no rough mirror).
// The traced lip kTracedLipRough (the raster's 0.05, kFallRoughnessLip, is one sample's; traced at 0.05 each of a
// curved lip's few facets was a sharp mirror of its own).
static const float kFallStrandRough = 0.05f, kTracedLipRough = 0.03f;  // glossy water, as the lagoon's (0.15 / 0.10 read matte)
float fall_sheet_roughness(FallWater w) {
    return lerp(lerp(kTracedLipRough, kFallStrandRough, w.broken), kFallAirRough, w.air * w.air);
}
// The share of a point a crisp mirror lies over: its water that is not white (an air gap and white water mirror nothing).
float fall_mirror_share(FallWater w) {
    return w.water * (1.0f - w.white);
}
#endif

#endif
