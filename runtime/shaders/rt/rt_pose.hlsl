// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pose pass (render/rt/rt_pose_pass.h): a skinned mesh's vertices placed once for the frame from the cook's four
// joints and weights a vertex (SKN4) and the frame's joint palette, into the tracer's posed vertex buffer that its
// structure is refitted from. Each vertex:
//   bind   = bind_from_draw[m] * p           (p in its draw matrix's space as the mesh stores it; m its draw matrix)
//   placed = blend_k(w_k, palette[j_k]) * bind (palette[j]: the tracer's world from joint j's bind space)
// where the blend is dual-quaternion skinning (A1.2, galaxy/math/continuous_motion.h dqs_blend, which this follows step
// for step): joints rigid and of one handedness blend as unit dual quaternions with their scales on a line, so a twist
// between joints keeps the limb's volume (the linear blend sum w_k M_k collapses a 180 degree twist to its axis); a set
// not rigid or of mixed handedness keeps the linear blend, exact for what it is. The shading normal goes through the
// blended matrix's inverse transpose (its cofactors: the scale's share falls out when they are normalised), and the
// tangent through the matrix, then laid square to the normal (Gram-Schmidt: the posed frame stays orthonormal). A posed vertex is 20 bytes: the position (3 floats), the normal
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

// ---- Dual-quaternion skinning (continuous_motion.h: dqs_joint, dqs_blend; the same steps and tolerances) ----
static const float kDqsRigidTolerance = 1e-3f;

float4 quat_multiply(float4 p, float4 q) {
    return float4(p.w * q.xyz + q.w * p.xyz + cross(p.xyz, q.xyz), p.w * q.w - dot(p.xyz, q.xyz));
}

// Shepperd: the largest of the four squares first; r[row][col].
float4 quat_from_rotation(float3x3 r) {
    float4 q;
    const float trace = r[0][0] + r[1][1] + r[2][2];
    if (trace > 0.0f) {
        const float s = 0.5f / sqrt(trace + 1.0f);
        q = float4((r[2][1] - r[1][2]) * s, (r[0][2] - r[2][0]) * s, (r[1][0] - r[0][1]) * s, 0.25f / s);
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        const float s = 2.0f * sqrt(max(1.0f + r[0][0] - r[1][1] - r[2][2], 1e-30f));
        q = float4(0.25f * s, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s, (r[2][1] - r[1][2]) / s);
    } else if (r[1][1] > r[2][2]) {
        const float s = 2.0f * sqrt(max(1.0f + r[1][1] - r[0][0] - r[2][2], 1e-30f));
        q = float4((r[0][1] + r[1][0]) / s, 0.25f * s, (r[1][2] + r[2][1]) / s, (r[0][2] - r[2][0]) / s);
    } else {
        const float s = 2.0f * sqrt(max(1.0f + r[2][2] - r[0][0] - r[1][1], 1e-30f));
        q = float4((r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, 0.25f * s, (r[1][0] - r[0][1]) / s);
    }
    return q * rsqrt(max(dot(q, q), 1e-30f));
}

float3x3 rotation_from_quat(float4 q) {
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    return float3x3(1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y - z * w), 2.0f * (x * z + y * w),
                    2.0f * (x * y + z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z - x * w),
                    2.0f * (x * z - y * w), 2.0f * (y * z + x * w), 1.0f - 2.0f * (x * x + y * y));
}

// One joint taken apart: false when its 3x3 part is no rotation times one scale (within the tolerance).
bool dqs_joint(float3x4 m, out float4 real, out float4 dual, out float scale, out bool mirrored) {
    real = float4(0.0f, 0.0f, 0.0f, 1.0f);
    dual = (float4)0;
    scale = 1.0f;
    mirrored = false;
    const float3 c0 = float3(m[0][0], m[1][0], m[2][0]);
    const float3 c1 = float3(m[0][1], m[1][1], m[2][1]);
    const float3 c2 = float3(m[0][2], m[1][2], m[2][2]);
    const float l0 = dot(c0, c0), l1 = dot(c1, c1), l2 = dot(c2, c2);
    const float mean = (l0 + l1 + l2) / 3.0f;
    if (!(mean > 1e-30f)) {
        return false;
    }
    const float tol = kDqsRigidTolerance * mean;
    if (abs(l0 - mean) > tol || abs(l1 - mean) > tol || abs(l2 - mean) > tol || abs(dot(c0, c1)) > tol || abs(dot(c0, c2)) > tol ||
        abs(dot(c1, c2)) > tol) {
        return false;
    }
    mirrored = determinant((float3x3)m) < 0.0f;
    scale = sqrt(mean);
    const float inv = 1.0f / scale;
    const float flip = mirrored ? -1.0f : 1.0f;
    const float3x3 r = float3x3(m[0][0] * inv * flip, m[0][1] * inv, m[0][2] * inv,
                                m[1][0] * inv * flip, m[1][1] * inv, m[1][2] * inv,
                                m[2][0] * inv * flip, m[2][1] * inv, m[2][2] * inv);
    real = quat_from_rotation(r);
    dual = 0.5f * quat_multiply(float4(m[0][3], m[1][3], m[2][3], 0.0f), real);
    return true;
}

// The blend of the vertex's weighted joints as one 3x4 matrix; `linear_blend` is sum w_k M_k (the fallback).
float3x4 dqs_blend(float3x4 joints[4], float weights[4], float3x4 linear_blend) {
    bool any = false, rigid = true, mirrored = false;
    float total = 0.0f, scale = 0.0f;
    float4 sum_real = (float4)0, sum_dual = (float4)0, first = (float4)0;
    [unroll] for (uint k = 0; k < 4u; ++k) {
        if (!(weights[k] > 0.0f) || !rigid) {
            continue;
        }
        float4 real, dual;
        float s;
        bool m;
        if (!dqs_joint(joints[k], real, dual, s, m) || (any && m != mirrored)) {
            rigid = false;
            continue;
        }
        if (!any) {
            first = real;
            mirrored = m;
        } else if (dot(first, real) < 0.0f) {
            real = -real;
            dual = -dual;
        }
        any = true;
        total += weights[k];
        scale += weights[k] * s;
        sum_real += weights[k] * real;
        sum_dual += weights[k] * dual;
    }
    const float len = sqrt(dot(sum_real, sum_real));
    if (!any || !rigid || !(len > 1e-30f)) {
        return linear_blend;
    }
    const float4 real = sum_real / len;
    const float4 dual = sum_dual / len;
    const float4 t = quat_multiply(dual, float4(-real.xyz, real.w));
    const float3x3 r = rotation_from_quat(real);
    const float flip = mirrored ? -1.0f : 1.0f;
    return float3x4(r[0][0] * scale * flip, r[0][1] * scale, r[0][2] * scale, 2.0f * t.x * total,
                    r[1][0] * scale * flip, r[1][1] * scale, r[1][2] * scale, 2.0f * t.y * total,
                    r[2][0] * scale * flip, r[2][1] * scale, r[2][2] * scale, 2.0f * t.z * total);
}

// A tangent square to its normal at unit length (continuous_motion.h orthonormal_tangent); along the normal or of no
// length, the unit vector square to n nearest the x axis.
float3 orthonormal_tangent(float3 n, float3 t) {
    t -= dot(n, t) * n;
    if (!(dot(t, t) > 1e-12f) || !all(numbers(uint4(asuint(t), 0u)))) {
        const float3 axis = abs(n.x) < 0.9f ? float3(1.0f, 0.0f, 0.0f) : float3(0.0f, 1.0f, 0.0f);
        t = axis - dot(n, axis) * n;
    }
    return normalize(t);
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
    float3x4 linear_blend = (float3x4)0;
    float3x4 palette[4];
    [unroll] for (uint k = 0; k < 4u; ++k) {
        palette[k] = (float3x4)0;
        if (weights[k] > 0.0f) {
            const uint at = g_tables_at.x + min(joints[k], max(g_count.y, 1u) - 1u) * 48u;
            placeable = placeable && joints[k] < g_count.y && entry_numbers(at);
            palette[k] = entry(at);
            linear_blend += weights[k] * palette[k];
        }
    }
    // Dual quaternions where the joints are rigid and of one handedness (a joint not a number made the vertex
    // unplaceable above: its blend is never read).
    const float3x4 blended = placeable ? dqs_blend(palette, weights, linear_blend) : linear_blend;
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
        t = orthonormal_tangent(n, all(numbers(uint4(asuint(t), 0u))) ? t : float3(1.0f, 0.0f, 0.0f));
        tangent_word = (oct_encode(t) & ~0x10000u) | (sign < 0.0f ? 0x10000u : 0u);
    }
    const uint out_at = g_at.w + v * kPosedBytes;
    g_out.Store3(out_at, placeable ? asuint(placed) : uint3(0u, 0u, 0u));
    g_out.Store2(out_at + 12u, uint2(oct_encode(n), tangent_word));
}
