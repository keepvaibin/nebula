// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The reflections: the specular lobe of every lit surface of the opaque layer, traced up to a roughness (High and
// Ultra 0.7, Medium 0.55 on metal and 0.45 on all else, Low 0.35 and 0.25: past it the lobe is so wide that the sky and bounce light I stands for it; brushed and
// glossy metal, a saucer at 0.3, is traced; glass and water at any). One ray along the view turned at the smooth normal, a
// mirror's own under roughness 0.03, else about a normal of the GGX distribution as the view sees it (Heitz 2018), from the
// frame's blue noise, drawn again where it falls under the smooth or the geometric surface. Every pixel its own at High and
// Ultra; below, every other pixel of a checkerboard that turns each frame ((x ^ y ^ frame) & 1), the ones left out marked
// (a -1) and filled by the denoiser's first pass from the four beside them.
// This pass lights what those rays met. They are cast before it by a pass of their own (rt_reflect_trace.hlsl) and come in the order rt_hit_order.hlsl
// put them in: each thread takes a ray of its square of 32 x 32, so a group of threads reads one material (rt_hit_record.hlsli).
// Where the ray lands: that surface's radiance by the shared model (rt_hit_radiance: its sun traced, the grid's lights, or all the
// light the frame before's picture had on that very surface), a glowing thing as it shines, a clear thing seen through (rt_look);
// where it meets nothing, the sky's dome along it as the eye sees it (the miss rule). The sun's mirror image is its highlight
// (rt_reflect_out.hlsl), never a ray's.
// A surface under a clear coat mirrors twice, its coat's lobe and its own: a ray takes either by the light it carries
// (rt_mirror.hlsli mirror_choose). Below High a ray's hit takes the lamps' light without a shadow ray of its own, where neither the screen nor the
// light cache knows it, and a metal it meets sends no further ray. A glowing body of the lamps' list shows here by the share its lamp's highlight leaves
// (shade_core.hlsli shade_lamp_share).
// Writes R raw: rgb the radiance seen, demodulated (the specular albedo pbr_mirrors is the composite's, rt_reflect_out.hlsl), a the
// ray's length (0: the pixel does not reflect; -1: no ray this frame). And of what the ray met (ReflectHitInfo): xy how far its
// mirror image moved on the picture since the frame before, pixels (previous less current, as the surface's motion); z 1 where it
// is a thing that moves or bends by itself, 2 more where the light it brings changes by itself (rt_history.hlsli rt_met_told: a pulsing lamp, a picture that runs
// over its surface, water, a particle, first met or on the way), which the denoiser holds for fewer frames; w how surely the image is that one point's: 1 for a
// mirror, falling as the lobe widens. xy, w and the 1 are 0 where nothing was met or a still thing was: what stands still a denoiser follows by the ray's length
// (rt_rr_motion.hlsli, rt_denoise_preblur.hlsl). A reflection followed by the move of what it shows does not smear a walking body over a floor.
// Pass constants: rt_reflect_ray.hlsli's (g_pass.y the preset: at 2 and 3 the lights are shadowed at hits; g_pass.z bits 3 and 5 the checkerboards);
// g_pass.z bit 0 the light on what the frame before showed (t13: the lamps' and the bounce's in one:
// the denoiser's short memory, DiffuseFast, or LightSeen where another follows) is there to read, bit 2 the local lights' highlights are drawn (a glowing body leaves its lamp's share to them), bit 4 what
// the denoiser showed of that light is there too (t16); g_pass.w the shading frame's first byte in t4.
#define NEBULA_RT_SHARC 1
#define RT_LOOK_PAINT 1  // its sharp mirrors show the paint on a surface
#define RT_LOOK_GIVEN 1  // what each ray meets first is known (g_look_first)
#define RT_LOOK_CHANGES 1  // and whether it changes by itself is told on
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"
#include "rt_environment.hlsli"
#include "rt_reflect_ray.hlsli"

Texture2D<uint2> g_lately_before : register(t13);  // the light on what the frame before showed, as it is lately (g_pass.z bit 0)
Texture2D<float4> g_normals_before : register(t14);
Texture2D<float4> g_shown_before : register(t16);  // the same as the denoiser showed it (DiffuseOut; g_pass.z bit 4)
Texture2D<uint4> g_hits : register(t17);   // what each pixel's ray met first (rt_reflect_trace.hlsl)
Texture2D<float4> g_guide_before : register(t18);
Texture2D<uint> g_order : register(t19);   // the pixel each thread takes (rt_hit_order.hlsl)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_raw : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_hit_info : register(u1);

#include "rt_mirror_sprites.hlsli"  // mirror_sprites: the particles on a mirror ray's way

#include "rt_offset.hlsli"  // offset_ray_toward: the metal bounce's start, off its face on the side it leaves
#include "rt_denoise_common.hlsli"  // the image's place: rt_mirrored, denoise_bulge
#include "rt_rr_motion.hlsli"       // rr_mirror_share

// The particles and the shells on a ray's way (mirror_sprites, g_look_shells) are drawn into a lobe of kFineRough at most, what a metal it
// meets mirrors (rt_metal_next) into one of kBounceRough, each where it mirrors at least kFineLeast. In a wider lobe a halo is spread past
// seeing: it only laid a second, paler highlight beside each lamp's own (path-traced: none), for a third of the pass.
static const float kFineRough = 0.1f, kBounceRough = 0.35f, kFineLeast = 0.04f;
static const float kSpriteTells = 0.03f;  // how far (perceived) particles turn a ray's light before it is told as one that changes

// Metal in metal (audit 05 S1b): a mirror ray that meets a smooth metal (a saucer, a coin, a polished rim) traces one
// more mirror ray from it, and the metal shows what that ray meets, not the sky or the cache's flat light: a chrome
// sphere in a chrome floor reflects the world twice, as it does to the eye. Up to the roughness the reflections
// themselves trace a lobe at for metal (the saucer's 0.3); past it the metal's lobe is wide enough for the cache.
static const float kMetalInMetalRough = 0.3f;

bool rt_metal_in_metal(RtHit h) {
    return !(h.glows && !h.glow_body) && h.metal >= kMetalInMetalMetal && h.roughness < kMetalInMetalRough;
}

// The surface a smooth metal hit `h` reflects along its own mirror direction: true with that surface (`next`) and its
// indirect light (`o`: the cache's, else the sky's about it) for the caller to shade; false with `sky` the light of a
// miss (the dome along the ray, as the eye sees it) or of the sky's own mesh.
bool rt_metal_next(RtHit h, inout uint seed, out RtHit next, out float3 o, out float3 sky) {
    const float3 dir = reflect(-h.view, h.ns);
    const float3 from = offset_ray_toward(h.at, h.ng, dir);
    uint item, triangle_;
    float2 where_;
    float far_;
    next = h;
    o = sky = float3(0.0f, 0.0f, 0.0f);
    if (!rt_closest(from, dir, kReflectReach, kMaskSeen, item, triangle_, where_, far_)) {
        sky = rt_sky_light(dir);  // the miss rule, in the lighting sky
        return false;
    }
    rt_hit_read(item, triangle_, where_, far_, from, dir, 0.05f, next);
    if ((next.item_flags & kItemSky) != 0u) {
        sky = rt_sky_patch(rt_dome_light(next));
        return false;
    }
    o = rt_sky_about(next.ns);
    float3 known;
    if (rt_sharc_find(next.at, next.ns, seed, known)) {
        o = known;
    }
    return true;
}

// Where the point the ray met stood in the frame before's eye space. A thing that moves or bends by itself: the same point of its
// triangle by that frame's rows (rt_surface.hlsl surface_before), the triangle found by a ray no longer than the hit's own skin.
// `own` false: it moves with the world alone.
float3 stood_before(RtHit h, float3 dir, float far_, out bool own) {
    own = false;
    const uint at = g_at.x + h.item * kItemBytes;
    [branch] if ((h.item_flags & kItemDynamic) != 0u) {
        const float skin = 0.002f * far_ + 0.5f;
        uint item, triangle_;
        float2 where_;
        float t;
        if (rt_closest(h.at - dir * skin, dir, 2.0f * skin, kMaskSeen, item, triangle_, where_, t) && item == h.item &&
            !rt_ring_hit(triangle_)) {
            const uint4 w0 = RT_WIDE(g_items, at);
            if (w0.z < kMeshNone) {
                const RtCorners c = rt_corners(w0, RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u), g_items.Load(at + 76u), g_items.Load(at + 88u), triangle_);
                const uint first_row = g_items.Load(at + 52u);
                const float3 weight = float3(1.0f - where_.x - where_.y, where_.x, where_.y);
                float3 before = float3(0.0f, 0.0f, 0.0f);
                [loop] for (uint k = 0u; k < 3u; ++k) {
                    const uint row = mesh_at(8u) + first_row * 16u + c.matrix_[k] * 96u;
                    const float4 p = float4(c.own[k], 1.0f);
                    before += float3(dot(asfloat(RT_WIDE(g_rows, row)), p), dot(asfloat(RT_WIDE(g_rows, row + 16u)), p), dot(asfloat(RT_WIDE(g_rows, row + 32u)), p)) *
                              (k == 0u ? weight.x : k == 1u ? weight.y : weight.z);
                }
                own = true;
                return before;
            }
        }
    }
    return mul(float3x4(g_before[0], g_before[1], g_before[2]), float4(h.at, 1.0f));
}

// ReflectHitInfo of a ray that met `h` first (z 1: it moves by itself).
float4 hit_told(int2 pixel, float4 guide, float3 n, float roughness, RtHit h, float3 dir, float far_, int2 size) {
    const float4 motion = g_motion.Load(int3(pixel, 0));
    if (!(motion.z > 0.0f) || g_kept.z == 0u) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const float2 centre = float2(pixel) + 0.5f;
    float3 normal_before = rt_normal_before(n);
    if (rt_surface_moves(pixel, guide.r, motion)) {
        normal_before = rt_faced_then(g_guide_before, g_normals_before, centre + motion.xy, size, guide, motion.z, normal_before);
    }
    bool own;
    const float3 seen = stood_before(h, dir, far_, own);
    const float3 image = rt_mirrored(seen, rt_eye_ray(g_ray_before, centre + motion.xy) * motion.z, normal_before,
                                     denoise_bulge(g_guide, g_normals, pixel, guide, size));
    float2 pixel_before;
    if (!rr_seen_before(g_ray_before, image, pixel_before)) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    return float4(clamp(pixel_before - centre, -30000.0f, 30000.0f), own ? 1.0f : 0.0f, rr_mirror_share(roughness));
}

void reflect_at(uint2 px, int2 size, RtRayHit hit) {
    rt_shade_begin(g_pass.w);
    const MirrorRay ray = mirror_ray(px);
    const float4 guide = ray.guide, material = ray.material;
    const float3 n = ray.n, from = ray.from, dir = ray.dir;
    const PbrSurface made = ray.made;
    const float mirrors = ray.mirrors, roughness = ray.roughness;
    uint seed = ray.seed;
    const bool lamps_shine = (g_pass.z & 4u) != 0u && rt_part(kPartLights) >= 2u;  // their highlights are there (rt_lights.hlsl)
    float4 told = float4(0.0f, 0.0f, 0.0f, 0.0f);  // ReflectHitInfo
    const float cone = abs(g_ray.x) + 0.5f * roughness;
    const bool fine = roughness <= kFineRough && mirrors >= kFineLeast, bounces = g_pass.y >= 2u && roughness <= kBounceRough && mirrors >= kFineLeast;
    // One walk (rt_look): a clear thing met is seen through, as every other looking ray sees it (as the second layer's
    // mirror, rt_apply.hlsl); a miss reads the dome along the ray's direction from the eye (the miss rule). far_ is the
    // way to the first thing met (kReflectReach where none).
    g_look_shells = fine;  // the bubbles and barriers on its way (rt_look_shells)
    g_look_first = hit;
    RtLook look_ = rt_look(from, dir, kReflectReach, cone, kClearFaces, true);
    g_look_shells = false;
    bool changes = look_.changes;  // the light the ray brings changes by itself
    if (look_.hit && look_.h.listed && lamps_shine) {
        look_.h.emission *= 1.0f - shade_lamp_share(true, roughness);  // the rest is its lamp's highlight
    }
    const uint klass = uint(material.b * 255.0f + 0.5f) & 15u;
    const bool clear_ = klass == kRtGlass || klass == kRtWater;
    // The glow a dim sky is lit by (rt_sky_glow) is no thing the eye sees: metal, whose colour is its mirror, keeps it; on paint, stone and
    // a clear coat it lay as a grey veil over the colour of every wall in space.
    const float3 there = lerp(look_.shown, rt_sky_unglowed(look_.shown, dir), clear_ ? 0.0f : 1.0f - made.metalness);
    float3 end = rt_sky_mirrored(there, roughness, clear_ ? 1.0f : mirrors);
    if (look_.hit) {
        float3 o = rt_sky_about(look_.h.ns), lamps = float3(0.0f, 0.0f, 0.0f);
        bool shown = false;  // `lamps` is known
        s_rt_lobe_wide = roughness >= 0.03f ? 2.0f * roughness * roughness : 0.0f;  // a normal's turn turns the way by twice as much
        s_rt_sun_seen = float4(0.0f, 0.0f, 0.0f, 0.0f);
        if (look_.faces == 0u) {
            // A thing met first (no clear face before it) takes all the light the frame before's picture had on it, the lamps' and the
            // bounce's in one; else the radiance cache's or the open sky's, with the grid's lamps. The two are told apart by the cache's:
            // what the thing mirrors is the sky as far as the bounce says it is open to it, and the lamps'. All of it taken for the
            // bounce, a black floor mirrored the lit room about it as a grey haze.
            float3 known;
            float4 lately;
            int3 at_then;
            if (rt_sharc_find(look_.h.at, look_.h.ns, seed, known)) {
                o = known;
            }
            // Where the lobe is wider at the thing than the cell that was found, the pixel is a mean over more than the cell is: the sun and the lamps are the cell's.
            // A smooth mirror shows a shadow's own edge, and casts its rays.
            if (s_rt_lobe_wide * look_.far_ > s_sharc_size && rt_hit_direct_known(look_.h, lamps)) {
                shown = true;
            } else if ((g_pass.z & 1u) != 0u && rt_screen_cache_before(g_guide_before, g_lately_before, look_.h, at_then, lately)) {
                shown = true;
                // The shown light held to the short memory, which is each pixel's own and has the grain of its few frames.
                known = (g_pass.z & 16u) != 0u ? rt_light_lately(g_shown_before.Load(at_then).rgb, lately) : lately.rgb;
                o = min(o, known);
                lamps = known - o;
            }
            if (look_.met && (look_.h.item_flags & kItemDynamic) != 0u) {
                told = hit_told(int2(px), guide, n, roughness, look_.h, dir, look_.far_, size);
            }
        }
        // A smooth metal met: what it reflects is one more mirror ray's light (metal in metal). The surface that ray
        // meets is shaded first, by the same call as the metal after it (one shading in the shader, not two): its
        // light is the metal's `o`.
        RtHit bounce = look_.h;
        float3 bounce_o = o;
        uint first = 1u;
        uint given = 0u;
        if (bounces && look_.faces == 0u && rt_metal_in_metal(look_.h)) {
            float3 sky;
            given = kRtShadeMirrorGiven;  // its own mirror way was traced: `o` is that light
            if (rt_metal_next(look_.h, seed, bounce, bounce_o, sky)) {
                first = 0u;
                changes = changes || rt_item_changes(bounce.item);
            } else {
                o = sky;
            }
        }
        const uint lamp_ray = g_pass.y >= 2u ? kRtShadeLightRay : 0u;
        const float4 sun_known = s_rt_sun_seen;  // (the thing met's, not that of what a metal of it mirrors)
        [loop] for (uint shade = first; shade < 2u; ++shade) {
            const bool metal_hit = shade == 1u;
            if (metal_hit) {
                bounce = look_.h;  // (a struct is chosen by assignment: HLSL's ?: takes numbers alone)
            }
            s_rt_sun_seen = metal_hit ? sun_known : float4(0.0f, 0.0f, 0.0f, 0.0f);
            const float3 sent = rt_hit_radiance_with(bounce, rt_sun_solid() | (metal_hit ? kRtShadeSunRay | lamp_ray | given : kRtShadeSunRay | kRtShadeLighting | kRtShadeLampsShown),
                                                     metal_hit ? o : bounce_o, metal_hit && shown, lamps, seed);
            if (metal_hit) {
                end = sent;
            } else {
                o = max(sent, 0.0f);
            }
        }
    }
    s_rt_lobe_wide = 0.0f;
    float3 seen = look_.added + look_.tint * end;
    // The sprites before the first thing the ray met (look_.far_, from `from`): they lie over all of it, untinted.
    // The hit's own far is its last leg's, from the last pane it passed (C8): a ray through glass cut them short.
    [branch] if (fine) {
        const float3 bare = seen;
        seen = mirror_sprites(from, dir, look_.met ? look_.far_ : kReflectReach, cone, seen);
        changes = changes || rt_apart(rt_perceive(seen), rt_perceive(bare)) > kSpriteTells;
    }
    told.z = rt_met_told(told.z > 0.5f, changes);
    g_hit_info[px] = rt_finite(told);
    // The length within half precision's finite range (kNoOccluder: nothing met): a value over it converts to the
    // largest finite one on D3D12 but may be Inf on Vulkan, and Inf - Inf in the filters' weights is NaN.
    g_raw[px] = rt_finite(float4(rt_radiance(ray.weight * seen, 64.0f), clamp(look_.far_, 1.0f, kNoOccluder)));
}

[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
    uint width, height;
    g_raw.GetDimensions(width, height);
    const uint2 px = order_ray(thread.xy, g_order.Load(int3(thread.xy, 0)));
    if (px.x >= width || px.y >= height) {
        return;
    }
    const RtRayHit hit = rt_hit_unpack(g_hits.Load(int3(px, 0)));
    if (hit.kind <= kRayLeftOut) {
        g_raw[px] = float4(0.0f, 0.0f, 0.0f, hit.kind == kRayLeftOut ? -1.0f : 0.0f);
        g_hit_info[px] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    reflect_at(px, int2(width, height), hit);
}
