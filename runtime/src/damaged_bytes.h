// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// For tests of what reads another program's data: good data damaged one to eight times over, in an order that is the same on
// every machine. A reader must refuse it or read it within its limits; the sanitizer builds see a read past the end.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace galaxy::tests {

class Damage {
public:
    explicit Damage(std::uint32_t seed) noexcept : state_(seed | 1u) {}

    std::uint32_t next() noexcept {
        state_ ^= state_ << 13u;
        state_ ^= state_ >> 17u;
        state_ ^= state_ << 5u;
        return state_;
    }
    // 0 to `below` - 1; 0 for 0.
    std::size_t next(std::size_t below) noexcept { return below == 0u ? 0u : next() % below; }

    std::string of(std::span<const std::string> good) {
        static constexpr unsigned char kEdges[] = {0x00, 0x01, 0x0A, 0x20, 0x22, 0x2B, 0x2D, 0x5B, 0x5C, 0x7B,
                                                   0x7D, 0x7F, 0x80, 0xBF, 0xC0, 0xED, 0xF4, 0xFF};
        std::string bytes = good[next(good.size())];
        for (std::size_t rounds = 1u + next(8u); rounds != 0u; --rounds) {
            const std::size_t at = next(bytes.size() + 1u);
            const std::size_t length = next(next(4u) == 0u ? bytes.size() - at + 1u : 9u);
            const char edge = static_cast<char>(kEdges[next(sizeof(kEdges))]);
            switch (next(7u)) {
            case 0u: if (at < bytes.size()) bytes[at] = static_cast<char>(next()); break;
            case 1u: if (at < bytes.size()) bytes[at] = edge; break;
            case 2u: bytes.insert(at, 1u + length, edge); break;
            case 3u: if (at < bytes.size()) bytes.erase(at, 1u + length); break;
            case 4u: bytes.insert(at, std::string(bytes, at, length)); break;
            case 5u: bytes.resize(at); break;
            default: {
                const std::string& other = good[next(good.size())];
                bytes = bytes.substr(0, at) + other.substr(next(other.size() + 1u));
            }
            }
        }
        return bytes;
    }

private:
    std::uint32_t state_;
};

}  // namespace galaxy::tests
