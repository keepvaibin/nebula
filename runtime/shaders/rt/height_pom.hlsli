// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Tier 2 of the `_height` pipeline (audit 02 11.4): parallax occlusion with self-shadowing, one function for the
// surface pass and the raster alike (the CPU's form, which the tests hold this to: galaxy/render/rt/height_displace.h
// pom_trace, pom_shadow). In tangent space: a linear search from the top of the height field along the view ray (8 to 32
// steps, more at grazing angles), a secant refinement between the last step above the field and the first below it, a
// smooth fade with distance, and a march from the hit toward the light for the horizon's self-shadowing. No depth is
// written: the pixel stays on its triangle (the visibility buffer and every ray's origin stay exact); the hit's depth,
// coordinates and strength are outputs for shading.
// A material with no height (slot kPomNoHeight), no scale or a fade of 0 takes no step and samples nothing: the caller's
// coordinates come back as they are.
#ifndef NEBULA_HEIGHT_POM_HLSLI
#define NEBULA_HEIGHT_POM_HLSLI

static const uint kPomNoHeight = 0xFFFFu;  // pbr::kNoHeight
static const uint kPomMinSteps = 8u, kPomMaxSteps = 32u;
static const float kPomMinCos = 0.05f;

struct PomHit {
    float2 uv;
    float depth;     // below the top of the field, 0 to 1
    float strength;  // the distance fade the shift was taken at
    uint steps;      // height samples taken
};

float pom_fade(float distance, float fade_near, float fade_far) {
    if (!(fade_far > fade_near)) {
        return distance <= fade_near ? 1.0f : 0.0f;
    }
    const float x = saturate((fade_far - distance) / (fade_far - fade_near));
    return x * x * (3.0f - 2.0f * x);
}

// The field's depth at `uv` (1 - height), at level `lod` (the pixel's own footprint: the search never sharpens what the
// pixel cannot show).
float pom_depth(Texture2D<float> field, SamplerState s, float2 uv, float lod) { return 1.0f - field.SampleLevel(s, uv, lod); }

// `view` toward the eye in tangent space (unit, z out); `uv_per_depth` the coordinates a full depth spans at 45 degrees.
PomHit pom_trace(Texture2D<float> field, SamplerState s, uint slot, float2 uv, float3 view, float uv_per_depth, float lod, float distance,
                 float fade_near, float fade_far) {
    PomHit r;
    r.uv = uv;
    r.depth = 0.0f;
    r.strength = 0.0f;
    r.steps = 0u;
    if (slot == kPomNoHeight || !(uv_per_depth > 0.0f)) {
        return r;
    }
    r.strength = pom_fade(distance, fade_near, fade_far);
    if (!(r.strength > 0.0f)) {
        return r;
    }
    const float cos_view = max(view.z, kPomMinCos);
    const uint steps = uint(clamp(round(float(kPomMaxSteps) + (float(kPomMinSteps) - float(kPomMaxSteps)) * cos_view), float(kPomMinSteps),
                                  float(kPomMaxSteps)));
    const float layer = 1.0f / float(steps);
    const float2 step_uv = -view.xy * (r.strength * uv_per_depth / cos_view) * layer;
    float2 at = uv, prev_at = uv;
    float d = 0.0f, prev_d = 0.0f;
    float surface = pom_depth(field, s, at, lod), prev_surface = surface;
    r.steps = 1u;
    [loop] while (d < surface && r.steps <= steps) {
        prev_at = at;
        prev_d = d;
        prev_surface = surface;
        at += step_uv;
        d += layer;
        surface = pom_depth(field, s, at, lod);
        ++r.steps;
    }
    if (d < surface) {
        r.uv = at;
        r.depth = min(d, 1.0f);
        return r;
    }
    const float after = surface - d, before = prev_surface - prev_d;
    const float w = before - after > 0.0f ? before / (before - after) : 0.0f;
    r.uv = lerp(prev_at, at, w);
    r.depth = lerp(prev_d, d, w);
    return r;
}

// The horizon's self-shadowing from `hit` toward `light` (tangent space, unit, z out): 1 lit, 0 hidden.
float pom_shadow(Texture2D<float> field, SamplerState s, uint slot, PomHit hit, float3 light, float uv_per_depth, float lod) {
    if (slot == kPomNoHeight || !(hit.strength > 0.0f) || !(hit.depth > 0.0f) || !(light.z > 0.0f)) {
        return 1.0f;
    }
    const float cos_light = max(light.z, kPomMinCos);
    const uint steps = kPomMinSteps;
    const float layer = hit.depth / float(steps);
    const float2 step_uv = light.xy * (hit.strength * uv_per_depth / cos_light) * layer;
    float2 at = hit.uv;
    float d = hit.depth, shadow = 0.0f;
    [loop] for (uint i = 1u; i <= steps; ++i) {
        at += step_uv;
        d -= layer;
        const float over = d - pom_depth(field, s, at, lod);
        shadow = max(shadow, over * (1.0f - float(i) / float(steps + 1u)) * float(steps));
    }
    return 1.0f - saturate(shadow);
}

#endif
