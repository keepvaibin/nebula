// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Whether a ray comes by a box, asked before the scene is: a ray that is clear of the box all water lies in, or all particles, meets none of them,
// and is not sent for them. C++ compiles this file too (rt_reuse_tests.cpp).
#ifndef NEBULA_RT_BOX_HLSLI
#define NEBULA_RT_BOX_HLSLI

// The way of a ray within [from_t, to_t] against the box's three pairs of planes (`dir` of any length, its parts of either sign or none).
bool rt_box_met(float3 from, float3 dir, float from_t, float to_t, float3 low, float3 high) {
    const float3 along = float3(abs(dir.x) > 1e-12f ? dir.x : 1e-12f, abs(dir.y) > 1e-12f ? dir.y : 1e-12f, abs(dir.z) > 1e-12f ? dir.z : 1e-12f);
    const float3 a = (low - from) / along, b = (high - from) / along;
    const float3 in_ = min(a, b), out_by = max(a, b);
    return max(max(in_.x, in_.y), max(in_.z, from_t)) <= min(min(out_by.x, out_by.y), min(out_by.z, to_t));
}

#endif
