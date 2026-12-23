// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A colour program's painted reflection colour, measured with the values the game gives its stages at a draw.
//
// The cook measures a painted reflection's colour (hit_record.rs signals: environment_tint, RTMT env_tint) as what the
// program adds when its reflection's map turns from black to white, with the registers, constants, material and ambient
// colours the model's file holds. A draw whose program takes other values from the game (rt_glue.cpp rt_program_live:
// an animated or written register, a galaxy's colour of a model) adds the map in its own colour: the Good Egg's warp
// pipe lerps its sphere map from C0 to C1, and the game writes C1 green where the file holds orange, so by the cooked
// tint the pipe mirrored yellow where the game paints it green (RTAAA-054). rt_program_env_tint measures it again, the
// cook's way (material_marks.rs evaluate), on the program's words as the tracer reads them (rt_measure.rs program,
// rt_common.hlsli rt_program_colour_over) with the live values over the file's.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "galaxy/render/pbr/surface_record.h"

namespace galaxy::render::core {

inline constexpr std::uint32_t kRtProgramHeadWords = 28u;  // rt_measure.rs RTMT_PROGRAM_HEAD_BYTES / 4
inline constexpr std::uint32_t kRtProgramStageWords = 5u;  // RTMT_STAGE_BYTES / 4
inline constexpr std::uint32_t kRtProgramStagesMost = 16u;

namespace program_tint {

struct Rgba {
    float v[4];
};

inline Rgba rgba8(std::uint32_t w) {
    return {{float(w & 255u) / 255.0f, float(w >> 8u & 255u) / 255.0f, float(w >> 16u & 255u) / 255.0f, float(w >> 24u) / 255.0f}};
}

inline Rgba swapped(const Rgba& c, std::uint32_t table) {
    return {{c.v[table & 3u], c.v[table >> 8u & 3u], c.v[table >> 16u & 3u], c.v[table >> 24u & 3u]}};
}

// A register read as an operand: its low 8 bits (programs.rs operand; a value in 0 to 1 is unchanged).
inline float low8(float x) {
    return x - std::floor(x * (255.0f / 256.0f)) * (256.0f / 255.0f);
}

inline float finish(float v, std::uint32_t bias, std::uint32_t scale, bool clamp) {
    const std::uint32_t b = bias % 3u;
    v += b == 1u ? 128.0f / 255.0f : b == 2u ? -128.0f / 255.0f : 0.0f;
    const std::uint32_t s = scale & 3u;
    v *= s == 1u ? 2.0f : s == 2u ? 4.0f : s == 3u ? 0.5f : 1.0f;
    return clamp ? std::clamp(v, 0.0f, 1.0f) : v;
}

inline constexpr float kFraction[8] = {1.0f, 223.0f / 255.0f, 191.0f / 255.0f, 159.0f / 255.0f, 128.0f / 255.0f, 96.0f / 255.0f,
                                       64.0f / 255.0f, 32.0f / 255.0f};

}  // namespace program_tint

// The head of the program at `words` with the draw's values over the file's (`live`: rt_program_evaluate's, or null): head words
// 5-18 from block words 1-14, value by value (rt_common.hlsli rt_program_colour_over). False: no word of it changed.
inline bool rt_program_head(const std::uint32_t* words, const std::uint32_t* live, std::uint32_t (&head)[kRtProgramHeadWords]) {
    std::memcpy(head, words, sizeof head);
    if (live == nullptr) {
        return false;
    }
    static constexpr std::uint8_t kFirst[11] = {5u, 7u, 9u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u};
    static constexpr std::uint8_t kWords[11] = {2u, 2u, 2u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u};
    bool changed = false;
    for (std::uint32_t n = 0; n < 11u; ++n) {
        if ((live[0] >> n & 1u) == 0u) {
            continue;
        }
        for (std::uint32_t w = 0; w < kWords[n]; ++w) {
            const std::uint32_t value = live[kFirst[n] - 4u + w];
            changed = changed || head[kFirst[n] + w] != value;
            head[kFirst[n] + w] = value;
        }
    }
    return changed;
}

// Whether a stage of the program mixes one plain colour into another by the map numbered `env` alone: a ramp that is the
// surface's whole look (the cook's art_split.rs Keeps::Ramp).
inline bool rt_program_ramp(const std::uint32_t* words, std::size_t count, std::uint32_t env) {
    if (words == nullptr || count < kRtProgramHeadWords || env > 7u) {
        return false;
    }
    const std::uint32_t stages = std::min<std::uint32_t>(words[0] & 255u, kRtProgramStagesMost);
    if (count < kRtProgramHeadWords + std::size_t{stages} * kRtProgramStageWords) {
        return false;
    }
    bool written[4] = {};  // by a stage before: no longer a plain colour
    for (std::uint32_t i = 0; i < stages; ++i) {
        const std::uint32_t* s = words + kRtProgramHeadWords + std::size_t{i} * kRtProgramStageWords;
        const auto plain = [&](std::uint32_t sel) { return sel == 14u || (sel < 8u && sel > 1u && !written[sel >> 1u]); };
        const std::uint32_t a = s[1] & 15u, b = s[1] >> 8u & 15u, c = s[1] >> 16u & 15u;
        if ((s[0] & 255u) == env && (s[2] & 255u) <= 1u && c == 8u && a != b && plain(a) && plain(b)) {
            return true;
        }
        written[s[2] >> 20u & 3u] = true;
    }
    return false;
}

// Whether a stage at or after the first that reads the map numbered `env` takes a half off the colour: the painted reflection gives it
// back, and without it the paint is darker than it is (the cook's art_split.rs Split::sunk).
inline bool rt_program_sunk(const std::uint32_t* words, std::size_t count, std::uint32_t env) {
    if (words == nullptr || count < kRtProgramHeadWords || env > 7u) {
        return false;
    }
    const std::uint32_t stages = std::min<std::uint32_t>(words[0] & 255u, kRtProgramStagesMost);
    if (count < kRtProgramHeadWords + std::size_t{stages} * kRtProgramStageWords) {
        return false;
    }
    bool read = false;
    for (std::uint32_t i = 0; i < stages; ++i) {
        const std::uint32_t* s = words + kRtProgramHeadWords + std::size_t{i} * kRtProgramStageWords;
        read = read || (s[0] & 255u) == env;
        if (read && (s[2] & 255u) <= 1u && (s[2] >> 8u & 15u) == 2u) {
            return true;
        }
    }
    return false;
}

// The program at `words` (`count` words: its head and stages, rt_measure.rs program) evaluated as the cook does with
// the map numbered `env` at `env_value` (white 1, black 0), every other map the grey `texel` (mid grey unless given) and
// each colour channel as the rasteriser hands it over under full light with a mid-grey vertex colour (hit_record.rs
// raster_colour). `live`: the draw's block (rt_glue.cpp rt_program_live: word 0 its mask, words 1-14 head words 5-18),
// or null. A second map a stage takes off the colour is dirt over it and read as none: a Gearmo's soot, taken off at the
// grey its paint was read at, left nothing of that paint and only its register, and the pink one was red. False where the
// words are not a program.
inline bool rt_program_evaluate(const std::uint32_t* words, std::size_t count, std::uint32_t env, float env_value, const std::uint32_t* live,
                                float out[4], float texel = 0.5f, float vertex = 0.5f) {
    using namespace program_tint;
    if (words == nullptr || count < kRtProgramHeadWords) {
        return false;
    }
    std::uint32_t head[kRtProgramHeadWords];
    rt_program_head(words, live, head);
    const std::uint32_t stages = std::min<std::uint32_t>(head[0] & 255u, kRtProgramStagesMost);
    const std::uint32_t channels = std::min<std::uint32_t>(head[0] >> 16u & 3u, 2u);
    if (count < kRtProgramHeadWords + std::size_t{stages} * kRtProgramStageWords) {
        return false;
    }
    const std::uint32_t swaps[4] = {head[1], head[2], head[3], head[4]};
    float reg[4][4];
    for (float& v : reg[0]) {
        v = 1.0f;
    }
    for (std::uint32_t r = 0; r < 3u; ++r) {
        const std::uint32_t lo = head[5u + r * 2u], hi = head[6u + r * 2u];
        const auto signed16 = [](std::uint32_t half) { return float(static_cast<std::int16_t>(static_cast<std::uint16_t>(half))) / 255.0f; };
        reg[r + 1u][0] = signed16(lo & 0xFFFFu);
        reg[r + 1u][1] = signed16(lo >> 16u);
        reg[r + 1u][2] = signed16(hi & 0xFFFFu);
        reg[r + 1u][3] = signed16(hi >> 16u);
    }
    const Rgba fixed[4] = {rgba8(head[11]), rgba8(head[12]), rgba8(head[13]), rgba8(head[14])};
    const Rgba material[2] = {rgba8(head[15]), rgba8(head[16])};
    const Rgba ambient[2] = {rgba8(head[17]), rgba8(head[18])};
    const std::uint32_t bits = head[19];
    const Rgba grey{{vertex, vertex, vertex, 1.0f}};
    const Rgba mapped{{texel, texel, texel, 1.0f}};
    // The rasteriser's colour `code` under full light (rt_common.hlsli rt_program_raster, the lights' alpha whole).
    const auto raster = [&](std::uint32_t code) -> Rgba {
        const std::uint32_t n = (code == 0u || code == 4u) ? 0u : (code == 1u || code == 5u) ? 1u : 2u;
        if (n == 2u) {
            return {{0.0f, 0.0f, 0.0f, 0.0f}};
        }
        if (n >= channels) {
            return {{1.0f, 1.0f, 1.0f, 1.0f}};
        }
        const std::uint32_t colour = bits >> (8u * n) & 15u, alpha = bits >> (8u * n + 4u) & 15u;
        Rgba o{};
        for (int k = 0; k < 3; ++k) {
            o.v[k] = (colour & 2u) != 0u ? grey.v[k] : material[n].v[k];
            if ((colour & 5u) == 1u) {
                o.v[k] *= ambient[n].v[k];
            }
        }
        o.v[3] = (alpha & 2u) != 0u ? grey.v[3] : material[n].v[3];
        if ((alpha & 1u) != 0u && (alpha & 4u) == 0u) {
            o.v[3] *= ambient[n].v[3];
        }
        return o;
    };
    std::uint32_t first_map = 255u;
    for (std::uint32_t i = 0; i < stages; ++i) {
        const std::uint32_t* s = words + kRtProgramHeadWords + std::size_t{i} * kRtProgramStageWords;
        const std::uint32_t sx = s[0], sy = s[1], sz = s[2], sw = s[3], s4 = s[4];
        const std::uint32_t map_n = sx & 255u;
        first_map = first_map == 255u && map_n != env ? map_n : first_map;
        Rgba t{{0.0f, 0.0f, 0.0f, 0.0f}};
        if (map_n != 255u) {
            const bool dirt = map_n != env && map_n != first_map && (sz & 255u) == 1u && (sy >> 16u & 255u) == 8u && (sy >> 24u) == 0u;
            const Rgba read = map_n == env ? Rgba{{env_value, env_value, env_value, 1.0f}} : dirt ? Rgba{{0.0f, 0.0f, 0.0f, 1.0f}} : mapped;
            t = swapped(read, swaps[sx >> 20u & 3u]);
        }
        const Rgba ras = swapped(raster(sx >> 8u & 255u), swaps[sx >> 16u & 3u]);
        const std::uint32_t kc = sx >> 24u, ka = sz >> 24u;
        float k[3] = {0.0f, 0.0f, 0.0f};
        if (kc < 8u) {
            k[0] = k[1] = k[2] = kFraction[kc];
        } else if (kc >= 0x0Cu && kc <= 0x0Fu) {
            for (int c = 0; c < 3; ++c) {
                k[c] = fixed[kc - 0x0Cu].v[c];
            }
        } else if (kc >= 0x10u && kc <= 0x1Fu) {
            k[0] = k[1] = k[2] = fixed[(kc - 0x10u) % 4u].v[(kc - 0x10u) / 4u];
        }
        const float k_alpha = ka < 8u ? kFraction[ka] : (ka >= 0x10u && ka <= 0x1Fu) ? fixed[(ka - 0x10u) % 4u].v[(ka - 0x10u) / 4u] : 0.0f;
        const auto input = [&](std::uint32_t sel, bool operand, float o[3]) {
            sel &= 15u;
            if (sel < 8u) {
                for (int c = 0; c < 3; ++c) {
                    const float v = reg[sel >> 1u][(sel & 1u) != 0u ? 3 : c];
                    o[c] = operand ? low8(v) : v;
                }
                return;
            }
            for (int c = 0; c < 3; ++c) {
                o[c] = sel == 8u ? t.v[c] : sel == 9u ? t.v[3] : sel == 10u ? ras.v[c] : sel == 11u ? ras.v[3] : sel == 12u ? 1.0f
                       : sel == 13u ? 128.0f / 255.0f : sel == 14u ? k[c] : 0.0f;
            }
        };
        const auto alpha_input = [&](std::uint32_t sel, bool operand) {
            sel &= 7u;
            if (sel < 4u) {
                return operand ? low8(reg[sel][3]) : reg[sel][3];
            }
            return sel == 4u ? t.v[3] : sel == 5u ? ras.v[3] : sel == 6u ? k_alpha : 0.0f;
        };
        float a[3], b[3], c[3], d[3];
        input(sy & 255u, true, a);
        input(sy >> 8u & 255u, true, b);
        input(sy >> 16u & 255u, true, c);
        input(sy >> 24u, false, d);
        const std::uint32_t op = sz & 255u, bias = sz >> 8u & 15u, scale = sz >> 12u & 15u;
        const bool clamp = (sz >> 16u & 1u) != 0u;
        float colour[3];
        if (op <= 1u) {
            for (int ch = 0; ch < 3; ++ch) {
                const float mix = a[ch] + (b[ch] - a[ch]) * c[ch];
                colour[ch] = finish(op == 1u ? d[ch] - mix : d[ch] + mix, bias, scale, clamp);
            }
        } else {
            const std::uint32_t group = op & ~1u;
            const int n = group == 8u ? 1 : group == 10u ? 2 : group == 12u ? 3 : 0;
            const auto greater = [&] {
                for (int i2 = 2; i2 >= 0; --i2) {
                    if (i2 < n && a[i2] != b[i2]) {
                        return a[i2] > b[i2];
                    }
                }
                return false;
            };
            const auto equal = [&] {
                for (int i2 = 0; i2 < 3; ++i2) {
                    if (i2 < n && a[i2] != b[i2]) {
                        return false;
                    }
                }
                return true;
            };
            for (int ch = 0; ch < 3; ++ch) {
                const bool passes = op >= 14u ? (op == 14u ? a[ch] > b[ch] : a[ch] == b[ch]) : (op & 1u) == 0u ? greater() : equal();
                const float v = d[ch] + (passes ? c[ch] : 0.0f);
                colour[ch] = clamp ? std::clamp(v, 0.0f, 1.0f) : v;
            }
        }
        const float aa = alpha_input(sw & 255u, true), ab = alpha_input(sw >> 8u & 255u, true), ac = alpha_input(sw >> 16u & 255u, true),
                    ad = alpha_input(sw >> 24u, false);
        const std::uint32_t aop = s4 & 255u;
        const bool aclamp = (s4 >> 16u & 1u) != 0u;
        float alpha_out;
        if (aop <= 1u) {
            const float mix = aa + (ab - aa) * ac;
            alpha_out = finish(aop == 1u ? ad - mix : ad + mix, s4 >> 8u & 15u, s4 >> 12u & 15u, aclamp);
        } else {
            const float v = ad + (((aop & 1u) == 0u ? aa > ab : aa == ab) ? ac : 0.0f);
            alpha_out = aclamp ? std::clamp(v, 0.0f, 1.0f) : v;
        }
        for (int ch = 0; ch < 3; ++ch) {
            reg[sz >> 20u & 3u][ch] = colour[ch];
        }
        reg[s4 >> 20u & 3u][3] = alpha_out;
    }
    std::memcpy(out, reg[0], sizeof(float) * 4u);
    return std::isfinite(out[0] + out[1] + out[2] + out[3]);
}

// A glowing part's light at a draw whose game values change more than one of its program's colours: the cooked light `glow` (its colour,
// largest channel 1, as the file's values show it over the map; its strength) with the draw's values. Followed by one colour alone
// (rt_record.h rt_live_glow) such a part lights in a colour it never shows: an electric rail's file holds the red rail's two colours, the
// game gives most the yellow-green one's, and they lit the ground red. The program is read at the brightest grey of the map where the
// file's values show the cooked colour (its darkest greys show it too and give next to no light). False: one colour changed or none, no program, or no such grey (a coloured map).
inline bool rt_program_glow(const std::uint32_t* words, std::size_t count, std::uint32_t env, const std::uint32_t* live, const float glow[4],
                            float colour[3], float& strength) {
    if (words == nullptr || live == nullptr || count < kRtProgramHeadWords || glow[3] == 0.0f) {
        return false;
    }
    std::uint32_t head[kRtProgramHeadWords];
    if (!rt_program_head(words, live, head)) {
        return false;
    }
    std::uint32_t changed = 0u;
    for (std::uint32_t r = 0; r < 3u; ++r) {
        changed += head[5u + r * 2u] != words[5u + r * 2u] || ((head[6u + r * 2u] ^ words[6u + r * 2u]) & 0xFFFFu) != 0u ? 1u : 0u;
    }
    for (std::uint32_t n = 11u; n < 17u; ++n) {
        changed += ((head[n] ^ words[n]) & 0xFFFFFFu) != 0u ? 1u : 0u;
    }
    if (changed < 2u) {
        return false;
    }
    constexpr int kSteps = 32;
    constexpr float kAlike = 0.1f;
    float texel = -1.0f, was_top = 0.0f;
    const auto top_of = [](float (&c)[4]) {
        float top = 0.0f;
        for (unsigned ch = 0; ch < 3u; ++ch) {
            c[ch] = std::clamp(c[ch], 0.0f, 1.0f);
            top = std::max(top, c[ch]);
        }
        return top;
    };
    for (int n = 1; n <= kSteps; ++n) {
        const float at = static_cast<float>(n) / static_cast<float>(kSteps);
        float was[4];
        if (!rt_program_evaluate(words, count, env, 0.0f, nullptr, was, at)) {
            return false;
        }
        const float top = top_of(was);
        if (top < 0.02f) {
            continue;
        }
        float off = 0.0f;
        for (unsigned ch = 0; ch < 3u; ++ch) {
            off = std::max(off, std::fabs(was[ch] / top - glow[ch]));
        }
        if (off < kAlike) {
            texel = at;
            was_top = top;
        }
    }
    float is[4];
    if (texel < 0.0f || !rt_program_evaluate(words, count, env, 0.0f, live, is, texel)) {
        return false;
    }
    const float top = top_of(is);
    strength = top > 1.0e-4f ? glow[3] * top / was_top : 0.0f;
    for (unsigned ch = 0; ch < 3u; ++ch) {
        colour[ch] = top > 1.0e-4f ? is[ch] / top : glow[ch];
    }
    return true;
}

// The painted reflection's colour the program adds at a draw (the cook's environment_tint: the output with the map
// numbered `env` white less with it black, each channel at least 0), the draw's values from `live` (or null) over the
// file's. Largest channel 1, as the record keeps it (rt_record.h env_tint); false where the program adds none.
inline bool rt_program_env_tint(const std::uint32_t* words, std::size_t count, std::uint32_t env, const std::uint32_t* live, float tint[3]) {
    float white[4], black[4];
    if (env > 7u || !rt_program_evaluate(words, count, env, 1.0f, live, white) || !rt_program_evaluate(words, count, env, 0.0f, live, black)) {
        return false;
    }
    float top = 0.0f;
    for (int c = 0; c < 3; ++c) {
        tint[c] = std::max(white[c] - black[c], 0.0f);
        top = std::max(top, tint[c]);
    }
    if (!(top > 1e-4f)) {
        return false;
    }
    for (int c = 0; c < 3; ++c) {
        tint[c] /= top;
    }
    return true;
}

// The record in the colours the program has at this draw, `live`'s values over the file's (rt_records.cpp). The game mixes and
// adds as often as it multiplies (every Toad's cap: clamp(2 (C0 + map^2)), C0 its brother's own; a bomb about to burst: its map
// plus a red), and no share of the old colours makes such a new one: a textured surface's gain and base are fitted anew to the
// program over its map's texels, at the brightness the cook lifted the record to. A fade stays one share of the whole. A metal
// and a surface of one plain colour go by rt_record_live. A colour the game gives to the painted highlight alone is laid over
// the paint.
// What the game's values turn wholly black, painted reflections and all, loses its shine and its metal too: the
// Observatory's locked parts, black until the game gives them their light, mirrored their sky as a dark grey, and their gold
// trim, which the game dims by a constant of its program, stayed gold.
[[nodiscard]] pbr::SurfaceRecord rt_record_program(const pbr::SurfaceRecord& cooked_record, const std::uint32_t* words, std::size_t count,
                                                   std::uint32_t env, const std::uint32_t* live) noexcept;

}  // namespace galaxy::render::core
