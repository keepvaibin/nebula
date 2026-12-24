// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The water surfaces' geometry (water_geometry.h; audit 03 §5.2, §5.5, §6.1, O8).
//
// The clip is analytic: a grid triangle is clipped polygon-wise against the disc (its crossings solved on the circle
// and the arc between an exit and the next entry followed within the arc tolerance), then the box's four half-planes,
// then the shoreline, the zero of the water depth taken linearly along each edge. The disc and box pieces are convex,
// so the region inside them is convex and fans; the shoreline clip of a triangle by a linear function leaves a
// triangle or a convex quad. A crossing is computed from its edge in one canonical direction, so the two triangles of
// an edge make the same vertex, and vertices are welded by their exact position.
#include "galaxy/render/water/water_geometry.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numbers>
#include <span>
#include <unordered_map>
#include <utility>

namespace galaxy::render::water {
namespace {

struct P2 {
    double x = 0.0;
    double y = 0.0;
};
P2 operator+(P2 a, P2 b) { return {a.x + b.x, a.y + b.y}; }
P2 operator-(P2 a, P2 b) { return {a.x - b.x, a.y - b.y}; }
P2 operator*(P2 a, double s) { return {a.x * s, a.y * s}; }
double dot2(P2 a, P2 b) { return a.x * b.x + a.y * b.y; }
double cross2(P2 a, P2 b) { return a.x * b.y - a.y * b.x; }
bool lex_less(P2 a, P2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); }

// A polygon corner: its position, whether a clip made it, and its role in the disc clip.
struct Corner {
    P2 p;
    bool made = false;
    std::int8_t disc_event = 0;  // +1 entry into the disc, -1 exit from it, 0 none
};
using Polygon = std::vector<Corner>;

// Snaps a point onto the circle (its exact distance R from the centre).
P2 onto_circle(P2 q, P2 c, double r) {
    const P2 d = q - c;
    const double l = std::sqrt(dot2(d, d));
    if (l == 0.0) {
        return {c.x + r, c.y};
    }
    return c + d * (r / l);
}

// The roots t in (0, 1) where the segment a -> b crosses the circle, computed from the edge's canonical direction.
std::vector<double> circle_roots(P2 a, P2 b, P2 c, double r) {
    const bool flip = lex_less(b, a);
    const P2 p = flip ? b : a;
    const P2 q = flip ? a : b;
    const P2 d = q - p;
    const P2 m = p - c;
    const double qa = dot2(d, d);
    const double qb = 2.0 * dot2(m, d);
    const double qc = dot2(m, m) - r * r;
    std::vector<double> roots;
    if (qa == 0.0) {
        return roots;
    }
    const double disc = qb * qb - 4.0 * qa * qc;
    if (disc <= 0.0) {
        return roots;  // tangent or no crossing: no area is cut
    }
    const double s = std::sqrt(disc);
    // The numerically stable pair.
    const double q0 = -0.5 * (qb + (qb >= 0.0 ? s : -s));
    double t0 = q0 / qa;
    double t1 = q0 != 0.0 ? qc / q0 : t0;
    if (t0 > t1) {
        std::swap(t0, t1);
    }
    for (double t : {t0, t1}) {
        if (t > 0.0 && t < 1.0) {
            roots.push_back(flip ? 1.0 - t : t);
        }
    }
    std::sort(roots.begin(), roots.end());
    return roots;
}

// The point at t of the edge, from its canonical direction.
P2 edge_point(P2 a, P2 b, double t) {
    if (lex_less(b, a)) {
        return b + (a - b) * (1.0 - t);
    }
    return a + (b - a) * t;
}

bool point_in_polygon_convex(const Polygon& poly, P2 p) {
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const P2 a = poly[i].p;
        const P2 b = poly[(i + 1) % poly.size()].p;
        if (cross2(b - a, p - a) < 0.0) {
            return false;
        }
    }
    return poly.size() >= 3;
}

// The arc points strictly between two points on the circle, counter-clockwise, sagitta within the tolerance.
void append_arc(Polygon& out, P2 from, P2 to, P2 c, double r, double tolerance) {
    double a0 = std::atan2(from.y - c.y, from.x - c.x);
    double a1 = std::atan2(to.y - c.y, to.x - c.x);
    double sweep = a1 - a0;
    while (sweep <= 0.0) {
        sweep += 2.0 * std::numbers::pi;
    }
    while (sweep > 2.0 * std::numbers::pi) {
        sweep -= 2.0 * std::numbers::pi;
    }
    const double ratio = std::clamp(1.0 - tolerance / r, -1.0, 1.0);
    const double step = std::max(2.0 * std::acos(ratio), 1e-6);
    const int n = static_cast<int>(std::ceil(sweep / step));
    for (int i = 1; i < n; ++i) {
        const double a = a0 + sweep * static_cast<double>(i) / static_cast<double>(n);
        out.push_back({{c.x + r * std::cos(a), c.y + r * std::sin(a)}, true, 0});
    }
}

// The polygon (counter-clockwise, convex) clipped to the disc.
Polygon clip_disc(const Polygon& poly, P2 c, double r, double tolerance) {
    if (poly.size() < 3) {
        return {};
    }
    const auto inside = [&](P2 p) { return dot2(p - c, p - c) <= r * r; };
    Polygon events;
    bool any_inside = false;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Corner& a = poly[i];
        const Corner& b = poly[(i + 1) % poly.size()];
        const bool ia = inside(a.p);
        if (ia) {
            events.push_back(a);
            any_inside = true;
        }
        bool state = ia;
        for (double t : circle_roots(a.p, b.p, c, r)) {
            const P2 q = onto_circle(edge_point(a.p, b.p, t), c, r);
            state = !state;
            events.push_back({q, true, static_cast<std::int8_t>(state ? 1 : -1)});
        }
    }
    if (events.empty()) {
        // No corner inside and no crossing: the disc is inside the polygon whole, or apart from it.
        if (!point_in_polygon_convex(poly, c)) {
            return {};
        }
        Polygon circle;
        const P2 start{c.x + r, c.y};
        circle.push_back({start, true, 0});
        append_arc(circle, start, start, c, r, tolerance);
        return circle;
    }
    if (!any_inside && events.size() < 2) {
        return {};
    }
    // Follow the arc from each exit to the next entry.
    Polygon out;
    for (std::size_t i = 0; i < events.size(); ++i) {
        out.push_back(events[i]);
        const Corner& next = events[(i + 1) % events.size()];
        if (events[i].disc_event == -1 && next.disc_event == 1) {
            append_arc(out, events[i].p, next.p, c, r, tolerance);
        }
    }
    return out;
}

// The polygon clipped to a half-plane n . p <= d (exact; crossings from the canonical edge).
Polygon clip_half_plane(const Polygon& poly, P2 n, double d) {
    Polygon out;
    if (poly.size() < 3) {
        return out;
    }
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Corner& a = poly[i];
        const Corner& b = poly[(i + 1) % poly.size()];
        const double fa = dot2(n, a.p) - d;
        const double fb = dot2(n, b.p) - d;
        if (fa <= 0.0) {
            out.push_back({a.p, a.made, 0});
        }
        if ((fa < 0.0 && fb > 0.0) || (fa > 0.0 && fb < 0.0)) {
            // Solve on the canonical edge so both triangles of the edge make the same point.
            const bool flip = lex_less(b.p, a.p);
            const P2 p = flip ? b.p : a.p;
            const P2 q = flip ? a.p : b.p;
            const double fp = dot2(n, p) - d;
            const double fq = dot2(n, q) - d;
            P2 x = p + (q - p) * (fp / (fp - fq));
            // On the line exactly (the box's wall is axis-aligned in the frame plane).
            if (n.x != 0.0 && n.y == 0.0) {
                x.x = d / n.x;
            } else if (n.y != 0.0 && n.x == 0.0) {
                x.y = d / n.y;
            }
            out.push_back({x, true, 0});
        }
    }
    return out;
}

// A triangle clipped where the field is <= 0 (the shoreline: the minimum depth minus the water depth). Each crossing
// is found on the field itself along its edge (bisection on the canonical direction, to 1e-6 of the edge), and the
// wet end of the last bracket is kept, so every vertex the clip makes lies in the water.
struct ShoreCut {
    std::array<Corner, 4> corners;
    std::size_t count = 0;
    void push_back(const Corner& c) { corners[count++] = c; }
    operator std::span<const Corner>() const noexcept { return {corners.data(), count}; }
};
template <typename Field>
ShoreCut clip_shore(const std::array<Corner, 3>& tri, const double (&f)[3], const Field& field) {
    ShoreCut out;
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3;
        const double fa = f[i];
        const double fb = f[j];
        if (fa <= 0.0) {
            out.push_back({tri[static_cast<std::size_t>(i)].p, tri[static_cast<std::size_t>(i)].made, 0});
        }
        if ((fa <= 0.0) != (fb <= 0.0)) {
            const bool flip = lex_less(tri[static_cast<std::size_t>(j)].p, tri[static_cast<std::size_t>(i)].p);
            const P2 p = flip ? tri[static_cast<std::size_t>(j)].p : tri[static_cast<std::size_t>(i)].p;
            const P2 q = flip ? tri[static_cast<std::size_t>(i)].p : tri[static_cast<std::size_t>(j)].p;
            const bool p_wet = (flip ? fb : fa) <= 0.0;
            double wet = p_wet ? 0.0 : 1.0;
            double dry = p_wet ? 1.0 : 0.0;
            for (int k = 0; k < 40 && std::fabs(dry - wet) > 1e-6; ++k) {
                const double mid = 0.5 * (wet + dry);
                if (field(p + (q - p) * mid) <= 0.0) {
                    wet = mid;
                } else {
                    dry = mid;
                }
            }
            out.push_back({p + (q - p) * wet, true, 0});
        }
    }
    return out;
}

std::uint64_t key_of(float x, float y) {
    std::uint32_t bx = 0;
    std::uint32_t by = 0;
    std::memcpy(&bx, &x, 4);
    std::memcpy(&by, &y, 4);
    return (static_cast<std::uint64_t>(bx) << 32) | by;
}

// The boundary's bounds in the frame plane (for the far apron).
bool boundary_bounds(const Boundary& b, P2& lo, P2& hi) {
    bool any = false;
    lo = {std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
    hi = {-std::numeric_limits<double>::max(), -std::numeric_limits<double>::max()};
    const auto take = [&](P2 l, P2 h) {
        if (!any) {
            lo = l;
            hi = h;
            any = true;
            return;
        }
        // The region is the intersection: bounds shrink.
        lo = {std::max(lo.x, l.x), std::max(lo.y, l.y)};
        hi = {std::min(hi.x, h.x), std::min(hi.y, h.y)};
    };
    if (b.has_disc) {
        take({b.disc_centre.x - b.disc_radius, b.disc_centre.y - b.disc_radius},
             {b.disc_centre.x + b.disc_radius, b.disc_centre.y + b.disc_radius});
    }
    if (b.has_box) {
        take({b.box_min.x, b.box_min.y}, {b.box_max.x, b.box_max.y});
    }
    if (b.shore != nullptr) {
        const DepthField& f = *b.shore;
        take({f.origin.x, f.origin.y}, {f.origin.x + f.texel * static_cast<float>(f.width),
                                        f.origin.y + f.texel * static_cast<float>(f.height)});
    }
    return any;
}

float shore_max_slope(const DepthField& f) {
    // The bilinear interpolant's steepest slope is bounded by the largest neighbour difference / texel.
    float most = 0.0f;
    const auto depth = [&](std::uint32_t x, std::uint32_t y) {
        const std::uint16_t v = f.fine[static_cast<std::size_t>(y) * f.width + x];
        return v == DepthField::kDeep ? 4000.0f : static_cast<float>(v) * DepthField::kQuarter;
    };
    for (std::uint32_t y = 0; y < f.height; ++y) {
        for (std::uint32_t x = 0; x < f.width; ++x) {
            if (x + 1 < f.width) {
                most = std::max(most, std::fabs(depth(x + 1, y) - depth(x, y)));
            }
            if (y + 1 < f.height) {
                most = std::max(most, std::fabs(depth(x, y + 1) - depth(x, y)));
            }
        }
    }
    return std::max(most * std::numbers::sqrt2_v<float> / f.texel, 1e-3f);
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The boundary.

Boundary Boundary::of_body(const FluidBodyDesc& body) {
    Boundary b;
    switch (body.kind) {
    case FluidBodyKind::Bowl:
    case FluidBodyKind::AreaCylinder:
    case FluidBodyKind::AreaSphere:
    case FluidBodyKind::Sphere:
    case FluidBodyKind::Globe:
        b.has_disc = true;
        b.disc_radius = body.size.x;
        break;
    case FluidBodyKind::AreaBox:
        b.has_box = true;
        b.box_min = {-body.size.x, -body.size.z};
        b.box_max = {body.size.x, body.size.z};
        break;
    case FluidBodyKind::Pool:
    case FluidBodyKind::River:
    case FluidBodyKind::Tunnel:
    case FluidBodyKind::Fall:
        b.has_box = true;
        b.box_min = {-body.size.x, -body.size.z};
        b.box_max = {body.size.x, body.size.z};
        break;
    case FluidBodyKind::Ring:
    case FluidBodyKind::Road:
        break;  // the channel is swept to its width (build_channel), not clipped
    }
    // A sea its game's swell moves runs up the shore and back: its surface lies over the whole body, as the game draws it, and the
    // land that stands out of it hides the rest. Ended at the still level's shoreline, a raised swell stood over the beach as a
    // ledge, its edge in the air. Water that keeps its level ends where its bed comes out of it.
    b.shore = body.base_amplitude > 0.0f ? nullptr : body.depth;
    b.prepare();
    return b;
}

void Boundary::prepare() {
    shore_slope = shore != nullptr ? shore_max_slope(*shore) : 0.0f;
}

float depth_at(const DepthField& field, Vec2 p) noexcept {
    if (field.width == 0 || field.height == 0) {
        return kNoBedDepth;
    }
    const float fx = (p.x - field.origin.x) / field.texel - 0.5f;
    const float fy = (p.y - field.origin.y) / field.texel - 0.5f;
    if (fx < -0.5f || fy < -0.5f || fx > static_cast<float>(field.width) - 0.5f ||
        fy > static_cast<float>(field.height) - 0.5f) {
        return kNoBedDepth;
    }
    // (The floor by hand: a net asks 30,000 of these, and std::floor is a call. From -0.5 on, only -0 to -0.5 round up.)
    const auto below = [](float f) {
        const int whole = static_cast<int>(f);
        return f < static_cast<float>(whole) ? whole - 1 : whole;
    };
    const int x0 = below(fx);
    const int y0 = below(fy);
    const std::size_t left = static_cast<std::size_t>(std::max(x0, 0));
    const std::size_t right = static_cast<std::size_t>(std::min(x0 + 1, static_cast<int>(field.width) - 1));
    const std::uint16_t* const near_row = field.fine.data() + static_cast<std::size_t>(std::max(y0, 0)) * field.width;
    const std::uint16_t* const far_row = field.fine.data() + static_cast<std::size_t>(std::min(y0 + 1, static_cast<int>(field.height) - 1)) * field.width;
    const auto depth = [](std::uint16_t v) { return v == DepthField::kDeep ? 4000.0f : static_cast<float>(v) * DepthField::kQuarter; };
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const float a = depth(near_row[left]) + (depth(near_row[right]) - depth(near_row[left])) * tx;
    const float c = depth(far_row[left]) + (depth(far_row[right]) - depth(far_row[left])) * tx;
    return a + (c - a) * ty;
}

float Boundary::disc_value(Vec2 p) const noexcept {
    return has_disc ? length(p - disc_centre) - disc_radius : -std::numeric_limits<float>::max();
}

float Boundary::box_value(Vec2 p) const noexcept {
    if (!has_box) {
        return -std::numeric_limits<float>::max();
    }
    return std::max(std::max(box_min.x - p.x, p.x - box_max.x), std::max(box_min.y - p.y, p.y - box_max.y));
}

float Boundary::shore_value(Vec2 p) const noexcept {
    if (shore == nullptr) {
        return -std::numeric_limits<float>::max();
    }
    const float d = depth_at(*shore, p);
    return d >= kNoBedDepth ? -std::numeric_limits<float>::max() : kShoreMinDepth - (d + shore_level);
}

bool Boundary::inside(Vec2 p, float tolerance) const noexcept {
    return disc_value(p) <= tolerance && box_value(p) <= tolerance && shore_value(p) <= tolerance;
}

float Boundary::clearance(Vec2 p) const noexcept {
    float c = std::numeric_limits<float>::max();
    if (has_disc) {
        c = std::min(c, std::max(0.0f, -disc_value(p)));
    }
    if (has_box) {
        c = std::min(c, std::max(0.0f, -box_value(p)));
    }
    if (shore != nullptr) {
        const float d = depth_at(*shore, p);
        if (d < kNoBedDepth) {
            const float slope = shore_slope > 0.0f ? shore_slope : shore_max_slope(*shore);
            c = std::min(c, std::max(0.0f, d + shore_level - kShoreMinDepth) / slope);
        }
    }
    return c;
}

// ---------------------------------------------------------------------------------------------------------------
// The clipmap.

Vec2 ring_centre(std::uint32_t ring, Vec2 eye) noexcept {
    const float cell = 2.0f * ring_quad(ring);
    return {std::floor(eye.x / cell) * cell, std::floor(eye.y / cell) * cell};
}

Vec2 net_eye(Vec2 built, Vec2 eye) noexcept {
    const Vec2 low = ring_centre(0u, built);
    constexpr float kMost = 2.0f * kClipmapInnerQuad - 0.02f;  // short of the far side, which is the next cell's
    const Vec2 now = ring_centre(0u, eye);
    return now.x == low.x && now.y == low.y ? eye : Vec2{std::clamp(eye.x, low.x, low.x + kMost), std::clamp(eye.y, low.y, low.y + kMost)};
}

namespace {

// The vertices by their place: an open table, half full at the most. (A std::unordered_map allocates for each vertex, half of a
// ring's time.)
struct VertexTable {
    static constexpr std::uint32_t kNone = ~0u;
    struct Slot {
        std::uint64_t key = 0;
        std::uint32_t index = kNone;
    };
    std::vector<Slot> slots = std::vector<Slot>(std::size_t{1} << 10);
    std::size_t used = 0;

    // The slot of `key`: its own, or the empty one it would take.
    Slot& at(std::uint64_t key) {
        const std::uint64_t mask = slots.size() - 1;
        // The product's top bits: a grid point's floats end in zeros, which leave the lower ones the same for a whole row.
        std::uint64_t i = (key * 0x9E3779B97F4A7C15ull) >> std::countl_zero(mask);
        while (slots[i].index != kNone && slots[i].key != key) {
            i = (i + 1) & mask;
        }
        return slots[i];
    }
    void put(Slot& slot, std::uint64_t key, std::uint32_t index) {
        slot = {key, index};
        if (++used * 2 <= slots.size()) {
            return;
        }
        std::vector<Slot> old(slots.size() * 2);
        old.swap(slots);
        for (const Slot& s : old) {
            if (s.index != kNone) {
                at(s.key) = s;
            }
        }
    }
};

// A ring's own grid of quads, and where its points lie: what a triangle of it asks, asked once a point (six triangles meet in one).
struct RingGrid {
    static constexpr int kHalf = static_cast<int>(kClipmapQuads / 2);
    static constexpr std::size_t kAcross = kClipmapQuads + 1u;
    // Inside the disc and the box; of those, in the water; past one side or another of the walls' bounds.
    enum : std::uint8_t { kInWalls = 1u, kWet = 2u, kLeft = 4u, kRight = 8u, kUnder = 16u, kOver = 32u, kPast = kLeft | kRight | kUnder | kOver };
    std::array<std::uint32_t, kAcross * kAcross> index{};  // the point's vertex, one up; 0: none yet
    std::array<float, kAcross * kAcross> shore{};           // Boundary::shore_value, where inside the walls
    std::array<std::uint8_t, kAcross * kAcross> state{};

    [[nodiscard]] static std::size_t at(int ix, int iy) noexcept {
        return static_cast<std::size_t>(iy + kHalf) * kAcross + static_cast<std::size_t>(ix + kHalf);
    }
    // The point a ring-local place is, or null: a point's place is its number times the quad, exactly.
    [[nodiscard]] static bool find(Vec2 local, float quad, std::size_t& point) noexcept {
        constexpr float kReach = static_cast<float>(kHalf);
        const float jx = local.x / quad, jy = local.y / quad;
        if (!(jx >= -kReach && jx <= kReach && jy >= -kReach && jy <= kReach)) {
            return false;
        }
        const int ix = static_cast<int>(jx), iy = static_cast<int>(jy);
        if (static_cast<float>(ix) * quad != local.x || static_cast<float>(iy) * quad != local.y) {
            return false;
        }
        point = at(ix, iy);
        return true;
    }
};

struct RingBuilder {
    const Boundary& boundary;
    bool clip;
    std::uint32_t ring;
    float quad;
    Vec2 centre;
    std::vector<ClipVertex> vertices;
    std::vector<std::uint32_t> indices;
    VertexTable welded;                 // those off the ring's own grid
    std::vector<std::uint8_t> touched;  // per vertex: in a clipped triangle
    // The arc's sagitta for this ring's (or apron square's) triangles: the boundary's (ring 0's) times the quad over
    // ring 0's, so the error is a like share of each ring's distance from the eye, a like fraction of a pixel on screen.
    double arc_tolerance = 0.0;
    RingGrid grid;
    std::vector<std::uint32_t> ids{};  // emit_polygon's own

    // Every point of the grid against the walls (`lo` to `hi`: their bounds) and the bed.
    void place_grid(P2 lo, P2 hi) {
        for (int iy = -RingGrid::kHalf; iy <= RingGrid::kHalf; ++iy) {
            for (int ix = -RingGrid::kHalf; ix <= RingGrid::kHalf; ++ix) {
                const std::size_t k = RingGrid::at(ix, iy);
                const P2 p{static_cast<double>(static_cast<float>(ix) * quad) + centre.x, static_cast<double>(static_cast<float>(iy) * quad) + centre.y};
                if (!clip) {
                    grid.state[k] = RingGrid::kInWalls | RingGrid::kWet;
                } else if (in_walls(p)) {
                    grid.shore[k] = boundary.shore != nullptr ? boundary.shore_value({static_cast<float>(p.x), static_cast<float>(p.y)}) : 0.0f;
                    grid.state[k] = grid.shore[k] <= 0.0f ? RingGrid::kInWalls | RingGrid::kWet : RingGrid::kInWalls;
                } else {
                    grid.state[k] = static_cast<std::uint8_t>((p.x < lo.x ? RingGrid::kLeft : p.x > hi.x ? RingGrid::kRight : 0u) |
                                                              (p.y < lo.y ? RingGrid::kUnder : p.y > hi.y ? RingGrid::kOver : 0u));
                }
            }
        }
    }

    // A triangle of the grid, its corners' points: most lie whole in the water, on dry land or past a wall.
    void grid_triangle(const P2 (&p)[3], const std::size_t (&points)[3], const std::uint32_t flags[3]) {
        const std::uint8_t all = grid.state[points[0]] & grid.state[points[1]] & grid.state[points[2]];
        if ((all & RingGrid::kWet) != 0u) {
            for (int k = 0; k < 3; ++k) {
                indices.push_back(vertex_at(points[k], {static_cast<float>(p[k].x), static_cast<float>(p[k].y)}, flags[k]));
            }
        } else if ((all & RingGrid::kInWalls) != 0u) {
            const P2 off{centre.x, centre.y};
            shore_triangle({{{p[0] + off}, {p[1] + off}, {p[2] + off}}},
                           {static_cast<double>(grid.shore[points[0]]), static_cast<double>(grid.shore[points[1]]), static_cast<double>(grid.shore[points[2]])},
                           flags, false, p);
        } else if ((all & RingGrid::kPast) == 0u) {
            triangle(p[0], p[1], p[2], flags);
        }
    }

    std::uint32_t vertex_at(std::size_t point, Vec2 local, std::uint32_t flags) {
        std::uint32_t& index = grid.index[point];
        if (index != 0u) {
            vertices[index - 1u].flags |= flags;
            return index - 1u;
        }
        vertices.push_back({local, local, 0.0f, flags});
        touched.push_back(0);
        index = static_cast<std::uint32_t>(vertices.size());
        return index - 1u;
    }

    std::uint32_t vertex(P2 local_d, bool made, std::uint32_t flags_in) {
        const Vec2 local{static_cast<float>(local_d.x), static_cast<float>(local_d.y)};
        if (std::size_t point = 0; RingGrid::find(local, quad, point)) {
            return vertex_at(point, local, flags_in | (made ? ClipVertex::kOnBoundary : 0u));
        }
        const std::uint64_t k = key_of(local.x, local.y);
        VertexTable::Slot& slot = welded.at(k);
        if (slot.index != VertexTable::kNone) {
            ClipVertex& v = vertices[slot.index];
            if (made) {
                v.flags |= ClipVertex::kOnBoundary;
            }
            v.flags |= flags_in;
            return slot.index;
        }
        ClipVertex v;
        v.local = local;
        v.morph_target = local;
        v.flags = flags_in | (made ? ClipVertex::kOnBoundary : 0u);
        const auto index = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back(v);
        touched.push_back(0);
        welded.put(slot, k, index);
        return index;
    }

    // The region test in ring-local coordinates (the boundary is in frame-plane coordinates).
    Vec2 world(Vec2 local) const { return {local.x + centre.x, local.y + centre.y}; }

    void emit_polygon(std::span<const Corner> poly, const std::uint32_t grid_flags[3], bool was_clipped,
                      const P2 grid_local[3]) {
        if (poly.size() < 3) {
            return;
        }
        ids.clear();
        for (const Corner& c : poly) {
            std::uint32_t flags = 0;
            if (!c.made) {
                for (int g = 0; g < 3; ++g) {
                    if (grid_local[g].x == c.p.x - centre.x && grid_local[g].y == c.p.y - centre.y) {
                        flags = grid_flags[g];
                    }
                }
            }
            ids.push_back(vertex({c.p.x - centre.x, c.p.y - centre.y}, c.made, flags));
        }
        for (std::size_t i = 1; i + 1 < ids.size(); ++i) {
            const Vec2 a = vertices[ids[0]].local;
            const Vec2 b = vertices[ids[i]].local;
            const Vec2 c = vertices[ids[i + 1]].local;
            const float area = cross(b - a, c - a);
            if (!(area > 0.0f)) {
                continue;  // a zero-area sliver of collinear clip points
            }
            indices.push_back(ids[0]);
            indices.push_back(ids[i]);
            indices.push_back(ids[i + 1]);
            if (was_clipped) {
                touched[ids[0]] = touched[ids[i]] = touched[ids[i + 1]] = 1;
            }
        }
    }

    bool in_walls(P2 k) const {
        if (boundary.has_disc) {
            const P2 d = k - P2{boundary.disc_centre.x, boundary.disc_centre.y};
            const double r = boundary.disc_radius;
            if (!(dot2(d, d) <= r * r)) {
                return false;
            }
        }
        return !boundary.has_box || (k.x >= boundary.box_min.x && k.x <= boundary.box_max.x && k.y >= boundary.box_min.y && k.y <= boundary.box_max.y);
    }

    // Whether a triangle (frame-plane coordinates) lies inside every wall and in the water, so the clip would leave it as it is.
    bool whole(const P2 (&p)[3]) const {
        if (!clip) {
            return true;
        }
        if (!in_walls(p[0]) || !in_walls(p[1]) || !in_walls(p[2])) {
            return false;
        }
        for (const P2& k : p) {
            if (boundary.shore != nullptr && !(boundary.shore_value({static_cast<float>(k.x), static_cast<float>(k.y)}) <= 0.0f)) {
                return false;
            }
        }
        return true;
    }

    // Whether a triangle lies past one wall of a box: the clip would leave nothing of it.
    bool past_a_wall(const P2 (&p)[3]) const {
        if (!clip || !boundary.has_box || boundary.has_disc) {
            return false;
        }
        const auto all = [&](auto past) { return past(p[0]) && past(p[1]) && past(p[2]); };
        return all([&](P2 k) { return k.x < boundary.box_min.x; }) || all([&](P2 k) { return k.x > boundary.box_max.x; }) ||
               all([&](P2 k) { return k.y < boundary.box_min.y; }) || all([&](P2 k) { return k.y > boundary.box_max.y; });
    }

    void triangle(P2 a, P2 b, P2 c, const std::uint32_t flags[3]) {
        // In frame-plane coordinates for the clip.
        const P2 off{centre.x, centre.y};
        const P2 grid_local[3] = {a, b, c};
        // Most triangles of a ring cross nothing: their corners at once, without the polygons of the clip.
        const P2 placed[3] = {a + off, b + off, c + off};
        if (past_a_wall(placed)) {
            return;
        }
        if (whole(placed)) {
            std::uint32_t at[3];
            for (int k = 0; k < 3; ++k) {
                const P2 local = placed[k] - off;
                at[k] = vertex(local, false, local.x == grid_local[k].x && local.y == grid_local[k].y ? flags[k] : 0u);
            }
            const Vec2 first = vertices[at[0]].local;
            if (cross(vertices[at[1]].local - first, vertices[at[2]].local - first) > 0.0f) {
                indices.insert(indices.end(), {at[0], at[1], at[2]});
            }
            return;
        }
        Polygon poly{{a + off, false, 0}, {b + off, false, 0}, {c + off, false, 0}};
        if (!clip) {
            emit_polygon(poly, flags, false, grid_local);
            return;
        }
        bool clipped = false;
        if (boundary.has_disc) {
            const P2 dc{boundary.disc_centre.x, boundary.disc_centre.y};
            const double r = boundary.disc_radius;
            bool all_in = true;
            for (const Corner& k : poly) {
                all_in = all_in && dot2(k.p - dc, k.p - dc) <= r * r;
            }
            if (!all_in) {
                poly = clip_disc(poly, dc, r, arc_tolerance);
                clipped = true;
            }
        }
        if (boundary.has_box && poly.size() >= 3) {
            const Polygon before = poly;
            poly = clip_half_plane(poly, {-1.0, 0.0}, -static_cast<double>(boundary.box_min.x));
            poly = clip_half_plane(poly, {1.0, 0.0}, static_cast<double>(boundary.box_max.x));
            poly = clip_half_plane(poly, {0.0, -1.0}, -static_cast<double>(boundary.box_min.y));
            poly = clip_half_plane(poly, {0.0, 1.0}, static_cast<double>(boundary.box_max.y));
            clipped = clipped || poly.size() != before.size() ||
                      std::any_of(poly.begin(), poly.end(), [](const Corner& k) { return k.made; });
        }
        if (poly.size() < 3) {
            return;
        }
        if (boundary.shore == nullptr) {
            emit_polygon(poly, flags, clipped, grid_local);
            return;
        }
        // The shoreline: each fan triangle by the depth linear over it.
        for (std::size_t i = 1; i + 1 < poly.size(); ++i) {
            const std::array<Corner, 3> tri{poly[0], poly[i], poly[i + 1]};
            double f[3];
            for (std::size_t k = 0; k < 3; ++k) {
                f[k] = static_cast<double>(boundary.shore_value({static_cast<float>(tri[k].p.x), static_cast<float>(tri[k].p.y)}));
            }
            shore_triangle(tri, f, flags, clipped, grid_local);
        }
    }

    // A triangle inside the walls, its corners' shore values given: whole, or cut at the shoreline.
    void shore_triangle(const std::array<Corner, 3>& tri, const double (&f)[3], const std::uint32_t flags[3], bool clipped, const P2 grid_local[3]) {
        if (f[0] <= 0.0 && f[1] <= 0.0 && f[2] <= 0.0) {
            emit_polygon(tri, flags, clipped, grid_local);
        } else if (f[0] <= 0.0 || f[1] <= 0.0 || f[2] <= 0.0) {
            const auto field = [&](P2 q) {
                return static_cast<double>(boundary.shore_value({static_cast<float>(q.x), static_cast<float>(q.y)}));
            };
            emit_polygon(clip_shore(tri, f, field), flags, true, grid_local);
        }
    }

    // Boundary::clearance, or below 0 outside the body (Boundary::inside without a tolerance): the bed asked once for both.
    float room(Vec2 p) const {
        const float walls = std::max(boundary.disc_value(p), boundary.box_value(p));
        if (walls > 0.0f) {
            return -1.0f;
        }
        const float to_wall = std::max(0.0f, -walls);
        const float d = boundary.shore != nullptr ? depth_at(*boundary.shore, p) : kNoBedDepth;
        if (d >= kNoBedDepth) {
            return to_wall;
        }
        const float deep = d + boundary.shore_level - Boundary::kShoreMinDepth;
        return Boundary::kShoreMinDepth - (d + boundary.shore_level) <= 0.0f ? std::min(to_wall, std::max(0.0f, deep) / boundary.shore_slope) : -1.0f;
    }

    // Each vertex's morph target, the grid vertex on the next ring's grid (odd index -> the even one below it), kept only when the
    // morph stays inside the body, and its clearance: the least over the way it morphs.
    void set_morph_and_clearance(std::uint32_t last_ring) {
        constexpr int kSteps = 8;  // of the way to the target, the bed asked at each
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            ClipVertex& v = vertices[i];
            const bool on_boundary = (v.flags & ClipVertex::kOnBoundary) != 0;
            Vec2 target = v.local;
            bool keep = false;
            if (ring != last_ring && !on_boundary) {
                // Vertices of clipped triangles do not morph (no folds against the wall), unless on the outer edge, which
                // must meet the next ring.
                std::size_t point = 0;
                keep = (touched[i] == 0 || (v.flags & ClipVertex::kOuterEdge) != 0) && RingGrid::find(v.local, quad, point);
                if (keep) {
                    const auto even = [this](float at) {
                        const int j = static_cast<int>(at / quad);
                        return (j & 1) != 0 ? static_cast<float>(j - 1) * quad : at;
                    };
                    target = {even(v.local.x), even(v.local.y)};
                }
            }
            if (!clip) {
                v.clearance = std::numeric_limits<float>::max();
            } else {
                float c = on_boundary ? 0.0f : boundary.clearance(world(v.local));
                if (keep) {
                    float way = room(world(target));
                    if (target.x != v.local.x || target.y != v.local.y) {
                        for (int s = 1; boundary.shore != nullptr && way >= 0.0f && s < kSteps; ++s) {
                            way = std::min(way, room(world(v.local + (target - v.local) * (static_cast<float>(s) / static_cast<float>(kSteps)))));
                        }
                    }
                    keep = way >= 0.0f;
                    c = keep ? std::min(c, way) : c;
                }
                v.clearance = std::min(c, kClearanceMost);
            }
            v.morph_target = keep ? target : v.local;
            if (ring != last_ring && !on_boundary && !keep) {
                v.flags |= ClipVertex::kPinned;
            }
        }
    }
};

// The far apron: past the last ring's square, squares of doubling quads (each 64 quads across, its hole the square
// before it) until the boundary's bounds are covered, so a body of any size costs log2(extent) squares of 3072 quads.
// A square's quads along its hole take a vertex at the middle of the edge they share with the finer square (a fan of
// three triangles), so the two meet without T-junctions. The apron never morphs: it belongs to the last ring.
// Returns whether the clip cut any of it.
bool build_far_apron(RingBuilder& b, float s, Vec2 c, P2 lo, P2 hi, bool fans) {
    const int half = static_cast<int>(kClipmapQuads / 2);
    const int hole = half / 2;
    bool any_clip = false;
    float size = s;
    const auto covered = [&](float q) {
        const double reach = static_cast<double>(q) * half;
        return c.x - reach <= lo.x && c.x + reach >= hi.x && c.y - reach <= lo.y && c.y + reach >= hi.y;
    };
    while (!covered(size)) {
        const float inner = size;
        size *= 2.0f;
        b.arc_tolerance = static_cast<double>(b.boundary.arc_tolerance) * size / kClipmapInnerQuad;
        const auto at = [&](int i) { return static_cast<double>(static_cast<float>(i) * size); };
        const auto mid = [&](int i) { return static_cast<double>(static_cast<float>(2 * i + 1) * inner); };
        for (int iy = -half; iy < half; ++iy) {
            for (int ix = -half; ix < half; ++ix) {
                if (ix >= -hole && ix < hole && iy >= -hole && iy < hole) {
                    continue;
                }
                const double qx0 = c.x + at(ix);
                const double qx1 = c.x + at(ix + 1);
                const double qy0 = c.y + at(iy);
                const double qy1 = c.y + at(iy + 1);
                if (qx1 < lo.x || qx0 > hi.x || qy1 < lo.y || qy0 > hi.y) {
                    continue;   // wholly outside the body: the clip would leave nothing
                }
                // Counter-clockwise corners; edge j runs from q[j] to q[j + 1].
                const P2 q[4] = {{at(ix), at(iy)}, {at(ix + 1), at(iy)}, {at(ix + 1), at(iy + 1)}, {at(ix), at(iy + 1)}};
                const bool along_x = ix >= -hole && ix < hole;
                const bool along_y = iy >= -hole && iy < hole;
                int shared = -1;
                P2 m{};
                if (!fans) {
                    // the planted fault: no fan
                } else if (along_x && iy + 1 == -hole) {
                    shared = 2;   // top edge on the hole's bottom
                    m = {mid(ix), at(iy + 1)};
                } else if (along_x && iy == hole) {
                    shared = 0;   // bottom edge on the hole's top
                    m = {mid(ix), at(iy)};
                } else if (along_y && ix + 1 == -hole) {
                    shared = 1;   // right edge on the hole's left
                    m = {at(ix + 1), mid(iy)};
                } else if (along_y && ix == hole) {
                    shared = 3;   // left edge on the hole's right
                    m = {at(ix), mid(iy)};
                }
                const std::uint32_t none[3] = {0u, 0u, 0u};
                const std::size_t before = b.indices.size();
                std::size_t whole = 6;
                if (shared < 0) {
                    b.triangle(q[0], q[1], q[2], none);
                    b.triangle(q[0], q[2], q[3], none);
                } else {
                    // A fan from the edge's midpoint over the other three corners, in order.
                    for (int k = 1; k <= 3; ++k) {
                        b.triangle(m, q[(shared + k) % 4], q[(shared + k + 1) % 4], none);
                    }
                    whole = 9;
                }
                any_clip = any_clip || (b.indices.size() - before) != whole;
            }
        }
    }
    return any_clip;
}

}  // namespace

bool region_bounds(const Boundary& boundary, Vec2& lo, Vec2& hi) noexcept {
    P2 l{};
    P2 h{};
    if (!boundary_bounds(boundary, l, h)) {
        lo = {};
        hi = {};
        return false;
    }
    lo = {static_cast<float>(l.x), static_cast<float>(l.y)};
    hi = {static_cast<float>(h.x), static_cast<float>(h.y)};
    return true;
}

bool clipmap_ring_moved(std::uint32_t ring, Vec2 was, Vec2 now) noexcept {
    const auto moved = [&](std::uint32_t r) {
        const Vec2 a = ring_centre(r, was);
        const Vec2 b = ring_centre(r, now);
        return a.x != b.x || a.y != b.y;
    };
    return moved(ring) || (ring > 0u && moved(ring - 1u));
}

ClipmapRing build_clipmap_ring(const Boundary& boundary, Vec2 eye, std::uint32_t r, const ClipmapOptions& options) {
    P2 lo{};
    P2 hi{};
    const bool bounded = boundary_bounds(boundary, lo, hi);
    const float s = ring_quad(r);
    const Vec2 c = ring_centre(r, eye);
    RingBuilder b{boundary, options.clip, r, s, c, {}, {}, {}, {}, 0.0, {}};
    b.arc_tolerance = static_cast<double>(boundary.arc_tolerance) * s / kClipmapInnerQuad;
    b.vertices.reserve(RingGrid::kAcross * RingGrid::kAcross);
    b.touched.reserve(RingGrid::kAcross * RingGrid::kAcross);
    b.indices.reserve(std::size_t{kClipmapQuads} * kClipmapQuads * 6u);
    b.place_grid(lo, hi);
    const int half = static_cast<int>(kClipmapQuads / 2);
    const int x0 = -half;
    const int x1 = half;
    const int y0 = -half;
    const int y1 = half;
    // The hole: ring r-1's square, in this ring's quads.
    int hx0 = 0;
    int hx1 = 0;
    int hy0 = 0;
    int hy1 = 0;
    const bool has_hole = r > 0;
    if (has_hole) {
        const Vec2 inner = ring_centre(r - 1, eye);
        const int ox = static_cast<int>(std::lround((inner.x - c.x) / s));
        const int oy = static_cast<int>(std::lround((inner.y - c.y) / s));
        hx0 = ox - half / 2;
        hx1 = ox + half / 2;
        hy0 = oy - half / 2;
        hy1 = oy + half / 2;
    }
    // The square's own outer edge (shared with the next ring): fully morphed.
    const auto flags_of = [&](int ix, int iy) {
        const bool edge = r + 1 < kClipmapRings && (ix == -half || ix == half || iy == -half || iy == half) &&
                          ix >= -half && ix <= half && iy >= -half && iy <= half;
        return edge ? ClipVertex::kOuterEdge : 0u;
    };
    bool any_clip = false;
    for (int iy = y0; iy < y1; ++iy) {
        for (int ix = x0; ix < x1; ++ix) {
            if (has_hole && ix >= hx0 && ix < hx1 && iy >= hy0 && iy < hy1) {
                continue;
            }
            const P2 p00{static_cast<double>(static_cast<float>(ix) * s), static_cast<double>(static_cast<float>(iy) * s)};
            const P2 p10{static_cast<double>(static_cast<float>(ix + 1) * s), p00.y};
            const P2 p01{p00.x, static_cast<double>(static_cast<float>(iy + 1) * s)};
            const P2 p11{p10.x, p01.y};
            const std::uint32_t f00 = flags_of(ix, iy);
            const std::uint32_t f10 = flags_of(ix + 1, iy);
            const std::uint32_t f01 = flags_of(ix, iy + 1);
            const std::uint32_t f11 = flags_of(ix + 1, iy + 1);
            const std::size_t before = b.indices.size();
            // One diagonal throughout (00 -> 11), counter-clockwise in (u, v).
            const std::uint32_t fa[3] = {f00, f10, f11};
            const std::size_t k00 = RingGrid::at(ix, iy), k10 = k00 + 1u, k01 = RingGrid::at(ix, iy + 1), k11 = k01 + 1u;
            b.grid_triangle({p00, p10, p11}, {k00, k10, k11}, fa);
            const std::uint32_t fb[3] = {f00, f11, f01};
            b.grid_triangle({p00, p11, p01}, {k00, k11, k01}, fb);
            any_clip = any_clip || (b.indices.size() - before) != 6;
        }
    }
    if (r == kClipmapRings - 1 && options.far_apron && bounded) {
        any_clip = build_far_apron(b, s, c, lo, hi, options.apron_fans) || any_clip;
    }
    b.set_morph_and_clearance(kClipmapRings - 1);
    ClipmapRing out;
    out.ring = r;
    out.centre = c;
    out.vertices = std::move(b.vertices);
    out.indices = std::move(b.indices);
    out.clipped = any_clip || std::any_of(out.vertices.begin(), out.vertices.end(),
                                          [](const ClipVertex& v) { return (v.flags & ClipVertex::kOnBoundary) != 0; });
    return out;
}

std::array<ClipmapRing, kClipmapRings> build_clipmap(const Boundary& boundary, Vec2 eye, const ClipmapOptions& options) {
    std::array<ClipmapRing, kClipmapRings> rings;
    for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
        rings[r] = build_clipmap_ring(boundary, eye, r, options);
    }
    return rings;
}

float morph_factor(const ClipmapRing& ring, const ClipVertex& v, Vec2 eye) noexcept {
    if (ring.ring + 1 >= kClipmapRings) {
        return 0.0f;
    }
    if ((v.flags & ClipVertex::kOuterEdge) != 0) {
        return 1.0f;
    }
    const float s = ring_quad(ring.ring);
    const Vec2 p{ring.centre.x + v.local.x, ring.centre.y + v.local.y};
    const float d = std::max(std::fabs(p.x - eye.x), std::fabs(p.y - eye.y)) / s;
    return std::clamp((d - kMorphStart) / (kMorphEnd - kMorphStart), 0.0f, 1.0f);
}

Vec2 morphed_position(const ClipmapRing& ring, const ClipVertex& v, float morph) noexcept {
    const Vec2 local = v.local + (v.morph_target - v.local) * morph;
    return {ring.centre.x + local.x, ring.centre.y + local.y};
}

ClipCount count_outside(const ClipmapRing& ring, const Boundary& boundary, float tolerance) {
    ClipCount out;
    std::vector<std::uint8_t> outside(ring.vertices.size(), 0);
    for (std::size_t i = 0; i < ring.vertices.size(); ++i) {
        const ClipVertex& v = ring.vertices[i];
        bool bad = false;
        for (float m : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
            const Vec2 p = morphed_position(ring, v, m);
            bad = bad || !boundary.inside(p, tolerance);
            // Moved sideways by its clearance (the shader's limit on the horizontal displacement), any direction.
            if (v.clearance < 1.0e30f) {
                for (int k = 0; k < 8; ++k) {
                    const float a = static_cast<float>(k) * std::numbers::pi_v<float> / 4.0f;
                    const Vec2 q{p.x + v.clearance * std::cos(a), p.y + v.clearance * std::sin(a)};
                    bad = bad || !boundary.inside(q, tolerance);
                }
            }
        }
        outside[i] = bad ? 1 : 0;
        out.vertices_outside += bad ? 1u : 0u;
    }
    for (std::size_t t = 0; t + 2 < ring.indices.size(); t += 3) {
        const ClipVertex& a = ring.vertices[ring.indices[t]];
        const ClipVertex& b = ring.vertices[ring.indices[t + 1]];
        const ClipVertex& c = ring.vertices[ring.indices[t + 2]];
        const Vec2 pa = morphed_position(ring, a, 0.0f);
        const Vec2 pb = morphed_position(ring, b, 0.0f);
        const Vec2 pc = morphed_position(ring, c, 0.0f);
        const Vec2 centroid{(pa.x + pb.x + pc.x) / 3.0f, (pa.y + pb.y + pc.y) / 3.0f};
        const bool bad = outside[ring.indices[t]] != 0 || outside[ring.indices[t + 1]] != 0 ||
                         outside[ring.indices[t + 2]] != 0 || !boundary.inside(centroid, tolerance);
        out.triangles_outside += bad ? 1u : 0u;
        const double ax = static_cast<double>(b.local.x) - a.local.x;
        const double ay = static_cast<double>(b.local.y) - a.local.y;
        const double bx = static_cast<double>(c.local.x) - a.local.x;
        const double by = static_cast<double>(c.local.y) - a.local.y;
        out.area += 0.5 * (ax * by - ay * bx);
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// The cube-sphere.

std::uint32_t cube_sphere_subdivisions(float radius, float distance, float pixels_per_radian, float pixels) noexcept {
    const float surface = std::max(std::fabs(distance - radius), radius * 0.01f);
    const float edge = 0.5f * std::numbers::pi_v<float> * radius;  // a face's edge arc
    const float wanted = edge * pixels_per_radian / (surface * std::max(pixels, 1.0f));
    std::uint32_t n = 4;
    while (n < 128 && static_cast<float>(n) < wanted) {
        n *= 2;
    }
    return n;
}

SurfaceMesh build_cube_sphere(Vec3 centre, float radius, std::uint32_t n) {
    SurfaceMesh mesh;
    n = std::max<std::uint32_t>(n, 1);
    struct Face {
        Vec3 normal, u, v;
    };
    const Face faces[6] = {
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}}, {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}}, {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},  {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
    };
    // The tangent warp, exact at the face's edges and centre so the seams weld.
    std::vector<float> warp(n + 1);
    for (std::uint32_t i = 0; i <= n; ++i) {
        if (i == 0) {
            warp[i] = -1.0f;
        } else if (i == n) {
            warp[i] = 1.0f;
        } else if (2 * i == n) {
            warp[i] = 0.0f;
        } else {
            const double a = (2.0 * static_cast<double>(i) / static_cast<double>(n) - 1.0) * std::numbers::pi / 4.0;
            warp[i] = static_cast<float>(std::tan(a));
        }
    }
    std::map<std::array<float, 3>, std::uint32_t> welded;
    std::vector<std::uint32_t> grid((n + 1) * (n + 1));
    for (const Face& f : faces) {
        for (std::uint32_t j = 0; j <= n; ++j) {
            for (std::uint32_t i = 0; i <= n; ++i) {
                const float a = warp[i];
                const float b = warp[j];
                const std::array<float, 3> cube{f.normal.x + f.u.x * a + f.v.x * b, f.normal.y + f.u.y * a + f.v.y * b,
                                                f.normal.z + f.u.z * a + f.v.z * b};
                auto [it, added] = welded.try_emplace(cube, static_cast<std::uint32_t>(mesh.positions.size()));
                if (added) {
                    const Vec3 dir = normalize(Vec3{cube[0], cube[1], cube[2]});
                    mesh.positions.push_back(centre + dir * radius);
                    mesh.normals.push_back(dir);
                    mesh.coords.push_back({static_cast<float>(i) / static_cast<float>(n),
                                           static_cast<float>(j) / static_cast<float>(n)});
                }
                grid[j * (n + 1) + i] = it->second;
            }
        }
        for (std::uint32_t j = 0; j < n; ++j) {
            for (std::uint32_t i = 0; i < n; ++i) {
                const std::uint32_t q[4] = {grid[j * (n + 1) + i], grid[j * (n + 1) + i + 1],
                                            grid[(j + 1) * (n + 1) + i + 1], grid[(j + 1) * (n + 1) + i]};
                for (const auto& tri : {std::array<std::uint32_t, 3>{q[0], q[1], q[2]},
                                        std::array<std::uint32_t, 3>{q[0], q[2], q[3]}}) {
                    const Vec3 pa = mesh.positions[tri[0]];
                    const Vec3 pb = mesh.positions[tri[1]];
                    const Vec3 pc = mesh.positions[tri[2]];
                    const Vec3 nrm = cross(pb - pa, pc - pa);
                    const Vec3 mid = (pa + pb + pc) * (1.0f / 3.0f) - centre;
                    // Outward, counter-clockwise seen from outside.
                    if (dot(nrm, mid) >= 0.0f) {
                        mesh.indices.insert(mesh.indices.end(), {tri[0], tri[1], tri[2]});
                    } else {
                        mesh.indices.insert(mesh.indices.end(), {tri[0], tri[2], tri[1]});
                    }
                }
            }
        }
    }
    return mesh;
}

// ---------------------------------------------------------------------------------------------------------------
// The rail channel.

std::uint32_t rail_parts(const ChannelDesc& rail) noexcept {
    const auto n = static_cast<std::uint32_t>(rail.points.size());
    if (n < 2) {
        return 0;
    }
    return rail.closed ? n : n - 1;
}

RailSample sample_rail(const ChannelDesc& rail, float t) noexcept {
    RailSample out;
    const std::uint32_t parts = rail_parts(rail);
    if (parts == 0) {
        if (!rail.points.empty()) {
            out.position = rail.points[0].point;
            out.width = rail.points[0].width;
            out.up = rail.points[0].up;
        }
        return out;
    }
    t = std::clamp(t, 0.0f, static_cast<float>(parts));
    std::uint32_t i = std::min(static_cast<std::uint32_t>(t), parts - 1);
    const float u = t - static_cast<float>(i);
    const ChannelPoint& a = rail.points[i];
    const ChannelPoint& b = rail.points[(i + 1) % rail.points.size()];
    // BezierRail.cpp: (pnt0 of i, pnt2 of i, pnt1 of i+1, pnt0 of i+1).
    const Vec3 p0 = a.point;
    const Vec3 p1 = a.control_out;
    const Vec3 p2 = b.control_in;
    const Vec3 p3 = b.point;
    const float v = 1.0f - u;
    out.position = p0 * (v * v * v) + p1 * (3.0f * v * v * u) + p2 * (3.0f * v * u * u) + p3 * (u * u * u);
    Vec3 d = (p1 - p0) * (3.0f * v * v) + (p2 - p1) * (6.0f * v * u) + (p3 - p2) * (3.0f * u * u);
    if (length(d) < 1e-6f) {
        d = p3 - p0;
    }
    out.tangent = normalize(d);
    out.width = a.width + (b.width - a.width) * u;
    out.up = normalize(a.up + (b.up - a.up) * u);
    return out;
}

SurfaceMesh build_channel(const ChannelDesc& rail, Vec3 eye, float pixels_per_radian, float pixels) {
    SurfaceMesh mesh;
    const std::uint32_t parts = rail_parts(rail);
    if (parts == 0) {
        return mesh;
    }
    // The arc-length table: 64 samples a part.
    constexpr std::uint32_t kPerPart = 64;
    std::vector<float> params;
    std::vector<float> lengths;
    float total = 0.0f;
    Vec3 prev = sample_rail(rail, 0.0f).position;
    params.push_back(0.0f);
    lengths.push_back(0.0f);
    for (std::uint32_t k = 1; k <= parts * kPerPart; ++k) {
        const float t = static_cast<float>(k) / static_cast<float>(kPerPart);
        const Vec3 p = sample_rail(rail, t).position;
        total += length(p - prev);
        prev = p;
        params.push_back(t);
        lengths.push_back(total);
    }
    const auto param_at = [&](float s) {
        const auto it = std::lower_bound(lengths.begin(), lengths.end(), s);
        if (it == lengths.begin()) {
            return 0.0f;
        }
        if (it == lengths.end()) {
            return params.back();
        }
        const std::size_t i = static_cast<std::size_t>(it - lengths.begin());
        const float l0 = lengths[i - 1];
        const float l1 = lengths[i];
        const float f = l1 > l0 ? (s - l0) / (l1 - l0) : 0.0f;
        return params[i - 1] + (params[i] - params[i - 1]) * f;
    };
    // The rows' distances along: about `pixels` apart on screen.
    std::vector<float> rows{0.0f};
    while (rows.back() < total) {
        const RailSample here = sample_rail(rail, param_at(rows.back()));
        const float dist = std::max(length(here.position - eye), 1.0f);
        const float step = std::clamp(dist * pixels / std::max(pixels_per_radian, 1.0f), kChannelStepMin, kChannelStepMax);
        rows.push_back(std::min(rows.back() + step, total));
        if (total - rows.back() < 1e-3f * step) {
            rows.back() = total;
        }
    }
    const std::uint32_t across = kChannelAcross + 1;
    const std::size_t unique_rows = rail.closed ? rows.size() - 1 : rows.size();
    for (std::size_t r = 0; r < unique_rows; ++r) {
        const RailSample sm = sample_rail(rail, param_at(rows[r]));
        const Vec3 side = normalize(cross(sm.up, sm.tangent));
        const Vec3 normal = normalize(cross(sm.tangent, side));
        for (std::uint32_t j = 0; j < across; ++j) {
            const float a = static_cast<float>(j) / static_cast<float>(kChannelAcross) - 0.5f;
            mesh.positions.push_back(sm.position + side * (a * sm.width));
            mesh.normals.push_back(normal);
            mesh.coords.push_back({a * sm.width, rows[r]});
        }
    }
    for (std::size_t r = 0; r + 1 < rows.size(); ++r) {
        const std::size_t r1 = (rail.closed && r + 1 == rows.size() - 1) ? 0 : r + 1;
        for (std::uint32_t j = 0; j < kChannelAcross; ++j) {
            const auto a = static_cast<std::uint32_t>(r * across + j);
            const auto b = static_cast<std::uint32_t>(r * across + j + 1);
            const auto c = static_cast<std::uint32_t>(r1 * across + j + 1);
            const auto d = static_cast<std::uint32_t>(r1 * across + j);
            mesh.indices.insert(mesh.indices.end(), {a, c, b, a, d, c});
        }
    }
    return mesh;
}

// ---------------------------------------------------------------------------------------------------------------
// The fall ribbon.

float fall_speed(float v0, float s) noexcept { return std::sqrt(v0 * v0 + 2.0f * kGravity * std::max(s, 0.0f)); }

float fall_thickness(float s, float drop) noexcept {
    const float f = drop > 0.0f ? std::clamp(s / drop, 0.0f, 1.0f) : 0.0f;
    return WaterfallRibbonDesc::kThicknessLip + (WaterfallRibbonDesc::kThicknessBase - WaterfallRibbonDesc::kThicknessLip) * f;
}

float fall_aeration(float s, float length) noexcept {
    return 1.0f - std::exp(-std::max(s, 0.0f) / std::max(length, 1.0f));
}

RibbonMesh build_ribbon(const WaterfallRibbonDesc& fall) {
    RibbonMesh mesh;
    const std::size_t cols = fall.lip.size();
    if (cols < 2 || fall.drop <= 0.0f) {
        return mesh;
    }
    const Vec3 down = normalize(fall.down);
    std::vector<float> rows{0.0f};
    while (rows.back() < fall.drop) {
        rows.push_back(std::min(rows.back() + kRibbonRowStep, fall.drop));
    }
    // Across coordinates (distance along the lip).
    std::vector<float> across(cols, 0.0f);
    for (std::size_t j = 1; j < cols; ++j) {
        across[j] = across[j - 1] + length(fall.lip[j] - fall.lip[j - 1]);
    }
    const std::size_t nrows = rows.size();
    const auto front_index = [&](std::size_t r, std::size_t j) { return static_cast<std::uint32_t>(r * cols + j); };
    const auto back_index = [&](std::size_t r, std::size_t j) {
        return static_cast<std::uint32_t>(nrows * cols + r * cols + j);
    };
    mesh.vertices.resize(2 * nrows * cols);
    for (std::size_t r = 0; r < nrows; ++r) {
        const float s = rows[r];
        const float half = 0.5f * fall_thickness(s, fall.drop);
        const float v = fall_speed(fall.v0, s);
        for (std::size_t j = 0; j < cols; ++j) {
            const Vec3 tangent = normalize(fall.lip[std::min(j + 1, cols - 1)] - fall.lip[j == 0 ? 0 : j - 1]);
            const Vec3 normal = normalize(cross(tangent, down));
            // The art's flow: the scroll (u across the lip, v down the fall), turned downward.
            Vec3 dir = normalize(tangent * fall.scroll_dir.x + down * (-fall.scroll_dir.y));
            if (length(dir) == 0.0f) {
                dir = down;
            }
            if (dot(dir, down) < 0.0f) {
                dir = -dir;
            }
            const Vec3 centre = fall.lip[j] + down * s;
            RibbonVertex& f = mesh.vertices[front_index(r, j)];
            f = {centre + normal * half, normal, dir * v, s, across[j]};
            RibbonVertex& b = mesh.vertices[back_index(r, j)];
            b = {centre - normal * half, -normal, dir * v, s, across[j]};
        }
    }
    const auto quad = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
        mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
    };
    for (std::size_t r = 0; r + 1 < nrows; ++r) {
        for (std::size_t j = 0; j + 1 < cols; ++j) {
            // Counter-clockwise seen from outside. With T across, D down and N = T x D: the front sheet faces +N, the
            // back -N.
            quad(front_index(r, j), front_index(r, j + 1), front_index(r + 1, j + 1), front_index(r + 1, j));
            quad(back_index(r, j), back_index(r + 1, j), back_index(r + 1, j + 1), back_index(r, j + 1));
        }
        // The first side faces -T, the last +T.
        quad(front_index(r, 0), front_index(r + 1, 0), back_index(r + 1, 0), back_index(r, 0));
        quad(front_index(r, cols - 1), back_index(r, cols - 1), back_index(r + 1, cols - 1), front_index(r + 1, cols - 1));
    }
    for (std::size_t j = 0; j + 1 < cols; ++j) {
        // The lip faces -D, the base +D.
        quad(front_index(0, j), back_index(0, j), back_index(0, j + 1), front_index(0, j + 1));
        quad(front_index(nrows - 1, j), front_index(nrows - 1, j + 1), back_index(nrows - 1, j + 1), back_index(nrows - 1, j));
    }
    return mesh;
}

bool is_closed(const std::vector<std::uint32_t>& indices, std::uint32_t vertex_count) {
    if (indices.empty() || indices.size() % 3 != 0) {
        return false;
    }
    // Every directed edge once, and its reverse once: closed and consistently oriented.
    std::unordered_map<std::uint64_t, int> directed;
    for (std::size_t t = 0; t < indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = indices[t + static_cast<std::size_t>(k)];
            const std::uint32_t b = indices[t + static_cast<std::size_t>((k + 1) % 3)];
            if (a >= vertex_count || b >= vertex_count || a == b) {
                return false;
            }
            ++directed[(static_cast<std::uint64_t>(a) << 32) | b];
        }
    }
    for (const auto& [k, count] : directed) {
        const std::uint64_t reverse = (k << 32) | (k >> 32);
        const auto it = directed.find(reverse);
        if (count != 1 || it == directed.end() || it->second != 1) {
            return false;
        }
    }
    return true;
}

const char* fluid_class_name(FluidClass c) noexcept {
    switch (c) {
    case FluidClass::Water: return "Water";
    case FluidClass::Toxic: return "Toxic";
    case FluidClass::Lava: return "Lava";
    case FluidClass::Honey: return "Honey";
    case FluidClass::Quicksand: return "Quicksand";
    case FluidClass::Mud: return "Mud";
    }
    return "?";
}

}  // namespace galaxy::render::water
