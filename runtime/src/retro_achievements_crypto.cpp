// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "retro_achievements_crypto.h"

#include <algorithm>
#include <cstring>

namespace galaxy::retro {
namespace {

std::uint32_t le32(const std::uint8_t* p) {
    return std::uint32_t{p[0]} | (std::uint32_t{p[1]} << 8) | (std::uint32_t{p[2]} << 16) | (std::uint32_t{p[3]} << 24);
}

std::uint32_t turn(std::uint32_t v, int by) { return (v << by) | (v >> (32 - by)); }

void quarter(std::uint32_t& a, std::uint32_t& b, std::uint32_t& c, std::uint32_t& d) {
    a += b; d = turn(d ^ a, 16);
    c += d; b = turn(b ^ c, 12);
    a += b; d = turn(d ^ a, 8);
    c += d; b = turn(b ^ c, 7);
}

void block(const Key& key, std::uint32_t counter, const Nonce& nonce, std::uint8_t (&out)[64]) {
    std::uint32_t start[16] = {0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u};
    for (int i = 0; i < 8; ++i) start[4 + i] = le32(key.data() + 4 * i);
    start[12] = counter;
    for (int i = 0; i < 3; ++i) start[13 + i] = le32(nonce.data() + 4 * i);
    std::uint32_t x[16];
    std::memcpy(x, start, sizeof(x));
    for (int i = 0; i < 10; ++i) {
        quarter(x[0], x[4], x[8], x[12]);
        quarter(x[1], x[5], x[9], x[13]);
        quarter(x[2], x[6], x[10], x[14]);
        quarter(x[3], x[7], x[11], x[15]);
        quarter(x[0], x[5], x[10], x[15]);
        quarter(x[1], x[6], x[11], x[12]);
        quarter(x[2], x[7], x[8], x[13]);
        quarter(x[3], x[4], x[9], x[14]);
    }
    for (int i = 0; i < 16; ++i) {
        const std::uint32_t v = x[i] + start[i];
        for (int b = 0; b < 4; ++b) out[4 * i + b] = static_cast<std::uint8_t>(v >> (8 * b));
    }
}

std::string stream(const Key& key, const Nonce& nonce, std::string_view in) {
    std::string out(in);
    std::uint8_t pad[64];
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (i % 64u == 0u) block(key, static_cast<std::uint32_t>(1u + i / 64u), nonce, pad);
        out[i] = static_cast<char>(static_cast<std::uint8_t>(out[i]) ^ pad[i % 64u]);
    }
    return out;
}

// Poly1305 in five 26-bit limbs, over `message` whose length is a multiple of 16 (the AEAD pads it so).
std::array<std::uint8_t, 16> poly1305(const std::uint8_t* key, const std::string& message) {
    const std::uint32_t r0 = le32(key) & 0x3ffffffu;
    const std::uint32_t r1 = (le32(key + 3) >> 2) & 0x3ffff03u;
    const std::uint32_t r2 = (le32(key + 6) >> 4) & 0x3ffc0ffu;
    const std::uint32_t r3 = (le32(key + 9) >> 6) & 0x3f03fffu;
    const std::uint32_t r4 = (le32(key + 12) >> 8) & 0x00fffffu;
    std::uint32_t h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0;
    for (std::size_t at = 0; at + 16u <= message.size(); at += 16u) {
        const auto* m = reinterpret_cast<const std::uint8_t*>(message.data()) + at;
        h0 += le32(m) & 0x3ffffffu;
        h1 += (le32(m + 3) >> 2) & 0x3ffffffu;
        h2 += (le32(m + 6) >> 4) & 0x3ffffffu;
        h3 += (le32(m + 9) >> 6) & 0x3ffffffu;
        h4 += (le32(m + 12) >> 8) | (1u << 24);
        using u64 = std::uint64_t;
        u64 d0 = u64{h0} * r0 + u64{h1} * (5u * r4) + u64{h2} * (5u * r3) + u64{h3} * (5u * r2) + u64{h4} * (5u * r1);
        u64 d1 = u64{h0} * r1 + u64{h1} * r0 + u64{h2} * (5u * r4) + u64{h3} * (5u * r3) + u64{h4} * (5u * r2);
        u64 d2 = u64{h0} * r2 + u64{h1} * r1 + u64{h2} * r0 + u64{h3} * (5u * r4) + u64{h4} * (5u * r3);
        u64 d3 = u64{h0} * r3 + u64{h1} * r2 + u64{h2} * r1 + u64{h3} * r0 + u64{h4} * (5u * r4);
        u64 d4 = u64{h0} * r4 + u64{h1} * r3 + u64{h2} * r2 + u64{h3} * r1 + u64{h4} * r0;
        u64 c = d0 >> 26; h0 = static_cast<std::uint32_t>(d0) & 0x3ffffffu;
        d1 += c; c = d1 >> 26; h1 = static_cast<std::uint32_t>(d1) & 0x3ffffffu;
        d2 += c; c = d2 >> 26; h2 = static_cast<std::uint32_t>(d2) & 0x3ffffffu;
        d3 += c; c = d3 >> 26; h3 = static_cast<std::uint32_t>(d3) & 0x3ffffffu;
        d4 += c; c = d4 >> 26; h4 = static_cast<std::uint32_t>(d4) & 0x3ffffffu;
        h0 += static_cast<std::uint32_t>(c) * 5u;
        h1 += h0 >> 26; h0 &= 0x3ffffffu;
    }
    std::uint32_t c = h1 >> 26; h1 &= 0x3ffffffu;
    h2 += c; c = h2 >> 26; h2 &= 0x3ffffffu;
    h3 += c; c = h3 >> 26; h3 &= 0x3ffffffu;
    h4 += c; c = h4 >> 26; h4 &= 0x3ffffffu;
    h0 += c * 5u; c = h0 >> 26; h0 &= 0x3ffffffu;
    h1 += c;
    std::uint32_t g0 = h0 + 5u; c = g0 >> 26; g0 &= 0x3ffffffu;
    std::uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffffu;
    std::uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffffu;
    std::uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffffu;
    const std::uint32_t g4 = h4 + c - (1u << 26);
    const std::uint32_t take = (g4 >> 31) - 1u;  // all ones when h >= p
    h0 = (h0 & ~take) | (g0 & take);
    h1 = (h1 & ~take) | (g1 & take);
    h2 = (h2 & ~take) | (g2 & take);
    h3 = (h3 & ~take) | (g3 & take);
    h4 = (h4 & ~take) | (g4 & take);
    const std::uint32_t words[4] = {h0 | (h1 << 26), (h1 >> 6) | (h2 << 20), (h2 >> 12) | (h3 << 14), (h3 >> 18) | (h4 << 8)};
    std::array<std::uint8_t, 16> tag{};
    std::uint64_t carry = 0;
    for (int i = 0; i < 4; ++i) {
        carry += std::uint64_t{words[i]} + le32(key + 16 + 4 * i);
        for (int b = 0; b < 4; ++b) tag[4 * i + b] = static_cast<std::uint8_t>(carry >> (8 * b));
        carry >>= 32;
    }
    return tag;
}

std::array<std::uint8_t, 16> tag_of(const Key& key, const Nonce& nonce, std::span<const std::uint8_t> aad,
                                    std::string_view cipher) {
    std::uint8_t first[64];
    block(key, 0u, nonce, first);
    std::string message(aad.begin(), aad.end());
    message.resize((message.size() + 15u) / 16u * 16u, '\0');
    message += cipher;
    message.resize((message.size() + 15u) / 16u * 16u, '\0');
    for (const std::uint64_t length : {std::uint64_t{aad.size()}, std::uint64_t{cipher.size()}}) {
        for (int b = 0; b < 8; ++b) message += static_cast<char>(length >> (8 * b));
    }
    return poly1305(first, message);
}

}  // namespace

std::string seal(const Key& key, const Nonce& nonce, std::span<const std::uint8_t> aad, std::string_view plain) {
    std::string out = stream(key, nonce, plain);
    const auto tag = tag_of(key, nonce, aad, out);
    out.append(reinterpret_cast<const char*>(tag.data()), tag.size());
    return out;
}

std::optional<std::string> open(const Key& key, const Nonce& nonce, std::span<const std::uint8_t> aad,
                                std::string_view sealed) {
    if (sealed.size() < 16u) return std::nullopt;
    const std::string_view cipher = sealed.substr(0, sealed.size() - 16u);
    const auto tag = tag_of(key, nonce, aad, cipher);
    std::uint8_t differ = 0;
    for (std::size_t i = 0; i < 16u; ++i) differ |= tag[i] ^ static_cast<std::uint8_t>(sealed[cipher.size() + i]);
    if (differ != 0) return std::nullopt;
    return stream(key, nonce, cipher);
}

void wipe(std::string& secret) {
    volatile char* at = secret.data();
    for (std::size_t i = 0; i < secret.capacity() && i < secret.size(); ++i) at[i] = 0;
    secret.clear();
}

}  // namespace galaxy::retro
