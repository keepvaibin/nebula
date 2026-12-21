// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// SHA-256 (FIPS 180-4) for what a player's answer is tied to: a mod's libraries, its permissions and its certificates
// (mods.h, mod_consent.h). Header only, so that a test that builds those files alone needs nothing more.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace galaxy {

class Sha256 {
public:
    void update(const void* data, std::size_t bytes) noexcept {
        const auto* p = static_cast<const std::uint8_t*>(data);
        length_ += bytes;
        if (held_ != 0u) {
            const std::size_t take = std::min(bytes, block_.size() - held_);
            std::memcpy(block_.data() + held_, p, take);
            held_ += take;
            p += take;
            bytes -= take;
            if (held_ < block_.size()) return;
            mix(block_.data());
            held_ = 0;
        }
        for (; bytes >= block_.size(); p += block_.size(), bytes -= block_.size()) mix(p);
        if (bytes != 0u) std::memcpy(block_.data(), p, bytes);
        held_ = bytes;
    }
    // A part and its length before it, so two lists of parts are equal only when every part is.
    void part(std::string_view bytes) noexcept {
        number(bytes.size());
        update(bytes.data(), bytes.size());
    }
    void number(std::uint64_t value) noexcept {
        std::array<std::uint8_t, 8> out{};
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = static_cast<std::uint8_t>(value >> (8u * i));
        update(out.data(), out.size());
    }
    // The digest as 64 lower-case hex digits; nothing is added after it.
    [[nodiscard]] std::string hex() noexcept {
        const std::uint64_t bits = length_ * 8u;
        const std::uint8_t one = 0x80u;
        update(&one, 1u);
        const std::array<std::uint8_t, 64> zeros{};
        update(zeros.data(), (held_ <= 56u ? 56u : 120u) - held_);
        std::array<std::uint8_t, 8> size{};
        for (std::size_t i = 0; i < size.size(); ++i) size[i] = static_cast<std::uint8_t>(bits >> (56u - 8u * i));
        update(size.data(), size.size());
        static constexpr char kDigits[] = "0123456789abcdef";
        std::string out;
        out.reserve(64u);
        for (const std::uint32_t word : state_) {
            for (int shift = 28; shift >= 0; shift -= 4) out.push_back(kDigits[(word >> shift) & 15u]);
        }
        return out;
    }

private:
    void mix(const std::uint8_t* p) noexcept {
        static constexpr std::array<std::uint32_t, 64> k = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
            0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
            0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
            0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
            0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
        };
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16u; ++i) {
            w[i] = std::uint32_t{p[4u * i]} << 24u | std::uint32_t{p[4u * i + 1u]} << 16u | std::uint32_t{p[4u * i + 2u]} << 8u | p[4u * i + 3u];
        }
        for (std::size_t i = 16; i < w.size(); ++i) {
            const std::uint32_t a = std::rotr(w[i - 15u], 7) ^ std::rotr(w[i - 15u], 18) ^ (w[i - 15u] >> 3u);
            const std::uint32_t b = std::rotr(w[i - 2u], 17) ^ std::rotr(w[i - 2u], 19) ^ (w[i - 2u] >> 10u);
            w[i] = w[i - 16u] + a + w[i - 7u] + b;
        }
        std::array<std::uint32_t, 8> s = state_;
        for (std::size_t i = 0; i < w.size(); ++i) {
            const std::uint32_t t1 = s[7] + (std::rotr(s[4], 6) ^ std::rotr(s[4], 11) ^ std::rotr(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
            const std::uint32_t t2 = (std::rotr(s[0], 2) ^ std::rotr(s[0], 13) ^ std::rotr(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            s = {t1 + t2, s[0], s[1], s[2], s[3] + t1, s[4], s[5], s[6]};
        }
        for (std::size_t i = 0; i < s.size(); ++i) state_[i] += s[i];
    }

    std::array<std::uint32_t, 8> state_{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    std::array<std::uint8_t, 64> block_{};
    std::size_t held_ = 0;
    std::uint64_t length_ = 0;
};

}  // namespace galaxy
