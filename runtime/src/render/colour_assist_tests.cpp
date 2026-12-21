// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The colour filter: it tells apart what the deficiency joins, leaves greys alone, and the shader holds its numbers.
#include "galaxy/render/colour_assist.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

namespace {

int failures = 0;

void expect(bool ok, const char* what, double value = 0.0) {
    if (!ok) {
        ++failures;
        std::printf("FAILED: %s (%g)\n", what, value);
    }
}

using galaxy::render::ColourVision;
using Rgb = std::array<float, 3>;

// How far apart two pictures' colours are for a player with the deficiency: in the picture's values.
double seen_apart(const Rgb& a, const Rgb& b, ColourVision vision) {
    const auto& m = galaxy::render::kColourSeen[static_cast<std::size_t>(vision)];
    double sum = 0.0;
    for (std::size_t row = 0; row < 3u; ++row) {
        double of[2]{};
        for (std::size_t k = 0; k < 3u; ++k) {
            of[0] += m[row][k] * std::pow(static_cast<double>(a[k]), 2.2);
            of[1] += m[row][k] * std::pow(static_cast<double>(b[k]), 2.2);
        }
        const double d = std::pow(std::clamp(of[0], 0.0, 1.0), 1.0 / 2.2) - std::pow(std::clamp(of[1], 0.0, 1.0), 1.0 / 2.2);
        sum += d * d;
    }
    return std::sqrt(sum);
}

}  // namespace

int main(int argc, char** argv) {
    using namespace galaxy::render;
    // A red and a green (and for tritanopia a blue and a green) the deficiency joins: found along the line it cannot see.
    struct Pair {
        ColourVision vision;
        const char* name;
        Rgb a, b;
    };
    const Pair pairs[] = {
        {ColourVision::Protanopia, "protanopia: red and dark green", {0.75f, 0.20f, 0.10f}, {0.36f, 0.33f, 0.08f}},
        {ColourVision::Deuteranopia, "deuteranopia: orange and green", {0.80f, 0.40f, 0.10f}, {0.55f, 0.58f, 0.02f}},
        {ColourVision::Tritanopia, "tritanopia: blue and green", {0.10f, 0.45f, 0.75f}, {0.15f, 0.49f, 0.46f}},
    };
    for (const Pair& pair : pairs) {
        const double before = seen_apart(pair.a, pair.b, pair.vision);
        const double after = seen_apart(colour_assist(pair.a, pair.vision, 1.0f), colour_assist(pair.b, pair.vision, 1.0f), pair.vision);
        std::printf("%s: %.3f apart before, %.3f after\n", pair.name, before, after);
        expect(after > before * 1.5 && after > 0.15, pair.name, after);
        const double half = seen_apart(colour_assist(pair.a, pair.vision, 0.5f), colour_assist(pair.b, pair.vision, 0.5f), pair.vision);
        expect(half > before && half < after, "half the strength is between", half);
    }
    for (unsigned v = 1; v <= 3u; ++v) {
        const ColourMatrix m = colour_assist_matrix(static_cast<ColourVision>(v));
        double moved = 0.0;
        for (std::size_t row = 0; row < 3u; ++row) {
            expect(std::fabs(m[row][0] + m[row][1] + m[row][2] - 1.0) < 1e-9, "a row sums to 1", static_cast<double>(row));
            for (std::size_t col = 0; col < 3u; ++col) moved = std::max(moved, std::fabs(m[row][col] - (row == col ? 1.0 : 0.0)));
        }
        expect(moved > 0.3, "a filter that is on changes colours", moved);
        for (const float level : {0.0f, 0.2f, 0.5f, 1.0f, 2.0f}) {
            const Rgb grey = colour_assist({level, level, level}, static_cast<ColourVision>(v), 1.0f);
            for (const float channel : grey) expect(std::fabs(channel - level) < 1e-5f, "a grey stays, past white too", channel);
        }
    }
    const Rgb colour{0.3f, 0.7f, 0.1f};
    expect(colour_assist(colour, ColourVision::Off, 1.0f) == colour && colour_assist(colour, ColourVision::Protanopia, 0.0f) == colour,
           "off, every colour is its own");
    expect(colour_assist_word(0u, 100u) == 0u && colour_assist_word(2u, 0u) == 0u && colour_assist_word(7u, 50u) == 0u, "off is 0");
    expect(colour_assist_word(3u, 100u) == (3u << 1u | 100u << 3u) && colour_assist_word(1u, 900u) == (1u << 1u | 100u << 3u), "the word");

    // The shader's three matrices, row by row.
    std::string text;
    if (argc > 1) {
        std::ifstream file(argv[1], std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(file), {});
    }
    const std::size_t at = text.find("float3 ColourAssist(float3 color)");
    const std::size_t end = text.find("const float strength", at);
    expect(at != std::string::npos && end != std::string::npos, "post_process.hlsl has the filter");
    if (at != std::string::npos && end != std::string::npos) {
        std::size_t from = at;
        for (unsigned v = 1; v <= 3u; ++v) {
            const ColourMatrix m = colour_assist_matrix(static_cast<ColourVision>(v));
            for (std::size_t row = 0; row < 3u; ++row) {
                from = text.find("dot(light, float3(", from);
                if (from == std::string::npos || from > end) {
                    expect(false, "a row of the shader's matrix is missing", static_cast<double>(v * 10u + row));
                    break;
                }
                from += 18u;
                const char* number = text.c_str() + from;
                for (std::size_t col = 0; col < 3u; ++col) {
                    char* next = nullptr;
                    const double value = std::strtod(number, &next);
                    expect(std::fabs(value - m[row][col]) < 1.5e-6, "the shader's number is the header's", value);
                    number = next + 1;
                }
            }
        }
    }
    if (failures == 0) std::printf("colour assist: all passed\n");
    return failures == 0 ? 0 : 1;
}
