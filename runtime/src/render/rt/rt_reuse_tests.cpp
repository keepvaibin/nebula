// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the tracer keeps from frame to frame adds no light and takes none. Its lamps and its bounce light are estimates shared
// between pixels and frames; shared wrongly they look smooth and are the wrong brightness, which no picture says. Here the
// shaders' own text (rt_lights_reuse.hlsli, rt_indirect_reuse.hlsli) runs a row of pixels for many frames in two small scenes
// whose light is worked out whole beside it:
//   lamps past a plate: both sides of its shadow's edge, the penumbra between, with one lamp and with eight;
//   a room with a wall across it and a bright strip in its ceiling: both sides of the wall, up to its foot.
// And the unified denoiser's averages over time (rt_history.hlsli): a still wall whose rays seldom meet a bright thing keeps its light, a
// light that changes is followed in its brightness and in its colour alone, a lone spike is cut and a seldom light is not, and the blur over
// space reaches as far as the light's distance and the lobe allow.
// Fixed random numbers: the same on every machine. Each scene is run again with the neighbours taken to see what the pixel sees
// (no shadow asked of them), and each rule over time and space by the fault it is there for, which must be refused.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <utility>
#include <vector>

#include "rt_shader_words.h"

namespace galaxy::pbr {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100)  // a shader's parameter that its form no longer reads
#endif

static bool g_blind = false;  // the planted fault: a place that is not the pixel's own sees everything
static float3 g_pixel;        // the pixel's own place
static bool elsewhere(float3 at) { return std::abs(at.x - g_pixel.x) > 1e-4f; }

// ---- The lamps: in a plane over the row, a plate between. A lamp's points lie along x (its disc seen from its side).
struct Lamp {
    float3 at;
    float radius, light;
};
static std::vector<Lamp> g_lamps;
constexpr float kPlateHigh = 1.0f, kPlateEnd = 0.0f;  // the plate: z 1, from x -20 to 0
constexpr uint kPoints = 256u;

// What the pixels are made of: what the body shows of the light on it, what the face mirrors, how rough it is. The eye stands to the left, over the floor.
struct Stuff {
    float body = 1.0f, mirror = 0.0f, rough = 1.0f;
};
static Stuff g_stuff;
float lamp_shows(uint index, float3 at, float3 n, float3& light, float4& place, uint& slot) {
    const Lamp& l = g_lamps[index];
    const float3 to = l.at - at;
    const float far2 = dot(to, to);
    const float lays = l.light * l.radius * l.radius / far2 * saturate(dot(n, to) / std::sqrt(far2));
    light = {lays, lays, lays};
    place = {l.at.x, l.at.y, l.at.z, l.radius};
    slot = index;
    if (!(g_stuff.mirror > 0.0f)) {
        return lays * g_stuff.body;
    }
    const float3 eye = {-3.0f, 0.0f, 1.5f}, v = normalize(eye - at), h = normalize(to / std::sqrt(far2) + v);
    const float alpha = std::min(g_stuff.rough * g_stuff.rough + 0.5f * l.radius / std::sqrt(far2), 1.0f), a2 = alpha * alpha, nh = saturate(dot(n, h)), d = nh * nh * (a2 - 1.0f) + 1.0f;
    return lays * (g_stuff.body + g_stuff.mirror * 0.25f * a2 / (d * d));
}
static bool lamp_clear(float3 from, float4 place, uint point_) {
    const float x = place.x + (2.0f * (static_cast<float>(point_) + 0.5f) / static_cast<float>(kPoints) - 1.0f) * place.w;
    const float cross = from.x + (x - from.x) * (kPlateHigh / place.z);
    return cross > kPlateEnd || cross < -20.0f;
}
bool lamp_reaches(float3 from, float4 place, uint, uint point_) { return (g_blind && elsewhere(from)) || lamp_clear(from, place, point_); }

// ---- The room: floor z 0, ceiling z 2, a wall at x 0 from the floor to kWall.
constexpr float kRoomHigh = 2.0f, kWall = 0.5f;
static float g_wall = kWall;  // how high it stands now (straddled)
// Or a roof with a round hole in it, over a floor far from the eye (the_sky_through_a_hole): eye space, the eye at 0.
static bool g_roof = false;
constexpr float kRoof = 600.0f, kHole = 150.0f;
static const float3 kHoleAt = {1300.0f, 0.0f, kRoof};
static bool roof_open(float3 at, float3 way) {
    const float t = (kRoof - at.z) / way.z, x = at.x + way.x * t - kHoleAt.x, y = at.y + way.y * t - kHoleAt.y;
    return x * x + y * y < kHole * kHole;
}
static bool room_sees(float3 at, float3 sample) {
    if (sample.z < kRoomHigh - 1e-3f) {
        return true;  // on the wall, which each side has its own face of (its normal tells them apart below)
    }
    if (at.x * sample.x >= 0.0f) {
        return true;
    }
    return sample.z * at.x / (at.x - sample.x) >= g_wall;
}
bool gi_sees(float3 at, float3 n, float3 sample) {
    if (g_roof) {
        return sample.z > at.z && (sample.z < kRoof + 1.0f || roof_open(at, sample - at));
    }
    if (g_blind && elsewhere(at)) {
        return true;
    }
    if (dot(n, sample - at) <= 0.0f) {
        return false;
    }
    // A sample on the wall lies a hair off its face, on the side it was seen from.
    return sample.z < kRoomHigh - 1e-3f ? sample.x * at.x > 0.0f : room_sees(at, sample);
}

float rsqrt(float x) { return 1.0f / std::sqrt(x); }
#include "../../../shaders/rt/rt_safe.hlsli"
#include "../../../shaders/rt/rt_denoise_packed.hlsli"
#include "../../../shaders/rt/rt_history.hlsli"
#include "../../../shaders/rt/rt_indirect_reuse.hlsli"
#include "../../../shaders/rt/rt_lights_reuse.hlsli"
#include "../../../shaders/rt/rt_box.hlsli"
#include "../../../shaders/rt/rt_strong.hlsli"
#include "../../../shaders/rt/rt_hit_record.hlsli"

// ---- The radiance cache's table while threads write into it: one step on it is one load or one exchange of a word. A thread stands still between two steps
// for as long as others take: it is run again from its start with the answers it had, does one step more, and what it says after that is not heard.
struct SharcThread {
    std::vector<uint> had;
    bool other_first = false;  // the two halves of a load read the other way round (nothing promises their order)
};
struct SharcWords {
    std::vector<uint> words;
    SharcThread* runs = nullptr;
    std::size_t at = 0u;
    bool stepped = false, stopped = false;
    template <class Step>
    uint next(const Step& step) {
        if (at < runs->had.size()) {
            return runs->had[at++];
        }
        if (stepped) {
            stopped = true;
            return 0u;
        }
        stepped = true;
        runs->had.push_back(step());
        return runs->had[at++];
    }
    uint2 Load2(uint byte) {
        const uint one = next([&] { return words[byte / 4u + (runs->other_first ? 1u : 0u)]; }), two = next([&] { return words[byte / 4u + (runs->other_first ? 0u : 1u)]; });
        uint2 held = runs->other_first ? uint2{two, one} : uint2{one, two};
        held.y = g_blind && held.x != 0u && held.y == 0u ? 0xFFFFFFFFu : held.y;  // the fault: a slot half taken is another key's
        return held;
    }
    void InterlockedCompareExchange(uint byte, uint against, uint value, uint& was) {
        was = next([&] {
            const uint stood = words[byte / 4u];
            words[byte / 4u] = stood == against ? value : stood;
            return stood;
        });
    }
};
static SharcWords g_sharc_hash_rw;
static const uint kSharcCells = 16u;
#define NEBULA_RT_SHARC_WRITE 1
#include "../../../shaders/rt/rt_sharc_take.hlsli"

static const float3 kUp = {0.0f, 0.0f, 1.0f};
static bool g_ok = true;

// The bounce pass's sharing over a list (rt_indirect.hlsl takes them one by one).
static GiReservoir gi_shared(GiReservoir fresh, const GiOther* others, uint count, float3 x, float3 n, float most, float3& shown, uint& seed) {
    GiSum sums = gi_none();
    for (uint k = 0u; k < count; ++k) {
        gi_add(sums, fresh, others[k], x, n, seed);
    }
    return gi_end(sums, fresh, fresh.light, x, n, most, shown, seed);
}
// The pass whole, for a pixel of a row: its ray, `others` (the first its own from the frame before, where `count` is not 0 and it has one), and in the
// pixel's turn its own kept sample looked at again in place of a new ray. `meets`: what a ray from `x` along a way finds.
template <typename Meets>
static GiReservoir gi_passed(const Meets& meets, GiOther* others, uint count, int pixel, int frame, float3 x, float3 n, float most, bool looks, float3& shown, uint& seed) {
    const uint across = static_cast<uint>(pixel), turn = static_cast<uint>(frame);
    const bool own = count != 0u && others[0].own, again = looks && own && gi_looks_again(turn) && gi_may_look(others[0], x, n);
    GiReservoir fresh = meets(again ? normalize(others[0].r.at - x) : rt_cosine(n, rt_random2(seed)));
    float3 given = fresh.light;
    GiSum sums = gi_none();
    if (again) {
        fresh = gi_again(others[0], fresh, true, x, n, most, given);
        count = 0u;
    }
    for (uint k = 0u; k < count; ++k) {
        others[k].sure = others[k].own && gi_sure(across, 0u, turn, 1u);
        gi_add(sums, fresh, others[k], x, n, seed);
    }
    return gi_end(sums, fresh, given, x, n, most, shown, seed);
}

// The mean over each span of the row against the truth's. `most`: how far off a span may be.
static void judge(const char* what, const std::vector<float>& x, const std::vector<double>& got, const std::vector<double>& truth,
                  const std::vector<float>& spans, double most) {
    double worst = 0.0;
    std::printf("%-34s", what);
    for (size_t i = 0; i + 1 < spans.size(); ++i) {
        double a = 0.0, b = 0.0;
        for (size_t k = 0; k < x.size(); ++k) {
            if (x[k] >= spans[i] && x[k] < spans[i + 1]) {
                a += got[k];
                b += truth[k];
            }
        }
        const double share = b > 0.0 ? a / b : (a > 0.0 ? 9.0 : 1.0);
        worst = std::max(worst, std::abs(share - 1.0));
        std::printf(" %.3f", share);
    }
    const bool good = g_blind ? worst > 4.0 * most : worst <= most;
    g_ok = g_ok && good;
    std::printf("  worst %.2f %%: %s\n", worst * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

static void lamps(int count, int frames) {
    constexpr int kRow = 128;
    constexpr float kStep = 0.02f;
    g_lamps.clear();
    for (int k = 0; k < count; ++k) {
        g_lamps.push_back({{(static_cast<float>(k) - 0.5f * static_cast<float>(count - 1)) * 1.1f, 0.0f, 3.0f}, 0.06f, 100.0f});
    }
    std::vector<float> x(kRow);
    std::vector<double> truth(kRow), got(kRow);
    for (int i = 0; i < kRow; ++i) {
        x[static_cast<size_t>(i)] = (static_cast<float>(i) - 0.5f * kRow + 0.5f) * kStep + (count == 1 ? 0.0f : 0.1f);
        for (uint k = 0; k < g_lamps.size(); ++k) {
            float3 light;
            float4 place;
            uint slot;
            const float3 at = {x[static_cast<size_t>(i)], 0.0f, 0.0f};
            lamp_shows(k, at, kUp, light, place, slot);
            int clear = 0;
            for (uint p = 0; p < kPoints; ++p) {
                clear += lamp_clear(at, place, p) ? 1 : 0;
            }
            truth[static_cast<size_t>(i)] += static_cast<double>(light.x) * clear / kPoints;
        }
    }
    const LampSample nothing = {0xFFFFFFFFu, 0u, 0.0f, 0.0f, 0.0f, {}, {}, 0u};
    std::vector<LampSample> before(kRow, nothing), now(kRow, nothing);
    const int warm = 60;
    for (int f = 0; f < frames + warm; ++f) {
        for (int i = 0; i < kRow; ++i) {
            uint seed = rt_hash(static_cast<uint>(f) * 4096u + static_cast<uint>(i) + 1u);
            const float3 at = {x[static_cast<size_t>(i)], 0.0f, 0.0f};
            g_pixel = at;
            LampSample canon = nothing;
            canon.count = static_cast<float>(count);
            canon.point_ = std::min(static_cast<uint>(rt_random(seed) * static_cast<float>(kPoints)), kPoints - 1u);
            float sum = 0.0f;
            for (uint k = 0; k < g_lamps.size(); ++k) {
                float3 light;
                float4 place;
                uint slot;
                const float mine = lamp_shows(k, at, kUp, light, place, slot);
                sum += mine;
                if (rt_random(seed) * sum < mine) {
                    canon.index = k;
                    canon.shows = mine;
                    canon.light = light;
                    canon.place = place;
                    canon.slot = slot;
                }
            }
            canon.weight = sum / canon.shows;
            LampOther others[kLampOthers] = {};
            uint asked = 0u;
            for (uint k = 0; k < kLampOthers && f > 0; ++k) {
                const float u = rt_random(seed);
                const int j = k == 0u ? i : i + static_cast<int>(std::floor((u * 2.0f - 1.0f) * 16.0f + 0.5f));
                if (j < 0 || j >= kRow) {
                    continue;
                }
                const LampSample& was = before[static_cast<size_t>(j)];
                const float3 there = {x[static_cast<size_t>(j)], 0.0f, 0.0f};
                others[asked++] = {was.index, was.point_, was.weight, was.count, there, kUp, there, k == 0u};
            }
            LampSample& r = now[static_cast<size_t>(i)];
            r = lamp_share(canon, true, others, asked, at, kUp, at, 20.0f, seed);
            if (f >= warm) {
                got[static_cast<size_t>(i)] += static_cast<double>(r.light.x * r.weight) / frames;
            }
        }
        before.swap(now);
    }
    char what[64];
    std::snprintf(what, sizeof(what), "%d lamp%s past a plate", count, count == 1 ? "" : "s");
    // One lamp: from the penumbra's edge on, the dark side has nothing to be a share of.
    judge(what, x, got, truth, count == 1 ? std::vector<float>{-0.04f, 0.04f, 0.1f, 0.2f, 0.4f, 2.0f} : std::vector<float>{-2.0f, -0.6f, -0.2f, 0.0f, 0.1f, 0.2f, 0.6f, 2.0f},
          0.02);
}

static float ceiling(float x) { return x > 0.8f && x < 1.2f ? 10.0f : 0.1f; }
static void room(int frames) {
    constexpr int kRow = 128;
    constexpr float kOwn = 0.05f;  // the wall's own light
    // What a ray from (x, 0) meets: `s` the sine of its way in the plane across the room.
    const auto meets = [](float x, float3 dir) {
        GiReservoir r;
        r.m = 1.0f;
        r.w = 0.0f;
        const float wall = std::abs(dir.x) > 1e-6f ? -x / dir.x : -1.0f;
        if (wall > 0.0f && wall * dir.z < kWall) {
            const float side = x > 0.0f ? 1.0f : -1.0f;
            r.at = {side * 1e-4f, wall * dir.y, wall * dir.z};
            r.n = {side, 0.0f, 0.0f};
            r.light = {kOwn, kOwn, kOwn};
        } else {
            const float t = kRoomHigh / std::max(dir.z, 1e-6f);
            r.at = {x + dir.x * t, dir.y * t, kRoomHigh};
            r.n = {0.0f, 0.0f, -1.0f};
            const float l = ceiling(r.at.x);
            r.light = {l, l, l};
        }
        return r;
    };
    std::vector<float> x(kRow);
    std::vector<double> truth(kRow), got(kRow);
    for (int i = 0; i < kRow; ++i) {
        x[static_cast<size_t>(i)] = (static_cast<float>(i) + 0.5f) / kRow * 2.0f - 1.0f;
        // The room is the same all along y: its light is the mean over the sine across it.
        const int steps = 20000;
        for (int k = 0; k < steps; ++k) {
            const float s = (static_cast<float>(k) + 0.5f) / steps * 2.0f - 1.0f;
            truth[static_cast<size_t>(i)] += static_cast<double>(meets(x[static_cast<size_t>(i)], {s, 0.0f, std::sqrt(1.0f - s * s)}).light.x) / steps;
        }
    }
    GiReservoir nothing;
    nothing.m = nothing.w = 0.0f;
    std::vector<GiReservoir> before(kRow, nothing), now(kRow, nothing);
    const int warm = 60;
    for (int f = 0; f < frames + warm; ++f) {
        for (int i = 0; i < kRow; ++i) {
            uint seed = rt_hash(static_cast<uint>(f) * 4096u + static_cast<uint>(i) + 7u);
            const float3 at = {x[static_cast<size_t>(i)], 0.0f, 0.0f};
            g_pixel = at;
            GiOther others[3];
            uint count = 0u;
            for (uint k = 0; k < 2u && f > 0; ++k) {  // the pass's: its own and one neighbour
                const int j = k == 0u ? i : i + static_cast<int>(std::floor((rt_random(seed) * 2.0f - 1.0f) * 16.0f + 0.5f));
                if (j < 0 || j >= kRow) {
                    continue;
                }
                others[count].r = before[static_cast<size_t>(j)];
                others[count].at = {x[static_cast<size_t>(j)], 0.0f, 0.0f};
                others[count].n = kUp;
                others[count].own = k == 0u;
                ++count;
            }
            float3 shown;
            GiReservoir& r = now[static_cast<size_t>(i)];
            r = gi_passed([&](float3 way) { return meets(at.x, way); }, others, count, i, f, at, kUp, 30.0f, true, shown, seed);
            if (f >= warm) {
                got[static_cast<size_t>(i)] += static_cast<double>(shown.x) / frames;
            }
        }
        before.swap(now);
    }
    judge("bounce light either side of a wall", x, got, truth, {-1.0f, -0.6f, -0.3f, -0.1f, 0.0f, 0.1f, 0.3f, 0.6f, 1.0f}, 0.02);
}

// The sky through a hole in a roof, on a floor 1200 to 1456 units from the eye, under a dome of 9000: each pixel's light over time against the share of its
// rays that go out by the hole. The fault: a sky sample stands where the eye's own ray meets the dome, a tenth of a turn beside its way.
static void the_sky_through_a_hole(int frames) {
    constexpr int kRow = 128;
    constexpr float kDome = 9000.0f, kLooks = 20000.0f, kDark = 0.02f;
    const bool fault = std::exchange(g_blind, false);
    g_roof = true;
    const auto place = [](int i) { return float3{1200.0f + 2.0f * static_cast<float>(i), 0.0f, 0.0f}; };
    const auto meets = [&](float3 at, float3 dir) {
        GiReservoir r;
        r.m = 1.0f;
        r.w = 0.0f;
        r.n = {-dir.x, -dir.y, -dir.z};
        if (roof_open(at, dir)) {
            r.at = fault ? dir * kDome : gi_sky_at(at, dir, kLooks);
            r.light = {1.0f, 1.0f, 1.0f};
            return r;
        }
        r.at = at + dir * (kRoof / std::max(dir.z, 1e-6f));
        r.light = {kDark, kDark, kDark};
        return r;
    };
    std::vector<float> x(kRow);
    std::vector<double> truth(kRow), got(kRow);
    GiReservoir nothing;
    nothing.m = nothing.w = 0.0f;
    std::vector<GiReservoir> before(kRow, nothing), now(kRow, nothing);
    const int warm = 60;
    for (int i = 0; i < kRow; ++i) {
        x[static_cast<size_t>(i)] = static_cast<float>(i);
        uint seed = rt_hash(static_cast<uint>(i) + 31u);
        for (int k = 0; k < 100000; ++k) {
            const float2 u = {(static_cast<float>(k) + rt_random(seed)) / 100000.0f, rt_random(seed)};
            truth[static_cast<size_t>(i)] += static_cast<double>(meets(place(i), rt_cosine(kUp, u)).light.x) / 100000.0;
        }
    }
    for (int f = 0; f < frames + warm; ++f) {
        for (int i = 0; i < kRow; ++i) {
            uint seed = rt_hash(static_cast<uint>(f) * 4096u + static_cast<uint>(i) + 5u);
            const float3 at = place(i);
            GiOther others[2];
            uint count = 0u;
            for (uint k = 0; k < 2u && f > 0; ++k) {  // the pass's: its own and one neighbour
                const int j = k == 0u ? i : i + static_cast<int>(std::floor((rt_random(seed) * 2.0f - 1.0f) * 16.0f + 0.5f));
                if (j < 0 || j >= kRow) {
                    continue;
                }
                others[count++] = {before[static_cast<size_t>(j)], place(j), kUp, k == 0u, false};
            }
            float3 shown;
            now[static_cast<size_t>(i)] = gi_passed([&](float3 way) { return meets(at, way); }, others, count, i, f, at, kUp, 20.0f, true, shown, seed);
            if (f >= warm) {
                got[static_cast<size_t>(i)] += static_cast<double>(shown.x) / frames;
            }
        }
        before.swap(now);
    }
    g_roof = false;
    g_blind = fault;
    judge("the sky through a hole in a roof", x, got, truth, {0.0f, 32.0f, 64.0f, 96.0f, 128.0f}, 0.02);
}

// Open ground under an even light as far off as a glowing body is looked for, each pixel sharing its sample with its own of the frame before and a neighbour's: the
// light comes from every way alike. Planted (g_blind): the place is kept held to a half float's range, each axis by itself.
static void a_far_light_keeps_its_way() {
    constexpr int kAcross = 48;
    constexpr float kApart = 4.0f, kFar = 200000.0f;  // units: between the pixels, to the light
    const float3 middle = {0.0f, 3500.0f, -2200.0f};  // the eye at 0, the ground below and before it
    GiReservoir nothing;
    nothing.m = nothing.w = 0.0f;
    std::vector<GiReservoir> before(kAcross * kAcross, nothing), now(kAcross * kAcross, nothing);
    double side = 0.0, along = 0.0, all = 0.0;
    const int warm = 60, frames = 1600;
    for (int f = 0; f < warm + frames; ++f) {
        for (int i = 0; i < kAcross * kAcross; ++i) {
            const auto stands = [&](int k) {
                return float3{middle.x + kApart * static_cast<float>(k % kAcross), middle.y + kApart * static_cast<float>(k / kAcross), middle.z};
            };
            uint seed = rt_hash(static_cast<uint>(f) * 65536u + static_cast<uint>(i) + 11u);
            const float3 at = stands(i), dir = rt_cosine(kUp, rt_random2(seed));
            GiReservoir fresh;
            fresh.m = 1.0f;
            fresh.w = 0.0f;
            fresh.at = gi_sky_at(at, dir, kFar);
            fresh.n = dir * -1.0f;
            fresh.light = {4.0f * dir.x * dir.x, 4.0f * dir.y * dir.y, 1.0f};  // each 1 in the mean over the cosine
            GiSum sums = gi_none();
            for (uint k = 0; k < 2u && f > 0; ++k) {
                const int dx = static_cast<int>(rt_random(seed) * 17.0f) - 8, dy = static_cast<int>(rt_random(seed) * 17.0f) - 8;
                const int x = i % kAcross + (k == 0u ? 0 : dx), y = i / kAcross + (k == 0u ? 0 : dy);
                if (x < 0 || y < 0 || x >= kAcross || y >= kAcross) {
                    continue;
                }
                const int j = y * kAcross + x;
                g_pixel = at;
                gi_add(sums, fresh, GiOther{before[static_cast<size_t>(j)], stands(j), kUp, k == 0u, true}, at, kUp, seed);
            }
            float3 shown;
            GiReservoir& kept = now[static_cast<size_t>(i)];
            kept = gi_end(sums, fresh, fresh.light, at, kUp, 20.0f, shown, seed);
            kept.at = g_blind ? rt_finite(kept.at) : gi_place_kept(kept.at);
            if (f >= warm) {
                side += static_cast<double>(shown.x);
                along += static_cast<double>(shown.y);
                all += static_cast<double>(shown.z);
            }
        }
        before.swap(now);
    }
    const double n = static_cast<double>(frames) * kAcross * kAcross;
    side /= n;
    along /= n;
    all /= n;
    const double worst = std::max({std::abs(side - 1.0), std::abs(along - 1.0), std::abs(all - 1.0)});
    const bool good = g_blind ? worst > 0.1 : worst < 0.03;
    g_ok = g_ok && good;
    std::printf("open ground under a far even light, by the ways across, along, and all: %.3f %.3f %.3f: %s\n", side, along, all,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The pixel's own reservoir of the frame before was drawn by another pixel of its block, up to a pixel and a half away: over a wall's top
// that one sees a light and the pixel does not. What is hidden from the pixel brings it nothing, its own history or a neighbour's; with the
// wall gone, or lower, it brings its light; and over a moving eye each pixel takes what it sees itself. Planted (g_blind): what drew it is
// believed, as a sample of the pixel's own surface once was (0.48 of the light through the wall).
static void straddled() {
    const float3 light = {1.0f, 1.0f, 1.0f}, sample = {-0.5f, 0.0f, kRoomHigh}, down = {0.0f, 0.0f, -1.0f};
    const auto brought = [&](float x, float q, float high, bool own) {
        GiReservoir fresh;  // its new ray met nothing that shines
        fresh.at = {x + 0.1f, 0.0f, kRoomHigh};
        fresh.n = down;
        fresh.light = {0.0f, 0.0f, 0.0f};
        fresh.m = 1.0f;
        fresh.w = 0.0f;
        GiOther others[3];
        for (GiOther& o : others) {
            o = {fresh, {q, 0.0f, 0.0f}, kUp, false, false};
        }
        others[0].r.at = sample;
        others[0].r.light = light;
        others[0].r.m = 30.0f;
        others[0].r.w = 1.0f / gi_target(light, sample, {q, 0.0f, 0.0f}, kUp);
        others[0].own = own;
        g_wall = high;
        g_pixel = {q, 0.0f, 0.0f};
        float3 shown;
        uint seed = 5u;
        (void)gi_shared(fresh, others, 1u, {x, 0.0f, 0.0f}, kUp, 30.0f, shown, seed);
        g_wall = kWall;
        return shown.x;
    };
    bool hidden = true, open_ = true, eye = true;
    float through = 0.0f;
    for (const bool own : {true, false}) {
        through = std::max(through, brought(0.16f, 0.17f, kWall, own));
        hidden = hidden && brought(0.16f, 0.17f, kWall, own) == 0.0f;
        open_ = open_ && brought(0.16f, 0.17f, 0.0f, own) > 0.1f && brought(0.17f, 0.16f, kWall, own) > 0.1f;
        // The wall rises past the way to the light between two frames, and falls again.
        open_ = open_ && brought(0.16f, 0.16f, 0.48f, own) > 0.1f && brought(0.16f, 0.16f, 0.48f, own) == brought(0.16f, 0.16f, 0.0f, own);
        hidden = hidden && brought(0.16f, 0.16f, 0.49f, own) == 0.0f;
        // The eye moves: pixels across the edge, each from a place a little to either side.
        for (int k = 0; k < 60; ++k) {
            const float x = 0.02f + 0.005f * static_cast<float>(k);
            for (const float off : {-0.012f, 0.0f, 0.012f}) {
                const float got = brought(x, x + off, kWall, own);
                eye = eye && (room_sees({x, 0.0f, 0.0f}, sample) ? got > 0.0f : got == 0.0f);
            }
        }
    }
    const bool good = g_blind ? !hidden && through > 0.1f && !eye : hidden && open_ && eye;
    g_ok = g_ok && good;
    std::printf("a light over a wall's top, hidden from the pixel and not from what drew it: %.6f brought: %s\n", through, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A beach under a sky as bright as the sand is, of another colour, 300 frames on: how far a pixel's average of 30 frames strays from the mean of
// the two, in one sample's colour, by the neighbours a frame (`around`, asked `one_in` so many). Whole: all the samples are shown by their shares; the fault, the
// one kept.
static double colour_strays(uint around, uint one_in, float most, bool whole) {
    constexpr int kSide = 96, kFrames = 300;
    const float3 warm = {1.4f, 1.0f, 0.2f}, cold = {0.6f, 1.0f, 1.8f};
    const float even = rt_lum(warm) / rt_lum(cold);
    GiReservoir nothing;
    nothing.m = nothing.w = 0.0f;
    std::vector<GiReservoir> before(kSide * kSide, nothing), now(kSide * kSide, nothing);
    std::vector<double> slow(kSide * kSide);
    g_wall = 0.0f;
    for (int f = 0; f < kFrames; ++f) {
        for (int p = 0; p < kSide * kSide; ++p) {
            uint seed = rt_hash(static_cast<uint>(f) * 16384u + static_cast<uint>(p) + 3u);
            const auto stands = [](int q) { return float3{static_cast<float>(q % kSide) * 1e-3f, static_cast<float>(q / kSide) * 1e-3f, 0.0f}; };
            const float3 at = stands(p), dir = rt_cosine(kUp, rt_random2(seed));
            GiReservoir fresh;
            fresh.at = at + dir * 1000.0f;
            fresh.n = dir * -1.0f;
            fresh.light = rt_random(seed) < 0.5f ? warm : cold * even;
            fresh.m = 1.0f;
            fresh.w = 0.0f;
            GiOther others[3];
            uint count = 0u;
            for (uint k = 0u; k < 1u + ((static_cast<uint>(p) * 7u + static_cast<uint>(f)) % one_in == 0u ? around : 0u) && f > 0; ++k) {
                const int dx = k == 0u ? 0 : static_cast<int>(rt_random(seed) * 25.0f) - 12, dy = k == 0u ? 0 : static_cast<int>(rt_random(seed) * 25.0f) - 12;
                const int q = (p / kSide + dy + kSide) % kSide * kSide + (p % kSide + dx + kSide) % kSide;
                others[count++] = {before[static_cast<size_t>(q)], stands(q), kUp, k == 0u, true};
            }
            float3 shown;
            GiReservoir& r = now[static_cast<size_t>(p)];
            r = gi_shared(fresh, others, count, at, kUp, most, shown, seed);
            if (!whole) {
                shown = r.light * (rt_lum(shown) / rt_lum(r.light));
            }
            double& s = slow[static_cast<size_t>(p)];
            s += (static_cast<double>(shown.x - shown.z) - s) / std::min(f + 1, 30);
        }
        before.swap(now);
    }
    g_wall = kWall;
    double mean = 0.0, square = 0.0;
    for (const double s : slow) {
        mean += s / (kSide * kSide);
    }
    for (const double s : slow) {
        square += (s - mean) * (s - mean) / (kSide * kSide);
    }
    return std::sqrt(square) / (static_cast<double>(warm.x - warm.z + (cold.z - cold.x) * even) * 0.5);
}
// What a kept sample stands for goes with what it says: twenty rays' sample that is seen from here counts twenty in the next frame, a dark one too; one hidden
// behind the wall leaves the new ray's count of one, and so does another pixel's too near to be weighed here; the pixel's own counts from however near where it stood still.
static void a_count_goes_with_its_sample() {
    const float3 sample = {-0.5f, 0.0f, kRoomHigh}, down = {0.0f, 0.0f, -1.0f};
    const auto counted = [&](float x, float3 at, float light, bool own = true) {
        GiReservoir fresh;
        fresh.at = {x + 0.1f, 0.0f, kRoomHigh};
        fresh.n = down;
        fresh.light = {0.1f, 0.1f, 0.1f};
        fresh.m = 1.0f;
        fresh.w = 0.0f;
        GiOther other = {fresh, {0.17f, 0.0f, 0.0f}, kUp, own, false};
        other.r.at = at;
        other.r.light = {light, light, light};
        other.r.m = 19.0f;
        other.r.w = light > 0.0f ? 1.0f : 0.0f;
        g_pixel = other.at;
        float3 shown;
        uint seed = 5u;
        return gi_shared(fresh, &other, 1u, {x, 0.0f, 0.0f}, kUp, 30.0f, shown, seed).m;
    };
    const float seen = counted(0.18f, sample, 1.0f), dark = counted(0.18f, sample, 0.0f), hidden = counted(0.16f, sample, 1.0f), near_ = counted(0.18f, {0.1799f, 0.0f, 0.0005f}, 1.0f, false), own_near = counted(0.17f, {0.1699f, 0.0f, 0.0012f}, 1.0f),
                own_moved = counted(0.18f, {0.1799f, 0.0f, 0.0012f}, 1.0f);
    const bool good = g_blind ? hidden == 20.0f : seen == 20.0f && dark == 20.0f && hidden == 1.0f && near_ == 1.0f && own_near == 20.0f && own_moved == 1.0f;
    g_ok = g_ok && good;
    std::printf("a kept sample of nineteen and a new one: seen %.0f, dark %.0f, hidden %.0f, another's too near %.0f, its own as near %.0f, and from a step away %.0f: %s\n", static_cast<double>(seen), static_cast<double>(dark), static_cast<double>(hidden),
                static_cast<double>(near_), static_cast<double>(own_near), static_cast<double>(own_moved), good ? (g_blind ? "refused" : "ok") : "FAIL");
}

static void colours_shown() {
    const double ultra = colour_strays(2u, 1u, 30.0f, !g_blind), high = colour_strays(1u, 1u, 20.0f, !g_blind);
    const double now_and_then = colour_strays(1u, 4u, 20.0f, true), alone = colour_strays(0u, 1u, 20.0f, true);
    const bool good = g_blind ? ultra > 0.17 && high > 0.2 : ultra < 0.13 && high < 0.17;
    g_ok = g_ok && good;
    std::printf("a pixel's colour strays %.3f of one sample's at Ultra, %.3f below it (a neighbour every fourth frame %.3f, none %.3f): %s\n", ultra, high, now_and_then, alone,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A still pixel beside a crease: every ray into one half of its sky meets a wall a unit off. Its own reservoir, frame after frame: the light
// stays what it is, for the place its samples are weighed from is the place they are read from. The fault: read from a tenth of a unit
// nearer the wall (a distance kept in fewer bits), the weights feed themselves.
static void a_place_is_one() {
    const float3 at = {0.0f, 0.0f, 0.0f}, read = {g_blind ? 0.1f : 0.0f, 0.0f, 0.0f};
    GiReservoir before;
    before.m = before.w = 0.0f;
    double light = 0.0;
    constexpr int kFrames = 4000;
    g_wall = 0.0f;
    uint seed = 91u;
    for (int f = 0; f < kFrames; ++f) {
        const float3 dir = rt_cosine(kUp, rt_random2(seed));
        GiReservoir fresh;
        const bool wall = dir.x > 0.0f;
        fresh.at = wall ? dir * (1.0f / std::max(dir.x, 1e-4f)) : dir * 1000.0f;
        fresh.n = wall ? float3{-1.0f, 0.0f, 0.0f} : dir * -1.0f;
        fresh.light = wall ? float3{0.5f, 0.5f, 0.5f} : float3{1.0f, 1.0f, 1.0f};
        fresh.m = 1.0f;
        fresh.w = 0.0f;
        GiOther others[3];
        others[0] = {before, read, kUp, true, true};
        float3 shown;
        before = gi_shared(fresh, others, f > 0 ? 1u : 0u, at, kUp, 20.0f, shown, seed);
        light += std::min(static_cast<double>(shown.x), 1e6) / kFrames;
    }
    g_wall = kWall;
    const bool good = g_blind ? light > 1.5 : std::abs(light - 0.75) < 0.02;
    g_ok = g_ok && good;
    std::printf("a still pixel beside a crease, %d frames of its own samples: %.3f of a light of 0.750: %s\n", kFrames, light, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The denoiser's memory of one light over a wall of pixels (rt_denoise_temporal.hlsl): `now` each pixel's light this frame, as its first pass
// leaves it; what is about a pixel its 3 x 3. The faults (g_blind): `Fault::Box` the slow average held inside this frame's 3 x 3 alone,
// `Fault::Long` one average of thirty frames and no fast one to say that the light has changed; `Fault::Own` a light's own change is noise;
// `Fault::Blind` nothing asks how sure the memory is (rt_sure).
constexpr int kWide = 64;
enum class Fault { None, Box, Long, Own, Blind };
struct Memory {
    std::vector<RtMemory> was = std::vector<RtMemory>(kWide * kWide, RtMemory{}), next = was;
    // Two surfaces side by side in a picture with borders, the first `edge` pixels wide; 0: one surface without an end. What is about a pixel is of its own.
    int edge = 0;
    std::vector<float> sure = std::vector<float>(kWide * kWide, 1.0f);  // how sure each memory was this frame (rt_sure)
    int beside(int x, int y, int k) const {  // the k-th of the nine about a pixel, -1 where it is not the pixel's surface
        const int nx = x + k % 3 - 1, ny = y + k / 3 - 1;
        if (edge == 0) {
            return (ny + kWide) % kWide * kWide + (nx + kWide) % kWide;
        }
        return nx < 0 || ny < 0 || nx >= kWide || ny >= kWide || (nx < edge) != (x < edge) ? -1 : ny * kWide + nx;
    }
    // The mean of what is shown over the wall.
    float3 frame(const std::vector<float3>& now, float most, Fault fault, float rate = 1.0f) {
        float3 all;
        for (int y = 0; y < kWide; ++y) {
            for (int x = 0; x < kWide; ++x) {
                float3 light, first, square, across, down, near, long_;
                float count = 0.0f, votes = 0.0f;
                for (int k = 0; k < 9; ++k) {
                    const int by = beside(x, y, k);
                    if (by < 0) {
                        continue;
                    }
                    const RtMemory& there = was[static_cast<size_t>(by)];
                    const float3 c = now[static_cast<size_t>(by)], v = rt_perceive(c);
                    near = near + there.fast;
                    long_ = long_ + there.slow;
                    votes += there.frames >= 0.5f ? 1.0f : 0.0f;
                    light = light + c;
                    first = first + v;
                    square = square + v * v;
                    across = across + v * (static_cast<float>(k % 3 - 1) / 6.0f);
                    down = down + v * (static_cast<float>(k / 3 - 1) / 6.0f);
                    count += 1.0f;
                }
                near = near / count, long_ = long_ / count, light = light / count, first = first / count, square = square / count;
                const float3 variance = max(square - first * first, float3(0.0f, 0.0f, 0.0f)), spread = sqrt(variance);
                const float3 grain = count > 8.5f ? float3{rt_grain(variance.x, across.x, down.x), rt_grain(variance.y, across.y, down.y), rt_grain(variance.z, across.z, down.z)} : spread;
                const size_t i = static_cast<size_t>(y * kWide + x);
                float changed = 0.0f;
                RtMemory m = was[i];
                if (fault == Fault::Box && m.frames > 0.0f) {
                    const float3 v = rt_perceive(m.slow);
                    m.slow = rt_unperceive({clamp(v.x, first.x - spread.x, first.x + spread.x), v.y, v.z});
                }
                if (fault == Fault::Box || fault == Fault::Long) {
                    m.frames = min(m.frames + 1.0f, most);
                    m.slow = lerp(m.slow, now[i], 1.0f / m.frames);
                } else {
                    m.fast = near;  // compared by the mean about it, kept as the pixel's own
                    sure[i] = m.frames >= 0.5f && fault != Fault::Blind ? rt_sure(near, long_, votes, m.spread, grain.x / 3.0f, m.frames, kRtHeldDiffuse, rate) : 1.0f;
                    m = rt_remember(m, now[i], light, first, grain, rt_frames_sure(most, sure[i], rate), rate, changed);
                    m.fast = lerp(was[i].fast, now[i], m.taken);
                    if (fault == Fault::Own && was[i].frames >= 0.5f) {
                        const float by = std::abs(rt_perceive(light).x - rt_perceive(near).x);
                        m.spread = std::sqrt(lerp(was[i].spread * was[i].spread, by * by, 1.0f / min(was[i].frames + 1.0f, kRtSpreadFrames)));
                    }
                }
                next[i] = m;
                all = all + m.slow * (1.0f / (kWide * kWide));
            }
        }
        was.swap(next);
        return all;
    }
};
// One frame of a wall of one-ray pixels, each ray `bright` with a chance and `dim` else, through the denoiser's first pass: the mean of the
// pixel and six about it within three pixels, each whole. `held`, the fault: each held to 32 times what the others bring, and a little.
static std::vector<float3> rays(uint& seed, float chance, float3 bright, float3 dim, bool held = false) {
    std::vector<float3> raw(kWide * kWide), out(kWide * kWide);
    for (float3& v : raw) {
        v = rt_random(seed) < chance ? bright : dim;
    }
    constexpr int kAt[7][2] = {{0, 0}, {2, 1}, {-1, 2}, {-3, 0}, {-1, -2}, {1, -3}, {3, -1}};
    for (int y = 0; y < kWide; ++y) {
        for (int x = 0; x < kWide; ++x) {
            float3 taps[7], sum;
            float all = 0.0f;
            for (int k = 0; k < 7; ++k) {
                taps[k] = raw[static_cast<size_t>((y + kAt[k][1] + kWide) % kWide * kWide + (x + kAt[k][0] + kWide) % kWide)];
                all += rt_ycocg_luma(taps[k]);
            }
            for (const float3& t : taps) {
                const float own = rt_ycocg_luma(t);
                const float u = 32.0f * (all - own) / 6.0f;
                sum = sum + t * ((held ? min(1.0f, (u + clamp(u, 0.002f, 1.0f)) / max(own, 1e-6f)) : 1.0f) / 7.0f);
            }
            out[static_cast<size_t>(y * kWide + x)] = sum;
        }
    }
    return out;
}
static float3 grey(float v) { return {v, v, v}; }
struct Wall {
    double mean = 0.0;                // still: over the truth
    std::vector<double> after;        // the mean light in each frame after the change
};
static Wall wall(float chance, float bright, float after, float dim, Fault fault) {
    constexpr int kFrames = 220, kChange = 100;
    Wall out;
    Memory memory;
    uint seed = 77u;
    const float truth = chance * bright + (1.0f - chance) * dim;
    int counted = 0;
    for (int f = 0; f < kFrames; ++f) {
        const float now = f < kChange || after < 0.0f ? chance : after;
        const double sum = static_cast<double>(memory.frame(rays(seed, now, grey(bright), grey(dim)), kRtSlowFrames, fault).x);
        if (f >= kChange) {
            out.after.push_back(sum);
            out.mean += sum / static_cast<double>(truth);
            ++counted;
        }
    }
    out.mean /= counted;
    return out;
}
// A memory lasts as many seconds at 30 pictures a second as at 240 (rt_lasts). A light rises by so little that nothing calls it a change: how long
// half of the rise takes. Then one that swells for half a second, as where the view moves: how much of it is still missing at the end. The fault:
// lengths in pictures, whatever the rate.
static void a_memory_lasts_as_long_at_any_rate() {
    double takes[4] = {}, behind[4] = {};
    const float rates[4] = {0.5f, 1.0f, 2.0f, 4.0f};
    for (int r = 0; r < 4; ++r) {
        const float rate = rates[r], used = g_blind ? 1.0f : rate, most = rt_lasts(kRtSlowFrames, used);
        const int second = static_cast<int>(60.0f * rate);
        Memory slight, swells;
        uint seed = 5u, other = 6u;
        for (int f = 0; f < 4 * second; ++f) {
            slight.frame(rays(seed, 0.5f, grey(1.0f), grey(0.0f)), most, Fault::None, used);
            swells.frame(rays(other, 0.2f, grey(1.0f), grey(0.0f)), most, Fault::None, used);
        }
        for (int f = 1; f <= 4 * second && takes[r] == 0.0; ++f) {
            takes[r] = slight.frame(rays(seed, 0.515f, grey(1.0f), grey(0.0f)), most, Fault::None, used).x >= 0.5075f ? static_cast<double>(f) / second : 0.0;
        }
        float3 shown;
        for (int f = 1; f <= second / 2; ++f) {
            shown = swells.frame(rays(other, 0.2f + 0.4f * static_cast<float>(f) / static_cast<float>(second / 2), grey(1.0f), grey(0.0f)), most, Fault::None, used);
        }
        behind[r] = (0.6 - static_cast<double>(shown.x)) / 0.4;
    }
    double worst = 0.0;
    for (int r = 0; r < 4; ++r) {
        worst = std::max({worst, std::abs(takes[r] / takes[1] - 1.0), std::abs(behind[r] / behind[1] - 1.0)});
    }
    const bool good = g_blind ? worst > 0.7 : worst <= 0.55;
    g_ok = g_ok && good;
    std::printf("at 30, 60, 120, 240 a second: half of a slight rise after %.2f %.2f %.2f %.2f s, %.0f %.0f %.0f %.0f %% of a swell missing, worst %.0f %% apart: %s\n", takes[0], takes[1], takes[2],
                takes[3], behind[0] * 100.0, behind[1] * 100.0, behind[2] * 100.0, behind[3] * 100.0, worst * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A light that changes and has no noise is shown as it comes (rt_noise_most, rt_frames_asked): a flame that flickers by an eighth of its light from frame
// to frame on a wall that slopes from light to dark, then a lamp that swells and sinks by half of its light, 2 % a frame. How far what is shown strays from the
// light, as a share of it; and the same wall still, one ray in two dark, which keeps its long average. The fault: the change is taken for noise, makes
// its own room, and the light of ten frames before is shown.
static void a_quiet_light_is_shown_as_it_comes() {
    const auto strays = [](const auto& light, float dark) {
        Memory memory;
        uint seed = 23u;
        double square = 0.0;
        int counted = 0;
        for (int f = 0; f < 160; ++f) {
            const float now = light(f);
            std::vector<float3> wall = rays(seed, 1.0f - dark, grey(now / (1.0f - dark)), grey(0.0f));
            for (int i = 0; i < kWide * kWide; ++i) {
                const float slope = 1.0f + 0.5f * std::sin(static_cast<float>(i % kWide) * 6.2831853f / kWide);
                wall[static_cast<size_t>(i)] = wall[static_cast<size_t>(i)] * slope;
            }
            memory.frame(wall, kRtSlowFrames, g_blind ? Fault::Own : Fault::None);
            for (int i = 0; i < kWide * kWide && f >= 40; i += 7, ++counted) {
                const float slope = 1.0f + 0.5f * std::sin(static_cast<float>(i % kWide) * 6.2831853f / kWide);
                const double off = static_cast<double>(memory.was[static_cast<size_t>(i)].slow.x / (now * slope)) - 1.0;
                square += off * off;
            }
        }
        return std::sqrt(square / counted);
    };
    std::vector<float> flame(160);
    uint seed = 3u;
    for (size_t f = 1; f < flame.size(); ++f) {
        flame[f] = 0.8f * flame[f - 1] + 0.12f * (rt_random(seed) + rt_random(seed) + rt_random(seed) + rt_random(seed) - 2.0f) * 1.7320508f;
    }
    const double flickers = strays([&](int f) { return 0.4f * std::exp(flame[static_cast<size_t>(f)]); }, 0.0f);
    const double swells = strays([](int f) { return 0.4f * (1.0f + 0.5f * std::sin(static_cast<float>(f) * 0.04f)); }, 0.0f);
    const double still = strays([](int) { return 0.4f; }, 0.5f);
    const bool good = g_blind ? flickers > 0.1 && swells > 0.05 : flickers < 0.03 && swells < 0.03 && still < 0.08;
    g_ok = g_ok && good;
    std::printf("a flame without noise strays %.1f %% from its light, a lamp that swells %.1f %%, a still wall of coin tosses %.1f %%: %s\n", flickers * 100.0, swells * 100.0, still * 100.0,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// How sure a memory is, told by its two averages and no ray (rt_sure, rt_frames_sure). A light that stands and a light that stands still beside it, brought by one ray in ten
// or by each a little otherwise, whose rays are new in every frame or kept for eight: a memory is let go so seldom that the wall shows no more grain for it, as sure at
// the edge between the two, at the picture's border and in its corners as amid them. A light that steps by a tenth on a wall whose 3 x 3 stray by three in a hundred: the
// memory is short within a few frames and the step is through sooner. The fault: nothing asks.
static void a_light_that_changes_is_told_without_a_ray() {
    const Fault asks = g_blind ? Fault::Blind : Fault::None;
    struct Standing {
        const char* what;
        float chance, bright, dim;
        bool held;
    };
    const Standing standing[] = {{"one ray in ten", 0.1f, 3.8f, 0.02f, false}, {"rays a little apart", 0.5f, 0.48f, 0.32f, false},
                                 {"one ray in ten, each kept for eight frames", 0.1f, 3.8f, 0.02f, true}, {"rays a little apart, each kept for eight frames", 0.5f, 0.48f, 0.32f, true}};
    for (const Standing& c : standing) {
        double off[2] = {}, sure[2] = {}, unsure[2] = {};  // the sure ones by where they lie: amid a surface, at an edge, a border or a corner
        for (int asked = 0; asked < 2; ++asked) {
            Memory memory;
            memory.edge = kWide / 2;
            uint seed = 43u;
            int counted = 0, at[2] = {};
            std::vector<float> kept(kWide * kWide, 0.0f);
            for (float& v : kept) {
                v = rt_random(seed) < c.chance ? c.bright : c.dim;
            }
            for (int f = 0; f < 200; ++f) {
                std::vector<float3> wall(kWide * kWide);
                for (float& v : kept) {
                    if (!c.held || rt_random(seed) < 0.125f) {
                        v = rt_random(seed) < c.chance ? c.bright : c.dim;
                    }
                }
                for (int i = 0; i < kWide * kWide; ++i) {
                    constexpr int kAt[7][2] = {{0, 0}, {2, 1}, {-1, 2}, {-3, 0}, {-1, -2}, {1, -3}, {3, -1}};
                    float sum = 0.0f;
                    for (const auto& by : kAt) {
                        sum += kept[static_cast<size_t>((i / kWide + by[1] + kWide) % kWide * kWide + (i % kWide + by[0] + kWide) % kWide)] / 7.0f;
                    }
                    wall[static_cast<size_t>(i)] = grey(i % kWide < memory.edge ? sum : 0.1f * sum);  // the other surface stands in a tenth of the light
                }
                memory.frame(wall, kRtSlowFrames, asked == 1 ? asks : Fault::Blind);
                for (int i = 0; f >= 60 && i < kWide * kWide; ++i) {
                    const int x = i % kWide, y = i / kWide;
                    const int rim = x == 0 || y == 0 || x == kWide - 1 || y == kWide - 1 || x == memory.edge || x == memory.edge - 1 ? 1 : 0;
                    const float truth = (c.chance * c.bright + (1.0f - c.chance) * c.dim) * (x < memory.edge ? 1.0f : 0.1f);
                    const double by = static_cast<double>(memory.was[static_cast<size_t>(i)].slow.x / truth) - 1.0;
                    off[asked] += by * by;
                    ++counted;
                    if (asked == 1) {
                        sure[rim] += static_cast<double>(memory.sure[static_cast<size_t>(i)]);
                        unsure[rim] += memory.sure[static_cast<size_t>(i)] < 0.5f ? 1.0 : 0.0;
                        ++at[rim];
                    }
                }
            }
            off[asked] = std::sqrt(off[asked] / counted);
            for (int rim = 0; rim < 2 && asked == 1; ++rim) {
                sure[rim] /= at[rim], unsure[rim] /= at[rim];
            }
        }
        // (Quick to tell a flame's light that turns away: the noise of few rays is taken for a change now and then, for a sixth more grain at the worst.)
        const double lets = c.held ? 0.25 : 0.05;
        const bool good = sure[0] >= 1.0 - lets && sure[1] >= 1.0 - lets - 0.02 && unsure[0] <= lets && unsure[1] <= lets && off[1] <= 1.2 * off[0];
        g_ok = g_ok && good;
        std::printf("a standing light, %s: sure by %.4f amid a surface and %.4f at its rim, let go in %.5f and %.5f of the frames, %.2f %% of grain against %.2f %%: %s\n", c.what, sure[0], sure[1],
                    unsure[0], unsure[1], off[1] * 100.0, off[0] * 100.0, good ? "ok" : "FAIL");
    }
    // Too few of a pixel's own surface, an outline's or a corner's: nothing has changed, whatever they say. As many as it takes: it has.
    const float3 lit = grey(1.0f), dark = grey(0.1f);
    const float few = rt_sure(lit, dark, kRtChangeVotes - 1.0f, 0.01f, 0.01f, 30.0f, kRtHeldDiffuse, 1.0f),
                many = rt_sure(lit, dark, kRtChangeVotes, 0.01f, 0.01f, 30.0f, kRtHeldDiffuse, 1.0f);
    // A thing that changes by itself is held for six to eight frames, at any rate as long.
    const bool changes = rt_frames_changing(30.0f, 1.0f, 1.0f) >= 6.0f && rt_frames_changing(30.0f, 1.0f, 1.0f) <= 8.0f && rt_frames_changing(30.0f, 0.25f, 1.0f) == kRtChangingFrames &&
                         rt_frames_changing(30.0f, 0.0f, 1.0f) == 30.0f && rt_frames_changing(120.0f, 1.0f, 4.0f) == 4.0f * kRtChangingFrames && rt_frames_changing(3.0f, 1.0f, 1.0f) == 3.0f;
    bool told = true;
    for (int k = 0; k < 8; ++k) {
        const float met = rt_met_told((k & 1) != 0, (k & 2) != 0, (k & 4) != 0);
        told = told && rt_met_moves(met) == ((k & 1) != 0) && rt_met_changes(met) == ((k & 2) != 0) && rt_met_steady(met) == ((k & 4) != 0);
    }
    double least[2] = {1.0, 1.0}, behind[2] = {};
    int soon = 99;
    for (int asked = 0; asked < 2; ++asked) {
        Memory memory;
        uint seed = 41u;
        for (int f = 0; f < 124; ++f) {
            const float now = f < 100 ? 0.4f : 0.44f;
            const double shown = static_cast<double>(memory.frame(rays(seed, 0.5f, grey(now * 1.165f), grey(now * 0.835f)), kRtSlowFrames, asked == 1 ? asks : Fault::Blind).x);
            double mean = 0.0;
            for (const float v : memory.sure) {
                mean += static_cast<double>(v) / static_cast<double>(memory.sure.size());
            }
            if (f >= 100) {
                least[asked] = std::min(least[asked], mean);
                behind[asked] += (static_cast<double>(now) - shown) / 0.04;
                soon = asked == 1 && mean < 0.75 ? std::min(soon, f - 99) : soon;
            }
        }
    }
    const bool good = few == 1.0f && many == 0.0f && changes && told && (g_blind ? least[1] == 1.0 && behind[1] == behind[0] : least[1] < 0.75 && soon <= 10 && behind[1] < 0.95 * behind[0]);
    g_ok = g_ok && good;
    std::printf("a light that steps by a tenth: sure by %.2f at the least, under three quarters in frame %d after it, %.1f frames of the step still to come in all against %.1f: %s\n", least[1], soon,
                behind[1], behind[0], good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A pixel with no neighbour of its own surface, a finger's or a strap's: its rays' noise is no change of its light (rt_grain_alone). One ray in three
// bright: the grain it shows, and the frames it holds. The fault: a grain of none, as one pixel's spread is.
static void a_pixel_alone_keeps_its_memory() {
    uint seed = 19u;
    double square = 0.0, frames = 0.0;
    constexpr int kPixels = 2000;
    for (int p = 0; p < kPixels; ++p) {
        RtMemory m = {};
        for (int f = 0; f < 90; ++f) {
            const float3 now = grey(rt_random(seed) < 0.33333f ? 1.4f : 0.3f), middle = rt_perceive(now);
            const float3 grain = m.frames >= 1.0f && !g_blind ? rt_grain_alone(grey(0.0f), middle - rt_perceive(m.fast), 1.0f) : grey(0.0f);
            float changed = 0.0f;
            m = rt_remember(m, now, now, middle, grain, kRtSlowFrames, 1.0f, changed);
        }
        square += (static_cast<double>(m.slow.x) / 0.66667 - 1.0) * (static_cast<double>(m.slow.x) / 0.66667 - 1.0) / kPixels;
        frames += static_cast<double>(m.frames) / kPixels;
    }
    const double grain = std::sqrt(square);
    const bool good = g_blind ? grain > 0.4 : grain < 0.25 && frames > 12.0;
    g_ok = g_ok && good;
    std::printf("a pixel alone on its surface holds %.1f frames and shows %.0f %% of grain: %s\n", frames, grain * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A patch just uncovered: its first frames are shown filled from the older light about it (rt_denoise_blur.hlsl), and its memory goes on from
// what was shown (rt_shown_for). The grain it shows on its fifth to twelfth frame over a settled one's; and a light that has just changed is not held
// back by what was shown of the old one. The fault: the memory is its own few rays' mean.
static void an_uncovered_patch_stays_smooth() {
    uint seed = 31u;
    const auto grain = [&](int frames, bool shown_too) {
        double square = 0.0;
        for (int p = 0; p < 4000; ++p) {
            RtMemory m = {};
            float changed = 0.0f;
            float3 shown = grey(0.5f);
            for (int f = 0; f < frames; ++f) {
                const float3 now = grey(rt_random(seed) < 0.5f ? 1.0f : 0.0f);
                float3 about = grey(0.0f), first = grey(0.0f);
                float squares = 0.0f;
                for (int k = 0; k < 9; ++k) {
                    const float3 c = k == 4 ? now : grey(rt_random(seed) < 0.5f ? 1.0f : 0.0f), v = rt_perceive(c);
                    about = about + c * (1.0f / 9.0f);
                    first = first + v * (1.0f / 9.0f);
                    squares += v.x * v.x / 9.0f;
                }
                if (shown_too && m.frames >= 0.5f) {
                    const float share = rt_shown_for(m, shown);
                    m.slow = lerp(m.slow, shown, share);
                    m.stands = share * kRtShownFrames;
                }
                m = rt_remember(m, now, about, first, {std::sqrt(std::max(squares - first.x * first.x, 0.0f)), 0.0f, 0.0f}, kRtSlowFrames, 1.0f, changed);
                shown = m.frames < kRtYoungFrames ? grey(0.5f) : m.slow;  // (filled: the older light about it, level)
            }
            square += (static_cast<double>(m.slow.x) - 0.5) * (static_cast<double>(m.slow.x) - 0.5) / 4000.0;
        }
        return std::sqrt(square);
    };
    const double fifth = grain(5, !g_blind), eighth = grain(8, !g_blind), settled = grain(60, !g_blind);
    // A lamp goes out: three frames young, the old light still on the picture.
    const RtMemory dark = {grey(0.02f), grey(0.02f), 3.0f, 0.01f, 0.0f, 1.0f}, same = {grey(0.4f), grey(0.5f), 3.0f, 0.1f, 0.0f, 1.0f};
    const float old = rt_shown_for(dark, grey(0.6f)), kept = rt_shown_for(same, grey(0.5f));
    const bool good = (g_blind ? fifth > 0.16 : fifth < 0.11 && eighth < 0.13) && old == 0.0f && kept == 1.0f;
    g_ok = g_ok && good;
    std::printf("an uncovered patch: grain %.3f on its fifth frame, %.3f on its eighth, %.3f settled; the old light shown counts %.2f after a change: %s\n", fifth, eighth, settled, static_cast<double>(old),
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// What fills a young pixel (rt_denoise_blur.hlsl): sixteen older taps of its surface, each by its light against what one frame strays by there
// (rt_noise_root). A wall that few rays light keeps its light though most pixels' first frame is dark; on a metal whose rays agree next to nothing of another
// image, four times as bright, runs in. The fault: the taps count whatever their light.
static void a_young_pixel_is_filled_with_its_own_light() {
    uint seed = 57u;
    const auto filled = [&](float chance, float other, float share) {  // `chance` a ray is bright; `other` the light of `share` of the taps, over the wall's own
        double sum = 0.0;
        constexpr int kPixels = 20000;
        for (int p = 0; p < kPixels; ++p) {
            const auto ray = [&]() {  // the first pass's: seven rays' mean, one in ten bright
                float v = 0.0f;
                for (int k = 0; k < 7; ++k) {
                    v += (chance == 1.0f ? 0.4f + 0.2f * rt_random(seed) : rt_random(seed) < chance ? 4.6f : 0.0444f) / 7.0f;
                }
                return v;
            };
            const float own = ray(), light = rt_perceived(own), grain = rt_perceived(0.5f) * (chance == 1.0f ? 0.05f : 0.6f), left = rt_noise_left(grain, 30.0f, kRtHeldDiffuse, 1.0f);
            float weight = (0.25f + 1.0f) / kRtYoungFrames, all = own * weight;
            for (int k = 0; k < 16; ++k) {
                const float there = (rt_random(seed) < share ? other : 1.0f) * (0.5f + 0.1f * (rt_random(seed) - 0.5f));
                const float by = (1.0f - 0.6f * static_cast<float>(k) / 16.0f) * (g_blind ? 1.0f : rt_light_weight(std::abs(rt_perceived(there) - light), left * rt_noise_root(30.0f, kRtHeldDiffuse, 1.0f), light));
                all += there * by;
                weight += by;
            }
            sum += static_cast<double>(all / weight) / kPixels;
        }
        return sum / 0.5;
    };
    const double wall = filled(0.1f, 1.0f, 0.0f), beside = filled(1.0f, 4.0f, 0.5f);
    const bool good = g_blind ? beside > 2.0 : std::abs(wall - 1.0) < 0.02 && std::abs(beside - 1.0) < 0.02;
    g_ok = g_ok && good;
    std::printf("a young pixel filled from a wall that few rays light shows %.3f of its light; a metal's, where half of the taps are another image's, %.3f: %s\n", wall, beside,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// At the picture's border and in its corners a young pixel's sixteen taps are as many as in the middle, each on the picture and none the pixel itself (rt_within).
// The fault: a tap past the edge is left out.
static void a_corner_has_the_taps_of_the_middle() {
    constexpr int kSize = 64, kCount = 16;
    const auto taps = [](int x, int y) {
        int found = 0;
        for (int k = 0; k < kCount; ++k) {
            const float way = static_cast<float>(k) * 2.39996323f + 0.7f, far_ = 16.0f * std::sqrt((static_cast<float>(k) + 0.5f) / static_cast<float>(kCount));
            const int across = static_cast<int>(std::floor(far_ * std::cos(way) + 0.5f)), down = static_cast<int>(std::floor(far_ * std::sin(way) + 0.5f));
            const int at_x = g_blind ? x + across : rt_within(x, across, kSize), at_y = g_blind ? y + down : rt_within(y, down, kSize);
            const bool there = at_x >= 0 && at_x < kSize && at_y >= 0 && at_y < kSize;
            const bool as_far = std::abs(at_x - x) == std::abs(across) && std::abs(at_y - y) == std::abs(down);
            found += there && as_far && (at_x != x || at_y != y) ? 1 : 0;
        }
        return found;
    };
    const int middle = taps(32, 32), side = std::min(taps(0, 32), taps(63, 20)), corner = std::min({taps(0, 0), taps(63, 0), taps(0, 63), taps(63, 63)});
    const bool good = g_blind ? middle == kCount && corner < kCount / 2 : middle == kCount && side == kCount && corner == kCount;
    g_ok = g_ok && good;
    std::printf("a young pixel's taps: %d in the middle, %d at the border, %d in a corner: %s\n", middle, side, corner, good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// A raw signal as another denoiser is handed it (rt_raw_hold.hlsl): each ray held to the 5 x 5 about it where it was cast, what that takes off it shared by the window
// (rt_ray_kept, rt_ray_given); then a pixel the checkerboard left out takes one ray whole of those beside it (rt_denoise_common.hlsli denoise_raw). `board`: every other
// pixel is left out. `shares`: a cut ray's light goes to its window. `late`: as it was before, no ray held where it was cast, and the pixel that shows it asks the
// others about itself, over twice white alone. The wall's edge goes round.
static std::vector<float> handed_on(const std::vector<float>& wall, bool board, bool shares, bool late) {
    const int wide = static_cast<int>(std::lround(std::sqrt(static_cast<double>(wall.size()))));
    const auto place = [&](int x, int y) { return static_cast<size_t>((y + wide) % wide * wide + (x + wide) % wide); };
    const auto traced = [&](int x, int y) { return !board || ((x + y) & 1) == 0; };
    const auto rays_about = [&](int x, int y) {
        float first = 0.0f, square = 0.0f, count = 0.0f;
        for (int k = 0; k < 25; ++k) {
            const int across = x + k % 5 - 2, down = y + k / 5 - 2;
            const float seen = rt_perceived(wall[place(across, down)]), there = traced(across, down) ? 1.0f : 0.0f;
            first += there * seen;
            square += there * seen * seen;
            count += there;
        }
        return rt_rays(first, square, count);
    };
    std::vector<float> held(wall), shown(wall);
    for (int y = 0; y < wide && !late; ++y) {
        for (int x = 0; x < wide; ++x) {
            const RtRays rays = rays_about(x, y);
            float light = 0.0f;
            for (int k = 0; k < 25 && traced(x, y); ++k) {
                const int across = x + k % 5 - 2, down = y + k / 5 - 2;
                if (traced(across, down)) {
                    const float ray = wall[place(across, down)], kept = rt_ray_kept(rays, rt_perceived(ray));
                    light += (k == 12 ? kept * ray : 0.0f) + (shares ? ray * rt_ray_given(rays, rt_perceived(ray), kept) / rays.count : 0.0f);
                }
            }
            held[place(x, y)] = light;
        }
    }
    uint seed = 23u;
    for (int y = 0; y < wide; ++y) {
        for (int x = 0; x < wide; ++x) {
            float light = held[place(x, y)];
            if (!traced(x, y)) {
                const int k = 2 * static_cast<int>(rt_random(seed) * 11.999f) + 1;
                light = held[place(x + k % 5 - 2, y + k / 5 - 2)];
            }
            if (late && light > 2.0f) {
                RtRays about = rays_about(x, y);
                about.first += traced(x, y) ? 0.0f : rt_perceived(light);
                about.square += traced(x, y) ? 0.0f : rt_perceived(light) * rt_perceived(light);
                about.count += traced(x, y) ? 0.0f : 1.0f;
                light = max(light * rt_ray_kept(about, rt_perceived(light)), 2.0f);
            }
            shown[place(x, y)] = light;
        }
    }
    return shown;
}
// One lone ray of 45 times white planted in each raw signal, all its pixels traced or a checkerboard's half: no pixel, its own or one that takes a neighbour's ray, shows
// more than what the signal has without it. The fault: the ray is taken first and held by those about its taker, over twice white alone.
static void a_lone_ray_is_shown_by_no_neighbour() {
    constexpr int kSize = 48;
    uint seed = 61u;
    const auto draw = [&seed]() { return rt_random(seed); };
    const struct {
        const char* name;
        std::function<float()> ray;
    } signals[] = {{"the lamps' light", [&] { return 0.2f * (0.5f + draw()); }},
                   {"their highlights", [&] { return draw() < 0.25f ? 0.4f * draw() : 0.02f * draw(); }},
                   {"the bounce", [&] { return -0.15f * std::log(max(draw(), 0.02f)); }},
                   {"an exact mirror's image", [&] { return 0.3f + 0.05f * draw(); }},
                   {"the glowing lines' light", [&] { return 0.3f + 0.3f * draw(); }},
                   {"the glowing lines' highlight", [&] { return 0.6f * draw() * draw(); }}};
    for (const auto& signal : signals) {
        std::vector<float> wall(kSize * kSize);
        float most = 0.0f, shown = 0.0f;
        for (float& at : wall) {
            at = signal.ray();
            most = max(most, at);
        }
        for (const int at : {kSize * 12 + 12, kSize * 12 + 30, kSize * 31 + 11, kSize * 33 + 33, 0}) {  // (each on a pixel the board traces, no two in one window)
            wall[static_cast<size_t>(at)] = 45.0f;
        }
        for (const bool board : {false, true}) {
            for (const float light : handed_on(wall, board, true, g_blind)) {
                shown = max(shown, light);
            }
        }
        const float room = 2.0f * most + 0.25f;
        const bool good = g_blind ? shown > room : shown <= room;
        g_ok = g_ok && good;
        std::printf("a lone ray of 45 in %s, whose own reach %.2f: %.2f is the most any pixel shows: %s\n", signal.name, static_cast<double>(most), static_cast<double>(shown),
                    good ? (g_blind ? "refused" : "ok") : "FAIL");
    }
}
// A bulb of three whites or thirty, one pixel wide or three, in an exact mirror of a dim room, whose walls hold a lone ray of chance as well: the bulb is shown whole, the
// pixels about it take nothing of it, and the chance ray is held as everywhere. The fault: the bulb judged as a ray of chance, which dims it and lays a part about it.
static void a_steady_light_in_a_mirror_stays() {
    constexpr int kSize = 24, kAt = 12;
    double dimmed = 0.0, about = 0.0, stray = 0.0;
    uint seed = 97u;
    for (const float bright : {3.0f, 30.0f}) {
        for (const int half : {0, 1}) {
            std::vector<float> room(kSize * kSize);
            for (float& at : room) {
                at = 0.1f + 0.02f * rt_random(seed);
            }
            const auto bulb = [&](int x, int y) { return std::abs(x - kAt) <= half && std::abs(y - kAt) <= half; };
            for (int y = kAt - half; y <= kAt + half; ++y) {
                for (int x = kAt - half; x <= kAt + half; ++x) {
                    room[static_cast<size_t>(y * kSize + x)] = bright;
                }
            }
            room[4u * kSize + 4u] = 8.0f;  // drawn by chance
            for (int y = 2; y < kSize - 2; ++y) {
                for (int x = 2; x < kSize - 2; ++x) {
                    float first = 0.0f, square = 0.0f;
                    for (int k = 0; k < 25; ++k) {
                        const float seen = rt_perceived(room[static_cast<size_t>((y + k / 5 - 2) * kSize + x + k % 5 - 2)]);
                        first += seen;
                        square += seen * seen;
                    }
                    const RtRays rays = rt_rays(first, square, 25.0f);
                    float light = 0.0f;
                    for (int k = 0; k < 25; ++k) {
                        const int across = x + k % 5 - 2, down = y + k / 5 - 2;
                        const float ray = room[static_cast<size_t>(down * kSize + across)];
                        const bool steady = !g_blind && rt_mirror_steady(0.02f, false, bulb(across, down) ? 0.05f : ray, ray);
                        const float kept = rt_mirror_kept(rays, rt_perceived(ray), steady);
                        light += (k == 12 ? kept * ray : 0.0f) + ray * rt_ray_given(rays, rt_perceived(ray), kept) / rays.count;
                    }
                    if (bulb(x, y)) {
                        dimmed = std::max(dimmed, 1.0 - static_cast<double>(light / bright));
                    } else if (x == 4 && y == 4) {
                        stray = std::max(stray, static_cast<double>(light));
                    } else if (std::abs(x - kAt) <= 3 && std::abs(y - kAt) <= 3) {
                        about = std::max(about, static_cast<double>(light));
                    }
                }
            }
        }
    }
    const bool good = g_blind ? dimmed > 0.5 : dimmed < 1e-4 && about < 0.1201 && stray < 0.3;
    g_ok = g_ok && good && !rt_mirror_steady(0.1f, false, 0.0f, 1.0f) && !rt_mirror_steady(0.02f, true, 0.0f, 1.0f) && !rt_mirror_steady(0.02f, false, 1.0f, 1.0f);
    std::printf("a bulb in an exact mirror: %.1f %% of it lost at most, %.3f the most about it, a chance ray of 8 beside it shown as %.3f: %s\n", dimmed * 100.0, about, stray,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// Nor does what is cut off it stand about it as a patch: a ray of one, two or eight whites on a wall of a tenth, and no pixel of its window is more than a seventh over
// the wall's own brightest. The fault: held only where it is shown, and a pixel the board left out shows the whole of it.
static void a_lone_ray_leaves_no_patch() {
    constexpr int kSize = 48;
    float worst = 0.0f;
    uint seed = 83u;
    for (const float bright : {1.0f, 2.0f, 8.0f}) {
        std::vector<float> wall(kSize * kSize);
        float most = 0.0f;
        for (float& at : wall) {
            at = 0.1f + 0.02f * rt_random(seed);
            most = max(most, at);
        }
        constexpr int kX = 24, kY = 24;
        wall[static_cast<size_t>(kY * kSize + kX)] = bright;
        const std::vector<float> shown = handed_on(wall, g_blind, true, g_blind);
        for (int k = 0; k < 25; ++k) {
            worst = max(worst, k != 12 ? shown[static_cast<size_t>((kY + k / 5 - 2) * kSize + kX + k % 5 - 2)] / most : 0.0f);
        }
    }
    const bool good = g_blind ? worst > 2.0f : worst < 1.15f;
    g_ok = g_ok && good;
    std::printf("beside a lone ray on a dim wall no pixel shows more than %.3f of its brightest: %s\n", static_cast<double>(worst), good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// And of a light that few rays find, .9 of white each by one in ten, or three times white by a third of them, by all the rays or a checkerboard's half, the most is
// kept: the first loses a fourth, for what is given back stays under what an eye finds. The fault: nothing is given back.
static void a_held_rays_light_stays() {
    constexpr int kSize = 160;
    double least = 1.0, most = 1.0;
    for (const float2 lamp : {float2{0.1f, 0.9f}, float2{0.33f, 3.0f}}) {
        for (const bool board : {false, true}) {
            uint seed = 47u;
            std::vector<float> wall(kSize * kSize);
            double before = 0.0, after = 0.0;
            for (size_t n = 0; n < wall.size(); ++n) {
                wall[n] = rt_random(seed) < lamp.x ? lamp.y : 0.0f;
                before += !board || ((n / kSize + n % kSize) & 1u) == 0u ? static_cast<double>(wall[n]) : 0.0;
            }
            const std::vector<float> shown = handed_on(wall, board, !g_blind, false);
            for (size_t n = 0; n < shown.size(); ++n) {
                after += !board || ((n / kSize + n % kSize) & 1u) == 0u ? static_cast<double>(shown[n]) : 0.0;
            }
            least = std::min(least, after / before);
            most = std::max(most, after / before);
        }
    }
    const bool good = g_blind ? least < 0.7 : least > 0.7 && most < 1.04;
    g_ok = g_ok && good;
    std::printf("lamps that few rays find, their rays held: %.3f to %.3f of their light: %s\n", least, most, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// One ray far over its eight neighbours is shared with them, none of its light lost (rt_lone, rt_denoise_temporal.hlsl): a wall of dim rays, one in 400
// of them 60 times as bright. How far the pixels stray from the wall's light, and the wall's mean. A slope, an edge and a wall of grain are none. The
// fault: the ray in its own mean and spread, as it was: never past them.
static void a_lone_ray_is_shared() {
    uint seed = 41u;
    std::vector<float> raw(kWide * kWide), out(raw);
    for (float& v : raw) {
        v = rt_random(seed) < 0.0025f ? 6.0f : 0.1f + 0.02f * rt_random(seed);
    }
    const auto lone_of = [&](const auto& at) {
        float top = 0.0f, first = 0.0f, square = 0.0f;
        for (int k = 0; k < 9; ++k) {
            const float v = rt_perceived(at(k));
            top = max(top, v);
            first += v;
            square += v * v;
        }
        return g_blind ? rt_lone(first / 9.0f, first, square, 9.0f) : rt_lone(top, first, square, 9.0f);
    };
    double before = 0.0, after = 0.0, strays = 0.0, strayed = 0.0;
    for (int y = 0; y < kWide; ++y) {
        for (int x = 0; x < kWide; ++x) {
            const auto at = [&](int k) { return raw[static_cast<size_t>((y + k / 3 - 1 + kWide) % kWide * kWide + (x + k % 3 - 1 + kWide) % kWide)]; };
            float mean = 0.0f;
            for (int k = 0; k < 9; ++k) {
                mean += at(k) / 9.0f;
            }
            const float own = at(4), shown = lerp(own, mean, lone_of(at));
            before += own;
            after += shown;
            strayed = std::max(strayed, static_cast<double>(own));
            strays = std::max(strays, static_cast<double>(shown));
        }
    }
    const float slope = lone_of([](int k) { return 0.2f + 0.1f * static_cast<float>(k % 3); }), edge = lone_of([](int k) { return k % 3 == 0 ? 2.0f : 0.1f; }),
                grain = lone_of([](int k) { return k % 2 == 0 ? 1.0f : 0.4f; });
    const bool good = g_blind ? strays > 5.0 : strays < 1.6 && std::abs(after / before - 1.0) < 0.02 && slope == 0.0f && edge == 0.0f && grain == 0.0f;
    g_ok = g_ok && good;
    std::printf("a lone ray of %.1f on a wall of 0.1: %.2f is shown, the wall's light %.3f of what it was; a slope, an edge, grain: %.2f %.2f %.2f: %s\n", strayed, strays, after / before,
                static_cast<double>(slope), static_cast<double>(edge), static_cast<double>(grain), good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// Mario's image leaves a mirror's pixel, 200 units off, and the wall's comes, 3000 off: how many frames the pixel still looks where his stood (its way
// more than a tenth short of the wall's). A floor whose lobe holds many things at once keeps its slow way. The fault: 15 % a frame for all.
static void another_things_image() {
    const auto frames = [](float rough) {
        float held = 200.0f;
        int count = 0;
        for (; count < 60 && held < 2700.0f; ++count) {
            held = 1.0f / lerp(1.0f / held, 1.0f / 3000.0f, max(0.15f, g_blind ? 0.0f : rt_other_image(rough, 3000.0f, held)));
        }
        return count;
    };
    const int mirror = frames(0.05f), wide = frames(0.5f);
    const bool same = rt_other_image(0.05f, 1100.0f, 1000.0f) == 0.0f && rt_other_image(0.05f, 1000.0f, 1400.0f) == 0.0f;
    const bool good = same && wide > 20 && (g_blind ? mirror > 20 : mirror <= 2);
    g_ok = g_ok && good;
    std::printf("another thing's image in a mirror: %d frames at the old one's place, in a wide lobe %d: %s\n", mirror, wide, good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// The denoiser's words (rt_words.hlsli, rt_denoise_packed.hlsli), by their own text: a light's channels come back within half a step of its brightest's 511, every
// other number within what its bits can say, and none runs into the one beside it.
static void numbers_in_words() {
    if (g_blind) {
        return;
    }
    uint seed = 7u;
    const auto draw = [&]() { return static_cast<float>((seed = rt_hash(seed + 0x9E3779B9u)) >> 8u) / 16777216.0f; };
    float light = 0.0f, others = 0.0f;
    bool apart = true;
    for (int n = 0; n < 200000; ++n) {
        const float size = std::min(std::exp2(30.0f * draw() - 14.0f), kPackedMost), most = n % 5 == 0 ? std::nextafter(std::exp2(std::floor(std::log2(size))), 0.0f) : size;
        const float3 c = {n % 3 == 0 ? most : most * draw(), n % 3 == 1 ? most : most * draw(), n % 3 == 2 ? most : most * draw()}, back = denoise_light(denoise_packed(c));
        light = std::max({light, std::abs(back.x - c.x) / most, std::abs(back.y - c.y) / most, std::abs(back.z - c.z) / most});
        apart = apart && denoise_packed(c) < kNoLobe && denoise_tossed(c, float3{0.999f, 0.999f, 0.999f}) < kNoLobe;
        const float hit = 6.0e4f * draw() * draw(), rough = draw(), wide = draw(), held = draw();
        const uint traits = denoise_traits(hit, rough, wide, n % 2 == 0, held);
        others = std::max({others, std::abs(traits_hit(traits) - hit) / (hit + 1.0f) * 10.0f, std::abs(traits_rough(traits) - rough), std::abs(traits_wide(traits) - wide) * 0.2f,
                           std::abs(traits_most(traits) - held) * 0.25f});
        apart = apart && traits_changes(traits) == (n % 2 == 0);
        const float frames[2] = {31.0f * draw(), 31.0f * draw()}, spread[2] = {std::exp2(-12.0f * draw()), std::exp2(-12.0f * draw())};
        const uint ages = denoise_age(frames[0], spread[0], 0.5f) | (denoise_age(frames[1], spread[1], 0.5f) << 16u);
        const uint stood = seed & 15u, seen_ = (seed >> 4u) & 15u, told = denoise_told(spread[0], spread[1], frames[0], frames[1], stood, seen_, wide);
        for (const uint of : {0u, 1u}) {
            others = std::max({others, std::abs(age_frames(ages, of) - frames[of]) * 0.05f, std::abs(age_spread(ages, of) / spread[of] - 1.0f) * 0.4f,
                               std::abs(told_left(told, of) / spread[of] - 1.0f) * 0.2f});
            const float doubled = told_frames(told, of) / std::max(std::floor(frames[of]), 1.0f);
            apart = apart && (frames[of] < 4.0f ? told_frames(told, of) == std::floor(frames[of]) : doubled > 0.7f && doubled < 1.5f);
        }
        apart = apart && told_stood(told) == stood && told_seen(told) == seen_ && std::abs(told_went(told) - wide) < 0.034f;
    }
    // How far off a ray's light stands: a byte, right to 2.2 %.
    bool ways = rt_far_code(0.0f) == 0u && rt_far_of(0u) == 1.0f && rt_far_code(1.0e9f) == 255u;
    for (float away = 1.0f; away < 60000.0f; away *= 1.013f) {
        ways = ways && std::abs(rt_far_of(rt_far_code(away)) / away - 1.0f) < 0.023f;
    }
    const float3 far_ = denoise_light(denoise_packed(float3{1.0e9f, 0.0f, 0.0f})), none = denoise_light(kNoLight);
    const bool good = light <= 0.5f / 255.75f + 1e-6f && others < 0.0101f && apart && ways && far_.x > 0.99f * kPackedMost && none.x == 0.0f && none.y == 0.0f && none.z == 0.0f;
    g_ok = g_ok && good;
    std::printf("the denoiser's words: a light off by %.5f of its brightest, the numbers beside it by %.4f of what is asked: %s\n", static_cast<double>(light), static_cast<double>(others), good ? "ok" : "FAIL");
}
// A group of 8 x 8 pixels that shows no surface is left by the denoiser (rt_group_left), and what a surface finds that moves into it is the frame before's nothing: one
// word of a pair of images, whichever of the two is this frame's, through surfaces that come and go for one to seven frames each, in images that begin with another
// picture's light. The fault: a group left a frame sooner, when one image of the pair still holds the light of what stood there.
static void a_left_group_holds_nothing() {
    uint seed = 11u, stale = 0u, left = 0u, comes = 0u;
    for (int run = 0; run < 400; ++run) {
        uint pair[2] = {denoise_packed(float3{0.7f, 0.6f, 0.5f}), denoise_packed(float3{0.2f, 0.3f, 0.4f})};  // (made anew: whatever stood there)
        const uint first = run % 3 == 0 ? 0xFFFFFFF0u : 5u + static_cast<uint>(run);                          // (the count of the frames may come round)
        uint shown = run % 2 == 0 ? 0u : first + 3u;                                                          // of the group's word too
        bool there = false, was = false;
        int stays = 0;
        for (uint n = 0u; n < 200u; ++n) {
            const uint now = first + n;
            if (stays-- == 0) {
                there = !there;
                stays = static_cast<int>((seed = rt_hash(seed + 0x9E3779B9u)) >> 8u) % 7;
            }
            shown = there ? now : shown;
            if (there && !was && n >= 1u) {  // its place then showed no surface: a reader that looks finds none
                ++comes;
                stale += pair[(now - 1u) & 1u] != kNoLight ? 1u : 0u;
            }
            if (g_blind ? n >= 2u && now - shown > kRtGroupEmptied - 1u : rt_group_left(now, shown, n >= 2u)) {
                ++left;
            } else {
                pair[now & 1u] = there ? denoise_packed(float3{0.5f, 0.5f, 0.5f}) : kNoLight;
            }
            was = there;
        }
    }
    const bool good = comes > 5000u && left > 5000u && (stale == 0u) != g_blind;
    g_ok = g_ok && good;
    std::printf("a group that shows no surface: left %u times, %u surfaces came into one, %u found another's light: %s\n", left, comes, stale, good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// A memory of thirty frames kept in such a word every frame, its light risen and fallen by a fiftieth: near black, in a stage's usual light, near white and far over
// it. Rounded by a toss it comes to the new light over 256 pixels (no creep), each within a step of it (no band). The fault: rounded to the nearest it stops
// short wherever a frame's part of the way is under half a step.
static void a_memory_in_a_word_reaches_its_light() {
    double short_of = 0.0, most_short = 1.0, wide = 0.0;
    for (const float light : {2.0e-5f, 0.0021f, 0.18f, 0.98f, 1.0f, 40.0f}) {
        for (const float change : {1.02f, 0.98f}) {
            uint seed = 11u;
            double mean = 0.0, square = 0.0;
            for (int pixel = 0; pixel < 256; ++pixel) {
                uint kept = denoise_packed(float3{light, 0.6f * light, 0.3f * light});
                for (int n = 0; n < 240; ++n) {
                    const float3 now = float3{light, 0.6f * light, 0.3f * light} * change;
                    const auto draw = [&]() { return g_blind ? 0.5f : static_cast<float>((seed = rt_hash(seed + 0x9E3779B9u)) >> 8u) / 16777216.0f; };
                    const float3 toss = {draw(), draw(), draw()};
                    kept = denoise_tossed(lerp(denoise_light(kept), now, 1.0f / kRtSlowFrames), toss);
                }
                const double off = static_cast<double>(denoise_light(kept).x / (light * change) - 1.0f);
                mean += off / 256.0;
                square += off * off / 256.0;
            }
            short_of = std::max(short_of, std::abs(mean) / 0.02);
            most_short = std::min(most_short, std::abs(mean) / 0.02);
            wide = std::max(wide, std::sqrt(square));
        }
    }
    const bool good = g_blind ? most_short > 0.5 : short_of < 0.1 && wide < 0.004;
    g_ok = g_ok && good;
    std::printf("a memory of thirty frames in a word: %.1f %% of a step of 2 %% left at the most, a pixel off by %.2f %%: %s\n", short_of * 100.0, wide * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// How far the blur reaches in a lamp's shadow (rt_lights.hlsl): half of the penumbra there, by what stopped the ray. A lamp of radius 30, 1000 off, a pixel
// of 1 unit: a foot 5 units from the floor (a penumbra of 0.3), a post 500 off (60). The fault: twice the lamp's size for both.
static void a_shadow_is_blurred_by_its_penumbra() {
    const auto reach = [](float stopped) { return rt_diffuse_radius(rt_diffuse_share(g_blind ? 60.0f : max(rt_penumbra(30.0f, stopped, 1000.0f) / 0.3f, 1.0f), 1.0f), 1.0f); };
    const float foot = reach(5.0f), post = reach(500.0f), lit = rt_diffuse_radius(rt_diffuse_share(1000.0f, 1.0f), 1.0f);
    const bool good = g_blind ? post < 15.0f : foot == kRtDiffuseLeast && std::abs(post - 30.0f) < 1.0f && std::abs(lit - kRtDiffuseMost) < 1e-3f;
    g_ok = g_ok && good;
    std::printf("a lamp's shadow is blurred over %.1f pixels at a foot and %.1f under a post (half its penumbra 30), its open light over %.1f: %s\n", static_cast<double>(foot), static_cast<double>(post),
                static_cast<double>(lit), good ? (g_blind ? "refused" : "ok") : "FAIL");
}
static void over_time() {
    double worst = 0.0;
    for (const float bright : {2.0f, 8.0f}) {
        for (const float chance : {0.01f, 0.03f, 0.1f, 0.2f, 0.35f, 0.5f}) {
            const double mean = wall(chance, bright, -1.0f, 0.3f, g_blind ? Fault::Box : Fault::None).mean;
            std::printf(" %.3f", mean);
            worst = std::max(worst, std::abs(mean - 1.0));
        }
    }
    const bool good = g_blind ? worst > 0.1 : worst <= 0.02;
    g_ok = g_ok && good;
    std::printf("  a still light kept over time, worst %.2f %%: %s\n", worst * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
    // Half lit, then dark, then the other way: how much of the step is left two and eight frames on. The fault: one average of thirty frames.
    struct Change {
        const char* what;
        float before, after;
        double two, eight;
    };
    for (const Change& c : {Change{"a shadow falls", 0.5f, 0.0f, 0.1, 0.03}, Change{"a lamp is lit", 0.0f, 1.0f, 0.1, 0.03}, Change{"half a shadow lifts", 0.5f, 1.0f, 0.3, 0.2}}) {
        const Wall w = wall(c.before, 1.0f, c.after, 0.0f, g_blind ? Fault::Long : Fault::None);
        const double step = std::abs(static_cast<double>(c.after - c.before));
        const double two = std::abs(w.after[1] - static_cast<double>(c.after)) / step, eight = std::abs(w.after[7] - static_cast<double>(c.after)) / step;
        const bool soon = g_blind ? two > 0.8 && eight > 0.5 : two <= c.two && eight <= c.eight;
        g_ok = g_ok && soon;
        std::printf("%s: %.0f %% of the old light after 2 frames, %.0f %% after 8: %s\n", c.what, two * 100.0, eight * 100.0, soon ? (g_blind ? "refused" : "ok") : "FAIL");
    }
    // A red light goes blue at one brightness: only the chroma says so. The fault: a memory that asks the brightness alone (its light handed
    // on whole in colour), as the averages before it did: a metal kept red for as long as it held frames.
    {
        const float3 red = {2.0f, 0.2f, 0.1f}, blue = red * 0.0f + float3{0.1f, 0.2f, 2.0f};
        Memory memory;
        uint seed = 11u;
        float3 shown;
        for (int f = 0; f < 62; ++f) {
            shown = memory.frame(rays(seed, 0.8f, f < 60 ? red : blue, grey(0.05f)), kRtSlowFrames, g_blind ? Fault::Long : Fault::None);
        }
        const float left = shown.x / (0.8f * red.x);
        const bool soon = std::abs(rt_ycocg_luma(red) - rt_ycocg_luma(blue)) < 1e-6f && (g_blind ? left > 0.8f : left < 0.15f);
        g_ok = g_ok && soon;
        std::printf("a red light goes blue at one brightness: %.0f %% of the red after 2 frames: %s\n", static_cast<double>(left) * 100.0, soon ? (g_blind ? "refused" : "ok") : "FAIL");
    }
    if (g_blind) {
        return;
    }
    // The perceived colour and back, at every brightness and colour the images hold.
    float off = 0.0f;
    for (const float light : {0.001f, 0.05f, 1.0f, 40.0f}) {
        for (const float3 hue : {float3{1.0f, 1.0f, 1.0f}, float3{1.0f, 0.0f, 0.0f}, float3{0.0f, 1.0f, 0.0f}, float3{0.0f, 0.0f, 1.0f}, float3{1.0f, 0.6f, 0.0f}}) {
            const float3 c = hue * light, back = rt_unperceive(rt_perceive(c)) - c;
            off = std::max({off, std::abs(back.x) / light, std::abs(back.y) / light, std::abs(back.z) / light});
        }
    }
    const float3 none = rt_perceive({0.0f, 0.0f, 0.0f}), black = rt_unperceive(none);
    const bool same = off < 0.001f && none.x == 0.0f && none.y == 0.0f && none.z == 0.0f && black.x == 0.0f && black.y == 0.0f && black.z == 0.0f;
    g_ok = g_ok && same;
    std::printf("a colour perceived and back: off by %.5f of it: %s\n", static_cast<double>(off), same ? "ok" : "FAIL");
    // A mirror image that slides (rt_frames_sliding): a mirror and a polished metal hold this frame's rays alone, a wide lobe eight frames, and what stands all of
    // its own.
    const float glass = rt_frames_sliding(30.0f, 4.0f, 0.02f, 1.0f), gold = rt_frames_sliding(30.0f, 4.0f, 0.14f, 1.0f), deck = rt_frames_sliding(30.0f, 4.0f, 0.8f, 1.0f);
    const bool slides = glass == 1.0f && gold == 1.0f && deck == kRtSlidingWide && rt_frames_sliding(30.0f, 0.05f, 0.14f, 1.0f) == 30.0f && rt_frames_sliding(3.0f, 4.0f, 0.8f, 1.0f) == 3.0f;
    g_ok = g_ok && slides;
    std::printf("a mirror image that slides 4 pixels a frame: %.0f frames held on a mirror, %.0f on polished metal, %.0f on dull: %s\n", static_cast<double>(glass), static_cast<double>(gold),
                static_cast<double>(deck), slides ? "ok" : "FAIL");
    // A body breathes toward its own other finger, 5 units off, 0.4 units a frame (gi_along): what the sample weighs stays. Planted: it is left standing.
    const float3 finger = {0.0f, 0.0f, 5.0f};
    const auto weighed = [&](bool goes) {
        float3 at = finger, stood = {0.0f, 0.0f, 0.0f};
        float w = 1.0f;
        for (int frame = 0; frame < 8; ++frame) {
            const float3 step_ = {0.0f, 0.0f, 0.4f}, now = stood + step_, along = step_ * (goes ? gi_along(at, stood) : 0.0f);
            w *= gi_jacobian(at + along, {0.0f, 0.0f, -1.0f}, now, stood + along);
            at = at + along;
            stood = now;
        }
        return w;
    };
    const float with = weighed(true), left = weighed(false);
    const bool stays = std::abs(with - 1.0f) < 0.01f && left > 4.0f && gi_along({0.0f, 0.0f, 500.0f}, {0.0f, 0.0f, 0.0f}) == 0.0f;
    g_ok = g_ok && stays;
    // Nor is a sample shared from nearer than a hundredth of the way to the eye (kReuseNear), whichever of the two receivers stands so near; from further it is. A place that
    // stood still keeps its own from however near (kReuseSteps): by a step of a five hundredth of the sample's distance it is given up again.
    const float3 seen_at = {0.0f, 0.0f, 1000.0f}, back = {0.0f, 0.0f, -1.0f};
    const auto shared = [&](float mine, float its) { return gi_jacobian(seen_at, back, seen_at - float3{0.0f, 0.0f, mine}, seen_at - float3{0.0f, 0.0f, its}); };
    const bool apart = shared(5.0f, 40.0f) < 0.0f && shared(40.0f, 5.0f) < 0.0f && std::abs(shared(40.0f, 40.0f) - 1.0f) < 1e-4f && std::abs(shared(30.0f, 40.0f) - 16.0f / 9.0f) < 1e-3f &&
                       std::abs(shared(0.5f, 0.5f) - 1.0f) < 1e-3f && shared(5.0f, 5.01f) < 0.0f;
    g_ok = g_ok && apart;
    std::printf("a sample 5 units off, seen from 1000, is not shared but by a place that stands still; one 30 off is: %s\n", apart ? "ok" : "FAIL");
    std::printf("the light of a finger on the next after 8 frames of breathing: %.2f of what it was, left standing %.1f: %s\n", static_cast<double>(with), static_cast<double>(left), stays ? "ok" : "FAIL");
}

// The first pass keeps all the light its rays bring: a light one ray in forty finds, and the lamp's core one in five hundred meets, which is
// most of the light there. The fault: a ray held to what the six others bring, as the pass once did.
static void spikes() {
    const auto kept = [](float chance, float bright, float dim) {
        uint seed = 5u;
        double got = 0.0;
        constexpr int kFrames = 160;
        for (int f = 0; f < kFrames; ++f) {
            for (const float3& v : rays(seed, chance, grey(bright), grey(dim), g_blind)) {
                got += static_cast<double>(v.x);
            }
        }
        return got / (static_cast<double>(kWide) * kWide * kFrames * static_cast<double>(chance * bright + (1.0f - chance) * dim));
    };
    const double seldom = kept(0.025f, 8.0f, 0.3f), core = kept(0.002f, 400.0f, 0.2f);
    const bool good = g_blind ? core < 0.5 : std::fabs(seldom - 1.0) < 0.05 && std::fabs(core - 1.0) < 0.1;
    g_ok = g_ok && good;
    std::printf("the first pass: a seldom light keeps %.1f %%, a lamp's core %.1f %%: %s\n", seldom * 100.0, core * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The blur over space (rt_diffuse_radius, rt_specular_radius, the facings, rt_fused_hit): a contact's light is spread four pixels and a far bounce's
// forty; a mirror's image under two and a brushed metal's by its lobe; a settled light less than a noisy one; round a ring's curve a neighbour
// still counts and over a corner it does not; two lights in one signal stand where most of the light does. The fault: a radius by the
// noise alone, a mirror's as wide as a metal's.
static void blur_over_space() {
    const float pixel = 2.0f * 0.41421356f / 1662.0f, away = 600.0f;  // DLSS Quality's 4K input, six metres off
    const auto wide = [&](float rough, float hit, float noise) { return g_blind ? kRtSpecularMost * noise : rt_specular_radius(rough, away, hit, pixel, noise); };
    const bool mirror = wide(0.02f, 1000.0f, 1.0f) < 2.0f && wide(0.0f, 1e5f, 1.0f) == 0.0f, brushed = wide(0.3f, 1000.0f, 1.0f) > 15.0f && wide(0.3f, 1e5f, 1.0f) <= kRtSpecularMost;
    const bool contact = wide(0.3f, 2.0f, 1.0f) < 1.0f;
    bool rises = true;
    for (int k = 1; k <= 100; ++k) {
        const float rough = 0.01f * static_cast<float>(k);
        rises = rises && wide(rough, 1000.0f, 1.0f) >= wide(rough - 0.01f, 1000.0f, 1.0f) && wide(rough, 1000.0f, 0.2f) <= wide(rough, 1000.0f, 1.0f);
    }
    const bool specular = mirror && brushed && contact && rises;
    const auto disc = [&](float hit, float noise) { return rt_diffuse_radius(rt_diffuse_share(hit, pixel * away), noise); };
    const bool diffuse = disc(0.5f, 1.0f) == kRtDiffuseLeast && std::abs(disc(5000.0f, 1.0f) - kRtDiffuseMost) < 1e-3f && disc(5000.0f, 0.0f) == kRtDiffuseLeast &&
                         disc(20.0f, 1.0f) > kRtDiffuseLeast && disc(20.0f, 1.0f) < kRtDiffuseMost;
    const auto at = [](float degrees) { return std::cos(degrees * 0.01745329f); };
    const bool facing = rt_diffuse_facing(1.0f) == 1.0f && rt_diffuse_facing(at(25.0f)) > 0.6f && rt_diffuse_facing(at(61.0f)) == 0.0f &&
                        rt_specular_facing(1.0f, 0.05f) == 1.0f && rt_specular_facing(at(5.0f), 0.05f) == 0.0f && rt_specular_facing(at(5.0f), 0.5f) > 0.5f;
    const bool fused = rt_fused_hit(1.0f, 10.0f, 0.0f, 9000.0f) == 10.0f && std::abs(rt_fused_hit(3.0f, 10.0f, 1.0f, 50.0f) - 20.0f) < 1e-4f && rt_fused_hit(0.0f, 10.0f, 0.0f, 50.0f) == 0.0f;
    const bool weights = rt_light_weight(0.0f, 0.0f, 1.0f) == 1.0f && rt_light_weight(0.5f, 0.01f, 1.0f) < 0.01f && rt_light_weight(0.05f, 0.1f, 1.0f) > 0.9f &&
                         rt_noise_left(1.0f, 1.0f, 1.0f, 1.0f) == 1.0f && rt_noise_left(1.0f, 30.0f, 1.0f, 1.0f) < 0.14f && rt_noise_left(1.0f, 2.0f, kRtHeldDiffuse, 1.0f) == 1.0f;
    const bool good = g_blind ? !specular : specular && diffuse && facing && fused && weights;
    g_ok = g_ok && good;
    std::printf("the blur over space: a mirror %.1f pixels, a brushed metal %.1f, its contact %.1f: %s\n", static_cast<double>(wide(0.02f, 1000.0f, 1.0f)),
                static_cast<double>(wide(0.3f, 1000.0f, 1.0f)), static_cast<double>(wide(0.3f, 2.0f, 1.0f)), good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The first pass over the raw rays (rt_first_reach): polished metal, a roughness of 0.05 to 0.12, takes the pixels beside its own where its ray went into
// the room, at every size of the picture; a mirror and a contact do not. The fault: the reach by the roughness alone, none under 0.12.
static void polished_metal_has_neighbours() {
    const float nearest = kRtFirstReach * std::sqrt(0.5f / 6.0f) - 0.25f;  // the disc's innermost tap, and the room the pass gives it
    bool metal = true, others = true;
    for (const float lines : {1080.0f, 1440.0f, 2160.0f}) {
        const float pixel = 2.0f * 0.41421356f / lines;
        const auto reach = [&](float rough, float hit) { return g_blind ? kRtFirstReach * smoothstep(0.03f, 0.3f, rough) : rt_first_reach(rough, 600.0f, hit, pixel); };
        for (int k = 0; k <= 7; ++k) {
            metal = metal && reach(0.05f + 0.01f * static_cast<float>(k), 2000.0f) >= nearest;
        }
        others = others && reach(0.02f, 1e5f) < nearest && reach(0.0f, 1e5f) == 0.0f && reach(0.08f, 5.0f) < nearest && reach(0.08f, 0.0f) < nearest &&
                 reach(0.3f, 0.0f) == kRtFirstReach && reach(1.0f, 1e5f) == kRtFirstReach;
    }
    const bool good = g_blind ? !metal : metal && others;
    g_ok = g_ok && good;
    std::printf("the first pass on polished metal: %s\n", good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The upscaler's mark (rt_light_went) is as strong as the change: a flash whole, a step of a twentieth, or a light not sure to be another, none, and between
// them it only rises, at no place by a jump. The fault: one mark for every light sure to have gone by a seventh.
static void a_mark_is_as_strong_as_the_change() {
    const float3 was = {0.5f, 1.0f, 0.25f};
    const auto mark = [&](float times, float changed) {
        const float3 now = was * times;
        return g_blind ? (changed > 0.5f && rt_apart(rt_perceive(now), rt_perceive(was)) > 0.2f ? 1.0f : 0.0f) : rt_light_went(now, was, changed);
    };
    float last = 0.0f, step = 0.0f;
    bool rises = true;
    for (int k = 0; k <= 400; ++k) {
        const float m = mark(1.0f + 0.01f * static_cast<float>(k), 1.0f);
        rises = rises && m >= last;
        step = std::max(step, m - last);
        last = m;
    }
    const bool ends = mark(4.0f, 1.0f) == 1.0f && mark(1.05f, 1.0f) == 0.0f && mark(4.0f, 0.0f) == 0.0f && mark(0.2f, 1.0f) > 0.4f && mark(1.3f, 1.0f) < 0.2f;
    const bool good = g_blind ? step > 0.5f : rises && ends && step < 0.02f;
    g_ok = g_ok && good;
    std::printf("the upscaler's mark: no step over %.3f: %s\n", static_cast<double>(step), good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The clear layer's memory (rt_clear_frames): a glint that runs over water by some pixels a frame, a pixel wide, shown by the average. How long the trail is
// that holds an eightieth of its light; and still water, noisy by its one ray, keeps the long memory at every rate. The fault: eight frames for all.
static void waves_leave_no_trail() {
    const auto trail = [](float slides) {
        const float frames = g_blind ? kRtClearFrames : rt_clear_frames(slides, 1.0f);
        float light = 1.0f;
        int k = 0;
        for (; light / frames > 0.1f / kRtClearFrames && k < 200; ++k) {  // its share of the picture `k` frames after it went by
            light *= 1.0f - 1.0f / frames;
        }
        return slides * static_cast<float>(k);
    };
    const float glint = trail(4.0f), slow = trail(1.0f);
    const bool still = rt_clear_frames(0.0f, 1.0f) == 8.0f && rt_clear_frames(0.5f, 4.0f) == 32.0f && rt_clear_frames(100.0f, 1.0f) == 2.5f && rt_clear_frames(100.0f, 0.25f) == 1.0f;
    // The upscaler's mask reads it back from the whole frames kept: all of the move, and none on still water.
    // From waves that throw the picture by two pixels on it is 0.35 to 0.5.
    const auto told = [](float slides, float rate) { return rt_sea_mark(std::floor(rt_clear_frames(slides, rate)), rate); };
    bool mask = told(4.0f, 1.0f) == 0.5f && told(4.0f, 4.0f) == 0.5f && told(0.0f, 1.0f) == 0.0f && told(0.0f, 4.0f) == 0.0f;
    for (int step = 0; step <= 100; ++step) {
        const float runs = told(2.0f + 0.1f * static_cast<float>(step), 1.0f), runs4 = told(2.0f + 0.1f * static_cast<float>(step), 4.0f);
        mask = mask && runs >= 0.35f && runs <= 0.5f && runs4 >= 0.35f && runs4 <= 0.5f;
    }
    const bool good = g_blind ? glint > 60.0f : glint <= 36.0f && slow <= 18.0f && still && mask;
    g_ok = g_ok && good;
    std::printf("a glint on running water: a trail of %.0f pixels, %.0f where it runs slowly: %s\n", static_cast<double>(glint), static_cast<double>(slow), good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The noise an average is thought to hold (rt_noise_left) against what it holds, where a reservoir shows one sample for several frames: the
// slow average of 30 frames, 4000 pixels each a row of lights drawn at random and kept for 8 frames. And two ages in one half float, all of
// them. The fault: every frame taken for a light of its own, and the specks a still view keeps are called the picture.
static void noise_of_held_samples() {
    std::mt19937 draw(7u);
    std::normal_distribution<float> light(0.0f, 1.0f);
    double square = 0.0;
    const int pixels = 4000, held = static_cast<int>(kRtHeldDiffuse);
    for (int p = 0; p < pixels; ++p) {
        float mean = 0.0f, now = light(draw);
        const int turn = p % held;
        for (int f = 0; f < 240; ++f) {
            if (f % held == turn) {
                now = light(draw);
            }
            mean += (now - mean) / std::min(static_cast<float>(f + 1), kRtSlowFrames);
        }
        square += static_cast<double>(mean) * mean;
    }
    const double holds = std::sqrt(square / pixels), thought = rt_noise_left(1.0f, kRtSlowFrames, g_blind ? 1.0f : kRtHeldDiffuse, 1.0f);
    const bool close = thought > 0.75 * holds && thought < 1.35 * holds, good = g_blind ? !close : close;
    g_ok = g_ok && good;
    std::printf("the noise left where samples are held: %.3f, thought %.3f: %s\n", holds, thought, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// Lights of one brightness and two colours, a pixel the one and the next the other, as a reservoir that picks by brightness leaves them: that is
// noise and the blur mixes them (rt_stray). The fault: only the luma is asked, there is none, and each colour stays in its own patches.
static void colours_are_noise() {
    const float3 warm = rt_perceive({0.60f, 0.50f, 0.20f}), cold = rt_perceive({0.4f, 0.45f, 0.5f});
    const float3 half_ = (warm - cold) * 0.5f, room = {std::abs(half_.x), std::abs(half_.y), std::abs(half_.z)};
    const float left = rt_noise_left(g_blind ? room.x : rt_stray(room, 0.0f), 1.0f, kRtHeldDiffuse, 1.0f), mix = rt_light_weight(rt_apart(warm, cold), left, warm.x);
    const bool good = g_blind ? mix < 0.05f : room.x < 0.02f && mix > 0.4f && rt_stray({0.3f, 0.0f, 0.0f}, 0.4f) == 0.5f;
    g_ok = g_ok && good;
    std::printf("two colours of one brightness: each counts %.3f in the other: %s\n", static_cast<double>(mix), good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// Nine pixels of a smooth slope hold no grain, whatever its steepness, and nine of pure noise hold all of it, as often as many as too little
// (rt_grain). The fault: the spread about their mean, which calls a highlight's flank noise, and the blur lays its own grain there.
static void a_slope_is_no_grain() {
    const auto grain = [](const float (&v)[9]) {
        float first = 0.0f, square = 0.0f, across = 0.0f, down = 0.0f;
        for (int k = 0; k < 9; ++k) {
            first += v[k];
            square += v[k] * v[k];
            across += v[k] * static_cast<float>(k % 3 - 1);
            down += v[k] * static_cast<float>(k / 3 - 1);
        }
        const float variance = std::max(square / 9.0f - first * first / 81.0f, 0.0f);
        return g_blind ? std::sqrt(variance) : rt_grain(variance, across / 6.0f, down / 6.0f);
    };
    std::mt19937 draw(11u);
    std::normal_distribution<float> noise(0.0f, 0.1f);
    double slope = 0.0, found = 0.0, whole = 0.0;
    const int turns = 20000;
    for (int t = 0; t < turns; ++t) {
        float flat[9], steep[9], first = 0.0f, square = 0.0f;
        const float x = 0.3f * std::cos(static_cast<float>(t)), y = 0.3f * std::sin(static_cast<float>(t));
        for (int k = 0; k < 9; ++k) {
            flat[k] = noise(draw);
            steep[k] = 1.0f + x * static_cast<float>(k % 3 - 1) + y * static_cast<float>(k / 3 - 1);
            first += flat[k];
            square += flat[k] * flat[k];
        }
        slope = std::max(slope, static_cast<double>(grain(steep)));
        const double g = grain(flat);
        found += g * g;
        whole += square / 9.0 - first * first / 81.0;
    }
    const double share = std::sqrt(found / whole);
    const bool level = slope < 0.01, good = g_blind ? !level : level && share > 0.97 && share < 1.03;
    g_ok = g_ok && good;
    std::printf("a smooth slope's grain %.4f, pure noise's %.2f of its spread: %s\n", slope, share, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A mirror's pixel is filtered by how far its surface turns within it (rt_curved_rough): a bevel three pixels wide as a wide lobe, a flat mirror and
// a ball two hundred pixels across as the mirrors they are, a rough face as it was. The fault: the metal's own roughness alone, and the bevel keeps one ray's dots.
static void a_bevel_is_a_wide_lobe() {
    const auto by = [](float rough, float turn) { return g_blind ? rough : rt_curved_rough(rough, turn); };
    const float bevel = by(0.02f, 0.25f), flat = by(0.02f, 0.0f), ball = by(0.02f, 1.0f / 100.0f), rough = by(0.6f, 0.25f);
    const bool wide = bevel > 0.25f && rt_specular_radius(bevel, 500.0f, 5000.0f, 0.0006f, 1.0f) > 8.0f, kept = flat == 0.02f && ball == 0.02f && rough == 0.6f;
    const bool good = g_blind ? !wide : wide && kept;
    g_ok = g_ok && good;
    std::printf("a bevel's lobe %.2f, a flat mirror's %.2f, a ball's %.2f, a rough face's %.2f: %s\n", static_cast<double>(bevel), static_cast<double>(flat),
                static_cast<double>(ball), static_cast<double>(rough), good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The wide discs lie along a bend and reach across it only as far as the lobe goes (rt_across_bend, rt_denoise_common.hlsli denoise_lay): on a bevel
// three pixels wide that turns a quarter of a radian a pixel most of the eight taps meet it, and a flat face keeps its round disc whole.
// The fault: the round disc, of which one tap or none meets the bevel, and each of its pixels keeps one ray's dots.
static void a_disc_lies_along_a_bend() {
    int met = 0, asked = 0;
    for (int frame = 0; frame < 64; ++frame) {
        for (int k = 0; k < 8; ++k) {
            const float angle = 2.3999632f * static_cast<float>(k) + 6.2831853f * 0.61803399f * static_cast<float>(frame);
            const float out = std::sqrt((static_cast<float>(k) + 0.5f) / 8.0f);
            met += std::fabs(out * std::sin(angle) * (g_blind ? 20.0f : rt_across_bend(20.0f, 0.25f, 0.4f, 1.0f))) <= 1.5f ? 1 : 0;
            ++asked;
        }
    }
    const double share = static_cast<double>(met) / asked;
    const bool most = share > 0.85, good = g_blind ? !most : most && rt_across_bend(20.0f, 0.0f, 0.4f, 1.0f) == 20.0f && rt_across_bend(20.0f, 1.0f, 0.4f, 1.0f) == 1.0f;
    g_ok = g_ok && good;
    std::printf("of a wide disc's taps %.0f in a hundred meet a bevel three pixels wide: %s\n", 100.0 * share, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// Where another denoiser follows, a pixel takes a kept sample over from another pixel of its square each frame (rt_shuffled): no two pixels take the
// same one, none reaches over three pixels, the checkerboard's traced pixels take traced ones, and a sample moves on every frame. The fault: each
// takes its own, and a bright sample stands on one pixel for as long as it is kept.
static void a_kept_sample_moves_on() {
    std::mt19937 any(5u);
    bool whole = true;
    int stood = 0, asked = 0;
    for (int frame = 0; frame < 64; ++frame) {
        const uint turn = any();
        std::vector<int> taken;
        for (int y = 8; y < 24; ++y) {
            for (int x = 8; x < 24; ++x) {
                const int2 from = g_blind ? int2(x, y) : rt_shuffled(int2(x, y), turn);
                whole = whole && std::abs(from.x - x) <= 3 && std::abs(from.y - y) <= 3 && ((from.x + from.y) & 1) == ((x + y) & 1);
                taken.push_back(from.y * 64 + from.x);
                stood += from.x == x && from.y == y ? 1 : 0;
                ++asked;
            }
        }
        std::sort(taken.begin(), taken.end());
        whole = whole && std::adjacent_find(taken.begin(), taken.end()) == taken.end();
    }
    const bool moves = stood == 0, good = g_blind ? !moves : moves && whole;
    g_ok = g_ok && good;
    std::printf("of the samples handed on %d of %d stay on their pixel: %s\n", stood, asked, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A lamp's light on a ceiling over a dark floor goes out, or comes on: how much of the change the bounce still lacks three rays after, eight and sixteen, over
// all pixels, and the most any pixel shows against the lit truth. The fault: no kept sample is looked at again.
static void a_light_that_changes() {
    constexpr int kRow = 256, kWarm = 80, kAfter = 17, kTrials = 24;
    constexpr float kDim = 0.05f, kLamp = 10.0f;
    double lacks[2][3] = {}, brightest = 0.0;
    const bool looks = !std::exchange(g_blind, false);
    for (const int on : {0, 1}) {
        for (int trial = 0; trial < kTrials; ++trial) {
            bool lit = on == 0;
            const auto meets = [&](float3 at, float3 way) {
                const float t = kRoomHigh / std::max(way.z, 1e-6f);
                GiReservoir r;
                r.m = 1.0f;
                r.w = 0.0f;
                r.at = {at.x + way.x * t, way.y * t, kRoomHigh};
                r.n = {0.0f, 0.0f, -1.0f};
                const float l = lit && r.at.x * r.at.x + r.at.y * r.at.y < 0.25f ? kLamp : kDim;
                r.light = {l, l, l};
                return r;
            };
            GiReservoir nothing;
            nothing.m = nothing.w = 0.0f;
            std::vector<GiReservoir> before(kRow, nothing), now(kRow, nothing);
            double full = 0.0, dark = 0.0;
            for (int i = 0; i < kRow; ++i) {
                const float x = (static_cast<float>(i) + 0.5f) / kRow * 2.0f - 1.0f;
                uint seed = rt_hash(static_cast<uint>(i) + 991u);
                for (int k = 0; k < 4000; ++k) {
                    const float2 u = {(static_cast<float>(k) + rt_random(seed)) / 4000.0f, rt_random(seed)};
                    lit = true;
                    full += static_cast<double>(meets({x, 0.0f, 0.0f}, rt_cosine(kUp, u)).light.x) / 4000.0 / kRow;
                }
            }
            dark = kDim;
            for (int f = 0; f < kWarm + kAfter; ++f) {
                lit = (f < kWarm) == (on == 0);
                double mean = 0.0;
                for (int i = 0; i < kRow; ++i) {
                    uint seed = rt_hash(static_cast<uint>(f + trial * 1000) * 4096u + static_cast<uint>(i) + 17u);
                    const float3 at = {(static_cast<float>(i) + 0.5f) / kRow * 2.0f - 1.0f, 0.0f, 0.0f};
                    g_pixel = at;
                    GiOther others[2];
                    uint count = 0u;
                    for (uint k = 0; k < 2u && f > 0; ++k) {
                        const int j = k == 0u ? i : i + static_cast<int>(std::floor((rt_random(seed) * 2.0f - 1.0f) * 16.0f + 0.5f));
                        if (j >= 0 && j < kRow) {
                            others[count++] = {before[static_cast<size_t>(j)], {(static_cast<float>(j) + 0.5f) / kRow * 2.0f - 1.0f, 0.0f, 0.0f}, kUp, k == 0u, false};
                        }
                    }
                    float3 shown;
                    now[static_cast<size_t>(i)] = gi_passed([&](float3 way) { return meets(at, way); }, others, count, i, f, at, kUp, 20.0f, looks, shown, seed);
                    mean += static_cast<double>(shown.x) / kRow;
                    if (on == 1 && f >= kWarm) {
                        brightest = std::max(brightest, static_cast<double>(shown.x) / full);
                    }
                }
                before.swap(now);
                const int after = f - kWarm;
                if (after == 3 || after == 8 || after == 16) {
                    lacks[on][after == 3 ? 0 : after == 8 ? 1 : 2] += (on == 0 ? mean - dark : full - mean) / (full - dark) / kTrials;
                }
            }
        }
    }
    g_blind = !looks;
    const bool good = looks ? std::abs(lacks[0][0]) < 0.12 && std::abs(lacks[0][1]) < 0.06 && lacks[1][2] < 0.6 : lacks[0][0] > 0.5 && lacks[0][1] > 0.4;
    g_ok = g_ok && good;
    std::printf("a light put out: %.1f %%, %.1f %%, %.1f %% of it still there 3, 8, 16 rays after; put on: %.1f %%, %.1f %%, %.1f %% lacking, the brightest pixel %.1f times the truth: %s\n",
                lacks[0][0] * 100.0, lacks[0][1] * 100.0, lacks[0][2] * 100.0, lacks[1][0] * 100.0, lacks[1][1] * 100.0, lacks[1][2] * 100.0, brightest,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// How long a pixel takes its own kept sample's word for being in sight: the pictures between two rays that go to it, a look at it (gi_looks_again) or an ask
// (gi_sure), where every pixel has a ray, on the checkerboard and with a ray at one in four: eight at most. All pixels look in one turn of their rays, and a
// square of eight asks as one. The fault: no ask between the looks where a pixel has one ray in four.
static void asked_and_sure() {
    static constexpr uint kTurns[4] = {0u, 2u, 1u, 3u};
    uint longest[3] = {};
    bool as_one = true;
    for (uint shift = 0u; shift < 3u; ++shift) {
        const uint every = 1u << shift;
        for (uint pixel = 0u; pixel < 1024u; ++pixel) {
            const uint x = pixel & 31u, y = pixel >> 5u;
            int last = -1;
            for (uint f = 0u; f < 96u; ++f) {
                if (shift == 1u ? ((x ^ y ^ f) & 1u) != 0u : shift == 2u && ((kTurns[f & 3u] + 2u * y) & 3u) != (x & 3u)) {
                    continue;  // (rt_indirect.hlsl main)
                }
                const uint turn = f >> shift;
                as_one = as_one && gi_sure(x, y, turn, every) == gi_sure(x & ~7u, y & ~7u, turn, every) && gi_looks_again(turn) == (turn % kGiLooks == 0u);
                if (gi_looks_again(turn) || !gi_sure(x, y, turn, g_blind ? 1u : every)) {
                    longest[shift] = last < 0 ? longest[shift] : std::max(longest[shift], f - static_cast<uint>(last));
                    last = static_cast<int>(f);
                }
            }
        }
    }
    const bool right = as_one && longest[0] <= 8u && longest[1] <= 8u && longest[2] <= 8u, good = g_blind ? !right : right;
    g_ok = g_ok && good;
    std::printf("a kept sample's sight is asked for every %u, %u, %u pictures at least (a ray at each pixel, each second, each fourth): %s\n", longest[0], longest[1], longest[2],
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// All the lamps shown, or the one kept (lamp_all_shown): in the open, where two lamps of two colours reach every pixel, the average of 30 frames holds
// their colours to a hundredth, by the kept lamp alone to a tenth; where a plate hides one of them for part of the row the colour stays the one
// that is not hidden. The fault: all of them wherever any light arrives, and the shade takes the hidden lamp's colour.
static void lamps_shown() {
    constexpr int kRow = 64, kLines = 8, kWarm = 60;
    double grain = 0.0, plain = 0.0, tint = 0.0;
    for (const bool plate : {false, true}) {
        const int kFrames = plate ? 8000 : 240;  // (at the plate the mean is judged: many frames, or its own noise is)
        g_lamps = {{{-0.55f, 0.0f, 3.0f}, 0.06f, 60.0f}, {{0.55f, 0.0f, 3.0f}, 0.06f, 100.0f}};
        std::vector<double> whole(kRow), second(kRow), mean(kRow);
        const auto at_of = [&](int i) { return float3{(static_cast<float>(i) - 0.5f * kRow) * 0.02f + (plate ? 0.1f : 1.5f), 0.0f, 0.0f}; };
        for (int i = 0; i < kRow; ++i) {
            for (uint k = 0u; k < 2u; ++k) {
                float3 light;
                float4 place;
                uint slot;
                lamp_shows(k, at_of(i), kUp, light, place, slot);
                int clear = 0;
                for (uint p = 0u; p < kPoints; ++p) {
                    clear += lamp_clear(at_of(i), place, p) ? 1 : 0;
                }
                whole[static_cast<size_t>(i)] += static_cast<double>(light.x) * clear / kPoints;
                second[static_cast<size_t>(i)] += k == 1u ? static_cast<double>(light.x) * clear / kPoints : 0.0;
            }
        }
        const LampSample nothing = {0xFFFFFFFFu, 0u, 0.0f, 0.0f, 0.0f, {}, {}, 0u};
        std::vector<LampSample> before(kRow * kLines, nothing), now(kRow * kLines, nothing);
        std::vector<double> slow(kRow * kLines), slow_kept(kRow * kLines);
        double off = 0.0, off_kept = 0.0;
        int counted = 0;
        for (int f = 0; f < kFrames; ++f) {
            for (int p = 0; p < kRow * kLines; ++p) {
                const int i = p % kRow;
                uint seed = rt_hash(static_cast<uint>(f) * 65536u + static_cast<uint>(p) + 11u);
                const float3 at = at_of(i);
                g_pixel = at;
                LampSample canon = nothing;
                canon.count = 2.0f;
                canon.point_ = std::min(static_cast<uint>(rt_random(seed) * static_cast<float>(kPoints)), kPoints - 1u);
                float sum = 0.0f, of_second = 0.0f;
                for (uint k = 0u; k < 2u; ++k) {
                    float3 light;
                    float4 place;
                    uint slot;
                    const float mine = lamp_shows(k, at, kUp, light, place, slot);
                    sum += mine;
                    of_second += k == 1u ? light.x : 0.0f;
                    if (rt_random(seed) * sum < mine) {
                        canon = {k, canon.point_, 0.0f, 2.0f, mine, light, place, slot};
                    }
                }
                canon.weight = sum / canon.shows;
                LampOther others[kLampOthers] = {};
                const LampSample& was = before[static_cast<size_t>(p)];
                others[0] = {was.index, was.point_, was.weight, was.count, at, kUp, at, true};
                LampSample& r = now[static_cast<size_t>(p)];
                const bool blind = g_blind;
                g_blind = false;  // (the shadows stand: the fault is the choice's)
                r = lamp_share(canon, true, others, f > 0 ? 1u : 0u, at, kUp, at, 20.0f, seed);
                g_blind = blind;
                const float arrives = r.weight * r.shows / sum, all = g_blind ? 1.0f : lamp_all_shown(arrives);
                const double kept = r.index == 1u ? static_cast<double>(r.light.x * r.weight) : 0.0, shown = kept * (1.0f - all) + static_cast<double>(of_second * arrives * all);
                const double by = 1.0 / std::min(f + 1, 30);
                slow[static_cast<size_t>(p)] += (shown - slow[static_cast<size_t>(p)]) * by;
                slow_kept[static_cast<size_t>(p)] += (kept - slow_kept[static_cast<size_t>(p)]) * by;
                if (f >= kWarm) {
                    mean[static_cast<size_t>(i)] += shown / (kLines * (kFrames - kWarm));
                    if (!plate) {
                        off += std::pow((slow[static_cast<size_t>(p)] - second[static_cast<size_t>(i)]) / whole[static_cast<size_t>(i)], 2.0);
                        off_kept += std::pow((slow_kept[static_cast<size_t>(p)] - second[static_cast<size_t>(i)]) / whole[static_cast<size_t>(i)], 2.0);
                        ++counted;
                    }
                }
            }
            before.swap(now);
        }
        if (plate) {
            for (int i = 0; i < kRow; ++i) {
                const double full = 0.05 * whole[kRow - 1];
                tint = whole[static_cast<size_t>(i)] > full ? std::max(tint, std::abs(mean[static_cast<size_t>(i)] - second[static_cast<size_t>(i)]) / whole[static_cast<size_t>(i)]) : tint;
            }
        } else {
            grain = std::sqrt(off / counted);
            plain = std::sqrt(off_kept / counted);
        }
    }
    // The most of a hidden lamp's light that is shown, whatever share it has of the pixel's.
    double leak = 0.0;
    for (int k = 0; k <= 1000; ++k) {
        const float hidden = static_cast<float>(k) / 1000.0f;
        leak = std::max(leak, static_cast<double>((g_blind ? 1.0f : lamp_all_shown(1.0f - hidden)) * (1.0f - hidden) * hidden));
    }
    const bool good = g_blind ? tint > 0.2 && leak > 0.2 : grain < 0.01 && plain > 0.08 && tint < 0.02 && leak < 0.01;
    g_ok = g_ok && good;
    std::printf("all the lamps shown: colour off %.1f %% in the open (the kept lamp alone %.1f %%), %.1f %% at the plate, a hidden lamp shows %.2f %% of the light at the most: %s\n", grain * 100.0,
                plain * 100.0, tint * 100.0, leak * 100.0,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A crowded tile (rt_lights.hlsl): one lamp that lights the wall and many that hardly do, four of those the tile's strongest by its middle ray.
// Each is weighed once a frame by what it lays and one drawn in the same walk (lamp_drawn), and every pixel is handed its own reservoir. The light is
// there whole and calm in every frame, however many are listed. The fault is what was there: the four strongest for certain, the rest by chance, and
// what a pixel was handed held to twice its group's mean, which had not found the lamp either: every find was cut to their dark, and whole tiles of a
// red wall stood black.
static void a_crowded_tile_keeps_its_lamp() {
    constexpr int kFrames = 400, kWarm = 60;
    double least = 1.0e9, greatest = 0.0, grain = 0.0, fair = 0.0;
    for (const uint listed : {12u, 24u, 60u, 200u}) {
        const uint lamp = 4u + (listed - 4u) / 3u;
        g_lamps.clear();
        for (uint k = 0u; k < listed; ++k) {
            g_lamps.push_back({{1.5f + (k % 7u == 0u ? 0.4f : 0.0f), 0.0f, 3.0f}, 0.06f, k == lamp ? 100.0f : 0.02f});
        }
        const LampSample nothing = {0xFFFFFFFFu, 0u, 0.0f, 0.0f, 0.0f, {}, {}, 0u};
        LampSample before[64], now[64];
        std::fill(before, before + 64, nothing);
        const float3 at = {1.5f, 0.0f, 0.0f};
        g_pixel = at;
        std::vector<double> drawn(listed);
        double got = 0.0, truth = 0.0, square_off = 0.0;
        for (uint k = 0u; k < listed; ++k) {
            float3 light;
            float4 place;
            uint slot;
            truth += static_cast<double>(lamp_shows(k, at, kUp, light, place, slot));
        }
        for (int f = 0; f < kFrames; ++f) {
            float brings[64], sum = 0.0f, count = 0.0f;
            for (int p = 0; p < 64; ++p) {
                uint seed = rt_hash(static_cast<uint>(f) * 64u + static_cast<uint>(p) + 77u);
                LampSample canon = nothing;
                canon.count = 8.0f;
                canon.point_ = std::min(static_cast<uint>(rt_random(seed) * static_cast<float>(kPoints)), kPoints - 1u);
                const float each = static_cast<float>(listed - 4u) / 4.0f;
                float u = rt_random(seed), all = 0.0f;
                for (uint k = 0u; k < (g_blind ? 8u : listed); ++k) {
                    const float inside = u + static_cast<float>(k) * 0.618034f;
                    const uint index = !g_blind || k < 4u ? k : 4u + std::min(static_cast<uint>((static_cast<float>(k - 4u) + inside - std::floor(inside)) * each), listed - 5u);
                    float3 light;
                    float4 place;
                    uint slot;
                    const float mine = lamp_shows(index, at, kUp, light, place, slot);
                    bool taken = false;
                    if (g_blind) {
                        const float w = mine * (k < 4u ? 1.0f : each);
                        all += w;
                        taken = rt_random(seed) * all < w;
                    } else {
                        taken = lamp_drawn(mine, all, u);
                    }
                    if (taken) {
                        canon = {index, canon.point_, 0.0f, canon.count, mine, light, place, slot};
                    }
                }
                drawn[canon.index] += 1.0 / (64.0 * kFrames);
                canon.weight = all / canon.shows;
                LampOther others[kLampOthers] = {};
                const LampSample& was = before[p];
                others[0] = {was.index, was.point_, was.weight, was.count, at, kUp, at, true};
                const bool blind = g_blind;
                g_blind = false;  // (what is seen stands: the fault is the draw's and the filter's)
                now[p] = lamp_share(canon, true, others, f > 0 ? 1u : 0u, at, kUp, at, kMostLightM, seed);
                g_blind = blind;
                brings[p] = now[p].light.x * now[p].weight;
                sum += brings[p];
                count += brings[p] > 0.0f ? 1.0f : 0.0f;
                if (f >= kWarm) {
                    got += static_cast<double>(brings[p]) / (64.0 * (kFrames - kWarm));
                    square_off += std::pow(static_cast<double>(brings[p]) / truth - 1.0, 2.0) / (64.0 * (kFrames - kWarm));
                }
            }
            for (int p = 0; p < 64; ++p) {
                before[p] = now[p];
                const float most = count > 1.0f ? 2.0f * (sum - brings[p]) / (count - 1.0f) : brings[p];
                before[p].weight *= g_blind && brings[p] > most ? most / brings[p] : 1.0f;
            }
        }
        least = std::min(least, got / truth);
        greatest = std::max(greatest, got / truth);
        grain = std::max(grain, std::sqrt(square_off));
        // The lamp is drawn as often as its share of the light.
        float3 light;
        float4 place;
        uint slot;
        fair = std::max(fair, std::abs(drawn[lamp] - static_cast<double>(lamp_shows(lamp, at, kUp, light, place, slot)) / truth));
    }
    const bool good = g_blind ? least < 0.6 && grain > 1.0 : least > 0.98 && greatest < 1.02 && grain < 0.02 && fair < 0.01;
    g_ok = g_ok && good;
    std::printf("a crowded tile's lamp: %.0f to %.0f %% of its light, %.1f %% off in a frame, drawn within %.2f %% of its share: %s\n", least * 100.0, greatest * 100.0, grain * 100.0,
                fair * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A thin thing before a far wall, in one group of 8 x 8 pixels: a lamp by the thing that does not reach the wall, one by the wall that does not reach
// the thing, six as strong that reach both, 365 more that lay next to nothing. Each pixel draws by what the lamps lay on ITS surface, so every
// frame has all of its light and the thing's lamp is drawn as often as its share, a seventh. The fault: one draw for the group, by the most two of
// its pixels see of a lamp. Where neither of the two is the thing's, its lamp was tried once in hundreds of frames and stood for as many
// then: sparks along every outline.
static void a_thin_thing_keeps_its_lamp() {
    constexpr uint kListed = 373u, kNear = 131u, kWallLamp = 290u, kFrames = 3000u;
    double least = 1.0, stray = 0.0;
    for (const int thin : {2, 8, 32}) {
        const auto lays = [&](int p, uint k) { return k == kNear ? (p < thin ? 1.0f : 0.0f) : k == kWallLamp ? (p < thin ? 0.0f : 1.0f) : k % 60u == 7u && k < 360u ? 1.0f : 0.0002f; };
        double truth = 0.0, square = 0.0;
        for (uint k = 0u; k < kListed; ++k) {
            truth += static_cast<double>(lays(0, k));
        }
        uint found = 0u, asked = 0u, seed = 23u;
        for (uint f = 0u; f < kFrames; ++f) {
            float chance[kListed] = {}, whole = 0.0f;
            for (uint k = 0u; k < kListed; ++k) {
                chance[k] = std::max(lays(static_cast<int>((k + f * 35u) & 63u), k), lays(static_cast<int>((k + f * 35u + 37u) & 63u), k));
                whole += chance[k];
            }
            for (int p = 0; p < thin; ++p) {
                float u = rt_random(seed), all = 0.0f, by = 1.0f;
                uint held = 0u;
                for (uint n = 0u; n < kListed; ++n) {
                    const float weighs = g_blind ? chance[n] + 0.15f * whole / static_cast<float>(kListed) : lays(p, n);
                    if (weighs > 0.0f && lamp_drawn(weighs, all, u)) {
                        held = n;
                        by = weighs;
                    }
                }
                const double got = static_cast<double>(lays(p, held) * all / by);
                square += (got / truth - 1.0) * (got / truth - 1.0);
                found += held == kNear ? 1u : 0u;
                ++asked;
            }
        }
        least = std::min(least, static_cast<double>(found) / asked);
        stray = std::max(stray, std::sqrt(square / asked));
    }
    const bool good = g_blind ? least < 0.05 && stray > 1.0 : least > 0.13 && stray < 0.001;
    g_ok = g_ok && good;
    std::printf("a thin thing's lamp: drawn in %.1f %% of the frames, %.1f %% off in one: %s\n", least * 100.0, stray * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// What a pixel takes over from a neighbour of the frame before (rt_lights_reuse.hlsli lamp_same_stuff): floors that meet without a step, twelve lamps, each
// pixel beside one of another stuff that kept its lamp by what IT shows. Handed over, a polished metal flashes by many times its light with the lamp of the
// matt paint beside it. As far apart as the test lets by, a reservoir stays near the pixel's light. The fault: all of them handed over, as they were.
static void a_neighbour_is_of_the_same_stuff() {
    constexpr uint kFrames = 60000u;
    uint seed = 311u;
    g_lamps.clear();
    for (uint k = 0u; k < 12u; ++k) {
        const float x = rt_random(seed) * 6.0f - 3.0f, z = 1.0f + rt_random(seed) * 3.0f;
        g_lamps.push_back({{x, 0.0f, z}, 0.06f, std::exp(rt_random(seed) * 2.5f)});
    }
    // Its metal and roughness, and the stuff they make: a metal shows light on its mirror, paint on its body.
    struct Made {
        float rough, metal;
    };
    const auto of = [](Made m) { return Stuff{0.02f + 0.5f * (1.0f - m.metal), 0.04f + 0.8f * m.metal, m.rough}; };
    const Made pairs[][2] = {{{0.2f, 1.0f}, {0.6f, 0.0f}}, {{0.6f, 0.0f}, {0.2f, 1.0f}}, {{0.2f, 1.0f}, {0.2f, 0.0f}}, {{0.4f, 1.0f}, {0.8f, 1.0f}}, {{0.1f, 1.0f}, {0.3f, 1.0f}},
                             {{0.2f, 1.0f}, {0.24f, 1.0f}}, {{0.4f, 1.0f}, {0.48f, 1.0f}}, {{0.3f, 1.0f}, {0.3f, 0.94f}}, {{0.5f, 0.0f}, {0.6f, 0.05f}}, {{0.7f, 0.5f}, {0.65f, 0.5f}}};
    double flash = 0.0, grain = 0.0, mean = 0.0;
    uint handed = 0u;
    for (const auto& [mine, theirs] : pairs) {
        double square = 0.0, whole = 0.0;
        const bool takes = g_blind || lamp_same_stuff(lamp_stuff(mine.rough, mine.metal), lamp_stuff(theirs.rough, theirs.metal));
        handed += takes ? 1u : 0u;
        for (uint f = 0u; f < kFrames; ++f) {
            const float3 at = {rt_random(seed) * 4.0f - 2.0f, 0.0f, 0.0f}, there = {at.x + rt_random(seed) * 0.4f - 0.2f, 0.0f, 0.0f};
            LampSample two[2];
            float all[2] = {0.0f, 0.0f};
            for (uint who = 0u; who < 2u; ++who) {
                g_stuff = of(who == 0u ? mine : theirs);
                two[who] = {0xFFFFFFFFu, 0u, 0.0f, who == 0u ? 8.0f : 20.0f, 0.0f, {}, {}, 0u};
                float u = rt_random(seed);
                for (uint k = 0u; k < 12u; ++k) {
                    float3 light;
                    float4 place;
                    uint slot;
                    const float shows = lamp_shows(k, who == 0u ? at : there, kUp, light, place, slot);
                    if (shows > 0.0f && lamp_drawn(shows, all[who], u)) {
                        two[who] = {k, 0u, 0.0f, two[who].count, shows, light, place, slot};
                    }
                }
                two[who].weight = all[who] / two[who].shows;
            }
            g_stuff = of(mine);
            g_pixel = {1.0e9f, 0.0f, 0.0f};  // (nothing is hidden here)
            const bool blind = g_blind;
            g_blind = true;
            LampOther others[kLampOthers] = {};
            others[0] = {two[1].index, 0u, two[1].weight, two[1].count, there, kUp, there, false};
            const LampSample r = lamp_share(two[0], true, others, takes ? 1u : 0u, at, kUp, at, kMostLightM, seed);
            g_blind = blind;
            const double shown = static_cast<double>(r.weight * r.shows / all[0]);
            whole += shown / kFrames;
            square += (shown - 1.0) * (shown - 1.0) / kFrames;
            flash = std::max(flash, shown);
        }
        grain = std::max(grain, std::sqrt(square));
        mean = std::max(mean, std::abs(whole - 1.0));
    }
    g_stuff = Stuff{};
    const bool good = g_blind ? flash > 10.0 && grain > 1.0 : handed == 5u && flash < 5.0 && grain < 0.3 && mean < 0.01;
    g_ok = g_ok && good;
    std::printf("a neighbour's lamp: %u of 10 stuffs handed over, %.0f %% off in a frame, %.1f times the light at the most, %.2f %% off on average: %s\n", handed, grain * 100.0, flash, mean * 100.0,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}
// A reservoir's count and stuff come back from a half float as they went in, every one of them, and none reads as no reservoir. The fault: a half's number is
// read as if it had a float's room.
static void a_reservoir_comes_back_whole() {
    uint lost = 0u;
    for (uint count = 0u; count <= kLampCountMost; ++count) {
        for (uint stuff = 0u; stuff < 256u; ++stuff) {
            const uint bits = lamp_packed(static_cast<float>(count), stuff) + (g_blind ? 1024u * 2u : 0u);
            const uint exponent = bits >> 10u & 31u;
            float back;
            uint made;
            lamp_unpacked(bits, back, made);
            // (A normal number of a half float: its exponent neither 0 nor 31, its sign plain.)
            lost += bits >> 15u != 0u || exponent == 0u || exponent == 31u || back != static_cast<float>(count) || made != stuff ? 1u : 0u;
        }
    }
    float none;
    uint of_none;
    lamp_unpacked(0u, none, of_none);
    const bool fine = lamp_stuff(0.0f, 0.0f) == 0u && lamp_stuff(1.0f, 1.0f) == 255u && lamp_same_stuff(lamp_stuff(0.30f, 1.0f), lamp_stuff(0.33f, 1.0f)) &&
                      !lamp_same_stuff(lamp_stuff(0.30f, 1.0f), lamp_stuff(0.45f, 1.0f)) && !lamp_same_stuff(lamp_stuff(0.30f, 1.0f), lamp_stuff(0.30f, 0.7f));
    const bool good = g_blind ? lost > 1000u : lost == 0u && none == 0.0f && fine;
    g_ok = g_ok && good;
    std::printf("a reservoir kept in half floats: %u of %u do not come back: %s\n", lost, (kLampCountMost + 1u) * 256u, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The walk that draws (rt_lights_reuse.hlsli lamp_drawn): out of one lamp or the 512 of a full list, alike or a thousand times apart, the strongest first,
// last or anywhere, each is drawn as often as its share of what they show, and their sum is theirs. The fault: the walk's number is not made even again
// after an answer.
static void a_walk_draws_each_by_its_share() {
    constexpr uint kDraws = 400000u;
    double worst = 0.0, summed = 0.0;
    uint seed = 97u;
    for (const uint listed : {1u, 2u, 9u, 64u, 512u}) {
        for (const uint order : {0u, 1u, 2u, 3u}) {
            std::vector<float> shows(listed);
            double truth = 0.0;
            for (uint k = 0u; k < listed; ++k) {
                const float along = (static_cast<float>(order == 1u ? listed - 1u - k : k) + 0.5f) / static_cast<float>(listed);
                shows[k] = order == 0u ? 0.37f : order == 3u ? std::pow(1000.0f, rt_random(seed)) : std::pow(1000.0f, along);
                truth += static_cast<double>(shows[k]);
            }
            std::vector<double> drawn(listed);
            for (uint d = 0u; d < kDraws; ++d) {
                const float first = lamp_first((static_cast<float>(d & 255u) + 0.5f) / 256.0f, rt_hash(d + 71u));
                float u = first, sum = 0.0f;
                uint held = 0u;
                for (uint k = 0u; k < listed; ++k) {
                    held = lamp_drawn(shows[k], sum, u) ? k : held;
                    u = g_blind ? first : u;
                    g_ok = g_ok && u >= 0.0f && u < 1.0f;
                }
                drawn[held] += 1.0 / kDraws;
                summed = std::max(summed, std::abs(static_cast<double>(sum) / truth - 1.0));
            }
            // (Eighths of the list, by their lamps together: a single one of 512 is drawn too seldom to judge.)
            for (uint part = 0u; part < std::min(listed, 8u); ++part) {
                double got = 0.0, due = 0.0;
                for (uint k = part * listed / std::min(listed, 8u); k < (part + 1u) * listed / std::min(listed, 8u); ++k) {
                    got += drawn[k];
                    due += static_cast<double>(shows[k]) / truth;
                }
                worst = std::max(worst, std::abs(got - due));
            }
        }
    }
    const bool good = g_blind ? worst > 0.1 : worst < 0.004 && summed < 1e-4;
    g_ok = g_ok && good;
    std::printf("a walk over up to 512 lamps: each part drawn within %.2f %% of its share, their sum within %.4f %%: %s\n", worst * 100.0, summed * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// Medium's four candidates (rt_lights_reuse.hlsli lamp_tried) out of up to the 512 lamps of a full list, from the blue noise's 256 numbers: each lamp is tried
// as often as any other, none twice in a pixel, all of them in the list; and what they show, each for its part, is on average what all of them do. The
// fault: the 256 numbers alone.
static void four_are_tried_for_all() {
    constexpr uint kWithin = 512u;
    double worst = 0.0, summed = 0.0;
    bool apart = true;
    uint seed = 131u;
    for (const uint reaching : {5u, 6u, 9u, 23u, 64u, 293u, 512u}) {
        std::vector<double> tried(reaching);
        std::vector<float> shows(reaching);
        double truth = 0.0, got = 0.0;
        for (float& show : shows) {
            show = std::pow(100.0f, rt_random(seed));
            truth += static_cast<double>(show);
        }
        for (uint d = 0u; d < 256u * kWithin; ++d) {
            const float drawn = (static_cast<float>(d >> 9u) + 0.5f) / 256.0f, u = g_blind ? drawn : lamp_first(drawn, ((d & 511u) << 23u) + (1u << 22u));
            uint last = 0xFFFFFFFFu;
            for (uint k = 0u; k < kLampTriesFew; ++k) {
                const uint at = lamp_tried(k, kLampTriesFew, reaching, u);
                apart = apart && at < reaching && (k == 0u || at > last);
                last = at;
                tried[std::min(at, reaching - 1u)] += static_cast<double>(reaching) / (4.0 * 256.0 * kWithin);
                got += static_cast<double>(shows[std::min(at, reaching - 1u)]) * static_cast<double>(reaching) / (4.0 * 256.0 * kWithin);
            }
        }
        for (const double often : tried) {
            worst = std::max(worst, std::abs(often - 1.0));
        }
        summed = std::max(summed, std::abs(got / truth - 1.0));
    }
    const bool good = apart && (g_blind ? worst > 0.05 : worst < 0.01 && summed < 0.002);
    g_ok = g_ok && good;
    std::printf("four lamps tried of up to 512: each as often as any other within %.2f %%, what they show within %.3f %%, none twice: %s\n", worst * 100.0, summed * 100.0,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A new cell of the radiance cache (rt_sharc_take.hlsli): up to four threads at once, a step at a time in any order, with keys that share their first slot, some their
// first half, in tables from empty to full where slots have come free before a key's own. Every thread gets a cell of its own key while one is free, all of
// one key the same, and no key has two. The fault: a slot whose second half is not written yet is passed over as another key's.
static void a_key_has_one_cell() {
    constexpr uint kOrders = 120000u;
    uint seed = 211u, twice = 0u, wrong = 0u, refused = 0u, longest = 0u;
    for (uint order = 0u; order < kOrders; ++order) {
        SharcWords& table = g_sharc_hash_rw;
        table.words.assign(2u * kSharcCells, 0u);
        const uint first = 1u + static_cast<uint>(rt_random(seed) * 15.99f), full = static_cast<uint>(rt_random(seed) * 9.99f);
        // Four keys of one run of slots: two whose first halves are the same, two others.
        const uint2 keys[4] = {{first, 7u}, {first, 9u}, {first + 16u, 7u}, {first + 32u, 5u}};
        for (uint p = 0u; p < kSharcProbes; ++p) {  // what stood there before: other keys' cells, and one of these, with free slots before it
            const uint slot = rt_sharc_slot(keys[0], p);
            if (rt_random(seed) * 8.0f < static_cast<float>(full)) {
                table.words[2u * slot] = first + 16u * (3u + p), table.words[2u * slot + 1u] = 100u + p;
            }
        }
        if (rt_random(seed) < 0.4f) {
            const uint slot = rt_sharc_slot(keys[0], static_cast<uint>(rt_random(seed) * 7.99f)), which = static_cast<uint>(rt_random(seed) * 3.99f);
            table.words[2u * slot] = keys[which].x, table.words[2u * slot + 1u] = keys[which].y;
        }
        const uint threads = 2u + static_cast<uint>(rt_random(seed) * 2.99f), kinds = 1u + static_cast<uint>(rt_random(seed) * 3.99f);
        SharcThread each[4];
        uint2 key[4];
        uint cell[4] = {};
        bool ended[4] = {}, took[4] = {};
        for (uint t = 0u; t < threads; ++t) {
            key[t] = keys[static_cast<uint>(rt_random(seed) * static_cast<float>(kinds) * 0.999f)];
            each[t].other_first = rt_random(seed) < 0.5f;
        }
        uint left = threads, turn = 0u;
        while (left != 0u) {
            // (A thread goes on for some steps, then another: one step each in turn alone would leave out a thread that stands still for long.)
            turn = rt_random(seed) < 0.4f || ended[turn] ? static_cast<uint>(rt_random(seed) * static_cast<float>(threads) * 0.999f) : turn;
            if (ended[turn]) {
                continue;
            }
            table.runs = &each[turn], table.at = 0u, table.stepped = table.stopped = false;
            took[turn] = rt_sharc_take(key[turn], cell[turn]);
            ended[turn] = !table.stopped;
            left -= ended[turn] ? 1u : 0u;
        }
        uint empty = 0u;
        for (uint p = 0u; p < kSharcProbes; ++p) {
            empty += table.words[2u * rt_sharc_slot(keys[0], p)] == 0u ? 1u : 0u;
        }
        for (uint t = 0u; t < threads; ++t) {
            uint cells = 0u;
            for (uint slot = 0u; slot < kSharcCells; ++slot) {
                cells += table.words[2u * slot] == key[t].x && table.words[2u * slot + 1u] == key[t].y ? 1u : 0u;
            }
            twice += cells > 1u ? 1u : 0u;
            wrong += took[t] ? (table.words[2u * cell[t]] != key[t].x || table.words[2u * cell[t] + 1u] != key[t].y ? 1u : 0u) : (cells != 0u || empty != 0u ? 1u : 0u);
            refused += took[t] ? 0u : 1u;
            longest = std::max(longest, static_cast<uint>(each[t].had.size()));
        }
        for (uint slot = 0u; slot < kSharcCells; ++slot) {
            wrong += (table.words[2u * slot] == 0u) != (table.words[2u * slot + 1u] == 0u) ? 1u : 0u;  // none is left half taken
        }
    }
    const bool good = longest <= 4u * kSharcProbes && (g_blind ? twice > 100u : twice == 0u && wrong == 0u && refused > 100u);
    g_ok = g_ok && good;
    std::printf("the radiance cache's table, %u orders of up to four threads, %u steps a thread at most: %u found two cells of their key, %u a wrong one, %u none in a full run: %s\n", kOrders, longest, twice, wrong,
                refused, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A lamp that shows a two thousandth of what the pixel does: drawn as seldom as that, and shown for all of it then. The fault: the draw starts at the blue
// noise's 256 numbers alone, and the lamp is drawn in no frame.
static void a_seldom_lamp_is_not_lost() {
    constexpr float kShows[3] = {0.375375f, 0.0005f, 0.624125f};
    constexpr uint kWithin = 4096u;
    double got = 0.0;
    for (uint b = 0u; b < 256u; ++b) {
        for (uint k = 0u; k < kWithin; ++k) {
            const float drawn = (static_cast<float>(b) + 0.5f) / 256.0f;
            float u = g_blind ? drawn : lamp_first(drawn, (k << 20u) + (1u << 19u)), sum = 0.0f;
            uint held = 0u;
            for (uint n = 0u; n < 3u; ++n) {
                held = lamp_drawn(kShows[n], sum, u) ? n : held;
            }
            got += held == 1u ? static_cast<double>(sum) : 0.0;
        }
    }
    got /= 256.0 * kWithin * static_cast<double>(kShows[1]);
    const bool good = g_blind ? got < 0.1 : std::abs(got - 1.0) < 0.02;
    g_ok = g_ok && good;
    std::printf("a lamp drawn once in 2000 frames: %.1f %% of its light over time: %s\n", got * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// What a draw goes by is what each lamp shows, not a guess by how near and how strong it is (rt_lights.hlsl lamp_shows). A glowing body's face: its own
// lamp, the nearest of all, lights nothing there; a beam from far off lays the most; 200 small ones lay a little. The fault: the guess. The own
// lamp is drawn nearly always and brings nothing, and the beam, a thousandth of what it lays by the guess, is a rare find.
static void a_lamp_that_brings_nothing_is_not_drawn() {
    constexpr uint kListed = 202u, kOwn = 40u, kBeam = 170u, kFrames = 20000u;
    float lays[kListed], weighs[kListed];
    double truth = 0.0, mean = 0.0, square = 0.0;
    for (uint k = 0u; k < kListed; ++k) {
        lays[k] = k == kOwn ? 0.0f : k == kBeam ? 1.0f : 0.002f;
        weighs[k] = !g_blind ? lays[k] : k == kOwn ? 5.0f : k == kBeam ? 0.001f : 0.002f;
        truth += static_cast<double>(lays[k]);
    }
    uint seed = 41u;
    for (uint f = 0u; f < kFrames; ++f) {
        float u = rt_random(seed), all = 0.0f;
        uint held = 0u;
        for (uint k = 0u; k < kListed; ++k) {
            held = weighs[k] > 0.0f && lamp_drawn(weighs[k], all, u) ? k : held;
        }
        const double got = static_cast<double>(lays[held] * all / weighs[held]);
        mean += got / truth / kFrames;
        square += (got / truth - 1.0) * (got / truth - 1.0) / kFrames;
    }
    const double stray = std::sqrt(square);
    const bool good = g_blind ? stray > 1.0 : std::abs(mean - 1.0) < 0.001 && stray < 0.001;
    g_ok = g_ok && good;
    std::printf("a body's own lamp and a beam: %.0f %% of the light, %.0f %% off in a frame: %s\n", mean * 100.0, stray * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A shadow's history (rt_sun_time.hlsl): a wall of pixels, one ray each, lit or not, the history held by the 25 rays about it.
// Where the light stays, its mean is the truth's and its noise under a frame's; where a shadow comes over or leaves, the old
// light is gone in a few frames. The fault: each pixel's own ray widens the hold, and the age knows nothing of the change.
struct Shade {
    double mean = 0.0, noise = 0.0, left = 0.0;  // still: over the truth, the rms about it; moved: of the step, eight frames on
};
static Shade shade(float chance, float after, float hasty = 1.0f) {  // hasty: each ray missed counted so many times over, a fault
    constexpr int kFace = 96, kFrames = 160, kChange = 100;
    const float kMost = kRtSunFrames;
    std::vector<float> raw(kFace * kFace), was(kFace * kFace, chance), now(kFace * kFace), age(kFace * kFace, 1.0f), run(kFace * kFace, 0.0f);
    Shade out;
    uint seed = 191u;
    int still = 0;
    for (int f = 0; f < kFrames; ++f) {
        const float truth = f < kChange ? chance : after;
        for (float& v : raw) {
            v = rt_random(seed) < truth ? 1.0f : 0.0f;
        }
        double sum = 0.0, square_off = 0.0;
        for (int y = 0; y < kFace; ++y) {
            for (int x = 0; x < kFace; ++x) {
                const size_t i = static_cast<size_t>(y * kFace + x);
                float first = 0.0f, square = 0.0f, before = 0.0f;
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        const size_t j = static_cast<size_t>((y + dy + kFace) % kFace * kFace + (x + dx + kFace) % kFace);
                        first += raw[j] / 25.0f;
                        square += raw[j] * raw[j] / 25.0f;
                        before += was[j] / 25.0f;
                    }
                }
                const float spread = std::sqrt(std::max(square - first * first, 0.0f));
                float held, moved = 0.0f;
                if (g_blind) {
                    held = std::clamp(was[i], std::min(raw[i], first - 1.25f * spread - 0.02f), std::max(raw[i], first + 1.25f * spread + 0.02f));
                } else {
                    const float room = 1.25f * std::max(spread, rt_toss_error(first, 25.0f) * 5.0f) + 0.02f;
                    moved = rt_toss_moved(before, first, 25.0f);
                    held = std::clamp(was[i], first - room, first + room);
                    held += (first - held) * std::max(0.5f * moved, rt_toss_told(spread, std::min(age[i] + 1.0f, rt_moved_frames(kMost, moved, 1.0f))));
                }
                age[i] = std::min(age[i] + 1.0f, rt_moved_frames(kMost, moved, 1.0f));
                run[i] = rt_dark_run(run[i], 25.0f * hasty, first <= 0.0f);
                now[i] = !g_blind && rt_dark_gone(run[i]) ? 0.0f : held + (raw[i] - held) / age[i];
                sum += now[i];
                square_off += (static_cast<double>(now[i]) - truth) * (static_cast<double>(now[i]) - truth);
            }
        }
        was.swap(now);
        if (f >= 40 && f < kChange) {
            out.mean += sum / (kFace * kFace);
            out.noise += std::sqrt(square_off / (kFace * kFace));
            ++still;
        }
        if (f == kChange + 7 && after != chance) {
            out.left = std::abs(sum / (kFace * kFace) - static_cast<double>(after)) / std::abs(static_cast<double>(after - chance));
        }
    }
    out.mean /= still;
    out.noise /= still;
    return out;
}
// A hard shadow's edge that goes over the wall, `step` pixels a frame: what is left of the light three pixels and more behind it, the
// mean there and the most. `told` off, the fault: a history held within the rays' error alone.
static void shadow_passes() {
    for (const bool told : {true, false}) {
        double mean = 0.0, most = 0.0;
        for (const float step : {0.4f, 1.3f, 3.0f}) {
            constexpr int kAcross = 160, kHigh = 5, kFrames = 45;
            std::vector<float> was(kAcross, 1.0f), now(kAcross), age(kAcross, 16.0f);
            const auto lit = [](float edge, int i) { return std::clamp(static_cast<float>(i) + 1.0f - edge, 0.0f, 1.0f) > 0.5f ? 1.0f : 0.0f; };
            double sum = 0.0;
            int counted = 0;
            for (int f = 0; f < kFrames; ++f) {
                const float edge = 8.0f + step * static_cast<float>(f);
                for (int i = 0; i < kAcross; ++i) {
                    float first = 0.0f, before = 0.0f;
                    for (int k = -2; k <= 2; ++k) {
                        const int at = std::clamp(i + k, 0, kAcross - 1);
                        first += lit(edge, at) / 5.0f;
                        before += was[static_cast<size_t>(at)] / 5.0f;
                    }
                    const size_t n = static_cast<size_t>(i);
                    const float spread = std::sqrt(std::max(first - first * first, 0.0f)), tosses = 5.0f * kHigh;
                    const float room = 1.25f * std::max(spread, rt_toss_error(first, tosses) * std::sqrt(tosses)) + 0.02f;
                    const float moved = rt_toss_moved(before, first, tosses);
                    const float count = std::min(age[n] + 1.0f, rt_moved_frames(16.0f, moved, 1.0f));
                    float held = std::clamp(was[n], first - room, first + room);
                    held += (first - held) * std::max(0.5f * moved, told ? rt_toss_told(spread, count) : 0.0f);
                    now[n] = held + (lit(edge, i) - held) / count;
                    age[n] = count;
                    if (f > 20 && static_cast<float>(i) > 10.0f && static_cast<float>(i) < edge - 3.5f) {
                        sum += now[n];
                        most = std::max(most, static_cast<double>(now[n]));
                        ++counted;
                    }
                }
                was = now;
            }
            mean = std::max(mean, sum / std::max(counted, 1));
        }
        const bool good = told ? mean <= 0.005 && most <= 0.03 : most > 0.06;
        g_ok = g_ok && good;
        std::printf("behind a shadow's edge as it passes%s: %.3f of the light left, %.3f at most: %s\n", told ? "" : " (the fault: the rays' error alone)", mean, most,
                    good ? "ok" : "FAIL");
    }
}

// The sun leaves a face `own_taps` of whose 25 neighbours face its way: what the history still shows of it ten frames into full shade, the worst of
// gone at once and faded over 6 to 48 frames. `told`: the run of rays that missed is kept (rt_dark_run); `ultra`: two rays where the history
// parts (rt_toss_twice). The fault: the run not kept, the history going at its own pace.
static double shade_left(int own_taps, bool told, bool ultra, int after = 10, float own_move = 0.0f) {
    double worst = 0.0;
    for (const int frames : {1, 6, 12, 24, 48}) {
        double mean = 0.0;
        uint seed = 77u;
        constexpr int kRuns = 400;
        for (int k_run = 0; k_run < kRuns; ++k_run) {
            float was = 1.0f, age = 16.0f, run = 0.0f;
            for (int f = 0; f < frames + after; ++f) {
                const float truth = std::max(1.0f - static_cast<float>(f) / static_cast<float>(frames), 0.0f), taps = static_cast<float>(own_taps);
                const bool twice = ultra && rt_toss_twice(was), asked = own_taps >= 9;
                float first = 0.0f, square = 0.0f, about = 0.0f, own = 0.0f;
                for (int k = 0; k < 25; ++k) {
                    float v = rt_random(seed) < truth ? 1.0f : 0.0f;
                    v = twice ? 0.5f * (v + (rt_random(seed) < truth ? 1.0f : 0.0f)) : v;
                    own = k == 0 ? v : own;
                    about += v;
                    first += k < own_taps ? v / taps : 0.0f;
                    square += k < own_taps ? v * v / taps : 0.0f;
                }
                const float spread = std::sqrt(std::max(square - first * first, 0.0f)), room = 1.25f * std::max(spread, rt_toss_error(first, taps) * std::sqrt(taps)) + 0.02f;
                const float rays = twice ? 2.0f : 1.0f, moved = asked ? rt_toss_moved(was, first, taps * rays) : 0.0f;
                const float count = std::min(age + 1.0f, rt_moved_frames(16.0f, std::max(moved, rt_moves_itself(own_move)), 1.0f));
                float held = std::clamp(was, first - room, first + room);
                held += (first - held) * std::max(0.5f * moved, asked ? rt_toss_told(spread, count) : 0.0f);
                run = rt_dark_run(run, 25.0f * rays, about <= 0.0f);
                was = told && rt_dark_gone(run) ? 0.0f : held + (own - held) / count;
                age = count;
            }
            mean += was / kRuns;
        }
        worst = std::max(worst, mean);
    }
    return worst;
}
static void light_gone() {
    for (const bool ultra : {true, false}) {
        for (const int own_taps : {25, 5}) {
            const double left = shade_left(own_taps, true, ultra), fault = shade_left(own_taps, false, ultra);
            const bool good = left <= 0.0005 && fault > 0.01;
            g_ok = g_ok && good;
            std::printf("light gone from a %s face, ten frames on, %s: %.4f of it left, the run of misses not kept (the fault) %.4f: %s\n", own_taps == 25 ? "wide" : "narrow",
                        ultra ? "Ultra" : "High", left, fault, good ? "ok" : "FAIL");
        }
    }
    // A body that moves by itself (a pixel a frame) is dark the frame after the sun has left it; by a still one's history (the fault) it is not.
    const double walks = std::max(shade_left(25, true, true, 2, 1.0f), shade_left(25, true, false, 2, 1.0f)), still = shade_left(25, true, true, 2);
    const bool quick = walks <= 0.0005 && still > 0.02 && rt_moves_itself(0.1f) == 0.0f && rt_moves_itself(0.5f) == 1.0f;
    g_ok = g_ok && quick;
    std::printf("light gone from a walking body, two frames on: %.4f of it left, with a still one's history (the fault) %.4f: %s\n", walks, still, quick ? "ok" : "FAIL");
    // The age and the run share one number, a half float: each comes back, at every age and run, the age to a fortieth of its whole.
    bool kept = true;
    for (int run = 0; run <= 16; ++run) {
        for (int n = 1; n <= 64; ++n) {
            const float age = static_cast<float>(n) / 64.0f, whole = rt_age_with(age, static_cast<float>(run));
            const float step = std::exp2(std::floor(std::log2(whole)) - 10.0f), half = std::floor(whole / step + 0.5f) * step;
            kept = kept && rt_age_run(half) == static_cast<float>(run) && std::abs(rt_age_of(half) - age) <= 0.025f;
        }
    }
    g_ok = g_ok && kept;
    std::printf("the age and the run of misses in one half float: %s\n", kept ? "ok" : "FAIL");
}

static void shadows() {
    double off = 0.0, noise = 0.0, left = 0.0;
    for (const float chance : {0.0f, 0.02f, 0.1f, 0.3f, 0.5f, 0.8f, 0.97f, 1.0f}) {
        const Shade s = shade(chance, chance);
        const double toss = std::sqrt(static_cast<double>(chance * (1.0f - chance)));
        off = std::max(off, std::abs(s.mean - static_cast<double>(chance)));
        noise = std::max(noise, toss > 0.0 ? s.noise / toss : s.noise);
    }
    for (const auto& [before, after] : {std::pair{0.0f, 1.0f}, std::pair{1.0f, 0.0f}, std::pair{0.5f, 1.0f}, std::pair{0.5f, 0.0f}, std::pair{1.0f, 0.3f}}) {
        left = std::max(left, shade(before, after).left);
    }
    const bool good = g_blind ? left > 0.25 : off <= 0.0125 && noise <= 0.3 && left <= 0.1;
    g_ok = g_ok && good;
    std::printf("a shadow's history: off by %.3f, %.2f of a frame's noise, %.0f %% of an old shadow eight frames on: %s\n", off, noise, left * 100.0,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
    // A thin edge of the light, seen by one ray in 100 to one in 12: the run of misses must leave it. Planted: each miss counted eight times over.
    double thin = 0.0, hasty = 0.0;
    for (const float chance : {0.01f, 0.02f, 0.03f, 0.05f, 0.08f}) {
        thin = std::max(thin, std::abs(shade(chance, chance).mean - static_cast<double>(chance)));
        hasty = std::max(hasty, std::abs(shade(chance, chance, 8.0f).mean - static_cast<double>(chance)));
    }
    const bool thin_kept = g_blind || (thin <= 0.01 && hasty > 0.01);
    g_ok = g_ok && thin_kept;
    std::printf("a still shadow's thin edge: off by %.4f; a hasty count of misses (the fault) %.4f: %s\n", thin, hasty, thin_kept ? "ok" : "FAIL");
    // One ray's miss is never a change: five lit of 25 about a pixel where one in ten is.
    const bool calm = rt_toss_moved(0.1f, 0.2f, 25.0f) == 0.0f && rt_toss_moved(0.0f, 0.04f, 25.0f) == 0.0f && rt_toss_moved(1.0f, 0.0f, 25.0f) == 1.0f &&
                      rt_moved_frames(16.0f, 1.0f, 1.0f) == 4.0f && rt_moved_frames(2.0f, 1.0f, 1.0f) == 2.0f && rt_moved_frames(64.0f, 1.0f, 4.0f) == 16.0f;
    g_ok = g_ok && calm;
    std::printf("a seldom ray is no change, a shadow gone is one: %s\n", calm ? "ok" : "FAIL");
}

// Ultra's second ray at the sun only where a pixel's history finds rays that part (rt_toss_twice): the average over time is the light
// the two always brought, whatever share of the disc is seen; and deep in light or shade one is enough. The fault: the second is
// asked where the first one met the sun, so the estimate leans on its own outcome and every penumbra goes dark.
static void second_toss() {
    double off = 0.0, spared = 0.0;
    for (const float chance : {0.0f, 0.02f, 0.2f, 0.5f, 0.8f, 0.98f, 1.0f}) {
        std::uint32_t state = 91u + static_cast<std::uint32_t>(chance * 100.0f);
        const auto lit = [&] {
            state = state * 747796405u + 2891336453u;
            const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
            return static_cast<double>(word >> 8u) / 16777216.0 < static_cast<double>(chance) ? 1.0f : 0.0f;
        };
        float held = -1.0f;
        double sum = 0.0, once = 0.0;
        constexpr int kFrames = 200000;
        for (int frame = 0; frame < kFrames; ++frame) {
            const float first = lit();
            const bool twice = g_blind ? first > 0.0f : rt_toss_twice(held);
            const float seen = twice ? 0.5f * (first + lit()) : first;
            held = held < 0.0f ? seen : held + (seen - held) / 16.0f;
            sum += static_cast<double>(seen);
            once += twice ? 0.0 : 1.0;
        }
        off = std::max(off, std::abs(sum / kFrames - static_cast<double>(chance)));
        if (chance == 0.0f || chance == 1.0f) {
            spared = chance == 0.0f ? once / kFrames : std::min(spared, once / kFrames);
        }
    }
    const bool good = g_blind ? off > 0.1 : off <= 0.005 && spared > 0.99;
    g_ok = g_ok && good;
    std::printf("a second ray where rays part: off by %.3f, spared %.0f %% deep in light and shade: %s\n", off, spared * 100.0,
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A thin shadow three pixels wide while the eye turns (rt_sun_time.hlsl): each frame the average is read between its pixels
// and held inside this frame's five. By rt_cubic it keeps its depth; the straight mix of two pixels, the fault, loses a third.
static void thin_shadow() {
    for (const bool straight : {false, true}) {
        double worst = 1.0;
        for (const float step : {0.3f, 0.5f, 0.7f}) {
            constexpr int kAcross = 96;
            std::vector<float> was, now(kAcross), ray(kAcross);
            for (int frame = 0; frame < 64; ++frame) {
                const float left = 8.0f + step * static_cast<float>(frame);
                for (int i = 0; i < kAcross; ++i) {
                    const float at = static_cast<float>(i) + 0.5f;
                    ray[static_cast<std::size_t>(i)] = at >= left && at < left + 3.0f ? 0.0f : 1.0f;
                }
                const auto of = [](const std::vector<float>& row, int i) { return row[static_cast<std::size_t>(std::clamp(i, 0, kAcross - 1))]; };
                for (int i = 0; i < kAcross; ++i) {
                    const float own = of(ray, i);
                    float& out = now[static_cast<std::size_t>(i)];
                    if (was.empty()) {
                        out = own;
                        continue;
                    }
                    const float place = static_cast<float>(i) - step, corner = std::floor(place), part = place - corner;
                    const int c = static_cast<int>(corner);
                    const float a = of(was, c), b = of(was, c + 1);
                    const float4 share = rt_cubic(part);
                    float held = a + (b - a) * part;
                    if (!straight) {
                        held = std::clamp(of(was, c - 1) * share.x + a * share.y + b * share.z + of(was, c + 2) * share.w, std::min(a, b), std::max(a, b));
                    }
                    float first = 0.0f, square = 0.0f;
                    for (int k = -2; k <= 2; ++k) {
                        first += of(ray, i + k) / 5.0f;
                        square += of(ray, i + k) * of(ray, i + k) / 5.0f;
                    }
                    const float spread = std::sqrt(std::max(square - first * first, 0.0f));
                    held = std::clamp(held, std::min(own, first - 1.25f * spread - 0.02f), std::max(own, first + 1.25f * spread + 0.02f));
                    out = held + (own - held) / 16.0f;
                }
                was = now;
            }
            worst = std::min(worst, 1.0 - static_cast<double>(*std::min_element(was.begin(), was.end())));
        }
        const bool right = (worst >= 0.85) != straight;
        g_ok = g_ok && right;
        std::printf("a thin shadow in a turn of the eye, %s: %.0f %% of its depth: %s\n", straight ? "two pixels mixed (the fault)" : "the cubic", worst * 100.0,
                    right ? "ok" : "FAIL");
    }
}

// The sun on a chrome pipe met by a ray that lights a wall (rt_shade.hlsli rt_hit_lit): over all the ways the light leaves by, as much of it as the
// highlight sends, and no way more than another. The fault: the highlight itself, which one way in a thousand takes whole.
static void a_highlight_lights_every_way() {
    const PbrSurface metal = shade_surface_of(shade_material({1.0f, 1.0f, 1.0f}, 0.14f, 1.0f, 1.5f, {0.0f, 0.0f, 0.0f}, kShadeBehindOpaque)), lit = pbr_lit_by(metal, 0.005f);
    const float3 l = {std::sin(0.7f), 0.0f, std::cos(0.7f)};
    double sums[2] = {0.0, 0.0}, most = 0.0;
    const int rings = 1200, turns = 1200;  // even steps of the cosine's own chance: a mean is what a matt wall takes
    for (int i = 0; i < rings; ++i) {
        for (int k = 0; k < turns; ++k) {
            const float r = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(rings)), a = 2.0f * kPbrPi * (static_cast<float>(k) + 0.5f) / static_cast<float>(turns);
            const float3 v = {r * std::cos(a), r * std::sin(a), std::sqrt(1.0f - r * r)};
            const PbrLook look = pbr_look(metal, v.z, 0.0f, 1.0e6f);
            const double shine = pbr_light_mirror(lit, pbr_look_lit(lit, look), v, l).x, even = pbr_mirrors(look).x * l.z / kPbrPi;
            sums[0] += shine;
            sums[1] += even;
            most = std::max(most, g_blind ? shine : even);
        }
    }
    const double count = static_cast<double>(rings) * turns, all = sums[1] / sums[0], peak = most * count / sums[g_blind ? 0 : 1];
    const bool good = g_blind ? peak > 100.0 : peak < 1.5 && std::abs(all - 1.0) < 0.1;
    g_ok = g_ok && good;
    std::printf("the sun on a chrome pipe, to the rays that light a wall: %.3f of its highlight's light, the brightest way %.1f times the mean: %s\n", all, peak, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// The sun on a chrome plate as a brushed metal's rays meet it (rt_reflect.hlsl, rt_shade.hlsli s_rt_lobe_wide): over all the ways the plate can lie the
// same light, and where the highlight stands in the middle of the lobe no ray far over the mean. The fault: the highlight as a mirror's ray sees it.
static void a_wide_lobe_sees_no_speck() {
    const PbrSurface metal = shade_surface_of(shade_material({1.0f, 1.0f, 1.0f}, 0.14f, 1.0f, 1.5f, {0.0f, 0.0f, 0.0f}, kShadeBehindOpaque));
    const float rough = 0.4f, spread = 0.005f;
    const PbrSurface sharp = pbr_lit_by(metal, spread), drawn_out = pbr_lit_by(metal, spread + 2.0f * rough * rough);
    const float3 up = {0.0f, 0.0f, 1.0f}, eye = {std::sin(0.5f), 0.0f, std::cos(0.5f)}, axis = {-eye.x, 0.0f, eye.z};
    const auto light = [&](const PbrSurface& lit, const float3& way, float ax, float ay) {  // the plate faces the lobe's axis, the sun off it by ax, ay
        const float3 side = {axis.z, 0.0f, -axis.x}, over = {0.0f, 1.0f, 0.0f};
        const float3 v = {dot(way, side), dot(way, over), dot(way, axis)}, l = normalize(float3(std::tan(ax), std::tan(ay), 1.0f));
        const PbrLook look = pbr_look(metal, v.z, 0.0f, 1.0e6f);
        return v.z <= 0.0f ? 0.0 : static_cast<double>(pbr_light_mirror(lit, pbr_look_lit(lit, look), v, l).x);
    };
    uint seed = 11u;
    double sums[2] = {0.0, 0.0}, mean = 0.0, most = 0.0;
    const int rays = 4000;
    for (int i = 0; i < rays; ++i) {
        const float3 way = rt_ggx_way(up, eye, up, rough * rough, rt_random2(seed));
        const double middle = light(g_blind ? sharp : drawn_out, way, 0.0f, 0.0f);
        mean += middle / rays;
        most = std::max(most, middle);
        for (int x = -12; x <= 12; ++x) {
            for (int y = -12; y <= 12; ++y) {
                const float ax = 0.1f * static_cast<float>(x), ay = 0.1f * static_cast<float>(y);
                sums[0] += light(sharp, way, ax, ay);
                sums[1] += light(drawn_out, way, ax, ay);
            }
        }
    }
    const double all = sums[1] / sums[0], peak = most / mean;
    const bool good = g_blind ? peak > 15.0 : peak < 8.0 && std::abs(all - 1.0) < 0.15;
    g_ok = g_ok && good;
    std::printf("the sun on a chrome plate, to a brushed metal's rays: %.3f of the light, the brightest ray %.1f times the mean: %s\n", all, peak, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A metal tube a few pixels thick under a small lamp, sliding over the pixels: its highlight is steady, its light within a tenth of the
// tube's own. `slant`: the tube's way on the screen. The fault: the lobe widened every way round, as the raster's is.
static void rim() {
    PbrSurface metal = shade_surface_of(shade_material({1.0f, 1.0f, 1.0f}, 0.14f, 1.0f, 1.5f, {0.0f, 0.0f, 0.0f}, kShadeBehindOpaque));
    double worst_sd = 0.0, worst_mean = 0.0;
    for (const float radius : {5.0f, 10.0f, 20.0f}) {
        for (const float slant : {0.0f, 0.6f}) {
            const float3 toward = {std::sin(0.7f), 0.0f, std::cos(0.7f)};  // the highlight 0.35 radians round the tube
            const auto shown = [&](float x, bool widen) {
                const auto normal = [&](float at) {
                    const float s_ = std::clamp(at / radius, -0.999f, 0.999f);
                    return float3(s_, 0.0f, std::sqrt(1.0f - s_ * s_));
                };
                const float3 n = normal(x);
                // The surface's frame, turned about its normal by an angle of its own.
                const float3 t0 = {n.z, 0.0f, -n.x}, b0 = {0.0f, 1.0f, 0.0f};
                const float3 t = t0 * std::cos(0.9f) + b0 * std::sin(0.9f), b = b0 * std::cos(0.9f) - t0 * std::sin(0.9f);
                float3 v = {t.z, b.z, n.z}, l = {dot(toward, t), dot(toward, b), dot(toward, n)};
                PbrSurface lit = pbr_lit_by(metal, 0.005f);
                if (widen) {
                    const float3 across = normal(x + std::cos(slant)) - n, down = normal(x + std::sin(slant)) - n;
                    const PbrTurn turn = pbr_turn({dot(across, t), dot(across, b)}, {dot(down, t), dot(down, b)});
                    v = pbr_turned(v, turn);
                    l = pbr_turned(l, turn);
                    const float round_ = 0.5f * (turn.by.x + turn.by.y);
                    lit = g_blind ? pbr_lit_by(metal, 0.005f + 2.0f * round_ * kPbrTurnShare) : pbr_lit_on(metal, 0.005f, turn.by);
                }
                const PbrLook look = pbr_look(metal, v.z, 0.0f, 1.0e6f);
                return static_cast<double>(pbr_light_mirror(lit, pbr_look_lit(lit, look), v, l).x);
            };
            double fine = 0.0;
            const int steps = 40000, half_ = static_cast<int>(radius * 0.8f);
            for (int k = 0; k < steps; ++k) {
                fine += shown(-static_cast<float>(half_) + 2.0f * static_cast<float>(half_) * (static_cast<float>(k) + 0.5f) / steps, false) * 2.0 * half_ / steps;
            }
            double first = 0.0, square = 0.0;
            for (int k = 0; k < 64; ++k) {
                double sum = 0.0;
                for (int x = -half_; x < half_; ++x) {
                    sum += shown(static_cast<float>(x) + static_cast<float>(k) / 64.0f, true);
                }
                first += sum / fine / 64.0;
                square += sum / fine * sum / fine / 64.0;
            }
            worst_mean = std::max(worst_mean, std::abs(first - 1.0));
            worst_sd = std::max(worst_sd, std::sqrt(std::max(square - first * first, 0.0)));
        }
    }
    const bool good = g_blind ? worst_mean > 0.2 : worst_mean < 0.1 && worst_sd < 0.12;
    g_ok = g_ok && good;
    std::printf("a thin tube's highlight: light off by %.1f %%, swing %.1f %%: %s\n", worst_mean * 100.0, worst_sd * 100.0, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

// ---- Where a mirror image stood in the frame before (rt_image_distance, rt_mirrored), against the optics of a ball worked out whole:
// the point of the ball where the eye sees a thing is searched for, before and after the eye moves, and before and after the ball does.
static float3 ball_shows(float3 eye, float3 centre, float radius, float3 thing) {
    // The point of the ball in the plane of the eye, its centre and the thing where the two make equal angles.
    const float3 a = normalize(eye - centre), b = normalize(thing - centre);
    float low = 0.0f, high = 1.0f;
    float3 n = a;
    for (int i = 0; i < 60; ++i) {
        const float t = 0.5f * (low + high);
        n = normalize(a * (1.0f - t) + b * t);
        const float3 at = centre + n * radius;
        (dot(n, normalize(eye - at)) > dot(n, normalize(thing - at)) ? low : high) = t;
    }
    return centre + n * radius;
}
static float pixels_apart(float3 eye, float3 p, float3 q) {  // at 0.0006 a pixel
    return std::acos(std::min(dot(normalize(p - eye), normalize(q - eye)), 1.0f)) / 0.0006f;
}
// Where a ray from `eye` meets a cylinder of `radius` along x through the origin to see `thing`: the shortest way by it (Fermat's).
static float3 cylinder_shows(float3 eye, float radius, float3 thing) {
    const auto way = [&](float x, float a) {
        const float3 at = {x, radius * std::cos(a), radius * std::sin(a)};
        return std::sqrt(dot(at - eye, at - eye)) + std::sqrt(dot(thing - at, thing - at));
    };
    float best = 1e30f, bx = 0.0f, ba = 0.0f;
    for (float x = -300.0f; x <= 300.0f; x += 4.0f) {
        for (float a = 0.0f; a < 6.2832f; a += 0.02f) {
            if (way(x, a) < best) {
                best = way(x, a), bx = x, ba = a;
            }
        }
    }
    for (float step = 2.0f, turn = 0.01f; step > 1e-4f; step *= 0.5f, turn *= 0.5f) {
        for (int k = 0; k < 8; ++k) {
            const float x0 = bx, a0 = ba;
            for (const float dx : {-step, 0.0f, step}) {
                for (const float da : {-turn, 0.0f, turn}) {
                    if (way(x0 + dx, a0 + da) < best) {
                        best = way(x0 + dx, a0 + da), bx = x0 + dx, ba = a0 + da;
                    }
                }
            }
        }
    }
    return float3{bx, radius * std::cos(ba), radius * std::sin(ba)};
}
static void mirrors() {
    const float radius = 100.0f;
    const float3 centre = {0.0f, 0.0f, 0.0f}, eye = {0.0f, -600.0f, 0.0f}, thing = {220.0f, -500.0f, 60.0f};
    const float3 on = ball_shows(eye, centre, radius, thing), n = normalize(on - centre), view = normalize(on - eye);
    const float away = std::sqrt(dot(thing - on, thing - on));
    // Its bulge as the filter reads it, from two points of it either side.
    const float3 side = normalize(float3{n.y, -n.x, 0.0f}) * 2.0f;
    const float3 p = normalize(on - side) * radius, q = normalize(on + side) * radius;
    const float curve = rt_bulge(q - p, normalize(q) - normalize(p));
    // The eye stood 6 units to one side.
    const float3 eye_was = {-6.0f, -600.0f, 0.0f};
    const float3 truth = ball_shows(eye_was, centre, radius, thing);
    const float near = pixels_apart(eye_was, truth, on + view * rt_image_distance(away, curve));
    const float plane = pixels_apart(eye_was, truth, on + view * away);
    // The ball stood 6 units to one side, the eye still.
    const float3 centre_was = {-6.0f, 0.0f, 0.0f};
    const float3 truth_ball = ball_shows(eye, centre_was, radius, thing), on_was = on + centre_was;
    const float3 met = on + reflect(view, n) * away;
    const float mirrored = pixels_apart(eye, truth_ball, rt_mirrored(met, on_was, n, curve));
    const float stood = pixels_apart(eye, truth_ball, on + view * away);  // as if it stood with the world, and flat
    // A flat mirror that slides, and one that turns: whole, by the same two.
    const float3 flat_n = {0.0f, -1.0f, 0.0f}, flat_at = {30.0f, 0.0f, 0.0f};
    const float3 to = normalize(flat_at - eye), hit = flat_at + reflect(to, flat_n) * 400.0f;
    const float turn = 0.05f;
    const float3 turned = {std::sin(turn), -std::cos(turn), 0.0f};
    const float3 image = rt_mirrored(hit, flat_at, turned, 0.0f);
    const float3 back = hit - turned * (2.0f * dot(hit - flat_at, turned));
    const bool flat = pixels_apart(eye, image, back) < 0.01f && pixels_apart(eye, rt_mirrored(hit, flat_at, flat_n, 0.0f), flat_at + to * 400.0f) < 0.5f;
    const bool still = rt_bulge({4.0f, 0.0f, 0.0f}, {0.002f, 0.0f, 0.0f}) == 0.0f && rt_bulge({4.0f, 0.0f, 0.0f}, {-0.1f, 0.0f, 0.0f}) == 0.0f;
    std::printf("a ball's image when the eye moves: off by %.1f pixels, as a plane's %.1f; when the ball moves: %.1f, as standing still %.1f\n", near, plane,
                mirrored, stood);
    // A ring's face: round across, flat along. The eye walks 6 units along it: its image slides as a plane's (rt_bulge_of, the flatter
    // way); by the mean of its two ways, the planted fault, it was looked for where the surface stood.
    const float3 seen = {80.0f, -500.0f, 60.0f};
    const float3 on_ring = cylinder_shows(eye, radius, seen), ring_view = normalize(on_ring - eye);
    const float ring_away = std::sqrt(dot(seen - on_ring, seen - on_ring));
    const float3 ring_truth = cylinder_shows({6.0f, -600.0f, 0.0f}, radius, seen);
    const float by_flatter = pixels_apart({6.0f, -600.0f, 0.0f}, ring_truth, on_ring + ring_view * rt_image_distance(ring_away, rt_bulge_of(1.0f / radius, 0.0f)));
    const float by_mean = pixels_apart({6.0f, -600.0f, 0.0f}, ring_truth, on_ring + ring_view * rt_image_distance(ring_away, 0.5f / radius));
    std::printf("a ring's image when the eye walks along it: off by %.1f pixels by its flatter way, %.1f by the mean of its two\n", by_flatter, by_mean);
    const bool ring = by_flatter < 2.0f && by_mean > 2.0f * by_flatter && rt_bulge_of(curve, curve) == curve;
    const bool ok = near < 2.0f && plane > 4.0f * near && mirrored < 3.0f && stood > 3.0f * mirrored && flat && still && std::abs(curve * radius - 1.0f) < 0.01f && ring;
    std::printf("the mirror image is looked for where it stood: %s\n", ok ? "ok" : "FAILED");
    g_ok = g_ok && ok;
}

// ---- The same for a surface of any bend (rt_image_steps): a ring's hollow inner wall, its round outside, a ball. The truth is searched for by the law of
// reflection itself, from where the eye stood before. As a flat mirror's, what the hollow was read by (rt_bulge is none there), it was tens of pixels off.
static void bent_mirrors() {
    struct Case { const char* name; float radius; bool ring, hollow; float3 eye, was, to; float far_; };
    const Case cases[] = {
        {"a ring's hollow wall, the eye going along it", 300.0f, true, true, {0.0f, -600.0f, 350.0f}, {5.0f, -600.0f, 350.0f}, {60.0f, 290.0f, 0.0f}, 500.0f},
        {"the same wall, a thing near it", 300.0f, true, true, {0.0f, -600.0f, 350.0f}, {5.0f, -600.0f, 350.0f}, {60.0f, 290.0f, 0.0f}, 60.0f},
        {"the same wall, the eye going toward it", 300.0f, true, true, {0.0f, -600.0f, 350.0f}, {0.0f, -606.0f, 353.0f}, {200.0f, 220.0f, 0.0f}, 700.0f},
        {"a ring's round outside", 100.0f, true, false, {0.0f, -600.0f, 200.0f}, {5.0f, -600.0f, 200.0f}, {40.0f, -90.0f, 10.0f}, 400.0f},
        {"a ball", 100.0f, false, false, {0.0f, -600.0f, 200.0f}, {5.0f, -600.0f, 200.0f}, {40.0f, -80.0f, 40.0f}, 400.0f},
    };
    bool ok = true;
    for (const Case& c : cases) {
        const float side = c.hollow ? -1.0f : 1.0f;
        const auto out = [&](float3 p) { return normalize(c.ring ? float3{p.x, p.y, 0.0f} : p); };
        const auto onto = [&](float3 p) { return out(p) * c.radius + (c.ring ? float3{0.0f, 0.0f, p.z} : float3{0.0f, 0.0f, 0.0f}); };
        const float3 on = onto(c.to), n = out(on) * side, look = normalize(on - c.eye), seen = on + reflect(look, n) * c.far_;
        // A pixel's steps along the surface, and how its normal turns over them.
        const float3 u = normalize(cross(look, float3{0.0f, 0.0f, 1.0f})), v = cross(look, u);
        const float pixel = 0.0006f * std::sqrt(dot(on - c.eye, on - c.eye));
        const auto step = [&](float3 w) { return (w - look * (dot(w, n) / dot(look, n))) * pixel; };
        const auto turn = [&](float3 w) { return (w - (c.ring ? float3{0.0f, 0.0f, w.z} : float3{0.0f, 0.0f, 0.0f})) * (side / c.radius); };
        const float3 a = step(u), b = step(v), none = {0.0f, 0.0f, 0.0f};
        const float2 flat = rt_image_steps(on - c.was, n, a, b, none, none, seen - c.was, {0.0f, 0.0f}, 0.0f), bent = rt_image_steps(on - c.was, n, a, b, turn(a), turn(b), seen - c.was, flat, 0.0f);
        // Where the ray that is mirrored at a place of the surface passes the thing, seen from where the eye was: Newton's steps along the surface.
        float3 truth = on;
        const auto miss = [&](float3 p) {
            const float3 way = reflect(normalize(p - c.was), out(p) * side), to = seen - p;
            return to - way * dot(to, way);
        };
        for (int i = 0; i < 40; ++i) {
            const float3 m = miss(truth), da = (miss(onto(truth + a)) - m), db = (miss(onto(truth + b)) - m);
            const float aa = dot(da, da), ab = dot(da, db), bb = dot(db, db), am = dot(da, m), bm = dot(db, m), det = aa * bb - ab * ab;
            truth = onto(truth - a * ((am * bb - bm * ab) / det) - b * ((bm * aa - am * ab) / det));
        }
        const auto apart = [&](float3 p, float3 q) {  // pixels, by the chord: an arc cosine says no less than half a pixel
            const float3 d = normalize(p - c.was) - normalize(q - c.was);
            return std::sqrt(dot(d, d)) / 0.0006f;
        };
        const float left = std::sqrt(dot(miss(truth), miss(truth))), slid = apart(on, truth);
        const float by_bend = apart(truth, on + a * bent.x + b * bent.y), as_flat = apart(truth, on + a * flat.x + b * flat.y);
        const bool good = left < 0.05f && by_bend < 0.12f * as_flat + 0.05f;
        std::printf("%s: its picture slid %.1f pixels; looked for %.2f off by its bend, %.1f as a flat mirror's: %s\n", c.name, slid, by_bend, as_flat, good ? "ok" : "FAILED");
        ok = ok && good;
    }
    g_ok = g_ok && ok;
}

// About a hollow's focus the steps' solve has no answer: how far apart the pixels look for one image, of things from three quarters to five quarters of the
// focus's way (hundreds of pixels: grains of a lamp strewn over a ring). A third of that way off it the lobe's say must not be felt.
static void a_hollow_at_its_focus() {
    const float3 eye = {0.0f, 0.0f, 600.0f}, was = {5.0f, 0.0f, 600.0f}, n = {0.0f, 0.0f, 1.0f}, a = {0.36f, 0.0f, 0.0f}, b = {0.0f, 0.36f, 0.0f}, none = {0.0f, 0.0f, 0.0f};
    const float radius = 300.0f;  // its focus 200 off for an eye 600 away: 1 / 600 + 1 / i = 2 / 300
    const auto steps = [&](float way, float rough) {
        const float3 seen = reflect(normalize(eye * -1.0f), n) * way;
        const float2 flat = rt_image_steps(was * -1.0f, n, a, b, none, none, seen - was, {0.0f, 0.0f}, 0.0f);
        return rt_image_steps(was * -1.0f, n, a, b, a * (-1.0f / radius), b * (-1.0f / radius), seen - was, flat, g_blind ? 0.0f : rt_lobe_tells(rough, way, kRtSlowFrames)).x - flat.x;
    };
    float least = 1e9f, most = -1e9f;
    for (int k = 0; k <= 20; ++k) {
        const float x = steps(150.0f + 5.0f * static_cast<float>(k), 0.25f);
        least = min(least, x);
        most = max(most, x);
    }
    const float off = std::abs(steps(130.0f, 0.25f) - steps(130.0f, 0.0f));
    const bool good = g_blind ? most - least > 300.0f : most - least < 70.0f && off < 0.2f;
    g_ok = g_ok && good;
    std::printf("a hollow about its focus: neighbours look %.1f pixels apart for one image, and %.2f off away from it: %s\n", static_cast<double>(most - least), static_cast<double>(off),
                good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// A ray against a box (rt_box.hlsli), beside the same asked of points along the ray: one with a point in the box is never turned away, wherever it
// starts and however it runs, straight along an axis too; one well clear of it is; the box of everything is met by all, a point far off by none.
// Planted: a box asked for the ray's whole line, not its stretch.
static void a_ray_by_a_box() {
    std::mt19937 dice(977u);
    const auto part = [&dice] { return static_cast<float>(dice() >> 8u) * 0x1p-24f; };
    uint lost = 0u, spared = 0u, met = 0u, kept = 0u;
    bool all = true, none = true;
    for (uint n = 0u; n < 60000u; ++n) {
        const float3 low{-900.0f * part(), -60.0f * part(), -900.0f * part()}, high{900.0f * part(), 60.0f * part(), 900.0f * part()};
        const float3 from{3000.0f * part() - 1500.0f, 1200.0f * part() - 600.0f, 3000.0f * part() - 1500.0f};
        float3 dir{part() - 0.5f, part() - 0.5f, part() - 0.5f};
        if (n % 5u == 0u) {
            dir = n % 3u == 0u ? float3{0.0f, part() - 0.5f, 0.0f} : float3{part() - 0.5f, 0.0f, 0.0f};
        }
        const float size = std::sqrt(dot(dir, dir));
        if (size < 1e-3f) {
            continue;
        }
        dir = dir * (1.0f / size);
        const float from_t = 200.0f * part(), to_t = from_t + 2500.0f * part();
        bool inside = false;
        for (uint k = 0u; k <= 400u; ++k) {
            const float3 at = from + dir * (from_t + (to_t - from_t) * static_cast<float>(k) / 400.0f);
            inside = inside || (at.x >= low.x && at.x <= high.x && at.y >= low.y && at.y <= high.y && at.z >= low.z && at.z <= high.z);
        }
        const bool asked = g_blind ? rt_box_met(from, dir, -1.0e6f, 1.0e6f, low, high) : rt_box_met(from, dir, from_t, to_t, low, high);
        lost += inside && !asked ? 1u : 0u;
        met += inside ? 1u : 0u;
        spared += asked ? 0u : 1u;
        kept += asked && !inside ? 1u : 0u;  // (a ray that cuts a corner between two of the points is one of these)
        all = all && rt_box_met(from, dir, from_t, to_t, float3{-1.0e12f, -1.0e12f, -1.0e12f}, float3{1.0e12f, 1.0e12f, 1.0e12f});
        none = none && !rt_box_met(from, dir, from_t, to_t, float3{1.0e12f, 1.0e12f, 1.0e12f}, float3{1.0e12f, 1.0e12f, 1.0e12f});
    }
    const bool good = lost == 0u && met > 1000u && spared > 20000u && all && none && kept * 50u < met;
    g_ok = g_ok && (g_blind ? !good : good);
    std::printf("a ray by a box: %u come through it, %u lost, %u turned away, %u kept for nothing: %s\n", met, lost, spared, kept,
                good ? (g_blind ? "FAIL" : "ok") : (g_blind ? "refused" : "FAIL"));
}

// Many lamps by the rays of the strongest two (rt_strong.hlsli), over a row of points past which lamps of many strengths stand, some behind
// walls: one or two lamps are exactly themselves; any number stays within what they lay whole, is that where nothing stands between and nothing
// where all are hidden; the order they are listed in changes nothing; and along the row the light never jumps where two lamps change places in
// strength, whatever hides them. Planted: a lamp's own ray counting whole, however near the next one is to it.
struct OneOfMany {
    float x, away, light;
    bool hidden;
};
static float3 by_the_strongest(const std::vector<OneOfMany>& lamps, float at, bool backward = false) {
    RtStrong s = rt_strong_none();
    const uint count = static_cast<uint>(lamps.size());
    const auto lays = [&](uint k) {
        const OneOfMany& l = lamps[k];
        const float d = l.light / ((l.x - at) * (l.x - at) + l.away * l.away);
        return float3{d, 0.7f * d, 0.4f * d};
    };
    const auto lum = [](float3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; };
    for (uint n = 0u; n < count; ++n) {
        const uint k = backward ? count - 1u - n : n;
        rt_strong_see(s, k, lays(k), lum(lays(k)));
    }
    if (g_blind) {
        s.third_lum = 0.0f;
    }
    for (uint turn = 0u; turn < kStrongRays; ++turn) {
        uint k = 0u;
        if (rt_strong_asks(s, turn, k)) {
            const float3 light = lays(k), through = lamps[k].hidden ? float3{0.0f, 0.0f, 0.0f} : float3{1.0f, 1.0f, 1.0f};
            rt_strong_took(s, light, lum(light), through, lum(light * through));
        }
    }
    return rt_strong_light(s);
}
static void lamps_by_the_strongest() {
    std::mt19937 dice(4242u);
    const auto part = [&dice] { return static_cast<float>(dice() >> 8u) * 0x1p-24f; };
    float worst_two = 0.0f, worst_open = 0.0f, worst_order = 0.0f, most_over = 0.0f, dark = 0.0f;
    uint steps = 0u, jumps = 0u;  // along the row, and those the light changes by a twentieth or more in
    bool sound = by_the_strongest({}, 0.0f).x == 0.0f && by_the_strongest({{0.0f, 1.0f, 0.0f, false}}, 0.0f).x == 0.0f;
    for (uint scene = 0u; scene < 400u; ++scene) {
        const uint count = 1u + scene % 13u;
        std::vector<OneOfMany> lamps(count), open_, shut;
        for (OneOfMany& l : lamps) {
            l = {40.0f * part() - 20.0f, 1.0f + 6.0f * part(), 0.2f + 20.0f * part() * part(), part() < 0.4f};
        }
        // Lamps in twos and threes as strong as one another: a street's.
        if (scene % 3u == 0u) {
            for (uint k = 1u; k < count; ++k) {
                lamps[k].light = lamps[0].light;
                lamps[k].away = lamps[0].away;
            }
        }
        open_ = shut = lamps;
        for (uint k = 0u; k < count; ++k) {
            open_[k].hidden = false;
            shut[k].hidden = true;
        }
        float before = 0.0f;
        const float step_ = 0.002f;
        for (uint i = 0u; i < 2000u; ++i) {
            const float at = step_ * static_cast<float>(i) - 2.0f;
            const float got = by_the_strongest(lamps, at).x;
            float whole = 0.0f, seen = 0.0f;
            for (const OneOfMany& l : lamps) {
                const float d = l.light / ((l.x - at) * (l.x - at) + l.away * l.away);
                whole += d;
                seen += l.hidden ? 0.0f : d;
            }
            sound &= std::isfinite(got) && got >= 0.0f;
            most_over = std::max(most_over, got / whole - 1.0f);
            worst_open = std::max(worst_open, std::abs(by_the_strongest(open_, at).x / whole - 1.0f));
            dark = std::max(dark, by_the_strongest(shut, at).x);
            worst_order = std::max(worst_order, std::abs(by_the_strongest(lamps, at, true).x - got) / whole);
            if (count <= 2u) {
                worst_two = std::max(worst_two, std::abs(got - seen) / whole);
            }
            if (i != 0u) {
                ++steps;
                jumps += std::abs(got - before) / whole > 0.05f ? 1u : 0u;
            }
            before = got;
        }
    }
    const bool good = g_blind ? jumps * 10000u > steps
                              : sound && worst_two < 1e-5f && worst_open < 1e-4f && dark == 0.0f && most_over < 1e-4f && worst_order < 1e-3f && jumps * 40000u < steps;
    g_ok = g_ok && good;
    std::printf("the strongest two of many lamps: one or two off by %.6f, all open by %.6f, all hidden %.6f, over the whole by %.6f, the order %.6f, of %u steps along the row %u jump: %s\n",
                static_cast<double>(worst_two), static_cast<double>(worst_open), static_cast<double>(dark), static_cast<double>(most_over), static_cast<double>(worst_order),
                steps, jumps, good ? (g_blind ? "refused" : "ok") : "FAIL");
}

// What one pass's ray met is what the next one lights (rt_hit_record.hlsli): each word comes back, the place on a great triangle within a hair of a texel.
// Planted: the weights in the sixteen bits a word has for each.
static bool a_hit_comes_back(uint bits_for_a_weight) {
    std::mt19937 random(7u);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const float steps = static_cast<float>((1u << bits_for_a_weight) - 1u);
    float worst = 0.0f;
    for (uint n = 0u; n < 20000u; ++n) {
        RtRayHit h = rt_ray_none(n % 5u);
        h.item = n < 2u ? n * 0x1FFFFFu : random() & 0x1FFFFFu;
        h.triangle_ = (random() & 0x0FFFFFFFu) | (n % 3u == 0u ? 0x80000000u : 0u);
        const float u = n < 4u ? static_cast<float>(n & 1u) : unit(random), v = n < 4u ? 1.0f - u : unit(random) * (1.0f - u);
        h.where_ = float2(std::round(u * steps) / steps, std::round(v * steps) / steps);
        h.far_ = unit(random) * 4000000.0f;
        const RtRayHit back = rt_hit_unpack(rt_hit_pack(h));
        if (back.kind != h.kind || back.item != h.item || back.triangle_ != h.triangle_ || back.far_ != h.far_) {
            return false;
        }
        worst = std::max(worst, std::max(std::abs(back.where_.x - u), std::abs(back.where_.y - v)));
    }
    const uint4 nothing = rt_hit_pack(rt_ray_none(kRayNone));
    return worst * 100000.0f < 0.05f && (nothing.x | nothing.y | nothing.z | nothing.w) == 0u;  // a kilometre's edge: a twentieth of a unit
}

// The order the hits are lit in (rt_hit_order.hlsl, its steps one after another here): every thread of the shading pass has one ray and every ray one
// thread, in whole squares and in the narrow ones at the picture's edge, and like stands by like. Planted: an edge square laid out as a whole one.
static bool an_order_holds_each_ray_once(uint groups_x, uint groups_y, bool whole) {
    const uint2 grid(groups_x * 8u, groups_y * 8u);
    std::mt19937 random(groups_x * 31u + groups_y);
    std::vector<uint> rays(grid.x * grid.y, 0u), kept(grid.x * grid.y, ~0u), buckets(grid.x * grid.y);
    for (uint& b : buckets) {
        const uint kind = random() % 5u;
        b = order_bucket(kind, random() % 4u, random() & 0x1FFFFFu);
        if (b >= kOrderBuckets || (kind != kRayThing) != (b >= 4u * kHitObjects)) {
            return false;
        }
    }
    const auto at = [&](uint2 p) { return p.y * grid.x + p.x; };
    for (uint cy = 0u; cy < grid.y; cy += kOrderSide) {
        for (uint cx = 0u; cx < grid.x; cx += kOrderSide) {
            const uint2 size = order_size(uint2(cx, cy), grid);
            const uint across = whole ? kOrderSide / 8u : size.x / 8u, count = size.x * size.y;
            std::vector<uint> next(kOrderBuckets + 1u, 0u);
            const auto placed = [&](uint k) { const uint2 p = order_thread(k, across); return uint2(cx + p.x, cy + p.y); };
            for (uint k = 0u; k < count; ++k) {
                if (placed(k).x >= grid.x || placed(k).y >= grid.y) {
                    return false;
                }
                ++next[buckets[at(placed(k))] + 1u];
            }
            for (uint b = 0u; b < kOrderBuckets; ++b) {
                next[b + 1u] += next[b];
            }
            for (uint k = 0u; k < count; ++k) {
                kept[at(placed(next[buckets[at(placed(k))]]++))] = order_pack(order_thread(k, across));
            }
            for (uint k = 0u, last = 0u; k < count; ++k) {
                const uint2 ray = order_ray(placed(k), kept[at(placed(k))]);
                if (ray.x >= grid.x || ray.y >= grid.y || buckets[at(ray)] < last) {
                    return false;
                }
                last = buckets[at(ray)];
                ++rays[at(ray)];
            }
        }
    }
    return std::all_of(rays.begin(), rays.end(), [](uint n) { return n == 1u; });
}
static void hits_lit_apart() {
    const bool comes = a_hit_comes_back(21u) && !a_hit_comes_back(16u);
    bool once = !an_order_holds_each_ray_once(5u, 9u, true);
    for (uint x = 1u; x <= 9u; ++x) {
        for (uint y = 1u; y <= 9u; ++y) {
            once = once && an_order_holds_each_ray_once(x, y, false);
        }
    }
    std::printf("a ray's hit as the next pass reads it: %s; the order its light is worked out in: %s\n", comes ? "whole" : "BROKEN", once ? "each ray once" : "BROKEN");
    g_ok = g_ok && comes && once;
}

}  // namespace galaxy::pbr

int main() {
    using namespace galaxy::pbr;
    hits_lit_apart();
    for (const bool fault : {false, true}) {
        g_blind = fault;
        if (fault) {
            std::printf("planted: the neighbours see what the pixel sees\n");
        }
        over_time();
        numbers_in_words();
        a_memory_in_a_word_reaches_its_light();
        a_left_group_holds_nothing();
        spikes();
        mirrors();
        bent_mirrors();
        a_hollow_at_its_focus();
        blur_over_space();
        polished_metal_has_neighbours();
        a_mark_is_as_strong_as_the_change();
        waves_leave_no_trail();
        noise_of_held_samples();
        a_bevel_is_a_wide_lobe();
        a_disc_lies_along_a_bend();
        a_kept_sample_moves_on();
        a_slope_is_no_grain();
        asked_and_sure();
        a_light_that_changes();
        a_count_goes_with_its_sample();
        colours_shown();
        a_place_is_one();
        colours_are_noise();
        lamps_shown();
        a_crowded_tile_keeps_its_lamp();
        a_thin_thing_keeps_its_lamp();
        a_lamp_that_brings_nothing_is_not_drawn();
        a_walk_draws_each_by_its_share();
        four_are_tried_for_all();
        a_key_has_one_cell();
        a_neighbour_is_of_the_same_stuff();
        a_reservoir_comes_back_whole();
        a_seldom_lamp_is_not_lost();
        a_memory_lasts_as_long_at_any_rate();
        a_quiet_light_is_shown_as_it_comes();
        a_light_that_changes_is_told_without_a_ray();
        a_pixel_alone_keeps_its_memory();
        an_uncovered_patch_stays_smooth();
        a_young_pixel_is_filled_with_its_own_light();
    a_corner_has_the_taps_of_the_middle();
        a_lone_ray_is_shared();
        a_lone_ray_is_shown_by_no_neighbour();
        a_lone_ray_leaves_no_patch();
        a_steady_light_in_a_mirror_stays();
    a_held_rays_light_stays();
        another_things_image();
        a_shadow_is_blurred_by_its_penumbra();
        shadow_passes();
        light_gone();
        shadows();
        second_toss();
        lamps_by_the_strongest();
        a_ray_by_a_box();
        thin_shadow();
        rim();
        a_highlight_lights_every_way();
        a_wide_lobe_sees_no_speck();
        the_sky_through_a_hole(20000);
        a_far_light_keeps_its_way();
        straddled();
        lamps(1, 20000);
        lamps(8, 20000);
        room(fault ? 20000 : 200000);  // the strip is seldom met: many frames for a fair mean
    }
    std::printf(g_ok ? "PASS\n" : "FAILED\n");
    return g_ok ? 0 : 1;
}
