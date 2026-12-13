// SPDX-License-Identifier: GPL-3.0-only
// The pose pass (render/rt/rt_pose_pass.h): a skinned mesh's vertices placed once for the frame from the cook's four
// joints and weights a vertex (SKN4) and the frame's joint palette, into the tracer's posed vertex buffer that its
// structure is refitted from. Each vertex:
//   bind   = bind_from_draw[m] * p           (p in its draw matrix's space as the mesh stores it; m its draw matrix)
//   placed = sum_k w_k * palette[j_k] * bind (palette[j]: the tracer's world from joint j's bind space)
// and its shading normal and tangent through the same blended matrix's inverse transpose (its cofactors: the scale's
// share falls out when they are normalised). A posed vertex is 20 bytes: the position (3 floats), the normal
// octahedral (2 snorm16), the tangent octahedral (2 snorm16, the low bit of the second its sign: set for -1).
// The vertex count, the palette and the outputs' place come from the pass's constants; nothing of the pose passes
// through the CPU but the palette.

ByteAddressBuffer g_positions : register(t1);   // three floats a vertex
ByteAddressBuffer g_matrices : register(t2);    // one uint a vertex: its draw matrix (the positions stand in without)
ByteAddressBuffer g_attributes : register(t3);  // stream 1: the normal's three floats at 0, kAttributeBytes a vertex
ByteAddressBuffer g_tables : register(t4);      // the palette (48 bytes a joint), then bind_from_draw (48 a draw matrix)
ByteAddressBuffer g_streams : register(t30);    // the mesh's pose streams: SKN4 (16 bytes a vertex), TANG, BNRM (8 each)
RWByteAddressBuffer g_out : register(u9);       // the posed vertices, kPosedBytes each

static const uint kAttributeBytes = 24u;
static const uint kPosedBytes = 20u;
static const uint kHasTangents = 1u, kHasBentNormals = 2u, kOneMatrix = 4u;

cbuffer PoseConstants : register(b0) {
    uint4 g_at;      // bytes: the first position (t1), the first matrix (t2), the first attribute (t3), the first output (u9)
    uint4 g_count;   // x: vertices; y: joints in the palette; z: draw matrices in the table; w: kHas* | kOneMatrix
    uint4 g_tables_at;  // bytes: the palette in t4, the draw table in t4, the tangents in t30, the bent normals in t30
};

// Whether each of four floats, by its bits, is a number (rt_skin.hlsl numbers: a bit test no driver folds).
bool4 numbers(uint4 bits) { return (bits & 0x7F800000u) != 0x7F800000u; }

float3x4 entry(uint at) {
    return float3x4(asfloat(g_tables.Load4(at)), asfloat(g_tables.Load4(at + 16u)), asfloat(g_tables.Load4(at + 32u)));
}

bool entry_numbers(uint at) {
    return all(numbers(g_tables.Load4(at))) && all(numbers(g_tables.Load4(at + 16u))) && all(numbers(g_tables.Load4(at + 32u)));
}

float3 snorm3(uint2 words) {
    const int x = int(words.x << 16u) >> 16, y = int(words.x) >> 16, z = int(words.y << 16u) >> 16;
    return max(float3(x, y, z) / 32767.0f, -1.0f);
}

// Octahedral encoding of a unit vector (Cigolle et al. 2014), 2 snorm16 in one uint.
uint oct_encode(float3 n) {
    n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-20f);
    float2 e = n.z >= 0.0f ? n.xy : (1.0f - abs(n.yx)) * float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
    const int2 q = int2(round(clamp(e, -1.0f, 1.0f) * 32767.0f));
    return (uint(q.x) & 0xFFFFu) | (uint(q.y) << 16u);
}

// The cofactor matrix of the 3x3 part: the inverse transpose up to the determinant's scale (and its sign, kept so a
// mirroring pose turns the normal with the faces).
float3x3 cofactors(float3x3 m) {
    return float3x3(cross(m[1], m[2]), cross(m[2], m[0]), cross(m[0], m[1]));
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_count.x) {
        return;
    }
    const uint v = id.x;
    const uint3 position_bits = g_positions.Load3(g_at.x + v * 12u);
    const uint draw = (g_count.w & kOneMatrix) != 0u ? 0u : g_matrices.Load(g_at.y + v * 4u);
    const uint4 skin = g_streams.Load4(v * 16u);
    const uint joints[4] = {skin.x & 0xFFFFu, skin.x >> 16u, skin.y & 0xFFFFu, skin.y >> 16u};
    const float weights[4] = {float(skin.z & 0xFFFFu) / 65535.0f, float(skin.z >> 16u) / 65535.0f, float(skin.w & 0xFFFFu) / 65535.0f,
                              float(skin.w >> 16u) / 65535.0f};
    // A vertex its inputs cannot place (a draw matrix or joint past its table, a NaN or infinite input) goes to the
    // tracer's origin, as rt_skin.hlsl's do: a triangle of three is a point, active and never met.
    bool placeable = draw < g_count.z && all(numbers(uint4(position_bits, 0u)));
    const uint bind_at = g_tables_at.y + min(draw, max(g_count.z, 1u) - 1u) * 48u;
    placeable = placeable && entry_numbers(bind_at);
    float3x4 blended = (float3x4)0;
    [unroll] for (uint k = 0; k < 4u; ++k) {
        if (weights[k] > 0.0f) {
            const uint at = g_tables_at.x + min(joints[k], max(g_count.y, 1u) - 1u) * 48u;
            placeable = placeable && joints[k] < g_count.y && entry_numbers(at);
            blended += weights[k] * entry(at);
        }
    }
    const float3x4 bind_from_draw = entry(bind_at);
    const float3 bind = mul(bind_from_draw, float4(asfloat(position_bits), 1.0f));
    const float3 placed = mul(blended, float4(bind, 1.0f));
    placeable = placeable && all(numbers(uint4(asuint(placed), 0u)));

    // The shading frame: the bent normal where the cook gave one, else the mesh's own; the tangent where it gave one.
    float3 normal;
    if ((g_count.w & kHasBentNormals) != 0u) {
        normal = snorm3(g_streams.Load2(g_tables_at.w + v * 8u));
    } else {
        normal = asfloat(g_attributes.Load3(g_at.z + v * kAttributeBytes));
    }
    const float3x3 normal_from_draw = mul(cofactors((float3x3)blended), cofactors((float3x3)bind_from_draw));
    float3 n = mul(normal_from_draw, normal);
    n = all(numbers(uint4(asuint(n), 0u))) && dot(n, n) > 1e-30f ? normalize(n) : float3(0.0f, 0.0f, 1.0f);
    uint tangent_word = 0u;
    if ((g_count.w & kHasTangents) != 0u) {
        const uint2 words = g_streams.Load2(g_tables_at.z + v * 8u);
        const float3 t_draw = snorm3(words);
        const float sign = (int(words.y) >> 16) < 0 ? -1.0f : 1.0f;
        float3 t = mul((float3x3)blended, mul((float3x3)bind_from_draw, t_draw));
        t = all(numbers(uint4(asuint(t), 0u))) && dot(t, t) > 1e-30f ? normalize(t) : float3(1.0f, 0.0f, 0.0f);
        tangent_word = (oct_encode(t) & ~0x10000u) | (sign < 0.0f ? 0x10000u : 0u);
    }
    const uint out_at = g_at.w + v * kPosedBytes;
    g_out.Store3(out_at, placeable ? asuint(placed) : uint3(0u, 0u, 0u));
    g_out.Store2(out_at + 12u, uint2(oct_encode(n), tangent_word));
}
