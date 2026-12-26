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

namespace galaxy::render::bc7 {

using Texels = std::array<std::array<std::uint8_t, 4>, 16>;

namespace detail {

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
inline constexpr std::uint8_t kWeights3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
inline constexpr std::uint8_t kWeights4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

// The index whose weight is nearest each weight of 64ths.
template <std::size_t N>
constexpr std::array<std::uint8_t, 65> nearest(const std::uint8_t (&weights)[N]) {
    std::array<std::uint8_t, 65> out{};
    for (int w = 0; w <= 64; ++w) {
        int best = 0;
        for (int i = 1; i < static_cast<int>(N); ++i) {
            const int at = weights[i] - w, was = weights[best] - w;
            if (at * at < was * was) best = i;
        }
        out[static_cast<std::size_t>(w)] = static_cast<std::uint8_t>(best);
    }
    return out;
}
inline constexpr auto kNearest2 = nearest(kWeights2);
inline constexpr auto kNearest3 = nearest(kWeights3);
inline constexpr auto kNearest4 = nearest(kWeights4);

inline std::uint32_t widen(std::uint32_t code, std::uint32_t low, const Form& form) noexcept {
    const std::uint32_t bits = form.code_bits + 1u;
    const std::uint32_t v = (code << 1u | low) << (8u - bits);
    return v | (v >> bits);
}

// The code nearest `value` (0 to 255) beside the low bit.
inline std::uint32_t code_of(float value, std::uint32_t low, const Form& form) noexcept {
    const std::uint32_t top = (1u << form.code_bits) - 1u;
    const float full = static_cast<float>(top * 2u + 1u);
    const float at = (value * full / 255.0f - static_cast<float>(low)) * 0.5f + 0.5f;
    return at <= 0.0f ? 0u : std::min(static_cast<std::uint32_t>(at), top);
}

// The texels of `members` between two endpoints: codes, indices and the error, kept when it is the least so far.
inline void try_ends(const Texels& texels, std::uint32_t members, const float (&ends)[2][4], const Form& form, Fit& best) noexcept {
    const std::uint32_t channels = form.alpha ? 4u : 3u;
    Fit fit;
    std::int32_t wide[2][4];
    float miss[2][2] = {};
    std::uint32_t codes[2][2][4] = {};
    for (std::uint32_t e = 0; e < 2u; ++e) {
        for (std::uint32_t low = 0; low < 2u; ++low) {
            for (std::uint32_t c = 0; c < channels; ++c) {
                codes[e][low][c] = code_of(ends[e][c], low, form);
                const float d = static_cast<float>(widen(codes[e][low][c], low, form)) - ends[e][c];
                miss[e][low] += d * d;
            }
        }
    }
    if (form.shared_low) {
        fit.low[0] = fit.low[1] = miss[0][1] + miss[1][1] < miss[0][0] + miss[1][0] ? 1u : 0u;
    } else {
        for (std::uint32_t e = 0; e < 2u; ++e) fit.low[e] = miss[e][1] < miss[e][0] ? 1u : 0u;
    }
    for (std::uint32_t e = 0; e < 2u; ++e) {
        for (std::uint32_t c = 0; c < 4u; ++c) {
            fit.code[e][c] = c < channels ? codes[e][fit.low[e]][c] : 0u;
            wide[e][c] = c < channels ? static_cast<std::int32_t>(widen(fit.code[e][c], fit.low[e], form)) : 255;
        }
    }
    const std::uint8_t* const weights = form.index_bits == 2u ? kWeights2 : form.index_bits == 3u ? kWeights3 : kWeights4;
    const std::uint8_t* const index_at = form.index_bits == 2u ? kNearest2.data() : form.index_bits == 3u ? kNearest3.data() : kNearest4.data();
    std::int32_t palette[16][4];
    for (std::uint32_t k = 0; k < (1u << form.index_bits); ++k) {
        for (std::uint32_t c = 0; c < 4u; ++c) {
            palette[k][c] = ((64 - weights[k]) * wide[0][c] + weights[k] * wide[1][c] + 32) >> 6;
        }
    }
    std::int32_t along[4];
    std::int32_t length = 0;
    for (std::uint32_t c = 0; c < 4u; ++c) {
        along[c] = wide[1][c] - wide[0][c];
        length += along[c] * along[c];
    }
    const float scale = length == 0 ? 0.0f : 64.0f / static_cast<float>(length);
    fit.error = 0u;
    for (std::uint32_t m = members; m != 0u; m &= m - 1u) {
        const auto i = static_cast<std::uint32_t>(std::countr_zero(m));
        std::int32_t dot = 0;
        for (std::uint32_t c = 0; c < 4u; ++c) dot += (texels[i][c] - wide[0][c]) * along[c];
        const float w = static_cast<float>(dot) * scale;
        const std::uint8_t k = index_at[w <= 0.0f ? 0u : w >= 64.0f ? 64u : static_cast<std::uint32_t>(w + 0.5f)];
        fit.index[i] = k;
        for (std::uint32_t c = 0; c < 4u; ++c) {
            const std::int32_t d = texels[i][c] - palette[k][c];
            fit.error += static_cast<std::uint32_t>(d * d);
        }
    }
    if (fit.error < best.error) best = fit;
}

// A subset's fit: from the texels' ends along their main axis, then endpoints (least squares) and indices in turn.
inline Fit fit_subset(const Texels& texels, std::uint32_t members, const Form& form) noexcept {
    Fit best;
    if (members == 0u) {
        best.error = 0u;
        return best;
    }
    const std::uint32_t channels = form.alpha ? 4u : 3u;
    float mean[4] = {};
    float least[4] = {255.0f, 255.0f, 255.0f, 255.0f}, most[4] = {};
    for (std::uint32_t m = members; m != 0u; m &= m - 1u) {
        const auto& t = texels[static_cast<std::size_t>(std::countr_zero(m))];
        for (std::uint32_t c = 0; c < 4u; ++c) {
            const auto v = static_cast<float>(t[c]);
            mean[c] += v;
            least[c] = std::min(least[c], v);
            most[c] = std::max(most[c], v);
        }
    }
    const float count = static_cast<float>(std::popcount(members));
    float spread[4][4] = {};
    for (float& v : mean) v /= count;
    for (std::uint32_t m = members; m != 0u; m &= m - 1u) {
        const auto& t = texels[static_cast<std::size_t>(std::countr_zero(m))];
        float d[4];
        for (std::uint32_t c = 0; c < 4u; ++c) d[c] = c < channels ? static_cast<float>(t[c]) - mean[c] : 0.0f;
        for (std::uint32_t a = 0; a < 4u; ++a) {
            for (std::uint32_t b = 0; b < 4u; ++b) spread[a][b] += d[a] * d[b];
        }
    }
    std::uint32_t widest = 0u;
    for (std::uint32_t c = 1; c < channels; ++c) {
        if (spread[c][c] > spread[widest][widest]) widest = c;
    }
    float axis[4];
    for (std::uint32_t c = 0; c < 4u; ++c) axis[c] = spread[widest][c];
    for (int step = 0; step < 4; ++step) {
        float next[4] = {};
        float largest = 0.0f;
        for (std::uint32_t a = 0; a < 4u; ++a) {
            for (std::uint32_t b = 0; b < 4u; ++b) next[a] += spread[a][b] * axis[b];
            largest = std::max(largest, std::fabs(next[a]));
        }
        if (largest <= 1.0e-6f) break;
        for (std::uint32_t c = 0; c < 4u; ++c) axis[c] = next[c] / largest;
    }
    float norm = 0.0f;
    for (const float v : axis) norm += v * v;
    float ends[2][4];
    if (norm <= 1.0e-6f) {
        for (std::uint32_t c = 0; c < 4u; ++c) ends[0][c] = ends[1][c] = mean[c];
    } else {
        float low = 0.0f, high = 0.0f;
        for (std::uint32_t m = members; m != 0u; m &= m - 1u) {
            const auto& t = texels[static_cast<std::size_t>(std::countr_zero(m))];
            float at = 0.0f;
            for (std::uint32_t c = 0; c < channels; ++c) at += (static_cast<float>(t[c]) - mean[c]) * axis[c];
            low = std::min(low, at);
            high = std::max(high, at);
        }
        for (std::uint32_t c = 0; c < 4u; ++c) {
            ends[0][c] = std::clamp(mean[c] + axis[c] * low / norm, 0.0f, 255.0f);
            ends[1][c] = std::clamp(mean[c] + axis[c] * high / norm, 0.0f, 255.0f);
        }
    }
    const std::uint8_t* const weights = form.index_bits == 2u ? kWeights2 : form.index_bits == 3u ? kWeights3 : kWeights4;
    for (int round = 0;; ++round) {
        const std::uint32_t before = best.error;
        try_ends(texels, members, ends, form, best);
        if (round == 3 || best.error == 0u || best.error >= before) break;
        float aa = 0.0f, ab = 0.0f, bb = 0.0f, ax[4] = {}, bx[4] = {};
        for (std::uint32_t m = members; m != 0u; m &= m - 1u) {
            const auto i = static_cast<std::uint32_t>(std::countr_zero(m));
            const float w = static_cast<float>(weights[best.index[i]]) / 64.0f;
            aa += (1.0f - w) * (1.0f - w);
            ab += w * (1.0f - w);
            bb += w * w;
            for (std::uint32_t c = 0; c < 4u; ++c) {
                ax[c] += (1.0f - w) * static_cast<float>(texels[i][c]);
                bx[c] += w * static_cast<float>(texels[i][c]);
            }
        }
        const float det = aa * bb - ab * ab;
        if (std::fabs(det) <= 1.0e-5f) break;
        for (std::uint32_t c = 0; c < 4u; ++c) {
            ends[0][c] = std::clamp((bb * ax[c] - ab * bx[c]) / det, 0.0f, 255.0f);
            ends[1][c] = std::clamp((aa * bx[c] - ab * ax[c]) / det, 0.0f, 255.0f);
        }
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
    Fit colour = fit_subset(colours, 0xFFFFu, kColour);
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
inline std::array<std::uint32_t, 2> partitions_of(const Texels& texels) noexcept {
    const auto light = [&](std::uint32_t i) {
        return (texels[i][0] * 77 + texels[i][1] * 151 + texels[i][2] * 28) * (texels[i][3] + 1);
    };
    std::uint32_t dark = 0u, bright = 0u;
    for (std::uint32_t i = 1; i < 16u; ++i) {
        if (light(i) < light(dark)) dark = i;
        if (light(i) > light(bright)) bright = i;
    }
    float centre[2][4];
    for (std::uint32_t c = 0; c < 4u; ++c) {
        centre[0][c] = texels[dark][c];
        centre[1][c] = texels[bright][c];
    }
    std::uint32_t second = 0u;
    for (int step = 0; step < 3; ++step) {
        second = 0u;
        float sum[2][4] = {};
        for (std::uint32_t i = 0; i < 16u; ++i) {
            float apart[2] = {};
            for (std::uint32_t k = 0; k < 2u; ++k) {
                for (std::uint32_t c = 0; c < 4u; ++c) {
                    const float d = static_cast<float>(texels[i][c]) - centre[k][c];
                    apart[k] += d * d;
                }
            }
            const std::uint32_t side = apart[1] < apart[0] ? 1u : 0u;
            second |= side << i;
            for (std::uint32_t c = 0; c < 4u; ++c) sum[side][c] += texels[i][c];
        }
        const int count = std::popcount(second);
        if (count == 0 || count == 16) break;
        for (std::uint32_t c = 0; c < 4u; ++c) {
            centre[0][c] = sum[0][c] / static_cast<float>(16 - count);
            centre[1][c] = sum[1][c] / static_cast<float>(count);
        }
    }
    std::array<std::uint32_t, 2> best{};
    int differ[2] = {17, 17};
    for (std::uint32_t p = 0; p < 64u; ++p) {
        const int out = std::popcount(static_cast<std::uint32_t>(kPartitions[p]) ^ second);
        const int d = std::min(out, 16 - out);
        if (d < differ[0]) {
            best = {p, best[0]};
            differ[1] = differ[0];
            differ[0] = d;
        } else if (d < differ[1]) {
            best[1] = p;
            differ[1] = d;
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
    Fit whole[2];
    whole[0] = fit_subset(texels, 0xFFFFu, kSix);
    std::uint32_t best = whole[0].error;
    write_block(6u, kSix, 0u, whole, 1u, out);
    if (best <= kGoodError) return;
    bool opaque = true;
    for (const auto& t : texels) opaque = opaque && t[3] == 255u;
    if (!opaque) (void)try_apart(texels, best, out);
    const Form& form = opaque ? kOne : kSeven;
    for (const std::uint32_t partition : partitions_of(texels)) {
        const std::uint32_t second = kPartitions[partition];
        Fit fits[2];
        fits[0] = fit_subset(texels, ~second & 0xFFFFu, form);
        if (fits[0].error >= best) continue;
        fits[1] = fit_subset(texels, second, form);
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
    for (std::uint32_t i = 0; i < 16u; ++i) {
        if (texels[i][3] <= kUnseen) {
            unseen |= 1u << i;
            continue;
        }
        for (std::uint32_t c = 0; c < 3u; ++c) sum[c] += static_cast<std::uint32_t>(texels[i][c]) * texels[i][3];
        alpha += texels[i][3];
    }
    if (unseen == 0u || alpha == 0u) return;
    for (std::uint32_t m = unseen; m != 0u; m &= m - 1u) {
        auto& t = texels[static_cast<std::size_t>(std::countr_zero(m))];
        for (std::uint32_t c = 0; c < 3u; ++c) t[c] = static_cast<std::uint8_t>((sum[c] + alpha / 2u) / alpha);
    }
}

// A level's RGBA8 texels as rows of blocks; a block past the level's edge repeats its last column and row.
inline void encode_level(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height, std::uint8_t* out) noexcept {
    Texels texels;
    for (std::uint32_t by = 0; by < height; by += 4u) {
        for (std::uint32_t bx = 0; bx < width; bx += 4u, out += 16) {
            for (std::uint32_t i = 0; i < 16u; ++i) {
                const std::uint32_t x = std::min(bx + (i & 3u), width - 1u);
                const std::uint32_t y = std::min(by + (i >> 2u), height - 1u);
                std::memcpy(texels[i].data(), rgba + (static_cast<std::size_t>(y) * width + x) * 4u, 4u);
            }
            colour_the_unseen(texels);
            encode_block(texels, out);
        }
    }
}

}  // namespace galaxy::render::bc7
