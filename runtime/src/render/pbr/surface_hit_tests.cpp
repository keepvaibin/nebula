// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The place of a pixel on the triangle the raster drew, and the parallax hit on a height map: the shaders' own texts
// (runtime/shaders/pbr/exact_hit.hlsli, height_core.hlsli) against the visibility buffer's and the height tiers' own
// (rt/vis_buffer.h, rt/height_displace.h), over many triangles, looks and fields, and each against a fault planted in it.
// Then the thick liquids (runtime/shaders/rt/rt_thick.hlsli): swamp, goo, mud, lava.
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
#include "../../../shaders/rt/rt_thick.hlsli"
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

// ---- Thick liquids. A picture of dark rings on white, 256 texels wide, as the swamp's.
struct Rings {
    uint* reads;
    float2 size(uint level) const { return {float(256u >> level), float(256u >> level)}; }
    uint levels() const { return 9u; }
    float at(float u, float v) const {
        ++*reads;
        const float d = std::fabs(std::sin(6.2831853f * 3.0f * u) * std::sin(6.2831853f * 2.0f * v));
        return 1.0f - 0.85f * std::clamp(1.0f - std::fabs(d - 0.5f) * 5.0f, 0.0f, 1.0f);
    }
    float texel(int x, int y, uint level) const { return at((float(x) + 0.5f) / size(level).x, (float(y) + 0.5f) / size(level).y); }
    float light(float2 uv, float) const { return at(uv.x, uv.y); }
};
// A picture of soft bumps whose height rises by at most `steep` a repeat.
struct Bumps {
    float steep;
    float2 size(uint level) const { return {float(256u >> level), float(256u >> level)}; }
    uint levels() const { return 9u; }
    float light(float2 uv, float) const {
        const float high = 0.5f + 0.5f * std::sin(2.0f * steep * uv.x) * std::cos(2.0f * steep * uv.y);
        return (31.0f - 26.0f * high) / 31.0f;
    }
    float texel(int x, int y, uint level) const { return light({(float(x) + 0.5f) / size(level).x, (float(y) + 0.5f) / size(level).y}, 0.0f); }
};
uint thick_word(uint kind, uint hollow, uint ridge) { return 0xFFFFu | kind << 16u | hollow << 20u | ridge << 25u; }
// A floor in the plane y = 0, its picture 2,011 units a repeat, seen from straight above.
ThickPlace floor_at(float x, float z, float seconds, float width) {
    ThickPlace p;
    p.word = thick_word(kThickSlime, 31u, 5u);
    p.over_u = {1.0f / 2011.0f, 0.0f, 0.0f}, p.over_v = {0.0f, 0.0f, 1.0f / 2011.0f};
    p.uv = {x / 2011.0f, z / 2011.0f};
    p.steps = {width / 2011.0f, 0.0f, 0.0f, width / 2011.0f};
    p.place = {x, 0.0f, z};
    p.facet = p.smooth_ = p.view = {0.0f, 1.0f, 0.0f};
    p.sun = normalize(float3(0.8f, 0.6f, 0.0f));
    p.width = width, p.seconds = seconds, p.rim = 0.0f;
    return p;
}

void thick_liquids_have_depth_and_a_slow_swell() {
    std::mt19937 random(23);
    std::uniform_real_distribution<float> one(0.0f, 1.0f);
    uint reads = 0;
    const Rings field{&reads};
    // Any other surface: its own coordinate and normal to the bit, and its picture never read.
    for (const uint word : {0x2000FFFFu, 0xFFFFu, 0x2005002Au, 0x7FF10003u}) {
        ThickPlace p = floor_at(700.0f, 300.0f, 12.0f, 2.0f);
        p.word = word, p.smooth_ = {0.1f, 0.99f, 0.05f};
        for (const ThickLook& l : {thick_seen(field, p, true), thick_seen(field, p, false)}) {
            expect(reads == 0 && l.uv.x == p.uv.x && l.uv.y == p.uv.y && l.normal.x == p.smooth_.x && l.normal.y == p.smooth_.y && l.normal.z == p.smooth_.z &&
                       l.shade == 1.0f && l.open_ == 1.0f && l.slope_lost == 0.0f,
                   "a surface that is no thick liquid is as it was");
        }
    }
    // The normal is that of the height: the picture's by its own light, dark ridges here, and the swell's.
    const ThickKind slime = thick_kind_of(kThickSlime);
    int wrong = 0, refused = 0, tilted = 0;
    float ridge = 0.0f, hollow = 1.0f;
    for (int n = 0; n < 4000; ++n) {
        const float x = 9000.0f * one(random) - 4500.0f, z = 9000.0f * one(random) - 4500.0f, t = 3600.0f * one(random);
        const auto up = [&](float dx, float dz) {
            const ThickPlace p = floor_at(x + dx, z + dz, t, 1.0f);
            const ThickSteps foot = thick_steps(p);
            const ThickSwell s = thick_swell(slime, p.place, p.smooth_, foot.across, foot.along, t);
            const float2 still = p.uv - float2(dot(s.shift, p.over_u), dot(s.shift, p.over_v));
            return thick_relief(field, p.word, still, slime.finest).height * slime.relief + s.height;
        };
        const float sx = (up(2.0f, 0.0f) - up(-2.0f, 0.0f)) / 4.0f, sz = (up(0.0f, 2.0f) - up(0.0f, -2.0f)) / 4.0f;
        const float3 want = thick_faced(normalize(float3(-sx, 1.0f, -sz)), {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f});  // these rings are steeper than any picture's
        const ThickLook l = thick_seen(field, floor_at(x, z, t, 1.0f), true);
        // The swell's shift stretches the picture by up to a tenth where it runs, and its slopes with it: not told in the normal.
        const float off = 0.02f + 0.1f * (std::fabs(sx) + std::fabs(sz));
        wrong += near(l.normal, want, off) ? 0 : 1;
        if (std::fabs(sx) + std::fabs(sz) > 0.06f) {
            ++tilted;
            refused += near(float3(-l.normal.x, l.normal.y, -l.normal.z), want, off) ? 0 : 1;
        }
        const float light = field.light(l.uv, slime.finest);
        ridge = std::fmax(ridge, light < 0.2f ? l.height : 0.0f), hollow = std::fmin(hollow, light > 0.99f ? l.height : 1.0f);
    }
    expect(wrong <= 8 && tilted > 500, "a thick liquid's normal is its height's: " + std::to_string(wrong) + " of 4000 differ, " + std::to_string(tilted) + " tilted");
    expect(refused == tilted, "planted: hollows for ridges is seen at each: " + std::to_string(refused));
    expect(ridge > 0.6f && hollow < 0.05f, "the picture's dark lines are the ridges");
    // Of the dark matter's folds few shine and most are dark, for the swell turns them; planted: with no swell under them all are alike.
    {
        const ThickKind dark = thick_kind_of(kThickDarkMatter);
        const auto shares = [&](float swell) {
            int bright = 0, dim = 0;
            for (int n = 0; n < 4000; ++n) {
                const float3 at = {8000.0f * one(random), 8000.0f * one(random), 8000.0f * one(random)};
                const float fold = thick_fold(thick_swell(dark, at, {0.0f, 1.0f, 0.0f}, {}, {}, 60.0f * one(random)).rise * swell);
                bright += fold > 0.5f ? 1 : 0, dim += fold < 0.25f ? 1 : 0;
            }
            return std::pair<int, int>(bright, dim);
        };
        const auto [bright, dim] = shares(1.0f);
        const auto [flat_bright, flat_dim] = shares(0.0f);
        const std::string said = std::to_string(bright) + " bright and " + std::to_string(dim) + " dim of 4000";
        expect(bright > 200 && bright < dim && dim > 1600, "few folds of the dark matter shine: " + said);
        expect(flat_bright == 0 && flat_dim == 4000, "planted: with no swell none does: " + std::to_string(flat_bright) + ", " + std::to_string(flat_dim));
        std::printf("dark matter: %s folds\n", said.c_str());
    }
    // The clock comes round once an hour, and every wave with it.
    const auto still = [](const ThickKind& kind, float t) { return thick_swell(kind, {310.0f, 20.0f, -90.0f}, {0.0f, 1.0f, 0.0f}, {}, {}, t); };
    for (const uint name : {kThickSlime, kThickMud, kThickDarkMatter, kThickHoney, kThickLava, kThickLavaCrust}) {
        const ThickKind kind = thick_kind_of(name);
        const float calm = name == kThickHoney ? 2.0f : 1.0f;  // honey's is shorter, to be seen within a cell, and still no wave of water's
        const float before = still(kind, 3599.9995f).height, after = still(kind, 0.0f).height;
        expect(near(before, after, 0.02f), "no jump where the clock comes round: " + std::to_string(before) + " and " + std::to_string(after));
        // Slight: its slopes never near a wave's of open water that is about to break (0.44), and seldom a tenth of it.
        double slopes = 0.0;
        float most = 0.0f, fastest = 0.0f;
        for (int n = 0; n < 20000; ++n) {
            const float3 at = {8000.0f * one(random), 8000.0f * one(random), 8000.0f * one(random)};
            const float t = 3600.0f * one(random);
            const ThickSwell s = thick_swell(kind, at, {0.0f, 1.0f, 0.0f}, {}, {}, t);
            slopes += double(dot(s.rise, s.rise)) / 20000.0;
            most = std::fmax(most, std::sqrt(dot(s.rise, s.rise)));
            fastest = std::fmax(fastest, std::fabs(thick_swell(kind, at, {0.0f, 1.0f, 0.0f}, {}, {}, t + 0.05f).height - s.height) / 0.05f);
        }
        expect(std::sqrt(slopes) < 0.044 * calm && most < 0.13f * calm && slopes > 0.0, "the swell is slight: " + std::to_string(std::sqrt(slopes)) + ", at most " + std::to_string(most));
        expect(fastest < 14.0f, "and slow: " + std::to_string(fastest) + " units a second at most");
    }
    // A wave that does not come round whole in the hour jumps (planted: a clock that wraps elsewhere).
    expect(!near(still(slime, 3591.0f).height, still(slime, 0.0f).height, 0.05f), "planted: a wrap in the middle of a wave is seen");
    // From afar the surface is even, and what it no longer shows is in its roughness: no sparkle.
    const ThickLook afar = thick_seen(field, floor_at(100.0f, 200.0f, 5.0f, 4000.0f), true), close = thick_seen(field, floor_at(100.0f, 200.0f, 5.0f, 1.0f), true);
    expect(near(afar.normal, {0.0f, 1.0f, 0.0f}, 2e-3f) && afar.slope_lost > 50.0f * close.slope_lost && close.slope_lost < 1e-4f,
           "a footprint wider than the waves sees none: " + std::to_string(afar.slope_lost) + " lost, near by " + std::to_string(close.slope_lost));
    // The far side of a ridge under a low eye: the normal still faces the eye and its mirror leaves the surface; one that did is as it was.
    int bent = 0, away = 0;
    for (int n = 0; n < 20000; ++n) {
        const float a = 6.2831853f * one(random), b = 6.2831853f * one(random), up = 0.03f + 0.97f * one(random), steep = 0.8f * one(random);
        const float flat = std::sqrt(1.0f - up * up);
        const float3 still_ = {0.0f, 1.0f, 0.0f}, view = {flat * std::cos(a), up, flat * std::sin(a)};
        const float3 raised = normalize(float3(steep * std::cos(b), 1.0f, steep * std::sin(b)));
        const float3 seen = thick_faced(raised, view, still_);
        const auto mirrored = [&](const float3& m) { return 2.0f * dot(m, view) * dot(m, still_) - up; };
        expect(dot(seen, view) > 0.0f && mirrored(seen) >= (kThickLeast - 0.01f) * up && std::fabs(dot(seen, seen) - 1.0f) < 1e-3f,
               "a mirror's way leaves the liquid: " + std::to_string(mirrored(seen)) + " at " + std::to_string(up));
        if (mirrored(raised) >= 2.0f * kThickLeast * up) {
            expect(near(seen, raised, 1e-4f), "a slope the eye meets well is as it was");
        } else {
            ++bent;
            away += mirrored(raised) <= 0.0f ? 1 : 0;
        }
    }
    expect(bent > 1000 && away > 500, "planted: without it mirrors look into the liquid: " + std::to_string(away));
    // The look settles on a relief as steep as the swamp's picture is a level softer than its normal (21 a repeat): one more step moves
    // it less than one unit, whatever its slant. Three times as steep it does not: planted.
    float worst = 0.0f;
    const auto astray = [&](float steep) {
        const Bumps bumps{steep};
        int off = 0;
        worst = 0.0f;
        for (int n = 0; n < 4000; ++n) {
            ThickPlace p = floor_at(3000.0f * one(random), 3000.0f * one(random), 60.0f * one(random), 1.0f);
            const float a = 6.2831853f * one(random), up = 0.05f + 0.95f * one(random), flat = std::sqrt(1.0f - up * up);
            p.view = {flat * std::cos(a), up, flat * std::sin(a)};
            const ThickSteps foot = thick_steps(p);
            const ThickSwell s = thick_swell(slime, p.place, p.smooth_, foot.across, foot.along, p.seconds);
            const float2 rest = p.uv - float2(dot(s.shift, p.over_u), dot(s.shift, p.over_v));
            const float2 way = float2(dot(p.view, p.over_u), dot(p.view, p.over_v)) * (1.0f / std::sqrt(up * up + kThickSlant * kThickSlant));
            const float2 found = thick_seen(bumps, p, true).uv;
            const float2 step = rest + way * ((thick_level_of(p.word, bumps.light(found, 0.0f)) - 0.5f) * slime.relief + s.height) - found;
            const float far_ = std::sqrt(dot(step, step)) * 2011.0f;
            worst = std::fmax(worst, far_), off += far_ > 1.0f ? 1 : 0;
        }
        return off;
    };
    const int settled = astray(21.0f);
    const std::string farthest = std::to_string(worst);
    const int planted = astray(63.0f);
    expect(settled == 0 && planted > 100, "the look settles on the relief: " + std::to_string(settled) + " of 4000 do not, " + farthest + " units at most; planted " + std::to_string(planted));
    std::printf("thick liquids: the look ends within %s units of the relief (planted, too steep: %d of 4000 past 1)\n", farthest.c_str(), planted);
    // Honey: deep in the middle of a cell and thin at its rim, where the art's normals lean out or its corners are dark; the deeper the
    // darker and the redder. Its picture's clouds lie under its skin, so a cell seen from the side shows others: planted, none of any other kind.
    {
        const float3 map = {0.97f, 0.45f, 0.01f};
        double deep = 0.0, thin = 0.0, red_deep = 0.0, red_thin = 0.0, light_deep = 0.0, light_thin = 0.0;
        int slid = 0, ringed = 0, lined = 0, rings_planted = 0;
        for (int n = 0; n < 2000; ++n) {
            ThickPlace p = floor_at(3000.0f * one(random), 3000.0f * one(random), 60.0f * one(random), 1.0f);
            p.word = thick_word(kThickHoney, 5u, 31u);
            ThickPlace leaning = p, dark = p, side = p;
            leaning.smooth_ = normalize(float3(0.5f, 0.86f, 0.0f)), dark.rim = 1.0f, side.view = normalize(float3(0.7f, 0.7f, 0.0f));
            ThickLook a = thick_seen(field, p, true), b = thick_seen(field, leaning, true), c = thick_seen(field, dark, true), d = thick_seen(field, side, true);
            expect(a.deep >= 0.0f && a.deep <= 1.0f && b.deep < 0.05f && c.deep == 0.0f, "honey is thin at a cell's rim: " + std::to_string(b.deep));
            slid += std::fabs(d.deep - a.deep) > 0.02f ? 1 : 0;
            // Its bright lines lie where the honey itself leans: none near a cell's middle (4 degrees), where the waves in full drew small pale rings.
            ThickPlace level = p, cell_side = p;
            level.view = cell_side.view = normalize(float3(0.0f, 1.0f, 0.05f));  // straight down the lines have no way to lie by
            level.smooth_ = normalize(float3(0.05f, 1.0f, -0.05f));
            ThickKind waves = thick_kind_of(kThickHoney);
            waves.length_ = kThickFlowLength, waves.swell = kThickFlowSwell, waves.seconds = kThickFlowSeconds;
            const ThickSwell ripple = thick_swell(waves, level.place, level.smooth_, float3(level.width, 0.0f, 0.0f), float3(0.0f, 0.0f, level.width), level.seconds);
            rings_planted += thick_flow(normalize(level.smooth_ - ripple.rise), level.view) > 0.1f ? 1 : 0;
            cell_side.smooth_ = normalize(float3(0.2f, 0.97f, -0.15f));
            ringed += thick_seen(field, level, true).flow > 0.1f ? 1 : 0;
            lined += thick_seen(field, cell_side, true).flow > 0.1f ? 1 : 0;
            a.sheen = b.sheen = 0.0f;
            const float3 in = thick_paint(p.word, a, map, 0.1f).colour, out = thick_paint(p.word, b, map, 0.1f).colour;
            deep += a.deep, thin += b.deep, red_deep += in.x / in.y, red_thin += out.x / out.y, light_deep += in.y, light_thin += out.y;
            expect(in.x <= 1.0f && in.y <= 1.0f && in.z <= 1.0f && out.x <= 1.0f && out.y <= 1.0f && out.z <= 1.0f, "and sends no more light back than it takes");
            p.word = thick_word(kThickSlime, 5u, 31u);
            expect(thick_seen(field, p, true).deep == 0.0f, "no other liquid is told how deep it is");
        }
        expect(deep > thin + 600.0 && red_deep > 1.08 * red_thin && light_deep < 0.92 * light_thin, "honey is darker and redder the deeper it is");
        expect(slid > 200, "its clouds lie under its skin: " + std::to_string(slid));
        expect(ringed == 0 && lined > 100 && rings_planted > 20, "honey's bright lines run at a cell's sides alone: " + std::to_string(lined) + " there, " + std::to_string(ringed) +
                                                               " near its middle, planted (the waves in full) " + std::to_string(rings_planted));
        // Nothing laid on it is paler than its own gold: the soft light at its most leaves the blue under a tenth of the red (planted: the cream light).
        const auto blue = [&](const float3 sheen) { return (map.z + kThickHoneySheenMost * (sheen.z - map.z)) / (map.x + kThickHoneySheenMost * (sheen.x - map.x)); };
        expect(blue(kThickHoneySheen) < 0.03f && blue(float3(1.0f, 0.86f, 0.52f)) > 0.05f, "honey stays a deep gold under its own soft light");
    }
    // A slant look moves over the relief no farther than its height over the least slant.
    for (int n = 0; n < 2000; ++n) {
        ThickPlace p = floor_at(3000.0f * one(random), 3000.0f * one(random), 60.0f * one(random), 1.0f);
        const float a = 6.2831853f * one(random), up = 0.02f + 0.98f * one(random), flat = std::sqrt(1.0f - up * up);
        const float2 straight = thick_seen(field, p, true).uv;
        p.view = {flat * std::cos(a), up, flat * std::sin(a)};
        const ThickLook l = thick_seen(field, p, true);
        const float2 moved = l.uv - straight;
        expect(std::sqrt(dot(moved, moved)) * 2011.0f < (0.5f * slime.relief + 30.0f) / kThickSlant && l.shade >= 0.0f && l.shade <= 1.0f && std::isfinite(l.normal.x),
               "a grazing look stays near its place");
    }
}

}  // namespace

void the_exact_hit() {
    the_hit_is_the_visibility_buffers();
    the_parallax_is_the_height_tiers();
    thick_liquids_have_depth_and_a_slow_swell();
}

}  // namespace pbr_tests
