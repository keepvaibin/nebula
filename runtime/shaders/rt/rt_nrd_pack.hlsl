// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// This frame's rays as the built-in denoiser takes them (render/rt/rt_nrd_pass.h; the forms: rt_nrd_words.hlsli):
//   the depth, the way off along the eye's axis, under 0 as the eye's space has it; the sky far past the denoised range;
//   the world's normal, the roughness of the sharper of a face's own lobe and its coat's (rt_lobe.hlsli), and what it is made of (nrd_kind);
//   the motion: a pixel's step to its place in the frame before, and how much farther off it stood then. A body that keeps its distance from an eye that moves
//     loses its history without that third number;
//   the light on the body, the lamps' and the bounce's in one, and what the faces see, the reflections and the lamps' highlights in one, each with how far off what
//     brings it stands, by how much of the light each is (rt_fused_hit). A face no ray was cast for (too rough, too dim) sees what the body sees;
//   how far the history is to be trusted: whole but where a mirror's ray met a thing that changes by itself (a flame, a screen), the less so the rougher the mirror,
//     or the pixel's own thing does.
// Where half the pixels are traced (g_pass.y 1) the two lights lie side by side in the left half of their pictures: the body's of the pixels whose (x ^ y ^ frame) & 1 is
// 0, the faces' of the others, each at half its pixel's place across. The reflections' rays are cast at the others too (rt_reflect_trace.hlsl); the lamps' highlights,
// cast beside the body's light, come from the pixels beside. A signal the board left out at a pixel that asks for it is the mean of the nearest that has it on the
// pixel's own surface (by item, facing and plane), of its item where none is.
// Pass constants: g_pass.w bit 0 the lamps' rays ran (t9, t10), 1 the bounce's (t11), 2 the reflections' (t12, t14); g_pass.y 1 the board; g_pass.z 1 the bounce at one
// pixel in four (rt_indirect_ray.hlsli gi_pixel).
#include "rt_denoise_common.hlsli"
#include "rt_lobe.hlsli"
#include "rt_nrd_words.hlsli"

Texture2D<float4> g_lamps : register(t9);      // rgb D, a its way; -1 no ray this frame, in each
Texture2D<float4> g_shine : register(t10);     // rgb the lamps' highlights over what the surface mirrors
Texture2D<float4> g_bounce : register(t11);    // rgb I
Texture2D<float4> g_mirror : register(t12);    // rgb R; a 0: no lobe a ray was cast for
Texture2D<float4> g_guide : register(t13);
Texture2D<float4> g_hit_info : register(t14);  // rt_reflect.hlsl ReflectHitInfo
Texture2D<float4> g_normals : register(t15);
Texture2D<float4> g_material : register(t16);
Texture2D<float4> g_motion : register(t17);
RT_FORMAT(r32f) RWTexture2D<float> g_view_z : register(u0);
RT_FORMAT(rgb10a2) RWTexture2D<float4> g_surface : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse : register(u2);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular : register(u3);
RT_FORMAT(r8) RWTexture2D<float> g_diffuse_trust : register(u4);
RT_FORMAT(r8) RWTexture2D<float> g_specular_trust : register(u5);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_move : register(u6);

static const float kNrdChanging = 0.3f;  // the trust in a history of what changes by itself
// A face this rough shows no picture a change could be seen in: which of its rays meet the thing is chance, and a trust that follows chance keeps no history at all.
static const float kNrdWide = 0.25f;
static const float kNowhere = 60000.0f;  // pixels: no place in the frame before

// What a pixel is made of, by kinds whose light the denoiser never mixes: a body, metal, a body under a coat, and what shows itself and takes none.
uint nrd_kind(int2 pixel, float4 material) {
    return rt_takes_none(material.b) ? 3u : material.g >= 0.5f ? 1u : rt_lobe_coat(pixel) != 0u ? 2u : 0u;
}

// What the rays about a pixel bring it: its own where it has one, else those beside it. a under 0: none has any.
struct Beside {
    int2 pixel, size;
    float4 guide;
    float3 normal, place;
    float room;
};
void beside_add(Beside b, int2 by, float4 ray, inout float4 own, inout float2 own_count, inout float4 item, inout float2 item_count) {
    const int2 at = b.pixel + by;
    const float4 theirs = g_guide.Load(int3(at, 0));
    if (denoise_same_item(b.guide, theirs)) {
        const float share = 1.0f / float(dot(by, by));
        const float4 light = float4(max(rt_finite(ray.rgb), 0.0f), ray.a) * share;
        item += light;
        item_count += float2(share, 1.0f);
        if (dot(rt_unpack_normal(theirs.a), b.normal) >= kRtSameFacing && abs(dot(denoise_place(at, theirs.r) - b.place, b.normal)) < b.room) {
            own += light;
            own_count += float2(share, 1.0f);
        }
    }
}
// The `k`th of the six places whose rays stand for a pixel's: of the four beside it, or of the bounce's in the pixel's row and the two about it.
bool beside_place(int2 pixel, bool quarter, int k, out int2 by) {
    if (!quarter) {
        by = k == 0 ? int2(-1, 0) : k == 1 ? int2(1, 0) : k == 2 ? int2(0, -1) : int2(0, 1);
        return k < 4;
    }
    static const uint kTurns[4] = {0u, 2u, 1u, 3u};  // (gi_pixel's)
    const int down = k / 2 - 1;
    const uint column = (kTurns[g_more.y & 3u] + 2u * uint(pixel.y + down + 4)) & 3u;
    by = int2(int((column + 6u - (uint(pixel.x) & 3u)) & 3u) - 2 + 4 * (k & 1), down);
    return by.x <= 2;
}
// `least` the smallest a of a ray that counts: 0, and over 0 for the reflections, whose 0 says that no ray was cast for the face.
float4 beside_ray(Texture2D<float4> rays, Beside b, bool quarter, float least) {
    float4 ray = rays.Load(int3(b.pixel, 0));
    [branch] if (ray.a < 0.0f) {
        float4 own = float4(0.0f, 0.0f, 0.0f, 0.0f), item = own;
        float2 own_count = float2(0.0f, 0.0f), item_count = own_count;
        [loop] for (int k = 0; k < 6; ++k) {
            int2 by;
            if (beside_place(b.pixel, quarter, k, by) && all(b.pixel + by >= 0) && all(b.pixel + by < b.size)) {
                const float4 theirs = rays.Load(int3(b.pixel + by, 0));
                if (theirs.a >= least) {
                    beside_add(b, by, theirs, own, own_count, item, item_count);
                }
            }
        }
        ray = own_count.y > 0.0f ? own / own_count.x : item_count.y > 0.0f ? item / item_count.x : float4(0.0f, 0.0f, 0.0f, -1.0f);
    }
    return float4(max(rt_finite(ray.rgb), 0.0f), ray.a);
}

// What part of the mirrors' rays at the pixel, or beside it where it has none, met a thing that changes by itself.
float changing_share(int2 pixel, int2 size) {
    float met = 0.0f, asked = 0.0f;
    const bool own = g_mirror.Load(int3(pixel, 0)).a >= 0.0f;
    [loop] for (int k = own ? 4 : 0; k < (own ? 5 : 4); ++k) {
        const int2 at = pixel + (k == 0 ? int2(-1, 0) : k == 1 ? int2(1, 0) : k == 2 ? int2(0, -1) : k == 3 ? int2(0, 1) : int2(0, 0));
        if (all(at >= 0) && all(at < size) && g_mirror.Load(int3(at, 0)).a > 0.0f) {
            met += rt_met_changes(g_hit_info.Load(int3(at, 0)).z) ? 1.0f : 0.0f;
            asked += 1.0f;
        }
    }
    return met / max(asked, 1.0f);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_view_z.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy), size = int2(width, height);
    const int3 here = int3(pixel, 0);
    const bool board = g_pass.y != 0u;
    const bool faces_turn = ((id.x ^ id.y ^ g_more.y) & 1u) != 0u;  // on the board: the pixel is one of the faces' light, not of the body's
    const uint2 to = board ? uint2(id.x >> 1u, id.y) : id.xy;
    const float4 guide = g_guide.Load(here);
    float view_z = kNrdSkyZ;
    float4 surface = nrd_surface(float3(0.0f, 0.0f, 1.0f), 1.0f, 0u), diffuse = float4(0.0f, 0.0f, 0.0f, 0.0f), specular = diffuse, move = diffuse;
    float diffuse_trust = 1.0f, specular_trust = 1.0f;
    [branch] if (guide.a != 0.0f) {
        const float4 material = g_material.Load(here), motion = g_motion.Load(here);
        const float rough = rt_lobe_rough(pixel, material.r);
        const float3 flat_ = rt_unpack_normal(guide.a), smooth_ = rt_unoct(g_normals.Load(here).rg);
        const float3 n = dot(smooth_, rt_eye_ray(g_ray, float2(pixel) + 0.5f)) < 0.0f ? smooth_ : flat_;
        view_z = -guide.r;
        surface = nrd_surface(normalize(float3(dot(g_world_from_eye[0].xyz, n), dot(g_world_from_eye[1].xyz, n), dot(g_world_from_eye[2].xyz, n))), rough, nrd_kind(pixel, material));
        move = motion.z > 0.0f ? float4(motion.xy, motion.z - guide.r, 0.0f) : float4(kNowhere, kNowhere, 0.0f, 0.0f);
        [branch] if (!rt_takes_none(material.b)) {
            Beside b;
            b.pixel = pixel;
            b.size = size;
            b.guide = guide;
            b.normal = flat_;
            b.place = denoise_place(pixel, guide.r);
            b.room = 0.003f * guide.r + 1.0f;
            const bool lamps = (g_pass.w & 1u) != 0u, bounces = (g_pass.w & 2u) != 0u, mirrors = (g_pass.w & 4u) != 0u;
            const bool asks_body = !board || !faces_turn, asks_faces = !board || faces_turn;
            const float4 mirrored = asks_faces && mirrors ? beside_ray(g_mirror, b, false, 1.0e-6f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
            // The bounce: the body's, and the faces' where no ray was cast for them. Where none is near, the open sky's light.
            float4 bounce = float4(max(g_sky_light.rgb, 0.0f), kNoOccluder);
            [branch] if (bounces && (asks_body || mirrored.a <= 0.0f)) {
                const float4 near = beside_ray(g_bounce, b, g_pass.z != 0u, 0.0f);
                bounce = near.a >= 0.0f ? near : bounce;
            }
            [branch] if (asks_body) {
                const float4 lamp = lamps ? beside_ray(g_lamps, b, false, 0.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
                const float far = rt_fused_hit(rt_ycocg_luma(lamp.rgb), max(lamp.a, 0.0f), rt_ycocg_luma(bounce.rgb), bounce.a);
                diffuse = nrd_light(lamp.rgb + bounce.rgb, nrd_hit_share(far, guide.r, 1.0f));
            }
            [branch] if (asks_faces) {
                const float4 seen = mirrored.a > 0.0f ? mirrored : bounce;
                const float4 shine = lamps ? beside_ray(g_shine, b, false, 0.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
                const float far = rt_fused_hit(rt_ycocg_luma(seen.rgb), max(seen.a, 1.0f), rt_ycocg_luma(shine.rgb), max(shine.a, 1.0f));
                specular = nrd_light(seen.rgb + shine.rgb, nrd_hit_share(far, guide.r, rough));
            }
            const bool own = rt_lobe_changes(pixel);
            diffuse_trust = own ? kNrdChanging : 1.0f;
            specular_trust = own ? kNrdChanging : mirrors ? lerp(1.0f, kNrdChanging, changing_share(pixel, size) * saturate(1.0f - rough / kNrdWide)) : 1.0f;
        }
    }
    g_view_z[id.xy] = view_z;
    g_surface[id.xy] = surface;
    g_move[id.xy] = rt_finite(move);
    g_diffuse_trust[id.xy] = diffuse_trust;
    g_specular_trust[id.xy] = specular_trust;
    if (!board || !faces_turn) {
        g_diffuse[to] = diffuse;
    }
    if (!board || faces_turn) {
        g_specular[to] = specular;
    }
}
