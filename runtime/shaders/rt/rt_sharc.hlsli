// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// SHaRC: the world's radiance cache (spec 3.2). A cell holds the light that reaches a static surface from the scene's
// other surfaces and the sky (its indirect light, the `o` a hit is shaded with: rt_shade.hlsli rt_hit_radiance_with),
// as a running mean in world space, so a bounce ray that meets a surface reads many bounces of light from one cell in
// place of tracing them.
//
// The key: the point in the world (the eye's space taken through g_world_from_eye, from the anchor near the camera),
// in cells of s = kSharcNearCell x 2^level units, level = floor(log2(max(distance to the camera / 800, 1))), with the
// surface's normal as one of kSharcNormalBins octahedral bins and the level: two 32-bit hashes (a uint2), so every API's
// 32-bit atomics suffice. A slot is found by up to kSharcProbes steps from the first hash; the second tells two keys of
// one slot apart.
//
// Jittered (audit 05 S1c): every write and every lookup moves its point up to kSharcJitter of a cell along the surface
// (in the plane its normal faces), by a random of the ray's own, before the cell is taken. A cell's edge then lands at a
// different place on each sample, so over the frames a surface reads a blend of the cells about each point and never a
// cell's flat block. Normal-aware: sixteen octahedral bins of the world normal (not six faces of a cube), so a slope and
// the floor beside it, or the two sides of a thin wall, never share a cell's light. A lookup that finds no cell on its
// level takes the next coarser level's, then the one above (kSharcFallbackLevels), never the sky's mean: a sparse place
// reads a blurred neighbour, not a block of sky.
//
// A cell (uint4): x y z the summed light (fixed point, kSharcScale a unit), w bits 0-11 its samples, 12-25 how many of them
// know a closed place (kSharcClosedStep each: the way on from the surface met a thing and no sky), 26-31 the frames
// since a sample last came (rt_sharc.hlsl resolve). The mean a cell gives is its sums over its samples; resolve holds
// the samples at g_sharc.w (32), so a new sample weighs 1 / min(samples, 32) of the mean (an exponential running mean).
//
// Beside each cell, kSharcCells on in the same buffer, stands the light that reaches its surface straight from the sun and the lamps (x y z as the cell's,
// over the same samples: rt_sharc_direct). A hit that only lights something takes both from its cell and casts no ray at all: a mean of the cell's
// samples in place of one ray of its own, so with less noise too (NVIDIA's SHaRC keeps the outgoing light whole for the same end; the two halves
// apart, a mirror still tells the sky's share from a lamp's). A shadow's edge is as wide as the cell there, so only what is seen spread takes it.
//
// A dynamic item (kItemDynamic: Mario, an enemy, a planet that turns or moves) never writes the cache, whose cells
// stay put in the world, so a moving thing leaves no light behind it in the air; a ray that meets one still reads the
// static cells around it.
//
// Define NEBULA_RT_SHARC before the first include of rt_bindings.hlsli; NEBULA_RT_SHARC_WRITE in the update and resolve
// passes, which write a table of the cache (u10, u11). Every pass reads at t30, t31 alone, the table no pass is writing:
// for the update another one than it writes (rt_sharc.hlsl).
#ifndef NEBULA_RT_SHARC_HLSLI
#define NEBULA_RT_SHARC_HLSLI

#if !defined(NEBULA_RT_SHARC)
#error define NEBULA_RT_SHARC before including rt_bindings.hlsli
#endif

#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_wide.hlsli"

static const uint kSharcProbes = 8u;          // slots a key may take, from its first hash on
static const float kSharcScale = 1024.0f;     // fixed point: a unit of light
static const float kSharcLightMost = 256.0f;  // one sample's most light (a firefly does not fill a cell)
static const float kSharcLevelReach = 800.0f; // units: the near cells' reach from the camera
static const uint kSharcLevels = 15u;
static const uint kSharcSampleBits = 0xFFFu;
static const uint kSharcClosedAt = 12u, kSharcClosedBits = 0x3FFFu, kSharcClosedStep = 4u, kSharcAgeAt = 26u;
static const uint kSharcSamplesMost = 1024u;  // a cell's samples a frame (rt_sharc_add)
static const float kSharcJitter = 0.5f;        // of a cell: the most a point moves along its surface before its key
static const uint kSharcNormalBins = 16u;      // octahedral bins of the world normal, 4 x 4
static const uint kSharcFallbackLevels = 2u;   // coarser levels a lookup tries after its own

// Item word 1 bit 26: a dynamic item, which reads the cache and never writes it (the host sets it for skinned models,
// actors and every map part whose matrix changed since the stage began; the light set's number keeps bits 8-25, bit 27
// is kItemAdds).
static const uint kItemDynamic = 1u << 26u;

bool rt_sharc_on() {
    return (g_sharc.y & 1u) != 0u;
}

float3 rt_sharc_world(float3 eye_at) {
    const float4 p = float4(eye_at, 1.0f);
    return float3(dot(g_world_from_eye[0], p), dot(g_world_from_eye[1], p), dot(g_world_from_eye[2], p));
}

float3 rt_sharc_world_dir(float3 n) {
    return float3(dot(g_world_from_eye[0].xyz, n), dot(g_world_from_eye[1].xyz, n), dot(g_world_from_eye[2].xyz, n));
}

// The world normal's bin: its octahedral map (the unit square, folded below the equator) in 4 x 4 cells.
uint rt_sharc_side(float3 n) {
    const float3 a = n / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-20f);
    float2 o = a.z >= 0.0f ? a.xy : (1.0f - abs(a.yx)) * select(a.xy >= 0.0f, float2(1.0f, 1.0f), float2(-1.0f, -1.0f));
    o = saturate(o * 0.5f + 0.5f);
    const uint2 bin = min(uint2(o * 4.0f), uint2(3u, 3u));
    return bin.y * 4u + bin.x;
}

// Two directions along the surface whose world normal is `n` (Duff et al., a branchless orthonormal basis).
void rt_sharc_tangents(float3 n, out float3 t, out float3 b) {
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float c = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

// A world point moved along its surface by up to kSharcJitter of a cell of `size` (u: two randoms in [0, 1)).
float3 rt_sharc_jittered(float3 w, float3 wn, float size, float2 u) {
    float3 t, b;
    rt_sharc_tangents(wn, t, b);
    const float2 j = (u * 2.0f - 1.0f) * (kSharcJitter * size);
    return w + t * j.x + b * j.y;
}

// Two independent 32-bit mixes (PCG's output step and a Murmur3 finaliser).
uint rt_sharc_pcg(uint v) {
    const uint state = v * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
uint rt_sharc_murmur(uint h) {
    h ^= h >> 16u;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13u;
    h *= 0xC2B2AE35u;
    h ^= h >> 16u;
    return h;
}

// A point's cell level (by its distance from the anchor) and that level's cell size, in world units.
uint rt_sharc_level(float3 w) {
    return min(uint(floor(log2(max(length(w - g_sharc_anchor.xyz) / kSharcLevelReach, 1.0f)))), kSharcLevels);
}
float rt_sharc_size(uint level) {
    return max(g_sharc_anchor.w, 1.0f) * float(1u << level);
}

// The key of a cell (its place on its level's grid; `tail` the side and the level). Neither half is 0 (0: an empty slot).
uint2 rt_sharc_key_cell(int3 cell, uint tail) {
    uint a = rt_sharc_pcg(asuint(cell.x) ^ g_sharc.x);
    a = rt_sharc_pcg(a ^ asuint(cell.y));
    a = rt_sharc_pcg(a ^ asuint(cell.z));
    a = rt_sharc_pcg(a ^ tail);
    uint b = rt_sharc_murmur(asuint(cell.x) * 0x9E3779B1u + tail);
    b = rt_sharc_murmur(b ^ (asuint(cell.y) * 0x85EBCA77u));
    b = rt_sharc_murmur(b ^ (asuint(cell.z) * 0xC2B2AE3Du));
    return uint2(max(a, 1u), max(b, 1u));
}

// The key of a point of the eye's space with its normal (facing the ray) on its own level plus `coarser`, the point
// jittered along its surface by `u` (two randoms in [0, 1)).
uint2 rt_sharc_key(float3 eye_at, float3 eye_n, float2 u, uint coarser) {
    const float3 w = rt_sharc_world(eye_at);
    const float3 wn = normalize(rt_sharc_world_dir(eye_n));
    const uint level = min(rt_sharc_level(w) + coarser, kSharcLevels);
    const float size = rt_sharc_size(level);
    return rt_sharc_key_cell(int3(floor(rt_sharc_jittered(w, wn, size, u) / size)), rt_sharc_side(wn) | (level << 4u));
}

uint rt_sharc_slot(uint2 key, uint probe) {
    return (key.x + probe) & (kSharcCells - 1u);
}

float3 rt_sharc_mean(uint4 cell) {
    const uint samples = cell.w & kSharcSampleBits;
    return samples == 0u ? float3(0.0f, 0.0f, 0.0f) : float3(cell.xyz) / (kSharcScale * float(samples));
}

// How closed the place of a cell is, 0 to 1.
float rt_sharc_closed(uint word) {
    return float(word >> kSharcClosedAt & kSharcClosedBits) / float(max(word & kSharcSampleBits, 1u) * kSharcClosedStep);
}

#if defined(NEBULA_RT_SHARC_WRITE)
// The cell of `key`, taken where it is not yet anywhere (the first empty slot of its probes); false where every probe
// holds another key (the light is not kept: the table is full there).
bool rt_sharc_take(uint2 key, out uint slot) {
    slot = 0u;
    uint empty = 0xFFFFFFFFu;
    for (uint p = 0u; p < kSharcProbes; ++p) {
        const uint at = rt_sharc_slot(key, p);
        const uint2 held = g_sharc_hash_rw.Load2(at * 8u);
        if (held.x == key.x && held.y == key.y) {
            slot = at;
            return true;
        }
        if (held.x == 0u && empty == 0xFFFFFFFFu) {
            empty = p;
        }
    }
    for (uint q = empty; q < kSharcProbes; ++q) {
        const uint at = rt_sharc_slot(key, q);
        uint was;
        g_sharc_hash_rw.InterlockedCompareExchange(at * 8u, 0u, key.x, was);
        if (was == 0u || was == key.x) {
            // Ours, or a twin's that is writing the same first half: the second half settles it.
            uint second;
            g_sharc_hash_rw.InterlockedCompareExchange(at * 8u + 4u, 0u, key.y, second);
            if (second == 0u || second == key.y) {
                slot = at;
                return true;
            }
        }
    }
    return false;
}

// A sample of the indirect light at a static surface, into the cell its jittered point falls in. `closed`: 1 the way on from it
// met a thing, 0 the sky. `direct`: the sun's and the lamps' light on it.
void rt_sharc_add(float3 eye_at, float3 eye_n, float3 light, float closed, float3 direct, inout uint seed) {
    uint slot;
    if (!rt_sharc_take(rt_sharc_key(eye_at, eye_n, rt_random2(seed), 0u), slot)) {
        return;
    }
    const uint3 fixed_ = uint3(rt_radiance(light, kSharcLightMost) * kSharcScale + 0.5f);  // a NaN's uint is any value
    const uint at = slot * 16u;
    // A cell holds at most kSharcSamplesMost a frame: one sample's most (kSharcLightMost x kSharcScale, 2^18) that many
    // times stays inside a channel's 32 bits, and past them the sum wrapped to a near-black cell and the count ran into the
    // bits above it (C8). Read before the adds, so a sample is counted only with its light; the threads racing past the
    // read add at most a wave's worth more, far under the 4095 the count holds.
    const uint held = g_sharc_data_rw.Load(at + 12u);
    if ((held & kSharcSampleBits) >= kSharcSamplesMost) {
        return;
    }
    const uint step_ = uint(closed * float(kSharcClosedStep) + 0.5f);
    g_sharc_data_rw.InterlockedAdd(at, fixed_.x);
    g_sharc_data_rw.InterlockedAdd(at + 4u, fixed_.y);
    g_sharc_data_rw.InterlockedAdd(at + 8u, fixed_.z);
    const uint3 direct_ = uint3(rt_radiance(direct, kSharcLightMost) * kSharcScale + 0.5f);
    const uint beside = at + kSharcCells * 16u;
    g_sharc_data_rw.InterlockedAdd(beside, direct_.x);
    g_sharc_data_rw.InterlockedAdd(beside + 4u, direct_.y);
    g_sharc_data_rw.InterlockedAdd(beside + 8u, direct_.z);
    uint was;
    g_sharc_data_rw.InterlockedAdd(at + 12u, 1u + (min(step_, kSharcClosedStep) << kSharcClosedAt), was);
    if ((was >> kSharcAgeAt) != 0u) {
        g_sharc_data_rw.InterlockedAnd(at + 12u, (1u << kSharcAgeAt) - 1u);  // a sample came: its age is 0
    }
}
#endif

// A cell's mean light by its key, where the cache holds it with a sample: from the table at rest, never the one being written.
// How closed its place is, in s_sharc_closed: 0 where no cell is held; and which cell it was, with how many samples (rt_sharc_direct). s_sharc_size:
// how wide the cell is that rt_sharc_find took, a coarser level's where its own held none.
static float s_sharc_closed = 0.0f, s_sharc_size = 0.0f;
static uint s_sharc_at = 0u, s_sharc_held = 0u;
bool rt_sharc_find_key(uint2 key, out float3 light) {
    light = float3(0.0f, 0.0f, 0.0f);
    s_sharc_closed = 0.0f;
    s_sharc_held = 0u;
    for (uint p = 0u; p < kSharcProbes; ++p) {
        const uint at = rt_sharc_slot(key, p);
        const uint2 held = RT_SHARC_KEY_AT(at);
        if (held.x == key.x && held.y == key.y) {
            const uint4 cell = RT_SHARC_CELL_AT(at);
            light = rt_sharc_mean(cell);
            s_sharc_closed = rt_sharc_closed(cell.w);
            s_sharc_at = at;
            s_sharc_held = cell.w & kSharcSampleBits;
            return (cell.w & kSharcSampleBits) != 0u;
        }
    }
    return false;
}

// The sun's and the lamps' light on the surface of the cell last found, where it holds samples enough for their mean to stand for a ray's.
static const uint kSharcDirectLeast = 8u;
bool rt_sharc_direct(out float3 direct) {
    direct = float3(0.0f, 0.0f, 0.0f);
    if (s_sharc_held < kSharcDirectLeast) {
        return false;
    }
    direct = float3(RT_SHARC_CELL_AT(s_sharc_at + kSharcCells).xyz) / (kSharcScale * float(s_sharc_held));
    return true;
}

// The cache's light at a point: the cell its jittered point falls in on its own level, else the next coarser level's,
// then the one above (kSharcFallbackLevels); false only when none holds a sample (the caller's own light then, never a
// block of the sky's mean where one cell is missing). One jitter for every level: the coarser cell is the one about the
// same moved point.
bool rt_sharc_find(float3 eye_at, float3 eye_n, inout uint seed, out float3 light) {
    light = float3(0.0f, 0.0f, 0.0f);
#if !defined(NEBULA_RT_SHARC_WRITE)
    if (!rt_sharc_on()) {
        return false;
    }
#endif
    const float2 u = rt_random2(seed);
    [loop] for (uint coarser = 0u; coarser <= kSharcFallbackLevels; ++coarser) {
        if (rt_sharc_find_key(rt_sharc_key(eye_at, eye_n, u, coarser), light)) {
            s_sharc_size = rt_sharc_size(min(rt_sharc_level(rt_sharc_world(eye_at)) + coarser, kSharcLevels));
            return true;
        }
    }
    return false;
}

#if !defined(NEBULA_RT_SHARC_WRITE)

// The eight cells' walk: laid out whole, but for a pass the start's DXIL bound holds (rt_transmit.hlsl, which reads the cache so in
// three places), where it is one body run eight times.
#if defined(RT_SHARC_SMALL)
#define RT_SHARC_EIGHT [loop]
#else
#define RT_SHARC_EIGHT [unroll]
#endif

// The cache's light about a point on one level: the eight cells about it, each by its trilinear weight (the point's
// place between their middles), those it holds alone; `weight` the share they hold (0..1), the rest left to the caller.
float3 rt_sharc_smooth_level(float3 w, uint level, uint side, out float weight) {
    float3 light = float3(0.0f, 0.0f, 0.0f);
    weight = 0.0f;
    const uint tail = side | (level << 4u);
    const float3 g = w / rt_sharc_size(level);
    const float3 low = floor(g - 0.5f);
    const float3 f = g - 0.5f - low;
    RT_SHARC_EIGHT for (uint k = 0u; k < 8u; ++k) {
        const int3 cell = int3(low) + int3(int(k & 1u), int(k >> 1u & 1u), int(k >> 2u));
        const float wk = ((k & 1u) != 0u ? f.x : 1.0f - f.x) * ((k & 2u) != 0u ? f.y : 1.0f - f.y) * ((k & 4u) != 0u ? f.z : 1.0f - f.z);
        float3 held;
        if (wk > 0.0f && rt_sharc_find_key(rt_sharc_key_cell(cell, tail), held)) {
            light += held * wk;
            weight += wk;
        }
    }
    return light;
}

// The cache's light at a point seen directly (through water or glass, in a mirror), where a cell's flat mean would
// show the grid: its level's eight cells about it (rt_sharc_smooth_level), the share they do not hold the next
// level's (coarser) about it, and what neither holds `fallback`. Weighed in the plane its normal faces alone, a curved
// face (a planet seen through Space Junk's glass ball) crossed a layer of cells along that axis at every height step
// and read the open sky's mean wherever the layer's cell was not held: dark dots along the planet's contour lines (e18).
// The held cells weighed up to the whole, a place the cache holds sparsely (Beach Bowl's lagoon floor, reached by a
// few bounces alone) jumped at every cell's middle between a held cell's mean and `fallback`: a coarse checker of teal
// and sand under the water. Every cell's weight its own, the light runs smoothly from one to the other.
float3 rt_sharc_find_smooth(float3 eye_at, float3 eye_n, float3 fallback) {
    if (!rt_sharc_on()) {
        return fallback;
    }
    const float3 w = rt_sharc_world(eye_at);
    const uint level = rt_sharc_level(w);
    const uint side = rt_sharc_side(rt_sharc_world_dir(eye_n));
    float fine_weight;
    const float3 fine = rt_sharc_smooth_level(w, level, side, fine_weight);
    // What the fine level does not hold the next coarser level's, what that does not hold the level above's
    // (kSharcFallbackLevels), and only what none holds `fallback`.
    float3 coarse = fallback;
    if (fine_weight < 0.9999f && level < kSharcLevels) {
        float coarse_weight, coarsest_weight = 0.0f;
        float3 coarsest = fallback;
        const float3 c1 = rt_sharc_smooth_level(w, level + 1u, side, coarse_weight);
        if (coarse_weight < 0.9999f && level + 1u < kSharcLevels) {
            coarsest = rt_sharc_smooth_level(w, level + 2u, side, coarsest_weight) + fallback * saturate(1.0f - coarsest_weight);
        }
        coarse = c1 + coarsest * saturate(1.0f - coarse_weight);
    }
    return fine + coarse * saturate(1.0f - fine_weight);
}

// The same light by one cell in place of eight a level: the cell drawn at its own weight (the point moved by `u`, three even numbers
// in [0, 1), from half a cell under it to half a cell over), where it is not held the next coarser level's by three numbers of
// `seed`'s, at last `fallback`. Over the draws it is rt_sharc_find_smooth's light exactly, a missing cell's share gone to the
// coarser level as there (rt_reference_tests.cpp): for a pass whose picture is kept over time (the water's, rt_clear_time.hlsl).
float3 rt_sharc_find_drawn(float3 eye_at, float3 eye_n, float3 fallback, float3 u, inout uint seed) {
    float3 light = fallback;
    if (!rt_sharc_on()) {
        return light;
    }
    const float3 w = rt_sharc_world(eye_at);
    const uint level = rt_sharc_level(w);
    const uint side = rt_sharc_side(rt_sharc_world_dir(eye_n));
    bool held = false;
    [loop] for (uint coarser = 0u; coarser <= kSharcFallbackLevels && level + coarser <= kSharcLevels && !held; ++coarser) {
        const uint at_level = level + coarser;
        const int3 cell = int3(floor(w / rt_sharc_size(at_level) - 0.5f + u));
        float3 found;
        held = rt_sharc_find_key(rt_sharc_key_cell(cell, side | (at_level << 4u)), found);
        if (held) {
            light = found;
        } else {
            u.xy = rt_random2(seed);
            u.z = rt_random(seed);
        }
    }
    return light;
}
#endif

#endif
