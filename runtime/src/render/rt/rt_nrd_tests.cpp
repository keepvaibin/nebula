// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The built-in denoiser: the forms of the pictures it takes and gives (rt_nrd_words.hlsli, the shaders' own text), and its passes (galaxy/render/rt/rt_nrd_pass.h) over
// the stand-in back end and the stand-in plug-in: the view and the settings it is told, its own pictures, its dispatches, and what happens when one of them is refused.
#include "galaxy/render/rt/rt_nrd_pass.h"
#include "rt_backend_fake.h"
#include "rt_nrd_fake.h"
#include "rt_shader_words.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

namespace galaxy::pbr {
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4244)
#endif
inline float rsqrt(float v) { return 1.0f / sqrt(v); }
#include "../../../shaders/rt/rt_safe.hlsli"
#include "../../../shaders/rt/rt_nrd_words.hlsli"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
}  // namespace galaxy::pbr

namespace {

using namespace galaxy::render::rt;
namespace words = galaxy::pbr;
namespace gpu = galaxy::render::gpu;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", message);
    }
    return condition;
}
bool close_to(float a, float b, float within) { return std::fabs(a - b) <= within; }
float kept(float v, float steps) { return std::floor(std::clamp(v, 0.0f, 1.0f) * steps + 0.5f) / steps; }  // as a channel of so many steps keeps it

// ---- The forms.
bool the_surface_keeps_its_normal_and_roughness() {
    std::mt19937 dice(7);
    std::normal_distribution<float> any(0.0f, 1.0f);
    float least = 1.0f, rough_off = 0.0f;
    bool kinds = true;
    for (int i = 0; i < 20000; ++i) {
        words::float3 n{any(dice), any(dice), any(dice)};
        n = n / std::max(words::length(n), 1e-6f);
        const float rough = static_cast<float>(i % 101) / 100.0f;
        const auto word = words::nrd_surface(n, rough, static_cast<unsigned>(i) & 3u);
        const float r = kept(word.x, 1023.0f), g = kept(word.y, 1023.0f), b = kept(word.z, 1023.0f), a = kept(word.w, 3.0f);
        words::float3 back{r - g, r + g - 1.0f, 0.0f};
        back.z = std::max(1.0f - std::fabs(back.x) - std::fabs(back.y), 0.0f) * (b < 0.5f ? -1.0f : 1.0f);
        back = back / words::length(back);
        least = std::min(least, words::dot(back, n));
        rough_off = std::max(rough_off, std::fabs(std::fabs(b * 2.0f - 1.0f) - rough));
        kinds = kinds && static_cast<unsigned>(a * 3.0f + 0.5f) == (static_cast<unsigned>(i) & 3u);
    }
    bool ok = expect(least > 0.99999f, "the normal comes back from ten bits a part");
    ok &= expect(rough_off < 0.005f, "and the roughness, an exact mirror's too");
    return expect(kinds, "and the surface's kind") && ok;
}

bool a_light_comes_back() {
    std::mt19937 dice(11);
    std::uniform_real_distribution<float> any(0.0f, 1.0f);
    bool ok = true, same = true;
    for (int i = 0; i < 5000; ++i) {
        const float scale = std::pow(2.0f, any(dice) * 20.0f - 10.0f);
        const words::float3 light{any(dice) * scale, any(dice) * scale, any(dice) * scale};
        const words::float3 back = words::nrd_light_of(words::nrd_light(light, 0.5f));
        same = same && close_to(back.x, light.x, scale * 1e-5f) && close_to(back.y, light.y, scale * 1e-5f) && close_to(back.z, light.z, scale * 1e-5f);
    }
    ok &= expect(same, "a light comes back from its form");
    const auto bad = words::nrd_light({std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -3.0f}, 1.0f);
    ok &= expect(std::isfinite(bad.x) && std::isfinite(bad.y) && std::isfinite(bad.z) && std::fabs(bad.x) <= words::kNrdMost && std::fabs(bad.y) <= words::kNrdMost,
                 "no picture it takes holds a number that is none, or past a half float");
    const words::float3 dark = words::nrd_light_of({0.1f, 0.9f, -0.4f, 0.0f});
    ok &= expect(dark.x >= 0.0f && dark.y >= 0.0f && dark.z >= 0.0f, "no light under none comes out");
    return ok;
}

bool the_way_is_a_share_of_its_reach() {
    bool ok = expect(close_to(words::nrd_reach(1000.0f, 1.0f), 400.0f, 0.01f), "a body's light: 300 at the eye and a tenth of the distance");
    ok &= expect(close_to(words::nrd_reach(1000.0f, 0.0f), 8000.0f, 0.01f), "an exact mirror's: twenty times as far");
    ok &= expect(words::nrd_hit_share(100.0f, -1000.0f, 1.0f) == words::nrd_hit_share(100.0f, 1000.0f, 1.0f), "whichever way the depth is counted");
    float before = -1.0f;
    for (float hit = 0.0f; hit < 2000.0f; hit += 10.0f) {
        const float share = words::nrd_hit_share(hit, 1000.0f, 0.4f);
        ok &= share >= before && share >= 0.0f && share <= 1.0f;
        before = share;
    }
    ok &= expect(ok, "the share grows with the way, 0 to 1");
    return expect(words::nrd_hit_share(-1.0f, 10.0f, 1.0f) == 0.0f && words::nrd_hit_share(1e30f, 10.0f, 1.0f) == 1.0f, "no way is 0, the open sky 1") && ok;
}

// A history of a light that grows by a part of itself in every frame, kept as the denoiser keeps one: this frame's `1 - trust` and the rest of what it held.
bool a_changing_light_is_not_held_for_long() {
    bool ok = expect(words::nrd_went(3.0f, 3.0f) == 0.0f && words::nrd_went(0.0f, 0.0f) == 0.0f, "a light that holds went nowhere");
    ok &= expect(close_to(words::nrd_went(2.0f, 1.0f), 0.5f, 1e-6f) && close_to(words::nrd_went(1.0f, 2.0f), 0.5f, 1e-6f), "one that doubled or halved is half another");
    ok &= expect(words::nrd_went(-1.0f, 2.0f) == 0.0f && words::nrd_went(2.0f, -1.0f) == 0.0f, "one not known says nothing");
    ok &= expect(words::nrd_trust(0.0f) == 1.0f && words::nrd_trust(0.0004f) == 1.0f, "a light that stands, or all but stands, keeps its whole history");
    ok &= expect(words::nrd_trust(0.5f) == 0.0f, "one that jumps keeps none");
    float worst = 0.0f;
    for (const float grows : {0.001f, 0.003f, 0.01f, 0.03f, 0.1f}) {
        float light = 1.0f, held = 1.0f;
        for (int frame = 0; frame < 400; ++frame) {
            const float before = light;
            light *= 1.0f + grows;
            const float fresh = std::max(1.0f - words::nrd_trust(words::nrd_went(light, before)), 1.0f / 31.0f);
            held += (light - held) * fresh;
        }
        worst = std::max(worst, 1.0f - held / light);
    }
    std::printf("a light that grows is held back by %.3f of it at most\n", worst);
    return expect(worst < 0.04f, "a light that changes is never more than a twenty-fifth behind") && ok;
}

bool the_lamps_part_of_a_light() {
    bool ok = expect(words::nrd_theirs(1.0f, 0.0f) == 1.0f && words::nrd_theirs(0.0f, 1.0f) == 0.0f && words::nrd_theirs(0.0f, 0.0f) == 0.0f, "all of it, none of it, and none where there is no light");
    ok &= expect(words::nrd_theirs(1.0f, 1.0f) == 1.0f && words::nrd_theirs(0.002f, 1.0f) == 1.0f, "a five-hundredth of the light counts whole");
    ok &= expect(words::nrd_theirs(1e-7f, 1.0f) < 0.05f, "a surface in the lamps' shadow keeps its history");
    return ok;
}

// A mirror whose thing turns: what it shows then comes from elsewhere, by its lobe.
bool a_turning_mirror_is_not_held_for_long() {
    bool ok = expect(words::nrd_trust_turned(0.0f, 0.0f, words::kNrdTurnStill) == 1.0f && words::nrd_trust_turned(0.0f, 0.6f, words::kNrdTurnStill) == 1.0f, "a mirror that stands keeps its whole history");
    ok &= expect(words::nrd_trust_turned(0.00001f, 0.2f, words::kNrdTurnStill) == 1.0f, "and one whose rows are off by a rounding");
    for (const float rough : {0.05f, 0.15f, 0.25f, 0.4f}) {
        const float lobe = std::max(1.7320508f * rough * rough, 0.01f);
        float before = 1.0f, most = 0.0f;
        for (float turned = 0.00003f; turned < 0.05f; turned *= 1.1f) {
            const float trust = words::nrd_trust_turned(turned, rough, words::kNrdTurnStill);
            ok &= trust <= before;
            before = trust;
            most = std::max(most, turned * std::min(trust / std::max(1.0f - trust, 1e-6f), 30.0f));  // (its longest history: rt_nrd_pass.cpp)
        }
        ok &= expect(before == 0.0f, "one that turns fast keeps none");
        ok &= expect(most < 0.17f * lobe, "and what is kept lies within a sixth of its lobe");
    }
    ok &= expect(words::nrd_trust_turned(0.001f, 0.2f, words::kNrdImageStill) == 1.0f && words::nrd_trust_turned(0.05f, 0.2f, words::kNrdImageStill) < 0.1f,
                 "an image found where it was keeps its whole history, one a lobe beside it next to none");
    return expect(words::nrd_trust_turned(0.002f, 0.4f, words::kNrdTurnStill) > words::nrd_trust_turned(0.002f, 0.2f, words::kNrdTurnStill), "the wider lobe the longer") && ok;
}

bool the_shade_says_how_soft_it_is() {
    constexpr float kTangent = 0.02f;
    bool ok = expect(words::nrd_soft_edge(65504.0f, kTangent) == 65504.0f, "nothing on the way: the mark of an open pixel");
    ok &= expect(words::nrd_soft_edge(-1.0f, kTangent) == 0.0f, "turned from the sun: no edge");
    ok &= expect(close_to(words::nrd_soft_edge(500.0f, kTangent), 5.0f, 1e-4f), "half the sun's width as seen over the way");
    ok &= expect(words::nrd_soft_edge(60000.0f, 100.0f) < 65504.0f, "a wide edge is never the open pixel's mark");
    const auto open = words::nrd_shade({1.0f, 1.0f, 1.0f}, 65504.0f), glass = words::nrd_shade({0.2f, 0.5f, 0.9f}, 40.0f);
    ok &= expect(open.x == 1.0f && glass.x == 0.0f && glass.y == 0.2f && glass.z == 0.5f && glass.w == 0.9f, "what comes through, by the colour");
    const words::float3 v = words::nrd_sun_of(words::nrd_sun({0.25f, 0.5f, 1.0f}));
    return expect(close_to(v.x, 0.25f, 1e-5f) && close_to(v.y, 0.5f, 1e-5f) && close_to(v.z, 1.0f, 1e-5f), "the answer comes back from its root") && ok;
}

// ---- The view.
NrdFrame a_frame(std::uint32_t frame) {
    NrdFrame f;
    f.width = 1280u;
    f.height = 720u;
    f.used_width = 960u;
    f.used_height = 544u;
    f.frame = frame;
    const float across = 0.9f, down = across * 544.0f / 960.0f, jitter[2] = {0.25f, -0.375f};
    f.ray[0] = 2.0f * across / 960.0f;
    f.ray[1] = (jitter[0] - 480.0f) * f.ray[0];
    f.ray[2] = -2.0f * down / 544.0f;
    f.ray[3] = (jitter[1] - 272.0f) * f.ray[2];
    const float turn = 0.3f + 0.01f * static_cast<float>(frame), c = std::cos(turn), s = std::sin(turn);
    const float view[3][4] = {{c, 0.0f, -s, 1200.0f}, {0.0f, 1.0f, 0.0f, -300.0f}, {s, 0.0f, c, 40.0f}};
    const float back[3][4] = {{std::cos(0.01f), 0.0f, std::sin(0.01f), 3.0f}, {0.0f, 1.0f, 0.0f, 0.5f}, {-std::sin(0.01f), 0.0f, std::cos(0.01f), -2.0f}};
    std::copy(&view[0][0], &view[0][0] + 12, &f.eye_from_world[0][0]);
    std::copy(&back[0][0], &back[0][0] + 12, &f.before_from_eye[0][0]);
    f.to_sun[0] = 0.0f;
    f.to_sun[1] = 2.0f;
    f.to_sun[2] = 0.0f;
    f.preset = nrd_preset(3u, true);
    return f;
}
void times(const float (&m)[16], const float (&v)[4], float (&out)[4]) {
    for (int row = 0; row < 4; ++row) {
        out[row] = m[row] * v[0] + m[4 + row] * v[1] + m[8 + row] * v[2] + m[12 + row] * v[3];
    }
}

bool the_view_is_the_tracers() {
    const NrdFrame f = a_frame(1u);
    float clip[16], jitter[2], now[16], before[16];
    nrd_view_to_clip(f, clip);
    nrd_jitter(f, jitter);
    nrd_world_to_view(f, now, before);
    bool ok = expect(close_to(jitter[0], 0.25f, 1e-3f) && close_to(jitter[1], -0.375f, 1e-3f), "the jitter in pixels");
    bool lands = true, moves = true;
    for (const float px : {0.5f, 300.5f, 959.5f}) {
        for (const float py : {0.5f, 100.5f, 543.5f}) {
            const float away = 731.0f;
            const float eye[4] = {(px * f.ray[0] + f.ray[1]) * away, (py * f.ray[2] + f.ray[3]) * away, -away, 1.0f};
            float at[4];
            times(clip, eye, at);
            lands = lands && at[3] > 0.0f && close_to((at[0] / at[3] * 0.5f + 0.5f) * 960.0f, px + jitter[0], 0.01f) &&
                    close_to((0.5f - at[1] / at[3] * 0.5f) * 544.0f, py + jitter[1], 0.01f) && at[2] / at[3] > 0.0f && at[2] / at[3] < 1.0f;
            // The same point by the world about the eye: the view's turn undone.
            float world[4] = {0.0f, 0.0f, 0.0f, 1.0f}, seen[4], then[4];
            for (int i = 0; i < 3; ++i) {
                world[i] = f.eye_from_world[0][i] * eye[0] + f.eye_from_world[1][i] * eye[1] + f.eye_from_world[2][i] * eye[2];
            }
            times(now, world, seen);
            times(before, world, then);
            for (int i = 0; i < 3; ++i) {
                const float was = f.before_from_eye[i][0] * eye[0] + f.before_from_eye[i][1] * eye[1] + f.before_from_eye[i][2] * eye[2] + f.before_from_eye[i][3];
                moves = moves && close_to(seen[i], eye[i], 0.01f) && close_to(then[i], was, 0.01f);
            }
        }
    }
    ok &= expect(lands, "a pixel's way through the eye lands on that pixel, its jitter beside it");
    ok &= expect(moves, "the world's two views are this frame's and the frame before's");
    float at_ten[4], at_thousand[4];
    const float ten[4] = {0.0f, 0.0f, -10.0f, 1.0f}, thousand[4] = {0.0f, 0.0f, -1000.0f, 1.0f};
    times(clip, ten, at_ten);
    times(clip, thousand, at_thousand);
    return expect(at_ten[2] / at_ten[3] > at_thousand[2] / at_thousand[3], "the depth is the reversed one") && ok;
}

// ---- The passes.
struct Stage {
    fake::ScopedRtOn on;
    fake::ScopedNrd nrd;
    Backend backend;
    NrdPass pass;
    std::vector<std::uint32_t> gone;
    std::vector<std::vector<std::uint8_t>> uploads;
    NrdImages images{};
    bool full = false;

    Stage() {
        (void)backend.start(nullptr);
        backend.frame(0u);
        images.fill(kNoImage);
        for (std::uint32_t at = NEBULA_NRD_IN_MOTION; at <= NEBULA_NRD_OUT_VALIDATION; ++at) {
            images[at] = backend.make_image(ImageFormat::Rgba16f, 1280u, 720u, "given");
        }
        backend.begin(this, 0u, nullptr);
    }
    ~Stage() {
        backend.end();
        backend.stop();
        pass.backend_gone();
    }
    NrdPass::Retire retire() {
        return [this](std::uint32_t image) { gone.push_back(image); };
    }
    NrdPass::Allocate allocate() {
        return [this](std::size_t bytes) -> std::pair<void*, gpu::Address> {
            if (full) {
                return {nullptr, 0u};
            }
            uploads.emplace_back(bytes);
            return {uploads.back().data(), gpu::Address{0x10000u} * uploads.size()};
        };
    }
    bool frame(const NrdFrame& f, bool light = true) {
        return pass.prepare(backend, f.width, f.height, f.preset.performance, retire()) && pass.begin(f) && pass.record(backend, NEBULA_NRD_SUN, images, allocate()) &&
               (!light || pass.record(backend, NEBULA_NRD_LIGHT, images, allocate()));
    }
};

bool the_pictures_are_made_once_a_size() {
    Stage s;
    const std::uint32_t before = fake::log().images;
    bool ok = expect(s.pass.prepare(s.backend, 1280u, 720u, false, s.retire()) && fake::log().images == before + 5u, "its five pictures are made");
    ok &= expect(s.pass.prepare(s.backend, 1280u, 720u, false, s.retire()) && fake::log().images == before + 5u && s.gone.empty(), "once");
    ok &= expect(s.pass.bytes() > 1280u * 720u * 12u, "and counted");
    ok &= expect(s.pass.prepare(s.backend, 1280u, 700u, false, s.retire()) && s.gone.size() == 5u && fake::g_nrd.destroyed == 1u, "another height gives them up");
    ok &= expect(s.pass.prepare(s.backend, 640u, 700u, false, s.retire()) && s.gone.size() == 10u && fake::g_nrd.destroyed == 2u, "and another width");
    ok &= expect(s.pass.prepare(s.backend, 640u, 700u, true, s.retire()) && s.gone.size() == 15u && (fake::g_nrd.last.flags & 1u) == 0u, "and another mode");
    // Ahead of a stage's first frame, one at a time where the time is up.
    const auto past = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    s.pass.release(s.retire());
    std::uint32_t calls = 0u;
    do {
        ok &= s.pass.prepare(s.backend, 640u, 360u, true, s.retire(), &past);
        ++calls;
    } while (s.pass.left() && calls < 20u);
    ok &= expect(calls == 5u, "ahead of a stage, a picture a call");
    fake::g_nrd.refuse_create = true;
    ok &= expect(!s.pass.prepare(s.backend, 320u, 200u, true, s.retire()) && s.pass.why() != nullptr, "a plug-in that makes nothing is told");
    return ok;
}

bool a_frame_is_recorded_as_the_list_says() {
    Stage s;
    bool ok = expect(s.frame(a_frame(5u)), "a frame is denoised");
    const std::vector<fake::CodeDispatch>& list = fake::log().code_dispatches;
    if (!expect(list.size() == 3u, "three passes")) {
        return false;
    }
    ok &= expect(list[0].name == "sun" && list[1].name == "light_first" && list[2].name == "light_last", "in the list's order, the sun's asked for first");
    ok &= expect(list[1].images.size() == 10u && list[1].reads == 8u && list[1].images[0] == s.images[NEBULA_NRD_IN_MOTION] &&
                     list[1].images[5] == s.images[NEBULA_NRD_IN_DIFFUSE_CONFIDENCE] && list[2].images[1] == s.images[NEBULA_NRD_OUT_DIFFUSE],
                 "the tracer's pictures where the list names them");
    ok &= expect(list[1].images[8] == list[2].images[0] && list[1].images[7] != list[1].images[8], "its own by their place in their pool");
    ok &= expect(s.uploads.size() == 2u && list[1].constants.at == list[2].constants.at && list[0].constants.at != list[1].constants.at, "the same numbers are sent once");
    ok &= expect(*reinterpret_cast<const std::uint32_t*>(s.uploads[0].data()) == 11u && *reinterpret_cast<const std::uint32_t*>(s.uploads[1].data()) == 1u,
                 "each pass's own numbers");
    ok &= expect(list[0].groups[0] == 120u && list[0].groups[1] == 68u, "over the part that is drawn");
    NrdFrame shown = a_frame(6u);
    shown.validation = true;
    ok &= expect(s.frame(shown) && list.size() == 7u && s.uploads.size() == 5u && list[6].constants.at != list[5].constants.at &&
                     *reinterpret_cast<const std::uint32_t*>(s.uploads[4].data()) != *reinterpret_cast<const std::uint32_t*>(s.uploads[3].data()),
                 "a pass with other numbers has them sent");
    ok &= expect(fake::log().faults == 0u, "with nothing a real back end would refuse");
    return ok;
}

bool the_settings_follow_the_preset_and_the_frame() {
    Stage s;
    NrdFrame f = a_frame(5u);
    bool ok = expect(s.frame(f), "a frame is denoised");
    const NebulaNrdInstance& told = fake::g_nrd.last;
    ok &= expect(told.common.restart == 2u, "the first starts again, whatever the frame says");
    ok &= expect(told.common.frame == 5u && told.common.has_confidence == 1u && told.common.validation == 0u, "the frame's number");
    ok &= expect(told.common.range > words::kNrdFarthest && told.common.range < -words::kNrdSkyZ, "every surface lies within the range that is denoised, the sky beyond it");
    ok &= expect(close_to(told.common.motion_scale[0] * 960.0f, 1.0f, 1e-5f) && close_to(told.common.motion_scale[1] * 544.0f, 1.0f, 1e-5f) && told.common.motion_scale[2] == 1.0f,
                 "the motion in pixels of the part drawn, and in distance");
    ok &= expect(told.light.max_frames == 30u && told.light.checkerboard == 1u && told.light.reconstruct == 1u && told.light.anti_firefly == 1u && told.flags == 2u, "High");
    // A 0 in these switches a filter or a memory off, and the light stays as grainy as its rays.
    ok &= expect(told.light.max_fast_frames == 6u && told.light.max_stabilized_frames >= told.light.max_frames && told.light.history_fix_frames == 3u &&
                     told.light.diffuse_prepass_radius == 30.0f && told.light.specular_prepass_radius == 50.0f && told.light.min_blur_radius == 1.0f &&
                     told.light.max_blur_radius == 30.0f && told.sun.max_stabilized_frames == 5u,
                 "every filter and every memory on");
    ok &= expect(told.light.min_material_diffuse == 0.0f && told.light.min_material_specular == 0.0f, "no light from one kind of surface to another");
    ok &= expect(told.light.hit_distance[0] == words::kNrdReachNear && told.light.hit_distance[1] == words::kNrdReachGrows && told.light.hit_distance[2] == words::kNrdReachMirror,
                 "the reach the pictures were made with");
    ok &= expect(close_to(told.sun.to_light[1], 1.0f, 1e-5f), "the way to the sun, one long, in the world");
    f = a_frame(6u);
    static constexpr float kSun[3] = {0.48f, 0.6f, 0.64f};
    for (int i = 0; i < 3; ++i) {
        f.to_sun[i] = 2.0f * (f.eye_from_world[i][0] * kSun[0] + f.eye_from_world[i][1] * kSun[1] + f.eye_from_world[i][2] * kSun[2]);
    }
    s.pass.prepare(s.backend, f.width, f.height, f.preset.performance, s.retire());
    ok &= expect(s.pass.begin(f) && close_to(told.sun.to_light[0], kSun[0], 1e-4f) && close_to(told.sun.to_light[1], kSun[1], 1e-4f) && close_to(told.sun.to_light[2], kSun[2], 1e-4f),
                 "whichever way the eye looks");
    const float jitter_then = told.common.jitter[0], clip_then = told.common.view_to_clip[0];
    f.used_width = 800u;
    f.ray[0] *= 960.0f / 800.0f;
    f.ray[1] = (0.0f - 400.0f) * f.ray[0];
    f.to_sun[1] = 0.0f;
    ok &= expect(s.frame(f) && told.common.restart == 0u, "the next goes on");
    ok &= expect(told.common.used_before[0] == 960u && told.common.used[0] == 800u && told.common.jitter_before[0] == jitter_then && told.common.view_to_clip_before[0] == clip_then,
                 "with the frame before's size, jitter and lens");
    ok &= expect(close_to(told.common.world_to_view_before[12], 3.0f, 1e-5f) && told.common.world_to_view[12] == 0.0f, "and its place, from this frame's eye");
    f.preset = nrd_preset(1u, true);
    ok &= expect(s.frame(f) && told.light.max_frames == 16u && told.light.reconstruct == 0u && told.flags == 3u && told.common.restart == 2u, "Low, in the faster mode, starts again");
    f.preset = nrd_preset(4u, false);
    ok &= expect(s.frame(f) && told.light.checkerboard == 0u && told.light.max_frames == 30u && told.flags == 2u, "Ultra without a board");
    f.restart = true;
    ok &= expect(s.frame(f) && told.common.restart == 2u, "a cut starts again");
    return ok;
}

bool a_refused_pass_shows_nothing_and_starts_again() {
    bool ok = true;
    for (int fault = 0; fault < 5; ++fault) {
        Stage s;
        ok &= expect(s.frame(a_frame(1u)) && s.frame(a_frame(2u)) && fake::g_nrd.last.common.restart == 0u, "two frames are denoised");
        const std::uint32_t specular = s.images[NEBULA_NRD_IN_SPECULAR];
        (fault == 0   ? static_cast<void>(s.images[NEBULA_NRD_IN_SPECULAR] = kNoImage)
         : fault == 1 ? static_cast<void>(s.full = true)
         : fault == 2 ? static_cast<void>(fake::g_nrd.strange_picture = NEBULA_NRD_TRANSIENT + 1u)
         : fault == 3 ? static_cast<void>(fake::g_nrd.refuse_common = true)
                      : static_cast<void>(s.backend.end()));  // (nothing is recorded outside a frame's commands)
        static const char* const kFaults[] = {"a picture that is not there", "no upload memory", "a picture without a name", "settings it refuses", "no commands"};
        ok &= expect(!s.frame(a_frame(3u)) && s.pass.why() != nullptr, kFaults[fault]);
        ok &= expect(fault != 0 || std::strcmp(s.pass.why(), "a picture it asks for is not there") == 0, "and what was missing is told");
        s.images[NEBULA_NRD_IN_SPECULAR] = specular;
        s.full = false;
        fake::g_nrd.strange_picture = 0u;
        fake::g_nrd.refuse_common = false;
        if (fault == 4) {
            s.backend.begin(&s, 0u, nullptr);
        }
        ok &= expect(s.frame(a_frame(4u)) && fake::g_nrd.last.common.restart == 2u && s.pass.why() == nullptr, "and the next frame starts again");
    }
    return ok;
}

bool the_start_makes_the_programs_of_both_modes() {
    fake::ScopedNrd nrd;
    nrd_programs_at_start();
    std::vector<std::string> names;
    for (const ProgramCode& code : g_start_codes) {
        names.emplace_back(code.name);
    }
    bool ok = expect(names == std::vector<std::string>{"light_first", "light_last", "sun", "light_first_fast", "light_last_fast"},
                     "every program a frame asks for, once, and not the picture of what it takes");
    ok &= expect(!g_start_codes.empty() && g_start_codes[0].reads == 8u && g_start_codes[0].writes == 2u && g_start_codes[0].other_space == 1u, "as the plug-in describes them");
    g_start_codes = {};
    return ok;
}

bool the_presets_are_the_ladder() {
    bool ok = expect(nrd_preset(4u, false) == NrdPreset{false, 30u, true, false}, "Ultra: the quality mode, thirty frames, every pixel its own rays");
    ok &= expect(nrd_preset(3u, true) == NrdPreset{false, 30u, true, true}, "High: the same, its lights on a board");
    ok &= expect(nrd_preset(2u, true) == NrdPreset{true, 24u, true, true}, "Medium: the faster mode, twenty four frames");
    return expect(nrd_preset(1u, true) == NrdPreset{true, 16u, false, true}, "Low: sixteen, no look at the pixels about for a way") && ok;
}

}  // namespace

int main() {
    bool ok = the_surface_keeps_its_normal_and_roughness();
    ok &= a_light_comes_back();
    ok &= the_way_is_a_share_of_its_reach();
    ok &= a_changing_light_is_not_held_for_long();
    ok &= the_lamps_part_of_a_light();
    ok &= a_turning_mirror_is_not_held_for_long();
    ok &= the_shade_says_how_soft_it_is();
    ok &= the_view_is_the_tracers();
    ok &= the_pictures_are_made_once_a_size();
    ok &= a_frame_is_recorded_as_the_list_says();
    ok &= the_settings_follow_the_preset_and_the_frame();
    ok &= a_refused_pass_shows_nothing_and_starts_again();
    ok &= the_start_makes_the_programs_of_both_modes();
    ok &= the_presets_are_the_ladder();
    if (ok) {
        std::fprintf(stderr, "rt nrd tests passed\n");
    }
    return ok ? 0 : 1;
}
