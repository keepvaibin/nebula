// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the water shaders share (audit 03 §5.3, §11.7): the game's constants, the gameplay height functions (W0, from
// the game's own constants, never fed back), the player-zone cap (T4), the depth field and the ripple grids' reads.
// Each function here is the twin of the C++ in runtime/src/render/water (water_waves.cpp, water_geometry.cpp), whose
// unit tests (water_tests.cpp) hold the numbers.
//
// Compile rule (tools/dev/compile_rt_shaders.py's): dxc -HV 2021 -O3 -WX; DXIL cs_6_6; SPIR-V -spirv
// -fspv-target-env=vulkan1.2 -fvk-t-shift 0 all -fvk-s-shift 100 all -fvk-u-shift 200 all -fvk-b-shift 300 all
// -DNEBULA_VULKAN=1. A written image names its format for Vulkan (WATER_FORMAT); Direct3D 12 takes it from the view.
#ifndef NEBULA_WATER_COMMON_HLSLI
#define NEBULA_WATER_COMMON_HLSLI

#if defined(NEBULA_VULKAN)
#define WATER_FORMAT(name) [[vk::image_format(#name)]]
#else
#define WATER_FORMAT(name)
#endif

static const float kWaterPi = 3.14159265358979f;
static const float kWaterGravity = 981.0f;           // units/s^2 (water_types.h kGravity)
static const float kWaveLoopSeconds = 256.0f;   // water_waves.h: every wave turns a whole number of times in it
static const float kWaterIor = 1.333f;
static const uint kFftSize = 256u;
static const uint kCascades = 3u;
static const float3 kCascadeTiles = float3(1931.0f, 397.0f, 83.0f);  // WaveSpectrum::kTiles
static const float kChoppiness = 0.8f;

static const uint kRippleSize = 512u;
static const float kRippleTexel = 4.0f;
static const float kWakeTexel = 16.0f;
static const uint kRippleTile = 16u;
static const uint kRippleHalo = 2u;
static const uint kIceTilesMost = 20u;               // MarioActor cIceStepNum
static const uint kContactsMost = 32u;           // water_gpu_pass.h

static const float kPlayerZone = 600.0f;
static const float kPlayerZoneFade = 600.0f;
static const float kDetailCapMax = 12.0f;
static const float kDetailCapDepth = 0.2f;
static const float kWaterlineReserve = 0.995f;
static const float kBowlCurvature = 1.42e-3f;     // water_waves.h: the swell's own, all its waves at once
static const float kNoBedDepth = 1.0e6f;
static const float kDeepDepth = 4000.0f;             // the cook's 0xFFFF: no bed within reach
static const uint kDepthDeep = 0xFFFFu;

// ---------------------------------------------------------------------------------------------------------------
// Complex arithmetic (x real, y imaginary).

float2 cmul(float2 a, float2 b) { return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
float2 cconj(float2 a) { return float2(a.x, -a.y); }
float2 ctimes_i(float2 a) { return float2(-a.y, a.x); }
float2 cis(float a) {
    float s;
    float c;
    sincos(a, s, c);
    return float2(c, s);
}

// ---------------------------------------------------------------------------------------------------------------
// W0: the gameplay height functions.

// OceanBowlPoint::calcHeightStatic: sin((phaseX + 0.003 x) + 0.003 z) * 30 + sin(phaseZ + 0.003 z) * 40 (world x, z;
// the game moves the bowl's grid point along world Y by it).
// The long swell that runs through a bowl of sea under its wind waves (water_waves.h kSwell, which says why it is not the game's two
// sines): a wave a row, its wave vector over the world's x and z, its height, its turns in kWaveLoopSeconds. `clock` the waves' own.
static const uint kSwellWaves = 6u;
static const float kSwellScale = 2.1f;   // water_waves.h kSwellScale: every height by it
static const float4 kSwell[kSwellWaves] = {
    float4(0.0031396f, 0.0027537f, 2.9f, 82.0f),
    float4(-0.0032360f, 0.0041417f, 2.5f, 93.0f),
    float4(0.0058929f, -0.0030026f, 2.2f, 104.0f),
    float4(-0.0080047f, -0.0022953f, 1.7f, 116.0f),
    float4(0.0029084f, 0.0101431f, 1.2f, 131.0f),
    float4(0.0038861f, -0.0127107f, 0.9f, 147.0f),
};
float swell_phase(float4 wave, float clock, float x, float z) {
    return wave.x * x + wave.y * z - 2.0f * kWaterPi * frac(wave.w * (clock / kWaveLoopSeconds));
}
float bowl_height(float clock, float share, float x, float z) {
    float h = 0.0f;
    [unroll] for (uint i = 0u; i < kSwellWaves; ++i) {
        h += kSwell[i].z * sin(swell_phase(kSwell[i], clock, x, z));
    }
    return share * kSwellScale * h;
}

float2 bowl_gradient(float clock, float share, float x, float z) {
    float2 g = float2(0.0f, 0.0f);
    [unroll] for (uint i = 0u; i < kSwellWaves; ++i) {
        g += kSwell[i].xy * (kSwell[i].z * cos(swell_phase(kSwell[i], clock, x, z)));
    }
    return share * kSwellScale * g;
}

// OceanBowl::resetPoint: a grid point's share of the swell, whole sPointWaveRateDistMax units inside the bowl's rim and none at it
// (the water runs over the rim at its still level). `p` from the bowl's middle in its plane; `rise` how the share rises along it.
static const float kBowlRimFade = 500.0f;
static const float kWavesRimFade = 120.0f;   // the waves and ripples over it: low enough to lie down over the last of it
float bowl_rate(float2 p, float radius, float fade, out float2 rise) {
    const float off = length(p);
    const float rate = saturate((radius - off) / fade);
    rise = rate > 0.0f && rate < 1.0f ? p * (-1.0f / (max(off, 1e-3f) * fade)) : float2(0.0f, 0.0f);
    return rate;
}

float bowl_slope_bound(float clock, float share, float x, float z, float cap) {
    return length(bowl_gradient(clock, share, x, z)) + 0.5f * kBowlCurvature * max(cap, 0.0f);
}

// The game's place across a ring of water from ours: OceanRing counts it from one bank of its widest channel (sDefaultWidth 1200
// from the rail) the other way over (rail x up; the sweep's side is up x rail, build_channel). Taken as ours, the waves drawn were
// not the waves Mario swims on (OceanRing::calcWaveHeight).
float ring_across(float across) {
    return 1200.0f - across;
}
// OceanRing's outer points ease their waves out toward the bank (sEdgePointNum: two of the seven from the rail to it), so its
// sheet meets the tube it lies in. Ours the same, ripples and all: standing on the bank they lifted the sheet off the tube, and
// the sky showed through the slit. `across` from the rail, `bank` from the rail to its bank (0: no bank), `slope` how the share
// that is left changes along `across`.
static const float kRingEdge = 2.0f / 7.0f;
float ring_bank(float across, float bank, out float slope) {
    slope = 0.0f;
    if (!(bank > 0.0f)) {
        return 1.0f;
    }
    const float t = saturate((1.0f - abs(across) / bank) / kRingEdge);
    if (t < 1.0f) {
        slope = -sign(across) * cos(0.5f * kWaterPi * t) * (0.5f * kWaterPi) / (kRingEdge * bank);
    }
    return sin(0.5f * kWaterPi * t);
}
// How far off the bank is comes with the still surface's normal, as its length: 1 and this share of it (water_waves.h ring_normal).
static const float kRingBankShare = 1e-4f;
float ring_bank_of(float3 normal) {
    return max((length(normal) - 1.0f) / kRingBankShare, 0.0f);
}
// WaterPoint::calcHeight: rate * (h1 sin(t1 + 0.003 across + 0.0003 along) + h2 sin(t2 + 0.0025 along)).
float ring_height(float theta1, float theta2, float height1, float height2, float across, float along, float rate) {
    return rate * (height1 * sin(theta1 + 0.003f * across + 0.0003f * along) + height2 * sin(theta2 + 0.0025f * along));
}

// ---------------------------------------------------------------------------------------------------------------
// T4: the player-zone cap (water_waves.cpp detail_cap and capped_detail).

float detail_cap(float anchor_distance, float depth, float open_cap) {
    const float near_cap = min(kDetailCapMax, kDetailCapDepth * max(depth, 0.0f));
    if (anchor_distance <= kPlayerZone) {
        return near_cap;
    }
    const float f = saturate((anchor_distance - kPlayerZone) / kPlayerZoneFade);
    if (open_cap > 0.0f) {
        return near_cap + (max(open_cap, near_cap) - near_cap) * f;
    }
    if (f >= 1.0f) {
        return -1.0f;
    }
    return near_cap / (1.0f - f);
}

float3 capped_detail(float3 displacement, float ripple, float cap, float h0_slope) {
    float3 d = float3(displacement.x, displacement.y + ripple, displacement.z);
    if (cap < 0.0f) {
        return d;
    }
    const float side = length(d.xz);
    const float error = abs(d.y) + max(h0_slope, 0.0f) * side;
    const float target = kWaterlineReserve * cap;
    float scale = 1.0f;
    if (error > target) {
        scale = target / error;
    }
    if (side * scale > cap) {
        scale = cap / side;
    }
    return d * scale;
}

// ---------------------------------------------------------------------------------------------------------------
// The bed depth field (FluidDepth.bin's fine level, R16_UINT in quarter units; water_geometry.cpp depth_at).

struct DepthFieldView {
    float2 origin;   // frame-plane coordinate of texel (0, 0)'s corner
    float texel;     // 25 units
    uint size;       // width | height << 16; 0: no field
};

float depth_texel(Texture2D<uint> field, int2 at, uint2 size) {
    at = clamp(at, int2(0, 0), int2(size) - 1);
    const uint v = field.Load(int3(at, 0));
    return v == kDepthDeep ? kDeepDepth : float(v) * 0.25f;
}

float depth_at(Texture2D<uint> field, DepthFieldView view, float2 p) {
    const uint2 size = uint2(view.size & 0xFFFFu, view.size >> 16);
    if (size.x == 0u || size.y == 0u) {
        return kNoBedDepth;
    }
    const float2 f = (p - view.origin) / view.texel - 0.5f;
    if (any(f < -0.5f) || any(f > float2(size) - 0.5f)) {
        return kNoBedDepth;
    }
    const int2 i0 = int2(floor(f));
    const float2 t = f - float2(i0);
    const float a = lerp(depth_texel(field, i0, size), depth_texel(field, i0 + int2(1, 0), size), t.x);
    const float c = lerp(depth_texel(field, i0 + int2(0, 1), size), depth_texel(field, i0 + int2(1, 1), size), t.x);
    return lerp(a, c, t.y);
}

// ---------------------------------------------------------------------------------------------------------------
// The ripple grids (water_ripple_fused.hlsl writes them): player-centred, world-aligned in x and z, addressed
// toroidally. `origin` is the absolute texel index of the window's first texel; a texel's centre is index x texel.

struct RippleView {
    int2 origin;
    float texel;
    float valid;   // 0 while the simulation is at rest (nothing written)
    uint slice;    // 0 the ripple grid, 1 the wake grid
    uint3 pad;
};

// The shade target of a grid (slopes xy, curvature z, height w; water_ripple_fused.hlsl's g_shade) at a world (x, z), bilinear, 0 outside the window.
float4 ripple_shade_at(Texture2DArray<float4> shade, RippleView view, float2 world_xz) {
    if (view.valid == 0.0f) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const float2 f = world_xz / view.texel - float2(view.origin);
    if (any(f < 0.0f) || any(f > float(kRippleSize - 1u))) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const int2 i0 = int2(floor(f));
    const float2 t = f - float2(i0);
    const int2 a0 = (i0 + view.origin) & int(kRippleSize - 1u);
    const int2 a1 = (i0 + int2(1, 1) + view.origin) & int(kRippleSize - 1u);
    const int z = int(view.slice);
    const float4 near_left = shade.Load(int4(a0.x, a0.y, z, 0));
    const float4 near_right = shade.Load(int4(a1.x, a0.y, z, 0));
    const float4 far_left = shade.Load(int4(a0.x, a1.y, z, 0));
    const float4 far_right = shade.Load(int4(a1.x, a1.y, z, 0));
    return lerp(lerp(near_left, near_right, t.x), lerp(far_left, far_right, t.x), t.y);
}
// How far a place is inside a grid's window: 0 at its edge, 1 from kRippleMargin texels in.
static const float kRippleMargin = 32.0f;
float ripple_inside(RippleView view, float2 world_xz) {
    const float2 f = world_xz / view.texel - float2(view.origin);
    const float2 in_by = min(f, float(kRippleSize - 1u) - f);
    return view.valid * saturate(min(in_by.x, in_by.y) / kRippleMargin);
}
// The ripples at a place. Both grids hold the same waves, the wake grid coarser and farther out: the fine one where it reaches,
// the wake grid past it. (Added up, a wave stood twice as high inside the fine window as outside.)
float4 ripples_shade_at(Texture2DArray<float4> shade, RippleView fine, RippleView wake, float2 world_xz) {
    const float4 outer = ripple_shade_at(shade, wake, world_xz) * ripple_inside(wake, world_xz);
    return lerp(outer, ripple_shade_at(shade, fine, world_xz), ripple_inside(fine, world_xz));
}

// ---------------------------------------------------------------------------------------------------------------
// The sea: one field of waves for the mesh (water_displace_clipmap.hlsl), the light on it, what is seen through it and the
// caustics under it (rt/rt_sea.hlsli), so a crest that stands up is the crest that shines.
//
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
// The three wave sets each repeat by their tile. Each is laid twice: the wind's own sea, and a lower one across it, turned by
// kSeaTurn, moved, and its waves kSeaStretch times as long. Their heights' squares sum to 1 (kSeaShare): the sea's energy is
// kept. 57 degrees, a cross sea: the second copy's waves cross the first's, where 35.4 (to 12-20) laid both near one heading
// and the sea drifted one way. Two equal copies at one size (gold6) made an even waffle of it, level stripes from low over it.
static const float2 kSeaTurn = float2(0.54463904f, 0.83867057f);  // cos, sin of 57 degrees
static const float2 kSeaMoved = float2(611.0f, 257.0f);
static const float2 kSeaShare = float2(0.84f, 0.54258640f);
static const float kSeaStretch = 1.19f;
static const float kSeaStretchLod = 0.25096157f;  // log2 of it: how much finer the second copy's texels are seen
// The share of a wave set's slope variance the two show together (a longer wave of one height is less steep).
static const float kSeaSteep = kSeaShare.x * kSeaShare.x + kSeaShare.y * kSeaShare.y / (kSeaStretch * kSeaStretch);
// The most of a wave set's height that draws the water sideways: a gust past it raises the waves and folds none over.
static const float kSeaDrawMost = 1.1f;
float2 sea_turned(float2 p) {
    return float2(kSeaTurn.x * p.x + kSeaTurn.y * p.y, kSeaTurn.x * p.y - kSeaTurn.y * p.x) / kSeaStretch + kSeaMoved;
}
// A vector of the turned copy's, back on the plane.
float2 sea_turned_back(float2 v) {
    return float2(kSeaTurn.x * v.x - kSeaTurn.y * v.y, kSeaTurn.y * v.x + kSeaTurn.x * v.y);
}
// Gusts make calm and rough patches: each wave set's height by two octaves of its own noise, kSeaPatch units across, 1 on the
// mean. The long waves so come in groups, a few high ones and then a lull (of one height all over, the far sea stood in even
// rows); the two finer sets, what the wind raises first, are drawn out along the wind (kSeaStreak): glassy lanes and ruffled
// ones, running into each other.
static const float3 kSeaPatch = float3(4200.0f, 2400.0f, 900.0f);
static const float2 kSeaStreak = float2(0.6f, 1.0f);
float sea_gust(float2 p, float2 moved) {
    return 0.35f + 1.3f * (0.68f * sea_noise(p + moved) + 0.32f * sea_noise(2.63f * p + moved.yx));
}
float3 sea_gusts(float2 p) {
    return float3(sea_gust(p / kSeaPatch.x, float2(51.0f, 15.0f)), sea_gust(p * kSeaStreak / kSeaPatch.y, float2(17.0f, 5.0f)),
                  sea_gust(p * kSeaStreak / kSeaPatch.z, float2(34.0f, 10.0f)));
}
// How much of each wave set a body takes at `p`: its share of the sea's (`waves`), the gusts', and what the bed leaves: a wave
// shorter than the depth does not feel it, a longer one is held by it. A spring (0.25, the Observatory's) lies stiller yet: no
// wind has room to raise it. From kSeaStill.y up, a fountain's 0.30 and a pool's 0.35, the share is the share, and the two finer
// sets stand at least at kPoolRipples: a still pool out of doors is never glass, its light runs over it.
static const float2 kSeaStill = float2(0.24f, 0.30f);
static const float3 kPoolRipples = float3(0.0f, 0.45f, 0.80f);
float3 sea_heights(float2 p, float waves, float depth, float3 k_mean) {
    const float lives = smoothstep(kSeaStill.x, kSeaStill.y, waves);
    return max(waves * lerp(0.35f, 1.0f, lives), kPoolRipples * lives) * sea_gusts(p) * tanh(min(k_mean * depth, 10.0f));
}
// The mip whose texels are `footprint` units across.
float sea_lod(float footprint, float tile) {
    return clamp(log2(max(footprint * float(kFftSize) / tile, 1.0f)), 0.0f, 8.0f);
}
// The sea's shift of the surface at `p` (x, z along the plane, y up) and, in w, how much of its area is left there (the
// Jacobian's determinant: under 1 at a crest, where the water draws together).
float4 sea_shift(Texture2DArray<float4> shift, SamplerState wrap, float3 tile, float3 heights, float2 p, float footprint) {
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float2 q = sea_turned(p);
    [unroll] for (uint c = 0u; c < kCascades; ++c) {
        const float4 a = shift.SampleLevel(wrap, float3(p / tile[c], float(c)), sea_lod(footprint, tile[c]));
        const float4 b = shift.SampleLevel(wrap, float3(q / tile[c], float(c)), sea_lod(footprint / kSeaStretch, tile[c]));
        const float2 side = kSeaShare.x * a.xz + kSeaShare.y * sea_turned_back(b.xz);
        const float drawn = kSeaShare.x * (a.w - 1.0f) + kSeaShare.y / kSeaStretch * (b.w - 1.0f);
        const float sideways = min(heights[c], kSeaDrawMost);
        sum += float4(sideways * side.x, heights[c] * (kSeaShare.x * a.y + kSeaShare.y * b.y), sideways * side.y, sideways * drawn);
    }
    sum.w += 1.0f;
    return sum;
}
// How the sea rises along the plane at `p`, one wave set.
float2 sea_slope(Texture2DArray<float2> slopes, SamplerState wrap, float tile, uint c, float2 p, float lod) {
    const float2 a = slopes.SampleLevel(wrap, float3(p / tile, float(c)), lod);
    const float2 b = slopes.SampleLevel(wrap, float3(sea_turned(p) / tile, float(c)), max(lod - kSeaStretchLod, 0.0f));
    return kSeaShare.x * a + kSeaShare.y / kSeaStretch * sea_turned_back(b);
}
// The slope where a point of the shifted surface stands: where the shift draws the water together a rise covers less ground.
// (Against the shifted surface's own normal: 0.3 degrees on the mean at Beach Bowl's share of the sea, 1.3 at the whole.)
float2 sea_drawn_together(float2 slope, float jacobian) {
    return slope / clamp(jacobian, 0.4f, 2.5f);
}
// The sea over a curved body, with no seam: its waves on each of the world's three planes, each a slope there, blended by how
// the surface faces them (the normal's components to the fourth power; a plane under 2 % none): a level sea takes one plane's alone.
float3 sea_weights(float3 n) {
    float3 w = n * n;
    w *= w;
    w = max(w / (w.x + w.y + w.z) - 0.02f, 0.0f);
    return w / (w.x + w.y + w.z);
}
// The planes in the order y (the level sea's: a = x, b = z), x (a = z, b = y), z (a = x, b = y), each moved so their waves are
// unalike: plane p's place on it and its weight, and a vector on it back in the world.
float2 sea_plane(float3 at, float3 w, uint p, out float weight) {
    weight = p == 0u ? w.y : p == 1u ? w.x : w.z;
    return p == 0u ? at.xz : p == 1u ? at.zy + float2(3719.0f, 1931.0f) : at.xy + float2(-2659.0f, 4421.0f);
}
float3 sea_plane_back(float2 v, uint p) {
    return p == 0u ? float3(v.x, 0.0f, v.y) : p == 1u ? float3(0.0f, v.y, v.x) : float3(v.x, v.y, 0.0f);
}

// A splash into the ripple grids this step (water_ripple_fused.hlsl reads them; waterfall_ribbon.hlsl ribbon_plunge
// writes the falls'). kind 0: an impulse (Mario's strokes, an actor entering); kind 1: a plunging fall's line point,
// an oscillating source at its base.
struct Splash {
    float2 xz;
    float radius;
    float strength;     // units at the centre
    float frequency;    // radians/s (kind 1)
    float phase;
    uint kind;
    uint pad;
};
static const uint kSplashImpulse = 0u;
static const uint kSplashPlunge = 1u;

#endif  // NEBULA_WATER_COMMON_HLSLI
