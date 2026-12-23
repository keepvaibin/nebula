// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Ice while tracing: the shaders' own text (runtime/shaders/rt/rt_ice.hlsli) against published numbers, a random walk through
// bubbles and Snell's law, and the facets, the streaks and the milky light it makes of the game's pictures.
#include "pbr_tests.h"

#include <cmath>
#include <random>

#include "galaxy/render/pbr/shader_words.h"
#include "galaxy/render/pbr/surface_closure.h"

namespace galaxy::pbr {
#include "../../../shaders/rt/rt_ice.hlsli"
}  // namespace galaxy::pbr

using namespace galaxy::pbr;

namespace pbr_tests {
namespace {

float part(float3 c, int k) { return k == 0 ? c.x : k == 1 ? c.y : c.z; }

// Warren and Brandt 2008 (atmos.uw.edu/ice_optical_constants, IOP_2008_ASCIItable.dat): the imaginary index at 610 nm, at 540 and
// 550 nm, at 460 and 470 nm.
void it_takes_what_ice_takes() {
    const double index[3] = {6.890e-9, 0.5 * (1.813e-9 + 2.289e-9), 0.5 * (1.325e-10 + 1.956e-10)};
    const double wave[3] = {610e-9, 545e-9, 465e-9};
    for (int k = 0; k < 3; ++k) {
        const double metre = 4.0 * 3.14159265358979 * index[k] / wave[k];
        expect(std::fabs(double(part(kIceTakes, k)) / metre - 1.0) < 0.002, "a metre of ice takes what the table says");
        for (const float metres : {0.1f, 1.0f, 7.0f}) {
            expect(near(part(ice_through(metres * kIceMetre), k), float(std::exp(-metre * metres)), 2e-3f), "and Beer and Lambert's share is left");
        }
    }
}

// Light in a half space of ice whose bubbles send it on every way alike, no skin: how much comes back.
float walked(float taken, float back, std::mt19937& dice) {
    std::uniform_real_distribution<float> any(0.0f, 1.0f);
    const float all = taken + back;
    double sum = 0.0;
    constexpr int kWalks = 20000;
    for (int i = 0; i < kWalks; ++i) {
        float depth = 0.0f, down = std::sqrt(any(dice)), held = 1.0f;  // even light from above
        for (int turn = 0; turn < 4000; ++turn) {
            depth += down * -std::log(1.0f - any(dice)) / all;
            if (depth < 0.0f) {
                sum += held;
                break;
            }
            held *= back / all;
            if (held < 1e-4f) {
                break;
            }
            down = 2.0f * any(dice) - 1.0f;
        }
    }
    return float(sum / kWalks);
}
void its_body_is_a_walk_through_bubbles() {
    std::mt19937 dice(12);
    for (const float back : {1.0f, 4.5f, 16.0f}) {
        const float3 body = ice_body(back);
        for (int k = 0; k < 3; ++k) {
            const float r = walked(part(kIceTakes, k), back, dice);
            expect(std::fabs(part(body, k) - r) < 0.02f, "a body of ice sends back what a walk through its bubbles does");
        }
        expect(body.z > body.y && body.y > body.x && body.z < 1.0f && body.x > 0.0f, "blue comes back the most and never more than went in");
    }
    // Out through the skin: a share K of what comes up is turned back down and comes round, again and again.
    for (const float body : {0.2f, 0.7f, 0.95f}) {
        float up = body, out = 0.0f;
        for (int i = 0; i < 400; ++i) {
            out += up * (1.0f - kIceKeeps);
            up *= kIceKeeps * body;
        }
        expect(near(ice_out(float3(body, body, body)).x, out, 1e-4f), "and its skin sends part of it round again");
    }
    expect(ice_body(16.0f).x > ice_body(4.5f).x && ice_body(4.5f).x > ice_body(1.0f).x, "more bubbles, whiter ice");
}

float3 any_way(std::mt19937& dice) {
    std::normal_distribution<float> to(0.0f, 1.0f);
    return normalize(float3(to(dice), to(dice), to(dice)));
}

void a_look_bends_into_it() {
    std::mt19937 dice(7);
    for (int i = 0; i < 2000; ++i) {
        const float3 n = any_way(dice);
        float3 v = any_way(dice);
        v = dot(v, n) < 0.0f ? v * -1.0f : v;
        if (dot(v, n) < 0.05f) {
            continue;
        }
        const IceWay w = ice_way(v, n);
        const float3 out = cross(v, n), in = cross(w.dir, n);
        expect(near(std::sqrt(dot(in, in)) * kIceIndex, std::sqrt(dot(out, out)), 2e-3f), "the sine in ice is the sine in air over 1.31 (Snell)");
        expect(near(dot(w.dir, n), -w.down, 2e-3f) && dot(w.dir, v) < 0.0f, "and the look goes down, on from the eye");
    }
}
// Two ways of a mesh's coordinate over a face, unit and across each other as a slanted mapping has them.
void two_ways(float3 n, std::mt19937& dice, float3& u, float3& v) {
    const float3 a = normalize(cross(n, any_way(dice))), b = cross(n, a);
    u = a;
    v = normalize(b + a * 0.3f);
}
void a_facet_leans_by_its_picture() {
    std::mt19937 dice(9);
    for (int i = 0; i < 500; ++i) {
        const float3 n = any_way(dice);
        float3 u, v;
        two_ways(n, dice, u, v);
        const float3 low = ice_facet(n, u, v, 0.0f), high = ice_facet(n, u, v, 1.0f);
        expect(dot(low, n) > 0.97f && dot(high, n) > 0.97f, "a facet leans some degrees and no more: a slab stays a slab");
        expect(dot(low, high) < 0.996f, "two facets of two lights mirror two ways");
        expect(near(dot(ice_facet(n, u, v, 0.45f), n), 1.0f, 1e-5f), "and the middle light is the face itself");
        // A coordinate that gives no way over the face (a mesh with none) leaves it as it is.
        const float3 none(0.0f, 0.0f, 0.0f);
        expect(near(dot(ice_facet(n, none, none, 1.0f), n), 1.0f, 1e-5f), "no coordinate, no lean");
    }
}
void a_streak_rises_gently() {
    std::mt19937 dice(11);
    std::uniform_real_distribution<float> any(0.0f, 2.0f);
    for (int i = 0; i < 500; ++i) {
        const float3 n = any_way(dice);
        float3 u, v;
        two_ways(n, dice, u, v);
        const float3 rise = u * any(dice), skin = ice_streaked(n, rise);
        expect(dot(skin, n) > 0.99f && dot(skin, u) <= 1e-5f, "a streak's skin leans back from its rise, a little");
        expect(near(dot(ice_streaked(n, float3(0.0f, 0.0f, 0.0f)), n), 1.0f, 1e-5f), "even ice is even");
    }
}
void its_light_is_milk_and_never_more_than_came() {
    float before = -1.0f;
    for (int i = 0; i <= 20; ++i) {
        const float a = float(i) / 20.0f;
        const float m = ice_milk(a, a);
        expect(m >= before && m >= 0.0f && m < 0.8f, "lighter facets are milkier, and the ice is still looked through");
        before = m;
        const float r = ice_skin_rough(a);
        expect(r >= 0.05f && r <= 0.10f, "its skin is clear ice's");
    }
    expect(ice_milk(0.0f, 0.0f) == 0.0f, "between its facets it is clear");
    for (const float3 c : {kIceMilk, kIceStreakLight, kIceStreakDark, kIceWallLight, kIceWallDark}) {
        expect(c.x < 0.95f && c.y < 0.95f && c.z < 0.95f && c.z >= c.x, "ice sends back less than came, and blue the most");
    }
    const float3 weights(0.2126f, 0.7152f, 0.0722f);
    expect(dot(kIceStreakDark, weights) > 0.3f && dot(kIceWallDark, weights) > 0.2f, "ice is never dark, between its streaks or on its far wall");
    expect(dot(kIceStreakLight, weights) > dot(kIceStreakDark, weights) && dot(kIceWallLight, weights) > dot(kIceWallDark, weights), "and its light parts are lighter");
    const float3 shade = ice_light(float3(0.0f, 0.0f, 0.0f), float3(1.0f, 1.0f, 1.0f), float3(0.0f, 0.0f, 0.0f), -1.0f);
    const float3 sun = ice_light(float3(1.0f, 1.0f, 1.0f), float3(1.0f, 1.0f, 1.0f), float3(0.0f, 0.0f, 0.0f), 1.0f);
    expect(shade.x > 0.15f && near(sun.x, 1.0f, 1e-5f), "in shadow it is not black, in the sun it has the sun's light and no more");
}
void only_ice_is_ice() {
    expect(ice_kind(0xFFFFu | kIceClear << 16u) == kIceClear && ice_kind(0xFFFFu | kIceWhite << 16u | 31u << 25u) == kIceWhite, "ice's words name ice");
    for (uint kind = 0u; kind < 16u; ++kind) {
        if (kind != kIceClear && kind != kIceWhite) {
            expect(ice_kind(0xFFFFu | kind << 16u) == 0u, "no other surface's do");
        }
        expect(ice_kind(42u | kind << 16u) == 0u, "nor a height map's");
    }
}

}  // namespace

void ice() {
    it_takes_what_ice_takes();
    its_body_is_a_walk_through_bubbles();
    a_look_bends_into_it();
    a_facet_leans_by_its_picture();
    a_streak_rises_gently();
    its_light_is_milk_and_never_more_than_came();
    only_ice_is_ice();
}

}  // namespace pbr_tests
