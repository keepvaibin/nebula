// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The parallax hit on a height field and the field's own shadow (rt/height_pom.hlsli, rt/height_displace.h: the same
// search, the same numbers, which surface_hit_tests.cpp holds this to), one text for both renderers' shaders and C++,
// over any field that answers `depth(uv, lod)`: 0 at its top, 1 at its floor. One way out of each function (the Vulkan
// compiler makes an OpSwitch of an early return); with no strength no step is taken and the field is not read.
#ifndef NEBULA_PBR_HEIGHT_CORE_HLSLI
#define NEBULA_PBR_HEIGHT_CORE_HLSLI

static const uint kPbrReliefLeast = 8u;   // steps of a look straight on (height_pom.hlsli kPomMinSteps)
static const uint kPbrReliefMost = 32u;   // and of a grazing one (kPomMaxSteps)
static const float kPbrReliefCos = 0.05f; // a step is never longer than this cosine makes it (kPomMinCos)

struct PbrParallax {
    float2 uv;
    float depth;     // below the field's top, 0 to 1
    float strength;  // the share of its relief the distance leaves
    uint steps;      // times the field was read
};

// 1 to `near_`, 0 from `far_`, smooth between.
inline float pbr_relief_fade(float away, float near_, float far_) {
    const float x = saturate((far_ - away) / max(far_ - near_, 1e-6f));
    return x * x * (3.0f - 2.0f * x);
}

// `view`: how far over the map a unit of the way to the eye goes (x, y), and its cosine to the surface (z). `scale`: how
// far it is from the field's floor to its top.
template <typename Field>
inline PbrParallax pbr_parallax(Field field, float2 uv, float3 view, float scale, float lod, float strength) {
    PbrParallax r;
    const bool on = scale > 0.0f && strength > 0.0f;
    const float slant = max(view.z, kPbrReliefCos);
    const float least = float(kPbrReliefLeast);
    const float most = float(kPbrReliefMost);
    const uint steps = uint(clamp(floor(most + (least - most) * slant + 0.5f), least, most));
    const float layer = 1.0f / float(steps);
    const float2 way = float2(view.x, view.y) * (-strength * scale / slant * layer);
    float2 here = uv;
    float2 last = uv;
    float d = 0.0f;
    float last_d = 0.0f;
    float field_ = 0.0f;
    if (on) {
        field_ = field.depth(uv, lod);
    }
    float last_field = field_;
    uint taken = on ? 1u : 0u;
    for (uint k = 0u; k < steps && on && d < field_; ++k) {
        last = here;
        last_d = d;
        last_field = field_;
        here = here + way;
        d += layer;
        field_ = field.depth(here, lod);
        ++taken;
    }
    // The secant between the last step over the field and the first under it; past the floor, the floor.
    const float after = field_ - d;
    const float before = last_field - last_d;
    const bool under = d >= field_;
    const float w = under ? (before - after > 0.0f ? before / (before - after) : 0.0f) : 1.0f;
    r.uv = on ? lerp(last, here, w) : uv;
    r.depth = on ? (under ? lerp(last_d, d, w) : min(d, 1.0f)) : 0.0f;
    r.strength = on ? strength : 0.0f;
    r.steps = taken;
    return r;
}

// What the field's horizon leaves of a light toward `light` (as `view`): 1 all, 0 none.
template <typename Field>
inline float pbr_parallax_shade(Field field, PbrParallax hit, float3 light, float scale, float lod) {
    const bool on = hit.strength > 0.0f && hit.depth > 0.0f && light.z > 0.0f;
    const float layer = hit.depth / float(kPbrReliefLeast);
    const float2 way = float2(light.x, light.y) * (hit.strength * scale / max(light.z, kPbrReliefCos) * layer);
    float2 here = hit.uv;
    float d = hit.depth;
    float shade = 0.0f;
    for (uint k = 1u; k <= kPbrReliefLeast && on; ++k) {
        here = here + way;
        d -= layer;
        const float over = d - field.depth(here, lod);
        shade = max(shade, over * (1.0f - float(k) / float(kPbrReliefLeast + 1u)) * float(kPbrReliefLeast));
    }
    return 1.0f - saturate(shade);
}

#endif
