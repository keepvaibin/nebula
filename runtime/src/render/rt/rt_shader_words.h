// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The words of HLSL the tracer's own texts use past shader_words.h's, so a test can run those texts on the processor
// (rt_reference_tests.cpp, rt_reuse_tests.cpp), and the shade core under them.
#pragma once

#include <cmath>
#include <cstdint>

#include "galaxy/render/pbr/surface_closure.h"

namespace galaxy::pbr {

struct int2 {
    int x = 0, y = 0;
};
struct int3 {
    int2 xy;
    int z = 0;
    constexpr int3(int2 a, int b) : xy(a), z(b) {}
};
inline float3& operator+=(float3& a, float3 b) { return a = a + b; }
inline float3& operator*=(float3& a, float3 b) { return a = a * b; }
inline float3& operator*=(float3& a, float b) { return a = a * b; }
inline float3& operator/=(float3& a, float b) { return a = a / b; }
inline float length(float3 a) { return sqrt(dot(a, a)); }
inline float3 reflect(float3 i, float3 n) { return i - n * (2.0f * dot(i, n)); }
inline float3 sqrt(float3 a) { return {sqrt(a.x), sqrt(a.y), sqrt(a.z)}; }
inline float3 exp(float3 a) { return {exp(a.x), exp(a.y), exp(a.z)}; }
inline float smoothstep(float a, float b, float v) {
    const float t = saturate((v - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
inline uint rt_hash(uint x) {  // rt_bindings.hlsli's
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
inline float rt_lum(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }  // rt_shade.hlsli's

#define RT_INOUT(type) type&
#define RT_OUT(type) type&
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100)  // a shader's parameter that its form no longer reads
#endif
#include "../../../shaders/rt/shade_core.hlsli"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

}  // namespace galaxy::pbr
