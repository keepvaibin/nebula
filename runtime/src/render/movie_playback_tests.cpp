// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// HD movie replacements: the planes' layout, the JPEG YCbCr of known colours and the file lookup.

#include "galaxy/render/movie_playback.h"
#include "galaxy/crash_report.h"
#include "galaxy/test_temp.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#endif

using namespace galaxy::render;

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

std::uint32_t texel(const std::vector<std::uint8_t>& out, std::uint64_t offset, std::uint32_t pitch, std::uint32_t x,
                    std::uint32_t y) {
    return out[offset + static_cast<std::uint64_t>(y) * pitch + x];
}

void test_colours() {
    // 4x2 BGRA: white, red, green, blue on the top row, the same below.
    const std::uint8_t colours[4][4] = {{255, 255, 255, 255}, {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 0, 0, 255}};
    std::vector<std::uint8_t> bgra(4u * 2u * 4u);
    for (unsigned y = 0; y < 2u; ++y) {
        for (unsigned x = 0; x < 4u; ++x) std::memcpy(bgra.data() + (y * 4u + x) * 4u, colours[x], 4u);
    }
    std::array<std::uint64_t, 3> offsets{};
    std::array<std::uint32_t, 3> pitches{};
    const std::uint64_t size = movie_plane_layout(4u, 2u, offsets, pitches);
    expect(offsets[0] == 0u && pitches[0] == TextureBackend::kPitchAlignment &&
               offsets[1] % TextureBackend::kPlacementAlignment == 0u && offsets[2] > offsets[1] &&
               size == offsets[2] + pitches[2],
           "plane layout: aligned offsets and pitches, U and V half each way");
    std::vector<std::uint8_t> out(size, 0u);
    convert_bgra_to_movie_planes(bgra.data(), 4u, 2u, 16, out.data(), offsets, pitches);
    expect(texel(out, offsets[0], pitches[0], 0, 0) == 255u, "white: Y 255");
    expect(texel(out, offsets[0], pitches[0], 1, 1) == 76u, "red: Y 76");
    expect(texel(out, offsets[0], pitches[0], 2, 0) == 150u, "green: Y 150");
    expect(texel(out, offsets[0], pitches[0], 3, 0) == 29u, "blue: Y 29");
    // Chroma of white + red (2x2 block 0): mean R 255, G 127.5, B 127.5.
    // Cb = 128 - .168736*255 - .331264*127.5 + .5*127.5 = 106.8; Cr = 128 + .5*255 - .418688*127.5 - .081312*127.5 = 191.75
    const std::uint32_t cb0 = texel(out, offsets[1], pitches[1], 0, 0);
    const std::uint32_t cr0 = texel(out, offsets[2], pitches[2], 0, 0);
    expect(cb0 >= 106u && cb0 <= 107u && cr0 >= 191u && cr0 <= 192u, "white and red: Cb 107, Cr 192");
    // Green + blue (block 1): mean R 0, G 127.5, B 127.5: Cb = 128 - 42.2 + 63.75 = 149.5; Cr = 128 - 53.4 - 10.4 = 64.2
    const std::uint32_t cb1 = texel(out, offsets[1], pitches[1], 1, 0);
    const std::uint32_t cr1 = texel(out, offsets[2], pitches[2], 1, 0);
    expect(cb1 >= 149u && cb1 <= 150u && cr1 >= 64u && cr1 <= 65u, "green and blue: Cb 150, Cr 64");
    // A bottom-up picture (negative stride) gives the same planes.
    std::vector<std::uint8_t> flipped(out.size(), 0u);
    std::vector<std::uint8_t> bottom_up(bgra.size());
    std::memcpy(bottom_up.data(), bgra.data() + 16, 16);
    std::memcpy(bottom_up.data() + 16, bgra.data(), 16);
    convert_bgra_to_movie_planes(bottom_up.data() + 16, 4u, 2u, -16, flipped.data(), offsets, pitches);
    expect(flipped == out, "a negative stride reads rows upward");
}

void test_nv12() {
    const MovieYuvTransform same = movie_yuv_transform(false, true);
    expect(same.ky == 65536 && std::abs(same.kyb) <= 1 && std::abs(same.kyr) <= 1 && std::abs(same.kbb - 65536) <= 1 &&
               std::abs(same.kbr) <= 1 && std::abs(same.krb) <= 1 && std::abs(same.krr - 65536) <= 1,
           "a BT.601 full-range source passes through");
    // BT.709 limited: white (235, 128, 128) -> Y 255; black (16) -> 0; pure red (63, 102, 240) -> RGB (255, 0, 0)
    // whose JPEG YCbCr is (76, 85, 255).
    const MovieYuvTransform hd = movie_yuv_transform(true, false);
    const std::uint8_t luma[4] = {235, 16, 63, 63};
    const std::uint8_t chroma[4] = {128, 128, 102, 240};
    std::array<std::uint64_t, 3> offsets{};
    std::array<std::uint32_t, 3> pitches{};
    std::vector<std::uint8_t> out(movie_plane_layout(4u, 1u, offsets, pitches), 0u);
    convert_nv12_to_movie_planes(luma, 4, chroma, 4, 4u, 1u, hd, out.data(), offsets, pitches);
    const auto at = [&](unsigned plane, unsigned x) { return out[offsets[plane] + x]; };
    expect(at(0, 0) == 255u && at(0, 1) == 0u, "BT.709 limited white and black: Y 255 and 0");
    expect(std::abs(at(0, 2) - 76) <= 2 && std::abs(at(1, 1) - 85) <= 2 && at(2, 1) >= 253u,
           "BT.709 limited red: JPEG Y 76, Cb 85, Cr 255");

    // A picture tall enough to be split across threads: a full-range BT.601 source's planes are its own bytes.
    const std::uint32_t w = 302u;
    const std::uint32_t h = 401u;
    std::vector<std::uint8_t> y(static_cast<std::size_t>(w) * h);
    std::vector<std::uint8_t> uv(static_cast<std::size_t>(w + 1u) / 2u * 2u * ((h + 1u) / 2u));
    for (std::size_t i = 0; i < y.size(); ++i) y[i] = static_cast<std::uint8_t>(i * 7u + i / w);
    for (std::size_t i = 0; i < uv.size(); ++i) uv[i] = static_cast<std::uint8_t>(i * 13u + 5u);
    std::vector<std::uint8_t> planes(movie_plane_layout(w, h, offsets, pitches), 0u);
    const std::int32_t uv_pitch = static_cast<std::int32_t>((w + 1u) / 2u * 2u);
    convert_nv12_to_movie_planes(y.data(), static_cast<std::int32_t>(w), uv.data(), uv_pitch, w, h, same,
                                 planes.data(), offsets, pitches);
    bool equal = true;
    for (std::uint32_t row = 0; row < h; ++row) {
        for (std::uint32_t x = 0; x < w; ++x) {
            equal &= texel(planes, offsets[0], pitches[0], x, row) == y[static_cast<std::size_t>(row) * w + x];
        }
    }
    for (std::uint32_t row = 0; row < (h + 1u) / 2u; ++row) {
        for (std::uint32_t x = 0; x < (w + 1u) / 2u; ++x) {
            const std::size_t at_uv = static_cast<std::size_t>(row) * uv_pitch + x * 2u;
            equal &= texel(planes, offsets[1], pitches[1], x, row) == uv[at_uv] &&
                     texel(planes, offsets[2], pitches[2], x, row) == uv[at_uv + 1u];
        }
    }
    expect(equal, "a full-range BT.601 source split across threads: the planes are its bytes");
}

void test_find() {
    const std::filesystem::path root = galaxy::test_temp_path("nebula-movie-test");
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "a");
    std::filesystem::create_directories(root / "b");
    std::ofstream(root / "a" / "PrologueA.mp4") << "x";
    std::ofstream(root / "b" / "prologuea.MKV") << "x";
    std::ofstream(root / "b" / "EndingA.txt") << "x";
    std::ofstream(root / "a" / "StaffRoll.mp4") << "x";
    std::ofstream(root / "a" / "staffroll.NMOV") << "x";
    MoviePlayback movies;
    movies.configure({root / "a", root / "b"}, nullptr);
    expect(movies.find("/MovieData/StaffRoll.thp").filename() == std::filesystem::path("staffroll.NMOV"),
           "a cooked movie on every system, before a video of its name");
#if defined(_WIN32)
    const std::filesystem::path found = movies.find("/MovieData/PrologueA.thp");
    expect(found.parent_path() == root / "b", "a later folder wins, names and extensions in any case");
#else
    expect(movies.find("/MovieData/PrologueA.thp").empty(), "a video file is Windows' only");
#endif
    expect(movies.find("/MovieData/EndingA.thp").empty(), "other extensions are not videos");
    expect(movies.find("/MovieData/PrologueB.thp").empty(), "no file: none");
    // Without a stager no decoder starts.
    MovieFrameMark mark{};
    const char name[] = "/MovieData/PrologueA.thp";
    std::memcpy(mark.name.data(), name, sizeof(name));
    mark.frame = 0;
    mark.frame_rate = 30.0f;
    expect(movies.frame(mark) == nullptr, "no upload buffers: no frame");
    movies.shutdown();
    std::filesystem::remove_all(root);
}

// A cooked movie of `frames` 16x16 frames, each one baseline JPEG of a constant picture (six blocks with zero DC and
// end of block: every texel 128), as the importer lays them out.
std::vector<std::uint8_t> cooked_movie(std::uint32_t frames) {
    std::vector<std::uint8_t> jpeg{0xFF, 0xD8};
    const auto segment = [&jpeg](std::uint8_t marker, std::vector<std::uint8_t> bytes) {
        const auto length = bytes.size() + 2;
        jpeg.insert(jpeg.end(), {0xFF, marker, static_cast<std::uint8_t>(length >> 8), static_cast<std::uint8_t>(length)});
        jpeg.insert(jpeg.end(), bytes.begin(), bytes.end());
    };
    std::vector<std::uint8_t> quant(65, 1);
    quant[0] = 0;
    segment(0xDB, quant);
    segment(0xC0, {8, 0, 16, 0, 16, 3, 1, 0x22, 0, 2, 0x11, 0, 3, 0x11, 0});
    for (const auto descriptor : {0, 0x10}) {
        std::vector<std::uint8_t> huffman(18, 0);
        huffman[0] = static_cast<std::uint8_t>(descriptor);
        huffman[1] = 1;
        segment(0xC4, huffman);
    }
    segment(0xDA, {3, 1, 0, 2, 0, 3, 0, 0, 63, 0});
    jpeg.insert(jpeg.end(), {0, 0});
    const auto padded = static_cast<std::uint32_t>((jpeg.size() + 31) / 32 * 32);
    const std::uint32_t first = (0x40u + frames * 16u + 31u) / 32u * 32u;
    std::vector<std::uint8_t> out(first, 0);
    const auto put = [&out](std::size_t at, std::uint32_t value) { std::memcpy(out.data() + at, &value, 4); };
    std::memcpy(out.data(), "NMOV", 4);
    put(4, frames);
    const float rate = 30.0f;
    std::memcpy(out.data() + 8, &rate, 4);
    put(12, padded);
    put(16, 0x40u);
    put(20, 16);
    put(24, 16);
    for (std::uint32_t f = 0; f < frames; ++f) {
        const std::size_t at = out.size();
        out.resize(at + padded, 0);
        put(0x40u + f * 16u, static_cast<std::uint32_t>(at));
        put(0x40u + f * 16u + 4u, padded);
        put(0x40u + f * 16u + 8u, static_cast<std::uint32_t>(jpeg.size()));
        std::memcpy(out.data() + at, jpeg.data(), jpeg.size());
    }
    return out;
}

// Twelve 16x16 AV1 frames of one grey each, 40 + 16 * its number, a key frame every four (ffmpeg's geq through libaom).
constexpr std::uint8_t kAv1Frames[] = {
    0x12, 0x00, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x9F, 0xF9, 0xB5, 0xF2, 0x00, 0x80, 0x32, 0x0F, 0x10, 0x00, 0x87,
    0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x3E, 0xF3, 0x07, 0x17, 0x80, 0x12, 0x00, 0x32, 0x13, 0x30, 0x03, 0x80,
    0x80, 0x00, 0x00, 0x46, 0x93, 0x80, 0x00, 0x02, 0x00, 0x00, 0x20, 0x00, 0x19, 0x38, 0xC5, 0xEE, 0x12, 0x00, 0x32,
    0x13, 0x30, 0x04, 0xC1, 0x00, 0x02, 0x00, 0x46, 0x93, 0x80, 0x00, 0x02, 0x00, 0x00, 0x20, 0x00, 0x1B, 0x66, 0xF5,
    0x5E, 0x12, 0x00, 0x32, 0x13, 0x30, 0x06, 0xC2, 0x04, 0x04, 0x00, 0x46, 0x93, 0x80, 0x00, 0x02, 0x00, 0x00, 0x20,
    0x00, 0x1E, 0x62, 0x86, 0x68, 0x12, 0x00, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x9F, 0xF9, 0xB5, 0xF2, 0x00, 0x80,
    0x32, 0x0E, 0x10, 0x00, 0x88, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x3E, 0xF3, 0x11, 0xB8, 0x12, 0x00, 0x32,
    0x13, 0x30, 0x03, 0x80, 0x80, 0x00, 0x00, 0x7A, 0x4E, 0x00, 0x00, 0x08, 0x00, 0x00, 0x80, 0x00, 0x00, 0x03, 0xC8,
    0x7C, 0x12, 0x00, 0x32, 0x13, 0x30, 0x04, 0xC1, 0x00, 0x02, 0x00, 0x7A, 0x4E, 0x00, 0x00, 0x08, 0x00, 0x00, 0x80,
    0x00, 0x00, 0x10, 0x78, 0x20, 0x12, 0x00, 0x32, 0x13, 0x30, 0x06, 0xC2, 0x04, 0x04, 0x00, 0x7A, 0x4E, 0x00, 0x00,
    0x08, 0x00, 0x00, 0x80, 0x00, 0x00, 0x27, 0x37, 0x48, 0x12, 0x00, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x01, 0x9F, 0xF9,
    0xB5, 0xF2, 0x00, 0x80, 0x32, 0x0E, 0x10, 0x00, 0x88, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x3E, 0xE6, 0xB6,
    0x18, 0x12, 0x00, 0x32, 0x13, 0x30, 0x03, 0x80, 0x80, 0x00, 0x00, 0x46, 0x93, 0x80, 0x00, 0x02, 0x00, 0x00, 0x20,
    0x00, 0x19, 0x38, 0xC6, 0x12, 0x12, 0x00, 0x32, 0x13, 0x30, 0x04, 0xC1, 0x00, 0x02, 0x00, 0x46, 0x93, 0x80, 0x00,
    0x02, 0x00, 0x00, 0x20, 0x00, 0x1B, 0x66, 0xF5, 0xC2, 0x12, 0x00, 0x32, 0x13, 0x30, 0x06, 0xC2, 0x04, 0x04, 0x00,
    0x46, 0x93, 0x80, 0x00, 0x02, 0x00, 0x00, 0x20, 0x00, 0x1E, 0x62, 0x87, 0x68};
constexpr std::array<std::uint32_t, 12> kAv1Sizes{31, 23, 23, 23, 30, 23, 23, 23, 30, 23, 23, 23};
// They as a cooked movie of 30 frames a second, the units of the frames `broken` names ones no decoder takes.
std::vector<std::uint8_t> av1_movie(const std::function<bool(std::uint32_t)>& broken) {
    const auto frames = static_cast<std::uint32_t>(kAv1Sizes.size());
    std::vector<std::uint8_t> out(0x40u + frames * 16u, 0);
    const auto put = [&out](std::size_t at, std::uint32_t value) { std::memcpy(out.data() + at, &value, 4); };
    std::memcpy(out.data(), "NMOV", 4);
    put(4, frames);
    const float rate = 30.0f;
    std::memcpy(out.data() + 8, &rate, 4);
    put(16, 0x40u);
    put(20, 16);
    put(24, 16);
    put(0x24, 1);
    const std::uint8_t* unit = kAv1Frames;
    std::uint32_t largest = 0;
    for (std::uint32_t f = 0; f < frames; ++f) {
        const std::size_t at = out.size();
        const std::uint32_t padded = (kAv1Sizes[f] + 31u) / 32u * 32u;
        largest = std::max(largest, padded);
        out.resize(at + padded, 0);
        put(0x40u + f * 16u, static_cast<std::uint32_t>(at));
        put(0x40u + f * 16u + 4u, padded);
        put(0x40u + f * 16u + 8u, kAv1Sizes[f]);
        if (broken(f)) {
            std::memset(out.data() + at, 0xFF, kAv1Sizes[f]);  // an OBU whose size never ends: refused
        } else {
            std::memcpy(out.data() + at, unit, kAv1Sizes[f]);
        }
        unit += kAv1Sizes[f];
    }
    put(12, largest);
    return out;
}

// Ten-bit pictures: HDR10's codes as they are in 16 bits; BT.709's in bytes, the steps between two bytes kept by noise.
void test_ten_bits() {
    std::array<std::uint64_t, 3> offsets{};
    std::array<std::uint32_t, 3> pitches{};
    constexpr std::uint32_t w = 256u, h = 130u;
    std::vector<std::uint16_t> y(static_cast<std::size_t>(w) * h), c(static_cast<std::size_t>(w / 2u) * (h / 2u), 512u);
    for (std::size_t i = 0; i < y.size(); ++i) y[i] = static_cast<std::uint16_t>(i % 1024u);
    c[5] = 1023u;
    const auto bytes = [](const std::vector<std::uint16_t>& v) { return reinterpret_cast<const std::uint8_t*>(v.data()); };
    std::vector<std::uint8_t> out(movie_plane_layout(w, h, offsets, pitches, 2u), 0u);
    expect(pitches[0] >= w * 2u && pitches[1] >= w, "two bytes a texel");
    copy_hdr10_to_movie_planes(bytes(y), w * 2u, bytes(c), bytes(c), w, w, h, out.data(), offsets, pitches);
    bool same = true;
    for (std::uint32_t row = 0; row < h; ++row) {
        const auto* line = reinterpret_cast<const std::uint16_t*>(out.data() + offsets[0] + static_cast<std::size_t>(row) * pitches[0]);
        for (std::uint32_t x = 0; x < w; ++x) same &= std::lround(line[x] * 1023.0 / 65535.0) == y[static_cast<std::size_t>(row) * w + x];
    }
    expect(same, "HDR10: every ten-bit code, whole");
    expect(reinterpret_cast<const std::uint16_t*>(out.data() + offsets[2])[5] == 65535u, "code 1023 is 1");

    const MovieYuvTransform hd = movie_yuv_transform(true, false);
    std::vector<std::uint8_t> planes(movie_plane_layout(w, h, offsets, pitches), 0u);
    c[5] = 512u;
    for (const std::uint16_t code : {std::uint16_t{64}, std::uint16_t{401}, std::uint16_t{402}, std::uint16_t{403}, std::uint16_t{404}, std::uint16_t{940}}) {
        std::fill(y.begin(), y.end(), code);
        convert_i420_10_to_movie_planes(bytes(y), w * 2u, bytes(c), bytes(c), w, w, h, hd, 3u, planes.data(), offsets, pitches);
        double sum = 0.0;
        int least = 255, most = 0;
        for (std::uint32_t row = 0; row < 128u; ++row) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const int v = planes[offsets[0] + static_cast<std::size_t>(row) * pitches[0] + x];
                sum += v;
                least = std::min(least, v);
                most = std::max(most, v);
            }
        }
        const double want = (code - 64) / 876.0 * 255.0;
        expect(std::abs(sum / (128.0 * w) - want) < 0.02 + (code == 940 ? 0.5 : 0.0) && most - least <= 1,
               "a ten-bit grey's mean is its own between two bytes");
        expect(planes[offsets[1]] == 128u && planes[offsets[2] + 7u] == 128u, "grey stays grey");
    }
}

void test_index() {
    const std::vector<std::uint8_t> movie = cooked_movie(3);
    const CookedMovieIndex index = index_cooked_movie(movie.data(), movie.size());
    expect(index.width == 16u && index.height == 16u && index.frames == 3u && index.frame_rate == 30.0f, "a cooked movie's frame table");
    expect(index.frames == 3u && index.frame(0).at == 0x80u && index.frame(2).at - index.frame(1).at == index.frame(1).at - index.frame(0).at &&
               index.frame(0).video == index.frame(2).video,
           "each frame where its entry says");
    // A file cut short: the last frame's entry names bytes past its end.
    expect(index_cooked_movie(movie.data(), movie.size() - 1).empty(), "a cut-off movie has no table");
    std::vector<std::uint8_t> bad = movie;
    bad[0] = 'X';
    expect(index_cooked_movie(bad.data(), bad.size()).empty(), "not NMOV: no table");
    // A table past the file, a frame over the table, a frame not aligned, a frame whose video passes its size.
    const auto broken = [&movie](std::size_t at, std::uint32_t value) {
        std::vector<std::uint8_t> copy = movie;
        std::memcpy(copy.data() + at, &value, 4);
        return index_cooked_movie(copy.data(), copy.size()).empty();
    };
    expect(broken(4, 0x10000000u), "a frame count past the file: no table");
    expect(broken(16, static_cast<std::uint32_t>(movie.size())), "a table past the file: no table");
    expect(broken(16, 0x20u), "a table over the header: no table");
    expect(broken(0x40, 0x60u), "a frame over the table: no table");
    expect(broken(0x50, index.frame(1).at + 1u), "a frame not aligned: no table");
    expect(broken(0x48, index.frame(0).size + 1u), "a video past its frame: no table");
    // The codec word (0x24) and an AV1 movie's colour word (0x28).
    expect(index.codec == CookedMovieCodec::Jpeg && !index.bt709_limited, "a JPEG movie's codec word is 0");
    std::vector<std::uint8_t> other = movie;
    other[0x24] = 2;
    expect(index_cooked_movie(other.data(), other.size()).empty(), "codec 2: no table");
    std::vector<std::uint8_t> av1 = movie;
    av1[0x24] = 1;
    av1[0x28] = 1;
    const CookedMovieIndex av1_index = index_cooked_movie(av1.data(), av1.size());
    expect(movie_av1_supported() ? av1_index.codec == CookedMovieCodec::Av1 && av1_index.bt709_limited &&
                                       av1_index.frames == 3u
                                 : av1_index.empty(),
           "an AV1 movie: a table only where the build decodes AV1");
    av1[0x28] = 2;
    const CookedMovieIndex hdr = index_cooked_movie(av1.data(), av1.size());
    expect(movie_av1_supported() ? hdr.hdr10 && !hdr.bt709_limited && hdr.frames == 3u : hdr.empty(), "colour word 2: HDR10");
    av1[0x28] = 3;
    expect(index_cooked_movie(av1.data(), av1.size()).empty(), "an AV1 movie's colour word past 2: no table");
    // I420 in JPEG's own YCbCr: the planes are its bytes.
    {
        std::uint8_t y[4 * 2] = {10, 20, 30, 40, 50, 60, 70, 80};
        const std::uint8_t u[2] = {100, 110};
        const std::uint8_t v[2] = {150, 160};
        std::array<std::uint64_t, 3> offsets{};
        std::array<std::uint32_t, 3> pitches{};
        std::vector<std::uint8_t> planes(movie_plane_layout(4, 2, offsets, pitches));
        convert_i420_to_movie_planes(y, 4, u, v, 2, 4, 2, movie_yuv_transform(false, true), planes.data(), offsets, pitches);
        expect(planes[offsets[0] + pitches[0] + 3] == 80 && planes[offsets[1] + 1] == 110 && planes[offsets[2]] == 150,
               "I420 in JPEG's YCbCr copies through");
    }

#if defined(_WIN32)
    // The cooked decoder through the playback: frames in turn, a repeat, a loop, a wrap past the end, a jump back. The
    // decoder is held back at first (its upload buffers wait on `held`): the render thread's call returns at once.
    std::vector<std::unique_ptr<std::vector<std::uint8_t>>> buffers;
    std::mutex buffers_mutex;
    std::condition_variable buffers_open;
    bool held = true;
    MoviePlayback playback;
    const std::function<TextureBackend::UploadChunk(std::uint64_t)> playback_stager = [&](std::uint64_t size) {
        std::unique_lock<std::mutex> lock(buffers_mutex);
        buffers_open.wait(lock, [&] { return !held; });
        buffers.push_back(std::make_unique<std::vector<std::uint8_t>>(size));
        TextureBackend::UploadChunk chunk{};
        chunk.cpu_base = buffers.back()->data();
        chunk.size = size;
        return chunk;
    };
    playback.configure({}, playback_stager);
    MovieFrameMark mark{};
    const char name[] = "/MovieData/Test.thp";
    std::memcpy(mark.name.data(), name, sizeof(name));
    mark.frame_rate = 30.0f;
    mark.data = movie.data();
    mark.size = movie.size();
    mark.width = 16;
    mark.height = 16;
    mark.frame = -2;
    expect(playback.frame(mark) == nullptr, "opening: no frame yet");
    mark.frame = 0;
    const auto asked = std::chrono::steady_clock::now();
    const MovieFrame* const before = playback.frame(mark);
    expect(before == nullptr && std::chrono::steady_clock::now() - asked < std::chrono::milliseconds(100),
           "the decoder held back: the render thread's call returns at once, with no frame");
    {
        std::lock_guard<std::mutex> lock(buffers_mutex);
        held = false;
    }
    buffers_open.notify_all();
    // Each frame asked for until it shows: a frame shown meanwhile is the asked one or one before it, never after.
    bool right = true;
    for (const std::int32_t wanted : {0, 1, 1, 2, 3, 5, 0, 2, 1}) {
        mark.frame = wanted;
        const MovieFrame* shown = nullptr;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::chrono::steady_clock::now() < deadline) {
            shown = playback.frame(mark);
            if (shown != nullptr && shown->frame == wanted % 3) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        right &= shown != nullptr && shown->frame == wanted % 3 && shown->staging &&
                 shown->staging->cpu_base[shown->offsets[0]] == 128 && shown->staging->cpu_base[shown->offsets[1]] == 128 &&
                 shown->staging->cpu_base[shown->offsets[2] + shown->pitches[2] * 7 + 7] == 128;
    }
    expect(right, "every frame the mark names, decoded");
    const MoviePlayback::Stats stats = playback.stats();
    expect(stats.cooked_failed == 0u && stats.cooked_shown >= 6u && stats.cooked_late >= 1u, "no frame failed; the held-back take counted late");
    mark.frame = MovieFrameMark::kNone;
    expect(playback.frame(mark) == nullptr, "closed: no frame");
    // A cooked replacement beside the game (30 frames a second) in place of the disc's, at the game movie's time (60).
    {
        const std::filesystem::path root = galaxy::test_temp_path("nebula-movie-loose");
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        const std::vector<std::uint8_t> loose = cooked_movie(3);
        std::ofstream(root / "Test.nmov", std::ios::binary).write(reinterpret_cast<const char*>(loose.data()), static_cast<std::streamsize>(loose.size()));
        playback.configure({root}, playback_stager);
        mark.frame_rate = 60.0f;
        bool timed = true;
        for (const std::int32_t game : {0, 2, 3, 4, 7}) {
            mark.frame = game;
            const MovieFrame* shown = nullptr;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (std::chrono::steady_clock::now() < deadline) {
                shown = playback.frame(mark);
                if (shown != nullptr && shown->frame == (game / 2) % 3) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            timed &= shown != nullptr && shown->frame == (game / 2) % 3;
        }
        expect(timed, "a .nmov beside the game: its frames at the game movie's time");
        expect(playback.stats().opened == 1u, "the .nmov counted as a replacement opened");
        playback.shutdown();
        std::filesystem::remove_all(root);
    }
#endif
}

#if defined(_WIN32)
// One frame of `mark` from `playback`, asked until it shows (10 s at most).
const MovieFrame* frame_shown(MoviePlayback& playback, const MovieFrameMark& mark) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        if (const MovieFrame* shown = playback.frame(mark)) return shown;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return nullptr;
}
#endif

// A .nmov read late has frames to catch up on, and one of a mod may not decode at all: the disc's own film shows until the
// replacement has a picture, and an AV1 replacement starts at the last key frame before the place asked for.
void test_replacement_catches_up() {
    std::vector<bool> keys;
    const std::uint8_t* unit = kAv1Frames;
    for (const std::uint32_t size : kAv1Sizes) {
        keys.push_back(movie_av1_starts_at(unit, size));
        expect(!movie_av1_starts_at(unit, 3u), "a unit cut short starts nothing");
        unit += size;
    }
    expect(keys == std::vector<bool>({true, false, false, false, true, false, false, false, true, false, false, false}),
           "AV1's key frames are found");
#if defined(_WIN32)
    std::vector<std::unique_ptr<std::vector<std::uint8_t>>> buffers;
    std::mutex buffers_mutex;
    const auto stager = [&](std::uint64_t size) {
        const std::lock_guard<std::mutex> lock(buffers_mutex);
        buffers.push_back(std::make_unique<std::vector<std::uint8_t>>(size));
        TextureBackend::UploadChunk chunk{};
        chunk.cpu_base = buffers.back()->data();
        chunk.size = size;
        return chunk;
    };
    const std::vector<std::uint8_t> disc = cooked_movie(12);
    MovieFrameMark mark{};
    const char name[] = "/MovieData/Late.thp";
    std::memcpy(mark.name.data(), name, sizeof(name));
    mark.frame_rate = 30.0f;
    mark.data = disc.data();
    mark.size = disc.size();
    mark.width = 16;
    mark.height = 16;
    const std::filesystem::path root = galaxy::test_temp_path("nebula-movie-late");
    const auto play = [&](const std::vector<std::uint8_t>& replacement, std::int32_t frame, const auto& check) {
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        std::ofstream(root / "Late.nmov", std::ios::binary)
            .write(reinterpret_cast<const char*>(replacement.data()), static_cast<std::streamsize>(replacement.size()));
        MoviePlayback playback;
        playback.configure({root}, stager);
        mark.frame = frame;
        check(playback);
        playback.shutdown();
        std::filesystem::remove_all(root);
    };
    const auto grey = [](const MovieFrame* shown) {
        return shown != nullptr && shown->staging ? int{shown->staging->cpu_base[shown->offsets[0]]} : -1;
    };
    // No picture of the replacement decodes: the disc's film (grey 128) from its first picture to the last call.
    std::vector<std::uint8_t> refused = cooked_movie(12);
    const CookedMovieIndex index = index_cooked_movie(refused.data(), refused.size());
    for (std::uint32_t f = 0; f < index.frames; ++f) std::memset(refused.data() + index.frame(f).at, 0, index.frame(f).video);
    play(refused, 0, [&](MoviePlayback& playback) {
        expect(frame_shown(playback, mark) != nullptr, "the disc's film plays while the replacement is read");
        bool there = true;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        for (int after = 0; after < 40 && std::chrono::steady_clock::now() < deadline;) {
            mark.frame = (mark.frame + 1) % 12;
            there &= grey(playback.frame(mark)) == 128;
            after += playback.stats().cooked_failed != 0u ? 1 : 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(playback.stats().opened == 1u && playback.stats().cooked_failed != 0u, "the replacement was tried and refused");
        expect(there, "a replacement with no picture leaves the disc's film on the screen");
    });
    // Asked for frame 9 first, with every frame before the key frame at 8 broken: only a start at 8 shows it.
    if (movie_av1_supported()) {
        play(av1_movie([](std::uint32_t f) { return f < 8u; }), 9, [&](MoviePlayback& playback) {
            int seen = -1;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (seen != 184 && std::chrono::steady_clock::now() < deadline) {
                seen = grey(playback.frame(mark));
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            expect(seen == 184, "a late start: frame 9 through the key frame at 8 alone");
            expect(playback.stats().cooked_failed == 0u, "and no frame before it was tried");
        });
        // Every frame in turn, and back: each is its own grey.
        play(av1_movie([](std::uint32_t) { return false; }), 0, [&](MoviePlayback& playback) {
            bool right = true;
            for (const std::int32_t wanted : {0, 1, 2, 3, 4, 5, 11, 6, 2, 9, 0}) {
                mark.frame = wanted;
                int seen = -1;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                while (std::abs(seen - (40 + 16 * wanted)) > 1 && std::chrono::steady_clock::now() < deadline) {
                    seen = grey(playback.frame(mark));
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                right &= std::abs(seen - (40 + 16 * wanted)) <= 1;
            }
            expect(right, "AV1 frames in turn, ahead and back show themselves");
        });
    }
#endif
}

// The movie thread may be done with the job before the call that gave it comes back: even then the decoder ends there.
void test_ended_in_the_job() {
    struct Decoder {
        std::thread::id* ended_on;
        ~Decoder() { *ended_on = std::this_thread::get_id(); }
    };
    std::thread::id ended_on, movie_thread;
    galaxy::render::end_in_job(std::unique_ptr<Decoder>(new Decoder{&ended_on}), [&](std::function<void()> job) {
        std::thread other([&] {
            movie_thread = std::this_thread::get_id();
            job();
            job = nullptr;
        });
        other.join();
    });
    expect(ended_on == movie_thread && ended_on != std::this_thread::get_id(),
           "ST9: a closed movie's decoder ends on the movie thread, however fast its job is done");
}

// ST9: the render thread never waits on the movie's file work. A closed movie's decoder ends on the movie thread: with
// its decoder stuck in an upload buffer, closing the movie (and opening the next) returns at once, where the old close
// joined the decoder's thread on the render thread. The replacement folders are read and the .nmov is read whole on
// the movie thread too: the frames come once they are, and the render thread's calls meanwhile return at once.
// ST10: a crash while the disc's own movie decodes names no replacement file; one while a replacement decodes names it.
void test_movie_thread() {
#if defined(_WIN32)
    const std::vector<std::uint8_t> movie = cooked_movie(3);
    std::vector<std::unique_ptr<std::vector<std::uint8_t>>> buffers;
    std::mutex buffers_mutex;
    std::condition_variable buffers_open;
    bool held = false;
    std::atomic<int> stuck{0};
    galaxy::crash::Activity seen = galaxy::crash::Activity::None;
    std::string seen_file;
    const std::function<TextureBackend::UploadChunk(std::uint64_t)> stager = [&](std::uint64_t size) {
        std::unique_lock<std::mutex> lock(buffers_mutex);
        char file[260] = {};
        seen = galaxy::crash::current_activity(file, sizeof(file));  // the decoder's thread: what a crash here names
        seen_file = file;
        if (held) {
            ++stuck;
            buffers_open.wait(lock, [&] { return !held; });
        }
        buffers.push_back(std::make_unique<std::vector<std::uint8_t>>(size));
        TextureBackend::UploadChunk chunk{};
        chunk.cpu_base = buffers.back()->data();
        chunk.size = size;
        return chunk;
    };
    const auto release = [&] {
        {
            std::lock_guard<std::mutex> lock(buffers_mutex);
            held = false;
        }
        buffers_open.notify_all();
    };
    MovieFrameMark mark{};
    const char name[] = "/MovieData/Test.thp";
    std::memcpy(mark.name.data(), name, sizeof(name));
    mark.frame_rate = 30.0f;
    mark.data = movie.data();
    mark.size = movie.size();
    mark.width = 16;
    mark.height = 16;
    mark.frame = 0;
    {
        MoviePlayback playback;
        playback.configure({}, stager);
        expect(frame_shown(playback, mark) != nullptr, "the disc's own movie plays");
        {
            std::lock_guard<std::mutex> lock(buffers_mutex);
            expect(seen == galaxy::crash::Activity::None && seen_file.empty(),
                   "ST10: the disc's own movie decoding names no replacement for a crash");
        }
        // The decoder stuck in its next upload buffer (a new movie's first frame), then the movie closed under it.
        {
            std::lock_guard<std::mutex> lock(buffers_mutex);
            held = true;
        }
        const char other[] = "/MovieData/Other.thp";
        std::memcpy(mark.name.data(), other, sizeof(other));
        (void)playback.frame(mark);
        const auto stuck_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (stuck.load() == 0 && std::chrono::steady_clock::now() < stuck_by) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        expect(stuck.load() > 0, "the decoder is held in its upload buffer");
        // A guard: the decoder released after 3 s, so a close that waits for it ends (and fails) rather than hangs.
        std::thread guard([&] {
            std::this_thread::sleep_for(std::chrono::seconds(3));
            release();
        });
        mark.frame = MovieFrameMark::kNone;
        const auto asked = std::chrono::steady_clock::now();
        expect(playback.frame(mark) == nullptr, "closed: no frame");
        std::memcpy(mark.name.data(), name, sizeof(name));
        mark.frame = 0;
        (void)playback.frame(mark);  // the next movie opens while the closed one's decoder is still stuck
        const auto took = std::chrono::steady_clock::now() - asked;
        expect(took < std::chrono::milliseconds(500),
               "ST9: closing a movie whose decoder is stuck returns at once (its thread ends on the movie thread)");
        guard.join();
        expect(frame_shown(playback, mark) != nullptr, "the next movie plays once the stuck decoder is let go");
        playback.shutdown();
    }
    // A .nmov replacement: found and read on the movie thread; a crash while it decodes names it.
    {
        const std::filesystem::path root = galaxy::test_temp_path("nebula-movie-thread");
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        std::ofstream(root / "Test.nmov", std::ios::binary).write(reinterpret_cast<const char*>(movie.data()), static_cast<std::streamsize>(movie.size()));
        MoviePlayback playback;
        playback.configure({root}, stager);
        mark.frame = 0;
        bool replaced = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!replaced && std::chrono::steady_clock::now() < deadline) {
            (void)playback.frame(mark);
            replaced = playback.stats().opened == 1u;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(replaced, "ST9: the .nmov found and read on the movie thread, then opened");
        expect(frame_shown(playback, mark) != nullptr, "the .nmov plays");
        {
            std::lock_guard<std::mutex> lock(buffers_mutex);
            expect(seen == galaxy::crash::Activity::Movie && seen_file.find("Test.thp") != std::string::npos,
                   "ST10: a replacement decoding names it for a crash");
        }
        playback.shutdown();
        std::filesystem::remove_all(root);
    }
#endif
}

// A movie that runs on faster than its decoder keeps up: each picture asks for a frame ten on, past the decoder's reach, so
// the frame asked for is never the one there. The newest frame decoded shows, never one after the frame asked for and never
// one before the last shown; the old decoder threw each away at the jump and the screen stayed black.
void test_overtaken() {
#if defined(_WIN32)
    constexpr std::int32_t kFrames = 2000;
    const std::vector<std::uint8_t> movie = cooked_movie(kFrames);
    std::vector<std::unique_ptr<std::vector<std::uint8_t>>> buffers;
    std::mutex buffers_mutex;
    MoviePlayback playback;
    playback.configure({}, [&](std::uint64_t size) {
        std::lock_guard<std::mutex> lock(buffers_mutex);
        buffers.push_back(std::make_unique<std::vector<std::uint8_t>>(static_cast<std::size_t>(size)));
        TextureBackend::UploadChunk chunk{};
        chunk.cpu_base = buffers.back()->data();
        chunk.size = size;
        return chunk;
    });
    MovieFrameMark mark{};
    const char name[] = "/MovieData/Test.thp";
    std::memcpy(mark.name.data(), name, sizeof(name));
    mark.frame_rate = 30.0f;
    mark.data = movie.data();
    mark.size = movie.size();
    mark.width = 16;
    mark.height = 16;
    std::int32_t last = -1;
    int pictures = 0;
    bool in_order = true;
    for (std::int32_t wanted = 0; wanted < kFrames / 2; wanted += 10) {
        mark.frame = wanted;
        if (const MovieFrame* shown = playback.frame(mark)) {
            in_order &= shown->frame <= wanted && shown->frame >= last;
            pictures += shown->frame != last ? 1 : 0;
            last = shown->frame;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    expect(pictures >= 10, "a movie ahead of its decoder shows the newest frames decoded, not black");
    expect(in_order, "those frames never run ahead of the movie and never go back");
    // Back to the start: no frame from before the jump shows as if it came first.
    mark.frame = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    const MovieFrame* shown = nullptr;
    while (std::chrono::steady_clock::now() < deadline) {
        shown = playback.frame(mark);
        if (shown != nullptr && shown->frame == 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(shown != nullptr && shown->frame == 0, "a jump back starts again at its frame");
    playback.shutdown();
#endif
}

}  // namespace

int main() {
    test_colours();
    test_nv12();
    test_find();
    test_ten_bits();
    test_index();
    test_ended_in_the_job();
    test_movie_thread();
    test_replacement_catches_up();
    test_overtaken();
    if (failures == 0) std::cout << "movie playback tests passed\n";
    return failures == 0 ? 0 : 1;
}
