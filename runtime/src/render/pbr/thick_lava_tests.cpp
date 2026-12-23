// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Lava while tracing: the shaders' own text (runtime/shaders/rt/rt_thick.hlsli, rt_thick_lava.hlsli) on a made picture of
// plates and cracks, each rule also asked of a fault planted in it, which it has to refuse.
#include "pbr_tests.h"

#include <array>
#include <cmath>
#include <functional>
#include <vector>

#include "galaxy/render/pbr/shader_words.h"
#include "galaxy/render/pbr/surface_closure.h"

namespace galaxy::pbr {
#include "../../../shaders/rt/rt_thick_lava.hlsli"
}  // namespace galaxy::pbr

using namespace galaxy::pbr;

namespace pbr_tests {
namespace {

constexpr int kSide = 512;
constexpr float kRepeat = 900.0f;  // units a repeat of the picture
constexpr uint kLavaWord = 0xFFFFu | kThickLava << 16u | 31u << 25u, kCrustWord = 0xFFFFu | kThickLavaCrust << 16u | 31u << 25u,
               kSlimeWord = 0xFFFFu | kThickSlime << 16u | 31u << 25u;

// The height the cook lays in alpha: plates of 1 with cracks along a grid of slanted lines, and its levels.
struct Height {
    std::vector<std::vector<float>> levels_;
    Height() {
        std::vector<float> top(std::size_t{kSide} * kSide);
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) {
                const float u = (float(x) + 0.5f) / float(kSide), v = (float(y) + 0.5f) / float(kSide);
                const float a = std::fabs(std::sin(3.14159265f * (3.0f * u + v))), b = std::fabs(std::sin(3.14159265f * (u - 2.0f * v)));
                top[std::size_t(y) * kSide + std::size_t(x)] = std::fmin(1.0f, 4.0f * std::fmin(a, b));
            }
        }
        levels_.push_back(top);
        for (int side = kSide / 2; side >= 1; side /= 2) {
            const std::vector<float>& from = levels_.back();
            std::vector<float> to(std::size_t(side) * std::size_t(side));
            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    const auto at = [&](int i, int j) { return from[std::size_t(2 * y + j) * std::size_t(2 * side) + std::size_t(2 * x + i)]; };
                    to[std::size_t(y) * std::size_t(side) + std::size_t(x)] = (at(0, 0) + at(1, 0) + at(0, 1) + at(1, 1)) / 4.0f;
                }
            }
            levels_.push_back(to);
        }
    }
};
struct Field {
    const Height* of;
    float2 size(uint level) const { return {float(kSide >> level), float(kSide >> level)}; }
    uint levels() const { return uint(of->levels_.size()); }
    float texel(int x, int y, uint level) const {
        const int side = kSide >> level;
        const auto in_ = [&](int v) { return std::size_t(((v % side) + side) % side); };
        return of->levels_[level][in_(y) * std::size_t(side) + in_(x)];
    }
    float light(float2 uv, float lod) const {
        const uint level = uint(std::lround(lod));
        const float x = uv.x * size(level).x - 0.5f, y = uv.y * size(level).y - 0.5f, fx = x - std::floor(x), fy = y - std::floor(y);
        const int i = int(std::floor(x)), j = int(std::floor(y));
        return lerp(lerp(texel(i, j, level), texel(i + 1, j, level), fx), lerp(texel(i, j + 1, level), texel(i + 1, j + 1, level), fx), fy);
    }
};

// A level pool seen from `view`, a pixel `width` units wide at `x`, `z`.
ThickPlace place_of(uint word, float x, float z, float3 view, float width, float seconds) {
    ThickPlace p;
    p.word = word;
    p.uv = {x / kRepeat, z / kRepeat};
    p.over_u = {1.0f / kRepeat, 0.0f, 0.0f};
    p.over_v = {0.0f, 0.0f, 1.0f / kRepeat};
    p.place = {x, 0.0f, z};
    p.facet = p.smooth_ = {0.0f, 1.0f, 0.0f};
    p.view = normalize(view);
    p.sun = normalize(float3(0.3f, 0.8f, 0.2f));
    p.width = width;
    p.steps = float4(width / kRepeat, 0.0f, 0.0f, width / kRepeat);
    p.seconds = seconds;
    p.rim = 0.0f;
    return p;
}

// The slope a normal stands for, and the most by which it is off the slope of `height` about a pool: the height's own
// differences over the surface.
float normal_off_height(const std::function<ThickLook(ThickPlace)>& look, uint word) {
    const ThickKind kind = thick_kind_of(thick_kind(word));
    float worst = 0.0f;
    for (int n = 0; n < 400; ++n) {
        const float x = 37.0f * float(n), z = 53.0f * float(n) + 11.0f, step_ = 2.0f;
        const auto at = [&](float dx, float dz) { return look(place_of(word, x + dx, z + dz, {0.0f, 1.0f, 0.0f}, 0.05f, 0.0f)); };
        // At second 0 only waves past the first rise; their slope is asked below by itself, so the still picture is read here.
        const float2 rise((at(step_, 0.0f).height - at(-step_, 0.0f).height) * kind.relief / (2.0f * step_),
                          (at(0.0f, step_).height - at(0.0f, -step_).height) * kind.relief / (2.0f * step_));
        const float3 normal = at(0.0f, 0.0f).normal;
        const float dx = -normal.x / normal.y - rise.x, dz = -normal.z / normal.y - rise.y;
        worst = std::fmax(worst, std::sqrt(dx * dx + dz * dz));
    }
    return worst;
}

// How far the swell of a kind lifts, and its fastest change, units and units a second.
struct Calm {
    float most = 0.0f, fastest = 0.0f;
};
Calm calm_of(const ThickKind& kind) {
    Calm c;
    const float3 up(0.0f, 1.0f, 0.0f), none;
    for (int n = 0; n < 4000; ++n) {
        const float3 at(311.0f * float(n % 61), 0.0f, 197.0f * float(n % 53));
        const float seconds = 0.9f * float(n);
        const float a = thick_swell(kind, at, up, none, none, seconds).height, b = thick_swell(kind, at, up, none, none, seconds + 0.05f).height;
        c.most = std::fmax(c.most, std::fabs(a));
        c.fastest = std::fmax(c.fastest, std::fabs(b - a) / 0.05f);
    }
    return c;
}
bool calmer(const ThickKind& kind, const ThickKind& than) {
    const Calm a = calm_of(kind), b = calm_of(than);
    return a.most > 0.0f && a.most < b.most && a.fastest < 0.6f * b.fastest;
}

// The most a pool's height changes over the 0.008 seconds about the `hour` a clock wraps at.
float jump_at_the_hour(const ThickKind& kind, float hour) {
    float worst = 0.0f;
    for (int n = 0; n < 200; ++n) {
        const float3 at(173.0f * float(n), 0.0f, 91.0f * float(n)), up(0.0f, 1.0f, 0.0f), none;
        const ThickSwell a = thick_swell(kind, at, up, none, none, hour - 0.004f), b = thick_swell(kind, at, up, none, none, 0.004f);
        worst = std::fmax(worst, std::fabs(a.height - b.height));
    }
    return worst;
}

float light_of(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }

void the_relief_is_the_pictures() {
    const Height height;
    const Field field{&height};
    const auto shown = [&](ThickPlace p) { return thick_seen(field, p, false); };
    // The swell's own slope at any time is under this, and is no part of the picture's.
    const auto swell = thick_kind_of(kThickLava);
    const float waves = float(kThickWaves) * swell.swell * kThickTurn / swell.length_ + 0.02f;
    expect(normal_off_height(shown, kLavaWord) < waves, "the normal of lava is its height's");
    expect(normal_off_height([&](ThickPlace p) { ThickLook l = shown(p); l.normal.x = -l.normal.x; return l; }, kLavaWord) > waves,
           "a normal turned the wrong way is refused");
    // The plates stand over the cracks, seen from above.
    const float plate = shown(place_of(kLavaWord, 150.0f, 0.0f, {0.0f, 1.0f, 0.0f}, 0.05f, 0.0f)).height;
    const float crack = shown(place_of(kLavaWord, 0.0f, 0.0f, {0.0f, 1.0f, 0.0f}, 0.05f, 0.0f)).height;
    expect(plate > crack + 0.4f, "a plate stands over a crack: " + std::to_string(plate) + " over " + std::to_string(crack));
    // Laid twice (the game's own way), it is one surface: the slope is the height's, and it meets itself a repeat on.
    const uint twice = kLavaWord | kThickTwice;
    expect(thick_is_lava(twice) && thick_level_of(twice, 0.3f) == thick_level_of(kLavaWord, 0.3f), "the bit of the second layer is no part of the word's lights");
    int astray = 0, unmet = 0, turned = 0;
    for (int n = 0; n < 500; ++n) {
        const float2 uv = {0.0137f * float(n), 0.0291f * float(n)};
        const float d = 1.0f / 4096.0f;
        const auto high = [&](float x, float y) { return thick_relief_whole(field, twice, {uv.x + x, uv.y + y}, 2.0f).height; };
        const ThickRelief r = thick_relief_whole(field, twice, uv, 2.0f);
        const float2 slope = {(high(d, 0.0f) - high(-d, 0.0f)) / (2.0f * d), (high(0.0f, d) - high(0.0f, -d)) / (2.0f * d)};
        const auto off = [&](float2 a) { return std::fabs(a.x - slope.x) + std::fabs(a.y - slope.y) > 0.25f; };
        astray += off(r.slope) ? 1 : 0;
        turned += off({r.slope.y, r.slope.x}) ? 1 : 0;
        unmet += std::fabs(high(1.0f, 0.0f) - r.height) + std::fabs(high(0.0f, 1.0f) - r.height) + std::fabs(high(-2.0f, 3.0f) - r.height) > 0.01f ? 1 : 0;
    }
    expect(astray <= 5 && unmet == 0, "two layers' slope is their height's and they meet: " + std::to_string(astray) + ", " + std::to_string(unmet));
    expect(turned > 250, "a slope with its two ways changed is refused: " + std::to_string(turned));
    // From far off the relief is roughness, not slope: its share of the light's spread is kept.
    const ThickLook near_ = shown(place_of(kLavaWord, 150.0f, 40.0f, {0.0f, 1.0f, 0.0f}, 0.05f, 0.0f));
    const ThickLook far_ = shown(place_of(kLavaWord, 150.0f, 40.0f, {0.0f, 1.0f, 0.0f}, 60.0f, 0.0f));
    expect(near_.slope_lost < 1e-3f && far_.slope_lost > 0.02f, "what a wide pixel cannot show goes into the roughness");
    // A picture laid six times as wide keeps its shape: the plates' slopes shrink with the square root at most.
    const auto steep = [&](float wide, uint word) {
        float sum = 0.0f;
        for (int i = 0; i < 400; ++i) {
            const float x = float(i % 20) * kRepeat * wide / 20.0f, z = float(i / 20) * kRepeat * wide / 20.0f;
            ThickPlace p = place_of(word, x, z, {0.0f, 1.0f, 0.0f}, 0.05f, 0.0f);
            p.uv = {x / (kRepeat * wide), z / (kRepeat * wide)};
            p.over_u = {1.0f / (kRepeat * wide), 0.0f, 0.0f};
            p.over_v = {0.0f, 0.0f, 1.0f / (kRepeat * wide)};
            const float up = shown(p).normal.y;
            sum += (1.0f - up * up) / (up * up);
        }
        return std::sqrt(sum / 400.0f);
    };
    const float own = steep(1.0f, kLavaWord), wide = steep(3.0f, kLavaWord);
    expect(wide > 0.7f * own, "lava laid wide is not flat: " + std::to_string(wide) + " against " + std::to_string(own));
    expect(!(steep(3.0f, kSlimeWord) > 0.7f * steep(1.0f, kSlimeWord)), "a relief that does not grow is refused");
}

void the_swell_is_thick() {
    const ThickKind lava = thick_kind_of(kThickLava), crust = thick_kind_of(kThickLavaCrust), slime = thick_kind_of(kThickSlime);
    expect(calmer(lava, slime), "lava's swell is lower and slower than the swamp's");
    expect(calmer(crust, lava), "and its crust's than the melt's");
    ThickKind quick = lava;
    quick.seconds = slime.seconds;
    quick.swell = slime.swell;
    expect(!calmer(quick, slime), "a lava as lively as the swamp is refused");
    for (const ThickKind& kind : {lava, crust}) {
        expect(jump_at_the_hour(kind, kThickHour) < 0.012f * calm_of(kind).fastest, "nothing jumps where the clock comes round");
    }
    expect(jump_at_the_hour(lava, kThickHour * 0.987f) > 0.012f * calm_of(lava).fastest, "a clock that comes round between waves is refused");
}

void no_veil_lies_on_the_melt() {
    // A smooth melt under a sky as bright as the stage's white, from straight down to 2 degrees over its face: what it mirrors
    // is less than the light of the game's red (0.35 of white in red, 0.09 in luminance), so the red stays the picture's.
    const auto veil = [](bool outshone) {
        float most = 0.0f;
        for (int i = 1; i < 90; ++i) {
            PbrSurface s{};
            s.albedo = kLavaMeltColour, s.roughness = kLavaMeltRough, s.ior = s.coat_ior = 1.5f, s.edge_tint = float3(1.0f, 1.0f, 1.0f);
            const PbrLook whole = pbr_look(s, std::sin(float(i) * 0.0174533f), 0.0f, 1.0e6f);
            most = std::fmax(most, light_of(pbr_mirrors(outshone ? lava_outshines(whole) : whole)));
        }
        return most;
    };
    expect(veil(true) < 0.09f, "the melt outshines the sky in it: " + std::to_string(veil(true)));
    expect(!(veil(false) < 0.09f), "a mirror kept whole is refused: " + std::to_string(veil(false)));
}

void the_shore_is_warm() {
    bool falls = true;
    for (float d = 0.0f; d < 3000.0f; d += 5.0f) {
        falls = falls && lava_shore(d) > lava_shore(d + 5.0f) - 1e-6f && lava_shore(d) >= 1.0f;
    }
    // The rule, and the same with no distance in it: a cave's far stone flooded as its shore is.
    const auto sound = [](float rim, float metres, float cave) { return rim > 5.0f && metres > 1.4f && metres < 3.0f && cave < 1.03f; };
    expect(falls && sound(lava_shore(0.0f), lava_shore(200.0f), lava_shore(1200.0f)), "a shore is hot at its rim, warm for metres, and plain far off");
    expect(!sound(lava_shore(0.0f), lava_shore(0.0f), lava_shore(0.0f)), "a rise at every distance is refused");
    expect(!sound(1.0f, 1.0f, 1.0f), "no rise is refused");
}

void the_melt_gives_the_light() {
    const float3 row(3.0f, 1.2f, 0.3f), texel(0.5f, 0.1f, 0.02f);
    ThickLook l;
    l.slope_lost = 0.0f;
    l.height = 0.05f;
    const LavaLook melt = lava_look(l, row, row * texel);
    l.height = 0.95f;
    const LavaLook plate = lava_look(l, row, row * texel);
    const float want = light_of(texel) * kLavaShown;
    expect(near(light_of(melt.emission) / want, 1.0f, 1e-4f) && near(light_of(lava_look(l, row * 1.6f, row * 1.6f * texel).emission) / want, 1.0f, 1e-4f),
           "the light is the picture's, in a dark stage as in a bright one");
    expect(near(melt.emission / melt.emission.x, texel / texel.x, 1e-4f), "in the picture's colour, the row's laid over it no second time");
    expect(!near(row * texel / (row.x * texel.x), texel / texel.x, 1e-2f), "a light with the row's colour in it twice is refused");
    expect(light_of(plate.colour) > light_of(melt.colour) && plate.rough > melt.rough + 0.2f, "crust is dull rock, melt smooth");
    l.slope_lost = 0.05f;
    expect(lava_look(l, row, row * texel).rough > plate.rough, "relief too small to show is roughness");
    // A row the game has put out gives nothing, and nothing that is no number.
    const LavaLook out = lava_look(l, float3(), float3());
    expect(out.emission.x == 0.0f && out.emission.y == 0.0f && out.emission.z == 0.0f, "a lava put out is dark");
}

void other_surfaces_keep_theirs() {
    expect(thick_is_lava(kLavaWord) && thick_is_lava(kCrustWord), "lava's words name lava");
    // Not the swamp's, not a height map's whose upper bits happen to read so, not a plain surface's.
    expect(!thick_is_lava(kSlimeWord) && !thick_is_lava(0xFFFFu) && !thick_is_lava((kLavaWord & 0xFFFF0000u) | 42u), "and no other surface's do");
    const Height height;
    const Field field{&height};
    const ThickPlace p = place_of(0xFFFFu, 40.0f, 70.0f, {0.4f, 0.6f, 0.1f}, 1.0f, 100.0f);
    const ThickLook l = thick_seen(field, p, true);
    expect(l.uv.x == p.uv.x && l.uv.y == p.uv.y && l.normal.x == p.smooth_.x && l.normal.y == p.smooth_.y && l.normal.z == p.smooth_.z &&
               l.shade == 1.0f && l.slope_lost == 0.0f,
           "a surface of no thick liquid is not changed by a bit");
}

}  // namespace

void lava() {
    the_relief_is_the_pictures();
    the_swell_is_thick();
    no_veil_lies_on_the_melt();
    the_shore_is_warm();
    the_melt_gives_the_light();
    other_surfaces_keep_theirs();
}

}  // namespace pbr_tests
