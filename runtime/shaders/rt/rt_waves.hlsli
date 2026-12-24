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
// bound the view is null, its height 0.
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
    float half_width;        // half its lip's width, units (0 for a jet)
    float launched;          // when the water here left the lip, or the jet's mouth, seconds of the clock
    bool jet;                // a fountain's column, not a fall
};
// A fall's sheet is thicker than kFallThinnest. Falling water on no fall of the stage's (kFallOffMost units off every one: they all
// have their lip and foot, fluid.tsv) is a fountain's column: a tube of water full of air that rises at kJetSpeed, whole, its rim torn foam.
static const float kFallThinnest = 18.0f, kFallOffMost = 400.0f, kJetSpeed = 900.0f, kJetGrain = 9.0f;
static const float kFallOffSpan = 4.0f;
// How long ago the water `s` units below a lip left it at `v0`, seconds: it gathers speed as a body falls.
float fall_time(float s, float v0) {
    return (sqrt(v0 * v0 + 2.0f * kWaterGravity * max(s, 0.0f)) - v0) / kWaterGravity;
}
FallPlace fall_place(float3 p) {
    FallPlace f = (FallPlace)0;
    uint width, count;
    g_falls.GetDimensions(width, count);
    f.jet = false;
    float best = kFallOffMost;
    [loop] for (uint i = 0u; i < (width < 4u ? 0u : min(count, kFallsMost)); ++i) {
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
            f.thick = max(d.z, kFallThinnest);
        }
    }
    f.launched = g_stage.z - fall_time(f.at.z, f.v0);
    if (best >= kFallOffMost) {
        const float3 up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(rt_world_dir(g_up.xyz)) : float3(0.0f, 1.0f, 0.0f);
        f.down = -up;
        f.across = normalize(abs(up.y) < 0.9f ? cross(up, float3(0.0f, 1.0f, 0.0f)) : cross(up, float3(1.0f, 0.0f, 0.0f)));
        f.out_ = cross(f.across, f.down);
        f.at = float3(dot(p, f.across), dot(p, f.out_), 0.0f);
        f.aeration_length = 0.0f;
        f.half_width = 0.0f;
        f.v0 = kJetSpeed;
        f.breakup = kFallOffMost;
        f.drop = kFallOffMost;
        f.thick = kFallThinnest;
        f.launched = g_stage.z - dot(p, up) / kJetSpeed;
        f.jet = true;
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
float fall_launch(FallPlace f) {
    return f.v0 * f.launched;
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
    const float grown = f.jet ? 1.0f : smoothstep(0.0f, kFallRibGrowth * kFallWholeShare * f.breakup, f.at.z);
    variance *= grown * grown;
    const float calm = 1.0f - kFallRibCalm * (f.aeration_length > 0.0f ? 1.0f - exp(-max(f.at.z, 0.0f) / f.aeration_length) : 0.0f);
    return grown * calm * slope * rsqrt(max(faces * faces + side * side, 0.5f));
}

// What a fall is at a point:
//   water   the share of the point the water covers. A sheet falls whole from its lip; past kFallWholeShare of its breakup
//           length (water_pak.h rt_fall_breakup, Horeni's nappe) it tears, first at its sides, and what lies between its
//           streaks is open air, all but kFallFilm of it.
//   white   the share of that water that is whitewater, scattering light: streaks (fall_streaks), long torn shapes that run
//           down with the water, stretched as it gathers speed. Air drawn in makes them, more the farther the water has
//           fallen (1 - exp(-s / L_a), the fall's own aeration length: water_pak.h, Vlachos 2010). A streak is thin froth
//           (kStreakHeart white) with a bright edge (kStreakEdge), where its water gathers in a rim.
//   broken  how far it is torn (0 a whole sheet, 1 apart): its face's roughness (fall_sheet_roughness), not its white.
//   way     the water a straight look crosses where it meets the sheet, units: the sheet at its lip thinned as it
//           speeds up (continuity: thick x v0 / v), a strand's at least.
// Where it strikes the water below (the last kFallImpactShare of its drop, kFallImpactLeast to kFallImpactMost units) the
// streaks close up into foam with a ragged upper edge, down to the water's surface where the sheet ends (rt_transmit.hlsl
// kFallFootTaper).
struct FallWater {
    float water, white, broken, way;
    float air;  // 0 to 1: how much air the sheet has taken up on its way down from the lip
};
static const float kFallJetSpread = 0.04f, kFallStrand = 18.0f;  // a broken jet's growth a side a unit (Ervine and Falvey 1987)
static const float kFallMirrorBroken = 0.9f, kFallAirRough = 0.30f;  // the share of a broken face's sharp mirror lost to the sky's mean
static const float kFallFilm = 0.25f, kFallImpactShare = 0.14f, kFallImpactLeast = 40.0f, kFallImpactMost = 260.0f;
// The streaks' field: three octaves, each kStreakWide grains across (a grain: a part of the lip's width, kStreakGrain) and
// kStreakTime seconds of launch long, of kStreakShare. The finest is the fibre of the froth too. A point is in a streak where the
// field passes kStreakLip at the lip, kStreakAir in water full of air; a second, fainter layer of them hangs behind the first.
static const uint kStreakOctaves = 3u;
static const float kStreakWide[kStreakOctaves] = {1.1f, 0.45f, 0.16f}, kStreakTime[kStreakOctaves] = {0.24f, 0.18f, 0.24f},
                   kStreakShare[kStreakOctaves] = {0.40f, 0.32f, 0.28f};
static const int kStreakCells[kStreakOctaves] = {15000, 20000, 15000};  // 3600 s (g_stage.z's hour) / kStreakTime
static const float kStreakGrain = 0.2f, kStreakGrainLeast = 5.0f, kStreakGrainMost = 40.0f;  // of half the lip's width; units
static const float kStreakLip = 0.57f, kStreakAir = 0.50f, kStreakFoot = 0.24f, kStreakSide = 0.14f, kStreakSoft = 0.03f;
static const float kStreakHeart = 0.62f, kStreakEdge = 0.95f, kStreakBehind = 0.38f, kStreakSpread = 0.12f;
static const float kStreakRaised = 1.8f;
static const float kFallSideWide = 40.0f;  // how far in from its sides a torn sheet frays, units
static const float kStreakTall = 0.12f;  // of a fall's drop, at most, in place of half its width: a low fall's slow water lays blots, not streaks
static const float kJetRimFrom = 0.4f, kJetRimTo = 0.8f;  // a jet's foamed rim, by its face's cosine to the eye
static const float kJetFrayFrom = 0.15f, kJetFrayTo = 0.6f;  // and where that rim frays, as a fall's sides do
// sea_noise with its second axis closing on itself every `period` cells, each column's cells begun at a time of its own: begun all at once,
// the streaks across a whole sheet ended in rows.
float fall_strand_noise(float2 p, int period) {
    const float column = floor(p.x);
    float side[2];
    [loop] for (uint k = 0u; k < 2u; ++k) {
        const uint seed = uint(int(column) + int(k)) * 0x8DA6B343u;
        const float y = p.y + float((seed >> 8u) & 0xFFFFu) / 65536.0f, cell = floor(y), f = y - cell;
        float corner[2];
        [loop] for (uint j = 0u; j < 2u; ++j) {
            uint h = seed ^ uint(((int(cell) + int(j)) % period + period) % period) * 0xD8163841u;
            h ^= h >> 15u;
            h *= 0x2C1B3C6Du;
            h ^= h >> 12u;
            corner[j] = float(h & 0xFFFFu) / 65535.0f;
        }
        side[k] = lerp(corner[0], corner[1], f * f * (3.0f - 2.0f * f));
    }
    const float x = p.x - column;
    return lerp(side[0], side[1], x * x * (3.0f - 2.0f * x));
}
// The streaks' field at `x` grains across the sheet, water that left its lip at `launched` seconds: x its value, 0 to 1 with 0.5 its
// middle, y its fibre. An octave under two pixels wide (`pixel` grains each) goes to its middle: a far fall neither crawls nor sparkles. Those left
// are raised by as much (kStreakRaised at most): with the fine ones alone gone the Observatory's fall was one flat grey band.
float2 fall_streaks(float x, float launched, float pixel) {
    float sum = 0.0f, n = 0.0f, whole = 0.0f, kept = 0.0f;
    [unroll] for (uint o = 0u; o < kStreakOctaves; ++o) {
        n = fall_strand_noise(float2(x / kStreakWide[o] + 17.3f * float(o + 1u), launched / kStreakTime[o]), kStreakCells[o]);
        const float gone = saturate(2.0f * pixel / kStreakWide[o] - 0.5f), share = kStreakShare[o] * (1.0f - gone);
        n = lerp(n, 0.5f, gone);
        sum += kStreakShare[o] * (n - 0.5f);
        whole += kStreakShare[o] * kStreakShare[o];
        kept += share * share;
    }
    return float2(0.5f + sum * min(sqrt(whole / max(kept, 1e-6f)), kStreakRaised), n);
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
    [branch] if (!(dense > 0.0f)) {
        return 0.0f;  // most of a sea: no noise to work out
    }
    // Carried away from the sheet: the field's second axis is the distance out less the drift.
    const float out_ = abs(f.at.y) - kFallPlungeDrift * g_stage.z;
    const float coarse = fall_strand_noise(float2(f.at.x / kFallPlungeCell, out_ / kFallPlungeCell), kFallPlungeCells);
    const float fine = fall_strand_noise(float2(f.at.x / kFallPlungeFine + 17.3f, out_ / kFallPlungeFine), kFallPlungeFineCells);
    const float field = 0.65f * coarse + 0.35f * fine;
    return saturate((field - (1.0f - dense)) / kFallPlungeEdge);
}

FallWater fall_water_of(FallPlace f, float across, float pixel, float facing) {
    const float s = max(f.at.z, 0.0f);
    const float tear = kFallWholeShare * f.breakup;
    const float grain = f.jet ? kJetGrain : clamp(kStreakGrain * min(f.half_width, kStreakTall * f.drop), kStreakGrainLeast, kStreakGrainMost);
    const float x = fall_braided(float2(across, fall_launch(f))) / (grain * (1.0f + kStreakSpread * s / f.drop));
    const float2 n = fall_streaks(x, f.launched, pixel / grain), behind = fall_streaks(1.3f * x + 41.7f, f.launched, pixel / grain);
    FallWater w;
    w.broken = saturate((s - tear) / max(f.breakup - tear, 1.0f));
    w.air = f.jet ? 1.0f : 1.0f - exp(-s / max(f.aeration_length, 1.0f));
    const float high = 2.0f * n.x * clamp(kFallImpactShare * f.drop, kFallImpactLeast, kFallImpactMost);
    const float impact = f.jet ? smoothstep(kJetRimTo, kJetRimFrom, facing) : smoothstep(f.drop - high, f.drop, s);
    const float side = f.jet ? smoothstep(kJetFrayTo, kJetFrayFrom, facing) : saturate(1.0f - (f.half_width - abs(f.at.x)) / min(kFallSideWide, 0.4f * max(f.half_width, 1.0f)));
    const float edge = lerp(kStreakLip, kStreakAir, w.air) - kStreakFoot * impact + kStreakSide * side * side * w.air;
    const float soft = kStreakSoft + 0.25f * pixel / grain, over = n.x - edge;
    const float streak = smoothstep(-soft, soft, over);
    const float bright = smoothstep(0.35f, 0.75f, n.y) * (1.0f - 0.4f * smoothstep(0.05f, 0.2f, over));
    w.white = streak * max(lerp(kStreakHeart, kStreakEdge, bright), kStreakEdge * impact);
    w.white = max(w.white, kStreakBehind * smoothstep(-soft, 2.0f * soft, behind.x - edge) * (0.5f + behind.y));
    w.water = max(w.white, lerp(1.0f, kFallFilm * (1.0f - side), max(w.broken, side * w.air)));
    w.broken = max(w.broken, impact);
    w.way = max(f.thick * f.v0 / sqrt(f.v0 * f.v0 + 2.0f * kWaterGravity * s), kFallStrand);
    return w;
}
// `pixel`: the pixel there, units; `facing`: its face's cosine to the eye. At `p`, its face `n`, both the world's: a curtain's face across its lip, its side along it, blended.
FallWater fall_water_at(float3 p, float3 n, float pixel, float facing) {
    const FallPlace f = fall_place(p);
    const float faces = fall_faces_out(f, n);
    FallWater w;
    w.water = 0.0f;
    w.white = 0.0f;
    w.broken = 0.0f;
    w.air = 0.0f;
    w.way = kFallStrand;
    [branch] if (faces > 0.0f) {
        const FallWater a = fall_water_of(f, f.at.x, pixel, facing);
        w.water += faces * a.water;
        w.white += faces * a.white;
        w.broken += faces * a.broken;
        w.air += faces * a.air;
        w.way = a.way;
    }
    [branch] if (faces < 1.0f) {
        const FallWater b = fall_water_of(f, f.at.y + kFallPhaseSeed.y, pixel, facing);
        w.water += (1.0f - faces) * b.water;
        w.white += (1.0f - faces) * b.white;
        w.broken += (1.0f - faces) * b.broken;
        w.air += (1.0f - faces) * b.air;
        w.way = b.way;
    }
    return w;
}
// A splash's sheet (a mesh of falling water the game cuts by an alpha test: the crown a body throws up as it goes in). What the
// test left of it is flecks of white water.
FallWater fall_flecks() {
    FallWater w;
    w.white = kStreakEdge;
    w.water = 1.0f;
    w.broken = 1.0f;
    w.air = 1.0f;
    w.way = kFallStrand;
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
