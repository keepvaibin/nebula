// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Tests of the native water engine's core (galaxy/render/water): each acceptance test of audit 03 §8 and §11.10 that
// the core decides, with its planted fault, which the same check must refuse.
//
//   T1  Beach Bowl's rim: no vertex or triangle past r = 7316 (morphed, and moved sideways by its clearance), the disc's
//       area covered once; planted: the grid unclipped.
//   T4  The player zone: the detail within min(12, 0.2 d) of the gameplay height within 600 units, and Mario's
//       waterline within 12 units over 600 frames; planted: the cap removed.
//   T15 IceStep: no ripple energy under a live tile's footprint; planted: the mask removed.
//   T17 The waves' clock: no jump where it starts over; planted: an hourly clock.
//   T18 R1: the still pool's sky reflection looking straight down within 2%; planted: the cut on the raw weight.
//   The shaders' source guard: no paint of the game's over the water's traced way or multiplying its light (100007), the
//       exact Fresnel with total internal reflection, R1's never-zero fallback, the falls' flow and aeration, the
//       panes, the shared numbers equal; planted: sheets_a or a paint multiply back, the fallback zero, a frozen flow.
//   The optics' twins: total internal reflection past 48.6 degrees, R1 unbiased over the panes, the clear water never
//       murkier or bluer, the falls' two-phase flow and the view through them moved with it.
//
// And the parts they rest on: the shader's Stockham transform against the DFT, the packed fields against direct sums,
// the clipmap's crack-free ring joins and fixed ring-local topology (O8), the cube-sphere and the ribbon closed, the
// fall's speed and thickness, the channel inside its width, O9's gate, O10's culling and the frame plan.
#include "galaxy/render/water/water_compute.h"
#include "galaxy/render/water/water_geometry.h"
#include "galaxy/render/water/water_gpu_pass.h"
#include "galaxy/render/water/water_pak.h"
#include "galaxy/render/water/water_plan.h"
#include "galaxy/render/water/water_types.h"
#include "galaxy/render/water/water_waves.h"
#if defined(GALAXY_WATER_RT_DEVICE_TESTS)
#include "galaxy/render/rt/rt_fluid_stage.h"
#include "galaxy/render/rt/rt_water_device.h"
#include "galaxy/render/rt/rt_water_scene.h"
#include "render/rt/rt_backend_fake.h"
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <fstream>
#include <string>
#include <limits>
#include <map>
#include <numbers>
#include <random>
#include <set>
#include <span>
#include <sstream>
#include <vector>

#ifndef GALAXY_WATER_SHADER_ROOT
#error "galaxy_water_tests reads the shaders it guards: define GALAXY_WATER_SHADER_ROOT (water_sources.cmake)"
#endif

using namespace galaxy::render::water;

namespace {

std::string shader_source(const char* relative);
std::string strip_comments(const std::string& s);
std::string squash(const std::string& s);


int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kBeachBowlRadius = 7316.0f;  // OceanBowl radius 100 x scale_x 73.16 (HeavenlyBeachGalaxy l_id 1)

Boundary beach_bowl() {
    FluidBodyDesc bowl;
    bowl.kind = FluidBodyKind::Bowl;
    bowl.size = {kBeachBowlRadius, 0.0f, 0.0f};
    return Boundary::of_body(bowl);
}

ClipCount count_all(const std::array<ClipmapRing, kClipmapRings>& rings, const Boundary& b, float tolerance = 1e-3f) {
    ClipCount total;
    for (const ClipmapRing& r : rings) {
        const ClipCount c = count_outside(r, b, tolerance);
        total.vertices_outside += c.vertices_outside;
        total.triangles_outside += c.triangles_outside;
        total.area += c.area;
    }
    return total;
}

// ---------------------------------------------------------------------------------------------------------------
// T1.

void test_t1_beach_bowl_rim() {
    const Boundary bowl = beach_bowl();
    std::vector<Vec2> eyes{{0.0f, 0.0f},       {7000.0f, 1500.0f}, {kBeachBowlRadius, 0.0f}, {9000.0f, -2000.0f},
                           {-5000.0f, 5000.0f}, {7316.0f * 0.7071f, 7316.0f * 0.7071f}, {3.125f, -3.125f}};
    std::mt19937 rng(1931);
    std::uniform_real_distribution<float> where(-9500.0f, 9500.0f);
    for (int i = 0; i < 24; ++i) {
        eyes.push_back({where(rng), where(rng)});
    }
    std::uint32_t vertices = 0;
    std::uint32_t triangles = 0;
    std::size_t made = 0;
    for (const Vec2 eye : eyes) {
        const auto rings = build_clipmap(bowl, eye);
        const ClipCount c = count_all(rings, bowl);
        vertices += c.vertices_outside;
        triangles += c.triangles_outside;
        for (const ClipmapRing& r : rings) {
            for (const ClipVertex& v : r.vertices) {
                made += (v.flags & ClipVertex::kOnBoundary) != 0 ? 1u : 0u;
            }
        }
    }
    std::printf("T1: %zu eyes, %u vertices and %u triangles past r = 7316, %zu vertices made on the wall\n", eyes.size(),
                vertices, triangles, made);
    check(vertices == 0, "T1: no vertex past Beach Bowl's rim (morphed and moved by its clearance)");
    check(triangles == 0, "T1: no triangle past Beach Bowl's rim");
    check(made > 0, "T1: the clip made the wall's vertices");

    // The disc covered once: no hole at the rim (the far apron), no overlap of rings. The rings inscribe the disc, so
    // their area is never more than its (an overlap would be) and less only by the arc's segments: at most 4/3 of the
    // coarsest sagitta over the radius (the far apron's, 0.02 x its quad over 6.25), a hole far more.
    for (const Vec2 eye : {Vec2{0.0f, 0.0f}, Vec2{3000.0f, -2000.0f}, Vec2{7200.0f, 300.0f}}) {
        const double area = count_all(build_clipmap(bowl, eye), bowl).area;
        const double disc = std::numbers::pi * kBeachBowlRadius * kBeachBowlRadius;
        const double coarsest = 0.02 * ring_quad(kClipmapRings - 1) * 8.0 / kClipmapInnerQuad;   // 3 apron squares
        std::printf("T1: eye (%.0f, %.0f): area %.1f of the disc's %.1f (%.2e)\n", eye.x, eye.y, area, disc,
                    std::fabs(area - disc) / disc);
        check(area <= disc && (disc - area) / disc < 4.0 / 3.0 * coarsest / kBeachBowlRadius, "T1: the clipped rings cover the disc once");
    }

    // Planted fault: the grid unclipped. The same check refuses it.
    ClipmapOptions planted;
    planted.clip = false;
    const ClipCount bad = count_all(build_clipmap(bowl, {7000.0f, 1500.0f}, planted), bowl);
    std::printf("T1 planted (unclipped grid): %u vertices and %u triangles past the rim\n", bad.vertices_outside,
                bad.triangles_outside);
    check(bad.vertices_outside > 0 && bad.triangles_outside > 0, "T1 planted: an unclipped grid is refused");

    // The box and the shoreline clip alike.
    FluidBodyDesc cube;
    cube.kind = FluidBodyKind::AreaBox;
    cube.size = {500.0f, 1000.0f, 1500.0f};
    const Boundary box = Boundary::of_body(cube);
    const ClipCount cb = count_all(build_clipmap(box, {120.0f, -40.0f}), box);
    check(cb.vertices_outside == 0 && cb.triangles_outside == 0, "T1: a WaterCube's box clip leaves nothing outside");
    check(std::fabs(cb.area - 1000.0 * 3000.0) < 1e-3 * 3e6, "T1: the box's area covered once");

    DepthField field;
    field.width = 64;
    field.height = 64;
    field.texel = 25.0f;
    field.origin = {-800.0f, -800.0f};
    field.fine.resize(64 * 64);
    for (std::uint32_t y = 0; y < 64; ++y) {
        for (std::uint32_t x = 0; x < 64; ++x) {
            // A beach: 100 deep at x = -800 rising to dry land at x = 0 and beyond.
            const float cx = field.origin.x + (static_cast<float>(x) + 0.5f) * field.texel;
            const float depth = std::max(0.0f, -cx * 0.125f);
            field.fine[y * 64 + x] = static_cast<std::uint16_t>(std::lround(depth / DepthField::kQuarter));
        }
    }
    Boundary shore = box;
    shore.box_min = {-800.0f, -800.0f};
    shore.box_max = {800.0f, 800.0f};
    shore.shore = &field;
    shore.prepare();
    const auto shore_rings = build_clipmap(shore, {-100.0f, 0.0f});
    const ClipCount cs = count_all(shore_rings, shore);
    std::uint32_t dry = 0;
    for (const ClipmapRing& r : shore_rings) {
        for (const ClipVertex& v : r.vertices) {
            const Vec2 p = morphed_position(r, v, 0.0f);
            dry += depth_at(field, p) < Boundary::kShoreMinDepth - 1e-2f ? 1u : 0u;
        }
    }
    std::printf("T1 shoreline: %u outside, %u vertices on dry land, area %.0f\n", cs.vertices_outside, dry, cs.area);
    check(cs.vertices_outside == 0 && cs.triangles_outside == 0 && dry == 0, "T1: the surface ends at the shoreline");
    check(cs.area > 0.9 * 1600.0 * 790.0 && cs.area < 1.1 * 1600.0 * 800.0, "T1: the wet half is covered");
}

// O8: within a snap cell nothing changes (the TLAS transform moves the ring); the ring joins crack-free.
void test_clipmap_rings() {
    FluidBodyDesc open_sea;
    open_sea.kind = FluidBodyKind::Bowl;
    open_sea.size = {1.0e6f, 0.0f, 0.0f};
    const Boundary sea = Boundary::of_body(open_sea);
    const auto a = build_clipmap(sea, {1.0f, 1.0f});
    const auto b = build_clipmap(sea, {11.0f, 12.0f});  // inside ring 0's 12.5-unit cell
    bool same = true;
    for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
        same = same && a[r].centre.x == b[r].centre.x && a[r].centre.y == b[r].centre.y &&
               a[r].indices == b[r].indices && a[r].vertices.size() == b[r].vertices.size();
        for (std::size_t i = 0; same && i < a[r].vertices.size(); ++i) {
            same = a[r].vertices[i].local.x == b[r].vertices[i].local.x && a[r].vertices[i].local.y == b[r].vertices[i].local.y;
        }
    }
    check(same, "O8: within a snap cell the rings' vertices and topology are unchanged");
    // A ring the eye's move leaves alone is the one built anew there; one it moves is told (a body with a wall: a ring differs by
    // its place in it).
    {
        FluidBodyDesc walled;
        walled.kind = FluidBodyKind::AreaCylinder;
        walled.size = {1800.0f, 100.0f, 0.0f};
        const Boundary disc = Boundary::of_body(walled);
        const auto alike = [](const ClipmapRing& x, const ClipmapRing& y) {
            return x.centre.x == y.centre.x && x.centre.y == y.centre.y && x.indices == y.indices && x.vertices.size() == y.vertices.size() &&
                   std::memcmp(x.vertices.data(), y.vertices.data(), x.vertices.size() * sizeof(ClipVertex)) == 0;
        };
        std::uint32_t wrong = 0, kept = 0, told = 0;
        Vec2 was{300.0f, -200.0f};
        auto before = build_clipmap(disc, was);
        for (int step = 1; step <= 24; ++step) {
            const Vec2 now{was.x + 9.0f, was.y + 4.0f * static_cast<float>(step % 3)};
            const auto after = build_clipmap(disc, now);
            for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
                const bool moved = clipmap_ring_moved(r, was, now);
                wrong += !moved && !alike(before[r], after[r]) ? 1u : 0u;
                wrong += alike(build_clipmap_ring(disc, now, r), after[r]) ? 0u : 1u;
                ++(moved ? told : kept);
            }
            was = now;
            before = after;
        }
        check(wrong == 0u && kept > told && told > 24u, "clipmap: a ring the eye's move leaves alone is the same one, and most are left alone");
        // The hole alone moved: ring 1 stands, ring 0 crossed its cell.
        check(clipmap_ring_moved(1u, {1.0f, 1.0f}, {13.0f, 1.0f}) && ring_centre(1u, {1.0f, 1.0f}).x == ring_centre(1u, {13.0f, 1.0f}).x &&
                  !clipmap_ring_moved(2u, {1.0f, 1.0f}, {13.0f, 1.0f}),
              "clipmap: a ring changes with its hole, the ones past it do not");
    }
    const auto c = build_clipmap(sea, {13.0f, 1.0f});
    check(c[0].centre.x - a[0].centre.x == 12.5f, "O8: ring 0 snaps by twice its quad");
    // Every ring's outer-edge vertex, fully morphed, is a vertex of the next ring: no T-junction cracks.
    std::uint32_t unmatched = 0;
    for (std::uint32_t r = 0; r + 1 < kClipmapRings; ++r) {
        std::set<std::pair<float, float>> next;
        for (const ClipVertex& v : a[r + 1].vertices) {
            const Vec2 p = morphed_position(a[r + 1], v, 0.0f);
            next.insert({p.x, p.y});
        }
        for (const ClipVertex& v : a[r].vertices) {
            if ((v.flags & ClipVertex::kOuterEdge) == 0) {
                continue;
            }
            check(morph_factor(a[r], v, {1.0f, 1.0f}) == 1.0f, "clipmap: an outer-edge vertex is fully morphed");
            const Vec2 p = morphed_position(a[r], v, 1.0f);
            unmatched += next.count({p.x, p.y}) == 0 ? 1u : 0u;
        }
    }
    check(unmatched == 0, "clipmap: the rings meet without cracks");
    // The quads: ring 0 6.25 units, each ring twice the last, 64 across.
    check(ring_quad(0) == 6.25f && ring_quad(5) == 200.0f, "clipmap: 6 rings from 6.25 units");
    check(a[0].indices.size() == 64u * 64u * 6u, "clipmap: ring 0 is 64 x 64 quads");
    check(a[1].indices.size() == (64u * 64u - 32u * 32u) * 6u, "clipmap: ring 1 is its square less ring 0's");
}

// The far apron meets ring 5 and each coarser square without a crack: in the last ring's mesh every edge used by one
// triangle lies on the boundary's wall or on ring 5's hole (ring 4's square). A T-junction leaves a coarse edge open.
std::uint32_t open_apron_edges(const std::array<ClipmapRing, kClipmapRings>& rings) {
    const ClipmapRing& last = rings[kClipmapRings - 1];
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> uses;
    for (std::size_t t = 0; t < last.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = last.indices[t + static_cast<std::size_t>(k)];
            const std::uint32_t b = last.indices[t + static_cast<std::size_t>((k + 1) % 3)];
            ++uses[{std::min(a, b), std::max(a, b)}];
        }
    }
    const ClipmapRing& inner = rings[kClipmapRings - 2];
    const float reach = ring_quad(kClipmapRings - 2) * static_cast<float>(kClipmapQuads / 2);
    const Vec2 hole_lo{inner.centre.x - last.centre.x - reach, inner.centre.y - last.centre.y - reach};
    const Vec2 hole_hi{inner.centre.x - last.centre.x + reach, inner.centre.y - last.centre.y + reach};
    const auto on_hole = [&](Vec2 p) {
        const bool in_x = p.x >= hole_lo.x - 1e-3f && p.x <= hole_hi.x + 1e-3f;
        const bool in_y = p.y >= hole_lo.y - 1e-3f && p.y <= hole_hi.y + 1e-3f;
        return (in_x && in_y) && (std::fabs(p.x - hole_lo.x) < 1e-3f || std::fabs(p.x - hole_hi.x) < 1e-3f ||
                                  std::fabs(p.y - hole_lo.y) < 1e-3f || std::fabs(p.y - hole_hi.y) < 1e-3f);
    };
    std::uint32_t open = 0;
    for (const auto& [edge, count] : uses) {
        if (count != 1) {
            continue;
        }
        const ClipVertex& a = last.vertices[edge.first];
        const ClipVertex& b = last.vertices[edge.second];
        const bool wall = (a.flags & ClipVertex::kOnBoundary) != 0 && (b.flags & ClipVertex::kOnBoundary) != 0;
        const bool hole_edge = on_hole(a.local) && on_hole(b.local) &&
                               (std::fabs(a.local.x - b.local.x) < 1e-3f || std::fabs(a.local.y - b.local.y) < 1e-3f);
        open += (wall || hole_edge) ? 0u : 1u;
    }
    return open;
}

void test_far_apron() {
    FluidBodyDesc open_sea;
    open_sea.kind = FluidBodyKind::Bowl;
    open_sea.size = {1.0e6f, 0.0f, 0.0f};
    const Boundary sea = Boundary::of_body(open_sea);
    const Boundary bowl = beach_bowl();
    std::uint32_t open = 0;
    std::size_t triangles = 0;
    for (const auto& [b, eye] : {std::pair<const Boundary*, Vec2>{&bowl, {7000.0f, 1500.0f}},
                                 {&bowl, {0.0f, 0.0f}}, {&sea, {1.0f, 1.0f}}, {&sea, {-250000.0f, 31337.0f}}}) {
        const auto rings = build_clipmap(*b, eye);
        open += open_apron_edges(rings);
        triangles += rings[kClipmapRings - 1].indices.size() / 3;
        // Within float resolution at the body's size: 4 steps of a float at its radius (1e-3 at Beach Bowl's 7316,
        // 0.48 units at 1e6), the vertices being floats.
        const float tolerance = std::max(1e-3f, 4.0f * std::numeric_limits<float>::epsilon() * b->disc_radius);
        const ClipCount c = count_all(rings, *b, tolerance);
        std::printf("apron: eye (%.0f, %.0f): %u vertices, %u triangles outside by more than %.4f\n", eye.x, eye.y,
                    c.vertices_outside, c.triangles_outside, tolerance);
        check(c.vertices_outside == 0 && c.triangles_outside == 0, "apron: nothing outside the body");
    }
    const double sea_area = count_all(build_clipmap(sea, {1.0f, 1.0f}), sea).area;
    const double sea_disc = std::numbers::pi * 1.0e12;
    std::printf("apron: %u open edges off the wall and the hole; %zu triangles in the last rings; the 1e6 sea covered to %.2e\n",
                open, triangles, std::fabs(sea_area - sea_disc) / sea_disc);
    check(open == 0, "apron: the coarser squares meet without cracks");
    check(triangles < 4u * 60000u, "apron: a body of any size costs log2(extent) squares");
    check(std::fabs(sea_area - sea_disc) / sea_disc < 1e-4, "apron: the 1e6-unit sea covered once");
    ClipmapOptions planted;
    planted.apron_fans = false;
    const std::uint32_t bad = open_apron_edges(build_clipmap(sea, {1.0f, 1.0f}, planted));
    std::printf("apron planted (no fans): %u open edges\n", bad);
    check(bad > 0, "apron planted: T-junctions along the hole are refused");
}

// ---------------------------------------------------------------------------------------------------------------
// T4.

// The cap as the shader applies it, or (planted) not at all.
Vec3 detail_at(Vec3 fft, float ripple, float anchor, float depth, float slope, bool planted) {
    if (planted) {
        return {fft.x, fft.y + ripple, fft.z};
    }
    return capped_detail(fft, ripple, detail_cap(anchor, depth), slope);
}

// Mario's waterline over 600 frames of swim and idle in Beach Bowl: the visual surface (gameplay height + capped
// detail, as ring 0's mesh carries it) at his position against WaterInfo's height (the gameplay function alone).
float waterline_error(bool planted) {
    float worst = 0.0f;
    float phase_x = 0.0f;
    float phase_z = 0.0f;
    std::mt19937 rng(83);
    std::uniform_real_distribution<float> ph(0.0f, 2.0f * kPi);
    // A full-strength detail field: 12 random sines, 80 units of total vertical amplitude, choppy.
    struct Wave {
        Vec2 k;
        float a, phase;
    };
    std::vector<Wave> waves;
    for (int i = 0; i < 12; ++i) {
        const float ang = ph(rng);
        const float len = 40.0f + 30.0f * static_cast<float>(i);
        waves.push_back({{std::cos(ang) * 2.0f * kPi / len, std::sin(ang) * 2.0f * kPi / len}, 80.0f / 12.0f, ph(rng)});
    }
    for (int frame = 0; frame < 600; ++frame) {
        const float t = static_cast<float>(frame) / 60.0f;
        // Swims a circle for 7 s, then idles.
        const Vec2 mario = frame < 420 ? Vec2{1200.0f * std::cos(0.3f * t), 1200.0f * std::sin(0.3f * t)}
                                       : Vec2{1200.0f * std::cos(0.3f * 7.0f), 1200.0f * std::sin(0.3f * 7.0f)};
        const float truth = bowl_height(phase_x, phase_z, mario.x, mario.y);
        // Ring 0's vertices around him (6.25 units), displaced.
        const float s = ring_quad(0);
        const int n = 12;
        std::vector<Vec3> grid;
        for (int j = -n; j <= n; ++j) {
            for (int i = -n; i <= n; ++i) {
                const Vec2 p{std::floor(mario.x / s) * s + static_cast<float>(i) * s,
                             std::floor(mario.y / s) * s + static_cast<float>(j) * s};
                Vec3 fft{};
                for (const Wave& w : waves) {
                    const float arg = dot(w.k, p) - dispersion(length(w.k)) * t + w.phase;
                    const Vec2 dir = w.k * (1.0f / length(w.k));
                    fft.x += -0.8f * w.a * dir.x * std::sin(arg);
                    fft.y += w.a * std::cos(arg);
                    fft.z += -0.8f * w.a * dir.y * std::sin(arg);
                }
                const float ripple = 18.0f * std::sin(0.05f * length(p - mario) - 8.0f * t);
                const float anchor = length(p - mario);
                const float cap = detail_cap(anchor, 3000.0f);
                const Vec3 d = detail_at(fft, ripple, anchor, 3000.0f,
                                         bowl_slope_bound(phase_x, phase_z, p.x, p.y, std::max(cap, 0.0f)), planted);
                grid.push_back({p.x + d.x, bowl_height(phase_x, phase_z, p.x, p.y) + d.y, p.y + d.z});
            }
        }
        // The displaced triangle over his position.
        const int w = 2 * n + 1;
        bool found = false;
        for (int j = 0; j + 1 < w && !found; ++j) {
            for (int i = 0; i + 1 < w && !found; ++i) {
                const Vec3 q[4] = {grid[j * w + i], grid[j * w + i + 1], grid[(j + 1) * w + i + 1], grid[(j + 1) * w + i]};
                for (const auto& tri : {std::array<int, 3>{0, 1, 2}, std::array<int, 3>{0, 2, 3}}) {
                    const Vec3 a = q[tri[0]];
                    const Vec3 b = q[tri[1]];
                    const Vec3 c = q[tri[2]];
                    const Vec2 v0{b.x - a.x, b.z - a.z};
                    const Vec2 v1{c.x - a.x, c.z - a.z};
                    const Vec2 v2{mario.x - a.x, mario.y - a.z};
                    const float den = cross(v0, v1);
                    if (den == 0.0f) {
                        continue;
                    }
                    const float u = cross(v2, v1) / den;
                    const float v = cross(v0, v2) / den;
                    if (u >= -1e-5f && v >= -1e-5f && u + v <= 1.0f + 1e-5f) {
                        const float y = a.y + (b.y - a.y) * u + (c.y - a.y) * v;
                        worst = std::max(worst, std::fabs(y - truth));
                        found = true;
                        break;
                    }
                }
            }
        }
        if (!found) {
            worst = std::max(worst, 1.0e9f);  // the mesh folded past him: as bad as it gets
        }
        phase_x += -0.04f;  // OceanBowl.cpp sWaveSpeed0/1, per game step
        phase_z += -0.04f;
    }
    return worst;
}

void test_t4_player_zone_cap() {
    std::mt19937 rng(397);
    std::uniform_real_distribution<float> big(-80.0f, 80.0f);
    std::uniform_real_distribution<float> side(-60.0f, 60.0f);
    std::uniform_real_distribution<float> rip(-25.0f, 25.0f);
    std::uniform_real_distribution<float> pos(-7000.0f, 7000.0f);
    float worst_excess = -1.0e9f;
    std::uint32_t samples = 0;
    std::uint32_t planted_over = 0;
    for (float anchor : {0.0f, 50.0f, 300.0f, 599.0f, 600.0f}) {
        for (float depth : {0.0f, 5.0f, 30.0f, 60.0f, 100.0f, 1000.0f}) {
            for (int i = 0; i < 400; ++i) {
                const Vec3 fft{side(rng), big(rng), side(rng)};
                const float ripple = rip(rng);
                const float limit = std::min(12.0f, 0.2f * depth);
                const float slope = bowl_slope_bound(0.3f, -1.1f, pos(rng), pos(rng), limit);
                const Vec3 d = detail_at(fft, ripple, anchor, depth, slope, false);
                const float error = std::fabs(d.y) + slope * std::sqrt(d.x * d.x + d.z * d.z);
                worst_excess = std::max(worst_excess, std::max(std::fabs(d.y), error) - limit);
                ++samples;
                const Vec3 p = detail_at(fft, ripple, anchor, depth, slope, true);
                planted_over += std::fabs(p.y) > limit + 1e-4f ? 1u : 0u;
            }
        }
    }
    std::printf("T4: %u samples within 600 units, the worst over min(12, 0.2 d): %.6f; planted: %u over\n", samples,
                worst_excess, planted_over);
    check(worst_excess <= 1e-4f, "T4: the detail within min(12, 0.2 d) within 600 units");
    check(planted_over > 0, "T4 planted: the uncapped detail is refused");
    // Beyond the zone the cap fades out to the full spectrum, never dropping.
    float last = 0.0f;
    bool monotone = true;
    for (float a = 600.0f; a < 1199.0f; a += 25.0f) {
        const float c = detail_cap(a, 100.0f);
        monotone = monotone && c >= last;
        last = c;
    }
    check(monotone, "T4: the cap rises with distance past the zone");
    check(detail_cap(1200.0f, 100.0f) < 0.0f, "T4: the full spectrum past 1200 units");
    const Vec3 open = capped_detail({30.0f, 70.0f, -20.0f}, 5.0f, detail_cap(1500.0f, 100.0f), 0.2f);
    check(open.y == 75.0f && open.x == 30.0f, "T4: no cap far from Mario and the floaters");

    const float error = waterline_error(false);
    const float planted = waterline_error(true);
    std::printf("T4: Mario's waterline over 600 frames: worst %.3f units (planted, no cap: %.3f)\n", error, planted);
    check(error <= 12.0f, "T4: the visual waterline within 12 units of WaterInfo's over 600 frames");
    check(planted > 12.0f, "T4 planted: the waterline without the cap is refused");
}

// ---------------------------------------------------------------------------------------------------------------
// T15.

float ice_step_energy(bool planted) {
    RippleGrid grid(128, kRippleTexel, {-256.0f, -256.0f});
    IceStepMask tiles;
    tiles.count = 2;
    tiles.tiles[0] = {{60.0f, 0.0f, 20.0f}, 90.0f};
    tiles.tiles[1] = {{-100.0f, 0.0f, -80.0f}, 90.0f};
    if (!planted) {
        rasterize_ice_mask(grid, tiles);
    }
    const float dt = 1.0f / (kGameStepRate * static_cast<float>(kRippleSubsteps));
    float worst = 0.0f;
    for (int step = 0; step < 240; ++step) {
        std::vector<RippleInjector> splashes;
        // Mario's strokes beside the tiles, a big splash farther out, a dive through a tile's edge.
        splashes.push_back({{170.0f, 0.0f, 20.0f + 30.0f * std::sin(0.2f * static_cast<float>(step))}, 24.0f, 6.0f});
        if (step % 40 == 0) {
            splashes.push_back({{-150.0f, 0.0f, 120.0f}, 40.0f, 20.0f});
            splashes.push_back({{60.0f, 0.0f, 100.0f}, 50.0f, 15.0f});
        }
        inject_ripples(grid, splashes);
        for (std::uint32_t s = 0; s < kRippleSubsteps; ++s) {
            ripple_substep(grid, dt, !planted);
        }
        worst = std::max(worst, grid.energy_under(tiles));
    }
    return worst;
}

void test_t15_ice_step_mask() {
    const float masked = ice_step_energy(false);
    const float planted = ice_step_energy(true);
    std::printf("T15: ripple energy under the tiles over 240 steps: %g (planted, no mask: %g)\n", masked, planted);
    check(masked == 0.0f, "T15: no ripple energy under a live IceStep's footprint");
    check(planted > 1e-3f, "T15 planted: the unmasked simulation is refused");
    // Both grids inside the wave equation's stability limit.
    const float ripple = ripple_courant(kRippleTexel, 1.0f / (kGameStepRate * 2.0f));
    const float wake = ripple_courant(kWakeTexel, 2.0f / kGameStepRate);
    std::printf("T15: Courant numbers: ripple %.3f, wake %.3f (limit %.3f)\n", ripple, wake, 1.0f / std::sqrt(2.0f));
    check(ripple < 1.0f / std::sqrt(2.0f) && wake < 1.0f / std::sqrt(2.0f), "O4: both grids stable");
    // Left alone the field decays and never grows.
    RippleGrid g(64, kRippleTexel, {0.0f, 0.0f});
    inject_ripples(g, {{{128.0f, 0.0f, 128.0f}, 30.0f, 20.0f}});
    const float start = g.total_energy();
    for (int i = 0; i < 2000; ++i) {
        ripple_substep(g, 1.0f / 120.0f);
    }
    check(g.total_energy() < 0.05f * start, "O4: the ripples die down");
}

// ---------------------------------------------------------------------------------------------------------------
// T17.

// The sea at the waves' own clock: no jump where the clock starts over, whole turns, and every frame its own time.
void test_t17_wave_clock() {
    check(wave_clock(kWaveLoopSeconds * 14.0 + 1.5) == 1.5f && wave_clock(-1.0) == static_cast<float>(kWaveLoopSeconds - 1.0), "T17: the clock held in the loop");
    float worst = 0.0f, moved = 0.0f, plain = 0.0f;
    for (const float tile : WaveSpectrum::kTiles) {
        for (int n = 1; n <= 128; n += 3) {
            const float k = 2.0f * 3.14159265f * static_cast<float>(n) / tile;
            const auto turned = [](float a, float b) { return std::fabs(std::remainder(a - b, 2.0f * 3.14159265f)); };
            // A 240th of a second over the loop's end against the same step in the middle of it.
            const double step = 1.0 / 240.0, end = kWaveLoopSeconds;
            const float over = turned(wave_phase(k, wave_clock(end + 0.5 * step)), wave_phase(k, wave_clock(end - 0.5 * step)));
            const float within = turned(wave_phase(k, wave_clock(100.0 + 0.5 * step)), wave_phase(k, wave_clock(100.0 - 0.5 * step)));
            worst = std::max(worst, std::fabs(over - within));
            moved = std::max(moved, std::fabs(wave_turns(k) * 2.0f * 3.14159265f / static_cast<float>(kWaveLoopSeconds) / dispersion(k) - 1.0f));
            // Planted: the old clock, started over every hour under waves of no whole turns.
            plain = std::max(plain, turned(dispersion(k) * static_cast<float>(3600.0 - 0.5 * step), dispersion(k) * static_cast<float>(0.5 * step)));
        }
    }
    std::printf("T17: the loop's end against a step within it %.4f rad, a wave's frequency moved by %.2f %%; planted hourly clock %.2f rad\n", worst, 100.0f * moved, plain);
    check(worst < 0.01f, "T17: the sea does not jump where its clock starts over");
    check(moved < 0.008f, "T17: no wave's frequency moved by a hundredth");
    check(plain > 1.0f, "T17 planted: an hourly clock jumps");
}

// ---------------------------------------------------------------------------------------------------------------
// T18.

void test_t18_r1_cut() {
    const float f0 = fresnel_dielectric(1.0f, 1.0f, kWaterIor);
    check(std::fabs(f0 - 0.02037f) < 1e-4f, "R1: Fresnel at normal incidence is 2% for water");
    check(fresnel_dielectric(std::cos(50.0f * kPi / 180.0f), kWaterIor, 1.0f) == 1.0f,
          "R1: total internal reflection past 48.6 degrees from below");
    check(fresnel_dielectric(0.0f, 1.0f, kWaterIor) > 0.999f, "R1: grazing reflection is total");

    // A still pool looking straight down: a bright sky over a dark bed 300 units down.
    InterfacePaths still;
    still.fresnel = f0;
    still.transmittance = std::exp(-2.0f * 300.0f * 0.0045f / 100.0f);
    still.reflect_prefiltered = 8.0f;   // the sky cube along the mirror lobe
    still.refract_estimate = 0.05f;     // the bed's running estimate
    // A still surface's traced mirror ray sees the sky the prefiltered cube holds; the bed what it holds.
    const float reference = shade_paths(still, {true, true, 0.0f, 0.0f}, 8.0f, 0.05f);
    const float kept = shade_paths(still, decide_paths(still), 8.0f, 0.05f);
    const float raw = shade_paths(still, decide_paths_raw_weight(still), 8.0f, 0.05f);
    std::printf("T18: still pool straight down: reference %.4f, R1 %.4f (%.2f%%), raw-weight cut %.4f (%.1f%%)\n",
                reference, kept, 100.0f * std::fabs(kept - reference) / reference, raw,
                100.0f * std::fabs(raw - reference) / reference);
    check(std::fabs(kept - reference) <= 0.02f * reference, "T18: the sky's reflection kept within 2%");
    check(std::fabs(raw - reference) > 0.02f * reference, "T18 planted: the raw-weight cut is refused");

    // Where the expected contribution is below the cut, the path is not traced but takes its prefiltered value.
    InterfacePaths night = still;
    night.reflect_prefiltered = 0.01f;
    night.refract_estimate = 2.0f;
    const PathDecision d = decide_paths(night);
    check(!d.trace_reflection && d.trace_refraction, "R1: a path under 5% of the expected light is not traced");
    const float ref_night = shade_paths(night, {true, true, 0.0f, 0.0f}, 0.01f, 2.0f);
    const float cut_night = shade_paths(night, d, 0.01f, 2.0f);
    check(cut_night > 0.0f && std::fabs(cut_night - ref_night) <= 0.02f * ref_night,
          "R1: the cut path takes its prefiltered value, never zero");
    check(d.reflection_fallback == 0.01f, "R1: the fallback is the lobe's prefiltered radiance");
}

// ---------------------------------------------------------------------------------------------------------------
// The FFT and the spectrum.

void test_fft() {
    std::mt19937 rng(256);
    std::normal_distribution<float> g(0.0f, 1.0f);
    std::array<std::complex<float>, 256> data{};
    for (auto& v : data) {
        v = {g(rng), g(rng)};
    }
    std::array<std::complex<double>, 256> naive{};
    for (int x = 0; x < 256; ++x) {
        std::complex<double> s{};
        for (int k = 0; k < 256; ++k) {
            const double a = 2.0 * std::numbers::pi * k * x / 256.0;
            s += std::complex<double>(data[static_cast<std::size_t>(k)]) * std::complex<double>(std::cos(a), std::sin(a));
        }
        naive[static_cast<std::size_t>(x)] = s;
    }
    stockham_radix4_inverse_256(data);
    double worst = 0.0;
    for (int x = 0; x < 256; ++x) {
        worst = std::max(worst, std::abs(std::complex<double>(data[static_cast<std::size_t>(x)]) - naive[static_cast<std::size_t>(x)]));
    }
    std::printf("FFT: Stockham radix-4 against the DFT: worst %.2e (of values ~16)\n", worst);
    check(worst < 2e-3, "O2: the shader's Stockham radix-4 transform is the inverse DFT");

    // The spectrum and the packed fields.
    WaveSpectrum spectrum;
    const auto bands = cascade_bands();
    check(bands[0].k_max == bands[1].k_min && bands[1].k_max == bands[2].k_min, "O2: the cascades' bands meet");
    std::array<std::vector<std::complex<float>>, 3> h0;
    std::array<CascadeConstants, 3> constants;
    for (std::uint32_t c = 0; c < 3; ++c) {
        h0[c] = initial_spectrum(spectrum, c, 7);
        constants[c] = cascade_constants(h0[c], c);
        std::printf("FFT: cascade %u (%.0f units): Hs %.2f, k mean %.4f, slope rms %.4f, LEAN variance mip 1..8 %.2e..%.2e\n",
                    c, constants[c].tile, constants[c].significant_height, constants[c].k_mean, constants[c].slope_rms,
                    constants[c].filtered_slope_variance[1], constants[c].filtered_slope_variance[8]);
        bool rising = true;
        for (std::size_t l = 1; l < 9; ++l) {
            rising = rising && constants[c].filtered_slope_variance[l] >= constants[c].filtered_slope_variance[l - 1];
        }
        check(rising, "LEAN: each mip filters out at least the slope variance of the one before");
        check(constants[c].significant_height > 0.0f, "the spectrum has energy in each cascade");
    }
    check(initial_spectrum(spectrum, 1, 7) == h0[1], "h~0 is the same from the same seed");

    // The sea stands as high as its wind's spectrum says: four times the root of its integral over the cascades' bands, each
    // wave's height by its shape (wave_shape), which the mean of eight seeds' squares comes to within 5 %. (By the amplitude of
    // twice the energy it stood 1.41 times as high.)
    {
        double energy = 0.0, made = 0.0;
        constexpr int kSteps = 20000;
        const double lo = dispersion(bands[0].k_min), hi = dispersion(bands[2].k_max);
        for (int i = 0; i < kSteps; ++i) {
            const double w = lo + (hi - lo) * (i + 0.5) / kSteps;
            const double shape = wave_shape(static_cast<float>(w * w / kGravity));
            energy += double{jonswap(spectrum, static_cast<float>(w))} * shape * shape * (hi - lo) / kSteps;
        }
        for (std::uint32_t seed = 1; seed <= 8u; ++seed) {
            for (std::uint32_t c = 0; c < 3u; ++c) {
                const double hs = double{cascade_constants(initial_spectrum(spectrum, c, seed), c).significant_height} / 4.0;
                made += hs * hs / 8.0;
            }
        }
        const double ratio = std::sqrt(made / energy);
        std::printf("FFT: the sea stands %.2f high, its wind's spectrum %.2f (%.3f)\n", 4.0 * std::sqrt(made), 4.0 * std::sqrt(energy), ratio);
        check(std::fabs(ratio - 1.0) < 0.05, "the sea's height is its wind's");
    }
    // The normal the light takes (water_common.hlsli sea_drawn_together: the slope over the shift's Jacobian) is the displaced
    // surface's own, at the share of the sea a calm body takes and at the whole; by the still normal it is many times off.
    {
        const std::string common = squash(strip_comments(shader_source("water/water_common.hlsli")));
        check(common.find("returnslope/clamp(jacobian,0.4f,2.5f);") != std::string::npos, "the shaders' drawn slope is the one checked here");
        const float wide = WaveSpectrum::kTiles[0];
        const CascadeField sea = evaluate_cascade(h0[0], wide, 1.3f, 0.8f);
        for (const auto& [share, limit] : {std::pair{0.45, 0.6}, std::pair{1.0, 2.0}}) {
            double off = 0.0, still = 0.0;
            const double step = double{wide} / 256.0;
            for (int z = 0; z < 256; z += 5) {
                for (int x = 0; x < 256; x += 5) {
                    const auto at = [&](int i, int k) {
                        const auto& d = sea.displacement[static_cast<std::size_t>((k & 255) * 256 + (i & 255))];
                        return std::array<double, 3>{i * step + share * d[0], share * d[1], k * step + share * d[2]};
                    };
                    const auto e = at(x + 1, z), w = at(x - 1, z), s = at(x, z + 1), n = at(x, z - 1);
                    const double ax = e[0] - w[0], ay = e[1] - w[1], az = e[2] - w[2], bx = s[0] - n[0], by = s[1] - n[1], bz = s[2] - n[2];
                    const double nx = by * az - bz * ay, ny = bz * ax - bx * az, nz = bx * ay - by * ax;
                    const std::size_t p = static_cast<std::size_t>(z * 256 + x);
                    const double jacobian = std::clamp(1.0 + share * (double{sea.displacement[p][3]} - 1.0), 0.4, 2.5);
                    const double gx = -share * sea.slopes[p][0] / jacobian, gz = -share * sea.slopes[p][1] / jacobian;
                    const double length_n = std::sqrt(nx * nx + ny * ny + nz * nz);
                    const auto degrees = [](double c) { return std::acos(std::clamp(c, -1.0, 1.0)) * 180.0 / std::numbers::pi; };
                    off += degrees((nx * gx + ny + nz * gz) / (length_n * std::sqrt(1.0 + gx * gx + gz * gz)));
                    still += degrees(ny / length_n);
                }
            }
            off /= 52.0 * 52.0, still /= 52.0 * 52.0;
            std::printf("FFT: the drawn slope against the displaced surface at %.2f: %.2f degrees; by the still normal %.2f\n", share, off, still);
            check(off < limit && still > 3.0 * off, "the light's normal is the displaced surface's");
        }
    }

    // The packed transform against the direct sums at sample points (cascade 2, t = 1.3 s).
    const float tile = WaveSpectrum::kTiles[2];
    const float t = 1.3f;
    const CascadeField field = evaluate_cascade(h0[2], tile, t, 0.8f);
    double worst_h = 0.0;
    double worst_dx = 0.0;
    double worst_sx = 0.0;
    double scale = 0.0;
    for (const auto& xz : {std::array<int, 2>{0, 0}, {17, 200}, {128, 5}, {255, 255}, {64, 191}}) {
        std::complex<double> h{};
        std::complex<double> dx{};
        std::complex<double> sx{};
        for (int m = 0; m < 256; ++m) {
            for (int i = 0; i < 256; ++i) {
                const double kx = 2.0 * std::numbers::pi * (i - 128) / tile;
                const double kz = 2.0 * std::numbers::pi * (m - 128) / tile;
                const double k = std::sqrt(kx * kx + kz * kz);
                if (k == 0.0) {
                    continue;
                }
                const std::size_t neg = static_cast<std::size_t>(((256 - m) & 255) * 256 + ((256 - i) & 255));
                const double w = 2.0 * std::numbers::pi * wave_turns(static_cast<float>(k)) / kWaveLoopSeconds;
                const std::complex<double> e(std::cos(w * t), std::sin(w * t));
                const std::complex<double> hk = std::complex<double>(h0[2][static_cast<std::size_t>(m * 256 + i)]) * e +
                                                std::conj(std::complex<double>(h0[2][neg])) * std::conj(e);
                const double ph = (kx * xz[0] + kz * xz[1]) * tile / 256.0;
                const std::complex<double> rot(std::cos(ph), std::sin(ph));
                h += hk * rot;
                dx += std::complex<double>(0.0, -kx / k) * hk * rot;
                sx += std::complex<double>(0.0, kx) * hk * rot;
            }
        }
        const std::size_t p = static_cast<std::size_t>(xz[1] * 256 + xz[0]);
        worst_h = std::max(worst_h, std::fabs(h.real() - field.displacement[p][1]));
        worst_dx = std::max(worst_dx, std::fabs(0.8 * dx.real() - field.displacement[p][0]));
        worst_sx = std::max(worst_sx, std::fabs(sx.real() - field.slopes[p][0]));
        scale = std::max(scale, std::fabs(h.real()));
    }
    std::printf("FFT: packed fields against direct sums: h %.2e, Dx %.2e, dh/dx %.2e (heights to %.2f)\n", worst_h,
                worst_dx, worst_sx, scale);
    check(worst_h < 1e-3 * std::max(scale, 1.0) && worst_dx < 1e-3 * std::max(scale, 1.0) && worst_sx < 1e-3,
          "O2: the four packed transforms give the eight fields");
    const CascadeField flat = evaluate_cascade(h0[2], tile, t, 0.0f);
    bool jac_one = true;
    for (const auto& d : flat.displacement) {
        jac_one = jac_one && std::fabs(d[3] - 1.0f) < 1e-6f;
    }
    check(jac_one, "O2: no choppiness, no folding (Jacobian 1)");
}

// ---------------------------------------------------------------------------------------------------------------
// The other surfaces.

void test_cube_sphere() {
    for (std::uint32_t n : {4u, 8u, 32u}) {
        const SurfaceMesh m = build_cube_sphere({10.0f, -20.0f, 30.0f}, 2500.0f, n);
        float worst = 0.0f;
        for (const Vec3 p : m.positions) {
            worst = std::max(worst, std::fabs(length(p - Vec3{10.0f, -20.0f, 30.0f}) - 2500.0f));
        }
        const std::size_t v = m.positions.size();
        const std::size_t f = m.indices.size() / 3;
        const std::size_t e = f * 3 / 2;
        check(worst < 1e-3f * 2500.0f / 1000.0f + 1e-2f, "sphere: every vertex on the sphere");
        check(v == 6u * n * n + 2u, "sphere: the seams welded (6 n^2 + 2 vertices)");
        check(static_cast<long>(v) - static_cast<long>(e) + static_cast<long>(f) == 2, "sphere: Euler characteristic 2");
        check(is_closed(m.indices, static_cast<std::uint32_t>(v)), "sphere: one closed interface, inside and outside");
    }
    const std::uint32_t near_n = cube_sphere_subdivisions(500.0f, 800.0f, 1250.0f);
    const std::uint32_t far_n = cube_sphere_subdivisions(500.0f, 60000.0f, 1250.0f);
    check(near_n > far_n && near_n <= 128 && far_n >= 4, "sphere: finer when near");
}

void test_ribbon() {
    WaterfallRibbonDesc fall;
    for (int i = 0; i <= 8; ++i) {
        fall.lip.push_back({static_cast<float>(i) * 50.0f, 2000.0f, 10.0f * std::sin(static_cast<float>(i))});
    }
    fall.drop = 1500.0f;
    fall.v0 = 120.0f;
    fall.scroll_dir = {0.1f, -1.0f};
    const RibbonMesh m = build_ribbon(fall);
    check(is_closed(m.indices, static_cast<std::uint32_t>(m.vertices.size())), "fall: one closed thin volume");
    const float base = std::sqrt(120.0f * 120.0f + 2.0f * kGravity * 1500.0f);
    check(std::fabs(fall_speed(120.0f, 1500.0f) - base) < 1e-3f, "fall: v(s) = sqrt(v0^2 + 2 g s)");
    check(fall_thickness(0.0f, 1500.0f) == 40.0f && fall_thickness(1500.0f, 1500.0f) == 120.0f, "fall: 40 to 120 thick");
    const std::size_t half = m.vertices.size() / 2;
    const float lip_gap = length(m.vertices[0].position - m.vertices[half].position);
    const float base_gap = length(m.vertices[half - 1].position - m.vertices[m.vertices.size() - 1].position);
    check(std::fabs(lip_gap - 40.0f) < 1e-2f && std::fabs(base_gap - 120.0f) < 1e-2f, "fall: the sheets 40 apart at the lip, 120 at the base");
    bool down = true;
    float fastest = 0.0f;
    for (const RibbonVertex& v : m.vertices) {
        down = down && dot(v.flow, fall.down) > 0.0f;
        fastest = std::max(fastest, length(v.flow));
    }
    check(down, "fall: the flow runs down the fall");
    check(std::fabs(fastest - base) < 1e-2f, "fall: the base runs at the free-fall speed");
    check(fall_aeration(0.0f, 400.0f) == 0.0f && std::fabs(fall_aeration(400.0f, 400.0f) - (1.0f - std::exp(-1.0f))) < 1e-6f,
          "fall: aeration a(s) = 1 - exp(-s / L_a)");
}

void test_channel() {
    ChannelDesc ring;
    for (int i = 0; i < 6; ++i) {
        const float a = static_cast<float>(i) * 2.0f * kPi / 6.0f;
        const Vec3 p{4000.0f * std::cos(a), 0.0f, 4000.0f * std::sin(a)};
        const Vec3 t{-std::sin(a), 0.0f, std::cos(a)};
        const float h = 4000.0f * 4.0f / 3.0f * std::tan(kPi / 12.0f);  // a circle's Bezier handle
        ring.points.push_back({p, p - t * h, p + t * h, 1200.0f, {0.0f, 1.0f, 0.0f}});
    }
    ring.closed = true;
    const SurfaceMesh m = build_channel(ring, {4000.0f, 300.0f, 0.0f}, 1250.0f);
    check(!m.indices.empty() && m.positions.size() % (kChannelAcross + 1) == 0, "channel: 15 quads across");
    float worst = 0.0f;
    for (const Vec3 p : m.positions) {
        const float r = std::sqrt(p.x * p.x + p.z * p.z);
        worst = std::max(worst, std::fabs(r - 4000.0f) - 600.0f);
    }
    check(worst < 2.0f, "channel: inside its width (the Bezier circle within 2 units)");
    // Closed: the last row is the first (no seam vertex).
    std::uint32_t most = 0;
    for (std::uint32_t i : m.indices) {
        most = std::max(most, i);
    }
    check(most + 1 == m.positions.size(), "channel: a closed rail has no seam row");
    // Denser near the eye.
    const float near_step = m.coords[(kChannelAcross + 1)].y - m.coords[0].y;
    const std::size_t mid = (m.positions.size() / (kChannelAcross + 1) / 2) * (kChannelAcross + 1);
    const float far_step = m.coords[mid + kChannelAcross + 1].y - m.coords[mid].y;
    check(near_step < far_step, "channel: rows denser near the eye");
    // The game's part order (BezierRail.cpp): pnt0_i, pnt2_i, pnt1_i+1, pnt0_i+1.
    const RailSample at = sample_rail(ring, 0.0f);
    check(length(at.position - ring.points[0].point) < 1e-3f, "channel: a part starts at its point");
}

// ---------------------------------------------------------------------------------------------------------------
// O9, O10, the plan.

WaterView looking(Vec3 eye, Vec3 at) {
    WaterView v;
    v.eye = eye;
    v.viewport_height = 1440.0f;
    v.fov_y = 1.0f;
    v.near_plane = 10.0f;
    // A row-major view-projection: look-at, then a perspective with D3D depth.
    const Vec3 f = normalize(at - eye);
    const Vec3 s = normalize(cross({0.0f, 1.0f, 0.0f}, f));
    const Vec3 u = cross(f, s);
    const float aspect = 16.0f / 9.0f;
    const float yscale = 1.0f / std::tan(0.5f * v.fov_y);
    const float zn = 10.0f;
    const float zf = 200000.0f;
    const float q = zf / (zf - zn);
    const std::array<float, 16> view{s.x, s.y, s.z, -dot(s, eye), u.x, u.y, u.z, -dot(u, eye),
                                     f.x, f.y, f.z, -dot(f, eye), 0.0f, 0.0f, 0.0f, 1.0f};
    const std::array<float, 16> proj{yscale / aspect, 0, 0, 0, 0, yscale, 0, 0, 0, 0, q, -q * zn, 0, 0, 1, 0};
    std::array<float, 16> vp{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            float acc = 0.0f;
            for (int k = 0; k < 4; ++k) {
                acc += proj[static_cast<std::size_t>(r * 4 + k)] * view[static_cast<std::size_t>(k * 4 + c)];
            }
            vp[static_cast<std::size_t>(r * 4 + c)] = acc;
        }
    }
    v.frustum = Frustum::from_view_projection(vp);
    return v;
}

void test_o9_o10_plan() {
    WaveSpectrum spectrum;
    std::array<CascadeConstants, 3> cascades;
    for (std::uint32_t c = 0; c < 3; ++c) {
        cascades[c] = cascade_constants(initial_spectrum(spectrum, c, 7), c);
    }
    // Bigmouth's OceanSpheres far off in the sky: never displaced (normals only).
    FluidBodyDesc sphere;
    sphere.kind = FluidBodyKind::Sphere;
    sphere.waves = 0.25f;
    std::vector<FluidBodyDesc> bigmouth;
    for (float r : {500.0f, 900.0f, 1500.0f, 2500.0f}) {
        sphere.size = {r, 0.0f, 0.0f};
        sphere.origin = {0.0f, 20000.0f + 4.0f * r, 60000.0f};
        bigmouth.push_back(sphere);
    }
    const WaterView sky = looking({0.0f, 1000.0f, 0.0f}, {0.0f, 20000.0f, 60000.0f});
    for (const FluidBodyDesc& b : bigmouth) {
        const float px = visible_amplitude_pixels(body_amplitude(b, cascades), nearest_distance(b, sky), sky);
        check(body_visible(b, sky, false), "O10: a sphere in view is visible");
        check(px < kRefitPixels, "O9: Bigmouth's far OceanSpheres are not displaced");
    }
    // Beach Bowl from the beach: displaced.
    FluidBodyDesc bowl;
    bowl.kind = FluidBodyKind::Bowl;
    bowl.size = {kBeachBowlRadius, 0.0f, 0.0f};
    bowl.base_amplitude = 70.0f;
    const WaterView beach = looking({5000.0f, 300.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
    check(visible_amplitude_pixels(body_amplitude(bowl, cascades), nearest_distance(bowl, beach), beach) >= kRefitPixels,
          "O9: Beach Bowl seen from its beach is displaced");
    // An eye that rocks about the limit changes the body's form once, not at every pass (RB-13); one that goes far away lets it rest.
    {
        const float amplitude = body_amplitude(bowl, cascades), limit = amplitude * beach.pixels_per_radian() / kRefitPixels;
        WaterPlanner planner(cascades);
        std::uint32_t changes = 0u;
        bool last = false, rests = false;
        for (int f = 0; f <= 240; ++f) {
            WaterView v = beach;
            const float away = f < 240 ? limit * (1.0f + 0.3f * std::sin(0.2f * static_cast<float>(f))) : 3.0f * limit;
            v.eye = bowl.origin + bowl.up * away;
            v.frustum = Frustum{};
            const bool now = planner.plan(WaterFrameInput{}, {bowl}, v, {false}).bodies[0].displaced;
            changes += f < 240 && now != last ? 1u : 0u;
            rests = !now;
            last = now;
        }
        check(changes == 1u && rests, "O9: a body about the limit takes its waves' shape once, and rests when far away");
    }
    // Behind the eye: culled; occluded last frame: culled; the eye inside: drawn whatever the view.
    const WaterView away = looking({5000.0f, 300.0f, 0.0f}, {20000.0f, 300.0f, 0.0f});
    FluidBodyDesc pool;
    pool.kind = FluidBodyKind::AreaBox;
    pool.size = {300.0f, 400.0f, 300.0f};
    pool.origin = {-2000.0f, -400.0f, 0.0f};
    check(!body_visible(pool, away, false), "O10: a body behind the eye is not drawn");
    check(!body_visible(pool, beach, true), "O10: a body hidden by last frame's Hi-Z is not drawn");
    const WaterView swimming = looking({-2000.0f, -100.0f, 0.0f}, {20000.0f, 300.0f, 0.0f});
    check(body_visible(pool, swimming, true), "O10: the body the eye is in is always drawn");
    check(eye_inside(bowl, {100.0f, -50.0f, 200.0f}) && !eye_inside(bowl, {100.0f, 50.0f, 200.0f}),
          "O10: in the bowl means within its radius and below its plane (OceanBowl::isInWater)");

    // The plan over 10 s at 60: the waves at every frame's own time, the ripple once a step.
    WaterPlanner planner(cascades);
    std::vector<FluidBodyDesc> bodies{bowl, pool};
    std::uint32_t fft_frames = 0;
    std::uint32_t wake = 0;
    for (std::uint32_t frame = 0; frame < 600; ++frame) {
        WaterFrameInput in;
        in.time = frame / 60.0;
        in.frame_dt = 1.0 / 60.0;
        in.game_step = true;
        in.game_step_index = frame;
        in.player_distance_to_water = 0.0f;
        const WaterFramePlan p = planner.plan(in, bodies, beach, {false, false});
        fft_frames += p.waves ? 1u : 0u;
        wake += p.wake_substep ? 1u : 0u;
        check(p.overlap == WaterFramePlan::Overlap::VisibilityAndShadows, "O1: beside Pass 2 and the shadow maps");
    }
    check(fft_frames == 600, "the waves are computed at every frame's time");
    check(wake == 300, "O4: the wake every 2nd step");
    {
        WaterFrameInput held;
        held.time = 599.0 / 60.0;
        check(!planner.plan(held, bodies, beach, {false, false}).waves, "a held world's waves are not computed again");
        held.waves_held = false;
        check(planner.plan(held, bodies, beach, {false, false}).waves, "a pass that lost them has them computed, held world or not");
    }
    // The player leaves: 3 s of decay, then the grids zeroed, then nothing.
    std::uint32_t decay = 0;
    std::uint32_t resets = 0;
    std::uint32_t idle = 0;
    for (std::uint32_t frame = 600; frame < 1000; ++frame) {
        WaterFrameInput in;
        in.time = frame / 60.0;
        in.game_step = true;
        in.game_step_index = frame;
        in.player_distance_to_water = 5000.0f;
        const WaterFramePlan p = planner.plan(in, bodies, beach, {false, false});
        decay += p.ripple_decay ? 1u : 0u;
        resets += p.ripple_reset ? 1u : 0u;
        idle += (!p.ripple_step && !p.ripple_reset) ? 1u : 0u;
    }
    check(decay == 180 && resets == 1 && idle == 219, "O4: 3 s of decay to rest past 3000 units, then stopped");
    // Nothing seen: no FFT.
    WaterPlanner quiet(cascades);
    WaterFrameInput in;
    in.time = 0.0;
    check(quiet.plan(in, bodies, away, {true, true}).waves == false, "O10: no FFT for unseen water");
}


// ---------------------------------------------------------------------------------------------------------------
// NFLD v2: the cook's golden bytes (crates/nebula-import/tests/fluid_pack_tests.rs golden()) read in place.

alignas(16) const unsigned char kGolden[] = {
#include "water_pak_golden.inc"
};

// A blob at a 16-byte boundary (or `misalign` bytes past one), as the engine's pak reader hands it over.
struct Blob {
    alignas(16) std::byte storage[4096 + 16]{};
    std::size_t size = 0;
    std::size_t misalign = 0;
    std::span<const std::byte> span() const { return {storage + misalign, size}; }
    std::byte* data() { return storage + misalign; }
};

Blob blob_of(const unsigned char* bytes, std::size_t n, std::size_t misalign = 0) {
    Blob b;
    b.size = n;
    b.misalign = misalign;
    std::memcpy(b.data(), bytes, n);
    return b;
}

void put_u32(Blob& b, std::size_t at, std::uint32_t v) {
    std::memcpy(b.data() + at, &v, 4);
}
void put_f32(Blob& b, std::size_t at, float v) {
    std::memcpy(b.data() + at, &v, 4);
}
// The file's size and checksum set again after a planted change, so the deeper checks meet it (fluid_pack_tests.rs).
void reseal(Blob& b) {
    put_u32(b, 16, static_cast<std::uint32_t>(b.size));
    put_u32(b, 56, nfld_crc(b.span()));
}

PakError load(const Blob& b) {
    WaterStageData d;
    const PakError e = load_water_pak(b.span(), d);
    if (e != PakError::None && (!d.bodies().empty() || !d.fields().empty() || !d.stage().empty())) {
        return PakError::None;   // a refused blob must leave nothing viewed: report it as accepted to fail the caller
    }
    return e;
}

void test_pak_golden() {
    constexpr std::size_t n = sizeof kGolden;
    check(n == 1360, "NFLD: the golden file is 1360 bytes (96 + 3 x 256 + 3 x 80 + 96 + the field's 160)");
    const char digits[] = "123456789";
    check(crc32(std::as_bytes(std::span(digits, 9))) == 0xCBF43926u, "NFLD: CRC-32's check value");
    const Blob golden = blob_of(kGolden, n);
    WaterStageData d;
    const PakError e = load_water_pak(golden.span(), d);
    check(e == PakError::None, "NFLD: the cook's golden file loads");
    if (e != PakError::None) {
        std::printf("  (refused: %s)\n", pak_error_name(e));
        return;
    }
    check(d.stage() == "GoldenGalaxy" && !d.mobile() && d.clarity() == 2200.0f, "NFLD: the header's stage, tier and clarity");
    check(d.crc() == nfld_crc(golden.span()), "NFLD: the checksum");
    check(d.bodies().size() == 3 && d.rails().size() == 3 && d.fields().size() == 1, "NFLD: 3 bodies, 3 rail points, 1 field");
    check(d.depth_bytes() == (70u + 2u) * 2u, "NFLD: the depth bytes (10 x 7 fine, 2 x 1 coarse)");
    // Zero copy: the records are the blob's own bytes.
    check(reinterpret_cast<const std::byte*>(d.bodies().data()) == golden.span().data() + 96, "NFLD: the bodies are viewed in place");

    const NfldBody& bowl = d.bodies()[0];
    check(bowl.kind == static_cast<std::uint32_t>(FluidBodyKind::Bowl) && bowl.field == 0 && bowl.l_id == 7, "NFLD: the bowl");
    check(bowl.flags == (kNfldBodyIceStep | kNfldBodyPhysicsOwner) && bowl.icestep_radius == 90.0f, "NFLD: the bowl hosts IceStep");
    check(bowl.sigma_a[0] == 0.2224f / 100.0f && bowl.sigma_a[1] == 0.0565f / 100.0f && bowl.sigma_a[2] == 0.0092f / 100.0f,
          "NFLD: the bowl's absorption, bit for bit");
    check(bowl.sigma_s[2] == 0.015f / 100.0f && bowl.ior == 1.333f && bowl.g == 0.9f, "NFLD: its scattering, index and phase");
    check(bowl.area == 49087.5f && bowl.fetch == 300000.0f && bowl.tiles[0] == 1931.0f, "NFLD: its area and spectrum");
    const FluidBodyDesc bd = d.body_desc(0);
    check(bd.kind == FluidBodyKind::Bowl && bd.icestep && bd.has_physics_owner && bd.base_amplitude == kBowlBaseAmplitude &&
              bd.size.x == 125.0f && bd.medium.ior == 1.333f && bd.medium.sigma_a.x == bowl.sigma_a[0],
          "NFLD: body_desc carries the bowl");
    const DepthFieldView f = d.field_of(bowl);
    check(f.header != nullptr && f.header->width == 10 && f.header->height == 7 && f.header->coarse_width == 2 &&
              f.header->coarse_height == 1 && f.header->texel == 25.0f,
          "NFLD: the bowl's field");
    if (f.header != nullptr) {
        check(f.depth_at(1.0f, 1.0f) == 0.0f, "NFLD: a dry texel is no water");
        check(f.depth_at(3.0f * 25.0f + 1.0f, 2.0f * 25.0f + 1.0f) == (3 * 400 + 2 * 37) * 0.25f, "NFLD: a texel's depth, quarter units");
        check(f.depth_at(9.0f * 25.0f + 1.0f, 5.0f * 25.0f + 1.0f) == DepthFieldView::kNoBed, "NFLD: no bed within reach");
        check(f.depth_at(-1.0f, 0.0f) == 0.0f && f.depth_at(250.0f, 0.0f) == 0.0f, "NFLD: outside the field is no water");
        check(f.coarse.size() == 2 && f.coarse[0] == 7 * 400 + 6 * 37 && f.coarse[1] == 0xFFFFu, "NFLD: the coarse level is each block's deepest");
    }
    const NfldBody& ring = d.bodies()[1];
    const auto rails = d.rail_of(ring);
    check(ring.kind == static_cast<std::uint32_t>(FluidBodyKind::Ring) && rails.size() == 3 && rails[0].args[0] == 1200 &&
              rails[2].args[0] == 1000 && rails[1].point[0] == 1000.0f && rails[1].control_in[0] == 950.0f && rails[2].args[7] == -1,
          "NFLD: the ring's rail");
    check(d.spectrum(1).choppiness == 0.8f * 0.5f && d.field_of(ring).header == nullptr, "NFLD: the ring's waves, no field");
    const WaterfallRibbonDesc fall = d.fall_desc(2);
    check(fall.drop == 1300.0f && fall.v0 == 120.0f && fall.down.y == -1.0f && fall.down.x == 0.0f && fall.scroll_dir.y == -1.0f &&
              fall.aeration_length == 400.0f && fall.lip[0].x == -200.0f && fall.lip[1].x == 200.0f && fall.lip[1].y == 2350.0f,
          "NFLD: the fall's ribbon");
    check(d.bodies()[2].triangles == 96 && d.bodies()[2].l_id == -1, "NFLD: the fall's mesh");
    // The scenario key (v2): each body's zone hash (FNV-1a 32 of the lower-cased zone name) and its layer folder.
    const auto fnv = [](const char* s) {
        std::uint32_t h = 2166136261u;
        for (; *s != 0; ++s) {
            h = (h ^ static_cast<std::uint32_t>(*s >= 'A' && *s <= 'Z' ? *s - 'A' + 'a' : *s)) * 16777619u;
        }
        return h;
    };
    check(d.bodies()[0].zone_hash == fnv("GoldenGalaxy") && d.bodies()[0].layer == 0u && d.bodies()[1].zone_hash == fnv("goldenzone") &&
              d.bodies()[1].layer == 1u && d.bodies()[2].zone_hash == fnv("GOLDENZONE") && d.bodies()[2].layer == 31u,
          "NFLD: each body's scenario key, its zone and its layer");

    // What the tracer takes from the pak (rt_walk's water_medium and falls, patch w2-02): the largest water body's
    // medium as the pak gives it, and four texels a fall.
    const RtWaterMedium medium = rt_water_medium(d);
    check(medium.values[0][0] == bowl.sigma_a[0] && medium.values[0][1] == bowl.sigma_a[1] && medium.values[0][2] == bowl.sigma_a[2] &&
              medium.values[0][3] == bowl.g && medium.values[1][0] == bowl.sigma_s[0] && medium.values[1][2] == bowl.sigma_s[2] &&
              medium.values[1][3] == bowl.ior,
          "NFLD: the tracer's water medium is the largest water body's (the bowl's)");
    const auto texels = rt_fall_texels(d);
    const NfldBody& fall_body = d.bodies()[2];
    check(texels.size() == kRtFallTexels && texels[0][0] == -200.0f && texels[0][3] == 1300.0f && texels[1][0] == 200.0f &&
              texels[1][1] == 2350.0f && texels[1][3] == 400.0f && texels[2][1] == -1.0f && texels[3][0] == fall_body.v0 &&
              texels[3][2] == rt_fall_thickness(fall_body.v0, fall_body.width) &&
              texels[3][1] == rt_fall_breakup(fall_body.v0, texels[3][2]),
          "NFLD: the tracer's falls texels: (lip0, drop), (lip1, aeration length), (down, bow), (v0, breakup length, thickness)");
    // The scenario key: a fall is the table's only where the chosen scenario places its zone's layer (the golden fall
    // is GoldenZone's LayerAE); with no zones named every fall is.
    {
        const std::uint32_t zone = fall_body.zone_hash, other = d.bodies()[0].zone_hash;
        const NfldZonePlaced placed[] = {{other, 1u}, {zone, 1u << 31u}};
        const NfldZonePlaced not_its_layer[] = {{zone, 0x7FFFFFFFu}};
        const NfldZonePlaced not_its_zone[] = {{other, 0xFFFFFFFFu}};
        check(rt_fall_texels(d, placed) == texels && rt_fall_texels(d, not_its_layer).empty() && rt_fall_texels(d, not_its_zone).empty() &&
                  nfld_body_placed(fall_body, {}) && nfld_body_placed(d.bodies()[1], std::span(not_its_layer)) &&
                  !nfld_body_placed(d.bodies()[1], std::span(not_its_zone)),
              "NFLD: the falls' table holds the falls of the zones' placed layers, every fall with no zones named");
    }
    // A sheet's thickness at its lip (critical depth, a stream's width over 12 at most) and its breakup length (Horeni's
    // nappe): Beach Bowl's cliff fall, Honeyhive's and the Astro Dome's well as their paks give them.
    const float bb = rt_fall_thickness(208.0f, 1990.0f), hh = rt_fall_thickness(846.0f, 842.0f), well = rt_fall_thickness(154.0f, 168.0f);
    std::printf("falls: thickness %.1f %.1f %.1f, breakup %.0f %.0f %.0f\n", bb, hh, well, rt_fall_breakup(208.0f, bb),
                rt_fall_breakup(846.0f, hh), rt_fall_breakup(154.0f, well));
    check(std::fabs(bb - 44.1f) < 0.5f && std::fabs(hh - 842.0f / 12.0f) < 0.5f && well == kRtFallSheet &&
              rt_fall_thickness(0.0f, 5000.0f) == kRtFallSheet,
          "a fall's sheet is its critical depth at its lip, a stream's width over 12 at most, a strand's at least");
    check(std::fabs(rt_fall_breakup(208.0f, bb) - 584.0f) < 8.0f && rt_fall_breakup(0.0f, 0.0f) > 0.0f &&
              rt_fall_breakup(2000.0f, 50.0f) > rt_fall_breakup(1000.0f, 50.0f) && rt_fall_breakup(500.0f, 80.0f) > rt_fall_breakup(500.0f, 20.0f),
          "a fall breaks into strands further down the more water crosses its lip (Horeni: 6 q^0.32 m)");
    // The golden fall's lip runs along x at z 900, down -y: its plane's normal is z, and the bow is the box's farthest z.
    float far_z = std::fabs(fall_body.origin[2] - 900.0f);
    far_z += std::fabs(fall_body.side[2]) * fall_body.size[0] + std::fabs(fall_body.up[2]) * fall_body.size[1] + std::fabs(fall_body.front[2]) * fall_body.size[2];
    check(std::fabs(texels[2][3] - far_z) < 1e-2f, "NFLD: a fall's bow is how far its box stands out from its lip's plane");
    WaterStageData none;
    check(rt_water_medium(none).values[0][1] == 0.0f && rt_fall_texels(none).empty(), "NFLD: no pak, no medium and no falls");
    // Two water bodies: the ring made water with its own medium, larger than the bowl and then smaller; the tracer takes
    // the larger's medium each time (the golden file holds one water body, so this is where the choice is met).
    for (const bool ring_larger : {true, false}) {
        Blob b = blob_of(kGolden, n);
        const std::size_t ring_at = 96 + 256;
        put_u32(b, ring_at + offsetof(NfldBody, fluid_class), static_cast<std::uint32_t>(FluidClass::Water));
        put_f32(b, ring_at + offsetof(NfldBody, area), ring_larger ? 2.0f * bowl.area : 0.5f * bowl.area);
        put_f32(b, ring_at + offsetof(NfldBody, sigma_a) + 4, 0.0123f / 100.0f);
        reseal(b);
        WaterStageData two;
        const bool loaded = load_water_pak(b.span(), two) == PakError::None;
        const float green = loaded ? rt_water_medium(two).values[0][1] : -1.0f;
        check(loaded && green == (ring_larger ? 0.0123f / 100.0f : bowl.sigma_a[1]),
              ring_larger ? "NFLD: the tracer's medium is the larger water body's (the ring, made larger)"
                          : "NFLD: the tracer's medium is the larger water body's (the bowl, the ring made smaller)");
    }

    // A fall's foot at the water it falls into (rt_fall_drop, owner 12-18): the ring made a level pool about the fall's
    // middle, its surface `over` above the authored foot. Within kFallMeetsReach of the drop the drop is shortened to the
    // surface; a pool beyond that reach, one beside the fall or one below its foot leaves it whole; the table's drop and
    // the ribbon's are the same.
    {
        const float foot = 0.5f * (fall_body.lip0[1] + fall_body.lip1[1]) - fall_body.drop;
        const auto drop_over = [&](float over, float aside) {
            Blob b = blob_of(kGolden, n);
            const std::size_t at = 96 + 256;
            put_u32(b, at + offsetof(NfldBody, kind), static_cast<std::uint32_t>(FluidBodyKind::Pool));
            put_u32(b, at + offsetof(NfldBody, flags), 0u);
            put_u32(b, at + offsetof(NfldBody, rail_first), 0u);  // a pool has no rail
            put_u32(b, at + offsetof(NfldBody, rail_count), 0u);
            const float origin[3] = {fall_body.origin[0] + aside, foot + over, fall_body.origin[2]};
            const float side[3] = {1.0f, 0.0f, 0.0f}, up[3] = {0.0f, 1.0f, 0.0f}, front[3] = {0.0f, 0.0f, 1.0f}, size[3] = {600.0f, 0.0f, 600.0f};
            for (int k = 0; k < 3; ++k) {
                put_f32(b, at + offsetof(NfldBody, origin) + 4 * k, origin[k]);
                put_f32(b, at + offsetof(NfldBody, side) + 4 * k, side[k]);
                put_f32(b, at + offsetof(NfldBody, up) + 4 * k, up[k]);
                put_f32(b, at + offsetof(NfldBody, front) + 4 * k, front[k]);
                put_f32(b, at + offsetof(NfldBody, size) + 4 * k, size[k]);
            }
            reseal(b);
            WaterStageData pooled;
            if (load_water_pak(b.span(), pooled) != PakError::None) {
                return -1.0f;
            }
            const auto rows = rt_fall_texels(pooled);
            return rows.size() == kRtFallTexels && pooled.fall_desc(2).drop == rows[0][3] ? rows[0][3] : -2.0f;
        };
        check(std::fabs(drop_over(100.0f, 0.0f) - (fall_body.drop - 100.0f)) < 1e-2f,
              "NFLD: a fall's foot is the surface of the pool it falls into, 100 units over its mesh's bottom");
        check(drop_over(0.5f * fall_body.drop, 0.0f) == fall_body.drop, "NFLD: a pool half the drop up is not the fall's foot");
        check(drop_over(100.0f, 2000.0f) == fall_body.drop, "NFLD: a pool beside the fall is not its foot");
        check(drop_over(-100.0f, 0.0f) == fall_body.drop, "NFLD: a pool under the foot leaves the drop whole");
    }

    // Every truncation and every flipped byte is refused.
    std::uint32_t short_taken = 0;
    for (std::size_t k = 0; k < n; ++k) {
        short_taken += load(blob_of(kGolden, k)) == PakError::None ? 1u : 0u;
    }
    check(short_taken == 0, "NFLD: every truncation is refused");
    std::uint32_t flipped_taken = 0;
    for (std::size_t k = 0; k < n; ++k) {
        Blob b = blob_of(kGolden, n);
        b.data()[k] ^= std::byte{0x01};
        flipped_taken += load(b) == PakError::None ? 1u : 0u;
    }
    check(flipped_taken == 0, "NFLD: every flipped byte is refused");
    check(load(blob_of(kGolden, n, 4)) == PakError::Misaligned, "NFLD: a misaligned blob is refused");

    // The named faults, each sealed again so the check it plants is the one that meets it.
    {
        Blob b = blob_of(kGolden, n);
        b.data()[0] = std::byte{'X'};
        check(load(b) == PakError::BadMagic, "NFLD: a corrupt magic is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        put_u32(b, 4, 1);
        check(load(b) == PakError::BadVersion, "NFLD: another version (v1, 240-byte bodies) is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        put_u32(b, 56, nfld_crc(b.span()) ^ 0x80u);
        check(load(b) == PakError::BadChecksum, "NFLD: a wrong checksum is refused");
    }
    {
        // The depth field's last run cut off. The blob's storage still holds the cut bytes past its end, so a loader that
        // read the field before bounding it would find a whole, consistent field there and refuse only the layout
        // (BadLayout); the bound refuses the field itself, before reading past the file (the cook's reader: BadField).
        Blob b = blob_of(kGolden, n);
        b.size = n - 16;
        reseal(b);
        const PakError why = load(b);
        check(why == PakError::BadField, "NFLD: a truncated depth field is refused");
        if (why != PakError::BadField) {
            std::printf("  (got %s)\n", pak_error_name(why));
        }
    }
    {
        Blob b = blob_of(kGolden, n);
        put_u32(b, 96 + 3 * 256 + 3 * 80 + 4, 11);   // the field one texel wider than its data
        reseal(b);
        check(load(b) != PakError::None, "NFLD: a field wider than its texels is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        put_f32(b, 96 + 44, 0.9f);   // the bowl's index under 1
        reseal(b);
        check(load(b) == PakError::BadBody, "NFLD: an index under 1 is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        put_f32(b, 96 + 96, std::numeric_limits<float>::quiet_NaN());
        reseal(b);
        check(load(b) == PakError::NonFinite, "NFLD: a NaN absorption is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        put_u32(b, 96 + 256 + 124, 4);   // the ring's rail past the rail points
        reseal(b);
        check(load(b) != PakError::None, "NFLD: a rail past the rail points is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        const std::size_t coarse = 96 + 3 * 256 + 3 * 80 + 96 + 144;   // the coarse run: its first texel no longer the deepest
        b.data()[coarse] = std::byte{0};
        b.data()[coarse + 1] = std::byte{0};
        reseal(b);
        check(load(b) == PakError::BadField, "NFLD: a coarse texel that is not its block's deepest is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        put_u32(b, 8, kNfldFlagMobile | 2u);
        reseal(b);
        check(load(b) == PakError::BadFlags, "NFLD: an unknown flag is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        put_u32(b, 96 + 256 + 244, 1);   // the ring record's padding
        reseal(b);
        check(load(b) == PakError::BadPadding, "NFLD: non-zero padding is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        b.data()[96 + 256 + 240] = std::byte{32};   // the ring's layer one past LayerAE
        reseal(b);
        check(load(b) == PakError::BadBody, "NFLD: a layer past LayerAE is refused");
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The water's compute plan (O1, O3-O5, O8; audit 05 §13.10).

struct ComputeScene {
    std::vector<WaterComputeBody> bodies;
    WaterFramePlan frame;
    WaterComputeInput input;
};

ComputeScene compute_scene(std::uint64_t frame_number, bool async_compute = true, bool separate = true) {
    ComputeScene s;
    const Boundary bowl_boundary = beach_bowl();
    WaterComputeBody bowl;
    bowl.index = 0;
    bowl.desc.kind = FluidBodyKind::Bowl;
    bowl.desc.size = {kBeachBowlRadius, 0.0f, 0.0f};
    const Vec2 eye = clipmap_eye(bowl_boundary, {5000.0f, 0.0f});
    const auto rings = build_clipmap(bowl_boundary, eye);
    for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
        bowl.ring_vertices[r] = static_cast<std::uint32_t>(rings[r].vertices.size());
        bowl.ring_blas_triangles[r] = ring_blas_layout(bowl_boundary, r).triangles();
    }
    WaterComputeBody sphere;
    sphere.index = 1;
    sphere.desc.kind = FluidBodyKind::Sphere;
    sphere.surface_vertices = 6 * 33 * 33;
    sphere.surface_triangles = 6 * 32 * 32 * 2;
    WaterComputeBody fall;
    fall.index = 2;
    fall.desc.kind = FluidBodyKind::Fall;
    fall.fall = true;
    fall.fall_plunge_samples = 128;
    s.bodies = {bowl, sphere, fall};
    s.frame.waves = true;
    s.frame.ripple_step = true;
    s.frame.wake_substep = frame_number % 2 == 0;
    s.frame.bodies = {{0, true, true, true, 3.0f}, {1, true, true, true, 1.0f}, {2, true, false, false, 0.0f}};
    s.input.frame = frame_number;
    s.input.fence_value = 1000 + frame_number;
    s.input.async_compute = async_compute;
    s.input.separate_families = separate;
    s.input.body_eyes = {eye, {}, {}};
    return s;
}

bool refused_for(const std::vector<std::string>& why, const char* part) {
    return std::any_of(why.begin(), why.end(), [&](const std::string& w) { return w.find(part) != std::string::npos; });
}

// What a body moving through the surface does to it: no water made, nothing at rest nor clear of it, the same for the same way
// gone at any rate of steps, waves of a swimmer's size, and no stroke for a jump of the game's.
void the_contacts() {
    const float r = 60.0f;
    const auto strokes = [&](Vec3 last, Vec3 now) {
        std::vector<RippleInjector> out;
        contact_ripples(last, now, r, out);
        return out;
    };
    const Vec3 at{10.0f, 0.0f, -30.0f};
    check(strokes(at, at).empty(), "contact: a body at rest in the water makes no wave");
    check(strokes({0.0f, 200.0f, 0.0f}, {10.0f, 200.0f, 0.0f}).empty() && strokes({0.0f, -200.0f, 0.0f}, {10.0f, -200.0f, 0.0f}).empty(),
          "contact: nor one clear above it or deep below it");
    check(strokes({0.0f, 0.0f, 0.0f}, {3000.0f, 0.0f, 0.0f}).empty(), "contact: a jump of the game's is no stroke");
    const auto level = strokes({0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f});
    check(level.size() == 2u && level[0].strength == -level[1].strength && level[1].strength == -kContactDraft * r, "contact: a stroke makes no water");
    check(strokes({0.0f, 100.0f, 0.0f}, {0.0f, 30.0f, 0.0f}).size() == 1u && strokes({0.0f, 100.0f, 0.0f}, {0.0f, 30.0f, 0.0f})[0].strength < -1.0f &&
              strokes({0.0f, 30.0f, 0.0f}, {0.0f, 100.0f, 0.0f})[0].strength > 1.0f,
          "contact: falling in presses the water down, rising out lets it up");

    // A second's swim along x on both grids: the size of its waves, and the same at twice the steps and on either grid.
    const auto swim = [&](float speed, std::uint32_t steps_a_second, float texel, bool thrown) {
        RippleGrid g(512u, texel, {-256.0f * texel, -256.0f * texel});
        const float step = 1.0f / static_cast<float>(steps_a_second);
        const std::uint32_t substeps = static_cast<std::uint32_t>(std::lround(step * 120.0f));
        Vec3 last{-0.5f * speed, 0.0f, 0.0f};
        for (std::uint32_t i = 1; i <= steps_a_second; ++i) {
            const Vec3 now{-0.5f * speed + speed * step * static_cast<float>(i), 0.0f, 0.0f};
            std::vector<RippleInjector> out;
            contact_ripples(last, now, r, out);
            const std::vector<float> before = g.before;
            inject_ripples(g, out);
            if (thrown) {
                g.before = before;   // planted: the push into the height alone, which is a speed too
            }
            last = now;
            for (std::uint32_t s = 0; s < substeps; ++s) {
                ripple_substep(g, 1.0f / 120.0f, false);
            }
        }
        double sum = 0.0;
        float most = 0.0f;
        for (const float v : g.now) {
            sum += v;
            most = std::max(most, std::fabs(v));
        }
        return std::pair(most, std::fabs(sum) / (g.now.size()) );
    };
    const auto slow = swim(100.0f, 60u, kRippleTexel, false), quick = swim(600.0f, 60u, kRippleTexel, false);
    const auto halved = swim(600.0f, 120u, kRippleTexel, false), coarse = swim(600.0f, 60u, kWakeTexel, false), thrown = swim(600.0f, 60u, kRippleTexel, true);
    std::printf("contact: a swimmer's waves %.2f at 100 units/s, %.2f at 600 (120 steps %.2f, the wake grid %.2f); planted, thrown: %.2f\n", slow.first,
                quick.first, halved.first, coarse.first, thrown.first);
    check(quick.first > slow.first && quick.first > 5.0f && quick.first < 0.5f * r, "contact: the faster swimmer's waves are higher, and no higher than a body's");
    check(std::fabs(halved.first / quick.first - 1.0f) < 0.1f && std::fabs(coarse.first / quick.first - 1.0f) < 0.15f,
          "contact: the same waves at twice the steps, and on the wake grid");
    check(thrown.first > 1.5f * quick.first, "contact planted: a push given a speed too stands far higher");
}

// The chop at a fall's foot is the height asked for, however many points make it and however wide it is.
void the_plunge() {
    for (const auto& [width, samples] : {std::pair(400.0f, 64u), std::pair(400.0f, 128u), std::pair(1500.0f, 128u), std::pair(1500.0f, 8u)}) {
        const float r = 60.0f, w = 9.42477796f, step = 1.0f / 60.0f;
        const float each = plunge_strength(120.0f, 1300.0f, width, samples, r, w, step), want = plunge_height(120.0f, 1300.0f, w);
        RippleGrid g(512u, kRippleTexel, {-1024.0f, -1024.0f});
        double sum = 0.0;
        std::uint32_t counted = 0u;
        std::uint32_t seed = 11u;
        const auto chance = [&] {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<float>(seed >> 8u) / 16777216.0f;
        };
        std::vector<std::array<float, 3>> points;   // x, frequency, phase
        for (std::uint32_t i = 0; i < samples; ++i) {
            const float f = chance(), p = chance();
            points.push_back({width * ((static_cast<float>(i) + 0.5f) / static_cast<float>(samples) - 0.5f), w * (0.8f + 0.4f * f), 6.2831853f * p});
        }
        for (std::uint32_t s = 0; s < 480u; ++s) {
            std::vector<RippleInjector> now;
            for (const auto& p : points) {
                now.push_back({{p[0], 0.0f, 0.0f}, r, each * std::sin(p[1] * static_cast<float>(s) * step + p[2])});
            }
            inject_ripples(g, now);
            ripple_substep(g, 0.5f * step, false);
            ripple_substep(g, 0.5f * step, false);
            if (s >= 240u) {
                for (const auto& p : points) {
                    const float v = g.now[256u * 512u + static_cast<std::size_t>(p[0] / kRippleTexel + 256.0f)];
                    sum += v * v;
                    ++counted;
                }
            }
        }
        const float height = std::sqrt(2.0f * static_cast<float>(sum / counted));   // of a sine of that energy
        std::printf("plunge: %u points over %.0f units: a chop of %.2f for %.2f asked\n", samples, width, height, want);
        check(height > 0.5f * want && height < 2.0f * want, "plunge: the chop at a fall's foot is the height asked for");
    }
}

// Every reader takes the copy its state was last written to, however the steps fall among the frames; chosen by the frame's
// number (planted), a skipped step reads the copy of two steps before.
void the_lasting_states() {
    const auto play = [](bool by_frame) {
        std::uint32_t wrong = 0u, refused = 0u;
        WaterCopies at;
        std::array<std::uint32_t, 2> waves_of{}, ripples_of{};   // the step each copy holds
        std::uint32_t waves = 0u, ripples = 0u;
        std::uint32_t seed = 7u;
        for (std::uint64_t f = 0; f < 400u; ++f) {
            seed = seed * 1664525u + 1013904223u;
            ComputeScene s = compute_scene(f);
            s.frame.waves = (seed >> 16u) % 3u != 0u || f == 0u;
            s.frame.ripple_step = (seed >> 20u) % 4u == 0u || f == 0u;
            s.input.last = at;
            ComputeFaults faults;
            faults.state_by_frame = by_frame;
            const WaterComputePlan plan = plan_water_compute(s.frame, s.bodies, s.input, faults);
            refused += validate_water_compute(plan, s.bodies, s.input).empty() ? 0u : 1u;
            for (const ComputeDispatch& d : plan.dispatches) {
                if (d.pass == WaterPass::FftMips) {
                    waves_of[d.buffer] = ++waves;
                } else if (d.pass == WaterPass::RippleFused) {
                    wrong += ripples_of[d.buffer ^ 1u] == ripples ? 0u : 1u;   // it steps from the last step
                    ripples_of[d.buffer] = ++ripples;
                }
            }
            wrong += waves_of[plan.now.waves] == waves && ripples_of[plan.now.ripples] == ripples ? 0u : 1u;
            at = plan.now;
        }
        return std::pair(wrong, refused);
    };
    check(play(false) == std::pair(0u, 0u), "compute: every reader takes the copy last written");
    const auto planted = play(true);
    std::printf("compute planted: copies by the frame's number: %u stale reads, %u plans refused of 400\n", planted.first, planted.second);
    check(planted.first > 50u && planted.second > 50u, "compute planted: a copy chosen by the frame's number is read stale, and refused");
}

void test_compute_plan() {
    for (std::uint64_t f = 0; f < 4; ++f) {
        for (const bool async : {true, false}) {
            const ComputeScene s = compute_scene(f, async);
            const WaterComputePlan plan = plan_water_compute(s.frame, s.bodies, s.input);
            const auto why = validate_water_compute(plan, s.bodies, s.input);
            check(why.empty(), "compute: the sound plan passes its invariants");
            for (const std::string& w : why) {
                std::printf("  (%s)\n", w.c_str());
            }
            check(plan.buffer == f % 2, "compute: frame parity picks the buffer");
            check(plan.serial == !async, "compute: serial only without an async queue");
        }
    }
    const ComputeScene s = compute_scene(2);
    const WaterComputePlan plan = plan_water_compute(s.frame, s.bodies, s.input);
    const auto count = [&](WaterPass p) {
        return std::count_if(plan.dispatches.begin(), plan.dispatches.end(), [&](const ComputeDispatch& d) { return d.pass == p; });
    };
    check(count(WaterPass::FftRows) == 1 && count(WaterPass::FftColumns) == 1 && count(WaterPass::FftMips) == 1,
          "compute: the FFT is three batched dispatches");
    check(plan.dispatches[0].groups[1] == 3, "compute: the batch runs every wave set");
    the_lasting_states();
    the_contacts();
    the_plunge();
    check(count(WaterPass::DisplaceClipmap) == 6 && count(WaterPass::BlasGather) == 6 && count(WaterPass::BlasRefit) == 7,
          "compute: six rings displaced, gathered and refitted, and the sphere refitted");
    check(count(WaterPass::RibbonPlunge) == 1, "compute: the fall's plunge");
    check(plan.instances.size() == kClipmapRings, "compute: the bowl's six ring instances");
    check(std::all_of(plan.dispatches.begin(), plan.dispatches.end(),
                      [](const ComputeDispatch& d) {
                          return d.queue == WaterQueue::AsyncCompute && d.overlaps == GraphicsPhase::VisibilityAndShadows;
                      }),
          "O1: every pass on the compute queue beside Pass 2");
    check(std::all_of(plan.blas.begin(), plan.blas.end(), [](const BlasUpdate& b) { return b.op == BlasOp::Refit; }), "O8: refits only");
    const auto wait = std::find_if(plan.barriers.begin(), plan.barriers.end(), [](const WaterBarrier& b) { return b.kind == BarrierKind::AsyncWait; });
    const auto acquire =
        std::find_if(plan.barriers.begin(), plan.barriers.end(), [](const WaterBarrier& b) { return b.kind == BarrierKind::GraphicsAcquire; });
    check(wait != plan.barriers.end() && wait->fence_value == s.input.fence_value && wait->before == GraphicsPhase::TlasBuild,
          "compute: the graphics queue waits on the frame's fence before the TLAS build");
    check(acquire != plan.barriers.end() && acquire->resources.size() == 4, "compute: the four outputs the graphics queue reads are acquired");
    {
        ComputeScene one = compute_scene(2, true, false);
        const WaterComputePlan p = plan_water_compute(one.frame, one.bodies, one.input);
        check(std::none_of(p.barriers.begin(), p.barriers.end(), [](const WaterBarrier& b) { return b.kind == BarrierKind::GraphicsAcquire; }) &&
                  validate_water_compute(p, one.bodies, one.input).empty(),
              "compute: one queue family needs no acquire");
    }
    // The planted faults: each one refused, by the invariant it breaks.
    const auto faulted = [&](ComputeFaults faults) { return validate_water_compute(plan_water_compute(s.frame, s.bodies, s.input, faults), s.bodies, s.input); };
    ComputeFaults f;
    f.beside_denoiser = true;
    const auto denoiser = faulted(f);
    check(refused_for(denoiser, "fft_rows runs beside the denoiser"), "planted: the FFT beside the denoiser is refused");
    f = {};
    f.rebuild_blas = true;
    check(refused_for(faulted(f), "a BLAS rebuild requested"), "planted: a BLAS rebuild is refused");
    f = {};
    f.drop_async_wait = true;
    check(refused_for(faulted(f), "no AsyncWait"), "planted: a missing AsyncWait is refused");
    f = {};
    f.drop_acquire = true;
    check(refused_for(faulted(f), "no GraphicsAcquire"), "planted: a missing GraphicsAcquire is refused");
    f = {};
    f.stale_buffer = true;
    check(refused_for(faulted(f), "writes buffer"), "planted: writing the buffer the last frame read is refused");
    {
        WaterComputePlan p = plan;   // a refit of another triangle count than the BLAS's: its topology changed
        p.blas[0].primitive_count -= 3;
        check(refused_for(validate_water_compute(p, s.bodies, s.input), "the topology is fixed"), "planted: a refit of changed topology is refused");
    }
    {
        WaterComputePlan p = plan;   // a fall's splashes after the step that takes them
        const auto at = [&](WaterPass pass) {
            return std::find_if(p.dispatches.begin(), p.dispatches.end(), [&](const ComputeDispatch& d) { return d.pass == pass; });
        };
        std::iter_swap(at(WaterPass::RibbonPlunge), at(WaterPass::RippleFused));
        check(refused_for(validate_water_compute(p, s.bodies, s.input), "the ripple step before a fall's plunge splashes"),
              "planted: a fall's splashes written after the ripple step are refused");
    }
    {
        WaterComputePlan p = plan;   // the columns before the rows
        std::swap(p.dispatches[0], p.dispatches[1]);
        check(refused_for(validate_water_compute(p, s.bodies, s.input), "fft_columns before fft_rows"), "planted: the FFT out of order is refused");
    }
}

// O8: the TLAS snap. As the eye glides over the bowl (and far off the origin), every ring's instance translation is its
// snap, moves only by whole steps of two quads and never back while the eye goes one way (no flicker); every vertex it
// places is on the world's quad lattice (no swim), so a lattice point shared by two snaps gets bitwise the same world
// position and so the same displacement; the ring BLAS's slot count never changes (refit legal for every frame).
void test_tlas_snap() {
    FluidBodyDesc sea;
    sea.kind = FluidBodyKind::Bowl;
    sea.size = {4.0e6f, 0.0f, 0.0f};
    sea.origin = {1000.0f, -50.0f, 2000.0f};
    for (const float base : {0.0f, 1.0e6f}) {
        std::array<Vec2, kClipmapRings> last{};
        std::uint32_t bad_steps = 0;
        std::uint32_t back = 0;
        std::uint32_t snaps = 0;
        std::uint32_t bad_world = 0;
        for (std::uint32_t i = 0; i <= 4000; ++i) {
            const Vec2 eye{base + static_cast<float>(i) * 0.37f, base * 0.5f - static_cast<float>(i) * 0.21f};
            for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
                const TlasInstanceSnap t = ring_instance(sea, 0, r, eye);
                const Vec2 c = ring_centre(r, eye);
                const float step = 2.0f * ring_quad(r);
                bad_world += (t.plane_translation.x != c.x || t.plane_translation.y != c.y) ? 1u : 0u;
                bad_world += (t.world_translation.x != sea.origin.x + c.x || t.world_translation.z != sea.origin.z + c.y ||
                              t.world_translation.y != sea.origin.y)
                                 ? 1u
                                 : 0u;
                if (i > 0) {
                    const float dx = c.x - last[r].x;
                    const float dy = c.y - last[r].y;
                    bad_steps += (std::fmod(dx, step) != 0.0f || std::fmod(dy, step) != 0.0f || std::fabs(dx) > step || std::fabs(dy) > step) ? 1u : 0u;
                    back += (dx < 0.0f || dy > 0.0f) ? 1u : 0u;
                    snaps += (dx != 0.0f || dy != 0.0f) ? 1u : 0u;
                }
                last[r] = c;
            }
        }
        check(bad_world == 0, "O8: the instance translation is the ring's snap");
        check(bad_steps == 0, "O8: the snap moves by whole steps of two quads, never more a frame");
        check(back == 0, "O8: the snap never steps back while the eye goes one way (no flicker)");
        check(snaps > 100, "O8: the sweep crosses many snap cells");
    }
    // No swim: the open sea's ring vertices, placed by their instance, sit on the world lattice; a lattice point placed
    // by two different snaps is the same float position (so it takes the same displacement, bit for bit).
    FluidBodyDesc open;
    open.kind = FluidBodyKind::Bowl;
    open.size = {1.0e6f, 0.0f, 0.0f};
    const Boundary sea_boundary = Boundary::of_body(open);
    std::uint32_t off_lattice = 0;
    std::uint32_t shared = 0;
    std::uint32_t moved = 0;
    std::map<std::pair<float, float>, int> seen;
    for (const Vec2 eye : {Vec2{3.0f, 4.0f}, Vec2{16.0f, 4.0f}, Vec2{29.0f, -9.0f}, Vec2{1.0e5f + 3.0f, 2.0e5f}}) {
        const auto rings = build_clipmap(sea_boundary, eye);
        const ClipmapRing& r0 = rings[0];
        const TlasInstanceSnap t = ring_instance(open, 0, 0, eye);
        for (const ClipVertex& v : r0.vertices) {
            const float wx = t.plane_translation.x + v.local.x;
            const float wy = t.plane_translation.y + v.local.y;
            off_lattice += (std::fmod(wx, ring_quad(0)) != 0.0f || std::fmod(wy, ring_quad(0)) != 0.0f) ? 1u : 0u;
            const auto [it, fresh] = seen.emplace(std::pair{wx, wy}, 1);
            if (!fresh) {
                ++shared;
                moved += it->first.first != wx || it->first.second != wy ? 1u : 0u;
            }
        }
    }
    check(off_lattice == 0, "O8: every ring-0 vertex lands on the world's 6.25-unit lattice (no swim)");
    check(shared > 1000 && moved == 0, "O8: lattice points shared by two snaps are the same positions, bit for bit");
}

// O8: the ring BLAS's fixed topology over clipped bodies: every clipped triangle has a slot in its cell, the slot count
// is the layout's whatever the eye, no triangle strays, and the slot map of an unclipped ring is the same at every snap.
void test_ring_blas_slots() {
    struct Case {
        const char* name;
        FluidBodyDesc desc;
    };
    std::vector<Case> cases;
    {
        FluidBodyDesc b;
        b.kind = FluidBodyKind::Bowl;
        b.size = {kBeachBowlRadius, 0.0f, 0.0f};
        cases.push_back({"Beach Bowl", b});
    }
    {
        FluidBodyDesc b;
        b.kind = FluidBodyKind::AreaBox;
        b.size = {900.0f, 300.0f, 450.0f};
        cases.push_back({"a pool box", b});
    }
    {
        FluidBodyDesc b;
        b.kind = FluidBodyKind::AreaCylinder;
        b.size = {640.0f, 300.0f, 0.0f};
        cases.push_back({"a cylinder", b});
    }
    {
        FluidBodyDesc b;
        b.kind = FluidBodyKind::Bowl;
        b.size = {40.0f, 0.0f, 0.0f};
        cases.push_back({"a tiny bowl", b});
    }
    std::uint32_t most = 0;
    for (const Case& c : cases) {
        const Boundary boundary = Boundary::of_body(c.desc);
        std::array<RingBlasLayout, kClipmapRings> layouts;
        for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
            layouts[r] = ring_blas_layout(boundary, r);
        }
        Vec2 lo;
        Vec2 hi;
        const bool bounded = region_bounds(boundary, lo, hi);
        check(bounded, "O8: a bounded body has bounds");
        std::uint32_t overflow = 0;
        std::uint32_t stray = 0;
        std::uint32_t lost = 0;
        std::uint32_t resized = 0;
        std::mt19937 rng(17);
        std::uniform_real_distribution<float> u(0.0f, 1.0f);
        for (std::uint32_t k = 0; k < 24; ++k) {
            // Eyes inside, on the rim and far outside (held to the bounds by clipmap_eye).
            const Vec2 raw{lo.x + (hi.x - lo.x) * (1.6f * u(rng) - 0.3f), lo.y + (hi.y - lo.y) * (1.6f * u(rng) - 0.3f)};
            const Vec2 eye = clipmap_eye(boundary, raw);
            const auto rings = build_clipmap(boundary, eye);
            for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
                const RingBlasSlots slots = ring_blas_slots(rings[r], layouts[r]);
                overflow += slots.overflow;
                stray += slots.stray;
                lost += slots.used != rings[r].indices.size() / 3 ? 1u : 0u;
                resized += slots.corners.size() != std::size_t{layouts[r].triangles()} * 3u ? 1u : 0u;
                most = std::max(most, slots.most_in_a_cell);
            }
        }
        std::printf("  ring BLAS, %s: apron levels %u\n", c.name, layouts[kClipmapRings - 1].levels);
        check(overflow == 0, "O8: no cell holds more clipped triangles than its slots");
        check(stray == 0, "O8: every clipped triangle lies in a cell of its ring's layout");
        check(lost == 0, "O8: the slots hold every triangle of the clipped mesh");
        check(resized == 0, "O8: the ring BLAS's slot count is fixed whatever the eye (refit, never rebuild)");
    }
    std::printf("  ring BLAS: the fullest cell held %u triangles of %u slots\n", most, kBlasSlotsPerCell);
    // An unclipped ring's slot map is the same at every snap: the BLAS's corners do not move in ring space.
    FluidBodyDesc open;
    open.kind = FluidBodyKind::Bowl;
    open.size = {1.0e6f, 0.0f, 0.0f};
    const Boundary sea = Boundary::of_body(open);
    const RingBlasLayout l2 = ring_blas_layout(sea, 2);
    const auto a = build_clipmap(sea, {3.0f, 4.0f});
    const auto b = build_clipmap(sea, {803.0f, 404.0f});   // the same place in ring 2's cell: ring 1's square sits alike
    const RingBlasSlots sa = ring_blas_slots(a[2], l2);
    const RingBlasSlots sb = ring_blas_slots(b[2], l2);
    bool same = sa.corners.size() == sb.corners.size();
    for (std::size_t i = 0; same && i < sa.corners.size(); ++i) {
        const std::uint32_t va = sa.corners[i];
        const std::uint32_t vb = sb.corners[i];
        same = (va == kBlasNoVertex) == (vb == kBlasNoVertex) &&
               (va == kBlasNoVertex || (a[2].vertices[va].local.x == b[2].vertices[vb].local.x && a[2].vertices[va].local.y == b[2].vertices[vb].local.y));
    }
    check(same, "O8: an open ring's slot corners are the same ring-local points at every snap");
    // An unused slot rests at its cell's centre, inside the cell.
    const Vec2 rest = blas_slot_rest(l2, (33u * kBlasCellsAcross + 40u) * kBlasSlotsPerCell + 7u);
    check(rest.x == (40.0f - 32.0f + 0.5f) * ring_quad(2) && rest.y == (33.0f - 32.0f + 0.5f) * ring_quad(2), "O8: an unused slot rests at its cell's centre");
    // No slot is ever a point, wherever the eye stands: the morph folds the triangles of a ring's outer quads up, and a
    // refit may never open again one that was folded when its structure was built (blas_slot_corners).
    {
        const Boundary bowl = beach_bowl();
        std::uint32_t folded = 0;
        std::uint32_t opened = 0;   // folded for one eye, open for another: what a structure must be able to follow
        std::uint32_t points = 0;
        std::uint32_t moved = 0;    // an open triangle not written as it is
        float widest = 0.0f;        // the widest speck, in quads of its cell
        for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
            const RingBlasLayout layout = ring_blas_layout(bowl, r);
            const float quad = ring_quad(r);
            std::vector<bool> was;
            for (const float step : {0.02f, 1.98f}) {   // the two ends of one snap: the same mesh, another morph
                const Vec2 eye{step * quad, step * quad};
                const auto rings = build_clipmap(bowl, eye);
                const RingBlasSlots slots = ring_blas_slots(rings[r], layout);
                std::vector<bool> now(layout.triangles());
                for (std::uint32_t slot = 0; slot < layout.triangles(); ++slot) {
                    std::array<Vec3, 3> placed{};
                    const bool used = slots.corners[std::size_t{slot} * 3u] != kBlasNoVertex;
                    for (std::uint32_t k = 0; used && k < 3u; ++k) {
                        const ClipVertex& v = rings[r].vertices[slots.corners[std::size_t{slot} * 3u + k]];
                        const Vec2 p = morphed_position(rings[r], v, morph_factor(rings[r], v, eye));
                        placed[k] = {p.x - rings[r].centre.x, 0.0f, p.y - rings[r].centre.y};
                    }
                    const std::array<Vec3, 3> out = blas_slot_corners(layout, slot, used ? &placed : nullptr, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
                    const bool is_open = used && length(cross(placed[1] - placed[0], placed[2] - placed[0])) > 1.0e-6f * quad * quad;
                    const float cell = quad * static_cast<float>(1u << (slot / (kBlasSlotsPerCell * kBlasCellsAcross * kBlasCellsAcross)));
                    now[slot] = is_open;
                    folded += used && !is_open ? 1u : 0u;
                    opened += is_open && !was.empty() && !was[slot] ? 1u : 0u;
                    points += length(cross(out[1] - out[0], out[2] - out[0])) > 0.0f ? 0u : 1u;
                    if (is_open) {
                        moved += length(out[0] - placed[0]) + length(out[1] - placed[1]) + length(out[2] - placed[2]) != 0.0f ? 1u : 0u;
                    } else {
                        widest = std::max({widest, length(out[1] - out[0]) / cell, length(out[2] - out[0]) / cell});
                    }
                }
                was = std::move(now);
            }
        }
        std::printf("  ring BLAS: %u folded triangles over the rings, %u open for another eye of the same snap\n", folded, opened);
        check(folded > 0u && opened > 0u, "O8: the morph folds triangles up and opens them");
        check(points == 0u, "O8: no slot is ever a point");
        check(moved == 0u, "O8: an open triangle's corners are its own");
        check(widest < 2.0f * kBlasSpeck, "O8: a closed slot is a speck");
    }
    // The planted fault: a cell with one slot too few overflows on Beach Bowl's rim.
    {
        const Boundary bowl = beach_bowl();
        const auto rings = build_clipmap(bowl, clipmap_eye(bowl, {kBeachBowlRadius - 20.0f, 10.0f}));
        const RingBlasSlots s = ring_blas_slots(rings[0], ring_blas_layout(bowl, 0));
        check(s.most_in_a_cell >= 2u && s.most_in_a_cell <= kBlasSlotsPerCell, "O8: the rim's cells hold their clipped triangles");
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The shaders' source guard (the 100007 root cause and its kin): the water's ray-traced and raster passes are their
// optics alone. No sheet of the game's paint is laid over the traced way (sheets_a and its machinery: line 1426 of the
// old rt_transmit.hlsl laid the art's ripple grid over Beach Bowl's shallows at half cover, 100007), no paint multiplies
// the water's or a fall's light, and the physics each pass must carry is there: the exact Fresnel with total internal
// reflection, R1 with its never-zero fallback, the medium's Beer-Lambert and its light, the falls' flow-advected face and
// aeration, the panes. The shared numbers are held equal across the shader files and the C++ twins.

// A file's text with its lines ended by \n alone (a Windows checkout may end them with \r\n).
std::string read_text(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    std::string text = s.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

std::string shader_source(const char* relative) {
    const std::string text = read_text(std::string(GALAXY_WATER_SHADER_ROOT) + "/" + relative);
    if (text.empty()) {
        std::printf("FAIL: shader guard: %s not read under %s\n", relative, GALAXY_WATER_SHADER_ROOT);
        ++failures;
    }
    return text;
}

// The source without its comments (line and block), its strings kept (an include's path is code).
std::string strip_comments(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '"') {
            const std::size_t end = s.find('"', i + 1);
            const std::size_t stop = end == std::string::npos ? s.size() : end + 1;
            out.append(s, i, stop - i);
            i = stop;
        } else if (s.compare(i, 2, "//") == 0) {
            const std::size_t end = s.find('\n', i);
            i = end == std::string::npos ? s.size() : end;
        } else if (s.compare(i, 2, "/*") == 0) {
            const std::size_t end = s.find("*/", i + 2);
            i = end == std::string::npos ? s.size() : end + 2;
            out.push_back(' ');
        } else {
            out.push_back(s[i++]);
        }
    }
    return out;
}

// Without any white space: code compared whatever its layout.
std::string squash(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            out.push_back(c);
        }
    }
    return out;
}

bool word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// Whether `word` stands in `s` as a whole identifier.
bool has_word(const std::string& s, const std::string& word) {
    for (std::size_t at = s.find(word); at != std::string::npos; at = s.find(word, at + 1)) {
        const bool left = at == 0 || !word_char(s[at - 1]);
        const bool right = at + word.size() >= s.size() || !word_char(s[at + word.size()]);
        if (left && right) {
            return true;
        }
    }
    return false;
}

// The text between the first `start` and the next `end` after it; empty where either is missing.
std::string between(const std::string& s, const std::string& start, const std::string& end) {
    const std::size_t a = s.find(start);
    if (a == std::string::npos) {
        return {};
    }
    const std::size_t b = s.find(end, a + start.size());
    return b == std::string::npos ? std::string{} : s.substr(a, b - a);
}

// A function's body (its outermost braces) after its head `head` (e.g. "PaneChoice choose_pane("); empty if absent.
std::string function_body(const std::string& s, const std::string& head) {
    const std::size_t at = s.find(head);
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t open = s.find('{', at);
    if (open == std::string::npos) {
        return {};
    }
    int depth = 0;
    for (std::size_t i = open; i < s.size(); ++i) {
        depth += s[i] == '{' ? 1 : s[i] == '}' ? -1 : 0;
        if (depth == 0) {
            return s.substr(open, i - open + 1);
        }
    }
    return {};
}

std::size_t count_of(const std::string& s, const std::string& what) {
    std::size_t n = 0;
    for (std::size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + what.size())) {
        ++n;
    }
    return n;
}

float parse_number(const std::string& s, std::size_t& at) {
    while (at < s.size() && (s[at] == ' ' || s[at] == ',' || s[at] == '(')) {
        ++at;
    }
    std::size_t used = 0;
    const float v = std::stof(s.substr(at), &used);
    at += used;
    if (at < s.size() && (s[at] == 'f' || s[at] == 'u')) {
        ++at;
    }
    return v;
}

// A shader constant's value: `static const float NAME = v;` or `static const float3 NAME = float3(a, b, c)` with an
// optional `/ d` after it; NaN where it is missing.
std::array<float, 3> shader_constant(const std::string& src, const std::string& name) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::array<float, 3> v{nan, nan, nan};
    std::size_t at = std::string::npos;
    for (const char* type : {"static const float3 ", "static const float ", "static const uint "}) {
        const std::size_t found = src.find(std::string(type) + name + " =");
        if (found != std::string::npos) {
            at = found + std::strlen(type) + name.size() + 2;
            break;
        }
    }
    if (at == std::string::npos) {
        return v;
    }
    while (at < src.size() && src[at] == ' ') {
        ++at;
    }
    if (src.compare(at, 7, "float3(") == 0) {
        at += 6;
        for (float& x : v) {
            x = parse_number(src, at);
        }
        while (at < src.size() && (src[at] == ')' || src[at] == ' ')) {
            ++at;
        }
    } else {
        v[0] = v[1] = v[2] = parse_number(src, at);
    }
    if (at < src.size() && src[at] == '/') {
        ++at;
        const float d = parse_number(src, at);
        for (float& x : v) {
            x /= d;
        }
    }
    return v;
}

bool same3(const std::array<float, 3>& a, Vec3 b, float tolerance = 1e-6f) {
    return std::fabs(a[0] - b.x) <= tolerance * std::max(1.0f, std::fabs(b.x)) &&
           std::fabs(a[1] - b.y) <= tolerance * std::max(1.0f, std::fabs(b.y)) &&
           std::fabs(a[2] - b.z) <= tolerance * std::max(1.0f, std::fabs(b.z));
}

bool same1(const std::array<float, 3>& a, float b, float tolerance = 1e-6f) {
    return same3(a, {b, b, b}, tolerance);
}

void test_shader_guard() {
    struct Source {
        const char* path;
        std::string code;   // without comments
    };
    std::vector<Source> sources = {{"rt/rt_transmit.hlsl", {}},        {"rt/rt_transmit_under.hlsl", {}},
                                   {"rt/rt_transmit_ref.hlsl", {}},    {"rt/rt_transmit_glass.hlsl", {}},
                                   {"rt/rt_transmit_fall.hlsl", {}},
                                   {"rt/rt_clear.hlsl", {}},           {"rt/rt_clear_time.hlsl", {}},
                                   {"rt/rt_clear_glass.hlsl", {}},     {"rt/rt_clear_fall.hlsl", {}},
                                   {"rt/rt_waves.hlsli", {}},          {"water/water_optics.hlsli", {}},
                                   {"water/water_meniscus.hlsli", {}}, {"rt/rt_surface.hlsl", {}},
                                   {"rt/rt_sea.hlsli", {}}};
    for (Source& s : sources) {
        s.code = strip_comments(shader_source(s.path));
    }
    auto code = [&](const char* path) -> const std::string& {
        for (const Source& s : sources) {
            if (std::strcmp(s.path, path) == 0) {
                return s.code;
            }
        }
        static const std::string none;
        return none;
    };

    // The paint machinery, gone from every water pass.
    const char* forbidden[] = {"sheets_a",          "sheets_paint",         "sheet_laid",     "sheets_find",
                               "sheets_under",      "TransmitSheets",       "under_sheets",   "rt_paint_keeps",
                               "rt_water_paint_share", "kWaterPaintShare",  "rt_paint_cover", "rt_fall_paint",
                               "rt_fall_cover",     "rt_fall_white",        "rt_water_body_hue", "kPaintedWay",
                               "rt_blend_shown",    "sea_paint",            "paint_share"};
    int found_forbidden = 0;
    for (const Source& s : sources) {
        for (const char* w : forbidden) {
            if (has_word(s.code, w)) {
                std::printf("FAIL: shader guard: %s still names %s (the game's paint over the traced water)\n", s.path, w);
                ++found_forbidden;
            }
        }
    }
    check(found_forbidden == 0, "shader guard: no paint machinery in the water's passes");

    // No paint multiplies the water's light or a fall's: the branches that shade them read no colour of the game's.
    const std::string& transmit = code("rt/rt_transmit.hlsl");
    const std::string& clear = code("rt/rt_clear.hlsl");
    const std::string t = squash(transmit);
    const std::string c = squash(clear);
    // The shading branches (white space taken out: found by their code, whatever its layout): the water's opens on its
    // medium, the fall's follows it, the walls' close it.
    const std::string water_branch = between(t, "if(way_kind==kWayWater){constWaterMediummedium", "}elseif(foam){");
    const std::string foam_branch = between(t, "}elseif(foam){constWaterMediummedium", "}elseif(way_kind==kWayWalls){");
    // (Ice's branch follows the fall's: its rime and its cracks are its own colour. Ice is no water: rime and froth never meet.)
    const std::string clear_fall = between(c, "floatfall_matte=0.0f;", "}elseif(ice){");
    check(!water_branch.empty() && !foam_branch.empty() && !clear_fall.empty(),
          "shader guard: the water and fall branches are found");
    for (const char* paint : {"g_layer_base", "rt_clear_art", "rt_lin(", "layer.", "layer_base", "rt_water_paint"}) {
        check(water_branch.find(paint) == std::string::npos, "shader guard: rt_transmit's water branch multiplies no paint");
        check(foam_branch.find(paint) == std::string::npos, "shader guard: rt_transmit's fall branch multiplies no paint");
        check(clear_fall.find(paint) == std::string::npos, "shader guard: rt_clear's fall multiplies no paint");
    }
    check(water_branch.find("water_through(") != std::string::npos && water_branch.find("water_glow(") != std::string::npos,
          "shader guard: water is Beer-Lambert through its medium plus the medium's light");
    // A fall is water, white water and air apart (owner 12-17): its white water lit as foam within its water, the air
    // between its strands the view straight through, the mirror over its clear water alone.
    // Laid by its smooth shape, never its facets (owner 12-17: slats under Beach Bowl's lip); clear tinted water and white
    // ribbons by fall_water_light, no frosted body (owner 12-17: jelly), lit from both sides (fall_light: the cache's).
    check(t.find("FallWaterfall_w=(FallWater)0;[branch]if(fall){[branch]if(foam&&(g_items.Load(at+4u)&kItemAlphaTested)!=0u){fall_w=fall_flecks();}") != std::string::npos &&
              foam_branch.find("t=lerp(seen,fall_water_light(medium,seen,sheet,light,froth,fall_w.white,mirror),fall_w.water);") != std::string::npos &&
              t.find("returnlerp(water_,fall_aerated(m,kFallWhiteGreen)*froth,white);") != std::string::npos && t.find("fall_body_share") == std::string::npos &&
              t.find("rt_sharc_find_smooth(at,-n,") != std::string::npos && foam_branch.find("fall_opacity(") == std::string::npos &&
              foam_branch.find("g_sky_light") == std::string::npos,
          "shader guard: a fall's white water lies within its water, lit from both sides, and its gaps are air");
    check(clear_fall.find("fall_matte=1.0f-fall_mirror_share(fall_w);") != std::string::npos,
          "shader guard: rt_clear's fall mirror lies over its clear water alone");
    // TO-PEER Batch A: L = (1 - W) L_gap + W Q L_foam + W (1 - Q)[F L_mirror + (1 - F)(T L_behind + L_scatter)]. The
    // clear water passes (1 - F) into the sheet in rt_transmit, its F the same face's as rt_clear's; rt_clear adds the
    // mirror and takes nothing more from a fall's T; the sheet's optics are its kind's authored medium over its own way,
    // the medium's light (water_glow) not added again, no fixed tint or glow by its deep colour.
    check(foam_branch.find("constfloatmirror=meniscus_fresnel(saturate(-dot(n_eye,look)),ior,1.0e4f);") != std::string::npos &&
              t.find("constfloat3water_=(1.0f-mirror)*fall_sheet(seen,sheet,light);") != std::string::npos &&
              c.find("constfloat3keep_rgb=foam?float3(1.0f,1.0f,1.0f):1.0f-plunge-mirror_rgb;") != std::string::npos &&
              c.find("paths.fresnel=water&&rt_eye_under()?0.0f:water||foam?meniscus_fresnel(c,seen_ior,water?waterline_seen(int2(id.xy),guide.r):1.0e4f):f;") != std::string::npos,
          "shader guard: a fall's mirror and its sheet share its clear water once (energy kept)");
    const std::string sheet_fn = squash(function_body(transmit, "float3 fall_sheet("));
    check(sheet_fn.find("constfloat3pass_=exp(-sigma_t*max(sheet,0.0f));") != std::string::npos &&
              sheet_fn.find("returnpass_*seen+albedo*(1.0f-pass_)*light;") != std::string::npos &&
              squash(function_body(transmit, "float3 fall_sigma_a(")).find("g_fall.x*") != std::string::npos &&
              foam_branch.find("water_glow(") == std::string::npos && t.find("fall_tint") == std::string::npos &&
              t.find("kFallGlow=") == std::string::npos && t.find("deep.b-deep.g") == std::string::npos,
          "shader guard: a fall's sheet is its kind's authored medium over its own way, nothing laid by its deep colour");
    {
        // The authored media (water_plan.h fall_absorb, fall_scatter) over a strand's way, as fall_sheet reads them.
        const auto pass_of = [](const WaterOptics& o, float ratio, float way) {
            return std::exp(-(o.fall_absorb * ratio + o.fall_scatter) / kFallStrandWay * way);
        };
        const WaterOptics& lagoon = water_optics(WaterKind::Lagoon);
        const WaterOptics& fresh = water_optics(WaterKind::Fresh);
        const float green_depth = lagoon.fall_absorb + lagoon.fall_scatter;
        const float red_kept = pass_of(lagoon, lagoon.absorb.x, kFallStrandWay);
        check(green_depth >= 0.085f && green_depth <= 0.133f && red_kept >= 0.70f && red_kept <= 0.80f,
              "a lagoon's fall (Beach Bowl's) is its sea glass: green 0.085 to 0.133 deep at mid-sheet, red 70 to 80% kept");
        check(pass_of(fresh, fresh.absorb.x, kFallStrandWay) > 0.9f && pass_of(fresh, 1.0f, kFallStrandWay) > 0.97f,
              "a fresh fall (Honeyhive's) is clear water");
        check(pass_of(lagoon, lagoon.absorb.x, 0.0f) == 1.0f && pass_of(lagoon, 1.0f, 2.0f * kFallStrandWay) < pass_of(lagoon, 1.0f, kFallStrandWay),
              "a sheet's colour grows with its way and none is left as it thins to nothing");
        const std::string rt_frame = squash(strip_comments(shader_source("rt/rt_frame.hlsli")));
        check(rt_frame.find("float4g_fall;") != std::string::npos, "shader guard: the frame carries the kind's fall");
    }
    // A fall's ribs bend its way out against its smooth shape at full precision (rt_surface.hlsl g_shape), never the
    // guide's packed normal: its 1.5 degree steps stepped the refracted cliff edge under Beach Bowl's lip.
    check(t.find("constfloat3shape=rt_unoct(g_shape.Load(here));") != std::string::npos && t.find("rt_unpack_normal(guide.a)") == std::string::npos,
          "shader guard: a fall's shape is its smooth normal whole, not the guide's packed one");
    // Where a fall strikes the water below, its plunge's white water lies on that water, lit in T, with no mirror: the
    // receiving surface no longer meets the sheet at a hard line (Honeyhive's diagonal cut at its foot). It is its own share
    // of the pixel, whole, beside the liquid's: never mixed into what the mirror dims.
    {
        const std::string clear_t = squash(strip_comments(shader_source("rt/rt_clear.hlsl")));
        check(t.find("fall_plunge(") == std::string::npos &&
                  clear_t.find("constfloat3froth=(kPlungeAlbedo*plunge_waves*(1.0f-froth_sheet)+min(rt_lin(froth_layer.rgb),0.9f)*froth_sheet)*(sun*v+sky);") != std::string::npos &&
                  clear_t.find("constfloat3below=keep_rgb*under*film_dye+froth;") != std::string::npos &&
                  clear_t.find("under=lerp(under,kPlungeAlbedo") == std::string::npos &&
                  clear_t.find("constfloatstruck=water?fall_plunge(rt_wave_world(s.at)):0.0f;") != std::string::npos &&
                  clear_t.find("constfloatplunge_waves=saturate(struck+wave_foam*(1.0f-struck));") != std::string::npos &&
                  clear_t.find("constfloatmatte_share=foam?fall_matte:plunge;") != std::string::npos,
              "shader guard: a fall's plunge is white water on the water it strikes, mirrorless");
    }
    {
        const std::string waves = squash(strip_comments(shader_source("rt/rt_waves.hlsli")));
        const std::string of = squash(function_body(waves, "FallWaterfall_water_of("));
        // White water is streaks that run down with the water, more the farther it has fallen, and foam where it strikes;
        // never a white laid over the whole sheet (an even curtain with straight sides, Honeyhive, 12-22).
        check(of.find("w.air=f.jet?1.0f:1.0f-exp(-s/max(f.aeration_length,1.0f));") != std::string::npos &&
                  of.find("constfloatedge=lerp(kStreakLip,kStreakAir,w.air)-kStreakFoot*impact+kStreakSide*side*side*w.air;") != std::string::npos &&
                  of.find("w.white=streak*max(lerp(kStreakHeart,kStreakEdge,bright),kStreakEdge*impact);") != std::string::npos,
              "water: a fall's white is streaks, more the farther it has fallen, closing into foam at its foot");
        check(of.find("w.water=max(w.white,lerp(1.0f,kFallFilm*(1.0f-side),max(w.broken,side*w.air)));") != std::string::npos,
              "water: a torn fall is open between its streaks, and frays at its sides");
        // One smooth sheet (the owner, 12-23): no rows of streaks that all end at once, no edge of the river's bed behind it.
        check(waves.find("y=p.y+float((seed>>8u)&0xFFFFu)/65536.0f") != std::string::npos,
              "water: each strand of a fall begins at a time of its own");
        check(foam_branch.find("seen=fall_river(s.at,look,fp,seen,froth,fall_w.air);t=lerp(seen,") != std::string::npos,
              "water: behind a sheet below its lip stands the river it pours from");
        // Its face rougher as it takes up air and its sharp mirror gone to the sky's mean light, or it mirrors whole palm
        // trees as polished glass (the owner, 12-22).
        check(waves.find("returnlerp(lerp(kTracedLipRough,kFallStrandRough,w.broken),kFallAirRough,w.air*w.air);") != std::string::npos &&
                  squash(strip_comments(shader_source("rt/rt_clear.hlsl"))).find("r=lerp(r,rt_sky_mean(),kFallMirrorBroken*fall_w.air);") != std::string::npos,
              "water: a fall is clear at its lip and broken water below it, rough, holding no mirror of what stands about");
        const std::string seen_far = squash(strip_comments(shader_source("rt/rt_clear.hlsl")));
        check(seen_far.find("float3dir=reflect(look,normalize(lerp(n,shape_eye,slab?1.0f-kIceMirrorLean:kSeaFarCalm*far_sea)));") != std::string::npos &&
                  seen_far.find("constboolslab=mode==kOpticIce&&") != std::string::npos &&  // the other lean is the ice's alone
                  seen_far.find("r=lerp(r,rt_environment_sky(g_wrap,dir,kSeaFarRough),far_sea);") != std::string::npos,
              "water: far waves under a pixel leave the mirror's normal for the sky's blur, no white specks over the far sea");
        // A point outside a fall's span (above its lip, below its foot) is far off it: a sheet's corner near the lip of the
        // fall below took that lip's clear water by the plain sum (Honeyhive's diagonal wedge, owner 12-18).
        check(squash(waves).find("constfloatoff=max(across-half_width,0.0f)+kFallOffSpan*(max(-s,0.0f)+max(s-drop,0.0f));") !=
                  std::string::npos,
              "shader guard: a fall's frame is its own down to its foot, never the next fall's lip above that one's span");
    }
    // The sheet thins to nothing over the last kFallFootTaper of its impact, ending at its foot (the water's surface,
    // rt_fall_drop), wherever it is drawn: whole to its foot, a pool's angled face nearer cut it along a diagonal.
    check(t.find("fall_foot=1.0f-smoothstep(fp.drop-taper,fp.drop,fp.at.z);") != std::string::npos &&
              t.find("fall_foot*=lerp(1.0f,smoothstep(") != std::string::npos,
          "shader guard: a fall's sheet tapers to nothing at its foot, then fades in front of what is drawn there");
    check(t.find("constfloatfade=max(kFallFootFade*fp.thick,kShoreEdge*slack);") != std::string::npos,
          "shader guard: a fall fades where it meets what is drawn over its sheet's thickness, not a share of its drop "
          "(Honeyhive's bank cut its foot along a diagonal)");

    // Under water: the exact Fresnel (whole past the critical angle), R1, no Schlick taps.
    const std::string under = between(t, "if(from_under){", "#else");
    check(under.find("fresnel_dielectric(") != std::string::npos && under.find("decide_paths(") != std::string::npos &&
              under.find("rt_fresnel_seen(") == std::string::npos,
          "shader guard: under water the exact Fresnel with total internal reflection and R1");

    // Water bends what is under it by Snell's law (a ball of it is a lens), a channel is the pixel's own ring's and takes
    // no hand-written colour or lifted shadow.
    const std::string walk = squash(strip_comments(shader_source("rt/rt_transmit.hlsl")));
    check(walk.find("dir=straight?look:refract(look,water_bend_face(int2(id.xy),at,s,look,n,c_ior),1.0f/c_ior);") != std::string::npos &&
              walk.find("unbent") == std::string::npos && walk.find("kWaterWaveBend") == std::string::npos,
          "water: what lies under it is seen by Snell's law at its face, a ball of it a lens");
    const std::string bend = squash(function_body(strip_comments(shader_source("rt/rt_transmit.hlsl")), "float3 water_bend_face("));
    // What lies under it is not torn: the waves that would throw a look farther over the bed than they are long are left out. The throw a
    // slope makes, against Snell's law worked out about the face: 0.25 of the depth straight down, 2.3 along the water.
    check(bend.find("constfloatgain=(1.0f-ca/(ior*ct))/(ct*ct);") != std::string::npos &&
              bend.find("constfloatwidth=kBendThrown*thrown*sqrt(kSeaSteep*dot(share*share,sea_whole(words)));") != std::string::npos &&
              shader_constant(strip_comments(shader_source("rt/rt_transmit.hlsl")), "kBendThrown")[0] >= 1.0f,
          "water: the face it bends by is without the waves that would fold the view of the bed");
    const auto thrown = [](double look, double slope) {  // where the bent look meets a bed one unit under the face, by the face's slope
        const double turn = std::atan(slope), to_face = look + turn, bent = std::asin(std::sin(to_face) / 1.333) - turn;
        return std::tan(bent);
    };
    for (const double look : {0.0, 0.5, 1.0, 1.3, 1.5}) {
        const double ca = std::cos(look), ct = std::sqrt(1.0 - (1.0 - ca * ca) / (1.333 * 1.333)), gain = (1.0 - ca / (1.333 * ct)) / (ct * ct);
        const double step = 1e-4, found = std::abs(thrown(look, step) - thrown(look, -step)) / (2.0 * step);
        check(std::abs(gain - found) < 0.01 * found, "water: how far a slope throws a look over its bed is Snell's law's");
        check(!(std::abs(1.0 - 1.0 / 1.333 - found) < 0.01 * found) || look == 0.0, "water: planted: the throw straight down taken for every look is refused");
    }
    check(walk.find("if(ring_on_rail(rt_item_ring(at))){") != std::string::npos && walk.find("rail_water(") == std::string::npos &&
              walk.find("kTubeBody") == std::string::npos && walk.find("kTubeBedLit") == std::string::npos &&
              walk.find("kTubeTint") == std::string::npos &&
              squash(strip_comments(shader_source("rt/rt_clear.hlsl"))).find("kRailMirror") == std::string::npos,
          "water: a channel is its own ring's, clear as the stage's water, with no colour written for it");
    // The light a water body scatters back weighs the sun by its height over the stage's water, and comes in from above
    // all along the way, not through the face looked through: by that face's own normal a ring's side wall and far rim,
    // seen along the water, had the sky's light alone and drew a nearly black band.
    {
        const std::string glow = squash(function_body(strip_comments(shader_source("rt/rt_transmit.hlsl")), "float3 water_glow("));
        check(glow.find("constfloat3about=max(g_sky_light.rgb,0.0f)+max(g_sun_light.rgb,0.0f)*lerp(float3(1.0f,1.0f,1.0f),sun_v,level)*(sunlit*max(rt_sun_into_water(),kSunInWaterLeast));") !=
                      std::string::npos &&
                  glow.find("water_entry(mu)") == std::string::npos,
              "water: a long way through a side wall or a far rim is lit by the water's top, never a black band");
    }
    // A sheet of white the game blends over still water (a water row with a body: Freezeflame's ice slide) lies on the
    // water's pixel as froth by the alpha the game blends it by: drawn as a clear pane it took the pixel from the water
    // and the slide read as dark deep water.
    {
        const std::string froth_clear = squash(strip_comments(shader_source("rt/rt_clear.hlsl")));
        const std::string surface = squash(strip_comments(shader_source("rt/rt_surface.hlsl")));
        check(surface.find("constfloatfroth=second&&class_==kClassWater?rt_optics(at).body:0.0f;") != std::string::npos &&
                  froth_clear.find("constfloatplunge=saturate(plunge_waves+froth_sheet*(1.0f-plunge_waves));") != std::string::npos &&
                  froth_clear.find("min(rt_lin(froth_layer.rgb),0.9f)*froth_sheet)*(sun*v+sky);") != std::string::npos,
              "water: a white sheet blended over still water is froth on it, by its own alpha, never a pane in its place");
    }
    check(walk.find("dir=gem_sheet?look:refract(look,n,1.0f/seen_ior);") != std::string::npos && walk.find("water_body?dir:") == std::string::npos &&
              walk.find("max(g_sun_light.rgb,0.0f)*sun_v+rt_grid_light_whole(s.at,n_eye,0xFFFFFFFFu,rt_clear_lamp_rays(true)));") != std::string::npos,
          "water: a ball of it bends the look in and out and takes the lamps' light");
    check(walk.find(":water_body&&!rt_eye_under()?kGlobeIor:") != std::string::npos,
          "water: a globe is a hollow shell, so what it holds is seen upright and in its place");
    check(squash(strip_comments(shader_source("rt/rt_transmit.hlsl"))).find("kGlobeIor=1.0f;") != std::string::npos, "water: a globe turns the look nowhere");
    check(walk.find("if(!rt_eye_under()&&ring_on_rail(rt_item_ring(at))){t=channel_water(t,seen);if(ring_is_slide(rt_item_ring(at))){") != std::string::npos &&
              squash(strip_comments(shader_source("rt/rt_clear.hlsl"))).find("r=channel_water(r,rt_sky_mean());") != std::string::npos &&
              squash(strip_comments(shader_source("water/water_meniscus.hlsli"))).find("kChannelTint=0.18f,kChannelLeast=0.75f;") != std::string::npos,
          "water: a channel is a slight cyan and never darker than three quarters of what stands behind it");
    check(walk.find("froth=max(sun_lit,round_)*(0.5f+0.5f*max(facing,0.0f))+sky+lamps;") != std::string::npos,
          "water: froth takes no more light than a white thing there");

    // What each pass must carry.
    check(t.find("#include\"../water/water_meniscus.hlsli\"") != std::string::npos, "shader guard: rt_transmit shares the waterline");
    check(t.find("dir=normalize(lerp(look,fall_refract(look,n,shape_eye,c_ior),fall_w.water));") != std::string::npos &&
              t.find(":(water||foam?kRtWaterIor:1.5f);") != std::string::npos,
          "shader guard: a fall's view bent by its flowing face (fall_refract with the flow normal), by its water alone");
    check(t.find("clear_medium(") != std::string::npos && t.find("water_light(") != std::string::npos,
          "shader guard: rt_transmit's medium is the shared clear water's");
    check(t.find("inside_segments=rt_part_ultra(kPartTransmit)?kPanesHigh:rt_part(kPartTransmit)>=2u?kPanesLow:1u;") != std::string::npos,
          "shader guard: one pane on Low, two on Medium and High, four on Ultra");
    check(c.find("meniscus_fresnel(") != std::string::npos && c.find("decide_paths(") != std::string::npos &&
              c.find("fall_sheet_roughness(fall_w)") != std::string::npos && c.find("fall_roughness(") == std::string::npos,
          "shader guard: rt_clear's meniscus, R1 and the fall's roughness by its tearing, not its white water");
    // The flow is laid in launch time: the water at s below the lip left it (sqrt(v0^2 + 2 g s) - v0) / g ago, so it
    // gathers speed down the fall and never restarts (no two-phase blend, no period).
    const std::string waves_text = code("rt/rt_waves.hlsli");
    const std::string launch = squash(function_body(waves_text, "float fall_launch("));
    const std::string fall_t = squash(function_body(waves_text, "float fall_time("));
    check(fall_t.find("(sqrt(v0*v0+2.0f*kWaterGravity*max(s,0.0f))-v0)/kWaterGravity") != std::string::npos &&
              launch.find("f.v0*f.launched") != std::string::npos &&
              squash(function_body(waves_text, "FallPlace fall_place(")).find("f.launched=g_stage.z-fall_time(f.at.z,f.v0);") != std::string::npos,
          "shader guard: the falls' face flows in launch time, gathering speed as a body falls");
    check(waves_text.find("flow_phases(") == std::string::npos && waves_text.find("kFallFlowPeriod") == std::string::npos,
          "shader guard: no two-phase restart on the falls (no period to see)");
    // The ribs and the filaments lie in their fall's own frame, the same for every pixel of it: laid by the pixel's own
    // normal from the world's origin, a bend of the sheet packed them into lines that stood still in the picture.
    const std::string field = squash(function_body(code("rt/rt_waves.hlsli"), "float3 fall_field("));
    check(field.find("constFallPlacef=fall_place(at);") != std::string::npos &&
              field.find("fall_rest_slope(float2(f.at.x,launch),") != std::string::npos &&
              field.find("fall_rest_slope(float2(f.at.y,launch)+") != std::string::npos && field.find("cross(") == std::string::npos,
          "shader guard: the falls' ribs lie in their fall's own frame");
    const std::string surface_pass = squash(code("rt/rt_surface.hlsl"));
    check(surface_pass.find("#defineNEBULA_RT_FALLS1") != std::string::npos && surface_pass.find("fall_field(at_world,n_world,pixel,variance)") != std::string::npos,
          "shader guard: the surface pass reads the stage's falls");
    // The falls' list is an image of the passes' SRV table (t5-t20 are texture views: a buffer there is the wrong
    // descriptor on Vulkan and a mismatched null view on Direct3D 12), at t8 where rt_walk binds it (patch w2-02).
    const std::string waves = squash(code("rt/rt_waves.hlsli"));
    check(waves.find("Texture2D<float4>g_falls:register(t8);") != std::string::npos &&
              waves.find("StructuredBuffer<WaterFall>") == std::string::npos &&
              waves.find("staticconstuintkFallsMost=32u;") != std::string::npos && kRtFallsMost == 32 && kRtFallTexels == 4,
          "shader guard: the falls are a Texture2D at t8, four texels a fall, at most kRtFallsMost");
    check(waves.find("max(length(sheet-across_unit*dot(sheet,across_unit))-c.w,0.0f)") != std::string::npos,
          "shader guard: a point within a sheet's bow is on it");
    const std::string place = squash(function_body(code("rt/rt_waves.hlsli"), "FallPlace fall_place("));
    check(place.find("i<(width<4u?0u:min(count,kFallsMost));") != std::string::npos &&
              place.find("f.launched=g_stage.z-dot(p,up)/kJetSpeed;f.jet=true;") != std::string::npos &&
              place.find("g_falls.Load(int3(3,int(i),0));") != std::string::npos && place.find("f.thick=max(d.z,kFallThinnest);") != std::string::npos,
          "shader guard: with no fall near, falling water is a jet that rises; bound, a fall takes its own fourth texel");

    // The optics library's own invariants, in its code.
    const std::string& optics = code("water/water_optics.hlsli");
    check(squash(function_body(optics, "float fresnel_dielectric(")).find("if(sin_t2>=1.0f){return1.0f;}") != std::string::npos,
          "shader guard: fresnel_dielectric is whole past the critical angle");
    const std::string pane = squash(function_body(optics, "PaneChoice choose_pane("));
    check(pane.find("c.fallback=r_part+t_part;") != std::string::npos && pane.find("c.fallback=t_part;") != std::string::npos &&
              pane.find("c.fallback=r_part;") != std::string::npos &&
              count_of(pane, "c.fallback=float3(0.0f,0.0f,0.0f);") == 1,
          "shader guard: R1's branches not followed take their prefiltered light, never zero");
    const std::string medium = squash(function_body(optics, "ClearMedium clear_medium("));
    check(medium.find("s.r=min(s.r,red_most);") != std::string::npos && medium.find("a.r=min(a.r,red_most-s.r);") != std::string::npos &&
              medium.find("a.b=max(a.b,blue_least-s.b);") != std::string::npos &&
              medium.find("constfloatscale=green_t/(1.0f+pak_s.y/pak_a.y);") != std::string::npos,
          "shader guard: the clear water's medium never murkier or bluer than the calibrated water");
    const std::string decide = squash(function_body(optics, "PathDecision decide_paths("));
    check(decide.find("reflect_part>=kPathCut*total") != std::string::npos &&
              decide.find("refract_part>=kPathCut*total") != std::string::npos &&
              decide.find("d.reflection_fallback=p.reflect_prefiltered;") != std::string::npos,
          "shader guard: R1 cuts on the expected contribution");

    // The shared numbers: the shader library against the C++ twins and rt_common's calibrated water.
    const std::string common = strip_comments(shader_source("rt/rt_common.hlsli"));
    const std::string water_common = strip_comments(shader_source("water/water_common.hlsli"));
    check(same1(shader_constant(optics, "kPathCut"), kPathCut), "shader guard: kPathCut equal");
    check(same1(shader_constant(optics, "kScatterG"), kScatterG), "shader guard: kScatterG equal");
    check(same1(shader_constant(optics, "kMeniscusPixels"), kMeniscusPixels), "shader guard: kMeniscusPixels equal");
    check(same1(shader_constant(optics, "kFallRoughnessLip"), kFallRoughnessLip) &&
              same1(shader_constant(optics, "kFallRoughnessAerated"), kFallRoughnessAerated) &&
              same1(shader_constant(optics, "kFallOpacityLip"), kFallOpacityLip) &&
              same1(shader_constant(optics, "kFallOpacityAerated"), kFallOpacityAerated),
          "shader guard: the falls' roughness 0.05 -> 0.5 and opacity 0.2 -> 0.9 equal");
    check(same1(shader_constant(optics, "kFallAerationLength"), kFallAerationLength) &&
              same1(shader_constant(optics, "kFallFlowPeriod"), kFallFlowPeriod) &&
              same1(shader_constant(optics, "kFallFlowSpeed"), kFallFlowSpeed),
          "shader guard: the falls' aeration length and flow equal");
    check(same1(shader_constant(optics, "kPanesLow"), static_cast<float>(kPanesLow)) &&
              same1(shader_constant(optics, "kPanesHigh"), static_cast<float>(kPanesHigh)),
          "shader guard: the panes equal");
    check(same3(shader_constant(optics, "kClearAbsorbRatio"), kClearAbsorbRatio) &&
              same1(shader_constant(optics, "kClearParticleWays"), kClearParticleWays) &&
              same3(shader_constant(optics, "kWaterDeepBody"), kWaterDeepBody),
          "shader guard: the calibrated water is the sea's (water_plan.h kWaterOptics)");
    // The tracer's water is its stage's kind's, from its frame; with none sent, the sea's own numbers.
    const std::string ratio = squash(function_body(common, "float3 rt_water_ratio("));
    const std::string body = squash(function_body(common, "float3 rt_water_body("));
    const std::string ways = squash(function_body(common, "float rt_water_particle_ways("));
    check(ratio.find("g_water_absorb.xyz:float3(0.154f,0.0565f,0.0226f)/0.0565f") != std::string::npos &&
              body.find("g_water_body.rgb:") != std::string::npos && ways.find("g_water_body.w:8.0f") != std::string::npos &&
              kWaterOptics[0].absorb.x == 0.154f / 0.0565f && kWaterOptics[0].particle_ways == 8.0f,
          "shader guard: the tracer's water is its frame's kind, the sea's where none is sent");
    for (const char* stale : {"kWaterAbsorb", "kWaterBody", "kWaterScatterWay"}) {
        check(common.find(stale) == std::string::npos, "shader guard: no fixed water colour is left in rt_common");
    }
    check(same1(shader_constant(water_common, "kWaterIor"), kWaterIor), "shader guard: water's index equal");
    std::printf("shader guard: %zu files, %zu forbidden names, water/fall branches %zu/%zu/%zu chars\n", sources.size(),
                std::size(forbidden), water_branch.size(), foam_branch.size(), clear_fall.size());
}

// ---------------------------------------------------------------------------------------------------------------
// The optics' twins: total internal reflection, R1's never-zero fallback over the panes, the clear water's medium
// (clearer, never bluer), the falls' two-phase flow and aeration, the view bent by the flow.

// The owner's water by its place (12-17): a lagoon's clear shallows with a cyan-blue that grows with the way, a fresh
// stream's clear with no sea colour; each from one table, named by rt_stages.tsv's word.
void test_water_kinds() {
    WaterKind kind = WaterKind::Sea;
    check(water_kind_named("LAGOON", kind) && kind == WaterKind::Lagoon && water_kind_named("fresh", kind) && kind == WaterKind::Fresh &&
              !water_kind_named("ocean", kind) && kind == WaterKind::Fresh && !water_kind_named("", kind),
          "water kinds: named in any case, an unknown word refused");
    const float clear_way = 6000.0f;
    const auto through = [&](WaterKind k, float way) {
        const ClearMedium m = clear_medium({}, {}, clear_way, false, water_optics(k));
        return Vec3{std::exp(-(m.sigma_a.x + m.sigma_s.x) * way), std::exp(-(m.sigma_a.y + m.sigma_s.y) * way),
                    std::exp(-(m.sigma_a.z + m.sigma_s.z) * way)};
    };
    const auto blue_over_green = [](Vec3 c) { return c.z / std::max(c.y, 1e-6f); };
    // Knee-deep (40 units down and back): every kind nearly colourless. Three metres: a lagoon's blue over its green.
    for (const WaterKind k : {WaterKind::Sea, WaterKind::Lagoon, WaterKind::Fresh}) {
        const Vec3 shallow = through(k, 80.0f);
        check(shallow.x > 0.70f && shallow.y > 0.94f && shallow.z > 0.94f, "water kinds: shallows stay clear");
    }
    const Vec3 lagoon = through(WaterKind::Lagoon, 600.0f), sea = through(WaterKind::Sea, 600.0f), fresh = through(WaterKind::Fresh, 600.0f);
    std::printf("water kinds: 3 m down and back: lagoon %.3f %.3f %.3f, sea %.3f %.3f %.3f, fresh %.3f %.3f %.3f\n", lagoon.x, lagoon.y,
                lagoon.z, sea.x, sea.y, sea.z, fresh.x, fresh.y, fresh.z);
    check(blue_over_green(lagoon) > 1.05f && blue_over_green(sea) > 1.05f && blue_over_green(fresh) > 1.05f, "water kinds: no water turns green with the way");
    // Deep water with nothing behind it (water_plan.h kClearDeep): a deep blue-cyan, never black, never pale (the owner, 12-23). Planted: the water's own
    // backscatter alone (TearDrop's black ball), the pale cyan that lay over every ground, a green-teal, a blue.
    const auto deep_cyan = [](Vec3 d) { return d.z >= 1.4f * d.y && d.z <= 1.8f * d.y && d.y > 6.0f * d.x && d.y >= 0.08f && d.z <= 0.26f; };
    for (const WaterKind k : {WaterKind::Sea, WaterKind::Lagoon, WaterKind::Fresh, WaterKind::Cave, WaterKind::Still}) {
        check(deep_cyan(water_optics(k).deep), "water kinds: deep water is a deep blue-cyan");
    }
    check(!deep_cyan({0.0048f, 0.029f, 0.038f}) && !deep_cyan({0.070f, 0.560f, 0.740f}) && !deep_cyan({0.012f, 0.200f, 0.200f}) && !deep_cyan({0.010f, 0.080f, 0.240f}),
          "water kinds: planted: black, pale, green and blue water are refused");
    check(water_optics(WaterKind::Still).hue == 1.0f && water_optics(static_cast<WaterKind>(9)).absorb.x == kClearAbsorbRatio.x,
          "water kinds: a ball of still water holds a slight cyan as every water does; a kind out of the table the sea's");
}

void test_optics_twins() {
    // Snell's window and total internal reflection.
    const float critical = std::acos(snell_window_cos(kWaterIor)) * 180.0f / kPi;
    check(std::fabs(critical - 48.61f) < 0.02f, "optics: Snell's window edge at 48.6 degrees");
    int tir_wrong = 0;
    for (int tenth = 0; tenth < 900; ++tenth) {
        const float deg = 0.1f * static_cast<float>(tenth);
        const float f = fresnel_dielectric(std::cos(deg * kPi / 180.0f), kWaterIor, 1.0f);
        const bool past = deg > critical + 0.01f;
        const bool inside = deg < critical - 0.01f;
        tir_wrong += (past && f != 1.0f) || (inside && f >= 1.0f) ? 1 : 0;
        const float from_air = fresnel_dielectric(std::cos(deg * kPi / 180.0f), 1.0f, kWaterIor);
        tir_wrong += from_air >= 1.0f ? 1 : 0;
    }
    check(tir_wrong == 0, "optics: F = 1 past 48.6 degrees from below, under 1 inside it and from air");
    Vec3 bent;
    check(!refract_dielectric(normalize(Vec3{std::sin(0.9f), 0.0f, std::cos(0.9f)}), {0.0f, 0.0f, -1.0f}, kWaterIor, bent),
          "optics: no refraction out past the critical angle");

    // R1 over the panes: the branches' expectation is the whole pixel's (unbiased), the cut branch's prefiltered light
    // is kept (never zero), a walk out of panes takes both prefiltered.
    std::mt19937 rng(20261213u);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    int biased = 0;
    int zeroed = 0;
    for (int k = 0; k < 400; ++k) {
        const float f = k % 7 == 0 ? 1.0f : unit(rng);
        const Vec3 r{4.0f * unit(rng), 4.0f * unit(rng), 4.0f * unit(rng)};
        const Vec3 t = k % 5 == 0 ? Vec3{0.01f * unit(rng), 0.01f, 0.01f} : Vec3{4.0f * unit(rng), 4.0f * unit(rng), 4.0f * unit(rng)};
        const Vec3 whole = r * f + t * (1.0f - f);
        Vec3 mean{};
        constexpr int kStrata = 2000;
        for (int j = 0; j < kStrata; ++j) {
            const float xi = (static_cast<float>(j) + 0.5f) / kStrata;
            const PaneChoice c = choose_pane(f, r, t, xi, 1);
            const Vec3 traced = c.reflect ? r : t;   // a traced branch that finds what its prefiltered light holds
            mean = mean + (c.fallback + traced * c.weight) * (1.0f / kStrata);
        }
        biased += std::fabs(luminance(mean) - luminance(whole)) > 0.01f * luminance(whole) + 1e-6f ? 1 : 0;
        const PaneChoice out = choose_pane(f, r, t, 0.5f, 0);
        zeroed += luminance(whole) > 0.0f && luminance(out.fallback) <= 0.0f ? 1 : 0;
        biased += out.traced || std::fabs(luminance(out.fallback) - luminance(whole)) > 1e-5f * luminance(whole) + 1e-7f ? 1 : 0;
    }
    check(biased == 0, "R1 panes: the branches' expectation is the pixel's whole light");
    check(zeroed == 0, "R1 panes: out of panes, both branches' prefiltered light");
    const PaneChoice night = choose_pane(0.02f, {0.01f, 0.01f, 0.01f}, {2.0f, 2.0f, 2.0f}, 0.3f, 1);
    check(night.traced && !night.reflect && luminance(night.fallback) > 0.0f &&
              std::fabs(luminance(night.fallback) - 0.02f * 0.01f) < 1e-6f,
          "R1 panes: the mirror under 5% takes its prefiltered light, never zero");

    // The clear water's medium: green extinction the calibrated water's (never murkier), red never over and blue never
    // under it (never bluer), whatever the pak gives; with none, the calibrated water exactly.
    const float clear_way = 2200.0f;
    const float green_t = (1.0f + 1.0f / kClearParticleWays) / clear_way;
    const float red_most = (kClearAbsorbRatio.x + 1.0f / kClearParticleWays) / clear_way;
    const float blue_least = (kClearAbsorbRatio.z + 1.0f / kClearParticleWays) / clear_way;
    const ClearMedium calibrated = clear_medium({}, {}, clear_way, false);
    check(std::fabs(calibrated.sigma_a.y - 1.0f / clear_way) < 1e-9f &&
              std::fabs(calibrated.sigma_s.x - 1.0f / kClearParticleWays / clear_way) < 1e-9f &&
              std::fabs(calibrated.sigma_a.x - kClearAbsorbRatio.x / clear_way) < 1e-9f,
          "clear medium: none given is the calibrated water (rt_water_view's)");
    const Vec3 sea_a = Vec3{0.2224f, 0.0565f, 0.0092f} * (1.0f / 100.0f);
    const Vec3 sea_s = Vec3{0.010f, 0.012f, 0.015f} * (1.0f / 100.0f);
    struct Case {
        Vec3 a, s;
    };
    std::vector<Case> cases = {{sea_a, sea_s},
                               {sea_a, Vec3{0.020f, 0.025f, 0.030f} * 0.01f},
                               {Vec3{0.05f, 0.0565f, 0.0001f} * 0.01f, Vec3{0.0f, 0.0f, 0.0f}},        // a blue-clear water
                               {Vec3{1.0f, 0.0565f, 0.0092f} * 0.01f, Vec3{0.5f, 0.001f, 0.0f} * 0.01f},  // red-heavy particles
                               {Vec3{0.2f, 0.2f, 0.2f}, Vec3{0.0f, 0.0f, 0.3f}}};
    for (int k = 0; k < 200; ++k) {
        cases.push_back({{unit(rng) * 0.01f, 0.0005f + unit(rng) * 0.01f, unit(rng) * 0.01f},
                         {unit(rng) * 0.005f, unit(rng) * 0.005f, unit(rng) * 0.005f}});
    }
    int murkier = 0;
    int bluer = 0;
    for (const Case& cs : cases) {
        const ClearMedium m = clear_medium(cs.a, cs.s, clear_way, true);
        const Vec3 ext = m.sigma_a + m.sigma_s;
        murkier += std::fabs(ext.y - green_t) > 1e-6f * green_t ? 1 : 0;
        bluer += ext.x > red_most * (1.0f + 1e-5f) || ext.z < blue_least * (1.0f - 1e-5f) ? 1 : 0;
        bluer += m.sigma_a.x < -1e-12f || m.sigma_s.x < -1e-12f ? 1 : 0;
    }
    check(murkier == 0, "clear medium: no pak medium reads murkier than the calibrated water");
    check(bluer == 0, "clear medium: no pak medium reads bluer (red extinction never over, blue never under)");
    const ClearMedium sea = clear_medium(sea_a, sea_s, clear_way, true);
    const Vec3 seen = {std::exp(-(sea.sigma_a.x + sea.sigma_s.x) * clear_way), std::exp(-(sea.sigma_a.y + sea.sigma_s.y) * clear_way),
                       std::exp(-(sea.sigma_a.z + sea.sigma_s.z) * clear_way)};
    std::printf("clear medium: the sea at 2200 through one clear way %.4f %.4f %.4f (calibrated %.4f %.4f %.4f)\n", seen.x, seen.y,
                seen.z, std::exp(-(calibrated.sigma_a.x + calibrated.sigma_s.x) * clear_way),
                std::exp(-(calibrated.sigma_a.y + calibrated.sigma_s.y) * clear_way),
                std::exp(-(calibrated.sigma_a.z + calibrated.sigma_s.z) * clear_way));

    // The falls' flow: the weights a partition of one, each phase advected at the flow's speed and reset only at its
    // weight's zero, the field never frozen.
    const Vec2 flow{0.0f, kFallFlowSpeed};
    const float dt = 1.0f / 240.0f;
    int flow_wrong = 0;
    FlowPhases last = flow_phases(flow, 0.0f, kFallFlowPeriod);
    for (int i = 1; i <= 240 * 12; ++i) {
        const float time = static_cast<float>(i) * dt;
        const FlowPhases f = flow_phases(flow, time, kFallFlowPeriod);
        flow_wrong += f.weight0 < 0.0f || f.weight0 > 1.0f ? 1 : 0;
        const float step0 = f.offset0.y - last.offset0.y;
        const float step1 = f.offset1.y - last.offset1.y;
        // Advected at the flow's speed, or reset (a jump back of a period's travel) while its weight is near zero.
        const float travel = kFallFlowSpeed * dt;
        const auto phase_ok = [&](float step, float weight_now, float weight_last) {
            if (std::fabs(step - travel) < 1e-2f * travel + 2e-3f) {
                return true;
            }
            return std::fabs(step - (travel - kFallFlowSpeed * kFallFlowPeriod)) < 0.05f && weight_now + weight_last < 2.0f * dt / kFallFlowPeriod * 2.0f + 1e-3f;
        };
        flow_wrong += phase_ok(step0, f.weight0, last.weight0) ? 0 : 1;
        flow_wrong += phase_ok(step1, 1.0f - f.weight0, 1.0f - last.weight0) ? 0 : 1;
        last = f;
    }
    check(flow_wrong == 0, "falls' flow: two phases at the flow's speed, each reset only at its weight's zero");

    // The view through a fall bent by its flow-advected face: a flat face bends nothing; a rib's tilt bends it; the bend
    // moves down the sheet with the flow (the background warps with the flow), and changes over time.
    const Vec3 sheet{0.0f, 0.0f, 1.0f};        // toward the eye
    const Vec3 look = normalize(Vec3{0.1f, -0.2f, -1.0f});
    const Vec3 flat = fall_refract(look, sheet, sheet, kWaterIor);
    check(length(flat - look) < 1e-5f, "falls: a flat sheet bends nothing");
    const auto face = [&](float s_along, float offset) {
        // A rib pattern at rest along the sheet, carried down by the phase's offset.
        const float u = s_along - offset;
        return normalize(sheet + Vec3{0.25f * std::sin(0.031f * u), 0.15f * std::cos(0.017f * u), 0.0f});
    };
    const float t0 = 0.31f;
    const FlowPhases p0 = flow_phases(flow, t0, kFallFlowPeriod);
    const FlowPhases p1 = flow_phases(flow, t0 + 0.05f, kFallFlowPeriod);
    const float s_here = 120.0f;
    const Vec3 bent_now = fall_refract(look, face(s_here, p0.offset0.y), sheet, kWaterIor);
    const Vec3 bent_later_same_place = fall_refract(look, face(s_here, p1.offset0.y), sheet, kWaterIor);
    const Vec3 bent_later_moved = fall_refract(look, face(s_here + (p1.offset0.y - p0.offset0.y), p1.offset0.y), sheet, kWaterIor);
    check(length(bent_now - look) > 1e-3f, "falls: the flow's face bends the view through");
    check(length(bent_later_same_place - bent_now) > 1e-3f, "falls: the bend at a place changes as the water falls");
    check(length(bent_later_moved - bent_now) < 1e-5f && std::fabs(p1.offset0.y - p0.offset0.y - kFallFlowSpeed * 0.05f) < 1e-2f,
          "falls: the bend moves down the sheet at the flow's speed");
    // How far the view bends, by two independent rules. A thin prism: at normal incidence a face turned by theta and
    // its back mirrored over the sheet make a wedge of 2 theta, which turns light by (ior - 1) 2 theta (to third order).
    // And Snell's law at each face, written here on its own: in by the face, out by the back.
    float prism_worst = 0.0f;
    for (int i = 1; i <= 20; ++i) {
        const float theta = 0.002f * static_cast<float>(i);
        const Vec3 rib = normalize(Vec3{std::sin(theta), 0.0f, std::cos(theta)});
        const Vec3 out = fall_refract(Vec3{0.0f, 0.0f, -1.0f}, rib, sheet, kWaterIor);
        const float turned = std::atan2(std::hypot(out.x, out.y), -out.z);   // acos near 1 loses the small angle
        const float expected = (kWaterIor - 1.0f) * 2.0f * theta;
        prism_worst = std::max(prism_worst, std::fabs(turned - expected) / expected);
    }
    check(prism_worst < 0.02f, "falls: a rib turns the view as a thin prism of twice its tilt, (ior - 1) 2 theta");
    const auto snell = [](Vec3 d, Vec3 face, float eta, Vec3& t) {
        const float cos_i = -dot(d, face);
        const float k = 1.0f - eta * eta * (1.0f - cos_i * cos_i);
        if (k < 0.0f) {
            return false;
        }
        t = d * eta + face * (eta * cos_i - std::sqrt(k));
        return true;
    };
    float snell_worst = 0.0f;
    std::uint32_t seed = 12345u;
    const auto unit_rand = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 8) / 16777216.0f;
    };
    for (int i = 0; i < 500; ++i) {
        const Vec3 face_n = normalize(sheet + Vec3{0.6f * (unit_rand() - 0.5f), 0.6f * (unit_rand() - 0.5f), 0.0f});
        const Vec3 view = normalize(Vec3{0.8f * (unit_rand() - 0.5f), 0.8f * (unit_rand() - 0.5f), -1.0f});
        const Vec3 back = normalize(sheet * (2.0f * dot(face_n, sheet)) - face_n);
        Vec3 in;
        Vec3 out;
        Vec3 expected = view;
        if (snell(view, face_n, 1.0f / kWaterIor, in) && snell(normalize(in), back, kWaterIor, out)) {
            expected = normalize(out);
        }
        snell_worst = std::max(snell_worst, length(fall_refract(view, face_n, sheet, kWaterIor) - expected));
    }
    check(snell_worst < 1e-5f, "falls: the view through is Snell's law in by the face, out by its mirrored back");

    // Aeration down a fall.
    check(fall_aeration(0.0f, kFallAerationLength) == 0.0f &&
              std::fabs(fall_aeration(kFallAerationLength, kFallAerationLength) - (1.0f - std::exp(-1.0f))) < 1e-6f &&
              fall_aeration(10.0f * kFallAerationLength, kFallAerationLength) > 0.9999f,
          "falls: a(s) = 1 - exp(-s / L_a)");
    bool monotone = true;
    for (int i = 1; i < 100; ++i) {
        monotone = monotone && fall_aeration(10.0f * i, 400.0f) > fall_aeration(10.0f * (i - 1), 400.0f);
    }
    check(monotone, "falls: aeration grows down the sheet");
    check(std::fabs(fall_roughness(0.0f) - 0.05f) < 1e-7f && std::fabs(fall_roughness(1.0f) - 0.5f) < 1e-7f &&
              std::fabs(fall_opacity(0.0f) - 0.2f) < 1e-7f && std::fabs(fall_opacity(1.0f) - 0.9f) < 1e-7f,
          "falls: roughness 0.05 -> 0.5, opacity 0.2 -> 0.9");
}

// ---- The GPU pass (water_gpu_pass.h, W3 pillar 4).

// The device the tests record on: every call in order, what each made, and what it was given.
struct RecordedOp {
    enum class Kind { Dispatch, Signal, Wait, Acquire, UavToRead } kind = Kind::Dispatch;
    WaterQueue queue = WaterQueue::Graphics;
    WaterProgram program = WaterProgram::FftRows;
    WaterBinds binds;
    std::array<std::uint32_t, 3> groups{};
    std::uint64_t value = 0;
    GraphicsPhase before = GraphicsPhase::TlasBuild;
    std::vector<WaterHandle> handles;
};
RecordedOp barrier_op(RecordedOp::Kind kind, std::uint64_t value, GraphicsPhase before, std::span<const WaterHandle> handles) {
    RecordedOp op;
    op.kind = kind;
    op.value = value;
    op.before = before;
    op.handles.assign(handles.begin(), handles.end());
    return op;
}
class RecordingDevice final : public WaterGpuDevice {
public:
    bool async = true, separate = true;
    std::vector<RecordedOp> ops;
    std::map<WaterHandle, WaterImageDesc> images;
    std::map<WaterHandle, std::uint64_t> buffers;
    std::map<WaterHandle, std::vector<std::uint8_t>> filled;
    std::set<WaterHandle> freed;
    std::uint32_t made = 0;
    bool refuse = false;        // makes no image
    std::uint32_t refused = 0;
    bool async_compute() const noexcept override { return async; }
    bool separate_families() const noexcept override { return separate; }
    WaterHandle make_image(const WaterImageDesc& d) override {
        if (refuse) {
            ++refused;
            return kNoWaterHandle;
        }
        images[next_] = d;
        ++made;
        return next_++;
    }
    WaterHandle make_filled_image(const WaterImageDesc& d, std::span<const std::uint8_t> texels) override {
        const std::uint64_t want = std::uint64_t{d.width} * d.height * (d.dim == WaterDim::Tex3D ? d.depth : d.layers) * water_format_bytes(d.format);
        if (texels.size() != want) {
            return kNoWaterHandle;
        }
        filled[next_].assign(texels.begin(), texels.end());
        return make_image(d);
    }
    WaterHandle make_buffer(std::uint64_t bytes, const char*) override {
        buffers[next_] = bytes;
        ++made;
        return next_++;
    }
    WaterHandle make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name) override {
        filled[next_].assign(bytes.begin(), bytes.end());
        return make_buffer(bytes.size(), name);
    }
    void free(WaterHandle h) noexcept override { freed.insert(h); }
    const void* view_of(WaterHandle image, std::uint32_t& format) override {
        const auto it = images.find(image);
        format = it != images.end() ? static_cast<std::uint32_t>(it->second.format) : 0u;
        return it != images.end() ? &it->second : nullptr;
    }
    bool dispatch(WaterQueue q, WaterProgram p, const WaterBinds& b, std::array<std::uint32_t, 3> g) override {
        RecordedOp op;
        op.queue = q;
        op.program = p;
        op.binds = b;
        op.groups = g;
        ops.push_back(std::move(op));
        return true;
    }
    void signal(std::uint64_t v) override { ops.push_back(barrier_op(RecordedOp::Kind::Signal, v, GraphicsPhase::TlasBuild, {})); }
    void wait(std::uint64_t v, GraphicsPhase before) override { ops.push_back(barrier_op(RecordedOp::Kind::Wait, v, before, {})); }
    void acquire(std::span<const WaterHandle> h) override { ops.push_back(barrier_op(RecordedOp::Kind::Acquire, 0u, GraphicsPhase::TlasBuild, h)); }
    void uav_to_read(std::span<const WaterHandle> h, GraphicsPhase before) override {
        ops.push_back(barrier_op(RecordedOp::Kind::UavToRead, 0u, before, h));
    }

private:
    WaterHandle next_ = 1;
};

std::string read_tree(const char* relative_to_runtime) {
    return read_text(std::string(GALAXY_WATER_SHADER_ROOT) + "/../" + relative_to_runtime);
}

void test_gpu_stage() {
    const auto bytes = [](std::size_t n) { return std::span<const std::byte>(reinterpret_cast<const std::byte*>(kGolden), n); };
    WaterGpuStage stage;
    check(stage.load(bytes(sizeof kGolden)) == PakError::None && stage.loaded(), "gpu stage: the golden pak loads");
    check(stage.falls() == 1u && stage.falls_texels().size() == kRtFallTexels * kFallTexelBytes, "gpu stage: one fall, three RGBA32F texels");
    WaterStageData direct;
    alignas(16) static unsigned char aligned[sizeof kGolden];
    std::memcpy(aligned, kGolden, sizeof kGolden);
    (void)load_water_pak(std::span<const std::byte>(reinterpret_cast<const std::byte*>(aligned), sizeof kGolden), direct);
    const auto want = rt_fall_texels(direct);
    check(!want.empty() && std::memcmp(stage.falls_texels().data(), want.data(), stage.falls_texels().size()) == 0,
          "gpu stage: the falls' texels are rt_fall_texels'");
    const RtWaterMedium medium = rt_water_medium(direct);
    check(std::memcmp(&stage.medium(), &medium, sizeof(RtWaterMedium)) == 0, "gpu stage: the medium is rt_water_medium's");
    // Planted: a truncated pak (as a short read of the store gives it) is refused and leaves the stage empty.
    std::size_t refused = 0, tried = 0;
    for (std::size_t n : {std::size_t{0}, std::size_t{16}, std::size_t{95}, sizeof kGolden / 2u, sizeof kGolden - 16u, sizeof kGolden - 1u}) {
        WaterGpuStage s;
        ++tried;
        refused += s.load(bytes(n)) != PakError::None && !s.loaded() && s.falls() == 0u ? 1u : 0u;
    }
    check(refused == tried, "gpu stage planted: every truncated pak is refused, the stage left empty");
    // The store path is the cook's (cook/fluid_embed.rs stage_pak_path).
    const std::string embed = read_tree("../crates/nebula-import/src/cook/fluid_embed.rs");
    check(stage_pak_path("BeachBowlGalaxy", false) == "NebulaData/Fluid/BeachBowlGalaxy/Fluid.nfld" &&
              stage_pak_path("BeachBowlGalaxy", true) == "NebulaData/Fluid/BeachBowlGalaxy/FluidMobile.nfld",
          "gpu stage: the store paths");
    check(embed.find("pub const FOLDER: &str = \"" + std::string(kFluidFolder) + "\";") != std::string::npos &&
              embed.find("Tier::Desktop => \"Fluid.nfld\"") != std::string::npos && embed.find("Tier::Mobile => \"FluidMobile.nfld\"") != std::string::npos,
          "gpu stage: the folder and file names are the cook's (fluid_embed.rs)");
}

// The water's async work on Vulkan (W-2), read from rt_vk_backend.cpp: each async submission waits on the async timeline for
// the one before it (vk_async::chain), a new submission starts its stream's write flag clean, a dependency recorded by
// program_reads clears its own stream's flag only, and the frame's join barrier is the graphics stream's. Each rule is
// also asked of the file with that rule taken out (the planted faults), which must fail it.
// (function_body: the file's own, above.)
struct VkAsyncRules {
    bool chained = false, follows = false, fresh = false, own_reads = false, graphics_join = false;
};

VkAsyncRules vk_async_rules(const std::string& backend) {
    VkAsyncRules r;
    const std::string end = function_body(backend, "std::uint64_t Backend::end_async() {");
    r.chained = end.find("vk_async::chain(s.async_value)") != std::string::npos && end.find("waits[wait_count] = s.async_timeline;") != std::string::npos &&
                end.find("wait_values[wait_count++] = step.wait;") != std::string::npos && end.find("waitSemaphoreCount = wait_count;") != std::string::npos &&
                end.find("submit.pWaitSemaphores = waits;") != std::string::npos;
    r.follows = end.find("if (s.async_follows) {") != std::string::npos && end.find("wait_values[wait_count++] = last;") != std::string::npos;
    r.fresh = function_body(backend, "void* Backend::begin_async(unsigned frame_slot, unsigned lane) {").find("s.program_written.begin_async();") != std::string::npos;
    const std::string reads = function_body(backend, "void Backend::program_reads(");
    r.own_reads = reads.find("s.program_written.depended();") != std::string::npos && reads.find("program_written =") == std::string::npos;
    const std::string begin = function_body(backend, "void Backend::begin(void* commands, unsigned frame_slot, void* descriptors) noexcept {");
    r.graphics_join = begin.find("s.program_written.use(async_stream ? vk_async::Stream::Async : vk_async::Stream::Graphics);") != std::string::npos &&
                      begin.find("if (!async_stream && !s.joined") != std::string::npos;
    return r;
}

void test_vk_async_chain() {
    const std::string backend = strip_comments(read_tree("src/render/vk/rt_vk_backend.cpp"));
    check(!backend.empty(), "vk async: rt_vk_backend.cpp is read");
    const VkAsyncRules r = vk_async_rules(backend);
    check(r.chained, "vk async: each async submission waits for the one before it on the async timeline");
    check(r.follows, "vk async: after a frame that stepped the water on the graphics queue, for that queue's last submission too");
    check(r.fresh, "vk async: a new async submission starts its stream's write flag clean");
    check(r.own_reads, "vk async: program_reads clears its own stream's write flag only");
    check(r.graphics_join, "vk async: begin() names the stream, and the frame's join barrier is the graphics stream's");
    const auto without = [&](const std::string& line) {
        std::string planted = backend;
        const std::size_t at = planted.find(line);
        if (at != std::string::npos) {
            planted.erase(at, line.size());
        }
        return planted;
    };
    check(!vk_async_rules(without("timeline.waitSemaphoreValueCount = submit.waitSemaphoreCount = wait_count;")).chained, "vk async: planted: a submission with no wait is refused");
    check(!vk_async_rules(without("wait_values[wait_count++] = last;")).follows, "vk async: planted: a submission that starts beside the graphics queue's water is refused");
    check(!vk_async_rules(without("s.program_written.begin_async();")).fresh, "vk async: planted: a submission that keeps the last one's flag is refused");
    std::string single = backend;
    const std::size_t at = single.find("s.program_written.depended();");
    if (at != std::string::npos) {
        single.replace(at, std::strlen("s.program_written.depended();"), "s.program_written = false;");
    }
    check(!vk_async_rules(single).own_reads, "vk async: planted: program_reads clearing one flag for both queues is refused");
}

void test_falls_slot() {
    // The clear layer reads the falls at t8 (rt_waves.hlsli), the host binds in.falls at PassBinds textures[3], and
    // PassBinds puts its textures at t5-t8: the three agree with kFallsRegister and kFallsPassTexture.
    const std::string waves = strip_comments(shader_source("rt/rt_waves.hlsli"));
    const std::string walk = strip_comments(read_tree("src/render/core/rt_walk.cpp"));
    const std::string backend = read_tree("include/galaxy/render/rt/rt_backend.h");
    const std::string reg = "g_falls : register(t" + std::to_string(kFallsRegister) + ")";
    check(waves.find(reg) != std::string::npos, "falls slot: rt_waves.hlsli reads g_falls at the slot the pass names");
    // Either in.falls itself, or (with the stage's water recorded by the walk: rt_water_scene.h) the frame's falls, which
    // start as in.falls and take the water's table where the stage has one.
    const std::string slot = "binds.textures[" + std::to_string(kFallsPassTexture) + "] = ";
    check(walk.find(slot + "in.falls;") != std::string::npos ||
              (walk.find(slot + "falls_now_;") != std::string::npos && walk.find("falls_now_ = in.falls;") != std::string::npos),
          "falls slot: rt_walk.cpp binds in.falls at the pass texture the pass names");
    check(backend.find("TextureView textures[kPassTextures]{};     // t" + std::to_string(kPassTextureBase) + "-t" +
                       std::to_string(kPassTextureBase + 3u)) != std::string::npos,
          "falls slot: PassBinds' textures start where the pass says");
}

// The register declarations of a shader file: name -> (kind letter, number, space, count).
struct Declared {
    char kind = 't';
    std::uint32_t reg = 0, space = 0, count = 1;
};
std::map<std::string, Declared> declared(const std::string& code) {
    std::map<std::string, Declared> out;
    std::size_t at = 0;
    while ((at = code.find("register(", at)) != std::string::npos) {
        const std::size_t close = code.find(')', at);
        const std::string inside = code.substr(at + 9, close - at - 9);
        std::size_t end = code.rfind(':', at);
        while (end > 0 && code[end - 1] == ' ') {
            --end;
        }
        std::uint32_t count = 1;
        if (end > 0 && code[end - 1] == ']') {
            const std::size_t open = code.rfind('[', end);
            count = static_cast<std::uint32_t>(std::stoul(code.substr(open + 1, end - open - 2)));
            end = open;
        }
        std::size_t begin = end;
        while (begin > 0 && (std::isalnum(static_cast<unsigned char>(code[begin - 1])) || code[begin - 1] == '_')) {
            --begin;
        }
        Declared d;
        d.kind = inside[0];
        d.reg = static_cast<std::uint32_t>(std::stoul(inside.substr(1)));
        if (const std::size_t sp = inside.find("space"); sp != std::string::npos) {
            d.space = static_cast<std::uint32_t>(std::stoul(inside.substr(sp + 5)));
        }
        d.count = count;
        out[code.substr(begin, end - begin)] = d;
        at = close;
    }
    return out;
}
char letter_of(WaterBind k) {
    switch (k) {
    case WaterBind::Constants: return 'b';
    case WaterBind::Texture:
    case WaterBind::Buffer: return 't';
    case WaterBind::RwTexture:
    case WaterBind::RwBuffer: return 'u';
    case WaterBind::Sampler: return 's';
    }
    return '?';
}

void test_program_table() {
    const std::string tsv = read_tree("shaders/rt/shaders.tsv");
    std::size_t layouts_matched = 0;
    for (const WaterLayout& layout : water_layouts()) {
        const std::string code = strip_comments(shader_source((std::string("water/") + layout.file).c_str()));
        const auto decl = declared(code);
        bool same = decl.size() == layout.bindings.size();
        for (const WaterBinding& b : layout.bindings) {
            const auto it = decl.find(b.name);
            same = same && it != decl.end() && it->second.kind == letter_of(b.kind) && it->second.reg == b.reg && it->second.space == b.space &&
                   it->second.count == b.count;
        }
        layouts_matched += same ? 1u : 0u;
        if (!same) {
            std::printf("  (%s: the table's bindings are not its register declarations)\n", layout.file);
        }
    }
    check(layouts_matched == water_layouts().size(), "programs: every layout is its file's register declarations, name, kind, slot, space, count");
    std::size_t entries = 0, used_ok = 0, rows = 0;
    std::set<std::pair<std::uint32_t, std::string>> used;
    for (std::uint32_t i = 0; i < kWaterPrograms; ++i) {
        const WaterProgramDesc& p = water_program(static_cast<WaterProgram>(i));
        const WaterLayout& layout = water_layouts()[p.layout];
        const std::string code = strip_comments(shader_source((std::string("water/") + layout.file).c_str()));
        const std::string group = "[numthreads(" + std::to_string(p.threads[0]) + ", " + std::to_string(p.threads[1]) + ", " +
                                  std::to_string(p.threads[2]) + ")]\nvoid " + p.entry + "(";
        entries += code.find(group) != std::string::npos ? 1u : 0u;
        bool all = !p.uses.empty();
        for (const char* u : p.uses) {
            all = all && water_binding(p.program, u).has_value();
            used.insert({p.layout, u});
        }
        used_ok += all ? 1u : 0u;
        rows += tsv.find(std::string("\n") + p.table_name + "\t../water/" + layout.file + "\t" + p.entry + "\textra") != std::string::npos ? 1u : 0u;
    }
    check(entries == kWaterPrograms, "programs: each entry's thread group is its [numthreads]");
    check(used_ok == kWaterPrograms, "programs: each entry's uses are bindings of its layout");
    std::size_t bindings = 0;
    for (const WaterLayout& l : water_layouts()) {
        bindings += l.bindings.size();
    }
    check(used.size() == bindings, "programs: no binding of a layout that no entry uses");
    check(rows == kWaterPrograms, "programs: each program is a shaders.tsv extra row (its compiled bytes for both back ends)");
}

// HLSL's constant buffer layout of a struct in the water's shader text: 16-byte registers, no scalar or vector across
// one, structs and array elements each starting one, float4x4 four registers.
struct HlslLayout {
    std::map<std::string, std::uint32_t> size;
    std::map<std::string, std::map<std::string, std::uint32_t>> offset;
};
HlslLayout hlsl_layouts(const std::string& code) {
    HlslLayout out;
    std::map<std::string, std::uint32_t> constants;   // an array's count may be a named one
    for (std::size_t c = 0; (c = code.find("static const uint k", c)) != std::string::npos; ++c) {
        const std::size_t name = c + 18, end = code.find_first_of(" =", name), value = code.find_first_not_of(" =", end);
        if (std::isdigit(static_cast<unsigned char>(code[value])) != 0) {
            constants[code.substr(name, end - name)] = static_cast<std::uint32_t>(std::stoul(code.substr(value), nullptr, 0));
        }
    }
    std::size_t at = 0;
    while ((at = code.find("struct ", at)) != std::string::npos) {
        const std::size_t open = code.find('{', at), close = code.find("};", at);
        if (open == std::string::npos || close == std::string::npos || open > close) {
            break;
        }
        std::string name = code.substr(at + 7, open - at - 7);
        name.erase(std::remove_if(name.begin(), name.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }), name.end());
        std::istringstream body(code.substr(open + 1, close - open - 1));
        std::string line;
        std::uint32_t offset = 0;
        bool ok = true;
        while (std::getline(body, line, ';')) {
            std::istringstream words(line);
            std::string type, member;
            if (!(words >> type >> member)) {
                continue;
            }
            std::uint32_t count = 1;
            if (const std::size_t b = member.find('['); b != std::string::npos) {
                const std::string n = member.substr(b + 1, member.find(']') - b - 1);
                const auto named = constants.find(n);
                count = named != constants.end() ? named->second : std::isdigit(static_cast<unsigned char>(n[0])) != 0 ? static_cast<std::uint32_t>(std::stoul(n)) : 0u;
                if (count == 0u) {
                    ok = false;   // a count this does not know
                    break;
                }
                member = member.substr(0, b);
            }
            std::uint32_t size = 0;
            bool aligned16 = false;
            if (type == "float4x4") {
                size = 64;
                aligned16 = true;
            } else if (out.size.count(type) != 0u) {
                size = out.size[type];
                aligned16 = true;
            } else {
                const std::string base = type.substr(0, type.find_first_of("1234"));
                if (base != "float" && base != "uint" && base != "int") {
                    ok = false;
                    break;
                }
                const char last = type.back();
                size = 4u * (std::isdigit(static_cast<unsigned char>(last)) ? static_cast<std::uint32_t>(last - '0') : 1u);
            }
            if (count > 1u || aligned16 || (offset % 16u) + size > 16u) {
                offset = (offset + 15u) & ~15u;
            }
            out.offset[name][member] = offset;
            offset += count > 1u ? ((size + 15u) & ~15u) * (count - 1u) + size : size;
            if (aligned16) {
                offset = (offset + 15u) & ~15u;
            }
        }
        if (ok) {
            out.size[name] = offset;
        }
        at = close;
    }
    return out;
}

void test_constant_layouts() {
    std::string code;
    for (const char* f : {"water/water_common.hlsli", "water/water_fft_batched.hlsl", "water/water_ripple_fused.hlsl", "water/water_displace_clipmap.hlsl",
                          "water/waterfall_ribbon.hlsl", "rt/rt_sea.hlsli"}) {
        code += strip_comments(shader_source(f)) + "\n";
    }
    const HlslLayout l = hlsl_layouts(code);
    std::size_t same = 0, named = 0;
    for (const char* s : {"DepthFieldView", "RippleView", "FftConstants", "RippleGridConstants", "RippleConstants", "DisplaceConstants",
                          "GatherConstants", "RibbonConstants", "SeaField", "SeaBody"}) {
        ++named;
        const auto it = l.size.find(s);
        const bool ok = it != l.size.end() && it->second == water_constants_size(s);
        same += ok ? 1u : 0u;
        if (!ok) {
            std::printf("  (%s: HLSL %u bytes, the pass's %u)\n", s, it != l.size.end() ? it->second : 0u, water_constants_size(s));
        }
    }
    check(same == named, "constants: every block is the size HLSL lays its struct out at");
    const auto at = [&](const char* s, const char* m) {
        const auto a = l.offset.find(s);
        return a != l.offset.end() && a->second.count(m) != 0u ? a->second.at(m) : 0xFFFFFFFFu;
    };
    check(at("DisplaceConstants", "depth") == offsetof(DisplaceConstantsC, depth) && at("DisplaceConstants", "ripple") == offsetof(DisplaceConstantsC, ripple) &&
              at("DisplaceConstants", "anchor") == offsetof(DisplaceConstantsC, anchor) &&
              at("RippleConstants", "splashes") == offsetof(RippleConstantsC, splashes) &&
              at("RippleConstants", "time") == offsetof(RippleConstantsC, time) && at("RippleConstants", "contact") == offsetof(RippleConstantsC, contact) &&
              at("RippleConstants", "ice") == offsetof(RippleConstantsC, ice) && at("RibbonConstants", "plunge_to") == offsetof(RibbonConstantsC, plunge_to) &&
              at("RibbonConstants", "plunge_radius") == offsetof(RibbonConstantsC, plunge_radius) &&
              at("RibbonConstants", "splash_first") == offsetof(RibbonConstantsC, splash_first) &&
              at("SeaField", "lost") == offsetof(SeaFieldC, lost) && at("SeaField", "ripple") == offsetof(SeaFieldC, ripple) &&
              at("SeaField", "anchor") == offsetof(SeaFieldC, anchor) && at("SeaField", "open_cap") == offsetof(SeaFieldC, open_cap) &&
              at("SeaBody", "waves") == offsetof(SeaBodyC, waves) && at("SeaBody", "rippled") == offsetof(SeaBodyC, rippled) &&
              at("SeaBody", "swell") == offsetof(SeaBodyC, swell) && at("SeaBody", "bed_size") == offsetof(SeaBodyC, bed_size) &&
              at("SeaBody", "bed_first") == offsetof(SeaBodyC, bed_first) &&
              at("SeaBody", "radius") == offsetof(SeaBodyC, radius) && at("SeaBody", "turns") == offsetof(SeaBodyC, pad) &&
              at("GatherConstants", "front") == offsetof(GatherConstantsC, front),
          "constants: the members land where HLSL puts them");
    const std::string sea = strip_comments(shader_source("rt/rt_sea.hlsli"));
    check(same1(shader_constant(sea, "kSeaLost"), static_cast<float>(offsetof(SeaFieldC, lost))) &&
              same1(shader_constant(sea, "kSeaRipple"), static_cast<float>(offsetof(SeaFieldC, ripple))) &&
              same1(shader_constant(sea, "kSeaAnchor"), static_cast<float>(offsetof(SeaFieldC, anchor))) &&
              same1(shader_constant(sea, "kSeaAnchors"), static_cast<float>(offsetof(SeaFieldC, anchors))) &&
              offsetof(SeaFieldC, open_cap) == offsetof(SeaFieldC, anchors) + 4u,
          "constants: the sea's tables are read where the struct holds them");
    // A lookup that loads the whole struct puts its tables in every thread's memory, once for each place it is inlined.
    check(squash(sea).find("Load<SeaField>") == std::string::npos, "shader guard: no wave lookup loads the sea's tables whole");
}

// A scene of the golden stage: the bowl's clipmap, the ring's surface, the fall; and its plan.
struct GpuScene {
    WaterGpuStage stage;
    std::vector<WaterComputeBody> bodies;
    std::map<std::uint32_t, WaterBodyGeometry> built;   // by body, and the eye it was built for
    Vec2 eye{-1.0f, -1.0f};
    std::vector<WaterBodyGeometry> geometry;
    WaterFramePlan frame;
    WaterComputeInput input;
    WaterFrameState state;
};
void gpu_scene(GpuScene& s, std::uint64_t frame, bool async, Vec2 eye_offset = {}) {
    if (!s.stage.loaded()) {
        (void)s.stage.load(std::span<const std::byte>(reinterpret_cast<const std::byte*>(kGolden), sizeof kGolden));
    }
    const WaterStageData& d = s.stage.data();
    s.bodies.clear();
    s.geometry.assign(d.bodies().size(), WaterBodyGeometry{});
    s.frame = WaterFramePlan{};
    s.input = WaterComputeInput{};
    s.input.body_eyes.assign(d.bodies().size(), Vec2{});
    for (std::uint32_t i = 0; i < d.bodies().size(); ++i) {
        WaterComputeBody b;
        b.index = i;
        b.desc = d.body_desc(i);
        const bool fall = (d.bodies()[i].flags & kNfldBodyFall) != 0u;
        if (fall) {
            b.fall = true;
            b.fall_plunge_samples = 128;
            s.frame.bodies.push_back({i, true, false, false, 0.0f});
        } else if (b.desc.kind == FluidBodyKind::Bowl) {
            const Boundary boundary = Boundary::of_body(b.desc);
            const Vec2 eye = clipmap_eye(boundary, Vec2{100.0f, 50.0f} + eye_offset);
            s.input.body_eyes[i] = eye;
            const bool moved = eye.x != s.eye.x || eye.y != s.eye.y;
            s.eye = eye;
            std::array<ClipmapRing, kClipmapRings> rings = build_clipmap(boundary, eye);
            for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
                const RingBlasLayout layout = ring_blas_layout(boundary, r);
                std::shared_ptr<const NetRing>& ring = s.built[i].rings[r];
                if (moved) {
                    RingBlasSlots slots = ring_blas_slots(rings[r], layout);
                    ring = std::make_shared<const NetRing>(NetRing{std::move(rings[r]), std::move(slots)});
                }
                b.ring_vertices[r] = static_cast<std::uint32_t>(ring->ring.vertices.size());
                b.ring_blas_triangles[r] = layout.triangles();
            }
            s.geometry[i] = s.built[i];
            s.frame.bodies.push_back({i, true, true, true, 3.0f});
        } else {
            std::shared_ptr<const SurfaceStream>& surface = s.built[i].surface;
            if (surface == nullptr) {
                surface = std::make_shared<const SurfaceStream>(surface_stream(build_cube_sphere(b.desc.origin, 100.0f, 4u), b.desc.kind));
            }
            b.surface_vertices = static_cast<std::uint32_t>(surface->vertices.size());
            b.surface_triangles = static_cast<std::uint32_t>(surface->indices.size() / 3u);
            s.geometry[i] = s.built[i];
            s.frame.bodies.push_back({i, true, true, true, 1.0f});
        }
        s.bodies.push_back(b);
    }
    s.frame.waves = true;
    s.frame.ripple_step = true;
    s.frame.wake_substep = frame % 2 == 0;
    s.input.frame = frame;
    s.input.fence_value = 500 + frame;
    s.input.async_compute = async;
    s.input.separate_families = true;
    s.state.time = 1.5f + static_cast<float>(frame) / 60.0f;
    s.state.anchors = {{100.0f, 0.0f, 50.0f}};
    s.state.ripple_body = 0u;
    s.state.ripple_centre = {100.0f, 50.0f};
}

bool binds_exactly_uses(const RecordedOp& op) {
    const WaterProgramDesc& p = water_program(op.program);
    const WaterLayout& layout = water_layouts()[p.layout];
    for (std::uint32_t i = 0; i < layout.bindings.size(); ++i) {
        const bool used = std::any_of(p.uses.begin(), p.uses.end(), [&](const char* u) { return std::strcmp(u, layout.bindings[i].name) == 0; });
        const bool constants = layout.bindings[i].kind == WaterBind::Constants;
        const bool given = constants ? !op.binds.constants[layout.bindings[i].reg].empty() : op.binds.refs[i].bound();
        if (used != given) {
            std::printf("  (%s: %s %s)\n", p.entry, layout.bindings[i].name, used ? "used but not given" : "given but not used");
            return false;
        }
    }
    return true;
}

// Every image a dispatch binds is of its binding's dimension (a layer of a 2D array written through a 2D binding the
// one exception), and a uint binding (the depth field's) is given a uint image: the D3D12 and Vulkan views are made from
// the image, so another dimension or format class is no valid binding.
bool binds_match_images(const RecordedOp& op, const std::map<WaterHandle, WaterImageDesc>& images) {
    const WaterProgramDesc& p = water_program(op.program);
    const WaterLayout& layout = water_layouts()[p.layout];
    for (std::uint32_t i = 0; i < layout.bindings.size(); ++i) {
        const WaterBinding& b = layout.bindings[i];
        const WaterRef& r = op.binds.refs[i];
        if (r.kind != WaterRef::Kind::Image || (b.kind != WaterBind::Texture && b.kind != WaterBind::RwTexture)) {
            continue;
        }
        const auto it = images.find(r.handle);
        if (it == images.end()) {
            continue;  // not made yet this frame (bound() already says whether it is given)
        }
        const bool layer_of_array = r.layer != WaterRef::kAllLayers && b.dim == WaterDim::Tex2D && it->second.dim == WaterDim::Tex2DArray;
        // The uint bindings: the depth fields (Texture2D<uint>) and the caustics' atomic counts (RWTexture2DArray<uint>).
        const bool uint_binding =
            std::strcmp(b.name, "g_depth") == 0 || std::strcmp(b.name, "g_depth_field") == 0 || std::strcmp(b.name, "g_accumulate") == 0;
        const bool uint_image = it->second.format == WaterFormat::R16ui || it->second.format == WaterFormat::R32ui;
        if ((it->second.dim != b.dim && !layer_of_array) || uint_binding != uint_image) {
            std::printf("  (%s: %s given a %s image)\n", p.entry, b.name, it->second.dim != b.dim && !layer_of_array ? "another dimension's" : "another format class's");
            return false;
        }
    }
    return true;
}

const RecordedOp* first_dispatch(const std::vector<RecordedOp>& ops, WaterProgram program) {
    for (const RecordedOp& o : ops) {
        if (o.kind == RecordedOp::Kind::Dispatch && o.program == program) {
            return &o;
        }
    }
    return nullptr;
}

// The stage begun over many frames (begin_stage_some) makes what begin_stage makes at once, in the same order, one thing a call
// where there is no time; another stage, or the end, starts it anew and leaves nothing held.
void test_stage_begun_in_parts() {
    GpuScene s, other;
    gpu_scene(s, 2, true);
    gpu_scene(other, 2, true);
    RecordingDevice whole, parts, dropped;
    WaterGpuPass at_once, spread, left;
    check(at_once.begin_stage(whole, s.stage), "in parts: the stage begun at once");
    const auto over = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    unsigned calls = 0u;
    std::size_t most = 0u, held = 0u;
    WaterGpuPass::Begun begun = WaterGpuPass::Begun::More;
    while (begun == WaterGpuPass::Begun::More && calls < 1000u) {
        begun = spread.begin_stage_some(parts, s.stage, &over);
        const std::size_t now = parts.images.size() + parts.buffers.size();
        most = std::max(most, now - held);
        held = now;
        ++calls;
        check(begun == WaterGpuPass::Begun::Ready || !spread.sea_made(), "in parts: no sea before it is ready");
    }
    check(begun == WaterGpuPass::Begun::Ready && calls > 12u && most <= 4u, "in parts: ready after many calls, few things a call");
    bool same = parts.images.size() == whole.images.size() && parts.buffers == whole.buffers && parts.filled == whole.filled;
    for (const auto& [handle, desc] : whole.images) {
        const auto found = parts.images.find(handle);
        same = same && found != parts.images.end() && found->second.format == desc.format && found->second.dim == desc.dim &&
               found->second.width == desc.width && found->second.height == desc.height && found->second.layers == desc.layers && found->second.depth == desc.depth &&
               found->second.mips == desc.mips;
    }
    check(same, "in parts: the same images and buffers with the same contents as at once");
    const WaterComputePlan plan = plan_water_compute(s.frame, s.bodies, s.input);
    check(spread.record_async(parts, plan, s.bodies, s.input, s.geometry, s.state).empty(), "in parts: its first frame is recorded");
    // Half begun, then another stage.
    for (unsigned n = 0; n < 6u; ++n) {
        check(left.begin_stage_some(dropped, s.stage, &over) == WaterGpuPass::Begun::More, "in parts: half begun");
    }
    const std::size_t before = dropped.images.size() + dropped.buffers.size();
    check(left.begin_stage_some(dropped, other.stage, nullptr) == WaterGpuPass::Begun::Ready, "in parts: another stage begins anew");
    left.end_stage(dropped);
    check(before != 0u && dropped.freed.size() == dropped.images.size() + dropped.buffers.size(), "in parts: what was half made is freed too");
}

// The FFT's transposed rows (W-1): the image holds every slice the batched transform writes and reads. The shader names a
// cascade's slices `cascade * N + M`; the image needs N slices a cascade, and every M below N. The image the pass makes is
// read from the device it made it on. With one slice a cascade (as it stood from 12-13 to 12-20) the slices past the third
// were out of the image: Direct3D 12 dropped those writes and read zero (the finest cascade and half the middle one were
// gone), Vulkan wrote and read other memory. Planted: an image of one slice a cascade is refused by the same rule.
bool fft_rows_hold(std::uint32_t layers, std::uint32_t per_cascade, std::uint32_t most_offset) {
    return per_cascade > most_offset && layers >= per_cascade * static_cast<std::uint32_t>(WaveSpectrum::kTiles.size());
}

void test_fft_rows_layers() {
    const std::string fft = strip_comments(shader_source("water/water_fft_batched.hlsl"));
    std::uint32_t per_cascade = 0u, most_offset = 0u, named = 0u;
    for (std::size_t at = fft.find("g_rows["); at != std::string::npos; at = fft.find("g_rows[", at + 1u)) {
        const std::size_t end = fft.find(']', at);
        const std::string index = fft.substr(at, end - at);
        const std::size_t c = index.find("cascade * ");
        if (c == std::string::npos) {
            continue;
        }
        ++named;
        const std::uint32_t n = static_cast<std::uint32_t>(std::strtoul(index.c_str() + c + 10u, nullptr, 10));
        const std::size_t plus = index.find('+', c);
        const std::uint32_t m = plus == std::string::npos ? 0u : static_cast<std::uint32_t>(std::strtoul(index.c_str() + plus + 1u, nullptr, 10));
        per_cascade = std::max(per_cascade, n);
        most_offset = std::max(most_offset, m);
    }
    check(named == 4u && per_cascade == kFftRowSlicesPerCascade && most_offset == 1u,
          "FFT rows: the batched transform writes and reads two slices a cascade (cascade * 2, cascade * 2 + 1)");
    GpuScene s;
    gpu_scene(s, 2, true);
    RecordingDevice dev;
    WaterGpuPass pass;
    check(pass.begin_stage(dev, s.stage), "FFT rows: the stage's resources are made");
    const WaterImageDesc* rows = nullptr;
    for (const auto& [handle, desc] : dev.images) {
        if (std::strcmp(desc.name, "Nebula Water FFT Rows") == 0) {
            rows = &desc;
        }
    }
    check(rows != nullptr && rows->dim == WaterDim::Tex2DArray && rows->width == WaveSpectrum::kSize && rows->height == WaveSpectrum::kSize,
          "FFT rows: the pass makes the 256 x 256 array");
    const std::uint32_t cascades = static_cast<std::uint32_t>(WaveSpectrum::kTiles.size());
    check(rows != nullptr && rows->layers == kFftRowLayers && kFftRowLayers == 2u * cascades && fft_rows_hold(rows->layers, per_cascade, most_offset),
          "FFT rows: the image holds every slice the shader names (2 a cascade, 6)");
    check(!fft_rows_hold(cascades, per_cascade, most_offset), "FFT rows: planted: one slice a cascade (3) is refused");
}

void test_gpu_recording() {
    GpuScene s;
    gpu_scene(s, 2, true);
    RecordingDevice dev;
    WaterGpuPass pass;
    check(pass.begin_stage(dev, s.stage), "gpu pass: the stage's resources are made");
    // The falls' table: one RGBA32F image of 3 x falls, the stage's own texels, and its view for the clear layer.
    std::uint32_t format = 0;
    const void* view = pass.falls_view(dev, format);
    const WaterImageDesc& falls = dev.images[pass.falls_image()];
    check(view != nullptr && falls.format == WaterFormat::Rgba32f && falls.width == kRtFallTexels && falls.height == s.stage.falls() &&
              dev.filled[pass.falls_image()] == std::vector<std::uint8_t>(s.stage.falls_texels().begin(), s.stage.falls_texels().end()),
          "gpu pass: the falls' table is 3 x N RGBA32F holding the stage's texels");

    const WaterComputePlan plan = plan_water_compute(s.frame, s.bodies, s.input);
    const auto why = pass.record_async(dev, plan, s.bodies, s.input, s.geometry, s.state);
    check(why.empty(), "gpu pass: the sound plan is recorded");
    for (const std::string& w : why) {
        std::printf("  (%s)\n", w.c_str());
    }
    std::vector<WaterProgram> want;
    for (const ComputeDispatch& d : plan.dispatches) {
        if (const auto p = water_program_of(d.pass); p.has_value()) {
            want.push_back(*p);
        }
    }
    std::vector<WaterProgram> got;
    std::size_t last_dispatch = 0, exact = 0, dispatches = 0;
    for (std::size_t i = 0; i < dev.ops.size(); ++i) {
        if (dev.ops[i].kind == RecordedOp::Kind::Dispatch) {
            got.push_back(dev.ops[i].program);
            last_dispatch = i;
            ++dispatches;
            exact += binds_exactly_uses(dev.ops[i]) && binds_match_images(dev.ops[i], dev.images) ? 1u : 0u;
        }
    }
    check(!want.empty() && got == want && pass.stats().refused == 0u, "gpu pass: every planned program dispatched, in the plan's order");
    check(exact == dispatches, "gpu pass: each dispatch binds what its entry uses and nothing else, each image of its binding's dimension and kind");
    // The downsampler's counts: as many bytes as the shader's strides reach over every wave set, all zero before its first group.
    {
        const std::string fft = squash(strip_comments(shader_source("water/water_fft_batched.hlsl")));
        check(fft.find("kSpdGroups=" + std::to_string(kFftMipGroupsDone) + "u;") != std::string::npos &&
                  fft.find("kSpdStride=4u+kSpdGroups*24u;") != std::string::npos && kFftMipCounterBytes == 4u + kFftMipGroupsDone * 24u,
              "gpu pass: a wave set's mip counts are as long as the shader's stride");
        const RecordedOp* const mips = first_dispatch(dev.ops, WaterProgram::FftMips);
        const WaterHandle counts = mips != nullptr ? mips->binds.refs[*water_binding(WaterProgram::FftMips, "g_spd")].handle : kNoWaterHandle;
        const std::vector<std::uint8_t>& from = dev.filled[counts];
        // The groups as the shader takes them: a set's 64 x 64 blocks in x and y, the sets in z; every set's mips are written.
        const auto sets = static_cast<std::uint32_t>(WaveSpectrum::kTiles.size());
        check(fft.find("constuintcascade=cascade_of(group.z);") != std::string::npos && fft.find("constuint2block=group.xy;") != std::string::npos &&
                  mips != nullptr && mips->groups == std::array<std::uint32_t, 3>{WaveSpectrum::kSize / 64u, WaveSpectrum::kSize / 64u, sets} &&
                  mips->groups[0] * mips->groups[1] == kFftMipGroupsDone && mips->binds.constants[0].size() >= 52u &&
                  std::memcmp(mips->binds.constants[0].data() + 48u, &sets, sizeof sets) == 0,
              "gpu pass: the downsampler runs each block of each wave set");
        check(mips != nullptr && dev.buffers[counts] >= std::uint64_t{kFftMipCounterBytes} * sets &&
                  from.size() == dev.buffers[counts] && std::all_of(from.begin(), from.end(), [](std::uint8_t b) { return b == 0u; }),
              "gpu pass: the mip counts hold every wave set and start from zero");
    }
    check(std::all_of(dev.ops.begin(), dev.ops.end(),
                      [](const RecordedOp& o) { return o.kind != RecordedOp::Kind::Dispatch || o.queue == WaterQueue::AsyncCompute; }),
          "gpu pass: the async plan's dispatches go to the compute queue");
    std::size_t signal = dev.ops.size(), wait = dev.ops.size(), acquire = dev.ops.size();
    for (std::size_t i = 0; i < dev.ops.size(); ++i) {
        const RecordedOp::Kind k = dev.ops[i].kind;
        signal = k == RecordedOp::Kind::Signal && signal == dev.ops.size() ? i : signal;
        wait = k == RecordedOp::Kind::Wait && wait == dev.ops.size() ? i : wait;
        acquire = k == RecordedOp::Kind::Acquire && acquire == dev.ops.size() ? i : acquire;
    }
    check(signal < dev.ops.size() && signal > last_dispatch && dev.ops[signal].value == s.input.fence_value,
          "gpu pass: the compute queue signals the frame's fence after its last dispatch");
    check(wait < dev.ops.size() && wait > signal && dev.ops[wait].value == s.input.fence_value && dev.ops[wait].before == GraphicsPhase::TlasBuild,
          "gpu pass: the graphics queue waits on that value before the TLAS build");
    check(acquire < dev.ops.size() &&
              std::count(dev.ops[acquire].handles.begin(), dev.ops[acquire].handles.end(), pass.resource(WaterResource::RippleShade, plan.now.ripples)) == 1,
          "gpu pass: what the compute family wrote is acquired (the ripples' picture just written among it)");
    check(pass.refits().size() == plan.blas.size() && pass.stats().refits > 0u, "gpu pass: the ring refits are handed to the tracer");
    // The constants a ripple step is given: the window snapped about Mario, two ripple substeps.
    const RecordedOp* ripple = first_dispatch(dev.ops, WaterProgram::RippleFused);
    RippleConstantsC rc{};
    if (ripple != nullptr && ripple->binds.constants[0].size() == sizeof rc) {
        std::memcpy(&rc, ripple->binds.constants[0].data(), sizeof rc);
    }
    check(rc.grid[0].substeps == kRippleSubsteps && rc.grid[0].texel == kRippleTexel && rc.grid[1].texel == kWakeTexel &&
              rc.grid[0].origin[0] == static_cast<std::int32_t>(std::floor(100.0f / kRippleTexel)) - static_cast<std::int32_t>(kRippleSize / 2u),
          "gpu pass: the ripple step's window follows Mario at each grid's texel");

    // A frame with no game step between two that have one: the ripple reads what its last step wrote, whatever the frame's number;
    // the unchanged rings upload nothing.
    const std::uint32_t write_at = *water_binding(WaterProgram::RippleFused, "g_state_write");
    const std::uint32_t read_at = *water_binding(WaterProgram::RippleFused, "g_state_read");
    const WaterHandle written = ripple != nullptr ? ripple->binds.refs[write_at].handle : kNoWaterHandle;
    const std::uint32_t made = dev.made;
    dev.ops.clear();
    gpu_scene(s, 3, true);
    s.frame.ripple_step = false;
    s.input.last = pass.copies();
    check(pass.record_async(dev, plan_water_compute(s.frame, s.bodies, s.input), s.bodies, s.input, s.geometry, s.state).empty() &&
              first_dispatch(dev.ops, WaterProgram::RippleFused) == nullptr,
          "gpu pass: a frame with no game step leaves the ripples as they are");
    dev.ops.clear();
    gpu_scene(s, 4, true);
    s.input.last = pass.copies();
    const WaterComputePlan plan3 = plan_water_compute(s.frame, s.bodies, s.input);
    check(pass.record_async(dev, plan3, s.bodies, s.input, s.geometry, s.state).empty(), "gpu pass: the next frame is recorded");
    const RecordedOp* ripple3 = first_dispatch(dev.ops, WaterProgram::RippleFused);
    check(ripple3 != nullptr && ripple3->binds.refs[read_at].handle == written && ripple3->binds.refs[write_at].handle != written,
          "gpu pass: the next step reads what the last wrote and writes the other copy");
    check(dev.made == made, "gpu pass: unchanged geometry uploads nothing");
    // The eye moves: the rings change, new streams are made and the old ones freed once no frame in flight reads them.
    dev.ops.clear();
    gpu_scene(s, 5, true, {400.0f, 0.0f});
    s.input.last = pass.copies();
    const WaterComputePlan plan4 = plan_water_compute(s.frame, s.bodies, s.input);
    const std::size_t freed_before = dev.freed.size();
    check(pass.record_async(dev, plan4, s.bodies, s.input, s.geometry, s.state).empty() && dev.made > made, "gpu pass: moved rings upload new streams");
    check(dev.freed.size() == freed_before, "gpu pass: the replaced streams are held while frames in flight may read them");
    for (std::uint64_t f = 6; f < 6 + kWaterHoldFrames + 1; ++f) {
        dev.ops.clear();
        gpu_scene(s, f, true, {400.0f, 0.0f});
        s.input.last = pass.copies();
        const WaterComputePlan p = plan_water_compute(s.frame, s.bodies, s.input);
        (void)pass.record_async(dev, p, s.bodies, s.input, s.geometry, s.state);
    }
    check(dev.freed.size() > freed_before, "gpu pass: and freed after kWaterHoldFrames");
    // The window: what was drawn on one body's plane is not moved onto another's, and only the body it lies on shows it.
    {
        const auto step = [&](std::uint64_t f, std::uint32_t body, RippleConstantsC& out, std::array<float, 8>& shown) {
            dev.ops.clear();
            gpu_scene(s, f, true, {400.0f, 0.0f});
            s.input.last = pass.copies();
            s.state.ripple_body = body;
            s.state.contacts = {{Vec3{110.0f, -20.0f, 60.0f}, 60.0f, 4.0f}};
            const bool fine = pass.record_async(dev, plan_water_compute(s.frame, s.bodies, s.input), s.bodies, s.input, s.geometry, s.state).empty();
            const RecordedOp* r = first_dispatch(dev.ops, WaterProgram::RippleFused);
            if (!fine || r == nullptr || r->binds.constants[0].size() != sizeof out) {
                return false;
            }
            std::memcpy(&out, r->binds.constants[0].data(), sizeof out);
            shown.fill(-1.0f);
            for (const RecordedOp& op : dev.ops) {
                DisplaceConstantsC d;
                if (op.kind == RecordedOp::Kind::Dispatch && (op.program == WaterProgram::DisplaceClipmap || op.program == WaterProgram::DisplaceSurface) &&
                    op.binds.constants[0].size() == sizeof d) {
                    std::memcpy(&d, op.binds.constants[0].data(), sizeof d);
                    shown[op.program == WaterProgram::DisplaceClipmap ? 0 : 1] = d.ripple[0].valid;
                }
            }
            return true;
        };
        RippleConstantsC a{}, b{}, c{};
        std::array<float, 8> on_bowl{}, on_ring{}, back{};
        const bool played = step(20, 0u, a, on_bowl) && step(21, 1u, b, on_ring) && step(22, 1u, c, back);
        const auto rested = [](const RippleConstantsC& r) {   // last step's window shares no texel with this one's
            return std::abs(r.grid[0].last_origin[0] - r.grid[0].origin[0]) >= static_cast<std::int32_t>(kRippleSize) ||
                   std::abs(r.grid[0].last_origin[1] - r.grid[0].origin[1]) >= static_cast<std::int32_t>(kRippleSize);
        };
        check(played && !rested(a) && rested(b) && !rested(c), "gpu pass: a window moved to another body starts at rest, and goes on there");
        check(on_bowl[0] == 1.0f && on_bowl[1] == 0.0f && on_ring[0] == 0.0f && on_ring[1] == 1.0f,
              "gpu pass: the ripples show on the body they lie on, and on no other");
        check(a.contacts == 1u && a.contact[0][0] == 110.0f && a.contact[0][1] == 60.0f && a.contact[0][2] == 60.0f && a.contact[0][3] == 4.0f,
              "gpu pass: what touched the water this step is in the step's constants");
    }

    // Planted: a plan without its AsyncWait is refused and records nothing.
    {
        dev.ops.clear();
        s.input.last = pass.copies();
        ComputeFaults f;
        f.drop_async_wait = true;
        const WaterComputePlan bad = plan_water_compute(s.frame, s.bodies, s.input, f);
        const auto refused = pass.record_async(dev, bad, s.bodies, s.input, s.geometry, s.state);
        check(refused_for(refused, "no AsyncWait") && dev.ops.empty(), "gpu pass planted: a plan without its AsyncWait records nothing");
    }
    // Serial: no async queue, every dispatch on the graphics queue, UAV-to-read barriers, no fence.
    {
        RecordingDevice serial;
        serial.async = false;
        WaterGpuPass p;
        GpuScene t;
        gpu_scene(t, 2, false);
        check(p.begin_stage(serial, t.stage), "gpu pass serial: the stage");
        const WaterComputePlan sp = plan_water_compute(t.frame, t.bodies, t.input);
        check(p.record_async(serial, sp, t.bodies, t.input, t.geometry, t.state).empty(), "gpu pass serial: recorded");
        check(std::all_of(serial.ops.begin(), serial.ops.end(),
                          [](const RecordedOp& o) {
                              return (o.kind == RecordedOp::Kind::Dispatch && o.queue == WaterQueue::Graphics) || o.kind == RecordedOp::Kind::UavToRead;
                          }) &&
                  std::any_of(serial.ops.begin(), serial.ops.end(), [](const RecordedOp& o) { return o.kind == RecordedOp::Kind::UavToRead; }),
              "gpu pass serial: the graphics queue runs it all behind UAV-to-read barriers, no fence");
        // Planted: an async plan on a device without the queue is refused.
        serial.ops.clear();
        const WaterComputePlan ap = plan_water_compute(s.frame, s.bodies, s.input);
        check(refused_for(p.record_async(serial, ap, s.bodies, s.input, s.geometry, s.state), "without an async queue") && serial.ops.empty(),
              "gpu pass planted: an async plan on a device without an async queue is refused");
        p.end_stage(serial);
    }

    pass.end_stage(dev);
    std::size_t live = 0;
    for (const auto& [h, d] : dev.images) {
        live += dev.freed.count(h) == 0u ? 1u : 0u;
    }
    for (const auto& [h, b] : dev.buffers) {
        live += dev.freed.count(h) == 0u ? 1u : 0u;
    }
    check(live == 0u && pass.falls_image() == kNoWaterHandle, "gpu pass: nothing the stage made outlives it");
}

// The sea's headings (W-3): a spectrum of several headings, a swell from every side, the second copy of the waves crossing the
// first. The spreading keeps its energy (its integral 1) at any cooked spreading, holds a cross sea at a right angle and a
// soft one from behind; the six swell waves lie in all four quarters, none against another, each with its length and height
// as before; the shader's swell is the C++ one; the turn is a cross sea's. Planted: the cooked spreading alone (cos^16),
// the swell's old headings (all in one quarter), the old 35.4 degree turn.
float integral_of_spread(const WaveSpectrum& s) {
    double sum = 0.0;
    constexpr int kSteps = 3600;
    for (int i = 0; i < kSteps; ++i) {
        const double th = -std::numbers::pi + 2.0 * std::numbers::pi * (i + 0.5) / kSteps;
        sum += double{directional_spread(s, static_cast<float>(th))} * 2.0 * std::numbers::pi / kSteps;
    }
    return static_cast<float>(sum);
}

bool sea_of_headings(float at_zero, float at_right, float behind) {
    return at_zero > 0.0f && at_right >= 0.15f * at_zero && behind > 0.02f * at_zero;
}

void test_sea_headings() {
    WaveSpectrum s;
    s.direction = 0.0f;
    for (const float spread : {0.5f, 1.5f, 8.0f, 20.0f}) {
        s.spread = spread;
        check(std::fabs(integral_of_spread(s) - 1.0f) < 1e-3f, "sea headings: the spreading keeps the spectrum's energy at any cooked spreading");
    }
    s.spread = 8.0f;   // the pak's (fluid_pack.rs WAVE_SPREAD)
    const float zero = directional_spread(s, 0.0f), right = directional_spread(s, 0.5f * std::numbers::pi_v<float>),
                left = directional_spread(s, -0.5f * std::numbers::pi_v<float>), back = directional_spread(s, std::numbers::pi_v<float>);
    std::printf("sea headings: D at 0, 90, -90, 180 degrees: %.4f %.4f %.4f %.4f\n", zero, right, left, back);
    check(sea_of_headings(zero, right, back) && std::fabs(right - left) < 1e-5f, "sea headings: a cross sea each side and a soft sea from behind");
    const float old_zero = spread_lobe(8.0f, 0.0f), old_right = spread_lobe(8.0f, 0.5f * std::numbers::pi_v<float>),
                old_back = spread_lobe(8.0f, std::numbers::pi_v<float>);
    check(!sea_of_headings(old_zero, old_right, old_back), "sea headings: planted: the cooked cos^16 alone is refused");
    // Short crests: half a right angle off the wind the sea has over 0.8 of its energy, so no crest runs far beside the next.
    const auto short_crested = [](auto&& at) {
        const float turn = 0.25f * std::numbers::pi_v<float>;
        return at(turn) > 0.8f * at(0.0f) && at(2.0f * turn) > 0.5f * at(0.0f) && at(4.0f * turn) < 0.3f * at(0.0f);
    };
    check(short_crested([&s](float d) { return directional_spread(s, d); }), "sea headings: a sea of short crests that still has a heading");
    check(!short_crested([](float d) {
              const float turn = 1.30899694f;
              return 0.76f * spread_lobe(2.4f, d) + 0.09f * (spread_lobe(2.4f, d - turn) + spread_lobe(2.4f, d + turn)) + 0.06f * spread_lobe(2.4f, d - std::numbers::pi_v<float>);
          }), "sea headings: planted: the lobe of 2.4, whose crests lay side by side across Beach Bowl, is refused");

    const auto heading = [](float kx, float kz) { return std::atan2(kz, kx); };
    const auto quarters = [&](const auto& waves) {
        std::set<int> q;
        float worst = 0.0f;
        for (std::size_t i = 0; i < waves.size(); ++i) {
            float a = heading(waves[i][0], waves[i][1]);
            q.insert(static_cast<int>(std::floor((a < 0.0f ? a + 2.0f * std::numbers::pi_v<float> : a) / (0.5f * std::numbers::pi_v<float>))));
            for (std::size_t j = i + 1; j < waves.size(); ++j) {
                float d = std::fabs(a - heading(waves[j][0], waves[j][1]));
                d = d > std::numbers::pi_v<float> ? 2.0f * std::numbers::pi_v<float> - d : d;
                worst = std::max(worst, d);
            }
        }
        return std::pair<std::size_t, float>(q.size(), worst);
    };
    std::array<std::array<float, 2>, 6> now{};
    for (std::size_t i = 0; i < kSwell.size(); ++i) {
        now[i] = {kSwell[i].kx, kSwell[i].kz};
    }
    const auto [q_now, worst_now] = quarters(now);
    const float most_apart = 160.0f * std::numbers::pi_v<float> / 180.0f;
    check(q_now == 4u && worst_now < most_apart, "sea headings: the swell comes from all four quarters, no two waves against each other");
    // The swell as it stood to 12-20: each wave keeps its height, and stands shorter from crest to crest by one share, 2 to 2.5, so
    // the six slope 4 to 6 % on the mean: hills and hollows, where gold6's 2 % read as a flat sea.
    constexpr std::array<std::array<float, 3>, 6> kOld{{{0.0014271f, 0.0012517f, 2.9f}, {0.0022678f, 0.0007515f, 2.5f}, {0.0015989f, 0.0025458f, 2.2f},
                                                         {0.0033034f, 0.0018478f, 1.7f}, {0.0016031f, 0.0045205f, 1.2f}, {0.0060340f, 0.0003020f, 0.9f}}};
    float share_least = 9.0f, share_most = 0.0f, slope_now = 0.0f, slope_old = 0.0f;
    std::array<std::array<float, 2>, 6> old{};
    for (std::size_t i = 0; i < kOld.size(); ++i) {
        old[i] = {kOld[i][0], kOld[i][1]};
        const float was = std::hypot(kOld[i][0], kOld[i][1]), is = std::hypot(kSwell[i].kx, kSwell[i].kz);
        share_least = std::min(share_least, is / was), share_most = std::max(share_most, is / was);
        slope_old += 0.5f * was * kOld[i][2] * was * kOld[i][2], slope_now += 0.5f * is * kSwell[i].height * is * kSwell[i].height;
        check(kSwell[i].height == kOld[i][2], "sea headings: each swell wave keeps its height");
    }
    slope_now = kSwellScale * std::sqrt(slope_now), slope_old = kSwellScale * std::sqrt(slope_old);
    std::printf("sea headings: the swell slopes %.3f on the mean (over gold6's lengths %.3f)\n", slope_now, slope_old);
    const auto hills = [](float slope) { return slope > 0.04f && slope < 0.06f; };
    check(share_most - share_least < 1e-3f && share_least > 2.0f && share_most < 2.5f && hills(slope_now), "sea headings: the swell stands up in hills and hollows");
    check(!hills(slope_old), "sea headings: planted: the swell over gold6's lengths is refused");
    check(quarters(old).first == 1u, "sea headings: planted: the old swell, all in one quarter, is refused");
    // The shader's swell is this one, row for row.
    const std::string common = squash(strip_comments(shader_source("water/water_common.hlsli")));
    std::string rows;
    for (const SwellWave& w : kSwell) {
        char row[128];
        std::snprintf(row, sizeof row, "float4(%.7ff,%.7ff,%.1ff,%.1ff)", w.kx, w.kz, w.height, w.turns);
        rows += row;
        rows += ',';
    }
    check(common.find(rows) != std::string::npos, "sea headings: water_common.hlsli's kSwell is water_waves.h's, row for row");
    // The turn of the waves' second copy.
    const std::size_t at = common.find("staticconstfloat2kSeaTurn=float2(");
    float c = 0.0f, sn = 0.0f;
    if (at != std::string::npos) {
        const char* from = common.c_str() + at + std::strlen("staticconstfloat2kSeaTurn=float2(");
        char* rest = nullptr;
        c = std::strtof(from, &rest);
        sn = rest != nullptr && rest[0] == 'f' && rest[1] == ',' ? std::strtof(rest + 2, nullptr) : 0.0f;
    }
    const auto crossing = [](float cs, float sn2) {
        const float deg = std::atan2(sn2, cs) * 180.0f / std::numbers::pi_v<float>;
        return std::fabs(cs * cs + sn2 * sn2 - 1.0f) < 1e-5f && deg > 45.0f && deg < 65.0f;
    };
    check(crossing(c, sn), "sea headings: the waves' second copy crosses the first (45 to 65 degrees, a unit turn)");
    check(!crossing(0.81501920f, 0.57943394f), "sea headings: planted: the old 35.4 degree turn is refused");
}

// How water_common.hlsli lays the sea: each wave set twice, by constants read from its text.
struct SeaLayers {
    Vec2 share, turn, moved;
    Vec2 still;
    float stretch = 0.0f, stretch_lod = 0.0f, most = 0.0f;
};
SeaLayers sea_layers(const std::string& common) {
    const auto pair = [&common](const char* name) {
        const std::string head = std::string("static const float2 ") + name + " = float2(";
        std::size_t at = common.find(head);
        if (at == std::string::npos) {
            return Vec2{};
        }
        at += head.size();
        const float x = parse_number(common, at);
        return Vec2{x, parse_number(common, at)};
    };
    SeaLayers l;
    l.share = pair("kSeaShare"), l.turn = pair("kSeaTurn"), l.moved = pair("kSeaMoved"), l.still = pair("kSeaStill");
    l.stretch = shader_constant(common, "kSeaStretch")[0], l.stretch_lod = shader_constant(common, "kSeaStretchLod")[0];
    l.most = shader_constant(common, "kSeaDrawMost")[0];
    return l;
}
// A leading sea and a lower one across it: the energy of one, and no size in common that a few of either's waves make up.
bool sea_leads(Vec2 share, float stretch) {
    bool apart = std::fabs(stretch - 1.0f) > 0.1f;
    for (int n = 1; n <= 4; ++n) {
        for (int m = 1; m <= 4; ++m) {
            apart = apart && std::fabs(stretch - static_cast<float>(n) / static_cast<float>(m)) > 0.03f;
        }
    }
    return std::fabs(share.x * share.x + share.y * share.y - 1.0f) < 1e-4f && share.x > 1.3f * share.y && share.y > 0.4f && apart;
}

// The two layers of the sea (gold7: no waffle, no level stripes). Planted: gold6's two equal copies at one size.
void test_sea_layers() {
    const std::string common = strip_comments(shader_source("water/water_common.hlsli")), flat = squash(common);
    const SeaLayers l = sea_layers(common);
    check(sea_leads(l.share, l.stretch), "sea layers: a leading sea and a lower one across it, of one energy and two sizes");
    check(!sea_leads({0.70710678f, 0.70710678f}, 1.0f) && !sea_leads({0.70710678f, 0.70710678f}, 1.19f) && !sea_leads({0.84f, 0.54258640f}, 1.0f),
          "sea layers: planted: two equal copies, or two of one size, are refused");
    check(std::fabs(l.stretch_lod - std::log2(l.stretch)) < 1e-5f, "sea layers: the longer copy is read by its own footprint");
    check(flat.find("kSeaSteep=kSeaShare.x*kSeaShare.x+kSeaShare.y*kSeaShare.y/(kSeaStretch*kSeaStretch);") != std::string::npos &&
              squash(strip_comments(shader_source("rt/rt_sea.hlsli"))).find("variance+=kSeaSteep*heights[c]*heights[c]*lerp(") != std::string::npos,
          "sea layers: the slope the footprint hides is the two copies' own");
    // The slope and the shift lay the two alike.
    check(flat.find("kSeaTurn.x*p.y-kSeaTurn.y*p.x)/kSeaStretch+kSeaMoved;") != std::string::npos &&
              flat.find("returnkSeaShare.x*a+kSeaShare.y/kSeaStretch*sea_turned_back(b);") != std::string::npos &&
              flat.find("constfloat2side=kSeaShare.x*a.xz+kSeaShare.y*sea_turned_back(b.xz);") != std::string::npos &&
              flat.find("constfloatdrawn=kSeaShare.x*(a.w-1.0f)+kSeaShare.y/kSeaStretch*(b.w-1.0f);") != std::string::npos &&
              flat.find("heights[c]*(kSeaShare.x*a.y+kSeaShare.y*b.y)") != std::string::npos,
          "sea layers: height, shift, slope and area are one sea's");
    // Gusts: two octaves on the two finer sets, 1 on the mean.
    const std::string gust = squash(function_body(common, "float sea_gust("));
    check(gust.find("0.35f+1.3f*(0.68f*sea_noise(p+moved)+0.32f*sea_noise(2.63f*p+moved.yx))") != std::string::npos && count_of(squash(function_body(common, "float3 sea_gusts(")), "sea_gust(") == 3u,
          "sea layers: every set's gusts are two octaves of one mean");
    // A spring (0.25, the Observatory's) lies stiller than its share of the sea; a fountain (0.30), a pool, a lagoon (0.45) and the
    // open sea take theirs whole, and none of those is glass: the two finer sets stand at a pool's ripples at least, the widest does not.
    const auto part = [&l](float waves) {
        const float t = std::clamp((waves - l.still.x) / (l.still.y - l.still.x), 0.0f, 1.0f);
        return 0.35f + 0.65f * t * t * (3.0f - 2.0f * t);
    };
    const std::array<float, 3> pool = shader_constant(common, "kPoolRipples");
    check(l.still.x > 0.0f && part(0.25f) < 0.45f && part(0.30f) == 1.0f && part(0.45f) == 1.0f && part(1.0f) == 1.0f, "sea layers: a spring lies still, a fountain and a lagoon do not");
    const float lives_in_spring = (part(0.25f) - 0.35f) / 0.65f;
    check(pool[0] == 0.0f && pool[1] > 0.35f && pool[1] <= 0.5f && pool[2] > pool[1] && pool[2] <= 1.0f && pool[2] * lives_in_spring < 0.25f * part(0.25f),
          "sea layers: a pool's fine ripples have a least height, its long waves and a spring none");
    // What a shore leaves of the waves, and each set's share over a depth, by the shader's own numbers: a pool of 14 units keeps over half
    // its ripples' height, 4 units from its edge none; a lagoon laps as it did, and its ripples are its own share's, less over its sand.
    const auto two = [&common](const char* name) {
        const std::string head = std::string(name) + " = float2(";
        std::size_t at = common.find(head);
        if (at == std::string::npos) return Vec2{};
        at += head.size();
        const float x = parse_number(common, at);
        return Vec2{x, parse_number(common, at)};
    };
    const Vec2 bed = two("kPoolBed"), calm = two("kPoolWaves");
    const float shore = shader_constant(common, "kShoreCalm")[0], kept_most = shader_constant(common, "kPoolKept")[0], on_shore = shader_constant(common, "kShoreRipples")[0];
    const auto eased = [](float from, float to, float x) {
        const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const auto kept = [&](float depth, float waves, float most) {
        return std::max(eased(0.0f, shore, depth), most * eased(bed.x, bed.y, depth) * (1.0f - eased(calm.x, calm.y, waves)));
    };
    const auto fine = [&](float waves, float depth, bool pools_alone) {   // the finest set's share
        const float lives = eased(l.still.x, l.still.y, waves), raised = lives * (pools_alone ? 1.0f - eased(calm.x, calm.y, waves) : 1.0f);
        return std::max(waves * (0.35f + 0.65f * lives), pool[2] * raised) * std::lerp(on_shore, 1.0f, kept(depth, waves, kept_most));
    };
    check(kept(14.0f, 0.30f, kept_most) > 0.5f && kept(14.0f, 0.35f, kept_most) > 0.5f && kept(4.0f, 0.30f, kept_most) < 0.05f && kept(14.0f, 0.45f, kept_most) == eased(0.0f, shore, 14.0f),
          "pool ripples: a shallow pool lives, its edge and a lagoon's shore lie down");
    check(!(kept(14.0f, 0.30f, 0.0f) > 0.5f), "pool ripples: planted: by the shore's calm alone a pool is glass");
    std::printf("ripples: the finest of Beach Bowl's %.2f of the sea's over the deep, %.2f over 15 units of water (planted: raised as a pool's %.2f), Honeyhive's pools' %.2f\n",
                fine(0.45f, 900.0f, true), fine(0.45f, 15.0f, true), fine(0.45f, 900.0f, false), fine(0.35f, 14.0f, true));
    check(fine(0.45f, 900.0f, true) < 0.46f && fine(0.45f, 15.0f, true) < 0.30f && fine(0.35f, 14.0f, true) > 0.5f && fine(1.0f, 900.0f, true) == 1.0f,
          "ripples: a lagoon's are its own share's, less over its sand; a pool's stand");
    check(!(fine(0.45f, 900.0f, false) < 0.46f), "ripples: planted: raised with the pools a lagoon's are refused");
    const std::string share = squash(function_body(common, "float3 sea_share(")), over_bed = squash(function_body(common, "float sea_kept("));
    check(share.find("constfloatlives=smoothstep(kSeaStill.x,kSeaStill.y,waves),pool=lives*(1.0f-smoothstep(kPoolWaves.x,kPoolWaves.y,waves));") != std::string::npos &&
              share.find("constfloatfine=lerp(kShoreRipples,1.0f,sea_kept(waves,depth));") != std::string::npos &&
              share.find("returnmax(waves*lerp(0.35f,1.0f,lives),kPoolRipples*pool)*float3(1.0f,fine,fine);") != std::string::npos &&
              over_bed.find("returnmax(smoothstep(0.0f,kShoreCalm,bed),pool);") != std::string::npos &&
              squash(function_body(common, "float3 sea_heights(")).find("returnsea_share(waves,depth)*sea_gusts(p)*tanh(") != std::string::npos,
          "ripples: water_common.hlsli shares them so");
    const std::string surface = squash(strip_comments(shader_source("rt/rt_surface.hlsl"))), sea = strip_comments(shader_source("rt/rt_sea.hlsli"));
    check(surface.find("kept=over>=0.0f?0.0f:none?1.0f:sea_kept(water.waves,bed);") != std::string::npos, "pool ripples: rt_surface.hlsl keeps them");
    // The light on a bed: focused by the waves that are drawn over it, none finer than the pixel that sees it.
    const std::string bend = squash(function_body(sea, "float3 sea_curvature(SeaWater w,")), transmit = strip_comments(shader_source("rt/rt_transmit.hlsl"));
    check(bend.find("constfloat3share=sea_share(waves,depth);constfloatthrown=kCausticFold*depth*sqrt(kSeaSteep*dot(share*share,whole.xyz));constfloatreach=max(max(disc,thrown),1.0f);") != std::string::npos &&
              bend.find("constfloatkept=w.body!=0u?1.0f:sea_kept(waves,depth);") != std::string::npos && bend.find("*(kept/reach);") != std::string::npos,
          "bed light: by the waves drawn, each set by its own height");
    // The shortest wave let through just gathers its light on the bed: its two ends stand half a wave apart where depth x (1 - 1 / 1.333) x the
    // wave's curvature is 1 for the sea's slope on it. Planted: the quarter it was, whose waves had crossed three times over.
    const auto folds = [](double share_) { return 0.25 * std::acos(-1.0) / share_; };  // the light of a wave of twice that length, gathered so many times
    const double fold = shader_constant(sea, "kCausticFold")[0];
    check(folds(fold) <= 1.01 && folds(fold) >= 0.7 && !(folds(0.25) <= 1.01), "bed light: no line of a wave whose light has crossed before the bed; planted: the quarter is refused");
    // The bed is lit by the still surface over it, one way for all its pixels. Planted: by the wave each pixel's look came in through.
    const std::string lit = squash(transmit);
    const auto still = [](const std::string& text) {
        return text.find("constfloat3up=bed?water_still(int2(id.xy),at,s.at,look):n;") != std::string::npos && text.find("toward=water_sun(up);") != std::string::npos &&
               text.find("bed_sun_way(last.l.h,up,toward,") != std::string::npos && text.find("bed_sun(up,toward,") != std::string::npos;
    };
    std::string by_the_wave = lit;
    if (const std::size_t at_sun = by_the_wave.find("toward=water_sun(up);"); at_sun != std::string::npos) {
        by_the_wave.replace(at_sun, 21u, "toward=water_sun(n);");
    }
    check(still(lit) && !still(by_the_wave), "bed light: the sun's way to a bed is by the still surface; planted: by the pixel's own wave is refused");
    check(count_of(bend, "sea_rise") == 1u && bend.find("[loop]for(uintk=0u;k<4u;++k){") != std::string::npos && bend.find("=sea_rise_off_plane(words,w,") != std::string::npos,
          "bed light: one copy of the waves' read in every pass that shades a hit, its four ends in turn");
    const std::string traced = strip_comments(shader_source("rt/rt_common.hlsli"));
    const float drawn = shader_constant(traced, "kCausticDrawn")[0], shown = shader_constant(traced, "kCausticShown")[0];
    check(drawn >= 1.0f && drawn <= 2.0f && shown > 0.0f && shown < 1.0f &&
              squash(function_body(transmit, "float bed_caustic(")).find("max(disc,kCausticDrawn*drawn),depth);") != std::string::npos &&
              lit.find("drawn,deep_net?0.0f:2.0f*g_sun.w*lit_depth);") != std::string::npos &&
              lit.find("constfloatdrawn=-last.l.h.at.z*sea_drawn_angle()/max(abs(dot(normalize(last.l.h.at),up)),0.25f);") != std::string::npos,
          "bed light: no line finer than the finest wave drawn, and softer than the whole of it");
    // The water the eye looks at (rt_sea.hlsli sea_drawn_angle): no wave finer than a few pixels at 1440 lines is drawn, at every size of
    // picture the same; both kinds of water, their slopes read by a smooth curve.
    const float lines = shader_constant(sea, "kWaveLinesEach")[0];
    const auto fine_enough = [&](const std::string& text) {
        return count_of(text, "-place.z*sea_drawn_angle()") == 2u && text.find("g_sea_smooth=!falls;") != std::string::npos && text.find("g_sea_smooth=true;") != std::string::npos;
    };
    std::string by_the_pixel = surface;
    by_the_pixel.replace(by_the_pixel.find("-place.z*sea_drawn_angle()"), 26u, "-place.z*abs(g_ray.x)");
    // Finer than two and a half pixels the shallows are grain, by five the sea is glass (the owner's two verdicts of 12-22).
    const float steeper = shader_constant(sea, "kWavesShown")[0];
    check(1440.0f / lines >= 2.5f && 1440.0f / lines <= 4.0f && steeper >= 1.0f && steeper <= 1.5f &&
              squash(function_body(sea, "float2 sea_slopes_seen(")).find("sum+=(g_sea_smooth?kWavesShown:1.0f)*heights[c]*s/taps;") != std::string::npos && fine_enough(surface) &&
              squash(function_body(sea, "float sea_drawn_angle(")).find("returnmax(abs(g_ray.x),2.0f*abs(g_ray.w)/kWaveLinesEach);") != std::string::npos,
          "the sea seen: no wave of a pixel or two is drawn one by one");
    check(!fine_enough(by_the_pixel), "the sea seen: planted: waves as fine as the pixel are refused");
    // The four reads against the quadratic B-spline they stand for.
    const auto tent = [](float x) { return std::max(1.0f - std::abs(x), 0.0f); };
    const auto spline = [](float x) { x = std::abs(x); return x < 0.5f ? 0.75f - x * x : x < 1.5f ? 0.5f * (1.5f - x) * (1.5f - x) : 0.0f; };
    const auto off_most = [&](float off) {
        float most = 0.0f;
        for (float x = -2.0f; x <= 2.0f; x += 0.01f) {
            most = std::max(most, std::abs(0.5f * (tent(x - off) + tent(x + off)) - spline(x)));
        }
        return most;
    };
    check(squash(sea).find("off=0.28867513f*texel*exp2(fine);") != std::string::npos && off_most(0.28867513f) < 0.045f && !(off_most(0.0f) < 0.045f) && !(off_most(0.75f) < 0.045f),
          "the sea seen: its slopes lie on a smooth curve through the texels");
}

// Where the waves of a place are read (water_common.hlsli sea_place): the shader's own sums, by the constants of its text.
struct SeaWander {
    float reach = 0.0f, cell = 1.0f;
};
SeaWander sea_wander(const std::string& common) { return {shader_constant(common, "kSeaWander")[0], shader_constant(common, "kSeaWanderCell")[0]}; }
struct SeaPlaceAt {
    Vec2 at, by_x, by_z;
};
std::array<float, 3> noise_rise(float x, float y) {
    const auto corner = [](int i, int j) {
        std::uint32_t h = static_cast<std::uint32_t>(i) * 0x8DA6B343u ^ static_cast<std::uint32_t>(j) * 0xD8163841u;
        h ^= h >> 15u, h *= 0x2C1B3C6Du, h ^= h >> 12u;
        return static_cast<float>(h & 0xFFFFu) / 65535.0f;
    };
    const float cx = std::floor(x), cy = std::floor(y), tx = x - cx, ty = y - cy;
    const float fx = tx * tx * (3.0f - 2.0f * tx), fy = ty * ty * (3.0f - 2.0f * ty), dx = 6.0f * tx * (1.0f - tx), dy = 6.0f * ty * (1.0f - ty);
    const int i = static_cast<int>(cx), j = static_cast<int>(cy);
    const float a = corner(i, j), b = corner(i + 1, j), c = corner(i, j + 1), d = corner(i + 1, j + 1);
    return {std::lerp(std::lerp(a, b, fx), std::lerp(c, d, fx), fy), dx * std::lerp(b - a, d - c, fy), dy * (std::lerp(c, d, fx) - std::lerp(a, b, fx))};
}
SeaPlaceAt sea_place(SeaWander w, float x, float z) {
    const auto a = noise_rise(x / w.cell + 3.0f, z / w.cell + 71.0f), b = noise_rise(x / w.cell + 44.0f, z / w.cell + 9.0f);
    const float rise = 2.0f * w.reach / w.cell;
    return {{x + 2.0f * w.reach * (a[0] - 0.5f), z + 2.0f * w.reach * (b[0] - 0.5f)}, {1.0f + rise * a[1], rise * b[1]}, {rise * a[2], 1.0f + rise * b[2]}};
}

// The sea's surface as the mesh holds it (water_common.hlsli sea_shift over the two widest wave sets, gusts at their most) at quads of
// `quad` units: how many of its triangles lie turned over, and how the height goes with the area left (under 0: crests draw together).
struct SeaFolds {
    int turned = 0;
    double crest = 0.0;       // the height and the area's change, correlated
    double white = 0.0;       // the share of a sea of no gust under foam (water_optics.hlsli jacobian_foam's mean)
};
SeaFolds sea_folds(const std::array<std::vector<std::complex<float>>, 2>& h0, const SeaLayers& l, float choppiness, float gust, float most,
                   std::array<float, 2> foam, SeaWander wander = {}) {
    SeaFolds out;
    constexpr int n = 320;
    constexpr float quad = 8.0f;
    double hj = 0.0, hh = 0.0, jj = 0.0;
    int seen = 0;
    double white = 0.0;
    for (const float t : {0.0f, 61.7f, 143.2f, 219.9f}) {
        const std::array<CascadeField, 2> f{evaluate_cascade(h0[0], WaveSpectrum::kTiles[0], t, choppiness),
                                            evaluate_cascade(h0[1], WaveSpectrum::kTiles[1], t, choppiness)};
        const auto read = [&f](int c, float x, float z) {
            const float to = 256.0f / WaveSpectrum::kTiles[static_cast<std::size_t>(c)], u = x * to, v = z * to;
            const int i = static_cast<int>(std::floor(u)), j = static_cast<int>(std::floor(v));
            const float a = u - std::floor(u), b = v - std::floor(v);
            std::array<float, 4> s{};
            for (int k = 0; k < 4; ++k) {
                const auto& d = f[static_cast<std::size_t>(c)].displacement[static_cast<std::size_t>(((j + (k >> 1)) & 255) * 256 + ((i + (k & 1)) & 255))];
                const float w = ((k & 1) != 0 ? a : 1.0f - a) * ((k >> 1) != 0 ? b : 1.0f - b);
                for (std::size_t m = 0; m < 4u; ++m) s[m] += w * d[m];
            }
            return s;
        };
        std::vector<Vec2> at(static_cast<std::size_t>(n) * n);
        for (int z = 0; z < n; ++z) {
            for (int x = 0; x < n; ++x) {
                const float px = quad * static_cast<float>(x) + 17.0f * t, pz = quad * static_cast<float>(z) - 11.0f * t;
                const SeaPlaceAt on = sea_place(wander, px, pz);
                const float qx = (l.turn.x * on.at.x + l.turn.y * on.at.y) / l.stretch + l.moved.x, qz = (l.turn.x * on.at.y - l.turn.y * on.at.x) / l.stretch + l.moved.y;
                const float sideways = std::min(gust, most);
                const float even = 2.0f / (on.by_x.x * on.by_x.x + on.by_x.y * on.by_x.y + on.by_z.x * on.by_z.x + on.by_z.y * on.by_z.y);
                float h = 0.0f, sx = 0.0f, sz = 0.0f, area = 0.0f;
                for (int c = 0; c < 2; ++c) {
                    const auto a = read(c, on.at.x, on.at.y), b = read(c, qx, qz);
                    h += gust * (l.share.x * a[1] + l.share.y * b[1]);
                    sx += sideways * (l.share.x * a[0] + l.share.y * (l.turn.x * b[0] - l.turn.y * b[2]));
                    sz += sideways * (l.share.x * a[2] + l.share.y * (l.turn.y * b[0] + l.turn.x * b[2]));
                    area += sideways * (l.share.x * (a[3] - 1.0f) + l.share.y / l.stretch * (b[3] - 1.0f));
                }
                at[static_cast<std::size_t>(z * n + x)] = {px + even * (sx * on.by_x.x + sz * on.by_x.y), pz + even * (sx * on.by_z.x + sz * on.by_z.y)};
                hj += double{h} * area, hh += double{h} * h, jj += double{area} * area;
                ++seen, white += std::clamp((foam[0] - 1.0f - area) / (foam[0] - foam[1]), 0.0f, 1.0f);
            }
        }
        for (int z = 0; z + 1 < n; ++z) {
            for (int x = 0; x + 1 < n; ++x) {
                const Vec2 a = at[static_cast<std::size_t>(z * n + x)], b = at[static_cast<std::size_t>(z * n + x + 1)],
                           c = at[static_cast<std::size_t>((z + 1) * n + x)], d = at[static_cast<std::size_t>((z + 1) * n + x + 1)];
                out.turned += (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) <= 0.0f ? 1 : 0;
                out.turned += (c.x - d.x) * (b.y - d.y) - (c.y - d.y) * (b.x - d.x) <= 0.0f ? 1 : 0;
            }
        }
    }
    out.crest = hj / std::sqrt(std::max(hh * jj, 1e-12));
    out.white = white / seen;
    return out;
}

// The sea over the plane, its two widest wave sets each laid twice with their own gusts, 512 places a side at 24 units: how like itself it
// is a tile further on (1: the same waves again), the most of the eight ways round.
double sea_likeness(const std::array<std::vector<std::complex<float>>, 2>& h0, const SeaLayers& l, SeaWander wander) {
    constexpr int n = 512;
    constexpr float quad = 24.0f;
    const std::array<CascadeField, 2> f{evaluate_cascade(h0[0], WaveSpectrum::kTiles[0], 41.3f, 0.0f), evaluate_cascade(h0[1], WaveSpectrum::kTiles[1], 41.3f, 0.0f)};
    const auto height = [&](float x, float z) {
        const SeaPlaceAt on = sea_place(wander, x, z);
        const float qx = (l.turn.x * on.at.x + l.turn.y * on.at.y) / l.stretch + l.moved.x, qz = (l.turn.x * on.at.y - l.turn.y * on.at.x) / l.stretch + l.moved.y;
        const auto read = [&](std::size_t c, float u, float v) {
            const float to = 256.0f / WaveSpectrum::kTiles[c], a = u * to, b = v * to;
            const int i = static_cast<int>(std::floor(a)), j = static_cast<int>(std::floor(b));
            const float s = a - std::floor(a), t = b - std::floor(b);
            const auto at = [&](int p, int q) { return f[c].displacement[static_cast<std::size_t>(((j + q) & 255) * 256 + ((i + p) & 255))][1]; };
            return std::lerp(std::lerp(at(0, 0), at(1, 0), s), std::lerp(at(0, 1), at(1, 1), s), t);
        };
        const float swell = 0.85f + 0.3f * noise_rise(x / 2100.0f + 5.0f, z / 2100.0f + 9.0f)[0];  // the widest set's slight gusts
        return swell * (l.share.x * read(0, on.at.x, on.at.y) + l.share.y * read(0, qx, qz)) + l.share.x * read(1, on.at.x, on.at.y) + l.share.y * read(1, qx, qz);
    };
    std::vector<float> field(static_cast<std::size_t>(n) * n);
    for (int z = 0; z < n; ++z) {
        for (int x = 0; x < n; ++x) field[static_cast<std::size_t>(z * n + x)] = height(quad * static_cast<float>(x) - 6000.0f, quad * static_cast<float>(z) - 6000.0f);
    }
    double most = 0.0;
    for (int way = 0; way < 8; ++way) {
        const float turn = static_cast<float>(way) * 0.25f * std::numbers::pi_v<float>;
        const float reach = WaveSpectrum::kTiles[0] * (way % 2 == 0 ? 1.0f : std::numbers::sqrt2_v<float>);  // the tile's side, and its diagonal
        const float dx = reach * std::cos(turn), dz = reach * std::sin(turn);
        double ab = 0.0, aa = 0.0, bb = 0.0;
        for (int z = 0; z < n; z += 3) {
            for (int x = 0; x < n; x += 3) {
                const double a = field[static_cast<std::size_t>(z * n + x)], b = height(quad * static_cast<float>(x) - 6000.0f + dx, quad * static_cast<float>(z) - 6000.0f + dz);
                ab += a * b, aa += a * a, bb += b * b;
            }
        }
        most = std::max(most, ab / std::sqrt(std::max(aa * bb, 1e-12)));
    }
    return most;
}

// No two tiles of the sea alike (gold7): the place the waves are read at wanders, and their light turns with it. Planted: no wander, and
// a slope left as it was read.
void test_sea_wander() {
    const std::string common = strip_comments(shader_source("water/water_common.hlsli")), flat = squash(common);
    const SeaWander w = sea_wander(common);
    const SeaLayers l = sea_layers(common);
    WaveSpectrum fresh;
    fresh.wind_speed = 600.0f;
    fresh.fetch = 150000.0f;
    const WaveSpectrum open;
    const auto alike = [&l](const WaveSpectrum& s, SeaWander by) { return sea_likeness({initial_spectrum(s, 0u, 1u), initial_spectrum(s, 1u, 1u)}, l, by); };
    const double sea = alike(open, w), bay = alike(fresh, w), still = alike(open, {});
    // How the place read moves as the place does, against the place itself a little further on; and the most it draws the waves out.
    float off = 0.0f, drawn = 0.0f, unturned = 0.0f;
    for (int k = 0; k < 4000; ++k) {
        const float x = 173.0f * static_cast<float>(k % 63) - 5000.0f, z = 211.0f * static_cast<float>(k / 63) - 6000.0f;
        const SeaPlaceAt p = sea_place(w, x, z), px = sea_place(w, x + 4.0f, z), mx = sea_place(w, x - 4.0f, z), pz = sea_place(w, x, z + 4.0f), mz = sea_place(w, x, z - 4.0f);
        const float a = (px.at.x - mx.at.x) / 8.0f, b = (px.at.y - mx.at.y) / 8.0f, c = (pz.at.x - mz.at.x) / 8.0f, d = (pz.at.y - mz.at.y) / 8.0f;
        off = std::max({off, std::fabs(a - p.by_x.x), std::fabs(b - p.by_x.y), std::fabs(c - p.by_z.x), std::fabs(d - p.by_z.y)});
        unturned = std::max({unturned, std::fabs(a - 1.0f), std::fabs(b), std::fabs(c), std::fabs(d - 1.0f)});
        drawn = std::max({drawn, std::hypot(p.by_x.x, p.by_x.y), std::hypot(p.by_z.x, p.by_z.y), 1.0f / std::hypot(p.by_x.x, p.by_x.y), 1.0f / std::hypot(p.by_z.x, p.by_z.y)});
    }
    std::printf("sea wander: a tile further on the open sea is like itself by %.2f, Buoy Base's by %.2f (planted: no wander %.2f); its slopes off by %.4f at the most (unturned %.2f), "
                "a wave drawn %.2f times at the most\n", sea, bay, still, off, unturned, drawn);
    check(sea < 0.25 && bay < 0.1, "sea wander: no two tiles of the sea are alike");
    check(still > 0.5, "sea wander: planted: without it the sea comes again a tile further on");
    check(off < 0.004f && unturned > 0.1f, "sea wander: the light turns as the place it is read at does");
    check(drawn < 1.5f, "sea wander: no wave is drawn out past half its size");
    check(flat.find("returnfloat2(dot(rise,q.by_x),dot(rise,q.by_z));") != std::string::npos && flat.find("q.at+=off.x*q.by_x+off.y*q.by_z;") != std::string::npos &&
              flat.find("q.at=p+2.0f*kSeaWander*(float2(x.x,z.x)-0.5f);q.by_x=float2(1.0f+rise*x.y,rise*z.y);q.by_z=float2(rise*x.z,1.0f+rise*z.z);") != std::string::npos &&
              flat.find("sum.xz=sea_by_place(place,sum.xz)*(2.0f/(dot(place.by_x,place.by_x)+dot(place.by_z,place.by_z)));") != std::string::npos,
          "sea wander: water_common.hlsli reads it so");
    const std::string mesh = squash(strip_comments(shader_source("water/water_displace_clipmap.hlsl"))), light = strip_comments(shader_source("rt/rt_sea.hlsli")), lit = squash(light);
    check(mesh.find("constSeaPlaceplace=sea_place(p);") != std::string::npos && mesh.find("d.slopes=sea_by_place(place,d.slopes);") != std::string::npos,
          "sea wander: the mesh takes it");
    check(squash(function_body(light, "float2 sea_slopes_seen(")).find("returnsea_by_place(place,sum);") != std::string::npos && count_of(lit, "sea_place(") == 3u &&
              lit.find("l.place=sea_beside(seen,l.p-here);") != std::string::npos && lit.find("constSeaPlaceplace=sea_beside(seen,p-here);") != std::string::npos,
          "sea wander: and every read of its light");
}

// The crests drawn to peaks (gold7), by the choppiness every stage runs at, and no water folded over itself. Planted: the shift's sign
// as gold6 had it (peaked troughs, round crests) and a choppiness past the bound (folds).
void test_choppiness() {
    WaterStageData golden;
    check(load_water_pak(std::as_bytes(std::span(kGolden)), golden) == PakError::None, "choppiness: the golden stage loads");
    const float now = stage_waves(golden).choppiness, none = stage_waves(WaterStageData{}).choppiness;
    check(std::fabs(now + 1.28f) < 1e-5f && std::fabs(none + 1.28f) < 1e-5f && -now >= 1.25f && -now <= 1.35f,
          "choppiness: 1.6 times the cook's open sea, whatever the body's share, and toward the crests");
    // A calm body first, as Beach Bowl's lagoon: the cook gave it the share of the choppiness once, the shaders do again.
    Blob calm_blob = blob_of(kGolden, std::size(kGolden));
    constexpr float kCalm = 0.45f, kCooked = 0.8f;
    put_f32(calm_blob, 96 + offsetof(NfldBody, waves), kCalm);
    put_f32(calm_blob, 96 + offsetof(NfldBody, choppiness), kCalm * kCooked);
    reseal(calm_blob);
    WaterStageData calm;
    check(load_water_pak(calm_blob.span(), calm) == PakError::None && calm.body_desc(0).waves == kCalm && calm.spectrum(0).choppiness < 0.5f * kCooked &&
              std::fabs(stage_waves(calm).choppiness - now) < 1e-5f,
          "choppiness: a calm body's sea is as steep in itself as the open one, its share taken once");
    // A ball of water in space has the whole share of the waves the cook gives it (the owner, 12-23: Good Egg's and Drip Drop's had none left).
    Blob ball_blob = blob_of(kGolden, std::size(kGolden));
    put_u32(ball_blob, 96 + offsetof(NfldBody, kind), static_cast<std::uint32_t>(FluidBodyKind::Sphere));
    put_f32(ball_blob, 96 + offsetof(NfldBody, waves), 1.0f);
    put_f32(ball_blob, 96 + offsetof(NfldBody, choppiness), kCooked);
    reseal(ball_blob);
    WaterStageData ball;
    check(load_water_pak(ball_blob.span(), ball) == PakError::None && ball.body_desc(0).waves == 1.0f && std::fabs(stage_waves(ball).choppiness - now) < 1e-5f,
          "a ball of water has the open sea's waves");
    const std::string pass = squash(strip_comments(read_text(std::string(GALAXY_WATER_SHADER_ROOT) + "/../src/render/water/water_gpu_pass.cpp")));
    check(pass.find("out.choppiness=-std::min(cooked*kChoppinessGain,kChoppinessMost);") != std::string::npos &&
              pass.find("kChoppinessGain=1.6f,kChoppinessMost=1.45f;") != std::string::npos, "choppiness: held under 1.45");
    const SeaLayers l = sea_layers(strip_comments(shader_source("water/water_common.hlsli")));
    const std::string optics = strip_comments(shader_source("water/water_optics.hlsli"));
    const std::array<float, 2> foam{shader_constant(optics, "kFoamJacobian")[0], shader_constant(optics, "kFoamJacobianFull")[0]};
    constexpr float kGustMost = 0.35f + 1.3f;
    const WaveSpectrum open;
    const std::array<std::vector<std::complex<float>>, 2> h0{initial_spectrum(open, 0u, 1u), initial_spectrum(open, 1u, 1u)};
    const SeaWander wander = sea_wander(strip_comments(shader_source("water/water_common.hlsli")));
    const SeaFolds sea = sea_folds(h0, l, now, kGustMost, l.most, foam, wander), still = sea_folds(h0, l, now, 1.0f, l.most, foam);
    const SeaFolds gold6 = sea_folds(h0, l, 0.8f, 1.0f, l.most, foam), past = sea_folds(h0, l, 2.4f * now / 1.28f, kGustMost, kGustMost, foam);
    const SeaFolds wide = sea_folds(h0, l, now, 1.0f, l.most, {0.9f, 0.4f});  // gold6's threshold
    // The wind the code-drawn seas are cooked with (Beach Bowl, Buoy Base): lower waves, their crests white still.
    WaveSpectrum fresh;
    fresh.wind_speed = 600.0f;
    fresh.fetch = 150000.0f;
    const SeaFolds buoy = sea_folds({initial_spectrum(fresh, 0u, 1u), initial_spectrum(fresh, 1u, 1u)}, l, now, 1.0f, l.most, foam);
    std::printf("choppiness: %.2f: %d triangles turned over in the strongest gust, height against area %.2f, %.1f %% of the open sea white, %.1f %% of Buoy Base's; "
                "planted: gold6's sign %.2f, 2.4 turns %d over, gold6's foam %.0f %%\n",
                now, sea.turned, still.crest, 100.0 * still.white, 100.0 * buoy.white, gold6.crest, past.turned, 100.0 * wide.white);
    check(sea.turned == 0, "choppiness: no triangle of the open sea turns over, in the strongest gust");
    check(still.crest < -0.5, "choppiness: the water draws together at the crests");
    check(gold6.crest > 0.5, "choppiness: planted: gold6's sign drew it together in the troughs");
    check(past.turned > 100, "choppiness: planted: past the bound the sea folds over itself");
    check(foam[1] > 0.0f && foam[1] < foam[0] && still.white < 0.08 && buoy.white > 0.005 && buoy.white < 0.04 && buoy.turned == 0,
          "whitecaps: the steepest crests alone whiten, on both seas");
    check(wide.white > 0.10, "whitecaps: planted: gold6's threshold is refused");
    // Beach Bowl's bay, its waves 0.45 of the open sea's, is calm: no crest of it whitens (the owner, 12-22: no flecks).
    const std::array<std::vector<std::complex<float>>, 2> bay0{initial_spectrum(fresh, 0u, 1u), initial_spectrum(fresh, 1u, 1u)};
    const SeaFolds bay = sea_folds(bay0, l, now, 0.45f, l.most, foam);
    check(bay.white < 0.0015 && bay.turned == 0, "whitecaps: a calm bay has none");
}

// The light far water sends over a finite way.
void test_far_light() {
    const std::string common = strip_comments(shader_source("rt/rt_common.hlsli"));
    const float down = shader_constant(common, "kUnderDown")[0];
    check(squash(function_body(common, "float rt_under_sent(")).find("return1.0f-pow(max(sight,0.0f),1.0f-kUnderDown*rise);") != std::string::npos, "far light: the sum over the way");
    for (const float rise : {-1.0f, 0.0f, 1.0f}) {
        const float sight = 0.7f, whole = -std::log(sight);
        double sum = 0.0;
        for (int i = 0; i < 4000; ++i) {
            const double t = (i + 0.5) / 4000.0 * whole;
            sum += std::exp(-t * (1.0 - down * rise)) * whole / 4000.0;
        }
        const double sent = (1.0 - std::pow(sight, 1.0 - down * rise)) / (1.0 - down * rise);
        check(std::fabs(sent - sum) < 1e-3, "far light: as much as the water on the way sends");
        check(rise <= 0.0f || (1.0 - sight) / (1.0 - down * rise) > 2.0 * sum, "far light: planted: the endless way's share is refused looking up");
    }
}

// What water gives the light besides its normal (gold7): the sun's glint on a smooth film, the sun through a raised crest and the
// waves' white water, in the clear layer's material (rt_surface.hlsl) and read there for water alone (rt_clear.hlsl).
void test_water_light() {
    const std::string clear = strip_comments(shader_source("rt/rt_clear.hlsl")), surface = strip_comments(shader_source("rt/rt_surface.hlsl"));
    const std::string c = squash(clear), s = squash(surface);
    const auto film = [](float v) { return v >= 0.025f && v <= 0.035f; };
    check(film(shader_constant(clear, "kWaterGlint")[0]) && c.find("water?clamp(material_rough,kWaterGlint,kSeaGlitter):max(material_rough,kGlassGlint)") != std::string::npos &&
              c.find("(water?sun_path(still,look)/(1.0f+pow(material_rough/kSeaGlitter,4.0f)):1.0f)") != std::string::npos,
          "glint: water's own film is smooth; what its hidden waves turn away they take from it, and make it no wider");
    check(!film(0.15f), "glint: planted: gold6's 0.15, one milky sheet, is refused");

    // The crest's light: g, by the wave's height over the still surface, how far the shore lets it stand and the body's share.
    const std::string own = squash(function_body(surface, "float2 water_own("));
    const float start = shader_constant(surface, "kCrestSssStart")[0];
    const std::size_t span_at = surface.find("kCrestSssSpan = ");
    const float span = span_at != std::string::npos ? std::strtof(surface.c_str() + span_at + std::strlen("kCrestSssSpan = "), nullptr) : 0.0f;
    check(own.find("constfloatcrest=saturate((m.crest_height-kCrestSssStart)/kCrestSssSpan)*kept*saturate(m.waves_scale*1.4f);returnfloat2(crest,foam);") != std::string::npos &&
              start > 0.0f && span > 5.0f && span < 60.0f,
          "crest light: a raised crest's alone, none in a trough or on a still pool");
    const std::string clear_part = between(s, "#ifNEBULA_RT_SURFACE_CLEARif(second&&class_==kClassWater){", "#endif");
    check(clear_part.find("p.material.ga=waves_own;}") != std::string::npos &&
              s.find("p.material=float4(sqrt(sqrt(saturate(variance))),waves_own.x,float((class_&15u)|flags)/255.0f,waves_own.y);") != std::string::npos &&
              s.find("p.material=float4(rough,paint.metal,float((class_&15u)|flags)/255.0f,1.0f-relief_shade);") != std::string::npos,
          "crest light, white water: packed in the clear layer's material g and a for water, the opaque layer's as it was");
    check(c.find("constfloat2waves_own=water?g_material.Load(here).ga:float2(0.0f,0.0f);constfloatcrest_sss=waves_own.x,wave_foam=rt_eye_under()?0.0f:waves_own.y;") != std::string::npos,
          "crest light, white water: read for water alone, its white water from above alone");
    check(c.find("under+=rt_water_body()*kCrestHue*sun*v*(crest_sss*(toward*toward*toward+kCrestWrap*saturate(1.0f-c)));") != std::string::npos &&
              c.find("}elseif(water){constfloattoward=saturate(dot(look,rt_sun_about(n)));") != std::string::npos &&
              c.find("under+=rt_water_body()") < c.find("constfloat3below=keep_rgb*under*film_dye+froth;"),
          "crest light: the sun that reaches it alone, in the stage's own water, under the mirror and beside the white water");
    const std::array<float, 3> hue = shader_constant(clear, "kCrestHue");
    check(hue[0] <= 1.0f && hue[1] >= 1.0f && hue[1] <= 1.4f && hue[2] >= 1.0f && hue[2] <= 1.4f, "crest light: a shade toward teal, no neon");

    // White water: the crests' only on an open sea, the shore's thinned to nothing at its edge, both without a jump in the hour.
    const std::string foam = squash(function_body(surface, "float water_foam("));
    check(foam.find("jacobian_foam(m.jacobian)*smoothstep(0.55f,0.90f,m.waves_scale);") != std::string::npos && foam.find("cover=foam_lace(on,cover,pixel);") != std::string::npos,
          "whitecaps: laced, and none on a lagoon, a spring or a pool");
    check(foam.find("floatcover=jacobian_foam(") != std::string::npos && count_of(foam, "jacobian_foam(") == 1u, "whitecaps: the open sea's alone");
    check(foam.find("cover=max(cover,saturate(swash)*smoothstep(0.30f,0.45f,m.waves_scale));") != std::string::npos, "shore foam: none in a spring's basin");
    const float reach = shader_constant(surface, "kShoreFoamDepth")[0];
    check(reach >= 24.0f && reach <= 32.0f && foam.find("if(m.depth>=0.0f&&m.depth<kShoreFoamDepth){constfloatnear_=1.0f-m.depth/kShoreFoamDepth;") != std::string::npos &&
              foam.find("constfloatswash=near_*near_*lap+near_*saturate(") != std::string::npos,
          "shore foam: over the last of the depth, thinned to nothing at its edge");
    for (const char* time : {"kShorePulseTime", "kFoamDriftTime"}) {
        const float laps = 3600.0f / shader_constant(surface, time)[0];
        check(laps > 1.0f && std::fabs(laps - std::round(laps)) < 1e-3f, "white water: its times close in the stage clock's hour");
    }
    const std::string noise = squash(function_body(surface, "float foam_noise("));
    check(count_of(noise, "sea_noise(") == 2u && noise.find("returnlerp(0.5f,n,saturate(") != std::string::npos,
          "white water: two octaves, their mean where a pixel spans them (no sparkle)");
    const std::string lace = squash(function_body(surface, "float foam_lace("));
    check(count_of(lace, "foam_net(") == 2u && lace.find("*smoothstep(0.10f,0.45f,cover)*lerp(kFoamThin,1.0f,smoothstep(0.10f,0.60f,cover))*") != std::string::npos && shader_constant(surface, "kFoamThin")[0] <= 0.6f && lace.find("returnlerp(0.8f*cover,white,saturate(1.5f-5.0f*pixel/kFoamCell));") != std::string::npos,
          "white water: threads of two octaves, their cover evenly where a pixel spans them");
    // The strip before the sand is a shore: the texels under the dry sand hold what lies far under it.
    const std::string sea = strip_comments(shader_source("rt/rt_sea.hlsli")), flat = squash(sea);
    const float wall = shader_constant(sea, "kShoreWall")[0], steep = shader_constant(sea, "kShoreSteep")[0];
    const auto shore = [](std::array<float, 4> beds, std::array<float, 4> shares, float step, float none) {
        const float least = *std::min_element(beds.begin(), beds.end());
        float sum = 0.0f, held = 0.0f, wet = 1e6f;
        for (std::size_t k = 0; k < 4u; ++k) {
            const float w = beds[k] <= least + step ? shares[k] : 0.0f;
            sum += w * beds[k], held += w;
            wet = beds[k] > 0.0f ? std::min(wet, beds[k]) : wet;
        }
        return wet > none && *std::max_element(beds.begin(), beds.end()) > 0.0f ? wet : sum / std::max(held, 1e-4f);
    };
    const std::array<float, 4> beach{4298.25f, 0.75f, 5.0f, 7.5f}, shares{0.4f, 0.1f, 0.3f, 0.2f};  // Beach Bowl's own, texel (60, 343)
    check(wall >= 50.0f && wall <= 200.0f && shore(beach, shares, wall, steep) < reach && shore(beach, shares, 1e9f, steep) > 1000.0f,
          "shore foam: the last strip before the sand is a shore (planted: by every texel it is the deep)");
    // A texel without water is a shore's edge beside a shallow one alone. Gusty Garden's fountain, 25 units a texel: its rim, no floor
    // within reach beside it, and the foot of its pillar; then a beach's edge, which stays one.
    const std::array<float, 4> even{0.25f, 0.25f, 0.25f, 0.25f};
    for (const std::array<float, 4>& basin : {std::array<float, 4>{0.0f, 0.0f, 1e6f, 1e6f}, std::array<float, 4>{0.0f, 45.0f, 1e6f, 1e6f}, std::array<float, 4>{0.0f, 231.0f, 232.0f, 1e6f}}) {
        check(shore(basin, even, wall, steep) >= reach && shore(basin, even, wall, 1e9f) < reach,
              "shore foam: none along a basin's rim or its pillar's foot (planted: a texel without water alone makes its cell a shore)");
    }
    check(steep >= reach && steep <= 45.0f && shore({0.0f, 0.0f, 7.0f, 10.0f}, even, wall, steep) == 4.25f && shore({0.0f, 0.0f, 0.0f, 0.0f}, even, wall, steep) == 0.0f,
          "shore foam: a beach's edge keeps its own, and so does water over what stands above it");
    // The top edge of a wall a hand under water: one shallow texel with the basin's floor round it (Buoy Base, texel (182, 16)). A corner of a
    // beach over a floor within reach has shallow water on two sides.
    const float under = shader_constant(sea, "kShoreUnder")[0], close = shader_constant(sea, "kShoreNear")[0];
    const auto edge = [&](std::array<float, 4> beds, std::array<float, 4> round, float sides) {
        const float most = *std::min_element(beds.begin(), beds.end()) + wall;
        const bool dropped = std::any_of(beds.begin(), beds.end(), [&](float b) { return b > most && b <= under; });
        const auto shallow = std::count_if(round.begin(), round.end(), [&](float b) { return b > 0.0f && b <= close; });
        return dropped && static_cast<float>(shallow) < sides ? steep : shore(beds, even, wall, steep);
    };
    const std::array<float, 4> top{359.8f, 357.0f, 359.0f, 8.5f};
    check(under >= 500.0f && under <= 2000.0f && close >= reach && close <= wall && edge(top, {357.0f, 0.0f, 359.0f, 12.0f}, 2.0f) >= reach && edge(top, {357.0f, 0.0f, 359.0f, 12.0f}, 0.0f) < reach,
          "shore foam: none on the top edge of a wall under water (planted: its one texel fills the cell)");
    check(edge(top, {357.0f, 14.0f, 359.0f, 12.0f}, 2.0f) == 8.5f && edge(beach, {4298.0f, 0.0f, 0.0f, 9.0f}, 2.0f) < reach, "shore foam: a beach's corner keeps its own");
    check(flat.find("[branch]if(least<=kShoreSteep&&any((1.0f-kept)*step(beds,kShoreUnder)>0.0f)){constint2at=i0+(wet.x==least?int2(0,0):wet.y==least?int2(1,0):wet.z==least?int2(0,1):int2(1,1));") !=
                  std::string::npos && flat.find("shore=dot(step(round_,kShoreNear)*(1.0f-step(round_,0.0f)),float4(1.0f,1.0f,1.0f,1.0f))>1.5f?shore:kShoreSteep;}returndot(shares,beds);") != std::string::npos,
          "shore foam: its neighbours are asked, the waves' depth stays every texel's");
    check(flat.find("constfloat4wet=beds+step(beds,0.0f)*kDeepDepth;constfloatleast=min(min(wet.x,wet.y),min(wet.z,wet.w));constfloat4kept=step(beds,min(min(beds.x,beds.y),"
                    "min(beds.z,beds.w))+kShoreWall);constfloat4beach=shares*kept;shore=least>kShoreSteep&&any(beds>0.0f)?least:dot(beach,beds)/max(dot(beach,float4(1.0f,1.0f,1.0f,1.0f)),1e-4f);") !=
                  std::string::npos && count_of(flat, ",stretch,shore,variance,meta);") == 1u && count_of(flat, ",long_,shore,unseen,seen);") == 1u,
          "shore foam: that depth is what the foam is given");
}

#if defined(GALAXY_WATER_RT_DEVICE_TESTS)
// The pass on the tracer's back end (rt/rt_water_device.h) over its stand-in (rt/rt_backend_fake.h): every program made
// from its shaders.tsv row over the pass's layouts; every dispatch the pass records passes the back end's own checks
// (rt_program.cpp program_check: kinds, dimensions, mips, layers, no mip both read and written); the async plan's work and
// its uploads go into the async queue's commands, submitted at the signal and waited for by the graphics queue; a frame
// that uploaded into the graphics commands runs serial; freed handles go only after the frames in flight.
void test_rt_device() {
    namespace rt = galaxy::render::rt;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    rt::fake::Log& log = rt::fake::log();
    rt::Backend backend;
    check(backend.start(nullptr, nullptr), "rt device: the stand-in back end starts");
    log.async_queue = true;  // after the start, which clears the log
    rt::RtWaterDevice dev(backend);
    check(dev.make_programs() && log.programs == kWaterPrograms && log.program_refusals == 0u,
          "rt device: the eight programs are made over the pass's layouts");
    std::vector<std::uint8_t> arena(1u << 22);
    std::size_t used = 0;
    const auto allocate = [&](std::size_t bytes, std::size_t alignment) {
        used = (used + alignment - 1u) / alignment * alignment;
        if (used + bytes > arena.size()) {
            return rt::RtWaterUpload{};
        }
        const rt::RtWaterUpload at{arena.data() + used, 0x10000000u + used};
        used += bytes;
        return at;
    };
    static int frame_commands, descriptors, graphics_queue;
    const auto frame_of = [&](std::uint64_t index) {
        return rt::RtWaterFrame{&frame_commands, static_cast<unsigned>(index % 2u), &descriptors, &graphics_queue, index, allocate, {}};
    };
    const auto begin = [&](std::uint64_t index) {
        backend.frame(static_cast<unsigned>(index % 2u));
        backend.begin(&frame_commands, static_cast<unsigned>(index % 2u), &descriptors);
        dev.begin_frame(frame_of(index));
    };
    const auto end = [&] {
        dev.end_frame();
        backend.end();
    };
    const auto names_match = [&](const WaterComputePlan& plan, std::size_t from) {
        std::vector<std::string> want;
        for (const ComputeDispatch& d : plan.dispatches) {
            if (const auto p = water_program_of(d.pass); p.has_value()) {
                want.emplace_back(water_program(*p).table_name);
            }
        }
        std::vector<std::string> got;
        for (std::size_t i = from; i < log.program_dispatches.size(); ++i) {
            got.push_back(log.program_dispatches[i].name);
        }
        return !want.empty() && got == want;
    };

    // Frame 1: the stage's resources are filled into the graphics commands, so this frame's water runs serial there.
    GpuScene s;
    gpu_scene(s, 1, false);
    WaterGpuPass pass;
    begin(1);
    check(pass.begin_stage(dev, s.stage) && dev.stats().graphics_uploads > 0u && !dev.async_compute(),
          "rt device: the stage fills the graphics commands, and that frame runs no async work");
    s.input.separate_families = dev.separate_families();
    const WaterComputePlan p1 = plan_water_compute(s.frame, s.bodies, s.input);
    const std::vector<std::string> why1 = pass.record_async(dev, p1, s.bodies, s.input, s.geometry, s.state);
    for (const std::string& w : why1) {
        std::printf("  (%s)\n", w.c_str());
    }
    if (pass.stats().refused != 0u || log.dispatch_refusals != 0u || log.faults != 0u) {
        std::printf("  (refused %u, back end refusals %u, faults %u, device refused %u: %s)\n", pass.stats().refused, log.dispatch_refusals,
                    log.faults, dev.stats().refused, dev.stats().last_refusal != nullptr ? dev.stats().last_refusal : "-");
        std::printf("  (the back end: %s)\n", log.last_dispatch_refusal.c_str());
    }
    check(why1.empty() && pass.stats().refused == 0u, "rt device: the serial frame is recorded");
    check(names_match(p1, 0) && log.dispatch_refusals == 0u && log.faults == 0u &&
              std::none_of(log.program_dispatches.begin(), log.program_dispatches.end(), [](const auto& d) { return d.async; }) &&
              log.program_reads > 0u && log.async_submits == 0u,
          "rt device: serial: every planned program on the graphics commands, each passing the back end's checks, behind its read barriers");
    std::uint32_t format = 0;
    const void* falls = pass.falls_view(dev, format);
    check(falls != nullptr && format == static_cast<std::uint32_t>(rt::ImageFormat::Rgba32f) && log.filled_program_images > 0u,
          "rt device: the falls' table is a filled RGBA32F program image the tracer reads");
    end();

    // Frame 2: nothing uploaded: the plan is async, its work in the async queue's commands, submitted once and waited for.
    begin(2);
    gpu_scene(s, 2, dev.async_compute());
    s.input.separate_families = dev.separate_families();
    check(s.input.async_compute, "rt device: a frame with no graphics uploads runs its water async");
    const std::size_t from2 = log.program_dispatches.size();
    const std::uint32_t fills2 = log.filled_buffers + log.filled_program_images;
    const WaterComputePlan p2 = plan_water_compute(s.frame, s.bodies, s.input);
    check(pass.record_async(dev, p2, s.bodies, s.input, s.geometry, s.state).empty() && pass.stats().refused == 0u, "rt device: the async frame is recorded");
    check(names_match(p2, from2) && log.dispatch_refusals == 0u && log.faults == 0u &&
              std::all_of(log.program_dispatches.begin() + static_cast<std::ptrdiff_t>(from2), log.program_dispatches.end(),
                          [](const auto& d) { return d.async; }),
          "rt device: async: every planned program in the async queue's commands, in the plan's order");
    check(log.async_submits == 1u && dev.stats().submits == 1u && dev.stats().waits == 1u && log.async_wait == 1u &&
              dev.stats().last_wait_before == GraphicsPhase::TlasBuild && log.filled_buffers + log.filled_program_images == fills2,
          "rt device: one submission at the signal, the graphics queue's wait for its value before the TLAS, nothing uploaded");
    check(log.async_follows == 1u, "rt device: the first async work after a frame on the graphics queue waits for that queue: both step the same rows and counters");
    // The FFT's mip pass: mip 0 read, mips 1 up written of the same image, accepted by the back end.
    const auto mips = std::find_if(log.program_dispatches.begin() + static_cast<std::ptrdiff_t>(from2), log.program_dispatches.end(),
                                   [](const auto& d) { return d.name == "water_fft_mips"; });
    const std::uint32_t read_at = *water_binding(WaterProgram::FftMips, "g_displacement_read");
    const std::uint32_t mips_at = *water_binding(WaterProgram::FftMips, "g_displacement_mips");
    check(mips != log.program_dispatches.end() && mips->binds.refs[read_at].handle == mips->binds.refs[mips_at].handle &&
              mips->binds.refs[read_at].mip == 0u && mips->binds.refs[mips_at].mip == 1u,
          "rt device: the FFT's mip chain reads mip 0 and writes mips 1 up of one image");
    end();

    // Frame 3: the eye moves: new streams, filled into the async queue's commands ahead of the work that reads them.
    gpu_scene(s, 3, true, {400.0f, 0.0f});
    begin(3);
    s.input.separate_families = dev.separate_families();
    const std::uint32_t async_fills = log.async_fills;
    const WaterComputePlan p3 = plan_water_compute(s.frame, s.bodies, s.input);
    check(pass.record_async(dev, p3, s.bodies, s.input, s.geometry, s.state).empty() && log.async_fills > async_fills &&
              dev.stats().graphics_uploads == 0u && log.faults == 0u,
          "rt device: moved rings' streams are filled into the async commands, before the dispatches that read them");
    check(log.async_follows == 1u, "rt device: async work after async work waits for no graphics work");
    end();

    // Frame 4: Direct3D 12's cut (RtWaterFrame::submit_so_far): at the graphics queue's wait the commands so far are sent,
    // the frame goes on in the renderer's next commands, and the wait follows the cut. The queues' spans
    // (Backend::queue_times): the tracer's stretch on the graphics commands and the async submission on one clock, the
    // async work inside the graphics stretch.
    gpu_scene(s, 4, true, {800.0f, 0.0f});
    log.tick_ms = 0.001;
    static int next_commands;
    unsigned cuts = 0u;
    backend.frame(0u);
    backend.begin(&frame_commands, 0u, &descriptors);
    backend.time_mark(rt::kTimedTracer, false);
    rt::RtWaterFrame cut = frame_of(4);
    cut.submit_so_far = [&]() -> void* {
        ++cuts;
        return &next_commands;
    };
    dev.begin_frame(cut);
    s.input.separate_families = dev.separate_families();
    const std::uint32_t splits = dev.stats().splits, submits4 = log.async_submits;
    const std::uint64_t waited4 = log.async_wait;
    const WaterComputePlan p4 = plan_water_compute(s.frame, s.bodies, s.input);
    check(pass.record_async(dev, p4, s.bodies, s.input, s.geometry, s.state).empty() && log.faults == 0u, "rt device cut: the frame is recorded");
    check(cuts == 1u && dev.stats().splits == splits + 1u && log.async_submits == submits4 + 1u && log.async_wait > waited4 &&
              log.commands == &next_commands,
          "rt device cut: the commands so far are sent once at the wait, the wait follows, and the frame goes on in the next commands");
    backend.time_mark(rt::kTimedTracer, true);
    dev.end_frame();
    backend.end();
    rt::QueueTimes times;
    check(backend.queue_times(0u, nullptr, times) && times.async && times.graphics_end_ms > times.graphics_begin_ms &&
              times.async_end_ms > times.async_begin_ms && times.async_begin_ms >= times.graphics_begin_ms &&
              times.async_end_ms <= times.graphics_end_ms,
          "rt device: the queues' spans: the async submission inside the tracer's graphics stretch, on one clock");
    check(backend.queue_times(0u, nullptr, times) && !times.async, "rt device: and read once (the next read has no async span)");
    log.tick_ms = 0.0;

    // Planted: a buffer handed where the binding takes an image, and graphics work while the async commands are open.
    begin(5);
    {
        WaterBinds bad;
        bad.refs[*water_binding(WaterProgram::FftRows, "g_h0")] = WaterRef::image(pass.resource(WaterResource::Cascades, 0));
        bad.refs[*water_binding(WaterProgram::FftRows, "g_rows")] = WaterRef::buffer(pass.resource(WaterResource::Splashes, 0));
        const std::uint32_t refused = dev.stats().refused;
        check(!dev.dispatch(WaterQueue::Graphics, WaterProgram::FftRows, bad, {1u, 1u, 1u}) && dev.stats().refused == refused + 1u,
              "rt device planted: a buffer where the binding takes an image is refused");
        WaterBinds ok;
        ok.refs[*water_binding(WaterProgram::FftRows, "g_h0")] = WaterRef::image(pass.resource(WaterResource::Cascades, 0));
        ok.refs[*water_binding(WaterProgram::FftRows, "g_rows")] = WaterRef::image(pass.resource(WaterResource::RippleState, 0));
        dev.begin_record(WaterQueue::AsyncCompute);
        check(!dev.dispatch(WaterQueue::Graphics, WaterProgram::FftRows, ok, {1u, 1u, 1u}),
              "rt device planted: graphics work while the async commands are open is refused");
        check(dev.dispatch(WaterQueue::AsyncCompute, WaterProgram::FftRows, ok, {1u, 1u, 1u}), "rt device: the same work on its queue is recorded");
        const std::uint64_t waited = log.async_wait;
        dev.wait(9999u, GraphicsPhase::TlasBuild);
        check(log.async_wait == waited, "rt device planted: a wait for a value never signalled waits for nothing");
    }
    end();
    check(log.async_submits == 4u && log.faults == 0u, "rt device: an async recording left open is submitted at the frame's end");

    // The stage ends: every handle freed, but only gone once no frame in flight can read it.
    std::uint64_t bytes = 0;
    check(backend.program_images_live(bytes) > 0u, "rt device: the stage holds program images");
    begin(7);
    pass.end_stage(dev);
    end();
    check(dev.stats().held == 0u && dev.stats().retiring > 0u && backend.program_images_live(bytes) > 0u,
          "rt device: the freed handles are held while frames in flight may read them");
    for (std::uint64_t f = 8; f < 8 + rt::kFramesToRelease; ++f) {
        begin(f);
        end();
    }
    check(backend.program_images_live(bytes) == 0u && bytes == 0u && dev.stats().retiring == 0u, "rt device: and gone after them");

    // Planted: a build without the water's shaders: no program, and the pass's dispatches refused, not recorded.
    {
        rt::Backend bare;
        check(bare.start(nullptr, nullptr), "rt device: a second stand-in starts");
        rt::fake::log().refuse_programs = true;
        rt::RtWaterDevice none(bare);
        check(!none.make_programs() && rt::fake::log().programs == 0u && rt::fake::log().program_refusals == kWaterPrograms,
              "rt device planted: without the shaders no program is made");
        bare.frame(0);
        bare.begin(&frame_commands, 0, &descriptors);
        none.begin_frame(frame_of(1));
        WaterBinds b;
        check(!none.dispatch(WaterQueue::Graphics, WaterProgram::FftRows, b, {1u, 1u, 1u}) && rt::fake::log().program_dispatches.empty(),
              "rt device planted: and nothing is dispatched");
        none.end_frame();
        bare.end();
        rt::fake::log().refuse_programs = false;
    }
    backend.stop();
}
// The stage's water frame by frame (rt/rt_water_scene.h) on the tracer's back end: the golden pak loaded, its medium and
// falls handed to the walk, each frame's plan the planner's and the pass's, recorded through the device with no refusal;
// meshes rebuilt only when the eye moved them; a truncated pak loads nothing and records nothing.
void test_rt_scene() {
    namespace rt = galaxy::render::rt;
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    rt::fake::Log& log = rt::fake::log();
    rt::Backend backend;
    check(backend.start(nullptr, nullptr), "rt scene: the stand-in back end starts");
    log.async_queue = true;
    rt::RtWaterDevice dev(backend);
    check(dev.make_programs(), "rt scene: the programs are made");
    std::vector<std::uint8_t> arena(1u << 22);
    std::size_t used = 0;
    const auto allocate = [&](std::size_t bytes, std::size_t alignment) {
        used = (used + alignment - 1u) / alignment * alignment;
        if (used + bytes > arena.size()) {
            return rt::RtWaterUpload{};
        }
        const rt::RtWaterUpload at{arena.data() + used, 0x20000000u + used};
        used += bytes;
        return at;
    };
    static int frame_commands, descriptors, graphics_queue;
    const auto begin = [&](std::uint64_t index) {
        used = 0;
        backend.frame(static_cast<unsigned>(index % 2u));
        backend.begin(&frame_commands, static_cast<unsigned>(index % 2u), &descriptors);
        dev.begin_frame(rt::RtWaterFrame{&frame_commands, static_cast<unsigned>(index % 2u), &descriptors, &graphics_queue, index, allocate, {}});
    };
    const auto end = [&] {
        dev.end_frame();
        backend.end();
    };
    const std::span<const std::byte> golden(reinterpret_cast<const std::byte*>(kGolden), sizeof kGolden);
    rt::RtWaterScene scene;
    check(scene.load(dev, golden) == PakError::None && scene.loaded(), "rt scene: the golden pak loads");
    WaterGpuStage reference;
    (void)reference.load(golden);
    check(std::memcmp(scene.medium().values, reference.medium().values, sizeof reference.medium().values) == 0,
          "rt scene: the walk's water medium is the stage's (rt_water_medium)");
    // A bowl's swell runs up its shore, so its surface covers the whole disc (Boundary::of_body); the same bed under water that keeps
    // its level ends it at its shoreline: the golden field's first column holds no water, its deep middle does.
    {
        const Boundary* bowl = scene.boundary(0u);
        check(bowl != nullptr && bowl->shore == nullptr && bowl->inside({0.0f, 0.0f}) && bowl->inside({-120.0f, 0.0f}) && !bowl->inside({-126.0f, 0.0f}),
              "rt scene: the bowl's surface covers its disc, the land over it with the sea");
        const DepthField* bed = scene.bed(0u);
        bool sound = bed != nullptr && bed->width == 10u && bed->height == 7u && bed->texel == 25.0f && bed->fine.size() == 70u;
        if (sound) {
            FluidBodyDesc level;
            level.kind = FluidBodyKind::AreaCylinder;
            level.size = {1000.0f, 100.0f, 1000.0f};
            level.depth = bed;
            const Boundary still = Boundary::of_body(level);
            const Vec2 dry{bed->origin.x + 0.5f * bed->texel, bed->origin.y + 3.5f * bed->texel};
            const Vec2 wet{bed->origin.x + 5.5f * bed->texel, bed->origin.y + 3.5f * bed->texel};
            sound = still.shore == bed && still.shore_slope > 0.0f && still.shore_value(dry) > 0.0f && !still.inside(dry) && still.shore_value(wet) < -100.0f &&
                    std::fabs(depth_at(*bed, wet) - (5.0f * 400.0f + 3.0f * 37.0f) * DepthField::kQuarter) < 1e-3f;
        }
        check(sound, "rt scene: level water ends at its pak's shoreline (Fluid.nfld depth field)");
        check(scene.boundary(1u) == nullptr, "rt scene: a channel has no clipmap Boundary");
    }

    // The camera over the bowl looking down its -z, Mario beside it, the sun high.
    const auto view_of = [&](std::uint64_t frame, Vec3 eye) {
        rt::RtWaterView v;
        const float f = 1.0f / std::tan(0.5f), a = 16.0f / 9.0f, z_near = 10.0f, z_far = 60000.0f;
        // Row-major clip = P * V, V a translation by -eye (looking down -z), P D3D's 0..1 depth.
        const std::array<float, 16> p{f / a, 0, 0, 0, 0, f, 0, 0, 0, 0, z_far / (z_near - z_far), z_near * z_far / (z_near - z_far), 0, 0, -1, 0};
        std::array<float, 16> m{};
        for (int r = 0; r < 4; ++r) {
            m[r * 4 + 0] = p[r * 4 + 0];
            m[r * 4 + 1] = p[r * 4 + 1];
            m[r * 4 + 2] = p[r * 4 + 2];
            m[r * 4 + 3] = p[r * 4 + 3] - p[r * 4 + 0] * eye.x - p[r * 4 + 1] * eye.y - p[r * 4 + 2] * eye.z;
        }
        v.world_to_clip = m;
        v.eye = eye;
        v.viewport_height = 1080.0f;
        v.fov_y = 1.0f;
        v.focus = {eye.x, 0.0f, eye.z - 300.0f};
        v.time = 2.0 + static_cast<double>(frame) / 60.0;
        v.game_step = true;
        v.game_step_index = frame;
        v.frame = frame;
        v.fence_value = 900u + frame;
        return v;
    };
    const Vec3 eye{100.0f, 400.0f, 1500.0f};
    begin(1);
    const std::vector<std::string> first = scene.record(dev, view_of(1, eye));
    for (const std::string& w : first) {
        std::printf("  (%s)\n", w.c_str());
    }
    check(first.empty() && scene.begun() && !scene.last_plan().dispatches.empty() && scene.last_plan().serial && log.dispatch_refusals == 0u &&
              log.faults == 0u,
          "rt scene: the first frame begins the stage (filled into the graphics commands, so serial) and records its plan");
    std::uint32_t format = 0;
    check(scene.falls_view(dev, format) != nullptr && format == static_cast<std::uint32_t>(rt::ImageFormat::Rgba32f),
          "rt scene: the walk's falls are the stage's RGBA32F table");
    end();
    begin(2);
    const std::uint32_t submits = log.async_submits, fills = log.async_fills;
    check(scene.record(dev, view_of(2, eye)).empty() && !scene.last_plan().serial && log.async_submits == submits + 1u && log.async_fills == fills &&
              log.dispatch_refusals == 0u && log.faults == 0u,
          "rt scene: the next frame runs async, one submission, no mesh uploaded for an eye that stayed");
    check(!scene.refits().empty(), "rt scene: the bowl's rings hand their refits to the tracer");
    {
        // What the tracer refits each from (water_gpu_pass.h TracedRing): a clipmap ring's gathered slots in this frame's
        // buffer, three corners a slot, at the ring's snapped TLAS translation; a surface's (the ring channel's sweep)
        // displaced vertices, 32 bytes each, by its uploaded index list, in the world.
        const auto& traced = scene.pass().traced();
        bool sound = !traced.empty() && traced.size() == scene.refits().size();
        std::uint32_t rings = 0u, surfaces = 0u;
        bool boxed = true;
        for (const WaterGpuPass::TracedRing& t : traced) {
            // Its box holds where it stands and is no wider than the largest sheet; its waves have room over and under it.
            const Vec3 size = t.high - t.low;
            boxed = boxed && size.x >= 2.0f * kWaterStirred && size.y >= 2.0f * kWaterStirred && size.z >= 2.0f * kWaterStirred && length(size) < 1.0e6f;
            boxed = boxed && (t.stride != 12u || (t.translation.y > t.low.y && t.translation.y < t.high.y));
            const auto snap = std::find_if(scene.last_plan().instances.begin(), scene.last_plan().instances.end(),
                                           [&](const TlasInstanceSnap& i) { return i.body == t.body && i.ring == t.ring; });
            sound = sound && dev.buffer_of(t.vertices) != rt::kNoBuffer && t.vertex_count != 0u;
            if (t.stride == 12u) {
                ++rings;
                sound = sound && t.vertex_count % 3u == 0u && t.indices == kNoWaterHandle && snap != scene.last_plan().instances.end() &&
                        t.translation.x == snap->world_translation.x && t.translation.y == snap->world_translation.y &&
                        t.translation.z == snap->world_translation.z;
            } else {
                ++surfaces;
                sound = sound && t.stride == 32u && dev.buffer_of(t.indices) != rt::kNoBuffer && t.index_count >= 3u && t.index_count % 3u == 0u &&
                        t.translation.x == 0.0f && t.translation.y == 0.0f && t.translation.z == 0.0f;
            }
        }
        sound = sound && rings != 0u && surfaces != 0u;
        if (!sound) {
            std::printf("  (traced %zu of %zu refits)\n", traced.size(), scene.refits().size());
            for (const WaterGpuPass::TracedRing& t : traced) {
                std::printf("  (body %u ring %u buffer %u stride %u vertices %u indices %u at %.1f %.1f %.1f)\n", t.body, t.ring,
                            dev.buffer_of(t.vertices), t.stride, t.vertex_count, t.indices, t.translation.x, t.translation.y, t.translation.z);
            }
        }
        check(sound, "rt scene: each ring's refit names its gathered stream in this frame's buffer and its snapped place (TracedRing)");
        check(boxed, "rt scene: each sheet's box holds it, with its waves' room");
    }
    end();
    // Warmed (rt_warming.h) with no time to spare: the rings are built beside it, and the first record finds the stage whole.
    {
        rt::RtWaterScene warmed;
        check(warmed.load(dev, golden) == PakError::None, "rt scene: warmed, the golden pak loads");
        const auto over = std::chrono::steady_clock::now();
        begin(3);
        while (!warmed.warm(dev, eye, &over) && std::chrono::steady_clock::now() < over + std::chrono::seconds(20)) {
            std::this_thread::yield();
        }
        check(warmed.begun() && warmed.warm(dev, eye, &over) && warmed.record(dev, view_of(3, eye)).empty() && !warmed.pass().traced().empty(),
              "rt scene: warmed, the stage and its rings are made, and the first record traces them");
        end();
        warmed.clear(dev);
        check(log.faults == 0u, "rt scene: warmed, nothing at fault");
    }
    // The rings are built beside the frames. In every frame of an eye that moves, each is given to the card as built in place for the
    // very eye its shader is told, so no two of them ever lie for different places. That eye is the frame's own, also where it enters
    // another cell: the rings are built for where it goes.
    {
        RecordingDevice card;
        rt::RtWaterScene moving;
        check(moving.load(card, golden) == PakError::None, "rt scene: moving, the golden pak loads");
        const Boundary& bowl = *moving.boundary(0u);
        const std::uint32_t vertices = *water_binding(WaterProgram::DisplaceClipmap, "g_clip");
        std::uint32_t rings = 0u, wrong = 0u, cell_on = 0u, crossed = 0u, late = 0u;
        Vec2 told{}, last{};
        bool own = false;
        for (std::uint32_t f = 0; f < 2000u && !(f >= 60u && own); ++f) {
            const Vec3 at{100.0f - 3.0f * static_cast<float>(std::min(f, 60u)), eye.y, eye.z};
            card.ops.clear();
            if (!moving.record(card, view_of(1000u + f, at)).empty()) {
                ++wrong;
            }
            for (const RecordedOp& op : card.ops) {
                DisplaceConstantsC c;
                if (op.kind != RecordedOp::Kind::Dispatch || op.program != WaterProgram::DisplaceClipmap || op.binds.constants[0].size() != sizeof c) {
                    continue;
                }
                std::memcpy(&c, op.binds.constants[0].data(), sizeof c);
                told = {c.eye[0], c.eye[1]};
                const std::vector<std::uint8_t>& given = card.filled[op.binds.refs[vertices].handle];
                const auto is_net_of = [&](Vec2 place) {
                    const ClipmapRing net = build_clipmap_ring(bowl, place, c.ring);
                    return given.size() == net.vertices.size() * sizeof(ClipVertex) && std::memcmp(given.data(), net.vertices.data(), given.size()) == 0;
                };
                ++rings;
                wrong += is_net_of(told) ? 0u : 1u;
                cell_on += c.ring == 0u && is_net_of({told.x + 2.0f * kClipmapInnerQuad, told.y}) ? 1u : 0u;
            }
            const Vec2 plane = clipmap_eye(bowl, rt::rt_body_plane(reference.data().body_desc(0u), at));
            own = told.x == plane.x && told.y == plane.y;
            crossed += f != 0u && ring_centre(0u, plane).x != ring_centre(0u, last).x ? 1u : 0u;
            late += f < 60u && !own ? 1u : 0u;
            last = plane;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        std::printf("rt scene: moving, %u rings given, %u cells entered, %u frames behind\n", rings, crossed, late);
        check(rings != 0u && crossed > 10u && wrong == 0u, "rt scene: moving, every ring is the one built in place for the eye its shader is told");
        check(own && late * 2u < crossed, "rt scene: moving, the rings are there when the eye is, and its own once it stands");
        check(cell_on == 0u, "rt scene planted: moving, rings one cell on are other rings");
        moving.clear(card);
    }
    // A ring whose rail runs before the eye while its actor's place lies far behind it (Sea Slide's, 25,000 units across): its water is
    // seen. A road of water beside it is a drawn pipe: no sheet is swept in its place.
    {
        const auto sheets = [&](FluidBodyKind kind, float rail_z) {
            Blob b = blob_of(kGolden, sizeof kGolden);
            const std::size_t body = 96 + 256, rails = 96 + 3 * 256;
            put_u32(b, body + offsetof(NfldBody, kind), static_cast<std::uint32_t>(kind));
            put_f32(b, body + offsetof(NfldBody, waves), 1.0f);
            const float origin[3] = {0.0f, 0.0f, 30000.0f};
            for (std::size_t k = 0; k < 3u; ++k) put_f32(b, body + offsetof(NfldBody, origin) + 4u * k, origin[k]);
            for (std::size_t p = 0; p < 3u; ++p) {
                const float x = 1000.0f * (static_cast<float>(p) - 1.0f);
                const float place[9] = {x, 0.0f, rail_z, x - 300.0f, 0.0f, rail_z, x + 300.0f, 0.0f, rail_z};
                for (std::size_t k = 0; k < 9u; ++k) put_f32(b, rails + 80u * p + 4u * k, place[k]);
            }
            reseal(b);
            rt::RtWaterScene far_ring;
            check(far_ring.load(dev, b.span()) == PakError::None, "rt scene: a ring far from its actor loads");
            std::uint32_t found = 0u;
            for (std::uint64_t f = 3; f < 5; ++f) {
                begin(3);
                (void)far_ring.record(dev, view_of(f, eye));
                found = 0u;
                for (const WaterGpuPass::TracedRing& t : far_ring.pass().traced()) found += t.body == 1u ? 1u : 0u;
                end();
            }
            far_ring.clear(dev);
            return found;
        };
        const std::uint32_t ring = sheets(FluidBodyKind::Ring, -3000.0f), behind = sheets(FluidBodyKind::Ring, 30000.0f), road = sheets(FluidBodyKind::Road, -3000.0f);
        std::printf("rt scene: a far ring's sheets %u, one behind the eye %u, a road's %u\n", ring, behind, road);
        check(ring == 1u && behind == 0u, "rt scene: a ring is seen by its rail, not by its actor's place");
        check(road == 0u && log.faults == 0u, "rt scene: a road of water keeps its drawn pipe");
    }

    // Planted: a truncated pak: refused, the stage before cleared, nothing recorded.
    begin(4);
    const std::span<const std::byte> cut = golden.first(golden.size() - 16u);
    const std::size_t dispatched = log.program_dispatches.size();
    check(scene.load(dev, cut) != PakError::None && !scene.loaded() && scene.record(dev, view_of(4, eye)).empty() &&
              log.program_dispatches.size() == dispatched && scene.falls_view(dev, format) == nullptr,
          "rt scene planted: a truncated pak loads nothing, and no water is recorded");
    const float zero[2][4]{};
    check(std::memcmp(scene.medium().values, zero, sizeof zero) == 0, "rt scene planted: and the walk takes the calibrated water");
    end();
    for (std::uint64_t f = 5; f < 5 + rt::kFramesToRelease; ++f) {
        begin(f);
        end();
    }
    std::uint64_t bytes = 0;
    check(backend.program_images_live(bytes) == 0u, "rt scene: the stage's images go once no frame can read them");
    // The points along a fall's foot and the channel's widths.
    WaterfallRibbonDesc fall;
    fall.lip = {{0.0f, 0.0f, 0.0f}, {300.0f, 0.0f, 0.0f}, {300.0f, 0.0f, 100.0f}};
    fall.drop = 20000.0f;
    check(rt::rt_fall_plunge(fall) == 50u, "rt scene: a fall stirs the water at a point per 8 units of its lip");
    fall.lip = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}};
    const std::uint32_t least = rt::rt_fall_plunge(fall);
    fall.lip = {{0.0f, 0.0f, 0.0f}, {1.0e6f, 0.0f, 0.0f}};
    const std::uint32_t most = rt::rt_fall_plunge(fall);
    fall.lip = {{0.0f, 0.0f, 0.0f}, {std::numeric_limits<float>::infinity(), 0.0f, 0.0f}};
    check(least == rt::kRtFallPlungeLeast && most == rt::kRtFallPlungeMost && rt::rt_fall_plunge(fall) == rt::kRtFallPlungeMost,
          "rt scene: and never fewer than 8 points nor more than 1024, whatever the lip");
    // A body's still surface for the tracer's hits on its rings (rt_water_rows).
    {
        FluidBodyDesc flat, round, ring;
        flat.kind = FluidBodyKind::Bowl;
        flat.up = {0.0f, 0.0f, 2.0f};
        round.kind = FluidBodyKind::Sphere;
        round.origin = {10.0f, 20.0f, 30.0f};
        ring.kind = FluidBodyKind::Ring;
        // A closed rail about the z axis, its water facing out from that axis.
        ChannelDesc rail;
        rail.closed = true;
        const float r = 1000.0f, c = r * 0.5523f;
        const Vec3 at[4] = {{r, 0.0f, 0.0f}, {0.0f, r, 0.0f}, {-r, 0.0f, 0.0f}, {0.0f, -r, 0.0f}};
        const Vec3 reach[4] = {{0.0f, c, 0.0f}, {-c, 0.0f, 0.0f}, {0.0f, -c, 0.0f}, {c, 0.0f, 0.0f}};
        for (int i = 0; i < 4; ++i) {
            rail.points.push_back({at[i], at[i] - reach[i], at[i] + reach[i], 600.0f, normalize(at[i])});
        }
        const std::vector<rt::RtWaterRow> flat_rows = rt::rt_water_rows(flat, {}), round_rows = rt::rt_water_rows(round, {});
        const std::vector<rt::RtWaterRow> rail_rows = rt::rt_water_rows(ring, rail);
        check(flat_rows.size() == 1u && std::fabs(flat_rows[0].normal.z - 1.0f) < 1e-6f, "rt scene: a flat body's surface is its one normal, unit");
        check(round_rows.size() == 1u && length(round_rows[0].normal) == 0.0f && length(round_rows[0].place - round.origin) == 0.0f,
              "rt scene: a round body's surface is its centre, no normal");
        bool out = rail_rows.size() == 33u;
        for (const rt::RtWaterRow& row : rail_rows) {
            // Its length says how far off the bank is: half the rail's 600.
            out &= dot(normalize(row.normal), normalize(row.place)) > 0.999f && std::fabs(length(row.normal) - 1.0f - 300.0f * kRingBankShare) < 1e-5f;
        }
        check(out && length(rail_rows.front().place - rail_rows.back().place) < 0.1f,
              "rt scene: a channel's surface is its rail, eight stretches a part, its normals the sweep's, closed on itself");
        rail.points.resize(40u, rail.points[0]);
        check(rt::rt_water_rows(ring, rail).size() == rt::kRtWaterRowsMost && rt::rt_water_rows(ring, {}).size() == 1u,
              "rt scene: a long rail is held to its most rows; a channel with no rail is taken as flat");
    }
    backend.stop();

    // The host's hand-over (rt_fluid_stage.h): the pak reader and the stage played. The render thread sees a change by
    // its count and reads the stage's pak at stage_pak_path.
    std::vector<std::string> asked;
    rt::set_rt_pak_reader([&](std::string_view path, std::vector<std::byte>& out) {
        asked.emplace_back(path);
        if (path != stage_pak_path("BeachBowlGalaxy", false)) {
            return false;
        }
        out.assign(golden.begin(), golden.end());
        return true;
    });
    std::string stage;
    const std::uint64_t before = rt::rt_fluid_stage(stage);
    rt::note_rt_fluid_stage("BeachBowlGalaxy");
    rt::rt_fluid_preload_settle();  // the worker's read of it done before this thread reads `asked`
    std::uint64_t changes = rt::rt_fluid_stage(stage);
    check(changes == before + 1u && stage == "BeachBowlGalaxy", "rt fluid stage: a stage played is a change the render thread sees, by name");
    rt::note_rt_fluid_stage("BeachBowlGalaxy");
    rt::rt_fluid_preload_settle();  // the worker's read of it done before this thread reads `asked`
    check(rt::rt_fluid_stage(stage) == changes, "rt fluid stage: the same stage told again is no change");
    const std::vector<std::byte> pak = rt::rt_fluid_pak(stage);
    check(pak.size() == golden.size() && !asked.empty() && asked.back() == stage_pak_path("BeachBowlGalaxy", false),
          "rt fluid stage: the stage's pak is read whole from its desktop path");
    rt::note_rt_fluid_stage("DryGalaxy");
    rt::rt_fluid_preload_settle();  // the worker's read of it done before this thread reads `asked`
    changes = rt::rt_fluid_stage(stage);
    check(stage == "DryGalaxy" && rt::rt_fluid_pak(stage).empty(), "rt fluid stage planted: a stage the pak holds no water for reads nothing");
    rt::note_rt_fluid_stage(nullptr);
    rt::rt_fluid_preload_settle();  // the worker's read of it done before this thread reads `asked`
    check(rt::rt_fluid_stage(stage) == changes + 1u && stage.empty() && rt::rt_fluid_pak(stage).empty(),
          "rt fluid stage: leaving the stage is a change to none, and none reads nothing");
    rt::set_rt_pak_reader({});
    rt::note_rt_fluid_stage("BeachBowlGalaxy");
    rt::rt_fluid_preload_settle();  // the worker's read of it done before this thread reads `asked`
    check(rt::rt_fluid_pak("BeachBowlGalaxy").empty(), "rt fluid stage planted: with no reader no pak is read");
    rt::note_rt_fluid_stage(nullptr);
    rt::rt_fluid_preload_settle();  // the worker's read of it done before this thread reads `asked`
    rt::rt_fluid_preload_settle();

    // The preload: the worker reads the stage's pak on its own thread while the caller goes on; the render thread takes
    // it once, never waiting; a read a later change overtook is never handed out.
    {
        std::mutex gate_lock;
        std::condition_variable gate;
        bool open = false;
        std::vector<std::thread::id> readers;
        rt::set_rt_pak_reader([&](std::string_view path, std::vector<std::byte>& out) {
            std::unique_lock<std::mutex> held(gate_lock);
            readers.push_back(std::this_thread::get_id());
            gate.wait(held, [&] { return open; });
            if (path == stage_pak_path("BeachBowlGalaxy", false)) {
                out.assign(golden.begin(), golden.end());
                return true;
            }
            return false;
        });
        const std::uint64_t reads_before = rt::rt_fluid_preloads();
        rt::note_rt_fluid_stage("DryGalaxy");
        const std::uint64_t dry = rt::rt_fluid_stage(stage);
        rt::RtFluidStage got;
        check(!rt::rt_fluid_ready(dry, got), "rt fluid preload: while the worker reads, the render thread is told not yet (no wait)");
        rt::note_rt_fluid_stage("BeachBowlGalaxy");
        const std::uint64_t beach = rt::rt_fluid_stage(stage);
        {
            const std::lock_guard<std::mutex> hold(gate_lock);
            open = true;
        }
        gate.notify_all();
        rt::rt_fluid_preload_settle();
        check(!rt::rt_fluid_ready(dry, got), "rt fluid preload planted: the overtaken stage's read is never handed out");
        check(rt::rt_fluid_ready(beach, got) && got.water != nullptr && got.error == PakError::None && got.water->data().stage() == "GoldenGalaxy" &&
                  got.water->waves().texels.size() == std::size_t{256u} * 256u * 3u * 4u && got.water->waves().cascades[0].k_mean > 0.0f,
              "rt fluid preload: the latest stage's water is handed over whole, its waves made, once read");
        bool off_thread = !readers.empty();
        for (const std::thread::id& id : readers) {
            off_thread = off_thread && id != std::this_thread::get_id();
        }
        check(off_thread && rt::rt_fluid_preloads() > reads_before, "rt fluid preload: every read ran on the worker's thread, not the caller's");
        rt::RtFluidStage again;
        check(rt::rt_fluid_ready(beach, again) && again.water == got.water && again.water != nullptr,
              "rt fluid preload: a tracer made again in mid-stage (a new device) is handed the stage's pak too");
        rt::set_rt_pak_reader({});
        rt::note_rt_fluid_stage(nullptr);
        rt::rt_fluid_preload_settle();
    }
}

// Which body a water draw is the surface of (rt_water_owner), and where that surface is (body_surface): of two pools in a stage each
// sheet is its own pool's, a sheet in neither is nobody's and stays as drawn.
void test_bowl_rim() {
    // The game's own points: whole 500 units inside the rim, none of it at the rim, where the overflow's curtain takes the still level.
    const float rim = kBeachBowlRadius;
    check(bowl_rate(0.0f, rim) == 1.0f && bowl_rate(rim - 500.0f, rim) == 1.0f && std::fabs(bowl_rate(rim - 250.0f, rim) - 0.5f) < 1e-4f &&
              bowl_rate(rim, rim) == 0.0f && bowl_rate(rim + 50.0f, rim) == 0.0f,
          "bowl: the swell dies out over the last 500 units before the rim");
    float worst = 0.0f;
    for (int i = 0; i < 628; ++i) {
        const float a = 0.01f * static_cast<float>(i), off = rim - 61.0f;   // where Beach Bowl's curtain begins
        for (const float clock : {0.0f, 41.3f, 97.9f, 160.2f, 233.6f}) {
            worst = std::max(worst, std::fabs(bowl_rate(off, rim) * bowl_height(clock, 1.0f, off * std::cos(a), off * std::sin(a))));
        }
    }
    check(worst < 9.0f, "bowl: at the curtain's head the sea stands within 9 units of it, not 70");
}

// The owner's calm lagoon (12-17): the swell against Mario, and no moment of it twice. Planted: the game's two sines, which fail both.
void test_calm_swell() {
    constexpr float kMario = 160.0f;
    const auto measure = [](auto&& height, float& across, float& again) {
        constexpr int kSteps = 60 * 30;
        across = 0.0f, again = -1.0f;
        for (const Vec2 p : {Vec2{0.0f, 0.0f}, Vec2{1800.0f, -900.0f}, Vec2{-2500.0f, 3100.0f}}) {
            std::vector<double> h(kSteps);
            for (int i = 0; i < kSteps; ++i) {
                h[i] = height(static_cast<float>(i) / 30.0f, p);
            }
            const auto [low, high] = std::minmax_element(h.begin(), h.end());
            across = std::max(across, static_cast<float>(*high - *low));
            // How alike the next 20 seconds are to these, at their likest shift.
            for (int lag = 45; lag < kSteps - 600; ++lag) {
                double both = 0.0, one = 0.0, two = 0.0;
                for (int i = 0; i < 600; ++i) {
                    both += h[i] * h[i + lag], one += h[i] * h[i], two += h[i + lag] * h[i + lag];
                }
                again = std::max(again, static_cast<float>(both / std::sqrt(one * two)));
            }
        }
    };
    float across = 0.0f, again = 0.0f;
    measure([](float t, Vec2 p) { return bowl_height(t, 1.0f, p.x, p.y); }, across, again);
    std::printf("water: the bowl's swell %.1f units from trough to crest (%.2f Mario), likest itself %.2f within a minute\n", across, across / kMario, again);
    // gold7's order: 2.0 to 2.25 times gold6's swell, which stood 0.13 Mario and was not seen.
    check(across > 0.2f * kMario && across < 0.32f * kMario, "swell: low beside Mario, and not a still pond");
    check(again < 0.95f, "swell: no 20 seconds of it come again within a minute");
    measure([](float t, Vec2 p) {
        const float turned = -2.4f * t;
        return 30.0f * std::sin(turned + 0.003f * (p.x + p.y)) + 40.0f * std::sin(turned + 0.003f * p.y);
    }, across, again);
    check(across > 0.6f * kMario && again > 0.99f, "swell: the console's two sines are tall and come back (the planted fault)");
    // The loop's end is its start, and the slope is the height's own.
    float seam = 0.0f, off = 0.0f;
    for (int i = 0; i < 200; ++i) {
        const float x = 37.0f * static_cast<float>(i) - 3700.0f, z = 2100.0f - 29.0f * static_cast<float>(i), t = 1.27f * static_cast<float>(i);
        seam = std::max(seam, std::fabs(bowl_height(0.0f, 1.0f, x, z) - bowl_height(static_cast<float>(kWaveLoopSeconds), 1.0f, x, z)));
        const Vec2 g = bowl_gradient(t, 1.0f, x, z);
        off = std::max(off, std::fabs(g.x - (bowl_height(t, 1.0f, x + 4.0f, z) - bowl_height(t, 1.0f, x - 4.0f, z)) / 8.0f));
        off = std::max(off, std::fabs(g.y - (bowl_height(t, 1.0f, x, z + 4.0f) - bowl_height(t, 1.0f, x, z - 4.0f)) / 8.0f));
    }
    check(seam < 1e-3f && off < 1e-4f, "swell: the loop closes and its slope is its height's");
    float crest = 0.0f, bend = 0.0f;
    for (const SwellWave& w : kSwell) {
        crest += kSwellScale * w.height, bend += kSwellScale * w.height * (w.kx * w.kx + w.kz * w.kz);
        check(w.turns == wave_turns(std::sqrt(w.kx * w.kx + w.kz * w.kz)), "swell: each wave runs at deep water's speed for its length");
    }
    check(std::fabs(crest - kSwellMost) < 1e-4f && bend < kBowlCurvature, "swell: its most and its bend are within their bounds");
    // The shaders' scale and bend bound are these.
    const std::string common = squash(strip_comments(shader_source("water/water_common.hlsli")));
    const auto shader_float = [&common](const char* name) {
        const std::string key = std::string("staticconstfloat") + name + "=";
        const std::size_t at = common.find(key);
        return at == std::string::npos ? -1.0f : std::strtof(common.c_str() + at + key.size(), nullptr);
    };
    check(shader_float("kSwellScale") == kSwellScale && shader_float("kBowlCurvature") == kBowlCurvature,
          "swell: water_common.hlsli's scale and bend bound are water_waves.h's");
    check(common.find("returnshare*kSwellScale*h;") != std::string::npos && common.find("returnshare*kSwellScale*g;") != std::string::npos,
          "swell: the shaders' height and slope take the scale, as bowl_height and bowl_gradient do");
}

// Three sizes of wave (gold7): the peak's own tall, on the open sea's wind and on a lagoon's; the busy chop between them low; the
// wind's fine ripples back over it. Planted: gold6's one fall from 400 units to 120, which left a lagoon's peak out and its water gel.
struct ShapeSeen {
    float open_peak = 0.0f, lagoon_peak = 0.0f, chop = 0.0f, fine = 0.0f, step = 0.0f;
};
template <typename Shape>
ShapeSeen shape_seen(Shape&& shape) {
    constexpr float tau = 2.0f * std::numbers::pi_v<float>;
    const auto peak = [&](float wind, float fetch) {   // JONSWAP's: 22 (g^2 / (U F))^(1/3)
        const float w = 22.0f * std::cbrt(kGravity * kGravity / (wind * fetch));
        return shape(w * w / kGravity);
    };
    ShapeSeen s;
    s.open_peak = peak(900.0f, 300000.0f), s.lagoon_peak = peak(600.0f, 150000.0f);
    for (float length = 120.0f; length <= 160.0f; length += 5.0f) s.chop = std::max(s.chop, shape(tau / length));
    s.fine = shape(tau / 70.0f);
    for (float length = 2.0f; length <= 70.0f; length += 1.0f) s.fine = std::min(s.fine, shape(tau / length));
    float last = shape(tau / 2000.0f);
    for (int i = 0; i <= 1600; ++i) {
        const float at = shape(tau / 2000.0f * std::pow(1000.0f, static_cast<float>(i) / 1600.0f));
        s.step = std::max(s.step, std::fabs(at - last)), last = at;
    }
    return s;
}
bool shape_of_three(const ShapeSeen& s) {
    return s.open_peak >= 2.0f && s.open_peak <= 2.2f && s.lagoon_peak >= 1.95f && s.lagoon_peak <= 2.2f && s.chop >= 0.35f && s.chop <= 0.46f &&
           s.fine >= 0.45f && s.fine <= 0.55f && s.step < 0.05f;
}

void test_wave_shape() {
    constexpr float tau = 2.0f * std::numbers::pi_v<float>;
    const float k_long = tau / kLongWaveFrom;
    const auto close_to = [](float a, float b) { return std::fabs(a - b) < 1e-5f; };
    check(close_to(wave_shape(k_long), kLongWaveGain) && wave_shape(k_long * 0.1f) == kLongWaveGain && wave_shape(0.0f) == kLongWaveGain &&
              close_to(wave_shape(tau / kMidWaveFrom), kMidWaveShare) && close_to(wave_shape(tau / kMidWaveTo), kMidWaveShare) &&
              close_to(wave_shape(tau / kShortWaveFrom), kShortWaveShare) && wave_shape(tau / 9.0f) == kShortWaveShare,
          "wave shape: each size of wave at its own scale");
    const ShapeSeen seen = shape_seen(wave_shape);
    std::printf("wave shape: the open sea's peak %.2f, a lagoon's %.2f, the chop %.2f at most, the ripples %.2f at least, steps to %.3f\n",
                seen.open_peak, seen.lagoon_peak, seen.chop, seen.fine, seen.step);
    check(shape_of_three(seen), "wave shape: tall at both winds' peaks, low chop, crisp ripples, no step");
    const ShapeSeen gold6 = shape_seen([](float k) {
        const float a = std::clamp(std::log(k * 400.0f / tau) / std::log(400.0f / 120.0f), 0.0f, 1.0f);
        return 1.8f + (0.2f - 1.8f) * a * a * (3.0f - 2.0f * a);
    });
    check(!shape_of_three(gold6) && gold6.lagoon_peak < 1.4f && gold6.fine < 0.21f, "wave shape: planted: gold6's one fall is refused");
    // A bowl's sea (the cooked wind): the finer cascades' slope by the ripples' share, the widest cascade's height up (its peak taller),
    // and more of the sea's slope in the peak's waves than in the short ones (fewer waves seen, larger ones).
    WaveSpectrum spectrum;
    const auto cascades = [&spectrum](bool shaped) {
        std::array<CascadeConstants, 3> out{};
        for (std::uint32_t c = 0; c < 3u; ++c) {
            std::vector<std::complex<float>> h0 = initial_spectrum(spectrum, c, 7u);
            if (!shaped) {
                // The field without the shape: each cell back by its own scale.
                for (std::uint32_t m = 0; m < WaveSpectrum::kSize; ++m) {
                    for (std::uint32_t i = 0; i < WaveSpectrum::kSize; ++i) {
                        const float tile = WaveSpectrum::kTiles[c];
                        const float kx = tau * (static_cast<float>(i) - 128.0f) / tile;
                        const float kz = tau * (static_cast<float>(m) - 128.0f) / tile;
                        const float k = std::sqrt(kx * kx + kz * kz);
                        if (k > 0.0f) h0[m * WaveSpectrum::kSize + i] /= wave_shape(k);
                    }
                }
            }
            out[c] = cascade_constants(h0, c);
        }
        return out;
    };
    const auto now = cascades(true), before = cascades(false);
    std::printf("wave shape: slope rms %.4f %.4f %.4f (before %.4f %.4f %.4f), height %.2f %.2f %.2f (before %.2f %.2f %.2f)\n",
                now[0].slope_rms, now[1].slope_rms, now[2].slope_rms, before[0].slope_rms, before[1].slope_rms, before[2].slope_rms,
                now[0].significant_height, now[1].significant_height, now[2].significant_height, before[0].significant_height,
                before[1].significant_height, before[2].significant_height);
    for (std::uint32_t c = 1; c < 3u; ++c) {
        check(std::fabs(now[c].slope_rms / before[c].slope_rms - kShortWaveShare) < 0.01f, "wave shape: the finer cascades' slope by the share");
    }
    check(now[0].significant_height / before[0].significant_height > 1.0f + 0.5f * (kLongWaveGain - 1.0f),
          "wave shape: the widest cascade's waves taller");
    const auto long_share = [&spectrum, tau, k_long](bool shaped) {
        double long_slope = 0.0, all_slope = 0.0;
        for (std::uint32_t c = 0; c < 3u; ++c) {
            const std::vector<std::complex<float>> h0 = initial_spectrum(spectrum, c, 7u);
            const float tile = WaveSpectrum::kTiles[c];
            for (std::uint32_t m = 0; m < WaveSpectrum::kSize; ++m) {
                for (std::uint32_t i = 0; i < WaveSpectrum::kSize; ++i) {
                    const float kx = tau * (static_cast<float>(i) - 128.0f) / tile, kz = tau * (static_cast<float>(m) - 128.0f) / tile;
                    const float k = std::sqrt(kx * kx + kz * kz);
                    if (!(k > 0.0f)) continue;
                    const double a = std::abs(h0[m * WaveSpectrum::kSize + i]) / (shaped ? 1.0f : wave_shape(k));
                    const double slope = a * a * double{k} * k;
                    all_slope += slope;
                    if (k <= k_long) long_slope += slope;
                }
            }
        }
        return long_slope / all_slope;
    };
    const double long_now = long_share(true), long_before = long_share(false);
    std::printf("wave shape: the peak's waves carry %.1f %% of the slope (before %.1f %%)\n", 100.0 * long_now, 100.0 * long_before);
    check(long_now > 2.0 * long_before, "wave shape: the peak's waves carry more of the sea's slope (fewer waves seen, larger ones)");
}

// Water has depth (the owner, 12-23): a ground a hand to two metres down is bright and in its own colour, one that falls away is bluer and darker by every
// metre, and what the water sends of its own is next to nothing over a short way. Planted: this morning's water, a clear way twice as long and a pale light
// of its own, under which a ground at fifteen metres was as light as one at two.
void test_water_has_depth() {
    const std::string common = strip_comments(shader_source("rt/rt_common.hlsli")), text = strip_comments(shader_source("rt/rt_transmit.hlsl"));
    const Vec3 absorb = water_optics(WaterKind::Sea).absorb, deep = water_optics(WaterKind::Sea).deep;
    const float clear = shader_constant(common, "kWaterClear")[0], least = shader_constant(text, "kThinWaterWay")[0];
    const auto ground = [](Vec3 a, Vec3 own, float way_clear, float thin, float metres) {
        const float down = 100.0f * metres, back = std::max(down, thin), sent = 1.0f - std::exp(-down / way_clear);
        const auto one = [&](float sand, float k, float light) { return sand * std::exp(-k * (down + back) / way_clear) + light * sent; };
        return Vec3{one(0.6f, a.x, own.x), one(0.6f, a.y, own.y), one(0.6f, a.z, own.z)};
    };
    const auto now = [&](float metres) { return ground(absorb, deep, clear, least, metres); };
    const auto pale = [&](float metres) { return ground({0.150f / 0.0565f, 1.0f, 0.038f / 0.0565f}, {0.070f, 0.560f, 0.740f}, 15400.0f, 1600.0f, metres); };
    const auto falls_away = [](const auto& at) {
        return luminance(at(2.0f)) > 0.75f * 0.6f && luminance(at(15.0f)) < 0.72f * luminance(at(2.0f)) && luminance(at(30.0f)) < 0.5f * luminance(at(2.0f)) &&
               at(15.0f).z > 1.25f * at(15.0f).y && at(30.0f).z > 1.4f * at(30.0f).y;
    };
    std::printf("water: white sand of 0.6 at 2, 15 and 30 metres: %.2f %.2f %.2f, %.2f %.2f %.2f, %.2f %.2f %.2f (this morning's %.2f %.2f %.2f at 30)\n", now(2.0f).x, now(2.0f).y,
                now(2.0f).z, now(15.0f).x, now(15.0f).y, now(15.0f).z, now(30.0f).x, now(30.0f).y, now(30.0f).z, pale(30.0f).x, pale(30.0f).y, pale(30.0f).z);
    check(falls_away(now), "water: near the ground is bright and in its own colour, farther down bluer and darker");
    check(!falls_away(pale), "water: planted: a pale even veil is refused");
    check(luminance(deep) * (1.0f - std::exp(-200.0f / clear)) < 0.01f, "water: two metres of it send next to nothing of their own");
    const std::string walk = squash(text);
    check(walk.find("float3own=water_glow(medium,dir,n,way,sun_v,sunlit);if(still){own*=lerp(1.0f,net_whole,kPoolNet);}float3through=seen*water_through(medium,way)*thin+own;") !=
              std::string::npos &&
              walk.find("water_leaned") == std::string::npos,
          "water: its colour is the way's absorption, laid on what is seen through it, and no hue of its own over it");
}

// A still pool is seen as water in any light (rt_sea.hlsli still_pool): the net its waves gather
// lies on its floor and in its water by whatever light the sun does not bring. A sheet laid a unit over a level floor keeps its waves and its surface
// (painted_pool); a shore's rising sand and a sea with a swell are not touched. Planted: the water's own way alone and the net by the sun's shade
// alone, by which Freezeflame's cold pool and the Star Festival's moat were a dry floor; and no film known.
void test_still_pools() {
    const std::string text = strip_comments(shader_source("rt/rt_transmit.hlsl"));
    const std::string sea = strip_comments(shader_source("rt/rt_sea.hlsli"));
    const float in_water = shader_constant(text, "kPoolNet")[0], on_floor = shader_constant(text, "kShadeNet")[0];
    const float from = shader_constant(sea, "kPoolLevelFrom")[0], whole = shader_constant(sea, "kPoolLevelWhole")[0];
    const float film = shader_constant(sea, "kPoolFilm")[0], none = shader_constant(sea, "kPoolFilmNone")[0], floor_ = shader_constant(sea, "kPoolFloor")[0];
    const auto smooth = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
    // A pool 200 units deep over dark rock at night, 2,200 units to 1/e: nearly all its light the sky's, the sun's ray not stopped.
    const auto seen = [&](float net, bool still) {
        const float rock = 0.02f, body = 0.10f, sky = 0.9f;
        const float shade = still ? sky : 0.0f, way = 1.0f - std::exp(-200.0f / 2200.0f), own = body * way;
        return rock * (1.0f + (net - 1.0f) * on_floor * shade) + own * (still ? 1.0f + (net - 1.0f) * in_water : 1.0f);
    };
    const auto lines = [&](bool still) { return (seen(2.5f, still) - seen(0.7f, still)) / seen(1.0f, still); };  // a line of the net against the dark beside it
    std::printf("still pool: a line of light stands %.2f of the water over what lies beside it (planted %.2f); its water sends %.2f times its floor (planted %.2f)\n", lines(true),
                lines(false), seen(1.0f, true) / 0.02f, seen(1.0f, false) / 0.02f);
    check(lines(true) > 0.5f && lines(false) < 0.05f, "still pool: its waves' light is seen at night; planted: the net by the sun's shade alone is refused");
    const auto pool = [&](bool swell, float lean, float depth) { return swell ? 0.0f : smooth(from, whole, std::cos(lean * 0.01745329f)) * (1.0f - smooth(film, none, depth)); };
    const auto surface = [&](float depth, float share) { const float edge = smooth(0.0f, 30.0f, depth); return edge + (1.0f - edge) * share; };
    const auto waves = [&](float share) { return smooth(0.0f, 60.0f, 1.0f + (std::max(1.0f, floor_) - 1.0f) * share); };  // water_common.hlsli sea_kept
    const auto water = [&](float share) { return surface(1.0f, share) > 0.99f && waves(share) > 0.99f; };
    check(water(pool(false, 0.0f, 1.0f)) && !water(0.0f), "still pool: a sheet a unit over its level floor keeps its waves and its surface; planted: a wet floor is refused");
    check(pool(false, 14.0f, 5.0f) == 0.0f && pool(false, 0.0f, 400.0f) == 0.0f && pool(true, 0.0f, 1.0f) == 0.0f,
          "still pool: a shore's rising sand, water with a depth of its own and a sea with a swell are no film");
    const std::string walk = squash(text), face = squash(strip_comments(shader_source("rt/rt_surface.hlsl"))), body = squash(sea);
    check(body.find("returntriangle_==0u||(w.body!=0u&&sea_still_kind(g_items.Load<SeaBody>(w.body).kind));") != std::string::npos &&
              body.find("returnkind==4u||kind==6u||kind==7u;") != std::string::npos &&
              walk.find("still=bed&&!rt_eye_under()&&still_pool(rt_item_ring(at));") != std::string::npos &&
              walk.find("constfloatshade=turn==0u?1.0f:max(1.0f-saturate(rt_lum(v)),still?skylight/max(skylight+sunlight,1e-4f):0.0f);") != std::string::npos &&
              walk.find("own*=lerp(1.0f,net_whole,kPoolNet);") != std::string::npos &&
              walk.find("constbooldeep_net=still&&turn!=0u;") != std::string::npos && walk.find("deep_net?max(lit_depth,kPoolFocus):lit_depth,") != std::string::npos &&
              face.find("constfloatbed=lerp(met,max(met,kPoolFloor),painted_pool(0u,level,met));") != std::string::npos &&
              walk.find("share=max(share*lerp(water_edge_share(way),1.0f,pool),1.0f/255.0f);") != std::string::npos,
          "still pool: its light, its net, its waves and its surface are taken by it");
}
// The picture through water never folds (rt_transmit.hlsl water_bend_face). A look bent by a slope is thrown over the bed by `thrown` (the look's
// gain x the depth) x the slope, so that throw changes over the surface by thrown x the waves' curvature: 1 folds the bed over itself, and what
// lies there is seen in scraps. The bend leaves out the waves shorter than kBendThrown x thrown x their slopes; here is what of the sea's own
// spectrum passes the shader's filter at that width, and the change it makes at three times its mean (one place in four hundred is steeper).
struct BendSets {
    std::array<std::vector<std::complex<float>>, 3> h0;
    std::array<float, 3> whole{};   // each set's slope variance
};
float bend_change(const BendSets& sets, const std::array<float, 3>& share, float thrown, float wide) {
    constexpr float tau = 2.0f * std::numbers::pi_v<float>;
    constexpr float kShare[2] = {0.84f, 0.54258640f}, kStretch[2] = {1.0f, 1.19f}, kShown = 1.35f;
    const float steep = kShare[0] * kShare[0] + kShare[1] * kShare[1] / (kStretch[1] * kStretch[1]);
    float slopes = 0.0f;
    for (std::size_t c = 0; c < 3u; ++c) slopes += share[c] * share[c] * sets.whole[c];
    const float width = wide * thrown * std::sqrt(steep * slopes);
    const auto sinc = [](float x) { return std::fabs(x) < 1e-4f ? 1.0f : std::sin(x) / x; };
    double curved = 0.0;
    for (std::uint32_t c = 0; c < 3u; ++c) {
        const float tile = WaveSpectrum::kTiles[c], texel = tile / static_cast<float>(WaveSpectrum::kSize);
        const float lod = std::clamp(std::log2(std::max(width / texel, 1.0f)), 0.0f, 8.0f);
        if (lod >= 8.0f) continue;
        const float across = texel * std::exp2(std::max(lod - 0.5f, 0.0f)), off = 0.28867513f * across;
        double slope = 0.0, bent = 0.0;
        for (std::uint32_t m = 0; m < WaveSpectrum::kSize; ++m) {
            for (std::uint32_t i = 0; i < WaveSpectrum::kSize; ++i) {
                const float kx = tau * (static_cast<float>(i) - 128.0f) / tile, kz = tau * (static_cast<float>(m) - 128.0f) / tile;
                const double k2 = double{kx} * kx + double{kz} * kz;
                const double a2 = std::norm(sets.h0[c][m * WaveSpectrum::kSize + i]) * k2;
                slope += a2;
                const auto kept = [&](float k) {
                    const float box = lod > 0.5f ? sinc(0.5f * k * across) : 1.0f, tent = sinc(0.5f * k * across);
                    return box * tent * tent * std::cos(k * off);
                };
                const double pass = kept(kx) * kept(kz);
                bent += a2 * k2 * pass * pass;
            }
        }
        // Both copies: the second's waves are kStretch as long, a slope of theirs so much less and its change less again.
        const double copies = kShare[0] * kShare[0] + kShare[1] * kShare[1] / std::pow(double{kStretch[1]}, 4.0);
        curved += share[c] * share[c] * sets.whole[c] * copies * bent / slope;
    }
    // Along one way of a sea that runs every way three eighths of it.
    return thrown * kShown * 3.0f * static_cast<float>(std::sqrt(0.375 * curved));
}
void test_bend_folds() {
    BendSets sets;
    for (std::uint32_t c = 0; c < 3u; ++c) {
        sets.h0[c] = initial_spectrum(WaveSpectrum{}, c, 7u);
        const float rms = cascade_constants(sets.h0[c], c).slope_rms;
        sets.whole[c] = rms * rms;
    }
    // Under what depth and look ever: an open sea's waves, a lagoon's, a pool's.
    const std::array<std::array<float, 3>, 3> seas{{{1.0f, 1.0f, 1.0f}, {0.45f, 0.45f, 0.45f}, {0.45f, 0.45f, 0.80f}}};
    const auto most = [&](float wide) {
        float change = 0.0f;
        for (const auto& share : seas) {
            for (float thrown = 3.0f; thrown < 8000.0f; thrown *= 1.5f) change = std::max(change, bend_change(sets, share, thrown, wide));
        }
        return change;
    };
    const std::string code = strip_comments(shader_source("rt/rt_transmit.hlsl"));
    const float wide = shader_constant(code, "kBendThrown")[0], now = most(wide), before = most(2.0f);
    std::printf("bend: the picture's shift changes by %.2f of a step over the surface at most (at gold7's first width %.2f; 1 folds)\n", now, before);
    check(now <= 0.55f, "bend: no picture seen through the waves folds, at any depth");
    check(before > 1.0f, "bend: planted: waves half as long as they throw the look tear it to scraps");
    const std::string above = squash(function_body(code, "float3 water_bend_face(")), below = squash(function_body(code, "void water_under_faces("));
    const auto by_rule = [](const std::string& a, const std::string& b) {
        return a.find("constfloatthrown=gain*depth/(1.0f+depth*ca*ca/(ior*ct*ct*ct*max(length(s.at),1.0f)));"
                      "constfloatwidth=kBendThrown*thrown*sqrt(kSeaSteep*dot(share*share,sea_whole(words)));") != std::string::npos &&
               b.find("constfloat3thrown=turns*length(place)/max(-dot(look,up),kUnderLow);constfloat3width=max(kBendThrown*thrown*sqrt(kSeaSteep*") != std::string::npos &&
               a.find("g_sea_ripples_kept=1.0f/(1.0f+kRippleBend*thrown);") != std::string::npos && b.find("constfloat3kept=1.0f/(1.0f+kRippleBend*thrown);") != std::string::npos;
    };
    std::string narrow = below;
    if (const std::size_t at = narrow.find("turns*length(place)"); at != std::string::npos) narrow.replace(at, 19u, "200.0f");
    check(by_rule(above, below) && !by_rule(above, narrow), "bend: by the depth from above, by the eye's way from under water; planted: one width for all is refused");
    check(above.find("depth=bed<kDeepDepth?bed:max(straight,kChannelDeep);") != std::string::npos && above.find("depth=max(straight,kPoolDeep)") != std::string::npos,
          "bend: not by Mario's own depth over his outline");
}

// A stage's first water frame makes resources, never waves, and a device that will not make them is asked once (RB-09).
void test_water_start() {
    namespace rt = galaxy::render::rt;
    const std::span<const std::byte> golden(reinterpret_cast<const std::byte*>(kGolden), sizeof kGolden);
    RecordingDevice dev;
    dev.refuse = true;
    rt::RtWaterScene scene;
    check(scene.load(dev, golden) == PakError::None, "water start: the golden stage loads");
    rt::RtWaterView view;
    view.fov_y = 0.8f, view.viewport_height = 1080.0f, view.near_plane = 10.0f, view.water_drawn = true;
    const std::vector<std::string> first = scene.record(dev, view);
    const std::uint32_t asked = dev.refused;
    bool quiet = true;
    for (int i = 0; i < 4; ++i) {
        quiet = quiet && scene.record(dev, view).empty();
    }
    check(first.size() == 1u && asked > 0u && quiet && dev.refused == asked, "water start: a refused start is told and tried once, not every frame");
    (void)scene.load(dev, golden);
    (void)scene.record(dev, view);
    check(dev.refused > asked, "water start: the next stage is tried anew");
    scene.clear(dev);
}

// A channel's rail from three places and their handles, in the golden pak's ring; `second`: each point's width in twelfths of 1200.
Blob ring_blob(const float (&places)[3][9], bool closed, std::int32_t second) {
    constexpr std::size_t kBody = 96 + 256, kRails = 96 + 3 * 256;
    Blob b = blob_of(kGolden, sizeof kGolden);
    put_u32(b, kBody + offsetof(NfldBody, kind), static_cast<std::uint32_t>(FluidBodyKind::Ring));
    put_u32(b, kBody + offsetof(NfldBody, flags), kNfldBodyRail | (closed ? kNfldBodyRailClosed : 0u));
    put_f32(b, kBody + offsetof(NfldBody, waves), 1.0f);
    put_f32(b, kBody + offsetof(NfldBody, size), 1200.0f);
    for (std::size_t k = 0; k < 3u; ++k) put_f32(b, kBody + offsetof(NfldBody, up) + 4u * k, k == 1u ? 1.0f : 0.0f);
    for (std::size_t p = 0; p < 3u; ++p) {
        for (std::size_t k = 0; k < 9u; ++k) put_f32(b, kRails + 80u * p + 4u * k, places[p][k]);
        put_u32(b, kRails + 80u * p + offsetof(NfldRailPoint, args) + 4u, static_cast<std::uint32_t>(second));
    }
    reseal(b);
    return b;
}

// The surf courses (gold7: Loopdeeloop, Loopdeeswoop): their water keeps to its channel round a loop, its waves meet where a closed
// course's ends do, the light lies on the waves that stand there, and Mario swims on the game's own.
void test_ring_course(const std::string& common, const std::string& sea, const std::string& sheet) {
    namespace rt = galaxy::render::rt;
    constexpr float kTau = 2.0f * std::numbers::pi_v<float>;
    // Whole turns round a closed channel, the nearest to the game's.
    const std::array<float, 2> joined = ring_turns(153547.0f, 157482.0f), open_ = ring_turns(0.0f, 157482.0f);
    const auto part = [](float x) { return std::fabs(x - std::round(x)); };
    check(open_ == kRingTurns && part(joined[0] * 153547.0f / kTau) < 1e-3f && part(joined[1] * 153547.0f / kTau) < 1e-3f &&
              std::fabs(joined[0] * 153547.0f - kRingTurns[0] * 157482.0f) <= 0.501f * kTau && std::fabs(joined[1] * 153547.0f - kRingTurns[1] * 157482.0f) <= 0.501f * kTau,
          "ring course: a closed channel's waves go round it whole, the nearest to the game's; an open one's are the game's");
    // What stands of them away from Mario.
    check(ring_share(400.0f, 0.3f, 0.0f) == 1.0f && ring_share(400.0f, 0.3f, kRingNear) == 1.0f && std::fabs(ring_share(2400.0f, 1.0f, 1e6f) - 1.0f) < 1e-6f &&
              std::fabs(ring_share(500.0f, 1.0f, 1e6f) - kRingNarrowShare) < 1e-6f && ring_share(2400.0f, 0.2f, 1e6f) < 0.05f,
          "ring course: whole about Mario and on wide level water; low on a narrow course, next to none on one that falls");
    const std::string text = strip_comments(shader_source("water/water_common.hlsli"));
    check(shader_constant(text, "kRingNear")[0] == kRingNear && shader_constant(text, "kRingFar")[0] == kRingFar && shader_constant(text, "kRingNarrow")[0] == kRingNarrow &&
              shader_constant(text, "kRingWide")[0] == kRingWide && shader_constant(text, "kRingNarrowShare")[0] == kRingNarrowShare &&
              common.find("constfloatfar_=lerp(kRingNarrowShare,1.0f,smoothstep(kRingNarrow,kRingWide,bank))*saturate(level)*saturate(level);returnlerp(1.0f,far_,smoothstep(kRingNear,kRingFar,away));") !=
                  std::string::npos &&
              sheet.find("share=ring_share(half_,dot(v.normal,g_displace.up),") != std::string::npos && sea.find("share=ring_share(r.half_,dot(cross(r.tangent,r.side),b.up),away);") != std::string::npos,
          "ring course: the mesh and its light take the same share");
    // A loop (in along +x, round over the top and out along +x again, 1,500 to the side): its water faces the middle all the way.
    constexpr float kR = 3000.0f, kC = 4000.0f;
    const float loop[3][9] = {{0, 0, 0, -kC, 0, 0, kC, 0, 0}, {0, 2 * kR, 700, kC, 2 * kR, 700, -kC, 2 * kR, 700}, {0, 0, 1500, -kC, 0, 1500, kC, 0, 1500}};
    WaterStageData looped;
    check(load_water_pak(ring_blob(loop, false, 5).span(), looped) == PakError::None, "ring course: a loop loads");
    const ChannelDesc course = rt::rt_channel_of(looped, 1);
    float in_ = 1.0f, turned = 1.0f;
    float strays = 0.0f;   // from the curve the pak gives
    if (course.points.size() == 9u) {
        ChannelDesc whole;
        for (const float (&p)[9] : loop) whole.points.push_back({{p[0], p[1], p[2]}, {p[3], p[4], p[5]}, {p[6], p[7], p[8]}, 1000.0f, {0.0f, 1.0f, 0.0f}});
        Vec3 last{};
        for (int k = 0; k <= 800; ++k) {
            const RailSample s = sample_rail(course, 0.01f * static_cast<float>(k));
            strays = std::max(strays, length(s.position - sample_rail(whole, 0.0025f * static_cast<float>(k)).position) + std::fabs(s.width - 1000.0f));
            const Vec3 side = normalize(cross(s.up, s.tangent)), up = cross(s.tangent, side), middle = Vec3{0.0f, kR, s.position.z} - s.position;
            in_ = std::min(in_, dot(up, normalize(middle)));
            turned = k != 0 ? std::min(turned, dot(side, last)) : turned;
            last = side;
        }
    }
    std::printf("ring course: round a loop its water faces the middle by %.2f at the least, its side turns by %.3f a hundredth, its rail strays %.2f units\n", in_, turned, strays);
    check(course.points.size() == 9u && in_ > 0.5f && turned > 0.95f && strays < 1.0f, "ring course: round a loop its water faces the middle and never turns over");
    // A spiral up, as steep but never over the top, keeps the world's way up.
    const float climb[3][9] = {{3000, 0, 0, 3000, -3000, -900, 3000, 3000, 900}, {0, 9000, 3000, 900, 6000, 3000, -900, 12000, 3000}, {-3000, 18000, 0, -3000, 15000, 900, -3000, 21000, -900}};
    WaterStageData climbing;
    check(load_water_pak(ring_blob(climb, false, 5).span(), climbing) == PakError::None, "ring course: a climb loads");
    bool world = true;
    for (const ChannelPoint& p : rt::rt_channel_of(climbing, 1).points) world = world && p.up.y == 1.0f && p.up.x == 0.0f && p.up.z == 0.0f;
    check(world, "ring course: a climb that never goes over the top keeps the body's way up");
    // A closed round of 12,000: what the mesh is sent against where the light finds it, and the waves under Mario against the game's.
    constexpr float kRound = 12000.0f, kReach = kRound * 0.76980036f;   // a third of a circle a part
    float round[3][9];
    for (int p = 0; p < 3; ++p) {
        const float a = kTau * static_cast<float>(p) / 3.0f, x = std::cos(a), z = std::sin(a);
        const float place[9] = {kRound * x, 0, kRound * z, kRound * x + kReach * z, 0, kRound * z - kReach * x, kRound * x - kReach * z, 0, kRound * z + kReach * x};
        std::copy(std::begin(place), std::end(place), round[p]);
    }
    RecordingDevice dev;
    rt::RtWaterScene scene;
    WaterStageData rounded;
    const Blob round_pak = ring_blob(round, true, 9);
    check(load_water_pak(round_pak.span(), rounded) == PakError::None && scene.load(dev, round_pak.span()) == PakError::None, "ring course: a closed round loads");
    // A slide's track (the loop) bends the look through it by every wave the pixel draws, as it did on 12-22 at 13:43; a ring that lies level (the round,
    // Sea Slide's) does not come into that case. Planted: the look bent by the bed's rule alone,
    // which measures its throw to the open sky and left no wave at all: Loopdeeswoop's drop was a clear pane with the sky's blue in hard blocks.
    const auto slides = [&rounded](const ChannelDesc& channel) {
        return rt::rt_water_slide(rt::rt_water_rows(rounded.body_desc(1), channel));
    };
    check(slides(course) && !slides(rt::rt_channel_of(rounded, 1)), "slide: a track that turns over is one, a ring that lies level is none");
    const std::string through = strip_comments(shader_source("rt/rt_transmit.hlsl"));
    const auto every_wave = [](const std::string& face) {
        const std::size_t own = face.find("if(ring_is_slide(ring)){returnn;}"), left_out = face.find("constfloatwidth=kBendThrown*thrown");
        return own != std::string::npos && left_out != std::string::npos && own < left_out;
    };
    const std::string face = squash(function_body(through, "float3 water_bend_face("));
    std::string pane = face;
    if (const std::size_t own = pane.find("if(ring_is_slide(ring)){returnn;}"); own != std::string::npos) pane.erase(own, 33u);
    check(every_wave(face), "slide: the look through its water is bent by every wave the pixel draws");
    check(!every_wave(pane), "slide: planted: the bed's rule alone, a clear pane, is refused");
    // A look let straight in for what moves behind the water comes out by the waves too. Planted: bent on the way out alone.
    const auto both_ways = [](const std::string& walk) {
        const std::size_t in_ = walk.find("if(straight&&ring_is_slide(rt_item_ring(at))){dir=refract(look,n,1.0f/c_ior);}"), out = walk.find("way=kTubeDepth/max(-dot(dir,up),0.25f);");
        return in_ != std::string::npos && out != std::string::npos && in_ < out;
    };
    std::string lens = squash(through);
    check(both_ways(lens), "slide: a look through it is bent on its way in and out");
    if (const std::size_t straight = lens.find("if(straight&&ring_is_slide("); straight != std::string::npos) lens.replace(straight, 12u, "if(false");
    check(!both_ways(lens), "slide: planted: straight in and bent on the way out alone, a lens without a wave, is refused");
    // The track is light cyan over a cloud and over the sky's deep blue alike, as the game's (102 227 255 at the middle of Loopdeeswoop's drop) is, and lit.
    const std::array<float, 3> body = shader_constant(through, "kSlideBody");
    const float air = shader_constant(through, "kSlideAir")[0];
    const auto track = [&](Vec3 behind, float share) {
        const auto one = [&](float b, float k, float lit) { return b * std::exp(-k * 1400.0f / 6000.0f) * (1.0f - share) + lit * share; };
        return Vec3{one(behind.x, 0.154f / 0.0565f, body[0]), one(behind.y, 1.0f, body[1]), one(behind.z, 0.0226f / 0.0565f, body[2])};
    };
    const Vec3 cloud{0.596f, 0.853f, 1.0f}, blue{0.05f, 0.15f, 0.70f}, wanted{0.137f, 0.774f, 1.0f};
    const auto as_the_game = [&](float share) {
        const Vec3 over = track(cloud, share);
        return std::fabs(over.x - wanted.x) < 0.1f && std::fabs(over.y - wanted.y) < 0.1f && std::fabs(over.z - wanted.z) < 0.1f && luminance(track(blue, share)) > 0.5f * luminance(over);
    };
    check(std::max({body[0], body[1], body[2]}) <= 0.95f && as_the_game(air), "slide: its water is the game's light cyan, over cloud and blue sky alike");
    check(!as_the_game(0.0f), "slide: planted: clear water alone, as dark as the sky behind it, is refused");
    check(squash(function_body(through, "float3 slide_water(")).find("kSlideBody*(sun+sky)*net,kSlideAir)") != std::string::npos, "slide: its body is lit by the sun and the sky, no lamp of its own");
    // Its rows are fewer than its bends: the eye never meets the still track flatter than kSlideFacing, and its two sides meet at one height.
    const float facing = shader_constant(strip_comments(shader_source("rt/rt_sea.hlsli")), "kSlideFacing")[0];
    check(facing >= 0.25f && facing <= 0.5f &&
              squash(function_body(strip_comments(shader_source("rt/rt_surface.hlsl")), "float3 ring_normal(")).find("still=ring_still(ring,place);") != std::string::npos &&
              squash(function_body(through, "float3 water_still(")).find("ring_still(ring,place)") != std::string::npos &&
              squash(through).find("still=ring_still(rt_item_ring(at),s.at),up=") != std::string::npos,
          "slide: its waves, its mirror and the look through it lie on one still surface, without an edge at a bend");
    rt::RtWaterView view;
    const float f = 1.0f / std::tan(0.5f);
    view.world_to_clip = {f, 0, 0, 0, 0, f, 0, -400.0f * f, 0, 0, -1.0002f, -10.0f, 0, 0, -1, 0};
    view.eye = {0.0f, 400.0f, 0.0f};
    view.viewport_height = 1080.0f;
    view.fov_y = 1.0f;
    view.game_step = view.water_drawn = true;
    const float where = 4.4f;   // Mario's turn round it
    view.focus = {kRound * std::cos(where), 0.0f, kRound * std::sin(where)};
    view.waves.ring_known = true;
    view.waves.ring_wave = {0.7f, -1.9f, 80.0f, 100.0f};
    for (std::uint64_t frame = 1; frame < 4; ++frame) {
        view.frame = view.game_step_index = frame;
        view.fence_value = 950u + frame;
        view.time = 2.0 + static_cast<double>(frame) / 60.0;
        check(scene.record(dev, view).empty(), "ring course: its frame is recorded");
    }
    std::vector<Vec3> places;
    std::vector<float> along;
    for (const rt::RtWaterRow& row : scene.body_rows(1)) {
        along.push_back(along.empty() ? 0.0f : along.back() + length(row.place - places.back()));
        places.push_back(row.place);
    }
    float across_off = 0.0f, along_off = 0.0f, mario_off = 1e9f, seam_off = 1e9f;
    DisplaceConstantsC drawn{};
    std::uint32_t sent = 0u;
    for (const RecordedOp& op : dev.ops) {
        DisplaceConstantsC c;
        if (op.kind != RecordedOp::Kind::Dispatch || op.program != WaterProgram::DisplaceSurface || op.binds.constants[0].size() != sizeof c || places.size() < 2u) continue;
        std::memcpy(&c, op.binds.constants[0].data(), sizeof c);
        drawn = c;
        const auto rise = [&](float from_rail, float on) {
            return ring_height(c.ring_wave[0], c.ring_wave[1], c.ring_wave[2], c.ring_wave[3], from_rail, on, 1.0f, {c.bowl_clock, c.bowl_share});
        };
        // The waves where its ends meet, from either side; under Mario, the game's by the rail's true length (a cubic a third round).
        seam_off = std::fabs(rise(1200.0f, 0.0f) - rise(1200.0f, along.back()));
        const RailSpot under = rail_spot(places, along, true, view.focus);
        const ChannelDesc rail = rt::rt_channel_of(rounded, 1);
        float arc = 0.0f, best = 1e9f, at_ = 0.0f;
        for (int k = 1; k <= 3000; ++k) {
            const Vec3 a = sample_rail(rail, 0.001f * static_cast<float>(k - 1)).position, b = sample_rail(rail, 0.001f * static_cast<float>(k)).position;
            arc += length(b - a);
            if (length(b - view.focus) < best) best = length(b - view.focus), at_ = arc;
        }
        mario_off = std::fabs(rise(1200.0f, under.along) - ring_height(0.7f, -1.9f, 80.0f, 100.0f, 1200.0f, at_, 1.0f));
        const std::vector<std::uint8_t>& vertices = dev.filled[op.binds.refs[*water_binding(WaterProgram::DisplaceSurface, "g_surface")].handle];
        for (std::size_t v = 0; v + 32u <= vertices.size(); v += 32u) {
            float row[8];
            std::memcpy(row, vertices.data() + v, sizeof row);
            const Vec3 at{row[0], row[1], row[2]};
            const RailSpot spot = rail_spot(places, along, true, at);
            const float off = std::fabs(spot.along - row[7]);
            across_off = std::max(across_off, std::fabs(dot(at - spot.place, normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, spot.way))) - row[3]));
            along_off = std::max(along_off, std::min(off, along.back() - off));
            ++sent;
        }
    }
    std::printf("ring course: %u places of a round, the light %.1f across and %.1f along from the mesh; its ends meet to %.2f units, Mario's water is the game's to %.2f\n", sent, across_off,
                along_off, seam_off, mario_off);
    check(sent != 0u && across_off < 25.0f && along_off < 25.0f, "ring course: the light finds each place of the sheet where the mesh has it");
    check(seam_off < 0.5f, "ring course: the waves meet where the channel's ends do");
    check(mario_off < 3.0f, "ring course: under Mario they are the game's own");
    // The camera in its face is under it or over it by those waves (RtWaterScene::raised), as the mesh is raised by them, not by the rail they stand
    // over. Planted: the rail alone, which Sea Slide's water was taken by with the camera up to 180 units under it.
    float raise_off = 0.0f, rail_off = 0.0f;
    const auto rows_of = scene.body_rows(1);
    for (std::size_t k = 0; k + 1u < places.size(); ++k) {
        for (const float from_rail : {-500.0f, 0.0f, 650.0f}) {
            const float bank = (length(rows_of[k].normal) - 1.0f) / kRingBankShare;
            const Vec3 on = places[k], up = normalize(rows_of[k].normal);
            const Vec3 way = rail_spot(places, along, true, on).way, still = on + normalize(cross(up, way)) * from_rail;
            const RailSpot spot = rail_spot(places, along, true, still);
            const float across = dot(still - spot.place, normalize(cross(up, spot.way)));
            const float stands = ring_bank(across, bank) * ring_share(bank, 1.0f, length(still - view.focus)) *
                                 ring_height(drawn.ring_wave[0], drawn.ring_wave[1], drawn.ring_wave[2], drawn.ring_wave[3], 1200.0f - across, spot.along, 1.0f,
                                             {drawn.bowl_clock, drawn.bowl_share});
            for (const float by : {-60.0f, 0.0f, 60.0f}) {
                raise_off = std::max(raise_off, std::fabs(scene.raised(still + up * by, view.time) - stands));
            }
            rail_off = std::max(rail_off, std::fabs(stands));
        }
    }
    std::printf("ring course: its water stands up to %.1f units off its rail, the camera's to %.2f of that\n", rail_off, raise_off);
    check(raise_off < 1.0f, "ring course: the camera is under the water that is drawn");
    check(rail_off > 60.0f, "ring course: planted: by the rail alone it is far off it");
    check(scene.raised(places[0] + Vec3{0.0f, 5000.0f, 0.0f}, view.time) == 0.0f, "ring course: a place far over it is by no water");
    scene.clear(dev);
    // The light reads its rows as that curve, and each row's bank by itself.
    const std::string rail_text = squash(function_body(strip_comments(shader_source("rt/rt_sea.hlsli")), "bool sea_rail("));
    check(rail_text.find("float3on=rail_curve(from.xyz,to.xyz,way_from,way_to,share,way);share=clamp(share+dot(at-on,way)/max(dot(way,way),1e-6f),-0.25f,1.25f);on=rail_curve(from.xyz,to.xyz,way_from,way_to,share,way);way=normalize(way);") !=
                  std::string::npos &&
              rail_text.find("r.along=lerp(from.w,to.w,share);r.across=dot(at-on,side);") != std::string::npos &&
              rail_text.find("r.half_=lerp(ring_bank_of(up0),ring_bank_of(up1),share);") != std::string::npos && rail_text.find("constboolclosed=dot(apart,apart)<1.0f;") != std::string::npos &&
              common.find("way=6.0f*s*r*(to-from)+reach*(r*(1.0f-3.0f*s)*way_from-s*(2.0f-3.0f*s)*way_to);returnfrom+s*s*(3.0f-2.0f*s)*(to-from)+reach*s*r*(r*way_from-s*way_to);") !=
                  std::string::npos &&
              common.find("returnnormalize(before*(b/a)+after*(a/b));") != std::string::npos,
          "ring course: the light reads the rail as the curve it is");
}

// A ring of water is the game's OceanRing (gold7: Sea Slide, Loopdeeloop, Loopdeeswoop; OceanRing.cpp): its half width the pak's default
// width by a point's second argument in twelfths, its ends joined where the pak says so, its waves the ones Mario swims on.
void test_ring_water() {
    namespace rt = galaxy::render::rt;
    constexpr std::size_t kBody = 96 + 256, kRails = 96 + 3 * 256;
    const auto channel = [](std::array<std::int32_t, 3> rate, bool closed, float& bank) {
        Blob b = blob_of(kGolden, sizeof kGolden);
        for (std::size_t k = 0; k < 3u; ++k) put_u32(b, kRails + 80 * k + offsetof(NfldRailPoint, args) + 4, static_cast<std::uint32_t>(rate[k]));
        put_u32(b, kBody + offsetof(NfldBody, flags), kNfldBodyRail | (closed ? kNfldBodyRailClosed : 0u));
        put_f32(b, kBody + offsetof(NfldBody, size), 1200.0f);
        reseal(b);
        WaterStageData d;
        check(load_water_pak(b.span(), d) == PakError::None, "ring water: the golden ring loads");
        bank = d.bodies().size() > 1u ? d.body_desc(1).size.x : 0.0f;
        return rt::rt_channel_of(d, 1);
    };
    float bank = 0.0f;
    const ChannelDesc ring = channel({24, -1, 6}, true, bank), course = channel({28, 14, 12}, false, bank);
    const auto widths = [](const ChannelDesc& c, float a, float b, float d) {
        return c.points.size() == 3u && std::fabs(c.points[0].width - a) < 0.01f && std::fabs(c.points[1].width - b) < 0.01f && std::fabs(c.points[2].width - d) < 0.01f;
    };
    check(bank == 1200.0f && widths(ring, 4800.0f, 2400.0f, 1200.0f) && widths(course, 5600.0f, 2800.0f, 2400.0f),
          "ring water: bank to bank, twice the game's width by each point's second argument in twelfths");
    check(ring.closed && !course.closed && rail_parts(ring) == 3u && rail_parts(course) == 2u, "ring water: joined where the pak joins it, a course with two ends left open");
    // An open course swept: no triangle bridges its two ends.
    const SurfaceMesh swept = build_channel(course, {0.0f, 500.0f, 0.0f}, 1000.0f);
    float longest = 0.0f;
    for (std::size_t i = 0; i + 2u < swept.indices.size(); i += 3u) {
        longest = std::max(longest, std::fabs(swept.coords[swept.indices[i]].y - swept.coords[swept.indices[i + 1u]].y));
    }
    check(!swept.indices.empty() && longest <= 600.0f, "ring water: an open course's ends are not bridged");
    // The place across it that the waves take: the game's, from one bank of the widest channel, along rail x up (calcWaveHeight).
    const std::string common = squash(strip_comments(shader_source("water/water_common.hlsli")));
    const std::string displace = squash(strip_comments(shader_source("water/water_displace_clipmap.hlsl")));
    const std::string sea = squash(strip_comments(shader_source("rt/rt_sea.hlsli")));
    const std::string head = "floatring_across(floatacross){return";
    const std::size_t at = common.find(head);
    float from = 0.0f;
    bool falls = false;
    if (at != std::string::npos) {
        char* rest = nullptr;
        from = std::strtof(common.c_str() + at + head.size(), &rest);
        falls = rest != nullptr && std::strncmp(rest, "f-across;}", 10) == 0;
    }
    float off = 0.0f;
    for (std::size_t i = 0; i < swept.positions.size(); i += 37u) {
        const RailSample s = sample_rail(course, 0.0f);   // the golden course runs straight along x
        const Vec3 game_side = normalize(cross(s.tangent, s.up));
        const float game = 1200.0f + dot(swept.positions[i] - s.position, game_side), ours = from + (falls ? -1.0f : 1.0f) * swept.coords[i].x;
        off = std::max(off, std::fabs(game - ours));
    }
    check(from == 1200.0f && falls && off < 1.0f, "ring water: across it from the game's own bank, the way the game counts");
    check(displace.find("ring_across(v.across),v.along,g_displace.ring_rate,float2(g_displace.bowl_clock,g_displace.bowl_share))") != std::string::npos &&
              sea.find("cos(b.swell.x+0.003f*ring_across(r.across)+b.turns.x*r.along);") != std::string::npos &&
              sea.find("returnshare*(r.bank*(r.side*(-0.003f*a)+r.tangent*(b.turns.x*a+b.turns.y*c))+r.fade*h);") != std::string::npos,
          "ring water: the mesh and its light take the waves at that place");
    // Its waves lie down at its banks as the game's points do (OceanRing.cpp initPoints: fifteen across, two a side eased), and
    // how that share changes is the light's own.
    float eased = 0.0f, turned = 0.0f;
    for (int j = 0; j < 15; ++j) {
        const float from_edge = 7.0f - std::fabs(static_cast<float>(j) - 7.0f);
        const float game = from_edge < 2.0f ? std::sin(from_edge / 2.0f * 0.5f * std::numbers::pi_v<float>) : 1.0f;
        eased = std::max(eased, std::fabs(game - ring_bank((static_cast<float>(j) / 7.0f - 1.0f) * 2800.0f, 2800.0f)));
    }
    for (float across = -2790.0f; across < 2800.0f; across += 90.0f) {
        const float t = std::clamp((1.0f - std::fabs(across) / 2800.0f) / kRingEdge, 0.0f, 1.0f);
        const float slope = t < 1.0f ? (across > 0.0f ? -1.0f : 1.0f) * std::cos(0.5f * std::numbers::pi_v<float> * t) * 0.5f * std::numbers::pi_v<float> / (kRingEdge * 2800.0f) : 0.0f;
        turned = std::max(turned, std::fabs(slope - (ring_bank(across + 0.5f, 2800.0f) - ring_bank(across - 0.5f, 2800.0f))));
    }
    const std::string bank_text = squash(function_body(strip_comments(shader_source("water/water_common.hlsli")), "float ring_bank("));
    check(eased < 1e-5f && turned < 2e-5f && ring_bank(500.0f, 0.0f) == 1.0f, "ring water: its waves lie down at its banks as the game's points do");
    check(common.find("kRingEdge=2.0f/7.0f;") != std::string::npos &&
              bank_text.find("constfloatt=saturate((1.0f-abs(across)/bank)/kRingEdge);") != std::string::npos &&
              bank_text.find("slope=-sign(across)*cos(0.5f*kWaterPi*t)*(0.5f*kWaterPi)/(kRingEdge*bank);") != std::string::npos &&
              bank_text.find("returnsin(0.5f*kWaterPi*t);") != std::string::npos,
          "ring water: the shaders' banks are those");
    const std::string sheet = squash(function_body(strip_comments(shader_source("water/water_displace_clipmap.hlsl")), "void displace_surface("));
    check(sheet.find("constfloathalf_=ring_bank_of(v.normal);bank=ring_bank(v.across,half_,slope);v.normal=normalize(v.normal);") != std::string::npos &&
              sheet.find("h0=bank*share*ring_height(") != std::string::npos && sheet.find("height*=bank;jac=1.0f+bank*(jac-1.0f);up_by*=bank;") != std::string::npos &&
              sheet.find("ripple=bank*(") != std::string::npos,
          "ring water: the swell, the waves and the ripples all lie down there");
    check(count_of(sea, "sea_banked(w,b.kind,at,") == 3u && sea.find("rise=rise*r.bank+r.fade*m.crest_height;variance*=r.bank*r.bank;m.crest_height*=r.bank;m.jacobian=1.0f+r.bank*(m.jacobian-1.0f);") != std::string::npos,
          "ring water: and are lit as they lie");
    // How far off the bank is reaches both with the normal's length: through the pass's own upload, and back out as the shaders read it.
    check(common.find("returnmax((length(normal)-1.0f)/kRingBankShare,0.0f);") != std::string::npos &&
              shader_constant(strip_comments(shader_source("water/water_common.hlsli")), "kRingBankShare")[0] == kRingBankShare,
          "ring water: the bank's place is read as it is written");
    // A stage of two rings, the first of them half a million units off (Loopdeeloop's start channel and its course).
    {
        Blob b = blob_of(kGolden, sizeof kGolden);
        constexpr std::size_t kFirst = 96;
        put_u32(b, kFirst + offsetof(NfldBody, kind), static_cast<std::uint32_t>(FluidBodyKind::Ring));
        const float far_[3] = {0.0f, 0.0f, 500000.0f}, near_[3] = {0.0f, 0.0f, 30000.0f};
        for (std::size_t k = 0; k < 3u; ++k) {
            put_f32(b, kFirst + offsetof(NfldBody, origin) + 4u * k, far_[k]);
            put_f32(b, kBody + offsetof(NfldBody, origin) + 4u * k, near_[k]);
        }
        put_u32(b, kBody + offsetof(NfldBody, kind), static_cast<std::uint32_t>(FluidBodyKind::Ring));
        put_u32(b, kBody + offsetof(NfldBody, flags), kNfldBodyRail);
        put_f32(b, kBody + offsetof(NfldBody, waves), 1.0f);
        put_f32(b, kBody + offsetof(NfldBody, size), 1200.0f);
        for (std::size_t p = 0; p < 3u; ++p) {
            const float x = 1000.0f * (static_cast<float>(p) - 1.0f);
            const float place[9] = {x, 0.0f, -3000.0f, x - 300.0f, 0.0f, -3000.0f, x + 300.0f, 0.0f, -3000.0f};
            for (std::size_t k = 0; k < 9u; ++k) put_f32(b, kRails + 80u * p + 4u * k, place[k]);
            put_u32(b, kRails + 80u * p + offsetof(NfldRailPoint, args) + 4u, 28u);
        }
        reseal(b);
        RecordingDevice dev;
        rt::RtWaterScene scene;
        check(scene.load(dev, b.span()) == PakError::None, "ring water: a stage of two rings loads");
        rt::RtWaterView view;
        const float f = 1.0f / std::tan(0.5f);
        view.world_to_clip = {f, 0, 0, 0, 0, f, 0, -400.0f * f, 0, 0, -1.0002f, -10.0f, 0, 0, -1, 0};
        view.eye = {0.0f, 400.0f, 0.0f};
        view.viewport_height = 1080.0f;
        view.fov_y = 1.0f;
        view.game_step = view.water_drawn = true;
        float least = 1.0e9f, most = 0.0f;
        std::uint32_t uploaded = 0u;
        for (std::uint64_t frame = 1; frame < 4; ++frame) {
            view.frame = view.game_step_index = frame;
            view.fence_value = 900u + frame;
            view.time = 2.0 + static_cast<double>(frame) / 60.0;
            check(scene.record(dev, view).empty(), "ring water: its frame is recorded");
        }
        for (const RecordedOp& op : dev.ops) {
            if (op.kind == RecordedOp::Kind::Dispatch && op.program == WaterProgram::DisplaceSurface) {
                const std::vector<std::uint8_t>& sent = dev.filled[op.binds.refs[*water_binding(WaterProgram::DisplaceSurface, "g_surface")].handle];
                for (std::size_t at_ = 0; at_ + 32u <= sent.size(); at_ += 32u) {
                    float row[8];
                    std::memcpy(row, sent.data() + at_, sizeof row);
                    const float bank_ = (length(Vec3{row[4], row[5], row[6]}) - 1.0f) / kRingBankShare;
                    least = std::min(least, bank_);
                    most = std::max(most, bank_);
                    ++uploaded;
                }
            }
        }
        check(uploaded != 0u && least > 2798.0f && most < 2802.0f, "ring water: each place of its sheet is sent with how far off its bank is");
        const std::uint32_t here = scene.owner(FluidBodyKind::Ring, {}, 0.0f);
        view.eye.z = view.focus.z = 500000.0f;
        view.world_to_clip[11] = -10.0f + 1.0002f * 500000.0f, view.world_to_clip[15] = 500000.0f;
        view.frame = view.game_step_index = 4;
        (void)scene.record(dev, view);
        const std::uint32_t there = scene.owner(FluidBodyKind::Ring, {}, 0.0f);
        std::printf("ring water: %u places sent, their bank %.1f to %.1f off; the drawn ring is body %u, and %u by the first\n", uploaded, least, most, here, there);
        check(here == 1u && there == 0u, "ring water: of two rings the drawn one is the one the eye is at");
        scene.clear(dev);
    }
    test_ring_course(common, sea, sheet);
    // The waves' light is read where the mesh took them: on a body's own plane for the clipmap's bodies alone.
    const auto number = [](FluidBodyKind k) { return std::to_string(static_cast<unsigned>(k)) + "u"; };
    check(sea.find("kSeaBowl=" + number(FluidBodyKind::Bowl) + ",kSeaRing=" + number(FluidBodyKind::Ring) + ";") != std::string::npos &&
              sea.find("return(kind==kSeaBowl||kind==" + number(FluidBodyKind::AreaBox) + "||kind==" + number(FluidBodyKind::AreaCylinder) + "||kind==" + number(FluidBodyKind::Pool) +
                       ")&&dot(n,up)>0.999f;") != std::string::npos &&
              count_of(sea, "sea_on_plane(") == 5u && count_of(sea, "0.999f") == 1u,
          "ring water: a ring is lit by the waves it is raised by, level or not");
    // The tracer's ring of it (rt_transmit.hlsl, rt_clear.hlsl): the stage's own water, with no tint, body or lift of its own
    // (checked with the channel's optics above; the owner, 12-08 and 12-21: clear, never blue).
    const std::string transmit_text = strip_comments(shader_source("rt/rt_transmit.hlsl")), transmit = squash(transmit_text);
    const std::string clear_text = strip_comments(shader_source("rt/rt_clear.hlsl")), clear_flat = squash(clear_text);
    const auto colour = [&](const char* name) { return shader_constant(transmit_text, name); };
    // From above, nothing solid under it: a body kTubeDepth deep over the open, in by the wave and out by its flat underside. Over still
    // water the view leaves as it came, moved aside; through a wave's face it turns, and by no more than a wave can turn it.
    const auto through_body = [](Vec3 look, Vec3 n, Vec3 up, float ior, bool jumps) {
        const auto bend = [](Vec3 d, Vec3 m, float eta) {
            const float c = -dot(d, m), k = 1.0f - eta * eta * (1.0f - c * c);
            return k < 0.0f ? Vec3{} : d * eta + m * (eta * c - std::sqrt(k));
        };
        const Vec3 in = bend(look, n, 1.0f / ior), out = bend(in, up, ior);
        return dot(out, out) > 0.0f ? out : jumps ? look : normalize(in - up * dot(in, up));
    };
    float still_turn = 0.0f, least_turn = 9.0f, most_turn = 0.0f, step_ = 0.0f, planted_step = 0.0f;
    for (const float down : {0.25f, 0.5f, 0.75f, 0.95f}) {
        const Vec3 look{std::sqrt(1.0f - down * down), -down, 0.0f}, up{0.0f, 1.0f, 0.0f};
        still_turn = std::max(still_turn, length(through_body(look, up, up, kWaterIor, false) - look));
        for (const float tilt : {-0.2f, 0.2f}) {
            const float bent_by = length(through_body(look, normalize(Vec3{tilt, 1.0f, 0.0f}), up, kWaterIor, false) - look);
            least_turn = std::min(least_turn, bent_by), most_turn = std::max(most_turn, bent_by);
        }
        for (int k = -250; k < 250; ++k) {  // along a wave, a thousandth of a turn at a time
            const Vec3 a = normalize(Vec3{static_cast<float>(k) * 0.001f, 1.0f, 0.0f}), b = normalize(Vec3{static_cast<float>(k + 1) * 0.001f, 1.0f, 0.0f});
            step_ = std::max(step_, length(through_body(look, a, up, kWaterIor, false) - through_body(look, b, up, kWaterIor, false)));
            planted_step = std::max(planted_step, length(through_body(look, a, up, kWaterIor, true) - through_body(look, b, up, kWaterIor, true)));
        }
    }
    std::printf("ring water: over the open the view turns %.5f through still water, %.3f to %.3f through a wave's face of 11 degrees, %.3f at a step at the most (planted, unbent past the turn: %.3f)\n", still_turn, least_turn,
                most_turn, step_, planted_step);
    check(still_turn < 1e-3f && least_turn > 0.02f && most_turn < 0.6f, "ring water: the view through its body is bent by its waves alone");
    check(step_ < 0.08f && planted_step > 0.2f, "ring water: and never by a jump (planted: one is refused)");
    const float depth_ = colour("kTubeDepth")[0];
    const std::size_t opened = transmit.find("if(ring_on_rail(rt_item_ring(at))){"), ended = transmit.find("deep=true;");
    check(depth_ >= 300.0f && depth_ <= 1500.0f && opened != std::string::npos && ended != std::string::npos && opened < ended &&
              transmit.find("way=kTubeDepth/max(-dot(dir,up),0.25f);from=s.at+dir*way;constfloat3bent=refract(dir,up,c_ior);dir=dot(bent,bent)>0.0f?bent:normalize(dir-up*dot(dir,up));over_open=true;phase=kStepLast;continue;}") <
                  ended,
          "ring water: with nothing solid under it the sky is seen through it, no sea's deep colour");
    // Red kept against green by that slab, seen straight down: under 0.8 it shows beside the white of the sky; over 0.5 it stays a slight cyan.
    const float clear_way = shader_constant(strip_comments(shader_source("rt/rt_common.hlsli")), "kWaterClear")[0];
    const auto red_kept = [&](float slab) { return std::exp(-(kWaterOptics[1].absorb.x - 1.0f) * slab / clear_way); };
    std::printf("ring water: the slab keeps %.3f of red against green (planted 500: %.3f)\n", red_kept(depth_), red_kept(500.0f));
    check(red_kept(depth_) < 0.8f && red_kept(depth_) > 0.5f && red_kept(500.0f) > 0.8f, "ring water: thin over the sky it still reads a slight cyan");
    // Mario shows where he is in every water (the owner, 12-23): the look at him goes straight, in and out, and a bent one passes him.
    check(transmit.find("straight=!rt_eye_under()&&water_shows_mover(s.at,look,place_at(int2(id.xy)),int2(id.xy));dir=straight?look:refract(") != std::string::npos &&
              squash(function_body(transmit_text, "bool water_shows_mover(")).find("water_nearest(place,look,max(deep_in-slack,0.0f),deep_in+slack,true)>=0.0f") != std::string::npos &&
              transmit.find("dir=straight?look:leaves?bent:reflect(dir,h.ns);") != std::string::npos,
          "water: what moves shows where the game draws it");
    check(transmit.find("if(got.moving&&way_kind==kWayWater&&!straight&&!(past_mover>0.0f)){constfloatstill_far=water_nearest(q_from,q_dir,got.far_,q_reach,false);") != std::string::npos,
          "water: and never a second time, where the light's own bend would throw it");
    check(transmit.find("}elseif(got.met&&!got.moving){") != std::string::npos &&
              transmit.find("k.moving=k.l.hit&&(g_items.Load(g_at.x+k.l.h.item*kItemBytes+4u)&kItemMoves)!=0u;") != std::string::npos,
          "water: the look is aimed at the drawn bed only where that is no swimmer");
    // Thin water over ground: none of its own surface at no thickness, all of it past kWaterEdgeWay, and no step between.
    const std::string optics_text = strip_comments(shader_source("water/water_optics.hlsli"));
    const float edge = shader_constant(optics_text, "kWaterEdgeWay")[0];
    const auto edge_share = [](float way, float full) {
        const float x = std::clamp(way / full, 0.0f, 1.0f);
        return x * x * (3.0f - 2.0f * x);
    };
    float rise = 0.0f, last_share = 0.0f, planted_rise = 0.0f;
    bool falls_back = false;
    for (float way = 0.0f; way <= 2.0f * edge; way += 0.25f) {
        const float here = edge_share(way, edge);
        falls_back = falls_back || here < last_share;
        rise = std::max(rise, here - last_share), last_share = here;
        planted_rise = std::max(planted_rise, (way >= edge ? 1.0f : 0.0f) - (way - 0.25f >= edge ? 1.0f : 0.0f));
    }
    std::printf("thin water: its surface comes in over %.0f units, %.4f a quarter unit at the most (planted, cut at once: %.1f)\n", edge, rise, planted_rise);
    check(edge >= 18.0f && edge <= 36.0f && edge_share(0.0f, edge) == 0.0f && edge_share(edge, edge) == 1.0f && !falls_back && rise < 0.02f && planted_rise == 1.0f,
          "thin water: none of its surface at no thickness, all at full, without a step");
    check(squash(function_body(optics_text, "float water_edge_share(")).find("returnsmoothstep(0.0f,kWaterEdgeWay,way);") != std::string::npos &&
              transmit.find("if(bed&&!rt_eye_under()){share=max(share*lerp(water_edge_share(way),1.0f,pool),1.0f/255.0f);}") != std::string::npos,
          "thin water: the surface goes by the way through it to the ground behind it");
    check(clear_flat.find("cover=plunge+(1.0f-plunge)*share;colour=(froth+share*(colour-froth))/max(cover,1e-3f);") != std::string::npos,
          "thin water: its white water stays whole, so a shore's line does not fade with it");
    check(clear_flat.find("kRailMirror") == std::string::npos && clear_flat.find("clear_on_rail") == std::string::npos, "ring water: mirrors the sky as every water does");
    // What a wave's turn adds to the mirror is laid in part, so the backs of the waves show the bed; the still water's mirror is whole.
    const float wave_mirror = shader_constant(clear_text, "kWaveMirror")[0];
    check(wave_mirror > 0.2f && wave_mirror < 0.8f &&
              clear_flat.find("if(water&&!rt_eye_under()){constfloatlevel=meniscus_fresnel(c_still,seen_ior,1.0e4f);paths.fresnel=min(paths.fresnel,lerp(level,paths.fresnel,kWaveMirror));}") !=
                  std::string::npos &&
              clear_flat.find("c_still=abs(dot(still,look));") != std::string::npos,
          "sea light: a wave's back shows the bed under it, the still water mirrors whole");
    // Every sky is mirrored alike, by the slope's own share: the waves are seen by it.
    check(clear_flat.find("constfloatwater_f=paths.fresnel;") != std::string::npos && clear_flat.find("sky_over_water") == std::string::npos &&
              clear_flat.find("paths.fresnel*=lerp(kWaterMirrorShown,1.0f,far_sea);") != std::string::npos,
          "sea light: water mirrors every sky by its slope");
    check(clear_flat.find("paths.fresnel=water&&rt_eye_under()?0.0f:water||foam?meniscus_fresnel(") != std::string::npos,
          "sea light: from below the face's mirror is laid once, by the look through it");
    // The light that wanders in water counts by its amount: a warm sun's own colour turned the cyan to green. And a low sun still lights a sea.
    const std::string glow_text = squash(function_body(transmit_text, "float3 water_glow("));
    check(glow_text.find("max(rt_sun_into_water(),kSunInWaterLeast));constfloat3diffuse=dot(about,float3(0.2126f,0.7152f,0.0722f)).xxx;") != std::string::npos &&
              squash(function_body(strip_comments(shader_source("water/water_optics.hlsli")), "float3 water_light(")).find("diffuse*deep*(1.0f-exp(-sigma_t.g*max(length,0.0f)))") != std::string::npos,
          "sea light: water's own light is its own colour, near and far, under any sun");
    // A wave's face toward the sun gives back more of it than the still water, one away from it less, never past a share.
    const std::string sunlit = squash(function_body(transmit_text, "float wave_sunlit("));
    const float turn = colour("kWaveSunlit")[0];
    check(turn >= 0.8f && turn <= 1.6f && sunlit.find("still=ring!=0u?rt_ring_normal(ring,place):shape,") != std::string::npos &&
              sunlit.find("returnclamp(1.0f+dot(n-still,kWaveSunlit*sun+(up-still*level)*(kWaveSide/max(level,kWaveSideLeast))),0.5f,1.6f);") != std::string::npos &&
              count_of(transmit, "sunlit);") == 2u,
          "sea light: a wave's face to the sun is brighter, one away from it darker; on the side of a ball or a ring of water one turned up is too");
    const std::string surface_text = strip_comments(shader_source("rt/rt_surface.hlsl"));
    const float whitens = shader_constant(surface_text, "kRailWhite")[0];
    check(whitens > 0.3f && whitens < 0.8f && squash(surface_text).find("if(sea_on_rail(ring)){meta.jacobian=lerp(1.0f,meta.jacobian,kRailWhite);}own=water_own(") != std::string::npos &&
              squash(function_body(strip_comments(shader_source("rt/rt_sea.hlsli")), "bool sea_on_rail(")).find("+20u+(triangle_&~kRingHit)*16u)>1u;") != std::string::npos,
          "ring water: a sheltered course whitens less than an open sea");
    // How far the eye is from it: from its box, whose rail climbs and falls half its height to either side.
    FluidBodyDesc box;
    box.kind = FluidBodyKind::Ring;
    box.size = {12000.0f, 1500.0f, 12000.0f};
    WaterView v;
    v.near_plane = 10.0f;
    v.eye = {3000.0f, 1200.0f, -4000.0f};
    const float inside = nearest_distance(box, v);
    v.eye.y = 2500.0f;
    check(inside == 10.0f && std::fabs(nearest_distance(box, v) - 1000.0f) < 0.01f, "ring water: the eye's distance is to the rail's box");
}

// Clear bodies that are not water (glass, crystal, ice, a soap film): each keeps its own colour and can be seen.
void test_clear_bodies() {
    const std::string transmit = squash(strip_comments(shader_source("rt/rt_transmit.hlsl")));
    const std::string clear_text = strip_comments(shader_source("rt/rt_clear.hlsl"));
    const std::string clear = squash(clear_text);
    const std::string shade = squash(strip_comments(shader_source("rt/rt_shade.hlsli")));
    check(transmit.find("constboolcast_given=configured&&!clear_blank_row(colour);constboolpainted=own||(!cast_given&&layer.a>0.5f*kRtLayerOwn);") !=
              std::string::npos,
          "glass: a row of white or black gives no cast, so the art keeps its colour (the pink walkway)");
    check(transmit.find("returnmax(lerp(cast,lin/max(max(lin.r,max(lin.g,lin.b)),0.002f),dyed),1e-4f);") != std::string::npos &&
              transmit.find("kGlassPale=0.35f,kGlassDyed=0.7f;") != std::string::npos,
          "glass: saturated art is a dye: it passes that hue whole, not a tenth of its colour (the door jewels)");
    check(transmit.find("constboolblank=clear_blank_row(colour);constfloat3art=configured&&!blank?") != std::string::npos,
          "glass: a black or white row is no cast on a stone: the pixel's paint colours it (the green warp star, the door jewels)");
    // Ice: one law (rt_ice.hlsli), by the units of its way and its own spectrum, and no paint laid on its face.
    check(clear.find("if(mode==kOpticIce)") == std::string::npos && clear.find("Frost") == std::string::npos,
          "ice: no frost is painted over its face, which stood as fog before what it holds");
    check(transmit.find("(ice_own?ice_dye(way):exp(-sigma*way))") != std::string::npos &&
              transmit.find("constfloatscatter_w=ice_own||hueless?0.0f:") != std::string::npos &&
              transmit.find("constfloatgem_body=(gem||ice)&&!air_bubble?rt_optics(at).body:0.0f;") != std::string::npos &&
              transmit.find("constfloat3own_body=ice?ice_out(ice_body(kIceSeenBack))*max(own_art,kIcePaintLeast):own_art;") != std::string::npos,
          "ice: a slab is clear and dyes what is seen through it blue by the way through it; a creature of ice has its own paint in its bubbles' light");
    check(transmit.find("constboolgrey=crystal&&cast_high-cast_low<0.05f*cast_high,silver=grey&&rt_gem_solid(at);constboolhueless=grey&&!silver;") != std::string::npos,
          "crystal: a stone of no hue sends back nothing of its own (the shell of a fading Star Bit was grey over the blue one inside)");
    const std::string glue = squash(strip_comments(read_text(std::string(GALAXY_WATER_SHADER_ROOT) + "/../src/render/core/rt_glue.cpp")));
    check(glue.find("if(site_bubble){rt_->frame_raster_over") == std::string::npos && glue.find("rt_->frame_clear_draws.emplace_back(i,skin.key);") != std::string::npos,
          "soap bubble: it is one of the clear layer's draws, traced, and no painted film of the game's lies over it");
    check(glue.find("rt_->frame_clear_draws.emplace_back(i,skin.key);rt_->frame_water_clear=true;rt_->frame_water_drawn=rt_->frame_water_drawn||site_water;") != std::string::npos,
          "water drawn by code alone (a sea with no mesh and no body placed) has its waves");
    check(clear.find("if(g_items.Load(at+60u)==kRtSiteBubbleIndex){film_dye=hue/max(max(hue.r,max(hue.g,hue.b)),0.002f);}") != std::string::npos,
          "soap bubble: its warning colour dyes what is seen through it, so a burst to come is seen in a dim stage too");
    check(clear.find("if((crystal||mode==kOpticGlass||mode==kOpticFilm)&&!under_look&&!l.hit){") != std::string::npos &&
              clear.find("r=max(r,rt_studio(dir,n)*glass_empty_sky(dir));") != std::string::npos,
          "glass: in an empty sky a polished face still mirrors the stage's key light, so it reads as glass");
    check(clear.find("if(crystal&&!under_look&&rt_optics(at).body>0.0f){constfloat3art=sqrt(rt_clear_art(at));r=max(r,(rt_studio(dir,n)+glass_rim(c,turn,sun+sky))*art);") != std::string::npos,
          "crystal: its facets take the studio's light everywhere, indoors and under a drawn sky too");
    // The studio stands in for a sky only where there is none. By the shader's own two bounds: a flat pane under a dark
    // blue sky (the Observatory's, its drawn mean 0.033) mirrors that sky alone, black space (Space Junk's, 0.001) the studio.
    const std::size_t bounds_at = clear.find("staticconstfloatkGlassSkyEmpty=");
    float empty_most = 1.0f, drawn_least = 1.0f;
    if (bounds_at != std::string::npos) {
        const std::string bounds = clear.substr(bounds_at, clear.find(';', bounds_at) - bounds_at);
        empty_most = std::stof(bounds.substr(bounds.find('=') + 1));
        drawn_least = std::stof(bounds.substr(bounds.find("kGlassSkyDrawn=") + 15));
    }
    check(empty_most > 0.001f && drawn_least < 0.033f && empty_most < drawn_least &&
              clear.find("return1.0f-smoothstep(kGlassSkyEmpty,kGlassSkyDrawn,drawn);") != std::string::npos,
          "glass: a flat pane under a dark blue sky mirrors that sky, not a white studio plate");
    check(shade.find("constfloatfloor_=smoothstep(0.995f,0.999f,dot(n,up));") != std::string::npos &&
              shade.find("(1.0f-floor_)*(kStudioFill*") != std::string::npos,
          "glass: on a floor in black space the studio's fill and strip do not lie over the pane as one white plate");
}

void test_water_owner() {
    namespace rt = galaxy::render::rt;
    using rt::rt_water_owner;
    constexpr std::uint32_t kNone = ComputeDispatch::kNoBody;
    FluidBodyDesc bowl, area, far_area, pool, ball;
    bowl.kind = FluidBodyKind::Bowl, bowl.origin = {0.0f, 0.0f, 0.0f}, bowl.size = {7000.0f, 7000.0f, 7000.0f};
    area.kind = FluidBodyKind::AreaBox, area.origin = {20000.0f, -300.0f, 0.0f}, area.size = {500.0f, 1000.0f, 800.0f};
    far_area = area, far_area.origin = {26000.0f, -300.0f, 0.0f};
    pool.kind = FluidBodyKind::Pool, pool.origin = {0.0f, 5000.0f, 0.0f}, pool.size = {400.0f, 2.0f, 400.0f};
    ball.kind = FluidBodyKind::Sphere, ball.origin = {0.0f, 0.0f, 30000.0f}, ball.size = {1500.0f, 1500.0f, 1500.0f};
    const std::vector<FluidBodyDesc> bodies{bowl, area, far_area, pool, ball};
    check(body_surface(area).y == 700.0f && body_surface(pool).y == 5002.0f && body_surface(bowl).y == 0.0f && body_surface(ball).z == 30000.0f,
          "surface: an area's water stands at its top, a bowl's and a ball's at their origin");
    check(rt_water_owner(bodies, std::nullopt, {0.0f, 0.0f, 0.0f}, 7100.0f) == 0u, "owner: a bowl's flat sheet of the stage's model is the bowl's");
    check(rt_water_owner(bodies, std::nullopt, {20000.0f, 700.0f, 0.0f}, 900.0f) == 1u && rt_water_owner(bodies, std::nullopt, {26000.0f, 690.0f, 100.0f}, 900.0f) == 2u,
          "owner: each of two pools takes its own sheet");
    check(rt_water_owner(bodies, std::nullopt, {20000.0f, -300.0f, 0.0f}, 900.0f) == kNone, "owner: a sheet at an area's floor is not its surface");
    check(rt_water_owner(bodies, std::nullopt, {23000.0f, 700.0f, 0.0f}, 900.0f) == kNone, "owner: a sheet between two pools is neither's: it stays as drawn");
    check(rt_water_owner(bodies, std::nullopt, {0.0f, 900.0f, 0.0f}, 500.0f) == kNone, "owner: nor one a storey over the bowl");
    check(rt_water_owner(bodies, std::nullopt, {0.0f, 0.0f, 30000.0f}, 1510.0f) == 4u && rt_water_owner(bodies, std::nullopt, {0.0f, 0.0f, 30000.0f}, 600.0f) == kNone,
          "owner: a ball of water about a ball's own size is it, a smaller one inside is not");
    check(rt_water_owner(bodies, FluidBodyKind::Bowl, {}, -1.0f) == 0u && rt_water_owner(bodies, FluidBodyKind::AreaBox, {25000.0f, 700.0f, 0.0f}, 10.0f) == 2u &&
              rt_water_owner(bodies, FluidBodyKind::Ring, {}, -1.0f) == kNone,
          "owner: a code-drawn sea is its kind's nearest, without a place the first, of a kind the stage has none of nobody's");
    check(rt_water_owner(bodies, std::nullopt, {}, -1.0f) == kNone, "owner: a sheet whose place is not known is nobody's");
    std::vector<rt::RtWaterRow> rows = rt::rt_water_rows(area, {});
    check(rows.size() == 1u && rows[0].place.y == 700.0f, "owner: the still surface a ray reads is the area's top");
}

// The game's own waves for the bodies it moves itself (rt_water_scene.h rt_take_sea_waves, rt_water_body_state; W4b):
// OceanRing's phases and heights from its draw's `waves` row reach the body's state, unwrapped, at their whole rate; a draw
// without the row, another kind or a row that is not finite leave the still state. A bowl's swell runs by the waves' clock.
// The game's bodies moving through water (rt_water_scene.h rt_take_water_contacts; RB-04): none, one, the most and one
// past it; none between steps (a held world, a frame the step did not reach); none not finite or with no size. Each keeps
// its world places as the list gives them, so a camera cut changes nothing of them; the player is never among them (the
// ripples take him from the view's focus, once).
void test_water_contacts() {
    namespace rt = galaxy::render::rt;
    std::vector<std::array<float, 8>> rows(rt::kRtWaterContactsMost + 1u);
    for (std::uint32_t i = 0; i < rows.size(); ++i) {
        const float x = 10.0f * static_cast<float>(i);
        rows[i] = {x, 5.0f, -3.0f, x + 1.0f, -5.0f, -3.0f, 30.0f + static_cast<float>(i), 0.0f};
    }
    const auto take = [&](std::uint32_t n, bool step) {
        return rt::rt_take_water_contacts(reinterpret_cast<const float(*)[8]>(rows.data()), n, step);
    };
    check(take(0u, true).empty() && rt::rt_take_water_contacts(nullptr, 5u, true).empty(), "contacts: none listed, none taken");
    const auto one = take(1u, true);
    check(one.size() == 1u && one[0].last.x == 0.0f && one[0].last.y == 5.0f && one[0].now.x == 1.0f && one[0].now.y == -5.0f &&
              one[0].radius == 30.0f,
          "contacts: one, its last and now places and radius as the list gives them");
    const auto most = take(rt::kRtWaterContactsMost, true), past = take(rt::kRtWaterContactsMost + 1u, true);
    check(most.size() == 64u && past.size() == 64u && past.back().radius == 93.0f, "contacts: 64 taken, a 65th left");
    check(take(rt::kRtWaterContactsMost, false).empty(), "contacts: a frame without a game step (held, between steps) stirs nothing");
    rows[1][3] = std::numeric_limits<float>::quiet_NaN();
    rows[2][6] = 0.0f;
    check(take(4u, true).size() == 2u, "contacts: one not finite and one with no size are left");
}

void test_sea_waves() {
    namespace rt = galaxy::render::rt;
    float ring_rows[16][4]{};
    ring_rows[rt::kRtRingWavesRow][0] = 31.0f;
    ring_rows[rt::kRtRingWavesRow][1] = 47.5f;
    ring_rows[rt::kRtRingWavesRow][2] = 80.0f;
    ring_rows[rt::kRtRingWavesRow][3] = 100.0f;
    rt::RtSeaWaves w;
    check(rt::rt_take_sea_waves(FluidBodyKind::Ring, ring_rows, 16u, w) && w.ring_known && w.ring_wave[0] == 31.0f && w.ring_wave[3] == 100.0f,
          "sea waves: the ring's phases and heights from its draw");
    const WaterBodyState bowl = rt::rt_water_body_state(FluidBodyKind::Bowl, w, 12.5f);
    const WaterBodyState ring = rt::rt_water_body_state(FluidBodyKind::Ring, w, 12.5f);
    const WaterBodyState sphere = rt::rt_water_body_state(FluidBodyKind::Sphere, w, 12.5f);
    check(bowl.bowl_clock == 12.5f && bowl.bowl_share == 1.0f && bowl.ring_rate == 0.0f, "sea waves: a bowl's swell runs by the waves' clock");
    check(ring.ring_wave[1] == 47.5f && ring.ring_wave[2] == 80.0f && ring.ring_rate == 1.0f && ring.bowl_share == 0.0f,
          "sea waves: a ring's state holds its wave at its whole rate");
    check(sphere.bowl_share == 0.0f && sphere.ring_rate == 0.0f, "sea waves: another kind keeps the still state");
    rt::RtSeaWaves none;
    float short_rows[15][4]{};
    float bad_rows[16][4]{};
    bad_rows[rt::kRtRingWavesRow][0] = std::numeric_limits<float>::quiet_NaN();
    check(!rt::rt_take_sea_waves(FluidBodyKind::Ring, short_rows, 15u, none) && !rt::rt_take_sea_waves(FluidBodyKind::Ring, bad_rows, 16u, none) &&
              !rt::rt_take_sea_waves(FluidBodyKind::Bowl, ring_rows, 16u, none) && !none.ring_known &&
              rt::rt_water_body_state(FluidBodyKind::Ring, none, 12.5f).ring_rate == 0.0f,
          "sea waves: no row, a row that is not finite or another kind: the still state");
    // The scene hands them to the pass: the bowl's displacement constants carry the phases it was given.
    rt::fake::ScopedRtOn on;
    rt::fake::reset_log();
    rt::fake::log().async_queue = true;
    rt::Backend backend;
    check(backend.start(nullptr, nullptr), "sea waves: the stand-in back end starts");
    rt::RtWaterDevice dev(backend);
    check(dev.make_programs(), "sea waves: the programs are made");
    std::vector<std::uint8_t> arena(1u << 22);
    std::size_t used = 0;
    const auto allocate = [&](std::size_t bytes, std::size_t alignment) {
        used = (used + alignment - 1u) / alignment * alignment;
        if (used + bytes > arena.size()) {
            return rt::RtWaterUpload{};
        }
        const rt::RtWaterUpload at{arena.data() + used, 0x20000000u + used};
        used += bytes;
        return at;
    };
    const std::span<const std::byte> golden(reinterpret_cast<const std::byte*>(kGolden), sizeof kGolden);
    rt::RtWaterScene scene;
    check(scene.load(dev, golden) == PakError::None, "sea waves: the golden pak loads");
    const auto found = [&](float a, float b) {
        for (std::size_t at = 0; at + 8u <= used; at += 4u) {
            float x = 0.0f, y = 0.0f;
            std::memcpy(&x, arena.data() + at, 4u);
            std::memcpy(&y, arena.data() + at + 4u, 4u);
            if (x == a && y == b) {
                return true;
            }
        }
        return false;
    };
    rt::RtWaterView view;
    const float f = 1.0f / std::tan(0.5f), a = 16.0f / 9.0f, z_near = 10.0f, z_far = 60000.0f;
    const Vec3 eye{100.0f, 400.0f, 1500.0f};
    const std::array<float, 16> p{f / a, 0, 0, 0, 0, f, 0, 0, 0, 0, z_far / (z_near - z_far), z_near * z_far / (z_near - z_far), 0, 0, -1, 0};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 3; ++c) {
            view.world_to_clip[r * 4 + c] = p[r * 4 + c];
        }
        view.world_to_clip[r * 4 + 3] = p[r * 4 + 3] - p[r * 4 + 0] * eye.x - p[r * 4 + 1] * eye.y - p[r * 4 + 2] * eye.z;
    }
    view.eye = eye;
    view.focus = {eye.x, 0.0f, eye.z - 300.0f};
    view.time = 2.0;
    view.game_step = true;
    view.game_step_index = 1u;
    view.frame = 1u;
    view.fence_value = 901u;
    view.waves = w;
    static int commands, descriptors, graphics_queue;
    used = 0;
    backend.frame(1u);
    backend.begin(&commands, 1u, &descriptors);
    dev.begin_frame(rt::RtWaterFrame{&commands, 1u, &descriptors, &graphics_queue, 1u, allocate, {}});
    (void)scene.record(dev, view);
    dev.end_frame();
    backend.end();
    const bool carried = found(wave_clock(2.0), 1.0f);
    check(carried, "sea waves: the bowl's displacement constants carry its swell's clock");
    std::printf("sea waves: the bowl's phases %s the pass's constants (%zu bytes uploaded)\n", carried ? "reach" : "do not reach", used);
    scene.clear(dev);
}
#endif
}  // namespace

// The cook's own paks for every stage of the disc (fluid_bodies_tests.rs disc_census_counts_every_stage writes them
// under NEBULA_FLUID_OUT with census.tsv): each loads here by the C++ reader, as the cook's reader took it, with the
// census's bodies, falls and depth bytes, and gives the tracer its medium and falls. Without the variable (a build with
// no disc) it says so and checks nothing.
std::string env_text(const char* name) {
#if defined(_MSC_VER)
    char* v = nullptr;
    std::size_t n = 0;
    if (_dupenv_s(&v, &n, name) != 0 || v == nullptr) {
        return {};
    }
    std::string text(v);
    std::free(v);
    return text;
#else
    const char* v = std::getenv(name);
    return v != nullptr ? std::string(v) : std::string();
#endif
}

void test_census_paks() {
    const std::string out = env_text("NEBULA_FLUID_OUT");
    if (out.empty()) {
        std::printf("census paks: NEBULA_FLUID_OUT unset, no disc paks to read\n");
        return;
    }
    std::ifstream census(out + "/census.tsv");
    check(census.good(), "census paks: census.tsv is there");
    std::string line;
    std::getline(census, line);   // the header
    struct alignas(16) Chunk {
        std::byte b[16];
    };
    std::uint32_t stages = 0, files = 0, refused = 0, wrong = 0, bodies_seen = 0, falls_seen = 0, media = 0;
    while (std::getline(census, line)) {
        std::vector<std::string> cells;
        std::stringstream row(line);
        for (std::string cell; std::getline(row, cell, '\t');) {
            cells.push_back(cell);
        }
        if (cells.size() < 19) {
            ++wrong;
            continue;
        }
        ++stages;
        const std::uint32_t bodies = static_cast<std::uint32_t>(std::stoul(cells[1]));
        const std::uint32_t falls = static_cast<std::uint32_t>(std::stoul(cells[13]));
        if (bodies == 0) {
            continue;   // a stage with no fluid has no pak
        }
        for (const bool mobile : {false, true}) {
            std::ifstream f(out + "/" + cells[0] + (mobile ? "/FluidMobile.nfld" : "/Fluid.nfld"), std::ios::binary | std::ios::ate);
            if (!f.good()) {
                ++wrong;
                std::printf("  (%s: no %s pak)\n", cells[0].c_str(), mobile ? "mobile" : "desktop");
                continue;
            }
            const std::size_t size = static_cast<std::size_t>(f.tellg());
            std::vector<Chunk> data(size / 16 + 1);
            f.seekg(0);
            f.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
            WaterStageData d;
            const PakError e = load_water_pak(std::span(reinterpret_cast<const std::byte*>(data.data()), size), d);
            ++files;
            if (e != PakError::None) {
                ++refused;
                std::printf("  (%s %s: refused, %s)\n", cells[0].c_str(), mobile ? "mobile" : "desktop", pak_error_name(e));
                continue;
            }
            const std::size_t depth = static_cast<std::size_t>(std::stoull(cells[mobile ? 18 : 17]));
            std::uint32_t fall_bodies = 0;
            bool any_water = false;
            for (const NfldBody& b : d.bodies()) {
                fall_bodies += (b.flags & kNfldBodyFall) != 0u ? 1u : 0u;
                any_water = any_water || (b.fluid_class == static_cast<std::uint32_t>(FluidClass::Water) && (b.flags & kNfldBodyFall) == 0u);
            }
            const RtWaterMedium m = rt_water_medium(d);
            const auto texels = rt_fall_texels(d);
            const bool ok = d.stage() == cells[0] && d.mobile() == mobile && d.bodies().size() == bodies && fall_bodies == falls &&
                            d.depth_bytes() == depth &&
                            texels.size() == kRtFallTexels * std::min<std::size_t>(falls, kRtFallsMost) &&
                            (m.values[0][1] > 0.0f) == any_water;
            if (!ok) {
                ++wrong;
                std::printf("  (%s %s: bodies %zu/%u, falls %u/%u, depth %zu/%zu)\n", cells[0].c_str(), mobile ? "mobile" : "desktop",
                            d.bodies().size(), bodies, fall_bodies, falls, d.depth_bytes(), depth);
            }
            if (!mobile) {
                bodies_seen += bodies;
                falls_seen += falls;
                media += any_water ? 1u : 0u;
            }
        }
    }
    check(stages > 0 && files > 0, "census paks: the census lists stages with paks");
    check(refused == 0, "census paks: every stage's desktop and mobile pak loads by the C++ reader");
    check(wrong == 0, "census paks: each pak's stage, tier, bodies, falls and depth bytes are the census's; the tracer's medium "
                      "and falls follow");
    std::printf("census paks: %u stages, %u paks loaded, %u bodies, %u falls, %u stages with a water medium\n", stages, files,
                bodies_seen, falls_seen, media);
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // what was found before a test that stops the program is still read
    test_t1_beach_bowl_rim();
    test_clipmap_rings();
    test_far_apron();
    test_t4_player_zone_cap();
    test_t15_ice_step_mask();
    test_t17_wave_clock();
    test_t18_r1_cut();
    test_fft();
    test_cube_sphere();
    test_ribbon();
    test_channel();
    test_o9_o10_plan();
    test_pak_golden();
    test_compute_plan();
    test_tlas_snap();
    test_ring_blas_slots();
    test_shader_guard();
    test_optics_twins();
    test_water_kinds();
    test_census_paks();
    test_gpu_stage();
    test_falls_slot();
    test_program_table();
    test_constant_layouts();
    test_stage_begun_in_parts();
    test_gpu_recording();
    test_fft_rows_layers();
    test_vk_async_chain();
    test_sea_headings();
    test_sea_layers();
    test_sea_wander();
    test_choppiness();
    test_water_light();
    test_far_light();
#if defined(GALAXY_WATER_RT_DEVICE_TESTS)
    test_rt_device();
    test_rt_scene();
    test_sea_waves();
    test_water_contacts();
    test_ring_water();
    test_clear_bodies();
    test_water_owner();
    test_water_start();
    test_bowl_rim();
    test_calm_swell();
    test_wave_shape();
    test_bend_folds();
    test_water_has_depth();
    test_still_pools();
#endif
    if (failures != 0) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("water: all passed\n");
    return 0;
}
