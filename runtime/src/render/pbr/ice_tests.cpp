// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Ice while tracing: the shaders' own text (runtime/shaders/rt/rt_ice.hlsli) against published numbers, a random walk through
// bubbles and planes met the slow way.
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

// The nearest site of a wide search: the cell a place truly lies in.
uint true_cell(float3 p) {
    const int cx = int(std::floor(p.x)), cy = int(std::floor(p.y)), cz = int(std::floor(p.z));
    float best = 1e9f;
    uint id = 0u;
    for (int z = -2; z <= 2; ++z) {
        for (int y = -2; y <= 2; ++y) {
            for (int x = -2; x <= 2; ++x) {
                const IceSite s = ice_site(cx + x, cy + y, cz + z);
                const float3 d = s.at - p;
                if (dot(d, d) < best) {
                    best = dot(d, d);
                    id = s.id;
                }
            }
        }
    }
    return id;
}
// A look followed from wall to wall against the same look walked in small steps, and the same wall from two eyes.
void a_crack_stands_where_it_is() {
    std::mt19937 dice(7);
    std::uniform_real_distribution<float> any(-20.0f, 20.0f);
    int asked = 0, right = 0, plane = 0;
    for (int i = 0; i < 400; ++i) {
        const float3 from(any(dice), any(dice), any(dice)), way = any_way(dice);
        IceCell cell = ice_cell(from);
        expect(cell.site.id == true_cell(from), "a place lies in the cell of its nearest site");
        float gone = 0.0f;
        for (int n = 0; n < 3; ++n) {
            const IceWall w = ice_wall(cell, from, way, gone);
            float walked_to = gone + 1e-4f;
            while (walked_to < gone + 4.0f && true_cell(from + way * walked_to) == cell.site.id) {
                walked_to += 0.002f;
            }
            ++asked;
            right += std::fabs(walked_to - w.at) < 0.005f ? 1 : 0;
            // From another eye the look to that point meets the same plane there: it is a place, no picture moved along.
            const float3 at = from + way * w.at, eye = from + cross(way, any_way(dice)) * 0.05f, there = normalize(at - eye);
            if (ice_cell(eye).site.id == cell.site.id && n == 0) {
                const IceWall seen = ice_wall(ice_cell(eye), eye, there, 0.0f);
                const float3 d = eye + there * seen.at - at;
                plane += seen.to.site.id != w.to.site.id || dot(d, d) < 1e-5f ? 0 : 1;
            }
            gone = w.at;
            cell = w.to;
        }
    }
    expect(right > asked * 98 / 100, "a look meets the walls a walk in small steps meets (" + std::to_string(right) + " of " + std::to_string(asked) + ")");
    expect(plane == 0, "and two eyes see a wall at one place");
}

void the_noise_has_its_own_slope() {
    std::mt19937 dice(3);
    std::uniform_real_distribution<float> any(-30.0f, 30.0f);
    float worst = 0.0f;
    for (int i = 0; i < 400; ++i) {
        const float3 p(any(dice), any(dice), any(dice));
        const float3 s = ice_noise(p).slope;
        const float h = 2e-3f;
        const float3 d((ice_noise(p + float3(h, 0, 0)).value - ice_noise(p - float3(h, 0, 0)).value) / (2 * h),
                       (ice_noise(p + float3(0, h, 0)).value - ice_noise(p - float3(0, h, 0)).value) / (2 * h),
                       (ice_noise(p + float3(0, 0, h)).value - ice_noise(p - float3(0, 0, h)).value) / (2 * h));
        const float3 off = s - d;
        worst = std::fmax(worst, dot(off, off));
    }
    expect(worst < 1e-3f, "the relief's normal is its height's");
}

IcePlace place_at(float3 at, float width, std::mt19937& dice) {
    IcePlace p;
    p.place = at;
    p.normal = any_way(dice);
    p.view = any_way(dice);
    if (dot(p.view, p.normal) < 0.0f) {
        p.view = p.view * -1.0f;
    }
    p.width = width;
    p.light = -1.0f;
    p.kept = 1.0f;
    return p;
}
void it_is_bright_and_never_more_than_white() {
    std::mt19937 dice(5);
    std::uniform_real_distribution<float> any(-9000.0f, 9000.0f), light(0.0f, 1.0f);
    for (const uint kind : {kIceClear, kIceWhite}) {
        float darkest = 1.0f, bluest = 1.0f, most = 0.0f, least_way = 1.0f;
        for (int i = 0; i < 3000; ++i) {
            IcePlace p = place_at(float3(any(dice), any(dice), any(dice)), 0.5f + 30.0f * light(dice), dice);
            p.light = i % 2 == 0 ? light(dice) : -1.0f;
            const IceLook l = ice_look(kind, p, i % 3 != 0);
            darkest = std::fmin(darkest, dot(l.colour, float3(0.2126f, 0.7152f, 0.0722f)));
            bluest = std::fmin(bluest, l.colour.z);  // the least blue of all
            most = std::fmax(most, std::fmax(l.colour.x, std::fmax(l.colour.y, l.colour.z)));
            least_way = std::fmin(least_way, dot(l.normal, p.normal));
            expect(l.colour.z >= l.colour.x && l.rough > 0.05f && l.rough < 0.9f && l.lost >= 0.0f, "ice is blue where it has a hue");
        }
        expect(darkest > 0.12f && bluest > 0.45f, "ice is never dark: the deepest of it is still a clear blue");
        expect(most < 0.97f, "nor sends back more than came");
        expect(least_way > 0.9f, "and its skin is nearly even");
    }
}
// Far off, what is finer than a pixel is its mean: two places beside each other look alike.
void it_is_quiet_from_far() {
    std::mt19937 dice(9);
    std::uniform_real_distribution<float> any(-9000.0f, 9000.0f);
    float worst = 0.0f;
    for (int i = 0; i < 300; ++i) {
        IcePlace p = place_at(float3(any(dice), any(dice), any(dice)), 900.0f, dice);
        const IceLook a = ice_look(kIceClear, p, true);
        p.place = p.place + any_way(dice) * 450.0f;
        const IceLook b = ice_look(kIceClear, p, true);
        const float3 d = a.colour - b.colour;
        worst = std::fmax(worst, std::sqrt(dot(d, d)));
    }
    expect(worst < 0.03f, "ice far off does not flicker (" + std::to_string(worst) + ")");
}
// What stands in ice that is looked through: a share of the look, never more light than came, nothing in no ice, calm from far.
void what_is_in_it_is_seen_through_it() {
    std::mt19937 dice(21);
    std::uniform_real_distribution<float> any(-9000.0f, 9000.0f);
    const IceKind k = ice_kind_of(kIceClear);
    float most = 0.0f, least = 1.0f, mean = 0.0f, none = 0.0f, worst = 0.0f;
    for (int i = 0; i < 2000; ++i) {
        IcePlace p = place_at(float3(any(dice), any(dice), any(dice)), 2.0f, dice);
        const IceWithin w = ice_within(k, p, 250.0f);
        expect(w.cover >= 0.0f && w.cover <= 1.0f && w.colour.x < 0.97f && w.colour.z >= w.colour.x - 1e-4f, "a share of the look, white or blue");
        most = std::fmax(most, w.cover);
        least = std::fmin(least, w.cover);
        mean += w.cover / 2000.0f;
        none = std::fmax(none, ice_within(k, p, 0.0f).cover);
        p.width = 900.0f;
        const float a = ice_within(k, p, 250.0f).cover;
        p.place = p.place + any_way(dice) * 450.0f;
        worst = std::fmax(worst, std::fabs(a - ice_within(k, p, 250.0f).cover));
    }
    expect(none < 1e-4f, "no ice, no cracks");
    expect(mean > 0.10f && mean < 0.55f && least < 0.08f && most > 0.6f, "clear here and white there (" + std::to_string(least) + " " + std::to_string(mean) + " " + std::to_string(most) + ")");
    expect(worst < 0.03f, "calm from far (" + std::to_string(worst) + ")");
}
// Its bubbles are round, hang at true depths and are gone before they are under two pixels; its scratches too.
void what_is_fine_in_it_is_near_alone() {
    std::mt19937 dice(33);
    std::uniform_real_distribution<float> any(-9000.0f, 9000.0f);
    float near_ = 0.0f, far_ = 0.0f, lines = 0.0f, far_lines = 0.0f;
    for (int i = 0; i < 20000; ++i) {
        const float3 at = float3(any(dice), any(dice), any(dice)), n = any_way(dice);
        const IceWay w = ice_way(n, n);
        const IceBubbles b = ice_bubbles(at, w, 0.5f, 1e6f);
        expect(b.left > 0.1f && b.left <= 1.0f && b.lit.x >= 0.0f && b.lit.z <= 0.95f * (1.0f - b.left) + 1e-5f, "bubbles give back no more than they take");
        near_ += 1.0f - b.left;
        far_ = std::fmax(far_, 1.0f - ice_bubbles(at, w, 7.3f, 1e6f).left);
        lines += ice_scratches(at, n, 0.6f, 0.5f);
        far_lines = std::fmax(far_lines, ice_scratches(at, n, 2.0f * kIceScratch, 0.5f));
    }
    expect(near_ / 20000.0f > 0.002f && near_ / 20000.0f < 0.06f && far_ == 0.0f, "bubbles near the eye, none far (" + std::to_string(near_ / 20000.0f) + " " + std::to_string(far_) + ")");
    expect(lines / 20000.0f > 0.001f && lines / 20000.0f < 0.05f && far_lines == 0.0f, "scratches near the eye, none far (" + std::to_string(lines / 20000.0f) + ")");
    // A bubble stands where it is: from any side the look through its middle meets it.
    int met = 0, seen = 0;
    for (int i = 0; i < 200000 && seen < 300; ++i) {
        const float3 at = float3(any(dice), any(dice), any(dice)), up = float3(0.0f, 1.0f, 0.0f);
        const IceBubbles b = ice_bubbles(at, ice_way(up, up), 0.5f, 1e6f);
        if (b.left > 0.45f) {
            continue;
        }
        // At one of the three depths: the place there is held, the eye moves.
        ++seen;
        const float depths[3] = {5.0f, 17.0f, 40.0f};
        const float3 beside = normalize(float3(0.5f, 1.0f, 0.2f));
        const IceWay w = ice_way(beside, up);
        bool any_met = false;
        for (float d : depths) {
            const float3 held = at - up * d;
            any_met = any_met || ice_bubbles(held - w.dir * (d / w.down), w, 0.5f, 1e6f).left < 0.6f;
        }
        met += any_met ? 1 : 0;
    }
    expect(seen >= 100 && met >= seen - 2, "a bubble keeps its place as the eye moves (" + std::to_string(met) + " of " + std::to_string(seen) + ")");
}
// Two rows whose pictures say where the frost lies are one ice under it: the slide of Freezeflame and what lies at its top.
void a_slide_and_its_top_are_one_ice() {
    std::mt19937 dice(35);
    std::uniform_real_distribution<float> any(-9000.0f, 9000.0f);
    float apart = 0.0f;
    for (int i = 0; i < 300; ++i) {
        IcePlace p = place_at(float3(any(dice), any(dice), any(dice)), 2.0f, dice);
        p.light = 0.4f;
        const IceLook a = ice_look(kIceClear, p, true), b = ice_look(kIceWhite, p, true);
        expect(a.colour.x == b.colour.x && a.colour.z == b.colour.z && a.rough == b.rough, "one body, one skin");
        p.light = -1.0f;
        apart += std::fabs(ice_look(kIceClear, p, true).colour.x - ice_look(kIceWhite, p, true).colour.x) / 300.0f;
    }
    expect(apart > 0.05f, "without a picture white ice is whiter (" + std::to_string(apart) + ")");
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
    a_crack_stands_where_it_is();
    the_noise_has_its_own_slope();
    it_is_bright_and_never_more_than_white();
    it_is_quiet_from_far();
    what_is_in_it_is_seen_through_it();
    what_is_fine_in_it_is_near_alone();
    a_slide_and_its_top_are_one_ice();
    only_ice_is_ice();
}

}  // namespace pbr_tests
