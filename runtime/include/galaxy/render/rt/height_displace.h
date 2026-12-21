// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The `_height` texture-pack pipeline (audit 02 11.4, audit 04 5.2): one height function, two tiers, and both renderers
// on the same surface. The CPU's form of runtime/shaders/rt/height_pom.hlsli (which the tests hold the shader to) and the
// tier-1 geometry itself.
//
// The data: a material's height slot, scale (model units at value 1), mid (the value that lies on the authored surface)
// and mode (auto, geometry, parallax), from the cooked surface record's word 15 (galaxy/render/pbr/surface_record.h).
// No height (kNoHeight): no tier, no step, no triangle, no memory: height_tier says None and every function here
// returns at once.
//
// Tier 1, geometry (hero and close surfaces): each edge's level is the smallest at which the height sampled along the
// edge differs from its straight interpolation by no more than the tolerance (a function of the edge alone, so two faces
// sharing it agree); a mesh is subdivided at the largest of its edges' levels (watertight: one pattern for all its faces);
// each new vertex is moved along the interpolated shading normal by scale (h - mid), and its normal is recomputed along
// the MikkTSpace frame from the height's gradient.
//
// Tier 2, parallax occlusion (everything else that has a height): in tangent space, a linear search from the top along
// the view ray (more steps at grazing angles), a secant refinement between the last two steps, a smooth fade with
// distance, and a march toward the light from the hit for the horizon's self-shadowing. No depth is written: the pixel
// stays on its triangle (the visibility buffer and the ray origins stay exact); the depth, normal and coordinates of the
// parallax hit are outputs for shading.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace galaxy::render::rt {

inline constexpr std::uint32_t kHeightNone = 0xFFFFu;  // pbr::kNoHeight
enum class HeightTier : std::uint8_t { None, Geometry, Parallax };
enum class HeightModeRt : std::uint8_t { Auto, Geometry, Parallax };  // pbr::HeightMode

struct HeightParams {
    std::uint32_t slot = kHeightNone;
    float scale = 0.0f;  // model units at value 1
    float mid = 0.5f;
    HeightModeRt mode = HeightModeRt::Auto;
};

// From the cooked record's word 15: 0-15 slot, 16-23 scale (64 (v / 255)^2 units), 24-29 the level on the mesh (mid,
// v / 63), 30-31 mode (3 reads as auto).
[[nodiscard]] inline HeightParams height_params(std::uint32_t word15) noexcept {
    HeightParams p;
    p.slot = word15 & 0xFFFFu;
    const float s = static_cast<float>((word15 >> 16u) & 0xFFu) / 255.0f;
    p.scale = 64.0f * s * s;
    p.mid = static_cast<float>((word15 >> 24u) & 0x3Fu) / 63.0f;
    const std::uint32_t mode = word15 >> 30u;
    p.mode = mode == 1u ? HeightModeRt::Geometry : mode == 2u ? HeightModeRt::Parallax : HeightModeRt::Auto;
    return p;
}

// Which tier draws a surface `distance` from the eye: geometry within `near_range` where the mode asks for it (auto: where
// the amplitude, scale by the model's largest placed scale, reaches `tolerance`); parallax otherwise; none without a
// height or a scale.
[[nodiscard]] inline HeightTier height_tier(const HeightParams& p, float distance, float near_range, float placed_scale, float tolerance) noexcept {
    if (p.slot == kHeightNone || !(p.scale > 0.0f)) {
        return HeightTier::None;
    }
    if (p.mode == HeightModeRt::Parallax) {
        return HeightTier::Parallax;
    }
    const bool close_by = distance <= near_range;
    if (p.mode == HeightModeRt::Geometry) {
        return close_by ? HeightTier::Geometry : HeightTier::Parallax;
    }
    return close_by && p.scale * placed_scale >= tolerance ? HeightTier::Geometry : HeightTier::Parallax;
}

// ---- Tier 1 -------------------------------------------------------------------------------------------------------

inline constexpr std::uint32_t kHeightMostLevel = 6u;  // 64 segments an edge

// An edge's level: `height(s)` along it (s from 0 to 1), the smallest level whose segments' midpoints lie within
// `tolerance` (model units) of their straight interpolation, scaled by `scale`; kHeightMostLevel at most.
template <class HeightAlong>
[[nodiscard]] std::uint32_t edge_level(const HeightAlong& height, float scale, float tolerance) {
    for (std::uint32_t level = 0u; level < kHeightMostLevel; ++level) {
        const std::uint32_t segments = 1u << level;
        bool within = true;
        for (std::uint32_t k = 0; k < segments && within; ++k) {
            const float a = static_cast<float>(k) / static_cast<float>(segments), b = static_cast<float>(k + 1u) / static_cast<float>(segments);
            const float straight = 0.5f * (height(a) + height(b));
            within = std::abs(height(0.5f * (a + b)) - straight) * scale <= tolerance;
        }
        if (within) {
            return level;
        }
    }
    return kHeightMostLevel;
}

struct HeightVertex {
    float p[3]{};
    float n[3]{};
    float uv[2]{};
};

// The normal of a displaced surface: the shading normal `n` less the height's gradient along the MikkTSpace frame
// (tangent `t`, its sign for the bitangent B = sign (n x t)), `t_length` and `b_length` the model units one unit of u and
// of v spans there, `dhdu` and `dhdv` the height's change per unit of u and v.
inline void displaced_normal(const float n[3], const float t[3], float sign, float t_length, float b_length, float dhdu, float dhdv, float scale,
                             float out[3]) noexcept {
    const float b[3] = {sign * (n[1] * t[2] - n[2] * t[1]), sign * (n[2] * t[0] - n[0] * t[2]), sign * (n[0] * t[1] - n[1] * t[0])};
    const float gu = t_length > 0.0f ? scale * dhdu / t_length : 0.0f, gv = b_length > 0.0f ? scale * dhdv / b_length : 0.0f;
    float m[3];
    for (unsigned c = 0; c < 3u; ++c) {
        m[c] = n[c] - gu * t[c] - gv * b[c];
    }
    const float length = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    for (unsigned c = 0; c < 3u; ++c) {
        out[c] = length > 0.0f ? m[c] / length : n[c];
    }
}

// A triangle subdivided at `level` (2^level segments an edge, a uniform barycentric grid), each vertex moved along its
// interpolated shading normal by scale (h - mid) and given the displaced normal (`t` and `sign` the triangle's
// tangent frame, `texel` the step the height's gradient is taken over). `height(u, v)` in [0, 1]. Vertices row by row
// from corner 0; indices three a triangle, wound as the corners are.
template <class Height>
void subdivide_displace(const HeightVertex corners[3], const float t[3], float sign, std::uint32_t level, const HeightParams& params,
                        const Height& height, float texel, std::vector<HeightVertex>& vertices, std::vector<std::uint32_t>& indices) {
    vertices.clear();
    indices.clear();
    if (params.slot == kHeightNone) {
        return;  // no height: nothing made
    }
    level = std::min(level, kHeightMostLevel);
    const std::uint32_t n = 1u << level;
    // The tangent frame's lengths: model units per unit of u and v over the triangle (its edges against its coordinates).
    const auto sub = [](const float* a, const float* b, float* o, unsigned k) {
        for (unsigned c = 0; c < k; ++c) {
            o[c] = a[c] - b[c];
        }
    };
    float e1[3], e2[3], d1[2], d2[2];
    sub(corners[1].p, corners[0].p, e1, 3u);
    sub(corners[2].p, corners[0].p, e2, 3u);
    sub(corners[1].uv, corners[0].uv, d1, 2u);
    sub(corners[2].uv, corners[0].uv, d2, 2u);
    const float det = d1[0] * d2[1] - d2[0] * d1[1];
    float dpdu[3]{}, dpdv[3]{};
    if (std::abs(det) > 1e-20f) {
        for (unsigned c = 0; c < 3u; ++c) {
            dpdu[c] = (e1[c] * d2[1] - e2[c] * d1[1]) / det;
            dpdv[c] = (e2[c] * d1[0] - e1[c] * d2[0]) / det;
        }
    }
    const float t_length = std::sqrt(dpdu[0] * dpdu[0] + dpdu[1] * dpdu[1] + dpdu[2] * dpdu[2]);
    const float b_length = std::sqrt(dpdv[0] * dpdv[0] + dpdv[1] * dpdv[1] + dpdv[2] * dpdv[2]);
    for (std::uint32_t row = 0; row <= n; ++row) {
        for (std::uint32_t col = 0; col <= n - row; ++col) {
            const float b1 = static_cast<float>(col) / static_cast<float>(n), b2 = static_cast<float>(row) / static_cast<float>(n);
            const float b0 = 1.0f - b1 - b2;
            HeightVertex v;
            float normal[3];
            for (unsigned c = 0; c < 3u; ++c) {
                normal[c] = b0 * corners[0].n[c] + b1 * corners[1].n[c] + b2 * corners[2].n[c];
            }
            const float nl = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
            for (unsigned c = 0; c < 3u; ++c) {
                normal[c] = nl > 0.0f ? normal[c] / nl : 0.0f;
            }
            for (unsigned c = 0; c < 2u; ++c) {
                v.uv[c] = b0 * corners[0].uv[c] + b1 * corners[1].uv[c] + b2 * corners[2].uv[c];
            }
            const float h = height(v.uv[0], v.uv[1]);
            for (unsigned c = 0; c < 3u; ++c) {
                v.p[c] = b0 * corners[0].p[c] + b1 * corners[1].p[c] + b2 * corners[2].p[c] + normal[c] * params.scale * (h - params.mid);
            }
            const float dhdu = (height(v.uv[0] + texel, v.uv[1]) - height(v.uv[0] - texel, v.uv[1])) / (2.0f * texel);
            const float dhdv = (height(v.uv[0], v.uv[1] + texel) - height(v.uv[0], v.uv[1] - texel)) / (2.0f * texel);
            displaced_normal(normal, t, sign, t_length, b_length, dhdu, dhdv, params.scale, v.n);
            vertices.push_back(v);
        }
    }
    // Row r starts at vertex sum_{k<r} (n + 1 - k).
    const auto at = [n](std::uint32_t row, std::uint32_t col) { return row * (n + 1u) - row * (row - 1u) / 2u + col; };
    for (std::uint32_t row = 0; row < n; ++row) {
        for (std::uint32_t col = 0; col < n - row; ++col) {
            indices.insert(indices.end(), {at(row, col), at(row, col + 1u), at(row + 1u, col)});
            if (col + 1u < n - row) {
                indices.insert(indices.end(), {at(row, col + 1u), at(row + 1u, col + 1u), at(row + 1u, col)});
            }
        }
    }
}

// ---- Tier 2 -------------------------------------------------------------------------------------------------------

inline constexpr std::uint32_t kPomMinSteps = 8u, kPomMaxSteps = 32u;
inline constexpr float kPomMinCos = 0.05f;  // the view's cosine is held to this at grazing angles (a step is never longer)

struct PomInput {
    float uv[2]{};
    float view[3]{0.0f, 0.0f, 1.0f};  // toward the eye, in tangent space (z out of the surface), unit length
    float uv_per_depth = 0.0f;        // the coordinates a full depth spans across, at 45 degrees (scale over the texel's units)
    float distance = 0.0f;            // from the eye
    float fade_near = 0.0f, fade_far = 0.0f;  // full strength nearer than fade_near, none past fade_far
};
struct PomResult {
    float uv[2]{};
    float depth = 0.0f;        // below the top of the height field, 0 to 1
    float strength = 0.0f;     // the distance fade the shift was taken at
    std::uint32_t steps = 0u;  // height samples taken (the zero-cost test's)
};

// The distance fade: 1 nearer than fade_near, 0 past fade_far, smooth between.
[[nodiscard]] inline float pom_fade(float distance, float fade_near, float fade_far) noexcept {
    if (!(fade_far > fade_near)) {
        return distance <= fade_near ? 1.0f : 0.0f;
    }
    const float x = std::clamp((fade_far - distance) / (fade_far - fade_near), 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// The parallax hit of `in` over `height(u, v)` (1 the top). With no height (params.slot kHeightNone), no scale or a fade
// of 0: the coordinates as they are and no step.
template <class Height>
PomResult pom_trace(const PomInput& in, const HeightParams& params, const Height& height) {
    PomResult r;
    r.uv[0] = in.uv[0];
    r.uv[1] = in.uv[1];
    if (params.slot == kHeightNone || !(in.uv_per_depth > 0.0f)) {
        return r;
    }
    r.strength = pom_fade(in.distance, in.fade_near, in.fade_far);
    if (!(r.strength > 0.0f)) {
        return r;
    }
    const float cos_view = std::max(in.view[2], kPomMinCos);
    const float steps_f = std::round(static_cast<float>(kPomMaxSteps) + (static_cast<float>(kPomMinSteps) - static_cast<float>(kPomMaxSteps)) * cos_view);
    const auto steps = static_cast<std::uint32_t>(std::clamp(steps_f, static_cast<float>(kPomMinSteps), static_cast<float>(kPomMaxSteps)));
    const float layer = 1.0f / static_cast<float>(steps);
    // The coordinates' move per unit of depth: away from the eye along the surface.
    const float shift = r.strength * in.uv_per_depth / cos_view;
    const float du = -in.view[0] * shift * layer, dv = -in.view[1] * shift * layer;
    float u = in.uv[0], v = in.uv[1], d = 0.0f;
    float surface = 1.0f - height(u, v);
    ++r.steps;
    float prev_u = u, prev_v = v, prev_d = d, prev_surface = surface;
    while (d < surface && r.steps <= steps) {
        prev_u = u;
        prev_v = v;
        prev_d = d;
        prev_surface = surface;
        u += du;
        v += dv;
        d += layer;
        surface = 1.0f - height(u, v);
        ++r.steps;
    }
    if (d < surface) {
        // Past the deepest step without meeting the field (a floor of 1): the bottom.
        r.uv[0] = u;
        r.uv[1] = v;
        r.depth = std::min(d, 1.0f);
        return r;
    }
    // The secant between the last step above the field and the first below it.
    const float after = surface - d, before = prev_surface - prev_d;  // after <= 0 < before
    const float w = before - after > 0.0f ? before / (before - after) : 0.0f;
    r.uv[0] = prev_u + (u - prev_u) * w;
    r.uv[1] = prev_v + (v - prev_v) * w;
    r.depth = prev_d + (d - prev_d) * w;
    return r;
}

// The horizon's self-shadowing from a parallax hit toward the light (`light` in tangent space, unit, z out): 1 lit, 0
// hidden, soft by how far the field rises over the ray and how near to the hit it does.
template <class Height>
float pom_shadow(const PomResult& hit, const float light[3], float uv_per_depth, const HeightParams& params, const Height& height,
                 std::uint32_t* steps_taken = nullptr) {
    if (params.slot == kHeightNone || !(hit.strength > 0.0f) || !(hit.depth > 0.0f) || !(light[2] > 0.0f)) {
        return 1.0f;
    }
    const float cos_light = std::max(light[2], kPomMinCos);
    const std::uint32_t steps = kPomMinSteps;
    const float layer = hit.depth / static_cast<float>(steps);
    const float shift = hit.strength * uv_per_depth / cos_light;
    const float du = light[0] * shift * layer, dv = light[1] * shift * layer;
    float u = hit.uv[0], v = hit.uv[1], d = hit.depth, shadow = 0.0f;
    for (std::uint32_t i = 1; i <= steps; ++i) {
        u += du;
        v += dv;
        d -= layer;
        const float over = d - (1.0f - height(u, v));  // the field above the ray by this much
        shadow = std::max(shadow, over * (1.0f - static_cast<float>(i) / static_cast<float>(steps + 1u)) * static_cast<float>(steps));
        if (steps_taken != nullptr) {
            ++*steps_taken;
        }
    }
    return 1.0f - std::clamp(shadow, 0.0f, 1.0f);
}

}  // namespace galaxy::render::rt
