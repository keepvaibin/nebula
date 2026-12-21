// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The near field of the sky and bounce light (COMPLETENESS 1, grounding): per full-size pixel of the opaque
// layer, two cosine-weighted rays about the smooth normal within rt_near_reach (1 % of the eye distance, 20..60
// units), against solids and cutouts. V_near raw is the share that reach it; what a blocked ray meets is shaded as the
// gather shades its hits (rt_hit_radiance: the sun traced from the hit, the lamps by the world grid, its own sky and
// bounce light from the radiance cache, else the open sky's), and the raw near light is the mean over the two rays of
// that light (0 for an open ray): the cosine-weighted estimate of the light the near field sends, in light units
// (irradiance / pi) as I. The half-size gather sees from that reach on (rt_indirect.hlsl, High), and
// rt_indirect_up.hlsl writes I = I_far * V_near + near light (both filtered: rt_near_time.hlsl), so a foot's contact
// in shade stays as sharp as the pixels and a red wall throws red on the floor beside it. The sun has its own shadow.
// Medium and Low (the sky and bounce light's part below High: the walk's g_pass.y 1 or 2, the phase): the rays are cast
// for half the pixels a frame, on a checkerboard alternating frame by frame (a pixel (x, y) traced where x + y + phase is
// even), each thread one traced pixel of a half-width grid, so the waves are whole and the cost halves; Medium two rays
// a traced pixel (one a pixel over the picture), Low one. The pixel each thread leaves out beside it is marked (a -1),
// and the filter over time (rt_near_time.hlsl) fills it from the traced pixels of its surface around it.
// Pass constants: g_pass.y the checkerboard's phase (0 every pixel, High and Ultra); g_pass.z bit 1 the walk before's near field is
// there (t13, t14: second_ray_wanted), bit 0 the shading frame is
// there (t4 at g_pass.w): hits are shaded; 0 V_near alone (near light 0).
#define NEBULA_RT_SHARC 1
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);   // w the lift (rt_surface)
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_average_before : register(t13);  // the walk before's V_near over time (rt_near_time.hlsl g_out: y its frames over the most)
Texture2D<float4> g_guide_before : register(t14);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_raw : register(u0);  // rgb the near light, a V_near

// One sample's most light, by its luminance (light units): a glowing thing or a sunlit white wall a few units away is
// light the filter averages over 16 frames, not a firefly that fills them.
static const float kNearLightMost = 32.0f;

#include "rt_same_surface.hlsli"
// High's and Ultra's second ray: while the pixel's average holds few frames (just uncovered, or none of it known); from kNearYoung frames of
// the sixteen it keeps, one ray. The place read is the nearest of rt_near_time.hlsl's taps.
static const float kNearYoung = 4.0f / 16.0f;
bool second_ray_wanted(int2 px, float4 guide, int2 size) {
    if ((g_pass.z & 2u) == 0u || (g_more.z & 2048u) != 0u) {
        return true;  // no history, or raw signals
    }
    const float4 motion = g_motion.Load(int3(px, 0));
    const int2 from = int2(floor(float2(px) + motion.xy + 0.5f));
    if (motion.z <= 0.0f || any(from < 0) || any(from >= size) || !rt_same_surface_before(guide, g_guide_before.Load(int3(from, 0)), motion.z)) {
        return true;
    }
    return g_average_before.Load(int3(from, 0)).y < kNearYoung;
}

[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
    uint width, height;
    g_raw.GetDimensions(width, height);
    const uint phase = g_pass.y;
    uint3 id = thread;
    if (phase != 0u) {
        id.x = thread.x * 2u + ((thread.y + phase) & 1u);
        const uint2 left_out = uint2(id.x ^ 1u, thread.y);
        if (left_out.x < width && left_out.y < height) {
            g_raw[left_out] = float4(0.0f, 0.0f, 0.0f, -1.0f);  // filled by rt_near_time.hlsl
        }
    }
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 here = int3(id.xy, 0);
    const float4 guide = g_guide.Load(here);
    // No surface, or one that shows itself (it takes no light): nothing near hides anything.
    if (guide.a == 0.0f || (uint(g_material.Load(here).b * 255.0f + 0.5f) & kSurfaceEmissive) != 0u) {
        g_raw[id.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }
    const bool shaded = (g_pass.z & 1u) != 0u;
    if (shaded) {
        rt_shade_begin(g_pass.w);
    }
    const RtSurface s = rt_surface(int2(id.xy), guide, g_normals.Load(here), g_motion.Load(here).w);
    const float reach = rt_near_reach(s.away);
    // A character's rays pass over its own body at their start, as its sun's (rt_common.hlsli g_ray_own_slot).
    const uint own_item = g_item_map.Load(here).x;
    const uint own_at = g_at.x + (max(own_item, 1u) - 1u) * kItemBytes;
    g_ray_own_slot = own_item != 0u && (g_items.Load(own_at + 4u) & kItemSetCharacter) != 0u ? g_items.Load(own_at) : 0xFFFFFFFFu;
    g_ray_own_reach = kCharacterSkin;
    uint seed = rt_seed(id.xy, g_more.y, 67u);
    float open_ = 0.0f;
    float3 light = float3(0.0f, 0.0f, 0.0f);
    // Low: one ray a traced pixel; Medium two; from High up, every pixel traced, as its history asks.
    const bool two = phase != 0u ? rt_part(kPartIndirect) > 1u : second_ray_wanted(int2(id.xy), guide, int2(width, height));
    const uint rays = two ? 2u : 1u;
    [loop] for (uint k = 0u; k < rays; ++k) {
        float3 dir = rt_cosine(s.smooth_, rt_sample(id.xy, g_more.y, kSampleNear + (k != 0u ? kSampleSecond : 0u)));
        if (dot(dir, s.normal) <= 0.0f) {
            dir = reflect(dir, s.normal);  // under the geometric surface: turned up over it (as the reflections' rays)
        }
        const float3 origin = rt_ray_origin(s, dir);
        uint item, triangle_;
        float2 where_;
        float t;
        if (!rt_closest(origin, dir, reach, kMaskSolid | kMaskCutout | kMaskGlow, item, triangle_, where_, t)) {
            open_ += 1.0f;
            continue;
        }
        if (!shaded) {
            continue;
        }
        g_ray_own_slot = 0xFFFFFFFFu;  // the hit's own rays (its sun) are another ray's
        RtHit h;
        rt_hit_read(item, triangle_, where_, t, origin, dir, 0.05f, h);
        float3 o = rt_sky_about(h.ns);
        float3 seen;
        if (rt_sharc_find(h.at, h.ns, seed, seen)) {
            o = seen;
        }
        float3 sent = max(rt_hit_radiance(h, kRtShadeSunRay | kRtShadeLighting | rt_sun_solid(), o, seed), 0.0f);
        const float lum = rt_lum(sent);
        sent *= lum > kNearLightMost ? kNearLightMost / lum : 1.0f;
        light += sent;
        g_ray_own_slot = own_item != 0u && (g_items.Load(own_at + 4u) & kItemSetCharacter) != 0u ? g_items.Load(own_at) : 0xFFFFFFFFu;
    }
    const float each = 1.0f / float(rays);
    g_raw[id.xy] = rt_finite(float4(each * light, each * open_));
}
