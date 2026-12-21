// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The place of a pixel on the triangle the raster drew, and the parallax hit on a height map: the shaders' own texts
// (runtime/shaders/pbr/exact_hit.hlsli, height_core.hlsli) against the visibility buffer's and the height tiers' own
// (rt/vis_buffer.h, rt/height_displace.h), over many triangles, looks and fields, and each against a fault planted in it.
#include "pbr_tests.h"

#include <array>
#include <cmath>
#include <random>

#include "galaxy/render/pbr/shader_words.h"
#include "galaxy/render/rt/height_displace.h"
#include "galaxy/render/rt/vis_buffer.h"
#undef near  // the visibility buffer's header brings Windows' own

namespace galaxy::pbr {
#include "../../../shaders/pbr/exact_hit.hlsli"
#include "../../../shaders/pbr/height_core.hlsli"
}  // namespace galaxy::pbr

using namespace galaxy::pbr;
namespace rt = galaxy::render::rt;

namespace pbr_tests {
namespace {

struct Case {
    float3 p[3];
    float2 uv[3];
    float3 d, ddx, ddy;
};

rt::VisTriangle triangle_of(const Case& c) {
    rt::VisTriangle t;
    for (int k = 0; k < 3; ++k) {
        t.p[k][0] = c.p[k].x, t.p[k][1] = c.p[k].y, t.p[k][2] = c.p[k].z;
        t.uv[k][0] = c.uv[k].x, t.uv[k][1] = c.uv[k].y;
    }
    return t;
}
rt::VisRay ray_of(const Case& c) {
    rt::VisRay r;
    const auto put = [](float (&to)[3], float3 v) { to[0] = v.x, to[1] = v.y, to[2] = v.z; };
    put(r.direction, c.d), put(r.ddx, c.ddx), put(r.ddy, c.ddy);
    return r;
}

// Whether the shader's hit is the visibility buffer's. `t_off`: a fault planted in the hit's distance.
bool same_hit(const Case& c, float t_off, bool& inside) {
    rt::VisResolved whole;
    const bool met = rt::vis_resolve(triangle_of(c), ray_of(c), whole);
    PbrExactHit hit = pbr_exact_hit(c.p[0], c.p[1], c.p[2], c.uv[0], c.uv[1], c.uv[2], c.d, c.ddx, c.ddy);
    hit.t *= 1.0f + t_off;
    inside = met && whole.inside;
    if (met != hit.met || (met && whole.inside != hit.inside)) {
        return false;
    }
    if (!inside) {
        // Past an edge the place is the triangle's own nearest by its weights, never outside it.
        const float3 w = hit.weight;
        return least_of(w) >= 0.0f && near(w.x + w.y + w.z, 1.0f, 1e-4f) && hit.t > 0.0f;
    }
    const float wide = std::fmax(most_of(max(hit.dpdx, float3() - hit.dpdx)), 1e-4f);
    const float uv_wide = std::fmax(std::fmax(std::fabs(whole.duv_dx[0]), std::fabs(whole.duv_dx[1])),
                                    std::fmax(std::fabs(whole.duv_dy[0]), std::fabs(whole.duv_dy[1]))) + 1e-6f;
    return near(hit.t / whole.t, 1.0f, 1e-4f) && near(hit.weight.y, whole.b1, 2e-3f) && near(hit.weight.z, whole.b2, 2e-3f) &&
           near(hit.dpdx, {whole.dpdx[0], whole.dpdx[1], whole.dpdx[2]}, wide * 1e-3f) &&
           near(hit.duv_dx.x, whole.duv_dx[0], uv_wide * 1e-3f) && near(hit.duv_dx.y, whole.duv_dx[1], uv_wide * 1e-3f) &&
           near(hit.duv_dy.x, whole.duv_dy[0], uv_wide * 1e-3f) && near(hit.duv_dy.y, whole.duv_dy[1], uv_wide * 1e-3f);
}

void the_hit_is_the_visibility_buffers() {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> one(-1.0f, 1.0f);
    int inside = 0, outside = 0, wrong = 0, refused = 0;
    for (int n = 0; n < 20000; ++n) {
        Case c;
        const float away = std::exp2(4.0f + 11.0f * (one(random) * 0.5f + 0.5f)), wide = away * std::exp2(-6.0f * (one(random) * 0.5f + 0.5f));
        for (int k = 0; k < 3; ++k) {
            c.p[k] = {one(random) * wide, one(random) * wide, -away + one(random) * wide * 0.5f};
            c.uv[k] = {one(random) * 4.0f, one(random) * 4.0f};
        }
        // Toward a place on it, or a little past its edge.
        const float a = one(random) * 0.6f + 0.5f, b = one(random) * 0.6f + 0.5f;
        const float3 to = c.p[0] + (c.p[1] - c.p[0]) * a + (c.p[2] - c.p[0]) * (b * (1.0f - a));
        if (!(to.z < -1.0f)) {
            continue;
        }
        c.d = to / -to.z;
        c.ddx = {1.0f / 1024.0f, 0.0f, 0.0f};
        c.ddy = {0.0f, -1.0f / 1024.0f, 0.0f};
        bool in = false;
        wrong += same_hit(c, 0.0f, in) ? 0 : 1;
        (in ? inside : outside) += 1;
        bool again = false;
        refused += in && !same_hit(c, 1e-3f, again) ? 1 : 0;
    }
    expect(inside > 8000 && outside > 2000, "the hits looked at lie on the triangle and past it: " + std::to_string(inside) + " and " + std::to_string(outside));
    expect(wrong <= inside / 1000, "the shader's hit is the visibility buffer's: " + std::to_string(wrong) + " of " + std::to_string(inside + outside) + " differ");
    expect(refused == inside, "planted: a hit a thousandth farther is seen every time: " + std::to_string(refused));
    // On edge, behind the eye, and of no size: no hit, and a place on the triangle all the same.
    const Case edge{{{0, 0, -10}, {0, 1, -10}, {0, 0, -12}}, {}, {0, 0, -1}, {0.001f, 0, 0}, {0, 0.001f, 0}};
    const Case none{{{1, 1, -10}, {1, 1, -10}, {1, 1, -10}}, {}, {0.1f, 0.1f, -1}, {0.001f, 0, 0}, {0, 0.001f, 0}};
    const Case back{{{-1, -1, 10}, {1, -1, 10}, {0, 1, 10}}, {}, {0, 0, -1}, {0.001f, 0, 0}, {0, 0.001f, 0}};
    for (const Case& c : {edge, none, back}) {
        const PbrExactHit h = pbr_exact_hit(c.p[0], c.p[1], c.p[2], c.uv[0], c.uv[1], c.uv[2], c.d, c.ddx, c.ddy);
        expect(!h.met && !h.inside && near(h.weight, {1.0f / 3, 1.0f / 3, 1.0f / 3}, 1e-6f) && h.t > 0.0f && std::isfinite(h.t) && near(h.dpdx, {}, 0.0f),
               "a triangle the look does not meet gives its middle and no steps");
    }
}

// Bumps and walls, 1 at the top.
float field_height(float u, float v) {
    const float s = std::sin(u * 21.0f) * std::sin(v * 17.0f);
    return std::clamp(0.5f + 0.5f * s + (std::fmod(std::fabs(u) * 5.0f, 1.0f) > 0.7f ? 0.4f : 0.0f), 0.0f, 1.0f);
}
struct Field {
    uint* reads;
    float depth(float2 at, float) const {
        ++*reads;
        return 1.0f - field_height(at.x, at.y);
    }
};

void the_parallax_is_the_height_tiers() {
    std::mt19937 random(11);
    std::uniform_real_distribution<float> one(0.0f, 1.0f);
    const auto height = [](float u, float v) { return field_height(u, v); };
    rt::HeightParams params;
    params.slot = 3;
    params.scale = 4.0f;
    int wrong = 0, wrong_shade = 0, shifted = 0, shaded = 0;
    for (int n = 0; n < 20000; ++n) {
        rt::PomInput in;
        in.uv[0] = one(random) * 4.0f - 2.0f, in.uv[1] = one(random) * 4.0f - 2.0f;
        const auto way = [&] {
            const float z = std::fmax(one(random), 0.02f), r = std::sqrt(1.0f - z * z), a = 6.2831853f * one(random);
            return float3(r * std::cos(a), r * std::sin(a), z);
        };
        const float3 view = way(), light = way();
        in.view[0] = view.x, in.view[1] = view.y, in.view[2] = view.z;
        in.uv_per_depth = 0.02f + 0.1f * one(random);
        in.distance = 1200.0f * one(random), in.fade_near = 400.0f, in.fade_far = 1000.0f;
        const rt::PomResult whole = rt::pom_trace(in, params, height);
        uint reads = 0;
        const Field field{&reads};
        const float strength = pbr_relief_fade(in.distance, in.fade_near, in.fade_far);
        const PbrParallax hit = pbr_parallax(field, {in.uv[0], in.uv[1]}, view, in.uv_per_depth, 0.0f, strength);
        const bool same = near(hit.uv.x, whole.uv[0], 1e-4f) && near(hit.uv.y, whole.uv[1], 1e-4f) && near(hit.depth, whole.depth, 1e-4f) &&
                          near(hit.strength, whole.strength, 1e-5f) && hit.steps == whole.steps && reads == hit.steps;
        wrong += same ? 0 : 1;
        shifted += hit.strength > 0.0f && std::fabs(hit.uv.x - in.uv[0]) > 1e-3f ? 1 : 0;
        const float l[3] = {light.x, light.y, light.z};
        const float a = rt::pom_shadow(whole, l, in.uv_per_depth, params, height);
        const float b = pbr_parallax_shade(field, hit, light, in.uv_per_depth, 0.0f);
        wrong_shade += same && !near(a, b, 2e-3f) ? 1 : 0;
        shaded += b < 0.9f ? 1 : 0;
    }
    expect(shifted > 5000 && shaded > 1000, "the looks meet relief: " + std::to_string(shifted) + " moved, " + std::to_string(shaded) + " shaded");
    expect(wrong <= 20, "the shader's parallax is the height tier's: " + std::to_string(wrong) + " of 20000 differ");
    expect(wrong_shade <= 20, "and its shade: " + std::to_string(wrong_shade) + " of 20000 differ");
    // With no height, no strength or past where it fades the field is never read.
    uint reads = 0;
    const Field field{&reads};
    for (const auto& [scale, strength] : {std::pair{0.0f, 1.0f}, std::pair{0.1f, 0.0f}}) {
        const PbrParallax hit = pbr_parallax(field, {0.3f, 0.4f}, {0.6f, 0.0f, 0.8f}, scale, 0.0f, strength);
        const float shade = pbr_parallax_shade(field, hit, {0.6f, 0.0f, 0.8f}, scale, 0.0f);
        expect(reads == 0 && hit.steps == 0 && hit.uv.x == 0.3f && hit.uv.y == 0.4f && hit.depth == 0.0f && shade == 1.0f,
               "a surface with no relief costs no read");
    }
}

}  // namespace

void the_exact_hit() {
    the_hit_is_the_visibility_buffers();
    the_parallax_is_the_height_tiers();
}

}  // namespace pbr_tests
