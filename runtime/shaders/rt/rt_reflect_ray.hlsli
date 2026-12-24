// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The mirror ray of a pixel: whether it has one this frame, where it starts and which way it goes. The pass that casts it (rt_reflect_trace.hlsl)
// and the one that shades what it met (rt_reflect.hlsl) both make it here, from the same numbers, so it is one ray.
// Pass constants, both passes': g_pass.y 3 Ultra, 2 High, 1 below High (their roughness by the part's level, traced_rough); g_pass.z bit 3 half the
// pixels (every other pixel of a checkerboard that turns each frame, (x ^ y ^ frame) & 1), bit 5 that checkerboard for wide lobes alone (kHalfRough):
// a smooth mirror has its ray at every pixel.
// Included after rt_shade.hlsli.
#ifndef NEBULA_RT_REFLECT_RAY_HLSLI
#define NEBULA_RT_REFLECT_RAY_HLSLI
#include "rt_mirror.hlsli"
#include "rt_hit_record.hlsli"
#include "rt_history.hlsli"  // kRtMirrorRough

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_base : register(t15);

static const float kReflectReach = 4000000.0f;
static const float kMetalInMetalMetal = 0.5f;  // a metal: a surface this metallic or more

// The roughness up to which the presets below High trace a lobe: past it the sky and bounce light I stands for what the lobe mirrors, as past High's
// kTracedRoughHigh. A metal is seen by its mirror alone and keeps its rays further than paint, stone or wood, whose lobe holds a twentieth of the light.
static const float kTracedRoughMediumPreset = 0.45f, kTracedRoughLow = 0.25f, kTracedRoughMetal = 0.1f;

// The roughness the reflections trace up to: High's (g_pass.y 2 and 3), else by the reflections' own level (Medium 2,
// Low 1).
float traced_rough(float metalness) {
    return g_pass.y >= 2u ? kTracedRoughHigh
                          : (rt_part(kPartReflect) >= 2u ? kTracedRoughMediumPreset : kTracedRoughLow) + (metalness >= kMetalInMetalMetal ? kTracedRoughMetal : 0.0f);
}

// Whether the reflections pass writes a surface's reflection under the preset: glass and water always, any lit
// class up to the preset's roughness (traced_rough) or under a clear coat.
bool reflects(float4 material, uint item) {
    const uint bits = uint(material.b * 255.0f + 0.5f), klass = bits & 15u;
    if (klass == kRtGlass || klass == kRtWater) {
        return true;
    }
    return mirror_lit(bits) && (material.r <= traced_rough(material.g) || mirror_coated(item));
}

bool half_enough(float roughness, uint item) {
    return (g_pass.z & 8u) != 0u || ((g_pass.z & 32u) != 0u && mirror_wide(roughness, item));
}

// How far over the face a mirror ray turned under it is laid (mirror_ray): along the face, just off it.
static const float kReflectLift = 0.02f;
// A lobe wider than kDullRough that mirrors under kDullLeast sees what the body sees: no ray, I in its place (rt_denoise_preblur.hlsl).
static const float kDullRough = 0.65f, kDullLeast = 0.02f;

struct MirrorRay {
    bool cast_;  // the pixel's surface mirrors anything worth a ray (whether it is the pixel's turn is the caller's to ask: half_enough)
    float4 guide, material;
    float3 n;          // the normal it mirrors by
    PbrSurface made;
    float mirrors;     // the share of the light its faces send back
    float roughness;   // the lobe's that was chosen
    bool exact;        // its mirror's one way, no part of it drawn by chance
    float3 weight;     // what the ray's light is times (mirror_choose)
    float3 from, dir;
    uint seed;         // the pixel's own stream, past the draws of the lobe
};
MirrorRay mirror_ray(uint2 px) {
    const int3 here = int3(px, 0);
    MirrorRay r;
    r.cast_ = r.exact = false;
    r.guide = g_guide.Load(here);
    r.material = g_material.Load(here);
    r.n = float3(0.0f, 0.0f, 1.0f);
    r.made = (PbrSurface)0;
    r.mirrors = r.roughness = 0.0f;
    r.weight = r.from = float3(0.0f, 0.0f, 0.0f);
    r.dir = float3(0.0f, 0.0f, 1.0f);
    r.seed = 0u;
    const uint item = g_item_map.Load(here).x;
    if (r.guide.a == 0.0f || !reflects(r.material, item)) {
        return r;
    }
    const RtSurface s = rt_surface(int2(px), r.guide, g_normals.Load(here), g_motion.Load(here).w);
    const float3 look = normalize(s.at);
    r.n = dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal;
    r.made = mirror_surface(item, r.material, g_base.Load(here).rgb);
    const PbrLook shares = mirror_look(item, r.made, -dot(r.n, look), 0.0f, kRtFlat);
    r.mirrors = pbr_luminance(pbr_mirrors(shares));
    if (r.mirrors < kDullLeast && r.made.roughness > kDullRough && !(shares.coat > 0.0f)) {
        return r;
    }
    r.cast_ = true;
    r.seed = rt_seed(px, g_more.y, 41u);
    // The blue noise's slice: on the checkerboard by the frames the pixel is traced on (rt_indirect_ray.hlsli).
    const uint slice_frame = half_enough(r.material.r, item) ? g_more.y >> 1u : g_more.y;
    mirror_choose(r.made, shares, shares.coat > 0.0f ? rt_sample(px, slice_frame, kSampleCoat).x : 0.0f, r.roughness, r.weight);
    // A direction of the lobe, as often as the surface sends light along it (rt_ggx_way): with one ray a pixel the
    // estimate is the lobe's mean.
    float3 dir = reflect(look, r.n);
    r.exact = r.roughness < kRtMirrorRough && !(shares.coat > 0.0f);
    if (r.roughness >= kRtMirrorRough) {
        dir = rt_ggx_way(r.n, -look, s.normal, r.roughness * r.roughness, rt_sample(px, slice_frame, kSampleReflect));
    }
    if (dot(dir, s.normal) <= kReflectLift) {
        // The mirror's own under the geometric surface (a smooth normal far off it): laid along the face, lifted
        // kReflectLift off it, where the rays that just clear it go. Flipped in the flat face it jumped to the far
        // side of the normal, and each triangle of a smooth dome showed its own crease at grazing (C8).
        dir = normalize(dir - s.normal * (dot(dir, s.normal) - kReflectLift));
    }
    r.dir = dir;
    r.from = rt_ray_origin(s, dir);
    return r;
}
#endif
