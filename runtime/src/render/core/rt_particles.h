// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A particle as the tracer takes it (rt_glue.cpp rt_mirror_sprites, rt_effect_lamps): the picture's own between its two
// game frames, as particle_shapes.hlsl draws it, and the light its draw gives it (particle.hlsl's rows substance to
// ambient), packed for rt_mirror_sprites.hlsli. Pure (rt_particles_tests.cpp).

#include "nebula_frame_list.h"
#include "nebula_game_api.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace galaxy::render::core {

// A vector whose length goes from `was` to `now` by `time` and whose way turns the shorter way (particle_shapes.hlsl
// shape_turn).
inline void rt_particle_turn(const float* was, const float* now, float time, float* out) noexcept {
    const auto length = [](const float* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
    const float l0 = length(was), l1 = length(now);
    if (l0 <= 1.0e-9f || l1 <= 1.0e-9f) {
        for (int c = 0; c < 3; ++c) {
            out[c] = was[c] + (now[c] - was[c]) * time;
        }
        return;
    }
    float way[3];
    for (int c = 0; c < 3; ++c) {
        way[c] = was[c] / l0 + (now[c] / l1 - was[c] / l0) * time;
    }
    const float l = length(way);
    for (int c = 0; c < 3; ++c) {
        out[c] = (l > 1.0e-3f ? way[c] / l : now[c] / l1) * (l0 + (l1 - l0) * time);
    }
}

inline std::uint32_t rt_particle_colour(std::uint32_t was, std::uint32_t now, float time) noexcept {
    std::uint32_t out = 0u;
    for (unsigned shift = 0; shift < 32u; shift += 8u) {
        const float a = static_cast<float>(was >> shift & 255u), b = static_cast<float>(now >> shift & 255u);
        out |= static_cast<std::uint32_t>(std::clamp(std::lround(a + (b - a) * time), 0l, 255l)) << shift;
    }
    return out;
}

// The particle at `time` (0 the game frame before, 1 this one): its place, values and colours in `now`, `a`, `b`, `prm`
// and `env`.
inline NebulaParticleShape rt_particle_at(const NebulaParticleShape& s, float time) noexcept {
    NebulaParticleShape out = s;
    const auto between = [time](const float* was, const float* now, float* to) {
        for (int c = 0; c < 3; ++c) {
            to[c] = was[c] + (now[c] - was[c]) * time;
        }
    };
    between(s.before, s.now, out.now);
    switch (s.kind & 255u) {
    case NEBULA_PARTICLE_WORLD:
        rt_particle_turn(s.a_before, s.a, time, out.a);
        rt_particle_turn(s.b_before, s.b, time, out.b);
        break;
    case NEBULA_PARTICLE_LINE:
    case NEBULA_PARTICLE_STRIPE: between(s.b, s.a, out.a); break;  // the other corner: a this game frame, b the one before
    default: between(s.a_before, s.a, out.a); break;
    }
    out.prm = rt_particle_colour(s.prm_before, s.prm, time);
    out.env = rt_particle_colour(s.env_before, s.env, time);
    return out;
}

// An effect's bubbles as the frame lists them: instances of particle shapes (`mesh` their rows a shape) of an effect of
// the bubble shape (rt_effects.tsv: `bubble_row`). The tracer makes each particle a sphere of the clear layer.
inline bool rt_item_bubbles(std::uint32_t flags, std::uint32_t mesh, bool bubble_row) noexcept {
    return (flags & NEBULA_ITEM_INSTANCES) != 0u && mesh == sizeof(NebulaParticleShape) / 16u && bubble_row;
}

// Whether the scene walk has no vertices to trace for a draw whose flags hold `not_placed` (the frame's own vertices:
// the ring, instances, widened lines and points, bands, patterns): all but a band of the programs it takes (`band`) and
// an effect's bubbles, which it makes spheres of. Left out with the other instanced draws, no bubble was ever traced.
inline bool rt_item_unplaced(std::uint32_t not_placed, bool band, bool bubbles) noexcept {
    return not_placed != 0u && !band && !bubbles;
}

// Whether a run of particle shapes is of bubbles clear of the water (its first row's word; a run is all one or the other).
inline bool rt_run_in_air(const float* first_row) noexcept {
    NebulaParticleShape shape;
    std::memcpy(&shape.kind, first_row + offsetof(NebulaParticleShape, kind) / sizeof(float), sizeof(shape.kind));
    return (shape.kind & NEBULA_PARTICLE_IN_AIR) != 0u;
}

// A traced bubble is whole or not there (no half-clear sphere), and its sprite fades in and out by its alpha: below
// kRtBubbleWholeAlpha the sphere shrinks with it, so that a bubble grows in and shrinks away instead of popping. Above
// it the size is the sprite's (a bubble painted part clear keeps its size).
constexpr float kRtBubbleWholeAlpha = 0.35f;
inline float rt_bubble_size(std::uint32_t prm) noexcept {
    return std::min(static_cast<float>(prm & 255u) / (255.0f * kRtBubbleWholeAlpha), 1.0f);
}
// A traced bubble's item word 15 (its index, (ior - 1) x 100 in bits 12-19). In air it is a soap film of water's index
// (33). With the eye under water it is a ball of air (1, the records' index of air): read as water's index there, it was
// water in water and all but gone.
inline constexpr std::uint32_t rt_bubble_index(bool eye_under) noexcept { return (eye_under ? 1u : 33u) << 12u; }

// Water in the air (rt_effects.tsv shapes drop and spray) is white water lit by the traced light: in its draw's sixteen
// numbers from substance on, the traced sun (toward it in the stage's world, `way`; its light on a face square to it) and
// the lighting sky's mean stand for the game's area light, at water's albedo, all of its colour lit, Henyey and
// Greenstein's g 0.7 for the light scattered once, and its edge soft over 25 units at least. How much of the key light
// reaches the emitter (the eighth number) stays the game's. `mist` goes into the soft fade's word, kRtWhiteMist times: kRtMistSpray, a
// cloud of drops too fine to see one by one, for which the game has a picture of dots, is drawn as soft foam; kRtMistVeil, the
// steam about a fountain's clear jet, at kRtVeilShare of its cover (particle.hlsl PARTICLE_VEIL, the same). kRtWhiteCloud in that word: a
// sprite of it that faces the eye shows or hides whole, so rock in it never ends it in a line (particle_cloud).
constexpr float kRtWhiteAlbedo = 0.95f, kRtWhiteAsymmetry = 0.7f, kRtWhiteSoft = 25.0f, kRtWhiteMist = 4.0f, kRtWhiteCloud = 16.0f, kRtVeilShare = 0.6f;
constexpr std::uint8_t kRtMistSpray = 1u, kRtMistVeil = 2u;
inline void rt_white_water_rows(float* rows, const float* way, const float* sun, const float* sky, std::uint8_t mist) noexcept {
    rows[1] = 1.0f;
    rows[2] = kRtWhiteAsymmetry;
    rows[3] = std::max(rows[3], kRtWhiteSoft);
    const bool traced = way[0] * way[0] + way[1] * way[1] + way[2] * way[2] > 0.5f;
    for (unsigned c = 0; c < 3u; ++c) {
        rows[4u + c] = traced ? way[c] : rows[4u + c];
        rows[8u + c] = traced ? sun[c] * kRtWhiteAlbedo : 0.0f;
        rows[12u + c] = sky[c] * kRtWhiteAlbedo;
    }
    rows[15] += rows[15] < kRtWhiteMist ? kRtWhiteMist * static_cast<float>(mist) + kRtWhiteCloud : 0.0f;
}

// What a lamp adds to a cloud of white water at `at` (the eye at 0): its light on a face turned to it (`colour` at the
// source's radius by `falloff`), as the cloud takes the sun's: a quarter scattered once toward the eye by Henyey and
// Greenstein (g 0.7, at most 4: a lamp behind the spray lights it through), the rest many times, wrapped round the puff.
inline float rt_white_lamp_share(const float* at, const float* lamp) noexcept {
    float to[3], seen[3], a = 0.0f, b = 0.0f;
    for (unsigned c = 0; c < 3u; ++c) {
        to[c] = lamp[c] - at[c];
        a += to[c] * to[c];
        b += at[c] * at[c];
    }
    if (!(a > 1.0e-6f && b > 1.0e-6f)) {
        return 1.0f;
    }
    float toward = 0.0f;  // cosine of the way to the lamp and the way to the eye
    for (unsigned c = 0; c < 3u; ++c) {
        seen[c] = -at[c] / std::sqrt(b);
        toward += seen[c] * to[c] / std::sqrt(a);
    }
    constexpr float g = kRtWhiteAsymmetry;
    const float around = std::max(1.0f + g * g + 2.0f * g * toward, 1.0e-4f);
    const float once = std::min((1.0f - g * g) / (around * std::sqrt(around)), 4.0f);
    const float wrapped = 0.35f + 0.65f * std::clamp((toward + 0.5f) / 1.5f, 0.0f, 1.0f);
    return 0.25f * once + 0.75f * wrapped;
}

// The light a draw gives its particles, in four words: the light from all about and the key light with as much of it as
// reaches the emitter (each ten bits a channel of its root over kRtSpriteLightMost), the way to the key light (each part
// in ten bits), and the gain over white (sixteenths, 16 bits), Henyey and Greenstein's g (8 bits, 0 to 1) and the
// scattered share (8 bits). As made: a sprite as painted.
constexpr float kRtSpriteLightMost = 4.0f;
struct RtSpriteLight {
    std::uint32_t words[4] = {0u, 0u, 0u, 16u};
};

inline std::uint32_t rt_sprite_unit10(const float* v) noexcept {
    std::uint32_t out = 0u;
    for (unsigned c = 0; c < 3u; ++c) {
        const float held = v[c] > 0.0f ? std::min(v[c], 1.0f) : 0.0f;  // what is no number: 0
        out |= static_cast<std::uint32_t>(std::lround(held * 1023.0f)) << (c * 10u);
    }
    return out;
}

// `rows`: the draw's sixteen numbers from substance on; `eye`: the view's rows (of four), which turn the world's ways.
inline RtSpriteLight rt_sprite_light(const float* rows, const float* eye) noexcept {
    const float* const substance = rows;
    const float* const way = rows + 4;
    const float* const key = rows + 8;
    const float* const ambient = rows + 12;
    float about[3], direct[3], turned[3];
    for (int c = 0; c < 3; ++c) {
        about[c] = std::sqrt(std::max(ambient[c], 0.0f) / kRtSpriteLightMost);
        direct[c] = std::sqrt(std::max(key[c] * way[3], 0.0f) / kRtSpriteLightMost);
        turned[c] = 0.5f + 0.5f * (eye[c * 4] * way[0] + eye[c * 4 + 1] * way[1] + eye[c * 4 + 2] * way[2]);
    }
    const auto byte = [](float v) { return static_cast<std::uint32_t>(std::lround((v > 0.0f ? std::min(v, 1.0f) : 0.0f) * 255.0f)); };
    const float gain = substance[0] > 1.0f ? std::min(substance[0], 4095.0f) : 1.0f;
    RtSpriteLight out;
    out.words[0] = rt_sprite_unit10(about);
    out.words[1] = rt_sprite_unit10(direct);
    out.words[2] = rt_sprite_unit10(turned);
    out.words[3] = static_cast<std::uint32_t>(std::lround(gain * 16.0f)) | byte(substance[2]) << 16u | byte(substance[1]) << 24u;
    return out;
}

}  // namespace galaxy::render::core
