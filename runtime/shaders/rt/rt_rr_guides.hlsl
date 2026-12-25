// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The guides an outside denoiser that takes the composited picture reads (DLSS Ray
// Reconstruction through Streamline), written only while the tracer hands its signals over raw (g_more.z bit 2048),
// from the surface pass's images of this frame, at the picture's size:
//   diffuse albedo: what the body sends back (the closure's diffuse, sheen and through shares); white where the sky is and
//     on a surface that shows itself;
//   specular albedo: what its faces mirror, its own and its clear coat's (pbr_mirrors of rt_mirror.hlsli mirror_surface), in its
//     paint's colour as far as the composite puts it so (rr_in_paint): the weight on R (rt_reflect_out.hlsl); 0 at the sky;
//   normal and roughness: the shading normal in the world (S.normal's, whole, where g_pass.w bit 1 says it is bound at
//     t13; else the guide's packed one; rows of the eye-to-world turn in g_pass_value), the roughness of the faces that
//     mirror (pbr_mirrors_rough) in w (Streamline's packed mode);
//   the reflection ray's length (R raw's a; 0 where nothing reflects or the reflections pass did not run: g_pass.w
//     bit 0 says it ran; 65504 where it met nothing and where no surface is, the guide's sky value);
//   the bounce ray's length (I raw's, rt_indirect.hlsl, where g_pass.w bit 2 says it ran and is bound at t14: its a at the
//     picture's size, its g at half of it; 65504 where none and at the sky): DLSS-RR's diffuse hit distance;
//   the reflection's motion (rg: where what the mirror shows stood in the picture before, less where it stands:
//     rt_rr_motion.hlsli): DLSS-RR's specular motion vectors, so water and mirrors stay sharp.
// Where the clear layer covers (water, glass, ice in front of the opaque surface: g_pass.w bit 3, its guide's a), the
// picture the denoiser takes holds that layer drawn over the opaque one (RenderCore::rt_clear_over, before the
// upscaler), so the guides there are of both (R4). The layer's: its shading normal (the waves') and roughness, its specular albedo
// Fresnel's share at its index (Schlick, as rt_clear.hlsl weighs its mirror), the opaque surface's albedos
// seen through the rest, and its reflection's length unknown (rt_clear.hlsl keeps none): the sky's value, its
// reflection's motion that of an image far off, so a calm sheet's mirror stays sharp as the camera turns. Over the
// open sky (a bubble, a dome or a globe with nothing opaque behind it) the layer's guides stand alone, the diffuse
// albedo the sky's white seen through the rest: the sky's guides there told the denoiser there was no surface, and it
// smeared the film and the glass with the sky behind.
// Built as rt_metalfx_guides.hlsl (RT_GUIDES_METALFX) for MetalFX's MTLFXTemporalDenoisedScaler: the normal (rgb) and
// the roughness (u6) apart, and neither the reflection's motion nor the bounce ray's length, which it does not take; in the
// length's place (u4) its denoise strength mask, 1 where it leaves the picture alone: the clear layer (g_pass.w bit 5). Waves
// move over the water with no motion of their own to give, and its history smoothed them away; the tracer's own filter of
// that layer runs instead (rt_clear_time.hlsl). On Metal this pass is that build always (NEBULA_METAL).
// The rows of audit 05 5.4 each guide answers:
//   R1 the colour the denoiser takes is linear HDR light, the sky's and the effects' too (rt_light_boundary.hlsl), in
//      Rec.2020; the albedos are given in the same primaries (g_pass.w bit 4: both in Rec.709, its edge bent alike);
//   R2 a mirror ray that met nothing (its length kNoOccluder) has motion: its image stands at infinity and moves with
//      the camera's turn (kRrFarImage), never zero;
//   R3 the reflection's motion is that of the image behind the mirror: the camera's whole move, its step too, for a mirror at
//      rest; across the plane the mirror's triangle lay in then, for one that moved. (It once stood past the surface's point
//      on the ray to that point, so it moved as the surface did and never over it.) A face that bends shows its picture nearer, by the same steps as the
//      built-in filters follow it (denoise_bent); a bevel or a line a few pixels wide keeps its picture with itself (rr_turn). Where no ray was traced or it has no
//      length, the surface's own motion, and toward that as the lobe widens. On a rough face the length is that of the rays
//      about the pixel (rr_lobe_held), one ray's being chance. A ray that met something that moves (Mario) takes that thing's
//      own motion in the mirror, which the reflections' pass worked out (rt_reflect.hlsl, t8 where g_pass.w bit 6). The
//      upscaler's jitter is no part of it (rr_jitter_step), as in the picture's own motion;
//   R4 under a clear layer the albedos are the sum of both, as the light is; what can only be of one (the normal, the roughness, the hit
//      distances, the motion) goes over from the opaque surface's to the layer's as the layer's mirror share grows (rr_layer_share);
//   R5 the bounce's hit distance is the pixel's own where it was traced; a pixel its checkerboard left out takes the neighbour's
//      nearest in depth, and a half-size image is upsampled (bilinear over the four nearest half pixels that met something);
//   R6 the albedos are half floats (RGBA16F, linear: the DLSS-RR Integration Guide 3.4.1-3.4.2), so a dark metal's
//      range is not eight bits' darkest levels;
//   R7 no exposure is claimed (rt_denoiser_dlssd.h);
//   R8 while these guides are written no built-in filter filters (rt_denoiser.h raw_signals).
#if defined(NEBULA_METAL) && !defined(RT_GUIDES_METALFX)
#define RT_GUIDES_METALFX 1  // Metal's own program of this pass: MetalFX's denoiser is the only one there
#endif
#include "rt_shade.hlsli"  // the item table, the triangle a pixel names (rt_corners)
#include "rt_rr_motion.hlsli"
#include "rt_denoise_common.hlsli"  // denoise_raw
#include "../pbr/display_transform.hlsli"
#include "rt_light_wide.hlsli"  // rt_brought_in

Texture2D<float4> g_material : register(t9);   // S.material: r roughness, b the class and its flags (bytes)
Texture2D<float4> g_base : register(t10);      // S.base
Texture2D<float4> g_guide : register(t11);     // eye distance, the object's slot, the normal packed (a 0: no surface)
Texture2D<float4> g_reflect_raw : register(t12);  // R raw: a the ray's length (0 none, -1 not traced)
Texture2D<float4> g_normals : register(t13);     // S.normal: rg the shading normal (rt_oct), where g_pass.w bit 1
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_normal_roughness : register(u2);
RT_FORMAT(r16f) RWTexture2D<float> g_hit : register(u3);
Texture2D<float4> g_indirect_raw : register(t14);  // I raw: the bounce ray's length (rr_diffuse_hit), where g_pass.w bit 2
#if RT_GUIDES_METALFX
RT_FORMAT(r16f) RWTexture2D<float> g_left_alone : register(u4);  // 1: the denoiser passes the pixel by
RT_FORMAT(r16f) RWTexture2D<float> g_roughness : register(u6);   // and no u5: MetalFX does not take it
#else
RT_FORMAT(r16f) RWTexture2D<float> g_diffuse_hit : register(u4);
RT_FORMAT(rg16f) RWTexture2D<float2> g_specular_motion : register(u5);
// What the reflection ray met (rt_reflect.hlsl), where g_pass.w bit 6: xy its own motion as the mirror shows it, in pixels to the
// frame before, z 1 where it moves (kItemDynamic). At t8, a texture of the renderer's to other passes: t9-t20 are all taken.
Texture2D<float4> g_reflect_hit_info : register(t8);
#endif
#include "rt_mirror.hlsli"  // mirror_surface: what the pixel is made of, as the composite has it
Texture2D<float4> g_guide2 : register(t15);    // the clear layer's guide (a 0: none), where g_pass.w bit 3
Texture2D<float4> g_normals2 : register(t16);  // its shading normal (rg rt_oct, the waves')
Texture2D<float4> g_material2 : register(t17); // its material: r roughness
Texture2D<float2> g_layer_item2 : register(t18);  // its item from 1, in two halves (rt_surface.hlsl g_layer_item)
Texture2D<float4> g_motion : register(t19);       // S.motion: xy the point's move in pixels to the frame before, z its
                                                  // distance there (0: not known)
Texture2D<float4> g_motion2 : register(t20);      // the same of the clear layer's point, where g_pass.w bit 3

// What the faces mirror, as the composite weighs it (rt_reflect_out.hlsl): under a clear coat in the paint's colour, as far as the paint's own light
// covers it (mirror_in_paint). Given white there, a red pipe's red veil was no light its guides explain. How far is asked of all the rays about the pixel, each
// the less the brighter it is: of its own ray alone the guide would hold that ray's noise. The sun's highlight is not in it.
float3 rr_in_paint(int2 pixel, int2 size, float4 guide, PbrSurface made, PbrLook shares) {
    float3 mirrors = pbr_mirrors(shares);
    [branch] if (shares.coat > 0.0f && made.metalness < 1.0f) {
        const float3 facing = rt_unpack_normal(guide.a);
        float4 light = float4(0.0f, 0.0f, 0.0f, 0.0f), seen = light;
        [loop] for (int k = 0; k < 9; ++k) {
            const int3 at = int3(clamp(pixel + int2(k % 3 - 1, k / 3 - 1), int2(0, 0), size - 1), 0);
            const float4 theirs = g_guide.Load(at);
            if (denoise_same_item(guide, theirs) && dot(rt_unpack_normal(theirs.a), facing) >= 0.9f) {
                const float4 i = float4(max(g_indirect_raw.Load(at).rgb, 0.0f), 1.0f), r = float4(max(g_reflect_raw.Load(at).rgb, 0.0f), 1.0f);
                light += (g_pass.w & 4u) != 0u && g_indirect_raw.Load(at).a >= 0.0f ? i / (1.0f + pbr_luminance(i.rgb)) : 0.0f;
                seen += (g_pass.w & 1u) != 0u && g_reflect_raw.Load(at).a > 0.0f ? r / (1.0f + pbr_luminance(r.rgb)) : 0.0f;
            }
        }
        const float3 about = light.a > 0.0f ? light.rgb / light.a : max(g_sky_light.rgb, 0.0f);
        const float shown = max(pbr_luminance(mirrors * (seen.a > 0.0f ? seen.rgb / seen.a : about)) / max(pbr_luminance(mirrors), 1e-6f), 1e-6f);
        mirrors = mirror_in_paint(made, shares, mirrors * shown, about) / shown;
    }
    return mirrors;
}

// What the mirrors show, from frame to frame (rt_rr_motion.hlsli). Every motion here is in pixels, from this frame to the one
// before. Where the camera alone carried `at` (this frame's eye space), or 0 where it stood behind the eye then.
float2 rr_camera_motion(float3 at, float2 pixel) {
    float2 was;
    return rr_seen_before(g_ray_before, rr_before(g_before[0], g_before[1], g_before[2], at), was) ? was - pixel : float2(0.0f, 0.0f);
}

// A surface's own motion (S.motion: xy its move, z its distance then, 0 where that is not known): the camera's alone there.
float2 rr_surface_motion(float4 motion, float3 at, float2 pixel) {
    return motion.z > 1.0f ? motion.xy : rr_camera_motion(at, pixel);
}

// R3: whether a surface point moved by more than the camera's move explains: further than S.motion's half floats could be out.
bool rr_moved(float4 motion, float3 at, float2 pixel) {
    if (motion.z <= 1.0f) {
        return false;
    }
    const float3 still = rr_before(g_before[0], g_before[1], g_before[2], at);
    float2 was;
    if (!rr_seen_before(g_ray_before, still, was)) {
        return false;
    }
    const float2 off = abs(was - pixel - motion.xy);
    const float slack = 1.0f / 16.0f + max(abs(motion.x), abs(motion.y)) * (1.0f / 512.0f);
    return max(off.x, off.y) > slack || abs(motion.z + still.z) > motion.z * (1.0f / 512.0f);
}

// The motion of what the opaque surface mirrors: `at` its point, `look` the unit eye ray, `n` its shading normal, `image_at` the
// length of the ray it sent off, `rough` its roughness. A mirror at rest shows an image at rest; one that moved (a platform, a saucer, a tilting or
// skinned plate) shows it across the plane its own triangle lay in then; the face's bend draws it nearer (denoise_bent). What the mirror shows counts as
// at rest here; what moves itself has its motion from the reflections' pass (rr_lobe).
float2 rr_mirror_motion(int2 pixel, int2 size, float4 guide, float4 motion, float3 at, float3 look, float3 n, float image_at, float rough) {
    const float2 centre = float2(pixel) + 0.5f;
    float3 on_then = rr_before(g_before[0], g_before[1], g_before[2], at), faced = rt_normal_before(n);
    const uint2 named = g_item_map.Load(int3(pixel, 0));
    [branch] if (named.x != 0u && named.y != kItemNoTriangle && rr_moved(motion, at, centre)) {
        const uint item = g_at.x + (named.x - 1u) * kItemBytes;
        const uint4 w0 = g_items.Load4(item);
        if ((w0.y & kItemSurface) != 0u && w0.z < kMeshNone) {
            const RtCorners c = rt_corners(w0, g_items.Load4(item + 16u), g_items.Load(item + 40u), g_items.Load(item + 76u), g_items.Load(item + 88u), named.y);
            const uint first_row = g_items.Load(item + 52u);
            float3 then_[3];
            [loop] for (uint k = 0u; k < 3u; ++k) {  // as rt_surface.hlsl surface_before
                const uint row = mesh_at(8u) + first_row * 16u + c.matrix_[k] * 96u;
                const float4 p = float4(c.own[k], 1.0f);
                then_[k] = float3(dot(asfloat(g_rows.Load4(row)), p), dot(asfloat(g_rows.Load4(row + 16u)), p), dot(asfloat(g_rows.Load4(row + 32u)), p));
            }
            rr_mirror_before(c.place[0], c.place[1], c.place[2], then_[0], then_[1], then_[2], at, n, on_then, faced);
        }
    }
    const float3 seen = rr_before(g_before[0], g_before[1], g_before[2], at + reflect(look, n) * image_at);
    const float2 bent = denoise_bent(g_guide, g_normals, pixel, guide, size, n, faced, on_then, seen, rt_lobe_tells(rough, image_at, kRtSlowFrames));
    float2 was;
    return rr_seen_before(g_ray_before, rr_image(seen, on_then, faced), was) ? was - centre + bent : rr_surface_motion(motion, at, centre);
}

#if !RT_GUIDES_METALFX
// How far the surface turns within the pixel (denoise_turns); a whole radian where no neighbour two pixels off, on either side of it, is of its
// thing: a line of gold, a rail, a rim seen edge on.
float rr_turn(int2 pixel, int2 size, float4 guide) {
    float turn = denoise_turns(g_guide, pixel, guide, size);
    [unroll] for (int way = 0; way < 2; ++way) {
        const int2 by = way == 0 ? int2(2, 0) : int2(0, 2);
        const float4 a = g_guide.Load(int3(max(pixel - by, int2(0, 0)), 0)), b = g_guide.Load(int3(min(pixel + by, size - 1), 0));
        turn = denoise_same_item(guide, a) || denoise_same_item(guide, b) ? turn : 1.0f;
    }
    return turn;
}

// What the reflection rays about a pixel met, taken together by `held` (rr_lobe_held; 0: the pixel's own ray alone).
struct RrLobe {
    float way;      // the length of what stands still
    float moves;    // the share of the rays that met something that moves
    float2 motion;  // and its motion
};
RrLobe rr_lobe(int2 pixel, int2 size, float4 guide, float held) {
    const bool told = (g_pass.w & 64u) != 0u;
    const float own = g_reflect_raw.Load(int3(pixel, 0)).a;
    const float4 met = told ? g_reflect_hit_info.Load(int3(pixel, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    RrLobe lobe;
    lobe.way = max(own, 0.0f);
    lobe.moves = own > 0.0f && rt_met_moves(met.z) ? 1.0f : 0.0f;
    lobe.motion = met.xy;
    held = own < 0.0f ? 1.0f : held;  // no ray of its own this frame: its neighbours'
    // One exit: each early return of an inlined function is another OpSwitch in the SPIR-V.
    [branch] if (held > 0.0f && own != 0.0f) {
        const float3 facing = rt_unpack_normal(guide.a);
        float parallax = 0.0f, still = 0.0f, moving = 0.0f;
        float2 motion = float2(0.0f, 0.0f);
        [loop] for (int k = 0; k < 9; ++k) {
            const int2 at = clamp(pixel + int2(k % 3 - 1, k / 3 - 1), int2(0, 0), size - 1);
            const float way = g_reflect_raw.Load(int3(at, 0)).a;
            const float4 near_ = g_guide.Load(int3(at, 0));
            const float4 there = told ? g_reflect_hit_info.Load(int3(at, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
            const bool same = way > 0.0f && near_.a != 0.0f && abs(near_.r - guide.r) <= 0.02f * guide.r &&
                              dot(rt_unpack_normal(near_.a), facing) >= 0.9f;
            if (same && rt_met_moves(there.z)) {
                motion += there.xy;
                moving += 1.0f;
            } else if (same) {
                parallax += rr_parallax(guide.r, way, kNoOccluder);
                still += 1.0f;
            }
        }
        // The pixel's own ray and its neighbours' mean, each part of it that there is.
        const bool own_still = own > 0.0f && lobe.moves == 0.0f;
        if (still > 0.0f) {
            const float mean = parallax / still;
            const float taken = own_still ? lerp(rr_parallax(guide.r, own, kNoOccluder), mean, held) : mean;
            lobe.way = rr_parallax_way(guide.r, taken, kNoOccluder);
        }
        if (moving > 0.0f) {
            lobe.motion = lobe.moves > 0.0f ? lerp(lobe.motion, motion / moving, held) : motion / moving;
        }
        if (still + moving > 0.0f) {
            lobe.moves = lerp(lobe.moves, moving / (still + moving), held);
        }
    }
    return lobe;
}

// R5: the bounce ray's length at a pixel.
float rr_diffuse_hit(int2 pixel, int2 size, float eye) {
    uint wide, high;
    g_indirect_raw.GetDimensions(wide, high);
    float found = kNoOccluder;
    [branch] if (int(wide) > (size.x + 1) / 2) {
        // At the picture's size: rgb the light, a the length, below 0 where the checkerboard left the pixel out.
        const float own = g_indirect_raw.Load(int3(pixel, 0)).a;
        float nearest = own >= 0.0f ? -1.0f : 1e30f;
        found = own >= 0.0f ? own : kNoOccluder;
        [unroll] for (int k = 0; k < 4; ++k) {
            const int2 step_ = k < 2 ? int2(k * 2 - 1, 0) : int2(0, k * 2 - 5);
            const int2 tap = clamp(pixel + step_, int2(0, 0), size - 1);
            const float d = g_indirect_raw.Load(int3(tap, 0)).a;
            const float4 there = g_guide.Load(int3(tap, 0));
            const float apart = abs(there.r - eye);
            if (d >= 0.0f && there.a != 0.0f && apart < nearest) {
                nearest = apart;
                found = d;
            }
        }
    } else {
        // At half of it, the length in g: bilinear over the four nearest half pixels, those that met something (a length over 0
        // and under kNoOccluder) alone; kNoOccluder where none of them did.
        const float2 at = (float2(pixel) + 0.5f) * 0.5f - 0.5f;
        const int2 base = int2(floor(at));
        const float2 f = at - float2(base);
        float sum = 0.0f, weight = 0.0f;
        [unroll] for (int k = 0; k < 4; ++k) {
            const int2 o = int2(k & 1, k >> 1);
            const int2 tap = clamp(base + o, int2(0, 0), int2(int(wide), int(high)) - 1);
            const float d = g_indirect_raw.Load(int3(tap, 0)).g;
            const float w = (o.x == 1 ? f.x : 1.0f - f.x) * (o.y == 1 ? f.y : 1.0f - f.y);
            if (d > 0.0f && d < kNoOccluder) {
                sum += d * w;
                weight += w;
            }
        }
        found = weight > 1e-4f ? sum / weight : kNoOccluder;
    }
    return min(found, kNoOccluder);
}
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_diffuse.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 here = int3(id.xy, 0);
    const float4 guide = g_guide.Load(here);
    const float4 guide2 = (g_pass.w & 8u) != 0u ? g_guide2.Load(here) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    const bool layer = guide2.a != 0.0f && (guide.a == 0.0f || guide2.r < guide.r);
    // A surface that shows itself (rt_surface.hlsl rt_shows_itself) is a finished picture: nothing of it is traced, so nothing of it
    // is noise. The sky is one too: its dome's draws (kItemSky) are named surfaces, with the dome's depth and motion.
    const float4 material = guide.a != 0.0f ? g_material.Load(here) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    const uint bits = uint(material.b * 255.0f + 0.5f);
    const bool lit = guide.a != 0.0f && mirror_lit(bits);
    bool sky = guide.a == 0.0f;
    [branch] if (!sky && !lit) {
        const uint named = g_item_map.Load(here).x;
        sky = named != 0u && (g_items.Load(g_at.x + (named - 1u) * kItemBytes + 4u) & kItemSky) != 0u;
    }
    if (sky && !layer) {
        g_diffuse[id.xy] = float4(1.0f, 1.0f, 1.0f, 0.0f);  // a 0: its own picture is put here (rt_light_boundary.hlsl)
        g_specular[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_normal_roughness[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);  // no roughness: as NVIDIA's own sample has its sky
        g_hit[id.xy] = kNoOccluder;  // the sky: FP16_MAX (DLSS-RR Integration Guide 3.4.9)
#if RT_GUIDES_METALFX
        g_roughness[id.xy] = 1.0f;
        g_left_alone[id.xy] = 0.0f;
#else
        g_diffuse_hit[id.xy] = kNoOccluder;
        // The sky turns with the camera: no motion of 0 for what is not known.
        const float2 open = float2(id.xy) + 0.5f;
        const float3 way = rt_eye_ray(g_ray, open);
        const float2 turned = guide.a != 0.0f ? rr_surface_motion(g_motion.Load(here), way * guide.r, open)
                                              : rr_camera_motion(normalize(way) * kRrFarImage, open);
        g_specular_motion[id.xy] = rt_finite(turned - rr_jitter_step(g_ray, g_ray_before));
#endif
        return;
    }
    const float3 look = normalize(rt_eye_ray(g_ray, float2(id.xy) + 0.5f));
    // The opaque surface's guides; over the sky (the clear layer alone covers) the sky's white seen through it.
    float3 diffuse = float3(1.0f, 1.0f, 1.0f);
    float3 specular = float3(0.0f, 0.0f, 0.0f);
    float3 guide_normal = float3(0.0f, 0.0f, 0.0f);
    float guide_roughness = 1.0f;
    float hit = kNoOccluder;
    const float2 centre = float2(id.xy) + 0.5f;
    float2 specular_motion = float2(0.0f, 0.0f);
    float diffuse_hit = kNoOccluder;
    if (guide.a != 0.0f) {
        const float3 base = g_base.Load(here).rgb;
        // The shading normal whole (the water's ripple too), else the guide's packed one.
        const float3 eye_normal = (g_pass.w & 2u) != 0u ? rt_unoct(g_normals.Load(here).rg) : rt_unpack_normal(guide.a);
        const PbrSurface made = mirror_surface(g_item_map.Load(here).x, material, base);
        const PbrLook shares = mirror_look(g_item_map.Load(here).x, made, dot(eye_normal, -look), 0.0f, kRtFlat);
        hit = (g_pass.w & 1u) != 0u ? max(g_reflect_raw.Load(here).a, 0.0f) : 0.0f;
        diffuse = lit ? saturate(shares.diffuse + shares.sheen + shares.behind) : float3(1.0f, 1.0f, 1.0f);
        specular = lit ? saturate(rr_in_paint(int2(id.xy), int2(int(width), int(height)), guide, made, shares)) : float3(0.0f, 0.0f, 0.0f);
        guide_normal = normalize(float3(dot(g_pass_value[0].xyz, eye_normal), dot(g_pass_value[1].xyz, eye_normal),
                                        dot(g_pass_value[2].xyz, eye_normal)));
        guide_roughness = pbr_mirrors_rough(made, shares);
#if RT_GUIDES_METALFX
        // A pixel the checkerboard left out: the length of the ray the composite takes for it.
        [branch] if ((g_pass.w & 1u) != 0u && g_reflect_raw.Load(here).a < 0.0f) {
            uint have = 0u;
            [loop] for (int k = 1; k < 25; k += 2) {
                const int2 at = int2(id.xy) + denoise_beside(k);
                const float way = all(at >= 0) && all(at < int2(int(width), int(height))) ? g_reflect_raw.Load(int3(at, 0)).a : 0.0f;
                have |= way > 0.0f ? 1u << uint(k) : 0u;
            }
            int2 from;
            hit = denoise_raw_from(have, g_guide, int2(id.xy), guide, from) ? g_reflect_raw.Load(int3(from, 0)).a : 0.0f;
        }
#else
        RrLobe lobe;
        lobe.way = hit;
        lobe.moves = 0.0f;
        lobe.motion = float2(0.0f, 0.0f);
        const int2 size = int2(int(width), int(height));
        const float turn = lit ? rr_turn(int2(id.xy), size, guide) : 0.0f;
        if ((g_pass.w & 1u) != 0u) {
            // A bevel shows a whole room in a pixel, a wide lobe for all its polish: its ray is one of many too.
            lobe = rr_lobe(int2(id.xy), size, guide, rr_lobe_held(rt_curved_rough(guide_roughness, turn)));
        }
        hit = lobe.way;
        // R2: a ray that met nothing (kNoOccluder) has an image at infinity, moving with the camera's turn.
        // A ray of no length, or none traced, has no image: the surface's own motion stands alone. The wider the lobe the
        // more what it shows stays with the surface too.
        const float image_at = hit >= kNoOccluder ? kRrFarImage : hit;
        const float3 at = rt_eye_ray(g_ray, centre) * guide.r;
        const float4 motion = g_motion.Load(here);
        specular_motion = rr_surface_motion(motion, at, centre);
        const float share = image_at > 0.0f ? rr_mirror_share(guide_roughness) * rr_turn_share(turn) : 0.0f;
        if (share > 0.0f) {
            const float3 facing = dot(eye_normal, look) < 0.0f ? eye_normal : rt_unpack_normal(guide.a);
            const float2 still = rr_mirror_motion(int2(id.xy), size, guide, motion, at, look, facing, image_at, guide_roughness);
            specular_motion = lerp(specular_motion, lerp(still, lobe.motion, lobe.moves), share);
        }
        diffuse_hit = (g_pass.w & 4u) != 0u ? rr_diffuse_hit(int2(id.xy), size, guide.r) : kNoOccluder;
#endif
    }
    if (layer) {
        const float3 n2 = rt_unoct(g_normals2.Load(here).rg);
        const float2 halves = g_layer_item2.Load(here);
        const uint item2 = uint(halves.x + 0.5f) | uint(halves.y + 0.5f) << 10u;
        const uint ior_bits = item2 != 0u ? g_items.Load(g_at.x + (item2 - 1u) * kItemBytes + 60u) >> 12u & 255u : 0u;
        const float ior = ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : 1.333f;
        const float f0 = ((ior - 1.0f) / (ior + 1.0f)) * ((ior - 1.0f) / (ior + 1.0f));
        const float c = saturate(abs(dot(n2, look)));
        const float f = f0 + (1.0f - f0) * pow(1.0f - c, 5.0f);
        // R4: at a steep look what the eye sees is the opaque surface (clear water's floor), at a grazing one the layer's mirror: its waves' normal
        // and roughness, its image far off. Where nothing opaque stands behind it the layer is alone.
        const float over = guide.a == 0.0f ? 1.0f : rr_layer_share(f);
        diffuse *= 1.0f - f;
        specular = specular * (1.0f - f) + f;
        const float3 facing2 = normalize(float3(dot(g_pass_value[0].xyz, n2), dot(g_pass_value[1].xyz, n2), dot(g_pass_value[2].xyz, n2)));
        const float3 between = lerp(guide_normal, facing2, over);
        guide_normal = dot(between, between) > 1e-4f ? normalize(between) : facing2;
        const float roughness2 = saturate(g_material2.Load(here).r);
        guide_roughness = lerp(guide_roughness, roughness2, over);
        // Both lengths by how far each moves its image (rr_parallax): the layer's meets nothing.
        hit = rr_parallax_way(guide.r, rr_parallax(guide.r, hit, kNoOccluder) * (1.0f - over), kNoOccluder);
        diffuse_hit = rr_parallax_way(guide.r, rr_parallax(guide.r, diffuse_hit, kNoOccluder) * (1.0f - over), kNoOccluder);
#if !RT_GUIDES_METALFX
        // The layer's own point and its own motion (a bubble, a lens, the sea), its image far off.
        const float3 at2 = rt_eye_ray(g_ray, centre) * guide2.r;
        specular_motion = lerp(specular_motion, lerp(rr_surface_motion(g_motion2.Load(here), at2, centre),
                                                     rr_camera_motion(at2 + look * kRrFarImage, centre), rr_mirror_share(roughness2)), over);
#endif
    }
    // In linear light, as the specular guide and the radiance they divide (S.base holds the colour encoded); half floats
    // (R6).
    // In the light's own primaries (rt_light_boundary.hlsl g_pass.y bit 2): one word for both (rt_denoiser.h GuideForm).
    const bool rec709 = (g_pass.w & 16u) != 0u;
    // a: whose picture stands here, for the way to light (rt_light_boundary.hlsl): 0 a finished one, 2 a clear layer over one, between them the tracer's,
    // by how much light the pixel sends back.
    const float sends = clamp(pbr_luminance(diffuse) + pbr_luminance(specular), 1.0f / 256.0f, 1.0f);
    g_diffuse[id.xy] = rt_finite(float4(rec709 ? rt_brought_in(diffuse) : pbr_rec709_to_rec2020(diffuse), lit ? sends : layer ? 2.0f : 0.0f));
    g_specular[id.xy] = rt_finite(float4(rec709 ? rt_brought_in(specular) : pbr_rec709_to_rec2020(specular), 1.0f));
#if RT_GUIDES_METALFX
    g_normal_roughness[id.xy] = rt_finite(float4(guide_normal, 0.0f));
    g_roughness[id.xy] = rt_finite(guide_roughness);
    g_left_alone[id.xy] = layer && (g_pass.w & 32u) != 0u ? 1.0f : 0.0f;
#else
    g_normal_roughness[id.xy] = rt_finite(float4(guide_normal, guide_roughness));
#endif
    // A miss is kNoOccluder in R raw (rt_reflect.hlsl), FP16_MAX: the guide's own sky value (DLSS-RR 3.4.9).
    g_hit[id.xy] = rt_finite(min(hit, kNoOccluder));
#if !RT_GUIDES_METALFX
    g_diffuse_hit[id.xy] = rt_finite(diffuse_hit);
    // What the mirror shows, not the mirror (rt_rr_motion.hlsli): worked out above with the surface that gives the other guides.
    // Less the jitter's step: every motion above was found through jittered rays.
    g_specular_motion[id.xy] = rt_finite(specular_motion - rr_jitter_step(g_ray, g_ray_before));
#endif
}
