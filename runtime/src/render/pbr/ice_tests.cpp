// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Ice while tracing: the shaders' own text (runtime/shaders/rt/rt_ice.hlsli) against published numbers, a random walk through
// bubbles and Snell's law, and the facets, the streaks and the light it makes of the game's pictures.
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
        for (int k = 0; k <= 10; ++k) {
            const float level = 0.1f * float(k);
            const float3 a = ice_facet(n, u, v, level, 1.0f), next = ice_facet(n, u, v, level + 0.05f, 1.0f);
            expect(dot(a, n) > 0.996f && dot(a, n) < 0.9995f, "a facet leans 2 to 5 degrees: a slab stays a slab, and what is seen in it whole");
            expect(dot(a, next) < 0.9995f, "two facets of near lights mirror two ways");
            expect(near(dot(ice_facet(n, u, v, level, 0.0f), n), 1.0f, 1e-5f), "too far off to be told apart, the face is even");
        }
        // Halfway between two facets the face leans no further than either.
        const float3 between = ice_leaned(n, ice_lean(u, v, 0.2f) * 0.5f + ice_lean(u, v, 0.7f) * 0.5f, 1.0f);
        expect(dot(between, n) >= dot(ice_facet(n, u, v, 0.2f, 1.0f), n) - 1e-4f, "an edge between two facets lies between their leans");
        // A coordinate that gives no way over the face (a mesh with none) leaves it as it is.
        const float3 none(0.0f, 0.0f, 0.0f);
        expect(near(dot(ice_facet(n, none, none, 1.0f, 1.0f), n), 1.0f, 1e-5f), "no coordinate, no lean");
    }
    float before = 2.0f;
    for (int i = 0; i <= 40; ++i) {
        const float told = ice_told(0.5f * float(i));
        expect(told >= 0.0f && told <= 1.0f && told <= before, "the wider the footprint the less a facet is told apart");
        before = told;
    }
    expect(ice_told(1.0f) == 1.0f && ice_told(10.0f) == 0.0f, "near, whole; a facet a pixel, not at all");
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
// Freezeflame's own registers: its lake (55 77 92, four times), its islands (40 38 122, twice), its slide (202 253 254 less a half).
void its_light_is_the_games_and_never_more_than_came() {
    const float3 lake(110.0f / 255.0f, 154.0f / 255.0f, 184.0f / 255.0f), island(40.0f / 255.0f, 38.0f / 255.0f, 122.0f / 255.0f),
        slide(75.0f / 255.0f, 126.0f / 255.0f, 127.0f / 255.0f);
    expect(near(ice_ring(0.433f), 0.145f, 0.005f) && ice_ring(0.2f) == 0.0f && ice_ring(1.0f) < 0.7f, "the second picture is the first, darkened");
    for (const float3 own : {lake, island}) {
        float before = -1.0f;
        for (int i = 0; i <= 20; ++i) {
            const float picture = 0.035f * float(i);
            const float3 c = ice_glow(own, picture, 0.0f);
            expect(c.z >= before && c.z <= 0.9f && c.z >= c.x, "a lighter facet gives more light, blue the most, and never all that came");
            before = c.z;
        }
        expect(near(ice_glow(own, 0.0f, 0.0f).z, 0.0f, 1e-6f), "between its facets it is clear");
    }
    float3 last = ice_dye(0.0f);
    expect(near(last.x, 1.0f, 1e-6f) && near(last.z, 1.0f, 1e-6f), "at its skin it takes nothing");
    for (int i = 1; i <= 20; ++i) {
        const float3 dye = ice_dye(25.0f * float(i));
        expect(dye.x < last.x && dye.z < last.z && dye.x < dye.y && dye.y < dye.z, "the deeper the look goes in it, the bluer and dimmer what comes back");
        last = dye;
    }
    expect(ice_lit(1.0f) == 1.0f && ice_lit(ice_lit_kept(0.0f)) == 0.0f && ice_lit_kept(0.0f) > 0.0f && near(ice_lit(ice_lit_kept(kIceLitAt)), 0.632f, 1e-3f), "its light stands before what is deep in it, not before what is at its skin");
    expect(ice_glow(island, 0.3f, 0.0f).x < 0.5f * ice_glow(lake, 0.3f, 0.0f).x, "an island is a deeper blue than the lake");
    expect(ice_frost(slide, 0.0f).x > 0.12f && ice_frost(slide, 1.0f).x > 0.4f && ice_frost(slide, 1.0f).x < 0.8f * ice_frost(slide, 1.0f).y, "the slide is pale in its own teal, in its scratches too");
    expect(ice_frost(slide, 1.0f).y < 0.85f && ice_frost(slide, 1.0f).y > 2.0f * ice_frost(slide, 0.0f).y, "and no white slab: its streaks show");
    const float mirrored = 0.018f + (ice_frost(slide, 1.0f).y - 0.018f) * kIceFrostMirror, white = ice_frost(slide, 1.0f).y * (1.0f - kIceFrostMirror);
    expect(mirrored > 0.15f && mirrored < 0.35f && white > 2.0f * mirrored, "it mirrors a slab's share of what stands over it, and is frosted for the rest");
    for (int i = 0; i <= 20; ++i) {
        const float a = float(i) / 20.0f, r = ice_skin_rough(a), turned = ice_crack(a);
        expect(r >= 0.03f && r <= 0.10f, "its skin is clear ice's");
        expect(turned >= 0.0f && turned + kIceMirrorShown <= 0.46f, "a crack turns back a half at the most");
    }
    // Its sheets, cracks of air: clear to a look straight at them, a mirror past ice's angle of whole reflection (49.8 degrees).
    expect(near(ice_sheet_share(1.0f), kIceSheetFrost, 1e-6f) && ice_sheet_share(0.6f) == 1.0f && ice_sheet_share(0.0f) == 1.0f, "a crack is clear or a mirror by the look's angle");
    expect(ice_sheet_share(0.72f) < 0.35f && ice_sheet_share(0.66f) > ice_sheet_share(0.72f), "and turns from the one to the other near that angle");
    expect(ice_taken(0.0f) == 1.0f && ice_taken(kIceOpenReach) == 0.0f && ice_taken(60.0f) > 0.6f && ice_taken(150.0f) < 0.3f, "what stands on it is dark about its foot alone");
    expect(ice_open(0.0f) == 1.0f && ice_open(1.0f) == 0.0f && ice_open(0.05f) > 0.9f && ice_open(0.45f) < 0.35f, "a foot is dark, and what stands far off takes next to nothing");
    expect(ice_through_open(1.0f) == 1.0f && ice_through_open(0.5f) < 0.75f, "and the look through it with it");
    expect(ice_bend(0xFFFFu | kIceClear << 16u | 31u << 20u, 1.0f) == 2.0f && ice_bend(0xFFFFu, 1.0f) == 0.0f, "how far a level moves the read is the row's");
    const float3 shade = ice_light(float3(0.0f, 0.0f, 0.0f), float3(1.0f, 1.0f, 1.0f), float3(0.0f, 0.0f, 0.0f), -1.0f, 1.0f);
    const float3 sun = ice_light(float3(1.0f, 1.0f, 1.0f), float3(1.0f, 1.0f, 1.0f), float3(0.0f, 0.0f, 0.0f), 1.0f, 1.0f);
    const float3 foot = ice_light(float3(1.0f, 1.0f, 1.0f), float3(1.0f, 1.0f, 1.0f), float3(0.0f, 0.0f, 0.0f), 1.0f, 0.5f);
    expect(near(foot.x, 0.5f * sun.x, 1e-5f), "at the foot of what stands on it the sun's light in it is less too");
    expect(shade.x > 0.1f && shade.x < 0.25f && near(sun.x, 1.0f, 1e-5f), "in shadow it is not black, in the sun it has the sun's light and no more");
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
    its_light_is_the_games_and_never_more_than_came();
    only_ice_is_ice();
}

}  // namespace pbr_tests
