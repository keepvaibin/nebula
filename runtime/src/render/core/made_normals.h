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

// How much of the ground at a place lies in the mesh's level for the place to be level.
constexpr double kLevelShare = 0.8;
// Past this lean from the level a face is a wall beside the ground, no slope of it (a cosine: 60 degrees).
constexpr double kLevelWall = 0.5;

// Normals for level ground whose own lean at its rims (NEBULA_MESH_LEVEL): the Terrace's lawn is flat to its edge, but its edge vertices
// have the mean of the lawn and of the trench's wall, and its triangles carry that lean hundreds of units inward as a dark wedge with a
// straight edge. The mesh's level is the plane direction most of its area has; a place where such ground holds kLevelShare of the ground
// (walls aside) has that normal, for every vertex there: the low walls of a trench in the lawn are lit with it, no bright strip of their
// own. `index` and `positions` as made_normals; `own` gives a vertex's own normal, which every other place keeps.
template <class Index, class Own>
std::vector<std::array<float, 3>> level_normals(const std::byte* positions, std::uint32_t vertex_count, const Index& index, std::uint32_t index_count, const Own& own) {
    using Vec = std::array<double, 3>;
    using Place = std::array<float, 3>;
    const auto at = [&](std::uint32_t v) {
        Place p{};
        std::memcpy(p.data(), positions + std::size_t{v} * 12u, sizeof(p));
        return p;
    };
    const auto dot = [](const Vec& a, const Vec& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    struct Face {
        Vec normal;
        double area;
        Place places[3];
    };
    struct Plane {
        double area = 0.0, largest = 0.0;
        Vec normal{};  // its largest face's
    };
    std::vector<Face> faces;
    std::map<std::array<int, 3>, Plane> planes;  // the area that looks one way, to a hundredth
    for (std::uint32_t c = 0; c + 2u < index_count; c += 3u) {
        const std::uint32_t v[3] = {index(c), index(c + 1u), index(c + 2u)};
        if (v[0] >= vertex_count || v[1] >= vertex_count || v[2] >= vertex_count) {
            continue;
        }
        const Place p[3] = {at(v[0]), at(v[1]), at(v[2])};
        Vec a, b;
        for (unsigned r = 0; r < 3u; ++r) {
            a[r] = double{p[1][r]} - double{p[0][r]};
            b[r] = double{p[2][r]} - double{p[0][r]};
        }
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
        std::array<int, 3> way{};
        for (unsigned r = 0; r < 3u; ++r) {
            n[r] /= side < 0.0 ? -size : size;
            way[r] = static_cast<int>(std::lround(n[r] * 100.0));
        }
        faces.push_back({n, 0.5 * size, {p[0], p[1], p[2]}});
        Plane& plane = planes[way];
        plane.area += 0.5 * size;
        if (0.5 * size > plane.largest) {
            plane.largest = 0.5 * size;
            plane.normal = n;
        }
    }
    Plane most;
    for (const auto& [way, plane] : planes) {
        most = plane.area > most.area ? plane : most;
    }
    const Vec& level = most.normal;
    std::map<Place, std::array<double, 2>> ground;  // a place's level ground and its slopes, by area
    for (const Face& f : faces) {
        const double lean = dot(f.normal, level);
        if (lean > kLevelWall) {
            for (const Place& p : f.places) {
                ground[p][lean > 0.9998 ? 0u : 1u] += f.area;  // a degree
            }
        }
    }
    std::vector<std::array<float, 3>> out(vertex_count);
    for (std::uint32_t v = 0; v < vertex_count; ++v) {
        const auto found = ground.find(at(v));
        const bool flat = found != ground.end() && found->second[0] > 0.0 && found->second[0] >= kLevelShare * (found->second[0] + found->second[1]);
        out[v] = flat ? std::array<float, 3>{static_cast<float>(level[0]), static_cast<float>(level[1]), static_cast<float>(level[2])} : own(v);
    }
    return out;
}

}  // namespace galaxy::render::core
