// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A block record's blocks (nebula_cooked_texture.h NEBULA_TEXTURE_BC1, NEBULA_TEXTURE_ASTC4) as the GPU that samples
// them shows them, in 8-bit values, for a GPU that samples neither (the upload widens them to texels), the texture dump
// and the authored-levels judge. Each is the cook's decoder (crates/nebula-import/src/cook/block_forms.rs bc1_texels,
// astc_texels) step for step, so both give the same texels for every block: BC1's thirds rounded to nearest and its
// mean rounded down; ASTC's 16-bit mix rounded to 8 bits. Only the ASTC blocks the cook writes are read: one partition,
// LDR RGB direct endpoints at 8 bits, a 4x4 grid of one plane at 3, 4, 6, 8 or 12 weight levels.

#include <array>
#include <cstdint>

// bcdec's declarations; its decoders are compiled once, in texture_pack_codecs.cpp.
#include "../../../../third_party/bcdec/bcdec.h"

namespace galaxy::render::texture_blocks {

inline constexpr std::uint32_t kBc1Bytes = 8u;
inline constexpr std::uint32_t kAstcBytes = 16u;
inline constexpr std::uint32_t kBc7Bytes = 16u;

using Texel = std::array<std::uint8_t, 4>;  // r, g, b, a

namespace detail {

inline constexpr std::uint32_t widen5(std::uint32_t v) { return (v << 3) | (v >> 2); }
inline constexpr std::uint32_t widen6(std::uint32_t v) { return (v << 2) | (v >> 4); }

// The five trits an 8-bit code of ASTC's integer sequence encoding holds.
inline constexpr std::array<std::uint32_t, 5> decode_trits(std::uint32_t t) {
    const auto bit = [t](std::uint32_t n) { return (t >> n) & 1u; };
    std::uint32_t c = 0u, t4 = 0u, t3 = 0u;
    if (((t >> 2) & 7u) == 7u) {
        c = ((t >> 5) & 7u) << 2 | (t & 3u);
        t4 = 2u;
        t3 = 2u;
    } else {
        c = t & 31u;
        if (((t >> 5) & 3u) == 3u) {
            t4 = 2u;
            t3 = bit(7);
        } else {
            t4 = bit(7);
            t3 = (t >> 5) & 3u;
        }
    }
    const auto cb = [c](std::uint32_t n) { return (c >> n) & 1u; };
    std::uint32_t t2 = 0u, t1 = 0u, t0 = 0u;
    if ((c & 3u) == 3u) {
        t2 = 2u;
        t1 = cb(4);
        t0 = cb(3) << 1 | (cb(2) & ~cb(3) & 1u);
    } else if (((c >> 2) & 3u) == 3u) {
        t2 = 2u;
        t1 = 2u;
        t0 = c & 3u;
    } else {
        t2 = cb(4);
        t1 = (c >> 2) & 3u;
        t0 = cb(1) << 1 | (cb(0) & ~cb(1) & 1u);
    }
    return {t0, t1, t2, t3, t4};
}

// A weight range the cook writes: its block mode, trits (or none), plain bits per weight and values (0-64) by code.
struct Range {
    std::uint32_t mode;
    bool trits;
    std::uint32_t bits;
    std::uint32_t count;
    std::array<std::uint32_t, 12> values;
};

inline constexpr std::array<Range, 5> kRanges{{
    {0x051u, true, 0u, 3u, {0, 32, 64}},
    {0x042u, false, 2u, 4u, {0, 21, 43, 64}},
    {0x043u, true, 1u, 6u, {0, 64, 12, 52, 25, 39}},
    {0x053u, false, 3u, 8u, {0, 9, 18, 27, 37, 46, 55, 64}},
    {0x251u, true, 2u, 12u, {0, 64, 17, 47, 5, 59, 23, 41, 11, 53, 28, 36}},
}};

// Where each of a trit group's five values puts its share of the group's code: first bit, count.
inline constexpr std::uint32_t kTritBits[5][2] = {{0u, 2u}, {2u, 2u}, {4u, 1u}, {5u, 2u}, {7u, 1u}};

// One channel of an ASTC LDR mix at 16 bits (endpoints widened by e * 257), rounded to 8 bits.
inline constexpr std::uint8_t astc_mix(std::uint32_t e0, std::uint32_t e1, std::uint32_t w) {
    const std::uint32_t v16 = (e0 * 257u * (64u - w) + e1 * 257u * w + 32u) >> 6;
    return static_cast<std::uint8_t>((v16 * 255u + 32767u) / 65535u);
}

}  // namespace detail

// A BC1 block's sixteen texels, row by row (a three-colour block's index 3 transparent black).
inline void bc1_texels(const std::uint8_t* block, Texel* out) {
    using namespace detail;
    const std::uint32_t c0 = block[0] | block[1] << 8;
    const std::uint32_t c1 = block[2] | block[3] << 8;
    const std::uint32_t indices = static_cast<std::uint32_t>(block[4]) | block[5] << 8 | block[6] << 16 |
                                  static_cast<std::uint32_t>(block[7]) << 24;
    const bool four = c0 > c1;
    const std::uint32_t a[3] = {widen5(c0 >> 11), widen6((c0 >> 5) & 63u), widen5(c0 & 31u)};
    const std::uint32_t b[3] = {widen5(c1 >> 11), widen6((c1 >> 5) & 63u), widen5(c1 & 31u)};
    Texel entries[4] = {};
    for (int ch = 0; ch < 3; ++ch) {
        entries[0][ch] = static_cast<std::uint8_t>(a[ch]);
        entries[1][ch] = static_cast<std::uint8_t>(b[ch]);
        if (four) {
            entries[2][ch] = static_cast<std::uint8_t>((2u * a[ch] + b[ch] + 1u) / 3u);
            entries[3][ch] = static_cast<std::uint8_t>((a[ch] + 2u * b[ch] + 1u) / 3u);
        } else {
            entries[2][ch] = static_cast<std::uint8_t>((a[ch] + b[ch]) / 2u);
        }
    }
    entries[0][3] = entries[1][3] = entries[2][3] = 0xFFu;
    entries[3][3] = four ? 0xFFu : 0u;
    for (std::uint32_t i = 0; i < 16u; ++i) {
        out[i] = entries[(indices >> (2u * i)) & 3u];
    }
}

// An ASTC block's sixteen texels, row by row; false (the texels opaque black) for a block the cook does not write.
inline bool astc_texels(const std::uint8_t* block, Texel* out) {
    using namespace detail;
    std::uint64_t low = 0u, high = 0u;
    for (int i = 0; i < 8; ++i) {
        low |= std::uint64_t{block[i]} << (8 * i);
        high |= std::uint64_t{block[8 + i]} << (8 * i);
    }
    // Bit `n` of the block, and of the weights' stream (the block's bits from 127 down).
    const auto bit = [low, high](std::uint32_t n) { return static_cast<std::uint32_t>(((n < 64u ? low >> n : high >> (n - 64u))) & 1u); };
    const auto take = [&bit](std::uint32_t at, std::uint32_t count) {
        std::uint32_t v = 0u;
        for (std::uint32_t i = 0; i < count; ++i) v |= bit(at + i) << i;
        return v;
    };
    const auto read = [&bit](std::uint32_t at, std::uint32_t count) {
        std::uint32_t v = 0u;
        for (std::uint32_t i = 0; i < count; ++i) v |= bit(127u - (at + i)) << i;
        return v;
    };
    for (std::uint32_t i = 0; i < 16u; ++i) out[i] = Texel{0, 0, 0, 0xFFu};
    const std::uint32_t mode = take(0u, 11u);
    const Range* range = nullptr;
    for (const Range& r : kRanges) {
        if (r.mode == mode) range = &r;
    }
    if (range == nullptr || take(11u, 2u) != 0u || take(13u, 4u) != 8u) {
        return false;
    }
    std::uint32_t e[6];
    for (std::uint32_t i = 0; i < 6u; ++i) e[i] = take(17u + 8u * i, 8u);
    // The second endpoint's sum below the first's would mean blue contraction: the cook never writes it.
    if (e[1] + e[3] + e[5] < e[0] + e[2] + e[4]) {
        return false;
    }
    std::uint32_t codes[16] = {};
    std::uint32_t at = 0u;
    if (range->trits) {
        for (std::uint32_t first = 0; first < 16u; first += 5u) {
            const std::uint32_t count = first + 5u <= 16u ? 5u : 16u - first;
            std::uint32_t lows[5] = {};
            std::uint32_t code = 0u;
            for (std::uint32_t k = 0; k < count; ++k) {
                lows[k] = read(at, range->bits);
                at += range->bits;
                code |= read(at, kTritBits[k][1]) << kTritBits[k][0];
                at += kTritBits[k][1];
            }
            const auto trits = decode_trits(code);
            for (std::uint32_t k = 0; k < count; ++k) codes[first + k] = trits[k] << range->bits | lows[k];
        }
    } else {
        for (auto& code : codes) {
            code = read(at, range->bits);
            at += range->bits;
        }
    }
    for (std::uint32_t i = 0; i < 16u; ++i) {
        if (codes[i] >= range->count) return false;
    }
    for (std::uint32_t i = 0; i < 16u; ++i) {
        const std::uint32_t w = range->values[codes[i]];
        out[i] = Texel{astc_mix(e[0], e[1], w), astc_mix(e[2], e[3], w), astc_mix(e[4], e[5], w), 0xFFu};
    }
    return true;
}

// A BC7 block's texels (row by row) as a GPU decodes them: bcdec's decoder, Direct3D 11's arithmetic, every mode (the cook's
// own decoder, block_forms.rs bc7_texels, is held to bcdec's texels).
inline void bc7_texels(const std::uint8_t* block, Texel (&out)[16]) {
    std::uint8_t rgba[64];
    bcdec_bc7(block, rgba, 16);
    for (std::uint32_t i = 0; i < 16u; ++i) {
        out[i] = Texel{rgba[i * 4u], rgba[i * 4u + 1u], rgba[i * 4u + 2u], rgba[i * 4u + 3u]};
    }
}

}  // namespace galaxy::render::texture_blocks
