// SPDX-License-Identifier: GPL-3.0-only
// The particle programs' quad tables and colours (particle_instances.hlsl, particle_shapes.hlsl).
#ifndef PARTICLE_QUADS_HLSLI
#define PARTICLE_QUADS_HLSLI

// The quad tables (the game's jpa_pos and jpa_crd) as arithmetic: an indexed constant array is private memory on some
// drivers (Adreno's compiler fails the pipeline). Places: three planes (xy, xz, yz) of nine 50-unit quads, the quad's
// corner c going (u0, v0), (u1, v0), (u1, v1), (u0, v1), u0 = -25 * (k % 3), v0 = 25 * (k / 3).
float3 quad_place(uint i) {
    const uint plane = min(i / 36u, 2u);
    const uint k = (i % 36u) / 4u;
    const uint c = i & 3u;
    const float u = -25.0 * float(k % 3u) + ((c == 1u || c == 2u) ? 50.0 : 0.0);
    const float v = 25.0 * float(k / 3u) - (c >= 2u ? 50.0 : 0.0);
    return plane == 0u ? float3(u, v, 0.0) : (plane == 1u ? float3(u, 0.0, -v) : float3(0.0, v, u));
}

// Coordinates: four quads of one or two repeats each way (s & 1 across, s >> 1 down).
float2 quad_coord(uint i) {
    const uint s = (i / 4u) & 3u;
    const uint c = i & 3u;
    return float2((c == 1u || c == 2u) ? float((s & 1u) + 1u) : 0.0, c >= 2u ? float((s >> 1u) + 1u) : 0.0);
}

// A quad's two triangles: corners 0, 1, 2 and 0, 2, 3. A crossed shape's second quad takes the places 72 on.
uint quad_corner(uint v) {
    return v < 3u ? v : (v == 3u ? 0u : v - 2u);
}

float3 particle_times(uint row, float4 p) {
    return float3(dot(rows[row], p), dot(rows[row + 1u], p), dot(rows[row + 2u], p));
}

float4 particle_color(uint word) {
    return float4(uint4(word >> 24u, word >> 16u, word >> 8u, word) & 255u) / 255.0;
}

#endif
