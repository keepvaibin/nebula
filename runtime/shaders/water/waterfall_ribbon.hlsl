// SPDX-License-Identifier: GPL-3.0-only
// The falls (audit 03 §6): each fall is a closed thin ribbon cooked from its lip curve (water_geometry.cpp
// build_ribbon: 40 units thick at the lip, 120 at the base, its flow v(s) = sqrt(v0^2 + 2 g s) down the sheet along the
// art's MAT3 scroll). Two passes a frame:
//
//   ribbon_material  the sheet's material in its (across, s) atlas: normals advected along the flow in two phases half a
//                    period apart (Vlachos 2010, so the detail never stretches and no reset shows), the white water of
//                    the aerated two-phase flow growing down the fall, a(s) = 1 - exp(-s / L_a): roughness 0.05 -> 0.5,
//                    opacity 0.2 -> 0.9, the albedo from the clear water's colour to the foam's (§6.2-6.3). Clear at the
//                    lip, never tinted blue (the owner's bar: clearer each pass, never bluer).
//   ribbon_plunge    the plunge line: one oscillating splash per base sample into the ripple grids (and the wake grid
//                    where the water lands faster than 300 units/s), so the pool below churns where the fall hits it.
//
// Bindings: b0 the constants; t0 the detail normal map (two-channel, tangent space); s0 a linear wrapping sampler;
// u0/u1 the atlas (normal + roughness, albedo + opacity); u2 the splashes, u3 their count (word 0).
#include "water_optics.hlsli"

struct RibbonConstants {
    float3 lip_start;        // the lip curve's ends, for the plunge line
    float drop;              // units
    float3 lip_end;
    float v0;                // the lip speed (the art's scroll), units/s
    float3 down;             // the fall direction
    float aeration_length;   // L_a (fluid.tsv)
    float2 scroll_dir;       // the art's flow in texture space (unit)
    float width;             // across the lip, units
    float time;              // seconds
    uint2 atlas_size;        // texels: across, along
    float detail_tile;       // units of the detail normal map's repeat
    float flow_period;       // seconds per phase
    float3 water_albedo;     // the clear water's single-scattering albedo (from the medium; near white)
    uint plunge_samples;
    float3 foam_albedo;
    uint splash_capacity;
    float plunge_radius;     // half the base thickness
    float plunge_frequency;  // radians/s
    float plunge_strength;   // units per (unit/s of impact speed)
    float pad;
};
ConstantBuffer<RibbonConstants> g_ribbon : register(b0);

Texture2D<float2> g_detail_normals : register(t0);
SamplerState g_wrap : register(s0);
WATER_FORMAT(rgba16f) RWTexture2D<float4> g_normal_roughness : register(u0);
WATER_FORMAT(rgba16f) RWTexture2D<float4> g_albedo_opacity : register(u1);
RWStructuredBuffer<Splash> g_splashes : register(u2);
RWByteAddressBuffer g_splash_count : register(u3);

float3 unpack_normal(float2 xy) {
    const float2 n = xy * 2.0f - 1.0f;
    return float3(n, sqrt(saturate(1.0f - dot(n, n))));
}

[numthreads(8, 8, 1)]
void ribbon_material(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= g_ribbon.atlas_size)) {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5f) / float2(g_ribbon.atlas_size);
    const float across = uv.x * g_ribbon.width;
    const float s = uv.y * g_ribbon.drop;
    const float speed = fall_speed(g_ribbon.v0, s);
    const float aeration = fall_aeration(s, g_ribbon.aeration_length);

    // The flow in detail-map units per second; the map is laid on the sheet in units (across, s).
    const float2 flow = g_ribbon.scroll_dir * (speed / g_ribbon.detail_tile);
    const FlowPhases phases = flow_phases(flow, g_ribbon.time, g_ribbon.flow_period);
    const float2 base_uv = float2(across, s) / g_ribbon.detail_tile;
    // The aerated flow breaks up: a second, finer octave grows with the aeration.
    const float3 n0 = unpack_normal(g_detail_normals.SampleLevel(g_wrap, base_uv - phases.offset0, 0.0f));
    const float3 n1 = unpack_normal(g_detail_normals.SampleLevel(g_wrap, base_uv - phases.offset1 + 0.5f, 0.0f));
    const float3 f0 = unpack_normal(g_detail_normals.SampleLevel(g_wrap, 3.1f * (base_uv - phases.offset0) + 0.25f, 0.0f));
    const float3 f1 = unpack_normal(g_detail_normals.SampleLevel(g_wrap, 3.1f * (base_uv - phases.offset1) + 0.75f, 0.0f));
    const float w0 = phases.weight0;
    const float3 coarse = n0 * w0 + n1 * (1.0f - w0);
    const float3 fine = f0 * w0 + f1 * (1.0f - w0);
    // Whiteout blend of the two octaves, the slopes scaled by how broken the sheet is.
    const float strength = lerp(0.35f, 1.0f, aeration);
    const float3 n = normalize(float3((coarse.xy + aeration * fine.xy) * strength, coarse.z * fine.z));

    const float roughness = fall_roughness(aeration);
    const float opacity = fall_opacity(aeration);
    const float3 albedo = lerp(g_ribbon.water_albedo, g_ribbon.foam_albedo, aeration);
    g_normal_roughness[id.xy] = float4(n, roughness);
    g_albedo_opacity[id.xy] = float4(albedo, opacity);
}

// A small hash for the plunge points' phases (stable per sample, so the pool's pattern does not jump).
float hash11(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return float(x) / 4294967296.0f;
}

[numthreads(64, 1, 1)]
void ribbon_plunge(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_ribbon.plunge_samples) {
        return;
    }
    const float u = (float(id.x) + 0.5f) / float(g_ribbon.plunge_samples);
    const float3 lip = lerp(g_ribbon.lip_start, g_ribbon.lip_end, u);
    const float3 base = lip + g_ribbon.down * g_ribbon.drop;
    const float impact = fall_speed(g_ribbon.v0, g_ribbon.drop);
    Splash s;
    s.xz = base.xz;
    s.radius = g_ribbon.plunge_radius;
    s.strength = g_ribbon.plunge_strength * impact;
    s.frequency = g_ribbon.plunge_frequency * (0.8f + 0.4f * hash11(id.x * 2u + 1u));
    s.phase = 2.0f * kWaterPi * hash11(id.x * 2u);
    s.kind = kSplashPlunge;
    s.grids = impact > kWakeSpeed ? 3u : 1u;
    uint slot;
    g_splash_count.InterlockedAdd(0u, 1u, slot);
    if (slot < g_ribbon.splash_capacity) {
        g_splashes[slot] = s;
    }
}
