// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/enhanced_pbr.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace galaxy::pbr {
namespace {

// Where each of the sun's maps ends, of the whole reach: each three times as far as the one before it.
constexpr std::array<double, kPbrSunMaps + 1> kEnds{0.0, 1.0 / 27.0, 1.0 / 9.0, 1.0 / 3.0, 1.0};
constexpr double kEdgeTexels = 4.0;      // a map's own edge, for the widest read and the step it moves by
constexpr double kHeldWider = 1.15;      // a map that is not drawn each frame covers where the eye may be by then
constexpr float kShadeSeconds = 0.25f;   // how long a lamp's shadow takes to come or go
constexpr float kKeeps = 1.25f;          // how much more a lamp counts for having one

double dot3(const double (&a)[3], const double (&b)[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
bool finite(float3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool same(float3 a, float3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// A stage's place and a stage's way in the eye's space.
float3 turned(const EnhancedView& v, float3 way) { return {dot(v.view[0], way), dot(v.view[1], way), dot(v.view[2], way)}; }
float3 to_eye(const EnhancedView& v, float3 place) {
    return turned(v, {static_cast<float>(place.x - v.eye[0]), static_cast<float>(place.y - v.eye[1]), static_cast<float>(place.z - v.eye[2])});
}
// How far outside the view a place is, units: the most it lies past one of its sides. Below nothing: inside.
float outside(const EnhancedView& v, float3 p) {
    const float left = v.ray.y, right = v.ray.x * static_cast<float>(v.width) + v.ray.y;
    const float top = v.ray.w, bottom = v.ray.z * static_cast<float>(v.height) + v.ray.w;
    // A side through the eye at `edge` a unit of distance: a place is past it by the side's own square distance.
    const auto past = [&p](float at, float edge, float way) { return way * (at + p.z * edge) / std::sqrt(1.0f + edge * edge); };
    return std::max({past(p.x, left, -1.0f), past(p.x, right, 1.0f), past(p.y, top, 1.0f), past(p.y, bottom, -1.0f), p.z});
}

bool sound(const Lamp& l) {
    return finite(l.centre) && finite(l.light) && finite(l.axis) && std::isfinite(l.reach) && std::isfinite(l.radius) && l.reach > kPbrLampNear &&
           pbr_luminance(max(l.light, float3())) > 0.0f;
}
float3 way_of(const Lamp& l) { return dot(l.axis, l.axis) > 1e-12f ? normalize(l.axis) : float3(0.0f, -1.0f, 0.0f); }

// The sides of a lamp's cube: along, right and down (shadow_core.hlsli pbr_cube_place).
struct Side {
    float3 along, right, down;
};
constexpr std::array<Side, kPbrLampFaces> kSides{{{{1, 0, 0}, {0, 0, -1}, {0, -1, 0}},
                                                  {{-1, 0, 0}, {0, 0, 1}, {0, -1, 0}},
                                                  {{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},
                                                  {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}},
                                                  {{0, 0, 1}, {1, 0, 0}, {0, -1, 0}},
                                                  {{0, 0, -1}, {-1, 0, 0}, {0, -1, 0}}}};
constexpr float kSideCorner = 0.97f;     // radians from a side's middle to its corner, its edge with it

// Whether a lamp lights anything through a side.
bool reaches(const Lamp& l, const Side& side) {
    if (l.cone_outer <= -1.0f) {
        return true;
    }
    return std::acos(std::clamp(dot(way_of(l), side.along), -1.0f, 1.0f)) < std::acos(std::clamp(l.cone_outer, -1.0f, 1.0f)) + kSideCorner;
}

}  // namespace

EnhancedChoices EnhancedChoices::handheld() {
    EnhancedChoices c;
    c.sun_side = 1024;
    c.sun_bits = 16;
    c.lamp_side = 256;
    c.taps = {6, 8, 2, 4};
    return c;
}
EnhancedChoices EnhancedChoices::phone() {
    EnhancedChoices c = handheld();
    c.sun_in_turn = true;
    c.taps = {4, 4, 2, 4};
    c.occlusion_steps = 4;
    c.reflections = false;
    c.whole = true;
    return c;
}

float4 eye_ray(std::uint32_t width, std::uint32_t height, float half_width, float half_height, float2 offset) {
    const float x = 2.0f * half_width / static_cast<float>(width), y = 2.0f * half_height / static_cast<float>(height);
    return {x, -half_width + offset.x * x, -y, half_height - offset.y * y};
}

// ---- The sun's maps.

std::uint32_t SunMaps::plan(const EnhancedView& v, const StageLight::Sun& sun, const EnhancedChoices& c, bool again, const EnhancedFaults& faults) {
    toward_ = sun.toward;
    if (faults.sun_with_camera) {
        // Planted: the sun leans with the camera's own right.
        toward_ = normalize(sun.toward + v.view[0] * 0.05f);
    }
    const PbrFrameOf axes = pbr_frame_of(toward_);
    const auto put = [](double (&to)[3], float3 from) {
        const double l = std::sqrt(double{from.x} * from.x + double{from.y} * from.y + double{from.z} * from.z);
        to[0] = from.x / l, to[1] = from.y / l, to[2] = from.z / l;
    };
    put(right_, axes.t), put(up_, axes.b), put(away_, -toward_);

    const double tx = 0.5 * std::fabs(v.ray.x) * v.width, ty = 0.5 * std::fabs(v.ray.z) * v.height;
    const double k2 = tx * tx + ty * ty;
    std::uint32_t draw = 0;
    for (std::uint32_t n = 0; n < kPbrSunMaps; ++n) {
        Map& m = map_[n];
        const bool its_turn = !c.sun_in_turn || n == 0 || (turn_ % 2 == 0 && 1 + turn_ / 2 % (kPbrSunMaps - 1) == n);
        if (m.made && !again && !its_turn) {
            continue;
        }
        // The smallest ball about the view between two distances: its middle lies on the look, so it is the same size and
        // as far off whichever way the camera turns.
        const double from = kEnds[n] * c.sun_reach, to = kEnds[n + 1] * c.sun_reach;
        double middle = 0.5 * (from + to) * (1.0 + k2);
        double radius = 0.5 * std::sqrt((to - from) * (to - from) + 2.0 * (to * to + from * from) * k2 + (to + from) * (to + from) * k2 * k2);
        if (middle > to) {
            middle = to;
            radius = to * std::sqrt(k2);
        }
        radius *= c.sun_in_turn && n > 0 ? kHeldWider : 1.0;
        // A lens that goes wider does it by steps, or every texel would change size with it.
        radius = std::exp2(std::ceil(std::log2(radius) * 8.0) / 8.0);
        const double size = 2.0 * radius * c.sun_side / (c.sun_side - kEdgeTexels), texel = size / c.sun_side;
        const double back[3] = {v.view[2].x, v.view[2].y, v.view[2].z};
        const double centre[3] = {v.eye[0] - middle * back[0], v.eye[1] - middle * back[1], v.eye[2] - middle * back[2]};
        const auto whole = [&](double at) { return faults.sun_unsnapped ? at : std::floor(at / texel) * texel; };
        const double before = radius + c.sun_casters;
        m.across = whole(dot3(right_, centre) - 0.5 * size);
        m.down = whole(dot3(up_, centre) + 0.5 * size);
        m.away = whole(dot3(away_, centre) - before);
        m.size = size;
        m.deep = before + radius + texel;
        m.side = c.sun_side;
        m.made = true;
        draw |= 1u << n;
    }
    ++turn_;
    return draw;
}

void SunMaps::rows(const EnhancedView& v, std::uint32_t n, float4 (&out)[3]) const {
    const Map& m = map_[n];
    const auto row = [&v](const double (&way)[3], double by, double from) {
        const auto along = [&](float3 r) { return static_cast<float>((way[0] * r.x + way[1] * r.y + way[2] * r.z) * by); };
        return float4(along(v.view[0]), along(v.view[1]), along(v.view[2]), static_cast<float>((dot3(way, v.eye) - from) * by));
    };
    out[0] = row(right_, 1.0 / m.size, m.across);
    out[1] = row(up_, -1.0 / m.size, m.down);
    out[2] = row(away_, 1.0 / m.deep, m.away);
}

// ---- The lamps'.

std::uint32_t LampMaps::slot_of(std::uint64_t id) const {
    const auto at = std::find_if(slots_.begin(), slots_.end(), [id](const Slot& s) { return s.used && s.id == id; });
    return static_cast<std::uint32_t>(at - slots_.begin());
}

std::vector<LampMaps::Seen> LampMaps::plan(const EnhancedView& v, std::span<const Lamp> lamps, const EnhancedChoices& c, bool cut, std::vector<LampDraw>& draws,
                                           const EnhancedFaults& faults) {
    if (faults.lamps_unbounded && slots_.size() < lamps.size()) {
        slots_.resize(lamps.size());
    }
    std::vector<Seen> seen;
    std::vector<float> size(lamps.size(), 0.0f);
    for (std::uint32_t n = 0; n < lamps.size(); ++n) {
        const Lamp& l = lamps[n];
        if (!sound(l)) {
            continue;
        }
        const float3 at = to_eye(v, l.centre);
        const float visible = saturate(1.0f - outside(v, at) / l.reach);
        if (visible > 0.0f) {
            const float near_ = std::max(l.radius, 0.1f * l.reach), d2 = std::max(dot(at, at), near_ * near_);
            size[n] = l.reach / std::sqrt(d2);
            seen.push_back({n, pbr_luminance(max(l.light, float3())) / d2 * visible});
        }
    }
    const auto first = [&lamps](const Seen& a, const Seen& b) { return a.score != b.score ? a.score > b.score : lamps[a.lamp].id < lamps[b.lamp].id; };

    // Who is to have a map.
    std::vector<Seen> asks;
    for (Seen s : seen) {
        if (lamps[s.lamp].shadowed) {
            const std::uint32_t slot = slot_of(lamps[s.lamp].id);
            s.score *= slot < slots_.size() && slots_[slot].wanted && !cut ? kKeeps : 1.0f;
            asks.push_back(s);
        }
    }
    std::sort(asks.begin(), asks.end(), first);
    if (asks.size() > slots_.size()) {
        asks.resize(slots_.size());
    }
    for (Slot& s : slots_) {
        s.wanted = std::any_of(asks.begin(), asks.end(), [&](const Seen& a) { return s.used && lamps[a.lamp].id == s.id; });
    }
    const float step = cut ? 1.0f : saturate(v.seconds / kShadeSeconds);
    for (Slot& s : slots_) {
        if (s.used) {
            s.shade = saturate(s.shade + (s.wanted ? step : -step));
            const bool burns = std::any_of(seen.begin(), seen.end(), [&](const Seen& n) { return lamps[n.lamp].id == s.id; });
            if (!s.wanted && (s.shade <= 0.0f || !burns)) {
                s = Slot{};
            }
        }
    }
    for (const Seen& a : asks) {
        if (slot_of(lamps[a.lamp].id) == slots_.size()) {
            // A new one waits until a shadow that goes has gone.
            const auto free_ = std::find_if(slots_.begin(), slots_.end(), [](const Slot& s) { return !s.used; });
            if (free_ == slots_.end()) {
                break;
            }
            *free_ = Slot{};
            free_->id = lamps[a.lamp].id;
            free_->used = free_->wanted = true;
            free_->shade = step;
        }
    }

    // What has to be drawn again.
    for (const Seen& n : seen) {
        const Lamp& l = lamps[n.lamp];
        const std::uint32_t slot = slot_of(l.id);
        if (slot == slots_.size()) {
            continue;
        }
        Slot& s = slots_[slot];
        // As many texels as it is large in the picture, with room between one size and the next so that it does not go back
        // and forth.
        const float most = !s.made ? 0.45f : s.tile >= 1.0f ? 0.4f : 0.5f, some = !s.made ? 0.18f : s.tile >= 0.5f ? 0.16f : 0.2f;
        const float tile = size[n.lamp] >= most ? 1.0f : size[n.lamp] >= some ? 0.5f : 0.25f;
        const Lamp& was = s.drawn;
        if (s.made && s.tile == tile && same(was.centre, l.centre) && was.reach == l.reach && same(was.axis, l.axis) && was.cone_outer == l.cone_outer &&
            was.casters == l.casters) {
            continue;
        }
        s.tile = tile;
        s.drawn = l;
        s.made = true;
        const float3 centre = to_eye(v, l.centre);
        const float far_ = std::max(l.reach, kPbrLampNear * 2.0f), scale = far_ / (far_ - kPbrLampNear);
        const auto row = [&](float3 way, float by, float add) {
            const float3 e = turned(v, way);
            return float4(e.x * by, e.y * by, e.z * by, add - dot(e, centre) * by);
        };
        for (std::uint32_t face = 0; face < kPbrLampFaces; ++face) {
            if (reaches(l, kSides[face])) {
                const float2 at = pbr_lamp_tile((faults.lamp_tiles_overlap ? slot / 2 : slot) + 1, face);
                draws.push_back({slot,
                                 face,
                                 static_cast<std::uint32_t>(at.x) * c.lamp_side,
                                 static_cast<std::uint32_t>(at.y) * c.lamp_side,
                                 static_cast<std::uint32_t>(static_cast<float>(c.lamp_side) * tile),
                                 {row(kSides[face].right, kPbrLampFace, 0.0f), row(kSides[face].down, -kPbrLampFace, 0.0f),
                                  row(kSides[face].along, scale, -scale * kPbrLampNear), row(kSides[face].along, 1.0f, 0.0f)}});
            }
        }
    }
    std::sort(seen.begin(), seen.end(), first);
    if (seen.size() > kPbrLampsMost) {
        seen.resize(kPbrLampsMost);
    }
    return seen;
}

std::string lamp_atlas_fault(std::span<const PbrLamp> lamps, std::span<const LampDraw> draws, std::uint32_t side) {
    const AtlasSize atlas = lamp_atlas_size(side);
    std::vector<std::uint32_t> slots;
    for (const PbrLamp& l : lamps) {
        if (l.map != 0) {
            slots.push_back(l.map - 1);
        }
    }
    std::sort(slots.begin(), slots.end());
    if (std::adjacent_find(slots.begin(), slots.end()) != slots.end()) {
        return "two lamps have one map";
    }
    if (slots.size() > kPbrLampMaps || (!slots.empty() && slots.back() >= kPbrLampMaps)) {
        return std::to_string(slots.size()) + " lamps have a map, the last number " + std::to_string(slots.back()) + " of " + std::to_string(kPbrLampMaps);
    }
    for (std::size_t n = 0; n < draws.size(); ++n) {
        const LampDraw& a = draws[n];
        if (a.side == 0 || a.x + a.side > atlas.width || a.y + a.side > atlas.height || a.slot >= kPbrLampMaps) {
            return "a lamp's side lies past the atlas";
        }
        for (std::size_t k = n + 1; k < draws.size(); ++k) {
            const LampDraw& b = draws[k];
            if (a.x < b.x + b.side && b.x < a.x + a.side && a.y < b.y + b.side && b.y < a.y + a.side) {
                return "lamps " + std::to_string(a.slot) + " and " + std::to_string(b.slot) + " draw on one place";
            }
        }
    }
    return {};
}

// ---- The frame.

std::vector<std::byte> EnhancedFrame::bytes() const {
    std::vector<std::byte> out(frame.lamp_tiles.w + tiles.size() * sizeof(uint4));
    std::memcpy(out.data(), &frame, sizeof frame);
    if (!lamps.empty()) {
        std::memcpy(out.data() + frame.lamp_tiles.z, lamps.data(), lamps.size() * sizeof(PbrLamp));
    }
    if (!tiles.empty()) {
        std::memcpy(out.data() + frame.lamp_tiles.w, tiles.data(), tiles.size() * sizeof(uint4));
    }
    return out;
}

void EnhancedPbr::choose(const EnhancedChoices& choices) {
    choices_ = choices;
    forget();
}
void EnhancedPbr::forget() {
    sun_ = {};
    lamps_ = {};
    before_ = false;
}

EnhancedFrame EnhancedPbr::plan(const EnhancedView& v, const EnhancedStage& stage, std::span<const Lamp> lamps, const EnhancedFaults& faults) {
    EnhancedFrame out;
    const bool sized = v.width == width_ && v.height == height_;
    const bool cut = !before_ || v.shot != shot_;
    out.history = before_ && sized && v.number == number_ + 1 && (!cut || faults.keeps_history);
    const CelestialPhase phase = stage.now->now();
    const StageLight::Sun& sun = stage.light->sun();

    PbrFrame& f = out.frame;
    f.ray = v.ray;
    f.depth = v.depth;
    f.stage[0] = {v.view[0].x, v.view[1].x, v.view[2].x, static_cast<float>(v.eye[0])};
    f.stage[1] = {v.view[0].y, v.view[1].y, v.view[2].y, static_cast<float>(v.eye[1])};
    f.stage[2] = {v.view[0].z, v.view[1].z, v.view[2].z, static_cast<float>(v.eye[2])};
    f.probes = {static_cast<float>(v.eye[0]), static_cast<float>(v.eye[1]), static_cast<float>(v.eye[2]), 0.0f};
    f.size = {v.width, v.height, (v.width + 1) / 2, (v.height + 1) / 2};
    f.number = v.number;
    f.shot = static_cast<std::uint32_t>(v.shot);
    f.flags = out.history ? kPbrHistory : 0u;

    if (sun.body != kNoSun && pbr_luminance(sun.illuminance * phase.light) > 0.0f) {
        const std::uint32_t draw = sun_.plan(v, sun, choices_, cut || !sized || !same(sun.toward, toward_), faults);
        toward_ = sun.toward;
        for (std::uint32_t n = 0; n < kPbrSunMaps; ++n) {
            float4 rows[3];
            sun_.rows(v, n, rows);
            std::copy(std::begin(rows), std::end(rows), f.map + n * 3);
            const SunMaps::Map& m = sun_.map(n);
            f.map_size[n] = {static_cast<float>(m.size / m.side), static_cast<float>(m.deep), 1.0f / static_cast<float>(m.side), 0.0f};
            if ((draw >> n & 1u) != 0) {
                const auto clip = [](float4 r, float way) { return float4(r.x * 2.0f * way, r.y * 2.0f * way, r.z * 2.0f * way, (r.w * 2.0f - 1.0f) * way); };
                out.sun.push_back({n, {clip(rows[0], 1.0f), clip(rows[1], -1.0f), rows[2], {0.0f, 0.0f, 0.0f, 1.0f}}});
            }
        }
        const float3 in_eye = StageLight::to_eye(v.view, sun_.toward()), light = sun.illuminance * phase.light / 100.0f;
        f.sun = {in_eye.x, in_eye.y, in_eye.z, std::tan(sun.angular_radius)};
        f.sun_light = {light.x, light.y, light.z, 0.0f};
        f.flags |= kPbrSunMapped;
    } else {
        sun_ = {};
        f.sun = {0.0f, 1.0f, 0.0f, 0.0f};
    }

    if (stage.sky_levels > 0) {
        f.flags |= kPbrHasSky;
        // The eye's own axes in the sky's space: the rows that take an eye's way there are across them.
        const Celestial& record = stage.now->record();
        const float3 x = stage_to_sky(record, v.view[0]), y = stage_to_sky(record, v.view[1]), z = stage_to_sky(record, v.view[2]);
        f.sky_turn[0] = {x.x, y.x, z.x, 0.0f};
        f.sky_turn[1] = {x.y, y.y, z.y, 0.0f};
        f.sky_turn[2] = {x.z, y.z, z.z, 0.0f};
        f.sky.x = stage.now->sky_scale() / 100.0f;
        f.sky.y = static_cast<float>(stage.sky_levels);
    }
    if (stage.probes != nullptr) {
        f.flags |= kPbrHasProbes;
        // Baked in cd/m2 under the stage's own light.
        f.sky.z = phase.sky / 100.0f;
        f.bodies = {phase.light.x / 100.0f, phase.light.y / 100.0f, phase.light.z / 100.0f, 0.0f};
    }
    f.taps = choices_.taps;
    f.occlusion = {choices_.occlusion_reach, choices_.occlusion_widest, static_cast<float>(choices_.occlusion_slices), static_cast<float>(choices_.occlusion_steps)};
    f.reflection = {choices_.reflection_reach, 0.03f, 0.45f, 0.65f};
    if (choices_.reflections && !choices_.whole && out.history) {
        f.flags |= kPbrReflects;
    }

    // The lamps and their tiles.
    const uint2 tiles{(v.width + kPbrLampTile - 1) / kPbrLampTile, (v.height + kPbrLampTile - 1) / kPbrLampTile};
    out.tiles.assign(std::size_t{tiles.x} * tiles.y, {});
    uint2 first = tiles, last{0, 0};
    for (const LampMaps::Seen& s : lamps_.plan(v, lamps, choices_, cut, out.faces, faults)) {
        const Lamp& l = lamps[s.lamp];
        const float3 at = to_eye(v, l.centre);
        PbrLamp g{};
        g.centre = at;
        g.radius = std::max(l.radius, 0.0f);
        g.light = max(l.light, float3());
        g.reach = l.reach;
        g.axis = turned(v, way_of(l));
        g.cone = l.cone_outer;
        g.cone_over = 1.0f / std::max(l.cone_inner - l.cone_outer, 1e-3f);
        if (const std::uint32_t slot = lamps_.slot_of(l.id); slot < lamps_.slots().size()) {
            g.map = slot + 1;
            g.tile = lamps_.slots()[slot].tile;
            g.shade = lamps_.slots()[slot].shade;
        }
        const auto bit = static_cast<std::uint32_t>(out.lamps.size());
        out.lamps.push_back(g);
        // The part of the picture its ball can show in: all of it where the ball comes to the eye.
        float4 part{0.0f, 0.0f, static_cast<float>(v.width), static_cast<float>(v.height)};
        const float d = -at.z;
        if (d - l.reach > 1.0f) {
            const auto most = [&](float x) { return x + l.reach > 0.0f ? (x + l.reach) / (d - l.reach) : (x + l.reach) / (d + l.reach); };
            part = {(-most(-at.x) - v.ray.y) / v.ray.x, (most(at.y) - v.ray.w) / v.ray.z, (most(at.x) - v.ray.y) / v.ray.x, (-most(-at.y) - v.ray.w) / v.ray.z};
        }
        if (part.z < 0.0f || part.w < 0.0f || part.x >= static_cast<float>(v.width) || part.y >= static_cast<float>(v.height)) {
            continue;
        }
        const auto tile_of = [](float pixel, uint count) {
            return static_cast<std::uint32_t>(std::clamp(std::floor(pixel / static_cast<float>(kPbrLampTile)), 0.0f, static_cast<float>(count - 1)));
        };
        const uint2 a{tile_of(part.x, tiles.x), tile_of(part.y, tiles.y)}, b{tile_of(part.z, tiles.x), tile_of(part.w, tiles.y)};
        for (uint y = a.y; y <= b.y; ++y) {
            for (uint x = a.x; x <= b.x; ++x) {
                uint4& list = out.tiles[std::size_t{y} * tiles.x + x];
                (bit < 32 ? list.x : bit < 64 ? list.y : bit < 96 ? list.z : list.w) |= 1u << (bit % 32);
            }
        }
        first = {std::min(first.x, a.x), std::min(first.y, a.y)};
        last = {std::max(last.x, b.x + 1), std::max(last.y, b.y + 1)};
    }
    if (last.x > 0) {
        out.lamp_first = {first.x * kPbrLampTile, first.y * kPbrLampTile};
        out.lamp_pixels = {std::min(last.x * kPbrLampTile, v.width) - out.lamp_first.x, std::min(last.y * kPbrLampTile, v.height) - out.lamp_first.y};
    }
    f.lamps = static_cast<std::uint32_t>(out.lamps.size());
    f.lamp_tiles = {tiles.x, tiles.y, static_cast<std::uint32_t>(sizeof(PbrFrame)), static_cast<std::uint32_t>(sizeof(PbrFrame) + out.lamps.size() * sizeof(PbrLamp))};

    before_ = true;
    shot_ = v.shot;
    number_ = v.number;
    width_ = v.width;
    height_ = v.height;
    return out;
}

}  // namespace galaxy::pbr
