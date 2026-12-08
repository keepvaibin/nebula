// SPDX-License-Identifier: GPL-3.0-only
// The sea's waves: one field for every pass that meets water (rt_surface.hlsl the surface's normals, rt_transmit.hlsl
// what is seen through it from above and from below, rt_common.hlsli the caustics on the bed), so the mirror, the
// refraction and the light on the bed move as one.
#ifndef NEBULA_RT_WAVES_HLSLI
#define NEBULA_RT_WAVES_HLSLI

#include "rt_frame.hlsli"

// The sea's waves under ray tracing, every body of water alike: a height field of kSeaWaves directional waves, a
// wind sea's equilibrium range (elevation spectrum k^-3: each wave the same slope variance, its length a geometric step
// below the last's and jittered inside its step, so no two are commensurate and the field never repeats as a grid),
// their crests' ways spread evenly over the half turn, all running downwind (+x) (the golden ratio's sequence down
// the lengths, so every run of lengths crosses every way: spread about one wind, three quarters of them within 45
// degrees of it, Beach Bowl's shallows showed ruled parallel lines), each its
// own phase, moving by deep water's dispersion (omega^2 = g k, g kSeaGravity units a second squared: longer waves run faster) on the game's time.
// Lengths 920 units (some six Marios) down to 35; the slopes sum to 0.17 root mean square, a light breeze's over open
// water (Cox and Munk 1954: slope variance 0.003 + 0.00512 U, U 5 m/s): the mirror and the bed seen through the water
// bend as a calm sea's do. Table: lengths, steepness and phases a fixed seed's; way i at (0.5 + 0.618 i) mod 1 of the half turn.
// `at`: the point on one of the mesh's three planes, in its units (sea_field), so the waves stand still on the water
// as the eye moves. The slope (dh/da, dh/db). A wave shorter than kWaveFootprints pixels' footprints (`pixel`, units)
// fades out over the next doubling, and the slope it no longer gives goes to `variance` (half its steepness squared a
// sine: the roughness, Toksvig): no shimmer where a pixel holds many waves, and the far sea's mirror blurs as it does
// in life.
static const uint kSeaWaves = 32u;
static const float kSeaGravity = 980.0f;  // a unit a centimetre: Mario stands some 160 units
static const float kWaveFootprints = 4.0f;
static const float4 kSeaWave[kSeaWaves] = {
    // x, y: direction on the water's plane (downwind, +x, within a half turn); z: length (units); w: steepness (a k)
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
// The field on a plane: the slope (dh/da, dh/db), its curvature (d2h/da2, d2h/dadb, d2h/db2) for the caustics, and
// the slope variance the footprint's filter took away. The current (g_water.zw, units a second along the plane)
// carries the whole field along a river or a ring of water.
void sea_waves_at(float2 at, float pixel, float calm, out float2 slope, out float3 curvature, out float variance) {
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
    [unroll] for (uint i = 0u; i < kSeaWaves; ++i) {
        const float4 wave = kSeaWave[i];
        const float k = 6.2831853f / wave.z;
        const float omega = sqrt(kSeaGravity * k);
        const float kept = saturate(wave.z / (kWaveFootprints * max(pixel, 1e-3f)) - 1.0f);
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
float2 sea_waves(float2 at, float pixel, float calm, out float variance) {
    float2 slope;
    float3 curvature;
    sea_waves_at(at, pixel, calm, slope, curvature, variance);
    return slope;
}

// The waves on any body of water, in its mesh's space, with no seam: the field on each of the mesh's three planes
// (x = 0, y = 0, z = 0; the level sea is the y plane's, the wind along x), each a slope on its plane, blended by how
// the surface faces them (the normal's components to the fourth power: triplanar, so a sphere, a ring or a wall of
// water takes waves all round and a level sea one plane's alone). `at` the point, `n` the smooth normal, both in the
// mesh's space; `pixel` the footprint in its units; `calm` the body's (sea_calm). The gradient (dh/dx, dh/dy, dh/dz); `variance` the slope the
// filter took away (sea_waves).
float3 sea_field(float3 at, float3 n, float pixel, float calm, out float variance) {
    float3 w = n * n;
    w *= w;
    w = max(w / (w.x + w.y + w.z) - 0.02f, 0.0f);
    w /= w.x + w.y + w.z;
    float3 gradient = float3(0.0f, 0.0f, 0.0f);
    variance = 0.0f;
    float v;
    if (w.y > 0.0f) {
        const float2 s = sea_waves(at.xz, pixel, calm, v);
        gradient += w.y * float3(s.x, 0.0f, s.y);
        variance += w.y * v;
    }
    if (w.x > 0.0f) {
        const float2 s = sea_waves(at.zy + float2(3719.0f, 1931.0f), pixel, calm, v);  // offset: the planes' waves unalike
        gradient += w.x * float3(0.0f, s.y, s.x);
        variance += w.x * v;
    }
    if (w.z > 0.0f) {
        const float2 s = sea_waves(at.xy + float2(-2659.0f, 4421.0f), pixel, calm, v);
        gradient += w.z * float3(s.x, s.y, 0.0f);
        variance += w.z * v;
    }
    return gradient;
}
// Falling water under ray tracing, every waterfall alike (kClassWaterFoam): a sheet of water falls fast and smooth,
// its surface drawn out along the fall into long glassy ribbons (the flow stretches every disturbance it carries),
// crossed by short chatter where the sheet breaks up as it speeds. A field on the sheet's own plane: `at` = (across,
// down) in units in the world (rt_surface.hlsl falls_at: the sheet's tangent along the fall, gravity's way on it), so the
// pattern stands on the fall as the eye moves and runs down it on the game's time.
//   ribbons: kFallRibbons waves whose crests run down the fall (their ways within kFallRibbonTurn of across), 140 units
//            down to 9, long along it; they move down with the water (kFallSpeed, faster for the shorter: the sheet
//            accelerates and its fine texture is its fastest part);
//   chatter: kFallChatter short waves (40 units to 6) whose crests lie across the fall, running down at the fall's
//            speed: the sheet's surface breaking as it falls.
// Each wave's height wanders along the fall (a noise drawn out kFallStretch times down it, moving with the water), so
// no ribbon runs the whole height and the sheet never shows a grid. A wave shorter than kWaveFootprints pixels'
// footprints fades over the next doubling, its slope going to `variance` (Toksvig, as the sea's): no shimmer, no acne.
// `foam`: the sheet's aerated streaks by the same flow (two noises drawn out down the fall, moving with it), 0 to 1,
// filtered to its mean (0.35) where a pixel holds many of them.
static const uint kFallRibbons = 8u, kFallChatter = 6u;
static const float kFallSpeed = 520.0f;    // units a second: a sheet some metres into its fall
static const float kFallStretch = 7.0f;    // a ribbon's run along the fall over its width
static const float kFallSteep = 0.11f;     // a ribbon's steepness (the chatter's half)
// The ribbons' ways about across, either side (radians): the flow draws every disturbance out down the fall. At 30
// degrees the short ribbons crossed each other into a diagonal hatch over Beach Bowl's sheet.
static const float kFallRibbonTurn = 0.15f;
float fall_hash(uint i) {
    uint h = i * 0x9E3779B9u + 0x7F4A7C15u;
    h ^= h >> 16u;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13u;
    return float(h & 0xFFFFu) / 65535.0f;
}
void fall_waves_at(float2 at, float pixel, out float2 slope, out float variance, out float foam) {
    slope = float2(0.0f, 0.0f);
    variance = 0.0f;
    const float seconds = g_stage.z;
    [unroll] for (uint i = 0u; i < kFallRibbons + kFallChatter; ++i) {
        const bool ribbon = i < kFallRibbons;
        const uint j = ribbon ? i : i - kFallRibbons;
        const float step = float(j) / float(ribbon ? kFallRibbons - 1u : kFallChatter - 1u);
        const float length_ = ribbon ? 140.0f * pow(9.0f / 140.0f, step) : 40.0f * pow(6.0f / 40.0f, step);
        const float jitter = (fall_hash(i * 3u + 1u) - 0.5f) * 0.3f;
        const float turn = ribbon ? (fall_hash(i * 3u) - 0.5f) * 2.0f * kFallRibbonTurn : 1.5708f + (fall_hash(i * 3u) - 0.5f) * 0.9f;
        const float2 way = float2(cos(turn), sin(turn));
        const float k = 6.2831853f / (length_ * (1.0f + jitter));
        const float speed = kFallSpeed * (ribbon ? 1.0f + 0.6f * step : 1.3f);
        const float2 moving = at - float2(0.0f, speed * seconds);
        // The wave's height wandering along the fall (and across, a little), carried down with the water.
        const float2 cell = float2(moving.x / (length_ * 2.0f), moving.y / (length_ * kFallStretch)) + float2(13.1f, 7.7f) * float(i);
        const float steep = kFallSteep * (ribbon ? 1.0f : 0.5f) * (0.25f + 1.5f * sea_noise(cell));
        const float kept = saturate(length_ / (kWaveFootprints * max(pixel, 1e-3f)) - 1.0f);
        if (kept > 0.0f) {
            const float phase = k * dot(way, moving) + 6.2831853f * fall_hash(i * 3u + 2u);
            slope += kept * steep * cos(phase) * way;
        }
        variance += (1.0f - kept * kept) * 0.5f * steep * steep;
    }
    const float2 run = at - float2(0.0f, kFallSpeed * 1.2f * seconds);
    const float streaks = 0.6f * sea_noise(float2(run.x / 28.0f, run.y / 260.0f)) + 0.4f * sea_noise(float2(run.x / 75.0f + 31.0f, run.y / 520.0f));
    foam = lerp(0.35f, smoothstep(0.45f, 0.8f, streaks), saturate(28.0f / (2.0f * max(pixel, 1e-3f))));
}

// The waves' curvature on the plane a surface faces most (its mesh's space; `n` its normal there), as sea_field
// places the planes: (d2h/da2, d2h/dadb, d2h/db2). `pixel`: the footprint the caustic is seen at (waves shorter than
// it focus nothing that shows).
float3 sea_curvature(float3 at, float3 n, float pixel, float calm) {
    const float3 a = abs(n);
    const float2 plane = a.y >= a.x && a.y >= a.z ? at.xz : a.x >= a.z ? at.zy + float2(3719.0f, 1931.0f) : at.xy + float2(-2659.0f, 4421.0f);
    float2 slope;
    float3 curvature;
    float variance;
    sea_waves_at(plane, pixel, calm, slope, curvature, variance);
    return curvature;
}

#endif
