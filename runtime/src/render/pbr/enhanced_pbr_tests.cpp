// SPDX-License-Identifier: GPL-3.0-only
// The enhanced picture, by the shaders' own arithmetic (galaxy/render/pbr/enhanced_pbr.h includes their text) and by the
// plan the renderer walks (sky_post_gpu.h). Each rule is held twice: the picture as it is passes, and one with a fault
// planted in it is refused.
#include "pbr_tests.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <random>

#include "galaxy/render/pbr/enhanced_pbr.h"
#include "galaxy/render/pbr/sky_post_gpu.h"

using namespace galaxy::pbr;

namespace pbr_tests {
namespace {

float length2(float3 v) { return dot(v, v); }

// ---- A stage with a sun, a planet's shine and no sky, and a camera in it.
struct Stage {
    Celestial record{};
    StageSky sky{};
    std::optional<StageLight> light;
    CelestialState now;

    explicit Stage(float3 sun = {0.35f, 0.8f, 0.3f}) {
        record.body_count = 2;
        record.body[0] = {normalize(sun), 0.00465f, {90000.0f, 84000.0f, 76000.0f}, CelestialKind::Sun, kNoSkyMesh, {}};
        record.body[1] = {normalize(float3(-0.5f, 0.6f, -0.6f)), 0.3f, {900.0f, 1200.0f, 2400.0f}, CelestialKind::PlanetShine, kNoSkyMesh, {}};
        record.sky_rotation[0] = {0.0f, 0.0f, 1.0f, 0.0f};
        record.sky_rotation[1] = {0.0f, 1.0f, 0.0f, 0.0f};
        record.sky_rotation[2] = {-1.0f, 0.0f, 0.0f, 0.0f};
        record.sky_scale = 800.0f;
        record.exposure_low = 200.0f;
        record.exposure_high = 4000.0f;
        record.phase_count = 1;
        record.phase[0] = {{0.5f, 0.25f, 0.25f}, 0.5f, 100.0f, 1000.0f, 1, 0};
        sky.sun = 0;
        std::string why;
        light = StageLight::resolve(record, sky, why);
        expect(light.has_value(), "the stage's light: " + why);
        now.load(record);
    }
    EnhancedStage enhanced() const { return {&*light, &now, nullptr, 0}; }
};

// Turned about the up axis by `yaw`, then down by `pitch`, radians.
EnhancedView view_at(const double (&eye)[3], float yaw, float pitch, std::uint32_t number, std::uint64_t shot = 1) {
    EnhancedView v;
    v.width = 1920, v.height = 1080;
    v.ray = eye_ray(v.width, v.height, 0.8f, 0.45f);
    v.depth = {0.0f, 4.0f, 0.0f, 1.0f};   // reversed, no farthest: the distance is four over the value
    const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    v.view[0] = {cy, 0.0f, sy};
    v.view[1] = {sy * sp, cp, -cy * sp};
    v.view[2] = {-sy * cp, sp, cy * cp};
    std::copy(std::begin(eye), std::end(eye), v.eye);
    v.number = number;
    v.shot = shot;
    v.seconds = 1.0f / 60.0f;
    return v;
}
float3 in_eye(const EnhancedView& v, float3 stage) {
    const float3 off{static_cast<float>(stage.x - v.eye[0]), static_cast<float>(stage.y - v.eye[1]), static_cast<float>(stage.z - v.eye[2])};
    return {dot(v.view[0], off), dot(v.view[1], off), dot(v.view[2], off)};
}
float3 way_in_eye(const EnhancedView& v, float3 way) { return StageLight::to_eye(v.view, way); }
float3 in_stage(const PbrFrame& f, float3 eye) { return pbr_rows(f.stage[0], f.stage[1], f.stage[2], eye); }

// ---- The sun's maps with no raster: what a texel of one holds, by the look of its middle along the light over a floor with
// a roof above it.
struct Roof {
    float floor_ = 0.0f;
    float height = 600.0f;
    float x0 = -300.0f, x1 = 300.0f, z0 = -900.0f, z1 = 900.0f;
    float turned = 0.31f;   // the roof's own turn, so that its edges lie across the texels
};
struct SunField {
    const PbrFrame* f;
    Roof roof;
    // A map's rows take the eye's space to it; this takes one of its texels back.
    float depth(uint m, int x, int y) const {
        const float side = 1.0f / f->map_size[m].z;
        if (x < 0 || y < 0 || x >= static_cast<int>(side) || y >= static_cast<int>(side)) {
            return 1.0f;
        }
        const float4 &r0 = f->map[m * 3], &r1 = f->map[m * 3 + 1], &r2 = f->map[m * 3 + 2];
        const double u = (x + 0.5) * f->map_size[m].z - r0.w, v = (y + 0.5) * f->map_size[m].z - r1.w, w = -static_cast<double>(r2.w);
        // The rows are square to one another: their transpose over their square lengths is their inverse.
        const auto over = [](const float4& r) { return 1.0 / (double{r.x} * r.x + double{r.y} * r.y + double{r.z} * r.z); };
        const double a = u * over(r0), b = v * over(r1), c = w * over(r2), d = over(r2);
        const double eye[3] = {r0.x * a + r1.x * b + r2.x * c, r0.y * a + r1.y * b + r2.y * c, r0.z * a + r1.z * b + r2.z * c};
        const double way[3] = {r2.x * d, r2.y * d, r2.z * d};
        const auto row = [&](const float4& r, const double (&p)[3], double add) { return r.x * p[0] + r.y * p[1] + r.z * p[2] + add; };
        const double at[3] = {row(f->stage[0], eye, f->stage[0].w), row(f->stage[1], eye, f->stage[1].w), row(f->stage[2], eye, f->stage[2].w)};
        const double go[3] = {row(f->stage[0], way, 0.0), row(f->stage[1], way, 0.0), row(f->stage[2], way, 0.0)};
        // Units of the map's whole depth from its depth 0.
        double best = (roof.floor_ - at[1]) / go[1];
        const double over_ = (roof.height - at[1]) / go[1];
        const double px = at[0] + go[0] * over_, pz = at[2] + go[2] * over_, cr = std::cos(roof.turned), sr = std::sin(roof.turned);
        const double qx = px * cr + pz * sr, qz = -px * sr + pz * cr;
        if (qx > roof.x0 && qx < roof.x1 && qz > roof.z0 && qz < roof.z1) {
            best = std::min(best, over_);
        }
        return static_cast<float>(std::clamp(best, 0.0, 1.0));
    }
    float4 four(uint m, float2 at) const {
        const float side = 1.0f / f->map_size[m].z;
        const int x = static_cast<int>(std::floor(at.x * side - 0.5f)), y = static_cast<int>(std::floor(at.y * side - 0.5f));
        return {depth(m, x, y), depth(m, x + 1, y), depth(m, x, y + 1), depth(m, x + 1, y + 1)};
    }
    float passes(uint m, float2 at, float ref) const {
        const float side = 1.0f / f->map_size[m].z, x = at.x * side - 0.5f, y = at.y * side - 0.5f;
        const float px = x - std::floor(x), py = y - std::floor(y);
        const float4 d = four(m, at);
        const auto lit = [ref](float v) { return ref <= v ? 1.0f : 0.0f; };
        return (lit(d.x) * (1.0f - px) + lit(d.y) * px) * (1.0f - py) + (lit(d.z) * (1.0f - px) + lit(d.w) * px) * py;
    }
};

// The most a place's shadow changes from one frame to the next while the camera goes by and turns, over places about the
// roof's shadow.
float shimmer(const EnhancedFaults& faults, float& dark, float& open) {
    const Stage stage;
    EnhancedPbr enhanced;
    const float3 sun = stage.light->sun().toward;
    std::vector<float3> places;
    for (int n = 0; n < 160; ++n) {
        const float across = -520.0f + 6.5f * static_cast<float>(n);
        places.push_back({across * 0.95f - sun.x / sun.y * 600.0f, 0.0f, across * 0.29f - sun.z / sun.y * 600.0f});
    }
    std::vector<float> before;
    float most = 0.0f;
    dark = 1.0f, open = 0.0f;
    for (std::uint32_t k = 0; k < 48; ++k) {
        const double eye[3] = {-700.0 + 0.37 * k, 420.0 + 0.11 * k, 900.0 - 0.23 * k};
        const EnhancedView v = view_at(eye, -0.55f + 0.0009f * static_cast<float>(k), 0.35f, k);
        const EnhancedFrame e = enhanced.plan(v, stage.enhanced(), {}, faults);
        const SunField field{&e.frame, {}};
        std::vector<float> seen;
        for (const float3& p : places) {
            // One turn for every pixel: what is left is the maps' own doing.
            seen.push_back(pbr_sun_shadow(field, e.frame, in_eye(v, p), way_in_eye(v, {0.0f, 1.0f, 0.0f}), {0.8f, 0.6f}).seen);
            dark = std::fmin(dark, seen.back());
            open = std::fmax(open, seen.back());
        }
        for (std::size_t n = 0; n < before.size(); ++n) {
            most = std::fmax(most, std::fabs(seen[n] - before[n]));
        }
        before = std::move(seen);
    }
    return most;
}

// What the passes of a frame take as the way to the sun, in the stage: its direction, each map's own, and the last steps'.
std::vector<float3> suns_of(const EnhancedView& v, const PbrFrame& f, const PostFrame* post) {
    const auto back = [&v](float3 eye) { return v.view[0] * eye.x + v.view[1] * eye.y + v.view[2] * eye.z; };
    std::vector<float3> out{back({f.sun.x, f.sun.y, f.sun.z})};
    for (uint m = 0; m < kPbrSunMaps; ++m) {
        const float4& r = f.map[m * 3 + 2];
        out.push_back(back(normalize({-r.x, -r.y, -r.z})));
    }
    if (post != nullptr) {
        out.push_back(back(post->sun_toward));
    }
    return out;
}

// The light a stage is lit by from outside: its sun; with none, its brightest wide body (Battlerock's planet, Melty
// Molten's upper sun of lava over its lower); a room none. The disc stays the sun's alone.
void the_key_light() {
    Stage stage;
    expect(key_of(stage.record) == 0u && stage.light->key().body == 0u && stage.light->key().kind == CelestialKind::Sun,
           "a stage with a sun is lit by it");
    Celestial molten = stage.record;
    molten.body[0] = {normalize(float3(0.0021f, 0.9999f, -0.0109f)), 1.265f, {262.0f, 82.6f, 162.0f}, CelestialKind::LavaSun, 0u, {}};
    molten.body[1] = {normalize(float3(-0.0164f, -0.9998f, 0.0099f)), 1.553f, {303.0f, 47.7f, 1.13f}, CelestialKind::LavaSun, 1u, {}};
    StageSky none = stage.sky;
    none.sun = kNoSun;
    std::string why;
    const std::optional<StageLight> lit = StageLight::resolve(molten, none, why);
    expect(lit.has_value(), "a stage of two suns of lava: " + why);
    if (lit) {
        const StageLight::Sun& key = lit->key();
        expect(key.body == 0u && key.kind == CelestialKind::LavaSun, "the brighter of the two, overhead");
        expect(key.toward.y > 0.99f && key.angular_radius == 1.265f && key.illuminance.x == 262.0f, "with its way, its size and its light");
        expect(lit->sun().body == kNoSun && lit->sun().illuminance.x == 0.0f, "and no disc");
        expect(key.both_ways && opposite_of(molten, 0u) == 1u, "the other stands across from it: each surface by the one it faces");
    }
    Celestial beside = molten;
    beside.body[1].toward = normalize(float3(0.3f, -0.95f, 0.0f));
    expect(opposite_of(beside, 0u) == kNoSun, "planted: a second one 17 degrees off the line is not across from it");
    beside = molten;
    beside.body[1].illuminance = {0.0f, 0.0f, 0.0f};
    expect(opposite_of(beside, 0u) == kNoSun, "planted: nor is one with no light");
    expect(!stage.light->key().both_ways, "a sun has no other");
    std::swap(molten.body[0].illuminance, molten.body[1].illuminance);
    expect(key_of(molten) == 1u, "planted: the lower one brighter, it is the one");
    Celestial planet = molten;
    planet.body_count = 1;
    planet.body[0] = {normalize(float3(0.4926f, 0.7256f, 0.4805f)), 1.016f, {201.0f, 127.0f, 27.4f}, CelestialKind::PlanetShine, 0u, {}};
    expect(key_of(planet) == 0u, "Battlerock: its planet");
    planet.body[0].illuminance = {NAN, NAN, NAN};
    expect(key_of(planet) == kNoSun, "planted: a light that is no number lights nothing");
    Celestial room = stage.record;
    room.body_count = 0;
    room.flags = kCelestialInterior;
    expect(key_of(room) == kNoSun, "a room has none");
    Celestial moon = stage.record;
    moon.body[0].kind = CelestialKind::Moon;
    moon.body[0].illuminance = {0.5f, 0.5f, 0.6f};
    expect(key_of(moon) == 0u, "a moon is a sun, however dim beside a planet");
}

void the_suns_shadow() {
    float dark = 1.0f, open = 0.0f;
    const float still = shimmer({}, dark, open);
    expect(dark == 0.0f && open == 1.0f, "the places lie in the shadow and out of it");
    expect(still <= 0.005f, "a shadow stands still while the camera goes by: a place changes by " + std::to_string(still));
    EnhancedFaults faults;
    faults.sun_unsnapped = true;
    const float swims = shimmer(faults, dark, open);
    expect(swims > 0.03f, "planted: maps that follow the eye by parts of a texel are seen: " + std::to_string(swims));

    // One sun, whatever the camera does.
    const Stage stage;
    int views = 0, refused = 0;
    for (const bool planted : {false, true}) {
        EnhancedPbr enhanced;
        faults = {};
        faults.sun_with_camera = planted;
        for (std::uint32_t k = 0; k < 90; ++k) {
            const double eye[3] = {40.0 * k, 300.0, -25.0 * k};
            const EnhancedView v = view_at(eye, 0.07f * static_cast<float>(k), -0.6f + 0.013f * static_cast<float>(k), k);
            const EnhancedFrame e = enhanced.plan(v, stage.enhanced(), {}, faults);
            const char* why = stage.light->fault(suns_of(v, e.frame, nullptr));
            planted ? refused += why != nullptr : views += why == nullptr;
        }
    }
    expect(views == 90, "every map of every view is about the stage's one sun: " + std::to_string(views) + " of 90");
    expect(refused == 90, "planted: a sun that turns with the camera is refused in every view: " + std::to_string(refused));

    // The edge is as wide as the sun over the roof's height, lies where the roof's does, and goes smoothly from map to map.
    EnhancedPbr enhanced;
    const double eye[3] = {-700.0, 420.0, 900.0};
    const EnhancedView v = view_at(eye, -0.55f, 0.35f, 0);
    const EnhancedFrame e = enhanced.plan(v, stage.enhanced(), {});
    const SunField field{&e.frame, {}};
    int in_one = 0, places = 0;
    for (std::uint32_t y = 4; y < v.height; y += 36) {
        for (std::uint32_t x = 4; x < v.width; x += 48) {
            for (const float away : {30.0f, 500.0f, 1700.0f, 5200.0f, 15900.0f}) {
                const float3 at = pbr_ray(v.ray, {static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f}) * away;
                const uint due = away < 16000.0f / 27 ? 0u : away < 16000.0f / 9 ? 1u : away < 16000.0f / 3 ? 2u : 3u;
                in_one += pbr_map_out(pbr_on_map(e.frame, due, at)) <= 1.0f ? 1 : 0;
                ++places;
            }
        }
    }
    expect(in_one == places, "each map covers its part of the view: " + std::to_string(places - in_one) + " places of " + std::to_string(places) + " left out");
    float jump = 0.0f, wide = 0.0f, last = -1.0f;
    for (int n = 0; n < 4000; ++n) {
        const float3 p{-700.0f + 4.0f * static_cast<float>(n), 0.0f, 900.0f - 3.0f * static_cast<float>(n)};
        const PbrShadow s = pbr_sun_shadow(field, e.frame, in_eye(v, p), way_in_eye(v, {0.0f, 1.0f, 0.0f}), {1.0f, 0.0f});
        // The open floor is lit in every map and between any two.
        const bool clear = length2(p) > 4.0e6f;
        jump = clear && last >= 0.0f ? std::fmax(jump, std::fabs(s.seen - last)) : jump;
        last = clear ? s.seen : -1.0f;
        wide = std::fmax(wide, s.wide);
    }
    expect(jump == 0.0f, "an open floor has no seam where one map goes over to the next: " + std::to_string(jump));
    const float sun_high = stage.light->sun().toward.y;
    expect(wide > 0.5f * 600.0f / sun_high * std::tan(0.00465f), "the edge widens with the roof's height: " + std::to_string(wide) + " units");
    std::printf("the sun's shadow: a place changes by at most %.4f as the camera goes by (%.3f unsnapped); 90 views, one sun\n", still, swims);
}

// ---- The lamps.
std::vector<Lamp> lamps_about(std::uint32_t count, std::uint32_t seed) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> one(0.0f, 1.0f);
    std::vector<Lamp> out;
    for (std::uint32_t n = 0; n < count; ++n) {
        Lamp l;
        l.id = 1000 + n;
        l.centre = {one(random) * 4000.0f - 2000.0f, one(random) * 400.0f, one(random) * -5000.0f};
        l.radius = 4.0f + 30.0f * one(random);
        l.light = float3(one(random), one(random), one(random)) * 4.0e5f;
        l.reach = 300.0f + 900.0f * one(random);
        if (n % 5 == 0) {
            l.axis = normalize(float3(one(random) - 0.5f, -1.0f, one(random) - 0.5f));
            l.cone_outer = 0.7f;
            l.cone_inner = 0.85f;
        }
        l.casters = n;
        out.push_back(l);
    }
    return out;
}

void the_lamps_maps() {
    const Stage stage;
    const double eye[3] = {0.0, 200.0, 0.0};
    const std::vector<Lamp> many = lamps_about(200, 3);

    const auto first_frame = [&](std::span<const Lamp> lamps, const EnhancedFaults& faults) {
        EnhancedPbr enhanced;
        return enhanced.plan(view_at(eye, 0.0f, 0.0f, 0), stage.enhanced(), lamps, faults);
    };
    const EnhancedFrame e = first_frame(many, {});
    const std::uint32_t side = EnhancedChoices{}.lamp_side;
    const auto mapped = std::count_if(e.lamps.begin(), e.lamps.end(), [](const PbrLamp& l) { return l.map != 0; });
    expect(mapped == kPbrLampMaps && e.lamps.size() == kPbrLampsMost, "sixteen of two hundred lamps have a shadow, and 128 light: " + std::to_string(mapped));
    expect(lamp_atlas_fault(e.lamps, e.faces, side).empty(), "no two of their sides lie on one place: " + lamp_atlas_fault(e.lamps, e.faces, side));
    EnhancedFaults faults;
    faults.lamps_unbounded = true;
    const EnhancedFrame unbounded = first_frame(many, faults);
    const std::string too_many = lamp_atlas_fault(unbounded.lamps, unbounded.faces, side);
    expect(!too_many.empty(), "planted: a shadow for every lamp is refused: " + too_many);
    faults = {};
    faults.lamp_tiles_overlap = true;
    const EnhancedFrame over = first_frame(many, faults);
    const std::string on_one = lamp_atlas_fault(over.lamps, over.faces, side);
    expect(on_one.find("one place") != std::string::npos, "planted: two lamps on one place are refused: " + on_one);

    // The same lamps in any order have the same maps: by what they show, then by their names.
    std::vector<Lamp> shuffled = many;
    std::shuffle(shuffled.begin(), shuffled.end(), std::mt19937(9));
    const EnhancedFrame again = first_frame(shuffled, {});
    expect(again.bytes() == e.bytes() && again.faces.size() == e.faces.size(), "the maps do not hang on the order the lamps are told in");
    // The sixteen are those that show the most.
    float least_mapped = 1e30f, most_other = 0.0f;
    EnhancedPbr ranked;
    ranked.plan(view_at(eye, 0.0f, 0.0f, 0), stage.enhanced(), many);
    for (const PbrLamp& l : e.lamps) {
        const float d2 = std::fmax(dot(l.centre, l.centre), std::fmax(l.radius, 0.1f * l.reach) * std::fmax(l.radius, 0.1f * l.reach));
        const float shows = pbr_luminance(l.light) / d2;
        l.map != 0 ? least_mapped = std::fmin(least_mapped, shows) : most_other = std::fmax(most_other, shows);
    }
    // One half out of the view counts for less than its light alone, so the two meet but do not cross far.
    expect(least_mapped * 4.0f > most_other, "the lamps with a shadow are those that show the most");

    // A still scene draws its maps once; a lamp whose casters move draws its own again and no other.
    EnhancedPbr enhanced;
    std::vector<Lamp> live = lamps_about(12, 5);
    const std::size_t first = enhanced.plan(view_at(eye, 0.0f, 0.0f, 0), stage.enhanced(), live).faces.size();
    const std::size_t then = enhanced.plan(view_at(eye, 0.01f, 0.0f, 1), stage.enhanced(), live).faces.size();
    const PbrLamp* held = nullptr;
    const EnhancedFrame steady = enhanced.plan(view_at(eye, 0.02f, 0.0f, 2), stage.enhanced(), live);
    for (const PbrLamp& l : steady.lamps) {
        held = l.map != 0 && l.cone <= -1.0f ? &l : held;
    }
    expect(first > 30 && then == 0 && steady.faces.empty() && held != nullptr, "a still scene draws its lamps' maps once: " + std::to_string(first) + ", then " + std::to_string(then));
    if (held != nullptr) {
        const std::uint64_t id = enhanced.lamp_maps().slots()[held->map - 1].id;
        std::find_if(live.begin(), live.end(), [id](const Lamp& l) { return l.id == id; })->casters += 1000;
        const EnhancedFrame moved = enhanced.plan(view_at(eye, 0.02f, 0.0f, 3), stage.enhanced(), live);
        const bool own = std::all_of(moved.faces.begin(), moved.faces.end(), [held](const LampDraw& d) { return d.slot == held->map - 1; });
        expect(moved.faces.size() == kPbrLampFaces && own, "what moves by one lamp draws that lamp's six sides again and no other's");
    }
    // A seventeenth that shows a little more than the last of sixteen does not take its place; one that shows twice as
    // much does, and comes in over several frames.
    std::vector<Lamp> row;
    for (std::uint32_t n = 0; n < 17; ++n) {
        Lamp l;
        l.id = n + 1;
        l.centre = {static_cast<float>(n) * 60.0f - 500.0f, 200.0f, -2000.0f};
        l.light = {1.0e5f, 1.0e5f, 1.0e5f};
        l.reach = 600.0f;
        row.push_back(l);
    }
    row[16].light = row[16].light * 0.9f;
    EnhancedPbr kept;
    kept.plan(view_at(eye, 0.0f, 0.0f, 0), stage.enhanced(), row);
    const auto has = [&kept](std::uint64_t id) { return kept.lamp_maps().slot_of(id) < kPbrLampMaps; };
    expect(has(1) && !has(17), "the first sixteen have their shadows");
    row[16].light = row[0].light * 1.1f;
    for (std::uint32_t k = 1; k < 40; ++k) {
        kept.plan(view_at(eye, 0.0f, 0.0f, k), stage.enhanced(), row);
    }
    expect(!has(17), "one that shows a tenth more takes no shadow from another");
    row[16].light = row[0].light * 2.0f;
    float jump = 0.0f, last = 0.0f, shade = 0.0f;
    for (std::uint32_t k = 40; k < 100; ++k) {
        for (const PbrLamp& l : kept.plan(view_at(eye, 0.0f, 0.0f, k), stage.enhanced(), row).lamps) {
            if (l.map != 0 && kept.lamp_maps().slots()[l.map - 1].id == 17) {
                shade = l.shade;
            }
        }
        jump = std::fmax(jump, shade - last);
        last = shade;
    }
    expect(has(17) && shade == 1.0f && jump < 0.1f, "one that shows twice as much gets one, and it comes in smoothly: by " + std::to_string(jump) + " a frame at most");

    // Every place a lamp lights has its bit in its tile, and the part of the picture given is all of them.
    int lit = 0, missed = 0;
    for (std::uint32_t y = 16; y < 1080; y += 32) {
        for (std::uint32_t x = 16; x < 1920; x += 32) {
            for (const float away : {200.0f, 900.0f, 2500.0f, 4800.0f}) {
                const float3 at = pbr_ray(e.frame.ray, {static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f}) * away;
                const uint4& list = e.tiles[std::size_t{y / kPbrLampTile} * e.frame.lamp_tiles.x + x / kPbrLampTile];
                for (std::size_t n = 0; n < e.lamps.size(); ++n) {
                    const float3 to = e.lamps[n].centre - at;
                    if (pbr_lamp_falls(e.lamps[n], dot(to, to)) > 0.0f) {
                        const uint word = n < 32 ? list.x : n < 64 ? list.y : n < 96 ? list.z : list.w;
                        const bool inside = x >= e.lamp_first.x && y >= e.lamp_first.y && x < e.lamp_first.x + e.lamp_pixels.x && y < e.lamp_first.y + e.lamp_pixels.y;
                        ++lit;
                        missed += (word >> (n % 32) & 1u) != 0 && inside ? 0 : 1;
                    }
                }
            }
        }
    }
    expect(lit > 2000 && missed == 0, "each lamp is in the tiles it lights: " + std::to_string(missed) + " of " + std::to_string(lit) + " missed");

    // The renderer's rows for a side and the shader's own place on it are one.
    float off = 0.0f;
    int tried = 0;
    std::mt19937 random(21);
    std::uniform_real_distribution<float> one(-1.0f, 1.0f);
    const EnhancedView v = view_at(eye, 0.0f, 0.0f, 0);
    for (const LampDraw& d : e.faces) {
        const PbrLamp& l = *std::find_if(e.lamps.begin(), e.lamps.end(), [&d](const PbrLamp& n) { return n.map == d.slot + 1; });
        for (int n = 0; n < 40; ++n) {
            const float3 from = float3(one(random), one(random), one(random)) * (l.reach * 0.6f);
            const PbrCubePlace p = pbr_cube_place(from);
            if (p.face != d.face || p.along < 8.0f) {
                continue;
            }
            const float3 at = l.centre + way_in_eye(v, from);
            const auto by = [&at](const float4& r) { return r.x * at.x + r.y * at.y + r.z * at.z + r.w; };
            const float w = by(d.clip[3]), x = by(d.clip[0]) / w, y = by(d.clip[1]) / w, z = by(d.clip[2]) / w;
            const float px = static_cast<float>(d.x) + (x * 0.5f + 0.5f) * static_cast<float>(d.side), py = static_cast<float>(d.y) + (0.5f - y * 0.5f) * static_cast<float>(d.side);
            const float2 tile = pbr_lamp_tile(l.map, p.face);
            const float u = (tile.x + (0.5f + p.x * 0.5f * kPbrLampFace) * l.tile) * static_cast<float>(side), w2 = (tile.y + (0.5f + p.y * 0.5f * kPbrLampFace) * l.tile) * static_cast<float>(side);
            off = std::fmax(off, std::fmax(std::fabs(px - u), std::fabs(py - w2)));
            off = std::fmax(off, std::fabs(z - pbr_lamp_depth(l, p.along)) * 100.0f);
            ++tried;
        }
    }
    expect(tried > 300 && off < 0.05f, "a side is drawn where it is read: " + std::to_string(off) + " of a texel off");
    std::printf("the lamps: 16 of 200 with a shadow; %s; %s\n", too_many.c_str(), on_one.c_str());
}

// ---- The occlusion.
// A floor with a wall on it, or the floor alone, tilted about the eye.
struct Corner {
    float4 ray;
    float3 up;         // the floor's normal, the eye's space
    float3 foot;       // a place of the floor
    bool wall;
    float3 out;        // the wall's normal
    float3 place(float2 pixel, float) const {
        const float3 look = pbr_ray(ray, pixel);
        const float t = dot(foot, up) / dot(look, up);
        float best = t > 0.0f ? t : 1e7f;
        if (wall) {
            const float s = dot(foot, out) / dot(look, out);
            best = s > 0.0f ? std::fmin(best, s) : best;
        }
        return look * best;
    }
};
float seen_at(const Corner& c, float2 pixel, float3 n, float reach, float3* bent = nullptr) {
    float sum = 0.0f;
    float3 way;
    for (int k = 0; k < 16; ++k) {
        const PbrOcclusion o = pbr_occlusion(c, pixel, c.place(pixel, 0.0f), n, reach, 96.0f, 0.5f / std::fabs(c.ray.x) * 2.0f, (static_cast<float>(k) + 0.5f) / 16.0f,
                                             static_cast<float>(k * 7 % 16) / 16.0f, 2, 6);
        expect(o.seen >= 0.0f && o.seen <= 1.0f, "what a place sees is a share: " + std::to_string(o.seen));
        sum += o.seen;
        way = way + o.bent;
    }
    if (bent != nullptr) {
        *bent = normalize(way);
    }
    return sum / 16.0f;
}

void the_occlusion() {
    const float4 ray = eye_ray(960, 540, 0.8f, 0.45f);
    // A floor alone is wholly open however it is tilted.
    float least = 1.0f;
    for (const float tilt : {0.15f, 0.4f, 0.8f, 1.2f, 1.5f}) {
        const Corner open{ray, {0.0f, std::sin(tilt), std::cos(tilt)}, {0.0f, -150.0f, -600.0f}, false, {}};
        least = std::fmin(least, seen_at(open, {480.0f, 320.0f}, open.up, 250.0f));
    }
    expect(least > 0.995f, "a floor with nothing on it is open at every tilt: " + std::to_string(least));
    // By a wall a place sees half as much less, more the farther off it is, and the mean way it sees leans from the wall.
    const auto by_wall = [&ray](float away, float3* bent) {
        const Corner corner{ray, {0.0f, 1.0f, 0.0f}, {0.0f, -100.0f, -500.0f}, true, {0.0f, 0.0f, 1.0f}};
        const float2 pixel = pbr_pixel(ray, {0.0f, -100.0f, -500.0f + away});
        return seen_at(corner, pixel, corner.up, 250.0f, bent);
    };
    float3 bent;
    const float foot = by_wall(6.0f, &bent), some = by_wall(80.0f, nullptr), far_ = by_wall(400.0f, nullptr);
    expect(foot < 0.75f && foot > 0.4f && some > foot && far_ > 0.99f && far_ >= some,
           "a wall darkens its foot and not what is far from it: " + std::to_string(foot) + ", " + std::to_string(some) + ", " + std::to_string(far_));
    expect(bent.z > 0.2f && bent.y > 0.5f, "what the foot sees lies away from the wall");
    // Light between the near faces: a white corner is brighter than a black one and nothing is over the open.
    for (float seen = 0.0f; seen <= 1.0f; seen += 0.01f) {
        const float3 many = pbr_many_bounces(seen, {0.0f, 0.5f, 1.0f});
        expect(many.x >= seen - 1e-6f && many.y >= many.x - 1e-6f && many.z >= many.y - 0.02f && most_of(many) <= 1.0f, "the bounces add and stay a share");
    }
    expect(near(pbr_many_bounces(1.0f, {0.2f, 0.5f, 0.9f}), {1.0f, 1.0f, 1.0f}, 1e-4f), "the open is the open");
    // A lobe is whole in the open and a share everywhere.
    std::mt19937 random(5);
    std::uniform_real_distribution<float> one(-1.0f, 1.0f);
    for (int k = 0; k < 4000; ++k) {
        const float3 n{0.0f, 0.0f, 1.0f}, r = normalize(float3(one(random), one(random), std::fabs(one(random)) + 0.01f));
        const float3 off = normalize(float3(one(random), one(random), 1.2f));
        const float open = pbr_lobe_open(1.0f, n, n, r, std::fabs(one(random))), part = pbr_lobe_open(std::fabs(one(random)), off, n, r, std::fabs(one(random)));
        expect(near(open, 1.0f, 1e-3f) && part >= 0.0f && part <= 1.0f, "a lobe's share");
    }
    // The frame before: kept within a shot, held to what is about the place now, gone at a cut.
    const float kept = pbr_occlusion_kept(0.5f, 0.3f, 0.9f, 0.8f, 1.0f), ghost = pbr_occlusion_kept(0.5f, 0.45f, 0.55f, 1.0f, 1.0f), cut = pbr_occlusion_kept(0.5f, 0.0f, 1.0f, 1.0f, 0.0f);
    expect(near(kept, 0.77f, 1e-4f) && ghost <= 0.55f && cut == 0.5f, "the frame before is kept, held and let go");
    // Planted: an arc not divided by the face's own free one is over the whole.
    const float tilt = 0.9f, over = pbr_ao_arc(-1.5707963f, tilt, std::cos(tilt), std::sin(tilt)) + pbr_ao_arc(1.5707963f, tilt, std::cos(tilt), std::sin(tilt));
    expect(std::cos(tilt) + tilt * std::sin(tilt) > 1.2f && over < 1.2f, "planted: what a leaning face sees is no share before it is divided");
    std::printf("the occlusion: an open floor %.4f, a wall's foot %.3f, 80 units off %.3f\n", least, foot, some);
}

// ---- The mirrors.
// A floor and a wall that faces the eye, as the depths' levels hold them.
struct Room {
    float4 ray;
    uint across = 960, down = 540;
    std::vector<std::vector<float>> level;
    Room() {
        ray = eye_ray(across, down, 0.8f, 0.45f);
        level.resize(7);
        uint w = across, h = down;
        level[0].resize(std::size_t{w} * h);
        for (uint y = 0; y < h; ++y) {
            for (uint x = 0; x < w; ++x) {
                const float3 look = pbr_ray(ray, {static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f});
                const float floor_ = look.y < 0.0f ? -100.0f / look.y : 1e7f;
                level[0][std::size_t{y} * w + x] = std::fmin(floor_, 1000.0f);   // the wall, a thousand units off
            }
        }
        for (std::size_t n = 1; n < level.size(); ++n) {
            const uint pw = w, ph = h;
            w = (w + 1) / 2, h = (h + 1) / 2;
            level[n].assign(std::size_t{w} * h, 1e7f);
            for (uint y = 0; y < ph; ++y) {
                for (uint x = 0; x < pw; ++x) {
                    float& to = level[n][std::size_t{y / 2} * w + x / 2];
                    to = std::fmin(to, level[n - 1][std::size_t{y} * pw + x]);
                }
            }
        }
    }
    float near_(int x, int y, uint n) const {
        uint w = across, h = down;
        for (uint k = 0; k < n; ++k) {
            w = (w + 1) / 2, h = (h + 1) / 2;
        }
        return level[n][std::size_t(std::clamp(y, 0, static_cast<int>(h) - 1)) * w + std::clamp(x, 0, static_cast<int>(w) - 1)];
    }
};

void the_mirrors() {
    const Room room;
    int found = 0, asked = 0, wrong = 0;
    std::uint64_t reads = 0;
    float worst = 0.0f;
    for (float x = 40.0f; x < 920.0f; x += 17.0f) {
        for (float y = 360.0f; y < 530.0f; y += 11.0f) {
            const float2 pixel{x + 0.5f, y + 0.5f};
            const float3 at = pbr_ray(room.ray, pixel) * room.near_(static_cast<int>(x), static_cast<int>(y), 0);
            if (at.z <= -999.0f) {
                continue;
            }
            const float3 look = normalize(at), way{look.x, -look.y, look.z};
            const PbrFound f = pbr_ssr_march(room, room.ray, room.across, room.down, 7, at, way, 12000.0f, 0.03f);
            expect(f.share >= 0.0f && f.share <= 1.0f && f.reads <= kPbrSsrTurns, "a find is a share and ends");
            // Where the look meets the wall, by hand.
            const float length_ = (1000.0f + at.z) / -way.z;
            const float3 met = at + way * length_;
            const float2 there = pbr_pixel(room.ray, met);
            reads += f.reads;
            ++asked;
            if (there.x > 100.0f && there.x < 860.0f && there.y > 60.0f && there.y < 480.0f) {
                found += f.share > 0.0f ? 1 : 0;
                const float off = std::fmax(std::fabs(f.pixel.x - there.x), std::fabs(f.pixel.y - there.y));
                worst = std::fmax(worst, off);
                wrong += f.share <= 0.0f || off > 2.0f || std::fabs(f.length_ / length_ - 1.0f) > 0.03f || std::fabs(f.distance_ / 1000.0f - 1.0f) > 0.02f ? 1 : 0;
            }
        }
    }
    expect(found > 400 && wrong == 0, "the floor's looks meet the wall where they do: " + std::to_string(wrong) + " of " + std::to_string(found) + " wrong, " + std::to_string(worst) + " pixels at most");
    // Off the picture and up into the open nothing is found.
    const float3 at = pbr_ray(room.ray, {480.5f, 500.5f}) * room.near_(480, 500, 0);
    for (const float3 way : {normalize(float3(0.0f, 1.0f, -0.05f)), normalize(float3(1.0f, 0.2f, 0.0f)), normalize(float3(0.0f, 0.3f, 1.0f))}) {
        const PbrFound f = pbr_ssr_march(room, room.ray, room.across, room.down, 7, at, way, 12000.0f, 0.03f);
        expect(f.share == 0.0f, "a look off the picture finds nothing: " + std::to_string(way.x) + " " + std::to_string(way.y) + " at " + std::to_string(f.pixel.x) + " " +
                                    std::to_string(f.pixel.y) + ", " + std::to_string(f.distance_) + " off");
    }
    // Its light and the surroundings' are two shares of one mirror.
    for (float share = -0.5f; share < 1.6f; share += 0.1f) {
        const float3 white = pbr_mirror_light({1.0f, 1.0f, 1.0f}, share, pbr_surroundings({1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, share));
        expect(near(white, {1.0f, 1.0f, 1.0f}, 1e-6f), "a mirror in a white room is white");
    }
    // Planted: the find added to the whole of the surroundings.
    expect(most_of(float3(1.0f, 1.0f, 1.0f) + float3(1.0f, 1.0f, 1.0f) * 0.5f) > 1.0f, "planted: a find on top of the surroundings is light from nowhere");
    expect(pbr_cone_level(500.0f, 0.0f, 1000.0f, 600.0f) == 0.0f && pbr_cone_level(500.0f, 0.4f, 1000.0f, 600.0f) > 5.0f, "a rough mirror reads a wide level");
    expect(pbr_ssr_rough(0.0f, 0.45f, 0.65f) == 1.0f && pbr_ssr_rough(0.7f, 0.45f, 0.65f) == 0.0f, "a dull surface takes its surroundings alone");
    std::printf("the mirrors: %d looks of %d meet the wall, %.2f pixels off at most, %.1f reads a look\n", found, asked, worst, static_cast<double>(reads) / asked);
}

// ---- Every substance in a white room, lit by the enhanced picture's own sum.
struct White {
    float seen = 1.0f, found = 0.0f;
    bool added = false;   // planted: the mirror's find on top of its surroundings
};
float most_back(const White& w) {
    float most = 0.0f;
    for (const float rough : {0.05f, 0.2f, 0.45f, 0.7f, 1.0f}) {
        for (const float metal : {0.0f, 0.5f, 1.0f}) {
            for (const float coat : {0.0f, 1.0f}) {
                for (float nv = 0.05f; nv <= 1.0f; nv += 0.19f) {
                    PbrSurface s{};
                    s.albedo = {1.0f, 1.0f, 1.0f};
                    s.f0 = {1.0f, 1.0f, 1.0f};
                    s.roughness = rough;
                    s.metalness = metal;
                    s.ior = 1.5f;
                    s.coat = coat;
                    s.coat_roughness = 0.1f;
                    s.coat_ior = 1.5f;
                    s.edge_tint = {1.0f, 1.0f, 1.0f};
                    s.transport = kPbrOpaque;
                    const PbrLook look = pbr_look(s, nv, 0.0f, 1.0e6f);
                    const float3 one{1.0f, 1.0f, 1.0f}, n{0.0f, 0.0f, 1.0f}, r = normalize(float3(std::sqrt(1.0f - nv * nv), 0.0f, nv));
                    PbrAround a{};
                    a.front = one, a.seen = w.seen;
                    a.mirror_open = pbr_lobe_open(w.seen, n, n, r, rough);
                    a.coat_open = pbr_lobe_open(w.seen, n, n, r, 0.1f);
                    a.mirror_sees = w.added ? one + one * w.found : pbr_mirror_light(one, w.found, one);
                    a.coat_sees = a.mirror_sees;
                    most = std::fmax(most, most_of(pbr_enhanced_sum(s, look, a)));
                }
            }
        }
    }
    return most;
}

void the_white_room() {
    float most = 0.0f, open = most_back({});
    for (const float seen : {0.0f, 0.3f, 0.7f, 1.0f}) {
        for (const float found : {0.0f, 0.5f, 1.0f}) {
            most = std::fmax(most, most_back({seen, found}));
        }
    }
    expect(most <= 1.0005f && open > 0.97f, "a white room stays white: " + std::to_string(most) + " at most, " + std::to_string(open) + " in the open");
    const float lit = most_back({1.0f, 0.5f, true});
    expect(lit > 1.1f, "planted: a mirror with more light than there is is seen: " + std::to_string(lit));
    std::printf("the white room: at most %.5f comes back; planted: %.3f\n", most, lit);
}

// ---- What the surface's images hold comes back.
void the_surface_images() {
    std::mt19937 random(13);
    std::uniform_real_distribution<float> one(-1.0f, 1.0f);
    float face = 0.0f, rough = 0.0f, brush = 0.0f;
    for (int k = 0; k < 20000; ++k) {
        const float3 n = normalize(float3(one(random), one(random), one(random) + 1e-4f));
        const float r = std::fabs(one(random));
        const uint w = pbr_pack_face(n, r);
        const float3 back = pbr_face_of(w);
        face = std::fmax(face, std::sqrt(length2(back - n)));
        rough = std::fmax(rough, std::fabs(pbr_rough_of(w) - r));
        const PbrFrameOf f = pbr_frame_of(back);
        const float a = one(random) * 3.1415927f;
        const float3 way = f.t * std::cos(a) + f.b * std::sin(a);
        const float held = std::floor(pbr_pack_way(back, way) * 255.0f + 0.5f) / 255.0f;
        brush = std::fmax(brush, std::sqrt(length2(pbr_way_of(back, held) - way)));
    }
    expect(face < 0.0025f && rough < 0.0006f && brush < 0.02f,
           "a surface comes back from its images: the face " + std::to_string(face) + ", the roughness " + std::to_string(rough) + ", the brush " + std::to_string(brush));
    // Every turn of the four by four once.
    std::array<int, 16> turns{};
    for (uint n = 0; n < 16; ++n) {
        ++turns[static_cast<std::size_t>(pbr_turn_of(n & 3, n >> 2) * 16.0f)];
    }
    expect(std::all_of(turns.begin(), turns.end(), [](int n) { return n == 1; }), "four by four pixels have each turn once");
}

// ---- A sky of eight texels a side with two stars, as the pak has it.
struct SmallSky {
    std::vector<std::uint32_t> texels;
    std::vector<PakMip> mips;
    std::vector<PakCell> cells = std::vector<PakCell>(6 * kSkyStarCells * kSkyStarCells);
    std::vector<PakStar> stars{{{0.0f, 1.0f, 0.0f}, 1u}, {{1.0f, 0.0f, 0.0f}, 1u}};
    SkyCube cube;
    SmallSky() {
        for (std::uint32_t side = 8; side > 0; side /= 2) {
            mips.push_back({texels.size() * 4, side, side * side * 6 * 4});
            texels.resize(texels.size() + std::size_t{side} * side * 6, 0x7C0201FFu);
        }
        cube.side = 8;
        cube.texels = texels;
        cube.mips = mips;
        cube.cells = cells;
        cube.stars = stars;
    }
};

GpuView gpu_view(const double (&eye)[3], float yaw, std::uint32_t number, std::uint64_t shot, std::uint32_t width = 3840, std::uint32_t height = 2160) {
    GpuView v;
    v.eye = view_at(eye, yaw, 0.1f, number, shot);
    v.width = width, v.height = height;
    v.half_width = 0.8f, v.half_height = 0.45f;
    return v;
}
int passes_of(const GpuPlan& p, std::string_view file, std::string_view entry = {}) {
    return static_cast<int>(std::count_if(p.passes.begin(), p.passes.end(), [&](const GpuPass& n) { return n.work == GpuWork::Compute && file == n.file && (entry.empty() || entry == n.entry); }));
}

// ---- A print pressed into the ground (W4d, surface_decal_core.hlsli): a box in the eye's space about a place of a level
// floor 50 under the eye, 200 before it, across the eye's x and along its -z, out of the floor along y.
void the_decals() {
    PbrDecal d{};
    d.to_box[0] = {1.0f / 20.0f, 0.0f, 0.0f, 0.0f};
    d.to_box[1] = {0.0f, 0.0f, -1.0f / 25.0f, -200.0f / 25.0f};
    d.to_box[2] = {0.0f, 1.0f / 12.0f, 0.0f, 50.0f / 12.0f};
    d.look = {0.3f, -0.35f, 3.0f, 1.0f};
    PbrDecalSurface s;
    s.albedo = {0.5f, 0.4f, 0.3f};
    s.roughness = 0.8f;
    s.n = {0.0f, 1.0f, 0.0f};
    const auto at = [](float qx, float qy) { return float3(qx * 20.0f, -50.0f, -200.0f - qy * 25.0f); };
    const auto same = [](const PbrDecalSurface& a, const PbrDecalSurface& b) {
        return a.albedo.x == b.albedo.x && a.albedo.y == b.albedo.y && a.albedo.z == b.albedo.z && a.roughness == b.roughness && a.n.x == b.n.x && a.n.y == b.n.y && a.n.z == b.n.z;
    };
    // The toe's middle: the print's floor, level: darker by its share, smoother by its step, its normal the ground's.
    const PbrDecalSurface floor = pbr_decal_apply(d, at(0.0f, 0.34f), s);
    expect(std::fabs(floor.albedo.x - 0.35f) < 1e-5f && std::fabs(floor.albedo.z - 0.21f) < 1e-5f && std::fabs(floor.roughness - 0.45f) < 1e-5f &&
               floor.n.y > 0.9999f,
           "a print's floor is darker and smoother, and level: " + std::to_string(floor.albedo.x) + " " + std::to_string(floor.roughness) + " " + std::to_string(floor.n.y));
    // Its walls lean toward its middle: the toe's right wall to the left, its far wall (the toe's tip) back toward the heel.
    const PbrDecalSurface right = pbr_decal_apply(d, at(0.56f, 0.34f), s), tip = pbr_decal_apply(d, at(0.0f, 0.88f), s);
    const PbrDecalSurface left = pbr_decal_apply(d, at(-0.56f, 0.34f), s);
    expect(right.n.x < -0.2f && left.n.x > 0.2f && std::fabs(right.n.x + left.n.x) < 1e-5f && tip.n.z > 0.2f && std::fabs(length2(right.n) - 1.0f) < 1e-5f,
           "a print's walls lean toward its middle: " + std::to_string(right.n.x) + " " + std::to_string(left.n.x) + " " + std::to_string(tip.n.z));
    // The heel and the toe are one print; the arch between them is shallower than either.
    const float heel = pbr_decal_print(float2(0.0f, -0.56f)), arch = pbr_decal_print(float2(0.0f, -0.12f)), beside = pbr_decal_print(float2(0.9f, -0.75f));
    expect(heel > 0.999f && arch > 0.0f && beside == 0.0f, "a sole's heel and toe, joined: " + std::to_string(heel) + " " + std::to_string(arch) + " " + std::to_string(beside));
    // What it leaves alone: outside its box, a wall the box reaches over, a print of no strength, one of no look.
    PbrDecalSurface wall = s;
    wall.n = {1.0f, 0.0f, 0.0f};
    PbrDecal faded = d, nothing = d;
    faded.look.w = 0.0f;
    nothing.look = {0.0f, 0.0f, 0.0f, 1.0f};
    expect(same(pbr_decal_apply(d, at(1.2f, 0.34f), s), s) && same(pbr_decal_apply(d, float3(0.0f, -50.0f + 13.0f, -208.5f), s), s) &&
               same(pbr_decal_apply(d, at(0.0f, 0.34f), wall), wall) && same(pbr_decal_apply(faded, at(0.0f, 0.34f), s), s) && same(pbr_decal_apply(nothing, at(0.0f, 0.34f), s), s),
           "a print leaves alone what lies outside its box, a wall it reaches over, and itself when faded or of no look");
    // Half its strength, half its change; and a melting print fades toward the ground's own.
    PbrDecal half = d;
    half.look.w = 0.5f;
    const PbrDecalSurface halved = pbr_decal_apply(half, at(0.0f, 0.34f), s);
    expect(std::fabs(halved.albedo.x - 0.425f) < 1e-5f && std::fabs(halved.roughness - 0.625f) < 1e-5f, "half a print's strength makes half its change");
    std::printf("the decals: the floor %.3f %.3f, the walls lean %.3f %.3f, the tip %.3f, the arch %.3f\n", floor.albedo.x, floor.roughness, right.n.x, left.n.x, tip.n.z, arch);
}

void the_gpus_list(const std::string& folder) {
    Stage stage;
    const SmallSky sky;
    GpuStage at;
    at.id = 1;
    at.light = stage.enhanced();
    at.sky = &sky.cube;
    const Bytes baked = bytes_of(folder + "/probes_golden.npro");
    std::string why_not;
    const std::optional<IrradianceProbes> probes = IrradianceProbes::open(baked.span(), why_not);
    expect(probes.has_value(), "the stage's baked light: " + why_not);
    at.light.probes = &*probes;
    const double eye[3] = {0.0, 300.0, 0.0};
    const Display display;
    const std::vector<Lamp> lamps = lamps_about(30, 4);
    const auto sound = [](const GpuPlan& p, const std::string& what) {
        const std::string why = gpu_plan_fault(p);
        expect(why.empty(), what + ": " + why);
    };

    // Every choice and both pictures, over frames that cut, change size, stage and mode; from the traced run on with every
    // pass of the lens, the last run with the grade alone.
    PostChoices lensed;
    lensed.lens.field_count = 1, lensed.lens.haze_strength = 0.01f, lensed.lens.focus_most = 0.02f, lensed.lens.sweep_length = 0.2f;
    PostChoices graded;
    graded.lens.grade_share = 0.5f;
    std::vector<GpuPlan> all;
    // A print pressed into the ground before the eye, for every other frame (W4d).
    PbrDecal print{};
    print.to_box[0] = {0.05f, 0.0f, 0.0f, 0.0f};
    print.to_box[1] = {0.0f, 0.0f, -0.05f, -20.0f};
    print.to_box[2] = {0.0f, 0.2f, 0.0f, 20.0f};
    print.look = {0.3f, -0.4f, 3.0f, 1.0f};
    const std::vector<PbrDecal> prints{print};
    for (const EnhancedChoices& choices : {EnhancedChoices::desktop(), EnhancedChoices::handheld(), EnhancedChoices::phone()}) {
        SkyPostGpu gpu(choices);
        std::uint32_t number = 0;
        int run = 0;
        for (const PictureMode mode : {PictureMode::Enhanced, PictureMode::Traced, PictureMode::Enhanced}) {
            const PostChoices& post = run == 0 ? PostChoices{} : run == 1 ? lensed : graded;
            ++run;
            for (int k = 0; k < 6; ++k, ++number) {
                GpuView v = gpu_view(eye, 0.1f * static_cast<float>(k), number, 1 + (k >= 3 ? 1 : 0));
                at.id = k == 5 ? 2 : 1;
                if (k == 4) {
                    v.eye.width = 1280, v.eye.height = 719;
                    v.eye.ray = eye_ray(v.eye.width, v.eye.height, 0.8f, 0.45f);
                }
                const GpuPlan p = gpu.plan(mode, v, at, lamps, display, post, k % 2 == 1 ? std::span<const PbrDecal>(prints) : std::span<const PbrDecal>());
                sound(p, "a frame's list");
                // The decals: put on between the surfaces and what reads them, only in a frame that has some; `whole` puts
                // them on itself and is told how many; the traced picture's surface pass puts them on there.
                const auto at_pass = [&p](std::string_view file, std::string_view entry) {
                    return std::find_if(p.passes.begin(), p.passes.end(), [&](const GpuPass& n) { return file == n.file && entry == n.entry; }) - p.passes.begin();
                };
                const std::ptrdiff_t decal_pass = at_pass("surface_decals.hlsl", "main"), none = static_cast<std::ptrdiff_t>(p.passes.size());
                if (mode == PictureMode::Enhanced && !choices.whole && k % 2 == 1) {
                    expect(decal_pass != none && at_pass("enhanced_shade.hlsl", "surface") < decal_pass && decal_pass < at_pass("ssr_trace.hlsl", "main") &&
                               decal_pass < at_pass("enhanced_shade.hlsl", "main") && p.decals == 1 && p.decal_bytes.size() == sizeof(PbrDecal) &&
                               std::memcmp(p.decal_bytes.data(), &print, sizeof print) == 0,
                           "the decals go on the surfaces' images after they are written and before the mirrors and the light read them");
                } else {
                    expect(decal_pass == none, "a frame with no decals, the whole pass and the traced picture run no decal pass");
                }
                if (mode == PictureMode::Enhanced && choices.whole) {
                    const GpuPass& whole = p.passes[static_cast<std::size_t>(at_pass("enhanced_shade.hlsl", "whole"))];
                    std::uint32_t told = 0xFFFFFFFFu;
                    for (const GpuBind& bind : whole.binds) {
                        if (bind.use == GpuUse::Constants && bind.number == 1) {
                            std::memcpy(&told, p.constants.data() + bind.at, sizeof told);
                        }
                    }
                    expect(told == (k % 2 == 1 ? 1u : 0u) && p.decal_bytes.size() == sizeof(PbrDecal), "the whole pass is told how many decals it puts on: " + std::to_string(told));
                }
                const bool history = mode == PictureMode::Enhanced && (k == 1 || k == 2);
                expect(p.enhanced.history == history && ((p.enhanced.frame.flags & kPbrHistory) != 0) == history, "the frame before is kept within a shot and a size, and dropped at a cut");
                all.push_back(p);
            }
        }
    }
    at.id = 1;

    // Both pictures end in one list, whatever it was that lit them.
    SkyPostGpu one, two;
    const GpuPlan enhanced = one.plan(PictureMode::Enhanced, gpu_view(eye, 0.0f, 0, 7), at, lamps, display, {});
    const GpuPlan traced = two.plan(PictureMode::Traced, gpu_view(eye, 0.0f, 0, 7), at, lamps, display, {});
    const auto last_of = [](const GpuPlan& p) {
        std::vector<std::string> out;
        bool on = false;
        for (const GpuPass& n : p.passes) {
            on = on || std::string_view(n.entry) == "histogram";
            if (on) {
                out.push_back(std::string(n.file) + n.entry + std::to_string(static_cast<int>(n.step)) + std::to_string(n.groups[0]));
            }
        }
        return out;
    };
    expect(last_of(enhanced) == last_of(traced) && last_of(enhanced).size() >= 22 && std::memcmp(&enhanced.post, &traced.post, sizeof(PostFrame)) == 0,
           "the enhanced picture and the traced one walk the same last steps with the same numbers: " + std::to_string(last_of(enhanced).size()));
    expect(stage.light->fault(suns_of(gpu_view(eye, 0.0f, 0, 7).eye, enhanced.enhanced.frame, &enhanced.post)) == nullptr, "the maps, the light and the flare have one sun");

    // The sky about the eye: before the first trace, again when the view turns or the phase changes, and not otherwise.
    const auto drawn = [&](float yaw, std::uint32_t n) { return passes_of(two.plan(PictureMode::Traced, gpu_view(eye, yaw, n, 7), at, lamps, display, {}), "celestial_sky.hlsl", "picture"); };
    expect(passes_of(traced, "celestial_sky.hlsl", "picture") == 1 && passes_of(traced, "sky_stars.hlsl", "picture") == 1, "the sky about the eye is drawn before the first trace");
    expect(drawn(0.0f, 1) == 0, "a still view keeps it");
    expect(drawn(0.2f, 2) == 1 && drawn(0.2f, 3) == 0, "a turn draws it again");
    expect(stage.now.set_phase(1, 0.5f), "the stage has a phase");
    stage.now.advance(0.25f);
    expect(drawn(0.2f, 4) == 1, "a phase's change draws it again");
    stage.now.advance(0.5f);
    expect(drawn(0.2f, 5) == 1 && drawn(0.2f, 6) == 0, "until it has settled");
    stage.now.load(stage.record);

    // Zeros at the start, and only then.
    const auto clears = [](const GpuPlan& p) { return std::count_if(p.passes.begin(), p.passes.end(), [](const GpuPass& n) { return n.work == GpuWork::Clear; }); };
    const GpuPlan next = one.plan(PictureMode::Enhanced, gpu_view(eye, 0.0f, 1, 7), at, lamps, display, {});
    expect(clears(enhanced) == 2 && clears(next) == 0 && next.enhanced.history, "the eye and its bins start from zeros once");
    one.forget();
    expect(clears(one.plan(PictureMode::Enhanced, gpu_view(eye, 0.0f, 2, 7), at, lamps, display, {})) == 2, "and again on a new device");

    // No stars, no sky, no lamps: what has nothing to do is not in the list.
    GpuStage bare;
    bare.id = 3;
    bare.light = stage.enhanced();
    const GpuPlan empty = SkyPostGpu().plan(PictureMode::Enhanced, gpu_view(eye, 0.0f, 0, 1), bare, {}, display, {});
    sound(empty, "a stage with nothing");
    expect(passes_of(empty, "probe_gather.hlsl") == 0 && passes_of(next, "probe_gather.hlsl") == 1, "a stage with no baked light gathers none");
    expect(passes_of(empty, "sky_stars.hlsl") == 0 && passes_of(empty, "local_shadows.hlsl") == 0 && empty.light == GpuImage::Lit, "no stars and no lamps cost no pass");

    // Planted, each refused by its own words.
    struct Fault {
        const char* says;
        const GpuPlan* of;
        std::function<void(GpuPlan&)> plant;
    };
    const auto drop = [](std::string_view entry) { return [entry](GpuPlan& p) { std::erase_if(p.passes, [entry](const GpuPass& n) { return entry == n.entry; }); }; };
    const auto pass = [](GpuPlan& p, std::string_view file, std::string_view entry) -> GpuPass& {
        return *std::find_if(p.passes.begin(), p.passes.end(), [&](const GpuPass& n) { return file == n.file && entry == n.entry; });
    };
    const std::vector<Fault> faults{
        {"last steps are", &enhanced, drop("mix")},
        {"last steps are", &enhanced, drop("finish")},
        {"not the step", &traced, [&pass](GpuPlan& p) { pass(p, "rcas_sharpen.hlsl", "main").file = "other_sharpen.hlsl"; }},
        {"not the step", &enhanced, [&pass](GpuPlan& p) { p.constants[pass(p, "hdr_post_composite.hlsl", "tone").binds[0].at + 40] ^= std::byte{1}; }},
        {"sky that was not drawn", &traced, drop("picture")},
        {"after the tracer", &traced,
         [](GpuPlan& p) {
             const auto trace = std::find_if(p.passes.begin(), p.passes.end(), [](const GpuPass& n) { return n.work == GpuWork::Renderer && n.step == RendererStep::Trace; });
             GpuPass moved = *trace;
             moved.changes.clear();
             moved.binds.clear();
             p.passes.erase(trace);
             p.passes.insert(std::find_if(p.passes.begin(), p.passes.end(), [](const GpuPass& n) { return std::string_view(n.entry) == "picture"; }), moved);
         }},
        {"another shot", &enhanced, [](GpuPlan& p) { p.post.shot += 1; }},
        {"another shot", &enhanced, [](GpuPlan& p) { p.enhanced.frame.shot += 1; }},
        {"another shot", &enhanced, [](GpuPlan& p) { p.enhanced.frame.flags |= kPbrHistory; }},
        {"from zeros", &enhanced, [](GpuPlan& p) { std::erase_if(p.passes, [](const GpuPass& n) { return n.work == GpuWork::Clear && n.image == GpuImage::Eye; }); p.fresh.push_back(GpuImage::Eye); }},
        {"another use", &enhanced, [&pass](GpuPlan& p) { pass(p, "enhanced_shade.hlsl", "main").changes.clear(); }},
        {"which nothing wrote", &next, [](GpuPlan& p) { std::erase_if(p.passes, [](const GpuPass& n) { return std::string_view(n.entry) == "surface"; }); }},
        {"reads and writes", &enhanced, [&pass](GpuPlan& p) { GpuPass& n = pass(p, "csm_shadows.hlsl", "even"); n.binds[2].image = GpuImage::SunSeen; n.changes = {{GpuImage::SunSeen, kEveryLevel, GpuState::New, GpuState::Write}}; }},
        {"not made", &enhanced, [](GpuPlan& p) { std::erase_if(p.targets, [](const GpuTarget& t) { return t.image == GpuImage::Mirrors; }); }},
        {"past their end", &enhanced, [](GpuPlan& p) { p.constants.resize(256); }},
    };
    int refused = 0;
    for (const Fault& f : faults) {
        GpuPlan planted = *f.of;
        f.plant(planted);
        const std::string why = gpu_plan_fault(planted);
        expect(why.find(f.says) != std::string::npos, std::string("planted: \"") + f.says + "\" is refused: " + why);
        refused += why.empty() ? 0 : 1;
    }
    // A cut that keeps the frame before.
    EnhancedPbr keeps;
    EnhancedFaults kept;
    kept.keeps_history = true;
    keeps.plan(view_at(eye, 0.0f, 0.0f, 0, 1), stage.enhanced(), {}, kept);
    expect(keeps.plan(view_at(eye, 0.0f, 0.0f, 1, 2), stage.enhanced(), {}, kept).history, "planted: a cut that keeps the frame before shows in the frame's flags");
    EnhancedPbr lets;
    lets.plan(view_at(eye, 0.0f, 0.0f, 0, 1), stage.enhanced(), {});
    expect(lets.plan(view_at(eye, 0.0f, 0.0f, 1, 1), stage.enhanced(), {}).history && !lets.plan(view_at(eye, 0.0f, 0.0f, 2, 2), stage.enhanced(), {}).history &&
               lets.plan(view_at(eye, 0.0f, 0.0f, 3, 2), stage.enhanced(), {}).history,
           "a cut drops the frame before, once");

    // The registers, held to the file the shaders' own are held to (pbr_shader_tests.rs).
    const std::vector<std::string> lines = gpu_bind_lines(all), want = lines_of(folder + "/gpu_binds_golden.txt");
    if (lines != want) {
        for (const std::string& line : lines) {
            std::printf("%s\n", line.c_str());
        }
    }
    expect(lines == want, "every program's registers are the golden file's: " + std::to_string(lines.size()) + " and " + std::to_string(want.size()));

    // A caster is left out of a map only where no point of its ball can throw a shadow into it.
    std::size_t left_out = 0, taken = 0, wrongly = 0, planted_wrongly = 0;
    const auto throws_in = [](const float4 (&clip)[4], float3 p) {
        const float4 e{p.x, p.y, p.z, 1.0f};
        const float x = dot(clip[0], e), y = dot(clip[1], e), z = dot(clip[2], e), w = dot(clip[3], e);
        return w > 0.0f && std::fabs(x) <= w && std::fabs(y) <= w && z <= w;
    };
    std::uint32_t seed = 7;
    const auto roll = [&seed] { return static_cast<float>((seed = seed * 1664525u + 1013904223u) >> 8) / 16777216.0f * 2.0f - 1.0f; };
    for (const GpuPlan& p : all) {
        std::vector<const float4*> maps;
        for (const SunDraw& d : p.enhanced.sun) {
            maps.push_back(d.clip);
        }
        for (const LampDraw& d : p.enhanced.faces) {
            maps.push_back(d.clip);
        }
        for (const float4* rows : maps) {
            const auto& clip = *reinterpret_cast<const float4(*)[4]>(rows);
            for (int n = 0; n < 40; ++n) {
                GpuCaster c;
                const float far_ = n % 2 == 0 ? 1500.0f : 12000.0f;
                c.middle = {roll() * far_, roll() * far_, roll() * far_};
                c.radius = 40.0f + 400.0f * std::fabs(roll());
                GpuCaster thin = c;
                thin.radius *= 0.3f;
                const bool in = gpu_caster_in(clip, c), thin_in = gpu_caster_in(clip, thin);
                ++(in ? taken : left_out);
                for (int k = 0; k < 24 && (!in || !thin_in); ++k) {
                    const float3 way = normalize(float3(roll(), roll(), roll() + 1e-3f));
                    const bool reaches = throws_in(clip, c.middle + way * c.radius);
                    wrongly += reaches && !in ? 1u : 0u;
                    planted_wrongly += reaches && !thin_in ? 1u : 0u;
                }
            }
        }
    }
    expect(taken > 100 && left_out > taken && wrongly == 0, "a caster left out of a map throws no shadow there: " + std::to_string(wrongly) + " do, of " + std::to_string(left_out) + " left out; " +
                                                                std::to_string(taken) + " are drawn");
    expect(planted_wrongly > 20, "planted: a ball of a third of its size leaves out casters that do: " + std::to_string(planted_wrongly));

    const std::span<const GpuProgram> programs = gpu_programs();
    std::vector<GpuProgram> every(programs.begin(), programs.end());
    every.insert(std::find_if(every.begin(), every.end(), [](const GpuProgram& p) { return std::string_view(p.file) > "casters.hlsl"; }), gpu_caster_programs().begin(), gpu_caster_programs().end());
    bool each = every.size() == lines.size();
    for (std::size_t n = 0; n < every.size() && each; ++n) {
        std::string registers = every[n].registers;
        std::erase(registers, '*');
        each = lines[n] == std::string(every[n].file) + " " + every[n].entry + (registers.empty() ? "" : " ") + registers + (every[n].scene ? " scene" : "");
    }
    expect(each, "every program of the lists is made before the first frame, with its registers");
    // And each register is a buffer's or an image's as the lists have it.
    std::string wrong;
    for (const GpuPlan& p : all) {
        for (const GpuPass& used : p.passes) {
            const auto program = std::find_if(programs.begin(), programs.end(), [&](const GpuProgram& listed) { return std::string_view(listed.file) == used.file && std::string_view(listed.entry) == used.entry; });
            if (program == programs.end()) {
                continue;
            }
            const std::vector<GpuRegister> registers = gpu_registers(*program);
            for (const GpuBind& b : used.binds) {
                const bool buffer = std::any_of(p.targets.begin(), p.targets.end(), [&](const GpuTarget& target) { return target.image == b.image && target.shape == GpuShape::Buffer; });
                if (std::none_of(registers.begin(), registers.end(), [&](const GpuRegister& r) { return r.use == b.use && r.number == b.number && r.buffer == buffer; })) {
                    wrong = std::string(used.file) + " " + used.entry + ": " + gpu_image_name(b.image);
                }
            }
        }
    }
    expect(wrong.empty(), "a register holds a buffer or an image as its program says: " + wrong);

    // The memory, at the sizes audit 05 section 13.12 has, for the images this list makes.
    const auto megabytes = [&](const EnhancedChoices& choices, std::uint32_t w, std::uint32_t h, std::uint32_t pw, std::uint32_t ph, std::initializer_list<GpuImage> images) {
        SkyPostGpu gpu(choices);
        GpuView v = gpu_view(eye, 0.0f, 0, 1, pw, ph);
        v.eye.width = w, v.eye.height = h;
        v.eye.ray = eye_ray(w, h, 0.8f, 0.45f);
        std::uint64_t sum = 0;
        for (const GpuTarget& t : gpu.plan(PictureMode::Enhanced, v, at, {}, display, {}).targets) {
            sum += images.size() == 0 || std::find(images.begin(), images.end(), t.image) != images.end() ? t.bytes() : 0;
        }
        return static_cast<double>(sum) / 1.0e6;
    };
    using I = GpuImage;
    const EnhancedChoices desk = EnhancedChoices::desktop(), phone = EnhancedChoices::phone();
    const double surface = megabytes(desk, 3840, 2160, 3840, 2160, {I::Colour, I::Face, I::Numbers, I::OwnLight}), maps = megabytes(desk, 3840, 2160, 3840, 2160, {I::SunMaps});
    const double atlas = megabytes(desk, 3840, 2160, 3840, 2160, {I::LampAtlas}), whole = megabytes(desk, 3840, 2160, 3840, 2160, {}), hand = megabytes(phone, 1280, 590, 2340, 1080, {});
    expect(surface < 134.0 && maps < 68.0 && atlas < 51.0, "the surface, the sun's maps and the lamps' take what the audit gives them");
    expect(hand < 114.0, "a phone's images fit the audit's whole: " + std::to_string(hand) + " MB");
    std::printf("the GPU's list: %zu frames sound, %d planted faults refused; 4K makes %.0f MB of images (surface %.0f, sun %.0f, lamps %.0f), a phone %.0f MB\n", all.size(), refused, whole,
                surface, maps, atlas, hand);
}

}  // namespace
}  // namespace pbr_tests

int main(int argc, char** argv) {
    using namespace pbr_tests;
    const std::string folder = argc > 1 ? argv[1] : ".";
    the_exact_hit();
    the_baked_light(folder);
    the_key_light();
    the_suns_shadow();
    the_lamps_maps();
    the_occlusion();
    the_mirrors();
    the_white_room();
    the_surface_images();
    the_decals();
    the_gpus_list(folder);
    return result();
}
