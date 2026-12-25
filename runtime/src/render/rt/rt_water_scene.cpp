// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_water_scene.h"

#include "galaxy/render/water/water_waves.h"

#include <algorithm>
#include <iostream>
#include <cmath>
#include <complex>
#include <cstring>
#include <limits>
#include <optional>

namespace galaxy::render::rt {

using namespace water;

namespace {

[[nodiscard]] bool sphere_kind(FluidBodyKind k) noexcept {
    return k == FluidBodyKind::Sphere || k == FluidBodyKind::Globe || k == FluidBodyKind::AreaSphere;
}
[[nodiscard]] bool channel_kind(FluidBodyKind k) noexcept {
    return k == FluidBodyKind::Ring || k == FluidBodyKind::Road || k == FluidBodyKind::River || k == FluidBodyKind::Tunnel;
}
// How far a bowl's swell stands over its still level at `p` of it; 0 for every other body.
[[nodiscard]] float swell_at(const FluidBodyDesc& on, const WaterBodyState& waves, Vec3 p) noexcept {
    if (on.kind != FluidBodyKind::Bowl) {
        return 0.0f;
    }
    const Vec3 d = p - body_surface(on);
    return bowl_rate(length(Vec2{dot(d, on.side), dot(d, on.front)}), on.size.x) * bowl_height(waves.bowl_clock, waves.bowl_share, p.x, p.z);
}
// plan_water_compute's clipmap bodies (water_compute.cpp uses_clipmap).
[[nodiscard]] bool clipmap_kind(FluidBodyKind k) noexcept {
    return k == FluidBodyKind::Bowl || k == FluidBodyKind::AreaBox || k == FluidBodyKind::AreaCylinder || k == FluidBodyKind::Pool;
}

// What the plan sees of a body: a channel's as its rail runs, its box about the points and their handles (a Bezier curve stays
// among them), half the width and its swell out. The pak places it by its actor's place and one width about that: Sea Slide's ring,
// 25,000 units across, was seen only while the eye looked at its first 1,200, and its water went out elsewhere. The body's
// own frame and what it owns (rt_water_owner) stay the pak's: by this box a ring would own the walls of its own tube.
[[nodiscard]] FluidBodyDesc seen_body(const FluidBodyDesc& body, const ChannelDesc& channel) {
    if (rail_parts(channel) == 0u) {
        return body;
    }
    constexpr float kRise = 180.0f;   // OceanRing's two waves at their most (mWaveHeight1, mWaveHeight2)
    Vec3 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec3 high = low * -1.0f;
    for (const ChannelPoint& p : channel.points) {
        for (const Vec3 at : {p.point, p.control_in, p.control_out}) {
            const Vec3 d = at - body.origin;
            const Vec3 on{dot(d, body.side), dot(d, body.up), dot(d, body.front)};
            const Vec3 out{0.5f * p.width, kRise, 0.5f * p.width};
            low = {std::min(low.x, on.x - out.x), std::min(low.y, on.y - out.y), std::min(low.z, on.z - out.z)};
            high = {std::max(high.x, on.x + out.x), std::max(high.y, on.y + out.y), std::max(high.z, on.z + out.z)};
        }
    }
    FluidBodyDesc seen = body;
    const Vec3 middle = (low + high) * 0.5f;
    seen.origin = body.origin + body.side * middle.x + body.up * middle.y + body.front * middle.z;
    seen.size = (high - low) * 0.5f;
    return seen;
}

// Which of a stage's rings the drawn one is. A code-drawn water's draw names its kind alone: its points stand in the world, so
// it has no place of its own to be known by. Loopdeeloop has two rings, its start channel 575,000 units from its course; both
// draws went to the first, and the channel's water was never placed. The game draws the one about the eye: that one keeps
// its waves in `bodies` (the pak's record of each, `drawn` as this frame sees it) and any other has none, which rt_water_owner reads.
void name_drawn_ring(std::vector<FluidBodyDesc>& bodies, const std::vector<FluidBodyDesc>& drawn, const WaterView& view) {
    std::size_t nearest = bodies.size();
    float least = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        if (bodies[i].kind == FluidBodyKind::Ring) {
            const float away = nearest_distance(drawn[i], view);
            if (away < least) {
                least = away;
                nearest = i;
            }
        }
    }
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        if (bodies[i].kind == FluidBodyKind::Ring) {
            bodies[i].waves = i == nearest ? drawn[i].waves : 0.0f;
        }
    }
}

// The way up over a channel at each of its points. The game takes it from the stage's gravity there, which on a course that loops
// (Loopdeeswoop's) points away from the loop's axis: its water faces in all the way round. By the world's up the sheet turned over
// twice on the loop and cut its own channel. A loop is known by its rail: it rises past the upright, runs back the way it came and
// comes round to the way it went in; there the water keeps the side it went in by. Everywhere else the way up is the body's.
struct RailLoop {
    std::uint32_t in, out;   // samples, face_loops' kEvery a part
    Vec3 side_in, side_out;
};
void face_loops(ChannelDesc& channel, Vec3 up) {
    constexpr std::uint32_t kEvery = 32u;     // samples a part
    constexpr float kLevel = 0.5f;            // a way over 60 degrees up has no side to speak of
    constexpr float kLongest = 30000.0f;      // units of rail in one loop
    const std::uint32_t parts = rail_parts(channel), count = parts * kEvery;
    const auto at = [&](std::uint32_t k) { return sample_rail(channel, static_cast<float>(k) / static_cast<float>(kEvery)); };
    std::vector<RailLoop> loops;
    RailLoop here{};
    bool level_before = false;
    for (std::uint32_t k = 0; k <= count; ++k) {
        const Vec3 side = cross(up, at(k).tangent);
        if (length(side) > kLevel) {
            here.in = k;
            here.side_in = normalize(side);
            level_before = true;
            continue;
        }
        if (!level_before) {
            continue;
        }
        level_before = false;   // each steep stretch is looked at once
        // The rail is steep from here: over the top, and out the way it went in?
        bool over = false;
        float run = 0.0f;
        Vec3 last = at(k).position;
        for (std::uint32_t j = k + 1u; j <= count && run < kLongest; ++j) {
            const RailSample s = at(j);
            run += length(s.position - last);
            last = s.position;
            const Vec3 now = cross(up, s.tangent);
            if (!(length(now) > kLevel)) {
                continue;
            }
            const float same = dot(normalize(now), here.side_in);
            if (same < -0.5f) {
                over = true;
            } else if (same > 0.7f) {
                if (over) {
                    here.out = j;
                    here.side_out = normalize(now);
                    loops.push_back(here);
                    k = j - 1u;
                }
                break;
            }
        }
    }
    if (loops.empty()) {
        return;
    }
    // A loop's parts are cut in four, the same curves (de Casteljau), and each cut turned: a part may go half way round.
    constexpr std::uint32_t kCuts = 4u;
    std::vector<ChannelPoint> points;
    const std::size_t given = channel.points.size();
    Vec3 cut_in{};
    bool cut_before = false;
    for (std::uint32_t p = 0; p < given; ++p) {
        ChannelPoint from = channel.points[p];
        if (cut_before) {
            from.control_in = cut_in;
        }
        cut_before = false;
        const std::uint32_t first = p * kEvery;
        const auto loop = std::find_if(loops.begin(), loops.end(), [first](const RailLoop& l) { return l.in < first + kEvery && l.out > first; });
        const auto face = [&](ChannelPoint& point, std::uint32_t sample) {
            if (loop != loops.end() && sample > loop->in && sample < loop->out) {
                const Vec3 way = at(sample).tangent;
                const Vec3 held = loop->side_in + (loop->side_out - loop->side_in) * (static_cast<float>(sample - loop->in) / static_cast<float>(loop->out - loop->in));
                point.up = normalize(cross(way, held - way * dot(way, held)));
            }
        };
        if (p >= parts || loop == loops.end()) {
            points.push_back(from);
            continue;
        }
        face(from, first);
        const ChannelPoint& to = channel.points[(p + 1u) % given];
        Vec3 rest[4] = {from.point, channel.points[p].control_out, to.control_in, to.point};
        for (std::uint32_t c = 0; c < kCuts; ++c) {
            // The next piece off what is left of the part: `share` of it.
            const float share = 1.0f / static_cast<float>(kCuts - c);
            const auto between = [share](Vec3 a, Vec3 b) { return a + (b - a) * share; };
            const Vec3 ab = between(rest[0], rest[1]), bc = between(rest[1], rest[2]), cd = between(rest[2], rest[3]);
            const Vec3 abc = between(ab, bc), bcd = between(bc, cd), end = between(abc, bcd);
            from.control_out = ab;
            points.push_back(from);
            const float part = static_cast<float>(c + 1u) / static_cast<float>(kCuts);
            from.point = end;
            from.control_in = abc;
            from.width = channel.points[p].width + (to.width - channel.points[p].width) * part;
            from.up = up;
            face(from, first + (c + 1u) * kEvery / kCuts);
            rest[0] = end, rest[1] = bcd, rest[2] = cd;
        }
        cut_in = from.control_in;
        cut_before = true;
    }
    if (cut_before) {
        points.front().control_in = cut_in;   // the last part closes on the first point
    }
    channel.points = std::move(points);
}

// Where a channel's rows for the light stand on its rail (sample_rail's t): its points, and between them where it bends the most.
std::vector<float> row_places(const ChannelDesc& channel) {
    constexpr std::uint32_t kEvery = 32u;
    const std::uint32_t parts = rail_parts(channel);
    std::vector<float> out;
    if (parts > kRtWaterRowsMost - 1u) {
        for (std::uint32_t k = 0; k < kRtWaterRowsMost; ++k) {
            out.push_back(static_cast<float>(parts) * static_cast<float>(k) / static_cast<float>(kRtWaterRowsMost - 1u));
        }
        return out;
    }
    std::vector<Vec3> on(parts * kEvery + 1u);
    for (std::uint32_t k = 0; k < on.size(); ++k) {
        on[k] = sample_rail(channel, static_cast<float>(k) / static_cast<float>(kEvery)).position;
    }
    struct Stretch {
        std::uint32_t from, to;
        float bend;   // how far the rail strays from the straight line between its ends
    };
    const auto stretch = [&on](std::uint32_t from, std::uint32_t to) {
        const Vec3 line = on[to] - on[from];
        float most = 0.0f;
        for (std::uint32_t k = from + 1u; k < to; ++k) {
            const Vec3 d = on[k] - on[from];
            most = std::max(most, length(d - line * std::clamp(dot(d, line) / std::max(dot(line, line), 1e-6f), 0.0f, 1.0f)));
        }
        return Stretch{from, to, most};
    };
    std::vector<Stretch> all;
    for (std::uint32_t p = 0; p < parts; ++p) {
        all.push_back(stretch(p * kEvery, (p + 1u) * kEvery));
    }
    while (all.size() < std::min(parts * 8u, kRtWaterRowsMost - 1u)) {
        const auto worst = std::max_element(all.begin(), all.end(), [](const Stretch& a, const Stretch& b) { return a.bend < b.bend; });
        const Stretch w = *worst;
        const std::uint32_t half = (w.from + w.to) / 2u;
        if (w.bend < 1.0f || half == w.from) {
            break;
        }
        *worst = stretch(w.from, half);
        all.insert(worst + 1, stretch(half, w.to));
    }
    for (const Stretch& s : all) {
        out.push_back(static_cast<float>(s.from) / static_cast<float>(kEvery));
    }
    out.push_back(static_cast<float>(parts));
    return out;
}

// A channel's rows as places along their straight lines, which is how the light counts along it (core/rt_walk.cpp).
struct RowLine {
    std::vector<Vec3> places;
    std::vector<float> along;
};
RowLine row_line(const std::vector<RtWaterRow>& rows) {
    RowLine out;
    float at = 0.0f;
    for (const RtWaterRow& row : rows) {
        at += out.places.empty() ? 0.0f : length(row.place - out.places.back());
        out.places.push_back(row.place);
        out.along.push_back(at);
    }
    return out;
}

// The sheet's own count along its rail put to the light's: the curve is longer than the lines between the rows, by 3,900 units on
// Loopdeeswoop, a wave and a half, and there the light lay on other waves than stood there.
void count_as_light(SurfaceMesh& sheet, const std::vector<RtWaterRow>& rows, bool closed) {
    const RowLine line = row_line(rows);
    constexpr std::size_t kAcross = kChannelAcross + 1u;
    std::uint32_t stretch = 0u;
    for (std::size_t r = 0; r + kAcross <= sheet.positions.size(); r += kAcross) {
        const RailSpot spot = rail_spot(line.places, line.along, closed, (sheet.positions[r] + sheet.positions[r + kChannelAcross]) * 0.5f, stretch, false);
        stretch = spot.stretch;
        for (std::size_t j = 0; j < kAcross; ++j) {
            sheet.coords[r + j].y = spot.along;
        }
    }
}

// A ring's waves by the light's count along it: what they turn a unit (ring_turns), and their places moved so that under Mario they are
// the game's own (OceanRing::calcWaveHeight), who swims on those. Where a closed channel's ends meet the game's break off, and there
// they are left where they join.
void channel_state(WaterBodyState& state, const ChannelDesc& channel, const std::vector<RtWaterRow>& rows, Vec3 mario) {
    state.bowl_clock = kRingTurns[0];
    state.bowl_share = kRingTurns[1];
    const std::uint32_t parts = rail_parts(channel);
    if (parts == 0u || rows.size() < 2u) {
        return;
    }
    constexpr std::uint32_t kEvery = 16u;
    float arc = 0.0f, here = 0.0f, nearest = std::numeric_limits<float>::max();
    Vec3 last = sample_rail(channel, 0.0f).position;
    for (std::uint32_t k = 1; k <= parts * kEvery; ++k) {
        const Vec3 next = sample_rail(channel, static_cast<float>(k) / static_cast<float>(kEvery)).position;
        const Vec3 way = next - last;
        const float step = length(way), s = std::clamp(dot(mario - last, way) / std::max(dot(way, way), 1e-6f), 0.0f, 1.0f);
        const float off = length(mario - last - way * s);
        if (off < nearest) {
            nearest = off;
            here = arc + step * s;
        }
        arc += step;
        last = next;
    }
    const RowLine line = row_line(rows);
    const RailSpot spot = rail_spot(line.places, line.along, channel.closed, mario);
    const std::array<float, 2> turns = ring_turns(channel.closed ? line.along.back() : 0.0f, arc);
    constexpr float kJoin = 3000.0f;
    const float held = channel.closed ? std::clamp((arc - here) / kJoin, 0.0f, 1.0f) : 1.0f;
    for (std::size_t w = 0; w < 2u; ++w) {
        state.ring_wave[w] += held * (kRingTurns[w] * here - turns[w] * spot.along);
    }
    state.bowl_clock = turns[0];
    state.bowl_share = turns[1];
}

// How far a ring's waves stand over its rail at `at`, as water_displace_clipmap.hlsl displace_surface raises them; none where `at` is not by its water.
std::optional<float> ring_raised(const std::vector<RtWaterRow>& rows, bool closed, Vec3 level, const WaterBodyState& waves, Vec3 mario, Vec3 at) {
    if (rows.size() < 2u || !(waves.ring_rate > 0.0f)) {
        return std::nullopt;
    }
    const RowLine line = row_line(rows);
    const RailSpot spot = rail_spot(line.places, line.along, closed, at);
    const float s = std::clamp(spot.share, 0.0f, 1.0f);
    const Vec3 from = rows[spot.stretch].normal, to = rows[spot.stretch + 1u].normal;
    const float bank = std::max((length(from) * (1.0f - s) + length(to) * s - 1.0f) / kRingBankShare, 0.0f);
    const Vec3 up = normalize(from * (1.0f - s) + to * s), off = at - spot.place;
    const float over = dot(off, up), across = dot(off, normalize(cross(up, spot.way)));
    if (!(std::fabs(over) < kRtRaisedBy) || !(std::fabs(across) < bank)) {
        return std::nullopt;
    }
    const float share = ring_bank(across, bank) * ring_share(bank, dot(up, level), length(at - up * over - mario));
    constexpr float kFromBank = 1200.0f;  // water_common.hlsli ring_across
    return share * ring_height(waves.ring_wave[0], waves.ring_wave[1], waves.ring_wave[2], waves.ring_wave[3], kFromBank - across, spot.along, waves.ring_rate,
                               {waves.bowl_clock, waves.bowl_share});
}

}  // namespace

bool rt_water_slide(std::span<const RtWaterRow> rows) noexcept {
    bool turns = false;
    for (std::size_t k = 1; k < 8u && rows.size() >= 9u; ++k) {
        turns |= dot(normalize(rows[0].normal), normalize(rows[rows.size() * k / 8u].normal)) < 0.5f;
    }
    return turns;
}

std::vector<RtWaterRow> rt_water_rows(const FluidBodyDesc& body, const ChannelDesc& channel) {
    if (sphere_kind(body.kind)) {
        return {{body.origin, {0.0f, 0.0f, 0.0f}}};
    }
    const std::uint32_t parts = channel_kind(body.kind) ? rail_parts(channel) : 0u;
    if (parts == 0u) {
        return {{body_surface(body), normalize(body.up)}};
    }
    // As many as fit where the rail bends, its two ends always among them (a closed rail's last is its first).
    std::vector<RtWaterRow> rows;
    for (const float t : row_places(channel)) {
        const RailSample at = sample_rail(channel, t);
        // The sweep's normal there (build_channel), and how far off its bank is.
        const Vec3 side = normalize(cross(at.up, at.tangent));
        rows.push_back({at.position, ring_normal(normalize(cross(at.tangent, side)), 0.5f * at.width)});
    }
    return rows;
}

std::uint32_t rt_fall_plunge(const WaterfallRibbonDesc& fall) noexcept {
    float width = 0.0f;
    for (std::size_t i = 1; i < fall.lip.size(); ++i) {
        width += length(fall.lip[i] - fall.lip[i - 1u]);
    }
    const float points = std::ceil(width / kRtFallPlungeEvery);
    if (!std::isfinite(points)) {
        return kRtFallPlungeMost;
    }
    return std::clamp(static_cast<std::uint32_t>(std::min(points, static_cast<float>(kRtFallPlungeMost))), kRtFallPlungeLeast, kRtFallPlungeMost);
}

ChannelDesc rt_channel_of(const WaterStageData& stage, std::uint32_t body) {
    ChannelDesc out;
    if (body >= stage.bodies().size()) {
        return out;
    }
    const NfldBody& b = stage.bodies()[body];
    const FluidBodyDesc desc = stage.body_desc(body);
    // The game's OceanRing (sDefaultWidth 1200, the pak's default width) counts its width from the rail to a bank, and a point's
    // second argument in twelfths of it (calcCurrentWidthRate; none given: the whole). Its first is the current's speed: taken for
    // the width, it made one half as wide as the drawn water of every ring, which hid that water and left the sky in its place.
    const float bank = desc.size.x > 0.0f ? desc.size.x : 1200.0f;
    for (const NfldRailPoint& p : stage.rail_of(b)) {
        ChannelPoint c;
        c.point = {p.point[0], p.point[1], p.point[2]};
        c.control_in = {p.control_in[0], p.control_in[1], p.control_in[2]};
        c.control_out = {p.control_out[0], p.control_out[1], p.control_out[2]};
        c.width = 2.0f * bank * (p.args[1] > 0 ? static_cast<float>(p.args[1]) / 12.0f : 1.0f);
        c.up = desc.up;
        out.points.push_back(c);
    }
    out.closed = (b.flags & kNfldBodyRailClosed) != 0u;   // Loopdeeloop's second ring is a course with two ends
    if (desc.kind == FluidBodyKind::Ring) {
        face_loops(out, desc.up);
    }
    return out;
}

Vec2 rt_body_plane(const FluidBodyDesc& body, Vec3 world) noexcept {
    const Vec3 d = world - body.origin;
    return {dot(d, body.side), dot(d, body.front)};
}

std::array<float, 16> rt_water_clip(const float (&projection)[4][4], std::span<const float, 12> view) noexcept {
    std::array<float, 16> out{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            float sum = c == 3 ? projection[r][3] : 0.0f;  // the view's fourth row is (0, 0, 0, 1)
            for (int k = 0; k < 3; ++k) {
                sum += projection[r][k] * view[static_cast<std::size_t>(k * 4 + c)];
            }
            out[static_cast<std::size_t>(r * 4 + c)] = sum;
        }
    }
    return out;
}

PakError RtWaterScene::load(WaterGpuDevice& device, std::span<const std::byte> nfld) {
    clear(device);
    auto stage = std::make_shared<WaterGpuStage>();
    const PakError e = stage->load(nfld);
    if (e == PakError::None) {
        load(device, std::move(stage));
    }
    return e;
}

void RtWaterScene::load(WaterGpuDevice& device, std::shared_ptr<const WaterGpuStage> stage) {
    clear(device);
    if (stage == nullptr || !stage->loaded()) {
        return;
    }
    stage_ = std::move(stage);
    planner_ = std::make_unique<WaterPlanner>(stage_->waves().cascades);
    prepare_bodies();
}

void RtWaterScene::clear(WaterGpuDevice& device) noexcept {
    building_ = {};   // (waits for its end)
    if (begun_) {
        pass_.end_stage(device);
    }
    begun_ = false;
    refused_ = false;
    stage_.reset();
    planner_.reset();
    bodies_.clear();
    beds_.clear();
    descs_.clear();
    compute_.clear();
    geometry_.clear();
    occluded_.clear();
    plan_ = WaterComputePlan{};
    told_ = false;
    focus_known_ = false;   // where Mario was belongs to the stage he was in
    drawn_.clear();         // and so do its waves
}

void RtWaterScene::prepare_bodies() {
    const WaterStageData& d = stage_->data();
    bodies_.assign(d.bodies().size(), Body{});
    beds_.assign(d.bodies().size(), DepthField{});
    descs_.clear();
    for (std::uint32_t i = 0; i < d.bodies().size(); ++i) {
        Body& b = bodies_[i];
        b.compute.index = i;
        b.compute.desc = d.body_desc(i);
        // The bed under it, placed in its surface frame as the GPU pass places its depth image (water_gpu_pass.cpp
        // begin_stage): where water that keeps its level ends (Boundary::of_body).
        const DepthFieldView field = d.field_of(d.bodies()[i]);
        if (field.header != nullptr && !field.fine.empty() && field.header->texel > 0.0f) {
            DepthField& bed = beds_[i];
            const FluidBodyDesc& desc = b.compute.desc;
            const Vec3 o{field.header->origin[0], field.header->origin[1], field.header->origin[2]};
            bed.width = field.header->width;
            bed.height = field.header->height;
            bed.texel = field.header->texel;
            bed.origin = {dot(o - desc.origin, desc.side), dot(o - desc.origin, desc.front)};
            bed.fine.assign(field.fine.begin(), field.fine.end());
            bed.coarse_factor = field.header->coarse_factor;
            bed.coarse.assign(field.coarse.begin(), field.coarse.end());
            b.compute.desc.depth = &bed;
        }
        descs_.push_back(b.compute.desc);
        if ((d.bodies()[i].flags & kNfldBodyFall) != 0u) {
            b.compute.fall = true;
            b.compute.fall_plunge_samples = rt_fall_plunge(d.fall_desc(i));
        } else if (clipmap_kind(b.compute.desc.kind)) {
            b.clipmap = true;
            b.boundary = Boundary::of_body(b.compute.desc);
            for (std::uint32_t r = 0; r < kClipmapRings; ++r) {
                b.compute.ring_blas_triangles[r] = ring_blas_layout(b.boundary, r).triangles();
            }
        } else if (channel_kind(b.compute.desc.kind) && b.compute.desc.kind != FluidBodyKind::Road) {
            b.channel = rt_channel_of(d, i);
        }
        // A road of water (WaterRoad) is a round pipe about its rail, not a channel: a flat sheet swept along it stood in the pipe's
        // place. It has none, so its drawn pipe stays in the scene.
        b.rows = rt_water_rows(b.compute.desc, b.channel);
    }
    occluded_.assign(bodies_.size(), false);
}

constexpr std::chrono::microseconds kWhole = std::chrono::minutes(1);  // as long as it takes

// How far (units) the eye has left what the body's mesh is good for; 0: it is good still.
float RtWaterScene::behind(const Body& b, Vec3 eye, Vec2 plane, float pixels_per_radian) noexcept {
    if (!b.mesh.built) {
        return std::numeric_limits<float>::max();
    }
    if (b.clipmap) {
        return length(plane - net_eye(b.mesh.plane, plane));
    }
    const FluidBodyDesc& desc = b.compute.desc;
    const float moved = length(eye - b.mesh.eye);
    if (sphere_kind(desc.kind)) {
        const auto cuts = [&](Vec3 from) {
            return cube_sphere_subdivisions(desc.size.x, std::max(length(from - desc.origin), desc.size.x), pixels_per_radian);
        };
        return cuts(eye) != cuts(b.mesh.eye) ? moved : 0.0f;
    }
    return moved > kChannelStepMin ? moved : 0.0f;   // the sweep's spacing follows the eye's distance
}

// Of the body only what prepare_bodies gave it and its last mesh is read: this runs beside the frames.
RtWaterScene::Mesh RtWaterScene::build_mesh(const Body& b, Vec3 eye, Vec2 plane, float pixels_per_radian) {
    const FluidBodyDesc& desc = b.compute.desc;
    Mesh mesh{true, eye, plane, b.mesh.geometry};
    for (std::uint32_t r = 0; b.clipmap && r < kClipmapRings; ++r) {
        if (b.mesh.built && !clipmap_ring_moved(r, b.mesh.plane, plane)) {
            continue;
        }
        NetRing ring;
        ring.ring = build_clipmap_ring(b.boundary, plane, r);
        ring.slots = ring_blas_slots(ring.ring, ring_blas_layout(b.boundary, r));
        // One that comes out as it was stays the one it was, and is not uploaded.
        const auto same = [](const auto& x, const auto& y) {
            return x.size() == y.size() && (x.empty() || std::memcmp(x.data(), y.data(), x.size() * sizeof(x[0])) == 0);
        };
        std::shared_ptr<const NetRing>& was = mesh.geometry.rings[r];
        if (was == nullptr || !same(was->ring.vertices, ring.ring.vertices) || !same(was->slots.corners, ring.slots.corners)) {
            was = std::make_shared<const NetRing>(std::move(ring));
        }
    }
    if (sphere_kind(desc.kind) && desc.size.x > 0.0f) {
        const float distance = std::max(length(eye - desc.origin), desc.size.x);
        mesh.geometry.surface = std::make_shared<const SurfaceStream>(surface_stream(
            build_cube_sphere(desc.origin, desc.size.x, cube_sphere_subdivisions(desc.size.x, distance, pixels_per_radian)), desc.kind));
    } else if (b.channel.points.size() >= 2u) {
        SurfaceMesh sheet = build_channel(b.channel, eye, pixels_per_radian);
        count_as_light(sheet, b.rows, b.channel.closed);
        mesh.geometry.surface = std::make_shared<const SurfaceStream>(surface_stream(std::move(sheet), desc.kind));
    }
    return mesh;
}

// Builds the bodies' meshes beside the frames, the most urgent first, for `most` and one body more: what is left is asked for again. On
// the frame's own thread they took 14 to 60 ms of it where a stage has many pools.
void RtWaterScene::build_meshes(std::vector<Ask> asks, Vec3 eye, float pixels_per_radian, std::chrono::microseconds most) {
    std::stable_sort(asks.begin(), asks.end(), [](const Ask& a, const Ask& b) { return a.urgency > b.urgency; });
    building_ = std::async(std::launch::async, [this, asks = std::move(asks), eye, pixels_per_radian, until = std::chrono::steady_clock::now() + most] {
        Meshes made;
        for (const Ask& ask : asks) {
            made.emplace_back(ask.body, build_mesh(bodies_[ask.body], eye, ask.plane, pixels_per_radian));
            if (std::chrono::steady_clock::now() >= until) {
                break;
            }
        }
        return made;
    });
}

// A body changes its mesh whole, so a ring never meets one built for another place.
void RtWaterScene::take_meshes(std::chrono::microseconds wait) {
    if (!building_.valid() || building_.wait_for(wait) != std::future_status::ready) {
        return;
    }
    for (auto& [body, mesh] : building_.get()) {
        Body& b = bodies_[body];
        for (std::uint32_t r = 0; b.clipmap && r < kClipmapRings; ++r) {
            b.compute.ring_vertices[r] = static_cast<std::uint32_t>(mesh.geometry.rings[r]->ring.vertices.size());
        }
        if (mesh.geometry.surface != nullptr) {
            b.compute.surface_vertices = static_cast<std::uint32_t>(mesh.geometry.surface->vertices.size());
            b.compute.surface_triangles = static_cast<std::uint32_t>(mesh.geometry.surface->indices.size() / 3u);
        }
        b.mesh = std::move(mesh);
    }
}

bool RtWaterScene::warm(WaterGpuDevice& device, Vec3 eye, const std::chrono::steady_clock::time_point* until) {
    if (!loaded() || refused_) {
        return true;
    }
    take_meshes({});
    if (!building_.valid()) {
        std::vector<Ask> asks;
        for (std::uint32_t i = 0; i < bodies_.size(); ++i) {
            const Body& b = bodies_[i];
            if (b.clipmap && !b.mesh.built && body_amplitude(b.compute.desc, stage_->waves().cascades) > 0.0f) {
                asks.push_back({i, clipmap_eye(b.boundary, rt_body_plane(b.compute.desc, eye))});
            }
        }
        if (!asks.empty()) {
            build_meshes(std::move(asks), eye, 0.0f, kWhole);
        }
    }
    if (!begun_) {
        switch (pass_.begin_stage_some(device, *stage_, until)) {
            case WaterGpuPass::Begun::More: return false;
            case WaterGpuPass::Begun::Ready:
                begun_ = true;
                zones_stamp_.reset();
                break;
            case WaterGpuPass::Begun::Refused: return true;  // the first record asks again, and says why
        }
    }
    return !building_.valid();
}

std::vector<std::string> RtWaterScene::record(WaterGpuDevice& device, const RtWaterView& view) {
    if (!loaded() || refused_ || (bodies_.empty() && !view.water_drawn)) {
        plan_ = WaterComputePlan{};
        return {};
    }
    if (!begun_) {
        // Whatever warm() has not yet made of it, at once.
        if (pass_.begin_stage_some(device, *stage_, nullptr) != WaterGpuPass::Begun::Ready) {
            pass_.end_stage(device);
            refused_ = true;   // asked once a stage: made again every frame, a refusal cost every frame its making
            return {"the stage's water resources were refused: it keeps its drawn water"};
        }
        begun_ = true;
        zones_stamp_.reset();
    }
    // The chosen scenario's falls, once the game names its zones (and again if they change): the table begin_stage made
    // holds every fall of the pak.
    if (!view.zones.empty() && zones_stamp_ != view.zones_stamp) {
        zones_stamp_ = view.zones_stamp;
        if (!pass_.set_falls(device, rt_fall_texels(stage_->data(), view.zones))) {
            return {"the scenario's falls' table was refused"};
        }
    }
    WaterView wv;
    wv.eye = view.eye;
    wv.frustum = Frustum::from_view_projection(view.world_to_clip);
    wv.viewport_height = view.viewport_height;
    wv.fov_y = view.fov_y;
    wv.near_plane = view.near_plane;
    const float ppr = wv.pixels_per_radian();

    WaterComputeInput input;
    input.frame = view.frame;
    input.fence_value = view.fence_value;
    input.async_compute = device.async_compute();
    input.separate_families = device.separate_families();
    input.body_eyes.assign(bodies_.size(), Vec2{});
    input.last = pass_.copies();

    WaterFrameInput fi;
    fi.time = view.time;
    fi.frame_dt = view.frame_dt;
    fi.game_step = view.game_step;
    fi.game_step_index = view.game_step_index;
    fi.player_distance_to_water = std::numeric_limits<float>::max();
    fi.waves_held = pass_.copies().waves_made;
    fi.waves_wanted = view.water_drawn;

    compute_.clear();
    geometry_.clear();
    std::vector<FluidBodyDesc> seen;
    seen.reserve(bodies_.size());
    for (std::uint32_t i = 0; i < bodies_.size(); ++i) {
        const Body& b = bodies_[i];
        if (b.clipmap) {
            input.body_eyes[i] = clipmap_eye(b.boundary, rt_body_plane(b.compute.desc, view.eye));
        }
        seen.push_back(seen_body(b.compute.desc, b.channel));
        const BodyBounds bounds = body_bounds(seen.back());
        fi.player_distance_to_water = std::min(fi.player_distance_to_water, std::max(length(view.focus - bounds.centre) - bounds.radius, 0.0f));
    }
    name_drawn_ring(descs_, seen, wv);
    const WaterFramePlan frame = planner_->plan(fi, seen, wv, occluded_);

    // The displaced bodies alone need a mesh. It is built for where the eye is next frame if it goes on as it did, and is there when the
    // eye is: one frame behind it, the far waves of a shore differed as Mario ran. Only a stage's first frame waits for all of its own,
    // and a cut, a moment, for the nearest. A body with waves that is out of sight is asked for again at half a cut's distance: otherwise
    // its coming into view counted as a cut, and each of IceVolcano's pools held up a frame.
    using namespace std::chrono_literals;
    take_meshes(told_ ? 0us : kWhole);
    if (!building_.valid()) {
        constexpr float kCut = 400.0f;  // units in a frame: no camera is carried so far
        const Vec3 went = view.eye - last_eye_;
        const Vec3 eye = told_ && length(went) < kCut ? view.eye + went : view.eye;
        std::vector<Ask> asks;
        bool cut = false;
        for (const WaterBodyPlan& p : frame.bodies) {
            const bool kept = told_ && body_amplitude(seen[p.body], stage_->waves().cascades) > 0.0f;
            const Body& b = bodies_[p.body];
            const Vec2 plane = b.clipmap ? clipmap_eye(b.boundary, rt_body_plane(b.compute.desc, eye)) : Vec2{};
            const float left = p.displaced || kept ? behind(b, eye, plane, ppr) : 0.0f;
            if (left > (p.displaced ? 0.0f : 0.5f * kCut)) {
                asks.push_back({p.body, plane, p.displaced ? left / std::max(nearest_distance(seen[p.body], wv), 1.0f) : 0.0f});
                cut = cut || (p.displaced && left > kCut);
            }
        }
        if (!asks.empty()) {
            build_meshes(std::move(asks), eye, ppr, !told_ ? kWhole : cut ? 1ms : 4ms);
            if (!told_ || cut) {
                take_meshes(told_ ? 2ms : kWhole);
            }
        }
    }
    last_eye_ = view.eye;
    for (std::uint32_t i = 0; i < bodies_.size(); ++i) {
        const Body& b = bodies_[i];
        compute_.push_back(b.compute);
        geometry_.push_back(b.mesh.geometry);
        if (b.clipmap && b.mesh.built) {
            input.body_eyes[i] = net_eye(b.mesh.plane, input.body_eyes[i]);
        }
    }
    plan_ = plan_water_compute(frame, compute_, input);
    if (!told_ && !plan_.dispatches.empty()) {
        // Once a stage: how much the traced frame's water runs.
        told_ = true;
        std::cerr << "[water] traced plan: " << plan_.dispatches.size() << " dispatches\n";
    }

    WaterFrameState state;
    state.time = wave_clock(view.time);
    state.eye = view.eye;
    state.anchors = {view.focus};
    state.bodies.assign(bodies_.size(), WaterBodyState{});
    for (std::uint32_t i = 0; i < bodies_.size(); ++i) {
        state.bodies[i] = rt_water_body_state(bodies_[i].compute.desc.kind, view.waves, state.time);
        if (bodies_[i].compute.desc.kind == FluidBodyKind::Ring) {
            channel_state(state.bodies[i], bodies_[i].channel, bodies_[i].rows, view.focus);
        }
    }
    // The ripples lie on the plane of the body nearest Mario, and what moves through its surface since the last step stirs them.
    state.ripple_body = rt_ripple_body(descs_, view.focus);
    if (state.ripple_body < descs_.size()) {
        const FluidBodyDesc& on = descs_[state.ripple_body];
        const WaterBodyState& waves = state.bodies[state.ripple_body];
        state.ripple_centre = rt_body_plane(on, view.focus);
        const auto over = [&](Vec3 p) {
            const Vec3 d = p - body_surface(on);
            return Vec3{dot(d, on.side), dot(d, on.up) - swell_at(on, waves, p), dot(d, on.front)};
        };
        if (view.game_step) {
            const auto stir = [&](Vec3 last, Vec3 now, float radius) {
                contact_ripples(over(last), over(now), radius, state.contacts);
            };
            if (focus_known_) {
                stir(last_focus_, view.focus, kRtPlayerRadius);
            }
            for (const RtWaterContact& c : view.contacts) {
                stir(c.last, c.now, c.radius);
            }
        }
    }
    if (view.game_step) {
        last_focus_ = view.focus;
        focus_known_ = true;
    }
    drawn_ = state.bodies;
    drawn_focus_ = view.focus;
    return pass_.record_async(device, plan_, compute_, input, geometry_, state);
}

float RtWaterScene::raised(Vec3 at, double seconds) const {
    for (std::size_t i = 0; i < drawn_.size() && i < bodies_.size(); ++i) {
        const Body& b = bodies_[i];
        if (b.compute.desc.kind == FluidBodyKind::Ring) {
            if (const std::optional<float> ring = ring_raised(b.rows, b.channel.closed, b.compute.desc.up, drawn_[i], drawn_focus_, at)) {
                return *ring;
            }
        }
    }
    return rt_water_raised(descs_, at, seconds);
}

std::vector<RtWaterContact> rt_take_water_contacts(const float (*rows)[8], std::uint32_t count, bool game_step) {
    std::vector<RtWaterContact> out;
    if (!game_step || rows == nullptr) {
        return out;
    }
    const std::uint32_t n = std::min(count, kRtWaterContactsMost);
    out.reserve(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        const float* r = rows[i];
        bool finite = true;
        for (std::uint32_t k = 0; k < 7u; ++k) {
            finite = finite && std::isfinite(r[k]);
        }
        if (!finite || !(r[6] > 0.0f)) {
            continue;
        }
        out.push_back(RtWaterContact{Vec3{r[0], r[1], r[2]}, Vec3{r[3], r[4], r[5]}, r[6]});
    }
    return out;
}

std::uint32_t rt_ripple_body(const std::vector<FluidBodyDesc>& bodies, Vec3 at) noexcept {
    std::uint32_t best = ComputeDispatch::kNoBody;
    float nearest = std::numeric_limits<float>::max();
    for (std::uint32_t i = 0; i < bodies.size(); ++i) {
        const FluidBodyDesc& b = bodies[i];
        if (b.kind == FluidBodyKind::Fall || sphere_kind(b.kind)) {
            continue;   // no plane to lay a grid on
        }
        const Vec3 d = at - body_surface(b);
        float off = 0.0f;
        if (channel_kind(b.kind)) {
            const BodyBounds bounds = body_bounds(b);
            off = std::max(length(at - bounds.centre) - bounds.radius, 0.0f);
        } else {
            const float across = std::max(std::fabs(dot(d, b.side)) - b.size.x, 0.0f);
            const float along = std::max(std::fabs(dot(d, b.front)) - (b.size.z > 0.0f ? b.size.z : b.size.x), 0.0f);
            off = std::sqrt(across * across + along * along);
        }
        const float distance = off + std::fabs(dot(d, b.up));
        if (distance < nearest) {
            nearest = distance;
            best = i;
        }
    }
    return best;
}

std::uint32_t rt_water_owner(const std::vector<FluidBodyDesc>& bodies, std::optional<FluidBodyKind> kind, Vec3 at, float radius) noexcept {
    std::uint32_t best = ComputeDispatch::kNoBody;
    float nearest = std::numeric_limits<float>::max();
    const bool placed = radius > 0.0f && std::isfinite(at.x + at.y + at.z + radius);
    for (std::uint32_t i = 0; i < bodies.size(); ++i) {
        const FluidBodyDesc& b = bodies[i];
        if (b.kind == FluidBodyKind::Fall || (kind.has_value() && b.kind != *kind)) {
            continue;
        }
        const Vec3 d = at - body_surface(b);
        float off = placed ? length(d) : 0.0f;
        if (!placed && b.kind == FluidBodyKind::Ring && !(b.waves > 0.0f)) {
            off = std::numeric_limits<float>::max() * 0.5f;   // not the ring the eye is at (name_drawn_ring): only where there is no other
        }
        if (!kind.has_value()) {
            // A model's sheet is a body's surface where it lies in it: as level as it and over it, or as round and about it.
            if (!placed) {
                continue;
            }
            if (sphere_kind(b.kind)) {
                if (off > kRtSheetOff || std::fabs(radius - b.size.x) > std::max(0.1f * b.size.x, kRtSheetOff)) {
                    continue;
                }
            } else if (channel_kind(b.kind)) {
                const BodyBounds bounds = body_bounds(b);
                off = length(at - bounds.centre);
                if (off + radius > 1.1f * bounds.radius + kRtSheetOff) {
                    continue;
                }
            } else {
                const bool disc = b.kind == FluidBodyKind::Bowl || b.kind == FluidBodyKind::AreaCylinder;
                const float u = std::fabs(dot(d, b.side)), w = std::fabs(dot(d, b.front));
                const float out = disc ? std::sqrt(u * u + w * w) - b.size.x : std::max(u - b.size.x, w - b.size.z);
                if (std::fabs(dot(d, b.up)) > kRtSheetOff || out > std::min(radius, kRtSheetOff)) {
                    continue;
                }
            }
        }
        if (off < nearest) {
            nearest = off;
            best = i;
        }
    }
    return best;
}

bool rt_take_sea_waves(FluidBodyKind kind, const float (*rows)[4], std::uint32_t count, RtSeaWaves& waves) noexcept {
    const auto finite = [](const float* r, std::uint32_t n) {
        for (std::uint32_t k = 0; k < n; ++k) {
            if (!std::isfinite(r[k])) {
                return false;
            }
        }
        return true;
    };
    if (rows == nullptr) {
        return false;
    }
    if (kind == FluidBodyKind::Ring && count > kRtRingWavesRow && finite(rows[kRtRingWavesRow], 4u)) {
        waves.ring_known = true;
        waves.ring_wave = {rows[kRtRingWavesRow][0], rows[kRtRingWavesRow][1], rows[kRtRingWavesRow][2], rows[kRtRingWavesRow][3]};
        return true;
    }
    return false;
}

WaterBodyState rt_water_body_state(FluidBodyKind kind, const RtSeaWaves& waves, float clock) noexcept {
    WaterBodyState s;
    if (kind == FluidBodyKind::Bowl) {
        s.bowl_clock = clock;
        s.bowl_share = 1.0f;
    } else if (kind == FluidBodyKind::Ring && waves.ring_known) {
        s.ring_wave = waves.ring_wave;
        // The ring's whole rate: OceanRing fades its waves in and out over its rail's first and last segments only,
        // where its channel ends.
        s.ring_rate = 1.0f;
    }
    return s;
}

float rt_water_raised(std::span<const FluidBodyDesc> bodies, Vec3 at, double seconds) noexcept {
    const WaterBodyState waves = rt_water_body_state(FluidBodyKind::Bowl, {}, wave_clock(seconds));
    for (const FluidBodyDesc& on : bodies) {
        const Vec3 d = at - body_surface(on);
        if (on.kind == FluidBodyKind::Bowl && std::fabs(dot(d, on.up)) < kRtRaisedBy && length(Vec2{dot(d, on.side), dot(d, on.front)}) < on.size.x) {
            return swell_at(on, waves, at);
        }
    }
    return 0.0f;
}

const RtWaterMedium& RtWaterScene::medium() const noexcept {
    static const RtWaterMedium kNone{};
    return stage_ != nullptr ? stage_->medium() : kNone;
}

bool RtWaterScene::sea_views(WaterGpuDevice& device, std::array<View, 4>& views) const {
    views = {};
    if (!pass_.sea_made()) {
        return false;
    }
    const std::array<WaterHandle, 4> images = pass_.sea_images();
    bool all = true;
    for (std::size_t i = 0; i < images.size(); ++i) {
        views[i].texture = device.view_of(images[i], views[i].format);
        all = all && views[i].texture != nullptr;
    }
    return all;
}

const void* RtWaterScene::falls_view(WaterGpuDevice& device, std::uint32_t& format) const {
    format = 0u;
    return begun_ && stage_ != nullptr ? pass_.falls_view(device, format) : nullptr;
}

}  // namespace galaxy::render::rt
