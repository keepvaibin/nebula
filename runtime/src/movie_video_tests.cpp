#include "galaxy/movie_video.h"
#include "galaxy/fused_multiply_add.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <string>
#include <random>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;

double wave(int k, int n) { return (k == 0 ? std::sqrt(0.125) : 0.5) * std::cos((2 * n + 1) * k * kPi / 16.0); }

// A block of a mean and one wave across: the planes are the transform's own values, rounded. (The console's decoder has
// two of its eight columns changed over.)
bool one_wave_across() {
    for (const int q1 : {3, 17}) {
        for (int ac = -15; ac <= 15; ++ac) {
            if (std::abs(ac) < 8) continue;  // a size of 4 bits says 8 to 15 either way
            std::vector<std::uint8_t> image{0xFF, 0xD8};
            const auto put = [&image](std::uint8_t marker, std::vector<std::uint8_t> bytes) {
                const auto length = bytes.size() + 2;
                image.insert(image.end(), {0xFF, marker, static_cast<std::uint8_t>(length >> 8), static_cast<std::uint8_t>(length)});
                image.insert(image.end(), bytes.begin(), bytes.end());
            };
            std::vector<std::uint8_t> table(65, 1);
            table[0] = 0;
            table[1] = 11;
            table[2] = static_cast<std::uint8_t>(q1);
            put(0xDB, table);
            put(0xC0, {8, 0, 16, 0, 16, 3, 1, 0x22, 0, 2, 0x11, 0, 3, 0x11, 0});
            std::vector<std::uint8_t> dc(17, 0), ac_table(17, 0);
            dc[0] = 0x00; dc[1] = 2; dc.push_back(0x04); dc.push_back(0x00);
            ac_table[0] = 0x10; ac_table[1] = 2; ac_table.push_back(0x00); ac_table.push_back(0x04);
            put(0xC4, dc);
            put(0xC4, ac_table);
            put(0xDA, {3, 1, 0, 2, 0, 3, 0, 0, 63, 0});
            std::vector<bool> bits;
            const auto value = [&bits](int v) {
                const unsigned code = static_cast<unsigned>(v > 0 ? v : v + 15);
                for (int b = 3; b >= 0; --b) bits.push_back(((code >> b) & 1u) != 0u);
            };
            for (int block = 0; block < 6; ++block) {
                // Four luma blocks share one mean (the first says it, the rest change nothing); each has the wave.
                if (block == 0 || block >= 4) { bits.push_back(false); value(9); } else { bits.push_back(true); }
                bits.push_back(true); value(ac);
                bits.push_back(false);
            }
            for (std::size_t i = 0; i < bits.size(); i += 8) {
                std::uint8_t byte = 0;
                for (std::size_t j = 0; j < 8; ++j) byte = static_cast<std::uint8_t>((byte << 1) | (i + j < bits.size() && bits[i + j] ? 1 : 0));
                image.push_back(byte);
                if (byte == 0xFF) image.push_back(0);
            }
            std::array<std::uint8_t, 256> y{};
            std::array<std::uint8_t, 64> u{}, v{};
            for (const auto kernel : {galaxy::movie::VideoKernel::Automatic, galaxy::movie::VideoKernel::ExactSse2}) {
                if (galaxy::movie::decode_video(image, 16, 16, y, u, v, kernel, {}, galaxy::movie::VideoCleanup::None) != 0) return false;
                for (int row = 0; row < 8; ++row) {
                    for (int x = 0; x < 8; ++x) {
                        const double want = 128.0 + 9 * 11 * wave(0, 0) * wave(0, 0) + ac * q1 * wave(1, x) * wave(0, row);
                        const int got = y[static_cast<std::size_t>(row) * 16u + static_cast<std::size_t>(x)];
                        if (std::abs(got - std::clamp(want, 0.0, 255.0)) > 0.51) {
                            std::cerr << "column " << x << " of a wave of " << ac << " x " << q1 << ": " << got << " for " << want << '\n';
                            return false;
                        }
                    }
                }
            }
        }
    }
    return true;
}

// A picture of soft shading with hard shapes on it, quantized block by block as a movie's are.
struct Picture {
    static constexpr int kWidth = 128, kHeight = 96;
    std::vector<std::uint8_t> before, after;  // as it was, and as quantized
    galaxy::movie::BlockSteps steps;
};
Picture quantized_picture(double coarse) {
    Picture p;
    const auto index = [](int x, int y) { return static_cast<std::size_t>(y) * Picture::kWidth + static_cast<std::size_t>(x); };
    p.before.resize(index(0, Picture::kHeight));
    p.after.resize(p.before.size());
    for (int y = 0; y < Picture::kHeight; ++y) {
        for (int x = 0; x < Picture::kWidth; ++x) {
            double v = 90.0 + 0.45 * x + 22.0 * std::sin(y / 17.0);
            if (std::hypot(x - 83.3, y - 47.1) < 21.0) v = 225.0 - 0.6 * y;
            if (x > 14 && x < 18 && y > 10 && y < 80) v = 20.0;
            p.before[index(x, y)] = static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 255.0)));
        }
    }
    static constexpr int kLuma[64] = {16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57,
                                      69, 56, 14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64,
                                      81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
    const auto step = [coarse](int i) { return std::max(1.0, std::floor(kLuma[i] * coarse + 0.5)); };
    p.steps = {static_cast<float>(step(0) / 8.0), static_cast<float>(step(1) / 4.0), static_cast<float>(step(8) / 4.0)};
    for (int by = 0; by < Picture::kHeight; by += 8) {
        for (int bx = 0; bx < Picture::kWidth; bx += 8) {
            double f[64] = {};
            for (int v = 0; v < 8; ++v) {
                for (int u = 0; u < 8; ++u) {
                    double sum = 0.0;
                    for (int y = 0; y < 8; ++y) {
                        for (int x = 0; x < 8; ++x) sum += (p.before[index(bx + x, by + y)] - 128.0) * wave(u, x) * wave(v, y);
                    }
                    f[v * 8 + u] = std::round(sum / step(v * 8 + u)) * step(v * 8 + u);
                }
            }
            for (int y = 0; y < 8; ++y) {
                for (int x = 0; x < 8; ++x) {
                    double sum = 128.0;
                    for (int v = 0; v < 8; ++v) {
                        for (int u = 0; u < 8; ++u) sum += f[v * 8 + u] * wave(u, x) * wave(v, y);
                    }
                    p.after[index(bx + x, by + y)] = static_cast<std::uint8_t>(std::lround(std::clamp(sum, 0.0, 255.0)));
                }
            }
        }
    }
    return p;
}

double psnr(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) sum += (a[i] - b[i]) * (a[i] - b[i]);
    return 10.0 * std::log10(255.0 * 255.0 * static_cast<double>(a.size()) / std::max(sum, 1e-9));
}

// The mean step across the blocks' edges less the mean step beside them, over the picture's soft part.
double blockiness(const std::vector<std::uint8_t>& p) {
    double at = 0.0, beside = 0.0;
    int count = 0;
    for (int y = 0; y < Picture::kHeight; ++y) {
        for (int x = 24; x <= 56; x += 8) {
            const std::size_t i = static_cast<std::size_t>(y) * Picture::kWidth + static_cast<std::size_t>(x);
            at += std::abs(p[i] - p[i - 1]);
            beside += 0.5 * (std::abs(p[i - 2] - p[i - 3]) + std::abs(p[i + 2] - p[i + 1]));
            ++count;
        }
    }
    return (at - beside) / count;
}

bool blocks_smoothed() {
    for (const double coarse : {0.5, 1.0, 1.6}) {
        const Picture p = quantized_picture(coarse);
        std::vector<std::uint8_t> made = p.after;
        galaxy::movie::smooth_blocks(made.data(), Picture::kWidth, Picture::kWidth, Picture::kHeight, p.steps);
        const double was = psnr(p.before, p.after), now = psnr(p.before, made);
        const double marks = blockiness(p.after), left = blockiness(made);
        int moved = 0;
        for (std::size_t i = 0; i < made.size(); ++i) moved = std::max(moved, std::abs(made[i] - p.after[i]));
        std::cout << "blocks at " << coarse << ": " << was << " -> " << now << " dB, marks " << marks << " -> " << left << ", moved " << moved << '\n';
        if (now < was + (coarse < 1.0 ? 0.05 : 0.2) || left > 0.5 * std::max(marks, 0.0) + 0.05) {
            std::cerr << "the blocks' marks stay\n";
            return false;
        }
        // The dark bar's hard sides stay: their own step keeps nine tenths.
        for (int y = 24; y < 64; ++y) {
            const std::size_t i = static_cast<std::size_t>(y) * Picture::kWidth + 14u;
            if (std::abs(made[i + 1] - made[i]) < 0.9 * std::abs(p.after[i + 1] - p.after[i]) - 2.0) {
                std::cerr << "a hard edge is softened\n";
                return false;
            }
        }
    }
    // A plane without quantization marks is left alone, and nothing past a row or a plane is written.
    std::vector<std::uint8_t> flat(40 * 20, 0xA5);
    for (int y = 0; y < 17; ++y) for (int x = 0; x < 33; ++x) flat[static_cast<std::size_t>(y * 40 + x)] = 90;
    const std::vector<std::uint8_t> copy = flat;
    galaxy::movie::smooth_blocks(flat.data(), 40, 33, 17, {2.0f, 4.0f, 4.0f});
    return flat == copy;
}

}  // namespace

int main() {
    if (!one_wave_across()) return 40;
    if (!blocks_smoothed()) return 41;
    // Baseline 4:2:0 THP image: six blocks with zero DC and EOB, hence 128.
    std::vector<std::uint8_t> input{0xFF, 0xD8};
    const auto segment = [&input](std::uint8_t marker, std::vector<std::uint8_t> bytes) {
        const auto length = bytes.size() + 2;
        input.insert(input.end(), {0xFF, marker, static_cast<std::uint8_t>(length >> 8), static_cast<std::uint8_t>(length)});
        input.insert(input.end(), bytes.begin(), bytes.end());
    };
    std::vector<std::uint8_t> quant(65, 1); quant[0] = 0;
    segment(0xDB, quant);
    segment(0xC0, {8, 0, 16, 0, 16, 3, 1, 0x22, 0, 2, 0x11, 0, 3, 0x11, 0});
    for (const auto descriptor : {0, 0x10}) {
        std::vector<std::uint8_t> huffman(18, 0);
        huffman[0] = static_cast<std::uint8_t>(descriptor); huffman[1] = 1;
        segment(0xC4, huffman);
    }
    segment(0xDA, {3, 1, 0, 2, 0, 3, 0, 0, 63, 0});
    input.insert(input.end(), {0, 0});
    std::array<std::uint8_t, 256> y{};
    std::array<std::uint8_t, 64> u{}, v{};
    if (galaxy::movie::decode_video(input, 16, 16, y, u, v) != 0 ||
        !std::all_of(y.begin(), y.end(), [](auto p) { return p == 128; }) ||
        !std::all_of(u.begin(), u.end(), [](auto p) { return p == 128; }) ||
        !std::all_of(v.begin(), v.end(), [](auto p) { return p == 128; })) return 1;
    for (std::size_t length = 0; length < input.size(); ++length) {
        if (galaxy::movie::decode_video({input.data(), length}, 16, 16, y, u, v) == 0) return 2;
    }
    if (galaxy::movie::decode_video(input, 32, 16, y, u, v) == 0 ||
        galaxy::movie::decode_video(input, 16, 16, std::span(y).first(255), u, v) == 0 ||
        galaxy::movie::decode_video(input, 16, 16, y, u, std::span(v).first(63)) == 0) return 3;
    // Widths of 8k + 1 to 8k + 7 (and heights not a multiple of 8): a block that starts past the plane's edge writes
    // nothing, the rest only their part inside; nothing past a plane is written (the guard bytes after each stay).
    for (const std::uint16_t height : {std::uint16_t{16}, std::uint16_t{9}}) {
        for (std::uint16_t width = 1; width < 40; ++width) {
            if (width % 8 == 0) continue;
            std::vector<std::uint8_t> image{0xFF, 0xD8};
            const auto put = [&image](std::uint8_t marker, std::vector<std::uint8_t> bytes) {
                const auto length = bytes.size() + 2;
                image.insert(image.end(), {0xFF, marker, static_cast<std::uint8_t>(length >> 8), static_cast<std::uint8_t>(length)});
                image.insert(image.end(), bytes.begin(), bytes.end());
            };
            put(0xDB, quant);
            put(0xC0, {8, static_cast<std::uint8_t>(height >> 8), static_cast<std::uint8_t>(height), static_cast<std::uint8_t>(width >> 8),
                       static_cast<std::uint8_t>(width), 3, 1, 0x22, 0, 2, 0x11, 0, 3, 0x11, 0});
            for (const auto descriptor : {0, 0x10}) {
                std::vector<std::uint8_t> huffman(18, 0);
                huffman[0] = static_cast<std::uint8_t>(descriptor); huffman[1] = 1;
                put(0xC4, huffman);
            }
            put(0xDA, {3, 1, 0, 2, 0, 3, 0, 0, 63, 0});
            // Each MCU: six blocks of a 1-bit DC code and a 1-bit end of block.
            const std::size_t mcus = std::size_t{(width + 15u) / 16u} * ((height + 15u) / 16u);
            image.insert(image.end(), (mcus * 12u + 7u) / 8u + 1u, 0);
            const std::size_t chroma = std::size_t{(width + 1u) / 2u} * ((height + 1u) / 2u);
            constexpr std::size_t kGuard = 64;
            std::vector<std::uint8_t> py(std::size_t{width} * height + kGuard, 0xA5), pu(chroma + kGuard, 0xA5), pv(chroma + kGuard, 0xA5);
            const auto whole = [](const std::vector<std::uint8_t>& plane, std::size_t texels) {
                return std::all_of(plane.begin(), plane.begin() + static_cast<std::ptrdiff_t>(texels), [](auto p) { return p == 128; }) &&
                       std::all_of(plane.begin() + static_cast<std::ptrdiff_t>(texels), plane.end(), [](auto p) { return p == 0xA5; });
            };
            if (galaxy::movie::decode_video(image, width, height, std::span(py).first(py.size() - kGuard),
                                            std::span(pu).first(chroma), std::span(pv).first(chroma)) != 0 ||
                !whole(py, py.size() - kGuard) || !whole(pu, chroma) || !whole(pv, chroma)) {
                std::cerr << "a " << width << " x " << height << " frame wrote past its planes or left texels unwritten\n";
                return 4;
            }
        }
    }
    std::cout << "THP bounds, EOF, constant image and dimension checks passed\n";

    // Every coefficient set, random quantizers: the exact SSE2 and FMA3 kernels give identical planes. DC code "0"
    // is size 4; AC code "1" is run 0 size 4, so each block is 0 + 4 bits, then 63 x (1 + 4 bits).
    std::mt19937 random(0x7468'7031u);
    // The fused kernel runs where the instruction is: AArch64 always (fmadd), x86 with FMA3.
    const bool fma3 = GALAXY_FUSED_MULTIPLY_ADD_IS_BASE || galaxy::host_has_fma3();
    for (unsigned frame = 0; frame < 200; ++frame) {
        std::vector<std::uint8_t> image{0xFF, 0xD8};
        const auto put = [&image](std::uint8_t marker, std::vector<std::uint8_t> bytes) {
            const auto length = bytes.size() + 2;
            image.insert(image.end(), {0xFF, marker, static_cast<std::uint8_t>(length >> 8), static_cast<std::uint8_t>(length)});
            image.insert(image.end(), bytes.begin(), bytes.end());
        };
        std::vector<std::uint8_t> table(65);
        for (std::size_t i = 1; i < table.size(); ++i) table[i] = static_cast<std::uint8_t>(1 + random() % 64);
        put(0xDB, table);
        put(0xC0, {8, 0, 16, 0, 16, 3, 1, 0x22, 0, 2, 0x11, 0, 3, 0x11, 0});
        std::vector<std::uint8_t> dc(17, 0), ac(17, 0);
        dc[0] = 0x00; dc[1] = 1; dc.push_back(0x04);
        ac[0] = 0x10; ac[1] = 2; ac.push_back(0x00); ac.push_back(0x04);
        put(0xC4, dc);
        put(0xC4, ac);
        put(0xDA, {3, 1, 0, 2, 0, 3, 0, 0, 63, 0});
        std::vector<bool> bits;
        const auto value = [&] { for (int i = 0; i < 4; ++i) bits.push_back((random() & 1u) != 0u); };
        for (int block = 0; block < 6; ++block) {
            bits.push_back(false);
            value();
            for (int coefficient = 1; coefficient < 64; ++coefficient) { bits.push_back(true); value(); }
        }
        for (std::size_t i = 0; i < bits.size(); i += 8) {
            std::uint8_t byte = 0;
            for (std::size_t j = 0; j < 8; ++j) byte = static_cast<std::uint8_t>((byte << 1) | (i + j < bits.size() && bits[i + j] ? 1 : 0));
            image.push_back(byte);
        }
        std::array<std::uint8_t, 256> exact_y{}, fused_y{};
        std::array<std::uint8_t, 64> exact_u{}, exact_v{}, fused_u{}, fused_v{};
        if (galaxy::movie::decode_video(image, 16, 16, exact_y, exact_u, exact_v, galaxy::movie::VideoKernel::ExactSse2) != 0) return 18;
        const auto fused = galaxy::movie::decode_video(image, 16, 16, fused_y, fused_u, fused_v, galaxy::movie::VideoKernel::Fma3);
        if (!fma3) {
            if (fused == 0) return 19;
            continue;
        }
        if (fused != 0 || exact_y != fused_y || exact_u != fused_u || exact_v != fused_v) return 20;
        if (std::all_of(exact_y.begin(), exact_y.end(), [&](auto p) { return p == exact_y[0]; })) return 21;
    }
    std::cout << "THP exact SSE2 and FMA3 kernels agree" << (fma3 ? "" : " (no FMA3 here: SSE2 only)") << '\n';

    // Sparse blocks, as movies have them: the DC alone, short rows, zero runs, and full rows, in 32x32 pictures (four
    // MCUs). AC codes, two bits each: 00 end of block, 01 run 0 size 4, 10 run 3 size 4, 11 sixteen zeros. Both kernels
    // (the row pass in SIMD and the scalar one) and packed and pitched planes give the same texels.
    for (unsigned frame = 0; frame < 400; ++frame) {
        std::vector<std::uint8_t> image{0xFF, 0xD8};
        const auto put = [&image](std::uint8_t marker, std::vector<std::uint8_t> bytes) {
            const auto length = bytes.size() + 2;
            image.insert(image.end(), {0xFF, marker, static_cast<std::uint8_t>(length >> 8), static_cast<std::uint8_t>(length)});
            image.insert(image.end(), bytes.begin(), bytes.end());
        };
        std::vector<std::uint8_t> table(65);
        for (std::size_t i = 1; i < table.size(); ++i) table[i] = static_cast<std::uint8_t>(1 + random() % 32);
        put(0xDB, table);
        put(0xC0, {8, 0, 32, 0, 32, 3, 1, 0x22, 0, 2, 0x11, 0, 3, 0x11, 0});
        std::vector<std::uint8_t> dc(17, 0), ac(17, 0);
        dc[0] = 0x00; dc[1] = 1; dc.push_back(0x04);
        ac[0] = 0x10; ac[2] = 4; ac.push_back(0x00); ac.push_back(0x04); ac.push_back(0x34); ac.push_back(0xF0);
        put(0xC4, dc);
        put(0xC4, ac);
        put(0xDA, {3, 1, 0, 2, 0, 3, 0, 0, 63, 0});
        std::vector<bool> bits;
        const auto value = [&] { for (int i = 0; i < 4; ++i) bits.push_back((random() & 1u) != 0u); };
        const auto code = [&](unsigned c) { bits.push_back((c & 2u) != 0u); bits.push_back((c & 1u) != 0u); };
        for (int block = 0; block < 6 * 4; ++block) {
            bits.push_back(false);
            value();
            // How far this block reaches: often the DC alone, else up to all 63.
            const unsigned shape = random() % 4u;
            const unsigned reach = shape == 0u ? 0u : shape == 1u ? 1u + random() % 9u : shape == 2u ? 1u + random() % 27u : 63u;
            unsigned at = 1;
            while (at <= reach && at < 64) {
                const unsigned pick = random() % 8u;
                if (pick == 0u && at + 16u <= reach && at + 16u < 64u) {
                    code(3);
                    at += 16;
                } else if (pick < 3u && at + 3u <= reach && at + 3u < 64u) {
                    code(2);
                    value();
                    at += 4;
                } else {
                    code(1);
                    value();
                    at += 1;
                }
            }
            if (at < 64) code(0);
        }
        for (std::size_t i = 0; i < bits.size(); i += 8) {
            std::uint8_t byte = 0;
            for (std::size_t j = 0; j < 8; ++j) byte = static_cast<std::uint8_t>((byte << 1) | (i + j < bits.size() && bits[i + j] ? 1 : 0));
            image.push_back(byte);
        }
        std::array<std::uint8_t, 1024> exact_y{}, fused_y{};
        std::array<std::uint8_t, 256> exact_u{}, exact_v{}, fused_u{}, fused_v{};
        if (galaxy::movie::decode_video(image, 32, 32, exact_y, exact_u, exact_v, galaxy::movie::VideoKernel::ExactSse2) != 0) return 22;
        if (fma3) {
            if (galaxy::movie::decode_video(image, 32, 32, fused_y, fused_u, fused_v, galaxy::movie::VideoKernel::Fma3) != 0 ||
                exact_y != fused_y || exact_u != fused_u || exact_v != fused_v) return 23;
        }
        // Pitched: rows 48 and 24 bytes apart; the bytes past each row are left alone.
        std::vector<std::uint8_t> py(48 * 32, 0xA5), pu(24 * 16, 0xA5), pv(24 * 16, 0xA5);
        if (galaxy::movie::decode_video(image, 32, 32, py, pu, pv, galaxy::movie::VideoKernel::Automatic, {48, 24, 24}) != 0) return 24;
        for (std::size_t row = 0; row < 32; ++row) {
            if (!std::equal(exact_y.begin() + row * 32, exact_y.begin() + row * 32 + 32, py.begin() + row * 48)) return 25;
            if (!std::all_of(py.begin() + row * 48 + 32, py.begin() + row * 48 + 48, [](auto b) { return b == 0xA5; })) return 26;
        }
        for (std::size_t row = 0; row < 16; ++row) {
            if (!std::equal(exact_u.begin() + row * 16, exact_u.begin() + row * 16 + 16, pu.begin() + row * 24) ||
                !std::equal(exact_v.begin() + row * 16, exact_v.begin() + row * 16 + 16, pv.begin() + row * 24)) return 27;
        }
        if (galaxy::movie::decode_video(image, 32, 32, std::span(py).first(48 * 31 + 31), pu, pv,
                                        galaxy::movie::VideoKernel::Automatic, {48, 24, 24}) == 0) return 28;
    }
    std::cout << "THP sparse blocks: kernels and pitched planes agree\n";
}
