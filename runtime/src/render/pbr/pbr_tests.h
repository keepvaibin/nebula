// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the files of galaxy_pbr_tests share (pbr_test_tools.cpp).
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include "galaxy/render/pbr/shader_words.h"

namespace pbr_tests {

using galaxy::pbr::float3;

void expect(bool ok, const std::string& what);
// The checks so far on one line, and a program's exit code: 0 when each passed.
int result();
inline bool near(float a, float b, float off) { return std::fabs(a - b) <= off; }
inline bool near(float3 a, float3 b, float off) { return near(a.x, b.x, off) && near(a.y, b.y, off) && near(a.z, b.z, off); }
inline float most_of(float3 v) { return std::fmax(std::fmax(v.x, v.y), v.z); }
inline float least_of(float3 v) { return std::fmin(std::fmin(v.x, v.y), v.z); }
// What an HDR10 display shows for a signal, linear Rec.709 over a paper white of `paper` cd/m2 (BT.2100's and BT.2087's
// own numbers, in doubles: the display is no part of what is tested). `curve`: a fault planted in its wire.
float3 hdr10_display(float3 signal, float paper, double curve = 1.0);
// A golden file's lines without its notes.
std::vector<std::string> lines_of(const std::string& path);

// Bytes that start at a multiple of sixteen, as a section of a pak does.
struct alignas(16) Row {
    std::byte b[16];
};
struct Bytes {
    std::vector<Row> rows;
    std::size_t size = 0;
    Bytes() = default;
    Bytes(const void* from, std::size_t bytes) : rows((bytes + 15) / 16), size(bytes) { std::memcpy(rows.data(), from, size); }
    explicit Bytes(const std::vector<std::uint32_t>& words) : Bytes(words.data(), words.size() * 4) {}
    std::span<const std::byte> span() const { return {reinterpret_cast<const std::byte*>(rows.data()), size}; }
    std::span<const std::byte> first(std::size_t n) const { return span().first(n); }
    std::byte* data() { return reinterpret_cast<std::byte*>(rows.data()); }
};
Bytes bytes_of(const std::string& path);

void the_cooked_section(const std::string& folder);  // pbr_pak_tests.cpp
void the_exact_hit();                                // surface_hit_tests.cpp
void lava();                                         // thick_lava_tests.cpp
void ice();                                          // ice_tests.cpp

}  // namespace pbr_tests
