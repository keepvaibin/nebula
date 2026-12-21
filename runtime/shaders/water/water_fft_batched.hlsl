// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The ocean's wave cascades (audit 03 §5.3, O2, O3): three 256^2 inverse FFTs at incommensurate tiles of 1931, 397 and 83
// units, batched in three dispatches for the cascades the stagger runs this frame:
//
//   fft_rows     one group a row (z) of a running cascade: builds h~(k, t) and its seven derivatives from h~0 in
//                registers, packs them into four complex fields, transforms the row (Stockham radix-4, 4 stages) and
//                writes it transposed (FP16 storage, FP32 arithmetic).
//   fft_columns  one group a column (x): reads the transposed rows (one contiguous texture row), transforms, applies
//                (-1)^(x+z), and writes the displacement + Jacobian (RGBA16F) and the slopes (RG16F) at mip 0.
//   fft_mips     the single-pass downsampler: 16 groups a cascade each reduce a 64^2 block to mips 1-6; the last group
//                to finish (a counter) reduces the 4 x 4 mip-6 texels to mips 7 and 8.
//
// The CPU twin is water_waves.cpp: stockham_radix4_inverse_256 (the same indexing, stage for stage) and
// evaluate_cascade (the same packing: F0 = Dx + i h, F1 = Dz + i dh/dx, F2 = dh/dz + i Dxx, F3 = Dzz + i Dxz).
// water_tests.cpp proves that transform against the DFT and the packed fields against direct sums.
//
// Bindings: b0 the constants; t0 h~0 (one slice a cascade: xy h~0(k), zw conj(h~0(-k)), centred, index (z, x));
// u0 the transposed rows (two slices a cascade); u1/u2 mip 0 of the displacement and slopes; t1/t2 mip 0 read by the
// downsampler; u3-u10 and u11-u18 mips 1-8; u19 the downsampler's counters and its mip-6 hand-over.
#include "water_common.hlsli"

struct FftConstants {
    float4 time;          // x, y, z: the time each cascade is computed for, seconds within the loop
    float4 tile;          // x, y, z: the cascades' tiles, units
    uint4 cascade_list;   // the running cascades, compacted (group id y indexes it)
    uint running;         // how many
    float choppiness;     // 0.8
    float2 pad;
};
ConstantBuffer<FftConstants> g_fft : register(b0);

Texture2DArray<float4> g_h0 : register(t0);
WATER_FORMAT(rgba16f) RWTexture2DArray<float4> g_rows : register(u0);
WATER_FORMAT(rgba16f) RWTexture2DArray<float4> g_displacement : register(u1);
WATER_FORMAT(rg16f) RWTexture2DArray<float2> g_slopes : register(u2);

static const uint kLanes = 64u;   // 256 / 4: each lane carries four elements of each field
static const uint kFields = 4u;

groupshared float2 gs_line[kFields][kFftSize];

uint cascade_of(uint group_y) {
    return g_fft.cascade_list[min(group_y, 3u)];
}

float wave_number(uint i, float tile) {
    return 2.0f * kWaterPi * (float(i) - 128.0f) / tile;
}

// One radix-4 Stockham stage over the four fields: lane j takes a[j + 64 r], twiddles by e^{2 pi i r (j mod ns) / 4ns},
// applies the inverse butterfly and writes b[(j / ns) 4 ns + (j mod ns) + r ns] (water_waves.cpp, stage for stage).
void stockham_stage(uint lane, uint ns, inout float2 v[kFields][4]) {
    const float angle = 2.0f * kWaterPi * float(lane % ns) / float(ns * 4u);
    [unroll] for (uint f = 0; f < kFields; ++f) {
        float2 w[4];
        [unroll] for (uint r = 0; r < 4u; ++r) {
            w[r] = r == 0u ? v[f][0] : cmul(v[f][r], cis(angle * float(r)));
        }
        const float2 a0 = w[0] + w[2];
        const float2 a1 = w[0] - w[2];
        const float2 a2 = w[1] + w[3];
        const float2 a3 = ctimes_i(w[1] - w[3]);
        v[f][0] = a0 + a2;
        v[f][1] = a1 + a3;
        v[f][2] = a0 - a2;
        v[f][3] = a1 - a3;
    }
}

// The whole 256-point transform: four stages; between them the lanes trade elements through groupshared memory.
// On entry lane j holds elements j + 64 r; on exit it holds the results at j + 64 r (the last stage's ns = 64 makes
// its output index (j / 64) 256 + j mod 64 + 64 r = j + 64 r), so neither end needs a shared-memory pass.
void transform_256(uint lane, inout float2 v[kFields][4]) {
    [unroll] for (uint ns = 1u; ns < kFftSize; ns *= 4u) {
        stockham_stage(lane, ns, v);
        if (ns == 64u) {
            break;
        }
        const uint base = (lane / ns) * ns * 4u + (lane % ns);
        GroupMemoryBarrierWithGroupSync();   // every lane has read the last stage's line
        [unroll] for (uint f = 0; f < kFields; ++f) {
            [unroll] for (uint r = 0; r < 4u; ++r) {
                gs_line[f][base + r * ns] = v[f][r];
            }
        }
        GroupMemoryBarrierWithGroupSync();
        [unroll] for (uint g = 0; g < kFields; ++g) {
            [unroll] for (uint r = 0; r < 4u; ++r) {
                v[g][r] = gs_line[g][lane + r * kLanes];
            }
        }
    }
}

// h~(k, t) and the packed fields of one wave vector (water_waves.cpp evaluate_cascade).
void packed_fields(uint i, uint m, uint slice, float tile, float t, out float2 f[kFields]) {
    const float kx = wave_number(i, tile);
    const float kz = wave_number(m, tile);
    const float k = sqrt(kx * kx + kz * kz);
    [unroll] for (uint n = 0; n < kFields; ++n) {
        f[n] = float2(0.0f, 0.0f);
    }
    if (k <= 0.0f) {
        return;
    }
    const float4 h0 = g_h0.Load(int4(int(i), int(m), int(slice), 0));
    // Deep water (the depth attenuation is the displacement pass's), a whole number of turns a loop (water_waves.cpp wave_phase).
    const float turns = max(round(sqrt(kWaterGravity * k) * kWaveLoopSeconds / (2.0f * kWaterPi)), 1.0f);
    const float2 e = cis(2.0f * kWaterPi * frac(turns * (t / kWaveLoopSeconds)));
    const float2 h = cmul(h0.xy, e) + cmul(h0.zw, cconj(e));
    const float2 ih = ctimes_i(h);
    const float2 dx = -ih * (kx / k);
    const float2 dz = -ih * (kz / k);
    const float2 hx = ih * kx;
    const float2 hz = ih * kz;
    const float2 dxx = h * (kx * kx / k);
    const float2 dzz = h * (kz * kz / k);
    const float2 dxz = h * (kx * kz / k);
    f[0] = dx + ctimes_i(h);
    f[1] = dz + ctimes_i(hx);
    f[2] = hz + ctimes_i(dxx);
    f[3] = dzz + ctimes_i(dxz);
}

[numthreads(64, 1, 1)]
void fft_rows(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID) {
    if (group.y >= g_fft.running) {
        return;
    }
    const uint cascade = cascade_of(group.y);
    const uint m = group.x;   // the row: kz index
    const uint lane = thread.x;
    const float tile = g_fft.tile[cascade];
    const float t = g_fft.time[cascade];
    float2 v[kFields][4];
    [unroll] for (uint r = 0; r < 4u; ++r) {
        float2 f[kFields];
        packed_fields(lane + r * kLanes, m, cascade, tile, t, f);
        [unroll] for (uint n = 0; n < kFields; ++n) {
            v[n][r] = f[n];
        }
    }
    transform_256(lane, v);
    // Transposed: element x of row m goes to texel (m, x), so a column's input is one texture row.
    [unroll] for (uint q = 0; q < 4u; ++q) {
        const uint x = lane + q * kLanes;
        g_rows[uint3(m, x, cascade * 2u)] = float4(v[0][q], v[1][q]);
        g_rows[uint3(m, x, cascade * 2u + 1u)] = float4(v[2][q], v[3][q]);
    }
}

[numthreads(64, 1, 1)]
void fft_columns(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID) {
    if (group.y >= g_fft.running) {
        return;
    }
    const uint cascade = cascade_of(group.y);
    const uint x = group.x;
    const uint lane = thread.x;
    float2 v[kFields][4];
    [unroll] for (uint r = 0; r < 4u; ++r) {
        const uint m = lane + r * kLanes;
        const float4 a = g_rows[uint3(m, x, cascade * 2u)];
        const float4 b = g_rows[uint3(m, x, cascade * 2u + 1u)];
        v[0][r] = a.xy;
        v[1][r] = a.zw;
        v[2][r] = b.xy;
        v[3][r] = b.zw;
    }
    transform_256(lane, v);
    const float l = g_fft.choppiness;
    [unroll] for (uint q = 0; q < 4u; ++q) {
        const uint z = lane + q * kLanes;
        const float sign = ((x + z) & 1u) != 0u ? -1.0f : 1.0f;
        const float dx = v[0][q].x * sign;
        const float h = v[0][q].y * sign;
        const float dz = v[1][q].x * sign;
        const float hx = v[1][q].y * sign;
        const float hz = v[2][q].x * sign;
        const float dxx = v[2][q].y * sign;
        const float dzz = v[3][q].x * sign;
        const float dxz = v[3][q].y * sign;
        const float jacobian = (1.0f + l * dxx) * (1.0f + l * dzz) - (l * dxz) * (l * dxz);
        g_displacement[uint3(x, z, cascade)] = float4(l * dx, h, l * dz, jacobian);
        g_slopes[uint3(x, z, cascade)] = float2(hx, hz);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The single-pass downsampler. Dispatch (4, 4, running): a group reduces its 64 x 64 block of mip 0.

Texture2DArray<float4> g_displacement_read : register(t1);
Texture2DArray<float2> g_slopes_read : register(t2);
WATER_FORMAT(rgba16f) RWTexture2DArray<float4> g_displacement_mips[8] : register(u3);   // mips 1-8
WATER_FORMAT(rg16f) RWTexture2DArray<float2> g_slopes_mips[8] : register(u11);
// Per cascade: the count of groups done (word 0), then the 16 mip-6 texels (6 words each: displacement, slopes).
globallycoherent RWByteAddressBuffer g_spd : register(u19);

static const uint kSpdGroups = 16u;
static const uint kSpdStride = 4u + kSpdGroups * 24u;   // bytes a cascade

groupshared float4 gs_d[16][16];
groupshared float2 gs_s[16][16];
groupshared uint gs_last;

void write_mip(uint level, uint2 at, uint cascade, float4 d, float2 s) {
    g_displacement_mips[level - 1u][uint3(at, cascade)] = d;
    g_slopes_mips[level - 1u][uint3(at, cascade)] = s;
}

// Reduces the 2^n x 2^n block in gs_d/gs_s[0..2^n) to half its size in place, writing the mip.
void reduce_shared(uint lane, uint half_size, uint level, uint2 block_origin, uint cascade) {
    float4 d = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float2 s = float2(0.0f, 0.0f);
    const uint2 at = uint2(lane % half_size, lane / half_size);
    const bool live = lane < half_size * half_size;
    if (live) {
        d = 0.25f * (gs_d[2u * at.y][2u * at.x] + gs_d[2u * at.y][2u * at.x + 1u] + gs_d[2u * at.y + 1u][2u * at.x] +
                     gs_d[2u * at.y + 1u][2u * at.x + 1u]);
        s = 0.25f * (gs_s[2u * at.y][2u * at.x] + gs_s[2u * at.y][2u * at.x + 1u] + gs_s[2u * at.y + 1u][2u * at.x] +
                     gs_s[2u * at.y + 1u][2u * at.x + 1u]);
        write_mip(level, block_origin * half_size + at, cascade, d, s);
    }
    GroupMemoryBarrierWithGroupSync();
    if (live) {
        gs_d[at.y][at.x] = d;
        gs_s[at.y][at.x] = s;
    }
    GroupMemoryBarrierWithGroupSync();
}

[numthreads(256, 1, 1)]
void fft_mips(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID) {
    if (group.z >= g_fft.running) {
        return;
    }
    const uint cascade = cascade_of(group.z);
    const uint lane = thread.x;
    const uint2 block = group.xy;              // 0..3
    const uint2 cell = uint2(lane % 16u, lane / 16u);
    // Mip 1 (four texels a lane) and mip 2 (one).
    float4 d2 = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float2 s2 = float2(0.0f, 0.0f);
    [unroll] for (uint q = 0; q < 4u; ++q) {
        const uint2 m1 = (block * 16u + cell) * 2u + uint2(q & 1u, q >> 1u);
        float4 d = float4(0.0f, 0.0f, 0.0f, 0.0f);
        float2 s = float2(0.0f, 0.0f);
        [unroll] for (uint p = 0; p < 4u; ++p) {
            const int4 at = int4(int2(m1 * 2u + uint2(p & 1u, p >> 1u)), int(cascade), 0);
            d += g_displacement_read.Load(at);
            s += g_slopes_read.Load(at);
        }
        d *= 0.25f;
        s *= 0.25f;
        write_mip(1u, m1, cascade, d, s);
        d2 += 0.25f * d;
        s2 += 0.25f * s;
    }
    write_mip(2u, block * 16u + cell, cascade, d2, s2);
    gs_d[cell.y][cell.x] = d2;
    gs_s[cell.y][cell.x] = s2;
    GroupMemoryBarrierWithGroupSync();
    reduce_shared(lane, 8u, 3u, block, cascade);   // 16 -> 8
    reduce_shared(lane, 4u, 4u, block, cascade);   // 8 -> 4
    reduce_shared(lane, 2u, 5u, block, cascade);   // 4 -> 2
    reduce_shared(lane, 1u, 6u, block, cascade);   // 2 -> 1: gs_d[0][0] is this block's mip-6 texel
    const uint base = cascade * kSpdStride;
    if (lane == 0u) {
        const uint slot = base + 4u + (block.y * 4u + block.x) * 24u;
        const float4 d = gs_d[0][0];
        const float2 s = gs_s[0][0];
        g_spd.Store4(slot, asuint(d));
        g_spd.Store2(slot + 16u, asuint(s));
        DeviceMemoryBarrier();
        uint done;
        g_spd.InterlockedAdd(base, 1u, done);
        gs_last = done == kSpdGroups - 1u ? 1u : 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (gs_last == 0u) {
        return;
    }
    // The last group: mips 7 (2 x 2) and 8 (1 x 1) from the 16 blocks' mip-6 texels.
    DeviceMemoryBarrier();
    if (lane < kSpdGroups) {
        const uint slot = base + 4u + lane * 24u;
        gs_d[lane / 4u][lane % 4u] = asfloat(g_spd.Load4(slot));
        gs_s[lane / 4u][lane % 4u] = asfloat(g_spd.Load2(slot + 16u));
    }
    GroupMemoryBarrierWithGroupSync();
    reduce_shared(lane, 2u, 7u, uint2(0u, 0u), cascade);
    reduce_shared(lane, 1u, 8u, uint2(0u, 0u), cascade);
    if (lane == 0u) {
        g_spd.Store(base, 0u);   // ready for the next frame
    }
}
