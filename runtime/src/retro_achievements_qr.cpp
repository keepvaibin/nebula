// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Written from the QR Code symbology's published description (ISO/IEC 18004).
#include "retro_achievements_qr.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace galaxy::retro {
namespace {

struct Version {
    int data;    // data codewords
    int blocks;  // of equal size at these versions
    int check;   // error correction codewords a block
};
constexpr std::array<Version, 6> kVersions{{{16, 1, 10}, {28, 1, 16}, {44, 1, 26}, {64, 2, 18}, {86, 2, 24}, {108, 4, 16}}};

// GF(256) of x^8 + x^4 + x^3 + x^2 + 1.
std::uint8_t times(std::uint8_t a, std::uint8_t b) {
    int product = 0;
    for (int i = 7; i >= 0; --i) {
        product = (product << 1) ^ ((product >> 7) * 0x11d);
        product ^= ((b >> i) & 1) * a;
    }
    return static_cast<std::uint8_t>(product);
}

std::vector<std::uint8_t> remainder(const std::uint8_t* data, int length, int degree) {
    std::vector<std::uint8_t> generator(static_cast<std::size_t>(degree), 0);
    generator.back() = 1;
    std::uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
        for (int j = 0; j < degree; ++j) {
            generator[j] = times(generator[j], root);
            if (j + 1 < degree) generator[j] ^= generator[j + 1];
        }
        root = times(root, 2);
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(degree), 0);
    for (int i = 0; i < length; ++i) {
        const std::uint8_t factor = data[i] ^ out.front();
        out.erase(out.begin());
        out.push_back(0);
        for (int j = 0; j < degree; ++j) out[j] ^= times(generator[j], factor);
    }
    return out;
}

struct Grid {
    int size;
    std::vector<std::uint8_t> dark;
    std::vector<std::uint8_t> fixed;
    explicit Grid(int n) : size(n), dark(static_cast<std::size_t>(n * n)), fixed(static_cast<std::size_t>(n * n)) {}
    void put(int x, int y, bool value) {
        if (x < 0 || y < 0 || x >= size || y >= size) return;
        dark[static_cast<std::size_t>(y * size + x)] = value ? 1 : 0;
        fixed[static_cast<std::size_t>(y * size + x)] = 1;
    }
};

// The format's 15 bits: level M (00) and the mask, a BCH code, masked with 0x5412.
void format_bits(Grid& grid, int mask) {
    int rest = mask;
    for (int i = 0; i < 10; ++i) rest = (rest << 1) ^ ((rest >> 9) * 0x537);
    const int bits = ((mask << 10) | rest) ^ 0x5412;
    const auto bit = [bits](int i) { return ((bits >> i) & 1) != 0; };
    const int n = grid.size;
    for (int i = 0; i <= 5; ++i) grid.put(8, i, bit(i));
    grid.put(8, 7, bit(6));
    grid.put(8, 8, bit(7));
    grid.put(7, 8, bit(8));
    for (int i = 9; i < 15; ++i) grid.put(14 - i, 8, bit(i));
    for (int i = 0; i < 8; ++i) grid.put(n - 1 - i, 8, bit(i));
    for (int i = 8; i < 15; ++i) grid.put(8, n - 15 + i, bit(i));
    grid.put(8, n - 8, true);
}

int penalty(const Grid& grid) {
    const int n = grid.size;
    const auto at = [&](int x, int y, bool across) { return grid.dark[static_cast<std::size_t>(across ? y * n + x : x * n + y)]; };
    int score = 0;
    int dark = 0;
    for (const bool across : {true, false}) {
        for (int y = 0; y < n; ++y) {
            int run = 0;
            unsigned window = 0;
            for (int x = 0; x < n; ++x) {
                const int value = at(x, y, across);
                run = x != 0 && value == at(x - 1, y, across) ? run + 1 : 1;
                if (run == 5) score += 3;
                if (run > 5) score += 1;
                window = ((window << 1) | static_cast<unsigned>(value)) & 0x7ffu;
                if (x >= 10 && (window == 0x5d0u || window == 0x05du)) score += 40;  // 1011101 with four light beside it
            }
        }
    }
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const int value = grid.dark[static_cast<std::size_t>(y * n + x)];
            dark += value;
            if (x + 1 < n && y + 1 < n && value == grid.dark[static_cast<std::size_t>(y * n + x + 1)] &&
                value == grid.dark[static_cast<std::size_t>((y + 1) * n + x)] &&
                value == grid.dark[static_cast<std::size_t>((y + 1) * n + x + 1)]) {
                score += 3;
            }
        }
    }
    return score + 10 * (std::abs(dark * 20 - n * n * 10) / (n * n));
}

}  // namespace

QrCode make_qr(std::string_view text) {
    int version = 0;
    for (int v = 1; v <= 6 && version == 0; ++v) {
        if (static_cast<int>(text.size()) <= kVersions[v - 1].data - 2) version = v;
    }
    if (version == 0 || text.empty()) return {};
    const Version& info = kVersions[version - 1];

    std::vector<std::uint8_t> data;
    unsigned held = 0;
    int bits = 0;
    const auto push = [&](unsigned value, int count) {
        for (int i = count - 1; i >= 0; --i) {
            held = (held << 1) | ((value >> i) & 1u);
            if (++bits % 8 == 0) data.push_back(static_cast<std::uint8_t>(held));
        }
    };
    push(4u, 4);  // byte mode
    push(static_cast<unsigned>(text.size()), 8);
    for (const char c : text) push(static_cast<std::uint8_t>(c), 8);
    push(0u, 4);  // the end; the capacity above leaves room for it and fills the last byte
    for (std::uint8_t pad = 0xec; static_cast<int>(data.size()) < info.data; pad ^= 0xec ^ 0x11) data.push_back(pad);

    const int each = info.data / info.blocks;
    std::vector<std::vector<std::uint8_t>> checks;
    for (int b = 0; b < info.blocks; ++b) checks.push_back(remainder(data.data() + b * each, each, info.check));
    std::vector<std::uint8_t> words;
    for (int i = 0; i < each; ++i) {
        for (int b = 0; b < info.blocks; ++b) words.push_back(data[static_cast<std::size_t>(b * each + i)]);
    }
    for (int i = 0; i < info.check; ++i) {
        for (int b = 0; b < info.blocks; ++b) words.push_back(checks[b][i]);
    }

    const int n = 17 + 4 * version;
    Grid grid(n);
    for (int i = 0; i < n; ++i) {
        grid.put(6, i, i % 2 == 0);
        grid.put(i, 6, i % 2 == 0);
    }
    for (const auto& [cx, cy] : {std::pair{3, 3}, std::pair{n - 4, 3}, std::pair{3, n - 4}}) {
        for (int dy = -4; dy <= 4; ++dy) {
            for (int dx = -4; dx <= 4; ++dx) {
                const int ring = std::max(std::abs(dx), std::abs(dy));
                grid.put(cx + dx, cy + dy, ring != 2 && ring != 4);
            }
        }
    }
    if (version > 1) {
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) grid.put(n - 7 + dx, n - 7 + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
        }
    }
    format_bits(grid, 0);  // reserves its places

    std::size_t next = 0;
    for (int right = n - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int step = 0; step < n; ++step) {
            const bool up = ((right + 1) & 2) == 0;
            const int y = up ? n - 1 - step : step;
            for (const int x : {right, right - 1}) {
                const std::size_t index = static_cast<std::size_t>(y * n + x);
                if (grid.fixed[index] != 0 || next >= words.size() * 8u) continue;
                grid.dark[index] = (words[next / 8u] >> (7u - next % 8u)) & 1u;
                ++next;
            }
        }
    }

    Grid best = grid;
    int best_score = -1;
    for (int mask = 0; mask < 8; ++mask) {
        Grid tried = grid;
        for (int y = 0; y < n; ++y) {
            for (int x = 0; x < n; ++x) {
                const std::size_t index = static_cast<std::size_t>(y * n + x);
                if (tried.fixed[index] != 0) continue;
                const int rules[8] = {(x + y) % 2, y % 2, x % 3, (x + y) % 3, (x / 3 + y / 2) % 2,
                                      x * y % 2 + x * y % 3, (x * y % 2 + x * y % 3) % 2, ((x + y) % 2 + x * y % 3) % 2};
                if (rules[mask] == 0) tried.dark[index] ^= 1;
            }
        }
        format_bits(tried, mask);
        const int score = penalty(tried);
        if (best_score < 0 || score < best_score) {
            best_score = score;
            best = std::move(tried);
        }
    }
    return {n, std::move(best.dark)};
}

}  // namespace galaxy::retro
