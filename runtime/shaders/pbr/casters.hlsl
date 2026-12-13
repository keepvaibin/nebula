// SPDX-License-Identifier: GPL-3.0-only
// What throws a shadow, into one of the sun's maps or one side of a lamp's: the tracer's own meshes by the tracer's own
// items (rt/rt_bindings.hlsli: b0, t1, t21 to t29, the textures of space 1), so that the two pictures' shadows are of one
// scene, at one pose, with one set of holes. No vertex buffer is bound: `corner` reads the mesh by the vertex's number.
// `holes` is bound for a cut-out or a clipped part alone, and writes nothing: a leaf's clear texels throw no shadow.
#include "../rt/rt_shade.hlsli"

struct PbrCasterDraw {
    float4 clip[4];     // the map's rows, from the eye's space
    uint item;
};
#if defined(NEBULA_VULKAN)
[[vk::push_constant]] PbrCasterDraw draw_;
#else
ConstantBuffer<PbrCasterDraw> draw_ : register(b2);
#endif

struct PbrCasterCorner {
    float4 at : SV_Position;
    float3 place : PLACE;   // the eye's space
    float2 uv : UV;         // the mesh's first coordinate
};

PbrCasterCorner corner(uint number : SV_VertexID) {
    const uint at = g_at.x + draw_.item * kItemBytes;
    const uint4 w0 = g_items.Load4(at), w1 = g_items.Load4(at + 16u);
    const uint stream = g_items.Load(at + 40u);
    const uint3 vertex = rt_vertices(w0, w1, number / 3u);
    const uint k = number % 3u, n = k == 0u ? vertex.x : k == 1u ? vertex.y : vertex.z;
    const uint arena = w0.z, base = mesh_at(arena);
    const uint own_at = base + w1.z + n * 12u, head_at = base + w0.w + n * 24u, gain_at = head_at;
    const uint matrix_at = stream != 0u ? base + stream - 1u + n * 4u : head_at;
    RtVertexWords v;
    RT_OF_ARENA(arena, RT_READ_VERTEX)
    const uint row = mesh_at(8u) + w1.w * 16u + (stream != 0u ? v.matrix_ : 0u) * 96u;
    const float4 p = float4(v.own, 1.0f);
    PbrCasterCorner c;
    c.place = float3(dot(asfloat(g_rows.Load4(row)), p), dot(asfloat(g_rows.Load4(row + 16u)), p), dot(asfloat(g_rows.Load4(row + 32u)), p));
    const float4 e = float4(c.place, 1.0f);
    c.at = float4(dot(draw_.clip[0], e), dot(draw_.clip[1], e), dot(draw_.clip[2], e), dot(draw_.clip[3], e));
    c.uv = v.uv;
    return c;
}

// The rule of the tracer's shadow rays (rt_common.hlsli cutout_there).
void holes(PbrCasterCorner c) {
    const uint at = g_at.x + draw_.item * kItemBytes;
    const uint flags = g_items.Load(at + 4u);
    const uint2 map = g_items.Load2(at + 32u);
    const bool clipped = (flags & kItemClipped) != 0u, tested = (flags & kItemAlphaTested) != 0u || !clipped;
    bool there = !clipped || clip_shows(c.place);
    if (map.x == 0xFFFFFFFFu) {
        there = there && clipped;   // a sheet whose holes cannot be read throws no shadow rather than a solid one
    } else if (tested) {
        float stretch;
        there = there && g_textures[map.x].SampleLevel(g_wrap, rt_base_coordinate(at, c.uv, stretch), 0.0f).a >= asfloat(map.y);
    }
    if (!there) {
        discard;
    }
}
