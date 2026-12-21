// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The scene's instances, written on the graphics card from the frame's rows (core/rt_walk.cpp RtWalk::frame): each
// instance's transform is the first three rows of its draw matrix, as the compose pass made them for the draws (the
// scene camera's eye from the mesh's own space), so the tracer places a mesh exactly where the frame draws it and the CPU
// holds no pose. One thread an instance, into the 64-byte layout Direct3D 12 and Vulkan share (rt_scene.h Instance); the
// top-level structure is built from this buffer next.
#include "rt_bindings.hlsli"

// 32 bytes an instance (rt_scene.h PlacedInstance): its rows' first byte in g_rows, its id and mask word, its flags
// word (high 8 bits, without the turn of a one-sided draw), which faces its draw shows (0 both, 1 front, 2 back), its
// structure's address (two uints), where its transform is from (0 its rows, 1 the view: a skinned draw, its vertices
// posed in the world's space by rt_skin.hlsl; 2 the view by a translation, its first word then the translation's index
// among the float4s after the instances: the water's snapped rings, rt_scene.h kPlaceFromViewAt), and its marks
// (kPlacedMirrorView). What it writes is in the back end's form (g_form.x, rt_backend.h InstanceForm): Direct3D 12's and
// Vulkan's 64-byte rows, or Metal's 72-byte indirect descriptor.
ByteAddressBuffer g_placed : register(t1);
ByteAddressBuffer g_rows : register(t29);
RWByteAddressBuffer g_out : register(u9);

cbuffer InstanceConstants : register(b0) {
    uint4 g_count;    // x: instances; y: g_placed's first byte; z: g_rows' first byte in its view; w: g_out's first byte
    float4 g_view[3]; // the scene camera's eye from the world: the transform of an instance placed from the view
    uint4 g_form;     // x: 0 the rows (rt_scene.h Instance), 1 Metal's indirect descriptor
};

// rt_scene.h's instance flags (the same bits in both APIs).
static const uint kInstanceNoCull = 1u, kInstanceFlip = 2u, kInstanceNotOpaque = 8u;
// Metal's instance options for them (MTLAccelerationStructureInstanceOptions, mtl/rt_mtl_backend.mm options_of).
static const uint kMetalDisableTriangleCulling = 1u, kMetalFrontFacingCounterClockwise = 2u, kMetalNonOpaque = 8u;
static const uint kFormMetalIndirect = 1u;
// rt_scene.h's placed marks (PlacedInstance::spare). kPlacedMirrorView: the draw was made for the game's own mirror
// view, the console's reflection copy (the inverted Mario under Freezeflame's ice, drawn by the mirror camera into the
// texture the ice once showed): the traced ice reflects the real Mario, so the copy is no part of the scene. Kept in the
// list (every index stays) under mask 0, which no ray takes.
static const uint kPlacedMirrorView = 1u;

// Whether each of four floats, by its bits, is a number (rt_skin.hlsl numbers: a float test may be folded to true).
bool4 numbers(uint4 bits) { return (bits & 0x7F800000u) != 0x7F800000u; }

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_count.x) {
        return;
    }
    const uint at = g_count.y + id.x * 32u;
    const uint4 head = g_placed.Load4(at);        // rows' byte, id and mask, flags, faces
    const uint4 tail = g_placed.Load4(at + 16u);  // structure (two uints), from, marks
    const uint2 structure = tail.xy;
    const uint row = g_count.z + head.x;
    uint4 r0, r1, r2;
    if (tail.z == 1u) {
        r0 = asuint(g_view[0]);
        r1 = asuint(g_view[1]);
        r2 = asuint(g_view[2]);
    } else if (tail.z == 2u) {
        // The view by the translation T: each row's xyz kept, its w moved by the row's xyz dotted with T.
        const float3 t = asfloat(g_placed.Load3(g_count.y + g_count.x * 32u + head.x * 16u));
        r0 = asuint(float4(g_view[0].xyz, g_view[0].w + dot(g_view[0].xyz, t)));
        r1 = asuint(float4(g_view[1].xyz, g_view[1].w + dot(g_view[1].xyz, t)));
        r2 = asuint(float4(g_view[2].xyz, g_view[2].w + dot(g_view[2].xyz, t)));
    } else {
        r0 = g_rows.Load4(row);
        r1 = g_rows.Load4(row + 16u);
        r2 = g_rows.Load4(row + 32u);
    }
    uint id_mask = head.y;
    uint flags = head.z;
    if ((tail.w & kPlacedMirrorView) != 0u) {
        id_mask &= 0x00FFFFFFu;  // the console's mirror copy: no ray meets it
    }
    // A transform that is not finite means nothing to the build and spoils its bounds (rt_scene.cpp Scene::add): the
    // instance keeps its place at the identity under mask 0, which no ray takes.
    if (!all(numbers(r0)) || !all(numbers(r1)) || !all(numbers(r2))) {
        r0 = asuint(float4(1.0f, 0.0f, 0.0f, 0.0f));
        r1 = asuint(float4(0.0f, 1.0f, 0.0f, 0.0f));
        r2 = asuint(float4(0.0f, 0.0f, 1.0f, 0.0f));
        id_mask &= 0x00FFFFFFu;
    } else {
        // The faces it shows are its triangles' front where the matrix keeps their turn, their back where it mirrors
        // them (rt_scene.cpp Scene::add, the same test on the CPU's rows before). A draw of both faces keeps
        // kInstanceNoCull, its front the draw's front all the same (a character's own-body test reads it).
        const float3 a = asfloat(r0.xyz), b = asfloat(r1.xyz), c = asfloat(r2.xyz);
        const float det = a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x);
        const uint turn = (det > 0.0f) == (head.w != 2u) ? kInstanceFlip : 0u;
        flags = head.w != 0u ? (flags & ~(kInstanceNoCull << 24u)) | turn << 24u : flags | turn << 24u;
    }
    if (g_form.x == kFormMetalIndirect) {
        // MTLIndirectAccelerationStructureInstanceDescriptor: the matrix by columns (four of three floats), the options,
        // the mask, no intersection function, the item in userID (as InstanceID), the structure by its resource id.
        const uint f = flags >> 24u;
        const uint options = ((f & kInstanceNoCull) != 0u ? kMetalDisableTriangleCulling : 0u) |
                             ((f & kInstanceFlip) != 0u ? kMetalFrontFacingCounterClockwise : 0u) |
                             ((f & kInstanceNotOpaque) != 0u ? kMetalNonOpaque : 0u);
        const uint at = g_count.w + id.x * 72u;
        g_out.Store4(at, uint4(r0.x, r1.x, r2.x, r0.y));
        g_out.Store4(at + 16u, uint4(r1.y, r2.y, r0.z, r1.z));
        g_out.Store4(at + 32u, uint4(r2.z, r0.w, r1.w, r2.w));
        g_out.Store4(at + 48u, uint4(options, id_mask >> 24u, 0u, id_mask & 0x00FFFFFFu));
        g_out.Store2(at + 64u, structure);
        return;
    }
    const uint out_at = g_count.w + id.x * 64u;
    g_out.Store4(out_at, r0);
    g_out.Store4(out_at + 16u, r1);
    g_out.Store4(out_at + 32u, r2);
    g_out.Store4(out_at + 48u, uint4(id_mask, flags, structure.x, structure.y));
}
