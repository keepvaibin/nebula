// SPDX-License-Identifier: GPL-3.0-only
// The reflections: the specular lobe of every lit surface of the opaque layer, traced up to a roughness (High and
// Ultra 0.7, Medium 0.5: past it the lobe is so wide that the sky and bounce light I stands for it; brushed and glossy
// metal, a saucer at 0.3, is traced; glass and water at any). One ray (Ultra two) along the view turned at the smooth
// normal, a mirror's own under roughness 0.03, else about
// a normal of the GGX distribution as the view sees it (Heitz 2018), from the frame's blue noise, drawn again where it
// falls under the smooth or the geometric surface. Where it lands: that surface's radiance by the shared model
// (rt_hit_radiance: its sun traced, the grid's lights, the screen's own I where the screen shows that very surface),
// a glowing thing as it shines, a clear thing seen through (rt_look); where it meets nothing, the sky's dome along it
// as the eye sees it (the miss rule). The sun's mirror image is its highlight (rt_reflect_out.hlsl), never a ray's.
// Writes R raw: rgb the radiance seen, demodulated (the specular albedo lobes.mirror is the composite's,
// rt_reflect_out.hlsl), a the ray's length (0: the pixel does not reflect), which the filter over time reprojects the
// mirror image by (the in-lobe hit distance a reflection denoiser reprojects by). The local lights' highlights (rt_lights.hlsl LightsSpec) ride along
// over the specular albedo, so the filter takes their noise out with the rest.
// Pass constants: g_pass.y 3 Ultra (High, two rays a pixel), 2 High (every reflecting class, the lights shadowed at
// hits), 1 Medium; g_pass.z bit 0 the
// sky and bounce light's I is there to read, bit 1 the walk before's local lights (LampsSeen, t16), bit 2 the local
// lights' highlights (t14), bit 3 the walk before's blended guide (t17) is bound (rt_screen_lights); g_pass.w the
// shading frame's first byte in t4.
#define NEBULA_RT_SHARC 1
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"
#include "rt_mirror.hlsli"
#include "rt_environment.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_indirect : register(t13);  // this frame's I (rt_indirect_up.hlsl): the screen's own at hits
Texture2D<float4> g_lights_spec : register(t14);  // the local lights' highlights (rt_lights.hlsl), with their albedo
Texture2D<float4> g_base : register(t15);
Texture2D<float4> g_added_before : register(t16);    // the walk before's D out: the screen's own lamps at hits
Texture2D<float4> g_blended_before : register(t17);  // the walk before's blended guide (rt_screen_lights)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_raw : register(u0);

static const float kReflectReach = 4000000.0f;
static const uint kLobeDraws = 4u;  // draws of the lobe before the mirror's own direction

// The pixel's item word 15 (bits 12-19 its index or a metal's kind); 0 where no item is known.
uint mirror_word(int3 here) {
    const uint item = g_item_map.Load(here).x;
    return item != 0u ? g_items.Load(g_at.x + (item - 1u) * kItemBytes + 60u) : 0u;
}

// Whether the reflections pass writes a surface's reflection under the preset: glass and water always, any lit
// class up to the preset's roughness (rt_mirror.hlsli kTracedRough*).
bool reflects(uint bits, float roughness, bool high) {
    const uint klass = bits & 15u;
    if (klass == kRtGlass || klass == kRtWater) {
        return true;
    }
    return mirror_lit(bits) && roughness <= (high ? kTracedRoughHigh : kTracedRoughMedium);
}

#include "rt_mirror_sprites.hlsli"  // mirror_sprites: the particles on a mirror ray's way

// How far over the face a mirror ray turned under it is laid (rt_reflect main): along the face, just off it.
static const float kReflectLift = 0.02f;

#include "rt_offset.hlsli"  // offset_ray_toward: the metal bounce's start, off its face on the side it leaves

// Metal in metal (audit 05 S1b): a mirror ray that meets a smooth metal (a saucer, a coin, a polished rim) traces one
// more mirror ray from it, and the metal shows what that ray meets, not the sky or the cache's flat light: a chrome
// sphere in a chrome floor reflects the world twice, as it does to the eye. Up to the roughness the reflections
// themselves trace a lobe at for metal (the saucer's 0.3); past it the metal's lobe is wide enough for the cache.
static const float kMetalInMetalRough = 0.3f;
static const float kMetalInMetalMetal = 0.5f;  // a hit this metallic or more

bool rt_metal_in_metal(ShadeMaterial hm) {
    return hm.metal >= kMetalInMetalMetal && hm.rough < kMetalInMetalRough;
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
    if (!rt_closest(from, dir, kReflectReach, kMaskSolid | kMaskCutout | kMaskGlow, item, triangle_, where_, far_)) {
        sky = rt_sky_picture(dir);  // the miss rule
        return false;
    }
    rt_hit_read(item, triangle_, where_, far_, from, dir, 0.05f, next);
    if ((next.item_flags & kItemSky) != 0u) {
        sky = rt_sky_lighting(rt_dome_light(next));
        return false;
    }
    o = rt_sky_about(next.ns);
    float3 known;
    if (rt_sharc_find(next.at, next.ns, seed, known)) {
        o = known;
    }
    return true;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_raw.GetDimensions(width, height);
    if (id.x >= width || id.y >= height || g_pass.x != 0u) {
        return;
    }
    const int3 here = int3(id.xy, 0);
    const float4 guide = g_guide.Load(here);
    const float4 material = g_material.Load(here);
    const uint bits = uint(material.b * 255.0f + 0.5f);
    const bool high = g_pass.y >= 2u;
    if (guide.a == 0.0f || !reflects(bits, material.r, high)) {
        g_raw[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    // Medium traces a quarter of the pixels a frame (12.2 item 6: the rays of half resolution, the picture's edges
    // kept at full): one of each 2 x 2 block, the one the frame's turn picks (as the sky and bounce light's), so four
    // frames visit every pixel. The others say so (a -1): the filter over time keeps their history.
    // A block that is not one surface (a strip one pixel wide, an edge) traces every pixel every frame: its neighbours'
    // rays are another surface's, so the filter had nothing of its own to hold (a 2 x 2 stipple along thin strips).
    if (!high && (g_more.z & 2048u) == 0u) {  // raw signals for an outside denoiser: every pixel
        static const uint2 kVisit[4] = {uint2(0u, 0u), uint2(1u, 1u), uint2(1u, 0u), uint2(0u, 1u)};
        const int2 block = int2(id.xy & ~1u);
        const uint own = g_item_map.Load(here).x;
        const bool one_surface = g_item_map.Load(int3(block, 0)).x == own && g_item_map.Load(int3(block + int2(1, 0), 0)).x == own &&
                                 g_item_map.Load(int3(block + int2(0, 1), 0)).x == own && g_item_map.Load(int3(block + int2(1, 1), 0)).x == own;
        if (one_surface && any((id.xy & 1u) != kVisit[g_more.y & 3u])) {
            g_raw[id.xy] = float4(0.0f, 0.0f, 0.0f, -1.0f);
            return;
        }
    }
    rt_shade_begin(g_pass.w);
    const RtSurface s = rt_surface(int2(id.xy), guide, g_normals.Load(here), g_motion.Load(here).w);
    const float3 look = normalize(s.at);
    const float3 n = dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal;
    const float roughness = material.r;  // water's: its waves' (rt_surface.hlsl; was 0)
    uint seed = rt_seed(id.xy, g_more.y, 41u);
    // One ray (two at Ultra for a rough face); where it meets nothing, the sky along it.
    const ShadeMaterial m = mirror_material(bits, material.r, material.g, g_base.Load(here).rgb, mirror_word(here));
    const ShadeLobes lobes = shade_lobes(m, max(-dot(n, look), kShadeNvLeast));
    float far_ = kReflectReach;
    const uint rays = g_pass.y >= 3u && roughness >= 0.03f ? 2u : 1u;
    float3 seen_sum = float3(0.0f, 0.0f, 0.0f);
    for (uint ray_ = 0u; ray_ < rays; ++ray_) {
        // A direction of the lobe the surface can send light along: over both the smooth and the geometric surface. One
        // under either carries no light of this lobe (its G1 is 0); with one ray a pixel the estimate is the lobe's mean,
        // so such a draw is drawn again (white noise from the seed), not turned up: a direction mirrored about the
        // geometric normal is one the lobe does not hold. After kLobeDraws, the mirror's own direction.
        float3 dir = reflect(look, n);
        if (roughness >= 0.03f) {
            float2 u = ray_ == 0u ? rt_sample(id.xy, g_more.y, kSampleReflect) : rt_random2(seed);
            for (uint draw = 0u; draw < kLobeDraws; ++draw) {
                const float3 l = rt_ggx_reflect(n, -look, roughness * roughness, u);
                if (dot(l, n) > 0.0f && dot(l, s.normal) > 0.0f) {
                    dir = l;
                    break;
                }
                u = rt_random2(seed);
            }
        }
        if (dot(dir, s.normal) <= kReflectLift) {
            // The mirror's own under the geometric surface (a smooth normal far off it): laid along the face, lifted
            // kReflectLift off it, where the rays that just clear it go. Flipped in the flat face it jumped to the far
            // side of the normal, and each triangle of a smooth dome showed its own crease at grazing (C8).
            dir = normalize(dir - s.normal * (dot(dir, s.normal) - kReflectLift));
        }
        const float3 from = rt_ray_origin(s, dir);
        const float cone = abs(g_ray.x) + 0.5f * roughness;
        // One walk (rt_look): a clear thing met is seen through, as every other looking ray sees it (as the second layer's
        // mirror, rt_apply.hlsl); a miss reads the dome along the ray's direction from the eye (the miss rule). far_ is the
        // way to the first thing met (kReflectReach where none).
        g_look_shells = true;  // the bubbles and barriers on its way (rt_look_shells)
        const RtLook look_ = rt_look(from, dir, kReflectReach, cone, kClearFaces, true);
        g_look_shells = false;
        if (ray_ == 0u) {
            far_ = look_.far_;
        }
        float3 end = look_.shown;
        if (look_.hit) {
            float3 o = rt_sky_about(look_.h.ns);
            float3 d_seen = float3(0.0f, 0.0f, 0.0f);
            bool d_known = false;
            if (look_.faces == 0u) {
                // A thing met first (no clear face before it) takes what the screen knows of it: its I, and the lamps on it
                // as the screen has them (g_pass.z bit 1: the walk before's), else the grid's.
                float3 known;
                if ((g_pass.z & 1u) != 0u && rt_screen_cache(g_guide, g_indirect, look_.h, known)) {
                    o = known;
                } else if (rt_sharc_find(look_.h.at, look_.h.ns, seed, known)) {
                    o = known;
                }
                d_known = (g_pass.z & 2u) != 0u &&
                          rt_screen_lights(g_guide, g_added_before, g_blended_before, (g_pass.z & 8u) != 0u, look_.h, d_seen);
            }
            // A smooth metal met: what it reflects is one more mirror ray's light (metal in metal). The surface that ray
            // meets is shaded first, by the same call as the metal after it (one shading in the shader, not two): its
            // light is the metal's `o`.
            RtHit bounce = look_.h;
            float3 bounce_o = o;
            uint first = 1u;
            if (look_.faces == 0u && rt_metal_in_metal(rt_hit_material(look_.h, false))) {
                float3 sky;
                if (rt_metal_next(look_.h, seed, bounce, bounce_o, sky)) {
                    first = 0u;
                } else {
                    o = sky;
                }
            }
            [loop] for (uint shade = first; shade < 2u; ++shade) {
                const bool metal_hit = shade == 1u;
                if (metal_hit) {
                    bounce = look_.h;  // (a struct is chosen by assignment: HLSL's ?: takes numbers alone)
                }
                const float3 sent = rt_hit_radiance_with(bounce, metal_hit ? kRtShadeSunRay | kRtShadeLightRay : kRtShadeSunRay | kRtShadeLighting,
                                                         metal_hit ? o : bounce_o, metal_hit && d_known, d_seen, seed);
                if (metal_hit) {
                    end = sent;
                } else {
                    o = max(sent, 0.0f);
                }
            }
        }
        // The sprites before the first thing the ray met (look_.far_, from `from`): they lie over all of it, untinted.
        // The hit's own far is its last leg's, from the last pane it passed (C8): a ray through glass cut them short.
        seen_sum += mirror_sprites(from, dir, look_.met ? look_.far_ : kReflectReach, cone, look_.added + look_.tint * end);
    }
    float3 seen = seen_sum / float(rays);
    if ((g_pass.z & 4u) != 0u) {
        seen += g_lights_spec.Load(here).rgb / max(lobes.mirror, 0.02f);
    }
    // The length within half precision's finite range (kNoOccluder: nothing met): a value over it converts to the
    // largest finite one on D3D12 but may be Inf on Vulkan, and Inf - Inf in the filters' weights is NaN.
    g_raw[id.xy] = rt_finite(float4(min(seen, 64.0f), clamp(far_, 1.0f, kNoOccluder)));
}
