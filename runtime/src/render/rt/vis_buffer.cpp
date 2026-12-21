// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The visibility buffer's rules (galaxy/render/rt/vis_buffer.h).
#include "galaxy/render/rt/vis_buffer.h"

#include "render/rt/rt_scene.h"

#include <algorithm>
#include <cmath>

namespace galaxy::render::rt {

namespace {

struct V3 {
    double x, y, z;
};
V3 load(const float v[3]) noexcept { return {v[0], v[1], v[2]}; }
V3 operator-(V3 a, V3 b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator+(V3 a, V3 b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator*(V3 a, double s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
double dot(V3 a, V3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) noexcept { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
void store(V3 v, float out[3]) noexcept {
    out[0] = static_cast<float>(v.x);
    out[1] = static_cast<float>(v.y);
    out[2] = static_cast<float>(v.z);
}

}  // namespace

bool vis_unpack(VisSample sample, std::uint32_t& item, std::uint32_t& primitive) noexcept {
    item = 0u;
    primitive = kVisNoPrimitive;
    if (sample.item == 0u || sample.item > kItemsMost) {
        return false;
    }
    item = sample.item - 1u;
    primitive = sample.primitive;
    return true;
}

bool water_vis_pack(std::uint32_t slot, std::uint32_t primitive, std::uint32_t& word) noexcept {
    word = 0u;
    if (slot >= kWaterSlotsMost || primitive >= kWaterPrimitivesMost) {
        return false;
    }
    word = (slot + 1u) << kWaterPrimitiveBits | primitive;
    return true;
}

bool water_vis_unpack(std::uint32_t word, std::uint32_t& slot, std::uint32_t& primitive) noexcept {
    const std::uint32_t named = word >> kWaterPrimitiveBits;
    slot = named != 0u ? named - 1u : 0u;
    primitive = word & (kWaterPrimitivesMost - 1u);
    return named != 0u;
}

bool WaterSlots::add(std::uint32_t item, std::uint32_t& slot) {
    const auto found = std::find(items_.begin(), items_.end(), item);
    if (found != items_.end()) {
        slot = static_cast<std::uint32_t>(found - items_.begin());
        return true;
    }
    if (items_.size() >= kWaterSlotsMost) {
        ++refused_;
        slot = 0u;
        return false;
    }
    slot = static_cast<std::uint32_t>(items_.size());
    items_.push_back(item);
    return true;
}

bool WaterSlots::item_of(std::uint32_t slot, std::uint32_t& item) const noexcept {
    if (slot >= items_.size()) {
        item = 0u;
        return false;
    }
    item = items_[slot];
    return true;
}

VisLookup vis_lookup(VisSample sample, std::span<const std::uint8_t> item_has_mesh, std::uint32_t& item, std::uint32_t& primitive) noexcept {
    if (!vis_unpack(sample, item, primitive)) {
        return VisLookup::Undrawn;
    }
    if (item >= item_has_mesh.size()) {
        item = 0u;
        primitive = kVisNoPrimitive;
        return VisLookup::PastItems;
    }
    return item_has_mesh[item] != 0u ? VisLookup::Named : VisLookup::NoMesh;
}

bool vis_resolve(const VisTriangle& triangle, const VisRay& ray, VisResolved& out) noexcept {
    out = VisResolved{};
    const V3 p0 = load(triangle.p[0]), p1 = load(triangle.p[1]), p2 = load(triangle.p[2]);
    const V3 o = load(ray.origin), d = load(ray.direction), ddx = load(ray.ddx), ddy = load(ray.ddy);
    const V3 e1 = p1 - p0, e2 = p2 - p0;
    const V3 n = cross(e1, e2);
    const double nn = dot(n, n);
    const double nd = dot(n, d);
    if (!(nn > 0.0) || !std::isfinite(nn) || std::abs(nd) <= 1e-12 * std::sqrt(nn * dot(d, d))) {
        return false;
    }
    // The plane's hit: t from the plane's equation, then the point.
    const double t = dot(n, p0 - o) / nd;
    if (!(t > 0.0) || !std::isfinite(t)) {
        return false;
    }
    const V3 hit = o + d * t;
    // Barycentrics of a point of the plane, by the dual vectors: linear in the point, so their derivatives are the same
    // map applied to the point's derivatives.
    const auto bary = [&](V3 q, double& b1, double& b2) {
        b1 = dot(n, cross(q, e2)) / nn;
        b2 = dot(n, cross(e1, q)) / nn;
    };
    double b1 = 0.0, b2 = 0.0;
    bary(hit - p0, b1, b2);
    // The point's derivative along a pixel: the ray turns by ddx, and t changes so the point stays on the plane:
    // dP = t (ddx - d (n.ddx) / (n.d)).
    const V3 dpdx = (ddx - d * (dot(n, ddx) / nd)) * t;
    const V3 dpdy = (ddy - d * (dot(n, ddy) / nd)) * t;
    double db1x = 0.0, db2x = 0.0, db1y = 0.0, db2y = 0.0;
    bary(dpdx, db1x, db2x);
    bary(dpdy, db1y, db2y);
    out.t = static_cast<float>(t);
    out.b1 = static_cast<float>(b1);
    out.b2 = static_cast<float>(b2);
    out.db_dx[0] = static_cast<float>(db1x);
    out.db_dx[1] = static_cast<float>(db2x);
    out.db_dy[0] = static_cast<float>(db1y);
    out.db_dy[1] = static_cast<float>(db2y);
    store(dpdx, out.dpdx);
    store(dpdy, out.dpdy);
    for (unsigned c = 0; c < 2u; ++c) {
        const double u0 = triangle.uv[0][c], du1 = triangle.uv[1][c] - u0, du2 = triangle.uv[2][c] - u0;
        out.uv[c] = static_cast<float>(u0 + b1 * du1 + b2 * du2);
        out.duv_dx[c] = static_cast<float>(db1x * du1 + db2x * du2);
        out.duv_dy[c] = static_cast<float>(db1y * du1 + db2y * du2);
    }
    const double b0 = 1.0 - b1 - b2, tol = kVisInsideTolerance;
    out.inside = b0 >= -tol && b1 >= -tol && b2 >= -tol;
    return true;
}

bool vis_motion(const float now[4], const float before[4], std::uint32_t width, std::uint32_t height, float out[2]) noexcept {
    out[0] = out[1] = 0.0f;
    if (!(now[3] > 0.0f) || !(before[3] > 0.0f)) {
        return false;
    }
    // Clip to the target's pixels: x right, y down (clip y up).
    const double w = width, h = height;
    const double x_now = (now[0] / now[3] * 0.5 + 0.5) * w, y_now = (0.5 - now[1] / now[3] * 0.5) * h;
    const double x_then = (before[0] / before[3] * 0.5 + 0.5) * w, y_then = (0.5 - before[1] / before[3] * 0.5) * h;
    out[0] = static_cast<float>(x_now - x_then);
    out[1] = static_cast<float>(y_now - y_then);
    return std::isfinite(out[0]) && std::isfinite(out[1]);
}

}  // namespace galaxy::render::rt
