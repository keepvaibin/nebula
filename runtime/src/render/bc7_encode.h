// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// RGBA8 texels as BC7 blocks, for the lower levels a pack's BC7 file does not have (texture_pack_codecs.cpp): the forms the
// importer writes the game's own textures in (crates/nebula-import/src/cook/block_forms.rs), fitted quickly enough for a
// loader thread. Mode 6 (one line of colours through the block, 16 steps) holds nearly every block; one it misses by more
// than kGoodError is tried as two lines over the partitions nearest its two colours: mode 1 where it is opaque, mode 7 where
// it is not, and there as a line of colours and one of alpha too (mode 5). The nearest to the texels is written.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace galaxy::render::bc7 {

using Texels = std::array<std::array<std::uint8_t, 4>, 16>;

namespace detail {

// Four values worked on at once: SSE2, which every x64 processor has, else arrays (which a compiler turns into its own).
#if defined(_M_X64) || defined(__SSE2__)
struct Four {
    __m128 v;
};
inline Four splat(float a) noexcept { return {_mm_set1_ps(a)}; }
inline Four load(const float* p) noexcept { return {_mm_loadu_ps(p)}; }
inline void store(float* p, Four a) noexcept { _mm_storeu_ps(p, a.v); }
inline Four operator+(Four a, Four b) noexcept { return {_mm_add_ps(a.v, b.v)}; }
inline Four operator-(Four a, Four b) noexcept { return {_mm_sub_ps(a.v, b.v)}; }
inline Four operator*(Four a, Four b) noexcept { return {_mm_mul_ps(a.v, b.v)}; }
inline Four least(Four a, Four b) noexcept { return {_mm_min_ps(a.v, b.v)}; }
inline Four most(Four a, Four b) noexcept { return {_mm_max_ps(a.v, b.v)}; }
// Without the fraction; and the whole 64ths of a whole number, rounded down.
inline Four whole(Four a) noexcept { return {_mm_cvtepi32_ps(_mm_cvttps_epi32(a.v))}; }
inline Four sixty_fourths(Four a) noexcept { return {_mm_cvtepi32_ps(_mm_srai_epi32(_mm_cvttps_epi32(a.v), 6))}; }
inline float sum(Four a) noexcept {
    const __m128 pairs = _mm_add_ps(a.v, _mm_movehl_ps(a.v, a.v));
    return _mm_cvtss_f32(_mm_add_ss(pairs, _mm_shuffle_ps(pairs, pairs, 1)));
}
inline std::uint32_t below(Four a, Four b) noexcept { return static_cast<std::uint32_t>(_mm_movemask_ps(_mm_cmplt_ps(a.v, b.v))); }
// One channel of four RGBA8 texels.
inline Four channel(const std::uint8_t* texels, int c) noexcept {
    const __m128i four = _mm_loadu_si128(reinterpret_cast<const __m128i*>(texels));
    return {_mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(four, _mm_cvtsi32_si128(c * 8)), _mm_set1_epi32(255)))};
}
#else
struct Four {
    float v[4];
};
template <typename Of>
inline Four each(Of of) noexcept {
    return {{of(0), of(1), of(2), of(3)}};
}
inline Four splat(float a) noexcept { return {{a, a, a, a}}; }
inline Four load(const float* p) noexcept { return {{p[0], p[1], p[2], p[3]}}; }
inline void store(float* p, Four a) noexcept { std::memcpy(p, a.v, sizeof(a.v)); }
inline Four operator+(Four a, Four b) noexcept { return each([&](int i) { return a.v[i] + b.v[i]; }); }
inline Four operator-(Four a, Four b) noexcept { return each([&](int i) { return a.v[i] - b.v[i]; }); }
inline Four operator*(Four a, Four b) noexcept { return each([&](int i) { return a.v[i] * b.v[i]; }); }
inline Four least(Four a, Four b) noexcept { return each([&](int i) { return a.v[i] < b.v[i] ? a.v[i] : b.v[i]; }); }
inline Four most(Four a, Four b) noexcept { return each([&](int i) { return a.v[i] > b.v[i] ? a.v[i] : b.v[i]; }); }
inline Four whole(Four a) noexcept { return each([&](int i) { return static_cast<float>(static_cast<std::int32_t>(a.v[i])); }); }
inline Four sixty_fourths(Four a) noexcept {
    return each([&](int i) { return static_cast<float>(static_cast<std::int32_t>(a.v[i]) >> 6); });
}
inline float sum(Four a) noexcept { return (a.v[0] + a.v[2]) + (a.v[1] + a.v[3]); }
inline std::uint32_t below(Four a, Four b) noexcept {
    std::uint32_t out = 0u;
    for (std::uint32_t i = 0; i < 4u; ++i) out |= (a.v[i] < b.v[i] ? 1u : 0u) << i;
    return out;
}
inline Four channel(const std::uint8_t* texels, int c) noexcept {
    return each([&](int i) { return static_cast<float>(texels[i * 4 + c]); });
}
#endif

// A block's texels: each channel's sixteen values, four at a time.
struct Block {
    Four of[4][4];
};
inline Block block_of(const Texels& texels) noexcept {
    static_assert(sizeof(Texels) == 64u);
    Block out;
    for (std::size_t c = 0; c < 4u; ++c) {
        for (std::size_t g = 0; g < 4u; ++g) out.of[c][g] = channel(texels[g * 4u].data(), static_cast<int>(c));
    }
    return out;
}
// 1 for each of four texels whose bit is set.
inline Four chosen(std::uint32_t bits) noexcept {
    const float out[4] = {static_cast<float>(bits & 1u), static_cast<float>(bits >> 1u & 1u), static_cast<float>(bits >> 2u & 1u),
                          static_cast<float>(bits >> 3u & 1u)};
    return load(out);
}

// The texels of the second subset (bit i: texel i, row by row) of each of the 64 two-subset partitions, and the texel of it
// whose index is written without its top bit, as Direct3D 11 defines them.
inline constexpr std::uint16_t kPartitions[64] = {
    0xCCCCu, 0x8888u, 0xEEEEu, 0xECC8u, 0xC880u, 0xFEECu, 0xFEC8u, 0xEC80u, 0xC800u, 0xFFECu, 0xFE80u, 0xE800u,
    0xFFE8u, 0xFF00u, 0xFFF0u, 0xF000u, 0xF710u, 0x008Eu, 0x7100u, 0x08CEu, 0x008Cu, 0x7310u, 0x3100u, 0x8CCEu,
    0x088Cu, 0x3110u, 0x6666u, 0x366Cu, 0x17E8u, 0x0FF0u, 0x718Eu, 0x399Cu, 0xAAAAu, 0xF0F0u, 0x5A5Au, 0x33CCu,
    0x3C3Cu, 0x55AAu, 0x9696u, 0xA55Au, 0x73CEu, 0x13C8u, 0x324Cu, 0x3BDCu, 0x6996u, 0xC33Cu, 0x9966u, 0x0660u,
    0x0272u, 0x04E4u, 0x4E40u, 0x2720u, 0xC936u, 0x936Cu, 0x39C6u, 0x639Cu, 0x9336u, 0x9CC6u, 0x817Eu, 0xE718u,
    0xCCF0u, 0x0FCCu, 0x7744u, 0xEE22u,
};
inline constexpr std::uint8_t kAnchors[64] = {
    15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u, 2u, 8u, 2u, 2u, 8u, 8u, 15u,
    2u, 8u, 2u, 2u, 8u, 8u, 2u, 2u, 15u, 15u, 6u, 8u, 2u, 8u, 15u, 15u, 2u, 8u, 2u, 2u, 2u, 15u, 15u, 6u,
    6u, 2u, 6u, 8u, 15u, 15u, 2u, 2u, 15u, 15u, 15u, 15u, 15u, 2u, 2u, 15u,
};

// The sum of squared differences over a block's 64 values below which mode 6 is taken as it is: 1.2 levels a value.
inline constexpr std::uint32_t kGoodError = 96u;
// Endpoints are fitted again only over the first (half a level a value), and once more only when that took a tenth off.
inline constexpr float kNearError = 16.0f, kWorthwhile = 0.9f;

struct Form {
    std::uint32_t code_bits;   // a channel's, without the endpoint's extra low bit
    bool alpha;                // alpha is written; else it is 255
    bool shared_low;           // one extra low bit for both endpoints
    std::uint32_t index_bits;
};

struct Fit {
    std::uint32_t code[2][4] = {};
    std::uint32_t low[2] = {};
    std::uint8_t index[16] = {};
    std::uint32_t error = ~0u;
};

inline constexpr std::uint8_t kWeights2[4] = {0, 21, 43, 64};
// The texels of `members` between two endpoints, and how far they are from it.
struct Line {
    Four code[2];
    float low[2];
    Four index[4];
    Four weight[4];  // in 64ths
    float error;
};

inline Line line_between(const Block& block, const Four (&members)[4], const float (&ends)[2][4], const Form& form) noexcept {
    const std::uint32_t bits = form.code_bits + 1u;
    const float top = static_cast<float>((1u << form.code_bits) - 1u), full = top * 2.0f + 1.0f;
    const float up = static_cast<float>(1u << (8u - bits)), down = 1.0f / static_cast<float>(1u << bits);
    static constexpr float kLanes[2][4] = {{1.0f, 1.0f, 1.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}};
    const Four lanes = load(kLanes[form.alpha ? 1 : 0]);
    // Each end's codes beside either low bit, as wide as the GPU makes them, and how far that is from the end.
    Four codes[2][2], wides[2][2];
    float miss[2][2];
    for (int e = 0; e < 2; ++e) {
        const Four end = load(ends[e]);
        for (int low = 0; low < 2; ++low) {
            const Four at = (end * splat(full / 255.0f) - splat(static_cast<float>(low))) * splat(0.5f) + splat(0.5f);
            codes[e][low] = whole(least(most(at, splat(0.0f)), splat(top)));
            const Four shifted = (codes[e][low] * splat(2.0f) + splat(static_cast<float>(low))) * splat(up);
            wides[e][low] = shifted + whole(shifted * splat(down));
            const Four d = (wides[e][low] - end) * lanes;
            miss[e][low] = sum(d * d);
        }
    }
    int low[2];
    if (form.shared_low) {
        low[0] = low[1] = miss[0][1] + miss[1][1] < miss[0][0] + miss[1][0] ? 1 : 0;
    } else {
        for (int e = 0; e < 2; ++e) low[e] = miss[e][1] < miss[e][0] ? 1 : 0;
    }
    Line line;
    float wide[2][4];
    for (int e = 0; e < 2; ++e) {
        line.code[e] = codes[e][low[e]];
        line.low[e] = static_cast<float>(low[e]);
        store(wide[e], wides[e][low[e]]);
        if (!form.alpha) wide[e][3] = 255.0f;
    }
    // Each texel's step: the nearest along the line. The GPU's weights are (64 step + (steps - 1) / 2) / (steps - 1).
    Four from[4], along[4];
    float length = 0.0f;
    for (int c = 0; c < 4; ++c) {
        const float reach = wide[1][c] - wide[0][c];
        from[c] = splat(wide[0][c]);
        along[c] = splat(reach);
        length += reach * reach;
    }
    const std::uint32_t last_step = (1u << form.index_bits) - 1u;
    const float last = static_cast<float>(last_step);
    const Four scale = splat(length == 0.0f ? 0.0f : last / length);
    const Four half = splat(static_cast<float>(last_step >> 1u)), share = splat(1.0f / last);
    Four error = splat(0.0f);
    for (int g = 0; g < 4; ++g) {
        Four dot = splat(0.0f);
        for (int c = 0; c < 4; ++c) dot = dot + (block.of[c][g] - from[c]) * along[c];
        line.index[g] = whole(least(most(dot * scale, splat(0.0f)), splat(last)) + splat(0.5f));
        line.weight[g] = whole((line.index[g] * splat(64.0f) + half) * share + splat(0.01f));
        Four apart = splat(0.0f);
        for (int c = 0; c < 4; ++c) {
            const Four d = block.of[c][g] - (from[c] + sixty_fourths(line.weight[g] * along[c] + splat(32.0f)));
            apart = apart + d * d;
        }
        error = error + apart * members[g];
    }
    line.error = sum(error);
    return line;
}

// A subset's fit: from the texels' ends along their main axis, then endpoints (least squares) and indices in turn.
inline Fit fit_subset(const Block& block, std::uint32_t members, const Form& form) noexcept {
    Fit best;
    if (members == 0u) {
        best.error = 0u;
        return best;
    }
    const float count = static_cast<float>(std::popcount(members));
    Four in[4];
    for (std::uint32_t g = 0; g < 4u; ++g) in[g] = chosen(members >> (g * 4u));
    float mean[4], spread[4][4];
    Four apart[4][4];
    for (int c = 0; c < 4; ++c) {
        Four all = splat(0.0f);
        for (int g = 0; g < 4; ++g) all = all + block.of[c][g] * in[g];
        mean[c] = sum(all) / count;
        for (int g = 0; g < 4; ++g) apart[c][g] = (block.of[c][g] - splat(mean[c])) * in[g];
    }
    for (int a = 0; a < 4; ++a) {
        for (int b = a; b < 4; ++b) {
            Four all = splat(0.0f);
            for (int g = 0; g < 4; ++g) all = all + apart[a][g] * apart[b][g];
            spread[a][b] = spread[b][a] = sum(all);
        }
    }
    int widest = 0;
    for (int c = 1; c < 4; ++c) {
        if (spread[c][c] > spread[widest][widest]) widest = c;
    }
    float axis[4];
    std::memcpy(axis, spread[widest], sizeof(axis));
    for (int step = 0; step < 4; ++step) {
        Four next = splat(0.0f);
        for (int b = 0; b < 4; ++b) next = next + load(spread[b]) * splat(axis[b]);
        float to[4];
        store(to, next);
        const float largest = std::max(std::max(std::fabs(to[0]), std::fabs(to[1])), std::max(std::fabs(to[2]), std::fabs(to[3])));
        if (largest <= 1.0e-6f) break;
        store(axis, next * splat(1.0f / largest));
    }
    const float norm = sum(load(axis) * load(axis));
    float ends[2][4];
    if (norm <= 1.0e-6f) {
        std::memcpy(ends[0], mean, sizeof(mean));
        std::memcpy(ends[1], mean, sizeof(mean));
    } else {
        // (A texel outside the subset lies at 0, the mean, which is between its ends.)
        Four low = splat(0.0f), high = splat(0.0f);
        for (int g = 0; g < 4; ++g) {
            Four at = splat(0.0f);
            for (int c = 0; c < 4; ++c) at = at + apart[c][g] * splat(axis[c]);
            low = least(low, at);
            high = most(high, at);
        }
        float lows[4], highs[4];
        store(lows, low);
        store(highs, high);
        const float reach[2] = {std::min(std::min(lows[0], lows[1]), std::min(lows[2], lows[3])) / norm,
                                std::max(std::max(highs[0], highs[1]), std::max(highs[2], highs[3])) / norm};
        for (int e = 0; e < 2; ++e) {
            store(ends[e], least(most(load(mean) + load(axis) * splat(reach[e]), splat(0.0f)), splat(255.0f)));
        }
    }
    Line line = line_between(block, in, ends, form);
    for (int round = 0; round < 3 && line.error > kNearError; ++round) {
        Four aa = splat(0.0f), ab = splat(0.0f), bb = splat(0.0f);
        Four ax[4] = {splat(0.0f), splat(0.0f), splat(0.0f), splat(0.0f)}, bx[4] = {ax[0], ax[0], ax[0], ax[0]};
        for (int g = 0; g < 4; ++g) {
            const Four b = line.weight[g] * splat(1.0f / 64.0f) * in[g], a = in[g] - b;
            aa = aa + a * a;
            ab = ab + a * b;
            bb = bb + b * b;
            for (int c = 0; c < 4; ++c) {
                ax[c] = ax[c] + a * block.of[c][g];
                bx[c] = bx[c] + b * block.of[c][g];
            }
        }
        const float a2 = sum(aa), mixed = sum(ab), b2 = sum(bb), det = a2 * b2 - mixed * mixed;
        if (std::fabs(det) <= 1.0e-5f) break;
        for (int c = 0; c < 4; ++c) {
            const float a = sum(ax[c]), b = sum(bx[c]);
            ends[0][c] = std::clamp((b2 * a - mixed * b) / det, 0.0f, 255.0f);
            ends[1][c] = std::clamp((a2 * b - mixed * a) / det, 0.0f, 255.0f);
        }
        const Line next = line_between(block, in, ends, form);
        if (next.error >= line.error) break;
        const bool little = next.error > line.error * kWorthwhile;
        line = next;
        if (little) break;
    }
    best.error = static_cast<std::uint32_t>(line.error);
    for (int e = 0; e < 2; ++e) {
        float code[4];
        store(code, line.code[e]);
        for (int c = 0; c < 4; ++c) best.code[e][c] = c < 3 || form.alpha ? static_cast<std::uint32_t>(code[c]) : 0u;
        best.low[e] = static_cast<std::uint32_t>(line.low[e]);
    }
    for (std::size_t g = 0; g < 4u; ++g) {
        float index[4];
        store(index, line.index[g]);
        for (std::size_t i = 0; i < 4u; ++i) best.index[g * 4u + i] = static_cast<std::uint8_t>(index[i]);
    }
    return best;
}

struct Bits {
    std::uint64_t word[2] = {};
    std::uint32_t at = 0;
    void put(std::uint32_t value, std::uint32_t count) noexcept {
        const std::uint32_t shift = at & 63u;
        word[at >> 6u] |= static_cast<std::uint64_t>(value) << shift;
        if (shift + count > 64u) word[1] |= static_cast<std::uint64_t>(value) >> (64u - shift);
        at += count;
    }
};

// The block of a mode (its number), its fits (one a subset) and the partition.
inline void write_block(std::uint32_t mode, const Form& form, std::uint32_t partition, Fit (&fits)[2], std::uint32_t subsets,
                        std::uint8_t* out) noexcept {
    const std::uint32_t second = subsets == 2u ? kPartitions[partition] : 0u;
    const std::uint32_t anchor[2] = {0u, kAnchors[partition]};
    const std::uint32_t top = (1u << form.index_bits) - 1u;
    for (std::uint32_t s = 0; s < subsets; ++s) {
        // The anchor's index is written without its top bit, which must be 0: else the line is turned round.
        if (fits[s].index[anchor[s]] <= top >> 1u) continue;
        std::swap(fits[s].code[0], fits[s].code[1]);
        std::swap(fits[s].low[0], fits[s].low[1]);
        for (std::uint8_t& k : fits[s].index) k = static_cast<std::uint8_t>(top - k);
    }
    Bits bits;
    bits.put(1u << mode, mode + 1u);
    if (subsets == 2u) bits.put(partition, 6u);
    for (std::uint32_t c = 0; c < (form.alpha ? 4u : 3u); ++c) {
        for (std::uint32_t s = 0; s < subsets; ++s) {
            bits.put(fits[s].code[0][c], form.code_bits);
            bits.put(fits[s].code[1][c], form.code_bits);
        }
    }
    for (std::uint32_t s = 0; s < subsets; ++s) {
        bits.put(fits[s].low[0], 1u);
        if (!form.shared_low) bits.put(fits[s].low[1], 1u);
    }
    for (std::uint32_t i = 0; i < 16u; ++i) {
        const std::uint32_t s = (second >> i) & 1u;
        bits.put(fits[s].index[i], form.index_bits - (i == anchor[s] ? 1u : 0u));
    }
    std::memcpy(out, bits.word, 16u);
}

// Mode 5: a line of colours at 7 bits and one of alpha at 8, four steps each, each texel its own place on both. For a block
// whose alpha does not follow its colour. False when it comes no nearer than `best`.
inline bool try_apart(const Texels& texels, std::uint32_t& best, std::uint8_t* out) noexcept {
    constexpr Form kColour{6u, false, true, 2u};  // seven bits: six and the low one, chosen for both ends
    Texels colours = texels;
    std::uint8_t least = 255u, most = 0u;
    for (auto& t : colours) {
        least = std::min(least, t[3]);
        most = std::max(most, t[3]);
        t[3] = 255u;
    }
    Fit colour = fit_subset(block_of(colours), 0xFFFFu, kColour);
    if (colour.error >= best) return false;
    std::uint32_t ends[2] = {least, most}, error = colour.error;
    std::uint8_t index[16];
    for (std::uint32_t i = 0; i < 16u; ++i) {
        std::uint32_t nearest_error = ~0u;
        for (std::uint32_t k = 0; k < 4u; ++k) {
            const auto a = static_cast<std::int32_t>(((64u - kWeights2[k]) * ends[0] + kWeights2[k] * ends[1] + 32u) >> 6u);
            const std::int32_t d = texels[i][3] - a;
            if (static_cast<std::uint32_t>(d * d) < nearest_error) {
                nearest_error = static_cast<std::uint32_t>(d * d);
                index[i] = static_cast<std::uint8_t>(k);
            }
        }
        error += nearest_error;
    }
    if (error >= best) return false;
    best = error;
    if (colour.index[0] > 1u) {
        std::swap(colour.code[0], colour.code[1]);
        for (std::uint8_t& k : colour.index) k = static_cast<std::uint8_t>(3u - k);
    }
    if (index[0] > 1u) {
        std::swap(ends[0], ends[1]);
        for (std::uint8_t& k : index) k = static_cast<std::uint8_t>(3u - k);
    }
    Bits bits;
    bits.put(1u << 5u, 6u);
    bits.put(0u, 2u);  // no channel changes place with alpha
    for (std::uint32_t c = 0; c < 3u; ++c) {
        for (std::uint32_t e = 0; e < 2u; ++e) bits.put(colour.code[e][c] << 1u | colour.low[e], 7u);
    }
    for (const std::uint32_t end : ends) bits.put(end, 8u);
    for (std::uint32_t i = 0; i < 16u; ++i) bits.put(colour.index[i], i == 0u ? 1u : 2u);
    for (std::uint32_t i = 0; i < 16u; ++i) bits.put(index[i], i == 0u ? 1u : 2u);
    std::memcpy(out, bits.word, 16u);
    return true;
}

// The two partitions that split the block most as its two colours do: two means, begun at the darkest and brightest texels.
inline std::array<std::uint32_t, 2> partitions_of(const Block& block) noexcept {
    float light[16];
    for (std::size_t g = 0; g < 4u; ++g) {
        const Four colour = block.of[0][g] * splat(77.0f) + block.of[1][g] * splat(151.0f) + block.of[2][g] * splat(28.0f);
        store(light + g * 4u, colour * (block.of[3][g] + splat(1.0f)));
    }
    const auto dark = static_cast<std::size_t>(std::min_element(light, light + 16) - light);
    const auto bright = static_cast<std::size_t>(std::max_element(light, light + 16) - light);
    float centre[2][4];
    Four total[4];
    for (std::size_t c = 0; c < 4u; ++c) {
        float values[16];
        for (std::size_t g = 0; g < 4u; ++g) store(values + g * 4u, block.of[c][g]);
        centre[0][c] = values[dark];
        centre[1][c] = values[bright];
        total[c] = block.of[c][0] + block.of[c][1] + block.of[c][2] + block.of[c][3];
    }
    std::uint32_t second = 0u;
    for (int step = 0; step < 3; ++step) {
        const std::uint32_t before = second;
        second = 0u;
        for (std::uint32_t g = 0; g < 4u; ++g) {
            Four apart[2] = {splat(0.0f), splat(0.0f)};
            for (int k = 0; k < 2; ++k) {
                for (int c = 0; c < 4; ++c) {
                    const Four d = block.of[c][g] - splat(centre[k][c]);
                    apart[k] = apart[k] + d * d;
                }
            }
            second |= below(apart[1], apart[0]) << (g * 4u);
        }
        const int count = std::popcount(second);
        if (count == 0 || count == 16 || second == before) break;
        for (int c = 0; c < 4; ++c) {
            Four there = splat(0.0f);
            for (std::uint32_t g = 0; g < 4u; ++g) there = there + block.of[c][g] * chosen(second >> (g * 4u));
            const float of_second = sum(there);
            centre[0][c] = (sum(total[c]) - of_second) / static_cast<float>(16 - count);
            centre[1][c] = of_second / static_cast<float>(count);
        }
    }
    std::array<std::uint32_t, 2> best{};
    std::uint32_t differ[2] = {17u, 17u};
    for (std::uint32_t p = 0; p < 64u; p += 4u) {
        // The bits in which four partitions differ from it, counted side by side.
        std::uint64_t four = 0u;
        for (std::uint32_t i = 0; i < 4u; ++i) four |= static_cast<std::uint64_t>(kPartitions[p + i] ^ second) << (i * 16u);
        four -= (four >> 1u) & 0x5555555555555555ull;
        four = (four & 0x3333333333333333ull) + ((four >> 2u) & 0x3333333333333333ull);
        four = (four + (four >> 4u)) & 0x0F0F0F0F0F0F0F0Full;
        four = (four + (four >> 8u)) & 0x001F001F001F001Full;
        for (std::uint32_t i = 0; i < 4u; ++i) {
            const auto out = static_cast<std::uint32_t>(four >> (i * 16u)) & 0x1Fu;
            const std::uint32_t d = std::min(out, 16u - out);
            if (d < differ[0]) {
                best = {p + i, best[0]};
                differ[1] = differ[0];
                differ[0] = d;
            } else if (d < differ[1]) {
                best[1] = p + i;
                differ[1] = d;
            }
        }
    }
    return best;
}

}  // namespace detail

// A block's 16 texels (row by row) as 16 bytes.
inline void encode_block(const Texels& texels, std::uint8_t* out) noexcept {
    using namespace detail;
    constexpr Form kSix{7u, true, false, 4u};
    constexpr Form kOne{6u, false, true, 3u};
    constexpr Form kSeven{5u, true, false, 2u};
    const Block block = block_of(texels);
    Fit one_line[2];
    one_line[0] = fit_subset(block, 0xFFFFu, kSix);
    std::uint32_t best = one_line[0].error;
    write_block(6u, kSix, 0u, one_line, 1u, out);
    if (best <= kGoodError) return;
    bool opaque = true;
    for (const auto& t : texels) opaque = opaque && t[3] == 255u;
    if (!opaque) (void)try_apart(texels, best, out);
    const Form& form = opaque ? kOne : kSeven;
    for (const std::uint32_t partition : partitions_of(block)) {
        const std::uint32_t second = kPartitions[partition];
        Fit fits[2];
        fits[0] = fit_subset(block, ~second & 0xFFFFu, form);
        if (fits[0].error >= best) continue;
        fits[1] = fit_subset(block, second, form);
        const std::uint32_t error = fits[0].error + fits[1].error;
        if (error >= best) continue;
        best = error;
        write_block(opaque ? 1u : 7u, form, partition, fits, 2u, out);
    }
}

// Texels all but transparent (alpha up to kUnseen) beside others that are seen take those' colour, each counted by its
// alpha: theirs shows only where a filter mixes it with its neighbours', and black there would cost the block's one or two
// lines the neighbours' alpha.
inline constexpr std::uint8_t kUnseen = 8u;
inline void colour_the_unseen(Texels& texels) noexcept {
    std::uint32_t sum[3] = {}, alpha = 0u, unseen = 0u;
    for (std::uint32_t i = 0; i < 16u; ++i) unseen |= (texels[i][3] <= kUnseen ? 1u : 0u) << i;
    if (unseen == 0u) return;
    for (std::uint32_t m = ~unseen & 0xFFFFu; m != 0u; m &= m - 1u) {
        const auto i = static_cast<std::size_t>(std::countr_zero(m));
        for (std::uint32_t c = 0; c < 3u; ++c) sum[c] += static_cast<std::uint32_t>(texels[i][c]) * texels[i][3];
        alpha += texels[i][3];
    }
    if (alpha == 0u) return;
    for (std::uint32_t m = unseen; m != 0u; m &= m - 1u) {
        auto& t = texels[static_cast<std::size_t>(std::countr_zero(m))];
        for (std::uint32_t c = 0; c < 3u; ++c) t[c] = static_cast<std::uint8_t>((sum[c] + alpha / 2u) / alpha);
    }
}

// A level's RGBA8 texels as rows of blocks; a block past the level's edge repeats its last column and row. Without
// `colour_unseen` the transparent texels keep their colour (a pack may hold something else there than a colour).
inline void encode_level(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height, std::uint8_t* out,
                         bool colour_unseen = true) noexcept {
    Texels texels, before{};
    const std::uint8_t* written = nullptr;
    for (std::uint32_t by = 0; by < height; by += 4u) {
        for (std::uint32_t bx = 0; bx < width; bx += 4u, out += 16) {
            for (std::uint32_t y = 0; y < 4u; ++y) {
                const std::uint8_t* const row = rgba + static_cast<std::size_t>(std::min(by + y, height - 1u)) * width * 4u;
                if (bx + 4u <= width) {
                    std::memcpy(texels[y * 4u].data(), row + bx * 4u, 16u);
                    continue;
                }
                for (std::uint32_t x = 0; x < 4u; ++x) {
                    std::memcpy(texels[y * 4u + x].data(), row + std::min(bx + x, width - 1u) * 4u, 4u);
                }
            }
            // Flat parts: the block before it again.
            if (written != nullptr && std::memcmp(&texels, &before, sizeof(texels)) == 0) {
                std::memcpy(out, written, 16u);
                continue;
            }
            before = texels;
            if (colour_unseen) colour_the_unseen(texels);
            encode_block(texels, out);
            written = out;
        }
    }
}

}  // namespace galaxy::render::bc7
