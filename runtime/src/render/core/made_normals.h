// Normals for a mesh the game gives none: a thing it never lights (the grass on Drip Drop's island) is stored without them.
// The rays light it all the same, and with its flat triangles alone each stood out as a wedge of its own brightness.
// Header only, no device: rt_walk_tests.cpp holds it. For the tracer alone; the raster looks keep the file's bytes.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace galaxy::render::core {

// How far a face about a place may lean from their mean for the place to be round (a cosine: 33 degrees, so a hexagon's
// post is round and a box's edge, 45 from its mean, is not).
constexpr float kMadeNormalRound = 0.84f;

// `index(n)` the n-th of `index_count` corners, `positions` three floats a vertex. A normal a vertex: the mean of the faces
// that meet at its place, each by its angle there (Thuermer and Wuethrich 1998: no matter how a flat piece is cut into
// triangles), vertices at one place sharing it. {0, 0, 0}, the flat triangle to the tracer (rt_shade.hlsli rt_face), where
// a face leans past kMadeNormalRound (an edge) and where the faces cancel (a card with two sides).
template <class Index>
std::vector<std::array<float, 3>> made_normals(const std::byte* positions, std::uint32_t vertex_count, const Index& index, std::uint32_t index_count) {
    using Vec = std::array<double, 3>;
    const auto at = [&](std::uint32_t v) {
        float p[3]{};
        std::memcpy(p, positions + std::size_t{v} * 12u, sizeof(p));
        return Vec{double{p[0]}, double{p[1]}, double{p[2]}};
    };
    const auto less = [](const Vec& a, const Vec& b) { return Vec{a[0] - b[0], a[1] - b[1], a[2] - b[2]}; };
    const auto dot = [](const Vec& a, const Vec& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const auto unit = [&](const Vec& a) {
        const double n = std::sqrt(dot(a, a));
        return n > 1e-12 ? Vec{a[0] / n, a[1] / n, a[2] / n} : Vec{};
    };
    struct Face {
        Vec normal;
        double angle;
    };
    std::map<Vec, std::vector<Face>> places;
    for (std::uint32_t c = 0; c + 2u < index_count; c += 3u) {
        const std::uint32_t v[3] = {index(c), index(c + 1u), index(c + 2u)};
        if (v[0] >= vertex_count || v[1] >= vertex_count || v[2] >= vertex_count) {
            continue;
        }
        const Vec p[3] = {at(v[0]), at(v[1]), at(v[2])};
        const Vec a = less(p[1], p[0]), b = less(p[2], p[0]);
        const Vec n = unit({a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]});
        if (!(dot(n, n) > 0.5)) {
            continue;
        }
        for (unsigned k = 0; k < 3u; ++k) {
            const double turn = dot(unit(less(p[(k + 1u) % 3u], p[k])), unit(less(p[(k + 2u) % 3u], p[k])));
            places[p[k]].push_back({n, std::acos(turn < -1.0 ? -1.0 : turn > 1.0 ? 1.0 : turn)});
        }
    }
    std::map<Vec, std::array<float, 3>> made;
    for (const auto& [place, faces] : places) {
        Vec sum{};
        for (const Face& f : faces) {
            for (unsigned r = 0; r < 3u; ++r) {
                sum[r] += f.normal[r] * f.angle;
            }
        }
        const Vec mean = unit(sum);
        bool round = dot(mean, mean) > 0.5;
        for (const Face& f : faces) {
            round = round && dot(mean, f.normal) >= double{kMadeNormalRound};
        }
        if (round) {
            made.emplace(place, std::array<float, 3>{static_cast<float>(mean[0]), static_cast<float>(mean[1]), static_cast<float>(mean[2])});
        }
    }
    std::vector<std::array<float, 3>> out(vertex_count, std::array<float, 3>{});
    for (std::uint32_t v = 0; v < vertex_count; ++v) {
        if (const auto found = made.find(at(v)); found != made.end()) {
            out[v] = found->second;
        }
    }
    return out;
}

// How much of the ground at a vertex lies in one plane for the vertex to have that plane's normal.
constexpr double kLevelShare = 0.8;

// Normals for level ground whose own lean at its rims (NEBULA_MESH_LEVEL): the Terrace's lawn is flat to its edge, but its edge vertices
// have the mean of the lawn and of the trench's wall, and its triangles carry that lean hundreds of units inward as a dark wedge with a
// straight edge. Weighted by area (the face-weighted normals of modelling tools), the lawn is lit as the plane it is. `index` and
// `positions` as made_normals; `normals` gives the vertex's own, which is kept where no plane holds kLevelShare of its faces.
template <class Index, class Own>
std::vector<std::array<float, 3>> level_normals(const std::byte* positions, std::uint32_t vertex_count, const Index& index, std::uint32_t index_count, const Own& own) {
    using Vec = std::array<double, 3>;
    const auto at = [&](std::uint32_t v) {
        float p[3]{};
        std::memcpy(p, positions + std::size_t{v} * 12u, sizeof(p));
        return Vec{double{p[0]}, double{p[1]}, double{p[2]}};
    };
    const auto less = [](const Vec& a, const Vec& b) { return Vec{a[0] - b[0], a[1] - b[1], a[2] - b[2]}; };
    const auto dot = [](const Vec& a, const Vec& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    struct Face {
        Vec normal;
        double area;
    };
    // Vertices at one place with one normal are one: a mesh has them apart where a coordinate or a colour differs.
    std::map<std::array<float, 6>, std::vector<Face>> places;
    const auto key = [&](std::uint32_t v) {
        const Vec p = at(v);
        const std::array<float, 3> n = own(v);
        return std::array<float, 6>{static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2]), n[0], n[1], n[2]};
    };
    for (std::uint32_t c = 0; c + 2u < index_count; c += 3u) {
        const std::uint32_t v[3] = {index(c), index(c + 1u), index(c + 2u)};
        if (v[0] >= vertex_count || v[1] >= vertex_count || v[2] >= vertex_count) {
            continue;
        }
        const Vec p[3] = {at(v[0]), at(v[1]), at(v[2])};
        const Vec a = less(p[1], p[0]), b = less(p[2], p[0]);
        Vec n = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        const double size = std::sqrt(dot(n, n));
        if (!(size > 1e-6)) {
            continue;
        }
        double side = 0.0;  // the face looks the way its vertices do, however it is wound
        for (const std::uint32_t k : v) {
            const std::array<float, 3> m = own(k);
            side += n[0] * double{m[0]} + n[1] * double{m[1]} + n[2] * double{m[2]};
        }
        for (double& x : n) {
            x /= side < 0.0 ? -size : size;
        }
        for (const std::uint32_t k : v) {
            places[key(k)].push_back({n, 0.5 * size});
        }
    }
    std::vector<std::array<float, 3>> out(vertex_count);
    for (std::uint32_t v = 0; v < vertex_count; ++v) {
        out[v] = own(v);
        const auto found = places.find(key(v));
        if (found == places.end()) {
            continue;
        }
        const Face* largest = &found->second.front();
        double all = 0.0, level = 0.0;
        for (const Face& f : found->second) {
            all += f.area;
            largest = f.area > largest->area ? &f : largest;
        }
        for (const Face& f : found->second) {
            level += dot(f.normal, largest->normal) > 0.9998 ? f.area : 0.0;  // a degree
        }
        if (level >= kLevelShare * all) {
            out[v] = {static_cast<float>(largest->normal[0]), static_cast<float>(largest->normal[1]), static_cast<float>(largest->normal[2])};
        }
    }
    return out;
}

}  // namespace galaxy::render::core
