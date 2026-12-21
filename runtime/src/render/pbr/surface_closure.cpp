// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/surface_closure.h"

#include <cmath>
#include <cstdio>

namespace galaxy::pbr {

PbrArt closure_art(const SurfaceNumbers& n) {
    return {n.gain, n.base, n.vertex_on_map ? 1.0f : 0.0f, n.vertex_on_base ? 1.0f : 0.0f};
}

PbrSurface closure_surface(const SurfaceNumbers& n) {
    PbrSurface s;
    const float3 white(1.0f, 1.0f, 1.0f);
    s.albedo = pbr_srgb_decode(pbr_art(closure_art(n), white, white));
    s.roughness = n.roughness;
    s.metalness = n.metalness;
    s.ior = n.ior;
    s.f0 = n.f0;
    s.edge_tint = n.edge_tint;
    s.anisotropy = n.anisotropy;
    s.coat = n.coat;
    s.coat_roughness = n.coat_roughness;
    s.coat_ior = n.coat_ior;
    s.sheen = n.sheen;
    s.sheen_roughness = n.sheen_roughness;
    s.transport = static_cast<uint>(n.transport);
    s.through = n.through;
    s.thin_spread = n.thin_spread;
    s.depth = n.depth;
    s.scatter = n.scatter;
    s.film_nm = n.film_nm;
    s.emission = n.emission;
    s.fibre = n.fibre ? 1.0f : 0.0f;
    return s;
}

SurfaceClosure::SurfaceClosure(const PbrSurface& surface, float nv, float thickness, float bend, float round)
    : surface_(surface), look_(pbr_look(surface, nv, thickness, bend)) {
    const float flat = sqrt(max(1.0f - look_.nv * look_.nv, 0.0f));
    eye_ = float3(flat * std::cos(round), flat * std::sin(round), look_.nv);
}

float3 SurfaceClosure::light(float3 toward) const { return pbr_light(surface_, look_, eye_, toward); }

float3 SurfaceClosure::even(float room) const {
    const float3 one(room, room, room);
    PbrSurface dark = surface_;
    dark.emission = float3();
    return pbr_gather(dark, look_, one, one, one, one, one, float3());
}

float3 SurfaceClosure::summed(int turns) const {
    // Round the mirrored look, where the lobes are: the angle from it goes by a fourth power, so a narrow lobe has
    // as many rings as a wide one. The other half of the sphere comes with the angle past a quarter turn.
    const float3 axis(-eye_.x, -eye_.y, eye_.z);
    const float flat = sqrt(eye_.x * eye_.x + eye_.y * eye_.y);
    const float3 out = flat > 1e-6f ? float3(eye_.x / flat, eye_.y / flat, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 side(-out.y, out.x, 0.0f);
    const float3 up(eye_.z * out.x, eye_.z * out.y, flat);
    const int rings = turns / 2;
    float3 sum;
    for (int i = 0; i < rings; ++i) {
        // angle = pi u^4, its weight 4 pi u^3 sin(angle).
        const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(rings);
        const float angle = kPbrPi * u * u * u * u;
        const float weight = 4.0f * kPbrPi * u * u * u * std::sin(angle) / static_cast<float>(rings) * 2.0f * kPbrPi / static_cast<float>(turns);
        float3 ring;
        for (int j = 0; j < turns; ++j) {
            const float round = 2.0f * kPbrPi * (static_cast<float>(j) + 0.5f) / static_cast<float>(turns);
            ring = ring + light(normalize(axis * std::cos(angle) + (side * std::cos(round) + up * std::sin(round)) * std::sin(angle)));
        }
        sum = sum + ring * weight;
    }
    return sum;
}

PbrSurface whitened(const PbrSurface& surface) {
    const float3 white(1.0f, 1.0f, 1.0f);
    PbrSurface s = surface;
    s.albedo = white;
    s.edge_tint = white;
    if (s.metalness > 0.0f) {
        s.f0 = white;
    }
    if (s.transport != kPbrOpaque) {
        s.through = white;
    }
    return s;
}

std::optional<std::string> furnace_fault(const PbrSurface& surface, float floor) {
    const PbrSurface pure = whitened(surface);
    const auto most = [](float3 v) { return max(max(v.x, v.y), v.z); };
    const auto least = [](float3 v) { return min(min(v.x, v.y), v.z); };
    const float3 painted(floor, floor, floor);
    char text[128];
    for (const float nv : {0.005f, 0.02f, 0.05f, 0.1f, 0.17f, 0.25f, 0.34f, 0.5f, 0.64f, 0.77f, 0.9f, 1.0f}) {
        for (const float thickness : {0.0f, 1.0f, 12.0f, 80.0f, 800.0f}) {
            const float back = most(SurfaceClosure(surface, nv, thickness).even() + painted);
            const float3 whole = SurfaceClosure(pure, nv, thickness).even() + painted;
            if (back > 1.0001f || most(whole) > 1.0001f || least(whole) < 0.98f) {
                std::snprintf(text, sizeof text, "n.v %.3f, %.0f thick: %.4f as it is, %.4f to %.4f with nothing that absorbs", nv, thickness, back,
                              least(whole), most(whole));
                return text;
            }
        }
    }
    return std::nullopt;
}

std::optional<std::string> black_room_fault(const PbrSurface& surface) {
    for (const float nv : {0.005f, 0.17f, 0.5f, 1.0f}) {
        for (const float thickness : {0.0f, 12.0f, 800.0f}) {
            const float3 back = SurfaceClosure(surface, nv, thickness).even(0.0f);
            if (back.x != 0.0f || back.y != 0.0f || back.z != 0.0f) {
                return "n.v " + std::to_string(nv) + ": " + std::to_string(back.y) + " comes back where there is no light";
            }
        }
    }
    return std::nullopt;
}

}  // namespace galaxy::pbr
