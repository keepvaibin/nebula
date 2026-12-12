// SPDX-License-Identifier: GPL-3.0-only
// SHaRC: the world's radiance cache (spec 3.2). A cell holds the light that reaches a static surface from the scene's
// other surfaces and the sky (its indirect light, the `o` a hit is shaded with: rt_shade.hlsli rt_hit_radiance_with),
// as a running mean in world space, so a bounce ray that meets a surface reads many bounces of light from one cell in
// place of tracing them.
//
// The key: the point in the world (the eye's space taken through g_world_from_eye, from the anchor near the camera),
// in cells of s = kSharcNearCell x 2^level units, level = floor(log2(max(distance to the camera / 800, 1))), with the
// surface's normal as one of six directions and the level: two 32-bit hashes (a uint2), so every API's 32-bit atomics
// suffice. A slot is found by up to kSharcProbes steps from the first hash; the second tells two keys of one slot apart.
//
// A cell (uint4): x y z the summed light (fixed point, kSharcScale a unit), w bits 0-15 its samples, 16-31 the frames
// since a sample last came (rt_sharc.hlsl resolve). The mean a cell gives is its sums over its samples; resolve holds
// the samples at g_sharc.w (32), so a new sample weighs 1 / min(samples, 32) of the mean (an exponential running mean).
//
// A dynamic item (kItemDynamic: Mario, an enemy, a planet that turns or moves) never writes the cache, whose cells
// stay put in the world, so a moving thing leaves no light behind it in the air; a ray that meets one still reads the
// static cells around it.
//
// Define NEBULA_RT_SHARC before the first include of rt_bindings.hlsli; NEBULA_RT_SHARC_WRITE in the update and resolve
// passes, which write the cache (u10, u11), and only read it otherwise (t30, t31).
#ifndef NEBULA_RT_SHARC_HLSLI
#define NEBULA_RT_SHARC_HLSLI

#if !defined(NEBULA_RT_SHARC)
#error define NEBULA_RT_SHARC before including rt_bindings.hlsli
#endif

#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"

static const uint kSharcProbes = 8u;          // slots a key may take, from its first hash on
static const float kSharcScale = 1024.0f;     // fixed point: a unit of light
static const float kSharcLightMost = 256.0f;  // one sample's most light (a firefly does not fill a cell)
static const float kSharcLevelReach = 800.0f; // units: the near cells' reach from the camera
static const uint kSharcLevels = 15u;
static const uint kSharcSampleBits = 0xFFFFu;
static const uint kSharcSamplesMost = 16384u;  // a cell's samples a frame (rt_sharc_add)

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

// One of six directions: the normal's largest axis and its sign.
uint rt_sharc_side(float3 n) {
    const float3 a = abs(n);
    const uint axis = a.x >= a.y && a.x >= a.z ? 0u : (a.y >= a.z ? 1u : 2u);
    return axis * 2u + (n[axis] < 0.0f ? 1u : 0u);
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

// The key of a point of the eye's space with its normal (facing the ray).
uint2 rt_sharc_key(float3 eye_at, float3 eye_n) {
    const float3 w = rt_sharc_world(eye_at);
    const uint level = rt_sharc_level(w);
    return rt_sharc_key_cell(int3(floor(w / rt_sharc_size(level))), rt_sharc_side(rt_sharc_world_dir(eye_n)) | (level << 3u));
}

uint rt_sharc_slot(uint2 key, uint probe) {
    return (key.x + probe) & (kSharcCells - 1u);
}

float3 rt_sharc_mean(uint4 cell) {
    const uint samples = cell.w & kSharcSampleBits;
    return samples == 0u ? float3(0.0f, 0.0f, 0.0f) : float3(cell.xyz) / (kSharcScale * float(samples));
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

// A sample of the indirect light at a static surface.
void rt_sharc_add(float3 eye_at, float3 eye_n, float3 light) {
    uint slot;
    if (!rt_sharc_take(rt_sharc_key(eye_at, eye_n), slot)) {
        return;
    }
    const uint3 fixed_ = uint3(rt_radiance(light, kSharcLightMost) * kSharcScale + 0.5f);  // a NaN's uint is any value
    const uint at = slot * 16u;
    // A cell holds at most kSharcSamplesMost a frame: one sample's most (kSharcLightMost x kSharcScale, 2^18) that many
    // times fills a channel's 32 bits, and past them the sum wrapped to a near-black cell and the count ran into the
    // age's bits (C8). Read before the adds, so a sample is counted only with its light; the threads racing past the
    // read add at most a wave's worth more, far under the 2^16 the count holds.
    if ((g_sharc_data_rw.Load(at + 12u) & kSharcSampleBits) >= kSharcSamplesMost) {
        return;
    }
    g_sharc_data_rw.InterlockedAdd(at, fixed_.x);
    g_sharc_data_rw.InterlockedAdd(at + 4u, fixed_.y);
    g_sharc_data_rw.InterlockedAdd(at + 8u, fixed_.z);
    uint was;
    g_sharc_data_rw.InterlockedAdd(at + 12u, 1u, was);
    if ((was >> 16u) != 0u) {
        g_sharc_data_rw.InterlockedAnd(at + 12u, kSharcSampleBits);  // a sample came: its age is 0
    }
}

bool rt_sharc_find(float3 eye_at, float3 eye_n, out float3 light) {
    light = float3(0.0f, 0.0f, 0.0f);
    const uint2 key = rt_sharc_key(eye_at, eye_n);
    for (uint p = 0u; p < kSharcProbes; ++p) {
        const uint at = rt_sharc_slot(key, p);
        const uint2 held = g_sharc_hash_rw.Load2(at * 8u);
        if (held.x == key.x && held.y == key.y) {
            const uint4 cell = g_sharc_data_rw.Load4(at * 16u);
            light = rt_sharc_mean(cell);
            return (cell.w & kSharcSampleBits) != 0u;
        }
    }
    return false;
}
#else
// The cell's mean light at a point, where the cache holds one (read only).
bool rt_sharc_find(float3 eye_at, float3 eye_n, out float3 light) {
    light = float3(0.0f, 0.0f, 0.0f);
    if (!rt_sharc_on()) {
        return false;
    }
    const uint2 key = rt_sharc_key(eye_at, eye_n);
    for (uint p = 0u; p < kSharcProbes; ++p) {
        const uint at = rt_sharc_slot(key, p);
        const uint2 held = g_sharc_hash_read.Load2(at * 8u);
        if (held.x == key.x && held.y == key.y) {
            const uint4 cell = g_sharc_data_read.Load4(at * 16u);
            light = rt_sharc_mean(cell);
            return (cell.w & kSharcSampleBits) != 0u;
        }
    }
    return false;
}

// A cell's mean light by its key, where the cache holds it (read only).
bool rt_sharc_find_key(uint2 key, out float3 light) {
    light = float3(0.0f, 0.0f, 0.0f);
    for (uint p = 0u; p < kSharcProbes; ++p) {
        const uint at = rt_sharc_slot(key, p);
        const uint2 held = g_sharc_hash_read.Load2(at * 8u);
        if (held.x == key.x && held.y == key.y) {
            const uint4 cell = g_sharc_data_read.Load4(at * 16u);
            light = rt_sharc_mean(cell);
            return (cell.w & kSharcSampleBits) != 0u;
        }
    }
    return false;
}

// The cache's light about a point on one level: the eight cells about it, each by its trilinear weight (the point's
// place between their middles), those it holds alone; `weight` the share they hold (0..1), the rest left to the caller.
float3 rt_sharc_smooth_level(float3 w, uint level, uint side, out float weight) {
    float3 light = float3(0.0f, 0.0f, 0.0f);
    weight = 0.0f;
    const uint tail = side | (level << 3u);
    const float3 g = w / rt_sharc_size(level);
    const float3 low = floor(g - 0.5f);
    const float3 f = g - 0.5f - low;
    [unroll] for (uint k = 0u; k < 8u; ++k) {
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
    float3 coarse = fallback;
    if (fine_weight < 0.9999f && level < kSharcLevels) {
        float coarse_weight;
        coarse = rt_sharc_smooth_level(w, level + 1u, side, coarse_weight) + fallback * saturate(1.0f - coarse_weight);
    }
    return fine + coarse * saturate(1.0f - fine_weight);
}
#endif

#endif
