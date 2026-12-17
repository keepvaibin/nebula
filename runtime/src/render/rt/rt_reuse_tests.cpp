// SPDX-License-Identifier: GPL-3.0-only
// What the tracer keeps from frame to frame adds no light and takes none. Its lamps and its bounce light are estimates shared
// between pixels and frames; shared wrongly they look smooth and are the wrong brightness, which no picture says. Here the
// shaders' own text (rt_lights_reuse.hlsli, rt_indirect_reuse.hlsli) runs a row of pixels for many frames in two small scenes
// whose light is worked out whole beside it:
//   lamps past a plate: both sides of its shadow's edge, the penumbra between, with one lamp and with eight;
//   a room with a wall across it and a bright strip in its ceiling: both sides of the wall, up to its foot.
// Fixed random numbers: the same on every machine. Each scene is run again with the neighbours taken to see what the pixel sees
// (no shadow asked of them), as it once was, and must be refused.
#include <algorithm>
#include <cmath>
#include <cstdio>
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

float lamp_shows(uint index, float3 at, float3 n, float3& light, float4& place, uint& slot) {
    const Lamp& l = g_lamps[index];
    const float3 to = l.at - at;
    const float far2 = dot(to, to);
    const float lays = l.light * l.radius * l.radius / far2 * saturate(dot(n, to) / std::sqrt(far2));
    light = {lays, lays, lays};
    place = {l.at.x, l.at.y, l.at.z, l.radius};
    slot = index;
    return lays;
}
static bool lamp_clear(float3 from, float4 place, uint point_) {
    const float x = place.x + (2.0f * (static_cast<float>(point_) + 0.5f) / static_cast<float>(kPoints) - 1.0f) * place.w;
    const float cross = from.x + (x - from.x) * (kPlateHigh / place.z);
    return cross > kPlateEnd || cross < -20.0f;
}
bool lamp_reaches(float3 from, float4 place, uint, uint point_) { return (g_blind && elsewhere(from)) || lamp_clear(from, place, point_); }

// ---- The room: floor z 0, ceiling z 2, a wall at x 0 from the floor to kWall.
constexpr float kRoomHigh = 2.0f, kWall = 0.5f;
static bool room_sees(float3 at, float3 sample) {
    if (sample.z < kRoomHigh - 1e-3f) {
        return true;  // on the wall, which each side has its own face of (its normal tells them apart below)
    }
    if (at.x * sample.x >= 0.0f) {
        return true;
    }
    return sample.z * at.x / (at.x - sample.x) >= kWall;
}
bool gi_sees(float3 at, float3 n, float3 sample) {
    if (g_blind && elsewhere(at)) {
        return true;
    }
    if (dot(n, sample - at) <= 0.0f) {
        return false;
    }
    // A sample on the wall lies a hair off its face, on the side it was seen from.
    return sample.z < kRoomHigh - 1e-3f ? sample.x * at.x > 0.0f : room_sees(at, sample);
}

#include "../../../shaders/rt/rt_indirect_reuse.hlsli"
#include "../../../shaders/rt/rt_lights_reuse.hlsli"

static const float3 kUp = {0.0f, 0.0f, 1.0f};
static bool g_ok = true;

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
            const GiReservoir fresh = meets(at.x, rt_cosine(kUp, rt_random2(seed)));
            GiOther others[kGiOthers];
            uint count = 0u;
            for (uint k = 0; k < 3u && f > 0; ++k) {  // High's: its own and two neighbours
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
            float sum = 0.0f;
            GiReservoir& r = now[static_cast<size_t>(i)];
            r = gi_share(fresh, others, count, at, kUp, 30.0f, sum, seed);
            if (f >= warm) {
                got[static_cast<size_t>(i)] += static_cast<double>(sum / kRtPi) / frames;
            }
        }
        before.swap(now);
    }
    judge("bounce light either side of a wall", x, got, truth, {-1.0f, -0.6f, -0.3f, -0.1f, 0.0f, 0.1f, 0.3f, 0.6f, 1.0f}, 0.02);
}

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

}  // namespace galaxy::pbr

int main() {
    using namespace galaxy::pbr;
    for (const bool fault : {false, true}) {
        g_blind = fault;
        if (fault) {
            std::printf("planted: the neighbours see what the pixel sees\n");
        }
        lamps(1, 20000);
        lamps(8, 20000);
        room(fault ? 20000 : 200000);  // the strip is seldom met: many frames for a fair mean
    }
    std::printf(g_ok ? "PASS\n" : "FAILED\n");
    return g_ok ? 0 : 1;
}
