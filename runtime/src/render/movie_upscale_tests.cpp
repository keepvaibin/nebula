// SPDX-License-Identifier: GPL-3.0-only
// Tests of the movie pass and the movie cadence (movie_upscale.h): the colour (MV1), the upscale, its anti-ringing and
// the blue-noise dither (MV2), the pass's constants against its shader, and the frame each picture shows against the
// sound on fixed and variable refreshes (MV3-MV5).
#include "galaxy/render/movie_upscale.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace galaxy::render;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

bool close_to(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

// R'G'B' (0..1) to codes / 255 of a matrix and range: the encoder's arithmetic, written out from BT.601 / BT.709.
std::array<float, 3> encode(YcbcrMatrix matrix, YcbcrRange range, float r, float g, float b) {
    const double kr = matrix == YcbcrMatrix::Bt709 ? 0.2126 : 0.299;
    const double kb = matrix == YcbcrMatrix::Bt709 ? 0.0722 : 0.114;
    const double y = kr * r + (1.0 - kr - kb) * g + kb * b;
    const double pb = 0.5 * (b - y) / (1.0 - kb);
    const double pr = 0.5 * (r - y) / (1.0 - kr);
    if (range == YcbcrRange::Studio) {
        return {static_cast<float>((16.0 + 219.0 * y) / 255.0), static_cast<float>((128.0 + 224.0 * pb) / 255.0),
                static_cast<float>((128.0 + 224.0 * pr) / 255.0)};
    }
    // Full range: Y on every code, chroma's zero at code 128.
    return {static_cast<float>(y), static_cast<float>(128.0 / 255.0 + pb), static_cast<float>(128.0 / 255.0 + pr)};
}

// ---- MV1 ----

void test_colour() {
    const std::array<std::array<float, 3>, 8> colours = {{{0, 0, 0}, {1, 1, 1}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1},
                                                          {1, 1, 0}, {0, 1, 1}, {0.25f, 0.5f, 0.75f}}};
    for (const YcbcrMatrix matrix : {YcbcrMatrix::Bt601, YcbcrMatrix::Bt709}) {
        for (const YcbcrRange range : {YcbcrRange::Full, YcbcrRange::Studio}) {
            const YcbcrDecode decode = ycbcr_decode(matrix, range);
            double worst = 0.0;
            for (const auto& c : colours) {
                const std::array<float, 3> code = encode(matrix, range, c[0], c[1], c[2]);
                const std::array<float, 3> rgb = ycbcr_to_rgb(decode, code[0], code[1], code[2]);
                for (std::size_t i = 0; i < 3u; ++i) worst = std::max(worst, std::fabs(static_cast<double>(rgb[i] - c[i])));
            }
            check(worst < 2e-6, "every primary, secondary and a mid colour come back through each matrix and range");
        }
    }
    // Studio range: Y 16 is black, 235 white; codes outside stay outside (sub-black, super-white), never folded in.
    const YcbcrDecode studio = ycbcr_decode(YcbcrMatrix::Bt709, YcbcrRange::Studio);
    const float grey = 128.0f / 255.0f;
    check(close_to(ycbcr_to_rgb(studio, 16.0f / 255.0f, grey, grey)[1], 0.0, 1e-6), "studio Y 16 is black");
    check(close_to(ycbcr_to_rgb(studio, 235.0f / 255.0f, grey, grey)[1], 1.0, 1e-6), "studio Y 235 is white");
    check(ycbcr_to_rgb(studio, 4.0f / 255.0f, grey, grey)[1] < -0.05f, "a studio code under 16 stays under black");
    // Full range: Y 0 black, 255 white; read as studio it would be a crushed, lifted picture.
    const YcbcrDecode full = ycbcr_decode(YcbcrMatrix::Bt601, YcbcrRange::Full);
    check(close_to(ycbcr_to_rgb(full, 1.0f, grey, grey)[0], 1.0, 1e-6), "full-range Y 255 is white");
    check(close_to(ycbcr_to_rgb(full, 0.0f, grey, grey)[2], 0.0, 1e-6), "full-range Y 0 is black");
    // The two matrices differ: BT.709 red read as BT.601 is not red.
    const std::array<float, 3> red709 = encode(YcbcrMatrix::Bt709, YcbcrRange::Studio, 1.0f, 0.0f, 0.0f);
    const std::array<float, 3> as601 = ycbcr_to_rgb(ycbcr_decode(YcbcrMatrix::Bt601, YcbcrRange::Studio), red709[0], red709[1], red709[2]);
    check(std::fabs(as601[1]) > 0.05f, "BT.709 red decoded with BT.601's matrix gains green: the matrices are each their own");
    // The sources: the game's JPEG movies full-range BT.601 sRGB; a BT.709 video studio range BT.1886, left-sited chroma.
    const MovieSource cooked = cooked_movie_source(640u, 480u);
    check(cooked.matrix == YcbcrMatrix::Bt601 && cooked.range == YcbcrRange::Full && cooked.transfer == TransferCurve::Srgb &&
              cooked.chroma_width == 320u && cooked.chroma_height == 240u && cooked.chroma_siting_x == 0.0f,
          "the cooked movie is JPEG's: full-range BT.601, centred half-size chroma, sRGB");
    const MovieSource video = video_movie_source(1921u, 1081u, true, false);
    check(video.matrix == YcbcrMatrix::Bt709 && video.range == YcbcrRange::Studio && video.transfer == TransferCurve::Bt1886 &&
              video.chroma_width == 961u && video.chroma_height == 541u && video.chroma_siting_x == 0.25f,
          "a BT.709 video: studio range, BT.1886, chroma rounded up and left-sited");
    // Transfers to linear light.
    check(close_to(transfer_to_linear(TransferCurve::Srgb, 0.5f), 0.2140411, 1e-5), "sRGB 0.5 is 0.214 linear");
    check(close_to(transfer_to_linear(TransferCurve::Srgb, 0.04f), 0.04 / 12.92, 1e-7), "sRGB's linear toe");
    check(close_to(transfer_to_linear(TransferCurve::Bt1886, 0.5f), std::pow(0.5, 2.4), 1e-6), "BT.1886 is a 2.4 power");
    check(transfer_to_linear(TransferCurve::Srgb, -0.2f) == 0.0f && transfer_to_linear(TransferCurve::Srgb, 1.3f) == 1.0f,
          "light outside 0..1 is what a display makes of it");
    double round = 0.0;
    for (int i = 0; i <= 1000; ++i) {
        const float v = static_cast<float>(i) / 1000.0f;
        round = std::max(round, std::fabs(static_cast<double>(linear_to_srgb(transfer_to_linear(TransferCurve::Srgb, v)) - v)));
    }
    check(round < 2e-6, "linear to sRGB is sRGB to linear's inverse");
    // PQ (ST 2084): its published points.
    check(close_to(movie_pq_signal(10000.0f), 1.0, 1e-6), "PQ 10000 nits is 1");
    check(close_to(movie_pq_signal(100.0f), 0.508078, 2e-5), "PQ 100 nits is 0.508");
    check(close_to(movie_pq_signal(1000.0f), 0.751827, 2e-5), "PQ 1000 nits is 0.752");
    check(movie_pq_signal(0.0f) < 1e-6f && movie_pq_signal(-5.0f) == movie_pq_signal(0.0f), "PQ black");
}

// ---- MV2 ----

// An HDR10 movie: its codes to light and out again.
void test_hdr10() {
    for (const float nits : {0.0f, 0.5f, 5.0f, 100.0f, 203.0f, 1000.0f, 10000.0f}) {
        check(close_to(movie_pq_nits(movie_pq_signal(nits)), nits, 1e-3 + nits * 2e-4), "PQ there and back");
    }
    const std::array<float, 3> colour{0.2f, 0.7f, 0.4f};
    const std::array<float, 3> back = bt2020_to_bt709(bt709_to_bt2020(colour));
    for (std::size_t c = 0; c < 3u; ++c) check(close_to(back[c], colour[c], 1e-4), "the primaries there and back");
    const auto code = [](float r, float g, float b) {  // BT.2020 nits to ten-bit codes over 1023
        const double pr = movie_pq_signal(r), pg = movie_pq_signal(g), pb = movie_pq_signal(b);
        const double y = 0.2627 * pr + 0.6780 * pg + 0.0593 * pb;
        return std::array<float, 3>{static_cast<float>((64.0 + 876.0 * y) / 1023.0), static_cast<float>((512.0 + 896.0 * (pb - y) / 1.8814) / 1023.0),
                                    static_cast<float>((512.0 + 896.0 * (pr - y) / 1.4746) / 1023.0)};
    };
    const auto shown = [&](std::array<float, 3> nits, MovieOutput output) {
        const std::array<float, 3> c = code(nits[0], nits[1], nits[2]);
        return movie_reference_pixel(make_movie_constants(hdr10_movie_source(1u, 1u), 1u, 1u, output, 203.0f, 0u), &c[0], &c[1], &c[2], 0u, 0u);
    };
    // Linear: white at 1, a 1,000-nit light at its own height.
    check(close_to(shown({203, 203, 203}, MovieOutput::LinearFloat)[1], 1.0, 2e-3), "203 nits is the picture's white");
    check(close_to(shown({1000, 1000, 1000}, MovieOutput::LinearFloat)[1], 1000.0 / 203.0, 2e-2), "a highlight keeps its height");
    // HDR10 out with the paper white at 203: the signal that came in.
    for (const std::array<float, 3> nits : {std::array<float, 3>{1000, 1000, 1000}, {203, 203, 203}, {50, 120, 80}}) {
        const std::array<float, 4> out = shown(nits, MovieOutput::Hdr10);
        for (std::size_t c = 0; c < 3u; ++c) check(close_to(out[c], movie_pq_signal(nits[c]), 2.5e-3), "HDR10 in, HDR10 out");
    }
    // On a display without: never clipped, dark colours untouched, hues kept.
    const float bright = shown({1000, 1000, 1000}, MovieOutput::Sdr10)[1], brighter = shown({4000, 4000, 4000}, MovieOutput::Sdr10)[1];
    check(bright < brighter + 1e-6f && bright > shown({203, 203, 203}, MovieOutput::Sdr10)[1] && bright < 1.0001f, "highlights under white, in order");
    const std::array<float, 3> held = movie_highlights({3.0f, 1.5f, 0.3f});
    check(close_to(held[1] / held[0], 0.5, 1e-5) && close_to(held[2] / held[0], 0.1, 1e-5), "a light keeps its hue");
    const std::array<float, 3> dark = movie_highlights({0.74f, 0.1f, 0.2f});
    check(dark[0] == 0.74f && dark[1] == 0.1f, "up to the knee as it is");
    // A BT.709 picture's HDR10 output is in BT.2020: red has some green.
    const float y = 63.0f / 255.0f, cb = 102.0f / 255.0f, cr = 240.0f / 255.0f;
    const std::array<float, 4> red = movie_reference_pixel(make_movie_constants(video_movie_source(1u, 1u, true, false), 1u, 1u, MovieOutput::Hdr10, 203.0f, 0u), &y, &cb, &cr, 0u, 0u);
    check(close_to(red[0], movie_pq_signal(203.0f * 0.6274f), 4e-3) && close_to(red[1], movie_pq_signal(203.0f * 0.0691f), 6e-3), "a BT.709 red in BT.2020");
    check(movie_rate_from_fps(119.88f).numerator == 120000u, "119.88 is 120000 / 1001");
}

void test_lanczos() {
    check(lanczos3(0.0f) == 1.0f, "Lanczos-3 is 1 at its centre");
    for (int k = 1; k < 3; ++k) {
        check(std::fabs(lanczos3(static_cast<float>(k))) < 1e-6f && std::fabs(lanczos3(static_cast<float>(-k))) < 1e-6f,
              "Lanczos-3 is 0 at every other whole texel");
    }
    check(lanczos3(3.0f) == 0.0f && lanczos3(-3.5f) == 0.0f, "Lanczos-3 has three lobes each way, no more");
    check(lanczos3(1.5f) < 0.0f, "its second lobe is negative (the sharpening, and the ringing anti-ringing holds)");
    for (const float f : {0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.999f}) {
        const std::array<float, 6> w = lanczos3_weights(f);
        float sum = 0.0f;
        for (const float v : w) sum += v;
        check(close_to(sum, 1.0, 1e-6), "the six weights sum to 1");
    }
    const std::array<float, 6> at = lanczos3_weights(0.0f);
    check(close_to(at[2], 1.0, 1e-6) && std::fabs(at[0]) < 1e-6f && std::fabs(at[1]) < 1e-6f && std::fabs(at[3]) < 1e-6f &&
              std::fabs(at[4]) < 1e-6f && std::fabs(at[5]) < 1e-6f,
          "on a texel: that texel alone");
    const std::array<float, 6> half = lanczos3_weights(0.5f);
    check(close_to(half[2], half[3], 1e-7) && close_to(half[1], half[4], 1e-7) && close_to(half[0], half[5], 1e-7),
          "halfway between two texels the weights are symmetric");
    // Centres line up: 640 to 3840 is six output texels each; the output's mirror is the source's mirror.
    check(close_to(source_position(0u, 640u, 3840u, 0.0f), 0.5 / 6.0 - 0.5, 1e-6), "the first 4K texel's centre on a 640 source");
    for (const std::uint32_t o : {0u, 7u, 1919u}) {
        check(close_to(source_position(o, 640u, 3840u, 0.0f) + source_position(3839u - o, 640u, 3840u, 0.0f), 639.0, 1e-3),
              "the upscale is symmetric about the picture's middle");
    }
    check(close_to(source_position(5u, 320u, 3840u, 0.25f) - source_position(5u, 320u, 3840u, 0.0f), 0.25, 1e-6),
          "a chroma plane's siting moves its samples by its own texels");
}

std::vector<float> step_edge(std::uint32_t width, std::uint32_t height, std::uint32_t at) {
    std::vector<float> plane(static_cast<std::size_t>(width) * height);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) plane[y * width + x] = x < at ? 0.1f : 0.9f;
    }
    return plane;
}

void test_upscale() {
    constexpr std::uint32_t w = 32u, h = 8u, scale = 6u, ow = w * scale;
    // A flat plane stays flat; a ramp stays a ramp (inside its edges).
    std::vector<float> flat(static_cast<std::size_t>(w) * h, 0.37f);
    std::vector<float> ramp(static_cast<std::size_t>(w) * h);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) ramp[y * w + x] = static_cast<float>(x) / static_cast<float>(w - 1u);
    }
    double flat_worst = 0.0, ramp_worst = 0.0, ramp_anti = 0.0;
    for (std::uint32_t o = 3u * scale; o < (w - 3u) * scale; ++o) {
        const float sx = source_position(o, w, ow, 0.0f);
        flat_worst = std::max(flat_worst, std::fabs(static_cast<double>(sample_lanczos3(flat.data(), w, h, sx, 3.0f, true)) - 0.37));
        const double truth = static_cast<double>(sx) / static_cast<double>(w - 1u);
        ramp_worst = std::max(ramp_worst, std::fabs(static_cast<double>(sample_lanczos3(ramp.data(), w, h, sx, 3.0f, false)) - truth));
        ramp_anti = std::max(ramp_anti, std::fabs(static_cast<double>(sample_lanczos3(ramp.data(), w, h, sx, 3.0f, true)) - truth));
    }
    check(flat_worst < 1e-6, "a flat plane upscales flat");
    check(ramp_worst < 2e-3, "a ramp upscales to the ramp");
    check(ramp_anti < 2e-3, "anti-ringing leaves a smooth ramp alone");
    // A hard edge: Lanczos rings past it without the clamp, never with it; and its rise is sharper than bilinear's.
    const std::vector<float> edge = step_edge(w, h, w / 2u);
    float lowest = 1.0f, highest = 0.0f, lowest_anti = 1.0f, highest_anti = 0.0f;
    int rise = 0;
    for (std::uint32_t o = 0; o < ow; ++o) {
        const float sx = source_position(o, w, ow, 0.0f);
        const float plain = sample_lanczos3(edge.data(), w, h, sx, 3.0f, false);
        const float held = sample_lanczos3(edge.data(), w, h, sx, 3.0f, true);
        lowest = std::min(lowest, plain);
        highest = std::max(highest, plain);
        lowest_anti = std::min(lowest_anti, held);
        highest_anti = std::max(highest_anti, held);
        if (held > 0.18f && held < 0.82f) ++rise;  // 10 % to 90 % of the step
    }
    check(lowest < 0.09f && highest > 0.91f, "plain Lanczos-3 rings at a hard edge (the fault anti-ringing is for)");
    check(lowest_anti >= 0.1f - 1e-6f && highest_anti <= 0.9f + 1e-6f, "with anti-ringing no output passes the edge's two levels");
    // Bilinear's 10-90 % rise across one source texel is 0.8 of it: 4.8 output texels at 6x.
    check(rise > 0 && static_cast<double>(rise) < 0.8 * scale, "the edge rises in fewer output texels than bilinear's");
    // Out of the plane's edge: the edge texels repeat (no dark border).
    check(close_to(sample_lanczos3(flat.data(), w, h, -0.4f, -0.4f, true), 0.37, 1e-6), "the plane's border repeats outward");
    check(sample_lanczos3(nullptr, w, h, 1.0f, 1.0f, true) == 0.0f, "no plane: nothing");
}

void test_blue_noise() {
    const auto& ranks = blue_noise_ranks();
    std::vector<int> seen(ranks.size(), 0);
    for (const std::uint16_t r : ranks) {
        if (r < seen.size()) ++seen[r];
    }
    check(std::all_of(seen.begin(), seen.end(), [](int n) { return n == 1; }), "every rank 0..4095 once");
    check(&blue_noise_ranks() == &ranks, "the map is made once");
    // Blue: the lowest 1/16 of the ranks (256 points, about 4 texels apart) are spread, never neighbours.
    constexpr int n = static_cast<int>(kBlueNoiseSize);
    std::vector<std::array<int, 2>> points;
    for (int p = 0; p < n * n; ++p) {
        if (ranks[static_cast<std::size_t>(p)] < 256u) points.push_back({p % n, p / n});
    }
    int nearest = n * n;
    for (std::size_t i = 0; i < points.size(); ++i) {
        for (std::size_t j = i + 1u; j < points.size(); ++j) {
            int dx = std::abs(points[i][0] - points[j][0]), dy = std::abs(points[i][1] - points[j][1]);
            dx = std::min(dx, n - dx);
            dy = std::min(dy, n - dy);
            nearest = std::min(nearest, dx * dx + dy * dy);
        }
    }
    check(nearest >= 5, "the 256 lowest ranks keep apart (white noise puts some side by side)");
    // Its spectrum: the lowest frequencies hold little power against the average (white noise holds the average).
    double mean = 0.0;
    for (const std::uint16_t r : ranks) mean += r;
    mean /= static_cast<double>(ranks.size());
    double total = 0.0;
    for (const std::uint16_t r : ranks) total += (r - mean) * (r - mean);
    const double average_power = total;  // Parseval: a frequency's mean power is the variance sum, over n*n bins
    double low = 0.0;
    int low_bins = 0;
    for (int ky = -2; ky <= 2; ++ky) {
        for (int kx = -2; kx <= 2; ++kx) {
            if (kx == 0 && ky == 0) continue;
            double re = 0.0, im = 0.0;
            for (int y = 0; y < n; ++y) {
                for (int x = 0; x < n; ++x) {
                    const double a = -2.0 * 3.14159265358979 * (kx * x + ky * y) / n;
                    const double v = ranks[static_cast<std::size_t>(y * n + x)] - mean;
                    re += v * std::cos(a);
                    im += v * std::sin(a);
                }
            }
            low += re * re + im * im;
            ++low_bins;
        }
    }
    check(low / low_bins < 0.05 * average_power, "the lowest frequencies hold under 5 % of the average power");
    // The offset: inside (-0.5, 0.5), and moving each frame.
    bool inside = true;
    for (std::uint32_t f = 0; f < 8u; ++f) {
        for (std::uint32_t i = 0; i < 4096u; ++i) {
            const float o = blue_noise_offset(ranks, i % 64u, i / 64u, f);
            inside = inside && o > -0.5f && o < 0.5f;
        }
    }
    check(inside, "every offset in (-0.5, 0.5)");
    check(blue_noise_offset(ranks, 3u, 5u, 0u) != blue_noise_offset(ranks, 3u, 5u, 1u), "the noise moves each frame");
    check(blue_noise_offset(ranks, 3u, 5u, 7u) == blue_noise_offset(ranks, 67u, 69u, 7u), "the map tiles every 64 texels");
}

void test_dither() {
    const auto& ranks = blue_noise_ranks();
    // A level between two 10-bit codes: undithered, every texel the same code (a band); dithered, the average is the level.
    const float level = (300.3f) / 1023.0f;
    double sum = 0.0;
    std::map<std::uint32_t, int> codes;
    for (std::uint32_t y = 0; y < 64u; ++y) {
        for (std::uint32_t x = 0; x < 64u; ++x) {
            const std::uint32_t q = quantize(level, 10u, blue_noise_offset(ranks, x, y, 0u));
            sum += q;
            ++codes[q];
        }
    }
    check(close_to(sum / 4096.0, 300.3, 0.01), "the blue-noise tile averages the level between the codes");
    check(codes.size() == 2u && codes.count(300u) == 1u && codes.count(301u) == 1u, "the noise uses only the two codes around it");
    check(quantize(level, 10u, 0.0f) == 300u, "without noise: one code for every texel");
    // In time at one texel, the golden-ratio step averages the level as well.
    double over_time = 0.0;
    for (std::uint32_t f = 0; f < 1000u; ++f) over_time += quantize(level, 10u, blue_noise_offset(ranks, 9u, 9u, f));
    check(close_to(over_time / 1000.0, 300.3, 0.02), "one texel's codes over frames average the level");
    check(quantize(1.0f, 8u, 0.49f) == 255u && quantize(0.0f, 8u, -0.49f) == 0u, "the noise never wraps past the codes");
    check(quantize(std::nanf(""), 10u, 0.0f) == 0u, "not a number is black");
}

// ---- The pass ----

void test_constants_and_reference() {
    static_assert(offsetof(MovieUpscaleConstants, decode_row0) == 0u && offsetof(MovieUpscaleConstants, decode_row1) == 16u &&
                  offsetof(MovieUpscaleConstants, decode_row2) == 32u && offsetof(MovieUpscaleConstants, luma_size) == 48u &&
                  offsetof(MovieUpscaleConstants, chroma_size) == 56u && offsetof(MovieUpscaleConstants, output_size) == 64u &&
                  offsetof(MovieUpscaleConstants, chroma_siting) == 72u && offsetof(MovieUpscaleConstants, transfer) == 80u &&
                  offsetof(MovieUpscaleConstants, output) == 84u && offsetof(MovieUpscaleConstants, paper_white_nits) == 88u &&
                  offsetof(MovieUpscaleConstants, frame) == 92u && offsetof(MovieUpscaleConstants, anti_ringing) == 96u,
                  "the constants' offsets are HLSL's packing (no member crosses a 16-byte row)");
    const MovieSource source = video_movie_source(640u, 480u, true, false);
    const MovieUpscaleConstants c = make_movie_constants(source, 3840u, 2160u, MovieOutput::Hdr10, 203.0f, 9u);
    const YcbcrDecode d = ycbcr_decode(YcbcrMatrix::Bt709, YcbcrRange::Studio);
    check(c.decode_row0[0] == d.matrix[0] && c.decode_row1[1] == d.matrix[4] && c.decode_row2[2] == d.matrix[8] &&
              c.decode_row0[3] == d.offset[0] && c.decode_row2[3] == d.offset[2],
          "the matrix rows and offsets go where the shader reads them");
    check(c.luma_size[0] == 640u && c.chroma_size[0] == 320u && c.output_size[1] == 2160u && c.transfer == 1u && c.output == 3u &&
              c.frame == 9u && c.anti_ringing == 1u && c.chroma_siting[0] == 0.25f,
          "sizes, transfer, output, frame and siting carried");
    check(make_movie_constants(source, 8u, 8u, MovieOutput::Sdr8, std::nanf(""), 0u).paper_white_nits == 203.0f &&
              make_movie_constants(source, 8u, 8u, MovieOutput::Sdr8, 5000.0f, 0u).paper_white_nits == 1000.0f,
          "paper white: 203 nits when not a number, 80..1000");
    const std::array<std::uint32_t, 3> groups = movie_dispatch(3840u, 2160u);
    check(groups[0] == 480u && groups[1] == 270u && groups[2] == 1u, "4K is 480 x 270 groups of 8 x 8");
    const std::array<std::uint32_t, 3> odd = movie_dispatch(2561u, 1081u);
    check(odd[0] == 321u && odd[1] == 136u, "a size not a multiple of 8 takes one more group");

#ifdef GALAXY_MOVIE_UPSCALE_HLSL
    // The shader declares the same constants in the same order, and the same noise size.
    std::ifstream in(GALAXY_MOVIE_UPSCALE_HLSL, std::ios::binary);
    const std::string hlsl{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    check(!hlsl.empty(), "the shader is read");
    std::size_t at = hlsl.find("struct MovieUpscaleConstants");
    bool ordered = at != std::string::npos;
    for (const char* member : {"float4 decode_row0;", "float4 decode_row1;", "float4 decode_row2;", "uint2 luma_size;",
                               "uint2 chroma_size;", "uint2 output_size;", "float2 chroma_siting;", "uint transfer;",
                               "uint output;", "float paper_white_nits;", "uint frame;", "uint anti_ringing;", "uint pad0;",
                               "uint pad1;", "uint pad2;"}) {
        const std::size_t next = ordered ? hlsl.find(member, at) : std::string::npos;
        ordered = next != std::string::npos;
        at = next;
    }
    check(ordered, "the shader's constants are the C++ struct's, in its order");
    check(hlsl.find("static const uint kNoiseSize = 64u;") != std::string::npos, "the shader's noise map is 64 x 64");
    check(hlsl.find("0.6180339887f") != std::string::npos && hlsl.find("uint2(21u, 43u), uint2(42u, 21u)") != std::string::npos,
          "the shader moves the noise by the golden ratio and shifts each channel as the reference does");
#endif

    // The reference pixel: a flat movie grey is one value at every output pixel; a flat white is white in every output.
    constexpr std::uint32_t w = 16u, h = 12u;
    std::vector<float> y(w * h, 126.0f / 255.0f), cb((w / 2u) * (h / 2u), 128.0f / 255.0f), cr = cb;
    const MovieSource jpeg = cooked_movie_source(w, h);
    const MovieUpscaleConstants linear = make_movie_constants(jpeg, 96u, 72u, MovieOutput::LinearFloat, 203.0f, 0u);
    const std::array<float, 4> a = movie_reference_pixel(linear, y.data(), cb.data(), cr.data(), 0u, 0u);
    const std::array<float, 4> b = movie_reference_pixel(linear, y.data(), cb.data(), cr.data(), 95u, 71u);
    const double expect = transfer_to_linear(TransferCurve::Srgb, 126.0f / 255.0f);
    check(close_to(a[0], expect, 1e-5) && close_to(a[1], expect, 1e-5) && close_to(a[2], expect, 1e-5) && a == b && a[3] == 1.0f,
          "a flat grey movie is that grey in linear light at every pixel");
    std::fill(y.begin(), y.end(), 1.0f);
    const MovieUpscaleConstants hdr = make_movie_constants(jpeg, 96u, 72u, MovieOutput::Hdr10, 203.0f, 0u);
    const std::array<float, 4> white = movie_reference_pixel(hdr, y.data(), cb.data(), cr.data(), 40u, 30u);
    check(close_to(white[1] * 1023.0, movie_pq_signal(203.0f) * 1023.0, 0.51), "HDR10: the movie's white at paper white, to a 10-bit code");
    const MovieUpscaleConstants sdr = make_movie_constants(jpeg, 96u, 72u, MovieOutput::Sdr8, 203.0f, 0u);
    check(movie_reference_pixel(sdr, y.data(), cb.data(), cr.data(), 40u, 30u)[0] == 1.0f, "SDR 8-bit: white is code 255");
    // A studio-range movie's black and white read as full range would be grey and dim: its constants decode them.
    const MovieSource studio = video_movie_source(w, h, true, false);
    std::fill(y.begin(), y.end(), 235.0f / 255.0f);
    const MovieUpscaleConstants st = make_movie_constants(studio, 96u, 72u, MovieOutput::LinearFloat, 203.0f, 0u);
    check(close_to(movie_reference_pixel(st, y.data(), cb.data(), cr.data(), 10u, 10u)[0], 1.0, 1e-5), "studio white is white");
    std::fill(y.begin(), y.end(), 16.0f / 255.0f);
    check(movie_reference_pixel(st, y.data(), cb.data(), cr.data(), 10u, 10u)[0] == 0.0f, "studio black is black");
}

// ---- MV3-MV5 ----

void test_rates() {
    const MovieRate ntsc = movie_rate_from_fps(29.97f);
    check(ntsc.numerator == 30000u && ntsc.denominator == 1001u, "29.97 is 30000/1001");
    const MovieRate thirty = movie_rate_from_fps(30.0f);
    check(thirty.numerator == 30u && thirty.denominator == 1u, "30 is 30");
    const MovieRate sixty = movie_rate_from_fps(59.94006f);
    check(sixty.numerator == 60000u && sixty.denominator == 1001u, "59.94 is 60000/1001");
    check(movie_rate_from_fps(25.0f).numerator == 25u && movie_rate_from_fps(std::nanf("")).numerator == 30u &&
              movie_rate_from_fps(12.345f).numerator == 12345u,
          "a whole rate, a broken header and another rate");
    // MV4: a variable refresh plays at the highest whole multiple of the movie's rate it reaches.
    const DisplayTiming vrr144{144.0, true, 48.0, 144.0};
    check(close_to(movie_present_hz(thirty, vrr144), 120.0, 1e-9), "30 fps on a 48-144 Hz VRR display: 120 Hz (4 each)");
    check(close_to(movie_present_hz(ntsc, vrr144), 119.88011988, 1e-6), "29.97 on it: 119.88 Hz");
    check(close_to(movie_present_hz(movie_rate_from_fps(60.0f), DisplayTiming{165.0, true, 48.0, 165.0}), 120.0, 1e-9),
          "60 fps on 165 Hz VRR: 120 Hz");
    check(close_to(movie_present_hz(thirty, DisplayTiming{240.0, true, 48.0, 240.0}), 240.0, 1e-9), "30 fps on 240 Hz VRR: 240");
    check(close_to(movie_present_hz(thirty, DisplayTiming{50.0, true, 40.0, 50.0}), 50.0, 1e-9),
          "no multiple inside the range: the range's top");
    check(movie_present_hz(thirty, DisplayTiming{144.0, false, 48.0, 144.0}) == 144.0, "a fixed refresh as it is");
}

// One movie played against a sound clock: the game's step sees the sound's frame at `step_hz` (its moments jittered),
// each refresh of `refresh_hz` shows a frame. The sound runs at `drift` against the presentation clock.
struct Played {
    std::vector<std::int64_t> shown;     // each refresh's frame
    std::vector<std::int64_t> sound;     // the sound's frame at each refresh
    std::vector<std::int64_t> stepped;   // the frame of the last step before each refresh (today's choice)
    std::map<int, int> runs;             // refreshes a frame stays, after the lock
    std::map<int, int> stepped_runs;
    int worst_lag = 0;                   // |shown - sound|
    std::uint64_t resyncs = 0;
    std::uint64_t corrections = 0;
    double ratio = 1.0;
};

Played play(MovieRate rate, double refresh_hz, double seconds, double drift = 0.0, double step_jitter = 0.0,
            double step_hz = 60.0, bool observe_position = false, bool refresh_known = true) {
    Played out;
    MovieCadence cadence;
    cadence.reset(rate);
    cadence.set_refresh(refresh_known ? refresh_hz : 0.0);
    const double fps = rate.hz();
    std::uint32_t seed = 12345u;
    const auto noise = [&] {
        seed = seed * 1664525u + 1013904223u;
        return (static_cast<double>(seed >> 8) / 16777216.0) * 2.0 - 1.0;
    };
    const auto sound_at = [&](double t) { return t * fps * (1.0 + drift); };
    std::int64_t step = 0;  // the steps counted, their moments step / step_hz (no sum of rounded intervals)
    std::int64_t last_step_frame = -1;
    const auto refreshes = static_cast<std::int64_t>(seconds * refresh_hz);
    for (std::int64_t r = 0; r < refreshes; ++r) {
        const double t = static_cast<double>(r) / refresh_hz;
        while (static_cast<double>(step) / step_hz <= t) {
            const double moment = std::max(0.0, static_cast<double>(step) / step_hz + step_jitter * noise());
            if (observe_position) {
                cadence.observe_position(moment, sound_at(moment));
            } else {
                cadence.observe(moment, static_cast<std::int64_t>(std::floor(sound_at(moment))));
            }
            last_step_frame = static_cast<std::int64_t>(std::floor(sound_at(moment)));
            ++step;
        }
        out.shown.push_back(cadence.frame_at(t));
        out.sound.push_back(static_cast<std::int64_t>(std::floor(sound_at(t))));
        out.stepped.push_back(last_step_frame);
    }
    const auto count_runs = [&](const std::vector<std::int64_t>& frames, std::map<int, int>& runs) {
        const std::size_t settle = static_cast<std::size_t>(refresh_hz * 2.0);  // two seconds to lock
        int run = 0;
        for (std::size_t i = settle; i < frames.size(); ++i) {
            if (i > settle && frames[i] != frames[i - 1u]) {
                if (run > 0 && i - static_cast<std::size_t>(run) > settle) ++runs[run];
                run = 0;
            }
            ++run;
        }
    };
    count_runs(out.shown, out.runs);
    count_runs(out.stepped, out.stepped_runs);
    for (std::size_t i = static_cast<std::size_t>(refresh_hz); i < out.shown.size(); ++i) {
        out.worst_lag = std::max(out.worst_lag, static_cast<int>(std::llabs(out.shown[i] - out.sound[i])));
    }
    out.resyncs = cadence.resyncs();
    out.corrections = cadence.corrections();
    out.ratio = cadence.rate_ratio();
    return out;
}

bool only_runs(const std::map<int, int>& runs, std::initializer_list<int> allowed, bool expect = true) {
    bool only = !runs.empty();
    for (const auto& [run, count] : runs) {
        if (std::find(allowed.begin(), allowed.end(), run) == allowed.end()) only = false;
    }
    if (only != expect) {
        std::printf("  runs seen (refreshes x frames):");
        for (const auto& [run, count] : runs) std::printf(" %dx%d", run, count);
        std::printf("\n");
    }
    return only;
}

bool never_back(const std::vector<std::int64_t>& frames) {
    for (std::size_t i = 1; i < frames.size(); ++i) {
        if (frames[i] < frames[i - 1u]) return false;
    }
    return true;
}

void test_cadence_fixed_refresh() {
    const MovieRate thirty{30u, 1u};
    // MV3: every refresh rate the movie divides: each frame the same number of refreshes.
    const Played p60 = play(thirty, 60.0, 20.0);
    check(only_runs(p60.runs, {2}), "30 fps at 60 Hz: every frame 2 refreshes");
    const Played p120 = play(thirty, 120.0, 20.0);
    check(only_runs(p120.runs, {4}), "30 fps at 120 Hz: every frame 4 refreshes");
    const Played p240 = play(thirty, 240.0, 20.0);
    check(only_runs(p240.runs, {8}), "30 fps at 240 Hz: every frame 8 refreshes");
    const Played p60at60 = play(MovieRate{60u, 1u}, 60.0, 20.0);
    check(only_runs(p60at60.runs, {1}), "60 fps at 60 Hz: every frame once");
    // 144 Hz: 4.8 refreshes a frame, as 5, 5, 5, 5, 4: four fives to every four.
    const Played p144 = play(thirty, 144.0, 20.0);
    check(only_runs(p144.runs, {4, 5}), "30 fps at 144 Hz: frames of 4 and 5 refreshes only");
    const int fours = p144.runs.count(4) ? p144.runs.at(4) : 0, fives = p144.runs.count(5) ? p144.runs.at(5) : 0;
    check(fours > 0 && std::abs(fives - 4 * fours) <= 4, "at 144 Hz four frames of 5 to each of 4 (5, 5, 5, 5, 4)");
    bool pattern = true;
    for (std::size_t i = 300u; i + 1u < p144.shown.size(); ++i) {
        // A frame of 4 is never next to another of 4: the 4 comes once in each five frames.
        if (i >= 8u && p144.shown[i] != p144.shown[i - 1u]) {
            const std::int64_t f = p144.shown[i - 1u];
            int len = 0;
            for (std::size_t k = i; k-- > 0 && p144.shown[k] == f;) ++len;
            const std::int64_t g = p144.shown[i - 1u - static_cast<std::size_t>(len)];
            int before = 0;
            for (std::size_t k = i - 1u - static_cast<std::size_t>(len) + 1u; k-- > 0 && p144.shown[k] == g;) ++before;
            if (len == 4 && before == 4) pattern = false;
        }
    }
    check(pattern, "at 144 Hz a frame of 4 never follows another of 4");
    // 60 fps at 144 Hz: 2.4 a frame, as 2 and 3.
    const Played p60at144 = play(MovieRate{60u, 1u}, 144.0, 20.0);
    check(only_runs(p60at144.runs, {2, 3}), "60 fps at 144 Hz: frames of 2 and 3");
    // 29.97 at 60 Hz: 2.002 a frame, one frame of 3 about every 500.
    const Played ntsc = play(MovieRate{30000u, 1001u}, 60.0, 60.0);
    check(only_runs(ntsc.runs, {2, 3}), "29.97 at 60 Hz: frames of 2, now and then 3");
    const int threes = ntsc.runs.count(3) ? ntsc.runs.at(3) : 0;
    check(threes >= 2 && threes <= 5, "29.97 at 60 Hz: a frame of 3 about once every 500 frames (3 in the 58 s counted)");
    for (const Played* p : {&p60, &p120, &p240, &p144, &p60at144, &ntsc}) {
        check(p->worst_lag <= 1 && never_back(p->shown) && p->resyncs == 0u && p->corrections == 0u,
              "within a frame of the sound, never back, no resync, the pictures' line never placed again");
    }
    // The refresh not known: no centring, the same even cadence where the refreshes do not sit on a frame's edge, and
    // the sound kept all the same.
    const Played unknown = play(thirty, 144.0, 20.0, 0.0, 0.0, 60.0, false, false);
    check(only_runs(unknown.runs, {4, 5}) && unknown.worst_lag <= 1, "the refresh not known: 4s and 5s at 144 Hz, in sync");
}

void test_cadence_against_step_jitter() {
    const MovieRate thirty{30u, 1u};
    // The game's steps late and early by up to 3 ms (a busy frame): today's choice, the frame of the last step, shows
    // frames of 3 and 6 refreshes at 144 Hz; the cadence keeps 4 and 5.
    const Played jitter = play(thirty, 144.0, 30.0, 0.0, 0.003);
    check(only_runs(jitter.runs, {4, 5}), "a jittered step: the cadence still shows frames of 4 and 5 refreshes");
    check(!only_runs(jitter.stepped_runs, {4, 5}, false), "a jittered step: the step's frame shows uneven frames (the fault fixed)");
    check(jitter.worst_lag <= 1 && never_back(jitter.shown), "a jittered step: within a frame of the sound");
    // The game at 30 steps a second (a slow PC) on 240 Hz: still 8 refreshes a frame.
    const Played slow = play(thirty, 240.0, 20.0, 0.0, 0.002, 30.0);
    check(only_runs(slow.runs, {8}), "30 steps a second at 240 Hz: every frame 8 refreshes");
    // The sound's exact position (MovieAudio::position) in place of the frame number: the same even cadence.
    const Played exact = play(thirty, 144.0, 20.0, 0.0, 0.003, 60.0, true);
    check(only_runs(exact.runs, {4, 5}) && exact.worst_lag <= 1, "the sound's position keeps the same cadence");
}

void test_cadence_follows_the_sound() {
    const MovieRate thirty{30u, 1u};
    // MV5: the sound clock fast by 0.5 % (an output whose rate is off): the cadence's rate follows it, never a frame off.
    const Played fast = play(thirty, 144.0, 120.0, 0.005);
    check(fast.worst_lag <= 1, "a sound 0.5 % fast: within a frame of it after two minutes");
    check(close_to(fast.ratio, 1.005, 0.0015), "the cadence's rate follows the sound's");
    check(fast.resyncs == 0u && fast.corrections == 0u, "following the sound needs no resync, nor the line placed again");
    const Played slow = play(MovieRate{30000u, 1001u}, 120.0, 120.0, -0.003, 0.002);
    check(slow.worst_lag <= 1 && close_to(slow.ratio, 0.997, 0.0015), "a sound 0.3 % slow, jittered steps: the same");
    // Seek, pause and restart.
    MovieCadence c;
    check(c.frame_at(1.0) == -1, "before any observation: no frame");
    c.reset(thirty);
    c.observe(0.0, 0);
    check(c.frame_at(0.0) == 0 && c.locked(), "the first observation locks at its frame");
    for (int s = 1; s <= 120; ++s) c.observe(s / 60.0, s / 2);
    check(c.frame_at(2.0) == 60, "two seconds in: frame 60");
    c.observe(2.0 + 1.0 / 60.0, 900);  // a seek ahead
    check(c.resyncs() == 1u && c.frame_at(2.0 + 1.0 / 60.0) == 900, "a seek ahead: the next picture shows the sought frame");
    // A pause: the frame stays while the sound waits; the picture holds it and never steps back.
    std::int64_t held = c.frame_at(2.05);
    bool hold_ok = true;
    for (int s = 0; s < 120; ++s) {
        const double t = 2.05 + s / 60.0;
        c.observe(t, 900);
        const std::int64_t shown = c.frame_at(t + 0.004);
        hold_ok = hold_ok && shown >= held && shown <= 901;
        held = shown;
    }
    check(hold_ok, "a pause: the picture holds (at most a frame on), never steps back");
    // A seek back starts again at the sought frame.
    c.observe(5.0, 30);
    check(c.frame_at(5.0) == 30, "a seek back: the picture goes back to it");
    // Observations that are not numbers are ignored.
    c.observe_position(std::nan(""), 3.0);
    c.observe_position(5.1, std::nan(""));
    c.observe(5.1, -4);
    check(c.frame_at(5.01) == 30 && c.locked(), "a moment or position not a number, or a frame below 0, is ignored");
}

void test_frame_clock() {
    MovieFrameClock clock;
    check(clock.frame(12, 30.0f, -1.0, 5.0) == 12, "a mark with no step moment: its frame");
    check(clock.frame(12, 30.0f, 5.0, -1.0) == 12, "a picture with no present moment: the mark's frame");
    check(clock.frame(12, 0.0f, 5.0, 5.0) == 12 && clock.frame(-1, 30.0f, 5.0, 5.0) == -1, "no rate, or opening: as named");
    // A step at 0.4 s naming frame 12; pictures at 144 Hz between steps show the cadence's frame of their own moment.
    check(clock.frame(12, 30.0f, 0.4, 0.4) == 12, "the step's own picture");
    check(clock.frame(12, 30.0f, 0.4, 0.4 + 2.0 / 144.0) == 12, "the same mark later: observed once, not again");
    check(clock.frame(12, 30.0f, 0.4, 0.4 + 5.0 / 144.0) == 13, "a picture past the frame's end shows the next");
    check(clock.cadence().locked(), "the clock's cadence is locked");
    clock.close();
    check(!clock.cadence().locked() && clock.frame(3, 29.97f, 9.0, 9.0) == 3, "closed: the next movie starts again");
    check(clock.cadence().rate().numerator == 30000u, "the next movie's rate");
    check(clock.frame(400, 29.97f, 9.5, 9.5) == 400 && clock.resyncs() == 1u, "a seek: shown at once, and counted");
    clock.close();
    check(clock.resyncs() == 1u, "a closed movie's resyncs kept");
}

}  // namespace

int main() {
    test_colour();
    test_hdr10();
    test_lanczos();
    test_upscale();
    test_blue_noise();
    test_dither();
    test_constants_and_reference();
    test_rates();
    test_cadence_fixed_refresh();
    test_cadence_against_step_jitter();
    test_cadence_follows_the_sound();
    test_frame_clock();
    if (failures != 0) {
        std::printf("movie upscale: %d failed\n", failures);
        return 1;
    }
    std::printf("movie upscale: all passed\n");
    return 0;
}
