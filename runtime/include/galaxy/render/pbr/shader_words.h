// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The words of the shader language the shared shading files (runtime/shaders/pbr/*.hlsli) are written in, for C++: vectors
// of two, three and four, the arithmetic between them channel by channel, and the few functions those files call. With it
// a C++ file includes the shader's own text, so what the tests prove is what the pictures run.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

// A loop the shader compiler keeps as one; C++'s says nothing.
#define PBR_LOOP

namespace galaxy::pbr {

using uint = std::uint32_t;

struct float2 {
    float x = 0.0f, y = 0.0f;
    constexpr float2() = default;
    constexpr float2(float a, float b) : x(a), y(b) {}
};
struct uint2 {
    uint x = 0, y = 0;
    constexpr uint2() = default;
    constexpr uint2(uint a, uint b) : x(a), y(b) {}
};
struct float3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    constexpr float3() = default;
    constexpr float3(float a, float b, float c) : x(a), y(b), z(c) {}
};
struct float4 {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
    constexpr float4() = default;
    constexpr float4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
};
struct uint4 {
    uint x = 0, y = 0, z = 0, w = 0;
    constexpr uint4() = default;
    constexpr uint4(uint a, uint b, uint c, uint d) : x(a), y(b), z(c), w(d) {}
};

constexpr float2 operator+(float2 a, float2 b) { return {a.x + b.x, a.y + b.y}; }
constexpr float2 operator-(float2 a, float2 b) { return {a.x - b.x, a.y - b.y}; }
constexpr float2 operator*(float2 a, float b) { return {a.x * b, a.y * b}; }

constexpr float4 operator+(float4 a, float4 b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
constexpr float4 operator*(float4 a, float b) { return {a.x * b, a.y * b, a.z * b, a.w * b}; }

constexpr float3 operator+(float3 a, float3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr float3 operator-(float3 a, float3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr float3 operator*(float3 a, float3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
constexpr float3 operator/(float3 a, float3 b) { return {a.x / b.x, a.y / b.y, a.z / b.z}; }
constexpr float3 operator*(float3 a, float b) { return {a.x * b, a.y * b, a.z * b}; }
constexpr float3 operator*(float b, float3 a) { return a * b; }
constexpr float3 operator/(float3 a, float b) { return {a.x / b, a.y / b, a.z / b}; }

inline float min(float a, float b) { return std::min(a, b); }
inline float max(float a, float b) { return std::max(a, b); }
inline uint min(uint a, uint b) { return std::min(a, b); }
inline float3 min(float3 a, float3 b) { return {min(a.x, b.x), min(a.y, b.y), min(a.z, b.z)}; }
inline float3 max(float3 a, float3 b) { return {max(a.x, b.x), max(a.y, b.y), max(a.z, b.z)}; }
inline float saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
inline float3 saturate(float3 v) { return {saturate(v.x), saturate(v.y), saturate(v.z)}; }
inline float abs(float v) { return std::fabs(v); }
inline float sqrt(float v) { return std::sqrt(v); }
inline float exp(float v) { return std::exp(v); }
inline float cos(float v) { return std::cos(v); }
inline float sin(float v) { return std::sin(v); }
inline float acos(float v) { return std::acos(v); }
inline float log2(float v) { return std::log2(v); }
inline float exp2(float v) { return std::exp2(v); }
inline float floor(float v) { return std::floor(v); }
inline float pow(float a, float b) { return std::pow(a, b); }
inline float3 pow(float3 a, float3 b) { return {pow(a.x, b.x), pow(a.y, b.y), pow(a.z, b.z)}; }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float2 lerp(float2 a, float2 b, float t) { return a + (b - a) * t; }
inline float3 lerp(float3 a, float3 b, float t) { return a + (b - a) * t; }
inline float3 lerp(float3 a, float3 b, float3 t) { return a + (b - a) * t; }
constexpr float dot(float2 a, float2 b) { return a.x * b.x + a.y * b.y; }
constexpr float dot(float3 a, float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr float dot(float4 a, float4 b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
constexpr float3 cross(float3 a, float3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float clamp(float v, float least, float most) { return min(max(v, least), most); }
inline float asfloat(uint v) { return std::bit_cast<float>(v); }
inline uint asuint(float v) { return std::bit_cast<uint>(v); }
// A number in sixteen bits, for those from 2^-14 to 65504; less is none.
inline uint f32tof16(float v) {
    const uint w = asuint(v), e = w >> 23 & 255u;
    return (w >> 16 & 0x8000u) | (e < 113u ? 0u : (w >> 13 & 0x3FFFFu) - (112u << 10));
}
inline float f16tof32(uint h) {
    return asfloat((h & 0x8000u) << 16 | ((h & 0x7C00u) == 0u ? 0u : ((h & 0x7FFFu) + (112u << 10)) << 13));
}
constexpr float3 operator-(float3 a) { return {-a.x, -a.y, -a.z}; }
inline float3 normalize(float3 v) { return v / sqrt(dot(v, v)); }

}  // namespace galaxy::pbr
