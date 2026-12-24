// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A particle as the tracer takes it (rt_particles.h): between its two game frames, and its light packed and read back as
// rt_mirror_sprites.hlsli reads it.
#include "render/core/rt_particles.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

using namespace galaxy::render::core;

// The bubble's optics, the shaders' own text (runtime/shaders/rt/rt_bubble.hlsli), run here.
namespace shader_text {
using std::sqrt;
inline float saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
#include "../../../shaders/rt/rt_bubble.hlsli"
}  // namespace shader_text

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

bool near(float a, float b, float by = 1.0e-3f) { return std::fabs(a - b) <= by; }

void put(float* to, float x, float y, float z) {
    to[0] = x;
    to[1] = y;
    to[2] = z;
}

void a_particle_between_its_game_frames() {
    NebulaParticleShape s{};
    s.kind = NEBULA_PARTICLE_BILLBOARD;
    put(s.before, 0.0f, 10.0f, 0.0f);
    put(s.now, 8.0f, 10.0f, 4.0f);
    put(s.a_before, 1.0f, 2.0f, 0.0f);
    put(s.a, 3.0f, 2.0f, 1.0f);
    s.prm_before = 0x000000FFu;
    s.prm = 0xFF80C800u;
    s.env_before = s.env = 0x01020304u;
    const NebulaParticleShape quarter = rt_particle_at(s, 0.25f);
    expect(near(quarter.now[0], 2.0f) && near(quarter.now[1], 10.0f) && near(quarter.now[2], 1.0f), "a particle's place at the picture's time");
    expect(near(quarter.a[0], 1.5f) && near(quarter.a[1], 2.0f), "its size");
    expect(quarter.prm == 0x402032BFu && quarter.env == 0x01020304u, "its colours");
    const NebulaParticleShape start = rt_particle_at(s, 0.0f), end = rt_particle_at(s, 1.0f);
    expect(start.now[0] == 0.0f && start.prm == s.prm_before && start.a[0] == 1.0f, "at the start it is as it was");
    expect(end.now[0] == 8.0f && end.prm == s.prm && end.a[0] == 3.0f, "at the end as it is");

    // A plane a right angle on: half way it is as large as at either end.
    s.kind = NEBULA_PARTICLE_WORLD;
    put(s.a_before, 2.0f, 0.0f, 0.0f);
    put(s.a, 0.0f, 4.0f, 0.0f);
    put(s.b_before, 0.0f, 0.0f, 1.0f);
    put(s.b, 0.0f, 0.0f, -1.0f);
    const NebulaParticleShape half = rt_particle_at(s, 0.5f);
    expect(near(std::hypot(half.a[0], half.a[1], half.a[2]), 3.0f) && near(half.a[0], half.a[1]), "a turned plane keeps its size");
    expect(near(std::fabs(half.b[2]), 1.0f), "a plane turned right over too");

    // A line's other end: a this game frame, b the one before.
    s.kind = NEBULA_PARTICLE_LINE;
    put(s.b, 10.0f, 0.0f, 0.0f);
    put(s.a, 20.0f, 0.0f, 0.0f);
    expect(near(rt_particle_at(s, 0.5f).a[0], 15.0f), "a line's other end");
}

float unit10(std::uint32_t word, unsigned c) { return static_cast<float>(word >> (c * 10u) & 1023u) / 1023.0f; }

void its_light_packed() {
    // A view turned a right angle about y: the world's x is the eye's -z.
    const float eye[12] = {0, 0, 1, 5, 0, 1, 0, 6, -1, 0, 0, 7};
    const float rows[16] = {6.0f, 0.8f, 0.35f, 60.0f, 1.0f, 0.0f, 0.0f, 0.5f, 1.0f, 0.5f, 0.0f, 0.0f, 0.2f, 0.3f, 1.4f, 1.0f};
    const RtSpriteLight light = rt_sprite_light(rows, eye);
    const auto linear = [&](unsigned word, unsigned c) { return unit10(light.words[word], c) * unit10(light.words[word], c) * kRtSpriteLightMost; };
    expect(near(linear(0, 0), 0.2f, 0.005f) && near(linear(0, 1), 0.3f, 0.005f) && near(linear(0, 2), 1.4f, 0.01f), "the light from all about");
    expect(near(linear(1, 0), 0.5f, 0.005f) && near(linear(1, 1), 0.25f, 0.005f) && linear(1, 2) == 0.0f, "the key light as much as reaches it");
    expect(near(unit10(light.words[2], 0) * 2 - 1, 0.0f, 0.002f) && near(unit10(light.words[2], 2) * 2 - 1, -1.0f, 0.002f), "its way, in the eye's space");
    expect((light.words[3] & 0xFFFFu) == 96u && near(static_cast<float>(light.words[3] >> 16u & 255u) / 255.0f, 0.35f, 0.003f) &&
               near(static_cast<float>(light.words[3] >> 24u) / 255.0f, 0.8f, 0.003f),
           "its gain, its g and the share it scatters");
    const RtSpriteLight none;
    expect((none.words[3] & 0xFFFFu) == 16u && none.words[3] >> 24u == 0u, "a draw that gives none is as painted");
    float odd[16]{};
    odd[0] = odd[1] = odd[8] = odd[12] = std::numeric_limits<float>::quiet_NaN();
    const RtSpriteLight held = rt_sprite_light(odd, eye);
    expect((held.words[3] & 0xFFFFu) == 16u && held.words[3] >> 24u == 0u && held.words[0] == 0u && held.words[1] == 0u, "what is no number gives none");
}

// Spray is white water in the traced light: the game's area light is not its light. Planted: the key light left the
// game's, and the whole of it not scattered.
void spray_is_lit_by_the_traced_light() {
    float rows[16] = {1.0f, 0.7f, 0.85f, 8.0f, 0.0f, 1.0f, 0.0f, 0.5f, 9.0f, 9.0f, 9.0f, 0.0f, 9.0f, 9.0f, 9.0f, 1.0f};
    const float way[3] = {1.0f, 0.0f, 0.0f}, sun[3] = {0.9f, 0.8f, 0.7f}, sky[3] = {0.3f, 0.3f, 0.4f};
    rt_white_water_rows(rows, way, sun, sky, kRtMistSpray);
    expect(rows[1] == 1.0f && rows[2] == 0.7f && rows[3] == 25.0f && rows[0] == 1.0f, "all of its colour lit, g 0.7, a soft edge");
    expect(rows[4] == 1.0f && rows[5] == 0.0f && rows[7] == 0.5f, "the traced sun's way, the reach of it the game's");
    expect(near(rows[8], 0.855f, 1.0e-5f) && near(rows[10], 0.665f, 1.0e-5f) && near(rows[14], 0.38f, 1.0e-5f),
           "the traced sun and sky at water's albedo");
    const float none[3] = {0.0f, 0.0f, 0.0f};
    expect(rows[15] == 1.0f + kRtWhiteMist + kRtWhiteCloud, "a spray is a cloud of mist, its soft fade the game's");
    rt_white_water_rows(rows, none, sun, sky, kRtMistVeil);
    expect(rows[15] == 1.0f + kRtWhiteMist + kRtWhiteCloud, "the marks are set once");
    expect(rows[8] == 0.0f && near(rows[12], 0.285f, 1.0e-5f), "no sun traced: the sky alone");
}

}  // namespace

// Row 710: the scene walk's rule for a draw of the frame's own vertices left out every instanced draw, the bubble
// effects' with it, before the code that makes their particles spheres. Planted: the bubbles not let through.
void an_effects_bubbles_reach_the_tracer() {
    constexpr std::uint32_t kShapeRows = sizeof(NebulaParticleShape) / 16u;
    const bool bubbles = rt_item_bubbles(NEBULA_ITEM_INSTANCES, kShapeRows, true);
    expect(bubbles && !rt_item_unplaced(NEBULA_ITEM_INSTANCES, false, bubbles), "a bubble effect's particles are not left out");
    expect(!rt_item_bubbles(NEBULA_ITEM_INSTANCES, kShapeRows, false) && rt_item_unplaced(NEBULA_ITEM_INSTANCES, false, false),
           "another effect's particles stay the game's sprites");
    expect(!rt_item_bubbles(NEBULA_ITEM_RING, kShapeRows, true) && !rt_item_bubbles(NEBULA_ITEM_INSTANCES, kShapeRows + 1u, true),
           "instances of particle shapes alone are an effect's bubbles");
    expect(rt_item_unplaced(NEBULA_ITEM_RING, false, false) && !rt_item_unplaced(NEBULA_ITEM_BAND, true, false) &&
               !rt_item_unplaced(0u, false, false),
           "the frame's own vertices stay out but a known band; a registered mesh goes in");
    NebulaParticleShape shape{};
    float rows[sizeof(NebulaParticleShape) / sizeof(float)];
    shape.kind = NEBULA_PARTICLE_BILLBOARD | NEBULA_PARTICLE_IN_AIR;
    std::memcpy(rows, &shape, sizeof(shape));
    const bool air = rt_run_in_air(rows);
    shape.kind = NEBULA_PARTICLE_BILLBOARD | NEBULA_PARTICLE_COORD_PROJECTION;
    std::memcpy(rows, &shape, sizeof(shape));
    expect(air && !rt_run_in_air(rows), "a run of bubbles in the air is read from its first shape's word");
    expect(rt_bubble_size(0xFFu) == 1.0f && rt_bubble_size(0x80u) == 1.0f && rt_bubble_size(0x00u) == 0.0f,
           "a solid and a part-clear bubble keep their size, a faded one is gone");
    expect(rt_bubble_size(0x2Du) > 0.45f && rt_bubble_size(0x2Du) < 0.55f && rt_bubble_size(0xFFFFFF10u) < rt_bubble_size(0x20u),
           "a fading bubble shrinks with its alpha (the low byte), so it does not pop");
}

// Under water a bubble is a ball of air in water. The eye's ray that meets it at `b` of its radius from its middle meets
// its face with sin = b: past 1 / 1.333 = 0.750 (48.6 degrees) nothing gets through (Snell's law), and head-on it mirrors
// ((n - 1) / (n + 1))^2 = 2 %. Planted: water's index under water (the faint bubbles), and air's taken as 1.01.
void a_bubble_under_water_is_a_ball_of_air() {
    const auto index_of = [](std::uint32_t word) { return 1.0f + static_cast<float>(word >> 12u & 255u) / 100.0f; };
    expect(rt_bubble_index(false) == 33u << 12u, "met from air a bubble is a film of water's index");
    const float eta = shader_text::rt_ior_in_water(index_of(rt_bubble_index(true)));
    expect(near(eta, 1.0f / 1.333f, 1.0e-5f), "with the eye under water it is air in water: 1 / 1.333");
    const auto mirrored = [&](float b) { return shader_text::rt_fresnel_seen(eta, std::sqrt(1.0f - b * b)); };
    expect(mirrored(0.755f) == 1.0f && mirrored(0.99f) == 1.0f && mirrored(0.745f) < 1.0f, "a whole mirror from 0.750 of its radius out");
    expect(near(mirrored(0.0f), 0.0204f), "its middle mirrors 2 %");
}

int main() {
    spray_is_lit_by_the_traced_light();
    an_effects_bubbles_reach_the_tracer();
    a_bubble_under_water_is_a_ball_of_air();
    a_particle_between_its_game_frames();
    its_light_packed();
    if (failures == 0) {
        std::puts("rt particles: all passed");
    }
    return failures == 0 ? 0 : 1;
}
