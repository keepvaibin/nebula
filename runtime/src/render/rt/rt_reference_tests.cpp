// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The path-traced reference against light known in closed form. The presets are judged by the reference, and both shade with
// one model: what is wrong in that model, in the directions drawn or in the way a path is weighed looks right in every such
// comparison. Here the reference's own text (shaders/rt/rt_reference_paths.hlsli, rt_sampling.hlsli, shade_core.hlsli, the
// closure under it) walks small scenes on the processor, whose answer is worked out beside each by the laws of light alone.
// Within 1 % (kMost; 3 % for lamps mirrored in rough metal), by fixed random numbers: the same on every machine. Each case is
// then run with a fault planted, which must be refused. The scenes' rays and records are this file's: the pak's records are held
// by rt_records_tests.cpp and the importer's census, the rays by the live checks.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <random>
#include <utility>
#include <vector>

#include "../core/rt_room.h"
#include "rt_shader_words.h"

namespace galaxy::pbr {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100)  // a shader's parameter that its form no longer reads
#endif

// ---- The scenes.
constexpr uint kRtOpaque = 1u, kRtGlass = 4u, kKindSphere = 0u, kKindInside = 1u, kKindRect = 2u, kKindDisc = 3u;
struct Body {
    uint kind = kKindSphere;
    float3 at;          // a sphere's centre, a flat one's middle
    float3 facing;      // a flat one's normal
    float size = 1.0f;  // its radius, or half its side
    float3 base;        // linear
    float rough = 1.0f, metal = 0.0f, ior = 1.0f;  // an index of 1: no mirror on it, a plain Lambert surface
    float3 emit;
    bool light = false;  // it shows its own light alone (a lamp's glass), else its light is over what it sends back
    uint klass = kRtOpaque;
    float3 through{1.0f, 1.0f, 1.0f};
    bool unseen = false;  // a shadow alone
    bool listed = false;  // its light is a lamp of the list's too (Lamp::body)
    float coat = 0.0f, coat_rough = 0.1f;
    uint transport = kPbrOpaque;  // a thin sheet lets `through` by, every way behind it
    float3 scatter;       // how far light wanders inside, units
};
struct Lamp {
    float3 at;
    float radius;
    float3 light;  // its radiance
    bool body = false;  // a glowing body stands there
};
struct Scene {
    std::vector<Body> bodies;
    std::vector<Lamp> lamps;
    float3 sky, sun_light, sun{0.0f, 0.0f, 1.0f};
    float sun_spread = 0.0f;
};
Scene g_scene;

struct RtHit {
    float3 at, ns, ng, view, base, emission;
    float roughness = 0.0f, metal = 0.0f, ior = 1.0f, thickness = 0.0f, bend = 1.0e6f;
    uint klass = 0u, item = 0u, slot = 0u;
    bool glows = false, glow_body = false, listed = false;
};
struct RtLook {
    bool hit = false;
    RtHit h;
    float3 shown;
    float far_ = 0.0f;
};
struct RtSurface {
    float3 at, smooth_, normal, origin;
    float away = 0.0f, lift = 0.0f, skin = 0.0f;
    uint slot = 0u;
};

float met(const Body& b, float3 from, float3 dir, float3& n) {
    if (b.kind == kKindSphere || b.kind == kKindInside) {
        // In doubles: a ray from a wall a thousand units off keeps its place.
        const double ox = from.x - b.at.x, oy = from.y - b.at.y, oz = from.z - b.at.z;
        const double half = ox * dir.x + oy * dir.y + oz * dir.z;
        const double inside = half * half - (ox * ox + oy * oy + oz * oz - double{b.size} * b.size);
        if (inside < 0.0) {
            return -1.0f;
        }
        const double far_ = b.kind == kKindInside ? -half + std::sqrt(inside) : -half - std::sqrt(inside);
        n = normalize(from + dir * static_cast<float>(far_) - b.at) * (b.kind == kKindInside ? -1.0f : 1.0f);
        return static_cast<float>(far_);
    }
    const float down = dot(dir, b.facing);
    if (std::fabs(down) < 1e-7f) {
        return -1.0f;
    }
    const float far_ = dot(b.at - from, b.facing) / down;
    const float3 p = from + dir * far_ - b.at;
    if (b.kind == kKindDisc) {
        if (dot(p, p) > b.size * b.size) {
            return -1.0f;
        }
    } else {
        float3 side = std::fabs(b.facing.y) < 0.9f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
        side = normalize(side - b.facing * dot(side, b.facing));
        const float3 up(b.facing.y * side.z - b.facing.z * side.y, b.facing.z * side.x - b.facing.x * side.z, b.facing.x * side.y - b.facing.y * side.x);
        if (std::fabs(dot(p, side)) > b.size || std::fabs(dot(p, up)) > b.size) {
            return -1.0f;
        }
    }
    n = b.facing;
    return far_;
}

RtLook rt_look(float3 from, float3 dir, float reach, float, uint, bool) {
    RtLook look;
    look.far_ = reach;
    look.shown = g_scene.sky;
    for (uint i = 0u; i < g_scene.bodies.size(); ++i) {
        const Body& b = g_scene.bodies[i];
        float3 n;
        const float far_ = b.unseen ? -1.0f : met(b, from, dir, n);
        if (far_ > 0.0f && far_ < look.far_) {
            look.hit = true;
            look.far_ = far_;
            RtHit& h = look.h;
            h.at = from + dir * far_;
            h.ng = h.ns = dot(n, dir) > 0.0f ? -n : n;
            h.view = -dir;
            h.base = b.base;
            h.emission = b.emit;
            h.roughness = b.rough;
            h.metal = b.metal;
            h.ior = b.ior;
            h.klass = b.klass;
            h.item = h.slot = i;
            h.glows = b.emit.x + b.emit.y + b.emit.z > 0.0f;
            h.glow_body = h.glows && !b.light;
            h.listed = b.listed;
        }
    }
    return look;
}
bool shut(float3 from, float3 dir, float reach) {
    for (const Body& b : g_scene.bodies) {
        float3 n;
        const float far_ = met(b, from, dir, n);
        if (far_ > 0.0f && far_ < reach) {
            return true;
        }
    }
    return false;
}
float3 rt_off(float3 at, float3 ng) { return at + ng * 1e-2f; }
float3 rt_ray_origin(const RtSurface& s, float3) { return s.origin; }
float3 rt_sky_lighting(float3 dome) { return dome; }
float3 rt_sky_mirrored(float3 sky, float, float) { return sky; }
float3 rt_sky_mean() { return g_scene.sky; }
float3 rt_water_way(float3, float3, float) { return {1.0f, 1.0f, 1.0f}; }
bool rt_sun_traced() { return true; }
float3 rt_sun_light() { return g_scene.sun_light; }
float3 rt_sun_about(float3) { return g_scene.sun; }
PbrSurface rt_hit_surface(const RtHit& h, bool) {
    const Body& b = g_scene.bodies[h.item];
    PbrSurface s = shade_surface_of(shade_material(h.base, h.roughness, h.metal, h.ior, h.emission, kShadeBehindOpaque));
    s.albedo = h.base;
    s.emission = h.emission;
    s.coat = b.coat;
    s.coat_roughness = b.coat_rough;
    s.transport = b.transport;
    s.through = b.through;
    s.thin_spread = 1.0f;
    s.scatter = b.scatter;
    return s;
}
float rt_hit_sun_soft(const RtHit&, float3) { return 1.0f; }
static const uint kItemBytes = 1u;
static const uint4 g_at{0u, 0u, 0u, 0u};
float3 rt_clear_through(uint at) { return g_scene.bodies[at].through; }
static const float4 g_ray{0.0f, 0.0f, 0.0f, 0.0f};
static float4 g_sun{0.0f, 0.0f, 1.0f, 0.0f};
static uint4 g_glow{0u, 0u, 0u, 0u};
struct Words {
    uint Load(uint) const { return 0u; }
};
static const Words g_items;
struct LampWords {  // RtEmitter: 48 bytes each, its kind at 36 (1: a glowing body's)
    uint Load(uint at) const { return g_scene.lamps[at / 48u].body ? 1u : 0u; }
};
static const LampWords g_drops;
struct ItemMap {
    uint2 Load(int3) const { return {}; }
};
static const ItemMap g_item_map;
// A round lamp far above the horizon: what it lays on a face is its radiance by the square of its radius over its distance,
// by the cosine (over pi: what a white wall shows).
float3 rt_emitter_light(uint index, float3 at, float3 n, uint, float4& place, uint& slot) {
    const Lamp& lamp = g_scene.lamps[index];
    place = float4(lamp.at.x, lamp.at.y, lamp.at.z, lamp.radius);
    slot = 0xFFFFFFFFu;
    const float3 to = lamp.at - at;
    const float far2 = dot(to, to);
    return lamp.light * (lamp.radius * lamp.radius / far2 * max(dot(n, to) / sqrt(far2), 0.0f));
}
float3 rt_toward_light(float4 place, float3 from, float2 u, float& reach);
float3 rt_through(float3 from, float3 dir, float reach, uint) {
    return shut(from, dir, reach) ? float3(0.0f, 0.0f, 0.0f) : float3(1.0f, 1.0f, 1.0f);
}
float3 rt_hit_sun(const RtHit& h, bool disc, float2 u);
// A being's own glow (rt_common.hlsli, rt_shade.hlsli): no lamp stands in a body here.
static const uint kSelfOnlyOwnBody = 0x80000000u;
uint rt_hit_self(const RtHit& h) {
    return h.glow_body ? h.slot : h.slot | kSelfOnlyOwnBody;
}
// What a glowing part gives to other things: its own light here (a sea of lava's bound, rt_shade.hlsli, is held by the rules' test).
float3 rt_hit_emission(const RtHit& h, bool) {
    return h.emission;
}
// An item's look as the closure has it: no lava here, whose melt outshines its mirror (rt_material.hlsli, held by the rules' test).
PbrLook rt_item_look(uint, const PbrSurface& s, float nv, float thickness, float bend) {
    return pbr_look(s, nv, thickness, bend);
}

static float4 g_up{0.0f, 0.0f, 1.0f, 0.0f}, g_room{0.0f, 0.0f, 0.0f, 0.0f};
#include "../../../shaders/rt/rt_room.hlsli"
#include "../../../shaders/rt/rt_body_light.hlsli"
#include "../../../shaders/rt/rt_reference_paths.hlsli"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

float3 rt_toward_light(float4 place, float3 from, float2 u, float& reach) {
    const float3 to = float3(place.x, place.y, place.z) - from;
    const float far_ = length(to);
    reach = far_ - place.w;
    return rt_within(to / far_, place.w / far_, u);
}
float3 rt_hit_sun(const RtHit& h, bool disc, float2 u) {
    const float3 toward = disc ? rt_within(g_scene.sun, g_scene.sun_spread, u) : g_scene.sun;
    return rt_through(rt_off(h.at, dot(h.ng, toward) >= 0.0f ? h.ng : -h.ng), toward, 1e6f, 0u);
}

}  // namespace galaxy::pbr

namespace {

using namespace galaxy::pbr;

constexpr double kMost = 0.01;
bool g_ok = true;
bool g_expect_off = false;  // a planted fault: the case must be off by more than it may be

// The mean of so many paths, against what the light must be. The error is a share of it, channel by channel.
void holds(const char* what, float3 truth, const std::function<float3(uint&)>& path, int paths = 1 << 18, double most = kMost) {
    double sum[3] = {};
    for (int i = 0; i < paths; ++i) {
        uint seed = rt_hash(static_cast<uint>(i) * 26699u + 17u);
        const float3 one = path(seed);
        sum[0] += one.x;
        sum[1] += one.y;
        sum[2] += one.z;
    }
    const double mean[3] = {sum[0] / paths, sum[1] / paths, sum[2] / paths};
    double off = 0.0;
    for (int c = 0; c < 3; ++c) {
        const double t = c == 0 ? truth.x : c == 1 ? truth.y : truth.z;
        off = std::max(off, t > 0.0 ? std::fabs(mean[c] / t - 1.0) : std::fabs(mean[c]));
    }
    const bool good = std::isfinite(off) && (g_expect_off ? off > most : off <= most);
    std::printf("%s %-64s %.4f %.4f %.4f, must be %.4f %.4f %.4f: %.2f %% off\n", good ? (g_expect_off ? "refused" : "ok") : "FAIL", what, mean[0], mean[1],
                mean[2], static_cast<double>(truth.x), static_cast<double>(truth.y), static_cast<double>(truth.z), off * 100.0);
    g_ok &= good;
}

void set(Scene scene) {
    g_scene = std::move(scene);
    g_sun = float4(g_scene.sun.x, g_scene.sun.y, g_scene.sun.z, g_scene.sun_spread);
    g_glow.w = static_cast<uint>(g_scene.lamps.size());
}
RtSurface floor_point() {
    RtSurface p;
    p.normal = p.smooth_ = float3(0.0f, 0.0f, 1.0f);
    p.origin = float3(0.0f, 0.0f, 1e-3f);
    return p;
}
Body flat(uint kind, float3 at, float3 facing, float size, float3 base) {
    Body b;
    b.kind = kind;
    b.at = at;
    b.facing = facing;
    b.size = size;
    b.base = base;
    return b;
}
constexpr float3 kBlack{0.0f, 0.0f, 0.0f}, kUp{0.0f, 0.0f, 1.0f}, kDown{0.0f, 0.0f, -1.0f};

// `fault`: what the scene's light or stuff is multiplied by behind the answer's back (1: nothing planted).
void cases(float fault) {
    const auto gather = [](uint& seed) { return ref_irradiance(floor_point(), kUp, seed); };
    const auto look = [](float3 from, float3 dir) { return [from, dir](uint& seed) { return ref_path(from, dir, 0.0f, false, 1.0f, seed); }; };

    // Under the open sky a white face shows the sky.
    const float3 sky(0.7f, 1.1f, 1.9f);
    set({.sky = sky * fault});
    holds("open sky over a face", sky, gather, 1 << 10);

    // A closed room of one colour that glows by itself: every path's series is e (1 + p + p^2 + ...) = e / (1 - p).
    const float3 glow(0.3f, 0.2f, 0.1f);
    for (const float3 paint : {float3(0.5f, 0.5f, 0.5f), float3(0.85f, 0.4f, 0.1f)}) {
        Body room;
        room.kind = kKindInside;
        room.size = 500.0f;
        room.base = paint;
        room.emit = glow * fault;
        set({.bodies = {room}});
        holds("closed furnace: e / (1 - p)", glow / (float3(1.0f, 1.0f, 1.0f) - paint), gather, 1 << 19);
    }
    // The furnace again by its paint: a hundredth too much of it is seven in the light.
    {
        Body room;
        room.kind = kKindInside;
        room.size = 500.0f;
        room.base = float3(0.85f, 0.85f, 0.85f) * (1.0f - 0.1f * (fault - 1.0f));
        room.emit = glow;
        set({.bodies = {room}});
        holds("closed furnace of pale paint", glow / 0.15f, gather, 1 << 20);
    }

    // A round lamp of radius R at a height h over a face, nothing else: e R^2 / (R^2 + h^2).
    const float3 lamp(40.0f, 30.0f, 10.0f);
    {
        Body disc = flat(kKindDisc, {0.0f, 0.0f, 300.0f}, kDown, 100.0f * fault, kBlack);
        disc.emit = lamp;
        disc.light = true;
        set({.bodies = {disc}});
        holds("a lamp's disc over a face: e R2 / (R2 + h2)", lamp * (100.0f * 100.0f / (100.0f * 100.0f + 300.0f * 300.0f)), gather, 1 << 20);
        // Seen in a wall it lights: the wall's paint times that. The eye meets the wall square on.
        Scene wall;
        wall.bodies = {disc, flat(kKindRect, {0.0f, 0.0f, 0.0f}, kUp, 1.0f, {0.6f, 0.4f, 0.2f})};
        set(wall);
        holds("lamp and wall, the wall seen", float3(0.6f, 0.4f, 0.2f) * lamp * 0.1f, look({0.0f, 0.0f, 50.0f}, kDown), 1 << 20);
    }

    // Lamps of the list: one drawn of the three a path, each weighed by the three; one half behind an edge, one behind a wall.
    {
        Scene s;
        s.lamps = {{{0.0f, 0.0f, 400.0f}, 60.0f, lamp * fault}, {{300.0f, 0.0f, 400.0f}, 50.0f, lamp}, {{-300.0f, 0.0f, 400.0f}, 50.0f, lamp}};
        // Over x > 0 at the first one's side: the edge runs through its middle as the face sees it.
        Body edge = flat(kKindRect, {0.0f, 500.0f, 200.0f}, kUp, 500.0f, kBlack);
        Body wall = flat(kKindRect, {-150.0f, 0.0f, 200.0f}, normalize(float3(0.6f, 0.0f, -0.8f)), 60.0f, kBlack);
        s.bodies = {edge, wall};
        // The second's line of sight passes the edge too (y 0 to 1000): it and the third are brought clear of it.
        s.lamps[1].at = {300.0f, -200.0f, 400.0f};
        const auto lays = [&](const Lamp& l) { const float far2 = dot(l.at, l.at); return l.radius * l.radius / far2 * (l.at.z / std::sqrt(far2)); };
        set(s);
        const float share = 0.5f * 60.0f * 60.0f / (400.0f * 400.0f) + lays(s.lamps[1]);
        holds("three lamps: half of one, one whole, one shut off", lamp * share, [](uint& seed) {
            const PbrSurface white = shade_surface_of(shade_material({1.0f, 1.0f, 1.0f}, 1.0f, 0.0f, 1.0f, kBlack, kShadeBehindOpaque));
            return ref_lamp(white, pbr_look(white, 1.0f, 0.0f, 1.0e6f), {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1e-3f}, kUp, kUp, 0xFFFFFFFFu, seed).light;
        });
    }

    // The sun on a painted floor under the sky, the floor seen: p (sun cos + sky); half the sun's disc behind an edge.
    const float3 sun(3.0f, 2.5f, 2.0f), paint(0.6f, 0.3f, 0.15f);
    const float3 toward = normalize(float3(1.0f, 0.0f, 2.0f));
    {
        Scene s;
        s.sky = sky;
        s.sun_light = sun * fault;
        s.sun = toward;
        s.sun_spread = 0.02f;
        s.bodies = {flat(kKindRect, {0.0f, 0.0f, 0.0f}, kUp, 5000.0f, paint)};
        set(s);
        const float3 lit = paint * (sun * toward.z + sky);
        holds("a sunlit floor seen: p (sun cos + sky)", lit, look({0.0f, 0.0f, 100.0f}, kDown));
        // In a flat metal mirror over it, straight on: the metal's reflectance times that.
        Scene m = s;
        Body mirror = flat(kKindDisc, {0.0f, 0.0f, 4000.0f}, kDown, 1.0f, {0.9f, 0.6f, 0.3f});
        mirror.metal = 1.0f;
        mirror.rough = 0.0f;
        mirror.unseen = false;
        m.bodies.push_back(mirror);
        set(m);
        holds("that floor in a metal mirror: f0 times it", float3(0.9f, 0.6f, 0.3f) * lit, look({0.0f, 0.0f, 3999.0f}, kUp));
        // In a mirror ball: the same everywhere on its lower half, the sky in its upper.
        Scene b = s;
        Body ball;
        ball.at = {0.0f, 0.0f, 1500.0f};
        ball.size = 1.0f;
        ball.base = {1.0f, 1.0f, 1.0f};
        ball.metal = 1.0f;
        ball.rough = 0.0f;
        b.sky = sky * fault;
        b.sun_light = kBlack;
        b.bodies = {ball};
        set(b);
        holds("the sky in a mirror ball", sky, look({-10.0f, 0.0f, 1500.6f}, {1.0f, 0.0f, 0.0f}), 1 << 12);
        // An edge over half the sun's disc: the sky left to the floor by it is all but a sliver (the edge is 2 units wide).
        Scene e = s;
        e.sky = kBlack;
        Body edge = flat(kKindRect, toward * 100.0f + float3(0.0f, 10.0f, 0.0f), toward, 10.0f, kBlack);
        edge.unseen = true;
        e.bodies.push_back(edge);
        set(e);
        holds("half the sun's disc behind an edge", paint * sun * (toward.z * 0.5f), look({0.0f, 0.0f, 1.0f}, kDown));
    }

    // A white metal of any roughness in an even room sends all of it back.
    for (const float rough : {0.1f, 0.4f, 0.8f}) {
        Body ball;
        ball.at = {0.0f, 0.0f, 0.0f};
        ball.size = 100.0f;
        ball.base = {1.0f, 1.0f, 1.0f};
        ball.metal = 1.0f;
        ball.rough = rough;
        set({.bodies = {ball}, .sky = sky * fault});
        holds("a white metal ball in an even room", sky, look({-300.0f, 0.0f, 50.0f}, {1.0f, 0.0f, 0.0f}), 1 << 16);
    }

    // The same ball, its shine under a clear coat's: the coat's share and the metal's under it are all there is.
    {
        Body ball;
        ball.size = 100.0f;
        ball.base = {1.0f, 1.0f, 1.0f};
        ball.metal = 1.0f;
        ball.rough = 0.4f;
        ball.coat = 1.0f;
        set({.bodies = {ball}, .sky = sky * fault});
        holds("a white metal ball under a clear coat", sky, look({-300.0f, 0.0f, 50.0f}, {1.0f, 0.0f, 0.0f}), 1 << 16);
    }

    // A white metal ball among small lamps, spread evenly all round it: seen over its whole face a ball mirrors every way
    // alike, so on average it shows what share of the sky the lamps cover times their light, whatever its roughness. Lamps with
    // no body are highlights alone; bodies of the list are met by the mirror's ray on a smooth ball, are highlights on a rough
    // one, and both by halves between: never lost, never twice. (A reference that gave a surface met on a path no highlight of
    // the lamps showed the rough ball black.)
    for (const bool body : {false, true}) {
        for (const float rough : {0.02f, 0.12f, 0.5f}) {
            if (!body && rough < 0.1f) {
                continue;  // a lamp no ray meets in a face this smooth is all in a few paths
            }
            constexpr int kRound = 200;
            Scene s;
            Body ball;
            ball.size = 1.0f;
            ball.base = {1.0f, 1.0f, 1.0f};
            ball.metal = 1.0f;
            ball.rough = rough;
            s.bodies = {ball};
            const float wide = 2.0f * std::sqrt(0.1f / kRound);  // its sine: 200 caps of pi s^2 over 4 pi, a tenth in all
            for (int k = 0; k < kRound; ++k) {
                const float z = 1.0f - (2.0f * static_cast<float>(k) + 1.0f) / kRound, turn = 2.39996323f * static_cast<float>(k);
                const float flat_ = std::sqrt(1.0f - z * z);
                const float3 at = float3(flat_ * std::cos(turn), flat_ * std::sin(turn), z) * 1000.0f;
                s.lamps.push_back({at, 1000.0f * wide, lamp * fault, body});
                if (body) {
                    Body glow_;
                    glow_.at = at;
                    glow_.size = 1000.0f * wide;
                    glow_.emit = lamp * fault;
                    glow_.light = glow_.listed = true;
                    s.bodies.push_back(glow_);
                }
            }
            set(s);
            char what[96];
            std::snprintf(what, sizeof(what), "a metal ball (%.2f) among lamps %s", static_cast<double>(rough), body ? "with bodies" : "with none");
            holds(what, lamp * 0.1f, [](uint& seed) {
                // Straight on, over the ball's face.
                const float2 u = rt_random2(seed);
                const float r = std::sqrt(u.x) * 0.9999f, turn = 2.0f * kRtPi * u.y;
                return ref_path({r * std::cos(turn), r * std::sin(turn), 10.0f}, kDown, 0.0f, false, 1.0f, seed);
            }, 1 << 19, 0.03);  // one widened lobe stands for the lamp's whole face (Karis 2013): near, not exact
        }
    }

    // A sheet that lets light by every way behind it, white: in an even room nothing is lost on either side.
    {
        Body leaf = flat(kKindRect, {0.0f, 0.0f, 0.0f}, kUp, 5.0f, {1.0f, 1.0f, 1.0f});
        leaf.transport = kPbrThin;
        leaf.through = {0.3f, 0.6f, 0.1f};
        set({.bodies = {leaf}, .sky = sky * fault});
        holds("a white leaf in an even room", sky, look({0.0f, 0.0f, 50.0f}, kDown), 1 << 16);
        // Backlit by the sun alone: its `through` share of it, by the cosine.
        Scene lit;
        lit.sun_light = sun * fault;
        lit.sun = toward;
        lit.bodies = {leaf};
        set(lit);
        holds("a leaf with the sun behind it", leaf.through * sun * toward.z, look({0.0f, 0.0f, -50.0f}, kUp), 1 << 12);
        // And by a lamp behind it.
        Scene lamp_behind;
        lamp_behind.lamps = {{{0.0f, 0.0f, 400.0f}, 20.0f, lamp * fault}};
        lamp_behind.bodies = {leaf};
        set(lamp_behind);
        holds("a leaf with a lamp behind it", leaf.through * lamp * (20.0f * 20.0f / (400.0f * 400.0f)), look({0.0f, 0.0f, -50.0f}, kUp), 1 << 12);
    }

    // Skin under a blue sky and beside a red lamp takes their hue as everything does.
    {
        Body skin = flat(kKindRect, {0.0f, 0.0f, 0.0f}, kUp, 5.0f, {0.8f, 0.5f, 0.4f});
        skin.scatter = {1.0f, 0.3f, 0.0f};
        set({.bodies = {skin}, .sky = sky * fault});
        holds("skin under a blue sky", skin.base * sky, look({0.0f, 0.0f, 50.0f}, kDown), 1 << 17);
    }

    // A closed room without a lamp: what its air carries (rt_room.hlsli), on a floor in the middle of a black ball: every way on is
    // the ball's radius long, the mean height of a cosine ray two thirds. The same floor under an open black sky takes none.
    {
        const float3 air(0.08f, 0.1f, 0.12f);
        g_room = float4(air.x * fault, air.y * fault, air.z * fault, 0.0f);
        Body floor = flat(kKindRect, {0.0f, 0.0f, 0.0f}, kUp, 5.0f, {0.5f, 0.5f, 0.5f}), ball;
        ball.kind = kKindInside;
        ball.size = 1000.0f;
        ball.base = kBlack;
        set({.bodies = {floor, ball}});
        holds("a closed room by its own air", floor.base * air * ((1.0f - std::exp(-1000.0f / kRtRoomWay)) * (1.0f + kRtRoomAbove * 2.0f / 3.0f)), look({0.0f, 0.0f, 50.0f}, kDown), 1 << 17);
        if (fault == 1.0f) {
            set({.bodies = {floor}});
            holds("the same floor in the open: none of it", {0.0f, 0.0f, 0.0f}, look({0.0f, 0.0f, 50.0f}, kDown), 1 << 12);
        }
        g_room = float4(0.0f, 0.0f, 0.0f, 0.0f);
    }

    // A pane at 60 degrees: its exact reflectance of the sky, the rest of the glow behind it through its colour.
    {
        Body pane = flat(kKindRect, {0.0f, 0.0f, 0.0f}, kUp, 50.0f, kBlack);
        pane.klass = kRtGlass;
        pane.ior = 1.5f;
        pane.rough = 0.0f;
        pane.through = {0.81f, 0.64f, 0.25f};  // a face takes its square root
        Body behind = flat(kKindRect, {0.0f, 0.0f, -100.0f}, kUp, 5000.0f, kBlack);
        behind.emit = lamp * fault;
        behind.light = true;
        set({.bodies = {pane, behind}, .sky = sky});
        // Fresnel's own formula: cos i 0.5, sin t = sin 60 / 1.5.
        const double ci = 0.5, ct = std::sqrt(1.0 - 0.75 / 2.25);
        const double rs = (ci - 1.5 * ct) / (ci + 1.5 * ct), rp = (1.5 * ci - ct) / (1.5 * ci + ct);
        const auto f = static_cast<float>(0.5 * (rs * rs + rp * rp));
        holds("a glass pane: F sky + (1 - F) what is behind it", sky * f + lamp * float3(0.9f, 0.8f, 0.5f) * (1.0f - f),
              look({-10.0f * std::sqrt(3.0f), 0.0f, 10.0f}, normalize(float3(std::sqrt(3.0f), 0.0f, -1.0f))), 1 << 20);
    }

    // The lobe's directions: a rough metal floor seen square on under a lit cap of the sky. The share of the lobe in the cap,
    // by the normals' distribution integrated here: the view straight down, a normal at t from the axis sends the ray 2 t.
    {
        const float rough = 0.5f, cap = 0.5f;  // radians from the axis
        const double a2 = std::pow(double{rough}, 4.0);
        double in_cap = 0.0, all = 0.0;
        const int steps = 200000;
        for (int i = 0; i < steps; ++i) {  // visible normals from straight above: D cos t, over the solid angle
            const double t = (i + 0.5) * (kPbrPi * 0.5) / steps, c = std::cos(t), d = c * c * (a2 - 1.0) + 1.0;
            const double w = a2 / (d * d) * c * std::sin(t);
            all += w;
            in_cap += 2.0 * t < cap ? w : 0.0;
        }
        holds("the share of a rough lobe in a cap", float3(1.0f, 1.0f, 1.0f) * static_cast<float>(in_cap / all), [&](uint& seed) {
            const float3 dir = rt_ggx_reflect_in(kUp, kUp, rough * rough * fault, 1.0f, rt_random2(seed));
            return dir.z > std::cos(cap) ? float3(1.0f, 1.0f, 1.0f) : float3(0.0f, 0.0f, 0.0f);
        });
    }

    // The lobe at a slant, where the facets hide one another: the share of its light near the horizon (under 0.15 of the way up)
    // and well over it, by the closure's own distribution and shadowing integrated here. Both the tracer's reflections and the
    // reference draw by this one function (rt_shader_rules_tests.cpp); their old ways are the planted faults.
    for (const float degrees : {60.0f, 75.0f}) {
        const float rough = 0.5f, alpha = rough * rough, slant = degrees * kPbrPi / 180.0f;
        const float3 v(std::sin(slant), 0.0f, std::cos(slant));
        double low = 0.0, high = 0.0, all = 0.0;
        const int rings = 1500, turns = 1500;
        for (int i = 0; i < rings; ++i) {
            const double z = (i + 0.5) / rings, across = std::sqrt(1.0 - z * z);
            for (int j = 0; j < turns; ++j) {
                const double phi = (j + 0.5) * 2.0 * kPbrPi / turns;
                const float3 l(static_cast<float>(across * std::cos(phi)), static_cast<float>(across * std::sin(phi)), static_cast<float>(z));
                const float3 h = normalize(l + v);
                const double w = double{pbr_ggx(h.z, h.x, h.y, alpha, alpha)} * pbr_smith(v.z, v.x, v.y, l.z, l.x, l.y, alpha, alpha) * z;
                all += w;
                low += z < 0.15 ? w : 0.0;
                high += z > 0.6 ? w : 0.0;
            }
        }
        const float3 truth(static_cast<float>(low / all), static_cast<float>(high / all), 1.0f);
        const auto seen = [](float3 l) { return float3(l.z > 0.0f && l.z < 0.15f ? 1.0f : 0.0f, l.z > 0.6f ? 1.0f : 0.0f, 1.0f); };
        const std::string name = "the lobe at " + std::to_string(static_cast<int>(degrees)) + " degrees, by the horizon and high up";
        holds(name.c_str(), truth, [&](uint& seed) { return seen(rt_ggx_way_random(kUp, v, kUp, alpha * fault * fault, 16u, seed)); }, 1 << 20, 0.02);
        const bool before = g_expect_off;
        g_expect_off = true;
        holds("  planted: every draw over the horizon kept", truth, [&](uint& seed) {
            float3 l = rt_ggx_reflect_in(kUp, v, alpha, 1.0f, rt_random2(seed));
            for (int draw = 0; draw < 16 && l.z <= 0.0f; ++draw) {
                l = rt_ggx_reflect_in(kUp, v, alpha, 1.0f, rt_random2(seed));
            }
            return seen(l);
        }, 1 << 18, 0.1);
        holds("  planted: the draws under it folded up", truth, [&](uint& seed) {
            const float3 l = rt_ggx_reflect_in(kUp, v, alpha, 1.0f, rt_random2(seed));
            return seen(float3(l.x, l.y, std::fabs(l.z)));
        }, 1 << 18, 0.1);
        g_expect_off = before;
    }
}

// The reflections' one draw of the lobe by two numbers (rt_sampling.hlsli rt_ggx_way) on rough metal, to grazing: the light of an even sky, of the horizon, of
// what stands high and of a lamp where the mirror's way goes, against the lobe summed over every way; how many ways end under the surface before they are
// held over it; and that numbers even over the picture stay even: 64 rays of a lattice, moved about at random, against the lobe's own scatter. The faults:
// the cap's draw as it comes, and a draw again by white numbers where the facets hide the first (as it was), four times and then the mirror's own way.
void one_draw_is_the_whole_lobe() {
    double off = 0.0, under = 0.0, planted_off = 0.0, scatter[2] = {0.0, 0.0};
    for (const float rough : {0.1f, 0.2f, 0.35f, 0.5f, 0.7f, 0.85f, 1.0f}) {
        for (const float degrees : {0.5f, 30.0f, 60.0f, 75.0f, 85.0f, 89.0f}) {
            const float alpha = rough * rough, slant = degrees * kPbrPi / 180.0f;
            const float3 v(std::sin(slant), 0.0f, std::cos(slant)), mirror(-v.x, 0.0f, v.z);
            const auto light = [&](const float3& l, double* sum, double weight) {
                sum[0] += weight;
                sum[1] += l.z < 0.15f ? weight : 0.0;
                sum[2] += weight * std::max(l.z, 0.0f);
                sum[3] += dot(l, mirror) > 0.94f ? weight : 0.0;
            };
            // The lobe over the visible normals' own points, each by its share: the closure's D and G2 (the cases above hold the two to it), without a ring too
            // coarse for a smooth metal's.
            double truth[4] = {}, plain[4] = {}, drawn[4] = {}, beneath = 0.0;
            const float bound = rt_ggx_bound(v.z, alpha);
            const int across = 700, count = 1 << 16;
            for (int i = 0; i < across; ++i) {
                for (int k = 0; k < across; ++k) {
                    const float3 l = rt_ggx_reflect_in(kUp, v, alpha, bound, float2((static_cast<float>(i) + 0.5f) / across, (static_cast<float>(k) + 0.5f) / across));
                    light(l, truth, rt_ggx_kept(kUp, v, l, alpha));
                    light(rt_held_over(l, kUp), plain, 1.0);
                }
            }
            for (int i = 0; i < count; ++i) {
                const float2 u((static_cast<float>(i) + 0.5f) / count, static_cast<float>(std::fmod(i * 0.6180339887498949, 1.0)));
                beneath += rt_ggx_drawn(kUp, v, alpha, u).z < 0.0f ? 1.0 / count : 0.0;
                const float3 l = rt_ggx_way(kUp, v, kUp, alpha, u);
                g_ok &= std::isfinite(l.x + l.y + l.z) && l.z >= 0.0f && std::fabs(dot(l, l) - 1.0f) < 1e-3f;
                light(l, drawn, 1.0);
            }
            under = std::max(under, beneath);
            for (int k = 1; k < 4; ++k) {
                off = std::max(off, std::fabs(drawn[k] / drawn[0] - truth[k] / truth[0]));
                planted_off = std::max(planted_off, std::fabs(plain[k] / plain[0] - truth[k] / truth[0]));
            }
            if (rough == 0.7f && degrees == 60.0f) {
                uint seed = 5u;
                const int rounds = 4000;
                for (int form = 0; form < 2; ++form) {
                    double square = 0.0;
                    for (int n = 0; n < rounds; ++n) {
                        const float2 moved = rt_random2(seed);
                        double sum = 0.0;
                        for (int i = 0; i < 64; ++i) {
                            float2 u(static_cast<float>(std::fmod(i * 0.7548776662466927 + moved.x, 1.0)), static_cast<float>(std::fmod(i * 0.5698402909980532 + moved.y, 1.0)));
                            float3 l = rt_ggx_way(kUp, v, kUp, alpha, u);
                            if (form == 1) {
                                l = mirror;
                                for (int draw = 0; draw < 4; ++draw) {
                                    const float3 way = rt_ggx_reflect_in(kUp, v, alpha, bound, u);
                                    if (rt_random(seed) < rt_ggx_kept(kUp, v, way, alpha)) {
                                        l = way;
                                        break;
                                    }
                                    u = rt_random2(seed);
                                }
                            }
                            sum += l.z / 64.0;
                        }
                        const double miss = sum - truth[2] / truth[0];
                        square += miss * miss / rounds;
                    }
                    scatter[form] = std::sqrt(square);
                }
            }
        }
    }
    const bool good = off < 0.015 && under < 0.004, refused = planted_off > 0.1 && scatter[1] > 1.7 * scatter[0];
    g_ok &= good && refused;
    std::printf("%s one draw of a rough metal's lobe: %.2f %% of the light elsewhere at most, %.2f %% of the ways under the surface\n", good ? "ok" : "FAIL", off * 100.0, under * 100.0);
    std::printf("%s   planted: the cap's draw as it comes, %.1f %% elsewhere; drawn again by white numbers, 64 even rays scatter %.1f times as much (%.4f, %.4f)\n",
                refused ? "refused" : "FAIL", planted_off * 100.0, scatter[1] / scatter[0], scatter[1], scatter[0]);

    // A face that leans from the smooth normal: no way goes under it, and the light from above stays nearer the smooth lobe's than it did drawn again.
    double folded_off = 0.0, again_off = 0.0, lowest = 1.0;
    for (const float rough : {0.3f, 0.5f, 0.7f}) {
        for (const float degrees : {30.0f, 60.0f, 75.0f}) {
            const float alpha = rough * rough, slant = degrees * kPbrPi / 180.0f, lean = 15.0f * kPbrPi / 180.0f;
            const float3 v(std::sin(slant), 0.0f, std::cos(slant)), face(std::sin(lean), 0.0f, std::cos(lean));
            double sums[3] = {}, over = 0.0;
            const int count = 1 << 16;
            for (int i = 0; i < count; ++i) {
                const float2 u((static_cast<float>(i) + 0.5f) / count, static_cast<float>(std::fmod(i * 0.6180339887498949, 1.0)));
                const float3 smooth = rt_ggx_way(kUp, v, kUp, alpha, u), way = rt_ggx_way(kUp, v, face, alpha, u);
                lowest = std::min(lowest, static_cast<double>(dot(way, face)));
                sums[0] += smooth.z / count;
                sums[1] += way.z / count;
                if (dot(smooth, face) > 0.0f) {
                    sums[2] += smooth.z;
                    over += 1.0;
                }
            }
            folded_off = std::max(folded_off, std::fabs(sums[1] / sums[0] - 1.0));
            again_off = std::max(again_off, std::fabs(sums[2] / over / sums[0] - 1.0));
        }
    }
    const bool held = lowest > -1e-5 && folded_off < again_off;
    g_ok &= held;
    std::printf("%s a face 15 degrees off the smooth normal: no way under it, the light from above %.1f %% off, drawn again %.1f %%\n", held ? "ok" : "FAIL", folded_off * 100.0,
                again_off * 100.0);
}

}  // namespace

// The room's light by the game's ambient colour and key light (rt_room.h) against the picture of a white ball lit from the eye, as the
// game lights it, a point of its disc at a time. By the mean of all its sides, as it was, the room keeps under half.
static void room_by_the_game() {
    const auto light = [](double v) { v = std::min(v, 1.0); return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    for (const auto& [ambient, key] : {std::pair{0.4, 0.8}, {0.2, 1.0}, {0.6, 0.0}, {0.0, 0.5}}) {
        double sum = 0.0, sides = 0.0;
        constexpr int kWays = 20000;
        for (int i = 0; i < kWays; ++i) {
            sum += light(ambient + key * std::sqrt(1.0 - (i + 0.5) / kWays));  // rings of the disc, of one area each
            sides += 0.5 * (light(ambient) + light(ambient + key * (i + 0.5) / kWays));
        }
        const double want = sum / kWays, got = galaxy::render::core::rt_room_seen(float(ambient), float(key)), mean = sides / kWays;
        const bool good = std::fabs(got - want) < 0.02 * want + 0.001 && (key == 0.0 || mean < 0.5 * want);
        std::printf("a room of ambient %.1f and key %.1f: %.3f, its ball's picture %.3f, by all its sides %.3f: %s\n", ambient, key, got, want, mean,
                    good ? "ok" : "FAIL");
        g_ok = g_ok && good;
    }
}

// A body that fills a part of the sky (rt_body_light.hlsli) on faces turned every way from it, against its light summed over the body:
// what the face takes of it, and where its shadow rays go, as often to each part as that part lights the face. By the body's middle
// alone, as it was, a wall beside it takes nothing, and a ray spread over its flat disc goes out along the ground.
static void body_that_fills_the_sky() {
    const float3 axis(0.0f, 0.0f, 1.0f);
    for (const float degrees : {30.0f, 72.5f, 89.0f}) {
        const float spread = std::tan(degrees * kPbrPi / 180.0f), least = std::cos(degrees * kPbrPi / 180.0f);
        for (const bool both : {false, true}) {
            for (const float turn : {0.0f, 40.0f, 75.0f, 90.0f, 110.0f, 180.0f}) {
                const float a = turn * kPbrPi / 180.0f;
                const float3 n(std::sin(a), 0.0f, std::cos(a));
                double takes = 0.0, square = 0.0, low = 0.0;  // of the light, what comes from under 20 degrees over the face's horizon
                constexpr int kRings = 1200, kTurns = 600;
                for (int i = 0; i < kRings; ++i) {
                    const double z = 1.0 - 2.0 * (i + 0.5) / kRings, across = std::sqrt(1.0 - z * z);
                    const double body = z >= least || (both && z <= -least) ? 1.0 : 0.0;
                    square += z >= least ? z * kTurns : 0.0;
                    for (int j = 0; j < kTurns && body > 0.0; ++j) {
                        const double to = across * std::cos(2.0 * kPbrPi * (j + 0.5) / kTurns) * n.x + z * n.z;
                        takes += std::max(to, 0.0);
                        low += to > 0.0 && to < 0.342 ? to : 0.0;
                    }
                }
                const double want = takes / square, want_low = takes > 0.0 ? low / takes : 0.0;
                const float3 way = rt_body_way(axis, spread, both, n);
                const double got = std::max(dot(way, n), 0.0f), middle = std::max(both ? std::fabs(n.z) : n.z, 0.0f);
                bool good = std::fabs(got - want) < 0.01 && std::fabs(length(way) - 1.0f) < 1e-3f;
                double seen = 0.0, off = 0.0;
                constexpr int kRays = 1 << 16;
                if (want > 0.02) {
                    for (int i = 0; i < kRays; ++i) {
                        uint seed = rt_hash(static_cast<uint>(i) * 26699u + 17u);
                        const float3 ray = rt_body_ray(axis, spread, both, n, rt_random2(seed));
                        const double to = dot(ray, n), on = both ? std::fabs(ray.z) : ray.z;
                        off += to < -1e-4 || on < least - 1e-3 ? 1.0 : 0.0;
                        seen += to < 0.342 ? 1.0 : 0.0;
                    }
                    good = good && off == 0.0 && std::fabs(seen / kRays - want_low) < 0.03;
                }
                if (degrees > 70.0f && turn == 90.0f) {  // the fault as it was: by the middle, a wall beside the body is black
                    good = good && middle < 0.01 && want > 0.3;
                }
                if (degrees == 72.5f && turn == 0.0f) {  // and its rays, spread over the flat disc, crowd at the rim
                    int rim = 0;
                    for (int i = 0; i < kRays; ++i) {
                        uint seed = rt_hash(static_cast<uint>(i) * 26699u + 17u);
                        rim += rt_within(axis, spread, rt_random2(seed)).z < 0.342f ? 1 : 0;
                    }
                    good = good && rim > 2 * want_low * kRays;
                }
                std::printf("a body of %.0f degrees%s, a face %.0f from it: takes %.3f, summed %.3f, by its middle %.3f; low rays %.3f, summed %.3f: %s\n", degrees,
                            both ? " and its like across" : "", turn, got, want, middle, seen / kRays, want_low, good ? "ok" : "FAIL");
                g_ok = g_ok && good;
            }
        }
    }
}

// A lamp's shadow ray never enters the lamp's own sphere (rt_body_light.hlsli rt_short_of_light), so what stands within it is asked by no ray and
// the walk need not test for it (rt_common.hlsli shadow_walk). The shader's own text over many lamps, places and aims, the points of the way
// against the sphere; from inside it no ray goes at all. Planted: a ray that ends ten units short of the point it aims at.
void a_shadow_ray_ends_before_its_lamp() {
    std::mt19937 rng(77u);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const auto way = [&] {
        const float z = 2.0f * u(rng) - 1.0f, a = 6.2831853f * u(rng), r = std::sqrt(std::max(1.0f - z * z, 0.0f));
        return float3{r * std::cos(a), r * std::sin(a), z};
    };
    int rays_ = 0, inside = 0, from_within = 0, planted = 0;
    double deepest = 0.0;
    for (int i = 0; i < 400000; ++i) {
        const float radius = std::exp(std::log(2.0f) + u(rng) * std::log(1000.0f));  // 2 to 2000 units
        const float away = radius * (0.5f + std::exp(u(rng) * std::log(200.0f)) - 1.0f);
        const float3 from = way() * (3000.0f * u(rng)), centre = from + way() * away;
        const float3 aim = centre + way() * (radius * std::cbrt(u(rng)));  // a point in the sphere, as every caller aims
        const float far_ = length(aim - from);
        const float3 dir = (aim - from) / std::max(far_, 1e-6f);
        const float4 place = {centre.x, centre.y, centre.z, radius};
        const float reach = rt_short_of_light(from, dir, far_, place);
        if (away < radius) {
            from_within += reach > 1.0f ? 1 : 0;
            continue;
        }
        if (!(reach > 1.0f)) {
            continue;
        }
        ++rays_;
        // The way's nearest point to the centre is where it is deepest.
        const auto depth = [&](float end) {
            const float t = std::clamp(dot(centre - from, dir), 0.0f, end);
            return radius - length(from + dir * t - centre);
        };
        const float in = depth(reach);
        deepest = std::max(deepest, static_cast<double>(in / away));
        inside += in > 2e-3f * std::max(away, 1.0f) ? 1 : 0;
        planted += depth(far_ - 10.0f) > 2e-3f * std::max(away, 1.0f) ? 1 : 0;
    }
    const bool good = rays_ > 300000 && inside == 0 && from_within == 0 && planted > rays_ / 2;
    g_ok = g_ok && good;
    std::printf("a lamp's shadow ray: %d rays, %d inside its sphere (deepest %.1e of the way), %d from within; ten short: %d: %s\n", rays_, inside, deepest,
                from_within, planted, good ? "ok" : "FAIL");
}

int main() {
    room_by_the_game();
    body_that_fills_the_sky();
    a_shadow_ray_ends_before_its_lamp();
    one_draw_is_the_whole_lobe();
    cases(1.0f);
    std::printf("planted: a tenth too much\n");
    g_expect_off = true;
    cases(1.1f);
    std::printf(g_ok ? "PASS\n" : "FAILED\n");
    return g_ok ? 0 : 1;
}
