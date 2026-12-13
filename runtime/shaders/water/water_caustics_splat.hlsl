// SPDX-License-Identifier: GPL-3.0-only
// The bed's caustics (audit 03 §5.5, O5): a grid of photons in the sun's light space, refracted through the displaced
// surface and splatted where they land on the bed, weighted by the area ratio of their cell before and after (the
// Jacobian of the refraction map: a cell focused to a quarter of its area lands four times as bright).
//
// Two light-space cascades: 1024^2 texels of 1 unit (fine, every frame) and of 4 units (coarse, every second frame;
// the planner skips both when no bed was seen last frame or the sun is down). Two photons a texel on each axis.
//
//   caustics_clear    zeroes a cascade's accumulators (three R32_UINT slices: fixed-point red, green, blue).
//   caustics_splat    a 16 x 16 group refracts a 17 x 17 lattice of photon corners, then each lane takes one cell:
//                     its landing quad's area against its source area gives the focus, clamped against fireflies;
//                     its energy, Fresnel-transmitted and attenuated along its path (Beer-Lambert), is splatted
//                     bilinearly at the landing centroid.
//   caustics_resolve  turns the sums into irradiance relative to the unrefracted sun (RGBA16F; a = coverage) that the
//                     bed's shading reads through the same light-space projection.
//
// Bindings: b0 the constants; t0/t1 the cascades' displacement and slopes, t2 the depth field, t3 the ripple shade;
// s0 a linear wrapping sampler; u0 the accumulators (three slices a cascade), u1 the resolved caustics.
#include "water_optics.hlsli"

struct CausticsConstants {
    float3 light_origin;   // the cascade's light-space origin on the water plane (snapped to its texel)
    float texel;           // 1 or 4 units
    float3 light_right;    // light space: right, up (orthonormal, perpendicular to the sun direction)
    uint cascade;          // 0 fine, 1 coarse
    float3 light_up;
    float waves;           // the body's spectrum weight
    float3 sun_dir;        // toward the bed (unit)
    float ior;
    float3 sigma_t;        // the medium's extinction, per unit
    float focus_limit;     // the largest area ratio a cell may land with (64)
    float3 plane_origin;   // the body's surface frame
    uint size;             // 1024
    float3 plane_up;
    uint photons_per_texel;   // 2
    float3 plane_side;
    float pad0;
    float3 plane_front;
    float pad1;
    float4 tile;
    float4 k_mean;
    DepthFieldView depth;
    RippleView ripple[2];
};
ConstantBuffer<CausticsConstants> g_caustics : register(b0);

Texture2DArray<float4> g_cascade_displacement : register(t0);
Texture2DArray<float2> g_cascade_slopes : register(t1);
Texture2D<uint> g_depth : register(t2);
Texture2DArray<float4> g_ripple_shade : register(t3);
SamplerState g_wrap : register(s0);
WATER_FORMAT(r32ui) RWTexture2DArray<uint> g_accumulate : register(u0);
WATER_FORMAT(rgba16f) RWTexture2DArray<float4> g_caustics_out : register(u1);

static const float kFixedPoint = 4096.0f;   // energy (in source texel areas) to the accumulator's integer
static const uint kGroup = 16u;
static const uint kCorners = kGroup + 1u;

struct Landing {
    float2 at;          // light-space texel coordinate on the bed
    float3 energy;      // transmitted fraction (Fresnel, Beer-Lambert)
    float valid;
};

groupshared float2 gs_at[kCorners][kCorners];
groupshared float4 gs_energy[kCorners][kCorners];   // rgb, valid

float3 light_point(float2 grid) {
    return g_caustics.light_origin + g_caustics.light_right * grid.x + g_caustics.light_up * grid.y;
}

// Where the sun ray through light-space point `q` meets the mean water plane, in the body's frame plane.
float2 plane_hit(float3 q, out float3 world) {
    const float denom = dot(g_caustics.sun_dir, g_caustics.plane_up);
    const float t = dot(g_caustics.plane_origin - q, g_caustics.plane_up) / (abs(denom) > 1e-4f ? denom : -1e-4f);
    world = q + g_caustics.sun_dir * t;
    const float3 r = world - g_caustics.plane_origin;
    return float2(dot(r, g_caustics.plane_side), dot(r, g_caustics.plane_front));
}

Landing land(float2 grid) {
    Landing l;
    float3 world;
    const float2 p = plane_hit(light_point(grid), world);
    const float depth = depth_at(g_depth, g_caustics.depth, p);
    l.at = float2(0.0f, 0.0f);
    l.energy = float3(0.0f, 0.0f, 0.0f);
    l.valid = 0.0f;
    if (depth <= 0.0f || depth >= kDeepDepth) {
        return l;   // dry land, or no bed within reach
    }
    float2 slopes = float2(0.0f, 0.0f);
    float height = 0.0f;
    [unroll] for (uint c = 0; c < kCascades; ++c) {
        const float tile = g_caustics.tile[c];
        const float atten = tanh(min(g_caustics.k_mean[c] * depth, 10.0f));
        const float lod = clamp(log2(max(g_caustics.texel / g_caustics.photons_per_texel / (tile / float(kFftSize)), 1.0f)), 0.0f, 8.0f);
        const float3 uv = float3(p / tile, float(c));
        slopes += atten * g_cascade_slopes.SampleLevel(g_wrap, uv, lod);
        height += atten * g_cascade_displacement.SampleLevel(g_wrap, uv, lod).y;
    }
    slopes *= g_caustics.waves;
    height *= g_caustics.waves;
    const float4 ripple = ripple_shade_at(g_ripple_shade, g_caustics.ripple[0], world.xz) +
                          ripple_shade_at(g_ripple_shade, g_caustics.ripple[1], world.xz);
    slopes += ripple.xy;
    height += ripple.w;
    const float3 normal = normalize(g_caustics.plane_up - g_caustics.plane_side * slopes.x - g_caustics.plane_front * slopes.y);
    float3 refracted;
    if (!refract_dielectric(g_caustics.sun_dir, normal, 1.0f / g_caustics.ior, refracted)) {
        return l;
    }
    const float sink = -dot(refracted, g_caustics.plane_up);
    if (sink <= 1e-3f) {
        return l;
    }
    const float3 surface = world + g_caustics.plane_up * height;
    const float path = (depth + height) / sink;
    const float3 bed = surface + refracted * path;
    const float3 r = bed - g_caustics.light_origin;
    l.at = float2(dot(r, g_caustics.light_right), dot(r, g_caustics.light_up)) / g_caustics.texel;
    const float transmit = 1.0f - fresnel_dielectric(-dot(g_caustics.sun_dir, normal), 1.0f, g_caustics.ior);
    l.energy = transmit * beer_lambert(g_caustics.sigma_t, path);
    l.valid = 1.0f;
    return l;
}

[numthreads(16, 16, 1)]
void caustics_clear(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= g_caustics.size)) {
        return;
    }
    [unroll] for (uint c = 0; c < 3u; ++c) {
        g_accumulate[uint3(id.xy, g_caustics.cascade * 3u + c)] = 0u;
    }
}

void splat(float2 at, float3 energy) {
    const float2 f = at - 0.5f;
    const int2 i0 = int2(floor(f));
    const float2 t = f - float2(i0);
    const float w[4] = {(1.0f - t.x) * (1.0f - t.y), t.x * (1.0f - t.y), (1.0f - t.x) * t.y, t.x * t.y};
    [unroll] for (uint k = 0; k < 4u; ++k) {
        const int2 texel = i0 + int2(k & 1u, k >> 1u);
        if (any(texel < 0) || any(texel >= int(g_caustics.size))) {
            continue;
        }
        [unroll] for (uint c = 0; c < 3u; ++c) {
            const uint add = uint(energy[c] * w[k] * kFixedPoint + 0.5f);
            if (add != 0u) {
                InterlockedAdd(g_accumulate[uint3(uint2(texel), g_caustics.cascade * 3u + c)], add);
            }
        }
    }
}

[numthreads(16, 16, 1)]
void caustics_splat(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint index : SV_GroupIndex) {
    const float spacing = 1.0f / float(g_caustics.photons_per_texel);   // light-space texels between photons
    const float2 group_origin = float2(group.xy * kGroup) * spacing;
    for (uint t = index; t < kCorners * kCorners; t += kGroup * kGroup) {
        const uint2 at = uint2(t % kCorners, t / kCorners);
        const Landing l = land((group_origin + float2(at) * spacing) * g_caustics.texel);
        gs_at[at.y][at.x] = l.at;
        gs_energy[at.y][at.x] = float4(l.energy, l.valid);
    }
    GroupMemoryBarrierWithGroupSync();
    const uint2 c = thread.xy;
    const float4 e00 = gs_energy[c.y][c.x];
    const float4 e10 = gs_energy[c.y][c.x + 1u];
    const float4 e01 = gs_energy[c.y + 1u][c.x];
    const float4 e11 = gs_energy[c.y + 1u][c.x + 1u];
    if (e00.w * e10.w * e01.w * e11.w == 0.0f) {
        return;   // a corner missed the bed: the cell's light is the shoreline's, not a caustic
    }
    const float2 a = gs_at[c.y][c.x];
    const float2 b = gs_at[c.y][c.x + 1u];
    const float2 d = gs_at[c.y + 1u][c.x];
    const float2 e = gs_at[c.y + 1u][c.x + 1u];
    // The landing quad's area (half the cross product of its diagonals), against the source cell's.
    const float2 diag0 = e - a;
    const float2 diag1 = d - b;
    const float landed = 0.5f * abs(diag0.x * diag1.y - diag0.y * diag1.x);
    const float source = spacing * spacing;
    const float focus = min(source / max(landed, 1e-8f), g_caustics.focus_limit);
    // The cell's energy in source texel areas: the area ratio's light spread over its landing footprint, which the
    // bilinear splat at the centroid deposits (the focus clamp bounds a fold's caustic line).
    const float3 energy = 0.25f * (e00.rgb + e10.rgb + e01.rgb + e11.rgb) * min(source, focus * landed);
    splat(0.25f * (a + b + d + e), energy);
}

[numthreads(16, 16, 1)]
void caustics_resolve(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= g_caustics.size)) {
        return;
    }
    float3 sum;
    [unroll] for (uint c = 0; c < 3u; ++c) {
        sum[c] = float(g_accumulate[uint3(id.xy, g_caustics.cascade * 3u + c)]) / kFixedPoint;
    }
    // Energy per texel area: 1 where the light arrives as it would through a flat surface with no medium.
    g_caustics_out[uint3(id.xy, g_caustics.cascade)] = float4(sum, saturate(luminance(sum)));
}
