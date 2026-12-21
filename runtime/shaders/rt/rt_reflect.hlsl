// SPDX-FileCopyrightText: 2026 keepvaibin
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
// A surface under a clear coat mirrors twice, its coat's lobe and its own: a ray takes either by the light it carries
// (rt_mirror.hlsli mirror_choose). A glowing body of the lamps' list shows here by the share its lamp's highlight leaves
// (shade_core.hlsli shade_lamp_share).
// Writes R raw: rgb the radiance seen, demodulated (the specular albedo pbr_mirrors is the composite's,
// rt_reflect_out.hlsl), a the ray's length (0: the pixel does not reflect), which the filter over time reprojects the
// mirror image by (the in-lobe hit distance a reflection denoiser reprojects by). What the rays saw alone: the local
// lights' highlights (rt_lights.hlsl LightsSpec) have their own filter on the surface (rt_lights_time.hlsl).
// Pass constants: g_pass.y 3 Ultra (High, a second ray where the history wants it: second_ray_wanted), 2 High (every
// reflecting class, the lights shadowed at hits), 1 below High (Medium and Low, by the part's level: their roughness,
// traced_rough); g_pass.z bit 0 the sky and bounce light's I is there to read, bit 1 the walk before's local lights
// (LampsSeen, t16: rt_screen_lights), bit 2 the local lights' highlights are drawn (a glowing body leaves its lamp's share to them), bit 4 the walk before's guide and frames
// (t18, t19) are reflect-time's own history; g_pass.w the shading frame's first byte in t4.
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
Texture2D<float4> g_base : register(t15);
Texture2D<float4> g_added_before : register(t16);    // the walk before's D out: the screen's own lamps at hits
Texture2D<float4> g_guide_before : register(t18);    // the walk before's guide (Ultra's second ray: below)
Texture2D<float4> g_frames_before : register(t19);   // the walk before's n (rt_reflect_time.hlsl g_frames)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_raw : register(u0);

static const float kReflectReach = 4000000.0f;
static const uint kLobeDraws = 4u;  // draws of the lobe before the mirror's own direction

// The roughness up to which the presets below High trace a lobe (the task w7-rt-unified-passes): Medium 0.55, Low 0.35
// (past it the sky and bounce light I stands for what the lobe mirrors, as past High's kTracedRoughHigh).
static const float kTracedRoughMediumPreset = 0.55f, kTracedRoughLow = 0.35f;

// The roughness the reflections trace up to: High's (g_pass.y 2 and 3), else by the reflections' own level (Medium 2,
// Low 1).
float traced_rough() {
    return g_pass.y >= 2u ? kTracedRoughHigh : rt_part(kPartReflect) >= 2u ? kTracedRoughMediumPreset : kTracedRoughLow;
}

// Whether the reflections pass writes a surface's reflection under the preset: glass and water always, any lit
// class up to the preset's roughness (traced_rough) or under a clear coat.
bool reflects(uint bits, float roughness, uint item) {
    const uint klass = bits & 15u;
    if (klass == kRtGlass || klass == kRtWater) {
        return true;
    }
    return mirror_lit(bits) && (roughness <= traced_rough() || mirror_coated(item));
}

#include "rt_mirror_sprites.hlsli"  // mirror_sprites: the particles on a mirror ray's way

// How far over the face a mirror ray turned under it is laid (rt_reflect main): along the face, just off it.
static const float kReflectLift = 0.02f;

#include "rt_offset.hlsli"  // offset_ray_toward: the metal bounce's start, off its face on the side it leaves
#include "rt_same_surface.hlsli"  // rt_same_surface_before: the history's tap on the pixel's surface
#include "rt_lobe.hlsli"          // rt_lobe_rough: the roughness reflect-time sets its frames by
#include "rt_history.hlsli"       // rt_mirror_rays, rt_rays_turn: the rays of a block

// Ultra's second ray for a rough lobe or a coat, where the history wants it: while the average over time
// (rt_reflect_time.hlsl) holds a quarter of its frames or fewer (a pixel just uncovered, a moving thing, a surface
// not seen before), both rays; from a quarter to a half, the second with a chance falling to none; past a half, one.
// The frames at a roughness are reflect-time's own, and its n read where the frame before saw the surface (one tap, the
// shared surface test); a pixel with no such history (g_pass.z bit 4 clear: the walk before's frames are not this
// average's) takes both. Each frame's estimate is the mean of its rays: one ray or two, the same light on average,
// with the history's frames doing what the second ray did once they are held. A chance, not a cut: no line where
// the count changes moves across a surface as the camera turns.
bool second_ray_wanted(uint2 px, float4 guide, float material_rough, inout uint seed) {
    if ((g_pass.z & 16u) == 0u) {
        return true;
    }
    const float4 motion = g_motion.Load(int3(px, 0));
    uint width, height;
    g_raw.GetDimensions(width, height);
    const int2 from = int2(floor(float2(px) + 0.5f + motion.xy));
    if (!(motion.z > 0.0f) || any(from < 0) || from.x >= int(width) || from.y >= int(height)) {
        return true;
    }
    if (!rt_same_surface_before(guide, g_guide_before.Load(int3(from, 0)), motion.z)) {
        return true;
    }
    const float roughness = rt_lobe_rough(int2(px), material_rough);
    const float frames = lerp(8.0f, 32.0f, saturate((roughness - 0.05f) / 0.25f)) * fb_history_scale();
    const float held = g_frames_before.Load(int3(from, 0)).r / frames;
    return rt_random(seed) < saturate((0.5f - held) / 0.25f);
}

// Metal in metal (audit 05 S1b): a mirror ray that meets a smooth metal (a saucer, a coin, a polished rim) traces one
// more mirror ray from it, and the metal shows what that ray meets, not the sky or the cache's flat light: a chrome
// sphere in a chrome floor reflects the world twice, as it does to the eye. Up to the roughness the reflections
// themselves trace a lobe at for metal (the saucer's 0.3); past it the metal's lobe is wide enough for the cache.
static const float kMetalInMetalRough = 0.3f;
static const float kMetalInMetalMetal = 0.5f;  // a hit this metallic or more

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


// How many of the block's four rays this frame casts at High and Ultra (rt_history.hlsli rt_mirror_rays): `px` the pixel whose
// turn it is. All where the four are not one material, where the frame before saw another surface there, or where it has had
// fewer than two rays: a new surface is seen at once.
uint block_rays(uint2 block, uint2 px) {
    const float4 m = g_material.Load(int3(block, 0));
    const float3 near_ = float3(0.05f, 0.02f, 0.001f);  // roughness, metalness, class and flags
    if (any(abs(g_material.Load(int3(block + uint2(1u, 0u), 0)).rgb - m.rgb) > near_) ||
        any(abs(g_material.Load(int3(block + uint2(0u, 1u), 0)).rgb - m.rgb) > near_) ||
        any(abs(g_material.Load(int3(block + uint2(1u, 1u), 0)).rgb - m.rgb) > near_)) {
        return 4u;
    }
    const int3 here = int3(px, 0);
    const float4 guide = g_guide.Load(here);
    const uint item = g_item_map.Load(here).x;
    if (guide.a == 0.0f || (g_pass.z & 16u) == 0u || !reflects(uint(m.b * 255.0f + 0.5f), m.r, item)) {
        return 4u;
    }
    const float3 look = normalize(rt_eye_ray(g_ray, float2(px) + 0.5f));
    const PbrSurface made = mirror_surface(item, m, g_base.Load(here).rgb);
    const uint rays = rt_mirror_rays(pbr_luminance(pbr_mirrors(pbr_look(made, abs(dot(rt_unpack_normal(guide.a), look)), 0.0f, kRtFlat))));
    if (rays == 4u) {
        return 4u;
    }
    const float4 motion = g_motion.Load(here);
    uint width, height;
    g_raw.GetDimensions(width, height);
    const int2 from = int2(floor(float2(px) + 0.5f + motion.xy));
    if (!(motion.z > 0.0f) || any(from < 0) || from.x >= int(width) || from.y >= int(height) ||
        !rt_same_surface_before(guide, g_guide_before.Load(int3(from, 0)), motion.z) || g_frames_before.Load(int3(from, 0)).r < 1.5f) {
        return 4u;
    }
    return rays;
}

// A thread is a block of 2 x 2 pixels (a grid of half the width and height, the walk's dispatch) and casts the block's rays one
// after another: where a block casts one, so do its neighbours in the wave, and the waves trace whole; a thread a pixel left three
// of four lanes idle, and the pass cost nearly what all the rays do. A block that is not one surface (a strip one pixel
// wide, an edge) casts all four: its neighbours' rays are another surface's, so the filter had nothing of its own to hold.
// One surface's block: below High one ray a frame, in turn (12.2 item 6: the rays of half resolution, the picture's edges kept at
// full); at High and Ultra as many as what it mirrors shows (block_rays). Raw signals for an outside denoiser: a thread a pixel,
// every ray.
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_raw.GetDimensions(width, height);
    if (g_pass.x != 0u) {
        return;
    }
    const bool blocks = (g_more.z & 2048u) == 0u;
    const uint2 block = blocks ? id.xy * 2u : id.xy;
    uint cast = blocks ? 15u : 1u;  // the pixels whose rays are cast (bit x + 2 y)
    if (blocks && block.x < width && block.y < height) {
        const uint own = g_item_map.Load(int3(block, 0)).x;
        if (g_item_map.Load(int3(block + uint2(1u, 0u), 0)).x == own && g_item_map.Load(int3(block + uint2(0u, 1u), 0)).x == own &&
            g_item_map.Load(int3(block + uint2(1u, 1u), 0)).x == own) {
            const uint turn = firstbitlow(rt_rays_turn(g_more.y, 1u));
            cast = rt_rays_turn(g_more.y, g_pass.y < 2u ? 1u : block_rays(block, block + uint2(turn & 1u, turn >> 1u)));
        }
    }
    const bool every = cast == 15u || !blocks;
    // The pixels left out say so (a -1), and the filter over time keeps their history.
    [loop] for (uint left = blocks ? 15u & ~cast : 0u; left != 0u; left &= left - 1u) {
        const uint k = firstbitlow(left);
        const int3 here = int3(block + uint2(k & 1u, k >> 1u), 0);
        const float4 material = g_material.Load(here);
        g_raw[here.xy] = float4(0.0f, 0.0f, 0.0f,
                                g_guide.Load(here).a == 0.0f || !reflects(uint(material.b * 255.0f + 0.5f), material.r, g_item_map.Load(here).x) ? 0.0f : -1.0f);
    }
    [loop] for (uint todo = cast; todo != 0u; todo &= todo - 1u) {
        const uint k = firstbitlow(todo);
        const uint2 px = block + uint2(k & 1u, k >> 1u);
        if (px.x >= width || px.y >= height) {
            continue;
        }
        const int3 here = int3(px, 0);
        const float4 guide = g_guide.Load(here);
        const float4 material = g_material.Load(here);
        const uint bits = uint(material.b * 255.0f + 0.5f);
        if (guide.a == 0.0f || !reflects(bits, material.r, g_item_map.Load(here).x)) {
            g_raw[px] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            continue;
        }
        rt_shade_begin(g_pass.w);
        const RtSurface s = rt_surface(int2(px), guide, g_normals.Load(here), g_motion.Load(here).w);
        const float3 look = normalize(s.at);
        const float3 n = dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal;
        uint seed = rt_seed(px, g_more.y, 41u);
        // One ray (two at Ultra for a rough face); where it meets nothing, the sky along it.
        const PbrSurface made = mirror_surface(g_item_map.Load(here).x, material, g_base.Load(here).rgb);
        const PbrLook shares = pbr_look(made, -dot(n, look), 0.0f, kRtFlat);
        const bool lamps_shine = (g_pass.z & 4u) != 0u && rt_part(kPartLights) >= 2u;  // their highlights are there (rt_lights.hlsl)
        float far_ = kReflectReach;
        const uint rays = g_pass.y >= 3u && every && (made.roughness >= 0.03f || shares.coat > 0.0f) &&
                          second_ray_wanted(px, guide, material.r, seed) ? 2u : 1u;
        float3 seen_sum = float3(0.0f, 0.0f, 0.0f);
        for (uint ray_ = 0u; ray_ < rays; ++ray_) {
            float roughness;
            float3 lobe_weight;
            mirror_choose(made, shares, shares.coat > 0.0f ? rt_random(seed) : 0.0f, roughness, lobe_weight);
            // A direction of the lobe, as often as the surface sends light along it (rt_ggx_way): with one ray a pixel the
            // estimate is the lobe's mean.
            float3 dir = reflect(look, n);
            if (roughness >= 0.03f) {
                const float2 u = ray_ == 0u ? rt_sample(px, g_more.y, kSampleReflect) : rt_random2(seed);
                dir = rt_ggx_way(n, -look, s.normal, roughness * roughness, kLobeDraws, u, seed);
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
            RtLook look_ = rt_look(from, dir, kReflectReach, cone, kClearFaces, true);
            g_look_shells = false;
            if (look_.hit && look_.h.listed && lamps_shine) {
                look_.h.emission *= 1.0f - shade_lamp_share(true, roughness);  // the rest is its lamp's highlight
            }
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
                              rt_screen_lights(g_guide, g_added_before, look_.h, d_seen);
                }
                // A smooth metal met: what it reflects is one more mirror ray's light (metal in metal). The surface that ray
                // meets is shaded first, by the same call as the metal after it (one shading in the shader, not two): its
                // light is the metal's `o`.
                RtHit bounce = look_.h;
                float3 bounce_o = o;
                uint first = 1u;
                uint given = 0u;  // the metal's own mirror way was traced: `o` is its light
                if (look_.faces == 0u && rt_metal_in_metal(look_.h)) {
                    float3 sky;
                    given = kRtShadeMirrorGiven;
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
                    const float3 sent = rt_hit_radiance_with(bounce, rt_sun_solid() | (metal_hit ? kRtShadeSunRay | kRtShadeLightRay | given : kRtShadeSunRay | kRtShadeLighting | kRtShadeLampsShown),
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
            seen_sum += lobe_weight * mirror_sprites(from, dir, look_.met ? look_.far_ : kReflectReach, cone, look_.added + look_.tint * end);
        }
        // What the rays saw alone: the lamps' highlights on the surface are filtered over time on the surface itself
        // (rt_lights_time.hlsl) and added by the specular picture (rt_reflect_out.hlsl), never folded in here (divided by
        // the albedo and moved as the mirror image moves, a raw highlight reached the filters fifty times over).
        const float3 seen = seen_sum / float(rays);
        // The length within half precision's finite range (kNoOccluder: nothing met): a value over it converts to the
        // largest finite one on D3D12 but may be Inf on Vulkan, and Inf - Inf in the filters' weights is NaN.
        g_raw[px] = rt_finite(float4(min(seen, 64.0f), clamp(far_, 1.0f, kNoOccluder)));
    }
}
