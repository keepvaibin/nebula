// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the written materials draw, from their own files (material_shader_harness.h): the movie's planes, text, the layouts' pictures.
#include "material_shader_harness.h"

#include "galaxy/render/movie_upscale.h"
#include "galaxy/render/pbr/shader_words.h"

// The snow's own text for the CPU's side of its tests (the GPU's runs it from the materials folder).
namespace galaxy::pbr {
#include "materials/snow_core.hlsli"
}  // namespace galaxy::pbr

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {

using namespace galaxy::render;
using namespace galaxy::render::test;

int failures = 0;

void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAILED: " << what << '\n';
        ++failures;
    }
}

const std::string kMaterials = GALAXY_MATERIALS_DIR;

bool open(MaterialShader& shader, const char* name) {
    const bool ok = shader.open(kMaterials + "/" + name);
    expect(ok, std::string(name) + ": " + shader.error());
    return ok;
}

// ---- movie.hlsl

// One code a plane, as a byte plane (the same in every channel) or an HDR10 one (red alone). Four texels a side: the software
// device of Windows Server 2022 gathers zeros from a map of a single texel.
Sheet plane_of(float code, bool hdr10) {
    return Sheet{4, 4, std::vector<Texel>(16, hdr10 ? Texel{code, 0.0f, 0.0f, 1.0f} : Texel{code, code, code, code})};
}

void test_movie() {
    MaterialShader shader;
    if (!open(shader, "movie.hlsl")) return;
    const auto shown = [&shader](std::array<float, 3> code, bool hdr10) {
        for (std::uint32_t s = 0; s < 3u; ++s) shader.texture(s, plane_of(code[s], hdr10));
        return shader.draw(Pixels{}, {}).front();
    };
    // JPEG's own: white, black, and the red of the THP coefficients.
    const Texel white = shown({1.0f, 128.0f / 255.0f, 128.0f / 255.0f}, false);
    expect(white[0] > 0.995f && white[1] > 0.995f && white[2] > 0.995f && white[3] == 1.0f, "a byte movie's white");
    const Texel red = shown({76.0f / 255.0f, 85.0f / 255.0f, 1.0f}, false);
    expect(red[0] > 0.98f && red[1] < 0.02f && red[2] < 0.02f, "a byte movie's red");
    // HDR10, against the movie pass's reference in eight bits: greys from black to 4,000 nits and three colours.
    const auto codes = [](float r, float g, float b) {  // BT.2020 light in nits to ten-bit codes over 1023
        const float pr = movie_pq_signal(r), pg = movie_pq_signal(g), pb = movie_pq_signal(b);
        const float y = 0.2627f * pr + 0.6780f * pg + 0.0593f * pb;
        return std::array<float, 3>{std::round(64.0f + 876.0f * y) / 1023.0f, std::round(512.0f + 896.0f * (pb - y) / 1.8814f) / 1023.0f,
                                    std::round(512.0f + 896.0f * (pr - y) / 1.4746f) / 1023.0f};
    };
    const MovieUpscaleConstants pass = make_movie_constants(hdr10_movie_source(1, 1), 1, 1, MovieOutput::Sdr10, 203.0f, 0);
    float last = -1.0f;
    for (const std::array<float, 3> nits : {std::array<float, 3>{0, 0, 0}, {2, 2, 2}, {20, 20, 20}, {100, 100, 100}, {203, 203, 203},
                                            {600, 600, 600}, {1000, 1000, 1000}, {4000, 4000, 4000}, {203, 20, 20}, {20, 900, 60}, {30, 40, 500}}) {
        const std::array<float, 3> code = codes(nits[0], nits[1], nits[2]);
        const Texel made = shown(code, true);
        const std::array<float, 4> want = movie_reference_pixel(pass, &code[0], &code[1], &code[2], 0, 0);
        for (std::size_t c = 0; c < 3u; ++c) {
            expect(std::fabs(made[c] - want[c]) < 0.004f, "HDR10 at " + std::to_string(nits[0]) + " nits, channel " + std::to_string(c) + ": " +
                                                              std::to_string(made[c]) + " for " + std::to_string(want[c]));
        }
        if (nits[0] == nits[1] && nits[1] == nits[2]) {
            char numbers[96];
            std::snprintf(numbers, sizeof(numbers), " (%.9g at %.0f nits, after %.9g)", made[1], nits[0], last);
            // Within half a step of ten bits a grey is shown as white, and the reference is 1 there: what is left between two of
            // those is the device's own rounding (Windows Server 2022's gives 1,000 and 4,000 nits one value).
            const bool shown_white = last > 1.0f - 0.5f / 1023.0f;
            expect((shown_white ? made[1] >= last : made[1] > last) && made[1] <= 1.0f, std::string("brighter greys stay apart under white") + numbers);
            last = made[1];
        }
    }
    // The middle of the picture as its maker had it: 20 nits of 203 is 0.0985 of white.
    expect(std::fabs(shown(codes(20, 20, 20), true)[1] - linear_to_srgb(20.0f / 203.0f)) < 0.004f, "HDR10's dark greys are not moved");
}

// A movie's three planes of byte codes (chroma half the luma's size, rounding up), drawn `ratio` luma texels a pixel over
// the whole picture.
struct Planes {
    std::uint32_t width, height;
    std::vector<int> y, u, v;
    [[nodiscard]] std::uint32_t cw() const { return (width + 1u) / 2u; }
    [[nodiscard]] std::uint32_t ch() const { return (height + 1u) / 2u; }
};

Planes flat_planes(std::uint32_t width, std::uint32_t height) {
    Planes p{width, height, std::vector<int>(width * height, 128), {}, {}};
    p.u.assign(p.cw() * p.ch(), 128);
    p.v.assign(p.cw() * p.ch(), 128);
    return p;
}

Sheet byte_sheet(std::uint32_t width, std::uint32_t height, const std::vector<int>& codes) {
    Sheet s{width, height, {}};
    for (const int c : codes) {
        const float v = static_cast<float>(c) / 255.0f;
        s.texels.push_back({v, v, v, v});
    }
    return s;
}

int texel_at(const std::vector<int>& plane, std::uint32_t width, std::uint32_t height, int x, int y) {
    return plane[static_cast<std::size_t>(std::clamp(y, 0, static_cast<int>(height) - 1)) * width +
                 static_cast<std::size_t>(std::clamp(x, 0, static_cast<int>(width) - 1))];
}

// What the sampler alone reads of a plane at (x, y) in its texel coordinates from texel centres.
float blend_at(const std::vector<int>& plane, std::uint32_t width, std::uint32_t height, float x, float y) {
    const int bx = static_cast<int>(std::floor(x)), by = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(bx), fy = y - static_cast<float>(by);
    const auto at = [&](int dx, int dy) { return static_cast<float>(texel_at(plane, width, height, bx + dx, by + dy)); };
    const float top = at(0, 0) + (at(1, 0) - at(0, 0)) * fx, bottom = at(0, 1) + (at(1, 1) - at(0, 1)) * fx;
    return top + (bottom - top) * fy;
}

std::vector<Texel> draw_movie(MaterialShader& shader, const Planes& p, float ratio, std::uint32_t& wide, std::uint32_t& high,
                              std::uint32_t flags = 0u) {
    shader.texture(0, byte_sheet(p.width, p.height, p.y));
    shader.texture(1, byte_sheet(p.cw(), p.ch(), p.u));
    shader.texture(2, byte_sheet(p.cw(), p.ch(), p.v));
    View view;
    view.flags = flags;
    shader.view(view);
    Pixels out;
    out.width = wide = static_cast<std::uint32_t>(std::lround(static_cast<float>(p.width) / ratio));
    out.height = high = static_cast<std::uint32_t>(std::lround(static_cast<float>(p.height) / ratio));
    out.step_x[0] = {ratio / static_cast<float>(p.width), 0.0f};
    out.step_y[0] = {0.0f, ratio / static_cast<float>(p.height)};
    return shader.draw(out, {});
}

void test_movie_scaling() {
    MaterialShader shader;
    if (!open(shader, "movie.hlsl")) return;
    std::uint32_t wide = 0, high = 0;
    // A picture of every code, its chroma too.
    Planes noise = flat_planes(24, 16);
    std::uint32_t seed = 7u;
    const auto next = [&seed] { return static_cast<int>((seed = seed * 1664525u + 1013904223u) >> 24u); };
    for (int& c : noise.y) c = next();
    for (int& c : noise.u) c = 64 + next() / 2;
    for (int& c : noise.v) c = 64 + next() / 2;

    // At its own size and smaller: each plane as the sampler filters it, to the last bit that shows.
    for (const float ratio : {1.0f, 2.0f}) {
        const std::vector<Texel> made = draw_movie(shader, noise, ratio, wide, high);
        float worst = 0.0f;
        for (std::uint32_t py = 0; py < high; ++py) {
            for (std::uint32_t px = 0; px < wide; ++px) {
                const float x = (static_cast<float>(px) + 0.5f) * ratio, y = (static_cast<float>(py) + 0.5f) * ratio;
                const float luma = blend_at(noise.y, noise.width, noise.height, x - 0.5f, y - 0.5f);
                const float cb = blend_at(noise.u, noise.cw(), noise.ch(), x * 0.5f - 0.5f, y * 0.5f - 0.5f);
                const float cr = blend_at(noise.v, noise.cw(), noise.ch(), x * 0.5f - 0.5f, y * 0.5f - 0.5f);
                const float want[3] = {luma + 2.0f * (cr * 180.0f / 256.0f - 90.0f), luma + 135.0f - (cb * 88.0f + cr * 183.0f) / 256.0f,
                                       luma + 2.0f * (cb * 227.0f / 256.0f - 114.0f)};
                for (std::size_t c = 0; c < 3u; ++c) {
                    worst = std::max(worst, std::fabs(made[py * wide + px][c] * 255.0f - std::clamp(want[c], 0.0f, 255.0f)));
                }
            }
        }
        expect(worst < 0.02f, "a movie at " + std::to_string(ratio) + " texels a pixel is the sampler's own: " + std::to_string(worst) + " of a code off");
    }

    // Larger: red follows Y alone where Cr is 128, and stays inside the four texels around the place (no halo), at every
    // size, on noise and on a slanted edge.
    Planes grey = noise;
    grey.u.assign(grey.u.size(), 128);
    grey.v.assign(grey.v.size(), 128);
    Planes slant = flat_planes(24, 16);
    for (std::uint32_t y = 0; y < 16u; ++y) {
        for (std::uint32_t x = 0; x < 24u; ++x) slant.y[y * 24u + x] = static_cast<int>(x) > 6 + static_cast<int>(y) / 2 ? 200 : 40;
    }
    for (const float ratio : {0.9f, 2.0f / 3.0f, 0.5f, 1.0f / 3.0f, 0.2f}) {
        for (const Planes* p : {&grey, &slant}) {
            const std::vector<Texel> made = draw_movie(shader, *p, ratio, wide, high);
            float out = 0.0f;
            for (std::uint32_t py = 0; py < high; ++py) {
                for (std::uint32_t px = 0; px < wide; ++px) {
                    const float x = (static_cast<float>(px) + 0.5f) * ratio - 0.5f, y = (static_cast<float>(py) + 0.5f) * ratio - 0.5f;
                    const int bx = static_cast<int>(std::floor(x)), by = static_cast<int>(std::floor(y));
                    int least = 255, most = 0;
                    for (int dy = 0; dy < 2; ++dy) {
                        for (int dx = 0; dx < 2; ++dx) {
                            const int t = texel_at(p->y, p->width, p->height, bx + dx, by + dy);
                            least = std::min(least, t);
                            most = std::max(most, t);
                        }
                    }
                    const float red = made[py * wide + px][0] * 255.0f;
                    out = std::max({out, static_cast<float>(least) - red, red - static_cast<float>(most)});
                }
            }
            expect(out < 0.02f, "Y at " + std::to_string(ratio) + " texels a pixel rings by " + std::to_string(out) + " codes");
        }
    }
    // And sharper than the sampler: fewer pixels of the edge's rows lie between its two sides.
    const std::vector<Texel> grown = draw_movie(shader, slant, 1.0f / 3.0f, wide, high);
    unsigned between = 0, plain = 0;
    for (std::uint32_t py = 0; py < high; ++py) {
        for (std::uint32_t px = 0; px < wide; ++px) {
            const float x = (static_cast<float>(px) + 0.5f) / 3.0f - 0.5f, y = (static_cast<float>(py) + 0.5f) / 3.0f - 0.5f;
            const float red = grown[py * wide + px][0] * 255.0f, soft = blend_at(slant.y, 24, 16, x, y);
            between += red > 56.0f && red < 184.0f ? 1u : 0u;
            plain += soft > 56.0f && soft < 184.0f ? 1u : 0u;
        }
    }
    std::cout << "movie edge at 3x: " << between << " pixels between its sides, " << plain << " with the plain blend\n";
    expect(between * 10u < plain * 9u, "a slanted edge at 3x is narrower than the plain blend's: " + std::to_string(between) + " of " + std::to_string(plain));
    // A flat picture stays flat: nothing is added from pixel to pixel.
    const std::vector<Texel> flat = draw_movie(shader, flat_planes(24, 16), 1.0f / 3.0f, wide, high);
    expect(std::all_of(flat.begin(), flat.end(), [&](const Texel& t) { return t == flat.front(); }), "a flat picture is one value");

    // Chroma on a ramp, away from the picture's edges, with Y 128: red is 128 + 2 (Cr 180/256 - 90). Catmull-Rom keeps a
    // ramp as it is, at the chroma's own place: in the middle of its two luma texels, or on the left (top) one.
    for (const std::uint32_t flags : {0u, 32u, 64u}) {
        const bool down = flags == 64u;
        Planes ramp = flat_planes(24, 24);
        for (std::uint32_t y = 0; y < 12u; ++y) {
            for (std::uint32_t x = 0; x < 12u; ++x) ramp.v[y * 12u + x] = 80 + 8 * static_cast<int>(down ? y : x);
        }
        const float ratio = 0.25f;
        const std::vector<Texel> made = draw_movie(shader, ramp, ratio, wide, high, flags);
        float worst = 0.0f;
        for (std::uint32_t py = 16; py < high - 16u; ++py) {
            for (std::uint32_t px = 16; px < wide - 16u; ++px) {
                const float luma = (static_cast<float>(down ? py : px) + 0.5f) * ratio;  // in luma texels from the edge
                const float chroma = luma * 0.5f - 0.5f + (flags != 0u ? 0.25f : 0.0f);
                const float want = 128.0f + 2.0f * ((80.0f + 8.0f * chroma) * 180.0f / 256.0f - 90.0f);
                worst = std::max(worst, std::fabs(made[py * wide + px][0] * 255.0f - want));
            }
        }
        expect(worst < 0.05f, "a chroma ramp with view flags " + std::to_string(flags) + " is " + std::to_string(worst) + " codes off its place");
    }
    // A chroma edge does not overshoot its sides (no colour fringe).
    Planes border = flat_planes(24, 16);
    for (std::uint32_t y = 0; y < 8u; ++y) {
        for (std::uint32_t x = 6u; x < 12u; ++x) border.v[y * 12u + x] = 200;
    }
    const std::vector<Texel> fringe = draw_movie(shader, border, 1.0f / 3.0f, wide, high);
    const float low = 128.0f + 2.0f * (128.0f * 180.0f / 256.0f - 90.0f), top = 128.0f + 2.0f * (200.0f * 180.0f / 256.0f - 90.0f);
    expect(std::all_of(fringe.begin(), fringe.end(), [&](const Texel& t) { return t[0] * 255.0f > low - 0.02f && t[0] * 255.0f < std::min(top, 255.0f) + 0.02f; }),
           "a chroma edge rings");
}

// ---- font_text.hlsl

constexpr float kRange = 6.0f;

struct Box {
    float left, top, right, bottom;
};

// A 64 x 64 sheet of one letter, a box, in the cell (4, 4)-(44, 44), as nebula-import's font_mtsdf writes one: each edge in two
// channels so that the median keeps the corners, alpha the whole outline's distance. `fields` false: cook::distance's, the
// same distance in every channel. Past the cell a neighbour's ink, at `beyond` (1 drawn, 0 empty).
Sheet letter_sheet(const Box& b, bool fields, float beyond = 0.0f) {
    Sheet s{64, 64, std::vector<Texel>(64u * 64u)};
    const auto encoded = [](float distance) { return std::clamp(distance / kRange + 0.5f, 0.0f, 1.0f); };
    for (std::uint32_t y = 0; y < 64u; ++y) {
        for (std::uint32_t x = 0; x < 64u; ++x) {
            const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
            const float across = std::min(px - b.left, b.right - px), down = std::min(py - b.top, b.bottom - py);
            const float whole = across < 0.0f && down < 0.0f ? -std::hypot(across, down) : std::min(across, down);
            Texel& t = s.texels[y * 64u + x];
            if (x < 4u || y < 4u || x >= 44u || y >= 44u) {
                const bool gap = x == 3u || y == 3u || x == 44u || y == 44u;
                t.fill(gap ? 0.0f : beyond);
            } else if (fields) {
                t = {encoded(across), encoded(down), encoded(std::min(across, down)), encoded(whole)};
            } else {
                t.fill(encoded(whole));
            }
        }
    }
    return s;
}

// font_text.hlsl's constants: an unmapped letter of a distance sheet.
std::vector<float> letter_constants(bool fields, float grow, float ring) {
    return {0, 0, 0, 0, 1, 1, 1, 1, 0, kRange, grow, ring, fields ? 1.0f : 0.0f, 64, 64, 0};
}

// `size` x `size` pixels of the sheet from texel (x, y), `pixel` texels each.
Pixels look(float x, float y, float pixel, std::uint32_t size) {
    Pixels p;
    p.width = p.height = size;
    p.at[0] = {x / 64.0f, y / 64.0f};
    p.step_x[0] = {pixel / 64.0f, 0.0f};
    p.step_y[0] = {0.0f, pixel / 64.0f};
    // The letter's own cell, as the vertex stage hands it on.
    p.at[1] = {4.0f / 64.0f, 4.0f / 64.0f};
    p.q[1] = p.w[1] = 44.0f / 64.0f;
    return p;
}

void test_text() {
    MaterialShader shader;
    if (!open(shader, "font_text.hlsl")) return;
    const Box box{12.3f, 13.6f, 31.7f, 34.2f};
    // A corner of the letter at 32 pixels a texel: the letter's share of four texels around it is the box's to a fiftieth.
    // A field of one channel, read between its texels, rounds the corner off.
    const auto corner_error = [&](bool fields) {
        shader.texture(0, letter_sheet(box, fields));
        const std::vector<Texel> made = shader.draw(look(box.left - 1.0f, box.top - 1.0f, 1.0f / 32.0f, 64), letter_constants(fields, 0, 0));
        float worst = 0.0f;
        for (std::uint32_t y = 0; y < 64u; ++y) {
            for (std::uint32_t x = 0; x < 64u; ++x) {
                const bool ink = x >= 32u && y >= 32u;
                worst += std::fabs(made[y * 64u + x][3] - (ink ? 1.0f : 0.0f)) / 1024.0f;
            }
        }
        return worst;
    };
    const float sharp = corner_error(true), round = corner_error(false);
    std::cout << "text corner: " << sharp << " of a texel off with three channels, " << round << " with one\n";
    expect(sharp < 0.02f, "three channels keep a corner sharp: " + std::to_string(sharp));
    expect(round > 2.0f * sharp, "one channel rounds it: " + std::to_string(round));

    // At any size the edge is one pixel wide: the pixels of a row that are neither in nor out.
    shader.texture(0, letter_sheet(box, true));
    for (const float pixel : {1.0f, 0.5f, 0.125f, 1.0f / 32.0f, 1.0f / 128.0f}) {
        const std::vector<Texel> made = shader.draw(look(box.left - 16.0f * pixel, 24.0f - 16.0f * pixel, pixel, 32), letter_constants(true, 0, 0));
        unsigned between = 0;
        for (std::uint32_t x = 0; x < 32u; ++x) between += made[16u * 32u + x][3] > 0.002f && made[16u * 32u + x][3] < 0.998f ? 1u : 0u;
        expect(between <= 2u, "an edge at " + std::to_string(pixel) + " texels a pixel takes " + std::to_string(between) + " pixels");
        expect(made[16u * 32u + 12u][3] < 0.002f && made[16u * 32u + 20u][3] > 0.998f, "out and in, three pixels from an edge at " + std::to_string(pixel) + ": " +
                   std::to_string(made[16u * 32u + 12u][3]) + ", " + std::to_string(made[16u * 32u + 20u][3]));
    }

    // Half a pixel of ink mixes as light does: white over black shows half the light, black over white too.
    Pixels half = look(box.left - 0.5f, 24.0f, 1.0f, 1);
    const Texel white = shader.draw(half, letter_constants(true, 0, 0)).front();
    expect(std::fabs(white[3] - linear_to_srgb(0.5f)) < 0.01f, "white ink over half a pixel: " + std::to_string(white[3]));
    half.color = {0.0f, 0.0f, 0.0f, 1.0f};
    const Texel black = shader.draw(half, letter_constants(true, 0, 0)).front();
    expect(std::fabs((1.0f - black[3]) - linear_to_srgb(0.5f)) < 0.01f, "black ink over half a pixel: " + std::to_string(black[3]));

    // Grown by one texel and ringed by three: the ring is dark, ends four texels out (past the field's end, at three), and
    // the neighbour's ink beyond the cell is not taken into it.
    shader.texture(0, letter_sheet(box, true, 1.0f));
    const std::vector<float> ringed = letter_constants(true, 1.0f, 3.0f);
    const auto at = [&](float x, float y) {
        Pixels p = look(x - 0.05f, y - 0.05f, 0.1f, 1);
        return shader.draw(p, ringed).front();
    };
    const float middle = 24.0f;
    expect(at(box.left - 0.8f, middle)[0] > 0.99f && at(box.left - 0.8f, middle)[3] > 0.99f, "the grown letter is in the letter's colour");
    expect(at(box.left - 1.3f, middle)[0] < 0.01f && at(box.left - 1.3f, middle)[3] > 0.99f, "the ring is dark and whole");
    expect(at(box.left - 3.6f, middle)[3] > 0.99f && at(box.left - 4.4f, middle)[3] < 0.01f, "the ring ends four texels out");
    expect(at(box.right + 3.6f, middle)[3] > 0.99f && at(box.right + 4.4f, middle)[3] < 0.01f, "on every side");
    for (float y = 46.0f; y < 60.0f; y += 2.0f) {
        expect(at(middle, y)[3] < 0.01f && at(y, middle)[3] < 0.01f, "past its cell a letter draws nothing at " + std::to_string(y));
    }

    // The disc's letters with their ring (the menu font): the ring's distance in alpha, no growth.
    Sheet disc = letter_sheet(Box{10.0f, 10.0f, 36.0f, 36.0f}, false);
    const Sheet inner = letter_sheet(Box{13.0f, 13.0f, 33.0f, 33.0f}, false);
    for (std::size_t i = 0; i < disc.texels.size(); ++i) disc.texels[i] = {inner.texels[i][0], inner.texels[i][0], inner.texels[i][0], disc.texels[i][3]};
    shader.texture(0, disc);
    const auto shown = [&](float x) { return shader.draw(look(x - 0.05f, middle - 0.05f, 0.1f, 1), letter_constants(false, 0, 0)).front(); };
    expect(shown(14.0f)[0] > 0.99f && shown(11.5f)[0] < 0.01f && shown(11.5f)[3] > 0.99f && shown(9.0f)[3] < 0.01f, "the disc's letter in its ring");
}

// ---- j2d_picture.hlsl

// The constants of a picture of one texture, its colours as they are.
std::vector<float> picture_constants(float count = 1.0f, float alphas = 1.0f) {
    return {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, count, alphas, 0, 0};
}

// `pixels` x `pixels` of the whole sheet.
Pixels whole_picture(std::uint32_t pixels) {
    Pixels p;
    p.width = p.height = pixels;
    const float step = 1.0f / static_cast<float>(pixels);
    p.step_x[0] = {step, 0.0f};
    p.step_y[0] = {0.0f, step};
    return p;
}

void test_picture() {
    MaterialShader shader;
    if (!open(shader, "j2d_picture.hlsl")) return;
    // A disc of red in 24 x 24 texels, its edge covered by parts, green under the transparent texels.
    constexpr std::uint32_t side = 24;
    const auto inside = [](float x, float y) { return std::hypot(x - 12.0f, y - 12.0f) < 8.3f; };
    const auto share = [&](float x, float y, float width) {
        float in = 0.0f;
        for (int k = 0; k < 64; ++k) {
            in += inside(x + width * ((static_cast<float>(k % 8) + 0.5f) / 8.0f), y + width * ((static_cast<float>(k / 8) + 0.5f) / 8.0f)) ? 1.0f / 64.0f : 0.0f;
        }
        return in;
    };
    Sheet disc{side, side, std::vector<Texel>(side * side)};
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const float a = share(static_cast<float>(x), static_cast<float>(y), 1.0f);
            disc.texels[y * side + x] = a > 0.0f ? Texel{1.0f, 0.0f, 0.0f, a} : Texel{0.0f, 1.0f, 0.0f, 0.0f};
        }
    }
    shader.texture(0, disc);
    // At its own size and smaller a picture is its texels.
    const std::vector<Texel> same = shader.draw(whole_picture(side), picture_constants());
    float worst = 0.0f;
    for (std::size_t i = 0; i < same.size(); ++i) {
        const float a = same[i][0] == MaterialShader::kNothing ? 0.0f : same[i][3];
        worst = std::max(worst, std::fabs(a - disc.texels[i][3]));
    }
    expect(worst < 0.0001f, "a picture at its own size is its texels: " + std::to_string(worst));

    // Eight times as large: the circle is nearer a circle than four texels blended give, and no green shows at its edge.
    constexpr std::uint32_t large = side * 8;
    const std::vector<Texel> made = shader.draw(whole_picture(large), picture_constants());
    float sharp_error = 0.0f, blend_error = 0.0f, green = 0.0f;
    for (std::uint32_t y = 0; y < large; ++y) {
        for (std::uint32_t x = 0; x < large; ++x) {
            const Texel& t = made[y * large + x];
            const bool none = t[0] == MaterialShader::kNothing;
            const float at_x = (static_cast<float>(x) + 0.5f) / 8.0f, at_y = (static_cast<float>(y) + 0.5f) / 8.0f;
            const float want = share(at_x - 0.0625f, at_y - 0.0625f, 0.125f);
            const float tx = std::clamp(at_x - 0.5f, 0.0f, 22.999f), ty = std::clamp(at_y - 0.5f, 0.0f, 22.999f);
            const std::size_t i = static_cast<std::size_t>(ty) * side + static_cast<std::size_t>(tx);
            const float fx = tx - std::floor(tx), fy = ty - std::floor(ty);
            const float blended = (disc.texels[i][3] * (1 - fx) + disc.texels[i + 1][3] * fx) * (1 - fy) +
                                  (disc.texels[i + side][3] * (1 - fx) + disc.texels[i + side + 1][3] * fx) * fy;
            sharp_error += std::fabs((none ? 0.0f : t[3]) - want) / 64.0f;
            blend_error += std::fabs(blended - want) / 64.0f;
            if (!none) green = std::max(green, t[1]);
        }
    }
    std::cout << "picture edge: " << sharp_error << " texels off along it, " << blend_error << " blended\n";
    expect(sharp_error < 0.85f * blend_error, "a picture eight times as large is read along its edges");
    expect(green < 0.001f, "nothing under the transparent texels shows: " + std::to_string(green));

    // A flat picture stays flat at any size, and one that repeats does so across its border.
    Sheet flat{4, 4, std::vector<Texel>(16, Texel{0.25f, 0.5f, 0.75f, 1.0f})};
    flat.wrap = true;
    shader.texture(0, flat);
    for (const Texel& t : shader.draw(whole_picture(64), picture_constants())) {
        expect(std::fabs(t[0] - 0.25f) + std::fabs(t[1] - 0.5f) + std::fabs(t[2] - 0.75f) < 0.001f && t[3] > 0.999f, "a flat picture stays flat");
    }
    // An alpha below half an eighth-bit code is drawn all the same: a fade on a ten-bit or HDR picture ends where it ends.
    Pixels faint = whole_picture(4);
    faint.color[3] = 0.001f;
    expect(std::fabs(shader.draw(faint, picture_constants()).front()[3] - 0.001f) < 0.00001f, "an alpha of a thousandth is drawn");
    faint.color[3] = 0.0f;
    expect(shader.draw(faint, picture_constants()).front()[3] == MaterialShader::kNothing, "an alpha of nothing is not");
    // The ring wipe's circle: the share of each pixel outside it, at any size.
    std::vector<float> wipe_constants = picture_constants();
    wipe_constants[18] = 1.25f;
    for (const std::uint32_t size : {40u, 333u}) {
        const std::vector<Texel> ring = shader.draw(whole_picture(size), wipe_constants);
        const float radius = static_cast<float>(size) * 0.5f / 1.25f;
        float ring_worst = 0.0f;
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                float out = 0.0f;
                for (int k = 0; k < 64; ++k) {
                    const float sx = static_cast<float>(x) + (static_cast<float>(k % 8) + 0.5f) / 8.0f - static_cast<float>(size) * 0.5f;
                    const float sy = static_cast<float>(y) + (static_cast<float>(k / 8) + 0.5f) / 8.0f - static_cast<float>(size) * 0.5f;
                    out += std::hypot(sx, sy) > radius ? 1.0f / 64.0f : 0.0f;
                }
                const Texel& t = ring[y * size + x];
                ring_worst = std::max(ring_worst, std::fabs((t[0] == MaterialShader::kNothing ? 0.0f : t[3]) - out));
            }
        }
        std::cout << "ring " << size << ": " << ring_worst << " of a pixel off at worst\n";
        expect(ring_worst < 0.16f, "the ring's edge is the circle's");
    }
    // Without alpha in its texture a picture is opaque.
    Sheet bare = flat;
    for (Texel& t : bare.texels) t[3] = 0.0f;
    shader.texture(0, bare);
    expect(shader.draw(whole_picture(16), picture_constants(1.0f, 0.0f)).front()[3] == 1.0f, "a texture without alpha is opaque");
}

// An icon's rows (native/petari/include/Game/Ui/IconInk.hpp) drawn at any size against the shapes themselves, each pixel
// the share of 64 places in it.
void test_icon() {
    MaterialShader shader;
    if (!open(shader, "font_text.hlsl")) return;
    const auto word = [](std::uint32_t value) {
        float out = 0.0f;
        std::memcpy(&out, &value, sizeof(out));
        return out;
    };
    constexpr float kAll = 1e6f;
    constexpr std::uint32_t kRed = 0xFF0000FFu, kGreen = 0x00FF00FFu, kBlue = 0x0000FFFFu, kWhite = 0xFFFFFFFFu;
    // What another draw listed before, then in an icon 40 across: a ringed circle, red about green; a bar standing with a
    // dent on its right; a cross cut at its middle; a segment and a quarter turn.
    std::vector<Texel> rows(7, Texel{9.0f, 9.0f, 9.0f, 9.0f});
    const auto layer = [&](float kind, float ring, float strokes, Texel place, Texel more, Texel cut, std::uint32_t edge, std::uint32_t face) {
        rows.insert(rows.end(), {Texel{kind, ring, 0.0f, strokes}, place, more, cut, Texel{word(edge), word(face), word(face), 0.0f}});
    };
    const Texel whole{-kAll, -kAll, kAll, kAll};
    layer(0, 2.0f, 0, {10, 10, 8, 8}, {8, 0, 0, 0}, whole, kRed, kGreen);
    layer(2, 0.0f, 0, {30, 10, 5, 9}, {0, 1, 1, 0}, whole, kBlue, kBlue);
    layer(1, 0.0f, 0, {10, 30, 3, 8}, {0, 0, 0, 0}, {-kAll, -kAll, 10, kAll}, kWhite, kWhite);
    layer(3, 0.0f, 2, {0, 0, 0, 0}, {1, 0, 0, 0}, whole, kWhite, kWhite);
    rows.insert(rows.end(), {Texel{0, 24, 24, 36}, Texel{24, 0, 0, 0}, Texel{1, 24, 30, 6}, Texel{1, 0, 0, 1}});
    shader.rows(rows);
    const auto inside = [](float x, float y, Texel& colour) {
        colour = Texel{};
        const float circle = std::hypot(x - 10, y - 10);
        if (circle < 8) colour = circle < 6 ? Texel{0, 1, 0, 1} : Texel{1, 0, 0, 1};
        const float beyond = std::max(std::fabs(y - 10) - 4, 0.0f);
        if (std::hypot(beyond, x - 30) < 5 && std::hypot(y - 10, x - 30 - (5 * 0.3f + 10.8f)) > 10.8f) colour = {0, 0, 1, 1};
        const float cx = std::fabs(x - 10), cy = std::fabs(y - 30);
        if (x < 10 && ((cx < 3 && cy < 8) || (cx < 8 && cy < 3))) colour = {1, 1, 1, 1};
        const float along = std::clamp(x, 24.0f, 36.0f);
        bool stroke = std::hypot(x - along, y - 24) < 1;
        const float ax = x - 24, ay = y - 30;
        stroke = stroke || (ax >= 0 && ay >= 0 && std::fabs(std::hypot(ax, ay) - 6) < 1) || std::hypot(x - 30, y - 30) < 1 || std::hypot(x - 24, y - 36) < 1;
        if (stroke) colour = {1, 1, 1, 1};
    };
    const std::vector<float> constants{0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 2, 0, 0, 0};
    for (const std::uint32_t size : {40u, 320u}) {
        Pixels p;
        p.width = p.height = size;
        const float step = 40.0f / static_cast<float>(size);
        p.step_x[0] = {step, 0.0f};
        p.step_y[0] = {0.0f, step};
        p.at[1] = {7.0f, 4.0f};
        const std::vector<Texel> made = shader.draw(p, constants);
        double off = 0.0, alpha_off = 0.0;
        float worst = 0.0f;
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                Texel want{};
                for (int k = 0; k < 64; ++k) {
                    Texel c;
                    inside((static_cast<float>(x) + (static_cast<float>(k % 8) + 0.5f) / 8.0f) * step,
                           (static_cast<float>(y) + (static_cast<float>(k / 8) + 0.5f) / 8.0f) * step, c);
                    for (std::size_t n = 0; n < 4; ++n) want[n] += c[n] / 64.0f;
                }
                const Texel& t = made[y * size + x];
                for (std::size_t n = 0; n < 3; ++n) off += std::fabs(t[n] * t[3] - want[n]);
                alpha_off += std::fabs(t[3] - want[3]);
                worst = std::max(worst, std::fabs(t[3] - want[3]));
            }
        }
        const double pixels = static_cast<double>(size) * size;
        std::cout << "icon " << size << ": colour " << off / pixels << ", coverage " << alpha_off / pixels << " off a pixel on average, "
                  << worst << " at worst\n";
        expect(off / pixels < 0.4 / size && alpha_off / pixels < 0.2 / size, "an icon's shapes are where its rows say");
    }
    // The text's own colour tints and fades it whole.
    Pixels faint;
    faint.width = faint.height = 1;
    faint.at[0] = {10.0f, 10.0f};
    faint.step_x[0] = {0.1f, 0.0f};
    faint.step_y[0] = {0.0f, 0.1f};
    faint.at[1] = {7.0f, 4.0f};
    faint.color = {0.5f, 0.5f, 0.5f, 0.25f};
    const Texel dim = shader.draw(faint, constants).front();
    expect(std::fabs(dim[1] - 0.5f) < 0.001f && std::fabs(dim[3] - 0.25f) < 0.001f, "the text's colour tints an icon once");
}

// --- particles ---

// particle.hlsl's constants (27 rows): a plain sprite whose alpha test lets everything through.
struct ParticleConstants {
    std::vector<float> v = std::vector<float>(108, 0.0f);
    ParticleConstants() {
        row(21, {0, 0, 0, 0});
        row(22, {7, 7, 0, 0});
        row(23, {1, 0, 0, 10});
        row(24, {0, 1, 0, 1});
    }
    void row(std::size_t n, const Texel& t) { std::copy(t.begin(), t.end(), v.begin() + static_cast<std::ptrdiff_t>(n * 4)); }
};

// A projection as the renderer's: depth reversed, device = -p22 + p23 / distance.
View particle_view(std::uint32_t flags, float pixels) {
    View view;
    view.projection[0] = view.projection[5] = 1.5f;
    view.projection[10] = 0.001f;
    view.projection[11] = 10.0f;
    view.projection[14] = -1.0f;
    view.projection[15] = 0.0f;
    view.line_point_raster[0] = view.line_point_raster[1] = pixels;
    view.flags = flags;
    return view;
}

void test_particle_pixel() {
    MaterialShader shader;
    if (!shader.open(kMaterials + "/particle.hlsl")) {
        expect(false, "particle.hlsl compiles");
        std::cerr << shader.error() << '\n';
        return;
    }
    const std::uint32_t across = 64;
    Pixels p;
    p.width = across;
    p.height = 4;
    p.eye = 500.0f;
    p.at[0] = {0.5f, 0.5f};
    Sheet white{1, 1, {{1, 1, 1, 1}}};
    white.linear = false;
    shader.texture(0, white);
    ParticleConstants constants;
    constants.row(23, {1, 0, 0, 40});

    // A wall that runs through the sprite: its distance goes from 30 behind the sprite's plane to 33 in front of it.
    const View lit = particle_view(8u | 4u, static_cast<float>(across));
    const auto depths = [&](auto distance) {
        Sheet sheet;
        sheet.width = across;
        sheet.height = 4;
        sheet.linear = false;
        for (std::uint32_t i = 0; i < across * 4u; ++i) sheet.texels.push_back({-0.001f + 10.0f / distance(static_cast<float>(i % across)), 0, 0, 1});
        return sheet;
    };
    const auto wall = [](float x) { return 500.0f + (x - 20.0f) * 8.0f; };
    shader.texture(5, depths(wall));
    shader.view(lit);
    constants.row(26, {1, 1, 1, 1});
    p.at[2] = {1.0f, 1.0f};
    p.q[2] = 1.0f;
    p.w[2] = 40.0f;
    std::vector<Texel> out = shader.draw(p, constants.v);
    float before = 0.0f;
    bool rises = true;
    for (std::uint32_t x = 0; x < across - 2u; ++x) {
        rises = rises && out[across + x][3] >= before - 1e-4f;
        before = out[across + x][3];
    }
    std::cout << "soft edge at the wall, 4, 16, 24, 48 and 160 units before it:";
    for (const std::uint32_t x : {20u, 21u, 22u, 23u, 26u, 40u}) std::cout << ' ' << out[across + x][3];
    std::cout << '\n';
    expect(out[across + 20u][3] < 0.01f, "a sprite is gone where it meets a surface");
    expect(out[across + 22u][3] > 0.2f && out[across + 22u][3] < 0.8f, "a sprite fades toward a surface");
    expect(rises && out[across + 40u][3] > 0.999f, "a sprite is whole at its fade's length before a surface");
    expect(std::fabs(out[across + 22u][0] - 1.0f) < 0.001f, "a fade by alpha keeps the colour");
    constants.row(26, {1, 1, 1, 2});
    out = shader.draw(p, constants.v);
    expect(out[across + 20u][0] < 0.01f && out[across + 20u][3] > 0.999f, "a sprite of added light fades by its colour");
    // Along a surface, a step before it, it keeps its picture.
    shader.texture(5, depths([](float) { return 503.0f; }));
    out = shader.draw(p, constants.v);
    expect(out[across + 20u][0] > 0.999f, "a sprite that lies along a surface stays whole");
    // A cloud, 40 units deep each way, drawn 64 pixels wide: whole in the open; gone everywhere, not cut in a line, where what stands
    // close before it hides its middle; as whole over a rock beside its middle as next to it; hidden pixel by pixel by a crate far before it.
    p.w[2] = -40.0f;
    p.step_x[1] = {1.0f / across, 0.0f};
    p.step_y[1] = {0.0f, 1.0f / across};
    constants.row(26, {1, 1, 1, 17});
    const auto cloud_at = [&](float edge, float distance) {
        shader.texture(5, depths([&](float x) { return x < edge ? distance : 900.0f; }));
        out = shader.draw(p, constants.v);
        return std::array<float, 2>{out[across + static_cast<std::uint32_t>(edge) - 4u][3], out[across + static_cast<std::uint32_t>(edge) + 4u][3]};
    };
    const auto open = cloud_at(20.0f, 900.0f), behind = cloud_at(40.0f, 470.0f), beside = cloud_at(20.0f, 490.0f), crate = cloud_at(20.0f, 350.0f);
    std::cout << "a cloud on both sides of an edge: in the open " << open[0] << ", " << open[1] << "; its middle behind it " << behind[0] << ", " << behind[1]
              << "; beside it " << beside[0] << ", " << beside[1] << "; a crate before it " << crate[0] << ", " << crate[1] << '\n';
    expect(open[0] > 0.99f && open[1] > 0.99f, "a cloud in the open is whole");
    expect(behind[0] < 0.1f && behind[1] < 0.1f, "a cloud behind a rock is gone whole, with no line");
    expect(beside[1] > 0.6f && beside[0] > 0.9f * beside[1], "a cloud beside a rock lies over its edge, with no line");
    expect(crate[0] < 0.01f && crate[1] > 0.99f, "what stands well before a cloud hides it where it stands");
    p.w[2] = 40.0f;
    p.step_x[1] = p.step_y[1] = {};
    constants.row(26, {1, 1, 1, 2});
    // Without the effects' light, the game's own picture.
    shader.texture(5, depths(wall));
    shader.view(particle_view(0u, static_cast<float>(across)));
    out = shader.draw(p, constants.v);
    expect(out[across + 20u][0] > 0.999f && out[across + 20u][3] > 0.999f, "the game's own picture has no soft edge");

    // Brightness past white: the brightest of the sprite takes the gain, a dim part almost none; not in a narrow target.
    constants.row(26, {1, 1, 1, 0});
    constants.row(23, {6, 0, 0, 0});
    shader.view(lit);
    const float bright = shader.draw(p, constants.v)[0][0];
    expect(std::fabs(std::pow(bright, 2.2f) - 6.0f) < 0.02f, "a spark is as bright as its substance says");
    shader.texture(0, {1, 1, {{0.1f, 0.1f, 0.1f, 1}}});
    expect(std::pow(shader.draw(p, constants.v)[0][0] / 0.1f, 2.2f) < 1.06f, "a sprite's dim rim stays dim");
    shader.texture(0, white);
    shader.view(particle_view(8u, static_cast<float>(across)));
    expect(shader.draw(p, constants.v)[0][0] == 1.0f, "a narrow target ends at white");

    // A flipbook between two images, at the presented picture's time.
    shader.texture(4, {1, 1, {{0, 0.5f, 0, 0.2f}}});
    constants.row(23, {1, 0, 0, 0});
    constants.row(21, {0, 0, 16, 0});
    for (const float time : {0.0f, 0.25f, 1.0f}) {
        View view = particle_view(0u, static_cast<float>(across));
        view.scale[1] = time;
        shader.view(view);
        const Texel t = shader.draw(p, constants.v)[0];
        expect(std::fabs(t[0] - time) < 0.001f && std::fabs(t[1] - (0.5f + 0.5f * time)) < 0.001f && std::fabs(t[3] - (0.2f + 0.8f * time)) < 0.001f,
               "a flipbook goes from one image to the next");
    }
}

float as_word(std::uint32_t word) {
    float f;
    std::memcpy(&f, &word, sizeof(f));
    return f;
}

// A particle's rows (NebulaParticleShape): this game frame's, and the one before's.
struct ParticleRows {
    std::array<float, 3> now{}, before{}, a{}, b{}, c{}, a0{}, b0{}, c0{};
    std::uint32_t kind = 0, prm = 0xFFFFFFFFu, prm0 = 0xFFFFFFFFu;
    float frame = 0.0f, frame0 = 0.0f;
    void add(std::vector<Texel>& rows) const {
        const auto row = [&](const std::array<float, 3>& v, float w) { rows.push_back({v[0], v[1], v[2], w}); };
        row(now, as_word(kind));
        row(before, as_word(prm));
        row(a, 0.0f);
        row(b, frame);
        row(c, 0.0f);
        row(a0, as_word(prm0));
        row(b0, 0.0f);
        row(c0, frame0);
    }
};

// particle_shapes.hlsl's vertex stage, run a pixel a vertex (x) of a particle (y): its place in the view, where it was,
// its coordinates, its colour, the light it takes, and its place in the picture.
void test_particle_vertex() {
    constexpr const char* kProbe = R"(
float4 probe(NativeVaryings i) {
    ShapeVertexIn v;
    v.vertex = uint(i.pos.x);
    v.instance = uint(i.pos.y);
    const NativeVaryings o = native_vs(v);
#if PROBE == 0
    return o.pos;
#elif PROBE == 1
    return float4(o.was, 0.0);
#elif PROBE == 2
    return o.uv[0];
#elif PROBE == 3
    return o.color;
#else
    return o.uv[2];
#endif
}
)";
    std::array<MaterialShader, 5> probes;
    for (std::size_t n = 0; n < probes.size(); ++n) {
        if (!probes[n].open(kMaterials + "/particle_shapes.hlsl", "#define PROBE " + std::to_string(n), "probe(i)", kProbe)) {
            expect(false, "particle_shapes.hlsl compiles");
            std::cerr << probes[n].error() << '\n';
            return;
        }
    }
    const std::vector<Texel> identity{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    ParticleConstants constants;
    const auto run = [&](std::size_t what, const View& view, const std::vector<Texel>& rows, std::uint32_t vertices, std::uint32_t count) {
        Pixels p;
        p.width = vertices;
        p.height = count;
        probes[what].rows(rows);
        probes[what].view(view);
        return probes[what].draw(p, constants.v);
    };
    const auto stands_at = [](const Texel& t, float x, float y, float z) {
        return std::fabs(t[0] - x) < 0.02f && std::fabs(t[1] - y) < 0.02f && std::fabs(t[2] - z) < 0.02f;
    };

    // A billboard that moves, grows from 1 to 3, turns a quarter, changes colour and runs its coordinates: each half way
    // at the half of the game frame, and its motion's other end at the picture's before.
    ParticleRows quad;
    quad.kind = 1u | (1u << 8);
    quad.before = {100, 0, 0};
    quad.now = {140, 20, 0};
    quad.a0 = {1, 1, 0};
    quad.b0 = {1, 0, 0};
    quad.a = {3, 3, 1};
    quad.b = {0, 0, 0};
    quad.prm0 = 0x000000FFu;
    quad.prm = 0xFF8000FFu;
    quad.frame0 = 2.0f;
    quad.frame = 3.0f;
    constants.row(4, {0, 0.1f, 0, 0});
    constants.row(5, {1, 0, 1, 0});
    constants.row(6, {0, 0, 0, 0});
    std::vector<Texel> rows = identity;
    quad.add(rows);
    View view;
    view.scale[1] = 0.5f;
    view.scale[2] = 0.0f;
    // Corner 0 is (-0, 0) on the first quad's plane less 50 down: quad_place(0) = (0, 0); corner 1 = (50, 0).
    std::vector<Texel> out = run(0, view, rows, 6, 1);
    const float half_turn = std::sqrt(0.5f);
    expect(stands_at(out[0], 120, 10, 0), "a particle is half way at half the game frame");
    expect(stands_at(out[1], 120 + 50 * 2 * half_turn, 10 + 50 * 2 * half_turn, 0), "its size and turn are half way");
    out = run(1, view, rows, 6, 1);
    expect(stands_at(out[1], 150, 0, 0), "its motion starts from the place, size and turn of the picture before");
    out = run(3, view, rows, 6, 1);
    expect(stands_at(out[0], 0.5f, 0.251f, 0), "its colour is half way");
    const float first = run(2, view, rows, 6, 1)[0][0];
    view.scale[1] = 1.0f;
    expect(std::fabs(run(2, view, rows, 6, 1)[0][0] - first) > 0.04f, "its coordinates move between game frames");
    view.scale[1] = 0.0f;
    expect(stands_at(run(0, view, rows, 6, 1)[1], 150, 0, 0), "at the game frame's start it is as it was");

    // A shape in the world turned a half of a right angle keeps its size on the way.
    ParticleRows plane;
    plane.kind = 0u;
    plane.a0 = {1, 0, 0};
    plane.a = {0, 0, 1};
    plane.b0 = plane.b = {0, 1, 0};
    plane.c0 = {0, 0, 1};
    plane.c = {-1, 0, 0};
    rows = identity;
    plane.add(rows);
    view.scale[1] = 0.5f;
    out = run(0, view, rows, 6, 1);
    expect(stands_at(out[1], 50 * half_turn, 0, 50 * half_turn), "a shape turns without shrinking");

    // A stripe through particles on a circle of 100: its curve keeps to the circle between them.
    rows = identity;
    const std::uint32_t points = 7;
    const float apart = 0.6f;
    for (std::uint32_t i = 0; i < points; ++i) {
        ParticleRows on;
        on.kind = 6u | (i == 0 ? 0x400u : 0u) | (i + 2 >= points ? 0x800u : 0u);
        const float angle = apart * static_cast<float>(i);
        on.now = on.before = {100 * std::cos(angle), 100 * std::sin(angle), -5};
        on.a = on.b = {100 * std::cos(angle), 100 * std::sin(angle), 5};
        on.c = on.c0 = {static_cast<float>(i) / 6.0f, 8, 0};
        on.add(rows);
    }
    view.scale[1] = 1.0f;
    out = run(0, view, rows, 48, points - 1);
    float worst_inner = 0.0f, worst_end = 0.0f, gap = 0.0f, farthest = 0.0f;
    for (std::uint32_t i = 0; i + 1 < points; ++i) {
        const Texel& start = out[i * 48u];
        const Texel& end = out[i * 48u + 42u + 2u];
        const float angle = apart * static_cast<float>(i);
        gap = std::max(gap, std::hypot(start[0] - 100 * std::cos(angle), start[1] - 100 * std::sin(angle)));
        gap = std::max(gap, std::hypot(end[0] - 100 * std::cos(angle + apart), end[1] - 100 * std::sin(angle + apart)));
        for (std::uint32_t v = 0; v < 48u; ++v) {
            const float off = std::fabs(std::hypot(out[i * 48u + v][0], out[i * 48u + v][1]) - 100.0f);
            float& worst = i == 0 || i + 2 == points ? worst_end : worst_inner;
            worst = std::max(worst, off);
        }
    }
    farthest = 100.0f * (1.0f - std::cos(apart * 0.5f));
    std::cout << "stripe on a circle of 100: " << worst_inner << " off between particles, " << worst_end << " at its ends; straight pieces " << farthest << '\n';
    expect(gap < 0.01f, "a stripe runs through its particles");
    expect(worst_inner < 0.1f * farthest && worst_end < 0.25f * farthest, "a stripe is a curve between its particles");

    // A line is as wide whichever way it runs, and never thinner than a pixel.
    View flat = particle_view(0u, 400.0f);
    flat.projection[10] = flat.projection[11] = 0.0f;
    const auto width_at = [&](float angle, float half_line, float& alpha) {
        ParticleRows line;
        line.kind = 5u;
        line.now = line.before = {0, 0, -100};
        line.a = line.b = {30 * std::cos(angle), 30 * std::sin(angle), -100};
        line.c = line.c0 = {1, 0, 0};
        rows = identity;
        line.add(rows);
        flat.half_line = half_line;
        const std::vector<Texel> clip = run(0, flat, rows, 6, 1);
        alpha = run(3, flat, rows, 6, 1)[0][3];
        const auto pixel = [&](const Texel& t) { return std::array<float, 2>{t[0] / t[3] * 200.0f, t[1] / t[3] * 200.0f}; };
        const auto a = pixel(clip[0]), b = pixel(clip[1]);
        return std::hypot(a[0] - b[0], a[1] - b[1]);
    };
    float alpha = 0.0f;
    bool even = true;
    for (const float angle : {0.0f, 0.4f, 0.785f, 1.2f, 1.571f, 2.5f}) {
        even = even && std::fabs(width_at(angle, 4.0f, alpha) - 4.0f) < 0.01f && alpha == 1.0f;
    }
    expect(even, "a line is as wide whichever way it runs");
    const float thin = width_at(0.7f, 0.25f, alpha);
    const float pixel_wide = width_at(0.7f, 0.5f, alpha);
    expect(std::fabs(thin - pixel_wide) < 0.001f, "a line is never thinner than its least");
    static_cast<void>(width_at(0.7f, 0.25f, alpha));
    expect(std::fabs(alpha - 0.5f) < 0.001f, "a thinner line shows by as much less");

    // Light: smoke between the eye and the sun is brighter than smoke with the sun behind the eye; in the shade it takes
    // only what comes from all about; what gives its own light takes none.
    rows = identity;
    ParticleRows puff;
    puff.kind = 1u;
    puff.now = puff.before = {0, 0, -200};
    puff.a = puff.a0 = {1, 1, 0};
    puff.b = puff.b0 = {1, 0, 0};
    puff.add(rows);
    View lit = particle_view(8u | 1u, 400.0f);
    const auto light = [&](float way_z, float seen, float scatter) {
        constants.row(23, {1, scatter, 0.5f, 0});
        constants.row(24, {0, 0, way_z, seen});
        constants.row(25, {0.5f, 0.5f, 0.5f, 0});
        constants.row(26, {0.3f, 0.3f, 0.3f, 0});
        return run(4, lit, rows, 6, 1)[0][0];
    };
    const float through = light(-1, 1, 1), front = light(1, 1, 1), shade = light(-1, 0, 1), own = light(-1, 1, 0);
    std::cout << "smoke: the sun behind it " << through << ", behind the eye " << front << ", in the shade " << shade << '\n';
    expect(through > 1.25f * front && front > shade, "smoke scatters the sun on toward the eye");
    expect(front > 0.65f, "white spray with the sun behind the eye is white");
    expect(shade > 0.2f && shade < 0.4f, "smoke in the shade takes the light from all about");
    expect(own == 1.0f, "a sprite that scatters nothing is as painted");

    // White water that faces the eye is a cloud: its depth is its near side's, its fade its half depth below 0. Smoke is a card still.
    constants.row(21, {0, 0, 0, 16});  // its middle at its place (particle_quads.hlsli)
    const auto fade_and_place = [&](float word) {
        constants.row(23, {1, 1, 0.5f, 25});
        constants.row(26, {0.3f, 0.3f, 0.3f, word});
        const Texel at = run(0, lit, rows, 6, 1)[0];
        return std::array<float, 2>{run(4, lit, rows, 6, 1)[0][3], lit.projection[11] / (at[2] / at[3] + lit.projection[10])};
    };
    const auto cloud = fade_and_place(17.0f), smoke = fade_and_place(1.0f), bare = fade_and_place(16.0f);
    std::cout << "a cloud's half depth " << cloud[0] << ", its depth " << cloud[1] << "; smoke " << smoke[0] << ", " << smoke[1] << '\n';
    expect(cloud[0] < -10.0f && std::fabs(cloud[1] - (200.0f + 0.9f * cloud[0])) < 0.5f, "a cloud's depth is its near side's");
    expect(smoke[0] > 0.0f && std::fabs(smoke[1] - 200.0f) < 0.5f, "smoke stands where the game puts it");
    expect(bare[0] >= 0.0f && std::fabs(bare[1] - 200.0f) < 0.5f, "with no copy of the depth to fade by, a cloud stands where the game puts it");
}

// ---- mii_texture.hlsl and mii_face.hlsl

// A face's levels as Game/Mii/MiiFaceLevels.hpp places them: the side of level n and its first pixel.
struct FaceLevel {
    std::uint32_t side, x, y;
};
FaceLevel face_level(std::uint32_t side, std::uint32_t n) {
    const std::uint32_t own = side >> n;
    return n == 0 ? FaceLevel{side, 0, 0} : FaceLevel{own, side - 2 * own, side};
}

std::vector<float> mii_texture_constants(float form, float level, float x, float y) {
    return {1, 0, 0, 1, 0, 0, 0, 1, form, level, x, y};
}

// A face of 256 texels: red bars and a dot where its alpha is 1, green where it is 0.
bool face_ink(float x, float y) {
    const float dx = x - 150.0f, dy = y - 120.0f;
    return dx * dx + dy * dy < 900.0f || (x > 30.0f && x < 60.0f && y > 40.0f && y < 200.0f) || (y > 215.0f && y < 227.0f && x > 70.0f && x < 220.0f);
}

void test_mii_levels() {
    constexpr std::uint32_t side = 256, levels = 6;
    MaterialShader texture, face;
    if (!open(texture, "mii_texture.hlsl") || !open(face, "mii_face.hlsl")) return;
    Sheet drawn{side, side, std::vector<Texel>(side * side)};
    drawn.linear = false;
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const bool ink = face_ink(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
            drawn.texels[y * side + x] = ink ? Texel{1, 0, 0, 1} : Texel{0, 1, 0, 0};
        }
    }
    texture.texture(0, drawn);
    Sheet picture{side, side + side / 2, std::vector<Texel>(side * (side + side / 2))};
    float worst = 0.0f, green = 0.0f;
    for (std::uint32_t n = 0; n < levels; ++n) {
        const FaceLevel level = face_level(side, n);
        Pixels p;
        p.width = level.x + level.side;
        p.height = level.y + level.side;
        const std::vector<Texel> made = texture.draw(p, mii_texture_constants(3, static_cast<float>(n), static_cast<float>(level.x), static_cast<float>(level.y)));
        for (std::uint32_t y = 0; y < level.side; ++y) {
            for (std::uint32_t x = 0; x < level.side; ++x) {
                const Texel& t = made[(level.y + y) * p.width + level.x + x];
                float want = 0.0f;
                for (std::uint32_t k = 0; k < (1u << (2 * n)); ++k) {
                    want += drawn.texels[((y << n) + (k >> n)) * side + (x << n) + (k & ((1u << n) - 1u))][3];
                }
                want /= static_cast<float>(1u << (2 * n));
                worst = std::max({worst, std::fabs(t[3] - want), std::fabs(t[0] - want)});
                green = std::max(green, t[1]);
                picture.texels[(level.y + y) * side + level.x + x] = t;
            }
        }
    }
    expect(worst < 0.0001f && green == 0.0f, "a face's level is the mean of the face under it: " + std::to_string(worst) + ", " + std::to_string(green));

    // The face at any size shows what it covers, its own colour to its edges: a pixel's share of the ink.
    face.texture(0, picture);
    std::vector<float> constants = {0, 0, 0, 1, 3, 0, 0, 3};
    constants.resize(20, 0.0f);
    constants.insert(constants.end(), {1, 1, 1, 1, 0, 0, 0, 0});  // no tint (svc.mii)
    float first_level = 0.0f, all_levels = 0.0f;
    for (const float over : {1.0f, 2.7f, 5.3f, 11.0f, 24.0f}) {
        Pixels p = whole_picture(static_cast<std::uint32_t>(static_cast<float>(side) / over));
        const float step = over / static_cast<float>(side);
        p.step_x[0] = {step, 0};
        p.step_y[0] = {0, step};
        const std::vector<Texel> out = face.draw(p, constants);
        float error = 0.0f, nearest = 0.0f, colour = 0.0f;
        for (std::uint32_t y = 0; y < p.height; ++y) {
            for (std::uint32_t x = 0; x < p.width; ++x) {
                float want = 0.0f;
                for (int k = 0; k < 256; ++k) {
                    want += face_ink((static_cast<float>(x) + (static_cast<float>(k % 16) + 0.5f) / 16.0f) * over,
                                     (static_cast<float>(y) + (static_cast<float>(k / 16) + 0.5f) / 16.0f) * over) ? 1.0f / 256.0f : 0.0f;
                }
                const Texel& t = out[y * p.width + x];
                const bool none = t[0] == MaterialShader::kNothing;
                error += std::fabs((none ? 0.0f : t[3]) - want);
                nearest += std::fabs((face_ink((static_cast<float>(x) + 0.5f) * over, (static_cast<float>(y) + 0.5f) * over) ? 1.0f : 0.0f) - want);
                if (!none) colour = std::max({colour, std::fabs(t[0] - 1.0f), t[1]});
            }
        }
        expect(colour < 0.001f, "a face's ink keeps its colour " + std::to_string(over) + " times smaller: " + std::to_string(colour));
        if (over > 5.0f) {
            all_levels += error;
            first_level += nearest;
        }
    }
    std::cout << "a face made small: " << all_levels << " pixels off with its levels, " << first_level << " without\n";
    expect(all_levels < 0.75f * first_level, "a face made small is its levels");
    // Seen from the side it is read at several places along its long way, so its bars do not run together across it.
    Pixels slanted = whole_picture(64);
    slanted.step_x[0] = {4.0f / 256.0f, 0};
    slanted.step_y[0] = {0, 1.0f / 256.0f};
    slanted.at[0] = {0, 100.0f / 256.0f};
    const std::vector<Texel> out = face.draw(slanted, constants);
    float most = 0.0f;
    for (std::uint32_t x = 0; x < 64; ++x) most = std::max(most, out[10 * 64 + x][0] == MaterialShader::kNothing ? 0.0f : out[10 * 64 + x][3]);
    expect(most > 0.99f, "a bar of a slanted face is whole: " + std::to_string(most));

    // A part 16 times as large is read along its edges: no square steps along a slanted line.
    Sheet part{16, 16, std::vector<Texel>(256)};
    const auto line = [](float x, float y) { return y > 3.0f + 0.45f * x; };
    for (std::uint32_t i = 0; i < 256; ++i) {
        float in = 0.0f;
        for (int k = 0; k < 64; ++k) in += line(static_cast<float>(i % 16) + (static_cast<float>(k % 8) + 0.5f) / 8.0f, static_cast<float>(i / 16) + (static_cast<float>(k / 8) + 0.5f) / 8.0f) ? 1.0f / 64.0f : 0.0f;
        part.texels[i] = {1, 1, 1, in};
    }
    texture.texture(0, part);
    const std::vector<Texel> large = texture.draw(whole_picture(256), mii_texture_constants(0, 0, 0, 0));
    float sharp = 0.0f, blended = 0.0f;
    for (std::uint32_t y = 32; y < 224; ++y) {
        for (std::uint32_t x = 32; x < 224; ++x) {
            const float at_x = (static_cast<float>(x) + 0.5f) / 16.0f, at_y = (static_cast<float>(y) + 0.5f) / 16.0f;
            const float want = line(at_x, at_y) ? 1.0f : 0.0f;
            const float tx = at_x - 0.5f, ty = at_y - 0.5f;
            const std::size_t i = static_cast<std::size_t>(ty) * 16 + static_cast<std::size_t>(tx);
            const float fx = tx - std::floor(tx), fy = ty - std::floor(ty);
            const float four = (part.texels[i][3] * (1 - fx) + part.texels[i + 1][3] * fx) * (1 - fy) + (part.texels[i + 16][3] * (1 - fx) + part.texels[i + 17][3] * fx) * fy;
            const Texel& t = large[y * 256 + x];
            sharp += std::fabs((t[0] == MaterialShader::kNothing ? 0.0f : t[3]) - want);
            blended += std::fabs(four - want);
        }
    }
    std::cout << "a part of a face's edge: " << sharp / 256.0f << " texels off, " << blended / 256.0f << " blended\n";
    expect(sharp < 0.9f * blended, "a face's part is read along its edges");
}

void test_mii_light() {
    MaterialShader shader;
    if (!open(shader, "mii_face.hlsl")) return;
    const auto unit = [](std::array<float, 3> v) {
        const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        return std::array<float, 3>{v[0] / l, v[1] / l, v[2] / l};
    };
    // The set: a key light to the right of the eye, no light 1, the rim's light 2 behind.
    std::vector<Texel> rows(1 + 3 * 4, Texel{0, 0, 0, 0});
    rows[0][0] = 3;
    const auto light = [&](std::size_t n, float level, std::array<float, 3> at) {
        rows[1 + n * 4] = {level, level, level, level};
        rows[3 + n * 4][2] = at[0];
        rows[3 + n * 4][3] = at[1];
        rows[4 + n * 4][0] = at[2];
    };
    const std::array<float, 3> key = unit({1, 0.3f, 0.6f});
    light(0, 160, {key[0] * 1e5f, key[1] * 1e5f, key[2] * 1e5f});
    light(2, 200, {0, 0, -1e5f});
    shader.rows(rows);
    const auto shade = [&](std::array<float, 3> normal, float substance, float form, float chain, std::uint32_t flags, Texel colour = {0.8f, 0.6f, 0.45f, 1.0f}) {
        View view;
        view.flags = flags;
        shader.view(view);
        Pixels p;
        p.color = {0, 0, -100, 0};
        p.color1 = {normal[0], normal[1], normal[2], 0};
        p.q[0] = 0.0f;  // the head's up: +y
        p.w[0] = 1.0f;
        const float material = 165.0f / 255.0f, ambient = 128.0f / 255.0f;
        return shader.draw(p, {colour[0], colour[1], colour[2], 1, form, chain, 0, substance, material, material, material, 1,
                               ambient, ambient, ambient, ambient, 3, 2, 2, 0, 1, 1, 1, 1, 0, 0, 0, 0}).front();
    };
    const auto around = [&](float degrees) {  // from the key light away from it, about the head
        const float a = degrees * 3.14159265f / 180.0f, at = std::atan2(key[0], key[2]) + a;
        return unit({std::sin(at), key[1] * std::cos(a), std::cos(at)});
    };
    // As the game has it, at the pixel: the sum of the lights over the ambient, doubled, and the rim.
    for (const float degrees : {-60.0f, -20.0f, 0.0f, 30.0f, 70.0f, 120.0f}) {
        const std::array<float, 3> n = around(degrees);
        const float facing = std::max(0.0f, n[0] * key[0] + n[1] * key[1] + n[2] * key[2]);
        const float lit = 165.0f / 255.0f * std::min(1.0f, 128.0f / 255.0f + 160.0f / 255.0f * facing);
        const float back = std::clamp(128.0f / 255.0f - 200.0f / 255.0f * n[2], 0.0f, 1.0f);
        const float rim = std::clamp(-89.0f / 255.0f + 246.0f / 255.0f + (64.0f - 246.0f) / 255.0f * back, 0.0f, 1.0f);
        const Texel opaque = shade(n, 0, 0, 2, 0), clear = shade(n, 0, 0, 3, 0);
        expect(std::fabs(opaque[0] - std::min(1.0f, (0.8f + rim) * lit * 2.0f)) < 0.003f && std::fabs(opaque[3] - 128.0f / 255.0f) < 0.001f,
               "the game's light at the pixel, " + std::to_string(degrees) + " degrees from the light: " + std::to_string(opaque[0]));
        expect(std::fabs(clear[1] - std::min(1.0f, 0.6f * lit * 2.0f)) < 0.003f, "and the translucent parts'");
    }
    // Skin under enhanced lighting: as light as the game's where the light falls on it, and past the light's edge its
    // light goes on, red farthest.
    const Texel day = shade(around(0), 0, 0, 3, 2), game = shade(around(0), 0, 0, 3, 0);
    const Texel past = shade(around(95), 0, 0, 3, 2), dark = shade(around(175), 0, 0, 3, 2);
    const Texel past_hard = shade(around(95), 4, 0, 3, 2, {0.8f, 0.6f, 0.45f, 1.0f});
    std::cout << "skin in the light " << day[0] << ' ' << day[1] << ' ' << day[2] << " (the game's " << game[0] << ' ' << game[1] << ' ' << game[2]
              << "), past its edge " << past[0] << ' ' << past[1] << ' ' << past[2] << ", in the dark " << dark[0] << ' ' << dark[1] << ' ' << dark[2] << '\n';
    expect(std::fabs(day[1] - game[1]) < 0.08f && std::fabs(day[2] - game[2]) < 0.08f, "skin in the light is as light as the game's");
    expect(past[0] / dark[0] > past[1] / dark[1] + 0.02f && past[1] / dark[1] > past[2] / dark[2] + 0.01f, "past the light's edge skin is red");
    expect(past[0] > past_hard[0] + 0.02f, "light goes on in skin past its edge");

    // Highlights. Hair's lies across its strands: it fades far slower along the head's round than down the strands.
    const auto highlight = [&](std::array<float, 3> n, float substance) {
        const Texel dull = shade(n, substance, 0, 3, 2, {0.2f, 0.12f, 0.06f, 1.0f});
        return std::pow(dull[2], 2.2f);
    };
    const std::array<float, 3> half_way = unit({key[0], key[1], key[2] + 1.0f});
    const auto turned = [&](float round, float down) {
        const float r = round * 3.14159265f / 180.0f, d = down * 3.14159265f / 180.0f;
        const float at = std::atan2(half_way[0], half_way[2]) + r, high = std::asin(half_way[1]) + d;
        return std::array<float, 3>{std::sin(at) * std::cos(high), std::sin(high), std::cos(at) * std::cos(high)};
    };
    float peak = 0.0f, peak_at = 0.0f, floor = 1.0f;
    for (float d = -45.0f; d <= 45.0f; d += 1.0f) {
        const float h = highlight(turned(0, d), 1);
        if (h > peak) peak = h, peak_at = d;
        floor = std::min(floor, h);
    }
    const float beside = highlight(turned(20, peak_at), 1) - floor, below = std::min(highlight(turned(0, peak_at - 20), 1), highlight(turned(0, peak_at + 20), 1)) - floor;
    std::cout << "hair's highlight: " << peak - floor << " at its height, " << beside << " 20 degrees round the head, " << below << " 20 degrees along the strands\n";
    expect(peak > 1.5f * floor && beside > 2.0f * below, "hair's highlight lies across its strands");
    // Glasses: a small bright spot; skin: a wide faint one.
    const float glass = highlight(half_way, 4), glass_off = highlight(turned(25, 0), 4), skin = highlight(half_way, 0), skin_off = highlight(turned(25, 0), 0);
    std::cout << "highlights: glasses " << glass << " and " << glass_off << " beside it, skin " << skin << " and " << skin_off << '\n';
    expect(glass - glass_off > 4.0f * (skin - skin_off) && skin > skin_off, "glasses shine, skin gleams");
    // The wide target takes what is past white.
    expect(shade(half_way, 4, 0, 3, 6)[0] > 1.0f && shade(half_way, 4, 0, 3, 2)[0] <= 1.0f, "a highlight passes white in the wide target only");
    // Cloth brightens toward its rim.
    const std::array<float, 3> rim_way = unit({0.97f, 0.1f, 0.18f});
    const auto threads = [&](std::array<float, 3> n) { return highlight(n, 2) - std::pow(shade(n, 2, 0, 3, 0, {0.2f, 0.12f, 0.06f, 1.0f})[2], 2.2f); };
    const float at_rim = threads(rim_way), at_middle = threads(half_way);
    std::cout << "the cap's threads: " << at_rim << " at its rim, " << at_middle << " facing\n";
    expect(at_rim > 2.0f * std::max(at_middle, 0.0f) && at_rim > 0.002f, "the cap's cloth is lighter at its rim");
    // The thin lens shows its highlight whole: through a lens that covers a tenth.
    Sheet lens{1, 1, {Texel{1, 1, 1, 0.1f}}};
    shader.texture(0, lens);
    const Texel thin = shade(half_way, 4, 5, 3, 6);
    expect(thin[0] > 1.0f && std::fabs(thin[3] - 0.1f) < 0.001f, "a thin lens shows its highlight");
    // A wide target or not, unlit is as painted.
    expect(shade(half_way, 0, 0, 0, 6)[0] == 0.8f, "an unlit part is its colour");
}

// svc.mii's look (mii_face.hlsl tint_rgba, tint_extra): the colour times the tint moved toward it by the mix, before the
// light, the emissive after it, and a faded part's alpha, whatever its chain and alpha test say.
void test_mii_tint() {
    MaterialShader shader;
    if (!open(shader, "mii_face.hlsl")) return;
    const float k[3] = {0.8f, 0.6f, 0.45f};
    const auto draw = [&](float chain, float alpha_test, std::array<float, 8> look, std::uint32_t flags = 0) {
        View view;
        view.flags = flags;
        shader.view(view);
        Pixels p;
        p.color = {0, 0, -100, 0};
        p.color1 = {0, 0, 1, 0};
        p.w[0] = 1.0f;
        std::vector<float> c = {k[0], k[1], k[2], 1, 0, chain, alpha_test, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 2, 0};
        c.insert(c.end(), look.begin(), look.end());
        return shader.draw(p, c).front();
    };
    const std::array<float, 8> none{1, 1, 1, 1, 0, 0, 0, 0};
    const Texel plain = draw(0, 0, none);
    expect(plain[0] == k[0] && plain[1] == k[1] && plain[2] == k[2] && plain[3] == 1.0f, "no tint is the part's colour, bit for bit");
    expect(draw(2, 1, none)[3] == 128.0f / 255.0f, "no tint keeps the holder's alpha");
    const float tint[3] = {0.5f, 1.0f, 0.25f}, mix = 0.6f;
    const Texel tinted = draw(0, 0, {tint[0], tint[1], tint[2], 1, 0.1f, 0.0f, 0.2f, mix});
    const float glow[3] = {0.1f, 0.0f, 0.2f};
    bool formula = true;
    for (int c = 0; c < 3; ++c) {
        formula &= std::fabs(tinted[c] - (k[c] * tint[c] * (1 - mix) + tint[c] * mix + glow[c])) < 0.002f;
    }
    expect(formula, "a tinted part is its colour times the tint, moved toward it, and its own light: " + std::to_string(tinted[0]));
    for (const float chain : {0.0f, 2.0f, 3.0f}) {
        const Texel faded = draw(chain, 1, {1, 1, 1, 0.35f, 0, 0, 0, 0});
        expect(std::fabs(faded[3] - 0.35f) < 0.001f, "a faded part's alpha is its opacity, under chain " + std::to_string(chain) + ": " + std::to_string(faded[3]));
    }
}

// ---- fur.hlsl: the enhanced shells' highlight (W4d). A strand lying across the view (T = +x), one light at 60 degrees
// from it (T.L = 0.5) in the plane of the strand and the eye; the eye swept through that plane. Kajiya and Kay's cone:
// the strand mirrors the light into the eyes on T.V = -T.L, the half vector square to the strand; the retro direction
// (the eye at the light, T.V = T.L) shows the lobe's sine of 60 degrees to the 48th, nearly nothing. The value at the
// peak is the traced fur's lobe (rt_fur.hlsli): pi / (kFurLobeArea x 4 h.v) by the skin's side, half wrapped.
void test_fur_highlight() {
    constexpr const char* kProbe = R"(
float4 probe(NativeVaryings i) {
    const float3 strand = float3(1.0, 0.0, 0.0);
    const float3 view = normalize(i.color.xyz);
    return float4(fur_one_kk(0u, float3(0.0, 0.0, 0.0), strand, view, strand, true), fur_one_kk(0u, float3(0.0, 0.0, 0.0), strand, view, strand, false).x);
}
)";
    MaterialShader shader;
    if (!shader.open(kMaterials + "/fur.hlsl", "", "probe(i)", kProbe)) {
        expect(false, "fur.hlsl compiles with the traced fur's lobe: " + shader.error());
        return;
    }
    // Light 0: colour 255, no distance or spot falloff (cosine and distance rows 1, 0, 0), at T.L = 0.5 far away.
    std::vector<Texel> rows(1 + 4, Texel{0, 0, 0, 0});
    rows[0][0] = 1;
    rows[1] = {255.0f, 255.0f, 255.0f, 255.0f};
    rows[2] = {1.0f, 0.0f, 0.0f, 1.0f};
    const float lx = 0.5f, lz = std::sqrt(0.75f);
    rows[3] = {0.0f, 0.0f, lx * 1e5f, 0.0f};
    rows[4] = {lz * 1e5f, 1.0f, 0.0f, 0.0f};
    shader.rows(rows);
    const auto shine = [&](float degrees) {
        const float b = degrees * 3.14159265f / 180.0f;
        Pixels p;
        p.color = {std::sin(b), 0.0f, std::cos(b), 0.0f};
        return shader.draw(p, std::vector<float>(64, 0.0f)).front();
    };
    float peak = 0.0f, peak_at = 0.0f;
    for (float d = -80.0f; d <= 80.0f; d += 0.5f) {
        const float s = shine(d)[0];
        if (s > peak) peak = s, peak_at = d;
    }
    const float retro = shine(30.0f)[0], mirror = shine(-30.0f)[0];
    const float want = 255.0f * 3.14159265f / (2.2385f * 4.0f * std::sqrt(0.75f)) * 0.75f;
    std::cout << "fur's highlight: its peak " << peak << " at " << peak_at << " degrees (the mirror cone at -30), " << retro << " toward the light at +30; the diffuse "
              << shine(-30.0f)[3] << '\n';
    // The lobe's 1 / (4 h.v) leans the peak a little past the cone (about 1.4 degrees here); the retro form peaked 60 away.
    expect(std::fabs(peak_at + 30.0f) <= 3.0f, "fur: the highlight peaks on the strand's mirror cone, the half vector square to it: " + std::to_string(peak_at));
    expect(retro < 0.01f * mirror, "fur: no highlight back toward the light (the retro direction)");
    expect(std::fabs(mirror - want) < 2e-3f * want, "fur: the peak is the traced fur's normalised lobe: " + std::to_string(mirror) + " of " + std::to_string(want));
    expect(std::fabs(shine(-30.0f)[3] - 255.0f * std::sqrt(0.75f) * 0.75f) < 0.05f, "fur: the diffuse share is the strand's sine to the light, half wrapped");
}

// ---- silhouette_rim.hlsl: the player's body behind a surface in the enhanced and traced looks (W4d). The eye at the
// origin looking down -z at a sphere's front: its normals turn from facing the eye at its middle to square to the view
// at its silhouette. The colour is the share of the hiding surface's own light the rim adds (the pass multiplies it by the
// colour already there): pow(1 - |N.V|, exponent) of it, all at the edge, nearly none where he faces the eye, and never
// more than the surface's light once over. The alpha is not blended.
void test_silhouette_rim() {
    constexpr const char* kProbe = R"(
float4 probe(NativeVaryings i) {
    i.uv[0] = float4(i.color1.xyz, 0.0);
    i.fog_eye = float3(i.color1.w, 0.0, -10.0);
    i.color = material.color;
    return material_color(i);
}
)";
    MaterialShader shader;
    if (!shader.open(kMaterials + "/silhouette_rim.hlsl", "", "probe(i)", kProbe)) {
        expect(false, "silhouette_rim.hlsl compiles: " + shader.error());
        return;
    }
    // The constants as SilhouetteRim.hpp gives them: the share 0.55 0.78 1, all of it at the edge, exponent 2, core 0.04.
    const std::vector<float> constants = {0.55f, 0.78f, 1.0f, 1.0f, 2.0f, 0.04f, 0.0f, 0.0f};
    const auto rim_by = [&](const std::vector<float>& rows, float degrees) {  // the normal turned from the eye by `degrees`, the place on the view's axis
        const float a = degrees * 3.14159265f / 180.0f;
        Pixels p;
        p.color1 = {std::sin(a), 0.0f, std::cos(a), 0.0f};
        return shader.draw(p, rows).front();
    };
    const auto rim = [&](float degrees) { return rim_by(constants, degrees); };
    const Texel centre = rim(0.0f), half_way = rim(45.0f), edge = rim(88.0f), grazing = rim(80.0f);
    const float expect_edge = 0.04f + 0.96f * std::pow(1.0f - std::cos(88.0f * 3.14159265f / 180.0f), 2.0f);
    std::cout << "silhouette rim, blue: " << centre[2] << " facing the eye, " << half_way[2] << " at 45 degrees, " << grazing[2] << " at 80, " << edge[2]
              << " at its edge; its light there " << edge[0] << ' ' << edge[1] << ' ' << edge[2] << '\n';
    expect(edge[2] > 3.0f * centre[2] && edge[2] > half_way[2] && half_way[2] > centre[2], "the rim is brighter at the silhouette's edge than where it faces the eye (rim_edge > 3 rim_center)");
    expect(std::fabs(edge[2] - expect_edge) < 1e-4f && std::fabs(centre[2] - 0.04f) < 1e-5f, "the rim is the Fresnel term of the normal: " + std::to_string(edge[2]));
    expect(std::fabs(edge[0] - 0.55f * expect_edge) < 1e-4f && std::fabs(edge[1] - 0.78f * expect_edge) < 1e-4f, "the rim keeps its colour's shares");
    expect(edge[0] <= 1.0f && edge[1] <= 1.0f && edge[2] <= 1.0f, "the rim adds no more than the surface's own light");
    // A strength past one is held at one: the surface never shows more than twice its light.
    std::vector<float> strong = constants;
    strong[3] = 4.0f;
    expect(rim_by(strong, 88.0f)[2] <= 1.0f, "a stronger rim adds no more than the surface's own light either");
    // A normal facing away (a back face the culling would drop) shows the same share as its mirror: |N.V|.
    Pixels back;
    back.color1 = {0.0f, 0.0f, -1.0f, 0.0f};
    expect(std::fabs(shader.draw(back, constants).front()[2] - centre[2]) < 1e-6f, "the rim reads |N.V|");
}


// ---- snow_field.hlsl and snow_surface.hlsl: a snow floor's GPU height field in the enhanced and traced looks (W4d).
namespace snow = galaxy::pbr;

// A height as the field's 8-bit target keeps it (snow_pack's channels rounded to 255ths), and back.
Texel snow_texel(float h) {
    const snow::float2 packed = snow::snow_pack(h);
    return {std::round(packed.x * 255.0f) / 255.0f, std::round(packed.y * 255.0f) / 255.0f, 0.0f, 1.0f};
}
float snow_height_of(const Texel& t) { return snow::snow_unpack(std::round(t[0] * 255.0f) / 255.0f, std::round(t[1] * 255.0f) / 255.0f); }

// One pass of snow_field.hlsl over the whole field: the last field (or none), the game's coarse field (flat at `coarse`
// unless `coarse_sheet` names one), the stamps.
std::vector<float> snow_pass(MaterialShader& shader, const std::vector<Texel>* last, float coarse, float rise, const std::vector<snow::SnowStamp>& stamps,
                             const Sheet* coarse_sheet = nullptr) {
    const std::uint32_t side = snow::kSnowFieldSide;
    Sheet field{side, side, last != nullptr ? *last : std::vector<Texel>(std::size_t{side} * side, Texel{0, 0, 0, 1})};
    field.linear = false;
    shader.texture(0, field);
    Sheet flat{4, 4, std::vector<Texel>(16, Texel{1, 1, 1, coarse / 255.0f})};
    shader.texture(1, coarse_sheet != nullptr ? *coarse_sheet : flat);
    std::vector<float> constants(4 + 32 * 4, 0.0f);
    constants[0] = last == nullptr ? 1.0f : 0.0f;
    constants[1] = rise;
    constants[2] = static_cast<float>(stamps.size());
    constants[3] = 16.0f;
    for (std::size_t k = 0; k < stamps.size(); ++k) {
        const float row[8] = {stamps[k].ends.x, stamps[k].ends.y, stamps[k].ends.z, stamps[k].ends.w,
                              stamps[k].shape.x, stamps[k].shape.y, stamps[k].shape.z, stamps[k].shape.w};
        std::copy(row, row + 8, constants.begin() + 4 + static_cast<std::ptrdiff_t>(k) * 8);
    }
    Pixels p;
    p.width = p.height = side;
    p.step_x[0] = {1.0f / side, 0.0f};
    p.step_y[0] = {0.0f, 1.0f / side};
    const std::vector<Texel> out = shader.draw(p, constants);
    std::vector<float> heights(out.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        heights[i] = snow_height_of(out[i]);
    }
    return heights;
}

std::vector<Texel> snow_texels(const std::vector<float>& heights) {
    std::vector<Texel> out(heights.size());
    for (std::size_t i = 0; i < heights.size(); ++i) out[i] = snow_texel(heights[i]);
    return out;
}

void test_snow_field() {
    MaterialShader shader;
    if (!open(shader, "snow_field.hlsl")) return;
    constexpr std::uint32_t side = snow::kSnowFieldSide;
    const auto at = [&](const std::vector<float>& f, float u, float v) {
        const std::uint32_t x = std::min(side - 1u, static_cast<std::uint32_t>(u * side)), y = std::min(side - 1u, static_cast<std::uint32_t>(v * side));
        return f[std::size_t{y} * side + x];
    };
    // Every height round trips through the target's two 8-bit channels to a 255th of a unit.
    float worst = 0.0f;
    for (float h = 0.0f; h <= 255.0f; h += 0.0371f) worst = std::max(worst, std::fabs(snow_height_of(snow_texel(h)) - h));
    expect(worst <= 0.5f / 255.0f + 1e-5f, "snow: a height round trips through its two channels to half a 255th: " + std::to_string(worst));

    // A field that starts is the game's.
    const std::vector<float> fresh = snow_pass(shader, nullptr, 150.0f, 1.0f, {});
    expect(std::all_of(fresh.begin(), fresh.end(), [](float h) { return std::fabs(h - 150.0f) < 1e-3f; }), "snow: a field starts as the game's");

    // A walk across the middle (the player's: all the snow under the feet, a rim of 16 aside).
    snow::SnowStamp walk;
    walk.ends = {0.44f, 0.5f, 0.56f, 0.5f};
    walk.shape = {0.04f, 600.0f, 16.0f, static_cast<float>(snow::kSnowStampWalk)};
    const std::vector<float> walked = snow_pass(shader, nullptr, 150.0f, 1.0f, {walk});
    // The same text on the CPU at every texel.
    float apart = 0.0f;
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / side, v = (static_cast<float>(y) + 0.5f) / side;
            const float want = snow::snow_stamped(150.0f, u, v, walk, 150.0f);
            apart = std::max(apart, std::fabs(walked[std::size_t{y} * side + x] - std::round(want * 255.0f) / 255.0f));
        }
    }
    expect(apart < 1.01f / 255.0f, "snow: the GPU's walk is the shared text's at every texel: " + std::to_string(apart));
    // Its section across the walk: the floor, the wall, the rim's crest a quarter radius past the edge, the fresh snow.
    const float floor_ = at(walked, 0.5f, 0.5f), wall = at(walked, 0.5f, 0.5f + 0.04f * 0.9f), edge = at(walked, 0.5f, 0.5f + 0.04f * 1.02f);
    const float crest = at(walked, 0.5f, 0.5f + 0.04f * 1.25f), past = at(walked, 0.5f, 0.5f + 0.04f * 2.2f);
    std::cout << "snow: a walk's section " << floor_ << " at its middle, " << wall << " up its wall, " << edge << " at its edge, " << crest << " at the rim's crest, "
              << past << " past it\n";
    expect(floor_ == 0.0f && wall > floor_ && wall < 150.0f && crest > 160.0f && crest <= 166.0f + 1e-3f && std::fabs(past - 150.0f) < 0.5f,
           "snow: a stamp deepens the field to its floor, a wall rises to a rim above the fresh snow, then the fresh snow");
    // The rim's gradient: up from the edge to the crest, down past it.
    bool rising = true, falling = true;
    for (float d = 1.02f; d < 1.24f; d += 0.02f) rising = rising && at(walked, 0.5f, 0.5f + 0.04f * (d + 0.02f)) >= at(walked, 0.5f, 0.5f + 0.04f * d) - 1e-3f;
    for (float d = 1.3f; d < 2.0f; d += 0.05f) falling = falling && at(walked, 0.5f, 0.5f + 0.04f * (d + 0.05f)) <= at(walked, 0.5f, 0.5f + 0.04f * d) + 1e-3f;
    expect(rising && falling, "snow: the rim rises to its crest and falls past it");

    // A dig (the game's doErase): (1 - d^2)^2 of its amount, no rim.
    snow::SnowStamp dig;
    dig.ends = {0.25f, 0.25f, 0.25f, 0.25f};
    dig.shape = {0.05f, 100.0f, 0.0f, static_cast<float>(snow::kSnowStampDig)};
    const std::vector<float> dug = snow_pass(shader, nullptr, 150.0f, 1.0f, {dig});
    const float dig_half = at(dug, 0.25f + 0.025f, 0.25f), dig_want = 150.0f - 100.0f * (1.0f - 0.25f) * (1.0f - 0.25f);
    expect(std::fabs(at(dug, 0.25f, 0.25f) - 50.0f) < 0.6f && std::fabs(dig_half - dig_want) < 2.0f && std::fabs(at(dug, 0.25f + 0.06f, 0.25f) - 150.0f) < 1e-3f,
           "snow: a dig takes the game's falloff: " + std::to_string(dig_half) + " of " + std::to_string(dig_want));

    // Kept from pass to pass: the walked field read again, nothing to press and nothing to rise, is the same texel for texel.
    const std::vector<Texel> kept_in = snow_texels(walked);
    const std::vector<float> kept = snow_pass(shader, &kept_in, 150.0f, 0.0f, {});
    expect(std::equal(kept.begin(), kept.end(), walked.begin(), [](float a, float c) { return std::fabs(a - c) < 1e-4f; }), "snow: the field is kept from pass to pass");
    // Settling toward the game's: a print rises by `rise` a pass, never past the game's; a rim stays within 16 of it.
    const std::vector<float> risen = snow_pass(shader, &kept_in, 150.0f, 1.0f, {});
    expect(std::fabs(at(risen, 0.5f, 0.5f) - 1.0f) < 1e-3f && std::fabs(at(risen, 0.9f, 0.9f) - 150.0f) < 1e-3f &&
               std::fabs(at(risen, 0.5f, 0.5f + 0.04f * 1.25f) - crest) < 1e-3f,
           "snow: the field rises toward the game's by its rise a pass, the rim kept");
    const std::vector<float> sunk = snow_pass(shader, &kept_in, 140.0f, 1.0f, {});
    expect(std::fabs(at(sunk, 0.5f, 0.5f + 0.04f * 1.25f) - 156.0f) < 1e-3f && std::fabs(at(sunk, 0.9f, 0.9f) - 150.0f) < 1e-3f,
           "snow: the field never stands more than its rim above the game's");

    // Sixteen stamps in a pass are the CPU's sixteen in order (a walk over its own trench, digs over walks).
    std::vector<snow::SnowStamp> many;
    for (std::uint32_t k = 0; k < snow::kSnowStampsMost; ++k) {
        snow::SnowStamp s;
        const float t = static_cast<float>(k) / 16.0f;
        s.ends = {0.2f + 0.6f * t, 0.3f + 0.1f * t, 0.24f + 0.6f * t, 0.32f + 0.1f * t};
        s.shape = {0.02f + 0.01f * (k % 3), 30.0f + 40.0f * (k % 4), (k % 2) * 12.0f, static_cast<float>(k % 5 == 4 ? snow::kSnowStampDig : snow::kSnowStampWalk)};
        many.push_back(s);
    }
    const std::vector<float> pressed = snow_pass(shader, &kept_in, 150.0f, 1.0f, many);
    float many_apart = 0.0f;
    for (std::uint32_t y = 0; y < side; y += 3) {
        for (std::uint32_t x = 0; x < side; x += 3) {
            const float u = (static_cast<float>(x) + 0.5f) / side, v = (static_cast<float>(y) + 0.5f) / side;
            float h = snow::snow_settled(walked[std::size_t{y} * side + x], 150.0f, 1.0f, 16.0f);
            for (const snow::SnowStamp& s : many) h = snow::snow_stamped(h, u, v, s, 150.0f);
            many_apart = std::max(many_apart, std::fabs(pressed[std::size_t{y} * side + x] - std::round(h * 255.0f) / 255.0f));
        }
    }
    expect(many_apart < 1.01f / 255.0f, "snow: sixteen stamps in a pass are pressed in order: " + std::to_string(many_apart));
}

// The snow's light: a floor seen from above and ahead, its field flat or carved, one light.
struct SnowScene {
    float light[3] = {0.0f, 1.0f, 0.0f};  // toward the light (eye space)
    float height = 150.0f;
    float fill = 0.6f, through = 0.5f, glint = 0.6f;
    float pixel = 1.0f / 512.0f;          // the field's coordinate a pixel
    float extent = 256.0f;                // world units across the field
};

constexpr const char* kSnowProbe = R"(
float4 probe(NativeVaryings i) {
    // The floor below the eye, across +x, along -z, up +y; a pixel's place from its field coordinate.
    const float2 p = i.uv[0].xy;
    const float extent = i.color.x, below = i.color.y, ahead = i.color.z;
    const float3 eye = float3((p.x - 0.5) * extent, -below, -ahead - (p.y - 0.5) * extent);
    i.uv[1] = float4(1.0, 0.0, 0.0, eye.x);
    i.uv[2] = float4(0.0, 0.0, -1.0, eye.y);
    i.uv[3] = float4(0.0, 1.0, 0.0, eye.z);
    i.uv[4] = float4(0.0, 0.0, 0.0, 0.0);
    // The draw's light set is named in the vertex stage; the pixel stage starts with none and takes it from the varyings.
    g_light_base = 5u;
    NativeVertex vertex = (NativeVertex)0;
    NativeVaryings out_ = (NativeVaryings)0;
    material_vertex(vertex, out_);
    i.uv[0].z = out_.uv[0].z;
    g_light_base = 0u;
    return material_color(i);
}
)";

std::vector<Texel> snow_shade(MaterialShader& shader, const SnowScene& s, const std::vector<float>* heights = nullptr, std::uint32_t pixels = 64,
                              float start_u = 0.25f, float start_v = 0.25f) {
    const std::uint32_t side = snow::kSnowFieldSide;
    Sheet field{side, side, heights != nullptr ? snow_texels(*heights) : std::vector<Texel>(std::size_t{side} * side, snow_texel(s.height))};
    shader.texture(0, field);
    // The draw's set, at row 5: light 0 white (255), no falloff, far along `light`. At row 0, where a stage that never took
    // the set's place would read, a green one: the game's snow was mint from reading there.
    std::vector<Texel> rows(5 + 1 + 4, Texel{0, 0, 0, 0});
    rows[5][0] = 1;
    rows[6] = {255.0f, 255.0f, 255.0f, 255.0f};
    rows[7] = {1.0f, 0.0f, 0.0f, 1.0f};
    rows[8] = {0.0f, 0.0f, s.light[0] * 1e6f, s.light[1] * 1e6f};
    rows[9] = {s.light[2] * 1e6f, 1.0f, 0.0f, 0.0f};
    std::copy(rows.begin() + 5, rows.end(), rows.begin());
    rows[1] = {0.0f, 255.0f, 0.0f, 255.0f};
    shader.rows(rows);
    std::vector<float> c(32, 0.0f);
    const float layer[32] = {0.86f, 0.86f, 0.98f, 1.0f, 141.0f, 0.3f, s.extent / side, s.extent / side, 0.42f, 0.46f, 0.55f, s.fill, s.through, s.glint, 0.0f, s.extent,
                             1.0f, 0.0f, 0.0f, s.extent, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    std::copy(layer, layer + 32, c.begin());
    Pixels p;
    p.width = p.height = pixels;
    p.at[0] = {start_u, start_v};
    p.step_x[0] = {s.pixel, 0.0f};
    p.step_y[0] = {0.0f, s.pixel};
    p.color = {s.extent, 300.0f, 400.0f, 0.0f};
    return shader.draw(p, c);
}

void test_snow_surface() {
    MaterialShader shader;
    if (!shader.open(kMaterials + "/snow_surface.hlsl", "", "probe(i)", kSnowProbe)) {
        expect(false, "snow_surface.hlsl compiles: " + shader.error());
        return;
    }
    const auto unit = [](float x, float y, float z) {
        const float l = std::sqrt(x * x + y * y + z * z);
        return std::array<float, 3>{x / l, y / l, z / l};
    };
    const auto set_light = [](SnowScene& s, std::array<float, 3> l) { s.light[0] = l[0], s.light[1] = l[1], s.light[2] = l[2]; };
    const auto average = [](const std::vector<Texel>& t, std::size_t c) {
        double sum = 0.0;
        for (const Texel& x : t) sum += x[c];
        return static_cast<float>(sum / static_cast<double>(t.size()));
    };
    // Drawn where the field stands above the layer's threshold (141), nothing where it does not.
    SnowScene above, below;
    below.height = 120.0f;
    expect(snow_shade(shader, above, nullptr, 4).front()[3] == 1.0f && snow_shade(shader, below, nullptr, 4).front()[0] == MaterialShader::kNothing,
           "snow: a layer is drawn where the field stands above its threshold and nowhere else");

    // Lit by the draw's own white light: a white layer in full light stays about as red as it is green.
    SnowScene white;
    set_light(white, unit(0.0f, 1.0f, 0.0f));
    white.through = 0.0f, white.glint = 0.0f;
    const Texel own = snow_shade(shader, white, nullptr, 4).front();
    std::cout << "snow: under the draw's white light " << own[0] << ' ' << own[1] << ' ' << own[2] << '\n';
    expect(own[0] > 0.9f * own[1] && own[0] > 1.0f, "snow: the floor is lit by the draw's own light set, not by what lies at the rows' start");

    // The cool fill: a floor the light does not reach (it is under the horizon) gains the sky scattered blue; in full light none.
    SnowScene dark;
    set_light(dark, unit(0.3f, -0.4f, 0.2f));
    dark.through = 0.0f, dark.glint = 0.0f;
    SnowScene dark_plain = dark;
    dark_plain.fill = 0.0f;
    const Texel lifted = snow_shade(shader, dark, nullptr, 4).front(), plain = snow_shade(shader, dark_plain, nullptr, 4).front();
    SnowScene day = dark;
    set_light(day, unit(0.0f, 1.0f, 0.0f));
    SnowScene day_plain = day;
    day_plain.fill = 0.0f;
    const Texel day_lit = snow_shade(shader, day, nullptr, 4).front(), day_bare = snow_shade(shader, day_plain, nullptr, 4).front();
    std::cout << "snow: in shadow " << plain[0] << ' ' << plain[1] << ' ' << plain[2] << ", with its fill " << lifted[0] << ' ' << lifted[1] << ' ' << lifted[2]
              << "; in the light " << day_bare[0] << ' ' << day_lit[0] << '\n';
    expect(lifted[2] - plain[2] > 0.15f && lifted[2] - plain[2] > 1.5f * (lifted[0] - plain[0]) && std::fabs(lifted[2] - plain[2] - 0.6f * 0.55f) < 2e-3f,
           "snow: subsurface fill lifts the shadow, cool");
    expect(std::fabs(day_lit[2] - day_bare[2]) < 1e-4f, "snow: no fill where the light falls");
    // The light through a thin edge: looking toward a light just under the horizon beyond the floor, warm.
    SnowScene back = dark;
    set_light(back, unit(0.0f, -0.08f, -1.0f));
    back.fill = 0.0f;
    SnowScene back_plain = back;
    back.through = 0.5f;
    const Texel glow = snow_shade(shader, back, nullptr, 4).front(), unglowed = snow_shade(shader, back_plain, nullptr, 4).front();
    std::cout << "snow: against the light " << unglowed[0] << ' ' << unglowed[1] << ' ' << unglowed[2] << ", with the light through it " << glow[0] << ' ' << glow[1] << ' '
              << glow[2] << '\n';
    expect(glow[0] - unglowed[0] > 0.05f && glow[0] - unglowed[0] > glow[2] - unglowed[2] + 0.02f, "snow: backlit snow lets warm light through");

    // The field's own normal: a carved print lights its walls by their facing (the sun from +x: the wall facing it is
    // lighter than the one turned away).
    std::vector<float> carved(std::size_t{snow::kSnowFieldSide} * snow::kSnowFieldSide, 150.0f);
    snow::SnowStamp print;
    print.ends = {0.5f, 0.5f, 0.5f, 0.5f};
    print.shape = {0.06f, 600.0f, 16.0f, static_cast<float>(snow::kSnowStampWalk)};
    for (std::uint32_t y = 0; y < snow::kSnowFieldSide; ++y) {
        for (std::uint32_t x = 0; x < snow::kSnowFieldSide; ++x) {
            carved[std::size_t{y} * snow::kSnowFieldSide + x] =
                snow::snow_stamped(150.0f, (x + 0.5f) / snow::kSnowFieldSide, (y + 0.5f) / snow::kSnowFieldSide, print, 150.0f);
        }
    }
    SnowScene side_lit = day;
    set_light(side_lit, unit(1.0f, 0.6f, 0.0f));
    side_lit.fill = 0.0f;
    // The rim past its crest (1.4 radii) slopes down outward: on the print's +x side it faces the light, on its -x side it
    // is turned from it. (The print's floor and walls stand under the threshold: this layer draws none of them.)
    const float rim_facing = snow_shade(shader, side_lit, &carved, 1, 0.5f + 0.06f * 1.4f, 0.5f).front()[0];
    const float rim_turned = snow_shade(shader, side_lit, &carved, 1, 0.5f - 0.06f * 1.4f, 0.5f).front()[0];
    const float flat_lit = snow_shade(shader, side_lit, &carved, 1, 0.9f, 0.5f).front()[0];
    std::cout << "snow: a print's rim " << rim_facing << " facing the light, " << rim_turned << " turned from it, the flat snow " << flat_lit << '\n';
    expect(rim_facing > flat_lit + 0.1f && flat_lit > rim_turned + 0.1f, "snow: the field's own normals light the rim by its facing");

    // Glints. Fine pixels (a fifth of a cell) show single facets that move with the view; coarse ones (three cells) show their
    // mean, the same at every pixel, so nothing flickers. The GPU's are the shared text's.
    SnowScene sparkle = day;
    set_light(sparkle, unit(0.2f, 0.9f, -0.3f));
    sparkle.fill = 0.0f, sparkle.through = 0.0f, sparkle.glint = 1.0f;
    SnowScene matte = sparkle;
    matte.glint = 0.0f;
    // 0.3 units a pixel (a fifth of a cell), 512 pixels: 153.6 units a side.
    sparkle.pixel = matte.pixel = 0.3f / sparkle.extent;
    const std::vector<Texel> fine = snow_shade(shader, sparkle, nullptr, 512), fine_matte = snow_shade(shader, matte, nullptr, 512);
    SnowScene moved = sparkle;
    set_light(moved, unit(0.32f, 0.9f, -0.36f));
    SnowScene moved_matte = moved;
    moved_matte.glint = 0.0f;
    const std::vector<Texel> fine_moved = snow_shade(shader, moved, nullptr, 512), fine_moved_matte = snow_shade(shader, moved_matte, nullptr, 512);
    // A pixel glints where its light is a quarter of the brightest facet's or more.
    float strongest = 0.0f;
    for (std::size_t i = 0; i < fine.size(); ++i) strongest = std::max(strongest, fine[i][1] - fine_matte[i][1]);
    const float bright = 0.25f * strongest;
    std::size_t lit_a = 0, lit_b = 0, both = 0;
    for (std::size_t i = 0; i < fine.size(); ++i) {
        const float a = fine[i][1] - fine_matte[i][1], c = fine_moved[i][1] - fine_moved_matte[i][1];
        lit_a += a > bright, lit_b += c > bright, both += a > bright && c > bright;
    }
    std::cout << "snow: glints at a fifth of a cell a pixel: " << lit_a << " pixels lit (brightest " << strongest << "), " << lit_b << " with the light moved, " << both
              << " in both\n";
    expect(lit_a > 20 && lit_b > 20 && both * 2 < std::min(lit_a, lit_b), "snow: glints are single facets that move with the view");
    // The same ground at 4.5 units a pixel (three cells): 34 pixels, 153 units.
    SnowScene far_ = sparkle, far_matte = matte;
    far_.pixel = far_matte.pixel = 4.5f / far_.extent;
    constexpr std::uint32_t kFar = 34;
    const std::vector<Texel> coarse = snow_shade(shader, far_, nullptr, kFar), coarse_matte = snow_shade(shader, far_matte, nullptr, kFar);
    // Neighbour to neighbour: far glints change as smoothly as the view does; near ones jump facet to facet.
    const auto jumps = [](const std::vector<Texel>& g, const std::vector<Texel>& m, std::uint32_t w) {
        float most = 0.0f, top = 0.0f;
        for (std::uint32_t y = 0; y < w; ++y) {
            for (std::uint32_t x = 0; x + 1 < w; ++x) {
                const std::size_t i = std::size_t{y} * w + x;
                most = std::max(most, std::fabs((g[i + 1][1] - m[i + 1][1]) - (g[i][1] - m[i][1])));
                top = std::max(top, g[i][1] - m[i][1]);
            }
        }
        return most / std::max(top, 1e-6f);
    };
    const float far_jump = jumps(coarse, coarse_matte, kFar), near_jump = jumps(fine, fine_matte, 512);
    std::cout << "snow: the largest step between neighbours, a share of the brightest: " << near_jump << " near, " << far_jump << " far\n";
    expect(far_jump < 0.05f && near_jump > 8.0f * far_jump, "snow: far glints settle into their mean, smooth from pixel to pixel (no aliasing)");
    // The mean is what the facets come to: over the same ground the near glints sum to the far ones within a factor of two.
    const float fine_mean = average(fine, 1) - average(fine_matte, 1), coarse_mean = average(coarse, 1) - average(coarse_matte, 1);
    std::cout << "snow: the glints' light over the same ground " << fine_mean << " near, " << coarse_mean << " far\n";
    expect(coarse_mean > 0.01f && fine_mean > 0.5f * coarse_mean && fine_mean < 2.0f * coarse_mean, "snow: near and far glints come to the same light");
}
}  // namespace

int main() {
    test_snow_field();
    test_snow_surface();
    test_silhouette_rim();
    test_fur_highlight();
    test_mii_levels();
    test_mii_light();
    test_mii_tint();
    test_particle_pixel();
    test_particle_vertex();
    test_movie();
    test_movie_scaling();
    test_text();
    test_picture();
    test_icon();
    if (failures == 0) std::cout << "material shaders: all passed\n";
    return failures == 0 ? 0 : 1;
}
