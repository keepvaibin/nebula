// SPDX-License-Identifier: GPL-3.0-only
// The sea's waves: one field for every pass that meets water (rt_surface.hlsl the surface's normals, rt_transmit.hlsl
// what is seen through it from above and from below, rt_common.hlsli the caustics on the bed), so the mirror, the
// refraction and the light on the bed move as one.
#ifndef NEBULA_RT_WAVES_HLSLI
#define NEBULA_RT_WAVES_HLSLI

#include "rt_frame.hlsli"
// The water's shared optics (Fresnel, Beer-Lambert, Henyey-Greenstein, R1, the falls' flow and aeration): one model
// for the tracer and the raster's water (runtime/shaders/water).
#include "../water/water_optics.hlsli"

// The sea's waves under ray tracing, every body of water alike: a height field of kSeaWaves directional waves, a
// wind sea's equilibrium range (elevation spectrum k^-3: each wave the same slope variance, its length a geometric step
// below the last's and jittered inside its step, so no two are commensurate and the field never repeats as a grid),
// their crests' ways spread evenly over the half turn, all running downwind (+x) (the golden ratio's sequence down
// the lengths, so every run of lengths crosses every way: spread about one wind, three quarters of them within 45
// degrees of it, Beach Bowl's shallows showed ruled parallel lines), each its
// own phase, moving by deep water's dispersion (omega^2 = g k, g kSeaGravity units a second squared: longer waves run faster) on the game's time.
// Lengths 920 units (some six Marios) down to 35, under kSeaSwells swells of 3400 to 1150 units from the same wind
// (within 25 degrees of it, gentler, 0.03 steep), so the far sea keeps broad rollers where the wind sea's waves are
// shorter than its pixels; the slopes sum to 0.175 root mean square, a light breeze's over open water (Cox and Munk
// 1954: slope variance 0.003 + 0.00512 U, U 5 m/s): the mirror and the bed seen through the water bend as a calm sea's do. Table: lengths, steepness and phases a fixed seed's; way i at (0.5 + 0.618 i) mod 1 of the half turn.
// `at`: the point on one of the mesh's three planes, in its units (sea_field), so the waves stand still on the water
// as the eye moves. The slope (dh/da, dh/db). A wave shorter than kWaveFootprints pixels' footprints (`pixel`, units)
// fades out over the next doubling, and the slope it no longer gives goes to `variance` (half its steepness squared a
// sine: the roughness, Toksvig): no shimmer where a pixel holds many waves, and the far sea's mirror blurs as it does
// in life. The footprint is an ellipse (sea_footprint): a grazing look stretches it along the look alone, and a wave
// is filtered by the footprint's extent along its own way, so the waves whose crests run toward the eye stay sharp to
// the horizon while those across the look fade; by the ellipse's longer axis every wave faded alike, and past some
// distance the sea fell flat in a ring about the eye.
static const uint kSeaSwells = 4u;
static const uint kSeaWaves = 32u + kSeaSwells;
static const float kSeaGravity = 980.0f;  // a unit a centimetre: Mario stands some 160 units
static const float kWaveFootprints = 4.0f;
static const float4 kSeaWave[kSeaWaves] = {
    // x, y: direction on the water's plane (downwind, +x, within a half turn); z: length (units); w: steepness (a k)
    // The swells: within 25 degrees of the wind, a geometric step of 0.71 between them, jittered.
    float4(0.9563f, 0.2924f, 3400.0f, 0.0300f),
    float4(0.9336f, -0.3584f, 2430.0f, 0.0300f),
    float4(0.9976f, 0.0698f, 1720.0f, 0.0300f),
    float4(0.9135f, 0.4067f, 1150.0f, 0.0300f),
    // The wind sea.
    float4(1.0000f, 0.0000f, 919.1f, 0.0425f),
    float4(0.3624f, -0.9320f, 786.3f, 0.0425f),
    float4(0.7374f, 0.6755f, 757.6f, 0.0425f),
    float4(0.8968f, -0.4425f, 658.1f, 0.0425f),
    float4(0.0874f, 0.9962f, 594.0f, 0.0425f),
    float4(0.9601f, 0.2795f, 533.1f, 0.0425f),
    float4(0.6084f, -0.7936f, 475.5f, 0.0425f),
    float4(0.5192f, 0.8547f, 436.4f, 0.0425f),
    float4(0.9847f, -0.1742f, 400.7f, 0.0425f),
    float4(0.1945f, -0.9809f, 366.4f, 0.0425f),
    float4(0.8438f, 0.5367f, 326.7f, 0.0425f),
    float4(0.8060f, -0.5919f, 286.5f, 0.0425f),
    float4(0.2596f, 0.9657f, 265.2f, 0.0425f),
    float4(0.9942f, 0.1080f, 233.4f, 0.0425f),
    float4(0.4609f, -0.8874f, 204.0f, 0.0425f),
    float4(0.6601f, 0.7512f, 187.9f, 0.0425f),
    float4(0.9393f, -0.3430f, 167.7f, 0.0425f),
    float4(0.0207f, -0.9998f, 158.4f, 0.0425f),
    float4(0.9243f, 0.3816f, 137.6f, 0.0425f),
    float4(0.6906f, -0.7233f, 120.7f, 0.0425f),
    float4(0.4238f, 0.9057f, 110.8f, 0.0425f),
    float4(0.9978f, -0.0668f, 98.3f, 0.0425f),
    float4(0.2993f, -0.9542f, 90.1f, 0.0425f),
    float4(0.7809f, 0.6247f, 85.3f, 0.0425f),
    float4(0.8652f, -0.5014f, 74.8f, 0.0425f),
    float4(0.1538f, 0.9881f, 69.6f, 0.0425f),
    float4(0.9767f, 0.2147f, 58.7f, 0.0425f),
    float4(0.5540f, -0.8325f, 54.5f, 0.0425f),
    float4(0.5751f, 0.8181f, 50.7f, 0.0425f),
    float4(0.9709f, -0.2396f, 45.6f, 0.0425f),
    float4(0.1285f, -0.9917f, 39.2f, 0.0425f),
    float4(0.8777f, 0.4791f, 35.5f, 0.0425f),
};
static const float kSeaPhase[kSeaWaves] = {
    0.8731f, 4.1187f, 5.6402f, 2.2549f,
    2.5417f, 2.0214f, 0.0412f, 6.2296f, 3.2735f, 5.2301f, 2.7313f, 2.9287f,
    3.6394f, 3.0527f, 1.5669f, 2.4679f, 2.8295f, 5.1364f, 1.9897f, 2.4458f,
    5.6042f, 4.6238f, 5.8538f, 0.4385f, 0.1526f, 4.3898f, 4.3694f, 1.9047f,
    6.0301f, 0.0457f, 0.4596f, 3.1574f, 3.5181f, 4.1028f, 1.5276f, 4.1594f,
};
// Value noise on the plane, 0 to 1, smooth (a cell a unit; an integer hash a corner: no sine of large numbers).
float sea_noise(float2 p) {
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
// A sea is never the same twice across it: gusts make calm and rough patches (each third of the bands, longest to
// shortest, by its own noise kSeaPatch units across: 0.35 to 1.65 of its height, 1 on the mean, so the sea's slope
// is kept), and the crests wander (the plane's coordinates bent kSeaBend units by a noise kSeaWander across, drifting
// slowly on the game's time): the sum of fixed waves shows no repeat and no ruled line at any distance.
static const float3 kSeaPatch = float3(6000.0f, 2400.0f, 900.0f);
static const float kSeaWander = 3000.0f;
static const float kSeaBend = 260.0f;
// The body's calm (rt_water.tsv wave_scale: 1 the open sea, 0.25 to 0.45 a lagoon, a spring or a pool): its item's
// (word 15 bits 20-27, the record's byte 102 x 255), which the caller passes to the field; where the record gives none,
// the stage's (g_water.x; 0 unset: 1).
float sea_calm(uint word15) {
    const uint scale = word15 >> 20u & 255u;
    return scale != 0u ? float(scale) / 255.0f : (g_water.x > 0.0f ? g_water.x : 1.0f);
}
// The crests a little sharper than a sine's (a Gerstner wave's: slopes steeper toward a crest, flatter in a trough):
// kSeaCrest the steepness share, mild, so no wave folds over.
static const float kSeaCrest = 0.6f;
// A pixel's footprint on the water: `pixel` its width across the look (units), `look` the look's way on the plane (a
// unit 2-vector; 0 for a footprint the same every way) and `stretch` its length along the look over its width (1 / cos
// of the look to the normal). Its extent along a wave's way `way`: the ellipse's half-axis there.
struct SeaFootprint {
    float pixel;
    float2 look;
    float stretch;
};
SeaFootprint sea_round(float pixel) {
    SeaFootprint f;
    f.pixel = pixel;
    f.look = float2(0.0f, 0.0f);
    f.stretch = 1.0f;
    return f;
}
float sea_extent(SeaFootprint f, float2 way) {
    const float along = dot(way, f.look);
    return f.pixel * sqrt(1.0f + (f.stretch * f.stretch - 1.0f) * along * along);
}
// The field on a plane: the slope (dh/da, dh/db), its curvature (d2h/da2, d2h/dadb, d2h/db2) for the caustics, and
// the slope variance the footprint's filter took away. The current (g_water.zw, units a second along the plane)
// carries the whole field along a river or a ring of water.
void sea_waves_at(float2 at, SeaFootprint footprint, float calm, out float2 slope, out float3 curvature, out float variance) {
    slope = float2(0.0f, 0.0f);
    curvature = float3(0.0f, 0.0f, 0.0f);
    variance = 0.0f;
    const float seconds = g_stage.z;  // the game's time: the same waves at every rate
    at -= g_water.zw * seconds;
    const float2 drift = seconds * float2(0.004f, 0.0027f);  // the patterns' slow drift, in their cells a second
    const float2 bend = float2(sea_noise(at / kSeaWander + drift), sea_noise(at / kSeaWander + float2(37.2f, 11.9f) - drift)) - 0.5f;
    const float2 place = at + 2.0f * kSeaBend * bend;
    float patch_[3];
    [unroll] for (uint b = 0u; b < 3u; ++b) {
        patch_[b] = 0.35f + 1.3f * sea_noise(at / kSeaPatch[b] + float2(17.0f * float(b), 5.0f * float(b)) + drift);
    }
    // Looped, not unrolled (RTQA-051): unrolled, each of a pass's wave fields was 32 copies of the sum, six fields in
    // water transmit's code (the bed's caustic and the sun's through the water, each over three planes).
    [loop] for (uint i = 0u; i < kSeaWaves; ++i) {
        const float4 wave = kSeaWave[i];
        const float k = 6.2831853f / wave.z;
        const float omega = sqrt(kSeaGravity * k);
        const float kept = saturate(wave.z / (kWaveFootprints * max(sea_extent(footprint, wave.xy), 1e-3f)) - 1.0f);
        const float steep = wave.w * patch_[min(i * 3u / kSeaWaves, 2u)] * calm;
        if (kept > 0.0f) {
            const float phase = k * dot(wave.xy, place) - omega * seconds + kSeaPhase[i];
            const float c = cos(phase), s = sin(phase);
            slope += kept * steep * c / max(1.0f - kSeaCrest * steep * s, 0.5f) * wave.xy;
            curvature += kept * (-steep * k * s) * float3(wave.x * wave.x, wave.x * wave.y, wave.y * wave.y);
        }
        variance += (1.0f - kept * kept) * 0.5f * steep * steep;
    }
}
float2 sea_waves(float2 at, SeaFootprint footprint, float calm, out float variance) {
    float2 slope;
    float3 curvature;
    sea_waves_at(at, footprint, calm, slope, curvature, variance);
    return slope;
}

// The waves on any body of water, in its mesh's space, with no seam: the field on each of the mesh's three planes
// (x = 0, y = 0, z = 0; the level sea is the y plane's, the wind along x), each a slope on its plane, blended by how
// the surface faces them (the normal's components to the fourth power: triplanar, so a sphere, a ring or a wall of
// water takes waves all round and a level sea one plane's alone). `at` the point, `n` the smooth normal, both in the
// mesh's space; `pixel` the footprint's width across the look in its units, `look` the look's way in the same space (0:
// a round footprint) and `stretch` the footprint's length along it over its width; `calm` the body's (sea_calm). The
// gradient (dh/dx, dh/dy, dh/dz); `variance` the slope the filter took away (sea_waves).
// The planes' weights (x = 0, y = 0, z = 0) for a surface of normal `n`: its components to the fourth power, a plane
// under 2 % none, the rest summing to 1.
float3 sea_weights(float3 n) {
    float3 w = n * n;
    w *= w;
    w = max(w / (w.x + w.y + w.z) - 0.02f, 0.0f);
    return w / (w.x + w.y + w.z);
}
// The three planes in the order y (the level sea's: a = x, b = z), x (a = z, b = y), z (a = x, b = y), each offset so
// the planes' waves are unalike: plane p's coordinates on it and its weight (sea_plane). One call to the waves in a
// loop over them (RTQA-051: three calls were three copies of the sum).
float2 sea_plane(float3 at, float3 w, uint p, out float weight) {
    weight = p == 0u ? w.y : p == 1u ? w.x : w.z;
    return p == 0u ? at.xz : p == 1u ? at.zy + float2(3719.0f, 1931.0f) : at.xy + float2(-2659.0f, 4421.0f);
}
float3 sea_field(float3 at, float3 n, float pixel, float3 look, float stretch, float calm, out float variance) {
    const float3 w = sea_weights(n);
    float3 gradient = float3(0.0f, 0.0f, 0.0f);
    variance = 0.0f;
    [loop] for (uint p = 0u; p < 3u; ++p) {
        float weight;
        const float2 on = sea_plane(at, w, p, weight);
        if (weight > 0.0f) {
            float v;
            // The look on this plane, in its (a, b) as sea_plane lays them.
            const float2 way = p == 0u ? look.xz : p == 1u ? look.zy : look.xy;
            const float way_length = length(way);
            SeaFootprint footprint = sea_round(pixel);
            footprint.look = way_length > 1e-3f ? way / way_length : float2(0.0f, 0.0f);
            footprint.stretch = stretch;
            const float2 s = sea_waves(on, footprint, calm, v);
            gradient += weight * (p == 0u ? float3(s.x, 0.0f, s.y) : p == 1u ? float3(0.0f, s.y, s.x) : float3(s.x, s.y, 0.0f));
            variance += weight * v;
        }
    }
    return gradient;
}
// The waves' curvature on a surface (its mesh's space; `n` its normal there), of the same field sea_field gives:
// each plane's (d2h/da2, d2h/dadb, d2h/db2) set in space, summed by sea_weights, and read on the surface's tangent
// plane along two ways across it (t1, t2: (t1.H.t1, t1.H.t2, t2.H.t2)). Its determinant and trace, all the caustics
// read, are the same whichever two ways. By the one plane the surface faced most the curvature jumped where the
// facing changed plane: Bonefin's and Buoy Base's ball seas showed a caustic seam and a wave step along three great
// circles, where their waves (sea_field) blend. `pixel`: the footprint the caustic is seen at (waves shorter than it
// focus nothing that shows).
float3 sea_curvature(float3 at, float3 n, float pixel, float calm) {
    const float3 w = sea_weights(n);
    float2 slope;
    float3 h;
    float variance;
    float3x3 hessian = float3x3(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    [loop] for (uint p = 0u; p < 3u; ++p) {  // sea_plane's order: y (a = x, b = z), x (a = z, b = y), z (a = x, b = y)
        float weight;
        const float2 on = sea_plane(at, w, p, weight);
        if (weight > 0.0f) {
            sea_waves_at(on, sea_round(pixel), calm, slope, h, variance);
            hessian += weight * (p == 0u ? float3x3(h.x, 0.0f, h.y, 0.0f, 0.0f, 0.0f, h.y, 0.0f, h.z)
                                 : p == 1u ? float3x3(0.0f, 0.0f, 0.0f, 0.0f, h.z, h.y, 0.0f, h.y, h.x)
                                           : float3x3(h.x, h.y, 0.0f, h.y, h.z, 0.0f, 0.0f, 0.0f, 0.0f));
        }
    }
    const float3 un = normalize(n);
    const float3 t1 = normalize(abs(un.y) < 0.9f ? cross(un, float3(0.0f, 1.0f, 0.0f)) : cross(un, float3(1.0f, 0.0f, 0.0f)));
    const float3 t2 = cross(un, t1);
    const float3 h1 = mul(hessian, t1), h2 = mul(hessian, t2);
    return float3(dot(t1, h1), dot(t1, h2), dot(t2, h2));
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
