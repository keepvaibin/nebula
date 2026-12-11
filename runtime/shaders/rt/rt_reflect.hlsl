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
// mirror image by (NRD's in-lobe hit distance). The local lights' highlights (rt_lights.hlsl LightsSpec) ride along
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

// A painted reflection that is the surface's look: half of it or more (item word 12, bits 24-31: how far the look
// moves between a white and a black map; hit_record.rs takes a metal's colour from it at the same share). Space Junk's
// chrome; not Observatory's purple ceiling (0.13), whose look is its colour.
static const float kPaintedLook = 0.5f;

// Whether the pixel's painted reflection is its look (kPaintedLook).
bool painted_look(int3 here, uint bits) {
    const uint item = g_item_map.Load(here).x;
    if ((bits & kSurfaceEnvironment) == 0u || item == 0u) {
        return false;
    }
    return float(g_items.Load(g_at.x + (item - 1u) * kItemBytes + 48u) >> 24u) / 255.0f >= kPaintedLook;
}

// Whether the pixel has a painted reflection at any share of its look (item word 12, bits 24-31 over 0).
bool painted_any(int3 here, uint bits) {
    const uint item = g_item_map.Load(here).x;
    if ((bits & kSurfaceEnvironment) == 0u || item == 0u) {
        return false;
    }
    return (g_items.Load(g_at.x + (item - 1u) * kItemBytes + 48u) >> 24u) != 0u;
}

// Whether the reflections pass writes a surface's reflection under the preset: glass and water always, a lit surface
// whose painted reflection is its look always (`painted`: past the preset's roughness its map alone, environment_seen),
// any other lit class up to the preset's roughness (rt_mirror.hlsli kTracedRough*).
// The most metal a surface with a painted reflection has and still takes its map for its paint under a coat (a gold or
// chrome mirrors what it meets in place of its map: RTQA-037).
static const float kRtPaintedCoatMetal = 0.5f;

bool reflects(uint bits, float roughness, bool high, bool painted) {
    const uint klass = bits & 15u;
    if (klass == kRtGlass || klass == kRtWater) {
        return true;
    }
    return mirror_lit(bits) && (painted || roughness <= (high ? kTracedRoughHigh : kTracedRoughMedium));
}

// The particles on the ray's way (rt_glue.cpp rt_mirror_sprites; g_clip.w their block, 0 none): the game draws its
// effects over the picture, so a ray met none, and the glass floor showed Rosalina without her bubble (RTQA-024). Each
// a square of its half side facing the ray, read from its sprite map and coloured as the raster colours it
// (particle.hlsl: its colour mode, prm and env); hidden where the ray met a thing before the near side of its round. One
// that adds adds its light; the others lie over what the ray met by their weighted mean (their order along the ray is
// not kept: few overlap in a mirror).
// Word 6 (rt_glue.cpp rt_mirror_sprites): the colour mode in bits 0-7, kSpriteAdds, kSpriteAlphaPrm (alpha mode 1:
// prm's alpha alone), kSpriteHasMask (a second map, its index in bits 12-31, multiplying colour and alpha).
static const uint kSpriteAdds = 1u << 8u, kSpriteAlphaPrm = 1u << 9u, kSpriteHasMask = 1u << 10u, kSpritesMost = 128u;
float4 sprite_rgba(uint w) {
    return float4(float(w >> 24u), float(w >> 16u & 255u), float(w >> 8u & 255u), float(w & 255u)) / 255.0f;
}
float3 mirror_sprites(float3 from, float3 dir, float reach, float cone, float3 behind) {
    if (g_clip.w == 0u) {
        return behind;
    }
    const uint head = g_at.x + g_clip.w;
    const uint count = min(g_items.Load(head), kSpritesMost);
    const float3 hint = abs(dir.y) < 0.9f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 across = normalize(cross(hint, dir));
    const float3 up = cross(dir, across);
    float3 added = float3(0.0f, 0.0f, 0.0f), laid = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f, clear = 1.0f;
    [loop] for (uint i = 0u; i < count; ++i) {
        const uint at = head + 16u + i * 32u;
        const float4 place = asfloat(g_items.Load4(at));
        const float t = dot(place.xyz - from, dir);
        if (t <= 0.0f || t - place.w >= reach) {
            continue;
        }
        const float3 off = from + dir * t - place.xyz;
        const float2 q = float2(dot(off, across), dot(off, up)) / place.w;
        if (abs(q.x) >= 1.0f || abs(q.y) >= 1.0f || t - place.w * sqrt(max(1.0f - dot(q, q), 0.0f)) >= reach) {
            continue;
        }
        const uint4 look = g_items.Load4(at + 16u);
        const float2 uv = float2(0.5f + 0.5f * q.x, 0.5f - 0.5f * q.y);
        float4 map = float4(1.0f, 1.0f, 1.0f, 1.0f);
        if (look.w != 0xFFFFFFFFu) {
            const uint texture = look.w & kRtMapIndex;
            uint w, h;
            g_textures[NonUniformResourceIndex(texture)].GetDimensions(w, h);
            const float level = max(log2(max(cone * t / (2.0f * place.w) * float(max(w, h)), 1e-6f)), 0.0f);
            map = g_textures[NonUniformResourceIndex(texture)].SampleLevel(g_wrap, uv, level);
        }
        float4 mask = float4(1.0f, 1.0f, 1.0f, 1.0f);
        if ((look.z & kSpriteHasMask) != 0u) {
            const uint texture = look.z >> 12u;
            uint w, h;
            g_textures[NonUniformResourceIndex(texture)].GetDimensions(w, h);
            const float level = max(log2(max(cone * t / (2.0f * place.w) * float(max(w, h)), 1e-6f)), 0.0f);
            mask = g_textures[NonUniformResourceIndex(texture)].SampleLevel(g_wrap, uv, level);
        }
        const float4 prm = sprite_rgba(look.x);
        const float3 env = sprite_rgba(look.y).rgb;
        float3 c = prm.rgb;
        switch (look.z & 255u) {
        case 1u: c = map.rgb; break;
        case 2u: c = prm.rgb * map.rgb; break;
        case 3u: c = lerp(prm.rgb, float3(1.0f, 1.0f, 1.0f), map.rgb); break;
        case 4u: c = lerp(env, prm.rgb, map.rgb); break;
        case 5u: c = env + prm.rgb * map.rgb; break;
        default: break;
        }
        c = saturate(c) * mask.rgb;
        const float a = saturate(((look.z & kSpriteAlphaPrm) != 0u ? prm.a : map.a * prm.a) * mask.a);
        const float3 light = rt_lin(saturate(c)) * a;
        if ((look.z & kSpriteAdds) != 0u) {
            added += light;
        } else {
            laid += light;
            weight += a;
            clear *= 1.0f - a;
        }
    }
    return behind * clear + (weight > 1e-4f ? laid / weight * (1.0f - clear) : float3(0.0f, 0.0f, 0.0f)) + added;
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
    const bool painted = painted_look(here, bits);
    // Past the preset's roughness any painted reflection shows as its map alone at its share (painted_light), as the
    // game draws it: by the traced ray alone, or none, a surface whose look is part painted lost that part. The Skull
    // Shark's lip rim (its colour 29 of 255, the game's painted sheen raising it to 72) traced black.
    const bool mapped = painted || painted_any(here, bits);
    const bool rough_ = material.r > (high ? kTracedRoughHigh : kTracedRoughMedium);
    if (guide.a == 0.0f || !reflects(bits, material.r, high, painted || (mapped && rough_))) {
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
    // A surface whose painted reflection is its look, past the preset's roughness: its map alone, no ray (the lobe so
    // wide that the map's own blur is what it mirrors, as the game draws it). Any other: one ray; where it meets nothing,
    // the sky along it or its map, whichever is brighter.
    // The painted reflection is what the game shows of the surface's mirror (its map by its tint, at its share of the
    // look; all of it for a metal), so where it stands for the light along a ray it is that over the surface's own
    // mirror albedo, which rt_reflect_out.hlsl multiplies back: the picture then shows the game's own reflection. As
    // the ray's light it went through the albedo too: a metal whose colour is its painted tint showed the tint twice
    // and half of it (Space Junk's teal chrome a near-black navy over open space).
    const ShadeMaterial m = mirror_material(bits, material.r, material.g, g_base.Load(here).rgb, mirror_word(here));
    const ShadeLobes lobes = shade_lobes(m, max(-dot(n, look), kShadeNvLeast));
    const uint item_here = g_item_map.Load(here).x;
    const float painted_share = item_here != 0u ? float(g_items.Load(g_at.x + (item_here - 1u) * kItemBytes + 48u) >> 24u) / 255.0f : 0.0f;
    const float3 painted_light = item_here != 0u ? rt_painted_light(g_at.x + (item_here - 1u) * kItemBytes, painted_share, saturate(m.metal), lobes.mirror)
                                                 : max(painted_share, saturate(m.metal)) / max(lobes.mirror, float3(0.05f, 0.05f, 0.05f));
    float3 seen;
    float far_ = kReflectReach;
    const bool painted_only = mapped && rough_;
    // A non-metal, not glass or water, that has a painted reflection: its map is its paint (kRtPaintedCoatMetal).
    const uint klass_here = bits & 15u;
    const bool painted_coat = (bits & kSurfaceEnvironment) != 0u && painted_share > 0.0f && m.metal < kRtPaintedCoatMetal &&
                              klass_here != kRtGlass && klass_here != kRtWater;
    const float3 art = mirror_lin(g_base.Load(here).rgb);
    const bool map_alone = painted_only && environment_seen(here, s.smooth_, roughness, art, seen);
    if (painted_only && !map_alone && !painted && !reflects(bits, material.r, high, false)) {
        // a rough surface reflected only for its map, whose map is not seen here: no reflection, as before
        g_raw[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    if (map_alone) {
        seen *= painted_light;
    } else {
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
            if (dot(dir, s.normal) <= 0.0f) {
                dir = reflect(dir, s.normal);  // the mirror's own under the geometric surface (a smooth normal far off it)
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
                float3 o = rt_sky_mean();
                float3 d_seen = float3(0.0f, 0.0f, 0.0f);
                bool d_known = false;
                if (look_.faces == 0u) {
                    // A thing met first (no clear face before it) takes what the screen knows of it: its I, and the lamps on it
                    // as the screen has them (g_pass.z bit 1: the walk before's), else the grid's.
                    float3 known;
                    if ((g_pass.z & 1u) != 0u && rt_screen_cache(g_guide, g_indirect, look_.h, known)) {
                        o = known;
                    } else if (rt_sharc_find(look_.h.at, look_.h.ns, known)) {
                        o = known;
                    }
                    d_known = (g_pass.z & 2u) != 0u &&
                              rt_screen_lights(g_guide, g_added_before, g_blended_before, (g_pass.z & 8u) != 0u, look_.h, d_seen);
                }
                end = rt_hit_radiance_with(look_.h, kRtShadeSunRay | kRtShadeLightRay, o, d_known, d_seen, seed);
            }
            // A bare conductor (metal at least kRtBareMetal) whose ray meets nothing: never darker than the dome prefiltered
            // whole (the split sum's roughest level: the lighting sky's mean, a nebula's colour, at least open space's
            // starlight) or the art's fill in the frame's ambient hue (the starlight and the stage's bounce that a void
            // between stars still gives back): a gold or chrome plate in open space keeps its edge and its colour where a
            // sharp ray into the black between the stars showed it pitch black. A met thing is the reflection as it stands.
            // Only where the art paints no reflection of its own (environment_seen: none here): a painted one is the floor
            // below, and the flat sky mean over it turned Battlerock's steel saucers (a painted map, metal 1, roughness
            // 0.25, sky gain 2) to pale pink putty (RTAAA-037). The reference takes the same rule.
            float3 art_painted;
            if (!look_.hit && m.metal >= kRtBareMetal && !environment_seen(here, s.smooth_, roughness, art, art_painted)) {
                end = max(end, rt_bare_metal_floor());  // the reference's too (rt_shade.hlsli)
            }
            // Where it meets nothing, a surface with a painted reflection shows the sky along it (reference 2: the saucers
            // mirror the galaxy's sky, Battlerock's gold nebula) or its own map where that is brighter (open space's black:
            // Space Junk's chrome, never black where the game shows it bright), a channel at a time. Where the ray meets a
            // thing, what it meets is the reflection, whatever the surface's painted look or metal: Mario, a shadow, a lamp
            // and the dark stone beside a gold plate show in it as they stand. The painted map as a floor over met things
            // (the record's painted look, every metal) stamped the game's own sphere map over them wherever it was
            // brighter, and gold, chrome and the airships' brass mirrored the map's sky in place of what stood before them.
            // Its own object is the exception: the game's map never shows a body mirroring itself, and a ray from one gold
            // band to the next took the gold's tint twice (three times past a third), the chest's bands red-orange where
            // the game paints them gold (RTQA-037, FishTunnel). There the map is a floor as where the ray meets nothing.
            const bool own_body = look_.hit && item_here != 0u && look_.h.slot != 0u &&
                                  look_.h.slot == g_items.Load(g_at.x + (item_here - 1u) * kItemBytes);
            float3 painted_seen;
            if ((!look_.hit || own_body) && (bits & kSurfaceEnvironment) != 0u && environment_seen(here, s.smooth_, roughness, art, painted_seen)) {
                // A painted coat (its map is its paint) where the ray meets nothing: the paint alone, as the game draws it.
                // The brighter of it and the sky laid the sky's grey-blue over Flip-Swap's red panels, whose added map
                // stage is most of their look (RTAAA-008).
                end = painted_coat && !look_.hit ? painted_seen * painted_light : max(end, painted_seen * painted_light);
            } else if (look_.hit && painted_coat && environment_seen(here, s.smooth_, roughness, art, painted_seen)) {
                // A non-metal whose painted reflection is its colour (Launch Star's SpinDriverMat: gloss, its look the
                // map whole): the paint as where the ray meets nothing, what the ray met its coat's reflection over it.
                // The green pod and ground in place of its gold where the met thing alone stood (RTAAA-001).
                end += painted_seen * painted_light;
            }
            seen_sum += mirror_sprites(from, dir, look_.hit ? look_.h.far : kReflectReach, cone, look_.added + look_.tint * end);
        }
        seen = seen_sum / float(rays);
    }
    if ((g_pass.z & 4u) != 0u) {
        seen += g_lights_spec.Load(here).rgb / max(lobes.mirror, 0.02f);
    }
    // The length within half precision's finite range (kNoOccluder: nothing met): a value over it converts to the
    // largest finite one on D3D12 but may be Inf on Vulkan, and Inf - Inf in the filters' weights is NaN.
    g_raw[id.xy] = rt_finite(float4(min(seen, 64.0f), clamp(far_, 1.0f, kNoOccluder)));
}
