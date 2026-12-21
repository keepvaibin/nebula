// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The colour filter for players who see colours differently (settings access.colour_filter): what a player's eyes cannot
// tell apart is moved into what they can. A colour as the player sees it is taken from the colour itself (in linear
// light, Machado, Oliveira and Fernandes, "A Physiologically-based Model for Simulation of Color Vision Deficiency",
// 2009, severity 1), and the part lost is given to the channels that still carry it (Fidaner, Lin and Ozguven,
// "Analysis of Color Blindness", 2005). Both steps are linear, so a filter is one matrix a colour is multiplied by; greys
// stay as they are. The last write to the window does it (post_process.hlsl ColourAssist, the same numbers).
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace galaxy::render {

using ColourMatrix = std::array<std::array<double, 3>, 3>;

enum class ColourVision : std::uint32_t { Off = 0, Protanopia = 1, Deuteranopia = 2, Tritanopia = 3 };

// Linear RGB as a player with the deficiency sees it.
inline constexpr std::array<ColourMatrix, 4> kColourSeen = {{
    {{{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}}},
    {{{0.152286, 1.052583, -0.204868}, {0.114503, 0.786281, 0.099216}, {-0.003882, -0.048116, 1.051998}}},
    {{{0.367322, 0.860646, -0.227968}, {0.280085, 0.672501, 0.047413}, {-0.011820, 0.042940, 0.968881}}},
    {{{1.255528, -0.076749, -0.178779}, {-0.078411, 0.930809, 0.147602}, {0.004733, 0.691367, 0.303900}}},
}};
// Where the lost part goes: red and green's into green and blue; blue's into red and green.
inline constexpr std::array<ColourMatrix, 4> kColourMoved = {{
    {{{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}}},
    {{{0.0, 0.0, 0.0}, {0.7, 1.0, 0.0}, {0.7, 0.0, 1.0}}},
    {{{0.0, 0.0, 0.0}, {0.7, 1.0, 0.0}, {0.7, 0.0, 1.0}}},
    {{{1.0, 0.0, 0.7}, {0.0, 1.0, 0.7}, {0.0, 0.0, 0.0}}},
}};

// The filter at full strength: the colour and what its lost part moves to. Each row sums to 1.
constexpr ColourMatrix colour_assist_matrix(ColourVision vision) noexcept {
    const std::size_t v = static_cast<std::size_t>(vision);
    ColourMatrix out{};
    for (std::size_t row = 0; row < 3u; ++row) {
        double sum = 0.0;
        for (std::size_t col = 0; col < 3u; ++col) {
            double moved = 0.0;
            for (std::size_t k = 0; k < 3u; ++k) {
                moved += kColourMoved[v][row][k] * ((k == col ? 1.0 : 0.0) - kColourSeen[v][k][col]);
            }
            out[row][col] = (row == col ? 1.0 : 0.0) + moved;
            sum += out[row][col];
        }
        out[row][row] += 1.0 - sum;  // the published matrices are rounded to six places
    }
    return out;
}

// `rgb` (the picture's values, gamma 2.2, above 1 in HDR) through the filter at `strength` 0 to 1: post_process.hlsl's twin.
inline std::array<float, 3> colour_assist(const std::array<float, 3>& rgb, ColourVision vision, float strength) noexcept {
    if (vision == ColourVision::Off || strength <= 0.0f) return rgb;
    const ColourMatrix m = colour_assist_matrix(vision);
    std::array<double, 3> light{};
    for (std::size_t i = 0; i < 3u; ++i) light[i] = std::pow(std::max(static_cast<double>(rgb[i]), 0.0), 2.2);
    std::array<float, 3> out{};
    for (std::size_t i = 0; i < 3u; ++i) {
        const double moved = m[i][0] * light[0] + m[i][1] * light[1] + m[i][2] * light[2];
        const double mixed = light[i] + (moved - light[i]) * static_cast<double>(strength);
        out[i] = static_cast<float>(std::pow(std::max(mixed, 0.0), 1.0 / 2.2));
    }
    return out;
}

// The player's choice as the last write takes it (PostConstants::turn[3] above its first bit): the filter in bits 1-2, its
// strength in percent in bits 3-9; 0 off. Published with the settings, read by the thread that presents.
constexpr std::uint32_t colour_assist_word(std::uint32_t vision, std::uint32_t percent) noexcept {
    return vision == 0u || vision > 3u || percent == 0u ? 0u : vision << 1u | std::min(percent, 100u) << 3u;
}
inline std::atomic<std::uint32_t> g_colour_assist{0u};

}  // namespace galaxy::render
