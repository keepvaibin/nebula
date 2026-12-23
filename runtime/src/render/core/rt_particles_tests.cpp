// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A particle as the tracer takes it (rt_particles.h): between its two game frames, and its light packed and read back as
// rt_mirror_sprites.hlsli reads it.
#include "render/core/rt_particles.h"

#include <cmath>
#include <cstdio>
#include <limits>

using namespace galaxy::render::core;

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
    // A bubble behind a water surface is not seen through it: over a sea looked at from above the sprites stay.
    expect(rt_bubbles_traced(true, true) && rt_bubbles_traced(true, false) && rt_bubbles_traced(false, false) && !rt_bubbles_traced(false, true),
           "spheres with the camera in the water or on a stage with none, sprites above a sea");
}

int main() {
    an_effects_bubbles_reach_the_tracer();
    a_particle_between_its_game_frames();
    its_light_packed();
    if (failures == 0) {
        std::puts("rt particles: all passed");
    }
    return failures == 0 ? 0 : 1;
}
