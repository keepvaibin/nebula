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
static const float kBowlCurvature = 100.0f * 0.003f * 0.003f;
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
float bowl_height(float phase_x, float phase_z, float x, float z) {
    return sin((phase_x + 0.003f * x) + 0.003f * z) * 30.0f + sin(phase_z + 0.003f * z) * 40.0f;
}

float2 bowl_gradient(float phase_x, float phase_z, float x, float z) {
    const float a = cos((phase_x + 0.003f * x) + 0.003f * z) * 30.0f * 0.003f;
    const float b = cos(phase_z + 0.003f * z) * 40.0f * 0.003f;
    return float2(a, a + b);
}

float bowl_slope_bound(float phase_x, float phase_z, float x, float z, float cap) {
    return length(bowl_gradient(phase_x, phase_z, x, z)) + 0.5f * kBowlCurvature * max(cap, 0.0f);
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
