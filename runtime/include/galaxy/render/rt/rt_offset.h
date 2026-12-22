// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Where a ray that leaves a surface starts (audit 02 4.3), the CPU's form of runtime/shaders/rt/rt_offset.hlsli, which
// the tests hold the shader to:
//  - offset_ray: Wachter and Binder 2019 (Ray Tracing Gems, ch. 6, "A Fast and Robust Method for Avoiding
//    Self-Intersection"): the hit moved along the geometric normal by a number of float steps (integer ULPs of each
//    coordinate), so the move scales with the coordinate's own exponent and holds at every distance; near the origin,
//    where ULPs vanish, a fixed small move.
//  - the side: the geometric normal turned to the side the new ray travels (reflection or transmission alike); the
//    shading normal decides shading only.
//  - terminator_lift: Hanika 2021 (Ray Tracing Gems II, ch. 4, "Hacking the Shadow Terminator"): a shadow ray's start
//    lifted off the flat facet toward the round surface its vertex normals describe, only outward and only for rays on
//    the shading normal's front side; zero where the vertex normals are the facet's (a crease: no leak across it).
//  - chiang_factor: Chiang, Li and Burley 2019 ("Taming the Shadow Terminator"): the shading normal's light faded where
//    it and the geometric normal disagree, smoothly to nothing at the geometric terminator.
//  - the THIN flag: the cooked material record's transport (pbr surface word 0 bits 30-31, Transport::Thin), never the
//    draw's cull state.

#include <bit>
#include <cmath>
#include <cstdint>

namespace galaxy::render::rt {

inline constexpr float kOffsetOrigin = 1.0f / 32.0f;
inline constexpr float kOffsetFloatScale = 1.0f / 65536.0f;
inline constexpr float kOffsetIntScale = 256.0f;

struct OffsetVec {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

[[nodiscard]] inline float offset_one(float p, float n) noexcept {
    const auto of_i = static_cast<std::int32_t>(kOffsetIntScale * n);
    const std::int32_t bits = std::bit_cast<std::int32_t>(p) + (p < 0.0f ? -of_i : of_i);
    return std::abs(p) < kOffsetOrigin ? p + kOffsetFloatScale * n : std::bit_cast<float>(bits);
}

// p moved off its surface along n (unit length: the geometric normal on the side the new ray leaves to).
[[nodiscard]] inline OffsetVec offset_ray(OffsetVec p, OffsetVec n) noexcept {
    return {offset_one(p.x, n.x), offset_one(p.y, n.y), offset_one(p.z, n.z)};
}

// The geometric normal on the side a ray of direction `dir` leaves to.
[[nodiscard]] inline OffsetVec offset_side(OffsetVec ng, OffsetVec dir) noexcept {
    const float d = ng.x * dir.x + ng.y * dir.y + ng.z * dir.z;
    return d >= 0.0f ? ng : OffsetVec{-ng.x, -ng.y, -ng.z};
}

// Hanika's lift of `p` (barycentrics b0 b1 b2 among corners a with unit vertex normals n). The result is p plus the
// barycentric blend of each corner's tangent-plane correction, each only where p lies under that corner's plane.
[[nodiscard]] inline OffsetVec terminator_lift(OffsetVec p, const OffsetVec a[3], const OffsetVec n[3], const float b[3]) noexcept {
    OffsetVec lifted = p;
    for (unsigned i = 0; i < 3u; ++i) {
        const OffsetVec to{p.x - a[i].x, p.y - a[i].y, p.z - a[i].z};
        const float under = std::fmin(0.0f, to.x * n[i].x + to.y * n[i].y + to.z * n[i].z);
        lifted.x -= b[i] * under * n[i].x;
        lifted.y -= b[i] * under * n[i].y;
        lifted.z -= b[i] * under * n[i].z;
    }
    return lifted;
}

// The part of a lift a ray takes that leaves at the cosine `facing` to the facet's normal, `away` from the eye (rt_offset.hlsli lift_toward):
// the whole along the facet and behind it, next to nothing from kLiftNone on, so what stands on a round thing's facet is met.
inline constexpr float kLiftNone = 0.25f, kLiftLeast = 2.0f, kLiftFar = 1.0f / 1024.0f;
[[nodiscard]] inline float lift_toward(float lift, float facing, float away) noexcept {
    const float least = std::fmin(lift, kLiftLeast + away * kLiftFar);
    const float x = std::fmin(std::fmax(facing / kLiftNone, 0.0f), 1.0f);
    return lift + (least - lift) * (x * x * (3.0f - 2.0f * x));
}

// Chiang et al.'s factor for light from `wi` at a point of geometric normal ng and shading normal ns (unit vectors, ns
// on ng's side): 1 where they agree, 0 where the light is behind the geometric surface.
[[nodiscard]] inline float chiang_factor(OffsetVec ng, OffsetVec ns, OffsetVec wi) noexcept {
    const float ng_wi = ng.x * wi.x + ng.y * wi.y + ng.z * wi.z;
    const float ns_wi = ns.x * wi.x + ns.y * wi.y + ns.z * wi.z;
    const float ng_ns = ng.x * ns.x + ng.y * ns.y + ng.z * ns.z;
    if (!(ng_wi > 0.0f) || !(ns_wi > 0.0f) || !(ng_ns > 0.0f)) {
        return ng_wi > 0.0f && ns_wi > 0.0f ? 1.0f : 0.0f;
    }
    const float g = std::fmin(1.0f, ng_wi / (ns_wi * ng_ns));
    return -g * g * g + g * g + g;
}

// The THIN flag from the cooked record's word 0 (bits 30-31: 1 thin).
[[nodiscard]] constexpr bool record_is_thin(std::uint32_t word0) noexcept { return (word0 >> 30u) == 1u; }

}  // namespace galaxy::render::rt
