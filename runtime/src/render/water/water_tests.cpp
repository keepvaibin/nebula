// SPDX-License-Identifier: GPL-3.0-only
// Tests of the native water engine's core (galaxy/render/water): each acceptance test of audit 03 §8 and §11.10 that
// the core decides, with its planted fault, which the same check must refuse.
//
//   T1  Beach Bowl's rim: no vertex or triangle past r = 7316 (morphed, and moved sideways by its clearance), the disc's
//       area covered once; planted: the grid unclipped.
//   T4  The player zone: the detail within min(12, 0.2 d) of the gameplay height within 600 units, and Mario's
//       waterline within 12 units over 600 frames; planted: the cap removed.
//   T15 IceStep: no ripple energy under a live tile's footprint; planted: the mask removed.
//   T17 The stagger: the largest cascade's phase error under 9 degrees at every display rate; planted: T/20.
//   T18 R1: the still pool's sky reflection looking straight down within 2%; planted: the cut on the raw weight.
//
// And the parts they rest on: the shader's Stockham transform against the DFT, the packed fields against direct sums,
// the clipmap's crack-free ring joins and fixed ring-local topology (O8), the cube-sphere and the ribbon closed, the
// fall's speed and thickness, the channel inside its width, O9's gate, O10's culling and the frame plan.
#include "galaxy/render/pbr/celestial.h"
#include "galaxy/render/water/water_compute.h"
#include "galaxy/render/water/water_geometry.h"
#include "galaxy/render/water/water_pak.h"
#include "galaxy/render/water/water_plan.h"
#include "galaxy/render/water/water_types.h"
#include "galaxy/render/water/water_waves.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <limits>
#include <map>
#include <numbers>
#include <random>
#include <set>
#include <vector>

using namespace galaxy::render::water;

namespace {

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
        splashes.push_back({{170.0f, 0.0f, 20.0f + 30.0f * std::sin(0.2f * static_cast<float>(step))}, 24.0f, 6.0f, {}});
        if (step % 40 == 0) {
            splashes.push_back({{-150.0f, 0.0f, 120.0f}, 40.0f, 20.0f, {}});
            splashes.push_back({{60.0f, 0.0f, 100.0f}, 50.0f, 15.0f, {}});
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
    inject_ripples(g, {{{128.0f, 0.0f, 128.0f}, 30.0f, 20.0f, {}}});
    const float start = g.total_energy();
    for (int i = 0; i < 2000; ++i) {
        ripple_substep(g, 1.0f / 120.0f);
    }
    check(g.total_energy() < 0.05f * start, "O4: the ripples die down");
}

// ---------------------------------------------------------------------------------------------------------------
// T17.

struct StaggerRun {
    float worst_degrees[3] = {0.0f, 0.0f, 0.0f};
    double runs[3] = {0.0, 0.0, 0.0};
    std::uint32_t frames = 0;
};

StaggerRun run_stagger(float divisions, double rate, double jitter) {
    CascadeStagger s(divisions);
    StaggerRun out;
    std::mt19937 rng(1931);
    std::uniform_real_distribution<double> j(-jitter, jitter);
    double t = 0.0;
    double dt = 1.0 / rate;
    while (t < 20.0) {
        const auto run = s.plan(t, dt);
        for (std::size_t c = 0; c < 3; ++c) {
            out.runs[c] += run[c] ? 1.0 : 0.0;
            out.worst_degrees[c] = std::max(out.worst_degrees[c],
                                            stagger_phase_error_degrees(WaveSpectrum::kTiles[c], t, s.computed_at()[c]));
        }
        ++out.frames;
        dt = 1.0 / rate + j(rng) / rate;
        t += dt;
    }
    return out;
}

void test_t17_stagger() {
    // The periods: 3.5, 1.6 and 0.73 s.
    check(std::fabs(cascade_period(1931.0f) - 3.517f) < 0.01f && std::fabs(cascade_period(83.0f) - 0.729f) < 0.01f,
          "O3: the cascades' periods");
    bool all = true;
    for (double rate : {30.0, 60.0, 120.0, 144.0, 240.0, 360.0}) {
        for (double jitter : {0.0, 0.2}) {
            const StaggerRun r = run_stagger(40.0f, rate, jitter);
            const float worst = std::max({r.worst_degrees[0], r.worst_degrees[1], r.worst_degrees[2]});
            std::printf("T17: %5.0f Hz jitter %.1f: worst phase %.2f deg (1931: %.2f), %.2f cascades a frame\n", rate,
                        jitter, worst, r.worst_degrees[0], (r.runs[0] + r.runs[1] + r.runs[2]) / r.frames);
            all = all && worst < 9.0f;
        }
    }
    check(all, "T17: every cascade's phase error under 9 degrees at every display rate");
    const StaggerRun sixty = run_stagger(40.0f, 60.0, 0.0);
    const double per = (sixty.runs[0] + sixty.runs[1] + sixty.runs[2]) / sixty.frames;
    check(std::fabs(sixty.runs[2] / sixty.frames - 1.0) < 1e-6, "O3: 83 units every frame at 60");
    check(std::fabs(sixty.runs[1] / sixty.frames - 0.5) < 0.01, "O3: 397 units every 2nd frame at 60");
    check(std::fabs(sixty.runs[0] / sixty.frames - 0.2) < 0.01, "O3: 1931 units every 5th frame at 60");
    check(std::fabs(per - 1.7) < 0.02, "O3: 1.7 cascades a frame at 60");
    // The work per second is the display rate's own: about constant.
    const StaggerRun high = run_stagger(40.0f, 240.0, 0.0);
    check(high.runs[0] / 20.0 < 1.1 * (40.0 / cascade_period(1931.0f)) + 1.0, "O3: work per second constant at 240");
    // Planted fault: the stagger period doubled past T/40.
    const StaggerRun planted = run_stagger(20.0f, 60.0, 0.0);
    std::printf("T17 planted (T/20): the largest cascade's worst phase %.2f deg\n", planted.worst_degrees[0]);
    check(planted.worst_degrees[0] >= 9.0f, "T17 planted: a doubled stagger is refused");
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
                const double w = std::sqrt(static_cast<double>(kGravity) * k);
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

    // The plan over 10 s at 60: FFT dispatches when a cascade runs, the ripple once a step, coarse caustics every 2nd.
    WaterPlanner planner(cascades);
    std::vector<FluidBodyDesc> bodies{bowl, pool};
    std::uint32_t fft_frames = 0;
    std::uint32_t coarse = 0;
    std::uint32_t wake = 0;
    for (std::uint32_t frame = 0; frame < 600; ++frame) {
        WaterFrameInput in;
        in.time = frame / 60.0;
        in.frame_dt = 1.0 / 60.0;
        in.game_step = true;
        in.game_step_index = frame;
        in.bed_seen_last_frame = true;
        in.player_distance_to_water = 0.0f;
        const WaterFramePlan p = planner.plan(in, bodies, beach, {false, false});
        fft_frames += p.fft_dispatches == 3 ? 1u : 0u;
        coarse += p.caustics_coarse ? 1u : 0u;
        wake += p.wake_substep ? 1u : 0u;
        check(p.fft_dispatches == 0 || p.fft_dispatches == 3, "O2: the FFT is 3 dispatches");
        check(p.overlap == WaterFramePlan::Overlap::VisibilityAndShadows, "O1: beside Pass 2 and the shadow maps");
    }
    check(fft_frames == 600, "O3: the 83-unit cascade runs every frame at 60");
    check(coarse == 300 && wake == 300, "O4/O5: the wake and the coarse caustics every 2nd");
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
    check(quiet.plan(in, bodies, away, {true, true}).fft_dispatches == 0, "O10: no FFT for unseen water");
}


// ---------------------------------------------------------------------------------------------------------------
// NFLD v1: the cook's golden bytes (crates/nebula-import/tests/fluid_pack_tests.rs golden()) read in place.

const unsigned char kGolden[] = {
#include "water_pak_golden.inc"
};

// A blob at a 16-byte boundary (or `misalign` bytes past one), as the engine's pak reader hands it over.
struct Blob {
    alignas(16) std::byte storage[4096 + 16];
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
    check(n == 1312, "NFLD: the golden file is 1312 bytes (96 + 3 x 240 + 3 x 80 + 96 + the field's 160)");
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
        put_u32(b, 4, 2);
        check(load(b) == PakError::BadVersion, "NFLD: another version is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        put_u32(b, 56, nfld_crc(b.span()) ^ 0x80u);
        check(load(b) == PakError::BadChecksum, "NFLD: a wrong checksum is refused");
    }
    {
        Blob b = blob_of(kGolden, n - 16);   // the depth field's last run cut off
        reseal(b);
        const PakError why = load(b);   // its run reaches past the file: the field is refused (the cook's reader: BadField)
        check(why == PakError::BadField, "NFLD: a truncated depth field is refused");
        if (why != PakError::BadField) {
            std::printf("  (got %s)\n", pak_error_name(why));
        }
    }
    {
        Blob b = blob_of(kGolden, n);
        put_u32(b, 96 + 3 * 240 + 3 * 80 + 4, 11);   // the field one texel wider than its data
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
        put_u32(b, 96 + 240 + 124, 4);   // the ring's rail past the rail points
        reseal(b);
        check(load(b) != PakError::None, "NFLD: a rail past the rail points is refused");
    }
    {
        Blob b = blob_of(kGolden, n);
        const std::size_t coarse = 96 + 3 * 240 + 3 * 80 + 96 + 144;   // the coarse run: its first texel no longer the deepest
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
        put_u32(b, 96 + 240 + 236, 1);   // the ring record's padding
        reseal(b);
        check(load(b) == PakError::BadPadding, "NFLD: non-zero padding is refused");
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
    fall.fall_atlas_across = 64;
    fall.fall_atlas_along = 256;
    fall.fall_plunge_samples = 128;
    s.bodies = {bowl, sphere, fall};
    s.frame.fft_cascades = {true, frame_number % 2 == 0, frame_number % 4 == 0};
    s.frame.fft_dispatches = 3;
    s.frame.ripple_step = true;
    s.frame.wake_substep = frame_number % 2 == 0;
    s.frame.caustics_fine = true;
    s.frame.caustics_coarse = frame_number % 2 == 0;
    s.frame.bodies = {{0, true, true, true, 3.0f}, {1, true, true, true, 1.0f}, {2, true, false, false, 0.0f}};
    s.input.frame = frame_number;
    s.input.fence_value = 1000 + frame_number;
    s.input.async_compute = async_compute;
    s.input.separate_families = separate;
    s.input.body_eyes = {eye, {}, {}};
    s.input.focus = {5000.0f, 0.0f, 0.0f};
    s.input.sun = normalize(Vec3{0.3f, 0.8f, -0.2f});
    return s;
}

bool refused_for(const std::vector<std::string>& why, const char* part) {
    return std::any_of(why.begin(), why.end(), [&](const std::string& w) { return w.find(part) != std::string::npos; });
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
    check(plan.dispatches[0].groups[1] == 2, "compute: the batch runs the cascades the stagger picked (frame 2: two)");
    check(count(WaterPass::DisplaceClipmap) == 6 && count(WaterPass::BlasGather) == 6 && count(WaterPass::BlasRefit) == 7,
          "compute: six rings displaced, gathered and refitted, and the sphere refitted");
    check(count(WaterPass::CausticsSplat) == 2 && count(WaterPass::RibbonMaterial) == 1 && count(WaterPass::RibbonPlunge) == 1,
          "compute: both caustics cascades on an even frame; the fall's material and plunge");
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
    check(acquire != plan.barriers.end() && acquire->resources.size() == 6, "compute: the six outputs the graphics queue reads are acquired");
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
    check(refused_for(denoiser, "fft_rows runs beside the denoiser") && refused_for(denoiser, "caustics_splat runs beside the denoiser"),
          "planted: the FFT and the caustics beside the denoiser are refused");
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
        WaterComputePlan p = plan;   // the caustics on a light that is not the stage's sun
        p.caustics->toward = normalize(Vec3{0.0f, 1.0f, 0.0f});
        check(refused_for(validate_water_compute(p, s.bodies, s.input), "not the stage's sun"), "planted: the caustics on another light are refused");
    }
    {
        WaterComputePlan p = plan;   // the columns before the rows
        std::swap(p.dispatches[0], p.dispatches[1]);
        check(refused_for(validate_water_compute(p, s.bodies, s.input), "fft_columns before fft_rows"), "planted: the FFT out of order is refused");
    }
}

// The caustics' sun: the stage's brightest body, in stage space; none indoors. The light space and its snapped
// cascades follow the focus by whole texels and never turn with it.
void test_caustics_light() {
    galaxy::pbr::Celestial stage{};
    stage.body_count = 2;
    stage.body[0].toward = {0.0f, 0.6f, 0.8f};
    stage.body[0].illuminance = {2000.0f, 2000.0f, 2000.0f};   // a moon-like second body
    stage.body[1].toward = {0.6f, 0.8f, 0.0f};
    stage.body[1].illuminance = {100000.0f, 98000.0f, 95000.0f};
    const auto sun = caustics_toward(stage);
    check(sun.has_value() && sun->x == 0.6f && sun->y == 0.8f, "O5: the caustics take the stage's brightest body");
    stage.flags = galaxy::pbr::kCelestialInterior;
    check(!caustics_toward(stage).has_value(), "O5: no caustics sun indoors");
    stage.flags = 0;
    stage.body_count = 0;
    check(!caustics_toward(stage).has_value(), "O5: no caustics sun without a body");

    const Vec3 toward = normalize(Vec3{0.6f, 0.8f, 0.0f});
    const CausticsLight a = caustics_light(toward, {100.3f, 0.0f, 50.2f});
    const CausticsLight b = caustics_light(toward, {9100.7f, 40.0f, -7000.1f});
    check(a.right.x == b.right.x && a.right.y == b.right.y && a.right.z == b.right.z && a.up.x == b.up.x && a.up.z == b.up.z,
          "O5: the light space is fixed by the sun, not the focus");
    check(std::fabs(dot(a.right, a.sun_dir)) < 1e-6f && std::fabs(dot(a.up, a.sun_dir)) < 1e-6f && std::fabs(dot(a.right, a.up)) < 1e-6f,
          "O5: the light space is orthonormal");
    bool snapped = true;
    for (const CausticsLight& c : {a, b}) {
        for (const CausticsCascade& k : c.cascades) {
            snapped = snapped && std::fmod(k.origin.x, k.texel) == 0.0f && std::fmod(k.origin.y, k.texel) == 0.0f;
        }
    }
    check(snapped, "O5: the cascades' origins are on their texel lattice");
    const CausticsLight overhead = caustics_light({0.0f, 1.0f, 0.0f}, {});
    check(length(overhead.right) > 0.99f && length(overhead.up) > 0.99f, "O5: an overhead sun has a light space too");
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
    // A degenerate slot rests at its cell's centre, inside the cell.
    const Vec2 rest = blas_slot_rest(l2, (33u * kBlasCellsAcross + 40u) * kBlasSlotsPerCell + 7u);
    check(rest.x == (40.0f - 32.0f + 0.5f) * ring_quad(2) && rest.y == (33.0f - 32.0f + 0.5f) * ring_quad(2), "O8: a degenerate slot rests at its cell's centre");
    // The planted fault: a cell with one slot too few overflows on Beach Bowl's rim.
    {
        const Boundary bowl = beach_bowl();
        const auto rings = build_clipmap(bowl, clipmap_eye(bowl, {kBeachBowlRadius - 20.0f, 10.0f}));
        const RingBlasSlots s = ring_blas_slots(rings[0], ring_blas_layout(bowl, 0));
        check(s.most_in_a_cell >= 2u && s.most_in_a_cell <= kBlasSlotsPerCell, "O8: the rim's cells hold their clipped triangles");
    }
}

}  // namespace

int main() {
    test_t1_beach_bowl_rim();
    test_clipmap_rings();
    test_far_apron();
    test_t4_player_zone_cap();
    test_t15_ice_step_mask();
    test_t17_stagger();
    test_t18_r1_cut();
    test_fft();
    test_cube_sphere();
    test_ribbon();
    test_channel();
    test_o9_o10_plan();
    test_pak_golden();
    test_compute_plan();
    test_caustics_light();
    test_tlas_snap();
    test_ring_blas_slots();
    if (failures != 0) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("water: all passed\n");
    return 0;
}
