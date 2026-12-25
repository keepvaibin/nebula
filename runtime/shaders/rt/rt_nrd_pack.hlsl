// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// This frame's rays as the built-in denoiser takes them (render/rt/rt_nrd_pass.h; the forms: rt_nrd_words.hlsli):
//   the depth, the way off along the eye's axis, under 0 as the eye's space has it; the sky far past the denoised range;
//   the world's normal, the roughness of the sharper of a face's own lobe and its coat's (rt_lobe.hlsli), and what it is made of (nrd_kind);
//   the motion: a pixel's step to its place in the frame before, and how much farther off it stood then. A body that keeps its distance from an eye that moves
//     loses its history without that third number;
//   the light on the body, the lamps' and the bounce's in one, and what the faces see, the reflections and the lamps' highlights in one, each with how far off what
//     brings it stands, by how much of the light each is (rt_fused_hit). A face no ray was cast for (too rough, too dim) sees what the body sees;
//   how far the history is to be trusted: whole, but for as few frames as a light may be behind (rt_nrd_words.hlsli) where the lamps' own light on the surface is another
//     than a frame ago, where a mirror's thing turned, where a mirror sees a thing that moves or changes by itself (a flame, a screen), or the pixel's own thing changes.
// Where half the pixels are traced (g_pass.y 1) the two lights lie side by side in the left half of their pictures: the body's of the pixels whose (x ^ y ^ frame) & 1 is
// 0, the faces' of the others, each at half its pixel's place across. The reflections' rays are cast at the others too (rt_reflect_trace.hlsl); the lamps' highlights,
// cast beside the body's light, come from the pixels beside. A signal the board left out at a pixel that asks for it is the mean of the nearest that has it on the
// pixel's own surface (by item, facing and plane), of its item where none is.
// Pass constants: g_pass.w bit 0 the lamps' rays ran (t9, t10, t18), 1 the bounce's (t11), 2 the reflections' (t12, t14), 3 the lamps' of the walk before are there (t19); g_pass.y 1 the board; g_pass.z 1 the bounce at one
// pixel in four (rt_indirect_ray.hlsli gi_pixel).
#include "rt_common.hlsli"
#include "rt_denoise_common.hlsli"
#include "rt_lobe.hlsli"
#include "rt_nrd_words.hlsli"
#include "rt_rr_motion.hlsli"
#include "rt_same_surface.hlsli"

Texture2D<float4> g_lamps : register(t9);      // rgb D, a its way; -1 no ray this frame, in each
Texture2D<float4> g_shine : register(t10);     // rgb the lamps' highlights over what the surface mirrors
Texture2D<float4> g_bounce : register(t11);    // rgb I
Texture2D<float4> g_mirror : register(t12);    // rgb R; a 0: no lobe a ray was cast for
Texture2D<float4> g_guide : register(t13);
Texture2D<float4> g_hit_info : register(t14);  // rt_reflect.hlsl ReflectHitInfo
Texture2D<float4> g_normals : register(t15);
Texture2D<float4> g_material : register(t16);
Texture2D<float4> g_motion : register(t17);
Texture2D<float2> g_whole : register(t18);        // rt_lights.hlsl g_lights_whole
Texture2D<float2> g_whole_before : register(t19);  // and the frame before's
Texture2D<float4> g_guide_before : register(t36);
Texture2D<float4> g_normals_before : register(t37);
RT_FORMAT(r32f) RWTexture2D<float> g_view_z : register(u0);
RT_FORMAT(rgb10a2) RWTexture2D<float4> g_surface : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse : register(u2);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular : register(u3);
RT_FORMAT(r8) RWTexture2D<float> g_diffuse_trust : register(u4);
RT_FORMAT(r8) RWTexture2D<float> g_specular_trust : register(u5);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_move : register(u6);

static const float kNrdChanging = 0.3f, kNrdChangingFaces = 0.1f;  // the trust in a history of what changes by itself: the body's light, and what faces mirror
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

// What the lights about the pixel are, on its own thing, by a tent two pixels wide each way: of the pixels that have a light, which on the board is every other one.
struct About {
    float2 whole;          // how bright the lamps and the lines would be with nothing in their way, on the body (x) and over what the faces mirror (y); under 0: not known
    float2 lamps, others;  // how bright they are as this frame's rays found them, and what else there is: the bounce (x), what the mirrors see (y)
    float changing;        // the part of what the mirrors see that is a thing's that moves or changes by itself (a flame, a screen, a thing that runs by)
    float way;             // how far off what they see stands, by the mean of its nearness; 0: they have no ray
};
void about_add(inout float2 sum, float light, float part, bool there) {
    sum += there ? float2(light, 1.0f) * part : float2(0.0f, 0.0f);
}
float about_mean(float2 sum) {
    return sum.y > 0.0f ? sum.x / sum.y : 0.0f;
}
About about(int2 pixel, int2 size, float4 guide, bool lamps, bool bounces, bool mirrors) {
    float2 body = float2(0.0f, 0.0f), faces = body, lamp = body, shine = body, bounce = body, mirror = body;
    float met = 0.0f, near = 0.0f;
    [loop] for (int k = 0; k < 9; ++k) {
        const int2 by = int2(k % 3, k / 3) - 1;
        const int3 at = int3(pixel + by, 0);
        const float part = float((2 - abs(by.x)) * (2 - abs(by.y)));
        if (all(at.xy >= 0) && all(at.xy < size) && denoise_same_item(guide, g_guide.Load(at))) {
            [branch] if (lamps) {
                const float2 whole = g_whole.Load(at);
                [branch] if (whole.x >= 0.0f) {
                    about_add(body, whole.x, part, true);
                    about_add(faces, whole.y, part, true);
                    about_add(lamp, rt_ycocg_luma(max(rt_finite(g_lamps.Load(at).rgb), 0.0f)), part, true);
                    about_add(shine, rt_ycocg_luma(max(rt_finite(g_shine.Load(at).rgb), 0.0f)), part, true);
                }
            }
            [branch] if (bounces) {
                const float4 ray = g_bounce.Load(at);
                about_add(bounce, rt_ycocg_luma(max(rt_finite(ray.rgb), 0.0f)), part, ray.a >= 0.0f);
            }
            [branch] if (mirrors) {
                const float4 ray = g_mirror.Load(at);
                [branch] if (ray.a > 0.0f) {
                    const float light = rt_ycocg_luma(max(rt_finite(ray.rgb), 0.0f)), told = g_hit_info.Load(at).z;
                    about_add(mirror, light, part, true);
                    near += part / max(ray.a, 1.0f);
                    met += rt_met_changes(told) || rt_met_moves(told) ? light * part : 0.0f;
                }
            }
        }
    }
    About a;
    a.whole = body.y > 0.0f ? float2(body.x, faces.x) / body.y : float2(-1.0f, -1.0f);
    a.lamps = float2(about_mean(lamp), about_mean(shine));
    const float open_ = rt_ycocg_luma(max(g_sky_light.rgb, 0.0f)), about_ = bounce.y > 0.0f ? about_mean(bounce) : open_;
    a.others = float2(about_, mirror.y > 0.0f ? about_mean(mirror) : about_);
    a.changing = mirror.x > 0.0f ? met / mirror.x : 0.0f;
    a.way = mirror.y > 0.0f ? mirror.y / near : 0.0f;
    return a;
}
// How bright the lamps and the lines would have been a frame ago on the thing `item` where it stood then, between the pixels: by the same tent, which follows a light
// that rises evenly without an error wherever between them the place is. Under 0: not known.
float2 whole_before(float2 stood, float4 item, int2 size) {
    const float2 from = stood - 0.5f;
    const int2 first = int2(floor(from)) - 1;
    float2 sum = float2(0.0f, 0.0f);
    float weight = 0.0f;
    [loop] for (int k = 0; k < 16; ++k) {
        const int2 at = first + int2(k & 3, k >> 2);
        const float2 off = max(2.0f - abs(float2(at) - from), 0.0f), light = all(at >= 0) && all(at < size) ? g_whole_before.Load(int3(at, 0)) : float2(-1.0f, -1.0f);
        const float part = off.x * off.y;
        [branch] if (part > 0.0f && light.x >= 0.0f) {
            const float held = denoise_same_item(item, g_guide_before.Load(int3(at, 0))) ? part : 0.0f;
            sum += held * light;
            weight += held;
        }
    }
    return weight > 0.0f ? sum / weight : float2(-1.0f, -1.0f);
}
// Where the direction `n` of the pixel's thing pointed a frame ago, in the eye's space then. By the rows of a corner of its triangle, now and then: exact, where the two
// pictures' normals say no less than what lies between two pixels.
float3 faced_then(int2 pixel, float3 n) {
    const uint2 named = g_item_map.Load(int3(pixel, 0));
    [branch] if (named.x == 0u || named.y == kItemNoTriangle) {
        return rt_normal_before(n);
    }
    const uint at = g_at.x + (named.x - 1u) * kItemBytes;
    const uint4 first = RT_WIDE(g_items, at), second = RT_WIDE(g_items, at + 16u);
    const uint rows_then = g_items.Load(at + 52u);
    [branch] if ((first.y & kItemSurface) == 0u || first.z >= kMeshNone || rows_then == second.w || rt_ring_hit(named.y)) {
        return rt_normal_before(n);
    }
    const uint row = vertex_rows3(first.z, mesh_at(first.z), second.w, g_items.Load(at + 40u), triangle_corners(first, second, named.y)).z;
    const uint then_ = row + (rows_then - second.w) * 16u;
    const float3 x = asfloat(RT_WIDE3(g_rows, row)), y = asfloat(RT_WIDE3(g_rows, row + 16u)), z = asfloat(RT_WIDE3(g_rows, row + 32u));
    const float3 own = (cross(y, z) * n.x + cross(z, x) * n.y + cross(x, y) * n.z) * (dot(x, cross(y, z)) < 0.0f ? -1.0f : 1.0f);
    const float3 was = float3(dot(asfloat(RT_WIDE3(g_rows, then_)), own), dot(asfloat(RT_WIDE3(g_rows, then_ + 16u)), own), dot(asfloat(RT_WIDE3(g_rows, then_ + 32u)), own));
    return dot(was, was) > 0.0f ? normalize(was) : rt_normal_before(n);
}
// By how much (radians of the normal) the face that showed the pixel's mirror image a frame ago mirrored another direction: what a history that is taken from there
// has wrong. The image is followed as for the denoisers' guides (rt_rr_guides.hlsl rr_mirror_motion). None on a flat mirror, nor on one that bends evenly; on brushed
// or hammered metal the image slides from one of its hollows to the next. 0 where the place then is not known.
float image_missed(int2 pixel, int2 size, float4 guide, float4 motion, float3 n, float3 faced, float way, float rough) {
    const float3 at = denoise_place(pixel, guide.r);
    const float2 centre = float2(pixel) + 0.5f;
    const float3 seen = rr_before(g_before[0], g_before[1], g_before[2], at + reflect(normalize(at), n) * way), on_then = rt_eye_ray(g_ray_before, centre + motion.xy) * motion.z;
    float2 was;
    if (!rr_seen_before(g_ray_before, rr_image(seen, on_then, faced), was)) {
        return 0.0f;
    }
    was += denoise_bent(g_guide, g_normals, pixel, guide, size, n, faced, on_then, seen, rt_lobe_tells(rough, way, kRtSlowFrames));
    const int2 q = int2(floor(was));
    if (any(q < 0) || any(q >= size) || all(abs(was - centre) < 0.05f)) {
        return 0.0f;
    }
    const float4 there = g_guide_before.Load(int3(q, 0));
    if (!denoise_same_item(guide, there)) {
        return 0.0f;
    }
    const float3 on = rt_eye_ray(g_ray_before, float2(q) + 0.5f) * there.r;
    const float3 asks = normalize(normalize(seen - on) - normalize(on));
    return distance(rt_faced_then(g_guide_before, g_normals_before, was, size, guide, there.r, asks), asks);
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
        view_z = -min(guide.r, kNrdFarthest);
        surface = nrd_surface(normalize(float3(dot(g_world_from_eye[0].xyz, n), dot(g_world_from_eye[1].xyz, n), dot(g_world_from_eye[2].xyz, n))), rough, nrd_kind(pixel, material));
        move = motion.z > 0.0f ? float4(motion.xy, min(motion.z, kNrdFarthest) + view_z, 0.0f) : float4(kNowhere, kNowhere, 0.0f, 0.0f);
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
            specular_trust = own ? kNrdChangingFaces : 1.0f;
            // Every pixel has both trusts, on the board too.
            const About light = about(pixel, size, guide, lamps, bounces, mirrors);
            specular_trust = min(specular_trust, lerp(1.0f, kNrdChangingFaces, light.changing));
            const float2 stood = float2(pixel) + 0.5f + motion.xy;
            const int2 was = int2(floor(stood));
            [branch] if (motion.z > 0.0f && all(was >= 0) && all(was < size)) {
                const float3 faced = faced_then(pixel, n);
                specular_trust = min(specular_trust, nrd_trust_turned(distance(faced, rt_normal_before(n)), rough, kNrdTurnStill));
                [branch] if (light.way > 0.0f) {
                    specular_trust = min(specular_trust, nrd_trust_turned(image_missed(pixel, size, guide, motion, n, faced, light.way, rough), rough, kNrdImageStill));
                }
                [branch] if (light.whole.x >= 0.0f && (g_pass.w & 8u) != 0u && rt_same_surface_before(guide, g_guide_before.Load(int3(was, 0)), motion.z)) {
                    const float2 before = whole_before(stood, guide, size);
                    diffuse_trust = min(diffuse_trust, nrd_trust(nrd_went(light.whole.x, before.x) * nrd_theirs(light.lamps.x, light.others.x)));
                    specular_trust = min(specular_trust, nrd_trust(nrd_went(light.whole.y, before.y) * nrd_theirs(light.lamps.y, light.others.y)));
                }
            }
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
