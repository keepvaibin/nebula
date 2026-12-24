// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The HDR target's colour into light and back (rt_light_wide.hlsli, its own text), through the half floats both pictures are:
// ramps, near black, lava and lamps far past white, a glow over a bright sky, the game's fog, and a denoiser's answer outside
// Rec.709, whose old form (each channel cut at 0) is kept here and refused.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "rt_shader_words.h"

namespace galaxy::pbr {

inline float3 pow(float3 a, float b) { return {pow(a.x, b), pow(a.y, b), pow(a.z, b)}; }

#include "../../../shaders/pbr/display_transform.hlsli"

#include "../../../shaders/rt/rt_light_wide.hlsli"

namespace {

bool expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
    }
    return ok;
}

float in_half(float v) {  // the nearest half float
    if (v == 0.0f || !std::isfinite(v)) {
        return v;
    }
    const float size = std::fabs(v);
    const float step = std::max(std::ldexp(1.0f, std::ilogb(size) - 10), std::ldexp(1.0f, -24));
    return std::copysign(std::min(std::nearbyint(size / step) * step, 65504.0f), v);
}
float3 in_half(float3 v) { return {in_half(v.x), in_half(v.y), in_half(v.z)}; }

// What the display is sent: HDR10's code of a channel at a paper white of 200 cd/m2, in ten-bit steps.
float3 wire(float3 code) { return pbr_encode_pq(pow(max(code, float3(0.0f, 0.0f, 0.0f)), 2.2f), 200.0f) * 1023.0f; }
float apart(float3 a, float3 b) { return std::max({std::fabs(a.x - b.x), std::fabs(a.y - b.y), std::fabs(a.z - b.z)}); }
float luminance(float3 c) { return dot(c, float3(0.2126390059f, 0.7151686788f, 0.0721923154f)); }

float3 through(float3 code) { return in_half(rt_light_to_wide(in_half(rt_wide_to_light(in_half(code))))); }

bool a_still_picture() {
    // Every colour the target can hold comes back as it went: the ramp from black to 5 times paper white, each with its hue (past that a deep colour pales as light does: kPbrBlazing). At the
    // foot, under 0.01 cd/m2, a saturated blue's light is the half float's last few steps: there it is told in light, not codes.
    const auto nits = [](float3 code) { return pow(max(code, float3(0.0f, 0.0f, 0.0f)), 2.2f) * 200.0f; };
    float worst = 0.0f, foot = 0.0f;
    const float hues[][3] = {{1.0f, 1.0f, 1.0f}, {1.0f, 0.35f, 0.02f}, {0.02f, 0.2f, 1.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
    for (const auto& hue : hues) {
        for (int i = 0; i <= 2000; ++i) {
            const float level = 2.08f * static_cast<float>(i) / 2000.0f;  // 2.08 to the 2.2: 5 times paper white, of the 8 it holds
            const float3 code = float3(hue[0], hue[1], hue[2]) * level;
            const float3 sent = nits(in_half(code));
            if (std::max({sent.x, sent.y, sent.z}) < 0.01f) {
                foot = std::max(foot, apart(nits(through(code)), sent));
            } else {
                worst = std::max(worst, apart(wire(through(code)), wire(in_half(code))));
            }
        }
    }
    std::printf("a ramp through light and back: at most %.2f of a ten-bit step, %.5f cd/m2 at its foot\n", worst, foot);
    return expect(worst < 1.0f && foot < 0.003f, "a colour the target holds comes back within a step of the display's code");
}

bool what_is_added() {
    // A glow over a bright sky: past white in the target, and shown so whether or not a denoiser stands between.
    const float3 glow = {0.9f, 1.4f, 2.1f};
    bool ok = expect(apart(wire(through(glow)), wire(in_half(glow))) < 1.0f, "a glow past white is neither taken off nor turned");
    // Smoke, laid over the colour in the target's own encoding.
    const float3 fogged = glow * 0.4f + float3(0.7f, 0.8f, 0.9f) * 0.6f;
    ok &= expect(apart(wire(through(fogged)), wire(in_half(fogged))) < 1.0f, "smoke over a bright surface");
    return ok;
}

bool outside_the_target() {
    // Light of Rec.2020's own green and red, and a dark ring beside a lamp, under the curve's shoulder: brought in at the same luminance.
    bool ok = true;
    bool old_fails = true;
    const float3 lights[] = {{0.0f, 0.4f, 0.0f}, {0.3f, 0.01f, 0.0f}, {0.0f, 0.02f, 0.5f}, {0.02f, 0.0f, 0.5f}};
    for (const float3& light : lights) {
        const float truth = dot(light, float3(0.2627002120f, 0.6779980715f, 0.0593017165f));
        const float3 now = pow(rt_light_to_wide(light), 2.2f);
        const float3 was = max(pbr_rec2020_to_rec709(light), float3(0.0f, 0.0f, 0.0f));
        ok &= expect(std::min({now.x, now.y, now.z}) >= 0.0f, "it fits");
        ok &= expect(std::fabs(luminance(now) - truth) < 0.003f * truth, "its luminance is kept");
        old_fails = old_fails && std::fabs(luminance(was) - truth) > 0.01f * truth;
    }
    ok &= expect(old_fails, "channels cut at 0 alone change it: refused");
    const float3 none = rt_light_to_wide({0.0f, 0.0f, 0.0f});
    return ok & expect(none.x == 0.0f && none.y == 0.0f && none.z == 0.0f, "black stays black");
}

// The light in Rec.709 for a denoiser that asks (g_pass.y bit 2, rt_light_boundary.hlsl), there and back through half floats: no colour of the display
// moves by two codes; every light of Rec.2020 fits, comes back as it was, as bright or as dark as it is, and none comes out under 0. What the form before did, a
// light paled until it fitted, is refused by the cyan it returns.
bool the_light_in_rec709() {
    double sum = 0.0;
    float worst = 0.0f, lost = 0.0f, paled = 0.0f, low = 0.0f;
    float3 farthest;
    int far = 0, count = 0;
    const auto back = [](float3 light) { return rt_light_answered(in_half(rt_light_given(light))); };
    for (int r = 0; r <= 16; ++r) {
        for (int g = 0; g <= 16; ++g) {
            for (int b = 0; b <= 16; ++b, ++count) {
                const float3 code = float3(static_cast<float>(r), static_cast<float>(g), static_cast<float>(b)) / 16.0f;
                const float off = apart(pbr_encode_sdr(pbr_display_2020(back(pbr_scene_2020(code, 1.0f)), 1.0f)), code) * 255.0f;
                worst = std::max(worst, off);
                sum += off;
                far += off > 2.0f ? 1 : 0;
                if (count == 0) {
                    continue;
                }
                const float most = std::max({code.x, code.y, code.z});
                const float3 raw = pbr_rec2020_to_rec709(code);
                const float top = std::max({raw.x, raw.y, raw.z});
                farthest = max(farthest, (float3(top, top, top) - raw) / top);
                for (const float size : {0.002f, 1.0f, 300.0f}) {
                    const float3 given = rt_light_given(code * size);
                    low = std::min({low, given.x, given.y, given.z});
                    lost = std::max(lost, apart(back(code * size), code * size) / (most * size));
                    paled = std::max(paled, apart(pbr_rec709_to_rec2020(rt_light_to_709(code * size)), code * size) / (most * size));
                }
            }
        }
    }
    std::printf("the display's colours through Rec.709 and back: mean %.2f, worst %.1f of 255, %d of %d over two; Rec.2020's light comes back %.2f %% off at most, %.0f %% paled;"
                " it lies at most %.3f %.3f %.3f under\n", sum / count, worst, far, count, lost * 100.0f, paled * 100.0f, farthest.x, farthest.y, farthest.z);
    bool ok = expect(sum / count < 0.25 && far == 0, "Rec.709 holds the display's colours");
    ok &= expect(low >= 0.0f && lost < 0.01f, "a light outside Rec.709 is brought in and out again");
    ok &= expect(paled > 0.2f, "a light paled until it fits is refused");
    ok &= expect(farthest.x < kRtFarthest.x && farthest.y < kRtFarthest.y && farthest.z < kRtFarthest.z && farthest.x > kRtFarthest.x - 0.02f &&
                     farthest.y > kRtFarthest.y - 0.02f && farthest.z > kRtFarthest.z - 0.02f, "the bend ends where Rec.2020 does");
    ok &= expect(apart(rt_light_given(pbr_rec709_to_rec2020({0.7f, 0.3f, 0.2f})), {0.7f, 0.3f, 0.2f}) < 1e-4f, "light well inside Rec.709 is unchanged there");
    // An albedo goes through the same bend, so under white light it still divides the light.
    const float3 paint = {0.8f, 0.03f, 0.0f}, lit = rt_light_given(pbr_rec709_to_rec2020(paint * 3.0f)), albedo = rt_brought_in(paint);
    ok &= expect(apart(lit, albedo * 3.0f) < 1e-3f, "a paint's albedo divides its light");
    const float3 none = back({0.0f, 0.0f, 0.0f});
    return ok & expect(none.x == 0.0f && none.y == 0.0f && none.z == 0.0f, "no light stays none");
}

// Glitter over ground: the albedo of a ground that sends back a tenth or more stays the same to the last bit however bright the glitter; a spark before a black wall
// is all in the albedo, so the light over it is a light it explains. The rule before, everywhere alike, is refused by the ground.
bool what_is_laid_over() {
    const auto albedo = [](float ground, float laid, bool ruled) {
        const float bare = laid * (ruled ? rt_laid_share(std::clamp(ground, 1.0f / 256.0f, 1.0f)) : 1.0f);
        return (ground + bare) / (1.0f + bare);
    };
    bool ok = true;
    float moved = 0.0f, was = 0.0f, last = 1.0f;
    for (const float laid : {0.01f, 0.3f, 1.0f, 20.0f}) {
        for (const float ground : {0.1f, 0.18f, 0.5f, 0.9f}) {
            moved = std::max(moved, std::fabs(albedo(ground, laid, true) - ground));
            was = std::max(was, std::fabs(albedo(ground, laid, false) - ground));
        }
        ok &= expect(albedo(0.0f, laid, true) > 0.99f * laid / (1.0f + laid), "a spark before a black wall is in the albedo");
    }
    for (int i = 1; i <= 100; ++i) {
        const float share = rt_laid_share(static_cast<float>(i) / 100.0f);
        ok &= expect(share <= last, "the less the more the ground sends back");
        last = share;
    }
    return ok & expect(moved == 0.0f && was > 0.5f && rt_laid_share(2.0f) == 1.0f, "glitter leaves the albedo of the ground under it alone");
}

}  // namespace
}  // namespace galaxy::pbr

int main() {
    using namespace galaxy::pbr;
    const bool still = a_still_picture(), added = what_is_added(), outside = outside_the_target(), narrow = the_light_in_rec709(), laid = what_is_laid_over();
    const bool ok = still && added && outside && narrow && laid;
    std::puts(ok ? "wide light tests passed" : "wide light tests FAILED");
    return ok ? 0 : 1;
}
