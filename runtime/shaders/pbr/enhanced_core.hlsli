// SPDX-License-Identifier: GPL-3.0-only
// The enhanced picture's sum of a surface's light, one text for enhanced_shade.hlsl, local_shadows.hlsl and C++
// (galaxy/render/pbr/enhanced_pbr.h). The surface is the tracer's: its cooked record through the one closure
// (surface_closure.hlsli). What differs is only where the light comes from: the sun by its maps, the lamps by theirs, the
// sky and what the ground throws on from the stage's baked light, and the mirrors from the picture itself, then the sky.
//
// Each part is a share of what there is and the shares are one: in an even white room a white surface shows the room, at
// every roughness, occlusion and mirror (enhanced_pbr_tests.cpp).
#ifndef NEBULA_PBR_ENHANCED_CORE_HLSLI
#define NEBULA_PBR_ENHANCED_CORE_HLSLI

#include "gtao_core.hlsli"
#include "irradiance_probes.hlsli"
#include "shadow_core.hlsli"
#include "ssr_core.hlsli"

// The light about a pixel. Radiances, 1 = 100 cd/m2.
struct PbrAround {
    float3 front;         // what a white wall there shows by the sky's and the ground's light
    float3 behind;        // and one that faces the other way
    float seen;           // the share of its surroundings a place sees (PbrOcclusion)
    float mirror_open;    // and of each lobe (pbr_lobe_open)
    float coat_open;
    float3 mirror_sees;   // what the surface's own mirror shows, and its coat's
    float3 coat_sees;
    float3 beyond;        // what lies straight on through it
    float3 lights;        // the sun's and the lamps' part, whole (pbr_light times each one's light)
};

inline float3 pbr_enhanced_sum(PbrSurface s, PbrLook look, PbrAround a) {
    return pbr_gather(s, look, a.front * pbr_many_bounces(a.seen, s.albedo), a.behind, a.coat_sees * a.coat_open, a.mirror_sees * a.mirror_open,
                      a.beyond, a.lights);
}

// The baked light of a place as the stage's phase has it: the sky's share and the bodies' each by its own.
inline float3 pbr_phase(PbrProbeHeld p, float sky, float3 bodies) {
    return lerp(float3(sky, sky, sky), bodies, saturate(p.bodies));
}
inline float3 pbr_baked(PbrProbeHeld p, float3 n, float sky, float3 bodies) {
    return pbr_probe_face(p, n) * pbr_phase(p, sky, bodies);
}

// The sky cube's level for a lobe of a roughness: a texel as wide as the lobe, and never a whole side for one texel.
inline float pbr_sky_level(float rough, float levels) {
    const float lobe = 0.02f + rough * rough;   // of a side
    return clamp(levels - 1.0f + log2(lobe), 0.0f, max(levels - 2.0f, 0.0f));
}

// A light that is a disc or a ball shows its own size in a mirror: the roughness of the lobe and the light's face folded
// together (rt/shade_core.hlsli shade_widened). `spread` its radius over its distance. The lobe stays a whole one.
inline float pbr_wide_rough(float rough, float spread) {
    return sqrt(saturate(max(rough * rough, kPbrAlphaLeast) + 0.5f * max(spread, 0.0f)));
}

// Two directions square to a unit one, the same for the same one (Duff et al. 2017).
struct PbrFrameOf {
    float3 t;
    float3 b;
};
inline PbrFrameOf pbr_frame_of(float3 n) {
    const float way = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (way + n.z);
    const float c = n.x * n.y * a;
    PbrFrameOf f;
    f.t = float3(1.0f + way * n.x * n.x * a, way * c, -way * n.x);
    f.b = float3(c, way + n.y * n.y * a, -n.y);
    return f;
}

// ---- A pixel's surface between the pass that reads its maps and the passes that light it: sixteen bytes in four images
// (its colour, its face, its numbers, its own light). The face is a place of eleven bits by eleven on the octahedral map
// and ten of roughness.
inline uint pbr_pack_face(float3 n, float rough) {
    const float2 o = pbr_octa(n);
    const uint x = uint(saturate(o.x * 0.5f + 0.5f) * 2047.0f + 0.5f);
    const uint y = uint(saturate(o.y * 0.5f + 0.5f) * 2047.0f + 0.5f);
    return x | (y << 11) | (uint(saturate(rough) * 1023.0f + 0.5f) << 22);
}
inline float3 pbr_face_of(uint w) {
    return pbr_unocta(float2(float(w & 2047u) / 2047.0f * 2.0f - 1.0f, float((w >> 11) & 2047u) / 2047.0f * 2.0f - 1.0f));
}
inline float pbr_rough_of(uint w) {
    return float(w >> 22) / 1023.0f;
}
// The way along a surface's brush as a share of a turn about its normal, and back.
inline float pbr_pack_way(float3 n, float3 way) {
    const PbrFrameOf f = pbr_frame_of(n);
    const float x = dot(way, f.t);
    const float y = dot(way, f.b);
    const float over = 1.0f / max(abs(x) + abs(y), 1e-20f);
    // A square's walk for a circle's: one to one, and no arctangent.
    const float p = x * over;
    return y >= 0.0f ? 0.25f - 0.25f * p : 0.75f + 0.25f * p;
}
inline float3 pbr_way_of(float3 n, float v) {
    const PbrFrameOf f = pbr_frame_of(n);
    const float p = v < 0.5f ? 1.0f - 4.0f * v : 4.0f * v - 3.0f;
    const float q = (v < 0.5f ? 1.0f : -1.0f) * (1.0f - abs(p));
    return normalize(f.t * p + f.b * q);
}

// ---- Half-size pictures read at a whole pixel: how much one of the four about it counts, by its nearness and by whether
// it is of the same surface (its distance over the pixel's).
inline float pbr_half_weight(float nearness, float distance_, float its_distance) {
    const float off = abs(its_distance / max(distance_, 1e-3f) - 1.0f);
    return nearness * (0.02f / (0.02f + off)) + 1e-5f;
}

#endif
