// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What every pass writes is finite: a NaN or an infinity stored once in an image that a later frame reads (the
// filters' histories, the reservoirs, the radiance cache, the denoisers' inputs) stays there and spreads to its
// neighbours frame by frame as a black box. Every store of a float the tracer writes goes through rt_finite (a value
// of any sign held inside a half float's range) or rt_radiance (light: 0 up to a pass's most), and every division,
// root, logarithm or power whose argument a scene can bring to 0 or below is guarded where it is made.
//
// The test reads the bits (an exponent of all ones is an infinity or a NaN), not isfinite: dxc compiles with fast
// math, under which the optimizer may assume no NaN and fold isnan/isfinite on an arithmetic result to a constant;
// and min/max with a NaN operand differ between back ends (DXIL's min and max return the other operand, SPIR-V's
// FMin and FMax are undefined), so a clamp alone is no test.
#ifndef NEBULA_RT_SAFE_HLSLI
#define NEBULA_RT_SAFE_HLSLI

static const float kHalfMost = 65504.0f;      // a half float's largest finite value (rgba16f, r16f, rg16f)
static const float kRadianceMost = 16384.0f;  // light stored for a later pass: a quarter of the half float's range, so
                                              // a filter's weighted sum of four neighbours stays finite

bool rt_is_finite(float x) {
    return (asuint(x) & 0x7F800000u) != 0x7F800000u;
}
bool rt_is_finite(float2 x) {
    return rt_is_finite(x.x) && rt_is_finite(x.y);
}
bool rt_is_finite(float3 x) {
    return rt_is_finite(x.x) && rt_is_finite(x.y) && rt_is_finite(x.z);
}
bool rt_is_finite(float4 x) {
    return rt_is_finite(x.x) && rt_is_finite(x.y) && rt_is_finite(x.z) && rt_is_finite(x.w);
}

// A value of any sign: 0 where it is not finite, else held to a half float's range (a store to a half float of a
// finite value over 65504 rounds to an infinity).
float rt_finite(float x) {
    return rt_is_finite(x) ? clamp(x, -kHalfMost, kHalfMost) : 0.0f;
}
float2 rt_finite(float2 x) {
    return float2(rt_finite(x.x), rt_finite(x.y));
}
float3 rt_finite(float3 x) {
    return float3(rt_finite(x.x), rt_finite(x.y), rt_finite(x.z));
}
float4 rt_finite(float4 x) {
    return float4(rt_finite(x.x), rt_finite(x.y), rt_finite(x.z), rt_finite(x.w));
}

// Light: each channel 0 where it is not finite, else held to 0..most. A channel's NaN takes only that channel.
float rt_radiance(float x, float most) {
    return rt_is_finite(x) ? clamp(x, 0.0f, most) : 0.0f;
}
float3 rt_radiance(float3 c, float most) {
    return float3(rt_radiance(c.x, most), rt_radiance(c.y, most), rt_radiance(c.z, most));
}
float3 rt_radiance(float3 c) {
    return rt_radiance(c, kRadianceMost);
}

// A direction of `v`, or `fallback` where `v` has no length (or none that is finite).
float3 rt_safe_normalize(float3 v, float3 fallback) {
    const float l2 = dot(v, v);
    return rt_is_finite(l2) && l2 > 1e-24f ? v * rsqrt(l2) : fallback;
}

// a / b where b may come to 0: 0 when b is 0 or the quotient is not finite.
float rt_safe_divide(float a, float b) {
    const float q = a / b;
    return b != 0.0f && rt_is_finite(q) ? q : 0.0f;
}

#endif
