// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What every pass of the tracer binds, by register (rt_backend.h PassBinds; the same numbers on every back end):
//   t0       the scene: every instance of the frame, in the scene camera's eye space
//   t1-t4    buffers of the renderer's
//   t5-t8    textures of the renderer's
//   t9-t20   images of the tracer's, read
//   t21-t29  the mesh memory: eight arenas, then the frame's rows
//   t32-t35  the sea's images, read (rt_sea.hlsli): its shift, its slopes, the ripples (arrays), the beds
//   t36-t42  more images of the tracer's, read, by a pass that asks for more than twelve
//   t30-t31  the SHaRC radiance cache, read: t30 g_sharc_hash_read (the keys), t31 g_sharc_data_read (the cells)
//   t0 up in space1, s0: every texture of the renderer's, and one sampler
//   u0-u7    images of the tracer's, written
//   u8       the counters; u9 a buffer of the tracer's, written
//   u10-u11  the SHaRC radiance cache, written: u10 g_sharc_hash_rw, u11 g_sharc_data_rw
//   b0       the frame's constants (rt_frame.hlsli), or the pass's where it has its own; b1 the pass's (rt_frame.hlsli)
// A written image names its format for Vulkan (RT_FORMAT), which Direct3D 12 takes from the view.
//
// Vulkan: dxc is given -fvk-t-shift 0, -fvk-s-shift 100, -fvk-u-shift 200, -fvk-b-shift 300 (every space), so a register
// keeps its number within its kind: t30 is binding 30, u10 binding 210, b1 binding 301. The shift scheme is the shader
// lane's compile rule; the set layout of vk/rt_vk_backend.cpp names the same numbers. Metal: the translated shaders take
// the same registers as argument indices (mtl/rt_mtl_backend.mm).
//
// SHaRC (spec 2.2). A key is two uint32 halves (a uint2 in the hash buffer), a cell four uint32 (summed radiance rgb as
// fixed point and the sample count), and every update is a 32-bit InterlockedAdd or InterlockedCompareExchange: no
// 64-bit atomic is needed on any API. The four resources are declared only where a shader asks for them
// (define NEBULA_RT_SHARC before including this file), so a pass that does not use the cache binds and declares nothing.
#ifndef NEBULA_RT_BINDINGS_HLSLI
#define NEBULA_RT_BINDINGS_HLSLI

#if defined(NEBULA_VULKAN)
#define RT_FORMAT(name) [[vk::image_format(#name)]]
#else
#define RT_FORMAT(name)
#endif

#if defined(NEBULA_RT_SHARC)
ByteAddressBuffer g_sharc_hash_read : register(t30);      // 2^19 slots of a uint2 key (4 MB)
ByteAddressBuffer g_sharc_data_read : register(t31);      // 2^19 cells of a uint4, then as many of their direct light (16 MB)
RWByteAddressBuffer g_sharc_hash_rw : register(u10);      // the keys of the table this pass writes: never the one at t30
RWByteAddressBuffer g_sharc_data_rw : register(u11);      // the cells of the table this pass writes: never the one at t31
static const uint kSharcCells = 524288u;                  // rt_backend.h kSharcCells
#endif

// Instance masks (rt_scene.h).
static const uint kMaskOpaque = 1u;  // every opaque draw; alone: a glowing line, seen and in no light's way
static const uint kMaskBlended = 2u;
static const uint kMaskParticles = 4u;  // the frame's particles (one instance, rt_walk.cpp): mirror_sprites alone asks for them
static const uint kMaskSolid = 8u;
static const uint kMaskGlow = 16u;  // a glowing body: the rays that see and the sun's shadow rays meet it, the lamps' pass it
static const uint kMaskCutout = 32u;
static const uint kMaskSky = 64u;
static const uint kMaskWater = 128u;  // water, beside kMaskBlended: a ray that looks for water alone asks this and meets no glass, shell or decal
// What a ray that sees meets of the opaque draws.
static const uint kMaskSeen = kMaskOpaque | kMaskSolid | kMaskCutout | kMaskGlow;
// Every draw's bit, the particles' not: a ray that meets whatever a draw left asks this, never 0xFF (rt_scene.h kMaskDraws).
static const uint kMaskDraws = 0xFFu & ~kMaskParticles;
// What an instance is (rt_scene.h), read back at a hit: bits kItemBits-23 of its id (rt_hit_kind).
static const uint kKindCutout = 1u;
static const uint kKindClipped = 2u;  // a map part its clip areas show (rt_scene.h)
static const uint kKindCard = 4u;     // a billboard's sun card: the sun pass's ray from that billboard passes it
// An instance's id at a hit (Candidate/CommittedInstanceID; rt_scene.h Instance::id_mask): the frame's item below
// kItemBits, its kind above, to bit 23. The one per-instance field all three APIs' ray queries read (Metal: userID).
static const uint kItemBits = 21u;
uint rt_hit_item(uint id) {
    return id & ((1u << kItemBits) - 1u);
}
uint rt_hit_kind(uint id) {
    return id >> kItemBits;
}

// The scene camera as a pass reads it (RtView, the occlusion's constants): `ray` gives a pixel's eye ray at distance 1
// (x = px * ray.x + ray.y, y = py * ray.z + ray.w, z = -1), `depth` turns the depth target's value into eye z
// (z_scale, z_offset, min_depth, max_depth).
float3 rt_eye_ray(float4 ray, float2 pixel) {
    return float3(pixel.x * ray.x + ray.y, pixel.y * ray.z + ray.w, -1.0f);
}

float rt_eye_z(float4 depth_terms, float depth) {
    const float ndc = (depth - depth_terms.z) / max(depth_terms.w - depth_terms.z, 1e-7f);
    return -depth_terms.y / (ndc + depth_terms.x);
}

bool rt_far(float4 depth_terms, float depth) {
    return depth <= depth_terms.z + 1e-6f;
}

// A unit normal on the octahedral map, whole (S.normal's two pairs), and back.
float2 rt_oct(float3 n) {
    const float3 a = n / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6f);
    return a.z >= 0.0f ? a.xy : (1.0f - abs(a.yx)) * float2(a.x >= 0.0f ? 1.0f : -1.0f, a.y >= 0.0f ? 1.0f : -1.0f);
}

float3 rt_unoct(float2 o) {
    float3 n = float3(o, 1.0f - abs(o.x) - abs(o.y));
    const float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0f ? -t : t, n.y >= 0.0f ? -t : t);
    return normalize(n);
}

// A unit normal as one half float (the filters' guide carries it): its place on the octahedral map, 240 steps by 256 (under
// 1.5 degrees apart), as the bits of a half that is neither 0 ("no surface") nor too small nor too large to be kept whole.
static const float kRtPackAcross = 239.0f, kRtPackDown = 255.0f;
float rt_pack_normal(float3 n) {
    const float2 o = saturate(rt_oct(n) * 0.5f + 0.5f);
    const uint code = uint(o.x * kRtPackAcross + 0.5f) * 256u + uint(o.y * kRtPackDown + 0.5f);
    return f16tof32((code & 1u) << 15u | (0x400u + (code >> 1u)));
}

float3 rt_unpack_normal(float packed) {
    const uint bits = f32tof16(packed);
    const uint code = ((bits & 0x7FFFu) - 0x400u) << 1u | bits >> 15u;
    return rt_unoct(float2(float(code >> 8u & 255u) / kRtPackAcross, float(code & 255u) / kRtPackDown) * 2.0f - 1.0f);
}

uint rt_hash(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

#endif
