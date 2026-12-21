// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The interactive ripples (audit 03 §5.3, O4, §11.4, T15): one dispatch steps both player-centred grids.
//
//   z = 0  the ripple grid: 512^2 texels of 4 units (2048 across), two substeps of 1/120 s each game step.
//   z = 1  the wake grid: 512^2 texels of 16 units (8192 across), one substep of 1/30 s every second game step; on the
//          other its state is carried over (no substep), so the copy a step writes holds both grids.
//
// A 16 x 16 group loads its tile with a halo of one texel per substep plus one for the shade's differences
// (16 + 2 (2 + 1) = 22 across), injects this step's splashes (Mario, actors, plunging falls), holds every texel under a
// live IceStep tile at zero (T15: no energy under the footprint), runs the substeps in groupshared memory, and writes
// the tile's new state and its shade (slopes, curvature, height). Every group computes the same values for a halo
// texel as the group that owns it, so the tiles agree without a second dispatch.
//
// The scheme is water_waves.cpp's, term for term: next = now + (now - before)(1 - damping) + C^2 lap(now), with the
// grid's edge and every masked texel a fixed zero (ripple_substep), and a cos^2 bump per splash (inject_ripples).
// water_tests.cpp T15 proves the mask, and that C = 160 dt / texel = 0.333 keeps both grids stable.
//
// The window follows the player in whole texels and is addressed toroidally: absolute texel a lives at a mod 512.
// A texel that has just entered the window (outside last frame's) starts at rest.
//
// The grids lie on one body's plane (its side and front: WaterFrameState::ripple_body), `world` a place on it.
//
// Bindings: b0 the constants; t0 the state read (x now, y before; slice per grid), t1 the falls' splashes; u0 the state written; u1 the shade (water_common.hlsli ripple_shade_at reads it).
#include "water_common.hlsli"

struct RippleGridConstants {
    int2 origin;        // absolute index of the window's first texel this step
    int2 last_origin;   // and last step
    float texel;        // units
    float courant2;     // (160 dt / texel)^2
    float damping;      // a substep's (water_waves.h ripple_damping), raised while the grids come to rest
    uint substeps;      // 2 (ripple), 1 or 0 (wake)
};

struct RippleConstants {
    RippleGridConstants grid[2];
    uint splashes;      // the falls' plunge records in t1
    uint contacts;      // in contact
    uint ice_tiles;     // in ice
    uint pad0;
    float time;         // seconds: the plunging falls' phase
    float3 pad;
    float4 contact[kContactsMost];   // what moves through the surface: its place on the window's plane, radius, height
    float4 ice[kIceTilesMost];       // the live IceStep tiles: place, radius
};
ConstantBuffer<RippleConstants> g_ripple : register(b0);

Texture2DArray<float2> g_state_read : register(t0);
StructuredBuffer<Splash> g_splashes : register(t1);
WATER_FORMAT(rg32f) RWTexture2DArray<float2> g_state_write : register(u0);
WATER_FORMAT(rgba16f) RWTexture2DArray<float4> g_shade : register(u1);

static const uint kShadeHalo = 1u;
static const uint kLoadHalo = kRippleHalo + kShadeHalo;          // 3
static const uint kSpan = kRippleTile + 2u * kLoadHalo;          // 22
static const uint kSpanTexels = kSpan * kSpan;
static const uint kMostSplashes = 64u;                           // culled to the tile

groupshared float gs_field[3][kSpan][kSpan];
groupshared uint gs_mask[kSpan][kSpan];
groupshared uint gs_splash[kMostSplashes];
groupshared uint gs_splash_count;

bool in_window(int2 absolute, int2 origin) {
    const int2 local = absolute - origin;
    return all(local >= 0) && all(local < int(kRippleSize));
}

uint2 toroidal(int2 absolute) {
    return uint2(absolute & int(kRippleSize - 1u));
}

bool under_ice(float2 world) {
    for (uint i = 0; i < g_ripple.ice_tiles && i < kIceTilesMost; ++i) {
        const float4 t = g_ripple.ice[i];
        if (dot(world - t.xy, world - t.xy) < t.z * t.z) {
            return true;
        }
    }
    return false;
}

float splash_height(Splash s, float2 world, float texel) {
    const float r = max(s.radius, texel);
    const float d = length(world - s.xz);
    if (d >= r) {
        return 0.0f;
    }
    const float c = cos(0.5f * kWaterPi * d / r);
    const float amplitude = s.kind == kSplashPlunge ? s.strength * sin(s.frequency * g_ripple.time + s.phase) : s.strength;
    return amplitude * c * c;
}

// A cos^2 bump of `radius` about `at` (water_waves.cpp inject_ripples).
float contact_height(float4 contact, float2 world, float texel) {
    const float r = max(contact.z, texel);
    const float d = length(world - contact.xy);
    const float c = cos(0.5f * kWaterPi * min(d / r, 1.0f));
    return contact.w * c * c;
}

[numthreads(16, 16, 1)]
void ripple_fused(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint index : SV_GroupIndex) {
    const uint g = min(group.z, 1u);
    const RippleGridConstants grid = g_ripple.grid[g];
    const int2 tile_origin = grid.origin + int2(group.xy * kRippleTile) - int(kLoadHalo);

    // The splashes that reach this tile (with its halo).
    if (index == 0u) {
        gs_splash_count = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const float2 tile_min = float2(tile_origin) * grid.texel;
    const float2 tile_max = float2(tile_origin + int(kSpan) - 1) * grid.texel;
    for (uint s = index; s < g_ripple.splashes; s += kRippleTile * kRippleTile) {
        const Splash splash = g_splashes[s];
        const float r = max(splash.radius, grid.texel);
        if (any(splash.xz + r < tile_min) || any(splash.xz - r > tile_max)) {
            continue;
        }
        uint slot;
        InterlockedAdd(gs_splash_count, 1u, slot);
        if (slot < kMostSplashes) {
            gs_splash[slot] = s;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const uint splashes = min(gs_splash_count, kMostSplashes);

    // Load: before into field 0, now (with this step's splashes) into field 1; the edge and the mask at zero.
    for (uint t = index; t < kSpanTexels; t += kRippleTile * kRippleTile) {
        const uint2 at = uint2(t % kSpan, t / kSpan);
        const int2 absolute = tile_origin + int2(at);
        const float2 world = float2(absolute) * grid.texel;
        float2 state = float2(0.0f, 0.0f);
        const bool live = in_window(absolute, grid.origin);
        if (live && in_window(absolute, grid.last_origin)) {
            state = g_state_read.Load(int4(int2(toroidal(absolute)), int(g), 0));
        }
        const bool masked = !live || under_ice(world);
        if (live) {
            // Into both heights: the surface is moved, not thrown.
            for (uint k = 0; k < splashes; ++k) {
                state += splash_height(g_splashes[gs_splash[k]], world, grid.texel);
            }
            for (uint n = 0; n < g_ripple.contacts && n < kContactsMost; ++n) {
                state += contact_height(g_ripple.contact[n], world, grid.texel);
            }
        }
        if (masked) {
            state = float2(0.0f, 0.0f);
        }
        gs_mask[at.y][at.x] = masked ? 1u : 0u;
        gs_field[0][at.y][at.x] = state.y;
        gs_field[1][at.y][at.x] = state.x;
    }
    GroupMemoryBarrierWithGroupSync();

    // The substeps, each over a region one texel smaller on every side.
    uint before = 0u;
    uint now = 1u;
    uint next = 2u;
    for (uint step = 0; step < grid.substeps && step < kRippleHalo; ++step) {
        const uint lo = step + 1u;
        const uint hi = kSpan - 1u - step;   // exclusive
        const uint width = hi - lo;
        for (uint t2 = index; t2 < width * width; t2 += kRippleTile * kRippleTile) {
            const uint x = lo + t2 % width;
            const uint y = lo + t2 / width;
            float value = 0.0f;
            if (gs_mask[y][x] == 0u) {
                const float c = gs_field[now][y][x];
                const float lap = gs_field[now][y][x - 1u] + gs_field[now][y][x + 1u] + gs_field[now][y - 1u][x] +
                                  gs_field[now][y + 1u][x] - 4.0f * c;
                value = c + (c - gs_field[before][y][x]) * (1.0f - grid.damping) + grid.courant2 * lap;
            }
            gs_field[next][y][x] = value;
        }
        GroupMemoryBarrierWithGroupSync();
        const uint spent = before;
        before = now;
        now = next;
        next = spent;
    }

    // The tile's own texels: the new state, and the shade from central differences.
    const uint2 own = thread.xy + kLoadHalo;
    const int2 absolute = tile_origin + int2(own);
    if (!in_window(absolute, grid.origin)) {
        return;
    }
    const float h = gs_field[now][own.y][own.x];
    const float hx = 0.5f * (gs_field[now][own.y][own.x + 1u] - gs_field[now][own.y][own.x - 1u]) / grid.texel;
    const float hz = 0.5f * (gs_field[now][own.y + 1u][own.x] - gs_field[now][own.y - 1u][own.x]) / grid.texel;
    const float curvature = (gs_field[now][own.y][own.x + 1u] + gs_field[now][own.y][own.x - 1u] +
                             gs_field[now][own.y + 1u][own.x] + gs_field[now][own.y - 1u][own.x] - 4.0f * h) /
                            (grid.texel * grid.texel);
    const uint3 address = uint3(toroidal(absolute), g);
    g_state_write[address] = float2(h, gs_field[before][own.y][own.x]);
    g_shade[address] = float4(hx, hz, curvature, h);
}
