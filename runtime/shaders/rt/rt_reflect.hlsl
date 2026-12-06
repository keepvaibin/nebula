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

// Whether the reflections pass writes a surface's reflection under the preset: glass and water always, a lit surface
// whose painted reflection is its look always (`painted`: past the preset's roughness its map alone, environment_seen),
// any other lit class up to the preset's roughness (rt_mirror.hlsli kTracedRough*).
bool reflects(uint bits, float roughness, bool high, bool painted) {
    const uint klass = bits & 15u;
    if (klass == kRtGlass || klass == kRtWater) {
        return true;
    }
    return mirror_lit(bits) && (painted || roughness <= (high ? kTracedRoughHigh : kTracedRoughMedium));
}

// What a surface with a painted reflection mirrors where no ray says otherwise: its own map of it, in linear light, as
// its draw reads it (item word 21: its block, rt_glue.cpp rt_coordinates): the smooth normal `n` (the eye's, unit) made
// the normal the draw's coordinate reads (the eye's, the world's or the model's own: rt_measure.rs ENV_*; the eye's and
// the world's keep the model's scale, as program.hlsli eye_normal_rigid does: a large model repeats its map), then
// through the coordinate's matrix rows as the game made them at this draw (its SRT and effect matrix: Battlerock's
// saucers' streaks where the raster puts them), divided by the third where it has three; the map's level by the lobe's
// roughness. What a traced reflection that meets nothing shows where it is brighter than the sky, and the whole
// reflection past the preset's roughness: the dome alone mirrored open space's black (Space Junk's chrome, black where
// the game shows it bright). False where the item names no such block.
bool environment_seen(int3 here, float3 n, float roughness, out float3 seen) {
    seen = float3(0.0f, 0.0f, 0.0f);
    const uint item = g_item_map.Load(here).x;
    const uint at = item != 0u ? g_at.x + (item - 1u) * kItemBytes : 0u;
    const uint block = item != 0u ? g_items.Load(at + 84u) : 0u;
    if (block == 0u) {
        return false;
    }
    const uint4 head = g_items.Load4(block);
    if ((head.w & kCoordEnvironment) == 0u) {
        return false;
    }
    const float4 c0 = asfloat(g_items.Load4(block + 16u)), c1 = asfloat(g_items.Load4(block + 32u)), c2 = asfloat(g_items.Load4(block + 48u));
    // The draw's matrix (word 7): its place rows, or for a draw whose vertices name their own (word 10) the first
    // matrix's normal rows, as program.hlsli eye_normal_skinned reads them. Its scale is the cube root of its volume.
    const uint row = mesh_at(8u) + g_items.Load(at + 28u) * 16u + (g_items.Load(at + 40u) != 0u ? 48u : 0u);
    const float3x3 m = float3x3(asfloat(g_rows.Load3(row)), asfloat(g_rows.Load3(row + 16u)), asfloat(g_rows.Load3(row + 32u)));
    const float scale = pow(max(abs(determinant(m)), 1e-12f), 1.0f / 3.0f);
    const uint space = head.y & 3u;
    float3 e = n * scale;  // ENV_EYE
    if (space == 1u) {
        e = normalize(mul(n, m));  // the model's own: the place rows turned back (transpose), unit as its vertices hold it
    } else if (space == 2u) {
        e = rt_sharc_world_dir(n) * scale;
    }
    const float4 c = float4(e, 1.0f);
    const float q = (head.y & 4u) != 0u ? dot(c, c2) : 1.0f;
    if (!(abs(q) > 1e-6f)) {
        return false;
    }
    float2 uv = float2(dot(c, c0), dot(c, c1)) / q;
    const uint map = head.x;
    uint map_width, map_height;
    g_textures[NonUniformResourceIndex(map)].GetDimensions(map_width, map_height);
    // Addressed as the draw samples its map (block word 2: s | t << 2; 0 clamp, 1 repeat, 2 mirror), the passes' own
    // sampler repeating: a large model's coordinate runs far past the map, and a clamped map reads its edge there where
    // a repeated one reads its streaks again (Space Junk's chrome sides: dark with light streaks, the raster's silver).
    [unroll] for (uint axis = 0u; axis < 2u; ++axis) {
        const uint mode = head.z >> (axis * 2u) & 3u;
        const float size = float(max(axis == 0u ? map_width : map_height, 1u));
        if (mode == 0u) {
            uv[axis] = clamp(uv[axis], 0.5f / size, 1.0f - 0.5f / size);
        } else if (mode == 2u) {
            const float folded = uv[axis] - 2.0f * floor(uv[axis] * 0.5f);  // 0 to 2
            uv[axis] = folded > 1.0f ? 2.0f - folded : folded;
        }
    }
    const float level = roughness * log2(float(max(max(map_width, map_height), 1u)));
    seen = rt_lin(g_textures[NonUniformResourceIndex(map)].SampleLevel(g_wrap, uv, level).rgb) * rt_env_tint(at);
    return rt_is_finite(seen);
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
    if (guide.a == 0.0f || !reflects(bits, material.r, high, painted)) {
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
    float3 seen;
    float far_ = kReflectReach;
    const bool painted_only = painted && roughness > (high ? kTracedRoughHigh : kTracedRoughMedium);
    if (!painted_only || !environment_seen(here, s.smooth_, roughness, seen)) {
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
            const RtLook look_ = rt_look(from, dir, kReflectReach, cone, kClearFaces, true);
            if (ray_ == 0u) {
                far_ = look_.far_;
            }
            float3 end = look_.shown;
            float3 painted;
            // Where it meets nothing, a surface with a painted reflection shows the sky along it (reference 2: the saucers
            // mirror the galaxy's sky, Battlerock's gold nebula) or its own map where that is brighter (open space's black:
            // Space Junk's chrome, never black where the game shows it bright), a channel at a time.
            if (!look_.hit && (bits & kSurfaceEnvironment) != 0u && environment_seen(here, s.smooth_, roughness, painted)) {
                end = max(end, painted);
            }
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
            seen_sum += look_.added + look_.tint * end;
        }
        seen = seen_sum / float(rays);
    }
    const ShadeMaterial m = mirror_material(bits, material.r, material.g, g_base.Load(here).rgb, mirror_word(here));
    const ShadeLobes lobes = shade_lobes(m, max(-dot(n, look), kShadeNvLeast));
    if ((g_pass.z & 4u) != 0u) {
        seen += g_lights_spec.Load(here).rgb / max(lobes.mirror, 0.02f);
    }
    // The length within half precision's finite range (kNoOccluder: nothing met): a value over it converts to the
    // largest finite one on D3D12 but may be Inf on Vulkan, and Inf - Inf in the filters' weights is NaN.
    g_raw[id.xy] = rt_finite(float4(min(seen, 64.0f), clamp(far_, 1.0f, kNoOccluder)));
}
